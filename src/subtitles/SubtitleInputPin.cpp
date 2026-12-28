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

#include "stdafx.h"
#include "SSF.h"
#include "VobSubFile.h"
#include "RTS.h"
#include "RenderedHdmvSubtitle.h"
#include "SubtitleInputPin.h"
#include "SubtitleTextFormats.h"
#include "XSUBSubtitle.h"

#include <initguid.h>
#include "..\..\include\moreuuids.h"

#include <algorithm>
#include <cmath>
#include <vector>

// our first format id
#define __GAB1__ "GAB1"

// our tags for __GAB1__ (ushort) + size (ushort)

// "lang" + '0'
#define __GAB1_LANGUAGE__ 0
// (int)start+(int)stop+(char*)line+'0'
#define __GAB1_ENTRY__ 1
// L"lang" + '0'
#define __GAB1_LANGUAGE_UNICODE__ 2
// (int)start+(int)stop+(WCHAR*)line+'0'
#define __GAB1_ENTRY_UNICODE__ 3

// same as __GAB1__, but the size is (uint) and only __GAB1_LANGUAGE_UNICODE__ is valid
#define __GAB2__ "GAB2"

// (BYTE*)
#define __GAB1_RAWTEXTSUBTITLE__ 4

#if ENABLE_XY_LOG_EMBEDDED_SAMPLE
# define TRACE_SAMPLE(msg) XY_LOG_TRACE(msg)
# define TRACE_SAMPLE_TIMING(msg) XY_AUTO_TIMING(msg)
#else
# define TRACE_SAMPLE(msg)
# define TRACE_SAMPLE_TIMING(msg)
#endif


//
// CSubtitleInputPinHelperImpl
//
STDMETHODIMP CSubtitleInputPinHelperImpl::NewSegment( REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate )
{
    m_tStart = tStart;
    m_tStop = tStop;
    m_dRate = dRate;
    return S_OK;
}

//
// CTextSubtitleInputPinImpl
//
class CTextSubtitleInputPinHepler: public CSubtitleInputPinHelperImpl
{
public:
    CTextSubtitleInputPinHepler(CRenderedTextSubtitle *pRTS, const CMediaType& mt);

    STDMETHODIMP NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate);
    STDMETHODIMP Receive(IMediaSample* pSample, REFERENCE_TIME& invalidateFrom);
private:
    CRenderedTextSubtitle * m_pRTS;
    const CMediaType& m_mt;
    bool m_streamedWebVTT;
};

//
// CSSFInputPinHepler
//
class CSSFInputPinHepler: public CSubtitleInputPinHelperImpl
{
public:
    CSSFInputPinHepler(ssf::CRenderer* pSSF, const CMediaType& mt);

    STDMETHODIMP NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate);
    STDMETHODIMP Receive(IMediaSample* pSample, REFERENCE_TIME& invalidateFrom);
private:
    ssf::CRenderer* m_pSSF;
    const CMediaType& m_mt;
};

//
// CVobsubInputPinHepler
//
class CVobsubInputPinHepler: public CSubtitleInputPinHelperImpl
{
public:
    explicit CVobsubInputPinHepler(CVobSubStream* pVSS);

    STDMETHODIMP NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate);
    STDMETHODIMP Receive(IMediaSample* pSample, REFERENCE_TIME& invalidateFrom);
private:
    CVobSubStream* m_pVSS;
};

//
// CHdmvInputPinHepler
//
class CHdmvInputPinHepler: public CSubtitleInputPinHelperImpl
{
public:
    CHdmvInputPinHepler(CRenderedHdmvSubtitle* pHdmvSubtitle, const CMediaType& mt);

    STDMETHODIMP NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate);
    STDMETHODIMP Receive(IMediaSample* pSample, REFERENCE_TIME& invalidateFrom);
    STDMETHODIMP EndOfStream(void);
private:
    CRenderedHdmvSubtitle* m_pHdmvSubtitle;
    const CMediaType& m_mt;
};

class CXSUBInputPinHepler: public CSubtitleInputPinHelperImpl
{
public:
    explicit CXSUBInputPinHepler(CXSUBSubtitle* pXSUBSubtitle);

    STDMETHODIMP NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate);
    STDMETHODIMP Receive(IMediaSample* pSample, REFERENCE_TIME& invalidateFrom);
private:
    CXSUBSubtitle* m_pXSUBSubtitle;
};

