#include "stdafx.h"
#include "xy_clipper_paint_machine.h"
#include "RTS.h"
#include "Rasterizer.h"
#include "cache_manager.h"
#include "subpixel_position_controler.h"
#include "xy_malloc.h"

//////////////////////////////////////////////////////////////////////////
//
// CClipperPaintMachine
//

void CClipperPaintMachine::Paint(SharedPtrGrayImage2 *output)
{
    if (!m_painted)
    {
        if (m_hash_key.m_clipper!=NULL)
        {
            auto* cache = CacheManager::GetClipperAlphaMaskMruCache();
            POSITION pos = cache->Lookup(m_hash_key);
            if (pos) {
                m_alpha_mask = cache->GetAt(pos);
                cache->UpdateCache(pos);
            } else {
                if (m_hash_key.m_offset == CPoint(0, 0)) {
                    m_alpha_mask.reset(m_hash_key.m_clipper->Paint());
                } else {
                    CClipperPaintMachine base(m_hash_key.m_clipper);
                    base.Paint(&m_alpha_mask);
                    if (m_alpha_mask) ShiftMask();
                }
                if (m_alpha_mask) cache->UpdateCache(m_hash_key, m_alpha_mask);
            }
        }
        m_painted = true;
    }
    if (output)
    {
        *output = m_alpha_mask;
    }
}

void CClipperPaintMachine::ShiftMask()
{
    const auto& clipper = *m_hash_key.m_clipper;
    const CPoint offset = m_hash_key.m_offset;
    const GrayImage2& source = *m_alpha_mask;
    SharedPtrGrayImage2 shifted(DEBUG_NEW GrayImage2(source));
    if (!clipper.m_inverse)
    {
        const CRect canvas(CPoint(), clipper.m_size);
        const CRect visible = CRect(source.left_top, source.size) & canvas;
        shifted->size = visible.Size();
        shifted->left_top = visible.TopLeft() + offset;
        if (!visible.IsRectEmpty()) {
            const int skip = (visible.top - source.left_top.y) * source.pitch
                           + (visible.left - source.left_top.x);
            shifted->data = SharedPtrByte(source.data, source.data.get() + skip);
        }
    }
    else
    {
        const size_t byte_count = static_cast<size_t>(shifted->pitch) * shifted->size.cy;
        BYTE* shifted_data = reinterpret_cast<BYTE*>(xy_malloc(byte_count));
        if (!shifted_data)
        {
            m_alpha_mask.reset();
            return;
        }
        shifted->data.reset(shifted_data, xy_free);
        memset(shifted_data, 0x40, byte_count);

        const CRect canvas(CPoint(), source.size);
        const CRect overlap = canvas & (canvas + offset);
        for (int y = overlap.top; y < overlap.bottom; ++y) {
            const int source_y = y - offset.y;
            BYTE* dst = shifted_data + y * shifted->pitch + overlap.left;
            const BYTE* src = source.data.get() + source_y * source.pitch + (overlap.left - offset.x);
            memcpy(dst, src, overlap.Width());
        }
    }
    m_alpha_mask = shifted;
}

CRect CClipperPaintMachine::CalcDirtyRect()
{
    // Unbounded: legacy lines moved into a target's left or top bar have negative
    // coordinates. Masked clips are bounded by their alpha mask when drawn.
    return CRect(INT_MIN, INT_MIN, INT_MAX, INT_MAX);//fix me: not a decent state machine yet
}

const ClipperAlphaMaskCacheKey& CClipperPaintMachine::GetHashKey()
{
    return m_hash_key;
}
