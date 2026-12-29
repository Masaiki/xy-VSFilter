#pragma once

#include "ISimpleSubPic.h"

struct IXySubRenderFrame;

class SimpleSubpic : public CUnknown, public ISimpleSubPic
{
public:
    SimpleSubpic(IXySubRenderFrame*sub_render_frame, int alpha_blt_dst_type);
    ~SimpleSubpic();
public:
    DECLARE_IUNKNOWN;
    STDMETHODIMP NonDelegatingQueryInterface(REFIID riid, void** ppv);

    STDMETHODIMP AlphaBlt(SubPicDesc* target);
    HRESULT GetConversionResult() const { return m_conversion_result; }
private:
    struct Bitmap
    {
        ULONGLONG id;
        LPCVOID pixels;
        POINT pos;
        SIZE size;
        int pitch;
        XyPlannerFormatExtra extra;
    };
private:
    SimpleSubpic(const SimpleSubpic&);
    void operator=(const SimpleSubpic&)const;

    HRESULT AlphaBltAnv12(SubPicDesc* target, const Bitmap& src, bool highDepth);
    HRESULT AlphaBlt(SubPicDesc* target, const Bitmap& src);
    HRESULT ConvertColorSpace();
    HRESULT SubsampleAndInterlace(int index, Bitmap*bitmap, bool u_first );
private:
    CComPtr<IXySubRenderFrame> m_sub_render_frame;

    CAtlArray<Bitmap> m_bitmap;
    CAtlArray<BYTE*> m_buffers;

    HRESULT m_conversion_result;
    int m_alpha_blt_dst_type;
};