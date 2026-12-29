#include "stdafx.h"
#include "SimpleSubpicImpl.h"
#include "ISimpleSubPic.h"
#include "../subtitles/xy_malloc.h"
#include "MemSubPic.h"
#include "PackedSubPicBlend.h"

//////////////////////////////////////////////////////////////////////////
//
// SimpleSubpic
//

SimpleSubpic::SimpleSubpic( IXySubRenderFrame*sub_render_frame, int alpha_blt_dst_type )
    : CUnknown(NAME("SimpleSubpic"), NULL)
    , m_sub_render_frame(sub_render_frame)
    , m_alpha_blt_dst_type(alpha_blt_dst_type)
{
    m_conversion_result = ConvertColorSpace();
}

SimpleSubpic::~SimpleSubpic()
{
    for(unsigned i=0;i<m_buffers.GetCount();i++)
        xy_free(m_buffers.GetAt(i));
}

STDMETHODIMP SimpleSubpic::NonDelegatingQueryInterface( REFIID riid, void** ppv )
{
    return
        QI(ISimpleSubPic)
        __super::NonDelegatingQueryInterface(riid, ppv); 
}

STDMETHODIMP SimpleSubpic::AlphaBlt( SubPicDesc* target )
{
    if (!target) return E_POINTER;
    if (FAILED(m_conversion_result)) return m_conversion_result;
    HRESULT result = S_FALSE;
    HRESULT hr = S_FALSE;
    const bool highDepthTarget = IsHighDepthYuvTarget(target->type);
    const bool highDepth422Or444 = IsHighDepth422Or444(target->type);
    int colorSpace = 0;
    if(highDepthTarget)
    {
        hr = m_sub_render_frame->GetXyColorSpace(&colorSpace);
        if(FAILED(hr)) return hr;
        if(colorSpace == XY_CS_AYUV_PLANAR)
        {
            if(highDepth422Or444) return E_INVALIDARG;
        }
        else if(colorSpace != XY_CS_AYUV && colorSpace != XY_CS_ARGB)
        {
            return E_INVALIDARG;
        }
    }
    const bool packedHighDepth = highDepthTarget &&
        (highDepth422Or444 || colorSpace != XY_CS_AYUV_PLANAR);
    const CRect targetRect(0, 0, target->w, abs(target->h));
    int count = m_bitmap.GetCount();
    for(int i=0;i<count;i++)
    {
        if(packedHighDepth)
        {
            const Bitmap& bitmap = m_bitmap.GetAt(i);
            hr = CMemSubPic::AlphaBltHighDepth(*target, CRect(bitmap.pos, bitmap.size),
                static_cast<const BYTE*>(bitmap.pixels), bitmap.pitch,
                colorSpace == XY_CS_ARGB ? ColorConvTable::PreMulArgb2Ayuv : nullptr);
        }
        else
        {
            Bitmap bitmap = m_bitmap.GetAt(i);
            const CRect rect(bitmap.pos, bitmap.size);
            const CRect clip = rect & targetRect;
            if (clip.IsRectEmpty()) continue;

            const CSize offset = clip.TopLeft() - rect.TopLeft();
            bitmap.pos = clip.TopLeft();
            bitmap.size = clip.Size();
            const bool highDepth = target->type == MSP_P010 || target->type == MSP_P016;
            const bool semiPlanar = highDepth || target->type == MSP_NV12 || target->type == MSP_NV21;
            if (semiPlanar || target->type == MSP_YV12 || target->type == MSP_IYUV)
            {
                // Rendered 4:2:0 bitmaps start on the chroma grid.
                ASSERT((offset.cx & 1) == 0 && (offset.cy & 1) == 0);
                for (int plane = 0; plane < (semiPlanar ? 3 : 4); ++plane)
                {
                    const int row = semiPlanar && plane == 2 ? offset.cy / 2 : offset.cy;
                    bitmap.extra.plans[plane] = static_cast<const BYTE*>(bitmap.extra.plans[plane])
                        + row * bitmap.pitch + offset.cx;
                }
            }
            else
            {
                ASSERT(target->type != MSP_YUY2 || (offset.cx & 1) == 0);
                bitmap.pixels = static_cast<const BYTE*>(bitmap.pixels) + offset.cy * bitmap.pitch + 4 * offset.cx;
            }
            hr = semiPlanar ? AlphaBltAnv12(target, bitmap, highDepth) : AlphaBlt(target, bitmap);
        }
        
        if (FAILED(hr)) return hr;
        if (hr == S_OK) result = S_OK;
    }

    return result;
}

