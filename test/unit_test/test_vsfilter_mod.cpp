#include "stdafx.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <vector>

#include "VsFilterCompatibility.h"
#include "RTS.h"
#include "cache_manager.h"
#include "mod_style.h"
#include "xy_bitmap.h"
#include "draw_item.h"
#include "xy_overlay_paint_machine.h"

namespace
{
const BYTE kModTestPng[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a,
    0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
    0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4,
    0x89, 0x00, 0x00, 0x00, 0x01, 0x73, 0x52, 0x47,
    0x42, 0x00, 0xae, 0xce, 0x1c, 0xe9, 0x00, 0x00,
    0x00, 0x04, 0x67, 0x41, 0x4d, 0x41, 0x00, 0x00,
    0xb1, 0x8f, 0x0b, 0xfc, 0x61, 0x05, 0x00, 0x00,
    0x00, 0x09, 0x70, 0x48, 0x59, 0x73, 0x00, 0x00,
    0x0e, 0xc3, 0x00, 0x00, 0x0e, 0xc3, 0x01, 0xc7,
    0x6f, 0xa8, 0x64, 0x00, 0x00, 0x00, 0x0d, 0x49,
    0x44, 0x41, 0x54, 0x18, 0x57, 0x63, 0x10, 0x54,
    0x32, 0x6e, 0x00, 0x00, 0x01, 0x95, 0x00, 0xe7,
    0x44, 0x5d, 0xe0, 0x78, 0x00, 0x00, 0x00, 0x00,
    0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};

class ScopedTempPng
{
public:
    ScopedTempPng()
    {
        wchar_t directory[MAX_PATH] = {};
        wchar_t path[MAX_PATH] = {};
        if (GetTempPathW(_countof(directory), directory)
                && GetTempFileNameW(directory, L"xym", 0, path)) {
            m_path = path;
            DeleteFileW(m_path);
        }
    }

    ~ScopedTempPng()
    {
        if (!m_path.IsEmpty()) {
            DeleteFileW(m_path);
        }
    }

    bool IsValid() const
    {
        return !m_path.IsEmpty();
    }

    const CStringW& GetPath() const
    {
        return m_path;
    }

    bool Write() const
    {
        HANDLE file = CreateFileW(m_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, NULL);
        if (file == INVALID_HANDLE_VALUE) {
            return false;
        }
        DWORD written = 0;
        const BOOL succeeded = WriteFile(file, kModTestPng,
            static_cast<DWORD>(sizeof(kModTestPng)), &written, NULL);
        CloseHandle(file);
        return succeeded && written == sizeof(kModTestPng);
    }

private:
    CStringW m_path;
};

SharedPtrCWord FindTextWord(CSubtitle* subtitle, int index)
{
    if (!subtitle) {
        return SharedPtrCWord();
    }

    POSITION position = subtitle->m_words.GetHeadPosition();
    while (position) {
        const SharedPtrCWord word = subtitle->m_words.GetNext(position);
        if (!word->m_fLineBreak && index-- == 0) {
            return word;
        }
    }
    return SharedPtrCWord();
}
}

TEST(VsFilterModTest, NormalizesCompatibilityMode)
{
    EXPECT_EQ(VSFILTER_COMPATIBILITY_XY,
        NormalizeVsFilterCompatibilityMode(VSFILTER_COMPATIBILITY_XY));
    EXPECT_EQ(VSFILTER_COMPATIBILITY_MOD,
        NormalizeVsFilterCompatibilityMode(VSFILTER_COMPATIBILITY_MOD));
    EXPECT_EQ(VSFILTER_COMPATIBILITY_XY, NormalizeVsFilterCompatibilityMode(-1));
    EXPECT_EQ(VSFILTER_COMPATIBILITY_XY,
        NormalizeVsFilterCompatibilityMode(VSFILTER_COMPATIBILITY_COUNT));
}

TEST(VsFilterModTest, DecodesEmbeddedPngOnceAndReusesImmutablePixels)
{
    ModImageCache cache;
    cache.RegisterEmbedded(L"Image.PNG", kModTestPng, sizeof(kModTestPng));

    const SharedPtrConstModImageResource first =
        cache.Resolve(L"image.png", CStringW(), CStringW());
    const SharedPtrConstModImageResource second =
        cache.Resolve(L"image.png", CStringW(), CStringW());

    ASSERT_NE(nullptr, first.get());
    ASSERT_NE(nullptr, second.get());
    EXPECT_EQ(first.get(), second.get());
    EXPECT_EQ(1, first->GetWidth());
    EXPECT_EQ(1, first->GetHeight());
    ASSERT_EQ(4u, first->GetByteCount());
    EXPECT_EQ(17, first->GetPixels()[0]);
    EXPECT_EQ(34, first->GetPixels()[1]);
    EXPECT_EQ(51, first->GetPixels()[2]);
    EXPECT_EQ(128, first->GetPixels()[3]);
}

TEST(VsFilterModTest, NegativeImageResultPersistsUntilResourceInvalidation)
{
    ScopedTempPng file;
    ASSERT_TRUE(file.IsValid());

    ModImageCache cache;
    EXPECT_EQ(nullptr, cache.Resolve(file.GetPath(), CStringW(), CStringW()).get());
    ASSERT_TRUE(file.Write());
    EXPECT_EQ(nullptr, cache.Resolve(file.GetPath(), CStringW(), CStringW()).get());

    cache.ResetDecoded();
    EXPECT_NE(nullptr, cache.Resolve(file.GetPath(), CStringW(), CStringW()).get());
}

TEST(VsFilterModTest, CreatesSeparateGradientAndImagePaintSources)
{

    ModStyleState gradient_state;
    gradient_state.paint[0].mode = MOD_PAINT_GRADIENT;
    gradient_state.paint[0].colors[0] = 0x000000ff;
    gradient_state.paint[0].colors[1] = 0x0000ff00;
    gradient_state.paint[0].colors[2] = 0x00ff0000;
    gradient_state.paint[0].colors[3] = 0x00ffffff;
    const DWORD solid_colors[2] = {0xffffffff, 0};
    const SharedPtrConstModPaintSource gradient =
        CreateModPaintSource(gradient_state, 0, -1, solid_colors, 0, {});

    ASSERT_NE(nullptr, gradient.get());
    EXPECT_EQ(0xff7f7f7f, gradient->GetColor(0, 1, 1, 2, 2, 0, 0, 0));
    EXPECT_EQ(0xffff0000, gradient->GetColor(0, 0, 2, 2, 2, 0, 0, 0));
    EXPECT_EQ(0xff00ff00, gradient->GetColor(0, 2, 2, 2, 2, 0, 0, 0));
    EXPECT_EQ(0xff0000ff, gradient->GetColor(0, 0, 0, 2, 2, 0, 0, 0));
    EXPECT_EQ(0xffffffff, gradient->GetColor(0, 2, 0, 2, 2, 0, 0, 0));

    const BYTE rgba[] = {17, 34, 51, 128};
    ModStyleState image_state;
    image_state.paint[0].mode = MOD_PAINT_IMAGE;
    image_state.paint[0].image.reset(
        new ModImageResource(1, 1, rgba, sizeof(rgba), L"memory.png"));
    const DWORD image_solid_colors[2] = {0x80112233, 0};
    const SharedPtrConstModPaintSource image =
        CreateModPaintSource(image_state, 0, -1, image_solid_colors, 0, {});

    ASSERT_NE(nullptr, image.get());
    EXPECT_NE(gradient->GetHash(), image->GetHash());
    EXPECT_EQ(0x40112233, image->GetColor(0, 0, 0, 1, 1, 0, 0, 0));
    const DWORD slightlyFainter[2] = {0x7f112233, 0};
    const auto rounded = CreateModPaintSource(image_state, 0, -1, slightlyFainter, 0, {});
    ASSERT_TRUE(rounded);
    // 128 * 127 / 255 rounds to 64, just like the equivalent gradient.
    EXPECT_EQ(0x40112233, rounded->GetColor(0, 0, 0, 1, 1, 0, 0, 0));

    ModStyleState changed_gradient_state(gradient_state);
    changed_gradient_state.paint[0].colors[3] ^= 0x00010101;
    const SharedPtrConstModPaintSource changed_gradient =
        CreateModPaintSource(changed_gradient_state, 0, -1, solid_colors, 0, {});
    ASSERT_NE(nullptr, changed_gradient.get());
    EXPECT_NE(gradient->GetHash(), changed_gradient->GetHash());
}

TEST(VsFilterModTest, ImageRowsStayAlignedAtTheFirstColumn)
{
    const BYTE rows[] = {
        240, 0, 0, 64, 240, 0, 0, 64,
        0, 0, 240, 192, 0, 0, 240, 192,
    };
    ModStyleState state;
    state.paint[0].mode = MOD_PAINT_IMAGE;
    state.paint[0].image.reset(new ModImageResource(2, 2, rows, sizeof(rows), L"rows.png"));
    const DWORD solid[2] = {0xffffffff, 0};
    const auto image = CreateModPaintSource(state, 0, -1, solid, 0, {});
    ASSERT_TRUE(image);
    for (int y = 0; y < 8; ++y) {
        EXPECT_EQ(image->GetColor(0, 1, 0, 2, 2, 0, y, 0),
                  image->GetColor(0, 0, 0, 2, 2, 0, y, 0));
    }
}

TEST(VsFilterModTest, PaintOnlyStateDoesNotFragmentPathCache)
{
    ModStyleState plain_state;
    plain_state.RecomputePathHash();

    ModStyleState gradient_state;
    gradient_state.paint[0].mode = MOD_PAINT_GRADIENT;
    gradient_state.paint[0].colors[3] = 0x00112233;
    gradient_state.RecomputePathHash();

    EXPECT_TRUE(plain_state.SamePath(gradient_state));
    EXPECT_EQ(plain_state.path_hash, gradient_state.path_hash);

    gradient_state.feature_mask |= MOD_FEATURE_DISTORT;
    gradient_state.distort_x[1] = 1.25;
    gradient_state.RecomputePathHash();
    EXPECT_NE(plain_state.path_hash, gradient_state.path_hash);
}

TEST(VsFilterModTest, PathEqualityAndHashIgnoreSignedZero)
{
    ModStyleState original;
    original.feature_mask = MOD_FEATURE_DISTORT;
    original.distort_x[0] = 1.05;
    original.RecomputePathHash();

    ModStyleState equivalent = original;
    equivalent.z = -0.0;
    equivalent.RecomputePathHash();
    EXPECT_TRUE(original.SamePath(equivalent));
    EXPECT_EQ(original.path_hash, equivalent.path_hash);

    equivalent.distort_y[0] = -0.0;
    equivalent.distort_x[2] = -0.0;
    equivalent.RecomputePathHash();
    EXPECT_TRUE(original.SamePath(equivalent));
    EXPECT_EQ(original.path_hash, equivalent.path_hash);
}

TEST(VsFilterModTest, PathCacheKeysLayerGdiAndScanlineInputs)
{
    STSStyle style;
    FwSTSStyle flyweight_style(style);

    auto first = std::make_shared<ModStyleState>();
    first->feature_mask = MOD_FEATURE_Z | MOD_FEATURE_RANDOM | MOD_FEATURE_DISTORT;
    first->z = 10;
    first->random_x = 3;
    first->distort_x[1] = 1.25;
    first->paint[0].mode = MOD_PAINT_GRADIENT;
    first->paint[0].colors[0] = 0x00112233;
    first->RecomputePathHash();

    auto second = std::make_shared<ModStyleState>(*first);
    second->z = 25;
    second->distort_y[1] = 0.75;
    second->paint[0].colors[0] = 0x00445566;
    second->RecomputePathHash();

    CPolygon first_word(flyweight_style, L"m 0 0 l 8 0 8 8",
        0, 0, 0, 1, 1, 0, 1, 1, false, first);
    CPolygon second_word(flyweight_style, L"m 0 0 l 8 0 8 8",
        0, 0, 0, 1, 1, 0, 1, 1, false, second);
    PathDataCacheKey first_path(first_word), second_path(second_word);
    first_path.UpdateHashValue();
    second_path.UpdateHashValue();
    EXPECT_TRUE(first_path == second_path);
    EXPECT_EQ(first_path.GetHashValue(), second_path.GetHashValue());

    ScanLineData2CacheKey first_scan(first_word, CPoint(7, 9));
    ScanLineData2CacheKey second_scan(second_word, CPoint(7, 9));
    first_scan.UpdateHashValue();
    second_scan.UpdateHashValue();
    EXPECT_FALSE(first_scan == second_scan);
    EXPECT_NE(first_scan.GetHashValue(), second_scan.GetHashValue());

    second->z = 10;
    second->distort_y[1] = 1;
    second->RecomputePathHash();
    CPolygon restored_word(flyweight_style, L"m 0 0 l 8 0 8 8",
        0, 0, 0, 1, 1, 0, 1, 1, false, second);
    ScanLineData2CacheKey restored_scan(restored_word, CPoint(7, 9));
    restored_scan.UpdateHashValue();
    EXPECT_TRUE(first_scan == restored_scan);
    EXPECT_EQ(first_scan.GetHashValue(), restored_scan.GetHashValue());

    // Mutating the source state must not change an already constructed key.
    second->z = 25;
    second->RecomputePathHash();
    CPolygon moved_word(flyweight_style, L"m 0 0 l 8 0 8 8",
        0, 0, 0, 1, 1, 0, 1, 1, false, second);
    PathDataCacheKey moved_path(moved_word);
    moved_path.UpdateHashValue();
    EXPECT_TRUE(first_path == moved_path);
    EXPECT_EQ(first_path.GetHashValue(), moved_path.GetHashValue());
    ScanLineData2CacheKey changed_scan(moved_word, CPoint(7, 9));
    changed_scan.UpdateHashValue();
    EXPECT_FALSE(first_scan == changed_scan);
}

