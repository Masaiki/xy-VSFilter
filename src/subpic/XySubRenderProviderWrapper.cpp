#include "stdafx.h"
#include "XySubRenderProviderWrapper.h"
#include <memory>

#if ENABLE_XY_LOG_RENDERER_REQUEST2
#  define TRACE_RENDERER_REQUEST(msg) XY_LOG_TRACE(msg)
#  define TRACE_RENDERER_REQUEST_TIMING(msg) XY_AUTO_TIMING(msg)
#else
#  define TRACE_RENDERER_REQUEST(msg)
#  define TRACE_RENDERER_REQUEST_TIMING(msg)
#endif

XySubRenderProviderWrapper::XySubRenderProviderWrapper( ISubPicProviderEx *provider
    , HRESULT* phr/*=NULL*/ )
    : CUnknown(NAME("XySubRenderProviderWrapper"), NULL, phr)
    , m_provider(provider)
    , m_consumer(NULL)
    , m_original_video_size(0, 0)
    , m_use_dst_alpha(false)
{
    HRESULT hr = NOERROR;
    if (!provider)
    {
        hr = E_INVALIDARG;
    }

    if (phr)
    {
        *phr = hr;
    }
}

STDMETHODIMP XySubRenderProviderWrapper::NonDelegatingQueryInterface( REFIID riid, void** ppv )
{
    return
        QI(IXySubRenderProvider)
        __super::NonDelegatingQueryInterface(riid, ppv);
}

STDMETHODIMP XySubRenderProviderWrapper::Connect( IXyOptions *consumer )
{
    HRESULT hr = NOERROR;
    if (consumer)
    {
        hr = m_consumer != consumer ? S_OK : S_FALSE;
        m_consumer = consumer;
    }
    else
    {
        hr = E_INVALIDARG;
    }
    return hr;
}

namespace {
template<class Provider>
struct UnlockSubPicProvider
{
    Provider* provider;
    ~UnlockSubPicProvider() { provider->Unlock(); }
};
}

STDMETHODIMP XySubRenderProviderWrapper::RequestFrame( IXySubRenderFrame**subRenderFrame, REFERENCE_TIME now  )
{
    double fps;
    CheckPointer(subRenderFrame, E_POINTER);
    *subRenderFrame = NULL;
    if (!m_consumer) return VFW_E_NOT_CONNECTED;

    HRESULT hr = m_consumer->XyGetDouble(DirectVobSubXyOptions::DOUBLE_FPS, &fps);
    if (FAILED(hr))
    {
        XY_LOG_ERROR("Failed to get fps. "<<XY_LOG_VAR_2_STR(hr));
        return hr;
    }

    CSize original_video_size(0, 0);
    bool use_dst_alpha = false;
    ASSERT(m_consumer);
    hr = m_consumer->XyGetSize(DirectVobSubXyOptions::SIZE_ORIGINAL_VIDEO, &original_video_size);
    if (FAILED(hr)) return hr;
    hr = m_consumer->XyGetBool(DirectVobSubXyOptions::BOOL_SUB_FRAME_USE_DST_ALPHA, &use_dst_alpha);
    if (FAILED(hr)) return hr;

    if (m_original_video_size!=original_video_size
        || m_use_dst_alpha!=use_dst_alpha)
    {
        if (m_use_dst_alpha==use_dst_alpha)
        {
            XY_LOG_WARN("Original video size changed from "<<m_original_video_size<<" to "<<original_video_size);
        }
        else
        {
            XY_LOG_INFO("'Use dst alpha' option changed from "<<m_use_dst_alpha<<" to "<<use_dst_alpha);
        }
        Invalidate();
        m_original_video_size = original_video_size;
        m_use_dst_alpha = use_dst_alpha;
    }
    if(!m_pSubPic)
    {
        if (!m_allocator)
        {
            ResetAllocator();
        }
    }

    hr = m_provider->Lock();
    if (FAILED(hr)) return hr;
    const UnlockSubPicProvider<ISubPicProviderEx> unlock{m_provider};
    POSITION pos = m_provider->GetStartPosition(now, fps);
    if (!pos)
    {
        return S_FALSE;
    }
    REFERENCE_TIME start = m_provider->GetStart(pos, fps);
    REFERENCE_TIME stop = m_provider->GetStop(pos, fps); //fixme: have to get start stop twice
    if (!(start <= now && now < stop))
    {
        return S_FALSE;
    }

    hr = Render( now, pos, fps );
    if (FAILED(hr))
    {
        return hr;
    }
    if (m_xy_sub_render_frame)
    {
        *subRenderFrame = m_xy_sub_render_frame;
        (*subRenderFrame)->AddRef();
    }

    return hr;
}

