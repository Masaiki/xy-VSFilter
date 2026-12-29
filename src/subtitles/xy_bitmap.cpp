#include "stdafx.h"
#include "xy_bitmap.h"
#include "xy_malloc.h"
#include "../SubPic/ISubPic.h"
#include "../subpic/color_conv_table.h"

#if ENABLE_XY_LOG_SUB_RENDER_FRAME
#  define TRACE_SUB_RENDER_FRAME(msg) XY_LOG_TRACE(msg)
#else
#  define TRACE_SUB_RENDER_FRAME(msg)
#endif

static inline void FlipAlphaValueSSE(BYTE *data, int w)
{
    int w00 = w&~3;
    __m128i mask = _mm_set1_epi32(0xff000000);
    DWORD *data_w = reinterpret_cast<DWORD*>(data);
    for (int i=0;i<w00;i+=4)
    {
        __m128i argb = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data_w+i));
        argb = _mm_xor_si128(argb, mask);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(data_w+i), argb);
    }
    for (int i=w00;i<w;i++)
    {
        *(data_w+i) = *(data_w+i) ^ 0xFF000000;
    }
}
static inline void FlipAlphaValueC(BYTE *data, int w)
{
    DWORD *data_w = reinterpret_cast<DWORD*>(data);
    for (int i=0;i<w;i++)
    {
        *(data_w+i) = *(data_w+i) ^ 0xFF000000;
    }
}

XyBitmap::~XyBitmap()
{
    xy_free(bits);
}

void XyBitmap::FinishInvertedAlpha(XyColorSpace output)
{
    if (output == XY_CS_ARGB_F)
        FlipAlphaValue(bits, w, h, pitch);
}

void XyBitmap::Reset(const CRect& target_rect, XyColorSpace space)
{
    const int64_t width = int64_t(target_rect.right) - target_rect.left;
    const int64_t height = int64_t(target_rect.bottom) - target_rect.top;
    const int64_t alignedWidth = (width + 15) & ~int64_t(15);
    // Existing drawing loops use int byte offsets. Keep the whole canvas
    // representable there as well as in the allocator.
    if (width <= 0 || height <= 0 || height > INT_MAX || alignedWidth > INT_MAX / 4 / height)
        throw std::bad_alloc();

    const MemLayout layout = space == XY_CS_AYUV_PLANAR ? PLANNA : PACK;
    const int bytesPerPixel = layout == PACK ? 4 : 1;
    const size_t size = size_t(alignedWidth) * height * 4;
    const int shift = (target_rect.left & 15) * bytesPerPixel & 15;
    // Keep headroom for small animation changes, but release a full-frame
    // allocation when the slot returns to a much smaller subtitle.
    if (!bits || capacity < size || capacity / 4 > size ||
        (reinterpret_cast<uintptr_t>(bits) & 15) != shift)
    {
        void* buffer = xy_malloc(size, shift);
        if (!buffer) throw std::bad_alloc();
        xy_free(bits);
        bits = buffer;
        capacity = size;
    }
    type = layout;
    x = target_rect.left;
    y = target_rect.top;
    w = static_cast<int>(width);
    h = static_cast<int>(height);
    pitch = static_cast<int>(alignedWidth) * bytesPerPixel;
    plans[0] = static_cast<BYTE*>(bits);
    for (int i = 1; i < 4; ++i)
        plans[i] = layout == PLANNA ? plans[i - 1] + pitch * h : nullptr;
    ClearBitmap(this, space != XY_CS_ARGB_F);
}

void XyBitmap::ClearBitmap( XyBitmap *bitmap, bool inverted_alpha )
{
    if (!bitmap)
        return;
    if (bitmap->type==XyBitmap::PLANNA)
    {
        memset(bitmap->plans[0], 0xFF, bitmap->h * bitmap->pitch);
        memset(bitmap->plans[1], 0, bitmap->h * bitmap->pitch * 3);//assuming the other 2 plans lied right after plan 1
    }
    else
    {
        BYTE * p = bitmap->plans[0];
        const DWORD transparent = inverted_alpha ? 0xFF000000 : 0x00000000;
        for (int i=0;i<bitmap->h;i++, p+=bitmap->pitch)
        {
            memsetd(p, transparent, bitmap->w*4);
        }
    }
}

