#include "stdafx.h"
#include "libass_context.h"
#include "STS.h"
#include "xy_bitmap.h"
#include <algorithm>
#include <chrono>
#include <cmath>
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

static void ApplyDefaultStyleToRenderer(ASS_Renderer* renderer, const STSStyle& sts, const LibassRenderOptions& opts)
{
    if (!renderer || opts.style_override != LIBASS_STYLE_OVERRIDE_FORCE) return;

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
    ass_set_selective_style_override(renderer, &style);
}

// Number of arguments libass splits from `name(...)` (it stops at ')' or a backslash
// argument, and tolerates a missing ')'), or -1 if the tag is not `name(`.
static int ComplexTagArgCount(const char* p, const char* close, const char* name)
{
    const size_t len = strlen(name);
    if (static_cast<size_t>(close - p) <= len || strncmp(p, name, len) != 0)
        return -1;
    const char* q = p + len;
    while (q < close && (*q == ' ' || *q == '\t')) ++q;
    if (q >= close || *q != '(')
        return -1;
    int count = 1;
    for (++q; q < close && *q != ')' && *q != '\\'; ++q)
        if (*q == ',') ++count;
    return count;
}

static bool AssEventParticipatesInCollisions(const ASS_Event& e)
{
    if (e.Duration <= 0 || !e.Text || !*e.Text)
        return false;

    bool has_visible_content = false;
    bool positioned = false;
    const char* p = e.Text;
    while (*p) {
        if (*p == '{') {
            const char* close = strchr(p + 1, '}');
            if (!close) {
                has_visible_content = true;
                break;
            }
            if (!positioned) {
                for (const char* q = p + 1; q < close; ++q) {
                    if (*q != '\\') continue;
                    const char* tag_name = q + 1;
                    if (tag_name >= close) break;
                    // libass clears detect_collisions only for these argument counts.
                    const int move_args = ComplexTagArgCount(tag_name, close, "move");
                    if (ComplexTagArgCount(tag_name, close, "pos") == 2 ||
                        move_args == 4 || move_args == 6 ||
                        ComplexTagArgCount(tag_name, close, "org") == 2 ||
                        ComplexTagArgCount(tag_name, close, "t") >= 1) {
                        positioned = true;
                        break;
                    }
                }
            }
            p = close + 1;
        } else {
            has_visible_content = true;
            p = strchr(p + 1, '{');
            if (!p) break;
        }
    }
    return has_visible_content && !positioned;
}

// libass converts fractional transform times to integer milliseconds.
// Round the interval outwards so the uncertain boundary is always rendered.
static bool ReadTimeBound(const char*& p, long& value, bool roundUp)
{
    if (*p < '0' || *p > '9') return false;
    char* end;
    value = strtol(p, &end, 10);
    if (value == LONG_MAX) return false;
    p = end;
    if (*p == '.') {
        ++p;
        if (*p < '0' || *p > '9') return false;
        while (*p >= '0' && *p <= '9') ++p;
        if (roundUp) ++value;
    }
    return true;
}

// Prove a constant interval only for unambiguous ASS timing. The worker's
// track is immutable between packet deltas. Unknown timing falls back to
// ass_render_frame, which remains authoritative for all animated frames.
static long long StaticUntil(const ASS_Track& track, long long now)
{
    long long until = LLONG_MAX;
    for (int i = 0; i < track.n_events; ++i) {
        const auto& e = track.events[i];
        if (e.Start > now) {
            until = (std::min)(until, e.Start);
            continue;
        }
        if (e.Duration <= 0) continue;
        if (e.Duration > INT_MAX) return now;
        if (e.Start <= now - e.Duration) continue;
        // Banner and Scroll require semicolon-separated parameters.
        if ((e.Effect && strchr(e.Effect, ';')) || !e.Text) return now;
        until = (std::min)(until, e.Start + e.Duration);
        const long long elapsed = now - e.Start;
        for (auto p = e.Text; (p = strchr(p, '\\')) != nullptr; ) {
            ++p;
            if (*p == 'k' || *p == 'K' || !strncmp(p, "move", 4)) return now;
            const bool fade = !strncmp(p, "fad", 3);
            if (!fade && *p != 't') continue;
            // Accept only \fad(in,out) and \t(start,end,\tags). In particular,
            // libass interprets implicit times and accelerated transforms differently.
            const char* q = p + (fade ? 3 : 1);
            long a, b;
            if (*q++ != '(' || !ReadTimeBound(q, a, fade) || *q++ != ',' ||
                !ReadTimeBound(q, b, true)) return now;
            if (fade) {
                if (*q != ')' || elapsed < a || elapsed >= e.Duration - b) return now;
                until = (std::min)(until, e.Start + e.Duration - b);
            } else {
                if (b <= 1 || q[0] != ',' || q[1] != '\\' || b <= a) return now;
                if (elapsed < a) until = (std::min)(until, e.Start + a);
                else if (elapsed <= b) return now;
            }
        }
    }
    return until;
}

