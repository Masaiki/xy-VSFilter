#include "stdafx.h"
#include "SubtitleStreams.h"
#include "DirectVobSub.h"
#include "../../../subtitles/SubtitleInputPin.h"
#include "../../../subtitles/VobSubFile.h"
#include "../../../subtitles/XSUBSubtitle.h"
#include "../../../dsutil/DSUtil.h"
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

bool SubtitleStreams::UsesMediaTime() const
{
    if (!m_current) return false;
    if (!m_current->path.IsEmpty() || dynamic_cast<CXSUBSubtitle*>(Current())) return true;
    // The input pin puts every WebVTT cue on the media clock.
    const auto* text = Text();
    return text && text->m_textFormat == SubtitleTextFormat::WebVTT;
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

static void AppendAssStyleOverrides(const STSStyle *before, const STSStyle *after, const wchar_t *name, std::vector<CStringA> &styles_overrides) {
    if (!after) return;
    CStringA prefix;
    if (name) {
        prefix = UTF16To8(name);
        prefix.AppendChar('.');
    }
    else prefix = "";
    const char *prefix_cstr = prefix.GetString();
    if (!before || before->fontName != after->fontName) {
        CStringA tmp;
        CStringA font_name_utf8 = UTF16To8(after->fontName);
        tmp.Format("%sFontName=%s", prefix_cstr, font_name_utf8.GetString());
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->colors[0] != after->colors[0] || before->alpha[0] != after->alpha[0]) {
        CStringA tmp;
        tmp.Format("%sPrimaryColour=&H%8X", prefix_cstr, (after->alpha[0] << 24) | after->colors[0]);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->colors[1] != after->colors[1] || before->alpha[1] != after->alpha[1]) {
        CStringA tmp;
        tmp.Format("%sSecondaryColour=&H%8X", prefix_cstr, (after->alpha[1] << 24) | after->colors[1]);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->colors[2] != after->colors[2] || before->alpha[2] != after->alpha[2]) {
        CStringA tmp;
        tmp.Format("%sOutlineColour=&H%8X", prefix_cstr, (after->alpha[2] << 24) | after->colors[2]);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->colors[3] != after->colors[3] || before->alpha[3] != after->alpha[3]) {
        CStringA tmp;
        tmp.Format("%sBackColour=&H%8X", prefix_cstr, (after->alpha[3] << 24) | after->colors[3]);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fontSize != after->fontSize) {
        CStringA tmp;
        tmp.Format("%sFontSize=%f", prefix_cstr, after->fontSize);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fontWeight != after->fontWeight) {
        CStringA tmp;
        tmp.Format("%sBold=%d", prefix_cstr, after->fontWeight);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fItalic != after->fItalic) {
        CStringA tmp;
        tmp.Format("%sItalic=%d", prefix_cstr, after->fItalic ? 1 : 0);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fUnderline != after->fUnderline) {
        CStringA tmp;
        tmp.Format("%sUnderline=%d", prefix_cstr, after->fUnderline ? 1 : 0);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fStrikeOut != after->fStrikeOut) {
        CStringA tmp;
        tmp.Format("%sStrikeOut=%d", prefix_cstr, after->fStrikeOut ? 1 : 0);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fontSpacing != after->fontSpacing) {
        CStringA tmp;
        tmp.Format("%sSpacing=%f", prefix_cstr, after->fontSpacing);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fontAngleZ != after->fontAngleZ) {
        CStringA tmp;
        tmp.Format("%sAngle=%f", prefix_cstr, after->fontAngleZ);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->borderStyle != after->borderStyle) {
        CStringA tmp;
        tmp.Format("%sBorderStyle=%d", prefix_cstr, after->borderStyle ? 3 : 1);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->scrAlignment != after->scrAlignment) {
        int Alignment = ((after->scrAlignment - 1) % 3) + 1;  // horizontal alignment
        if (after->scrAlignment <= 3)
            Alignment |= VALIGN_SUB;
        else if (after->scrAlignment <= 6)
            Alignment |= VALIGN_CENTER;
        else
            Alignment |= VALIGN_TOP;
        CStringA tmp;
        tmp.Format("%sAlignment=%d", prefix_cstr, Alignment);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->marginRect != after->marginRect) {
        const CRect &r = after->marginRect.get();
        CStringA tmp1, tmp2, tmp3;
        tmp1.Format("%sMarginL=%ld", prefix_cstr, r.left);
        tmp2.Format("%sMarginR=%ld", prefix_cstr, r.right);
        tmp3.Format("%sMarginV=%ld", prefix_cstr, r.bottom); // may not equal to r.top
        styles_overrides.push_back(std::move(tmp1));
        styles_overrides.push_back(std::move(tmp2));
        styles_overrides.push_back(std::move(tmp3));
    }
    if (!before || before->charSet != after->charSet) {
        CStringA tmp;
        tmp.Format("%sEncoding=%d", prefix_cstr, after->charSet);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fontScaleX != after->fontScaleX) {
        CStringA tmp;
        tmp.Format("%sScaleX=%f", prefix_cstr, after->fontScaleX / 100.0);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fontScaleY != after->fontScaleY) {
        CStringA tmp;
        tmp.Format("%sScaleY=%f", prefix_cstr, after->fontScaleY / 100.0);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->outlineWidthX != after->outlineWidthX) {
        CStringA tmp;
        tmp.Format("%sOutline=%f", prefix_cstr, after->outlineWidthX); // equal to outlineWidthY
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->shadowDepthX != after->shadowDepthX) {
        CStringA tmp;
        tmp.Format("%sShadow=%f", prefix_cstr, after->shadowDepthX); // equal to shadowDepthY
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fGaussianBlur != after->fGaussianBlur) {
        CStringA tmp;
        tmp.Format("%sBlur=%f", prefix_cstr, after->fGaussianBlur); // maybe not equal to fBlur
        styles_overrides.push_back(std::move(tmp));
    }
}

void DirectVobSubImpl::UpdateAssStyleOverrides(CRenderedTextSubtitle& text, const STSStyle& defaultStyle, bool forceDefault)
{
    if (!text.HasAssSource()) return;

    // Reapply every edit after a track rebuild or a force-default toggle.
    std::vector<CStringA> overrides;
    if (forceDefault) {
        AppendAssStyleOverrides(nullptr, &defaultStyle, nullptr, overrides);
    } else {
        for (const auto& original : text.m_original_styles) {
            STSStyle* current;
            if (text.m_styles.Lookup(original.first, current))
                AppendAssStyleOverrides(&original.second, current, original.first, overrides);
        }
    }
    text.m_ass_context.SetExtraStyleOverrides(std::move(overrides));
}

HRESULT DirectVobSubImpl::ApplyStyleEdits(CRenderedTextSubtitle* text, const SubStyle* styles,
                                         int count)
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
        if (current == edited) continue;
        if (text->HasAssSource())
            text->m_original_styles.emplace(styles[i].name, current);
        current = edited;
        changed = true;
    }
    return changed ? OnOptionChanged(BIN2_CUR_STYLES) : S_OK;
}

void DirectVobSubImpl::ConfigureVobSub(CVobSubSettings& settings) const
{
    settings.SetPlacementOverride(m_xy_bool_opt[BOOL_OVERRIDE_PLACEMENT], m_xy_size_opt[SIZE_PLACEMENT_PERC]);
    // An IDX or embedded header can request forced captions itself. A live
    // option change explicitly updates every stream in UpdateRendererOption.
    if (m_xy_bool_opt[BOOL_VOBSUBSETTINGS_ONLY_SHOW_FORCED_SUBS]) settings.m_fOnlyShowForcedSubs = true;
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

// Apply only the changed setting to opened streams. Reapplying libass options
// would drop cached frames. Text pins also supply defaults for future connections.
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
    case BOOL_VOBSUBSETTINGS_ONLY_SHOW_FORCED_SUBS:
        for (const auto& source : streams.Sources()) {
            if (auto* vob = dynamic_cast<CVobSubSettings*>(source.stream.p))
                vob->m_fOnlyShowForcedSubs = m_xy_bool_opt[field];
        }
        break;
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
