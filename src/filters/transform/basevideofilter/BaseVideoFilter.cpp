/* 
 *	Copyright (C) 2003-2006 Gabest
 *	http://www.gabest.org
 *
 *  This Program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 *   
 *  This Program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 *  GNU General Public License for more details.
 *   
 *  You should have received a copy of the GNU General Public License
 *  along with GNU Make; see the file COPYING.  If not, write to
 *  the Free Software Foundation, 675 Mass Ave, Cambridge, MA 02139, USA. 
 *  http://www.gnu.org/copyleft/gpl.html
 *
 */

#include "StdAfx.h"
#include <mmintrin.h>
#include "BaseVideoFilter.h"
#include "MediaSideData.h"
#include "..\..\..\DSUtil\DSUtil.h"
#include "..\..\..\DSUtil\MediaTypes.h"

#pragma warning(push) 
#pragma warning(disable:4995) 

#include <initguid.h>
#include "..\..\..\..\include\moreuuids.h"
#include <algorithm>
#include "xy_logger.h"

#pragma warning(pop)

namespace
{
constexpr DWORD kControlFlagsMask =
    AMCONTROL_USED | AMCONTROL_PAD_TO_4x3 | AMCONTROL_PAD_TO_16x9
    | AMCONTROL_COLORINFO_PRESENT;
constexpr DWORD kColorInfoPresentMask = AMCONTROL_COLORINFO_PRESENT;
constexpr DWORD kChromaSubsamplingMask = 0x00000f00;
constexpr DWORD kTransferMatrixMask = 0x00038000;
constexpr DWORD kRgbColorInfoMask =
    0x00007000  // nominal range
    | 0x003c0000 // video lighting
    | 0x07c00000 // video primaries
    | 0xf8000000; // transfer function

const VIDEOINFOHEADER2* GetVideoInfoHeader2(const CMediaType& mt)
{
    if(mt.formattype != FORMAT_VideoInfo2
    || mt.FormatLength() < sizeof(VIDEOINFOHEADER2)
    || !mt.Format())
        return nullptr;
    return reinterpret_cast<const VIDEOINFOHEADER2*>(mt.Format());
}

bool IsPlanar422(const GUID& subtype)
{
    return subtype == MEDIASUBTYPE_P210 || subtype == MEDIASUBTYPE_P216;
}

bool IsPacked444(const GUID& subtype)
{
    return subtype == MEDIASUBTYPE_Y410 || subtype == MEDIASUBTYPE_Y416;
}

// These formats have a fixed number of bytes per pixel, including chroma.
// Verify renderer-proposed types as well as decoder input before copying rows.
bool ValidHighDepthLayout(const CMediaType& mt, LONG capacity = LONG_MAX)
{
    if(!IsPlanar422(mt.subtype) && !IsPacked444(mt.subtype)) return true;
    if(!GetVideoInfoHeader2(mt) && !(mt.formattype == FORMAT_VideoInfo
        && mt.Format() && mt.FormatLength() >= sizeof(VIDEOINFOHEADER))) return false;

    BITMAPINFOHEADER bmi;
    if(!ExtractBIH(&mt, &bmi)) return false;
    const int bytes = mt.subtype == MEDIASUBTYPE_Y416 ? 8 : 4;
    if(bmi.biWidth <= 0 || bmi.biHeight <= 0 || bmi.biCompression != mt.subtype.Data1
    || bmi.biBitCount != bytes * 8 || (IsPlanar422(mt.subtype) && (bmi.biWidth & 1))
    || bmi.biWidth > capacity / bytes / bmi.biHeight)
        return false;

    return !bmi.biSizeImage || bmi.biSizeImage >= DWORD(bmi.biWidth * bmi.biHeight * bytes);
}

bool IsHighDepthYuv(const GUID& subtype)
{
    return subtype == MEDIASUBTYPE_P010 || subtype == MEDIASUBTYPE_P016
        || IsPlanar422(subtype) || IsPacked444(subtype);
}

bool IsYuvSubtype(const GUID& subtype)
{
    return IsHighDepthYuv(subtype)
        || subtype == MEDIASUBTYPE_NV12
        || subtype == MEDIASUBTYPE_NV21
        || subtype == MEDIASUBTYPE_YV12
        || subtype == MEDIASUBTYPE_I420
        || subtype == MEDIASUBTYPE_IYUV
        || subtype == MEDIASUBTYPE_YUY2
        || subtype == MEDIASUBTYPE_AYUV;
}

DWORD ColorControlFlagsForOutput(const CMediaType& input, const CMediaType& output)
{
    const VIDEOINFOHEADER2* inputVih2 = GetVideoInfoHeader2(input);
    const VIDEOINFOHEADER2* outputVih2 = GetVideoInfoHeader2(output);
    if(!inputVih2 || !outputVih2
    || (inputVih2->dwControlFlags & AMCONTROL_USED) == 0)
        return 0;

    const DWORD inputFlags = inputVih2->dwControlFlags;
    DWORD outputFlags = inputFlags & kControlFlagsMask;
    const bool hasColorInfo = (inputFlags & kColorInfoPresentMask) != 0;

    if(!hasColorInfo)
        return outputFlags;

    if(input.subtype == output.subtype)
        return outputFlags | (inputFlags & 0xffffff00);

    if(IsYuvSubtype(input.subtype) && IsYuvSubtype(output.subtype)) {
        // The conversion may change chroma layout (for example 4:2:0 to
        // 4:2:2), so do not claim the input siting for a different subtype.
        return outputFlags | (inputFlags & 0xffffff00 & ~kChromaSubsamplingMask);
    }

    if(!IsYuvSubtype(output.subtype)) {
        // Matrix and chroma-siting describe YUV, not an RGB bitmap.  Range,
        // lighting, primaries and transfer function remain meaningful.
        return outputFlags | (inputFlags & 0xffffff00 & ~kTransferMatrixMask
            & ~kChromaSubsamplingMask & kRgbColorInfoMask);
    }

    return outputFlags;
}
}

const GUID* InputFmts[] =
{
    &MEDIASUBTYPE_P010,
    &MEDIASUBTYPE_P016,
    &MEDIASUBTYPE_NV12,
    &MEDIASUBTYPE_NV21,
    &MEDIASUBTYPE_YV12, 
    &MEDIASUBTYPE_I420, 
    &MEDIASUBTYPE_IYUV, 
    &MEDIASUBTYPE_YUY2, 
    &MEDIASUBTYPE_AYUV,
    &MEDIASUBTYPE_ARGB32, 
    &MEDIASUBTYPE_RGB32,
    &MEDIASUBTYPE_RGB24,
    &MEDIASUBTYPE_RGB565, 
    // Format IDs are persisted in Colors. Append new entries in both tables.
    &MEDIASUBTYPE_P210,
    &MEDIASUBTYPE_P216,
    &MEDIASUBTYPE_Y410,
    &MEDIASUBTYPE_Y416,
};