static bool SameJobLayout(const XySubRenderFrameConfig& a, SIZE storage_a, int limit_a,
                          const XySubRenderFrameConfig& b, SIZE storage_b, int limit_b)
{
    return storage_a.cx == storage_b.cx && storage_a.cy == storage_b.cy && limit_a == limit_b && a == b;
}

static double FramePeriodMs(double fps)
{
    return (fps > 1.0 && fps < 240.0) ? (1000.0 / fps) : (1000.0 / 24.0);
}

// Engage only when the primary renderer uses half a frame period, so files it
// renders in time do not pay for replicas.
static double EngageThresholdMs(double fps)
{
    return (std::max)(5.0, FramePeriodMs(fps) * 0.5);
}

static unsigned DesiredWorkers(double cost_ms, double fps)
{
    // Each worker has a full frame period to contribute to throughput. Leave
    // headroom for scheduling and bursts, then grow if playback catches up.
    const double target_ms = FramePeriodMs(fps) * 0.60;
    return (std::max)(2u, static_cast<unsigned>(std::ceil(cost_ms / target_ms)));
}

// Each worker owns a track and renderer. Stream jobs capture the accepted
// packet prefix at request time, including when a splitter delivers late data.
class AssRenderPool
{
    struct Packet {
        CStringA data;
        long long start, duration;
    };
    using Packets = std::vector<Packet>;
    std::shared_ptr<Packets> packets;
    size_t packet_bytes = 0;
    struct Interval { int layer; long long start, end; };
    std::vector<Interval> auto_events;
    bool collisions_dirty = false;

    struct Job {
        std::shared_ptr<Packets> packets;
        size_t packet_count = 0;
        XySubRenderFrameConfig cfg;
        CSize storage;
        int limit;
        REFERENCE_TIME rt;
        std::promise<CComPtr<IXySubRenderFrame>> result;
        AssFrame frame = result.get_future().share();
        bool requested = false;

        bool Matches(const XySubRenderFrameConfig& c, SIZE size, int count, REFERENCE_TIME time) const
        {
            return rt / 10000 == time / 10000 && SameJobLayout(cfg, storage, limit, c, size, count);
        }
    };

    using Task = std::shared_ptr<Job>;
    ASS_Library* library;
    char* data;
    LibassRenderOptions options;
    STSStyle default_style;
    size_t length;
    bool has_style_overrides;
    const bool streaming;
    std::vector<std::pair<long long, long long>> blocked_ranges;
    std::vector<std::thread> workers;
    std::deque<Task> pending, ahead;
    std::mutex mutex;
    std::mutex parse_mutex;
    std::condition_variable wake;
    bool stopping = false;
    bool engaged = false;
    unsigned slow_streak = 0;
    unsigned fast_streak = 0;
    double peak_slow_ms = 0.0;
    double last_fps = 24.0;
    unsigned ready = 0;
    size_t frameBytes = 0;
    unsigned lateFrames = 0;
    REFERENCE_TIME anchor = 0;
    int index = 0;

    bool IsBlocked(long long ms) const
    {
        auto it = std::lower_bound(blocked_ranges.begin(), blocked_ranges.end(), ms,
            [](const std::pair<long long, long long>& r, long long t) { return r.second <= t; });
        return it != blocked_ranges.end() && it->first <= ms;
    }

