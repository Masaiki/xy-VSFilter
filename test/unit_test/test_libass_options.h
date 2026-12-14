#pragma once

#include <gtest/gtest.h>
#include <thread>

#include "LibassRenderOptions.h"
#include "RTS.h"
#include "xy_bitmap.h"

TEST(LibassOptionsTest, NormalizesShaper)
{
    EXPECT_EQ(LIBASS_SHAPER_SIMPLE, NormalizeLibassShaper(LIBASS_SHAPER_SIMPLE));
    EXPECT_EQ(LIBASS_SHAPER_COMPLEX, NormalizeLibassShaper(LIBASS_SHAPER_COMPLEX));
    EXPECT_EQ(LIBASS_SHAPER_COMPLEX, NormalizeLibassShaper(-1));
    EXPECT_EQ(LIBASS_SHAPER_COMPLEX, NormalizeLibassShaper(LIBASS_SHAPER_COUNT));
    EXPECT_EQ(LIBASS_SHAPER_COMPLEX, NormalizeLibassShaper(100));
}

TEST(LibassOptionsTest, NormalizesStyleOverride)
{
    EXPECT_EQ(LIBASS_STYLE_OVERRIDE_NO, NormalizeLibassStyleOverride(LIBASS_STYLE_OVERRIDE_NO));
    EXPECT_EQ(LIBASS_STYLE_OVERRIDE_YES, NormalizeLibassStyleOverride(LIBASS_STYLE_OVERRIDE_YES));
    EXPECT_EQ(LIBASS_STYLE_OVERRIDE_SCALE, NormalizeLibassStyleOverride(LIBASS_STYLE_OVERRIDE_SCALE));
    EXPECT_EQ(LIBASS_STYLE_OVERRIDE_FORCE, NormalizeLibassStyleOverride(LIBASS_STYLE_OVERRIDE_FORCE));
    EXPECT_EQ(LIBASS_STYLE_OVERRIDE_SCALE, NormalizeLibassStyleOverride(-1));
    EXPECT_EQ(LIBASS_STYLE_OVERRIDE_SCALE, NormalizeLibassStyleOverride(LIBASS_STYLE_OVERRIDE_COUNT));
}

TEST(LibassOptionsTest, DefaultsMatchMpv)
{
    LibassRenderOptions options;

    EXPECT_EQ(LIBASS_HINTING_NONE, options.hinting_mode);
    EXPECT_DOUBLE_EQ(1.0, options.font_scale);
    EXPECT_DOUBLE_EQ(0.0, options.line_spacing);
    EXPECT_DOUBLE_EQ(100.0, options.line_position);
    EXPECT_EQ(LIBASS_SHAPER_COMPLEX, options.shaper);
    EXPECT_EQ(LIBASS_STYLE_OVERRIDE_SCALE, options.style_override);
    EXPECT_FALSE(options.scale_signs);
    EXPECT_FALSE(options.justify);
    EXPECT_DOUBLE_EQ(-1.0, options.prune_delay);
    EXPECT_EQ(0, options.glyph_cache_limit);
    EXPECT_EQ(0, options.bitmap_cache_max_size);
    EXPECT_TRUE(options.use_embedded_fonts);
    EXPECT_TRUE(options.style_overrides.IsEmpty());
    EXPECT_TRUE(options.styles_file.IsEmpty());
    EXPECT_TRUE(options.fonts_dir.IsEmpty());
}

TEST(LibassOptionsTest, ClampsDoubleValues)
{
    LibassRenderOptions options;

    options.font_scale = 1000.0;
    options.line_spacing = 2000.0;
    options.line_position = 200.0;
    options.prune_delay = 20000.0;
    options.glyph_cache_limit = -5;
    options.bitmap_cache_max_size = -5;
    options = NormalizeLibassRenderOptions(options);

    EXPECT_DOUBLE_EQ(100.0, options.font_scale);
    EXPECT_DOUBLE_EQ(1000.0, options.line_spacing);
    EXPECT_DOUBLE_EQ(150.0, options.line_position);
    EXPECT_DOUBLE_EQ(10000.0, options.prune_delay);
    EXPECT_EQ(0, options.glyph_cache_limit);
    EXPECT_EQ(0, options.bitmap_cache_max_size);

    options.font_scale = -1.0;
    options.line_spacing = -2000.0;
    options.line_position = -1.0;
    options.prune_delay = -2.0;
    options = NormalizeLibassRenderOptions(options);

    EXPECT_DOUBLE_EQ(0.0, options.font_scale);
    EXPECT_DOUBLE_EQ(-1000.0, options.line_spacing);
    EXPECT_DOUBLE_EQ(0.0, options.line_position);
    EXPECT_DOUBLE_EQ(-1.0, options.prune_delay);
}

