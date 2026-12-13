#include "stdafx.h"
#include "libass_context.h"
#include "STS.h"
#include "xy_bitmap.h"
#include <algorithm>
#include <deque>
#include <thread>
#include "LibassLog.h"

static void LibassMessageCallback(int level, const char* format, va_list args, void*)
{
    // libass recommends level 5 for application logs; per-frame debug is omitted.
    if (level > 5) return;

    char message[LibassLog::MessageCapacity];
    const int length = vsnprintf(message, sizeof(message), format, args);
    if (length >= static_cast<int>(sizeof(message))) {
        const char suffix[] = "... [truncated]";
        memcpy(message + sizeof(message) - sizeof(suffix), suffix, sizeof(suffix));
    }
    if (length < 0) strcpy_s(message, "Unable to format libass message");

    // Preserve libass's default stderr output for info and higher severities.
    if (level <= 4) fprintf(stderr, "[ass] %s\n", message);

    SYSTEMTIME time;
    GetLocalTime(&time);
    const char* levels[] = { "FATAL", "ERROR", "WARN", "INFO", "INFO", "INFO" };
    char entry[LibassLog::MessageCapacity + 64];
    sprintf_s(entry, "[%02u:%02u:%02u.%03u] [%s] %s",
        time.wHour, time.wMinute, time.wSecond, time.wMilliseconds,
        level >= 0 ? levels[level] : "UNKNOWN", message);
    GetLibassLog().Append(entry);
}

static std::unique_ptr<char[]> read_file_bytes(FILE *fp, size_t *bufsize)
{
    int res = fseek(fp, 0, SEEK_END);
    if (res == -1) {
        fclose(fp);
        return nullptr;
    }
    long sz = ftell(fp);
    if (sz <= 0 || sz == LONG_MAX) {
        fclose(fp);
        return nullptr;
    }
    rewind(fp);
    std::unique_ptr<char[]> buf = std::make_unique<char[]>(sz + 1);
    size_t bytes_read = 0;
    do {
        res = fread(buf.get() + bytes_read, sizeof(char), sz - bytes_read, fp);
        if (res <= 0) {
            fclose(fp);
            return nullptr;
        }
        bytes_read += res;
    } while (sz - bytes_read > 0);
    buf[sz] = '\0';
    if (bufsize) *bufsize = sz;
    fclose(fp);
    return buf;
}

static const char *detect_bom(const char *buf, const size_t bufsize) {
    if (bufsize >= 4) {
        if (!strncmp(buf, "\xef\xbb\xbf", 3))
            return "UTF-8";
        if (!strncmp(buf, "\x00\x00\xfe\xff", 4))
            return "UTF-32BE";
        if (!strncmp(buf, "\xff\xfe\x00\x00", 4))
            return "UTF-32LE";
        if (!strncmp(buf, "\xfe\xff", 2))
            return "UTF-16BE";
        if (!strncmp(buf, "\xff\xfe", 2))
            return "UTF-16LE";
    }
    return "UTF-8";
}

static ASS_Hinting ToAssHinting(LibassHintingMode mode)
{
    switch (NormalizeLibassHintingMode(static_cast<int>(mode))) {
    case LIBASS_HINTING_LIGHT:
        return ASS_HINTING_LIGHT;
    case LIBASS_HINTING_NORMAL:
        return ASS_HINTING_NORMAL;
    case LIBASS_HINTING_NATIVE:
        return ASS_HINTING_NATIVE;
    case LIBASS_HINTING_NONE:
    default:
        return ASS_HINTING_NONE;
    }
}

static void ConfigureRenderer(ASS_Renderer* renderer, const LibassRenderOptions& opts)
{
    ass_set_font_scale(renderer, opts.font_scale);
    ass_set_line_spacing(renderer, opts.line_spacing);
    ass_set_line_position(renderer, 100.0 - opts.line_position);
    ass_set_shaper(renderer, opts.shaper == LIBASS_SHAPER_SIMPLE ? ASS_SHAPING_SIMPLE : ASS_SHAPING_COMPLEX);
    ass_set_hinting(renderer, ToAssHinting(opts.hinting_mode));
    ass_set_cache_limits(renderer, opts.glyph_cache_limit, opts.bitmap_cache_max_size);
    ass_set_selective_style_override_enabled(renderer,
        LibassOverrideBits(opts.style_override, opts.justify, opts.scale_signs));
}

