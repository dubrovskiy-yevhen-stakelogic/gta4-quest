// "lum-decim" (gta4_quest_lum_every N, default 1 = every frame = today): the luminance / exposure chain of the guest
// post-fx (T2 + the brightness pyramid + the adaptation pass) runs on every N-th post-fx frame only. Look class: the
// exposure lags by up to 2N - 2 frames; it is off by default. The pure decisions of the title side; std only: included
// by glue/rexglue-sdk-main/gta4-recomp/src/gta4_presentation_hooks.cpp (the routine hooks) and gta4_native_hooks.cpp
// (SubmitNativeResolve: DropResolve), both Android only, and by the host tests
// quest/deferred/tests/nd_lum_decim_tests.cpp (which also checks every address below against the generated
// gta4_recomp.15.cpp) and nd_bloom_guest_tests.cpp.
//
// WHAT IS SKIPPED on a skip frame, inside sub_822CFC00 (the post-fx routine; it issues every pass through the balanced
// helper sub_822CF300 = Lock / effect begin / quad / end / Unlock, so returning from a call leaves no device state):
//   * the 8 helper calls of rows c..l (kCallers): c851 bright pass + X852, c853, c855, c857, c859, c861, c864 (1x1)
//     and the adaptation pass 4 (c866 -> 868). The sub_822CF300 hook returns at once for them;
//   * the 3 resolves of the draw-less Lock / Unlock pairs b, e, h (T2 813 -> 849 into postfx+12, 853 -> 854 into
//     +28, 857 -> 858 into +40): SubmitNativeResolve drops a resolve whose DESTINATION is the D3D texture of one of
//     those 3 render targets (grcTexture vtable+60, as H derives the half scene) while a skip frame's routine runs on
//     this thread (t_frame). A destination match: T1 (row a, postfx+80) and every later resolve keep running.
// Kept valid: the composite reads the adapted luminance through postfx+72 (AdapLumSampler). Before pass 4 the routine
// toggles +72 between +56 / +64 and copies a float of the new target (+60 / +68: its CPU-visible value from two
// adaptations ago) into +632. On a skip frame the hook puts +72 back to the other render target (PrevAdapt: the last
// really written one) and +632 back to its entry value, so the composite binds the last 868 and the next real frame's
// toggle writes the buffer the skip did not.
// Only while gta4_quest_bloom_off is 3 and the bloom-guest plan is not kRefuse (BloomAllows): then the bloom blurs
// (the other reader of c851's X852) are never issued, so the chain's only consumer is the composite's AdapLumSampler.
// Any other bloom value: the original routine, counted refused_bloom.
//
// WHEN A FRAME IS REAL (Decide): N <= 1; the first frame after the switch / a new N (also N -> 1 -> the same N and
// bloom off != 3 -> 3: Restart); postfx+624 > 0 (the camera-cut
// countdown: the routine uploads f30 to both rate handles = instant adaptation, and decrements it); the environmental
// record index changed; a span check failed; else RealSlot: f % N == (f / 32) % N. The rotation: the renderer
// refreshes the whole eye on 1 frame in 32 (stereo_tape.cpp UpdateEyeWindows, its own counter; the title cannot align
// to it). With a fixed phase, N = 2 / 4 could never run the chain on one phase of that cycle; with the rotation every
// phase c of the 32-cycle gets a real frame once per 32 N frames (31 k = -c mod N is solvable: 31 is prime > 8).
// Gaps between real frames: N on average, at most 2N - 1 (at a 32-block boundary).
//
// THE ADAPTATION PASS (pass 4, PS_UpdateAdaptedLum of update/shaders/fxl_final/rage_postfx_e2.fxc, TU8; its Xenos
// microcode decoded with quest/tools/m30/xenos_fxc_dis.py; constants ElapsedTime c208, AdaptTime c209, AdaptedLumMin
// c210, AdaptedLumMax c211, CurLumSampler tf0, AdapLumSampler tf1, literal c255 = (1, 0, 0, 0)):
//     sge r0.x, AdaptTime, 1; setp_ne r0.x -> p0; tfetch prev = tf1, cur = tf0 at (0, 0); (!p0) jmp instant r0.w =
//     AdaptTime + AdaptTime; w = min(ElapsedTime * rsq(r0.w), 1); a = (cur - prev) * w + prev
//     out = min(max(a, AdaptedLumMin), AdaptedLumMax)          instant: out = min(max(cur, Min), Max)
// i.e. a LERP with the per-frame weight w = min(ElapsedTime / sqrt(2 AdaptTime), 1) when AdaptTime >= 1, else
// instant. The handles: postfx+644 <- rec[372] (lfs f28 at entry) and +648 <- rec[156] * the float at 0x82019670;
// rec[372] is the frame timestep (sub_822D1C20: stfs of the timer at 0x82C6C2A4 + 8, which sub_8227FE40 computes from
// mftb deltas, clamped) -> +644 = ElapsedTime, +648 = AdaptTime (a timecycle delay x a constant; the reverse would
// put AdaptTime = dt < 1 on the instant path every frame: no adaptation at all, which the game visibly has). The
// handle names themselves (strings in the encrypted xex) were not read: this mapping is inferred, see the doc.
// RATE COMPENSATION (gta4_quest_lum_comp 1, the default of that switch; 0 = 'hold': the exposure simply adapts N x
// slower): on a skip frame keep *= 1 - w_i (that frame's own ElapsedTime / AdaptTime: SkipKeep); on the next real
// frame ElapsedTime' = W sqrt(2 AdaptTime) with W = 1 - keep (1 - w_now), written into rec[372] for the call and
// restored after it (only while the slot still holds the written value, as nd_bloom_guest.h RestoreAllowed). With a
// constant current luminance this is EXACT: a_T = cur + (a_0 - cur) prod(1 - w_i) either way (host test). What the
// skip cannot know is the current luminance of the skipped frames (cur is measured on real frames only).
#pragma once

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

