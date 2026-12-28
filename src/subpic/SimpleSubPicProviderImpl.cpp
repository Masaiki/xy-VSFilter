#include "stdafx.h"
#include "SimpleSubPicProviderImpl.h"
#include "SimpleSubPicWrapper.h"
#include "../subtitles/xy_bitmap.h"
#include "SimpleSubpicImpl.h"
#include "PooledSubPic.h"
#include "IDirectVobSubXy.h"

//////////////////////////////////////////////////////////////////////////
//
// SimpleSubPicProvider
// 

SimpleSubPicProvider::SimpleSubPicProvider( int alpha_blt_dst_type, SIZE spd_size, IXyOptions *consumer
    , HRESULT* phr/*=NULL*/ )
    : CUnknown(NAME("CSubPicQueueImpl"), NULL)
    , m_alpha_blt_dst_type(alpha_blt_dst_type)
    , m_spd_size(spd_size)
    , m_rtNow(0)
    , m_fps(25.0)
    , m_consumer(consumer)
{
    if(phr) {
        *phr = consumer ? S_OK : E_INVALIDARG;
    }
}

SimpleSubPicProvider::~SimpleSubPicProvider()
{

}

STDMETHODIMP SimpleSubPicProvider::NonDelegatingQueryInterface( REFIID riid, void** ppv )
{
    return
        QI(ISimpleSubPicProvider)
        __super::NonDelegatingQueryInterface(riid, ppv);
}

STDMETHODIMP SimpleSubPicProvider::SetSubPicProvider( IUnknown* subpic_provider )
{
    CComQIPtr<ISubPicProviderEx2> provider = subpic_provider;
    if (subpic_provider && !provider) return E_NOTIMPL;

    int format = -1;
    if (provider) {
        for (int type : {MSP_AYUV_PLANAR, MSP_AYUV, MSP_XY_AUYV, MSP_RGBA}) {
            if (IsSpdColorTypeSupported(type) && provider->IsColorTypeSupported(type)) {
                format = type;
                break;
            }
        }
        if (format == -1) return E_NOTIMPL;
    }

    CComPtr<ISubPicProviderEx2> previous;
    CAutoLock lock(&m_csLock);
    previous.Attach(m_pSubPicProviderEx.Detach());
    m_pSubPicProviderEx = provider;
    m_spd_type = format;
    return Invalidate();
}

STDMETHODIMP SimpleSubPicProvider::GetSubPicProvider( IUnknown** subpic_provider )
{
    if(!subpic_provider) {
        return E_POINTER;
    }

    CAutoLock lock(&m_csLock);
    *subpic_provider = nullptr;

    if(m_pSubPicProviderEx) {
        *subpic_provider = m_pSubPicProviderEx;
        (*subpic_provider)->AddRef();
    }

    return !!*subpic_provider ? S_OK : E_FAIL;
}

STDMETHODIMP SimpleSubPicProvider::SetFPS( double fps )
{
    CAutoLock lock(&m_csLock);
    if (m_fps != fps) {
        m_fps = fps;
        Invalidate();
    }
    return S_OK;
}

STDMETHODIMP SimpleSubPicProvider::SetTime( REFERENCE_TIME rtNow )
{
    CAutoLock lock(&m_csLock);
    m_rtNow = rtNow;

    return S_OK;
}

STDMETHODIMP SimpleSubPicProvider::Invalidate( REFERENCE_TIME rtInvalidate /*= -1*/ )
{
    CAutoLock cQueueLock(&m_csLock);
    if (m_pSubPic && (rtInvalidate == -1 || m_subpic_stop >= rtInvalidate))
    {
        m_pSubPic = NULL;
    }
    return S_OK;
}

STDMETHODIMP_(bool) SimpleSubPicProvider::LookupSubPic( REFERENCE_TIME now /*[in]*/, ISimpleSubPic** output_subpic /*[out]*/ )
{    
    if(output_subpic!=NULL)
    {
        *output_subpic = NULL;
        CComPtr<IXySubRenderFrame> temp = NULL;
        bool result = LookupSubPicEx(now, &temp);
        if (result && temp)
        {
            (*output_subpic = DEBUG_NEW SimpleSubpic(temp, m_alpha_blt_dst_type))->AddRef();
        }
        return result;
    }
    return false;
}

STDMETHODIMP SimpleSubPicProvider::GetStats( int& nSubPics, REFERENCE_TIME& rtNow, REFERENCE_TIME& rtStart, REFERENCE_TIME& rtStop )
{
    CAutoLock cAutoLock(&m_csLock);

    nSubPics = 0;
    rtNow = m_rtNow;
    rtStart = rtStop = 0;

    if(m_pSubPic)
    {
        nSubPics = 1;
        rtStart = m_subpic_start;
        rtStop = m_subpic_stop;
    }

    return S_OK;
}

