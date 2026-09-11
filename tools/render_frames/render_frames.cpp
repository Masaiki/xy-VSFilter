#define WIN32_LEAN_AND_MEAN
#define _ATL_CSTRING_EXPLICIT_CONSTRUCTORS

#ifndef VC_EXTRALEAN
#define VC_EXTRALEAN
#endif

#include <afx.h>
#include <afxwin.h>
#include <atlbase.h>
#include <atlconv.h>
#include <crtdefs.h>

#include "vsfilter_config.h"

#include <streams.h>
#include "DSUtil.h"
#include "SharedInclude.h"

#include <bcrypt.h>
#include <windows.h>

#include "flyweight_base_types.h"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "RTS.h"
#include "xy_bitmap.h"

namespace
{
    const wchar_t kDefaultOutputDir[] = L"render_output";
    const int kDefaultWidth = 1280;
    const int kDefaultHeight = 720;
    const double kDefaultFps = 25.0;

    struct FormatInfo
    {
        int spd_type;
        XyColorSpace color_space;
        const char *name;
        const wchar_t *extension;
        bool bmp;
    };

    const FormatInfo kFormats[] = {
        { MSP_RGBA,        XY_CS_ARGB,        "argb",        L"bmp", true  },
        { MSP_RGBA_F,      XY_CS_ARGB_F,      "argb_f",      L"bmp", true  },
        { MSP_AYUV,        XY_CS_AYUV,        "ayuv",        L"bin", false },
        { MSP_AYUV_PLANAR, XY_CS_AYUV_PLANAR, "ayuv_planar", L"bin", false },
        { MSP_XY_AUYV,     XY_CS_AUYV,        "auyv",        L"bin", false },
    };

    struct Options
    {
        SubtitleRenderBackend backend;
        CStringW csri_lib;
        CStringW fonts_dir;
        int width;
        int height;
        double fps;
        std::vector<int> times_ms;
        bool explicit_times;
        bool range_times;
        bool range_start;
        bool range_end;
        bool range_step;
        double start;
        double end;
        double step;
        const FormatInfo *format;
        int max_bitmaps;
        TextRendererMode text_renderer_mode;
        CStringW output_dir;
        COLORREF background;
        bool manifest;
        bool continue_on_error;
        std::vector<CStringW> subtitles;

        Options()
            : backend(SUBTITLE_RENDER_BACKEND_LIBASS)
            , width(kDefaultWidth)
            , height(kDefaultHeight)
            , fps(kDefaultFps)
            , explicit_times(false)
            , range_times(false)
            , range_start(false)
            , range_end(false)
            , range_step(false)
            , start(0.0)
            , end(0.0)
            , step(0.0)
            , format(&kFormats[0])
            , max_bitmaps(1)
            , text_renderer_mode(TEXT_RENDERER_LEGACY_GDI)
            , output_dir(kDefaultOutputDir)
            , background(RGB(0, 0, 0))
            , manifest(false)
            , continue_on_error(false)
        {
        }
    };

    struct Canvas
    {
        int width;
        int height;
        bool planar;
        std::vector<BYTE> bytes;
    };

    struct RegisteredFonts
    {
        std::vector<CStringW> files;

        ~RegisteredFonts()
        {
            for (size_t i = 0; i < files.size(); ++i)
                RemoveFontResourceExW(files[i], FR_PRIVATE, NULL);
        }
    };

    void PrintUsage()
    {
        fwprintf(stderr,
            L"Usage: render_frames [options] <sub1.ass> [sub2.srt ...]\n"
            L"\n"
            L"  --backend libass|vsfilter|csri\n"
            L"  --csri-lib <path.dll>\n"
            L"  --fonts-dir <dir>\n"
            L"  --size <WxH>\n"
            L"  --fps <f>\n"
            L"  --times <s,s,...>\n"
            L"  --start <s> --end <s> --step <s>\n"
            L"  --colorspace argb|argb_f|ayuv|ayuv_planar|auyv\n"
            L"  --max-bitmaps <n>\n"
            L"  --text-renderer gdi|uniscribe\n"
            L"  --out <dir>\n"
            L"  --background <RRGGBB>\n"
            L"  --manifest\n"
            L"  --continue-on-error\n"
            L"\n"
            L"Notes: --csri-lib is required for --backend csri; --fonts-dir is ignored for csri.\n"
            L"Non-ASS/SSA subtitles with --backend libass fall back to VSFilter rendering.\n");
    }

    bool ParseDouble(const wchar_t *value, double *output)
    {
        wchar_t *end = NULL;
        const double parsed = wcstod(value, &end);
        if (!value[0] || !end || *end)
            return false;
        *output = parsed;
        return true;
    }

    bool ParseInt(const wchar_t *value, int *output)
    {
        wchar_t *end = NULL;
        const long parsed = wcstol(value, &end, 10);
        if (!value[0] || !end || *end || parsed < INT_MIN || parsed > INT_MAX)
            return false;
        *output = static_cast<int>(parsed);
        return true;
    }

    int SecondsToMilliseconds(double seconds)
    {
        return static_cast<int>(seconds * 1000.0 + (seconds >= 0.0 ? 0.5 : -0.5));
    }

