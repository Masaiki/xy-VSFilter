#include "stdafx.h"
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "xy_malloc.h"
#include "xy_bitmap.h"
#include "libass_compositor.h"
#include "subtitle_blend.h"

namespace
{
    const char kBitmapTestAss[] =
        "[Script Info]\n"
        "ScriptType: v4.00+\n"
        "PlayResX: 640\n"
        "PlayResY: 360\n"
        "ScaledBorderAndShadow: yes\n"
        "\n"
        "[V4+ Styles]\n"
        "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
        "Style: Default,Arial,32,&H001122EE,&H000000FF,&H00EE4411,&H00000000,0,0,0,0,100,100,0,0,1,4,0,7,0,0,0,1\n"
        "\n"
        "[Events]\n"
        "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
        // One outlined vector shape. Its outline and fill overlap and are separate ASS_Image nodes.
        "Dialogue: 0,0:00:00.00,0:00:01.00,Default,,0,0,0,,{\\p1\\pos(80,60)\\bord6\\shad0}m 0 0 l 120 0 120 60 0 60{\\p0}\n"
        // More raw tiles than the limit, all in one overlap-connected component.
        "Dialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,{\\p1\\pos(80,60)\\bord2\\shad0}m 0 0 l 80 0 80 40 0 40{\\p0}\n"
        "Dialogue: 1,0:00:01.00,0:00:02.00,Default,,0,0,0,,{\\p1\\pos(100,70)\\bord2\\shad0}m 0 0 l 80 0 80 40 0 40{\\p0}\n"
        "Dialogue: 2,0:00:01.00,0:00:02.00,Default,,0,0,0,,{\\p1\\pos(120,80)\\bord2\\shad0}m 0 0 l 80 0 80 40 0 40{\\p0}\n"
        "Dialogue: 3,0:00:01.00,0:00:02.00,Default,,0,0,0,,{\\p1\\pos(140,90)\\bord2\\shad0}m 0 0 l 80 0 80 40 0 40{\\p0}\n"
        "Dialogue: 4,0:00:01.00,0:00:02.00,Default,,0,0,0,,{\\p1\\pos(160,100)\\bord2\\shad0}m 0 0 l 80 0 80 40 0 40{\\p0}\n"
        "Dialogue: 5,0:00:01.00,0:00:02.00,Default,,0,0,0,,{\\p1\\pos(180,110)\\bord2\\shad0}m 0 0 l 80 0 80 40 0 40{\\p0}\n"
        // Overlapping tiles with origins of different parity. Their individually padded rectangles
        // are even-sized, but their component bounding box is odd-sized before normalization.
        "Dialogue: 0,0:00:03.00,0:00:04.00,Default,,0,0,0,,{\\p1\\pos(80,60)\\bord0\\shad0}m 0 0 l 35 0 35 25 0 25{\\p0}\n"
        "Dialogue: 1,0:00:03.00,0:00:04.00,Default,,0,0,0,,{\\p1\\pos(81,61)\\bord0\\shad0}m 0 0 l 35 0 35 25 0 25{\\p0}\n"
        // Eight disconnected components, forcing the second-stage merge when the limit is four.
        "Dialogue: 0,0:00:02.00,0:00:03.00,Default,,0,0,0,,{\\p1\\pos(20,30)\\bord0\\shad0}m 0 0 l 35 0 35 25 0 25{\\p0}\n"
        "Dialogue: 1,0:00:02.00,0:00:03.00,Default,,0,0,0,,{\\p1\\pos(100,30)\\bord0\\shad0}m 0 0 l 35 0 35 25 0 25{\\p0}\n"
        "Dialogue: 2,0:00:02.00,0:00:03.00,Default,,0,0,0,,{\\p1\\pos(180,30)\\bord0\\shad0}m 0 0 l 35 0 35 25 0 25{\\p0}\n"
        "Dialogue: 3,0:00:02.00,0:00:03.00,Default,,0,0,0,,{\\p1\\pos(260,30)\\bord0\\shad0}m 0 0 l 35 0 35 25 0 25{\\p0}\n"
        "Dialogue: 4,0:00:02.00,0:00:03.00,Default,,0,0,0,,{\\p1\\pos(20,130)\\bord0\\shad0}m 0 0 l 35 0 35 25 0 25{\\p0}\n"
        "Dialogue: 5,0:00:02.00,0:00:03.00,Default,,0,0,0,,{\\p1\\pos(100,130)\\bord0\\shad0}m 0 0 l 35 0 35 25 0 25{\\p0}\n"
        "Dialogue: 6,0:00:02.00,0:00:03.00,Default,,0,0,0,,{\\p1\\pos(180,130)\\bord0\\shad0}m 0 0 l 35 0 35 25 0 25{\\p0}\n"
        "Dialogue: 7,0:00:02.00,0:00:03.00,Default,,0,0,0,,{\\p1\\pos(260,130)\\bord0\\shad0}m 0 0 l 35 0 35 25 0 25{\\p0}\n"
        // Single tiles that exercise final single-bitmap rectangle normalization.
        "Dialogue: 0,0:00:04.00,0:00:05.00,Default,,0,0,0,,{\\p1\\pos(81,61)\\bord0\\shad0}m 0 0 l 35 0 35 25 0 25{\\p0}\n"
        "Dialogue: 1,0:00:04.00,0:00:05.00,Default,,0,0,0,,{\\p1\\pos(82,62)\\bord0\\shad0}m 0 0 l 35 0 35 25 0 25{\\p0}\n"
        "Dialogue: 0,0:00:05.00,0:00:06.00,Default,,0,0,0,,{\\p1\\pos(80,60)\\bord0\\shad0}m 0 0 l 36 0 36 26 0 26{\\p0}\n";

    const RECT kFrameRect = { 0, 0, 640, 360 };
    const SIZE kFrameSize = { 640, 360 };
    const double kFps = 25.0;

    struct FormatCase
    {
        int spd_type;
        XyColorSpace color_space;
        const char *name;
    };

    const FormatCase kFormats[] = {
        { MSP_RGBA,       XY_CS_ARGB,       "ARGB" },
        { MSP_RGBA_F,     XY_CS_ARGB_F,     "ARGB_F" },
        { MSP_AYUV_PLANAR,XY_CS_AYUV_PLANAR,"AYUV_PLANAR" },
        { MSP_AYUV,       XY_CS_AYUV,       "AYUV" },
        { MSP_XY_AUYV,    XY_CS_AUYV,       "AUYV" },
    };

    class LibassBitmapTest : public testing::Test
    {
    protected:
        CCritSec lock_;
        CComPtr<CRenderedTextSubtitle> subtitle_;

        void SetUp() override
        {
            subtitle_ = DEBUG_NEW CRenderedTextSubtitle(&lock_);
            ASSERT_TRUE(subtitle_ != NULL);

            std::vector<BYTE> script(kBitmapTestAss, kBitmapTestAss + strlen(kBitmapTestAss));
            ASSERT_TRUE(subtitle_->Open(script.data(), static_cast<int>(script.size()),
                                        DEFAULT_CHARSET, _T("CSRI memory subtitles")));
            ASSERT_TRUE(subtitle_->m_ass_context.m_assloaded);
            subtitle_->m_render_backend = SUBTITLE_RENDER_BACKEND_LIBASS;
        }

        int CountRawImages(REFERENCE_TIME time)
        {
            ass_set_storage_size(subtitle_->m_ass_context.m_renderer.get(), kFrameSize.cx, kFrameSize.cy);
            ass_set_frame_size(subtitle_->m_ass_context.m_renderer.get(), kFrameSize.cx, kFrameSize.cy);
            ASS_Image *images = subtitle_->m_ass_context.RenderImages(time / 10000);
            int count = 0;
            for (ASS_Image *image = images; image; image = image->next)
                ++count;
            return count;
        }

        RECT RawBoundingRect(REFERENCE_TIME time)
        {
            ass_set_storage_size(subtitle_->m_ass_context.m_renderer.get(), kFrameSize.cx, kFrameSize.cy);
            ass_set_frame_size(subtitle_->m_ass_context.m_renderer.get(), kFrameSize.cx, kFrameSize.cy);
            ASS_Image *images = subtitle_->m_ass_context.RenderImages(time / 10000);
            if (!images) {
                ADD_FAILURE() << "libass returned no images";
                return RECT{};
            }

            RECT bounds = { images->dst_x, images->dst_y,
                            images->dst_x + images->w, images->dst_y + images->h };
            for (ASS_Image *image = images->next; image; image = image->next) {
                bounds.left = min(bounds.left, image->dst_x);
                bounds.top = min(bounds.top, image->dst_y);
                bounds.right = max(bounds.right, image->dst_x + image->w);
                bounds.bottom = max(bounds.bottom, image->dst_y + image->h);
            }
            return bounds;
        }