    void EnsureWorkersLocked(unsigned desired)
    {
        if (stopping || desired <= workers.size())
            return;
        const unsigned hard_cap = (std::min)(sizeof(void*) == 8 ? 6u : 2u, std::thread::hardware_concurrency() / 2);
        if (hard_cap < 2)
            return;
        MEMORYSTATUSEX memory = { sizeof(memory) };
        GlobalMemoryStatusEx(&memory);
        // Budget for parsing, a track replica, renderer caches and in-flight images.
        const auto available = (std::min)(memory.ullAvailPhys, memory.ullAvailVirtual);
        const auto per_worker = 4ULL * (length + packet_bytes) + (128ULL << 20);
        const unsigned add_limit = static_cast<unsigned>(available / 2 / per_worker);
        const unsigned target = (std::min)((std::min)(desired, hard_cap),
            static_cast<unsigned>(workers.size()) + add_limit);
        if (target <= workers.size() || (workers.empty() && target < 2))
            return;
        for (unsigned i = static_cast<unsigned>(workers.size()); i < target; ++i) {
            workers.emplace_back([this] {
                HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
                while (Run()) {
                    // Keep only the sleeping thread after a quiet section.
                    // Track replicas and glyph/bitmap caches are owned by Run.
                    std::unique_lock<std::mutex> lock(mutex);
                    wake.wait(lock, [&] { return stopping || engaged || !pending.empty(); });
                    if (stopping) break;
                }
                if (SUCCEEDED(hr)) CoUninitialize();
            });
        }
    }

    bool Run()
    {
        std::unique_ptr<ASS_Renderer, ASS_RendererDeleter> renderer(ass_renderer_init(library));
        if (!renderer) return false;
        std::unique_ptr<ASS_Track, ASS_TrackDeleter> track;
        {
            // ass_process_force_style mutates library->style_overrides in place; serialize parsing when active.
            const bool need_parse_lock = has_style_overrides ||
                (options.style_override != LIBASS_STYLE_OVERRIDE_NO && !options.styles_file.IsEmpty());
            std::unique_lock<std::mutex> parse_lock(parse_mutex, std::defer_lock);
            if (need_parse_lock) parse_lock.lock();
            if (streaming) {
                track.reset(ass_new_track(library));
                if (!track) return false;
                ass_process_codec_private(track.get(), data, static_cast<int>(length));
                ass_flush_events(track.get());
            } else {
                track.reset(ass_read_memory(
                    library, data, length, const_cast<char*>(detect_bom(data, length))));
            }
            if (!track) return false;
            if (options.style_override != LIBASS_STYLE_OVERRIDE_NO && !options.styles_file.IsEmpty()) {
                ass_read_styles(track.get(), UTF16To8(options.styles_file.GetString()).GetString(), nullptr);
                ass_process_force_style(track.get());
            }
        }
        ass_set_fonts(renderer.get(), NULL, NULL, ASS_FONTPROVIDER_DIRECTWRITE, NULL, 0);
        ConfigureRenderer(renderer.get(), options);
        ApplyDefaultStyleToRenderer(renderer.get(), default_style, options);

        std::weak_ptr<Packets> applied;
        size_t cursor = 0;
        Packets delta;
        AssBitmapCache bitmaps;
        CComPtr<IXySubRenderFrame> last_frame;
        XySubRenderFrameConfig last_cfg{};
        CSize last_storage{};
        int last_limit = 0;
        size_t bytes = 0;
        long long lastTime = 0, stableUntil = 0;

        std::unique_lock<std::mutex> lock(mutex);
        ++ready;
        for (;;) {
            if (!wake.wait_for(lock, std::chrono::seconds(2), [&] { return stopping || !pending.empty(); })) {
                if (engaged) continue;
                --ready;
                return true;
            }
            if (pending.empty()) return false;
            Task job = pending.front();
            pending.pop_front();
            const bool reset = streaming && (applied.lock() != job->packets || cursor > job->packet_count);
            if (reset) {
                applied = job->packets;
                cursor = 0;
            }
            // Copy ref-counted strings under the lock. Parsing happens outside
            // it, so the input pin can append while workers render.
            if (cursor < job->packet_count) {
                delta.assign(job->packets->begin() + cursor, job->packets->begin() + job->packet_count);
                cursor = job->packet_count;
            }
            lock.unlock();

            const long long now = job->rt / 10000;
            const bool sameLayout = last_frame &&
                SameJobLayout(last_cfg, last_storage, last_limit, job->cfg, job->storage, job->limit);
            if (!reset && delta.empty() && sameLayout && lastTime <= now && now < stableUntil) {
                job->result.set_value(last_frame);
                lock.lock();
                continue;
            }
            if (reset) {
                ass_flush_events(track.get());
                last_frame.Release();
            }
            for (const auto& packet : delta)
                ass_process_chunk(track.get(), packet.data.GetString(), packet.data.GetLength(),
                                  packet.start, packet.duration);
            delta.clear();
            const auto start = std::chrono::steady_clock::now();
            ass_set_storage_size(renderer.get(), job->storage.cx, job->storage.cy);
            ass_set_frame_size(renderer.get(), job->cfg.clip_rect.Width(), job->cfg.clip_rect.Height());
            int changed = 0;
            ASS_Image* images = ass_render_frame(renderer.get(), track.get(), job->rt / 10000, &changed);
            CComPtr<IXySubRenderFrame> frame;
            if (!reset && !changed && sameLayout) {
                frame = last_frame;
            } else {
                frame = CompositeLibassImages(images, job->cfg, job->limit, &bitmaps);
                bytes = 0;
                for (const auto& bitmap : bitmaps.current)
                    bytes += size_t(bitmap->pitch) * bitmap->h * (bitmap->type == XyBitmap::PLANNA ? 4 : 1);
                last_frame = frame;
                last_cfg = job->cfg;
                last_storage = job->storage;
                last_limit = job->limit;
            }
            const double job_ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            job->result.set_value(frame);
            lastTime = now;
            stableUntil = StaticUntil(*track, now);

            lock.lock();
            if (!stopping && engaged) {
                // Grow the estimate immediately, decay it over subsequent frames.
                frameBytes = (std::max)(bytes, frameBytes - frameBytes / 16);
                const double fps = last_fps;
                const double engage_ms = EngageThresholdMs(fps);
                if (job_ms < engage_ms * 0.5) {
                    if (++fast_streak >= 24) {
                        engaged = false;
                        slow_streak = 0;
                        peak_slow_ms = 0.0;
                        fast_streak = 0;
                        DropPredictions();
                    }
                } else {
                    fast_streak = 0;
                    // A burst after a static interval can outrun the initial
                    // replicas before the consumer observes an empty queue.
                    if (pending.size() >= ready && job_ms > FramePeriodMs(fps) * ready)
                        EnsureWorkersLocked(DesiredWorkers(job_ms, fps));
                }
            }
        }
    }

