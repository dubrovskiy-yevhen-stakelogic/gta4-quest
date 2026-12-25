// VR-HUD2 A: the RDR1 THEATER for the pause menu (with its map / brief / stats / settings pages) and the loading
// screens.
//
// RDR1 VR (native\src\runtime\XrHarness.cpp):
//  * 749-762: while the game presents a 2D screen (menu / loading) the ONLY world layer is one flat, opaque
//    XrCompositionLayerQuad in LOCAL space ("cinema"): width 2.56 m, height = 2.56 * h / w, anchored ONCE at
//    yaw = atan2(-f.x, -f.z) of views[0]'s forward, orientation {0, sin(yaw/2), 0, cos(yaw/2)}, position = mid-eye +
//    2.0 m along that yaw (x - 2 sin(yaw), z - 2 cos(yaw)), at eye height. No projection layer, so everything around
//    the screen is the compositor's black void; no HUD layers.
//  * 583: anchored_ = false on every presentation context change (each new menu / loading session re-anchors);
//    505: anchored_ = false on resetSpace (a recenter / a runtime space change).
//
// GTA IV: the theater is wanted while
//  * the pause menu is up: IS_PAUSE_MENU_ACTIVE = generated sub_825DAA40 (gta4_recomp.43.cpp): u8 0x82BFA144 != 0 and
//    u32 0x82BFA13C not 2 / 6 (the two exit transitions) - gta4_input_action_routing.h RetailPauseMenuActive, the same
//    test (the map, brief, stats, game / display / audio settings are pages of this frontend);
//  * a loading screen is up: u8 0x831D5335 (sub_82144188, gta4_recomp.0.cpp: lis -31971 / 21304 - 3, returns early
//    when 0; input/context_touch_context.cpp kLoadingActive, gta4_presentation_hooks.cpp kActive).
// The phone is NOT a theater screen (RDR1 has no equivalent; it is a world HUD element in GTA IV).
//
// The guest memory base is published by game-thread hooks that already receive it (gta4_vr_actions.cpp, the retail
// pad converter post-hook, every input poll, the pause menu included); the XR thread reads the three bytes once per
// frame (racy single-byte / word reads of a flag, as the other readers).
//
// Pure logic + shared atomics (std only); host test quest/xr/tests/xr_theater_tests.cpp.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace quest_theater {

// ---- guest addresses (TU8, verified in the generated code, see above) ----
constexpr uint32_t kPauseVisible = 0x82BFA144;     // u8
constexpr uint32_t kPauseTransition = 0x82BFA13C;  // u32 big-endian
constexpr uint32_t kLoadingActive = 0x831D5335;    // u8
constexpr uint32_t kCutsceneState = 0x82B977F0;    // u32 big-endian (VR-HUD3, xr_cutscene_logic.h kCutsceneState)
constexpr uint32_t kCutscenePrep = 0x82B977FC;     // u32 big-endian (log only)
constexpr uint32_t kFrontendScreen = 0x82BFA124;   // u32 big-endian: the frontend screen id (VR-HUD4, log only)

// ---- RDR1 cinema constants (XrHarness.cpp:749-762) ----
constexpr float kWidth = 2.56f;     // m
constexpr float kDistance = 2.0f;   // m along the anchor yaw, at eye height
constexpr int64_t kExitHoldMs = 150;  // the screen stays up this long after the reason ends (no flicker between pages)

// ---- shared state ----
inline std::atomic<uint8_t*> g_base{nullptr};
// Game thread: publish the guest memory base (one relaxed load when unchanged).
inline void PublishBase(uint8_t* base) {
  if (base && g_base.load(std::memory_order_relaxed) != base) g_base.store(base, std::memory_order_release);
}
// XR thread -> renderer / XR copies: while true the eye windows (quest_xr::EyeWindow) are off - whole frames are
// rendered and copied (the theater shows the whole image).
inline std::atomic<bool> g_full_frames{false};
// ... and the picture is a cutscene (quest_xr::FlatPicture).
inline std::atomic<bool> g_flat_picture{false};

