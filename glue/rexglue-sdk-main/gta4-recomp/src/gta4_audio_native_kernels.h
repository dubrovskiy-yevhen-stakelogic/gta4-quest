#pragma once

// Native, bit-exact versions of the hottest kernels of the guest audio mix thread. This header holds the arithmetic
// only: host pointers to big-endian guest floats in, no PPC context and no guest calls. The guest-level part
// (arguments, guards, object fields) is in gta4_audio_native_guest.h, hooks in gta4_audio_native.cpp.
//
// What "bit-exact" rests on:
//  * a guest scalar op is float(double op) with flush-to-zero OFF. For + - * / of two floats this is the plain float op
//    (53 >= 2 * 24 + 2 bits, so the second rounding is innocuous). NOT for fmadds: float(fma(double)) rounds to 53 and
//    then to 24 bits, and differs from a float fma when the 53-bit value lands on a midpoint. The product of two floats is
//    exact in double, so fma(a, b, c) == a * b + c in double.
//  * a guest vector op is the float op with flush-to-zero ON; vmaddfp is fused (REX_FUSED_VMADDFP).
//  * the recurrences (biquads, limiter envelope) run speculatively with float fma (short latency) and are checked in the
//    same pass against the double form; a difference (about 1 in 2^29 operations) reruns the block in the double form.
//  * NaN / infinity: a kernel that meets one says so and the caller runs the original on the untouched input.
// The caller sets the flush mode of the FPU (each function says which one it needs).

#include <cstdint>
#include <cstring>

#include <simde/x86/fma.h>
#include <simde/x86/sse4.1.h>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#if defined(__clang__)
#pragma clang fp contract(off)
#endif

namespace gta4::audio_native {

inline constexpr uint32_t kBlock = 256;  // samples of one mix quantum

//----------------------------------------------------------------------------------------------------------------------
// Thin portable layer. F4 / U4 lanes are in guest element order (lane 0 = lowest address).
//----------------------------------------------------------------------------------------------------------------------
#if defined(__aarch64__)

using F4 = float32x4_t;
using U4 = uint32x4_t;
using F2 = float32x2_t;
using D2 = float64x2_t;

inline F4 LoadBe(const uint8_t* p) { return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p))); }
inline void StoreBe(uint8_t* p, F4 v) { vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_f32(v))); }
inline F4 Load(const float* p) { return vld1q_f32(p); }
inline void Store(float* p, F4 v) { vst1q_f32(p, v); }
inline F4 Splat(float v) { return vdupq_n_f32(v); }
inline F4 Add(F4 a, F4 b) { return vaddq_f32(a, b); }
inline F4 Sub(F4 a, F4 b) { return vsubq_f32(a, b); }
inline F4 Mul(F4 a, F4 b) { return vmulq_f32(a, b); }
inline F4 Div(F4 a, F4 b) { return vdivq_f32(a, b); }
template <int kLane>
inline F4 MulLane(F4 a, F4 b) { return vmulq_laneq_f32(a, b, kLane); }
inline F4 FusedMadd(F4 a, F4 b, F4 c) { return vfmaq_f32(c, a, b); }  // a * b + c, one rounding
inline U4 Bits(F4 a) { return vreinterpretq_u32_f32(a); }
inline F4 FromBits(U4 a) { return vreinterpretq_f32_u32(a); }
inline U4 SplatU(uint32_t v) { return vdupq_n_u32(v); }
inline U4 LoadU(const uint32_t* p) { return vld1q_u32(p); }
inline void StoreU(uint32_t* p, U4 v) { vst1q_u32(p, v); }
inline U4 AddU(U4 a, U4 b) { return vaddq_u32(a, b); }
inline U4 AndU(U4 a, U4 b) { return vandq_u32(a, b); }
inline U4 OrU(U4 a, U4 b) { return vorrq_u32(a, b); }
inline U4 XorU(U4 a, U4 b) { return veorq_u32(a, b); }
inline U4 EqU(U4 a, U4 b) { return vceqq_u32(a, b); }
inline U4 GeF(F4 a, F4 b) { return vcgeq_f32(a, b); }
inline F4 Select(U4 mask, F4 a, F4 b) { return vbslq_f32(mask, a, b); }  // mask ? a : b
// Greater of two non-negative int32 lanes.
inline U4 MaxI(U4 a, U4 b) { return vmaxq_u32(a, b); }
inline uint32_t HorizontalMaxU(U4 a) { return vmaxvq_u32(a); }
inline bool AnyBit(U4 a) { return vmaxvq_u32(a) != 0; }