STDMETHODIMP SimpleSubPicProvider::GetStats( int nSubPic, REFERENCE_TIME& rtStart, REFERENCE_TIME& rtStop )
{
    CAutoLock cAutoLock(&m_csLock);

    if(!m_pSubPic || nSubPic != 0)
        return E_INVALIDARG;

    rtStart = m_subpic_start;
    rtStop = m_subpic_stop;

    return S_OK;
}

bool SimpleSubPicProvider::LookupSubPicEx(REFERENCE_TIME now, IXySubRenderFrame** output)
{
    if (!output) return false;
    *output = nullptr;

    CComPtr<ISubPicProviderEx2> provider;
    double fps;
    int format;
    {
        CAutoLock lock(&m_csLock);
        if (m_pSubPic && m_subpic_start <= now && now < m_subpic_stop) {
            m_pSubPic.CopyTo(output);
            return true;
        }
        provider = m_pSubPicProviderEx;
        if (!provider) return false;
        fps = m_fps;
        format = m_spd_type;
    }

    // The host lock keeps the provider and cache stable across rendering.
    REFERENCE_TIME start = 0, stop = 0;
    auto frame = RenderFrame(provider, now, fps, format, start, stop);
    if (!frame) return false;

    CAutoLock lock(&m_csLock);
    m_subpic_start = start;
    m_subpic_stop = stop;
    m_pSubPic = frame;
    *output = frame.Detach();
    return true;
}

CComPtr<IXySubRenderFrame> SimpleSubPicProvider::RenderFrame(ISubPicProviderEx2* provider, REFERENCE_TIME now,
                                                            double fps, int format, REFERENCE_TIME& start,
                                                            REFERENCE_TIME& stop)
{
    ASSERT(m_consumer);
    if (FAILED(provider->Lock())) return {};
    struct UnlockProvider {
        ISubPicProviderEx2* provider;
        ~UnlockProvider() { provider->Unlock(); }
    } unlock{provider};

    const POSITION pos = provider->GetStartPosition(now, fps);
    if (!pos) return {};
    provider->GetStartStop(pos, fps, start, stop);
    if (now < start || now >= stop) return {};

    SIZE layout;
    if (FAILED(m_consumer->XyGetSize(DirectVobSubXyOptions::SIZE_LAYOUT_WITH, &layout))) return {};
    if (CComQIPtr<ISubPicProviderEx3> provider3 = provider) {
        int maxBitmapCount = 1;
        if (FAILED(m_consumer->XyGetInt(DirectVobSubXyOptions::INT_MAX_BITMAP_COUNT2, &maxBitmapCount))) {
            // Legacy consumers composite into the video and do not expose this option.
            maxBitmapCount = 1;
        }
        provider3->SetMaxBitmapCount(maxBitmapCount);
    }

    const CRect bounds(CPoint(), m_spd_size);
    CComPtr<IXySubRenderFrame> frame;
    if (FAILED(provider->RenderEx(&frame, format, bounds, bounds, layout, now, fps))) return {};
    // The legacy renderer discovers animation while preparing the active segment.
    if (frame && provider->IsAnimated(pos)) {
        start = now;
        stop = now + 1;
    }
    return frame;
}

bool SimpleSubPicProvider::IsSpdColorTypeSupported( int type )
{
    if( (type==MSP_RGBA) 
        ||
        (type==MSP_XY_AUYV &&  m_alpha_blt_dst_type == MSP_YUY2)
        ||
        (type==MSP_AYUV &&  m_alpha_blt_dst_type == MSP_AYUV)//ToDo: fix me MSP_AYUV 
        ||
        (type==MSP_AYUV_PLANAR && (m_alpha_blt_dst_type == MSP_IYUV ||
                                    m_alpha_blt_dst_type == MSP_YV12 ||
                                    m_alpha_blt_dst_type == MSP_P010 ||
                                    m_alpha_blt_dst_type == MSP_P016 ||
                                    m_alpha_blt_dst_type == MSP_NV12 ||
                                    m_alpha_blt_dst_type == MSP_NV21)) )
    {
        return true;
    }
    return false;
}

//////////////////////////////////////////////////////////////////////////
//
// SimpleSubPicProvider2
//

SimpleSubPicProvider2::SimpleSubPicProvider2( int alpha_blt_dst_type, SIZE max_size, SIZE cur_size, RECT video_rect, 
    IXyOptions *consumer, HRESULT* phr/*=NULL*/)
    : CUnknown(NAME("SimpleSubPicProvider2"), NULL)
    , m_alpha_blt_dst_type(alpha_blt_dst_type)
    , m_max_size(max_size)
    , m_cur_size(cur_size)
    , m_video_rect(video_rect)
    , m_now(0)
    , m_fps(25.0)
    , m_consumer(consumer)
{
    if (phr)
    {
        *phr= consumer ? S_OK : E_INVALIDARG;
    }
    m_ex_provider = NULL;
    m_old_provider = NULL;
    m_cur_provider = NULL;
}