TEST(VsFilterModTest, GeometryCacheKeysDoNotRetainPaintResources)
{
    STSStyle style;
    FwSTSStyle flyweight_style(style);
    auto state = std::make_shared<ModStyleState>();
    state->feature_mask = MOD_FEATURE_Z;
    state->z = 12;
    state->paint[0].mode = MOD_PAINT_IMAGE;
    const BYTE rgba[] = {17, 34, 51, 255};
    state->paint[0].image = std::make_shared<ModImageResource>(
        1, 1, rgba, sizeof(rgba), L"memory.png");
    state->RecomputePathHash();
    std::weak_ptr<const ModImageResource> image = state->paint[0].image;

    std::unique_ptr<PathDataCacheKey> path_key;
    std::unique_ptr<ScanLineData2CacheKey> scan_key;
    std::unique_ptr<OverlayNoBlurKey> overlay_no_blur_key;
    std::unique_ptr<OverlayKey> overlay_key;
    {
        CPolygon word(flyweight_style, L"m 0 0 l 4 0 4 4",
            0, 0, 0, 1, 1, 0, 1, 1, false, state);
        path_key.reset(new PathDataCacheKey(word));
        scan_key.reset(new ScanLineData2CacheKey(word, CPoint(0, 0)));
        overlay_no_blur_key.reset(new OverlayNoBlurKey(word, CPoint(1, 2), CPoint(0, 0)));
        overlay_key.reset(new OverlayKey(word, CPoint(1, 2), CPoint(0, 0)));
        path_key->UpdateHashValue();
        scan_key->UpdateHashValue();
        overlay_no_blur_key->UpdateHashValue();
        overlay_key->UpdateHashValue();
        EXPECT_FALSE(image.expired());
    }
    state.reset();
    EXPECT_TRUE(image.expired());
}

TEST(VsFilterModTest, DerivedGeometryKeysTreatSignedZeroAsEqual)
{
    STSStyle style;
    FwSTSStyle flyweight_style(style);
    auto original = std::make_shared<ModStyleState>();
    original->feature_mask = MOD_FEATURE_Z | MOD_FEATURE_DISTORT;
    original->distort_x[0] = 1.05;
    original->RecomputePathHash();
    auto equivalent = std::make_shared<ModStyleState>(*original);
    equivalent->z = -0.0;
    equivalent->distort_x[2] = -0.0;
    equivalent->distort_y[0] = -0.0;
    equivalent->RecomputePathHash();

    CPolygon first_word(flyweight_style, L"m 0 0 l 4 0 4 4",
        0, 0, 0, 1, 1, 0, 0.0, 0.0, false, original);
    CPolygon second_word(flyweight_style, L"m 0 0 l 4 0 4 4",
        0, 0, 0, 1, 1, 0, -0.0, -0.0, false, equivalent);

    PathDataCacheKey path_first(first_word), path_second(second_word);
    path_first.UpdateHashValue();
    path_second.UpdateHashValue();
    EXPECT_TRUE(path_first == path_second);
    EXPECT_EQ(path_first.GetHashValue(), path_second.GetHashValue());

    ScanLineData2CacheKey scan_first(first_word, CPoint(0, 0));
    ScanLineData2CacheKey scan_second(second_word, CPoint(0, 0));
    scan_first.UpdateHashValue();
    scan_second.UpdateHashValue();
    EXPECT_TRUE(scan_first == scan_second);
    EXPECT_EQ(scan_first.GetHashValue(), scan_second.GetHashValue());

    OverlayNoBlurKey blur_first(first_word, CPoint(1, 2), CPoint(0, 0));
    OverlayNoBlurKey blur_second(second_word, CPoint(1, 2), CPoint(0, 0));
    blur_first.UpdateHashValue();
    blur_second.UpdateHashValue();
    EXPECT_TRUE(blur_first == blur_second);
    EXPECT_EQ(blur_first.GetHashValue(), blur_second.GetHashValue());

    OverlayKey full_first(first_word, CPoint(1, 2), CPoint(0, 0));
    OverlayKey full_second(second_word, CPoint(1, 2), CPoint(0, 0));
    full_first.UpdateHashValue();
    full_second.UpdateHashValue();
    EXPECT_TRUE(full_first == full_second);
    EXPECT_EQ(full_first.GetHashValue(), full_second.GetHashValue());
}

TEST(VsFilterModTest, PaintSourceHashComparesActualColorTransform)
{
    const BYTE rgba[] = {17, 34, 51, 128};
    ModStyleState image_state;
    image_state.paint[0].mode = MOD_PAINT_IMAGE;
    image_state.paint[0].image = std::make_shared<ModImageResource>(
        1, 1, rgba, sizeof(rgba), L"memory.png");
    const DWORD solid_colors[2] = {0xff112233, 0};
    const CRect rect(0, 0, 16, 16);
    const CRect other_clip(2, 3, 10, 12);

    XyRenderSettings base_settings;
    XySubRenderFrameConfig base_config(XY_CS_ARGB, rect, rect, base_settings);
    XyRenderSettings geometry_settings;
    geometry_settings.subpixel.SetSubpixelLevel(SubpixelPositionControler::FOUR_X_FOUR);
    XySubRenderFrameConfig geometry_config(XY_CS_ARGB, CRect(4, 4, 20, 20),
        other_clip, geometry_settings);
    const auto base = CreateModPaintSource(image_state, 0, -1, solid_colors, 0, base_config);
    const auto geometry = CreateModPaintSource(image_state, 0, -1, solid_colors, 0, geometry_config);
    ASSERT_TRUE(base && geometry);
    EXPECT_TRUE(*base == *geometry);
    EXPECT_EQ(base->GetHash(), geometry->GetHash());
    EXPECT_EQ(0x80112233, base->GetColor(0, 0, 0, 1, 1, 0, 0, 0));

    XyRenderSettings tv_settings;
    tv_settings.tv_level = true;
    XySubRenderFrameConfig tv_config(XY_CS_ARGB, rect, rect, tv_settings);
    const auto tv = CreateModPaintSource(image_state, 0, -1, solid_colors, 0, tv_config);
    ASSERT_TRUE(tv);
    EXPECT_FALSE(*base == *tv);
    EXPECT_NE(base->GetHash(), tv->GetHash());
    EXPECT_EQ(ColorConvTable::RGB_PC_TO_TV(0x80112233),
        tv->GetColor(0, 0, 0, 1, 1, 0, 0, 0));

    XyRenderSettings compact_pc_settings;
    compact_pc_settings.compact_correction = true;
    XyRenderSettings compact_tv_settings;
    compact_tv_settings.compact_correction = true;
    compact_tv_settings.tv_level = true;
    XySubRenderFrameConfig compact_pc_config(XY_CS_ARGB, rect, rect, compact_pc_settings);
    XySubRenderFrameConfig compact_tv_config(XY_CS_ARGB, rect, rect, compact_tv_settings);
    const auto compact_pc = CreateModPaintSource(
        image_state, 0, -1, solid_colors, 0, compact_pc_config);
    const auto compact_tv = CreateModPaintSource(
        image_state, 0, -1, solid_colors, 0, compact_tv_config);
    ASSERT_TRUE(compact_pc && compact_tv);
    EXPECT_FALSE(*base == *compact_pc);
    EXPECT_NE(base->GetHash(), compact_pc->GetHash());
    EXPECT_FALSE(*compact_pc == *compact_tv);
    EXPECT_NE(compact_pc->GetHash(), compact_tv->GetHash());

    XyRenderSettings yuv_settings;
    XyRenderSettings bt709_settings;
    bt709_settings.matrix = ColorConvTable::BT709;
    XyRenderSettings pc_range_settings;
    pc_range_settings.range = ColorConvTable::RANGE_PC;
    XySubRenderFrameConfig yuv_config(XY_CS_AYUV, rect, rect, yuv_settings);
    XySubRenderFrameConfig bt709_config(XY_CS_AYUV, rect, rect, bt709_settings);
    XySubRenderFrameConfig pc_range_config(XY_CS_AYUV, rect, rect, pc_range_settings);
    const auto yuv = CreateModPaintSource(image_state, 0, -1, solid_colors, 0, yuv_config);
    const auto bt709 = CreateModPaintSource(image_state, 0, -1, solid_colors, 0, bt709_config);
    const auto pc_range = CreateModPaintSource(image_state, 0, -1, solid_colors, 0, pc_range_config);
    ASSERT_TRUE(yuv && bt709 && pc_range);
    EXPECT_FALSE(*yuv == *bt709);
    EXPECT_NE(yuv->GetHash(), bt709->GetHash());
    EXPECT_FALSE(*yuv == *pc_range);
    EXPECT_NE(yuv->GetHash(), pc_range->GetHash());
    EXPECT_EQ(yuv_config.TransColor(0x80112233),
        yuv->GetColor(0, 0, 0, 1, 1, 0, 0, 0));
    EXPECT_NE(yuv->GetColor(0, 0, 0, 1, 1, 0, 0, 0),
        bt709->GetColor(0, 0, 0, 1, 1, 0, 0, 0));

    // Flags and equivalent spaces that do not change TransColor compare equal.
    XyRenderSettings ignored_flags;
    ignored_flags.compact_correction = true;
    ignored_flags.tv_level = true;
    XySubRenderFrameConfig yuv_flags_config(XY_CS_AYUV, rect, rect, ignored_flags);
    XySubRenderFrameConfig planar_config(XY_CS_AYUV_PLANAR, rect, rect, yuv_settings);
    XySubRenderFrameConfig argb_f_config(XY_CS_ARGB_F, rect, rect, base_settings);
    XyRenderSettings none_settings;
    none_settings.matrix = ColorConvTable::NONE;
    none_settings.range = ColorConvTable::RANGE_NONE;
    XySubRenderFrameConfig yuv_none_config(XY_CS_AYUV, rect, rect, none_settings);
    const auto yuv_flags = CreateModPaintSource(
        image_state, 0, -1, solid_colors, 0, yuv_flags_config);
    const auto planar = CreateModPaintSource(
        image_state, 0, -1, solid_colors, 0, planar_config);
    const auto argb_f = CreateModPaintSource(
        image_state, 0, -1, solid_colors, 0, argb_f_config);
    const auto yuv_none = CreateModPaintSource(
        image_state, 0, -1, solid_colors, 0, yuv_none_config);
    ASSERT_TRUE(yuv_flags && planar && argb_f && yuv_none);
    EXPECT_TRUE(*yuv == *yuv_flags);
    EXPECT_EQ(yuv->GetHash(), yuv_flags->GetHash());
    EXPECT_TRUE(*yuv == *planar);
    EXPECT_EQ(yuv->GetHash(), planar->GetHash());
    EXPECT_TRUE(*base == *argb_f);
    EXPECT_EQ(base->GetHash(), argb_f->GetHash());
    EXPECT_TRUE(*yuv == *yuv_none);
    EXPECT_EQ(yuv->GetHash(), yuv_none->GetHash());
}

TEST(VsFilterModTest, DefaultFrameConfigInitializesGeometryAndMatrix)
{
    XySubRenderFrameConfig first, second;
    EXPECT_EQ(0, first.output_rect.left);
    EXPECT_EQ(0, first.output_rect.top);
    EXPECT_EQ(0, first.output_rect.right);
    EXPECT_EQ(0, first.output_rect.bottom);
    EXPECT_EQ(0, first.clip_rect.left);
    EXPECT_EQ(0, first.clip_rect.top);
    EXPECT_EQ(0, first.clip_rect.right);
    EXPECT_EQ(0, first.clip_rect.bottom);
    EXPECT_EQ(XY_CS_ARGB, first.xy_color_space);
    EXPECT_TRUE(first == second);
    EXPECT_EQ(0x80112233, first.TransColor(0x80112233));

    const CRect rect(0, 0, 4, 4);
    XyRenderSettings bt601_settings;
    XyRenderSettings bt709_settings;
    bt709_settings.matrix = ColorConvTable::BT709;
    XySubRenderFrameConfig rgb601(XY_CS_ARGB, rect, rect, bt601_settings);
    XySubRenderFrameConfig rgb709(XY_CS_ARGB, rect, rect, bt709_settings);
    EXPECT_TRUE(rgb601 == rgb709);
    XySubRenderFrameConfig yuv601(XY_CS_AYUV, rect, rect, bt601_settings);
    XySubRenderFrameConfig yuv709(XY_CS_AYUV, rect, rect, bt709_settings);
    EXPECT_FALSE(yuv601 == yuv709);
    EXPECT_NE(yuv601.TransColor(0xffcc3300), yuv709.TransColor(0xffcc3300));
}

