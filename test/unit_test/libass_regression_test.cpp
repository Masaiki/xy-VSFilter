#include "stdafx.h"
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "../../src/filters/transform/vsfilter/vfr.h"
#include "../common/canvas.h"
#include "../common/composite_reference.h"
#include "../common/sha256.h"
#include "xy_bitmap.h"
#include "XySubRenderFrameWrapper.h"

namespace
{
    using TestCommon::Canvas;
    using TestCommon::CompositeReference;
    using TestCommon::EmptyCanvas;
    using TestCommon::Sha256;

    const wchar_t kFixturePath[] =
        L"test\\unit_test\\fixtures\\libass_regression.ass";
    const wchar_t kFontPath[] =
        L"test\\unit_test\\fixtures\\font1.ttf";
    const wchar_t kGoldenPath[] =
        L"test\\unit_test\\fixtures\\libass_regression.golden.tsv";
    const double kFps = 24000.0 / 1001.0;

    struct FormatCase
    {
        int spd_type;
        XyColorSpace color_space;
        const char *name;
    };

    const FormatCase kFormats[] = {
        { MSP_RGBA,        XY_CS_ARGB,        "ARGB" },
        { MSP_RGBA_F,      XY_CS_ARGB_F,      "ARGB_F" },
        { MSP_AYUV_PLANAR, XY_CS_AYUV_PLANAR, "AYUV_PLANAR" },
        { MSP_AYUV,        XY_CS_AYUV,        "AYUV" },
        { MSP_XY_AUYV,     XY_CS_AUYV,        "AUYV" },
    };

    struct RenderCase
    {
        int width;
        int height;
        int time_ms;
    };

    const RenderCase kRenderCases[] = {
        { 640, 360, 1500 },
        { 640, 360, 2500 },
        { 640, 360, 3500 },
        { 640, 360, 4500 },
        { 640, 360, 5500 },
        { 640, 360, 6500 },
        { 1920, 1080, 6500 },
    };

    struct BitmapInfo
    {
        POINT position;
        SIZE size;
        int pitch;
    };

    struct FrameSnapshot
    {
        int color_space;
        std::vector<BitmapInfo> bitmaps;
        std::string metadata;
        std::vector<BYTE> visible_bytes;
        Canvas canvas;
    };

    struct GoldenEntry
    {
        int color_space;
        int bitmap_count;
        std::string metadata_sha256;
        std::string visible_sha256;
        std::string canvas_sha256;
    };

    struct GoldenManifest
    {
        std::string baseline_sha;
        std::string fixture_sha256;
        std::string font_sha256;
        std::map<std::string, GoldenEntry> entries;
    };

    std::wstring EnvironmentString(const wchar_t *name)
    {
        const DWORD length = GetEnvironmentVariableW(name, NULL, 0);
        if (!length)
            return std::wstring();
        std::vector<wchar_t> value(length, L'\0');
        const DWORD written = GetEnvironmentVariableW(name, value.data(), length);
        if (!written || written >= length)
            return std::wstring();
        return std::wstring(value.data(), written);
    }

