#include "stdafx.h"

#include <afxwin.h>
#include <baseclasses/streams.h>
#include <gtest/gtest.h>
#include <algorithm>
#include <vector>

#include "flyweight_base_types.h"
#include "RTS.h"
#include "cache_manager.h"

namespace
{
class TestableText : public CText
{
public:
    TestableText(const FwSTSStyle& style, const CStringW& text, TextRendererMode mode)
        : CText(style, text, 0, 0, 0, 1.0, 1.0, mode)
    {
    }

    bool CapturePath(PathData* path)
    {
        return CreatePath(path);
    }
};

static PathData CaptureGdiPath(const STSStyle& style, const CStringW& text, bool* has_missing_glyph)
{
    HDC hdc = CreateCompatibleDC(NULL);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, 0xffffff);
    SetMapMode(hdc, MM_TEXT);
    FwCMyFont font(style);
    HFONT old_font = SelectFont(hdc, font.get());

    std::vector<WORD> glyphs(text.GetLength());
    GetGlyphIndicesW(hdc, text, text.GetLength(), glyphs.data(), GGI_MARK_NONEXISTING_GLYPHS);
    *has_missing_glyph = std::find(glyphs.begin(), glyphs.end(), 0xffff) != glyphs.end();

    PathData path;
    path.BeginPath(hdc);
    TextOutW(hdc, 0, 0, text, text.GetLength());
    path.EndPath(hdc);

    SelectFont(hdc, old_font);
    DeleteDC(hdc);
    return path;
}
}

TEST(FontFallbackTest, NormalizesInvalidModesToLegacyGdi)
{
    EXPECT_EQ(TEXT_RENDERER_LEGACY_GDI, NormalizeTextRendererMode(TEXT_RENDERER_LEGACY_GDI));
    EXPECT_EQ(TEXT_RENDERER_LEGACY_GDI, NormalizeTextRendererMode(-1));
    EXPECT_EQ(TEXT_RENDERER_LEGACY_GDI, NormalizeTextRendererMode(TEXT_RENDERER_MODE_COUNT));
}

TEST(FontFallbackTest, UsesFallbackForOneMissingGlyphInMixedString)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);

    STSStyle style;
    style.fontName = L"Arial";
    style.fontSize = 96;
    FwSTSStyle flyweight_style(style);

    CStringW text(L"ABC\x2919" L"DEF");
    bool has_missing_glyph = false;
    PathData gdi_path = CaptureGdiPath(style, text, &has_missing_glyph);

    TestableText legacy_text(flyweight_style, text, TEXT_RENDERER_LEGACY_GDI);
    TestableText auto_text(flyweight_style, text, TEXT_RENDERER_AUTO_FALLBACK);
    TestableText uniscribe_text(flyweight_style, text, TEXT_RENDERER_UNISCRIBE);
    PathData legacy_path;
    PathData auto_path;
    PathData uniscribe_path;

    ASSERT_TRUE(has_missing_glyph);
    ASSERT_TRUE(legacy_text.CapturePath(&legacy_path));
    ASSERT_TRUE(auto_text.CapturePath(&auto_path));
    ASSERT_TRUE(uniscribe_text.CapturePath(&uniscribe_path));
    EXPECT_TRUE(legacy_path == gdi_path);
    EXPECT_GT(auto_path.mPathPoints, 0);
    EXPECT_FALSE(auto_path == legacy_path);
    EXPECT_TRUE(uniscribe_path == auto_path);
}

TEST(FontFallbackTest, PreservesOutlineWhenSelectedFontHasGlyph)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);

    STSStyle style;
    style.fontName = L"Arial";
    style.fontSize = 96;
    FwSTSStyle flyweight_style(style);

    CStringW text(L"ABCDEF");
    bool has_missing_glyph = false;
    PathData gdi_path = CaptureGdiPath(style, text, &has_missing_glyph);

    TestableText auto_text(flyweight_style, text, TEXT_RENDERER_AUTO_FALLBACK);
    TestableText uniscribe_text(flyweight_style, text, TEXT_RENDERER_UNISCRIBE);
    PathData auto_path;
    PathData uniscribe_path;

    ASSERT_FALSE(has_missing_glyph);
    ASSERT_TRUE(auto_text.CapturePath(&auto_path));
    ASSERT_TRUE(uniscribe_text.CapturePath(&uniscribe_path));
    EXPECT_TRUE(auto_path == gdi_path);
    EXPECT_GT(uniscribe_path.mPathPoints, 0);
}

