/************************************************************************/
/* author: xy                                                           */
/* date: 20110926                                                       */
/************************************************************************/
#ifndef __SUBPIXEL_POSITION_CONTROLER_H_61444994_2880_4407_9308_4B17D0259B2C__
#define __SUBPIXEL_POSITION_CONTROLER_H_61444994_2880_4407_9308_4B17D0259B2C__

#include <atltypes.h>

class SubpixelPositionControler
{
public:
    enum SUBPIXEL_LEVEL
    {
        NONE = 0,
        TWO_X_TWO = 1,
        FOUR_X_FOUR = 2,
        EIGHT_X_EIGHT = 3,
        EIGHT_X_EIGHT_INTERPOLATE = 4,
        MAX_COUNT
    };
    enum SUBPIXEL_MASK
    {
        NONE_MASK = 0,
        TWO_X_TWO_MASK = 4,
        FOUR_X_FOUR_MASK = 6,
        EIGHT_X_EIGHT_MASK = 7,
        EIGHT_X_EIGHT_INTERPOLATE_MASK = 0,
    };
    void SetSubpixelLevel(int level);
    SUBPIXEL_LEVEL GetSubpixelLevel() const { return m_level; }
    CPoint GetSubpixel(const CPoint& p) const
    {
        return CPoint(p.x & m_mask, p.y & m_mask);
    }
    bool UseBilinearShift() const { return m_level == EIGHT_X_EIGHT_INTERPOLATE; }

private:
    SUBPIXEL_LEVEL m_level = EIGHT_X_EIGHT;
    SUBPIXEL_MASK m_mask = EIGHT_X_EIGHT_MASK;
};

#endif // end of __SUBPIXEL_POSITION_CONTROLER_H_61444994_2880_4407_9308_4B17D0259B2C__