TEST(LibassOptionsTest, OverrideBitsFollowMpvSemantics)
{
    const int selective = ASS_OVERRIDE_BIT_SELECTIVE_FONT_SCALE;
    const int force_fields = ASS_OVERRIDE_BIT_FONT_NAME
        | ASS_OVERRIDE_BIT_FONT_SIZE_FIELDS
        | ASS_OVERRIDE_BIT_COLORS
        | ASS_OVERRIDE_BIT_BORDER
        | ASS_OVERRIDE_BIT_BLUR;

    EXPECT_EQ(0, LibassOverrideBits(LIBASS_STYLE_OVERRIDE_NO, false, false));
    EXPECT_EQ(0, LibassOverrideBits(LIBASS_STYLE_OVERRIDE_NO, true, true));
    EXPECT_EQ(0, LibassOverrideBits(LIBASS_STYLE_OVERRIDE_YES, false, false));
    EXPECT_EQ(ASS_OVERRIDE_BIT_JUSTIFY, LibassOverrideBits(LIBASS_STYLE_OVERRIDE_YES, true, false));
    EXPECT_EQ(selective, LibassOverrideBits(LIBASS_STYLE_OVERRIDE_SCALE, false, false));
    EXPECT_EQ(0, LibassOverrideBits(LIBASS_STYLE_OVERRIDE_SCALE, false, true));
    EXPECT_EQ(selective | ASS_OVERRIDE_BIT_JUSTIFY, LibassOverrideBits(LIBASS_STYLE_OVERRIDE_SCALE, true, false));
    EXPECT_EQ(selective | force_fields, LibassOverrideBits(LIBASS_STYLE_OVERRIDE_FORCE, false, false));
    EXPECT_EQ(selective | force_fields | ASS_OVERRIDE_BIT_JUSTIFY, LibassOverrideBits(LIBASS_STYLE_OVERRIDE_FORCE, true, false));
    EXPECT_EQ(force_fields, LibassOverrideBits(LIBASS_STYLE_OVERRIDE_FORCE, false, true));
    // Invalid modes normalize to SCALE (the default), where justify still applies.
    EXPECT_EQ(ASS_OVERRIDE_BIT_JUSTIFY, LibassOverrideBits(static_cast<LibassStyleOverride>(100), true, true));
}

TEST(LibassOptionsTest, ParsesStyleOverrideString)
{
    EXPECT_TRUE(ParseLibassStyleOverrideString(L"").empty());
    EXPECT_TRUE(ParseLibassStyleOverrideString(L"   ").empty());
    EXPECT_TRUE(ParseLibassStyleOverrideString(L",,,").empty());

    std::vector<CStringA> result = ParseLibassStyleOverrideString(L"FontName=Arial");
    ASSERT_EQ(1u, result.size());
    EXPECT_STREQ("FontName=Arial", result[0].GetString());

    result = ParseLibassStyleOverrideString(L"FontName=Arial,Default.Bold=1");
    ASSERT_EQ(2u, result.size());
    EXPECT_STREQ("FontName=Arial", result[0].GetString());
    EXPECT_STREQ("Default.Bold=1", result[1].GetString());

    result = ParseLibassStyleOverrideString(L" FontName=Arial ,, ScaledBorderAndShadow=yes ,");
    ASSERT_EQ(2u, result.size());
    EXPECT_STREQ("FontName=Arial", result[0].GetString());
    EXPECT_STREQ("ScaledBorderAndShadow=yes", result[1].GetString());
}

