#pragma once

#include <algorithm>
#include <vector>

#include <windows.h>

#include "xy_bitmap.h"

namespace TestCommon
{
    struct Canvas
    {
        int width;
        int height;
        bool planar;
        std::vector<BYTE> bytes;
    };

    // Blank canvas for raw renderer tests. The tool keeps a separate helper
    // because it paints a configurable background.
    inline Canvas EmptyCanvas(int width, int height, XyColorSpace color_space)
    {
        const bool planar = color_space == XY_CS_AYUV_PLANAR;
        Canvas canvas = {
            width,
            height,
            planar,
            std::vector<BYTE>(static_cast<size_t>(width) * height * 4, 0)
        };
        const size_t plane_size = static_cast<size_t>(width) * height;
        if (planar) {
            std::fill(canvas.bytes.begin(), canvas.bytes.begin() + plane_size, 0xFF);
        } else if (color_space != XY_CS_ARGB_F) {
            for (size_t i = 3; i < canvas.bytes.size(); i += 4)
                canvas.bytes[i] = 0xFF;
        }
        return canvas;
    }
}
