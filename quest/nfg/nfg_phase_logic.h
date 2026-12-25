// The pure frame classifier of the Native Frame Graph. Over one frame's commands (the NdCmdLite records on the
// headset, mock sequences in the host test) it gives
//   * the roles of today's frame (NdGmFindRoles: G-buffer, P11, sun, lights, H1, X2, S2a / S2b, fog, H3) plus the
//     ones NFG needs on top: T1 (= S2b, the composite's 813 -> 823), P2 (RT0 -> 807 resolves after the G-buffer),
//     T2 (the first HDR resolve after T1, -> 849), the 1x1 luminance resolve (-> 868), P8 (rebuild handoffs);
//   * a phase per command (NfgPhase) and the passes (runs of one phase on one target: NfgPassObs);
//   * the frame verdict with a reason (pause, cutscene_target, unknown_resolve, extra_813_read, mirror, whole_eye,
//     frontbuffer_debt, phone; the last two / whole_eye are inputs from the renderer);
//   * the census counts: lazy readers of 806 / 807 / d810 / 822 / 823 / 849 / 868 / 885, depth writes and stencil
//     use on H3 / H4 / S4, RT0.a / RT2.a writers, PS families per phase;
//   * the ceiling actions of the planned bits (quest_nfg::kCeilPlanned): which command index skips its draw, which
//     command arms the tape for all of its GPU work, which command carries a role bit for the function-level guards
//     (RecordResolveConversion T1 / P2, RecordDepthResolveConversion X2, RecordDepthSurfaceHandoff P8,
//     RecordResolveClears 16 / 32), and whether each bit's pass is present in this frame (the negative control).
//
// Pure header: std + the pure deferred headers (host test quest/nfg/tests/nfg_phase_test.cpp). Included at global
// scope (tests) and inside namespace rex::graphics::gta4_native (graphics_system.cpp via quest/nfg/nfg_cvars.inc,
// after nd_cmd_lite.h); NdGm* / NdLite* names resolve in the enclosing namespace either way.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "../deferred/nd_cmd_lite.h"
#include "../deferred/nd_gmem_probe_logic.h"
#include "nfg_phase.h"