// Each worker owns its libass caches. Only immutable file tracks can be replicated.
// Streaming tracks keep their original renderer and chunk/flush ordering.
class AssRenderPool
{
    struct Job {
        XySubRenderFrameConfig cfg;
        CSize storage;
        int limit;
        REFERENCE_TIME rt;
        std::promise<CComPtr<IXySubRenderFrame>> result;
        AssFrame frame = result.get_future().share();
        bool requested = false;

        bool Matches(const XySubRenderFrameConfig& c, SIZE size, int count, REFERENCE_TIME time) const
        {
            return rt / 10000 == time / 10000 && storage == size && limit == count &&
                cfg.output_rect == c.output_rect && cfg.clip_rect == c.clip_rect &&
                cfg.xy_color_space == c.xy_color_space && cfg.rgb_to_yuv == c.rgb_to_yuv &&
                cfg.rgb_output_tv_level == c.rgb_output_tv_level &&
                cfg.vsfilter_compact_rgb_correction == c.vsfilter_compact_rgb_correction;
        }
    };

    using Task = std::shared_ptr<Job>;
    ASS_Library* library;
    char* data;
    LibassRenderOptions options;
    size_t length;
    std::vector<std::pair<long long, long long>> ranges;
    std::vector<std::thread> workers;
    std::deque<Task> pending, ahead;
    std::mutex mutex;
    std::condition_variable wake;
    bool stopping = false;
    unsigned ready = 0;
    REFERENCE_TIME anchor = 0;
    int index = 0;

    void Run()
    {
        std::unique_ptr<ASS_Renderer, ASS_RendererDeleter> renderer(ass_renderer_init(library));
        std::unique_ptr<ASS_Track, ASS_TrackDeleter> track(ass_read_memory(
            library, data, length, const_cast<char*>(detect_bom(data, length))));
        if (!track || !renderer) return;
        ass_set_fonts(renderer.get(), NULL, NULL, ASS_FONTPROVIDER_DIRECTWRITE, NULL, 0);
        ConfigureRenderer(renderer.get(), options);

        std::unique_lock<std::mutex> lock(mutex);
        ++ready;
        for (;;) {
            wake.wait(lock, [&] { return stopping || !pending.empty(); });
            if (pending.empty()) return;
            Task job = pending.front();
            pending.pop_front();
            lock.unlock();
            ass_set_storage_size(renderer.get(), job->storage.cx, job->storage.cy);
            ass_set_frame_size(renderer.get(), job->cfg.clip_rect.Width(), job->cfg.clip_rect.Height());
            ASS_Image* images = ass_render_frame(renderer.get(), track.get(), job->rt / 10000, nullptr);
            job->result.set_value(CompositeLibassImages(images, job->cfg, job->limit));
            lock.lock();
        }
    }

