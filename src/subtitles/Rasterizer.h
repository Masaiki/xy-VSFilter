/*
 *	Copyright (C) 2003-2006 Gabest
 *	http://www.gabest.org
 *
 *  This Program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 *
 *  This Program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with GNU Make; see the file COPYING.  If not, write to
 *  the Free Software Foundation, 675 Mass Ave, Cambridge, MA 02139, USA.
 *  http://www.gnu.org/copyleft/gpl.html
 *
 */

#pragma once

#include <memory>
#include <vector>
#include "../SubPic/ISubPic.h"
#include "xy_malloc.h"

#ifdef _OPENMP
#include <omp.h>
#endif

#define PT_MOVETONC 0xfe
#define PT_BSPLINETO 0xfc
#define PT_BSPLINEPATCHTO 0xfa

typedef struct {
    int left, top;
    int w, h;                   // width, height
    unsigned char *buffer;      // w x h buffer
} Bitmap;

struct PathData
{
public:
    PathData();
    ~PathData();

    PathData(const PathData&);//important! disable default copy constructor
    const PathData& operator=(const PathData&);
    bool operator==(const PathData& rhs)const;

    void _TrashPath();
    bool BeginPath(HDC hdc);
    bool EndPath(HDC hdc);
    bool PartialBeginPath(HDC hdc, bool bClearPath);
    bool PartialEndPath(HDC hdc, long dx, long dy);
    
    void AlignLeftTop(CPoint *left_top, CSize *size);

    BYTE* mpPathTypes;
    POINT* mpPathPoints;
    int mPathPoints;
};

typedef std::shared_ptr<const PathData> SharedPtrConstPathData;
typedef std::shared_ptr<PathData> SharedPtrPathData;


typedef std::pair<unsigned __int64, unsigned __int64> tSpan;
typedef std::vector<tSpan> tSpanBuffer;

class ScanLineData
{
    bool fFirstSet;
    CPoint firstp, lastp;

private:
    int mWidth, mHeight;

    tSpanBuffer mOutline;

    enum {
        LINE_DOWN,
        LINE_UP
    };

    struct Edge {
        int next;
        int posandflag;
    };

public:
    // Scratch storage is only needed while converting paths. Keep it out of
    // cached outlines and share capacity across a batch on the same worker.
    struct Scratch {
        std::vector<Edge> edges;
        std::vector<unsigned> rows;
        std::vector<int> crossings;
    };

private:
    Scratch* m_scratch = nullptr;
    unsigned mEdgeNext;

    typedef unsigned char byte;

private:
    enum class Curve { Bezier, BSpline, ModBSpline };
    void _EvaluateBezier(const PathData& path_data, int ptbase, Curve curve);
    void _EvaluateLine(const PathData& path_data, int pt1idx, int pt2idx);
    void _EvaluateLine(int x0, int y0, int x1, int y1);	
    // The following function is templated and forcingly inlined for performance sake
    template<int flag> __forceinline void _EvaluateLine(int x0, int y0, int x1, int y1);

public:
    ScanLineData();
    virtual ~ScanLineData();

    bool ScanConvert(const PathData& path_data, const CSize& size, Scratch& scratch, bool mod_compatibility_mode);
    void DeleteOutlines();

    friend class Rasterizer;
    friend class ScanLineData2;
};

typedef std::shared_ptr<const ScanLineData> SharedPtrConstScanLineData;
typedef std::shared_ptr<ScanLineData> SharedPtrScanLineData;

class ScanLineData2
{
public:
    ScanLineData2():mPathOffsetX(0),mPathOffsetY(0),mWideBorder(0){}
    ScanLineData2(const CPoint& left_top, const SharedPtrConstScanLineData& scan_line_data)
        :m_scan_line_data(scan_line_data)
        ,mPathOffsetX(left_top.x)
        ,mPathOffsetY(left_top.y)
    {
    }
    void SetOffset(const CPoint& offset)
    {
        mPathOffsetX = offset.x;
        mPathOffsetY = offset.y;
    }
    bool CreateWidenedRegion(int borderX, int borderY,
        bool vsfilter_mod_compatibility = false);
private:
    SharedPtrConstScanLineData m_scan_line_data;
    int mPathOffsetX, mPathOffsetY;	
    tSpanBuffer mWideOutline;
    int mWideBorder;

    friend class Rasterizer;
};

typedef std::shared_ptr<const ScanLineData2> SharedPtrConstScanLineData2;
typedef std::shared_ptr<ScanLineData2> SharedPtrScanLineData2;

typedef std::shared_ptr<BYTE> SharedPtrByte;

struct Overlay
{
public:
    Overlay()
    {
        mOffsetX=mOffsetY=mWidth=mHeight=0;
        mOverlayWidth=mOverlayHeight=mOverlayPitch=0;
        mBodyLeft=mBodyWidth=0;
        mVsFilterModGradientWidth=mVsFilterModGradientHeight=0;
        mVsFilterModGradientOffsetX=mVsFilterModGradientOffsetY=0;
        mfWideOutlineEmpty = false;
    }
    ~Overlay()
    {
        CleanUp();       
    }