TEST(VsFilterModTest, SwitchesSemanticsWithoutDiscardingLexicalTagCache)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.m_vsfilter_compatibility_mode = VSFILTER_COMPATIBILITY_XY;
    renderer.m_dstScreenSize = CSize(640, 360);
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(
        L"{\\1vc(&H0000ff&,&H00ff00&,&Hff0000&,&Hffffff&)}A{\\r}B",
        true, 0, 1000);
    renderer.Sort();
    ASSERT_TRUE(renderer.Init(CRect(0, 0, 640, 360), CRect(0, 0, 640, 360),
        CSize(640, 360)));

    CSubtitle2List xy_subtitles;
    ASSERT_EQ(S_OK, renderer.ParseScript(500 * 10000i64, 25.0, &xy_subtitles));
    ASSERT_FALSE(xy_subtitles.IsEmpty());
    const SharedPtrCWord xy_first = FindTextWord(xy_subtitles.GetHead().s, 0);
    ASSERT_NE(nullptr, xy_first.get());
    EXPECT_EQ(nullptr, xy_first->m_mod_style.get());

    AssTagListMruCache* tag_cache = CacheManager::GetAssTagListMruCache();
    const size_t cached_tag_count = tag_cache->GetCurItemNum();
    ASSERT_GT(cached_tag_count, static_cast<size_t>(0));

    renderer.SetVsFilterCompatibilityMode(VSFILTER_COMPATIBILITY_MOD);
    EXPECT_EQ(SUBTITLE_RENDER_BACKEND_VSFILTER, renderer.m_render_backend);
    EXPECT_EQ(VSFILTER_COMPATIBILITY_MOD, renderer.m_vsfilter_compatibility_mode);
    EXPECT_EQ(cached_tag_count, tag_cache->GetCurItemNum());

    CSubtitle2List mod_subtitles;
    ASSERT_EQ(S_OK, renderer.ParseScript(500 * 10000i64, 25.0, &mod_subtitles));
    ASSERT_FALSE(mod_subtitles.IsEmpty());
    const SharedPtrCWord mod_first = FindTextWord(mod_subtitles.GetHead().s, 0);
    const SharedPtrCWord mod_second = FindTextWord(mod_subtitles.GetHead().s, 1);
    ASSERT_NE(nullptr, mod_first.get());
    ASSERT_NE(nullptr, mod_second.get());
    ASSERT_NE(nullptr, mod_first->m_mod_style.get());
    EXPECT_EQ(MOD_PAINT_GRADIENT, mod_first->m_mod_style->paint[0].mode);
    EXPECT_EQ(nullptr, mod_second->m_mod_style.get());
    EXPECT_GT(tag_cache->GetCurItemNum(), cached_tag_count);

    renderer.SetVsFilterCompatibilityMode(VSFILTER_COMPATIBILITY_XY);
    CSubtitle2List again;
    ASSERT_EQ(S_OK, renderer.ParseScript(500 * 10000i64, 25.0, &again));
    ASSERT_FALSE(again.IsEmpty());
    const auto word = FindTextWord(again.GetHead().s, 0);
    ASSERT_NE(nullptr, word.get());
    EXPECT_EQ(nullptr, word->m_mod_style.get());
}

TEST(VsFilterModTest, PendingPaintTransformPreservesTextureAndJitterSeed)
{
    ScopedTempPng texture;
    ASSERT_TRUE(texture.IsValid());
    ASSERT_TRUE(texture.Write());
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.SetRenderBackend(SUBTITLE_RENDER_BACKEND_VSFILTER);
    renderer.SetVsFilterCompatibilityMode(VSFILTER_COMPATIBILITY_MOD);
    const CSize size(640, 360);
    const CRect rect(CPoint(0, 0), size);
    renderer.m_dstScreenSize = size;
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    CStringW script;
    script.Format(L"{\\1img(%s)\\jitter(5,5,5,5,25,11)\\t(1000,2000,\\1vc(FF,FF,FF,FF)\\jitter(5,5,5,5,25,19))}Test",
        texture.GetPath().GetString());
    renderer.Add(script, true, 0, 3000);
    ASSERT_TRUE(renderer.Init(rect, rect, size));
    for (int ms : {200, 1200}) {
        CSubtitle2List subtitles;
        ASSERT_EQ(S_OK, renderer.ParseScript(ms * 10000LL, 25, &subtitles));
        ASSERT_FALSE(subtitles.IsEmpty());
        const auto word = FindTextWord(subtitles.GetHead().s, 0);
        ASSERT_TRUE(word && word->m_mod_style);
        const auto& style = *word->m_mod_style;
        if (ms < 1000) {
            EXPECT_NE(nullptr, style.paint[0].image.get());
            EXPECT_EQ(11, style.jitter.seed);
        } else {
            EXPECT_EQ(MOD_PAINT_GRADIENT, style.paint[0].mode);
            EXPECT_EQ(19, style.jitter.seed);
        }
    }
}

TEST(VsFilterModTest, ModModeWithoutModTagsKeepsSidecarsEmpty)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.m_vsfilter_compatibility_mode = VSFILTER_COMPATIBILITY_MOD;
    renderer.m_dstScreenSize = CSize(640, 360);
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(L"{\\t(0,1000,\\fscx120)\\clip(0,0,640,360)}Plain text",
        true, 0, 1000);
    renderer.Sort();
    ASSERT_TRUE(renderer.Init(CRect(0, 0, 640, 360), CRect(0, 0, 640, 360),
        CSize(640, 360)));

    CSubtitle2List subtitles;
    ASSERT_EQ(S_OK, renderer.ParseScript(500 * 10000i64, 25.0, &subtitles));
    ASSERT_FALSE(subtitles.IsEmpty());

    POSITION position = subtitles.GetHead().s->m_words.GetHeadPosition();
    while (position) {
        const SharedPtrCWord word = subtitles.GetHead().s->m_words.GetNext(position);
        EXPECT_EQ(nullptr, word->m_mod_style.get());
    }
}

TEST(VsFilterModTest, ClipPreservesExactEdgesAtOutputSize)
{
    for (auto mode : {VSFILTER_COMPATIBILITY_XY, VSFILTER_COMPATIBILITY_MOD}) {
        SCOPED_TRACE(mode);
        CCritSec lock;
        CRenderedTextSubtitle renderer(&lock);
        renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
        renderer.SetVsFilterCompatibilityMode(mode);
        renderer.m_dstScreenSize = CSize(854, 480);
        renderer.CreateDefaultStyle(DEFAULT_CHARSET);
        renderer.Add(L"Unclipped", true, 0, 1000);
        renderer.Add(L"{\\clip(427,0,854,480)\\t(0,1000,\\clip(426.5,0,854,480))}Right half",
                     true, 1000, 2000);
        renderer.Sort();
        const CRect output(0, 0, 1920, 1080);
        ASSERT_TRUE(renderer.Init(output, output, CSize(854, 480)));
        CSubtitle2List subtitles;
        ASSERT_EQ(S_OK, renderer.ParseScript(0, 25.0, &subtitles));
        ASSERT_FALSE(subtitles.IsEmpty());
        EXPECT_EQ(1920, subtitles.GetHead().clipRect.right);
        EXPECT_EQ(1080, subtitles.GetHead().clipRect.bottom);

        CSubtitle2List clipped;
        ASSERT_EQ(S_OK, renderer.ParseScript(1000 * 10000i64, 25.0, &clipped));
        ASSERT_FALSE(clipped.IsEmpty());
        EXPECT_EQ(960, clipped.GetHead().clipRect.left);
        EXPECT_EQ(1920, clipped.GetHead().clipRect.right);

        CSubtitle2List animated;
        ASSERT_EQ(S_OK, renderer.ParseScript(1500 * 10000LL, 25, &animated));
        ASSERT_FALSE(animated.IsEmpty());
        EXPECT_EQ(959, animated.GetHead().clipRect.left);
        EXPECT_EQ(1920, animated.GetHead().clipRect.right);
    }
}

TEST(VsFilterModTest, VectorClipCacheTracksLayoutToOutputScale)
{
    auto mask = [](double x, double y) {
        auto clip = std::make_shared<CClipper>(L"m 0 0 l 80 0 80 80 0 80",
            CSize(640, 480), 1.0, 1.0, false, x, y);
        return CClipper::GetAlphaMask(clip);
    };
    const auto original = mask(1, 1);
    const auto wide = mask(2, 1);
    const auto tall = mask(1, 2);
    ASSERT_TRUE(original && wide && tall);
    EXPECT_GT(wide->size.cx, original->size.cx);
    EXPECT_EQ(wide->size.cy, original->size.cy);
    EXPECT_EQ(tall->size.cx, original->size.cx);
    EXPECT_GT(tall->size.cy, original->size.cy);
}

TEST(VsFilterModTest, BannerFadeReachesBothEdgesOfTheOutput)
{
    for (const auto layout : {CSize(0, 0), CSize(640, 360)}) {
        CCritSec lock;
        CRenderedTextSubtitle renderer(&lock);
        renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
        renderer.m_dstScreenSize = CSize(320, 180);
        renderer.m_layoutRes = layout;
        renderer.CreateDefaultStyle(DEFAULT_CHARSET);
        renderer.Add(L"Banner", true, 0, 2000, L"Default", L"", L"Banner;10;0;32");
        renderer.Sort();

        const CRect output(0, 0, 320, 180);
        ASSERT_TRUE(renderer.Init(output, output, output.Size()));
        CSubtitle2List subtitles;
        ASSERT_EQ(S_OK, renderer.ParseScript(500 * 10000LL, 25, &subtitles));
        ASSERT_FALSE(subtitles.IsEmpty());
        const auto mask = CClipper::GetAlphaMask(subtitles.GetHead().s->m_pClipper);
        ASSERT_TRUE(mask && mask->data);
        ASSERT_EQ(output.Size(), mask->size);
        const BYTE* row = mask->data.get() + 90 * mask->pitch;
        EXPECT_EQ(0, row[0]);
        EXPECT_EQ(64, row[160]);
        EXPECT_LT(row[319], 4);
    }
}

TEST(VsFilterModTest, DownscaledFadeShorterThanOnePixelKeepsTheBaseMask)
{
    for (auto type : {EF_BANNER, EF_SCROLL}) {
        auto clip = std::make_shared<CClipper>(L"m 0 0 l 64 0 64 64 0 64",
            CSize(32, 32), 1.0, 1.0, false, 0.5, 0.5);
        Effect effect;
        effect.type = type;
        effect.param[type == EF_BANNER ? 2 : 4] = 1;
        clip->SetEffect(effect);
        const auto mask = CClipper::GetAlphaMask(clip);
        ASSERT_TRUE(mask && mask->data);
        EXPECT_EQ(64, mask->data.get()[16 * mask->pitch + 16]);
    }
}

TEST(VsFilterModTest, CopyAndEmptyPreserveLayoutHeaderSemantics)
{
    CSimpleTextSubtitle source, copy;
    source.m_dstScreenSize = CSize(320, 240);
    source.m_layoutRes = CSize(1280, 720);
    copy.Copy(source);
    EXPECT_EQ(source.m_dstScreenSize, copy.m_dstScreenSize);
    EXPECT_EQ(source.m_layoutRes, copy.m_layoutRes);
    copy.Empty();
    EXPECT_FALSE(copy.HasLayoutRes());
    EXPECT_EQ(CSize(0, 0), copy.m_layoutRes);
}

TEST(VsFilterModTest, SeparatesRasterCachesByModGeometryState)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.m_vsfilter_compatibility_mode = VSFILTER_COMPATIBILITY_MOD;
    renderer.m_dstScreenSize = CSize(640, 360);
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(L"A", true, 0, 1000);
    renderer.Sort();
    ASSERT_TRUE(renderer.Init(CRect(0, 0, 640, 360), CRect(0, 0, 640, 360),
        CSize(640, 360)));

    CSubtitle2List subtitles;
    ASSERT_EQ(S_OK, renderer.ParseScript(500 * 10000i64, 25.0, &subtitles));
    ASSERT_FALSE(subtitles.IsEmpty());
    const SharedPtrCWord word = FindTextWord(subtitles.GetHead().s, 0);
    ASSERT_NE(nullptr, word.get());

    ScanLineData2CacheKey base_key(*word, CPoint(0, 0));
    base_key.UpdateHashValue();

    word->m_target_scale_x *= 2;
    ScanLineData2CacheKey scale_x_key(*word, CPoint(0, 0));
    scale_x_key.UpdateHashValue();
    EXPECT_FALSE(base_key == scale_x_key);
    EXPECT_NE(base_key.GetHashValue(), scale_x_key.GetHashValue());

    word->m_round_to_whole_pixel_after_scale_to_target = true;
    ScanLineData2CacheKey snapped(*word, CPoint(0, 0));
    snapped.UpdateHashValue();
    EXPECT_FALSE(snapped == scale_x_key);
    word->m_round_to_whole_pixel_after_scale_to_target = false;

    word->m_target_scale_x /= 2;
    word->m_target_scale_y *= 2;
    ScanLineData2CacheKey scale_y_key(*word, CPoint(0, 0));
    scale_y_key.UpdateHashValue();
    EXPECT_FALSE(base_key == scale_y_key);
    EXPECT_NE(base_key.GetHashValue(), scale_y_key.GetHashValue());

    word->m_target_scale_y /= 2;

    // Force a collision on both architectures, including the Win32 case.
    auto first = std::make_shared<ModStyleState>();
    first->feature_mask = MOD_FEATURE_Z;
    first->z = 15.48483 * 80;
    first->RecomputePathHash();
    word->m_mod_style = first;
    ScanLineData2CacheKey near_key(*word, CPoint(0, 0));
    auto second = std::make_shared<ModStyleState>(*first);
    second->z = 30.87822 * 80;
    second->path_hash = first->path_hash;
    word->m_mod_style = second;
    ScanLineData2CacheKey far_key(*word, CPoint(0, 0));
    EXPECT_EQ(near_key.UpdateHashValue(), far_key.UpdateHashValue());
    EXPECT_FALSE(near_key == far_key);
}