    bool ReadBinaryFile(const wchar_t *path, std::vector<BYTE> *bytes)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
            return false;
        input.seekg(0, std::ios::end);
        const std::streamoff size = input.tellg();
        input.seekg(0, std::ios::beg);
        if (size <= 0)
            return false;
        bytes->resize(static_cast<size_t>(size));
        input.read(reinterpret_cast<char *>(bytes->data()), size);
        return input.good();
    }

    std::string Sha256NormalizedText(const std::vector<BYTE> &bytes)
    {
        std::vector<BYTE> normalized;
        normalized.reserve(bytes.size());
        for (size_t i = 0; i < bytes.size(); ++i) {
            if (bytes[i] == '\r' && i + 1 < bytes.size() &&
                bytes[i + 1] == '\n')
                continue;
            normalized.push_back(bytes[i]);
        }
        return Sha256(normalized);
    }

    std::vector<std::string> Split(const std::string &value, char separator)
    {
        std::vector<std::string> parts;
        size_t begin = 0;
        while (begin <= value.size()) {
            const size_t end = value.find(separator, begin);
            parts.push_back(value.substr(begin, end == std::string::npos
                ? std::string::npos : end - begin));
            if (end == std::string::npos)
                break;
            begin = end + 1;
        }
        return parts;
    }

    std::string CaseId(const RenderCase &render_case, const FormatCase &format,
                       int max_bitmap_count)
    {
        std::ostringstream output;
        output << render_case.width << 'x' << render_case.height
               << "_t" << render_case.time_ms
               << '_' << format.name
               << "_max" << max_bitmap_count;
        return output.str();
    }

    FrameSnapshot CaptureFrame(IXySubRenderFrame *frame, int width, int height)
    {
        FrameSnapshot snapshot = {};
        EXPECT_HRESULT_SUCCEEDED(frame->GetXyColorSpace(&snapshot.color_space));
        const XyColorSpace color_space =
            static_cast<XyColorSpace>(snapshot.color_space);
        const bool planar = color_space == XY_CS_AYUV_PLANAR;
        snapshot.canvas = EmptyCanvas(width, height, color_space);
        const size_t plane_size = static_cast<size_t>(width) * height;

        int count = 0;
        EXPECT_HRESULT_SUCCEEDED(frame->GetBitmapCount(&count));
        std::ostringstream metadata;
        metadata << snapshot.color_space << '|' << count;

        for (int i = 0; i < count; ++i) {
            BitmapInfo info = {};
            LPCVOID pixels = NULL;
            EXPECT_HRESULT_SUCCEEDED(frame->GetBitmap(
                i, NULL, &info.position, &info.size, &pixels, &info.pitch));
            EXPECT_TRUE(pixels != NULL);
            if (!pixels)
                continue;

            snapshot.bitmaps.push_back(info);
            metadata << '|' << i << ':' << info.position.x << ','
                     << info.position.y << ',' << info.size.cx << ','
                     << info.size.cy << ',' << info.pitch;

            if (planar) {
                XyPlannerFormatExtra extra = {};
                EXPECT_HRESULT_SUCCEEDED(frame->GetBitmapExtra(i, &extra));
                const BYTE *planes[] = {
                    static_cast<const BYTE *>(extra.plans[0]),
                    static_cast<const BYTE *>(extra.plans[1]),
                    static_cast<const BYTE *>(extra.plans[2]),
                    static_cast<const BYTE *>(extra.plans[3])
                };
                for (int plane = 0; plane < 4; ++plane) {
                    for (int y = 0; y < info.size.cy; ++y) {
                        const BYTE *row = planes[plane] + y * info.pitch;
                        snapshot.visible_bytes.insert(snapshot.visible_bytes.end(),
                                                      row, row + info.size.cx);
                    }
                }
                for (int y = 0; y < info.size.cy; ++y) {
                    for (int x = 0; x < info.size.cx; ++x) {
                        if (planes[0][y * info.pitch + x] == 0xFF)
                            continue;
                        const int output_x = info.position.x + x;
                        const int output_y = info.position.y + y;
                        if (output_x < 0 || output_x >= width ||
                            output_y < 0 || output_y >= height)
                            continue;
                        const size_t output =
                            static_cast<size_t>(output_y) * width + output_x;
                        for (int plane = 0; plane < 4; ++plane) {
                            snapshot.canvas.bytes[
                                static_cast<size_t>(plane) * plane_size + output] =
                                planes[plane][y * info.pitch + x];
                        }
                    }
                }
            } else {
                const BYTE *source = static_cast<const BYTE *>(pixels);
                for (int y = 0; y < info.size.cy; ++y) {
                    const BYTE *row = source + y * info.pitch;
                    snapshot.visible_bytes.insert(snapshot.visible_bytes.end(),
                                                  row, row + info.size.cx * 4);
                }

                const BYTE transparent_alpha =
                    color_space == XY_CS_ARGB_F ? 0x00 : 0xFF;
                for (int y = 0; y < info.size.cy; ++y) {
                    for (int x = 0; x < info.size.cx; ++x) {
                        const BYTE *pixel =
                            source + y * info.pitch + x * 4;
                        if (pixel[3] == transparent_alpha)
                            continue;
                        const int output_x = info.position.x + x;
                        const int output_y = info.position.y + y;
                        if (output_x < 0 || output_x >= width ||
                            output_y < 0 || output_y >= height)
                            continue;
                        BYTE *output = snapshot.canvas.bytes.data() +
                            (static_cast<size_t>(output_y) * width + output_x) * 4;
                        memcpy(output, pixel, 4);
                    }
                }
            }
        }
        snapshot.metadata = metadata.str();
        return snapshot;
    }

    struct BitmapCopy
    {
        POINT position;
        SIZE size;
        std::vector<BYTE> pixels;
    };

    // Packed 32-bit formats only.
    std::vector<BitmapCopy> CopyBitmaps(IXySubRenderFrame *frame)
    {
        std::vector<BitmapCopy> bitmaps;
        int count = 0;
        EXPECT_HRESULT_SUCCEEDED(frame->GetBitmapCount(&count));
        for (int i = 0; i < count; ++i) {
            BitmapCopy copy = {};
            LPCVOID pixels = NULL;
            int pitch = 0;
            EXPECT_HRESULT_SUCCEEDED(frame->GetBitmap(
                i, NULL, &copy.position, &copy.size, &pixels, &pitch));
            const BYTE *row = static_cast<const BYTE *>(pixels);
            for (int y = 0; y < copy.size.cy; ++y, row += pitch)
                copy.pixels.insert(copy.pixels.end(), row, row + copy.size.cx * 4);
            bitmaps.push_back(copy);
        }
        return bitmaps;
    }

    void ExpectFrameRects(IXySubRenderFrame *frame, const RECT &output, const RECT &clip)
    {
        RECT actual_output = {}, actual_clip = {};
        ASSERT_HRESULT_SUCCEEDED(frame->GetOutputRect(&actual_output));
        ASSERT_HRESULT_SUCCEEDED(frame->GetClipRect(&actual_clip));
        EXPECT_TRUE(EqualRect(&output, &actual_output));
        EXPECT_TRUE(EqualRect(&clip, &actual_clip));
    }

    void ExpectTranslated(const std::vector<BitmapCopy> &expected,
                          const std::vector<BitmapCopy> &actual, int dx, int dy)
    {
        ASSERT_EQ(expected.size(), actual.size());
        for (size_t i = 0; i < expected.size(); ++i) {
            SCOPED_TRACE(i);
            EXPECT_EQ(expected[i].position.x + dx, actual[i].position.x);
            EXPECT_EQ(expected[i].position.y + dy, actual[i].position.y);
            EXPECT_EQ(expected[i].size.cx, actual[i].size.cx);
            EXPECT_EQ(expected[i].size.cy, actual[i].size.cy);
            EXPECT_TRUE(expected[i].pixels == actual[i].pixels);
        }
    }

    std::string OutputRegion(const FrameSnapshot &snapshot, int x, int y)
    {
        for (size_t i = 0; i < snapshot.bitmaps.size(); ++i) {
            const BitmapInfo &info = snapshot.bitmaps[i];
            if (x < info.position.x || y < info.position.y ||
                x >= info.position.x + info.size.cx ||
                y >= info.position.y + info.size.cy)
                continue;
            const int local_x = x - info.position.x;
            std::ostringstream output;
            output << "bitmap=" << i << " local_x=" << local_x
                   << " region="
                   << (local_x < (info.size.cx & ~15) ? "SIMD" : "tail");
            return output.str();
        }
        return "bitmap=none region=background";
    }

    testing::AssertionResult CanvasEquals(
        const Canvas &expected, const FrameSnapshot &actual,
        const std::string &case_id)
    {
        if (expected.width != actual.canvas.width ||
            expected.height != actual.canvas.height ||
            expected.planar != actual.canvas.planar ||
            expected.bytes.size() != actual.canvas.bytes.size()) {
            return testing::AssertionFailure()
                << case_id << " canvas shape differs";
        }

        const auto mismatch = std::mismatch(
            expected.bytes.begin(), expected.bytes.end(),
            actual.canvas.bytes.begin());
        if (mismatch.first == expected.bytes.end())
            return testing::AssertionSuccess();

        const size_t index =
            static_cast<size_t>(mismatch.first - expected.bytes.begin());
        const size_t plane_size =
            static_cast<size_t>(expected.width) * expected.height;
        int x = 0;
        int y = 0;
        int channel = 0;
        if (expected.planar) {
            channel = static_cast<int>(index / plane_size);
            const size_t pixel = index % plane_size;
            x = static_cast<int>(pixel % expected.width);
            y = static_cast<int>(pixel / expected.width);
        } else {
            const size_t pixel = index / 4;
            channel = static_cast<int>(index % 4);
            x = static_cast<int>(pixel % expected.width);
            y = static_cast<int>(pixel / expected.width);
        }

        return testing::AssertionFailure()
            << case_id << " first pixel mismatch at (" << x << ',' << y
            << ") byte=" << channel
            << " expected=" << static_cast<unsigned int>(*mismatch.first)
            << " actual=" << static_cast<unsigned int>(*mismatch.second)
            << ' ' << OutputRegion(actual, x, y);
    }

    bool ReadGoldenManifest(GoldenManifest *manifest)
    {
        std::ifstream input(kGoldenPath, std::ios::binary);
        if (!input)
            return false;

        std::string line;
        while (std::getline(input, line)) {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.empty() || line[0] == '#')
                continue;
            if (line.compare(0, 13, "baseline_sha=") == 0) {
                manifest->baseline_sha = line.substr(13);
                continue;
            }
            if (line.compare(0, 15, "fixture_sha256=") == 0) {
                manifest->fixture_sha256 = line.substr(15);
                continue;
            }
            if (line.compare(0, 12, "font_sha256=") == 0) {
                manifest->font_sha256 = line.substr(12);
                continue;
            }

            const std::vector<std::string> fields = Split(line, '\t');
            if (fields.size() != 6)
                return false;
            GoldenEntry entry = {};
            entry.color_space = atoi(fields[1].c_str());
            entry.bitmap_count = atoi(fields[2].c_str());
            entry.metadata_sha256 = fields[3];
            entry.visible_sha256 = fields[4];
            entry.canvas_sha256 = fields[5];
            manifest->entries[fields[0]] = entry;
        }
        return input.eof() && !manifest->baseline_sha.empty() &&
               !manifest->fixture_sha256.empty() &&
               !manifest->font_sha256.empty() &&
               !manifest->entries.empty();
    }

    bool WriteGoldenManifest(
        const std::string &baseline_sha,
        const std::string &fixture_sha256,
        const std::string &font_sha256,
        const std::map<std::string, GoldenEntry> &entries)
    {
        std::ofstream output(kGoldenPath, std::ios::binary | std::ios::trunc);
        if (!output)
            return false;
        output << "# xy-vsfilter-libass-regression-v1\n"
               << "baseline_sha=" << baseline_sha << '\n'
               << "fixture_sha256=" << fixture_sha256 << '\n'
               << "font_sha256=" << font_sha256 << '\n'
               << "# id\tcolor_space\tbitmap_count\tmetadata_sha256"
                  "\tvisible_sha256\tcanvas_sha256\n";
        for (const auto &item : entries) {
            const GoldenEntry &entry = item.second;
            output << item.first << '\t'
                   << entry.color_space << '\t'
                   << entry.bitmap_count << '\t'
                   << entry.metadata_sha256 << '\t'
                   << entry.visible_sha256 << '\t'
                   << entry.canvas_sha256 << '\n';
        }
        return output.good();
    }

    void WriteActualSnapshot(const std::string &case_id,
                             const FrameSnapshot &snapshot)
    {
        const std::wstring results = EnvironmentString(L"XY_TEST_RESULTS");
        if (results.empty())
            return;
        const std::wstring filename(case_id.begin(), case_id.end());
        const std::wstring path =
            results + L"\\actual_" + filename + L".bin";
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        if (!output)
            return;

        const uint32_t metadata_size =
            static_cast<uint32_t>(snapshot.metadata.size());
        const uint32_t visible_size =
            static_cast<uint32_t>(snapshot.visible_bytes.size());
        const uint32_t canvas_size =
            static_cast<uint32_t>(snapshot.canvas.bytes.size());
        output.write(reinterpret_cast<const char *>(&metadata_size),
                     sizeof(metadata_size));
        output.write(snapshot.metadata.data(), snapshot.metadata.size());
        output.write(reinterpret_cast<const char *>(&visible_size),
                     sizeof(visible_size));
        output.write(
            reinterpret_cast<const char *>(snapshot.visible_bytes.data()),
            snapshot.visible_bytes.size());
        output.write(reinterpret_cast<const char *>(&canvas_size),
                     sizeof(canvas_size));
        output.write(
            reinterpret_cast<const char *>(snapshot.canvas.bytes.data()),
            snapshot.canvas.bytes.size());
    }

    class LibassRegressionTest : public testing::Test
    {
    protected:
        CCritSec lock_;
        CComPtr<CRenderedTextSubtitle> subtitle_;
        std::vector<BYTE> fixture_bytes_;
        std::vector<BYTE> font_bytes_;

        void SetUp() override
        {
            ASSERT_TRUE(ReadBinaryFile(kFixturePath, &fixture_bytes_))
                << "Run unit_test.exe from the repository root";
            ASSERT_TRUE(ReadBinaryFile(kFontPath, &font_bytes_))
                << "Missing font fixture test/unit_test/fixtures/font1.ttf";

            subtitle_ = DEBUG_NEW CRenderedTextSubtitle(&lock_);
            ASSERT_TRUE(subtitle_ != NULL);
            ASSERT_TRUE(subtitle_->Open(
                fixture_bytes_.data(),
                static_cast<int>(fixture_bytes_.size()),
                DEFAULT_CHARSET,
                _T("CSRI memory subtitles")));
            ASSERT_TRUE(subtitle_->m_ass_context.m_assloaded);

            ass_add_font(
                subtitle_->m_ass_context.m_ass.get(),
                "font1.ttf",
                reinterpret_cast<char *>(font_bytes_.data()),
                static_cast<int>(font_bytes_.size()));
            ass_set_fonts(
                subtitle_->m_ass_context.m_renderer.get(),
                NULL,
                "Pixel Operator Mono",
                ASS_FONTPROVIDER_NONE,
                NULL,
                0);
            subtitle_->m_render_backend = SUBTITLE_RENDER_BACKEND_LIBASS;
        }

        ASS_Image *RawImages(const RenderCase &render_case)
        {
            ass_set_storage_size(
                subtitle_->m_ass_context.m_renderer.get(),
                render_case.width,
                render_case.height);
            ass_set_frame_size(
                subtitle_->m_ass_context.m_renderer.get(),
                render_case.width,
                render_case.height);
            return subtitle_->m_ass_context.RenderImages(render_case.time_ms);
        }

        CComPtr<IXySubRenderFrame> Render(
            const RenderCase &render_case,
            const FormatCase &format,
            int max_bitmap_count)
        {
            EXPECT_HRESULT_SUCCEEDED(
                subtitle_->SetMaxBitmapCount(max_bitmap_count));
            CComPtr<IXySubRenderFrame> frame;
            const RECT target = {
                0, 0, render_case.width, render_case.height
            };
            const SIZE frame_size = {
                render_case.width, render_case.height
            };
            EXPECT_EQ(S_OK, subtitle_->RenderEx(
                &frame,
                format.spd_type,
                target,
                target,
                frame_size,
                static_cast<REFERENCE_TIME>(render_case.time_ms) * 10000,
                kFps));
            EXPECT_TRUE(frame != NULL);
            return frame;
        }
    };
}