HRESULT SimpleSubpic::AlphaBltAnv12(SubPicDesc* target, const Bitmap& src, bool highDepth)
{
    const int height = abs(target->h);
    const bool flipped = target->h < 0;
    const int y = flipped ? height - 1 - src.pos.y : src.pos.y;
    const int pitch = target->pitch;
    const int step = flipped ? -pitch : pitch;
    const int left = src.pos.x * (highDepth ? 2 : 1);
    const int w = src.size.cx, h = src.size.cy;
    BYTE* dstY = target->bits + pitch * y + left;
    BYTE* dstUV = nullptr;
    if (w >= 2 && h >= 2)
    {
        const int uvY = flipped ? height / 2 - 1 - src.pos.y / 2 : src.pos.y / 2;
        dstUV = target->bits + pitch * height + pitch * uvY + left;
    }
    ASSERT(target->pitchUV == 0 || target->pitchUV == pitch);
    using Blend = HRESULT (*)(const BYTE*, const BYTE*, const BYTE*, int, BYTE*, BYTE*, int, int, int);
    const Blend blend = highDepth ? static_cast<Blend>(CMemSubPic::AlphaBltAnv12_P010)
                                 : static_cast<Blend>(CMemSubPic::AlphaBltAnv12_Nv12);
    return blend(static_cast<const BYTE*>(src.extra.plans[0]),
        static_cast<const BYTE*>(src.extra.plans[1]), static_cast<const BYTE*>(src.extra.plans[2]),
        src.pitch, dstY, dstUV, step, w, h);
}

HRESULT SimpleSubpic::AlphaBlt( SubPicDesc* target, const Bitmap& src )
{
    SubPicDesc dst = *target; // copy, because we might modify it

    CRect rd(src.pos, src.size);
    if(dst.h < 0)
    {
        dst.h = -dst.h;
        rd.bottom = dst.h - rd.bottom;
        rd.top = dst.h - rd.top;
    }

    int w = src.size.cx, h = src.size.cy;
    const BYTE* s = reinterpret_cast<const BYTE*>(src.pixels);
    BYTE* d = reinterpret_cast<BYTE*>(dst.bits) + dst.pitch*rd.top + ((rd.left*dst.bpp)>>3);

    if(rd.top > rd.bottom)
    {
        if(dst.type == MSP_RGB32 || dst.type == MSP_RGB24
            || dst.type == MSP_RGB16 || dst.type == MSP_RGB15
            || dst.type == MSP_YUY2 || dst.type == MSP_AYUV)
        {
            d = reinterpret_cast<BYTE*>(dst.bits) + dst.pitch*(rd.top-1) + (rd.left*dst.bpp>>3);
        }
        else if(dst.type == MSP_YV12 || dst.type == MSP_IYUV)
        {
            d = reinterpret_cast<BYTE*>(dst.bits) + dst.pitch*(rd.top-1) + (rd.left*8>>3);
        }
        else
        {
            return E_NOTIMPL;
        }
        dst.pitch = -dst.pitch;
    }
    DbgLog((LOG_TRACE, 5, TEXT("w=%d h=%d"), w, h));
    switch(dst.type)
    {
    case MSP_RGBA:
        SubPicBlend::BlendRgba(s, src.pitch, d, dst.pitch, w, h);
        break;
    case MSP_RGB32:
        SubPicBlend::BlendRgb32(s, src.pitch, d, dst.pitch, w, h);
        break;
    case MSP_AYUV:
        SubPicBlend::BlendAyuv(s, src.pitch, d, dst.pitch, w, h);
        break;
    case MSP_RGB24:
        SubPicBlend::BlendRgb24(s, src.pitch, d, dst.pitch, w, h);
        break;
    case MSP_RGB16:
        SubPicBlend::BlendRgb16(s, src.pitch, d, dst.pitch, w, h);
        break;
    case MSP_RGB15:
        SubPicBlend::BlendRgb15(s, src.pitch, d, dst.pitch, w, h);
        break;
    case MSP_YUY2:
        CMemSubPic::AlphaBlt_YUY2(w,h,d,dst.pitch,s, src.pitch);
        break;
    case MSP_YV12:
    case MSP_IYUV:
        {
            //dst.pitch = abs(dst.pitch);
            const bool hasChroma = w >= 2 && h >= 2;
            CMemSubPic::AlphaBltYv12Planes(dst, d, rd, w, h,
                static_cast<const BYTE*>(src.extra.plans[0]),
                static_cast<const BYTE*>(src.extra.plans[1]),
                hasChroma ? static_cast<const BYTE*>(src.extra.plans[2]) : nullptr,
                hasChroma ? static_cast<const BYTE*>(src.extra.plans[3]) : nullptr,
                src.pitch);
        }
        break;
    default:
        return E_NOTIMPL;
        break;
    }

    return S_OK;
}

