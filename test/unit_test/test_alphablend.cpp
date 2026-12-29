#include "stdafx.h"
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <random>
#include "MemSubPic.h"
#include "SimpleSubpicImpl.h"
#include "xy_bitmap.h"

TEST(AlphaBlendTest, Transparent420OverlayPreservesZeroAndNonzeroSamples)
{
    // Cover both halves of each 16-sample SSE2 block, including chroma.
    constexpr int width = 64;
    alignas(16) BYTE alpha[2 * width];
    alignas(16) BYTE luma[2 * width] = {};
    alignas(16) BYTE chroma[width] = {};
    alignas(16) WORD y[2 * width] = {};
    alignas(16) WORD uv[width] = {};
    memset(alpha, 0xff, sizeof(alpha));
    for (int i = width; i < 2 * width; ++i) y[i] = static_cast<WORD>(i * 511);
    for (int i = width / 2; i < width; ++i) uv[i] = static_cast<WORD>(i * 1024);

    ASSERT_EQ(S_OK, CMemSubPic::AlphaBltAnv12_P010(alpha, luma, chroma, width,
        reinterpret_cast<BYTE*>(y), reinterpret_cast<BYTE*>(uv), width * 2, width, 2));
    for (int i = 0; i < 2 * width; ++i)
        EXPECT_EQ(i < width ? 0 : i * 511, y[i]) << "Y sample " << i;
    for (int i = 0; i < width; ++i)
        EXPECT_EQ(i < width / 2 ? 0 : i * 1024, uv[i]) << "UV sample " << i;
}

TEST(AlphaBlendTest, RoundedChromaPreservesTransparencyAndSaturates)
{
    constexpr int pitch = 32;
    alignas(16) BYTE alpha[2 * pitch];
    alignas(16) BYTE v[2 * pitch] = {};
    alignas(16) BYTE zero[2 * pitch] = {};
    alignas(16) BYTE uv[pitch] = {};
    memset(alpha, 255, sizeof(alpha));
    // After downsampling, inverse alpha and premultiplied V round independently.
    // The first pair is (255, 1), the second is (254, 3).
    v[0] = 1;
    v[pitch + 2] = 3;
    v[3] = 3;
    v[pitch + 3] = 6;
    for (int i = 0; i < 2 * pitch; ++i) alpha[i] -= v[i];
    uv[1] = 1;
    uv[3] = 3;

    for (int width : {4, pitch}) {
        alignas(16) WORD y16[2 * pitch] = {}, uv16[pitch] = {0, 32768, 0, 65535};
        alignas(16) BYTE y8[2 * pitch] = {}, uv8[pitch] = {0, 128, 0, 255};
        alignas(16) BYTE planar[pitch / 2] = {128, 255};
        ASSERT_EQ(S_OK, CMemSubPic::AlphaBltAnv12_P010(alpha, zero, uv, pitch,
            reinterpret_cast<BYTE*>(y16), reinterpret_cast<BYTE*>(uv16), pitch * 2, width, 2));
        ASSERT_EQ(S_OK, CMemSubPic::AlphaBltAnv12_Nv12(alpha, zero, uv, pitch,
            y8, uv8, pitch, width, 2));
        CMemSubPic::AlphaBltYv12Chroma(planar, pitch / 2, width, 1, v, alpha, pitch);
        EXPECT_EQ(32768, uv16[1]);
        EXPECT_EQ(65535, uv16[3]);
        EXPECT_EQ(128, uv8[1]);
        EXPECT_EQ(255, uv8[3]);
        EXPECT_EQ(128, planar[0]);
        EXPECT_EQ(255, planar[1]);
    }
}

namespace {
// Independent reference for left-sited 4:2:0 using rounded vertical and horizontal averages.
int ReferenceChroma(const BYTE* row, int x, int pitch)
{
    auto column = [&](int i) { return (row[i] + row[i + pitch] + 1) / 2; };
    const int sides = (column(x > 0 ? x - 1 : 0) + column(x + 1) + 1) / 2;
    return (column(x) + sides + 1) / 2;
}
}

