// INTERIOR REFLECTION REUSE.
//
// What: in the cabaret show cutscenes (show_1..8, Perestroika, script ambcabaret) and other interiors the recorder thread
// is the limit (~7100 captured commands / frame, rec ~40 ms, game frame ~50 ms). ~6400 of them are draws of render phase
// 20 (CRenderPhaseInteriorReflection, builder sub_82522FE0, content +32 sub_82522A38 -> sub_821FC870(list, 4893, 8))
// into REFLECTION_MAP_COLOUR / REFLECTION_MAP_DEPTH (256x256, the environment reflection family). Phase 19
// (CRenderPhaseReflection, builder sub_82522DB8) draws into the SAME target and is already not built on 3 frames in 4
// (gta4_quest_phase_skip_build + gta4_native_environment_reflection_interval 4). Phase 20 was built every frame.
//
// Today on such a kept frame the recorder already drops every draw / clear / resolve aimed at REFLECTION_MAP
// (graphics_system.cpp skip_environment_reflection: the target, not the phase, decides), so phase 20's work on a kept
// frame never reaches the GPU image: the title builds it, the render thread captures it, the recorder walks and drops it.
// The lever: do not build phase 20's list on the frames where phase 19's list was not built (the same build frame).
// Same GPU stream as today (the dropped commands are no longer made); only CPU work leaves.
//
// ON adds (OFF: none of it, today exactly):
//  * a fresh refresh (phase 19 built, so phase 20 too) when the interior reflection starts (gate byte 0x830329B2
//    0 -> 1: the camera's room changed / the interior pass switched on), when phase 20's object changes, or (while the
//    interior pass is on) when the camera jumps more than kCutMeters between two phase-19 build frames (a cutscene
//    cut): no stale map after a cut;
//  * a fault latch (Judge, once per 5 s window): (a) a phase 20 list executing on a kept environment frame (it must not
//    exist while ON) more than kFaultLimit times, or (b) phase 20 reuses that no kept present absorbed: the reuse
//    counter (+1 per reused phase 20, -1 per kept present) stays above kFaultLimit (the pipeline depth) for the whole
//    window. (a) = the pairing failed (e.g. phase 20 built before phase 19); (b) = phase 20 was reused in a build frame
//    whose present was not kept (a stale token, a present / skip misalignment, a replayed phase 19 list), i.e. the
//    map was shown without the interior part. Either one switches the lever off until the cvar goes OFF and ON again.
//
// The row is ON by default.
// Std only: host tests quest/cab256/tests (bash quest/cab256/tests/run_cab256_tests.sh, with mutants).
#pragma once

#include <cmath>
#include <cstdint>

