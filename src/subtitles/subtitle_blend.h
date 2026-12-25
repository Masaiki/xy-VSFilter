#pragma once

#include <Windows.h>
#include <cstring>
#include <emmintrin.h>

// Source-over onto a premultiplied subtitle bitmap. Coverage and opacity
// are combined first. Round each channel just once, after summing both terms.
// The alpha channel follows the same interpolation towards opaque (0 for
// inverted alpha, 255 for normal alpha).
namespace SubtitleBlend
{
    inline BYTE Round255(unsigned value)
    {
        return static_cast<BYTE>((value + 127) / 255);
    }

    inline BYTE Mix(BYTE dst, BYTE src, BYTE alpha)
    {
        return Round255(src * alpha + dst * (255 - alpha));
    }

    inline void PackedPixel(BYTE* dst, DWORD color, BYTE alpha, bool normalAlpha = false)
    {
        dst[0] = Mix(dst[0], static_cast<BYTE>(color), alpha);
        dst[1] = Mix(dst[1], static_cast<BYTE>(color >> 8), alpha);
        dst[2] = Mix(dst[2], static_cast<BYTE>(color >> 16), alpha);
        dst[3] = Mix(dst[3], normalAlpha ? 255 : 0, alpha);
    }

    // Masaiki/VSFilterMod uses complementary 8-bit weights plus one on
    // the source. Only direct BGR32 draws use this rule (see vsfiltermod-reference.md).
    inline void ModPixel(BYTE* dst, DWORD color, BYTE alpha)
    {
        const unsigned inverse = 256 - alpha;
        for (int channel = 0; channel < 3; ++channel) {
            const BYTE src = static_cast<BYTE>(color >> (8 * channel));
            dst[channel] = static_cast<BYTE>((dst[channel] * inverse + src * (alpha + 1)) >> 8);
        }
        dst[3] = static_cast<BYTE>((dst[3] * inverse) >> 8);
    }

    inline void PlanarPixel(BYTE* a, BYTE* y, BYTE* u, BYTE* v, DWORD color, BYTE alpha)
    {
        *a = Mix(*a, 0, alpha);
        *y = Mix(*y, static_cast<BYTE>(color >> 16), alpha);
        *u = Mix(*u, static_cast<BYTE>(color >> 8), alpha);
        *v = Mix(*v, static_cast<BYTE>(color), alpha);
    }

    inline __m128i Round255(__m128i values)
    {
        // Exact for 0..255*255. The biased sums still fit unsigned 16-bit lanes.
        return _mm_mulhi_epu16(_mm_add_epi16(values, _mm_set1_epi16(128)), _mm_set1_epi16(257));
    }

    inline __m128i Mix(__m128i dst, __m128i src, __m128i alpha)
    {
        const auto inverse = _mm_sub_epi16(_mm_set1_epi16(255), alpha);
        return Round255(_mm_add_epi16(_mm_mullo_epi16(src, alpha), _mm_mullo_epi16(dst, inverse)));
    }

    template<bool directMod>
    inline __m128i MixPacked(__m128i dst, __m128i src, __m128i alpha)
    {
        if (!directMod) return Mix(dst, src, alpha);
        const auto inverse = _mm_sub_epi16(_mm_set1_epi16(256), alpha);
        const auto weight = _mm_add_epi16(alpha, _mm_set1_epi16(1));
        // Maximum sum is 255 * 257, which fits an unsigned 16-bit lane.
        return _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(dst, inverse), _mm_mullo_epi16(src, weight)), 8);
    }

    // A null mask fills a solid span. Legacy masks already include opacity,
    // whereas libass supplies separate 8-bit coverage and color opacity.
    template<bool directMod = false>
    inline void PackedRow(BYTE* dst, const BYTE* mask, int width, DWORD color,
                          BYTE opacity = 255, bool normalAlpha = false)
    {
        const auto zero = _mm_setzero_si128();
        const auto solid = _mm_set1_epi16(opacity);
        const DWORD ink = (color & 0xffffff) | (normalAlpha ? 0xff000000 : 0);
        const auto src = _mm_unpacklo_epi8(_mm_set1_epi32(ink), zero);
        int x = 0;
        for (; x + 4 <= width; x += 4) {
            auto alpha = solid;
            if (mask) {
                int bytes;
                std::memcpy(&bytes, mask + x, sizeof(bytes));
                if (!bytes) continue;
                alpha = _mm_unpacklo_epi8(_mm_cvtsi32_si128(bytes), zero);
                if (opacity != 255) alpha = Round255(_mm_mullo_epi16(alpha, solid));
            }
            // Replicate each pixel's opacity across its four channels.
            const auto pairs = _mm_unpacklo_epi16(alpha, alpha);
            auto* out = reinterpret_cast<__m128i*>(dst + 4 * x);
            const auto d = _mm_loadu_si128(out);
            const auto lo = MixPacked<directMod>(_mm_unpacklo_epi8(d, zero), src, _mm_unpacklo_epi32(pairs, pairs));
            const auto hi = MixPacked<directMod>(_mm_unpackhi_epi8(d, zero), src, _mm_unpackhi_epi32(pairs, pairs));
            _mm_storeu_si128(out, _mm_packus_epi16(lo, hi));
        }
        for (; x < width; ++x) {
            const BYTE alpha = mask ? Round255(mask[x] * opacity) : opacity;
            if (directMod) ModPixel(dst + 4 * x, color, alpha);
            else PackedPixel(dst + 4 * x, color, alpha, normalAlpha);
        }
    }

    inline void PlanarRow(BYTE* a, BYTE* y, BYTE* u, BYTE* v, const BYTE* mask,
                          int width, DWORD color, BYTE opacity = 255)
    {
        const auto zero = _mm_setzero_si128();
        const auto solid = _mm_set1_epi16(opacity);
        int x = 0;
        for (; x + 16 <= width; x += 16) {
            auto lo = solid, hi = solid;
            if (mask) {
                const auto bytes = _mm_loadu_si128(reinterpret_cast<const __m128i*>(mask + x));
                if (_mm_movemask_epi8(_mm_cmpeq_epi8(bytes, zero)) == 0xffff) continue;
                lo = _mm_unpacklo_epi8(bytes, zero);
                hi = _mm_unpackhi_epi8(bytes, zero);
                if (opacity != 255) {
                    lo = Round255(_mm_mullo_epi16(lo, solid));
                    hi = Round255(_mm_mullo_epi16(hi, solid));
                }
            }
            auto plane = [&](BYTE* dst, BYTE component) {
                auto* out = reinterpret_cast<__m128i*>(dst + x);
                const auto d = _mm_loadu_si128(out);
                const auto src = _mm_set1_epi16(component);
                _mm_storeu_si128(out, _mm_packus_epi16(
                    Mix(_mm_unpacklo_epi8(d, zero), src, lo),
                    Mix(_mm_unpackhi_epi8(d, zero), src, hi)));
            };
            plane(a, 0);
            plane(y, static_cast<BYTE>(color >> 16));
            plane(u, static_cast<BYTE>(color >> 8));
            plane(v, static_cast<BYTE>(color));
        }
        for (; x < width; ++x) {
            // Many small libass tiles have entirely transparent row tails.
            if (mask && !mask[x]) continue;
            PlanarPixel(a + x, y + x, u + x, v + x, color, mask ? Round255(mask[x] * opacity) : opacity);
        }
    }
}
