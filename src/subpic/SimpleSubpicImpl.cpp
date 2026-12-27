#include "stdafx.h"
#include "SimpleSubpicImpl.h"
#include "ISimpleSubPic.h"
#include "../subtitles/xy_malloc.h"
#include "MemSubPic.h"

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
    int colorSpace = 0;
    if(IsHighDepth422Or444(target->type))
    {
        hr = m_sub_render_frame->GetXyColorSpace(&colorSpace);
        if(FAILED(hr)) return hr;
        if(colorSpace != XY_CS_AYUV && colorSpace != XY_CS_ARGB) return E_INVALIDARG;
    }
    const CRect targetRect(0, 0, target->w, abs(target->h));
    int count = m_bitmap.GetCount();
    for(int i=0;i<count;i++)
    {
        if(IsHighDepth422Or444(target->type))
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
        for(int j = 0; j < h; j++, s += src.pitch, d += dst.pitch)
        {
            const BYTE* s2 = s;
            const BYTE* s2end = s2 + w*4;
            DWORD* d2 = reinterpret_cast<DWORD*>(d);
            for(; s2 < s2end; s2 += 4, d2++)
            {
                if(s2[3] < 0xff)
                {
                    DWORD bd =0x00000100 -( (DWORD) s2[3]);
                    DWORD B = ((*((DWORD*)s2)&0x000000ff)<<8)/bd;
                    DWORD V = ((*((DWORD*)s2)&0x0000ff00)/bd)<<8;
                    DWORD R = (((*((DWORD*)s2)&0x00ff0000)>>8)/bd)<<16;
                    *d2 = B | V | R
                        | (0xff000000-(*((DWORD*)s2)&0xff000000))&0xff000000;
                }
            }
        }
        break;
    case MSP_RGB32:
        for(int j = 0; j < h; j++, s += src.pitch, d += dst.pitch)
        {
            const BYTE* s2 = s;
            const BYTE* s2end = s2 + w*4;
            DWORD* d2 = (DWORD*)d;
            for(; s2 < s2end; s2 += 4, d2++)
            {
                if(s2[3] < 0xff)
                {
                    *d2 = (((((*d2&0x00ff00ff)*s2[3])>>8) + (*((DWORD*)s2)&0x00ff00ff))&0x00ff00ff)
                        | (((((*d2&0x0000ff00)*s2[3])>>8) + (*((DWORD*)s2)&0x0000ff00))&0x0000ff00);
                }
            }
        }
        break;
    case MSP_AYUV:
        for(int j = 0; j < h; j++, s += src.pitch, d += dst.pitch)
        {
            const BYTE* s2 = s;
            const BYTE* s2end = s2 + w*4;
            DWORD* d2 = (DWORD*)d;
            for(; s2 < s2end; s2 += 4, d2++)
            {
                if(s2[3] < 0xff)
                {
                    *d2 = (((((*d2&0x00ff00ff)*s2[3])>>8) + (*((DWORD*)s2)&0x00ff00ff))&0x00ff00ff)
                        | (((((*d2&0x0000ff00)*s2[3])>>8) + (*((DWORD*)s2)&0x0000ff00))&0x0000ff00)
                        | (*d2&0xff000000);
                }
            }
        }
        break;
    case MSP_RGB24:
        for(int j = 0; j < h; j++, s += src.pitch, d += dst.pitch)
        {
            const BYTE* s2 = s;
            const BYTE* s2end = s2 + w*4;
            BYTE* d2 = d;
            for(; s2 < s2end; s2 += 4, d2 += 3)
            {
                if(s2[3] < 0xff)
                {
                    d2[0] = ((d2[0]*s2[3])>>8) + s2[0];
                    d2[1] = ((d2[1]*s2[3])>>8) + s2[1];
                    d2[2] = ((d2[2]*s2[3])>>8) + s2[2];
                }
            }
        }
        break;
    case MSP_RGB16:
        for(int j = 0; j < h; j++, s += src.pitch, d += dst.pitch)
        {
            const BYTE* s2 = s;
            const BYTE* s2end = s2 + w*4;
            WORD* d2 = reinterpret_cast<WORD*>(d);
            for(; s2 < s2end; s2 += 4, d2++)
            {
                if(s2[3] < 0x1f)
                {
                    *d2 = (WORD)((((((*d2&0xf81f)*s2[3])>>5) + (*(DWORD*)s2&0xf81f))&0xf81f)
                        | (((((*d2&0x07e0)*s2[3])>>5) + (*(DWORD*)s2&0x07e0))&0x07e0));
                    /*					*d2 = (WORD)((((((*d2&0xf800)*s2[3])>>8) + (*(DWORD*)s2&0xf800))&0xf800)
                    | (((((*d2&0x07e0)*s2[3])>>8) + (*(DWORD*)s2&0x07e0))&0x07e0)
                    | (((((*d2&0x001f)*s2[3])>>8) + (*(DWORD*)s2&0x001f))&0x001f));
                    */
                }
            }
        }
        break;
    case MSP_RGB15:
        for(int j = 0; j < h; j++, s += src.pitch, d += dst.pitch)
        {
            const BYTE* s2 = s;
            const BYTE* s2end = s2 + w*4;
            WORD* d2 = reinterpret_cast<WORD*>(d);
            for(; s2 < s2end; s2 += 4, d2++)
            {
                if(s2[3] < 0x1f)
                {
                    *d2 = (WORD)((((((*d2&0x7c1f)*s2[3])>>5) + (*(DWORD*)s2&0x7c1f))&0x7c1f)
                        | (((((*d2&0x03e0)*s2[3])>>5) + (*(DWORD*)s2&0x03e0))&0x03e0));
                    /*					*d2 = (WORD)((((((*d2&0x7c00)*s2[3])>>8) + (*(DWORD*)s2&0x7c00))&0x7c00)
                    | (((((*d2&0x03e0)*s2[3])>>8) + (*(DWORD*)s2&0x03e0))&0x03e0)
                    | (((((*d2&0x001f)*s2[3])>>8) + (*(DWORD*)s2&0x001f))&0x001f));
                    */
                }
            }
        }
        break;
    case MSP_YUY2:
        CMemSubPic::AlphaBlt_YUY2(w,h,d,dst.pitch,s, src.pitch);
        break;
    case MSP_YV12:
    case MSP_IYUV:
        {
            //dst.pitch = abs(dst.pitch);
            const BYTE* sa = static_cast<const BYTE*>(src.extra.plans[0]);
            const BYTE* sy = static_cast<const BYTE*>(src.extra.plans[1]);
            CMemSubPic::AlphaBltYv12Luma(d, dst.pitch, w, h, sy, sa, src.pitch);
            const int h2 = h / 2;
            if (w < 2 || h2 == 0) break;
            if(!dst.pitchUV)
            {
                dst.pitchUV = abs(dst.pitch)/2;
            }
            if(!dst.bitsU || !dst.bitsV)
            {
                dst.bitsU = reinterpret_cast<BYTE*>(dst.bits) + abs(dst.pitch)*dst.h;
                dst.bitsV = dst.bitsU + dst.pitchUV*(dst.h/2);
                if(dst.type == MSP_YV12)
                {
                    BYTE* p = dst.bitsU;
                    dst.bitsU = dst.bitsV;
                    dst.bitsV = p;
                }
            }
            BYTE* dd[2];
            dd[0] = dst.bitsU + dst.pitchUV*(rd.top/2) + rd.left/2;
            dd[1] = dst.bitsV + dst.pitchUV*(rd.top/2) + rd.left/2;
            if(rd.top > rd.bottom)
            {
                dd[0] = dst.bitsU + dst.pitchUV*(rd.top/2-1) + rd.left/2;
                dd[1] = dst.bitsV + dst.pitchUV*(rd.top/2-1) + rd.left/2;
                dst.pitchUV = -dst.pitchUV;
            }

            const BYTE* su = static_cast<const BYTE*>(src.extra.plans[2]);
            const BYTE* sv = static_cast<const BYTE*>(src.extra.plans[3]);
            CMemSubPic::AlphaBltYv12Chroma( dd[0], dst.pitchUV, w, h2, su, sa, src.pitch);
            CMemSubPic::AlphaBltYv12Chroma( dd[1], dst.pitchUV, w, h2, sv, sa, src.pitch);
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
    m_bitmap.SetCount(count);
    m_buffers.SetCount(count);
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
            ASSERT(xy_color_space==XY_CS_ARGB);

            BYTE* dst = reinterpret_cast<BYTE*>(xy_malloc(bitmap.pitch*h, (bitmap.pos.x*4)&15));
            if (!dst) return E_OUTOFMEMORY;
            m_buffers.GetAt(i) = dst;
            bitmap.pixels = dst;
            for(; top < bottom ; top += bitmap.pitch, dst += bitmap.pitch)
            {
                const DWORD* s = reinterpret_cast<const DWORD*>(top);
                const DWORD* e = s + w;
                DWORD* dst2 = reinterpret_cast<DWORD*>(dst);
                for(; s < e; s++, dst2++)
                {
                    *dst2 = ((*s>>3)&0x1f000000)|((*s>>8)&0xf800)|((*s>>5)&0x07e0)|((*s>>3)&0x001f);
                    //				*s = (*s&0xff000000)|((*s>>8)&0xf800)|((*s>>5)&0x07e0)|((*s>>3)&0x001f);
                }
            }            
        }
        else if(m_alpha_blt_dst_type == MSP_RGB15)
        {
            ASSERT(xy_color_space==XY_CS_ARGB);
            
            BYTE* dst = reinterpret_cast<BYTE*>(xy_malloc(bitmap.pitch*h, (bitmap.pos.x*4)&15));
            if (!dst) return E_OUTOFMEMORY;
            m_buffers.GetAt(i) = dst;
            bitmap.pixels = dst;
            for(; top < bottom; top += bitmap.pitch, dst += bitmap.pitch)
            {
                const DWORD* s = reinterpret_cast<const DWORD*>(top);
                const DWORD* e = s + w;
                DWORD* dst2 = reinterpret_cast<DWORD*>(dst);
                for(; s < e; s++, dst2++)
                {
                    *dst2 = ((*s>>3)&0x1f000000)|((*s>>9)&0x7c00)|((*s>>6)&0x03e0)|((*s>>3)&0x001f);
                    //				*s = (*s&0xff000000)|((*s>>9)&0x7c00)|((*s>>6)&0x03e0)|((*s>>3)&0x001f);
                }
            }            
        }
        else if(m_alpha_blt_dst_type == MSP_YUY2)
        {
            ASSERT(xy_color_space==XY_CS_AUYV);

            BYTE* dst = reinterpret_cast<BYTE*>(xy_malloc(bitmap.pitch*h, (bitmap.pos.x*4)&15));
            if (!dst) return E_OUTOFMEMORY;
            m_buffers.GetAt(i) = dst;            
            memcpy(dst, bitmap.pixels, bitmap.pitch*h);
            bitmap.pixels = dst;
            for(BYTE* tempTop=dst; tempTop < dst+bitmap.pitch*h ; tempTop += bitmap.pitch)
            {
                BYTE* s = tempTop;
                BYTE* e = s + (w & ~1)*4;
                BYTE last_v = s[0], last_u=s[2];
                for(; s < e; s+=8) // AUYV AUYV -> AxYU AxYV
                {
                    BYTE tmp = s[4];
                    s[4] = (last_v + 2*s[0] + s[4] + 2)>>2;
                    last_v = tmp;

                    s[0] = (last_u + 2*s[2] + s[6] + 2)>>2;                    
                    last_u = s[6];
                }
            }
        }
        else if(m_alpha_blt_dst_type == MSP_YV12 || m_alpha_blt_dst_type == MSP_IYUV )
        {
            ASSERT(xy_color_space==XY_CS_AYUV_PLANAR);
            //nothing to do
        }
        else if ( m_alpha_blt_dst_type == MSP_P010 || m_alpha_blt_dst_type == MSP_P016 
            || m_alpha_blt_dst_type == MSP_NV12 )
        {
            ASSERT(xy_color_space==XY_CS_AYUV_PLANAR);
            hr = SubsampleAndInterlace(i, &bitmap, true);
            if (FAILED(hr)) return hr;
        }
        else if( m_alpha_blt_dst_type == MSP_NV21 )
        {
            ASSERT(xy_color_space==XY_CS_AYUV_PLANAR);
            hr = SubsampleAndInterlace(i, &bitmap, false);
            if (FAILED(hr)) return hr;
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