    bool ParseTimes(const wchar_t *value, std::vector<int> *times_ms)
    {
        CStringW text(value);
        int current = 0;
        CStringW token = text.Tokenize(L",", current);
        if (token.IsEmpty())
            return false;
        while (!token.IsEmpty()) {
            double seconds = 0.0;
            token.Trim();
            if (!ParseDouble(token, &seconds))
                return false;
            times_ms->push_back(SecondsToMilliseconds(seconds));
            token = text.Tokenize(L",", current);
        }
        return true;
    }

    bool ParseSize(const wchar_t *value, int *width, int *height)
    {
        const wchar_t *separator = wcschr(value, L'x');
        if (!separator)
            separator = wcschr(value, L'X');
        if (!separator)
            return false;

        CStringW left(value, static_cast<int>(separator - value));
        CStringW right(separator + 1);
        int parsed_width = 0;
        int parsed_height = 0;
        if (!ParseInt(left, &parsed_width) || !ParseInt(right, &parsed_height) ||
            parsed_width <= 0 || parsed_height <= 0)
            return false;

        *width = parsed_width;
        *height = parsed_height;
        return true;
    }

    int HexValue(wchar_t value)
    {
        if (value >= L'0' && value <= L'9')
            return value - L'0';
        if (value >= L'a' && value <= L'f')
            return value - L'a' + 10;
        if (value >= L'A' && value <= L'F')
            return value - L'A' + 10;
        return -1;
    }

    bool ParseBackground(const wchar_t *value, COLORREF *color)
    {
        if (wcslen(value) != 6)
            return false;
        int digits[6] = {};
        for (int i = 0; i < 6; ++i) {
            digits[i] = HexValue(value[i]);
            if (digits[i] < 0)
                return false;
        }
        const BYTE r = static_cast<BYTE>((digits[0] << 4) | digits[1]);
        const BYTE g = static_cast<BYTE>((digits[2] << 4) | digits[3]);
        const BYTE b = static_cast<BYTE>((digits[4] << 4) | digits[5]);
        *color = RGB(r, g, b);
        return true;
    }

    bool EqualNoCase(const wchar_t *left, const wchar_t *right)
    {
        return _wcsicmp(left, right) == 0;
    }

    bool NeedValue(int index, int argc, wchar_t **argv)
    {
        if (index + 1 < argc)
            return true;
        fwprintf(stderr, L"Missing value for %s\n", argv[index]);
        return false;
    }

