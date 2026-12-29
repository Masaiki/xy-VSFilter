#define CSRIAPI extern "C" __declspec(dllimport)
#include "csri.h"
#include <VapourSynth4.h>
#ifdef _WIN64
#include <windows.h>
#include <vd2/plugin/vdvideofilt.h>
#endif
#include <gtest/gtest.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include "test_overall.h"

using namespace std;


extern "C" __declspec(dllimport) void VS_CC VapourSynthPluginInit2(VSPlugin*, const VSPLUGINAPI*);

namespace
{
const char kDefaultTestScriptPath[] = "test\\unit_test\\fixtures\\libass_regression.ass";
string scriptPath = kDefaultTestScriptPath;
}

void SetTestScriptPath(const char *filename)
{
    scriptPath = filename && *filename ? filename : kDefaultTestScriptPath;
}

namespace
{
#ifdef _DEBUG
constexpr const char* suffix = "_debug";
#else
constexpr const char* suffix = "";
#endif

vector<unsigned char> RenderSample(csri_inst* inst, initializer_list<double> warmup = {})
{
    const csri_fmt fmt = {CSRI_F_BGR_, 640, 360};
    vector<unsigned char> pixels(fmt.width * fmt.height * 4);
    if (!inst || csri_request_fmt(inst, &fmt)) {
        ADD_FAILURE() << "Cannot open or configure CSRI renderer";
        csri_close(inst);
        return pixels;
    }
    csri_frame frame = {};
    frame.pixfmt = fmt.pixfmt;
    frame.strides[0] = fmt.width * 4;
    frame.planes[0] = pixels.data();
    for (double earlier : warmup) {
        csri_render(inst, &frame, earlier);
        fill(pixels.begin(), pixels.end(), 0);
    }
    csri_render(inst, &frame, 1.5);
    csri_close(inst);
    EXPECT_TRUE(any_of(pixels.begin(), pixels.end(), [](unsigned char c) { return c != 0; }));
    return pixels;
}
}

namespace
{
vector<unsigned char> RenderSrt(const string& text)
{
    const string script = "1\n00:00:01,000 --> 00:00:02,000\n" + text + "\n";
    return RenderSample(csri_open_mem(csri_renderer_default(), script.data(), script.size(), nullptr));
}
}

TEST(OverallTest, HtmlFontBlackAndSignedSizes)
{
    const auto black = RenderSrt("<font color=\"black\" outline-color=\"red\">Text</font>");
    EXPECT_EQ(black, RenderSrt("<font color=\"#000000\" outline-color=\"#ff0000\">Text</font>"));
    EXPECT_NE(black, RenderSrt("<font color=\"white\" outline-color=\"red\">Text</font>"));

    const auto smallerText = RenderSrt("<font size=\"30\"><font size=\"-5\">Text</font></font>");
    const auto largerText = RenderSrt("<font size=\"30\"><font size=\"+5\">Text</font></font>");
    EXPECT_EQ(smallerText, RenderSrt("<font size=\"25\">Text</font>"));
    EXPECT_EQ(largerText, RenderSrt("<font size=\"35\">Text</font>"));
    EXPECT_NE(smallerText, largerText);
}

TEST(OverallTest, ClosingHtmlFontRestoresOuterAttributes)
{
    const string outer = "<font color=\"red\" size=\"25\" outline-level=\"1\" shadow-level=\"1\">";
    const string inner = "<font color=\"blue\" size=\"35\" outline-level=\"6\" shadow-level=\"6\">";
    const auto nested = RenderSrt(outer + "A" + inner + "B</font>C</font>D");
    EXPECT_EQ(nested, RenderSrt(outer + "A</font>" + inner + "B</font>" + outer + "C</font>D"));
    EXPECT_NE(nested, RenderSrt(outer + "A</font>" + inner + "B</font>CD"));
    EXPECT_EQ(RenderSrt(inner + "A</font>B"),
              RenderSrt(inner + "A</font><font outline-level=\"2\" shadow-level=\"3\">B</font>"));
    EXPECT_EQ(RenderSrt(outer + "A<i>B</font>C</i>"),
              RenderSrt(outer + "A<i>B</i></font><i>C</i>"));
}

TEST(OverallTest, OpaqueBoxTextStaysInPlaceOnCacheHit)
{
    static const char script[] = R"ass([Script Info]
ScriptType: v4.00+
PlayResX: 640
PlayResY: 360
ScaledBorderAndShadow: yes
[V4+ Styles]
Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding
Style: Default,Arial,32,&H00FFFFFF,&H0000FFFF,&H00302010,&H00605040,0,0,0,0,100,100,0,0,3,2,0,7,0,0,0,1
[Events]
Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text
Dialogue: 0,0:00:01.00,0:00:04.00,Default,,0,0,0,,{\pos(50,50)\t(0,2000,\bord5)}Test
)ass";
    for (const string& name : {"vsfilter_textsub", "vsfilter_textsub_mod"}) {
        SCOPED_TRACE(name);
        auto* renderer = csri_renderer_byname((name + suffix).c_str(), nullptr);
        ASSERT_NE(nullptr, renderer);
        auto open = [&] { return csri_open_mem(renderer, script, sizeof(script) - 1, nullptr); };
        const auto cold = RenderSample(open());
        EXPECT_EQ(cold, RenderSample(open(), {1.25}));

        // The BorderStyle 3 box must still cover the final glyph after scaling.
        for (int scale : {80, 150}) {
            string scaled(script);
            scaled.replace(scaled.find("}Test"), 5, "\\fscx" + to_string(scale) + "}Moonlight");
            const auto image = RenderSample(csri_open_mem(renderer, scaled.data(), scaled.size(), nullptr));
            int inkRight = 0, boxRight = 0;
            for (size_t i = 0; i < image.size(); i += 4) {
                const int x = static_cast<int>(i / 4 % 640);
                if (image[i] > 160) inkRight = max(inkRight, x);
                if (image[i] == 0x30 && image[i + 2] == 0x10) boxRight = max(boxRight, x);
            }
            ASSERT_GT(inkRight, 50);
            EXPECT_GT(boxRight, inkRight);
            EXPECT_LT(boxRight - inkRight, 12);
        }
    }
}

TEST(OverallTest, AssEffectAndTextCanShareAPrefix)
{
    auto render = [](const string& fields) {
        const string script = "[Script Info]\nScriptType: v4.00+\nPlayResX: 640\nPlayResY: 360\n"
            "[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
            "Dialogue: 0,0:00:00.00,0:00:05.00,Default,,0,0,0," + fields + "\n";
        return RenderSample(csri_open_mem(csri_renderer_default(), script.data(), script.size(), nullptr));
    };
    EXPECT_NE(render("Banner;5,Banner"), render(",Banner"));
    EXPECT_NE(render("Banner;5,Banner;5"), render(",Banner;5"));
    EXPECT_EQ(render("Banner;5"), render(",Banner;5"));
}

TEST(OverallTest, EnumeratesNamedRenderersAndOpensFiles)
{
    auto* renderer = csri_renderer_default();
    for (const char* base : {"vsfilter_textsub", "vsfilter_textsub_libass", "vsfilter_textsub_mod"}) {
        const string name = string(base) + suffix;
        SCOPED_TRACE(name);
        ASSERT_NE(nullptr, renderer);
        auto* info = csri_renderer_info(renderer);
        ASSERT_NE(nullptr, info);
        EXPECT_EQ(name, info->name);
        EXPECT_EQ(renderer, csri_renderer_byname(name.c_str(), nullptr));
        EXPECT_EQ(renderer, csri_renderer_byname(name.c_str(), info->specific));
        EXPECT_EQ(nullptr, csri_renderer_byname(name.c_str(), "missing"));
        auto* instance = csri_open_file(renderer, scriptPath.c_str(), nullptr);
        ASSERT_NE(nullptr, instance);
        csri_close(instance);
        renderer = csri_renderer_next(renderer);
    }
    EXPECT_EQ(nullptr, renderer);
    EXPECT_EQ(nullptr, csri_renderer_byname("unknown", nullptr));
}