HRESULT XySubRenderProviderWrapper::Render( REFERENCE_TIME now, POSITION pos, double fps )
{
    if(m_pSubPic && m_pSubPic->GetStart() <= now && now < m_pSubPic->GetStop())
    {
        return S_OK;
    }
    HRESULT hr = E_FAIL;

    //should always re-alloc one for the old be in used by the consumer
    m_pSubPic = NULL;
    ASSERT(m_allocator);
    if(FAILED(m_allocator->AllocDynamicEx(&m_pSubPic))) {
        XY_LOG_ERROR("Failed to allocate subpic");
        return E_FAIL;
    }
    ASSERT(m_pSubPic);

    CMemSubPic * mem_subpic = dynamic_cast<CMemSubPic*>((ISubPicEx *)m_pSubPic);
    ASSERT(mem_subpic);
    SubPicDesc spd;
    if(SUCCEEDED(m_pSubPic->Lock(spd)))
    {
        CAtlList<CRect> rectList;
        DWORD color = 0xFF000000;
        if(SUCCEEDED(m_pSubPic->ClearDirtyRect(color)))
        {
            hr = m_provider->RenderEx(spd, now, fps, rectList);

            if (!m_provider->IsAnimated(pos))
            {
                REFERENCE_TIME start = m_provider->GetStart(pos, fps);
                REFERENCE_TIME stop = m_provider->GetStop(pos, fps);
                XY_LOG_TRACE(XY_LOG_VAR_2_STR(start)<<XY_LOG_VAR_2_STR(stop));
                m_pSubPic->SetStart(start);
                m_pSubPic->SetStop(stop);
            }
            else
            {
                m_pSubPic->SetStart(now);
                m_pSubPic->SetStop(now+1);
            }
        }
        else
        {
            rectList.AddHead(CRect(CPoint(0,0),m_original_video_size));
            XY_LOG_ERROR("Failed to clear subpic!");
        }
        hr = m_pSubPic->UnlockEx(&rectList);
        ASSERT(SUCCEEDED(hr));
        if (FAILED(hr))
        {
            XY_LOG_ERROR("Failed to unlock subpic. "<<XY_LOG_VAR_2_STR(hr));
        }
        CRect dirty_rect;
        hr = m_pSubPic->GetDirtyRect(&dirty_rect);
        ASSERT(SUCCEEDED(hr));
        if (!dirty_rect.IsRectEmpty())
        {
            if (!m_use_dst_alpha)
            {
                hr = mem_subpic->FlipAlphaValue(dirty_rect);//fixme: mem_subpic.type is now MSP_RGBA_F, not MSP_RGBA
                ASSERT(SUCCEEDED(hr));
                if (FAILED(hr))
                {
                    XY_LOG_ERROR("Failed. "<<XY_LOG_VAR_2_STR(hr));
                    return hr;
                }
            }
        }
        else
        {
            hr = S_FALSE;
        }
    }

    if (hr == S_OK)
    {
        CRect video_rect(CPoint(0,0), m_original_video_size);
        m_xy_sub_render_frame = DEBUG_NEW XySubRenderFrameWrapper(mem_subpic, video_rect, video_rect,
            now, m_use_dst_alpha ? XY_CS_ARGB : XY_CS_ARGB_F, &hr);
    }
    else
    {
        m_xy_sub_render_frame = NULL;
    }
    return hr;
}

HRESULT XySubRenderProviderWrapper::ResetAllocator()
{
    const int MAX_SUBPIC_QUEUE_LENGTH = 1;

    m_allocator = DEBUG_NEW CPooledSubPicAllocator(MSP_RGB32, m_original_video_size, MAX_SUBPIC_QUEUE_LENGTH + 1);
    ASSERT(m_allocator);

    m_allocator->SetCurSize(m_original_video_size);
    m_allocator->SetCurVidRect(CRect(CPoint(0,0),m_original_video_size));
    return S_OK;
}