const OutputFormatBase OutputFmts[] =
{
    {&MEDIASUBTYPE_P010, 2, 24, '010P'},
    {&MEDIASUBTYPE_P016, 2, 24, '610P'},
    {&MEDIASUBTYPE_NV12, 2, 12, '21VN'},
    {&MEDIASUBTYPE_NV21, 2, 12, '12VN'},
    {&MEDIASUBTYPE_YV12, 3, 12, '21VY'},
    {&MEDIASUBTYPE_I420, 3, 12, '024I'},
    {&MEDIASUBTYPE_IYUV, 3, 12, 'VUYI'},
    {&MEDIASUBTYPE_YUY2, 1, 16, '2YUY'},
    {&MEDIASUBTYPE_AYUV, 1, 32, 'VUYA'},
    {&MEDIASUBTYPE_ARGB32, 1, 32, BI_RGB},
    {&MEDIASUBTYPE_RGB32, 1, 32, BI_RGB},
    {&MEDIASUBTYPE_RGB24, 1, 24, BI_RGB},
    {&MEDIASUBTYPE_RGB565, 1, 16, BI_RGB},
    //{&MEDIASUBTYPE_RGB555, 1, 16, BI_RGB},
    {&MEDIASUBTYPE_ARGB32, 1, 32, BI_BITFIELDS},
    {&MEDIASUBTYPE_RGB32, 1, 32, BI_BITFIELDS},
    {&MEDIASUBTYPE_RGB24, 1, 24, BI_BITFIELDS},
    {&MEDIASUBTYPE_RGB565, 1, 16, BI_BITFIELDS},
    {&MEDIASUBTYPE_P210, 1, 32, '012P'},
    {&MEDIASUBTYPE_P216, 1, 32, '612P'},
    {&MEDIASUBTYPE_Y410, 1, 32, '014Y'},
    {&MEDIASUBTYPE_Y416, 1, 64, '614Y'},
};

CString OutputFmt2String(const OutputFormatBase& fmt)
{
    CString ret = Subtype2String(*fmt.subtype);
    if(fmt.biCompression == BI_BITFIELDS) ret += _T(" BITF");
    return(ret);
}

CString GetColorSpaceName(ColorSpaceId colorSpace, ColorSpaceDir inputOrOutput)
{
    if(inputOrOutput==INPUT_COLOR_SPACE)
        return Subtype2String(*InputFmts[colorSpace]);
    else
        return OutputFmt2String(OutputFmts[colorSpace]);
}

UINT GetOutputColorSpaceNumber()
{
    return countof(OutputFmts);
}

UINT GetInputColorSpaceNumber()
{
    return countof(InputFmts);
}

//
// CBaseVideoFilter
//

CBaseVideoFilter::CBaseVideoFilter(TCHAR* pName, LPUNKNOWN lpunk, HRESULT* phr, REFCLSID clsid, long cBuffers) 
	: CTransformFilter(pName, lpunk, clsid)
	, m_cBuffers(cBuffers)
    , m_inputFmtCount(-1),m_outputFmtCount(-1)
{
	if(phr) 
        *phr = S_OK;
    HRESULT hr = S_OK;
    m_pInput = new CBaseVideoInputPin(NAME("CBaseVideoInputPin"), this, &hr, L"Video");
	if(!m_pInput)
    {
        if (phr) *phr = E_OUTOFMEMORY;
        return;
    }
	if(FAILED(hr))
    {
        if (phr) *phr = hr;
        return;
    }
    m_pOutput = new CBaseVideoOutputPin(NAME("CBaseVideoOutputPin"), this, &hr, L"Output");
	if(!m_pOutput)
    {
        delete m_pInput, m_pInput = NULL;
        if (phr) *phr = E_OUTOFMEMORY;
        return;
    }
	if(FAILED(hr))
    {
        delete m_pInput, m_pInput = NULL;
        if (phr) *phr = hr;
        return;
    }

	m_wout = m_win = m_w = 0;
	m_hout = m_hin = m_h = 0;
	m_arxout = m_arxin = m_arx = 0;
	m_aryout = m_aryin = m_ary = 0;
}

CBaseVideoFilter::~CBaseVideoFilter()
{
}

int CBaseVideoFilter::GetPinCount()
{
	return 2;
}

CBasePin* CBaseVideoFilter::GetPin(int n)
{
	switch(n)
	{
	case 0: return m_pInput;
	case 1: return m_pOutput;
	}
	return NULL;
}

HRESULT CBaseVideoFilter::Receive(IMediaSample* pIn)
{
#ifndef _WIN64
    // TODOX64 : fixme!
	_mm_empty(); // just for safety
#endif

	CAutoLock cAutoLock(&m_csReceive);

	HRESULT hr;

    AM_SAMPLE2_PROPERTIES* const pProps = m_pInput->SampleProps();
    if(pProps->dwStreamId != AM_STREAM_MEDIA)
		return m_pOutput->Deliver(pIn);

	AM_MEDIA_TYPE* pmt;
	if(SUCCEEDED(pIn->GetMediaType(&pmt)) && pmt)
	{
		CMediaType mt(*pmt);
		hr = m_pInput->SetMediaType(&mt);
		DeleteMediaType(pmt);
		if(FAILED(hr)) return hr;
	}

	if(FAILED(hr = Transform(pIn)))
		return hr;

	return S_OK;
}

HRESULT CBaseVideoFilter::GetDeliveryBuffer(int w, int h, IMediaSample** ppOut)
{
	CheckPointer(ppOut, E_POINTER);

	HRESULT hr;

	if(FAILED(hr = ReconnectOutput(w, h)))
		return hr;

    CComPtr<IMediaSample> sample;
    hr = m_pOutput->GetDeliveryBuffer(&sample, NULL, NULL, 0);
    if(FAILED(hr)) return hr;

    AM_MEDIA_TYPE* pmt = nullptr;
    hr = sample->GetMediaType(&pmt);
    if(FAILED(hr)) return hr;
    if(pmt)
    {
        CMediaType mt(*pmt, &hr);
        DeleteMediaType(pmt);
        if(FAILED(hr)) return hr;
        if(!ValidHighDepthLayout(mt, sample->GetSize()))
            return VFW_E_BUFFER_OVERFLOW;
        hr = m_pOutput->SetMediaType(&mt);
        if(FAILED(hr)) return hr;
    }
    else if(!ValidHighDepthLayout(m_pOutput->CurrentMediaType(), sample->GetSize()))
        return VFW_E_BUFFER_OVERFLOW;

    // Apply a decoder's late color information after any allocator stride change.
    if(m_checkColorInfo)
    {
        hr = UpdateColorInfo(sample);
        if(FAILED(hr)) return hr;
        m_checkColorInfo = false;
    }

    *ppOut = sample.Detach();
	(*ppOut)->SetDiscontinuity(FALSE);
	(*ppOut)->SetSyncPoint(TRUE);

	// FIXME: hell knows why but without this the overlay mixer starts very skippy
	// (don't enable this for other renderers, the old for example will go crazy if you do)
	if(GetCLSID(m_pOutput->GetConnected()) == CLSID_OverlayMixer)
		(*ppOut)->SetDiscontinuity(TRUE);

	return S_OK;
}

HRESULT CBaseVideoFilter::UpdateColorInfo(IMediaSample* sample)
{
    const CMediaType& input = m_pInput->CurrentMediaType();
    const CMediaType& output = m_pOutput->CurrentMediaType();
    const VIDEOINFOHEADER2* header = GetVideoInfoHeader2(output);
    if(!header || !GetVideoInfoHeader2(input))
        return S_OK;

    const DWORD flags = ColorControlFlagsForOutput(input, output);
    if(header->dwControlFlags == flags)
        return S_OK;

    // Color changes do not alter the buffer layout. Send the new type on the
    // first affected sample, keeping the negotiated type if the renderer declines.
    CMediaType updated;
    HRESULT hr = updated.Set(output);
    if(FAILED(hr)) return hr;
    reinterpret_cast<VIDEOINFOHEADER2*>(updated.Format())->dwControlFlags = flags;
    hr = m_pOutput->GetConnected()->QueryAccept(&updated);
    if(hr != S_OK)
    {
        XY_LOG_DEBUG("Renderer declined VideoInfo2 color change: " << hr);
        return S_FALSE;
    }

    hr = sample->SetMediaType(&updated);
    if(FAILED(hr)) return hr;
    return m_pOutput->SetMediaType(&updated);
}