    void DropPredictions()
    {
        ahead.clear();
        pending.erase(std::remove_if(pending.begin(), pending.end(),
            [](const Task& task) { return !task->requested; }), pending.end());
    }

public:
    AssRenderPool(const ASS_Track& track, char* bytes, size_t size, const LibassRenderOptions& opts)
        : library(track.library), data(bytes), options(opts), length(size)
    {
        if (!options.glyph_cache_limit) options.glyph_cache_limit = 10000;
        if (!options.bitmap_cache_max_size) options.bitmap_cache_max_size = 48;
        // Overlapping unpositioned lines can keep a collision offset from a previous
        // frame. Keep the entire overlapping interval on the original renderer.
        struct Edge { long long time; int delta, automatic; };
        std::vector<Edge> edges;
        edges.reserve(2 * track.n_events);
        for (int i = 0; i < track.n_events; ++i) {
            const ASS_Event& e = track.events[i];
            if (e.Duration <= 0 || !e.Text) continue;
            const int automatic = !strstr(e.Text, "\\pos(") && !strstr(e.Text, "\\move(");
            edges.push_back({ e.Start, 1, automatic });
            edges.push_back({ e.Start + e.Duration, -1, -automatic });
        }
        std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) {
            return a.time != b.time ? a.time < b.time : a.delta < b.delta;
        });
        int active = 0, automatic = 0;
        bool collision = false;
        for (size_t i = 0; i + 1 < edges.size(); ++i) {
            const Edge& edge = edges[i];
            active += edge.delta;
            automatic += edge.automatic;
            if (!automatic) collision = false;
            if (automatic > 1) collision = true;
            if (active < 512 || collision || edge.time == edges[i + 1].time) continue;
            if (!ranges.empty() && ranges.back().second == edge.time)
                ranges.back().second = edges[i + 1].time;
            else
                ranges.emplace_back(edge.time, edges[i + 1].time);
        }
    }

    bool Empty() const { return ranges.empty(); }

    ~AssRenderPool()
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
            DropPredictions();
        }
        wake.notify_all();
        for (auto& worker : workers) worker.join();
    }

    AssFrame Queue(const XySubRenderFrameConfig& cfg, SIZE storage, int limit,
                   REFERENCE_TIME rt, double fps, bool predict)
    {
        const long long ms = rt / 10000;
        auto range = std::lower_bound(ranges.begin(), ranges.end(), ms,
            [](const std::pair<long long, long long>& r, long long t) { return r.second <= t; });
        std::lock_guard<std::mutex> lock(mutex);
        if (range == ranges.end() || range->first > ms + 1000) {
            DropPredictions();
            index = 0;
            return {};
        }
        if (workers.empty()) {
            MEMORYSTATUSEX memory = { sizeof(memory) };
            GlobalMemoryStatusEx(&memory);
            // Budget for parsing, a track replica, renderer caches and in-flight images.
            const auto available = (std::min)(memory.ullAvailPhys, memory.ullAvailVirtual);
            const auto per_worker = 4ULL * length + (128ULL << 20);
            unsigned count = (std::min)(sizeof(void*) == 8 ? 6u : 2u, std::thread::hardware_concurrency() / 2);
            count = static_cast<unsigned>((std::min<ULONGLONG>)(count, available / 2 / per_worker));
            if (count < 2) return {};
            for (unsigned i = 0; i < count; ++i) {
                workers.emplace_back([this] {
                    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
                    Run();
                    if (SUCCEEDED(hr)) CoUninitialize();
                });
            }
        }
        const double step = fps > 0 ? 10000000.0 / fps : 0;
        if (!predict || !index || llabs(rt - anchor - llround(index * step)) > 10000) {
            DropPredictions();
            anchor = rt;
            index = 0;
        }
        if (!ready || range->first > ms) {
            ++index;
            return {};
        }
        // A quantized timestamp can miss by 1 ms. Discard that prediction
        // without losing the following frames if the layout is unchanged.
        if (!ahead.empty() && !ahead.front()->Matches(cfg, storage, limit, rt)) {
            if (ahead.front()->Matches(cfg, storage, limit, ahead.front()->rt) && llabs(ahead.front()->rt - rt) <= 10000) {
                auto wrong = std::find(pending.begin(), pending.end(), ahead.front());
                if (wrong != pending.end()) pending.erase(wrong);
                ahead.pop_front();
            } else {
                DropPredictions();
            }
        }
        auto find = [&](REFERENCE_TIME time) {
            for (const auto& task : ahead)
                if (task->Matches(cfg, storage, limit, time)) return task;
            Task task = std::make_shared<Job>();
            task->cfg = cfg;
            task->storage = storage;
            task->limit = limit;
            task->rt = time;
            pending.push_back(task);
            if (time != rt) ahead.push_back(task);
            return task;
        };
        Task current = find(rt);
        current->requested = true;
        auto pos = std::find(pending.begin(), pending.end(), current);
        if (pos != pending.end() && predict) std::rotate(pending.begin(), pos, pos + 1);
        if (!ahead.empty() && ahead.front() == current) ahead.pop_front();

        if (predict && step >= 10000) {
            const auto area = static_cast<long long>(cfg.clip_rect.Width()) * cfg.clip_rect.Height();
            const int depth = (std::min)(static_cast<int>(2 * workers.size()),
                static_cast<int>((sizeof(void*) == 8 ? 64LL : 16LL) * 1024 * 1024 / (std::max)(1LL, area)));
            for (int i = 1; i <= depth; ++i) {
                REFERENCE_TIME next = anchor + llround((index + i) * step);
                if (anchor % 10000 == 0) next = ((next + 5000) / 10000) * 10000;
                if (next / 10000 >= range->second) break;
                find(next);
            }
        }
        ++index;
        wake.notify_all();
        return current->frame;
    }
};

