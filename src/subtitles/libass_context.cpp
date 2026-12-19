#include "stdafx.h"
#include "libass_context.h"
#include "STS.h"
#include "LibassLog.h"
#include <algorithm>
#include <cstdint>
#include <string>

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

static bool Utf16ToUtf8(const std::wstring& utf16, std::string* utf8)
{
    if (utf16.size() > INT_MAX) return false;
    const int length = static_cast<int>(utf16.size());
    const int utf8_length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        utf16.data(), length, nullptr, 0, nullptr, nullptr);
    if (utf8_length <= 0) return false;
    utf8->resize(utf8_length);
    return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        utf16.data(), length, &(*utf8)[0], utf8_length, nullptr, nullptr) == utf8_length;
}

// libass only recodes input when it is built with iconv, and the vcpkg build
// has no iconv. Decode BOM-marked UTF-16/UTF-32 here instead. Like the iconv
// path, text that is not valid Unicode fails to load, so such files keep using
// the legacy parser. The BOM is kept; libass skips the UTF-8 BOM it becomes.
static bool DecodeSubtitleText(const char* data, size_t size, std::string* utf8)
{
    const auto* bytes = reinterpret_cast<const unsigned char*>(data);
    const auto has_bom = [&](const char* bom, size_t bom_size) {
        return size >= 4 && memcmp(data, bom, bom_size) == 0;
    };

    const bool utf32_be = has_bom("\x00\x00\xfe\xff", 4);
    if (utf32_be || has_bom("\xff\xfe\x00\x00", 4)) {
        if (size % 4) return false;
        std::wstring utf16;
        utf16.reserve(size / 4);
        for (size_t i = 0; i < size; i += 4) {
            const uint32_t c = utf32_be
                ? (uint32_t(bytes[i]) << 24) | (uint32_t(bytes[i + 1]) << 16) | (uint32_t(bytes[i + 2]) << 8) | bytes[i + 3]
                : (uint32_t(bytes[i + 3]) << 24) | (uint32_t(bytes[i + 2]) << 16) | (uint32_t(bytes[i + 1]) << 8) | bytes[i];
            if (c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) return false;
            if (c >= 0x10000) {
                utf16.push_back(wchar_t(0xD800 + ((c - 0x10000) >> 10)));
                utf16.push_back(wchar_t(0xDC00 + ((c - 0x10000) & 0x3FF)));
            } else {
                utf16.push_back(wchar_t(c));
            }
        }
        return Utf16ToUtf8(utf16, utf8);
    }

    const bool utf16_be = has_bom("\xfe\xff", 2);
    if (utf16_be || has_bom("\xff\xfe", 2)) {
        if (size % 2) return false;
        std::wstring utf16;
        utf16.reserve(size / 2);
        for (size_t i = 0; i < size; i += 2) {
            utf16.push_back(utf16_be
                ? wchar_t((bytes[i] << 8) | bytes[i + 1])
                : wchar_t((bytes[i + 1] << 8) | bytes[i]));
        }
        return Utf16ToUtf8(utf16, utf8);
    }

    if (size > INT_MAX ||
        (size && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data, static_cast<int>(size), nullptr, 0)))
        return false;
    utf8->assign(data, size);
    return true;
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

ASS_Context::ASS_Context(STSStyle& default_style) : m_default_style(default_style) {}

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
    m_last_frame.Release();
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
    m_last_frame.Release();
    ConfigureRenderer(m_renderer.get(), m_options);
    ApplyDefaultStyle();
}

