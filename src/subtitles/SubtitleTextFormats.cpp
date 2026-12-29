/*
 * Copyright (C) 2021-2026 see Authors.txt
 *
 * WebVTT/LRC/TTML import helpers. WebVTT behavior is based in part on
 * MPC-BE's GPLv3 subtitle parser (https://github.com/Aleksoid1978/MPC-BE).
 */

#include "stdafx.h"
#include "SubtitleTextFormats.h"

#include "STS.h"
#include "TextFile.h"

#include <msxml.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cwctype>
#include <limits>
#include <regex>
#include <vector>

namespace
{
const std::map<std::wstring, WebVTTCueStyle> kDefaultVTTStyles = {
    {L".white",    {L"ffffff", L""}}, {L".lime",       {L"00ff00", L""}},
    {L".cyan",     {L"00ffff", L""}}, {L".red",        {L"ff0000", L""}},
    {L".yellow",   {L"ffff00", L""}}, {L".magenta",    {L"ff00ff", L""}},
    {L".blue",     {L"0000ff", L""}}, {L".black",      {L"000000", L""}},
    {L".bg_white", {L"", L"ffffff"}}, {L".bg_lime",    {L"", L"00ff00"}},
    {L".bg_cyan",  {L"", L"00ffff"}}, {L".bg_red",     {L"", L"ff0000"}},
    {L".bg_yellow",{L"", L"ffff00"}}, {L".bg_magenta",{L"", L"ff00ff"}},
    {L".bg_blue",  {L"", L"0000ff"}}, {L".bg_black",   {L"", L"000000"}},
};

void TrimRight(CStringW& value)
{
    value.TrimRight(L" \t\r\n");
}

bool ParseUnsigned(const CStringW& text, unsigned long long& value)
{
    if (text.IsEmpty()) return false;
    value = 0;
    for (int i = 0; i < text.GetLength(); ++i) {
        if (text[i] < L'0' || text[i] > L'9') return false;
        const unsigned digit = text[i] - L'0';
        if (value > ((std::numeric_limits<unsigned long long>::max)() - digit) / 10) return false;
        value = value * 10 + digit;
    }
    return true;
}

bool CheckedMilliseconds(unsigned long long hours, unsigned long long minutes,
                         unsigned long long seconds, unsigned long long fraction,
                         unsigned fractionDigits, int& result)
{
    if (minutes >= 60 || seconds >= 60 || fractionDigits == 0 || fractionDigits > 3) return false;
    while (fractionDigits++ < 3) fraction *= 10;

    const unsigned long long limit = (std::numeric_limits<int>::max)();
    if (hours > limit / 3600000ULL) return false;
    unsigned long long total = hours * 3600000ULL;
    if (minutes > (limit - total) / 60000ULL) return false;
    total += minutes * 60000ULL;
    if (seconds > (limit - total) / 1000ULL) return false;
    total += seconds * 1000ULL;
    if (fraction > limit - total) return false;
    result = static_cast<int>(total + fraction);
    return true;
}

// Keep source text distinct from generated ASS overrides and line controls.
// Restore these characters only after the renderer has parsed the markup.
CStringW EscapeLiteral(CStringW text)
{
    text.Replace(L"&", L"&amp;");
    text.Replace(L"{", L"&#123;");
    text.Replace(L"<", L"&lt;");
    text.Replace(L"\\", L"&#92;");
    return text;
}

bool AppendNumericReference(const CStringW& name, CStringW& result)
{
    if (name.GetLength() < 2 || name[0] != L'#') return false;
    const bool hex = name[1] == L'x' || name[1] == L'X';
    const WCHAR* digits = name.GetString() + (hex ? 2 : 1);
    const size_t length = wcsspn(digits, hex ? L"0123456789abcdefABCDEF" : L"0123456789");
    if (!length || digits[length]) return false;
    unsigned long code = wcstoul(digits, nullptr, hex ? 16 : 10);
    if (!code || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff)) return false;
    if (code > 0xffff) {
        code -= 0x10000;
        result += static_cast<WCHAR>(0xd800 + (code >> 10));
        code = 0xdc00 + (code & 0x3ff);
    }
    result += static_cast<WCHAR>(code);
    return true;
}

CStringW DecodeVTTEntities(const CStringW& text)
{
    CStringW result;
    for (int i = 0; i < text.GetLength();) {
        if (text[i] != L'&') {
            result += text[i++];
            continue;
        }
        const int start = i++;
        while (i < text.GetLength() && (iswalnum(text[i]) || text[i] == L'#')) ++i;
        if (i == text.GetLength() || text[i] != L';') {
            result += text.Mid(start, i - start);
            continue;
        }
        const CStringW name = text.Mid(start + 1, i - start - 1);
        ++i;
        if (name == L"lt") result += L'<';
        else if (name == L"gt") result += L'>';
        else if (name == L"amp") result += L'&';
        else if (name == L"quot") result += L'"';
        else if (name == L"apos") result += L'\'';
        else if (name == L"nbsp") result += L'\x00a0';
        else if (name == L"lrm" || name == L"rlm") continue;
        else if (!AppendNumericReference(name, result)) result += text.Mid(start, i - start);
    }
    CStringW escaped = EscapeLiteral(result);
    escaped.Replace(L"\x00a0", L"\\h");
    return escaped;
}