TEST(LibassOptionsTest, ContextRetainsNormalizedRenderOptions)
{
    STSStyle style;
    ASS_Context context(style);

    LibassRenderOptions options;
    options.font_scale = 500.0;
    options.line_position = 200.0;
    options.shaper = static_cast<LibassShaper>(-3);
    options.style_override = static_cast<LibassStyleOverride>(99);
    options.prune_delay = 20000.0;
    context.ApplyRenderOptions(options);

    EXPECT_DOUBLE_EQ(100.0, context.m_options.font_scale);
    EXPECT_DOUBLE_EQ(150.0, context.m_options.line_position);
    EXPECT_EQ(LIBASS_SHAPER_COMPLEX, context.m_options.shaper);
    EXPECT_EQ(LIBASS_STYLE_OVERRIDE_SCALE, context.m_options.style_override);
    EXPECT_DOUBLE_EQ(10000.0, context.m_options.prune_delay);

    context.SetExtraStyleOverrides({"FontName=Arial"});
    context.SetExtraStyleOverrides({});
}

namespace {
void OpenOptionsScript(CRenderedTextSubtitle& renderer)
{
    char script[] =
        "[Script Info]\nScriptType: v4.00+\nPlayResX: 640\nPlayResY: 360\n"
        "[V4+ Styles]\n"
        "Style: Default,Arial,25,&H00FFFFFF,&H0000FFFF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,0,0,2,10,10,10,1\n"
        "[Events]\n"
        "Dialogue: 0,0:00:00.00,0:00:02.00,Default,,0,0,0,,Hello\n"
        "Dialogue: 0,0:00:03.00,0:00:05.00,Default,,0,0,0,,World\n";
    ASSERT_TRUE(renderer.Open(reinterpret_cast<BYTE*>(script), sizeof(script) - 1,
        DEFAULT_CHARSET, L"CSRI memory subtitles"));
    ASSERT_TRUE(renderer.m_ass_context.m_assloaded);
}

ASS_Image* RenderOptionsFrame(ASS_Context& context, int time)
{
    ass_set_frame_size(context.m_renderer.get(), 640, 360);
    return context.RenderFrame(time, nullptr);
}
}

TEST(LibassOptionsTest, ForceUsesDefaultStyleAtOpenAndOnChange)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    LibassRenderOptions options;
    options.style_override = LIBASS_STYLE_OVERRIDE_FORCE;
    renderer.SetLibassRenderOptions(options);
    ASSERT_NO_FATAL_FAILURE(OpenOptionsScript(renderer));
    STSStyle style;
    style.fontName = L"Arial";
    style.colors[0] = RGB(17, 34, 51);
    style.alpha[0] = 0x40;
    ASSERT_TRUE(renderer.SetDefaultStyle(style));
    for (int i = 0; i < 2; ++i) {
        if (i == 1) {
            options.style_override = LIBASS_STYLE_OVERRIDE_SCALE;
            renderer.SetLibassRenderOptions(options);
            options.style_override = LIBASS_STYLE_OVERRIDE_FORCE;
            renderer.SetLibassRenderOptions(options);
        }
        ASS_Image* image = RenderOptionsFrame(renderer.m_ass_context, 1000);
        while (image && image->type != ASS_Image::IMAGE_TYPE_CHARACTER) image = image->next;
        ASSERT_NE(nullptr, image);
        EXPECT_EQ(0x11223340u, image->color);
    }
}

TEST(LibassOptionsTest, FileEventsSurviveBackwardSeekWithPruning)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    LibassRenderOptions options;
    options.prune_delay = 0;
    renderer.SetLibassRenderOptions(options);
    ASSERT_NO_FATAL_FAILURE(OpenOptionsScript(renderer));
    auto& context = renderer.m_ass_context;
    EXPECT_NE(nullptr, RenderOptionsFrame(context, 1000));
    EXPECT_NE(nullptr, RenderOptionsFrame(context, 4000));
    EXPECT_NE(nullptr, RenderOptionsFrame(context, 1000));
}

TEST(LibassOptionsTest, RemovingOverridesRestoresOriginalTrack)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    LibassRenderOptions options;
    options.style_overrides = L"FontSize=80,PlayResX=1280";
    renderer.SetLibassRenderOptions(options);
    ASSERT_NO_FATAL_FAILURE(OpenOptionsScript(renderer));
    auto& track = renderer.m_ass_context.m_track;
    ASSERT_EQ(2, track->n_events);
    EXPECT_EQ(80, track->styles[track->events[0].Style].FontSize);
    options.style_overrides = L"Bold=1";
    renderer.SetLibassRenderOptions(options);
    EXPECT_EQ(25, track->styles[track->events[0].Style].FontSize);
    EXPECT_EQ(640, track->PlayResX);
    options.style_overrides.Empty();
    renderer.SetLibassRenderOptions(options);
    EXPECT_EQ(0, track->styles[track->events[0].Style].Bold);
}

