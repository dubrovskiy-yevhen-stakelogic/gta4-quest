// B: NdCmdLite - a compact per-command record of the frame, written by the render worker at assembly
// (retain_assembled, while the command is in cache) and read by the recorder's plan passes before the walk
// instead of the ~3 KB
// NativeCommands: the fog plan (F1, nd_fog.inc: NdGmFindRoles / NdFogNextWrite / NdFogDecide /
// NdFogCensusReaders over NdGmCmd), the chain plan (D2, nd_r3_chain.inc: NdR3ChainAccess over
// NdR3PlanCmd), D1's ps41 search (nd_r3_plan.inc) and R4's plan (nd_r4.inc over NdR4Cmd).
//
// Pure header: std only (host test tests/nd_cmd_lite_tests.cpp). Included at global scope (tests) and
// inside namespace rex::graphics::gta4_native (graphics_system.cpp, before nd_r3_plan.inc); it pulls in
// the plan headers whose abstract commands it rebuilds and nd_fog_logic.h (B4-W); #pragma once makes their
// own later includes no-ops. Every function is inline.
//
// EXACTNESS. A record holds the facts the three builders read (NdGmBuildCmds, NdR3ChainAccess::Of,
// NdR4BuildOne), captured from the same command fields; the unpackers rebuild each consumer's
// struct with that builder's own gating and defaults:
//   * draw / clear: keys, hashes, usage only with a pipeline state (kHasPs); usage only for a draw or a
//     clear with its ClearCommand bytes (kUsageValid); NdR3PlanCmd's usage defaults (depth true,
//     colour 0xF) otherwise; textures: every used stage with a texture (all 26) in stage order - NdGm /
//     NdR4 take the stages below 16 and only with a pipeline state, NdR3 all of them always; NdR3's
//     ds_write = depth_used for a clear, NdR3D3WritesDs(fixed state) for a draw (also without a pipeline
//     state);
//   * resolve: NdR3 destination always, everything else only with the ResolveCommand bytes (kBytesOk);
//     NdR3 keeps the RAW flags, NdGm / NdR4 the normalized ones; clear_depth = the bound depth-stencil
//     (index 0 = not built without a pipeline state), clear_color = render_targets[flags & 7] or the
//     source (normalization changes bits 4-6 only: one index serves both);
//   * handoff: the destination key and rebuild only with the bytes, the source generation always.
// Surface keys live in a per-frame table (NdLiteKey, exact 20-byte equality, deduplicated): index 0 =
// "not built" (the consumers' default key); a built all-zero descriptor gets its own index >= 1 (NdR3's
// `placement` is true for every built key). Generations of the used stages are a per-frame array.
//
// Hints (each the exact predicate of the scan it replaces, maintained in command order): resolves /
// handoffs (index lists: nd_r3_chain.inc's resolve and D3 loops), first_ps41 (D1's search: a draw type
// with PS hash ps41), first_ps41_vs20 (R4's is_ps41).
//
// Frames (NdLiteFrame): the worker fills the assembly frame; at SwapAssemblyFrame the frame structs swap
// with current_frame_ / assembly_frame_ (as quest_p5::SwapRecs: a new, empty assembly latches `on`; the
// recorder_sync swap pair keeps a partly assembled frame with its records); Present closes it; the frame
// side is cleared with ClearNativeFrameCommands. The recorder accepts a frame (NdLiteView) only when it
// is on, closed, not bad, its pointer array equals the walk's command array and the plan is not a
// restart (nd_cmd_lite.inc NdLitePlanBegin).
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

#include "nd_fog_logic.h"
#include "nd_gmem_probe_logic.h"
#include "nd_r3_chain_plan.h"
#include "nd_r4_plan_logic.h"
#include "nd_rec1.h"  // The dense record line (NdLiteFrame::recs1)

// ---- cvar bits ---------------------------------------------------------------------------------------
inline constexpr uint32_t kNdLiteRead = 1u;    // gta4_quest_nd_lite 1: the plans read the records
inline constexpr uint32_t kNdLiteRolesW = 2u;  // 2: B4-W - the worker runs the fog's FindRoles / NextWrite
inline constexpr uint32_t kNdHookFog = 1u;     // gta4_quest_nd_hooks 1: F1-D (nd_fog_at_ first)
inline constexpr uint32_t kNdHookPs41 = 2u;    // 2: D2-2a (ps41 pointer first)
inline constexpr uint32_t kNdHookDue = 4u;     // 4: D2-2b (NdR3ChainDue prefilter without D3 state)
inline constexpr uint32_t kNdHookLog = 8u;     // 8: D2-3 (d2 / d4 plan log by window shape, rate limit)
inline constexpr uint32_t kNdHooksKnown = 0xFu;

// ---- the record --------------------------------------------------------------------------------------
struct NdLiteKey {
  uint32_t handle = 0, address = 0, base = 0, width = 0, height = 0;
  bool operator==(const NdLiteKey& o) const {
    return handle == o.handle && address == o.address && base == o.base && width == o.width &&
           height == o.height;
  }
};
static_assert(sizeof(NdLiteKey) == 20);

enum : uint16_t {
  kNdLiteHasPs = 1u << 0,      // draw / clear / resolve: pipeline_state != null
  kNdLiteUsage = 1u << 1,      // draw / clear: GetRenderingTargetUsage taken (draw, or clear bytes ok)
  kNdLiteBytesOk = 1u << 2,    // resolve / handoff: the command bytes hold the record
  kNdLiteBlend = 1u << 3,      // draw: an attached slot blends (not identity)
  kNdLiteDstAlpha = 1u << 4,   // draw: a blend factor of an attached slot reads destination alpha
  kNdLiteAlphaTest = 1u << 5,
  kNdLiteA2c = 1u << 6,
  kNdLiteClip = 1u << 7,       // user clip planes
  kNdLiteDsEffect = 1u << 8,   // !NdR3D1aNoDepthStencilEffect(NdR3StateOf(fixed state))
  kNdLiteDsWriteFfs = 1u << 9, // draw: NdR3D3WritesDs(fixed state)
  kNdLiteDepthTest = 1u << 10,
  kNdLiteDepthWrite = 1u << 11,
  kNdLiteStencil = 1u << 12,
  kNdLiteExp0 = 1u << 13,      // resolve: no format parameters, exponent 0
  kNdLiteRebuild = 1u << 14,   // handoff: kRebuildSceneCoverage
  kNdLitePs41Vs20 = 1u << 15,  // draw: PS ps41 and VS vs20 (R4's is_ps41)
};

