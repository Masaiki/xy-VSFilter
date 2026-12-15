#include "stdafx.h"
#include "draw_item.h"
#include <atomic>
#include <vector>
#include <algorithm>
#include <boost/shared_ptr.hpp>
#include "xy_overlay_paint_machine.h"
#include "xy_clipper_paint_machine.h"
#include "../SubPic/ISubPic.h"
#include "xy_bitmap.h"

#if ENABLE_XY_LOG_TRACE_DRAW
#  define TRACE_DRAW(msg) XY_LOG_TRACE(msg)
#else
#  define TRACE_DRAW(msg)
#endif

using namespace std;

namespace
{
BYTE MultiplyModCoverage(BYTE coverage, BYTE color_alpha)
{
    return static_cast<BYTE>((static_cast<unsigned>(coverage) * color_alpha + 32) >> 6);
}

void BlendPackedPixel(DWORD* destination, DWORD color, BYTE alpha)
{
    const int inverse_alpha = 256 - alpha;
    const int source_alpha = alpha + 1;
    *destination =
        ((((*destination & 0x00ff00ff) * inverse_alpha
            + (color & 0x00ff00ff) * source_alpha) & 0xff00ff00) >> 8)
        | ((((*destination & 0x0000ff00) * inverse_alpha
            + (color & 0x0000ff00) * source_alpha) & 0x00ff0000) >> 8)
        | ((((*destination >> 8) & 0x00ff0000) * inverse_alpha) & 0xff000000);
}

void BlendPlanarPixel(BYTE* destination_a, BYTE* destination_y,
    BYTE* destination_u, BYTE* destination_v, DWORD color, BYTE alpha)
{
    const int inverse_alpha = 256 - alpha;
    const int source_alpha = alpha + 1;
    *destination_y = static_cast<BYTE>(
        (*destination_y * inverse_alpha + ((color >> 16) & 0xff) * source_alpha) >> 8);
    *destination_u = static_cast<BYTE>(
        (*destination_u * inverse_alpha + ((color >> 8) & 0xff) * source_alpha) >> 8);
    *destination_v = static_cast<BYTE>(
        (*destination_v * inverse_alpha + (color & 0xff) * source_alpha) >> 8);
    *destination_a = static_cast<BYTE>((*destination_a * inverse_alpha) >> 8);
}
}

//////////////////////////////////////////////////////////////////////////
//
// DrawItem
// 
CRectCoor2 DrawItem::GetDirtyRect()
{
    CRectCoor2 r;
    if(!switchpts || !fBody && !fBorder) return(r);

    ASSERT(overlay_paint_machine);
    CRectCoor2 overlay_rect = overlay_paint_machine->CalcDirtyRect();

    // Remember that all subtitle coordinates are specified in 1/8 pixels
    // (x+4)>>3 rounds to nearest whole pixel.
    // ??? What is xsub, ysub, mOffsetX and mOffsetY ?
    int x = (xsub + overlay_rect.left + 4)>>3;
    int y = (ysub + overlay_rect.top + 4)>>3;
    int w = overlay_rect.Width()>>3;
    int h = overlay_rect.Height()>>3;
    r = clip_rect & CRect(x, y, x+w, y+h);
    r &= clipper->CalcDirtyRect();

    //expand the rect, so that it is possible to perform chroma sub-sampling
    r.left &= ~1;
    r.right = (r.right + 1)&~1;
    r.top &= ~1;
    r.bottom = (r.bottom + 1)&~1;
    return r;
}

CRectCoor2 DrawItem::Draw( XyBitmap* bitmap, DrawItem& draw_item, const CRectCoor2& clip_rect )
{
    if (draw_item.mod_paint_source) {
        return ModPaintDraw(bitmap, draw_item, clip_rect);
    }

    return draw_item.use_addition_draw
        ? AdditionDraw(bitmap, draw_item, clip_rect)
        : AlphaBltDraw(bitmap, draw_item, clip_rect);
}