bool CSubtitleInputPin::ReadSubtitleInfo(const CMediaType& mt, CString& name, LCID& lcid, DWORD& offset)
{
    offset = 0;
    lcid = 0;
    // UTF-8, PGS and DVB can decode samples without codec private data.
    const bool optional = mt.subtype == MEDIASUBTYPE_UTF8 || IsHdmvSub(&mt);
    if (!mt.Format() || mt.FormatLength() < sizeof(SUBTITLEINFO))
        return optional || mt.formattype != FORMAT_SubtitleInfo;
    const auto* info = reinterpret_cast<const SUBTITLEINFO*>(mt.Format());
    offset = info->dwOffset;
    // Splitters may omit codec private data, including its offset.
    if (!offset && (optional || mt.FormatLength() == sizeof(SUBTITLEINFO))) offset = mt.FormatLength();
    if (offset < sizeof(SUBTITLEINFO) || offset > mt.FormatLength() || mt.FormatLength() - offset > INT_MAX)
        return false;

    const CStringA language(info->IsoLang, 3);
    name = ISO6392ToLanguage(language);
    lcid = ISO6392ToLcid(language);
    const WCHAR* begin = info->TrackName;
    const WCHAR* end = begin + countof(info->TrackName);
    CString trackName(begin, static_cast<int>(std::find(begin, end, L'\0') - begin));
    trackName.Trim();
    if (!trackName.IsEmpty()) {
        if (!name.IsEmpty()) name += trackName[0] == L'(' || trackName[0] == L'[' ? L" " : L", ";
        name += trackName;
    }
    if (name.IsEmpty()) name = _T("Unknown");
    return true;
}

static CSize VideoFormatSize(const CMediaType& mt)
{
    const bool videoInfo = mt.formattype == FORMAT_VideoInfo || mt.formattype == FORMAT_MPEGVideo;
    const bool videoInfo2 = mt.formattype == FORMAT_VideoInfo2 || mt.formattype == FORMAT_MPEG2_VIDEO
        || mt.formattype == FORMAT_DiracVideoInfo;
    BITMAPINFOHEADER bih;
    if (mt.Format() && ((videoInfo && mt.FormatLength() >= sizeof(VIDEOINFOHEADER))
            || (videoInfo2 && mt.FormatLength() >= sizeof(VIDEOINFOHEADER2)))
            && ExtractBIH(&mt, &bih) && bih.biWidth > 0 && bih.biHeight && bih.biHeight != LONG_MIN) {
        return CSize(bih.biWidth, std::abs(bih.biHeight));
    }
    return CSize(0, 0);
}

static CSize SubtitleVideoSize(const CMediaType& mt, IPin* source)
{
    const CSize size = VideoFormatSize(mt);
    if (size.cx) return size;

    // Raw SPUs may have FORMAT_None. Use the splitter's connected DVD video
    // to distinguish NTSC from PAL without guessing from a scaled output.
    if (mt.subtype == MEDIASUBTYPE_DVD_SUBPICTURE) {
        IBaseFilter* splitter = GetFilterFromPin(source);
        BeginEnumPins(splitter, pins, pin) {
            PIN_DIRECTION direction;
            CMediaType video;
            if (pin == source || pin->QueryDirection(&direction) != S_OK || direction != PINDIR_OUTPUT
                    || pin->ConnectionMediaType(&video) != S_OK || video.majortype != MEDIATYPE_Video
                    || IsSubtitleMediaType(video)) continue;
            const CSize frame = VideoFormatSize(video);
            if (frame.cy == 480 || frame.cy == 576) return CSize(720, frame.cy);
        }
        EndEnumPins
    }
    return CSize(720, 576);
}

CTextSubtitleInputPinHepler::CTextSubtitleInputPinHepler( CRenderedTextSubtitle *pRTS
                                                         , const CMediaType& mt )
                                                         : CSubtitleInputPinHelperImpl(pRTS)
                                                         , m_pRTS(pRTS), m_mt(mt)
                                                         , m_streamedWebVTT(false)
{

}

STDMETHODIMP CTextSubtitleInputPinHepler::NewSegment( REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate )
{
    if (m_pRTS->m_textFormat != SubtitleTextFormat::WebVTT || m_streamedWebVTT) {
        m_pRTS->ResetEmbeddedEvents();
    }
    return __super::NewSegment(tStart,tStop,dRate);
}