inline D2 WidenLow(F4 a) { return vcvt_f64_f32(vget_low_f32(a)); }
inline D2 WidenHigh(F4 a) { return vcvt_high_f64_f32(a); }
inline F4 Narrow(D2 low, D2 high) { return vcvt_high_f32_f64(vcvt_f32_f64(low), high); }
inline D2 FusedMaddD(D2 a, D2 b, D2 c) { return vfmaq_f64(c, a, b); }
inline D2 SplatD(double v) { return vdupq_n_f64(v); }

inline F2 Make2(float a, float b) { return vset_lane_f32(b, vdup_n_f32(a), 1); }
inline F2 Splat2(float v) { return vdup_n_f32(v); }
inline F2 Add2(F2 a, F2 b) { return vadd_f32(a, b); }
inline F2 Mul2(F2 a, F2 b) { return vmul_f32(a, b); }
inline F2 FusedMadd2(F2 a, F2 b, F2 c) { return vfma_f32(c, a, b); }
inline D2 Widen2(F2 a) { return vcvt_f64_f32(a); }
inline F2 Narrow2(D2 a) { return vcvt_f32_f64(a); }
inline float Lane0(F2 a) { return vget_lane_f32(a, 0); }
inline float Lane1(F2 a) { return vget_lane_f32(a, 1); }
// {*p, a[0]}
inline F2 Shift2(const float* p, F2 a) { return vzip1_f32(vld1_dup_f32(p), a); }
inline void StoreLane1(float* p, F2 a) { vst1_lane_f32(p, a, 1); }
using B2 = uint32x2_t;
inline B2 Zero2() { return vdup_n_u32(0); }
inline B2 Diff2(B2 acc, F2 a, F2 b) {
  return vorr_u32(acc, veor_u32(vreinterpret_u32_f32(a), vreinterpret_u32_f32(b)));
}
inline bool Any2(B2 a) { return vget_lane_u64(vreinterpret_u64_u32(a), 0) != 0; }

#else  // the same through SSE4.1 + FMA (host tests, x86 desktop builds)

using F4 = simde__m128;
using U4 = simde__m128i;
using F2 = simde__m128;  // upper two lanes unused
using D2 = simde__m128d;

inline U4 Swap32(U4 v) {
  return simde_mm_shuffle_epi8(v, simde_mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12));
}
inline F4 LoadBe(const uint8_t* p) {
  return simde_mm_castsi128_ps(Swap32(simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(p))));
}
inline void StoreBe(uint8_t* p, F4 v) {
  simde_mm_storeu_si128(reinterpret_cast<simde__m128i*>(p), Swap32(simde_mm_castps_si128(v)));
}
inline F4 Load(const float* p) { return simde_mm_loadu_ps(p); }
inline void Store(float* p, F4 v) { simde_mm_storeu_ps(p, v); }
inline F4 Splat(float v) { return simde_mm_set1_ps(v); }
inline F4 Add(F4 a, F4 b) { return simde_mm_add_ps(a, b); }
inline F4 Sub(F4 a, F4 b) { return simde_mm_sub_ps(a, b); }
inline F4 Mul(F4 a, F4 b) { return simde_mm_mul_ps(a, b); }
inline F4 Div(F4 a, F4 b) { return simde_mm_div_ps(a, b); }
template <int kLane>
inline F4 MulLane(F4 a, F4 b) { return simde_mm_mul_ps(a, simde_mm_shuffle_ps(b, b, kLane * 0x55)); }
inline F4 FusedMadd(F4 a, F4 b, F4 c) { return simde_mm_fmadd_ps(a, b, c); }
inline U4 Bits(F4 a) { return simde_mm_castps_si128(a); }
inline F4 FromBits(U4 a) { return simde_mm_castsi128_ps(a); }
inline U4 SplatU(uint32_t v) { return simde_mm_set1_epi32(int32_t(v)); }
inline U4 LoadU(const uint32_t* p) { return simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(p)); }
inline void StoreU(uint32_t* p, U4 v) { simde_mm_storeu_si128(reinterpret_cast<simde__m128i*>(p), v); }
inline U4 AddU(U4 a, U4 b) { return simde_mm_add_epi32(a, b); }
inline U4 AndU(U4 a, U4 b) { return simde_mm_and_si128(a, b); }
inline U4 OrU(U4 a, U4 b) { return simde_mm_or_si128(a, b); }
inline U4 XorU(U4 a, U4 b) { return simde_mm_xor_si128(a, b); }
inline U4 EqU(U4 a, U4 b) { return simde_mm_cmpeq_epi32(a, b); }
inline U4 GeF(F4 a, F4 b) { return simde_mm_castps_si128(simde_mm_cmpge_ps(a, b)); }
inline F4 Select(U4 mask, F4 a, F4 b) { return simde_mm_blendv_ps(b, a, simde_mm_castsi128_ps(mask)); }
inline U4 MaxI(U4 a, U4 b) { return simde_mm_max_epi32(a, b); }
inline uint32_t HorizontalMaxU(U4 a) {
  uint32_t v[4];
  StoreU(v, a);
  uint32_t m = v[0];
  for (uint32_t x : v) m = x > m ? x : m;
  return m;
}
inline bool AnyBit(U4 a) { return !simde_mm_testz_si128(a, a); }

