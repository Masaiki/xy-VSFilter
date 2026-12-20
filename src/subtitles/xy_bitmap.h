#ifndef __XY_BITMAP_674EB983_2A49_432D_A750_62C3B3E9DA67_H__
#define __XY_BITMAP_674EB983_2A49_432D_A750_62C3B3E9DA67_H__

#include <atltypes.h>
#include <boost/shared_ptr.hpp>
#include "../subpic/color_conv_table.h"
#include "XySubRenderIntf.h"
#include "subpixel_position_controler.h"

struct SubPicDesc;

class XyBitmap
{
public:
    enum MemLayout { PACK, PLANNA, RESERVED };

    int type;
    
    int x, y, w, h;
    int pitch, bpp;
    void* bits;
    BYTE* plans[4];
public:
    XyBitmap()
    {
        x = y = w = h = 0;
        type = 0;
        pitch = 0;
        bits = NULL;
        plans[0] = plans[1] = plans[2] = plans[3] = NULL;
    }
    ~XyBitmap();

    static XyBitmap *CreateBitmap(const CRect& target_rect, MemLayout layout, bool inverted_alpha = true);

    void Reset(const CRect& target_rect, MemLayout layout, bool inverted_alpha);
    static void FlipAlphaValue( LPVOID pixels, int w, int h, int pitch );
    static void AlphaBltPack(SubPicDesc& spd, POINT pos, SIZE size, LPCVOID pixels, int pitch);
    static void AlphaBltPlannar(SubPicDesc& spd, POINT pos, SIZE size, const XyPlannerFormatExtra& pixels, int pitch);

private:
    size_t capacity = 0;
    static void ClearBitmap(XyBitmap *bitmap, bool inverted_alpha);
};

struct XySubRenderFrameConfig;

class XySubRenderFrame: public CUnknown, public IXySubRenderFrame
{
public:
    DECLARE_IUNKNOWN;
    STDMETHODIMP NonDelegatingQueryInterface(REFIID riid, void** ppv);

    STDMETHODIMP GetOutputRect(RECT *outputRect);
    STDMETHODIMP GetClipRect(RECT *clipRect);
    STDMETHODIMP GetXyColorSpace(int *xyColorSpace);
    STDMETHODIMP GetBitmapCount(int *count);
    STDMETHODIMP GetBitmap(int index, ULONGLONG *id, POINT *position, SIZE *size, LPCVOID *pixels, int *pitch);
    STDMETHODIMP GetBitmapExtra(int index, LPVOID extra_info);
public:
    static XySubRenderFrame* Create(const XySubRenderFrameConfig& cfg, UINT bitmap_count);
    XySubRenderFrame();
    ~XySubRenderFrame();

    typedef ::boost::shared_ptr<XyBitmap> SharedBitmap;
public:
    CAtlArray<SharedBitmap> m_bitmaps;
    CAtlArray<ULONGLONG> m_bitmap_ids;
    CRect m_output_rect;
    CRect m_clip_rect;
    XyColorSpace m_xy_color_space;
};

typedef ::boost::shared_ptr<XySubRenderFrame> SharedPtrXySubRenderFrame;

struct XyRenderSettings
{
    SubpixelPositionControler subpixel;
    ColorConvTable::YuvMatrixType matrix = ColorConvTable::BT601;
    ColorConvTable::YuvRangeType range = ColorConvTable::RANGE_TV;
    bool compact_correction = false;
    bool tv_level = false;
};

struct XySubRenderFrameConfig
{
    XySubRenderFrameConfig() = default;
    XySubRenderFrameConfig(XyColorSpace space, const RECT& output, const RECT& clip, const XyRenderSettings& settings = {});
    DWORD TransColor(DWORD argb) const;

    CRect output_rect;
    CRect clip_rect;
    XyColorSpace xy_color_space = XY_CS_ARGB;
    XyBitmap::MemLayout bitmap_layout = XyBitmap::PACK;
    SubpixelPositionControler subpixel;
    bool vsfilter_compact_rgb_correction = false;
    bool rgb_output_tv_level = false;
    ColorConvTable::RgbToYuv rgb_to_yuv = nullptr;

    bool operator==(const XySubRenderFrameConfig& other) const
    {
        return output_rect == other.output_rect && clip_rect == other.clip_rect &&
            xy_color_space == other.xy_color_space && subpixel.GetSubpixelLevel() == other.subpixel.GetSubpixelLevel() &&
            rgb_to_yuv == other.rgb_to_yuv && rgb_output_tv_level == other.rgb_output_tv_level &&
            vsfilter_compact_rgb_correction == other.vsfilter_compact_rgb_correction;
    }
};

#endif // __XY_BITMAP_674EB983_2A49_432D_A750_62C3B3E9DA67_H__
