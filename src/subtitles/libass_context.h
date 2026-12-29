#pragma once
#include <ass/ass.h>
#include "LibassRenderOptions.h"
#include "libass_compositor.h"
#include <climits>
#include <memory>
#include <vector>

struct STSStyle;

struct ASS_LibraryDeleter
{
    void operator()(ASS_Library *p) { if (p) ass_library_done(p); }
};

struct ASS_RendererDeleter
{
    void operator()(ASS_Renderer *p) { if (p) ass_renderer_done(p); }
};

struct ASS_TrackDeleter
{
    void operator()(ASS_Track *p) { if (p) ass_free_track(p); }
};

struct AssPacket;
struct EmbeddedAssTrack;

struct ASS_Context
{
    explicit ASS_Context(STSStyle& default_style);
    bool m_assloaded = false;
    LibassRenderOptions m_options;
    std::unique_ptr<ASS_Library, ASS_LibraryDeleter> m_ass;
    std::unique_ptr<ASS_Renderer, ASS_RendererDeleter> m_renderer;
    std::unique_ptr<ASS_Track, ASS_TrackDeleter> m_track;
    void ApplyRenderOptions(const LibassRenderOptions& opts);
    void ApplyDefaultStyle();
    void SetExtraStyleOverrides(std::vector<CStringA> extra);
    bool LoadASSFile(CString path, bool buildTrack = true);
    bool LoadASSMemory(const char* data, size_t size, bool buildTrack);
    bool HasFileSource() const { return m_source != nullptr; }
    bool EnsureFileTrack();
    bool LoadASSTrack(const EmbeddedAssTrack& source);
    void ReleaseRenderer();
    void ProcessPacket(const AssPacket& packet);
    void PruneEvents(long long deadline);
    void FlushEvents();
    ASS_Image* RenderImages(long long time_ms);
    void SetMaxBitmapCount(int limit);
    void ResetFrameCache();
    HRESULT RenderSubtitleFrame(IXySubRenderFrame** output, long long time_ms,
        const SIZE& storage, const XySubRenderFrameConfig& config);
    void UnloadASS();
    // Valid until the track is replaced or unloaded. Style changes reuse these bytes.
    const char* FileSource(size_t& size) const
    {
        size = m_source_size;
        return m_source.get();
    }
    bool HasEvents() const { return m_assloaded && m_track && m_track->n_events > 0; }
private:
    // The enclosing subtitle owns the style.
    const STSStyle& m_default_style;
    std::unique_ptr<char[]> m_source;
    size_t m_source_size = 0;
    // Read-only during rebuilds. The enclosing subtitle owns the stream.
    const EmbeddedAssTrack* m_embedded = nullptr;
    std::vector<CStringA> m_extra_style_overrides;

    bool m_fonts_loaded = false;
    void LoadASSFont();

    LibassCompositor m_compositor;
    CComPtr<XySubRenderFrame> m_last_frame;
    CSize m_last_storage{0, 0};
    int m_max_bitmap_count = INT_MAX;

    bool BuildTrack();
    void ConfigureRendering();
};
