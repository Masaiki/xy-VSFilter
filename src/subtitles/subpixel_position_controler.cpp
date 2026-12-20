/************************************************************************/
/* author: xy                                                           */
/* date: 20110927                                                       */
/************************************************************************/
#include "stdafx.h"
#include "subpixel_position_controler.h"

void SubpixelPositionControler::SetSubpixelLevel(int level)
{
    static const SUBPIXEL_MASK masks[MAX_COUNT] = {
        NONE_MASK, TWO_X_TWO_MASK, FOUR_X_FOUR_MASK, EIGHT_X_EIGHT_MASK, EIGHT_X_EIGHT_INTERPOLATE_MASK
    };
    m_level = level >= 0 && level < MAX_COUNT ? static_cast<SUBPIXEL_LEVEL>(level) : EIGHT_X_EIGHT;
    m_mask = masks[m_level];
}