        CComPtr<IXySubRenderFrame> Render(REFERENCE_TIME time, int spd_type, int max_bitmap_count)
        {
            EXPECT_HRESULT_SUCCEEDED(subtitle_->SetMaxBitmapCount(max_bitmap_count));
            CComPtr<IXySubRenderFrame> frame;
            EXPECT_HRESULT_SUCCEEDED(subtitle_->RenderEx(&frame, spd_type, kFrameRect, kFrameRect,
                                                         kFrameSize, time, kFps));
            EXPECT_TRUE(frame != NULL);
            return frame;
        }

        void ExpectColorSpace(IXySubRenderFrame *frame, XyColorSpace expected)
        {
            int actual = -1;
            EXPECT_HRESULT_SUCCEEDED(frame->GetXyColorSpace(&actual));
            EXPECT_EQ(static_cast<int>(expected), actual);
        }
    };

    int BitmapCount(IXySubRenderFrame *frame)
    {
        int count = -1;
        EXPECT_HRESULT_SUCCEEDED(frame->GetBitmapCount(&count));
        return count;
    }

    struct Canvas
    {
        int width;
        int height;
        bool planar;
        std::vector<BYTE> bytes;
    };

    Canvas FlattenFrame(IXySubRenderFrame *frame)
    {
        int color_space_value = -1;
        EXPECT_HRESULT_SUCCEEDED(frame->GetXyColorSpace(&color_space_value));
        const XyColorSpace color_space = static_cast<XyColorSpace>(color_space_value);
        const bool planar = color_space == XY_CS_AYUV_PLANAR;

        const int count = BitmapCount(frame);

        RECT output = {};
        EXPECT_HRESULT_SUCCEEDED(frame->GetOutputRect(&output));
        const int width = output.right - output.left, height = output.bottom - output.top;
        Canvas canvas = { width, height, planar,
                          std::vector<BYTE>(static_cast<size_t>(width) * height * 4, 0) };
        if (color_space != XY_CS_ARGB_F) {
            if (planar) {
                std::fill(canvas.bytes.begin(), canvas.bytes.begin() +
                          static_cast<size_t>(canvas.width) * canvas.height, 0xFF);
            } else {
                for (size_t i = 3; i < canvas.bytes.size(); i += 4)
                    canvas.bytes[i] = 0xFF;
            }
        }

        for (int i = 0; i < count; ++i) {
            POINT position = {};
            SIZE size = {};
            LPCVOID pixels = NULL;
            int pitch = 0;
            EXPECT_HRESULT_SUCCEEDED(frame->GetBitmap(i, NULL, &position, &size, &pixels, &pitch));
            if (!pixels) {
                ADD_FAILURE() << "Bitmap " << i << " has no pixel buffer";
                return canvas;
            }

            if (planar) {
                XyPlannerFormatExtra extra = {};
                EXPECT_HRESULT_SUCCEEDED(frame->GetBitmapExtra(i, &extra));
                const BYTE *planes[] = {
                    static_cast<const BYTE *>(extra.plans[0]),
                    static_cast<const BYTE *>(extra.plans[1]),
                    static_cast<const BYTE *>(extra.plans[2]),
                    static_cast<const BYTE *>(extra.plans[3])
                };
                for (int y = 0; y < size.cy; ++y) {
                    for (int x = 0; x < size.cx; ++x) {
                        if (planes[0][y * pitch + x] == 0xFF)
                            continue;
                        const size_t output = static_cast<size_t>(position.y + y) * canvas.width + position.x + x;
                        for (int plane = 0; plane < 4; ++plane)
                            canvas.bytes[static_cast<size_t>(plane) * canvas.width * canvas.height + output] =
                                planes[plane][y * pitch + x];
                    }
                }
            } else {
                const BYTE *source = static_cast<const BYTE *>(pixels);
                const BYTE transparent_alpha = color_space == XY_CS_ARGB_F ? 0x00 : 0xFF;
                for (int y = 0; y < size.cy; ++y) {
                    for (int x = 0; x < size.cx; ++x) {
                        const BYTE *pixel = source + y * pitch + x * 4;
                        if (pixel[3] == transparent_alpha)
                            continue;
                        BYTE *output = canvas.bytes.data() +
                            (static_cast<size_t>(position.y + y) * canvas.width + position.x + x) * 4;
                        memcpy(output, pixel, 4);
                    }
                }
            }
        }
        return canvas;
    }

    Canvas CompositeReference(ASS_Image *images, XyColorSpace color_space)
    {
        const bool planar = color_space == XY_CS_AYUV_PLANAR;
        Canvas canvas = { kFrameSize.cx, kFrameSize.cy, planar,
                          std::vector<BYTE>(static_cast<size_t>(kFrameSize.cx) * kFrameSize.cy * 4, 0) };
        const size_t plane_size = static_cast<size_t>(canvas.width) * canvas.height;

        if (planar) {
            std::fill(canvas.bytes.begin(), canvas.bytes.begin() + plane_size, 0xFF);
        } else if (color_space != XY_CS_ARGB_F) {
            for (size_t i = 3; i < canvas.bytes.size(); i += 4)
                canvas.bytes[i] = 0xFF;
        }

        const XySubRenderFrameConfig config(color_space, kFrameRect, kFrameRect);
        for (ASS_Image *image = images; image; image = image->next) {
            const DWORD argb = (image->color << 24) ^ (image->color >> 8) ^ 0xFF000000;
            const DWORD color = config.TransColor(argb);
            const BYTE color_a = static_cast<BYTE>(color >> 24);

            for (int y = 0; y < image->h; ++y) {
                for (int x = 0; x < image->w; ++x) {
                    const int output_x = image->dst_x + x;
                    const int output_y = image->dst_y + y;
                    if (output_x < 0 || output_x >= canvas.width ||
                        output_y < 0 || output_y >= canvas.height)
                        continue;

                    const BYTE coverage = image->bitmap[y * image->stride + x];
                    const size_t output =
                        static_cast<size_t>(output_y) * canvas.width + output_x;

                    // Independent integer reference, irrespective of SIMD block boundaries.
                    const unsigned alpha = (coverage * color_a + 127) / 255;
                    auto over = [alpha](BYTE& dst, unsigned src) {
                        dst = static_cast<BYTE>((src * alpha + dst * (255 - alpha) + 127) / 255);
                    };
                    if (planar) {
                        over(canvas.bytes[output], 0);
                        over(canvas.bytes[plane_size + output], (color >> 16) & 255);
                        over(canvas.bytes[2 * plane_size + output], (color >> 8) & 255);
                        over(canvas.bytes[3 * plane_size + output], color & 255);
                    } else {
                        BYTE* dst = canvas.bytes.data() + output * 4;
                        for (int c = 0; c < 3; ++c)
                            over(dst[c], (color >> (8 * c)) & 255);
                        over(dst[3], color_space == XY_CS_ARGB_F ? 255 : 0);
                    }
                }
            }
        }
        return canvas;
    }

    void ExpectPixelEquivalent(IXySubRenderFrame *expected, IXySubRenderFrame *actual,
                               const char *format_name)
    {
        SCOPED_TRACE(format_name);
        const Canvas expected_canvas = FlattenFrame(expected);
        const Canvas actual_canvas = FlattenFrame(actual);
        EXPECT_EQ(expected_canvas.planar, actual_canvas.planar);
        EXPECT_EQ(expected_canvas.bytes, actual_canvas.bytes);
    }
}

TEST(SubtitleBlendTest, CoverageAndOpacityMatchAcrossLayoutsAndTails)
{
    // Repeat all coverage values in the vector loop and rotate the tail through them.
    const int width = 259;
    BYTE mask[width], packed[4 * width], normal[4 * width];
    BYTE a[width], y[width], u[width], v[width];
    for (int opacity = 0; opacity < 256; ++opacity) {
        for (int x = 0; x < width; ++x) {
            mask[x] = static_cast<BYTE>(x + opacity);
            packed[4*x] = normal[4*x] = v[x] = 17;
            packed[4*x+1] = normal[4*x+1] = u[x] = 39;
            packed[4*x+2] = normal[4*x+2] = y[x] = 103;
            packed[4*x+3] = a[x] = 113;
            normal[4*x+3] = 142;
        }
        const DWORD color = 0x00fb8000;
        const BYTE scale = static_cast<BYTE>(opacity);
        SubtitleBlend::PackedRow(packed, mask, width, color, scale);
        SubtitleBlend::PackedRow(normal, mask, width, color, scale, true);
        SubtitleBlend::PlanarRow(a, y, u, v, mask, width, color, scale);
        for (int x = 0; x < width; ++x) {
            const int alpha = (mask[x] * opacity + 127) / 255;
            auto expected = [alpha](int dst, int src) {
                return (dst * (255 - alpha) + src * alpha + 127) / 255;
            };
            ASSERT_EQ(expected(17, 0), v[x]);
            ASSERT_EQ(expected(39, 128), u[x]);
            ASSERT_EQ(expected(103, 251), y[x]);
            ASSERT_EQ(expected(113, 0), a[x]);
            const BYTE planar[] = {v[x], u[x], y[x], a[x]};
            ASSERT_EQ(0, memcmp(packed + 4*x, planar, 4));
            ASSERT_EQ(0, memcmp(normal + 4*x, planar, 3));
            ASSERT_EQ(255 - a[x], normal[4*x+3]);
        }
    }
}