TEST(VsFilterModTest, AnimatedOverridesSurviveTagEvictionAndFollowEdits)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.m_dstScreenSize = CSize(640, 360);
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(L"{\\fscx100\\t(0,1000,\\fscx150.5)}A{\\t(0,1000,\\fscx200)}B", true, 0, 1000);
    renderer.Sort();
    ASSERT_TRUE(renderer.Init(CRect(0, 0, 640, 360), CRect(0, 0, 640, 360), CSize(640, 360)));
    auto check = [&](int ms, double first, double second) {
        std::weak_ptr<CWord> word;
        {
            CSubtitle2List lines;
            ASSERT_EQ(S_OK, renderer.ParseScript(ms * 10000LL, 25.0, &lines));
            ASSERT_FALSE(lines.IsEmpty());
            const auto a = FindTextWord(lines.GetHead().s, 0);
            const auto b = FindTextWord(lines.GetHead().s, 1);
            ASSERT_TRUE(a && b);
            EXPECT_DOUBLE_EQ(first, a->m_style.get().fontScaleX);
            EXPECT_DOUBLE_EQ(second, b->m_style.get().fontScaleX);
            word = a;
        }
        EXPECT_TRUE(word.expired());
    };
    check(500, 125.25, 162.625);
    auto cache = CacheManager::GetAssTagListMruCache();
    cache->RemoveAll();
    check(250, 112.625, 134.46875);
    EXPECT_EQ(0u, cache->GetCurItemNum());
    renderer.SetStr(0, L"{\\fscx100\\t(0,1000,\\fscx200)}A{\\fscx90}B", true);
    check(500, 150, 90);
}

static void CheckReusesOnlyStableIntervalsAndInvalidatesOnEdits(VsFilterCompatibilityMode mode)
{
    SCOPED_TRACE(mode);
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.SetVsFilterCompatibilityMode(mode);
    const CSize size(640, 360);
    const CRect rect(0, 0, 640, 360);
    renderer.m_dstScreenSize = size;
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(L"{\\move(100,100,200,100,600,700)\\fad(100,100)\\t(300,500,\\fscx180)}A", true, 0, 1000);
    renderer.Sort();
    auto draw = [&](int ms, int format = MSP_RGBA) {
        CComPtr<IXySubRenderFrame> frame;
        EXPECT_EQ(S_OK, renderer.RenderEx(&frame, format, rect, rect, size, ms * 10000LL, 25));
        EXPECT_TRUE(frame != NULL);
        return frame;
    };
    auto first = draw(150);
    EXPECT_EQ(first.p, draw(299).p);
    EXPECT_NE(first.p, draw(300).p);
    EXPECT_NE(draw(350).p, draw(400).p);
    auto middle = draw(500);
    EXPECT_EQ(middle.p, draw(599).p);
    EXPECT_NE(middle.p, draw(650).p);
    auto last = draw(750);
    EXPECT_EQ(last.p, draw(899).p);
    EXPECT_NE(last.p, draw(900).p);
    auto rewind = draw(150);
    EXPECT_NE(last.p, rewind.p);
    EXPECT_NE(rewind.p, draw(160, MSP_RGBA_F).p);
    auto before = draw(170);
    renderer.SetStr(0, L"{\\pos(80,80)}Edited", true);
    auto edited = draw(180);
    EXPECT_NE(before.p, edited.p);
    renderer.Add(L"{\\pos(300,300)}Second", true, 100, 500);
    EXPECT_NE(edited.p, draw(190).p);
}

TEST(VsFilterModTest, ReusesOnlyStableIntervalsAndInvalidatesOnEdits)
{
    CheckReusesOnlyStableIntervalsAndInvalidatesOnEdits(VSFILTER_COMPATIBILITY_XY);
    CheckReusesOnlyStableIntervalsAndInvalidatesOnEdits(VSFILTER_COMPATIBILITY_MOD);
}

static void CheckTextLayoutSurvivesPaintChangesButTracksNewMetrics(VsFilterCompatibilityMode mode)
{
    SCOPED_TRACE(mode);
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.SetVsFilterCompatibilityMode(mode);
    renderer.m_dstScreenSize = CSize(640, 360);
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(L"{\\pos(100,100)\\1c&H000000&\\clip(0,0,100,120)\\t(0,500,\\1c&HFFFFFF&\\clip(0,0,200,120))"
                 L"\\t(600,900,\\fscx200)}Two words", true, 0, 1000);
    renderer.Sort();
    ASSERT_TRUE(renderer.Init(CRect(0, 0, 640, 360), CRect(0, 0, 640, 360), CSize(640, 360)));
    auto parse = [&](int ms) {
        CSubtitle2List lines;
        EXPECT_EQ(S_OK, renderer.ParseScript(ms * 10000LL, 25, &lines));
        EXPECT_FALSE(lines.GetHead().temporary);
        return lines.GetHead().s;
    };
    auto* early = parse(100);
    const auto word = FindTextWord(early, 0);
    ASSERT_NE(nullptr, word.get());
    const auto color = word->m_style.get().colors[0];
    EXPECT_EQ(120, early->m_clip.right);
    auto* later = parse(400);
    EXPECT_EQ(early, later);
    EXPECT_EQ(180, later->m_clip.right);
    EXPECT_NE(color, FindTextWord(later, 0)->m_style.get().colors[0]);
    EXPECT_EQ(later, parse(500));
    EXPECT_EQ(later, parse(599));
    EXPECT_DOUBLE_EQ(150, FindTextWord(parse(750), 0)->m_style.get().fontScaleX);
    EXPECT_DOUBLE_EQ(100, FindTextWord(parse(200), 0)->m_style.get().fontScaleX);
}

TEST(VsFilterModTest, TextLayoutSurvivesPaintChangesButTracksNewMetrics)
{
    CheckTextLayoutSurvivesPaintChangesButTracksNewMetrics(VSFILTER_COMPATIBILITY_XY);
    CheckTextLayoutSurvivesPaintChangesButTracksNewMetrics(VSFILTER_COMPATIBILITY_MOD);
}

static std::vector<BYTE> BitmapPixels(IXySubRenderFrame* frame, int index, CRect& bounds)
{
    std::vector<BYTE> data;
    POINT p;
    SIZE sz;
    LPCVOID bits;
    int pitch;
    if (FAILED(frame->GetBitmap(index, nullptr, &p, &sz, &bits, &pitch))) return data;
    bounds = CRect(p, sz);
    for (int y = 0; y < sz.cy; ++y) {
        const BYTE* row = static_cast<const BYTE*>(bits) + y * pitch;
        data.insert(data.end(), row, row + sz.cx * 4);
    }
    return data;
}

static std::vector<BYTE> SingleBitmapPixels(IXySubRenderFrame* frame)
{
    int count = 0;
    if (!frame || FAILED(frame->GetBitmapCount(&count)) || count != 1) return {};
    CRect bounds;
    return BitmapPixels(frame, 0, bounds);
}

TEST(VsFilterModTest, PendingKaraokeSyllableIgnoresItsPrimaryColor)
{
    for (auto mode : {VSFILTER_COMPATIBILITY_XY, VSFILTER_COMPATIBILITY_MOD}) {
        CCritSec lock;
        const CSize size(640, 360);
        const CRect rect(CPoint(0, 0), size);
        auto render = [&](const wchar_t* color) {
            CRenderedTextSubtitle renderer(&lock);
            renderer.SetRenderBackend(SUBTITLE_RENDER_BACKEND_VSFILTER);
            renderer.SetVsFilterCompatibilityMode(mode);
            renderer.m_dstScreenSize = size;
            renderer.CreateDefaultStyle(DEFAULT_CHARSET);
            CStringW line;
            line.Format(L"{\\an7\\pos(30,50)\\fs48\\bord0\\shad0\\k100}A   {\\k100\\1c&H%s&\\2c&Hff0000&}BBBB", color);
            renderer.Add(line, true, 0, 3000);
            std::vector<BYTE> pixels(size.cx * size.cy * 4);
            SubPicDesc dst;
            dst.type = MSP_RGB32;
            dst.w = size.cx;
            dst.h = size.cy;
            dst.vidrect = rect;
            dst.bpp = 32;
            dst.pitch = size.cx * 4;
            dst.bits = pixels.data();
            CRect bounds;
            EXPECT_EQ(S_OK, renderer.Render(dst, 500000, 25, bounds));
            EXPECT_FALSE(bounds.IsRectEmpty());
            EXPECT_TRUE(std::any_of(pixels.begin(), pixels.end(), [](BYTE value) { return value != 0; }));
            return pixels;
        };
        const auto red = render(L"0000ff");
        ASSERT_FALSE(red.empty());
        EXPECT_EQ(red, render(L"00ff00"));
    }
}

TEST(VsFilterModTest, LegacyRasterDoesNotChangeModOutput)
{
    const CSize size(640, 360);
    const CRect rect(0, 0, size.cx, size.cy);
    auto drawMod = [&](bool drawLegacyFirst) {
        CCritSec lock;
        CRenderedTextSubtitle legacy(&lock), mod(&lock);
        mod.SetVsFilterCompatibilityMode(VSFILTER_COMPATIBILITY_MOD);
        // Init clears the shared raster caches. Keep both renderers alive and
        // initialized before either draws, as in a stack of TextSub filters.
        for (auto* renderer : {&legacy, &mod}) {
            renderer->SetRenderBackend(SUBTITLE_RENDER_BACKEND_VSFILTER);
            renderer->m_dstScreenSize = size;
            renderer->CreateDefaultStyle(DEFAULT_CHARSET);
            renderer->Add(L"{\\fnArial\\fs40\\b1\\an8\\bord2\\shad0\\move(20,40,600,320,0,10000)}Moving",
                          true, 0, 10000);
            renderer->Sort();
            EXPECT_TRUE(renderer->Init(rect, rect, size));
        }
        auto draw = [&](CRenderedTextSubtitle& renderer) {
            CComPtr<IXySubRenderFrame> frame;
            EXPECT_EQ(S_OK, renderer.RenderEx(&frame, MSP_RGBA, rect, rect, size, 50000000, 10));
            return SingleBitmapPixels(frame);
        };
        if (!drawLegacyFirst) return draw(mod);
        const auto pixels = draw(legacy);
        EXPECT_EQ(pixels, draw(mod));
        return pixels;
    };
    const auto cold = drawMod(false);
    ASSERT_FALSE(cold.empty());
    EXPECT_EQ(cold, drawMod(true));
}

TEST(VsFilterModTest, BitmapCacheDistinguishesAlphaFormats)
{
    for (auto mode : {VSFILTER_COMPATIBILITY_XY, VSFILTER_COMPATIBILITY_MOD}) {
        SCOPED_TRACE(mode);
        CCritSec lock;
        CRenderedTextSubtitle renderer(&lock);
        renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
        renderer.SetVsFilterCompatibilityMode(mode);
        const CSize size(320, 180);
        const CRect rect(0, 0, size.cx, size.cy);
        renderer.m_dstScreenSize = size;
        renderer.CreateDefaultStyle(DEFAULT_CHARSET);
        renderer.Add(L"{\\an7\\pos(40,40)\\bord0\\shad0\\1a&H40&\\p1}m 0 0 l 20 0 20 20 0 20", true, 0, 1000);
        renderer.Sort();

        auto draw = [&](int format, ULONGLONG& id) {
            CComPtr<IXySubRenderFrame> frame;
            EXPECT_EQ(S_OK, renderer.RenderEx(&frame, format, rect, rect, size, 1000000, 25));
            if (frame) EXPECT_EQ(S_OK, frame->GetBitmap(0, &id, nullptr, nullptr, nullptr, nullptr));
            return frame;
        };
        ULONGLONG first_id = 0, flipped_id = 0, restored_id = 0;
        auto first = draw(MSP_RGBA, first_id);
        const auto pixels = SingleBitmapPixels(first);
        ASSERT_FALSE(pixels.empty());
        auto flipped = draw(MSP_RGBA_F, flipped_id);
        auto expected = pixels;
        for (size_t i = 3; i < expected.size(); i += 4) expected[i] ^= 0xff;
        EXPECT_NE(first_id, flipped_id);
        EXPECT_EQ(expected, SingleBitmapPixels(flipped));

        auto restored = draw(MSP_RGBA, restored_id);
        EXPECT_EQ(first_id, restored_id);
        EXPECT_EQ(pixels, SingleBitmapPixels(restored));
        EXPECT_EQ(pixels, SingleBitmapPixels(first));
        EXPECT_EQ(expected, SingleBitmapPixels(flipped));
    }
}