inline D2 WidenLow(F4 a) { return simde_mm_cvtps_pd(a); }
inline D2 WidenHigh(F4 a) { return simde_mm_cvtps_pd(simde_mm_movehl_ps(a, a)); }
inline F4 Narrow(D2 low, D2 high) { return simde_mm_movelh_ps(simde_mm_cvtpd_ps(low), simde_mm_cvtpd_ps(high)); }
inline D2 FusedMaddD(D2 a, D2 b, D2 c) { return simde_mm_fmadd_pd(a, b, c); }
inline D2 SplatD(double v) { return simde_mm_set1_pd(v); }

inline F2 Make2(float a, float b) { return simde_mm_setr_ps(a, b, 0.0f, 0.0f); }
inline F2 Splat2(float v) { return Make2(v, v); }
inline F2 Add2(F2 a, F2 b) { return simde_mm_add_ps(a, b); }
inline F2 Mul2(F2 a, F2 b) { return simde_mm_mul_ps(a, b); }
inline F2 FusedMadd2(F2 a, F2 b, F2 c) { return simde_mm_fmadd_ps(a, b, c); }
inline D2 Widen2(F2 a) { return simde_mm_cvtps_pd(a); }
inline F2 Narrow2(D2 a) { return simde_mm_cvtpd_ps(a); }
inline float Lane0(F2 a) { return simde_mm_cvtss_f32(a); }
inline float Lane1(F2 a) { return simde_mm_cvtss_f32(simde_mm_shuffle_ps(a, a, 0x55)); }
inline F2 Shift2(const float* p, F2 a) {
  return simde_mm_movelh_ps(simde_mm_unpacklo_ps(simde_mm_load_ss(p), a), simde_mm_setzero_ps());
}
inline void StoreLane1(float* p, F2 a) { *p = Lane1(a); }
using B2 = simde__m128i;
inline B2 Zero2() { return simde_mm_setzero_si128(); }
inline B2 Diff2(B2 acc, F2 a, F2 b) { return OrU(acc, XorU(Bits(a), Bits(b))); }
inline bool Any2(B2 a) { return (simde_mm_cvtsi128_si64(a)) != 0; }

#endif

inline uint32_t FloatBits(float v) {
  uint32_t b;
  std::memcpy(&b, &v, 4);
  return b;
}
inline float BitsFloat(uint32_t b) {
  float v;
  std::memcpy(&v, &b, 4);
  return v;
}
inline uint32_t LoadBeU32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}
inline void StoreBeU32(uint8_t* p, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(p, &v, 4);
}
inline float LoadBeF32(const uint8_t* p) { return BitsFloat(LoadBeU32(p)); }
inline void StoreBeF32(uint8_t* p, float v) { StoreBeU32(p, FloatBits(v)); }
inline bool Finite(float v) { return (FloatBits(v) & 0x7F800000u) != 0x7F800000u; }

inline void LoadBlock(float* to, const uint8_t* from) {
  for (uint32_t i = 0; i < kBlock; i += 8) {
    Store(to + i, LoadBe(from + i * 4));
    Store(to + i + 4, LoadBe(from + i * 4 + 16));
  }
}

//----------------------------------------------------------------------------------------------------------------------
// Biquad pair (sub_829321A0, sub_82936CE0). Two cascaded transposed-direct-form-II sections with the same coefficients.
// Flush mode: OFF.
//----------------------------------------------------------------------------------------------------------------------
struct BiquadCoef {
  float a;  // x -> y
  float b;  // x -> s
  float d;  // x -> t
  float c;  // y -> s (subtracted)
  float e;  // y -> t (subtracted)
};
struct BiquadState {
  float s1, t1, s2, t2;
};