CRectCoor2 DrawItem::AlphaBltDraw( XyBitmap* bitmap, DrawItem& draw_item, const CRectCoor2& clip_rect )
{
    CRect result;
    SharedPtrGrayImage2 alpha_mask;
    draw_item.clipper->Paint(&alpha_mask);

    ASSERT(draw_item.overlay_paint_machine);
    const auto& overlay = draw_item.overlay_paint_machine->Paint();

    const CRect clip = draw_item.clip_rect & clip_rect;
    // Avoid a full temporary alpha plane for narrow, solid spans. Wider spans
    // benefit from the vectorized mask and blend loops below.
    if (!alpha_mask && draw_item.switchpts[1] == 0xffffffff && bitmap->type == XyBitmap::PACK &&
        (std::min)(clip.Width(), overlay->mOverlayWidth) <= 32) {
        return Rasterizer::DrawSolid(*bitmap, *overlay, clip, CPoint(draw_item.xsub, draw_item.ysub),
            draw_item.switchpts[0], draw_item.fBody, draw_item.fBorder);
    }
    const SharedPtrByte& alpha = Rasterizer::CompositeAlphaMask(overlay, clip, alpha_mask.get(),
        draw_item.xsub, draw_item.ysub, draw_item.switchpts, draw_item.fBody, draw_item.fBorder,
        &result);

    Rasterizer::Draw(bitmap, overlay, result, alpha.get(),
        draw_item.xsub, draw_item.ysub, draw_item.switchpts, draw_item.fBody,
        draw_item.fBorder);
    return result;
}

CRectCoor2 DrawItem::ModPaintDraw(XyBitmap* bitmap, DrawItem& draw_item,
    const CRectCoor2& clip_rect)
{
    CRect result;
    SharedPtrGrayImage2 alpha_mask;
    draw_item.clipper->Paint(&alpha_mask);

    ASSERT(draw_item.overlay_paint_machine);
    const auto& overlay = draw_item.overlay_paint_machine->Paint();

    const SharedPtrByte& coverage = Rasterizer::CompositeModAlphaMask(
        overlay, draw_item.clip_rect & clip_rect, alpha_mask.get(),
        draw_item.xsub, draw_item.ysub,
        draw_item.fBody, draw_item.fBorder, &result);
    if (!coverage || result.IsRectEmpty() || !bitmap) {
        return result;
    }

    const int overlay_x = (draw_item.xsub + overlay->mOffsetX + 4) >> 3;
    const int overlay_y = (draw_item.ysub + overlay->mOffsetY + 4) >> 3;
    const int xo = result.left - overlay_x;
    const int yo = result.top - overlay_y;
    const int width = result.Width();
    const int height = result.Height();
    const BYTE* source = coverage.get() + overlay->mOverlayPitch * yo + xo;
    const bool single_layer = draw_item.switchpts[1] == 0xffffffff;
    const int switch_x = static_cast<int>(draw_item.switchpts[3]);
    const int subpixel_x = draw_item.xsub & 7;
    const int subpixel_y = draw_item.ysub & 7;
    const int mod_gradient_width = overlay->mVsFilterModGradientWidth > 0
        ? overlay->mVsFilterModGradientWidth
        : overlay->mOverlayWidth;
    const int mod_gradient_height = overlay->mVsFilterModGradientHeight > 0
        ? overlay->mVsFilterModGradientHeight
        : overlay->mOverlayHeight;
    const int mod_overlay_x = (draw_item.xsub
        + overlay->mVsFilterModGradientOffsetX + 4) >> 3;
    const int mod_overlay_y = (draw_item.ysub
        + overlay->mVsFilterModGradientOffsetY + 4) >> 3;
    const int mod_bottom = mod_overlay_y + mod_gradient_height;
    // The output bitmap may cover only a dirty tile. VSFilterMod's gradient and
    // image coordinates are clipped by the subtitle clip, not by that transient
    // destination tile, so keep paint coordinates stable across partial draws.
    const int mod_visible_bottom = min(mod_bottom, draw_item.clip_rect.bottom);
    const int mod_y_offset = max(0, mod_visible_bottom - result.bottom);
    const int image_clip_diff = max(0, mod_bottom - mod_visible_bottom);

    ASSERT(result.left >= bitmap->x && result.top >= bitmap->y
        && result.right <= bitmap->x + bitmap->w
        && result.bottom <= bitmap->y + bitmap->h);

    if (bitmap->type == XyBitmap::PLANNA) {
        const int destination_offset = bitmap->pitch * (result.top - bitmap->y)
            + result.left - bitmap->x;
        BYTE* destination_a = bitmap->plans[0] + destination_offset;
        BYTE* destination_y = bitmap->plans[1] + destination_offset;
        BYTE* destination_u = bitmap->plans[2] + destination_offset;
        BYTE* destination_v = bitmap->plans[3] + destination_offset;
        for (int row = 0; row < height; ++row) {
            const int paint_y = height - row - 1 + mod_y_offset;
            for (int column = 0; column < width; ++column) {
                const int paint_x = result.left - mod_overlay_x + column;
                const int layer = single_layer || paint_x < switch_x + 1 ? 0 : 1;
                const DWORD color = draw_item.mod_paint_source->GetColor(
                    layer, paint_x, paint_y, mod_gradient_width,
                    mod_gradient_height, subpixel_x, subpixel_y,
                    image_clip_diff);
                const BYTE alpha = MultiplyModCoverage(source[column],
                    static_cast<BYTE>(color >> 24));
                BlendPlanarPixel(&destination_a[column], &destination_y[column],
                    &destination_u[column], &destination_v[column], color, alpha);
            }
            source += overlay->mOverlayPitch;
            destination_a += bitmap->pitch;
            destination_y += bitmap->pitch;
            destination_u += bitmap->pitch;
            destination_v += bitmap->pitch;
        }
    } else {
        const int destination_offset = bitmap->pitch * (result.top - bitmap->y)
            + (result.left - bitmap->x) * 4;
        BYTE* destination_row = bitmap->plans[0] + destination_offset;
        for (int row = 0; row < height; ++row) {
            DWORD* destination = reinterpret_cast<DWORD*>(destination_row);
            const int paint_y = height - row - 1 + mod_y_offset;
            for (int column = 0; column < width; ++column) {
                const int paint_x = result.left - mod_overlay_x + column;
                const int layer = single_layer || paint_x < switch_x + 1 ? 0 : 1;
                const DWORD color = draw_item.mod_paint_source->GetColor(
                    layer, paint_x, paint_y, mod_gradient_width,
                    mod_gradient_height, subpixel_x, subpixel_y,
                    image_clip_diff);
                const BYTE alpha = MultiplyModCoverage(source[column],
                    static_cast<BYTE>(color >> 24));
                BlendPackedPixel(&destination[column], color, alpha);
            }
            source += overlay->mOverlayPitch;
            destination_row += bitmap->pitch;
        }
    }
    return result;
}