STDMETHODIMP XySubRenderProviderWrapper::Invalidate( REFERENCE_TIME rtInvalidate /*= -1*/ )
{
    if (m_pSubPic )
    {
        if (rtInvalidate == -1 || m_pSubPic->GetStart() >= rtInvalidate) {
            m_pSubPic = NULL;

            //fix me: important!
            m_xy_sub_render_frame = NULL;
            m_allocator = NULL;
        }
        else if (m_pSubPic->GetStop()>rtInvalidate)
        {
            m_pSubPic->SetStop(rtInvalidate);
        }
    }

    return S_OK;
}

//
// XySubRenderProviderWrapper2
//
XySubRenderProviderWrapper2::XySubRenderProviderWrapper2( ISubPicProviderEx2 *provider
    , HRESULT* phr/*=NULL*/ )
    : CUnknown(NAME("XySubRenderProviderWrapper2"), NULL, phr)
    , m_provider(provider)
    , m_consumer(NULL)
    , m_start(0), m_stop(0)
{
    HRESULT hr = NOERROR;
    if (!provider)
    {
        hr = E_INVALIDARG;
    }

    if (phr)
    {
        *phr = hr;
    }
}

STDMETHODIMP XySubRenderProviderWrapper2::NonDelegatingQueryInterface( REFIID riid, void** ppv )
{
    return
        QI(IXySubRenderProvider)
        __super::NonDelegatingQueryInterface(riid, ppv);
}

STDMETHODIMP XySubRenderProviderWrapper2::Connect( IXyOptions *consumer )
{
    HRESULT hr = NOERROR;
    if (consumer)
    {
        hr = m_consumer != consumer ? S_OK : S_FALSE;
        m_consumer = consumer;
    }
    else
    {
        hr = E_INVALIDARG;
    }
    return hr;
}

HRESULT XySubRenderProviderWrapper2::Params::Read(IXyOptions* consumer)
{
    HRESULT hr = consumer->XyGetDouble(DirectVobSubXyOptions::DOUBLE_FPS, &fps);
    if (FAILED(hr))
    {
        XY_LOG_ERROR("Failed to get fps. "<<XY_LOG_VAR_2_STR(hr));
        return hr;
    }
    hr = consumer->XyGetRect(DirectVobSubXyOptions::RECT_VIDEO_OUTPUT, &output_rect);
    if (FAILED(hr)) return hr;
    hr = consumer->XyGetRect(DirectVobSubXyOptions::RECT_SUBTITLE_TARGET, &subtitle_target_rect);
    if (FAILED(hr)) return hr;
    ASSERT(output_rect.Width()<=subtitle_target_rect.Width() && output_rect.Height()<=subtitle_target_rect.Height());
    hr = consumer->XyGetSize(DirectVobSubXyOptions::SIZE_LAYOUT_WITH, &original_video_size);
    if (FAILED(hr)) return hr;
    hr = consumer->XyGetInt(DirectVobSubXyOptions::INT_MAX_BITMAP_COUNT2, &max_bitmap_count);
    if (FAILED(hr)) return hr;
    hr = consumer->XyGetBool(DirectVobSubXyOptions::BOOL_SUB_FRAME_USE_DST_ALPHA, &use_dst_alpha);
    if (FAILED(hr)) return hr;
    bool render_to_original_video_size = false;
    hr = consumer->XyGetBool(DirectVobSubXyOptions::BOOL_RENDER_TO_ORIGINAL_VIDEO_SIZE, &render_to_original_video_size);
    if (FAILED(hr)) return hr;

    if (render_to_original_video_size)
    {
        output_rect = CRect(CPoint(), original_video_size);
        subtitle_target_rect = output_rect;
    }

    return S_OK;
}