TEST(FontFallbackTest, ScalesRawWidthWithoutLosingHalfStep)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    STSStyle style;
    style.fontName = L"Arial";
    style.fontSize = 96;
    FwCMyFont font(style);
    CDC dc;
    ASSERT_TRUE(dc.CreateCompatibleDC(nullptr));
    HFONT old = SelectFont(dc.GetSafeHdc(), font.get());
    const int glyphWidth = dc.GetTextExtent(L"A", 1).cx;
    SelectFont(dc.GetSafeHdc(), old);

    // Control the measured advance independently of the installed Arial version.
    style.fontSpacing = 3120 - glyphWidth;
    auto width = [&](double percent) {
        style.fontScaleX = percent;
        CText text(FwSTSStyle(style), L"A", 0, 0, 0);
        return text.m_width;
    };
    EXPECT_EQ(390, width(100));
    EXPECT_EQ(449, width(115));
    EXPECT_EQ(780, width(200));
    EXPECT_EQ(390, width(100));
}

TEST(FontFallbackTest, ModQuantizesGlyphOrientationAtGdiPrecision)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.SetVsFilterCompatibilityMode(VSFILTER_COMPATIBILITY_MOD);
    const CSize size(640, 360);
    const CRect rect(0, 0, 640, 360);
    renderer.m_dstScreenSize = size;
    renderer.CreateDefaultStyle(DEFAULT_CHARSET)->fontName = L"Arial";
    renderer.Add(L"{\\an8\\fs32\\fsp1\\frs0}dddddddd"
                 L"{\\frs0.09}dddddddd{\\frs-0.09}dddddddd"
                 L"{\\frs0.1}dddddddd{\\frs360.1}dddddddd"
                 L"{\\frs-0.1}dddddddd{\\frs0.09\\t(0,1000,\\frs0.15)}dddddddd", true, 0, 1000);
    renderer.Sort();
    ASSERT_TRUE(renderer.Init(rect, rect, size));

    CSubtitle2List lines;
    ASSERT_EQ(S_OK, renderer.ParseScript(500 * 10000LL, 25, &lines));
    ASSERT_FALSE(lines.IsEmpty());
    auto& words = lines.GetHead().s->m_words;
    ASSERT_EQ(7u, words.GetCount());
    POSITION pos = words.GetHeadPosition();
    const auto plain = words.GetNext(pos);
    for (double angle : {0.0, 0.0, 0.1, 0.1, -0.1, 0.1}) {
        const auto word = words.GetNext(pos);
        if (angle == 0) {
            EXPECT_FALSE(word->m_mod_style);
            EXPECT_EQ(plain->m_width, word->m_width);
        } else {
            ASSERT_TRUE(word->m_mod_style);
            EXPECT_DOUBLE_EQ(angle, word->m_mod_style->font_orientation);
        }
        PathDataCacheKey key(*word), plainKey(*plain);
        key.UpdateHashValue();
        plainKey.UpdateHashValue();
        EXPECT_EQ(angle == 0, key == plainKey);
    }
}