CRectCoor2 DrawItem::AdditionDraw( XyBitmap *bitmap, DrawItem& draw_item, const CRectCoor2& clip_rect )
{
    TRACE_DRAW("AdditionDraw");
    CRect result;
    SharedPtrGrayImage2 alpha_mask;
    draw_item.clipper->Paint(&alpha_mask);

    ASSERT(draw_item.overlay_paint_machine);
    const auto& overlay = draw_item.overlay_paint_machine->Paint();

    const SharedPtrByte& alpha = Rasterizer::CompositeAlphaMask(overlay, draw_item.clip_rect & clip_rect, alpha_mask.get(),
        draw_item.xsub, draw_item.ysub, draw_item.switchpts, draw_item.fBody, draw_item.fBorder,
        &result);

    Rasterizer::AdditionDraw(bitmap, overlay, result, alpha.get(),
        draw_item.xsub, draw_item.ysub, draw_item.switchpts, draw_item.fBody, draw_item.fBorder);
    return result;
}

SharedPtrDrawItem DrawItem::CreateDrawItem( const SharedPtrOverlayPaintMachine& overlay_paint_machine, const CRect& clipRect,
    const SharedPtrCClipperPaintMachine &clipper, int xsub, int ysub, const DWORD* switchpts, bool fBody, bool fBorder,
    const SharedPtrConstModPaintSource& mod_paint_source )
{
    auto result = boost::make_shared<DrawItem>();
    result->overlay_paint_machine = overlay_paint_machine;
    result->clip_rect             = clipRect;
    result->clipper               = clipper;
    result->xsub                  = xsub;
    result->ysub                  = ysub;

    memcpy(result->switchpts, switchpts, sizeof(result->switchpts));
    result->fBody   = fBody;
    result->fBorder = fBorder;
    result->mod_paint_source = mod_paint_source;

    result->use_addition_draw = false;

    return result;
}

const SharedPtrDrawItemHashKey& DrawItem::GetHashKey()
{
    // Clipped items and direct surface draws never enter the bitmap cache.
    if (!m_key) {
        m_key = boost::make_shared<DrawItemHashKey>(*this);
        m_key->UpdateHashValue();
    }
    return m_key;
}

//////////////////////////////////////////////////////////////////////////
//
// CompositeDrawItem
// 