HRESULT CBaseVideoFilter::ReconnectOutput(int w, int h)
{
	int w_org = m_w;
	int h_org = m_h;

	bool fForceReconnection = false;
	if(w != m_w || h != m_h)
	{
		fForceReconnection = true;
		m_w = w;
		m_h = h;
	}

	HRESULT hr = S_OK;

	if(fForceReconnection || m_w != m_wout || m_h != m_hout || m_arx != m_arxout || m_ary != m_aryout)
	{
		if(GetCLSID(m_pOutput->GetConnected()) == CLSID_VideoRenderer)
		{
			NotifyEvent(EC_ERRORABORT, 0, 0);
			return E_FAIL;
		}

        // Propose size and color together. Keep the current output intact until
        // the receiver accepts the new layout and returns its preferred stride.
        CMediaType mt;
        hr = mt.Set(m_pOutput->CurrentMediaType());
        if(FAILED(hr)) return hr;
        BITMAPINFOHEADER* bmi = NULL;
        VIDEOINFOHEADER2* colorHeader = nullptr;
        DWORD previousFlags = 0;

		if(mt.formattype == FORMAT_VideoInfo)
		{
			VIDEOINFOHEADER* vih = (VIDEOINFOHEADER*)mt.Format();
			SetRect(&vih->rcSource, 0, 0, m_w, m_h);
			SetRect(&vih->rcTarget, 0, 0, m_w, m_h);
			bmi = &vih->bmiHeader;
			bmi->biXPelsPerMeter = m_w * m_ary;
			bmi->biYPelsPerMeter = m_h * m_arx;
		}
		else if(mt.formattype == FORMAT_VideoInfo2)
		{
			VIDEOINFOHEADER2* vih = (VIDEOINFOHEADER2*)mt.Format();
			SetRect(&vih->rcSource, 0, 0, m_w, m_h);
			SetRect(&vih->rcTarget, 0, 0, m_w, m_h);
			bmi = &vih->bmiHeader;
			vih->dwPictAspectRatioX = m_arx;
			vih->dwPictAspectRatioY = m_ary;
            if(GetVideoInfoHeader2(m_pInput->CurrentMediaType()))
            {
                colorHeader = vih;
                previousFlags = vih->dwControlFlags;
                vih->dwControlFlags = ColorControlFlagsForOutput(m_pInput->CurrentMediaType(), mt);
            }
		}

		bmi->biWidth = m_w;
		bmi->biHeight = m_h;
        const LONGLONG size = LONGLONG(m_w) * m_h * bmi->biBitCount / 8;
        if(size <= 0 || size > LONG_MAX) return VFW_E_TYPE_NOT_ACCEPTED;
        bmi->biSizeImage = static_cast<DWORD>(size);
        mt.SetSampleSize(bmi->biSizeImage);

        IPin* renderer = m_pOutput->GetConnected();
        if(colorHeader && colorHeader->dwControlFlags != previousFlags
        && renderer->QueryAccept(&mt) != S_OK)
            colorHeader->dwControlFlags = previousFlags;

        CComPtr<IMediaSample> sample;
        hr = renderer->ReceiveConnection(m_pOutput, &mt);
        if(hr == S_OK)
            hr = m_pOutput->GetDeliveryBuffer(&sample, NULL, NULL, 0);
        if(hr != S_OK)
        {
            m_w = w_org;
            m_h = h_org;
            return FAILED(hr) ? hr : VFW_E_TYPE_NOT_ACCEPTED;
        }

        AM_MEDIA_TYPE* stride = nullptr;
        hr = sample->GetMediaType(&stride);
        if(FAILED(hr)) return hr;
        if(stride)
        {
            hr = mt.Set(*stride);
            DeleteMediaType(stride);
            if(FAILED(hr)) return hr;
        }
        else
        {
            // The overlay mixer only communicates its stride through the buffer size.
            bmi->biWidth = static_cast<LONG>(LONGLONG(sample->GetSize()) * 8 / bmi->biHeight / bmi->biBitCount);
            bmi->biSizeImage = sample->GetSize();
            mt.SetSampleSize(bmi->biSizeImage);
        }
        hr = m_pOutput->SetMediaType(&mt);
        if(FAILED(hr)) return hr;

		m_wout = m_w;
		m_hout = m_h;
		m_arxout = m_arx;
		m_aryout = m_ary;

		// some renderers don't send this
		NotifyEvent(EC_VIDEO_SIZE_CHANGED, MAKELPARAM(m_w, m_h), 0);

		return S_OK;
	}

	return S_FALSE;
}

// Center one legacy plane, preserving the existing even horizontal alignment
// and the DWORD padding pattern for each pixel format.
static void CopyCenteredPlane(BYTE* dst, CSize out, const BYTE* src, CSize in, int bytes, DWORD black)
{
    const int srcPitch = in.cx * bytes;
    const int dstPitch = out.cx * bytes;
    const int margin = out.cx - in.cx;
    const int left = (margin / 2) & ~1;
    const int leftBytes = left * bytes;
    const int rightBytes = (left + (margin & 1)) * bytes;
    const int top = (out.cy - in.cy) / 2;
    for(int y = 0; y < out.cy; ++y, dst += dstPitch)
    {
        const int srcY = y - top;
        if(srcY < 0 || srcY >= in.cy)
        {
            memsetd(dst, black, leftBytes + srcPitch + rightBytes);
            continue;
        }
        memsetd(dst, black, leftBytes);
        memcpy(dst + leftBytes, src + srcY * srcPitch, srcPitch);
        memsetd(dst + leftBytes + srcPitch, black, rightBytes);
    }
}

HRESULT CBaseVideoFilter::PrepareVideoFrame(IMediaSample* sample, const BITMAPINFOHEADER& input,
                                            BYTE* scratch, BYTE*& bits)
{
    BYTE* src = nullptr;
    if(FAILED(sample->GetPointer(&src)) || !src) return S_FALSE;

    const GUID& type = m_pInput->CurrentMediaType().subtype;
    const CSize in(input.biWidth, input.biHeight), out(m_w, m_h);
    if(IsHighDepthYuv(type) && sample->GetSize() < LONGLONG(in.cx) * in.cy * (input.biBitCount / 8))
        return VFW_E_BUFFER_UNDERFLOW;

    // Only the per-frame descriptor borrows the input sample's memory.
    if(in == out)
    {
        bits = src;
        return S_OK;
    }
    if(!scratch) return E_OUTOFMEMORY;
    bits = scratch;
    if(IsPlanar422(type) || IsPacked444(type))
        return CopyExtendedYuv(bits, src, input);
    if(out.cx < in.cx || out.cx >= 2 * in.cx) return E_FAIL; // No horizontal scaling.

    const bool planar = type == MEDIASUBTYPE_YV12 || type == MEDIASUBTYPE_I420 || type == MEDIASUBTYPE_IYUV;
    const bool nv = type == MEDIASUBTYPE_NV12 || type == MEDIASUBTYPE_NV21;
    const bool p01x = type == MEDIASUBTYPE_P010 || type == MEDIASUBTYPE_P016;
    if(!planar && !nv && !p01x)
    {
        CopyCenteredPlane(bits, out, src, in, input.biBitCount / 8, input.biCompression == '2YUY' ? 0x80108010 : 0);
        return S_OK;
    }

    // The chroma planes have half the luma height. Interleaved UV retains
    // the luma pitch, while separate U and V planes each have half the pitch.
    const int bytes = p01x ? 2 : 1;
    CopyCenteredPlane(bits, out, src, in, bytes, p01x ? 0x10001000 : 0x10101010);
    const CSize chromaIn(planar ? in.cx / 2 : in.cx, in.cy / 2);
    const CSize chromaOut(planar ? out.cx / 2 : out.cx, out.cy / 2);
    BYTE* dstUV = bits + out.cx * out.cy * bytes;
    const BYTE* srcUV = src + in.cx * in.cy * bytes;
    for(int plane = 0; plane < (planar ? 2 : 1); ++plane)
    {
        CopyCenteredPlane(dstUV, chromaOut, srcUV, chromaIn, bytes, p01x ? 0x80008000 : 0x80808080);
        dstUV += chromaOut.cx * chromaOut.cy * bytes;
        srcUV += chromaIn.cx * chromaIn.cy * bytes;
    }
    return S_OK;
}