TEST(FontFallbackTest, PreservesFractionalFontOverridesAndNestedTransformClock)
{
    for (auto mode : {VSFILTER_COMPATIBILITY_XY, VSFILTER_COMPATIBILITY_MOD}) {
        SCOPED_TRACE(mode);
        CCritSec lock;
        CRenderedTextSubtitle renderer(&lock);
        renderer.SetRenderBackend(SUBTITLE_RENDER_BACKEND_VSFILTER);
        renderer.SetVsFilterCompatibilityMode(mode);
        const CSize size(640, 360);
        const CRect rect(0, 0, size.cx, size.cy);
        renderer.m_dstScreenSize = size;
        auto* base = renderer.CreateDefaultStyle(DEFAULT_CHARSET);
        base->fontSize = 32;
        base->fontSpacing = -0.5;
        auto* tighter = new STSStyle(*base);
        tighter->fontSpacing = -2.25;
        renderer.AddStyle(L"Tighter", tighter);
        renderer.Add(L"{\\fs32.9}A{\\r\\fs+1.9\\fsp-1.25}B{\\r\\fs-1.9}C"
                     L"{\\r\\t(0,1000,\\fs+1.9)}D"
                     L"{\\r\\t(0,1000,\\clip(0,0,640,360)\\fs64)}E"
                     L"{\\r\\t(0,1000,\\t(0,2000,\\bord0)\\fs64)}F"
                     L"{\\rTighter\\t(0,1e3,\\fs64)}G"
                     L"{\\r\\fsp1e999\\fscx100\\t(0,1000,\\fscx100.00005)}H", true, 0, 1000);
        renderer.Sort();
        ASSERT_TRUE(renderer.Init(rect, rect, size));
        CSubtitle2List lines;
        ASSERT_EQ(S_OK, renderer.ParseScript(500 * 10000LL, 25, &lines));
        ASSERT_FALSE(lines.IsEmpty());
        auto& words = lines.GetHead().s->m_words;
        ASSERT_EQ(8u, words.GetCount());
        POSITION pos = words.GetHeadPosition();
        const auto& first = words.GetNext(pos)->m_style.get();
        EXPECT_DOUBLE_EQ(32.9, first.fontSize / 64);
        EXPECT_DOUBLE_EQ(mode == VSFILTER_COMPATIBILITY_MOD ? -0.5 : 0.0, first.fontSpacing / 64);
        const auto& larger = words.GetNext(pos)->m_style.get();
        EXPECT_DOUBLE_EQ(38.08, larger.fontSize / 64);
        EXPECT_DOUBLE_EQ(-1.25, larger.fontSpacing / 64);
        EXPECT_DOUBLE_EQ(25.92, words.GetNext(pos)->m_style.get().fontSize / 64);
        EXPECT_DOUBLE_EQ(35.04, words.GetNext(pos)->m_style.get().fontSize / 64);
        // Both nested tags leave \fs64 on the outer clock.
        EXPECT_DOUBLE_EQ(48, words.GetNext(pos)->m_style.get().fontSize / 64);
        EXPECT_DOUBLE_EQ(48, words.GetNext(pos)->m_style.get().fontSize / 64);
        const auto& named = words.GetNext(pos)->m_style.get();
        EXPECT_DOUBLE_EQ(64, named.fontSize / 64);
        EXPECT_DOUBLE_EQ(mode == VSFILTER_COMPATIBILITY_MOD ? -2.25 : 0.0, named.fontSpacing / 64);
        const auto& last = words.GetNext(pos)->m_style.get();
        EXPECT_DOUBLE_EQ(0, last.fontSpacing);
        EXPECT_DOUBLE_EQ(100.000025, last.fontScaleX);
    }
}

TEST(FontFallbackTest, SeparatesCachesByRendererMode)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);

    STSStyle style;
    style.fontName = L"Arial";
    style.fontSize = 96;
    FwSTSStyle flyweight_style(style);

    TestableText legacy_text(flyweight_style, L"ABC\x2919" L"DEF", TEXT_RENDERER_LEGACY_GDI);
    TestableText auto_text(flyweight_style, L"ABC\x2919" L"DEF", TEXT_RENDERER_AUTO_FALLBACK);
    PathDataCacheKey legacy_key(legacy_text);
    PathDataCacheKey auto_key(auto_text);

    legacy_key.UpdateHashValue();
    auto_key.UpdateHashValue();
    EXPECT_FALSE(legacy_key == auto_key);
    EXPECT_NE(legacy_key.GetHashValue(), auto_key.GetHashValue());

    TextInfoCacheKey legacy_info_key;
    legacy_info_key.m_str_id = 42;
    legacy_info_key.m_style = flyweight_style;
    legacy_info_key.m_text_renderer_mode = TEXT_RENDERER_LEGACY_GDI;
    legacy_info_key.UpdateHashValue();
    TextInfoCacheKey auto_info_key;
    auto_info_key.m_str_id = 42;
    auto_info_key.m_style = flyweight_style;
    auto_info_key.m_text_renderer_mode = TEXT_RENDERER_AUTO_FALLBACK;
    auto_info_key.UpdateHashValue();

    EXPECT_FALSE(legacy_info_key == auto_info_key);
    EXPECT_NE(legacy_info_key.GetHashValue(), auto_info_key.GetHashValue());
}