TEST(OverallTest, CsriRendersAtExactStartTime)
{
    const char script[] = "1\n00:00:01,640 --> 00:00:02,000\nBoundary\n\n";
    auto* instance = csri_open_mem(csri_renderer_default(), script, sizeof(script) - 1, nullptr);
    ASSERT_NE(nullptr, instance);
    const csri_fmt fmt = {CSRI_F_BGR_, 640, 360};
    EXPECT_EQ(0, csri_request_fmt(instance, &fmt));
    vector<unsigned char> pixels(fmt.width * fmt.height * 4);
    csri_frame frame = {};
    frame.pixfmt = fmt.pixfmt;
    frame.planes[0] = pixels.data();
    frame.strides[0] = fmt.width * 4;
    csri_render(instance, &frame, 1.639);
    EXPECT_TRUE(all_of(pixels.begin(), pixels.end(), [](unsigned char c) { return !c; }));
    csri_render(instance, &frame, 1.64);
    EXPECT_TRUE(any_of(pixels.begin(), pixels.end(), [](unsigned char c) { return c != 0; }));
    csri_close(instance);
}

TEST(OverallTest, ModCsriIncludesStartAndExcludesEnd)
{
    const char script[] = "1\n00:00:01,640 --> 00:00:02,030\nBoundary\n\n";
    auto* mod = csri_renderer_byname((string("vsfilter_textsub_mod") + suffix).c_str(), nullptr);
    ASSERT_NE(nullptr, mod);
    auto* instance = csri_open_mem(mod, script, sizeof(script) - 1, nullptr);
    ASSERT_NE(nullptr, instance);
    const csri_fmt fmt = {CSRI_F_BGR_, 640, 360};
    EXPECT_EQ(0, csri_request_fmt(instance, &fmt));
    vector<unsigned char> pixels(fmt.width * fmt.height * 4);
    csri_frame frame = {};
    frame.pixfmt = fmt.pixfmt;
    frame.planes[0] = pixels.data();
    frame.strides[0] = fmt.width * 4;
    auto visible = [&](double seconds) {
        fill(pixels.begin(), pixels.end(), 0);
        csri_render(instance, &frame, seconds);
        return any_of(pixels.begin(), pixels.end(), [](unsigned char c) { return c != 0; });
    };
    EXPECT_FALSE(visible(1.6399999));
    EXPECT_TRUE(visible(1.64));
    EXPECT_TRUE(visible(1.6400001));
    EXPECT_TRUE(visible(2.0299999));
    EXPECT_FALSE(visible(2.03));
    EXPECT_FALSE(visible(2.0300001));
    csri_close(instance);
}

TEST(OverallTest, SelectsCsriBackendsForMemorySubtitles)
{
    static const char script[] = R"ass([Script Info]
ScriptType: v4.00+
PlayResX: 640
PlayResY: 360

[V4+ Styles]
Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding
Style: Default,Arial,42,&H00FFFFFF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,0,0,7,0,0,0,1

[Events]
Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text
Dialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,{\pos(32,32)\1vc(FF,FF00,FF0000,FFFFFF)}Gradient
)ass";
    auto render = [](csri_rend* renderer, csri_openflag* flags = nullptr) {
        return RenderSample(csri_open_mem(renderer, script, sizeof(script) - 1, flags));
    };
    auto* legacy = csri_renderer_default();
    auto* libass = csri_renderer_next(legacy);
    auto* mod = csri_renderer_next(libass);
    ASSERT_NE(nullptr, mod);
    const auto xyPixels = render(legacy);
    const auto libassPixels = render(libass);
    const auto modPixels = render(mod);
    EXPECT_NE(xyPixels, libassPixels);
    EXPECT_NE(xyPixels, modPixels);
    EXPECT_NE(libassPixels, modPixels);

    EXPECT_EQ(xyPixels, render(nullptr));
    csri_openflag obsolete = {"xy.vsfilter.compat", {}, nullptr};
    obsolete.data.lval = 1;
    EXPECT_EQ(xyPixels, render(legacy, &obsolete));
    EXPECT_EQ(libassPixels, render(libass, &obsolete));
    obsolete.data.lval = 0;
    EXPECT_EQ(modPixels, render(mod, &obsolete));
}

namespace
{
// Deterministic vector fixture for the Masaiki/VSFilterMod comparisons in
// docs/vsfiltermod-reference.md. Each call starts with a fresh renderer.
vector<unsigned char> RenderDrawing(const string& tags, const string& path, double time,
                                    initializer_list<double> warmup, const string& rendererName,
                                    int scale = 1, const string& header = {})
{
    const string script = "[Script Info]\nScriptType: v4.00+\nPlayResX: " + to_string(640 / scale) +
        "\nPlayResY: " + to_string(480 / scale) + "\nScaledBorderAndShadow: yes\n" + header + "[Events]\n"
        "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
        "Dialogue: 0,0:00:00.00,0:00:03.00,Default,,0,0,0,,{\\an7\\bord0\\shad0\\p1" + tags +
        "}" + path + "\n";
    auto* renderer = csri_renderer_byname((rendererName + suffix).c_str(), nullptr);
    auto* instance = renderer ? csri_open_mem(renderer, script.data(), script.size(), nullptr) : nullptr;
    const csri_fmt fmt = {CSRI_F_BGR_, 640, 480};
    vector<unsigned char> pixels(fmt.width * fmt.height * 4, 128);
    if (!instance || csri_request_fmt(instance, &fmt)) {
        ADD_FAILURE() << "Cannot configure " << rendererName;
    } else {
        csri_frame frame = {};
        frame.pixfmt = fmt.pixfmt;
        frame.planes[0] = pixels.data();
        frame.strides[0] = fmt.width * 4;
        for (double earlier : warmup) {
            csri_render(instance, &frame, earlier);
            fill(pixels.begin(), pixels.end(), 128);
        }
        csri_render(instance, &frame, time);
    }
    csri_close(instance);
    return pixels;
}

vector<unsigned char> RenderModBox(const string& tags, double time, int width = 160, int height = 50,
                                   initializer_list<double> warmup = {})
{
    const string path = "m 0 0 l " + to_string(width) + " 0 " + to_string(width) + " " +
        to_string(height) + " 0 " + to_string(height);
    return RenderDrawing(tags, path, time, warmup, "vsfilter_textsub_mod");
}
}

TEST(OverallTest, ModScrollingOverridesOnlyTheScrollingAxis)
{
    auto render = [](const string& effect, const string& tag) {
        const string script = "[Script Info]\nScriptType: v4.00+\nPlayResX: 640\nPlayResY: 360\n"
            "[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
            "Dialogue: 0,0:00:00.00,0:00:03.00,Default,,0,0,0," + effect + ",{" + tag + "}Text\n";
        auto* renderer = csri_renderer_byname((string("vsfilter_textsub_mod") + suffix).c_str(), nullptr);
        return RenderSample(csri_open_mem(renderer, script.data(), script.size(), nullptr));
    };
    for (const string& effect : {"Banner;5", "Scroll up;0;360;5", "Scroll down;0;360;5"}) {
        SCOPED_TRACE(effect);
        const auto expected = render(effect, "\\pos(200,150)");
        EXPECT_NE(expected, render("", "\\pos(200,150)"));
        EXPECT_EQ(expected, render(effect, "\\move(100,100,300,200)"));
        EXPECT_EQ(expected, render(effect, "\\moves3(100,100,200,150,300,200)"));
    }
}

TEST(OverallTest, ExplicitKaraokeBoundariesSurviveWordMerging)
{
    for (const string& renderer : {"vsfilter_textsub", "vsfilter_textsub_mod"}) {
        SCOPED_TRACE(renderer);
        auto draw = [&](const string& next, double time) {
            return RenderDrawing("\\p0\\pos(20,60)\\fs50\\1c&HFF&\\2c&HFF00&\\fsvp1\\k100",
                                 "AAA{\\fsvp1" + next + "}BBB", time, {}, renderer);
        };
        for (const string& boundary : {"\\kt150", "\\kt150\\k0", "\\kt150\\k0.01"}) {
            SCOPED_TRACE(boundary);
            EXPECT_EQ(draw("\\kt150\\k1", 1.25), draw(boundary, 1.25));
            EXPECT_NE(draw(boundary, 1.25), draw(boundary, 1.5));
        }
        EXPECT_NE(draw("\\k0", .5), draw("", .5));
        EXPECT_EQ(draw("\\k0", .5), draw("\\k1", .5));
    }
}