bool ParseCssColor(CStringW value, std::wstring& result)
{
    value.Trim();
    value.MakeLower();
    static const std::map<std::wstring, unsigned> names = {
        {L"black", 0x000000}, {L"silver", 0xc0c0c0}, {L"gray", 0x808080},
        {L"white", 0xffffff}, {L"maroon", 0x800000}, {L"red", 0xff0000},
        {L"purple", 0x800080}, {L"fuchsia", 0xff00ff}, {L"green", 0x008000},
        {L"lime", 0x00ff00}, {L"olive", 0x808000}, {L"yellow", 0xffff00},
        {L"navy", 0x000080}, {L"blue", 0x0000ff}, {L"teal", 0x008080},
        {L"aqua", 0x00ffff}, {L"cyan", 0x00ffff}, {L"magenta", 0xff00ff},
    };

    unsigned color = 0;
    if (value.GetLength() == 4 && value[0] == L'#') {
        for (int i = 1; i < 4; ++i) if (!iswxdigit(value[i])) return false;
        const auto digit = [](wchar_t c) -> unsigned {
            return c <= L'9' ? c - L'0' : towlower(c) - L'a' + 10;
        };
        const unsigned r = digit(value[1]), g = digit(value[2]), b = digit(value[3]);
        color = (r * 17u << 16) | (g * 17u << 8) | b * 17u;
    } else if (value.GetLength() == 7 && value[0] == L'#') {
        for (int i = 1; i < 7; ++i) if (!iswxdigit(value[i])) return false;
        color = wcstoul(value.Mid(1), nullptr, 16);
    } else {
        std::wsmatch match;
        const std::wstring input(value);
        static const std::wregex rgb(LR"(rgb\s*\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\))", std::regex_constants::icase);
        if (std::regex_match(input, match, rgb)) {
            unsigned long long r = 0, g = 0, b = 0;
            if (!ParseUnsigned(match[1].str().c_str(), r) || !ParseUnsigned(match[2].str().c_str(), g)
                    || !ParseUnsigned(match[3].str().c_str(), b) || r > 255 || g > 255 || b > 255) return false;
            color = (static_cast<unsigned>(r) << 16) | (static_cast<unsigned>(g) << 8) | static_cast<unsigned>(b);
        } else {
            const auto it = names.find(std::wstring(value));
            if (it == names.end()) return false;
            color = it->second;
        }
    }

    wchar_t buffer[7] = {};
    swprintf_s(buffer, L"%06x", color);
    result = buffer;
    return true;
}

void ParseStyleDeclarations(const CStringW& declarations, WebVTTCueStyle& style)
{
    int pos = 0;
    while (pos >= 0 && pos < declarations.GetLength()) {
        CStringW declaration = declarations.Tokenize(L";", pos);
        const int colon = declaration.Find(L':');
        if (colon < 0) continue;
        CStringW property = declaration.Left(colon);
        CStringW value = declaration.Mid(colon + 1);
        property.Trim();
        property.MakeLower();
        std::wstring color;
        if (property == L"color" && ParseCssColor(value, color)) {
            style.foreground = color;
        } else if ((property == L"background" || property == L"background-color") && ParseCssColor(value, color)) {
            style.background = color;
        }
    }
}

CStringW AssColorTag(const std::wstring& rgb, bool background)
{
    if (rgb.size() != 6) return CStringW();
    CStringW tag;
    tag.Format(background ? L"{\\3c&H%c%c%c%c%c%c&}" : L"{\\c&H%c%c%c%c%c%c&}",
               rgb[4], rgb[5], rgb[2], rgb[3], rgb[0], rgb[1]);
    return tag;
}

void AppendVTTColor(CStringW& output, const WebVTTCueStyle& style)
{
    if (!style.foreground.empty()) output += AssColorTag(style.foreground, false);
    if (!style.background.empty()) output += AssColorTag(style.background, true);
}

struct VTTTagState
{
    CStringW name;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    WebVTTCueStyle colors;
};

class ScopedCOM
{
public:
    ScopedCOM() : m_hr(CoInitializeEx(NULL, COINIT_MULTITHREADED)) {}
    ~ScopedCOM() { if (SUCCEEDED(m_hr)) CoUninitialize(); }
    bool Ready() const { return SUCCEEDED(m_hr) || m_hr == RPC_E_CHANGED_MODE; }

private:
    HRESULT m_hr;
};

bool ParseLrcTimestamp(const CStringW& text, int& consumed, int& milliseconds)
{
    consumed = 0;
    if (text.GetLength() < 6 || text[0] != L'[') return false;
    const int close = text.Find(L']');
    if (close < 0) return false;
    CStringW time = text.Mid(1, close - 1);
    const int colon = time.Find(L':');
    if (colon <= 0 || time.Find(L':', colon + 1) >= 0) return false;
    CStringW minutePart = time.Left(colon);
    CStringW secondPart = time.Mid(colon + 1);
    const int dot = secondPart.Find(L'.');
    CStringW fractionPart;
    if (dot >= 0) {
        fractionPart = secondPart.Mid(dot + 1);
        secondPart = secondPart.Left(dot);
        if (fractionPart.IsEmpty() || fractionPart.GetLength() > 3) return false;
    }
    unsigned long long minutes = 0, seconds = 0, fraction = 0;
    if (!ParseUnsigned(minutePart, minutes) || !ParseUnsigned(secondPart, seconds) || seconds >= 60
            || (!fractionPart.IsEmpty() && !ParseUnsigned(fractionPart, fraction))) return false;
    unsigned digits = fractionPart.GetLength();
    if (!digits) digits = 3;
    if (!CheckedMilliseconds(minutes / 60, minutes % 60, seconds, fraction, digits, milliseconds)) return false;
    consumed = close + 1;
    return true;
}
}

