// VR-HUD3: cutscenes like RDR1 VR, and the minimap layer only while the game itself draws its radar.
//
// 1. MINIMAP GATE (in cutscenes the minimap quad showed the scene like a magnifying glass). Cause: the XR thread copied
//    the capture box whenever the radar render phase had laid its viewport into the box in the last 200 ms
//    (quest_hud::g_radar_ms, gta4_touch_guest_hooks.cpp CopyTouchRadarViewport). That viewport copy is issued for every
//    radar phase, also when the phase then draws nothing: the radar phase's draw-list builder sub_8239C468
//    (gta4_recomp.23.cpp) tests, AFTER the viewport command, the DISPLAY_RADAR byte 0x82B9BDD6 (native DISPLAY_RADAR
//    sub_825DA888 stores it), HIDE_HUD_AND_RADAR_THIS_FRAME 0x82BA1DA5 (sub_825DA188), u8 0x82BEFE80, the camera flags
//    (u32 0x82A94760 -> +452 bits 0x80 / 0x40) and 0x82AA0AA9 / 0x82B39974, and only then emits the map (sub_8233ABF0
//    -> sub_8233A7C0 -> the quad emitter sub_821BF050 at lr 0x8233AB4C). In a cutscene the box held the cutscene
//    picture, the quad showed it magnified.
//    Fix: the game's own verdict - the touch layer's existing sub_8239C468 post-hook (gta4_touch_coordinator.cpp) knows
//    whether that phase emitted radar quads (g_radar_capture.has_quad); it now stamps quest_hud::g_radar_drawn_ms.
//    MinimapDecide below: no minimap (no copy, no box cover, no quad) while the pause menu / a loading screen / a cutscene
//    (the cutscene manager's state word, see 2.) is up, or while the radar phase ran but drew no map (scripted scenes,
//    DISPLAY_RADAR(false), HUD off). The drawn stamp fails OPEN until it has been seen once in the session (a hook that
//    never fires cannot take the player's minimap away; the cutscene / loading / pause words still hide it).
//    debug.gta4.vr_hud_gate 0 = the old rule (radar pass only), unset / 1 = this rule.
//
// 2. CUTSCENES (R3 switches the mode, as in RDR1). RDR1 VR (the RDR1 VR kit): vr/VrSettings.h:159 row "cutscenes"
//    CUTSCENES {SCREEN, CINEMATIC, FIRST PERSON}, default 1 CINEMATIC, MOVEMENT page (vr/VrMenuPages.h:118);
//    vr/VrCutscene.h (Composer): SCREEN = the flat theater quad, CINEMATIC = the cutscene camera's position and
//    HORIZONTAL heading (pitch / roll dropped) with the HMD on top, the HMD yaw and position origin re-latched at every
//    camera cut (position jump > max(2 m, 25 m/s dt) or view turn > 30 deg + 90 deg/s dt) so the player faces each new
//    shot; FIRST PERSON = John's eyes, heading followed (dead zone 6 deg, tau 0.25 s, at most 90 deg/s, a > 40 deg jump
//    snaps), the HMD on top, falls back to CINEMATIC until a good John (visible, <= 60 m from the shot) was seen.
//    engine/GameXr.cpp:2925-2933: R3 inside a cutscene cycles CINEMATIC -> FIRST PERSON -> SCREEN -> CINEMATIC, saved
//    like the menu row (the R3 bit is the stick-click arbiter's single click, so the L3+R3 recenter chord never
//    cycles); a press that began before the cutscene does not count (held = true at start). Outside cutscenes R3 is
//    untouched. debug.rdrvr.vr.cutscene.force N (1 SCREEN, 2 CINEMATIC, 3 FIRST PERSON) sets the row once per new
//    value.
//    GTA IV: a cutscene = the cutscene manager's state word u32 0x82B977F0 != 0 (sub_821E3788 tests it; the touch layer's
//    kCutscene, input/context_touch_context.cpp). The preparation word 0x82B977FC (set while a cutscene streams in,
//    before playback) is read for the log only: the player may still be in control then.
//    John = the player ped (CPed handle g_player_ped): FIRST PERSON needs it visible (CEntity +36 bit 26, IS_CHAR_VISIBLE
//    sub_825C3770) and its head bone within 60 m of the cutscene camera; else CINEMATIC (counted fallback, as RDR1).
//    GTA IV HIDES the player ped for every cutscene it plays (sub_821E6660, states 8-11: FindPlayerPed -> SetVisible(0)
//    sub_822F2FD0) and animates its own CCutsceneObject of the player's model instead (sub_821EB248: the cast entry the
//    "player" name test matches takes FindPlayerPed()+46 as its model). So John is now the cutscene's Niko first
//    (section 3 below), the player ped only when no Niko of the cast is visible but the player is (RDR1 GameXr.cpp
//    cutsceneJohn: the player when he plays the scene, else PLAYER_cs).
//
// Pure logic + shared atomics (std only); host test quest/xr/tests/xr_cutscene_tests.cpp.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace quest_cutscene {

