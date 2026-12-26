#include "stdafx.h"
#include "SubtitleStreams.h"
#include "DirectVobSub.h"
#include "../../../subtitles/SubtitleInputPin.h"
#include "../../../subtitles/VobSubFile.h"
#include <algorithm>
#include <vector>

using namespace DirectVobSubXyOptions;

void SubtitleStreams::Clear()
{
    m_current = nullptr;
    m_sources.clear();
}

void SubtitleStreams::AddExternal(ISubStream* stream, const CString& path)
{
    m_sources.push_back({stream, path});
}

bool SubtitleStreams::HasExternalSource(const CString& path) const
{
    return !path.IsEmpty() && std::any_of(m_sources.begin(), m_sources.end(),
        [&path](const Source& source) { return !source.path.CompareNoCase(path); });
}

void SubtitleStreams::AddEmbedded(ISubStream* stream)
{
    if (!stream) return;
    for (const auto& source : m_sources)
        if (source.stream == stream) return;
    m_sources.push_back({stream, CString()});
}

// SAMI display names omit the class when a file has only one language.
// Match the class itself so adding or removing another language is harmless.
static CStringW StreamLanguage(ISubStream* stream, int index)
{
    if (auto* text = dynamic_cast<CRenderedTextSubtitle*>(stream))
        return text->SamiClass(index);
    CComHeapPtr<WCHAR> name;
    if (FAILED(stream->GetStreamInfo(index, &name, nullptr))) return CStringW();
    return CStringW(name);
}

int SubtitleStreams::Replace(SubtitleStreams&& next, int previousLanguage)
{
    // Resolve the configured index even when subtitles are hidden. The old
    // list nodes remain alive in next until the caller finishes rebinding.
    int local = previousLanguage;
    const Source* previous = FindLanguage(local);
    m_current = nullptr;
    m_sources.swap(next.m_sources);
    if (!previous) return -1;

    int offset = 0;
    for (const auto& source : m_sources) {
        const int count = source.stream->GetStreamCount();
        if (source.stream == previous->stream && local < count) return offset + local;
        if (!source.path.IsEmpty() && !source.path.CompareNoCase(previous->path)) {
            const CStringW language = StreamLanguage(previous->stream, local);
            // Prefer the original slot when several VobSub tracks share a name.
            if (local < count && StreamLanguage(source.stream, local) == language) return offset + local;
            for (int i = 0; i < count; ++i)
                if (StreamLanguage(source.stream, i) == language) return offset + i;
            return -1;
        }
        offset += count;
    }
    return -1;
}

void SubtitleStreams::Remove(ISubStream* stream)
{
    if (Current() == stream) m_current = nullptr;
    auto it = std::find_if(m_sources.begin(), m_sources.end(),
        [stream](const Source& source) { return source.stream == stream; });
    if (it != m_sources.end()) m_sources.erase(it);
}

int SubtitleStreams::LanguageCount() const
{
    int count = 0;
    for (const auto& source : m_sources)
        count += source.stream->GetStreamCount();
    return count;
}

// Convert the filter-wide language index to a source-local stream index.
const SubtitleStreams::Source* SubtitleStreams::FindLanguage(int& index) const
{
    if (index < 0) return nullptr;
    for (const auto& source : m_sources) {
        const int count = source.stream->GetStreamCount();
        if (index < count) return &source;
        index -= count;
    }
    return nullptr;
}

HRESULT SubtitleStreams::LanguageName(int language, WCHAR** name) const
{
    if (!name) return E_POINTER;
    *name = nullptr;
    const auto* source = FindLanguage(language);
    return source ? source->stream->GetStreamInfo(language, name, nullptr) : E_INVALIDARG;
}

HRESULT SubtitleStreams::IsEmbedded(int language, bool* embedded) const
{
    if (!embedded) return S_FALSE;
    const auto* source = FindLanguage(language);
    *embedded = source && source->path.IsEmpty();
    return source ? S_OK : E_INVALIDARG;
}

void SubtitleStreams::Select(int& language, bool hidden)
{
    int local = language;
    m_current = hidden ? nullptr : FindLanguage(local);
    if (Current() && FAILED(Current()->SetStream(local))) {
        XY_LOG_ERROR("Failed to select subtitle language " << language);
        language += Current()->GetStream() - local;
    }
}