// Key slots: draw / clear 0 depth, 1..4 colour 0..3; resolve 0 source, 1 clear_depth, 2 clear_color;
// handoff 0 destination.
struct alignas(64) NdCmdLite {
  const void* cmd;      //  0 the command (alignment guard, never dereferenced)
  uint64_t a;           //  8 draw / clear: PS hash | resolve: destination generation | handoff: source gen
  uint64_t vs;          // 16 VS hash
  uint32_t tex_mask;    // 24 used && textures[s] != null, all stages
  uint32_t tex_off;     // 28 first index into the frame's gens (popcount(tex_mask) entries, stage order)
  uint32_t w;           // 32 draw / clear: usage.color_write_mask | resolve: RAW flags
  uint32_t b0;          // 36 draw: blend_controls[0] | resolve: normalized flags
  uint32_t prim_count;  // 40
  uint16_t key[5];      // 44
  uint16_t bits;        // 54
  uint8_t kind;         // 56 NdGmKind
  uint8_t type;         // 57 raw CommandType
  uint8_t used;         // 58 color_used | depth_used << 4
  uint8_t prim_type;    // 59
  uint32_t spare;       // 60
};
static_assert(sizeof(NdCmdLite) == 64 && alignof(NdCmdLite) == 64);
static_assert(std::is_trivially_copyable_v<NdCmdLite>);

// What the worker reads off one command (nd_cmd_lite.inc NdLiteWorkerWrite; the host test builds it
// from a mock). tex_gen[s] is read only for the stages in tex_mask.
struct NdLiteFacts {
  const void* cmd = nullptr;
  uint32_t type = 0;
  NdGmKind kind = NdGmKind::kOther;
  const void* ps_identity = nullptr;  // draw / clear: the pipeline state (key memo; snapshots are immutable)
  uint64_t ps = 0, vs = 0;
  std::array<NdLiteKey, 5> keys{};
  uint8_t key_set = 0;  // bit k: keys[k] is built (else index 0)
  uint8_t color_used = 0;
  bool depth_used = false;
  uint32_t write_mask = 0;
  uint32_t tex_mask = 0;
  uint64_t tex_gen[32];
  uint32_t blend0 = 0;
  uint16_t bits = 0;
  uint32_t prim_type = 0, prim_count = 0;
  uint32_t raw_flags = 0, norm_flags = 0;
  uint64_t a = 0;  // resolve destination / handoff source generation (draw / clear: unused, ps is used)
};

inline constexpr uint32_t kNdLiteNone32 = UINT32_MAX;

struct NdLiteFrame {
  std::vector<NdCmdLite> recs;
  std::vector<const void*> ptrs;  // recs[i].cmd, contiguous (NdLitePlanBegin compares it with the walk's array)
  std::vector<uint64_t> gens;
  std::vector<NdLiteKey> keys = std::vector<NdLiteKey>(1);  // [0] = not built
  std::vector<uint32_t> resolves, handoffs;
  uint32_t first_ps41 = kNdLiteNone32, first_ps41_vs20 = kNdLiteNone32;
  // B4-W (gta4_quest_nd_lite bit 2 with the fog latched): the fog's roles / T1 over this frame.
  NdGmRoles roles{};
  size_t t1 = kNdGmNone;
  bool roles_ok = false, fog_w = false;
  bool on = false, closed = false, bad = false;
  uint32_t plan_frame = UINT32_MAX;  // the recorder's first NdLitePlanBegin of this frame (restart guard)
  // Worker cost of this frame (sampled every 64th record).
  uint64_t wk_ns = 0, wk_timed = 0;
  // nd_rec1.h / nd_rec1.inc, gta4_quest_m46 bit 1: the dense record line of every command (recs1[i] belongs to
  // recs[i]), latched with the frame (rec1); rec1_bad: a field or table overflow, the frame is not accepted. The
  // per-frame interns follow the frame; rec1_prev_draw: the previous draw's index, rec1_prev_vs / _ps / _prim /
  // _memo: its hand-off's hashes and whether its lite hashes ran (the slot-0 back-patch, one draw late, builds
  // its core key only then); rec1_vc / rec1_sampled: gta4_native_vertex_cache_order /
  // gta4_native_sampled_stage_biases latched at the swap.
  std::vector<NdDrawRec1> recs1;
  // A5 F2 (gta4_quest_m46 bit 2, latched with rec1 as rec2): the facts line of every command (facts1[i] belongs
  // to recs1[i]; blank for non-draws and draws without a hand-off). rec1_epoch: the epoch of the session interns
  // this frame's tmpl / core ids belong to (nd_rec1.h NdRec1EpochIntern; set at the latch).
  std::vector<NdRec1Facts> facts1;
  NdRec1WordIntern rec1_sh, rec1_tex;
  bool rec1 = false, rec1_bad = false, rec1_vc = false, rec1_sampled = false, rec1_prev_memo = false;
  bool rec2 = false;
  uint32_t rec1_epoch = 0;
  uint32_t rec1_prev_draw = UINT32_MAX, rec1_prev_prim = 0;
  uint64_t rec1_prev_vs = 0, rec1_prev_ps = 0;
  uint64_t rec1_ns = 0, rec1_timed = 0;
  // Fill counters of this frame (the recorder sums them at acceptance). rec1_tmpl_ovf: core / template session
  // intern overflows of this frame (a heavy record without TmplOk is excused only then);
  // rec1_moved: hand-offs suppressed because dyn_m0 moved (Moved records).
  uint32_t rec1_draws = 0, rec1_afx = 0, rec1_placed = 0, rec1_slot0 = 0, rec1_heavy = 0, rec1_seen = 0;
  uint32_t rec1_tmpl_ovf = 0, rec1_moved = 0;
  void Clear() {
    recs.clear();
    ptrs.clear();
    gens.clear();
    keys.resize(1);
    keys[0] = NdLiteKey{};
    resolves.clear();
    handoffs.clear();
    first_ps41 = first_ps41_vs20 = kNdLiteNone32;
    roles = NdGmRoles{};
    t1 = kNdGmNone;
    roles_ok = fog_w = false;
    on = closed = bad = false;
    plan_frame = UINT32_MAX;
    wk_ns = wk_timed = 0;
    recs1.clear();
    facts1.clear();
    rec1_sh.Clear();
    rec1_tex.Clear();
    rec1 = rec1_bad = rec1_vc = rec1_sampled = rec1_prev_memo = false;
    rec2 = false;
    rec1_epoch = 0;
    rec1_prev_draw = UINT32_MAX;
    rec1_prev_prim = 0;
    rec1_prev_vs = rec1_prev_ps = 0;
    rec1_ns = rec1_timed = 0;
    rec1_draws = rec1_afx = rec1_placed = rec1_slot0 = rec1_heavy = rec1_seen = 0;
    rec1_tmpl_ovf = rec1_moved = 0;
  }
};

