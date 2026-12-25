/*
 * VFR translation functions for OverLua
 *

    Copyright 2007  Niels Martin Hansen

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with this program; if not, write to the Free Software Foundation, Inc.,
    51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.

    Contact:
    E-mail: <jiifurusu@gmail.com>
    IRC: jfs in #aegisub on irc.rizon.net

 */
#include "StdAfx.h"
#include "vfr.h"
#include <algorithm>
#include <climits>
#include <cstring>
#include <cmath>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <vector>

bool FrameTimestamp(int frame, double fps, VFRTranslator* vfr, int64_t& ticks)
{
    const double seconds = vfr ? vfr->TimeStampFromFrameNumber(frame) : frame / fps;
    return SecondsToTicks(seconds, ticks);
}

bool SecondsToTicks(double seconds, int64_t& ticks)
{
    const double value = seconds * 10000000.0;
    if (!std::isfinite(value) || value < double(INT64_MIN) || value >= double(INT64_MAX))
        return false;
    // Truncating even a fraction of a tick can move a frame before a subtitle boundary.
    ticks = std::llround(value);
    return true;
}

static void StripTimecodeComment(std::string& text)
{
    // A header starts with '#'. Only a separate trailing comment may follow a value.
    const auto hash = text.find('#', 1);
    if (hash != std::string::npos && (text[hash - 1] == ' ' || text[hash - 1] == '\t'))
        text.erase(hash);
}

static bool ReadTimecodeLine(std::istream& input, std::istringstream& line)
{
    std::string text;
    while (std::getline(input, text)) {
        const auto start = text.find_first_not_of(" \t\r");
        if (start == std::string::npos || text[start] == '#') continue;
        StripTimecodeComment(text);
        line.clear();
        line.str(text.substr(start));
        return true;
    }
    if (!input.eof()) throw std::invalid_argument("Cannot read timecodes");
    return false;
}

static double ReadNumber(std::istringstream& line)
{
    double value;
    if (!(line >> value) || !std::isfinite(value) || !(line >> std::ws).eof())
        throw std::invalid_argument("Invalid timecode value");
    return value;
}

static double ReadFrameDuration(std::istringstream& line)
{
    const double fps = ReadNumber(line);
    if (fps <= 0 || !std::isfinite(1.0 / fps))
        throw std::invalid_argument("Invalid frame rate");
    return 1.0 / fps;
}

class TimecodesV1 : public VFRTranslator {
    struct Section {
        int start;
        int end;
        double startTime;
        double duration;
    };
    std::vector<Section> sections;

public:
    double TimeStampFromFrameNumber(int n) override
    {
        if (n < 0) return 0.0;
        // Sections cover every frame through INT_MAX, including default-rate gaps.
        const auto section = std::lower_bound(sections.begin(), sections.end(), n,
            [](const Section& s, int frame) { return s.end < frame; });
        return section->startTime + (n - section->start) * section->duration;
    }

    explicit TimecodesV1(std::istream& input)
    {
        std::istringstream line;
        std::string keyword;
        if (!ReadTimecodeLine(input, line) || !(line >> keyword) || _stricmp(keyword.c_str(), "Assume"))
            throw std::invalid_argument("Missing default frame rate");
        const double defaultDuration = ReadFrameDuration(line);

        int frame = 0;
        double time = 0;
        while (ReadTimecodeLine(input, line)) {
            int start, end;
            char first, second;
            if (!(line >> start >> first >> end >> second) || first != ',' || second != ',' ||
                start < frame || end < start || end == INT_MAX)
                throw std::invalid_argument("Invalid timecode section");
            const double duration = ReadFrameDuration(line);
            if (start > frame) {
                sections.push_back({frame, start - 1, time, defaultDuration});
                time += (start - frame) * defaultDuration;
            }
            sections.push_back({start, end, time, duration});
            frame = end + 1;
            time += (frame - start) * duration;
        }
        sections.push_back({frame, INT_MAX, time, defaultDuration});
    }
};

class TimecodesV2 : public VFRTranslator {
    std::vector<double> timestamps;

public:
    double TimeStampFromFrameNumber(int n) override
    {
        if (n < 0) return 0.0;
        const auto frame = static_cast<size_t>(n);
        if (frame < timestamps.size()) return timestamps[frame];

        // Extend a short timecodes file using its final frame interval.
        const auto last = timestamps.size() - 1;
        const double interval = timestamps[last] - timestamps[last - 1];
        return timestamps[last] + (frame - last) * interval;
    }

    explicit TimecodesV2(std::istream& input)
    {
        std::istringstream line;
        timestamps.reserve(8192);
        while (ReadTimecodeLine(input, line)) {
            const double seconds = ReadNumber(line) / 1000;
            if (!timestamps.empty() && seconds < timestamps.back())
                throw std::invalid_argument("Invalid timecode");
            timestamps.push_back(seconds);
        }
        if (timestamps.size() < 2)
            throw std::invalid_argument("Missing timecodes");
    }
};

std::unique_ptr<VFRTranslator> GetVFRTranslator(const wchar_t* path)
{
    if (!path || !*path) return nullptr;
    std::ifstream file(path);
    std::string header;
    if (!std::getline(file, header)) return nullptr;
    StripTimecodeComment(header);
    header.erase(header.find_last_not_of(" \t\r") + 1);
    try {
        if (!_stricmp(header.c_str(), "# timecode format v1") || !_stricmp(header.c_str(), "# timestamp format v1"))
            return std::make_unique<TimecodesV1>(file);
        if (!_stricmp(header.c_str(), "# timecode format v2") || !_stricmp(header.c_str(), "# timestamp format v2"))
            return std::make_unique<TimecodesV2>(file);
    } catch (const std::invalid_argument&) {
        return nullptr;
    }
    return nullptr;
}