#include "nd_bloom_guest.h"

namespace quest_lum_decim {

inline constexpr uint32_t kMaxEvery = 8;      // gta4_quest_lum_every range 1..8
inline constexpr uint32_t kPhaseBlock = 32;   // the renderer's whole-eye cadence (1 in 32)
inline constexpr uint32_t kLineFrames = 300;  // a GTA4ND line every 300 post-fx frames while N > 1

// sub_822CF300 call sites (the return address ctx.lr) of rows c..l, in routine order.
inline constexpr uint32_t kCallers[8] = {0x822CFF54, 0x822D0010, 0x822D0118, 0x822D01D4,
                                         0x822D02DC, 0x822D0398, 0x822D0454, 0x822D05C8};
inline constexpr uint32_t kAdaptCaller = 0x822D05C8;  // pass 4 (r4 = the new +72 target)
// The draw-less device Lock (vt+60) / Unlock (vt+64, the resolve) pairs of rows b, e, h and their render targets.
inline constexpr uint32_t kLockCallers[3] = {0x822CFE1C, 0x822D003C, 0x822D0200};
inline constexpr uint32_t kUnlockCallers[3] = {0x822CFE84, 0x822D005C, 0x822D0220};
inline constexpr uint32_t kResolveTargets[3] = {12, 28, 40};  // postfx+12 (T2 849), +28 (854), +40 (858)
// postfx offsets of the adaptation ping-pong.
inline constexpr uint32_t kAdaptA = 56, kAdaptAValue = 60, kAdaptB = 64, kAdaptBValue = 68, kAdaptCurrent = 72;
inline constexpr uint32_t kCutCountdown = 624;  // lwz r11,624(r31) ; cmpwi ; ble (> 0: instant, decremented)
inline constexpr uint32_t kAdaptCpuCopy = 632;  // stfs f0,632(r31)
inline constexpr uint32_t kElapsedHandle = 644, kAdaptTimeHandle = 648;
inline constexpr uint32_t kPostFxSpan = 736;    // postfx .. postfx+732 (technique) readable / writable
// rec offsets (rec = postfx + index * 240, nd_bloom_guest.h kRecordStride).
inline constexpr uint32_t kElapsedOffset = 372;    // lfs f28,372(r29) -> handle 644 (ElapsedTime)
inline constexpr uint32_t kAdaptDelayOffset = 156; // lfs f13,156(r29) ; fmuls by the scale -> handle 648 (AdaptTime)
inline constexpr uint32_t kAdaptScaleAddress = 0x82019670;  // lis r10,-32254 ; lfs f0,-27024(r10)
inline constexpr uint32_t kRecSpanBegin = kAdaptDelayOffset, kRecSpanSize = kElapsedOffset + 4 - kAdaptDelayOffset;
inline constexpr uint32_t kTextureAccessorSlot = 60;  // grcTexture vtable+60: the D3D texture (H's half scene)

enum class Kind : uint8_t { kReal = 0, kSkip, kGuardFirst, kGuardCut, kGuardIndex, kRefuseSpan, kRefuseBloom };

inline bool Active(uint32_t bloom_mode, uint32_t every) { return every > 1 && bloom_mode == quest_bloom_guest::kMode; }
// The bloom-guest plan of the frame: kRefuse = the original routine with its blurs (they read X852): never skip.
inline bool BloomAllows(quest_bloom_guest::Action a) { return a != quest_bloom_guest::Action::kRefuse; }
inline uint32_t ClampEvery(uint32_t n) { return n < 1 ? 1 : n > kMaxEvery ? kMaxEvery : n; }
inline bool RealSlot(uint64_t f, uint32_t n) { return n <= 1 || f % n == (f / kPhaseBlock) % n; }

struct In {
  uint64_t frame = 0;     // the post-fx frame counter of the lum state
  uint32_t every = 1;     // N
  bool bloom_ok = false;  // BloomAllows(the bloom-guest plan)
  bool spans_ok = false;  // postfx / rec / scale spans mapped
  bool first = false;     // the first frame of this N
  int32_t countdown = 0;  // postfx+624
  bool index_changed = false;
};

inline Kind Decide(const In& in) {
  if (in.every <= 1) return Kind::kReal;
  if (!in.bloom_ok) return Kind::kRefuseBloom;
  if (!in.spans_ok) return Kind::kRefuseSpan;
  if (in.first) return Kind::kGuardFirst;
  if (in.countdown > 0) return Kind::kGuardCut;
  if (in.index_changed) return Kind::kGuardIndex;
  return RealSlot(in.frame, in.every) ? Kind::kReal : Kind::kSkip;
}

// The sub_822CF300 hook on a skip frame: return at once for these call sites.
inline bool SkipCall(uint32_t lr) {
  for (uint32_t c : kCallers)
    if (c == lr) return true;
  return false;
}

// Pass 4's target r4 is the new +72; the other of +56 / +64 is the last really written one (0: neither = refuse).
inline uint32_t PrevAdapt(uint32_t new_target, uint32_t a, uint32_t b) {
  if (!new_target || !a || !b || a == b) return 0;
  return new_target == a ? b : new_target == b ? a : 0;
}

// ---- the adaptation model (PS_UpdateAdaptedLum) ------------------------------------------------------------------
// The per-frame weight (double; the shader: float rsq / mul / min). AdaptTime < 1 (or NaN: sge is false) = instant.
inline double Weight(float elapsed, float adapt_time) {
  if (!(adapt_time >= 1.0f)) return 1.0;
  const double w = double(elapsed) / std::sqrt(2.0 * double(adapt_time));
  return w < 1.0 ? w : 1.0;
}
// One shader step in float, as the microcode orders it (the host model of the tests).
inline float ShaderStep(float prev, float cur, float elapsed, float adapt_time, float lo, float hi) {
  float r = cur;
  if (adapt_time >= 1.0f) {
    const float k = 1.0f / std::sqrt(adapt_time + adapt_time);
    const float w = std::fmin(elapsed * k, 1.0f);
    r = (cur - prev) * w + prev;
  }
  return std::fmin(std::fmax(r, lo), hi);
}
// A skipped frame: keep *= 1 - w (its own weight). Instant (w = 1) -> 0. Non-finite inputs leave keep unchanged.
inline double SkipKeep(double keep, float elapsed, float adapt_time) {
  const double w = Weight(elapsed, adapt_time);
  if (!std::isfinite(w) || !std::isfinite(keep)) return keep;
  const double k = keep * (1.0 - w);
  return k > 0.0 ? k : 0.0;
}
struct Comp {
  bool write = false;      // store elapsed into rec[372] for the call
  bool refused = false;    // keep < 1 but no finite compensation (counted comp_refused)
  float elapsed = 0.0f;
};
// The real frame after skipped ones (keep < 1): the ElapsedTime that makes this one step cover them all.
inline Comp Compensate(double keep, float elapsed, float adapt_time) {
  Comp c;
  c.elapsed = elapsed;
  if (!(keep < 1.0)) return c;                 // nothing skipped since the last real frame
  if (!(adapt_time >= 1.0f)) return c;          // the instant path: ElapsedTime is not read
  if (!std::isfinite(elapsed) || !std::isfinite(adapt_time) || !(keep >= 0.0) || !(elapsed >= 0.0f)) {
    c.refused = true;
    return c;
  }
  const double s = std::sqrt(2.0 * double(adapt_time));
  const double w = Weight(elapsed, adapt_time);
  const double W = 1.0 - keep * (1.0 - w);
  const double e = W >= 1.0 ? 2.0 * s : W * s;  // (W >= 1: min(., 1) = 1 with margin against float rounding)
  if (!std::isfinite(e) || e < 0.0 || e > 3.0e38) {
    c.refused = true;
    return c;
  }
  c.write = true;
  c.elapsed = float(e);
  return c;
}

// ---- one skip frame (the hooks fill it; SubmitNativeResolve reads it on the same thread) -------------------------
struct Frame {
  uint32_t drop_tex[3] = {0, 0, 0};  // the D3D textures of postfx+12 / +28 / +40 (0: not derived, never matches)
  uint32_t saved632 = 0;             // +632 at the routine's entry
  uint32_t calls_skipped = 0, resolves_dropped = 0, restore72 = 0, restore72_fail = 0;
};
// Set by the sub_822CFC00 hook only for the duration of a skip frame's routine call (the guest render thread).
inline thread_local Frame* t_frame = nullptr;

// SubmitNativeResolve: drop this resolve (its destination is one of the skip frame's 3 chain targets).
inline bool DropResolve(uint32_t destination_texture) {
  Frame* const f = t_frame;
  if (!f || !destination_texture) return false;
  for (uint32_t t : f->drop_tex) {
    if (t && t == destination_texture) {
      ++f->resolves_dropped;
      return true;
    }
  }
  return false;
}

// ---- the report window -------------------------------------------------------------------------------------------
struct Counters {
  uint64_t frames = 0, real = 0, skipped = 0, guard_first = 0, guard_cut = 0, guard_idx = 0, refused_span = 0,
           refused_bloom = 0;
  uint64_t calls_skipped = 0, resolves_dropped = 0, restore72 = 0, restore72_fail = 0, tex_fail = 0;
  uint64_t comp_frames = 0, comp_refused = 0, rate_restore_lost = 0;
};

// comp: 0 = no write, 1 = rec[372] written, 2 = refused.
inline void Account(Counters& c, Kind k, const Frame* f, bool tex_fail, int comp, bool rate_restore_lost) {
  ++c.frames;
  switch (k) {
    case Kind::kReal: ++c.real; break;
    case Kind::kSkip: ++c.skipped; break;
    case Kind::kGuardFirst: ++c.guard_first; break;
    case Kind::kGuardCut: ++c.guard_cut; break;
    case Kind::kGuardIndex: ++c.guard_idx; break;
    case Kind::kRefuseSpan: ++c.refused_span; break;
    case Kind::kRefuseBloom: ++c.refused_bloom; break;
  }
  if (f) {
    c.calls_skipped += f->calls_skipped;
    c.resolves_dropped += f->resolves_dropped;
    c.restore72 += f->restore72;
    c.restore72_fail += f->restore72_fail;
  }
  c.tex_fail += tex_fail ? 1u : 0u;
  c.comp_frames += comp == 1 ? 1u : 0u;
  c.comp_refused += comp == 2 ? 1u : 0u;
  c.rate_restore_lost += rate_restore_lost ? 1u : 0u;
}

// "lum-decim every=3 comp=1 frames=300 real=100 skipped=200 guard_first=0 guard_cut=0 guard_idx=0 refused_span=0
//  refused_bloom=0 calls_skipped=1600 resolves_dropped=600 restore72=200 restore72_fail=0 tex_fail=0 comp_frames=100
//  comp_refused=0 rate_restore_lost=0 idx=0 why=window"
inline std::string Line(const Counters& c, uint32_t every, uint32_t comp, uint32_t index, const char* why) {
  char buf[512];
  std::snprintf(buf, sizeof(buf),
                "lum-decim every=%u comp=%u frames=%llu real=%llu skipped=%llu guard_first=%llu guard_cut=%llu "
                "guard_idx=%llu refused_span=%llu refused_bloom=%llu calls_skipped=%llu resolves_dropped=%llu "
                "restore72=%llu restore72_fail=%llu tex_fail=%llu comp_frames=%llu comp_refused=%llu "
                "rate_restore_lost=%llu idx=%u why=%s",
                every, comp, (unsigned long long)c.frames, (unsigned long long)c.real,
                (unsigned long long)c.skipped, (unsigned long long)c.guard_first, (unsigned long long)c.guard_cut,
                (unsigned long long)c.guard_idx, (unsigned long long)c.refused_span,
                (unsigned long long)c.refused_bloom, (unsigned long long)c.calls_skipped,
                (unsigned long long)c.resolves_dropped, (unsigned long long)c.restore72,
                (unsigned long long)c.restore72_fail, (unsigned long long)c.tex_fail,
                (unsigned long long)c.comp_frames, (unsigned long long)c.comp_refused,
                (unsigned long long)c.rate_restore_lost, index, why);
  return buf;
}

// The persistent state (one per render thread: thread_local in the title).
struct State {
  uint64_t frame = 0;      // post-fx frames seen while N > 1
  uint32_t every_last = 1; // the N of the previous frame (a change = kGuardFirst)
  uint32_t index = 0;
  bool have_index = false;
  uint32_t index_prev = 0;  // the index before the last change (the render index is double-buffered)
  bool have_prev = false;
  double keep = 1.0;       // prod (1 - w) over the frames skipped since the last real one
  Counters c;
};

// LumBegin's per-frame state step: the frame counter, N and the first-frame rule (the N of the previous frame differs).
inline void Advance(State& L, In& in, uint32_t every) {
  in.frame = L.frame++;
  in.every = every;
  in.first = L.every_last != every;
  L.every_last = every;
}
// A new lum-decim run after frames on which the whole routine ran (N = 1, or N > 1 refused for bloom off != 3:
// LumRefusedBloom): nothing is pending (keep = 1: the frames skipped before were followed by real ones, a carried keep
// would compensate phantom frames on the next real one) and the next frame through LumBegin is kGuardFirst
// (every_last = 0 is never a valid N), whatever N it runs. N -> 1 -> the same N kept every_last = N and the old keep,
// so the resume frame was a SKIP and the next real frame over-compensated by up to 2N - 2 frames.
inline void Restart(State& L) {
  L.every_last = 0;
  L.keep = 1.0;
  L.have_index = false;
  L.have_prev = false;
}
// The record-index guard's step (LumBegin, spans ok). fix: the index is the render-buffer global
// (quest_bloom_guest::kRenderIndexGlobal), which ALTERNATES 0 / 1 every frame (double buffering). The old rule (index
// != last) fired kGuardIndex on every frame, so lum_every would never skip a frame. A change now means an index that is
// neither the last one nor the one before it (a real record switch, e.g. 0/1 -> 2); the first alternation after a
// restart still counts once (nothing to compare it with), after kGuardFirst.
inline bool IndexStep(State& L, uint32_t index) {
  const bool changed = L.have_index && index != L.index && !(L.have_prev && index == L.index_prev);
  if (L.have_index && index != L.index) {
    L.index_prev = L.index;
    L.have_prev = true;
  }
  L.index = index;
  L.have_index = true;
  return changed;
}
// The sub_822CFC00 latch (every kQueryEvery post-fx frames): true when N changed (the caller flushes the old window).
// To or from N = 1 the lum state restarts. N -> M (both > 1) keeps keep (the frames it covers were really skipped);
// the first frame of M is kGuardFirst through every_last != M. N = 1 -> 1 (the default) touches nothing.
inline bool Latch(State& L, uint32_t& lum_every, uint32_t every) {
  if (every == lum_every) return false;
  if (every <= 1 || lum_every <= 1) Restart(L);
  lum_every = every;
  return true;
}

}  // namespace quest_lum_decim