void SubtitleTextFormats::RestoreLiteral(CStringW& text, SubtitleTextFormat format)
{
    if (format != SubtitleTextFormat::WebVTT && format != SubtitleTextFormat::TTML
            && format != SubtitleTextFormat::LRC) return;
    text.Replace(L"&#123;", L"{");
    text.Replace(L"&lt;", L"<");
    text.Replace(L"&#92;", L"\\");
    text.Replace(L"&amp;", L"&");
}

namespace
{
bool StartsWith(const CStringW& text, int pos, const wchar_t* token)
{
    const int length = static_cast<int>(wcslen(token));
    return pos >= 0 && pos + length <= text.GetLength()
        && wcsncmp(text.GetString() + pos, token, length) == 0;
}

// The next output character decides whether libass or the legacy renderer
// would consume a literal backslash as a control sequence.
bool BackslashStartsControl(const CStringW& text, int pos)
{
    if (pos >= text.GetLength()) return false;
    const WCHAR c = text[pos];
    if (c == L'&') return StartsWith(text, pos, L"&#123;");
    return c == L'{' || c == L'}' || c == L'N' || c == L'n' || c == L'h';
}
}

bool SubtitleTextFormats::EncodeAssLiteral(CStringW& text)
{
    const int length = text.GetLength();
    const int lastGt = text.ReverseFind(L'>');
    CStringW output;
    bool openLiteralBrace = false;
    for (int i = 0; i < length;) {
        const WCHAR c = text[i];
        if (c == L'{') {
            const int close = text.Find(L'}', i + 1);
            if (close >= 0) {
                if (openLiteralBrace) return false;
                output.Append(text.GetString() + i, close - i + 1);
                i = close + 1;
                continue;
            }
        }
        if (c == L'&') {
            if (StartsWith(text, i, L"&#123;")) {
                openLiteralBrace = true;
                output += L'{';
                i += 6;
                continue;
            }
            if (StartsWith(text, i, L"&#92;")) {
                if (BackslashStartsControl(text, i + 5)) return false;
                output += L'\\';
                i += 5;
                continue;
            }
            if (StartsWith(text, i, L"&lt;")) {
                const bool separate = lastGt > i;
                if (separate && openLiteralBrace) return false;
                output += L'<';
                if (separate) output += L"{}";
                i += 4;
                continue;
            }
            if (StartsWith(text, i, L"&amp;")) {
                output += L'&';
                i += 5;
                continue;
            }
        }
        if (c == L'\\' && i + 1 < length
                && (text[i + 1] == L'N' || text[i + 1] == L'n' || text[i + 1] == L'h')) {
            output.Append(text.GetString() + i, 2);
            i += 2;
            continue;
        }
        if (c == L'\\' && BackslashStartsControl(text, i + 1)) return false;
        if (c == L'}' && openLiteralBrace) return false;
        if (c == L'{') openLiteralBrace = true;
        output += c;
        ++i;
    }

    text = output;
    return true;
}

static const WebVTTCueStyle* FindCueStyle(const WebVTTContext& context, const std::wstring& key)
{
    const auto style = context.cueStyles.find(key);
    if (style != context.cueStyles.end()) return &style->second;
    const auto preset = kDefaultVTTStyles.find(key);
    return preset == kDefaultVTTStyles.end() ? nullptr : &preset->second;
}

static void ParseWebVTTStyleBlock(CStringW css, WebVTTContext& context)
{
    for (;;) {
        const int begin = css.Find(L"/*");
        if (begin < 0) break;
        const int end = css.Find(L"*/", begin + 2);
        css.Delete(begin, end < 0 ? css.GetLength() - begin : end + 2 - begin);
    }

    const std::wstring input(css);
    static const std::wregex rule(LR"(::cue(?:\(([^)]*)\))?\s*\{([^}]*)\})", std::regex_constants::icase);
    for (std::wsregex_iterator it(input.begin(), input.end(), rule), end; it != end; ++it) {
        CStringW selector((*it)[1].str().c_str());
        selector.Trim();
        const std::wstring key = selector.IsEmpty() ? L"::cue" : std::wstring(selector);
        WebVTTCueStyle style;
        if (const auto* old = FindCueStyle(context, key)) style = *old;
        ParseStyleDeclarations((*it)[2].str().c_str(), style);
        if (!style.foreground.empty() || !style.background.empty()) context.cueStyles[key] = style;
    }
}

bool SubtitleTextFormats::ParseWebVTTTimestamp(const CStringW& text, int& milliseconds)
{
    CStringW value(text);
    value.Trim();
    std::wsmatch match;
    const std::wstring input(value);
    static const std::wregex timestamp(LR"((?:(\d+):)?(\d{2}):(\d{2})\.(\d{3}))");
    if (!std::regex_match(input, match, timestamp)) return false;
    unsigned long long hours = 0, minutes = 0, seconds = 0, fraction = 0;
    if (match[1].matched && !ParseUnsigned(match[1].str().c_str(), hours)) return false;
    return ParseUnsigned(match[2].str().c_str(), minutes)
        && ParseUnsigned(match[3].str().c_str(), seconds)
        && ParseUnsigned(match[4].str().c_str(), fraction)
        && CheckedMilliseconds(hours, minutes, seconds, fraction, 3, milliseconds);
}