TEST(SubtitleBlendTest, SolidFillMatchesFullCoverageOnUnalignedSpans)
{
    const int width = 19;
    BYTE mask[width];
    memset(mask, 255, sizeof(mask));
    for (BYTE opacity : {0, 1, 127, 128, 254, 255}) {
        BYTE solid[4 * width + 2], masked[sizeof(solid)];
        memset(solid, 73, sizeof(solid));
        memset(masked, 73, sizeof(masked));
        SubtitleBlend::PackedRow(solid + 1, nullptr, width, 0x1532fe, opacity);
        SubtitleBlend::PackedRow(masked + 1, mask, width, 0x1532fe, opacity);
        EXPECT_EQ(0, memcmp(solid, masked, sizeof(solid)));
        EXPECT_EQ(73, solid[0]);
        EXPECT_EQ(73, solid[sizeof(solid) - 1]);
        auto planar = [&](BYTE* dst, const BYTE* coverage) {
            SubtitleBlend::PlanarRow(dst, dst + width, dst + 2 * width, dst + 3 * width,
                                     coverage, width, 0x1532fe, opacity);
        };
        planar(solid + 1, nullptr);
        planar(masked + 1, mask);
        EXPECT_EQ(0, memcmp(solid, masked, sizeof(solid)));
        EXPECT_EQ(73, solid[sizeof(solid) - 1]);
    }
}

TEST(SubtitleBlendTest, BitmapSubtitleFillPreservesTransparentPixelsAndUsesInvertedAlpha)
{
    // PGS/DVB draw straight colors into inverted-alpha, premultiplied surfaces.
    // Include both a full vector and the last pixel of the span.
    const int width = 17;
    for (bool planar : {false, true}) {
        BYTE pixels[4 * width] = {};
        SubPicDesc target = {};
        target.type = planar ? MSP_AYUV_PLANAR : MSP_RGBA;
        target.bits = pixels;
        target.w = width;
        target.h = 1;
        target.pitch = planar ? width : width * 4;
        auto channel = [&](int x, int c) -> BYTE& {
            return pixels[planar ? c * width + x : 4 * x + 3 - c];
        };
        for (int x = 0; x < width; ++x) channel(x, 0) = 255;
        auto expect = [&](BYTE a, BYTE r, BYTE g, BYTE b) {
            for (int x = 0; x < width; ++x) {
                EXPECT_EQ(a, channel(x, 0));
                EXPECT_EQ(r, channel(x, 1));
                EXPECT_EQ(g, channel(x, 2));
                EXPECT_EQ(b, channel(x, 3));
            }
        };
        Rasterizer::FillSolidRect(target, 0, 0, width, 1, 0x80ff8000);
        expect(127, 128, 64, 0);
        Rasterizer::FillSolidRect(target, 0, 0, width, 1, 0x00ffffff);
        expect(127, 128, 64, 0);
        Rasterizer::FillSolidRect(target, 0, 0, width, 1, 0x800000ff);
        expect(63, 64, 32, 128);
        Rasterizer::FillSolidRect(target, 0, 0, width, 1, 0xff123456);
        expect(0, 0x12, 0x34, 0x56);
    }
}

TEST(SubtitleBlendTest, KaraokeOpacitySwitchKeepsVectorClipInPlace)
{
    SharedPtrOverlay overlay(new Overlay());
    overlay->mOverlayWidth = overlay->mOverlayPitch = 64;
    overlay->mOverlayHeight = 2;
    overlay->mBody.reset(new BYTE[128], std::default_delete<BYTE[]>());
    memset(overlay->mBody.get(), 64, 128);

    GrayImage2 mask;
    mask.left_top = CPoint(4, 0);
    mask.size = CSize(52, 2);
    mask.pitch = 56;
    mask.data.reset(new BYTE[112](), std::default_delete<BYTE[]>());
    for (int y = 0; y < 2; ++y)
        for (int x = 4; x < 56; ++x)
            mask.data.get()[y * mask.pitch + x - 4] = (x < 16 || x >= 40 + y) ? 64 : 0;

    // The split may precede the visible tile, cross its gap, or lie past it.
    for (DWORD split : {0, 6, 16, 24, 42, 60}) {
        const DWORD colors[] = {0xffff0000, 0, 0x7f00ff00, split, 0, 0x00ffffff};
        const CRect clip(8, 0, 55, 2);
        CRect dirty;
        auto alpha = Rasterizer::CompositeAlphaMask(overlay, clip, &mask, 0, 0, colors, true, false, &dirty);
        ASSERT_TRUE(alpha);
        ASSERT_TRUE(dirty == clip);
        for (int y = 0; y < 2; ++y) {
            for (int x = clip.left; x < clip.right; ++x) {
                const int expected = (x < 16 || x >= 40 + y) ? (x < split ? 255 : 127) : 0;
                ASSERT_EQ(expected, alpha.get()[y * overlay->mOverlayPitch + x])
                    << "split=" << split << " x=" << x << " y=" << y;
            }
        }
    }
}

TEST(SubtitleBlendTest, ClippedKaraokeUsesOverlayCoordinatesForBothLayouts)
{
    SharedPtrOverlay overlay(new Overlay());
    overlay->mOverlayWidth = overlay->mOverlayPitch = 48;
    overlay->mOverlayHeight = 1;
    BYTE mask[48];
    for (int x = 0; x < 48; ++x)
        mask[x] = static_cast<BYTE>(x * 5);
    const DWORD colors[] = {0xffff0000, 0, 0xff0000ff, 20, 0, 0x00ffffff};
    for (int left : {3, 22}) {
        const CRect clip(left, 0, 43, 1);
        for (auto space : {XY_CS_ARGB, XY_CS_AYUV_PLANAR}) {
            XyBitmap bitmap(clip, space);
            Rasterizer::Draw(&bitmap, overlay, clip, mask, 0, 0, colors, true, false);
            for (int x = left; x < clip.right; ++x) {
                const int i = x - left;
                const BYTE alpha = mask[x];
                const BYTE expected[] = {static_cast<BYTE>(255 - alpha),
                    static_cast<BYTE>(x < 20 ? alpha : 0), 0, static_cast<BYTE>(x >= 20 ? alpha : 0)};
                for (int c = 0; c < 4; ++c) {
                    const BYTE actual = space == XY_CS_ARGB
                        ? bitmap.plans[0][4*i + 3-c] : bitmap.plans[c][i];
                    ASSERT_EQ(expected[c], actual) << "left=" << left << " x=" << x << " channel=" << c;
                }
            }
        }
    }
}

TEST_F(LibassBitmapTest, CanvasesReleaseOversizedBuffersAfterDenseScene)
{
    const CRect full(0, 0, 3840, 2160);
    const XySubRenderFrameConfig cfg(XY_CS_ARGB, full, full);
    BYTE mask[4] = {255, 255, 255, 255};
    ASS_Image first = {};
    first.w = first.h = first.stride = 2;
    first.bitmap = mask;
    ASS_Image last = first;
    first.next = &last;
    LibassCompositor compositor;
    auto render = [&](int w, int h) {
        last.dst_x = w - 2;
        last.dst_y = h - 2;
        CComPtr<IXySubRenderFrame> frame = compositor.Composite(&first, cfg, 1);
        EXPECT_EQ(1, BitmapCount(frame));
    };

    const size_t before = g_xy_malloc_used_size.load();
    for (int i = 0; i < 2; ++i) render(3840, 2160);
    const size_t peak = g_xy_malloc_used_size.load() - before;
    for (int i = 0; i < 2; ++i) render(640, 64);
    const size_t retained = g_xy_malloc_used_size.load() - before;
    EXPECT_GE(peak, 2u * 3840 * 2160 * 4);
    EXPECT_EQ(2u * 640 * 64 * 4, retained) << "Peak allocation was " << peak;
}

