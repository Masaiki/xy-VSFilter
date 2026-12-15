#ifndef __DRAW_ITEM_21D18040_C396_4CA5_BFCE_5616A63F2C56_H__
#define __DRAW_ITEM_21D18040_C396_4CA5_BFCE_5616A63F2C56_H__

#include <WTypes.h>
#include <functional>
#include "RTS.h"
#include <atlcoll.h>
#include <boost/shared_ptr.hpp>
#include "xy_bitmap.h"

// Independent raster jobs or disjoint scanline bands. The caller also
// drains the queue, including when no thread pool work can be created.
unsigned DrawWorkerLimit();
void RunDrawTasks(size_t count, const std::function<void(size_t)>& draw);

class OverlayPaintMachine;
typedef ::boost::shared_ptr<OverlayPaintMachine> SharedPtrOverlayPaintMachine;

class CClipperPaintMachine;
typedef ::boost::shared_ptr<CClipperPaintMachine> SharedPtrCClipperPaintMachine;

class DrawItemHashKey;
typedef ::boost::shared_ptr<DrawItemHashKey> SharedPtrDrawItemHashKey;

struct DrawItem
{
public:
    SharedPtrOverlayPaintMachine  overlay_paint_machine;
    CRect clip_rect;
    SharedPtrCClipperPaintMachine clipper;
    int   xsub;
    int   ysub;
    DWORD switchpts[6];
    bool  fBody;
    bool  fBorder;
    SharedPtrConstModPaintSource mod_paint_source;

    bool  use_addition_draw;

    SharedPtrDrawItemHashKey m_key;
public:
    CRectCoor2 GetDirtyRect();
    static CRectCoor2 Draw        ( XyBitmap *bitmap, DrawItem& draw_item, const CRectCoor2& clip_rect );
    static CRectCoor2 AlphaBltDraw( XyBitmap *bitmap, DrawItem& draw_item, const CRectCoor2& clip_rect );
    static CRectCoor2 AdditionDraw( XyBitmap *bitmap, DrawItem& draw_item, const CRectCoor2& clip_rect );
    static CRectCoor2 ModPaintDraw( XyBitmap *bitmap, DrawItem& draw_item, const CRectCoor2& clip_rect );
    const SharedPtrDrawItemHashKey& GetHashKey();

    static boost::shared_ptr<DrawItem> CreateDrawItem(const SharedPtrOverlayPaintMachine& overlay_paint_machine,
        const CRect& clipRect,
        const SharedPtrCClipperPaintMachine &clipper,
        int xsub, int ysub,
        const DWORD* switchpts, bool fBody, bool fBorder,
        const SharedPtrConstModPaintSource& mod_paint_source = SharedPtrConstModPaintSource());
};

typedef ::boost::shared_ptr<DrawItem> SharedPtrDrawItem;

typedef CAtlList<DrawItem> DrawItemList;

typedef CAtlList<DrawItemList> DrawItemListList;


struct CompositeDrawItem;
typedef CAtlList<CompositeDrawItem> CompositeDrawItemList;
typedef CAtlList<CompositeDrawItemList> CompositeDrawItemListList;

struct CompositeDrawItem
{
public:
    SharedPtrDrawItem shadow;
    SharedPtrDrawItem outline;
    SharedPtrDrawItem body;
public:
    static CRectCoor2 GetDirtyRect( CompositeDrawItem& item );

    static void Draw(XySubRenderFrame**output, CompositeDrawItemListList& compDrawItemListList, bool allowAddition);
    static void DrawDirect(SubPicDesc& target, CompositeDrawItemListList& compDrawItemListList);
};

struct GroupedDrawItems
{
public:
    CAtlList<SharedPtrDrawItem> draw_item_list;
    CRectCoor2 clip_rect;
public:
    // Returns true for a new bitmap that Render must fill before use.
    bool Lookup(SharedPtrXyBitmap *bitmap, ULONGLONG *bitmap_identity_num);
    void Render(XyBitmap* bitmap);
    void DrawDirect(XyBitmap* bitmap);

    void CreateHashKey(GroupedDrawItemsHashKey *key);
};

#endif // __DRAW_ITEM_21D18040_C396_4CA5_BFCE_5616A63F2C56_H__