// The worker's per-assembly packing state: the key table (open addressing) and the pipeline-state memo.
// Reset at every swap (the frame it indexes changes).
struct NdLitePacker {
  static constexpr uint32_t kSlots = 1024;
  std::array<uint16_t, kSlots> slot{};  // index into the frame's keys (0 = empty)
  const void* memo_ps = nullptr;
  std::array<uint16_t, 5> memo_keys{};
  void Reset() {
    slot.fill(0);
    memo_ps = nullptr;
  }
  static uint32_t Hash(const NdLiteKey& k) {
    uint64_t h = (uint64_t(k.handle) << 32 | k.address) * 0x9E3779B97F4A7C15ull;
    h ^= (uint64_t(k.base) << 32 | k.width) * 0xC2B2AE3D27D4EB4Full;
    h ^= uint64_t(k.height) * 0x165667B19E3779F9ull;
    h ^= h >> 29;
    return uint32_t(h) & (kSlots - 1);
  }
  // The index of `k` in f.keys (appended when new); 0 and f.bad on overflow.
  uint16_t Key(NdLiteFrame& f, const NdLiteKey& k) {
    uint32_t s = Hash(k);
    for (uint32_t probe = 0; probe < kSlots; ++probe, s = (s + 1) & (kSlots - 1)) {
      const uint16_t idx = slot[s];
      if (!idx) {
        if (f.keys.size() >= 65535u) {
          f.bad = true;
          return 0;
        }
        slot[s] = uint16_t(f.keys.size());
        f.keys.push_back(k);
        return slot[s];
      }
      if (f.keys[idx] == k) return idx;
    }
    f.bad = true;  // table full
    return 0;
  }
};

// Appends the record of `x` (and its generations / keys / hints) to `f`.
inline void NdLitePack(NdLiteFrame& f, NdLitePacker& p, const NdLiteFacts& x) {
  const uint32_t index = uint32_t(f.recs.size());
  NdCmdLite r;
  std::memset(&r, 0, sizeof(r));
  r.cmd = x.cmd;
  r.type = uint8_t(x.type);
  r.kind = uint8_t(x.kind);
  if (x.type > 255u || x.prim_type > 255u || f.gens.size() > UINT32_MAX - 32u) f.bad = true;
  r.prim_type = uint8_t(x.prim_type);
  r.prim_count = x.prim_count;
  r.vs = x.vs;
  r.bits = x.bits;
  r.used = uint8_t((x.color_used & 0xFu) | (x.depth_used ? 0x10u : 0u));
  r.tex_mask = x.tex_mask;
  r.tex_off = uint32_t(f.gens.size());
  for (uint32_t m = x.tex_mask; m; m &= m - 1u) f.gens.push_back(x.tex_gen[std::countr_zero(m)]);
  const bool attach = x.kind == NdGmKind::kDraw || x.kind == NdGmKind::kClear;
  if (attach) {
    r.a = x.ps;
    r.w = x.write_mask;
    r.b0 = x.blend0;
    if (x.key_set == 0x1Fu && x.ps_identity && x.ps_identity == p.memo_ps) {
      for (uint32_t k = 0; k < 5; ++k) r.key[k] = p.memo_keys[k];
    } else {
      for (uint32_t k = 0; k < 5; ++k) r.key[k] = (x.key_set >> k & 1u) ? p.Key(f, x.keys[k]) : 0;
      if (x.key_set == 0x1Fu && x.ps_identity) {
        p.memo_ps = x.ps_identity;
        for (uint32_t k = 0; k < 5; ++k) p.memo_keys[k] = r.key[k];
      }
    }
  } else {
    r.a = x.a;
    r.w = x.raw_flags;
    r.b0 = x.norm_flags;
    for (uint32_t k = 0; k < 5; ++k) r.key[k] = (x.key_set >> k & 1u) ? p.Key(f, x.keys[k]) : 0;
  }
  f.recs.push_back(r);
  f.ptrs.push_back(x.cmd);
  if (x.kind == NdGmKind::kResolve) f.resolves.push_back(index);
  if (x.kind == NdGmKind::kHandoff) f.handoffs.push_back(index);
  if (x.kind == NdGmKind::kDraw && (x.bits & kNdLiteHasPs) && x.ps == kNdGmPs41 &&
      f.first_ps41 == kNdLiteNone32)
    f.first_ps41 = index;
  if ((x.bits & kNdLitePs41Vs20) && f.first_ps41_vs20 == kNdLiteNone32) f.first_ps41_vs20 = index;
}

// ---- the view (one frame; the negative control's copy carries an overlay) ----------------------------
struct NdLiteView {
  const NdLiteFrame* f = nullptr;
  bool check = false;  // this frame runs the self-check (nd_cmd_lite.inc)
  // Overlay (negative-control copies only; the live view keeps SIZE_MAX / 0 / false).
  size_t neg_i = SIZE_MAX;
  NdCmdLite neg_rec{};
  // gens[neg_gen_i .. neg_gen_i + neg_gen_n) holding neg_gen_match read as neg_gen_v (every stage of one
  // record that samples the generation: the fog may sample 823 at more than one stage).
  size_t neg_gen_i = SIZE_MAX, neg_gen_n = 0;
  uint64_t neg_gen_match = 0, neg_gen_v = 0;
  // first_ps41_vs20 as the corrupted records would give it (the ps41 control: R4's is_ps41 reads the hint).
  bool neg_hint = false;
  size_t neg_hint_ps41_vs20 = SIZE_MAX;
  mutable uint64_t cmd_fb = 0;  // per-command fallbacks (the record names another command)

  size_t size() const { return f->recs.size(); }
  const NdCmdLite& Rec(size_t i) const { return i == neg_i ? neg_rec : f->recs[i]; }
  uint64_t Gen(size_t k) const {
    const uint64_t g = f->gens[k];
    return k - neg_gen_i < neg_gen_n && g == neg_gen_match ? neg_gen_v : g;  // (n = 0: never)
  }
  const NdLiteKey& Key(uint16_t k) const { return f->keys[k]; }
  // The frame's hints. The overlay touches only first_ps41_vs20 (the ps41 control); the self-check compares
  // the live frame's hints (f->...) with full scans.
  size_t FirstPs41() const { return f->first_ps41 == kNdLiteNone32 ? SIZE_MAX : f->first_ps41; }
  size_t FirstPs41Vs20() const {
    if (neg_hint) [[unlikely]] return neg_hint_ps41_vs20;
    return f->first_ps41_vs20 == kNdLiteNone32 ? SIZE_MAX : f->first_ps41_vs20;
  }
};
// R4's is_ps41 on an accepted view (nd_r4.inc NdR4Access, the host test's NdLiteR4Hint): the first
// ps41 / vs20 draw in command order. Exact for NdR4PlanFrame only, whose ps41 search stops at its first hit.
inline bool NdLiteHintPs41Vs20(const NdLiteView& v, size_t i) { return i == v.FirstPs41Vs20(); }