CRenderedTextSubtitle* SubtitleStreams::Text() const
{
    return dynamic_cast<CRenderedTextSubtitle*>(Current());
}

SubtitleRenderBackend SubtitleStreams::ActualBackend() const
{
    auto* text = Text();
    return text ? text->ActualRenderBackend() : SUBTITLE_RENDER_BACKEND_VSFILTER;
}

ColorConvTable::YuvMatrixType SubtitleStreams::ScriptMatrix() const
{
    auto* text = Text();
    if (!text) return ColorConvTable::NONE;
    switch (text->m_eYCbCrMatrix) {
    case CSimpleTextSubtitle::YCbCrMatrix_BT601: return ColorConvTable::BT601;
    case CSimpleTextSubtitle::YCbCrMatrix_BT709: return ColorConvTable::BT709;
    case CSimpleTextSubtitle::YCbCrMatrix_BT2020: return ColorConvTable::BT2020;
    default: return ColorConvTable::NONE;
    }
}

ColorConvTable::YuvRangeType SubtitleStreams::ScriptRange() const
{
    auto* text = Text();
    if (!text) return ColorConvTable::RANGE_NONE;
    switch (text->m_eYCbCrRange) {
    case CSimpleTextSubtitle::YCbCrRange_PC: return ColorConvTable::RANGE_PC;
    case CSimpleTextSubtitle::YCbCrRange_TV: return ColorConvTable::RANGE_TV;
    default: return ColorConvTable::RANGE_NONE;
    }
}

HRESULT SubtitleStreams::StyleCount(int* count) const
{
    auto* text = Text();
    *count = text ? static_cast<int>(text->m_styles.GetCount()) : 0;
    return text ? S_OK : S_FALSE;
}

HRESULT SubtitleStreams::GetStyles(SubStyle* styles, int count) const
{
    auto* text = Text();
    if (!text) return S_FALSE;
    if (count != text->m_styles.GetCount()) return E_INVALIDARG;

    int i = 0;
    for (POSITION pos = text->m_styles.GetStartPosition(); pos; ++i) {
        const auto* pair = text->m_styles.GetNext(pos);
        if (pair->m_key.GetLength() >= countof(styles[i].name)) return ERROR_BUFFER_OVERFLOW;
        wcscpy_s(styles[i].name, pair->m_key.GetString());
        if (styles[i].style)
            *static_cast<STSStyle*>(styles[i].style) = *pair->m_value;
    }
    return S_OK;
}

HRESULT DirectVobSubImpl::ApplyStyleEdits(CRenderedTextSubtitle* text, const SubStyle* styles,
                                         int count, bool rememberOriginals)
{
    if (!text) return E_FAIL;
    if (count != text->m_styles.GetCount()) return E_INVALIDARG;
    if (!count) return S_OK;
    if (!styles) return E_POINTER;
    // The property page passes the separately applied default style in slot 0
    // on writes only. Resolve all names before changing the first style.
    ++styles;
    std::vector<STSStyle*> targets(count);
    for (int i = 0; i < count; ++i)
        if (!text->m_styles.Lookup(styles[i].name, targets[i])) return E_FAIL;

    bool changed = false;
    for (int i = 0; i < count; ++i) {
        if (!styles[i].style) continue;
        const auto& edited = *static_cast<const STSStyle*>(styles[i].style);
        auto& current = *targets[i];
        if (rememberOriginals && text->HasAssSource() && current != edited)
            text->m_original_styles.emplace(styles[i].name, current);
        current = edited;
        changed = true;
    }
    return changed ? OnOptionChanged(BIN2_CUR_STYLES) : S_OK;
}

void DirectVobSubImpl::ConfigureVobSub(CVobSubSettings& settings) const
{
    const auto placement = m_xy_size_opt[SIZE_PLACEMENT_PERC];
    settings.SetAlignment(m_xy_bool_opt[BOOL_OVERRIDE_PLACEMENT], placement.cx, placement.cy);
    settings.m_fOnlyShowForcedSubs = m_xy_bool_opt[BOOL_VOBSUBSETTINGS_ONLY_SHOW_FORCED_SUBS];
}