static CStringW ConvertWebVTTCue(const CStringW& source, const CStringW& settings,
                                 const WebVTTContext& context)
{
    CStringW converted;
    std::vector<VTTTagState> stack(1);
    const auto defaultStyle = context.cueStyles.find(L"::cue");
    if (defaultStyle != context.cueStyles.end()) {
        stack.back().colors = defaultStyle->second;
        AppendVTTColor(converted, stack.back().colors);
    }

    int cursor = 0;
    while (cursor < source.GetLength()) {
        const int open = source.Find(L'<', cursor);
        if (open < 0) {
            converted += DecodeVTTEntities(source.Mid(cursor));
            break;
        }
        converted += DecodeVTTEntities(source.Mid(cursor, open - cursor));
        const int close = source.Find(L'>', open + 1);
        if (close < 0) {
            converted += DecodeVTTEntities(source.Mid(open));
            break;
        }

        CStringW tag = source.Mid(open + 1, close - open - 1);
        tag.Trim();
        const bool closing = tag.Left(1) == L"/";
        if (closing) tag = tag.Mid(1);
        CStringW lower(tag);
        lower.MakeLower();
        const CStringW name = lower.SpanExcluding(L" .\t");

        if (closing) {
            for (size_t i = stack.size(); i > 1; --i) {
                if (stack[i - 1].name != name) continue;
                const VTTTagState before = stack.back();
                stack.resize(i - 1);
                const VTTTagState& state = stack.back();
                if (name == L"b" || before.bold != state.bold) converted += state.bold ? L"{\\b1}" : L"{\\b}";
                if (name == L"i" || before.italic != state.italic) converted += state.italic ? L"{\\i1}" : L"{\\i}";
                if (name == L"u" || before.underline != state.underline) converted += state.underline ? L"{\\u1}" : L"{\\u}";
                if (name == L"c" || before.colors.foreground != state.colors.foreground
                        || before.colors.background != state.colors.background) {
                    converted += L"{\\c}{\\3c}";
                    AppendVTTColor(converted, state.colors);
                }
                break;
            }
        } else if (name == L"b" || name == L"i" || name == L"u" || name == L"c") {
            VTTTagState state = stack.back();
            state.name = name;
            if (name == L"b") { state.bold = true; converted += L"{\\b1}"; }
            if (name == L"i") { state.italic = true; converted += L"{\\i1}"; }
            if (name == L"u") { state.underline = true; converted += L"{\\u1}"; }
            if (name == L"c") {
                int classPos = 1;
                while (classPos < tag.GetLength()) {
                    const int dot = tag.Find(L'.', classPos);
                    if (dot < 0) break;
                    int end = dot + 1;
                    while (end < tag.GetLength()
                            && (iswalnum(tag[end]) || tag[end] == L'_' || tag[end] == L'-')) ++end;
                    const std::wstring key(tag.Mid(dot, end - dot));
                    auto* found = FindCueStyle(context, L"c" + key);
                    if (!found) found = FindCueStyle(context, key);
                    if (found) {
                        if (!found->foreground.empty()) state.colors.foreground = found->foreground;
                        if (!found->background.empty()) state.colors.background = found->background;
                    }
                    classPos = end;
                }
            }
            const auto elementStyle = context.cueStyles.find(std::wstring(name));
            if (elementStyle != context.cueStyles.end()) {
                if (!elementStyle->second.foreground.empty()) state.colors.foreground = elementStyle->second.foreground;
                if (!elementStyle->second.background.empty()) state.colors.background = elementStyle->second.background;
            }
            AppendVTTColor(converted, state.colors);
            stack.push_back(state);
        }
        cursor = close + 1;
    }

    CStringW cueSettings(settings);
    cueSettings.MakeLower();
    std::wsmatch match;
    const std::wstring settingText(cueSettings);
    static const std::wregex alignment(LR"((?:^|\s)align:(start|left|center|middle|end|right)(?:\s|$))");
    if (std::regex_search(settingText, match, alignment)) {
        const std::wstring align = match[1];
        converted = (align == L"start" || align == L"left" ? L"{\\an1}"
                   : align == L"end" || align == L"right" ? L"{\\an3}" : L"{\\an2}") + converted;
    }
    return converted;
}

bool SubtitleTextFormats::IsWebVTTHeader(const CStringW& line)
{
    return line.Left(6) == L"WEBVTT" && (line.GetLength() == 6 || iswspace(line[6]));
}

static bool IsCueSettings(const CStringW& line)
{
    int pos = 0;
    while (pos >= 0 && pos < line.GetLength()) {
        const CStringW token = line.Tokenize(L" \t", pos);
        const int colon = token.Find(L':');
        if (colon <= 0 || colon + 1 == token.GetLength()) return false;
        const CStringW name = token.Left(colon);
        if (name != L"align" && name != L"position" && name != L"line"
                && name != L"size" && name != L"vertical" && name != L"region") return false;
    }
    return !line.IsEmpty();
}

static bool ParseWebVTTTiming(const CStringW& timing, int& start, int& end, CStringW& settings)
{
    const int arrow = timing.Find(L"-->");
    if (arrow < 0) return false;
    CStringW startText = timing.Left(arrow);
    CStringW rest = timing.Mid(arrow + 3);
    startText.Trim();
    rest.TrimLeft();
    int split = 0;
    while (split < rest.GetLength() && !iswspace(rest[split])) ++split;
    const CStringW endText = rest.Left(split);
    settings = rest.Mid(split);
    settings.Trim();

    return SubtitleTextFormats::ParseWebVTTTimestamp(startText, start)
        && SubtitleTextFormats::ParseWebVTTTimestamp(endText, end) && start < end;
}

