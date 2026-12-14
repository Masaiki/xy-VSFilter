#pragma once
#include <ass/ass.h>
#include "LibassRenderOptions.h"
#include <memory>
#include <boost/shared_ptr.hpp>
#include <future>
#include <unordered_map>
#include "XySubRenderIntf.h"

class AssRenderPool;
struct STSStyle;
using AssFrame = std::shared_future<CComPtr<IXySubRenderFrame>>;

class XyBitmap;
struct AssBitmapCache
{
    std::vector<boost::shared_ptr<XyBitmap>> current, previous;
};

class XySubRenderFrame;
struct XySubRenderFrameConfig;

XySubRenderFrame* CompositeLibassImages(ASS_Image* img,
                                        const XySubRenderFrameConfig& cfg,
                                        int max_bitmap_count, AssBitmapCache& cache);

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

struct ASS_Context
{
    explicit ASS_Context(STSStyle& default_style);
    ~ASS_Context();
    bool m_assloaded = false;
    bool m_assfontloaded = false;
    LibassRenderOptions m_options;
    AssBitmapCache m_bitmaps;
    std::unique_ptr<ASS_Library, ASS_LibraryDeleter> m_ass;
    std::unique_ptr<ASS_Renderer, ASS_RendererDeleter> m_renderer;
    std::unique_ptr<ASS_Track, ASS_TrackDeleter> m_track;
    void ApplyRenderOptions(const LibassRenderOptions& opts);
    void ApplyDefaultStyle();
    void SetExtraStyleOverrides(std::vector<CStringA> extra);
    bool LoadASSFile(CString path);
    bool LoadASSTrack(char *data, int size);
    void ProcessChunk(const char* data, int size, long long start, long long duration);
    void FlushEvents();
    ASS_Image* RenderFrame(long long time, int* changed);
    void LoadASSFont(IPin *pPin, IFilterGraph *pGraph);
    void UnloadASS();
    bool HasEvents() const { return m_assloaded && m_track && m_track->n_events > 0; }
    bool CanPreRender() const { return !!m_pool; }
    AssFrame QueueFrame(const XySubRenderFrameConfig& cfg, SIZE storage, int limit,
                        REFERENCE_TIME rt, double fps, bool predict);
    void RecordFrameTime(REFERENCE_TIME rt, double fps, double render_ms);
private:
    // The enclosing subtitle owns the style. Pool workers borrow the source
    // bytes only while the library and its configuration are immutable.
    const STSStyle& m_default_style;
    std::unique_ptr<char[]> m_source;
    size_t m_source_size = 0;
    bool m_streaming = false;
    // Only accepted, still-buffered packets, keyed by Matroska ReadOrder.
    std::unordered_map<int, CStringA> m_packets;
    std::vector<CStringA> m_extra_style_overrides;
    std::unique_ptr<AssRenderPool> m_pool;

    bool BuildTrack();
    void ConfigureRendering();
    void ResetPool();
    void RetainPackets(long long time);
};