TEST_F(LibassBitmapTest, ReusedCanvasClearsTransparentSimdAndScalarPixels)
{
    for (auto space : {XY_CS_ARGB, XY_CS_ARGB_F}) {
        const XySubRenderFrameConfig cfg(space, kFrameRect, kFrameRect);
        LibassCompositor compositor;
        BYTE coverage[44];
        ASS_Image tile = {};
        tile.bitmap = coverage;
        tile.w = tile.stride = 22; // 16 + 4 + 2
        tile.h = 2;
        tile.color = 0x95642140;
        for (int i = 0; i < 3; ++i) {
            memset(coverage, i == 2 ? 0 : 255, sizeof(coverage));
            coverage[23] = 128;
            CComPtr<IXySubRenderFrame> frame = compositor.Composite(&tile, cfg, 8);
            LibassCompositor cold;
            CComPtr<IXySubRenderFrame> cleared = cold.Composite(&tile, cfg, 1);
            ExpectPixelEquivalent(cleared, frame, "packed");
        }
    }
}

TEST_F(LibassBitmapTest, ReusedCanvasesPreserveHeldFramesAndClearOldPixels)
{
    for (const auto& format : kFormats) {
        SCOPED_TRACE(format.name);
        for (int limit : { 1, 8 }) {
            auto held = Render(5000000, format.spd_type, limit);
            const Canvas original = FlattenFrame(held);
            Render(15000000, format.spd_type, limit);
            Render(25000000, format.spd_type, limit);
            EXPECT_EQ(original.bytes, FlattenFrame(held).bytes);
            auto next = Render(35000000, format.spd_type, limit);
            auto images = subtitle_->m_ass_context.RenderImages(3500);
            EXPECT_EQ(CompositeReference(images, format.color_space).bytes, FlattenFrame(next).bytes);
        }
    }
}

TEST_F(LibassBitmapTest, RawImageChangeInvalidatesPreviouslyCompositedFrame)
{
    auto held = Render(25000000, MSP_RGBA, 16);
    ASSERT_TRUE(held != nullptr);
    ASSERT_GT(BitmapCount(held), 1);
    const auto original = FlattenFrame(held).bytes;

    // A raw image request also advances libass's internal change detector.
    ASSERT_TRUE(subtitle_->m_ass_context.RenderImages(7000) == nullptr);
    auto empty = Render(70000000, MSP_RGBA, 16);
    ASSERT_TRUE(empty != nullptr);
    EXPECT_EQ(0, BitmapCount(empty));
    EXPECT_EQ(original, FlattenFrame(held).bytes);
}

TEST_F(LibassBitmapTest, CachedOutputTracksFormatBitmapLimitAndRewind)
{
    auto request = [&](REFERENCE_TIME time, int format, int limit) {
        EXPECT_HRESULT_SUCCEEDED(subtitle_->SetMaxBitmapCount(limit));
        CComPtr<IXySubRenderFrame> frame;
        EXPECT_HRESULT_SUCCEEDED(subtitle_->RenderEx(&frame, format, kFrameRect, kFrameRect,
                                                     kFrameSize, time, kFps));
        return frame;
    };

    auto held = request(25000000, MSP_RGBA, 1);
    ASSERT_TRUE(held != NULL);
    EXPECT_EQ(1, BitmapCount(held));
    const auto original = FlattenFrame(held).bytes;
    auto split = request(25000000, MSP_RGBA, 16);
    ASSERT_TRUE(split != NULL);
    EXPECT_GT(BitmapCount(split), 1);
    EXPECT_EQ(original, FlattenFrame(split).bytes);
    auto flipped = request(25000000, MSP_RGBA_F, 16);
    ASSERT_TRUE(flipped != NULL);
    ExpectColorSpace(flipped, XY_CS_ARGB_F);
    EXPECT_EQ(BitmapCount(split), BitmapCount(flipped));
    auto empty = request(70000000, MSP_RGBA_F, 16);
    ASSERT_TRUE(empty != NULL);
    EXPECT_EQ(0, BitmapCount(empty));
    auto rewind = request(25000000, MSP_RGBA, 16);
    ASSERT_TRUE(rewind != NULL);
    EXPECT_EQ(original, FlattenFrame(rewind).bytes);
    EXPECT_EQ(original, FlattenFrame(held).bytes);
}

TEST_F(LibassBitmapTest, CompositeMatchesScalarReference)
{
    const REFERENCE_TIME time = 5000000;
    ASSERT_GT(CountRawImages(time), 1);

    for (const FormatCase &format : kFormats) {
        SCOPED_TRACE(format.name);
        CComPtr<IXySubRenderFrame> frame = Render(time, format.spd_type, 1);
        const Canvas actual = FlattenFrame(frame);

        ASS_Image *images = subtitle_->m_ass_context.RenderImages(time / 10000);
        ASSERT_TRUE(images != NULL);
        const Canvas expected = CompositeReference(images, format.color_space);

        EXPECT_EQ(expected.planar, actual.planar);
        EXPECT_EQ(expected.bytes, actual.bytes);
    }
}

TEST_F(LibassBitmapTest, OverlappingOutlineAndFillImagesAreCompositedExactly)
{
    const REFERENCE_TIME time = 5000000;
    ASSERT_GT(CountRawImages(time), 1);

    for (const FormatCase &format : kFormats) {
        SCOPED_TRACE(format.name);
        CComPtr<IXySubRenderFrame> original = Render(time, format.spd_type, 1);
        CComPtr<IXySubRenderFrame> split = Render(time, format.spd_type, 16);
        ExpectColorSpace(split, format.color_space);
        ASSERT_EQ(1, BitmapCount(original));
        ExpectPixelEquivalent(original, split, format.name);
    }
}

TEST_F(LibassBitmapTest, OverLimitTilesCollapseToFewerThanTheLimitByConnectivity)
{
    const REFERENCE_TIME time = 15000000;
    const int limit = 4;
    ASSERT_GT(CountRawImages(time), limit);

    for (const FormatCase &format : kFormats) {
        SCOPED_TRACE(format.name);
        CComPtr<IXySubRenderFrame> original = Render(time, format.spd_type, 1);
        CComPtr<IXySubRenderFrame> grouped = Render(time, format.spd_type, limit);
        ExpectColorSpace(grouped, format.color_space);
        EXPECT_LT(BitmapCount(grouped), limit);
        ExpectPixelEquivalent(original, grouped, format.name);
    }
}

TEST_F(LibassBitmapTest, OverLimitComponentsAreMergedDownToTheLimit)
{
    const REFERENCE_TIME time = 25000000;
    const int limit = 4;
    ASSERT_GT(CountRawImages(time), limit);

    for (const FormatCase &format : kFormats) {
        SCOPED_TRACE(format.name);
        CComPtr<IXySubRenderFrame> original = Render(time, format.spd_type, 1);
        CComPtr<IXySubRenderFrame> grouped = Render(time, format.spd_type, limit);
        ExpectColorSpace(grouped, format.color_space);
        EXPECT_EQ(limit, BitmapCount(grouped));
        ExpectPixelEquivalent(original, grouped, format.name);
    }
}

TEST_F(LibassBitmapTest, MergedComponentBitmapsHaveEvenDimensions)
{
    const REFERENCE_TIME time = 35000000;
    ASSERT_EQ(2, CountRawImages(time));

    for (const FormatCase &format : kFormats) {
        SCOPED_TRACE(format.name);
        CComPtr<IXySubRenderFrame> frame = Render(time, format.spd_type, 16);
        ASSERT_EQ(1, BitmapCount(frame));

        SIZE size = {};
        EXPECT_HRESULT_SUCCEEDED(frame->GetBitmap(0, NULL, NULL, &size, NULL, NULL));
        EXPECT_EQ(0, size.cx & 1);
        EXPECT_EQ(0, size.cy & 1);
    }
}

TEST_F(LibassBitmapTest, SingleBitmapNormalizesOddDimensions)
{
    const REFERENCE_TIME time = 45000000;
    ASSERT_EQ(2, CountRawImages(time));
    const RECT raw = RawBoundingRect(time);
    const LONG raw_width = raw.right - raw.left;
    const LONG raw_height = raw.bottom - raw.top;
    ASSERT_EQ(0, raw.left & 1);
    ASSERT_EQ(0, raw.top & 1);
    ASSERT_EQ(1, raw_width & 1);
    ASSERT_EQ(1, raw_height & 1);

    for (const FormatCase &format : kFormats) {
        SCOPED_TRACE(format.name);
        CComPtr<IXySubRenderFrame> frame = Render(time, format.spd_type, 1);
        ASSERT_EQ(1, BitmapCount(frame));

        POINT position = {};
        SIZE size = {};
        EXPECT_HRESULT_SUCCEEDED(frame->GetBitmap(0, NULL, &position, &size, NULL, NULL));
        EXPECT_EQ(raw.left, position.x);
        EXPECT_EQ(raw.top, position.y);
        EXPECT_EQ(raw_width + 1, size.cx);
        EXPECT_EQ(raw_height + 1, size.cy);
    }
}