namespace nd_lite_detail {
inline NdGmKey GmKey(const NdLiteView& v, uint16_t k) {
  const NdLiteKey& x = v.Key(k);
  NdGmKey o;
  o.handle = x.handle;
  o.address = x.address;
  return o;
}
inline NdR3PlanKey R3Key(const NdLiteView& v, uint16_t k) {
  NdR3PlanKey o;
  if (!k) return o;  // not built: the default key (placement false)
  const NdLiteKey& x = v.Key(k);
  o.handle = x.handle;
  o.address = x.address;
  o.base = x.base;
  o.width = x.width;
  o.height = x.height;
  o.placement = true;
  return o;
}
inline NdR4Key R4Key(const NdLiteView& v, uint16_t k) {
  const NdLiteKey& x = v.Key(k);
  NdR4Key o;
  o.handle = x.handle;
  o.address = x.address;
  o.base = x.base;
  o.width = x.width;
  o.height = x.height;
  return o;
}
}  // namespace nd_lite_detail

// Query the packed generation list in place. R3 takes the first N used stages,
// GM takes the used stages below N. A repeated generation counts as ONE reader.
inline bool NdLiteReads(const NdLiteView& v, const NdCmdLite& r, uint32_t mask,
                        uint32_t limit, uint64_t generation) {
  if (!generation) return false;
  for (uint32_t j = 0; mask && j < limit; mask &= mask - 1u, ++j)
    if (v.Gen(r.tex_off + j) == generation) return true;
  return false;
}

// -1 requests the full R3 command. Resolves, handoffs, clears and possible
// writers retain all placement and alias checks in NdR3ScanRename.
inline int NdLiteDrawRead(const NdLiteView& v, size_t i, uint64_t generation,
                          const NdR3PlanKey* source, bool depth) {
  const auto& r = v.Rec(i);
  if (NdGmKind(r.kind) != NdGmKind::kDraw) return -1;
  constexpr uint32_t usage = kNdLiteHasPs | kNdLiteUsage;
  if (source && (r.bits & usage) == usage) {
    if (depth) {
      if ((r.used & 16u) && nd_lite_detail::R3Key(v, r.key[0]).SameHandle(*source)) return -1;
    } else {
      for (uint32_t m = r.used & 15u; m; m &= m - 1u)
        if (nd_lite_detail::R3Key(v, r.key[1 + std::countr_zero(m)]).Same(*source)) return -1;
    }
  }
  return NdLiteReads(v, r, r.tex_mask, kNdR3PlanMaxSampled, generation);
}

inline bool NdLiteGmReads(const NdLiteView& v, size_t i, uint64_t generation) {
  const auto& r = v.Rec(i);
  return NdGmKind(r.kind) == NdGmKind::kDraw && (r.bits & kNdLiteHasPs) &&
         NdLiteReads(v, r, r.tex_mask & ((1u << kNdGmMaxTex) - 1u), kNdGmMaxTex, generation);
}

// NdGmBuildCmds (nd_gmem_probe.inc) of command i.
template <bool RoleOnly = false>
inline NdGmCmd NdLiteUnpackGm(const NdLiteView& v, size_t i) {
  using namespace nd_lite_detail;
  const NdCmdLite& r = v.Rec(i);
  NdGmCmd o;
  o.kind = NdGmKind(r.kind);
  o.type = r.type;
  switch (o.kind) {
    case NdGmKind::kDraw:
    case NdGmKind::kClear: {
      if (!(r.bits & kNdLiteHasPs)) break;
      o.ps = r.a;
      o.vs = r.vs;
      o.depth = GmKey(v, r.key[0]);
      for (uint32_t k = 0; k < 4; ++k) o.color[k] = GmKey(v, r.key[1 + k]);
      if (r.bits & kNdLiteUsage) {
        o.color_used = uint8_t(r.used & 0xFu);
        o.depth_used = (r.used & 0x10u) != 0;
        o.write_mask = r.w;
      }
      if (RoleOnly || o.kind != NdGmKind::kDraw) break;
      uint32_t g = r.tex_off;
      for (uint32_t m = r.tex_mask; m; m &= m - 1u, ++g) {
        const uint32_t s = uint32_t(std::countr_zero(m));
        if (s >= kNdGmMaxTex) break;
        o.tex[s] = v.Gen(g);
        o.used_texture_mask |= 1u << s;
      }
      o.blend0 = r.b0;
      o.blend = (r.bits & kNdLiteBlend) != 0;
      o.depth_test = (r.bits & kNdLiteDepthTest) != 0;
      o.depth_write = (r.bits & kNdLiteDepthWrite) != 0;
      o.stencil = (r.bits & kNdLiteStencil) != 0;
      o.prim_type = r.prim_type;
      o.prim_count = r.prim_count;
      break;
    }
    case NdGmKind::kResolve:
      if (!(r.bits & kNdLiteBytesOk)) break;
      o.flags = r.b0;
      o.source = GmKey(v, r.key[0]);
      o.exp0 = (r.bits & kNdLiteExp0) != 0;
      o.destination = r.a;
      break;
    case NdGmKind::kHandoff:
      if (r.bits & kNdLiteBytesOk) o.handoff_destination = GmKey(v, r.key[0]);
      o.handoff_source = r.a;
      break;
    default:
      break;
  }
  return o;
}

// NdR3ChainAccess::Of (nd_r3_chain.inc) of command i (frames without temporal bindings).
inline NdR3PlanCmd NdLiteUnpackR3(const NdLiteView& v, size_t i) {
  using namespace nd_lite_detail;
  const NdCmdLite& r = v.Rec(i);
  NdR3PlanCmd o;
  switch (NdGmKind(r.kind)) {
    case NdGmKind::kDraw:
    case NdGmKind::kClear: {
      const bool draw = NdGmKind(r.kind) == NdGmKind::kDraw;
      o.kind = draw ? NdR3PlanKind::kDraw : NdR3PlanKind::kClear;
      if (r.bits & kNdLiteHasPs) {
        o.depth = R3Key(v, r.key[0]);
        for (uint32_t k = 0; k < 4; ++k) o.color[k] = R3Key(v, r.key[1 + k]);
        if (r.bits & kNdLiteUsage) {
          o.depth_used = (r.used & 0x10u) != 0;
          o.color_used = uint8_t(r.used & 0xFu);
        }
      }
      o.ds_write = draw ? (r.bits & kNdLiteDsWriteFfs) != 0 : o.depth_used;
      if (draw) {
        uint32_t g = r.tex_off;
        for (uint32_t m = r.tex_mask; m && o.sampled_count < kNdR3PlanMaxSampled; m &= m - 1u, ++g)
          o.sampled[o.sampled_count++] = v.Gen(g);
      }
      break;
    }
    case NdGmKind::kResolve:
      o.kind = NdR3PlanKind::kResolve;
      if (r.bits & kNdLiteBytesOk) {
        o.source = R3Key(v, r.key[0]);
        o.resolve_flags = r.w;
        o.clear_depth = R3Key(v, r.key[1]);
        o.clear_color = R3Key(v, r.key[2]);
      }
      o.destination = r.a;
      break;
    case NdGmKind::kHandoff:
      o.kind = NdR3PlanKind::kHandoff;
      if (r.bits & kNdLiteBytesOk) {
        o.handoff_destination = R3Key(v, r.key[0]);
        o.rebuild = (r.bits & kNdLiteRebuild) != 0;
      }
      o.handoff_source = r.a;
      break;
    default:
      break;
  }
  return o;
}