STDMETHODIMP XySubRenderProviderWrapper2::RequestFrame( IXySubRenderFrame**subRenderFrame, REFERENCE_TIME now )
{
    CheckPointer(subRenderFrame, E_POINTER);
    *subRenderFrame = NULL;
    if (!m_consumer) return VFW_E_NOT_CONNECTED;
    Params params;
    HRESULT hr = params.Read(m_consumer);
    if (FAILED(hr)) return hr;
    if (m_xy_sub_render_frame && m_params == params && m_start <= now && now < m_stop) {
        m_xy_sub_render_frame.CopyTo(subRenderFrame);
        return S_FALSE;
    }

    hr = m_provider->Lock();
    if (FAILED(hr)) return hr;
    const UnlockSubPicProvider<ISubPicProviderEx2> unlock{m_provider};
    POSITION pos = m_provider->GetStartPosition(now, params.fps);
    if (!pos) return S_FALSE;
    REFERENCE_TIME start, stop;
    m_provider->GetStartStop(pos, params.fps, start, stop);
    if (now < start || now >= stop) return S_FALSE;

    CComQIPtr<ISubPicProviderEx3> provider3 = m_provider;
    if (provider3)
        hr = provider3->SetMaxBitmapCount(params.max_bitmap_count);

    CComPtr<IXySubRenderFrame> frame;
    if (SUCCEEDED(hr)) {
        const int format = params.use_dst_alpha ? MSP_RGBA : MSP_RGBA_F;
        hr = m_provider->RenderEx(&frame, format, params.output_rect, params.subtitle_target_rect,
                                  params.original_video_size, now, params.fps);
    }
    // Legacy discovers animation while parsing the active segment.
    if (frame && m_provider->IsAnimated(pos)) {
        start = now;
        stop = now + 1;
    }
    if (FAILED(hr) || !frame) return hr;

    int count = 0;
    hr = frame->GetBitmapCount(&count);
    if (FAILED(hr)) return hr;
    if (count > params.max_bitmap_count) {
        try {
            hr = CombineBitmaps(frame, params, count);
        } catch (const std::bad_alloc&) {
            return E_OUTOFMEMORY;
        }
        if (FAILED(hr)) return hr;
    }

    m_params = params;
    m_start = start;
    m_stop = stop;
    m_xy_sub_render_frame = frame;
    return frame.CopyTo(subRenderFrame);
}

STDMETHODIMP XySubRenderProviderWrapper2::Invalidate( REFERENCE_TIME rtInvalidate /*= -1*/ )
{
    if (rtInvalidate == -1 || m_start >= rtInvalidate)
    {
        m_xy_sub_render_frame = NULL;
        m_start = m_stop = 0;
    }
    else if (m_stop>rtInvalidate)
    {
        m_stop = rtInvalidate;
    }

    return S_OK;
}

// Legacy groups are disjoint. Allocate only their visible union and leave the
// gaps transparent in the alpha convention requested by the consumer.
HRESULT XySubRenderProviderWrapper2::CombineBitmaps(CComPtr<IXySubRenderFrame>& frame,
    const Params& params, int count)
{
    CRect bounds(0, 0, 0, 0);
    for (int i = 0; i < count; ++i) {
        CPoint pos;
        CSize size;
        HRESULT hr = frame->GetBitmap(i, nullptr, &pos, &size, nullptr, nullptr);
        if (FAILED(hr)) return hr;
        bounds |= CRect(pos, size) & params.subtitle_target_rect;
    }

    const auto space = params.use_dst_alpha ? XY_CS_ARGB : XY_CS_ARGB_F;
    const XySubRenderFrameConfig config(space, params.output_rect, params.subtitle_target_rect);
    CComPtr<XySubRenderFrame> combined = DEBUG_NEW XySubRenderFrame(config, 1);
    if (!bounds.IsRectEmpty()) {
        auto bitmap = std::make_shared<XyBitmap>(config.ToLocal(bounds), space);
        for (int i = 0; i < count; ++i) {
            CPoint pos;
            CSize size;
            LPCVOID pixels;
            int pitch;
            HRESULT hr = frame->GetBitmap(i, nullptr, &pos, &size, &pixels, &pitch);
            if (FAILED(hr)) return hr;
            const CRect visible = CRect(pos, size) & bounds;
            if (visible.IsRectEmpty()) continue;
            const BYTE* src = static_cast<const BYTE*>(pixels)
                + (visible.top - pos.y) * pitch + (visible.left - pos.x) * 4;
            BYTE* dst = bitmap->plans[0] + (visible.top - bounds.top) * bitmap->pitch
                + (visible.left - bounds.left) * 4;
            for (int y = 0; y < visible.Height(); ++y)
                memcpy(dst + y * bitmap->pitch, src + y * pitch, visible.Width() * 4);
        }
        combined->AddBitmap(bitmap);
    }
    frame = combined;
    return S_OK;
}