    void DropPredictions()
    {
        ahead.clear();
        pending.erase(std::remove_if(pending.begin(), pending.end(),
            [](const Task& task) { return !task->requested; }), pending.end());
    }

public:
    AssRenderPool(const ASS_Track& track, char* bytes, size_t size,
                  const LibassRenderOptions& opts, const STSStyle& def_style, bool overrides_active,
                  bool stream)
        : library(track.library), data(bytes), options(opts), default_style(def_style),
          length(size), has_style_overrides(overrides_active), streaming(stream)
    {
        if (!options.glyph_cache_limit) options.glyph_cache_limit = 10000;
        if (!options.bitmap_cache_max_size) options.bitmap_cache_max_size = 48;
        if (streaming) {
            packets = std::make_shared<Packets>();
        } else {
            for (int i = 0; i < track.n_events; ++i)
                AddCollisionEvent(track.events[i]);
            UpdateCollisions();
            std::vector<Interval>().swap(auto_events);
        }
    }

    void Append(const ASS_Event& e, const CStringA& data)
    {
        std::lock_guard<std::mutex> lock(mutex);
        packets->push_back({ data, e.Start, e.Duration });
        packet_bytes += data.GetLength();
        AddCollisionEvent(e);
        if (!ahead.empty() && e.Start <= ahead.back()->rt / 10000)
            DropPredictions();
    }

    void Prune(long long deadline)
    {
        std::lock_guard<std::mutex> lock(mutex);
        // Already requested jobs still own the old packet prefix. Predictions
        // never move the real playback prune deadline forward.
        DropPredictions();
        auto live = std::make_shared<Packets>();
        for (const auto& packet : *packets) {
            if (packet.start + packet.duration >= deadline)
                live->push_back(packet);
            else
                packet_bytes -= packet.data.GetLength();
        }
        packets = std::move(live);
        auto_events.erase(std::remove_if(auto_events.begin(), auto_events.end(),
            [deadline](const Interval& e) { return e.end < deadline; }), auto_events.end());
        collisions_dirty = true;
    }

private:
    void AddCollisionEvent(const ASS_Event& e)
    {
        if (AssEventParticipatesInCollisions(e)) {
            auto_events.push_back({ e.Layer, e.Start, e.Start + e.Duration });
            collisions_dirty = true;
        }
    }