// ---- guest addresses (TU8, generated code, see above) ----
constexpr uint32_t kCutsceneState = 0x82B977F0;  // u32 big-endian, != 0 while a cutscene plays
constexpr uint32_t kCutscenePrep = 0x82B977FC;   // u32 big-endian, != 0 while one is prepared (log only)
constexpr uint32_t kEntityFlags = 36;            // CEntity +36 (u32 BE), bit 26 = visible (IS_CHAR_VISIBLE)
constexpr uint32_t kVisibleBit = 1u << 26;

inline uint32_t LoadBe32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
}
struct GuestCutscene {
  bool valid = false;
  uint32_t state = 0, prep = 0;
  bool Active() const { return valid && state != 0; }
};
inline GuestCutscene ReadCutscene(const uint8_t* base) {
  GuestCutscene c;
  if (!base) return c;
  c.valid = true;
  c.state = LoadBe32(base + kCutsceneState);
  c.prep = LoadBe32(base + kCutscenePrep);
  return c;
}
inline bool EntityVisible(uint32_t flags_be_value) { return (flags_be_value & kVisibleBit) != 0; }

// ---- modes (RDR1 VrCutscene.h:50, VrSettings.h:159 / 297) ----
enum Mode : int { kScreen = 0, kCinematic = 1, kFirstPerson = 2 };
constexpr int kDefaultMode = kCinematic;
inline int ClampMode(int v) { return v >= 0 && v <= 2 ? v : kDefaultMode; }  // RDR1 cutsceneMode(): v < 3 ? v : 1
inline const char* ModeName(int m) {
  return m == kCinematic ? "CINEMATIC" : m == kFirstPerson ? "FIRST_PERSON" : m == kScreen ? "SCREEN" : "?";
}
// R3 cycle (GameXr.cpp:2930): CINEMATIC -> FIRST PERSON -> SCREEN -> CINEMATIC.
inline int NextMode(int cur) {
  cur = ClampMode(cur);
  return cur == kCinematic ? kFirstPerson : cur == kFirstPerson ? kScreen : kCinematic;
}
// debug.gta4.vr_cutscene_force N (1 SCREEN, 2 CINEMATIC, 3 FIRST PERSON; RDR1 debug.rdrvr.vr.cutscene.force): the row's
// new value, once per new N (last = the previous N); -1 = nothing to set.
inline int ForceValue(int n, int last) { return n >= 1 && n <= 3 && n != last ? n - 1 : -1; }

// R3 inside a cutscene (GameXr.cpp:2925-2933): `r3` = the arbiter's R3 click bit this poll. A press that began before
// the cutscene, or while R3 was already down, does not cycle (held starts true).
struct R3Cycle {
  bool held = true;
  uint64_t cycles = 0;
  bool Step(bool r3, bool in_cutscene) {
    const bool fire = in_cutscene && r3 && !held;
    held = r3;
    if (fire) ++cycles;
    return fire;
  }
};