TEST(LibassRegressionUtilityTest, FixtureHashTreatsCrLfAsLf)
{
    const std::vector<BYTE> lf = {
        'a', '\n', 'b', '\n'
    };
    const std::vector<BYTE> crlf = {
        'a', '\r', '\n', 'b', '\r', '\n'
    };
    EXPECT_EQ(Sha256NormalizedText(lf), Sha256NormalizedText(crlf));
}

TEST(LibassRegressionUtilityTest, ReturnsFinalLineOnceAndValidatesUtf8)
{
    CTextFile input(CTextFile::UTF8);
    CStringW line;
    for (const char* data : {"last", "last\n", "last\r\n"}) {
        ASSERT_TRUE(input.OpenMemory(data, strlen(data)));
        ASSERT_TRUE(input.ReadString(line));
        EXPECT_TRUE(line == L"last");
        EXPECT_FALSE(input.ReadString(line));
    }
    for (const char* data : {"\xd6\xd0\xce\xc4", "\xe0\x80\x80", "\xed\xa0\x80",
                             "\xf4\x90\x80\x80", "\xe4\xb8"}) {
        ASSERT_TRUE(input.OpenMemory(data, strlen(data)));
        ASSERT_TRUE(input.ReadString(line));
        EXPECT_EQ(CTextFile::DEFAULT_ENCODING, input.GetEncoding());
        EXPECT_EQ(strlen(data), size_t(line.GetLength()));
        EXPECT_FALSE(input.ReadString(line));
    }
    std::string split = std::string(4095, 'a') + "\xe4\xb8\xad";
    ASSERT_TRUE(input.OpenMemory(split.data(), split.size()));
    ASSERT_TRUE(input.ReadString(line));
    EXPECT_EQ(CTextFile::UTF8, input.GetEncoding());
    EXPECT_TRUE(line.Right(1) == L"\u4e2d");
    EXPECT_FALSE(input.ReadString(line));
}

static bool OpenSubRipText(CRenderedTextSubtitle& file, const std::string& script)
{
    CTextFile input(CTextFile::UTF8);
    return input.OpenMemory(script.data(), script.size()) && file.Open(&input, DEFAULT_CHARSET, L"SubRip");
}

TEST(SubRipTest, ReadsShortFieldsAsIntegerMilliseconds)
{
    const std::string script("1\n00:00:01,5 --> 00:00:02.50\nFirst\n\n"
          "2\n00:00:03.05 --> 00:00:04,005\nSecond\n\n"
          "3\n00:00:05 --> 00:00:06\nThird");
    CCritSec lock;
    CRenderedTextSubtitle file(&lock);
    ASSERT_TRUE(OpenSubRipText(file, script));
    EXPECT_EQ(1005, file.TranslateStart(0, 25));
    EXPECT_EQ(2050, file.TranslateEnd(0, 25));
    EXPECT_EQ(3005, file.TranslateStart(1, 25));
    EXPECT_EQ(4005, file.TranslateEnd(1, 25));
    EXPECT_EQ(5000, file.TranslateStart(2, 25));
    EXPECT_EQ(6000, file.TranslateEnd(2, 25));
}

TEST(SubRipTest, AcceptsOptionalNumbersAndKeepsNumericCaptions)
{
    for (const char* number : {"", "2\n"}) {
        const std::string script = std::string("00:00:00,000 --> 00:00:01,000\nFirst\n\n") + number +
              "00:00:02,050 --> 00:00:03,250\n123\nSecond\n\n"
              "3\n00:00:04,000 --> 00:00:05,000\nThird\n\n456";
        CCritSec lock;
        CRenderedTextSubtitle file(&lock);
        ASSERT_TRUE(OpenSubRipText(file, script));
        ASSERT_EQ(4000, file.TranslateStart(2, 25));
        EXPECT_EQ(2050, file.TranslateStart(1, 25));
        EXPECT_EQ(3250, file.TranslateEnd(1, 25));
        EXPECT_TRUE(file.GetStrW(0) == L"First");
        EXPECT_TRUE(file.GetStrW(1) == L"123\nSecond");
        EXPECT_TRUE(file.GetStrW(2) == L"Third\n\n456");
    }
}

TEST(SubRipTest, ConfirmsNumberLinesOnlyAtTheNextTimestamp)
{
    const std::string script("0\n1\n00:00:00,000 --> 00:00:01,000\nFirst\n\n"
          "2\n\n00:00:01,000 --> 00:00:02,000\nSecond\n\n"
          "2\n3\n00:00:02,000 --> 00:00:03,000\nThird\n\n"
          "123\n\n456\nText\n\n789");
    CCritSec lock;
    CRenderedTextSubtitle file(&lock);
    ASSERT_TRUE(OpenSubRipText(file, script));
    ASSERT_EQ(2000, file.TranslateStart(2, 25));
    EXPECT_STREQ(L"First", file.GetStrW(0).GetString());
    EXPECT_STREQ(L"Second", file.GetStrW(1).GetString());
    EXPECT_STREQ(L"Third\n\n123\n\n456\nText\n\n789", file.GetStrW(2).GetString());
}

TEST(LibassRegressionUtilityTest, MemorySourcePreservesBomOffsetsAndEncodingFallback)
{
    CTextFile input(CTextFile::UTF8);
    const char utf16[] = {char(0xff), char(0xfe), 'a', 0, '\n', 0, 'b', 0, '\n', 0};
    ASSERT_TRUE(input.OpenMemory(utf16, sizeof(utf16)));
    EXPECT_EQ(CTextFile::LE16, input.GetEncoding());
    EXPECT_EQ(8u, input.GetLength());
    CStringW line;
    ASSERT_TRUE(input.ReadString(line));
    EXPECT_TRUE(line == L"a");
    EXPECT_EQ(4u, input.GetPosition());
    ASSERT_EQ(0u, input.Seek(0, CFile::begin));
    ASSERT_TRUE(input.ReadString(line));
    EXPECT_TRUE(line == L"a");

    // A no-BOM line containing a non-UTF-8 byte must be reread from its start.
    const char legacy[] = "first\nabc\xff\n";
    ASSERT_TRUE(input.OpenMemory(legacy, sizeof(legacy) - 1));
    ASSERT_TRUE(input.ReadString(line));
    EXPECT_TRUE(line == L"first");
    ASSERT_TRUE(input.ReadString(line));
    EXPECT_EQ(CTextFile::DEFAULT_ENCODING, input.GetEncoding());
    EXPECT_TRUE(line == L"abc\x00ff");
}

namespace
{
    const char kEncodingScriptHeader[] =
        "[Script Info]\nScriptType: v4.00+\n\n[Events]\n"
        "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
        "Dialogue: 0,0:00:00.00,0:00:01.00,Default,,0,0,0,,";

    // Prepends a BOM and writes UTF-16 (unit_size 2) or UTF-32 (unit_size 4).
    std::string EncodeWithBom(const std::u32string &text, int unit_size, bool big_endian)
    {
        std::string bytes;
        const auto put = [&](uint32_t unit) {
            for (int i = 0; i < unit_size; ++i) {
                const int shift = 8 * (big_endian ? unit_size - 1 - i : i);
                bytes.push_back(char((unit >> shift) & 0xff));
            }
        };
        for (const char32_t c : U"\xfeff" + text) {
            if (unit_size == 2 && c >= 0x10000) {
                put(0xd800 + ((c - 0x10000) >> 10));
                put(0xdc00 + ((c - 0x10000) & 0x3ff));
            } else {
                put(c);
            }
        }
        return bytes;
    }

