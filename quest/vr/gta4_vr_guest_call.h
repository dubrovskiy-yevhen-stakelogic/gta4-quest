// Guest memory and guest calls for the swimming / climbing hooks (gta4_vr_swim.cpp, gta4_vr_climb.cpp).
#pragma once

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "gta4_init.h"
#include "gta4_vr_player.h"

namespace gta4_vr_guest {

inline uint32_t Load(const uint8_t* base, uint32_t a) { return gta4_quest_vr::GuestLoad32(base + a); }
inline float LoadF(const uint8_t* base, uint32_t a) { return gta4_quest_vr::GuestLoadF(base + a); }
inline int LoadS16(const uint8_t* base, uint32_t a) { return int16_t(uint16_t(base[a] << 8 | base[a + 1])); }
inline void Store(uint8_t* base, uint32_t a, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + a, &v, 4);
}
inline void StoreF(uint8_t* base, uint32_t a, float v) {
  uint32_t bits;
  std::memcpy(&bits, &v, 4);
  Store(base, a, bits);
}
inline void Store16(uint8_t* base, uint32_t a, int v) {
  base[a] = uint8_t(v >> 8);
  base[a + 1] = uint8_t(v);
}
inline bool Guest(uint32_t p) { return p >= 0x10000u && p < 0xF0000000u; }
inline int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// A guest call on a scratch stack frame: [frame, frame + 512) is ours, the callee's stack starts 256 bytes under it. All
// registers come back at the end of the scope; the FPSCR copy keeps the callee's value (it mirrors the host register).
struct Scratch {
  PPCContext& ctx;
  const PPCContext saved;
  uint32_t frame;
  explicit Scratch(PPCContext& c) : ctx(c), saved(c), frame((c.r1.u32 - 1024u) & ~15u) { ctx.r1.u32 = frame - 256u; }
  ~Scratch() {
    const uint32_t csr = ctx.fpscr.csr;
    ctx = saved;
    ctx.fpscr.csr = csr;
  }
  Scratch(const Scratch&) = delete;
  Scratch& operator=(const Scratch&) = delete;
};

// The ped's velocity (vtable+232, as sub_824138D0 reads it).
inline bool Velocity(PPCContext& ctx, uint8_t* base, uint32_t ped, float out[3]) {
  const uint32_t vtable = Load(base, ped), fn = Guest(vtable) ? Load(base, vtable + 232) : 0;
  if (!Guest(fn)) return false;
  Scratch s(ctx);
  std::memset(base + s.frame, 0, 16);
  ctx.r3.u32 = s.frame;
  ctx.r4.u32 = ped;
  REX_CALL_INDIRECT_FUNC(fn);
  const uint32_t r = Guest(ctx.r3.u32) ? ctx.r3.u32 : s.frame;
  for (uint32_t i = 0; i < 3; ++i) out[i] = LoadF(base, r + 4 * i);
  return std::isfinite(out[0] + out[1] + out[2]);
}

// The water height with waves (sub_82292798); r7 = 1: also from more than 3 m under it. False: no water here.
inline bool WaterLevel(PPCContext& ctx, uint8_t* base, float x, float y, float z, float* level) {
  Scratch s(ctx);
  StoreF(base, s.frame, 0.0f);
  Store(base, ctx.r1.u32 + 92, 0);
  ctx.f1.f64 = x;
  ctx.f2.f64 = y;
  ctx.f3.f64 = z;
  ctx.f4.f64 = 6.0;
  ctx.f5.f64 = 20.0;
  ctx.r6.u64 = s.frame;
  ctx.r7.u64 = 1;
  ctx.r8.u64 = 0;
  ctx.r9.u64 = 0;
  sub_82292798(ctx, base);
  *level = LoadF(base, s.frame);
  return (ctx.r3.u32 & 0xFF) != 0 && std::isfinite(*level);
}

// The ground under a point (sub_82363158, GET_GROUND_Z_FOR_3D_COORD's own call). Task updates only, not physics substeps.
inline bool GroundZ(PPCContext& ctx, uint8_t* base, float x, float y, float z, float* ground) {
  Scratch s(ctx);
  base[s.frame] = 0;
  ctx.f1.f64 = x;
  ctx.f2.f64 = y;
  ctx.f3.f64 = z;
  ctx.r6.u64 = s.frame;
  ctx.r7.u64 = 0;
  ctx.r8.u64 = 4;
  sub_82363158(ctx, base);
  *ground = float(ctx.f1.f64);
  return base[s.frame] != 0 && std::isfinite(*ground);
}

}  // namespace gta4_vr_guest