TEST(OverallTest, StandardAssSharesPixelsAtAnyScale)
{
    auto draw = [](const string& renderer, const string& angle, int scale) {
        return RenderDrawing("\\move(25.25,30,75,55)\\bord2.2\\shad1.5\\blur0.8\\be1.25"
            "\\1a&H40&\\kf220\\fscx102.5\\frz12" + angle,
            "m 0 0 l 155 0 155 60 0 60", 1, {0.25, 1.5}, renderer, scale);
    };
    for (int scale : {1, 2}) {
        for (const string& angle : {"", "\\fry50", "\\frx30\\fry15"}) {
            const auto xy = draw("vsfilter_textsub", angle, scale);
            ASSERT_TRUE(any_of(xy.begin(), xy.end(), [](unsigned char c) { return c != 128; }));
            EXPECT_EQ(xy, draw("vsfilter_textsub_mod", angle, scale));
        }
    }
}

TEST(OverallTest, SignedZeroKeepsAdjacentTextTogether)
{
    for (const string& renderer : {"vsfilter_textsub", "vsfilter_textsub_mod"}) {
        auto draw = [&](const string& tag) {
            return RenderDrawing("\\p0\\pos(21.9,37.8)\\fs38\\blur2\\bord3", "Te{" + tag + "}st", 1, {}, renderer);
        };
        const auto positive = draw("\\fax0");
        ASSERT_TRUE(any_of(positive.begin(), positive.end(), [](unsigned char c) { return c != 128; }));
        EXPECT_EQ(positive, draw("\\fax-0"));
        EXPECT_EQ(positive, draw("\\frz-0"));
    }
}

TEST(OverallTest, EquivalentModOverridesKeepAdjacentTextTogether)
{
    auto draw = [](const string& text, const string& tags = "") {
        return RenderDrawing("\\p0\\pos(80,60)\\fs38\\blur2\\bord3" + tags, text, 1, {}, "vsfilter_textsub_mod");
    };
    const auto plain = draw("Test");
    ASSERT_TRUE(any_of(plain.begin(), plain.end(), [](unsigned char c) { return c != 128; }));
    for (const string& tag : {"\\z0", "\\frs0", "\\fsvp0", "\\rnd0", "\\rnds0"}) {
        EXPECT_EQ(plain, draw("Te{" + tag + "}st")) << tag;
    }

    const string distort = "\\distort(1.05,0,1,1,0,1)";
    const auto warped = draw("Test", distort);
    ASSERT_NE(plain, warped);
    EXPECT_EQ(warped, draw("Te{\\distort(1.05,-0,1,1,0,1)}st", distort));
    EXPECT_NE(warped, draw("Te{\\distort(1.25,0,1,1,0,1)}st", distort));
}

TEST(OverallTest, LayoutResUsesBothAxesAndKeepsPlayResCoordinates)
{
    const string layout = "LayoutResX: 320\nLayoutResY: 240\n";
    for (const string& renderer : {"vsfilter_textsub", "vsfilter_textsub_mod"}) {
        auto draw = [&](const string& header, const string& angle) {
            return RenderDrawing("\\pos(80,90)\\org(160,120)" + angle,
                "m 0 0 l 160 0 160 60 0 60", 1, {}, renderer, 2, header);
        };
        EXPECT_EQ(draw("", ""), draw(layout, ""));
        for (const string& angle : {"\\frx50", "\\fry50"}) {
            const auto fallback = draw("", angle);
            EXPECT_EQ(fallback, draw("LayoutResX: 640\nLayoutResY: 480\n", angle));
            EXPECT_EQ(fallback, draw("LayoutResY: 240\n", angle));
            EXPECT_EQ(fallback, draw("LayoutResX: 320\nLayoutResY: 0\n", angle));
            EXPECT_EQ(fallback, draw("LayoutResX: -1\nLayoutResY: 240\n", angle));
            EXPECT_EQ(fallback, draw("LayoutResX: 320\nLayoutResY: invalid\n", angle));
            const auto projected = draw(layout, angle);
            ASSERT_TRUE(any_of(projected.begin(), projected.end(), [](unsigned char c) { return c != 128; }));
            EXPECT_NE(fallback, projected);
            EXPECT_EQ(fallback, draw("", angle));
        }
    }
}

TEST(OverallTest, DrawingPrecisionDoesNotChangePerspective)
{
    for (const string& renderer : {"vsfilter_textsub", "vsfilter_textsub_mod"}) {
        for (const string& angle : {"\\fry50", "\\frx50", "\\frx30\\fry15\\frz10"}) {
            const string tags = "\\pos(80,90)\\org(160,120)" + angle;
            auto draw = [&](bool doubled) {
                return RenderDrawing(tags + (doubled ? "\\p2" : "\\p1"),
                    doubled ? "m 0 0 l 320 0 320 120 0 120" : "m 0 0 l 160 0 160 60 0 60",
                    1, {}, renderer, 2);
            };
            EXPECT_EQ(draw(false), draw(true)) << renderer << angle;
        }
    }
}

TEST(OverallTest, SplineUsesTheNextSegmentsStartAsItsEndpoint)
{
    auto check = [](const string& path, int x, int y, int expected) {
        auto sample = [&](const string& renderer) {
            return RenderDrawing("\\pos(40,40)", path, 1, {}, renderer)[(y * 640 + x) * 4];
        };
        EXPECT_EQ(expected, sample("vsfilter_textsub"));
        EXPECT_EQ(expected, sample("vsfilter_textsub_mod"));
        EXPECT_EQ(expected, sample("vsfilter_textsub"));
    };
    check("m 4.1875 9.015625 s 2.453125 0.546875 6.90625 2.890625 4.4375 1.046875 c", 43, 42, 195);
    check("m 0.859375 8.484375 s 1.703125 0.15625 7.828125 4.5625 7.296875 10 c", 46, 44, 201);
}

TEST(OverallTest, ModClippedGradientRoundsCoverageOnce)
{
    // Both the path and the vector clip partially cover the same edge pixels.
    auto render = [](const string& color) {
        return RenderDrawing("\\pos(100,100)\\clip(m 95 95 l 235 170 105 175)\\1a&H60&" + color,
            "m 0 0 l 150 60 0 90", 1, {}, "vsfilter_textsub_mod");
    };
    const auto pixels = render("\\1vc(FF,FF,FF,FF)");
    EXPECT_EQ(render("\\1c&HFF&"), pixels);
    EXPECT_EQ(187, pixels[(106 * 640 + 115) * 4 + 2]);
    EXPECT_EQ(128, pixels[(107 * 640 + 119) * 4 + 2]);
    EXPECT_EQ(127, pixels[(107 * 640 + 119) * 4 + 1]);
}

TEST(OverallTest, ModDenseDrawingPreservesLayerOrderAndDirectBlending)
{
    auto* renderer = csri_renderer_byname((string("vsfilter_textsub_mod") + suffix).c_str(), nullptr);
    ASSERT_NE(nullptr, renderer);
    string script = "[Script Info]\nScriptType: v4.00+\nPlayResX: 640\nPlayResY: 360\n[Events]\n"
        "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";
    auto add = [&](const string& tags) {
        script += "Dialogue: 0,0:00:00.00,0:00:03.00,Default,,0,0,0,,{\\an7\\p1\\bord0\\shad0" +
            tags + "}m 0 0 l 12 0 12 12 0 12\n";
    };
    for (int i = 0; i < 511; ++i) {
        if (i == 255) add("\\pos(120,110)\\1vc(FF,FF00,FF0000,FFFFFF)");
        add("\\pos(" + to_string(30 + i % 32 * 8) + "," + to_string(50 + i / 32 * 8) + ")"
            "\\alpha&H80&\\blur0.33" + (i % 2 ? "\\1c&HFF&" : "\\1c&HFF00&"));
    }
    auto render = [&] { return RenderSample(csri_open_mem(renderer, script.data(), script.size(), nullptr)); };
    const auto ordinary = render();
    // Cross the 512-polygon threshold without adding visible pixels.
    add("\\pos(700,400)");
    EXPECT_EQ(ordinary, render());
}

