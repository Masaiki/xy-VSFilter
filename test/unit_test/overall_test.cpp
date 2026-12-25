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
        HANDLE handle = CreateFileA(file, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (handle == INVALID_HANDLE_VALUE) return false;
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