// NdR4PlanPrepare's Build (nd_r4.inc NdR4BuildOne) of command i.
inline NdR4Cmd NdLiteUnpackR4(const NdLiteView& v, size_t i) {
  using namespace nd_lite_detail;
  const NdCmdLite& r = v.Rec(i);
  NdR4Cmd o;
  switch (NdGmKind(r.kind)) {
    case NdGmKind::kDraw:
    case NdGmKind::kClear: {
      const bool draw = NdGmKind(r.kind) == NdGmKind::kDraw;
      o.kind = draw ? NdR4Kind::kDraw : NdR4Kind::kClear;
      if (!(r.bits & kNdLiteHasPs)) break;
      o.ps = r.a;
      o.vs = r.vs;
      o.depth = R4Key(v, r.key[0]);
      for (uint32_t k = 0; k < 4; ++k) o.color[k] = R4Key(v, r.key[1 + k]);
      if (r.bits & kNdLiteUsage) {
        o.color_used = uint8_t(r.used & 0xFu);
        o.depth_used = (r.used & 0x10u) != 0;
        o.write_mask = r.w;
      }
      if (!draw) break;
      uint32_t g = r.tex_off;
      for (uint32_t m = r.tex_mask; m; m &= m - 1u, ++g) {
        const uint32_t s = uint32_t(std::countr_zero(m));
        if (s >= kNdR4MaxTex) break;
        o.tex[s] = v.Gen(g);
        o.used_texture_mask |= 1u << s;
      }
      o.blend = (r.bits & kNdLiteBlend) != 0;
      o.dst_alpha = (r.bits & kNdLiteDstAlpha) != 0;
      o.alpha_test = (r.bits & kNdLiteAlphaTest) != 0;
      o.a2c = (r.bits & kNdLiteA2c) != 0;
      o.clip_planes = (r.bits & kNdLiteClip) != 0;
      o.ds_effect = (r.bits & kNdLiteDsEffect) != 0;
      break;
    }
    case NdGmKind::kResolve:
      o.kind = NdR4Kind::kResolve;
      if (!(r.bits & kNdLiteBytesOk)) break;
      o.flags = r.b0;
      o.source = R4Key(v, r.key[0]);
      o.exp0 = (r.bits & kNdLiteExp0) != 0;
      o.clear_depth = R4Key(v, r.key[1]);
      o.clear_color = R4Key(v, r.key[2]);
      o.destination = r.a;
      break;
    case NdGmKind::kHandoff:
      o.kind = NdR4Kind::kHandoff;
      if (r.bits & kNdLiteBytesOk) o.handoff_destination = R4Key(v, r.key[0]);
      o.handoff_source = r.a;
      break;
    default:
      break;
  }
  return o;
}

inline bool NdLitePs41Vs20(const NdLiteView& v, size_t i) { return (v.Rec(i).bits & kNdLitePs41Vs20) != 0; }

// The renderer's accesses: command i of the walk is `cmd`; a record naming another command (never on an
// accepted frame: NdLitePlanBegin compared the arrays) falls back to the full builder `fb` for that command.
template <typename Fallback>
NdGmCmd NdLiteAtGm(const NdLiteView& v, size_t i, const void* cmd, const Fallback& fb) {
  if (v.Rec(i).cmd != cmd) [[unlikely]] {
    ++v.cmd_fb;
    return fb();
  }
  return NdLiteUnpackGm(v, i);
}
template <typename Fallback>
NdR3PlanCmd NdLiteAtR3(const NdLiteView& v, size_t i, const void* cmd, const Fallback& fb) {
  if (v.Rec(i).cmd != cmd) [[unlikely]] {
    ++v.cmd_fb;
    return fb();
  }
  return NdLiteUnpackR3(v, i);
}
template <typename Fallback>
NdR4Cmd NdLiteAtR4(const NdLiteView& v, size_t i, const void* cmd, const Fallback& fb) {
  if (v.Rec(i).cmd != cmd) [[unlikely]] {
    ++v.cmd_fb;
    return fb();
  }
  return NdLiteUnpackR4(v, i);
}
// The record's ps41 / vs20 bit, guarded: -1 = the record names another command (the caller tests the command),
// else 0 / 1. (R4's is_ps41 reads the hint, NdLiteHintPs41Vs20; this guarded form is the host test's.)
inline int NdLiteAtPs41Vs20(const NdLiteView& v, size_t i, const void* cmd) {
  const NdCmdLite& r = v.Rec(i);
  if (r.cmd != cmd) [[unlikely]] {
    ++v.cmd_fb;
    return -1;
  }
  return (r.bits & kNdLitePs41Vs20) ? 1 : 0;
}

// The fog's access over a view alone (the worker's B4-W, the host test, the negative control).
struct NdLiteGmPure {
  const NdLiteView* v = nullptr;
  size_t size() const { return v->size(); }
  NdGmCmd at(size_t i) const { return NdLiteUnpackGm(*v, i); }
  NdGmCmd role(size_t i) const { return NdLiteUnpackGm<true>(*v, i); }
  bool reads(size_t i, uint64_t g) const { return NdLiteGmReads(*v, i, g); }
};
// NdR3 / NdR4 accesses over a view alone (host test, negative control).
struct NdLiteR3Pure {
  const NdLiteView* v = nullptr;
  size_t size() const { return v->size(); }
  NdR3PlanCmd at(size_t i) const { return NdLiteUnpackR3(*v, i); }
  int draw_read(size_t i, uint64_t generation, const NdR3PlanKey* source, bool depth) const {
    return NdLiteDrawRead(*v, i, generation, source, depth);
  }
};
struct NdLiteR4Pure {
  const NdLiteView* v = nullptr;
  size_t size() const { return v->size(); }
  NdR4Cmd at(size_t i) const { return NdLiteUnpackR4(*v, i); }
  bool is_ps41(size_t i) const { return NdLitePs41Vs20(*v, i); }
};
// The same with the live branch of NdR4Access::is_ps41 (the hint), host test.
struct NdLiteR4Hint {
  const NdLiteView* v = nullptr;
  size_t size() const { return v->size(); }
  NdR4Cmd at(size_t i) const { return NdLiteUnpackR4(*v, i); }
  bool is_ps41(size_t i) const { return NdLiteHintPs41Vs20(*v, i); }
};