static void ReadGabSample(CRenderedTextSubtitle& subtitles, BYTE* pData, int len, bool gab1)
{
    // The five-byte signature leaves tags, times and UTF-16 strings unaligned.
    auto readUnicode = [](const BYTE* data, int bytes) {
        CStringW text;
        memcpy(text.GetBufferSetLength(bytes / int(sizeof(WCHAR))), data, bytes);
        text.ReleaseBuffer();
        return text;
    };

    const size_t sizeBytes = gab1 ? sizeof(WORD) : sizeof(DWORD);
    BYTE* ptr = pData + sizeof(__GAB1__);
    const BYTE* end = pData + len;
    while (size_t(end - ptr) >= sizeof(WORD) + sizeBytes) {
        WORD tag;
        DWORD size = 0;
        memcpy(&tag, ptr, sizeof(tag));
        ptr += sizeof(tag);
        memcpy(&size, ptr, sizeBytes);
        ptr += sizeBytes;
        if (size > size_t(end - ptr)) break;
        const int bytes = int(size);

        if (tag == __GAB1_LANGUAGE_UNICODE__ && size % sizeof(WCHAR) == 0) {
            subtitles.m_name = readUnicode(ptr, bytes);
        } else if (!gab1 && tag == __GAB1_RAWTEXTSUBTITLE__) {
            subtitles.Open(ptr, bytes, DEFAULT_CHARSET, subtitles.m_name);
        } else if (gab1 && tag == __GAB1_LANGUAGE__) {
            CStringA name((LPCSTR)ptr, bytes);
            subtitles.m_name = CString(name.GetString());
        } else if (gab1 && (tag == __GAB1_ENTRY__ || tag == __GAB1_ENTRY_UNICODE__) && size >= 8) {
            int times[2];
            memcpy(times, ptr, sizeof(times));
            const int textBytes = bytes - int(sizeof(times));
            if (tag == __GAB1_ENTRY__) {
                CStringA text((LPCSTR)ptr + sizeof(times), textBytes);
                subtitles.Add((LPWSTR)CA2WEX<>(text), false, times[0], times[1]);
            } else if (textBytes % sizeof(WCHAR) == 0) {
                subtitles.Add(readUnicode(ptr + sizeof(times), textBytes), true, times[0], times[1]);
            }
        }
        ptr += size;
    }
}

STDMETHODIMP CTextSubtitleInputPinHepler::Receive(IMediaSample* pSample, REFERENCE_TIME& invalidateFrom)
{
    BYTE* pData = NULL;
    HRESULT hr = pSample->GetPointer(&pData);
    if (FAILED(hr)) return hr;
    if (!pData) return E_POINTER;

    int len = pSample->GetActualDataLength();
    if (len <= 0) return S_FALSE;

    // GAB carries its own entry times or a complete subtitle file.
    if (m_mt.majortype == MEDIATYPE_Text && len >= (int)sizeof(__GAB1__)) {
        const bool gab1 = !memcmp(pData, __GAB1__, sizeof(__GAB1__));
        const bool gab2 = !memcmp(pData, __GAB2__, sizeof(__GAB2__));
        if (gab1 || gab2) {
            ReadGabSample(*m_pRTS, pData, len, gab1);
            invalidateFrom = -1;
            return S_OK;
        }
    }

    REFERENCE_TIME tStart, tStop;
    if (m_mt.majortype == MEDIATYPE_Subtitle
            && (m_mt.subtype == MEDIASUBTYPE_UTF8 || m_mt.subtype == MEDIASUBTYPE_WEBVTT)) {
        CStringW text = UTF8To16(CStringA(reinterpret_cast<const char*>(pData), len));
        text.TrimLeft(L"\ufeff");
        // Some splitters send the header in the first UTF-8 sample instead of CodecPrivate.
        if (m_pRTS->m_textFormat != SubtitleTextFormat::WebVTT && m_pRTS->IsEmpty()
                && SubtitleTextFormats::IsWebVTTHeader(text)
                && (text.Find(L"\n\n") >= 0 || text.Find(L"\r\n\r\n") >= 0 || text.Find(L"\r\r") >= 0)) {
            m_pRTS->m_textFormat = SubtitleTextFormat::WebVTT;
            m_pRTS->m_simple = true;
        }
        if (m_pRTS->m_textFormat != SubtitleTextFormat::WebVTT) {
            text.Trim();
            if (text.IsEmpty()) return S_FALSE;
            if (FAILED(pSample->GetTime(&tStart, &tStop))) return S_FALSE;
            m_pRTS->Add(text, true, static_cast<int>((tStart + m_tStart) / 10000),
                static_cast<int>((tStop + m_tStart) / 10000));
            return S_OK;
        }
        auto cues = SubtitleTextFormats::ParseWebVTTSample(text, m_pRTS->m_webVTTContext);
        if (cues.empty()) return S_FALSE;
        auto& first = cues.front();
        if (first.start < 0) {
            if (pSample->GetTime(&tStart, &tStop) != S_OK || tStart >= tStop) return S_FALSE;

            // Explicit cues already use media time. For a text-only sample,
            // undo the splitter's rate scaling before adding the segment start.
            const double startMs = std::round((m_tStart + tStart * m_dRate) / 10000.0);
            const double stopMs = std::round((m_tStart + tStop * m_dRate) / 10000.0);
            if (!(INT_MIN <= startMs && startMs < stopMs && stopMs <= INT_MAX)) return S_FALSE;
            first.start = static_cast<int>(startMs);
            first.end = static_cast<int>(stopMs);
            invalidateFrom = static_cast<REFERENCE_TIME>(first.start) * 10000;
        } else {
            // A document or cue can start before its sample timestamp.
            invalidateFrom = -1;
        }

        if (!m_streamedWebVTT) {
            m_pRTS->ResetEmbeddedEvents();
            m_streamedWebVTT = true;
            invalidateFrom = -1;
        }
        for (const auto& cue : cues) {
            m_pRTS->Add(cue.text, true, cue.start, cue.end);
        }
        return S_OK;
    }

    if (FAILED(pSample->GetTime(&tStart, &tStop))) return S_FALSE;
    tStart += m_tStart;
    tStop += m_tStart;
    if(m_mt.majortype == MEDIATYPE_Text)
    {
        if (len > 1 && *pData != 0)
        {
            CStringA str((char*)pData, len);

            str.Replace("\r\n", "\n");
            str.Trim();

            if(!str.IsEmpty())
            {
                m_pRTS->Add((LPWSTR)CA2WEX<>(str), false, (int)(tStart / 10000), (int)(tStop / 10000));
            }
        }
        else
        {
            XY_LOG_WARN("Unexpected data");
        }
    }
    else if(m_mt.majortype == MEDIATYPE_Subtitle)
    {
        if(m_mt.subtype == MEDIASUBTYPE_SSA || m_mt.subtype == MEDIASUBTYPE_ASS || m_mt.subtype == MEDIASUBTYPE_ASS2)
        {
            m_pRTS->ReceiveAssPacket({CStringA(reinterpret_cast<const char*>(pData), len), tStart, tStop});
        }
        else
        {
            XY_LOG_WARN("Unsupported media type "<<XyUuidToString(m_mt.subtype));
        }
    }
    else
    {
        XY_LOG_WARN("Unsupported media type "<<XyUuidToString(m_mt.majortype));
    }
    return S_OK;
}