TEST(OverallTest, ModDirectBandsMatchSerialGradientsAtOffsetPositions)
{
    auto* renderer = csri_renderer_byname((string("vsfilter_textsub_mod") + suffix).c_str(), nullptr);
    ASSERT_NE(nullptr, renderer);
    auto render = [&](int padding) {
        string script = "[Script Info]\nScriptType: v4.00+\nPlayResX: 640\nPlayResY: 360\n[Events]\n"
            "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";
        for (const char* pos : {"\\pos(20,30)", "\\pos(410,175)"}) {
            auto add = [&](const string& paint) {
                script += "Dialogue: 0,0:00:00.00,0:00:03.00,Default,,0,0,0,,{\\an7\\p1\\bord0\\shad0" +
                    string(pos) + paint + "}m 0 0 l 80 0 80 97 0 97\n";
            };
            for (int i = 0; i < padding; ++i) add("\\alpha&HFF&");
            add("\\1vc(FF,FF00,FF0000,FFFFFF)");
            add("\\1c&HFF00&\\alpha&H80&");
        }
        return RenderSample(csri_open_mem(renderer, script.data(), script.size(), nullptr));
    };
    // Reach 256 items per region without changing the two visible layers.
    EXPECT_EQ(render(0), render(254));
}

TEST(OverallTest, RejectedEdgeBlurKeepsTheUnblurredShape)
{
    const string path = "m 0 0 l 90 0 90 24 0 24";
    for (const string& renderer : {"vsfilter_textsub", "vsfilter_textsub_mod"}) {
        for (const string& position : {"\\pos(30,40)", "\\move(30,40,90,80)"}) {
            const auto plain = RenderDrawing(position, path, 1, {}, renderer);
            ASSERT_TRUE(any_of(plain.begin(), plain.end(), [](unsigned char c) { return c != 128; }));
            EXPECT_EQ(plain, RenderDrawing(position + "\\be2147483648", path, 1, {0.5}, renderer));
        }
    }
}

TEST(OverallTest, ModGaussianUsesDefaultThresholdAndGradientPadding)
{
    const string pos = "\\pos(100,100)";
    const string gradient = "\\1vc(0,FFFFFF,0,FFFFFF)";
    const int right = (125 * 640 + 259) * 4;
    const auto unblurred = RenderModBox(pos + gradient, 1);
    EXPECT_EQ(250, unblurred[right]);
    EXPECT_EQ(unblurred, RenderModBox(pos + gradient + "\\blur0.33", 1));
    EXPECT_LT(RenderModBox(pos + gradient + "\\blur1", 1)[right], unblurred[right]);

    const string edge = "\\be0.5";
    EXPECT_EQ(RenderModBox(pos + gradient + edge, 1),
              RenderModBox(pos + gradient + edge + "\\blur0.33", 1));
}

TEST(OverallTest, ModEdgeBlurPreservesFractionalAnimation)
{
    const string base = "\\pos(60,60)";
    EXPECT_NE(RenderModBox(base, 1), RenderModBox(base + "\\be0.49", 1));
    EXPECT_NE(RenderModBox(base + "\\be1", 1), RenderModBox(base + "\\be1.5", 1));
    EXPECT_NE(RenderModBox(base + "\\be2", 1), RenderModBox(base + "\\be1.5", 1));
    const string animated = base + "\\be0\\t(0,2000,\\be4)";
    EXPECT_EQ(RenderModBox(base + "\\be0.25", 1), RenderModBox(animated, 0.125));
    EXPECT_EQ(RenderModBox(base + "\\be1.5", 1), RenderModBox(animated, 0.75));
    EXPECT_EQ(RenderModBox(base + "\\be2", 1), RenderModBox(animated, 1));
    EXPECT_EQ(RenderModBox(base + "\\be0.51", 1),
              RenderModBox(base + "\\be0.49\\t(0,1000,\\be0.53)", 0.5));
}

TEST(OverallTest, ModEquivalentAnglesAndIdentityDistortionPreserveCoverage)
{
    const string base = "\\pos(30,60)\\org(140,105)";
    for (const string& tag : {"\\frz", "\\frx", "\\fry"}) {
        EXPECT_EQ(RenderModBox(base + tag + "10", .5), RenderModBox(base + tag + "370", .5));
    }
    const string turn = base + "\\t(0,2000,\\frz720)";
    EXPECT_EQ(RenderModBox(base + "\\frz90", 0), RenderModBox(turn, .25));
    EXPECT_NE(RenderModBox(base, 0), RenderModBox(turn, .25));
    EXPECT_EQ(RenderModBox(base, 0), RenderModBox(turn, 1));
    for (const string& tag : {"\\frz10", "\\frz10\\frx30\\fry15", "\\frz10\\z5"}) {
        EXPECT_EQ(RenderModBox(base + tag, 0),
                  RenderModBox(base + tag + "\\distort(1,0,1,1,0,1)", 0));
    }
}

TEST(OverallTest, ModMotionPreservesStationaryAxesAndConstantRadii)
{
    const string line = "\\move(30,60,210,60,0,1000)";
    for (double time : {.007, .014, .042, .049, .35, .5, .994}) {
        const auto expected = RenderModBox(line, time, 40, 20);
        for (int x = 0; x < 640; ++x)
            ASSERT_EQ(128, expected[(59 * 640 + x) * 4]) << time;
        for (const string& curve : {"\\moves3(30,60,120,60,210,60,0,1000)",
                                    "\\moves4(30,60,90,60,150,60,210,60,0,1000)",
                                    "\\mover(30,60,210,60,0,0,0,0,0,1000)"})
            EXPECT_EQ(expected, RenderModBox(curve, time, 40, 20)) << curve << time;
    }
    for (const string& angle : {"45", "90", "135"}) {
        const string fixed = "\\mover(100,100,100,100," + angle + "," + angle + ",20,20,0,1000)";
        EXPECT_EQ(RenderModBox(fixed, 0), RenderModBox(fixed, .5));
        EXPECT_EQ(RenderModBox(fixed, 1), RenderModBox(fixed, .5));
    }
}

TEST(OverallTest, ModClipAndDrawingScaleBeforeQuantization)
{
    const string box = "m 0 0 l 40 0 40 20 0 20";
    auto render = [&](const string& tags, const string& path, int scale) {
        return RenderDrawing("\\pos(0,0)" + tags, path, .5, {}, "vsfilter_textsub_mod", scale);
    };
    for (const string& clip : {"\\clip", "\\iclip"}) {
        const auto pixels = render(clip + "(20.5,0,40,20)", box, 4);
        EXPECT_EQ(pixels, render(clip + "(m 20.5 0 l 40 0 40 20 20.5 20)", box, 4));
        EXPECT_NE(pixels[4 * (640 + 81)], pixels[4 * (640 + 82)]);
    }
    const string fine = "m 1.03 0 l 40 0 40 20 1.03 20";
    const string large = "m 10.3 0 l 400 0 400 200 10.3 200";
    EXPECT_EQ(render("", large, 1), render("", fine, 10));
    EXPECT_EQ(render("", large, 1), render("\\clip(" + fine + ")", box, 10));

    const string mask = "\\pos(0,0)\\clip(m 50 10 l 120 10 120 40 50 40)";
    const string moving = mask + "\\movevc(0,0,1.9,0,0,1000)";
    EXPECT_EQ(RenderModBox(mask, 0), RenderModBox(moving, .526));
    EXPECT_EQ(RenderModBox(mask + "\\movevc(1,0)", 0), RenderModBox(moving, .527));
    const string step = mask + "\\movevc(0,0,12,0,500,500)";
    EXPECT_EQ(RenderModBox(mask, 0), RenderModBox(step, .500));
    EXPECT_EQ(RenderModBox(mask + "\\movevc(12,0)", 0), RenderModBox(step, .501));
}

TEST(OverallTest, ModClipKeepsExactPixelEdges)
{
    const string moving = "\\pos(0,0)\\clip(0,0,100,60)\\t(0,1000,\\clip(100,0,200,60))";
    EXPECT_EQ(RenderModBox("\\pos(0,0)\\clip(29,0,129,60)", .29, 240, 60),
              RenderModBox(moving, .29, 240, 60));

    // 640 / 303 * 303 falls just short of 640 in binary floating point.
    auto render = [](const string& clip) {
        const string script = "[Script Info]\nScriptType: v4.00+\nPlayResX: 303\nPlayResY: 360\n"
            "[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
            "Dialogue: 0,0:00:00.00,0:00:03.00,Default,,0,0,0,,{\\an7\\pos(0,0)\\p1\\bord0\\shad0" +
            clip + "}m 0 0 l 310 0 310 40 0 40\n";
        auto* renderer = csri_renderer_byname((string("vsfilter_textsub_mod") + suffix).c_str(), nullptr);
        return RenderSample(csri_open_mem(renderer, script.data(), script.size(), nullptr));
    };
    const auto whole = render("");
    ASSERT_NE(0, whole[(640 * 20 + 639) * 4]);
    EXPECT_EQ(whole, render("\\clip(0,0,303,360)"));
}

