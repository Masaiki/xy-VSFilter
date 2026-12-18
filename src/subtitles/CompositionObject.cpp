/*
 * (C) 2006-2012 see Authors.txt
 *
 * This file is part of MPC-HC.
 *
 * MPC-HC is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * MPC-HC is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "stdafx.h"
#include "CompositionObject.h"
#include "../DSUtil/GolombBuffer.h"
#include "../subpic/color_conv_table.h"

bool CompositionObject::m_output_tv_range_rgb = false;

CompositionObject::CompositionObject()
{
    m_pRLEData      = NULL;
    m_nRLEDataSize  = 0;
    m_nRLEPos       = 0;

    memsetd(m_Colors, 0x00000000, sizeof(m_Colors));
}

CompositionObject::~CompositionObject()
{
    delete [] m_pRLEData;
}

void CompositionObject::SetPalette(int nNbEntry, HDMV_PALETTE* pPalette, ColorType color_type, YuvRangeType yuv_range)
{
    m_OriginalColorType = color_type;
    m_OriginalYuvRangeType = yuv_range;

    m_colorType = -1;

    m_Palette.SetCount(nNbEntry>0?nNbEntry:0);
    if(nNbEntry>0)
    {
        memcpy(m_Palette.GetData(), pPalette, nNbEntry*sizeof(pPalette[0]));
    }
}

// EN 300 743, section 10. Default CLUT colours are defined in RGB.
static DWORD DefaultDvbColor(int depth, int index)
{
    if (!index) return 0;
    if (depth == 1) {
        static const DWORD colors[] = { 0, 0xffffffff, 0xff000000, 0xff7f7f7f };
        return colors[index];
    }

    const auto component = [=](int mask) {
        if (depth == 2 || index < 8) {
            return (index & mask) ? (index < 8 ? 255 : 127) : 0;
        }
        const bool half = (index & 0x80) != 0;
        const int base = (index & 0x88) == 0x80 ? 127 : 0;
        return base + ((index & mask) ? (half ? 43 : 85) : 0)
                    + ((index & (mask << 4)) ? (half ? 85 : 170) : 0);
    };
    DWORD alpha = 255;
    if (depth == 3) {
        if (index < 8) alpha = 63;
        else if ((index & 0x88) == 8) alpha = 127;
    }
    return (alpha << 24) | (component(1) << 16) | (component(2) << 8) | component(4);
}

void CompositionObject::InitColor(const SubPicDesc& spd, BYTE dvbDepth)
{
#define AYUV_2_AUYV(ayuv) ((ayuv&0xff00)<<8)|((ayuv&0xff0000)>>8)|(ayuv&0xff0000ff)
    //fix me: move all color conv function into color_conv_table or dsutil
#define FULL_TYPE(x,y) (((x)<<8)|y)

    int paletteNumber = m_Palette.GetCount();
    if (m_colorType!=spd.type)
    {
        memsetd(m_Colors, 0x00000000, sizeof(m_Colors));
        if (dvbDepth) {
            const int count = 1 << (1 << dvbDepth);
            for (int i = 0; i < count; ++i) {
                const DWORD color = DefaultDvbColor(dvbDepth, i);
                if (spd.type == MSP_RGBA) {
                    m_Colors[i] = m_output_tv_range_rgb ? ColorConvTable::RGB_PC_TO_TV(color) : color;
                } else if (spd.type == MSP_XY_AUYV) {
                    m_Colors[i] = ColorConvTable::Argb2Auyv(color);
                } else {
                    m_Colors[i] = ColorConvTable::Argb2Ayuv(color);
                }
            }
        }
        m_colorType = -1;
        ColorConvTable::YuvMatrixType cur_type = ColorConvTable::BT709;
        ColorConvTable::YuvRangeType cur_range = ColorConvTable::RANGE_TV;
        if (m_OriginalColorType==YUV_Rec601)
        {
            cur_type = ColorConvTable::BT601;
        }
        else if (m_OriginalColorType==YUV_Rec709)
        {
            cur_type = ColorConvTable::BT709;
        }
        else if (m_OriginalColorType==YUV_Rec2020)
        {
            cur_type = ColorConvTable::BT2020;
        }
        else
        {
            XY_LOG_ERROR("Not supported. "<<XY_LOG_VAR_2_STR(m_OriginalColorType));
            ASSERT(0);
            return;
        }
        if (m_OriginalYuvRangeType==RANGE_TV)
        {
            cur_range = ColorConvTable::RANGE_TV;
        }
        else if (m_OriginalYuvRangeType==RANGE_PC)
        {
            cur_range = ColorConvTable::RANGE_PC;
        }
        else
        {
            XY_LOG_ERROR("Not supported. "<<XY_LOG_VAR_2_STR(m_OriginalYuvRangeType));
            ASSERT(0);
            return;
        }

        m_colorType = spd.type;
        switch(spd.type)
        {
        case MSP_AYUV_PLANAR:
        case MSP_AYUV:
            for (int i=0;i<paletteNumber;i++)
            {
                m_Colors[m_Palette[i].entry_id] = ColorConvTable::A8Y8U8V8_TO_CUR_AYUV(
                    m_Palette[i].T, 
                    m_Palette[i].Y, m_Palette[i].Cb, m_Palette[i].Cr,
                    cur_range, cur_type);
            }
            break;
        case MSP_XY_AUYV:
            for (int i=0;i<paletteNumber;i++)
            {
                m_Colors[m_Palette[i].entry_id] = AYUV_2_AUYV(
                    ColorConvTable::A8Y8U8V8_TO_CUR_AYUV(
                        m_Palette[i].T, 
                        m_Palette[i].Y, m_Palette[i].Cb, m_Palette[i].Cr,
                        cur_range, cur_type));
            }
            break;
        case MSP_RGBA:
            for (int i=0;i<paletteNumber;i++)
            {
                DWORD argb = ColorConvTable::A8Y8U8V8_TO_ARGB(
                    m_Palette[i].T, 
                    m_Palette[i].Y, m_Palette[i].Cb, m_Palette[i].Cr,
                    cur_range, cur_type, m_output_tv_range_rgb);
                m_Colors[m_Palette[i].entry_id] = argb;
            }
            break;
        default:
            XY_LOG_ERROR("Not supported. "<<XY_LOG_VAR_2_STR(spd.type));
            ASSERT(0);
            return;
        }
    }
}

void CompositionObject::ClearRLEData()
{
    delete [] m_pRLEData;
    m_pRLEData = NULL;
    m_nRLEDataSize = m_nRLEPos = 0;
}

void CompositionObject::SetRLEData(const BYTE* pBuffer, int nSize, int nTotalSize)
{
    ClearRLEData();
    if (nTotalSize <= 0 || nSize < 0 || nSize > nTotalSize) {
        return;
    }
    m_pRLEData     = DEBUG_NEW BYTE[nTotalSize];
    m_nRLEDataSize = nTotalSize;
    m_nRLEPos      = nSize;

    memcpy(m_pRLEData, pBuffer, nSize);
}

void CompositionObject::AppendRLEData(const BYTE* pBuffer, int nSize)
{
    if (!m_pRLEData || nSize < 0 || nSize > m_nRLEDataSize - m_nRLEPos) {
        ClearRLEData();
        return;
    }
    memcpy(m_pRLEData + m_nRLEPos, pBuffer, nSize);
    m_nRLEPos += nSize;
}


void CompositionObject::RenderHdmv(SubPicDesc& spd)
{
    if (!IsRLEComplete() || !HavePalette() || m_horizontal_position < 0 || m_vertical_position < 0) {
        return;
    }

    CGolombBuffer GBuffer(m_pRLEData, m_nRLEDataSize);
    BYTE  bTemp;
    BYTE  bSwitch;
    BYTE  nPaletteIndex = 0;
    short nCount;
    int nX = m_horizontal_position;
    int nY = m_vertical_position;
    const int right = min(spd.w, m_horizontal_position + m_width);
    const int bottom = min(spd.h, m_vertical_position + m_height);

    while (nY < bottom && !GBuffer.IsEOF()) {
        bTemp = GBuffer.ReadByte();
        if (bTemp != 0) {
            nPaletteIndex = bTemp;
            nCount = 1;
        } else {
            if (GBuffer.IsEOF()) {
                return;
            }
            bSwitch = GBuffer.ReadByte();
            if (GBuffer.RemainingSize() < !!(bSwitch & 0x40) + !!(bSwitch & 0x80)) {
                return;
            }
            if (!(bSwitch & 0x80)) {
                if (!(bSwitch & 0x40)) {
                    nCount = bSwitch & 0x3F;
                    if (nCount > 0) {
                        nPaletteIndex = 0;
                    }
                } else {
                    nCount = (bSwitch & 0x3F) << 8 | (short)GBuffer.ReadByte();
                    nPaletteIndex = 0;
                }
            } else {
                if (!(bSwitch & 0x40)) {
                    nCount = bSwitch & 0x3F;
                    nPaletteIndex = GBuffer.ReadByte();
                } else {
                    nCount = (bSwitch & 0x3F) << 8 | (short)GBuffer.ReadByte();
                    nPaletteIndex = GBuffer.ReadByte();
                }
            }
        }

        if (nCount > 0) {
            const int visible = min(nCount, max(0, right - nX));
            if (visible && nPaletteIndex != 0xFF) {
                FillSolidRect(spd, nX, nY, visible, 1, m_Colors[nPaletteIndex]);
            }
            nX += visible;
        } else {
            nY++;
            nX = m_horizontal_position;
        }
    }
}


void CompositionObject::RenderDvb(SubPicDesc& spd, int nX, int nY, BYTE depth, RECT *dirtyRect /*= NULL*/)
{
    if (!IsRLEComplete() || m_nRLEDataSize < 4) {
        return;
    }

    CGolombBuffer gb(m_pRLEData, m_nRLEDataSize);
    const WORD topLength = gb.ReadShort();
    const WORD bottomLength = gb.ReadShort();
    if (topLength + bottomLength > gb.RemainingSize()) {
        return;
    }

    InitColor(spd, depth);
    CGolombBuffer top(gb.GetBufferPos(), topLength);
    // An omitted bottom field repeats the top field at odd line positions.
    CGolombBuffer bottom(gb.GetBufferPos() + (bottomLength ? topLength : 0),
                         bottomLength ? bottomLength : topLength);
    const int nYEnd = nY + m_height;
    DvbRenderField(spd, top, nX, nY, nYEnd, depth, dirtyRect);
    DvbRenderField(spd, bottom, nX, nY + 1, nYEnd, depth, dirtyRect);
}