TEST(VsFilterModTest, ModEffectsRemainLiveAcrossStyleResetsAndRewind)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.SetVsFilterCompatibilityMode(VSFILTER_COMPATIBILITY_MOD);
    const CSize size(320, 180);
    const CRect rect(0, 0, size.cx, size.cy);
    renderer.m_dstScreenSize = size;
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(L"{\\an7\\moves3(10,40,100,80,240,40)}Moving", true, 0, 1000);
    renderer.Sort();
    auto draw = [&](int ms) {
        CComPtr<IXySubRenderFrame> frame;
        EXPECT_EQ(S_OK, renderer.RenderEx(&frame, MSP_RGBA, rect, rect, size, ms * 10000LL, 25));
        return frame;
    };
    auto first = draw(100);
    auto later = draw(800);
    ASSERT_TRUE(first && later);
    POINT a = {}, b = {};
    ASSERT_EQ(S_OK, first->GetBitmap(0, nullptr, &a, nullptr, nullptr, nullptr));
    ASSERT_EQ(S_OK, later->GetBitmap(0, nullptr, &b, nullptr, nullptr, nullptr));
    EXPECT_LT(a.x, b.x);

    renderer.SetStr(0, L"{\\an7\\moves3(10,40,100,80,240,40,200,800)}Moving", true);
    auto early = draw(10);
    EXPECT_EQ(early.p, draw(199).p);
    EXPECT_NE(early.p, draw(250).p);
    auto end = draw(800);
    EXPECT_EQ(end.p, draw(950).p);
    EXPECT_NE(end.p, draw(400).p);

    // The curve stops before the rotation origin and vector clip start moving.
    renderer.SetStr(0, L"{\\an7\\moves3(10,40,100,80,120,40,100,200)\\frz10"
                       L"\\org(120,40,120,80,300,500)\\clip(m 0 0 l 300 0 300 160 0 160)"
                       L"\\movevc(0,0,140,0,600,800)}Moving", true);
    auto gap = draw(250);
    EXPECT_EQ(gap.p, draw(299).p);
    EXPECT_NE(gap.p, draw(400).p);
    auto afterRotation = draw(500);
    EXPECT_EQ(afterRotation.p, draw(599).p);
    EXPECT_NE(afterRotation.p, draw(700).p);

    renderer.SetStr(0, L"{\\an7\\moves3(10,40,100,80,240,40,500,500)}Step", true);
    auto boundary = draw(500);
    auto next = draw(501);
    ASSERT_EQ(S_OK, boundary->GetBitmap(0, nullptr, &a, nullptr, nullptr, nullptr));
    ASSERT_EQ(S_OK, next->GetBitmap(0, nullptr, &b, nullptr, nullptr, nullptr));
    EXPECT_LT(a.x, b.x);

    renderer.SetStr(0, L"{\\pos(120,90)\\jitter(4,4,4,4,20,12)}A{\\r}B", true);
    auto jitter = draw(200);
    EXPECT_EQ(jitter.p, draw(219).p);
    EXPECT_NE(jitter.p, draw(220).p);
    EXPECT_NE(jitter.p, draw(300).p);
    EXPECT_NE(jitter.p, draw(100).p);

    // The next change can belong to either word. Jitter uses absolute time.
    renderer.SetStr(0, L"{\\pos(100,90)\\jitter(5,4,3,2,150,7)}A{\\jitter(5,4,3,2,100,3)}B", true);
    auto mixed = draw(120);
    EXPECT_EQ(mixed.p, draw(149).p);
    auto changed = draw(150);
    EXPECT_NE(mixed.p, changed.p);
    EXPECT_EQ(changed.p, draw(199).p);
    EXPECT_NE(changed.p, draw(200).p);
    EXPECT_NE(changed.p, draw(140).p);

    // Omitting the period permits different offsets within one millisecond.
    renderer.SetStr(0, L"{\\pos(120,90)\\jitter(4,4,4,4)}A", true);
    auto fine = draw(100);
    CComPtr<IXySubRenderFrame> subMs;
    ASSERT_EQ(S_OK, renderer.RenderEx(&subMs, MSP_RGBA, rect, rect, size, 100 * 10000LL + 1, 25));
    EXPECT_NE(fine.p, subMs.p);
}

TEST(VsFilterModTest, StaticModPaintReusesFramesAndAnimatedPaintTracksTime)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.SetVsFilterCompatibilityMode(VSFILTER_COMPATIBILITY_MOD);
    const CSize size(640, 360);
    const CRect rect(0, 0, 640, 360);
    renderer.m_dstScreenSize = size;
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(L"{\\pos(320,180)\\1vc(FF,FF00,FF0000,FFFFFF)\\t(300,700,\\1c&H000000&)}Two words", true, 0, 1000);
    renderer.Sort();
    auto draw = [&](int ms) {
        CComPtr<IXySubRenderFrame> frame;
        EXPECT_EQ(S_OK, renderer.RenderEx(&frame, MSP_RGBA, rect, rect, size, ms * 10000LL, 25));
        return frame;
    };
    auto first = draw(100);
    ASSERT_TRUE(first);
    EXPECT_EQ(first.p, draw(299).p);
    const auto early = SingleBitmapPixels(draw(350));
    const auto late = SingleBitmapPixels(draw(650));
    ASSERT_FALSE(early.empty());
    EXPECT_NE(early, late);
    auto last = draw(700);
    EXPECT_EQ(last.p, draw(900).p);
    EXPECT_EQ(early, SingleBitmapPixels(draw(350)));
    ASSERT_TRUE(renderer.Init(rect, rect, size));
    EXPECT_EQ(late, SingleBitmapPixels(draw(650)));
    renderer.SetStr(0, L"{\\pos(320,180)\\frs0\\t(0,1000,\\frs90)}Rotated", true);
    const auto rotated = SingleBitmapPixels(draw(800));
    EXPECT_NE(rotated, SingleBitmapPixels(draw(100)));
    ASSERT_TRUE(renderer.Init(rect, rect, size));
    EXPECT_EQ(rotated, SingleBitmapPixels(draw(800)));
}

TEST(VsFilterModTest, OverlayChecksAlignedDimensionsBeforeAllocatingPlanes)
{
    Overlay overlay;
    overlay.mOverlayWidth = 17;
    overlay.mOverlayHeight = 3;
    ASSERT_TRUE(overlay.AllocatePlanes());
    EXPECT_EQ(32, overlay.mOverlayPitch);
    ASSERT_TRUE(overlay.mBody && overlay.mBorder);
    EXPECT_EQ(0, overlay.mBody.get()[0]);
    EXPECT_EQ(0, overlay.mBorder.get()[95]);

    // Both planes and the dimensions must be cleared if the layout is rejected.
    for (CSize size : {CSize(0, 1), CSize(1, -1), CSize(INT_MAX, 1),
                       CSize(17, INT_MAX / 32 + 1)}) {
        overlay.mOverlayWidth = size.cx;
        overlay.mOverlayHeight = size.cy;
        EXPECT_FALSE(overlay.AllocatePlanes());
        EXPECT_FALSE(overlay.mBody || overlay.mBorder);
        EXPECT_EQ(0, overlay.mOverlayPitch);
        EXPECT_EQ(0, overlay.mOverlayWidth);
        EXPECT_EQ(0, overlay.mOverlayHeight);
    }

    overlay.mOverlayWidth = 16;
    overlay.mOverlayHeight = 1;
    overlay.mfWideOutlineEmpty = true;
    EXPECT_TRUE(overlay.AllocatePlanes());
    EXPECT_TRUE(overlay.mBody);
    EXPECT_FALSE(overlay.mBorder);
}

TEST(VsFilterModTest, BlurRejectsIncompletePlanesAndRecovers)
{
    Overlay input;
    input.mWidth = input.mHeight = 64;
    input.mOverlayWidth = 9;
    input.mOverlayHeight = 10;
    ASSERT_TRUE(input.AllocatePlanes());
    auto output = std::make_shared<Overlay>();
    auto blur = [&] { return Rasterizer::Blur(input, 1, 0, 1, 1, output); };
    ASSERT_TRUE(blur());
    for (auto* plane : {&input.mBody, &input.mBorder}) {
        auto saved = *plane;
        plane->reset();
        EXPECT_FALSE(blur());
        EXPECT_FALSE(output->mBody || output->mBorder);
        *plane = saved;
        ASSERT_TRUE(blur());
        EXPECT_TRUE(output->mBody && output->mBorder);
    }
    EXPECT_FALSE(Rasterizer::Blur(input, static_cast<float>(INT_MAX), 0, 1, 1, output));
    EXPECT_FALSE(output->mBody || output->mBorder);
    EXPECT_TRUE(blur());
}

TEST(VsFilterModTest, GaussianUsesDefaultCoverageAndPreservesGuardRow)
{
    Overlay input;
    input.mfWideOutlineEmpty = true;
    input.mWidth = 80;
    input.mHeight = 74;
    input.mOverlayWidth = 11;
    input.mOverlayHeight = 12;
    input.mBodyLeft = 3;
    input.mBodyWidth = 76;
    input.mVsFilterModGradientWidth = 11;
    input.mVsFilterModGradientHeight = 12;
    ASSERT_TRUE(input.AllocatePlanes());
    input.mBody.get()[0] = 64;
    input.mBody.get()[7 * input.mOverlayPitch + 7] = 64;
    auto output = std::make_shared<Overlay>();
    ASSERT_TRUE(Rasterizer::Blur(input, 0, 1, 1, 1, output));
    ASSERT_EQ(13, output->mOverlayWidth);
    ASSERT_EQ(14, output->mOverlayHeight);
    const BYTE expected[3][3] = {{5, 8, 5}, {8, 13, 8}, {5, 8, 5}};
    for (int y = 0; y < output->mOverlayHeight; ++y) {
        for (int x = 0; x < output->mOverlayPitch; ++x) {
            int value = 0;
            for (int start : {0, 7}) {
                if (x >= start && x < start + 3 && y >= start && y < start + 3)
                    value = expected[y - start][x - start];
            }
            EXPECT_EQ(value, output->mBody.get()[y * output->mOverlayPitch + x]);
        }
    }

    ASSERT_TRUE(Rasterizer::Blur(input, 1.5f, 1, 1, 1, output));
    EXPECT_EQ(-16, output->mOffsetX);
    EXPECT_EQ(-16, output->mOffsetY);
    EXPECT_EQ(19, output->mBodyLeft);
    EXPECT_EQ(76, output->mBodyWidth);
    EXPECT_EQ(15, output->mVsFilterModGradientWidth);
    EXPECT_EQ(16, output->mVsFilterModGradientHeight);
    std::unique_ptr<Overlay> shifted(output->GetSubpixelVariance(3, 0));
    ASSERT_TRUE(shifted);
    EXPECT_EQ(output->mOverlayHeight, shifted->mOverlayHeight);
    EXPECT_EQ(22, shifted->mBodyLeft);
    EXPECT_EQ(16, shifted->mVsFilterModGradientHeight);
}

TEST(VsFilterModTest, GeometryOnlyPolygonsReuseMotionAndAnimateOnRewind)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.SetVsFilterCompatibilityMode(VSFILTER_COMPATIBILITY_MOD);
    const CSize size(320, 180);
    const CRect rect(0, 0, size.cx, size.cy);
    renderer.m_dstScreenSize = size;
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(L"{\\an7\\pos(60,80,4)\\org(60,80,70,90,0,1000)\\p1\\bord0\\shad0"
                 L"\\1c&H000000&\\t(0,1000,\\frz90\\1c&HFFFFFF&)}m 0 0 l 60 0 30 40", true, 0, 1000);
    renderer.Sort();
    ASSERT_TRUE(renderer.Init(rect, rect, size));
    for (int ms : {0, 500, 250}) {
        CSubtitle2List lines;
        ASSERT_EQ(S_OK, renderer.ParseScript(ms * 10000LL, 25, &lines));
        ASSERT_FALSE(lines.IsEmpty());
        auto* sub = lines.GetHead().s;
        EXPECT_FALSE(lines.GetHead().temporary);
        ASSERT_TRUE(sub->m_polygonAnimation);
        EXPECT_TRUE(sub->m_animatedOutput);
        const auto& current = sub->m_polygonAnimation->current;
        EXPECT_DOUBLE_EQ(90.0 * ms / 1000, current.fontAngleZ);
        EXPECT_EQ(255 * ms / 1000, current.colors[0] & 255);
    }
}

TEST(VsFilterModTest, PolygonTransformTracksStableIntervalsOnRewindAndFpsChanges)
{
    for (auto mode : {VSFILTER_COMPATIBILITY_XY, VSFILTER_COMPATIBILITY_MOD}) {
        SCOPED_TRACE(mode);
        CCritSec lock;
        CRenderedTextSubtitle renderer(&lock);
        renderer.SetRenderBackend(SUBTITLE_RENDER_BACKEND_VSFILTER);
        renderer.SetVsFilterCompatibilityMode(mode);
        const CSize size(320, 180);
        const CRect rect(0, 0, size.cx, size.cy);
        renderer.m_dstScreenSize = size;
        renderer.CreateDefaultStyle(DEFAULT_CHARSET);
        renderer.Add(L"{\\an7\\pos(80,80)\\bord0\\shad0\\p1\\1c&H000000&"
                     L"\\t(300,700,\\1c&HFFFFFF&)}m 0 0 l 60 0 30 40", true, 1000, 2000);
        renderer.Sort();
        auto draw = [&](int ms, double fps = 25) {
            CComPtr<IXySubRenderFrame> frame;
            EXPECT_EQ(S_OK, renderer.RenderEx(&frame, MSP_RGBA, rect, rect, size, ms * 10000LL, fps));
            return frame;
        };

        // Rewinding into the transform must discard the stable interval after it.
        auto last = draw(1700);
        ASSERT_TRUE(last);
        EXPECT_EQ(last.p, draw(1999).p);
        const auto middle = SingleBitmapPixels(draw(1500));
        ASSERT_FALSE(middle.empty());
        EXPECT_NE(middle, SingleBitmapPixels(draw(1600)));
        auto first = draw(1100);
        ASSERT_TRUE(first);
        EXPECT_EQ(first.p, draw(1299).p);
        EXPECT_NE(first.p, draw(1300).p);
        EXPECT_EQ(middle, SingleBitmapPixels(draw(1500)));

        // The implicit end at frame 50 moves from 2 seconds to 1 when FPS doubles.
        renderer.SetStr(0, L"{\\an7\\pos(80,80)\\bord0\\shad0\\p1\\1c&H000000&"
                           L"\\t(\\1c&HFFFFFF&)}m 0 0 l 60 0 30 40", true);
        renderer.ConvertToFrameBased(25);
        EXPECT_NE(middle, SingleBitmapPixels(draw(1250, 25)));
        EXPECT_EQ(middle, SingleBitmapPixels(draw(750, 50)));
    }
}