// One section, one sample, in the guest's own arithmetic.
inline float BiquadStep(const BiquadCoef& k, float x, float& s, float& t) {
  const double xd = x;
  const float y = float(xd * double(k.a) + double(s));
  const float p = y * k.c;
  const float p2 = y * k.e;
  const float q = float(xd * double(k.b) - double(p));
  s = q + t;
  t = float(xd * double(k.d) - double(p2));
  return y;
}

inline void Biquad2Exact(const BiquadCoef& k, BiquadState& st, const float* x, float* y) {
  BiquadState w = st;
  for (uint32_t n = 0; n < kBlock; ++n) y[n] = BiquadStep(k, BiquadStep(k, x[n], w.s1, w.t1), w.s2, w.t2);
  st = w;
}
inline void Biquad1Exact(const BiquadCoef& k, BiquadState& st, const float* x, float* y) {
  float s = st.s1, t = st.t1;
  for (uint32_t n = 0; n < kBlock; ++n) y[n] = BiquadStep(k, x[n], s, t);
  st.s1 = s;
  st.t1 = t;
}

// Lane 0: section 1 at sample n. Lane 1: section 2 at sample n - 1. The state recurrence runs in float fma; the double
// form of the two rounded fmas in it is computed beside it from the same inputs and compared, so when nothing differs the
// whole block is, by induction, the guest's result. Returns false when something differed (state and y then unusable).
inline bool Biquad2Speculative(const BiquadCoef& k, BiquadState& st, const float* x, float* y) {
  float s1 = st.s1, t1 = st.t1, s2 = st.s2, t2 = st.t2;
  const float y0 = BiquadStep(k, x[0], s1, t1);
  F2 s = Make2(s1, s2), t = Make2(t1, t2), in = Make2(x[1], y0);
  const F2 a = Splat2(k.a), b = Splat2(k.b), nc = Splat2(-k.c), ne = Splat2(-k.e);
  const D2 ad = SplatD(k.a), bd = SplatD(k.b), dd = SplatD(k.d);
  B2 diff = Zero2();
  for (uint32_t n = 1;; ++n) {
    const D2 ind = Widen2(in);
    const F2 out = FusedMadd2(in, a, s);
    const F2 np = Mul2(out, nc);
    const F2 np2 = Mul2(out, ne);
    const F2 q = FusedMadd2(in, b, np);
    diff = Diff2(diff, out, Narrow2(FusedMaddD(ind, ad, Widen2(s))));
    diff = Diff2(diff, q, Narrow2(FusedMaddD(ind, bd, Widen2(np))));
    s = Add2(q, t);
    t = Narrow2(FusedMaddD(ind, dd, Widen2(np2)));
    StoreLane1(y + n - 1, out);
    if (n == kBlock - 1) {
      in = out;
      break;
    }
    in = Shift2(x + n + 1, out);
  }
  s1 = Lane0(s);
  t1 = Lane0(t);
  s2 = Lane1(s);
  t2 = Lane1(t);
  y[kBlock - 1] = BiquadStep(k, Lane0(in), s2, t2);
  if (Any2(diff)) return false;
  st = {s1, t1, s2, t2};
  return true;
}

// x and y must not overlap. False: a NaN or an infinity went through (both stick in the state): nothing usable.
inline bool Biquad2(const BiquadCoef& k, BiquadState& st, const float* x, float* y) {
  if (!Biquad2Speculative(k, st, x, y)) Biquad2Exact(k, st, x, y);
  return Finite(st.s1) && Finite(st.t1) && Finite(st.s2) && Finite(st.t2) && Finite(y[kBlock - 1]);
}
inline bool Biquad1(const BiquadCoef& k, BiquadState& st, const float* x, float* y) {
  Biquad1Exact(k, st, x, y);
  return Finite(st.s1) && Finite(st.t1) && Finite(y[kBlock - 1]);
}

//----------------------------------------------------------------------------------------------------------------------
// Look-ahead limiter of one channel (sub_82934F00, first path). Flush mode: OFF.
//----------------------------------------------------------------------------------------------------------------------
struct LimiterParams {
  float attack;     // +644
  float release;    // +648
  float threshold;  // +608
  float makeup;     // +612
  float floor;      // the constant the envelope is compared with
  float one;        // the constant 1.0
};
inline constexpr uint32_t kLookahead = 20;