// B4-W on the worker (frame closed): the fog's roles and T1 over the records (the same templates, on the
// same values, as nd_fog.inc NdFogPlanPrepare runs).
inline void NdLiteWorkerRoles(NdLiteFrame& f) {
  const NdLiteView v{&f};
  const NdLiteGmPure a{&v};
  f.roles = NdGmFindRoles(a);
  f.t1 = f.roles.fog != kNdGmNone && f.roles.g823 ? NdFogNextWrite(a, f.roles.fog, f.roles.g823) : kNdGmNone;
  f.roles_ok = true;
}

// ---- the swap / clear state machine (graphics_system.cpp SwapAssemblyFrame / ClearNativeFrameCommands;
// quest_p5::SwapRecs semantics) ------------------------------------------------------------------------
// (A5 F1: `rec1` = gta4_quest_m46 bit 1 latched with the frame; the records need the lite frame. F2: `rec2` = bit
// 2, only with rec1.)
inline void NdLiteSwapFrames(NdLiteFrame& assembly, NdLiteFrame& frame, bool assembly_empty, bool latch,
                             bool fog_w, bool rec1 = false, bool rec2 = false) {
  std::swap(assembly, frame);
  if (assembly_empty) {
    assembly.Clear();
    assembly.on = latch;
    assembly.fog_w = latch && fog_w;
    assembly.rec1 = latch && rec1;
    assembly.rec2 = assembly.rec1 && rec2;
  }
}

// ---- self-check: field-by-field comparisons (-1 equal, else the first differing field) --------------
inline constexpr const char* kNdLiteGmFields[] = {
    "kind", "type", "ps", "vs", "color", "color_used", "depth", "depth_used", "used_tex", "tex",
    "write_mask", "blend0", "blend", "depth_test", "depth_write", "stencil", "prim_type", "prim_count",
    "source", "flags", "destination", "exp0", "handoff_dst", "handoff_src"};
inline int NdLiteEqGm(const NdGmCmd& a, const NdGmCmd& b) {
  const auto key = [](const NdGmKey& x, const NdGmKey& y) { return x.handle == y.handle && x.address == y.address; };
  if (a.kind != b.kind) return 0;
  if (a.type != b.type) return 1;
  if (a.ps != b.ps) return 2;
  if (a.vs != b.vs) return 3;
  for (uint32_t k = 0; k < 4; ++k)
    if (!key(a.color[k], b.color[k])) return 4;
  if (a.color_used != b.color_used) return 5;
  if (!key(a.depth, b.depth)) return 6;
  if (a.depth_used != b.depth_used) return 7;
  if (a.used_texture_mask != b.used_texture_mask) return 8;
  if (a.tex != b.tex) return 9;
  if (a.write_mask != b.write_mask) return 10;
  if (a.blend0 != b.blend0) return 11;
  if (a.blend != b.blend) return 12;
  if (a.depth_test != b.depth_test) return 13;
  if (a.depth_write != b.depth_write) return 14;
  if (a.stencil != b.stencil) return 15;
  if (a.prim_type != b.prim_type) return 16;
  if (a.prim_count != b.prim_count) return 17;
  if (!key(a.source, b.source)) return 18;
  if (a.flags != b.flags) return 19;
  if (a.destination != b.destination) return 20;
  if (a.exp0 != b.exp0) return 21;
  if (!key(a.handoff_destination, b.handoff_destination)) return 22;
  if (a.handoff_source != b.handoff_source) return 23;
  return -1;
}

inline bool NdLiteR3KeyEq(const NdR3PlanKey& x, const NdR3PlanKey& y) {
  return x.handle == y.handle && x.address == y.address && x.base == y.base && x.width == y.width &&
         x.height == y.height && x.placement == y.placement;
}
inline constexpr const char* kNdLiteR3Fields[] = {
    "kind", "depth", "color", "depth_used", "color_used", "ds_write", "sampled_count", "sampled", "source",
    "resolve_flags", "destination", "clear_depth", "clear_color", "handoff_dst", "handoff_src", "rebuild"};
inline int NdLiteEqR3(const NdR3PlanCmd& a, const NdR3PlanCmd& b) {
  if (a.kind != b.kind) return 0;
  if (!NdLiteR3KeyEq(a.depth, b.depth)) return 1;
  for (uint32_t k = 0; k < 4; ++k)
    if (!NdLiteR3KeyEq(a.color[k], b.color[k])) return 2;
  if (a.depth_used != b.depth_used) return 3;
  if (a.color_used != b.color_used) return 4;
  if (a.ds_write != b.ds_write) return 5;
  if (a.sampled_count != b.sampled_count) return 6;
  if (a.sampled != b.sampled) return 7;
  if (!NdLiteR3KeyEq(a.source, b.source)) return 8;
  if (a.resolve_flags != b.resolve_flags) return 9;
  if (a.destination != b.destination) return 10;
  if (!NdLiteR3KeyEq(a.clear_depth, b.clear_depth)) return 11;
  if (!NdLiteR3KeyEq(a.clear_color, b.clear_color)) return 12;
  if (!NdLiteR3KeyEq(a.handoff_destination, b.handoff_destination)) return 13;
  if (a.handoff_source != b.handoff_source) return 14;
  if (a.rebuild != b.rebuild) return 15;
  return -1;
}

inline bool NdLiteR4KeyEq(const NdR4Key& x, const NdR4Key& y) {
  return x.handle == y.handle && x.address == y.address && x.base == y.base && x.width == y.width &&
         x.height == y.height;
}
inline constexpr const char* kNdLiteR4Fields[] = {
    "kind", "ps", "vs", "color", "color_used", "depth", "depth_used", "write_mask", "used_tex", "tex",
    "blend", "dst_alpha", "alpha_test", "a2c", "clip_planes", "ds_effect", "msaa", "source", "clear_color",
    "clear_depth", "flags", "destination", "exp0", "handoff_dst", "handoff_src", "is_ps41"};