CRectCoor2 CompositeDrawItem::GetDirtyRect( CompositeDrawItem& item )
{
    CRectCoor2 result;
    if (item.shadow)
    {
        result |= item.shadow->GetDirtyRect();
    }
    if (item.outline)
    {
        result |= item.outline->GetDirtyRect();
    }
    if (item.body)
    {
        result |= *item.body->GetDirtyRect();
    }
    return result;
}

namespace
{
// Splits dirty rectangles into disjoint bitmap rectangles. Rectangle edges cut
// the frame into horizontal bands; each band keeps the union of overlapping
// or touching spans, and identical spans in adjacent bands become one bitmap.
// Bitmaps are ordered by top, then left. An input rectangle belongs to every
// bitmap that holds one of its spans.
class DirtyRectGroups
{
public:
    explicit DirtyRectGroups(const std::vector<CRect>& input)
    {
        for (const CRect& rect : input) {
            m_edges.push_back(rect.top);
            m_edges.push_back(rect.bottom);
        }
        std::sort(m_edges.begin(), m_edges.end());
        m_edges.erase(std::unique(m_edges.begin(), m_edges.end()), m_edges.end());
        m_bands.resize(m_edges.empty() ? 0 : m_edges.size() - 1);

        std::vector<size_t> by_left(input.size());
        for (size_t i = 0; i < input.size(); ++i) by_left[i] = i;
        std::sort(by_left.begin(), by_left.end(),
            [&](size_t a, size_t b) { return input[a].left < input[b].left; });
        for (size_t i : by_left) {
            const CRect& rect = input[i];
            for (size_t band = FirstBand(rect); band < m_bands.size() && m_edges[band] < rect.bottom; ++band) {
                auto& spans = m_bands[band];
                if (spans.empty() || spans.back().right < rect.left)
                    spans.push_back({rect.left, rect.right, -1});
                else
                    spans.back().right = (std::max)(spans.back().right, rect.right);
            }
        }

        for (size_t band = 0; band < m_bands.size(); ++band) {
            size_t above = 0;
            for (Span& span : m_bands[band]) {
                if (band > 0) {
                    const auto& upper = m_bands[band - 1];
                    while (above < upper.size() && upper[above].left < span.left) ++above;
                    if (above < upper.size() && upper[above].left == span.left && upper[above].right == span.right) {
                        span.group = upper[above].group;
                        rects[span.group].bottom = m_edges[band + 1];
                        continue;
                    }
                }
                span.group = static_cast<int>(rects.size());
                rects.push_back(CRect(span.left, m_edges[band], span.right, m_edges[band + 1]));
            }
        }

        // A rectangle meets its bitmaps in increasing id order and never returns
        // to one, so comparing with the last id removes duplicates.
        m_first.reserve(input.size() + 1);
        m_first.push_back(0);
        for (const CRect& rect : input) {
            int last = -1;
            for (size_t band = FirstBand(rect); band < m_bands.size() && m_edges[band] < rect.bottom; ++band) {
                const auto& spans = m_bands[band];
                // The span that absorbed this rectangle starts at or before it.
                const auto span = std::upper_bound(spans.begin(), spans.end(), rect.left,
                    [](LONG left, const Span& s) { return left < s.left; }) - 1;
                if (span->group != last) m_members.push_back(last = span->group);
            }
            m_first.push_back(m_members.size());
        }
    }

    std::vector<CRect> rects;

    template<class Visit>
    void ForEachGroup(size_t input_index, Visit visit) const
    {
        for (size_t i = m_first[input_index]; i < m_first[input_index + 1]; ++i) visit(m_members[i]);
    }

private:
    struct Span { LONG left, right; int group; };

    size_t FirstBand(const CRect& rect) const
    {
        return std::lower_bound(m_edges.begin(), m_edges.end(), rect.top) - m_edges.begin();
    }

    std::vector<LONG> m_edges;
    std::vector<std::vector<Span>> m_bands;
    std::vector<size_t> m_first;
    std::vector<int> m_members;
};

void DecideDrawMethod(CompositeDrawItemListList& compDrawItemListList, const std::vector<CRect>& rects);
}