void XyBitmap::AlphaBltPack( SubPicDesc& spd, POINT pos, SIZE size, LPCVOID pixels, int pitch )
{
    ASSERT( spd.type!=MSP_AYUV_PLANAR );
    CRect r(0, 0, spd.w, spd.h);

    int x = pos.x;
    int y = pos.y;
    int w = size.cx;
    int h = size.cy;
    int x_src = 0, y_src = 0;

    if(x < r.left) {x_src = r.left-x; w -= r.left-x; x = r.left;}
    if(y < r.top) {y_src = r.top-y; h -= r.top-y; y = r.top;}
    if(x+w > r.right) w = r.right-x;
    if(y+h > r.bottom) h = r.bottom-y;

    const BYTE* src = reinterpret_cast<const BYTE*>(pixels) + y_src*pitch + x_src*4;

    BYTE* dst = reinterpret_cast<BYTE*>(spd.bits) + spd.pitch * y + ((x*spd.bpp)>>3);

    for(int i=0;i<h;i++, src += pitch, dst += spd.pitch)
    {
        const BYTE* s2 = src;
        const BYTE* s2end = s2 + w*4;
        DWORD* d2 = (DWORD*)dst;
        for(; s2 < s2end; s2 += 4, d2++)
        {
            int tmp = s2[3]+1;
            *d2 = (((((*d2&0x00ff00ff)*tmp)>>8) + (*((DWORD*)s2)&0x00ff00ff))&0x00ff00ff)
                | (((((*d2&0x0000ff00)*tmp)>>8) + (*((DWORD*)s2)&0x0000ff00))&0x0000ff00);
        }
    }
}

void XyBitmap::AlphaBltPlannar( SubPicDesc& spd, POINT pos, SIZE size, const XyPlannerFormatExtra& pixels, int pitch )
{
    ASSERT( spd.type==MSP_AYUV_PLANAR );

    CRect r(0, 0, spd.w, spd.h);

    int x = pos.x;
    int y = pos.y;
    int w = size.cx;
    int h = size.cy;
    int x_src = 0, y_src = 0;

    if(x < r.left) {x_src = r.left-x; w -= r.left-x; x = r.left;}
    if(y < r.top) {y_src = r.top-y; h -= r.top-y; y = r.top;}
    if(x+w > r.right) w = r.right-x;
    if(y+h > r.bottom) h = r.bottom-y;

    BYTE* dst = reinterpret_cast<BYTE*>(spd.bits) + spd.pitch * y + ((x*spd.bpp)>>3);

    const BYTE* src_A = reinterpret_cast<const BYTE*>(pixels.plans[0]) + y_src*pitch + x_src;
    const BYTE* src_Y = reinterpret_cast<const BYTE*>(pixels.plans[1]) + y_src*pitch + x_src;
    const BYTE* src_U = reinterpret_cast<const BYTE*>(pixels.plans[2]) + y_src*pitch + x_src;
    const BYTE* src_V = reinterpret_cast<const BYTE*>(pixels.plans[3]) + y_src*pitch + x_src;

    BYTE* dst_A = dst;
    BYTE* dst_Y = dst_A + spd.pitch*spd.h;
    BYTE* dst_U = dst_Y + spd.pitch*spd.h;
    BYTE* dst_V = dst_U + spd.pitch*spd.h;

    const BYTE*  src_A1 = src_A;
    for (int i=0;i<h;i++, src_A += pitch, dst_A += spd.pitch)
    {
        for (int j=0;j<w;j++)
        {
            dst_A[j] = (dst_A[j]*(src_A[j]+1))>>8;
        }
    }

    src_A = src_A1;
    for (int i=0;i<h;i++, src_A += pitch, src_Y += pitch, dst_Y += spd.pitch)
    {
        for (int j=0;j<w;j++)
        {
            dst_Y[j] = ((dst_Y[j]*(src_A[j]+1))>>8) + src_Y[j];
        }
    }
    src_A = src_A1;
    for (int i=0;i<h;i++, src_A += pitch, src_U += pitch, dst_U += spd.pitch)
    {
        for (int j=0;j<w;j++)
        {
            dst_U[j] = ((dst_U[j]*(src_A[j]+1))>>8) + src_U[j];
        }
    }
    src_A = src_A1;
    for (int i=0;i<h;i++, src_A += pitch, src_V += pitch, dst_V += spd.pitch)
    {
        for (int j=0;j<w;j++)
        {
            dst_V[j] = ((dst_V[j]*(src_A[j]+1))>>8) + src_V[j];
        }
    }
}