TEST(VsFilterModTest, BatchedModPolygonsMatchOrdinaryDrawing)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.SetVsFilterCompatibilityMode(VSFILTER_COMPATIBILITY_MOD);
    const CSize size(320, 180);
    const CRect rect(0, 0, size.cx, size.cy);
    renderer.m_dstScreenSize = size;
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    for (int i = 0; i < 512; ++i) {
        CStringW text;
        text.Format(L"{\\an7\\pos(%d,80)\\shad0\\bord1\\blur1.5\\p1\\t(0,1000,\\frz90)}m 0 0 l 12 0 4 9", 40 + i % 160);
        renderer.Add(text, true, 0, 1000);
    }
    renderer.Sort();
    auto draw = [&](int ms) {
        CComPtr<IXySubRenderFrame> frame;
        EXPECT_EQ(S_OK, renderer.RenderEx(&frame, MSP_RGBA, rect, rect, size, ms * 10000LL, 25));
        return SingleBitmapPixels(frame);
    };
    const auto initial = draw(0);
    const auto rotated = draw(500);
    ASSERT_FALSE(rotated.empty());
    EXPECT_NE(initial, rotated);
    EXPECT_EQ(initial, draw(0));
    // A full-canvas vector clip leaves the image unchanged but makes one
    // polygon ineligible, exercising ordinary drawing with 511 simple paths.
    renderer.SetStr(0, L"{\\an7\\pos(40,80)\\shad0\\bord1\\blur1.5\\p1\\frz45"
                       L"\\clip(m 0 0 l 320 0 320 180 0 180)}m 0 0 l 12 0 4 9", true);
    ASSERT_TRUE(renderer.Init(rect, rect, size));
    EXPECT_EQ(rotated, draw(500));
}

TEST(VsFilterModTest, SpacedPathPublishesOnlyAfterResuming)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    STSStyle style;
    style.fontName = L"Arial";
    style.fontSize = 96;
    style.fontSpacing = 8;
    CText::PendingPath pending;
    pending.text = std::make_shared<CText>(FwSTSStyle(style), CStringW(L"Spaced"), 0, 0, 0);
    pending.path = std::make_shared<PathData>();
    PathDataCacheKey key(*pending.text);
    key.UpdateHashValue();
    auto* cache = CacheManager::GetPathDataMruCache();
    cache->RemoveAll();

    using Clock = std::chrono::steady_clock;
    pending.PrepareUntil(Clock::now());
    ASSERT_TRUE(pending.text != nullptr);
    EXPECT_FALSE(cache->Lookup(key));
    pending.PrepareUntil((Clock::time_point::max)());
    EXPECT_TRUE(pending.text == nullptr);
    EXPECT_TRUE(cache->Lookup(key));
}

static void CheckDenseLookaheadMatchesColdDrawOnEntry(VsFilterCompatibilityMode mode, bool direct = false)
{
    SCOPED_TRACE(mode);
    SCOPED_TRACE(direct);
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.SetVsFilterCompatibilityMode(mode);
    const CSize size(320, 180);
    const CRect rect(0, 0, size.cx, size.cy);
    renderer.m_dstScreenSize = size;
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    if (direct) renderer.Add(L"Before", true, 0, 1000);
    const wchar_t* spaced = L"{\\an7\\pos(20,50)\\fsp3}Spaced";
    if (mode == VSFILTER_COMPATIBILITY_MOD) {
        spaced = direct ? L"{\\an7\\pos(20,50)\\fsp3\\frs30\\1vc(FF,FF00,FF0000,FFFFFF)}imgSpaced"
                        : L"{\\an7\\pos(20,50)\\fsp3\\1vc(FF,FF00,FF0000,FFFFFF)}imgSpaced";
    }
    renderer.Add(spaced, true, 1000, 2000);
    ScopedTempPng file;
    if (mode == VSFILTER_COMPATIBILITY_MOD) {
        ASSERT_TRUE(file.IsValid());
        CStringW path = file.GetPath();
        CStringW text;
        text.Format(L"{\\pos(60,130)\\t(0,500,\\1img(%s,1,2))}Image", path.GetString());
        renderer.Add(text, true, 1000, 2000);
    }
    for (int i = 0; i < 512; ++i) {
        CStringW text;
        text.Format(L"{\\an7\\pos(%d,12)\\bord0\\shad0\\p1}m 0 0 l 4 0 4 4 0 4", 10 + i % 240);
        renderer.Add(text, true, 1000, 2000);
    }
    renderer.Sort();
    auto render = [&](int ms) {
        CComPtr<IXySubRenderFrame> frame;
        EXPECT_HRESULT_SUCCEEDED(renderer.RenderEx(&frame, MSP_RGBA, rect, rect, size, ms * 10000LL, 25));
        return frame;
    };
    auto* paths = CacheManager::GetPathDataMruCache();
    paths->RemoveAll();
    if (direct) {
        // An active RGB32 subtitle must still leave time for the next segment.
        std::vector<BYTE> pixels(size.cx * size.cy * 4);
        SubPicDesc spd;
        spd.type = MSP_RGB32;
        spd.w = size.cx;
        spd.h = size.cy;
        spd.vidrect = rect;
        spd.bpp = 32;
        spd.pitch = size.cx * 4;
        spd.bits = pixels.data();
        CRect bbox;
        for (int ms = 0; ms < 1000; ms += 40)
            ASSERT_EQ(S_OK, renderer.Render(spd, ms * 10000LL, 25, bbox));
        EXPECT_FALSE(bbox.IsRectEmpty());
        EXPECT_LT(bbox.Width(), size.cx);
        EXPECT_LT(bbox.Height(), size.cy);
    } else {
        for (int ms = 0; ms < 1000; ms += 40)
            EXPECT_TRUE(render(ms) == NULL);
    }

    // A speculative image lookup would have cached a miss before the file existed.
    if (mode == VSFILTER_COMPATIBILITY_MOD) ASSERT_TRUE(file.Write());

    // Inspect the actual text key before drawing can populate the path cache.
    CSubtitle2List lines;
    ASSERT_EQ(S_OK, renderer.ParseScript(1000 * 10000LL, 25, &lines));
    ASSERT_FALSE(lines.IsEmpty());
    auto word = FindTextWord(lines.GetHead().s, 0);
    ASSERT_TRUE(word != nullptr);
    ASSERT_TRUE(dynamic_cast<CText*>(word.get()) != nullptr);
    PathDataCacheKey key(*word);
    key.UpdateHashValue();
    EXPECT_TRUE(paths->Lookup(key));
    if (mode == VSFILTER_COMPATIBILITY_MOD) {
        POSITION pos = lines.GetHeadPosition();
        lines.GetNext(pos);
        ASSERT_TRUE(pos != nullptr);
        auto image = FindTextWord(lines.GetNext(pos).s, 0);
        ASSERT_TRUE(image != nullptr);
        ASSERT_TRUE(image->m_mod_style != nullptr);
        EXPECT_TRUE(image->m_mod_style->paint[0].image != nullptr);
    }
    const auto warm = render(1000);
    paths->RemoveAll();
    ASSERT_TRUE(renderer.Init(rect, rect, size));
    const auto cold = render(1000);
    ASSERT_TRUE(warm && cold);
    int warmCount = 0, coldCount = 0;
    ASSERT_EQ(S_OK, warm->GetBitmapCount(&warmCount));
    ASSERT_EQ(S_OK, cold->GetBitmapCount(&coldCount));
    ASSERT_EQ(warmCount, coldCount);
    if (mode == VSFILTER_COMPATIBILITY_XY) {
        ASSERT_EQ(1, warmCount);
    } else {
        ASSERT_GT(warmCount, 1); // Keep gradients and images in separate regions.
    }
    for (int i = 0; i < warmCount; ++i) {
        CRect a, b;
        const auto pixels = BitmapPixels(warm, i, a);
        ASSERT_FALSE(pixels.empty());
        EXPECT_EQ(pixels, BitmapPixels(cold, i, b));
        EXPECT_TRUE(a == b);
    }
}

TEST(VsFilterModTest, DenseLookaheadMatchesColdDrawOnEntry)
{
    CheckDenseLookaheadMatchesColdDrawOnEntry(VSFILTER_COMPATIBILITY_XY);
    CheckDenseLookaheadMatchesColdDrawOnEntry(VSFILTER_COMPATIBILITY_MOD);
    CheckDenseLookaheadMatchesColdDrawOnEntry(VSFILTER_COMPATIBILITY_XY, true);
    CheckDenseLookaheadMatchesColdDrawOnEntry(VSFILTER_COMPATIBILITY_MOD, true);
}

TEST(VsFilterModTest, InterpolatedGradientMatchesWholeDrawAcrossBands)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.SetRenderBackend(SUBTITLE_RENDER_BACKEND_VSFILTER);
    renderer.SetVsFilterCompatibilityMode(VSFILTER_COMPATIBILITY_MOD);
    renderer.m_render_settings.subpixel.SetSubpixelLevel(SubpixelPositionControler::EIGHT_X_EIGHT_INTERPOLATE);
    const CSize size(240, 240);
    const CRect rect(CPoint(0, 0), size);
    renderer.m_dstScreenSize = size;
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(L"{\\an7\\pos(10,10.75)\\bord0\\shad0\\1vc(FF,FF,FF0000,FF0000)\\p1}m 0 0 l 200 0 200 200.75 0 200.75",
        true, 0, 1000);
    ASSERT_TRUE(renderer.Init(rect, rect, size));
    CSubtitle2List lines;
    ASSERT_EQ(S_OK, renderer.ParseScript(1000000, 25, &lines));
    ASSERT_FALSE(lines.IsEmpty());
    const XySubRenderFrameConfig config(XY_CS_ARGB, rect, rect, renderer.m_render_settings);
    CompositeDrawItemList items;
    CRenderedTextSubtitle::RenderOneSubtitle(CSize(size.cx * 8, size.cy * 8), CPoint(0, 0),
        CRect(0, 0, 0, 0), lines.GetHead(), &items, config);
    ASSERT_EQ(1u, items.GetCount());
    const auto& body = items.GetHead().body;
    ASSERT_TRUE(body && body->mod_paint_source);
    const auto& overlay = body->overlay_paint_machine->Paint();
    ASSERT_EQ(overlay->mVsFilterModGradientHeight + 1, overlay->mOverlayHeight);

    XyBitmap whole(rect, XY_CS_ARGB), bands(rect, XY_CS_ARGB);
    ASSERT_FALSE(DrawItem::Draw(&whole, *body, rect).IsRectEmpty());
    DrawItem::Draw(&bands, *body, CRect(0, 0, size.cx, 187));
    DrawItem::Draw(&bands, *body, CRect(0, 187, size.cx, size.cy));
    for (int y = 0; y < size.cy; ++y) {
        EXPECT_EQ(0, memcmp(whole.plans[0] + y * whole.pitch, bands.plans[0] + y * bands.pitch, size.cx * 4)) << y;
    }
}

TEST(VsFilterModTest, DenseBandsMatchColdDrawAfterMotionEditsAndRewind)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    const CSize size(320, 180);
    const CRect rect(0, 0, size.cx, size.cy);
    renderer.m_dstScreenSize = size;
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    for (int i = 0; i < 512; ++i) {
        CStringW text;
        text.Format(L"{\\an7\\pos(%d,12)\\bord0\\shad0\\alpha&H80&\\p1}m 0 0 l 4 0 4 4 0 4", 10 + i % 240);
        renderer.Add(text, true, 0, 2000);
    }
    renderer.Add(L"{\\an7\\pos(290,155)\\bord0\\shad0\\p1}m 0 0 l 4 0 4 4 0 4", true, 0, 2000);
    renderer.Add(L"{\\an7\\move(20,100,20,12,0,1000)\\bord0\\shad0\\1c&H0000FF&"
                 L"\\t(100,900,\\1c&HFF0000&)\\p1}m 0 0 l 20 0 20 10 0 10", true, 0, 2000);
    renderer.Add(L"{\\an7\\pos(140,80)\\bord1\\blur1\\shad0\\t(300,800,\\frz90)\\p1}m 0 0 l 9 0 3 7", true, 0, 2000);
    renderer.Sort();
    auto render = [&](int ms, int format) {
        CComPtr<IXySubRenderFrame> frame;
        EXPECT_EQ(S_OK, renderer.RenderEx(&frame, format, rect, rect, size, ms * 10000LL, 25));
        return frame;
    };
    auto held = render(0, MSP_RGBA);
    const auto original = SingleBitmapPixels(held);
    ASSERT_FALSE(original.empty());
    for (int ms : {100, 550, 1000, 450, 200, 900, 0}) {
        SCOPED_TRACE(ms);
        const int format = ms == 200 ? MSP_RGBA_F : MSP_RGBA;
        const auto warm = SingleBitmapPixels(render(ms, format));
        ASSERT_FALSE(warm.empty());
        ASSERT_TRUE(renderer.Init(rect, rect, size));
        EXPECT_EQ(warm, SingleBitmapPixels(render(ms, format)));
    }
    renderer.SetStr(0, L"{\\an7\\pos(10,12)\\bord0\\shad0\\1c&HFF0000&\\p1}m 0 0 l 9 0 9 9 0 9", true);
    const auto edited = SingleBitmapPixels(render(0, MSP_RGBA));
    ASSERT_FALSE(edited.empty());
    EXPECT_NE(original, edited);
    EXPECT_EQ(original, SingleBitmapPixels(held));
}