TEST(AlphaBlendTest, ChromaSubsamplingHandlesNarrowAndInPlaceRows)
{
    constexpr int pitch = 64;
    for (int width : {2, 8, 14, 16, 18, 30, 32, 48, 62}) {
        alignas(16) BYTE u[4 * pitch] = {}, v[4 * pitch] = {};
        alignas(16) BYTE expected[2 * pitch] = {}, actual[2 * pitch] = {};
        for (int i = 0; i < 4 * pitch; ++i) {
            u[i] = static_cast<BYTE>(90 + 13 * i);
            v[i] = static_cast<BYTE>(240 - 7 * i);
        }
        for (int y : {0, pitch}) {
            for (int x = 0; x < width; x += 2) {
                expected[y + x] = static_cast<BYTE>(ReferenceChroma(u + 2 * y, x, pitch));
                expected[y + x + 1] = static_cast<BYTE>(ReferenceChroma(v + 2 * y, x, pitch));
            }
        }
        CMemSubPic::SubsampleAndInterlace(actual, u, v, 4, width, pitch);
        ASSERT_EQ(0, memcmp(actual, expected, sizeof(actual))) << width;
        for (auto* target : {u, v}) {
            BYTE saved[sizeof(u)];
            memcpy(saved, target, sizeof(saved));
            CMemSubPic::SubsampleAndInterlace(target, u, v, 4, width, pitch);
            for (int y : {0, pitch})
                ASSERT_EQ(0, memcmp(target + y, expected + y, width)) << width;
            memcpy(target, saved, sizeof(saved));
        }
    }
}

TEST(AlphaBlendTest, MatchesScalarAcrossWidthsAndStrides)
{
    std::mt19937 random(0x420);
    for (int pitch : {80, 82}) {
        for (int width = 2; width <= 64; width += 2) {
            for (int offset = 0; offset < 16; offset += 2) {
                SCOPED_TRACE(::testing::Message() << width << " px, pitch " << pitch << ", offset " << offset);
                alignas(16) BYTE alpha[4 * 82], src[4 * 82];
                alignas(16) std::array<BYTE, 6 * 82> dst;
                alignas(16) std::array<WORD, 6 * 82> high;
                for (int i = 0; i < 4 * pitch; ++i) {
                    alpha[i] = static_cast<BYTE>(random());
                    src[i] = static_cast<BYTE>(random() % (256 - alpha[i]));
                }
                for (auto& b : dst) b = static_cast<BYTE>(random());
                for (auto& b : high) b = static_cast<WORD>(random());
                const auto a = alpha + offset;
                const auto s = src + offset;
                auto ref = dst;
                for (int y = 0; y < 2; ++y) {
                    for (int x = 0; x < width; x += 2) {
                        const int ia = ReferenceChroma(a + 2 * y * pitch, x, pitch);
                        const int v = ReferenceChroma(s + 2 * y * pitch, x, pitch);
                        auto& pixel = ref[(offset + y * pitch + x) / 2];
                        if (ia != 255) pixel = static_cast<BYTE>((std::min)(255, pixel * ia / 256 + v));
                    }
                }
                CMemSubPic::AlphaBltYv12Chroma(dst.data() + offset / 2, pitch / 2, width, 2, s, a, pitch);
                ASSERT_EQ(ref, dst);

                auto highRef = high;
                for (int y = 0; y < 6; ++y) {
                    for (int x = 0; x < width; ++x) {
                        const int i = (y < 4 ? y : y - 4) * pitch + x;
                        const int ia = y < 4 ? a[i] : ReferenceChroma(a + 2 * (y - 4) * pitch, x & ~1, pitch);
                        if (ia == 255) continue;
                        auto& b = ref[offset + y * pitch + x];
                        auto& word = highRef[offset / 2 + y * pitch + x];
                        b = static_cast<BYTE>((std::min)(255, b * ia / 256 + s[i]));
                        word = static_cast<WORD>((std::min)(65535, word * ia / 256 + s[i] * 256));
                    }
                }
                CMemSubPic::AlphaBltAnv12_Nv12(a, s, s, pitch, dst.data() + offset,
                    dst.data() + 4 * pitch + offset, pitch, width, 4);
                ASSERT_EQ(ref, dst);
                BYTE* d = reinterpret_cast<BYTE*>(high.data()) + offset;
                CMemSubPic::AlphaBltAnv12_P010(a, s, s, pitch, d, d + 8 * pitch, 2 * pitch, width, 4);
                ASSERT_EQ(highRef, high);
            }
        }
    }
}

TEST(AlphaBlendTest, Yuy2RetainsOddAlphaPrecision)
{
    const BYTE src[] = {64, 60, 0, 127, 64, 60, 0, 127};
    BYTE dst[] = {235, 128, 235, 128};
    CMemSubPic::AlphaBlt_YUY2(2, 1, dst, sizeof(dst), src, sizeof(src));
    const BYTE expected[] = {176, 127, 176, 127};
    EXPECT_EQ(0, memcmp(expected, dst, sizeof(dst)));
}

TEST(AlphaBlendTest, Yuy2PreservesTransparentLumaBesideOpaquePixel)
{
    const BYTE src[] = {32, 0, 0, 255, 48, 60, 0, 0};
    BYTE dst[] = {235, 128, 235, 128};
    CMemSubPic::AlphaBlt_YUY2(2, 1, dst, sizeof(dst), src, sizeof(src));
    EXPECT_EQ(235, dst[0]);
    EXPECT_EQ(60, dst[2]);
}