struct GuestFlags {
  bool valid = false;
  bool pause_visible = false;
  uint32_t transition = 0;
  bool loading = false;
  // VR-HUD3: the cutscene manager's state word (u32 0x82B977F0 != 0, xr_cutscene_logic.h) and preparation word.
  uint32_t cutscene = 0, cutscene_prep = 0;
  // VR-HUD4: the frontend's current screen (u32 BE 0x82BFA124, gta4_frontend_hooks.cpp kCurrentScreenAddress; the
  // tab row reads Map 3, Brief 2, Stats 4, Controls 5, Audio 7, Display 8, Game 0 - v2) - logged only, so a check can
  // prove which pause tab a capture shows.
  uint32_t screen = 0;
};
inline uint32_t LoadBe32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
}
inline GuestFlags ReadFlags(const uint8_t* base) {
  GuestFlags f;
  if (!base) return f;
  f.valid = true;
  f.pause_visible = *reinterpret_cast<const volatile uint8_t*>(base + kPauseVisible) != 0;
  f.transition = LoadBe32(base + kPauseTransition);
  f.loading = *reinterpret_cast<const volatile uint8_t*>(base + kLoadingActive) != 0;
  f.cutscene = LoadBe32(base + kCutsceneState);
  f.cutscene_prep = LoadBe32(base + kCutscenePrep);
  f.screen = LoadBe32(base + kFrontendScreen);
  return f;
}

// IS_PAUSE_MENU_ACTIVE (sub_825DAA40) = gta4_input_action_routing.h RetailPauseMenuActive.
constexpr bool PauseActive(bool visible, uint32_t transition) { return visible && transition != 2 && transition != 6; }

enum Reason : int { kNone = 0, kPause = 1, kLoading = 2, kCutscene = 3 };
// what: bit 0 pause, bit 1 loading (debug.gta4.vr_theater_what, default 3).
inline int WantedReason(const GuestFlags& f, int what) {
  if (!f.valid) return kNone;
  if ((what & 1) && PauseActive(f.pause_visible, f.transition)) return kPause;
  if ((what & 2) && f.loading) return kLoading;
  return kNone;
}
// VR-HUD3: the CUTSCENES row on SCREEN (RDR1 VrCutscene.h Mode::Screen: the cutscene on the theater screen) wants the
// theater while a cutscene plays, whatever the PAUSE / LOADING row says (RDR1: the cutscene row decides alone).
// screen_wanted = quest_cutscene::ScreenWanted() (the row, the kill switch, the game thread's view of the state word);
// the XR thread's own read of the state word must agree (no screen on a stale game-thread flag after the cutscene).
// The pause menu / a loading screen over a cutscene keep their own reason (the pause row then decides).
inline int WantedReasonAll(const GuestFlags& f, int what, bool pause_row_on, bool screen_wanted) {
  const int r = pause_row_on ? WantedReason(f, what) : kNone;
  if (r != kNone) return r;
  if (screen_wanted && f.valid && f.cutscene != 0 && !PauseActive(f.pause_visible, f.transition) && !f.loading)
    return kCutscene;
  return kNone;
}
inline const char* ReasonName(int r) {
  return r == kPause ? "pause" : r == kLoading ? "loading" : r == kCutscene ? "cutscene" : "none";
}