TEST(OverallTest, ModRandomRangesAreQuantizedAfterInterpolation)
{
    const string seed = "\\pos(60,60)\\rnds32";
    const auto shape = RenderModBox(seed + "\\rnd1.1\\t(0,1000,\\rnd1.2)", .5);
    EXPECT_EQ(RenderModBox(seed + "\\rnd1.125", .5), shape);
    EXPECT_NE(RenderModBox(seed + "\\rnd1", .5), shape);
    const string jitter = "\\pos(60,60)\\jitter(1.9,1.9,1.9,1.9,33.9,42)";
    const auto initial = RenderModBox(jitter, 0);
    EXPECT_EQ(initial, RenderModBox(jitter, .0338999));
    EXPECT_NE(initial, RenderModBox(jitter, .0339));
    EXPECT_EQ(initial, RenderModBox(jitter, .0338999, 160, 50, {.0339, .5}));
    const string slow = "\\pos(60,60)\\jitter(10,10,10,10,300000,42)";
    EXPECT_EQ(RenderModBox(slow, 0), RenderModBox(slow, .1));
}

TEST(OverallTest, ModNonfiniteOverridesUseTheInvalidNumberDefault)
{
    const string base = "\\pos(60,60)";
    const auto plain = RenderModBox(base, 0);
    EXPECT_EQ(plain, RenderModBox(base + "\\frznan", 0));
    EXPECT_EQ(plain, RenderModBox(base + "\\fsvp-inf", 0));
    EXPECT_EQ(plain, RenderModBox(base + "\\fsvp1e999", 0));
}

TEST(OverallTest, ModEquivalentOverridesKeepOneGradientAcrossWords)
{
    auto draw = [](const string& overrides) {
        return RenderDrawing("\\p0\\pos(20,60)\\1vc(FF,FF00,FF0000,0)\\rnd1.1\\fsvp1"
                             "\\jitter(1,1,1,1,33.9,42)", "AAA" + overrides + "BBB",
                             .1, {}, "vsfilter_textsub_mod");
    };
    const auto whole = draw("");
    EXPECT_EQ(whole, draw("{\\1vc(FF,FF00,FF0000,0)}"));
    EXPECT_NE(whole, draw("{\\1vc(FF0000,0,0,0)}"));
    EXPECT_EQ(whole, draw("{\\rnd1.11}"));
    EXPECT_EQ(whole, draw("{\\fsvp1.1}"));
    EXPECT_EQ(whole, draw("{\\jitter(1.01,1,1,1,33.9,42)}"));
    EXPECT_NE(whole, draw("{\\rnd1.125}"));
}

TEST(OverallTest, ModCurvesMoveWithCoincidentFirstTwoPoints)
{
    const string quadratic = "\\moves3(40,100,40,100,240,100,0,1000)";
    const string cubic = "\\moves4(40,100,40,100,140,100,240,100,0,1000)";
    for (const auto& curve : {quadratic, cubic}) {
        EXPECT_EQ(RenderModBox("\\pos(40,100)", 0), RenderModBox(curve, 0));
        EXPECT_EQ(RenderModBox("\\pos(240,100)", 1), RenderModBox(curve, 1));
    }
    EXPECT_EQ(RenderModBox("\\pos(90,100)", 0.5), RenderModBox(quadratic, 0.5));
    EXPECT_EQ(RenderModBox("\\pos(102.5,100)", 0.5), RenderModBox(cubic, 0.5));
}

TEST(OverallTest, ModOriginAndClipUseMillisecondsAtBothScales)
{
    for (int scale : {1, 2}) {
        SCOPED_TRACE(scale);
        auto render = [scale](const string& tags, double time) {
            return RenderDrawing(tags, "m 0 0 l 120 0 120 40 0 40", time, {}, "vsfilter_textsub_mod", scale);
        };
        const string depth = "\\pos(60,80,4)\\org(60,80,70,90,0,1000)\\t(0,1000,\\frz90)";
        EXPECT_EQ(render("\\pos(60,80)\\z4\\org(65,85)\\frz45", 0.5), render(depth, 0.5));
        const string rotated = "\\pos(100,100)\\frz45";
        const string clip = "\\pos(0,0)\\clip(m 10 10 l 20 10 20 20 10 20)";
        for (int ms : {200, 600, 1000}) {
            const double t = ms / 1000.0;
            const int x = (ms - 200) / 10;
            EXPECT_EQ(render(rotated + "\\org(" + to_string(100 + x) + ",100)", t),
                      render(rotated + "\\org(100,100,180,100,200,1000)", t));
            EXPECT_EQ(render(clip + "\\movevc(" + to_string(x) + ",0)", t),
                      render(clip + "\\movevc(0,0,80,0,200,1000)", t));
        }
    }
}

TEST(OverallTest, ModStationaryAxesStayExactDuringInterpolation)
{
    // At 250 ms of a 3 s cue, weighting two identical 14s can truncate to 13.
    const string clip = "\\pos(0,0)\\clip(m 20 20 l 50 20 50 40 20 40)";
    const string fixed = clip + "\\movevc(14,0)";
    EXPECT_EQ(RenderModBox(fixed, 0), RenderModBox(fixed, 0.25, 160, 50, {0, 1.5}));
    EXPECT_EQ(RenderModBox("\\pos(0,0)\\clip(34,22,64,42)", 0.25),
              RenderModBox(clip + "\\movevc(14,0,14,24)", 0.25));
    EXPECT_EQ(RenderModBox("\\pos(0,0)\\clip(22,34,52,54)", 0.25, 100, 100),
              RenderModBox(clip + "\\movevc(0,14,24,14,0,3000)", 0.25, 100, 100));

    const string rotated = "\\pos(120,120)\\frz45";
    EXPECT_EQ(RenderModBox(rotated + "\\org(140,140)", 0.25),
              RenderModBox(rotated + "\\org(140,140,140,140)", 0.25));
    EXPECT_EQ(RenderModBox(rotated + "\\org(140,122)", 0.25),
              RenderModBox(rotated + "\\org(140,120,140,144)", 0.25));
}

TEST(OverallTest, ModVectorClipMatchesRectAndIncludesMovingCanvasEdges)
{
    auto visible = [](const vector<unsigned char>& pixels, int x, int y) {
        return pixels[4 * (640 * y + x)] != 128;
    };
    const string atOrigin = "\\pos(0,0)";
    const string path = "(m 30 30 l 60 30 60 60 30 60)";
    const auto rect = RenderModBox(atOrigin + "\\clip(30,30,60,60)", 1, 100, 100);
    const auto mask = RenderModBox(atOrigin + "\\clip" + path, 1, 100, 100);
    const auto inverse = RenderModBox(atOrigin + "\\iclip" + path, 1, 100, 100);
    for (int y = 0; y < 100; ++y) {
        EXPECT_EQ(y >= 30 && y < 60, visible(rect, 45, y));
        EXPECT_EQ(visible(rect, 45, y), visible(mask, 45, y));
        EXPECT_NE(visible(mask, 45, y), visible(inverse, 45, y));
    }
    const string edge = atOrigin + "\\clip(m 0 0 l 60 0 60 60 0 60)";
    const auto still = RenderModBox(edge, 1, 100, 100);
    const auto zero = RenderModBox(edge + "\\movevc(0,0)", 1, 100, 100);
    EXPECT_TRUE(visible(still, 0, 10));
    EXPECT_TRUE(visible(still, 10, 0));
    EXPECT_EQ(still, zero);
    EXPECT_TRUE(visible(zero, 1, 10));
    const auto moved = RenderModBox(edge + "\\movevc(0,0,20,20,0,1000)", 1, 100, 100);
    EXPECT_FALSE(visible(moved, 19, 20));
    EXPECT_FALSE(visible(moved, 20, 19));
    EXPECT_TRUE(visible(moved, 20, 20));
    EXPECT_TRUE(visible(moved, 21, 20));
    EXPECT_TRUE(visible(moved, 79, 78));
    EXPECT_TRUE(visible(moved, 79, 79));
    EXPECT_FALSE(visible(moved, 79, 80));
    const string inverseEdge = atOrigin + "\\iclip(m 0 0 l 60 0 60 60 0 60)";
    EXPECT_EQ(RenderModBox(inverseEdge, 1, 100, 100),
              RenderModBox(inverseEdge + "\\movevc(0,0)", 1, 100, 100));
    const auto inverseMoved = RenderModBox(inverseEdge + "\\movevc(20,20)", 1, 100, 100);
    EXPECT_TRUE(visible(inverseMoved, 19, 20));
    EXPECT_FALSE(visible(inverseMoved, 20, 20));
    EXPECT_FALSE(visible(inverseMoved, 79, 79));
    EXPECT_TRUE(visible(inverseMoved, 79, 80));
}