TEST(AlphaBlendTest, Yuy2MatchesScalarAcrossPairsBlocksAndTails)
{
    std::mt19937 random(0x422);
    constexpr int width = 40;
    for (int w = 2; w <= width; w += 2) {
        for (int offset = 0; offset < 16; offset += 2) {
            alignas(16) BYTE src[4 * width + 16];
            alignas(16) std::array<BYTE, 2 * width + 16> dst;
            for (auto& value : src) value = static_cast<BYTE>(random());
            for (auto& value : dst) value = static_cast<BYTE>(random());
            auto expected = dst;
            const BYTE* s = src + offset;
            for (int x = 0; x < w; x += 2, s += 8) {
                const int a = ((x ? s[-1] : s[3]) + 2 * s[3] + s[7]) / 4;
                const int alpha[] = {s[3], a, s[7], a};
                const int component[] = {s[1], s[0], s[5], s[4]};
                for (int i = 0; i < 4; ++i) {
                    auto& pixel = expected[offset + 2 * x + i];
                    if (alpha[i] != 255)
                        pixel = static_cast<BYTE>((std::min)(255, pixel * alpha[i] / 256 + component[i]));
                }
            }
            CMemSubPic::AlphaBlt_YUY2(w, 1, dst.data() + offset, 2 * width, src + offset, 4 * width);
            ASSERT_EQ(expected, dst) << "width " << w << ", offset " << offset;
        }
    }
}

TEST(AlphaBlendTest, ClipsAlignedYuy2BitmapToOddHeightInBothOrientations)
{
    const CRect video(0, 0, 2, 3);
    const XySubRenderFrameConfig config(XY_CS_AUYV, video, video);
    CComPtr<XySubRenderFrame> frame = new XySubRenderFrame(config, 1);
    auto bitmap = std::make_shared<XyBitmap>(CRect(0, 2, 2, 4), XY_CS_AUYV);
    for (int y = 0; y < 2; ++y) {
        const DWORD pair[] = {0x0080eb80, 0x0080eb80};
        memcpy(bitmap->plans[0] + y * bitmap->pitch, pair, sizeof(pair));
    }
    frame->AddBitmap(bitmap);
    SimpleSubpic subpic(frame, MSP_YUY2);
    for (int height : {3, -3}) {
        std::array<BYTE, 20> data;
        data.fill(0xcc);
        SubPicDesc dst;
        dst.type = MSP_YUY2;
        dst.w = 2;
        dst.h = height;
        dst.bpp = 16;
        dst.pitch = 4;
        dst.bits = data.data() + 4;
        ASSERT_EQ(S_OK, subpic.AlphaBlt(&dst));
        const int row_start = height > 0 ? 12 : 4;
        for (int i = 0; i < data.size(); ++i) {
            BYTE expected = 0xcc;
            if (i >= row_start && i < row_start + 4) expected = i % 2 ? 128 : 235;
            EXPECT_EQ(expected, data[i]) << "height " << height << ", byte " << i;
        }
    }
}

TEST(AlphaBlendTest, PreparedAyuvBitmapBlendsIntoNativeY416)
{
    const CRect video(0, 0, 2, 1);
    const XySubRenderFrameConfig config(XY_CS_AYUV, video, video);
    CComPtr<XySubRenderFrame> frame = new XySubRenderFrame(config, 1);
    auto bitmap = std::make_shared<XyBitmap>(video, XY_CS_AYUV);
    const BYTE ayuv[] = {8, 16, 32, 128, 0, 0, 0, 255};
    memcpy(bitmap->plans[0], ayuv, sizeof(ayuv));
    frame->AddBitmap(bitmap);
    SimpleSubpic subpic(frame, MSP_Y416);
    ASSERT_EQ(S_OK, subpic.GetConversionResult());
    const std::array<WORD, 8> initial = {302, 202, 102, 456, 1, 2, 3, 4};
    const std::array<WORD, 8> expected = {4247, 8293, 2099, 456, 1, 2, 3, 4};
    for (int i = 0; i < 2; ++i) {
        auto pixels = initial;
        SubPicDesc dst;
        dst.type = MSP_Y416;
        dst.w = 2;
        dst.h = 1;
        dst.pitch = sizeof(pixels);
        dst.bits = reinterpret_cast<BYTE*>(pixels.data());
        ASSERT_EQ(S_OK, subpic.AlphaBlt(&dst));
        EXPECT_EQ(expected, pixels);
    }
}