static void ProcessPacket(ASS_Track* track, const AssPacket& packet)
{
    ass_process_chunk(track, packet.data.GetString(), packet.data.GetLength(),
                      packet.StartMs(), packet.DurationMs());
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
    if (m_packets) {
        track.reset(ass_new_track(library.get()));
        if (!track) return false;
        ass_process_codec_private(track.get(), m_source.get(), static_cast<int>(m_source_size));
    } else {
        std::string text;
        if (!DecodeSubtitleText(m_source.get(), m_source_size, &text)) {
            XY_LOG_WARN("Subtitle file is not valid UTF-8, UTF-16 or UTF-32");
            return false;
        }
        track.reset(ass_read_memory(library.get(), &text[0], text.size(), nullptr));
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

    if (m_packets && m_track) {
        // Prune only the original header. Packets may have arrived after
        // the cutoff, including legitimate reuse of a released ReadOrder.
        if (track->n_events)
            ass_prune_events(track.get(), m_header_prune_deadline);
        for (const auto& packet : *m_packets)
            ProcessPacket(track.get(), packet);
        if (track->n_events != m_track->n_events) return false;
    }

    ass_set_fonts(renderer.get(), nullptr, nullptr, ASS_FONTPROVIDER_DIRECTWRITE, nullptr, 0);
    m_track = std::move(track);
    m_renderer = std::move(renderer);
    m_ass = std::move(library);
    ConfigureRendering();
    m_fonts_loaded = !m_packets;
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
    return m_source && BuildTrack();
}

bool ASS_Context::LoadASSTrack(char* data, int size, std::vector<AssPacket>& packets,
    IPin* pin, IFilterGraph* graph)
{
    UnloadASS();
    if (size < 0 || (size && !data)) return false;
    m_source = std::make_unique<char[]>(size_t(size) + 1);
    if (size) memcpy(m_source.get(), data, size);
    m_source_size = size;
    packets.clear();
    m_packets = &packets;
    m_pin = pin;
    m_graph = graph;
    return BuildTrack();
}

bool ASS_Context::AcceptPacket(AssPacket packet)
{
    // ass_process_chunk returns void and rejects malformed or duplicate events.
    const int before = m_track->n_events;
    ProcessPacket(m_track.get(), packet);
    if (m_track->n_events == before) return false;
    m_packets->push_back(std::move(packet));
    return true;
}

void ASS_Context::FlushEvents()
{
    ass_flush_events(m_track.get());
    m_header_prune_deadline = LLONG_MAX;
    if (m_packets) m_packets->clear();
    m_last_frame.Release();
}

ASS_Image* ASS_Context::RenderImages(long long time_ms)
{
    int changed = 0;
    ASS_Image* image = ass_render_frame(m_renderer.get(), m_track.get(), time_ms, &changed);
    // Even a raw image query consumes libass's change notification.
    if (changed) m_last_frame.Release();
    PruneEvents(time_ms);
    return image;
}

void ASS_Context::PruneEvents(long long time_ms)
{
    if (!m_packets || !m_track || m_options.prune_delay < 0) return;
    const long long deadline = time_ms - static_cast<long long>(m_options.prune_delay * 1000.0);
    const int count = m_track->n_events;
    ass_prune_events(m_track.get(), deadline);
    if (m_track->n_events == count) return;
    m_header_prune_deadline = (std::max)(m_header_prune_deadline, deadline);

    // Match libass's strict deadline and millisecond rounding. Pruning also
    // releases ReadOrder values for legitimate reuse within the segment.
    auto& packets = *m_packets;
    packets.erase(std::remove_if(packets.begin(), packets.end(), [deadline](const AssPacket& p) {
        return p.StartMs() + p.DurationMs() < deadline;
    }), packets.end());
}

void ASS_Context::SetMaxBitmapCount(int limit)
{
    limit = (std::max)(1, limit);
    if (m_max_bitmap_count == limit) return;
    m_max_bitmap_count = limit;
    m_last_frame.Release();
}

void ASS_Context::ResetFrameCache()
{
    m_last_frame.Release();
    m_compositor = {};
}

HRESULT ASS_Context::RenderSubtitleFrame(IXySubRenderFrame** output, long long time_ms,
    const SIZE& storage, const XySubRenderFrameConfig& config)
{
    if (!m_fonts_loaded) LoadASSFont();
    ass_set_storage_size(m_renderer.get(), storage.cx, storage.cy);
    ass_set_frame_size(m_renderer.get(), config.output_rect.Width(), config.output_rect.Height());

    const ASS_Image* images = RenderImages(time_ms);
    // libass tracks its images, not the consumer's geometry or color conversion.
    if (!m_last_frame || m_last_storage != storage || !(m_last_frame->config == config)) {
        m_last_frame = m_compositor.Composite(images, config, m_max_bitmap_count);
        m_last_storage = storage;
    }
    return m_last_frame.QueryInterface(output);
}

void ASS_Context::UnloadASS()
{
    m_assloaded = false;
    ResetFrameCache();
    m_fonts_loaded = false;
    m_pin = nullptr;
    m_graph = nullptr;
    m_source.reset();
    m_packets = nullptr;
    m_header_prune_deadline = LLONG_MIN;
    m_extra_style_overrides.clear();
    m_track.reset();
    m_renderer.reset();
    m_ass.reset();
}

#include <DSMPropertyBag.h>
#include <comdef.h>

void ASS_Context::LoadASSFont()
{
    m_fonts_loaded = true;
    if (!m_options.use_embedded_fonts || !m_graph || !m_pin) return;

    // Try to load fonts in the container
    CComPtr<IAMGraphStreams> graphStreams;
    CComPtr<IDSMResourceBag> bag;
    if (SUCCEEDED(m_graph->QueryInterface(IID_PPV_ARGS(&graphStreams))) &&
        SUCCEEDED(graphStreams->FindUpstreamInterface(m_pin, IID_PPV_ARGS(&bag), AM_INTF_SEARCH_FILTER)))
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
