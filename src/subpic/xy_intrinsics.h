#ifndef __XY_INTRINSICS_D66EF42F_67BC_47F4_A70D_40F1AB80F376_H__
#define __XY_INTRINSICS_D66EF42F_67BC_47F4_A70D_40F1AB80F376_H__

#ifdef LINUX
#include <pmmintrin.h>
#else
#include<intrin.h>
#endif

#include <WTypes.h>

//out: m128_1 = avg(m128_1.u8[0],m128_1.u8[1],m128_2.u8[0],m128_2.u8[1]) 
//              0 
//              avg(...) 
//              0 
//              ...
#define AVERAGE_4_PIX_INTRINSICS(m128_1, m128_2) \
    m128_1 = _mm_avg_epu8(m128_1, m128_2); \
    m128_2 = _mm_slli_epi16(m128_1, 8); \
    m128_1 = _mm_srli_epi16(m128_1, 8); \
    m128_2 = _mm_srli_epi16(m128_2, 8); \
    m128_1 = _mm_avg_epu8(m128_1, m128_2);

//in : m128_1 = whatever, m128_last = u8 U_last 0 0 0 ... 0
//out: m128_1 = avg(U_last, u8[0], u8[1]) 
//              0 
//              avg(u8[1], u8[2], u8[3]) 
//              0
//              ...
//     m128_last = m128_1.u8[14] m128_1.u8[15] 0 0 0 ... 0
#define AVERAGE_4_PIX_INTRINSICS_3(m128_1, m128_last) \
    {\
    __m128i m128_2 = _mm_slli_si128(m128_1,2);\
    m128_2 = _mm_or_si128(m128_2, m128_last);\
    m128_2 = _mm_avg_epu8(m128_2, m128_1);\
    m128_last = _mm_srli_si128(m128_1,14);\
    m128_1 = _mm_slli_epi16(m128_1, 8);\
    m128_1 = _mm_avg_epu8(m128_1, m128_2);\
    m128_1 = _mm_srli_epi16(m128_1, 8);\
    }

static void average_4_pix_intrinsics_3_c(__m128i& m128i_1, __m128i& m128i_last) 
{
    int last=m128i_last.m128i_u8[1];
    m128i_last.m128i_u8[0] = m128i_1.m128i_u8[14];
    m128i_last.m128i_u8[1] = m128i_1.m128i_u8[15];
    for (int i=2;i<16;i++)
    {
        m128i_last.m128i_u8[i] = 0;
    }
    for (int i=0;i<8;i++)
    {
        int u0 = m128i_1.m128i_u8[2*i];
        int u1 = m128i_1.m128i_u8[2*i+1];
        last = (last + u1 + 1)/2;
        u0 = (last + u0 + 1)/2;
        last = u1;
        m128i_1.m128i_u8[2*i] = u0;
        m128i_1.m128i_u8[2*i+1] = 0;
    }
}

//in : m128_1 = whatever, m128_last = u8 U_last 0 0 0 ... 0
//out: m128_1 = 0
//              avg(U_last, u8[0], u8[1]) 
//              0
//              avg(u8[1], u8[2], u8[3]) 
//              ...
//     m128_last = m128_1.u8[14] m128_1.u8[15] 0 0 0 ... 0
#define AVERAGE_4_PIX_INTRINSICS_4(m128_1, m128_last) \
    {\
    __m128i m128_2 = _mm_slli_si128(m128_1,2);\
    m128_2 = _mm_or_si128(m128_2, m128_last);\
    m128_2 = _mm_avg_epu8(m128_2, m128_1);\
    m128_last = _mm_srli_si128(m128_1,14);\
    m128_2 = _mm_srli_epi16(m128_2, 8);\
    m128_1 = _mm_avg_epu8(m128_1, m128_2);\
    m128_1 = _mm_slli_epi16(m128_1, 8);\
    }

static void average_4_pix_intrinsics_4_c(__m128i& m128i_1, __m128i& m128i_last) 
{
    int last=m128i_last.m128i_u8[1];
    m128i_last.m128i_u8[0] = m128i_1.m128i_u8[14];
    m128i_last.m128i_u8[1] = m128i_1.m128i_u8[15];
    for (int i=2;i<16;i++)
    {
        m128i_last.m128i_u8[i] = 0;
    }
    for (int i=0;i<8;i++)
    {
        int u0 = m128i_1.m128i_u8[2*i];
        int u1 = m128i_1.m128i_u8[2*i+1];
        last = (last + u1 + 1)/2;
        u0 = (last + u0 + 1)/2;
        last = u1;
        m128i_1.m128i_u8[2*i+1] = u0;
        m128i_1.m128i_u8[2*i] = 0;
    }
}
//in : m128_1 = whatever, m128_last = u8 U_last 0 0 0 ... 0
//out: m128_1 = avg(U_last, u8[0], u8[1]) 
//              avg(U_last, u8[0], u8[1]) 
//              avg(u8[1], u8[2], u8[3]) 
//              avg(u8[1], u8[2], u8[3])
//              ...
//     m128_last = m128_1.u8[14] m128_1.u8[15] 0 0 0 ... 0
#define AVERAGE_4_PIX_INTRINSICS_5(m128_1, m128_last) \
    {\
    __m128i m128_2 = _mm_slli_si128(m128_1,2);\
    m128_2 = _mm_or_si128(m128_2, m128_last);\
    m128_2 = _mm_avg_epu8(m128_2, m128_1);\
    m128_last = _mm_srli_si128(m128_1,14);\
    m128_2 = _mm_srli_epi16(m128_2, 8);\
    m128_1 = _mm_avg_epu8(m128_1, m128_2);\
    m128_1 = _mm_slli_epi16(m128_1, 8);\
    m128_2 = _mm_srli_epi16(m128_1, 8);\
    m128_1 = _mm_or_si128(m128_1, m128_2);\
    }