// ---- VR-HUD3 B: left and right in the game's own menu ----
// The game's frontend (pause menu pages, loading screens) reads the left stick as a plain pad: right = right. The XR
// pad path rotates the left stick into the game camera's frame (head-relative movement: head yaw + the basis offset
// track - cam_yaw the camera hook published last); in the frontend that rotation is meaningless (the camera hook's
// offset is stale or comes from the frontend's own camera) and with an offset near 180 deg it swaps left and right.
// While the frontend is up the sticks go to the game raw: no head-relative rotation, no wheel (drive) X override, no
// muted right X (snap / smooth turn), no RDR1 dead-zone lift. pause_visible (not PauseActive): also during the exit
// transitions while the frontend is still drawn.
inline bool RawSticks(const GuestFlags& f) { return f.valid && (f.pause_visible || f.loading); }
// The head-relative stick (quest_xr.cpp, moved here for the host test; same arithmetic): (x, y) = stick (x right, y
// forward), (hx, hz) = the head forward in XR LOCAL (x right, -z forward), phi = the basis offset. Returns false
// (stick unchanged) when the head looks straight up / down.
inline bool HeadRelativeStick(float hx, float hz, float phi, float* x, float* y) {
  const float a0 = hx, b0 = -hz;
  const float a = a0 * std::cos(phi) - b0 * std::sin(phi);
  const float b = a0 * std::sin(phi) + b0 * std::cos(phi);
  const float len = std::sqrt(a * a + b * b);
  if (!(len > 0.2f)) return false;
  const float fa = a / len, fb = b / len;  // forward; right = (fb, -fa)
  const float ix = *x, iy = *y;
  *x = std::clamp(ix * fb + iy * fa, -1.0f, 1.0f);
  *y = std::clamp(-ix * fa + iy * fb, -1.0f, 1.0f);
  return true;
}

// ---- VR-HUD3 C: no cut-off sub-items in the GAME section ----
// While the theater is up the HUD inset (gta4_aspect_policy.h VrHudInset: the 2D composition squeezed into the frame
// rectangle both eyes see) is suspended: the theater shows the whole frame flat, so the game's 16:9 composition is
// laid out over the frame's full width as on a console (Layout: 16:9 band, 2.56 m wide on the 2.56 m screen = the RDR1
// cinema's 2.56 x 1.44 m picture) and elements drawn outside the inset transform (list rows, sliders, baked text) line
// up with the rest again. The game thread (gta4_aspect_hooks.cpp Output) mirrors this flag into the policy.
inline bool HudInsetSuspended() { return g_full_frames.load(std::memory_order_relaxed); }

// On / off with an exit hold: on at once, off only after the reason has been gone for hold_ms.
struct Gate {
  bool on = false;
  int reason = kNone;
  int64_t gone_since = -1;
  uint32_t enters = 0, exits = 0;
  // Returns +1 on entry, -1 on exit, 0 otherwise.
  int Step(int want, int64_t now_ms, int64_t hold_ms) {
    if (want != kNone) {
      gone_since = -1;
      const bool entering = !on;
      on = true;
      reason = want;
      if (entering) {
        ++enters;
        return 1;
      }
      return 0;
    }
    if (!on) return 0;
    if (gone_since < 0) gone_since = now_ms;
    if (now_ms - gone_since >= std::max<int64_t>(0, hold_ms)) {
      on = false;
      reason = kNone;
      gone_since = -1;
      ++exits;
      return -1;
    }
    return 0;
  }
  void Reset() {
    on = false;
    reason = kNone;
    gone_since = -1;
  }
};

// ---- the anchor (RDR1 XrHarness.cpp:752-760) ----
struct Anchor {
  bool valid = false;
  float pos[3] = {0, 0, 0};
  float q[4] = {0, 0, 0, 1};  // x y z w
  float yaw = 0;
};
// head_q: x y z w (LOCAL), head_p: the head (mid-eye) position (LOCAL).
inline Anchor ComputeAnchor(const float head_q[4], const float head_p[3], float dist = kDistance) {
  Anchor a;
  const float x = head_q[0], y = head_q[1], z = head_q[2], w = head_q[3];
  // forward = q * (0, 0, -1): minus the third column of the rotation
  const float fx = -(2.0f * (x * z + w * y));
  const float fz = -(1.0f - 2.0f * (x * x + y * y));
  if (!std::isfinite(fx) || !std::isfinite(fz) || !(fx * fx + fz * fz > 1e-6f)) return a;  // looking straight up / down
  for (int i = 0; i < 3; ++i)
    if (!std::isfinite(head_p[i])) return a;
  const float yaw = std::atan2(-fx, -fz);
  a.yaw = yaw;
  a.q[0] = 0.0f;
  a.q[1] = std::sin(yaw * 0.5f);
  a.q[2] = 0.0f;
  a.q[3] = std::cos(yaw * 0.5f);
  a.pos[0] = head_p[0] - dist * std::sin(yaw);
  a.pos[1] = head_p[1];
  a.pos[2] = head_p[2] - dist * std::cos(yaw);
  a.valid = true;
  return a;
}
// The quad's size for a w x h image (RDR1: width 2.56, height by the image aspect).
inline void QuadSize(uint32_t w, uint32_t h, float* out_w, float* out_h, float width = kWidth) {
  *out_w = width;
  *out_h = w ? width * float(h) / float(w) : width;
}