ASS_Context::ASS_Context(STSStyle& default_style) : m_default_style(default_style) {}
ASS_Context::~ASS_Context() = default;

AssFrame ASS_Context::QueueFrame(const XySubRenderFrameConfig& cfg, SIZE storage, int limit,
                                REFERENCE_TIME rt, double fps, bool predict)
{
    return m_pool ? m_pool->Queue(cfg, storage, limit, rt, fps, predict) : AssFrame();
}

std::vector<CStringA> ParseLibassStyleOverrideString(const CStringW &str)
{
    std::vector<CStringA> result;
    int pos = 0;
    while (pos >= 0) {
        CStringW token = str.Tokenize(L",", pos);
        token.Trim();
        if (!token.IsEmpty()) {
            result.push_back(UTF16To8(token.GetString()));
        }
    }
    return result;
}

void ASS_Context::ApplyDefaultStyle()
{
    if (!m_renderer || m_options.style_override != LIBASS_STYLE_OVERRIDE_FORCE) return;

    const STSStyle& sts = m_default_style;
    // ASS_Style stores RRGGBBAA, unlike the AABBGGRR script representation.
    auto color = [&](int i) {
        return _byteswap_ulong((DWORD(sts.alpha[i]) << 24) | (sts.colors[i] & 0xffffff));
    };
    CStringA font = UTF16To8(sts.fontName.GetString());
    ASS_Style style{};
    style.FontName = const_cast<char*>(font.GetString()); // libass takes its own copy
    style.FontSize = sts.fontSize;
    style.PrimaryColour = color(0);
    style.SecondaryColour = color(1);
    style.OutlineColour = color(2);
    style.BackColour = color(3);
    style.ScaleX = sts.fontScaleX / 100.0;
    style.ScaleY = sts.fontScaleY / 100.0;
    style.Spacing = sts.fontSpacing;
    style.BorderStyle = sts.borderStyle ? 3 : 1;
    style.Outline = sts.outlineWidthX;
    style.Shadow = sts.shadowDepthX;
#if LIBASS_VERSION >= 0x01703020
    style.Blur = sts.fGaussianBlur;
#endif
    ass_set_selective_style_override(m_renderer.get(), &style);
}

void ASS_Context::ApplyRenderOptions(const LibassRenderOptions& opts)
{
    const auto next = NormalizeLibassRenderOptions(opts);
    const bool rebuild = next.style_overrides != m_options.style_overrides ||
        next.styles_file != m_options.styles_file ||
        next.fonts_dir != m_options.fonts_dir ||
        next.use_embedded_fonts != m_options.use_embedded_fonts ||
        ((next.style_override == LIBASS_STYLE_OVERRIDE_NO) !=
         (m_options.style_override == LIBASS_STYLE_OVERRIDE_NO));
    const auto previous = m_options;
    m_options = next;
    if (!m_assloaded) return;

    if (rebuild) {
        if (!BuildTrack()) {
            m_options = previous;
            XY_LOG_ERROR("Cannot rebuild libass track after changing options");
        }
    } else {
        ConfigureRendering();
    }
}

void ASS_Context::SetExtraStyleOverrides(std::vector<CStringA> extra)
{
    if (extra == m_extra_style_overrides) return;
    m_extra_style_overrides.swap(extra);
    if (m_assloaded && !BuildTrack()) {
        m_extra_style_overrides.swap(extra);
        XY_LOG_ERROR("Cannot rebuild libass track after changing subtitle styles");
    }
}