static void BuildGroupedDrawItems(CompositeDrawItemListList& input,
    CAtlArray<GroupedDrawItems>& output, bool allowAddition)
{
    std::vector<CRect> rects;
    for (POSITION list_pos = input.GetHeadPosition(); list_pos; ) {
        CompositeDrawItemList& list = input.GetNext(list_pos);
        for (POSITION pos = list.GetHeadPosition(); pos; )
            rects.push_back(CompositeDrawItem::GetDirtyRect(list.GetNext(pos)));
    }
    if (allowAddition) DecideDrawMethod(input, rects);
    const DirtyRectGroups groups(rects);
    output.SetCount(groups.rects.size());
    for (size_t id = 0; id < groups.rects.size(); ++id)
        output[id].clip_rect = groups.rects[id];
    // Within each subtitle, draw all shadows, then outlines, then bodies.
    size_t first = 0;
    for (POSITION list_pos = input.GetHeadPosition(); list_pos; ) {
        CompositeDrawItemList& list = input.GetNext(list_pos);
        for (int layer = 0; layer < 3; ++layer) {
            size_t index = first;
            for (POSITION pos = list.GetHeadPosition(); pos; ++index) {
                CompositeDrawItem& item = list.GetNext(pos);
                const SharedPtrDrawItem& draw = layer == 0 ? item.shadow : layer == 1 ? item.outline : item.body;
                if (draw) groups.ForEachGroup(index, [&](int id) { output[id].draw_item_list.AddTail(draw); });
            }
        }
        first += list.GetCount();
    }
}

void CompositeDrawItem::Draw( XySubRenderFrame**output, CompositeDrawItemListList& compDrawItemListList, bool allowAddition )
{
    if (!output)
    {
        return;
    }
    *output = NULL;

    CAtlArray<GroupedDrawItems> grouped_draw_items;
    BuildGroupedDrawItems(compDrawItemListList, grouped_draw_items, allowAddition);

    XySubRenderFrameCreater *render_frame_creater = XySubRenderFrameCreater::GetDefaultCreater();

    *output = render_frame_creater->NewXySubRenderFrame(grouped_draw_items.GetCount());
    XySubRenderFrame& sub_render_frame = **output;

    // The caches stay on this thread and see the same requests in the same
    // order. Each new bitmap belongs to one group, so they are drawn together.
    std::vector<unsigned> new_bitmaps;
    for (unsigned i=0;i<grouped_draw_items.GetCount();i++)
    {
        if (grouped_draw_items[i].Lookup(&sub_render_frame.m_bitmaps.GetAt(i), &sub_render_frame.m_bitmap_ids.GetAt(i)))
            new_bitmaps.push_back(i);
    }
    RunDrawTasks(new_bitmaps.size(), [&](size_t i) {
        const unsigned group = new_bitmaps[i];
        grouped_draw_items[group].Render(sub_render_frame.m_bitmaps[group].get());
    });
}

void CompositeDrawItem::DrawDirect(SubPicDesc& target,
    CompositeDrawItemListList& compDrawItemListList)
{
    if (!target.bits || target.bpp != 32 || target.w <= 0 || target.h <= 0) {
        return;
    }

    CAtlArray<GroupedDrawItems> grouped_draw_items;
    BuildGroupedDrawItems(compDrawItemListList, grouped_draw_items, false);

    // Draw into the caller's RGB32 surface.  The normal frame path first
    // renders onto an opaque-black premultiplied bitmap and then performs a
    // second rounded blend in AlphaBltPack; VSFilterMod's CSRI path blends
    // directly into the supplied BGR surface.  Keeping the destination here
    // makes the MOD path use the same per-pixel operation and avoids losing
    // low-alpha tails in the second blend.
    XyBitmap direct;
    direct.type = XyBitmap::PACK;
    direct.x = 0;
    direct.y = 0;
    direct.w = target.w;
    direct.h = target.h;
    direct.pitch = target.pitch;
    direct.bpp = target.bpp;
    direct.bits = target.bits;
    direct.plans[0] = target.bits;

    for (unsigned i = 0; i < grouped_draw_items.GetCount(); ++i) {
        grouped_draw_items[i].DrawDirect(&direct);
    }

    // XyBitmap owns its allocation by default; this wrapper points into the
    // caller-owned CSRI frame and must not release it in its destructor.
    direct.bits = NULL;
}