void CompositionObject::DvbRenderField(SubPicDesc& spd, CGolombBuffer& gb, int nXStart, int nYStart, int nYEnd, BYTE depth, RECT *dirtyRect /*= NULL*/)
{
    // Mapping tables apply to subsequent pixel strings in this field.
    BYTE map2to4[] = { 0, 7, 8, 15 };
    BYTE map2to8[] = { 0, 0x77, 0x88, 0xff };
    BYTE map4to8[16];
    for (int i = 0; i < 16; ++i) map4to8[i] = BYTE(i * 17);
    int nX = nXStart;
    int nY = nYStart;
    const int nXEnd = nXStart + m_width;
    while (!gb.IsEOF() && nY < nYEnd) {
        BYTE bType = gb.ReadByte();
        switch (bType) {
            case 0x10:
                Dvb2PixelsCodeString(spd, gb, nX, nY, nXEnd, depth == 3 ? map2to8 : depth == 2 ? map2to4 : nullptr, dirtyRect);
                break;
            case 0x11:
                Dvb4PixelsCodeString(spd, gb, nX, nY, nXEnd, depth == 3 ? map4to8 : nullptr, dirtyRect);
                break;
            case 0x12:
                Dvb8PixelsCodeString(spd, gb, nX, nY, nXEnd, dirtyRect);
                break;
            case 0x20:
                if (gb.RemainingSize() < 2) return;
                for (auto& value : map2to4) value = BYTE(gb.BitRead(4));
                break;
            case 0x21:
                if (gb.RemainingSize() < 4) return;
                gb.ReadBuffer(map2to8, 4);
                break;
            case 0x22:
                if (gb.RemainingSize() < 16) return;
                gb.ReadBuffer(map4to8, 16);
                break;
            case 0xF0:
                nX  = nXStart;
                nY += 2;
                break;
            default:
                return;
        }
    }
}