    std::u32string EncodingScript(const std::u32string &dialogue)
    {
        const std::string header(kEncodingScriptHeader);
        return std::u32string(header.begin(), header.end()) + dialogue + U"\n";
    }

    bool LoadAssFileBytes(ASS_Context &context, const std::string &bytes)
    {
        wchar_t folder[MAX_PATH], path[MAX_PATH];
        if (!GetTempPathW(MAX_PATH, folder) || !GetTempFileNameW(folder, L"xye", 0, path)) {
            ADD_FAILURE() << "Cannot create a temporary subtitle";
            return false;
        }
        FILE *file = _wfopen(path, L"wb");
        const bool written = file && fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
        if (file) fclose(file);
        const bool loaded = written && context.LoadASSFile(CString(path));
        DeleteFileW(path);
        EXPECT_TRUE(written) << "Cannot write a temporary subtitle";
        return loaded;
    }
}

class SubtitleFileTest : public testing::Test
{
protected:
    wchar_t path[MAX_PATH] = {};
    void SetUp() override
    {
        wchar_t folder[MAX_PATH];
        ASSERT_TRUE(GetTempPathW(MAX_PATH, folder));
        ASSERT_TRUE(GetTempFileNameW(folder, L"xyt", 0, path));
    }
    void TearDown() override
    {
        DeleteFileW(path);
        DeleteFileW(CString(path) + L".ass");
        DeleteFileW(CString(path) + L".ass.style");
        DeleteFileW(CString(path) + L".style");
    }

    void Write(const std::string& text)
    {
        std::ofstream file(path, std::ios::binary);
        file << text;
        file.close();
        ASSERT_TRUE(file.good());
    }
};

TEST_F(SubtitleFileTest, ReportsIncompleteDialogueAndClearsErrorOnRetry)
{
    const std::string valid =
        "[Script Info]\nScriptType: v4.00+\n[Events]\n"
        "Dialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,Hello\n";
    Write(valid + "Dialogue: 0,0:00:04.00,\n");
    CCritSec lock;
    CRenderedTextSubtitle file(&lock);
    CString error;
    EXPECT_FALSE(file.Open(path, DEFAULT_CHARSET, CString(), &error));
    EXPECT_NE(-1, error.Find(L"line 5"));
    EXPECT_TRUE(file.IsEmpty());

    Write(valid);
    ASSERT_TRUE(file.Open(path, DEFAULT_CHARSET, CString(), &error));
    EXPECT_TRUE(error.IsEmpty());
    EXPECT_FALSE(file.IsEmpty());
}

TEST_F(SubtitleFileTest, DeferredAssKeepsPostEventsStylesAndSidecarSettings)
{
    const CString ass = CString(path) + L".ass";
    {
        std::ofstream file(ass.GetString(), std::ios::binary);
        file <<
            "[Script Info]\n"
            "ScriptType: v4.00+\n"
            "PlayResX: 1280\n"
            "PlayResY: 720\n"
            "WrapStyle: 2\n"
            "\n"
            "[Events]\n"
            "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
            "Dialogue: 0,0:00:01.00,0:00:02.00,Late,,0,0,0,,late style\n"
            "\n"
            "[V4+ Styles]\n"
            "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
            "Style: Late,Pixel Operator Mono,31,&H00FFFFFF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,2,0,2,10,10,10,1\n";
    }
    {
        std::ofstream sidecar((ass + L".style").GetString(), std::ios::binary);
        sidecar <<
            "[Script Info]\n"
            "PlayResX: 640\n"
            "PlayResY: 360\n"
            "WrapStyle: 1\n"
            "\n"
            "[V4+ Styles]\n"
            "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
            "Style: Side,Pixel Operator Mono,22,&H00FFFFFF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,2,0,2,10,10,10,1\n";
    }

    CCritSec lock;
    CRenderedTextSubtitle file(&lock);
    file.m_render_backend = SUBTITLE_RENDER_BACKEND_LIBASS;
    ASSERT_TRUE(file.Open(ass, DEFAULT_CHARSET));
    const STSSegment* segment = file.SearchSubs(1500, kFps);
    ASSERT_TRUE(segment != nullptr);
    ASSERT_EQ(1u, segment->subs.GetCount());
    EXPECT_STREQ(L"late style", file.GetStrW(segment->subs[0]).GetString());

    STSStyle* late = nullptr;
    ASSERT_TRUE(file.m_styles.Lookup(_T("Late"), late));
    EXPECT_DOUBLE_EQ(31.0, late->fontSize);
    STSStyle* side = nullptr;
    ASSERT_TRUE(file.m_styles.Lookup(_T("Side"), side));
    EXPECT_DOUBLE_EQ(22.0, side->fontSize);
    EXPECT_EQ(640, file.m_dstScreenSize.cx);
    EXPECT_EQ(360, file.m_dstScreenSize.cy);
    EXPECT_EQ(1, file.m_defaultWrapStyle);

    {
        std::ofstream sidecar((ass + L".style").GetString(), std::ios::app);
        sidecar << "\n[Events]\nScriptType: v4.00+\n"
            "Dialogue: 0,0:00:01.00,0:00:02.00,Side,,0,0,0,,sidecar dialogue\n";
    }
    ASSERT_TRUE(file.Open(ass, DEFAULT_CHARSET));
    segment = file.SearchSubs(1500, kFps);
    ASSERT_TRUE(segment != nullptr);
    ASSERT_EQ(2u, segment->subs.GetCount());
    EXPECT_STREQ(L"late style", file.GetStrW(segment->subs[0]).GetString());
    EXPECT_STREQ(L"sidecar dialogue", file.GetStrW(segment->subs[1]).GetString());
}

TEST_F(SubtitleFileTest, DeferredAssMalformedEventRollsBackWithoutOverwritingSidecar)
{
    const CString ass = CString(path) + L".ass";
    {
        std::ofstream file(ass.GetString(), std::ios::binary);
        file <<
            "[Script Info]\n"
            "ScriptType: v4.00+\n"
            "PlayResX: 1280\n"
            "PlayResY: 720\n"
            "\n"
            "[V4+ Styles]\n"
            "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
            "Style: Good,Pixel Operator Mono,25,&H00FFFFFF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,2,0,2,10,10,10,1\n"
            "\n"
            "[Events]\n"
            "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
            "Dialogue: 0,0:00:01.00,0:00:02.00,Good,,0,0,0,,kept\n"
            "Dialogue: 0,0:00:04.00,\n";
    }
    {
        std::ofstream sidecar((ass + L".style").GetString(), std::ios::binary);
        sidecar <<
            "[Script Info]\n"
            "PlayResX: 640\n"
            "PlayResY: 360\n"
            "\n"
            "[V4+ Styles]\n"
            "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
            "Style: Side,Pixel Operator Mono,22,&H00FFFFFF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,2,0,2,10,10,10,1\n";
    }

    CCritSec lock;
    CRenderedTextSubtitle file(&lock);
    file.m_render_backend = SUBTITLE_RENDER_BACKEND_LIBASS;
    ASSERT_TRUE(file.Open(ass, DEFAULT_CHARSET));
    EXPECT_EQ(nullptr, file.SearchSubs(1500, kFps));
    EXPECT_TRUE(file.IsEmpty());
    EXPECT_EQ(nullptr, file.SearchSubs(1500, kFps));

    STSStyle* good = nullptr;
    ASSERT_TRUE(file.m_styles.Lookup(_T("Good"), good));
    EXPECT_DOUBLE_EQ(25.0, good->fontSize);
    STSStyle* side = nullptr;
    ASSERT_TRUE(file.m_styles.Lookup(_T("Side"), side));
    EXPECT_DOUBLE_EQ(22.0, side->fontSize);
    EXPECT_EQ(640, file.m_dstScreenSize.cx);
    EXPECT_EQ(360, file.m_dstScreenSize.cy);
}

TEST_F(SubtitleFileTest, FrameBoundariesAndDefaultRateGaps)
{
    int64_t ticks;
    ASSERT_TRUE(FrameTimestamp(41, 25, nullptr, ticks));
    EXPECT_EQ(16400000, ticks);
    Write("# timecode format v1\nAssume 20\n0,49,25\n\n# gap\n52,53,10\n");
    auto times = GetVFRTranslator(path);
    ASSERT_TRUE(times);
    ASSERT_TRUE(FrameTimestamp(25, 20, times.get(), ticks));
    EXPECT_EQ(10000000, ticks);
    EXPECT_DOUBLE_EQ(2.05, times->TimeStampFromFrameNumber(51));
    EXPECT_DOUBLE_EQ(2.1, times->TimeStampFromFrameNumber(52));
    EXPECT_DOUBLE_EQ(2.3, times->TimeStampFromFrameNumber(54));

    Write("# timestamp format v2\n0\n1640 \n");
    times = GetVFRTranslator(path);
    ASSERT_TRUE(times);
    ASSERT_TRUE(FrameTimestamp(1, 0, times.get(), ticks));
    EXPECT_EQ(16400000, ticks);
}