void XyBitmap::FlipAlphaValue( LPVOID pixels, int w, int h, int pitch )
{
    ASSERT(pixels);

    if (w<=0 || h<=0)
    {
        return;
    }

    BYTE* top = static_cast<BYTE*>(pixels);
    BYTE* bottom = top + pitch*h;

    for(; top < bottom ; top += pitch)
    {
            FlipAlphaValueSSE(top, w);
    }

    return;
}

//////////////////////////////////////////////////////////////////////////
//
// SubRenderFrame
// 

XySubRenderFrame::XySubRenderFrame(const XySubRenderFrameConfig& cfg, size_t capacity)
    : CUnknown(NAME("XySubRenderFrame"), nullptr), config(cfg)
{
    m_bitmaps.reserve(capacity);
}

ULONGLONG XySubRenderFrame::NextBitmapId()
{
    // Keep generated IDs separate from legacy draw-cache identities.
    __declspec(align(8)) static volatile LONGLONG next_id = 0;
    return 0x8000000000000000ULL | static_cast<ULONGLONG>(InterlockedIncrement64(&next_id));
}

void XySubRenderFrame::AddBitmap(const SharedBitmap& pixels, ULONGLONG id)
{
    ASSERT(pixels);
    ASSERT((pixels->type == XyBitmap::PLANNA) == (config.xy_color_space == XY_CS_AYUV_PLANAR));
    m_bitmaps.push_back({id, pixels});
}

STDMETHODIMP XySubRenderFrame::NonDelegatingQueryInterface( REFIID riid, void** ppv )
{
    return
        QI(IXySubRenderFrame)
        __super::NonDelegatingQueryInterface(riid, ppv);
}

STDMETHODIMP XySubRenderFrame::GetOutputRect( RECT *outputRect )
{
    TRACE_SUB_RENDER_FRAME(outputRect<<" "<<config.output_rect);
    if (!outputRect)
    {
        return E_POINTER;
    }
    *outputRect = config.output_rect;
    return S_OK;
}

STDMETHODIMP XySubRenderFrame::GetClipRect( RECT *clipRect )
{
    TRACE_SUB_RENDER_FRAME(clipRect<<" "<<config.clip_rect);
    if (!clipRect)
    {
        return E_POINTER;
    }
    *clipRect = config.clip_rect;
    return S_OK;
}

STDMETHODIMP XySubRenderFrame::GetXyColorSpace( int *xyColorSpace )
{
    TRACE_SUB_RENDER_FRAME(xyColorSpace<<" "<<config.xy_color_space);
    if (!xyColorSpace)
    {
        return E_POINTER;
    }
    *xyColorSpace = config.xy_color_space;
    return S_OK;
}

STDMETHODIMP XySubRenderFrame::GetBitmapCount( int *count )
{
    TRACE_SUB_RENDER_FRAME(count<<" "<<m_bitmaps.size());
    if (!count)
    {
        return E_POINTER;
    }
    *count = static_cast<int>(m_bitmaps.size());
    return S_OK;
}