// Extension/cropping is done before subtitle composition. P21x has separate
// full-height Y and UV planes. Y41x stores all channels in one packed pixel.
HRESULT CBaseVideoFilter::CopyExtendedYuv(BYTE* dst, const BYTE* src, const BITMAPINFOHEADER& in)
{
    const GUID& subtype = m_pInput->CurrentMediaType().subtype;
    const bool planar = IsPlanar422(subtype);
    const int bytes = planar ? 2 : in.biBitCount / 8;
    const int margin = (m_w - in.biWidth) / 2;
    const int left = planar ? margin & ~1 : margin;
    const int top = (m_h - in.biHeight) / 2;
    if(m_w < in.biWidth || m_w >= 2 * in.biWidth) return E_NOTIMPL;

    const auto* header = GetVideoInfoHeader2(m_pInput->CurrentMediaType());
    const DWORD colorFlags = AMCONTROL_USED | AMCONTROL_COLORINFO_PRESENT;
    const bool full = header && (header->dwControlFlags & colorFlags) == colorFlags
        && (header->dwControlFlags & 0x7000) == 0x1000;
    const WORD black = full ? 0 : 0x1000;
    const DWORD black410 = 0xe0000200u | (DWORD(black >> 6) << 10);
    const WORD black416[] = {0x8000, black, 0x8000, 0xffff};
    for(int plane = 0; plane < (planar ? 2 : 1); ++plane)
    {
        for(int y = 0; y < m_h; ++y)
        {
            BYTE* row = dst + (plane * m_h + y) * m_w * bytes;
            const int sy = y - top;
            if(sy < 0 || sy >= in.biHeight || m_w != in.biWidth)
            {
                if(planar)
                    std::fill_n(reinterpret_cast<WORD*>(row), m_w, plane ? 0x8000 : black);
                else if(bytes == 4)
                    std::fill_n(reinterpret_cast<DWORD*>(row), m_w, black410);
                else
                    for(int x = 0; x < m_w; ++x) memcpy(row + x * 8, black416, 8);
            }
            if(sy >= 0 && sy < in.biHeight)
                memcpy(row + left * bytes, src + (plane * in.biHeight + sy) * in.biWidth * bytes,
                       in.biWidth * bytes);
        }
    }
    return S_OK;
}

void BlendHighDepthOsd(BYTE* line, const BYTE* text, int width, const GUID& subtype)
{
    for(int x = 0; x < width; ++x)
    {
        if(subtype == MEDIASUBTYPE_Y410)
        {
            DWORD& pixel = reinterpret_cast<DWORD*>(line)[x];
            const DWORD y = (((pixel >> 10) & 1023) + (text[x] << 2)) / 2;
            pixel = (pixel & ~(1023u << 10)) | (y << 10);
        }
        else
        {
            WORD& y = reinterpret_cast<WORD*>(line)[subtype == MEDIASUBTYPE_Y416 ? x * 4 + 1 : x];
            y = (y + (text[x] << 8)) / 2;
            if(subtype == MEDIASUBTYPE_P210) y &= 0xffc0;
        }
    }
}

HRESULT CBaseVideoFilter::CopyBuffer(BYTE* pOut, BYTE* pIn, int w, int h, int pitchIn, const GUID& subtype, bool fInterlaced)
{
	int abs_h = abs(h);
    if(IsPlanar422(subtype) || IsPacked444(subtype))
    {
        BITMAPINFOHEADER out;
        if(!ExtractBIH(&m_pOutput->CurrentMediaType(), &out)
        || out.biCompression != subtype.Data1 || out.biWidth < w || out.biHeight != abs_h)
            return VFW_E_TYPE_NOT_ACCEPTED;
        // P21x has two full-height planes. Flip each plane independently.
        const int planes = IsPlanar422(subtype) ? 2 : 1;
        const int bytes = planes == 2 ? 2 : subtype == MEDIASUBTYPE_Y416 ? 8 : 4;
        const int pitchOut = out.biWidth * bytes;
        for(int plane = 0; plane < planes; ++plane)
        {
            for(int y = 0; y < abs_h; ++y)
            {
                const int srcY = h < 0 ? abs_h - 1 - y : y;
                memcpy(pOut + (plane * abs_h + y) * pitchOut,
                       pIn + (plane * abs_h + srcY) * pitchIn, w * bytes);
            }
        }
        return S_OK;
    }
	BYTE* pInYUV[3] = {pIn, pIn + pitchIn*abs_h, pIn + pitchIn*abs_h + (pitchIn>>1)*(abs_h>>1)};
	return CopyBuffer(pOut, pInYUV, w, h, pitchIn, subtype, fInterlaced);
}