inline int NdLiteEqR4(const NdR4Cmd& a, const NdR4Cmd& b) {
  if (a.kind != b.kind) return 0;
  if (a.ps != b.ps) return 1;
  if (a.vs != b.vs) return 2;
  for (uint32_t k = 0; k < 4; ++k)
    if (!NdLiteR4KeyEq(a.color[k], b.color[k])) return 3;
  if (a.color_used != b.color_used) return 4;
  if (!NdLiteR4KeyEq(a.depth, b.depth)) return 5;
  if (a.depth_used != b.depth_used) return 6;
  if (a.write_mask != b.write_mask) return 7;
  if (a.used_texture_mask != b.used_texture_mask) return 8;
  if (a.tex != b.tex) return 9;
  if (a.blend != b.blend) return 10;
  if (a.dst_alpha != b.dst_alpha) return 11;
  if (a.alpha_test != b.alpha_test) return 12;
  if (a.a2c != b.a2c) return 13;
  if (a.clip_planes != b.clip_planes) return 14;
  if (a.ds_effect != b.ds_effect) return 15;
  if (a.msaa != b.msaa) return 16;
  if (!NdLiteR4KeyEq(a.source, b.source)) return 17;
  if (!NdLiteR4KeyEq(a.clear_color, b.clear_color)) return 18;
  if (!NdLiteR4KeyEq(a.clear_depth, b.clear_depth)) return 19;
  if (a.flags != b.flags) return 20;
  if (a.destination != b.destination) return 21;
  if (a.exp0 != b.exp0) return 22;
  if (!NdLiteR4KeyEq(a.handoff_destination, b.handoff_destination)) return 23;
  if (a.handoff_source != b.handoff_source) return 24;
  return -1;
}
inline constexpr int kNdLiteR4FieldIsPs41 = 25;

inline constexpr const char* kNdLiteRoleFields[] = {
    "gbuf_first", "gbuf_last", "ps41", "p11_first", "p11_last", "sun_first", "light_first", "h_start", "x2",
    "s2a", "s2b", "fog", "h3_first", "h3_last", "gbuf_draws", "p11_draws", "sun_draws", "light_draws",
    "h3_draws", "rt", "g", "s12", "d810", "hdr", "g822", "g823", "pg_first", "pg_last", "ph_first", "ph_last"};
inline int NdLiteEqRoles(const NdGmRoles& a, const NdGmRoles& b) {
  const auto key = [](const NdGmKey& x, const NdGmKey& y) { return x.handle == y.handle && x.address == y.address; };
  const size_t ia[] = {a.gbuf_first, a.gbuf_last, a.ps41, a.p11_first, a.p11_last, a.sun_first,
                       a.light_first, a.h_start, a.x2, a.s2a, a.s2b, a.fog, a.h3_first, a.h3_last};
  const size_t ib[] = {b.gbuf_first, b.gbuf_last, b.ps41, b.p11_first, b.p11_last, b.sun_first,
                       b.light_first, b.h_start, b.x2, b.s2a, b.s2b, b.fog, b.h3_first, b.h3_last};
  for (int k = 0; k < 14; ++k)
    if (ia[k] != ib[k]) return k;
  if (a.gbuf_draws != b.gbuf_draws) return 14;
  if (a.p11_draws != b.p11_draws) return 15;
  if (a.sun_draws != b.sun_draws) return 16;
  if (a.light_draws != b.light_draws) return 17;
  if (a.h3_draws != b.h3_draws) return 18;
  for (uint32_t k = 0; k < 3; ++k)
    if (!key(a.rt[k], b.rt[k])) return 19;
  if (!key(a.g, b.g)) return 20;
  if (!key(a.s12, b.s12)) return 21;
  if (!key(a.d810, b.d810)) return 22;
  if (!key(a.hdr, b.hdr)) return 23;
  if (a.g822 != b.g822) return 24;
  if (a.g823 != b.g823) return 25;
  if (a.pg_first != b.pg_first) return 26;
  if (a.pg_last != b.pg_last) return 27;
  if (a.ph_first != b.ph_first) return 28;
  if (a.ph_last != b.ph_last) return 29;
  return -1;
}

inline constexpr const char* kNdLiteScanFields[] = {"end", "end_kind", "readers", "readers_after",
                                                    "through_dropped"};
inline int NdLiteEqScan(const NdR3RenameScan& a, const NdR3RenameScan& b) {
  if (a.end != b.end) return 0;
  if (a.end_kind != b.end_kind) return 1;
  if (a.readers != b.readers) return 2;
  if (a.readers_after != b.readers_after) return 3;
  if (a.through_dropped != b.through_dropped) return 4;
  return -1;
}
inline constexpr const char* kNdLiteHandoffFields[] = {"p11", "check", "horizon", "ds_writer", "reason"};
inline int NdLiteEqHandoff(const NdR3HandoffPlan& a, const NdR3HandoffPlan& b) {
  if (a.p11 != b.p11) return 0;
  if (a.check != b.check) return 1;
  if (a.horizon != b.horizon) return 2;
  if (a.ds_writer != b.ds_writer) return 3;
  if (a.reason != b.reason) return 4;
  return -1;
}

inline constexpr const char* kNdLiteR4PlanFields[] = {
    "reason", "r20", "r16", "r768", "ps41", "r273", "r274", "handoff", "ps31", "p11_first", "p11_last", "r812",
    "s2_first", "s0", "s2", "s12", "g", "d810", "a", "t", "ps32", "p11_draws", "readers_t", "readers_s12",
    "readers_s2", "resolves_g", "rename_reason", "rename_tail_dirty", "rename_first", "rename_touch",
    "s12_other_first", "s12_other_touch", "s12_other_n"};
inline int NdLiteEqR4Plan(const NdR4Plan& a, const NdR4Plan& b) {
  const auto touch = [](const NdR4Touch& x, const NdR4Touch& y) {
    return x.rel == y.rel && x.role == y.role && x.rels == y.rels && NdLiteR4KeyEq(x.key, y.key);
  };
  if (a.reason != b.reason) return 0;
  const size_t ia[] = {a.r20, a.r16, a.r768, a.ps41, a.r273, a.r274, a.handoff, a.ps31, a.p11_first,
                       a.p11_last, a.r812, a.s2_first};
  const size_t ib[] = {b.r20, b.r16, b.r768, b.ps41, b.r273, b.r274, b.handoff, b.ps31, b.p11_first,
                       b.p11_last, b.r812, b.s2_first};
  for (int k = 0; k < 12; ++k)
    if (ia[k] != ib[k]) return 1 + k;
  if (!NdLiteR4KeyEq(a.s0, b.s0)) return 13;
  if (!NdLiteR4KeyEq(a.s2, b.s2)) return 14;
  if (!NdLiteR4KeyEq(a.s12, b.s12)) return 15;
  if (!NdLiteR4KeyEq(a.g, b.g)) return 16;
  if (!NdLiteR4KeyEq(a.d810, b.d810)) return 17;
  if (a.a != b.a) return 18;
  if (a.t != b.t) return 19;
  if (a.ps32 != b.ps32) return 20;
  if (a.p11_draws != b.p11_draws) return 21;
  if (a.readers_t != b.readers_t) return 22;
  if (a.readers_s12 != b.readers_s12) return 23;
  if (a.readers_s2 != b.readers_s2) return 24;
  if (a.resolves_g != b.resolves_g) return 25;
  if (a.rename_reason != b.rename_reason) return 26;
  if (a.rename_tail_dirty != b.rename_tail_dirty) return 27;
  if (a.rename_first != b.rename_first) return 28;
  if (!touch(a.rename_touch, b.rename_touch)) return 29;
  if (a.s12_other_first != b.s12_other_first) return 30;
  if (!touch(a.s12_other_touch, b.s12_other_touch)) return 31;
  if (a.s12_other_n != b.s12_other_n) return 32;
  return -1;
}