STDMETHODIMP XySubRenderFrame::GetBitmap( int index, ULONGLONG *id, POINT *position, SIZE *size, LPCVOID *pixels, int *pitch )
{
    if (index<0 || index>=(int)m_bitmaps.size())
    {
        return E_INVALIDARG;
    }
    if (id)
    {
        *id = m_bitmaps[index].id;
    }
    const XyBitmap& bitmap = *m_bitmaps[index].pixels;
    if (position)
    {
        position->x = bitmap.x + config.output_rect.left;
        position->y = bitmap.y + config.output_rect.top;
    }
    if (size)
    {
        size->cx = bitmap.w;
        size->cy = bitmap.h;
    }
    if (pixels)
    {
        *pixels = bitmap.plans[0];
    }
    if (pitch)
    {
        *pitch = bitmap.pitch;
    }
    TRACE_SUB_RENDER_FRAME(index<<" id: "<<m_bitmaps[index].id
        <<" dirty_rect: x "<<bitmap.x+config.output_rect.left<<", y "<<bitmap.y + config.output_rect.top
        <<", w "<<bitmap.w<<", h "<<bitmap.h
        <<" pitch:"<<bitmap.pitch<<" pixels:"<<(void*)bitmap.plans[0]);
    return S_OK;
}

STDMETHODIMP XySubRenderFrame::GetBitmapExtra( int index, LPVOID extra_info )
{
    if (index<0 || index>=(int)m_bitmaps.size())
    {
        return E_INVALIDARG;
    }
    if (extra_info && config.xy_color_space == XY_CS_AYUV_PLANAR)
    {
        const XyBitmap& bitmap = *m_bitmaps[index].pixels;
        XyPlannerFormatExtra *output = reinterpret_cast<XyPlannerFormatExtra*>(extra_info);

        output->plans[0] = bitmap.plans[0];
        output->plans[1] = bitmap.plans[1];
        output->plans[2] = bitmap.plans[2];
        output->plans[3] = bitmap.plans[3];

        TRACE_SUB_RENDER_FRAME(index<<" "<<(void*)bitmap.plans[0]<<" "
            <<(void*)bitmap.plans[1]<<" "
            <<(void*)bitmap.plans[2]<<" "
            <<(void*)bitmap.plans[3]);
    }
    return S_OK;
}

//////////////////////////////////////////////////////////////////////////
//
// XySubRenderFrameConfig
// 

XySubRenderFrameConfig::XySubRenderFrameConfig(XyColorSpace space, const RECT& output,
    const RECT& clip, const XyRenderSettings& settings)
    : output_rect(output), clip_rect(clip), xy_color_space(space)
    , subpixel(settings.subpixel), color(space, settings)
{
}

XyColorTransform::XyColorTransform(XyColorSpace space, const XyRenderSettings& settings)
{
    switch (space) {
    case XY_CS_AYUV_PLANAR:
    case XY_CS_AYUV:
    case XY_CS_AUYV:
        mode = Mode::Yuv;
        toYuv = ColorConvTable::GetRgbToYuv(settings.matrix, settings.range, space == XY_CS_AUYV);
        break;
    case XY_CS_ARGB:
    case XY_CS_ARGB_F:
        if (settings.compact_correction) mode = settings.tv_level ? Mode::CompactTv : Mode::CompactPc;
        else if (settings.tv_level) mode = Mode::Tv;
        break;
    }
}

size_t XyColorTransform::Hash() const
{
    return std::hash<ColorConvTable::RgbToYuv>{}(toYuv) ^ static_cast<size_t>(mode);
}

DWORD XyColorTransform::TransColor(DWORD argb) const
{
    switch (mode) {
    case Mode::Yuv:
        return (argb & 0xff000000) | toYuv((argb >> 16) & 255, (argb >> 8) & 255, argb & 255);
    case Mode::Tv:
        return ColorConvTable::RGB_PC_TO_TV(argb);
    case Mode::CompactPc:
    case Mode::CompactTv:
        return ColorConvTable::VSFilterCompactCorretion(argb, mode == Mode::CompactTv);
    default:
        return argb;
    }
}