HRESULT CBaseVideoFilter::CopyBuffer(BYTE* pOut, BYTE** ppIn, int w, int h, int pitchIn, const GUID& subtype, bool fInterlaced)
{
	BITMAPINFOHEADER bihOut;
	ExtractBIH(&m_pOutput->CurrentMediaType(), &bihOut);

	int pitchOut = 0;

	if (bihOut.biCompression == BI_RGB || bihOut.biCompression == BI_BITFIELDS)
	{
		pitchOut = bihOut.biWidth*bihOut.biBitCount>>3;

		if(bihOut.biHeight > 0)
		{
			if(h < 0)
				h = -h; // bottom-up source into bottom-up output: rows already in place
			else
			{
				pOut += pitchOut*(h-1);
				pitchOut = -pitchOut;
			}
		}
	}
    if (bihOut.biCompression == 'VUYA')
    {
        pitchOut = bihOut.biWidth*bihOut.biBitCount>>3;
    }
	if(h < 0)
	{
		h = -h;
		ppIn[0] += pitchIn*(h-1);

        if(subtype == MEDIASUBTYPE_I420 || subtype == MEDIASUBTYPE_IYUV || subtype == MEDIASUBTYPE_YV12)
        {
            ppIn[1] += (pitchIn>>1)*((h>>1)-1);
		    ppIn[2] += (pitchIn>>1)*((h>>1)-1);
        }
        else if(subtype == MEDIASUBTYPE_P010 || subtype == MEDIASUBTYPE_P016 
            || subtype == MEDIASUBTYPE_NV12 || subtype == MEDIASUBTYPE_NV21)
        {
            ppIn[1] += pitchIn*((h>>1)-1);
        }
		pitchIn = -pitchIn;
	}

	if(subtype == MEDIASUBTYPE_I420 || subtype == MEDIASUBTYPE_IYUV || subtype == MEDIASUBTYPE_YV12)
	{
		BYTE* pIn = ppIn[0];
		BYTE* pInU = ppIn[1];
		BYTE* pInV = ppIn[2];

		if(subtype == MEDIASUBTYPE_YV12) {BYTE* tmp = pInU; pInU = pInV; pInV = tmp;}

		BYTE* pOutU = pOut + bihOut.biWidth*h;
		BYTE* pOutV = pOut + bihOut.biWidth*h*5/4;

		if(bihOut.biCompression == '21VY') {BYTE* tmp = pOutU; pOutU = pOutV; pOutV = tmp;}

		ASSERT(w <= abs(pitchIn));

		if(bihOut.biCompression == '2YUY')
		{
            if (!fInterlaced) {
                BitBltFromI420ToYUY2(w, h, pOut, bihOut.biWidth*2, pIn, pInU, pInV, pitchIn);
            } else {
                BitBltFromI420ToYUY2Interlaced(w, h, pOut, bihOut.biWidth*2, pIn, pInU, pInV, pitchIn);
            }
		}
		else if(bihOut.biCompression == '024I' || bihOut.biCompression == 'VUYI' || bihOut.biCompression == '21VY')
		{
			BitBltFromI420ToI420(w, h, pOut, pOutU, pOutV, bihOut.biWidth, pIn, pInU, pInV, pitchIn);
		}
		else if(bihOut.biCompression == BI_RGB || bihOut.biCompression == BI_BITFIELDS)
		{
			if(!BitBltFromI420ToRGB(w, h, pOut, pitchOut, bihOut.biBitCount, pIn, pInU, pInV, pitchIn))
			{
				for(int y = 0; y < h; y++, pOut += pitchOut)
					memset(pOut, 0, pitchOut);
			}
		}
	}
    else if(subtype == MEDIASUBTYPE_P010 || subtype == MEDIASUBTYPE_P016)
    {
        if (bihOut.biCompression != subtype.Data1)
            return VFW_E_TYPE_NOT_ACCEPTED;
        BitBltFromP010ToP010(w, h, pOut, bihOut.biWidth*2, ppIn[0], pitchIn);
    }
    else if(subtype == MEDIASUBTYPE_NV12 || subtype == MEDIASUBTYPE_NV21) 
    {
        if (bihOut.biCompression != subtype.Data1)
            return VFW_E_TYPE_NOT_ACCEPTED;
        BitBltFromNV12ToNV12(w, h, pOut, bihOut.biWidth, ppIn[0], pitchIn);
    }
    else if(subtype == MEDIASUBTYPE_YUY2)
    {
        if(bihOut.biCompression == '2YUY')
        {
            BitBltFromYUY2ToYUY2(w, h, pOut, bihOut.biWidth*2, ppIn[0], pitchIn);
        }
        else if(bihOut.biCompression == BI_RGB || bihOut.biCompression == BI_BITFIELDS)
        {
            if(!BitBltFromYUY2ToRGB(w, h, pOut, pitchOut, bihOut.biBitCount, ppIn[0], pitchIn))
            {
                for(int y = 0; y < h; y++, pOut += pitchOut)
                    memset(pOut, 0, pitchOut);
            }
        }
    }
	else if(subtype == MEDIASUBTYPE_ARGB32 || subtype == MEDIASUBTYPE_RGB32 || subtype == MEDIASUBTYPE_RGB24 || subtype == MEDIASUBTYPE_RGB565
        || subtype == MEDIASUBTYPE_AYUV)
	{
		int sbpp = 
			subtype == MEDIASUBTYPE_ARGB32 || subtype == MEDIASUBTYPE_RGB32 || subtype == MEDIASUBTYPE_AYUV ? 32 :
			subtype == MEDIASUBTYPE_RGB24 ? 24 :
			subtype == MEDIASUBTYPE_RGB565 ? 16 : 0;

		if(bihOut.biCompression == '2YUY')
		{
			// TODO
			// BitBltFromRGBToYUY2();
		}
		else if(bihOut.biCompression == BI_RGB || bihOut.biCompression == BI_BITFIELDS ||
            bihOut.biCompression == 'VUYA' )
		{
			if(!BitBltFromRGBToRGB(w, h, pOut, pitchOut, bihOut.biBitCount, ppIn[0], pitchIn, sbpp))
			{
				for(int y = 0; y < h; y++, pOut += pitchOut)
					memset(pOut, 0, pitchOut);
			}
		}
	}
	else
	{
		return VFW_E_TYPE_NOT_ACCEPTED;
	}

	return S_OK;
}

HRESULT CBaseVideoFilter::CheckInputType(const CMediaType* mtIn)
{
    if(!ValidHighDepthLayout(*mtIn)) return VFW_E_TYPE_NOT_ACCEPTED;
    BITMAPINFOHEADER bih;
    ExtractBIH(mtIn, &bih);
	return mtIn->majortype == MEDIATYPE_Video 
		&& GetInputSubtypePosition(mtIn->subtype)!=-1        
		&& (mtIn->formattype == FORMAT_VideoInfo || mtIn->formattype == FORMAT_VideoInfo2)
		&& bih.biHeight > 0
		? S_OK
		: VFW_E_TYPE_NOT_ACCEPTED;
}

HRESULT CBaseVideoFilter::CheckTransform(const CMediaType* mtIn, const CMediaType* mtOut)
{
    if(!ValidHighDepthLayout(*mtOut)) return VFW_E_TYPE_NOT_ACCEPTED;
    if (GetInputSubtypePosition(mtIn->subtype)<0 || GetOutputSubtypePosition(mtOut->subtype)<0)
        return VFW_E_TYPE_NOT_ACCEPTED;
    bool can_transform = true;
    if( mtIn->subtype == MEDIASUBTYPE_YV12 
        || mtIn->subtype == MEDIASUBTYPE_I420 
        || mtIn->subtype == MEDIASUBTYPE_IYUV )
    {
        if( mtOut->subtype != MEDIASUBTYPE_YV12
            && mtOut->subtype != MEDIASUBTYPE_I420
            && mtOut->subtype != MEDIASUBTYPE_IYUV
            && mtOut->subtype != MEDIASUBTYPE_YUY2
            && mtOut->subtype != MEDIASUBTYPE_ARGB32
            && mtOut->subtype != MEDIASUBTYPE_RGB32
            && mtOut->subtype != MEDIASUBTYPE_RGB24
            && mtOut->subtype != MEDIASUBTYPE_RGB565)
            can_transform = false;
    }
    else if( mtIn->subtype == MEDIASUBTYPE_YUY2 )
    {
        if( mtOut->subtype != MEDIASUBTYPE_YUY2
            && mtOut->subtype != MEDIASUBTYPE_ARGB32
            && mtOut->subtype != MEDIASUBTYPE_RGB32
            && mtOut->subtype != MEDIASUBTYPE_RGB24
            && mtOut->subtype != MEDIASUBTYPE_RGB565)
            can_transform = false;
    }
    else if( mtIn->subtype == MEDIASUBTYPE_ARGB32
        || mtIn->subtype == MEDIASUBTYPE_RGB32
        || mtIn->subtype == MEDIASUBTYPE_RGB24
        || mtIn->subtype == MEDIASUBTYPE_RGB565 )
    {
        if(mtOut->subtype != MEDIASUBTYPE_ARGB32
            && mtOut->subtype != MEDIASUBTYPE_RGB32
            && mtOut->subtype != MEDIASUBTYPE_RGB24
            && mtOut->subtype != MEDIASUBTYPE_RGB565)
            can_transform = false;
    }
    else
    {
        can_transform = ((mtOut->subtype==mtIn->subtype)==TRUE);
    }
    if (can_transform)
    {
        return S_OK;
    }
    return VFW_E_TYPE_NOT_ACCEPTED;
}