TEST_F(SubtitleFileTest, TimecodesAllowDelimitedComments)
{
    Write("# timecode format v1 # generated\nAssume 25 # default\n0,1,50\t# fast\n");
    auto times = GetVFRTranslator(path);
    ASSERT_TRUE(times);
    EXPECT_DOUBLE_EQ(0.08, times->TimeStampFromFrameNumber(3));

    Write("# timestamp format v2\t# milliseconds\n0 # start\n  # skip\n40.5\t# frame 1\n");
    times = GetVFRTranslator(path);
    ASSERT_TRUE(times);
    EXPECT_DOUBLE_EQ(0.0405, times->TimeStampFromFrameNumber(1));
}

TEST(SubtitleSearchTest, MatchesExtensionlessVideoAndRespectsConfiguredOrder)
{
    EXPECT_TRUE(SubtitleSearchBase(L"C:\\video.dir\\film") == L"C:\\video.dir\\film");
    EXPECT_TRUE(SubtitleSearchBase(L"video.dir/film.part.mkv") == L"video.dir/film.part");
    EXPECT_TRUE(SubtitleSearchBase(L".hidden") == L".hidden");
    CAtlArray<CString> paths;
    paths.Add(L".");
    CAtlArray<SubFile> files;
    GetSubFileNames(L"test\\31", paths, L" SUB ; ; iDx ; sub ", files);
    ASSERT_EQ(2u, files.GetCount());
    EXPECT_TRUE(files[0].full_file_name == L"test\\31.sub");
    EXPECT_TRUE(files[1].full_file_name == L"test\\31.idx");
    GetSubFileNames(L"test\\31.mkv", paths, L" IDX ", files);
    ASSERT_EQ(1u, files.GetCount());
    EXPECT_TRUE(files[0].full_file_name == L"test\\31.idx");
}

TEST_F(SubtitleFileTest, SubtitleSearchIgnoresDirectoriesWithSubtitleExtensions)
{
    const CString media = CString(path) + L".mkv";
    const CString directory = CString(path) + L".srt";
    CAtlArray<CString> paths;
    paths.Add(L".");
    CAtlArray<SubFile> files;
    ASSERT_TRUE(CreateDirectoryW(directory, nullptr));
    GetSubFileNames(media, paths, L"srt", files);
    EXPECT_TRUE(RemoveDirectoryW(directory));
    EXPECT_EQ(0u, files.GetCount());
}

TEST_F(SubtitleFileTest, RejectsMalformedTimecodes)
{
    for (const char* data : {"1\nAssume 25\n0,100,abc", "1\nAssume 25junk",
                             "1\nAssume 25\n0,100,30junk", "2\n0\n1000abc",
                             "2\n0\n40#junk", "2\n0\n40 junk # note", "20\n0\n40",
                             "2 extra\n0\n40", "2\n0\n40\n20 # backwards"}) {
        Write(std::string("# timecode format v") + data + "\n");
        EXPECT_FALSE(GetVFRTranslator(path)) << data;
    }
}

TEST_F(SubtitleFileTest, ReloadKeepsMicroDvdCharset)
{
    CCritSec lock;
    CRenderedTextSubtitle file(&lock);
    // The second byte of this Shift-JIS character is also the line separator.
    Write("{0}{50}a\x81\x7c" "b|c\n");
    ASSERT_TRUE(file.Open(path, SHIFTJIS_CHARSET));
    ASSERT_FALSE(file.IsEmpty());
    const CStringW original = file.GetStrWA(0, true);
    ASSERT_NE(-1, original.Find(L"|b\\Nc"));
    ASSERT_EQ(S_OK, file.Reload());
    ASSERT_FALSE(file.IsEmpty());
    EXPECT_STREQ(original.GetString(), file.GetStrWA(0, true).GetString());
}

TEST_F(SubtitleFileTest, ReloadRestoresScriptDefaults)
{
    CCritSec lock;
    CRenderedTextSubtitle file(&lock);
    const std::string script = std::string(kEncodingScriptHeader) + "test\n";
    std::string custom = script;
    custom.insert(custom.find("[Events]"), "WrapStyle: 2\nCollisions: Reverse\nScaledBorderAndShadow: yes\n");
    Write(custom);
    ASSERT_TRUE(file.Open(path, SHIFTJIS_CHARSET));
    ASSERT_EQ(2, file.m_defaultWrapStyle);
    ASSERT_EQ(1, file.m_collisions);
    ASSERT_TRUE(file.m_fScaledBAS);
    Write(script);
    ASSERT_EQ(S_OK, file.Reload());
    EXPECT_EQ(0, file.m_defaultWrapStyle);
    EXPECT_EQ(0, file.m_collisions);
    EXPECT_FALSE(file.m_fScaledBAS);
}

TEST(LibassFileEncodingTest, DecodesBomMarkedUnicode)
{
    const char expected[] = "\xc3\xa9\xf0\x9f\x98\x80";
    const std::u32string script = EncodingScript(U"\u00e9\U0001f600");
    const struct
    {
        const char *name;
        std::string bytes;
    } cases[] = {
        { "UTF-8", std::string("\xef\xbb\xbf") + kEncodingScriptHeader + expected + "\n" },
        { "UTF-16LE", EncodeWithBom(script, 2, false) },
        { "UTF-16BE", EncodeWithBom(script, 2, true) },
        { "UTF-32LE", EncodeWithBom(script, 4, false) },
        { "UTF-32BE", EncodeWithBom(script, 4, true) },
    };
    for (const auto &c : cases) {
        SCOPED_TRACE(c.name);
        STSStyle style;
        ASS_Context context(style);
        ASSERT_TRUE(LoadAssFileBytes(context, c.bytes));
        ASSERT_EQ(1, context.m_track->n_events);
        EXPECT_STREQ(expected, context.m_track->events[0].Text);
    }
}

TEST(LibassFileEncodingTest, OpensUtf32WithBothBackendsAndClearsFileTrack)
{
    for (bool bigEndian : {false, true}) {
        auto bytes = EncodeWithBom(EncodingScript(U"text"), 4, bigEndian);
        CCritSec lock;
        CRenderedTextSubtitle subtitle(&lock);
        subtitle.SetRenderBackend(SUBTITLE_RENDER_BACKEND_LIBASS);
        ASSERT_TRUE(subtitle.Open(reinterpret_cast<BYTE*>(bytes.data()), static_cast<int>(bytes.size()),
            DEFAULT_CHARSET, L"CSRI memory subtitles"));
        EXPECT_EQ(SUBTITLE_RENDER_BACKEND_LIBASS, subtitle.ActualRenderBackend());
        subtitle.SetRenderBackend(SUBTITLE_RENDER_BACKEND_VSFILTER);
        ASSERT_FALSE(subtitle.IsEmpty());
        EXPECT_STREQ(L"text", subtitle.GetStrW(0).GetString());
        subtitle.Empty();
        subtitle.SetRenderBackend(SUBTITLE_RENDER_BACKEND_LIBASS);
        EXPECT_FALSE(subtitle.HasAssSource());
        EXPECT_EQ(SUBTITLE_RENDER_BACKEND_VSFILTER, subtitle.ActualRenderBackend());

        subtitle.SetRenderBackend(SUBTITLE_RENDER_BACKEND_VSFILTER);
        ASSERT_TRUE(subtitle.Open(reinterpret_cast<BYTE*>(bytes.data()), static_cast<int>(bytes.size()),
            DEFAULT_CHARSET, L"CSRI memory subtitles"));
        EXPECT_FALSE(subtitle.m_ass_context.m_assloaded);
        subtitle.SetRenderBackend(SUBTITLE_RENDER_BACKEND_LIBASS);
        EXPECT_EQ(SUBTITLE_RENDER_BACKEND_LIBASS, subtitle.ActualRenderBackend());
    }
}

// Invalid text fails to load in libass, so the legacy parser handles it.
TEST(LibassFileEncodingTest, RejectsInvalidText)
{
    const std::u32string lone_surrogate = EncodingScript(U"a") + char32_t(0xd800);
    // UTF-32 must not contain surrogates at all, even a pair that would form
    // a valid UTF-16 sequence.
    const std::u32string paired_surrogates =
        EncodingScript(U"a") + char32_t(0xd83d) + char32_t(0xde00);
    const std::u32string above_unicode = EncodingScript(U"a") + char32_t(0x110000);
    const struct
    {
        const char *name;
        std::string bytes;
    } cases[] = {
        { "GBK without BOM", std::string(kEncodingScriptHeader) + "\xd6\xd0\xce\xc4\n" },
        { "UTF-16LE lone surrogate", EncodeWithBom(lone_surrogate, 2, false) },
        { "UTF-32BE lone surrogate", EncodeWithBom(lone_surrogate, 4, true) },
        { "UTF-32LE paired surrogates", EncodeWithBom(paired_surrogates, 4, false) },
        { "UTF-32BE paired surrogates", EncodeWithBom(paired_surrogates, 4, true) },
        { "UTF-32LE above U+10FFFF", EncodeWithBom(above_unicode, 4, false) },
        { "UTF-16LE odd length", EncodeWithBom(EncodingScript(U"a"), 2, false) + "x" },
        { "UTF-32LE truncated unit", EncodeWithBom(EncodingScript(U"a"), 4, false) + "xy" },
    };
    for (const auto &c : cases) {
        SCOPED_TRACE(c.name);
        STSStyle style;
        ASS_Context context(style);
        EXPECT_FALSE(LoadAssFileBytes(context, c.bytes));
    }
}

