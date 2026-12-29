#include "stdafx.h"
#include <gtest/gtest.h>
#include <limits>
#include <vector>

#include "LibassRenderOptions.h"
#include "RTS.h"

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

TEST(LibassOptionsTest, NaNUsesEachOptionDefault)
{
    LibassRenderOptions opts;
    opts.font_scale = opts.line_spacing = opts.line_position = opts.prune_delay =
        std::numeric_limits<double>::quiet_NaN();
    EXPECT_TRUE(NormalizeLibassRenderOptions(opts) == LibassRenderOptions{});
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
    return context.RenderImages(time);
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
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    auto& context = renderer.m_ass_context;
    char header[] =
        "[Script Info]\nScriptType: v4.00+\nPlayResX: 640\nPlayResY: 360\n"
        "[V4+ Styles]\n"
        "Style: Default,Arial,25,&H00FFFFFF,&H0000FFFF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,0,0,2,10,10,10,1\n"
        "[Events]\nFormat: Layer, Start, End, Name, Style, MarginL, MarginR, MarginV, Effect, Text\n";
    LibassRenderOptions options;
    options.prune_delay = 0;
    renderer.SetLibassRenderOptions(options);
    renderer.OpenEmbeddedAss(header, sizeof(header) - 1, false);
    ASSERT_TRUE(context.m_assloaded);
    renderer.ReceiveAssPacket({"1,0,,Default,0,0,0,,Expired", 0, 10000000});
    renderer.ReceiveAssPacket({"2,1,Actor,Default,5,6,7,,Still, visible", 20000000, 40000000});
    // A malformed packet is independently rejected by the parser on every rebuild.
    renderer.ReceiveAssPacket({"3,0", 0, 80000000});
    ASSERT_EQ(2, context.m_track->n_events);
    CComPtr<IXySubRenderFrame> frame;
    const RECT rect = {0, 0, 640, 360};
    const SIZE size = {640, 360};
    ASSERT_EQ(S_OK, renderer.RenderEx(&frame, MSP_RGBA, rect, rect, size, 25000000, 25.0));
    ASSERT_TRUE(frame != nullptr);
    int count = 0;
    ASSERT_EQ(S_OK, frame->GetBitmapCount(&count));
    EXPECT_GT(count, 0);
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
    renderer.ResetEmbeddedEvents();
    context.SetExtraStyleOverrides({"FontSize=30"});
    EXPECT_EQ(0, context.m_track->n_events);
}
