#include "stdafx.h"
#include <memory>
#include "xy_overlay_paint_machine.h"
#include "Rasterizer.h"
#include "cache_manager.h"
#include "subpixel_position_controler.h"

namespace
{
    CPoint SubpixelOffset(CPoint pos)
    {
        return CPoint(pos.x & SubpixelPositionControler::EIGHT_X_EIGHT_MASK,
                      pos.y & SubpixelPositionControler::EIGHT_X_EIGHT_MASK);
    }
}

OverlayPaintMachine::OverlayPaintMachine(const SharedPtrCWord& word, CPoint pos, CPoint relativeOrigin,
    const SubpixelPositionControler& control)
    : m_control(control), m_word(word), m_pos(pos), m_key(std::make_shared<OverlayKey>(*word, SubpixelOffset(pos),
          word->NeedTransform() ? relativeOrigin : CPoint(0, 0)))
{
    m_key->UpdateHashValue();
}

void OverlayPaintMachine::CreatePaintMachines(const SharedPtrCWord& word, CPoint shadowPos, CPoint outlinePos,
    CPoint bodyPos, CPoint origin, const SubpixelPositionControler& control,
    SharedPtrOverlayPaintMachine* shadow,
    SharedPtrOverlayPaintMachine* outline, SharedPtrOverlayPaintMachine& body)
{
    // Preserve the legacy transform origin shared by all three layers.
    const CPoint anchor = shadow ? shadowPos : (outline ? outlinePos : bodyPos);
    const CPoint relative = origin - anchor;
    body = std::make_shared<OverlayPaintMachine>(word, bodyPos, relative, control);
    if (!shadow && !outline) return;

    SharedPtrCWord border = word;
    if (word->m_style.get().borderStyle == 1 && word->CreateOpaqueBox())
        border = word->m_pOpaqueBox;
    if (shadow) *shadow = std::make_shared<OverlayPaintMachine>(border, shadowPos, relative, control);
    if (outline) {
        if (border == word && outlinePos == bodyPos) *outline = body;
        else *outline = std::make_shared<OverlayPaintMachine>(border, outlinePos, relative, control);
    }
}

void OverlayPaintMachine::PrepareFixedPolygon(CSubtitle& sub)
{
    ASSERT(!m_overlay && sub.m_simplePolygon == m_word.get());
    m_overlay = sub.PolygonCoverage(m_pos, m_pos + m_key->m_org, m_control);
}

void OverlayPaintMachine::RasterizePolygon(CWord::PolygonBatch& batch)
{
    ASSERT(!m_overlay);
    m_overlay = m_word->RasterizePolygon(m_pos, m_pos + m_key->m_org, m_word->m_style.get(), batch, m_control);
}

const SharedPtrOverlay& OverlayPaintMachine::Paint()
{
    if (!m_overlay) m_overlay = LookupOrPaint(*m_word, *m_key, m_control);
    return m_overlay;
}

CRectCoor2 OverlayPaintMachine::CalcDirtyRect()
{
    Paint();
    return CRect(CPoint(m_overlay->mOffsetX, m_overlay->mOffsetY),
                 CSize(8 * m_overlay->mOverlayWidth, 8 * m_overlay->mOverlayHeight));
}

SharedPtrOverlay OverlayPaintMachine::PaintBody(const SharedPtrCWord& word, CPoint pos, CPoint origin,
    const SubpixelPositionControler& control)
{
    // Immediate draws have no retained draw-item key.
    OverlayKey key(*word, SubpixelOffset(pos), word->NeedTransform() ? CPoint(origin - pos) : CPoint(0, 0));
    key.UpdateHashValue();
    return LookupOrPaint(*word, key, control);
}

SharedPtrOverlay OverlayPaintMachine::LookupOrPaint(CWord& word, const OverlayKey& key,
    const SubpixelPositionControler& control)
{
    const CPoint sub = control.GetSubpixel(key.m_p);
    auto rasterize = [&](const OverlayKey& rasterKey) {
        auto* cache = CacheManager::GetOverlayMruCache();
        if (POSITION pos = cache->Lookup(rasterKey)) {
            auto overlay = cache->GetAt(pos);
            cache->UpdateCache(pos);
            return overlay;
        }
        SharedPtrOverlay overlay;
        if (!word.DoPaint(sub, key.m_org, &overlay, rasterKey)) return SharedPtrOverlay();
        return overlay;
    };

    // The bitmap key records the exact offset. Only a coarser subpixel grid
    // needs a separate key for the raster and possibly an interpolated copy.
    auto* shifted = sub != key.m_p && control.UseBilinearShift() ? CacheManager::GetSubpixelVarianceCache() : nullptr;
    if (shifted) {
        if (POSITION pos = shifted->Lookup(key)) {
            auto overlay = shifted->GetAt(pos);
            shifted->UpdateCache(pos);
            return overlay;
        }
    }
    SharedPtrOverlay overlay;
    if (sub == key.m_p) {
        overlay = rasterize(key);
    } else {
        OverlayKey base(word, sub, key.m_org);
        base.UpdateHashValue();
        overlay = rasterize(base);
    }
    if (!overlay) return std::make_shared<Overlay>();
    if (shifted) {
        overlay.reset(overlay->GetSubpixelVariance(key.m_p.x - sub.x, key.m_p.y - sub.y));
        if (!overlay) return std::make_shared<Overlay>();
        shifted->UpdateCache(key, overlay);
    }
    return overlay;
}