void CompositionObject::Dvb2PixelsCodeString(SubPicDesc& spd, CGolombBuffer& gb, int& nX, int nY, int nXEnd, const BYTE* map, RECT *dirtyRect /*= NULL*/)
{
    BYTE  bTemp;
    BYTE  nPaletteIndex = 0;
    short nCount;
    bool  bQuit = false;

    while (!bQuit && !gb.IsEOF()) {
        nCount = 0;
        nPaletteIndex = 0;
        bTemp = (BYTE)gb.BitRead(2);
        if (bTemp != 0) {
            nPaletteIndex = bTemp;
            nCount = 1;
        } else {
            if (gb.BitRead(1) == 1) {                               // switch_1
                nCount = 3 + (short)gb.BitRead(3);                  // run_length_3-9
                nPaletteIndex = (BYTE)gb.BitRead(2);
            } else {
                if (gb.BitRead(1) == 0) {                           // switch_2
                    switch (gb.BitRead(2)) {                        // switch_3
                        case 0:
                            bQuit = true;
                            break;
                        case 1:
                            nCount = 2;
                            break;
                        case 2:                                     // if (switch_3 == '10')
                            nCount = 12 + (short)gb.BitRead(4);     // run_length_12-27
                            nPaletteIndex = (BYTE)gb.BitRead(2);    // 4-bit_pixel-code
                            break;
                        case 3:
                            nCount = 29 + gb.ReadByte();            // run_length_29-284
                            nPaletteIndex = (BYTE)gb.BitRead(2);    // 4-bit_pixel-code
                            break;
                    }
                } else {
                    nCount = 1;
                }
            }
        }

        if (nCount > 0) {
            // Pixels past the right edge are decoded but not drawn.
            const int nDraw = min(nCount, nXEnd - nX);
            if (nDraw > 0) {
                FillSolidRect(spd, nX, nY, nDraw, 1, m_Colors[map ? map[nPaletteIndex] : nPaletteIndex]);
                if (dirtyRect)
                {
                    CRect tmp(nX,nY,nX+nDraw,nY+1);
                    ::UnionRect(dirtyRect, dirtyRect, &tmp);
                }
            }
            nX += nCount;
        }
    }

    gb.BitByteAlign();
}

