#ifndef __TEST_OVERALL_09562649_9C15_413C_81EA_6B6EE98E9CBB_H__
#define __TEST_OVERALL_09562649_9C15_413C_81EA_6B6EE98E9CBB_H__

#include <gtest/gtest.h>

bool OpenTestScript( const char *filename );
void CloseTestScript();
void OverallTest(float fps = 25, int width=1280, int height=720,
    double start=0, double end=60);

TEST(OverallTest, RendersVisiblePixelsThroughCsri)
{
    for (int pass = 0; pass < 2; ++pass) {
        SCOPED_TRACE(pass);
        OverallTest();
    }
}


#endif // __TEST_OVERALL_09562649_9C15_413C_81EA_6B6EE98E9CBB_H__