static std::vector<WebVTTCue> ParseWebVTTBlocks(const std::vector<CStringW>& lines, WebVTTContext& context,
                                                size_t i = 0)
{
    std::vector<WebVTTCue> cues;
    while (i < lines.size()) {
        while (i < lines.size() && lines[i].IsEmpty()) ++i;
        if (i >= lines.size()) break;

        // Block keywords are case-sensitive. "Note 1" is a valid cue ID.
        const CStringW& label = lines[i];
        const bool style = label == L"STYLE" || label == L"STYLE:";
        const bool note = label.Left(4) == L"NOTE" && (label.GetLength() == 4 || iswspace(label[4]));
        if (style || note || label == L"REGION") {
            CStringW css;
            for (++i; i < lines.size() && !lines[i].IsEmpty(); ++i) {
                if (style) {
                    css += lines[i];
                    css += L"\n";
                }
            }
            if (style && cues.empty()) ParseWebVTTStyleBlock(css, context);
            continue;
        }

        size_t timingLine = i;
        if (lines[timingLine].Find(L"-->") < 0) {
            if (++timingLine >= lines.size() || lines[timingLine].Find(L"-->") < 0) {
                while (i < lines.size() && !lines[i].IsEmpty()) ++i;
                continue;
            }
        }

        i = timingLine + 1;
        CStringW cue;
        while (i < lines.size() && !lines[i].IsEmpty()) {
            if (!cue.IsEmpty()) cue += L"\n";
            cue += lines[i++];
        }

        int start = 0, end = 0;
        CStringW settings;
        if (!ParseWebVTTTiming(lines[timingLine], start, end, settings)) {
            XY_LOG_WARN(L"Skipping malformed WebVTT cue timing: " << lines[timingLine].GetString());
            continue;
        }
        if (!cue.IsEmpty()) cues.push_back({ConvertWebVTTCue(cue, settings, context), start, end});
    }
    return cues;
}

std::vector<WebVTTCue> SubtitleTextFormats::ParseWebVTTSample(CStringW source, WebVTTContext& context)
{
    source.Replace(L"\r\n", L"\n");
    source.Replace(L"\r", L"\n");
    std::vector<CStringW> lines;
    int pos = 0;
    while (pos < source.GetLength()) {
        int next = source.Find(L'\n', pos);
        if (next < 0) next = source.GetLength();
        CStringW line = source.Mid(pos, next - pos);
        TrimRight(line);
        lines.push_back(line);
        pos = next + 1;
    }
    if (lines.empty()) return {};
    if (IsWebVTTHeader(lines.front())) return ParseWebVTTBlocks(lines, context, 1);
    for (const auto& line : lines) {
        int start, end;
        CStringW settings;
        if (ParseWebVTTTiming(line, start, end, settings)) return ParseWebVTTBlocks(lines, context);
    }

    // WebM keeps two line terminators even when both ID and settings are empty.
    // Decide which fields are present before trimming or interpreting the text.
    int offset = 0;
    CStringW settings;
    if (lines.size() >= 3 && (lines[1].IsEmpty() || IsCueSettings(lines[1]))) {
        settings = lines[1];
        const int firstBreak = source.Find(L'\n');
        offset = source.Find(L'\n', firstBreak + 1) + 1;
    } else if (lines.size() >= 2 && IsCueSettings(lines[0])) {
        settings = lines[0];
        offset = source.Find(L'\n') + 1;
    } else if (lines[0] == L"STYLE" || lines[0] == L"STYLE:" || lines[0] == L"REGION") {
        return ParseWebVTTBlocks(lines, context);
    }

    CStringW text = source.Mid(offset);
    text.Trim();
    if (text.IsEmpty()) return {};
    return {{ConvertWebVTTCue(text, settings, context), -1, -1}};
}

bool SubtitleTextFormats::OpenWebVTT(CTextFile* file, CSimpleTextSubtitle& ret, int)
{
    CStringW line;
    if (!file->ReadString(line) || !IsWebVTTHeader(line)) return false;
    std::vector<CStringW> lines;
    while (file->ReadString(line)) {
        TrimRight(line);
        lines.push_back(line);
    }
    for (const auto& cue : ParseWebVTTBlocks(lines, ret.m_webVTTContext)) {
        ret.Add(cue.text, true, cue.start, cue.end);
    }
    // Header-only codec private data is valid for a streaming WebVTT track.
    return true;
}

