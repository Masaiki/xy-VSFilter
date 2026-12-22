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
#include <stdio.h>
#include <string.h>
#include <vector>
#include <cmath>
#include <stdexcept>


// Work with seconds per frame (spf) here instead of fps since that's more natural for the translation we're doing


class TimecodesV1 : public VFRTranslator {
private:
	// Used when sections run out
	double default_spf;
	double first_non_section_timestamp;
	int first_non_section_frame;

	// Also generate sections for unspecified ones
	// (use the default framerate then)
	struct FrameRateSection {
		double start_time;
		double spf;
		int start_frame;
		int end_frame;
	};
	std::vector<FrameRateSection> sections;

public:
	virtual double TimeStampFromFrameNumber(int n)
	{
		// Find correct section
		for (size_t i = 0; i < sections.size(); i++) {
			FrameRateSection &sect = sections[i];
			if (n >= sect.start_frame && n <= sect.end_frame) {
				return sect.start_time + (n - sect.start_frame) * sect.spf;
			}
		}
		// Not in a section
		if (n < 0) return 0.0;
		return first_non_section_timestamp + (n - first_non_section_frame) * default_spf;
	}

	TimecodesV1(FILE *vfrfile)
	{
		char buf[100];

		default_spf = -1;
		double cur_time = 0.0;

		FrameRateSection temp_section;
		temp_section.start_time = 0.0;
		temp_section.spf = -1;
		temp_section.start_frame = 0;
		temp_section.end_frame = 0;

		while (fgets(buf, 100, vfrfile)) {
			// Comment?
			if (buf[0] == '#') continue;

			if (_strnicmp(buf, "Assume ", 7) == 0 && default_spf < 0) {
				char *num = buf+7;
				default_spf = atof(num);
				if (std::isfinite(default_spf) && default_spf > 0)
					default_spf = 1 / default_spf;
				else
					default_spf = -1;
				temp_section.spf = default_spf;
				continue;
			}

			int start_frame, end_frame;
			float fps;
			if (sscanf_s(buf, "%d,%d,%f", &start_frame, &end_frame, &fps) == 3) {
                if (default_spf <= 0 || start_frame < temp_section.start_frame || end_frame < start_frame ||
                    end_frame == INT_MAX || !std::isfinite(fps) || fps <= 0)
                    throw std::invalid_argument("Invalid timecode section");
				// Finish the current temp section
				temp_section.end_frame = start_frame - 1;
				if (temp_section.end_frame >= temp_section.start_frame) {
					cur_time += (temp_section.end_frame - temp_section.start_frame + 1) * temp_section.spf;
					sections.push_back(temp_section);
				}
				// Insert the section corresponding to this line
				temp_section.spf = 1/fps;
				temp_section.start_frame = start_frame;
				temp_section.end_frame = end_frame;
				temp_section.start_time = cur_time;
				cur_time += (end_frame - start_frame + 1) / fps;
				sections.push_back(temp_section);
				// Begin new temp section
				temp_section.spf = default_spf;
				temp_section.start_frame = end_frame + 1;
				temp_section.end_frame = end_frame; // yes, negative duration
				temp_section.start_time = cur_time;
			}
		}

        if (default_spf <= 0)
            throw std::invalid_argument("Missing default frame rate");
		first_non_section_timestamp = cur_time;
		first_non_section_frame = temp_section.start_frame;
	}

};


class TimecodesV2 : public VFRTranslator {
private:
	// Main data
	std::vector<double> timestamps;
	// For when data are exhausted (well, they shouldn't, then the vfr file is bad)
	int last_known_frame;
	double last_known_timestamp;
	double assumed_spf;

public:
	virtual double TimeStampFromFrameNumber(int n)
	{
		if (n < (int)timestamps.size() && n >= 0) {
			return timestamps[n];
		}
		if (n < 0) return 0.0;
		return last_known_timestamp + (n - last_known_frame) * assumed_spf;
	}

	TimecodesV2(FILE *vfrfile)
	{
		char buf[50];

		timestamps.reserve(8192); // should be enough for most cases

		while (fgets(buf, 50, vfrfile)) {
			// Comment?
			if (buf[0] == '#') continue;
            if (strspn(buf, " \t\r\n") == strlen(buf)) continue;
            char* end;
            const double seconds = strtod(buf, &end) / 1000;
            if (end == buf || !std::isfinite(seconds) ||
                (!timestamps.empty() && seconds < timestamps.back()))
                throw std::invalid_argument("Invalid timecode");
            timestamps.push_back(seconds);
		}

        if (timestamps.size() < 2)
            throw std::invalid_argument("Missing timecodes");
		last_known_frame = (int)timestamps.size()-1;
		last_known_timestamp = timestamps[last_known_frame];
		assumed_spf = last_known_timestamp - timestamps[last_known_frame - 1];
	}

};


std::unique_ptr<VFRTranslator> GetVFRTranslator(const wchar_t* path)
{
    if (!path || !*path) return nullptr;
    FILE* file = nullptr;
    if (_wfopen_s(&file, path, L"r") != 0) return nullptr;
    std::unique_ptr<FILE, decltype(&fclose)> closeFile(file, fclose);
    char header[64];
    if (!fgets(header, sizeof(header), file)) return nullptr;
    try {
        if (!_strnicmp(header, "# timecode format v1", 20) || !_strnicmp(header, "# timestamp format v1", 21))
            return std::make_unique<TimecodesV1>(file);
        if (!_strnicmp(header, "# timecode format v2", 20) || !_strnicmp(header, "# timestamp format v2", 21))
            return std::make_unique<TimecodesV2>(file);
    } catch (const std::invalid_argument&) {
        return nullptr;
    }
    return nullptr;
}