SimpleSubPicProvider2::~SimpleSubPicProvider2()
{
    delete m_ex_provider;
    delete m_old_provider;
}

STDMETHODIMP SimpleSubPicProvider2::NonDelegatingQueryInterface( REFIID riid, void** ppv )
{
    return
        QI(ISimpleSubPicProvider)
        __super::NonDelegatingQueryInterface(riid, ppv);
}

STDMETHODIMP SimpleSubPicProvider2::SetSubPicProvider( IUnknown* subpic_provider )
{
    const int MAX_SUBPIC_QUEUE_LENGTH = 1;

    if (subpic_provider!=NULL)
    {
        HRESULT hr;
        CComQIPtr<ISubPicProviderEx2> tmp = subpic_provider;
        if (tmp)
        {
            m_cur_provider = NULL;
            delete m_old_provider;
            m_old_provider = NULL;
            if (!m_ex_provider)
            {
                m_ex_provider = DEBUG_NEW SimpleSubPicProvider(m_alpha_blt_dst_type, m_cur_size, m_consumer, &hr);
                m_ex_provider->SetFPS(m_fps);
                m_ex_provider->SetTime(m_now);
            }
            if (m_ex_provider==NULL)
            {
                ASSERT(m_ex_provider!=NULL);
                return E_FAIL;
            }
            m_cur_provider = m_ex_provider;
        }
        else
        {
            m_cur_provider = NULL;
            delete m_ex_provider;
            m_ex_provider = NULL;
            if (!m_old_provider)
            {
                CComPtr<ISubPicExAllocator> pSubPicAllocator = DEBUG_NEW CPooledSubPicAllocator(m_alpha_blt_dst_type, 
                    m_max_size, MAX_SUBPIC_QUEUE_LENGTH + 1);
                ASSERT(pSubPicAllocator);
                pSubPicAllocator->SetCurSize(m_cur_size);
                pSubPicAllocator->SetCurVidRect(m_video_rect);
                m_old_provider = DEBUG_NEW CSubPicQueueNoThread(pSubPicAllocator, &hr);
                m_old_provider->SetFPS(m_fps);
                m_old_provider->SetTime(m_now);
                if (FAILED(hr) || m_old_provider==NULL)
                {
                    ASSERT(SUCCEEDED(hr));
                    return hr;
                }
            }
            m_cur_provider = m_old_provider;
        }
        return m_cur_provider->SetSubPicProvider(subpic_provider);
    }
    else
    {
        if (m_cur_provider!=NULL)
        {
            m_cur_provider->SetSubPicProvider(NULL);
        }
        m_cur_provider = NULL;
    }
    return S_OK;
}

STDMETHODIMP SimpleSubPicProvider2::GetSubPicProvider( IUnknown** subpic_provider )
{
    if (!m_cur_provider)
    {
        return S_FALSE;
    }
    return m_cur_provider->GetSubPicProvider(subpic_provider);
}

STDMETHODIMP SimpleSubPicProvider2::SetFPS( double fps )
{
    m_fps = fps;
    if (!m_cur_provider)
    {
        return S_FALSE;
    }
    return m_cur_provider->SetFPS(fps);
}

STDMETHODIMP SimpleSubPicProvider2::SetTime( REFERENCE_TIME rtNow )
{
    m_now = rtNow;
    if (!m_cur_provider)
    {
        return S_FALSE;
    }
    return m_cur_provider->SetTime(rtNow);
}

STDMETHODIMP SimpleSubPicProvider2::Invalidate( REFERENCE_TIME rtInvalidate /*= -1*/ )
{
    //ASSERT(m_cur_provider);
    if (!m_cur_provider)
    {
        return S_FALSE;
    }
    return m_cur_provider->Invalidate(rtInvalidate);
}

STDMETHODIMP_(bool) SimpleSubPicProvider2::LookupSubPic( REFERENCE_TIME now /*[in]*/, ISimpleSubPic** output_subpic/*[out]*/ )
{
    if (!m_cur_provider)
    {
        return false;
    }
    return m_cur_provider->LookupSubPic(now, output_subpic);
}

STDMETHODIMP SimpleSubPicProvider2::GetStats( int& nSubPics, REFERENCE_TIME& rtNow, REFERENCE_TIME& rtStart, REFERENCE_TIME& rtStop )
{
    nSubPics = 0;
    if (!m_cur_provider)
    {
        return S_FALSE;
    }
    return m_cur_provider->GetStats(nSubPics, rtNow, rtStart, rtStop);
}

STDMETHODIMP SimpleSubPicProvider2::GetStats( int nSubPic, REFERENCE_TIME& rtStart, REFERENCE_TIME& rtStop )
{
    if (!m_cur_provider)
    {
        return S_FALSE;
    }
    return m_cur_provider->GetStats(nSubPic, rtStart, rtStop);
}
