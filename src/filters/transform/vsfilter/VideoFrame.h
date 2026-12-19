/*
 *	Copyright (C) 2003-2006 Gabest
 *	http://www.gabest.org
 *
 *  This Program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 *
 *  This Program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with GNU Make; see the file COPYING.  If not, write to
 *  the Free Software Foundation, 675 Mass Ave, Cambridge, MA 02139, USA.
 *  http://www.gnu.org/copyleft/gpl.html
 *
 */

#pragma once

#include <atlbase.h>
#include <atltypes.h>
#include <dxva2api.h>
#include <mfobjects.h>
#include "../../../subpic/color_conv_table.h"
#include "moreuuids.h"
#include "../../../subpic/ISubPic.h"

struct VideoYuvColor
{
    ColorConvTable::YuvMatrixType matrix = ColorConvTable::NONE;
    ColorConvTable::YuvRangeType range = ColorConvTable::RANGE_NONE;

    VideoYuvColor() = default;
    explicit VideoYuvColor(const CMediaType& input)
    {
        if(input.formattype != FORMAT_VideoInfo2 || !input.Format()
        || input.FormatLength() < sizeof(VIDEOINFOHEADER2)) return;
        const DWORD flags = reinterpret_cast<const VIDEOINFOHEADER2*>(input.Format())->dwControlFlags;
        const DWORD required = AMCONTROL_USED | AMCONTROL_COLORINFO_PRESENT;
        if((flags & required) != required) return;

        DXVA2_ExtendedFormat color = {};
        color.value = flags;
        // LAV also uses the Media Foundation BT.2020 values in the DXVA field.
        switch(color.VideoTransferMatrix)
        {
        case DXVA2_VideoTransferMatrix_BT601: matrix = ColorConvTable::BT601; break;
        case DXVA2_VideoTransferMatrix_BT709: matrix = ColorConvTable::BT709; break;
        case MFVideoTransferMatrix_BT2020_10:
        case MFVideoTransferMatrix_BT2020_12: matrix = ColorConvTable::BT2020; break;
        }
        if(color.NominalRange == DXVA2_NominalRange_0_255) range = ColorConvTable::RANGE_PC;
        if(color.NominalRange == DXVA2_NominalRange_16_235) range = ColorConvTable::RANGE_TV;
    }
};

inline void InitVideoFrame(const GUID& subtype, const BITMAPINFOHEADER& input, CSize size,
                           SubPicDesc& frame, CAutoVectorPtr<BYTE>& scratch)
{
    frame.type = -1;

    if(subtype == MEDIASUBTYPE_YV12) frame.type = MSP_YV12;
    else if(subtype == MEDIASUBTYPE_P010) frame.type = MSP_P010;
    else if(subtype == MEDIASUBTYPE_P016) frame.type = MSP_P016;
    else if(subtype == MEDIASUBTYPE_P210) frame.type = MSP_P210;
    else if(subtype == MEDIASUBTYPE_P216) frame.type = MSP_P216;
    else if(subtype == MEDIASUBTYPE_Y410) frame.type = MSP_Y410;
    else if(subtype == MEDIASUBTYPE_Y416) frame.type = MSP_Y416;
    else if(subtype == MEDIASUBTYPE_I420 || subtype == MEDIASUBTYPE_IYUV) frame.type = MSP_IYUV;
    else if(subtype == MEDIASUBTYPE_YUY2) frame.type = MSP_YUY2;
    else if(subtype == MEDIASUBTYPE_RGB32) frame.type = MSP_RGB32;
    else if(subtype == MEDIASUBTYPE_RGB24) frame.type = MSP_RGB24;
    else if(subtype == MEDIASUBTYPE_RGB565) frame.type = MSP_RGB16;
    else if(subtype == MEDIASUBTYPE_RGB555) frame.type = MSP_RGB15;
    else if(subtype == MEDIASUBTYPE_NV12) frame.type = MSP_NV12;
    else if(subtype == MEDIASUBTYPE_NV21) frame.type = MSP_NV21;
    else if(subtype == MEDIASUBTYPE_AYUV) frame.type = MSP_AYUV;

    const bool yuv8 = frame.type == MSP_YV12 || frame.type == MSP_IYUV
        || frame.type == MSP_NV12 || frame.type == MSP_NV21;
    const bool p01x = frame.type == MSP_P010 || frame.type == MSP_P016;
    const bool p21x = frame.type == MSP_P210 || frame.type == MSP_P216;
    // SubPicDesc uses the pitch of one plane, while biBitCount covers the entire image.
    frame.w = size.cx;
    frame.h = size.cy;
    frame.bpp = (p01x || p21x) ? 16 : yuv8 ? 8 : input.biBitCount;
    frame.pitch = frame.w * (frame.bpp / 8);

    scratch.Free();
    const size_t plane = size_t(frame.pitch) * frame.h;
    if(IsHighDepth422Or444(frame.type))
    {
        if(size != CSize(input.biWidth, input.biHeight))
            scratch.Allocate(p21x ? 2 * plane : plane);
    }
    else if(yuv8)
        scratch.Allocate(4 * plane);
    else if(p01x)
        scratch.Allocate(plane + plane / 2);
    else
        scratch.Allocate(plane);
    frame.bits = scratch;
}