TEST(LibassOptionsTest, RebuildKeepsOnlyBufferedStreamEvents)
{
    STSStyle style;
    ASS_Context context(style);
    char header[] =
        "[Script Info]\nScriptType: v4.00+\nPlayResX: 640\nPlayResY: 360\n"
        "[V4+ Styles]\n"
        "Style: Default,Arial,25,&H00FFFFFF,&H0000FFFF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,0,0,2,10,10,10,1\n"
        "[Events]\nFormat: Layer, Start, End, Name, Style, MarginL, MarginR, MarginV, Effect, Text\n";
    LibassRenderOptions options;
    options.prune_delay = 0;
    context.ApplyRenderOptions(options);
    ASSERT_TRUE(context.LoadASSTrack(header, sizeof(header) - 1));
    char old[] = "1,0,,Default,0,0,0,,Expired";
    char live[] = "2,1,Actor,Default,5,6,7,,Still, visible";
    context.ProcessChunk(old, sizeof(old) - 1, 0, 1000);
    context.ProcessChunk(live, sizeof(live) - 1, 2000, 2000);
    ASSERT_NE(nullptr, RenderOptionsFrame(context, 2500));
    ASSERT_EQ(1, context.m_track->n_events);
    options.style_overrides = L"FontSize=80";
    context.ApplyRenderOptions(options);
    ASSERT_EQ(1, context.m_track->n_events);
    const auto& event = context.m_track->events[0];
    EXPECT_EQ(2, event.ReadOrder);
    EXPECT_EQ(2000, event.Start);
    EXPECT_STREQ("Actor", event.Name);
    EXPECT_STREQ("Still, visible", event.Text);
    EXPECT_EQ(80, context.m_track->styles[event.Style].FontSize);
    options.style_override = LIBASS_STYLE_OVERRIDE_NO;
    context.ApplyRenderOptions(options);
    ASSERT_EQ(1, context.m_track->n_events);
    EXPECT_EQ(25, context.m_track->styles[context.m_track->events[0].Style].FontSize);
    context.FlushEvents();
    context.SetExtraStyleOverrides({"FontSize=30"});
    EXPECT_EQ(0, context.m_track->n_events);
}

TEST(LibassOptionsTest, StreamingWorkersUseAcceptedPacketsAndInvalidatePredictions)
{
    if (std::thread::hardware_concurrency() < 4) return;
    STSStyle style;
    ASS_Context context(style);
    char header[] =
        "[Script Info]\nScriptType: v4.00+\nPlayResX: 640\nPlayResY: 360\n"
        "[V4+ Styles]\n"
        "Style: Default,Arial,25,&H00FFFFFF,&H0000FFFF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,0,0,2,10,10,10,1\n"
        "[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";
    LibassRenderOptions options;
    options.prune_delay = 0;
    context.ApplyRenderOptions(options);
    ASSERT_TRUE(context.LoadASSTrack(header, sizeof(header) - 1));
    const RECT rect = { 0, 0, 640, 360 };
    const SIZE size = { 640, 360 };
    const auto cfg = XySubRenderFrameCreater::GetDefaultCreater()->SnapshotConfig(XY_CS_ARGB, rect, rect);
    auto queue = [&](int ms) { return context.QueueFrame(cfg, size, 8, ms * 10000LL, 25, true); };
    auto engage = [&]() {
        for (int i = 0; i < 3; ++i) context.RecordFrameTime(i * 400000LL, 25, 30);
        for (int i = 0; i < 200; ++i) {
            auto frame = queue(120);
            if (frame.valid()) return frame;
            Sleep(10);
        }
        return AssFrame();
    };
    auto count = [](const AssFrame& frame) {
        int n = -1;
        if (frame.valid()) frame.get()->GetBitmapCount(&n);
        return n;
    };
    const char first[] = "1,0,Default,,0,0,0,,{\\pos(80,100)}First";
    const char late[] = "2,0,Default,,0,0,0,,{\\pos(480,100)}Late";
    context.ProcessChunk(first, sizeof(first) - 1, 0, 190);
    auto requested = engage();
    context.ProcessChunk(late, sizeof(late) - 1, 100, 900);
    context.ProcessChunk(late, sizeof(late) - 1, 100, 900);
    EXPECT_EQ(1, count(requested));
    EXPECT_EQ(2, count(queue(160)));
    EXPECT_EQ(1, count(queue(200)));
    ASSERT_EQ(1, context.m_track->n_events);
    EXPECT_EQ(1, count(queue(120)));
    context.FlushEvents();
    EXPECT_EQ(0, count(engage()));
    context.ProcessChunk(first, sizeof(first) - 1, 0, 500);
    EXPECT_EQ(1, count(queue(160)));
    const char a[] = "3,0,Default,,0,0,0,,One";
    const char b[] = "4,0,Default,,0,0,0,,Two";
    context.ProcessChunk(a, sizeof(a) - 1, 0, 500);
    context.ProcessChunk(b, sizeof(b) - 1, 100, 500);
    EXPECT_FALSE(queue(200).valid());
}