// Re-anchor rules: RDR1 583 (each new 2D session = our theater entry) and 505 (recenter / space change: our VR menu
// RECENTER / L3+R3 counter and the runtime's REFERENCE_SPACE_CHANGE_PENDING epoch).
struct Keeper {
  Anchor anchor;
  uint64_t epoch = 0, recenters = 0;
  uint32_t anchors = 0;
  // Call every theater frame. entering: the gate's +1 this frame. Returns true when the anchor must be (re)taken now.
  bool NeedAnchor(bool entering, uint64_t space_epoch, uint64_t recenter_count) const {
    return entering || !anchor.valid || space_epoch != epoch || recenter_count != recenters;
  }
  // head_valid: the head orientation is valid (RDR1 / MiamiVR: the screen is placed only from a valid orientation).
  bool Take(const float head_q[4], const float head_p[3], bool head_valid, uint64_t space_epoch,
            uint64_t recenter_count, float dist = kDistance) {
    epoch = space_epoch;
    recenters = recenter_count;
    if (!head_valid) {
      anchor = Anchor{};
      return false;
    }
    anchor = ComputeAnchor(head_q, head_p, dist);
    if (anchor.valid) ++anchors;
    return anchor.valid;
  }
  void Reset() { anchor = Anchor{}; }
};
// No anchor yet (no valid head orientation): the old flat fallback (quest_xr.cpp kScreenDistance) straight ahead of
// the LOCAL origin, so the screen never disappears.
inline Anchor FallbackAnchor(float dist) {
  Anchor a;
  a.valid = true;
  a.pos[2] = -dist;
  return a;
}

// Which layer of the shown image the screen samples: debug.gta4.vr_theater_layer 0 / 1, else 1 (the game's 2D passes
// land in the RIGHT eye image in stereo - C7 finding; in mono both layers are the same image).
// The pause menu is the right layer too. The left one lacks the frontend's sprites (the Controls page's gamepad, the
// map's player blip: tabs92 capture 4, captures 17 / 25), so the gamepad was missing or blinked there. The right
// layer's old fault, a strip of the world at the right edge (Q3 Map), was the stereo offset of the menu's 2D draws;
// PauseFrame below renders the pause menu without it.
inline uint32_t PickLayer(int prop) { return prop == 0 ? 0u : 1u; }

// ---- How the renderer draws the pause menu (no blurred Xbox page, no blinking gamepad) ----
// kPauseSharp: no shading-rate map. The Controls page is drawn with a depth attachment, so the stereo layer took it for
// a world pass and gave it the foveation map: 2-4 px blocks away from the centre (tabs92 capture 4; the other pages
// have no depth and were sharp). A flat menu on a screen is not looked at through its centre.
// kPauseFlat: sharp, and the right eye without the stereo offset (the theater shows ONE image for both eyes).
// XR thread writes, the recorder latches it once per frame (stereo_tape.cpp BeginFrame).
enum PauseFrame : int { kPauseNone = 0, kPauseSharp = 1, kPauseFlat = 2 };
inline std::atomic<int> g_pause_frame{kPauseNone};
// want = this frame's reason (NOT the gate's, which holds 150 ms longer: the frames rendered under that hold are the
// world's first ones and must be stereo again). enabled: debug.gta4.pause_flat 0 = the old picture.
inline int PauseFrameMode(const GuestFlags& f, int want, bool enabled) {
  if (!enabled || !f.valid || !PauseActive(f.pause_visible, f.transition)) return kPauseNone;
  return want == kPause ? kPauseFlat : kPauseSharp;
}

}  // namespace quest_theater
