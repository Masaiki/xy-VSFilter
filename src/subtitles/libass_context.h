#pragma once
#include <ass/ass.h>
#include "LibassRenderOptions.h"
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
    bool m_assfontloaded = false;
    LibassRenderOptions m_options;
    std::unique_ptr<ASS_Library, ASS_LibraryDeleter> m_ass;
    std::unique_ptr<ASS_Renderer, ASS_RendererDeleter> m_renderer;
    std::unique_ptr<ASS_Track, ASS_TrackDeleter> m_track;
    void ApplyRenderOptions(const LibassRenderOptions& opts);
    void ApplyDefaultStyle();
    void SetExtraStyleOverrides(std::vector<CStringA> extra);
    bool LoadASSFile(CString path);
    bool LoadASSTrack(char *data, int size, std::vector<AssPacket>& packets);
    void ProcessChunk(const AssPacket& packet);
    void FlushEvents();
    ASS_Image* RenderFrame(long long time, int* changed);
    void LoadASSFont(IPin *pPin, IFilterGraph *pGraph);
    void UnloadASS();
    // Valid until the track is replaced or unloaded. Style changes reuse these bytes.
    const char* FileSource(size_t& size) const
    {
        size = m_source_size;
        return m_packets ? nullptr : m_source.get();
    }
    bool HasEvents() const { return m_assloaded && m_track && m_track->n_events > 0; }
private:
    // The enclosing subtitle owns the style.
    const STSStyle& m_default_style;
    std::unique_ptr<char[]> m_source;
    size_t m_source_size = 0;
    // Non-null only for an embedded track. The subtitle owns the packet list.
    std::vector<AssPacket>* m_packets = nullptr;
    std::vector<CStringA> m_extra_style_overrides;

    bool BuildTrack();
    void ConfigureRendering();
};