namespace
{
void DecideDrawMethod( CompositeDrawItemListList& compDrawItemListList, const std::vector<CRect>& rects )
{
    int count = static_cast<int>(rects.size());
    if (count>128)//this implementation is too slow for input of large scale
    {
        return;
    }
    bool not_lowest[128];
    memset(not_lowest, 0, sizeof(not_lowest));

    POSITION list_pos = compDrawItemListList.GetHeadPosition();
    int rect_index = 0;
    bool *not_lowest1 = not_lowest;
    for (;list_pos;)
    {
        CompositeDrawItemList& compDrawItemList = compDrawItemListList.GetNext(list_pos);
        POSITION item_pos = compDrawItemList.GetHeadPosition();
        for (; item_pos; )
        {
            CompositeDrawItem& comp_draw_item = compDrawItemList.GetNext(item_pos);
            const CRect &rect = rects[rect_index++];

            bool *not_lowest2 = not_lowest1;
            for (int other = rect_index; other < count; ++other)
            {
                const CRect &other_rect = rects[other];
                not_lowest2++;
                if (!*not_lowest2)
                {
                    if (!(rect.left  >= other_rect.right || 
                          rect.right <= other_rect.left  || 
                          rect.top   >= other_rect.bottom||
                          rect.bottom<= other_rect.top))
                    {
                        *not_lowest2 = true;
                    }
                }
            }
            if (!*not_lowest1)
            {
                if (comp_draw_item.shadow ) comp_draw_item.shadow->use_addition_draw  = true;
                int n = !!comp_draw_item.body + !!comp_draw_item.outline + !!comp_draw_item.shadow;
                if (n==1 || 
                    (!comp_draw_item.shadow && comp_draw_item.outline && !comp_draw_item.outline->fBody))
                {
                    if (comp_draw_item.body   ) comp_draw_item.body->use_addition_draw    = true;
                    if (comp_draw_item.outline) comp_draw_item.outline->use_addition_draw = true;
                }
            }
            not_lowest1++;
        }
    }
}
}

//////////////////////////////////////////////////////////////////////////
//
// GroupedDrawItems
// 

unsigned DrawWorkerLimit()
{
    static const unsigned limit = [] {
        SYSTEM_INFO info;
        GetNativeSystemInfo(&info);
        return (std::min<unsigned>)(8, info.dwNumberOfProcessors);
    }();
    return limit;
}

void RunDrawTasks(size_t count, const std::function<void(size_t)>& draw)
{
    struct Queue {
        size_t count;
        const std::function<void(size_t)>& draw;
        std::atomic<size_t> next{0};

        static void CALLBACK Run(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK)
        {
            auto& queue = *static_cast<Queue*>(context);
            for (;;) {
                const size_t i = queue.next.fetch_add(1, std::memory_order_relaxed);
                if (i >= queue.count) return;
                queue.draw(i);
            }
        }
    } queue{count, draw};
    const auto workers = (std::min)(count, size_t(DrawWorkerLimit()));
    PTP_WORK task = workers > 1 ? CreateThreadpoolWork(Queue::Run, &queue, nullptr) : nullptr;
    if (task)
        for (size_t i = 1; i < workers; ++i) SubmitThreadpoolWork(task);
    Queue::Run(nullptr, &queue, nullptr);
    if (task) {
        WaitForThreadpoolWorkCallbacks(task, FALSE);
        CloseThreadpoolWork(task);
    }
}

namespace
{
    // Each band has disjoint rows. Preserve draw order within a band. Lookup
    // has already filled the overlay and clip masks, so bands only read them.
    struct DrawBands
    {
        struct Band {
            CRect rect;
            std::vector<DrawItem*> items;
        };

        static bool Render(GroupedDrawItems& group, XyBitmap* target)
        {
            if (group.draw_item_list.GetCount() < 256 || target->h < 32) return false;
            const unsigned count = (std::min<unsigned>)(DrawWorkerLimit(), target->h / 16);
            if (count < 2) return false;

            std::vector<Band> bands(count);
            int top = group.clip_rect.top;
            for (unsigned i = 0; i < count; ++i) {
                auto& band = bands[i];
                band.rect = group.clip_rect;
                band.rect.top = top;
                if (i + 1 < count)
                    band.rect.bottom = (target->y + target->h * (i + 1) / count) & ~1;
                top = band.rect.bottom;
            }
            POSITION pos = group.draw_item_list.GetHeadPosition();
            while (pos) {
                DrawItem* item = group.draw_item_list.GetNext(pos).get();
                const CRect dirty = item->GetDirtyRect();
                for (auto& band : bands) {
                    if (dirty.bottom > band.rect.top && dirty.top < band.rect.bottom)
                        band.items.push_back(item);
                }
            }
            RunDrawTasks(count, [&](size_t i) {
                for (DrawItem* item : bands[i].items)
                    DrawItem::Draw(target, *item, bands[i].rect);
            });
            return true;
        }
    };
}