    void UpdateCollisions()
    {
        if (!collisions_dirty) return;
        collisions_dirty = false;
        blocked_ranges.clear();
        // Block connected clusters of unpositioned lines with staggered lifetimes.
        std::sort(auto_events.begin(), auto_events.end(), [](const Interval& a, const Interval& b) {
            if (a.layer != b.layer) return a.layer < b.layer;
            if (a.start != b.start) return a.start < b.start;
            return a.end < b.end;
        });
        for (size_t i = 0; i < auto_events.size();) {
            const int layer = auto_events[i].layer;
            long long cluster_start = auto_events[i].start;
            long long cluster_end = auto_events[i].end;
            int cluster_count = 1;
            bool same_bounds = true;
            ++i;
            while (i < auto_events.size() && auto_events[i].layer == layer) {
                if (auto_events[i].start < cluster_end) {
                    if (auto_events[i].start != cluster_start || auto_events[i].end != cluster_end)
                        same_bounds = false;
                    cluster_end = (std::max)(cluster_end, auto_events[i].end);
                    ++cluster_count;
                    ++i;
                } else {
                    if (cluster_count > 1 && !same_bounds)
                        blocked_ranges.emplace_back(cluster_start, cluster_end);
                    cluster_start = auto_events[i].start;
                    cluster_end = auto_events[i].end;
                    cluster_count = 1;
                    same_bounds = true;
                    ++i;
                }
            }
            if (cluster_count > 1 && !same_bounds)
                blocked_ranges.emplace_back(cluster_start, cluster_end);
        }
        if (blocked_ranges.size() > 1) {
            std::sort(blocked_ranges.begin(), blocked_ranges.end());
            size_t write = 0;
            for (size_t read = 1; read < blocked_ranges.size(); ++read) {
                if (blocked_ranges[read].first <= blocked_ranges[write].second)
                    blocked_ranges[write].second = (std::max)(blocked_ranges[write].second, blocked_ranges[read].second);
                else
                    blocked_ranges[++write] = blocked_ranges[read];
            }
            blocked_ranges.resize(write + 1);
        }
    }

public:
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

    void RecordPrimaryTime(REFERENCE_TIME rt, double fps, double render_ms)
    {
        const long long ms = rt / 10000;
        std::lock_guard<std::mutex> lock(mutex);
        if (stopping) return;
        if (fps > 0) last_fps = fps;
        UpdateCollisions();
        if (IsBlocked(ms)) return;
        if (engaged) {
            if (workers.empty() || render_ms >= EngageThresholdMs(fps))
                EnsureWorkersLocked(DesiredWorkers(render_ms, fps));
            return;
        }
        if (render_ms >= EngageThresholdMs(fps)) {
            if (++slow_streak == 1 && workers.empty()) EnsureWorkersLocked(2);
            peak_slow_ms = (std::max)(peak_slow_ms, render_ms);
            if (slow_streak >= 3) {
                engaged = true;
                fast_streak = 0;
                lateFrames = 0;
                EnsureWorkersLocked(DesiredWorkers(peak_slow_ms, fps));
                wake.notify_all();
            }
        } else {
            slow_streak = 0;
            peak_slow_ms = 0.0;
        }
    }