static void CheckDirtyRectsSplitIntoOrderedDisjointBitmaps(VsFilterCompatibilityMode mode)
{
    SCOPED_TRACE(mode);
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.SetVsFilterCompatibilityMode(mode);
    const CSize size(320, 180);
    const CRect rect(0, 0, size.cx, size.cy);
    renderer.m_dstScreenSize = size;
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    // Two overlapping boxes need three bands; a box touching a taller one
    // shares its first band. The later blue box covers the red one.
    renderer.Add(L"{\\an7\\pos(10,10)\\bord0\\shad0\\1c&H0000FF&\\p1}m 0 0 l 40 0 40 20 0 20", true, 0, 1000);
    renderer.Add(L"{\\an7\\pos(30,20)\\bord0\\shad0\\1c&HFF0000&\\p1}m 0 0 l 40 0 40 20 0 20", true, 0, 1000);
    renderer.Add(L"{\\an7\\pos(100,10)\\bord0\\shad0\\p1}m 0 0 l 20 0 20 30 0 30", true, 0, 1000);
    renderer.Add(L"{\\an7\\pos(120,10)\\bord0\\shad0\\p1}m 0 0 l 10 0 10 10 0 10", true, 0, 1000);
    renderer.Sort();
    CComPtr<IXySubRenderFrame> frame;
    ASSERT_EQ(S_OK, renderer.RenderEx(&frame, MSP_RGBA, rect, rect, size, 100 * 10000LL, 25));
    int count = 0;
    ASSERT_EQ(S_OK, frame->GetBitmapCount(&count));
    ASSERT_EQ(5, count);
    struct Bitmap { CRect bounds; std::vector<BYTE> pixels; };
    std::vector<Bitmap> bitmaps(count);
    for (int i = 0; i < count; ++i) bitmaps[i].pixels = BitmapPixels(frame, i, bitmaps[i].bounds);
    auto pixel = [&](int x, int y) {
        for (const auto& b : bitmaps) {
            if (b.bounds.PtInRect(CPoint(x, y))) {
                const BYTE* p = &b.pixels[((y - b.bounds.top) * b.bounds.Width() + x - b.bounds.left) * 4];
                return std::vector<BYTE>(p, p + 4);
            }
        }
        return std::vector<BYTE>();
    };
    for (int i = 0; i < count; ++i) {
        for (int j = i + 1; j < count; ++j) {
            const CRect &a = bitmaps[i].bounds, &b = bitmaps[j].bounds;
            EXPECT_TRUE(a.top < b.top || (a.top == b.top && a.left < b.left)) << i << " " << j;
            CRect overlap;
            EXPECT_FALSE(overlap.IntersectRect(a, b)) << i << " " << j;
        }
    }
    const auto overlap = pixel(40, 25);
    ASSERT_FALSE(overlap.empty());
    EXPECT_EQ(pixel(60, 25), overlap);
    EXPECT_NE(pixel(15, 25), overlap);
    EXPECT_EQ(pixel(110, 15), pixel(125, 15));
}

TEST(VsFilterModTest, DirtyRectsSplitIntoOrderedDisjointBitmaps)
{
    CheckDirtyRectsSplitIntoOrderedDisjointBitmaps(VSFILTER_COMPATIBILITY_XY);
    CheckDirtyRectsSplitIntoOrderedDisjointBitmaps(VSFILTER_COMPATIBILITY_MOD);
}

TEST(VsFilterModTest, KaraokeAccumulatesFractionalCentisecondsBeforePublishingWords)
{
    for (auto mode : {VSFILTER_COMPATIBILITY_XY, VSFILTER_COMPATIBILITY_MOD}) {
        SCOPED_TRACE(mode);
        CCritSec lock;
        CRenderedTextSubtitle renderer(&lock);
        renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
        renderer.SetVsFilterCompatibilityMode(mode);
        renderer.m_dstScreenSize = CSize(640, 360);
        renderer.CreateDefaultStyle(DEFAULT_CHARSET);
        renderer.Add(L"{\\k1.25}A{\\K1.25}B{\\kf1.9}C{\\kt1.15\\ko1.35}D{\\k}E", true, 0, 3000);
        renderer.Sort();
        ASSERT_TRUE(renderer.Init(CRect(0, 0, 640, 360), CRect(0, 0, 640, 360), CSize(640, 360)));
        CSubtitle2List lines;
        ASSERT_EQ(S_OK, renderer.ParseScript(0, 25.0, &lines));
        ASSERT_FALSE(lines.IsEmpty());
        const int expected[][2] = {{0, 12}, {12, 25}, {25, 44}, {11, 25}, {25, 1025}};
        int i = 0;
        for (const auto& range : expected) {
            const auto word = FindTextWord(lines.GetHead().s, i++);
            ASSERT_TRUE(word);
            EXPECT_TRUE(word->m_startsSyllable);
            EXPECT_EQ(range[0], word->m_kstart);
            EXPECT_EQ(range[1], word->m_kend);
        }
    }
}

TEST(VsFilterModTest, ModWordUsesTheInterpolatedRandomRange)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.m_vsfilter_compatibility_mode = VSFILTER_COMPATIBILITY_MOD;
    renderer.m_dstScreenSize = CSize(640, 360);
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(L"{\\t(0,1000,\\rnd20)}A", true, 0, 1000);
    renderer.Sort();
    ASSERT_TRUE(renderer.Init(CRect(0, 0, 640, 360), CRect(0, 0, 640, 360),
        CSize(640, 360)));

    CSubtitle2List subtitles;
    ASSERT_EQ(S_OK, renderer.ParseScript(333 * 10000i64, 25.0, &subtitles));
    ASSERT_FALSE(subtitles.IsEmpty());
    const SharedPtrCWord word = FindTextWord(subtitles.GetHead().s, 0);
    ASSERT_NE(nullptr, word.get());
    ASSERT_NE(nullptr, word->m_mod_style.get());
    EXPECT_DOUBLE_EQ(53, word->m_mod_style->random_x);
    EXPECT_DOUBLE_EQ(53, word->m_mod_style->random_y);
    EXPECT_DOUBLE_EQ(53, word->m_mod_style->random_z);
}

// Default mode degrades MOD-only inline tags to the longest shorter prefix that
// names a legacy command, with the re-sliced param left intact (e.g. \rnd20 ->
// \r with "nd20"). The junk param makes the legacy case reset its property,
// matching how a renderer without MOD support would lex the tag. \r with no
// param resets to org, so each degraded word equals its \r-reset control.
TEST(VsFilterModTest, DefaultModeDegradesInlineModTagsToLegacyReset)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.m_vsfilter_compatibility_mode = VSFILTER_COMPATIBILITY_XY;
    renderer.m_dstScreenSize = CSize(640, 360);
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(
        L"{\\fs80\\rnd20}A\\N{\\r}a\\N"
        L"{\\fs80\\fsvp10}B\\N{\\r}b\\N"
        L"{\\frz30\\frs10}C\\N{\\r}c",
        true, 0, 1000);
    renderer.Sort();
    ASSERT_TRUE(renderer.Init(CRect(0, 0, 640, 360), CRect(0, 0, 640, 360),
        CSize(640, 360)));

    CSubtitle2List subtitles;
    ASSERT_EQ(S_OK, renderer.ParseScript(500 * 10000i64, 25.0, &subtitles));
    ASSERT_FALSE(subtitles.IsEmpty());

    const SharedPtrCWord random_word = FindTextWord(subtitles.GetHead().s, 0);
    const SharedPtrCWord random_control = FindTextWord(subtitles.GetHead().s, 1);
    const SharedPtrCWord spacing_word = FindTextWord(subtitles.GetHead().s, 2);
    const SharedPtrCWord spacing_control = FindTextWord(subtitles.GetHead().s, 3);
    const SharedPtrCWord rotation_word = FindTextWord(subtitles.GetHead().s, 4);
    const SharedPtrCWord rotation_control = FindTextWord(subtitles.GetHead().s, 5);
    ASSERT_NE(nullptr, random_word.get());
    ASSERT_NE(nullptr, random_control.get());
    ASSERT_NE(nullptr, spacing_word.get());
    ASSERT_NE(nullptr, spacing_control.get());
    ASSERT_NE(nullptr, rotation_word.get());
    ASSERT_NE(nullptr, rotation_control.get());

    // \rnd20 -> \r "nd20" (style reset), \fsvp10 -> \fs "vp10" (fontSize reset,
    // overriding \fs80), \frs10 -> \fr "s10" (fontAngleZ reset, overriding \frz30).
    EXPECT_EQ(random_control->m_style.get().fontSize, random_word->m_style.get().fontSize);
    EXPECT_EQ(spacing_control->m_style.get().fontSize, spacing_word->m_style.get().fontSize);
    EXPECT_EQ(rotation_control->m_style.get().fontAngleZ, rotation_word->m_style.get().fontAngleZ);
    EXPECT_EQ(nullptr, random_word->m_mod_style.get());
    EXPECT_EQ(nullptr, spacing_word->m_mod_style.get());
    EXPECT_EQ(nullptr, rotation_word->m_mod_style.get());
}

// Empty bracket parameters do not suppress the inline remainder that the old
// longest-prefix lexer appended. With a non-zero style angle, \frs() must still
// degrade to \fr with parameter "s" (numeric value 0), not to an empty \fr
// which would restore the original angle.
TEST(VsFilterModTest, DefaultModeKeepsLegacyRemainderForEmptyBrackets)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.m_vsfilter_compatibility_mode = VSFILTER_COMPATIBILITY_XY;
    renderer.m_dstScreenSize = CSize(640, 360);
    STSStyle* default_style = renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    ASSERT_NE(nullptr, default_style);
    default_style->fontAngleZ = 17;
    renderer.Add(L"{\\frs()}A\\N{\\fr0}a", true, 0, 1000);
    renderer.Sort();
    ASSERT_TRUE(renderer.Init(CRect(0, 0, 640, 360), CRect(0, 0, 640, 360),
        CSize(640, 360)));

    CSubtitle2List subtitles;
    ASSERT_EQ(S_OK, renderer.ParseScript(500 * 10000i64, 25.0, &subtitles));
    ASSERT_FALSE(subtitles.IsEmpty());
    const SharedPtrCWord fallback = FindTextWord(subtitles.GetHead().s, 0);
    const SharedPtrCWord control = FindTextWord(subtitles.GetHead().s, 1);
    ASSERT_NE(nullptr, fallback.get());
    ASSERT_NE(nullptr, control.get());
    EXPECT_DOUBLE_EQ(0, fallback->m_style.get().fontAngleZ);
    EXPECT_EQ(control->m_style.get().fontAngleZ, fallback->m_style.get().fontAngleZ);
    EXPECT_EQ(nullptr, fallback->m_mod_style.get());
}

// \rndx must skip the MOD prefix "rnd" (CMD_rnd) and fall back to \r, not degrade
// into another MOD command. Guards the xy command lookup check.
TEST(VsFilterModTest, DefaultModeDegradesRndxSkippingModPrefix)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.m_vsfilter_compatibility_mode = VSFILTER_COMPATIBILITY_XY;
    renderer.m_dstScreenSize = CSize(640, 360);
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(L"{\\rndx20}A\\N{\\r}a", true, 0, 1000);
    renderer.Sort();
    ASSERT_TRUE(renderer.Init(CRect(0, 0, 640, 360), CRect(0, 0, 640, 360),
        CSize(640, 360)));

    CSubtitle2List subtitles;
    ASSERT_EQ(S_OK, renderer.ParseScript(500 * 10000i64, 25.0, &subtitles));
    ASSERT_FALSE(subtitles.IsEmpty());
    const SharedPtrCWord word = FindTextWord(subtitles.GetHead().s, 0);
    const SharedPtrCWord control = FindTextWord(subtitles.GetHead().s, 1);
    ASSERT_NE(nullptr, word.get());
    ASSERT_NE(nullptr, control.get());
    EXPECT_EQ(control->m_style.get().fontSize, word->m_style.get().fontSize);
    EXPECT_EQ(nullptr, word->m_mod_style.get());
}

// \mover(...) degrades to \move using the bracket params; a 4-arg mover satisfies
// \move's count==4 guard and produces linear movement, without touching MOD sidecars.
TEST(VsFilterModTest, DefaultModeDegradesMoverToMoveEffect)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.m_vsfilter_compatibility_mode = VSFILTER_COMPATIBILITY_XY;
    renderer.m_dstScreenSize = CSize(640, 360);
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(L"{\\mover(10,20,30,40)}A", true, 0, 1000);
    renderer.Sort();
    ASSERT_TRUE(renderer.Init(CRect(0, 0, 640, 360), CRect(0, 0, 640, 360),
        CSize(640, 360)));

    CSubtitle2List subtitles;
    ASSERT_EQ(S_OK, renderer.ParseScript(500 * 10000i64, 25.0, &subtitles));
    ASSERT_FALSE(subtitles.IsEmpty());
    ASSERT_TRUE(subtitles.GetHead().s->HasMovement());
    EXPECT_FALSE(subtitles.GetHead().s->HasOrigin());
    EXPECT_EQ(nullptr, subtitles.GetHead().s->m_clipMotion.get());
}