//
// CXSUBInputPinHepler
//

CXSUBInputPinHepler::CXSUBInputPinHepler(CXSUBSubtitle* pXSUBSubtitle)
    : CSubtitleInputPinHelperImpl(pXSUBSubtitle)
    , m_pXSUBSubtitle(pXSUBSubtitle)
{
}

STDMETHODIMP CXSUBInputPinHepler::NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate)
{
    return m_pXSUBSubtitle->NewSegment(tStart, tStop, dRate);
}

STDMETHODIMP CXSUBInputPinHepler::Receive(IMediaSample* pSample, REFERENCE_TIME&)
{
    BYTE* pData = NULL;
    HRESULT hr = pSample->GetPointer(&pData);
    if (FAILED(hr)) return hr;

    return m_pXSUBSubtitle->ParseSample(pData, pSample->GetActualDataLength());
}

//
// CSSFInputPinHepler
//

CSSFInputPinHepler::CSSFInputPinHepler( ssf::CRenderer* pSSF, const CMediaType& mt )
    : CSubtitleInputPinHelperImpl(pSSF)
    , m_pSSF(pSSF), m_mt(mt)
{

}

HRESULT CSSFInputPinHepler::NewSegment( REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate )
{
    // LAME, implement RemoveSubtitles
    DWORD dwOffset = ((SUBTITLEINFO*)m_mt.pbFormat)->dwOffset;
    m_pSSF->Open(ssf::MemoryInputStream(m_mt.pbFormat + dwOffset, m_mt.cbFormat - dwOffset, false, false), _T(""));
    // pSSF->RemoveSubtitles();
    return __super::NewSegment(tStart,tStop,dRate);
}

