#pragma once

#include "xy_bitmap.h"
#include <ass/ass.h>
#include <vector>

// The input list belongs to libass and is valid only until its next render.
// Returned frames own their pixels independently of the reusable canvases.
class LibassCompositor
{
public:
    CComPtr<IXySubRenderFrame> Composite(const ASS_Image* images,
        const XySubRenderFrameConfig& config, int max_bitmap_count);

private:
    std::vector<XySubRenderFrame::SharedBitmap> m_current, m_previous;

    XyBitmap& Allocate(XySubRenderFrame& frame, size_t index, const RECT& rect,
                       const XySubRenderFrameConfig& config);
};
