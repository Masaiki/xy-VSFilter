#define CSRIAPI extern "C" __declspec(dllimport)
#include "csri.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

using namespace std;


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
    csri_rend * csri_rend_xxx = csri_renderer_default();

    g_csri_inst_yyy = csri_open_file(csri_rend_xxx, filename, NULL);
    return g_csri_inst_yyy != NULL;
}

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
    csri_fmt fmt = { CSRI_F_BGR_, width, height };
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
