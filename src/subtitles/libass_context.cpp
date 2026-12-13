#include "stdafx.h"
#include "libass_context.h"
#include "xy_bitmap.h"
#include <algorithm>
#include <deque>
#include <thread>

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
    std::unique_ptr<char[]> data;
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
            library, data.get(), length, const_cast<char*>(detect_bom(data.get(), length))));
        if (!track || !renderer) return;
        ass_set_fonts(renderer.get(), NULL, NULL, ASS_FONTPROVIDER_DIRECTWRITE, NULL, 0);
        ass_set_cache_limits(renderer.get(), 10000, 48);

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
            job->result.set_value(CompositeLibassImages(images, job->cfg, job->limit, job->rt));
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
    AssRenderPool(const ASS_Track& track, std::unique_ptr<char[]> bytes, size_t size)
        : library(track.library), data(std::move(bytes)), length(size)
    {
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

ASS_Context::ASS_Context() = default;
ASS_Context::~ASS_Context() = default;

void ASS_Context::StopPreRendering()
{
    m_pool.reset();
}

AssFrame ASS_Context::QueueFrame(const XySubRenderFrameConfig& cfg, SIZE storage, int limit,
                                REFERENCE_TIME rt, double fps, bool predict)
{
    return m_pool ? m_pool->Queue(cfg, storage, limit, rt, fps, predict) : AssFrame();
}

bool ASS_Context::LoadASSFile(CString path)
{
    UnloadASS();

    if (path.IsEmpty()) return false;

    m_ass = decltype(m_ass)(ass_library_init());
    m_renderer = decltype(m_renderer)(ass_renderer_init(m_ass.get()));

    ass_set_extract_fonts(m_ass.get(), 1);

    size_t bufsize = 0;
    FILE *fp = _wfopen(path.GetString(), L"rb");
    if (!fp) return false;
    auto buf = read_file_bytes(fp, &bufsize);
    if (!buf) return false;
    const char *encoding = detect_bom(buf.get(), bufsize);

    m_track = decltype(m_track)(ass_read_memory(m_ass.get(), buf.get(), bufsize, const_cast<char *>(encoding)));

    if (!m_track) return false;

    ass_set_fonts(m_renderer.get(), NULL, NULL, ASS_FONTPROVIDER_DIRECTWRITE, NULL, 0);

    // Replicas read the same library and fonts, but own their tracks and renderers.
    // Embedded fonts have already been extracted by the primary parser.
    ass_set_extract_fonts(m_ass.get(), 0);
    if (m_track->n_events >= 512) {
        auto pool = std::make_unique<AssRenderPool>(*m_track, std::move(buf), bufsize);
        if (!pool->Empty()) m_pool = std::move(pool);
    }
    m_assloaded = true;
    m_assfontloaded = true;
    return true;
}

bool ASS_Context::LoadASSTrack(char *data, int size)
{
    UnloadASS();

    m_ass = decltype(m_ass)(ass_library_init());
    m_renderer = decltype(m_renderer)(ass_renderer_init(m_ass.get()));
    m_track = decltype(m_track)(ass_new_track(m_ass.get()));

    ass_set_extract_fonts(m_ass.get(), 1);

    if (!m_track) return false;

    ass_process_codec_private(m_track.get(), data, size);

    ass_set_fonts(m_renderer.get(), NULL, NULL, ASS_FONTPROVIDER_DIRECTWRITE, NULL, 0);

    m_assloaded = true;
    return true;
}

void ASS_Context::UnloadASS()
{
    StopPreRendering();
    m_assloaded = false;
    m_assfontloaded = false;
    if (m_track) m_track.reset();
    if (m_renderer) m_renderer.reset();
    if (m_ass) m_ass.reset();
}

#include <DSMPropertyBag.h>
#include <comdef.h>

void ASS_Context::LoadASSFont(IPin *pPin, IFilterGraph *pGraph)
{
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