TEST(LibassOptionsTest, WorkerTimingMatchesPrimaryAcrossDormantTransformsAndSeek)
{
    if (std::thread::hardware_concurrency() < 4) return;
    STSStyle style;
    ASS_Context context(style);
    char header[] =
        "[Script Info]\nScriptType: v4.00+\nPlayResX: 640\nPlayResY: 360\n"
        "[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";
    ASSERT_TRUE(context.LoadASSTrack(header, sizeof(header) - 1));
    const char packet[] = "1,0,Default,,0,0,0,,{\\pos(100,100)\\p1\\bord0\\shad0\\fad(80,100)"
        "\\t(300.5,600.2,\\1c&H0000FF&)}m 0 0 l 80 0 80 40 0 40";
    context.ProcessChunk(packet, sizeof(packet) - 1, 0, 1000);
    const RECT rect = {0, 0, 640, 360};
    const SIZE size = {640, 360};
    const auto cfg = XySubRenderFrameCreater::GetDefaultCreater()->SnapshotConfig(XY_CS_ARGB, rect, rect);
    ass_set_frame_size(context.m_renderer.get(), 640, 360);
    ass_set_storage_size(context.m_renderer.get(), 640, 360);
    for (int i = 0; i < 3; ++i) context.RecordFrameTime(i * 400000LL, 25, 30);
    for (int ms : {100, 150, 200, 299, 300, 301, 450, 600, 601, 750, 899, 901, 950, 1000, 400, 50}) {
        SCOPED_TRACE(ms);
        AssFrame task;
        for (int i = 0; i < 200 && !task.valid(); ++i) {
            task = context.QueueFrame(cfg, size, 1, ms * 10000LL, 25, false);
            if (!task.valid()) Sleep(10);
        }
        ASSERT_TRUE(task.valid());
        auto actual = task.get();
        if (ms == 100) {
            // Cached frames do not measure primary rendering cost. Playback
            // must not repeatedly switch to the primary during a static run.
            for (int t = 101; t < 150; ++t) {
                auto hit = context.QueueFrame(cfg, size, 1, t * 10000LL, 25, false);
                ASSERT_TRUE(hit.valid());
                ASSERT_TRUE(hit.get().p != nullptr);
            }
        }
        int changed = 0, n = 0, expectedCount = 0;
        AssBitmapCache cold;
        CComPtr<IXySubRenderFrame> expected = CompositeLibassImages(context.RenderFrame(ms, &changed), cfg, 1, cold);
        ASSERT_EQ(S_OK, actual->GetBitmapCount(&n));
        ASSERT_EQ(S_OK, expected->GetBitmapCount(&expectedCount));
        ASSERT_EQ(expectedCount, n);
        ASSERT_EQ(ms < 1000 ? 1 : 0, n);
        if (!n) continue;
        SIZE a, b;
        LPCVOID x, y;
        int pitchX, pitchY;
        ASSERT_EQ(S_OK, actual->GetBitmap(0, nullptr, nullptr, &a, &x, &pitchX));
        ASSERT_EQ(S_OK, expected->GetBitmap(0, nullptr, nullptr, &b, &y, &pitchY));
        ASSERT_EQ(a.cx, b.cx);
        ASSERT_EQ(a.cy, b.cy);
        for (int row = 0; row < a.cy; ++row)
            ASSERT_EQ(0, memcmp(static_cast<const BYTE*>(x) + row * pitchX,
                                static_cast<const BYTE*>(y) + row * pitchY, a.cx * 4));
    }
}

