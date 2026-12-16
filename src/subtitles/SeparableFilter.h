/*
    Copyright 2007  Niels Martin Hansen

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with this program; if not, write to the Free Software Foundation, Inc.,
    51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.

    Contact:
    E-mail: <jiifurusu@gmail.com>
    IRC: jfs in #aegisub on irc.rizon.net

 */

#pragma once

#include <algorithm>
#include <climits>
#include <emmintrin.h>
#include <math.h>
#include <vector>

static inline double NormalDist(double sigma, double x)
{
	if (sigma <= 0 && x == 0) return 1;
	else if (sigma <= 0) return 0;
	else return exp(-(x*x)/(2*sigma*sigma)) / (sigma * sqrt(2*3.1415926535));
}


struct GaussianKernel {
	double sigma;
	std::vector<int> kernel;
	int width;
	int divisor;
	explicit GaussianKernel(double sigma) : sigma(sigma)
	{
		width = (int)(sigma*3 + 0.5) | 1; // binary-or with 1 to make sure the number is odd
		if (width < 3) width = 3;
		kernel.resize(width);
		kernel[width/2] = (int)(NormalDist(sigma, 0) * 255);
		divisor = kernel[width/2];
		for (int x = width/2-1; x >= 0; x--) {
			int val = (int)(NormalDist(sigma, width/2-x) * 255 + 0.5);
			divisor += val*2;
			kernel[x] = val;
			kernel[width - x - 1] = val;
		}
	}
	// MOD pads each edge with at least one kernel radius of zeroes. The
	// wrapped samples of the original filter therefore contribute nothing.
	// Transpose between passes so both convolutions read contiguous rows.
	void Blur(unsigned char* plane, int w, int h, ptrdiff_t pitch, int padding) const
	{
		const int radius = width / 2;
		const int expanded = w + 2 * radius;
		std::vector<unsigned char> temp(static_cast<size_t>(expanded) * h);
		std::vector<int> sums((std::max)(w, h) + 2 * radius);
		FilterAndTranspose(plane + padding * (pitch + 1), pitch, temp.data(), h, w, h, sums);
		FilterAndTranspose(temp.data(), h, plane + (padding - radius) * (pitch + 1), pitch, h, expanded, sums);
	}

private:
	void FilterAndTranspose(const unsigned char* src, ptrdiff_t srcPitch,
		unsigned char* dst, ptrdiff_t dstPitch, int w, int h, std::vector<int>& sums) const
	{
		for (int y = 0; y < h; ++y, src += srcPitch) {
			std::fill_n(sums.begin(), w + width - 1, 0);
			for (int k = 0; k < width; ++k) {
				const int weight = kernel[k];
				// Widen products before accumulating. Very narrow kernels can
				// have weights too large for a 16-bit product even for one byte.
				int x = 0;
				const auto zero = _mm_setzero_si128();
				const auto factor = _mm_set1_epi16(static_cast<short>(weight));
				for (; weight <= USHRT_MAX / UCHAR_MAX && x <= w - 8; x += 8) {
					const auto pixels = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(src + x));
					const auto products = _mm_mullo_epi16(_mm_unpacklo_epi8(pixels, zero), factor);
					auto* out = reinterpret_cast<__m128i*>(&sums[x + k]);
					_mm_storeu_si128(out, _mm_add_epi32(_mm_loadu_si128(out), _mm_unpacklo_epi16(products, zero)));
					_mm_storeu_si128(out + 1, _mm_add_epi32(_mm_loadu_si128(out + 1), _mm_unpackhi_epi16(products, zero)));
				}
				for (; x < w; ++x) sums[x + k] += src[x] * weight;
			}
			// The symmetric kernel spreads each pixel over its neighbours.
			// Truncate to a byte after each pass, including the intermediate one.
			for (int x = 0; x < w + width - 1; ++x)
				dst[x * dstPitch + y] = static_cast<unsigned char>(sums[x] / divisor);
		}
	}
};
