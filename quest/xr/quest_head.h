// The latest HMD pose for the game camera, and the pairing of presented game
// frames with the head pose they were rendered from. No Vulkan / OpenXR types,
// so game hooks (libmain) and the gta4_native renderer plugin can include it.
#pragma once

#include <cstdint>

#include "quest_hud_clean.h"

#define QUEST_XR_EXPORT __attribute__((visibility("default")))

namespace quest_xr {

// Head (VIEW space) in the session's LOCAL space at the predicted display
// time of the newest XR frame. OpenXR axes: +x right, +y up, -z forward,
// metres. eye_fov: tangents of the left/right/up/down half-angles of each eye
// (left < 0 < right, down < 0 < up), from xrLocateViews.
struct HeadPose {
  bool valid = false;           // orientation valid
  bool position_valid = false;  // position tracked (false in 3DoF / untracked)
  // XR_SPACE_LOCATION_POSITION_TRACKED_BIT. VALID may be an inferred pose and usually stays set on Quest when
  // positional tracking is lost; TRACKED clears. The lean's Loss re-latch (RDR1 XrHarness.cpp:488 / :626 count a head
  // sample only with the TRACKED bits) reads this one.
  bool position_tracked = false;
  float orientation[4] = {0.0f, 0.0f, 0.0f, 1.0f};  // x, y, z, w
  float position[3] = {0.0f, 0.0f, 0.0f};
  float eye_fov[2][4] = {};  // [eye][left, right, up, down] as tangents
  // Symmetric mono render frustum covering both eyes (tangents of the half
  // angles); 0 until the views are located.
  float render_tan_w = 0.0f, render_tan_h = 0.0f;
  int64_t display_time = 0;  // XrTime (ns)
  // Distance between the eyes (OpenXR view poses), metres; 0 = unknown.
  float ipd = 0.0f;
  // E0 follow-up (quest/xr/xr_eye_logic.h): the game camera's (left eye's) offset from the head point along the head
  // +x axis, metres, as the camera hook applied it to the frame rendered with this pose (-ipd/2 with
  // debug.gta4.vr_eye_center 1 / 2, 0 = the earlier version / mono / no shift). 0 in the XR thread's publication; the
  // camera hook sets it on the pose it commits. The XR layer (mode 1) and AppSW P2's delta pose use it.
  float eye_shift = 0.0f;
  // the stereo ipd the recorder rendered THIS frame's right eye with (metres, offset from the left eye along the
  // camera right; 0 = mono), tagged by stereo_tape BeginFrame on the guest image's tag (TagFrameStereoIpd) right after
  // TagGuestImage; -1 (quest_eye::kFrameIpdUntagged) = untagged (every pose before that tag: the XR publication,
  // commits, presents). The XR layer (vr_eye_center 1) places the right view at eye_shift + frame_ipd instead of the
  // present-time stereo ipd (by then usually the next frame's).
  float frame_ipd = -1.0f;
  // The picture saved under the panels of this frame (quest_hud_clean.h; set by the recorder on the guest image's tag).
  quest_hud_clean::Frame hud_clean;
  // E0 diagnostic ("XR eye" line): xrLocateViews eye positions in the head (VIEW) space at display_time
  // (PublishHead's own locate, no extra call); valid when that locate succeeded with 2 views.
  bool eye_pos_valid = false;
  float eye_pos[2][3] = {};
  // VR hands: the Touch grip poses in the head (VIEW) space at the same time
  // (OpenXR grip: -z along the fingers, +y up out of the fist).
  bool hand_valid[2] = {false, false};
  float hand_position[2][3] = {};
  float hand_orientation[2][4] = {{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
  // WEAPON CALIBRATION: the hand whose pose above is calibrated (-1 none) and that hand's own pose (head space).
  int calib_hand = -1;
  float calib_position[3] = {};
  float calib_orientation[4] = {0.0f, 0.0f, 0.0f, 1.0f};
  uint32_t serial = 0;
  // BODY-SCALE: when this pose was published, the count of XR reference-space changes of the LOCAL / STAGE space
  // (XrEventDataReferenceSpaceChangePending: the Oculus recenter / Guardian change; counted on the first pose located
  // at or after the event's changeTime, as RDR1 XrHarness pendingSpaceChange_) and of VR menu RECENTER requests
  // (RequestRecenter). The camera hook re-latches the 6DoF lean reference and bumps the car seat reset serial when
  // either grows (gta4_vr_body_logic.h RecenterEpoch).
  uint32_t space_epoch = 0;
  uint32_t recenter_requests = 0;
  // HEAD-HIDE H0: the XR session state (XrSessionState value, 0 unknown) and the count of
  // XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED events so far, when this pose was published (the head audit's "focus-state
  // change" trigger: the Quest system menu takes focus, FOCUSED -> VISIBLE and back).
  int32_t session_state = 0;
  uint32_t session_changes = 0;
  // Origin of the moving reference frame for this first-person camera
  // commit. Zero in published tracking samples and non-vehicle views.
  uint32_t ride_id = 0, ride_game_ms = 0;
  float ride_origin[3] = {};
};

QUEST_XR_EXPORT HeadPose ReadHeadPose();
// BODY-SCALE: VR menu RECENTER (SA RequestRecenter: the lean origin and the car seat re-latch on the next camera frame;
// the yaw stays the system's: the Oculus recenter turns LOCAL itself and arrives as a space change). Any thread.
QUEST_XR_EXPORT void RequestRecenter();
// PAUSE ON SYSTEM MENU (quest_sys_pause.h): the last XrSessionState, 0 before the first event. Any thread.
QUEST_XR_EXPORT int SessionState();

// VR locomotion (game thread, camera hook): while on, the left stick the game
// sees is rotated so that "forward" is where the player looks: by the head's
// yaw in the VR view basis plus `basis_offset` (radians, CCW: the view basis
// yaw minus the game camera's yaw, which the game moves the ped relative to),
// and the right stick X is withheld from the game (it turns the VR view basis
// instead). Sticks() is the raw left and right stick (-1..1).
QUEST_XR_EXPORT void SetStickHeadRelative(bool on, float basis_offset);
QUEST_XR_EXPORT void Sticks(float out[4]);
// VR parity C5 TURN IN CAR (gta4_vr_camera.cpp): while on, the right stick X is withheld from the game (it turns the VR
// view on the car's locked basis); the left stick is NOT rotated (it steers). Off = as before.
QUEST_XR_EXPORT void SetRightStickTurn(bool on);
// VR parity C5 LOCOMOTION FREE RDR1 (quest_stick_lift.h): the left stick the game sees with a magnitude in [from, to) is
// raised to `to` (RDR1's 0.15 dead zone onto the game's 0.25). from <= 0 = off (as before).
QUEST_XR_EXPORT void SetStickDeadZoneLift(float from, float to);

// Driving (quest/vr/gta4_vr_drive.cpp). The analog Touch grip / trigger (0..1) of a hand (0 left, 1 right) as the
// XR thread last read them (0 while the session is not focused).
QUEST_XR_EXPORT void GetGripTrigger(int hand, float* grip, float* trigger);
// Game thread (camera hook), every frame while the player drives with VR DRIVE on. While `on` (a hand holds the wheel)
// the pad's left stick X is replaced by `left_x` (feed A: the precompensated wheel output); off: the stick is untouched.
// hand_flags: kDriveGrab* = that hand holds the rim (its grip's LB / RB is masked); kDriveBand* = that hand is in the
// rim band AND its grab latch could grab a squeeze starting now (armed, not held): such a squeeze is claimed for the
// wheel until it grabs or can no longer grab (quest_drive_grip.h GripOwner), any other squeeze stays LB / RB.
// kDriveHandbrake*: while `on`, A is sent as LB / RB (debug.gta4.vr_drive_hb). A state older than 250 ms is ignored
// (game thread stalled or the hook stopped calling). Values = quest_drive_grip.h.
// kDriveOwnGrips (C1): the driver of a car with VR DRIVE = WHEEL: both grips are never LB / RB, A is the handbrake
// button even with no hand on the wheel, B + one grip = drive-by FIRE (LB), as in the San Andreas VR port.
constexpr uint32_t kDriveGrabL = 1u, kDriveGrabR = 2u, kDriveBandL = 4u, kDriveBandR = 8u;
constexpr uint32_t kDriveHandbrakeLB = 16u, kDriveHandbrakeRB = 32u, kDriveOwnGrips = 64u;
constexpr uint32_t kBikeLeanBack = 128u, kBikeLeanForward = 256u, kBikeGasShift = 16u;
constexpr uint32_t kDrivePhoneCall = 1024u;  // = quest_drive_grip.h kPhoneCall
constexpr uint32_t kDrivePhone = 512u;  // the phone is up in the vehicle: A and B are the phone's (quest_drive_grip.h kPhone)
QUEST_XR_EXPORT void SetDriveOverride(bool on, float left_x, uint32_t hand_flags);
// The phone and the radio on X / the right stick (quest_car_pad.h kVehicle ...; the player's update, 0 after 250 ms).
QUEST_XR_EXPORT void SetCarPad(uint32_t flags);
// skeleton thread, only while debug.gta4.vr_arm_2h 1: the support hand on a two-handed weapon. hand_flags = kDriveGrabL
// (the left hand holds the fore-end: its LB is masked) | kDriveBandL (in the fore-end zone with a press able to
// capture: such a squeeze is claimed like the wheel's, quest_drive_grip.h GripOwner). OR-ed into the wheel's flags;
// older than 250 ms = 0 (never called = the pad as before).
QUEST_XR_EXPORT void SetSupportGrip(uint32_t hand_flags);
// WPN P1 HOLSTERS (script thread, quest/vr/gta4_vr_holsters.cpp): while `own_mask` has a hand's bit (1 left, 2 right)
// that hand's grip is the holster grip (draw / hold / put away) and never LB / RB (RDR1 VrWheel blocks LB in gameplay
// while the holsters are on; RDR1 has no cover on a grip). Bit 4 (WPN P2): the weapon is held in the LEFT hand - the
// pad's triggers swap (left trigger = RT fire, right = LT aim). Bit 8 (WPN P3): the thrown pistol flies - both pad
// triggers are 0 (no hand holds the weapon: nothing fires / aims). Older than 250 ms = 0 (never called / HOLSTERS OFF =
// the pad as before).
QUEST_XR_EXPORT void SetHolsterGrip(uint32_t own_mask);
QUEST_XR_EXPORT bool HolsterGrips();  // the holsters own both grips now (on foot, HOLSTERS on): no LB / RB from them
// VR-MENU-NAV (game thread, gta4_input_hooks.cpp sub_828CCD60 -> quest/vr/gta4_vr_actions.cpp Gta4VrFrontendNote, every
// pad poll): the poll's frontend word (quest_frontend_pad.h GameWord: upstream frontend_active / map_active / pause
// visible / screen). GameFrontendWord = that word while younger than 250 ms, else 0 (never set = 0).
QUEST_XR_EXPORT void SetGameFrontend(uint32_t word);
QUEST_XR_EXPORT uint32_t GameFrontendWord();
QUEST_XR_EXPORT int64_t GameFrontendAgeMs();  // -1 = never set (the menu pad log)
// Vr-scope (main thread, quest/vr/gta4_vr_weapon.cpp FireFrame, every camera frame): the weapon type held in VR hand
// `hand` (0 left, 1 right) that may get the RDR1 scope lens (16 / 17 snipers: on foot, first person, WEAPON AIM RDR1),
// else type -1. Older than 250 ms = no lens (never called = no lens, the pad as before).
QUEST_XR_EXPORT void SetScopeWeapon(int type, int hand);
// That weapon as drawn (gta4_vr_scope_gun.h Correction; the weapon placement hooks): the rigid move from its place in a
// steady right hand to where it was placed for the frame of head sample `serial`, in the frame of the grip holding it
// (axes = the rotation's columns, metres).
struct ScopeGun {
  uint32_t serial = 0;
  int type = -1, hand = -1;
  float x[3] = {1, 0, 0}, y[3] = {0, 1, 0}, z[3] = {0, 0, 1}, d[3] = {};
  int64_t ms = 0;  // set by SetScopeGun
};
QUEST_XR_EXPORT void SetScopeGun(const ScopeGun& gun);
// The line through the reticle's centre of the last pair shown while the player aims through the scope (any thread;
// xr_scope_logic.h SightOf): direction and the source eye relative to the holding grip, LOCAL space, metres. False when
// none is younger than max_age_ms.
struct ScopeSight {
  float dir[3];
  float eye_from_grip[3];
  int hand;
};
QUEST_XR_EXPORT bool ReadScopeSight(ScopeSight* out, int64_t max_age_ms);
// (quest_hand_inject.h): while a debug.gta4.xr_hand_script script drives the Touch controllers, true and
// "<script>:<phase>" in `out` (the probes log per phase); false = the real controllers.
QUEST_XR_EXPORT bool HandInjectPhase(char* out, int n);
// A haptic pulse on a Touch controller (any thread; the XR thread applies it on its next poll, over the game's rumble
// for its duration): amplitude 0..1, duration in ms (the game's rumble path uses fixed 100 ms pulses).
QUEST_XR_EXPORT void Pulse(int hand, float amplitude, int ms);

// Stereo layer (recorder thread): the eye separation the right eye is rendered
// with (metres, right eye = left eye + ipd along the camera right); the XR
// layer places the right view there.
QUEST_XR_EXPORT void SetStereoIpd(float ipd);
// The stereo ipd of the last stereo frame (0 = mono), and debug.gta4.vr_eye_center (default 1): the eyes at -ipd/2
// / +ipd/2 around the head point (the game camera is moved ipd/2 to the left, the XR layer places the eyes there).
// 0 = (left eye = head point, right = head + ipd: the whole rig 3.2 cm right of the real eyes, near geometry swam
// on head turns).
QUEST_XR_EXPORT float StereoIpd();
QUEST_XR_EXPORT bool EyeCenter();  // EyeCenterMode() != 0
// E0 follow-up: debug.gta4.vr_eye_center as a mode (quest/xr/xr_eye_logic.h: 0, 1 tagged (default), 2 the first
// version's layer); re-read every 64 calls of EyeCenter / EyeCenterMode.
QUEST_XR_EXPORT int EyeCenterMode();

// Game thread (final camera hook): the camera basis the game will render with
// (world-space right and up, Z-up, unit length) and the head pose it was made
// from.
QUEST_XR_EXPORT void CommitCamera(const float right[3], const float up[3], const HeadPose& pose);

// Guest render thread, Scene->GBuffer phase: the scene viewport's view
// inverse (rows: right, up, -front, position; row-major floats from
// grcViewport+0x140). Paired with a committed camera; the pose is held for
// the frame being rendered.
QUEST_XR_EXPORT void FrameCamera(const float view_inverse[16]);
// Right after FrameCamera, the scene viewport's projection (row-major, row-vector, grcViewport+0x1C0) of the same
// frame; recorded with it by present id (nothing unless debug.gta4.xr_appsw 2 is live; also kept as the TAA
// camera's projection while TaaCameraWanted).
QUEST_XR_EXPORT void FrameProjection(const float projection[16]);
// Guest render thread, D3D Present: the held pose belongs to `present_id`.
QUEST_XR_EXPORT void FramePresented(uint64_t present_id);
// Renderer: guest output image `image` (a VkImage handle) now holds the
// frame of `present_id`; the XR runtime shows it with that frame's pose.
QUEST_XR_EXPORT void TagGuestImage(uint64_t image, uint64_t present_id);
// E0 follow-up (recorder thread, stereo_tape BeginFrame, after its UpdateRightMatrix): the stereo ipd the frame
// being recorded into guest output `image` renders its right eye with (0 = mono); sets HeadPose::frame_ipd on the
// newest tag of that image (the one TagGuestImage just made for this frame). No tag of `image`: nothing (the layer
// then falls back to the present-time ipd).
QUEST_XR_EXPORT void TagFrameStereoIpd(uint64_t image, float ipd);
// TAA (quest/deferred/nd_taa.inc): the TAA near field in decimetres (what is nearer is shown without TAA: it moves
// with the player / vehicle, not the world). Game thread (VR camera hook, every frame): on foot 8, in a vehicle 25
// (an earlier port values; 0 = no hint, the renderer's gta4_quest_taa_near_m).
// Recorder: TaaNearDm. Both platforms. The hook sets 0 outside first person (theater, the game's own camera): the
// renderer then uses the cvar.
QUEST_XR_EXPORT void SetTaaNearDm(uint32_t decimetres);
QUEST_XR_EXPORT uint32_t TaaNearDm();
// The game picture is shown on the flat theater screen (quest_theater::g_full_frames: whole frames are rendered): the
// renderer's TAA IN 2D. A relaxed load; false off Android.
QUEST_XR_EXPORT bool FlatScreen();
// ... and it is up for a cutscene, not for a pause menu or a loading screen on its way out.
QUEST_XR_EXPORT bool FlatPicture();
// TAA: whether TAA WORKS - changed the picture within the last ~36 recorded frames (nd_taa_logic.h NdTaaWorking;
// false at once for TAA off, tripped or init refused, and after ~1 s of refused frames). Recorder (TaaFrameStart /
// TaaAtCommand, while taa_ exists): SetTaaOn; XR thread (SharpenMode, once a second): TaaOn - the VR menu's SHARPEN
// AUTO is then OFF (quest_taa_menu.h SharpenAutoMode). Both platforms; a relaxed atomic.
QUEST_XR_EXPORT void SetTaaOn(bool on);
QUEST_XR_EXPORT bool TaaOn();
// (VR menu PAIR DELIVERY, quest/xr/xr_pair_rule_logic.h): the D2 host gate is latched for this device
// (debug.gta4.xr_hgate set, or the menu's EARLY PAIR + GATE with the prop empty and the lock on; xr_hgate.inc
// HgReadLaunch at CreateVulkanDevice). For the renderer's "a gate cuts the tape" guards (nd_taa.inc V6). Valid after
// the device's creation; false otherwise and off Android.
QUEST_XR_EXPORT bool HostGateLatched();
// TAA camera: the frame camera of a present, the record AppSW P2 uses. Recorder thread: TaaCameraWanted(true) while TAA
// is on (off: FrameCamera / FrameProjection / FramePresented pay one relaxed load, nothing is stored); then every
// FramePresented keeps, in the 16-entry present ring under its id, the view inverse of the camera bound to that present
// (the F1 camera FIFO entry when debug.gta4.xr_cam_fifo is on
// - the device default - else the last FrameCamera before the Present, HEAD's last-wins) and the scene projection (the
// FIFO entry's own P when P2 queued one, else the latest FrameProjection: the frustum only changes with the VR FOV).
// TaaFrameView(id): true when the ring holds `id`; *flags kTaaViewVi / kTaaViewP / kTaaViewViFifo / kTaaViewPFifo say
// which matrices are set (vi / P are written only when set). Android only (else false).
inline constexpr uint32_t kTaaViewVi = 1u, kTaaViewP = 2u, kTaaViewViFifo = 4u, kTaaViewPFifo = 8u;
QUEST_XR_EXPORT void TaaCameraWanted(bool on);
// WATER REFL WARP (quest/water/water_warp.inc): the same record for the water warp (recorder thread; the record
// runs while TAA or the warp wants it).
QUEST_XR_EXPORT void WaterCameraWanted(bool on);
QUEST_XR_EXPORT bool TaaFrameView(uint64_t present_id, float view_inverse[16], float projection[16], uint32_t* flags);

// Recorder: a panel's box is being drawn, so the picture under it is to be saved before the first interface draw
// (quest_hud_clean.h; quest_stereo::HudCleanRecord does it).
QUEST_XR_EXPORT bool HudCleanWanted(uint32_t width, uint32_t height);

}  // namespace quest_xr