TEST(OverallTest, ModRotatedJitterIsIndependentOfPlaybackOrder)
{
    const string tags = "\\pos(120,120)\\frz20\\jitter(9,8,7,6,250,32)";
    auto top = [](const vector<unsigned char>& pixels) {
        return (find_if(pixels.begin(), pixels.end(), [](unsigned char c) { return c != 128; })
                - pixels.begin()) / (640 * 4);
    };
    const auto cold = RenderModBox(tags, 0.5, 24, 20);
    EXPECT_EQ(111, top(cold));
    EXPECT_NE(cold, RenderModBox(tags, 0.25, 24, 20));
    EXPECT_EQ(cold, RenderModBox(tags, 0.5, 24, 20, {0, 0.25}));
    EXPECT_EQ(cold, RenderModBox(tags, 0.5, 24, 20, {1.25}));
    EXPECT_EQ(cold, RenderModBox(tags, 0.5, 24, 20, {0.5, 1, 0.25}));

    const string animated = tags + "\\t(0,2000,\\frz60)";
    EXPECT_EQ(RenderModBox(animated, 0.5), RenderModBox(animated, 0.5, 160, 50, {0, 0.25}));
}

TEST(OverallTest, ModGradientSolidOverridesPreserveColorAndOpacity)
{
    const string gradient = "\\pos(120,120)\\1vc(FF,FF00,FF0000,FFFFFF)";
    const auto red = RenderModBox("\\pos(120,120)\\1c&HFF&", 1.5, 24, 20);
    EXPECT_EQ(red, RenderModBox(gradient + "\\1c&HFF&", 1.5, 24, 20));
    EXPECT_EQ(RenderModBox("\\pos(120,120)\\1c&HFF&\\1a&H80&", 1.5, 24, 20),
              RenderModBox(gradient + "\\1c&HFF&\\1a&H80&", 1.5, 24, 20));
    const auto bothSolid = RenderModBox(gradient + "\\1c&HFF&\\2c&HFF00&", 1.5, 24, 20);
    EXPECT_EQ(red, bothSolid);
    const string mixed = "\\pos(120,120)\\2vc(FF00,FF00,FF00,FF00)\\kf200";
    EXPECT_EQ(RenderModBox(mixed + "\\1c&HFF&", 1, 24, 20),
              RenderModBox(mixed + "\\1vc(FF,FF00,FF0000,FFFFFF)\\1c&HFF&", 1, 24, 20));

    const string animated = gradient + "\\t(0,1000,\\1c&HFF&)";
    EXPECT_EQ(RenderModBox(gradient, 0, 24, 20), RenderModBox(animated, 0, 24, 20));
    const auto end = RenderModBox(animated, 1.5, 24, 20);
    const auto* pixel = &end[(130 * 640 + 130) * 4];
    EXPECT_EQ(0, pixel[0]);
    EXPECT_EQ(0, pixel[1]);
    EXPECT_EQ(255, pixel[2]);
    EXPECT_EQ(red, end);
    EXPECT_EQ(RenderModBox(gradient + "\\t(0,1000,\\1vc(FF,FF,FF,FF))", 0.5, 24, 20),
              RenderModBox(animated, 0.5, 24, 20));
}

TEST(OverallTest, ModConstantGradientsMatchSolidLayers)
{
    const string pos = "\\pos(120,120)";
    for (const string alpha : {"00", "01", "7F", "80", "FE", "FF"}) {
        const string solid = "\\1c&H8040FE&\\1a&H" + alpha + "&";
        const string gradient = "\\1vc(8040FE,8040FE,8040FE,8040FE)\\1va(" +
            alpha + "," + alpha + "," + alpha + "," + alpha + ")";
        for (const auto* effect : {"", "\\fad(1000,0)", "\\bord2\\shad3\\blur1"}) {
            SCOPED_TRACE(alpha + effect);
            EXPECT_EQ(RenderModBox(pos + solid + effect, 0.5),
                      RenderModBox(pos + gradient + effect, 0.5));
        }
    }

    const string layers = pos + "\\bord3\\shad5\\3a&H20&\\4a&H60&\\fad(1000,0)";
    EXPECT_EQ(RenderModBox(layers + "\\3c&HFF&\\4c&HFF00&", 0.5),
              RenderModBox(layers + "\\3vc(FF,FF,FF,FF)\\4vc(FF00,FF00,FF00,FF00)", 0.5));
    EXPECT_EQ(RenderModBox(pos + "\\shad2\\1a&HFF&", 1),
              RenderModBox(pos + "\\shad2\\1va(FF,FF,FF,FF)", 1));
    EXPECT_EQ(RenderModBox(layers + "\\alpha&H00&", 1),
              RenderModBox(layers + "\\1va(FF,00,00,FF)\\alpha&H00&", 1));
}

TEST(OverallTest, ModReverseKaraokeSwapsPaintSourcesWithColors)
{
    const string base = "\\pos(300,180)\\kf200\\1a&H20&\\2a&H80&";
    const string solid = "\\1c&HFF&\\2c&HFF00&";
    for (double time : {0.0, 0.5, 1.75, 2.0}) {
        const auto expected = RenderModBox(base + "\\frz180" + solid, time);
        EXPECT_EQ(expected, RenderModBox(base + "\\frz-180" + solid, time));
        EXPECT_EQ(expected, RenderModBox(base + "\\frz180\\1vc(FF,FF,FF,FF)\\2c&HFF00&", time));
        EXPECT_EQ(expected, RenderModBox(base + "\\frz180\\1c&HFF&\\2vc(FF00,FF00,FF00,FF00)", time));
    }
}

TEST(OverallTest, NegativeRotationReversesKaraokeSweepInBothModes)
{
    const string tags = "\\pos(300,180)\\kf200\\1c&HFF&\\2c&HFF00&\\frz-180";
    const string box = "m 0 0 l 160 0 160 50 0 50";
    for (const string& renderer : {"vsfilter_textsub", "vsfilter_textsub_mod"}) {
        SCOPED_TRACE(renderer);
        const auto pixels = RenderDrawing(tags, box, 0.5, {}, renderer);
        const auto* left = &pixels[(155 * 640 + 160) * 4];
        const auto* right = &pixels[(155 * 640 + 280) * 4];
        EXPECT_GT(left[1], left[2]);
        EXPECT_GT(right[2], right[1]);
    }
}

