/*
 * PROJECT:    RC95-OS SDK tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Compile x86 SIMD intrinsic headers with each target compiler
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95
 */

#include <intrin.h>
#include <malloc.h>
#include <pmmintrin.h>

typedef char RC95_M64_Size[(sizeof(__m64) == 8) ? 1 : -1];
typedef char RC95_M128_Size[(sizeof(__m128) == 16) ? 1 : -1];
typedef char RC95_M128i_Size[(sizeof(__m128i) == 16) ? 1 : -1];
typedef char RC95_M128d_Size[(sizeof(__m128d) == 16) ? 1 : -1];

/* Only this function may use SSE2. An ordinary translation unit must be
 * able to include the headers even when the target CPU lacks SSE2. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((target("sse2")))
#endif
int Rc95CompileSimdIntrinsics(int value, float input)
{
    __m128 root = _mm_sqrt_ss(_mm_set_ss(input));
    __m128i sum = _mm_add_epi32(_mm_set1_epi32(value), _mm_set1_epi32(1));
#if defined(_M_IX86)
    __m64 mmx = _mm_add_pi32(_mm_cvtsi32_si64(value), _mm_cvtsi32_si64(1));
    int result = _mm_cvtsi64_si32(mmx);
    _mm_empty();
#else
    int result = value;
#endif
    return result + _mm_cvtsi128_si32(sum) + _mm_cvtss_si32(root);
}