TEST_F(LibassBitmapTest, SingleYuvBitmapNormalizesOddOffset)
{
    const REFERENCE_TIME time = 55000000;
    ASSERT_EQ(1, CountRawImages(time));
    const RECT raw = RawBoundingRect(time);
    const LONG raw_width = raw.right - raw.left;
    const LONG raw_height = raw.bottom - raw.top;
    ASSERT_EQ(1, raw.left & 1);
    ASSERT_EQ(1, raw.top & 1);
    ASSERT_EQ(0, raw_width & 1);
    ASSERT_EQ(0, raw_height & 1);

    for (const FormatCase &format : kFormats) {
        if (format.color_space == XY_CS_ARGB || format.color_space == XY_CS_ARGB_F)
            continue;

        SCOPED_TRACE(format.name);
        CComPtr<IXySubRenderFrame> frame = Render(time, format.spd_type, 1);
        ASSERT_EQ(1, BitmapCount(frame));

        POINT position = {};
        SIZE size = {};
        EXPECT_HRESULT_SUCCEEDED(frame->GetBitmap(0, NULL, &position, &size, NULL, NULL));
        EXPECT_EQ(raw.left - 1, position.x);
        EXPECT_EQ(raw.top - 1, position.y);
        EXPECT_EQ(raw_width + 2, size.cx);
        EXPECT_EQ(raw_height + 2, size.cy);
    }
}

TEST_F(LibassBitmapTest, EmbeddedSwitchRetainsCurrentAndFutureEventsUntilSeek)
{
    std::string header(kBitmapTestAss, strstr(kBitmapTestAss, "Dialogue:"));
    LibassRenderOptions options;
    options.use_embedded_fonts = false;
    subtitle_->SetLibassRenderOptions(options);
    subtitle_->OpenEmbeddedAss(&header[0], static_cast<int>(header.size()), false);
    subtitle_->ResetEmbeddedEvents();

    subtitle_->ReceiveAssPacket({"1,0,Default,,0,0,0,,{\\p1\\pos(20,30)}m 0 0 l 35 0 35 25 0 25",
                                 10000000, 30000000});
    subtitle_->ReceiveAssPacket({"2,0,Default,,0,0,0,,{\\p1\\pos(180,130)}m 0 0 l 35 0 35 25 0 25",
                                 40000000, 60000000});
    for (auto backend : {SUBTITLE_RENDER_BACKEND_LIBASS, SUBTITLE_RENDER_BACKEND_VSFILTER,
                         SUBTITLE_RENDER_BACKEND_LIBASS}) {
        subtitle_->SetRenderBackend(backend);
        ASSERT_EQ(backend, subtitle_->ActualRenderBackend());
        for (auto t : {15000000LL, 45000000LL}) {
            auto frame = Render(t, MSP_RGBA, 1);
            ASSERT_TRUE(frame != nullptr);
            EXPECT_EQ(1, BitmapCount(frame));
        }
    }
    subtitle_->ResetEmbeddedEvents();
    subtitle_->SetRenderBackend(SUBTITLE_RENDER_BACKEND_VSFILTER);
    EXPECT_TRUE(subtitle_->GetStartPosition(15000000, kFps) == nullptr);
    subtitle_->SetRenderBackend(SUBTITLE_RENDER_BACKEND_LIBASS);
    auto empty = Render(45000000, MSP_RGBA, 1);
    ASSERT_TRUE(empty != nullptr);
    EXPECT_EQ(0, BitmapCount(empty));
}

TEST_F(LibassBitmapTest, ReadOrderDoesNotDiscardEventsAcrossRebuildsAndPruning)
{
    std::string header(kBitmapTestAss, strstr(kBitmapTestAss, "Dialogue:"));
    LibassRenderOptions options;
    options.use_embedded_fonts = false;
    options.prune_delay = 0;
    subtitle_->SetLibassRenderOptions(options);
    subtitle_->OpenEmbeddedAss(&header[0], static_cast<int>(header.size()), false);
    auto& context = subtitle_->m_ass_context;

    // Legacy may split the two lines into separate bitmaps. Check the displayed
    // regions on the flattened canvas, independent of bitmap grouping.
    auto expectLines = [&](REFERENCE_TIME time, bool left, bool right) {
        auto frame = Render(time, MSP_RGBA, 1);
        ASSERT_TRUE(frame != nullptr);
        const auto canvas = FlattenFrame(frame);
        bool ink[2] = {};
        for (int y = 0; y < canvas.height; ++y)
            for (int x = 0; x < canvas.width; ++x)
                if (canvas.bytes[(y * canvas.width + x) * 4 + 3] != 255)
                    ink[x >= canvas.width / 2] = true;
        EXPECT_EQ(left, ink[0]);
        EXPECT_EQ(right, ink[1]);
    };
    const char longer[] = "{\\an7\\pos(360,60)}Longer";
    for (auto initial : {SUBTITLE_RENDER_BACKEND_LIBASS, SUBTITLE_RENDER_BACKEND_VSFILTER}) {
        SCOPED_TRACE(initial);
        subtitle_->ResetEmbeddedEvents();
        subtitle_->SetRenderBackend(initial);
        subtitle_->ReceiveAssPacket({"1,0,Default,,0,0,0,,{\\an7\\pos(40,60)}First", 10000000, 20000000});
        subtitle_->ReceiveAssPacket({CStringA("1,0,Default,,0,0,0,,") + longer, 10000000, 80000000});
        subtitle_->ReceiveAssPacket({"2,0,Default,,0,0,0,,Future", 100000000, 120000000});
        if (initial == SUBTITLE_RENDER_BACKEND_LIBASS) {
            ASSERT_EQ(3, context.m_track->n_events);
            EXPECT_STREQ(longer, context.m_track->events[1].Text);
        } else {
            EXPECT_FALSE(context.m_assloaded);
            ASSERT_TRUE(context.m_track == nullptr);
            const auto* segment = subtitle_->GetSegment(0);
            ASSERT_TRUE(segment != nullptr);
            EXPECT_EQ(2u, segment->subs.GetCount());
        }
        expectLines(15000000, true, true);

        // Only First has expired. Its sibling must stay visible throughout.
        expectLines(30000000, false, true);
        options.style_overrides = initial == SUBTITLE_RENDER_BACKEND_LIBASS ? L"FontSize=80" : L"FontSize=90";
        subtitle_->SetLibassRenderOptions(options);
        EXPECT_TRUE(context.m_options.style_overrides == options.style_overrides);
        for (auto backend : {SUBTITLE_RENDER_BACKEND_LIBASS, SUBTITLE_RENDER_BACKEND_VSFILTER,
                             SUBTITLE_RENDER_BACKEND_LIBASS}) {
            subtitle_->SetRenderBackend(backend);
            ASSERT_EQ(backend, subtitle_->ActualRenderBackend());
            expectLines(30000000, false, true);
            if (backend == SUBTITLE_RENDER_BACKEND_LIBASS) {
                ASSERT_EQ(2, context.m_track->n_events);
                EXPECT_STREQ(longer, context.m_track->events[0].Text);
                EXPECT_STREQ("Future", context.m_track->events[1].Text);
            }
        }
        subtitle_->ReceiveAssPacket({"1,0,Default,,0,0,0,,Reused", 40000000, 50000000});
        ASSERT_EQ(3, context.m_track->n_events);
        EXPECT_STREQ("Reused", context.m_track->events[2].Text);

        // During a gap Legacy providers skip RenderEx. Prune on the position query.
        subtitle_->SetRenderBackend(SUBTITLE_RENDER_BACKEND_VSFILTER);
        auto next = subtitle_->GetStartPosition(90000000, kFps);
        ASSERT_TRUE(next != nullptr);
        EXPECT_EQ(100000000LL, subtitle_->GetStart(next, kFps));
        subtitle_->SetRenderBackend(SUBTITLE_RENDER_BACKEND_LIBASS);
        ASSERT_EQ(1, context.m_track->n_events);
        EXPECT_STREQ("Future", context.m_track->events[0].Text);
        expectLines(30000000, false, false);
    }
}