// ---- shared state (game thread writes, XR thread / camera hook read) ----
inline std::atomic<bool> g_active{false};       // the cutscene state word != 0 (last input poll)
inline std::atomic<int> g_mode{kDefaultMode};   // the row (CUTSCENES), as applied (input poll, 1 Hz + after R3)
inline std::atomic<bool> g_kill{false};         // debug.gta4.vr_cutscene_off 1: old behaviour (no modes, no theater)
inline std::atomic<int> g_engaged{-1};          // camera hook: the mode composed last cutscene frame (-1 none)
inline std::atomic<uint32_t> g_cuts{0};         // camera hook: cuts of the cutscene camera so far
inline std::atomic<uint64_t> g_r3_cycles{0};
inline std::atomic<int64_t> g_r3_ms{0};         // steady ms of the last R3 cycle (XR log)
// FIRST PERSON on the player: the camera hook composed from the player's head this frame (gta4_vr_ik.cpp HideHead
// collapses the head then, as in gameplay first person; RDR1 FIRST PERSON hides John's head the same way).
inline std::atomic<bool> g_fp_player{false};
// SCREEN wanted now (XR theater reason).
inline bool ScreenWanted() {
  return !g_kill.load(std::memory_order_relaxed) && g_active.load(std::memory_order_relaxed) &&
         g_mode.load(std::memory_order_relaxed) == kScreen;
}

// ---- 1. minimap gate ----
enum MinimapVerdict : int {
  kShow = 0,
  kHidePause,      // the pause menu (theater)
  kHideLoading,    // a loading screen
  kHideCutscene,   // the cutscene manager's state word
  kHideNoPass,     // no radar pass laid into the box (the old stale rule)
  kHideNotDrawn,   // the radar phase ran but the game drew no map (scripted scene, DISPLAY_RADAR off, HUD off)
  kVerdicts
};
inline const char* VerdictName(int v) {
  static const char* const n[] = {"show", "pause", "loading", "cutscene", "no_pass", "not_drawn"};
  return v >= 0 && v < kVerdicts ? n[v] : "?";
}
struct MinimapIn {
  int gate = 1;                // debug.gta4.vr_hud_gate: 0 = old rule (pass only), 1 = this rule
  int64_t pass_age_ms = 1 << 30;   // since the last radar pass laid into the box
  int64_t drawn_age_ms = 1 << 30;  // since the radar phase last DREW its map
  bool drawn_seen = false;     // the drawn stamp has fired at least once this session (else it fails open)
  bool pause = false, loading = false, cutscene = false;
};
constexpr int64_t kFreshMs = 200;  // quest_hud.h HudCopyGate's radar age rule
inline int MinimapDecide(const MinimapIn& in, int64_t fresh_ms = kFreshMs) {
  const bool pass = in.pass_age_ms >= 0 && in.pass_age_ms <= fresh_ms;
  if (in.gate == 0) return pass ? kShow : kHideNoPass;
  if (in.pause) return kHidePause;
  if (in.loading) return kHideLoading;
  if (in.cutscene) return kHideCutscene;
  if (!pass) return kHideNoPass;
  if (in.drawn_seen && !(in.drawn_age_ms >= 0 && in.drawn_age_ms <= fresh_ms)) return kHideNotDrawn;
  return kShow;
}

// ---- 2. the cutscene view (RDR1 VrCutscene.h Composer, ported to GTA IV's camera hook) ----
// GTA world: x, y horizontal, z up. A heading h = the angle of a horizontal forward (cos h, sin h, 0).
// The HMD yaw a (OpenXR LOCAL, y up): forward = R_y(a) * (0, 0, -1) = (-sin a, 0, -cos a), a = atan2(-f.x, -f.z).
constexpr float kPi = 3.14159265358979f;
constexpr float kDeg = kPi / 180.0f;
constexpr float kCutMetres = 2.0f, kCutMetresPerS = 25.0f, kCutDeg = 30.0f, kCutDegPerS = 90.0f;  // VrCutscene.h:115
constexpr float kFpRelatchDeg = 45.0f, kFpRelatchMetres = 2.0f, kFpMaxCameraMetres = 60.0f;
constexpr float kFollowStopDeg = 1.0f, kFollowTauS = 0.25f, kSnapDeg = 40.0f;  // VrCutscene.h:118
constexpr float kJohnCutMetres = 1.0f, kJohnCutMetresPerS = 8.0f;
constexpr int64_t kJohnMaxAgeNs = 150'000'000;