inline float LimiterEnvelopeStep(const LimiterParams& p, float x, float peak, float env) {
  const float k = (x - env) >= 0.0f ? p.attack : p.release;
  return float(double(p.one - k) * double(env) + double(peak * k));
}

// ext: 20 samples of history, then the 256 of the block. out: 256 results. False: NaN in the input, a NaN or infinite
// envelope; nothing usable then.
inline bool Limiter(const LimiterParams& p, float& envelope, const float* ext, float* out) {
  // peak[i] = max(|ext[i .. i + 20]|): windows of 2, 4, 8, 16, then 21. Compared as integers (all signs cleared); a NaN is
  // the greatest and shows in the maximum.
  alignas(16) uint32_t m[kBlock + kLookahead + 20];
  const U4 abs_mask = SplatU(0x7FFFFFFFu);
  U4 all = SplatU(0);
  for (uint32_t i = 0; i < kBlock + kLookahead; i += 4) {
    const U4 v = AndU(Bits(Load(ext + i)), abs_mask);
    all = MaxI(all, v);
    StoreU(m + i, v);
  }
  if (HorizontalMaxU(all) >= 0x7F800000u) return false;
  for (uint32_t i = kBlock + kLookahead; i < kBlock + kLookahead + 20; i += 4) StoreU(m + i, SplatU(0));
  alignas(16) float ax[kBlock];
  for (uint32_t i = 0; i < kBlock; i += 4) Store(ax + i, FromBits(LoadU(m + kLookahead + i)));
  for (uint32_t i = 0; i < kBlock + kLookahead; i += 4) {
    const U4 v0 = LoadU(m + i), v4 = LoadU(m + i + 4);
#if defined(__aarch64__)
    const U4 w2 = vmaxq_u32(v0, vextq_u32(v0, v4, 1));
    const U4 n2 = vmaxq_u32(v4, vextq_u32(v4, LoadU(m + i + 8), 1));
    StoreU(m + i, vmaxq_u32(w2, vextq_u32(w2, n2, 2)));
#else
    const U4 w2 = MaxI(v0, simde_mm_alignr_epi8(v4, v0, 4));
    const U4 n2 = MaxI(v4, simde_mm_alignr_epi8(LoadU(m + i + 8), v4, 4));
    StoreU(m + i, MaxI(w2, simde_mm_alignr_epi8(n2, w2, 8)));
#endif
  }
  // m[i] = max of 4 from i. 21 = 4 * 5 + 1: six windows of 4 at 0, 4, 8, 12, 16, 17.
  alignas(16) float peak_attack[kBlock], peak_release[kBlock];
  const F4 attack = Splat(p.attack), release = Splat(p.release);
  U4 m0 = LoadU(m), m4 = LoadU(m + 4), m8 = LoadU(m + 8), m12 = LoadU(m + 12), m16 = LoadU(m + 16);
  for (uint32_t i = 0; i < kBlock; i += 4) {
    const F4 peak = FromBits(MaxI(MaxI(MaxI(m0, m4), MaxI(m8, m12)), MaxI(m16, LoadU(m + i + 17))));
    Store(peak_attack + i, Mul(peak, attack));
    Store(peak_release + i, Mul(peak, release));
    m0 = m4;
    m4 = m8;
    m8 = m12;
    m12 = m16;
    m16 = LoadU(m + i + 20);
  }
  // The envelope: env = (1 - k) * env + peak * k, k = attack when |x| >= env. Speculative in float fma.
  alignas(16) float env[kBlock + 4];
  const float keep_attack = p.one - p.attack, keep_release = p.one - p.release;
  float e = envelope;
  if (!Finite(e)) return false;
  for (uint32_t i = 0; i < kBlock; ++i) {
    env[i] = e;
    const float ea = __builtin_fmaf(keep_attack, e, peak_attack[i]);
    const float er = __builtin_fmaf(keep_release, e, peak_release[i]);
    e = ax[i] >= e ? ea : er;
  }
  env[kBlock] = e;
  U4 diff = SplatU(0);
  const F4 ka = Splat(keep_attack), kr = Splat(keep_release);
  for (uint32_t i = 0; i < kBlock; i += 4) {
    const F4 before = Load(env + i), after = Load(env + i + 1);
    const U4 rising = GeF(Load(ax + i), before);
    const F4 keep = Select(rising, ka, kr);
    const F4 add = Select(rising, Load(peak_attack + i), Load(peak_release + i));
    const F4 exact = Narrow(FusedMaddD(WidenLow(keep), WidenLow(before), WidenLow(add)),
                            FusedMaddD(WidenHigh(keep), WidenHigh(before), WidenHigh(add)));
    diff = OrU(diff, XorU(Bits(exact), Bits(after)));
  }
  if (AnyBit(diff)) {
    e = envelope;
    for (uint32_t i = 0; i < kBlock; ++i) {
      env[i] = e;
      const bool rising = ax[i] >= e;
      e = float(double(rising ? keep_attack : keep_release) * double(e) +
                double(rising ? peak_attack[i] : peak_release[i]));
    }
    env[kBlock] = e;
  }
  if (!Finite(e)) return false;
  const F4 zero = Splat(0.0f), one = Splat(p.one), floor = Splat(p.floor), threshold = Splat(p.threshold),
           makeup = Splat(p.makeup);
  for (uint32_t i = 0; i < kBlock; i += 4) {
    const F4 v = Load(env + i + 1);
    F4 gain = Div(threshold, Select(GeF(Sub(v, floor), zero), v, one));
    gain = Select(GeF(Sub(one, gain), zero), gain, one);
    gain = Select(GeF(Sub(threshold, v), zero), one, gain);
    Store(out + i, Mul(Mul(gain, makeup), Load(ext + i)));
  }
  envelope = e;
  return true;
}

