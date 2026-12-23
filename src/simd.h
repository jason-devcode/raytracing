// Capa SIMD mínima: un tipo "vfloat" con W carriles (lanes) de float.
//
// El código del raytracer se escribe una vez con estas operaciones, y aquí se elige
// cómo se ejecutan:
//   W = 16  AVX-512  (_mm512_*)  si la CPU lo tiene  (tu i7 Tiger Lake sí)
//   W = 8   AVX2     (_mm256_*)
//   W = 1   escalar  (sin SIMD, para comparar)
// Se puede forzar con -DRT_SIMD=1, 8 o 16 (opción RT_SIMD de CMake).
#pragma once
#include <cmath>
#include <cstdint>
#include <immintrin.h>

#ifndef RT_SIMD
#  if defined(__AVX512F__)
#    define RT_SIMD 16
#  elif defined(__AVX2__)
#    define RT_SIMD 8
#  else
#    define RT_SIMD 1
#  endif
#endif

namespace simd {

#if RT_SIMD == 16
constexpr int W = 16;
struct vfloat { __m512 v; };
struct vmask { __mmask16 m; };
inline vfloat load(const float* p) { return {_mm512_loadu_ps(p)}; }
inline vfloat set1(float x) { return {_mm512_set1_ps(x)}; }
inline vfloat operator+(vfloat a, vfloat b) { return {_mm512_add_ps(a.v, b.v)}; }
inline vfloat operator-(vfloat a, vfloat b) { return {_mm512_sub_ps(a.v, b.v)}; }
inline vfloat operator*(vfloat a, vfloat b) { return {_mm512_mul_ps(a.v, b.v)}; }
inline vfloat fmadd(vfloat a, vfloat b, vfloat c) { return {_mm512_fmadd_ps(a.v, b.v, c.v)}; } // a*b+c
inline vfloat sqrt(vfloat a) { return {_mm512_sqrt_ps(a.v)}; }
inline vfloat max(vfloat a, vfloat b) { return {_mm512_max_ps(a.v, b.v)}; }
inline vmask operator<(vfloat a, vfloat b) { return {_mm512_cmp_ps_mask(a.v, b.v, _CMP_LT_OQ)}; }
inline vmask operator>=(vfloat a, vfloat b) { return {_mm512_cmp_ps_mask(a.v, b.v, _CMP_GE_OQ)}; }
inline vmask operator&(vmask a, vmask b) { return {__mmask16(a.m & b.m)}; }
inline vfloat select(vmask m, vfloat a, vfloat b) { return {_mm512_mask_blend_ps(m.m, b.v, a.v)}; } // m ? a : b
inline uint32_t bits(vmask m) { return m.m; }
inline void store(float* p, vfloat a) { _mm512_storeu_ps(p, a.v); }
inline vfloat operator/(vfloat a, vfloat b) { return {_mm512_div_ps(a.v, b.v)}; }
inline vfloat min(vfloat a, vfloat b) { return {_mm512_min_ps(a.v, b.v)}; }
inline vfloat abs(vfloat a) { return {_mm512_abs_ps(a.v)}; }
inline vfloat floor(vfloat a) { return {_mm512_roundscale_ps(a.v, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC)}; }
inline vmask operator>(vfloat a, vfloat b) { return {_mm512_cmp_ps_mask(a.v, b.v, _CMP_GT_OQ)}; }
inline vmask operator<=(vfloat a, vfloat b) { return {_mm512_cmp_ps_mask(a.v, b.v, _CMP_LE_OQ)}; }
inline vmask operator|(vmask a, vmask b) { return {__mmask16(a.m | b.m)}; }
inline vmask operator~(vmask a) { return {__mmask16(~a.m)}; }
inline vmask maskAll() { return {__mmask16(0xFFFF)}; }
inline vmask maskNone() { return {__mmask16(0)}; }
inline vmask maskFromBits(uint32_t b) { return {__mmask16(b)}; }
// Enteros de 32 bits (para el hash de las casillas).
struct vint { __m512i v; };
inline vint set1i(int32_t x) { return {_mm512_set1_epi32(x)}; }
inline vint operator+(vint a, vint b) { return {_mm512_add_epi32(a.v, b.v)}; }
inline vint operator*(vint a, vint b) { return {_mm512_mullo_epi32(a.v, b.v)}; }
inline vint operator^(vint a, vint b) { return {_mm512_xor_si512(a.v, b.v)}; }
template <int N> inline vint srl(vint a) { return {_mm512_srli_epi32(a.v, N)}; }
inline vint toInt(vfloat a) { return {_mm512_cvttps_epi32(a.v)}; }
inline vfloat toFloat(vint a) { return {_mm512_cvtepi32_ps(a.v)}; }
inline vint select(vmask m, vint a, vint b) { return {_mm512_mask_blend_epi32(m.m, b.v, a.v)}; }
inline void store(int32_t* p, vint a) { _mm512_storeu_si512(p, a.v); }

#elif RT_SIMD == 8
constexpr int W = 8;
struct vfloat { __m256 v; };
struct vmask { __m256 m; };
inline vfloat load(const float* p) { return {_mm256_loadu_ps(p)}; }
inline vfloat set1(float x) { return {_mm256_set1_ps(x)}; }
inline vfloat operator+(vfloat a, vfloat b) { return {_mm256_add_ps(a.v, b.v)}; }
inline vfloat operator-(vfloat a, vfloat b) { return {_mm256_sub_ps(a.v, b.v)}; }
inline vfloat operator*(vfloat a, vfloat b) { return {_mm256_mul_ps(a.v, b.v)}; }
inline vfloat fmadd(vfloat a, vfloat b, vfloat c) { return {_mm256_fmadd_ps(a.v, b.v, c.v)}; }
inline vfloat sqrt(vfloat a) { return {_mm256_sqrt_ps(a.v)}; }
inline vfloat max(vfloat a, vfloat b) { return {_mm256_max_ps(a.v, b.v)}; }
inline vmask operator<(vfloat a, vfloat b) { return {_mm256_cmp_ps(a.v, b.v, _CMP_LT_OQ)}; }
inline vmask operator>=(vfloat a, vfloat b) { return {_mm256_cmp_ps(a.v, b.v, _CMP_GE_OQ)}; }
inline vmask operator&(vmask a, vmask b) { return {_mm256_and_ps(a.m, b.m)}; }
inline vfloat select(vmask m, vfloat a, vfloat b) { return {_mm256_blendv_ps(b.v, a.v, m.m)}; }
inline uint32_t bits(vmask m) { return uint32_t(_mm256_movemask_ps(m.m)); }
inline void store(float* p, vfloat a) { _mm256_storeu_ps(p, a.v); }
inline vfloat operator/(vfloat a, vfloat b) { return {_mm256_div_ps(a.v, b.v)}; }
inline vfloat min(vfloat a, vfloat b) { return {_mm256_min_ps(a.v, b.v)}; }
inline vfloat abs(vfloat a) { return {_mm256_andnot_ps(_mm256_set1_ps(-0.0f), a.v)}; }
inline vfloat floor(vfloat a) { return {_mm256_floor_ps(a.v)}; }
inline vmask operator>(vfloat a, vfloat b) { return {_mm256_cmp_ps(a.v, b.v, _CMP_GT_OQ)}; }
inline vmask operator<=(vfloat a, vfloat b) { return {_mm256_cmp_ps(a.v, b.v, _CMP_LE_OQ)}; }
inline vmask operator|(vmask a, vmask b) { return {_mm256_or_ps(a.m, b.m)}; }
inline vmask operator~(vmask a) { return {_mm256_xor_ps(a.m, _mm256_castsi256_ps(_mm256_set1_epi32(-1)))}; }
inline vmask maskAll() { return {_mm256_castsi256_ps(_mm256_set1_epi32(-1))}; }
inline vmask maskNone() { return {_mm256_setzero_ps()}; }
inline vmask maskFromBits(uint32_t b) {
    const __m256i lane = _mm256_setr_epi32(1, 2, 4, 8, 16, 32, 64, 128);
    __m256i v = _mm256_and_si256(_mm256_set1_epi32(int32_t(b)), lane);
    return {_mm256_castsi256_ps(_mm256_cmpeq_epi32(v, lane))};
}
struct vint { __m256i v; };
inline vint set1i(int32_t x) { return {_mm256_set1_epi32(x)}; }
inline vint operator+(vint a, vint b) { return {_mm256_add_epi32(a.v, b.v)}; }
inline vint operator*(vint a, vint b) { return {_mm256_mullo_epi32(a.v, b.v)}; }
inline vint operator^(vint a, vint b) { return {_mm256_xor_si256(a.v, b.v)}; }
template <int N> inline vint srl(vint a) { return {_mm256_srli_epi32(a.v, N)}; }
inline vint toInt(vfloat a) { return {_mm256_cvttps_epi32(a.v)}; }
inline vfloat toFloat(vint a) { return {_mm256_cvtepi32_ps(a.v)}; }
inline vint select(vmask m, vint a, vint b) {
    return {_mm256_castps_si256(_mm256_blendv_ps(_mm256_castsi256_ps(b.v), _mm256_castsi256_ps(a.v), m.m))};
}
inline void store(int32_t* p, vint a) { _mm256_storeu_si256(reinterpret_cast<__m256i*>(p), a.v); }

#else
constexpr int W = 1;
struct vfloat { float v; };
struct vmask { bool m; };
inline vfloat load(const float* p) { return {*p}; }
inline vfloat set1(float x) { return {x}; }
inline vfloat operator+(vfloat a, vfloat b) { return {a.v + b.v}; }
inline vfloat operator-(vfloat a, vfloat b) { return {a.v - b.v}; }
inline vfloat operator*(vfloat a, vfloat b) { return {a.v * b.v}; }
inline vfloat fmadd(vfloat a, vfloat b, vfloat c) { return {a.v * b.v + c.v}; }
inline vfloat sqrt(vfloat a) { return {std::sqrt(a.v)}; }
inline vfloat max(vfloat a, vfloat b) { return {a.v > b.v ? a.v : b.v}; }
inline vmask operator<(vfloat a, vfloat b) { return {a.v < b.v}; }
inline vmask operator>=(vfloat a, vfloat b) { return {a.v >= b.v}; }
inline vmask operator&(vmask a, vmask b) { return {a.m && b.m}; }
inline vfloat select(vmask m, vfloat a, vfloat b) { return {m.m ? a.v : b.v}; }
inline uint32_t bits(vmask m) { return m.m ? 1u : 0u; }
inline void store(float* p, vfloat a) { *p = a.v; }
inline vfloat operator/(vfloat a, vfloat b) { return {a.v / b.v}; }
inline vfloat min(vfloat a, vfloat b) { return {a.v < b.v ? a.v : b.v}; }
inline vfloat abs(vfloat a) { return {std::fabs(a.v)}; }
inline vfloat floor(vfloat a) { return {std::floor(a.v)}; }
inline vmask operator>(vfloat a, vfloat b) { return {a.v > b.v}; }
inline vmask operator<=(vfloat a, vfloat b) { return {a.v <= b.v}; }
inline vmask operator|(vmask a, vmask b) { return {a.m || b.m}; }
inline vmask operator~(vmask a) { return {!a.m}; }
inline vmask maskAll() { return {true}; }
inline vmask maskNone() { return {false}; }
inline vmask maskFromBits(uint32_t b) { return {(b & 1u) != 0}; }
struct vint { int32_t v; };
inline vint set1i(int32_t x) { return {x}; }
inline vint operator+(vint a, vint b) { return {int32_t(uint32_t(a.v) + uint32_t(b.v))}; }
inline vint operator*(vint a, vint b) { return {int32_t(uint32_t(a.v) * uint32_t(b.v))}; }
inline vint operator^(vint a, vint b) { return {a.v ^ b.v}; }
template <int N> inline vint srl(vint a) { return {int32_t(uint32_t(a.v) >> N)}; }
inline vint toInt(vfloat a) { return {int32_t(a.v)}; }
inline vfloat toFloat(vint a) { return {float(a.v)}; }
inline vint select(vmask m, vint a, vint b) { return {m.m ? a.v : b.v}; }
inline void store(int32_t* p, vint a) { *p = a.v; }
#endif

inline vfloat operator-(vfloat a) { return set1(0.0f) - a; }
inline bool any(vmask m) { return bits(m) != 0; }

} // namespace simd