void ASS_Context::ConfigureRendering()
{
    m_pool.reset();
    ConfigureRenderer(m_renderer.get(), m_options);
    ApplyDefaultStyle();

    // Only a demuxer can supply old events again after a backward seek.
    if (m_streaming) {
        ass_configure_prune(m_track.get(), static_cast<long long>(m_options.prune_delay * 1000.0));
        return;
    }

    // Worker replicas parse the original file. Keep mutable style overrides
    // on the primary renderer, including the filter's default style.
    if (m_track->n_events >= 512 && m_extra_style_overrides.empty() &&
        m_options.style_overrides.IsEmpty() && m_options.styles_file.IsEmpty() &&
        m_options.style_override != LIBASS_STYLE_OVERRIDE_FORCE) {
        auto pool = std::make_unique<AssRenderPool>(*m_track, m_source.get(), m_source_size, m_options);
        if (!pool->Empty()) m_pool = std::move(pool);
    }
}

bool ASS_Context::BuildTrack()
{
    // libass overrides mutate the parsed track, including header fields.
    // Reparse the original file or codec header before applying a new set.
    decltype(m_ass) library(ass_library_init());
    if (!library) return false;
    ass_set_message_cb(library.get(), LibassMessageCallback, nullptr);
    decltype(m_renderer) renderer(ass_renderer_init(library.get()));
    if (!renderer) return false;
    if (!m_options.fonts_dir.IsEmpty())
        ass_set_fonts_dir(library.get(), UTF16To8(m_options.fonts_dir.GetString()).GetString());
    ass_set_extract_fonts(library.get(), m_options.use_embedded_fonts);

    decltype(m_track) track;
    if (m_streaming) {
        track.reset(ass_new_track(library.get()));
        if (!track) return false;
        ass_process_codec_private(track.get(), m_source.get(), static_cast<int>(m_source_size));
    } else {
        const char* encoding = detect_bom(m_source.get(), m_source_size);
        track.reset(ass_read_memory(library.get(), m_source.get(), m_source_size, const_cast<char*>(encoding)));
        if (!track) return false;
    }
    ass_set_extract_fonts(library.get(), 0);

    std::vector<CStringA> overrides = m_extra_style_overrides;
    if (m_options.style_override != LIBASS_STYLE_OVERRIDE_NO) {
        if (!m_options.styles_file.IsEmpty() &&
            ass_read_styles(track.get(), UTF16To8(m_options.styles_file.GetString()).GetString(), nullptr)) {
            XY_LOG_WARN("Cannot load libass styles file");
        }
        auto user = ParseLibassStyleOverrideString(m_options.style_overrides);
        overrides.insert(overrides.end(), user.begin(), user.end());
    }
    if (!overrides.empty()) {
        std::vector<const char*> list;
        for (const auto& value : overrides) list.push_back(value.GetString());
        list.push_back(nullptr);
        ass_set_style_overrides(library.get(), list.data());
        ass_process_force_style(track.get());
    }

    if (m_streaming && m_track) {
        // Packet field order is defined by the codec header. Do not serialize
        // ASS_Event back into a guessed format, or resurrect pruned events.
        for (int i = 0; i < m_track->n_events; ++i) {
            const ASS_Event& e = m_track->events[i];
            const auto packet = m_packets.find(e.ReadOrder);
            if (packet == m_packets.end()) continue; // already in the codec header
            ass_process_chunk(track.get(), packet->second.GetString(), packet->second.GetLength(),
                              e.Start, e.Duration);
        }
        if (track->n_events != m_track->n_events) return false;
    }

    ass_set_fonts(renderer.get(), nullptr, nullptr, ASS_FONTPROVIDER_DIRECTWRITE, nullptr, 0);
    m_pool.reset();
    m_track = std::move(track);
    m_renderer = std::move(renderer);
    m_ass = std::move(library);
    ConfigureRendering();
    m_assfontloaded = !m_streaming;
    m_assloaded = true;
    return true;
}

