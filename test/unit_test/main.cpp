#include <afx.h>
#include <gtest/gtest.h>
#include <iostream>
#include <vector>

#define XY_UNIT_TEST
//#include "test_interlaced_uv_alphablend.h"
//#include "test_subsample_and_interlace.h"
//#include "test_alphablend.h"
//#include "test_instrinsics_macro.h"

//#include "test_xy_filter.h"
//#include "xy_filter_benchmark.h"
#include "test_color_conv_table.h"
#include "test_font_fallback.h"
#include "test_libass_hinting.h"
#include "test_libass_options.h"
#include "test_libass_log.h"
#include "test_media_side_data.h"
#include "test_video_info2_color_info.h"
#include "test_vobsub_rar.h"
#include "test_vsfilter_mod.h"
#include "test_overall.h"

#ifdef DEBUG
extern bool g_fUseKASSERT;
#endif

int wmain(int argc, wchar_t ** argv)
{
    if (GetEnvironmentVariableW(L"XY_TEST_NONINTERACTIVE", NULL, 0)) {
        SetErrorMode(SEM_FAILCRITICALERRORS |
                     SEM_NOGPFAULTERRORBOX |
                     SEM_NOOPENFILEERRORBOX);
#ifdef DEBUG
        g_fUseKASSERT = true;
#endif
    }

    testing::InitGoogleTest(&argc, argv);
    if (GTEST_FLAG_GET(list_tests)) {
        return RUN_ALL_TESTS();
    }

    if (argc != 2) {
        std::wcerr << argv[0] << L" script_name [GoogleTest options]" << std::endl;
        return 1;
    }
    const int length = WideCharToMultiByte(CP_UTF8, 0, argv[1], -1,
                                           NULL, 0, NULL, NULL);
    if (!length) {
        std::wcerr << L"Cannot encode script path: " << argv[1] << std::endl;
        return 1;
    }
    std::vector<char> filename(length);
    if (!WideCharToMultiByte(CP_UTF8, 0, argv[1], -1, filename.data(), length,
                            NULL, NULL) || !OpenTestScript(filename.data())) {
        std::wcerr << L"Cannot open test script: " << argv[1] << std::endl;
        return 1;
    }

    const int result = RUN_ALL_TESTS();
    CloseTestScript();
    return result;
}