TEST(LibassOptionsTest, EmptyLinesAndOverridesEngagePoolAndMatchPrimary)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    LibassRenderOptions options;
    options.style_override = LIBASS_STYLE_OVERRIDE_FORCE;
    options.style_overrides = L"FontSize=36";
    renderer.SetLibassRenderOptions(options);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_LIBASS;

    char script[] =
        "[Script Info]\nScriptType: v4.00+\nPlayResX: 640\nPlayResY: 360\n"
        "[V4+ Styles]\n"
        "Style: Default,Arial,25,&H00FFFFFF,&H0000FFFF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,0,0,2,10,10,10,1\n"
        "[Events]\n"
        "Dialogue: 0,0:00:00.00,0:00:10.00,Default,,0,0,0,,\n"
        "Dialogue: 0,0:00:00.00,0:00:10.00,Default,,0,0,0,,{}\n"
        "Dialogue: 0,0:00:00.00,0:00:10.00,Default,,0,0,0,,{\\pos(320,180)}Hi\n";
    ASSERT_TRUE(renderer.Open(reinterpret_cast<BYTE*>(script), sizeof(script) - 1,
        DEFAULT_CHARSET, L"CSRI memory subtitles"));
    ASSERT_TRUE(renderer.m_ass_context.m_assloaded);
    EXPECT_TRUE(renderer.m_ass_context.CanPreRender());

    STSStyle style;
    style.fontName = L"Arial";
    style.fontSize = 36;
    style.colors[0] = RGB(32, 96, 200);
    style.alpha[0] = 0x20;
    ASSERT_TRUE(renderer.SetDefaultStyle(style));
    EXPECT_TRUE(renderer.m_ass_context.CanPreRender());

    const RECT rect = { 0, 0, 640, 360 };
    const SIZE size = { 640, 360 };
    const auto cfg = XySubRenderFrameCreater::GetDefaultCreater()->SnapshotConfig(XY_CS_ARGB, rect, rect);

    renderer.m_ass_context.RecordFrameTime(10000000LL, 25.0, 30.0);
    renderer.m_ass_context.RecordFrameTime(10400000LL, 25.0, 30.0);
    renderer.m_ass_context.RecordFrameTime(10800000LL, 25.0, 30.0);

    if (std::thread::hardware_concurrency() < 4)
        return;

    AssFrame queued;
    for (int attempt = 0; attempt < 200; ++attempt) {
        queued = renderer.m_ass_context.QueueFrame(
            cfg, size, 8, 11200000LL + attempt * 400000LL, 25.0, false);
        if (queued.valid()) break;
        Sleep(10);
    }
    ASSERT_TRUE(queued.valid());
    CComPtr<IXySubRenderFrame> pooled = queued.get();
    ASSERT_TRUE(pooled != NULL);

    ass_set_storage_size(renderer.m_ass_context.m_renderer.get(), size.cx, size.cy);
    ass_set_frame_size(renderer.m_ass_context.m_renderer.get(), size.cx, size.cy);
    int changed = 0;
    ASS_Image* img = renderer.m_ass_context.RenderFrame(1120, &changed);
    AssBitmapCache cold;
    CComPtr<IXySubRenderFrame> primary = CompositeLibassImages(img, cfg, 8, cold);
    ASSERT_TRUE(primary != NULL);

    int pooled_count = 0, primary_count = 0;
    EXPECT_HRESULT_SUCCEEDED(pooled->GetBitmapCount(&pooled_count));
    EXPECT_HRESULT_SUCCEEDED(primary->GetBitmapCount(&primary_count));
    ASSERT_GT(pooled_count, 0);
    ASSERT_EQ(primary_count, pooled_count);
    for (int i = 0; i < pooled_count; ++i) {
        POINT p1 = {}, p2 = {};
        SIZE s1 = {}, s2 = {};
        LPCVOID buf1 = nullptr, buf2 = nullptr;
        int pitch1 = 0, pitch2 = 0;
        EXPECT_HRESULT_SUCCEEDED(pooled->GetBitmap(i, NULL, &p1, &s1, &buf1, &pitch1));
        EXPECT_HRESULT_SUCCEEDED(primary->GetBitmap(i, NULL, &p2, &s2, &buf2, &pitch2));
        EXPECT_EQ(p1.x, p2.x);
        EXPECT_EQ(p1.y, p2.y);
        EXPECT_EQ(s1.cx, s2.cx);
        EXPECT_EQ(s1.cy, s2.cy);
        EXPECT_EQ(pitch1, pitch2);
        for (int y = 0; y < s1.cy; ++y) {
            EXPECT_EQ(0, memcmp(static_cast<const BYTE*>(buf1) + y * pitch1,
                                static_cast<const BYTE*>(buf2) + y * pitch2,
                                static_cast<size_t>(s1.cx) * 4));
        }
    }
}