STDMETHODIMP CSSFInputPinHepler::Receive(IMediaSample* pSample, REFERENCE_TIME&)
{
    REFERENCE_TIME tStart, tStop;
    pSample->GetTime(&tStart, &tStop);
    tStart += m_tStart; 
    tStop += m_tStart;

    BYTE* pData = NULL;
    HRESULT hr = pSample->GetPointer(&pData);
    if(FAILED(hr) || pData == NULL) return hr;

    int len = pSample->GetActualDataLength();

    bool fInvalidate = false;
    if(m_mt.majortype == MEDIATYPE_Subtitle)
    {
        if(m_mt.subtype == MEDIASUBTYPE_SSF)
        {
            CStringW str = UTF8To16(CStringA((LPCSTR)pData, len)).Trim();
            if(!str.IsEmpty())
            {
                m_pSSF->Append(tStart, tStop, str);
            }
            else
            {
                XY_LOG_WARN("Empty data");
            }
        }
    }
    return S_OK;
}

//
// CVobsubInputPinHepler
//

CVobsubInputPinHepler::CVobsubInputPinHepler(CVobSubStream* pVSS)
    : CSubtitleInputPinHelperImpl(pVSS)
    , m_pVSS(pVSS)
{

}

STDMETHODIMP CVobsubInputPinHepler::NewSegment( REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate )
{
    m_pVSS->RemoveAll();
    return __super::NewSegment(tStart,tStop,dRate);
}

STDMETHODIMP CVobsubInputPinHepler::Receive(IMediaSample* pSample, REFERENCE_TIME&)
{
    REFERENCE_TIME start, stop;
    HRESULT hr = pSample->GetTime(&start, &stop);
    if (FAILED(hr)) return hr;
    if (hr == VFW_S_NO_STOP_TIME) stop = start;

    BYTE* data = nullptr;
    hr = pSample->GetPointer(&data);
    if (FAILED(hr)) return hr;
    if (!data) return E_POINTER;

    return m_pVSS->Add(start + m_tStart, stop + m_tStart, data, pSample->GetActualDataLength())
        ? S_OK : S_FALSE;
}

//
// CHdmvInputPinHepler
//

CHdmvInputPinHepler::CHdmvInputPinHepler( CRenderedHdmvSubtitle* pHdmvSubtitle, const CMediaType& mt )
    : CSubtitleInputPinHelperImpl(pHdmvSubtitle)
    , m_pHdmvSubtitle(pHdmvSubtitle), m_mt(mt)
{

}

STDMETHODIMP CHdmvInputPinHepler::NewSegment( REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate )
{
    return m_pHdmvSubtitle->NewSegment (tStart, tStop, dRate);
}

STDMETHODIMP CHdmvInputPinHepler::Receive(IMediaSample* pSample, REFERENCE_TIME&)
{
    return m_pHdmvSubtitle->ParseSample (pSample);
}

STDMETHODIMP CHdmvInputPinHepler::EndOfStream( void )
{
    m_pHdmvSubtitle->EndOfStream();
    return S_OK;
}

CSubtitleInputPin::CSubtitleInputPin(CBaseFilter* pFilter, CCritSec* pLock, CCritSec* pSubLock, HRESULT* phr)
    : CBaseInputPin(NAME("CSubtitleInputPin"), pFilter, pLock, phr, L"Input")
    , m_pSubLock(pSubLock)
    , m_helper(NULL)
    , m_render_backend(SUBTITLE_RENDER_BACKEND_LIBASS)
    , m_text_renderer_mode(TEXT_RENDERER_LEGACY_GDI)
    , m_vsfilter_compatibility_mode(VSFILTER_COMPATIBILITY_XY)
    , m_libass_options()
{
    m_bCanReconnectWhenActive = TRUE;
}

HRESULT CSubtitleInputPin::CheckMediaType(const CMediaType* pmt)
{
    XY_LOG_DEBUG(XY_LOG_VAR_2_STR(pmt));
    return pmt->majortype == MEDIATYPE_Text && (pmt->subtype == MEDIASUBTYPE_NULL || pmt->subtype == FOURCCMap((DWORD)0))
        || pmt->majortype == MEDIATYPE_Subtitle && (pmt->subtype == MEDIASUBTYPE_UTF8 || pmt->subtype == MEDIASUBTYPE_WEBVTT)
        || pmt->majortype == MEDIATYPE_Subtitle && (pmt->subtype == MEDIASUBTYPE_SSA || pmt->subtype == MEDIASUBTYPE_ASS || pmt->subtype == MEDIASUBTYPE_ASS2)
        || pmt->majortype == MEDIATYPE_Subtitle && pmt->subtype == MEDIASUBTYPE_SSF
        || pmt->majortype == MEDIATYPE_Subtitle && (pmt->subtype == MEDIASUBTYPE_VOBSUB)
        || (pmt->majortype == MEDIATYPE_Video && IsSubtitleMediaType(*pmt))
        || IsHdmvSub(pmt)
        ? S_OK 
        : E_FAIL;
}