TEST_F(LibassRegressionTest, DeferredEventsUseOriginalSourceAfterFileRemoval)
{
    wchar_t folder[MAX_PATH], temp[MAX_PATH];
    ASSERT_NE(0u, GetTempPathW(MAX_PATH, folder));
    ASSERT_NE(0u, GetTempFileNameW(folder, L"xyr", 0, temp));
    CStringW path = CStringW(temp) + L".ass";
    ASSERT_TRUE(DeleteFileW(temp));
    ASSERT_TRUE(CopyFileW(kFixturePath, path, TRUE));

    CRenderedTextSubtitle file(&lock_);
    file.m_render_backend = SUBTITLE_RENDER_BACKEND_LIBASS;
    const bool opened = file.Open(path, DEFAULT_CHARSET);
    ASSERT_TRUE(DeleteFileW(path));
    ASSERT_TRUE(opened);
    ASSERT_TRUE(file.m_ass_context.HasEvents());
    file.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    const auto* actual = file.SearchSubs(1500, kFps);
    const auto* expected = subtitle_->SearchSubs(1500, kFps);
    ASSERT_TRUE(actual != nullptr);
    ASSERT_TRUE(expected != nullptr);
    ASSERT_EQ(expected->subs.GetCount(), actual->subs.GetCount());
    for (size_t i = 0; i < expected->subs.GetCount(); ++i)
        EXPECT_TRUE(subtitle_->GetStrW(expected->subs[i], true) == file.GetStrW(actual->subs[i], true));
}

TEST_F(LibassRegressionTest, FileAndMemoryInputsProvideTheSameLegacyEvents)
{
    CRenderedTextSubtitle file(&lock_);
    file.m_render_backend = SUBTITLE_RENDER_BACKEND_LIBASS;
    ASSERT_TRUE(file.Open(kFixturePath, DEFAULT_CHARSET));
    ASSERT_FALSE(file.IsEmpty());
    ASSERT_FALSE(subtitle_->IsEmpty());

    // Memory input cannot reopen its temporary file. A lookup on either
    // source must still yield the same events, including on a second pass.
    for (int ms : {1500, 2500, 3500, 1500}) {
        SCOPED_TRACE(ms);
        const auto* expected = subtitle_->SearchSubs(ms, kFps);
        const auto* actual = file.SearchSubs(ms, kFps);
        ASSERT_TRUE(expected != nullptr);
        ASSERT_TRUE(actual != nullptr);
        EXPECT_EQ(expected->start, actual->start);
        EXPECT_EQ(expected->end, actual->end);
        ASSERT_EQ(expected->subs.GetCount(), actual->subs.GetCount());
        for (size_t i = 0; i < actual->subs.GetCount(); ++i)
            EXPECT_EQ(expected->subs[i], actual->subs[i]);
    }
}

TEST_F(LibassRegressionTest, DeinitInvalidatesRgbRangeCache)
{
    const RenderCase render_case = { 640, 360, 1500 };
    for (const int limit : { 1, 16 }) {
        subtitle_->m_render_settings.tv_level = false;
        CComPtr<IXySubRenderFrame> previous = Render(render_case, kFormats[0], limit);
        ASSERT_TRUE(previous != NULL);
        subtitle_->Deinit();
        subtitle_->m_render_settings.tv_level = true;

        CComPtr<IXySubRenderFrame> frame;
        const RECT target = { 0, 0, render_case.width, render_case.height };
        const SIZE size = { render_case.width, render_case.height };
        EXPECT_EQ(S_OK, subtitle_->RenderEx(
            &frame, MSP_RGBA, target, target, size, 15000000, kFps));
        if (frame) {
            EXPECT_NE(previous.p, frame.p);
            const Canvas expected = CompositeReference(
                RawImages(render_case), render_case.width, render_case.height, XY_CS_ARGB, subtitle_->m_render_settings);
            EXPECT_TRUE(CanvasEquals(expected,
                CaptureFrame(frame, render_case.width, render_case.height), "range_after_Deinit"));
        } else {
            ADD_FAILURE() << "No frame after Deinit";
        }
    }
}

TEST_F(LibassRegressionTest, EmptyFrameResizeUpdatesOutputAndClipRects)
{
    for (const FormatCase &format : kFormats) {
        const RenderCase initial_case = { 640, 360, 500 };
        CComPtr<IXySubRenderFrame> previous = Render(initial_case, format, 1);
        ASSERT_TRUE(previous != NULL);
        const RECT target = { 0, 0, 1280, 720 };
        const SIZE size = { 1280, 720 };
        CComPtr<IXySubRenderFrame> frame;
        ASSERT_EQ(S_OK, subtitle_->RenderEx(
            &frame, format.spd_type, target, target, size, 5000000, kFps));
        ASSERT_TRUE(frame != NULL);
        RECT output = {}, clip = {};
        ASSERT_HRESULT_SUCCEEDED(frame->GetOutputRect(&output));
        ASSERT_HRESULT_SUCCEEDED(frame->GetClipRect(&clip));
        EXPECT_TRUE(EqualRect(&target, &output));
        EXPECT_TRUE(EqualRect(&target, &clip));
        int count = -1;
        ASSERT_HRESULT_SUCCEEDED(frame->GetBitmapCount(&count));
        EXPECT_EQ(0, count);
    }
}

// Consumers such as FrankyRenderer report rects in window coordinates, e.g. a
// pillarboxed 4:3 video. A zoomed video can start left of or above the window.
namespace
{
    const POINT kVideoOffsets[] = { { 480, 40 }, { 481, 41 }, { -37, -23 } };

    CRect OffsetVideo(SIZE size, POINT offset)
    {
        return CRect(CPoint(0, 0), size) + offset;
    }

    CRect WithBars(CRect video)
    {
        video.InflateRect(40, 30, 50, 20);
        return video;
    }
}

// The frame for an offset video must be the origin-based frame translated.
TEST_F(LibassRegressionTest, VideoOffsetTranslatesFrameAndRects)
{
    const RenderCase render_case = { 640, 360, 3500 };
    const SIZE size = { render_case.width, render_case.height };
    for (const int limit : { 1, 16 }) {
        SCOPED_TRACE(limit);
        const std::vector<BitmapCopy> expected =
            CopyBitmaps(Render(render_case, kFormats[0], limit));
        ASSERT_FALSE(expected.empty());
        for (const POINT offset : kVideoOffsets) {
            SCOPED_TRACE(testing::Message() << offset.x << ',' << offset.y);
            const CRect video = OffsetVideo(size, offset);
            // libass does not move lines into black bars, so a larger target is unused.
            for (const CRect &target : { video, WithBars(video) }) {
                CComPtr<IXySubRenderFrame> frame;
                ASSERT_EQ(S_OK, subtitle_->RenderEx(
                    &frame, MSP_RGBA, video, target, size,
                    static_cast<REFERENCE_TIME>(render_case.time_ms) * 10000, kFps));
                ASSERT_TRUE(frame != NULL);
                ExpectFrameRects(frame, video, video);
                ExpectTranslated(expected, CopyBitmaps(frame), offset.x, offset.y);
            }
        }
    }
}

// libass reports no change for another render at the same time, so only the
// frame config tells an offset-only change apart.
TEST_F(LibassRegressionTest, EmptyFrameOffsetChangeUpdatesOutputAndClipRects)
{
    const RenderCase render_case = { 640, 360, 500 };
    const SIZE size = { render_case.width, render_case.height };
    const CRect origin(CPoint(0, 0), size);
    for (const FormatCase &format : { kFormats[0], kFormats[1] }) {
        SCOPED_TRACE(format.name);
        CComPtr<IXySubRenderFrame> origin_frame = Render(render_case, format, 1);
        ASSERT_TRUE(origin_frame != NULL);
        for (const POINT offset : kVideoOffsets) {
            SCOPED_TRACE(testing::Message() << offset.x << ',' << offset.y);
            const CRect video = OffsetVideo(size, offset);
            CComPtr<IXySubRenderFrame> frame;
            ASSERT_EQ(S_OK, subtitle_->RenderEx(
                &frame, format.spd_type, video, video, size,
                static_cast<REFERENCE_TIME>(render_case.time_ms) * 10000, kFps));
            ASSERT_TRUE(frame != NULL);
            ExpectFrameRects(frame, video, video);
            EXPECT_TRUE(CopyBitmaps(frame).empty());
        }
        ExpectFrameRects(origin_frame, origin, origin);
        EXPECT_TRUE(CopyBitmaps(origin_frame).empty());
    }
}

TEST(SubtitleRenderBackendTest, RemovedCsriSelectionFallsBackToLibass)
{
    EXPECT_EQ(SUBTITLE_RENDER_BACKEND_LIBASS, NormalizeBackend(0));
    EXPECT_EQ(SUBTITLE_RENDER_BACKEND_VSFILTER, NormalizeBackend(1));
    EXPECT_EQ(SUBTITLE_RENDER_BACKEND_LIBASS, NormalizeBackend(2));
}