TEST(LibassOptionsTest, PoolBlocksLinesLibassStillCollides)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_LIBASS;

    // libass positions only \pos and \org with 2 arguments and \move with 4 or 6, so the
    // 0-11 s and 40-51 s lines still collide and must stay on the primary renderer.
    char script[] =
        "[Script Info]\nScriptType: v4.00+\nPlayResX: 640\nPlayResY: 360\n"
        "[V4+ Styles]\n"
        "Style: Default,Arial,25,&H00FFFFFF,&H0000FFFF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,0,0,2,10,10,10,1\n"
        "[Events]\n"
        "Dialogue: 0,0:00:00.00,0:00:10.00,Default,,0,0,0,,{\\pos(1)}A\n"
        "Dialogue: 0,0:00:01.00,0:00:11.00,Default,,0,0,0,,{\\pos(1)}B\n"
        "Dialogue: 0,0:00:20.00,0:00:30.00,Default,,0,0,0,,{\\pos(100,100)}C\n"
        "Dialogue: 0,0:00:21.00,0:00:31.00,Default,,0,0,0,,{\\pos(100,200)}D\n"
        "Dialogue: 0,0:00:40.00,0:00:50.00,Default,,0,0,0,,{\\move(1,2,3)}E\n"
        "Dialogue: 0,0:00:41.00,0:00:51.00,Default,,0,0,0,,{\\move(1,2,3)}F\n";
    ASSERT_TRUE(renderer.Open(reinterpret_cast<BYTE*>(script), sizeof(script) - 1,
        DEFAULT_CHARSET, L"CSRI memory subtitles"));
    ASSERT_TRUE(renderer.m_ass_context.CanPreRender());

    const RECT rect = { 0, 0, 640, 360 };
    const SIZE size = { 640, 360 };
    const auto cfg = XySubRenderFrameCreater::GetDefaultCreater()->SnapshotConfig(XY_CS_ARGB, rect, rect);

    // Three slow primary frames engage the pool.
    renderer.m_ass_context.RecordFrameTime(220000000LL, 25.0, 30.0);
    renderer.m_ass_context.RecordFrameTime(220400000LL, 25.0, 30.0);
    renderer.m_ass_context.RecordFrameTime(220800000LL, 25.0, 30.0);

    if (std::thread::hardware_concurrency() < 4)
        return;

    AssFrame queued;
    for (int attempt = 0; attempt < 200 && !queued.valid(); ++attempt) {
        queued = renderer.m_ass_context.QueueFrame(cfg, size, 8, 225000000LL, 25.0, false);
        if (!queued.valid()) Sleep(10);
    }
    ASSERT_TRUE(queued.valid());
    queued.wait();

    EXPECT_FALSE(renderer.m_ass_context.QueueFrame(cfg, size, 8, 50000000LL, 25.0, false).valid());
    EXPECT_FALSE(renderer.m_ass_context.QueueFrame(cfg, size, 8, 450000000LL, 25.0, false).valid());
    EXPECT_TRUE(renderer.m_ass_context.QueueFrame(cfg, size, 8, 226000000LL, 25.0, false).valid());
}