bool SubtitleTextFormats::OpenLRC(CTextFile* file, CSimpleTextSubtitle& ret, int charSet)
{
    struct Line
    {
        CStringW text;
        int start;
    };
    std::vector<Line> parsed;
    CStringW line;
    while (file->ReadString(line)) {
        line.Trim();
        if (line.IsEmpty()) continue;

        CStringW remaining(line);
        std::vector<int> times;
        for (;;) {
            int consumed = 0, milliseconds = 0;
            if (!ParseLrcTimestamp(remaining, consumed, milliseconds)) break;
            times.push_back(milliseconds);
            remaining = remaining.Mid(consumed);
        }
        if (times.empty()) continue; // Includes [ar:], [ti:] and ignored [offset:] metadata.
        // A multibyte trail byte can look like a backslash or brace.
        if (!file->IsUnicode()) remaining = DecodeLegacyText(remaining, charSet);
        // Enhanced LRC embeds word times. Keep the complete line for non-karaoke playback.
        static const std::wregex wordTime(LR"(<\d+:[0-5]\d(?:\.\d{1,3})?>)");
        if (remaining.Find(L'<') >= 0) {
            remaining = std::regex_replace(std::wstring(remaining), wordTime, L"").c_str();
        }
        remaining.Trim();
        remaining = EscapeLiteral(remaining);
        for (const int time : times) parsed.push_back({remaining, time});
    }
    if (parsed.empty()) return false;
    if (!file->IsUnicode()) ret.m_defaultStyle.charSet = charSet;

    std::stable_sort(parsed.begin(), parsed.end(), [](const Line& a, const Line& b) {
        return a.start < b.start;
    });
    for (size_t i = 0; i < parsed.size();) {
        size_t next = i + 1;
        while (next < parsed.size() && parsed[next].start == parsed[i].start) ++next;
        const int end = next < parsed.size() ? parsed[next].start
            : parsed[i].start <= (std::numeric_limits<int>::max)() - 10000
                ? parsed[i].start + 10000 : (std::numeric_limits<int>::max)();
        for (size_t j = i; j < next; ++j) {
            if (!parsed[j].text.IsEmpty() && parsed[j].start < end) {
                ret.Add(parsed[j].text, true, parsed[j].start, end);
            }
        }
        i = next;
    }
    return true;
}

namespace
{
CStringW XmlLocalName(IXMLDOMNode* node)
{
    CComBSTR name;
    if (!node || FAILED(node->get_nodeName(&name)) || !name) return CStringW();
    CStringW result(name);
    const int colon = result.Find(L':');
    if (colon >= 0) result = result.Mid(colon + 1);
    result.MakeLower();
    return result;
}

CStringW XmlAttribute(IXMLDOMNode* node, LPCWSTR localName)
{
    CStringW wanted(localName);
    wanted.MakeLower();
    CComPtr<IXMLDOMNamedNodeMap> attributes;
    if (!node || FAILED(node->get_attributes(&attributes)) || !attributes) return CStringW();
    long count = 0;
    attributes->get_length(&count);
    for (long i = 0; i < count; ++i) {
        CComPtr<IXMLDOMNode> attribute;
        if (FAILED(attributes->get_item(i, &attribute)) || XmlLocalName(attribute) != wanted) continue;
        CComVariant value;
        if (SUCCEEDED(attribute->get_nodeValue(&value))
                && SUCCEEDED(value.ChangeType(VT_BSTR)) && value.bstrVal) return CStringW(value.bstrVal);
    }
    return CStringW();
}

struct TTMLParagraph
{
    CStringW text;
    bool pendingSpace = false;

    void Append(const WCHAR* value, bool preserve)
    {
        for (; *value; ++value) {
            if (!preserve && (*value == L' ' || *value == L'\n' || *value == L'\r' || *value == L'\t')) {
                pendingSpace = !text.IsEmpty() && text[text.GetLength() - 1] != L'\n';
                continue;
            }
            if (pendingSpace) text += L' ';
            pendingSpace = false;
            text += *value;
        }
    }