struct V3 {
  float x = 0, y = 0, z = 0;
};
inline float Dist(V3 a, V3 b) {
  const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
  return std::sqrt(x * x + y * y + z * z);
}
inline bool Finite(V3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
inline float WrapPi(float a) {
  if (!std::isfinite(a)) return 0.0f;
  while (a > kPi) a -= 2 * kPi;
  while (a < -kPi) a += 2 * kPi;
  return a;
}
// Heading of a GTA world forward (false: straight up / down or not finite).
inline bool HeadingOf(V3 f, float* h) {
  if (!(f.x * f.x + f.y * f.y > 1e-6f) || !std::isfinite(f.x + f.y)) return false;
  *h = std::atan2(f.y, f.x);
  return true;
}
// The level basis of a heading (GTA world, right-handed z up): front (cos h, sin h, 0), up (0, 0, 1), right = front x up.
inline void LevelBasis(float h, V3* right, V3* up, V3* front) {
  *front = {std::cos(h), std::sin(h), 0.0f};
  *up = {0.0f, 0.0f, 1.0f};
  *right = {front->y, -front->x, 0.0f};
}
// HMD yaw of an OpenXR orientation (x y z w): forward = q * (0, 0, -1).
inline bool HmdYaw(const float q[4], float* a) {
  const float x = q[0], y = q[1], z = q[2], w = q[3];
  const float fx = -(2.0f * (x * z + w * y));
  const float fz = -(1.0f - 2.0f * (x * x + y * y));
  if (!std::isfinite(fx) || !std::isfinite(fz) || !(fx * fx + fz * fz > 1e-6f)) return false;
  *a = std::atan2(-fx, -fz);
  return true;
}

// Whose eyes FIRST PERSON uses: the cutscene's own Niko (the CCutsceneObject of the player's model the cutscene
// animates) or the player ped (when the game leaves him visible).
enum JohnSource : int { kSrcNone = 0, kSrcPlayer = 1, kSrcCsNiko = 2 };
inline const char* SourceName(int s) { return s == kSrcPlayer ? "PLAYER" : s == kSrcCsNiko ? "CS_NIKO" : "NONE"; }
struct John {  // the player for FIRST PERSON (camera hook reads, same frame)
  bool valid = false;  // ped found, visible, head bone finite
  V3 eye{};            // the head bone (+ the eye offset)
  float heading = 0;   // GTA world heading of the ped's forward
  bool heading_valid = false;
  const char* why = "NONE";
  int source = kSrcNone;  // whose head (kept with a held John: the head collapse follows the held source)
};
struct CamIn {
  int64_t ns = 0;
  int mode = kCinematic;  // the row (kScreen = no composition)
  V3 pos{}, fwd{};        // the cutscene (stock) camera, GTA world
  bool hmd_valid = false;
  float hmd_yaw = 0;      // OpenXR LOCAL
  float hmd_pos[3] = {0, 0, 0};
  uint64_t space_epoch = 0;  // OpenXR reference space epoch / recenters (a change re-latches)
  John john{};
};
struct CamOut {
  int effective = kCinematic;
  V3 eye{};           // the camera point (GTA world) before the HMD position offset
  float heading = 0;  // the level basis heading (GTA world)
  float a0 = 0;       // the HMD yaw latched at the last relatch (render with R_y(-a0) * q)
  float origin[3] = {0, 0, 0};  // the HMD position latched (offset = R_y(-a0) * (hmd_pos - origin))
  bool cut = false, relatch = false, held = false, fallback = false;
  const char* why = "NONE";
  int source = kSrcNone;  // FIRST PERSON: whose head this frame (the held John's source when held)
};
struct ComposerStats {
  uint64_t frames = 0, cinematic = 0, fp = 0, fallbacks = 0, cuts = 0, relatches = 0, holds = 0, snaps = 0,
           follow_frames = 0, bad_camera = 0, no_hmd = 0, john_cuts = 0;
};
class Composer {
  bool active_ = false, have_prev_ = false, following_ = false, have_prev_eye_ = false, have_prev_heading_ = false;
  bool phi_valid_ = false;
  int effective_ = kCinematic;
  int64_t prev_ns_ = 0;
  uint64_t space_ = 0;
  V3 prev_pos_{}, prev_fwd_{}, prev_eye_{}, latch_eye_{};
  float a0_ = 0, phi_fp_ = 0, prev_heading_ = 0;
  float origin_[3] = {0, 0, 0};
  John good_{};

 public:
  float follow_dz_deg = 6.0f, follow_rate_deg_s = 90.0f;  // debug.gta4.vr_cs_follow "dz,rate" (RDR1 followdz / followrate)
  bool follow_on = true;
  ComposerStats stats;
  bool Active() const { return active_; }
  void Reset() {
    active_ = have_prev_ = following_ = have_prev_eye_ = have_prev_heading_ = phi_valid_ = false;
    good_ = John{};
  }
  // false = no composition this frame (SCREEN, bad camera, no HMD): the caller renders the old way.
  bool Step(const CamIn& in, CamOut& out) {
    ++stats.frames;
    if (in.mode == kScreen) {
      Reset();
      return false;
    }
    V3 fwd = in.fwd;
    float theta = 0;
    if (!Finite(in.pos) || !Finite(fwd) || !HeadingOf(fwd, &theta)) {
      ++stats.bad_camera;
      Reset();
      return false;
    }
    const float fl = std::sqrt(fwd.x * fwd.x + fwd.y * fwd.y + fwd.z * fwd.z);
    fwd = {fwd.x / fl, fwd.y / fl, fwd.z / fl};
    if (!in.hmd_valid || !std::isfinite(in.hmd_yaw)) {
      ++stats.no_hmd;
      Reset();
      return false;
    }
    // effective mode (VrCutscene.h:236-248): FIRST PERSON on this frame's John, else the last good John of this scene;
    // before the first good John (he must be visible and near the shot): CINEMATIC, a counted fallback.
    int eff = kCinematic;
    John john = in.john;
    bool held = false;
    const char* why = "NONE";
    if (in.mode == kFirstPerson) {
      const bool usable = john.valid && Finite(john.eye) &&
                          (good_.valid || Dist(john.eye, in.pos) <= kFpMaxCameraMetres);
      if (!usable) why = !john.valid ? (john.why && *john.why ? john.why : "JOHN_INVALID") : "JOHN_FAR_AT_START";
      if (usable) {
        good_ = john;
        eff = kFirstPerson;
      } else if (good_.valid) {
        john = good_;
        held = true;
        eff = kFirstPerson;
        ++stats.holds;
      } else {
        ++stats.fallbacks;
      }
    } else {
      good_ = John{};
    }
    const float dt = have_prev_ && in.ns > prev_ns_ ? std::fmin(float(double(in.ns - prev_ns_) * 1e-9), 0.5f) : 0.0f;
    bool cut = false;
    if (have_prev_ && active_) {
      const float d = Dist(in.pos, prev_pos_);
      const float dot = fwd.x * prev_fwd_.x + fwd.y * prev_fwd_.y + fwd.z * prev_fwd_.z;
      const float deg = std::acos(std::fmax(-1.0f, std::fmin(1.0f, dot))) / kDeg;
      if (d > std::fmax(kCutMetres, kCutMetresPerS * dt) || deg > kCutDeg + kCutDegPerS * dt) {
        cut = true;
        ++stats.cuts;
      }
    }
    const bool follow = eff == kFirstPerson && follow_on;
    bool john_cut = false;
    if (follow && !held && have_prev_eye_ &&
        Dist(john.eye, prev_eye_) > std::fmax(kJohnCutMetres, kJohnCutMetresPerS * dt)) {
      john_cut = true;
      ++stats.john_cuts;
    }
    const bool first = !active_ || space_ != in.space_epoch || effective_ != eff;
    bool relatch = first;
    if (!relatch && (cut || john_cut)) {
      if (eff == kCinematic) relatch = true;
      else if (john.heading_valid && std::fabs(WrapPi(john.heading - phi_fp_)) / kDeg > kFpRelatchDeg) relatch = true;
      else if (Dist(john.eye, latch_eye_) > kFpRelatchMetres) relatch = true;
    }
    if (relatch) {
      // a cut while following keeps a0 (re-latching it on a turned head would make that direction John's forward)
      if (first || !follow) a0_ = in.hmd_yaw;
      for (int i = 0; i < 3; ++i) origin_[i] = in.hmd_pos[i];
      space_ = in.space_epoch;
      ++stats.relatches;
      following_ = false;
      if (eff == kFirstPerson) {
        if (john.heading_valid) phi_fp_ = john.heading;
        else if (!phi_valid_) phi_fp_ = theta;
        phi_valid_ = true;
        latch_eye_ = john.eye;
      }
    } else if (follow && !held && john.heading_valid) {
      const float e = WrapPi(john.heading - phi_fp_), ae = std::fabs(e), dz = follow_dz_deg * kDeg;
      const bool jump = have_prev_heading_ && std::fabs(WrapPi(john.heading - prev_heading_)) > kSnapDeg * kDeg;
      if ((cut || john_cut || jump) && ae > dz) {
        phi_fp_ = john.heading;
        following_ = false;
        ++stats.snaps;
      } else {
        if (!following_ && ae > dz) following_ = true;
        if (following_ && dt > 0.0f) {
          const float stepped =
              std::fmin(ae * (1.0f - std::exp(-dt / kFollowTauS)), follow_rate_deg_s * kDeg * dt);
          phi_fp_ = WrapPi(phi_fp_ + std::copysign(stepped, e));
          ++stats.follow_frames;
          if (ae < kFollowStopDeg * kDeg) following_ = false;
        }
      }
    }
    if (eff == kFirstPerson && !held) {
      prev_eye_ = john.eye;
      have_prev_eye_ = true;
      if (john.heading_valid) {
        prev_heading_ = john.heading;
        have_prev_heading_ = true;
      }
    }
    if (eff != kFirstPerson) {
      have_prev_eye_ = have_prev_heading_ = following_ = false;
    }
    active_ = true;
    effective_ = eff;
    have_prev_ = true;
    prev_pos_ = in.pos;
    prev_fwd_ = fwd;
    prev_ns_ = in.ns;
    out = CamOut{};
    out.effective = eff;
    out.eye = eff == kFirstPerson ? john.eye : in.pos;
    out.heading = eff == kFirstPerson ? phi_fp_ : theta;
    out.a0 = a0_;
    for (int i = 0; i < 3; ++i) out.origin[i] = origin_[i];
    out.cut = cut;
    out.relatch = relatch;
    out.held = held;
    out.fallback = in.mode == kFirstPerson && eff != kFirstPerson;
    out.why = why;
    out.source = eff == kFirstPerson ? john.source : kSrcNone;
    if (eff == kFirstPerson) ++stats.fp;
    else ++stats.cinematic;
    return true;
  }
};

// The HMD part of a composed frame in OpenXR LOCAL: the rotation R_y(-a0) * q and the position offset
// R_y(-a0) * (p - origin) (both in the latched frame: looking along a0 = looking along the shot / John's heading).
inline void YawRotate(float a, const float v[3], float out[3]) {
  const float c = std::cos(a), s = std::sin(a);  // R_y(a): x' = c x + s z, z' = -s x + c z
  out[0] = c * v[0] + s * v[2];
  out[1] = v[1];
  out[2] = -s * v[0] + c * v[2];
}
inline void LatchedOrientation(float a0, const float q[4], float out[4]) {
  const float h = -a0 * 0.5f, sy = std::sin(h), cy = std::cos(h);  // r = (0, sin(-a0/2), 0, cos(-a0/2))
  // out = r * q
  out[0] = cy * q[0] + sy * q[2];
  out[1] = cy * q[1] + sy * q[3];
  out[2] = cy * q[2] - sy * q[0];
  out[3] = cy * q[3] - sy * q[1];
}
inline void LatchedOffset(float a0, const float p[3], const float origin[3], float out[3]) {
  const float d[3] = {p[0] - origin[0], p[1] - origin[1], p[2] - origin[2]};
  YawRotate(-a0, d, out);
}

// ---- 3. FIRST PERSON on the cutscene's own Niko ----
// The cast (generated code, TU8): sub_821EB248 builds the cutscene's objects: per .cut model entry the model index
// (sub_821CA340 by name; the entry whose name the test at 0x820027F4 matches takes FindPlayerPed()+46 = the player's
// model), the object sub_82529B98 (CObject pool alloc + CCutsceneObject ctor sub_82529448, vtable 0x82023B44, +554 = 5),
// stored into the table 0x82B96F18[slot] (stwx r3,r30,r25), +684 = 1 (in this cutscene's cast), slots used 0x82B96E90.
// GET_CUTSCENE_PED_POSITION (sub_8257EBC8 -> sub_821E6330) reads the same table. The player ped itself is hidden while the
// cutscene plays (sub_821E6660 -> sub_822F2FD0(ped, 0)), so the stock rule "player visible" never held (fp 0, why
// JOHN_HIDDEN, ~1100 fallbacks in every run).
constexpr uint32_t kCsObjects = 0x82B96F18;       // u32 CCutsceneObject* [slots]
constexpr uint32_t kCsObjectCount = 0x82B96E90;   // u32 slots used
constexpr uint32_t kCsObjectVtable = 0x82023B44;  // sub_82529448 / sub_82526F98
constexpr uint32_t kCsObjectUsed = 684;           // u8: 1 = in the current cutscene's cast
constexpr uint32_t kEntityModel = 46;             // s16 model index (CEntity)
constexpr int kMaxCsObjects = 128;
// Ped skeleton bone ids (gta4_vr_player.h kIkIds): head, neck, left / right clavicle.
constexpr uint32_t kBoneIdHead = 1205, kBoneIdNeck = 1204, kBoneIdClavL = 1216, kBoneIdClavR = 1223;

struct CsObject {  // one table slot as read (0 = empty)
  uint32_t ptr = 0, vtable = 0, flags = 0;
  int16_t model = -1;
  uint8_t used = 0;
  V3 pos{};  // the entity matrix position (+32 -> +48), for the nearest-to-the-shot rank
  bool pos_valid = false;
};
enum NikoVerdict : int { kNikoFound = 0, kNikoNoPlayerModel, kNikoNoObjects, kNikoNone, kNikoHidden, kNikoVerdicts };
inline const char* NikoVerdictName(int v) {
  static const char* const n[] = {"FOUND", "NO_PLAYER_MODEL", "NO_CS_OBJECTS", "NO_CS_NIKO", "CS_NIKO_HIDDEN"};
  return v >= 0 && v < kNikoVerdicts ? n[v] : "?";
}
struct NikoChoice {
  int index = -1;      // the chosen slot (also for kNikoHidden: the hidden one, for the log)
  int verdict = kNikoNone;
  int cast = 0;        // slots with a CCutsceneObject of this cutscene
  int candidates = 0;  // ... of the player's model
};
inline bool IsCastObject(const CsObject& o) { return o.ptr != 0 && o.vtable == kCsObjectVtable && o.used != 0; }
// The cutscene's Niko: a cast object of the player's model; visible ones first, then the nearest to the shot camera.
inline NikoChoice PickNiko(const CsObject* objs, int n, int player_model, V3 cam) {
  NikoChoice c;
  if (player_model < 0) {
    c.verdict = kNikoNoPlayerModel;
    return c;
  }
  n = std::clamp(n, 0, kMaxCsObjects);
  float best = 0.0f;
  bool best_visible = false;
  for (int i = 0; i < n; ++i) {
    const CsObject& o = objs[i];
    if (!IsCastObject(o)) continue;
    ++c.cast;
    if (o.model != player_model) continue;
    ++c.candidates;
    const bool vis = EntityVisible(o.flags);
    const float d = o.pos_valid && Finite(o.pos) && Finite(cam) ? Dist(o.pos, cam) : 1e30f;
    if (c.index < 0 || (vis && !best_visible) || (vis == best_visible && d < best)) {
      c.index = i;
      best = d;
      best_visible = vis;
    }
  }
  c.verdict = c.index >= 0 ? (best_visible ? kNikoFound : kNikoHidden) : c.cast ? kNikoNone : kNikoNoObjects;
  return c;
}
// Whose eyes: the cutscene's visible Niko (the object the cutscene animates) first, else the visible player ped, else
// nobody (the Composer holds the last good John of the scene or falls back to CINEMATIC with `why`).
inline int ChooseSource(int niko_verdict, bool player_visible) {
  if (niko_verdict == kNikoFound) return kSrcCsNiko;
  if (player_visible) return kSrcPlayer;
  return kSrcNone;
}
// The fallback reason when nobody is usable: the cast's verdict (the player is hidden in every GTA IV cutscene).
inline const char* NoSourceWhy(int niko_verdict, bool player_ped) {
  if (!player_ped) return "NO_PED";
  return niko_verdict == kNikoFound ? "JOHN_INVALID" : NikoVerdictName(niko_verdict);
}
// GTA world forward from the clavicles (gta4_vr_body_logic.h BodyBasisFromClavicles: right = R - L, forward = up x
// right): the shoulders' heading. False when the line is vertical / degenerate.
inline bool ClavicleHeading(V3 clav_r, V3 clav_l, float* h) {
  const float rx = clav_r.x - clav_l.x, ry = clav_r.y - clav_l.y;
  if (!(rx * rx + ry * ry > 1e-4f) || !std::isfinite(rx + ry)) return false;
  return HeadingOf({-ry, rx, 0.0f}, h);
}
// The FIRST PERSON eye from the head bone (as the player path: fwd_cm along the level heading, up_cm up).
inline V3 EyeFromHead(V3 head, float heading, float fwd_cm, float up_cm) {
  return {head.x + std::cos(heading) * fwd_cm * 0.01f, head.y + std::sin(heading) * fwd_cm * 0.01f,
          head.z + up_cm * 0.01f};
}

// The head collapse on the cutscene Niko's skeleton (the HideHead rule: [neck, left clavicle), bones within 0.4 m of
// the neck, axes * eps, position -> neck + (p - neck) * eps; guest memory = big-endian float rows of 16 bytes).
inline bool CollapseRangeValid(int neck, int head, int clavicle, int bone_count) {
  return neck >= 0 && head > neck && clavicle > head && clavicle - neck <= 48 && clavicle <= bone_count &&
         bone_count <= 256;
}
inline float LoadBeF(const uint8_t* p) {
  const uint32_t u = LoadBe32(p);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
inline void StoreBeF(uint8_t* p, float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  u = (u >> 24) | ((u >> 8) & 0xFF00u) | ((u << 8) & 0xFF0000u) | (u << 24);
  std::memcpy(p, &u, 4);
}
inline V3 BoneAt(const uint8_t* globals, int i) {
  const uint8_t* m = globals + size_t(i) * 64u + 48u;
  return {LoadBeF(m), LoadBeF(m + 4), LoadBeF(m + 8)};
}
constexpr float kCollapseEps = 1e-3f, kCollapseMaxMetres = 0.4f, kCollapsedMetres = 0.02f;
// Returns the bones collapsed (0 = a non-finite neck: nothing written).
inline int CollapseHeadBones(uint8_t* globals, int neck, int clavicle, float eps = kCollapseEps) {
  const V3 pivot = BoneAt(globals, neck);
  if (!Finite(pivot)) return 0;
  int n = 0;
  for (int i = neck; i < clavicle; ++i) {
    uint8_t* m = globals + size_t(i) * 64u;
    const V3 p = BoneAt(globals, i);
    if (!Finite(p) || Dist(p, pivot) > kCollapseMaxMetres) continue;  // not a head bone after all
    for (int k = 0; k < 12; ++k) {
      if ((k & 3) == 3) continue;  // float4 rows: keep w
      uint8_t* f = m + (k / 4) * 16 + (k & 3) * 4;
      StoreBeF(f, LoadBeF(f) * eps);
    }
    StoreBeF(m + 48, pivot.x + (p.x - pivot.x) * eps);
    StoreBeF(m + 52, pivot.y + (p.y - pivot.y) * eps);
    StoreBeF(m + 56, pivot.z + (p.z - pivot.z) * eps);
    ++n;
  }
  return n;
}
// A head already collapsed (another hook ran first this update): its stored world head stays the eye.
inline bool HeadCollapsed(V3 head, V3 neck) { return Dist(head, neck) < kCollapsedMetres; }

// The hooks' shared state (camera hook writes, the skeleton update sub_828D5060 / matrix set sub_828CB038 hooks read):
inline std::atomic<uint32_t> g_cs_skeleton{0};   // the cutscene Niko's crSkeleton (0 = none)
inline std::atomic<bool> g_cs_collapse{false};   // FIRST PERSON is on his head now (and HIDE HEAD is ON)
inline std::atomic<int> g_cs_neck{-1}, g_cs_head{-1}, g_cs_clav{-1};  // bone indices of his skeleton data
// His head bone as the skeleton update left it, before the collapse (the eye of the next camera frame):
inline std::atomic<float> g_cs_head_world[3] = {};
inline std::atomic<uint32_t> g_cs_head_skel{0};
inline std::atomic<int64_t> g_cs_head_ms{0};
inline std::atomic<uint64_t> g_cs_collapses{0}, g_cs_collapse_bones{0}, g_cs_collapse_fail{0}, g_cs_set_collapses{0};
constexpr int64_t kHeadStoreMaxAgeMs = 150;

}  // namespace quest_cutscene