static void average_4_pix_intrinsics_5_c(__m128i& m128i_1, __m128i& m128i_last) 
{
    int last=m128i_last.m128i_u8[1];
    m128i_last.m128i_u8[0] = m128i_1.m128i_u8[14];
    m128i_last.m128i_u8[1] = m128i_1.m128i_u8[15];
    for (int i=2;i<16;i++)
    {
        m128i_last.m128i_u8[i] = 0;
    }
    for (int i=0;i<8;i++)
    {
        int u0 = m128i_1.m128i_u8[2*i];
        int u1 = m128i_1.m128i_u8[2*i+1];
        last = (last + u1 + 1)/2;
        u0 = (last + u0 + 1)/2;
        last = u1;
        m128i_1.m128i_u8[2*i+1] = u0;
        m128i_1.m128i_u8[2*i] = u0;
    }
}

static void subsample_and_interlace_2_line_c(BYTE* dst, const BYTE* u, const BYTE* v, int w, int pitch)
{
    const BYTE* end = u + w;
    for (;u<end;dst+=2,u+=2,v+=2)
    {
        dst[0] = (u[0] + u[0+pitch] + 1)/2;
        int tmp1 = (u[1] + u[1+pitch] + 1)/2;
        dst[0] = (dst[0] + tmp1 + 1)/2;                
        dst[1] = (v[0] + v[0+pitch] + 1)/2;
        tmp1 = (v[1] + v[1+pitch] + 1)/2;
        dst[1] = (dst[1] + tmp1 + 1)/2;
    }
}

static __forceinline void subsample_and_interlace_2_line_sse2(BYTE* dst, const BYTE* u, const BYTE* v, int w, int pitch)
{
    const BYTE* end = u + w;
    for (;u<end;dst+=16,u+=16,v+=16)
    {
        __m128i u_1 = _mm_load_si128( reinterpret_cast<const __m128i*>(u) );    
        __m128i u_2 = _mm_load_si128( reinterpret_cast<const __m128i*>(u+pitch) );
        __m128i v_1 = _mm_load_si128( reinterpret_cast<const __m128i*>(v) );    
        __m128i v_2 = _mm_load_si128( reinterpret_cast<const __m128i*>(v+pitch) );
        AVERAGE_4_PIX_INTRINSICS(u_1, u_2);
        AVERAGE_4_PIX_INTRINSICS(v_1, v_2);
        u_1 = _mm_packus_epi16(u_1, u_1);
        v_1 = _mm_packus_epi16(v_1, v_1);
        u_1 = _mm_unpacklo_epi8(u_1, v_1);

        _mm_store_si128( reinterpret_cast<__m128i*>(dst), u_1 );
    }
}

namespace SubPicBlend
{
// Subtitle planes contain premultiplied 8-bit samples and inverse alpha.
// Chroma and alpha are rounded independently during subsampling, so even
// valid inputs can have a nonzero source at alpha 255 or exceed the range.
static inline BYTE Mix(BYTE dst, BYTE src, BYTE alpha)
{
    if (alpha == 255) return dst;
    const int value = ((dst * alpha) >> 8) + src;
    return static_cast<BYTE>(value > 255 ? 255 : value);
}

static inline WORD Mix(WORD dst, BYTE src, BYTE alpha)
{
    if (alpha == 255) return dst;
    const int value = ((dst * alpha) >> 8) + (src << 8);
    return static_cast<WORD>(value > 65535 ? 65535 : value);
}

static inline __m128i Load16(const BYTE* p)
{
    return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
}

static inline __m128i PreserveTransparent(__m128i dst, __m128i mixed, __m128i transparent)
{
    return _mm_or_si128(_mm_and_si128(transparent, dst), _mm_andnot_si128(transparent, mixed));
}

static inline __m128i MixBytes(__m128i dst, __m128i src, __m128i alpha)
{
    const __m128i zero = _mm_setzero_si128();
    const __m128i lo = _mm_mullo_epi16(_mm_unpacklo_epi8(dst, zero), _mm_unpacklo_epi8(alpha, zero));
    const __m128i hi = _mm_mullo_epi16(_mm_unpackhi_epi8(dst, zero), _mm_unpackhi_epi8(alpha, zero));
    const __m128i scaled = _mm_packus_epi16(_mm_srli_epi16(lo, 8), _mm_srli_epi16(hi, 8));
    return PreserveTransparent(dst, _mm_adds_epu8(scaled, src), _mm_cmpeq_epi8(alpha, _mm_set1_epi8(-1)));
}

static inline void Mix16(BYTE* dst, __m128i src, __m128i alpha)
{
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst), MixBytes(Load16(dst), src, alpha));
}