    CStringW SubtitleText() const
    {
        // Default XML whitespace has already collapsed. Encode explicit breaks
        // and preserved edge spaces before STS trims the paragraph.
        CStringW result;
        for (int i = 0; i < text.GetLength();) {
            if (text[i] == L'\n') {
                result += L"\\N";
                ++i;
                continue;
            }
            if (text[i] != L' ') {
                result += text[i++];
                continue;
            }
            const int start = i;
            while (i < text.GetLength() && text[i] == L' ') ++i;
            if (!start || text[start - 1] == L'\n' || i == text.GetLength() || text[i] == L'\n') {
                for (int j = start; j < i; ++j) result += L"\\h";
            } else {
                result += text.Mid(start, i - start);
            }
        }
        return result;
    }
};

bool IsTTMLMetadata(IXMLDOMNode* node)
{
    const CStringW name = XmlLocalName(node);
    return name == L"metadata" || name == L"desc" || name == L"title" || name == L"copyright";
}

void ExtractTTMLText(IXMLDOMNode* node, TTMLParagraph& output, bool preserve)
{
    if (!node || IsTTMLMetadata(node)) return;
    DOMNodeType type = NODE_INVALID;
    node->get_nodeType(&type);
    if (type == NODE_TEXT || type == NODE_CDATA_SECTION) {
        CComVariant value;
        if (SUCCEEDED(node->get_nodeValue(&value))
                && SUCCEEDED(value.ChangeType(VT_BSTR)) && value.bstrVal) output.Append(EscapeLiteral(value.bstrVal), preserve);
        return;
    }
    if (XmlLocalName(node) == L"br") {
        output.pendingSpace = false;
        output.text += L"\n";
        return;
    }
    const CStringW space = XmlAttribute(node, L"space");
    if (!space.IsEmpty()) preserve = space == L"preserve";
    CComPtr<IXMLDOMNodeList> children;
    if (FAILED(node->get_childNodes(&children)) || !children) return;
    long count = 0;
    children->get_length(&count);
    for (long i = 0; i < count; ++i) {
        CComPtr<IXMLDOMNode> child;
        if (SUCCEEDED(children->get_item(i, &child))) ExtractTTMLText(child, output, preserve);
    }
}

void CollectTTMLParagraphs(IXMLDOMNode* node, std::vector<CComPtr<IXMLDOMNode>>& paragraphs)
{
    if (!node || IsTTMLMetadata(node)) return;
    if (XmlLocalName(node) == L"p") paragraphs.push_back(node);
    CComPtr<IXMLDOMNodeList> children;
    if (FAILED(node->get_childNodes(&children)) || !children) return;
    long count = 0;
    children->get_length(&count);
    for (long i = 0; i < count; ++i) {
        CComPtr<IXMLDOMNode> child;
        if (SUCCEEDED(children->get_item(i, &child))) CollectTTMLParagraphs(child, paragraphs);
    }
}

bool ReadTTMLParagraphContext(IXMLDOMNode* node, bool& preserve)
{
    CComPtr<IXMLDOMNode> current = node;
    CStringW space;
    while (current) {
        CComPtr<IXMLDOMNode> parent;
        if (FAILED(current->get_parentNode(&parent)) || !parent) break;
        if (space.IsEmpty()) space = XmlAttribute(parent, L"space");
        const CStringW name = XmlLocalName(parent);
        if ((name == L"body" || name == L"div" || name == L"span")
                && (!XmlAttribute(parent, L"begin").IsEmpty() || !XmlAttribute(parent, L"end").IsEmpty()
                    || !XmlAttribute(parent, L"dur").IsEmpty() || !XmlAttribute(parent, L"timeContainer").IsEmpty())) return false;
        current = parent;
    }
    preserve = space == L"preserve";
    return true;
}

bool HasTimedTTMLDescendant(IXMLDOMNode* node)
{
    CComPtr<IXMLDOMNodeList> children;
    if (!node || FAILED(node->get_childNodes(&children)) || !children) return false;
    long count = 0;
    children->get_length(&count);
    for (long i = 0; i < count; ++i) {
        CComPtr<IXMLDOMNode> child;
        if (FAILED(children->get_item(i, &child)) || !child || IsTTMLMetadata(child)) continue;
        if (!XmlAttribute(child, L"begin").IsEmpty() || !XmlAttribute(child, L"end").IsEmpty()
                || !XmlAttribute(child, L"dur").IsEmpty() || !XmlAttribute(child, L"timeContainer").IsEmpty()
                || HasTimedTTMLDescendant(child)) return true;
    }
    return false;
}

bool ParseDecimal(const CStringW& number, long double& value)
{
    if (number.IsEmpty()) return false;
    static const std::wregex decimal(LR"(\d+(?:\.\d+)?)");
    if (!std::regex_match(std::wstring(number), decimal)) return false;
    wchar_t* end = nullptr;
    errno = 0;
    value = wcstold(number, &end);
    return end == number.GetString() + number.GetLength() && errno != ERANGE && std::isfinite(value) && value >= 0;
}

struct TTMLRates
{
    long double frame = 30;
    long double subFrame = 1;
    long double tick = 1;
};

bool ReadTTMLRates(IXMLDOMNode* root, TTMLRates& rates)
{
    const CStringW frame = XmlAttribute(root, L"frameRate");
    const CStringW subFrame = XmlAttribute(root, L"subFrameRate");
    const CStringW tick = XmlAttribute(root, L"tickRate");
    const CStringW multiplier = XmlAttribute(root, L"frameRateMultiplier");
    if (!frame.IsEmpty() && (!ParseDecimal(frame, rates.frame) || rates.frame <= 0)) return false;
    if (!subFrame.IsEmpty() && (!ParseDecimal(subFrame, rates.subFrame) || rates.subFrame <= 0)) return false;
    if (!multiplier.IsEmpty()) {
        static const std::wregex ratio(LR"(\s*(\d+)\s+(\d+)\s*)");
        std::wsmatch match;
        const std::wstring input(multiplier);
        unsigned long long numerator, denominator;
        if (!std::regex_match(input, match, ratio)
                || !ParseUnsigned(match[1].str().c_str(), numerator) || !numerator
                || !ParseUnsigned(match[2].str().c_str(), denominator) || !denominator) return false;
        rates.frame = rates.frame * numerator / denominator;
    }
    if (!tick.IsEmpty()) {
        if (!ParseDecimal(tick, rates.tick) || rates.tick <= 0) return false;
    } else if (!frame.IsEmpty()) {
        rates.tick = rates.frame * rates.subFrame;
    }
    return std::isfinite(rates.frame) && std::isfinite(rates.tick);
}

bool TTMLTimeToMilliseconds(CStringW value, const TTMLRates& rates, int& milliseconds)
{
    value.Trim();
    value.MakeLower();
    long double seconds = 0;
    if (value.Find(L':') < 0) {
        const bool ms = value.Right(2) == L"ms";
        const CStringW unit = value.Right(ms ? 2 : 1);
        if (!ParseDecimal(value.Left(value.GetLength() - unit.GetLength()), seconds)) return false;
        if (ms) seconds /= 1000;
        else if (unit == L"h") seconds *= 3600;
        else if (unit == L"m") seconds *= 60;
        else if (unit == L"f") seconds /= rates.frame;
        else if (unit == L"t") seconds /= rates.tick;
        else if (unit != L"s") return false;
    } else {
        static const std::wregex clockTime(LR"((\d+):(\d{2}):(\d{2}(?:\.\d+)?))");
        static const std::wregex frameTime(LR"((\d+):(\d{2}):(\d{2}):(\d{2,})(?:\.(\d+))?)");
        const std::wstring input(value);
        std::wsmatch match;
        if (!std::regex_match(input, match, clockTime) && !std::regex_match(input, match, frameTime)) return false;
        unsigned long long hours, minutes;
        if (!ParseUnsigned(match[1].str().c_str(), hours)
                || !ParseUnsigned(match[2].str().c_str(), minutes) || minutes >= 60
                || !ParseDecimal(match[3].str().c_str(), seconds) || seconds >= 60) return false;
        seconds += hours * 3600.0L + minutes * 60.0L;
        if (match[4].matched) {
            unsigned long long frames, subFrames = 0;
            if (!ParseUnsigned(match[4].str().c_str(), frames) || frames >= std::ceil(rates.frame)
                    || (match[5].matched && (!ParseUnsigned(match[5].str().c_str(), subFrames)
                        || subFrames >= rates.subFrame))) return false;
            seconds += (frames + subFrames / rates.subFrame) / rates.frame;
        }
    }
    const long double millis = seconds * 1000.0L;
    if (!std::isfinite(millis) || millis < 0 || millis > (std::numeric_limits<int>::max)()) return false;
    milliseconds = static_cast<int>(millis + 0.5L);
    return true;
}
}