HRESULT CSubtitleInputPin::CompleteConnect(IPin* pReceivePin)
{
    CAutoLock cAutoLock(m_pSubLock);
    XY_LOG_DEBUG(XY_LOG_VAR_2_STR(pReceivePin));
    delete m_helper; m_helper = NULL;
    m_helper = CreateHelper(m_mt, pReceivePin);
    if (!m_helper)
    {
        XY_LOG_ERROR("Failed to Create helper. ");
        return E_FAIL;
    }
    AddSubStream(m_helper->GetSubStream());

    return __super::CompleteConnect(pReceivePin);
}

STDMETHODIMP_(CSubtitleInputPinHelper*) CSubtitleInputPin::CreateHelper( const CMediaType& mt, IPin* pReceivePin )
{
    XY_LOG_INFO(XY_LOG_VAR_2_STR(pReceivePin));
    CSubtitleInputPinHelper *ret = NULL;
    if(mt.majortype == MEDIATYPE_Text)
    {
        XY_LOG_INFO("Create CTextSubtitleInputPinHepler");
        CRenderedTextSubtitle* pRTS = DEBUG_NEW CRenderedTextSubtitle(m_pSubLock);
        pRTS && (pRTS->m_render_backend = m_render_backend);
        if (pRTS) pRTS->SetTextRendererMode(m_text_renderer_mode);
        if (pRTS) pRTS->SetVsFilterCompatibilityMode(m_vsfilter_compatibility_mode);
        if (pRTS) pRTS->SetLibassRenderOptions(m_libass_options);
        pRTS->m_name = CString(GetPinName(pReceivePin)) + _T(" (embeded)");
        pRTS->m_dstScreenSize = CSize(384, 288);
        ret = DEBUG_NEW CTextSubtitleInputPinHepler(pRTS, m_mt);
    }
    else if(mt.majortype == MEDIATYPE_Subtitle)
    {
        CString name;
        LCID lcid;
        DWORD dwOffset;
        if (!ReadSubtitleInfo(mt, name, lcid, dwOffset)) return nullptr;

        name.Replace(_T(""), _T(""));//CAUTION: VS may show name.Replace(_T(""),_T("")), however there is a character in the first _T("")
        name.Replace(_T(""), _T(""));//CAUTION: VS may show name.Replace(_T(""),_T("")), however there is a character in the first _T("")

        if(mt.subtype == MEDIASUBTYPE_UTF8
            || mt.subtype == MEDIASUBTYPE_WEBVTT
            /*|| m_mt.subtype == MEDIASUBTYPE_USF*/
            || mt.subtype == MEDIASUBTYPE_SSA 
            || mt.subtype == MEDIASUBTYPE_ASS 
            || mt.subtype == MEDIASUBTYPE_ASS2)
        {
            XY_LOG_INFO("Create CTextSubtitleInputPinHepler");
            CRenderedTextSubtitle* pRTS = DEBUG_NEW CRenderedTextSubtitle(m_pSubLock);
            pRTS && (pRTS->m_render_backend = m_render_backend);
            if (pRTS) pRTS->SetTextRendererMode(m_text_renderer_mode);
            if (pRTS) pRTS->SetVsFilterCompatibilityMode(m_vsfilter_compatibility_mode);
            if (pRTS) pRTS->SetLibassRenderOptions(m_libass_options);
            pRTS->m_name = name;
            pRTS->m_lcid = lcid;
            pRTS->m_dstScreenSize = CSize(384, 288);

            const bool hasSubtitleHeader = dwOffset && dwOffset < mt.FormatLength();
            BYTE* header = hasSubtitleHeader ? mt.Format() + dwOffset : nullptr;
            const int length = hasSubtitleHeader ? static_cast<int>(mt.FormatLength() - dwOffset) : 0;
            if (mt.subtype == MEDIASUBTYPE_WEBVTT) {
                pRTS->m_textFormat = SubtitleTextFormat::WebVTT;
                pRTS->m_simple = true;
                if (hasSubtitleHeader) {
                    // A dedicated WebVTT track can carry just STYLE blocks. Parse
                    // as a document so unrelated file probes cannot reset the layout.
                    CStringW document = UTF8To16(CStringA(reinterpret_cast<const char*>(header), length));
                    document.TrimLeft(L"\ufeff");
                    if (!SubtitleTextFormats::IsWebVTTHeader(document)) document = L"WEBVTT\n\n" + document;
                    for (const auto& cue : SubtitleTextFormats::ParseWebVTTSample(document, pRTS->m_webVTTContext)) {
                        pRTS->Add(cue.text, true, cue.start, cue.end);
                    }
                }
            } else if (hasSubtitleHeader) {
                // Only the legacy reader needs a BOM to prevent fallback to ANSI.
                static constexpr BYTE bom[] = {0xef, 0xbb, 0xbf};
                constexpr int bomSize = sizeof(bom);
                if (length >= bomSize && !memcmp(header, bom, bomSize)) {
                    pRTS->Open(header, length, DEFAULT_CHARSET, pRTS->m_name);
                } else if (length <= INT_MAX - bomSize) {
                    std::vector<BYTE> utf8(sizeof(bom) + length);
                    memcpy(utf8.data(), bom, sizeof(bom));
                    memcpy(utf8.data() + sizeof(bom), header, length);
                    pRTS->Open(utf8.data(), static_cast<int>(utf8.size()), DEFAULT_CHARSET, pRTS->m_name);
                }
            }

            if (pRTS->m_dstScreenSize == CSize(0, 0)) pRTS->m_dstScreenSize = CSize(384, 288);
            if (mt.subtype != MEDIASUBTYPE_WEBVTT && mt.subtype != MEDIASUBTYPE_UTF8) {
                pRTS->OpenEmbeddedAss(reinterpret_cast<char*>(header), length, mt.subtype == MEDIASUBTYPE_ASS2,
                    pReceivePin, GetGraphFromFilter(m_pFilter));
                if (!hasSubtitleHeader) {
                    XY_LOG_WARN(L"Invalid ASS/SSA subtitle header for '" << pRTS->m_name.GetString() << L"'");
                }
            }
            ret = DEBUG_NEW CTextSubtitleInputPinHepler(pRTS, m_mt);
        }
        else if(mt.subtype == MEDIASUBTYPE_SSF)
        {
            if (!dwOffset || dwOffset >= mt.cbFormat) return nullptr;
            XY_LOG_INFO("Create CSSFInputPinHepler");
            ssf::CRenderer* pSSF = DEBUG_NEW ssf::CRenderer(m_pSubLock);
            pSSF->Open(ssf::MemoryInputStream(mt.pbFormat + dwOffset, mt.cbFormat - dwOffset, false, false), name);
            ret = DEBUG_NEW CSSFInputPinHepler(pSSF, m_mt);
        }
        else if(mt.subtype == MEDIASUBTYPE_VOBSUB)
        {
            XY_LOG_INFO("Create CVobsubInputPinHepler");
            if ((!mt.pbFormat && mt.cbFormat) || dwOffset > mt.cbFormat || mt.cbFormat - dwOffset > INT_MAX)
                return nullptr;
            CVobSubStream* pVSS = DEBUG_NEW CVobSubStream(m_pSubLock);
            pVSS->Open(name, mt.pbFormat ? mt.pbFormat + dwOffset : nullptr, mt.cbFormat - dwOffset);
            ret = DEBUG_NEW CVobsubInputPinHepler(pVSS);
        }
        else if (IsHdmvSub(&mt)) 
        {
            XY_LOG_INFO("Create CHdmvInputPinHepler");
            CRenderedHdmvSubtitle *hdmv_sub = DEBUG_NEW CRenderedHdmvSubtitle(m_pSubLock,
                (mt.subtype == MEDIASUBTYPE_DVB_SUBTITLES) ? ST_DVB : ST_HDMV, name, lcid);
            ret = DEBUG_NEW CHdmvInputPinHepler(hdmv_sub, m_mt);
        }
    }
    else if(mt.majortype == MEDIATYPE_Video)
    {
        CString name = CString(GetPinName(pReceivePin));
        const CSize size = SubtitleVideoSize(mt, pReceivePin);
        if(mt.subtype == MEDIASUBTYPE_DVD_SUBPICTURE)
        {
            XY_LOG_INFO("Create CVobsubInputPinHepler");
            CVobSubStream* pVSS = DEBUG_NEW CVobSubStream(m_pSubLock);
            if (!pVSS) return NULL;
            pVSS->OpenDvd(name, size);
            ret = DEBUG_NEW CVobsubInputPinHepler(pVSS);
        }
        else if(mt.subtype == MEDIASUBTYPE_XSUB)
        {
            XY_LOG_INFO("Create CXSUBInputPinHepler");
            CXSUBSubtitle* pXSUB = DEBUG_NEW CXSUBSubtitle(m_pSubLock, name, 0, size);
            if (!pXSUB) return NULL;
            ret = DEBUG_NEW CXSUBInputPinHepler(pXSUB);
        }
    }

    return ret;
}

