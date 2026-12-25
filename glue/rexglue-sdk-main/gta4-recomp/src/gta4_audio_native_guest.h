#pragma once

// Guest-level part of the native audio mix kernels (see gta4_audio_native_kernels.h). Every function takes the place of
// one guest routine, returns true when it did the whole job (guest memory and r3 as the original leaves them) and false
// when it did nothing the original would mind: the caller then runs the original. Not reproduced: the volatile
// registers besides r3 and the dead stack frame below r1. All callers are XAudio2 effect / voice methods called through
// tables (PowerPC ABI).
//
// Needs gta4_init.h (REX_* memory macros, guest function declarations) before it. The host test compiles the same file
// against the generated originals.

#include "gta4_audio_native_kernels.h"

namespace gta4::audio_native {

inline constexpr uint32_t kMaxChannels = 8;

struct Range {
  uint32_t address;
  uint32_t size;
};
inline bool Overlap(uint32_t a, uint32_t a_size, uint32_t b, uint32_t b_size) {
  return uint64_t(a) < uint64_t(b) + b_size && uint64_t(b) < uint64_t(a) + a_size;
}
// In one piece in host memory: no wrap, no step over the start of the physical window (some hosts map it 4 KB off), no
// device registers.
inline bool Plain(uint32_t address, uint32_t size) {
  const uint64_t end = uint64_t(address) + size;
  return end <= 0x100000000ull && !(address < 0xE0000000u && end > 0xE0000000ull) &&
         !(address < 0x80000000u && end > 0x7F000000ull);
}

struct Guest {
  PPCContext& ctx;
  uint8_t* base;