// MOD-only tags whose shorter prefixes match no legacy command are skipped
// entirely in default mode.
TEST(VsFilterModTest, DefaultModeSkipsModTagsWithoutLegacyPrefix)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.m_vsfilter_compatibility_mode = VSFILTER_COMPATIBILITY_XY;
    renderer.m_dstScreenSize = CSize(640, 360);
    renderer.CreateDefaultStyle(DEFAULT_CHARSET);
    renderer.Add(L"{\\z10}A\\N{\\jitter(1,2,3,4,5)}B", true, 0, 1000);
    renderer.Sort();
    ASSERT_TRUE(renderer.Init(CRect(0, 0, 640, 360), CRect(0, 0, 640, 360),
        CSize(640, 360)));

    CSubtitle2List subtitles;
    ASSERT_EQ(S_OK, renderer.ParseScript(500 * 10000i64, 25.0, &subtitles));
    ASSERT_FALSE(subtitles.IsEmpty());
    const SharedPtrCWord z_word = FindTextWord(subtitles.GetHead().s, 0);
    const SharedPtrCWord jitter_word = FindTextWord(subtitles.GetHead().s, 1);
    ASSERT_NE(nullptr, z_word.get());
    ASSERT_NE(nullptr, jitter_word.get());
    EXPECT_EQ(nullptr, z_word->m_mod_style.get());
    EXPECT_EQ(nullptr, jitter_word->m_mod_style.get());
    EXPECT_FALSE(subtitles.GetHead().s->HasOrigin());
    EXPECT_EQ(nullptr, subtitles.GetHead().s->m_clipMotion.get());
}

TEST(VsFilterModTest, ModModeScalesGeometryMatchingTargetScale)
{
    CCritSec lock;
    auto get_rendered_geometry = [&](VsFilterCompatibilityMode mode, const SIZE& orig_size, const CRect& vid_rect, POINT* out_pos, SIZE* out_size) {
        CRenderedTextSubtitle renderer(&lock);
        renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
        renderer.m_vsfilter_compatibility_mode = mode;
        renderer.m_dstScreenSize = CSize(1280, 720);
        STSStyle* default_style = renderer.CreateDefaultStyle(DEFAULT_CHARSET);
        default_style->fontSize = 50;
        renderer.Add(L"\x53c8\x662f\x4e0d\x9002\x914d\x5417", true, 0, 5000);
        renderer.Sort();
        renderer.Init(vid_rect, vid_rect, orig_size);

        CComPtr<IXySubRenderFrame> frame;
        HRESULT hr = renderer.RenderEx(&frame, MSP_RGBA, vid_rect, vid_rect, orig_size, 2000 * 10000i64, 25.0);
        EXPECT_HRESULT_SUCCEEDED(hr);
        ASSERT_NE(nullptr, frame);
        int count = 0;
        frame->GetBitmapCount(&count);
        ASSERT_GT(count, 0);
        ULONGLONG id = 0;
        LPCVOID pixels = nullptr;
        int pitch = 0;
        frame->GetBitmap(0, &id, out_pos, out_size, &pixels, &pitch);
    };

    // Test target_scale = 1.5 (720p layout -> 1080p target)
    POINT xy_pos = {}, mod_pos = {};
    SIZE xy_size = {}, mod_size = {};
    get_rendered_geometry(VSFILTER_COMPATIBILITY_XY, CSize(1280, 720), CRect(0, 0, 1920, 1080), &xy_pos, &xy_size);
    get_rendered_geometry(VSFILTER_COMPATIBILITY_MOD, CSize(1280, 720), CRect(0, 0, 1920, 1080), &mod_pos, &mod_size);

    EXPECT_EQ(xy_pos.x, mod_pos.x);
    EXPECT_EQ(xy_pos.y, mod_pos.y);
    EXPECT_NEAR(xy_size.cx, mod_size.cx, 1);
    EXPECT_NEAR(xy_size.cy, mod_size.cy, 2);

    // Test target_scale = 2.0 (1080p layout -> 4K target)
    get_rendered_geometry(VSFILTER_COMPATIBILITY_XY, CSize(1920, 1080), CRect(0, 0, 3840, 2160), &xy_pos, &xy_size);
    get_rendered_geometry(VSFILTER_COMPATIBILITY_MOD, CSize(1920, 1080), CRect(0, 0, 3840, 2160), &mod_pos, &mod_size);

    EXPECT_EQ(xy_pos.x, mod_pos.x);
    EXPECT_EQ(xy_pos.y, mod_pos.y);
    EXPECT_NEAR(xy_size.cx, mod_size.cx, 1);
    EXPECT_NEAR(xy_size.cy, mod_size.cy, 2);
}


TEST(VsFilterModTest, ReadsGraphicsWithBracketAtStartOfDataLine)
{
    // UUE of an 8x8 solid RGBA(0,1,2,232) PNG, wrapped at 80 columns.
    char script[] = R"ass([Script Info]
ScriptType: v4.00+
Filename: not-an-attachment
PlayResX: 640
PlayResY: 360
[Graphics]
filename: swatch.png
C6"/2QU+'AI!!!!.35B%5A!!!!A!!!!)#!9!!!$%$\[,!!!"%UF%162Y!1%)!@@_!!!"!OA!!1,I!!%#
[!!"!OA!!1,I!!%#[!!"!OA!!1,I!!!"!OA!!1,I!!%#[!!"!OA!!1,I!!%#[!!"!OA!!1,I!!!"!OA!
!1,I!!%#[!!"!OA!!1,I!!%#[!!"!OA!!1,I!!!"!OA!!1,I!!%#[!!"!OA!!1,I!!%#[!!"!OA!!1,I
!!!"!OA!!1,I!!%#[!!"!OA!!1,I!!%#[!!"!OA!!1,I!!!"!OA!!1,I!!%#[!!"!OA!!1,I!!%#[!!"
!OA!!1,I!!!"!OA!!1,I!!%#[!!"!OA!!1,I!!%#[!!"!OA!!1,I!!!"!OA!!1,I!!%#[!!"!OA!!1,I
!!%#[!!"!OA!!1,I^JM[Q2YLG[)!!!!!356/2+Z#9))
[V4+ Styles]
Style: Default,Arial,25,&H00FFFFFF,&H0000FFFF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,0,0,2,10,10,10,1
[Events]
Dialogue: 0,0:00:00.00,0:00:02.00,Default,,0,0,0,,{\1img(swatch.png,6,-4)\t(0,1000,\1img(swatch.png))}Hello
)ass";
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.SetVsFilterCompatibilityMode(VSFILTER_COMPATIBILITY_MOD);
    ASSERT_TRUE(renderer.Open(reinterpret_cast<BYTE*>(script), sizeof(script) - 1, DEFAULT_CHARSET, L"graphics"));
    EXPECT_EQ(640, renderer.m_dstScreenSize.cx);
    ASSERT_EQ(1u, renderer.m_styles.GetCount());
    auto image = renderer.m_mod_image_cache.Resolve(L"swatch.png", L"", L"");
    ASSERT_NE(nullptr, image.get());
    ASSERT_EQ(256u, image->GetByteCount());
    EXPECT_EQ(232, image->GetPixels()[255]);

    // Omitting both offsets targets the texture origin, even in a transform.
    const CRect rect(0, 0, 640, 360);
    ASSERT_TRUE(renderer.Init(rect, rect, rect.Size()));
    CSubtitle2List lines;
    ASSERT_EQ(S_OK, renderer.ParseScript(500 * 10000LL, 25, &lines));
    ASSERT_FALSE(lines.IsEmpty());
    const auto word = FindTextWord(lines.GetHead().s, 0);
    ASSERT_TRUE(word && word->m_mod_style);
    const auto& paint = word->m_mod_style->paint[0];
    EXPECT_EQ(MOD_PAINT_IMAGE, paint.mode);
    EXPECT_EQ(3, paint.image_x_offset);
    EXPECT_EQ(-2, paint.image_y_offset);
}

TEST(VsFilterModTest, FirstValidOriginAndMovementWinAcrossDialects)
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
        renderer.CreateDefaultStyle(DEFAULT_CHARSET);
        renderer.Add(L"{\\an7\\org(10,20)\\org(30,40,50,60)\\mover(0,0,20,10,0,0,0,0)"
                     L"\\pos(1,2,30)\\pos(3,4)}A", true, 0, 1000);
        renderer.Add(L"{\\an7\\org(30,40,50,60)\\org(10,20)\\pos(1,2,30)\\pos(3,4)"
                     L"\\move(0,0,20,10)}B", true, 1000, 2000);
        renderer.Sort();
        ASSERT_TRUE(renderer.Init(rect, rect, size));

        const bool mod = mode == VSFILTER_COMPATIBILITY_MOD;
        CSubtitle2List moving;
        ASSERT_EQ(S_OK, renderer.ParseScript(500 * 10000LL, 25, &moving));
        ASSERT_FALSE(moving.IsEmpty());
        const auto& first = moving.GetHead();
        EXPECT_EQ(CPoint(10 * 8, 20 * 8), first.org2);
        EXPECT_EQ(mod ? CPoint(10 * 8, 5 * 8) : CPoint(3 * 8, 4 * 8), first.org);
        ASSERT_TRUE(first.s->HasOrigin());
        EXPECT_TRUE(first.s->m_origin->IsFixed());
        EXPECT_EQ(nullptr, first.s->m_clipMotion.get());
        const auto a = FindTextWord(first.s, 0);
        ASSERT_NE(nullptr, a.get());
        EXPECT_EQ(nullptr, a->m_mod_style.get());

        CSubtitle2List positioned;
        ASSERT_EQ(S_OK, renderer.ParseScript(1500 * 10000LL, 25, &positioned));
        ASSERT_FALSE(positioned.IsEmpty());
        const auto& second = positioned.GetHead();
        EXPECT_EQ(mod ? CPoint(40 * 8, 50 * 8) : CPoint(10 * 8, 20 * 8), second.org2);
        EXPECT_EQ(mod ? CPoint(1 * 8, 2 * 8) : CPoint(3 * 8, 4 * 8), second.org);
        const auto b = FindTextWord(second.s, 0);
        ASSERT_NE(nullptr, b.get());
        if (mod) {
            ASSERT_NE(nullptr, b->m_mod_style.get());
            EXPECT_DOUBLE_EQ(30 * 80, b->m_mod_style->z);
        } else {
            EXPECT_EQ(nullptr, b->m_mod_style.get());
        }
    }
}

TEST(VsFilterModTest, SamplesFractionalMovementAndDrawingBaselineInBothModes)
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
        renderer.CreateDefaultStyle(DEFAULT_CHARSET);
        renderer.Add(L"{\\an7\\move(10.11,20.75,10.17,20.75,100,900)\\p1\\pbo.75\\bord0\\shad0}"
                     L"m 0 0 l 20 0 0 20", true, 0, 1000);
        renderer.Add(L"{\\an7\\pos(10.14,20.75)\\p1\\pbo.75\\bord0\\shad0}m 0 0 l 20 0 0 20",
                     true, 1000, 2000);
        renderer.Sort();
        ASSERT_TRUE(renderer.Init(rect, rect, size));

        // The midpoint is 81 in layout units. Interpolating rounded endpoints gives 80.
        const int samples[][2] = {{100, 80}, {500, 81}, {900, 81}, {250, 80}, {1500, 81}};
        for (const auto& sample : samples) {
            SCOPED_TRACE(sample[0]);
            CSubtitle2List lines;
            ASSERT_EQ(S_OK, renderer.ParseScript(sample[0] * 10000LL, 25, &lines));
            ASSERT_FALSE(lines.IsEmpty());
            const auto& line = lines.GetHead();
            EXPECT_EQ(CPoint(sample[1], 166), line.org);
            EXPECT_FALSE(line.s->HasOrigin());
            EXPECT_EQ(nullptr, line.s->m_clipMotion.get());
            ASSERT_NE(nullptr, line.s->m_simplePolygon);
            EXPECT_EQ(6, line.s->m_simplePolygon->m_descent);
            EXPECT_EQ(sample[0] >= 1000, line.s->HasFixedCoverage());
        }
    }
}

TEST(VsFilterModTest, XyRecognizesNamedStyleWithModPrefix)
{
    CCritSec lock;
    CRenderedTextSubtitle renderer(&lock);
    renderer.m_render_backend = SUBTITLE_RENDER_BACKEND_VSFILTER;
    renderer.m_dstScreenSize = CSize(640, 360);
    auto style = new STSStyle(*renderer.CreateDefaultStyle(DEFAULT_CHARSET));
    style->fontSize = 51;
    renderer.AddStyle(L"nd20", style);
    renderer.Add(L"{\\fs80\\rnd20}A\\N{\\fs51}B", true, 0, 1000);
    renderer.Sort();
    ASSERT_TRUE(renderer.Init(CRect(0, 0, 640, 360), CRect(0, 0, 640, 360), CSize(640, 360)));
    CSubtitle2List subtitles;
    ASSERT_EQ(S_OK, renderer.ParseScript(500 * 10000i64, 25.0, &subtitles));
    ASSERT_FALSE(subtitles.IsEmpty());
    const auto word = FindTextWord(subtitles.GetHead().s, 0);
    const auto control = FindTextWord(subtitles.GetHead().s, 1);
    ASSERT_TRUE(word && control);
    EXPECT_EQ(control->m_style.get().fontSize, word->m_style.get().fontSize);
}
