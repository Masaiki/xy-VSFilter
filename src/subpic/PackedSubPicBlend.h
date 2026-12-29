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

#include <Windows.h>

// Packed-pixel blend kernels shared by CMemSubPic and SimpleSubpic.
// Callers keep their own clipping, source layout, stride and flip handling;
// these helpers only perform the per-row pixel mixing.
namespace SubPicBlend
{
inline void BlendRgba(const BYTE* src, int srcPitch, BYTE* dst, int dstPitch, int w, int h)
{
    for (int j = 0; j < h; ++j, src += srcPitch, dst += dstPitch)
    {
        const BYTE* s = src;
        const BYTE* end = s + w * 4;
        DWORD* d = reinterpret_cast<DWORD*>(dst);
        for (; s < end; s += 4, ++d)
        {
            if (s[3] < 0xff)
            {
                const DWORD pixel = *reinterpret_cast<const DWORD*>(s);
                const DWORD bd = 0x00000100 - static_cast<DWORD>(s[3]);
                const DWORD B = ((pixel & 0x000000ff) << 8) / bd;
                const DWORD V = ((pixel & 0x0000ff00) / bd) << 8;
                const DWORD R = (((pixel & 0x00ff0000) >> 8) / bd) << 16;
                *d = B | V | R | ((0xff000000 - (pixel & 0xff000000)) & 0xff000000);
            }
        }
    }
}

inline void BlendRgb32(const BYTE* src, int srcPitch, BYTE* dst, int dstPitch, int w, int h)
{
    for (int j = 0; j < h; ++j, src += srcPitch, dst += dstPitch)
    {
        const BYTE* s = src;
        const BYTE* end = s + w * 4;
        DWORD* d = reinterpret_cast<DWORD*>(dst);
        for (; s < end; s += 4, ++d)
        {
            if (s[3] < 0xff)
            {
                const DWORD pixel = *reinterpret_cast<const DWORD*>(s);
                *d = (((((*d & 0x00ff00ff) * s[3]) >> 8) + (pixel & 0x00ff00ff)) & 0x00ff00ff)
                    | (((((*d & 0x0000ff00) * s[3]) >> 8) + (pixel & 0x0000ff00)) & 0x0000ff00);
            }
        }
    }
}

inline void BlendAyuv(const BYTE* src, int srcPitch, BYTE* dst, int dstPitch, int w, int h)
{
    for (int j = 0; j < h; ++j, src += srcPitch, dst += dstPitch)
    {
        const BYTE* s = src;
        const BYTE* end = s + w * 4;
        DWORD* d = reinterpret_cast<DWORD*>(dst);
        for (; s < end; s += 4, ++d)
        {
            if (s[3] < 0xff)
            {
                const DWORD pixel = *reinterpret_cast<const DWORD*>(s);
                *d = (((((*d & 0x00ff00ff) * s[3]) >> 8) + (pixel & 0x00ff00ff)) & 0x00ff00ff)
                    | (((((*d & 0x0000ff00) * s[3]) >> 8) + (pixel & 0x0000ff00)) & 0x0000ff00)
                    | (*d & 0xff000000);
            }
        }
    }
}

inline void BlendRgb24(const BYTE* src, int srcPitch, BYTE* dst, int dstPitch, int w, int h)
{
    for (int j = 0; j < h; ++j, src += srcPitch, dst += dstPitch)
    {
        const BYTE* s = src;
        const BYTE* end = s + w * 4;
        BYTE* d = dst;
        for (; s < end; s += 4, d += 3)
        {
            if (s[3] < 0xff)
            {
                d[0] = ((d[0] * s[3]) >> 8) + s[0];
                d[1] = ((d[1] * s[3]) >> 8) + s[1];
                d[2] = ((d[2] * s[3]) >> 8) + s[2];
            }
        }
    }
}

inline void BlendRgb16(const BYTE* src, int srcPitch, BYTE* dst, int dstPitch, int w, int h)
{
    for (int j = 0; j < h; ++j, src += srcPitch, dst += dstPitch)
    {
        const BYTE* s = src;
        const BYTE* end = s + w * 4;
        WORD* d = reinterpret_cast<WORD*>(dst);
        for (; s < end; s += 4, ++d)
        {
            if (s[3] < 0x1f)
            {
                const DWORD pixel = *reinterpret_cast<const DWORD*>(s);
                *d = (WORD)((((((*d & 0xf81f) * s[3]) >> 5) + (pixel & 0xf81f)) & 0xf81f)
                    | (((((*d & 0x07e0) * s[3]) >> 5) + (pixel & 0x07e0)) & 0x07e0));
            }
        }
    }
}

inline void BlendRgb15(const BYTE* src, int srcPitch, BYTE* dst, int dstPitch, int w, int h)
{
    for (int j = 0; j < h; ++j, src += srcPitch, dst += dstPitch)
    {
        const BYTE* s = src;
        const BYTE* end = s + w * 4;
        WORD* d = reinterpret_cast<WORD*>(dst);
        for (; s < end; s += 4, ++d)
        {
            if (s[3] < 0x1f)
            {
                const DWORD pixel = *reinterpret_cast<const DWORD*>(s);
                *d = (WORD)((((((*d & 0x7c1f) * s[3]) >> 5) + (pixel & 0x7c1f)) & 0x7c1f)
                    | (((((*d & 0x03e0) * s[3]) >> 5) + (pixel & 0x03e0)) & 0x03e0));
            }
        }
    }
}
}
