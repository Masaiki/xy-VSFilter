#ifndef __XY_BITMAP_674EB983_2A49_432D_A750_62C3B3E9DA67_H__
#define __XY_BITMAP_674EB983_2A49_432D_A750_62C3B3E9DA67_H__

#include <atltypes.h>
#include <memory>
#include <vector>
#include "../subpic/color_conv_table.h"
#include "XySubRenderIntf.h"
#include "subpixel_position_controler.h"

struct SubPicDesc;

class XyBitmap
{
public:
    enum MemLayout { PACK, PLANNA };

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

    XyBitmap(const CRect& rect, XyColorSpace space) : XyBitmap() { Reset(rect, space); }
    void Reset(const CRect& rect, XyColorSpace space);
    void FinishInvertedAlpha(XyColorSpace output);

    static void FlipAlphaValue( LPVOID pixels, int w, int h, int pitch );
    static void AlphaBltPack(SubPicDesc& spd, POINT pos, SIZE size, LPCVOID pixels, int pitch);
    static void AlphaBltPlannar(SubPicDesc& spd, POINT pos, SIZE size, const XyPlannerFormatExtra& pixels, int pitch);

private:
    size_t capacity = 0;
    static void ClearBitmap(XyBitmap *bitmap, bool inverted_alpha);
};

struct XyRenderSettings
{
    SubpixelPositionControler subpixel;
    ColorConvTable::YuvMatrixType matrix = ColorConvTable::BT601;
    ColorConvTable::YuvRangeType range = ColorConvTable::RANGE_TV;
    bool compact_correction = false;
    bool tv_level = false;
};

class XyColorTransform
{
public:
    XyColorTransform() = default;
    XyColorTransform(XyColorSpace space, const XyRenderSettings& settings);
    DWORD TransColor(DWORD argb) const;
    size_t Hash() const;
    bool operator==(const XyColorTransform& rhs) const { return mode == rhs.mode && toYuv == rhs.toYuv; }

private:
    enum class Mode { Identity, Tv, CompactPc, CompactTv, Yuv };
    Mode mode = Mode::Identity;
    ColorConvTable::RgbToYuv toYuv = nullptr;
};

struct XySubRenderFrameConfig
{
    XySubRenderFrameConfig()
        : output_rect(0, 0, 0, 0), clip_rect(0, 0, 0, 0) {}
    XySubRenderFrameConfig(XyColorSpace space, const RECT& output, const RECT& clip, const XyRenderSettings& settings = {});
    DWORD TransColor(DWORD argb) const { return color.TransColor(argb); }
    // The legacy renderer draws inverted alpha, even for a normal-alpha consumer.
    XyColorSpace InvertedSpace() const { return xy_color_space == XY_CS_ARGB_F ? XY_CS_ARGB : xy_color_space; }
    CRect ToLocal(const CRect& rect) const { return rect - output_rect.TopLeft(); }

    CRect output_rect;
    CRect clip_rect;
    XyColorSpace xy_color_space = XY_CS_ARGB;
    SubpixelPositionControler subpixel;
    XyColorTransform color;

    bool operator==(const XySubRenderFrameConfig& other) const
    {
        return output_rect == other.output_rect && clip_rect == other.clip_rect &&
            xy_color_space == other.xy_color_space && subpixel.GetSubpixelLevel() == other.subpixel.GetSubpixelLevel() &&
            color == other.color;
    }
};

// Bitmaps are always local to output_rect. The COM boundary alone translates
// them back to consumer coordinates. IDs travel with their pixel storage.
class XySubRenderFrame : public CUnknown, public IXySubRenderFrame
{
public:
    using SharedBitmap = std::shared_ptr<XyBitmap>;
    struct Bitmap {
        ULONGLONG id;
        SharedBitmap pixels;
    };

    explicit XySubRenderFrame(const XySubRenderFrameConfig& config, size_t capacity);
    const XySubRenderFrameConfig config;
    void AddBitmap(const SharedBitmap& pixels, ULONGLONG id = NextBitmapId());
    const Bitmap& At(size_t index) const { return m_bitmaps[index]; }

    DECLARE_IUNKNOWN;
    STDMETHODIMP NonDelegatingQueryInterface(REFIID riid, void** ppv);

    STDMETHODIMP GetOutputRect(RECT *outputRect);
    STDMETHODIMP GetClipRect(RECT *clipRect);
    STDMETHODIMP GetXyColorSpace(int *xyColorSpace);
    STDMETHODIMP GetBitmapCount(int *count);
    STDMETHODIMP GetBitmap(int index, ULONGLONG *id, POINT *position, SIZE *size, LPCVOID *pixels, int *pitch);
    STDMETHODIMP GetBitmapExtra(int index, LPVOID extra_info);

private:
    static ULONGLONG NextBitmapId();
    std::vector<Bitmap> m_bitmaps;
};

#endif // __XY_BITMAP_674EB983_2A49_432D_A750_62C3B3E9DA67_H__
