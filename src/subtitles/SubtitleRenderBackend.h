#pragma once

enum SubtitleRenderBackend : int
{
    SUBTITLE_RENDER_BACKEND_LIBASS = 0,
    SUBTITLE_RENDER_BACKEND_VSFILTER = 1
};

inline SubtitleRenderBackend NormalizeBackend(int value)
{
    // Older clients may still request the removed external CSRI backend (2).
    return value == SUBTITLE_RENDER_BACKEND_VSFILTER
        ? SUBTITLE_RENDER_BACKEND_VSFILTER : SUBTITLE_RENDER_BACKEND_LIBASS;
}