HRESULT CBaseVideoFilter::GetReconnectType(const CMediaType& output, CMediaType& desired)
{
    const int index = GetOutputSubtypePosition(output.subtype);
    if(index < 0)
        return VFW_E_TYPE_NOT_ACCEPTED;

    // This is a format index, not a GetMediaType enumeration position. Legacy
    // inputs enumerate both VideoInfo2 and VideoInfo for each format.
    const bool videoInfo2 = m_pInput->CurrentMediaType().formattype == FORMAT_VideoInfo2;
    HRESULT hr = BuildOutputType(index, videoInfo2, &desired);
    if(FAILED(hr)) return hr;
    if(CheckTransform(&desired, &output) != S_OK
    || m_pInput->GetConnected()->QueryAccept(&desired) != S_OK)
        return VFW_E_TYPE_NOT_ACCEPTED;
    return S_OK;
}

// Called only after the output pin has negotiated its allocator. S_FALSE
// means the current input can be used without reconnecting the decoder.
HRESULT CBaseVideoFilter::ReconnectInputIfNeeded()
{
    const CMediaType& input = m_pInput->CurrentMediaType();
    const CMediaType& output = m_pOutput->CurrentMediaType();
    CMediaType desired;
    if(input.subtype != output.subtype && GetReconnectType(output, desired) == S_OK)
    {
        if(FAILED(ReconnectPin(m_pInput, &desired)))
        {
            XY_LOG_ERROR("Failed to reconnect input pin!" << GuidNames[desired.subtype]);
            return E_FAIL;
        }
        return S_OK;
    }
    if(CheckTransform(&input, &output) == S_OK)
        return S_FALSE;

    XY_LOG_ERROR("Cannot convert or reconnect " << GuidNames[input.subtype]
                 << " to " << GuidNames[output.subtype]);
    if(m_pInput->IsConnected())
    {
        m_pInput->GetConnected()->Disconnect();
        m_pInput->Disconnect();
    }
    if(m_pOutput->IsConnected())
    {
        m_pOutput->GetConnected()->Disconnect();
        m_pOutput->Disconnect();
    }
    return VFW_E_TYPE_NOT_ACCEPTED;
}

HRESULT CBaseVideoFilter::CheckOutputType(const CMediaType& mtOut)
{
	int wout = 0, hout = 0, arxout = 0, aryout = 0;
    CMediaType &mt = m_pOutput->CurrentMediaType();
	return ExtractDim(&mtOut, wout, hout, arxout, aryout)
		&& m_h == abs((int)hout)
		&& mtOut.subtype != MEDIASUBTYPE_ARGB32
        && mtOut.subtype == mt.subtype
        && GetOutputSubtypePosition(mtOut.subtype)!=-1
		? S_OK
		: VFW_E_TYPE_NOT_ACCEPTED;
}

HRESULT CBaseVideoFilter::DecideBufferSize(IMemAllocator* pAllocator, ALLOCATOR_PROPERTIES* pProperties)
{
	if(m_pInput->IsConnected() == FALSE) return E_UNEXPECTED;

	BITMAPINFOHEADER bih;
	ExtractBIH(&m_pOutput->CurrentMediaType(), &bih);

	long cBuffers = m_pOutput->CurrentMediaType().formattype == FORMAT_VideoInfo ? 1 : m_cBuffers;

	pProperties->cBuffers = m_cBuffers;
	pProperties->cbBuffer = bih.biSizeImage;
	pProperties->cbAlign = 1;
	pProperties->cbPrefix = 0;

	HRESULT hr;
	ALLOCATOR_PROPERTIES Actual;
    if(FAILED(hr = pAllocator->SetProperties(pProperties, &Actual))) 
		return hr;

    return pProperties->cBuffers > Actual.cBuffers || pProperties->cbBuffer > Actual.cbBuffer
		? E_FAIL
		: NOERROR;
}

HRESULT CBaseVideoFilter::GetMediaType(int iPosition, CMediaType* pmt)
{
    if(m_outputFmtCount <0)
    {
        InitOutputColorSpaces();
    }
    if(m_pInput->IsConnected() == FALSE) return E_UNEXPECTED;
    
	// this will make sure we won't connect to the old renderer in dvd mode
	// that renderer can't switch the format dynamically

	bool fFoundDVDNavigator = false;
	CComPtr<IBaseFilter> pBF = this;
	CComPtr<IPin> pPin = m_pInput;
	for(; !fFoundDVDNavigator && (pBF = GetUpStreamFilter(pBF, pPin)); pPin = GetFirstPin(pBF))
        fFoundDVDNavigator = ((GetCLSID(pBF) == CLSID_DVDNavigator)==TRUE);

    const bool onlyVideoInfo2 = fFoundDVDNavigator
        || m_pInput->CurrentMediaType().formattype == FORMAT_VideoInfo2;
    if(iPosition < 0) return E_INVALIDARG;
    const int index = onlyVideoInfo2 ? iPosition : iPosition / 2;
    if(index >= m_outputFmtCount) return VFW_S_NO_MORE_ITEMS;
    return BuildOutputType(index, onlyVideoInfo2 || iPosition % 2 == 0, pmt);
}

HRESULT CBaseVideoFilter::BuildOutputType(int index, bool videoInfo2, CMediaType* pmt)
{
	pmt->majortype = MEDIATYPE_Video;
	pmt->subtype = *m_outputFmt[index]->subtype;

	int w = m_win, h = m_hin, arx = m_arxin, ary = m_aryin;
	GetOutputSize(w, h, arx, ary);

	BITMAPINFOHEADER bihOut;
	memset(&bihOut, 0, sizeof(bihOut));
	bihOut.biSize = sizeof(bihOut);
	bihOut.biWidth = w;
	bihOut.biHeight = h;
	bihOut.biPlanes = m_outputFmt[index]->biPlanes;
	bihOut.biBitCount = m_outputFmt[index]->biBitCount;
	bihOut.biCompression = m_outputFmt[index]->biCompression;
	const LONGLONG imageSize = static_cast<LONGLONG>(w) * h * bihOut.biBitCount / 8;
    if(imageSize <= 0 || imageSize > LONG_MAX) return VFW_E_TYPE_NOT_ACCEPTED;
    bihOut.biSizeImage = static_cast<DWORD>(imageSize);
    if(IsPlanar422(pmt->subtype) || IsPacked444(pmt->subtype))
        pmt->SetSampleSize(bihOut.biSizeImage);

	if(!videoInfo2)
	{
		pmt->formattype = FORMAT_VideoInfo;
		VIDEOINFOHEADER* vih = (VIDEOINFOHEADER*)pmt->AllocFormatBuffer(sizeof(VIDEOINFOHEADER));
		memset(vih, 0, sizeof(VIDEOINFOHEADER));
		vih->bmiHeader = bihOut;
		vih->bmiHeader.biXPelsPerMeter = vih->bmiHeader.biWidth * ary;
		vih->bmiHeader.biYPelsPerMeter = vih->bmiHeader.biHeight * arx;
	}
	else
	{
		pmt->formattype = FORMAT_VideoInfo2;
		VIDEOINFOHEADER2* vih = (VIDEOINFOHEADER2*)pmt->AllocFormatBuffer(sizeof(VIDEOINFOHEADER2));
		memset(vih, 0, sizeof(VIDEOINFOHEADER2));
		vih->bmiHeader = bihOut;
		vih->dwPictAspectRatioX = arx;
		vih->dwPictAspectRatioY = ary;
		if(IsVideoInterlaced()) vih->dwInterlaceFlags = AMINTERLACE_IsInterlaced;
	}

	CMediaType& mt = m_pInput->CurrentMediaType();

	// these fields have the same field offset in all four structs
	((VIDEOINFOHEADER*)pmt->Format())->AvgTimePerFrame = ((VIDEOINFOHEADER*)mt.Format())->AvgTimePerFrame;
	((VIDEOINFOHEADER*)pmt->Format())->dwBitRate = ((VIDEOINFOHEADER*)mt.Format())->dwBitRate;
	((VIDEOINFOHEADER*)pmt->Format())->dwBitErrorRate = ((VIDEOINFOHEADER*)mt.Format())->dwBitErrorRate;
	// Propagate only valid DXVA color metadata. YUV metadata is retained for
	// another YUV subtype; its matrix/range fields do not describe RGB output.
	if(pmt->formattype == FORMAT_VideoInfo2
	&& mt.formattype == FORMAT_VideoInfo2)
		((VIDEOINFOHEADER2*)pmt->Format())->dwControlFlags =
			ColorControlFlagsForOutput(mt, *pmt);

	CorrectMediaType(pmt);

	return S_OK;
}

