#define CSRIAPI extern "C" __declspec(dllimport)
#include "csri.h"
#include <VapourSynth4.h>
#ifdef _WIN64
#include <vd2/plugin/vdvideofilt.h>
#endif
#include <gtest/gtest.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

using namespace std;


extern "C" __declspec(dllimport) void VS_CC VapourSynthPluginInit2(VSPlugin*, const VSPLUGINAPI*);

static string scriptPath;
csri_inst * g_csri_inst_yyy = NULL;

void CloseTestScript()
{
    if (g_csri_inst_yyy) {
        csri_close(g_csri_inst_yyy);
        g_csri_inst_yyy = NULL;
    }
}

bool OpenTestScript( const char *filename )
{
    CloseTestScript();
    scriptPath = filename;
    csri_rend * csri_rend_xxx = csri_renderer_default();

    g_csri_inst_yyy = csri_open_file(csri_rend_xxx, filename, NULL);
    return g_csri_inst_yyy != NULL;
}

namespace
{
#ifdef _DEBUG
constexpr const char* suffix = "_debug";
#else
constexpr const char* suffix = "";
#endif

vector<unsigned char> RenderSample(csri_inst* inst)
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
    csri_render(inst, &frame, 1.5);
    csri_close(inst);
    EXPECT_TRUE(any_of(pixels.begin(), pixels.end(), [](unsigned char c) { return c != 0; }));
    return pixels;
}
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
                                    int scale = 1)
{
    const string script = "[Script Info]\nScriptType: v4.00+\nPlayResX: " + to_string(640 / scale) +
        "\nPlayResY: " + to_string(480 / scale) + "\nScaledBorderAndShadow: yes\n[Events]\n"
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

TEST(OverallTest, ModSplineRoundsControlPointsAndEndpointsLikeReference)
{
    auto check = [](const string& path, int x, int y, int xy, int mod) {
        auto sample = [&](const string& renderer) {
            return RenderDrawing("\\pos(40,40)", path, 1, {}, renderer)[(y * 640 + x) * 4];
        };
        EXPECT_EQ(xy, sample("vsfilter_textsub"));
        EXPECT_EQ(mod, sample("vsfilter_textsub_mod"));
        EXPECT_EQ(xy, sample("vsfilter_textsub"));
    };
    check("m 4.1875 9.015625 s 2.453125 0.546875 6.90625 2.890625 4.4375 1.046875 c", 43, 42, 195, 197);
    check("m 0.859375 8.484375 s 1.703125 0.15625 7.828125 4.5625 7.296875 10 c", 46, 44, 199, 201);
}

TEST(OverallTest, ModEdgeBlurParsesIntegerTargetsBeforeInterpolation)
{
    const string base = "\\pos(60,60)";
    const auto once = RenderModBox(base + "\\be1", 1);
    const auto twice = RenderModBox(base + "\\be2", 1);
    EXPECT_NE(once, twice);
    EXPECT_EQ(once, RenderModBox(base + "\\be1.9", 1));
    EXPECT_EQ(RenderModBox(base, 1), RenderModBox(base + "\\be0.5", 1));
    const string animated = base + "\\be0\\t(0,2000,\\be3.8)";
    EXPECT_EQ(once, RenderModBox(animated, 0.8));
    EXPECT_EQ(twice, RenderModBox(animated, 1.0));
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
    EXPECT_EQ(1, pixel[0]);
    EXPECT_EQ(1, pixel[1]);
    EXPECT_EQ(255, pixel[2]);
    EXPECT_EQ(RenderModBox(gradient + "\\t(0,1000,\\1vc(FF,FF,FF,FF))", 0.5, 24, 20),
              RenderModBox(animated, 0.5, 24, 20));
}

TEST(OverallTest, ModBlendMatchesReferenceOnGray)
{
    for (int width : {16, 97}) {
        const auto pixels = RenderModBox("\\pos(120,120)\\1a&H80&", 1.5, width, 20);
        for (int x = 120; x < 120 + width; ++x) {
            const auto* pixel = &pixels[(130 * 640 + x) * 4];
            EXPECT_EQ(192, pixel[0]);
            EXPECT_EQ(192, pixel[1]);
            EXPECT_EQ(192, pixel[2]);
            EXPECT_EQ(64, pixel[3]);
        }
    }
    const auto gradient = RenderModBox("\\pos(120,120)\\1va(FF,00,88,FF)", 1.5, 24, 20);
    EXPECT_EQ(171, gradient[(130 * 640 + 130) * 4]);
}

TEST(OverallTest, ModKaraokeUsesPaintedWidthAndIncludesDivider)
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
        EXPECT_EQ(100, lastRed(paint, 0));
        EXPECT_EQ(181, lastRed(paint, 1));
        EXPECT_EQ(221, lastRed(paint, 1.5));
    }
    EXPECT_EQ(193, lastRed("\\blur8", 1));
    EXPECT_EQ(271, lastRed("\\blur8", 1.99));
    EXPECT_EQ(271, lastRed("\\blur8", 2));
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
        def->deinitProc(&fa, &host);
    }
    VirtualdubFilterModuleDeinit(nullptr, &host);
    EXPECT_TRUE(definitions.empty());
}
#endif

TEST(OverallTest, RejectsUnsupportedPixelFormats)
{
    ASSERT_TRUE(g_csri_inst_yyy != NULL);
    csri_fmt format = { CSRI_F_BGR_, 640, 360 };
    ASSERT_EQ(0, csri_request_fmt(g_csri_inst_yyy, &format));
    for (const csri_pixfmt unsupported : { CSRI_F_BGR, CSRI_F_YUY2, CSRI_F_YV12 }) {
        SCOPED_TRACE(static_cast<int>(unsupported));
        format.pixfmt = unsupported;
        EXPECT_NE(0, csri_request_fmt(g_csri_inst_yyy, &format));
    }
}

void OverallTest( float fps /*=25*/, int width/*=1280*/, int height/*=720*/, double start/*=0*/, double end/*=60*/ )
{
    ASSERT_TRUE(g_csri_inst_yyy != NULL);
    ASSERT_GT(fps, 0);
    ASSERT_GT(width, 0);
    ASSERT_GT(height, 0);
    ASSERT_LT(start, end);
    csri_fmt fmt = { CSRI_F_BGR_, static_cast<unsigned>(width), static_cast<unsigned>(height) };
    ASSERT_EQ(0, csri_request_fmt(g_csri_inst_yyy, &fmt));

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
        csri_render(g_csri_inst_yyy, &frame, time);
    }
    EXPECT_TRUE(std::any_of(pixels, pixels + frame_size,
                           [](unsigned char value) { return value != 0; }))
        << "No subtitle pixels were rendered in the requested time range";
    EXPECT_TRUE(std::all_of(buf.data(), pixels,
                           [](unsigned char value) { return value == 0xA5; }));
    EXPECT_TRUE(std::all_of(pixels + frame_size, buf.data() + buf.size(),
                           [](unsigned char value) { return value == 0xA5; }));
}