static inline void MixWords(WORD* dst, __m128i src, __m128i alpha)
{
    auto* p = reinterpret_cast<__m128i*>(dst);
    const __m128i original = _mm_loadu_si128(p);
    // Both source and alpha are shifted left by 8. The high product is dst * alpha / 256.
    const __m128i scaled = _mm_mulhi_epu16(original, alpha);
    const __m128i transparent = _mm_cmpeq_epi16(alpha, _mm_set1_epi16(-256));
    _mm_storeu_si128(p, PreserveTransparent(original, _mm_adds_epu16(scaled, src), transparent));
}

static inline void Mix16(WORD* dst, __m128i src, __m128i alpha)
{
    const __m128i zero = _mm_setzero_si128();
    MixWords(dst, _mm_unpacklo_epi8(zero, src), _mm_unpacklo_epi8(zero, alpha));
    MixWords(dst + 8, _mm_unpackhi_epi8(zero, src), _mm_unpackhi_epi8(zero, alpha));
}

// Left-sited 4:2:0. Average vertically, then weight left/center/right 1:2:1,
// rounding up after each average just like pavgb. Replicate the left edge.
static inline int Vertical(const BYTE* p, int pitch)
{
    return (p[0] + p[pitch] + 1) >> 1;
}

static inline BYTE Horizontal(int left, int center, int right)
{
    return static_cast<BYTE>((center + ((left + right + 1) >> 1) + 1) >> 1);
}

static inline BYTE Chroma(const BYTE* p, int x, int pitch)
{
    const int left = Vertical(p + (x ? x - 1 : 0), pitch);
    const int right = Vertical(p + x + 1, pitch);
    return Horizontal(left, Vertical(p + x, pitch), right);
}

static inline __m128i Chroma8(const BYTE* p, int x, int pitch)
{
    __m128i pixels = _mm_avg_epu8(Load16(p + x), Load16(p + x + pitch));
    __m128i previous = _mm_cvtsi32_si128(Vertical(p + (x ? x - 1 : 0), pitch) << 8);
    AVERAGE_4_PIX_INTRINSICS_3(pixels, previous);
    return _mm_packus_epi16(pixels, pixels);
}
} // namespace SubPicBlend

// dst can alias either plane. Carry the previous column before overwriting it.
static inline void hleft_vmid_subsample_and_interlace_2_line_c(
    BYTE* dst, const BYTE* u, const BYTE* v, int w, int pitch, int last_src_id = 0)
{
    using namespace SubPicBlend;
    if (w < 2) return;
    int lastU = Vertical(u + last_src_id, pitch);
    int lastV = Vertical(v + last_src_id, pitch);
    for (int x = 0; x + 2 <= w; x += 2) {
        const int nextU = Vertical(u + x + 1, pitch);
        const int nextV = Vertical(v + x + 1, pitch);
        const int centerU = Vertical(u + x, pitch);
        const int centerV = Vertical(v + x, pitch);
        dst[x] = Horizontal(lastU, centerU, nextU);
        dst[x + 1] = Horizontal(lastV, centerV, nextV);
        lastU = nextU;
        lastV = nextV;
    }
}

static inline void hleft_vmid_subsample_and_interlace_2_line_sse2(
    BYTE* dst, const BYTE* u, const BYTE* v, int w, int pitch)
{
    using namespace SubPicBlend;
    if (w < 2) return;
    const int end = w & ~15;
    if (end != w) {
        // Process the tail first, while its left neighbor is still available.
        hleft_vmid_subsample_and_interlace_2_line_c(dst + end, u + end, v + end,
            w - end, pitch, end ? -1 : 0);
    }
    if (!end) return;
    __m128i lastU = _mm_cvtsi32_si128(Vertical(u, pitch) << 8);
    __m128i lastV = _mm_cvtsi32_si128(Vertical(v, pitch) << 8);
    for (int x = 0; x < end; x += 16) {
        __m128i a = _mm_avg_epu8(Load16(u + x), Load16(u + x + pitch));
        __m128i b = _mm_avg_epu8(Load16(v + x), Load16(v + x + pitch));
        AVERAGE_4_PIX_INTRINSICS_3(a, lastU);
        AVERAGE_4_PIX_INTRINSICS_4(b, lastV);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + x), _mm_or_si128(a, b));
    }
}

#endif // __XY_INTRINSICS_D66EF42F_67BC_47F4_A70D_40F1AB80F376_H__
