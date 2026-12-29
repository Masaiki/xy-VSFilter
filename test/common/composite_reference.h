#pragma once

#include <windows.h>

#include <ass/ass.h>

#include "canvas.h"
#include "xy_bitmap.h"

namespace TestCommon
{
    // Independent scalar reference for raw libass image lists; intentionally
    // does not share code with the production compositor.
    inline Canvas CompositeReference(ASS_Image *images, int width, int height,
                                     XyColorSpace color_space,
                                     XyRenderSettings rgb = {})
    {
        Canvas canvas = EmptyCanvas(width, height, color_space);
        const bool planar = canvas.planar;
        const size_t plane_size = static_cast<size_t>(width) * height;
        const RECT rect = {0, 0, width, height};
        const XySubRenderFrameConfig config(color_space, rect, rect, rgb);

        for (ASS_Image *image = images; image; image = image->next) {
            const DWORD argb =
                (image->color << 24) ^ (image->color >> 8) ^ 0xFF000000;
            const DWORD color = config.TransColor(argb);
            const BYTE color_a = static_cast<BYTE>(color >> 24);

            for (int y = 0; y < image->h; ++y) {
                for (int x = 0; x < image->w; ++x) {
                    const int output_x = image->dst_x + x;
                    const int output_y = image->dst_y + y;
                    if (output_x < 0 || output_x >= width ||
                        output_y < 0 || output_y >= height)
                        continue;

                    const BYTE coverage =
                        image->bitmap[y * image->stride + x];
                    const size_t output =
                        static_cast<size_t>(output_y) * width + output_x;

                    // Independent integer reference, irrespective of SIMD block boundaries.
                    const unsigned alpha = (coverage * color_a + 127) / 255;
                    auto over = [alpha](BYTE& dst, unsigned src) {
                        dst = static_cast<BYTE>((src * alpha + dst * (255 - alpha) + 127) / 255);
                    };
                    if (planar) {
                        over(canvas.bytes[output], 0);
                        over(canvas.bytes[plane_size + output], (color >> 16) & 255);
                        over(canvas.bytes[2 * plane_size + output], (color >> 8) & 255);
                        over(canvas.bytes[3 * plane_size + output], color & 255);
                    } else {
                        BYTE *dst = canvas.bytes.data() + output * 4;
                        for (int c = 0; c < 3; ++c)
                            over(dst[c], (color >> (8 * c)) & 255);
                        over(dst[3], color_space == XY_CS_ARGB_F ? 255 : 0);
                    }
                }
            }
        }
        return canvas;
    }
}
