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

#pragma once

// DirectShow distinguishes untimed samples from samples with only a start.
// GetTime supplies a synthetic one-tick stop for the latter, not a frame duration.
struct VideoSampleTime
{
    REFERENCE_TIME start = 0;
    REFERENCE_TIME stop = 0;
    HRESULT status;

    explicit VideoSampleTime(IMediaSample* sample) : status(sample->GetTime(&start, &stop)) {}
    bool HasStart() const { return status == S_OK || status == VFW_S_NO_STOP_TIME; }
    REFERENCE_TIME Duration() const { return status == S_OK && stop > start ? stop - start : 0; }

    HRESULT CopyTo(IMediaSample* sample)
    {
        return sample->SetTime(HasStart() ? &start : nullptr, status == S_OK ? &stop : nullptr);
    }
};

struct OutputFormatBase
{
    const GUID* subtype; 
    WORD biPlanes, biBitCount; 
    DWORD biCompression;
};

typedef int ColorSpaceId;
enum ColorSpaceDir
{
    INPUT_COLOR_SPACE = 0,
    OUTPUT_COLOR_SPACE = 1
};
CString GetColorSpaceName(ColorSpaceId colorSpace, ColorSpaceDir inputOrOutput);
void BlendHighDepthOsd(BYTE* line, const BYTE* text, int width, const GUID& subtype);
UINT GetOutputColorSpaceNumber();
UINT GetInputColorSpaceNumber();

class CBaseVideoFilter : public CTransformFilter
{
private:
    HRESULT Receive(IMediaSample* pIn);
	HRESULT ReconnectOutput(int w, int h);
    UINT SelectOutputFormats(ColorSpaceId* order, UINT count);
    HRESULT GetReconnectType(const CMediaType& output, CMediaType& desired);
    HRESULT BuildOutputType(int index, bool videoInfo2, CMediaType* pmt);
    HRESULT UpdateColorInfo(IMediaSample* sample);
    HRESULT CopyExtendedYuv(BYTE* dst, const BYTE* src, const BITMAPINFOHEADER& in);
    bool m_checkColorInfo = false;

	// these are private for a reason, don't bother them
	DWORD m_win, m_hin, m_arxin, m_aryin;
	DWORD m_wout, m_hout, m_arxout, m_aryout;

	long m_cBuffers;

protected:
	CCritSec m_csReceive;
    bool m_followUpstreamOrder = true;

	int m_w, m_h, m_arx, m_ary;

    static const int MAX_COLOR_SPACE_NUM = 256;
    const GUID* m_inputFmt[MAX_COLOR_SPACE_NUM];
    int m_inputFmtCount;

    const OutputFormatBase* m_outputFmt[MAX_COLOR_SPACE_NUM];
    int m_outputFmtCount;

	HRESULT GetDeliveryBuffer(int w, int h, IMediaSample** ppOut);
	HRESULT CopyBuffer(BYTE* pOut, BYTE* pIn, int w, int h, int pitchIn, const GUID& subtype, bool fInterlaced = false);
	HRESULT CopyBuffer(BYTE* pOut, BYTE** ppIn, int w, int h, int pitchIn, const GUID& subtype, bool fInterlaced = false);

	virtual void GetOutputSize(int& w, int& h, int& arx, int& ary) {}
	virtual HRESULT Transform(IMediaSample* pIn) = 0;
	virtual HRESULT IsVideoInterlaced() {return false;}

    // InitVideoFrame provides scratch space for the full output layout when
    // dimensions differ. Otherwise bits borrows the input for this sample only.
    HRESULT PrepareVideoFrame(IMediaSample* sample, const BITMAPINFOHEADER& input, BYTE* scratch, BYTE*& bits);
    void InitInputColorSpaces();
    void InitOutputColorSpaces();
    virtual void GetInputColorspaces(ColorSpaceId *preferredOrder, UINT *count);
    virtual void GetOutputColorspaces(ColorSpaceId *preferredOrder, UINT *count);
    HRESULT ReconnectInputIfNeeded();
    int GetInputSubtypePosition(const GUID& subtype);
    int GetOutputSubtypePosition( const GUID& subtype, int startPos =0 );    
public:
	CBaseVideoFilter(TCHAR* pName, LPUNKNOWN lpunk, HRESULT* phr, REFCLSID clsid, long cBuffers = 1);
	virtual ~CBaseVideoFilter();

	int GetPinCount();
	CBasePin* GetPin(int n);

    HRESULT CheckInputType(const CMediaType* mtIn);
	HRESULT CheckOutputType(const CMediaType& mtOut);
    HRESULT CheckTransform(const CMediaType* mtIn, const CMediaType* mtOut);
    HRESULT DecideBufferSize(IMemAllocator* pAllocator, ALLOCATOR_PROPERTIES* pProperties);
    HRESULT GetMediaType(int iPosition, CMediaType* pMediaType);    
	HRESULT SetMediaType(PIN_DIRECTION dir, const CMediaType* pmt);
    
    friend class CBaseVideoOutputPin;
};

class CBaseVideoInputAllocator : public CMemAllocator
{
	CMediaType m_mt;

protected:
	HRESULT Alloc(void);

public:
	CBaseVideoInputAllocator(HRESULT* phr);
	void SetMediaType(const CMediaType& mt);
	STDMETHODIMP GetBuffer(IMediaSample** ppBuffer, REFERENCE_TIME* pStartTime, REFERENCE_TIME* pEndTime, DWORD dwFlags);
};

class CBaseVideoInputPin : public CTransformInputPin
{
	CBaseVideoInputAllocator* m_pAllocator;

public:
	CBaseVideoInputPin(TCHAR* pObjectName, CBaseVideoFilter* pFilter, HRESULT* phr, LPCWSTR pName);
	~CBaseVideoInputPin();

	STDMETHODIMP GetAllocator(IMemAllocator** ppAllocator);
	STDMETHODIMP ReceiveConnection(IPin* pConnector, const AM_MEDIA_TYPE* pmt);
};

class CBaseVideoOutputPin : public CTransformOutputPin
{
public:
	CBaseVideoOutputPin(TCHAR* pObjectName, CBaseVideoFilter* pFilter, HRESULT* phr, LPCWSTR pName);

    STDMETHODIMP Connect(IPin* receivePin, const AM_MEDIA_TYPE* type) override;
    HRESULT CheckMediaType(const CMediaType* mtOut);
    //STDMETHODIMP EnumMediaTypes( IEnumMediaTypes **ppEnum );

    HRESULT CompleteConnect(IPin *pReceivePin);
protected:
    CBaseVideoFilter * m_pFilter;
};