TEST_F(LibassBitmapTest, DuplicatePacketsAndStyleEditsSurviveLazyLibassLoad)
{
    std::string header(kBitmapTestAss, strstr(kBitmapTestAss, "Dialogue:"));
    subtitle_->SetRenderBackend(SUBTITLE_RENDER_BACKEND_VSFILTER);
    subtitle_->OpenEmbeddedAss(&header[0], static_cast<int>(header.size()), false);
    subtitle_->ResetEmbeddedEvents();
    auto& context = subtitle_->m_ass_context;
    ASSERT_TRUE(subtitle_->HasAssSource());
    context.SetExtraStyleOverrides({"FontSize=73"});
    AssPacket packet{"0,0,Default,,0,0,0,,Two, copies", 10000000, 20000000};
    subtitle_->ReceiveAssPacket(packet);
    subtitle_->ReceiveAssPacket(packet);
    ASSERT_TRUE(context.m_track == nullptr);
    ASSERT_TRUE(subtitle_->GetSegment(0) != nullptr);
    EXPECT_EQ(2u, subtitle_->GetSegment(0)->subs.GetCount());
    for (int i = 0; i < 2; ++i) {
        subtitle_->SetRenderBackend(SUBTITLE_RENDER_BACKEND_LIBASS);
        ASSERT_TRUE(context.m_assloaded);
        ASSERT_EQ(2, context.m_track->n_events);
        EXPECT_EQ(73, context.m_track->styles[context.m_track->events[0].Style].FontSize);
        EXPECT_STREQ("Two, copies", context.m_track->events[1].Text);
        subtitle_->SetRenderBackend(SUBTITLE_RENDER_BACKEND_VSFILTER);
        ASSERT_TRUE(context.m_track == nullptr);
        ASSERT_TRUE(subtitle_->GetSegment(0) != nullptr);
        EXPECT_EQ(2u, subtitle_->GetSegment(0)->subs.GetCount());
    }
    subtitle_->ResetEmbeddedEvents();
    subtitle_->SetRenderBackend(SUBTITLE_RENDER_BACKEND_LIBASS);
    EXPECT_EQ(0, context.m_track->n_events);
}

TEST(EmbeddedAssTrackTest, PrunesByRoundedEndEvenForUnsortedAndLatePackets)
{
    EmbeddedAssTrack track;
    track.Append({"future", 40000000, 60000000});
    track.Append({"past", 19999, 30001}); // 1 ms start + 1 ms duration
    track.Prune(2);
    EXPECT_EQ(2u, track.Packets().size());
    track.Prune(3);
    ASSERT_EQ(1u, track.Packets().size());
    EXPECT_STREQ("future", track.Packets()[0].data.GetString());
    track.Append({"late", 0, 10000});
    track.Prune(3);
    ASSERT_EQ(1u, track.Packets().size());
    EXPECT_STREQ("future", track.Packets()[0].data.GetString());
    track.ResetEvents();
    EXPECT_TRUE(track.Packets().empty());
}

TEST_F(LibassBitmapTest, PartialCodecHeaderPruningSurvivesStyleRebuild)
{
    std::string header(kBitmapTestAss, strstr(kBitmapTestAss, "Dialogue:"));
    header += "Dialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,Past\n"
              "Dialogue: 0,0:00:04.00,0:00:05.00,Default,,0,0,0,,Future\n";
    LibassRenderOptions options;
    options.use_embedded_fonts = false;
    options.prune_delay = 0;
    subtitle_->SetLibassRenderOptions(options);
    ASSERT_TRUE(subtitle_->Open(reinterpret_cast<BYTE*>(&header[0]), static_cast<int>(header.size()),
                                DEFAULT_CHARSET, L"Embedded"));
    subtitle_->OpenEmbeddedAss(&header[0], static_cast<int>(header.size()), false);
    auto& context = subtitle_->m_ass_context;
    ASSERT_EQ(2, context.m_track->n_events);
    Render(30000000, MSP_RGBA, 1);
    ASSERT_EQ(1, context.m_track->n_events);
    // Neither moving back nor disabling pruning should bring the past event back.
    options.prune_delay = -1;
    options.style_overrides = L"FontSize=80";
    subtitle_->SetLibassRenderOptions(options);
    EXPECT_TRUE(context.m_options.style_overrides == options.style_overrides);
    ASSERT_EQ(1, context.m_track->n_events);
    EXPECT_STREQ("Future", context.m_track->events[0].Text);
    for (auto backend : {SUBTITLE_RENDER_BACKEND_VSFILTER, SUBTITLE_RENDER_BACKEND_LIBASS}) {
        subtitle_->SetRenderBackend(backend);
        CComPtr<IXySubRenderFrame> past;
        ASSERT_HRESULT_SUCCEEDED(subtitle_->RenderEx(&past, MSP_RGBA, kFrameRect,
            kFrameRect, kFrameSize, 15000000, kFps));
        if (past) EXPECT_EQ(0, BitmapCount(past));
        auto future = Render(45000000, MSP_RGBA, 1);
        ASSERT_TRUE(future != nullptr);
        EXPECT_EQ(1, BitmapCount(future));
    }
}

TEST_F(LibassBitmapTest, CodecHeaderEventsSurviveSwitchButNotNewSegment)
{
    std::string header(kBitmapTestAss, strstr(kBitmapTestAss, "Dialogue:"));
    header += "Dialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,Header\n";
    LibassRenderOptions options;
    options.use_embedded_fonts = false;
    subtitle_->SetLibassRenderOptions(options);
    ASSERT_TRUE(subtitle_->Open(reinterpret_cast<BYTE*>(&header[0]), static_cast<int>(header.size()),
                                 DEFAULT_CHARSET, L"Embedded"));
    subtitle_->OpenEmbeddedAss(&header[0], static_cast<int>(header.size()), false);
    subtitle_->ReceiveAssPacket({"42,0,Default,,0,0,0,,Packet", 40000000, 50000000});
    for (auto backend : {SUBTITLE_RENDER_BACKEND_LIBASS, SUBTITLE_RENDER_BACKEND_VSFILTER,
                         SUBTITLE_RENDER_BACKEND_LIBASS}) {
        subtitle_->SetRenderBackend(backend);
        for (auto time : {15000000LL, 45000000LL}) {
            auto frame = Render(time, MSP_RGBA, 1);
            ASSERT_TRUE(frame != nullptr);
            EXPECT_EQ(1, BitmapCount(frame));
        }
    }
    subtitle_->ResetEmbeddedEvents();
    options.style_overrides = L"FontSize=60";
    subtitle_->SetLibassRenderOptions(options);
    EXPECT_EQ(0, subtitle_->m_ass_context.m_track->n_events);
    subtitle_->ReceiveAssPacket({"42,0,Default,,0,0,0,,New segment", 60000000, 70000000});
    ASSERT_EQ(1, subtitle_->m_ass_context.m_track->n_events);
    EXPECT_STREQ("New segment", subtitle_->m_ass_context.m_track->events[0].Text);
}

TEST(LibassBitmapFileTest, IndexedAccessLoadsDeferredSegments)
{
    CCritSec lock;
    struct Subtitle : CRenderedTextSubtitle {
        using CRenderedTextSubtitle::CRenderedTextSubtitle;
        bool HasLegacySegments() const { return !m_segments.IsEmpty(); }
    } subtitle(&lock);
    const auto open = [&] {
        return subtitle.Open(L"test\\unit_test\\fixtures\\libass_regression.ass", DEFAULT_CHARSET, L"", false);
    };

    ASSERT_TRUE(open());
    ASSERT_EQ(SUBTITLE_RENDER_BACKEND_LIBASS, subtitle.ActualRenderBackend());
    EXPECT_EQ(nullptr, subtitle.GetSegment(-1));
    EXPECT_FALSE(subtitle.HasLegacySegments());
    ASSERT_NE(nullptr, subtitle.GetStartPosition(25000000, kFps));
    CComPtr<IXySubRenderFrame> frame;
    ASSERT_EQ(S_OK, subtitle.RenderEx(&frame, MSP_RGBA, kFrameRect, kFrameRect, kFrameSize, 25000000, kFps));
    ASSERT_TRUE(frame != nullptr);
    EXPECT_FALSE(subtitle.HasLegacySegments());

    // The fixture's first event starts after time zero, as in default frame sampling.
    for (int i = 0; i < 6; ++i) {
        const auto* segment = subtitle.GetSegment(i);
        ASSERT_NE(nullptr, segment);
        EXPECT_FALSE(segment->subs.IsEmpty());
        EXPECT_EQ((i + 1) * 1000, subtitle.TranslateSegmentStart(i, kFps));
        EXPECT_EQ((i + 2) * 1000, subtitle.TranslateSegmentEnd(i, kFps));
    }
    EXPECT_EQ(nullptr, subtitle.GetSegment(6));
    EXPECT_EQ(-1, subtitle.TranslateSegmentStart(6, kFps));
    EXPECT_EQ(-1, subtitle.TranslateSegmentEnd(-1, kFps));

    ASSERT_TRUE(open());
    ASSERT_FALSE(subtitle.HasLegacySegments());
    EXPECT_EQ(1000, subtitle.TranslateSegmentStart(0, kFps));
    ASSERT_TRUE(open());
    ASSERT_FALSE(subtitle.HasLegacySegments());
    EXPECT_EQ(2000, subtitle.TranslateSegmentEnd(0, kFps));
}