    bool ParseCommandLine(int argc, wchar_t **argv, Options *options)
    {
        for (int i = 1; i < argc; ++i) {
            const wchar_t *arg = argv[i];
            if (wcscmp(arg, L"--backend") == 0) {
                if (!NeedValue(i, argc, argv))
                    return false;
                const wchar_t *value = argv[++i];
                if (EqualNoCase(value, L"libass"))
                    options->backend = SUBTITLE_RENDER_BACKEND_LIBASS;
                else if (EqualNoCase(value, L"vsfilter"))
                    options->backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
                else if (EqualNoCase(value, L"csri"))
                    options->backend = SUBTITLE_RENDER_BACKEND_CSRI;
                else {
                    fwprintf(stderr, L"Unknown backend: %s\n", value);
                    return false;
                }
            } else if (wcscmp(arg, L"--csri-lib") == 0) {
                if (!NeedValue(i, argc, argv))
                    return false;
                options->csri_lib = argv[++i];
            } else if (wcscmp(arg, L"--fonts-dir") == 0) {
                if (!NeedValue(i, argc, argv))
                    return false;
                options->fonts_dir = argv[++i];
            } else if (wcscmp(arg, L"--size") == 0) {
                if (!NeedValue(i, argc, argv) || !ParseSize(argv[++i], &options->width, &options->height)) {
                    fwprintf(stderr, L"Invalid --size value\n");
                    return false;
                }
            } else if (wcscmp(arg, L"--fps") == 0) {
                if (!NeedValue(i, argc, argv) || !ParseDouble(argv[++i], &options->fps) || options->fps <= 0.0) {
                    fwprintf(stderr, L"Invalid --fps value\n");
                    return false;
                }
            } else if (wcscmp(arg, L"--times") == 0) {
                if (!NeedValue(i, argc, argv) || !ParseTimes(argv[++i], &options->times_ms)) {
                    fwprintf(stderr, L"Invalid --times value\n");
                    return false;
                }
                options->explicit_times = true;
            } else if (wcscmp(arg, L"--start") == 0) {
                if (!NeedValue(i, argc, argv) || !ParseDouble(argv[++i], &options->start)) {
                    fwprintf(stderr, L"Invalid --start value\n");
                    return false;
                }
                options->range_times = true;
                options->range_start = true;
            } else if (wcscmp(arg, L"--end") == 0) {
                if (!NeedValue(i, argc, argv) || !ParseDouble(argv[++i], &options->end)) {
                    fwprintf(stderr, L"Invalid --end value\n");
                    return false;
                }
                options->range_times = true;
                options->range_end = true;
            } else if (wcscmp(arg, L"--step") == 0) {
                if (!NeedValue(i, argc, argv) || !ParseDouble(argv[++i], &options->step)) {
                    fwprintf(stderr, L"Invalid --step value\n");
                    return false;
                }
                options->range_times = true;
                options->range_step = true;
            } else if (wcscmp(arg, L"--colorspace") == 0) {
                if (!NeedValue(i, argc, argv))
                    return false;
                const wchar_t *value = argv[++i];
                const FormatInfo *format = NULL;
                for (size_t j = 0; j < sizeof(kFormats) / sizeof(kFormats[0]); ++j) {
                    CStringW name(kFormats[j].name);
                    if (EqualNoCase(value, name)) {
                        format = &kFormats[j];
                        break;
                    }
                }
                if (!format) {
                    fwprintf(stderr, L"Unknown colorspace: %s\n", value);
                    return false;
                }
                options->format = format;
            } else if (wcscmp(arg, L"--max-bitmaps") == 0) {
                if (!NeedValue(i, argc, argv) || !ParseInt(argv[++i], &options->max_bitmaps) || options->max_bitmaps < 1) {
                    fwprintf(stderr, L"Invalid --max-bitmaps value\n");
                    return false;
                }
            } else if (wcscmp(arg, L"--text-renderer") == 0) {
                if (!NeedValue(i, argc, argv))
                    return false;
                const wchar_t *value = argv[++i];
                if (EqualNoCase(value, L"gdi"))
                    options->text_renderer_mode = TEXT_RENDERER_LEGACY_GDI;
                else if (EqualNoCase(value, L"uniscribe"))
                    options->text_renderer_mode = TEXT_RENDERER_UNISCRIBE;
                else {
                    fwprintf(stderr, L"Unknown text renderer: %s\n", value);
                    return false;
                }
            } else if (wcscmp(arg, L"--out") == 0) {
                if (!NeedValue(i, argc, argv))
                    return false;
                options->output_dir = argv[++i];
            } else if (wcscmp(arg, L"--background") == 0) {
                if (!NeedValue(i, argc, argv) || !ParseBackground(argv[++i], &options->background)) {
                    fwprintf(stderr, L"Invalid --background value\n");
                    return false;
                }
            } else if (wcscmp(arg, L"--manifest") == 0) {
                options->manifest = true;
            } else if (wcscmp(arg, L"--continue-on-error") == 0) {
                options->continue_on_error = true;
            } else if (arg[0] == L'-') {
                fwprintf(stderr, L"Unknown option: %s\n", arg);
                return false;
            } else {
                options->subtitles.push_back(arg);
            }
        }

        if (options->subtitles.empty()) {
            fwprintf(stderr, L"No subtitle files specified\n");
            return false;
        }
        if (options->backend == SUBTITLE_RENDER_BACKEND_CSRI && options->csri_lib.IsEmpty()) {
            fwprintf(stderr, L"--csri-lib is required for --backend csri\n");
            return false;
        }
        if (options->backend == SUBTITLE_RENDER_BACKEND_CSRI &&
            options->format->color_space != XY_CS_ARGB &&
            options->format->color_space != XY_CS_ARGB_F) {
            fwprintf(stderr, L"--backend csri supports only argb and argb_f output\n");
            return false;
        }
        if (options->explicit_times && options->range_times) {
            fwprintf(stderr, L"Use either --times or --start/--end/--step, not both\n");
            return false;
        }
        if (options->range_times) {
            if (!options->range_start || !options->range_end || !options->range_step) {
                fwprintf(stderr, L"--start, --end, and --step must be specified together\n");
                return false;
            }
            if (options->step <= 0.0 || options->end < options->start) {
                fwprintf(stderr, L"Invalid time range\n");
                return false;
            }
            for (double seconds = options->start; seconds <= options->end + options->step * 0.001; seconds += options->step)
                options->times_ms.push_back(SecondsToMilliseconds(seconds));
        }
        std::sort(options->times_ms.begin(), options->times_ms.end());
        options->times_ms.erase(std::unique(options->times_ms.begin(), options->times_ms.end()), options->times_ms.end());
        return true;
    }

    CStringA WideToUtf8(const CStringW &value)
    {
        if (value.IsEmpty())
            return CStringA();
        const int length = WideCharToMultiByte(CP_UTF8, 0, value, -1, NULL, 0, NULL, NULL);
        CStringA result;
        if (length <= 0)
            return result;
        WideCharToMultiByte(CP_UTF8, 0, value, -1, result.GetBuffer(length), length, NULL, NULL);
        result.ReleaseBuffer(length - 1);
        return result;
    }

    CStringA Utf8Path(const CStringW &path)
    {
        CStringA result = WideToUtf8(path);
        result.Replace('\\', '/');
        return result;
    }

    bool WriteAll(HANDLE file, const void *data, DWORD size)
    {
        const BYTE *position = static_cast<const BYTE *>(data);
        DWORD remaining = size;
        while (remaining > 0) {
            DWORD written = 0;
            if (!WriteFile(file, position, remaining, &written, NULL) || written == 0)
                return false;
            position += written;
            remaining -= written;
        }
        return true;
    }

    bool ReadBinaryFile(const CStringW &path, std::vector<BYTE> *bytes)
    {
        HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file == INVALID_HANDLE_VALUE)
            return false;