HRESULT SimpleSubpic::ConvertColorSpace()
{
    int count = 0;
    HRESULT hr = m_sub_render_frame->GetBitmapCount(&count);
    if (FAILED(hr) || count==0)
    {
        return hr;
    }
    int xy_color_space = 0;
    hr = m_sub_render_frame->GetXyColorSpace(&xy_color_space);
    if (FAILED(hr))
    {
        return hr;
    }
    if (count < 0) return E_INVALIDARG;
    if (!m_bitmap.SetCount(count) || !m_buffers.SetCount(count)) return E_OUTOFMEMORY;
    for (int i = 0; i < count; ++i) m_buffers.GetAt(i) = nullptr;
    for (int i=0;i<count;i++)
    {
        Bitmap &bitmap = m_bitmap.GetAt(i);
        hr = m_sub_render_frame->GetBitmap(i, &bitmap.id, &bitmap.pos, &bitmap.size, &bitmap.pixels, &bitmap.pitch);
        if (FAILED(hr))
        {
            return hr;
        }
        if (xy_color_space==XY_CS_AYUV_PLANAR)
        {
            hr = m_sub_render_frame->GetBitmapExtra(i, &bitmap.extra);
            if (FAILED(hr))
            {
                return hr;
            }
        }

        int w = bitmap.size.cx, h = bitmap.size.cy;
        if (w<=0 || h<=0)
        {
            continue;
        }

        const BYTE* top = reinterpret_cast<const BYTE*>(bitmap.pixels);
        const BYTE* bottom = top + bitmap.pitch*h;
        if(m_alpha_blt_dst_type == MSP_RGB16)
        {
            if (xy_color_space != XY_CS_ARGB) return E_NOTIMPL;

            BYTE* dst = reinterpret_cast<BYTE*>(xy_malloc(bitmap.pitch*h, (bitmap.pos.x*4)&15));
            if (!dst) return E_OUTOFMEMORY;
            m_buffers.GetAt(i) = dst;
            bitmap.pixels = dst;
            for(; top < bottom ; top += bitmap.pitch, dst += bitmap.pitch)
            {
                CMemSubPic::PackArgbForRgb16(reinterpret_cast<const DWORD*>(top),
                    reinterpret_cast<DWORD*>(dst), w);
            }            
        }
        else if(m_alpha_blt_dst_type == MSP_RGB15)
        {
            if (xy_color_space != XY_CS_ARGB) return E_NOTIMPL;
            
            BYTE* dst = reinterpret_cast<BYTE*>(xy_malloc(bitmap.pitch*h, (bitmap.pos.x*4)&15));
            if (!dst) return E_OUTOFMEMORY;
            m_buffers.GetAt(i) = dst;
            bitmap.pixels = dst;
            for(; top < bottom; top += bitmap.pitch, dst += bitmap.pitch)
            {
                CMemSubPic::PackArgbForRgb15(reinterpret_cast<const DWORD*>(top),
                    reinterpret_cast<DWORD*>(dst), w);
            }            
        }
        else if(m_alpha_blt_dst_type == MSP_YUY2)
        {
            if (xy_color_space != XY_CS_AUYV) return E_NOTIMPL;

            BYTE* dst = reinterpret_cast<BYTE*>(xy_malloc(bitmap.pitch*h, (bitmap.pos.x*4)&15));
            if (!dst) return E_OUTOFMEMORY;
            m_buffers.GetAt(i) = dst;            
            memcpy(dst, bitmap.pixels, bitmap.pitch*h);
            bitmap.pixels = dst;
            for(BYTE* tempTop=dst; tempTop < dst+bitmap.pitch*h ; tempTop += bitmap.pitch)
            {
                CMemSubPic::FilterAuyvForYuy2(tempTop, w);
            }
        }
        else if(m_alpha_blt_dst_type == MSP_YV12 || m_alpha_blt_dst_type == MSP_IYUV )
        {
            if (xy_color_space != XY_CS_AYUV_PLANAR) return E_NOTIMPL;
            //nothing to do
        }
        else if ( m_alpha_blt_dst_type == MSP_P010 || m_alpha_blt_dst_type == MSP_P016 )
        {
            if (xy_color_space == XY_CS_AYUV_PLANAR)
            {
                hr = SubsampleAndInterlace(i, &bitmap, true);
                if (FAILED(hr)) return hr;
            }
            else if (xy_color_space != XY_CS_ARGB && xy_color_space != XY_CS_AYUV)
            {
                return E_NOTIMPL;
            }
        }
        else if ( m_alpha_blt_dst_type == MSP_NV12 )
        {
            if (xy_color_space != XY_CS_AYUV_PLANAR) return E_NOTIMPL;
            hr = SubsampleAndInterlace(i, &bitmap, true);
            if (FAILED(hr)) return hr;
        }
        else if( m_alpha_blt_dst_type == MSP_NV21 )
        {
            if (xy_color_space != XY_CS_AYUV_PLANAR) return E_NOTIMPL;
            hr = SubsampleAndInterlace(i, &bitmap, false);
            if (FAILED(hr)) return hr;
        }
        else if (m_alpha_blt_dst_type == MSP_AYUV)
        {
            if (xy_color_space != XY_CS_AYUV) return E_NOTIMPL;
        }
        else if (m_alpha_blt_dst_type == MSP_RGBA ||
            m_alpha_blt_dst_type == MSP_RGB32 ||
            m_alpha_blt_dst_type == MSP_RGB24)
        {
            if (xy_color_space != XY_CS_ARGB) return E_NOTIMPL;
        }
        else if (IsHighDepth422Or444(m_alpha_blt_dst_type))
        {
            if (xy_color_space != XY_CS_ARGB && xy_color_space != XY_CS_AYUV)
                return E_NOTIMPL;
        }
    }
    return S_OK;
}

HRESULT SimpleSubpic::SubsampleAndInterlace( int index, Bitmap*bitmap, bool u_first )
{
    ASSERT(bitmap!=NULL);
    int w = bitmap->size.cx, h = bitmap->size.cy;
    ASSERT(h%2==0);
    const BYTE* u_start = reinterpret_cast<const BYTE*>(bitmap->extra.plans[2]);
    const BYTE* v_start = reinterpret_cast<const BYTE*>(bitmap->extra.plans[3]);

    BYTE* dst = reinterpret_cast<BYTE*>(xy_malloc(bitmap->pitch*h/2, bitmap->pos.x&15));
    if (!dst) return E_OUTOFMEMORY;
    m_buffers.GetAt(index) = dst;
    bitmap->extra.plans[2] = dst;

    if(!u_first)
    {
        const BYTE* tmp = v_start;
        v_start = u_start;
        u_start = tmp;
    }

    CMemSubPic::SubsampleAndInterlace(dst, u_start, v_start, h, w, bitmap->pitch);
    return S_OK;
}