//----------------------------------------------------------------------------------------------------------------------
// Gain matrix (sub_821997F8 with sub_82199BC8 in it). Flush mode: ON.
//----------------------------------------------------------------------------------------------------------------------

// vmaddfp as the recompiled code has it (fused in the Android build).
inline F4 VMadd(F4 a, F4 b, F4 c) {
#if defined(REX_FUSED_VMADDFP)
  return FusedMadd(a, b, c);
#else
  return Add(Mul(a, b), c);
#endif
}

// dst += src * gain, gain ramping by `step` (4 samples' worth) per vector in the original's four recurrences.
inline void MixRamp(uint8_t* dst, const uint8_t* src, F4 gain, F4 step) {
  const F4 step2 = Add(step, step);
  const F4 step4 = Add(step2, step2);
  F4 g0 = gain, g1 = Add(gain, step), g2 = Add(gain, step2), g3 = Add(gain, Add(step2, step));
  for (uint32_t i = 0; i < kBlock * 4; i += 64) {
    // All loads before the stores, as the original (overlapping buffers).
    const F4 d0 = LoadBe(dst + i), d1 = LoadBe(dst + i + 16), d2 = LoadBe(dst + i + 32), d3 = LoadBe(dst + i + 48);
    const F4 s0 = LoadBe(src + i), s1 = LoadBe(src + i + 16), s2 = LoadBe(src + i + 32), s3 = LoadBe(src + i + 48);
    StoreBe(dst + i, VMadd(s0, g0, d0));
    StoreBe(dst + i + 16, VMadd(s1, g1, d1));
    StoreBe(dst + i + 32, VMadd(s2, g2, d2));
    StoreBe(dst + i + 48, VMadd(s3, g3, d3));
    g0 = Add(g0, step4);
    g1 = Add(g1, step4);
    g2 = Add(g2, step4);
    g3 = Add(g3, step4);
  }
}
inline void MixConstant(uint8_t* dst, const uint8_t* src, F4 gain) {
  for (uint32_t i = 0; i < kBlock * 4; i += 64) {
    const F4 d0 = LoadBe(dst + i), d1 = LoadBe(dst + i + 16), d2 = LoadBe(dst + i + 32), d3 = LoadBe(dst + i + 48);
    const F4 s0 = LoadBe(src + i), s1 = LoadBe(src + i + 16), s2 = LoadBe(src + i + 32), s3 = LoadBe(src + i + 48);
    StoreBe(dst + i, VMadd(s0, gain, d0));
    StoreBe(dst + i + 16, VMadd(s1, gain, d1));
    StoreBe(dst + i + 32, VMadd(s2, gain, d2));
    StoreBe(dst + i + 48, VMadd(s3, gain, d3));
  }
}
// dst = src * gain; here the gain is one recurrence over all vectors.
inline void WriteRamp(uint8_t* dst, const uint8_t* src, F4 gain, F4 step) {
  for (uint32_t i = 0; i < kBlock * 4; i += 16) {
    const F4 g = gain;
    gain = Add(gain, step);
    StoreBe(dst + i, Mul(LoadBe(src + i), g));
  }
}

