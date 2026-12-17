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
        if (m_clipper!=NULL)
        {
            auto* cache = CacheManager::GetClipperAlphaMaskMruCache();
            POSITION pos = cache->Lookup(m_hash_key);
            if (pos) {
                m_alpha_mask = cache->GetAt(pos);
                cache->UpdateCache(pos);
            } else {
                if (m_offset == CPoint(0, 0)) {
                    m_alpha_mask.reset(m_clipper->Paint());
                } else {
                    CClipperPaintMachine base(m_clipper);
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
    SharedPtrGrayImage2 shifted(DEBUG_NEW GrayImage2(*m_alpha_mask));
    if (!m_clipper->m_inverse)
    {
        shifted->left_top.Offset(m_offset);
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

        const GrayImage2& source = *m_alpha_mask;
        for (int y = 0; y < shifted->size.cy; ++y)
        {
            const int source_y = y - m_offset.y;
            if (source_y < 0 || source_y >= source.size.cy)
                continue;
            BYTE* destination_row = shifted_data + y * shifted->pitch;
            const BYTE* source_row = source.data.get() + source_y * source.pitch;
            for (int x = 0; x < shifted->size.cx; ++x)
            {
                const int source_x = x - m_offset.x;
                if (source_x >= 0 && source_x < source.size.cx)
                    destination_row[x] = source_row[source_x];
            }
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
