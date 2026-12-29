/*
 * Copyright (C) 2021-2026 see Authors.txt
 *
 * WebVTT/LRC/TTML import helpers. WebVTT behavior is based in part on
 * MPC-BE's GPLv3 subtitle parser (https://github.com/Aleksoid1978/MPC-BE).
 */

#pragma once

#include <afxstr.h>
#include <map>
#include <string>
#include <vector>

class CTextFile;
class CSimpleTextSubtitle;

enum class SubtitleTextFormat
{
    Unknown,
    SubStationAlpha,
    WebVTT,
    LRC,
    TTML,
    Other,
};

struct WebVTTCueStyle
{
    std::wstring foreground;
    std::wstring background;
};

struct WebVTTContext
{
    std::map<std::wstring, WebVTTCueStyle> cueStyles;
};

struct WebVTTCue
{
    CStringW text;
    int start;
    int end;
};

namespace SubtitleTextFormats
{
    CStringW DecodeLegacyText(CStringW str, DWORD charSet);
    void RestoreLiteral(CStringW& text, SubtitleTextFormat format);
    bool EncodeAssLiteral(CStringW& text);
    bool OpenWebVTT(CTextFile* file, CSimpleTextSubtitle& ret, int CharSet);
    bool OpenLRC(CTextFile* file, CSimpleTextSubtitle& ret, int CharSet);
    bool OpenTTML(CTextFile* file, CSimpleTextSubtitle& ret, int CharSet);

    bool IsWebVTTHeader(const CStringW& line);
    std::vector<WebVTTCue> ParseWebVTTSample(CStringW source, WebVTTContext& context);
    bool ParseWebVTTTimestamp(const CStringW& text, int& milliseconds);
}