// ---- negative controls (gta4_quest_nd_lite_check_neg): one field of a COPY of the view -------------
enum NdLiteNeg : uint32_t { kNdLiteNegG823 = 0, kNdLiteNegPs41, kNdLiteNegKey, kNdLiteNegFlags, kNdLiteNegCount };
inline constexpr const char* kNdLiteNegNames[kNdLiteNegCount] = {"g823", "ps41", "key", "flags"};
// Applies control `k` to `v` (a copy of the live view): g823 - the fog draw's (index `fog`) generation
// `g823` at every stage sampling it; ps41 - the kNdLitePs41Vs20 bit of the first ps41 / vs20 draw and the
// first_ps41_vs20 hint (the next such record, or none); key - the
// source key index of resolve `r20` (else the frame's first depth resolve); flags - the raw flags of the
// frame's first resolve (bit 9, the depth clear). Returns the record index it changed (SIZE_MAX: the
// frame has no target for it; the view is unchanged).
inline size_t NdLiteNegApply(NdLiteView& v, uint32_t k, size_t fog, uint64_t g823, size_t r20) {
  const NdLiteFrame& f = *v.f;
  switch (k) {
    case kNdLiteNegG823: {
      if (fog >= f.recs.size() || !g823) return SIZE_MAX;
      // Every sampling stage of the fog draw holding g823 (one left intact would keep SampleMask(g823) and
      // the roles: a false "neg-missed plan").
      const NdCmdLite& r = f.recs[fog];
      size_t lo = SIZE_MAX, hi = 0;
      uint32_t g = r.tex_off;
      for (uint32_t m = r.tex_mask; m; m &= m - 1u, ++g) {
        if (uint32_t(std::countr_zero(m)) >= kNdGmMaxTex) break;
        if (f.gens[g] == g823) {
          lo = std::min<size_t>(lo, g);
          hi = g;
        }
      }
      if (lo == SIZE_MAX) return SIZE_MAX;
      v.neg_gen_i = lo;
      v.neg_gen_n = hi - lo + 1;
      v.neg_gen_match = g823;
      v.neg_gen_v = (g823 ^ 0x9E3779B97F4A7C15ull) | 1ull;
      return fog;
    }
    case kNdLiteNegPs41: {
      // The record bit and the hint it implies (R4's is_ps41 reads the hint on every view, live or copy).
      if (f.first_ps41_vs20 == kNdLiteNone32) return SIZE_MAX;
      v.neg_i = f.first_ps41_vs20;
      v.neg_rec = f.recs[v.neg_i];
      v.neg_rec.bits ^= kNdLitePs41Vs20;
      v.neg_hint = true;
      v.neg_hint_ps41_vs20 = SIZE_MAX;
      for (size_t j = v.neg_i + 1; j < f.recs.size(); ++j)
        if (f.recs[j].bits & kNdLitePs41Vs20) {
          v.neg_hint_ps41_vs20 = j;
          break;
        }
      return v.neg_i;
    }
    case kNdLiteNegKey: {
      size_t at = r20 < f.recs.size() && NdGmKind(f.recs[r20].kind) == NdGmKind::kResolve ? r20 : SIZE_MAX;
      for (size_t j = 0; at == SIZE_MAX && j < f.resolves.size(); ++j)
        if ((f.recs[f.resolves[j]].b0 & 7u) == 4u && (f.recs[f.resolves[j]].bits & kNdLiteBytesOk)) at = f.resolves[j];
      if (at == SIZE_MAX || f.keys.size() < 3 || !(f.recs[at].bits & kNdLiteBytesOk)) return SIZE_MAX;
      v.neg_i = at;
      v.neg_rec = f.recs[at];
      const uint16_t old = v.neg_rec.key[0];
      const uint16_t n = uint16_t(f.keys.size() - 1);  // indices 1..n
      uint16_t pick = uint16_t(old % n + 1u);
      if (pick == old) pick = uint16_t(pick % n + 1u);
      // (a different index holding the same key would not change anything: find a different content)
      for (uint16_t t = 0; t < n && f.keys[pick] == f.keys[old]; ++t) pick = uint16_t(pick % n + 1u);
      if (f.keys[pick] == f.keys[old]) return SIZE_MAX;
      v.neg_rec.key[0] = pick;
      return at;
    }
    case kNdLiteNegFlags: {
      for (uint32_t j : f.resolves) {
        if (!(f.recs[j].bits & kNdLiteBytesOk)) continue;
        v.neg_i = j;
        v.neg_rec = f.recs[j];
        v.neg_rec.w ^= kNdR3ResolveClearDepth;
        return j;
      }
      return SIZE_MAX;
    }
    default:
      return SIZE_MAX;
  }
}

// ---- the GTA4ND counters (recorder; nd_cmd_lite.inc NdLiteLog) ---------------------------------------
enum NdLiteFb : uint32_t {
  kNdLiteFbOff = 0,  // gta4_quest_nd_lite 0 now, or the worker did not latch this frame
  kNdLiteFbCnt,      // record count != commands
  kNdLiteFbTmp,      // not the assembled counts (temporal prefilters / serial recording)
  kNdLiteFbRst,      // a restart of the frame's plan (cached backend)
  kNdLiteFbOvf,      // the worker marked the frame bad (key table / field overflow)
  kNdLiteFbPart,     // not closed (a partial frame recorded at a TextureLock)
  kNdLiteFbMis,      // the record pointers differ from the walk's commands
  kNdLiteFbDistrust, // after a self-check mismatch (150 frames)
  kNdLiteFbCount
};
inline constexpr const char* kNdLiteFbNames[kNdLiteFbCount] = {"off", "cnt", "tmp", "rst", "ovf", "part", "mis",
                                                               "distrust"};