void DirectVobSubImpl::ConfigureSubtitlePin(CSubtitleInputPin& pin) const
{
    pin.m_render_backend = NormalizeBackend(m_xy_int_opt[INT_SUBTITLE_RENDER_BACKEND]);
    pin.m_text_renderer_mode = NormalizeTextRendererMode(m_xy_int_opt[INT_TEXT_RENDERER_MODE]);
    pin.m_vsfilter_compatibility_mode = NormalizeVsFilterCompatibilityMode(m_xy_int_opt[INT_VSFILTER_COMPATIBILITY_MODE]);
    pin.m_libass_options = GetLibassRenderOptions();
}

void DirectVobSubImpl::ConfigureTextRenderer(CRenderedTextSubtitle& text) const
{
    text.SetRenderBackend(NormalizeBackend(m_xy_int_opt[INT_SUBTITLE_RENDER_BACKEND]));
    text.SetTextRendererMode(NormalizeTextRendererMode(m_xy_int_opt[INT_TEXT_RENDERER_MODE]));
    text.SetVsFilterCompatibilityMode(NormalizeVsFilterCompatibilityMode(m_xy_int_opt[INT_VSFILTER_COMPATIBILITY_MODE]));
    text.SetLibassRenderOptions(GetLibassRenderOptions());
}

// Pins supply defaults for future connections. Already-open text streams need
// only the changed setting: reapplying libass options would drop cached frames.
bool DirectVobSubImpl::UpdateRendererOption(unsigned field, const CAtlArray<CSubtitleInputPin*>& pins,
                                           const SubtitleStreams& streams)
{
    auto apply = [&](auto pinField, auto setter, const auto& value) {
        for (size_t i = 0; i < pins.GetCount(); ++i)
            pins[i]->*pinField = value;
        for (const auto& source : streams.Sources())
            if (auto* text = dynamic_cast<CRenderedTextSubtitle*>(source.stream.p))
                (text->*setter)(value);
    };

    switch (field) {
    case INT_SUBTITLE_RENDER_BACKEND: {
        const auto backend = NormalizeBackend(m_xy_int_opt[field]);
        m_xy_int_opt[field] = backend;
        apply(&CSubtitleInputPin::m_render_backend, &CRenderedTextSubtitle::SetRenderBackend, backend);
        break;
    }
    case INT_TEXT_RENDERER_MODE: {
        const auto mode = NormalizeTextRendererMode(m_xy_int_opt[field]);
        m_xy_int_opt[field] = mode;
        apply(&CSubtitleInputPin::m_text_renderer_mode, &CRenderedTextSubtitle::SetTextRendererMode, mode);
        break;
    }
    case INT_VSFILTER_COMPATIBILITY_MODE: {
        const auto mode = NormalizeVsFilterCompatibilityMode(m_xy_int_opt[field]);
        m_xy_int_opt[field] = mode;
        apply(&CSubtitleInputPin::m_vsfilter_compatibility_mode, &CRenderedTextSubtitle::SetVsFilterCompatibilityMode, mode);
        break;
    }
    case INT_LIBASS_HINTING_MODE:
    case DOUBLE_LIBASS_FONT_SCALE:
    case DOUBLE_LIBASS_LINE_SPACING:
    case DOUBLE_LIBASS_LINE_POSITION:
    case INT_LIBASS_SHAPER:
    case INT_LIBASS_STYLE_OVERRIDE:
    case BOOL_LIBASS_SCALE_SIGNS:
    case BOOL_LIBASS_JUSTIFY:
    case STRING_LIBASS_STYLE_OVERRIDES:
    case STRING_LIBASS_STYLES_FILE:
    case STRING_LIBASS_FONTS_DIR:
    case BOOL_LIBASS_USE_EMBEDDED_FONTS:
    case DOUBLE_LIBASS_PRUNE_DELAY:
    case INT_LIBASS_GLYPH_CACHE_LIMIT:
    case INT_LIBASS_BITMAP_CACHE_MAX_SIZE:
        apply(&CSubtitleInputPin::m_libass_options, &CRenderedTextSubtitle::SetLibassRenderOptions, NormalizeLibassOptionsInPlace());
        break;
    default:
        return false;
    }
    return true;
}