TEST(LegacyRendererRectTest, DelayedJitterKeepsTickingAfterTransformEnds)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.SetRenderBackend(SUBTITLE_RENDER_BACKEND_VSFILTER);
    renderer.SetVsFilterCompatibilityMode(VSFILTER_COMPATIBILITY_MOD);
    const CSize size(640, 360);
    const CRect video(CPoint(0, 0), size);
    renderer.m_dstScreenSize = size;
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(L"{\\pos(100,100)\\t(500,1000,\\jitter(20,20,20,20,100,32))}Hello", true, 0, 3000);
    renderer.Sort();
    auto snapshot = [&](int ms) {
        CComPtr<IXySubRenderFrame> frame;
        EXPECT_EQ(S_OK, renderer.RenderEx(&frame, MSP_RGBA, video, video, size, ms * 10000LL, 25));
        EXPECT_TRUE(frame != nullptr);
        return frame ? CaptureFrame(frame, size.cx, size.cy).canvas.bytes : std::vector<BYTE>();
    };
    snapshot(0);
    const auto first = snapshot(1000);
    const auto later = snapshot(1500);
    EXPECT_NE(first, later);
    renderer.Deinit();
    EXPECT_EQ(later, snapshot(1500));
}

TEST(LegacyRendererRectTest, VideoOffsetTranslatesFrameAndMovesLinesIntoBars)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    const CSize size(640, 360);
    renderer.m_dstScreenSize = size;
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(L"{\\an1}Left", true, 0, 1000);
    renderer.Add(L"{\\an3}Right", true, 0, 1000);
    renderer.Add(L"{\\an8}Top", true, 0, 1000);
    renderer.Add(L"{\\an1}BottomLeft", true, 1000, 2000);
    renderer.Add(L"{\\an9}TopRight", true, 2000, 3000);
    renderer.Add(L"{\\an5}Middle", true, 3000, 4000);
    // Positioned and clipped lines stay in the video, even with bars.
    renderer.Add(L"{\\pos(100,100)}Pos", true, 4000, 5000);
    renderer.Add(L"{\\move(50,200,150,220)}Move", true, 4000, 5000);
    renderer.Add(L"{\\an1\\clip(0,0,330,360)}Clipped", true, 4000, 5000);
    renderer.Add(L"{\\an9\\iclip(0,0,10,10)}Inverse", true, 4000, 5000);
    renderer.Sort();
    auto render = [&](const CRect &video, const CRect &target, int ms) {
        CComPtr<IXySubRenderFrame> frame;
        EXPECT_EQ(S_OK, renderer.RenderEx(&frame, MSP_RGBA, video, target, size, ms * 10000LL, 25));
        EXPECT_TRUE(frame != NULL);
        return frame;
    };
    const CRect origin(CPoint(0, 0), size);
    // The video's bars are 40 left, 30 above, 50 right and 20 below. Lines at
    // 500 ms move in different directions, so only their offset is checked.
    const struct { int ms; bool bars; int dx, dy; } cases[] = {
        { 500, false, 0, 0 }, { 1500, true, -40, 20 }, { 2500, true, 50, -30 },
        { 3500, true, 0, 0 }, { 4500, true, 0, 0 },
    };
    for (const auto &c : cases) {
        SCOPED_TRACE(c.ms);
        const std::vector<BitmapCopy> expected = CopyBitmaps(render(origin, origin, c.ms));
        ASSERT_FALSE(expected.empty());
        for (const POINT offset : kVideoOffsets) {
            SCOPED_TRACE(testing::Message() << offset.x << ',' << offset.y);
            const CRect video = OffsetVideo(size, offset);
            CComPtr<IXySubRenderFrame> frame = render(video, video, c.ms);
            ASSERT_TRUE(frame != NULL);
            ExpectFrameRects(frame, video, video);
            ExpectTranslated(expected, CopyBitmaps(frame), offset.x, offset.y);
            if (!c.bars)
                continue;

            const CRect target = WithBars(video);
            frame = render(video, target, c.ms);
            ASSERT_TRUE(frame != NULL);
            ExpectFrameRects(frame, video, target);
            ExpectTranslated(expected, CopyBitmaps(frame), offset.x + c.dx, offset.y + c.dy);
        }
    }
}

// Frame rects used to live in a creator shared by all renderers and were only
// refreshed when a renderer re-initialized.
TEST(LegacyRendererRectTest, FrameRectsDoNotLeakBetweenRenderers)
{
    CCritSec lock;
    CRenderedTextSubtitle first(&lock), second(&lock);
    for (CRenderedTextSubtitle *renderer : { &first, &second }) {
        renderer->m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
        renderer->m_dstScreenSize = CSize(640, 360);
        renderer->CreateDefaultStyle(DEFAULT_CHARSET);
        renderer->Add(L"One", true, 0, 500);
        renderer->Add(L"Two", true, 500, 1000);
        renderer->Sort();
    }
    const SIZE size = { 640, 360 };
    const CRect first_video(480, 40, 1120, 400);
    const CRect second_video(0, 0, 1280, 720);
    auto render = [&](CRenderedTextSubtitle &renderer, const CRect &video, int ms) {
        CComPtr<IXySubRenderFrame> frame;
        EXPECT_EQ(S_OK, renderer.RenderEx(&frame, MSP_RGBA, video, video, size, ms * 10000LL, 25));
        EXPECT_TRUE(frame != NULL);
        return frame;
    };
    render(first, first_video, 100);
    render(second, second_video, 100);
    CComPtr<IXySubRenderFrame> frame = render(first, first_video, 600);
    ASSERT_TRUE(frame != NULL);
    ExpectFrameRects(frame, first_video, first_video);
}

TEST_F(LibassRegressionTest, BitmapIdsChangeAfterSameTimestampResize)
{
    const RenderCase initial_case = { 640, 360, 1500 };
    for (const int limit : { 1, 16 }) {
        CComPtr<IXySubRenderFrame> previous = Render(initial_case, kFormats[0], limit);
        ASSERT_TRUE(previous != NULL);
        const RECT target = { 0, 0, 1280, 720 };
        const SIZE size = { 1280, 720 };
        CComPtr<IXySubRenderFrame> frame;
        ASSERT_EQ(S_OK, subtitle_->RenderEx(
            &frame, MSP_RGBA, target, target, size, 15000000, kFps));
        ASSERT_TRUE(frame != NULL);
        EXPECT_NE(CaptureFrame(previous, initial_case.width, initial_case.height).visible_bytes,
                  CaptureFrame(frame, size.cx, size.cy).visible_bytes);
        ULONGLONG old_id = 0, new_id = 0;
        ASSERT_HRESULT_SUCCEEDED(previous->GetBitmap(0, &old_id, NULL, NULL, NULL, NULL));
        ASSERT_HRESULT_SUCCEEDED(frame->GetBitmap(0, &new_id, NULL, NULL, NULL, NULL));
        EXPECT_NE(old_id, new_id);
        CComPtr<IXySubRenderFrame> wrapped_previous =
            new XySubRenderFrameWrapper2(previous, 42);
        CComPtr<IXySubRenderFrame> wrapped_frame =
            new XySubRenderFrameWrapper2(frame, 42);
        ASSERT_HRESULT_SUCCEEDED(wrapped_previous->GetBitmap(0, &old_id, NULL, NULL, NULL, NULL));
        ASSERT_HRESULT_SUCCEEDED(wrapped_frame->GetBitmap(0, &new_id, NULL, NULL, NULL, NULL));
        EXPECT_NE(old_id, new_id);
    }
}

TEST_F(LibassRegressionTest, CachedFramesMatchRequestedColorSpace)
{
    for (const RenderCase render_case : { RenderCase{640, 360, 1500},
                                           RenderCase{640, 360, 500} }) {
        for (const int max_bitmap_count : { 1, 16 }) {
            for (const FormatCase &source : kFormats) {
                for (const FormatCase &target_format : kFormats) {
                    const std::string case_id =
                        std::string(source.name) + "_to_" +
                        CaseId(render_case, target_format, max_bitmap_count);
                    SCOPED_TRACE(case_id);
                    CComPtr<IXySubRenderFrame> previous =
                        Render(render_case, source, max_bitmap_count);
                    ASSERT_TRUE(previous != NULL);

                    CComPtr<IXySubRenderFrame> frame;
                    const RECT target = { 0, 0, render_case.width, render_case.height };
                    const SIZE size = { render_case.width, render_case.height };
                    const REFERENCE_TIME time =
                        static_cast<REFERENCE_TIME>(render_case.time_ms) * 10000;
                    ASSERT_EQ(S_OK, subtitle_->RenderEx(
                        &frame, target_format.spd_type, target, target, size, time, kFps));
                    ASSERT_TRUE(frame != NULL);
                    int color_space = -1;
                    ASSERT_HRESULT_SUCCEEDED(frame->GetXyColorSpace(&color_space));
                    ASSERT_EQ(static_cast<int>(target_format.color_space), color_space);

                    ASS_Image *images = RawImages(render_case);
                    const Canvas expected = CompositeReference(
                        images, render_case.width, render_case.height,
                        target_format.color_space);
                    const FrameSnapshot actual =
                        CaptureFrame(frame, render_case.width, render_case.height);
                    EXPECT_TRUE(CanvasEquals(expected, actual, case_id));

                    CComPtr<IXySubRenderFrame> cached;
                    ASSERT_EQ(S_OK, subtitle_->RenderEx(
                        &cached, target_format.spd_type, target, target, size, time, kFps));
                    EXPECT_EQ(frame.p, cached.p);
                    if (source.color_space == target_format.color_space)
                        EXPECT_EQ(previous.p, frame.p);
                }
            }
        }
    }
}