// No NaN and no infinity in `count` samples (a multiple of 4).
inline bool AllFinite(const uint8_t* src, uint32_t count = kBlock) {
  // Exponent bits of a big-endian float read as a little-endian word.
  const U4 exponent = SplatU(0x0000807Fu);
  U4 bad = SplatU(0);
  uint32_t i = 0;
  const auto look = [&](uint32_t at) {
    const U4 v = LoadU(reinterpret_cast<const uint32_t*>(src + at));
    return EqU(AndU(v, exponent), exponent);
  };
  for (; i + 16 <= count; i += 16)
    bad = OrU(bad, OrU(OrU(look(i * 4), look(i * 4 + 16)), OrU(look(i * 4 + 32), look(i * 4 + 48))));
  for (; i < count; i += 4) bad = OrU(bad, look(i * 4));
  return !AnyBit(bad);
}
// Every sample is +0 or a normal number: adding +-0 with flush-to-zero leaves such a value as it is (a -0 could become +0,
// a denormal is flushed, a signalling NaN is quieted).
inline bool UnchangedByAddingZero(const uint8_t* dst) {
  const U4 exponent = SplatU(0x0000807Fu), zero = SplatU(0);
  U4 bad = zero;
  for (uint32_t i = 0; i < kBlock * 4; i += 16) {
    const U4 v = LoadU(reinterpret_cast<const uint32_t*>(dst + i));
    const U4 x = AndU(v, exponent);
    // exponent 0 and value != +0, or exponent all ones
    bad = OrU(bad, OrU(XorU(EqU(x, zero), EqU(v, zero)), EqU(x, exponent)));
  }
  return !AnyBit(bad);
}

//----------------------------------------------------------------------------------------------------------------------
// Reverb of one channel (sub_82935BD0): eight delay lines with a damping filter, then four all-passes. Flush mode: ON.
//----------------------------------------------------------------------------------------------------------------------
struct ReverbParams {
  F4 column[4];  // column[k]: factor of input sample k for the four outputs of the damping filter
  F4 decay;      // factor of the filter's last output for the four outputs
  F4 feedback, input_gain, allpass_gain, dry, wet;
};
struct DelayLine {
  uint8_t* data;      // 16-byte aligned guest floats
  uint32_t length;    // floats, a multiple of 4
  uint32_t position;  // floats, a multiple of 4, < length
};

// The part of a line one block reads holds no NaN / infinity.
inline bool LineFinite(const DelayLine& line) {
  const uint32_t want = line.length < kBlock ? line.length : kBlock, room = line.length - line.position;
  const uint32_t first = want < room ? want : room;
  return AllFinite(line.data + line.position * 4, first) && (first == want || AllFinite(line.data, want - first));
}

// Adds the line's output to acc and feeds the line. `last`: the damping filter's last output (all lanes).
inline F4 ReverbLine(const ReverbParams& p, DelayLine& line, F4 last, const float* in, float* acc) {
  uint32_t position = line.position;
  // Lane 3 carries the filter's last output of the vector before (the four outputs are in time order).
  F4 filtered = last;
  for (uint32_t done = 0; done < kBlock;) {
    uint32_t run = line.length - position;
    if (run > kBlock - done) run = kBlock - done;
    uint8_t* data = line.data + position * 4;
    for (uint32_t i = 0; i < run; i += 4) {
      const F4 x = LoadBe(data + i * 4);
      const F4 held = MulLane<3>(p.decay, filtered);
      Store(acc + done + i, Add(Load(acc + done + i), x));
      // The dot product's order: (e3 + e2) + (e1 + e0).
      filtered = Add(Add(MulLane<3>(p.column[3], x), MulLane<2>(p.column[2], x)),
                     Add(MulLane<1>(p.column[1], x), MulLane<0>(p.column[0], x)));
      StoreBe(data + i * 4, VMadd(Load(in + done + i), p.input_gain, VMadd(filtered, p.feedback, held)));
    }
    done += run;
    position += run;
    if (position == line.length) position = 0;
  }
  line.position = position;
  return filtered;
}
inline void ReverbAllpass(const ReverbParams& p, DelayLine& line, float* acc) {
  uint32_t position = line.position;
  for (uint32_t done = 0; done < kBlock;) {
    uint32_t run = line.length - position;
    if (run > kBlock - done) run = kBlock - done;
    uint8_t* data = line.data + position * 4;
    for (uint32_t i = 0; i < run; i += 4) {
      const F4 held = LoadBe(data + i * 4);
      const F4 x = Load(acc + done + i);
      StoreBe(data + i * 4, VMadd(held, p.allpass_gain, x));
      Store(acc + done + i, Sub(held, x));
    }
    done += run;
    position += run;
    if (position == line.length) position = 0;
  }
  line.position = position;
}
inline void ReverbOutput(const ReverbParams& p, uint8_t* out, const float* in, const float* acc) {
  for (uint32_t i = 0; i < kBlock; i += 4)
    StoreBe(out + i * 4, VMadd(Load(acc + i), p.wet, Mul(Load(in + i), p.dry)));
}