HRESULT CSubtitleInputPin::BreakConnect()
{
    CAutoLock cAutoLock(m_pSubLock);
    XY_LOG_DEBUG("");
    if (m_helper)
    {
        RemoveSubStream(m_helper->GetSubStream());
        delete m_helper; m_helper = NULL;
    }
    ASSERT(IsStopped());

    return __super::BreakConnect();
}

STDMETHODIMP CSubtitleInputPin::ReceiveConnection(IPin* pConnector, const AM_MEDIA_TYPE* pmt)
{
    CAutoLock cAutoLock(m_pSubLock);
    XY_LOG_DEBUG(XY_LOG_VAR_2_STR(pConnector)<<XY_LOG_VAR_2_STR(pmt));
	if(m_Connected)
	{
        RemoveSubStream(m_helper->GetSubStream());
        delete m_helper; m_helper = NULL;

        m_Connected->Release();
        m_Connected = NULL;
	}

	return __super::ReceiveConnection(pConnector, pmt);
}

STDMETHODIMP CSubtitleInputPin::NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate)
{
    TRACE_SAMPLE_TIMING(XY_LOG_VAR_2_STR(tStart)<<XY_LOG_VAR_2_STR(tStop)<<XY_LOG_VAR_2_STR(dRate));
    CAutoLock cAutoLock(m_pSubLock);
    if(m_helper)
    {
        m_helper->NewSegment(tStart, tStop, dRate);
        InvalidateSubtitle(-1, m_helper->GetSubStream());
    }
    else
    {
        XY_LOG_WARN("Helper was NOT created yet");
    }
    return __super::NewSegment(tStart, tStop, dRate);
}

