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

// Keep Matroska payloads verbatim. Only the destination parser knows the
// header's field order. CSRI also needs the original 100 ns timestamps.
struct AssPacket
{
    CStringA data;
    REFERENCE_TIME start, stop;

    long long StartMs() const { return start / 10000; }
    long long DurationMs() const { return (stop - start) / 10000; }
};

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
    bool LoadASSFile(CString path);
    bool LoadASSTrack(char* data, int size, std::vector<AssPacket>& packets,
        IPin* pin = nullptr, IFilterGraph* graph = nullptr);
    bool AcceptPacket(AssPacket packet);
    void PruneEvents(long long time_ms);
    long long HeaderPruneDeadline() const { return m_header_prune_deadline; }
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
        return m_packets ? nullptr : m_source.get();
    }
    bool IsStreaming() const { return m_assloaded && m_packets; }
    bool HasEvents() const { return m_assloaded && m_track && m_track->n_events > 0; }
private:
    // The enclosing subtitle owns the style.
    const STSStyle& m_default_style;
    std::unique_ptr<char[]> m_source;
    size_t m_source_size = 0;
    // Non-null only for an embedded track. The subtitle owns the packet list.
    std::vector<AssPacket>* m_packets = nullptr;
    // CodecPrivate is reparsed on style changes. Its events can only shrink
    // until a new track opens, even if time moves back or pruning is disabled.
    long long m_header_prune_deadline = LLONG_MIN;
    std::vector<CStringA> m_extra_style_overrides;

    // Borrowed from the input connection. Track rebuilds need the same fonts.
    IPin* m_pin = nullptr;
    IFilterGraph* m_graph = nullptr;
    bool m_fonts_loaded = false;
    void LoadASSFont();

    LibassCompositor m_compositor;
    CComPtr<XySubRenderFrame> m_last_frame;
    CSize m_last_storage{0, 0};
    int m_max_bitmap_count = INT_MAX;

    bool BuildTrack();
    void ConfigureRendering();
};