TEST(OverallTest, ModImageOffsetsTruncateAfterAnimation)
{
    // Embedded 3x3 RGBA texture with distinct rows, columns and partial alpha.
    const string path = R"ass(m 0 0 l 60 0 60 30 0 30

[Graphics]
filename: art\a.png
C6"/2QU+'AI!!!!.35B%5A!!!!-!!!!$#!9!!!"7+,7`!!!!)EF%162YH'0YT]$Q(QC\A2314A&R5LJ4
Q*Q4)-[*<C$V(Q"E1"18,^>;IA!!!!"*25Z%LE*AAA
)ass";
    auto render = [&](const string& tags) {
        return RenderDrawing("\\pos(100,100)" + tags, path, 0.25, {}, "vsfilter_textsub_mod");
    };
    const auto shifted = render("\\1img(art\\a.png,1,-1)");
    EXPECT_NE(shifted, render("\\1img(art\\a.png,0,0)"));
    EXPECT_EQ(shifted, render("\\1img(art\\a.png,-2,2)"));
    EXPECT_EQ(shifted, render("\\1img(art\\a.png,0.9,-0.9)\\t(0,1000,\\1img(art\\a.png,1.9,-1.9))"));
    EXPECT_EQ(shifted, render("\\1img(art\\a.png,0.9,-0.9)\\t(0,1000,\\1img(art\\a.png,1.1,-1.1))"
                              "\\t(0,1000,\\1img(art\\a.png,1.5,-1.5))"));
}

TEST(OverallTest, ModImageSwitchesAtTransformStartAndKeepsTheOutlineHollow)
{
    // A fully transparent 4x4 PNG. A solid outline must not fill its interior.
    const string path = R"ass(m 0 0 l 60 0 60 30 0 30

[Graphics]
filename: flat.png
C6"/2QU+'AI!!!!.35B%5A!!!!1!!!!%#!9!!!#J]:Z_!!!!$%F%162YH'.AI"Q!!!"%!!(8YUD^!!!!
!%F&4E3O1G##
)ass";
    auto draw = [&](const string& paint, double time) {
        return RenderDrawing("\\pos(40,40)\\bord3\\3c&HFF&" + paint, path, time, {}, "vsfilter_textsub_mod");
    };
    const string image = "\\1img(flat.png,0,0)";
    const string change = "\\t(1000,2000," + image + ")";
    const auto transparent = draw("\\1va(FF,FF,FF,FF)", 0);
    EXPECT_NE(draw("", 0), transparent);
    EXPECT_EQ(transparent, draw(image, 0));
    EXPECT_EQ(draw("", 0), draw(change, .999));
    EXPECT_EQ(transparent, draw(change, 1));
    EXPECT_EQ(transparent, draw(change, 1.5));
}

TEST(OverallTest, ModBlendMatchesReferenceOnGray)
{
    for (int width : {16, 97}) {
        const auto pixels = RenderModBox("\\pos(120,120)\\1a&H80&", 1.5, width, 20);
        for (int x = 120; x < 120 + width; ++x) {
            const auto* pixel = &pixels[(130 * 640 + x) * 4];
            EXPECT_EQ(191, pixel[0]);
            EXPECT_EQ(191, pixel[1]);
            EXPECT_EQ(191, pixel[2]);
            EXPECT_EQ(64, pixel[3]);
        }
    }
    const auto gradient = RenderModBox("\\pos(120,120)\\1va(FF,00,88,FF)", 1.5, 24, 20);
    EXPECT_EQ(171, gradient[(130 * 640 + 130) * 4]);
}

TEST(OverallTest, ModKaraokeSweepsTheBodyIndependentlyOfBlurAndOutline)
{
    const string karaoke = "\\pos(100,100)\\1c&HFF&\\2c&HFF00&\\kf200";
    auto lastRed = [&](const string& extra, double time) {
        const auto pixels = RenderModBox(karaoke + extra, time);
        for (int x = 639; x >= 0; --x) {
            const auto* pixel = &pixels[(125 * 640 + x) * 4];
            if (pixel[2] > pixel[1]) return x;
        }
        return -1;
    };
    const string gradient = "\\1vc(FF,FF,FF,FF)\\2vc(FF00,FF00,FF00,FF00)";
    for (const auto& paint : {string(), gradient}) {
        for (const auto* effect : {"", "\\be1", "\\blur8", "\\bord3\\blur8", "\\be1.5\\blur8"}) {
            const auto tags = paint + effect;
            EXPECT_EQ(100, lastRed(tags, 0));
            EXPECT_EQ(140, lastRed(tags, 0.5));
            EXPECT_EQ(180, lastRed(tags, 1));
            EXPECT_EQ(220, lastRed(tags, 1.5));
        }
        EXPECT_EQ(259, lastRed(paint + "\\blur8", 1.99));
        EXPECT_EQ(271, lastRed(paint + "\\blur8", 2));

        const auto clipped = paint + "\\clip(130,90,239,161)";
        EXPECT_EQ(-1, lastRed(clipped, 0.25));
        EXPECT_EQ(180, lastRed(clipped, 1));
        EXPECT_EQ(238, lastRed(clipped, 1.75));
    }
}

TEST(OverallTest, KaraokeSweepIncludesDividerPixelInBothModes)
{
    const string tags = "\\pos(100,100)\\1c&HFF&\\2c&HFF00&\\kf200";
    const string box = "m 0 0 l 160 0 160 50 0 50";
    for (const string& renderer : {"vsfilter_textsub", "vsfilter_textsub_mod"}) {
        SCOPED_TRACE(renderer);
        const auto pixels = RenderDrawing(tags, box, 1, {}, renderer);
        const auto* divider = &pixels[(125 * 640 + 180) * 4];
        EXPECT_GT(divider[2], divider[1]);
        EXPECT_GT(divider[5], divider[6]);
    }
}

TEST(OverallTest, ModAxisScalesKeepFractionalValuesAndAnimationTargets)
{
    auto box = [](const string& scale) {
        return RenderModBox("\\pos(100,100)" + scale, 1);
    };
    const auto original = box("");
    EXPECT_NE(original, box("\\fscx100.9"));
    EXPECT_NE(original, box("\\fscy100.9"));
    EXPECT_EQ(box("\\fsc100.9"), box("\\fscx100.9\\fscy100.9"));
    const auto tiny = box("\\fscx0.9\\fscy0.9");
    EXPECT_EQ(box("\\fsc0.9"), tiny);
    EXPECT_GT(tiny[(100 * 640 + 100) * 4], 128);
    EXPECT_EQ(box("\\fsc100.75"), box("\\t(0,2000,\\fscx101.5\\fscy101.5)"));
}

namespace
{
int VS_CC CheckPlugin(const char* id, const char* ns, const char*, int, int api, int, VSPlugin*) noexcept
{
    EXPECT_STREQ("com.xy.vsfilter", id);
    EXPECT_STREQ("xyvsf", ns);
    EXPECT_EQ(VAPOURSYNTH_API_VERSION, api);
    return 1;
}

int VS_CC CollectFunction(const char* name, const char* args, const char* result, VSPublicFunction create,
                          void* data, VSPlugin* plugin) noexcept
{
    if (!strcmp(name, "VobSub")) {
        EXPECT_STREQ("clip:vnode;file:data;", args);
    } else {
        EXPECT_STREQ("clip:vnode;file:data;charset:int:opt;fps:float:opt;vfr:data:opt;", args);
        EXPECT_NE(nullptr, data);
    }
    EXPECT_STREQ("clip:vnode;", result);
    EXPECT_NE(nullptr, create);
    reinterpret_cast<vector<string>*>(plugin)->emplace_back(name);
    return 1;
}
}

TEST(OverallTest, RegistersVapourSynthFunctions)
{
    vector<string> functions;
    const VSPLUGINAPI api = {nullptr, CheckPlugin, CollectFunction};
    VapourSynthPluginInit2(reinterpret_cast<VSPlugin*>(&functions), &api);
    EXPECT_EQ((vector<string>{"TextSub", "TextSubLibass", "TextSubMod", "VobSub"}), functions);
}

#ifdef _WIN64
extern "C" __declspec(dllimport) int __cdecl VirtualdubFilterModuleInit2(
    VDXFilterModule*, const VDXFilterFunctions*, int&, int&);
extern "C" __declspec(dllimport) void __cdecl VirtualdubFilterModuleDeinit(
    VDXFilterModule*, const VDXFilterFunctions*);

static void CheckVirtualDubReload(VDXFilterActivation& fa, VDXFilterFunctions& host,
                                  VDXScriptVoidFunctionPtr configure, vector<uint32>& pixels)
{
    char folder[MAX_PATH], file[MAX_PATH];
    ASSERT_TRUE(GetTempPathA(MAX_PATH, folder));
    ASSERT_TRUE(GetTempFileNameA(folder, "xys", 0, file));
    struct Cleanup {
        const char* path;
        ~Cleanup() { DeleteFileA(path); }
    } cleanup{file};

    auto write = [&](const char* text, DWORD fraction) {
        // A reload holds a read snapshot that denies writers. Wait for that
        // read to finish before publishing the next revision of the fixture.
        const auto deadline = GetTickCount64() + 2000;
        HANDLE handle;
        for (;;) {
            handle = CreateFileA(file, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
            if (handle != INVALID_HANDLE_VALUE) break;
            const DWORD error = GetLastError();
            if (error != ERROR_SHARING_VIOLATION || GetTickCount64() >= deadline) {
                ADD_FAILURE() << "Cannot write subtitle fixture, Win32 error " << error;
                return false;
            }
            Sleep(10);
        }
        DWORD written;
        // Keep all revisions within the same second, including a backwards edit.
        ULARGE_INTEGER time;
        time.QuadPart = 133000000000000000ULL + fraction;
        FILETIME stamp = {time.LowPart, time.HighPart};
        bool ok = WriteFile(handle, text, DWORD(strlen(text)), &written, nullptr) &&
                  written == strlen(text) && SetFileTime(handle, nullptr, nullptr, &stamp);
        CloseHandle(handle);
        return ok;
    };
    auto visible = [&]() {
        fill(pixels.begin(), pixels.end(), 0);
        EXPECT_EQ(0, fa.filter->runProc(&fa, &host));
        return any_of(pixels.begin(), pixels.end(), [](uint32 pixel) { return pixel != 0; });
    };
    const char* active = "1\n00:00:01,000 --> 00:00:02,000\nActive\n\n";
    ASSERT_TRUE(write(active, 1000000));
    char* path = file;
    VDXScriptValue args[] = {&path, 1};
    configure(nullptr, &fa, args, 2);
    ASSERT_TRUE(visible());
    ASSERT_TRUE(write("invalid subtitles\n", 2000000));
    Sleep(1250); // Allow a full watcher interval before checking the old frame.
    fa.pfsi->lSourceFrameMS = 1600; // Force a fresh lookup after the failed reload.
    EXPECT_TRUE(visible());

    auto waitFor = [&](bool expected) {
        const auto deadline = GetTickCount64() + 5000;
        do {
            if (visible() == expected) return true;
            Sleep(25);
        } while (GetTickCount64() < deadline);
        return false;
    };
    ASSERT_TRUE(write("1\n00:00:03,000 --> 00:00:04,000\nLater\n\n", 2000000));
    ASSERT_TRUE(waitFor(false));
    ASSERT_TRUE(write(active, 1000000));
    EXPECT_TRUE(waitFor(true));
}

TEST(OverallTest, VirtualDubScriptRendersTextThroughPluginProvider)
{
    static vector<VDXFilterDefinition*> definitions;
    VDXFilterFunctions host = {};
    host.addFilter = [](VDXFilterModule*, VDXFilterDefinition* def, int) {
        definitions.push_back(def);
        return def;
    };
    host.removeFilter = [](VDXFilterDefinition* def) {
        definitions.erase(remove(definitions.begin(), definitions.end(), def), definitions.end());
    };
    int version, compatibility;
    ASSERT_EQ(0, VirtualdubFilterModuleInit2(nullptr, &host, version, compatibility));
    for (const char* name : {"TextSub", "TextSubLibass", "TextSubMod"}) {
        SCOPED_TRACE(name);
        auto it = find_if(definitions.begin(), definitions.end(),
                          [name](auto* d) { return !strcmp(d->name, name); });
        EXPECT_NE(definitions.end(), it);
        if (it == definitions.end()) continue;
        auto* def = *it;
        void* instance = nullptr;
        VDXFBitmap bitmap = {};
        bitmap.w = 640;
        bitmap.h = 360;
        bitmap.depth = 32;
        bitmap.pitch = bitmap.w * 4;
        vector<uint32> pixels(bitmap.w * bitmap.h);
        bitmap.data = pixels.data();
        VDXFilterStateInfo state = {};
        state.lMicrosecsPerFrame = 40000;
        state.lSourceFrameMS = 1500;
        VDXFilterActivation fa{def, &instance, bitmap, bitmap, nullptr, nullptr};
        fa.pfsi = &state;
        const int error = def->initProc(&fa, &host);
        EXPECT_EQ(0, error);
        if (error) continue;

        char file[] = "test/unit_test/fixtures/libass_regression.ass";
        char* path = file;
        VDXScriptValue args[] = {&path, 1};
        auto configure = reinterpret_cast<VDXScriptVoidFunctionPtr>(def->script_obj->func_list[0].func_ptr);
        configure(nullptr, &fa, args, 2);
        EXPECT_EQ(0, def->runProc(&fa, &host));
        EXPECT_TRUE(any_of(pixels.begin(), pixels.end(), [](uint32 pixel) { return pixel != 0; }));

        // Reopening on the same filter must bind the new subtitle source.
        char missing[] = "test/unit_test/fixtures/nonexistent.ass";
        path = missing;
        configure(nullptr, &fa, args, 2);
        fill(pixels.begin(), pixels.end(), 0);
        EXPECT_EQ(0, def->runProc(&fa, &host));
        EXPECT_TRUE(all_of(pixels.begin(), pixels.end(), [](uint32 pixel) { return pixel == 0; }));
        path = file;
        configure(nullptr, &fa, args, 2);
        EXPECT_EQ(0, def->runProc(&fa, &host));
        EXPECT_TRUE(any_of(pixels.begin(), pixels.end(), [](uint32 pixel) { return pixel != 0; }));
        if (!strcmp(name, "TextSub")) CheckVirtualDubReload(fa, host, configure, pixels);
        def->deinitProc(&fa, &host);
    }
    VirtualdubFilterModuleDeinit(nullptr, &host);
    EXPECT_TRUE(definitions.empty());
}
#endif

namespace
{
csri_inst* OpenScriptInstance()
{
    return csri_open_file(csri_renderer_default(), scriptPath.c_str(), NULL);
}

void RenderOverall(csri_inst* instance, float fps, int width, int height,
    double start, double end)
{
    ASSERT_TRUE(instance != NULL);
    ASSERT_GT(fps, 0);
    ASSERT_GT(width, 0);
    ASSERT_GT(height, 0);
    ASSERT_LT(start, end);
    csri_fmt fmt = { CSRI_F_BGR_, static_cast<unsigned>(width), static_cast<unsigned>(height) };
    ASSERT_EQ(0, csri_request_fmt(instance, &fmt));

    const size_t stride = (static_cast<size_t>(width) * 4 + 15) & ~size_t(15);
    const size_t frame_size = stride * height;
    vector<unsigned char> buf(frame_size + 32, 0xA5);
    csri_frame frame = {};
    frame.pixfmt = CSRI_F_BGR_;
    frame.planes[0] = reinterpret_cast<unsigned char *>(
        reinterpret_cast<uintptr_t>(buf.data() + 16) & ~uintptr_t(15));
    frame.strides[0] = static_cast<ptrdiff_t>(stride);
    unsigned char *pixels = frame.planes[0];
    memset(pixels, 0, frame_size);

    for (double time=start;time<end;time+=1/fps)
    {
        csri_render(instance, &frame, time);
    }
    EXPECT_TRUE(std::any_of(pixels, pixels + frame_size,
                           [](unsigned char value) { return value != 0; }))
        << "No subtitle pixels were rendered in the requested time range";
    EXPECT_TRUE(std::all_of(buf.data(), pixels,
                           [](unsigned char value) { return value == 0xA5; }));
    EXPECT_TRUE(std::all_of(pixels + frame_size, buf.data() + buf.size(),
                           [](unsigned char value) { return value == 0xA5; }));
}
}

TEST(OverallTest, RendersVisiblePixelsThroughCsri)
{
    csri_inst* instance = OpenScriptInstance();
    ASSERT_TRUE(instance != NULL) << "Cannot open test script: " << scriptPath;
    for (int pass = 0; pass < 2; ++pass) {
        SCOPED_TRACE(pass);
        RenderOverall(instance, 25, 1280, 720, 0, 60);
    }
    csri_close(instance);
}

TEST(OverallTest, RejectsUnsupportedPixelFormats)
{
    csri_inst* instance = OpenScriptInstance();
    ASSERT_TRUE(instance != NULL) << "Cannot open test script: " << scriptPath;
    csri_fmt format = { CSRI_F_BGR_, 640, 360 };
    ASSERT_EQ(0, csri_request_fmt(instance, &format));
    for (const csri_pixfmt unsupported : { CSRI_F_BGR, CSRI_F_YUY2, CSRI_F_YV12 }) {
        SCOPED_TRACE(static_cast<int>(unsupported));
        format.pixfmt = unsupported;
        EXPECT_NE(0, csri_request_fmt(instance, &format));
    }
    csri_close(instance);
}

void OverallTest( float fps /*=25*/, int width/*=1280*/, int height/*=720*/, double start/*=0*/, double end/*=60*/ )
{
    csri_inst* instance = OpenScriptInstance();
    ASSERT_TRUE(instance != NULL) << "Cannot open test script: " << scriptPath;
    RenderOverall(instance, fps, width, height, start, end);
    csri_close(instance);
}