void CompositionObject::Dvb4PixelsCodeString(SubPicDesc& spd, CGolombBuffer& gb, int& nX, int nY, int nXEnd, const BYTE* map, RECT *dirtyRect /*= NULL*/)
{
    BYTE  bTemp;
    BYTE  nPaletteIndex = 0;
    short nCount;
    bool  bQuit = false;

    while (!bQuit && !gb.IsEOF()) {
        nCount = 0;
        nPaletteIndex = 0;
        bTemp = (BYTE)gb.BitRead(4);
        if (bTemp != 0) {
            nPaletteIndex = bTemp;
            nCount = 1;
        } else {
            if (gb.BitRead(1) == 0) {                           // switch_1
                nCount = (short)gb.BitRead(3);                  // run_length_3-9
                if (nCount != 0) {
                    nCount += 2;
                } else {
                    bQuit = true;
                }
            } else {
                if (gb.BitRead(1) == 0) {                           // switch_2
                    nCount = 4 + (short)gb.BitRead(2);              // run_length_4-7
                    nPaletteIndex = (BYTE)gb.BitRead(4);            // 4-bit_pixel-code
                } else {
                    switch (gb.BitRead(2)) {                        // switch_3
                        case 0:
                            nCount = 1;
                            break;
                        case 1:
                            nCount = 2;
                            break;
                        case 2:                                     // if (switch_3 == '10')
                            nCount = 9 + (short)gb.BitRead(4);      // run_length_9-24
                            nPaletteIndex = (BYTE)gb.BitRead(4);    // 4-bit_pixel-code
                            break;
                        case 3:
                            nCount = 25 + gb.ReadByte();            // run_length_25-280
                            nPaletteIndex = (BYTE)gb.BitRead(4);    // 4-bit_pixel-code
                            break;
                    }
                }
            }
        }

        if (nCount > 0) {
            // Pixels past the right edge are decoded but not drawn.
            const int nDraw = min(nCount, nXEnd - nX);
            if (nDraw > 0) {
                FillSolidRect(spd, nX, nY, nDraw, 1, m_Colors[map ? map[nPaletteIndex] : nPaletteIndex]);
                if (dirtyRect)
                {
                    CRect tmp(nX,nY,nX+nDraw,nY+1);
                    ::UnionRect(dirtyRect, dirtyRect, &tmp);
                }
            }
            nX += nCount;
        }
    }

    gb.BitByteAlign();
}

void CompositionObject::Dvb8PixelsCodeString(SubPicDesc& spd, CGolombBuffer& gb, int& nX, int nY, int nXEnd, RECT *dirtyRect /*= NULL*/)
{
    BYTE  bTemp;
    BYTE  nPaletteIndex = 0;
    short nCount;
    bool  bQuit = false;

    while (!bQuit && !gb.IsEOF()) {
        nCount = 0;
        nPaletteIndex = 0;
        bTemp = gb.ReadByte();
        if (bTemp != 0) {
            nPaletteIndex = bTemp;
            nCount = 1;
        } else {
            if (gb.BitRead(1) == 0) {                   // switch_1
                nCount = (short)gb.BitRead(7);          // run_length_1-127
                if (nCount == 0) {
                    bQuit = true;
                }
            } else {
                nCount = (short)gb.BitRead(7);          // run_length_3-127
                nPaletteIndex = gb.ReadByte();
            }
        }

        if (nCount > 0) {
            // Pixels past the right edge are decoded but not drawn.
            const int nDraw = min(nCount, nXEnd - nX);
            if (nDraw > 0) {
                FillSolidRect(spd, nX, nY, nDraw, 1, m_Colors[nPaletteIndex]);
                if (dirtyRect)
                {
                    CRect tmp(nX,nY,nX+nDraw,nY+1);
                    ::UnionRect(dirtyRect, dirtyRect, &tmp);
                }
            }
            nX += nCount;
        }
    }

    gb.BitByteAlign();
}
