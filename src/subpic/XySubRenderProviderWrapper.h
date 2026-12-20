#pragma once

#include "XySubRenderIntf.h"

interface ISubPicProviderEx;
interface IXyOptions;
interface ISubPicEx;
interface ISubPicProviderEx2;

class XySubRenderProviderWrapper: public CUnknown, public IXySubRenderProvider
{
public:
    XySubRenderProviderWrapper( ISubPicProviderEx *provider, HRESULT* phr/*=NULL*/ );
    virtual ~XySubRenderProviderWrapper() {}

    DECLARE_IUNKNOWN;
    STDMETHODIMP NonDelegatingQueryInterface(REFIID riid, void** ppv);

    // IXySubRenderProvider
    STDMETHODIMP Connect( IXyOptions *consumer );
    STDMETHODIMP RequestFrame(IXySubRenderFrame**subRenderFrame, REFERENCE_TIME now);
    STDMETHODIMP Invalidate(REFERENCE_TIME rtInvalidate = -1);

private:
    HRESULT Render( REFERENCE_TIME now, POSITION pos, double fps );
    HRESULT ResetAllocator();
private:
    IXyOptions *m_consumer;
    CComPtr<ISubPicProviderEx> m_provider;
    CComPtr<ISubPicExAllocator> m_allocator;
    CComPtr<ISubPicEx> m_pSubPic;
    CComPtr<IXySubRenderFrame> m_xy_sub_render_frame;
    CSize m_original_video_size;
    bool m_use_dst_alpha;
};

class XySubRenderProviderWrapper2: public CUnknown, public IXySubRenderProvider
{
public:
    struct Params {
        CRect output_rect, subtitle_target_rect;
        CSize original_video_size;
        bool use_dst_alpha = false;
        double fps;
        int max_bitmap_count;
        HRESULT Read(IXyOptions* consumer);
        bool operator==(const Params& other) const
        {
            return output_rect == other.output_rect && subtitle_target_rect == other.subtitle_target_rect &&
                original_video_size == other.original_video_size && use_dst_alpha == other.use_dst_alpha &&
                fps == other.fps && max_bitmap_count == other.max_bitmap_count;
        }
    };

    XySubRenderProviderWrapper2( ISubPicProviderEx2 *provider, HRESULT* phr/*=NULL*/ );
    virtual ~XySubRenderProviderWrapper2() {}

    DECLARE_IUNKNOWN;
    STDMETHODIMP NonDelegatingQueryInterface(REFIID riid, void** ppv);

    // IXySubRenderProvider
    STDMETHODIMP Connect(IXyOptions *consumer);
    STDMETHODIMP RequestFrame(IXySubRenderFrame**subRenderFrame, REFERENCE_TIME now);
    STDMETHODIMP Invalidate(REFERENCE_TIME rtInvalidate = -1);

private:
    static HRESULT CombineBitmaps(CComPtr<IXySubRenderFrame>& frame, const Params& params, int count);

    IXyOptions *m_consumer;
    CComPtr<ISubPicProviderEx2> m_provider;
    CComPtr<IXySubRenderFrame> m_xy_sub_render_frame;
    REFERENCE_TIME m_start, m_stop;
    Params m_params{};
};