bool ASS_Context::LoadASSFile(CString path)
{
    UnloadASS();
    if (path.IsEmpty()) return false;
    FILE* fp = _wfopen(path.GetString(), L"rb");
    if (!fp) return false;
    m_source = read_file_bytes(fp, &m_source_size);
    m_streaming = false;
    return m_source && BuildTrack();
}

bool ASS_Context::LoadASSTrack(char* data, int size)
{
    UnloadASS();
    if (size < 0 || (size && !data)) return false;
    m_source = std::make_unique<char[]>(size_t(size) + 1);
    if (size) memcpy(m_source.get(), data, size);
    m_source_size = size;
    m_streaming = true;
    return BuildTrack();
}

void ASS_Context::ProcessChunk(const char* data, int size, long long start, long long duration)
{
    const int index = m_track->n_events;
    ass_process_chunk(m_track.get(), data, size, start, duration);
    if (m_track->n_events > index)
        m_packets.emplace(m_track->events[index].ReadOrder, CStringA(data, size));
}

void ASS_Context::FlushEvents()
{
    ass_flush_events(m_track.get());
    m_packets.clear();
}

ASS_Image* ASS_Context::RenderFrame(long long time, int* changed)
{
    const int count = m_track->n_events;
    ASS_Image* image = ass_render_frame(m_renderer.get(), m_track.get(), time, changed);
    if (m_streaming && m_track->n_events < count) {
        // libass prunes at the end of rendering. Keep exactly its survivors.
        decltype(m_packets) retained;
        for (int i = 0; i < m_track->n_events; ++i) {
            auto packet = m_packets.find(m_track->events[i].ReadOrder);
            if (packet != m_packets.end()) retained.emplace(packet->first, std::move(packet->second));
        }
        m_packets.swap(retained);
    }
    return image;
}

void ASS_Context::UnloadASS()
{
    m_pool.reset();
    m_assloaded = false;
    m_assfontloaded = false;
    m_source.reset();
    m_packets.clear();
    m_extra_style_overrides.clear();
    m_track.reset();
    m_renderer.reset();
    m_ass.reset();
}

#include <DSMPropertyBag.h>
#include <comdef.h>

void ASS_Context::LoadASSFont(IPin *pPin, IFilterGraph *pGraph)
{
    if (!m_options.use_embedded_fonts) {
        m_assfontloaded = true;
        return;
    }

    // Try to load fonts in the container
    CComPtr<IAMGraphStreams> graphStreams;
    CComPtr<IDSMResourceBag> bag;
    if (SUCCEEDED(pGraph->QueryInterface(IID_PPV_ARGS(&graphStreams))) &&
        SUCCEEDED(graphStreams->FindUpstreamInterface(pPin, IID_PPV_ARGS(&bag), AM_INTF_SEARCH_FILTER)))
    {
        for (DWORD i = 0; i < bag->ResGetCount(); ++i)
        {
            _bstr_t name, desc, mime;
            BYTE *pData = nullptr;
            DWORD len = 0;
            if (SUCCEEDED(bag->ResGet(i, &name.GetBSTR(), &desc.GetBSTR(), &mime.GetBSTR(), &pData, &len, nullptr)))
            {
                if (wcscmp(mime.GetBSTR(), L"application/x-truetype-font") == 0 ||
                    wcscmp(mime.GetBSTR(), L"application/vnd.ms-opentype") == 0 ||
                    wcsncmp(mime.GetBSTR(), L"application/font-", 17) == 0 ||
                    wcsncmp(mime.GetBSTR(), L"font/", 5) == 0) // TODO: more mimes?
                {
                    auto utf8_name = UTF16To8(name.GetBSTR());
                    ass_add_font(m_ass.get(), utf8_name.GetString(), (char *)pData, len);
                    // TODO: clear these fonts somewhere?
                }
                CoTaskMemFree(pData);
            }
        }
    }
    ass_set_fonts(m_renderer.get(), NULL, NULL, ASS_FONTPROVIDER_DIRECTWRITE, NULL, NULL);
}