interface __declspec(uuid("D3D92BC3-713B-451B-9122-320095D51EA5"))
IMpeg2DemultiplexerTesting :
public IUnknown {
	STDMETHOD(GetMpeg2StreamType)(ULONG* plType) = NULL;
	STDMETHOD(toto)() = NULL;
};

STDMETHODIMP CSubtitleInputPin::Receive(IMediaSample* pSample)
{
    TRACE_SAMPLE_TIMING(__FUNCTIONW__);
    HRESULT hr = __super::Receive(pSample);
    if (hr != S_OK) {
        return hr;
    }

    REFERENCE_TIME tStart, tStop;
    if (m_mt.subtype == MEDIASUBTYPE_XSUB) {
        // XSUB carries absolute times even when the splitter omits sample times.
        tStart = -1;
    } else if (SUCCEEDED(pSample->GetTime(&tStart, &tStop))) {
        tStart += m_tStart;
    } else if (IsHdmvSub(&m_mt) || m_mt.majortype == MEDIATYPE_Text
            || m_mt.subtype == MEDIASUBTYPE_WEBVTT || m_mt.subtype == MEDIASUBTYPE_UTF8) {
        // Bitmap continuations, GAB and WebVTT blocks can carry their own timing.
        tStart = -1;
    } else {
        return S_OK;
    }

    CAutoLock cAutoLock(m_pSubLock);
    if (m_helper)
    {
        hr = m_helper->Receive(pSample, tStart);
        if (hr == S_OK) {
            TRACE_SAMPLE("InvalidateSubtitle :"<<ReftimeToCString(tStart));
            InvalidateSubtitle(tStart, m_helper->GetSubStream());
        }
    }

    return S_OK;
}

STDMETHODIMP CSubtitleInputPin::EndOfStream(void)
{
    HRESULT hr = __super::EndOfStream();

    if (SUCCEEDED(hr)) {
        CAutoLock cAutoLock(m_pSubLock);
        if (m_helper)
        {
            m_helper->EndOfStream();
        }
        else
        {
            ASSERT(0);
        }
    }

    return hr;
}

bool CSubtitleInputPin::IsHdmvSub(const CMediaType* pmt)
{
	return pmt->majortype == MEDIATYPE_Subtitle && (pmt->subtype == MEDIASUBTYPE_HDMVSUB ||			// Blu ray presentation graphics
			pmt->subtype == MEDIASUBTYPE_DVB_SUBTITLES ||	// DVB subtitles
			(pmt->subtype == MEDIASUBTYPE_NULL && pmt->formattype == FORMAT_SubtitleInfo)) // Workaround : support for Haali PGS
		   ? true
		   : false;
}

ISubStream* CSubtitleInputPin::GetSubStream()
{
    CAutoLock cAutoLock(m_pSubLock);
    return m_helper ? m_helper->GetSubStream() : NULL;
}