namespace quest_cab256 {

// ---- the VR menu row (quest_menu.cpp, GRAPHICS right after CAR REFLECTION) --------------------------------------------
constexpr const char* kRowKey = "interior_refl";
constexpr int kRowDefault = 1;  // ON: the cheaper form
constexpr const char* kCvar = "gta4_quest_interior_refl_reuse";
inline const char* RowCvarValue(int row) { return row == 1 ? "1" : "0"; }

// ---- the guest facts (generated/gta4_recomp.37.cpp) ----------------------------------------------------------------------
constexpr uint32_t kPhaseId = 20;                 // the id getter at vtable +36 of phase 20's object
constexpr uint32_t kInteriorGate = 0x830329B2u;   // byte: sub_825223A0 sets it, sub_82522FE0 returns at once on 0
constexpr uint32_t kViewport = 176;               // the phase's viewport (QuestLoadUnionFrustum: phase + 176)
constexpr uint32_t kViewportCamera = 0x70;        // its camera position (QuestLoadUnionFrustum: viewport + 0x70)
constexpr float kCutMeters = 2.5f;                // the floor: > one frame of a fast car (50 m/s / 36 fps = 1.4 m)
constexpr float kCutSpeed = 90.0f;                // m/s: the floor at 36 fps (2.5 * 36); the threshold scales with dt
constexpr float kCutDtMax = 0.25f;                // s: dt above this (a hitch, the lever just on) counts as 0.25 s
constexpr uint32_t kFaultLimit = 2;               // lists in flight (the pipeline depth) when the lever switches on

// ---- render side: quest_reflection_lists_seen (gta4_gpu_pass_context.h) ----------------------------------------------
constexpr uint32_t kSeen19 = 1u << 1;  // the environment family's bit (QuestBuildSkipOnPresent: seen & (1u << family))
constexpr uint32_t kSeen20 = 4u;       // phase 20 lists (fetch_or(4u) in gta4_gpu_pass_context.h)
inline bool Seen19(uint32_t seen) { return (seen & kSeen19) != 0; }
inline bool Seen20(uint32_t seen) { return (seen & kSeen20) != 0; }

// ---- title side (main thread): the phase 19 decision of this build frame, consumed by phase 20 ------------------------
enum Token : uint32_t { kNoToken = 0, kBuilt19 = 1, kSkipped19 = 2 };

// The token in g_cab_token: phase 19's decision + the frame serial it was made in (the camera hook's per-frame view
// serial gta4_vr_reflturn::g_view_serial, main thread, outside the phase build loop). Phase 20 takes the decision only
// in the same frame: a token left by a frame whose phase 20 builder did not run is stale in the next (-> kNoToken,
// build), also when that next frame's phase 19 builder is not reached (a stale case no present-side counter can see:
// the kept present of the token's own frame balances it). Serial frozen (no VR camera): no guard.
constexpr uint64_t kSerialMask = ~0ull >> 2;
inline uint64_t MakeToken(uint32_t decision, uint64_t serial) { return ((serial & kSerialMask) << 2) | (decision & 3u); }
inline uint32_t TokenDecision(uint64_t token, uint64_t serial) {
  return (token >> 2) == (serial & kSerialMask) ? uint32_t(token & 3u) : uint32_t(kNoToken);
}

// Phase 20's builder: true = do not build (keep the REFLECTION_MAP of the last refresh, as the recorder does today).
// token = the phase-19 decision of this build frame (exchanged to kNoToken by the caller: a phase 20 call without a
// phase 19 decision before it in this frame, phase 19 absent, builds).
inline bool Skip20(bool on, bool fault, bool build_skip_on, uint32_t phase_id, bool gate, bool object_changed,
                   uint32_t token) {
  return on && !fault && build_skip_on && phase_id == kPhaseId && gate && !object_changed && token == kSkipped19;
}

// Phase 19's builder (only while ON): whether a frame the interval would keep is refreshed anyway.
enum Force : uint32_t { kNoForce = 0, kForceCut = 1, kForceGate = 2, kForceObject = 4 };
// Phase 19's final decision: a forced refresh builds a kept frame, except after a fault (then today's interval only).
inline bool SkipAfterForce(bool skip, uint32_t force, bool fault) { return skip && !(force && !fault); }
// The cut threshold for dt seconds between two phase-19 calls: kCutMeters at >= 36 fps, kCutSpeed * dt below (a 50 m/s
// car at 20 fps moves 2.5 m a frame: 4.5 m threshold, no forced refresh every frame); dt not finite / <= 0: the floor.
inline float CutThreshold(float dt) {
  if (!std::isfinite(dt) || dt <= 0.0f) return kCutMeters;
  const float m = kCutSpeed * (dt < kCutDtMax ? dt : kCutDtMax);
  return m > kCutMeters ? m : kCutMeters;
}
struct CutState {
  bool have_pos = false;
  float pos[3] = {};
  bool gate = false;
  bool object_changed = false;  // set by phase 20's builder, consumed here
};
inline bool Finite3(const float p[3]) { return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]); }
// Called once per phase-19 build frame. pos_ok: pos is this frame's camera position. Returns the Force bits (0 = none).
// The state always advances (a jump is measured between two consecutive phase-19 calls, not since the last refresh, so a
// steady drive never forces).
inline uint32_t ForceRefresh(CutState& s, bool pos_ok, const float pos[3], bool gate, float cut_m = kCutMeters) {
  uint32_t force = kNoForce;
  pos_ok = pos_ok && Finite3(pos);
  // (a cut counts only while the interior reflection is active: outdoors phase 19 keeps its interval as before)
  if (gate && pos_ok && s.have_pos) {
    const double dx = double(pos[0]) - s.pos[0], dy = double(pos[1]) - s.pos[1], dz = double(pos[2]) - s.pos[2];
    if (dx * dx + dy * dy + dz * dz > double(cut_m) * cut_m) force |= kForceCut;
  }
  if (gate && !s.gate) force |= kForceGate;
  if (s.object_changed) force |= kForceObject;
  s.object_changed = false;
  s.gate = gate;
  s.have_pos = pos_ok;
  if (pos_ok)
    for (int i = 0; i < 3; ++i) s.pos[i] = pos[i];
  return force;
}

// ---- render side (once per present): the engagement / pairing check ---------------------------------------------------
struct Window {
  uint32_t frames = 0;
  uint32_t kept = 0;              // environment kept frames (phase 19 executed nothing, a skip pending)
  uint32_t kept_with_p20 = 0;     // ... on which a phase 20 list executed (ON: must stay 0)
  uint32_t refresh = 0;           // frames with a phase 19 list
  uint32_t refresh_with_p20 = 0;  // ... and a phase 20 list (interior active)
  uint32_t lone_p20 = 0;          // a phase 20 list on an untagged / absent frame
  uint32_t pending_min = 0;       // the smallest reuse counter after a present in this window (valid with frames > 0)
};
// tagged: the present carries a valid build tag (not the first present after enabling); kept_env: this present is an
// environment kept frame; seen19 / seen20: a list of phase 19 / 20 executed in this present; pending: the reuse counter
// (phase 20 reuses not yet absorbed by a kept present) after this present's own -1.
inline void NotePresent(Window& w, bool tagged, bool kept_env, bool seen19, bool seen20, uint32_t pending) {
  if (w.frames == 0 || pending < w.pending_min) w.pending_min = pending;
  ++w.frames;
  if (!tagged) return;
  if (kept_env) {
    ++w.kept;
    if (seen20) ++w.kept_with_p20;
  } else if (seen19) {
    ++w.refresh;
    if (seen20) ++w.refresh_with_p20;
  } else if (seen20) {
    ++w.lone_p20;
  }
}
// The window's verdict while ON (the first window after switching on is not judged: lists already in flight).
enum Why : uint32_t { kOk = 0, kWhyKept = 1, kWhyPending = 2 };
inline uint32_t Judge(const Window& w, bool on, bool first_window) {
  if (!on || first_window) return kOk;
  uint32_t why = kOk;
  if (w.kept_with_p20 > kFaultLimit) why |= kWhyKept;
  if (w.frames > 0 && w.pending_min > kFaultLimit) why |= kWhyPending;
  return why;
}
inline bool Fault(const Window& w, bool on, bool first_window) { return Judge(w, on, first_window) != kOk; }

}  // namespace quest_cab256