//----------------------------------------------------------------------------------------------------------------------
// Linear resampler, mono 16-bit big-endian to float with a gain ramp (sub_821B0310). Flush mode: ON.
//----------------------------------------------------------------------------------------------------------------------
struct ResampleState {
  const uint8_t* source;  // sample 0 of the current group
  uint64_t position;      // 32.32, the integer part is taken into `source` after every group of eight
  uint64_t step;          // 32.32
  U4 phase_low, phase_high;  // the fractional positions of samples 0-3 and 4-7
  F4 gain_low, gain_high;
};

// Four pairs of neighbouring big-endian samples, each as read into a little-endian word; put together in general registers
// (a 16-byte load of four 4-byte stores would miss store forwarding).
inline F4 ResampleFour(uint64_t pairs01, uint64_t pairs23, U4 phase, F4 gain) {
#if defined(__aarch64__)
  const uint32x4_t v =
      vreinterpretq_u32_u8(vrev16q_u8(vcombine_u8(vcreate_u8(pairs01), vcreate_u8(pairs23))));
  // s16 * 2^-15 is exact, as is (s16 << 16) * 2^-31.
  const F4 s0 = vcvtq_n_f32_s32(vreinterpretq_s32_u32(vshlq_n_u32(v, 16)), 31);
  const F4 s1 = vcvtq_n_f32_s32(vreinterpretq_s32_u32(vandq_u32(v, vdupq_n_u32(0xFFFF0000u))), 31);
  // The 31-bit fraction rounded to a float, times an exact 2^-31.
  const F4 fraction = vcvtq_n_f32_s32(vreinterpretq_s32_u32(vshrq_n_u32(phase, 1)), 31);
#else
  const U4 v = simde_mm_shuffle_epi8(simde_mm_set_epi64x(int64_t(pairs23), int64_t(pairs01)),
                                     simde_mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14));
  const F4 s0 = Mul(simde_mm_cvtepi32_ps(simde_mm_srai_epi32(simde_mm_slli_epi32(v, 16), 16)), Splat(0x1p-15f));
  const F4 s1 = Mul(simde_mm_cvtepi32_ps(simde_mm_srai_epi32(v, 16)), Splat(0x1p-15f));
  const F4 fraction = Mul(simde_mm_cvtepi32_ps(simde_mm_srli_epi32(phase, 1)), Splat(0x1p-31f));
#endif
  return VMadd(Sub(s1, s0), Mul(fraction, gain), Mul(s0, gain));
}

inline void ResampleEight(ResampleState& r, uint8_t* out, U4 phase_step, F4 gain_step) {
  uint64_t position = r.position;
  const auto pair = [&]() -> uint64_t {
    uint32_t v;
    std::memcpy(&v, r.source + (position >> 32) * 2, 4);
    position += r.step;
    return v;
  };
  uint64_t pairs[4];
  for (uint64_t& two : pairs) {
    two = pair();
    two |= pair() << 32;
  }
  const F4 low = ResampleFour(pairs[0], pairs[1], r.phase_low, r.gain_low);
  const F4 high = ResampleFour(pairs[2], pairs[3], r.phase_high, r.gain_high);
  StoreBe(out, low);
  StoreBe(out + 16, high);
  r.source += (position >> 32) * 2;
  r.position = position & 0xFFFFFFFFu;
  r.phase_low = AddU(r.phase_low, phase_step);
  r.phase_high = AddU(r.phase_high, phase_step);
  r.gain_low = Add(r.gain_low, gain_step);
  r.gain_high = Add(r.gain_high, gain_step);
}

}  // namespace gta4::audio_native