int CBaseVideoFilter::GetInputSubtypePosition( const GUID& subtype )
{
    if(m_inputFmtCount<0)
    {
        InitInputColorSpaces();
    }

    int i=0;
    for (i=0;i<m_inputFmtCount;i++)
    {
        if (*m_inputFmt[i]==subtype)
        {
            break;
        }
    }
    return i<m_inputFmtCount ? i : -1;
}

int CBaseVideoFilter::GetOutputSubtypePosition( const GUID& subtype, int startPos /*=0*/ )
{
    if(m_outputFmtCount <0)
    {
        InitOutputColorSpaces();
    }
    int i=startPos;
    for(i=startPos;i<m_outputFmtCount;i++)
    {
        if (*(m_outputFmt[i]->subtype)==subtype)
        {
            break;
        }
    }
    return i<m_outputFmtCount ? i:-1;
}

HRESULT CBaseVideoFilter::SetMediaType(PIN_DIRECTION dir, const CMediaType* pmt)
{
	if(dir == PINDIR_INPUT)
	{
		m_w = m_h = m_arx = m_ary = 0;
		ExtractDim(pmt, m_w, m_h, m_arx, m_ary);
		m_win = m_w;
		m_hin = m_h;
		m_arxin = m_arx;
		m_aryin = m_ary;
		GetOutputSize(m_w, m_h, m_arx, m_ary);

		DWORD a = m_arx, b = m_ary;
		while(a) {int tmp = a; a = b % tmp; b = tmp;}
		if(b) m_arx /= b, m_ary /= b;
	}
	else if(dir == PINDIR_OUTPUT)
	{
		int wout = 0, hout = 0, arxout = 0, aryout = 0;
		ExtractDim(pmt, wout, hout, arxout, aryout);
		if(m_w == wout && m_h == hout && m_arx == arxout && m_ary == aryout)
		{
			m_wout = wout;
			m_hout = hout;
			m_arxout = arxout;
			m_aryout = aryout;
		}
	}

    m_checkColorInfo = true;
	return __super::SetMediaType(dir, pmt);
}

void CBaseVideoFilter::InitInputColorSpaces()
{
    ColorSpaceId preferredOrder[MAX_COLOR_SPACE_NUM];
    UINT count = 0;
    GetInputColorspaces(preferredOrder, &count);
    m_inputFmtCount = count;
    for (UINT i=0;i<count;i++)
    {
        m_inputFmt[i] = InputFmts[preferredOrder[i]];
    }
}

void CBaseVideoFilter::InitOutputColorSpaces()
{
    ColorSpaceId preferredOrder[MAX_COLOR_SPACE_NUM];
    UINT count = 0;
    GetOutputColorspaces(preferredOrder, &count);
    if(m_pInput->IsConnected())
        count = SelectOutputFormats(preferredOrder, count);
    m_outputFmtCount = count;
    XY_LOG_DEBUG(XY_LOG_VAR_2_STR(m_outputFmtCount));
    for (UINT i=0;i<count;i++)
    {
        m_outputFmt[i] = OutputFmts + preferredOrder[i];
        XY_LOG_DEBUG(i<<" "<<CStringA(OutputFmt2String(*m_outputFmt[i])));
    }
}

void CBaseVideoFilter::GetInputColorspaces( ColorSpaceId *preferredOrder, UINT *count )
{
    *count = GetInputColorSpaceNumber();
    for (UINT i=0;i<*count;i++)
    {
        preferredOrder[i] = i;
    }    
}

void CBaseVideoFilter::GetOutputColorspaces( ColorSpaceId *preferredOrder, UINT *count )
{
    *count = GetOutputColorSpaceNumber();
    for (UINT i=0;i<*count;i++)
    {
        preferredOrder[i] = i;
    }
}

// Intersect the enabled Colors list with the decoder's supported formats.
// Keep the first occurrence of each format, including distinct RGB layouts
// sharing a subtype. Manual order only uses the ranks for membership.
UINT CBaseVideoFilter::SelectOutputFormats(ColorSpaceId* order, UINT count)
{
    UINT rank[countof(OutputFmts)] = {};
    UINT next = 1;
    auto record = [&](const GUID& subtype) {
        for(UINT i = 0; i < countof(OutputFmts); ++i)
            if(!rank[i] && *OutputFmts[i].subtype == subtype)
                rank[i] = next++;
    };

    // A connected high-depth format is supported even if not re-advertised.
    const GUID& input = m_pInput->CurrentMediaType().subtype;
    if(IsHighDepthYuv(input))
        record(input);

    CComPtr<IEnumMediaTypes> types;
    if(SUCCEEDED(m_pInput->GetConnected()->EnumMediaTypes(&types))
    && SUCCEEDED(types->Reset()))
    {
        AM_MEDIA_TYPE* mt = nullptr;
        ULONG fetched = 0;
        while(types->Next(1, &mt, &fetched) == S_OK)
        {
            record(mt->subtype);
            DeleteMediaType(mt);
        }
    }

    UINT enabled = 0;
    for(UINT i = 0; i < count; ++i)
    {
        const ColorSpaceId id = order[i];
        if(id >= 0 && id < countof(OutputFmts) && rank[id])
            order[enabled++] = id;
    }
    if(m_followUpstreamOrder)
        std::sort(order, order + enabled, [&](int a, int b) { return rank[a] < rank[b]; });
    return enabled;
}

//
// CBaseVideoInputAllocator
//
	
CBaseVideoInputAllocator::CBaseVideoInputAllocator(HRESULT* phr)
	: CMemAllocator(NAME("CBaseVideoInputAllocator"), NULL, phr)
{
	if(phr) *phr = S_OK;
}

