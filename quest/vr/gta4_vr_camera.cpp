// The game camera follows the headset.
//
// sub_8223C288 (research m3_camera.md 2.3) is the only place where the final
// camera frame (cam+16: right +0, front +16, up +32, pos +48, Z-up world)
// reaches the screen grcViewport (SetCameraMtx + Perspective), and it copies
// the frame to CViewport+1200 for gameplay. The hook rotates the frame's
// basis by the HMD orientation (and optionally offsets it by the HMD
// position), calls the original, then restores the four vectors in the frame
// and in the CViewport+1200 copy, so aiming, AI and scripts keep seeing the
// game's own camera while culling/rendering follow the head.
//
// M3b: the camera also takes the VR render frustum (vertical FOV and aspect
// of quest_xr's symmetric mono frustum) and commits the rotated basis with
// the head pose, so the XR runtime shows each frame as a projection layer at
// the pose it was rendered from.
//   setprop debug.gta4.vr_cam 0|1|2   off (theater) | orientation (default)
//                                     | orientation+position
//   setprop debug.gta4.vr_fake_yaw <deg>, debug.gta4.vr_fake_pitch <deg>
//     extra rotation for unattended tests (applied when vr_cam != 0).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <sys/system_properties.h>

#include <android/log.h>

#include "gta4_init.h"
#include "gta4_vr_body_eye_logic.h"  // EYE: RDR1 CAMERA BODY on foot (VR menu CAMERA, default BODY)
#include "gta4_vr_body_dip_logic.h"  // DIP: BODY UNDER EYE (VR menu row body_dip, default ON)
#include "gta4_vr_body_logic.h"
#include "gta4_vr_camera.h"
#include "gta4_vr_car_rigid.h"  // KNOCK-DOWN VIEW (VR menu knock_view, default OFF)
#include "gta4_vr_car_seat_logic.h"  // CAR-CAMERA: SA seat latch / suspension Z / tilt (debug.gta4.vr_car_*)
#include "gta4_vr_carshadow_logic.h"  // The occupied vehicle for gta4_quest_shadow_moving
#include "gta4_vr_head_latch_logic.h"  // CAR HEAD LATCH (debug.gta4.vr_car_head_latch)
#include "gta4_vr_head_show.h"  // HEAD SHOW (VR menu head_show, default KNOCK-DOWN ONLY)
#include "gta4_vr_head_lock_link.h"  // Step 7W: head lock link (debug.gta4.vr_head_lock, default 0)
#include "gta4_vr_loco.h"  // debug.gta4.vr_loco (0 = this file's heading code unchanged)
#include "gta4_vr_loco_logic.h"  // HeadFlatLocal
#include "gta4_vr_player.h"
#include "gta4_vr_taa_hint_logic.h"  // TAA: the near-field hint (RDR1 1.0 m; 0.1 m parked)
#include "gta4_vr_turn_logic.h"  // VR parity C5: the right-stick turn (TURN MODEL OLD / RDR1, TURN SPEED, TURN IN CAR)
#include "gta4_vr_refl_turn_logic.h"  // WATER REFL TURN: the rendered view for the phase-17 builder
#include "quest_turn_diag.h"  // TDG turn diagnosis (quest/xr/xr_tdg.inc)
#include "xr_tdg_logic.h"  // quest_tdg counters
#include "quest_hitch.h"  // HCH hitch probe: the camera hook's interval + cutscene / car context
#include "quest_hud.h"
#include "quest_head.h"
#include "quest_stick_lift.h"  // VR parity C5: kGameAxisWalk (std only)
#include "quest_menu.h"
#include "xr_eye_logic.h"  // E0 follow-up: CameraEyeShift (the tagged left-eye shift)
#include "xr_sw_script.h"
#include "gta4_vr_room_logic.h"
#include "xr_cutscene_logic.h"  // VR-HUD3: RDR1 cutscene modes (Composer, CUTSCENES row, R3)
#include "quest_pace.h"  // PaceReadHeadPose (lockstep gate; debug.gta4.pace unset: one load)

void Gta4VrIkArmWatch(uint8_t* base);
// gta4_vr_ik.cpp, HEAD-HIDE H0: the head audit after the game's camera (debug.gta4.vr_head_audit; nothing else when
// off) and the ik_test 23 read-watch pause around our own head bone read.
void Gta4VrHeadAuditCamera(uint8_t* base, uint32_t session_changes, int session_state);
void Gta4VrIkWatchPause(bool pause);
void Gta4VrIkStats(float out[6]);
// gta4_vr_drive.cpp (driving): grab latch, wheel solver and feed A, every frame after the VR hands are published.
void Gta4VrDriveCamera(uint8_t* base, const gta4_quest_vr::VrHands& hands, bool first_person, const float head[3]);
// C2 WEAPON AIM (gta4_vr_weapon.cpp): settings every 500 ms + the cameras for the shot log (vr, game: 64 bytes right /
// front / up / pos as in the frame).
void Gta4VrWeaponFrame(uint8_t* base, const uint8_t* vr, const uint8_t* game, bool first_person, const float* basis9);
// gta4_vr_ghost.cpp (GHOST BENCH): T records (the car / ped / head of this frame), replay errors and the fallback
// apply point (debug.gta4.ghost_apply_at 1); idle: a clock read and two loads.
void Gta4VrGhostCamera(PPCContext& ctx, uint8_t* base, const quest_xr::HeadPose& head);
// VR BOOKMARKS (gta4_vr_bookmark.cpp): the held view of debug.gta4.bookmark_goto, and this frame's view.
bool Gta4VrBookmarkCameraHold(float* yaw_deg, float* pitch_deg);
// gta4_vr_sweep.cpp (CUTSWEEP): the scene monitor (one relaxed load unless a sweep scene runs) and the PLACE head-yaw
// pan rate (0 = none).
void Gta4VrSweepCamera(uint8_t* base);
float Gta4VrSweepPanRate();
void Gta4VrBookmarkCameraView(const float fwd[3], const float eye[3], const float hmd_q[4], bool head_valid,
                              bool first_person);