TEST_F(LibassBitmapTest, LegacyIntervalUsesDirectShowTimeForBothTimeBases)
{
    subtitle_->SetRenderBackend(SUBTITLE_RENDER_BACKEND_VSFILTER);
    for (auto mode : {TIME, FRAME}) {
        if (mode == FRAME) subtitle_->ConvertToFrameBased(kFps);
        const auto pos = subtitle_->GetStartPosition(15000000, kFps);
        ASSERT_TRUE(pos != nullptr);
        REFERENCE_TIME start, stop;
        subtitle_->GetStartStop(pos, kFps, start, stop);
        EXPECT_EQ(10000000LL, start);
        EXPECT_EQ(20000000LL, stop);
        EXPECT_EQ(subtitle_->GetStart(pos, kFps), start);
        EXPECT_EQ(subtitle_->GetStop(pos, kFps), stop);
    }
}

TEST_F(LibassBitmapTest, OnlyFrameNumberScriptsInvalidateStaticFramesOnFpsChanges)
{
    subtitle_->SetRenderBackend(SUBTITLE_RENDER_BACKEND_VSFILTER);
    auto render = [&](double fps) {
        CComPtr<IXySubRenderFrame> frame;
        EXPECT_EQ(S_OK, subtitle_->RenderEx(&frame, MSP_RGBA, kFrameRect, kFrameRect,
            kFrameSize, 5000000, fps));
        return frame;
    };
    auto first = render(10000000.0 / 417083);
    ASSERT_TRUE(first != nullptr);
    EXPECT_EQ(first.p, render(10000000.0 / 417084).p);
    subtitle_->ConvertToFrameBased(25);
    auto at25 = render(25);
    auto at60 = render(60);
    ASSERT_TRUE(at25 != nullptr);
    ASSERT_TRUE(at60 != nullptr);
    EXPECT_NE(FlattenFrame(at25).bytes, FlattenFrame(at60).bytes);
}

TEST_F(LibassBitmapTest, NonPositiveBitmapLimitsProduceOneCanvas)
{
    ASS_Image tile = {};
    BYTE mask[] = {255, 255, 255, 255};
    tile.w = tile.h = tile.stride = 2;
    tile.bitmap = mask;
    ASS_Image other = tile;
    other.dst_x = 16;
    tile.next = &other;
    LibassCompositor compositor;
    const XySubRenderFrameConfig cfg(XY_CS_ARGB, kFrameRect, kFrameRect);
    for (int limit : {-1, 0, 1}) {
        auto frame = compositor.Composite(&tile, cfg, limit);
        EXPECT_EQ(1, BitmapCount(frame));
    }
}

TEST_F(LibassBitmapTest, YuvConversionIsLocalToEachRendererAndPartOfFrameReuse)
{
    CCritSec otherLock;
    CRenderedTextSubtitle other(&otherLock);
    std::vector<BYTE> script(kBitmapTestAss, kBitmapTestAss + strlen(kBitmapTestAss));
    ASSERT_TRUE(other.Open(script.data(), static_cast<int>(script.size()),
                           DEFAULT_CHARSET, L"CSRI memory subtitles"));
    auto render = [](CRenderedTextSubtitle& renderer, int type) {
        CComPtr<IXySubRenderFrame> frame;
        EXPECT_EQ(S_OK, renderer.RenderEx(&frame, type, kFrameRect, kFrameRect,
            kFrameSize, 5000000, kFps));
        return frame;
    };
    for (auto backend : {SUBTITLE_RENDER_BACKEND_LIBASS, SUBTITLE_RENDER_BACKEND_VSFILTER}) {
        subtitle_->SetRenderBackend(backend);
        other.SetRenderBackend(backend);
        for (int type : {MSP_AYUV, MSP_XY_AUYV, MSP_AYUV_PLANAR}) {
            subtitle_->m_render_settings.matrix = ColorConvTable::BT601;
            subtitle_->m_render_settings.range = ColorConvTable::RANGE_TV;
            other.m_render_settings.matrix = ColorConvTable::BT709;
            other.m_render_settings.range = ColorConvTable::RANGE_PC;
            auto first = render(*subtitle_, type);
            ASSERT_TRUE(first != nullptr);
            const auto pixels = FlattenFrame(first).bytes;
            auto second = render(other, type);
            ASSERT_TRUE(second != nullptr);
            EXPECT_NE(pixels, FlattenFrame(second).bytes);
            EXPECT_EQ(first.p, render(*subtitle_, type).p);
            subtitle_->m_render_settings = other.m_render_settings;
            auto changed = render(*subtitle_, type);
            ASSERT_TRUE(changed != nullptr);
            EXPECT_NE(first.p, changed.p);
            EXPECT_EQ(FlattenFrame(second).bytes, FlattenFrame(changed).bytes);
            EXPECT_EQ(pixels, FlattenFrame(first).bytes);
        }
    }
}

TEST(LegacyFrameTest, FractionalEdgeBlurRoundsToNearestEven)
{
    // Repeat the same coverage in the SSE2 block and its scalar tail.
    // Identical rows leave the middle row unchanged by the vertical pass.
    constexpr BYTE row[] = {0, 64, 0, 64, 0, 0, 62, 1, 0, 64, 0, 64, 0, 0, 62, 1};
    Overlay input;
    input.mfWideOutlineEmpty = true;
    input.mOverlayWidth = input.mOverlayPitch = 16;
    input.mOverlayHeight = 3;
    input.mWidth = input.mOverlayWidth * 8;
    input.mHeight = input.mOverlayHeight * 8;
    input.mBody.reset(new BYTE[3 * sizeof(row)], std::default_delete<BYTE[]>());
    for (int y = 0; y < 3; ++y)
        memcpy(input.mBody.get() + y * sizeof(row), row, sizeof(row));

    auto output = std::make_shared<Overlay>();
    ASSERT_TRUE(Rasterizer::Blur(input, 0.5f, 0, 1, 1, output));
    ASSERT_EQ(16, output->mOverlayWidth);
    ASSERT_EQ(3, output->mOverlayHeight);
    // At strength 0.5 the horizontal weights are [51, 154, 51] / 256.
    const BYTE* middle = output->mBody.get() + output->mOverlayPitch;
    for (int x : {0, 8}) {
        EXPECT_EQ(38, middle[x + 1]); // 38.5
        EXPECT_EQ(26, middle[x + 2]); // 25.5
        EXPECT_EQ(37, middle[x + 6]); // 37 + 127/256
    }
}

TEST(LegacyFrameTest, SubpixelModesDoNotShareBitmapIdentity)
{
    CCritSec lock;
    CRenderedTextSubtitle a(&lock), b(&lock);
    for (auto* renderer : {&a, &b}) {
        renderer->SetRenderBackend(SUBTITLE_RENDER_BACKEND_VSFILTER);
        renderer->m_dstScreenSize = kFrameSize;
        renderer->CreateDefaultStyle(DEFAULT_CHARSET);
        renderer->Add(L"{\\an7\\move(20,30,21,31,0,1000)\\bord0\\shad0\\p1}m 0 0 l 32 0 32 32 0 32",
                      true, 0, 1000);
        renderer->Sort();
    }
    auto render = [](CRenderedTextSubtitle& renderer) {
        CComPtr<IXySubRenderFrame> frame;
        EXPECT_EQ(S_OK, renderer.RenderEx(&frame, MSP_RGBA, kFrameRect, kFrameRect,
            kFrameSize, 5000000, kFps));
        return frame;
    };
    a.m_render_settings.subpixel.SetSubpixelLevel(SubpixelPositionControler::NONE);
    b.m_render_settings.subpixel.SetSubpixelLevel(SubpixelPositionControler::EIGHT_X_EIGHT);
    auto coarse = render(a);
    auto fine = render(b);
    ASSERT_TRUE(coarse != nullptr && fine != nullptr);
    const auto coarsePixels = FlattenFrame(coarse).bytes;
    const auto finePixels = FlattenFrame(fine).bytes;
    EXPECT_NE(coarsePixels, finePixels);
    a.m_render_settings.subpixel = b.m_render_settings.subpixel;
    auto updated = render(a);
    ASSERT_TRUE(updated != nullptr);
    EXPECT_EQ(finePixels, FlattenFrame(updated).bytes);
    EXPECT_EQ(coarsePixels, FlattenFrame(coarse).bytes);
    ULONGLONG coarseId = 0, updatedId = 0;
    ASSERT_EQ(S_OK, coarse->GetBitmap(0, &coarseId, nullptr, nullptr, nullptr, nullptr));
    ASSERT_EQ(S_OK, updated->GetBitmap(0, &updatedId, nullptr, nullptr, nullptr, nullptr));
    EXPECT_NE(coarseId, updatedId);
}