HRESULT CBaseVideoInputAllocator::Alloc(void)
{
	CAutoLock lock(this);

	HRESULT hr = CBaseAllocator::Alloc();
	if(FAILED(hr))
		return hr;

	if(hr == S_FALSE)
	{
		ASSERT(m_pBuffer);
		return S_OK;
	}

	if(m_pBuffer)
		ReallyFree();

	LONG aligned_size = m_lSize + m_lPrefix;
	if(m_lAlignment > 1)
	{
		const LONG remainder = aligned_size % m_lAlignment;
		if(remainder)
			aligned_size += m_lAlignment - remainder;
	}

	ASSERT(aligned_size % m_lAlignment == 0);
	m_pBuffer = (PBYTE)VirtualAlloc(
		NULL,
		m_lCount * aligned_size,
		MEM_COMMIT,
		PAGE_READWRITE);
	if(!m_pBuffer)
		return E_OUTOFMEMORY;

	LPBYTE next_buffer = m_pBuffer;
	ASSERT(m_lAllocated == 0);
	for(; m_lAllocated < m_lCount; m_lAllocated++, next_buffer += aligned_size)
	{
		CMediaSample *sample = CreateMediaSampleWithSideData(
			NAME("CBaseVideoInputAllocator media sample"),
			this,
			&hr,
			next_buffer + m_lPrefix,
			m_lSize);
		ASSERT(SUCCEEDED(hr));
		if(!sample)
			return E_OUTOFMEMORY;

		m_lFree.Add(sample);
	}

	m_bChanged = FALSE;
	return S_OK;
}

void CBaseVideoInputAllocator::SetMediaType(const CMediaType& mt)
{
	m_mt = mt;
}

STDMETHODIMP CBaseVideoInputAllocator::GetBuffer(IMediaSample** ppBuffer, REFERENCE_TIME* pStartTime, REFERENCE_TIME* pEndTime, DWORD dwFlags)
{
	if(!m_bCommitted)
        return VFW_E_NOT_COMMITTED;

	HRESULT hr = __super::GetBuffer(ppBuffer, pStartTime, pEndTime, dwFlags);

	if(SUCCEEDED(hr) && m_mt.majortype != GUID_NULL)
	{
		(*ppBuffer)->SetMediaType(&m_mt);
		m_mt.majortype = GUID_NULL;
	}

	return hr;
}

//
// CBaseVideoInputPin
//

CBaseVideoInputPin::CBaseVideoInputPin(TCHAR* pObjectName, CBaseVideoFilter* pFilter, HRESULT* phr, LPCWSTR pName) 
	: CTransformInputPin(pObjectName, pFilter, phr, pName)
	, m_pAllocator(NULL)
{
}

CBaseVideoInputPin::~CBaseVideoInputPin()
{
	delete m_pAllocator;
}

STDMETHODIMP CBaseVideoInputPin::GetAllocator(IMemAllocator** ppAllocator)
{
    CheckPointer(ppAllocator, E_POINTER);

    if(m_pAllocator == NULL)
	{
		HRESULT hr = S_OK;
        m_pAllocator = new CBaseVideoInputAllocator(&hr);
        m_pAllocator->AddRef();
    }

    (*ppAllocator = m_pAllocator)->AddRef();

    return S_OK;
} 

STDMETHODIMP CBaseVideoInputPin::ReceiveConnection(IPin* pConnector, const AM_MEDIA_TYPE* pmt)
{
	CAutoLock cObjectLock(m_pLock);

	if(m_Connected)
	{
		CMediaType mt(*pmt);

		if(FAILED(CheckMediaType(&mt)))
			return VFW_E_TYPE_NOT_ACCEPTED;

		ALLOCATOR_PROPERTIES props, actual;

		CComPtr<IMemAllocator> pMemAllocator;
		if(FAILED(GetAllocator(&pMemAllocator))
		|| FAILED(pMemAllocator->Decommit())
		|| FAILED(pMemAllocator->GetProperties(&props)))
			return E_FAIL;

		BITMAPINFOHEADER bih;
		if(ExtractBIH(pmt, &bih) && bih.biSizeImage)
			props.cbBuffer = bih.biSizeImage;

		if(FAILED(pMemAllocator->SetProperties(&props, &actual))
		|| FAILED(pMemAllocator->Commit())
		|| props.cbBuffer != actual.cbBuffer)
			return E_FAIL;

		if(m_pAllocator) 
			m_pAllocator->SetMediaType(mt);

		return SetMediaType(&mt) == S_OK
			? S_OK
			: VFW_E_TYPE_NOT_ACCEPTED;
	}

	return __super::ReceiveConnection(pConnector, pmt);
}

//
// CBaseVideoOutputPin
//

CBaseVideoOutputPin::CBaseVideoOutputPin(TCHAR* pObjectName, CBaseVideoFilter* pFilter, HRESULT* phr, LPCWSTR pName)
	: CTransformOutputPin(pObjectName, pFilter, phr, pName)
    , m_pFilter(pFilter)
{
}

STDMETHODIMP CBaseVideoOutputPin::Connect(IPin* receivePin, const AM_MEDIA_TYPE* type)
{
    CAutoLock lock(m_pLock);
    // Try the filter list first for high-depth input. With upstream ordering
    // disabled, this list follows the user's manual Colors order.
    m_bTryMyTypesFirst = m_pFilter->m_pInput->IsConnected()
        && IsHighDepthYuv(m_pFilter->m_pInput->CurrentMediaType().subtype);
    return __super::Connect(receivePin, type);
}

HRESULT CBaseVideoOutputPin::CheckMediaType(const CMediaType* mtOut)
{
    HRESULT hr = S_OK;
    if (IsConnected())
    {
        hr = ((CBaseVideoFilter*)m_pFilter)->CheckOutputType(*mtOut);
        if(FAILED(hr)) return hr;
    }

    ASSERT(m_pFilter->m_pInput != NULL);
    if ((m_pFilter->m_pInput->IsConnected() == FALSE)) {
        return E_INVALIDARG;
    }

    hr = m_pFilter->CheckTransform(
        &m_pFilter->m_pInput->CurrentMediaType(),
        mtOut);
    if (FAILED(hr))
    {
        CMediaType desired;
        hr = m_pFilter->GetReconnectType(*mtOut, desired);
    }
    return hr;
}

// CBaseVideoOutputPin::CompleteConnect() calls CBaseOutputPin::CompleteConnect()
// and then calls CTransInPlaceFilter::CompleteConnect().  It does this because 
// CBaseVideoOutputPin::CompleteConnect() can reconnect a pin and we do not want to 
// reconnect a pin if CBaseOutputPin::CompleteConnect() fails.  
// CBaseOutputPin::CompleteConnect() often fails when our output pin is being connected 
// to the Video Mixing Renderer.
HRESULT CBaseVideoOutputPin::CompleteConnect( IPin *pReceivePin )
{
    HRESULT hr = CBaseOutputPin::CompleteConnect(pReceivePin);
    if (FAILED(hr)) {
        return hr;
    }

    return m_pFilter->CompleteConnect(PINDIR_OUTPUT,pReceivePin);
}

//// EnumMediaTypes
//// - pass through to our upstream filter
//STDMETHODIMP CBaseVideoOutputPin::EnumMediaTypes( IEnumMediaTypes **ppEnum )
//{
//    // Can only pass through if connected.
//    if( ! reinterpret_cast<CBaseVideoFilter*>(m_pFilter)->m_pInput->IsConnected() )
//        return VFW_E_NOT_CONNECTED;
//
//    return reinterpret_cast<CBaseVideoFilter*>(m_pFilter)->m_pInput->GetConnected()->EnumMediaTypes( ppEnum );
//
//} // EnumMediaTypes