  uint8_t* Ptr(uint32_t address) const { return REX_RAW_ADDR(address); }
  uint32_t U32(uint32_t address) const { return LoadBeU32(Ptr(address)); }
  uint8_t U8(uint32_t address) const { return *Ptr(address); }
  float F32(uint32_t address) const { return LoadBeF32(Ptr(address)); }
  double F64(uint32_t address) const {
    uint64_t v;
    std::memcpy(&v, Ptr(address), 8);
    v = __builtin_bswap64(v);
    double d;
    std::memcpy(&d, &v, 8);
    return d;
  }
  void SetU32(uint32_t address, uint32_t v) const { StoreBeU32(Ptr(address), v); }
  void SetU8(uint32_t address, uint8_t v) const { *Ptr(address) = v; }
  void SetF32(uint32_t address, float v) const { StoreBeF32(Ptr(address), v); }
  F4 Vector(uint32_t address) const { return LoadBe(Ptr(address & ~15u)); }
};

// Registers a guest call may change and the original needs again, and a guest stack frame.
struct GuestCallScope {
  PPCContext& ctx;
  uint64_t lr;
  PPCRegister r1, r3, r4, r5;
  GuestCallScope(PPCContext& c, uint8_t* base, uint32_t frame)
      : ctx(c), lr(c.lr), r1(c.r1), r3(c.r3), r4(c.r4), r5(c.r5) {
    const uint32_t sp = c.r1.u32 - frame;
    REX_STORE_U32(sp, c.r1.u32);
    c.r1.u32 = sp;
  }
  ~GuestCallScope() {
    ctx.lr = lr;
    ctx.r1 = r1;
    ctx.r3 = r3;
    ctx.r4 = r4;
    ctx.r5 = r5;
  }
};

// sub_8218FB98: what an effect needs of its buffer argument.
struct EffectBuffer {
  uint32_t channels;
  uint32_t data;
};
inline EffectBuffer ReadEffectBuffer(const Guest& g, uint32_t buffer) {
  return {g.U8(buffer - 8 + 21), g.U32(buffer - 8 + 28)};
}

// The original's "flush a denormal state to the constant 0".
inline void StoreState(const Guest& g, uint32_t address, float v, float zero) {
  g.SetF32(address, (FloatBits(v) & 0x7F800000u) ? v : zero);
}

inline constexpr uint32_t kConstZero = 0x82000000u + 2612;

//----------------------------------------------------------------------------------------------------------------------
// sub_829321A0: low-pass and / or high-pass of a voice's first channel.
//----------------------------------------------------------------------------------------------------------------------
inline bool FilterEffect(PPCContext& ctx, uint8_t* base) {
  const Guest g{ctx, base};
  const uint32_t self = ctx.r3.u32, buffer = ctx.r4.u32;
  if (!buffer || !Plain(self, 104)) return false;
  const uint32_t low_frequency = g.U32(self + 80), high_frequency = g.U32(self + 76);
  const bool low = low_frequency < 23900, high = high_frequency != 0;
  if (!low && !high) {
    ctx.r3.s64 = 0;
    return true;
  }
  const uint32_t data = ReadEffectBuffer(g, buffer).data;
  if (!Plain(data, kBlock * 4) || Overlap(data, kBlock * 4, self, 104)) return false;

  ctx.fpscr.disableFlushMode();
  const float zero = g.F32(kConstZero);
  struct Side {
    bool on;
    uint32_t block;  // object offset: coefficients (5 floats), state (4 floats)
    uint32_t frequency, cached, reset, select;
    BiquadCoef k;
    BiquadState st;
    bool changed;
  } sides[2] = {{low, 4, low_frequency, 88, 100, 1, {}, {}, false}, {high, 40, high_frequency, 84, 101, 0, {}, {}, false}};
  for (Side& s : sides) {
    const uint32_t at = self + s.block;
    s.k = {g.F32(at), g.F32(at + 4), g.F32(at + 8), g.F32(at + 12), g.F32(at + 16)};
    s.st = {g.F32(at + 20), g.F32(at + 24), g.F32(at + 28), g.F32(at + 32)};
    if (s.on && g.U8(self + s.reset)) s.st = {zero, zero, zero, zero};
    s.changed = g.U32(self + s.cached) != s.frequency;
    if (s.changed) {
      GuestCallScope scope(ctx, base, 240);
      const uint32_t to = ctx.r1.u32 + (s.select ? 144 : 96);
      ctx.r6.s64 = to;
      ctx.r5.u64 = s.frequency;
      ctx.r4.s64 = s.select;
      ctx.r3.u64 = self;
      sub_82932090(ctx, base);
      ctx.fpscr.disableFlushMode();
      s.k = {g.F32(to), g.F32(to + 4), g.F32(to + 8), g.F32(to + 12), g.F32(to + 16)};
    }
  }
  alignas(16) float a[kBlock], b[kBlock];
  uint8_t* host = g.Ptr(data);
  LoadBlock(a, host);
  float *x = a, *y = b;
  for (Side& s : sides) {
    if (!s.on) {
      if (!Finite(s.st.s1) || !Finite(s.st.t1) || !Finite(s.st.s2) || !Finite(s.st.t2)) return false;
      continue;
    }
    if (!Biquad2(s.k, s.st, x, y)) return false;
    float* const swap = x;
    x = y;
    y = swap;
  }
  for (uint32_t i = 0; i < kBlock; i += 4) StoreBe(host + i * 4, Load(x + i));
  for (const Side& s : sides) {
    const uint32_t at = self + s.block;
    if (s.changed) {
      g.SetF32(at, s.k.a);
      g.SetF32(at + 4, s.k.b);
      g.SetF32(at + 8, s.k.d);
      g.SetF32(at + 12, s.k.c);
      g.SetF32(at + 16, s.k.e);
    }
    g.SetU32(self + s.cached, s.frequency);
    g.SetU8(self + s.reset, s.on ? 0 : 1);
    StoreState(g, at + 20, s.st.s1, zero);
    StoreState(g, at + 24, s.st.t1, zero);
    StoreState(g, at + 28, s.st.s2, zero);
    StoreState(g, at + 32, s.st.t2, zero);
  }
  ctx.r3.s64 = 0;
  return true;
}
inline uint32_t FilterEffectRanges(const Guest& g, Range* r) {
  r[0] = {g.ctx.r3.u32, 104};
  if (!g.ctx.r4.u32) return 0;
  r[1] = {ReadEffectBuffer(g, g.ctx.r4.u32).data, kBlock * 4};
  return 2;
}

//----------------------------------------------------------------------------------------------------------------------
// sub_82936CE0: biquad (one or two sections) and gain, per channel.
//----------------------------------------------------------------------------------------------------------------------
inline bool BiquadGainEffect(PPCContext& ctx, uint8_t* base) {
  const Guest g{ctx, base};
  const uint32_t self = ctx.r3.u32, buffer = ctx.r4.u32;
  if (!buffer || !Plain(self, 80)) return false;
  if (g.U8(self + 68)) {
    ctx.r3.s64 = 0;
    return true;
  }
  const EffectBuffer in = ReadEffectBuffer(g, buffer);
  const uint32_t channels = in.channels, mask = g.U8(self + 74);
  if (channels > kMaxChannels || !Plain(in.data, channels * kBlock * 4)) return false;
  const uint32_t size = channels * kBlock * 4;
  uint32_t states[4];
  for (uint32_t i = 0; i < 4; ++i) {
    states[i] = g.U32(self + 32 + i * 4);
    if (!Plain(states[i], channels * 4) || Overlap(states[i], channels * 4, in.data, size) ||
        Overlap(states[i], channels * 4, self, 80))
      return false;
    for (uint32_t j = 0; j < i; ++j)
      if (Overlap(states[i], channels * 4, states[j], channels * 4)) return false;
  }
  if (Overlap(in.data, size, self, 80)) return false;

  ctx.fpscr.disableFlushMode();
  const BiquadCoef k = {g.F32(self + 12), g.F32(self + 16), g.F32(self + 20), g.F32(self + 24), g.F32(self + 28)};
  const F4 gain = Splat(g.F32(self + 60));
  const bool two = g.U8(self + 75) != 0;
  alignas(16) float out[kMaxChannels][kBlock];
  BiquadState st[kMaxChannels];
  // The states are packed: only a channel that is on takes a place.
  uint32_t n = 0;
  for (uint32_t c = 0; c < channels; ++c) {
    if (!((mask >> c) & 1)) continue;
    alignas(16) float x[kBlock];
    LoadBlock(x, g.Ptr(in.data + c * kBlock * 4));
    st[n] = {g.F32(states[0] + n * 4), g.F32(states[1] + n * 4), g.F32(states[2] + n * 4), g.F32(states[3] + n * 4)};
    if (!(two ? Biquad2(k, st[n], x, out[n]) : Biquad1(k, st[n], x, out[n]) && Finite(st[n].s2) && Finite(st[n].t2)))
      return false;
    ++n;
  }
  const float zero = g.F32(kConstZero);
  n = 0;
  for (uint32_t c = 0; c < channels; ++c) {
    if (!((mask >> c) & 1)) continue;
    uint8_t* host = g.Ptr(in.data + c * kBlock * 4);
    for (uint32_t i = 0; i < kBlock; i += 4) StoreBe(host + i * 4, Mul(Load(out[n] + i), gain));
    StoreState(g, states[0] + n * 4, st[n].s1, zero);
    StoreState(g, states[1] + n * 4, st[n].t1, zero);
    StoreState(g, states[2] + n * 4, st[n].s2, zero);
    StoreState(g, states[3] + n * 4, st[n].t2, zero);
    ++n;
  }
  ctx.r3.s64 = 0;
  return true;
}
inline uint32_t BiquadGainEffectRanges(const Guest& g, Range* r) {
  if (!g.ctx.r4.u32) return 0;
  const EffectBuffer in = ReadEffectBuffer(g, g.ctx.r4.u32);
  r[0] = {in.data, in.channels * kBlock * 4};
  for (uint32_t i = 0; i < 4; ++i) r[1 + i] = {g.U32(g.ctx.r3.u32 + 32 + i * 4), in.channels * 4};
  return 5;
}

//----------------------------------------------------------------------------------------------------------------------
// sub_82934F00: look-ahead limiter (object +652 set; the other mode, a compressor with log2 / exp2, stays original).
//----------------------------------------------------------------------------------------------------------------------
inline constexpr uint32_t kLimiterTimer = 0x831D0000u - 14200;
inline constexpr uint32_t kLimiterCalls = 0x831D0000u - 14208;
inline constexpr uint32_t kLimiterScratch = 0x831D0000u - 15232;

inline bool LimiterEffect(PPCContext& ctx, uint8_t* base) {
  const Guest g{ctx, base};
  const uint32_t self = ctx.r3.u32, buffer = ctx.r4.u32;
  if (!buffer || !Plain(self, 660) || !g.U8(self + 652)) return false;
  const EffectBuffer in = ReadEffectBuffer(g, buffer);
  const uint32_t channels = in.channels, mask = g.U8(self + 658), size = channels * kBlock * 4;
  // Histories: 80 bytes per channel at +12, envelopes at +492 (room for six channels).
  if (channels > 6 || !Plain(in.data, size) || Overlap(in.data, size, self, 660) ||
      Overlap(in.data, size, kLimiterScratch, kBlock * 4 + 64))
    return false;
  {
    GuestCallScope scope(ctx, base, 272);
    ctx.r3.s64 = kLimiterTimer;
    sub_8286A2E8(ctx, base);
  }
  ctx.fpscr.disableFlushMode();
  const LimiterParams p = {g.F32(self + 644), g.F32(self + 648), g.F32(self + 608),
                           g.F32(self + 612), g.F32(0x82010000u - 17764), g.F32(0x82000000u + 3400)};
  alignas(16) float out[6][kBlock];
  float envelope[6];
  uint32_t last = ~0u;
  for (uint32_t c = 0; c < channels; ++c) {
    if (!((mask >> c) & 1)) continue;
    alignas(16) float ext[kLookahead + kBlock];
    const uint8_t* history = g.Ptr(self + 12 + c * 80);
    for (uint32_t i = 0; i < kLookahead; i += 4) Store(ext + i, LoadBe(history + i * 4));
    LoadBlock(ext + kLookahead, g.Ptr(in.data + c * kBlock * 4));
    envelope[c] = g.F32(self + 492 + c * 4);
    if (!Limiter(p, envelope[c], ext, out[c])) return false;
    last = c;
  }
  for (uint32_t c = 0; c < channels; ++c) {
    if (!((mask >> c) & 1)) continue;
    uint8_t* host = g.Ptr(in.data + c * kBlock * 4);
    std::memcpy(g.Ptr(self + 12 + c * 80), host + (kBlock - kLookahead) * 4, kLookahead * 4);
    for (uint32_t i = 0; i < kBlock; i += 4) StoreBe(host + i * 4, Load(out[c] + i));
    g.SetF32(self + 492 + c * 4, envelope[c]);
  }
  // The original builds each channel in one static buffer: it keeps the last one.
  if (last != ~0u) std::memcpy(g.Ptr(kLimiterScratch), g.Ptr(in.data + last * kBlock * 4), kBlock * 4);
  {
    GuestCallScope scope(ctx, base, 272);
    ctx.r3.s64 = kLimiterTimer;
    sub_8286A308(ctx, base);
    const uint32_t calls = g.U32(kLimiterCalls) + 1;
    g.SetU32(kLimiterCalls, calls);
    if (calls == 1) {
      ctx.r3.s64 = kLimiterTimer;
      sub_8286A338(ctx, base);
      g.SetU32(kLimiterCalls, 0);
    }
  }
  ctx.r3.s64 = 0;
  return true;
}
inline uint32_t LimiterEffectRanges(const Guest& g, Range* r) {
  if (!g.ctx.r4.u32) return 0;
  const EffectBuffer in = ReadEffectBuffer(g, g.ctx.r4.u32);
  r[0] = {in.data, in.channels * kBlock * 4};
  r[1] = {g.ctx.r3.u32, 660};
  r[2] = {kLimiterScratch, kBlock * 4};
  return 3;
}

//----------------------------------------------------------------------------------------------------------------------
// sub_82935BD0: reverb.
//----------------------------------------------------------------------------------------------------------------------
inline constexpr uint32_t kReverbLengths = 0x820A0000u + 5256 - 32;  // 8 delay lines, 4 all-passes, in floats

struct ReverbChannel {
  DelayLine lines[12];
  uint32_t positions[2];  // guest arrays: 8 and 4 positions
  uint32_t filters;       // 8 floats
};

inline bool ReverbEffect(PPCContext& ctx, uint8_t* base) {
  const Guest g{ctx, base};
  const uint32_t self = ctx.r3.u32, buffer = ctx.r4.u32;
  if (!buffer || !Plain(self, 80)) return false;
  const EffectBuffer in = ReadEffectBuffer(g, buffer);
  const uint32_t channels = in.channels, mask = g.U8(self + 78);
  if (channels > kMaxChannels || (in.data & 15) || !Plain(in.data, channels * kBlock * 4)) return false;
  uint32_t lengths[12];
  for (uint32_t i = 0; i < 12; ++i) {
    lengths[i] = g.U32(kReverbLengths + i * 4);
    if ((lengths[i] & 3) || lengths[i] < 4 || lengths[i] > 0x10000) return false;
  }
  // Everything is checked before the first write: a channel cannot be undone.
  ReverbChannel ch[kMaxChannels];
  uint32_t place = 0;  // the lines are packed: only a channel that is on takes a place
  for (uint32_t c = 0; c < channels; ++c) {
    if (!((mask >> c) & 1)) continue;
    const uint32_t entry = place++ * 4;
    ReverbChannel& t = ch[c];
    Range used[17];
    uint32_t n = 0;
    used[n++] = {self, 80};
    used[n++] = {in.data + c * kBlock * 4, kBlock * 4};
    t.filters = g.U32(g.U32(self + 12) + entry);
    used[n++] = {t.filters, 32};
    for (uint32_t kind = 0; kind < 2; ++kind) {
      const uint32_t count = kind ? 4 : 8, first = kind ? 8 : 0;
      const uint32_t pointers = g.U32(g.U32(self + (kind ? 44 : 8)) + entry);
      t.positions[kind] = g.U32(g.U32(self + (kind ? 48 : 16)) + entry);
      used[n++] = {t.positions[kind], count * 4};
      for (uint32_t i = 0; i < count; ++i) {
        const uint32_t data = g.U32(pointers + i * 4), length = lengths[first + i];
        const uint32_t position = g.U32(t.positions[kind] + i * 4);
        if ((data & 15) || (position & 3) || position >= length) return false;
        used[n++] = {data, length * 4};
        t.lines[first + i] = {g.Ptr(data), length, position};
      }
    }
    for (uint32_t i = 0; i < n; ++i) {
      if (!Plain(used[i].address, used[i].size)) return false;
      for (uint32_t j = 0; j < i; ++j)
        if (Overlap(used[i].address, used[i].size, used[j].address, used[j].size)) return false;
    }
    // Two NaNs meeting: which one survives depends on the operand order.
    if (!AllFinite(g.Ptr(in.data + c * kBlock * 4)) || !AllFinite(g.Ptr(t.filters), 8)) return false;
    for (const DelayLine& line : t.lines)
      if (!LineFinite(line)) return false;
  }
  const uint32_t matrix = g.U32(self + 36);
  if ((matrix & 3) || !Plain(matrix & ~15u, 32)) return false;

  ReverbParams p;
  {
    // Four lvlx loads, 4 bytes apart: each is zero-filled from the next 16-byte boundary on. Output j uses row 3 - j.
    float column[4][4];
    for (uint32_t j = 0; j < 4; ++j) {
      const uint32_t row = matrix + (3 - j) * 4, end = (row & ~15u) + 16;
      for (uint32_t k = 0; k < 4; ++k) column[k][j] = row + k * 4 < end ? g.F32(row + k * 4) : 0.0f;
    }
    for (uint32_t k = 0; k < 4; ++k) p.column[k] = Load(column[k]);
  }
  p.decay = g.Vector(g.U32(self + 28));
  p.feedback = Splat(g.F32(self + 20));
  p.wet = Splat(g.F32(self + 56));
  p.dry = Splat(g.F32(self + 60));
  p.allpass_gain = Splat(g.F32(0x82000000u + 3444));
  p.input_gain = Splat(g.F32(0x820A0000u + 5256 - 76));

  ctx.fpscr.enableFlushMode();
  for (uint32_t c = 0; c < channels; ++c) {
    if (!((mask >> c) & 1)) continue;
    ReverbChannel& t = ch[c];
    uint8_t* host = g.Ptr(in.data + c * kBlock * 4);
    alignas(16) float x[kBlock], acc[kBlock];
    LoadBlock(x, host);
    std::memset(acc, 0, sizeof(acc));
    for (uint32_t i = 0; i < 8; ++i) {
      alignas(16) float last[4];
      Store(last, ReverbLine(p, t.lines[i], Splat(g.F32(t.filters + i * 4)), x, acc));
      g.SetF32(t.filters + i * 4, last[3]);
      g.SetU32(t.positions[0] + i * 4, t.lines[i].position);
    }
    for (uint32_t i = 0; i < 4; ++i) {
      ReverbAllpass(p, t.lines[8 + i], acc);
      g.SetU32(t.positions[1] + i * 4, t.lines[8 + i].position);
    }
    ReverbOutput(p, host, x, acc);
  }
  ctx.r3.s64 = 0;
  return true;
}
inline uint32_t ReverbEffectRanges(const Guest& g, Range* r) {
  if (!g.ctx.r4.u32) return 0;
  const uint32_t self = g.ctx.r3.u32;
  const EffectBuffer in = ReadEffectBuffer(g, g.ctx.r4.u32);
  if (in.channels > kMaxChannels) return 0;
  uint32_t n = 0, place = 0;
  for (uint32_t c = 0; c < in.channels; ++c) {
    if (!((g.U8(self + 78) >> c) & 1)) continue;
    const uint32_t entry = place++ * 4;
    r[n++] = {in.data + c * kBlock * 4, kBlock * 4};
    r[n++] = {g.U32(g.U32(self + 12) + entry), 32};
    for (uint32_t kind = 0; kind < 2; ++kind) {
      const uint32_t count = kind ? 4 : 8;
      r[n++] = {g.U32(g.U32(self + (kind ? 48 : 16)) + entry), count * 4};
      const uint32_t pointers = g.U32(g.U32(self + (kind ? 44 : 8)) + entry);
      for (uint32_t i = 0; i < count; ++i)
        r[n++] = {g.U32(pointers + i * 4), g.U32(kReverbLengths + (kind ? 32 : 0) + i * 4) * 4};
    }
  }
  return n;
}

//----------------------------------------------------------------------------------------------------------------------
// sub_821997F8: mixes a voice's channels into a destination's through a gain matrix.
//----------------------------------------------------------------------------------------------------------------------
inline constexpr uint32_t kMixLock = 0x831E0000u + 19896;
inline constexpr uint32_t kMixConst = 0x820C0000u;

struct MixStats {
  uint64_t zero, constant, ramp, zero_mixed;
};
inline MixStats g_mix_stats;  // written by the mix thread only, read by the check mode's log line

inline bool MixMatrix(PPCContext& ctx, uint8_t* base) {
  const Guest g{ctx, base};
  const uint32_t self = ctx.r3.u32, from = ctx.r4.u32, to = ctx.r5.u32;
  if (!from || !to || !Plain(self, 28)) return false;
  const uint32_t source_channels = g.U8(from - 8 + 21), source = g.U32(from - 8 + 28), target = g.U32(to - 8 + 28);
  const uint32_t entries = g.U8(self + 16), list = g.U32(self + 20);
  const uint8_t overwrite = g.U8(self + 26);
  uint32_t channels = overwrite == 1 ? g.U8(self + 25) : g.U8(to - 8 + 21);
  const uint32_t source_size = source_channels * kBlock * 4, target_size = channels * kBlock * 4;
  if (((source | target) & 15) || !Plain(source, source_size) || !Plain(target, target_size) ||
      !Plain(list, entries * 12) || Overlap(list, entries * 12, target, target_size) ||
      Overlap(self, 28, target, target_size) || (source != target && Overlap(source, source_size, target, target_size)))
    return false;
  // Two NaNs meeting: which one survives depends on the operand order. With finite sources and gains at most one is there.
  for (uint32_t c = 0; c < source_channels; ++c)
    if (!AllFinite(g.Ptr(source + c * kBlock * 4))) return false;
  for (uint32_t i = 0; i < entries; ++i)
    if (!Finite(g.F32(list + i * 12 + 4)) || !Finite(g.F32(list + i * 12 + 8))) return false;

  GuestCallScope scope(ctx, base, 272);
  if (overwrite == 1) {
    // The destination takes the matrix's channel count (sub_8218FD70 may refuse).
    const uint32_t format = ctx.r1.u32 + 96;
    std::memcpy(g.Ptr(format), g.Ptr(to - 8 + 20), 8);
    g.SetU32(format + 8, target);
    g.SetU8(format + 1, uint8_t(channels));
    ctx.r5.s64 = 1;
    ctx.r4.s64 = format;
    ctx.r3.s64 = to - 8;
    sub_8218FD70(ctx, base);
    if (ctx.r3.s32 < 0) {
      scope.r3 = ctx.r3;
      return true;
    }
  }
  // A critical section of its own kind: spin lock at DPC level, owner, depth.
  __imp__KeRaiseIrqlToDpcLevel(ctx, base);
  const uint8_t irql = ctx.r3.u8;
  const uint32_t thread = ctx.r13.u32;
  if (g.U32(kMixLock + 4) == 0 || g.U32(kMixLock + 8) != thread) {
    ctx.r3.s64 = kMixLock;
    __imp__KeAcquireSpinLockAtRaisedIrql(ctx, base);
    REX_STORE_U32(kMixLock + 8, thread);
    REX_STORE_U8(kMixLock + 12, irql);
  }
  REX_STORE_U32(kMixLock + 4, REX_LOAD_U32(kMixLock + 4) + 1);

  // 0, 1, 2, 3: the ramp inside a vector.
  alignas(16) const float lanes[4] = {g.F32(kMixConst - 5924), g.F32(kMixConst - 5912), g.F32(kMixConst - 8124),
                                      g.F32(kMixConst - 31748)};
  const F4 lane = Load(lanes);
  const auto mix = [&](uint32_t to_channel, uint32_t from_channel, float gain, float slope, float step) {
    uint8_t* dst = g.Ptr(target + to_channel * kBlock * 4);
    const uint8_t* src = g.Ptr(source + from_channel * kBlock * 4);
    if (!((FloatBits(slope) | FloatBits(step)) & 0x7FFFFFFFu)) {
      if (!(FloatBits(gain) & 0x7FFFFFFFu)) {
        if (source != target && UnchangedByAddingZero(dst)) {
          ++g_mix_stats.zero;
          return;
        }
        ++g_mix_stats.zero_mixed;
      } else if ((FloatBits(gain) & 0x7F800000u) && lanes[3] < 16.0f) {
        ++g_mix_stats.constant;
        MixConstant(dst, src, Splat(gain));
        return;
      }
    }
    ++g_mix_stats.ramp;
    MixRamp(dst, src, VMadd(Splat(slope), lane, Splat(gain)), Splat(step));
  };

  if (entries) {
    // The scalar part first: it runs without flush-to-zero, the mixing with it.
    ctx.fpscr.disableFlushMode();
    const float per_sample = g.F32(kMixConst - 4424), per_vector = g.F32(kMixConst - 31756);
    float slopes[256], steps[256];
    for (uint32_t i = 0; i < entries; ++i) {
      const uint32_t at = list + i * 12;
      slopes[i] = (g.F32(at + 8) - g.F32(at + 4)) * per_sample;
      steps[i] = slopes[i] * per_vector;
    }
    ctx.fpscr.enableFlushMode();
    for (uint32_t i = 0; i < entries; ++i) {
      const uint32_t at = list + i * 12;
      const uint32_t from_channel = g.U8(at), to_channel = g.U8(at + 1);
      if (to_channel >= channels) continue;
      if (from_channel >= source_channels) {
        if (overwrite) std::memset(g.Ptr(target + to_channel * kBlock * 4), 0, kBlock * 4);
        continue;
      }
      const float gain = g.F32(at + 4);
      if (overwrite) {
        WriteRamp(g.Ptr(target + to_channel * kBlock * 4), g.Ptr(source + from_channel * kBlock * 4),
                  VMadd(Splat(slopes[i]), lane, Splat(gain)), Splat(steps[i]));
      } else {
        mix(to_channel, from_channel, gain, slopes[i], steps[i]);
      }
      std::memcpy(g.Ptr(at + 4), g.Ptr(at + 8), 4);
    }
  } else if (from != to) {
    ctx.fpscr.enableFlushMode();
    for (uint32_t c = 0; c < channels; ++c) {
      if (c >= source_channels) {
        if (!overwrite) break;
        std::memset(g.Ptr(target + c * kBlock * 4), 0, kBlock * 4);
      } else if (overwrite) {
        std::memmove(g.Ptr(target + c * kBlock * 4), g.Ptr(source + c * kBlock * 4), kBlock * 4);
      } else {
        mix(c, c, lanes[1], lanes[0], lanes[0]);
      }
    }
  }

  const uint32_t depth = REX_LOAD_U32(kMixLock + 4);
  if (depth != 0 && REX_LOAD_U32(kMixLock + 8) == ctx.r13.u32) {
    REX_STORE_U32(kMixLock + 4, depth - 1);
    if (depth == 1) {
      const uint8_t old = REX_LOAD_U8(kMixLock + 12);
      REX_STORE_U8(kMixLock + 12, 0);
      REX_STORE_U32(kMixLock + 8, 0);
      ctx.r3.s64 = kMixLock;
      __imp__KeReleaseSpinLockFromRaisedIrql(ctx, base);
      ctx.r3.u64 = old;
      __imp__KfLowerIrql(ctx, base);
    }
  }
  scope.r3.s64 = 0;
  return true;
}
inline uint32_t MixMatrixRanges(const Guest& g, Range* r) {
  const uint32_t self = g.ctx.r3.u32, to = g.ctx.r5.u32;
  if (!g.ctx.r4.u32 || !to) return 0;
  const uint32_t a = g.U8(self + 25), b = g.U8(to - 8 + 21);
  r[0] = {g.U32(to - 8 + 28), (a > b ? a : b) * kBlock * 4};
  r[1] = {g.U32(self + 20), g.U8(self + 16) * 12u};
  r[2] = {to - 8, 32};
  return 3;
}

//----------------------------------------------------------------------------------------------------------------------
// sub_821B0310: linear resampler, 16-bit mono to float.
//----------------------------------------------------------------------------------------------------------------------
inline bool ResampleMono16(PPCContext& ctx, uint8_t* base) {
  const Guest g{ctx, base};
  const uint32_t source = ctx.r3.u32, out = ctx.r5.u32, self = ctx.r7.u32;
  const int32_t count = ctx.r6.s32;
  if (count <= 0 || count > 0x4000 || (source & 1) || (out & 15) || !Plain(self, 52)) return false;
  const uint32_t groups = uint32_t(count + 7) / 8;
  const uint32_t frame = g.U8(self + 13) * 2u;
  ctx.fpscr.disableFlushMode();
  const double scale = g.F64(kMixConst - 4600);
  const double position = double(g.F32(self + 48)) * scale, step = double(g.F32(self + 44)) * scale;
  if (!frame || !(position >= 0.0 && position < 0x1p40) || !(step >= 0.0 && step < 0x1p40)) return false;
  const uint64_t position_bits = uint64_t(position), step_bits = uint64_t(step);
  const uint64_t source_size = ((position_bits + step_bits * (groups * 8)) >> 32) * 2 + 4;
  if (source_size > 0x10000000u || !Plain(source, uint32_t(source_size)) || !Plain(out, groups * 32) ||
      Overlap(out, groups * 32, self, 52))
    return false;

  const float gain = g.F32(self + 36), target = g.F32(self + 40);
  if (!Finite(gain) || !Finite(target)) return false;
  const float slope = (target - gain) / float(double(count));
  const float gain_step = slope * g.F32(0x820B0000u + 31404);
  const uint32_t low = uint32_t(step_bits);
  const uint32_t start = uint32_t(position_bits);
  ResampleState r;
  r.source = g.Ptr(source);
  r.position = position_bits;
  r.step = step_bits;
  const uint32_t phase_low[4] = {start, start + low, start + low * 2, start + low * 3};
  const uint32_t phase_high[4] = {start + low * 4, start + low * 5, start + low * 6, start + low * 7};
  r.phase_low = LoadU(phase_low);
  r.phase_high = LoadU(phase_high);
  g.SetF32(self + 36, target);

  ctx.fpscr.enableFlushMode();
  r.gain_low = VMadd(Splat(slope), g.Vector(kMixConst - 5056), Splat(gain));
  r.gain_high = VMadd(Splat(slope), g.Vector(kMixConst - 4944), Splat(gain));
  uint8_t* to = g.Ptr(out);
  for (uint32_t i = 0; i < groups; ++i) ResampleEight(r, to + i * 32, SplatU(low * 8), Splat(gain_step));

  const uint32_t consumed = (source + uint32_t(r.source - g.Ptr(source)) - g.U32(self)) / frame;
  const uint32_t available = g.U32(self + 4);
  g.SetU32(self + 8, consumed < available ? consumed : available);
  const uint32_t written = (out + groups * 32 - g.U32(self + 20)) >> 2, room = g.U32(self + 24);
  g.SetU32(self + 28, written < room ? written : room);
  ctx.fpscr.disableFlushMode();
  g.SetF32(self + 48, float(double(r.position) * g.F64(kMixConst - 4608)));
  ctx.r3.u64 = r.position;
  return true;
}
inline uint32_t ResampleMono16Ranges(const Guest& g, Range* r) {
  const int32_t count = g.ctx.r6.s32;
  if (count <= 0 || count > 0x4000) return 0;
  r[0] = {g.ctx.r5.u32 & ~15u, uint32_t(count + 7) / 8 * 32};
  r[1] = {g.ctx.r7.u32, 52};
  return 2;
}

}  // namespace gta4::audio_native