namespace {

uint32_t LoadU32(const uint8_t* base, uint32_t address) {
  uint32_t value;
  std::memcpy(&value, base + address, 4);
  return __builtin_bswap32(value);
}
float LoadF32(const uint8_t* base, uint32_t address) {
  const uint32_t bits = LoadU32(base, address);
  float value;
  std::memcpy(&value, &bits, 4);
  return value;
}
void StoreF32(uint8_t* base, uint32_t address, float value) {
  uint32_t bits;
  std::memcpy(&bits, &value, 4);
  bits = __builtin_bswap32(bits);
  std::memcpy(base + address, &bits, 4);
}

struct Vec3 {
  float x, y, z;
};
Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
Vec3 LoadVec(const uint8_t* base, uint32_t address) {
  return {LoadF32(base, address), LoadF32(base, address + 4), LoadF32(base, address + 8)};
}
void StoreVec(uint8_t* base, uint32_t address, Vec3 v) {  // w (+12) is kept
  StoreF32(base, address, v.x);
  StoreF32(base, address + 4, v.y);
  StoreF32(base, address + 8, v.z);
}

struct Quat {
  float x, y, z, w;
};
Quat operator*(Quat a, Quat b) {
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
          a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
          a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
Vec3 Rotate(Quat q, Vec3 v) {
  // v + 2w(q x v) + 2 q x (q x v)
  const Vec3 u{q.x, q.y, q.z};
  const Vec3 t{2.0f * (u.y * v.z - u.z * v.y), 2.0f * (u.z * v.x - u.x * v.z),
               2.0f * (u.x * v.y - u.y * v.x)};
  const Vec3 c{u.y * t.z - u.z * t.y, u.z * t.x - u.x * t.z, u.x * t.y - u.y * t.x};
  return v + t * q.w + c;
}
Quat AxisAngle(Vec3 axis, float radians) {
  const float s = std::sin(radians * 0.5f);
  return {axis.x * s, axis.y * s, axis.z * s, std::cos(radians * 0.5f)};
}

// first-person eye point, read with the others every 500 ms:
//   debug.gta4.vr_neck 0 (default) level eye offset + tracked HMD translation | 1 (offset turned by the headset AND the
//                      tracked translation: the neck swing counted twice)
//   debug.gta4.vr_eye_up_cm / vr_eye_fwd_cm          eye above / ahead of the head bone on foot (5 / 8)
//   debug.gta4.vr_car_eye_up_cm / vr_car_eye_fwd_cm  the same in a vehicle (default: the on-foot values)
//   debug.gta4.vr_lean_free_cm  6DoF lean radius (30; 60 in vr_lean_y 4, horizontal only)
//   debug.gta4.vr_relatch 1 (default) lean reference re-latched on an anchor change (vehicle in / out) and on a recenter
//                      jump | 0 (only when first person starts: up to 30 cm left over for good)
//   debug.gta4.vr_lean_y 4 (default) vertical free: the reference height is fixed at the (re)latch and never pulled,
//                      the radius limits the horizontal lean only (RDR1) | 1 (default) vertical lean in a 30 cm ball |
//                      0 none | 2 none in a vehicle | 3 in a vehicle the reference height follows the HMD (tau 2 s:
//                      nods kept, a lasting offset such as sitting down fades)
//   debug.gta4.vr_body_log 1 (default) GTA4Body line once a second | 0 off
// earlier:
//   debug.gta4.vr_car_head_latch 1 (default) in a vehicle the head point is latched in the vehicle's frame once the
//                      seat-in animation settles (the steering / lean / bob clips no longer move the eye; the HMD lean
//                      still applies on top) | 0 live animated head bone (the latch still runs as a shadow for the
//                      GTA4Body delta)
// CAR-CAMERA (port of the San Andreas VR mod, gta4_vr_car_seat_logic.h): debug.gta4.vr_car_seat 1 (default) SA
//   SeatLatch: the seated head captured in the vehicle's frame during a 2 s window
//                      after the seat-in (and after a reset serial bump: recenter), then FROZEN, no smoothing; the
//                      latch runs as a logged shadow | 0 the car head latch as before (vr_car_head_latch applies)
//   debug.gta4.vr_car_seat_capture_ms 2000 (0..10000; diagnostics only, SA's window is 2000)
//   debug.gta4.vr_car_seat_long 1 (default; OUR adaptation) a head candidate SA's car box refuses but inside |x| < 1.2,
//                      |y| < 12, -3 < z < 5 (bus / truck cab / big boat bridge) is captured instead of SA's +0.85 m
//                      vehicle fallback | 0 the strict SA box
//   debug.gta4.vr_car_zlimit 1 (default) SA suspension Z limiter on the seat point (kerbs clipped, hills followed) | 0 off
//   debug.gta4.vr_car_tilt -1 (default) follow the VR menu CAR VIEW (2 = LOCKED + TILT) | 0 force level | 1 force tilt
//   debug.gta4.vr_seat_height_cm / vr_seat_fwd_cm / vr_seat_side_cm 0 (-100..100) SA seat calibration (global value):
//                      height along the car's up, forward / side along the level view axes
// BODY-SCALE (RDR1 relatch events, SA RequestRecenter): debug.gta4.vr_recenter_event 1 (default) an XR reference-space
//   change (the Oculus recenter: LOCAL; Guardian: STAGE)
//                      re-latches the lean reference and bumps the car seat reset serial | 0 ignored
//   The VR menu WORLD AND HUD > RECENTER does the same (always). debug.gta4.vr_recenter_req <n>: a new value (> 0)
//   requests the menu recenter (unattended tests). The lean also re-latches after the HMD position was untracked for
//   more than 0.5 s (RDR1 Relatch::Loss: XR_SPACE_LOCATION_POSITION_TRACKED_BIT clear); the 20 cm jump detector stays
//   as the fallback.
//   debug.gta4.vr_lean_y_cap_cm 0 (default off; safety net, OUR adaptation, not in RDR1 / SA / VC): > 0 in vr_lean_y 4
//                      the vertical lean is capped at this many cm (the reference height is pulled beyond it)
struct Settings {
  int mode = 0;
  float fake_yaw = 0.0f, fake_pitch = 0.0f;
  int portal_probe = 0;
  int neck = 0;
  float eye_up_cm = 5.0f, eye_fwd_cm = 8.0f, car_eye_up_cm = 5.0f, car_eye_fwd_cm = 8.0f;
  float lean_free_cm = 30.0f;
  int relatch = 1, lean_y = gta4_vr_body::kLeanYDefault, body_log = 1;
  int recenter_event = 1;  // BODY-SCALE: debug.gta4.vr_recenter_event
  int car_head_latch = 1;
  int car_seat = 1, car_zlimit = 1, car_tilt = -1;
  int car_seat_long = 1;      // debug.gta4.vr_car_seat_long
  float lean_y_cap_cm = 0.0f;  // debug.gta4.vr_lean_y_cap_cm (0 off)
  float seat_capture_ms = 2000.0f;
  float seat_height_cm = 0.0f, seat_fwd_cm = 0.0f, seat_side_cm = 0.0f;
};
float PropertyFloat(const char* name, float fallback = 0.0f) {
  char text[PROP_VALUE_MAX] = {};
  return __system_property_get(name, text) > 0 ? std::strtof(text, nullptr) : fallback;
}
Settings ReadSettings() {
  static std::atomic<int64_t> next{0};
  static std::atomic<int> mode{0};
  static std::atomic<float> yaw{0.0f}, pitch{0.0f};
  static std::atomic<int> portal_probe{0};
  static std::atomic<int> neck{0}, relatch{1}, lean_y{gta4_vr_body::kLeanYDefault}, body_log{1}, car_head_latch{1};
  static std::atomic<int> recenter_event{1};
  static std::atomic<float> eye_up{5.0f}, eye_fwd{8.0f}, car_eye_up{5.0f}, car_eye_fwd{8.0f}, lean_free{30.0f};
  static std::atomic<int> car_seat{1}, car_zlimit{1}, car_tilt{-1}, car_seat_long{1};
  static std::atomic<float> lean_y_cap{0.0f};
  static std::atomic<float> seat_capture{2000.0f}, seat_height{0.0f}, seat_fwd{0.0f}, seat_side{0.0f};
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  if (now >= next.load(std::memory_order_relaxed)) {
    next.store(now + 500, std::memory_order_relaxed);
    mode.store(int(PropertyFloat("debug.gta4.vr_cam", 1.0f)), std::memory_order_relaxed);
    yaw.store(PropertyFloat("debug.gta4.vr_fake_yaw"), std::memory_order_relaxed);
    pitch.store(PropertyFloat("debug.gta4.vr_fake_pitch"), std::memory_order_relaxed);
    const float probe = PropertyFloat("debug.gta4.portal_probe");
    portal_probe.store(probe > 0 && probe <= 15 ? int(probe) : 0, std::memory_order_relaxed);
    neck.store(int(PropertyFloat("debug.gta4.vr_neck", 0.0f)), std::memory_order_relaxed);
    const float up = std::clamp(PropertyFloat("debug.gta4.vr_eye_up_cm", 5.0f), -20.0f, 30.0f);
    const float fwd = std::clamp(PropertyFloat("debug.gta4.vr_eye_fwd_cm", 8.0f), -20.0f, 30.0f);
    eye_up.store(up, std::memory_order_relaxed);
    eye_fwd.store(fwd, std::memory_order_relaxed);
    car_eye_up.store(std::clamp(PropertyFloat("debug.gta4.vr_car_eye_up_cm", up), -20.0f, 30.0f),
                     std::memory_order_relaxed);
    car_eye_fwd.store(std::clamp(PropertyFloat("debug.gta4.vr_car_eye_fwd_cm", fwd), -20.0f, 30.0f),
                      std::memory_order_relaxed);
    relatch.store(int(PropertyFloat("debug.gta4.vr_relatch", 1.0f)), std::memory_order_relaxed);
    const int ly = int(PropertyFloat("debug.gta4.vr_lean_y", float(gta4_vr_body::kLeanYDefault)));
    lean_y.store(ly, std::memory_order_relaxed);
    lean_free.store(
        std::clamp(PropertyFloat("debug.gta4.vr_lean_free_cm", gta4_vr_body::LeanFreeDefaultCm(ly)), 0.0f, 200.0f),
        std::memory_order_relaxed);
    recenter_event.store(PropertyFloat("debug.gta4.vr_recenter_event", 1.0f) != 0.0f ? 1 : 0,
                         std::memory_order_relaxed);
    {  // BODY-SCALE: debug.gta4.vr_recenter_req <n> (unattended tests): a new value > 0 = the VR menu RECENTER
      static int last_req = -1;
      const int req = int(PropertyFloat("debug.gta4.vr_recenter_req", 0.0f));
      if (last_req >= 0 && req != last_req && req > 0) quest_xr::RequestRecenter();
      last_req = req;
    }
    body_log.store(int(PropertyFloat("debug.gta4.vr_body_log", 1.0f)), std::memory_order_relaxed);
    car_head_latch.store(PropertyFloat("debug.gta4.vr_car_head_latch", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    car_seat.store(PropertyFloat("debug.gta4.vr_car_seat", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    seat_capture.store(std::clamp(PropertyFloat("debug.gta4.vr_car_seat_capture_ms", 2000.0f), 0.0f, 10000.0f),
                       std::memory_order_relaxed);
    car_zlimit.store(PropertyFloat("debug.gta4.vr_car_zlimit", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    car_seat_long.store(PropertyFloat("debug.gta4.vr_car_seat_long", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    lean_y_cap.store(std::clamp(PropertyFloat("debug.gta4.vr_lean_y_cap_cm", 0.0f), 0.0f, 200.0f),
                     std::memory_order_relaxed);
    {
      const int t = int(PropertyFloat("debug.gta4.vr_car_tilt", -1.0f));
      car_tilt.store(t == 0 || t == 1 ? t : -1, std::memory_order_relaxed);
    }
    seat_height.store(std::clamp(PropertyFloat("debug.gta4.vr_seat_height_cm", 0.0f), -100.0f, 100.0f),
                      std::memory_order_relaxed);
    seat_fwd.store(std::clamp(PropertyFloat("debug.gta4.vr_seat_fwd_cm", 0.0f), -100.0f, 100.0f),
                   std::memory_order_relaxed);
    seat_side.store(std::clamp(PropertyFloat("debug.gta4.vr_seat_side_cm", 0.0f), -100.0f, 100.0f),
                    std::memory_order_relaxed);
  }
  Settings s;
  s.mode = mode.load(std::memory_order_relaxed);
  s.fake_yaw = yaw.load(std::memory_order_relaxed);
  s.portal_probe = portal_probe.load(std::memory_order_relaxed);
  s.fake_pitch = pitch.load(std::memory_order_relaxed);
  s.neck = neck.load(std::memory_order_relaxed);
  s.eye_up_cm = eye_up.load(std::memory_order_relaxed);
  s.eye_fwd_cm = eye_fwd.load(std::memory_order_relaxed);
  s.car_eye_up_cm = car_eye_up.load(std::memory_order_relaxed);
  s.car_eye_fwd_cm = car_eye_fwd.load(std::memory_order_relaxed);
  s.lean_free_cm = lean_free.load(std::memory_order_relaxed);
  s.relatch = relatch.load(std::memory_order_relaxed);
  s.lean_y = lean_y.load(std::memory_order_relaxed);
  s.recenter_event = recenter_event.load(std::memory_order_relaxed);
  s.body_log = body_log.load(std::memory_order_relaxed);
  s.car_head_latch = car_head_latch.load(std::memory_order_relaxed);
  s.car_seat = car_seat.load(std::memory_order_relaxed);
  s.seat_capture_ms = seat_capture.load(std::memory_order_relaxed);
  s.car_zlimit = car_zlimit.load(std::memory_order_relaxed);
  s.car_seat_long = car_seat_long.load(std::memory_order_relaxed);
  s.lean_y_cap_cm = lean_y_cap.load(std::memory_order_relaxed);
  s.car_tilt = car_tilt.load(std::memory_order_relaxed);
  s.seat_height_cm = seat_height.load(std::memory_order_relaxed);
  s.seat_fwd_cm = seat_fwd.load(std::memory_order_relaxed);
  s.seat_side_cm = seat_side.load(std::memory_order_relaxed);
  return s;
}

// CViewport owners of the screen camera (gta4_aspect_policy.h ScreenCameraOwner).
bool IsScreenCamera(const uint8_t* base, uint32_t owner) {
  const uint32_t vtable = LoadU32(base, owner);
  return vtable == 0x820B9284 || vtable == 0x820212F4 || vtable == 0x820BCB40;
}

constexpr uint32_t kFrame = 16;           // camFrame inside the camera object
constexpr uint32_t kOwner = 420;          // CViewport* of the camera
constexpr uint32_t kGameplayCopy = 1200;  // CViewport copy of the frame
constexpr uint32_t kVectorsSize = 64;     // right, front, up, pos (with w)
constexpr uint32_t kFrameFov = 80;        // vertical FOV in degrees

// VR render aspect for the aspect hooks; 0 = the game's own.
std::atomic<float> vr_aspect{0.0f};

// CAR HEAD LATCH (debug.gta4.vr_car_head_latch; camera hook only, the thread of the head smoothing statics): the
// latch state machine, the live-vs-latch delta statistics of the GTA4Body line, and the lean's recenter (re-latch on
// the next camera frame: the lean runs after the head point is built).
gta4_vr_head::LatchState g_car_head;
gta4_vr_head::DeltaP95 g_car_head_delta;
bool g_car_head_recenter = false;
bool g_car_head_busy = false;  // the get-in task 734 ran on the last camera frame (GTA4Body line)
// CAR-CAMERA (camera hook only): the SA seat latch and suspension Z limiter (gta4_vr_car_seat_logic.h), this frame's
// seat result for the GTA4Body car line, the vehicle speed (from the anchor's motion between camera frames) and the
// entry time (the player's task ids are logged for 3 s after the anchor becomes a vehicle: plan M2).
gta4_vr_seat::SeatState g_seat;
gta4_vr_seat::SuspensionZ g_zlim;
gta4_vr_seat::SeatOut g_seat_out;
float g_zlim_err = 0.0f;
float g_car_speed = 0.0f;
// TAA (gta4_vr_taa_hint_logic.h): the near-field hint's parked / moving state.
gta4_vr_taa::NearHint g_taa_near;
// BODY-SCALE (camera hook only): the recenter epoch (XR reference-space change + VR menu RECENTER), the HMD
// tracking-loss timer (RDR1 Relatch::Loss), the last lean re-latch for the GTA4Body line, and the ped root above the
// lowest skeleton bone (on foot; NaN until measured) for the absolute eye height.
gta4_vr_body::RecenterEpoch g_recenter;
gta4_vr_body::TrackLoss g_track_loss;
gta4_vr_body::Relatch g_lean_last = gta4_vr_body::Relatch::kNone;
// Step 7W: lean re-latches counted for the head lock (only while gta4_vr_headlock_link::g_on).
uint32_t g_lock_relatch = 0;
float g_lean_last_was = 0.0f, g_lean_last_was_y = 0.0f;
float g_root_above_ground = NAN;
double NowMsF() {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
bool GuestPtr(uint32_t p) { return p >= 0x10000u && p < 0xF0000000u; }
// The player's task ids in *(ped+540)+736 (the list gta4_vr_loco HasTask walks: node +4 id, +12 next), at most max.
int TaskIds(const uint8_t* base, uint32_t ped, int32_t* out, int max) {
  int n = 0;
  if (!GuestPtr(ped)) return 0;
  const uint32_t tasks = LoadU32(base, ped + 540);
  if (!GuestPtr(tasks)) return 0;
  uint32_t node = LoadU32(base, tasks + 736);
  for (int guard = 0; GuestPtr(node) && guard < 64 && n < max; ++guard) {
    out[n++] = int32_t(LoadU32(base, node + 4));
    node = LoadU32(base, node + 12);
  }
  return n;
}
// BODY-SCALE (plan: "once per session, root above the foot bones"): the ped position's height above the LOWEST bone of
// the player's skeleton (world matrices at *(skeleton+20), 64 bytes each, translation z at +56; bone count = u16 at
// *(skeleton+4)+20, clamped 1..256 as gta4_vr_ik.cpp ApplyBodyYaw). The foot / toe bone ids are not known (bone_scan
// gives ids without names), so the lowest bone stands for the sole: a toe bone sits a few cm above the ground, the
// result is a lower bound of the root height by that much. NaN when the skeleton is not readable. *count = bones read.
float RootAboveLowestBone(const uint8_t* base, float root_z, uint32_t* count, int32_t* lowest) {
  *count = 0;
  *lowest = -1;
  const uint32_t skeleton = gta4_quest_vr::g_player_skeleton.load(std::memory_order_relaxed);
  if (!GuestPtr(skeleton)) return NAN;
  const uint32_t globals = LoadU32(base, skeleton + 20);
  const uint32_t data = LoadU32(base, skeleton + 4);
  if (!GuestPtr(globals) || !GuestPtr(data)) return NAN;
  uint16_t raw;
  std::memcpy(&raw, base + data + 20, 2);
  raw = __builtin_bswap16(raw);
  const uint32_t n = std::min<uint32_t>(raw, 256u);
  if (n < 1) return NAN;
  float min_z = INFINITY;
  for (uint32_t i = 0; i < n; ++i) {
    const float z = LoadF32(base, globals + i * 64u + 56u);
    if (std::isfinite(z) && std::fabs(z - root_z) < 3.0f && z < min_z) {
      min_z = z;
      *lowest = int32_t(i);
    }
  }
  *count = n;
  return std::isfinite(min_z) ? root_z - min_z : NAN;
}
// cm for the log; -1 (no samples in the window) stays -1
float CmOrNeg(float m) { return m < 0.0f ? -1.0f : m * 100.0f; }

// head-point smoothing (camera hook only), shared by the on-foot and the car path (split): exponential with the
// path's tau; an anchor change, a frame change (vr_head_frame: ped axes <-> world axes) or a jump > 0.6 m (sum of
// |d|) starts over at the input (the rule).
struct HeadSmooth {
  float s[3] = {};
  uint32_t entity = 0;
  bool world = false;
  void Step(const float l[3], uint32_t anchor_entity, bool world_axes, float dt, float tau) {
    const float jump = std::fabs(l[0] - s[0]) + std::fabs(l[1] - s[1]) + std::fabs(l[2] - s[2]);
    if (entity != anchor_entity || world != world_axes || jump > 0.6f) {
      for (int i = 0; i < 3; ++i) s[i] = l[i];
      entity = anchor_entity;
      world = world_axes;
    } else {
      const float k = 1.0f - std::exp(-dt / tau);
      for (int i = 0; i < 3; ++i) s[i] += (l[i] - s[i]) * k;
    }
  }
};

// (plan risk 11): the on-foot eye's head-bone arc. Per GTA4Loco line (1 s): the horizontal range of the head offset
// used for the eye (world axes when vr_head_frame >= 1: the swing of the turned head bone around the ped) and the range
// of the HMD's own yaw in LOCAL space (head-only turns, the stick turn excluded). A head-only turn of T deg with the
// body yaw on should show arc ~ 2 * 8.5 cm * sin(T / 2) (frame 1) and ~0 (frame 2 / vr_body_yaw 0).
struct HeadArc {
  float min_x = 1e9f, max_x = -1e9f, min_y = 1e9f, max_y = -1e9f;
  float yaw0 = 0.0f, yaw_min = 0.0f, yaw_max = 0.0f;
  uint32_t n = 0;
  void Step(const float l[3], float hmd_yaw) {
    if (!(std::isfinite(l[0]) && std::isfinite(l[1]) && std::isfinite(hmd_yaw))) return;
    if (n == 0) yaw0 = hmd_yaw;
    const float y = std::remainder(hmd_yaw - yaw0, 6.2831853f);
    min_x = std::min(min_x, l[0]);
    max_x = std::max(max_x, l[0]);
    min_y = std::min(min_y, l[1]);
    max_y = std::max(max_y, l[1]);
    yaw_min = n ? std::min(yaw_min, y) : y;
    yaw_max = n ? std::max(yaw_max, y) : y;
    ++n;
  }
  // cm of horizontal range (the diagonal of the box), deg of HMD yaw range; resets
  void Take(float* arc_cm, float* yaw_deg, uint32_t* samples) {
    *samples = n;
    *arc_cm = n ? std::hypot(max_x - min_x, max_y - min_y) * 100.0f : -1.0f;
    *yaw_deg = n ? (yaw_max - yaw_min) * 57.2957795f : -1.0f;
    *this = HeadArc{};
  }
};
HeadArc g_head_arc;  // camera hook only

// ---- EYE: RDR1 CAMERA BODY on foot (gta4_vr_body_eye_logic.h) ----
//   VR menu WORLD > CAMERA (row "camera_mode": BODY default = RDR1 VrSettings.h:79, HEAD = the animated head bone as
//   before); debug.gta4.vr_camera_mode 0 / 1, when set, wins. BODY: the on-foot eye = the ped origin + the calibrated eye
//   height (RDR1 AUTO: the head joint above the origin, averaged standing still), crouch drop, ragdoll filter; the eye
//   offset and the HMD lean on top as before. The car path is unchanged (only the get-out, below).
//   debug.gta4.vr_eye_height_cm <cm>  > 0: fixed eye height above the ped origin (RDR1 EYE HEIGHT), else AUTO
//   debug.gta4.vr_eye_log 0           no GTA4VR "eye" line (default 1, every 5 s)
//   DIP (gta4_vr_body_dip_logic.h): VR menu WORLD > BODY UNDER EYE (row "body_dip", OFF / ON, default ON): the head
//   lock also shifts the body vertically so the head joint stays at this camera's steady head height (the clip's dip no
//   longer drops the collapsed neck away from the eye). debug.gta4.vr_body_dip 0 / 1 wins; debug.gta4.vr_body_dip_cm
//   <1..40> the limit (default 15 cm, RDR1 ride steady).
struct EyeSettings {
  gta4_vr_bodyeye::Mode mode = gta4_vr_bodyeye::Mode::kBody;
  float fixed_m = 0.0f;
  bool log = true;
  bool dip = true;
  float dip_max_m = gta4_vr_bodydip::kMaxM;
  bool head_steady = true;  // VR FIX: CAMERA HEAD height = the BODY rig's steady eye (vr_head_steady_z 0: old)
};
EyeSettings ReadEyeSettings() {
  static EyeSettings cached;
  static int64_t next_ms = 0;
  const int64_t now_ms = int64_t(NowMsF());
  if (now_ms < next_ms) return cached;
  next_ms = now_ms + 500;
  char text[PROP_VALUE_MAX] = {};
  const bool prop_set = __system_property_get("debug.gta4.vr_camera_mode", text) > 0;
  cached.mode = gta4_vr_bodyeye::ResolveMode(prop_set, prop_set ? std::atoi(text) : 0,
                                             quest_xr::menu::Setting("camera_mode", 0));
  cached.fixed_m = std::clamp(PropertyFloat("debug.gta4.vr_eye_height_cm", 0.0f), 0.0f, 300.0f) * 0.01f;
  cached.log = PropertyFloat("debug.gta4.vr_eye_log", 1.0f) != 0.0f;
  {  // VR FIX (gta4_vr_body_eye_logic.h HeadSteady): debug.gta4.vr_head_steady_z 0 = the old animated HEAD
    char hs[PROP_VALUE_MAX] = {};
    const bool hs_set = __system_property_get("debug.gta4.vr_head_steady_z", hs) > 0;
    cached.head_steady = gta4_vr_bodyeye::ResolveHeadSteadyZ(hs_set, hs_set ? std::atoi(hs) : 1);
  }
  {
    char dip[PROP_VALUE_MAX] = {};
    const bool dip_set = __system_property_get("debug.gta4.vr_body_dip", dip) > 0;
    cached.dip = gta4_vr_bodydip::ResolveOn(dip_set, dip_set ? std::atoi(dip) : 1,
                                            quest_xr::menu::Setting("body_dip", 1));
    cached.dip_max_m = gta4_vr_bodydip::ResolveMaxM(PropertyFloat("debug.gta4.vr_body_dip_cm", 0.0f));
  }
  return cached;
}
gta4_vr_bodyeye::Rig g_body_eye;  // camera hook only
gta4_vr_bodyeye::Bob g_eye_bob;   // camera hook only (5 s window)
gta4_vr_bodyeye::HeadSteady g_head_steady;  // camera hook only (VR FIX: CAMERA HEAD steady height)
struct EyeStats {                 // camera hook only (5 s window)
  uint32_t body = 0, head = 0, car = 0, car_out_live = 0, filtered = 0, no_head = 0, crouch = 0;
  int64_t last_ns = 0;            // RDR1 dt rule (min(real, 0.1), 0 on the first step)
  // the previous camera frame's head point (before the eye offset): BODY soft-starts from it after another path
  bool prev_valid = false, prev_body = false;
  uint32_t prev_anchor = 0;
  uint64_t calls = 0, prev_call = 0;  // screen-camera frames; prev counts only from the frame right before
  float prev[3] = {};
  float last_eye = 0.0f, last_head_up = 0.0f;
  const char* last_src = "-";
  // DIP: this frame's steady head height (SteadyUp) for the head lock's Sample (steady_call == calls: fresh)
  bool steady_ok = false;
  float steady_up = 0.0f;
  uint64_t steady_call = 0;
};
EyeStats g_eye;
void EyeLog(const EyeSettings& es) {
  static auto next = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  const auto now = std::chrono::steady_clock::now();
  if (now < next) return;
  next = now + std::chrono::seconds(5);
  if (es.log) {
    const gta4_vr_bodyeye::Bob& b = g_eye_bob;
    __android_log_print(
        ANDROID_LOG_WARN, "GTA4VR",
        "eye mode %s src %s eye %.1f cm above ped (head %.1f) cal %d %.1f n %llu | crouch %d drop %.1f cm | lock on %d "
        "body %d | bob eye v %.1f h %.1f sd %.2f cm (n %u) head v %.1f h %.1f sd %.2f cm (n %u) | frames body %u head %u "
        "car %u exit-live %u filt %u nohead %u soft %llu | head steady %d w %.2f frames %llu joint %llu",
        gta4_vr_bodyeye::ModeName(es.mode), g_eye.last_src, g_eye.last_eye * 100.0f, g_eye.last_head_up * 100.0f,
        int(g_body_eye.calibrated()), g_body_eye.calibration() * 100.0f,
        (unsigned long long)g_body_eye.calibration_samples, int(g_body_eye.crouched()),
        g_body_eye.crouchDrop() * 100.0f, int(gta4_vr_headlock_link::g_on.load(std::memory_order_relaxed)),
        int(gta4_vr_bodyeye::g_body.load(std::memory_order_relaxed)), b.eye.VertCm(), b.eye.HorizCm(), b.eye.SdCm(),
        b.eye.n, b.head.VertCm(), b.head.HorizCm(), b.head.SdCm(), b.head.n, g_eye.body, g_eye.head, g_eye.car,
        g_eye.car_out_live, g_eye.filtered, g_eye.no_head, (unsigned long long)g_body_eye.soft_starts,
        int(es.head_steady), g_head_steady.w, (unsigned long long)g_head_steady.steady_frames,
        (unsigned long long)g_head_steady.joint_frames);
  }
  g_eye_bob.Reset();
  g_head_steady.steady_frames = g_head_steady.joint_frames = 0;
  g_eye.body = g_eye.head = g_eye.car = g_eye.car_out_live = g_eye.filtered = g_eye.no_head = g_eye.crouch = 0;
}

}  // namespace

namespace gta4_quest_vr {
std::optional<double> CameraAspect() {
  const float aspect = vr_aspect.load(std::memory_order_relaxed);
  if (aspect > 0.0f) return double(aspect);
  return std::nullopt;
}
}  // namespace gta4_quest_vr

// IK groundwork: setprop debug.gta4.ik_test 1 lifts the player's right hand
// world matrix (crSkeleton+20, 64 bytes per bone) by 30 cm after the camera
// hook: a lifted hand in the frame means the skeleton is final here.
void IkTimingTest(PPCContext& ctx, uint8_t* base) {
  static std::atomic<int64_t> next{0};
  static std::atomic<bool> on{false};
  static std::atomic<uint32_t> array_offset{20};
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  if (now >= next.load(std::memory_order_relaxed)) {
    next.store(now + 1000, std::memory_order_relaxed);
    const int mode = int(PropertyFloat("debug.gta4.ik_test"));
    // Only the three lift modes 10..12 write. ik_test 13+ are measure tests in gta4_vr_ik.cpp (13..24): in
    // earlier versions they also lifted the hand LOCALS (+12 array, 0.3 on bone 57's float 14) on every camera
    // hook.
    on.store(mode >= 10 && mode <= 12, std::memory_order_relaxed);
    array_offset.store(mode == 10 ? 20u : mode == 11 ? 16u : 12u, std::memory_order_relaxed);
  }
  if (!on.load(std::memory_order_relaxed)) return;
  const uint32_t ped =
      gta4_quest_vr::PedPointer(base, gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed));
  if (!ped) return;
  const PPCContext saved = ctx;
  ctx.r1.u32 = ((ctx.r1.u32 - 1024u) & ~15u) - 256u;
  ctx.r3.u32 = ped;
  sub_8217DB60(ctx, base);
  const uint32_t skeleton = ctx.r3.u32;
  int32_t index = -1;
  if (skeleton) {
    ctx.r3.u32 = LoadU32(base, skeleton + 4);
    ctx.r4.u32 = 1232;  // right hand
    sub_8247DD10(ctx, base);
    index = int32_t(ctx.r3.u32);
  }
  ctx = saved;
  if (!skeleton || index < 0 || (index & 0xFFFF) == 0xFFFF) return;
  // ik_test 10: world (+20), 11: +16, 12: +12 array; translation +0.3 in z.
  const uint32_t array = LoadU32(base, skeleton + array_offset.load(std::memory_order_relaxed));
  if (!array) return;
  const uint32_t matrix = array + uint32_t(index) * 64u;
  StoreF32(base, matrix + 56, LoadF32(base, matrix + 56) + 0.3f);
}

// Final camera -> screen grcViewport (see header comment).
// VR locomotion (first person, on foot; VR menu WORLD AND HUD), after the
// an earlier port (own view yaw) and RDR1 VR (head-relative stick):
//  - the view basis has its own yaw on foot, changed only by the right stick
//    (TURN: snap 30 / 45 deg or smooth); the game's follow camera, which swings
//    behind the ped as he turns, no longer rotates the world in the headset;
//  - MOVE DIRECTION HEAD: quest_xr turns the left stick the game sees by the
//    head yaw plus (view yaw - game camera yaw), so the game's own desired
//    heading points where the player looks;
//  - BODY TURN FAST: the ped's current heading (CPed+2544, radians, forward =
//    (-sin h, cos h)) follows that direction at 720 deg/s through
//    SET_CHAR_HEADING's setter (sub_825BB0E8: handle, degrees; sets +2544,
//    +2548 and the entity matrix), and the desired heading (+2548) is the
//    target: no turn-in-place / start-turn animation arcs.
// Returns the view basis forward (Z-up, unit); the game camera's when off.
// VR parity C5: the right-stick turn goes through gta4_vr_turn::TurnStep. TURN MODEL OLD (the menu default) = the
// arithmetic below unchanged; RDR1 = RDR1 VR's smooth (renormalised dead zone 0.15, dt <= 50 ms, TURN SPEED) and snap
// (neutral after a context change).
//   debug.gta4.vr_turn_model 0|1   OLD / RDR1 (else the VR menu row TURN MODEL)
//   debug.gta4.vr_turn_speed 30..360  RDR1 smooth deg/s (else the VR menu row TURN SPEED, 150)
//   debug.gta4.vr_turn_car 0|1     TURN IN CAR (else the VR menu row; OFF = the right stick X stays the game's)
//   debug.gta4.vr_turn_log 0|1     GTA4Turn line once a second while the turn runs (default 1)
//   debug.gta4.vr_turn_style 0|1|2 SNAP 30 / SNAP 45 / SMOOTH (else the VR menu row TURN (RIGHT STICK); unattended tests)
// TURN IN CAR (C5, RDR1 riding analogue GameXr.cpp:4083-4098): with CAR VIEW LOCKED / LOCKED + TILT, first person, in a
// vehicle, the right stick X turns the view around the seat (a yaw offset on the car's locked basis, kept until the
// player leaves the vehicle) instead of reaching the game (quest_xr::SetRightStickTurn).
struct TurnSettings {
  gta4_vr_turn::Model model = gta4_vr_turn::Model::kOld;
  float rate = gta4_vr_turn::kDefaultRate;
  bool car = false, log = true;
  int style_row = 0;  // TURN (RIGHT STICK) row index
};
TurnSettings ReadTurnSettings() {
  static TurnSettings cached;
  static int64_t next_ms = 0;
  const int64_t now_ms = int64_t(NowMsF());
  if (now_ms < next_ms) return cached;
  next_ms = now_ms + 500;
  char text[PROP_VALUE_MAX] = {};
  const int model = __system_property_get("debug.gta4.vr_turn_model", text) > 0
                        ? std::atoi(text)
                        : quest_xr::menu::Setting("turn_model", 0);
  cached.model = model == 1 ? gta4_vr_turn::Model::kRdr1 : gta4_vr_turn::Model::kOld;
  if (__system_property_get("debug.gta4.vr_turn_speed", text) > 0) {
    cached.rate = gta4_vr_turn::RateFromSetting(true, std::strtof(text, nullptr));
  } else {
    cached.rate = gta4_vr_turn::RateFromSetting(true, float(quest_xr::menu::Setting("turn_speed", 150)));
  }
  cached.car = (__system_property_get("debug.gta4.vr_turn_car", text) > 0 ? std::atoi(text)
                                                                           : quest_xr::menu::Setting("turn_car", 0)) == 1;
  cached.log = PropertyFloat("debug.gta4.vr_turn_log", 1.0f) != 0.0f;
  cached.style_row = __system_property_get("debug.gta4.vr_turn_style", text) > 0 ? std::clamp(std::atoi(text), 0, 2)
                                                                                 : quest_xr::menu::Setting("turn", 0);
  return cached;
}
gta4_vr_turn::TurnState g_turn;      // camera hook thread only
uint64_t g_turn_epoch = 0;           // activation epoch (SnapIdentity): foot or car turn started
float g_car_turn_yaw = 0.0f;         // TURN IN CAR: the offset on the car's locked basis (radians), 0 when off
const char* g_turn_where = "off";    // GTA4Turn: foot / car / off
float g_tdg_turn = 0.0f;             // TDG: the right-stick yaw applied this camera frame (radians)
uint64_t TurnNowNs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}
// The yaw change of this camera frame for the right stick (both the foot and the car turn).
float TurnDelta(const TurnSettings& ts, float rx, float old_dt) {
  gta4_vr_turn::TurnIn in;
  in.model = ts.model;
  in.style = gta4_vr_turn::StyleFromRow(ts.style_row);
  in.rx = rx;
  in.rate_deg = ts.rate;
  in.old_dt = old_dt;
  in.now_ns = TurnNowNs();
  in.eligible = !quest_xr::menu::Visible();
  in.id.ped = gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed);
  in.id.epoch = g_turn_epoch;
  in.id.reference = uint64_t(g_recenter.epoch) + 1u;
  return gta4_vr_turn::TurnStep(g_turn, in);
}
void TurnLog(const TurnSettings& ts, float rx) {
  static auto next = std::chrono::steady_clock::now();
  static auto last = next;
  const auto now = std::chrono::steady_clock::now();
  if (!ts.log || now < next) return;
  const float secs = std::chrono::duration<float>(now - last).count();
  next = now + std::chrono::seconds(1);
  last = now;
  const double deg = g_turn.applied_rad * (180.0 / 3.14159265358979);
  __android_log_print(ANDROID_LOG_WARN, "GTA4Turn",
                      "turn %s model %s style %d rate %.0f rx %.2f mag %.3f | applied %.2f deg in %.2f s = %.1f deg/s | "
                      "samples %llu smooth %llu snaps %llu refused %llu armed %d epoch %llu car_yaw %.1f",
                      g_turn_where, ts.model == gta4_vr_turn::Model::kRdr1 ? "RDR1" : "OLD",
                      ts.style_row, ts.rate, rx, gta4_vr_turn::SmoothMagnitude(rx), deg, secs,
                      secs > 0.0f ? deg / secs : 0.0, (unsigned long long)g_turn.samples,
                      (unsigned long long)g_turn.smooth_frames, (unsigned long long)g_turn.snaps,
                      (unsigned long long)g_turn.refused, int(g_turn.snap.armed()), (unsigned long long)g_turn_epoch,
                      g_car_turn_yaw * (180.0f / 3.14159265f));
  g_turn.applied_rad = 0.0;
  g_turn.samples = g_turn.smooth_frames = g_turn.snaps = g_turn.refused = 0;
}
Vec3 Locomotion(PPCContext& ctx, uint8_t* base, bool first_person, Vec3 cam_front, Quat q, bool car_locked = false) {
  using namespace gta4_quest_vr;
  constexpr float kPi = 3.14159265f;
  static bool active = false, car_active = false;
  static float track = 0.0f;
  static auto last = std::chrono::steady_clock::now();
  const auto now = std::chrono::steady_clock::now();
  const float dt = std::clamp(std::chrono::duration<float>(now - last).count(), 0.0f, 0.1f);
  last = now;
  g_tdg_turn = 0.0f;  // TDG
  float sticks[4];
  quest_xr::Sticks(sticks);
  const bool on = first_person && FootOrSwimVr() &&
                  quest_xr::menu::Setting("move_dir", 1) == 1;
  const float cam_yaw = std::atan2(cam_front.y, cam_front.x);
  {  // once a second: the gate and the ped's headings (tests)
    static auto next_log = now;
    if (now >= next_log) {
      next_log = now + std::chrono::seconds(1);
      const uint32_t p = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
      // LOCO-BACKWARD: the visible body yaw of the last skeleton update: by = the applied yaw (deg), w = its
      // weight, frz / brk / lat = frozen / breakaway / pitch latched, gate = the GateBodyYaw bits (0 open), hb_vis
      // = head - visible body (deg), hb_caps = head - capsule (heading + 90 deg), hl = g_head_local r / f (cm;
      // world axes when hframe 1: x / y) for the head-bone arc (plan risk 11).
      const Vec3 lf = Rotate(q, {0.0f, 0.0f, -1.0f});
      const Vec3 lr{cam_front.y, -cam_front.x, 0.0f};
      const Vec3 hw = lr * lf.x + cam_front * (-lf.z);
      const bool hw_ok = hw.x * hw.x + hw.y * hw.y > 0.04f;
      const float head_yaw = std::atan2(hw.y, hw.x);
      const float vis = g_body_vis_yaw.load(std::memory_order_relaxed);
      const float heading = p ? LoadF32(base, p + 2544) : NAN;
      const float hb_vis = hw_ok && std::isfinite(vis) ? std::remainder(head_yaw - vis, 2.0f * kPi) * (180.0f / kPi) : NAN;
      const float hb_caps = hw_ok && std::isfinite(heading)
                                ? std::remainder(head_yaw - (heading + 0.5f * kPi), 2.0f * kPi) * (180.0f / kPi)
                                : NAN;
      const uint32_t bf = g_body_yaw_flags.load(std::memory_order_relaxed);
      float arc_cm = -1.0f, arc_yaw = -1.0f;
      uint32_t arc_n = 0;
      g_head_arc.Take(&arc_cm, &arc_yaw, &arc_n);
      __android_log_print(ANDROID_LOG_WARN, "GTA4Loco",
                          "fp %d on foot %d stick %.2f %.2f r %.2f heading %.3f desired %.3f "
                          "view yaw %.3f cam yaw %.3f head %d | body yaw by %.0f w %.2f frz %d brk %d lat %d gate %x "
                          "bones %u hb_vis %.0f hb_caps %.0f hl r %.1f f %.1f hframe %d | arc %.1f cm over hmd yaw %.0f "
                          "deg (n %u)",
                          int(first_person), int(g_on_foot.load(std::memory_order_relaxed)),
                          sticks[0], sticks[1], sticks[2], p ? LoadF32(base, p + 2544) : 0.0f,
                          p ? LoadF32(base, p + 2548) : 0.0f, active ? track : cam_yaw, cam_yaw,
                          int(g_head_collapsed.load(std::memory_order_relaxed)),
                          g_body_yaw_deg.load(std::memory_order_relaxed),
                          g_body_yaw_weight.load(std::memory_order_relaxed), int((bf & 1u) != 0), int((bf & 2u) != 0),
                          int((bf & 4u) != 0), g_body_yaw_gate.load(std::memory_order_relaxed),
                          g_body_yaw_bones.load(std::memory_order_relaxed), hb_vis, hb_caps,
                          g_head_local[0].load(std::memory_order_relaxed) * 100.0f,
                          g_head_local[1].load(std::memory_order_relaxed) * 100.0f,
                          int(g_head_local_world.load(std::memory_order_relaxed)), arc_cm, arc_yaw, arc_n);
    }
  }
  const TurnSettings ts = ReadTurnSettings();
  if (!on) {
    active = false;
    quest_xr::SetStickHeadRelative(false, 0.0f);
    if (gta4_vr_loco::Mode() != 0) gta4_vr_loco::PublishView(false, 0.0f, 0.0f, false);  // H1/H2 gate shut
    // C5 TURN IN CAR: the right stick X turns the view on the car's locked basis (first person, in a vehicle).
    const bool car_turn = ts.car && first_person && car_locked;
    quest_xr::SetRightStickTurn(car_turn);
    quest_xr::SetStickDeadZoneLift(0.0f, 0.0f);  // C5 FREE RDR1: on foot only
    if (!car_turn) {
      car_active = false;
      g_car_turn_yaw = 0.0f;
      g_turn_where = "off";
      return cam_front;
    }
    if (!car_active) {
      car_active = true;
      ++g_turn_epoch;
      g_turn.Restart();
      g_car_turn_yaw = 0.0f;
    }
    g_turn_where = "car";
    g_tdg_turn = TurnDelta(ts, sticks[2], dt);
    g_car_turn_yaw = std::remainder(g_car_turn_yaw + g_tdg_turn, 2.0f * kPi);
    TurnLog(ts, sticks[2]);
    const float c = std::cos(g_car_turn_yaw), s = std::sin(g_car_turn_yaw);
    return {cam_front.x * c - cam_front.y * s, cam_front.x * s + cam_front.y * c, 0.0f};
  }
  quest_xr::SetRightStickTurn(false);  // on foot the head-relative flag mutes it (as before)
  // C5 LOCOMOTION FREE RDR1 (vr_loco 3): the game's per-axis 0.25 stick dead zone lifted to RDR1's radial 0.15
  // (quest_stick_lift.h; the larger axis to 0.27, where the game's on-foot int is >= 1 and it walks).
  quest_xr::SetStickDeadZoneLift(gta4_vr_loco::Mode() == 3 ? gta4_vr_loco::kRdr1DeadZone : 0.0f,
                                 quest_stick::kGameAxisWalk);
  car_active = false;
  g_car_turn_yaw = 0.0f;
  if (!active) {
    active = true;
    track = cam_yaw;
    ++g_turn_epoch;
    g_turn.Restart();  // OLD: armed = true (as before); RDR1: the snap waits for neutral (new identity)
  }
  // Right stick X: turn the view (right = clockwise = negative yaw).
  g_turn_where = "foot";
  g_tdg_turn = TurnDelta(ts, sticks[2], dt);
  track += g_tdg_turn;
  {  // (tests): debug.gta4.vr_turn_by <deg>[:tag] = one instant turn of the game view (the stick's track, not the head)
     // per new value, read every 200 ms; the value seen at the first read is a baseline only.
    static auto next_read = now;
    static bool seen = false;
    static char last[PROP_VALUE_MAX] = {};
    if (now >= next_read) {
      next_read = now + std::chrono::milliseconds(200);
      char text[PROP_VALUE_MAX] = {};
      __system_property_get("debug.gta4.vr_turn_by", text);
      if (std::strcmp(text, last) != 0) {
        std::memcpy(last, text, sizeof(last));
        const float deg = text[0] ? std::strtof(text, nullptr) : 0.0f;
        if (seen && std::isfinite(deg) && deg != 0.0f) {
          track += deg * (kPi / 180.0f);
          __android_log_print(ANDROID_LOG_WARN, "GTA4Turn", "vr_turn_by %.1f deg (track %.1f deg)", deg,
                              std::remainder(track, 2.0f * kPi) * (180.0f / kPi));
        }
      }
      seen = true;
    }
  }
  TurnLog(ts, sticks[2]);
  track = std::remainder(track, 2.0f * kPi);
  const Vec3 front{std::cos(track), std::sin(track), 0.0f};
  quest_xr::SetStickHeadRelative(true, std::remainder(track - cam_yaw, 2.0f * kPi));
  // P2 (debug.gta4.vr_loco 1/2, gta4_vr_loco.cpp): the body heading is set in the sub_822FAFA8 pre-hook (H1) with the
  // latest sticks; here the view yaw and the head's world yaw are published, and the code below is skipped while H1
  // runs for the player (HeadingByH1: sub_822FB648 skips sub_822FAFA8 for a ped at rest, BODY FOLLOWS HEAD must keep
  // working then). vr_loco 0: the code below runs exactly as before.
  if (gta4_vr_loco::Mode() != 0) {
    const Vec3 lr{front.y, -front.x, 0.0f};
    const Vec3 lf = Rotate(q, {0.0f, 0.0f, -1.0f});
    const Vec3 lu = Rotate(q, {0.0f, 1.0f, 0.0f});
    // Flat forward that survives looking straight down / up (forward - forward.y * up; gta4_vr_loco_logic.h).
    const gta4_vr_loco::V2 hf = gta4_vr_loco::HeadFlatLocal({lf.x, lf.y, lf.z}, {lu.x, lu.y, lu.z});
    const Vec3 lh = lr * hf.x + front * hf.y;
    const float lhl = std::sqrt(lh.x * lh.x + lh.y * lh.y);
    gta4_vr_loco::PublishView(true, track, std::atan2(lh.y, lh.x), lhl >= 0.2f);
    if (gta4_vr_loco::HeadingByH1()) return front;
  }
  const bool fast_turn = quest_xr::menu::Setting("body_turn", 1) == 1;
  const bool follow = quest_xr::menu::Setting("body_follow", 1) == 1;
  const float lx = sticks[0], ly = sticks[1];
  const bool moving = lx * lx + ly * ly >= 0.25f * 0.25f;
  static bool following = false;
  if (moving) following = false;
  if (moving ? !fast_turn : !follow) return front;
  // Head forward in the world (flattened), the stick in that frame.
  const Vec3 right{front.y, -front.x, 0.0f};
  const Vec3 f = Rotate(q, {0.0f, 0.0f, -1.0f});
  Vec3 hf = right * f.x + front * (-f.z);
  const float hl = std::sqrt(hf.x * hf.x + hf.y * hf.y);
  if (hl < 0.2f) return front;
  hf = hf * (1.0f / hl);
  const Vec3 hr{hf.y, -hf.x, 0.0f};
  const Vec3 dir = moving ? hr * lx + hf * ly : hf;
  const float target = std::atan2(-dir.x, dir.y);
  const uint32_t handle = g_player_ped.load(std::memory_order_relaxed);
  const uint32_t ped = PedPointer(base, handle);
  if (!ped) return front;
  const float current = LoadF32(base, ped + 2544);
  if (!std::isfinite(current)) return front;
  float diff = std::remainder(target - current, 2.0f * kPi);
  // BODY FOLLOWS HEAD: standing still, the body turns towards where the head
  // looks once they are more than 45 deg apart (until within 5 deg): otherwise
  // the arm IK reached across or behind the body (twisted poses) and the
  // shoulders of the hidden-head body sat sideways in the view.
  if (!moving) {
    if (!following && std::fabs(diff) > 45.0f * (kPi / 180.0f)) following = true;
    if (following && std::fabs(diff) < 5.0f * (kPi / 180.0f)) following = false;
    if (!following) return front;
  }
  const float step = (moving ? 4.0f : 1.5f) * kPi * dt;  // 720 / 270 deg/s
  diff = std::clamp(diff, -step, step);
  const float heading = std::remainder(current + diff, 2.0f * kPi);
  if (std::fabs(diff) > 1e-4f) {
    const PPCContext saved = ctx;
    ctx.r1.u32 = ((ctx.r1.u32 - 1024u) & ~15u) - 256u;
    ctx.r3.u32 = handle;
    ctx.f1.f64 = double(heading * (180.0f / kPi));
    const auto t0 = std::chrono::steady_clock::now();
    sub_825BB0E8(ctx, base);
    quest_xr::TdgAdd(quest_tdg::kHeadingSets, 1);  // TDG
    quest_xr::TdgAdd(quest_tdg::kHeadingUs, uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                                                       std::chrono::steady_clock::now() - t0).count()));
    ctx = saved;
  }
  StoreF32(base, ped + 2548, target);
  return front;
}

// ---- first-person hold + diagnostics (GTA4Cam line every 5 s) -----------------------------------------------
struct FpStats {
  std::atomic<uint32_t> calls{0}, fp{0}, held{0}, game_cam{0}, not_screen{0}, not_screen_vtable{0};
  std::atomic<uint32_t> reason[5] = {};
};
FpStats g_fp_stats;
struct FpLast {
  Vec3 world{}, local{}, basis{1.0f, 0.0f, 0.0f};
  Vec3 up{0.0f, 0.0f, 1.0f}, right{0.0f, -1.0f, 0.0f};  // CAR-CAMERA: the basis as given (TILT keeps the car's)
  uint32_t entity = 0;
};
FpLast g_fp_last;  // camera hook (title thread) only
int FpHoldFrames() {
  static int value = 12;
  static int calls = 0;
  if ((calls++ & 63) == 0) {
    char text[PROP_VALUE_MAX] = {};
    value = __system_property_get("debug.gta4.vr_fp_hold", text) > 0 ? std::clamp(std::atoi(text), 0, 120) : 12;
  }
  return value;
}
void FpStatsLog() {
  static auto next = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  const auto now = std::chrono::steady_clock::now();
  if (now < next) return;
  next = now + std::chrono::seconds(5);
  FpStats& s = g_fp_stats;
  const auto take = [](std::atomic<uint32_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
  const uint32_t calls = take(s.calls), fp = take(s.fp), held = take(s.held), game = take(s.game_cam),
                 ns = take(s.not_screen), r1 = take(s.reason[1]), r2 = take(s.reason[2]), r3 = take(s.reason[3]),
                 r4 = take(s.reason[4]);
  __android_log_print(ANDROID_LOG_WARN, "GTA4Cam",
                      "fp hold: calls %u fp %u | not fp: menu %u control %u ped/basis %u head %u | held %u game cam %u "
                      "| not screen camera %u (vtable %08X) | hold %d frames",
                      calls, fp, r1, r2, r3, r4, held, game, ns, s.not_screen_vtable.load(std::memory_order_relaxed),
                      FpHoldFrames());
}

// ---- VR-HUD3: RDR1 cutscene modes in the camera hook (quest/xr/xr_cutscene_logic.h) ----
// The player for FIRST PERSON: visible (CEntity +36 bit 26, IS_CHAR_VISIBLE sub_825C3770), the head bone (sub_822FC408,
// the FP path's read; the collapsed head = g_head_world kept before the collapse) + debug.gta4.vr_cs_fp "fwd_cm,up_cm"
// (default 10,5) along the ped's level forward, the heading of the player anchor's forward (the car's in a car).
quest_cutscene::John CutscenePlayerJohn(PPCContext& ctx, uint8_t* base, float fwd_cm, float up_cm) {
  quest_cutscene::John j;
  j.source = quest_cutscene::kSrcPlayer;
  const uint32_t ped = gta4_quest_vr::PedPointer(base, gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed));
  if (!ped) {
    j.why = "NO_PED";
    return j;
  }
  if (!quest_cutscene::EntityVisible(LoadU32(base, ped + quest_cutscene::kEntityFlags))) {
    j.why = "JOHN_HIDDEN";
    return j;
  }
  gta4_quest_vr::Anchor anchor;
  if (!gta4_quest_vr::PlayerAnchor(base, ped, &anchor)) {
    j.why = "NO_ANCHOR";
    return j;
  }
  Vec3 head{0.0f, 0.0f, 0.0f};
  if (gta4_quest_vr::g_head_collapsed.load(std::memory_order_relaxed)) {
    head = {gta4_quest_vr::g_head_world[0].load(std::memory_order_relaxed),
            gta4_quest_vr::g_head_world[1].load(std::memory_order_relaxed),
            gta4_quest_vr::g_head_world[2].load(std::memory_order_relaxed)};
  } else {
    const uint32_t m = ((ctx.r1.u32 - 1024u) & ~15u) + 96u;
    std::memset(base + m, 0, 64);
    const PPCContext saved = ctx;
    ctx.r1.u32 = m - 96u - 256u;
    ctx.r3.u32 = ped;
    ctx.r4.u32 = m;
    ctx.r5.u32 = gta4_quest_vr::kBoneHead;
    Gta4VrIkWatchPause(true);
    sub_822FC408(ctx, base);
    Gta4VrIkWatchPause(false);
    ctx = saved;
    head = LoadVec(base, m + 48);
  }
  const float fx = anchor.f[0], fy = anchor.f[1];
  const float fl = std::sqrt(fx * fx + fy * fy);
  if (!(fl > 1e-3f) || !std::isfinite(head.x + head.y + head.z) || (head.x == 0.0f && head.y == 0.0f && head.z == 0.0f)) {
    j.why = "NO_HEAD";
    return j;
  }
  j.heading = std::atan2(fy, fx);
  j.heading_valid = true;
  j.eye = {head.x + fx / fl * fwd_cm * 0.01f, head.y + fy / fl * fwd_cm * 0.01f, head.z + up_cm * 0.01f};
  j.valid = true;
  j.why = "OK";
  return j;
}

// ---- CUTSCENE FP: the cutscene's own Niko ----
// GTA IV hides the player ped while a cutscene plays (sub_821E6660 -> sub_822F2FD0(ped, 0)) and animates a
// CCutsceneObject of the player's model (sub_821EB248, table 0x82B96F18): FIRST PERSON rides on that object's head.
// The cast is read every camera frame (<= 128 slots, memory reads only); guest calls only for the chosen object's
// skeleton (sub_8217DB60) and, once per new crSkeletonData, its bone indices (sub_8247DD10).
struct NikoDiag {
  quest_cutscene::NikoChoice choice{};
  uint32_t object = 0, skeleton = 0;
  int source = quest_cutscene::kSrcNone;
  bool player_visible = false;
  const char* head_from = "-";  // STORED (pre-collapse, skeleton hook) / BONE (read now)
};
NikoDiag g_niko_diag;  // camera hook only
uint32_t CamGuestCall(PPCContext& ctx, uint8_t* base, void (*fn)(PPCContext&, uint8_t*), uint32_t r3, uint32_t r4 = 0) {
  const PPCContext saved = ctx;
  ctx.r1.u32 = ((ctx.r1.u32 - 1024u) & ~15u) - 256u;
  ctx.r3.u32 = r3;
  ctx.r4.u32 = r4;
  Gta4VrIkWatchPause(true);
  fn(ctx, base);
  Gta4VrIkWatchPause(false);
  const uint32_t result = ctx.r3.u32;
  ctx = saved;
  return result;
}
int16_t LoadS16(const uint8_t* base, uint32_t address) {
  uint16_t v;
  std::memcpy(&v, base + address, 2);
  return int16_t(__builtin_bswap16(v));
}
quest_cutscene::John CutsceneNiko(PPCContext& ctx, uint8_t* base, float fwd_cm, float up_cm, Vec3 cam, uint32_t ped) {
  namespace cs = quest_cutscene;
  cs::John j;
  j.source = cs::kSrcCsNiko;
  NikoDiag& d = g_niko_diag;
  d.object = 0;
  d.skeleton = 0;
  d.head_from = "-";
  const int player_model = ped ? int(LoadS16(base, ped + cs::kEntityModel)) : -1;
  cs::CsObject objs[cs::kMaxCsObjects];
  const int n = int(std::min<uint32_t>(LoadU32(base, cs::kCsObjectCount), uint32_t(cs::kMaxCsObjects)));
  for (int i = 0; i < n; ++i) {
    cs::CsObject& o = objs[i];
    const uint32_t p = LoadU32(base, cs::kCsObjects + 4u * uint32_t(i));
    if (!GuestPtr(p)) continue;
    o.ptr = p;
    o.vtable = LoadU32(base, p);
    if (o.vtable != cs::kCsObjectVtable) continue;
    o.flags = LoadU32(base, p + cs::kEntityFlags);
    o.model = LoadS16(base, p + cs::kEntityModel);
    o.used = base[p + cs::kCsObjectUsed];
    const uint32_t m = LoadU32(base, p + 32);
    if (GuestPtr(m)) {
      const Vec3 v = LoadVec(base, m + 48);
      o.pos = {v.x, v.y, v.z};
      o.pos_valid = true;
    }
  }
  d.choice = cs::PickNiko(objs, n, player_model, {cam.x, cam.y, cam.z});
  if (d.choice.index >= 0) d.object = objs[d.choice.index].ptr;
  if (d.choice.verdict != cs::kNikoFound) {
    j.why = cs::NikoVerdictName(d.choice.verdict);
    return j;
  }
  const uint32_t obj = d.object;
  const uint32_t skel = CamGuestCall(ctx, base, sub_8217DB60, obj);
  const uint32_t data = GuestPtr(skel) ? LoadU32(base, skel + 4) : 0;
  const uint32_t globals = GuestPtr(skel) ? LoadU32(base, skel + 20) : 0;
  if (!GuestPtr(skel) || !GuestPtr(data) || !GuestPtr(globals)) {
    j.why = "CS_NO_SKELETON";
    return j;
  }
  d.skeleton = skel;
  static uint32_t idx_data = 0;  // camera hook only: indices of the last crSkeletonData
  static int idx[4] = {-1, -1, -1, -1};  // head, neck, clavicle L, clavicle R
  if (data != idx_data) {
    idx_data = data;
    const uint32_t ids[4] = {cs::kBoneIdHead, cs::kBoneIdNeck, cs::kBoneIdClavL, cs::kBoneIdClavR};
    for (int k = 0; k < 4; ++k) {
      const uint32_t r = CamGuestCall(ctx, base, sub_8247DD10, data, ids[k]);
      idx[k] = (r & 0xFFFF) == 0xFFFF ? -1 : int(r & 0xFFFF);
    }
    uint16_t raw;
    std::memcpy(&raw, base + data + 20, 2);
    const uint32_t pskel = ped ? CamGuestCall(ctx, base, sub_8217DB60, ped) : 0;
    const bool same = GuestPtr(pskel) && LoadU32(base, pskel + 4) == data;
    __android_log_print(ANDROID_LOG_WARN, "GTA4Cutscene",
                        "cs niko: object %08X model %d skeleton %08X data %08X bones %u | head %d neck %d clav L %d R %d "
                        "| player data %s",
                        obj, player_model, skel, data, unsigned(__builtin_bswap16(raw)), idx[0], idx[1], idx[2], idx[3],
                        same ? "SAME" : "OTHER");
  }
  uint16_t raw_count;
  std::memcpy(&raw_count, base + data + 20, 2);
  const int count = int(__builtin_bswap16(raw_count));
  if (idx[0] < 0 || idx[0] >= count || count > 256) {
    j.why = "CS_NO_HEAD_BONE";
    return j;
  }
  cs::g_cs_head.store(idx[0], std::memory_order_relaxed);
  cs::g_cs_neck.store(idx[1], std::memory_order_relaxed);
  cs::g_cs_clav.store(idx[2], std::memory_order_relaxed);
  const auto bone = [&](int i) {
    const Vec3 v = LoadVec(base, globals + uint32_t(i) * 64u + 48u);
    return cs::V3{v.x, v.y, v.z};
  };
  cs::V3 head = bone(idx[0]);
  d.head_from = "BONE";
  const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now().time_since_epoch()).count();
  const int64_t age = now_ms - cs::g_cs_head_ms.load(std::memory_order_relaxed);
  const bool collapsed_now = idx[1] >= 0 && idx[1] < count && cs::HeadCollapsed(head, bone(idx[1]));
  if (cs::g_cs_head_skel.load(std::memory_order_relaxed) == skel && age >= 0 && age <= cs::kHeadStoreMaxAgeMs) {
    head = {cs::g_cs_head_world[0].load(std::memory_order_relaxed), cs::g_cs_head_world[1].load(std::memory_order_relaxed),
            cs::g_cs_head_world[2].load(std::memory_order_relaxed)};
    d.head_from = "STORED";
  } else if (collapsed_now) {
    j.why = "CS_HEAD_COLLAPSED";  // collapsed, no fresh pre-collapse head: the Composer holds the last good one
    return j;
  }
  if (!cs::Finite(head) || (head.x == 0.0f && head.y == 0.0f && head.z == 0.0f)) {
    j.why = "CS_NO_HEAD";
    return j;
  }
  // Heading: his shoulders (the clavicle line; the entity matrix of a cutscene object is the scene root, RDR1 note),
  // else the entity matrix forward.
  float h = 0.0f;
  bool hv = idx[2] >= 0 && idx[3] >= 0 && idx[2] < count && idx[3] < count &&
            cs::ClavicleHeading(bone(idx[3]), bone(idx[2]), &h);
  if (!hv) {
    const uint32_t m = LoadU32(base, obj + 32);
    if (GuestPtr(m)) {
      const Vec3 f = LoadVec(base, m + 16);
      hv = cs::HeadingOf({f.x, f.y, f.z}, &h);
    }
  }
  if (!hv) {
    j.why = "CS_NO_HEADING";
    return j;
  }
  j.heading = h;
  j.heading_valid = true;
  j.eye = cs::EyeFromHead(head, h, fwd_cm, up_cm);
  j.valid = true;
  j.why = "OK";
  return j;
}
// FIRST PERSON's John: the cutscene's visible Niko first, else the visible player ped (RDR1 cutsceneJohn order: the
// player when he plays the scene, else the cutscene's own John), else an invalid John with the cast's reason.
quest_cutscene::John CutsceneJohn(PPCContext& ctx, uint8_t* base, float fwd_cm, float up_cm, Vec3 cam) {
  namespace cs = quest_cutscene;
  const uint32_t ped = gta4_quest_vr::PedPointer(base, gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed));
  const bool player_visible = ped && cs::EntityVisible(LoadU32(base, ped + cs::kEntityFlags));
  cs::John niko = CutsceneNiko(ctx, base, fwd_cm, up_cm, cam, ped);
  NikoDiag& d = g_niko_diag;
  d.player_visible = player_visible;
  d.source = cs::ChooseSource(d.choice.verdict, player_visible);
  if (d.source == cs::kSrcCsNiko) {
    if (niko.valid || !player_visible) return niko;  // a Niko whose head failed: his reason (the Composer holds)
    d.source = cs::kSrcPlayer;
  }
  if (d.source == cs::kSrcPlayer) return CutscenePlayerJohn(ctx, base, fwd_cm, up_cm);
  cs::John j;
  j.why = cs::NoSourceWhy(d.choice.verdict, ped != 0);
  return j;
}
quest_cutscene::Composer g_cs_composer;
// The 5 s "cutscene" line + an immediate line on every engage / mode / effective change.
void CutsceneLog(bool active, int mode, int effective, const quest_cutscene::CamOut* out, const char* why) {
  static int64_t next_ms = 0;
  static int last_mode = -2, last_eff = -2, last_src = -2;
  static bool last_active = false;
  const int src = out ? out->source : quest_cutscene::kSrcNone;
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  const bool change = active != last_active || mode != last_mode || effective != last_eff || src != last_src;
  if (!change && now < next_ms) return;
  next_ms = now + 5000;
  last_src = src;
  last_active = active;
  last_mode = mode;
  last_eff = effective;
  const quest_cutscene::ComposerStats& st = g_cs_composer.stats;
  __android_log_print(ANDROID_LOG_WARN, "GTA4Cutscene",
                      "cutscene %s active %d mode %s effective %s why %s | heading %.1f a0 %.1f eye %.2f %.2f %.2f | "
                      "frames %llu cin %llu fp %llu fallbacks %llu holds %llu cuts %llu relatches %llu snaps %llu "
                      "follow %llu bad_cam %llu no_hmd %llu | r3 cycles %llu kill %d | john src %s cast %d niko %s "
                      "(cand %d obj %08X skel %08X head %s) player_vis %d | cs collapse %d skel %08X n %llu bones %llu "
                      "set %llu fail %llu",
                      change ? "CHANGE" : "line", int(active), quest_cutscene::ModeName(mode),
                      effective < 0 ? "NONE" : quest_cutscene::ModeName(effective), why ? why : "-",
                      out ? out->heading * 57.29578f : 0.0f, out ? out->a0 * 57.29578f : 0.0f, out ? out->eye.x : 0.0f,
                      out ? out->eye.y : 0.0f, out ? out->eye.z : 0.0f, (unsigned long long)st.frames,
                      (unsigned long long)st.cinematic, (unsigned long long)st.fp, (unsigned long long)st.fallbacks,
                      (unsigned long long)st.holds, (unsigned long long)st.cuts, (unsigned long long)st.relatches,
                      (unsigned long long)st.snaps, (unsigned long long)st.follow_frames,
                      (unsigned long long)st.bad_camera, (unsigned long long)st.no_hmd,
                      (unsigned long long)quest_cutscene::g_r3_cycles.load(std::memory_order_relaxed),
                      int(quest_cutscene::g_kill.load(std::memory_order_relaxed)),
                      quest_cutscene::SourceName(out ? out->source : g_niko_diag.source), g_niko_diag.choice.cast,
                      quest_cutscene::NikoVerdictName(g_niko_diag.choice.verdict), g_niko_diag.choice.candidates,
                      g_niko_diag.object, g_niko_diag.skeleton, g_niko_diag.head_from, int(g_niko_diag.player_visible),
                      int(quest_cutscene::g_cs_collapse.load(std::memory_order_relaxed)),
                      quest_cutscene::g_cs_skeleton.load(std::memory_order_relaxed),
                      (unsigned long long)quest_cutscene::g_cs_collapses.load(std::memory_order_relaxed),
                      (unsigned long long)quest_cutscene::g_cs_collapse_bones.load(std::memory_order_relaxed),
                      (unsigned long long)quest_cutscene::g_cs_set_collapses.load(std::memory_order_relaxed),
                      (unsigned long long)quest_cutscene::g_cs_collapse_fail.load(std::memory_order_relaxed));
}

// The interior room of the rendered eye. The scene phases trace the room to the viewport's camera copy, which is the
// game's own camera: behind the player in gameplay (still behind a door while the eye is past it, so sub_82520950 reports
// no visible exterior and the world scan is skipped), the authored shot in a cutscene. They get the eye's position.
#include "gta4_vr_room.inc"

extern "C" void sub_8223C288(PPCContext& ctx, uint8_t* base) {
  const uint32_t cam = ctx.r3.u32;
  const Settings settings = ReadSettings();
  // EYE: CAMERA BODY / HEAD, published for the skeleton hook's head lock default (RDR1 lockWant cameraBody)
  const EyeSettings eye_settings = ReadEyeSettings();
  const bool eye_body = eye_settings.mode == gta4_vr_bodyeye::Mode::kBody;
  gta4_vr_bodyeye::g_body.store(eye_body, std::memory_order_relaxed);
  const uint32_t owner = (settings.mode && cam) ? LoadU32(base, cam + kOwner) : 0;
  if (!settings.mode) {
    vr_aspect.store(0.0f, std::memory_order_relaxed);
    quest_xr::SetTaaNearDm(0);  // TAA: theater - no near-field hint (the renderer's cvar)
  }
  if (!owner || !IsScreenCamera(base, owner)) {
    if (owner) {  // FP hold diagnostics: a camera that is not the screen camera (vtable of its last owner)
      g_fp_stats.not_screen.fetch_add(1, std::memory_order_relaxed);
      g_fp_stats.not_screen_vtable.store(LoadU32(base, owner), std::memory_order_relaxed);
    }
    __imp__sub_8223C288(ctx, base);
    return;
  }
  {
    // gta4_quest_shadow_moving: the occupied vehicle, every camera frame (0 on foot); g_vehicle is only refreshed at
    // 20 Hz.
    const uint32_t ped =
        gta4_quest_vr::PedPointer(base, gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed));
    gta4_vr_carshadow::g_own_vehicle.Publish(
        ped ? gta4_vr_carshadow::OccupiedVehicle(LoadU32(base, ped + 572), LoadU32(base, ped + 2688)) : 0u);
  }
  ++g_eye.calls;                    // EYE: screen-camera frames (the soft start's "previous frame")
  gta4_vr_loco::NoteCameraFrame();  // Camera frames per second / thread in the GTA4Loco line (counter only)

  // Head rotation in OpenXR axes, then the debug yaw/pitch on top.
  // While the lockstep pacer is live (debug.gta4.pace) the frame starts at the XR thread's grid publication and
  // renders its pose (target display time PDT + A); otherwise (and with the prop unset: one relaxed load, then
  // ReadHeadPose) the newest head pose as before.
  // The game frame word GET_FRAME_COUNT (sub_825DE6F8; gta4_vr_ghost.cpp kFrameCount) goes along as an address; only
  // the instrumentation reads it (its gate pass -> Present pairing by game frame).
  constexpr uint32_t kGameFrameCount = 0x82C6C2B8u;
  const quest_xr::HeadPose head = quest_xr::PaceReadHeadPose(base + kGameFrameCount);
  Gta4VrGhostCamera(ctx, base, head);  // Ghost bench (before the anchor reads: the fallback apply lands this frame)
  Quat q = head.valid ? Quat{head.orientation[0], head.orientation[1], head.orientation[2],
                             head.orientation[3]}
                      : Quat{0.0f, 0.0f, 0.0f, 1.0f};
  constexpr float kDegrees = 3.14159265f / 180.0f;
  if (settings.fake_yaw != 0.0f) q = q * AxisAngle({0.0f, 1.0f, 0.0f}, settings.fake_yaw * kDegrees);
  if (settings.fake_pitch != 0.0f) {
    q = q * AxisAngle({1.0f, 0.0f, 0.0f}, settings.fake_pitch * kDegrees);
  }
  {  // VR BOOKMARKS: debug.gta4.bookmark_goto holds the recorded view (closed loop, gta4_vr_bookmark_logic.h
     // ViewHold: offsets measured against this frame's rendered forward below); no hold = nothing here
    float bm_yaw = 0.0f, bm_pitch = 0.0f;
    if (head.valid && Gta4VrBookmarkCameraHold(&bm_yaw, &bm_pitch)) {
      q = q * AxisAngle({0.0f, 1.0f, 0.0f}, bm_yaw * kDegrees);
      if (bm_pitch != 0.0f) q = q * AxisAngle({1.0f, 0.0f, 0.0f}, bm_pitch * kDegrees);
    }
  }
  // TDG (unattended head-turn emulation): debug.gta4.vr_fake_yaw_rate <deg/s> sweeps the head yaw back and forth
  // (triangle wave, +-debug.gta4.vr_fake_yaw_amp deg, default 45) like a head turn: only the HMD part of the view
  // turns, the game camera and the ped do not. Applied after the bookmark hold, which is told the view WITHOUT the
  // sweep (q_hold below), so a held bookmark view stays centred on its target. Unset / 0: nothing.
  const Quat q_hold = q;
  {
    static int64_t next_ms = 0;
    static float rate = 0.0f, amp = 45.0f, phase = 0.0f;
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    if (now_ms >= next_ms) {
      next_ms = now_ms + 500;
      rate = PropertyFloat("debug.gta4.vr_fake_yaw_rate", 0.0f);
      amp = std::clamp(PropertyFloat("debug.gta4.vr_fake_yaw_amp", 45.0f), 1.0f, 170.0f);
      if (!std::isfinite(rate)) rate = 0.0f;
      // CUTSWEEP PLACE: the sweep's pan (+-170 deg) while the props ask for none
      if (rate == 0.0f) {
        const float pan = Gta4VrSweepPanRate();
        if (pan != 0.0f) {
          rate = pan;
          amp = 170.0f;
        }
      }
    }
    const float dt = std::clamp(std::chrono::duration<float>(now - last).count(), 0.0f, 0.1f);
    last = now;
    if (rate != 0.0f) {
      phase = std::fmod(phase + std::fabs(rate) * dt, 4.0f * amp);  // 0..4A: up A, down 2A, up A
      const float sweep = phase < amp ? phase : phase < 3.0f * amp ? 2.0f * amp - phase : phase - 4.0f * amp;
      q = q * AxisAngle({0.0f, 1.0f, 0.0f}, sweep * kDegrees);
    } else {
      phase = 0.0f;
    }
  }
  {
    // BODY-SCALE (RDR1 Relatch::Recenter on a reference-space epoch; SA RequestRecenter :29850-29861 "++serial also
    // invalidates the vehicle-local seat cache"): a new epoch re-opens the car seat capture here, before the car path
    // of this frame, and sets the latch's recenter; the lean re-latches below (LeanParams::epoch) on the next tracked
    // first-person frame.
    const int bits = g_recenter.Step(head.space_epoch, head.recenter_requests, settings.recenter_event != 0);
    if (bits) {
      g_car_head_recenter = true;
      const unsigned long long serial = gta4_quest_vr::g_car_reset_serial.fetch_add(1, std::memory_order_relaxed) + 1;
      __android_log_print(ANDROID_LOG_WARN, "GTA4Body",
                          "recenter (%s%s) epoch %u: xr space epoch %u (events %u) menu %u (requests %u) | car seat "
                          "reset serial %llu | hmd y %.2f m valid %d",
                          (bits & gta4_vr_body::kRecenterSpace) ? "xr space" : "",
                          (bits & gta4_vr_body::kRecenterMenu) ? ((bits & gta4_vr_body::kRecenterSpace) ? " + menu" : "menu")
                                                               : "",
                          g_recenter.epoch, head.space_epoch, g_recenter.space_events, head.recenter_requests,
                          g_recenter.menu_events, serial, head.position[1], int(head.position_valid));
    }
  }

  const uint32_t frame = cam + kFrame;
  uint8_t saved[kVectorsSize];
  std::memcpy(saved, base + frame, kVectorsSize);
  uint8_t saved_fov[4];
  std::memcpy(saved_fov, base + frame + kFrameFov, 4);
  Vec3 right = LoadVec(base, frame + 0);
  Vec3 front = LoadVec(base, frame + 16);
  Vec3 up = LoadVec(base, frame + 32);
  Vec3 pos = LoadVec(base, frame + 48);
  if (const auto active = quest_sw_script::activated_ms.load(std::memory_order_relaxed)) {
    static thread_local quest_sw_script::GuidedOrigin tour;
    const auto stamp = quest_hud::SteadyMs();
    if (tour.Sample(stamp, active, pos.x, pos.y, pos.z))
      quest_sw_script::guided_jump_ms.store(stamp, std::memory_order_relaxed);
  }
  const Vec3 tdg_game_front = front;  // TDG: the game's own camera (before the VR basis replaces `front`)
  // First person (VR menu VIEW, default on): the camera between the player's
  // eyes (head bone + 8 cm forward + 5 cm up), level basis with the game
  // camera's yaw (the left stick moves relative to it, the right stick turns
  // it). The game camera is kept in cutscenes / without player control.
  bool first_person = false;
  uint32_t ride_id = 0;
  float ride_origin[3] = {};
  // (a view that jumps back for a split second): which test failed when the frame is not first person (1 menu VIEW, 2
  // player control, 3 ped / basis, 4 head point), for the hold below.
  int fp_reason = 0;
  const bool view_fp = quest_xr::menu::Setting("view", 1) == 1;
  if (!view_fp) {
    fp_reason = 1;
  } else if (!gta4_quest_vr::g_player_control.load(std::memory_order_relaxed)) {
    fp_reason = 2;
  } else {
    const uint32_t ped =
        gta4_quest_vr::PedPointer(base, gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed));
    const float flat = std::sqrt(front.x * front.x + front.y * front.y);
    if (!(ped && flat > 1e-3f)) fp_reason = 3;
    if (ped && flat > 1e-3f) {
      // Bone matrix (sub_822FC408(ped, out 4x4, id)), world space; row 3 = position.
      const uint32_t m = ((ctx.r1.u32 - 1024u) & ~15u) + 96u;
      std::memset(base + m, 0, 64);
      const PPCContext saved = ctx;
      ctx.r1.u32 = m - 96u - 256u;
      ctx.r3.u32 = ped;
      ctx.r4.u32 = m;
      ctx.r5.u32 = gta4_quest_vr::kBoneHead;
      Gta4VrIkWatchPause(true);  // H0 ik_test 23: our own read of the (collapsed) head bone is not recorded
      sub_822FC408(ctx, base);
      Gta4VrIkWatchPause(false);
      ctx = saved;
      const quest_xr::HeadPose& hmd = head;
      Vec3 head = LoadVec(base, m + 48);
      // The head bone is collapsed into the neck (hidden head): use the
      // position kept from before the collapse.
      if (gta4_quest_vr::g_head_collapsed.load(std::memory_order_relaxed))
        head = {gta4_quest_vr::g_head_world[0].load(std::memory_order_relaxed),
                gta4_quest_vr::g_head_world[1].load(std::memory_order_relaxed),
                gta4_quest_vr::g_head_world[2].load(std::memory_order_relaxed)};
      // Step 7W (head lock ON only): both reads above see the skeleton globals the lock shifted; take the shift back
      // out so the view / KNOCK-DOWN VIEW get the point they had without the lock (no feedback loop). EYE: only with
      // CAMERA HEAD. CAMERA BODY does not follow the head (RDR1: the body follows the eye, VrBody.h:1473-1477): the
      // drawn (shifted) head is the one HEAD SHOW / KNOCK-DOWN VIEW measure.
      if (gta4_vr_bodyeye::UnshiftFallbackHead(gta4_vr_headlock_link::g_on.load(std::memory_order_relaxed), eye_body)) {
        float uh[3] = {head.x, head.y, head.z};
        if (gta4_vr_headlock_link::UnshiftHead(uh)) {
          head = {uh[0], uh[1], uh[2]};
          gta4_vr_headlock_link::g_sub.fetch_add(1, std::memory_order_relaxed);
        }
      }
      const Vec3 m52_raw_head = head;  // The uncollapsed head joint (KNOCK-DOWN VIEW head show)
      // The head offset from the last skeleton update on the anchor's current matrix (no trailing behind a moving
      // car), smoothed in the
      // anchor's frame (walk-cycle bob, car shake).
      // (plan IMPLEMENTATION ORDER step 2): two explicit paths, ON FOOT and CAR, sharing only the smoothing state
      // (one HeadSmooth: an anchor / frame change resets it, as before). The car path is the earlier code unchanged.
      gta4_quest_vr::Anchor anchor;
      const bool anchored = gta4_quest_vr::PlayerAnchor(base, ped, &anchor);
      const bool local_ok = anchored && gta4_quest_vr::g_head_local_valid.load(std::memory_order_relaxed) &&
                            gta4_quest_vr::g_head_local_anchor.load(std::memory_order_relaxed) == anchor.entity;
      const bool car_getting_in = anchored && anchor.vehicle && gta4_vr_loco::EnteringCar(base, ped);
      // EYE (ours): the get-out task 738 like the get-in task 734: the eye follows the live head out of the car
      // (SeatIn::leaving) instead of staying on the frozen seat while Niko climbs out.
      const bool car_getting_out = anchored && anchor.vehicle && gta4_vr_loco::LeavingCar(base, ped);
      const bool car_live_head = car_getting_in || car_getting_out;
      // Body gate bits of this frame (read-only walks; also PublishHead's below): ragdoll / cover / climb for BODY
      const uint32_t body_gate = gta4_vr_loco::BodyYawGate(base, ped, true);
      bool eye_body_ran = false;  // EYE: this frame's head point is the BODY point
      static HeadSmooth smooth;
      static auto smooth_last = std::chrono::steady_clock::now();
      float dt = 0.0f;
      if (anchored) {
        const auto now = std::chrono::steady_clock::now();
        dt = std::clamp(std::chrono::duration<float>(now - smooth_last).count(), 0.0f, 0.1f);
        smooth_last = now;
      }
      float l[3] = {};
      if (local_ok) {
        for (int i = 0; i < 3; ++i) l[i] = gta4_quest_vr::g_head_local[i].load(std::memory_order_relaxed);
      }
      // EYE: the BODY rig's input of this frame (RDR1 Rig::apply facts). VR FIX: also stepped by CAMERA HEAD (its
      // steady height), one builder for both paths.
      const auto body_eye_in = [&]() {
        namespace lg = gta4_vr_loco;
        const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                   std::chrono::steady_clock::now().time_since_epoch())
                                   .count();
        gta4_vr_bodyeye::In bi;
        bi.dt = g_eye.last_ns && now_ns > g_eye.last_ns ? std::min(float(double(now_ns - g_eye.last_ns) * 1e-9), 0.1f)
                                                         : 0.0f;
        g_eye.last_ns = now_ns;
        bi.actor = ped;
        for (int i = 0; i < 3; ++i) bi.anchor[i] = anchor.p[i];
        bi.ragdoll = (body_gate & lg::kBodyGateRagdoll) != 0;
        // RDR1 facts.onFoot(): not ragdolled / attached / covering / on a ladder (GTA IV: + climb, swim, dead, car bit)
        bi.on_foot = (body_gate & (lg::kBodyGateRagdoll | lg::kBodyGateCover | lg::kBodyGateClimbing |
                                   lg::kBodyGateClimb | lg::kBodyGateSwimming | lg::kBodyGateDead |
                                   lg::kBodyGateVehicle | lg::kBodyGateNoPed)) == 0;
        {  // IS_CHAR_DUCKING (sub_822F03C0 -> sub_82413640): *(*(ped+2512)+60) in 53/54/55/57
          const uint32_t mb = LoadU32(base, ped + 2512);
          bi.crouching = GuestPtr(mb) && lg::IsDuckingState(int32_t(LoadU32(base, mb + 60)));
        }
        bi.head_ok = local_ok && std::isfinite(l[2]);
        bi.head_up = l[2];  // world axes: head z - ped z; ped axes: along the ped's up (Z on foot)
        bi.fixed_height = eye_settings.fixed_m;
        return bi;
      };
      if (anchored && anchor.vehicle) {  // CAR-CAMERA: the vehicle speed for the GTA4Body car line
        static uint32_t speed_entity = 0;
        static float speed_p[3] = {};
        const float sx = anchor.p[0] - speed_p[0], sy = anchor.p[1] - speed_p[1], sz = anchor.p[2] - speed_p[2];
        const float sd = std::sqrt(sx * sx + sy * sy + sz * sz);
        if (speed_entity != anchor.entity || sd > 10.0f) {
          speed_entity = anchor.entity;
          g_car_speed = 0.0f;
        } else if (dt > 1e-4f) {
          g_car_speed += (sd / dt - g_car_speed) * std::min(1.0f, dt / 0.3f);
        }
        for (int i = 0; i < 3; ++i) speed_p[i] = anchor.p[i];
      }
      if (anchored && !anchor.vehicle) {
        // (on-foot frames reset the car state, as before the split):
        //  - SA calls seatLatch.Begin on EVERY camera frame with a live player ped, on foot with vehicle == nullptr
        //    (VrCamera.cpp:3570-3684): leaving a car always resets latch.vehicle and clears the seat cache, so the next
        //    entry into the SAME car opens a new capture window even without a get-in frame (warp-in, task 734 already
        //    gone when the vehicle anchor appears). SeatStep(vehicle 0) is that call.
        //  - loco: the latch got LatchUpdate(vehicle false) on every on-foot frame (kExit: phase / entity / has_latch /
        //    has_out reset); without it a re-entry into the same car reused the stale latch at once, a lean recenter on
        //    foot left g_car_head_recenter set for the next entry, and g_car_head_busy stayed stale. The output is the
        //    live value (ignored here).
        gta4_vr_seat::SeatIn si;
        si.vehicle = 0;
        si.serial = gta4_quest_vr::g_car_reset_serial.load(std::memory_order_relaxed);
        si.now_ms = NowMsF();
        si.head_valid = local_ok;
        for (int i = 0; i < 3; ++i) si.head[i] = l[i];
        si.capture_ms = settings.seat_capture_ms;
        g_seat_out = gta4_vr_seat::SeatStep(g_seat, si);
        gta4_vr_head::LatchParams hp;
        hp.mode = settings.car_head_latch;
        const gta4_vr_head::LatchOut ho =
            gta4_vr_head::LatchUpdate(g_car_head, l, anchor.entity, false, g_car_head_recenter, dt, hp, false);
        g_car_head_recenter = false;
        g_car_head_busy = false;
        g_car_head_delta.Step(ho.delta_valid, ho.delta, dt);  // no sample on foot; the 5 s window keeps running
        if (ho.event == gta4_vr_head::Event::kExit) {
          __android_log_print(ANDROID_LOG_WARN, "GTA4Body",
                              "car head latch: exit (on foot) | car seat cache cleared (begins %u captures %u)",
                              g_seat.begins, g_seat.captures);
        }
      }
      if (anchored && anchor.vehicle && settings.car_seat) {
        // ---- CAR PATH, SA SEAT (gta4_vr_car_seat_logic.h SeatStep) ---------------
        // SA VrCamera.cpp:3673-3826: Begin(entering ? none: vehicle, reset serial, now); during the 2 s capture window
        // the seat is this frame's head bone in the vehicle's frame (inside the cabin box), then it is FROZEN until the
        // vehicle or g_car_reset_serial changes. The eye rides the vehicle's CURRENT matrix with no smoothing; during
        // the get-in task the live bone (SA "entry-head", no tau: SA has none). No seat (out of the box): SA's +0.85 m.
        gta4_vr_seat::SeatIn si;
        si.vehicle = anchor.entity;
        si.entering = car_getting_in;
        si.leaving = car_getting_out;  // EYE: the get-out keeps the live head too
        si.serial = gta4_quest_vr::g_car_reset_serial.load(std::memory_order_relaxed);
        si.now_ms = NowMsF();
        si.head_valid = local_ok;
        for (int i = 0; i < 3; ++i) si.head[i] = l[i];
        if (gta4_quest_vr::g_vehicle.load(std::memory_order_relaxed) == anchor.entity) {
          const int kind = gta4_quest_vr::g_vehicle_kind.load(std::memory_order_relaxed);
          si.large_cabin = kind == gta4_quest_vr::kVehHeli || kind == gta4_quest_vr::kVehPlane;
          si.bike = kind == gta4_quest_vr::kVehBike;
        }
        si.capture_ms = settings.seat_capture_ms;
        si.long_box = settings.car_seat_long != 0;
        const gta4_vr_seat::SeatOut so = gta4_vr_seat::SeatStep(g_seat, si);
        g_seat_out = so;
        // CAR BODY RIGID: the seat for the reference check (gta4_vr_car_rigid.cpp; nothing while OFF)
        Gta4VrCarRigidSeat(anchor.entity, si.serial,
                           so.source != gta4_vr_seat::Source::kSeat ? 0 : g_seat.latch.Capture(si.now_ms) ? 1 : 2,
                           g_seat.local);
        if (so.reset || so.first_capture || so.window_closed) {
          // the steer input with every seat event. The frozen seat is the window's LAST sample (SA overwrites while the
          // window is open): a steering pose at the close stays for the ride (a known SA-faithful risk, doc). "closed"
          // also prints the distance to the shadow's settled latch (a rest estimate).
          float sticks[4] = {};
          quest_xr::Sticks(sticks);
          const float steer = LoadF32(base, anchor.entity + 4208);
          float rest_cm = -1.0f;
          if (g_car_head.phase == gta4_vr_head::Phase::kLatched && g_car_head.entity == anchor.entity) {
            const float dr[3] = {g_seat.local[0] - g_car_head.latch[0], g_seat.local[1] - g_car_head.latch[1],
                                 g_seat.local[2] - g_car_head.latch[2]};
            rest_cm = std::sqrt(dr[0] * dr[0] + dr[1] * dr[1] + dr[2] * dr[2]) * 100.0f;
          }
          const float dl[3] = {l[0] - g_seat.local[0], l[1] - g_seat.local[1], l[2] - g_seat.local[2]};
          __android_log_print(ANDROID_LOG_WARN, "GTA4Body",
                              "car seat %s: vehicle %08X serial %llu | seat r %.1f f %.1f u %.1f cm%s | live r %.1f f %.1f "
                              "u %.1f cm (valid %d, live-seat %.1f cm) | steer +4208 %.3f stick x %.2f | shadow rest-seat "
                              "%.1f cm | window %.0f ms | captures %u (long %u) begins %u rejects %u",
                              so.window_closed ? "frozen (window closed)" : so.first_capture ? "captured" : "window open",
                              anchor.entity, (unsigned long long)si.serial, g_seat.local[0] * 100.0f,
                              g_seat.local[1] * 100.0f, g_seat.local[2] * 100.0f, g_seat.long_seat ? " (long box)" : "",
                              l[0] * 100.0f, l[1] * 100.0f, l[2] * 100.0f, int(local_ok),
                              local_ok ? std::sqrt(dl[0] * dl[0] + dl[1] * dl[1] + dl[2] * dl[2]) * 100.0f : -1.0f,
                              steer, sticks[0], rest_cm, settings.seat_capture_ms, g_seat.captures,
                              g_seat.long_captures, g_seat.begins, g_seat.rejects);
        }
        if (so.source == gta4_vr_seat::Source::kFallback) {  // why there is no seat (1 Hz)
          static double next_fb_ms = 0.0;
          if (si.now_ms >= next_fb_ms) {
            next_fb_ms = si.now_ms + 1000.0;
            __android_log_print(ANDROID_LOG_WARN, "GTA4Body",
                                "car seat fallback (+%.2f m): vehicle %08X model %u kind %d | head valid %d r %.1f f %.1f "
                                "u %.1f cm | rejects %u last r %.1f f %.1f u %.1f cm | long box %d large %d",
                                gta4_vr_seat::kVehicleFallbackEyeHeight, anchor.entity,
                                gta4_quest_vr::g_vehicle_model.load(std::memory_order_relaxed),
                                gta4_quest_vr::g_vehicle_kind.load(std::memory_order_relaxed), int(local_ok),
                                l[0] * 100.0f, l[1] * 100.0f, l[2] * 100.0f, g_seat.rejects,
                                g_seat.last_reject[0] * 100.0f, g_seat.last_reject[1] * 100.0f,
                                g_seat.last_reject[2] * 100.0f, int(si.long_box), int(si.large_cabin));
          }
        }
        // The latch as a logged SHADOW (its output is not used): the GTA4Body delta and event counters stay
        // comparable with the sessions.
        if (local_ok) {
          gta4_vr_head::LatchParams hp;
          hp.mode = settings.car_head_latch;
          const gta4_vr_head::LatchOut ho = gta4_vr_head::LatchUpdate(g_car_head, l, anchor.entity, anchor.vehicle,
                                                                       g_car_head_recenter, dt, hp, car_live_head);
          g_car_head_recenter = false;
          g_car_head_busy = car_live_head;
          g_car_head_delta.Step(ho.delta_valid, ho.delta, dt);
          if (ho.event != gta4_vr_head::Event::kNone) {
            __android_log_print(ANDROID_LOG_WARN, "GTA4Body",
                                "car head latch (shadow) %s | live r %.1f f %.1f u %.1f cm | latch r %.1f f %.1f u %.1f "
                                "cm | latches %u timeouts %u refines %u relatches %u releases %u (motion %u)",
                                gta4_vr_head::EventName(ho.event), l[0] * 100.0f, l[1] * 100.0f, l[2] * 100.0f,
                                g_car_head.latch[0] * 100.0f, g_car_head.latch[1] * 100.0f,
                                g_car_head.latch[2] * 100.0f, g_car_head.latches, g_car_head.timeouts,
                                g_car_head.refines, g_car_head.relatches, g_car_head.releases,
                                g_car_head.motion_releases);
          }
        }
        if (so.source == gta4_vr_seat::Source::kSeat || (so.source == gta4_vr_seat::Source::kEntry && local_ok)) {
          for (int i = 0; i < 3; ++i) {
            (&head.x)[i] = anchor.p[i] + anchor.r[i] * so.local[0] + anchor.f[i] * so.local[1] +
                           anchor.u[i] * so.local[2];
          }
        } else if (so.source == gta4_vr_seat::Source::kFallback) {
          head = {anchor.p[0], anchor.p[1], anchor.p[2] + gta4_vr_seat::kVehicleFallbackEyeHeight};
        }  // kEntry without this frame's local head: the bone read above (as without a local head)
        if (car_getting_out && so.source == gta4_vr_seat::Source::kEntry) ++g_eye.car_out_live;
      } else if (anchored && !anchor.vehicle && eye_body) {
        // ---- ON-FOOT BODY PATH (EYE, RDR1 CAMERA BODY: VrCamera.h:466-472) -----------------------------
        // The head point = the ped origin + the calibrated eye height on world Z (AUTO: the animated head joint above
        // the origin, sampled standing still), minus the crouch drop, filtered only while ragdolled; no animation. The
        // head lock (RDR1 default with BODY) moves the drawn body under this eye.
        namespace be = gta4_vr_bodyeye;
        const be::In bi = body_eye_in();
        // ours: another path's head point last frame (the get-out's live head, CAMERA HEAD) -> no jump, RDR1 recovery
        if (g_eye.prev_valid && !g_eye.prev_body && g_eye.prev_call + 1 == g_eye.calls) {
          g_body_eye.SoftStart(g_eye.prev);
        }
        const be::Out bo = g_body_eye.Step(bi);
        head = {bo.point[0], bo.point[1], bo.point[2]};
        eye_body_ran = true;
        ++g_eye.body;
        if (bo.filtering) ++g_eye.filtered;
        if (!bi.head_ok) ++g_eye.no_head;
        g_eye.last_eye = bo.eye;
        g_eye.last_head_up = bi.head_ok ? bi.head_up : -0.01f;
        g_eye.last_src = bo.source;
        // DIP: the steady head height (calibration - the eye's crouch drop); none before the calibration
        g_eye.steady_ok = g_body_eye.calibrated() && !bo.filtering;
        g_eye.steady_up = gta4_vr_bodydip::SteadyUp(g_body_eye.calibration(), bo.height, bo.eye);
        g_eye.steady_call = g_eye.calls;
        if (local_ok) {  // (plan risk 11): the head-bone arc of this second (GTA4Loco "arc"), log only
          const Vec3 hf = Rotate(q, {0.0f, 0.0f, -1.0f});
          g_head_arc.Step(l, std::atan2(-hf.x, -hf.z));
        }
      } else if (local_ok) {
        // vr_head_frame (gta4_vr_ik.cpp StoreHeadLocal): on foot with the body yaw on, l is in WORLD axes about the ped
        // position (the capsule's turn between the skeleton update and this frame does not swing the eye).
        const bool world_axes = gta4_quest_vr::g_head_local_world.load(std::memory_order_relaxed);
        if (anchor.vehicle) {
          // ---- CAR PATH, (debug.gta4.vr_car_seat 0) -------------------------------------------------------------
          // CAR HEAD LATCH: in a vehicle the settled seat point instead of the animated bone (mode 0: the bone; the
          // state machine runs in both modes for the logged delta). Before the smoothing; every switch of the source
          // (live -> latch, release, re-latch) is faded inside LatchUpdate (<= 1.5 * 0.5 m/s * dt per frame on top of
          // the bone's motion), so the 0.6 m reset below never cuts on a latch switch. No latch is taken while the
          // get-in task runs. The recenter flag is set by the lean below, after this point: it arrives one camera frame
          // late, which is harmless (the old latch stays the output until the new settle).
          {
            gta4_vr_head::LatchParams hp;
            hp.mode = settings.car_head_latch;
            const bool getting_in = car_live_head;  // EYE: + the get-out
            const gta4_vr_head::LatchOut ho = gta4_vr_head::LatchUpdate(g_car_head, l, anchor.entity, anchor.vehicle,
                                                                         g_car_head_recenter, dt, hp, getting_in);
            g_car_head_recenter = false;
            g_car_head_busy = getting_in;
            g_car_head_delta.Step(ho.delta_valid, ho.delta, dt);
            if (ho.event != gta4_vr_head::Event::kNone) {
              __android_log_print(ANDROID_LOG_WARN, "GTA4Body",
                                  "car head latch %d: %s | live r %.1f f %.1f u %.1f cm | latch r %.1f f %.1f u %.1f cm "
                                  "after %.2f s | drift %.1f cm/s getting-in %d | latches %u timeouts %u (held %u frames) "
                                  "refines %u relatches %u releases %u (motion %u) blends %u",
                                  hp.mode, gta4_vr_head::EventName(ho.event), l[0] * 100.0f, l[1] * 100.0f,
                                  l[2] * 100.0f, g_car_head.latch[0] * 100.0f, g_car_head.latch[1] * 100.0f,
                                  g_car_head.latch[2] * 100.0f, g_car_head.last_settle_s, g_car_head.drift * 100.0f,
                                  int(getting_in), g_car_head.latches, g_car_head.timeouts, g_car_head.held_timeouts,
                                  g_car_head.refines, g_car_head.relatches, g_car_head.releases,
                                  g_car_head.motion_releases, g_car_head.blends);
            }
            for (int i = 0; i < 3; ++i) l[i] = ho.head[i];
          }
          smooth.Step(l, anchor.entity, false, dt, 0.12f);
          for (int i = 0; i < 3; ++i) {
            (&head.x)[i] = anchor.p[i] + anchor.r[i] * smooth.s[0] + anchor.f[i] * smooth.s[1] +
                           anchor.u[i] * smooth.s[2];
          }
        } else {
          // ---- ON-FOOT PATH ---------------------------------------------------------------------------------------
          // The animated head bone (after the body yaw: the visible neck), smoothed (walk-cycle bob, tau 0.09 s), in
          // the ped's axes or in world axes (vr_head_frame 1).
          smooth.Step(l, anchor.entity, world_axes, dt, 0.09f);
          {  // (plan risk 11): the head-bone arc of this second (GTA4Loco "arc")
            const Vec3 hf = Rotate(q, {0.0f, 0.0f, -1.0f});
            g_head_arc.Step(l, std::atan2(-hf.x, -hf.z));
          }
          const gta4_vr_body::V h = gta4_vr_body::HeadFromLocal(
              {smooth.s[0], smooth.s[1], smooth.s[2]}, {anchor.p[0], anchor.p[1], anchor.p[2]},
              {anchor.r[0], anchor.r[1], anchor.r[2]}, {anchor.f[0], anchor.f[1], anchor.f[2]},
              {anchor.u[0], anchor.u[1], anchor.u[2]}, world_axes);
          head = {h.x, h.y, h.z};
          // VR FIX (gta4_vr_body_eye_logic.h HeadSteady): CAMERA HEAD keeps the joint horizontally, its height is the
          // BODY rig's steady eye on foot (no walk-start / walk-back dip; RDR1 VrCamera.h:12 has no animated height).
          // The rig steps here too (calibration, crouch, ragdoll filter); off foot the joint's height, blended.
          if (eye_settings.head_steady && anchored && !anchor.vehicle) {
            const gta4_vr_bodyeye::In bi = body_eye_in();
            const gta4_vr_bodyeye::Out bo = g_body_eye.Step(bi);
            const float bone[3] = {h.x, h.y, h.z};
            float hp[3] = {};
            g_head_steady.Step(bone, bo, bi.on_foot && !bi.ragdoll, bi.dt, hp);
            head = {hp[0], hp[1], hp[2]};
            g_eye.last_eye = bo.eye;
            g_eye.last_head_up = bi.head_ok ? bi.head_up : -0.01f;
            g_eye.last_src = bo.source;
            // DIP (BODY UNDER EYE): the steady eye leaves the clip's dipping neck below it, as in BODY - the same steady
            // height for the head lock's body lift, only while fully steady (not during the 0.2 s blend)
            g_eye.steady_ok = g_body_eye.calibrated() && !bo.filtering && g_head_steady.w >= 1.f;
            g_eye.steady_up = gta4_vr_bodydip::SteadyUp(g_body_eye.calibration(), bo.height, bo.eye);
            g_eye.steady_call = g_eye.calls;
          } else {
            g_head_steady.Reset();
          }
        }
      }
      {  // EYE: the bob meter (eye point vs the animated head joint, both relative to the ped) + the soft start
        const bool head_ok =
            std::isfinite(head.x + head.y + head.z) && (head.x != 0.0f || head.y != 0.0f || head.z != 0.0f);
        if (anchored && !anchor.vehicle) {
          const float er[3] = {head.x - anchor.p[0], head.y - anchor.p[1], head.z - anchor.p[2]};
          g_eye_bob.Step(er, head_ok, l, local_ok);
          if (!eye_body_ran) ++g_eye.head;
        } else if (anchored) {
          ++g_eye.car;
        }
        g_eye.prev_valid = anchored && head_ok;
        g_eye.prev_body = eye_body_ran;
        g_eye.prev_anchor = anchored ? anchor.entity : 0u;
        g_eye.prev_call = g_eye.calls;
        g_eye.prev[0] = head.x;
        g_eye.prev[1] = head.y;
        g_eye.prev[2] = head.z;
      }
      // CAR-CAMERA: SA suspension Z limiter (VrCamera.cpp:3835-3866) on the seat point's world Z, before the eye
      // offset and the lean; SA runs it in the seated branch only (not during the get-in task, EYE: nor the get-out).
      g_zlim_err = 0.0f;
      if (anchored && anchor.vehicle && settings.car_zlimit && !car_live_head && std::isfinite(head.z)) {
        const float raw_z = head.z;
        head.z = g_zlim.Step(anchor.entity, raw_z, NowMsF());
        g_zlim_err = raw_z - head.z;
      }
      bool m52_knock = false;  // Step 7W: the head lock's kKnock flag
      {  // KNOCK-DOWN VIEW (gta4_vr_car_rigid.cpp; knock_view 0 = the head point unchanged)
        const float rh[3] = {m52_raw_head.x, m52_raw_head.y, m52_raw_head.z};
        const float eh[3] = {head.x, head.y, head.z};
        const float vf[3] = {front.x, front.y, 0.0f};
        float kh[3] = {};
        if (Gta4VrKnockHead(base, ped, anchored && !anchor.vehicle, rh, rh[0] != 0.0f || rh[1] != 0.0f || rh[2] != 0.0f,
                            eh, vf, kh)) {
          head = {kh[0], kh[1], kh[2]};
          m52_knock = true;
        }
      }
      const float dx = head.x - pos.x, dy = head.y - pos.y, dz = head.z - pos.z;
      if (std::isfinite(head.x) && std::isfinite(head.z) && dx * dx + dy * dy + dz * dz < 200.0f * 200.0f &&
          (head.x != 0.0f || head.y != 0.0f || head.z != 0.0f)) {
        Vec3 basis{front.x / flat, front.y / flat, 0.0f};
        // CAR VIEW LOCKED: in a vehicle the view yaw is the vehicle's (the
        // game's chase camera swings around the car on a spring: the whole
        // car shook in the headset), horizon level.
        // CAR-CAMERA: CAR VIEW 2 = LOCKED + TILT (SA carTilt; debug.gta4.vr_car_tilt overrides): locked yaw here, the
        // car's full basis below, after the eye offset.
        const gta4_vr_seat::CarView car_view =
            gta4_vr_seat::ResolveCarView(quest_xr::menu::Setting("car_view", 0), settings.car_tilt);
        if (anchored && anchor.vehicle && car_view.locked) {
          const float vl = std::sqrt(anchor.f[0] * anchor.f[0] + anchor.f[1] * anchor.f[1]);
          if (vl > 0.2f) basis = {anchor.f[0] / vl, anchor.f[1] / vl, 0.0f};
        }
        front = Locomotion(ctx, base, true, basis, q, anchored && anchor.vehicle && car_view.locked);
        up = {0.0f, 0.0f, 1.0f};
        right = {front.y, -front.x, 0.0f};
        {  // LOCO-BACKWARD: this frame's HMD forward in the world and the body yaw gate for the skeleton hook
          const Vec3 hf = Rotate(q, {0.0f, 0.0f, -1.0f});
          const Vec3 w = right * hf.x + up * hf.y + front * (-hf.z);
          const float wf[3] = {w.x, w.y, w.z};
          gta4_vr_loco::PublishHead(hmd.valid, wf, std::asin(std::clamp(w.z, -1.0f, 1.0f)) / kDegrees, body_gate);
        }
        // Eye point (gta4_vr_body::EyeOffset): the head bone + up / forward.
        // The earlier version turned the offset with the headset (neck model)
        // on top of the tracked translation below (the neck swing twice);
        // vr_neck 0 keeps it level while the HMD position is tracked.
        const bool in_car = anchored && anchor.vehicle;
        // TAA: the near field shown without TAA (gta4_vr_taa_hint_logic.h: RDR1's 1.0 m on foot and in a moving
        // vehicle, 0.1 m in a parked / slow one; was the earlier port's 0.8 / 2.5 m).
        quest_xr::SetTaaNearDm(g_taa_near.Update(in_car, g_car_speed));
        if (in_car && settings.car_seat && settings.neck == 0 && hmd.position_valid) {
          // CAR-CAMERA (SA VrCamera.cpp:4163-4186, gta4_vr_car_seat_logic.h SeatEye): height along the car's up,
          // forward / side along the LEVEL view axes (in LEVEL and TILT alike: computed before the basis swap below).
          // Our car eye up / forward (5 / 8 cm) stand where SA has its seat height / kEyeForward; the SA seat
          // calibration (vr_seat_*_cm, default 0) adds on top.
          const gta4_vr_seat::V3 e = gta4_vr_seat::SeatEye(
              {head.x, head.y, head.z}, {anchor.u[0], anchor.u[1], anchor.u[2]}, {front.x, front.y, front.z},
              {right.x, right.y, right.z}, (settings.car_eye_up_cm + settings.seat_height_cm) * 0.01f,
              (settings.car_eye_fwd_cm + settings.seat_fwd_cm) * 0.01f, settings.seat_side_cm * 0.01f);
          pos = {e.x, e.y, e.z};
        } else {
          const gta4_vr_body::V e = gta4_vr_body::EyeOffset(
              settings.neck, {q.x, q.y, q.z, q.w}, (in_car ? settings.car_eye_up_cm : settings.eye_up_cm) * 0.01f,
              (in_car ? settings.car_eye_fwd_cm : settings.eye_fwd_cm) * 0.01f, hmd.position_valid);
          pos = head + right * e.x + up * e.y + front * (-e.z);
          if (in_car) {  // the SA seat calibration on the level axes (vr_car_seat 0 / vr_neck 1 / no position)
            pos = pos + up * (settings.seat_height_cm * 0.01f) + front * (settings.seat_fwd_cm * 0.01f) +
                  right * (settings.seat_side_cm * 0.01f);
          }
        }
        // CAR-CAMERA TILT (SA VrCamera.cpp:4071-4087 carTilt; CAR VIEW 2 / vr_car_tilt 1): the view basis is the
        // car's full basis (orthonormalised); only the view basis and the HMD pose on it tilt (the eye offset above
        // stays as computed). LEVEL (SA's default) keeps up = Z.
        if (in_car && car_view.tilt) {
          gta4_vr_seat::V3 tr, tf, tu;
          if (gta4_vr_seat::CarBasis({anchor.r[0], anchor.r[1], anchor.r[2]}, {anchor.f[0], anchor.f[1], anchor.f[2]},
                                     {anchor.u[0], anchor.u[1], anchor.u[2]}, &tr, &tf, &tu)) {
            right = {tr.x, tr.y, tr.z};
            front = {tf.x, tf.y, tf.z};
            up = {tu.x, tu.y, tu.z};
            if (g_car_turn_yaw != 0.0f) {  // C5 TURN IN CAR: the same offset about the car's up (Rodrigues, f . u = 0)
              const float c = std::cos(g_car_turn_yaw), s = std::sin(g_car_turn_yaw);
              const Vec3 uf{up.y * front.z - up.z * front.y, up.z * front.x - up.x * front.z,
                            up.x * front.y - up.y * front.x};  // up x front
              front = front * c + uf * s;
              right = {front.y * up.z - front.z * up.y, front.z * up.x - front.x * up.z,
                       front.x * up.y - front.y * up.x};  // front x up
            }
          }
        }
        // The headset's own movement (lean, crouch) within 30 cm of the reference (it follows beyond that, so walking
        // around the room does not leave the body). vr_relatch 1: the reference is re-latched on entering / leaving a
        // vehicle and on a recenter jump (only when first person started: up to 30 cm left over for good, e.g. the eye
        // 30 cm below the head after sitting down).
        // BODY-SCALE (vr_lean_y 4 default): the reference height is fixed at the (re)latch, the radius (60 cm) limits
        // the horizontal lean only (RDR1), and the reference re-latches on the recenter epoch (XR space change / VR
        // menu RECENTER) and after a tracking loss > 0.5 s (RDR1 Recenter / Loss) besides the anchor / jump.
        static gta4_vr_body::LeanState lean;
        float lean_d[3] = {};
        // RDR1 counts a head sample only with the TRACKED bits (XrHarness.cpp:488 / :626); VALID alone may be an
        // inferred pose and stays set on Quest when the cameras lose the room, so Loss reads position_tracked.
        const bool track_lost = g_track_loss.Step(hmd.position_valid && hmd.position_tracked, NowMsF());
        if (hmd.position_valid) {
          gta4_vr_body::LeanParams lp;
          lp.free_m = settings.lean_free_cm * 0.01f;
          lp.relatch = settings.relatch;
          gta4_vr_body::LeanModeParams(lp, settings.lean_y, in_car);
          lp.epoch = g_recenter.epoch;
          lp.loss = track_lost;
          lp.vertical_cap_m = settings.lean_y_cap_cm * 0.01f;  // Safety net, 0 = off (default)
          {  // camera frame time: the jump (recenter) threshold grows after a stall, the vertical follow
            static auto lean_last = std::chrono::steady_clock::now();
            const auto lean_now = std::chrono::steady_clock::now();
            lp.dt = std::clamp(std::chrono::duration<float>(lean_now - lean_last).count(), 0.0f, 2.0f);
            lean_last = lean_now;
          }
          const gta4_vr_body::LeanOut lo = gta4_vr_body::LeanUpdate(
              lean, hmd.position, gta4_quest_vr::g_first_person.load(std::memory_order_relaxed),
              anchored ? anchor.entity : 0u, lp);
          if (lo.reason == gta4_vr_body::Relatch::kJump) {
            g_car_head_recenter = true;  // Re-latch the head too
            // CAR-CAMERA (SA RequestRecenter, VrCamera.cpp:29851): a recenter re-opens the seat capture window
            gta4_quest_vr::g_car_reset_serial.fetch_add(1, std::memory_order_relaxed);
          }
          static double start_log_ms = -1e9;
          const bool start_log = lo.reason == gta4_vr_body::Relatch::kStart && NowMsF() - start_log_ms >= 1000.0;
          if (start_log) start_log_ms = NowMsF();
          if (lo.reason != gta4_vr_body::Relatch::kNone) {
            if (gta4_vr_headlock_link::g_on.load(std::memory_order_relaxed)) ++g_lock_relatch;  // 7W: the warp snap
            g_lean_last = lo.reason;
            g_lean_last_was = lo.was;
            g_lean_last_was_y = lo.was_y;
          }
          if (lo.reason != gta4_vr_body::Relatch::kNone && (lo.reason != gta4_vr_body::Relatch::kStart || start_log)) {
            // "was" = the lean right before the re-latch (printed raw, measured after it: always 0.0 cm); start
            // latches are logged too, at most once a second (the session's reference was latched head-down before
            // the first line).
            __android_log_print(ANDROID_LOG_WARN, "GTA4Body",
                                "lean relatch (%s), was %.1f cm (y %.1f) | hmd y %.2f m | mode y %d free %.0f cm | car %d "
                                "epoch %u | relatches %u",
                                gta4_vr_body::RelatchName(lo.reason), lo.was * 100.0f, lo.was_y * 100.0f,
                                hmd.position[1], settings.lean_y, settings.lean_free_cm, int(in_car), g_recenter.epoch,
                                lean.relatches);
          }
          for (int i = 0; i < 3; ++i) lean_d[i] = lo.d[i];
          pos = pos + right * lo.d[0] + up * lo.d[1] + front * (-lo.d[2]);
        }
        // GTA4Body line (debug.gta4.vr_body_log): the eye against the head bone
        // and the anchor, the lean, the arm reach, the head-body yaw.
        if (settings.body_log) {
          static auto next_log = std::chrono::steady_clock::now();
          const auto now_log = std::chrono::steady_clock::now();
          if (now_log >= next_log) {
            next_log = now_log + std::chrono::seconds(1);
            const Vec3 eh{pos.x - head.x, pos.y - head.y, pos.z - head.z};
            float head_above = 0.0f, eye_above = 0.0f;
            if (anchored) {
              head_above = (head.x - anchor.p[0]) * anchor.u[0] + (head.y - anchor.p[1]) * anchor.u[1] +
                           (head.z - anchor.p[2]) * anchor.u[2];
              eye_above = (pos.x - anchor.p[0]) * anchor.u[0] + (pos.y - anchor.p[1]) * anchor.u[1] +
                          (pos.z - anchor.p[2]) * anchor.u[2];
            }
            const Vec3 hf = right * Rotate(q, {0.0f, 0.0f, -1.0f}).x + front * (-Rotate(q, {0.0f, 0.0f, -1.0f}).z);
            const float heading = LoadF32(base, ped + 2544);
            float yaw_diff = 0.0f;
            if (std::isfinite(heading) && hf.x * hf.x + hf.y * hf.y > 0.04f)
              yaw_diff = std::remainder(std::atan2(hf.y, hf.x) - (heading + 1.5707963f), 6.2831853f) / kDegrees;
            float ik[6];
            Gta4VrIkStats(ik);
            const float dl = std::sqrt(lean_d[0] * lean_d[0] + lean_d[1] * lean_d[1] + lean_d[2] * lean_d[2]);
            __android_log_print(
                ANDROID_LOG_WARN, "GTA4Body",
                "car %d neck %d eye-head r %.1f f %.1f u %.1f cm | head %.1f eye %.1f cm above anchor | lean %.1f %.1f "
                "%.1f |%.1f| cm clamp %u relatch %u | hmd y %.2f m pitch %.0f | yaw head-body %.0f | reach L %.0f/%.0f "
                "(-%.1f) R %.0f/%.0f (-%.1f) cm | hmd ipd %.1f mm | head latch %d %s dlat p95 %.1f max %.1f dvert p95 %.1f "
                "max %.1f dfwd p95 %.1f cm n %u%s%s",
                int(in_car), settings.neck, (eh.x * right.x + eh.y * right.y + eh.z * right.z) * 100.0f,
                (eh.x * front.x + eh.y * front.y + eh.z * front.z) * 100.0f, eh.z * 100.0f, head_above * 100.0f,
                eye_above * 100.0f, lean_d[0] * 100.0f, lean_d[1] * 100.0f, lean_d[2] * 100.0f, dl * 100.0f,
                lean.clamped, lean.relatches, hmd.position[1],
                std::asin(std::clamp(Rotate(q, {0.0f, 0.0f, -1.0f}).y, -1.0f, 1.0f)) / kDegrees, yaw_diff, ik[0],
                ik[1], ik[2], ik[3], ik[4], ik[5], hmd.ipd * 1000.0f, settings.car_head_latch,
                g_car_head.phase == gta4_vr_head::Phase::kLatched
                    ? (g_car_head.provisional ? "provisional" : "latched")
                    : (g_car_head.phase == gta4_vr_head::Phase::kSettling ? "settling" : "off"),
                CmOrNeg(g_car_head_delta.lat_p95), CmOrNeg(g_car_head_delta.lat_max),
                CmOrNeg(g_car_head_delta.vert_p95), CmOrNeg(g_car_head_delta.vert_max),
                CmOrNeg(g_car_head_delta.fwd_p95), g_car_head_delta.last_n,
                g_car_head.blend_len > 0.0f ? " blending" : "", g_car_head_busy ? " getting-in" : "");
            {
              // BODY-SCALE lean line: the lean mode, the reference height, the last re-latch (reason and the lean
              // right before it), the recenter epoch, and the eye above the ground (on foot: the eye above the ped
              // root + the root above the lowest skeleton bone, measured every 30 s on foot; in a vehicle: the eye
              // above the vehicle's matrix origin is the "eye ... above anchor" field above).
              if (!in_car && anchored) {
                static auto next_ground = std::chrono::steady_clock::now();
                if (now_log >= next_ground) {
                  next_ground = now_log + std::chrono::seconds(30);
                  uint32_t bones = 0;
                  int32_t lowest = -1;
                  const float r = RootAboveLowestBone(base, anchor.p[2], &bones, &lowest);
                  if (std::isfinite(r)) {
                    g_root_above_ground = r;
                    __android_log_print(ANDROID_LOG_WARN, "GTA4Body",
                                        "ground: ped root %.1f cm above the lowest bone (index %d of %u) | eye %.1f "
                                        "head %.1f cm above the root | eye %.1f cm above the lowest bone | hmd y %.2f m",
                                        r * 100.0f, lowest, bones, eye_above * 100.0f, head_above * 100.0f,
                                        (eye_above + r) * 100.0f, hmd.position[1]);
                  }
                }
              }
              const float eye_ground =
                  !in_car && anchored && std::isfinite(g_root_above_ground) ? eye_above + g_root_above_ground : NAN;
              __android_log_print(ANDROID_LOG_WARN, "GTA4Body",
                                  "lean mode y %d free %.0f cm recenter_event %d | ref y %.2f m d %.1f %.1f %.1f cm | last "
                                  "relatch %s was %.1f (y %.1f) cm | epoch %u (xr %u events %u, menu %u) | eye above "
                                  "ground %.1f cm (root %.1f) | pos valid %d tracked %d | y cap %.0f cm",
                                  settings.lean_y, settings.lean_free_cm, settings.recenter_event, lean.ref[1],
                                  lean_d[0] * 100.0f, lean_d[1] * 100.0f, lean_d[2] * 100.0f,
                                  gta4_vr_body::RelatchName(g_lean_last), g_lean_last_was * 100.0f,
                                  g_lean_last_was_y * 100.0f, g_recenter.epoch, g_recenter.space,
                                  g_recenter.space_events, g_recenter.menu, eye_ground * 100.0f,
                                  g_root_above_ground * 100.0f, int(hmd.position_valid), int(hmd.position_tracked),
                                  settings.lean_y_cap_cm);
            }
            if (in_car) {
              // CAR-CAMERA car line: the seat (SA latch state, the frozen seat in the vehicle frame), the
              // suspension Z limiter (raw - limited, its trend), the car's roll / pitch, speed, the view mode.
              const double now_ms = NowMsF();
              const char* seat_state = !settings.car_seat ? "m33"
                                       : g_seat_out.source == gta4_vr_seat::Source::kEntry ? "entry"
                                       : g_seat_out.source == gta4_vr_seat::Source::kFallback ? "fallback"
                                       : g_seat.latch.Capture(now_ms) ? "capturing"
                                                                       : "captured";
              float roll = 0.0f, pitch = 0.0f;
              gta4_vr_seat::RollPitchDeg({anchor.r[0], anchor.r[1], anchor.r[2]}, {anchor.f[0], anchor.f[1], anchor.f[2]},
                                         &roll, &pitch);
              __android_log_print(
                  ANDROID_LOG_WARN, "GTA4Body",
                  "car seat %s r %.1f f %.1f u %.1f cm (captures %u begins %u serial %llu window %.0f ms) | live r %.1f "
                  "f %.1f u %.1f cm | zlim %d err %.1f cm trend %.1f cm/s | car roll %.1f pitch %.1f deg | speed %.1f "
                  "m/s | view %s%s | seat cm h %.0f f %.0f s %.0f eye up %.0f fwd %.0f",
                  seat_state, g_seat.local[0] * 100.0f, g_seat.local[1] * 100.0f, g_seat.local[2] * 100.0f,
                  g_seat.captures, g_seat.begins,
                  (unsigned long long)gta4_quest_vr::g_car_reset_serial.load(std::memory_order_relaxed),
                  settings.seat_capture_ms, gta4_quest_vr::g_head_local[0].load(std::memory_order_relaxed) * 100.0f,
                  gta4_quest_vr::g_head_local[1].load(std::memory_order_relaxed) * 100.0f,
                  gta4_quest_vr::g_head_local[2].load(std::memory_order_relaxed) * 100.0f, settings.car_zlimit,
                  g_zlim_err * 100.0f, g_zlim.trendRate * 100.0f, roll, pitch, g_car_speed,
                  car_view.locked ? "locked" : "game", car_view.tilt ? "+tilt" : "", settings.seat_height_cm,
                  settings.seat_fwd_cm, settings.seat_side_cm, settings.car_eye_up_cm, settings.car_eye_fwd_cm);
            }
          }
        }
        // CAR-CAMERA (plan M2): the player's task ids every 250 ms for 3 s after the anchor becomes a vehicle (does
        // task 734 cover the seat shuffle and the door close?), with the seat state.
        // The same for the get-OUT. While in a vehicle the task ids are sampled every 250 ms into a 3 s ring; when the
        // anchor leaves the vehicle the ring is printed ("car exit -t s ...") with how long the eye stayed on the
        // frozen seat after the get-out task 738 appeared (SA and this port keep the seat until the anchor switches;
        // the earlier version followed the bone out). The seat is not gated on task 738 as on 734.
        {
          static uint32_t entry_entity = 0;
          static double entry_ms = 0.0, next_ms = 0.0;
          struct ExitSample {
            double ms = 0.0;
            bool leaving = false;
            char seat = '?';
            char list[12 * 12 + 1] = {};
          };
          static ExitSample ring[12];
          static int ring_at = 0, ring_n = 0;
          static double leave_ms = -1.0, next_ring_ms = 0.0;
          const double now_ms = NowMsF();
          const uint32_t e = in_car ? anchor.entity : 0u;
          const auto task_list = [&](char* list, size_t size) {
            int32_t ids[12];
            const int n = TaskIds(base, ped, ids, 12);
            int at = 0;
            list[0] = 0;
            for (int i = 0; i < n && at < int(size) - 12; ++i)
              at += std::snprintf(list + at, size - size_t(at), " %d", ids[i]);
            return n;
          };
          if (e != entry_entity) {
            if (entry_entity && !e) {  // the anchor left the vehicle: the get-out as the camera saw it
              __android_log_print(ANDROID_LOG_WARN, "GTA4Body",
                                  "car exit: vehicle %08X | task 738 seen %.2f s before the anchor left (the eye on the "
                                  "frozen seat meanwhile; -1 = not seen) | %d samples follow",
                                  entry_entity, leave_ms >= 0.0 ? (now_ms - leave_ms) / 1000.0 : -1.0, ring_n);
              for (int k = 0; k < ring_n; ++k) {
                const ExitSample& x = ring[(ring_at - ring_n + k + 24) % 12];
                __android_log_print(ANDROID_LOG_WARN, "GTA4Body", "car exit -%.2f s leaving %d seat %c tasks%s",
                                    (now_ms - x.ms) / 1000.0, int(x.leaving), x.seat, x.list[0] ? x.list : " none");
              }
            }
            entry_entity = e;
            entry_ms = next_ms = next_ring_ms = now_ms;
            ring_at = ring_n = 0;
            leave_ms = -1.0;
          }
          if (e) {
            const bool leaving = gta4_vr_loco::LeavingCar(base, ped);
            if (leaving && leave_ms < 0.0) leave_ms = now_ms;
            if (now_ms >= next_ring_ms) {
              next_ring_ms = now_ms + 250.0;
              ExitSample& x = ring[ring_at];
              x.ms = now_ms;
              x.leaving = leaving;
              x.seat = g_seat_out.source == gta4_vr_seat::Source::kSeat       ? 'S'
                       : g_seat_out.source == gta4_vr_seat::Source::kEntry    ? 'E'
                       : g_seat_out.source == gta4_vr_seat::Source::kFallback ? 'F'
                                                                              : '-';
              task_list(x.list, sizeof(x.list));
              ring_at = (ring_at + 1) % 12;
              ring_n = std::min(ring_n + 1, 12);
            }
          }
          if (e && now_ms - entry_ms <= 3000.0 && now_ms >= next_ms) {
            next_ms = now_ms + 250.0;
            char list[12 * 12 + 1] = {};
            const int n = task_list(list, sizeof(list));
            __android_log_print(ANDROID_LOG_WARN, "GTA4Body", "car entry +%.2f s getting-in %d seat %s tasks%s",
                                (now_ms - entry_ms) / 1000.0, int(car_getting_in),
                                gta4_vr_seat::SourceName(g_seat_out.source), n ? list : " none");
          }
        }
        {  // The head show on this frame's eye -> gta4_vr::g_view_mode (knock_view 0: stays 0)
          const float ep[3] = {pos.x, pos.y, pos.z};
          Gta4VrKnockView(ep, std::isfinite(pos.x + pos.y + pos.z));
        }
        {  // C3 HEAD SHOW (RDR1 distance rule; head_show 0: nothing shown) + C4 car follow / stump eye
          const float ep[3] = {pos.x, pos.y, pos.z};
          const bool eye_ok = std::isfinite(pos.x + pos.y + pos.z);
          const float rh[3] = {m52_raw_head.x, m52_raw_head.y, m52_raw_head.z};
          Gta4VrHeadShowStep(ep, eye_ok, rh, rh[0] != 0.0f || rh[1] != 0.0f || rh[2] != 0.0f,
                             gta4_quest_vr::g_vehicle.load(std::memory_order_relaxed) != 0 ||
                                 (anchored && anchor.vehicle));
          const Vec3 hf = Rotate(q, {0.0f, 0.0f, -1.0f});
          const Vec3 hw = right * hf.x + up * hf.y + front * (-hf.z);
          const float fw[3] = {hw.x, hw.y, hw.z};
          Gta4VrCarRigidHead(ep, fw, (in_car ? settings.car_eye_fwd_cm : settings.eye_fwd_cm) * 0.01f,
                             eye_ok && std::isfinite(hw.x + hw.y + hw.z));
        }
        if (gta4_vr_headlock_link::g_on.load(std::memory_order_relaxed) && anchored && !anchor.vehicle) {
          // Step 7W (head lock ON only): this frame's eye relative to the anchor, the HMD forward (as PublishHead), the
          // eye's forward offset (RDR1 Frame::eyeBack) and how the head point was built, in one piece.
          namespace hl = gta4_vr_headlock_link;
          hl::Sample ls;
          ls.valid = std::isfinite(pos.x + pos.y + pos.z);
          ls.eye_rel[0] = pos.x - anchor.p[0];
          ls.eye_rel[1] = pos.y - anchor.p[1];
          ls.eye_rel[2] = pos.z - anchor.p[2];
          const Vec3 lf = Rotate(q, {0.0f, 0.0f, -1.0f});
          const Vec3 lw = right * lf.x + up * lf.y + front * (-lf.z);
          ls.head_fwd[0] = lw.x;
          ls.head_fwd[1] = lw.y;
          ls.head_fwd[2] = lw.z;
          ls.anchor = anchor.entity;
          ls.eye_back = settings.eye_fwd_cm * 0.01f;
          ls.flags = (local_ok ? hl::kLocalOk : 0u) |
                     (gta4_quest_vr::g_head_local_world.load(std::memory_order_relaxed) ? hl::kWorldAxes : 0u) |
                     (settings.neck == 0 ? hl::kNeck0 : 0u) |
                     (hmd.position_valid && hmd.position_tracked ? hl::kTracked : 0u) | (m52_knock ? hl::kKnock : 0u);
          ls.relatch = g_lock_relatch;
          // DIP: BODY UNDER EYE only with this frame's BODY point and a calibrated height
          ls.dip_on = eye_settings.dip && g_eye.steady_ok && g_eye.steady_call == g_eye.calls &&
                      std::isfinite(g_eye.steady_up);
          ls.steady_up = g_eye.steady_up;
          ls.dip_max = eye_settings.dip_max_m;
          ls.ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count();
          hl::Publish(ls);
        }
        first_person = true;
        if (in_car && anchor.entity) {
          ride_id = anchor.entity;
          for (int i = 0; i < 3; ++i) ride_origin[i] = anchor.p[i];
        }
        // FP hold: this frame's eye point (in the anchor's frame when anchored) and level basis.
        g_fp_last.world = pos;
        g_fp_last.basis = front;
        g_fp_last.up = up;
        g_fp_last.right = right;
        g_fp_last.entity = anchored ? anchor.entity : 0u;
        if (anchored) {
          const Vec3 d{pos.x - anchor.p[0], pos.y - anchor.p[1], pos.z - anchor.p[2]};
          g_fp_last.local = {d.x * anchor.r[0] + d.y * anchor.r[1] + d.z * anchor.r[2],
                             d.x * anchor.f[0] + d.y * anchor.f[1] + d.z * anchor.f[2],
                             d.x * anchor.u[0] + d.y * anchor.u[1] + d.z * anchor.u[2]};
        }
      } else {
        fp_reason = 4;
      }
    }
  }
  // FP hold (debug.gta4.vr_fp_hold frames, default 12; 0 = off): a first-person view that drops out for a few frames
  // (one test failing for a frame) keeps the last eye point - moved with the anchor (the car) - and level basis under
  // the current head rotation, instead of rendering the game's chase camera for that frame ("the same view, only
  // further back"). A real change (cutscene, control off, VIEW menu) shows after the hold.
  g_fp_stats.calls.fetch_add(1, std::memory_order_relaxed);
  {
    static int gap = 1 << 20;
    const int hold = FpHoldFrames();
    if (first_person) {
      gap = 0;
      g_fp_stats.fp.fetch_add(1, std::memory_order_relaxed);
    } else {
      g_fp_stats.reason[std::clamp(fp_reason, 0, 4)].fetch_add(1, std::memory_order_relaxed);
      if (view_fp && head.valid && ++gap <= hold) {
        Vec3 p = g_fp_last.world;
        if (g_fp_last.entity) {
          const uint32_t ped =
              gta4_quest_vr::PedPointer(base, gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed));
          gta4_quest_vr::Anchor a;
          if (ped && gta4_quest_vr::PlayerAnchor(base, ped, &a) && a.entity == g_fp_last.entity) {
            const Vec3 l = g_fp_last.local;
            p = {a.p[0] + a.r[0] * l.x + a.f[0] * l.y + a.u[0] * l.z, a.p[1] + a.r[1] * l.x + a.f[1] * l.y + a.u[1] * l.z,
                 a.p[2] + a.r[2] * l.x + a.f[2] * l.y + a.u[2] * l.z};
          }
        }
        pos = p;
        front = g_fp_last.basis;
        {  // The stored basis (level: up = Z; TILT: the car's), right normalised (gta4_vr_car_seat_logic.h)
          gta4_vr_seat::V3 hf, hu, hr;
          gta4_vr_seat::HoldBasis({front.x, front.y, front.z}, {g_fp_last.up.x, g_fp_last.up.y, g_fp_last.up.z},
                                  {g_fp_last.right.x, g_fp_last.right.y, g_fp_last.right.z}, &hf, &hu, &hr);
          front = {hf.x, hf.y, hf.z};
          up = {hu.x, hu.y, hu.z};
          right = {hr.x, hr.y, hr.z};
        }
        first_person = true;
        g_fp_stats.held.fetch_add(1, std::memory_order_relaxed);
      } else if (gap > hold) {
        g_fp_stats.game_cam.fetch_add(1, std::memory_order_relaxed);
      }
    }
    FpStatsLog();
    EyeLog(eye_settings);  // EYE: GTA4VR "eye" line every 5 s
  }
  gta4_quest_vr::g_first_person.store(first_person, std::memory_order_relaxed);
  if (!first_person) {
    Gta4VrKnockOff();      // The game's camera - view mode 0
    Gta4VrHeadShowOff();   // HEAD SHOW resets, nothing shown
  }
  // TAA: the game's own camera (third person, a cutscene) has no near-field hint - the renderer's
  // gta4_quest_taa_near_m - instead of the last first-person frame's 8 / 25 dm (the FP hold keeps it: first_person).
  if (!first_person) quest_xr::SetTaaNearDm(0);
  if (!first_person) Locomotion(ctx, base, false, front, q);
  if (!first_person) {  // No head for the body yaw (the gate's first-person bit closed); an FP hold keeps the last
    const float none[3] = {0.0f, 1.0f, 0.0f};
    gta4_vr_loco::PublishHead(false, none, 0.0f, gta4_vr_loco::kBodyGateFirstPerson);
  }
  // VR-HUD3: RDR1 cutscene modes (xr_cutscene_logic.h; RDR1 VrCutscene.h). While the cutscene manager plays (the game
  // thread's input poll publishes quest_cutscene::g_active) and the view is the game's camera:
  //  SCREEN       the flat stock view (no head rotation / position): the XR theater shows the whole frame on its screen;
  //  CINEMATIC    the shot's position + LEVEL heading, the head on top re-latched at every cut (look along each new shot);
  //  FIRST PERSON the player's eyes (visible, near the shot), heading followed RDR1-style; else CINEMATIC (counted).
  // debug.gta4.vr_cutscene_off 1 (or a settings mode without VR): the old view (the game camera's basis with the head).
  bool cs_point = false;  // pos below is the composed eye point (stored as in first person)
  {
    const bool cs_on = !first_person && settings.mode >= 1 && quest_cutscene::g_active.load(std::memory_order_relaxed) &&
                       !quest_cutscene::g_kill.load(std::memory_order_relaxed);
    const int cs_mode = quest_cutscene::g_mode.load(std::memory_order_relaxed);
    int effective = -1;
    const char* why = "-";
    quest_cutscene::CamOut out;
    bool composed = false;
    if (cs_on && cs_mode == quest_cutscene::kScreen) {
      q = Quat{0.0f, 0.0f, 0.0f, 1.0f};  // the flat stock view (theater screen)
      cs_point = true;                    // no head position on top
      effective = quest_cutscene::kScreen;
      g_cs_composer.Reset();
    } else if (cs_on && head.valid) {
      static int64_t next_prop_ms = 0;
      static float fp_fwd_cm = 10.0f, fp_up_cm = 5.0f;
      const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now().time_since_epoch()).count();
      if (now_ms >= next_prop_ms) {
        next_prop_ms = now_ms + 1000;
        char text[PROP_VALUE_MAX] = {};
        fp_fwd_cm = 10.0f, fp_up_cm = 5.0f;
        if (__system_property_get("debug.gta4.vr_cs_fp", text) > 0 && text[0]) {
          float a = 0.0f, b = 0.0f;
          if (std::sscanf(text, "%f,%f", &a, &b) == 2 && std::isfinite(a) && std::isfinite(b)) {
            fp_fwd_cm = std::clamp(a, -30.0f, 50.0f);
            fp_up_cm = std::clamp(b, -30.0f, 30.0f);
          }
        }
        g_cs_composer.follow_on = !(__system_property_get("debug.gta4.vr_cs_follow", text) > 0 && text[0] == '0');
      }
      quest_cutscene::CamIn in;
      in.ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                  .count();
      in.mode = cs_mode;
      in.pos = {pos.x, pos.y, pos.z};
      in.fwd = {front.x, front.y, front.z};
      const float hq[4] = {q.x, q.y, q.z, q.w};
      in.hmd_valid = quest_cutscene::HmdYaw(hq, &in.hmd_yaw);
      for (int i = 0; i < 3; ++i) in.hmd_pos[i] = head.position_valid ? head.position[i] : 0.0f;
      in.space_epoch = (uint64_t(head.space_epoch) << 32) | head.recenter_requests;
      if (cs_mode == quest_cutscene::kFirstPerson) in.john = CutsceneJohn(ctx, base, fp_fwd_cm, fp_up_cm, pos);
      composed = g_cs_composer.Step(in, out);
      if (composed) {
        static quest_sw_script::ShotOrigin origin;
        if (out.cut) quest_cutscene::g_cuts.fetch_add(1, std::memory_order_relaxed);
        if (origin.Sample(now_ms, out.cut, in.pos.x, in.pos.y, in.pos.z, in.fwd.x, in.fwd.y, in.fwd.z))
          quest_sw_script::relocated_ms.store(now_ms, std::memory_order_relaxed);
        Vec3 r, u, f;
        {
          quest_cutscene::V3 lr, lu, lf;
          quest_cutscene::LevelBasis(out.heading, &lr, &lu, &lf);
          r = {lr.x, lr.y, lr.z};
          u = {lu.x, lu.y, lu.z};
          f = {lf.x, lf.y, lf.z};
        }
        right = r;
        up = u;
        front = f;
        float lq[4];
        quest_cutscene::LatchedOrientation(out.a0, hq, lq);
        q = Quat{lq[0], lq[1], lq[2], lq[3]};
        Vec3 eye{out.eye.x, out.eye.y, out.eye.z};
        if (settings.mode >= 2 && head.position_valid) {
          float off[3];
          quest_cutscene::LatchedOffset(out.a0, head.position, out.origin, off);
          eye = eye + (right * off[0] + up * off[1] + front * (-off[2]));
        }
        pos = eye;
        cs_point = true;
        effective = out.effective;
        why = out.why;
      } else {
        why = "NOT_COMPOSED";
      }
    } else if (!cs_on) {
      if (g_cs_composer.Active()) {
        g_cs_composer.Reset();
        quest_sw_script::relocated_ms.store(0, std::memory_order_relaxed);
      }
    }
    quest_cutscene::g_engaged.store(effective, std::memory_order_relaxed);
    {
      // CUTSCENE FP: whose head is collapsed. The player's (HideHead, g_fp_player) only when FIRST PERSON rides on the
      // player ped; the cutscene Niko's (skeleton / matrix set hooks, g_cs_collapse) when it rides on him - also while
      // the Composer holds his last good head (his skeleton stays the published one until the run ends).
      namespace cs = quest_cutscene;
      static uint32_t cs_good_skel = 0;  // camera hook only
      const bool fp = composed && effective == cs::kFirstPerson;
      const int src = fp ? out.source : cs::kSrcNone;
      if (fp && src == cs::kSrcCsNiko && !out.held && g_niko_diag.skeleton) cs_good_skel = g_niko_diag.skeleton;
      if (!cs_on || cs_mode != cs::kFirstPerson) cs_good_skel = 0;
      const bool hide = quest_xr::menu::Setting("hide_head", 1) != 0;
      cs::g_cs_skeleton.store(cs_good_skel, std::memory_order_relaxed);
      cs::g_cs_collapse.store(src == cs::kSrcCsNiko && hide && cs_good_skel != 0, std::memory_order_relaxed);
      cs::g_fp_player.store(src == cs::kSrcPlayer, std::memory_order_relaxed);
    }
    if (cs_on || quest_cutscene::g_active.load(std::memory_order_relaxed))
      CutsceneLog(cs_on, cs_mode, effective, composed ? &out : nullptr, why);
    else
      CutsceneLog(false, cs_mode, -1, nullptr, "-");
  }
  // OpenXR (x right, y up, -z forward) -> the camera's own world axes.
  const auto to_world = [&](Vec3 v) { return right * v.x + up * v.y + front * (-v.z); };
  StoreVec(base, frame + 0, to_world(Rotate(q, {1.0f, 0.0f, 0.0f})));
  StoreVec(base, frame + 16, to_world(Rotate(q, {0.0f, 0.0f, -1.0f})));
  StoreVec(base, frame + 32, to_world(Rotate(q, {0.0f, 1.0f, 0.0f})));
  {  // WATER REFL TURN (gta4_vr_refl_turn_logic.h): the rendered view for the water-list builder
    const Vec3 f = to_world(Rotate(q, {0.0f, 0.0f, -1.0f})), u = to_world(Rotate(q, {0.0f, 1.0f, 0.0f}));
    const float f3[3] = {f.x, f.y, f.z}, u3[3] = {u.x, u.y, u.z};
    gta4_vr_reflturn::PublishView(f3, u3);
  }
  {  // VR BOOKMARKS: this frame's rendered view (SAVE POSITION records it; the hold measures it)
    // (without the TDG head sweep, q_hold)
    const Vec3 f = to_world(Rotate(q_hold, {0.0f, 0.0f, -1.0f}));
    const float fwd[3] = {f.x, f.y, f.z}, eye[3] = {pos.x, pos.y, pos.z};
    Gta4VrBookmarkCameraView(fwd, eye, head.orientation, head.valid, first_person);
  }
  // E0 (debug.gta4.vr_eye_center, default 1): the game camera is the LEFT eye (stereo_tape renders the right eye ipd
  // further along the camera right): place it ipd/2 left of the eye point so the eyes sit at -ipd/2 / +ipd/2 around the
  // head like the real ones (the XR layer does the same). The earlier version had the left eye at the head point: the
  // rig was 3.2 cm right of the real eyes and swung around the head on every turn (car interior swam, worn). `pos`
  // itself stays the head point (the hands below are in the head frame).
  // E0 follow-up (quest/xr/xr_eye_logic.h): the shift (the first version's arithmetic) is TAGGED on the committed pose
  // (eye_shift) so the XR layer and AppSW P2 place this frame's left eye where it was rendered, even when the stereo
  // ipd, mono or the prop changed before the frame is shown (the ipd here is the recorder's previous frame's).
  Vec3 eye_shift{0.0f, 0.0f, 0.0f};
  const float eye_shift_m = quest_eye::CameraEyeShift(quest_xr::EyeCenterMode(), head.valid, quest_xr::StereoIpd());
  if (eye_shift_m != 0.0f) eye_shift = to_world(Rotate(q, {1.0f, 0.0f, 0.0f})) * eye_shift_m;
  if (first_person || cs_point) {  // VR-HUD3: a composed cutscene eye point is stored as the first-person one
    StoreVec(base, frame + 48, pos + eye_shift);
  } else if (settings.mode >= 2 && head.position_valid) {
    StoreVec(base, frame + 48,
             pos + to_world({head.position[0], head.position[1], head.position[2]}) + eye_shift);
  } else if (head.valid && (eye_shift.x != 0.0f || eye_shift.y != 0.0f || eye_shift.z != 0.0f)) {
    StoreVec(base, frame + 48, pos + eye_shift);  // the game's own camera point, head-rotated: same pivot rule
  }
  // VR hands: the Touch grip poses (head frame) in game world space with the
  // same eye point and basis as the camera (first person only).
  {
    gta4_quest_vr::VrHands hands;
    if (first_person && head.valid) {
      for (int h = 0; h < 2; ++h) {
        if (!head.hand_valid[h]) continue;
        const Quat hq{head.hand_orientation[h][0], head.hand_orientation[h][1],
                      head.hand_orientation[h][2], head.hand_orientation[h][3]};
        const Vec3 world = pos + to_world(Rotate(q, {head.hand_position[h][0],
                                                     head.hand_position[h][1],
                                                     head.hand_position[h][2]}));
        const Vec3 ax = to_world(Rotate(q, Rotate(hq, {1.0f, 0.0f, 0.0f})));
        const Vec3 ay = to_world(Rotate(q, Rotate(hq, {0.0f, 1.0f, 0.0f})));
        const Vec3 az = to_world(Rotate(q, Rotate(hq, {0.0f, 0.0f, 1.0f})));
        const Vec3* src[4] = {&world, &ax, &ay, &az};
        float* dst[4] = {hands.pos[h], hands.x[h], hands.y[h], hands.z[h]};
        for (int i = 0; i < 4; ++i) {
          dst[i][0] = src[i]->x;
          dst[i][1] = src[i]->y;
          dst[i][2] = src[i]->z;
        }
        hands.valid[h] = true;
      }
      hands.body_right[0] = right.x;
      hands.body_right[1] = right.y;
      hands.body_right[2] = right.z;
      hands.pose_serial = head.serial;
      if (const int h = head.calib_hand; (h == 0 || h == 1) && hands.valid[h]) {
        const float *cp = head.calib_position, *cq = head.calib_orientation;
        const Vec3 at = pos + to_world(Rotate(q, {cp[0], cp[1], cp[2]}));
        const Vec3 aim = to_world(Rotate(q, Rotate(Quat{cq[0], cq[1], cq[2], cq[3]}, {0.0f, -0.70710678f, -0.70710678f})));
        hands.calib_hand = h;
        hands.calib_pos[0] = at.x, hands.calib_pos[1] = at.y, hands.calib_pos[2] = at.z;
        hands.calib_aim[0] = aim.x, hands.calib_aim[1] = aim.y, hands.calib_aim[2] = aim.z;
      }
    }
    {
      std::lock_guard<std::mutex> lock(gta4_quest_vr::g_hands_mutex);
      hands.serial = gta4_quest_vr::g_hands.serial + 1;
      gta4_quest_vr::g_hands = hands;
    }
    // quest/xr/quest_hud.h; HUD MODE RDR1 only, else one relaxed load: the mapping the hands above use (world = pos
    // + to_world(LOCAL offset from the head)), for the car minimap quad left of the wheel.
    if (quest_hud::On()) {
      const float p3[3] = {pos.x, pos.y, pos.z}, r3[3] = {right.x, right.y, right.z}, u3[3] = {up.x, up.y, up.z},
                  f3[3] = {front.x, front.y, front.z};
      quest_hud::NoteCamera(p3, r3, u3, f3, head.position, first_person && head.valid && head.position_valid,
                            gta4_quest_vr::g_vehicle.load(std::memory_order_relaxed));
    }
    // driving: the same frame's hands (head point = the axis-sign reference); with no hand on the rim it overrides
    // nothing.
    const float head_point[3] = {pos.x, pos.y, pos.z};
    Gta4VrDriveCamera(base, hands, first_person, head_point);
  }
  // The VR frustum: vertical FOV here, aspect through the aspect hooks.
  const bool frustum = head.valid && head.render_tan_w > 0.0f && head.render_tan_h > 0.0f;
  if (frustum) {
    StoreF32(base, frame + kFrameFov, 2.0f * std::atan(head.render_tan_h) / kDegrees);
    vr_aspect.store(head.render_tan_w / head.render_tan_h, std::memory_order_relaxed);
  } else {
    vr_aspect.store(0.0f, std::memory_order_relaxed);
  }
  if (head.valid) {
    const Vec3 r = LoadVec(base, frame + 0), u = LoadVec(base, frame + 32);
    const float right_world[3] = {r.x, r.y, r.z}, up_world[3] = {u.x, u.y, u.z};
    quest_xr::HeadPose committed = head;
    committed.eye_shift = eye_shift_m;  // E0 follow-up: the frame's left-eye shift (0 = none)
    committed.ride_id = first_person ? ride_id : 0;
    // Same game timer used by the T records in gta4_vr_ghost.cpp.
    committed.ride_game_ms = committed.ride_id ? LoadU32(base, 0x82C6C2A4u) : 0;
    for (int i = 0; i < 3; ++i) committed.ride_origin[i] = ride_origin[i];
    quest_xr::CommitCamera(right_world, up_world, committed);
  }
  if (g_tdg_turn != 0.0f) {  // the TDG A/B arm debug.gta4.tdg_ab_hold_ped (gta4_vr_loco.cpp H1)
    gta4_vr_loco::g_stick_turn_ns.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                            std::chrono::steady_clock::now().time_since_epoch())
                                            .count(),
                                        std::memory_order_relaxed);
  }
  quest_xr::HitchCamFrame(quest_cutscene::g_active.load(std::memory_order_relaxed),  // HCH (one load off)
                          gta4_quest_vr::g_vehicle.load(std::memory_order_relaxed) != 0);
  Gta4VrSweepCamera(base);  // CUTSWEEP (one relaxed load unless a sweep scene runs)
  {  // TDG: classify this camera frame, the yaws of view / game camera / HMD / ped (off: TdgCameraFrame only
     // re-reads debug.gta4.tdg once a second)
    quest_xr::TdgCamIn tin;
    tin.turn_delta_rad = g_tdg_turn;
    float sticks[4];
    quest_xr::Sticks(sticks);
    tin.left_mag = std::sqrt(sticks[0] * sticks[0] + sticks[1] * sticks[1]);
    // the rendered head rotation (HMD + debug yaw / bookmark hold offsets + the sweep): q
    tin.hmd_q[0] = q.x;
    tin.hmd_q[1] = q.y;
    tin.hmd_q[2] = q.z;
    tin.hmd_q[3] = q.w;
    tin.hmd_valid = true;
    tin.view_yaw = std::atan2(front.y, front.x);
    tin.game_cam_yaw = std::atan2(tdg_game_front.y, tdg_game_front.x);
    const uint32_t tped =
        gta4_quest_vr::PedPointer(base, gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed));
    tin.ped_heading = tped ? LoadF32(base, tped + 2544) : NAN;
    tin.on_foot = gta4_quest_vr::g_on_foot.load(std::memory_order_relaxed);
    tin.in_vehicle = gta4_quest_vr::g_vehicle.load(std::memory_order_relaxed) != 0;
    quest_xr::TdgCameraFrame(tin);
  }
  g_tdg_turn = 0.0f;  // (a frame without Locomotion applies no turn)

  __imp__sub_8223C288(ctx, base);
  // The copy below goes back to the game's own camera, which hangs metres behind the player in third person. The render
  // phases trace the camera's interior room to that copy, so keep the rendered eye for them (RoomEye).
  std::memcpy(g_room_eye.position, base + frame + 48, 16);
  {
    const float ipd = head.valid ? quest_xr::StereoIpd() : 0.0f;
    const auto room_vec = [](Vec3 v) { return gta4_vr_room::Vec{v.x, v.y, v.z}; };
    g_room_eye.left = room_vec(LoadVec(base, frame + 48));
    g_room_eye.right = g_room_eye.left + room_vec(LoadVec(base, frame)) * (std::isfinite(ipd) ? ipd : 0.0f);
    Vec3 shot;
    static_assert(kVectorsSize == 64);
    float authored[3];
    for (int i = 0; i < 3; ++i) {
      uint32_t bits;
      std::memcpy(&bits, saved + 48 + 4 * i, 4);
      bits = __builtin_bswap32(bits);
      std::memcpy(&authored[i], &bits, 4);
    }
    shot = {authored[0], authored[1], authored[2]};
    g_room_eye.shot = room_vec(shot);
  }
  g_room_eye.viewport = owner;
  IkTimingTest(ctx, base);
  Gta4VrIkArmWatch(base);
  Gta4VrHeadAuditCamera(base, head.session_changes, int(head.session_state));  // HEAD-HIDE H0 (vr_head_audit)

  {  // C2 WEAPON AIM / C9 THROWABLES: GAME + no log = settings re-read only (500 ms); basis = to_world's (LOCAL -> world)
    const float basis9[9] = {right.x, right.y, right.z, up.x, up.y, up.z, front.x, front.y, front.z};
    Gta4VrWeaponFrame(base, base + frame, saved, first_person, basis9);
  }
  // Gameplay keeps the game's own camera: restore the vectors of the frame
  // and of the CViewport copy written by the original (fov/near/far there
  // keep any script overrides).
  std::memcpy(base + frame, saved, kVectorsSize);
  std::memcpy(base + owner + kGameplayCopy, saved, kVectorsSize);
  if (frustum) {
    std::memcpy(base + frame + kFrameFov, saved_fov, 4);
    std::memcpy(base + owner + kGameplayCopy + kFrameFov, saved_fov, 4);
  }
}