TEST_F(LibassRegressionTest, EmptyFramesClearPreviouslyRenderedSubtitles)
{
    const RenderCase visible = { 640, 360, 2500 };
    const RenderCase empty = { 640, 360, 500 };
    ASSERT_TRUE(RawImages(empty) == NULL);

    for (const FormatCase &format : kFormats) {
        for (const int max_bitmap_count : { 1, 16 }) {
            SCOPED_TRACE(CaseId(empty, format, max_bitmap_count));
            CComPtr<IXySubRenderFrame> previous =
                Render(visible, format, max_bitmap_count);
            ASSERT_TRUE(previous != NULL);
            int count = 0;
            ASSERT_HRESULT_SUCCEEDED(previous->GetBitmapCount(&count));
            ASSERT_GT(count, 0);

            // Keep the cached frame intact to exercise visible-to-empty cache invalidation
            // and a second request for the same empty frame.
            for (int repeat = 0; repeat < 2; ++repeat) {
                CComPtr<IXySubRenderFrame> frame;
                const RECT target = { 0, 0, empty.width, empty.height };
                const SIZE size = { empty.width, empty.height };
                ASSERT_EQ(S_OK, subtitle_->RenderEx(
                    &frame, format.spd_type, target, target, size,
                    static_cast<REFERENCE_TIME>(empty.time_ms) * 10000, kFps));
                ASSERT_TRUE(frame != NULL);
                ASSERT_HRESULT_SUCCEEDED(frame->GetBitmapCount(&count));
                EXPECT_EQ(0, count);
                int color_space = -1;
                ASSERT_HRESULT_SUCCEEDED(frame->GetXyColorSpace(&color_space));
                EXPECT_EQ(static_cast<int>(format.color_space), color_space);
            }
        }
    }
}

TEST_F(LibassRegressionTest, OverlapExercisesSimdAndScalarTail)
{
    const RenderCase overlap = { 640, 360, 2500 };
    ASS_Image *images = RawImages(overlap);
    ASSERT_TRUE(images != NULL);

    bool overlap_in_simd = false;
    bool overlap_in_tail = false;
    std::ostringstream image_layout;
    for (ASS_Image *a = images; a; a = a->next) {
        int nonzero_left = a->w;
        int nonzero_right = -1;
        for (int y = 0; y < a->h; ++y) {
            for (int x = 0; x < a->w; ++x) {
                if (a->bitmap[y * a->stride + x]) {
                    nonzero_left = min(nonzero_left, x);
                    nonzero_right = max(nonzero_right, x);
                }
            }
        }
        image_layout << '[' << a->dst_x << ',' << a->dst_y << ' '
                     << a->w << 'x' << a->h << " stride=" << a->stride
                     << " nonzero-x=" << nonzero_left << ".."
                     << nonzero_right
                     << "] ";
        for (ASS_Image *b = a->next; b; b = b->next) {
            const int left = max(a->dst_x, b->dst_x);
            const int top = max(a->dst_y, b->dst_y);
            const int right = min(a->dst_x + a->w, b->dst_x + b->w);
            const int bottom = min(a->dst_y + a->h, b->dst_y + b->h);
            for (int y = top; y < bottom; ++y) {
                for (int x = left; x < right; ++x) {
                    const int ax = x - a->dst_x;
                    const int ay = y - a->dst_y;
                    const int bx = x - b->dst_x;
                    const int by = y - b->dst_y;
                    if (!a->bitmap[ay * a->stride + ax] ||
                        !b->bitmap[by * b->stride + bx])
                        continue;
                    if (ax < (a->w & ~15) && bx < (b->w & ~15))
                        overlap_in_simd = true;
                    if (ax >= (a->w & ~15) && bx >= (b->w & ~15))
                        overlap_in_tail = true;
                }
            }
        }
    }
    EXPECT_TRUE(overlap_in_simd);
    EXPECT_TRUE(overlap_in_tail) << image_layout.str();
}

TEST_F(LibassRegressionTest, ScalarReferenceAndGoldenOutputsMatch)
{
    const bool update_golden =
        EnvironmentString(L"XY_UPDATE_GOLDEN") == L"1";
    const std::string fixture_sha256 =
        Sha256NormalizedText(fixture_bytes_);
    const std::string font_sha256 = Sha256(font_bytes_);
    ASSERT_FALSE(fixture_sha256.empty());
    ASSERT_FALSE(font_sha256.empty());

    GoldenManifest manifest;
    if (!update_golden) {
        ASSERT_TRUE(ReadGoldenManifest(&manifest))
            << "Golden manifest is missing or invalid. Use "
               "Run-RegressionTests.ps1 -UpdateGolden explicitly.";
        ASSERT_EQ(fixture_sha256, manifest.fixture_sha256)
            << "Fixture changed without a deliberate golden update";
        ASSERT_EQ(font_sha256, manifest.font_sha256)
            << "Font changed without a deliberate golden update";
    }

    std::map<std::string, GoldenEntry> generated;
    for (const RenderCase &render_case : kRenderCases) {
        for (const FormatCase &format : kFormats) {
            for (const int max_bitmap_count : { 1, 16 }) {
                const std::string case_id =
                    CaseId(render_case, format, max_bitmap_count);
                SCOPED_TRACE(case_id);

                CComPtr<IXySubRenderFrame> frame =
                    Render(render_case, format, max_bitmap_count);
                ASSERT_TRUE(frame != NULL);
                const FrameSnapshot snapshot =
                    CaptureFrame(frame, render_case.width, render_case.height);

                ASS_Image *images = RawImages(render_case);
                ASSERT_TRUE(images != NULL);
                const Canvas expected = CompositeReference(
                    images,
                    render_case.width,
                    render_case.height,
                    format.color_space);
                const testing::AssertionResult comparison =
                    CanvasEquals(expected, snapshot, case_id);
                if (!comparison)
                    WriteActualSnapshot(case_id, snapshot);
                ASSERT_TRUE(comparison);

                GoldenEntry actual = {};
                actual.color_space = snapshot.color_space;
                actual.bitmap_count =
                    static_cast<int>(snapshot.bitmaps.size());
                actual.metadata_sha256 = Sha256(snapshot.metadata);
                actual.visible_sha256 = Sha256(snapshot.visible_bytes);
                actual.canvas_sha256 = Sha256(snapshot.canvas.bytes);
                ASSERT_FALSE(actual.metadata_sha256.empty());
                ASSERT_FALSE(actual.visible_sha256.empty());
                ASSERT_FALSE(actual.canvas_sha256.empty());
                generated[case_id] = actual;

                if (update_golden)
                    continue;

                const auto found = manifest.entries.find(case_id);
                ASSERT_TRUE(found != manifest.entries.end())
                    << "Golden entry is missing";
                const GoldenEntry &golden = found->second;
                if (actual.color_space != golden.color_space ||
                    actual.bitmap_count != golden.bitmap_count ||
                    actual.metadata_sha256 != golden.metadata_sha256 ||
                    actual.visible_sha256 != golden.visible_sha256 ||
                    actual.canvas_sha256 != golden.canvas_sha256) {
                    WriteActualSnapshot(case_id, snapshot);
                    FAIL()
                        << "Golden mismatch for " << case_id
                        << "\nactual metadata: " << snapshot.metadata
                        << "\nexpected color/count: "
                        << golden.color_space << '/' << golden.bitmap_count
                        << "\nactual color/count: "
                        << actual.color_space << '/' << actual.bitmap_count
                        << "\nexpected metadata/visible/canvas: "
                        << golden.metadata_sha256 << '/'
                        << golden.visible_sha256 << '/'
                        << golden.canvas_sha256
                        << "\nactual metadata/visible/canvas: "
                        << actual.metadata_sha256 << '/'
                        << actual.visible_sha256 << '/'
                        << actual.canvas_sha256;
                }
            }
        }
    }

    if (update_golden) {
        const std::wstring baseline_wide =
            EnvironmentString(L"XY_GOLDEN_BASELINE_SHA");
        const std::string baseline(
            baseline_wide.begin(), baseline_wide.end());
        ASSERT_EQ(40u, baseline.size())
            << "XY_GOLDEN_BASELINE_SHA must be a full commit SHA";
        ASSERT_TRUE(WriteGoldenManifest(
            baseline, fixture_sha256, font_sha256, generated));
    } else {
        EXPECT_EQ(generated.size(), manifest.entries.size())
            << "Golden manifest contains stale entries";
    }
}
