#pragma once

#include "../../../subtitles/RTS.h"

namespace Plugin
{
    // The legacy GDI context and rendering caches are shared by all plugin
    // instances in this DLL, including separate AviSynth+ Prefetch workers.
    inline CCritSec& RenderLock()
    {
        static CCritSec lock;
        return lock;
    }

    struct TextSubRenderer
    {
        const char* name;
        const char* maskName;
        SubtitleRenderBackend backend;
        VsFilterCompatibilityMode compatibility;

        // Open may defer parsing legacy events for libass tracks.
        void Configure(CRenderedTextSubtitle& text) const
        {
            text.SetRenderBackend(backend);
            text.SetVsFilterCompatibilityMode(compatibility);
        }
    };

    constexpr TextSubRenderer TextSub = {"TextSub", "MaskSub", SUBTITLE_RENDER_BACKEND_VSFILTER, VSFILTER_COMPATIBILITY_XY};
    constexpr TextSubRenderer TextSubLibass = {"TextSubLibass", "MaskSubLibass", SUBTITLE_RENDER_BACKEND_LIBASS, VSFILTER_COMPATIBILITY_XY};
    constexpr TextSubRenderer TextSubMod = {"TextSubMod", "MaskSubMod", SUBTITLE_RENDER_BACKEND_VSFILTER, VSFILTER_COMPATIBILITY_MOD};
}