bool SubtitleTextFormats::OpenTTML(CTextFile* file, CSimpleTextSubtitle& ret, int)
{
    CStringW xml, line;
    while (file->ReadString(line)) {
        if (xml.IsEmpty()) {
            line.TrimLeft();
            if (line.IsEmpty()) continue;
            if (line[0] != L'<') return false;
        }
        xml += line;
        xml += L"\n";
    }
    if (xml.IsEmpty() || xml.Find(L"<!DOCTYPE") >= 0 || xml.Find(L"<!ENTITY") >= 0) return false;

    ScopedCOM com;
    if (!com.Ready()) return false;
    CComPtr<IXMLDOMDocument> document;
    VARIANT_BOOL loaded = VARIANT_FALSE;
    if (FAILED(document.CoCreateInstance(CLSID_DOMDocument))
            || FAILED(document->put_async(VARIANT_FALSE))
            || FAILED(document->put_preserveWhiteSpace(VARIANT_TRUE))
            || FAILED(document->put_validateOnParse(VARIANT_FALSE))
            || FAILED(document->put_resolveExternals(VARIANT_FALSE))
            || FAILED(document->loadXML(CComBSTR(xml), &loaded)) || loaded != VARIANT_TRUE) {
        XY_LOG_WARN("Unable to parse TTML XML document");
        return false;
    }

    CComPtr<IXMLDOMElement> root;
    if (FAILED(document->get_documentElement(&root)) || !root || XmlLocalName(root) != L"tt") return false;

    TTMLRates rates;
    if (!ReadTTMLRates(root, rates)) return false;

    CComPtr<IXMLDOMNode> body;
    CComPtr<IXMLDOMNodeList> rootChildren;
    if (SUCCEEDED(root->get_childNodes(&rootChildren)) && rootChildren) {
        long childCount = 0;
        rootChildren->get_length(&childCount);
        for (long i = 0; i < childCount && !body; ++i) {
            CComPtr<IXMLDOMNode> child;
            if (SUCCEEDED(rootChildren->get_item(i, &child)) && XmlLocalName(child) == L"body") body = child;
        }
    }
    if (!body) return true;

    std::vector<CComPtr<IXMLDOMNode>> paragraphs;
    CollectTTMLParagraphs(body, paragraphs);
    for (size_t i = 0; i < paragraphs.size(); ++i) {
        CComPtr<IXMLDOMNode> paragraph = paragraphs[i];
        bool preserve = false;
        if (!ReadTTMLParagraphContext(paragraph, preserve) || HasTimedTTMLDescendant(paragraph)) {
            XY_LOG_WARN(L"Skipping TTML paragraph with unsupported nested timing at index " << i);
            continue;
        }
        const CStringW beginText = XmlAttribute(paragraph, L"begin");
        const CStringW endText = XmlAttribute(paragraph, L"end");
        const CStringW durationText = XmlAttribute(paragraph, L"dur");
        int begin = 0, end = 0, duration = 0;
        if (beginText.IsEmpty() || !TTMLTimeToMilliseconds(beginText, rates, begin)
                || (!endText.IsEmpty() && !TTMLTimeToMilliseconds(endText, rates, end))
                || (endText.IsEmpty() && durationText.IsEmpty())
                || (!durationText.IsEmpty() && !TTMLTimeToMilliseconds(durationText, rates, duration))) {
            XY_LOG_WARN(L"Skipping TTML paragraph with unsupported or invalid timing at index " << i);
            continue;
        }
        if (!durationText.IsEmpty()) {
            const long long durationEnd = static_cast<long long>(begin) + duration;
            if (endText.IsEmpty() && durationEnd > INT_MAX) continue;
            if (endText.IsEmpty() || durationEnd < end) end = static_cast<int>(durationEnd);
        }
        if (begin >= end) {
            XY_LOG_WARN(L"Skipping TTML paragraph with non-positive duration at index " << i);
            continue;
        }
        TTMLParagraph output;
        ExtractTTMLText(paragraph, output, preserve);
        if (!output.text.IsEmpty()) ret.Add(output.SubtitleText(), true, begin, end);
    }
    return true;
}