        LARGE_INTEGER size = {};
        if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > INT_MAX) {
            CloseHandle(file);
            return false;
        }

        bytes->resize(static_cast<size_t>(size.QuadPart));
        DWORD read = 0;
        const bool ok = ReadFile(file, bytes->data(), static_cast<DWORD>(bytes->size()), &read, NULL) &&
            read == bytes->size();
        CloseHandle(file);
        return ok;
    }

    bool DirectoryExists(const CStringW &path)
    {
        const DWORD attributes = GetFileAttributesW(path);
        return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
    }

    bool FileExists(const CStringW &path)
    {
        const DWORD attributes = GetFileAttributesW(path);
        return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
    }

    bool EnsureDirectory(const CStringW &path)
    {
        if (path.IsEmpty())
            return false;
        if (DirectoryExists(path))
            return true;

        CStringW normalized(path);
        normalized.Replace(L'/', L'\\');
        int start = 0;
        if (normalized.GetLength() >= 2 && normalized[1] == L':')
            start = 3;
        else if (normalized.GetLength() >= 2 && normalized[0] == L'\\' && normalized[1] == L'\\') {
            int slash = normalized.Find(L'\\', 2);
            if (slash >= 0)
                slash = normalized.Find(L'\\', slash + 1);
            start = slash >= 0 ? slash + 1 : normalized.GetLength();
        }

        for (int i = start; i < normalized.GetLength(); ++i) {
            if (normalized[i] != L'\\')
                continue;
            CStringW part = normalized.Left(i);
            if (!part.IsEmpty() && !DirectoryExists(part) && !CreateDirectoryW(part, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
                return false;
        }

        return DirectoryExists(normalized) || CreateDirectoryW(normalized, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
    }

    CStringW JoinPath(const CStringW &directory, const CStringW &name)
    {
        if (directory.IsEmpty())
            return name;
        const wchar_t last = directory[directory.GetLength() - 1];
        if (last == L'\\' || last == L'/')
            return directory + name;
        return directory + L"\\" + name;
    }

    CStringW BaseName(const CStringW &path)
    {
        CStringW normalized(path);
        normalized.Replace(L'/', L'\\');
        int slash = normalized.ReverseFind(L'\\');
        CStringW name = slash >= 0 ? normalized.Mid(slash + 1) : normalized;
        int dot = name.ReverseFind(L'.');
        if (dot > 0)
            name = name.Left(dot);
        if (name.IsEmpty())
            name = L"subtitle";
        return name;
    }

    CStringW SanitizePathComponent(CStringW name)
    {
        const wchar_t invalid[] = L"<>:\"/\\|?*";
        for (int i = 0; i < name.GetLength(); ++i) {
            if (wcschr(invalid, name[i]) || name[i] < 32)
                name.SetAt(i, L'_');
        }
        while (!name.IsEmpty() && (name[name.GetLength() - 1] == L'.' || name[name.GetLength() - 1] == L' '))
            name = name.Left(name.GetLength() - 1);
        return name.IsEmpty() ? CStringW(L"subtitle") : name;
    }

    bool ComponentUsed(const std::vector<CStringW> &components, const CStringW &candidate)
    {
        for (size_t i = 0; i < components.size(); ++i) {
            if (components[i].CompareNoCase(candidate) == 0)
                return true;
        }
        return false;
    }

    size_t ComponentCount(const std::vector<CStringW> &components, const CStringW &candidate)
    {
        size_t count = 0;
        for (size_t i = 0; i < components.size(); ++i) {
            if (components[i].CompareNoCase(candidate) == 0)
                ++count;
        }
        return count;
    }

    std::vector<CStringW> BuildSubtitleOutputComponents(const std::vector<CStringW> &subtitles)
    {
        std::vector<CStringW> bases;
        bases.reserve(subtitles.size());
        for (size_t i = 0; i < subtitles.size(); ++i)
            bases.push_back(SanitizePathComponent(BaseName(subtitles[i])));

        std::vector<CStringW> result(subtitles.size());
        std::vector<CStringW> used;
        used.reserve(subtitles.size());

        for (size_t i = 0; i < bases.size(); ++i) {
            if (ComponentCount(bases, bases[i]) == 1) {
                result[i] = bases[i];
                used.push_back(bases[i]);
            }
        }

        for (size_t i = 0; i < bases.size(); ++i) {
            if (!result[i].IsEmpty())
                continue;

            CStringW candidate = bases[i];
            unsigned int suffix = 2;
            while (ComponentUsed(used, candidate))
                candidate.Format(L"%s_%u", bases[i].GetString(), suffix++);

            result[i] = candidate;
            used.push_back(candidate);
        }

        return result;
    }

    const wchar_t *FindExtension(const CStringW &path)
    {
        const wchar_t *begin = path.GetString();
        const wchar_t *extension = wcsrchr(begin, L'.');
        const wchar_t *slash = wcsrchr(begin, L'\\');
        const wchar_t *slash2 = wcsrchr(begin, L'/');
        if (slash2 && (!slash || slash2 > slash))
            slash = slash2;
        return extension && (!slash || extension > slash) ? extension : L"";
    }

    const wchar_t *FindFileName(const CStringW &path)
    {
        const wchar_t *begin = path.GetString();
        const wchar_t *slash = wcsrchr(begin, L'\\');
        const wchar_t *slash2 = wcsrchr(begin, L'/');
        if (slash2 && (!slash || slash2 > slash))
            slash = slash2;
        return slash ? slash + 1 : begin;
    }

    bool HasFontExtension(const CStringW &path)
    {
        const wchar_t *extension = FindExtension(path);
        return _wcsicmp(extension, L".ttf") == 0 ||
            _wcsicmp(extension, L".otf") == 0 ||
            _wcsicmp(extension, L".ttc") == 0;
    }

    std::vector<CStringW> EnumerateFontFiles(const CStringW &directory)
    {
        std::vector<CStringW> files;
        CStringW search = JoinPath(directory, L"*");
        WIN32_FIND_DATAW data = {};
        HANDLE handle = FindFirstFileW(search, &data);
        if (handle == INVALID_HANDLE_VALUE)
            return files;
        do {
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;
            CStringW path = JoinPath(directory, data.cFileName);
            if (HasFontExtension(path))
                files.push_back(path);
        } while (FindNextFileW(handle, &data));
        FindClose(handle);
        std::sort(files.begin(), files.end(), [](const CStringW &a, const CStringW &b) {
            return a.CompareNoCase(b) < 0;
        });
        return files;
    }

    bool ConfigureLibassFonts(CRenderedTextSubtitle *subtitle, const CStringW &fonts_dir)
    {
        if (fonts_dir.IsEmpty())
            return true;
        if (!subtitle->m_ass_context.m_assloaded)
            return true;
        if (!DirectoryExists(fonts_dir)) {
            fwprintf(stderr, L"Font directory not found: %s\n", fonts_dir.GetString());
            return false;
        }

        const std::vector<CStringW> files = EnumerateFontFiles(fonts_dir);
        for (size_t i = 0; i < files.size(); ++i) {
            std::vector<BYTE> bytes;
            if (!ReadBinaryFile(files[i], &bytes)) {
                fwprintf(stderr, L"Failed to read font: %s\n", files[i].GetString());
                return false;
            }
            CStringA name = WideToUtf8(FindFileName(files[i]));
            ass_add_font(subtitle->m_ass_context.m_ass.get(), name,
                reinterpret_cast<char *>(bytes.data()), static_cast<int>(bytes.size()));
        }

        ass_set_fonts(subtitle->m_ass_context.m_renderer.get(), NULL, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
        return true;
    }

    bool RegisterVsfilterFonts(const CStringW &fonts_dir, RegisteredFonts *registered_fonts)
    {
        if (fonts_dir.IsEmpty())
            return true;
        if (!DirectoryExists(fonts_dir)) {
            fwprintf(stderr, L"Font directory not found: %s\n", fonts_dir.GetString());
            return false;
        }
        const std::vector<CStringW> files = EnumerateFontFiles(fonts_dir);
        for (size_t i = 0; i < files.size(); ++i) {
            if (AddFontResourceExW(files[i], FR_PRIVATE, NULL) > 0)
                registered_fonts->files.push_back(files[i]);
            else
                fwprintf(stderr, L"Warning: failed to register font: %s\n", files[i].GetString());
        }
        return true;
    }

    std::string Hex(const std::vector<BYTE> &bytes)
    {
        std::ostringstream output;
        output << std::hex << std::setfill('0');
        for (size_t i = 0; i < bytes.size(); ++i)
            output << std::setw(2) << static_cast<unsigned int>(bytes[i]);
        return output.str();
    }

    std::string Sha256(const BYTE *data, size_t size)
    {
        BCRYPT_ALG_HANDLE algorithm = NULL;
        BCRYPT_HASH_HANDLE hash = NULL;
        DWORD object_size = 0;
        DWORD digest_size = 0;
        DWORD result_size = 0;

        if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0)
            return std::string();
        if (BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
                              reinterpret_cast<PUCHAR>(&object_size),
                              sizeof(object_size), &result_size, 0) < 0 ||
            BCryptGetProperty(algorithm, BCRYPT_HASH_LENGTH,
                              reinterpret_cast<PUCHAR>(&digest_size),
                              sizeof(digest_size), &result_size, 0) < 0) {
            BCryptCloseAlgorithmProvider(algorithm, 0);
            return std::string();
        }

        std::vector<BYTE> object(object_size);
        std::vector<BYTE> digest(digest_size);
        if (BCryptCreateHash(algorithm, &hash, object.data(), object_size, NULL, 0, 0) < 0 ||
            BCryptHashData(hash, const_cast<PUCHAR>(data), static_cast<ULONG>(size), 0) < 0 ||
            BCryptFinishHash(hash, digest.data(), digest_size, 0) < 0) {
            if (hash)
                BCryptDestroyHash(hash);
            BCryptCloseAlgorithmProvider(algorithm, 0);
            return std::string();
        }

        BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(algorithm, 0);
        return Hex(digest);
    }

    std::string Sha256(const std::vector<BYTE> &bytes)
    {
        return Sha256(bytes.empty() ? NULL : bytes.data(), bytes.size());
    }

    Canvas EmptyCanvas(int width, int height, XyColorSpace color_space, COLORREF background)
    {
        Canvas canvas = {
            width,
            height,
            color_space == XY_CS_AYUV_PLANAR,
            std::vector<BYTE>(static_cast<size_t>(width) * height * 4, 0)
        };
        if (color_space == XY_CS_AYUV_PLANAR) {
            std::fill(canvas.bytes.begin(), canvas.bytes.begin() + static_cast<size_t>(width) * height, 0xFF);
        } else if (color_space == XY_CS_ARGB || color_space == XY_CS_ARGB_F) {
            for (size_t i = 0; i < canvas.bytes.size(); i += 4) {
                canvas.bytes[i + 0] = GetBValue(background);
                canvas.bytes[i + 1] = GetGValue(background);
                canvas.bytes[i + 2] = GetRValue(background);
                canvas.bytes[i + 3] = 0xFF;
            }
        } else {
            for (size_t i = 3; i < canvas.bytes.size(); i += 4)
                canvas.bytes[i] = 0xFF;
        }
        return canvas;
    }

    void CompositePremultiplied(BYTE *dst, const BYTE *src, XyColorSpace color_space)
    {
        const BYTE alpha = color_space == XY_CS_ARGB_F ? src[3] : static_cast<BYTE>(255 - src[3]);
        if (!alpha)
            return;
        const unsigned int inverse = 255 - alpha;
        dst[0] = static_cast<BYTE>(min(255u, src[0] + (static_cast<unsigned int>(dst[0]) * inverse + 127) / 255));
        dst[1] = static_cast<BYTE>(min(255u, src[1] + (static_cast<unsigned int>(dst[1]) * inverse + 127) / 255));
        dst[2] = static_cast<BYTE>(min(255u, src[2] + (static_cast<unsigned int>(dst[2]) * inverse + 127) / 255));
        dst[3] = 0xFF;
    }

    bool FlattenFrame(IXySubRenderFrame *frame, int width, int height, COLORREF background, Canvas *canvas)
    {
        int color_space_value = -1;
        if (FAILED(frame->GetXyColorSpace(&color_space_value)))
            return false;
        const XyColorSpace color_space = static_cast<XyColorSpace>(color_space_value);
        *canvas = EmptyCanvas(width, height, color_space, background);
        const size_t plane_size = static_cast<size_t>(width) * height;

        int count = 0;
        if (FAILED(frame->GetBitmapCount(&count)))
            return false;
        for (int i = 0; i < count; ++i) {
            POINT position = {};
            SIZE size = {};
            LPCVOID pixels = NULL;
            int pitch = 0;
            if (FAILED(frame->GetBitmap(i, NULL, &position, &size, &pixels, &pitch)) || !pixels)
                return false;

            if (canvas->planar) {
                XyPlannerFormatExtra extra = {};
                if (FAILED(frame->GetBitmapExtra(i, &extra)))
                    return false;
                const BYTE *planes[] = {
                    static_cast<const BYTE *>(extra.plans[0]),
                    static_cast<const BYTE *>(extra.plans[1]),
                    static_cast<const BYTE *>(extra.plans[2]),
                    static_cast<const BYTE *>(extra.plans[3])
                };
                if (!planes[0] || !planes[1] || !planes[2] || !planes[3])
                    return false;
                for (int y = 0; y < size.cy; ++y) {
                    for (int x = 0; x < size.cx; ++x) {
                        if (planes[0][y * pitch + x] == 0xFF)
                            continue;
                        const int output_x = position.x + x;
                        const int output_y = position.y + y;
                        if (output_x < 0 || output_x >= width || output_y < 0 || output_y >= height)
                            continue;
                        const size_t output = static_cast<size_t>(output_y) * width + output_x;
                        for (int plane = 0; plane < 4; ++plane)
                            canvas->bytes[static_cast<size_t>(plane) * plane_size + output] = planes[plane][y * pitch + x];
                    }
                }
            } else {
                const BYTE *source = static_cast<const BYTE *>(pixels);
                const bool rgb = color_space == XY_CS_ARGB || color_space == XY_CS_ARGB_F;
                const BYTE transparent_alpha = color_space == XY_CS_ARGB_F ? 0x00 : 0xFF;
                for (int y = 0; y < size.cy; ++y) {
                    for (int x = 0; x < size.cx; ++x) {
                        const BYTE *pixel = source + y * pitch + x * 4;
                        if (pixel[3] == transparent_alpha)
                            continue;
                        const int output_x = position.x + x;
                        const int output_y = position.y + y;
                        if (output_x < 0 || output_x >= width || output_y < 0 || output_y >= height)
                            continue;
                        BYTE *output = canvas->bytes.data() + (static_cast<size_t>(output_y) * width + output_x) * 4;
                        if (rgb)
                            CompositePremultiplied(output, pixel, color_space);
                        else
                            memcpy(output, pixel, 4);
                    }
                }
            }
        }
        return true;
    }

    bool WriteBinaryFile(const CStringW &path, const std::vector<BYTE> &bytes)
    {
        HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        const bool ok = bytes.empty() || WriteAll(file, bytes.data(), static_cast<DWORD>(bytes.size()));
        CloseHandle(file);
        return ok;
    }

    void PushLe16(std::vector<BYTE> *bytes, WORD value)
    {
        bytes->push_back(static_cast<BYTE>(value));
        bytes->push_back(static_cast<BYTE>(value >> 8));
    }

    void PushLe32(std::vector<BYTE> *bytes, DWORD value)
    {
        bytes->push_back(static_cast<BYTE>(value));
        bytes->push_back(static_cast<BYTE>(value >> 8));
        bytes->push_back(static_cast<BYTE>(value >> 16));
        bytes->push_back(static_cast<BYTE>(value >> 24));
    }

    bool WriteBmp(const CStringW &path, const Canvas &canvas, std::vector<BYTE> *file_bytes)
    {
        const DWORD header_size = 14 + 40;
        const DWORD image_size = static_cast<DWORD>(canvas.width) * canvas.height * 4;
        file_bytes->clear();
        file_bytes->reserve(header_size + image_size);

        PushLe16(file_bytes, 0x4D42);
        PushLe32(file_bytes, header_size + image_size);
        PushLe16(file_bytes, 0);
        PushLe16(file_bytes, 0);
        PushLe32(file_bytes, header_size);
        PushLe32(file_bytes, 40);
        PushLe32(file_bytes, static_cast<DWORD>(canvas.width));
        PushLe32(file_bytes, static_cast<DWORD>(canvas.height));
        PushLe16(file_bytes, 1);
        PushLe16(file_bytes, 32);
        PushLe32(file_bytes, BI_RGB);
        PushLe32(file_bytes, image_size);
        PushLe32(file_bytes, 0);
        PushLe32(file_bytes, 0);
        PushLe32(file_bytes, 0);
        PushLe32(file_bytes, 0);

        for (int y = canvas.height - 1; y >= 0; --y) {
            const BYTE *row = canvas.bytes.data() + static_cast<size_t>(y) * canvas.width * 4;
            file_bytes->insert(file_bytes->end(), row, row + canvas.width * 4);
        }
        return WriteBinaryFile(path, *file_bytes);
    }

    CStringW BackendName(SubtitleRenderBackend backend)
    {
        switch (backend) {
        case SUBTITLE_RENDER_BACKEND_LIBASS:
            return L"libass";
        case SUBTITLE_RENDER_BACKEND_VSFILTER:
            return L"vsfilter";
        case SUBTITLE_RENDER_BACKEND_CSRI:
            return L"csri";
        default:
            return L"unknown";
        }
    }

    std::vector<int> DefaultTimes(CRenderedTextSubtitle *subtitle, double fps)
    {
        std::set<int> values;
        for (int i = 0; ; ++i) {
            const STSSegment *segment = subtitle->GetSegment(i);
            if (!segment)
                break;
            const int start = subtitle->TranslateSegmentStart(i, fps);
            if (start >= 0)
                values.insert(start);
        }
        if (values.empty())
            values.insert(0);
        return std::vector<int>(values.begin(), values.end());
    }

    bool RenderOneFrame(CRenderedTextSubtitle *subtitle, const Options &options, int time_ms,
                        const CStringW &output_path, std::string *sha256)
    {
        if (FAILED(subtitle->SetMaxBitmapCount(options.max_bitmaps)))
            return false;
        subtitle->m_last_frame = NULL;

        CComPtr<IXySubRenderFrame> frame;
        const RECT rect = { 0, 0, options.width, options.height };
        const SIZE size = { options.width, options.height };
        HRESULT hr = subtitle->RenderEx(&frame, options.format->spd_type, rect, rect, size,
            static_cast<REFERENCE_TIME>(time_ms) * 10000, options.fps);
        if (FAILED(hr))
            return false;

        Canvas canvas;
        if (frame) {
            if (!FlattenFrame(frame, options.width, options.height, options.background, &canvas))
                return false;
        } else if (hr == S_FALSE) {
            canvas = EmptyCanvas(options.width, options.height, options.format->color_space, options.background);
        } else {
            return false;
        }

        std::vector<BYTE> output_bytes;
        bool written = false;
        if (options.format->bmp)
            written = WriteBmp(output_path, canvas, &output_bytes);
        else {
            output_bytes.swap(canvas.bytes);
            written = WriteBinaryFile(output_path, output_bytes);
        }
        if (!written)
            return false;
        *sha256 = Sha256(output_bytes);
        return !sha256->empty();
    }

    bool OpenManifest(const Options &options, HANDLE *manifest)
    {
        *manifest = INVALID_HANDLE_VALUE;
        if (!options.manifest)
            return true;
        const CStringW path = JoinPath(options.output_dir, L"manifest.tsv");
        *manifest = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (*manifest == INVALID_HANDLE_VALUE)
            return false;
        const char header[] = "subtitle\tbackend\tcolorspace\tmax_bitmaps\ttime_ms\toutput\twidth\theight\tsha256\n";
        return WriteAll(*manifest, header, sizeof(header) - 1);
    }

    bool WriteManifestLine(HANDLE manifest, const CStringW &subtitle, const Options &options,
                           int time_ms, const CStringW &output_path, const std::string &sha256)
    {
        if (manifest == INVALID_HANDLE_VALUE)
            return true;
        CStringA line;
        line.Format("%s\t%s\t%s\t%d\t%d\t%s\t%d\t%d\t%s\n",
            Utf8Path(subtitle).GetString(),
            WideToUtf8(BackendName(options.backend)).GetString(),
            options.format->name,
            options.max_bitmaps,
            time_ms,
            Utf8Path(output_path).GetString(),
            options.width,
            options.height,
            sha256.c_str());
        return WriteAll(manifest, line.GetString(), static_cast<DWORD>(line.GetLength()));
    }

    bool ProcessSubtitle(const CStringW &path, const Options &options, HANDLE manifest, const CStringW &output_component)
    {
        if (!FileExists(path)) {
            fwprintf(stderr, L"File not found: %s\n", path.GetString());
            return false;
        }

        CCritSec lock;
        CRenderedTextSubtitle *raw_subtitle = DEBUG_NEW CRenderedTextSubtitle(&lock);
        if (!raw_subtitle) {
            fwprintf(stderr, L"Failed to allocate renderer\n");
            return false;
        }
        CComPtr<CRenderedTextSubtitle> subtitle;
        raw_subtitle->AddRef();
        subtitle.Attach(raw_subtitle);

        if (options.backend == SUBTITLE_RENDER_BACKEND_CSRI) {
            subtitle->m_csri_context.m_loader = std::make_shared<CSRI_Loader>();
            if (!subtitle->m_csri_context.m_loader->load(options.csri_lib)) {
                fwprintf(stderr, L"Failed to load CSRI library: %s\n", options.csri_lib.GetString());
                return false;
            }
        }

        if (!subtitle->Open(path, DEFAULT_CHARSET, BaseName(path))) {
            fwprintf(stderr, L"Failed to open subtitle: %s\n", path.GetString());
            return false;
        }

        subtitle->m_render_backend = options.backend;
        if (options.backend == SUBTITLE_RENDER_BACKEND_CSRI && !subtitle->m_csri_context.m_csri_loaded) {
            fwprintf(stderr, L"Failed to open subtitle with CSRI backend: %s\n", path.GetString());
            return false;
        }

        RegisteredFonts registered_fonts;
        if (options.backend == SUBTITLE_RENDER_BACKEND_VSFILTER ||
            (options.backend == SUBTITLE_RENDER_BACKEND_LIBASS && !subtitle->m_ass_context.m_assloaded)) {
            if (!RegisterVsfilterFonts(options.fonts_dir, &registered_fonts))
                return false;
        }

        if (options.backend == SUBTITLE_RENDER_BACKEND_VSFILTER)
            subtitle->SetTextRendererMode(options.text_renderer_mode);
        else if (options.backend == SUBTITLE_RENDER_BACKEND_CSRI && !options.fonts_dir.IsEmpty())
            fwprintf(stderr, L"Warning: --fonts-dir is ignored for --backend csri\n");

        if (options.backend == SUBTITLE_RENDER_BACKEND_LIBASS && subtitle->m_ass_context.m_assloaded) {
            if (!ConfigureLibassFonts(subtitle, options.fonts_dir))
                return false;
        }

        std::vector<int> times = options.times_ms;
        if (times.empty())
            times = DefaultTimes(subtitle, options.fps);

        const CStringW subtitle_dir = JoinPath(options.output_dir, output_component);
        if (!EnsureDirectory(subtitle_dir)) {
            fwprintf(stderr, L"Failed to create output directory: %s\n", subtitle_dir.GetString());
            return false;
        }

        bool ok = true;
        const CStringW backend = BackendName(options.backend);
        for (size_t i = 0; i < times.size(); ++i) {
            CStringW filename;
            filename.Format(L"%s_%04u_t%d.%s", backend.GetString(), static_cast<unsigned int>(i),
                times[i], options.format->extension);
            const CStringW output_path = JoinPath(subtitle_dir, filename);
            std::string sha256;
            if (!RenderOneFrame(subtitle, options, times[i], output_path, &sha256)) {
                fwprintf(stderr, L"Failed to render %s at %d ms\n", path.GetString(), times[i]);
                ok = false;
                if (!options.continue_on_error)
                    break;
                continue;
            }
            if (!WriteManifestLine(manifest, path, options, times[i], output_path, sha256)) {
                fwprintf(stderr, L"Failed to write manifest\n");
                ok = false;
                if (!options.continue_on_error)
                    break;
            }
            wprintf(L"%s\n", output_path.GetString());
        }
        return ok;
    }
}

int wmain(int argc, wchar_t **argv)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);

    HMODULE module = GetModuleHandleW(NULL);
    if (!AfxWinInit(module, NULL, GetCommandLineW(), SW_HIDE)) {
        fwprintf(stderr, L"Failed to initialize MFC\n");
        return 1;
    }

    HRESULT coinit = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    Options options;
    if (!ParseCommandLine(argc, argv, &options)) {
        PrintUsage();
        if (SUCCEEDED(coinit))
            CoUninitialize();
        return 1;
    }

    if (!EnsureDirectory(options.output_dir)) {
        fwprintf(stderr, L"Failed to create output directory: %s\n", options.output_dir.GetString());
        if (SUCCEEDED(coinit))
            CoUninitialize();
        return 1;
    }

    HANDLE manifest = INVALID_HANDLE_VALUE;
    if (!OpenManifest(options, &manifest)) {
        fwprintf(stderr, L"Failed to open manifest\n");
        if (manifest != INVALID_HANDLE_VALUE)
            CloseHandle(manifest);
        if (SUCCEEDED(coinit))
            CoUninitialize();
        return 1;
    }

    const std::vector<CStringW> output_components = BuildSubtitleOutputComponents(options.subtitles);

    bool ok = true;
    for (size_t i = 0; i < options.subtitles.size(); ++i) {
        if (!ProcessSubtitle(options.subtitles[i], options, manifest, output_components[i])) {
            ok = false;
            if (!options.continue_on_error)
                break;
        }
    }

    if (manifest != INVALID_HANDLE_VALUE)
        CloseHandle(manifest);
    if (SUCCEEDED(coinit))
        CoUninitialize();
    return ok ? 0 : 1;
}