    void CleanUp()
    {
        mBody.reset();
        mBorder.reset();
        mOffsetX=mOffsetY=mWidth=mHeight=0;
        mOverlayWidth=mOverlayHeight=mOverlayPitch=0;
        mBodyLeft=mBodyWidth=0;
        mVsFilterModGradientWidth=mVsFilterModGradientHeight=0;
        mVsFilterModGradientOffsetX=mVsFilterModGradientOffsetY=0;
        mfWideOutlineEmpty = false;
    }

    void FillAlphaMash(byte* outputAlphaMask, bool fBody, bool fBorder, 
        int x, int y, int w, int h, 
        const byte* pAlphaMask, int pitch, DWORD color_alpha);

    Overlay* GetSubpixelVariance(unsigned int xshift, unsigned int yshift);
public:
    SharedPtrByte mBody;
    SharedPtrByte mBorder;
    int mOffsetX, mOffsetY;
    int mWidth, mHeight;

    int mOverlayWidth, mOverlayHeight, mOverlayPitch;
    // Unpadded path bounds in eighth-pixels relative to the overlay.
    int mBodyLeft, mBodyWidth;
    int mVsFilterModGradientWidth, mVsFilterModGradientHeight;
    int mVsFilterModGradientOffsetX, mVsFilterModGradientOffsetY;

    bool mfWideOutlineEmpty;//specially for blur
};

typedef std::shared_ptr<Overlay> SharedPtrOverlay;

struct GrayImage2
{
public:
    CPoint left_top;
    CSize size;
    int pitch;
    SharedPtrByte data;
};

typedef std::shared_ptr<GrayImage2> SharedPtrGrayImage2;

class XyBitmap;
class Rasterizer
{
private:
    static bool ModBlur(const Overlay& input_overlay, float be_strength,
        double gaussian_blur_strength, SharedPtrOverlay output_overlay);

    typedef unsigned char byte;

public:
    static const float GAUSSIAN_BLUR_THREHOLD;
public:

    static bool Rasterize(const ScanLineData2& scan_line_data2, int xsub, int ysub,
        SharedPtrOverlay overlay, bool vsfilter_mod_compatibility = false);

    static bool IsItReallyBlur(float be_strength, double gaussian_blur_strength, bool mod = false);
    static bool OldFixedPointBlur(const Overlay& input_overlay, float be_strength, double gaussian_blur_strength, 
        double target_scale_x, double target_scale_y, SharedPtrOverlay output_overlay);

    static bool Blur(const Overlay& input_overlay, float be_strength, double gaussian_blur_strength, 
        double target_scale_x, double target_scale_y, SharedPtrOverlay output_overlay);
    static bool Blur(const Overlay& input_overlay, float be_strength, double gaussian_blur_strength,
        double target_scale_x, double target_scale_y, SharedPtrOverlay output_overlay,
        bool vsfilter_mod_compatibility);

    static bool BeBlur(const Overlay& input_overlay, float be_strength, float target_scale_x, float target_scale_y, 
        SharedPtrOverlay output_overlay);

    static bool GaussianBlur( const Overlay& input_overlay, double gaussian_blur_strength, 
        double target_scale_x, double target_scale_y, 
        SharedPtrOverlay output_overlay );

    static CRect DrawSolid(XyBitmap& target, const Overlay& overlay, CRect clip,
                          CPoint p, DWORD color, bool body, bool border);

    static SharedPtrByte CompositeAlphaMask(const SharedPtrOverlay& overlay, const CRect& clipRect, 
        const GrayImage2* alpha_mask, 
        int xsub, int ysub, const DWORD* switchpts, bool fBody, bool fBorder, 
        CRect *outputDirtyRect);

    // Keep the native 6-bit coverage used by VSFilterMod's gradient/image
    // kernels.  CompositeAlphaMask intentionally expands coverage to 8-bit
    // for the legacy packed-pixel path, which introduces an extra rounding
    // step when several MOD layers overlap.
    static SharedPtrByte CompositeModAlphaMask(const SharedPtrOverlay& overlay,
        const CRect& clipRect, const GrayImage2* alpha_mask,
        int xsub, int ysub, bool fBody, bool fBorder,
        CRect *outputDirtyRect);

    static void Draw(XyBitmap* bitmap, 
        SharedPtrOverlay overlay, 
        const CRect& clipRect, 
        byte* s_base, 
        int xsub, int ysub, 
        const DWORD* switchpts, bool fBody, bool fBorder);

    static void FillSolidRect(SubPicDesc& spd, int x, int y, int nWidth, int nHeight, DWORD lColor);

    static void AdditionDraw(XyBitmap         *bitmap   , 
                             SharedPtrOverlay  overlay  , 
                             const CRect      &clipRect , 
                             byte             *s_base   , 
                             int               xsub     ,
                             int               ysub     ,
                             const DWORD      *switchpts, 
                             bool              fBody    , 
                             bool              fBorder);
};