TEST_F(LibassBitmapTest, CombineBitmapsOptionHasSingleAndMultiBitmapModes)
{
    const REFERENCE_TIME time = 25000000;
    for (const FormatCase &format : kFormats) {
        SCOPED_TRACE(format.name);
        // combineBitmaps=false exposes the configured multi-bitmap limit.
        CComPtr<IXySubRenderFrame> separate = Render(time, format.spd_type, 16);
        ExpectColorSpace(separate, format.color_space);
        ASSERT_GT(BitmapCount(separate), 1);

        // combineBitmaps=true maps to max_bitmap_count == 1 in the provider options.
        CComPtr<IXySubRenderFrame> combined = Render(time, format.spd_type, 1);
        ASSERT_EQ(1, BitmapCount(combined));
        ExpectPixelEquivalent(combined, separate, format.name);
    }
}

TEST(LibassBitmapScalingTest, ManyDisconnectedTilesCollapseCleanlyViaSpatialPreclustering)
{
    std::string script =
        "[Script Info]\n"
        "ScriptType: v4.00+\n"
        "PlayResX: 640\n"
        "PlayResY: 360\n"
        "\n"
        "[V4+ Styles]\n"
        "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
        "Style: Default,Arial,32,&H001122EE,&H000000FF,&H00EE4411,&H00000000,0,0,0,0,100,100,0,0,1,0,0,7,0,0,0,1\n"
        "\n"
        "[Events]\n"
        "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";
    char line[256];
    for (int row = 0; row < 10; ++row) {
        for (int col = 0; col < 12; ++col) {
            const int x = 20 + col * 48;
            const int y = 20 + row * 32;
            std::snprintf(line, sizeof(line),
                "Dialogue: 0,0:00:00.00,0:00:02.00,Default,,0,0,0,,{\\p1\\pos(%d,%d)\\bord0\\shad0}m 0 0 l 12 0 12 10 0 10{\\p0}\n",
                x, y);
            script += line;
        }
    }

    CCritSec lock;
    CComPtr<CRenderedTextSubtitle> subtitle = DEBUG_NEW CRenderedTextSubtitle(&lock);
    ASSERT_TRUE(subtitle != NULL);
    std::vector<BYTE> bytes(script.begin(), script.end());
    ASSERT_TRUE(subtitle->Open(bytes.data(), static_cast<int>(bytes.size()),
                               DEFAULT_CHARSET, _T("CSRI memory subtitles")));
    subtitle->m_render_backend = SUBTITLE_RENDER_BACKEND_LIBASS;

    const REFERENCE_TIME time = 10000000;
    auto render_with_limit = [&](int limit) {
        EXPECT_HRESULT_SUCCEEDED(subtitle->SetMaxBitmapCount(limit));
        CComPtr<IXySubRenderFrame> frame;
        EXPECT_HRESULT_SUCCEEDED(subtitle->RenderEx(&frame, MSP_RGBA, kFrameRect, kFrameRect,
                                                    kFrameSize, time, kFps));
        EXPECT_TRUE(frame != NULL);
        return frame;
    };

    CComPtr<IXySubRenderFrame> single = render_with_limit(1);
    CComPtr<IXySubRenderFrame> clustered_mid = render_with_limit(80);
    CComPtr<IXySubRenderFrame> clustered_small = render_with_limit(8);
    EXPECT_EQ(80, BitmapCount(clustered_mid));
    EXPECT_EQ(8, BitmapCount(clustered_small));
    ExpectPixelEquivalent(single, clustered_mid, "ARGB_limit80");
    ExpectPixelEquivalent(single, clustered_small, "ARGB_limit8");
}

TEST(LibassBitmapScalingTest, SweepLineHandlesNestedTallAndDisconnectedTiles)
{
    std::string script =
        "[Script Info]\n"
        "ScriptType: v4.00+\n"
        "PlayResX: 1920\n"
        "PlayResY: 1080\n"
        "\n"
        "[V4+ Styles]\n"
        "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
        "Style: Default,Arial,32,&H001122EE,&H000000FF,&H00EE4411,&H00000000,0,0,0,0,100,100,0,0,1,0,0,7,0,0,0,1\n"
        "\n"
        "[Events]\n"
        "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
        // Component 1: three overlapping/nested boxes (subsumed in sweep line)
        "Dialogue: 0,0:00:00.00,0:00:02.00,Default,,0,0,0,,{\\p1\\pos(40,40)\\bord0\\shad0}m 0 0 l 40 0 40 40 0 40{\\p0}\n"
        "Dialogue: 1,0:00:00.00,0:00:02.00,Default,,0,0,0,,{\\p1\\pos(40,40)\\bord0\\shad0}m 0 0 l 20 0 20 20 0 20{\\p0}\n"
        "Dialogue: 2,0:00:00.00,0:00:02.00,Default,,0,0,0,,{\\p1\\pos(50,50)\\bord0\\shad0}m 0 0 l 20 0 20 20 0 20{\\p0}\n"
        // Component 2: one tall tile spanning many Y strips bridged with two small tiles
        "Dialogue: 0,0:00:00.00,0:00:02.00,Default,,0,0,0,,{\\p1\\pos(200,10)\\bord0\\shad0}m 0 0 l 16 0 16 260 0 260{\\p0}\n"
        "Dialogue: 1,0:00:00.00,0:00:02.00,Default,,0,0,0,,{\\p1\\pos(196,150)\\bord0\\shad0}m 0 0 l 24 0 24 20 0 20{\\p0}\n"
        "Dialogue: 2,0:00:00.00,0:00:02.00,Default,,0,0,0,,{\\p1\\pos(210,260)\\bord0\\shad0}m 0 0 l 20 0 20 20 0 20{\\p0}\n"
        // Components 3 and 4: isolated tiles
        "Dialogue: 0,0:00:00.00,0:00:02.00,Default,,0,0,0,,{\\p1\\pos(400,40)\\bord0\\shad0}m 0 0 l 20 0 20 20 0 20{\\p0}\n"
        "Dialogue: 0,0:00:00.00,0:00:02.00,Default,,0,0,0,,{\\p1\\pos(500,220)\\bord0\\shad0}m 0 0 l 20 0 20 20 0 20{\\p0}\n";

    // Components 5..204: enough isolated tiles to exceed the incremental search's work budget,
    // so the whole frame is regrouped by the segment tree. libass rasterizes in tiles of up to
    // 32 pixels, hence the 1080p frame and the 40-pixel pitch.
    char line[256];
    for (int row = 0; row < 5; ++row) {
        for (int col = 0; col < 40; ++col) {
            std::snprintf(line, sizeof(line),
                "Dialogue: 0,0:00:00.00,0:00:02.00,Default,,0,0,0,,{\\p1\\pos(%d,%d)\\bord0\\shad0}m 0 0 l 4 0 4 4 0 4{\\p0}\n",
                300 + col * 40, 400 + row * 40);
            script += line;
        }
    }

    CCritSec lock;
    CComPtr<CRenderedTextSubtitle> subtitle = DEBUG_NEW CRenderedTextSubtitle(&lock);
    ASSERT_TRUE(subtitle != NULL);
    std::vector<BYTE> bytes(script.begin(), script.end());
    ASSERT_TRUE(subtitle->Open(bytes.data(), static_cast<int>(bytes.size()),
                               DEFAULT_CHARSET, _T("CSRI memory subtitles")));
    subtitle->m_render_backend = SUBTITLE_RENDER_BACKEND_LIBASS;

    const RECT frame_rect = { 0, 0, 1920, 1080 };
    const SIZE frame_size = { 1920, 1080 };
    const REFERENCE_TIME time = 10000000;
    auto render_with_limit = [&](int limit) {
        EXPECT_HRESULT_SUCCEEDED(subtitle->SetMaxBitmapCount(limit));
        CComPtr<IXySubRenderFrame> frame;
        EXPECT_HRESULT_SUCCEEDED(subtitle->RenderEx(&frame, MSP_RGBA, frame_rect, frame_rect,
                                                    frame_size, time, kFps));
        EXPECT_TRUE(frame != NULL);
        return frame;
    };

    CComPtr<IXySubRenderFrame> single = render_with_limit(1);
    CComPtr<IXySubRenderFrame> split = render_with_limit(INT_MAX);
    CComPtr<IXySubRenderFrame> merged = render_with_limit(32);
    EXPECT_EQ(204, BitmapCount(split));
    EXPECT_EQ(32, BitmapCount(merged));
    ExpectPixelEquivalent(single, split, "ARGB_sweep");
    ExpectPixelEquivalent(single, merged, "ARGB_sweep_limit32");
}
