#pragma once

#include "ISimpleSubPic.h"
#include "SubPicQueueImpl.h"

interface IXyOptions;

//////////////////////////////////////////////////////////////////////////
//
// SimpleSubPicProvider
// 

// Internal backend of SimpleSubPicProvider2, with the same serialization contract.
class SimpleSubPicProvider: public CUnknown, public ISimpleSubPicProvider
{
public:
    SimpleSubPicProvider(int alpha_blt_dst_type, SIZE spd_size, IXyOptions *consumer, HRESULT* phr=NULL);
    virtual ~SimpleSubPicProvider();

    DECLARE_IUNKNOWN;
    STDMETHODIMP NonDelegatingQueryInterface(REFIID riid, void** ppv);

    bool LookupSubPicEx(REFERENCE_TIME rtNow, IXySubRenderFrame** sub_render_frame);
public:
    // ISimpleSubPicProvider

    STDMETHODIMP SetSubPicProvider(IUnknown* subpic_provider);
    STDMETHODIMP GetSubPicProvider(IUnknown** subpic_provider);

    STDMETHODIMP SetFPS(double fps);
    STDMETHODIMP SetTime(REFERENCE_TIME rtNow);

    STDMETHODIMP Invalidate(REFERENCE_TIME rtInvalidate = -1);
    STDMETHODIMP_(bool) LookupSubPic(REFERENCE_TIME now /*[in]*/, ISimpleSubPic** output_subpic/*[out]*/);

    STDMETHODIMP GetStats(int& nSubPics, REFERENCE_TIME& rtNow, REFERENCE_TIME& rtStart, REFERENCE_TIME& rtStop);
    STDMETHODIMP GetStats(int nSubPic, REFERENCE_TIME& rtStart, REFERENCE_TIME& rtStop);
private:
    CComPtr<IXySubRenderFrame> RenderFrame(ISubPicProviderEx2* provider, REFERENCE_TIME now, double fps,
                                         int format, REFERENCE_TIME& start, REFERENCE_TIME& stop);
    bool IsSpdColorTypeSupported(int type);

    CComPtr<ISubPicProviderEx2> m_pSubPicProviderEx;
    int m_alpha_blt_dst_type;
    SIZE m_spd_size;
    int m_spd_type = MSP_RGBA;
    double m_fps;
    REFERENCE_TIME m_rtNow;

    CCritSec m_csLock;
    REFERENCE_TIME m_subpic_start = 0, m_subpic_stop = 0;
    CComPtr<IXySubRenderFrame> m_pSubPic;

    IXyOptions *m_consumer;
};

//////////////////////////////////////////////////////////////////////////
//
// SimpleSubPicProvider2
// 

// The host serializes calls and destruction with the lock it uses for subtitle
// rendering (DirectVobSub's subtitle lock or the plugin's RenderLock).
class SimpleSubPicProvider2: public CUnknown, public ISimpleSubPicProvider
{
public:
    SimpleSubPicProvider2(int alpha_blt_dst_type, SIZE max_size, SIZE cur_size, RECT video_rect, 
        IXyOptions *consumer, HRESULT* phr=NULL);
    virtual ~SimpleSubPicProvider2();

    DECLARE_IUNKNOWN;
    STDMETHODIMP NonDelegatingQueryInterface(REFIID riid, void** ppv);
public:
    SimpleSubPicProvider2(const SimpleSubPicProvider2&);
    void operator=(const SimpleSubPicProvider2&)const;

    // ISimpleSubPicProvider

    STDMETHODIMP SetSubPicProvider(IUnknown* subpic_provider);
    STDMETHODIMP GetSubPicProvider(IUnknown** subpic_provider);

    STDMETHODIMP SetFPS(double fps);
    STDMETHODIMP SetTime(REFERENCE_TIME rtNow);

    STDMETHODIMP Invalidate(REFERENCE_TIME rtInvalidate = -1);
    STDMETHODIMP_(bool) LookupSubPic(REFERENCE_TIME now /*[in]*/, ISimpleSubPic** output_subpic/*[out]*/);

    STDMETHODIMP GetStats(int& nSubPics, REFERENCE_TIME& rtNow, REFERENCE_TIME& rtStart, REFERENCE_TIME& rtStop);
    STDMETHODIMP GetStats(int nSubPic, REFERENCE_TIME& rtStart, REFERENCE_TIME& rtStop);

protected:
    int m_alpha_blt_dst_type;
    SIZE m_max_size;
    SIZE m_cur_size;
    RECT m_video_rect;

    double m_fps;
    REFERENCE_TIME m_now;

    ISimpleSubPicProvider *m_cur_provider;
    SimpleSubPicProvider *m_ex_provider;
    CSubPicQueueNoThread *m_old_provider;

    IXyOptions *m_consumer;
};