namespace quest_nfg {

inline constexpr size_t kNone = SIZE_MAX;

// One command as the classifier reads it.
struct NfgCmd {
  NdGmCmd gm;
  uint32_t cw = 0, ch = 0;  // draw / clear: colour-0 target size (0 = none); resolve: the source's size
  uint32_t dw = 0, dh = 0;  // draw / clear: depth-stencil target size (0 = none)
  bool rebuild = false;     // handoff: kRebuildSceneCoverage (the P8 shape: d810's coverage rebuild)
  bool present = false;     // the frame's present command
  bool stencil_write = false;  // draw: stencil enabled with a non-zero write mask (census; unknown from lite: false)
};

// Renderer facts of the frame that the records do not carry.
struct NfgFrameIn {
  uint32_t eye_w = 0, eye_h = 0;  // the frame's output (per-eye) extent
  bool whole_eye = false;         // Window off this frame (1 in 32): stereo_tape NdEyeWindowFrame bit 2
  bool frontbuffer_debt = false;  // the last present was refused / stale (present_stale / present_flash)
  bool phone = false;             // (not sourced in N0: always false; the reason exists for N2's fallback)
  // The frame's packed-alias (806) texture generations (the renderer's packed_alias_generations_; NdCmdLite does
  // not carry them). nullptr: unknown - lazy[806] then falls back to N0's light-family stage-5 rule.
  const uint64_t* packed_alias = nullptr;
  uint32_t packed_alias_n = 0;
  // Ceiling 131072 lampsx's contribution families (gta4_quest_n5_ceil_fam: 1 << quest_nd::NdFamily, default 0x08 =
  // ps6; 0x3E = ps4 ps5 ps6 ps9 ps14) and ceiling 262144 emis's emissive pixel shaders (kN5EmissivePs[] +
  // gta4_quest_n5_emis_ps; nullptr / 0: none -> no emis action, the latch refuses the arm). Also read by the
  // census (emis_draws_pf / emis_link_pf).
  uint32_t n5_ceil_fam = 0x08u;
  const uint64_t* emis_ps = nullptr;
  uint32_t emis_n = 0;
};

// The deferred-light VS / PS hashes the lampsx / emis rules read (quest/deferred/nd_light_families.h; copied here so
// this header needs no quest_nd namespace lookup inside graphics_system.cpp).
inline constexpr uint64_t kNfgVs1 = 0xA97B1F043F720396ull, kNfgVs2 = 0x22F0AB2B742F2053ull,
                          kNfgVs3 = 0x636FBE61D31C549Aull, kNfgVs4 = 0xA586C206814EC4AEull,
                          kNfgVs5 = 0x09F5443E94B30486ull, kNfgVs6 = 0x0872615BD9E7930Dull;
// The NdFamily index of a light-family PS (1 ps4, 2 ps5, 3 ps6, 4 ps9, 5 ps14; quest_nd::NdFamily), 0xFF otherwise.
inline uint8_t NfgLightFamilyIndex(uint64_t ps) {
  switch (ps) {
    case kNdGmPs4: return 1;
    case kNdGmPs5: return 2;
    case kNdGmPs6: return 3;
    case kNdGmPs9: return 4;
    case kNdGmPs14: return 5;
    default: return 0xFF;
  }
}
// ceiling 131072 lampsx: a contribution L can take (light family in `fam_mask`, VS vs3).
inline bool NfgLampsXContribution(const NdGmCmd& c, uint32_t fam_mask) {
  const uint8_t f = NfgLightFamilyIndex(c.ps);
  return c.kind == NdGmKind::kDraw && f != 0xFF && (fam_mask >> f & 1u) && c.vs == kNfgVs3;
}
// ... and its mark: the PS-less draw directly before it (phase markers skipped), VS vs1 / vs4.
inline bool NfgLampsXMark(const NdGmCmd& c) {
  return c.kind == NdGmKind::kDraw && c.ps == 0 && (c.vs == kNfgVs1 || c.vs == kNfgVs4);
}
inline bool NfgIsEmissive(uint64_t ps, const uint64_t* list, uint32_t n) {
  if (!ps || !list) return false;
  for (uint32_t i = 0; i < n; ++i)
    if (list[i] == ps) return true;
  return false;
}

enum NfgActKind : uint8_t {
  kActSkipDraw = 1,  // the record loop does not record this draw (both eyes: never taped)
  kActArmCmd = 2,    // the tape drops every scope / transfer this command records (barriers stay)
  kActRole = 3,      // the command carries the role bit: function-level guards inside it engage
};
struct NfgAction {
  uint32_t index = 0;
  uint32_t bit = 0;  // (N5: 32 bits wide - ceiling bits 16..19)
  uint8_t kind = 0;
  uint64_t ps = 0;  // kActSkipDraw: the draw's pixel shader (the GTA4NFG skip_ps list, run_validate --expect-ps)
};

// The whole-command arm's order in the record loop (graphics_system.cpp + nfg_ceiling.inc call it in this order,
// quest/nfg/tests checks it with a fake tape):
//   command k's NFG hook (after k's loop-top hooks): Choose(bits); the caller ends the open scope UNARMED (its
//     flushes - pending clear, A-full merged run - belong to the work before k), then Arm() arms the tape;
//   command k+1's FIRST statement (before every loop-top hook): armed != 0 -> the caller ends the open scope STILL
//     ARMED (it is k's own), then Disarm(); every hook of k+1 records unarmed;
//   after the loop: the loop end ended the last scope (armed), then Disarm().
struct NfgCmdArm {
  uint32_t& armed;    // the tape is armed for the whole current command with these bits (0: not)
  uint32_t& pending;  // chosen at the NFG hook, armed after the open scope ended
  void Choose(uint32_t bits) { pending = bits; }
  uint32_t Arm() {
    armed = pending;
    pending = 0;
    return armed;
  }
  uint32_t Disarm() {
    const uint32_t b = armed;
    armed = pending = 0;
    return b;
  }
};

struct NfgFramePlan {
  NdGmRoles roles{};
  size_t t1 = kNone, t2 = kNone, lum = kNone;
  uint64_t g807 = 0, g823b = 0, g849 = 0, g868 = 0;
  std::vector<uint8_t> phase;     // per command
  std::vector<NfgPassObs> passes;
  std::vector<NfgAction> actions;  // command order, every planned bit (the caller filters by its latched bits)
  uint32_t reasons = 0;            // bit r: reason r holds
  uint8_t verdict = kRsOk;         // the first reason by priority (kRsOk: the frame is NFG-eligible)
  uint32_t present_bits = 0;       // bit i: ceiling bit i's pass exists in this frame
  uint32_t lazy[kLzCount] = {};
  uint32_t phase_draws[kPhCount] = {};
  uint32_t contract_miss = 0;      // passes whose shape breaks their NfgContract
  // d810 depth writes after X2 in any phase (N2: was "Forward-phase depth writes"; N2-X2's census gate)
  uint32_t h_depth_writes = 0;
  // ---- N2 step 0e census ----
  bool x2_clean = false;             // X2 exists and nothing writes d810's depth after it (N2-X2 copy-on-write gate)
  // after X2, the non-draw d810 writes that also break copy-on-write: clears attaching d810's depth,
  // resolve-clears of d810, handoffs into d810 (conservative: any such command counts)
  uint32_t d810_nondraw_after_x2 = 0;
  uint32_t gdepth_after_fwd = 0;     // draws sampling 805 (G's depth resolve) after the first d810 depth write
  uint32_t p2_tag_other = 0;         // post-G resolves of RT0 by NdGmKey::Same that are not SameHandle (not P2)
  uint32_t p2only_other = 0;         // P1P2-role resolves of RT0 NOT into 807 (768-like): p2only leaves them
  uint64_t g805 = 0;                 // the generation of G's depth resolve after the G-buffer (805)
  uint32_t h_stencil = 0;          // Light + Forward draws with the stencil test on (masks / refs: GS census)
  uint32_t rt0a_writers = 0, rt2a_writers = 0;  // draws writing RT0.a / RT2.a (G-buffer and GbPost)
  uint32_t unknown_resolves = 0, extra_813 = 0, mirror_draws = 0;
  uint32_t lampsx_contribs = 0, lampsx_marks = 0;  // the ceiling-131072 set (paired contributions, their marks)
  uint32_t lampsx_unpaired = 0;  // qualifying contributions WITHOUT an adjacent vs1 / vs4 mark: kept
  uint32_t emis_draws = 0, emis_refused = 0;       // emissive-list draws skipped by 262144 / refused (depth / stencil / 805)
  uint32_t sun_draws = 0;                          // Light-phase sun-family draws (524288's role)
  uint64_t phase_hash = 0;          // FNV-1a over the pass sequence (phase, colour-0 size class)
  std::array<uint32_t, 16> fam{};   // Light-phase PS families: index NdGmFam (sun / light / p11 / ps41 / mark / other)
};

inline bool Near(uint32_t v, uint32_t target) { return target && v + 1 >= target && v <= target + 1; }
// T3's blur targets: eye/4, eye/8, eye/16 in both dimensions (+-1: odd extents round either way).
inline bool IsT3Size(uint32_t w, uint32_t h, uint32_t eye_w, uint32_t eye_h) {
  if (!eye_w || !eye_h || !w || !h) return false;
  for (uint32_t d : {4u, 8u, 16u})
    if (Near(w, eye_w / d) && Near(h, eye_h / d)) return true;
  return false;
}
inline bool IsAtlasSize(uint32_t w, uint32_t h) { return w >= 1024 && w == h; }

template <typename Access>
struct NfgGmView {
  const Access* a;
  size_t size() const { return a->size(); }
  NdGmCmd at(size_t i) const { return a->at(i).gm; }
};

// Pre-scene phase of a draw / clear (before the G-buffer): shadows, water texture, reflections. An eye-size target
// there is the G-buffer's own clear (EMPTY G-buffer) when the frame has a G-buffer, else a HUD / menu draw (pause).
inline uint8_t PreScenePhase(const NfgCmd& c, uint32_t eye_w, uint32_t eye_h, bool gb) {
  const bool colour = (c.gm.color_used & 0xFu) != 0 && c.cw;
  const bool depth = c.gm.depth_used && c.dw;
  const bool eye = eye_w && ((colour && c.cw == eye_w && c.ch == eye_h) ||
                             (!colour && depth && c.dw == eye_w && c.dh == eye_h));
  if (eye) return gb ? kPhGBuffer : kPhHud;
  if (!colour) {
    if (!depth) return kPhUnknown;
    return IsAtlasSize(c.dw, c.dh) ? kPhShadowSun : kPhShadowLamp;
  }
  if (IsAtlasSize(c.cw, c.ch)) return kPhShadowSun;  // smartblit -> c14 (R32F 1280^2)
  if (c.cw * 9 == c.ch * 16) return kPhReflWater;     // 320 x 180 (16:9)
  if (c.cw == c.ch && c.cw <= 512) return depth ? kPhReflEnv : kPhWaterTex;
  return kPhReflMirror;
}

template <typename Access>
NfgFramePlan Classify(const Access& a, const NfgFrameIn& in) {
  NfgFramePlan p;
  const size_t n = a.size();
  p.phase.assign(n, kPhUnknown);
  const NfgGmView<Access> gv{&a};
  p.roles = NdGmFindRoles(gv);
  const NdGmRoles& r = p.roles;
  const bool gb = r.gbuf_first != kNdGmNone;
  // ---- the extra roles: T1 (= S2b), T2, the 1x1 luminance resolve, P2 destinations.
  p.t1 = r.s2b != kNdGmNone ? r.s2b : kNone;
  if (p.t1 != kNone) p.g823b = a.at(p.t1).gm.destination;
  if (r.hdr.Valid()) {
    const size_t from = p.t1 != kNone ? p.t1 + 1 : (r.s2a != kNdGmNone ? r.s2a + 1 : n);
    for (size_t i = from; i < n; ++i) {
      const NfgCmd& c = a.at(i);
      if (c.gm.ColourResolve() && c.gm.source.Same(r.hdr)) {
        p.t2 = i;
        p.g849 = c.gm.destination;
        break;
      }
    }
  }
  // ---- phases.
  const size_t post_from = r.fog != kNdGmNone ? r.fog + 1 : (r.s2a != kNdGmNone ? r.s2a + 1 : kNone);
  size_t post_chain = kNone, composite = kNone;
  if (post_from != kNone) {
    for (size_t i = post_from; i < n; ++i) {
      const NfgCmd& c = a.at(i);
      const bool small_colour = (c.gm.IsDraw() || c.gm.kind == NdGmKind::kClear) && c.cw && c.cw < in.eye_w;
      if (small_colour || (c.gm.ColourResolve() && i == p.t1)) {
        post_chain = i;
        break;
      }
    }
    if (post_chain != kNone)
      for (size_t i = post_chain; i < n; ++i) {
        const NfgCmd& c = a.at(i);
        if (c.gm.IsDraw() && c.cw == in.eye_w && c.ch == in.eye_h && in.eye_w) {
          composite = i;
          break;
        }
      }
  }
  uint8_t prev = kPhUnknown;
  for (size_t i = 0; i < n; ++i) {
    const NfgCmd& c = a.at(i);
    uint8_t ph = prev;
    const bool dc = c.gm.IsDraw() || c.gm.kind == NdGmKind::kClear;
    if (c.present) {
      ph = kPhPresent;
    } else if (!gb || i < r.gbuf_first) {
      if (dc) ph = PreScenePhase(c, in.eye_w, in.eye_h, gb);
      else if (c.gm.kind == NdGmKind::kResolve) ph = IsAtlasSize(c.cw, c.ch) ? kPhShadowSun : prev;
    } else if (i <= r.gbuf_last) {
      ph = kPhGBuffer;
    } else if (r.h_start == kNdGmNone || i < r.h_start) {
      ph = kPhGbPost;
    } else if (r.s2a == kNdGmNone || i < r.s2a) {
      ph = kPhLight;
      if (i == r.fog) ph = kPhFog;
    } else if (i == r.fog) {
      ph = kPhFog;
    } else if (post_chain == kNone || i < post_chain) {
      ph = (r.fog != kNdGmNone && i > r.fog) ? kPhForward : kPhLight;
    } else if (composite == kNone || i < composite) {
      ph = kPhPostChain;
    } else if (i == composite) {
      ph = kPhComposite;
    } else {
      ph = kPhHud;
    }
    p.phase[i] = ph;
    prev = ph;
    if (c.gm.IsDraw()) ++p.phase_draws[ph];
  }
  // ---- passes (runs of one phase on one colour-0 / depth target).
  for (size_t i = 0; i < n; ++i) {
    const NfgCmd& c = a.at(i);
    const bool dc = c.gm.IsDraw() || c.gm.kind == NdGmKind::kClear;
    const uint32_t c0 = (c.gm.color_used & 1u) ? c.gm.color[0].handle : 0u;
    const uint32_t d0 = c.gm.depth_used ? c.gm.depth.handle : 0u;
    NfgPassObs* o = p.passes.empty() ? nullptr : &p.passes.back();
    const bool same = o && o->phase == p.phase[i] && (!dc || (o->target_ids[0] == c0 && o->target_ids[3] == d0));
    if (!same) {
      NfgPassObs nw;
      nw.phase = p.phase[i];
      nw.first = uint32_t(i);
      if (dc) {
        for (uint32_t k = 0; k < 3; ++k)
          nw.target_ids[k] = (c.gm.color_used >> k & 1u) ? c.gm.color[k].handle : 0u;
        nw.target_ids[3] = d0;
        nw.w = c.cw ? c.cw : c.dw;
        nw.h = c.cw ? c.ch : c.dh;
      }
      p.passes.push_back(nw);
      o = &p.passes.back();
    }
    o->last = uint32_t(i);
    if (c.gm.IsDraw()) ++o->draws;
    else if (c.gm.kind == NdGmKind::kResolve) ++o->resolves;
    else if (c.gm.kind == NdGmKind::kClear) ++o->clears;
  }
  uint64_t h = 1469598103934665603ull;
  for (const NfgPassObs& o : p.passes) {
    if (!o.draws && !o.clears) continue;
    const uint8_t sz = SizeClass(o.w, o.h, in.eye_w, in.eye_h);
    for (uint8_t b : {o.phase, sz}) {
      h ^= b;
      h *= 1099511628211ull;
    }
    uint8_t colours = 0;
    for (uint32_t k = 0; k < 3; ++k) colours += o.target_ids[k] ? 1 : 0;
    if (!ContractHolds(o, in.eye_w, in.eye_h, colours, o.target_ids[3] != 0)) ++p.contract_miss;
  }
  p.phase_hash = h;
  // ---- the census counts and the ceiling actions.
  const uint32_t eye_w = in.eye_w, eye_h = in.eye_h;
  // 805 (G's depth resolve after the G-buffer) and the first d810 depth write (water / H3 / S4).
  size_t first_d810_write = kNone;
  if (gb) {
    for (size_t i = r.gbuf_last + 1; i < n && !p.g805; ++i) {
      const NfgCmd& c = a.at(i);
      if (c.gm.DepthResolve() && c.gm.source.Same(r.g)) p.g805 = c.gm.destination;
    }
    if (r.d810.Valid())
      for (size_t i = r.gbuf_last + 1; i < n; ++i) {
        const NfgCmd& c = a.at(i);
        if (c.gm.IsDraw() && c.gm.depth_write && c.gm.AttachesDepth(r.d810)) {
          first_d810_write = i;
          break;
        }
      }
  }
  // A packed-alias generation of the frame at any stage of any draw (ps7 / ps10 are kNdGmFamOther, ps9 reads stage
  // 4: N0's light-family stage-5 rule undercounted).
  const auto reads_806 = [&](const NfgCmd& c) {
    if (!in.packed_alias) return false;
    for (uint32_t k = 0; k < in.packed_alias_n; ++k)
      if (c.gm.SampleMask(in.packed_alias[k])) return true;
    return false;
  };
  // N5 step 0 (ceiling 131072 lampsx): the Light-phase contributions L can take and the mark directly before each
  // (phase markers skipped; the mark must be in the Light phase too). Indexed by command. Only PAIRED contributions are
  // skipped: a contribution without its vs1 / vs4 mark directly before it (a resolve / clear between, another
  // contribution before it) is kept, so the arm never leaves a live mark whose stencil bits the skipped contribution
  // would have cleared (the stencil-residue collateral); counted lampsx_unpaired.
  std::vector<uint8_t> lampsx(n, 0);
  for (size_t i = 0; i < n; ++i) {
    const NfgCmd& c = a.at(i);
    if (p.phase[i] != kPhLight || !NfgLampsXContribution(c.gm, in.n5_ceil_fam)) continue;
    size_t mark = SIZE_MAX;
    for (size_t j = i; j-- > 0;) {
      const NfgCmd& m = a.at(j);
      if (m.gm.kind == NdGmKind::kMarker) continue;
      if (p.phase[j] == kPhLight && NfgLampsXMark(m.gm) && !lampsx[j]) mark = j;
      break;
    }
    if (mark == SIZE_MAX) {
      ++p.lampsx_unpaired;
      continue;
    }
    lampsx[i] = lampsx[mark] = 1;
    ++p.lampsx_contribs;
    ++p.lampsx_marks;
  }
  for (size_t i = 0; i < n; ++i) {
    const NfgCmd& c = a.at(i);
    const uint8_t ph = p.phase[i];
    const uint32_t idx = uint32_t(i);
    const NdGmFam fam = c.gm.IsDraw() ? NdGmFamilyOf(c.gm.ps) : kNdGmFamOther;
    if (c.gm.IsDraw()) {
      // lazy readers
      if (in.packed_alias ? reads_806(c)
                          : (ph == kPhLight || ph == kPhGbPost) && (fam == kNdGmFamSun || fam == kNdGmFamLight) &&
                                (c.gm.used_texture_mask >> 5 & 1u))
        ++p.lazy[kLz806];
      if (r.d810.Valid() && c.gm.AttachesDepth(r.d810)) ++p.lazy[kLzD810];
      if (r.g822 && c.gm.SampleMask(r.g822)) ++p.lazy[kLz822];
      if ((r.g823 && c.gm.SampleMask(r.g823)) || (p.g823b && c.gm.SampleMask(p.g823b))) ++p.lazy[kLz823];
      if (p.g849 && c.gm.SampleMask(p.g849)) ++p.lazy[kLz849];
      if (ph == kPhLight) ++p.fam[fam < 16 ? fam : 0];
      if (r.x2 != kNdGmNone && i > r.x2 && c.gm.depth_write && c.gm.AttachesDepth(r.d810)) ++p.h_depth_writes;
      // (h_depth_writes: draws only, after X2 in any phase - N2; before it, Forward-phase writes)
      if (first_d810_write != kNone && i > first_d810_write && p.g805 && c.gm.SampleMask(p.g805))
        ++p.gdepth_after_fwd;
      if ((ph == kPhLight || ph == kPhForward) && c.gm.stencil) ++p.h_stencil;
      if (ph == kPhGBuffer || ph == kPhGbPost) {
        for (uint32_t k = 0; k < 4; ++k) {
          if (!(c.gm.color_used >> k & 1u) || !(c.gm.write_mask >> (k * 4 + 3) & 1u)) continue;
          if (c.gm.color[k].Same(r.rt[0])) ++p.rt0a_writers;
          if (c.gm.color[k].Same(r.rt[2])) ++p.rt2a_writers;
        }
      }
      if (ph == kPhReflMirror) ++p.mirror_draws;
      if (ph == kPhHud && ((p.g823b && c.gm.SampleMask(p.g823b)) || (r.g823 && c.gm.SampleMask(r.g823)) ||
                           (p.g849 && c.gm.SampleMask(p.g849))))
        ++p.extra_813;
      // ---- draw skips
      if (ph == kPhLight && fam == kNdGmFamSun) {
        p.actions.push_back({idx, uint32_t(kCeilL2), kActSkipDraw, c.gm.ps});
        // N5 step 0 ceiling 524288 sunx2: the same sun draw carries the role (its vkCmdDraw* issued twice). With 256
        // latched too, ActionsFor merges them and the skip wins.
        p.actions.push_back({idx, uint32_t(kCeilSunX2), kActRole, 0});
        p.present_bits |= kCeilL2 | kCeilSunX2;
        ++p.sun_draws;
      } else if (ph == kPhLight && (fam == kNdGmFamLight || fam == kNdGmFamMark)) {
        // (N5: 131072 lampsx skips the subset L can take - one action, both bits)
        const uint32_t bits = kCeilLamps | (lampsx[i] ? kCeilLampsX : 0u);
        p.actions.push_back({idx, bits, kActSkipDraw, c.gm.ps});
        p.present_bits |= bits;
      } else if (ph == kPhLight && NfgIsEmissive(c.gm.ps, in.emis_ps, in.emis_n)) {
        // N5 step 0 ceiling 262144 emis: admitted only without depth writes, without the stencil test (the lite
        // records carry "stencil on", not its write mask: conservative) and not sampling 805
        if (!c.gm.depth_write && !c.gm.stencil && !(p.g805 && c.gm.SampleMask(p.g805))) {
          p.actions.push_back({idx, uint32_t(kCeilEmis), kActSkipDraw, c.gm.ps});
          p.present_bits |= kCeilEmis;
          ++p.emis_draws;
        } else {
          ++p.emis_refused;
        }
      } else if (ph == kPhFog) {
        p.actions.push_back({idx, uint32_t(kCeilFog), kActSkipDraw, c.gm.ps});
        p.present_bits |= kCeilFog;
      } else if (ph == kPhPostChain && IsT3Size(c.cw, c.ch, eye_w, eye_h)) {
        p.actions.push_back({idx, uint32_t(kCeilT3Blur), kActSkipDraw, c.gm.ps});
        p.present_bits |= kCeilT3Blur;
      } else if (ph == kPhShadowSun && c.cw && IsAtlasSize(c.cw, c.ch)) {
        // the smartblit (N3's narrow ceiling 2048 skips it too)
        p.actions.push_back({idx, uint32_t(kCeilAtlasTail | kCeilAtlasCore), kActSkipDraw, c.gm.ps});
        p.present_bits |= kCeilAtlasTail | kCeilAtlasCore;
      } else if (ph == kPhShadowSun && !c.cw) {
        p.present_bits |= kCeilAtlasNullFs;  // casters (bit 1024 is pipeline-level, no action)
      }
    } else if (c.gm.kind == NdGmKind::kClear) {
      if (ph == kPhShadowSun || (IsAtlasSize(c.dw, c.dh) && !c.cw)) {
        p.actions.push_back({idx, uint32_t(kCeilAtlasTail), kActArmCmd});
        p.present_bits |= kCeilAtlasTail;
      } else if (gb && eye_w && ((c.cw == eye_w && c.ch == eye_h) || (!c.cw && c.dw == eye_w && c.dh == eye_h))) {
        // 16 = post-G clears only (the G-buffer no longer depth-tests against stale depth on arm 16); the EMPTY
        // G-buffer clears at / before the G-buffer are 32768 (pregclr: contaminated on purpose)
        const uint32_t bit = uint32_t(i > r.gbuf_last ? kCeilP13 : kCeilPreGClear);
        p.actions.push_back({idx, bit, kActArmCmd});
        p.present_bits |= bit;
      }
    } else if (c.gm.kind == NdGmKind::kResolve) {
      const bool atlas = IsAtlasSize(c.cw, c.ch);
      if (atlas && (!gb || i < r.gbuf_first)) {
        // 0 -> 13, 14 -> 15 (+ their clears). N3's 2048 arms the resolves too (a resolve's own clear flag goes with
        // it: the flow form's R0 clear; the headset's separate kClear of d0 is a clear command and stays)
        p.actions.push_back({idx, uint32_t(kCeilAtlasTail | kCeilAtlasCore), kActArmCmd});
        p.present_bits |= kCeilAtlasTail | kCeilAtlasCore;
        continue;
      }
      uint32_t role = 0;
#if defined(M56_MUTANT) && M56_MUTANT == 15
      if (i == p.t1) role |= uint32_t(kCeilT1 | kCeilP2Only);
#else
      if (i == p.t1) role |= uint32_t(kCeilT1);
#endif
      if (gb && i > r.gbuf_last && (r.h_start == kNdGmNone || i < r.h_start) && c.gm.ColourResolve() &&
          c.gm.source.Same(r.rt[0])) {
        // P2 by handle (Same also matches by EDRAM address: an S12-address alias is not P2)
        if (c.gm.source.SameHandle(r.rt[0])) {
          role |= uint32_t(kCeilP1P2);
          if (!p.g807) p.g807 = c.gm.destination;
          // (1048576 = P2 alone - the resolve INTO 807, the first one's destination; another colour resolve of RT0
          // here, 768 (RT0 -> T) when its swap is refused, keeps p1p2's role only)
#if defined(M56_MUTANT) && M56_MUTANT == 16
          role |= uint32_t(kCeilP2Only);
#else
          if (c.gm.destination == p.g807) role |= uint32_t(kCeilP2Only);
          else ++p.p2only_other;
#endif
        } else {
          ++p.p2_tag_other;
        }
      }
      if (i == r.x2) role |= uint32_t(kCeilP8X2);
      // Eye-size resolve-clears after the G-buffer -> 16, at / before it -> 32768 (pregclr)
      if (c.gm.ResolveClears() && gb && eye_w && c.cw == eye_w && c.ch == eye_h)
        role |= uint32_t(i > r.gbuf_last ? kCeilP13 : kCeilPreGClear);
      if (c.cw == 1 && c.ch == 1 && ph == kPhPostChain) {
        p.lum = i;
        p.g868 = c.gm.destination;
      }
      // unknown resolve: an eye-size source in the eye zone that is none of today's roles
      if (gb && i > r.gbuf_last && eye_w && c.cw == eye_w && c.ch == eye_h && !c.gm.source.Same(r.rt[0]) &&
          !c.gm.source.Same(r.rt[1]) && !c.gm.source.Same(r.rt[2]) && !c.gm.source.Same(r.g) &&
          !c.gm.source.Same(r.hdr) && !c.gm.source.Same(r.d810) && !c.gm.source.Same(r.s12))
        ++p.unknown_resolves;
      if (role) {
        p.actions.push_back({idx, role, kActRole});
        p.present_bits |= role;
      }
    } else if (c.gm.kind == NdGmKind::kHandoff && c.rebuild) {
      p.actions.push_back({idx, uint32_t(kCeilP8X2), kActRole});
      p.present_bits |= kCeilP8X2;
    }
    if (c.present) p.present_bits |= kCeilT7Xr1;
  }
  // lazy readers of 807 / 868 / 885 (their generations are known only after the walk above)
  for (size_t i = 0; i < n; ++i) {
    const NfgCmd& c = a.at(i);
    if (!c.gm.IsDraw()) {
      if (c.present) ++p.lazy[kLz885];  // T7 (the frame's only reader of 885 is XR-1, outside the frame)
      continue;
    }
    if (p.g807 && c.gm.SampleMask(p.g807)) ++p.lazy[kLz807];
    if (p.g868 && c.gm.SampleMask(p.g868)) ++p.lazy[kLz868];
  }
  // X2 copy-on-write could defer the copy to the frame end (no d810 depth write after X2: no depth- writing draw,
  // and - no clear / resolve-clear / handoff into d810 either).
  if (r.x2 != kNdGmNone && r.d810.Valid())
    for (size_t i = r.x2 + 1; i < n; ++i) {
      const NfgCmd& c = a.at(i);
      if ((c.gm.kind == NdGmKind::kClear && c.gm.AttachesDepth(r.d810)) ||
          (c.gm.kind == NdGmKind::kResolve && c.gm.ResolveClears() && c.gm.source.Same(r.d810)) ||
          (c.gm.kind == NdGmKind::kHandoff && c.gm.handoff_destination.Same(r.d810)))
        ++p.d810_nondraw_after_x2;
    }
  p.x2_clean = r.x2 != kNdGmNone && p.h_depth_writes == 0 && p.d810_nondraw_after_x2 == 0;
  // ---- the verdict.
  // (pause / map / menu: no G-buffer, but the frame draws or presents something; the present may not be one of the
  // frame's records - RecordPresent runs after the walk - so any draw counts too)
  bool any_present = false;
  for (size_t i = 0; i < n; ++i) any_present |= a.at(i).present || a.at(i).gm.IsDraw();
  auto set = [&p](uint8_t rs) { p.reasons |= 1u << rs; };
  if (!gb && any_present) set(kRsPause);
  if (gb && eye_w) {
    const NfgCmd& g0 = a.at(r.gbuf_first);
    if (g0.cw && (g0.cw != eye_w || g0.ch != eye_h)) set(kRsCutsceneTarget);
  }
  if (p.unknown_resolves) set(kRsUnknownResolve);
  if (p.extra_813) set(kRsExtra813Read);
  if (in.frontbuffer_debt) set(kRsFrontbufferDebt);
  if (p.mirror_draws) set(kRsMirror);
  if (in.phone) set(kRsPhone);
  if (in.whole_eye) set(kRsWholeEye);
  // priority: the order of the enum (cutscene first, whole_eye last: a whole-eye frame goes through NFG from N2 on)
  p.verdict = kRsOk;
  for (uint8_t rs = 1; rs < kRsCount; ++rs)
    if (p.reasons >> rs & 1u) {
      p.verdict = rs;
      break;
    }
  return p;
}

// ---- the NdCmdLite access (graphics_system.cpp; the host test builds frames with it too) ----------------------
struct NfgLiteAccess {
  const NdLiteView* v = nullptr;
  uint32_t present_type = UINT32_MAX;  // the raw CommandType of kPresent
  size_t size() const { return v->size(); }
  NfgCmd at(size_t i) const {
    NfgCmd c;
    c.gm = NdLiteUnpackGm(*v, i);
    const NdCmdLite& rec = v->Rec(i);
    c.present = rec.type == present_type;
    switch (c.gm.kind) {
      case NdGmKind::kDraw:
      case NdGmKind::kClear:
        if (!(rec.bits & kNdLiteHasPs)) break;
        if ((c.gm.color_used & 1u) && rec.key[1]) {
          c.cw = v->Key(rec.key[1]).width;
          c.ch = v->Key(rec.key[1]).height;
        }
        if (c.gm.depth_used && rec.key[0]) {
          c.dw = v->Key(rec.key[0]).width;
          c.dh = v->Key(rec.key[0]).height;
        }
        break;
      case NdGmKind::kResolve:
        if ((rec.bits & kNdLiteBytesOk) && rec.key[0]) {
          c.cw = v->Key(rec.key[0]).width;
          c.ch = v->Key(rec.key[0]).height;
        }
        break;
      case NdGmKind::kHandoff:
        c.rebuild = (rec.bits & kNdLiteRebuild) != 0;
        break;
      default:
        break;
    }
    return c;
  }
};

// A vector of commands (host test, census replays).
struct NfgVecAccess {
  const std::vector<NfgCmd>* v = nullptr;
  size_t size() const { return v->size(); }
  const NfgCmd& at(size_t i) const { return (*v)[i]; }
};

// N3 ceiling 4096 ("blur"): the bloom chain's B1 / B2 draws are skipped and X1 / X2 armed whole. The roles come from
// nd_bloom_off_logic.h NdBloomFindRoles over the same records (the caller, nfg_ceiling.inc NfgPlanFrame, runs it only
// while bit 4096 is latched); kNone = not found (the pass is then absent: present stays 0, the negative control).
// ps_b1 / ps_b2: the draws' pixel shaders (skip_ps).
inline void AddBlurActions(NfgFramePlan& p, size_t b1, size_t x1, size_t b2, size_t x2, uint64_t ps_b1, uint64_t ps_b2) {
  if (b1 == kNone || x1 == kNone || b2 == kNone || x2 == kNone) return;
  const NfgAction add[4] = {{uint32_t(b1), uint32_t(kCeilBlur), kActSkipDraw, ps_b1},
                            {uint32_t(x1), uint32_t(kCeilBlur), kActArmCmd, 0},
                            {uint32_t(b2), uint32_t(kCeilBlur), kActSkipDraw, ps_b2},
                            {uint32_t(x2), uint32_t(kCeilBlur), kActArmCmd, 0}};
  for (const NfgAction& a : add) {
    auto it = std::lower_bound(p.actions.begin(), p.actions.end(), a.index,
                               [](const NfgAction& x, uint32_t idx) { return x.index < idx; });
    // (an index may carry several actions of different bits: ActionsFor merges equal indices, a draw skip wins)
    while (it != p.actions.end() && it->index == a.index) ++it;
    p.actions.insert(it, a);
  }
  p.present_bits |= kCeilBlur;
}

// The plan's actions of the latched bits, in command order (the record loop walks it with one cursor).
inline std::vector<NfgAction> ActionsFor(const NfgFramePlan& p, uint32_t bits) {
  std::vector<NfgAction> out;
  for (const NfgAction& x : p.actions) {
    const uint32_t b = x.bit & bits;
    if (!b) continue;
    NfgAction y = x;
    y.bit = b;
    if (!out.empty() && out.back().index == y.index) {
      out.back().bit |= y.bit;
      out.back().kind = std::min(out.back().kind, y.kind);  // a draw skip wins over an arm / role
      if (y.ps) out.back().ps = y.ps;
    } else {
      out.push_back(y);
    }
  }
  return out;
}

}  // namespace quest_nfg