bool GroupedDrawItems::Lookup( SharedPtrXyBitmap *bitmap, ULONGLONG *bitmap_identity_num )
{
    ASSERT(bitmap && bitmap_identity_num);
    BitmapMruCache *bitmap_cache = CacheManager::GetBitmapMruCache();
    GroupedDrawItemsHashKey *key = DEBUG_NEW GroupedDrawItemsHashKey();
    CreateHashKey(key);
    XyFwGroupedDrawItemsHashKey::IdType key_id = XyFwGroupedDrawItemsHashKey(key).GetId();
    *bitmap_identity_num = key_id;
    POSITION pos = bitmap_cache->Lookup( key_id );
    if (pos)
    {
        *bitmap = bitmap_cache->GetAt(pos);
        bitmap_cache->UpdateCache(pos);
        return false;
    }
    bitmap->reset(XySubRenderFrameCreater::GetDefaultCreater()->CreateBitmap(clip_rect));
    // Fill the lazy coverage and clip masks now; their caches are not
    // thread-safe. A later group with the same key shares this bitmap.
    pos = draw_item_list.GetHeadPosition();
    while (pos)
    {
        DrawItem& item = *draw_item_list.GetNext(pos);
        item.clipper->Paint(NULL);
        item.overlay_paint_machine->Paint();
    }
    bitmap_cache->UpdateCache(key_id, *bitmap);
    return true;
}

void GroupedDrawItems::Render( XyBitmap *tmp )
{
    if (!DrawBands::Render(*this, tmp))
    {
        POSITION pos = draw_item_list.GetHeadPosition();
        while(pos)
        {
            DrawItem& item = *draw_item_list.GetNext(pos);
            DrawItem::Draw(tmp, item, clip_rect);
        }
    }
    XyColorSpace color_space;
    HRESULT hr = XySubRenderFrameCreater::GetDefaultCreater()->GetColorSpace(&color_space);
    ASSERT(SUCCEEDED(hr));
    if (color_space==XY_CS_ARGB_F)
        XyBitmap::FlipAlphaValue(tmp->bits, tmp->w, tmp->h, tmp->pitch);
#ifdef XY_DBG_SHOW_BITMAP_BOX_IN_COLOR
    if (color_space==XY_CS_ARGB_F||color_space==XY_CS_ARGB)//not support plannar format yet
    {
        if (tmp->w>0 && tmp->h>0)
        {
            DWORD color = color_space==XY_CS_ARGB_F ? (0xff000000 | XY_DBG_SHOW_BITMAP_BOX_IN_COLOR)
                : (0x00ffffff & XY_DBG_SHOW_BITMAP_BOX_IN_COLOR);
            BYTE *pixel = (BYTE *)tmp->bits;
            memsetd(pixel, color, tmp->w*4);
            int i=1;
            for (;i<tmp->h-1;i++)
            {
                pixel += tmp->pitch;
                *(DWORD*)pixel = color;
                *((DWORD*)pixel+tmp->w-1) = color;
            }
            if (i<tmp->h)
            {
                pixel += tmp->pitch;
                memsetd(pixel, color, tmp->w*4);
            }
        }

    }
#endif
}

void GroupedDrawItems::DrawDirect(XyBitmap* bitmap)
{
    if (!bitmap) {
        return;
    }
    POSITION pos = draw_item_list.GetHeadPosition();
    while (pos) {
        DrawItem& item = *draw_item_list.GetNext(pos);
        DrawItem::Draw(bitmap, item, clip_rect);
    }
}

void GroupedDrawItems::CreateHashKey(GroupedDrawItemsHashKey *key)
{
    ASSERT(key);
    key->m_clip_rect = clip_rect;
    GroupedDrawItemsHashKey::Keys *inner_key = DEBUG_NEW GroupedDrawItemsHashKey::Keys();
    ASSERT(inner_key);
    key->m_key.reset(inner_key);
    inner_key->SetCount(draw_item_list.GetCount());
    POSITION pos = draw_item_list.GetHeadPosition();
    for (unsigned i=0;i<inner_key->GetCount();i++)
    {
        inner_key->GetAt(i) = draw_item_list.GetNext(pos)->GetHashKey();
    }
    key->UpdateHashValue();
}
