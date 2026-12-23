#pragma once
/* Test only (NOTES fix 372): the NEON intrinsics that runtime/ppu/ppu_vmx.h and project/ds_draw_native.cpp use
 * (fix 376: and project/ds_phys_native.cpp), written in
 * plain C after their Arm definitions, so that the arm64 forms can be run on an x86 PC. neon_forms.py puts this folder in
 * front of the include path. It checks the logic of those forms, not an arm64 compiler or its speed. */
#include <stdint.h>
#include <string.h>
#include <math.h>
typedef struct { uint32_t v[4]; } uint32x4_t; typedef struct { float v[4]; } float32x4_t; typedef struct { uint8_t v[16]; } uint8x16_t; typedef struct { int32_t v[4]; } int32x4_t;
#define N static inline
#define E4(T, x) T r; for (int i = 0; i < 4; i++) r.v[i] = (x); return r
N uint8x16_t vld1q_u8(const uint8_t* p) { uint8x16_t r; memcpy(&r, p, 16); return r; }
N void vst1q_u8(uint8_t* p, uint8x16_t v) { memcpy(p, &v, 16); }
N uint8x16_t vrev32q_u8(uint8x16_t a) { uint8x16_t r; for (int i = 0; i < 16; i++) r.v[i] = a.v[i ^ 3]; return r; }
N uint32x4_t vreinterpretq_u32_u8(uint8x16_t a) { uint32x4_t r; memcpy(&r, &a, 16); return r; }
N uint8x16_t vreinterpretq_u8_u32(uint32x4_t a) { uint8x16_t r; memcpy(&r, &a, 16); return r; }
N uint32x4_t vreinterpretq_u32_f32(float32x4_t a) { uint32x4_t r; memcpy(&r, &a, 16); return r; }
N float32x4_t vreinterpretq_f32_u32(uint32x4_t a) { float32x4_t r; memcpy(&r, &a, 16); return r; }
N uint32x4_t vdupq_n_u32(uint32_t x) { E4(uint32x4_t, x); }
#define vdupq_laneq_u32(a, k) vdupq_n_u32((a).v[k])
N uint32x4_t vandq_u32(uint32x4_t a, uint32x4_t b) { E4(uint32x4_t, a.v[i] & b.v[i]); }
N uint32x4_t vorrq_u32(uint32x4_t a, uint32x4_t b) { E4(uint32x4_t, a.v[i] | b.v[i]); }
N uint32x4_t vbicq_u32(uint32x4_t a, uint32x4_t b) { E4(uint32x4_t, a.v[i] & ~b.v[i]); }
N uint32x4_t vbslq_u32(uint32x4_t m, uint32x4_t a, uint32x4_t b) { E4(uint32x4_t, (a.v[i] & m.v[i]) | (b.v[i] & ~m.v[i])); }
N uint32x4_t vceqzq_u32(uint32x4_t a) { E4(uint32x4_t, a.v[i] == 0 ? ~0u : 0); }
N uint32x4_t vcgtq_u32(uint32x4_t a, uint32x4_t b) { E4(uint32x4_t, a.v[i] > b.v[i] ? ~0u : 0); }
N uint32x4_t vceqq_f32(float32x4_t a, float32x4_t b) { E4(uint32x4_t, a.v[i] == b.v[i] ? ~0u : 0); }
N uint32x4_t vcgeq_f32(float32x4_t a, float32x4_t b) { E4(uint32x4_t, a.v[i] >= b.v[i] ? ~0u : 0); }
N uint32x4_t vcgtq_f32(float32x4_t a, float32x4_t b) { E4(uint32x4_t, a.v[i] > b.v[i] ? ~0u : 0); }
N uint32x4_t vcleq_f32(float32x4_t a, float32x4_t b) { E4(uint32x4_t, a.v[i] <= b.v[i] ? ~0u : 0); }
N float32x4_t vnegq_f32(float32x4_t a) { uint32x4_t u = vreinterpretq_u32_f32(a); for (int i = 0; i < 4; i++) u.v[i] ^= 0x80000000u; return vreinterpretq_f32_u32(u); }
/* a NaN made of numbers is 0x7FC00000 on Arm, 0xFFC00000 on x86 (fix 447) */
N float arm_nan(float r, float a, float b) { const uint32_t q = 0x7FC00000u; if (r != r && a == a && b == b) memcpy(&r, &q, 4); return r; }
N float32x4_t vaddq_f32(float32x4_t a, float32x4_t b) { E4(float32x4_t, arm_nan(a.v[i] + b.v[i], a.v[i], b.v[i])); }
N float32x4_t vsubq_f32(float32x4_t a, float32x4_t b) { E4(float32x4_t, arm_nan(a.v[i] - b.v[i], a.v[i], b.v[i])); }
N float32x4_t vdivq_f32(float32x4_t a, float32x4_t b) { E4(float32x4_t, arm_nan(a.v[i] / b.v[i], a.v[i], b.v[i])); }
N float32x4_t vsqrtq_f32(float32x4_t a) { E4(float32x4_t, arm_nan(sqrtf(a.v[i]), a.v[i], a.v[i])); }
N float32x4_t vmaxq_f32(float32x4_t a, float32x4_t b) { E4(float32x4_t, a.v[i] != a.v[i] || b.v[i] != b.v[i] ? a.v[i] + b.v[i] : a.v[i] == b.v[i] ? (signbit(a.v[i]) ? b.v[i] : a.v[i]) : a.v[i] > b.v[i] ? a.v[i] : b.v[i]); }
N float32x4_t vminq_f32(float32x4_t a, float32x4_t b) { E4(float32x4_t, a.v[i] != a.v[i] || b.v[i] != b.v[i] ? a.v[i] + b.v[i] : a.v[i] == b.v[i] ? (signbit(a.v[i]) ? a.v[i] : b.v[i]) : a.v[i] < b.v[i] ? a.v[i] : b.v[i]); }
N float32x4_t vfmaq_f32(float32x4_t a, float32x4_t b, float32x4_t c) { E4(float32x4_t, fmaf(b.v[i], c.v[i], a.v[i])); }   /* a + b * c */
typedef struct { uint16_t v[8]; } uint16x8_t; typedef struct { uint64_t v[2]; } uint64x2_t;
#define E8(x) uint16x8_t r; for (int i = 0; i < 8; i++) r.v[i] = (uint16_t)(x); return r
N uint16x8_t vld1q_u16(const uint16_t* p) { uint16x8_t r; memcpy(&r, p, 16); return r; }
N uint8x16_t vrev16q_u8(uint8x16_t a) { uint8x16_t r; for (int i = 0; i < 16; i++) r.v[i] = a.v[i ^ 1]; return r; }
N uint16x8_t vreinterpretq_u16_u8(uint8x16_t a) { uint16x8_t r; memcpy(&r, &a, 16); return r; }
N uint64x2_t vreinterpretq_u64_u16(uint16x8_t a) { uint64x2_t r; memcpy(&r, &a, 16); return r; }
N uint16x8_t vandq_u16(uint16x8_t a, uint16x8_t b) { E8(a.v[i] & b.v[i]); }
N uint16x8_t veorq_u16(uint16x8_t a, uint16x8_t b) { E8(a.v[i] ^ b.v[i]); }
N uint16x8_t vaddq_u16(uint16x8_t a, uint16x8_t b) { E8(a.v[i] + b.v[i]); }
#define vgetq_lane_u64(a, k) ((a).v[k])
N uint32_t vminvq_u32(uint32x4_t a) { uint32_t m = a.v[0]; for (int i = 1; i < 4; i++) if (a.v[i] < m) m = a.v[i]; return m; }
N uint32_t vmaxvq_u32(uint32x4_t a) { uint32_t m = a.v[0]; for (int i = 1; i < 4; i++) if (a.v[i] > m) m = a.v[i]; return m; }
/* the ones project/ds_fx_spu.cpp uses besides (fix 377) */
#include <immintrin.h>
N uint8x16_t vreinterpretq_u8_f32(float32x4_t a) { uint8x16_t r; memcpy(&r, &a, 16); return r; }
N float32x4_t vreinterpretq_f32_u8(uint8x16_t a) { float32x4_t r; memcpy(&r, &a, 16); return r; }
N uint32x4_t vshlq_u32(uint32x4_t a, int32x4_t n) { E4(uint32x4_t, a.v[i] << n.v[i]); }   /* 0 to 31 only */
N int32x4_t vreinterpretq_s32_u32(uint32x4_t a) { int32x4_t r; memcpy(&r, &a, 16); return r; }
N float32x4_t vld1q_f32(const float* p) { float32x4_t r; memcpy(&r, p, 16); return r; }
N uint32x4_t vld1q_u32(const uint32_t* p) { uint32x4_t r; memcpy(&r, p, 16); return r; }
N float32x4_t vdupq_n_f32(float x) { E4(float32x4_t, x); }
N int32x4_t vdupq_n_s32(int32_t x) { E4(int32x4_t, x); }
#define vdupq_laneq_f32(a, k) vdupq_n_f32((a).v[k])
#define vgetq_lane_f32(a, k) ((a).v[k])
#define vgetq_lane_u32(a, k) ((a).v[k])
#define vgetq_lane_s32(a, k) ((a).v[k])
N uint32x4_t vsetq_lane_u32(uint32_t x, uint32x4_t a, int k) { a.v[k] = x; return a; }
N float32x4_t vextq_f32(float32x4_t a, float32x4_t b, int k) { E4(float32x4_t, i + k < 4 ? a.v[i + k] : b.v[i + k - 4]); }
N float32x4_t vmulq_f32(float32x4_t a, float32x4_t b) { E4(float32x4_t, a.v[i] * b.v[i]); }
N float32x4_t vbslq_f32(uint32x4_t m, float32x4_t a, float32x4_t b) { return vreinterpretq_f32_u32(vbslq_u32(m, vreinterpretq_u32_f32(a), vreinterpretq_u32_f32(b))); }
N uint32x4_t veorq_u32(uint32x4_t a, uint32x4_t b) { E4(uint32x4_t, a.v[i] ^ b.v[i]); }
N uint32x4_t vsubq_u32(uint32x4_t a, uint32x4_t b) { E4(uint32x4_t, a.v[i] - b.v[i]); }
N uint32x4_t vceqq_u32(uint32x4_t a, uint32x4_t b) { E4(uint32x4_t, a.v[i] == b.v[i] ? ~0u : 0); }
N uint32x4_t vcltzq_s32(int32x4_t a) { E4(uint32x4_t, a.v[i] < 0 ? ~0u : 0); }
N uint32x4_t vcgtq_s32(int32x4_t a, int32x4_t b) { E4(uint32x4_t, a.v[i] > b.v[i] ? ~0u : 0); }
N int32x4_t vmaxq_s32(int32x4_t a, int32x4_t b) { E4(int32x4_t, a.v[i] > b.v[i] ? a.v[i] : b.v[i]); }
N int32x4_t vcvtq_s32_f32(float32x4_t a) { E4(int32x4_t, _mm_cvttss_si32(_mm_set_ss(a.v[i]))); }   /* out of range: "invalid" is raised, the value differs from Arm's */
#undef N