    AssFrame Queue(const XySubRenderFrameConfig& cfg, SIZE storage, int limit,
                   REFERENCE_TIME rt, double fps, bool predict)
    {
        const long long ms = rt / 10000;
        std::lock_guard<std::mutex> lock(mutex);
        if (fps > 0) last_fps = fps;
        UpdateCollisions();
        if (!engaged || IsBlocked(ms)) {
            DropPredictions();
            index = 0;
            return {};
        }
        const double step = fps > 0 ? 10000000.0 / fps : 0;
        if (!predict || !index || llabs(rt - anchor - llround(index * step)) > 10000) {
            DropPredictions();
            anchor = rt;
            index = 0;
        }
        if (!ready) {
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
            task->packets = packets;
            if (packets) task->packet_count = packets->size();
            task->cfg = cfg;
            task->storage = storage;
            task->limit = limit;
            task->rt = time;
            pending.push_back(task);
            if (time != rt) ahead.push_back(task);
            return task;
        };
        Task current = find(rt);
        // Grow before playback stalls, when the next frame is still pending.
        const size_t nextIndex = !ahead.empty() && ahead.front() == current ? 1 : 0;
        if (predict && index && ahead.size() > nextIndex &&
            ahead[nextIndex]->frame.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            if (++lateFrames >= 2) {
                EnsureWorkersLocked(ready + 1);
                lateFrames = 0;
            }
        } else {
            lateFrames = 0;
        }
        current->requested = true;
        auto pos = std::find(pending.begin(), pending.end(), current);
        if (pos != pending.end() && predict) std::rotate(pending.begin(), pos, pos + 1);
        if (!ahead.empty() && ahead.front() == current) ahead.pop_front();

        if (predict && step >= 10000) {
            const auto screenBytes = 4LL * cfg.clip_rect.Width() * cfg.clip_rect.Height();
            const auto estimate = (std::max)(1LL, frameBytes ? static_cast<long long>(frameBytes) : screenBytes);
            const auto budget = (sizeof(void*) == 8 ? 128LL : 32LL) * 1024 * 1024;
            const int depth = (std::min)(static_cast<int>(2 * ready), static_cast<int>(budget / estimate));
            for (int i = 1; i <= depth; ++i) {
                REFERENCE_TIME next = anchor + llround((index + i) * step);
                if (anchor % 10000 == 0) next = ((next + 5000) / 10000) * 10000;
                if (IsBlocked(next / 10000)) break;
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
    AssFrame frame = m_pool ? m_pool->Queue(cfg, storage, limit, rt, fps, predict) : AssFrame();
    if (frame.valid() && m_streaming && m_options.prune_delay >= 0) {
        const int count = m_track->n_events;
        ass_prune_events(m_track.get(), rt / 10000 - static_cast<long long>(m_options.prune_delay * 1000.0));
        if (m_track->n_events < count) RetainPackets(rt / 10000);
    }
    return frame;
}

void ASS_Context::RecordFrameTime(REFERENCE_TIME rt, double fps, double render_ms)
{
    if (m_pool) m_pool->RecordPrimaryTime(rt, fps, render_ms);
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
    ApplyDefaultStyleToRenderer(m_renderer.get(), m_default_style, m_options);
    if (m_pool) ResetPool();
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
    ConfigureRenderer(m_renderer.get(), m_options);
    ApplyDefaultStyleToRenderer(m_renderer.get(), m_default_style, m_options);

    // Only a demuxer can supply old events again after a backward seek.
    if (m_streaming)
        ass_configure_prune(m_track.get(), static_cast<long long>(m_options.prune_delay * 1000.0));
    ResetPool();
}

void ASS_Context::ResetPool()
{
    m_pool.reset();
    // Header events cannot be reconstructed from Matroska packets.
    if (!m_track || !m_source || !m_source_size ||
        (m_streaming ? m_packets.size() != static_cast<size_t>(m_track->n_events) : !m_track->n_events)) return;
    const bool overrides_active = !m_extra_style_overrides.empty() ||
        (m_options.style_override != LIBASS_STYLE_OVERRIDE_NO && !m_options.style_overrides.IsEmpty());
    m_pool = std::make_unique<AssRenderPool>(
        *m_track, m_source.get(), m_source_size, m_options, m_default_style, overrides_active, m_streaming);
    if (m_streaming) {
        for (int i = 0; i < m_track->n_events; ++i) {
            const auto& e = m_track->events[i];
            m_pool->Append(e, m_packets.at(e.ReadOrder));
        }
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
    if (m_track->n_events > index) {
        const auto& e = m_track->events[index];
        auto packet = m_packets.emplace(e.ReadOrder, CStringA(data, size));
        if (m_streaming && m_pool) m_pool->Append(e, packet.first->second);
    }
}

void ASS_Context::FlushEvents()
{
    ass_flush_events(m_track.get());
    m_packets.clear();
    ResetPool();
}

ASS_Image* ASS_Context::RenderFrame(long long time, int* changed)
{
    const int count = m_track->n_events;
    ASS_Image* image = ass_render_frame(m_renderer.get(), m_track.get(), time, changed);
    if (m_streaming && m_track->n_events < count) RetainPackets(time);
    return image;
}

void ASS_Context::RetainPackets(long long time)
{
    decltype(m_packets) retained;
    for (int i = 0; i < m_track->n_events; ++i) {
        auto packet = m_packets.find(m_track->events[i].ReadOrder);
        if (packet != m_packets.end()) retained.emplace(packet->first, std::move(packet->second));
    }
    m_packets.swap(retained);
    if (m_pool) m_pool->Prune(time - static_cast<long long>(m_options.prune_delay * 1000.0));
}

void ASS_Context::UnloadASS()
{
    m_pool.reset();
    m_assloaded = false;
    m_assfontloaded = false;
    m_bitmaps = {};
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
