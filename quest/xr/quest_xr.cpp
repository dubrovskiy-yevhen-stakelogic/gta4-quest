// OpenXR "theater" presentation. See quest_xr.h.
//
// Design (after the RDR1 stereo mailbox and an earlier port XR runtime):
// - OpenXR is created lazily in the SDK's vkCreateInstance call (JNI env and
//   activity from SDL), then owns the Vulkan instance and device.
// - Presenter thread: blit guest output (FP16, sRGB-encoded values) into one
//   of kSlots R8G8B8A8_UNORM ring images (numeric conversion only).
// - XR thread: xrWaitFrame/BeginFrame; when a newer ring image has finished,
//   copy it bit-exactly into an R8G8B8A8_SRGB quad swapchain (UNORM->SRGB copy
//   keeps the encoded bytes, so the compositor decodes the game's own sRGB);
//   submit one world-locked quad layer. It never waits for the game.
// - <files>/xr_capture_request: the next copied image is also written to
//   <files>/xr_capture_<n>.ppm (frame check without wearing the headset).
#include "quest_xr.h"
#include "quest_xr_ts.h"
#include "quest_m29.h"
#include "quest_pace.h"
#include "quest_appsw_actors.h"  // AppswActorsWanted / FrameActors (title side of the actor MVs)
#include "quest_appsw.h"  // recorder exports: AppswRecOn / AppswRecTarget / TagGuestDepth / AppswRecGpu
#include "quest_dtrace.h"  // the recorder export DtRecFrameBegin
#include "quest_m61.h"  // Instrumentation (xr_m61.inc)
#include "quest_census.h"  // P2 diagnostics D1 / D2 / D3 (FrameCameraTag, CamCensus*, AppswDepth2*)
#include "quest_turn_diag.h"  // TDG turn diagnosis (xr_tdg.inc; debug.gta4.tdg)
#include "quest_hitch.h"  // HCH hitch probe (xr_hitch.inc; debug.gta4.hitch)
#include "quest_precomp.h"     // PRECOMP S5: the shader precompile progress panel
#include "xr_precomp_logic.h"  // (its text and visibility, std only)
#include "xr_tdg_logic.h"
#include "../vr/gta4_vr_refl_turn_logic.h"  // WATER REFL TURN v2: the menu row (WaterWarpMode, xr_tdg.inc)
#include "../water/water_warp_logic.h"  // WATER REFL WARP: kShaderFlip / FlipFromProp (WaterWarpMode)
#include "../sdc/sdc_vis_shared.h"  // SDC visibility census: the depth channel (SdcVis*)
#include "quest_head.h"
#include "quest_ghost.h"  // GHOST BENCH (hooks of quest/vr/gta4_vr_ghost.cpp; nullptr = off)
#include "quest_vr_input_hooks.h"  // C9 THROWABLES (hooks of quest/vr/gta4_vr_weapon.cpp; nullptr = off)
#include "quest_car_pad.h"
#include "quest_drive_grip.h"  // Driving (grip ownership, A -> handbrake while holding the wheel)
#include "quest_frontend_pad.h"  // VR-MENU-NAV: the plain pad in the game's own menu (TouchPad::Read, ReadPad)
#include "quest_stick_lift.h"  // VR parity C5: FREE RDR1 game dead-zone lift (std only)
#include "quest_stick_inject.h"  // VR parity C5: debug.gta4.stick_inject (tests only; std only)
#include "quest_hand_inject.h"  // debug.gta4.xr_hand_script (scripted Touch controllers; tests only)
#include "quest_test_prop.h"  // grip / stick / pad_inject left set before the launch are ignored
#include "quest_menu.h"
#include "quest_welcome.h"
#include "quest_menu_logic.h"  // VR MENU 2: TriggerCarry
#include "quest_hud.h"  // HUD MODE RDR1 (xr_hud_presenter.inc)
#include "quest_hud_stars.h"  // HUD-STARS 1220: the wanted stars on the minimap (props + the 5 s line)
#include "quest_hud_inset.h"  // HUD-HELP 1219: HUD SIZE degrees for the help panels (xr_hud_help_presenter.inc)
#include "xr_theater_logic.h"  // VR-HUD2 A: the RDR1 theater (xr_theater_presenter.inc)
#include "xr_cutscene_logic.h"  // VR-HUD3: cutscene modes (theater SCREEN) + the minimap gate
#include "quest_taa_menu.h"  // SHARPEN AUTO (SharpenAutoMode)
#include "stereo_tape.h"
#include "../stereo/hg_split_api.h"  // The tape chunks (xr_hgate.inc's hook / pump)

namespace quest_stereo {
__attribute__((visibility("hidden"))) void Cx2Configure(uint32_t) noexcept;
__attribute__((visibility("hidden"))) uint32_t Cx2Take(uint64_t,uint64_t*,uint32_t,uint32_t*) noexcept;
}
#include <atomic>  // g_ghost_hooks (both platforms)
#include <chrono>   // HandInjectSeek (both platforms)
#include <cstring>  // The seek phase test

#include <rex/cvar.h>

#include "../deferred/nd_post_plan_logic.h"  // gta4_quest_nd_post
#include "../n1/n1_logic.h"  // The XR-1 copy plan, NdN1DiffStats (O-S0)
#include "xr_eye_logic.h"  // E0 follow-up: layer eye offsets, the "XR eye" diagnostic

// R7 v2 A-full S5: latched at device creation (CreateVulkanDevice); debug.gta4.nd_nonuniform 0/1
// wins. Off: the device create info is exactly as before and NonUniformSampledEnabled() is false
// (A-full families: nonuniform_off).
REXCVAR_DEFINE_BOOL(gta4_quest_nd_nonuniform, true, "UI/Vulkan",
                    "R7 v2 A-full S5: enable shaderSampledImageArrayNonUniformIndexing at device "
                    "creation when the device supports it (needs a relaunch; setprop "
                    "debug.gta4.nd_nonuniform 0/1 wins; off = device unchanged)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

// quest/deferred/nd_post_plan_logic.h: the presentation tail. Live (live_cvars.txt); 0 = today's
// window paint and guest copy.
REXCVAR_DEFINE_UINT32(gta4_quest_nd_post, 7, "GTA IV/Graphics/Native Renderer",
                      "R10-post bits: 1 P1 no window paint while XR is active (XR guest copy "
                      "only; the window is not composited in the immersive session), 2 P2 one "
                      "guest -> XR ring copy per publication (a repaint of the same mailbox image "
                      "is not copied again), 4 P1-ui (with 1): paints that execute UI drawers "
                      "(ImGui dialogs, always registered on Android) are XR-only too, except one "
                      "full window paint per gta4_quest_nd_post_ui_ms. Default 7 (fps 28.6 -> 30.1); 0 = the old presenter")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_post_ui_ms, 250, "GTA IV/Graphics/Native Renderer",
                      "R10-post bit 4: minimum ms between full window paints that execute UI "
                      "drawers while XR is active (the UI tick of the invisible window)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_post_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "R10-post oracle: every N-th event of each enabled item one sample, both "
                      "eyes, logcat GTA4XR nd-post-oracle (o1 a guest copy: ring slot == a fresh "
                      "reference blit in the same submit; o2 a P2 repeat: the slot holding the "
                      "publication == a fresh reference blit). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_post_oracle_items, 0, "GTA IV/Graphics/Native Renderer",
                      "R10-post oracle items: 1 o1 (copies), 2 o2 (P2 repeats); 0 = both")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_post_oracle_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "R10-post oracle negative controls (differences REQUIRED): 1 the "
                      "reference reads the guest shifted by one texel (o1 / o2), 2 stale: an o1 "
                      "sample reads the previous publication's slot (item o3). 0 = none")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// quest/xr/xr_ts.inc: measurement only.
REXCVAR_DEFINE_UINT32(gta4_quest_xr_ts, 0, "GTA IV/Graphics/Native Renderer",
                      "G0: GPU timestamps of XR-1 (guest -> ring blit pair, presenter submit) and "
                      "XR-2 (ring -> swapchain copy, XR queue); n / mean / p90 / max us appended to the 5 s "
                      "'XR present' line (logcat GTA4XR). 0 = off (no query, submits unchanged)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// quest/xr/xr_g3.inc, xr_g3_logic.h: act only with the launch property debug.gta4.xr_g3 2 (read once at the OpenXR
// instance); without it nothing reads them.
REXCVAR_DEFINE_UINT32(gta4_quest_xr_g3, 1, "GTA IV/Graphics/Native Renderer",
                      "G3 (needs setprop debug.gta4.xr_g3 2 at launch): 1 = the presenter writes the guest frame "
                      "straight into the armed XR swapchain image (no XR-2 copy); 0 = the live copy path (ring + "
                      "XR-2 into the armed image)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_xr_g3_conv, 0, "GTA IV/Graphics/Native Renderer",
                      "G3 FP16 -> UNORM8 conversion: 0 auto (a mode that matched the XR-1 blit in the launch "
                      "calibration), 1 hw (the UNORM attachment converts), 2 lut (the blit's own bytes per half)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_xr_g3_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "G3 oracle: N samples (per value set) of the released swapchain image against the XR-1 "
                      "blit of the same frame, both eyes, logcat GTA4XR xr-g3-oracle (needs debug.gta4.xr_check 1 "
                      "at launch). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_xr_g3_oracle_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "G3 oracle negative controls (on sampled writes only): 1 one-texel shift, 2 one value +-1, "
                      "3 eyes swapped, 4 one bit of the handed pose flipped, 5 draw skipped (image cleared to magenta), 6 other "
                      "target's image written, own cleared (B2)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_xr_g3_oracle_ppm, 0, "GTA IV/Graphics/Native Renderer",
                      "G3 oracle: 1 = write the 4 PPMs (xr_g3_N_{sw,ref}_{left,right}.ppm) for every sample, "
                      "not only for DIFF (the visual check of what the compositor got)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace cx546 {
__attribute__((visibility("hidden"))) void Note(bool only, bool ui) noexcept;
}
namespace quest_xr {
uint32_t PostBits() { return REXCVAR_GET(gta4_quest_nd_post) & kNdPostKnownBits; }
uint32_t PostUiTickMs() { return REXCVAR_GET(gta4_quest_nd_post_ui_ms); }
// GHOST BENCH (quest_ghost.h): installed by libmain's gta4_vr_ghost.cpp; nullptr = off (one acquire load per call
// site).
std::atomic<const GhostHooks*> g_ghost_hooks{nullptr};
void SetGhostHooks(const GhostHooks* hooks) { g_ghost_hooks.store(hooks, std::memory_order_release); }
// C9 THROWABLES (quest_vr_input_hooks.h): installed by libmain's gta4_vr_weapon.cpp; nullptr = off.
std::atomic<const VrInputHooks*> g_vr_input_hooks{nullptr};
void SetVrInputHooks(const VrInputHooks* hooks) { g_vr_input_hooks.store(hooks, std::memory_order_release); }
// ground-pickup seek (quest_hand_inject.h HandInjectSeek): the resting weapon's grip point in the script's body frame,
// published by libmain's holsters probe; read by HandInjectSample.
std::atomic<float> g_hand_seek[3]{};
std::atomic<int64_t> g_hand_seek_ms{0};
void HandInjectSeek(float x, float y, float z) {
  g_hand_seek[0].store(x, std::memory_order_relaxed);
  g_hand_seek[1].store(y, std::memory_order_relaxed);
  g_hand_seek[2].store(z, std::memory_order_relaxed);
  g_hand_seek_ms.store(std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now().time_since_epoch()).count(),
                       std::memory_order_release);
}
// CAR DOORS (quest_hand_inject.h kDoor): the scripted right grip in LOCAL, published by libmain's door script.
std::atomic<float> g_hand_right_local[3]{};
std::atomic<int64_t> g_hand_right_local_ms{0};
void HandInjectRightLocal(float x, float y, float z) {
  g_hand_right_local[0].store(x, std::memory_order_relaxed);
  g_hand_right_local[1].store(y, std::memory_order_relaxed);
  g_hand_right_local[2].store(z, std::memory_order_relaxed);
  g_hand_right_local_ms.store(std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now().time_since_epoch()).count(),
                              std::memory_order_release);
}
}  // namespace quest_xr

#if defined(__ANDROID__)

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_VULKAN
#include <jni.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <SDL3/SDL_system.h>
#include <android/log.h>
#include <dlfcn.h>
#include <dirent.h>
#include <fcntl.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../deferred/nd_af_layout.h"  // R7 v2 A-full S5 (NdAfEnableNonUniform)
#include "../m28/m28_logic.h"          // m28_sens.inc: spins, burner, fps cap
#include "xr_ts_logic.h"               // xr_ts.inc
#include "xr_g3_logic.h"               // xr_g3.inc, xr_g3_presenter.inc
#include "xr_g3_spv.h"                 // G3 write pass (quest/xr/shaders, build_xr_g3_shaders.sh)
#include "xr_g3_srgb_spv.h"            // G3 mode 3 srgb passes (build_xr_g3_srgb_shaders.sh)
#include "xr_hud_alpha_spv.h"           // VR-HUD2 B minimap coverage alpha (build_xr_hud_alpha_shader.sh)
#include "xr_hand_lead.h"               // the controller pose the game sees (lead, scope steadying)
#include "weapon_calib.h"               // WEAPON CALIBRATION
#include "quest_calib_card.h"           // LIVE CALIBRATION card
#include "xr_scope_logic.h"             // Vr-scope: RDR1 sniper scope lens (xr_scope_presenter.inc)
#include "xr_scope_spv.h"               // Vr-scope lens shaders (build_xr_scope_shaders.sh)
#include "xr_m29_logic.h"              // xr_m29.inc, xr_m29_presenter.inc
#include "xr_sw_distance.h"
#include "xr_sw_recover.h"
#include "xr_sw_script.h"
#include "xr_cut_burst.h"
#include "xr_guided_lead.h"
namespace quest_sw_distance {
std::atomic<int> percent{0};
std::atomic<int64_t> dense_ms{0};
std::atomic<int64_t> guided_ns{0};
std::atomic<int64_t> snapshot_scene_ns{0};
std::atomic<int64_t> vehicle_stage_ns{0};
}
namespace quest_sw_recover { std::atomic<uint32_t> unloaded{0}; }
#include "xr_pace_logic.h"             // P1a lockstep pacer (xr_pace.inc, xr_pace_presenter.inc)
#include "xr_appsw_logic.h"            // P2 camera MV + depth (xr_appsw*.inc)
#include "xr_posecheck_logic.h"         // POSECHECK (rendered vs displayed head; SweepApply)
#include "xr_appsw_spv.h"              // P2 MV pass (quest/xr/shaders, build_xr_appsw_shaders.sh)
#include "xr_census_logic.h"           // P2 diagnostics: camera / pose census logic (std only)
#include "xr_camfifo_logic.h"          // The camera FIFO (xr_camfifo.inc, std only)
#include "xr_yawfix_logic.h"           // Camera yaw re-projection of repeated pairs (std only)
#include "xr_win_logic.h"              // XRW: windowed XR-1 / XR-2 copies (xr_win*.inc, std only)
#include "xr_appsw_win_logic.h"        // APPSW_WIN: AppSW runtime window (xr_appsw*.inc, std only)
#include "xr_inflight_logic.h"         // XR-2 in-flight latch (xr_inflight_presenter.inc, std only)
#include "xr_prefetch_logic.h"         // Image prefetch after xrEndFrame (xr_prefetch_presenter.inc)
#include "xr2d_logic.h"                // XR2D: the XR-2 write as a draw (xr2d_presenter.inc, std only)
#include "xr_dtrace_logic.h"           // The delivery trace (xr_dtrace*.inc, std only)
#include "xr_dl_logic.h"               // The submit-time in-flight latch (xr_dl*.inc, std only)
#include "xr_hgate_logic.h"            // The host gate (xr_hgate*.inc, std only)
#include "xr_pair_rule_logic.h"        // the VR menu row PAIR DELIVERY (take / gate source, std only)
#include "xr_sw_menu_logic.h"          // SPACEWARP ON RDR1 (latch, view-ahead, skip, actors; std only)
#include "xr_sw_state_logic.h"         // vr-sw-live item 3: the SPACEWARP row / FPS counter state (std only)
#include "xr_chains_logic.h"           // vr-sw-live C2: two colour chains while AppSW is live (RDR1 StereoMailbox; std only)
#include "xr_sw_live_logic.h"         // vr-sw-live item 4: the SPACEWARP row live (std only)
#include "xr_sw2_logic.h"             // SW2: AppSW shake A/B switches + the "appsw sw2" line
#include "xr_swb_logic.h"             // SWB: the "appsw budget" / "appsw shake" lines (measurement only)
#include "xr_appsw_actors_logic.h"     // Actor / vehicle rigid motion vectors (RDR1 SpaceWarpActors.h)
#include "xr_perf_logic.h"             // The perf level request (xr_perf_presenter.inc)
#include "../m61/m61_logic.h"          // Instrumentation (xr_m61.inc, std only)

#include <linux/futex.h>  // Probe (xr_m61.inc)
#include <pthread.h>
#include <sys/syscall.h>  // Probe (xr_m61.inc)

#include <rex/thread.h>  // The title thread's wait accounting (xr_m61.inc)

#include <cerrno>
#include <ctime>

#include <climits>
#include "quest_frame_event.h"
namespace rex::thread {
void QuestAccountUpdateWaits(bool active) noexcept;
}
namespace quest_frame_event {
static Event event;
static thread_local int64_t camera_ms = 0, started_ms = 0;
static thread_local unsigned ready = 0, timed = 0, failed = 0, elapsed = 0;
static int64_t MonoMs() noexcept {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return int64_t(ts.tv_sec)*1000 + ts.tv_nsec/1000000;
}
bool CameraWaitOn() noexcept {
  if (!camera_ms) return false;
  started_ms = MonoMs();
  return started_ms >= camera_ms && started_ms-camera_ms < 100;
}
void CameraWaitResult(uint32_t result) noexcept {
  if (!result) ++ready;
  else if (result == 0x102u) ++timed;
  else ++failed;
  elapsed += unsigned(MonoMs()-started_ms);
}
static std::atomic<uint32_t> attempts{0}, notified{0}, fallback{0};
static thread_local int64_t gate_ns = 0;
uint32_t Ticket() noexcept { return event.Ticket(); }
void Publish() noexcept {
  event.Publish([](Event::Word* p) {
    const int saved = errno;
    syscall(SYS_futex, p, FUTEX_WAKE_PRIVATE, INT_MAX, nullptr, nullptr, 0);
    errno = saved;
  });
}
void Park(uint32_t ticket) noexcept {
  const int saved = errno;
  const bool changed = event.Park(ticket, [](Event::Word* p, uint32_t expected) {
    const timespec timeout{0, 250000};
    const long rc = syscall(SYS_futex, p, FUTEX_WAIT_PRIVATE, expected, &timeout, nullptr, 0);
    if (rc < 0 && errno != ETIMEDOUT && errno != EINTR && errno != EAGAIN) {
      fallback.fetch_add(1, std::memory_order_relaxed);
      nanosleep(&timeout, nullptr);
    }
  });
  if (changed) notified.fetch_add(1, std::memory_order_relaxed);
  attempts.fetch_add(1, std::memory_order_relaxed);
  errno = saved;
}
}  // namespace quest_frame_event

// This private API is linked only within the runtime.
namespace __attribute__((visibility("hidden"))) cx412 {
struct Cpu { int64_t ns, minor, major; };
struct Packet {
  uint64_t cb, seq;
  int64_t begin, hand;
  uint32_t token, serial;
  Cpu rec;
};
extern std::atomic<bool> on;
void Tag(Packet&, uint64_t cb) noexcept;
void Pop(const Packet&) noexcept;
void Take(uint64_t target) noexcept;
void Returned() noexcept;
} // namespace cx412
namespace __attribute__((visibility("hidden"))) cx412 {
static int64_t Now() noexcept {
  timespec t{};
  return clock_gettime(CLOCK_MONOTONIC,&t)==0?int64_t(t.tv_sec)*1000000000LL+t.tv_nsec:0;
}
static Cpu Sample() noexcept {
  const int saved=errno;
  timespec t{};
  struct rusage ru{};
  // The runtime already imports syscall for xr_m61.inc. No new imported function.
  const int rc=clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t);
  const long usage=syscall(SYS_getrusage,RUSAGE_THREAD,&ru);
  errno=saved;
  return {rc==0 ? int64_t(t.tv_sec)*1000000000LL+t.tv_nsec : -1,
          usage==0 ? int64_t(ru.ru_minflt) : -1, usage==0 ? int64_t(ru.ru_majflt) : -1};
}
static void Emit(const char* msg) noexcept {
  __android_log_print(ANDROID_LOG_WARN,"GTA4XR","%s",msg);
}
static bool Config() noexcept {
  char prop[PROP_VALUE_MAX]{};
  return __system_property_get("debug.gta4.cx412",prop)==1 && prop[0]=='1';
}
}
// When off there is no timing, I/O or queue traffic on the two hot threads.
namespace __attribute__((visibility("hidden"))) cx412 {
std::atomic<bool> on{false};
static void Arm(bool marked) noexcept {
  static const bool request=Config();
  if(marked && request)on.store(true,std::memory_order_release);
}
struct Recorder { Packet key; Cpu start; };
struct Player { Packet key; int64_t first,recv,tail; Cpu start,at_recv,at_tail; };
struct Item { Packet key; int64_t first,recv,tail,end; Cpu play,received,last; };
static thread_local Recorder r412{};
static thread_local Player p412{};
static std::atomic<uint32_t> reject{0},dropped{0};
static constexpr uint32_t cap=256;
static_assert(std::atomic<uint32_t>::is_always_lock_free);
static Item fifo[cap]{};
alignas(64) static std::atomic<uint32_t> put{0};
alignas(64) static std::atomic<uint32_t> get{0};
static inline void Bad() noexcept {reject.fetch_add(1,std::memory_order_relaxed);}
static inline Cpu Diff(Cpu end,Cpu start) noexcept {
  const auto sub=[](int64_t b,int64_t a){return a>=0 && b>=a?b-a:int64_t(-1);};
  return {sub(end.ns,start.ns),sub(end.minor,start.minor),sub(end.major,start.major)};
}
static inline bool Good(const Cpu& d) noexcept {return d.ns>=0 && d.minor>=0 && d.major>=0;}
// Recorder thread. The handoff is accepted only after the matching CAS.
static void Begin(uint32_t token,uint32_t serial,uint64_t seq,uint64_t cb,int64_t now,Cpu sample) noexcept {
  r412={};
  if(!token || !serial || !seq || !cb || now<=0 || !Good(sample)){ Bad();return; }
  r412={{cb,seq,now,0,token,serial,{}},sample};
}
static void Hand(uint32_t token,bool owned,int64_t now,Cpu sample) noexcept {
  Packet& k=r412.key;
  const Cpu delta=Diff(sample,r412.start);
  if(!owned || !token || k.token!=token || k.hand || now<k.begin || !Good(delta)){
    r412={};Bad();return;
  }
  k.hand=now;k.rec=delta;
}
// Protected by the existing Publish/DeferWorker queue, including chunk reuse.
// Before H, a packet marks only the first observed chunk on this worker.
void Tag(Packet& out,uint64_t cb) noexcept {
  if(r412.key.token && r412.key.cb==cb)out=r412.key;
  else out={};
}
void Pop(const Packet& in) noexcept {
  Player& p=p412;
  if(!in.token){p={};return;}
  if(in.token!=p.key.token || in.begin!=p.key.begin || in.cb!=p.key.cb ||
     in.seq!=p.key.seq || in.serial!=p.key.serial){
    p={};p.first=Now();p.start=Sample();
  }
  if(in.hand && !p.recv){
    if(!p.key.token){p.recv=p.first;p.at_recv=p.start;}
    else {p.recv=Now();p.at_recv=Sample();}
  }
  p.key=in;
}
void Take(uint64_t target) noexcept {
  Player& p=p412;
  if(!p.key.token || p.key.cb!=target || !p.key.hand || p.tail || !p.first || !p.recv){
    p={};Bad();return;
  }
  p.tail=Now();p.at_tail=Sample();
  if(!p.tail){p={};Bad();}
}
void Returned() noexcept {
  if(p412.tail)Bad();  // async tail returned without a matching D0 End
  p412={};
}
// Producer is the one detached DeferWorker. An unrelated helper End cannot
// acquire the worker's TLS. Submit is deliberately not required to push a row.
// A row counts in analysis only if the same D0 begin/end/submission is verified.
static bool Match(uint32_t token,uint64_t cb) noexcept {
  return token && p412.tail && token==p412.key.token && cb==p412.key.cb;
}
static void Finish(uint32_t token,uint64_t cb,int64_t end,Cpu cpu,bool success) noexcept {
  if(!Match(token,cb))return;
  const auto p=p412;
  p412={};
  const Cpu play=Diff(cpu,p.start),received=Diff(cpu,p.at_recv),last=Diff(cpu,p.at_tail);
  if(!success || !Good(play) || !Good(last) || !Good(Diff(p.at_tail,p.at_recv)) ||
     !Good(received) || !Good(Diff(p.at_recv,p.start)) ||
     !(p.key.begin<=p.first && p.first<=p.recv && p.recv<=p.tail && p.key.begin<=p.key.hand &&
       p.key.hand<=p.recv && p.tail<=end)){
    Bad();return;
  }
  const uint32_t i=put.load(std::memory_order_relaxed);
  if(i-get.load(std::memory_order_acquire)>=cap){dropped.fetch_add(1,std::memory_order_relaxed);return;}
  fifo[i%cap]={p.key,p.first,p.recv,p.tail,end,play,received,last};
  put.store(i+1,std::memory_order_release);
}
// Everything below is executed only on GTA4DtDump. Durations are full ns, faults are counts.
struct Window {
  uint32_t first{},last{},rows{},holes{},over{};
  int64_t rec{},h_end{},play{},tail{},h_recv{};
  Cpu r{},p{},w{},t{};
  Item top[12]{};
};
static void AddCpu(Cpu& dst,Cpu a) noexcept {dst.ns+=a.ns;dst.minor+=a.minor;dst.major+=a.major;}
static void Add(Window& a,Item it) noexcept {
  const auto& k=it.key;
  if(!a.rows)a.first=k.token;
  else if(k.token!=a.last+1u)++a.holes;
  ++a.rows;a.last=k.token;
  a.rec+=k.hand-k.begin;a.h_end+=it.end-k.hand;a.play+=it.end-it.first;
  a.tail+=it.end-it.tail;a.h_recv+=it.recv-k.hand;
  a.over+=it.end-k.hand>=65528000LL;
  AddCpu(a.r,k.rec);AddCpu(a.p,it.play);AddCpu(a.w,it.received);AddCpu(a.t,it.last);
  const auto rank=[&](int start,int count,auto key){
    Item temp=it;
    for(int i=start;i<start+count;++i){
      auto& prev=a.top[i];
      if(!prev.key.token || key(temp)>key(prev)){auto old=prev;prev=temp;temp=old;}
      if(!temp.key.token)break;
    }
  };
  rank(0,4,[](const Item& r){return r.end-r.key.hand;});
  rank(4,3,[](const Item& r){return r.key.hand-r.key.begin;});
  rank(7,2,[](const Item& r){return r.end-r.first;});
  rank(9,1,[](const Item& r){return r.key.rec.major+r.play.major;});
  rank(10,1,[](const Item& r){return r.key.rec.minor+r.play.minor;});
  rank(11,1,[](const Item& r){return r.end-r.tail;});
}
static void Print(const Window& a,uint32_t bad,uint32_t lost) noexcept {
  char text[3552]{};
  size_t n=0;
  bool valid=true;
  using L=long long;using U=unsigned long long;
  auto append=[&](const char* fmt,auto... args){
    if(!valid)return;
    const int w=std::snprintf(text+n,sizeof(text)-n,fmt,args...);
    if(w<0 || size_t(w)>=sizeof(text)-n)valid=false;else n+=size_t(w);
  };
  append("CX412 v=1 n=%u first=%u last=%u holes=%u bad=%u lost=%u range=%u"
         " wall=%lld,%lld,%lld,%lld,%lld r=%lld,%lld,%lld p=%lld,%lld,%lld w=%lld,%lld,%lld t=%lld,%lld,%lld",
         a.rows,a.first,a.last,a.holes,bad,lost,a.over,L(a.rec),L(a.h_end),L(a.play),L(a.tail),L(a.h_recv),
         L(a.r.ns),L(a.r.minor),L(a.r.major),L(a.p.ns),L(a.p.minor),L(a.p.major),
         L(a.w.ns),L(a.w.minor),L(a.w.major),L(a.t.ns),L(a.t.minor),L(a.t.major));
  for(int i=0;i<12;++i){
    const auto& x=a.top[i];const auto& k=x.key;
    if(!k.token)continue;
    bool dup=false;
    for(int j=0;j<i;++j)if(a.top[j].key.token==k.token)dup=true;
    if(dup)continue;
    append(" q=%u,%u,%llu,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld",
      k.token,k.serial,U(k.seq),L(k.begin),L(k.hand),L(x.first),L(x.recv),L(x.tail),L(x.end),
      L(k.rec.ns),L(k.rec.minor),L(k.rec.major),L(x.play.ns),L(x.play.minor),L(x.play.major),
      L(x.received.ns),L(x.received.minor),L(x.received.major),L(x.last.ns),L(x.last.minor),L(x.last.major));
  }
  append(" done=%u",a.rows);
  Emit(valid?text:"CX412 v=1 format_overflow=1");
}
static Window block{};
static int64_t opened=0;
static void Poll(int64_t now,bool flush) noexcept {
  uint32_t i=get.load(std::memory_order_relaxed);
  const uint32_t end=put.load(std::memory_order_acquire);
  for(;i!=end;++i)Add(block,fifo[i%cap]);
  get.store(i,std::memory_order_release);
  if(!opened)opened=now;
  if(!flush && now-opened<4000000000LL)return;
  const auto bad=reject.exchange(0,std::memory_order_relaxed);
  const auto lost=dropped.exchange(0,std::memory_order_relaxed);
  if(block.rows || bad || lost)Print(block,bad,lost);
  opened=now;block={};
}
} // namespace cx412

namespace quest_xr {
namespace {

// quest/nfg/nfg_ceiling.inc: ceiling bit 1 (T7 + XR-1 colour). The renderer latches debug.gta4.nfg_ceiling once per
// present and passes the bits here (NfgSetCeiling); with bit 1 the XR-1 colour blits of RecordGuestCopy are not
// recorded (the slot keeps stale colour: the picture is wrong on purpose, nobody wears the headset), the barriers and
// the AppSW depth copy stay. Off: one relaxed load per copy.
std::atomic<uint32_t> g_nfg_bits{0};
std::atomic<uint64_t> g_nfg_xr1_skipped{0};
// Ceiling 8192 "xr1" drops the XR-1 colour blits alone (T7 stays); its copies are counted apart (g_nfg_xr1_skipped
// keeps bit 1's: a copy is attributed to bit 1 when set).
constexpr uint32_t kNfgXr1Bits = 1u | 8192u;
std::atomic<uint64_t> g_nfg_xr1_only_skipped{0};
// quest/n1/n1_logic.h: the ring extent for the recorder's N1RingCheck (CreateRing / DestroyRing write it under
// ring_mutex), the kCopy count and the O-S0 tallies (written under ring_mutex, read by N1OracleTotals).
std::atomic<uint32_t> g_n1_ring_w{0}, g_n1_ring_h{0};
std::atomic<uint64_t> g_n1_copies{0}, g_n1_busy{0};
std::mutex g_n1_tally_mutex;
uint64_t g_n1_tally[quest_n1::kXwCount] = {};  // (quest_n1::kXw* layout; copies / busy live in the atomics above)

constexpr const char* kTag = "GTA4XR";
#define QLOG(level, ...) __android_log_print(level, kTag, __VA_ARGS__)

// PRECOMP S5 (quest_precomp.h): the progress panel of the shader precompile at start. The renderer publishes (relaxed
// atomics + generation); the XR thread draws the panel in the VR menu's quad (it takes precedence over the menu) and
// redraws at most 5 times a second; while it is up the game gets an idle pad and A asks the renderer to continue in the
// background.
std::atomic<int> g_pc_state{0};
std::atomic<uint64_t> g_pc_done{0}, g_pc_total{0}, g_pc_eta_ms{0}, g_pc_gen{0}, g_pc_change_us{0};
std::atomic<bool> g_pc_skip{false};
bool g_pc_a_down = false;  // XR thread: A held (the skip is an edge)
uint64_t PcNowUs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                      std::chrono::steady_clock::now().time_since_epoch()).count());
}
bool PrecompPanelUp() {
  const int state = g_pc_state.load(std::memory_order_acquire);
  if (state == quest_precomp::kHidden) return false;
  const uint64_t since = PcNowUs() - g_pc_change_us.load(std::memory_order_relaxed);
  return quest_precomp::PanelVisible(state, since / 1000);
}
// XR thread, every Touch poll (quest_xr.cpp ReadPad, before the menu): true = the panel took the pad (the game gets an
// idle one); an A press (edge) requests the skip.
bool PrecompPanelTakesPad(uint16_t buttons, uint16_t a_bit) {
  if (!PrecompPanelUp()) {
    g_pc_a_down = (buttons & a_bit) != 0;  // a press held into the panel does not count
    return false;
  }
  const bool a = (buttons & a_bit) != 0;
  if (a && !g_pc_a_down && g_pc_state.load(std::memory_order_relaxed) == quest_precomp::kCompiling &&
      !g_pc_skip.exchange(true, std::memory_order_relaxed))
    QLOG(ANDROID_LOG_WARN, "precomp panel: A - continue in the background (done %llu / %llu)",
         (unsigned long long)g_pc_done.load(std::memory_order_relaxed),
         (unsigned long long)g_pc_total.load(std::memory_order_relaxed));
  g_pc_a_down = a;
  return true;
}
// XR thread: the panel's lines in the GTA IV menu look (quest_menu_logic View -> Encode -> menu::Rasterize), redrawn at
// most every 200 ms (a state change at once). The generation's top bit keeps it apart from the menu's own generations
// (both draw into menu_overlay_).
std::vector<std::string> PrecompPanelLines(uint64_t* generation) {
  static std::vector<std::string> lines;
  static uint64_t shown_gen = ~0ull, shown_us = 0, draws = 0;
  static int shown_state = -1;
  const uint64_t gen = g_pc_gen.load(std::memory_order_acquire);
  const int state = g_pc_state.load(std::memory_order_relaxed);
  const uint64_t now = PcNowUs();
  if (gen != shown_gen && (state != shown_state || now - shown_us >= 200000 || lines.empty())) {
    quest_precomp::View v;
    v.state = state;
    v.done = g_pc_done.load(std::memory_order_relaxed);
    v.total = g_pc_total.load(std::memory_order_relaxed);
    v.eta_ms = g_pc_eta_ms.load(std::memory_order_relaxed);
    const quest_precomp::PanelText t = quest_precomp::Panel(v);
    quest_menu_logic::View view;
    view.title = t.title;
    view.crumb = "GTA IV";
    quest_menu_logic::ViewRow row;
    row.kind = quest_menu_logic::ViewRow::kValue;
    row.label = t.bar;
    row.value = t.count;
    row.arrows = false;
    view.rows.push_back(row);
    view.first = 0;
    view.total = 1;
    view.detail.push_back({t.eta, false});
    if (!t.hint.empty()) view.hints.push_back({"A", "CONTINUE IN THE BACKGROUND"});
    lines = quest_menu_logic::Encode(view);
    shown_gen = gen;
    shown_us = now;
    ++draws;
    if (state != shown_state)
      QLOG(ANDROID_LOG_WARN, "precomp panel: state=%d %s | %s | %s (draws %llu)", state, t.bar.c_str(), t.count.c_str(),
           t.eta.c_str(), (unsigned long long)draws);
    shown_state = state;
  }
  *generation = (1ull << 63) | shown_gen;
  return lines;
}

// World-locked theater screen in LOCAL space (an earlier port kTheaterScreen).
constexpr float kScreenDistance = 2.2f;
constexpr float kScreenWidth = 3.2f;
// 6 (was 3): with the GPU near 100 % and up to 3 queued guest frames a copy
// finishes ~1 frame late; with 3 slots (one read by XR, the newest ready one
// kept, one still writing) half of the frames found no slot and were skipped.
constexpr int kSlots = 6;

enum SlotState : int { kFree, kWriting, kReady, kReading };
// nd_post_plan_logic.h mirrors these values (NdPostSlotView).
static_assert(int(kFree) == int(kNdPostSlotFree) && int(kWriting) == int(kNdPostSlotWriting) &&
              int(kReady) == int(kNdPostSlotReady) && int(kReading) == int(kNdPostSlotReading));
// xr_dl_logic.h's slot rules use the same values.
static_assert(int(kFree) == quest_dl::kDlSlotFree && int(kWriting) == quest_dl::kDlSlotWriting &&
              int(kReady) == quest_dl::kDlSlotReady && int(kReading) == quest_dl::kDlSlotReading);

struct Slot {
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkCommandPool pool = VK_NULL_HANDLE;
  VkCommandBuffer command = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE;  // presenter blit
  bool fence_pending = false;
  SlotState state = kFree;
  uint64_t serial = 0;
  HeadPose pose;  // valid when the frame was paired with a head pose
  VkImage right = VK_NULL_HANDLE;  // right eye (M4 stereo), same format
  VkDeviceMemory right_memory = VK_NULL_HANDLE;
  bool has_right = false;  // this slot's frame has a right-eye image
  // The panels' source (quest_hud_clean.h): the boxes cut out of this slot's right eye, in the patch atlas layout.
  VkImage hud = VK_NULL_HANDLE;
  VkDeviceMemory hud_memory = VK_NULL_HANDLE;
  quest_hud_clean::Frame hud_frame;  // mask 0: the boxes are still in the eye image
  uint8_t n1_tag = 0;  // The slot's publication class (N1GuestCopy::tag; 0 = 885)
  // K5-b (debug.gta4.guest_prerec 1): this slot's pre-recorded guest copies, one buffer per
  // (guest image, right-eye image, right layer, guest extent), from a pool of their own (flags 0:
  // never reset per buffer; the whole pool is destroyed to rebuild). Every buffer of the pool is
  // submitted with `fence` only, so when the slot is chosen (its previous blit finished) none of
  // them is pending.
  struct Prerec {
    VkImage guest = VK_NULL_HANDLE, guest_right = VK_NULL_HANDLE;
    uint32_t right_layer = 0, width = 0, height = 0;
    VkImage depth_src = VK_NULL_HANDLE, depth_dst = VK_NULL_HANDLE;  // The depth copy (key)
    VkCommandBuffer command = VK_NULL_HANDLE;
    uint32_t uses = 0;  // times handed out before (0 = recorded for this copy); guest_check log
    XrwKey xrw;  // XRW: windowed or not + the copy rects (XRW off: always {false})
    bool copy = false;  // vkCmdCopyImage (E) instead of the blit
  };
  VkCommandPool prerec_pool = VK_NULL_HANDLE;
  std::vector<Prerec> prerec;
  uint64_t prerec_epoch = 0;  // GuestWatch epoch the buffers were recorded in
  uint64_t ticket = 0;  // The copy ticket of the submit this slot's fence ends
  uint64_t xr1_submit_ns = 0;  // G3 S0 (gta4_quest_xr_ts): steady clock of the copy's submit (xr1_lat)
  // XRW (xr_win.inc; written only with debug.gta4.xr_win_copy != 0): the eye windows when this frame was copied in
  // (px, ring extent), whether XR-1 copied only `xrw_copy` (as written, negative control included) and its verdict
  // rects `xrw_check` (need + guard); `xrw_written`: the image / right image was written by a submitted copy (at rest
  // TRANSFER_SRC_OPTIMAL: a windowed copy keeps the rest). DestroyRing's `slot = Slot{}` resets all.
  bool xrw_pub_valid = false, xrw_copied = false;
  bool xrw_written[2] = {};
  XrwRect xrw_pub[2] = {}, xrw_copy[2] = {}, xrw_check[2] = {};
  // xr_dl.inc; ring_mutex; never set with debug.gta4.xr_latch_submit unset: this write's XR-1 carried the xr1_tl =
  // serial signal; its submit time (CLOCK_MONOTONIC); its XR-1 GPU end ticks (xr_ts) and whether the allowance
  // sampled them.
  bool dl_signal = false;
  int64_t dl_xr1_ns = 0;
  int64_t cm326_submit_ns = 0;  // Time of THIS copy, same lifetime and mutex as slot.pose
  uint64_t dl_end_ticks = 0;
  bool dl_allow_done = false;
};

struct Device {
  PFN_vkGetDeviceProcAddr gdpa = nullptr;
  PFN_vkGetDeviceQueue GetDeviceQueue = nullptr;
  PFN_vkCreateImage CreateImage = nullptr;
  PFN_vkDestroyImage DestroyImage = nullptr;
  PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements = nullptr;
  PFN_vkAllocateMemory AllocateMemory = nullptr;
  PFN_vkFreeMemory FreeMemory = nullptr;
  PFN_vkBindImageMemory BindImageMemory = nullptr;
  PFN_vkCreateBuffer CreateBuffer = nullptr;
  PFN_vkDestroyBuffer DestroyBuffer = nullptr;
  PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements = nullptr;
  PFN_vkBindBufferMemory BindBufferMemory = nullptr;
  PFN_vkMapMemory MapMemory = nullptr;
  PFN_vkCreateCommandPool CreateCommandPool = nullptr;
  PFN_vkDestroyCommandPool DestroyCommandPool = nullptr;
  PFN_vkAllocateCommandBuffers AllocateCommandBuffers = nullptr;
  PFN_vkResetCommandBuffer ResetCommandBuffer = nullptr;
  PFN_vkResetCommandPool ResetCommandPool = nullptr;  // K5-a plan B
  PFN_vkBeginCommandBuffer BeginCommandBuffer = nullptr;
  PFN_vkEndCommandBuffer EndCommandBuffer = nullptr;
  PFN_vkCmdPipelineBarrier CmdPipelineBarrier = nullptr;
  PFN_vkCmdBlitImage CmdBlitImage = nullptr;
  PFN_vkCmdCopyImage CmdCopyImage = nullptr;
  PFN_vkCmdCopyImageToBuffer CmdCopyImageToBuffer = nullptr;
  PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage = nullptr;  // VR menu panels
  PFN_vkCreateFence CreateFence = nullptr;
  PFN_vkDestroyFence DestroyFence = nullptr;
  PFN_vkResetFences ResetFences = nullptr;
  PFN_vkWaitForFences WaitForFences = nullptr;
  PFN_vkGetFenceStatus GetFenceStatus = nullptr;
  PFN_vkQueueSubmit QueueSubmit = nullptr;
  PFN_vkDeviceWaitIdle DeviceWaitIdle = nullptr;
  PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties = nullptr;
};

struct State {
  // OpenXR
  void* loader = nullptr;
  PFN_xrGetInstanceProcAddr gpa = nullptr;
  XrInstance instance = XR_NULL_HANDLE;
  XrSystemId system = XR_NULL_SYSTEM_ID;
  JavaVM* vm = nullptr;
  jobject activity = nullptr;
  bool perf_settings = false;
  bool thread_settings = false;  // Q3S THR: XR_KHR_android_thread_settings enabled (debug.gta4.q3s_thr set at launch)
  bool refresh_rate = false;
  bool layer_settings = false;  // XR_FB_composition_layer_settings (compositor sharpening)
  bool auto_layer_filter = false;
  bool visibility_mask = false;  // XR_KHR_visibility_mask
  // Per-eye visible-area grid over the shared render frustum (row-major, y
  // down, 1 = the lens shows it), filled once from the hidden-area mesh.
  static constexpr int kVisGrid = 128;
  std::atomic<bool> vis_ready{false};
  uint8_t vis[2][kVisGrid * kVisGrid] = {};
  // Vulkan
  PFN_vkGetInstanceProcAddr vk_gipa = nullptr;
  uint32_t fsr_texel = 0;    // M5: rate attachment texel size (0 = no foveation)
  bool fsr_enabled = false;
  std::atomic<bool> nd_nonuniform{false};  // R7 v2 A-full S5: NonUniformSampledEnabled()
  VkInstance vk_instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  uint32_t family = 0;
  uint32_t xr_queue_index = 0;
  VkQueue xr_queue = VK_NULL_HANDLE;
  // debug.gta4.xr_queue_prio, docs: RDR1 runtime/VulkanBootstrap.cpp:146-285 and
  // GameVulkanBridge.cpp:92-101/122-133: split layout = the SDK's game create-info is protected-capable and
  // the XR queue has its own flags-0 create-info (HIGH global priority). The game handles come from
  // vkGetDeviceQueue2(PROTECTED) at device creation; GameQueue hands them to the SDK's queue fetch. Written
  // by CreateVulkanDevice (InitMutex), cleared by BeforeDestroyDevice; mode 0: never set.
  static constexpr uint32_t kSplitMaxGameQueues = 4;  // RDR1 VulkanBootstrap.h:51 maxSplitGameQueues
  PFN_vkGetDeviceQueue2 split_get_queue2 = nullptr;   // resolved only for a split request (never in mode 0)
  bool split_active = false;
  VkDevice split_device = VK_NULL_HANDLE;
  uint32_t split_family = 0;
  uint32_t split_game_count = 0;
  VkQueue split_game_queues[kSplitMaxGameQueues] = {};
  std::atomic<uint32_t> split_redirects{0};
  // Startup-verified guard (RDR1 GameQueues.h:95-126): the marker file this device's split created, removed once
  // the game's paint thread submitted 300 guest copies AND the XR thread ended 300 frames with layers
  // (XrQueueVerifyTick; XR frames alone repeat the last image while the game hangs).
  std::atomic<bool> split_marker_armed{false};
  std::atomic<uint32_t> split_verify_frames{0};     // game: submitted guest copies (EndGuestCopy)
  std::atomic<uint32_t> split_verify_xr_frames{0};  // XR thread: xrEndFrame with layers
  // The SDK's VkApplicationInfo::apiVersion (0 = 1.0); the split needs 1.1 on both the instance and the
  // device (PROTECTED_BIT, ProtectedMemoryFeatures, vkGetDeviceQueue2 are core 1.1).
  uint32_t vk_instance_api = 0;
  Device vk;
  // Ring (presenter <-> XR thread)
  std::mutex ring_mutex;
  std::array<Slot, kSlots> slots;
  uint32_t width = 0, height = 0;
  uint64_t next_serial = 1;
  bool ring_failed = false;
  // Bumped on every ring create / destroy (pre-recorded XR copies name ring images).
  uint64_t ring_generation = 0;
  // XR2D (CreateRing, ring_mutex): debug.gta4.xr2_draw at ring creation as applied to the ring's
  // usage: 0 none (today's create info), 1 + SAMPLED, 2 + SAMPLED + MUTABLE {UNORM, SRGB}. The XR thread copies it.
  int xr2d_launch = 0;
  bool xr2d_mutable = false;
  // K5-b guest copy (presenter thread, ring_mutex held): mode of the last copy, counters of the
  // "XR guest prerec" line (5 s window; *_total cumulative), guest_check state.
  int guest_mode = 0;
  bool guest_prerec_failed = false;
  uint32_t guest_copies[2] = {}, guest_records = 0, guest_records_total = 0;
  uint32_t guest_rebuilds = 0, guest_stale = 0, guest_fallbacks = 0, guest_released = 0;
  uint32_t guest_checks = 0;
  double guest_record_ms[2] = {}, guest_submit_ms[2] = {};
  bool guest_check_launch = false;  // debug.gta4.guest_check 1 at ring creation
  VkCommandPool check_pool = VK_NULL_HANDLE;
  VkCommandBuffer check_command = VK_NULL_HANDLE;
  VkImage check_image[2] = {};  // reference blit targets (left, right), ring format / extent
  VkDeviceMemory check_image_memory[2] = {};
  VkBuffer check_buffer = VK_NULL_HANDLE;  // ring left, ring right, reference left, right
  VkDeviceMemory check_memory = VK_NULL_HANDLE;
  void* check_mapped = nullptr;
  int check_slot = -1;  // slot whose fence ends the pending check (-1: none)
  bool check_right = false;
  int check_mode = 0;
  uint32_t check_uses = 0;  // mode 1: earlier hand-outs of the checked buffer (0 = fresh record)
  uint32_t check_count = 0;
  // R10-post (gta4_quest_nd_post, nd_post_plan_logic.h), ring_mutex held: the last submitted
  // guest copy (P2), the one being submitted now (EndGuestCopy makes it the last), the copy
  // decisions of the 5 s window, and the oracle (its check reuses the guest_check objects:
  // check_command / check_image / check_buffer; o2 submits with post_fence).
  NdPostLastCopy post_last, post_next;
  uint32_t post_copies[kNdPostCopyReasonCount] = {};
  uint32_t post_oracle_counter[2] = {};  // per item: o1, o2
  uint32_t post_off_repeats = 0;          // 5 s window: P2 off, copies it would have skipped
  struct PostCheck {
    bool pending = false;  // recorded (and submitted, unless EndGuestCopy cancels it)
    bool own_fence = false;  // o2: post_fence; o1 / o3: the fence of slot `fence_slot`
    int fence_slot = -1;     // pinned while pending (o1 / o3: the written slot)
    int read_slot = -1;      // pinned while pending (the slot read back)
    uint32_t item = 0, neg = 0, eyes = 1;
    uint64_t publication = 0, read_serial = 0;
    uint64_t ticket = 0;  // o2: the copy ticket of its own submit
    uint8_t n1_sample = 0;  // O-S0 (item kN1PostItem): the sample byte (N1SampleByte)
  } post;
  // O-S0: a sample whose fence signalled is compared in row chunks over the next BeginGuestCopy calls
  // (StepN1Check); while n1_eval.active the check buffer is held (CheckObjectsHeld), the slots are not pinned (the
  // readback is done). n1_eval_post: the sample's PostCheck (log fields).
  quest_n1::N1CheckEval n1_eval;
  PostCheck n1_eval_post;
  // Copy tickets (EndGuestCopy of a submitted copy / o2 sample; 0 = none). A fence of a queue submit
  // also covers every earlier submit on that queue, so "done" is the highest ticket whose fence was
  // seen signalled (UpdateFinishedWrites, FinishPostCheck); read by the presenter (any thread).
  uint64_t copy_tickets = 0;
  std::atomic<uint64_t> copy_done_ticket{0};
  VkFence post_fence = VK_NULL_HANDLE;
  uint32_t post_samples = 0;  // cumulative (sample index of the log lines)
  uint32_t post_verdicts[4] = {};  // 5 s window: NdPostVerdict counts
  // Window paint (NoteWindowPaint, presenter thread; read by the XR thread).
  std::mutex paint_mutex;
  uint32_t paints = 0;
  double paint_reset_begin_ms = 0.0, paint_end_ms = 0.0, paint_record_ms = 0.0;
  double paint_record_max_ms = 0.0;
  // The paint decisions of the 5 s window (NotePostPaint, paint_mutex).
  uint32_t post_paints[kNdPostPaintReasonCount] = {};
  // XR thread
  std::thread thread;
  std::atomic<bool> stop{false};
  std::atomic<bool> active{false};
  std::string files_dir;
  // Statistics (presenter side)
  std::atomic<uint32_t> copies{0}, copy_skips{0};
  // Touch controllers as a pad (XR thread -> input driver)
  std::mutex pad_mutex;
  PadState pad;
  std::atomic<uint32_t> rumble{0};  // left motor << 16 | right motor
  std::atomic<bool> stick_head_relative{false};  // head-relative left stick
  std::atomic<bool> right_stick_turn{false};     // VR parity C5 TURN IN CAR: right stick X withheld from the game
  std::atomic<float> stick_lift_from{0.0f}, stick_lift_to{0.0f};  // VR parity C5 FREE RDR1: game dead-zone lift
  std::atomic<float> stick[4] = {0.0f, 0.0f, 0.0f, 0.0f};  // left, right stick (game side)
  // VR-MENU-NAV (quest_frontend_pad.h): the XR thread sends the plain menu pad (the game's frontend is up); ReadPad then
  // skips the VR input hooks (C9 throw / WPN FIRE gates); vr_hooks_skipped counts those reads (the 2 s menu line).
  std::atomic<bool> menu_route{false};
  std::atomic<uint32_t> vr_hooks_skipped{0};
  // the game thread's frontend word (SetGameFrontend; quest_frontend_pad.h GameWord) and its steady ms (0 = never)
  std::atomic<uint32_t> game_frontend_word{0};
  std::atomic<int64_t> game_frontend_ms{0};
  std::atomic<float> stick_offset{0.0f};
  // Driving (SetDriveOverride / GetGripTrigger / Pulse): the analog grips and triggers (XR thread), the wheel's
  // stick override and hand flags with the steady-clock ms of the last update (game thread), and the pending haptic
  // pulse per hand (sequence bumped after amplitude / duration are stored).
  std::atomic<float> grip[2] = {0.0f, 0.0f};
  std::atomic<float> trigger[2] = {0.0f, 0.0f};
  std::atomic<bool> drive_on{false};
  std::atomic<float> drive_left_x{0.0f};
  std::atomic<uint32_t> drive_flags{0};
  std::atomic<uint32_t> car_pad_flags{0};  // quest_car_pad.h
  std::atomic<int64_t> car_pad_ms{0};
  std::atomic<int64_t> drive_ms{0};
  // The support hand's GripOwner flags (skeleton thread).
  std::atomic<uint32_t> support_flags{0};
  std::atomic<int64_t> support_ms{0};
  // WPN P1 (SetHolsterGrip): the hands whose grip the holsters own (script thread).
  std::atomic<uint32_t> holster_mask{0};
  std::atomic<int64_t> holster_ms{0};
  // Vr-scope (SetScopeWeapon, main thread): the weapon type in a VR hand that may get the scope lens, the hand, when;
  // scope_lt_gate = the lens is on and the game scope not kept (ScopeTick); LT withheld frames (5 s line).
  std::atomic<int> scope_type{-1};
  std::atomic<int> scope_hand{-1};
  std::atomic<int64_t> scope_ms{0};
  std::atomic<bool> scope_lt_gate{true};
  std::atomic<uint32_t> scope_withheld{0};
  std::mutex scope_sight_mutex;
  ScopeSight scope_sight{};
  int64_t scope_sight_ms = 0;
  std::mutex scope_gun_mutex;
  std::array<ScopeGun, 16> scope_guns{};  // SetScopeGun, by head sample
  size_t scope_gun_next = 0;
  std::atomic<float> pulse_amplitude[2] = {0.0f, 0.0f};
  std::atomic<int> pulse_ms[2] = {0, 0};
  std::atomic<uint32_t> pulse_seq[2] = {0u, 0u};
  // Eye separation of the stereo layer's right eye (metres, 0 = mono).
  std::atomic<float> stereo_ipd{0.0f};  // view basis yaw - game camera yaw
  // BODY-SCALE (quest_head.h HeadPose::space_epoch / recenter_requests): XR reference-space changes applied (XR
  // thread) and VR menu RECENTER requests (RequestRecenter, any thread); copied into every published pose.
  std::atomic<uint32_t> space_epoch{0};
  std::atomic<uint32_t> recenter_requests{0};
  // HEAD-HIDE H0 (HeadPose::session_state / session_changes): the last session state and the state-change count (XR
  // thread's PollEvents), copied into every published pose.
  std::atomic<int32_t> session_state{0};
  std::atomic<uint32_t> session_changes{0};
  // Head pose (XR thread -> game camera hook)
  std::mutex head_mutex;
  HeadPose head;
  // Pairing: cameras committed by the game -> guest images tagged by the renderer.
  struct Commit {
    float right[3], up[3];
    HeadPose pose;
    uint64_t sequence = 0;
  };
  uint64_t last_paired_commit = 0;
  // xr_yawfix_logic.h: the camera commits with their basis yaw / up axis / time and the yaw rate (under pair_mutex)
  // while the XR thread has the yaw re-projection on (yawfix_on); the XR thread copies the log.
  std::atomic<bool> yawfix_on{false};
  quest_yawfix::CommitLog yawfix_log;
  struct Tag {
    uint64_t image = 0;
    uint64_t sequence = 0;
    HeadPose pose;
  };
  std::mutex pair_mutex;
  std::array<Commit, 32> commits{};
  uint32_t commit_count = 0;
  std::array<Tag, 8> tags{};
  uint64_t tag_sequence = 0;
  // Frame camera (scene phase) -> present id -> guest image.
  HeadPose frame_pose;
  struct Presented {
    uint64_t id = 0;
    HeadPose pose;
    // TAA camera (TaaFrameView; only while TaaCameraWanted): the present's camera / projection.
    uint32_t taa_flags = 0;  // kTaaViewVi / kTaaViewP / kTaaViewViFifo / kTaaViewPFifo (0: none)
    float taa_vi[16] = {};
    float taa_P[16] = {};
  };
  std::array<Presented, 16> presents{};
  uint32_t present_count = 0;
  // TAA camera (pair_mutex; written only while TaaCameraWanted): the last FrameCamera since the last Present (HEAD
  // last-wins, consumed by FramePresented) and the latest FrameProjection.
  bool taa_has_vi = false, taa_has_P = false;
  float taa_vi[16] = {};
  float taa_P[16] = {};
  std::atomic<uint32_t> tags_matched{0}, tags_unmatched{0}, frames_with_pose{0};
  std::atomic<uint32_t> poses_fallback{0}, poseless_kept{0};
};

State& S() {
  static State state;
  return state;
}
// TAA camera (TaaCameraWanted, recorder thread): FrameCamera / FrameProjection / FramePresented keep the TAA camera
// record only while this is set (off: one relaxed load each).
std::atomic<bool> g_taa_cam{false};
std::mutex& InitMutex() {
  static std::mutex mutex;
  return mutex;
}
// Startup-verified guard (port of RDR1 GameVulkanBridge.cpp:27-51/71/89 and GameQueues.h:82-126, cfg
// xrQueueVerified -> a marker file): <files>/xr_queue_split_unverified exists while a split device of
// debug.gta4.xr_queue_prio 1/3 has not yet shown 300 frames; a launch that finds it uses today's layout
// (PREV_SPLIT_UNVERIFIED), so an unattended relaunch never retries a hanging split.
constexpr uint32_t kXrQueueVerifyFrames = 300;  // RDR1 GameQueues.h:82-83 verifyFrames
std::string XrQueueMarkerPath() {
  const State& s = S();
  return s.files_dir.empty() ? std::string() : s.files_dir + "/xr_queue_split_unverified";
}
// RDR1 gameQueueVerifyTick (GameQueues.h:107-117, ticked from the game's render thread, GameXr.cpp:4853).
// game = true: the game's paint thread after a submitted guest copy (EndGuestCopy), so a hung game (or a game
// queue stuck on its fences) never verifies; game = false: the XR thread after a successful xrEndFrame with
// layers, so a stuck XR queue never verifies either. The XR count alone verified a hung game, because the XR
// thread keeps re-showing the last image at 72 Hz. One relaxed load while no marker is armed (always in mode
// 0).
void XrQueueVerifyTick(bool game) {
  State& s = S();
  if (!s.split_marker_armed.load(std::memory_order_relaxed)) return;
  (game ? s.split_verify_frames : s.split_verify_xr_frames).fetch_add(1, std::memory_order_relaxed);
  const uint32_t frames = s.split_verify_frames.load(std::memory_order_relaxed);
  const uint32_t xr_frames = s.split_verify_xr_frames.load(std::memory_order_relaxed);
  if (frames < kXrQueueVerifyFrames || xr_frames < kXrQueueVerifyFrames ||
      s.split_redirects.load(std::memory_order_relaxed) == 0)
    return;
  if (!s.split_marker_armed.exchange(false, std::memory_order_acq_rel)) return;
  const std::string marker = XrQueueMarkerPath();
  const int removed = marker.empty() ? -1 : std::remove(marker.c_str());
  QLOG(ANDROID_LOG_WARN,
       "xr-queue-prio: verified at %u game frames / %u xr frames (redirects %u, marker removed %d)", frames,
       xr_frames, s.split_redirects.load(std::memory_order_relaxed), int(removed == 0));
}
// The launch properties read with the OpenXR instance (InitializeXr); CreateVulkanDevice hands them to G()
// (xr_g3.inc).
struct G3Launch {
  int mode = 0;  // debug.gta4.xr_g3: 0 today, 1 mutable swapchain only, 2 G3, 3 G3 "srgb" (no MUTABLE, no list)
  int targets = kXrG3DefaultTargets;
  bool format_list = false;
};
G3Launch& G3L() {
  static G3Launch launch;
  return launch;
}
// Watch over the images named by pre-recorded guest copies (see ImageDestroyed). Its mutex is a
// leaf: never held while taking another lock (ImageDestroyed may run under the stereo layer's
// g_mutex; BeginGuestCopy takes it under ring_mutex).
struct GuestWatch {
  std::mutex mutex;
  std::atomic<bool> installed{false};      // stereo vkDestroyImage hook in place
  std::atomic<uint32_t> watched_count{0};  // watched.size(), for the lock-free fast path
  std::vector<VkImage> watched;  // images registered since the last epoch bump
  uint64_t epoch = 1;            // bumped when a watched image is destroyed
  uint32_t hits = 0;             // bumps (cumulative)
};
GuestWatch& W() {
  static GuestWatch watch;
  return watch;
}
// Q3S THR (q3s_thr_logic.h): the tids the XR thread may declare to the runtime (debug.gta4.q3s_thr).
#include "q3s_thr_logic.h"
#include "q3s_title_logic.h"  // (the sched grammar / plan, also for debug.gta4.q3s_sched_xr)
std::atomic<int> g_q3s_thr_tid[quest_q3s_thr::kSlots]{};
#include "xr_win.inc"  // XRW: windowed XR-1 / XR-2 copies (debug.gta4.xr_win_copy; unset: nothing)
// debug.gta4.xr_sharpen (0 off, 1 normal, 2 quality, 3 auto), read once a second.
// The VR menu's SHARPEN AUTO (the default) = OFF while TAA runs, QUALITY otherwise (quest_taa_menu.h).
uint32_t SharpenMode() {
  static std::atomic<int64_t> next_read{0};
  static std::atomic<uint32_t> mode{2};
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  if (now >= next_read.load(std::memory_order_relaxed)) {
    next_read.store(now + 1000, std::memory_order_relaxed);
    char text[PROP_VALUE_MAX] = {};
    uint32_t value = uint32_t(std::clamp(menu::SharpenAutoMode(menu::Setting("xr_sharpen", -1), TaaOn()), 0, 3));  // VR menu
    if (__system_property_get("debug.gta4.xr_sharpen", text) > 0) {
      value = std::min<uint32_t>(uint32_t(std::strtoul(text, nullptr, 10)), 3u);
    }
    mode.store(value, std::memory_order_relaxed);
  }
  return mode.load(std::memory_order_relaxed);
}

template <typename T>
bool XrLoad(const char* name, T& out) {
  PFN_xrVoidFunction function = nullptr;
  if (!S().gpa || XR_FAILED(S().gpa(S().instance, name, &function)) || !function) {
    QLOG(ANDROID_LOG_ERROR, "missing OpenXR function %s", name);
    return false;
  }
  out = reinterpret_cast<T>(function);
  return true;
}

bool Disabled() {
  const char* env = std::getenv("GTA4_QUEST_XR");
  if (env && env[0] == '0') return true;
  const char* home = std::getenv("HOME");
  if (home) {
    struct stat info;
    if (stat((std::string(home) + "/xr_off.txt").c_str(), &info) == 0) return true;
  }
  return false;
}

void DestroyXrInstance() {
  State& s = S();
  if (s.instance != XR_NULL_HANDLE) {
    PFN_xrDestroyInstance destroy = nullptr;
    if (XrLoad("xrDestroyInstance", destroy)) destroy(s.instance);
    s.instance = XR_NULL_HANDLE;
  }
}

// Stage ring, latency, perf metrics, AppSW probe. xr_hgate.inc; debug.gta4.xr_hgate unset: false for the process,
// every hook one acquire load: the launch latch and the D0 hand-off the trace's device part calls before
// xr_hgate.inc is included.
std::atomic<bool> g_hg_on{false};
inline bool HgOn() { return g_hg_on.load(std::memory_order_acquire); }
void HgNoteRecGpu(uint32_t token, int64_t begin_mono);
// The delivery trace's rings + hooks (debug.gta4.xr_dtrace 1).
#include "xr_dtrace.inc"
int SwSaved();  // The SPACEWARP row at launch (defined after xr_m29.inc; M29Extensions reads it)
#include "xr_m29.inc"
// xr_sw_menu_logic.h: the SPACEWARP row as saved at launch (launch-only, RESTART: latched once per process) and whether
// ON RDR1 is live (the row is ON RDR1 and P2 resolved live: M29L().appsw.mode 2 after M29Extensions).
int SwSaved() {
  static const int saved = quest_sw::RowMode(menu::SavedAtLaunch("spacewarp", 0));
  return saved;
}
bool SwRdr1Live() { return quest_sw::Rdr1Live(SwSaved(), M29L().appsw.mode); }
// vr-sw-live item 4 (xr_sw_live_logic.h): the row NOW, as the player sets it in the menu (RDR1 XrHarness.cpp:528
// reads it every XR frame); SwSaved() stays the launch value for everything latched at launch.
int SwRowNow() { return quest_sw::RowMode(menu::Setting("spacewarp", SwSaved())); }
// debug.gta4.xr_latch_submit / xr_appsw_actors as the RDR1 row sees them: the prop when set, else the RDR1 value under ON
// RDR1 live, else empty (the length, as __system_property_get).
int SwProp(const char* name, const char* rdr1_value, char text[PROP_VALUE_MAX]) {
  char raw[PROP_VALUE_MAX] = {};
  __system_property_get(name, raw);
  return quest_sw::PropOrRdr1(raw, SwRdr1Live(), rdr1_value, text, PROP_VALUE_MAX);
}
// The lockstep pacer's gate (debug.gta4.pace).
#include "xr_pace.inc"
void AppswReadLaunch();  // xr_appsw.inc, included after ImageBarrier
void CensusReadLaunch();  // P2 diagnostics D1 / D3 (xr_census.inc)
void CamFifoReadLaunch();  // F1 camera FIFO (xr_camfifo.inc)

bool InitializeXr() {
  State& s = S();
  if (s.instance != XR_NULL_HANDLE) return true;
  JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
  jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
  if (!env || !activity) {
    QLOG(ANDROID_LOG_ERROR, "no JNI env / activity from SDL");
    return false;
  }
  if (env->GetJavaVM(&s.vm) != JNI_OK) return false;
  s.activity = env->NewGlobalRef(activity);
  env->DeleteLocalRef(activity);
  if (const char* home = std::getenv("HOME")) s.files_dir = home;

  s.loader = dlopen("libopenxr_loader.so", RTLD_NOW | RTLD_LOCAL);
  if (!s.loader) {
    QLOG(ANDROID_LOG_ERROR, "OpenXR loader unavailable: %s", dlerror());
    return false;
  }
  s.gpa = reinterpret_cast<PFN_xrGetInstanceProcAddr>(dlsym(s.loader, "xrGetInstanceProcAddr"));
  if (!s.gpa) return false;

  PFN_xrInitializeLoaderKHR initialize_loader = nullptr;
  if (!XrLoad("xrInitializeLoaderKHR", initialize_loader)) return false;
  XrLoaderInitInfoAndroidKHR loader_info{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
  loader_info.applicationVM = s.vm;
  loader_info.applicationContext = s.activity;
  XrResult r =
      initialize_loader(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&loader_info));
  if (XR_FAILED(r)) {
    QLOG(ANDROID_LOG_ERROR, "xrInitializeLoaderKHR failed: %d", r);
    return false;
  }

  PFN_xrEnumerateInstanceExtensionProperties enumerate = nullptr;
  PFN_xrCreateInstance create = nullptr;
  if (!XrLoad("xrEnumerateInstanceExtensionProperties", enumerate) ||
      !XrLoad("xrCreateInstance", create)) {
    return false;
  }
  uint32_t count = 0;
  if (XR_FAILED(enumerate(nullptr, 0, &count, nullptr)) || count > 4096) return false;
  std::vector<XrExtensionProperties> extensions(count, {XR_TYPE_EXTENSION_PROPERTIES});
  if (XR_FAILED(enumerate(nullptr, count, &count, extensions.data()))) return false;
  auto supported = [&](const char* name) {
    for (uint32_t i = 0; i < count; ++i) {
      if (!std::strcmp(extensions[i].extensionName, name)) return true;
    }
    return false;
  };
  std::vector<const char*> enabled{XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
                                   XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME};
  for (const char* name : enabled) {
    if (!supported(name)) {
      QLOG(ANDROID_LOG_ERROR, "required OpenXR extension missing: %s", name);
      return false;
    }
  }
  s.perf_settings = supported(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
  if (s.perf_settings) enabled.push_back(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
  {  // Q3S THR (q3s_thr_logic.h): the extension only when the prop is set at launch (unset: as before)
    char thr_text[PROP_VALUE_MAX] = {};
    const int thr_len = __system_property_get(quest_q3s_thr::kProp, thr_text);
    s.thread_settings = quest_q3s_thr::Parse(thr_text, thr_len).any && supported(XR_KHR_ANDROID_THREAD_SETTINGS_EXTENSION_NAME);
    if (s.thread_settings) enabled.push_back(XR_KHR_ANDROID_THREAD_SETTINGS_EXTENSION_NAME);
    if (thr_len > 0)
      QLOG(ANDROID_LOG_WARN, "q3s-thr prop '%s' extension %s", thr_text, s.thread_settings ? "enabled" : "NOT enabled");
  }
  s.refresh_rate = supported(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
  if (s.refresh_rate) enabled.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
  s.layer_settings = supported(XR_FB_COMPOSITION_LAYER_SETTINGS_EXTENSION_NAME);
  if (s.layer_settings) enabled.push_back(XR_FB_COMPOSITION_LAYER_SETTINGS_EXTENSION_NAME);
  s.auto_layer_filter = s.layer_settings && supported(XR_META_AUTOMATIC_LAYER_FILTER_EXTENSION_NAME);
  if (s.auto_layer_filter) enabled.push_back(XR_META_AUTOMATIC_LAYER_FILTER_EXTENSION_NAME);
  s.visibility_mask = supported(XR_KHR_VISIBILITY_MASK_EXTENSION_NAME);
  if (s.visibility_mask) enabled.push_back(XR_KHR_VISIBILITY_MASK_EXTENSION_NAME);
  // debug.gta4.xr_g3 (0 / unset = today: the extension list is unchanged) and debug.gta4.xr_g3_targets, read
  // once here.
  {
    G3Launch& l = G3L();
    char text[PROP_VALUE_MAX] = {};
    l.mode = 0;
    if (__system_property_get("debug.gta4.xr_g3", text) > 0) {
      const long value = std::strtol(text, nullptr, 10);
      l.mode = XrG3ParseMode(value);  // 0..3; anything else 0
    }
    l.targets = kXrG3DefaultTargets;
    text[0] = 0;
    if (__system_property_get("debug.gta4.xr_g3_targets", text) > 0) {
      const long value = std::strtol(text, nullptr, 10);
      if (value == 1 || value == 2) l.targets = int(value);
    }
    if (l.mode == kXrG3ModeSrgb) {
      // Mode 3: today's swapchain (no MUTABLE, no format list): no extension.
      l.format_list = false;
      QLOG(ANDROID_LOG_WARN, "g3: debug.gta4.xr_g3 3 (srgb: no MUTABLE, no format list), targets %d", l.targets);
    } else if (l.mode >= 1) {
      l.format_list = supported(XR_KHR_VULKAN_SWAPCHAIN_FORMAT_LIST_EXTENSION_NAME);
      if (l.format_list) {
        enabled.push_back(XR_KHR_VULKAN_SWAPCHAIN_FORMAT_LIST_EXTENSION_NAME);
        QLOG(ANDROID_LOG_WARN, "g3: debug.gta4.xr_g3 %d, targets %d, %s enabled", l.mode, l.targets,
             XR_KHR_VULKAN_SWAPCHAIN_FORMAT_LIST_EXTENSION_NAME);
      } else {
        QLOG(ANDROID_LOG_ERROR, "g3: swapchain_format_list missing; debug.gta4.xr_g3 %d -> 0", l.mode);
        l.mode = 0;
      }
    }
  }
  XrwReadLaunch(G3L().mode);  // XRW: debug.gta4.xr_win_copy / xr_win_guard (unset: off, no line)
  // xr_m29.inc: the launch props; with all of them unset nothing is added or logged. P1a (xr_pace.inc):
  // debug.gta4.pace >= 1 forces the stage ring / latency chain on (props unset: nothing).
  const bool pace_stages = PaceReadLaunch(G3L().mode);
  // xr_dtrace.inc: debug.gta4.xr_dtrace 1 forces the stamps on too (unset: nothing, no line).
  const bool dt_stages = DtReadLaunch();
  M29Extensions(supported, enabled, G3L().mode, G3L().targets, pace_stages || dt_stages);
  AppswReadLaunch();  // The debug.gta4.xr_appsw_* props of mode 2 (nothing otherwise)
  CensusReadLaunch();  // P2 diagnostics: debug.gta4.xr_appsw_census / xr_pose_census (unset: nothing)
  CamFifoReadLaunch();  // debug.gta4.xr_cam_fifo / _lead / _spin_us (unset: nothing)
  QLOG(ANDROID_LOG_INFO, "composition layer settings %d, automatic layer filter %d",
       int(s.layer_settings), int(s.auto_layer_filter));

  XrInstanceCreateInfoAndroidKHR android{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
  android.applicationVM = s.vm;
  android.applicationActivity = s.activity;
  XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
  info.next = &android;
  std::strncpy(info.applicationInfo.applicationName, "GTA IV Quest",
               XR_MAX_APPLICATION_NAME_SIZE - 1);
  std::strncpy(info.applicationInfo.engineName, "ReXGlue", XR_MAX_ENGINE_NAME_SIZE - 1);
  info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
  info.enabledExtensionCount = uint32_t(enabled.size());
  info.enabledExtensionNames = enabled.data();
  r = create(&info, &s.instance);
  if (XR_FAILED(r) || s.instance == XR_NULL_HANDLE) {
    QLOG(ANDROID_LOG_ERROR, "xrCreateInstance failed: %d", r);
    s.instance = XR_NULL_HANDLE;
    return false;
  }
  PFN_xrGetSystem get_system = nullptr;
  if (!XrLoad("xrGetSystem", get_system)) {
    DestroyXrInstance();
    return false;
  }
  XrSystemGetInfo system_info{XR_TYPE_SYSTEM_GET_INFO};
  system_info.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
  r = get_system(s.instance, &system_info, &s.system);
  if (XR_FAILED(r)) {
    QLOG(ANDROID_LOG_ERROR, "xrGetSystem failed: %d", r);
    DestroyXrInstance();
    return false;
  }
  QLOG(ANDROID_LOG_INFO, "OpenXR instance ready (perf settings %d, refresh rate %d)",
       int(s.perf_settings), int(s.refresh_rate));
  return true;
}

// ---------------------------------------------------------------- Vulkan --

template <typename T>
bool VkLoad(const char* name, T& out) {
  out = reinterpret_cast<T>(S().vk.gdpa(S().device, name));
  if (!out) QLOG(ANDROID_LOG_ERROR, "missing Vulkan device function %s", name);
  return out != nullptr;
}

bool LoadDeviceFunctions() {
  State& s = S();
  Device& d = s.vk;
  d.gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
      s.vk_gipa(s.vk_instance, "vkGetDeviceProcAddr"));
  d.GetPhysicalDeviceMemoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
      s.vk_gipa(s.vk_instance, "vkGetPhysicalDeviceMemoryProperties"));
  if (!d.gdpa || !d.GetPhysicalDeviceMemoryProperties) return false;
  bool ok = true;
#define QXR_VK(name) ok &= VkLoad("vk" #name, d.name)
  QXR_VK(GetDeviceQueue);
  QXR_VK(CreateImage);
  QXR_VK(DestroyImage);
  QXR_VK(GetImageMemoryRequirements);
  QXR_VK(AllocateMemory);
  QXR_VK(FreeMemory);
  QXR_VK(BindImageMemory);
  QXR_VK(CreateBuffer);
  QXR_VK(DestroyBuffer);
  QXR_VK(GetBufferMemoryRequirements);
  QXR_VK(BindBufferMemory);
  QXR_VK(MapMemory);
  QXR_VK(CreateCommandPool);
  QXR_VK(DestroyCommandPool);
  QXR_VK(AllocateCommandBuffers);
  QXR_VK(ResetCommandBuffer);
  QXR_VK(ResetCommandPool);
  QXR_VK(BeginCommandBuffer);
  QXR_VK(EndCommandBuffer);
  QXR_VK(CmdPipelineBarrier);
  QXR_VK(CmdBlitImage);
  QXR_VK(CmdCopyImage);
  QXR_VK(CmdCopyImageToBuffer);
  QXR_VK(CmdCopyBufferToImage);
  QXR_VK(CreateFence);
  QXR_VK(DestroyFence);
  QXR_VK(ResetFences);
  QXR_VK(WaitForFences);
  QXR_VK(GetFenceStatus);
  QXR_VK(QueueSubmit);
  QXR_VK(DeviceWaitIdle);
#undef QXR_VK
  return ok;
}

uint32_t FindMemoryType(uint32_t bits, VkMemoryPropertyFlags wanted) {
  VkPhysicalDeviceMemoryProperties properties;
  S().vk.GetPhysicalDeviceMemoryProperties(S().physical, &properties);
  for (uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
    if ((bits & (1u << i)) && (properties.memoryTypes[i].propertyFlags & wanted) == wanted) {
      return i;
    }
  }
  return UINT32_MAX;
}

VkImageMemoryBarrier ImageBarrier(VkImage image, VkAccessFlags src, VkAccessFlags dst,
                                  VkImageLayout from, VkImageLayout to, uint32_t layers = 1,
                                  uint32_t base_layer = 0) {
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcAccessMask = src;
  barrier.dstAccessMask = dst;
  barrier.oldLayout = from;
  barrier.newLayout = to;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, base_layer, layers};
  return barrier;
}

// Records by present id, slot depth (debug.gta4.xr_appsw 2).
#include "xr_appsw.inc"
// P2 diagnostics : D1 / D3 censuses, D2 dual depth capture (props, off).
#include "xr_census.inc"
// The camera FIFO binding a frame to its own camera (debug.gta4.xr_cam_fifo).
#include "xr_camfifo.inc"
// The actor sets of the rendered frames by camera FIFO seq (debug.gta4.xr_appsw_actors / ON RDR1)
#include "xr_appsw_actors.inc"
// SDC visibility census (quest/sdc/sdc_vis_shared.h): the depth channel D2 feeds (gta4_quest_sdc bit 16).
#include "../sdc/sdc_vis_xr.inc"
#include "xr_appsw_depth2.inc"

void DestroyRing() {
  State& s = S();
  Device& d = s.vk;
  // guest_check objects (called after DeviceWaitIdle or before any submit).
  if (s.check_pool) d.DestroyCommandPool(s.device, s.check_pool, nullptr);
  for (int eye = 0; eye < 2; ++eye) {
    if (s.check_image[eye]) d.DestroyImage(s.device, s.check_image[eye], nullptr);
    if (s.check_image_memory[eye]) d.FreeMemory(s.device, s.check_image_memory[eye], nullptr);
    s.check_image[eye] = VK_NULL_HANDLE;
    s.check_image_memory[eye] = VK_NULL_HANDLE;
  }
  if (s.check_buffer) d.DestroyBuffer(s.device, s.check_buffer, nullptr);
  if (s.check_memory) d.FreeMemory(s.device, s.check_memory, nullptr);
  s.check_pool = VK_NULL_HANDLE;
  s.check_command = VK_NULL_HANDLE;
  s.check_buffer = VK_NULL_HANDLE;
  s.check_memory = VK_NULL_HANDLE;
  s.check_mapped = nullptr;
  s.check_slot = -1;
  // The oracle fence and state, the last copy (its slot is gone).
  if (s.post_fence) d.DestroyFence(s.device, s.post_fence, nullptr);
  s.post_fence = VK_NULL_HANDLE;
  s.post = State::PostCheck{};
  s.n1_eval = quest_n1::N1CheckEval{};  // A chunked compare in progress reads check_buffer
  s.n1_eval_post = State::PostCheck{};
  s.post_last = s.post_next = NdPostLastCopy{};
  AppswDestroySlotDepth();  // The slots' depths and records (nothing unless P2 made them)
  for (Slot& slot : s.slots) {
    if (slot.fence) d.DestroyFence(s.device, slot.fence, nullptr);
    if (slot.pool) d.DestroyCommandPool(s.device, slot.pool, nullptr);
    if (slot.prerec_pool) d.DestroyCommandPool(s.device, slot.prerec_pool, nullptr);  // K5-b
    if (slot.image) d.DestroyImage(s.device, slot.image, nullptr);
    if (slot.memory) d.FreeMemory(s.device, slot.memory, nullptr);
    if (slot.right) d.DestroyImage(s.device, slot.right, nullptr);
    if (slot.right_memory) d.FreeMemory(s.device, slot.right_memory, nullptr);
    if (slot.hud) d.DestroyImage(s.device, slot.hud, nullptr);
    if (slot.hud_memory) d.FreeMemory(s.device, slot.hud_memory, nullptr);
    slot = Slot{};
  }
  s.width = s.height = 0;
  g_n1_ring_w.store(0, std::memory_order_relaxed);
  g_n1_ring_h.store(0, std::memory_order_relaxed);
  s.xr2d_launch = 0;  // A3 XR2D
  s.xr2d_mutable = false;
  ++s.ring_generation;
}

// ---- XR2D: the ring's launch usage ----
// debug.gta4.xr2_draw, read once at ring creation (presenter thread). Unset: kXr2dDrawDefault (2); 0: CreateRing's
// create info is the copy path's.
int Xr2dReadLaunchProp() {
  char text[PROP_VALUE_MAX] = {};
  if (__system_property_get("debug.gta4.xr2_draw", text) <= 0 || !text[0]) return kXr2dDrawDefault;  // unset: default
  return Xr2dParseDraw(text);
}
// The ring image create info + XR2D's bits (`list`: the {UNORM, SRGB} view list of a MUTABLE ring).
void Xr2dApplyRingUsage(VkImageCreateInfo& info, const Xr2dRingUsage& usage, const VkImageFormatListCreateInfo* list) {
  if (!usage.sampled) return;
  info.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
  if (usage.mutable_format) {
    info.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    info.pNext = list;
  }
}
// The size probe (9: "size A vs B align ..."): VkMemoryRequirements of a ring image with and without the bits; a
// create that fails with MUTABLE falls back to SAMPLED only, one that fails with SAMPLED to none (logged).
Xr2dRingUsage Xr2dProbeRing(const VkImageCreateInfo& base, Xr2dRingUsage usage, const VkImageFormatListCreateInfo* list,
                            VkDeviceSize size[2], VkDeviceSize align[2]) {
  State& s = S();
  Device& d = s.vk;
  const auto probe = [&](const VkImageCreateInfo& info, VkDeviceSize* sz, VkDeviceSize* al) {
    VkImage image = VK_NULL_HANDLE;
    if (d.CreateImage(s.device, &info, nullptr, &image) != VK_SUCCESS) return false;
    VkMemoryRequirements requirements;
    d.GetImageMemoryRequirements(s.device, image, &requirements);
    d.DestroyImage(s.device, image, nullptr);
    *sz = requirements.size;
    *al = requirements.alignment;
    return true;
  };
  probe(base, &size[1], &align[1]);
  while (usage.sampled) {
    VkImageCreateInfo info = base;
    Xr2dApplyRingUsage(info, usage, list);
    if (probe(info, &size[0], &align[0])) return usage;
    QLOG(ANDROID_LOG_ERROR, "xr2d: a ring image with +SAMPLED%s failed; %s", usage.mutable_format ? "+MUTABLE" : "",
         usage.mutable_format ? "SAMPLED only (conv 2 refused)" : "today's usage (XR2D off)");
    if (usage.mutable_format) {
      usage.mutable_format = false;
    } else {
      usage.sampled = false;
    }
  }
  return usage;
}

// Ring mutex held. Ring images keep the first guest extent; later extents
// are scaled by the blit.
bool CreateRing(uint32_t width, uint32_t height) {
  State& s = S();
  Device& d = s.vk;
  // A3 XR2D (4.1): debug.gta4.xr2_draw at ring creation; 0 (unset): nothing below changes.
  Xr2dRingUsage xr2d_usage = Xr2dRingUsageFor(Xr2dReadLaunchProp());
  const VkFormat xr2d_formats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB};
  VkImageFormatListCreateInfo xr2d_list{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
  xr2d_list.viewFormatCount = 2;
  xr2d_list.pViewFormats = xr2d_formats;
  VkDeviceSize xr2d_size[2] = {}, xr2d_align[2] = {};  // with / without the XR2D bits
  for (Slot& slot : s.slots) {
    VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = VK_FORMAT_R8G8B8A8_UNORM;
    image_info.extent = {width, height, 1};
    image_info.mipLevels = 1;
    image_info.arrayLayers = 1;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (xr2d_usage.sampled) [[unlikely]] {  // A3 XR2D
      if (&slot == &s.slots[0]) xr2d_usage = Xr2dProbeRing(image_info, xr2d_usage, &xr2d_list, xr2d_size, xr2d_align);
      Xr2dApplyRingUsage(image_info, xr2d_usage, &xr2d_list);
    }
    const auto create = [&](VkImage& image, VkDeviceMemory& memory) {
      if (d.CreateImage(s.device, &image_info, nullptr, &image) != VK_SUCCESS) return false;
      VkMemoryRequirements requirements;
      d.GetImageMemoryRequirements(s.device, image, &requirements);
      VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
      allocate.allocationSize = requirements.size;
      allocate.memoryTypeIndex =
          FindMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
      return allocate.memoryTypeIndex != UINT32_MAX &&
             d.AllocateMemory(s.device, &allocate, nullptr, &memory) == VK_SUCCESS &&
             d.BindImageMemory(s.device, image, memory, 0) == VK_SUCCESS;
    };
    if (!create(slot.image, slot.memory) || !create(slot.right, slot.right_memory)) return false;
    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex = s.family;
    if (d.CreateCommandPool(s.device, &pool_info, nullptr, &slot.pool) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo command_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    command_info.commandPool = slot.pool;
    command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_info.commandBufferCount = 1;
    if (d.AllocateCommandBuffers(s.device, &command_info, &slot.command) != VK_SUCCESS) {
      return false;
    }
    VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (d.CreateFence(s.device, &fence_info, nullptr, &slot.fence) != VK_SUCCESS) return false;
  }
  s.width = width;
  s.height = height;
  g_n1_ring_w.store(width, std::memory_order_relaxed);
  g_n1_ring_h.store(height, std::memory_order_relaxed);
  ++s.ring_generation;
  {
    char text[PROP_VALUE_MAX] = {};
    s.guest_check_launch = __system_property_get("debug.gta4.guest_check", text) > 0 &&
                           std::strtol(text, nullptr, 10) == 1;
  }
  s.xr2d_launch = xr2d_usage.mutable_format ? kXr2dConvView : (xr2d_usage.sampled ? kXr2dConvTable : 0);
  s.xr2d_mutable = xr2d_usage.mutable_format;
  if (s.xr2d_launch) [[unlikely]] {  // XR2D (9): the usage bits and their memory cost
    QLOG(ANDROID_LOG_INFO, "guest ring: %d x %ux%u RGBA8 (+SAMPLED%s xr2d) size %llu vs %llu align %llu vs %llu%s",
         kSlots, width, height, s.xr2d_mutable ? "+MUTABLE" : "", (unsigned long long)xr2d_size[0],
         (unsigned long long)xr2d_size[1], (unsigned long long)xr2d_align[0], (unsigned long long)xr2d_align[1],
         s.guest_check_launch ? " (guest_check on)" : "");
  } else {
    QLOG(ANDROID_LOG_INFO, "guest ring: %d x %ux%u RGBA8%s", kSlots, width, height,
         s.guest_check_launch ? " (guest_check on)" : "");
  }
  return true;
}

// ------------------------------------------- guest copy helpers --
// The guest -> ring blit used to be recorded per copy (ResetCommandBuffer + Begin(ONE_TIME_SUBMIT)
// + 2-4 barriers + 1-2 blits + End): the same pattern whose record cost 7.4-8.2 ms CPU per call on
// the XR thread (Adreno kgsl_sharedmem_alloc, K5-a). debug.gta4.guest_prerec (read on every copy;
// unset / empty / 0 = the old path):
//  0 = old: slot.command reset + recorded per copy;
//  1 = pre-recorded: per slot, one buffer per (guest image, right-eye image, right layer, guest
//      extent), recorded once (flags 0) and resubmitted. The slot's buffers are submitted with the
//      slot's fence only and the slot is chosen only after that fence signalled, so none of them is
//      pending when it is resubmitted or its pool destroyed. Rebuilt per slot when a named image is
//      destroyed (GuestWatch epoch, stereo vkDestroyImage hook), when the slot holds 8 keys, and
//      the whole ring set with the ring (DestroyRing). A failed record falls back to the old path.
// Both modes record through RecordGuestCopy: the same commands in the same order.

// ---- the clean picture under the panels (quest_hud_clean.h) ----
struct HudCleanState {
  std::mutex mutex;  // creation and destruction; the images are written by the recorder's commands only
  VkImage patch[quest_hud_clean::kPatches] = {};
  VkDeviceMemory memory[quest_hud_clean::kPatches] = {};
  VkBuffer black = VK_NULL_HANDLE;
  VkDeviceMemory black_memory = VK_NULL_HANDLE;
  bool ready = false, failed = false;
  uint32_t next = 0;
  std::atomic<bool> on{false};  // XR thread: the panels are in use, not the theater
  std::atomic<bool> radar{false};      // ... and the minimap has its panel
  std::atomic<bool> no_slot{false};    // a cut-out image could not be had: nothing is cut any more
  std::atomic<uint32_t> saved{0}, restored{0}, lost{0};
};
HudCleanState& HC() {
  static HudCleanState state;
  return state;
}
bool HudCleanImage(VkImage* image, VkDeviceMemory* memory, int32_t height) {
  State& s = S();
  Device& d = s.vk;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = VK_FORMAT_R8G8B8A8_UNORM;  // = the ring images
  info.extent = {uint32_t(quest_hud_clean::kAtlasW), uint32_t(height), 1};
  info.mipLevels = info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (d.CreateImage(s.device, &info, nullptr, image) != VK_SUCCESS) return false;
  VkMemoryRequirements need;
  d.GetImageMemoryRequirements(s.device, *image, &need);
  VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  allocate.allocationSize = need.size;
  allocate.memoryTypeIndex = FindMemoryType(need.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  return allocate.memoryTypeIndex != UINT32_MAX &&
         d.AllocateMemory(s.device, &allocate, nullptr, memory) == VK_SUCCESS &&
         d.BindImageMemory(s.device, *image, *memory, 0) == VK_SUCCESS;
}
void HudCleanDestroy() {  // after the device idle wait
  State& s = S();
  Device& d = s.vk;
  HudCleanState& h = HC();
  std::lock_guard<std::mutex> lock(h.mutex);
  for (int i = 0; i < quest_hud_clean::kPatches; ++i) {
    if (h.patch[i]) d.DestroyImage(s.device, h.patch[i], nullptr);
    if (h.memory[i]) d.FreeMemory(s.device, h.memory[i], nullptr);
    h.patch[i] = VK_NULL_HANDLE;
    h.memory[i] = VK_NULL_HANDLE;
  }
  if (h.black) d.DestroyBuffer(s.device, h.black, nullptr);
  if (h.black_memory) d.FreeMemory(s.device, h.black_memory, nullptr);
  h.black = VK_NULL_HANDLE;
  h.black_memory = VK_NULL_HANDLE;
  h.ready = h.failed = false;
  h.no_slot.store(false, std::memory_order_relaxed);
}
// h.mutex held.
bool HudCleanEnsure() {
  State& s = S();
  Device& d = s.vk;
  HudCleanState& h = HC();
  if (h.ready || h.failed) return h.ready;
  bool ok = true;
  for (int i = 0; i < quest_hud_clean::kPatches && ok; ++i)
    ok = HudCleanImage(&h.patch[i], &h.memory[i], quest_hud_clean::kPatchH);
  if (ok) {
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    for (const quest_hud_clean::Rect& c : quest_hud_clean::kCell)
      info.size = std::max<VkDeviceSize>(info.size, VkDeviceSize(c.w) * c.h * 4);
    info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    ok = d.CreateBuffer(s.device, &info, nullptr, &h.black) == VK_SUCCESS;
    VkMemoryRequirements need{};
    if (ok) d.GetBufferMemoryRequirements(s.device, h.black, &need);
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = need.size;
    allocate.memoryTypeIndex = FindMemoryType(
        need.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    void* mapped = nullptr;
    ok = ok && allocate.memoryTypeIndex != UINT32_MAX &&
         d.AllocateMemory(s.device, &allocate, nullptr, &h.black_memory) == VK_SUCCESS &&
         d.BindBufferMemory(s.device, h.black, h.black_memory, 0) == VK_SUCCESS &&
         d.MapMemory(s.device, h.black_memory, 0, VK_WHOLE_SIZE, 0, &mapped) == VK_SUCCESS;
    if (ok) std::memset(mapped, 0, size_t(info.size));  // (stays mapped until it is freed)
  }
  h.ready = ok;
  h.failed = !ok;
  QLOG(ok ? ANDROID_LOG_INFO : ANDROID_LOG_ERROR, "XR hud clean: %s", ok ? "patches ready" : "unavailable");
  return ok;
}
// The copy part (RecordGuestCopy): the boxes of the frame's right eye -> `hud`, the saved pictures -> the boxes of
// both eyes. No `hud`: the pictures only.
struct HudCleanCopy {
  VkImage patch = VK_NULL_HANDLE, hud = VK_NULL_HANDLE;
  quest_hud_clean::Frame frame;
};
void RecordHudClean(VkCommandBuffer command, VkImage guest_right, uint32_t right_layer, VkImage dst_right,
                    VkImage dst_left, const HudCleanCopy& c) {
  Device& d = S().vk;
  constexpr VkPipelineStageFlags kT = VK_PIPELINE_STAGE_TRANSFER_BIT;
  const auto regions = [&](VkImageBlit* out, bool cut, int half) {
    uint32_t n = 0;
    for (int p = 0; p < quest_hud_clean::kParts; ++p) {
      if (!c.frame.Has(p)) continue;
      const quest_hud_clean::Rect& eye = c.frame.box[p];
      const quest_hud_clean::Rect atlas = quest_hud_clean::PatchRect(half, p, eye);
      const quest_hud_clean::Rect &from = cut ? eye : atlas, &to = cut ? atlas : eye;
      VkImageBlit& b = out[n++];
      b = VkImageBlit{};
      b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, cut ? right_layer : 0u, 1};
      b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      b.srcOffsets[0] = {from.x, from.y, 0};
      b.srcOffsets[1] = {from.x + from.w, from.y + from.h, 1};
      b.dstOffsets[0] = {to.x, to.y, 0};
      b.dstOffsets[1] = {to.x + to.w, to.y + to.h, 1};
    }
    return n;
  };
  VkImageBlit blits[quest_hud_clean::kParts];
  const VkImageMemoryBarrier before[3] = {
      ImageBarrier(dst_right, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL),
      ImageBarrier(dst_left, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL),
      ImageBarrier(c.hud, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)};
  d.CmdPipelineBarrier(command, kT, kT, 0, 0, nullptr, 0, nullptr, c.hud ? 3 : 2, before);
  uint32_t n = 0;
  if (c.hud) {
    n = regions(blits, true, quest_hud_clean::kRight);
    d.CmdBlitImage(command, guest_right, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, c.hud,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, n, blits, VK_FILTER_NEAREST);
  }
  for (int half = 0; half < quest_hud_clean::kHalves; ++half) {
    n = regions(blits, false, half);
    d.CmdBlitImage(command, c.patch, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   half == quest_hud_clean::kRight ? dst_right : dst_left, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, n, blits,
                   VK_FILTER_NEAREST);
  }
  if (!c.hud) return;
  const VkImageMemoryBarrier after = ImageBarrier(c.hud, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  d.CmdPipelineBarrier(command, kT, kT, 0, 0, nullptr, 0, nullptr, 1, &after);
}

// Ring mutex held. The guest -> (dst, dst_right) blit; dst_right only when guest_right is set.
// R10-post: `region` (oracle reference only, nd_post_plan_logic.h NdPostReferenceRegion) replaces the x range of the
// blit; nullptr = the whole extent (every copy).
// `depth` (xr_appsw.inc AppswGuestCopyPlan; nullptr / empty = none) adds the copy of the frame's small depth target
// into the slot's depth after the colour.
// XRW: `win` (xr_win.inc XrwGuestPlan; nullptr = the whole extent, every copy with XRW off) = the rects of the left and
// right blits; only given when the guest extent is the ring extent (NEAREST: a plain copy, so a sub-rect is byte for
// byte the same pixels as the whole blit there) and never together with `region`. A ring image that a submitted copy
// wrote before (win->keep) is TRANSFER_SRC_OPTIMAL at rest: its barrier keeps the contents outside the rect (UNDEFINED
// would leave them undefined).
// `copy` = vkCmdCopyImage at the two blit sites (the guest image is the RGBA8 eye companion E, the extent the ring's: a
// raw copy of the same rect - the whole extent or the XRW rect - with the right eye's layer), never combined with
// `region` (an oracle reference stays a blit); `shift` = the c1 control (destination offset +shift texels; the check
// images only).
void RecordGuestCopy(VkCommandBuffer command, VkImage guest, VkImage guest_right,
                     uint32_t right_layer, uint32_t width, uint32_t height, VkImage dst,
                     VkImage dst_right, const NdPostBlitRegion* region = nullptr,
                     const AppswCopyPlan* depth = nullptr, const XrwGuestWin* win = nullptr, bool copy = false,
                     int32_t shift = 0, const HudCleanCopy* clean = nullptr) {
  State& s = S();
  Device& d = s.vk;
  constexpr VkPipelineStageFlags kGuestStages =
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  VkImageMemoryBarrier before[2] = {
      ImageBarrier(guest, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL),
      ImageBarrier(dst, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)};
  if (win && win->keep[0]) [[unlikely]] before[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  d.CmdPipelineBarrier(command, kGuestStages | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, before);
  // M4: the right eye (twin of the guest output image) when stereo rendered it.
  const bool has_right = guest_right != VK_NULL_HANDLE;
  if (has_right) {
    VkImageMemoryBarrier right_before[2] = {
        ImageBarrier(guest_right, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 1, right_layer),
        ImageBarrier(dst_right, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)};
    if (win && win->keep[1]) [[unlikely]] right_before[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    d.CmdPipelineBarrier(command, kGuestStages | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2,
                         right_before);
  }
  VkImageBlit blit{};
  blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  blit.srcOffsets[1] = {int32_t(width), int32_t(height), 1};
  blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  blit.dstOffsets[1] = {int32_t(s.width), int32_t(s.height), 1};
  if (region) {
    blit.srcOffsets[0].x = region->src_x0;
    blit.srcOffsets[1].x = region->src_x1;
    blit.dstOffsets[0].x = region->dst_x0;
    blit.dstOffsets[1].x = region->dst_x1;
  }
  const VkFilter filter =
      (width == s.width && height == s.height) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
  const auto xrw_window = [&blit](const XrwRect& r) {  // XRW: the same rect in source and destination
    blit.srcOffsets[0] = blit.dstOffsets[0] = {r.x0, r.y0, 0};
    blit.srcOffsets[1] = blit.dstOffsets[1] = {r.x1, r.y1, 1};
  };
  if (win) [[unlikely]] xrw_window(win->rect[0]);
  // N0 ceiling bit 1: no colour blit (both eyes); barriers and the depth copy below stay. (N1: or ceiling
  // 8192 "xr1" alone; the copy is counted under the bit that caused it, 1 first.)
  const uint32_t nfg_bits = g_nfg_bits.load(std::memory_order_relaxed);
  const bool nfg_skip = (nfg_bits & kNfgXr1Bits) != 0;
  if (nfg_skip) [[unlikely]]
    ((nfg_bits & 1u) ? g_nfg_xr1_skipped : g_nfg_xr1_only_skipped).fetch_add(1, std::memory_order_relaxed);
  // The raw copy of the blit's rect (same extent: the blit is NEAREST 1:1 there).
  const bool n1_copy = copy && !region && width == s.width && height == s.height;
  const auto n1_copy_image = [&](VkImage src, VkImage to) {
    const quest_n1::N1CopyRect r =
        quest_n1::N1CopyRegion(blit.srcOffsets[0].x, blit.srcOffsets[0].y, blit.srcOffsets[1].x,
                               blit.srcOffsets[1].y, blit.srcSubresource.baseArrayLayer, shift);
    VkImageCopy c{};
    c.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, r.src_layer, 1};
    c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.srcOffset = {r.src_x, r.src_y, 0};
    c.dstOffset = {r.dst_x, r.dst_y, 0};
    c.extent = {r.w, r.h, 1};
    if (r.w && r.h)
      d.CmdCopyImage(command, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                     &c);
  };
  if (!nfg_skip) {
    if (n1_copy) [[unlikely]]
      n1_copy_image(guest, dst);
    else
      d.CmdBlitImage(command, guest, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, filter);
  }
  if (has_right) {
    blit.srcSubresource.baseArrayLayer = right_layer;
    if (win) [[unlikely]] xrw_window(win->rect[1]);
    if (!nfg_skip) {
      if (n1_copy) [[unlikely]]
        n1_copy_image(guest_right, dst_right);
      else
        d.CmdBlitImage(command, guest_right, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst_right,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, filter);
    }
    if (clean) RecordHudClean(command, guest_right, right_layer, dst_right, dst, *clean);
    VkImageMemoryBarrier right_after[2] = {
        ImageBarrier(guest_right, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT,
                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, right_layer),
        ImageBarrier(dst_right, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)};
    d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         kGuestStages | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                         2, right_after);
  }
  VkImageMemoryBarrier after[2] = {
      ImageBarrier(guest, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT,
                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL),
      ImageBarrier(dst, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)};
  d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       kGuestStages | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2,
                       after);
  if (depth && depth->src) AppswRecordDepthCopy(command, depth->src, depth->dst, depth->width, depth->height);
}

int GuestPrerecMode() {
  char text[PROP_VALUE_MAX] = {};
  if (__system_property_get("debug.gta4.guest_prerec", text) <= 0) return 0;  // default: old
  return std::strtol(text, nullptr, 10) == 1 ? 1 : 0;
}

// Ring mutex held; the slot was just chosen (none of its buffers is pending).
void ReleaseSlotPrerec(Slot& slot) {
  State& s = S();
  if (slot.prerec_pool) s.vk.DestroyCommandPool(s.device, slot.prerec_pool, nullptr);
  slot.prerec_pool = VK_NULL_HANDLE;
  slot.prerec.clear();
}

// Ring mutex held; the slot was just chosen. The pre-recorded buffer of this copy, recorded now
// when new. VK_NULL_HANDLE = use the old path for this copy.
VkCommandBuffer PrerecordedGuestCopy(Slot& slot, VkImage guest, VkImage guest_right,
                                     uint32_t right_layer, uint32_t width, uint32_t height,
                                     uint32_t* uses_out, const AppswCopyPlan& depth = AppswCopyPlan{},
                                     const XrwGuestWin* win = nullptr,  // XRW: nullptr = whole (XRW off)
                                     bool copy = false) {  // The kind is part of the key
  State& s = S();
  Device& d = s.vk;
  GuestWatch& w = W();
  *uses_out = 0;
  if (s.guest_prerec_failed) return VK_NULL_HANDLE;
  if (!w.installed.load(std::memory_order_acquire)) {
    QLOG(ANDROID_LOG_ERROR, "XR guest prerec: no vkDestroyImage watch (stereo hooks); old path");
    s.guest_prerec_failed = true;
    return VK_NULL_HANDLE;
  }
  // Watch the images first, then read the epoch: a destruction of either after this point bumps
  // the epoch before its handle can be reused, and a bump since the slot was recorded (any
  // watched image, the watch list is cleared then) drops the slot's whole set.
  uint64_t epoch = 0;
  {
    std::lock_guard<std::mutex> lock(w.mutex);
    for (VkImage image : {guest, guest_right, depth.src}) {  // (P2: the small depth target too)
      if (image && std::find(w.watched.begin(), w.watched.end(), image) == w.watched.end()) {
        w.watched.push_back(image);
      }
    }
    w.watched_count.store(uint32_t(w.watched.size()), std::memory_order_release);
    epoch = w.epoch;
  }
  if (slot.prerec_pool && slot.prerec_epoch != epoch) {
    ReleaseSlotPrerec(slot);
    ++s.guest_stale;
  }
  for (Slot::Prerec& p : slot.prerec) {
    if (p.guest == guest && p.guest_right == guest_right && p.right_layer == right_layer &&
        p.width == width && p.height == height && p.depth_src == depth.src && p.depth_dst == depth.dst &&
        p.xrw == XrwMakeKey(win) && p.copy == copy) {  // (XRW: off = {false} == {false}; N1: the kind)
      *uses_out = ++p.uses;
      return p.command;
    }
  }
  constexpr size_t kKeysPerSlot = 8;  // mailbox images x stereo variants; more = churn
  if (slot.prerec.size() >= kKeysPerSlot) {
    ReleaseSlotPrerec(slot);
    ++s.guest_rebuilds;
  }
  if (!slot.prerec_pool) {
    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.flags = 0;  // recorded once from the initial state: no per-buffer reset
    pool_info.queueFamilyIndex = s.family;
    if (d.CreateCommandPool(s.device, &pool_info, nullptr, &slot.prerec_pool) != VK_SUCCESS) {
      slot.prerec_pool = VK_NULL_HANDLE;
      QLOG(ANDROID_LOG_ERROR, "XR guest prerec: pool failed; old path");
      s.guest_prerec_failed = true;
      return VK_NULL_HANDLE;
    }
    slot.prerec_epoch = epoch;
  }
  Slot::Prerec entry;
  VkCommandBufferAllocateInfo command_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  command_info.commandPool = slot.prerec_pool;
  command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  command_info.commandBufferCount = 1;
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = 0;  // resubmitted; never pending twice (slot fence)
  if (d.AllocateCommandBuffers(s.device, &command_info, &entry.command) != VK_SUCCESS ||
      d.BeginCommandBuffer(entry.command, &begin) != VK_SUCCESS) {
    QLOG(ANDROID_LOG_ERROR, "XR guest prerec: allocate / begin failed; old path");
    ReleaseSlotPrerec(slot);  // frees the (invalid) buffer with its pool
    s.guest_prerec_failed = true;
    return VK_NULL_HANDLE;
  }
  RecordGuestCopy(entry.command, guest, guest_right, right_layer, width, height, slot.image,
                  slot.right, nullptr, &depth, win, copy);
  if (d.EndCommandBuffer(entry.command) != VK_SUCCESS) {
    QLOG(ANDROID_LOG_ERROR, "XR guest prerec: end failed; old path");
    ReleaseSlotPrerec(slot);
    s.guest_prerec_failed = true;
    return VK_NULL_HANDLE;
  }
  entry.guest = guest;
  entry.guest_right = guest_right;
  entry.right_layer = right_layer;
  entry.width = width;
  entry.height = height;
  entry.depth_src = depth.src;
  entry.depth_dst = depth.dst;
  entry.xrw = XrwMakeKey(win);
  entry.copy = copy;
  slot.prerec.push_back(entry);
  ++s.guest_records;
  ++s.guest_records_total;
  return entry.command;
}

// ---- guest_check: <files>/guest_check_request (needs debug.gta4.guest_check 1 at launch) ----
// The copy of the current mode is followed, in the same submit, by a freshly recorded reference
// blit (RecordGuestCopy, the old path's commands) of the same guest image(s) into two scratch
// images, and a readback of the ring slot and of the references. Compared when the slot's fence
// has signalled: every mode must give ring == reference byte for byte.
// R10-post / N1: the check objects (check_image, check_buffer) are held by a pending oracle sample or by the chunked
// compare of an N1 sample (the readback must not be overwritten before it is compared).
bool CheckObjectsHeld() {
  const State& s = S();
  return s.post.pending || s.n1_eval.active;
}
bool GuestCheckRequested() {
  const State& s = S();
  if (!s.guest_check_launch || s.files_dir.empty() || s.check_slot >= 0) return false;
  if (CheckObjectsHeld()) return false;  // The oracle holds the check objects (N1: or its compare)
  struct stat info;
  return stat((s.files_dir + "/guest_check_request").c_str(), &info) == 0;
}

// Ring mutex held. Lazily creates the check objects; false = unavailable.
bool EnsureGuestCheck() {
  State& s = S();
  Device& d = s.vk;
  if (s.check_command) return true;
  bool ok = true;
  VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  image_info.imageType = VK_IMAGE_TYPE_2D;
  image_info.format = VK_FORMAT_R8G8B8A8_UNORM;  // = the ring images
  image_info.extent = {s.width, s.height, 1};
  image_info.mipLevels = 1;
  image_info.arrayLayers = 1;
  image_info.samples = VK_SAMPLE_COUNT_1_BIT;
  image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
  image_info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  for (int eye = 0; eye < 2 && ok; ++eye) {
    ok = d.CreateImage(s.device, &image_info, nullptr, &s.check_image[eye]) == VK_SUCCESS;
    if (!ok) break;
    VkMemoryRequirements requirements;
    d.GetImageMemoryRequirements(s.device, s.check_image[eye], &requirements);
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex =
        FindMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok = allocate.memoryTypeIndex != UINT32_MAX &&
         d.AllocateMemory(s.device, &allocate, nullptr, &s.check_image_memory[eye]) ==
             VK_SUCCESS &&
         d.BindImageMemory(s.device, s.check_image[eye], s.check_image_memory[eye], 0) ==
             VK_SUCCESS;
  }
  if (ok) {
    VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer_info.size = VkDeviceSize(s.width) * s.height * 4 * 4;
    buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    ok = d.CreateBuffer(s.device, &buffer_info, nullptr, &s.check_buffer) == VK_SUCCESS;
  }
  if (ok) {
    VkMemoryRequirements requirements;
    d.GetBufferMemoryRequirements(s.device, s.check_buffer, &requirements);
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex =
        FindMemoryType(requirements.memoryTypeBits,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    ok = allocate.memoryTypeIndex != UINT32_MAX &&
         d.AllocateMemory(s.device, &allocate, nullptr, &s.check_memory) == VK_SUCCESS &&
         d.BindBufferMemory(s.device, s.check_buffer, s.check_memory, 0) == VK_SUCCESS &&
         d.MapMemory(s.device, s.check_memory, 0, VK_WHOLE_SIZE, 0, &s.check_mapped) ==
             VK_SUCCESS;
  }
  if (ok) {
    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex = s.family;
    ok = d.CreateCommandPool(s.device, &pool_info, nullptr, &s.check_pool) == VK_SUCCESS;
  }
  if (ok) {
    VkCommandBufferAllocateInfo command_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    command_info.commandPool = s.check_pool;
    command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_info.commandBufferCount = 1;
    ok = d.AllocateCommandBuffers(s.device, &command_info, &s.check_command) == VK_SUCCESS;
  }
  if (!ok) {
    // Nothing of these was ever submitted.
    if (s.check_pool) d.DestroyCommandPool(s.device, s.check_pool, nullptr);
    for (int eye = 0; eye < 2; ++eye) {
      if (s.check_image[eye]) d.DestroyImage(s.device, s.check_image[eye], nullptr);
      if (s.check_image_memory[eye]) d.FreeMemory(s.device, s.check_image_memory[eye], nullptr);
      s.check_image[eye] = VK_NULL_HANDLE;
      s.check_image_memory[eye] = VK_NULL_HANDLE;
    }
    if (s.check_buffer) d.DestroyBuffer(s.device, s.check_buffer, nullptr);
    if (s.check_memory) d.FreeMemory(s.device, s.check_memory, nullptr);
    s.check_pool = VK_NULL_HANDLE;
    s.check_command = VK_NULL_HANDLE;
    s.check_buffer = VK_NULL_HANDLE;
    s.check_memory = VK_NULL_HANDLE;
    s.check_mapped = nullptr;
    QLOG(ANDROID_LOG_ERROR, "XR guest check unavailable");
    std::remove((s.files_dir + "/guest_check_request").c_str());
  }
  return ok;
}

// Ring mutex held; `slot` was just chosen and its fence reset. Records the check buffer that the
// caller submits right after the copy (same vkQueueSubmit, same fence).
VkCommandBuffer RecordGuestCheck(int index, VkImage guest, VkImage guest_right,
                                 uint32_t right_layer, uint32_t width, uint32_t height, int mode,
                                 uint32_t uses) {
  State& s = S();
  Device& d = s.vk;
  Slot& slot = s.slots[index];
  const VkCommandBuffer command = s.check_command;
  d.ResetCommandBuffer(command, 0);
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  d.BeginCommandBuffer(command, &begin);
  RecordGuestCopy(command, guest, guest_right, right_layer, width, height, s.check_image[0],
                  s.check_image[1]);
  // Ring images and references are TRANSFER_SRC_OPTIMAL now (their final barriers).
  VkMemoryBarrier written{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  written.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  written.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                       1, &written, 0, nullptr, 0, nullptr);
  const VkDeviceSize image_size = VkDeviceSize(s.width) * s.height * 4;
  const bool right = guest_right != VK_NULL_HANDLE;
  const VkImage sources[4] = {slot.image, right ? slot.right : VK_NULL_HANDLE, s.check_image[0],
                              right ? s.check_image[1] : VK_NULL_HANDLE};
  for (int i = 0; i < 4; ++i) {
    if (!sources[i]) continue;
    VkBufferImageCopy readback{};
    readback.bufferOffset = image_size * VkDeviceSize(i);
    readback.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    readback.imageExtent = {s.width, s.height, 1};
    d.CmdCopyImageToBuffer(command, sources[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           s.check_buffer, 1, &readback);
  }
  VkMemoryBarrier to_host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                       &to_host, 0, nullptr, 0, nullptr);
  if (d.EndCommandBuffer(command) != VK_SUCCESS) return VK_NULL_HANDLE;
  s.check_slot = index;
  s.check_right = right;
  s.check_mode = mode;
  s.check_uses = uses;
  return command;
}

void WriteGuestPpm(const std::string& path, const uint8_t* rgba, uint32_t width, uint32_t height) {
  FILE* file = std::fopen(path.c_str(), "wb");
  if (!file) return;
  std::fprintf(file, "P6\n%u %u\n255\n", width, height);
  std::vector<uint8_t> row(size_t(width) * 3);
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* source = rgba + size_t(y) * width * 4;
    for (uint32_t x = 0; x < width; ++x) {
      row[x * 3 + 0] = source[x * 4 + 0];
      row[x * 3 + 1] = source[x * 4 + 1];
      row[x * 3 + 2] = source[x * 4 + 2];
    }
    std::fwrite(row.data(), 1, row.size(), file);
  }
  std::fclose(file);
}

// Ring mutex held. Evaluates a pending check once its slot's fence signalled (the readback is in
// the check buffer); a failed submit cancelled it (EndGuestCopy).
void FinishGuestCheck() {
  State& s = S();
  if (s.check_slot < 0) return;
  Slot& slot = s.slots[s.check_slot];
  if (!slot.fence_pending || s.vk.GetFenceStatus(s.device, slot.fence) != VK_SUCCESS) return;
  s.check_slot = -1;
  ++s.check_count;
  ++s.guest_checks;
  const size_t image_size = size_t(s.width) * s.height * 4;
  const auto* bytes = static_cast<const uint8_t*>(s.check_mapped);
  size_t differ[2] = {0, 0};
  // XRW: a windowed XR-1 copy is judged inside its check rect (need + guard; outside: older frames).
  const bool xrw = XW().mode.load(std::memory_order_relaxed) != 0 && XW().check_win;
  size_t xrw_outside[2] = {0, 0};
  for (int eye = 0; eye < (s.check_right ? 2 : 1); ++eye) {
    const uint8_t* ring = bytes + image_size * eye;
    const uint8_t* reference = bytes + image_size * (2 + eye);
    if (xrw) [[unlikely]] {
      const XrwDiff dd = XrwCompare(ring, reference, s.width, s.height, XW().check_rect[eye]);
      differ[eye] = dd.in_rect;
      xrw_outside[eye] = dd.outside;
      continue;
    }
    if (std::memcmp(ring, reference, image_size) != 0) {
      for (size_t i = 0; i < image_size; ++i) differ[eye] += ring[i] != reference[i];
    }
  }
  if (xrw) [[unlikely]] {
    char l[64], r[64];
    XrwFormatRect(l, sizeof(l), XW().check_rect[0]);
    XrwFormatRect(r, sizeof(r), XW().check_rect[1]);
    ++XW().checks;
    QLOG(ANDROID_LOG_WARN,
         "XR guest check %u xrw: judged in rect L %s R %s (neg %d): in-rect differ L %zu R %zu, outside (not judged) "
         "L %zu R %zu",
         s.check_count, l, r, XW().neg.load(std::memory_order_relaxed), differ[0], differ[1], xrw_outside[0],
         xrw_outside[1]);
    XW().check_win = false;
  }
  QLOG(ANDROID_LOG_WARN,
       "XR guest check %u mode %d (buffer uses %u%s) %ux%u stereo %d: left %s (%zu bytes "
       "differ), right %s (%zu bytes differ) -> %s",
       s.check_count, s.check_mode, s.check_uses,
       s.check_mode == 1 ? (s.check_uses ? ", resubmitted" : ", fresh record") : "", s.width,
       s.height, int(s.check_right),
       differ[0] ? "DIFFERS" : "equal", differ[0],
       s.check_right ? (differ[1] ? "DIFFERS" : "equal") : "none", differ[1],
       differ[0] || differ[1] ? "FAIL" : "PASS");
  const std::string base = s.files_dir + "/guest_check_" + std::to_string(s.check_count) + "_m" +
                           std::to_string(s.check_mode);
  WriteGuestPpm(base + "_ring_left.ppm", bytes, s.width, s.height);
  WriteGuestPpm(base + "_ref_left.ppm", bytes + image_size * 2, s.width, s.height);
  if (s.check_right) {
    WriteGuestPpm(base + "_ring_right.ppm", bytes + image_size, s.width, s.height);
    WriteGuestPpm(base + "_ref_right.ppm", bytes + image_size * 3, s.width, s.height);
  }
  std::remove((s.files_dir + "/guest_check_request").c_str());
}

// ------------------------------------ the same-frame oracle --
// nd_post_plan_logic.h (items o1 / o2 / o3, negative controls). A sample reuses the guest_check
// objects (check_command, check_image[2], check_buffer: ring left, ring right, reference left,
// reference right) and never runs while a guest_check is pending (and the other way round). Its
// slots are pinned while it is pending (NdPostChooseSlot): a later copy into a slot being read
// back would race the readback (the copy's first barrier does not wait for TRANSFER work of
// earlier submits), and an o1 / o3 fence must not be reset before it is read.

// Ring mutex held. The fence of o2 samples (a submit of their own); false = unavailable.
bool EnsurePostFence() {
  State& s = S();
  if (s.post_fence) return true;
  VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  if (s.vk.CreateFence(s.device, &fence_info, nullptr, &s.post_fence) != VK_SUCCESS) {
    s.post_fence = VK_NULL_HANDLE;
    return false;
  }
  return true;
}

// Ring mutex held; the check objects exist and are idle. Records s.check_command: a fresh reference
// blit of `guest` (+ `guest_right`) into check_image with the copy's own commands (RecordGuestCopy;
// neg 1: the x range shifted by one texel), then the readback of ring slot `read_slot` (left, and
// right when both the guest and the slot have one) and of the references into check_buffer.
VkCommandBuffer RecordPostCheck(int read_slot, VkImage guest, VkImage guest_right,
                                uint32_t right_layer, uint32_t width, uint32_t height,
                                uint32_t neg, uint32_t* eyes_out) {
  State& s = S();
  Device& d = s.vk;
  if (read_slot < 0 || read_slot >= kSlots) return VK_NULL_HANDLE;  // G3 (kG3PostSlot is no slot)
  const Slot& slot = s.slots[read_slot];
  const VkCommandBuffer command = s.check_command;
  if (d.ResetCommandBuffer(command, 0) != VK_SUCCESS) return VK_NULL_HANDLE;
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (d.BeginCommandBuffer(command, &begin) != VK_SUCCESS) return VK_NULL_HANDLE;
  const NdPostBlitRegion region = NdPostReferenceRegion(width, s.width, neg);
  RecordGuestCopy(command, guest, guest_right, right_layer, width, height, s.check_image[0],
                  s.check_image[1], &region);
  // The references (their final barrier) and the ring slot (its copy's final barrier, in this or an
  // earlier submit on the same queue) are TRANSFER_SRC_OPTIMAL; the global barrier makes every
  // earlier transfer write (submission order) visible to the readback.
  VkMemoryBarrier written{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  written.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  written.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                       1, &written, 0, nullptr, 0, nullptr);
  const VkDeviceSize image_size = VkDeviceSize(s.width) * s.height * 4;
  const bool right = guest_right != VK_NULL_HANDLE && slot.has_right;
  const VkImage sources[4] = {slot.image, right ? slot.right : VK_NULL_HANDLE, s.check_image[0],
                              right ? s.check_image[1] : VK_NULL_HANDLE};
  for (int i = 0; i < 4; ++i) {
    if (!sources[i]) continue;
    VkBufferImageCopy readback{};
    readback.bufferOffset = image_size * VkDeviceSize(i);
    readback.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    readback.imageExtent = {s.width, s.height, 1};
    d.CmdCopyImageToBuffer(command, sources[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           s.check_buffer, 1, &readback);
  }
  VkMemoryBarrier to_host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                       &to_host, 0, nullptr, 0, nullptr);
  if (d.EndCommandBuffer(command) != VK_SUCCESS) return VK_NULL_HANDLE;
  *eyes_out = right ? 2 : 1;
  return command;
}

// O-S0: RecordPostCheck with the check images written from `check_src` (the oracle: 885 blitted, the old path; a
// control: E copied, c1 shifted) and the ring slot `read_slot` (the oracle: E copied; a control: 885 blitted) read back
// next to them. Ring mutex held; the check objects idle.
constexpr uint32_t kN1PostItem = 10;
VkCommandBuffer RecordN1Check(int read_slot, VkImage check_src, VkImage check_right, uint32_t right_layer,
                              uint32_t width, uint32_t height, bool check_copy, int32_t shift, uint32_t* eyes_out) {
  State& s = S();
  Device& d = s.vk;
  if (read_slot < 0 || read_slot >= kSlots || !check_src) return VK_NULL_HANDLE;
  const Slot& slot = s.slots[read_slot];
  const VkCommandBuffer command = s.check_command;
  if (d.ResetCommandBuffer(command, 0) != VK_SUCCESS) return VK_NULL_HANDLE;
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (d.BeginCommandBuffer(command, &begin) != VK_SUCCESS) return VK_NULL_HANDLE;
  RecordGuestCopy(command, check_src, check_right, right_layer, width, height, s.check_image[0], s.check_image[1],
                  nullptr, nullptr, nullptr, check_copy, shift);
  VkMemoryBarrier written{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  written.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  written.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &written, 0,
                       nullptr, 0, nullptr);
  const VkDeviceSize image_size = VkDeviceSize(s.width) * s.height * 4;
  const bool right = check_right != VK_NULL_HANDLE && slot.has_right;
  const VkImage sources[4] = {slot.image, right ? slot.right : VK_NULL_HANDLE, s.check_image[0],
                              right ? s.check_image[1] : VK_NULL_HANDLE};
  for (int i = 0; i < 4; ++i) {
    if (!sources[i]) continue;
    VkBufferImageCopy readback{};
    readback.bufferOffset = image_size * VkDeviceSize(i);
    readback.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    readback.imageExtent = {s.width, s.height, 1};
    d.CmdCopyImageToBuffer(command, sources[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.check_buffer, 1, &readback);
  }
  VkMemoryBarrier to_host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0,
                       nullptr, 0, nullptr);
  if (d.EndCommandBuffer(command) != VK_SUCCESS) return VK_NULL_HANDLE;
  *eyes_out = right ? 2 : 1;
  return command;
}

// The O-S0 model (the gate's expected |d| = 1 share per band): debug.gta4.n1_rules bits 1 fp16 store RTZ, 2 blit RTZ,
// 4 UNORM store RTZ; unset / empty = quest_n1::kN1DefaultRules (1: T7's fp16 store truncates - measured by O-S0
// the fmt8 probe adds bits 2 / 4), per module variant (plain / S0x / S0t). Computed once per (variant, rules).
uint32_t N1Rules() {
  char text[PROP_VALUE_MAX] = {};
  return __system_property_get("debug.gta4.n1_rules", text) > 0 ? uint32_t(std::strtoul(text, nullptr, 0)) & 7u
                                                               : quest_n1::kN1DefaultRules;
}
const quest_n1::N1TailModel& N1Model(uint32_t variant, uint32_t rules) {
  static quest_n1::N1TailModel models[quest_n1::kN1VarCount][8];
  static bool done[quest_n1::kN1VarCount][8] = {};
  variant = std::min<uint32_t>(variant, quest_n1::kN1VarCount - 1u);
  rules &= 7u;
  if (!done[variant][rules]) {
    models[variant][rules] = quest_n1::N1ModelS0(quest_n1::N1RulesFromBits(rules), variant, 32);
    done[variant][rules] = true;
  }
  return models[variant][rules];
}

// Ring mutex held: one eye of an N1 sample compared (N1CheckEval): the oracle verdict (N1JudgeS0) or the control
// verdict (N1JudgeControl), tallied; one log line per eye with the compared rect. The line also carries the model's
// rules, the direction of the one-code diffs (up = tested > reference: under T7's truncating fp16 store every oracle
// diff is E = 885 + 1), the band sizes and the histogram-weighted model share the gate used (exp=); model= is the
// uniform-k band share. why= the FAIL reason (max / exact / down / share, `-` on PASS), down= the one-code diffs
// going down; up=- when there is no one-code diff (an exact S0t sample), not 0.000.
void JudgeN1Eye(const State::PostCheck& p, const quest_n1::N1EyeResult& r) {
  const State& s = S();
  const uint8_t kind = quest_n1::N1SampleKind(p.n1_sample);
  const uint32_t variant = quest_n1::N1SampleVariant(p.n1_sample);
  const uint32_t rules = N1Rules();
  const quest_n1::N1TailModel& model = N1Model(variant, rules);
  const quest_n1::N1DiffStats& st = r.st;
  const char* verdict = "?";
  const quest_n1::N1Judgement j = quest_n1::N1JudgeS0Detail(st, model);
  {
    std::lock_guard<std::mutex> tally_lock(g_n1_tally_mutex);
    if (kind == 1) {
      const quest_n1::N1Verdict v = j.v;
      ++g_n1_tally[quest_n1::kXwVerdict + v];
      if (j.why != quest_n1::kFwNone) ++g_n1_tally[quest_n1::kXwWhy + j.why - 1u];
      g_n1_tally[quest_n1::kXwRules] = uint64_t(rules) + 1u;
      g_n1_tally[quest_n1::kXwD1] += st.d1;
      g_n1_tally[quest_n1::kXwN] += st.n;
      g_n1_tally[quest_n1::kXwUp] += st.up;
      g_n1_tally[quest_n1::kXwMax] = std::max<uint64_t>(g_n1_tally[quest_n1::kXwMax], st.max_d);
      verdict = quest_n1::kN1VerdictNames[v];
    } else if (kind >= 2 && kind <= 1u + (quest_n1::kCtlCount - 1u)) {
      const quest_n1::N1Control c = quest_n1::N1Control(kind - 1);
      const quest_n1::N1ControlVerdict cv = quest_n1::N1JudgeControl(c, st, model, r.shift_max);
      ++g_n1_tally[quest_n1::kXwCtl + 3u * (uint32_t(c) - 1u) + cv];
      verdict = quest_n1::kN1ControlVerdictNames[cv];
    }
  }
  char up_text[16] = "-";
  if (st.d1) std::snprintf(up_text, sizeof(up_text), "%.3f", st.up_share());
  QLOG(ANDROID_LOG_WARN,
       "n1-os0 kind=%u variant=%s rules=%u eye=%c publication=%llu slot=%d %ux%u rect=%u,0-%u,%u n=%llu d1=%llu "
       "dgt1=%llu max=%u up=%s down=%llu share=%.4f/%.4f/%.4f/%.4f exp=%.4f/%.4f/%.4f/%.4f bn=%llu/%llu/%llu/%llu "
       "model=%.4f/%.4f/%.4f/%.4f why=%s verdict=%s",
       kind, quest_n1::kN1VariantNames[std::min<uint32_t>(variant, quest_n1::kN1VarCount - 1u)], rules,
       r.eye ? 'R' : 'L', (unsigned long long)p.publication, p.read_slot, s.width, s.height, r.x0, s.width, s.height,
       (unsigned long long)st.n, (unsigned long long)st.d1, (unsigned long long)st.dgt1, st.max_d, up_text,
       (unsigned long long)st.down(),
       st.share(0), st.share(1), st.share(2), st.share(3), quest_n1::N1ExpectedShare(st, model, 0),
       quest_n1::N1ExpectedShare(st, model, 1), quest_n1::N1ExpectedShare(st, model, 2),
       quest_n1::N1ExpectedShare(st, model, 3), (unsigned long long)st.band_n[0], (unsigned long long)st.band_n[1],
       (unsigned long long)st.band_n[2], (unsigned long long)st.band_n[3], model.share[0], model.share[1],
       model.share[2], model.share[3], quest_n1::kN1FailWhyNames[j.why], verdict);
}

// Ring mutex held (BeginGuestCopy, after FinishPostCheck): the next chunk of the N1 sample's compare (~4 MB of rows:
// a whole sample takes ~2 x 5 calls at the Quest ring extent); the check buffer stays held until the last eye.
void StepN1Check() {
  State& s = S();
  if (!s.n1_eval.active) [[likely]]
    return;
  constexpr uint64_t kN1ChunkBytes = 4ull << 20;
  const size_t image_size = size_t(s.width) * s.height * 4;
  quest_n1::N1EyeResult done;
  if (s.n1_eval.Step(static_cast<const uint8_t*>(s.check_mapped), image_size, kN1ChunkBytes, done))
    JudgeN1Eye(s.n1_eval_post, done);
}

// Ring mutex held: an N1 sample whose fence signalled starts its chunked compare (the first chunk now).
void FinishN1Check(const State::PostCheck& p) {
  State& s = S();
  if (!s.check_mapped || !s.width || !s.height) return;
  s.n1_eval_post = p;
  s.n1_eval.Begin(quest_n1::N1SampleKind(p.n1_sample), p.eyes, s.width, s.height);
  StepN1Check();
}

// Ring mutex held. Evaluates the pending sample once its fence signalled (the readback is in the
// check buffer); one log line per eye read, both with the sample's verdict (NdPostJudge).
void FinishPostCheck() {
  State& s = S();
  State::PostCheck& p = s.post;
  if (!p.pending) return;
  const VkFence fence = p.own_fence ? s.post_fence
                                    : (p.fence_slot >= 0 ? s.slots[p.fence_slot].fence
                                                         : VK_NULL_HANDLE);
  if (!fence || s.vk.GetFenceStatus(s.device, fence) != VK_SUCCESS) return;
  p.pending = false;
  if (p.own_fence) AtomicMaxU64(s.copy_done_ticket, p.ticket);  // Atomic max (4.3 step 5)
  ++s.post_samples;
  const size_t image_size = size_t(s.width) * s.height * 4;
  const auto* bytes = static_cast<const uint8_t*>(s.check_mapped);
  if (p.item == kN1PostItem) [[unlikely]] {  // O-S0 (compared in chunks: StepN1Check)
    FinishN1Check(p);
    return;
  }
  size_t diff[2] = {0, 0};
  for (uint32_t eye = 0; eye < p.eyes && eye < 2; ++eye) {
    const uint8_t* ring = bytes + image_size * eye;
    const uint8_t* reference = bytes + image_size * (2 + eye);
    if (std::memcmp(ring, reference, image_size) != 0) {
      diff[eye] = NdPostCountDiff(ring, reference, image_size);
    }
  }
  const NdPostVerdict verdict = NdPostJudge(p.neg, diff[0], diff[1], p.eyes);
  ++s.post_verdicts[verdict];
  for (uint32_t eye = 0; eye < p.eyes && eye < 2; ++eye) {
    QLOG(ANDROID_LOG_WARN,
         "nd-post-oracle item=o%u neg=%u eye=%c n=%u publication=%llu slot=%d read_slot=%d "
         "serial=%llu %ux%u diff=%zu bytes=%zu verdict=%s",
         p.item, p.neg, eye ? 'R' : 'L', s.post_samples, (unsigned long long)p.publication,
         p.fence_slot, p.read_slot, (unsigned long long)p.read_serial, s.width, s.height,
         diff[eye], image_size, NdPostVerdictName(verdict));
  }
}

#include "xr_ts.inc"  // XR-1 / XR-2 GPU timestamps (gta4_quest_xr_ts)
#include "xr_g3.inc"  // Ring = XR swapchain (debug.gta4.xr_g3 2)
#include "xr_dtrace_dev.inc"  // Recorder GPU times, clocks, injection timeline, dumps (xr_dtrace 1)
#include "xr_dl.inc"  // xr1_tl, the XR-1 signal + serial order (debug.gta4.xr_latch_submit; unset: nothing)
// D2 "xr-hgate" Stage A + B:
// the host gate's device part. Included by quest_xr.cpp inside namespace quest_xr { namespace { right after xr_dl.inc
// (it uses D0's DtD() / DtRecFindLocked / DtPair and D1's DlD().timeline_feature). Logic: xr_hgate_logic.h; the XR
// thread's
// hooks: xr_hgate_presenter.inc; the recorder's registration: xr_dtrace_exports.inc (DtRecFrameBegin, DtWrapDevice).
//
// debug.gta4.xr_hgate unset / empty: g_hg_on stays false (HgReadLaunch, CreateVulkanDevice); nothing is installed, the
// SDK's vkQueueSubmit slot is untouched, no thread, no semaphore, no line; every hook is one acquire load.
//
// Stage B (modes 2 / 3 / 4): the tape cuts the recorder frame into chunks (quest/stereo/hg_split.inc, HgTapeConfig once
// the queues resolve; a Stage A mode at the launch leaves the tape unlatched: modes 0 / 1 are Stage A's exactly); the hook
// takes L's chunk list (quest_stereo::HgTakeChunks) and gates K batches; a cut frame it cannot gate (not armed, tripped,
// disarmed, hot unset, early, refused queues, foreign) is still submitted with its chunks (HgSubmitPlain). Mode 3
// submits the K batches without semaphores. The trickle (depth) and the lead are quest_hg::Decide's rules 2 / 4.
// Set (0 sham / 1 Stage A / 2..4 Stage B): at the SDK's device creation (DtWrapDevice) the vkQueueSubmit
// slot gets HgQueueSubmitHook as the INNERMOST wrapper (D0's, when xr_dtrace 1, goes around it and still sees the
// original submit), three timeline semaphores are made (gate_tl: host-signalled releases; prog_tl: signalled by every
// gated batch = its g; kick_tl: the hook wakes the pump out of its vkWaitSemaphores) and the pump GtaVkGate starts.
//  * HgQueueSubmitHook (any thread that submits through the SDK table, the caller's queue lock held): passes everything
//    through but a recorder frame (the last command buffer of the submit is a frame DtRecFrameBegin registered: the
//    last 4 handles) on the recorder queue. That submit is rebuilt by quest_hg::BuildBatches (Stage A: K = 1, B1 =
//    {pre?, L}; the builder already takes Stage B's chunk list) with wait gate_tl >= g at ALL_COMMANDS and signal
//    prog_tl = g, submitted with the caller's fence in ONE vkQueueSubmit (W1 / the fence contract unchanged), then the
//    gate is pushed under the leaf mutex and the head decided inline (an idle / far / sham release is signalled right
//    there, no thread hop). It never waits.
//  * The pump (normal priority; its own leaf mutex HgDev::m, nothing taken under it): vkWaitSemaphores(prog_tl >= the
//    oldest released unseen OR kick_tl >= next, timeout = poll_us while an XR hold is on, else the hold's deadline / the
//    watchdog), the seen ends (the duration EMA, kEvHgChunk), the release rules (quest_hg::Decide), the watchdog (rule
//    6: TRIPPED = everything signalled, sticky pass-through), the valve (rule 7), the 1 Hz prop re-read (a mode change
//    flushes), the 5 s "XR hgate:" line. It only calls vkWaitSemaphores / vkGetSemaphoreCounterValue / vkSignalSemaphore.
//  * J2 (hot, unset = today's decisions byte for byte): the waiter GtaVkGateW (debug.gta4.xr_hgate_wait 1, P1: 200 ms
//    prog_tl waits only, stamps the seen ends with its wake time and wakes the pump, which then waits in its cv only;
//    any wait error but device lost turns it off for the device, never a trip), the Q trickle
//    (debug.gta4.xr_hgate_q_us, P2: quest_hg::Decide rule 2', latched per frame at its push), the 5 s suffix "wait /
//    q_us / bubble-gpu", and debug.gta4.xr_hgate_b2 (0x1 the tape's B2 diagnostics, passed with HgTapeConfig; the J3
//    bits refused).
//  * The XR thread (xr_hgate_presenter.inc): stores + notify only (never the leaf mutex, a queue lock or the tape).
//  * Refusals (one "XR hgate refused: <why>" line, then as unset): at launch (bad value, modes 2..4, xr_g3 != 0,
//    xr_dt_inject bit 1), at the wrap (not the XR device, no timelineSemaphore, missing functions, semaphore create), at
//    the first recorder frame submit once XR-1's queue is known (recorder queue != XR-1 queue: the image-access timeline
//    is active; the XR queue == the recorder queue). Before XR-1's queue is known frames pass through (counted early).
//  * Teardown (quest_xr::BeforeDestroyDevice): HgDisarm before the device idle wait (every reserved gate signalled, the
//    pump joined; later submits pass through), HgDeviceDestroyed after it (the semaphores destroyed). No vulkan_device.cpp
//    edit: the wrapper stays in the table of a device that is going away.
// Lock order: the caller's queue mutex -> DtDev::m (the D0 token lookup, released) -> HgDev::m (inside the hook only).

constexpr uint32_t kHgPending = 64;  // pending (unsignalled) batches; the watchdog trips long before (50 ms)
static_assert(quest_hg::kAllCommandsStage == uint32_t(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT), "ALL_COMMANDS");

// CXQL: schedule a single uncut recorder on the existing HG timeline. Neither
// the XR thread nor the application's queue-submit thread waits in this code.
namespace cxql {
using namespace quest_hg;
constexpr int64_t kPair = 27777778;
constexpr int64_t kOpenAt = kPair - 8000000;
constexpr int64_t kEndAt = kPair + 3000000;
constexpr int64_t kLimit = 12000000;
constexpr int64_t kFast = 24250000;
inline bool Requested(const char* v) {
  return v && v[0] == '1' && v[1] == '\0';
}
// V21. Owned by the XR thread. Publish one immutable estimate on a completed
// epoch. No new wait, no early release of an existing hold, no change to the
// pose, slot test, image wait, K, valve, or the V18 12 ms deadline.
constexpr int64_t kAdmissionNs = 10000000;
constexpr uint64_t kEpochLimit = (uint64_t(1) << 48);
struct DecisionHistory {
  int64_t previous_wake = 0, previous_cost = 0, delta[3] = {};
  uint64_t previous_epoch = 0;
  unsigned intervals = 0;
  uint64_t Complete(uint64_t epoch, int64_t wake, int64_t now, bool active) {
    if (!active || !epoch || epoch >= kEpochLimit || wake <= 0 || now <= wake ||
        now - wake >= 80000000) {
      *this = {};
      return 0;
    }
    if (!previous_epoch || epoch != previous_epoch + 1 || wake <= previous_wake ||
        wake - previous_wake >= 80000000) {
      *this = {};
    }
    const int64_t cost = now - wake;
    const int64_t bound = std::max(previous_cost, cost);
    if (previous_wake) {
      delta[2] = delta[1];
      delta[1] = delta[0];
      delta[0] = wake - previous_wake;
      if (intervals < 3) ++intervals;
    }
    previous_cost = cost;
    previous_epoch = epoch;
    previous_wake = wake;
    if (intervals < 3) return 0;
    const int64_t jitter = (std::max({delta[0],delta[1],delta[2]}) -
                            std::min({delta[0],delta[1],delta[2]}) + 1) / 2;
    // Saturating, rounded up. The low 16 bits are microseconds.
    const int64_t reserve_us = std::min<int64_t>(65535, (bound + jitter + 999) / 1000);
    return (epoch << 16) | uint64_t(reserve_us);
  }
};
enum class Permit { Admit, Missing, Risk };
inline Permit CheckBudget(uint64_t snapshot, uint64_t epoch, bool pending,
                          int64_t age, int64_t push_age) {
  if (push_age < 0 || push_age >= kAdmissionNs || age < 0) return Permit::Risk;
  // When awake with this frame pending, the XR decision is already in progress.
  // Only predictions of a future wake are screened. Ordinary V18 guards still apply.
  if (pending) return Permit::Admit;
  if (!snapshot || !epoch || (snapshot >> 16) != epoch || !(snapshot & 65535u))
    return Permit::Missing;
  const int64_t reserve_ns = int64_t(snapshot & 65535u) * 1000;
  const int64_t until_wake = std::max<int64_t>(0, kPair - age);
  return push_age + until_wake + reserve_ns > kAdmissionNs ? Permit::Risk : Permit::Admit;
}
struct Window {
  unsigned total=0, on=0, active=0, mixed=0, shape=0, stale=0, warm=0, slow=0, valve=0, far=0;
  unsigned start=0, pending=0, finish=0, copied=0, skipped=0, capped=0, abort=0, max_us=0;
  unsigned candidate=0, admission=0, decline=0, missing=0, risk=0, would_decline=0;
  unsigned clock_try=0, clock_fix=0, clock_keep=0;
  int64_t total_ns=0;
};
struct State {
  bool want=false;             // HgDev::m
  bool changed=false, guarded=false;
  uint32_t samples=0;
  Window w{};
  void SetGuard(bool enabled) {
    changed |= enabled!=guarded;
    guarded=enabled;
  }
  void Set(bool enabled) {
    changed |= enabled!=want;
    want=enabled;
  }
  Window Take() {
    Window r=w;
    r.mixed=unsigned(changed);
    w={};
    changed=false;
    return r;
  }
};
// V18: only an existing hold can be affected. The pump's time sample may
// precede the just-read XR wake by a few microseconds. Refresh the monotonic
// clock once in this narrow interval. Keep all original Step guards, epochs,
// push time and deadline. An inconsistent second sample still fails closed.
template <typename Clock>
inline bool RefreshHeldClock(State& st, int mode, const Head& h, const quest_hg::XrView& x,
                             int64_t& now, Clock read_now) {
  if (mode != kModeSham || !st.want || !h.xr_hold || now <= 0 ||
      x.wake_ns <= now || x.wake_ns - now > 100000)
    return false;
  ++st.w.clock_try;
  const int64_t fresh = read_now();
  if (fresh < x.wake_ns) return false;
  now = fresh;
  ++st.w.clock_fix;
  return true;
}

// h.xr_hold, h.hold_ns and both recorded epochs belong only to this head.
// An in-progress hold never changes its deadline. Any failed guard opens it.
inline Decision Step(State& st, uint64_t allowed_epoch, const DecideIn& in,
                     Head& h, const quest_hg::XrView& x, const Pred& p, uint64_t snapshot=0) {
  if (in.mode!=kModeSham) return Decide(in,h,x,p);
  auto& w=st.w;
  const bool held=h.xr_hold;
  if (!held) {
    ++w.total;
    if (st.want) ++w.on;
  }
  auto release=[&](int reason) {
    Decision d;
    d.release=true;
    d.reason=reason;
    if (held) {
      ++w.finish;
      if (reason==kRXr2) ++w.copied;
      else if (reason==kRNocopy) ++w.skipped;
      else if (reason==kRCap) ++w.capped;
      else ++w.abort;
      const int64_t ns=std::max<int64_t>(0,in.now-h.hold_ns);
      w.total_ns+=ns;
      w.max_us=std::max(w.max_us,unsigned(ns/1000));
    }
    return d;
  };
  if (!st.want) return release(kRSham);
  if (h.K!=1 || h.k!=1 || !h.g || !h.push_ns || in.depth || in.now<h.push_ns) {
    ++w.shape;
    return release(kRSham);
  }
  if (!in.xr_gate_open) {
    ++w.valve;
    return release(kRValve);
  }
  const int64_t age=in.now-x.wake_ns;
  const bool active=allowed_epoch && (allowed_epoch==x.wake_epoch ||
      (held && allowed_epoch+1==x.wake_epoch));
  if (!active || !x.wake_ns || x.done_epoch>x.wake_epoch || age<0 || age>=40000000) {
    ++w.stale;
    return release(kRStale);
  }
  const int64_t deadline=h.push_ns+kLimit;
  if (in.now>=deadline) return release(held ? kRCap : kRSham);
  if (held && x.done_epoch>h.done0)
    return release(x.xr2_epoch>h.xr20 ? kRXr2 : kRNocopy);
  if (!held) {
    const int64_t est=p.Dur(h.g);
    if (st.samples<12 || est<=0) {
      ++w.warm;
      return release(kRSham);
    }
    if (est>kFast) {
      ++w.slow;
      return release(kRSham);
    }
    ++w.active;
    const bool pending=x.wake_epoch>x.done_epoch;
    if (!pending && (age<kOpenAt || age>=kEndAt)) {
      ++w.far;
      return release(kRSham);
    }
    ++w.candidate;
    const auto verdict=CheckBudget(snapshot,x.wake_epoch,pending,age,in.now-h.push_ns);
    if (verdict!=Permit::Admit) {
      ++w.would_decline;  // shadow in V18 mode
      if (verdict==Permit::Missing) ++w.missing;
      else ++w.risk;
      if (st.guarded) {
        ++w.decline;
        return release(kRSham);
      }
    }
    ++w.admission;
    h.xr_hold=true;
    h.hold_ns=in.now;
    h.done0=x.done_epoch;
    h.xr20=x.xr2_epoch;
    ++w.start;
    w.pending+=unsigned(pending);
  }
  Decision d;
  d.poll=true;
  d.deadline_ns=deadline;
  return d;
}
}  // namespace cxql


inline unsigned Cx2Code(const char* text, int mode, bool cfgok) {
  if (!cfgok || (mode!=0 && mode!=3) || !text || !text[0] || text[1] ||
      (text[0]!='1' && text[0]!='2')) return 0;
  return unsigned(text[0]-'0') | (mode==0 ? 4u:0u);
}
inline bool Cx2Packet(uint32_t n, uint32_t permit, uint32_t active, int mode, bool token_ok) {
  return n==1 && permit==active && token_ok && (permit&7u)==(mode==0?6u:mode==3?2u:0u) &&
         (mode==0 || mode==3);
}
struct HgDev {
  uint64_t issued491=0;     // published B1 signals only, no host SignalSeq
  int64_t submit491[quest_hg::Pred::kN]{};
  bool busy491=false;       // do not read the counter before success is published
  // Optional K2 admission. At most one batch waits. Protected by m except
  // the semaphore handle, immutable for the installed device lifetime.
  struct Middle {
    VkSemaphore sem = VK_NULL_HANDLE;
    uint64_t seq = 0, epoch = 0;
    int64_t start = 0, deadline = 0;
    int ms = 0, pad = 0, after = -1, armed_after = -1, head_ms = 0;
    unsigned first = 0, urgent = 0, single = 0;
    unsigned released = 0, timeout = 0, us = 0;
  } mid;
  std::atomic<bool> mid_live{false}, mid_active{false};
  std::atomic<bool> mid_vehicle{false}, mid_guide{false}, mid_single{false};
  bool mid_default = false; // Per device, before the pump starts.
  std::atomic<uint64_t> mid_end_epoch{0}, mid_presented{0};
  std::atomic<int64_t> mid_end_ns{0};
  bool one491=false; // immutable during the installed device lifetime
  quest_hg::Samples cx2_one_us, cx2_two_us;
  uint32_t cx2=0, cx2_generation=0;  // under v.m
  std::atomic<uint32_t> cx2_decline{0}, cx2_split{0};
  std::atomic<uint64_t> cxql_epoch{0};
  std::atomic<uint64_t> cxql_snapshot{0};
  cxql::State cxql_state{}; // HgDev::m
  // launch (CreateVulkanDevice, InitMutex)
  quest_hg::Launch launch;
  char text[PROP_VALUE_MAX] = {};
  // the VR menu row PAIR DELIVERY (xr_pair_rule_logic.h): where the launch text came from (quest_pair::Src) and
  // whether the gate was latched from the menu (EARLY PAIR + GATE, debug.gta4.xr_hgate empty): the pump's hot re-read
  // then keeps mode 2 while the prop stays empty (quest_pair::GateHotText). Written at the latch, before the pump
  // thread exists.
  int pair_src = quest_pair::kSrcDefault;
  int pair_row = quest_pair::kStrict;  // the row the latch read (kStrict when the prop was set)
  bool menu_gate = false;
  // install (DtWrapDevice, the SDK's device creation)
  std::atomic<bool> installed{false};
  std::atomic<bool> armed{false};  // installed, not tripped, not disarmed (the hook's first relaxed test)
  VkDevice device = VK_NULL_HANDLE;
  PFN_vkQueueSubmit real_submit = nullptr;
  PFN_vkCreateSemaphore CreateSemaphore = nullptr;
  PFN_vkDestroySemaphore DestroySemaphore = nullptr;
  PFN_vkSignalSemaphore SignalSemaphore = nullptr;
  PFN_vkWaitSemaphores WaitSemaphores = nullptr;
  PFN_vkGetSemaphoreCounterValue GetCounter = nullptr;
  VkSemaphore gate_tl = VK_NULL_HANDLE, prog_tl = VK_NULL_HANDLE, kick_tl = VK_NULL_HANDLE;
  bool d0_outer = false;
  // queues: the recorder's (its first frame submit), XR-1's (EndGuestCopy), the XR queue (S().xr_queue)
  std::atomic<uint64_t> rec_queue{0}, xr1_queue{0};
  std::atomic<int> queues{-1};  // quest_hg::ResolveQueues (-1 not known yet)
  std::atomic<uint64_t> early{0}, foreign{0};
  std::atomic<uint32_t> pass_chunked{0};  // Stage B: cut frames submitted ungated (HgSubmitPlain)
  quest_hg::FrameCbs frames;
  // the XR thread's stores (xr_hgate_presenter.inc; acquire / release pairs)
  std::atomic<int64_t> xr_wake_ns{0}, xr_interval_ns{0};
  std::atomic<uint64_t> xr_wake_epoch{0}, xr_done_epoch{0}, xr2_epoch{0}, xr_nocopy_epoch{0};
  std::atomic<uint32_t> xr2_jump{0}, xr2_opp{0}, d1_behind{0}, overlay_submits{0};
  std::atomic<bool> held_now{false}, inflight_now{false};  // for the XR thread's jump counters
  // the leaf mutex: everything below (the hook and the pump)
  std::mutex m;
  std::condition_variable cv;
  quest_hg::SignalSeq seq;
  quest_hg::Cfg cfg;
  int mode_now = -1;  // -1: pass-through (hot unset)
  struct Entry {
    quest_hg::Head h;
    bool cx2_now=false;
    uint32_t token = 0, serial = 0;
    int64_t submit_ns = 0;
    int64_t q_ns = 0;  // J2 P2: the Q trickle latched at the frame's push (debug.gta4.xr_hgate_q_us; 0: the depth rule)
  };
  Entry pend[kHgPending];
  uint32_t pend_head = 0, pend_count = 0;
  quest_hg::Pred pred;
  uint32_t tok[quest_hg::Pred::kN] = {};  // per g % kN: the D0 token (chunk events)
  uint64_t seen_upto = 0;                 // the highest g seen done (prog_tl read)
  uint64_t prog_last = 0;
  int64_t prog_change_ns = 0;
  quest_hg::Valve valve;
  quest_hg::Window win;
  bool pump_in_vk = false, pump_in_cv = false, stop = false, disarmed = false, tripped = false;
  uint64_t kick_seq = 0;
  bool tape_latched = false;  // Stage B: HgTapeConfig called (the tape's chunk path latched for the process)
  int tape_mode = -2;         // the mode the tape was given last
  uint64_t sham_g = 0;        // mode 3: the kEvHgGate g of its batches (a per-process counter; no gate_tl value)
  uint64_t host_ok = 0;
  bool vk_wait_off = false;  // (probe fix 2) the driver's vkWaitSemaphores failed once: cv polls from then on  // the highest gate_tl value whose host signal succeeded (a failed signal is retried by the trip)
  int64_t deadline_ns = quest_hg::kNever;
  bool poll = false;
  // the one-shot "first gate" line
  std::atomic<bool> first_logged{false};
  std::atomic<uint32_t> first_token{0};
  std::atomic<uint64_t> first_g{0};
  std::atomic<int64_t> first_submit_ns{0}, first_release_ns{0};
  std::thread pump;
  // J2 P1 (debug.gta4.xr_hgate_wait 1): the waiter thread GtaVkGateW (started by the pump the first time the switch is
  // seen on, joined by HgDisarm), its cv, its stamps of the seen ends (per g % kN: the wake time of the wait that saw g
  // done), sticky off after a wait error (HgDev::m for all of it)
  std::thread waiter;
  std::condition_variable wcv;
  bool waiter_started = false, waiter_in_cv = false, waiter_off = false;
  uint64_t w_seen = 0;
  uint64_t w_g[quest_hg::Pred::kN] = {};
  int64_t w_ns[quest_hg::Pred::kN] = {};
  char b2_refused[PROP_VALUE_MAX] = {};  // B2: the last refused debug.gta4.xr_hgate_b2 text (one line per text)
};
HgDev& HgD() {
  static HgDev* d = new HgDev();  // never freed (the pump may outlive a presenter; the table may hold the hook)
  return *d;
}

inline int64_t HgNow() { return M29MonoNs(); }

// a copy of HgDev::cfg taken under v.m: the pump rewrites the whole struct under v.m (HgPumpLoop, hot props at 1 Hz),
// so a reader on another thread (the submit hook's one-shot line) formats this snapshot. v.m not held.
quest_hg::Cfg HgCfgSnapshot() {
  HgDev& v = HgD();
  std::lock_guard<std::mutex> lock(v.m);
  return v.cfg;
}

// CreateVulkanDevice (InitMutex held), before DlEnableTimeline: the prop's presence latched here (unset: false, nothing
// logged; refused: one line, false).
// (VR menu row PAIR DELIVERY, xr_pair_rule_logic.h): an EMPTY prop takes the saved row's gate (row 2 EARLY PAIR + GATE
// -> mode 2) under the lock only (PaceL(): InitializeXr's PaceReadLaunch ran before this; menu::Init runs later in
// Presenter::Create, so the row is read straight from vr_settings.txt by SavedAtLaunch, as SPACEWARP). A set prop wins
// ("0" too); row 0 / 1 or the lock off: "" = today (nothing installed; a line only for a non-zero row).
void HgReadLaunch() {
  g_hg_on.store(false, std::memory_order_release);  // a re-created device re-latches
  HgDev& v = HgD();
  v.menu_gate = false;
  char prop[PROP_VALUE_MAX] = {};
  __system_property_get("debug.gta4.xr_hgate", prop);
  const bool lock = PaceL().on && PaceL().cfg.mode == kPaceLock;
  const int row = prop[0] ? quest_pair::kStrict : menu::SavedAtLaunch("pair_rule", quest_pair::kStrict);
  const quest_pair::Resolved pr = quest_pair::ResolveGate(prop, row, lock);
  v.pair_src = pr.src;
  v.pair_row = quest_pair::ClampRow(row);
  std::snprintf(v.text, sizeof(v.text), "%s", pr.text);
  if (!lock && quest_pair::ClampRow(row) != quest_pair::kStrict)  // (rows 1 / 2: neither part applies unlocked)
    QLOG(ANDROID_LOG_WARN,
         "pair rule: VR menu PAIR DELIVERY %d (%s) ignored: the lock is off (SPACEWARP OFF and debug.gta4.pace not 2); "
         "take and gate stay today's",
         quest_pair::ClampRow(row), quest_pair::RowName(row));
  if (!v.text[0]) return;
  if (pr.src == quest_pair::kSrcMenu)
    QLOG(ANDROID_LOG_WARN,
         "XR hgate: VR menu PAIR DELIVERY %d (%s) -> debug.gta4.xr_hgate '%s' (prop empty; latched at device creation, "
         "a menu change needs a restart)",
         quest_pair::ClampRow(row), quest_pair::RowName(row), v.text);
  char g3[PROP_VALUE_MAX] = {}, inj[PROP_VALUE_MAX] = {}, defer[PROP_VALUE_MAX] = {};
  __system_property_get("debug.gta4.xr_g3", g3);
  __system_property_get("debug.gta4.xr_dt_inject", inj);
  __system_property_get("debug.gta4.stereo_defer", defer);  // (Stage B: the tape cuts only while deferring)
  uint32_t unknown = 0;
  v.launch = quest_hg::ResolveLaunch(v.text, int(std::strtol(g3, nullptr, 10)), quest_dt::ParseInject(inj, &unknown),
                                     defer[0] == '0');
  if (!v.launch.set) return;
  if (!v.launch.launch) {
    char line[192];
    quest_hg::FormatRefused(line, sizeof(line), v.launch.refused, v.launch.mode, v.text);
    QLOG(ANDROID_LOG_ERROR, "%s", line);
    return;
  }
  v.cfg.mode = v.launch.mode;
  v.mode_now = v.launch.mode;
  v.menu_gate = pr.src == quest_pair::kSrcMenu;  // (the pump keeps mode 2 while the prop stays empty)
  g_hg_on.store(true, std::memory_order_release);
}

// ---- the leaf-mutex helpers (HgDev::m held) ----

// gate_tl = value (0: nothing). false: the host signal failed (the caller trips; the trip signals seq again).
bool HgSignalLocked(uint64_t value) {
  HgDev& v = HgD();
  if (!value || !v.gate_tl) return true;
  VkSemaphoreSignalInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
  info.semaphore = v.gate_tl;
  info.value = value;
  if (v.SignalSemaphore(v.device, &info) != VK_SUCCESS) return false;
  if (value > v.host_ok) v.host_ok = value;
  return true;
}

void HgEmitGate(const HgDev::Entry& e, int reason, int64_t now) {
  if (!DtOn()) return;
  quest_dt::PairEv ev = DtEv(e.serial, quest_dt::kEvHgGate, now, quest_hg::GateAux(reason, e.h.k, e.h.K));
  ev.a = e.h.g;
  ev.b = e.token;
  ev.c = uint64_t(e.submit_ns);
  ev.d = uint64_t(now);
  ev.e = HgD().prog_last;
  DtPair(quest_dt::kRingRec, ev);
}

// Publish a single pending release before submitting both batches.
bool MidSignalLocked(HgDev& v, int64_t now, bool flush) {
  auto& h = v.mid;
  if (!h.deadline) return true;
  bool sent = v.xr_done_epoch.load(std::memory_order_acquire) >= h.epoch;
  if (h.armed_after >= 0) {
    const auto end = v.mid_end_epoch.load(std::memory_order_acquire);
    sent = end > h.epoch || (end == h.epoch &&
        now >= v.mid_end_ns.load(std::memory_order_relaxed) + h.armed_after * 1000LL);
  }
  if (!flush && !sent && now < h.deadline) return true;
  VkSemaphoreSignalInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
  si.semaphore = h.sem;
  si.value = h.seq;
  if (v.SignalSemaphore(v.device, &si) != VK_SUCCESS) return false;
  ++h.released;
  h.timeout += !sent;
  h.us += unsigned(std::max<int64_t>(0, now-h.start)/1000);
  h.deadline = 0;
  return true;
}
uint64_t MidReserveLocked(HgDev& v, int64_t now, uint32_t serial, unsigned& index, bool single = false) {
  auto& h = v.mid;
  if (!h.sem || !h.ms || h.deadline || !v.mid_live.load(std::memory_order_acquire)) return 0;
  const auto epoch = v.xr_wake_epoch.load(std::memory_order_acquire);
  const auto wake = v.xr_wake_ns.load(std::memory_order_relaxed);
  const auto period = v.xr_interval_ns.load(std::memory_order_relaxed);
  if (!epoch || period < 26000000 || period > 30000000 || now < wake ||
      epoch != v.xr_wake_epoch.load(std::memory_order_acquire)) return 0;
  const bool current = now-wake < 2000000;
  const int64_t due = current ? wake : wake+period;
  const auto goal = epoch + (current ? 0 : 1);
  if (due-now > h.ms*1000000LL || due+2000000 <= now ||
      (h.after < 0 ? v.xr_done_epoch : v.mid_end_epoch).load(std::memory_order_acquire) >= goal) return 0;
  // Avoid delaying a scene needed by the very wake we want to protect.
  // Both IDs here are pose serials, not the ring slot sequence.
  const auto presented = v.mid_presented.load(std::memory_order_acquire);
  const uint32_t last = uint32_t(presented);
  const uint32_t distance = uint32_t(goal) - uint32_t(presented >> 32);
  if (!last || distance > 2 || serial <= last || serial-last <= distance) {
    ++h.urgent;
    return 0;
  }
  // Long waits between batches can push the *following* car frame
  // into the copy even if that frame was submitted a whole tick early.
  // With a fresh vehicle sample use only short, pre-B1 waits and only
  // when at least two poses beyond this wake are already in the pipe.
  // Guided tutorials also queue 4-5 poses. With that lead a long
  // mid-batch wait can consume most of a frame between camera ticks.
  const bool vehicle = v.mid_vehicle.load(std::memory_order_relaxed);
  const bool short_only = v.mid_default && (vehicle || v.mid_guide.load(std::memory_order_relaxed));
  // A tutorial or a cinematic shot may arrive without a K2 split.
  // Admit the pre-submit wait within 15 ms of the estimated wake.
  // The release deadline includes the pad, as on split submits.
  if (single) {
    // A vehicle can briefly lose the split without losing its queued
    // poses. Keep the same short admission limit as the first car batch.
    if (due-now > (vehicle ? 10000000 : 15000000) || serial-last-distance < 2) return 0;
    ++h.single;
  } else if (short_only && (due-now > 10000000 || serial-last-distance < 2)) return 0;
  // A scene arriving just before wake would block XR behind B1 itself.
  // Only gate the first batch in this case. The submitter stays asynchronous.
  if (single || short_only || (h.head_ms && due-now <= h.head_ms*1000000LL)) {
    index=0;
    ++h.first;
  }
  h.armed_after = h.after;
  h.start = now;
  // With PhaseSync a late wake can move the actual copy past the
  // short guard. A separate limit from reserve time bounds GPU idle.
  // Early admission can extend beyond 21 ms, but not into the next
  // predicted pair. Keep the original bound for the narrow windows.
  const int64_t cap = h.ms > 16 ? 26600000 : 21200000;
  h.deadline = h.pad ? std::min<int64_t>(due + h.pad*1000000LL, now + cap) : due+2400000;
  h.epoch = goal;
  v.cv.notify_one();
  return ++h.seq;
}

// Every reserved gate signalled, the pending ring emptied (reason `why`).
void HgReleaseAllLocked(int why, int64_t now) {
  HgDev& v = HgD();
  if (v.one491) {
    if (!MidSignalLocked(v, now, true) && !MidSignalLocked(v, HgNow(), true))
      QLOG(ANDROID_LOG_ERROR,"XR mid flush failed");
    return;
  }
  HgSignalLocked(v.seq.All());
  // a release whose host signal failed marked `signalled` already: All() is then 0 and the batch would wait forever
  // (DeviceWaitIdle at teardown too); signal seq again when the host never reached it.
  if (v.seq.seq > v.host_ok) HgSignalLocked(v.seq.seq);
  while (v.pend_count) {
    HgDev::Entry& e = v.pend[v.pend_head];
    v.pred.Released(e.h.g, now);
    ++v.win.reasons[why];
    ++v.win.gates;
    HgEmitGate(e, why, now);
    v.pend_head = (v.pend_head + 1) % kHgPending;
    --v.pend_count;
  }
  v.held_now.store(false, std::memory_order_relaxed);
  if (v.waiter_in_cv) v.wcv.notify_one();  // (J2 P1: the flushed batches' ends; a trip parks it)
}

// Stage B: the tape's config from the gate's state (HgDev::m held): cuts in modes 2 / 3 / 4 while armed; latched the
// first time a Stage B mode is wanted (a launch in mode 0 / 1 never latches the tape: Stage A's path exactly).
void HgTapeConfigLocked() {
  HgDev& v = HgD();
  const bool ok = v.armed.load(std::memory_order_relaxed) && !v.tripped && !v.disarmed &&
                  v.queues.load(std::memory_order_relaxed) == quest_hg::kRefNone;
  // In XR mode 0 only the tape uses the plain-mode scanner. The queue continues to
  // use mode 0, the original timeline, same fence and unconditional immediate signals.
  const int mode = ok && v.cx2 ? 3 : ok && quest_hg::ChunksForMode(v.mode_now) ? v.mode_now : 0;
  if (v.tape_latched || v.cx2) quest_stereo::Cx2Configure(ok ? v.cx2 : 0u);
  if (!v.tape_latched && mode == 0) return;
  if (v.tape_latched && mode == v.tape_mode) {
    // (the companions may have changed; B2: the b2 diagnostics bits, applied at the tape's next frame begin)
    quest_stereo::HgTapeConfig(mode, v.cfg.chunk_us, v.cfg.kmax, v.cfg.b2);
    return;
  }
  v.tape_latched = true;
  v.tape_mode = mode;
  quest_stereo::HgTapeConfig(mode, v.cfg.chunk_us, v.cfg.kmax, v.cfg.b2);
  QLOG(ANDROID_LOG_WARN, "XR hgate tape: %s (mode %d, chunk target %lld us, kmax %d, b2 0x%x)",
       mode ? "cutting the recorder frames" : "no cuts", v.mode_now, (long long)v.cfg.chunk_us, v.cfg.kmax,
       unsigned(v.cfg.b2));
}

void HgTripLocked(int why, int64_t now) {
  HgDev& v = HgD();
  if (v.tripped && !v.armed.load(std::memory_order_relaxed)) return;
  v.tripped = true;
  v.mid_active.store(false,std::memory_order_relaxed);
  v.armed.store(false, std::memory_order_release);
  if (v.tape_latched) HgTapeConfigLocked();  // (Stage B: no cuts from the next frame; cut frames still go plain)
  HgReleaseAllLocked(quest_hg::kRWatchdog, now);
  // the tripped pump reads no seen ends any more (PumpWaitFor parks it in the cv): nothing gated is in flight for the
  // XR thread's counters from here on
  v.inflight_now.store(false, std::memory_order_relaxed);
  QLOG(ANDROID_LOG_ERROR,
       "XR hgate TRIPPED: %s (seq %llu signalled %llu prog %llu pending %u); sticky pass-through for the device",
       quest_hg::TripName(why), (unsigned long long)v.seq.seq, (unsigned long long)v.seq.signalled,
       (unsigned long long)v.prog_last, v.pend_count);
}

// The seen ends (prog_tl), then the release rules for the head(s). The hook (inline, at its push) and the pump call it.
void HgStepLocked(int64_t& now) {
  HgDev& v = HgD();
  if (v.one491) {
    if (!MidSignalLocked(v, now, false)) {
      HgTripLocked(quest_hg::kTripSignal,HgNow());
      return;
    }
    if (v.busy491 || v.seen_upto==v.issued491) return;
    uint64_t done=0;
    if (v.GetCounter(v.device,v.prog_tl,&done)!=VK_SUCCESS ||
        done<v.seen_upto || done>v.issued491) {
      HgTripLocked(quest_hg::kTripSignal,HgNow());
      return;
    }
    if (done==v.seen_upto) return;
    // Query completion is only a host upper bound. A single read may cover multiple B1s.
    now=HgNow();
    while (v.seen_upto<done) {
      const uint64_t g=v.seen_upto+1;
      const size_t i=g%quest_hg::Pred::kN;
      if (!v.tok[i] || v.submit491[i]<=0 || v.submit491[i]>now) {
        HgTripLocked(quest_hg::kTripHeld,now);
        return;
      }
      quest_dt::PairEv ev=DtEv(0,quest_dt::kEvHgChunk,now,uint16_t(0x8201));
      ev.a=g; ev.b=v.tok[i]; ev.c=uint64_t(v.submit491[i]); ev.d=ev.e=0;
      DtPair(quest_dt::kRingRec,ev);
      v.seen_upto=g;
    }
    v.prog_last=done; v.prog_change_ns=now;
    return;
  }
  uint64_t prog = v.prog_last;
  if (v.GetCounter(v.device, v.prog_tl, &prog) != VK_SUCCESS) {
    HgTripLocked(quest_hg::kTripSignal, now);
    return;
  }
  if (prog != v.prog_last) {
    v.prog_last = prog;
    v.prog_change_ns = now;
  }
  const uint64_t released = v.seq.signalled;
  while (v.seen_upto < prog && v.seen_upto < released) {
    const uint64_t g = ++v.seen_upto;
    const quest_hg::Track* t = v.pred.Find(g);
    const int64_t pred = t ? t->pred_ns : 0;
    const int64_t rel = t ? t->release_ns : 0;
    // J2 P1: the seen end is the waiter's wake time when it saw g (never later than this step); else this step's time
    const uint32_t wi = uint32_t(g % quest_hg::Pred::kN);
    const int64_t seen = v.w_g[wi] == g && v.w_ns[wi] && v.w_ns[wi] <= now ? v.w_ns[wi] : now;
    // J2: the gate-made GPU idle before g (its push before g - 1's seen end, its release after it)
    if (t && g > 1)
      if (const quest_hg::Track* pv = v.pred.Find(g - 1); pv && pv->seen)
        v.win.bubble_gpu_ns += quest_hg::GateBubbleNs(pv->seen_ns, t->push_ns, t->release_ns, v.pred.lat_ns);
    const int64_t dur = v.pred.Seen(g, seen);
    if (dur > 0 && t && t->K == 1 && v.cxql_state.samples < 12) ++v.cxql_state.samples;
    if (dur > 0) v.win.chunk_us.Add(dur / 1000);
    if (pred) v.win.pred_err_us.Add(std::abs(seen - pred) / 1000);
    if (DtOn()) {
      quest_dt::PairEv ev = DtEv(0, quest_dt::kEvHgChunk, seen, quest_hg::ChunkAux(t ? t->k : 1, t ? t->K : 1));
      ev.a = g;
      ev.b = v.tok[g % quest_hg::Pred::kN];
      ev.c = uint64_t(rel);
      ev.d = uint64_t(pred);
      ev.e = uint64_t(std::max<int64_t>(0, dur));
      DtPair(quest_dt::kRingRec, ev);
    }
  }
  v.inflight_now.store(v.seen_upto < released, std::memory_order_relaxed);
  quest_hg::XrView xv;
  xv.done_epoch = v.xr_done_epoch.load(std::memory_order_acquire);
  xv.xr2_epoch = v.xr2_epoch.load(std::memory_order_acquire);
  xv.nocopy_epoch = v.xr_nocopy_epoch.load(std::memory_order_acquire);
  xv.wake_epoch = v.xr_wake_epoch.load(std::memory_order_acquire);
  xv.wake_ns = v.xr_wake_ns.load(std::memory_order_acquire);
  xv.interval_ns = v.xr_interval_ns.load(std::memory_order_relaxed);
  v.poll = false;
  v.deadline_ns = quest_hg::kNever;
  int64_t cascade = 0;  // J2 P2: the budget the previous head of this step left (Decision::cascade_left)
  while (v.pend_count) {
    HgDev::Entry& e = v.pend[v.pend_head];
    const bool clock_fix = cxql::RefreshHeldClock(v.cxql_state, v.mode_now, e.h, xv, now,
                                                       []() { return HgNow(); });
    quest_hg::DecideIn in;
    in.now = now;
    in.mode = e.cx2_now ? quest_hg::kModeChunksPlain : v.mode_now; // release=kRSham unconditionally
    in.depth = quest_hg::EffectiveDepth(v.mode_now, v.cfg.depth);
    in.cap_ns = v.cfg.cap_us * quest_hg::kUs;
    in.lead_ns = v.cfg.lead_us * quest_hg::kUs;
    in.xr_gate_open = v.valve.Open(now);
    in.prog = prog;
    in.q_ns = e.q_ns;
    in.cascade_ns = cascade;
    const quest_hg::Decision d = cxql::Step(v.cxql_state, v.cxql_epoch.load(std::memory_order_acquire),
                                                  in, e.h, xv, v.pred,
                                                  v.cxql_snapshot.load(std::memory_order_acquire));
    if (clock_fix && !d.release) ++v.cxql_state.w.clock_keep;
    if (!d.release) {
      v.poll = d.poll;
      v.deadline_ns = d.deadline_ns;
      v.held_now.store(true, std::memory_order_relaxed);
      if (v.waiter_in_cv && v.w_seen < v.seq.signalled) v.wcv.notify_one();  // (J2 P1: a release to wait for)
      return;
    }
    cascade = d.cascade_left;
    if (d.trickle == quest_hg::kTrQ) ++v.win.q_rel;
    else if (d.trickle == quest_hg::kTrCascade) ++v.win.q_cascade;
    if (v.seen_upto >= v.seq.signalled) v.prog_change_ns = now;  // (the stall clock starts with the first outstanding)
    if (!HgSignalLocked(v.seq.ReleaseUpTo(e.h.g))) {
      HgTripLocked(quest_hg::kTripSignal, now);
      return;
    }
    // D0 'now' is sampled before both calls. Measure elapsed time after the actual host signal too.
    if (e.cx2_now) {
      const int64_t usec=std::max<int64_t>(0,HgNow()-e.h.push_ns)/1000;
      (e.h.k==1?v.cx2_one_us:v.cx2_two_us).Add(usec);
    }
    v.pred.Released(e.h.g, now);
    ++v.win.reasons[d.reason];
    ++v.win.gates;
    if (e.h.hold_ns) {
      v.win.hold_us.Add((now - e.h.hold_ns) / 1000);
      // (a host-side bubble estimate: the hold outlived the previous batch's seen end)
      const quest_hg::Track* p = v.pred.Find(e.h.g - 1);
      if (p && p->seen && p->seen_ns < now) v.win.bubble_ns += now - std::max(p->seen_ns, e.h.hold_ns);
    }
    if (e.h.xr_hold) {  // (an XR hold, also one begun and ended in this decision: the valve counts every one)
      const int vr = v.valve.Note(d.reason, now);
      if (vr) {
        QLOG(ANDROID_LOG_WARN, "XR hgate valve: cap releases > 50 %% of XR holds in 2 s; XR gate off %s",
             vr == 2 ? "for the session (3 trips in 30 s; trickle continues)" : "for 3 s");
      }
    }
    if (v.first_g.load(std::memory_order_relaxed) == 0) {
      v.first_g.store(e.h.g, std::memory_order_relaxed);
      v.first_token.store(e.token, std::memory_order_relaxed);
      v.first_submit_ns.store(e.submit_ns, std::memory_order_relaxed);
      v.first_release_ns.store(now, std::memory_order_release);
    }
    HgEmitGate(e, d.reason, now);
    v.pend_head = (v.pend_head + 1) % kHgPending;
    --v.pend_count;
  }
  v.held_now.store(false, std::memory_order_relaxed);
  v.inflight_now.store(v.seen_upto < v.seq.signalled, std::memory_order_relaxed);
  if (v.waiter_in_cv && v.w_seen < v.seq.signalled) v.wcv.notify_one();  // (J2 P1: a release to wait for)
}

// ---- the submit hook (innermost dfn wrapper; the caller's queue lock held) ----

// Stage B: a submit info whose command buffers hold a cut frame L, submitted with L's chunks in front of it: {pre...,
// a1 .. a(K-1), L} in one VkSubmitInfo, everything else of the call as the caller made it (the plain expansion: every
// path that does not gate a cut frame - not armed, tripped, disarmed, hot unset, early, refused queues, foreign).
VkResult HgSubmitPlain(VkQueue queue, uint32_t count, const VkSubmitInfo* submits, VkFence fence, uint32_t si,
                       const uint64_t* aux, uint32_t naux) {
  HgDev& v = HgD();
  if (!naux) return v.real_submit(queue, count, submits, fence);
  std::vector<VkSubmitInfo> infos(submits, submits + count);
  const VkSubmitInfo& s = submits[si];
  std::vector<uint64_t> in(s.commandBufferCount), mat(size_t(s.commandBufferCount) + naux);
  for (uint32_t i = 0; i < s.commandBufferCount; ++i) in[i] = uint64_t(reinterpret_cast<uintptr_t>(s.pCommandBuffers[i]));
  const uint32_t m = quest_hg::Materialize(in.data(), s.commandBufferCount, aux, naux, mat.data(), uint32_t(mat.size()));
  std::vector<VkCommandBuffer> cbs(m);
  for (uint32_t i = 0; i < m; ++i) cbs[i] = reinterpret_cast<VkCommandBuffer>(static_cast<uintptr_t>(mat[i]));
  infos[si].commandBufferCount = uint32_t(cbs.size());
  infos[si].pCommandBuffers = cbs.data();
  v.pass_chunked.fetch_add(1, std::memory_order_relaxed);
  return v.real_submit(queue, count, infos.data(), fence);
}

// Opt in at device creation only. Preserve both command streams and the original fence. Stop the
// experiment permanently for this device on an unexpected submit shape or hook failure.
namespace cx491 {
inline bool exact(const char* key, const char* match, bool empty = false) {
  char buf[PROP_VALUE_MAX]{};
  __system_property_get(key, buf);
  return (empty && !buf[0]) || !std::strcmp(buf, match);
}
inline bool valid(const char* req) {
  return !req[0] || (!req[1] && req[0]>='0' && req[0]<='2');
}
inline bool profile() {
  char req[PROP_VALUE_MAX]{};
  __system_property_get("debug.gta4.cx2", req);
  return valid(req) && exact("debug.gta4.cx491","1") && exact("debug.gta4.xr_hgate","0") &&
      exact("debug.gta4.xr_hgate_kmax","1") && exact("debug.gta4.xr_hgate_b2","1") &&
      exact("debug.gta4.xr_hgate_wait","0",true) && exact("debug.gta4.xr_hgate_q_us","0",true) &&
      exact("debug.gta4.xr_phase","0",true) && exact("debug.gta4.xr_phaseguard","0",true) &&
      exact("debug.gta4.xr_dtrace","1") && exact("debug.gta4.xr_dt_inject","0",true) &&
      exact("debug.gta4.xr_g3","0",true) && exact("debug.gta4.cx485","0",true) && exact("debug.gta4.cx486","0",true);
}
inline void stop(HgDev& v, int why, const char* text) { // under v.m
  QLOG(ANDROID_LOG_ERROR,"CX491 stop %s why=%d",text,why);
  HgTripLocked(why,HgNow());
}
// Only a K=2 sealed pair has a physical semaphore value. K1 and fallback are receipts.
constexpr uint64_t zero_id(uint32_t token,bool plain) {
  return (uint64_t(1) << (plain ? 62 : 63)) | token;
}
inline void zero(uint32_t token,uint32_t serial,int64_t now,bool plain) {
  if (!DtOn() || !token) return;
  quest_dt::PairEv ev=DtEv(serial,quest_dt::kEvHgGate,now,uint16_t(plain?0x11eb:0x11ab));
  ev.a=zero_id(token,plain); ev.b=token; ev.c=ev.d=uint64_t(now); ev.e=0;
  DtPair(quest_dt::kRingRec,ev);
}
constexpr bool clocks(bool split,uint64_t issued,uint64_t seen,uint64_t last,bool busy) {
  return !busy && seen==last && seen<=issued && issued<(uint64_t(1)<<62)-1 &&
         (!split || issued-seen+1<uint64_t(quest_hg::Pred::kN));
}
inline bool identify(const VkSubmitInfo& input,const uint64_t* aux,uint32_t naux,
                     uint32_t token,uint32_t serial) {
  if (!DtOn() || !token || !input.commandBufferCount ||
      input.commandBufferCount>uint32_t(quest_hg::kMaxCbs) || naux>1 ||
      (naux && (!aux || !aux[0]))) return false;
  // Same table as outer D0. Require one live matching Begin on the last command buffer,
  // none on a prelude or aux, no null/duplicate handles. Don't hold v.m across the D0 lock.
  auto& d=DtD();
  std::lock_guard<std::mutex> lock(d.m);
  uint32_t found=0;
  for (uint32_t i=0; i<input.commandBufferCount; ++i) {
    const auto cb=input.pCommandBuffers[i];
    const uint64_t id=uint64_t(reinterpret_cast<uintptr_t>(cb));
    if (!id || (naux && id==aux[0])) return false;
    for (uint32_t j=0; j<i; ++j) if (input.pCommandBuffers[j]==cb) return false;
    for (const auto& b:d.begun) {
      if (!b.token) continue;
      if (naux && b.cb==aux[0]) return false;
      if (b.cb!=id) continue;
      if (i+1!=input.commandBufferCount || b.token!=token || b.serial!=serial || ++found!=1) return false;
    }
  }
  return found==1;
}
// Called after the base queue/shape checks and the unique Cx2Take. Verify key and D0 under
// their own leaf locks. Reserve no value until all local input and command checks pass.
inline VkResult frame(VkQueue queue,const VkSubmitInfo& src,VkFence fence,
                      const quest_hg::SubmitShape& shape,const uint64_t* aux,uint32_t naux,
                      uint32_t proof,uint32_t token,uint32_t serial) {
  HgDev& v=HgD();
  const int64_t t0=HgNow();
  const bool split=naux==1;
  const bool id=identify(src,aux,naux,token,serial);
  const quest_hg::Plan plan=quest_hg::BuildBatches(shape,naux,0,quest_hg::kModeChunksPlain);
  uint64_t in[quest_hg::kMaxCbs]{}, mat[quest_hg::kMaxCbs]{};
  for (uint32_t i=0;i<shape.cbs;++i) in[i]=uint64_t(reinterpret_cast<uintptr_t>(src.pCommandBuffers[i]));
  const uint32_t ncb=quest_hg::Materialize(in,shape.cbs,aux,naux,mat,uint32_t(quest_hg::kMaxCbs));
  bool shape_ok=id && fence && shape.cbs==src.commandBufferCount && !shape.pnext &&
       src.sType==VK_STRUCTURE_TYPE_SUBMIT_INFO && plan.kind==quest_hg::kBuildPlain &&
       plan.n==1+naux && plan.cb_total==ncb && ncb==shape.cbs+naux &&
       plan.b[0].cb_first==0 && plan.b[0].cb_count==shape.cbs &&
       mat[ncb-1]==in[shape.cbs-1] &&
       (!split || (plan.b[1].cb_first==shape.cbs && plan.b[1].cb_count==1 && mat[ncb-2]==aux[0]));
  for (uint32_t i=0;i+1<shape.cbs;++i) shape_ok=shape_ok && mat[i]==in[i];
  bool normal=false, rejected=false;
  uint64_t mid_value=0;
  unsigned mid_index=1;
  uint64_t g=0;
  {
    std::lock_guard<std::mutex> lock(v.m);
    if (!v.armed.load(std::memory_order_relaxed) || v.stop || v.disarmed || v.tripped) {
      normal=true;
    } else if (!shape_ok || !v.d0_outer || v.gate_tl || v.kick_tl || !v.prog_tl ||
        v.seq.seq || v.seq.signalled || v.host_ok || v.pend_count ||
        v.mode_now!=0 || v.cfg.wait || v.cfg.q_us || v.cfg.kmax!=1 || v.cfg.b2!=1 ||
        v.queues.load(std::memory_order_relaxed)!=quest_hg::kRefNone ||
        !clocks(split,v.issued491,v.seen_upto,v.prog_last,v.busy491)) {
      stop(v,quest_hg::kTripHeld,!id?"identity":!shape_ok?"shape":"state"); normal=true;
    } else if (split && !Cx2Packet(naux,proof,v.cx2,v.mode_now,token!=0)) {
      // The base flow can refuse a cut after sealing. Preserve the single expansion and
      // distinguish an ordinary late refusal (empty proof) from a stale live key.
      v.cx2_decline.fetch_add(1);
      if (proof || (v.cx2&7u)!=6u) {
        stop(v,quest_hg::kTripHeld,"key"); normal=true;
      } else rejected=true;
    } else if (split) {
      g=v.issued491+1; v.busy491=true;
      mid_value=MidReserveLocked(v,HgNow(),serial,mid_index);
    } else if (v.mid_default && !shape.waits && !shape.signals && !src.pNext &&
               v.mid_single.load(std::memory_order_acquire)) {
      mid_value=MidReserveLocked(v,HgNow(),serial,mid_index,true);
    }
  }
  if (normal) return HgSubmitPlain(queue,1,&src,fence,0,aux,naux);
  if (!split || rejected) {
    // Only a validated single, with no caller semaphores or extension
    // chain, can reach this arm with a reservation. No progress value
    // for K1. Preserve all CBs, the caller fence and the one submit.
    VkSubmitInfo one=src;
    VkTimelineSemaphoreSubmitInfo gate{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    const VkPipelineStageFlags before=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    if (mid_value) {
      gate.waitSemaphoreValueCount=1;
      gate.pWaitSemaphoreValues=&mid_value;
      one.pNext=&gate;
      one.waitSemaphoreCount=1;
      one.pWaitSemaphores=&v.mid.sem;
      one.pWaitDstStageMask=&before;
    }
    const VkResult result=HgSubmitPlain(queue,1,&one,fence,0,aux,naux);
    const int64_t t1=HgNow();
    std::lock_guard<std::mutex> lock(v.m);
    if (result!=VK_SUCCESS) stop(v,quest_hg::kTripSubmit,"K1 submit");
    else if (!v.tripped && !v.disarmed) {
      ++v.win.frames; ++v.win.k_samples[1];
      v.win.k_max=std::max<uint32_t>(v.win.k_max,1u);
      v.win.submit_us.Add((t1-t0)/1000);
      zero(token,serial,t1,rejected);
    }
    return result;
  }

  VkCommandBuffer cb[quest_hg::kMaxCbs]{};
  for (uint32_t i=0;i<ncb;++i) cb[i]=reinterpret_cast<VkCommandBuffer>(static_cast<uintptr_t>(mat[i]));
  VkSubmitInfo batch[2]={{VK_STRUCTURE_TYPE_SUBMIT_INFO},{VK_STRUCTURE_TYPE_SUBMIT_INFO}};
  for (unsigned k=0;k<2;++k) {
    batch[k].commandBufferCount=plan.b[k].cb_count;
    batch[k].pCommandBuffers=cb+plan.b[k].cb_first;
  }
  // Keep the existing B1 signal and caller fence intact.
  VkTimelineSemaphoreSubmitInfo mid{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
  const VkPipelineStageFlags stage=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  if (mid_value) {
    mid.waitSemaphoreValueCount=1;
    mid.pWaitSemaphoreValues=&mid_value;
    if (mid_index) batch[1].pNext=&mid;
    batch[mid_index].waitSemaphoreCount=1;
    batch[mid_index].pWaitSemaphores=&v.mid.sem;
    batch[mid_index].pWaitDstStageMask=&stage;
  }
  VkTimelineSemaphoreSubmitInfo tl{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
  tl.signalSemaphoreValueCount=1;
  tl.pSignalSemaphoreValues=&g;
  if (mid_value && !mid_index) {
    tl.waitSemaphoreValueCount=1;
    tl.pWaitSemaphoreValues=&mid_value;
  }
  batch[0].pNext=&tl;
  batch[0].signalSemaphoreCount=1;
  batch[0].pSignalSemaphores=&v.prog_tl;
  const VkResult result=v.real_submit(queue,2,batch,fence);
  const int64_t t1=HgNow();
  std::lock_guard<std::mutex> lock(v.m);
  const bool valid=v.busy491 && v.issued491+1==g && v.mode_now==0 && proof==v.cx2;
  v.busy491=false;
  if (result!=VK_SUCCESS) {
    stop(v,quest_hg::kTripSubmit,"K2 submit");
    return result; // never retry
  }
  if (v.disarmed || v.tripped || v.stop) {
    QLOG(ANDROID_LOG_ERROR,"CX491 concurrent stop g=%llu",(unsigned long long)g);
    return result;
  }
  if (!valid) {
    stop(v,quest_hg::kTripHeld,"post submit"); return result;
  }
  ++v.win.frames; ++v.win.k_samples[2]; ++v.win.chunked;
  v.cx2_split.fetch_add(1);
  v.win.k_max=std::max<uint32_t>(v.win.k_max,2u);
  v.win.submit_us.Add((t1-t0)/1000);
  if (v.seen_upto==v.issued491) v.prog_change_ns=t1;
  v.issued491=g;
  v.tok[g%quest_hg::Pred::kN]=token;
  v.submit491[g%quest_hg::Pred::kN]=t1;
  quest_dt::PairEv ev=DtEv(serial,quest_dt::kEvHgGate,t1,uint16_t(0x21ab));
  ev.a=g; ev.b=token; ev.c=ev.d=uint64_t(t1); ev.e=v.prog_last;
  DtPair(quest_dt::kRingRec,ev);
  int64_t now=t1;
  HgStepLocked(now); // one nonblocking counter query, never wait
  return result;
}
}  // namespace cx491


VKAPI_ATTR VkResult VKAPI_CALL HgQueueSubmitHook(VkQueue queue, uint32_t count, const VkSubmitInfo* submits,
                                                  VkFence fence) {
  HgDev& v = HgD();
  const bool armed = v.armed.load(std::memory_order_relaxed);
  // (Stage B: a cut frame is submitted with its chunks whatever the gate's state; HgChunksPending is one relaxed load)
  const bool chunks = quest_stereo::HgChunksPending();
  if ((!armed && !chunks) || !count || !submits) return v.real_submit(queue, count, submits, fence);
  // a recorder frame: the last command buffer of a submit info is a registered frame (or, Stage B, a cut L)
  bool frame = false;
  uint32_t si = 0, naux = 0, cx2proof = 0;
  uint64_t aux[quest_hg::kKMax] = {};
  for (uint32_t i = 0; i < count && !frame; ++i) {
    const VkSubmitInfo& s = submits[i];
    if (!s.commandBufferCount || !s.pCommandBuffers) continue;
    const uint64_t last = uint64_t(reinterpret_cast<uintptr_t>(s.pCommandBuffers[s.commandBufferCount - 1]));
    const bool reg = armed && v.frames.Has(last);
    if (!reg && !chunks) continue;
    naux = chunks ? quest_stereo::Cx2Take(last, aux, uint32_t(quest_hg::kKMax), &cx2proof) : 0;
    if (reg || naux) {
      frame = true;
      si = i;
    }
  }
  if (!frame) return v.real_submit(queue, count, submits, fence);
  if (!armed) return HgSubmitPlain(queue, count, submits, fence, si, aux, naux);
  const uint64_t q = uint64_t(reinterpret_cast<uintptr_t>(queue));
  int qs = v.queues.load(std::memory_order_acquire);
  if (qs < 0) {
    uint64_t expected = 0;
    v.rec_queue.compare_exchange_strong(expected, q, std::memory_order_acq_rel);
    qs = quest_hg::ResolveQueues(v.rec_queue.load(std::memory_order_acquire), v.xr1_queue.load(std::memory_order_acquire),
                                 uint64_t(reinterpret_cast<uintptr_t>(S().xr_queue)));
    if (qs < 0) {
      v.early.fetch_add(1, std::memory_order_relaxed);
      return HgSubmitPlain(queue, count, submits, fence, si, aux, naux);
    }
    int unknown = -1;
    if (v.queues.compare_exchange_strong(unknown, qs, std::memory_order_acq_rel)) {
      char line[320];
      const quest_hg::Cfg snap = HgCfgSnapshot();  // (the pump may be rewriting v.cfg under v.m)
      if (qs != quest_hg::kRefNone) {
        quest_hg::FormatRefused(line, sizeof(line), qs, snap.mode, nullptr);
        QLOG(ANDROID_LOG_ERROR, "%s (recorder 0x%llx xr1 0x%llx xr 0x%llx)", line,
             (unsigned long long)v.rec_queue.load(), (unsigned long long)v.xr1_queue.load(),
             (unsigned long long)uint64_t(reinterpret_cast<uintptr_t>(S().xr_queue)));
        v.armed.store(false, std::memory_order_release);
      } else {
        quest_hg::FormatLaunch(line, sizeof(line), snap, true, true, 1, false, v.d0_outer);
        QLOG(ANDROID_LOG_WARN, "%s", line);
        // Stage B: the tape cuts from the next frame on (a Stage A mode at the launch: the tape stays unlatched)
        std::lock_guard<std::mutex> lock(v.m);
        HgTapeConfigLocked();
      }
    }
    if (qs != quest_hg::kRefNone) return HgSubmitPlain(queue, count, submits, fence, si, aux, naux);
  } else if (qs != quest_hg::kRefNone) {
    return HgSubmitPlain(queue, count, submits, fence, si, aux, naux);
  }
  quest_hg::SubmitShape shape;
  shape.submit_count = count;
  shape.pnext = submits[0].pNext != nullptr;
  shape.waits = submits[0].waitSemaphoreCount;
  shape.signals = submits[0].signalSemaphoreCount;
  shape.cbs = submits[0].commandBufferCount;
  shape.last_is_frame = true;
  if (q != v.rec_queue.load(std::memory_order_relaxed) || count != 1 || si != 0 || shape.pnext || shape.waits ||
      shape.signals || !submits[0].pCommandBuffers || shape.cbs + naux > uint32_t(quest_hg::kMaxCbs)) {
    if (v.one491) {
      std::lock_guard<std::mutex> lock(v.m);
      cx491::stop(v,quest_hg::kTripHeld,"foreign");
    }
    v.foreign.fetch_add(1, std::memory_order_relaxed);
    quest_stereo::HgTapeNoteForeign();  // (Stage B: no cuts for a while; a no-op while the tape is unlatched)
    return HgSubmitPlain(queue, count, submits, fence, si, aux, naux);
  }
  const VkCommandBuffer frame_cb = submits[0].pCommandBuffers[shape.cbs - 1];
  // the D0 token / pose serial of this frame (D0 on: its begun table still holds the handle; released before ours)
  uint32_t token = 0, serial = 0;
  if (DtOn()) {
    std::lock_guard<std::mutex> lock(DtD().m);
    DtRecFindLocked(frame_cb, &token, &serial);
  }
  if (v.one491) return cx491::frame(queue,submits[0],fence,shape,aux,naux,cx2proof,token,serial);
  const int64_t t0 = HgNow();
  uint64_t g0 = 0;
  int mode = -1;
  const uint32_t nchunks = naux;  // Stage B: the tape's chunk list of L (Stage A modes: 0)
  const int K = int(nchunks) + 1;
  // every plain fallback below is decided under HgDev::m and submitted after the scope: nothing calls the driver
  // with the mutex held (the pump / other submitters never wait for a driver submit)
  bool plain = false;
  bool cx2_now=false;
  {
    std::lock_guard<std::mutex> lock(v.m);
    cx2_now = v.cx2 && v.mode_now==0;
    if (v.disarmed || v.tripped || v.mode_now < 0 ||
        (naux && !Cx2Packet(naux,cx2proof,v.cx2,v.mode_now,token!=0))) {
      if (naux) v.cx2_decline.fetch_add(1);
      plain = true;
    } else {
      mode = v.mode_now;
      if (quest_hg::HasSemaphores(mode)) {
        if (v.pend_count + uint32_t(K) > kHgPending) {
          HgTripLocked(quest_hg::kTripHeld, t0);
          plain = true;
        } else {
          g0 = v.seq.Reserve(uint32_t(K));
        }
      }
    }
  }
  if (plain) return HgSubmitPlain(queue, count, submits, fence, si, aux, naux);
  const quest_hg::Plan plan = quest_hg::BuildBatches(shape, nchunks, g0, mode);
  // the materialised {pre..., a1 .. a(K-1), L} (quest_hg::Materialize: the same order as HgSubmitPlain's)
  uint64_t in[quest_hg::kMaxCbs], mat[quest_hg::kMaxCbs];
  for (uint32_t i = 0; i < shape.cbs; ++i) in[i] = uint64_t(reinterpret_cast<uintptr_t>(submits[0].pCommandBuffers[i]));
  const uint32_t ncb = quest_hg::Materialize(in, shape.cbs, aux, nchunks, mat, uint32_t(quest_hg::kMaxCbs));
  if ((plan.kind != quest_hg::kBuildGate && plan.kind != quest_hg::kBuildPlain) || ncb != plan.cb_total) {
    // (not reachable with the shape tested above; reserved values released by the trip)
    {
      std::lock_guard<std::mutex> lock(v.m);
      HgTripLocked(quest_hg::kTripSubmit, t0);
    }
    return HgSubmitPlain(queue, count, submits, fence, si, aux, naux);
  }
  const bool sem = plan.kind == quest_hg::kBuildGate;
  VkCommandBuffer cbs[quest_hg::kMaxCbs];
  for (uint32_t i = 0; i < ncb; ++i) cbs[i] = reinterpret_cast<VkCommandBuffer>(static_cast<uintptr_t>(mat[i]));
  VkSubmitInfo batch[quest_hg::kMaxBatches];
  VkTimelineSemaphoreSubmitInfo tl[quest_hg::kMaxBatches];
  uint64_t wait_value[quest_hg::kMaxBatches], signal_value[quest_hg::kMaxBatches];
  VkPipelineStageFlags stage[quest_hg::kMaxBatches];
  for (uint32_t k = 0; k < plan.n; ++k) {
    const quest_hg::PlanBatch& b = plan.b[k];
    batch[k] = VkSubmitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    batch[k].commandBufferCount = b.cb_count;
    batch[k].pCommandBuffers = cbs + b.cb_first;
    if (!sem) continue;  // mode 3: the same batches without semaphores
    wait_value[k] = signal_value[k] = b.g;
    stage[k] = VkPipelineStageFlags(b.stage);
    tl[k] = VkTimelineSemaphoreSubmitInfo{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    tl[k].waitSemaphoreValueCount = 1;
    tl[k].pWaitSemaphoreValues = &wait_value[k];
    tl[k].signalSemaphoreValueCount = 1;
    tl[k].pSignalSemaphoreValues = &signal_value[k];
    batch[k].pNext = &tl[k];
    batch[k].waitSemaphoreCount = 1;
    batch[k].pWaitSemaphores = &v.gate_tl;
    batch[k].pWaitDstStageMask = &stage[k];
    batch[k].signalSemaphoreCount = 1;
    batch[k].pSignalSemaphores = &v.prog_tl;
  }
  const VkResult result = v.real_submit(queue, plan.n, batch, fence);
  const int64_t t1 = HgNow();
  {
    std::lock_guard<std::mutex> lock(v.m);
    if (result != VK_SUCCESS) {
      HgTripLocked(quest_hg::kTripSubmit, t1);  // (the caller aborts on a failed frame submit; nothing stays held)
      return result;
    }
    if (plan.n==2) v.cx2_split.fetch_add(1);
    ++v.win.frames;
    ++v.win.k_samples[std::min(int(plan.n), quest_hg::kKMax)];
    if (plan.n > 1) ++v.win.chunked;
    v.win.k_max = std::max<uint32_t>(v.win.k_max, plan.n);
    v.win.submit_us.Add((t1 - t0) / 1000);
    if (!sem) {
      // mode 3: nothing to release; one kEvHgGate per batch (reason sham, released at the submit) for the D0 proof
      for (uint32_t k = 0; k < plan.n; ++k) {
        HgDev::Entry e{};
        e.h.g = ++v.sham_g;  // (a per-process batch counter, not a gate value - no gate_tl in mode 3)
        e.h.k = int(k) + 1;
        e.h.K = int(plan.n);
        e.token = token;
        e.serial = serial;
        e.submit_ns = t1;
        ++v.win.reasons[quest_hg::kRSham];
        ++v.win.gates;
        HgEmitGate(e, quest_hg::kRSham, t1);
      }
      return result;
    }
    if (v.disarmed || v.tripped) return result;  // (the disarm / trip signalled seq >= every value reserved)
    for (uint32_t k = 0; k < plan.n; ++k) {
      HgDev::Entry& e = v.pend[(v.pend_head + v.pend_count) % kHgPending];
      e = HgDev::Entry{};
      e.h.g = plan.b[k].g;
      e.h.k = int(k) + 1;
      e.h.K = int(plan.n);
      e.cx2_now=cx2_now;
      e.h.push_ns = t1;
      e.token = token;
      e.serial = serial;
      e.submit_ns = t1;
      e.q_ns = v.cfg.q_us * quest_hg::kUs;  // (J2 P2: latched per frame; 0 = the depth rule)
      ++v.pend_count;
      v.pred.Pushed(e.h.g, e.h.k, e.h.K, t1);
      v.tok[e.h.g % quest_hg::Pred::kN] = token;
    }
    int64_t gate_now = t1;  // Keep the original queue submission timestamp.
    HgStepLocked(gate_now);
    // wake the pump: a hold needs its poll / deadline, an in-flight batch its seen end
    if (v.pump_in_vk && v.pend_count) {
      v.pump_in_vk = false;
      VkSemaphoreSignalInfo kick{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
      kick.semaphore = v.kick_tl;
      kick.value = ++v.kick_seq;
      v.SignalSemaphore(v.device, &kick);
    } else if (v.pump_in_cv) {
      v.cv.notify_one();
    }
  }
  return result;
}

// ---- the pump (GtaVkGate) ----

constexpr int kHgProps = 10;  // (J2: + _wait / _q_us; B2: + _b2)
void HgReadProps(char (*out)[PROP_VALUE_MAX]) {
  static const char* const kNames[kHgProps] = {"debug.gta4.xr_hgate",        "debug.gta4.xr_hgate_us",
                                               "debug.gta4.xr_hgate_kmax",   "debug.gta4.xr_hgate_depth",
                                               "debug.gta4.xr_hgate_cap_us", "debug.gta4.xr_hgate_lead_us",
                                               "debug.gta4.xr_hgate_poll_us", "debug.gta4.xr_hgate_wait",
                                               "debug.gta4.xr_hgate_q_us",   "debug.gta4.xr_hgate_b2"};
  for (int i = 0; i < kHgProps; ++i) {
    out[i][0] = 0;
    __system_property_get(kNames[i], out[i]);
  }
  // VR menu PAIR DELIVERY: a gate latched from the menu keeps mode 2 while debug.gta4.xr_hgate stays empty (a set
  // prop wins hot); not from the menu: the prop text unchanged (menu_gate false: today)
  if (HgD().menu_gate && !out[0][0])
    std::snprintf(out[0], PROP_VALUE_MAX, "%s", quest_pair::GateHotText(out[0], true));
}

// J2 P1: the waiter (GtaVkGateW, debug.gta4.xr_hgate_wait 1). Long waits only (quest_hg::kWaiterTimeoutNs, 200 ms) on
// prog_tl >= the oldest released batch it has not seen (quest_hg::WaiterTarget; nothing to wait for / the switch off /
// the waiter off / tripped: parked in HgDev::wcv). A completion stamps every newly done g with the wake time (the
// pump's seen ends: the duration samples, the bubble) and wakes the pump (its cv, or the kick when it sits in its own
// vkWaitSemaphores). quest_hg::WaiterGuard: an error but device lost turns the waiter off for the device (sticky; the
// pump's own wait from then on) - never a trip; device lost (-4) trips. It takes HgDev::m only between waits.
void HgWaiterLoop() {
  pthread_setname_np(pthread_self(), "GtaVkGateW");
  HgDev& v = HgD();
  quest_hg::WaiterGuard guard;
  for (;;) {
    uint64_t target = 0;
    {
      std::unique_lock<std::mutex> lock(v.m);
      for (;;) {
        if (v.stop) return;
        target = quest_hg::WaiterTarget(v.cfg.wait != 0, v.waiter_off, v.tripped, v.w_seen, v.seq.signalled);
        if (target) break;
        v.waiter_in_cv = true;
        v.wcv.wait_for(lock, std::chrono::milliseconds(200));
        v.waiter_in_cv = false;
      }
    }
    VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    info.semaphoreCount = 1;
    info.pSemaphores = &v.prog_tl;
    info.pValues = &target;
    const int64_t w0 = HgNow();
    const VkResult wr = v.WaitSemaphores(v.device, &info, uint64_t(quest_hg::kWaiterTimeoutNs));
    const int64_t w1 = HgNow();
    uint64_t counter = 0;
    const bool got = wr == VK_SUCCESS && v.GetCounter(v.device, v.prog_tl, &counter) == VK_SUCCESS;
    const int64_t w2 = HgNow();  // (a g above the target may have ended after w1, before the counter read)
    std::lock_guard<std::mutex> lock(v.m);
    const int act = wr == VK_SUCCESS && !got ? quest_hg::kWaiterOff : guard.Note(int32_t(wr), w1 - w0,
                                                                                 quest_hg::kWaiterTimeoutNs);
    if (wr != VK_SUCCESS && wr != VK_TIMEOUT) ++v.win.w_err;
    if (act == quest_hg::kWaiterTrip) {
      if (!v.stop && !v.tripped) {
        QLOG(ANDROID_LOG_ERROR, "XR hgate waiter: vkWaitSemaphores returned %d (device lost): trip", int(wr));
        HgTripLocked(quest_hg::kTripWait, w1);
      }
      continue;
    }
    if (act == quest_hg::kWaiterOff) {
      if (!v.waiter_off)
        QLOG(ANDROID_LOG_WARN,
             "XR hgate waiter: %s %d after %lld us (target %llu): the waiter is off for the device, the pump's own wait "
             "from now on (no trip)",
             got || wr != VK_SUCCESS ? "vkWaitSemaphores returned" : "vkGetSemaphoreCounterValue failed after",
             int(wr), (long long)((w1 - w0) / 1000), (unsigned long long)target);
      v.waiter_off = true;
      continue;
    }
    if (act != quest_hg::kWaiterOk) continue;
    // every g in (w_seen, counter]: done by w1 up to the target, by w2 above it (the counter read after the wake; fix
    // pass: w1 for all made a batch ending in between seen early); a counter value is a gated batch's g, never above
    // the reserved seq
    const uint64_t upto = std::min(counter, v.seq.seq);
    for (uint64_t g = std::max(v.w_seen + 1, upto > uint64_t(quest_hg::Pred::kN) ? upto - quest_hg::Pred::kN + 1 : 1);
         g <= upto; ++g) {
      v.w_g[g % quest_hg::Pred::kN] = g;
      v.w_ns[g % quest_hg::Pred::kN] = g <= target ? w1 : w2;
    }
    v.w_seen = std::max(v.w_seen, upto);
    ++v.win.wakes;
    if (v.pump_in_cv) {
      v.cv.notify_one();
    } else if (v.pump_in_vk) {
      v.pump_in_vk = false;
      VkSemaphoreSignalInfo kick{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
      kick.semaphore = v.kick_tl;
      kick.value = ++v.kick_seq;
      v.SignalSemaphore(v.device, &kick);
    }
  }
}

void HgPumpLoop() {
  pthread_setname_np(pthread_self(), "GtaVkGate");
  HgDev& v = HgD();
  int64_t next_props = 0, next_report = HgNow() + 5 * quest_hg::kSecNs;
  int64_t win_t0 = HgNow();  // (J2: the window's start, for the waiter's wakes per s)
  int last_refused_mode = -2;
  quest_hg::Samples cx2_one{},cx2_two{};
  char props[kHgProps][PROP_VALUE_MAX];
  char line[1536];  // (J2: the 5 s line with the wait / q_us / bubble-gpu suffix)
  quest_hg::WaitGuard wait_guard;  // (probe fix) the pump's wait results
  for (;;) {
    int64_t now = HgNow();
    const bool reread = now >= next_props;
    bool cxql_wanted=false, cxql_seen=false, cx_guard_wanted=false, cx_guard_seen=false;
    int next_mid=0, next_pad=0, next_after=-1, next_head=0;
    char cx2_request[PROP_VALUE_MAX]{};
    bool cx2_clear=false, valid491=false;
    uint32_t cx2_key=0, cuts=0, refused2=0;
    cxql::Window cxql_stats{};
    int64_t cxql_est=0;
    if (reread) {
      next_props = now + quest_hg::kSecNs;
      HgReadProps(props);  // (outside the mutex)
      if (v.one491) valid491=cx491::profile();
      if (v.mid.sem) {
        char ms[PROP_VALUE_MAX]{};
        __system_property_get("debug.gta4.xr_mid_ms",ms);
        next_mid=v.mid_default && !ms[0] ? 23 : std::clamp(std::atoi(ms),0,23);
        char pad[PROP_VALUE_MAX]{};
        __system_property_get("debug.gta4.xr_mid_pad",pad);
        next_pad=v.mid_default && !pad[0] ? 9 : std::clamp(std::atoi(pad),0,11);
        char first[PROP_VALUE_MAX]{};
        __system_property_get("debug.gta4.xr_mid_head",first);
        next_head=v.mid_default && !first[0] ? 6 : std::clamp(std::atoi(first),0,9);
        char after[PROP_VALUE_MAX]{};
        if (__system_property_get("debug.gta4.xr_mid_end",after)>0)
          next_after=std::clamp(std::atoi(after),-1,2000);
        else if (v.mid_default) next_after=1100;
      }
      char phase[PROP_VALUE_MAX]{};
      __system_property_get("debug.gta4.xr_phase", phase);
      cxql_wanted=cxql::Requested(phase);
      char guard[PROP_VALUE_MAX]{};
      __system_property_get("debug.gta4.xr_phaseguard",guard);
      cx_guard_wanted=cxql::Requested(guard);
      __system_property_get("debug.gta4.cx2",cx2_request);
      cx2_clear = (!phase[0] || !std::strcmp(phase,"0")) && (!guard[0] || !std::strcmp(guard,"0"));
    }
    bool report = false;
    bool report_tape = false;
    quest_hg::Window w;
    int report_mode = -1;
    uint64_t target = 0;
    int64_t timeout_ns = 0;
    bool use_cv = false;
    bool cv_poll = false;
    {
      std::unique_lock<std::mutex> lock(v.m);
      if (v.stop) break;
      now = HgNow();
      if (reread && v.one491 && !v.tripped &&
          (!valid491 || !cx2_clear || !cx491::valid(cx2_request) || !DtOn() ||
           std::strcmp(props[0],"0") || std::strcmp(props[2],"1") || std::strcmp(props[9],"1") ||
           (props[7][0] && std::strcmp(props[7],"0")) || (props[8][0] && std::strcmp(props[8],"0"))))
        cx491::stop(v,quest_hg::kTripHeld,"profile");
      if (reread && !v.tripped) {
        if (v.mid.sem) {
          auto& h=v.mid;
          if ((!v.mid_default && (h.ms || next_mid || h.released)) || h.ms!=next_mid || h.single) {
            QLOG(ANDROID_LOG_WARN,"XR mid %d release %u timeout %u us %u next %d pad %d -> %d end %d -> %d head %d first %u urgent %u single %u",
                 h.ms,h.released,h.timeout,h.us,next_mid,h.pad,next_pad,h.after,next_after,h.head_ms,h.first,h.urgent,h.single);
          }
          h.ms=next_mid;
          v.mid_active.store(next_mid!=0,std::memory_order_relaxed);
          h.pad=next_pad;
          h.head_ms=next_head;
          h.first=h.urgent=h.single=0;
          h.after=next_after;
          h.released=h.timeout=h.us=0;
        }
        v.cxql_state.Set(cxql_wanted);
        v.cxql_state.SetGuard(cx_guard_wanted);
        int refused = 0;
        const int mode = quest_hg::HotMode(props[0], v.mode_now, &refused);
        if (refused && mode != last_refused_mode) {
          last_refused_mode = mode;
          int m = -1;
          quest_hg::ParseMode(props[0], &m);
          if (refused == quest_hg::kParseNotBuilt)
            QLOG(ANDROID_LOG_ERROR, "XR hgate refused: mode %d not built (hot; staying at mode %d)", m, v.mode_now);
          else
            QLOG(ANDROID_LOG_ERROR, "XR hgate refused: bad value '%s' (hot; staying at mode %d)", props[0], v.mode_now);
        }
        quest_hg::Cfg c = v.cfg;
        quest_hg::ParseCompanions(&c, props[1], props[2], props[3], props[4], props[5], props[6], props[7], props[8]);
        // B2: debug.gta4.xr_hgate_b2 (0x1 built; the J3 bits refused, one line per distinct text, the bits kept)
        int b2_refused = 0;
        c.b2 = quest_hg::HotB2(props[9], v.cfg.b2, &b2_refused);
        if (!b2_refused) {
          v.b2_refused[0] = 0;
        } else if (std::strcmp(v.b2_refused, props[9]) != 0) {
          std::snprintf(v.b2_refused, sizeof(v.b2_refused), "%s", props[9]);
          char why[256];
          quest_hg::FormatB2Refused(why, sizeof(why), b2_refused, props[9], v.cfg.b2);
          QLOG(ANDROID_LOG_ERROR, "%s", why);
        }
        // J2 P1: the waiter starts the first time the switch is seen on (parked while it is off; joined at the disarm)
        if (!v.one491 && c.wait && !v.waiter_started && !v.waiter_off && !v.stop && !v.waiter.joinable()) {
          v.waiter_started = true;
          v.waiter = std::thread(HgWaiterLoop);
          QLOG(ANDROID_LOG_WARN, "XR hgate waiter: started (debug.gta4.xr_hgate_wait 1: 200 ms prog_tl waits, the pump "
                                 "waits in its cv)");
        }
        // Never enable on defaulted or invalid companion text.
        const bool params = DtOn() && !refused && !b2_refused && cx2_clear &&
            !std::strcmp(props[2],"1") && !std::strcmp(props[9],"1") &&
            c.kmax==1 && c.b2==1 && !c.wait && !c.q_us &&
            (!std::strcmp(props[0],"3") || !std::strcmp(props[0],"0"));
        const uint32_t next=Cx2Code(cx2_request,mode,params);
        const bool cx2_changed=(v.cx2&7u)!=next;
        if (cx2_changed) {
          ++v.cx2_generation;
          v.cx2=next && v.cx2_generation<0x10000000u ? ((v.cx2_generation<<3)|next) : 0u;
        }
        if (quest_hg::FlushOnChange(v.mode_now, mode)) {
          HgReleaseAllLocked(quest_hg::kRFlush, now);
          v.valve.Reset();
          QLOG(ANDROID_LOG_WARN, "XR hgate: mode %d -> %d (hot; pending gates flushed)", v.mode_now, mode);
          v.mode_now = mode;
          if (mode >= 0) c.mode = mode;
          // Stage B: the tape cuts in 2 / 3 / 4 only (K applies at the next frame's begin)
          if (v.tape_latched || quest_hg::ChunksForMode(mode)) {
            v.cfg = c;
            HgTapeConfigLocked();
          }
        }
        if (!quest_hg::SameCfg(c, v.cfg)) {
          v.cfg = c;
          if (v.tape_latched || quest_hg::ChunksForMode(v.mode_now)) HgTapeConfigLocked();  // (Stage B: hot)
        }
        if (cx2_changed) {
          v.cfg=c;
          HgTapeConfigLocked();
          QLOG(ANDROID_LOG_WARN,"CX2 config key=%u mode=%d req=%u",v.cx2,v.mode_now,v.cx2&3u);
        }
      }
      if (!v.tripped) HgStepLocked(now);
      // rule 6: the watchdog (Stage B: a trickle hold counts from the release of the batch it waits for)
      const int depth_now = quest_hg::EffectiveDepth(v.mode_now, v.cfg.depth);
      if (!v.tripped) {
        const int64_t oldest = v.pend_count ? quest_hg::HeldSince(v.pend[v.pend_head].h, depth_now, v.pred) : 0;
        const bool outstanding = v.seen_upto < (v.one491 ? v.issued491 : v.seq.signalled);
        const int trip = quest_hg::Watchdog(now, oldest, outstanding, v.prog_change_ns);
        if (trip) HgTripLocked(trip, now);
      }
      if (now >= next_report) {
        next_report = now + 5 * quest_hg::kSecNs;
        report = true;
        w = v.win;
        w.xr2_jump = v.xr2_jump.exchange(0, std::memory_order_relaxed);
        w.xr2_opp = v.xr2_opp.exchange(0, std::memory_order_relaxed);
        w.d1_behind = v.d1_behind.exchange(0, std::memory_order_relaxed);
        w.foreign = uint32_t(v.foreign.exchange(0, std::memory_order_relaxed));
        w.wait = v.cfg.wait;  // (J2: the switches as the window ended; the counters are the window's)
        w.w_off = v.waiter_off;
        w.q_us = v.cfg.q_us;
        w.span_ns = now - win_t0;
        win_t0 = now;
        report_mode = v.tripped ? -2 : v.mode_now;
        cx2_key=v.cx2;
        cuts=v.cx2_split.exchange(0); refused2=v.cx2_decline.exchange(0);
        cx2_one=v.cx2_one_us; cx2_two=v.cx2_two_us;
        v.cx2_one_us.Reset(); v.cx2_two_us.Reset();
        cxql_seen=v.cxql_state.want;
        cx_guard_seen=v.cxql_state.guarded;
        cxql_stats=v.cxql_state.Take();
        cxql_est=v.pred.dur[1][1];
        v.win.Reset();
        report_tape = v.tape_latched;
      }
      // the wait: the oldest released unseen batch, the kick; a hold bounds it. Tripped: the cv only (the trip
      // released everything and seen_upto no longer moves, a prog_tl wait would return at once)
      const quest_hg::PumpWait pw = quest_hg::PumpWaitFor(v.one491 || v.tripped, v.seen_upto, v.seq.signalled, v.pend_count);
      target = pw.prog_target;
      use_cv = pw.use_cv;
      timeout_ns = 200 * quest_hg::kMs;
      if (!use_cv && v.pend_count) {
        int64_t until = v.deadline_ns == quest_hg::kNever ? timeout_ns : v.deadline_ns - now;
        if (v.poll) until = std::min<int64_t>(until, v.cfg.poll_us * quest_hg::kUs);
        until = std::min<int64_t>(until, quest_hg::HeldSince(v.pend[v.pend_head].h, depth_now, v.pred) +
                                             quest_hg::kWatchHeldNs + quest_hg::kMs - now);
        timeout_ns = std::clamp<int64_t>(until, 20 * quest_hg::kUs, timeout_ns);
      }
      // J2 P1: with the waiter running the pump waits in its cv only (the waiter notifies it on every completion)
      const bool waiter = v.cfg.wait != 0 && v.waiter_started && !v.waiter_off && !v.tripped;
      cv_poll = quest_hg::UseCvPoll(use_cv, v.vk_wait_off || waiter, timeout_ns);
      if (use_cv) {
        v.pump_in_cv = true;
        if (v.mid.deadline) {
          const int64_t left = v.mid.deadline-HgNow();
          if (left > 0) v.cv.wait_for(lock,std::chrono::nanoseconds(std::min<int64_t>(left,450000)));
        } else v.cv.wait_for(lock, std::chrono::milliseconds(report ? 1 : 500));
        v.pump_in_cv = false;
      } else if (cv_poll) {  // (probe fix 2) a short wait, or the driver wait off: the cv (the hook notifies it)
        v.pump_in_cv = true;
        v.cv.wait_for(lock, std::chrono::nanoseconds(quest_hg::PumpCvNs(waiter, v.vk_wait_off, timeout_ns)));
        v.pump_in_cv = false;
      } else {
        v.pump_in_vk = true;
      }
      if ((use_cv || cv_poll) && !report) continue;
    }
    if (report) {
      // Immutable one491 at install requires D0 outermost and the exact no-wait profile.
      if (v.one491) {
        QLOG(ANDROID_LOG_WARN, "CX550 queue one=%u d0=%u mode=%d cfg=%u",
             unsigned(v.one491), unsigned(DtOn()), report_mode, unsigned(cx491::profile()));
      }
      if (cx2_key || cuts || refused2) {
        QLOG(ANDROID_LOG_WARN,"CX2 queue key=%u mode=%d req=%u split=%u rejected=%u "
             "sig1_us=%u,%lld,%lld,%lld sig2_us=%u,%lld,%lld,%lld",
             cx2_key,report_mode,cx2_key&3u,cuts,refused2,
             cx2_one.n,(long long)cx2_one.Pct(50),(long long)cx2_one.Pct(99),(long long)cx2_one.Max(),
             cx2_two.n,(long long)cx2_two.Pct(50),(long long)cx2_two.Pct(99),(long long)cx2_two.Max());
      }
      if (report_mode==quest_hg::kModeSham || cxql_seen) {
        const auto& z=cxql_stats;
        QLOG(ANDROID_LOG_WARN, "XR phase on=%d mixed=%u mode=%d total=%u on_n=%u active=%u far=%u start=%u "
             "pending=%u finish=%u xr2=%u none=%u cap=%u abort=%u hold_us=%.1f max_us=%u est_us=%lld "
             "shape=%u stale=%u warm=%u slow=%u valve=%u clock_try=%u clock_fix=%u clock_keep=%u",
             int(cxql_seen), z.mixed, report_mode, z.total, z.on, z.active, z.far, z.start,
             z.pending, z.finish, z.copied, z.skipped, z.capped, z.abort,
             z.finish ? double(z.total_ns)*.001/double(z.finish) : 0., z.max_us,
             (long long)(cxql_est/1000), z.shape, z.stale, z.warm, z.slow, z.valve,
             z.clock_try, z.clock_fix, z.clock_keep);
        QLOG(ANDROID_LOG_WARN, "XR phaseguard on=%d phase=%d mixed=%u mode=%d candidate=%u admission=%u "
             "decline=%u shadow=%u missing=%u risk=%u cap=%u pending=%u",
             int(cx_guard_seen), int(cxql_seen), z.mixed, report_mode, z.candidate, z.admission, z.decline,
             z.would_decline, z.missing, z.risk, z.capped, z.pending);
      }
      if (report_mode == -2) {
        QLOG(ANDROID_LOG_WARN, "XR hgate: TRIPPED (pass-through)");
      } else {
        // Stage B: the tape's census / no-cut / carry-only counters join the line (all 0 while the tape is unlatched)
        quest_hgs::TapeStats ts{};
        if (report_tape) quest_stereo::HgTapeTakeStats(&ts);
        w.census = ts.census;
        for (int i = 0; i < quest_hg::kNoCutCount; ++i) w.nocut[i] = ts.nocut[i];
        w.carry_only = ts.carry_only;
        quest_hg::FormatLine(line, sizeof(line), report_mode, w);
        char tape[320] = {};
        if (report_tape)
          std::snprintf(tape, sizeof(tape),
                        "; tape frames %u eligible %u cut %u census ok %u plan K max %u chunk max %.3f seal-query %u "
                        "aux-fail %u pass-chunked %u foreign-hold %u query-cut %u",
                        ts.frames, ts.eligible, ts.cut, ts.census_ok, ts.k_plan_max, ts.max_chunk_pm / 1000.0,
                        ts.seal_query, ts.aux_fail, v.pass_chunked.exchange(0, std::memory_order_relaxed),
                        ts.foreign_hold, ts.query_cut);
        QLOG(ANDROID_LOG_WARN, "%s; early %llu overlay %u%s", line, (unsigned long long)v.early.load(),
             v.overlay_submits.exchange(0, std::memory_order_relaxed), tape);
        // (B2, debug.gta4.xr_hgate_b2 0x1: the log-only diagnostics of the window's frames, its own line "XR hgate
        // b2: ..." right after the 5 s line - as a suffix it ran past the 1023-byte logcat line, ~1106 B)
        if (report_tape && (ts.b2 & quest_hgs::kB2BuiltBits)) [[unlikely]] {
          char b2[1024] = {};
          quest_hgs::FormatB2(b2, sizeof(b2), ts.b2, ts.d);
          QLOG(ANDROID_LOG_WARN, "%s", b2);
        }
      }
      // (the one-shot without a D0 GPU time: printed here once the first gate is 5 s old)
      const int64_t rel = v.first_release_ns.load(std::memory_order_acquire);
      // (probe fix) D0 on but that frame's GPU begin never read (D0 samples): print without it after 5 s
      if (rel && !v.first_logged.load(std::memory_order_relaxed) &&
          (!DtOn() || !v.first_token.load() || HgNow() - rel > 5'000'000'000LL) &&
          !v.first_logged.exchange(true)) {
        quest_hg::FormatFirst(line, sizeof(line), v.first_g.load(), (rel - v.first_submit_ns.load()) / 1000, -1);
        QLOG(ANDROID_LOG_WARN, "%s", line);
      }
      if (use_cv || cv_poll) continue;
    }
    // vkWaitSemaphores outside the mutex: prog_tl >= target (if any) OR kick_tl >= the next kick
    uint64_t kick_target = 0;
    {
      std::lock_guard<std::mutex> lock(v.m);
      if (v.stop || !v.pump_in_vk) continue;  // (kicked between / disarmed: decide again; the loop top sees stop)
      kick_target = v.kick_seq + 1;
    }
    VkSemaphore sems[2] = {v.kick_tl, v.prog_tl};
    uint64_t values[2] = {kick_target, target};
    VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    info.flags = VK_SEMAPHORE_WAIT_ANY_BIT;
    info.semaphoreCount = target ? 2 : 1;
    info.pSemaphores = sems;
    info.pValues = values;
    const int64_t w0 = HgNow();
    const VkResult wr = v.WaitSemaphores(v.device, &info, uint64_t(timeout_ns));
    const int64_t w1 = HgNow();
    // (probe fix) each distinct non-success code once, with its wait (the driver's expired-wait code)
    if (wr != VK_SUCCESS && wr != VK_TIMEOUT) {
      static std::atomic<int32_t> logged_code{0};
      if (logged_code.exchange(int32_t(wr), std::memory_order_relaxed) != int32_t(wr))
        QLOG(ANDROID_LOG_WARN, "XR hgate pump: vkWaitSemaphores returned %d (count %u, timeout %lld us, after %lld us)",
             int(wr), info.semaphoreCount, (long long)(timeout_ns / 1000), (long long)((w1 - w0) / 1000));
    }
    std::lock_guard<std::mutex> lock(v.m);
    v.pump_in_vk = false;
    // an error return (device lost ...) is immediate: trip (sticky; the pump parks in the cv); (probe fix) a positive
    // code is an expired wait unless it keeps returning early (spin guard)
    if (int32_t(wr) < 0 && int32_t(wr) != quest_hg::kVkDeviceLost) {
      // (probe fix 2) not device lost: the driver wait is unusable here; the pump polls the cv from now on
      if (!v.vk_wait_off)
        QLOG(ANDROID_LOG_WARN, "XR hgate pump: vkWaitSemaphores error %d (timeout %lld us): cv poll every %lld us "
             "from now on", int(wr), (long long)(timeout_ns / 1000), (long long)(quest_hg::kCvPollNs / 1000));
      v.vk_wait_off = true;
    } else if (wait_guard.Note(int32_t(wr), w1 - w0, timeout_ns) && !v.stop && !v.tripped) {
      QLOG(ANDROID_LOG_ERROR, "XR hgate pump: vkWaitSemaphores result %d after %lld us (timeout %lld us): trip", int(wr),
           (long long)((w1 - w0) / 1000), (long long)(timeout_ns / 1000));
      HgTripLocked(quest_hg::kTripWait, HgNow());
    }
  }
}

// ---- install / registration / teardown ----

// DtWrapDevice (the SDK's device creation; HgOn only): the innermost wrapper of the vkQueueSubmit slot, the semaphores,
// the pump. Refused: one line, nothing installed.
void HgInstall(VkDevice device, PFN_vkQueueSubmit* queue_submit, bool d0_outer) {
  HgDev& v = HgD();
  State& s = S();
  if (!queue_submit || !*queue_submit || v.installed.load()) return;
  if (*queue_submit == HgQueueSubmitHook) {
    QLOG(ANDROID_LOG_ERROR, "XR hgate: the SDK table is wrapped already; not wrapped again");
    return;
  }
  const auto fn = [&](const char* a, const char* b) {
    PFN_vkVoidFunction f = s.vk.gdpa && s.device ? s.vk.gdpa(s.device, a) : nullptr;
    if (!f && b && s.vk.gdpa && s.device) f = s.vk.gdpa(s.device, b);
    return f;
  };
  v.CreateSemaphore = reinterpret_cast<PFN_vkCreateSemaphore>(fn("vkCreateSemaphore", nullptr));
  v.DestroySemaphore = reinterpret_cast<PFN_vkDestroySemaphore>(fn("vkDestroySemaphore", nullptr));
  v.SignalSemaphore = reinterpret_cast<PFN_vkSignalSemaphore>(fn("vkSignalSemaphore", "vkSignalSemaphoreKHR"));
  v.WaitSemaphores = reinterpret_cast<PFN_vkWaitSemaphores>(fn("vkWaitSemaphores", "vkWaitSemaphoresKHR"));
  v.GetCounter = reinterpret_cast<PFN_vkGetSemaphoreCounterValue>(
      fn("vkGetSemaphoreCounterValue", "vkGetSemaphoreCounterValueKHR"));
  const bool ask491=cx491::exact("debug.gta4.cx491","1");
  v.one491=ask491 && d0_outer && DtOn() && v.mode_now==0 && !v.menu_gate && cx491::profile();
  int why = quest_hg::ResolveDevice(DlD().timeline_feature.load(std::memory_order_acquire),
                                    v.CreateSemaphore && v.DestroySemaphore && v.SignalSemaphore && v.WaitSemaphores &&
                                        v.GetCounter,
                                    s.device && device == s.device);
  if (!why) {
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    type.initialValue = 0;
    VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    info.pNext = &type;
    v.mid = HgDev::Middle{};
    v.mid_vehicle.store(false,std::memory_order_relaxed);
    v.mid_single.store(false,std::memory_order_relaxed);
    v.mid_guide.store(false,std::memory_order_relaxed);
    v.mid_presented.store(0,std::memory_order_relaxed);
    v.mid_end_epoch.store(0,std::memory_order_relaxed);
    v.mid_end_ns.store(0,std::memory_order_relaxed);
    v.mid_live.store(false,std::memory_order_release);
    v.mid_active.store(false,std::memory_order_relaxed);
    // Only the verified K2 route on Quest 3. xr_mid=0 keeps the stock
    // profile and creates no extra semaphore. Explicit 1 is the lab path.
    v.mid_default = v.one491 && cx491::exact("ro.product.model","Quest 3") &&
                    cx491::exact("debug.gta4.xr_mid","");
    const bool mid = v.mid_default || (v.one491 && cx491::exact("debug.gta4.xr_mid","1"));
    VkSemaphore* sems[4] = {&v.gate_tl, &v.prog_tl, &v.kick_tl, &v.mid.sem};
    for (VkSemaphore* sem : sems) {
      if (sem==&v.mid.sem ? !mid : (v.one491 && sem!=&v.prog_tl)) continue;
      if (sem==&v.mid.sem) {
        VkSemaphore optional = VK_NULL_HANDLE;
        if (!why && v.CreateSemaphore(device,&info,nullptr,&optional)==VK_SUCCESS && optional)
          *sem=optional;
        else v.mid_default=false;
      } else if (v.CreateSemaphore(device, &info, nullptr, sem) != VK_SUCCESS || !*sem)
        why = quest_hg::kRefSemaphore;
    }
    if (why)
      for (VkSemaphore* sem : sems) {
        if (*sem) v.DestroySemaphore(device, *sem, nullptr);
        *sem = VK_NULL_HANDLE;
      }
  }
  if (why) {
    char line[192];
    quest_hg::FormatRefused(line, sizeof(line), why, v.cfg.mode, nullptr);
    QLOG(ANDROID_LOG_ERROR, "%s", line);
    return;
  }
  v.device = device;
  v.d0_outer = d0_outer;
  if (ask491) QLOG(ANDROID_LOG_WARN,"CX491 install active=%u d0=%u mode=%d gpu=1 wait=0 host=0",
                   unsigned(v.one491),unsigned(d0_outer),v.mode_now);
  if (v.one491) {
    // The initial pump read may follow the first hook. Match its required launch profile.
    v.cfg.kmax=1; v.cfg.b2=1; v.cfg.wait=0; v.cfg.q_us=0;
  }
  v.real_submit = *queue_submit;
  *queue_submit = HgQueueSubmitHook;
  {
    std::lock_guard<std::mutex> lock(v.m);
    v.seq = quest_hg::SignalSeq{};
    v.pred = quest_hg::Pred{};
    v.cx2=0; v.cx2_one_us.Reset(); v.cx2_two_us.Reset();
    v.cx2_decline.store(0); v.cx2_split.store(0);
    v.cxql_state = cxql::State{};
    v.cxql_snapshot.store(0, std::memory_order_release);
    v.cxql_epoch.store(0, std::memory_order_release);
    v.issued491=0; v.busy491=false;
    v.seen_upto = v.prog_last = 0;
    v.prog_change_ns = 0;
    v.pend_head = v.pend_count = 0;
    v.stop = v.disarmed = v.tripped = false;
    v.kick_seq = 0;
    v.tape_mode = v.tape_latched ? 0 : -2;  // (a re-created device: the tape latched stays latched, cutting nothing yet)
    v.host_ok = 0;
    v.vk_wait_off = false;
    // (J2 P1: a re-created device starts without a waiter; the old one was joined by HgDisarm)
    v.waiter_started = v.waiter_in_cv = v.waiter_off = false;
    v.w_seen = 0;
    for (int i = 0; i < quest_hg::Pred::kN; ++i) {
      v.w_g[i] = 0;
      v.w_ns[i] = 0;
    }
    v.b2_refused[0] = 0;
    v.win.Reset();
    v.valve.Reset();
  }
  v.queues.store(-1, std::memory_order_relaxed);
  v.rec_queue.store(0, std::memory_order_relaxed);
  {  // Stage B: the tape's aux pools (the recorder queue's family = the SDK graphics family) and census timestamps
    double period = 0.0;
    const auto properties = s.vk_gipa && s.vk_instance ? reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
                                                             s.vk_gipa(s.vk_instance, "vkGetPhysicalDeviceProperties"))
                                                       : nullptr;
    if (properties && s.physical) {
      VkPhysicalDeviceProperties p{};
      properties(s.physical, &p);
      period = double(p.limits.timestampPeriod);
    }
    quest_stereo::HgTapeDevice(s.family, period);
  }
  v.installed.store(true, std::memory_order_release);
  v.armed.store(true, std::memory_order_release);
  const int mode0 = v.cfg.mode;  // (before the pump starts: its first tick may rewrite v.cfg)
  v.pump = std::thread(HgPumpLoop);
  QLOG(ANDROID_LOG_WARN,
       "XR hgate installed: mode %d (%s), vkQueueSubmit wrapped innermost (D0 outer %s); recorder frames pass "
       "through until the recorder and XR-1 queues are known",
       mode0, quest_hg::ChunksForMode(mode0) ? "Stage B, tape chunks" : "Stage A, K 1",
       d0_outer ? "yes" : "no");
}

// DtRecFrameBegin (the recorder thread): the frame's logical command buffer.
void HgNoteFrame(uint64_t command_buffer) {
  HgDev& v = HgD();
  if (v.installed.load(std::memory_order_relaxed)) v.frames.Note(command_buffer);
}
// EndGuestCopy of a submitted ring copy: XR-1's VkQueue (the "queues same" check).
void HgNoteXr1Queue(uint64_t queue) {
  HgDev& v = HgD();
  if (!queue || v.xr1_queue.load(std::memory_order_relaxed)) return;
  uint64_t expected = 0;
  v.xr1_queue.compare_exchange_strong(expected, queue, std::memory_order_acq_rel);
}
// DtRecTryRead (D0 on): a recorder frame's GPU begin (mapped mono ns). The one-shot line when it is the first gate's.
void HgNoteRecGpu(uint32_t token, int64_t begin_mono) {
  HgDev& v = HgD();
  if (!token || !begin_mono || v.first_logged.load(std::memory_order_relaxed)) return;
  if (token != v.first_token.load(std::memory_order_relaxed)) return;
  const int64_t rel = v.first_release_ns.load(std::memory_order_acquire);
  if (!rel || v.first_logged.exchange(true)) return;
  char line[192];
  quest_hg::FormatFirst(line, sizeof(line), v.first_g.load(), (rel - v.first_submit_ns.load()) / 1000,
                        std::max<int64_t>(0, begin_mono - rel) / 1000);
  QLOG(ANDROID_LOG_WARN, "%s", line);
}

// BeforeDestroyDevice, before the device idle wait: every reserved gate signalled, the pump joined, the hook passes
// everything through from here on.
void HgDisarm(VkDevice device) {
  HgDev& v = HgD();
  if (!v.installed.load(std::memory_order_acquire) || device != v.device) return;
  {
    std::lock_guard<std::mutex> lock(v.m);
    v.armed.store(false, std::memory_order_release);
    v.disarmed = true;
    v.stop = true;
    if (v.tape_latched) HgTapeConfigLocked();  // (Stage B: no cuts; a frame cut already still goes plain)
    HgReleaseAllLocked(quest_hg::kRFlush, HgNow());
    if (!v.one491 && v.pump_in_vk) {
      v.pump_in_vk = false;  // the pump's second block must not wait past this kick
      VkSemaphoreSignalInfo kick{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
      kick.semaphore = v.kick_tl;
      kick.value = ++v.kick_seq;
      v.SignalSemaphore(v.device, &kick);
    }
    v.cv.notify_all();
    v.wcv.notify_all();  // (J2 P1: the waiter, parked or back from its <= 200 ms wait, sees stop)
  }
  if (v.pump.joinable()) v.pump.join();
  if (v.waiter.joinable()) v.waiter.join();  // (after the pump: only the pump starts it)
}
// BeforeDestroyDevice, after the idle wait: the semaphores (no batch references them any more).
void HgDeviceDestroyed(VkDevice device) {
  HgDev& v = HgD();
  if (!v.installed.load(std::memory_order_acquire) || device != v.device) return;
  for (VkSemaphore* sem : {&v.gate_tl, &v.prog_tl, &v.kick_tl, &v.mid.sem}) {
    if (*sem && v.DestroySemaphore) v.DestroySemaphore(device, *sem, nullptr);
    *sem = VK_NULL_HANDLE;
  }
  v.frames.Clear();
  v.xr1_queue.store(0, std::memory_order_relaxed);
  if (v.tape_latched) quest_stereo::HgTapeDeviceGone();  // (Stage B: the aux / query pools of this device)
  v.device = VK_NULL_HANDLE;
  v.installed.store(false, std::memory_order_release);  // (a re-created device is wrapped anew by its DtWrapDevice)
}
// end of embedded xr_hgate.inc  // D2: the host gate, XR-2 between recorder batches (debug.gta4.xr_hgate; unset: nothing)

// D1 [7a]: the side effects of one finished XR-1 write (quest_dl::FinishSlotWrite runs them in this order), shared
// by UpdateFinishedWrites and the D1 reap of an in-flight pick (xr_dl_presenter.inc DlReapSlot).
struct SlotWriteOps {
  int64_t StampGpu(const Slot& slot) {
    return g_m29_stages.load(std::memory_order_relaxed) ? M29Stamp(slot.pose.serial, kM29TGpu) : 0;
  }
  void TsGuestFinished(int index) { XrTsGuestFinished(index); }  // Nothing unless a pair is pending
  void DlXr1Finished(Slot& slot, int index) {
    if (slot.dl_signal) [[unlikely]] DlNoteXr1End(slot, index);  // The allowance's XR-1 end ticks
  }
  void DtXr1Gpu(const Slot& slot, int index, int64_t gpu_seen) {
    if (DtOn()) [[unlikely]] quest_xr::DtXr1Gpu(slot, index, gpu_seen);  // D0 (xr_dtrace_dev.inc)
  }
  void TsXr1Latency(uint64_t submit_ns) { XrTsXr1Latency(submit_ns); }  // Nothing unless the copy was timed
  // The presenter's XR-only paints release their guest image references by it. G3 (4.3 step
  // 5): a real atomic max (the XR thread raises it outside ring_mutex too).
  void TicketMax(uint64_t ticket) { AtomicMaxU64(S().copy_done_ticket, ticket); }
};

// Ring mutex held: blits that finished become ready.
void UpdateFinishedWrites() {
  State& s = S();
  SlotWriteOps ops;
  for (Slot& slot : s.slots) {
    quest_dl::PollWriting(
        slot, int(&slot - s.slots.data()),
        [&] { return s.vk.GetFenceStatus(s.device, slot.fence) == VK_SUCCESS; }, ops);
  }
  G3UpdateTickets();  // Writes whose timeline value was reached (nothing when none is pending)
}

// ------------------------------------------------------------- XR thread --

struct Xr {
  PFN_xrCreateSession CreateSession = nullptr;
  PFN_xrDestroySession DestroySession = nullptr;
  PFN_xrCreateReferenceSpace CreateReferenceSpace = nullptr;
  PFN_xrDestroySpace DestroySpace = nullptr;
  PFN_xrEnumerateSwapchainFormats EnumerateSwapchainFormats = nullptr;
  PFN_xrCreateSwapchain CreateSwapchain = nullptr;
  PFN_xrDestroySwapchain DestroySwapchain = nullptr;
  PFN_xrEnumerateSwapchainImages EnumerateSwapchainImages = nullptr;
  PFN_xrAcquireSwapchainImage AcquireSwapchainImage = nullptr;
  PFN_xrWaitSwapchainImage WaitSwapchainImage = nullptr;
  PFN_xrReleaseSwapchainImage ReleaseSwapchainImage = nullptr;
  PFN_xrPollEvent PollEvent = nullptr;
  PFN_xrBeginSession BeginSession = nullptr;
  PFN_xrEndSession EndSession = nullptr;
  PFN_xrWaitFrame WaitFrame = nullptr;
  PFN_xrBeginFrame BeginFrame = nullptr;
  PFN_xrEndFrame EndFrame = nullptr;
  PFN_xrGetVulkanGraphicsRequirements2KHR GetVulkanGraphicsRequirements2 = nullptr;
  PFN_xrCreateVulkanInstanceKHR CreateVulkanInstance = nullptr;
  PFN_xrGetVulkanGraphicsDevice2KHR GetVulkanGraphicsDevice2 = nullptr;
  PFN_xrCreateVulkanDeviceKHR CreateVulkanDevice = nullptr;
  PFN_xrPerfSettingsSetPerformanceLevelEXT PerfSettingsSetPerformanceLevel = nullptr;
  PFN_xrSetAndroidApplicationThreadKHR SetAndroidApplicationThread = nullptr;  // Q3S THR (null: off)
  PFN_xrStringToPath StringToPath = nullptr;
  PFN_xrCreateActionSet CreateActionSet = nullptr;
  PFN_xrDestroyActionSet DestroyActionSet = nullptr;
  PFN_xrCreateAction CreateAction = nullptr;
  PFN_xrSuggestInteractionProfileBindings SuggestInteractionProfileBindings = nullptr;
  PFN_xrAttachSessionActionSets AttachSessionActionSets = nullptr;
  PFN_xrSyncActions SyncActions = nullptr;
  PFN_xrGetActionStateBoolean GetActionStateBoolean = nullptr;
  PFN_xrGetActionStateFloat GetActionStateFloat = nullptr;
  PFN_xrGetActionStateVector2f GetActionStateVector2f = nullptr;
  PFN_xrApplyHapticFeedback ApplyHapticFeedback = nullptr;
  PFN_xrLocateSpace LocateSpace = nullptr;
  PFN_xrCreateActionSpace CreateActionSpace = nullptr;  // VR hands
  PFN_xrLocateViews LocateViews = nullptr;
  PFN_xrStopHapticFeedback StopHapticFeedback = nullptr;
};
Xr& X() {
  static Xr xr;
  return xr;
}

bool LoadSessionFunctions() {
  Xr& x = X();
  bool ok = true;
#define QXR_XR(name) ok &= XrLoad("xr" #name, x.name)
  QXR_XR(CreateSession);
  QXR_XR(DestroySession);
  QXR_XR(CreateReferenceSpace);
  QXR_XR(DestroySpace);
  QXR_XR(EnumerateSwapchainFormats);
  QXR_XR(CreateSwapchain);
  QXR_XR(DestroySwapchain);
  QXR_XR(EnumerateSwapchainImages);
  QXR_XR(AcquireSwapchainImage);
  QXR_XR(WaitSwapchainImage);
  QXR_XR(ReleaseSwapchainImage);
  QXR_XR(PollEvent);
  QXR_XR(BeginSession);
  QXR_XR(EndSession);
  QXR_XR(WaitFrame);
  QXR_XR(BeginFrame);
  QXR_XR(EndFrame);
  QXR_XR(StringToPath);
  QXR_XR(CreateActionSet);
  QXR_XR(DestroyActionSet);
  QXR_XR(CreateAction);
  QXR_XR(SuggestInteractionProfileBindings);
  QXR_XR(AttachSessionActionSets);
  QXR_XR(SyncActions);
  QXR_XR(GetActionStateBoolean);
  QXR_XR(GetActionStateFloat);
  QXR_XR(GetActionStateVector2f);
  QXR_XR(ApplyHapticFeedback);
  QXR_XR(LocateSpace);
  QXR_XR(CreateActionSpace);
  QXR_XR(LocateViews);
  QXR_XR(StopHapticFeedback);
#undef QXR_XR
  if (S().perf_settings) {
    XrLoad("xrPerfSettingsSetPerformanceLevelEXT", x.PerfSettingsSetPerformanceLevel);
  }
  if (S().thread_settings) XrLoad("xrSetAndroidApplicationThreadKHR", x.SetAndroidApplicationThread);  // Q3S THR
  return ok;
}

// XInput button bits.
constexpr uint16_t kDpadUp = 0x0001, kDpadDown = 0x0002, kDpadLeft = 0x0004, kDpadRight = 0x0008,
                   kStart = 0x0010, kBack = 0x0020, kLeftThumb = 0x0040, kRightThumb = 0x0080,
                   kLeftShoulder = 0x0100, kRightShoulder = 0x0200, kA = 0x1000, kB = 0x2000,
                   kX = 0x4000, kY = 0x8000;

static_assert(kDriveOwnGrips == quest_drive_grip::kOwnGrips && kDriveHandbrakeRB == quest_drive_grip::kHandbrakeRB &&
                  kB == quest_drive_grip::kPadB && kLeftShoulder == quest_drive_grip::kPadLB,
              "C1: quest_head.h / quest_drive_grip.h pad flags");
static_assert(quest_frontend_pad::kA == kA && quest_frontend_pad::kB == kB && quest_frontend_pad::kX == kX &&
                  quest_frontend_pad::kY == kY && quest_frontend_pad::kLB == kLeftShoulder &&
                  quest_frontend_pad::kRB == kRightShoulder && quest_frontend_pad::kL3 == kLeftThumb &&
                  quest_frontend_pad::kR3 == kRightThumb && quest_frontend_pad::kStart == kStart &&
                  quest_frontend_pad::kBack == kBack && quest_frontend_pad::kDpadUp == kDpadUp &&
                  quest_frontend_pad::kDpadDown == kDpadDown && quest_frontend_pad::kDpadLeft == kDpadLeft &&
                  quest_frontend_pad::kDpadRight == kDpadRight,
              "VR-MENU-NAV: quest_frontend_pad.h XInput bits");
// driving: the wheel's override as the pad sees it (all off when older than 250 ms).
int64_t SteadyMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
// (quest_hand_inject.h): the scripted Touch controllers. The XR thread reads the prop (500 ms, LaunchBaseline), latches
// the head yaw at the start and replaces the located grip poses; TouchPad::Read samples the same script at its own time
// for the grip / trigger analogs and the left stick. One script at a time; index -1 = the real controllers.
struct HandInjectLive {
  std::atomic<int> script{-1};
  std::atomic<int64_t> start_ms{0};
  std::atomic<float> yaw{0.0f};
  std::atomic<bool> yaw_set{false};
};
HandInjectLive& HandInject() {
  static HandInjectLive live;
  return live;
}
// The script's state now (false: none / over).
bool HandInjectSample(int64_t now_ms, quest_hand_inject::Sample* out) {
  HandInjectLive& live = HandInject();
  const int i = live.script.load(std::memory_order_acquire);
  if (i < 0 || i >= int(quest_hand_inject::Scripts().size())) return false;
  *out = quest_hand_inject::At(quest_hand_inject::Scripts()[size_t(i)], now_ms - live.start_ms.load(std::memory_order_relaxed));
  // In the phases "pickup_reach" / "pickup" the RIGHT hand goes where the weapon lies (as a player looks and reaches):
  // kSeekAboveM over its grip point, while the holsters published it < 600 ms ago. Where a dropped weapon lies varies
  // by run (..c17l: x -0.11..+0.60, z -0.73..-0.23 m), a fixed script point missed the ground radius.
  const int64_t seek_age = now_ms - g_hand_seek_ms.load(std::memory_order_acquire);
  if (out->active && out->valid[1] && out->phase && std::strncmp(out->phase, "pickup", 6) == 0 && seek_age >= 0 &&
      seek_age < 600) {
    out->pos[1] = {g_hand_seek[0].load(std::memory_order_relaxed),
                   g_hand_seek[1].load(std::memory_order_relaxed) + quest_hand_inject::kSeekAboveM,
                   g_hand_seek[2].load(std::memory_order_relaxed)};
    out->seek = true;
  }
  return out->active;
}
void DriveState(bool* on, float* left_x, uint32_t* flags) {
  State& s = S();
  const int64_t age = SteadyMs() - s.drive_ms.load(std::memory_order_acquire);
  const bool fresh = age >= 0 && age < 250;
  *on = fresh && s.drive_on.load(std::memory_order_relaxed);
  *left_x = *on ? s.drive_left_x.load(std::memory_order_relaxed) : 0.0f;
  *flags = fresh ? s.drive_flags.load(std::memory_order_relaxed) : 0u;
}
// The support hand's flags (0 when older than 250 ms or never set: vr_arm_2h 0).
uint32_t SupportGripFlags() {
  State& s = S();
  const int64_t age = SteadyMs() - s.support_ms.load(std::memory_order_acquire);
  return age >= 0 && age < 250 ? s.support_flags.load(std::memory_order_relaxed) : 0u;
}

// Vr-scope: the pad's LT (aim) is withheld while the scope lens is on a VR-held sniper (xr_scope_logic.h).
bool ScopeWithholdsAim(int64_t now_ms) {
  State& s = S();
  return quest_scope::WithholdAim(s.scope_lt_gate.load(std::memory_order_relaxed), false,
                                  s.scope_type.load(std::memory_order_relaxed),
                                  s.scope_hand.load(std::memory_order_relaxed),
                                  now_ms - s.scope_ms.load(std::memory_order_acquire));
}
// WPN P1: the hands whose grip the holsters own (0 when older than 250 ms or never set: HOLSTERS OFF).
uint32_t HolsterGripMask() {
  State& s = S();
  const int64_t age = SteadyMs() - s.holster_ms.load(std::memory_order_acquire);
  return age >= 0 && age < 250 ? s.holster_mask.load(std::memory_order_relaxed) & 15u : 0u;
}

// Touch controllers -> Xbox 360 pad (see quest_xr.h for the layout).
class TouchPad {
 public:
  bool Create(XrSession session) {
    Xr& x = X();
    const XrInstance instance = S().instance;
    XrActionSetCreateInfo set_info{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strcpy(set_info.actionSetName, "gamepad");
    std::strcpy(set_info.localizedActionSetName, "Gamepad");
    if (XR_FAILED(x.CreateActionSet(instance, &set_info, &set_))) return false;
    std::vector<XrActionSuggestedBinding> bindings;
    for (Binding& binding : bindings_) {
      XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
      std::strcpy(info.actionName, binding.name);
      std::strcpy(info.localizedActionName, binding.name);
      info.actionType = binding.type;
      XrPath path = XR_NULL_PATH;
      if (XR_FAILED(x.CreateAction(set_, &info, &binding.action)) ||
          XR_FAILED(x.StringToPath(instance, binding.path, &path))) {
        QLOG(ANDROID_LOG_ERROR, "Touch action %s failed", binding.name);
        return false;
      }
      bindings.push_back({binding.action, path});
    }
    // debug.gta4.xr_aim_pose 1, read once here, adds the aim pose actions (measurement only: the aim forward in the
    // grip frame, logged; nothing uses it). 0 / unset: the action set and the suggested bindings are the previous ones.
    {
      char text[PROP_VALUE_MAX] = {};
      aim_on_ = __system_property_get("debug.gta4.xr_aim_pose", text) > 0 && text[0] == '1';
    }
    if (aim_on_) {
      for (Binding& binding : aim_bindings_) {
        XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
        std::strcpy(info.actionName, binding.name);
        std::strcpy(info.localizedActionName, binding.name);
        info.actionType = binding.type;
        XrPath path = XR_NULL_PATH;
        if (XR_FAILED(x.CreateAction(set_, &info, &binding.action)) ||
            XR_FAILED(x.StringToPath(instance, binding.path, &path))) {
          QLOG(ANDROID_LOG_ERROR, "Touch action %s failed", binding.name);
          return false;
        }
        bindings.push_back({binding.action, path});
      }
    }
    XrInteractionProfileSuggestedBinding suggested{
        XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    if (XR_FAILED(x.StringToPath(instance, "/interaction_profiles/oculus/touch_controller",
                                 &suggested.interactionProfile))) {
      return false;
    }
    suggested.countSuggestedBindings = uint32_t(bindings.size());
    suggested.suggestedBindings = bindings.data();
    XrResult r = x.SuggestInteractionProfileBindings(instance, &suggested);
    if (XR_FAILED(r)) {
      QLOG(ANDROID_LOG_ERROR, "Touch bindings rejected: %d", r);
      return false;
    }
    XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attach.countActionSets = 1;
    attach.actionSets = &set_;
    r = x.AttachSessionActionSets(session, &attach);
    if (XR_FAILED(r)) {
      QLOG(ANDROID_LOG_ERROR, "xrAttachSessionActionSets failed: %d", r);
      return false;
    }
    session_ = session;
    // Grip pose spaces for the VR hands.
    if (x.CreateActionSpace) {
      for (int hand = 0; hand < 2; ++hand) {
        XrActionSpaceCreateInfo space{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        space.action = bindings_[kLGripPose + hand].action;
        space.poseInActionSpace.orientation.w = 1.0f;
        if (XR_FAILED(x.CreateActionSpace(session, &space, &hand_space_[hand])))
          hand_space_[hand] = XR_NULL_HANDLE;
      }
      if (aim_on_) {
        int created = 0;
        for (int hand = 0; hand < 2; ++hand) {
          XrActionSpaceCreateInfo space{XR_TYPE_ACTION_SPACE_CREATE_INFO};
          space.action = aim_bindings_[hand].action;
          space.poseInActionSpace.orientation.w = 1.0f;
          if (XR_FAILED(x.CreateActionSpace(session, &space, &aim_space_[hand]))) aim_space_[hand] = XR_NULL_HANDLE;
          else ++created;
        }
        QLOG(ANDROID_LOG_WARN, "aim pose created %d bound %d", created, int(bindings.size()));
      }
    }
    QLOG(ANDROID_LOG_INFO, "Touch controllers mapped to the pad (%zu actions)", bindings.size());
    return true;
  }

  // XR thread, once per frame.
  void Poll(bool focused) {
    PadState state;
    const bool active = focused && session_ != XR_NULL_HANDLE && Sync();
    if (active) {
      state = Read();
    } else {
      for (int hand = 0; hand < 2; ++hand) {  // No stale squeeze reaches the wheel
        S().grip[hand].store(0.0f, std::memory_order_relaxed);
        S().trigger[hand].store(0.0f, std::memory_order_relaxed);
      }
    }
    Publish(state);
    Rumble(active && state.connected);
  }

 private:
  enum Index { kBtnA, kBtnB, kBtnX, kBtnY, kMenu, kL3, kR3, kLGrip, kRGrip, kLTrig, kRTrig,
               kLStick, kRStick, kHapticLeft, kHapticRight, kLGripPose, kRGripPose, kCount };

  // The game's rumble motors (XInput SetState): left (low frequency) motor on
  // the left controller, right motor on the right one. Re-applied every
  // 40 ms while running (100 ms pulses), stopped when the motor stops.
  void Rumble(bool active) {
    Xr& x = X();
    if (!x.ApplyHapticFeedback) return;
    const uint32_t motors = S().rumble.load(std::memory_order_relaxed);
    const uint16_t speed[2] = {uint16_t(motors >> 16), uint16_t(motors & 0xFFFF)};
    const auto now = std::chrono::steady_clock::now();
    for (int hand = 0; hand < 2; ++hand) {
      XrHapticActionInfo info{XR_TYPE_HAPTIC_ACTION_INFO};
      info.action = bindings_[kHapticLeft + hand].action;
      // A pulse asked for by the game side (Pulse(): wheel grab) plays over the game's rumble for its duration; the
      // rumble below resumes after it.
      {
        const uint32_t seq = S().pulse_seq[hand].load(std::memory_order_acquire);
        if (seq != pulse_seen_[hand]) {
          pulse_seen_[hand] = seq;
          const float pa = std::clamp(S().pulse_amplitude[hand].load(std::memory_order_relaxed), 0.0f, 1.0f);
          const int pms = std::clamp(S().pulse_ms[hand].load(std::memory_order_relaxed), 1, 1000);
          if (active && pa > 0.0f) {
            XrHapticVibration vibration{XR_TYPE_HAPTIC_VIBRATION};
            vibration.amplitude = pa;
            vibration.duration = XrDuration(pms) * 1000000;
            vibration.frequency = XR_FREQUENCY_UNSPECIFIED;
            x.ApplyHapticFeedback(session_, &info, reinterpret_cast<const XrHapticBaseHeader*>(&vibration));
            pulse_until_[hand] = now + std::chrono::milliseconds(pms);
          }
        }
        if (now < pulse_until_[hand]) continue;
      }
      const float amplitude = active ? float(speed[hand]) / 65535.0f : 0.0f;
      if (amplitude > 0.02f) {
        if (now >= haptic_next_[hand] || std::fabs(amplitude - haptic_amplitude_[hand]) > 0.1f) {
          XrHapticVibration vibration{XR_TYPE_HAPTIC_VIBRATION};
          vibration.amplitude = amplitude;
          vibration.duration = 100000000;  // 100 ms
          vibration.frequency = XR_FREQUENCY_UNSPECIFIED;
          x.ApplyHapticFeedback(session_, &info,
                                reinterpret_cast<const XrHapticBaseHeader*>(&vibration));
          haptic_next_[hand] = now + std::chrono::milliseconds(40);
          haptic_amplitude_[hand] = amplitude;
        }
      } else if (haptic_amplitude_[hand] > 0.0f) {
        if (x.StopHapticFeedback) x.StopHapticFeedback(session_, &info);
        haptic_amplitude_[hand] = 0.0f;
      }
    }
  }
  std::chrono::steady_clock::time_point haptic_next_[2]{};
  float haptic_amplitude_[2] = {0.0f, 0.0f};
  uint32_t pulse_seen_[2] = {0u, 0u};                    // Last Pulse() sequence applied
  std::chrono::steady_clock::time_point pulse_until_[2]{};
  quest_drive_grip::GripOwner drive_grip_[2];             // Does this squeeze belong to the wheel
  bool c1_grip_prev_[2] = {false, false};                 // C1: grip press edge (log)
  quest_drive_grip::PadRoute pad_route_;                  // the menu reads real buttons (C1 remaps after)
  quest_menu_logic::TriggerCarry menu_trigger_carry_;     // VR MENU 2: a menu trigger reaches the game after its release
  struct Binding {
    const char* name;
    const char* path;
    XrActionType type;
    XrAction action;
  };

  bool Sync() {
    XrActiveActionSet active{set_, XR_NULL_PATH};
    XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
    sync.countActiveActionSets = 1;
    sync.activeActionSets = &active;
    return X().SyncActions(session_, &sync) == XR_SUCCESS;
  }
  bool Bool(Index index, bool* active = nullptr) {
    XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
    info.action = bindings_[index].action;
    XrActionStateBoolean state{XR_TYPE_ACTION_STATE_BOOLEAN};
    if (XR_FAILED(X().GetActionStateBoolean(session_, &info, &state))) return false;
    if (active) *active = state.isActive;
    return state.isActive && state.currentState;
  }
  float Float(Index index, bool* active = nullptr) {
    XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
    info.action = bindings_[index].action;
    XrActionStateFloat state{XR_TYPE_ACTION_STATE_FLOAT};
    if (XR_FAILED(X().GetActionStateFloat(session_, &info, &state))) return 0.0f;
    if (active) *active = state.isActive;
    return state.isActive ? state.currentState : 0.0f;
  }
  XrVector2f Vector(Index index) {
    XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
    info.action = bindings_[index].action;
    XrActionStateVector2f state{XR_TYPE_ACTION_STATE_VECTOR2F};
    if (XR_FAILED(X().GetActionStateVector2f(session_, &info, &state)) || !state.isActive) {
      return {0.0f, 0.0f};
    }
    return state.currentState;
  }
  static int16_t Axis(float value) {
    value = std::max(-1.0f, std::min(1.0f, value));
    return int16_t(value * 32767.0f);
  }
  // debug.gta4.touch_inject <hex XInput mask>: A / B / X / Y as if pressed on the controllers (before every remap; pad_inject
  // comes after them).
  static uint16_t TouchInject() {
    static int64_t next = 0;
    static uint16_t mask = 0;
    const int64_t now = SteadyMs();
    if (now >= next) {
      next = now + 100;
      char text[PROP_VALUE_MAX] = {};
      mask = __system_property_get("debug.gta4.touch_inject", text) > 0 ? uint16_t(std::strtoul(text, nullptr, 16)) : 0;
    }
    return mask;
  }
  static uint8_t Trigger(float value) {
    return uint8_t(std::max(0.0f, std::min(1.0f, value)) * 255.0f + 0.5f);
  }

  // VR-HUD3 B: the frontend (pause menu / loading screen) is up -> raw sticks (xr_theater_logic.h RawSticks).
  // debug.gta4.vr_menu_raw_sticks 0 = the old path (read once a second). Logs every change (XR thread only).
  bool RawSticksNow() {
    const int64_t now = quest_hud::SteadyMs();
    if (now >= raw_next_read_ms_) {
      raw_next_read_ms_ = now + 1000;
      char text[PROP_VALUE_MAX] = {};
      raw_enabled_ = !(__system_property_get("debug.gta4.vr_menu_raw_sticks", text) > 0 && text[0] == '0');
    }
    const quest_theater::GuestFlags f =
        quest_theater::ReadFlags(quest_theater::g_base.load(std::memory_order_acquire));
    raw_flags_ = f;  // VR-MENU-NAV: MenuPadNow reads the same sample
    const bool raw = raw_enabled_ && quest_theater::RawSticks(f);
    if (raw != raw_last_) {
      raw_last_ = raw;
      ++raw_changes_;
      QLOG(ANDROID_LOG_WARN, "XR sticks: %s (pause vis %d tr %u loading %d, enabled %d, change %u, head_rel %d off %.1f deg)",
           raw ? "RAW (frontend)" : "game remaps", int(f.pause_visible), f.transition, int(f.loading), int(raw_enabled_),
           raw_changes_, int(S().stick_head_relative.load(std::memory_order_relaxed)),
           S().stick_offset.load(std::memory_order_relaxed) * 57.29578f);
    }
    return raw;
  }
  int64_t raw_next_read_ms_ = 0;
  bool raw_enabled_ = true, raw_last_ = false;
  uint32_t raw_changes_ = 0;
  quest_theater::GuestFlags raw_flags_{};

  // VR-MENU-NAV (quest_frontend_pad.h): is the game's own menu up (the XR read above: pause visible / loading, or the game
  // thread's upstream frontend_active, fresh 250 ms)? debug.gta4.vr_menu_pad 0 = the old path (read once a second).
  // Every change is logged (XR thread only; human rate): "XR menu pad: FRONTEND ON|OFF ...".
  quest_frontend_pad::Frontend MenuPadNow(bool* route) {
    const int64_t now = quest_hud::SteadyMs();
    if (now >= menu_pad_next_read_ms_) {
      menu_pad_next_read_ms_ = now + 1000;
      char text[PROP_VALUE_MAX] = {};
      menu_pad_enabled_ = !(__system_property_get("debug.gta4.vr_menu_pad", text) > 0 && text[0] == '0');
    }
    const quest_theater::GuestFlags& f = raw_flags_;
    const uint32_t game = GameFrontendWord();
    const quest_frontend_pad::Frontend fe =
        quest_frontend_pad::Decide(quest_theater::RawSticks(f), f.pause_visible, f.screen, game);
    *route = fe.on && menu_pad_enabled_;
    if (fe.on != menu_pad_last_.on || fe.map != menu_pad_last_.map || *route != menu_pad_route_last_) {
      QLOG(ANDROID_LOG_WARN,
           "XR menu pad: FRONTEND %s map %d route %d (enabled %d) | xr: pause vis %d tr %u loading %d screen %u | game: fe %d "
           "map %d pause %d screen %u age %lld ms",
           fe.on ? "ON" : "OFF", int(fe.map), int(*route), int(menu_pad_enabled_), int(f.pause_visible), f.transition,
           int(f.loading), f.screen, int((game & quest_frontend_pad::kGameFrontend) != 0),
           int((game & quest_frontend_pad::kGameMap) != 0), int((game & quest_frontend_pad::kGamePause) != 0), game >> 8,
           (long long)GameFrontendAgeMs());
      menu_pad_last_ = fe;
      menu_pad_route_last_ = *route;
    }
    return fe;
  }
  int64_t menu_pad_next_read_ms_ = 0;
  bool menu_pad_enabled_ = true, menu_pad_route_last_ = false;
  quest_frontend_pad::Frontend menu_pad_last_{};
  quest_frontend_pad::FrontendRoute menu_route_;
  // the 2 s line while the route sends the menu pad: what the game got and what the gameplay rules would have changed
  struct MenuPadStats {
    uint64_t grips_unmasked = 0, remaps_skipped = 0, triggers_kept = 0, nav_logs = 0;
    int64_t next_log_ms = 0, nav_window_ms = 0;
    uint32_t nav_in_window = 0;
  } menu_stats_;
  void MenuPadLog(const quest_frontend_pad::MenuPad& real, const PadState& sent, quest_frontend_pad::Frontend fe) {
    namespace fp = quest_frontend_pad;
    const int64_t now = quest_hud::SteadyMs();
    // one line per new direction of the left stick (human rate; at most 10 per second)
    if (menu_route_.dir_changed && menu_route_.last_dir != fp::Dir::None) {
      if (now - menu_stats_.nav_window_ms >= 1000) {
        menu_stats_.nav_window_ms = now;
        menu_stats_.nav_in_window = 0;
      }
      if (++menu_stats_.nav_in_window <= 10) {
        ++menu_stats_.nav_logs;
        QLOG(ANDROID_LOG_WARN, "XR menu nav: %s (stick %.2f %.2f -> game %d %d) screen %u", fp::kDirNames[unsigned(menu_route_.last_dir)],
             real.lx, real.ly, int(sent.left_x), int(sent.left_y), raw_flags_.screen);
      }
    }
    if (now < menu_stats_.next_log_ms) return;
    menu_stats_.next_log_ms = now + 2000;
    const auto& n = menu_route_.nav.c;
    QLOG(ANDROID_LOG_WARN,
         "XR menu pad: screen %u map %d | game btn %04x lt %u rt %u L %d %d R %d %d (real L %.2f %.2f R %.2f %.2f btn %04x) | "
         "nav %s engages %llu U%llu D%llu L%llu R%llu switches %llu releases %llu blocked %llu | entry masks %llu held "
         "%04x lt %d rt %d masked polls %llu | gameplay rules skipped: grips %llu A/B remaps %llu triggers %llu vr hooks %u | "
         "polls %llu map %llu",
         raw_flags_.screen, int(fe.map), sent.buttons, sent.left_trigger, sent.right_trigger, int(sent.left_x),
         int(sent.left_y), int(sent.right_x), int(sent.right_y), real.lx, real.ly, real.rx, real.ry, real.buttons,
         fp::kDirNames[unsigned(menu_route_.nav.dir())], (unsigned long long)n.engages, (unsigned long long)n.dir[1],
         (unsigned long long)n.dir[2], (unsigned long long)n.dir[3], (unsigned long long)n.dir[4],
         (unsigned long long)n.switches, (unsigned long long)n.releases, (unsigned long long)menu_route_.blocked_polls,
         (unsigned long long)menu_route_.mask.entries, menu_route_.mask.held, int(menu_route_.mask.lt),
         int(menu_route_.mask.rt), (unsigned long long)menu_route_.mask.masked_polls,
         (unsigned long long)menu_stats_.grips_unmasked, (unsigned long long)menu_stats_.remaps_skipped,
         (unsigned long long)menu_stats_.triggers_kept, S().vr_hooks_skipped.load(std::memory_order_relaxed),
         (unsigned long long)menu_route_.polls, (unsigned long long)menu_route_.map_polls);
  }

  PadState Read() {
    PadState pad;
    // VR-HUD3 B / VR-MENU-NAV: the game's frontend (pause menu / loading screen) from one read of the guest flags; route =
    // the plain menu pad below (quest_frontend_pad.h), raw_sticks = the old VR-HUD3 raw-stick path (its own lever / log).
    const bool raw_sticks = RawSticksNow();
    bool route = false;
    const quest_frontend_pad::Frontend fe = MenuPadNow(&route);
    S().menu_route.store(route, std::memory_order_relaxed);
    bool left_active = false, right_active = false;
    float left_trigger = Float(kLTrig, &left_active), right_trigger = Float(kRTrig, &right_active);
    pad.left_trigger = Trigger(left_trigger);
    pad.right_trigger = Trigger(right_trigger);
    // pad.connected: below, with the stick injection (quest_stick::PadConnected; without it = left_active || right_active)
    float left_grip = Float(kLGrip), right_grip = Float(kRGrip);
    {
      // C1 unattended tests: setprop debug.gta4.grip_inject "<left> <right>" (0..1) replaces both grip analogs (read
      // twice a second; empty = off), as the stick injection below does for the stick. A value already set at the first
      // read after the start is ignored until it changes (quest_test_prop.h LaunchBaseline).
      static int64_t next_read = 0;
      static float inject[2] = {0.0f, 0.0f};
      static bool injecting = false;
      static quest_test_prop::LaunchBaseline base;
      const int64_t ms = SteadyMs();
      if (ms >= next_read) {
        next_read = ms + 500;
        char text[PROP_VALUE_MAX] = {};
        if (__system_property_get("debug.gta4.grip_inject", text) <= 0) text[0] = 0;
        const std::string v = base.Filter(text);
        if (base.IgnoredNow())
          QLOG(ANDROID_LOG_WARN, "baseline: grip_inject '%s' was set before this launch - ignored (set a NEW value)", text);
        injecting = !v.empty() && std::sscanf(v.c_str(), "%f %f", &inject[0], &inject[1]) == 2;
      }
      if (injecting) {
        left_grip = std::clamp(inject[0], 0.0f, 1.0f);
        right_grip = std::clamp(inject[1], 0.0f, 1.0f);
      }
    }
    // (quest_hand_inject.h): the scripted controllers' grips / triggers (debug.gta4.xr_hand_script)
    quest_hand_inject::Sample hand_script;
    const bool hand_scripted = HandInjectSample(SteadyMs(), &hand_script);
    if (hand_scripted) {
      left_grip = hand_script.grip[0];
      right_grip = hand_script.grip[1];
      left_trigger = hand_script.trigger[0];
      right_trigger = hand_script.trigger[1];
      pad.left_trigger = Trigger(left_trigger);
      pad.right_trigger = Trigger(right_trigger);
    }
    // VR-MENU-NAV: the physical triggers of the menu pad (before the weapon / scope rules below change pad.*_trigger).
    const uint8_t phys_lt = pad.left_trigger, phys_rt = pad.right_trigger;
    // driving: the analog values for the wheel's grab latch (game thread). VR-MENU-NAV: neutral while the menu pad is
    // sent (no wheel grab, holster draw, throw or VR fire from a menu press).
    S().grip[0].store(route ? 0.0f : left_grip, std::memory_order_relaxed);
    S().grip[1].store(route ? 0.0f : right_grip, std::memory_order_relaxed);
    S().trigger[0].store(route ? 0.0f : left_trigger, std::memory_order_relaxed);
    S().trigger[1].store(route ? 0.0f : right_trigger, std::memory_order_relaxed);
    left_grip_ = left_grip > (left_grip_ ? 0.4f : 0.6f);
    right_grip_ = right_grip > (right_grip_ ? 0.4f : 0.6f);
    // VR-MENU-NAV: the grips as LB / RB with no gameplay owner (wheel / holsters / support hand) - the menu pad's shoulders.
    const uint16_t real_shoulders = uint16_t((left_grip_ ? kLeftShoulder : 0) | (right_grip_ ? kRightShoulder : 0));
    uint16_t buttons = 0;
    const uint16_t touch = TouchInject();  // unattended tests
    if (Bool(kBtnA) || (touch & kA)) buttons |= kA;
    if (Bool(kBtnB) || (touch & kB)) buttons |= kB;
    if (Bool(kBtnY) || (touch & kY)) buttons |= kY;
    if (Bool(kL3)) buttons |= kLeftThumb;
    if (Bool(kR3)) buttons |= kRightThumb;
    // driving: a grip that holds the steering wheel is not LB / RB (LB = handbrake in a car). A squeeze whose edge sees
    // BAND (the hand in the rim band with its latch able to grab) is claimed for the wheel until it grabs or can no
    // longer grab (then it is LB / RB again for the rest of the press); the game thread latches the grab a frame later,
    // so without the claim the grab leaked a short LB. quest_drive_grip.h GripOwner. No drive state (on foot, VR DRIVE
    // off, stale): unchanged.
    bool drive_on = false;
    float drive_x = 0.0f;
    uint32_t drive_flags = 0;
    DriveState(&drive_on, &drive_x, &drive_flags);
    {
      const bool down[2] = {left_grip_, right_grip_};
      const int64_t now_ms = SteadyMs();
      // The support hand on a two-handed weapon claims its squeeze the same way (0 = as before).
      const uint32_t grip_flags = drive_flags | SupportGripFlags();
      bool masked[2];
      // C1: the driver of a car with VR DRIVE = WHEEL (kDriveOwnGrips): no grip is ever LB / RB (SA).
      for (int hand = 0; hand < 2; ++hand)
        masked[hand] = quest_drive_grip::GripMasked(
            drive_grip_[hand].Update(down[hand], (grip_flags & (kDriveBandL << hand)) != 0,
                                     (grip_flags & (kDriveGrabL << hand)) != 0, now_ms),
            drive_flags);
      if (phone_grip_.Step(down[1], drive_flags)) masked[1] = true;  // the phone is in the right hand
      // WPN P1 HOLSTERS: on foot with HOLSTERS on, the grips draw / hold / put away weapons (RDR1): no LB / RB.
      const uint32_t holster_mask = HolsterGripMask();
      for (int hand = 0; hand < 2; ++hand)
        if (holster_mask & (1u << hand)) masked[hand] = true;
      // WPN P2: the weapon in the LEFT hand (holster bit 4): its trigger fires (RT), the right trigger aims (LT).
      if (holster_mask & 4u) std::swap(pad.left_trigger, pad.right_trigger);
      if (holster_mask & 8u) pad.left_trigger = pad.right_trigger = 0;  // WPN P3: the thrown pistol flies (no hand)
      // vr-scope (RDR1 GameXr.cpp vrNativeScopeParam: the stock scope off): a sniper in a VR hand gets the lens, so the
      // game's own full-screen scope (LT = aim -> its zoom camera) never starts; debug.gta4.vr_scope_native 1 keeps it.
      if (ScopeWithholdsAim(now_ms)) {
        if (pad.left_trigger) S().scope_withheld.fetch_add(1, std::memory_order_relaxed);
        pad.left_trigger = 0;
      }
      if (left_grip_ && !masked[0]) buttons |= kLeftShoulder;
      if (right_grip_ && !masked[1]) buttons |= kRightShoulder;
      // (C1's drive-by B -> LB and A -> handbrake: at the end, quest_drive_grip::PadRoute, after the VR menu read the real
      // buttons)
      // C1 proof (one line per grip press, human rate): where the press went.
      for (int hand = 0; hand < 2; ++hand) {
        if (down[hand] && !c1_grip_prev_[hand]) {
          QLOG(ANDROID_LOG_WARN, "C1 grip %c press: %s own=%d band=%d grab=%d drive_on=%d", hand ? 'R' : 'L',
               masked[hand] ? "masked (no LB/RB)" : (hand ? "RB" : "LB"), (drive_flags & kDriveOwnGrips) != 0,
               (grip_flags & (kDriveBandL << hand)) != 0, (grip_flags & (kDriveGrabL << hand)) != 0, int(drive_on));
          // WPN P1 proof (the parser reads the C1 line's exact format: a separate line)
          if (holster_mask & (1u << hand)) QLOG(ANDROID_LOG_WARN, "WPN grip %c press: holster (no LB/RB)", hand ? 'R' : 'L');
        }
        c1_grip_prev_[hand] = down[hand];
      }
    }
    const bool x_pressed = Bool(kBtnX) || (touch & kX);
    XrVector2f left = Vector(kLStick);
    XrVector2f right = Vector(kRStick);
    {
      // Unattended tests: setprop debug.gta4.stick_inject "<x> <y>" (-1..1)
      // replaces the left stick (read twice a second; empty = off).
      // VR parity C5: "<x> <y> <rx> <ry>" also replaces the right stick (the VR turn reads it through Sticks()).
      // VR parity C5: an injection in force also makes the pad connected, so the game reads the injected stick while
      // the Touch controllers sleep (quest_stick_inject.h; no prop = connected from the actions as before). A value
      // already set at the first read after the start is ignored until it changes (quest_test_prop.h
      // LaunchBaseline).
      static int64_t next_read = 0;
      static float inject[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      static int injecting = 0;  // values parsed: 0 off, 2 left only, 4 left + right
      static quest_test_prop::LaunchBaseline base;
      const int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now().time_since_epoch()).count();
      if (ms >= next_read) {
        next_read = ms + 500;
        char text[PROP_VALUE_MAX] = {};
        injecting = 0;
        if (__system_property_get("debug.gta4.stick_inject", text) <= 0) text[0] = 0;
        const std::string v = base.Filter(text);
        if (base.IgnoredNow())
          QLOG(ANDROID_LOG_WARN, "baseline: stick_inject '%s' was set before this launch - ignored (set a NEW value)", text);
        if (!v.empty()) injecting = quest_stick::ParseStickInject(v.c_str(), inject);
      }
      quest_stick::ApplyStickInject(injecting, inject, &left.x, &left.y, &right.x, &right.y);
      if (hand_scripted) {  // The script's left stick (walk_2h)
        left.x = hand_script.stick[0];
        left.y = hand_script.stick[1];
      }
      pad.connected = quest_stick::PadConnected(left_active, right_active, injecting) || hand_scripted || touch;
    }
    const auto now = std::chrono::steady_clock::now();
    const bool menu = Bool(kMenu);
    if (menu && !menu_held_) {
      menu_held_ = true;
      menu_chord_ = false;
      menu_down_ = now;
    }
    if (menu_held_ && menu) {
      // Layer: left stick -> D-pad, X -> Back; the stick itself is muted.
      if (left.y > 0.6f) buttons |= kDpadUp;
      if (left.y < -0.6f) buttons |= kDpadDown;
      if (left.x < -0.6f) buttons |= kDpadLeft;
      if (left.x > 0.6f) buttons |= kDpadRight;
      if (x_pressed) buttons |= kBack;
      if (buttons & (kDpadUp | kDpadDown | kDpadLeft | kDpadRight | kBack)) menu_chord_ = true;
      left = {0.0f, 0.0f};
    } else if (x_pressed) {
      buttons |= kX;
    }
    if (menu_held_ && !menu) {
      menu_held_ = false;
      // A short tap that was not used as a layer: Start for 120 ms.
      if (!menu_chord_ && now - menu_down_ < std::chrono::milliseconds(500)) {
        start_until_ = now + std::chrono::milliseconds(120);
      }
    }
    if (now < start_until_) buttons |= kStart;
    // (driving: while a hand holds the wheel, A is the handbrake (debug.gta4.vr_drive_hb, W6); C1: also with no hand on
    // the wheel while the car owns the grips (kDriveOwnGrips, SA: A = handbrake in a vehicle), and SA's DEFAULT
    // drive-by B + exactly one grip = LB. Applied below for the game only (PadRoute), never to the menu's read.)
    pad.buttons = buttons;  // the real buttons (the menu's read); the game's are set at the end
    // VR-MENU-NAV: the sticks of the menu pad (after the test injections and the MENU layer's mute, before any gameplay
    // remap below); the game-side VR (turn, locomotion, holsters) sees neutral sticks while the menu pad is sent.
    const XrVector2f left_menu = left, right_menu = right;
    // The right stick as the D-pad (radio, the phone's menu): before Sticks(), so the VR turn does not see it either.
    const int64_t car_age = SteadyMs() - S().car_pad_ms.load(std::memory_order_acquire);
    const uint32_t car_pad =
        !route && !raw_sticks && car_age >= 0 && car_age < 250 ? S().car_pad_flags.load(std::memory_order_relaxed) : 0u;
    const uint16_t stick_dpad =
        car_stick_.Step(car_pad, S().right_stick_turn.load(std::memory_order_relaxed), &right.x, &right.y);
    {
      S().stick[0].store(route ? 0.0f : left.x, std::memory_order_relaxed);
      S().stick[1].store(route ? 0.0f : left.y, std::memory_order_relaxed);
      S().stick[2].store(route ? 0.0f : right.x, std::memory_order_relaxed);
      S().stick[3].store(route ? 0.0f : right.y, std::memory_order_relaxed);
    }
    // Head-relative movement. The head's forward (XR local: x right,
    // -z forward; yaw 0 = the view basis = the game camera's yaw) flattened;
    // the stick (x right, y forward) is expressed in that frame.
    // VR-HUD3 B (xr_theater_logic.h RawSticks): while the game's frontend (pause menu / loading screen) is up the
    // sticks reach it raw - no head-relative rotation (with a stale ~180 deg basis offset it swapped left and right in
    // the pause menu), no wheel X, no muted right X, no dead-zone lift. debug.gta4.vr_menu_raw_sticks 0 = the old path.
    const bool head_relative = S().stick_head_relative.load(std::memory_order_relaxed) && !raw_sticks;
    if (head_relative && (left.x != 0.0f || left.y != 0.0f)) {
      const HeadPose h = ReadHeadPose();
      if (h.valid) {
        const float qx = h.orientation[0], qy = h.orientation[1], qz = h.orientation[2],
                    qw = h.orientation[3];
        // R(q) * (0, 0, -1)
        const float fx = -(2.0f * (qx * qz + qw * qy));
        const float fz = -(1.0f - 2.0f * (qx * qx + qy * qy));
        // Forward in stick coordinates (x right, y forward) of the view basis, then turned by the basis' yaw against
        // the game camera (xr_theater_logic.h HeadRelativeStick: the same arithmetic as before, host-tested).
        quest_theater::HeadRelativeStick(fx, fz, S().stick_offset.load(std::memory_order_relaxed), &left.x, &left.y);
      }
    }
    // VR parity C5 LOCOMOTION FREE RDR1: RDR1's radial 0.15 dead zone onto the game's per-axis 0.25 (quest_stick_lift.h,
    // the larger axis to 0.27, where the game walks; 0 = off).
    if (!raw_sticks)
      quest_stick::LiftDeadZone(&left.x, &left.y, S().stick_lift_from.load(std::memory_order_relaxed),
                                S().stick_lift_to.load(std::memory_order_relaxed));
    // Driving (feed A): while a hand holds the wheel the stick X is the wheel (precompensated for the game's 0.25
    // stick dead zone, gta4_vr_drive_logic.h PadPrecomp); not while MENU is held (D-pad layer).
    if (drive_on && !raw_sticks && !(menu_held_ && menu)) {
      left.x = std::clamp(drive_x, -1.0f, 1.0f);
      if (drive_flags & kBikeLeanBack) left.y = -1.f;
      if (drive_flags & kBikeLeanForward) left.y = 1.f;
      if (drive_flags >> kBikeGasShift)
        pad.right_trigger = std::max(pad.right_trigger, uint8_t(drive_flags >> kBikeGasShift));
    }
    pad.left_x = Axis(left.x);
    pad.left_y = Axis(left.y);
    pad.right_x = !raw_sticks && (head_relative || S().right_stick_turn.load(std::memory_order_relaxed))
                      ? 0
                      : Axis(right.x);  //  / C5 TURN IN CAR: turns the VR basis
    pad.right_y = Axis(right.y);
    // The VR menu (hold MENU 1 s) takes the input while it is open; the stick it navigates with is the real one (muted
    // above while MENU is held).
    // The menu reads the REAL buttons (A / B, not C1's handbrake / drive-by remaps: A was dead in the menu in the
    // driver's seat); the game gets the remaps only outside the menu, and never a press the menu took
    // (quest_drive_grip.h PadRoute / MenuCarry).
    // PRECOMP S5: while the shader precompile panel is up it takes the pad (A = continue in the background); the game
    // gets an idle pad, as with the VR menu.
    if (PrecompPanelTakesPad(buttons, kA)) {
      PadState idle;
      idle.connected = pad.connected;
      return idle;
    }
    bool menu_took = false;
    // VR-MENU-NAV: in the game's menu the real shoulders (no wheel / holster / support mask) and no C1 remap (A -> handbrake
    // RB was the next pause TAB in the driver's seat; B + one grip -> LB the previous one).
    const uint16_t route_buttons = uint16_t((buttons & ~(kLeftShoulder | kRightShoulder)) | real_shoulders);
    if (route) {
      if ((route_buttons & (kLeftShoulder | kRightShoulder)) != (buttons & (kLeftShoulder | kRightShoulder)))
        ++menu_stats_.grips_unmasked;
      if (quest_drive_grip::GameButtons(route_buttons, drive_on, drive_flags, left_grip, right_grip) != route_buttons)
        ++menu_stats_.remaps_skipped;
      if (pad.left_trigger != phys_lt || pad.right_trigger != phys_rt) ++menu_stats_.triggers_kept;
    }
    const uint16_t game_buttons =
        pad_route_.Step(route ? route_buttons : buttons, route ? false : drive_on, route ? 0u : drive_flags, left_grip,
                        right_grip, [&](uint16_t menu_buttons) {
          PadState raw = pad;
          raw.buttons = menu_buttons;
          raw.left_x = Axis(Vector(kLStick).x);
          raw.left_y = Axis(Vector(kLStick).y);
          // VR MENU 2 (quest_menu_logic.h): either stick scrolls (RDR1), the triggers change values - the real ones,
          // before the holster swap / the thrown-pistol mute above.
          raw.right_x = Axis(Vector(kRStick).x);
          raw.right_y = Axis(Vector(kRStick).y);
          raw.left_trigger = Trigger(left_trigger);
          raw.right_trigger = Trigger(right_trigger);
          menu_took = menu::HandleInput(raw, menu_held_ && menu, menu_chord_);
          return menu_took;
        });
    if (menu_took) {
      car_x_.Lost(buttons);
      menu_trigger_carry_.Took(pad.left_trigger, pad.right_trigger);
      PadState idle;
      idle.connected = pad.connected;
      return idle;
    }
    // VR-MENU-NAV (quest_frontend_pad.h FrontendRoute): the game's own menu gets the plain pad - real buttons, physical
    // triggers, the left stick snapped to one axis (not on the MAP page), the right stick with a radial dead zone, presses
    // held into the menu off until released. Outside the menu the route only tracks the edge (and returns the input).
    if (route) {
      car_x_.Lost(buttons);
      quest_frontend_pad::MenuPad real;
      real.buttons = game_buttons;
      real.left_trigger = phys_lt;
      real.right_trigger = phys_rt;
      menu_trigger_carry_.Pass(&real.left_trigger, &real.right_trigger);
      real.lx = left_menu.x;
      real.ly = left_menu.y;
      real.rx = right_menu.x;
      real.ry = right_menu.y;
      const quest_frontend_pad::MenuPad out = menu_route_.Step(real, fe);
      pad.buttons = out.buttons;
      pad.left_trigger = out.left_trigger;
      pad.right_trigger = out.right_trigger;
      pad.left_x = Axis(out.lx);
      pad.left_y = Axis(out.ly);
      pad.right_x = Axis(out.rx);
      pad.right_y = Axis(out.ry);
      MenuPadLog(real, pad, fe);
      return pad;
    }
    menu_route_.Step(quest_frontend_pad::MenuPad{}, quest_frontend_pad::Frontend{});
    // VR MENU 2: a trigger still held from the menu (it changed a value there) reaches the game only after its release
    // (as PadRoute's MenuCarry does for the buttons): no shot / aim right after the menu closes.
    menu_trigger_carry_.Pass(&pad.left_trigger, &pad.right_trigger);
    if (menu_held_ && menu && x_pressed) car_x_.Lost(kX);  // MENU + X (BACK): that X is spent until it is let go
    const uint16_t pad_x = menu_held_ && menu ? game_buttons : car_x_.Step(car_pad, game_buttons, SteadyMs());
    pad.buttons = uint16_t(pad_x | stick_dpad);
    return pad;
  }

  void Publish(PadState state) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.pad_mutex);
    const PadState& old = s.pad;
    const bool changed = old.connected != state.connected || old.buttons != state.buttons ||
                         old.left_trigger != state.left_trigger ||
                         old.right_trigger != state.right_trigger || old.left_x != state.left_x ||
                         old.left_y != state.left_y || old.right_x != state.right_x ||
                         old.right_y != state.right_y;
    state.packet = old.packet + (changed ? 1 : 0);
    if (old.connected != state.connected) {
      QLOG(ANDROID_LOG_WARN, "Touch pad %s", state.connected ? "connected" : "disconnected");
    }
    s.pad = state;
  }

  XrSession session_ = XR_NULL_HANDLE;
  XrActionSet set_ = XR_NULL_HANDLE;
  Binding bindings_[kCount] = {
      {"button_a", "/user/hand/right/input/a/click", XR_ACTION_TYPE_BOOLEAN_INPUT, XR_NULL_HANDLE},
      {"button_b", "/user/hand/right/input/b/click", XR_ACTION_TYPE_BOOLEAN_INPUT, XR_NULL_HANDLE},
      {"button_x", "/user/hand/left/input/x/click", XR_ACTION_TYPE_BOOLEAN_INPUT, XR_NULL_HANDLE},
      {"button_y", "/user/hand/left/input/y/click", XR_ACTION_TYPE_BOOLEAN_INPUT, XR_NULL_HANDLE},
      {"menu", "/user/hand/left/input/menu/click", XR_ACTION_TYPE_BOOLEAN_INPUT, XR_NULL_HANDLE},
      {"left_click", "/user/hand/left/input/thumbstick/click", XR_ACTION_TYPE_BOOLEAN_INPUT,
       XR_NULL_HANDLE},
      {"right_click", "/user/hand/right/input/thumbstick/click", XR_ACTION_TYPE_BOOLEAN_INPUT,
       XR_NULL_HANDLE},
      {"left_grip", "/user/hand/left/input/squeeze/value", XR_ACTION_TYPE_FLOAT_INPUT,
       XR_NULL_HANDLE},
      {"right_grip", "/user/hand/right/input/squeeze/value", XR_ACTION_TYPE_FLOAT_INPUT,
       XR_NULL_HANDLE},
      {"left_trigger", "/user/hand/left/input/trigger/value", XR_ACTION_TYPE_FLOAT_INPUT,
       XR_NULL_HANDLE},
      {"right_trigger", "/user/hand/right/input/trigger/value", XR_ACTION_TYPE_FLOAT_INPUT,
       XR_NULL_HANDLE},
      {"left_stick", "/user/hand/left/input/thumbstick", XR_ACTION_TYPE_VECTOR2F_INPUT,
       XR_NULL_HANDLE},
      {"right_stick", "/user/hand/right/input/thumbstick", XR_ACTION_TYPE_VECTOR2F_INPUT,
       XR_NULL_HANDLE},
      {"haptic_left", "/user/hand/left/output/haptic", XR_ACTION_TYPE_VIBRATION_OUTPUT,
       XR_NULL_HANDLE},
      {"haptic_right", "/user/hand/right/output/haptic", XR_ACTION_TYPE_VIBRATION_OUTPUT,
       XR_NULL_HANDLE},
      {"left_grip_pose", "/user/hand/left/input/grip/pose", XR_ACTION_TYPE_POSE_INPUT,
       XR_NULL_HANDLE},
      {"right_grip_pose", "/user/hand/right/input/grip/pose", XR_ACTION_TYPE_POSE_INPUT,
       XR_NULL_HANDLE},
  };
  XrSpace hand_space_[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
  // debug.gta4.xr_aim_pose 1 only: the aim pose actions / spaces and the window of samples.
  bool aim_on_ = false;
  Binding aim_bindings_[2] = {
      {"left_aim_pose", "/user/hand/left/input/aim/pose", XR_ACTION_TYPE_POSE_INPUT, XR_NULL_HANDLE},
      {"right_aim_pose", "/user/hand/right/input/aim/pose", XR_ACTION_TYPE_POSE_INPUT, XR_NULL_HANDLE},
  };
  XrSpace aim_space_[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
  double aim_sum_[2][3] = {};
  uint32_t aim_n_[2] = {0, 0};
  int64_t aim_next_log_ms_ = 0;

 public:
  // The aim pose's forward (-Z) in the grip frame of each hand at `time`, averaged and logged every 5 s ("aimgrip L
  // x y z R x y z n N"). Nothing while debug.gta4.xr_aim_pose was 0 at the action set creation.
  void SampleAimInGrip(XrTime time) {
    if (!aim_on_) return;
    for (int hand = 0; hand < 2; ++hand) {
      if (aim_space_[hand] == XR_NULL_HANDLE || hand_space_[hand] == XR_NULL_HANDLE) continue;
      XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
      if (XR_FAILED(X().LocateSpace(aim_space_[hand], hand_space_[hand], time, &location))) continue;
      if (!(location.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) continue;
      const XrQuaternionf q = location.pose.orientation;
      // rotate (0, 0, -1) by q
      const float fx = -(2.0f * (q.x * q.z + q.w * q.y));
      const float fy = -(2.0f * (q.y * q.z - q.w * q.x));
      const float fz = -(1.0f - 2.0f * (q.x * q.x + q.y * q.y));
      if (!std::isfinite(fx) || !std::isfinite(fy) || !std::isfinite(fz)) continue;
      aim_sum_[hand][0] += fx;
      aim_sum_[hand][1] += fy;
      aim_sum_[hand][2] += fz;
      ++aim_n_[hand];
    }
    const int64_t now_ms = SteadyMs();
    if (now_ms < aim_next_log_ms_) return;
    aim_next_log_ms_ = now_ms + 5000;
    float m[2][3] = {};
    for (int hand = 0; hand < 2; ++hand)
      for (int k = 0; k < 3; ++k) m[hand][k] = aim_n_[hand] ? float(aim_sum_[hand][k] / double(aim_n_[hand])) : 0.0f;
    QLOG(ANDROID_LOG_WARN, "aimgrip L %.4f %.4f %.4f R %.4f %.4f %.4f n %u %u", m[0][0], m[0][1], m[0][2], m[1][0],
         m[1][1], m[1][2], aim_n_[0], aim_n_[1]);
    for (int hand = 0; hand < 2; ++hand) {
      aim_sum_[hand][0] = aim_sum_[hand][1] = aim_sum_[hand][2] = 0.0;
      aim_n_[hand] = 0;
    }
  }

  // A grip pose in `base` space at `time` (after this frame's sync).
  bool LocateHand(int hand, XrSpace base, XrTime time, float position[3], float orientation[4]) {
    if (hand_space_[hand] == XR_NULL_HANDLE || base == XR_NULL_HANDLE) return false;
    XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
    if (XR_FAILED(X().LocateSpace(hand_space_[hand], base, time, &location))) return false;
    constexpr XrSpaceLocationFlags kNeed =
        XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
    if ((location.locationFlags & kNeed) != kNeed) return false;
    position[0] = location.pose.position.x;
    position[1] = location.pose.position.y;
    position[2] = location.pose.position.z;
    orientation[0] = location.pose.orientation.x;
    orientation[1] = location.pose.orientation.y;
    orientation[2] = location.pose.orientation.z;
    orientation[3] = location.pose.orientation.w;
    return true;
  }
 private:
  bool left_grip_ = false, right_grip_ = false;
  quest_drive_grip::PhoneGrip phone_grip_;
  quest_car_pad::Stick car_stick_;
  quest_car_pad::XButton car_x_;
  bool menu_held_ = false, menu_chord_ = false;
  std::chrono::steady_clock::time_point menu_down_{}, start_until_{};
};

class Presenter {
  // V21. Sole writer is this presenter. Peg the estimate to the completed
  // wake epoch, before HgXr2Submitted/HgFrameDecided publish xr_done_epoch.
  cxql::DecisionHistory cx_phase_history_{};
  void CxPhaseComplete(bool normal) {
    HgDev& dev=HgD();
    const uint64_t epoch=dev.xr_wake_epoch.load(std::memory_order_acquire);
    if (dev.xr_done_epoch.load(std::memory_order_acquire)>=epoch) return;
    const bool valid=normal && dev.cxql_epoch.load(std::memory_order_acquire)==epoch;
    const auto packet=cx_phase_history_.Complete(
        epoch,dev.xr_wake_ns.load(std::memory_order_relaxed),HgNow(),valid);
    dev.cxql_snapshot.store(packet,std::memory_order_release);
  }

 public:
  ~Presenter() { Destroy(); }

  bool Create() {
    State& s = S();
    Device& d = s.vk;
    Xr& x = X();
    XrGraphicsBindingVulkan2KHR binding{XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR};
    binding.instance = s.vk_instance;
    binding.physicalDevice = s.physical;
    binding.device = s.device;
    binding.queueFamilyIndex = s.family;
    binding.queueIndex = s.xr_queue_index;
    XrSessionCreateInfo session_info{XR_TYPE_SESSION_CREATE_INFO};
    session_info.next = &binding;
    session_info.systemId = s.system;
    XrResult r = x.CreateSession(s.instance, &session_info, &session_);
    if (XR_FAILED(r)) {
      QLOG(ANDROID_LOG_ERROR, "xrCreateSession failed: %d", r);
      return false;
    }
    XrReferenceSpaceCreateInfo space_info{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    space_info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    space_info.poseInReferenceSpace.orientation.w = 1.0f;
    if (XR_FAILED(x.CreateReferenceSpace(session_, &space_info, &local_))) return false;
    space_info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    if (XR_FAILED(x.CreateReferenceSpace(session_, &space_info, &view_))) return false;
    // Controllers are optional: the theater works without them.
    if (!touch_.Create(session_)) QLOG(ANDROID_LOG_ERROR, "Touch controllers unavailable");
    menu::Init(s.files_dir);  // VR menu settings

    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex = s.family;
    if (d.CreateCommandPool(s.device, &pool_info, nullptr, &pool_) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo command_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    command_info.commandPool = pool_;
    command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_info.commandBufferCount = 1;
    if (d.AllocateCommandBuffers(s.device, &command_info, &command_) != VK_SUCCESS) return false;
    VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (d.CreateFence(s.device, &fence_info, nullptr, &fence_) != VK_SUCCESS) return false;
    QLOG(ANDROID_LOG_INFO, "XR session created (queue family %u index %u)", s.family,
         s.xr_queue_index);
    g3_mode_ = G().mode.load(std::memory_order_acquire);  // G3 (0 = today's path everywhere below)
    Xr2Setup();  // debug.gta4.xr_inflight (unset: nothing); before P2's Build (per-slot UBO / queries)
    PfSetup();  // debug.gta4.xr_prefetch (unset: nothing; pf_launch_ false for the session)
    DlSetup();  // debug.gta4.xr_latch_submit (unset: nothing; dl_launch_ false for the session)
    cx_phase_history_ = {};
    if (HgOn()) [[unlikely]] HgSetup();  // hg_launch_ (debug.gta4.xr_hgate unset: false)
    RefreshSetup();  // 72 Hz display refresh (the request itself: RefreshPump, session running)
    M29SessionCreated();  // xr_m29_presenter.inc: nothing with the props unset
    PaceSessionCreated();  // xr_pace_presenter.inc: nothing with debug.gta4.pace unset
    DtSessionCreated();  // xr_dtrace_presenter.inc: nothing with debug.gta4.xr_dtrace unset
    cx365_.init(dt_on_, !pf_launch_ && !g3_mode_);
    SwSessionCreated();  // vr-sw-live item 4 (xr_sw_live_presenter.inc): the live row (nothing when the props govern)
    return true;
  }

  void Run() {
    State& s = S();
    g_q3s_thr_tid[quest_q3s_thr::kXr].store(int(gettid()), std::memory_order_relaxed);  // Q3S THR
    auto last_report = std::chrono::steady_clock::now();
    while (!s.stop.load(std::memory_order_acquire)) {
      PollEvents();
      if (exit_) break;
      RefreshPump();  // Once a second, at most 3 requests
      Q3sThrPump();  // Q3S THR: debug.gta4.q3s_thr once a second (unset at launch: one null test)
      PerfPump();  // debug.gta4.xr_perf_level re-read once a second (unset: nothing else)
      if (!running_) {
        touch_.Poll(false);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        continue;
      }
      Frame();
      const auto now = std::chrono::steady_clock::now();
      if (now - last_report >= std::chrono::seconds(5)) {
        const double seconds = std::chrono::duration<double>(now - last_report).count();
        // "" until gta4_quest_xr_ts was first on (the line is then unchanged). G3: ""
        // with debug.gta4.xr_g3 unset / 0.
        // P0: "" with debug.gta4.xr_appsw unset / 0.
        const std::string xr_ts = XrTsReport() + G3Report() + M29Tail(seconds);
        const uint32_t presenter_copies = s.copies.exchange(0);  // (also the "XR inflight" line's)
        const uint32_t copy_skips = s.copy_skips.exchange(0);    // (D1: also the "XR dl" line's)
        QLOG(ANDROID_LOG_WARN,
             "XR present: %.1f Hz xr, %.1f new images/s, presenter copies %u (skipped %u), "
             "wait %.2f ms avg, state %d, layer %d, projection %u/%u frames, pose pairs %u "
             "matched / %u unmatched, shown with pose %u; no new slot %u, acquire fail %u, "
             "wait fail %u (last %d), ring %s, stereo %u; pose fallbacks %u, poseless kept %u; "
             "pose age %.1f ms avg %.1f max, lead %.1f ms, ipd %.1f mm, copy block %.2f ms/frame; "
             "period %.2f ms, phases in %.2f copy %.2f layers %.2f end %.2f ms; copy busy %u; "
             "hands ok %u/%u near %u/%u held %u/%u lost %u/%u%s",
             frames_ / seconds, new_images_ / seconds, presenter_copies,
             copy_skips, frames_ ? wait_ms_ / frames_ : 0.0, int(session_state_),
             int(has_image_), projection_frames_, frames_, s.tags_matched.exchange(0),
             s.tags_unmatched.exchange(0), s.frames_with_pose.exchange(0), take_none_,
             acquire_failures_, wait_failures_, int(last_failure_), RingStates().c_str(),
             stereo_frames_, s.poses_fallback.exchange(0), s.poseless_kept.exchange(0),
             pose_age_count_ ? pose_age_sum_ms_ / pose_age_count_ : 0.0, pose_age_max_ms_,
             pose_lead_ns_ * 1e-6, s.stereo_ipd.load(std::memory_order_relaxed) * 1000.0,
             frames_ ? copy_block_ms_ / frames_ : 0.0, period_ms_,
             frames_ ? phase_ms_[0] / frames_ : 0.0, frames_ ? phase_ms_[1] / frames_ : 0.0,
             frames_ ? phase_ms_[2] / frames_ : 0.0, frames_ ? phase_ms_[3] / frames_ : 0.0,
             copy_busy_frames_, hand_ok_[0], hand_ok_[1], hand_near_[0], hand_near_[1],
             hand_held_[0], hand_held_[1], hand_lost_[0], hand_lost_[1], xr_ts.c_str());
        // XR2D (9): the "xr2d line:" (a ring made with debug.gta4.xr2_draw 1 / 2 only), a line of its
        // own: logcat cuts the XR present line at ~1 KB (H0a lost g3ts at its end), and the draw's price must survive.
        if (xr2d_launch_) [[unlikely]] QLOG(ANDROID_LOG_WARN, "xr2d line: %s", Xr2dReport().c_str());
        // The "XR inflight" line (debug.gta4.xr_inflight >= 1 only; same window as the line above)
        if (xr2_res_.stats) [[unlikely]] Xr2Report(seconds, presenter_copies);
        if (pf_launch_) [[unlikely]] PfReport(seconds);  // The "XR prefetch" line (prop set only)
        if (dl_launch_) [[unlikely]] DlReport(seconds, copy_skips);  // The "XR dl" line (prop set only)
        if (dt_on_) [[unlikely]] DtReport(seconds);  // The "XR dtrace:" line (xr_dtrace 1 only)
        // E0 follow-up: |submitted layer view position - the runtime's eye (xrLocateViews at the shown pose's
        // display time)| over the window (expected ~31.8 mm with vr_eye_center 0, <= 1 mm with 1 / 2 at STEREO DEPTH
        // 100 %; other depths add |ipd - hmd ipd| / 2 by design). No samples: no line.
        if (eye_err_.total[0] || eye_err_.total[1]) {
          const float p50l = eye_err_.Percentile(0, 50.0), p50r = eye_err_.Percentile(1, 50.0);
          QLOG(ANDROID_LOG_WARN,
               "XR eye: eye pos err L/R mm p50 %.1f/%.1f max %.1f/%.1f n %u/%u; mode %d, ipd stereo %.1f hmd %.1f mm, "
               "shown eye shift %.1f mm, shown frame ipd %.1f mm",
               double(p50l), double(p50r), double(eye_err_.max_mm[0]), double(eye_err_.max_mm[1]), eye_err_.total[0],
               eye_err_.total[1], EyeCenterMode(), double(s.stereo_ipd.load(std::memory_order_relaxed)) * 1000.0,
               double(shown_pose_.ipd) * 1000.0, double(shown_pose_.eye_shift) * 1000.0,
               double(shown_pose_.frame_ipd) * 1000.0);  // (-1000 = untagged)
        }
        eye_err_.Reset();
        if (yawfix_mode_ != 0) [[unlikely]] YawfixReport();  // The "XR yawfix" line
        CensusReport();  // P2 diagnostics D1 / D3 (nothing with the census props unset)
        CamFifoReport();  // The "cam fifo:" line (nothing with debug.gta4.xr_cam_fifo* unset)
        M29Report();  // The m29 / perf lines (nothing with the props unset)
        // Only use the original ceiling rule at a live automatic D1 report.
        // No changes to acquisition, serial, target selection, PDT, gate or configured ahead.
        {
          static const bool arm497=[]{
            char s[PROP_VALUE_MAX]{};
            return __system_property_get("debug.gta4.cx497",s)==1 && s[0]=='1';
          }();
          const auto before497=pace_ahead_ns_;
          const bool was497=dl_ahead_.round_up;
          const bool use497=arm497 && dt_on_ && pace_on_ && pace_live_ && DlASubmit() &&
            pace_prop_ahead_ms_<0.0 && !was497 && pace_pair_ns_>=27000000 && pace_pair_ns_<=28500000 &&
            before497==dl_ahead_.a_ns && before497==5*pace_pair_ns_;
          const auto n497=dl_ahead_.chain.kept;
          if(use497)dl_ahead_.round_up=true;
          PaceReport(seconds);
          if(use497)dl_ahead_.round_up=was497;
          if(arm497)QLOG(ANDROID_LOG_WARN,"CX497 live=%u count=%u pair=%lld old=%lld next=%lld p95=%.4f votes=%d",
            unsigned(use497),unsigned(n497),(long long)pace_pair_ns_,(long long)before497,
            (long long)pace_ahead_ns_,double(dl_ahead_.last_p95),dl_ahead_.down_votes);
        }
        SwReport(seconds);  // vr-sw-live item 4: the "sw live:" line (nothing when the props govern)
        CxReport();
        // Copies per mode (0 old / 1 plan A / 2 plan B), records, CPU per copy (record = reset +
        // begin + commands + end or the plan A lookup; submit = vkQueueSubmit).
        {
          const auto per = [](double ms, uint32_t n) { return n ? ms / n : 0.0; };
          QLOG(ANDROID_LOG_WARN,
               "XR prerec: mode %d, submits old %u A %u B %u (capture %u, check %u), A records %u "
               "(total %u, rebuilds %u, mismatches %u, buffers %zu%s), B pool resets %u%s, fallbacks "
               "%u; record ms/copy old %.3f A %.3f B %.3f, submit ms/copy old %.3f A %.3f B %.3f%s",
               prerec_mode_, prerec_submits_[0], prerec_submits_[1], prerec_submits_[2],
               capture_submits_, check_submits_, prerec_records_, prerec_records_total_,
               prerec_rebuilds_, prerec_mismatches_, prerec_commands_.size(),
               prerec_failed_ ? ", FAILED" : "", pool_resets_, frame_pool_failed_ ? " FAILED" : "",
               prerec_fallbacks_, per(record_ms_[0], prerec_submits_[0]),
               per(record_ms_[1], prerec_submits_[1]), per(record_ms_[2], prerec_submits_[2]),
               per(submit_ms_[0], prerec_submits_[0]), per(submit_ms_[1], prerec_submits_[1]),
               per(submit_ms_[2], prerec_submits_[2]), CopyRollbackTail().c_str());  // ("" while 0)
          for (int m = 0; m < 3; ++m) {
            prerec_submits_[m] = 0;
            record_ms_[m] = submit_ms_[m] = 0.0;
          }
          capture_submits_ = check_submits_ = prerec_records_ = pool_resets_ = 0;
          prerec_fallbacks_ = 0;
        }
        if (XW().mode.load(std::memory_order_relaxed)) [[unlikely]] XrwReport();  // XRW: the "XR win" line
        if (swapchain2_ != XR_NULL_HANDLE) ChainsReport(seconds);  // vr-sw-live C2: the "xr chains" line (once made)
        // The presenter thread's guest -> ring copies per mode (0 old: reset + begin + record +
        // end per copy; 1 pre-recorded: lookup, record only for a new key) and its window paint
        // (reset + begin, end, recording span without acquire / guest copy), 5 s means.
        {
          const auto per = [](double ms, uint32_t n) { return n ? ms / n : 0.0; };
          char guest[400] = {};
          {
            std::lock_guard<std::mutex> lock(s.ring_mutex);
            uint32_t buffers = 0;
            for (const Slot& slot : s.slots) buffers += uint32_t(slot.prerec.size());
            std::snprintf(
                guest, sizeof(guest),
                "mode %d, copies old %u pre %u, records %u (total %u, buffers %u, slot rebuilds %u, "
                "stale %u, released %u%s), fallbacks %u, checks %u; record ms/copy old %.3f pre "
                "%.3f, submit ms/copy old %.3f pre %.3f",
                s.guest_mode, s.guest_copies[0], s.guest_copies[1], s.guest_records,
                s.guest_records_total, buffers, s.guest_rebuilds, s.guest_stale, s.guest_released,
                s.guest_prerec_failed ? ", FAILED" : "", s.guest_fallbacks, s.guest_checks,
                per(s.guest_record_ms[0], s.guest_copies[0]),
                per(s.guest_record_ms[1], s.guest_copies[1]),
                per(s.guest_submit_ms[0], s.guest_copies[0]),
                per(s.guest_submit_ms[1], s.guest_copies[1]));
            for (int m = 0; m < 2; ++m) {
              s.guest_copies[m] = 0;
              s.guest_record_ms[m] = s.guest_submit_ms[m] = 0.0;
            }
            s.guest_records = s.guest_rebuilds = s.guest_stale = s.guest_released = 0;
            s.guest_fallbacks = s.guest_checks = 0;
          }
          uint32_t paints = 0;
          double reset_begin = 0.0, end = 0.0, record = 0.0, worst = 0.0;
          {
            std::lock_guard<std::mutex> lock(s.paint_mutex);
            paints = s.paints;
            reset_begin = s.paint_reset_begin_ms;
            end = s.paint_end_ms;
            record = s.paint_record_ms;
            worst = s.paint_record_max_ms;
            s.paints = 0;
            s.paint_reset_begin_ms = s.paint_end_ms = s.paint_record_ms = 0.0;
            s.paint_record_max_ms = 0.0;
          }
          uint32_t watch_hits = 0;
          {
            GuestWatch& w = W();
            std::lock_guard<std::mutex> lock(w.mutex);
            watch_hits = w.hits;
          }
          QLOG(ANDROID_LOG_WARN,
               "XR guest prerec: %s; destroy watch %d hits %u; window paint %u: reset+begin %.3f "
               "end %.3f record %.3f ms/paint (worst total %.3f)",
               guest, int(W().installed.load(std::memory_order_relaxed)), watch_hits, paints,
               per(reset_begin, paints), per(end, paints), per(record, paints), worst);
        }
        // R10-post (gta4_quest_nd_post): paint decisions (P1), copy decisions (P2), oracle
        // verdicts of the 5 s window.
        {
          uint32_t pp[kNdPostPaintReasonCount] = {};
          uint32_t pc[kNdPostCopyReasonCount] = {};
          uint32_t pv[4] = {};
          uint32_t off_repeats = 0;
          {
            std::lock_guard<std::mutex> lock(s.paint_mutex);
            for (uint32_t i = 0; i < kNdPostPaintReasonCount; ++i) {
              pp[i] = s.post_paints[i];
              s.post_paints[i] = 0;
            }
          }
          {
            std::lock_guard<std::mutex> lock(s.ring_mutex);
            for (uint32_t i = 0; i < kNdPostCopyReasonCount; ++i) {
              pc[i] = s.post_copies[i];
              s.post_copies[i] = 0;
            }
            for (int i = 0; i < 4; ++i) {
              pv[i] = s.post_verdicts[i];
              s.post_verdicts[i] = 0;
            }
            off_repeats = s.post_off_repeats;
            s.post_off_repeats = 0;
          }
          QLOG(ANDROID_LOG_WARN,
               "XR post: bits %u; paints xr_only %u off %u xr_inactive %u ui %u generated %u; "
               "copies new %u repeat %u slot_lost %u off %u (repeats %u) unknown %u; oracle "
               "pass %u fail %u control_ok %u control_failed %u",
               PostBits(), pp[kNdPostPaintXrOnly], pp[kNdPostPaintOff],
               pp[kNdPostPaintXrInactive], pp[kNdPostPaintUiDrawers], pp[kNdPostPaintGenerated],
               pc[kNdPostCopyNew], pc[kNdPostCopyRepeat], pc[kNdPostCopySlotLost],
               pc[kNdPostCopyOff], off_repeats, pc[kNdPostCopyUnknown], pv[kNdPostPass],
               pv[kNdPostFail], pv[kNdPostControlOk], pv[kNdPostControlFailed]);
        }
        copy_busy_frames_ = 0;
        for (int h = 0; h < 2; ++h) hand_ok_[h] = hand_near_[h] = hand_held_[h] = hand_lost_[h] = 0;
        for (double& p : phase_ms_) p = 0.0;
        pose_age_sum_ms_ = pose_age_max_ms_ = copy_block_ms_ = 0.0;
        pose_age_count_ = 0;
        take_none_ = acquire_failures_ = wait_failures_ = stereo_frames_ = 0;
        frames_ = new_images_ = projection_frames_ = 0;
        wait_ms_ = 0;
        last_report = now;
      }
    }
    if (exit_) {
      QLOG(ANDROID_LOG_WARN, "XR session exiting: ending the game process");
      _exit(0);
    }
  }

 private:
#include "xr_g3_presenter.inc"  // The XR thread's part (debug.gta4.xr_g3 >= 1)
#include "xr_m29_presenter.inc"  // The XR thread's part (debug.gta4.m29_stages / xr_*)
#include "xr_pace_presenter.inc"  // The XR thread's part of the pacer (debug.gta4.pace)
#include "xr_appsw_presenter.inc"  // MV pass, mode-2 SpaceWarpInfo, capture (debug.gta4.xr_appsw 2)
#include "xr_win_presenter.inc"  // XRW: windowed XR-2 copy, its stats (debug.gta4.xr_win_copy bit 2)
#include "xr_inflight_presenter.inc"  // XR-2 in-flight latch (debug.gta4.xr_inflight; unset: nothing)
#include "xr_dl_presenter.inc"  // The submit-time in-flight latch (debug.gta4.xr_latch_submit; unset: nothing)
#include "xr_hgate_presenter.inc"  // The host gate, XR thread (debug.gta4.xr_hgate; unset: nothing)
#include "xr_dtrace_presenter.inc"  // The delivery trace, XR thread (debug.gta4.xr_dtrace; unset: nothing)
#include "xr_refresh_presenter.inc"  // Request 72 Hz (debug.gta4.xr_refresh; unset: 72, 0: system default)
#include "xr2d_presenter.inc"  // XR2D: XR-2 as a draw (debug.gta4.xr2_draw at ring creation; unset: nothing)
#include "xr_prefetch_presenter.inc"  // Image prefetch after xrEndFrame (debug.gta4.xr_prefetch; unset: nothing)
#include "xr_q3s_thr_presenter.inc"  // Q3S THR: declare threads to the runtime (debug.gta4.q3s_thr; unset: nothing)
#include "xr_perf_presenter.inc"  // Perf levels (debug.gta4.xr_perf_level; unset: today's 50 / 50)
#include "xr_sw_live_presenter.inc"  // vr-sw-live item 4: the SPACEWARP row live (arm / on / off at the frame boundary)

  void PollEvents() {
    Xr& x = X();
    for (;;) {
      XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
      if (x.PollEvent(S().instance, &event) != XR_SUCCESS) break;
      if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
        const auto& changed = reinterpret_cast<const XrEventDataSessionStateChanged&>(event);
        session_state_ = changed.state;
        S().session_state.store(int32_t(changed.state), std::memory_order_relaxed);  // HEAD-HIDE H0 (HeadPose)
        S().session_changes.fetch_add(1, std::memory_order_relaxed);
        PaceSession(changed.state);  // Not FOCUSED -> the pacer leaves live (wakes the gates)
        if (pf_launch_) [[unlikely]] PfSessionState();  // The ticket is kept (counted)
        QLOG(ANDROID_LOG_INFO, "XR session state %d", int(changed.state));
        switch (changed.state) {
          case XR_SESSION_STATE_READY: {
            XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
            begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            const XrResult r = x.BeginSession(session_, &begin);
            running_ = XR_SUCCEEDED(r);
            if (running_) RefreshBegin();  // New 72 Hz request budget per begin
            if (!running_) QLOG(ANDROID_LOG_ERROR, "xrBeginSession failed: %d", r);
            // xr_perf_presenter.inc: debug.gta4.xr_perf_level unset = today's SUSTAINED_HIGH (50) for CPU then GPU,
            // results ignored, no line; set: its levels and both XrResults logged.
            if (running_) PerfReady();
            break;
          }
          case XR_SESSION_STATE_STOPPING:
            x.EndSession(session_);
            running_ = false;
            break;
          case XR_SESSION_STATE_EXITING:
          case XR_SESSION_STATE_LOSS_PENDING:
            running_ = false;
            exit_ = true;
            break;
          default:
            break;
        }
      } else if (event.type == XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB) {
        RefreshChanged(reinterpret_cast<const XrEventDataDisplayRefreshRateChangedFB&>(event));
      } else if (event.type == XR_TYPE_EVENT_DATA_PERF_SETTINGS_EXT) {
        PerfEvent(reinterpret_cast<const XrEventDataPerfSettingsEXT&>(event));  // (prop never set: nothing)
      } else if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
        running_ = false;
        exit_ = true;
      } else if (event.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
        // BODY-SCALE (RDR1 XrHarness.cpp:364-372): the Oculus recenter (LOCAL) or a Guardian change (STAGE). Poses
        // located at or after changeTime are in the new space: the epoch grows on the first such pose (PublishHead),
        // the camera hook then re-latches the lean and the car seat.
        const auto& changed = reinterpret_cast<const XrEventDataReferenceSpaceChangePending&>(event);
        const bool ours = changed.session == session_ &&
                          (changed.referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL ||
                           changed.referenceSpaceType == XR_REFERENCE_SPACE_TYPE_STAGE);
        ++space_change_events_;
        if (ours) {
          space_change_time_ = space_change_pending_ ? std::max(space_change_time_, changed.changeTime)
                                                     : changed.changeTime;
          space_change_pending_ = true;
        }
        QLOG(ANDROID_LOG_WARN,
             "XR reference space change pending: type %d change time %lld pose valid %d previous-space pose "
             "(%.3f %.3f %.3f) | %s (events %u epoch %u)",
             int(changed.referenceSpaceType), (long long)changed.changeTime, int(changed.poseValid),
             changed.poseInPreviousSpace.position.x, changed.poseInPreviousSpace.position.y,
             changed.poseInPreviousSpace.position.z, ours ? "re-latch pending" : "ignored", space_change_events_,
             S().space_epoch.load(std::memory_order_relaxed));
      }
    }
  }

  bool CreateSwapchain(uint32_t width, uint32_t height) {
    Xr& x = X();
    uint32_t count = 0;
    x.EnumerateSwapchainFormats(session_, 0, &count, nullptr);
    std::vector<int64_t> formats(count);
    x.EnumerateSwapchainFormats(session_, count, &count, formats.data());
    if (std::find(formats.begin(), formats.end(), int64_t(VK_FORMAT_R8G8B8A8_SRGB)) ==
        formats.end()) {
      QLOG(ANDROID_LOG_ERROR, "R8G8B8A8_SRGB swapchains unsupported");
      return false;
    }
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    // debug.gta4.xr_check 1 at launch (read once, here) adds TRANSFER_SRC so the
    // xr_check_request readback can read the swapchain image back (check launches only: the
    // measured configuration keeps the M2 usage).
    {
      char text[PROP_VALUE_MAX] = {};
      check_swapchain_ = __system_property_get("debug.gta4.xr_check", text) > 0 && text[0] == '1';
    }
    if (check_swapchain_) info.usageFlags |= XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT;
    info.format = VK_FORMAT_R8G8B8A8_SRGB;
    info.sampleCount = 1;
    info.width = width;
    info.height = height;
    info.faceCount = 1;
    info.arraySize = 2;  // layer per eye (both layers the same frame in mono)
    info.mipCount = 1;
    // debug.gta4.xr_g3 1 / 2 only: MUTABLE_FORMAT and the view format list {SRGB, UNORM}, so the UNORM view writes
    // the bytes byte for byte. A failure: mode 0, today's flags. Mode 3 (18): today's create info byte for byte (the
    // write pass uses SRGB views of these SRGB images).
    const VkFormat g3_formats[2] = {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R8G8B8A8_UNORM};
    XrVulkanSwapchainFormatListCreateInfoKHR g3_list{XR_TYPE_VULKAN_SWAPCHAIN_FORMAT_LIST_CREATE_INFO_KHR};
    if (XrG3Mutable(g3_mode_)) {
      g3_list.viewFormatCount = 2;
      g3_list.viewFormats = g3_formats;
      info.next = &g3_list;
      info.usageFlags |= XR_SWAPCHAIN_USAGE_MUTABLE_FORMAT_BIT;
    }
    XrResult r = x.CreateSwapchain(session_, &info, &swapchain_);
    if (XR_FAILED(r) && XrG3Mutable(g3_mode_)) {
      QLOG(ANDROID_LOG_ERROR, "g3: mutable swapchain failed (%d); debug.gta4.xr_g3 %d -> 0 for the session", r,
           g3_mode_);
      g3_mode_ = 0;
      G().mode.store(0, std::memory_order_release);
      info.next = nullptr;
      info.usageFlags &= ~XrSwapchainUsageFlags(XR_SWAPCHAIN_USAGE_MUTABLE_FORMAT_BIT);
      r = x.CreateSwapchain(session_, &info, &swapchain_);
    }
    if (XR_FAILED(r) && check_swapchain_) {
      QLOG(ANDROID_LOG_ERROR, "xrCreateSwapchain with TRANSFER_SRC failed: %d; xr_check off", r);
      check_swapchain_ = false;
      info.usageFlags &= ~XrSwapchainUsageFlags(XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT);
      r = x.CreateSwapchain(session_, &info, &swapchain_);
    }
    if (XR_FAILED(r)) {
      QLOG(ANDROID_LOG_ERROR, "xrCreateSwapchain failed: %d", r);
      return false;
    }
    ++swapchain_generation_;  // Pre-recorded copies name swapchain images
    if (dt_on_ && cx365_.on) [[unlikely]] cx365_.primary(swapchain_generation_);
    x.EnumerateSwapchainImages(swapchain_, 0, &count, nullptr);
    std::vector<XrSwapchainImageVulkan2KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
    x.EnumerateSwapchainImages(swapchain_, count, &count,
                               reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
    for (const auto& image : images) swapchain_images_.push_back(image.image);
    chain0_images_ = swapchain_images_.size();  // vr-sw-live C2: chain 1's images (if ever made) follow
    color_create_info_ = info;
    color_create_info_.next = nullptr;  // (C2 is refused under G3, the only user of the format list)
    swapchain_width_ = width;
    swapchain_height_ = height;
    QLOG(ANDROID_LOG_INFO, "swapchain %ux%u SRGB x2 layers, %u images%s", width, height, count,
         check_swapchain_ ? " (+TRANSFER_SRC for xr_check)" : "");
    if (g3_mode_ >= 1) G3AfterSwapchain(info, width, height);  // Views, B2 second swapchain (modes 2 / 3)
    Xr2dAfterSwapchain();  // XR2D: objects + calibration start (ring launch value 0: nothing)
    return true;
  }

  // Newest finished ring image, marked kReading; -1 when nothing new. G3: newer than `min_serial` (today's
  // caller passes shown_serial_; mode 2 also the serial of a pending target, 4.2 step 3).
  int TakeNewestSlot(uint64_t min_serial) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.ring_mutex);
    UpdateFinishedWrites();
    if (dt_on_) [[unlikely]] DtTakeScan(min_serial);  // The ring as this take sees it
    int best = -1;
    for (int i = 0; i < kSlots; ++i) {
      const Slot& slot = s.slots[i];
      // (D1: an in-flight eligible slot is a candidate too while dl_allow_; RDR1's newest rule)
      if ((slot.state == kReady || (dl_allow_ && DlSlotEligible(i))) && slot.serial > min_serial &&
          (best < 0 || slot.serial > s.slots[best].serial)) {
        best = i;
      }
    }
    if (dl_launch_) [[unlikely]] DlAfterTakeLocked(best, nullptr);  // before shown_serial_ moves
    if (best >= 0) {
      s.slots[best].state = kReading;
      TakeSelectLocked(best);  // shown_serial_ = the selected pair (rolled back if its copy fails)
      ring_width_ = s.width;  // fixed for the life of the ring
      ring_height_ = s.height;
      ring_generation_ = s.ring_generation;
    }
    return best;
  }

  void ReturnSlot(int index) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.ring_mutex);
    if (s.slots[index].state == kReading) s.slots[index].state = kReady;
  }

  // SELECTED vs SHOWN. The takes (TakeNewestSlot, xr_pace_presenter.inc TakeSlotForTarget) move shown_serial_ to the
  // pair they SELECT at once (D1 / D0 / G3 read it as the pick while its copy runs: unchanged); the pair is SHOWN only
  // once CopyToSwapchain (G3: SubmitCopy) returned true. Every false return of the copy comes before an accepted GPU
  // submit (CopyFail: a failed vkQueueSubmit leaves every resource it names unaffected, VK spec), so CopyRollback gives
  // the pair back: the slot (ReturnSlot -> kReady; an in-flight pick: DlRestore -> kWriting) AND shown_serial_ = its
  // value before the take (before this fix only DlRestore did that, for in-flight picks: a failed ready copy lost its
  // pair for good). Nothing else of the take is undone because nothing else was advanced by it: PaceChooseSlot only
  // fills this frame's pace_take_, which PaceAccount reads after the copy with new_image false (a repeat; a pick's late
  // / rescued / dropped / hit fields are counted for new images only); D1's reason is kDlCopyFail (taken, no new
  // image); D0 counts kCauseCopyFail. A copy that was submitted keeps its slot until its fence (copy_slot_ / its latch
  // record), as before.
  void TakeSelectLocked(int best) {
    take_prev_shown_ = shown_serial_;
    take_slot_ = best;
    take_serial_ = S().slots[best].serial;
    shown_serial_ = take_serial_;
  }
  // Every reason CopyToSwapchain / SubmitCopy returns false (copy_fail_why_), each before an accepted GPU submit:
  //   swapchain  no swapchain and CreateSwapchain failed (failed_ set: no copy for the session)
  //   gate       latch: Xr2dLatchGate - a draw a drain would wait behind is not done in 2 s (A3 XR2D)
  //   record     latch: no free XR-2 record even after Xr2Drain (Xr2BeginCopy)
  //   drawwait   fence_ path: the pending XR2D draw not done in 2 s (Xr2dBoundedWait; copy_pending_ kept)
  //   prefetch   D3: PfCopyImage has no image this XR frame (its finishing wait failed)
  //   acquire    xrAcquireSwapchainImage failed
  //   imgwait    xrWaitSwapchainImage not XR_SUCCESS (timeout: the image stays acquired, retried next frame)
  //   submit     vkQueueSubmit failed (the image was released unwritten; fence_ path: an empty submit re-signals fence_,
  //              failed_ when that fails too; latch: no empty submit, the free record's fence stays unsubmitted; the
  //              same for dldep)
  //   drain      SubmitCopy: Xr2Drain could not prove the pending records done (D1 wait error):
  //              nothing recorded or submitted, the image released unwritten
  //   dldep      D1: the CPU wait that replaced the XR-2's dependency failed (DlAddWait): not submitted
  enum CopyFail : int {
    kCfNone = 0, kCfSwapchain, kCfLatchGate, kCfRecord, kCfDrawWait, kCfPrefetch, kCfAcquire, kCfImageWait, kCfSubmit,
    kCfDrain, kCfDlDepend, kCfCount
  };
  void CopyRollback(int slot) {
    const bool inflight = dl_pick_.inflight;
    if (inflight) [[unlikely]] {
      DlRestore(slot);  // D1 [7b]: back to kWriting (never kReady)
    } else {
      ReturnSlot(slot);
    }
    if (take_slot_ == slot && shown_serial_ == take_serial_) shown_serial_ = take_prev_shown_;
    take_slot_ = -1;
    ++copy_rb_[inflight ? 1 : 0];
    ++copy_rb_why_[std::clamp(copy_fail_why_, 0, int(kCfCount) - 1)];
    copy_fail_why_ = kCfNone;
  }
  // The "XR prerec" line's tail: "" while no copy was rolled back in the window (the line is then byte-identical).
  std::string CopyRollbackTail() {
    const uint32_t n = copy_rb_[0] + copy_rb_[1];
    if (!n) return std::string();
    static const char* const kNames[kCfCount] = {"none",    "swapchain", "gate",   "record", "drawwait", "prefetch",
                                                 "acquire", "imgwait",   "submit", "drain",  "dldep"};
    std::string text = "; copy rollbacks " + std::to_string(n) + " (ready " + std::to_string(copy_rb_[0]) +
                       " inflight " + std::to_string(copy_rb_[1]) + ";";
    for (int k = 1; k < kCfCount; ++k)
      if (copy_rb_why_[k]) text += std::string(" ") + kNames[k] + " " + std::to_string(copy_rb_why_[k]);
    text += ")";
    copy_rb_[0] = copy_rb_[1] = 0;
    for (uint32_t& w : copy_rb_why_) w = 0;
    return text;
  }

  bool CaptureRequested() {
    if (S().files_dir.empty()) return false;
    struct stat info;
    return stat((S().files_dir + "/xr_capture_request").c_str(), &info) == 0;
  }

  // Room for `images` ring-sized RGBA8 images (2: xr_capture left + right; 4: xr_check source
  // left / right + swapchain layer 0 / 1). Called after the copy fence wait: nothing reads the
  // old buffer.
  bool EnsureCaptureBuffer(uint32_t images = 2) {
    State& s = S();
    Device& d = s.vk;
    const VkDeviceSize size = VkDeviceSize(ring_width_) * ring_height_ * 4 * images;
    if (capture_buffer_ && capture_buffer_size_ >= size) return true;
    if (capture_buffer_) d.DestroyBuffer(s.device, capture_buffer_, nullptr);
    if (capture_memory_) d.FreeMemory(s.device, capture_memory_, nullptr);
    capture_buffer_ = VK_NULL_HANDLE;
    capture_memory_ = VK_NULL_HANDLE;
    capture_mapped_ = nullptr;
    capture_buffer_size_ = 0;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (d.CreateBuffer(s.device, &info, nullptr, &capture_buffer_) != VK_SUCCESS) return false;
    VkMemoryRequirements requirements;
    d.GetBufferMemoryRequirements(s.device, capture_buffer_, &requirements);
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex =
        FindMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (allocate.memoryTypeIndex == UINT32_MAX ||
        d.AllocateMemory(s.device, &allocate, nullptr, &capture_memory_) != VK_SUCCESS ||
        d.BindBufferMemory(s.device, capture_buffer_, capture_memory_, 0) != VK_SUCCESS ||
        d.MapMemory(s.device, capture_memory_, 0, VK_WHOLE_SIZE, 0, &capture_mapped_) !=
            VK_SUCCESS) {
      return false;
    }
    capture_buffer_size_ = size;
    ++capture_gen_;  // An armed colour in the old buffer is gone
    return true;
  }

  void WriteCapture(bool right) {
    State& s = S();
    ++capture_count_;
    WriteCaptureFile(s.files_dir + "/xr_capture_" + std::to_string(capture_count_) + ".ppm",
                     size_t(capture_base_));
    if (right) {
      WriteCaptureFile(
          s.files_dir + "/xr_capture_" + std::to_string(capture_count_) + "_right.ppm",
          size_t(capture_base_) + size_t(ring_width_) * ring_height_ * 4);
    }
    // The captured publication's class (quest_n1::N1RefreshTag | kN1TagShowE; 0 = a publication through 885):
    // n1_tailcap.sh refuses to call an "on" capture SAME unless it shows a TAIL frame
    const std::string tag_path = s.files_dir + "/xr_capture_" + std::to_string(capture_count_) + ".txt";
    if (FILE* tag = std::fopen(tag_path.c_str(), "w")) {
      std::fprintf(tag, "n1_tag=%u\n", unsigned(capture_n1_tag_));
      std::fclose(tag);
    }
    // The request file may hold k (1..8): k consecutive captures (an empty file: one, as before).
    if (!AppswCaptureContinue()) std::remove((s.files_dir + "/xr_capture_request").c_str());
    if (const GhostHooks* ghost = g_ghost_hooks.load(std::memory_order_acquire)) [[unlikely]]  // Ghost 'C'
      if (ghost->capture) ghost->capture(uint32_t(capture_count_));
  }

  void WriteCaptureFile(const std::string& path, size_t offset) {
    FILE* file = std::fopen(path.c_str(), "wb");
    if (file) {
      std::fprintf(file, "P6\n%u %u\n255\n", ring_width_, ring_height_);
      const auto* pixels = static_cast<const uint8_t*>(capture_mapped_) + offset;
      std::vector<uint8_t> row(size_t(ring_width_) * 3);
      for (uint32_t y = 0; y < ring_height_; ++y) {
        const uint8_t* source = pixels + size_t(y) * ring_width_ * 4;
        for (uint32_t x = 0; x < ring_width_; ++x) {
          row[x * 3 + 0] = source[x * 4 + 0];
          row[x * 3 + 1] = source[x * 4 + 1];
          row[x * 3 + 2] = source[x * 4 + 2];
        }
        std::fwrite(row.data(), 1, row.size(), file);
      }
      std::fclose(file);
      QLOG(ANDROID_LOG_WARN, "XR capture written: %s", path.c_str());
    }
  }

  // ---- the copy without per-copy command memory ----
  // debug.gta4.xr_prerec, read on every copy (at most once per XR frame):
  //  0 = the M2..path: ResetCommandBuffer + Begin(ONE_TIME_SUBMIT) + record + End per copy; 1 = plan
  //  A: one command buffer per (ring slot, swapchain image, has_right), recorded once
  //      (no ONE_TIME_SUBMIT) and resubmitted; the whole set is rebuilt only when the ring or the
  //      swapchain changes (generations, extents, image handles);
  //  2 = plan B: the per-copy record into a pool made without RESET_COMMAND_BUFFER_BIT, reset as a
  //      whole with vkResetCommandPool(flags 0) (no RELEASE_RESOURCES: the driver keeps its memory).
  // One copy is in flight at most (fence_ is waited before every record / submit, and Frame skips
  // the copy while it is pending), so a pre-recorded buffer is never pending when it is submitted
  // again (no SIMULTANEOUS_USE) and the plan B pool is never reset under a pending buffer. All
  // modes record through RecordCopy: the same commands in the same order. xr_capture stays on 0.
  // G3 ceiling: debug.gta4.xr2_skip (measurement only), re-read once per second.
  static bool Xr2Skip() {
    static int64_t next_read = 0;
    static bool skip = false;
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now_ms >= next_read) {
      next_read = now_ms + 1000;
      char text[PROP_VALUE_MAX] = {};
      const bool now = __system_property_get("debug.gta4.xr2_skip", text) > 0 && text[0] == '1';
      if (now != skip) QLOG(ANDROID_LOG_WARN, "XR xr2_skip %d (G3 ceiling measurement: no swapchain copy)", int(now));
      skip = now;
    }
    return skip;
  }
  bool ts_pair_skip_ = false;
  static int PrerecMode() {
    char text[PROP_VALUE_MAX] = {};
    // Default 1 (xr_check bit-exact 16/16 in every mode; frame-timeline fps 25.2-26.1 -> 29.1-29.7,
    // 5/5 rounds): unset / empty = plan A, "0" = the old path.
    if (__system_property_get("debug.gta4.xr_prerec", text) <= 0) return 1;
    const long value = std::strtol(text, nullptr, 10);
    return value == 0 || value == 2 ? int(value) : 1;
  }

  // The copy commands of every mode (+ the xr_capture readback of the source on mode 0).
  // XRW: `win` (XrwSwapchainPlan; nullptr = the whole extent, always with XRW off, and with capture) = the rects of
  // layer 0 (from source) and layer 1 (from source_right), same offset in source and target.
  // XR2D: `draw` (Xr2dPrepare; nullptr = the copy below, untouched) = the XR-2 write as a draw (xr2d_presenter.inc
  // Xr2dRecordDraw, 4.4); never with capture (the capture copy keeps today's route).
  void RecordCopy(VkCommandBuffer command, VkImage target, VkImage source, VkImage source_right,
                  bool right, bool capture, const XrwRect* win = nullptr, const Xr2dDraw* draw = nullptr) {
    if (draw && !capture) [[unlikely]] {
      Xr2dRecordDraw(command, target, win, *draw);
      return;
    }
    Device& d = S().vk;
    VkImageMemoryBarrier before = ImageBarrier(target, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                                               VK_IMAGE_LAYOUT_UNDEFINED,
                                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2);
    // XRW: a windowed copy keeps the rest of the waited image (XR_KHR_vulkan_enable: COLOR_ATTACHMENT_OPTIMAL
    // after xrWaitSwapchainImage; this copy's `after` hands it back in that layout).
    if (win) [[unlikely]] before.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &before);
    VkImageCopy region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {std::min(ring_width_, swapchain_width_),
                     std::min(ring_height_, swapchain_height_), 1};
    if (win) [[unlikely]] {  // XRW: one copy per layer, its rect only
      XrwCopyRegion regions[2];
      const uint32_t n = XrwSwapchainRegions(win, region.extent.width, region.extent.height, regions);
      for (uint32_t i = 0; i < n; ++i) {
        VkImageCopy part = region;
        part.srcOffset = part.dstOffset = {regions[i].x, regions[i].y, 0};
        part.extent = {regions[i].width, regions[i].height, 1};
        part.dstSubresource.baseArrayLayer = regions[i].dst_layer;
        d.CmdCopyImage(command, regions[i].dst_layer == 0 ? source : source_right,
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &part);
      }
    } else {
      d.CmdCopyImage(command, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
      region.dstSubresource.baseArrayLayer = 1;
      d.CmdCopyImage(command, source_right, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    }
    if (capture) {
      VkBufferImageCopy readback{};
      readback.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      readback.imageExtent = {ring_width_, ring_height_, 1};
      readback.bufferOffset = capture_base_;  // The half of this pair (0 otherwise)
      d.CmdCopyImageToBuffer(command, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                             capture_buffer_, 1, &readback);
      if (right) {
        readback.bufferOffset = capture_base_ + VkDeviceSize(ring_width_) * ring_height_ * 4;
        d.CmdCopyImageToBuffer(command, source_right, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               capture_buffer_, 1, &readback);
      }
    }
    VkImageMemoryBarrier after = ImageBarrier(
        target, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 2);
    d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr,
                         1, &after);
  }

  // Mode 0 (and the fallback of 1 / 2): the per-copy reset of command_.
  VkCommandBuffer ResetRecordCopy(VkImage target, VkImage source, VkImage source_right, bool right,
                                  bool capture, const XrwRect* win = nullptr,  // (XRW: win)
                                  const Xr2dDraw* draw = nullptr) {            // (A3 XR2D: draw)
    Device& d = S().vk;
    d.ResetCommandBuffer(command_, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    d.BeginCommandBuffer(command_, &begin);
    RecordCopy(command_, target, source, source_right, right, capture, win, draw);
    d.EndCommandBuffer(command_);
    return command_;
  }

  // Plan A. fence_ is signalled (no pre-recorded buffer pending). VK_NULL_HANDLE = use mode 0.
  // G3: `sc` = the swapchain (B2 has two; today always 0: the same count and keys as before).
  VkCommandBuffer PrerecordedCopy(int slot, uint32_t image_index, VkImage target, VkImage source,
                                  VkImage source_right, bool right, int sc = 0,
                                  const XrwRect* win = nullptr,    // XRW: part of the key (off: {false})
                                  const Xr2dDraw* draw = nullptr) {  // A3 XR2D: {conv, neg, set gen} in the key
    if (prerec_failed_) return VK_NULL_HANDLE;
    State& s = S();
    Device& d = s.vk;
    const size_t swapchains = XrG3Writes(g3_mode_) ? size_t(G().targets) : 1u;  // mode 3: also before live
    size_t images = swapchain_images_.size();
    if (swapchains > 1) images = std::max(images, G().sw[1].images.size());
    const size_t count = size_t(kSlots) * images * 2 * swapchains;
    const size_t key = ((size_t(sc) * kSlots + size_t(slot)) * images + image_index) * 2 + (right ? 1u : 0u);
    bool stale = !prerec_pool_ || prerec_commands_.size() != count ||
                 prerec_ring_generation_ != ring_generation_ ||
                 prerec_swapchain_generation_ != swapchain_generation_ ||
                 prerec_extent_[0] != ring_width_ || prerec_extent_[1] != ring_height_ ||
                 prerec_extent_[2] != swapchain_width_ || prerec_extent_[3] != swapchain_height_;
    // A recorded buffer must name exactly the images of this copy (belt and braces over the
    // generations: a buffer from a pool without the reset bit cannot be re-recorded alone).
    if (!stale && prerec_keys_[key].recorded &&
        (prerec_keys_[key].target != target || prerec_keys_[key].source != source ||
         prerec_keys_[key].source_right != source_right || prerec_keys_[key].xrw != XrwMakeKey(win) ||
         prerec_keys_[key].xr2d != (draw ? draw->key : Xr2dKey{}))) {  // (A3 XR2D: off: {} == {})
      stale = true;
      ++prerec_mismatches_;
    }
    if (stale) {
      if (prerec_pool_) {
        // latch: other records' copies use this set (else nothing). A record left unproven (D1 wait error) may
        // still use it: no rebuild now (mode 0's drain then refuses the copy).
        if (!Xr2Drain(quest_xr2::kDrainRebuild)) return VK_NULL_HANDLE;
        d.DestroyCommandPool(s.device, prerec_pool_, nullptr);  // frees every buffer of the set
        prerec_pool_ = VK_NULL_HANDLE;
        ++prerec_rebuilds_;
      }
      prerec_commands_.clear();
      prerec_keys_.clear();
      bool ok = count > 0;
      if (ok) {
        VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool_info.flags = 0;  // recorded once from the initial state: no per-buffer reset
        pool_info.queueFamilyIndex = s.family;
        ok = d.CreateCommandPool(s.device, &pool_info, nullptr, &prerec_pool_) == VK_SUCCESS;
      }
      if (ok) {
        prerec_commands_.resize(count, VK_NULL_HANDLE);
        VkCommandBufferAllocateInfo command_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        command_info.commandPool = prerec_pool_;
        command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        command_info.commandBufferCount = uint32_t(count);
        ok = d.AllocateCommandBuffers(s.device, &command_info, prerec_commands_.data()) ==
             VK_SUCCESS;
      }
      if (!ok) {
        QLOG(ANDROID_LOG_ERROR, "XR prerec: pool / %zu buffers failed; plan A off", count);
        if (prerec_pool_) d.DestroyCommandPool(s.device, prerec_pool_, nullptr);
        prerec_pool_ = VK_NULL_HANDLE;
        prerec_commands_.clear();
        prerec_failed_ = true;
        return VK_NULL_HANDLE;
      }
      prerec_keys_.resize(count);
      prerec_ring_generation_ = ring_generation_;
      prerec_swapchain_generation_ = swapchain_generation_;
      prerec_extent_[0] = ring_width_;
      prerec_extent_[1] = ring_height_;
      prerec_extent_[2] = swapchain_width_;
      prerec_extent_[3] = swapchain_height_;
      QLOG(ANDROID_LOG_WARN,
           "XR prerec: set of %zu buffers (%d slots x %zu images x 2), ring gen %llu, swapchain "
           "gen %llu, rebuilds %u",
           count, kSlots, images, (unsigned long long)ring_generation_,
           (unsigned long long)swapchain_generation_, prerec_rebuilds_);
    }
    PrerecKey& entry = prerec_keys_[key];
    const VkCommandBuffer command = prerec_commands_[key];
    if (!entry.recorded) {
      VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
      begin.flags = 0;  // resubmitted; never pending twice (one copy in flight)
      if (d.BeginCommandBuffer(command, &begin) != VK_SUCCESS) {
        QLOG(ANDROID_LOG_ERROR, "XR prerec: begin failed; plan A off");
        prerec_failed_ = true;
        return VK_NULL_HANDLE;
      }
      RecordCopy(command, target, source, source_right, right, false, win, draw);
      if (d.EndCommandBuffer(command) != VK_SUCCESS) {
        QLOG(ANDROID_LOG_ERROR, "XR prerec: end failed; plan A off");
        prerec_failed_ = true;  // the buffer is invalid and its pool has no per-buffer reset
        return VK_NULL_HANDLE;
      }
      entry.recorded = true;
      entry.target = target;
      entry.source = source;
      entry.source_right = source_right;
      entry.xrw = XrwMakeKey(win);
      entry.xr2d = draw ? draw->key : Xr2dKey{};
      ++prerec_records_;
      ++prerec_records_total_;
    }
    return command;
  }

  // Plan B. fence_ is signalled (frame_command_ not pending). VK_NULL_HANDLE = use mode 0.
  VkCommandBuffer PoolResetCopy(VkImage target, VkImage source, VkImage source_right, bool right,
                                const XrwRect* win = nullptr,      // (XRW: win)
                                const Xr2dDraw* draw = nullptr) {  // (A3 XR2D: draw)
    if (frame_pool_failed_) return VK_NULL_HANDLE;
    State& s = S();
    Device& d = s.vk;
    if (!frame_pool_) {
      VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
      pool_info.flags = 0;  // no RESET_COMMAND_BUFFER_BIT: reset as a whole only
      pool_info.queueFamilyIndex = s.family;
      bool ok = d.CreateCommandPool(s.device, &pool_info, nullptr, &frame_pool_) == VK_SUCCESS;
      if (ok) {
        VkCommandBufferAllocateInfo command_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        command_info.commandPool = frame_pool_;
        command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        command_info.commandBufferCount = 1;
        ok = d.AllocateCommandBuffers(s.device, &command_info, &frame_command_) == VK_SUCCESS;
      }
      if (!ok) {
        QLOG(ANDROID_LOG_ERROR, "XR prerec: plan B pool failed; plan B off");
        if (frame_pool_) d.DestroyCommandPool(s.device, frame_pool_, nullptr);
        frame_pool_ = VK_NULL_HANDLE;
        frame_command_ = VK_NULL_HANDLE;
        frame_pool_failed_ = true;
        return VK_NULL_HANDLE;
      }
    }
    // flags 0: keep the pool's memory. A failed reset / begin / end leaves frame_command_ unusable
    // (an invalid buffer must not be submitted): plan B off, this copy on the old path.
    if (d.ResetCommandPool(s.device, frame_pool_, 0) != VK_SUCCESS) {
      QLOG(ANDROID_LOG_ERROR, "XR prerec: plan B pool reset failed; plan B off");
      frame_pool_failed_ = true;
      return VK_NULL_HANDLE;
    }
    ++pool_resets_;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (d.BeginCommandBuffer(frame_command_, &begin) != VK_SUCCESS) {
      QLOG(ANDROID_LOG_ERROR, "XR prerec: plan B begin failed; plan B off");
      frame_pool_failed_ = true;
      return VK_NULL_HANDLE;
    }
    RecordCopy(frame_command_, target, source, source_right, right, false, win, draw);
    if (d.EndCommandBuffer(frame_command_) != VK_SUCCESS) {
      QLOG(ANDROID_LOG_ERROR, "XR prerec: plan B end failed; plan B off");
      frame_pool_failed_ = true;
      return VK_NULL_HANDLE;
    }
    return frame_command_;
  }

  // Frees the command memory of the modes that are not `mode` (fence_ signalled: nothing of them
  // is pending), so the gpumem / CPU of an arm is that arm's own and a later mode 0 is the old
  // path with nothing else allocated. Called on a debug.gta4.xr_prerec change only.
  void ReleaseOtherModes(int mode) {
    State& s = S();
    Device& d = s.vk;
    if (mode != 1 && prerec_pool_) {
      d.DestroyCommandPool(s.device, prerec_pool_, nullptr);
      prerec_pool_ = VK_NULL_HANDLE;
      prerec_commands_.clear();
      prerec_keys_.clear();
    }
    if (mode != 2 && frame_pool_) {
      d.DestroyCommandPool(s.device, frame_pool_, nullptr);
      frame_pool_ = VK_NULL_HANDLE;
      frame_command_ = VK_NULL_HANDLE;
    }
  }

  // xr_check: <files>/xr_check_request (needs debug.gta4.xr_check 1 at launch). The copy of the
  // current mode is followed, in the same submit, by a readback of the source eyes and of both
  // swapchain layers; the copy is an exact one (UNORM -> SRGB bits, same extent), so every mode
  // must give swapchain layer == source byte for byte.
  bool CheckRequested() {
    if (S().files_dir.empty()) return false;
    struct stat info;
    return stat((S().files_dir + "/xr_check_request").c_str(), &info) == 0;
  }

  bool EnsureCheckCommand() {
    if (check_command_) return true;
    State& s = S();
    VkCommandBufferAllocateInfo command_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    command_info.commandPool = pool_;
    command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_info.commandBufferCount = 1;
    return s.vk.AllocateCommandBuffers(s.device, &command_info, &check_command_) == VK_SUCCESS;
  }

  void RecordCheck(VkImage target, VkImage source, VkImage source_right, bool right) {
    Device& d = S().vk;
    const VkCommandBuffer command = check_command_;
    d.ResetCommandBuffer(command, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    d.BeginCommandBuffer(command, &begin);
    // After the copy's own final barrier (earlier in the same submit).
    VkImageMemoryBarrier to_source = ImageBarrier(
        target, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 2);
    d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_source);
    const VkDeviceSize image_size = VkDeviceSize(ring_width_) * ring_height_ * 4;
    VkBufferImageCopy readback{};
    readback.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    readback.imageExtent = {ring_width_, ring_height_, 1};
    d.CmdCopyImageToBuffer(command, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, capture_buffer_, 1,
                           &readback);
    if (right) {
      readback.bufferOffset = image_size;
      d.CmdCopyImageToBuffer(command, source_right, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                             capture_buffer_, 1, &readback);
    }
    for (uint32_t layer = 0; layer < 2; ++layer) {
      readback.bufferOffset = image_size * (2 + layer);
      readback.imageSubresource.baseArrayLayer = layer;
      d.CmdCopyImageToBuffer(command, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, capture_buffer_,
                             1, &readback);
    }
    // Back to the layout the copy hands the compositor (contents kept); readback host-visible.
    VkImageMemoryBarrier to_color = ImageBarrier(
        target, 0, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 2);
    VkMemoryBarrier to_host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                         0, 1, &to_host, 0, nullptr, 1, &to_color);
    d.EndCommandBuffer(command);
  }

  // Compares in process (RGBA bytes) and writes the four images as PPM (RGB).
  void WriteCheck(bool right, int mode) {
    State& s = S();
    ++check_count_;
    const size_t image_size = size_t(ring_width_) * ring_height_ * 4;
    const auto* bytes = static_cast<const uint8_t*>(capture_mapped_);
    size_t differ[2] = {0, 0};
    // XRW: a windowed XR-2 copy is judged inside its check rects (need + guard) only.
    const bool xrw = xrw_check_win_;
    size_t xrw_outside[2] = {0, 0};
    for (int eye = 0; eye < 2; ++eye) {
      const uint8_t* source = bytes + ((eye == 1 && right) ? image_size : 0);
      const uint8_t* layer = bytes + image_size * (2 + eye);
      if (xrw) [[unlikely]] {
        const XrwDiff dd = XrwCompare(source, layer, ring_width_, ring_height_, xrw_check2_[eye]);
        differ[eye] = dd.in_rect;
        xrw_outside[eye] = dd.outside;
        continue;
      }
      if (std::memcmp(source, layer, image_size) != 0) {
        for (size_t i = 0; i < image_size; ++i) differ[eye] += source[i] != layer[i];
      }
    }
    if (xrw) [[unlikely]] {
      char l[64], r[64];
      XrwFormatRect(l, sizeof(l), xrw_check2_[0]);
      XrwFormatRect(r, sizeof(r), xrw_check2_[1]);
      QLOG(ANDROID_LOG_WARN,
           "XR check %u xrw: judged in rect L %s R %s (neg %d): in-rect differ L %zu R %zu, outside (not judged) "
           "L %zu R %zu",
           check_count_, l, r, XW().neg.load(std::memory_order_relaxed), differ[0], differ[1], xrw_outside[0],
           xrw_outside[1]);
    }
    // A3 XR2D (7.1): a check that drew adds ring pre == post, outside kept, the control verdict (an empty tail
    // otherwise: the line is today's).
    std::string xr2d_tail;
    bool xr2d_fail = false;
    if (xr2d_check_draw_) [[unlikely]] xr2d_tail = Xr2dCheckJudge(right, differ, &xr2d_fail);
    QLOG(ANDROID_LOG_WARN,
         "XR check %u mode %d %ux%u stereo %d: left %s (%zu bytes differ), right %s (%zu bytes "
         "differ)%s -> %s",
         check_count_, mode, ring_width_, ring_height_, int(right), differ[0] ? "DIFFERS" : "equal",
         differ[0], differ[1] ? "DIFFERS" : "equal", differ[1], xr2d_tail.c_str(),
         differ[0] || differ[1] || xr2d_fail ? "FAIL" : "PASS");
    const std::string base = s.files_dir + "/xr_check_" + std::to_string(check_count_) + "_m" +
                             std::to_string(mode);
    WriteCaptureFile(base + "_src_left.ppm", 0);
    WriteCaptureFile(base + "_src_right.ppm", right ? image_size : 0);
    WriteCaptureFile(base + "_sc_left.ppm", image_size * 2);
    WriteCaptureFile(base + "_sc_right.ppm", image_size * 3);
    std::remove((s.files_dir + "/xr_check_request").c_str());
  }

  // Copies ring slot `index` into a new swapchain image.
  // CX365, XR owner only. Nothing is appended to D0. Frame counters wrap at
  // every report, so the primary key is the exact D0 t_wait_ret timestamp.
  struct Cx365 {
    using I = int64_t;
    using U = uint32_t;
    struct Release {
      uint64_t number = 0;
      I key = 0, delta = 0;
      int result = 0, submitted = 0, failed_since = 0;
    };
    struct Wait {
      I key = 0, delta = 0, duration = 0, limit = 0;
      U frame = 0, ring = 0, image = 0, fresh = 0, chains = 0;
      int result = 0;
    };
    struct Pair { Wait first{}, next{}; Release before{}; };
    static constexpr U capacity = 16;
    Release history[2][capacity]{};
    Pair pending[2]{}, ready[2]{};
    uint64_t seq = 0, generation = 0;
    bool on = false;

    void init(bool d0, bool supported) {
      on = false;
      if (!d0 || !supported) return;
      char value[PROP_VALUE_MAX]{};
      on = __system_property_get("debug.gta4.cx365", value) == 1 && value[0] == '1';
    }
    void primary(uint64_t gen) {
      finish();
      generation = gen;
      seq = 0;
      for (auto& chain : history) for (auto& h : chain) h = {};
    }
    // Every release returning an XR success, including drain/submit failure.
    // "submitted" is independent of release success. Never infer a present.
    void release(const quest_dt::FrameRec& f, int c, U index, XrResult result, bool submitted, I after) {
      if (c < 0 || c > 1) return;
      if (XR_SUCCEEDED(result)) ++seq;
      if (index >= capacity) return;
      auto& h = history[c][index];
      if (XR_FAILED(result)) { h.failed_since = int(result); return; }
      h = {seq, f.t_wait_ret, after - f.t_wait_ret, int(result), int(submitted), 0};
    }
    // At most one try per chain in PlanFrame. The next try can be many
    // frames later. Report its physical index and fresh-acquire status even
    // on mismatch, rather than silently pairing unrelated acquisitions.
    void observe(const quest_dt::FrameRec& f, int c, U index, bool fresh, U chains,
                 I limit, I before, I after, XrResult result) {
      if (c < 0 || c > 1 || f.t_wait_ret <= 0) return;
      auto& p = pending[c];
      if (!p.first.key && result != XR_TIMEOUT_EXPIRED) return;
      Wait w{f.t_wait_ret, before - f.t_wait_ret, after - before, limit,
             U(f.frame), f.ring_serial, index, U(fresh), chains, int(result)};
      if (p.first.key) {
        p.next = w;
        ready[c] = p;
        p = {};
      }
      if (result == XR_TIMEOUT_EXPIRED) {
        p.first = w;
        if (index < capacity) p.before = history[c][index];
        else p.before.failed_since = INT32_MIN;
      }
    }
    void emit(int chain, Pair& p) {
      if (!p.first.key) return;
      const auto& w = p.first;
      const auto& h = p.before;
      const auto& n = p.next;
      QLOG(ANDROID_LOG_WARN,
           "CX365 t=%lld f=%u r=%u g=%llu c=%d,%u,%u w=%u,%lld,%lld,%lld "
           "p=%llu,%lld,%lld,%d,%d,%d n=%lld,%u,%u,%lld,%lld,%lld,%d",
           (long long)w.key, w.frame, w.ring, (unsigned long long)generation, chain, w.image, w.chains,
           w.fresh, (long long)w.delta, (long long)w.duration, (long long)w.limit,
           (unsigned long long)h.number, (long long)h.key, (long long)h.delta,
           h.result, h.submitted, h.failed_since, (long long)n.key, n.image, n.fresh,
           (long long)n.delta, (long long)n.duration, (long long)n.limit, n.result);
      p = {};
    }
    void afterFrame() {
      for (int c = 0; c < 2; ++c) emit(c, ready[c]);
    }
    void finish() {
      afterFrame();
      for (int c = 0; c < 2; ++c) emit(c, pending[c]);
    }
  } cx365_{};

  bool CopyToSwapchain(int index) {
    State& s = S();
    Device& d = s.vk;
    Xr& x = X();
    copy_fail_why_ = kCfNone;  // (set at every false return below / in SubmitCopy)
    if (swapchain_ == XR_NULL_HANDLE && !CreateSwapchain(ring_width_, ring_height_)) {
      failed_ = true;
      copy_fail_why_ = kCfSwapchain;
      return false;
    }
    if (Xr2Latch()) [[unlikely]] {
      // debug.gta4.xr_inflight 2 / 3: only the record this copy takes must be free - Frame reaped the signalled
      // ones; the others stay on the GPU (their command buffers are keyed by their own held slots).
      const auto block_start = std::chrono::steady_clock::now();
      // A3 XR2D (8.4): a copy that would drain behind pending draws waits for them bounded first (false: no new
      // image this XR frame, no unbounded wait; launched rings only).
      const bool gate = !xr2d_launch_ || Xr2dLatchGate();
      const bool have = gate && Xr2BeginCopy();
      copy_block_ms_ += std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - block_start).count();
      if (!have) {
        copy_fail_why_ = gate ? kCfRecord : kCfLatchGate;
        return false;
      }
    } else {
      // The previous copy must be done before its command buffer is reused.
      AppswP2FenceGate();  // Bounded wait for a P2 submit, its fence trip (nothing unless live)
      {
        const auto block_start = std::chrono::steady_clock::now();
        if (xr2d_pending_draw_) [[unlikely]] {
          // A3 XR2D (8.4), defence in depth: unreachable today (Frame calls this only after it saw fence_ signalled,
          // and clears xr2d_pending_draw_ there; Frame's GetFenceStatus poll + the 500 ms watchdog keep this path
          // non-blocking). Were it reached: 250 ms slices up to 2 s, a timeout = no new image this XR frame (the
          // slot stays held, Frame polls fence_), one fence event.
          const bool done = Xr2dBoundedWait(fence_, -1);
          copy_block_ms_ += std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() - block_start).count();
          if (!done) {
            copy_pending_ = true;
            copy_fail_why_ = kCfDrawWait;
            return false;
          }
          xr2d_pending_draw_ = false;
        } else {
          d.WaitForFences(s.device, 1, &fence_, VK_TRUE, UINT64_MAX);
          copy_block_ms_ += std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() - block_start).count();
        }
      }
      int xr2_pair = -1;  // XR2D: the pair read now (a draw's feeds the trip)
      double xr2_ns = -1.0;
      XrTsXr2Finished(&xr2_pair, &xr2_ns);  // The previous copy's XR-2 pair (fence_ signalled)
      if (dt_on_) [[unlikely]] DtXr2Collected(xr2_pair, dt_fence_seen_ns_ ? dt_fence_seen_ns_ : DtMonoNs());
      if (xr2d_launch_) [[unlikely]] Xr2dNotePair(xr2_pair, xr2_ns);
      if (copy_slot_ >= 0) {
        ReturnSlot(copy_slot_);
        copy_slot_ = -1;
      }
    }
    // debug.gta4.xr_prefetch set at launch only: a waited ticket = no XR call; an acquired one is finished inline with
    // today's 100 ms; none = today's path below (xr_prefetch_presenter.inc PfCopyImage).
    if (pf_launch_) [[unlikely]] {
      uint32_t pf_image = 0;
      const int pf_got = PfCopyImage(&pf_image);
      if (pf_got == 0) {
        copy_fail_why_ = kCfPrefetch;
        ++swb_.wait_fail;  // SWB: the prefetch had no colour image either
        return false;
      }
      if (pf_got > 0) return SubmitCopy(index, 0, pf_image);
    }
    // vr-sw-live C2 (xr_chains_logic.h): two colour chains while AppSW is live; one chain = the code below, as today.
    ChainsTick();
    if (chains_.chains > 1) return CopyChains(index);
    // An image whose wait timed out stays acquired (releasing an image that
    // was not waited is XR_ERROR_CALL_ORDER_INVALID and would leave it
    // acquired for good); the wait is retried on the next frame.
    const bool cx365_fresh = dt_on_ && cx365_.on && acquired_index_ < 0;
    if (acquired_index_ < 0) {
      uint32_t image_index = 0;
      XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
      if (dt_on_) [[unlikely]] DtAcqBegin();  // The acquire / image-wait split
      const XrResult acquired = x.AcquireSwapchainImage(swapchain_, &acquire, &image_index);
      if (dt_on_) [[unlikely]] DtAcqEnd();
      if (XR_FAILED(acquired)) {
        ++acquire_failures_;
        last_failure_ = acquired;
        copy_fail_why_ = kCfAcquire;
        return false;
      }
      acquired_index_ = int(image_index);
    }
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    // 100 ms off, 12 ms live, 2 ms on a stuck AppSW chain. A very early
    // driving wake may spend up to 6 ms more on the first live wait.
    // debug.gta4.xr_imgwait_us overrides, including an explicit 12000.
    // vr-sw-live (freeze): the rule is unchanged; a long run of failed waits is only logged (the runtime held all 3
    // images of the one colour chain for ~28.6 s cycles - a longer wait does not get one back, the freeze).
    wait.timeout = XrDuration(ColorWaitNs());
    if (sw_fourth_live_ && pace_live_ && pace_grid_ && sw_rot_live_ &&
        pace_ahead_ns_ == 4*pace_pair_ns_ && dl_launch_ && dl_allow_ &&
        dl_pick_.taken && !dl_pick_.inflight && !color_wait_fail_run_ &&
        color_wait_prop_ns_==0 && SwAppswLive() && session_state_==XR_SESSION_STATE_FOCUSED) {
      wait.timeout = XrDuration(quest_sw_recover::EarlyColorBudget(
          int64_t(wait.timeout),M29MonoNs(),dl_pdt_ns_,pace_pair_ns_));
    }
    if (dt_on_) [[unlikely]] DtImageSleep();  // D0 injection bit 8 (H-image): 1..10 ms here only
    const int64_t cx365_begin = dt_on_ && cx365_.on ? DtMonoNs() : 0;
    const XrResult waited = x.WaitSwapchainImage(swapchain_, &wait);
    if (dt_on_) [[unlikely]] DtImgWaitEnd();
    if (cx365_begin) [[unlikely]]
      cx365_.observe(dt_cur_, 0, uint32_t(acquired_index_), cx365_fresh, 1, wait.timeout,
                     cx365_begin, dt_cur_.t_img_wait_end, waited);
    if (waited != XR_SUCCESS) {
      if (AppswColorStuckLog(++color_wait_fail_run_))
        QLOG(ANDROID_LOG_WARN, "xr imgwait: %u colour image waits failed in a row (info chained %u frames ago, appsw %s): "
             "the runtime holds every image of the colour chain, the picture is frozen (ATW only)", color_wait_fail_run_,
             color_info_since_, m29_appsw_ ? "live" : "off");
      ++wait_failures_;
      ++swb_.wait_fail;  // SWB
      last_failure_ = waited;
      copy_fail_why_ = kCfImageWait;
      return false;
    }
    if (color_wait_fail_run_ >= kAppswColorStuckFrames)
      QLOG(ANDROID_LOG_WARN, "xr imgwait: colour image back after %u failed waits in a row", color_wait_fail_run_);
    color_wait_fail_run_ = 0;
    const uint32_t image_index = uint32_t(acquired_index_);
    acquired_index_ = -1;
    if (pf_launch_) [[unlikely]] PfTodayWaited();  // The copy wait sample of today's path
    return SubmitCopy(index, 0, image_index);
  }

  // The copy of ring slot `index` into the waited image `image_index` of swapchain `sc` (today: 0, the one swapchain;
  // G3 mode 2: the target's), its submit on the XR queue and the release right after it. fence_ is signalled (nothing
  // of the previous copy pending). `wait_value` (G3 only, 0 = none): the image had a G3 write on the game's queue
  // whose timeline value the XR thread saw reached; the submit waits that value (a no-op stall that orders the two
  // queues formally).
  // 3S: timings only, no waits or changes in the submitted commands.
  using CxTime = std::chrono::steady_clock;
  struct CxStat {
    uint32_t n=0, h=0, mask=0, s=0, p2=0, fail=0;
    int64_t sum[11]{};
  } cx_stat[2]{};
  int64_t cx_mask=0, cx_alpha=0, cx_end=0, cx_wait=0;
  static int64_t CxNs(CxTime::time_point b,CxTime::time_point a){
    return std::chrono::duration_cast<std::chrono::nanoseconds>(b-a).count();
  }
  void CxReport(){
    for(int i=0;i<2;i++){
      auto& a=cx_stat[i];
      if(a.n){
        auto u=[&a](int j) {return double(a.sum[j])/(1000.0*a.n);};
        QLOG(ANDROID_LOG_WARN, "CXPT inflight=%d n=%u hud=%u mask=%u scope=%u p2=%u fail=%u us pre=%.2f main=%.2f hud=%.2f scope=%.2f p2=%.2f submit=%.2f mask=%.2f alpha=%.2f end=%.2f quadwait=%.2f rec=%.2f",
             i,a.n,a.h,a.mask,a.s,a.p2,a.fail,u(0),u(1),u(2),u(3),u(4),u(5),u(6),u(7),u(8),u(9),u(10));
      }
      a=CxStat{};
    }
  }
  bool SubmitCopy(int index, int sc, uint32_t image_index, uint64_t wait_value = 0) {
    const auto cx_start=CxTime::now();
    State& s = S();
    Device& d = s.vk;
    Xr& x = X();
    // With P2 live the buffer holds two pairs (ping-pong: this pair's colour and the armed N-1, no CPU copy);
    // capture_base_ = this pair's half (0 when P2 is not live: as before).
    // (A3 XR2D: none while a latch record of a timed-out xr_check still writes capture_buffer_; xr2d_check_stuck_rec_
    // is always -1 otherwise)
    // (D1: never for an in-flight pick: a capture / check copy waits its fence on the CPU)
    const bool capture = !dl_pick_.inflight && xr2d_check_stuck_rec_ < 0 && CaptureRequested() &&
                         EnsureCaptureBuffer(AppswP2CaptureImages());
    capture_base_ = AppswP2CaptureBase(capture);
    // xr_check (copy of the current mode + swapchain readback); xr_capture wins. Looked for
    // only on a debug.gta4.xr_check launch (no extra stat() per copy otherwise).
    bool check = false;
    if (!capture && check_swapchain_ && !dl_pick_.inflight && xr2d_check_stuck_rec_ < 0 && CheckRequested()) {
      check = ring_width_ == swapchain_width_ && ring_height_ == swapchain_height_ &&
              EnsureCaptureBuffer(4) && EnsureCheckCommand();
      if (!check) {
        QLOG(ANDROID_LOG_ERROR, "XR check unavailable (ring %ux%u, swapchain %ux%u)", ring_width_,
             ring_height_, swapchain_width_, swapchain_height_);
        std::remove((s.files_dir + "/xr_check_request").c_str());
      }
    }
    const VkImage target = sc == 0 ? swapchain_images_[image_index] : G().sw[sc].images[image_index];
    const VkImage source = s.slots[index].image;
    const bool right = s.slots[index].has_right;
    const VkImage source_right = right ? s.slots[index].right : source;
    // A3 XR2D (4.5, 8.5): the draw decision (a ring launched with debug.gta4.xr2_draw 1 / 2 only; nullptr = today's
    // copy: prop 0, capture, xr2_skip, sc / extent / g3 / nd_post_oracle, calibration, trip, ...).
    const Xr2dDraw* draw = nullptr;
    if (xr2d_launch_) [[unlikely]] {
      draw = Xr2dPrepare(index, image_index, sc, capture, right);
      if (draw && check && !EnsureCaptureBuffer(kXr2dCheckImages)) {  // + ring pre L / R, target pre layer 0 / 1
        // (EnsureCaptureBuffer freed the 4-image buffer before it failed: nothing may read or write it now)
        QLOG(ANDROID_LOG_ERROR, "xr2d: xr_check capture buffer (8 images) failed; this check is cancelled");
        std::remove((s.files_dir + "/xr_check_request").c_str());
        check = false;
      }
    }
    xr2d_cur_draw_ = draw != nullptr;
    // G0 (gta4_quest_xr_ts): the XR-2 pair for [begin, copy, end] around a plain copy; off = none, the
    // submit is {copy} as before. Armed before record_start: its one-time Ensure stays out of record_ms_.
    VkCommandBuffer ts_begin = VK_NULL_HANDLE, ts_end = VK_NULL_HANDLE;
    // (latch: the pair of this copy's record; off: xr2_cur_ -1, the two pairs in turn as before) (A3 XR2D: forced on
    // around every draw, whatever gta4_quest_xr_ts: the draw's price + the trip)
    int ts_pair = XrTsXr2Arm(!capture && !check, &ts_begin, &ts_end, xr2_cur_,
                             Xr2Latch() ? quest_xr2::kMaxRecords : 2, draw != nullptr);
    if (draw && !check && ts_pair < 0) [[unlikely]] {  // A3 XR2D (8.2): no pair = no hard / slow trip: no draw
      Xr2dNoPair();
      draw = nullptr;
      xr2d_cur_draw_ = false;
    }
    // XRW (xr_win_presenter.inc): the XR-2 rects (nullptr = the whole copy; XRW off: always).
    XrwRect xrw_copy[2];
    const XrwRect* xrw2 = nullptr;
    if (XW().mode.load(std::memory_order_relaxed)) [[unlikely]] xrw2 = XrwSwapchainPlan(index, sc, capture, xrw_copy);
    // A3 XR2D (7.1): an xr_check of a draw also reads the ring slot before the draw (ring pre) and, with
    // debug.gta4.xr2d_check_outside 1 under XRW, the target before it (outside kept); xr2d_check_full 1 judges the
    // whole copy rect instead of need + guard.
    VkCommandBuffer xr2d_pre = VK_NULL_HANDLE;
    if (draw && check) [[unlikely]] {
      if (xr2d_check_full_ && xrw2) {
        xrw_check2_[0] = xrw2[0];
        xrw_check2_[1] = xrw2[1];
      }
      xr2d_check_n_ = Xr2dRects(xrw2, ring_width_, ring_height_, right, draw->neg, xr2d_check_l_);
      xr2d_check_target_ = xr2d_check_outside_ && xrw2 != nullptr;
      xr2d_check_conv_ = draw->conv;
      xr2d_check_neg_ = draw->neg;
      xr2d_pre = Xr2dRecordPrecheck(target, source, source_right, right, xr2d_check_target_);
      xr2d_check_draw_ = xr2d_pre != VK_NULL_HANDLE;
      if (!xr2d_pre) QLOG(ANDROID_LOG_ERROR, "xr2d: xr_check pre-readback failed; judged without ring pre / outside");
    }
    using Clock = std::chrono::steady_clock;
    const auto record_start = Clock::now();
    // An Xr2Drain below that could not prove every pending record done (false: a D1 wait error; never without D1) -
    // nothing is recorded or submitted (a pending record may still use command_ / the plan A set / the capture
    // buffer), the waited image goes back unwritten as after a failed vkQueueSubmit; the caller rolls the pick back
    // (copy_fail_why_ drain).
    const auto drain_abort = [&]() {
      QLOG(ANDROID_LOG_ERROR, "XR copy: a drain left an XR-2 record unproven (D1 wait error); this copy is not submitted");
      XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
      const XrResult cx365_released = x.ReleaseSwapchainImage(ReleaseChain(sc, image_index), &release);
      if (dt_on_ && cx365_.on && !sc) [[unlikely]]
        cx365_.release(dt_cur_, layer_chain_, image_index - (layer_chain_ ? uint32_t(chain0_images_) : 0u),
                       cx365_released, false, DtMonoNs());
      xr2_cur_ = -1;
      xr2d_check_draw_ = false;
      xr2d_cur_draw_ = false;
      copy_fail_why_ = kCfDrain;
      return false;
    };
    // The property mode drives the switch / release; xr_capture only routes this one copy to 0
    // (it does not count as a switch and does not free the plan A set).
    const int wanted = PrerecMode();
    // latch: a capture / check copy (one command_ / check / capture buffers, waited right after the submit), modes 0 /
    // 2 (one buffer reused per copy) and a mode switch (pools freed) go with nothing else in flight.
    if (xr2_cur_ >= 0 && (capture || check || wanted != 1 || wanted != prerec_mode_)) [[unlikely]]
      if (!Xr2Drain(capture || check ? quest_xr2::kDrainCapture : quest_xr2::kDrainMode)) return drain_abort();
    if (wanted != prerec_mode_) {
      QLOG(ANDROID_LOG_WARN, "XR prerec: mode %d -> %d", prerec_mode_, wanted);
      prerec_mode_ = wanted;
      ReleaseOtherModes(wanted);  // after the fence_ wait above: nothing of them is pending
    }
    int mode = capture ? 0 : wanted;  // xr_capture keeps the old route
    VkCommandBuffer copy = VK_NULL_HANDLE;
    if (mode == 1) {
      copy = PrerecordedCopy(index, image_index, target, source, source_right, right, sc, xrw2, draw);
    } else if (mode == 2) {
      copy = PoolResetCopy(target, source, source_right, right, xrw2, draw);
    }
    if (copy == VK_NULL_HANDLE) {
      if (mode != 0) ++prerec_fallbacks_;
      if (xr2_cur_ >= 0 && mode != 0 && !Xr2Drain(quest_xr2::kDrainMode))  // latch: command_ may be in flight
        return drain_abort();
      mode = 0;
      copy = ResetRecordCopy(target, source, source_right, right, capture, xrw2, draw);
    }
    VkCommandBuffer commands[16] = {copy};  // as before plus up to three more HUD primary buffers (+ HUD-HELP 1219: 3)
    uint32_t command_count = 1;
    if (ts_pair >= 0) {
      commands[0] = ts_begin;
      commands[1] = copy;
      commands[2] = ts_end;
      command_count = 3;
    }
    if (xr2d_pre) [[unlikely]] {  // A3 XR2D: [ring / target pre, draw, check] (a check has no xr_ts pair)
      commands[1] = commands[0];
      commands[0] = xr2d_pre;
      command_count = 2;
    }
    if (check) {
      RecordCheck(target, source, source_right, right);
      commands[command_count++] = check_command_;
    }
    // G3 ceiling (measurement only, never a default): debug.gta4.xr2_skip 1 submits nothing (the fence
    // still signals), so the swapchain image keeps an old frame. Polled once per second.
    if (!capture && !check && Xr2Skip()) {
      if (ts_pair >= 0) XrTsXr2Submitted(ts_pair, false);
      ts_pair_skip_ = true;
      command_count = 0;
    }
    // P0 arm a6 (debug.gta4.xr_appsw_topo 2 only): the eye windows into the colour swapchain per eye.
    if (command_count > 0)
      if (VkCommandBuffer m29 = M29ColorCopy(source, source_right)) commands[command_count++] = m29;
    cx_mask=cx_alpha=cx_end=cx_wait=0;
    // Only the normal stereo XR2D path, after a successful ready-path HUD warm-up.
    // dl_pick_ is the XR thread's selection made with ring_mutex held. Do not sample
    // the changing XR1 fence or manipulate the taken slot here.
    bool cxhud_allow=false,cxhud_recorded=false,cxhud_quad=false;
    if (dl_pick_.inflight && cxhud_mode_) {
      ++cxhud_.flight;
      CxHudGate c;
      c.queue=dl_launch_ && dl_allow_ && !dl_session_off_ && !dl_hold_ && !failed_ &&
              dl_mode_==quest_dl::kDlSynth && dl_gate_==quest_dl::kDlGateOn && DlD().tl &&
              !wait_value && !g3_mode_ && (!dt_on_ || !dt_frame_bits_) && s.xr_queue;
      c.pick=dl_pick_.taken && dl_pick_.slot==index && dl_pick_.serial &&
             take_slot_==index && take_serial_==dl_pick_.serial;
      c.record=Xr2Latch() && xr2_cur_>=0 && xr2_cur_<xr2_res_.records &&
               xr2_cur_<quest_xr2::kMaxRecords && !xr2_ring_.At(xr2_cur_).pending &&
               Xr2SubmitFence() && hud_cmds_[1+xr2_cur_];
      c.output=command_count && command_count<=3 && copy && draw && !sc && right &&
               source && source_right && source_right!=source && target &&
               ring_width_==1440 && ring_height_==1488 && swapchain_width_==1440 && swapchain_height_==1488;
      c.plain=!capture && !check && !hud_dump_want_ && !hud_dump_rec_ &&
              !dl_capture_req_ && !hud_pending_ && xr2d_check_stuck_rec_<0 &&
              session_state_==XR_SESSION_STATE_FOCUSED && !menu::Visible() && !TheaterOn();
      c.cfg=!cxhud_stop_ && hud_mode_==1 && quest_hud::On() && hud_gate_ &&
            hud_eye_==1 && hud_place_==0 && hud_hide_==1 && !hud_fake_ && hud_alpha_ &&
            hud_split_.enabled && !hud_split_.broken && !hud_split_.entries.empty();
      c.warm=hud_has_image_ && hud_alpha_ok_ && !hud_failed_ && hud_sc_.swapchain &&
             hud_img_ && hud_cover_ && hud_zero_ && hud_img_view_ && hud_alpha_pipe_;
      const auto now=quest_hud::SteadyMs();
      c.wanted=quest_hud::QuadWriteWanted(now,hud_quad_wanted_ms_) &&
               cxhud_last_head_>0 && now>=cxhud_last_head_ && now-cxhud_last_head_<=90;
      c.stable=cxhud_not_drawn_==quest_hud::g_radar_not_drawn.load(std::memory_order_relaxed);
      c.pass=now-quest_hud::g_radar_ms.load(std::memory_order_relaxed);
      c.drawn=now-quest_hud::g_radar_drawn_ms.load(std::memory_order_relaxed);
      c.source=quest_hud::g_radar_drawn.load(std::memory_order_relaxed)>0 &&
               MinimapVerdictNow(now,quest_cutscene::kFreshMs)==quest_cutscene::kShow;
      const unsigned why=c.Refuse();
      if (why) ++cxhud_.reject[why];
      else {
        ++cxhud_.potential;
        if (cxhud_mode_==2) { cxhud_allow=true; ++cxhud_.admit; }
      }
    }
    // (every submit: the theater shows the picture with its own interface, and the panels need the ring at full size)
    HC().on.store(hud_mode_ == 1 && quest_hud::On() && hud_eye_ == 1 && hud_hide_ != 0 && g3_mode_ == 0 && !TheaterOn() &&
                      ring_width_ == swapchain_width_ && ring_height_ == swapchain_height_,
                  std::memory_order_relaxed);
    HC().radar.store(!hud_failed_, std::memory_order_relaxed);
    unsigned cx_h=command_count;
    const auto cx_hud=Clock::now();
    // HUD MODE RDR1 only: the minimap box -> the HUD quad image, the box covered in the eye layers. (the latch record
    // - AppSW's default - copies too, into its own command buffer)
    if (command_count > 0) {
      HudTail tail{};
      if (VkCommandBuffer hud = HudCopy(source, source_right, target, check, draw != nullptr, xr2_cur_,
                                        dl_pick_.inflight && !cxhud_allow, capture, s.slots[index], tail)) {
        if (cxhud_allow) {
          ++cxhud_.recorded;
          cxhud_recorded=true;
          cxhud_quad=hud_quad_written_;
        }
        commands[command_count++] = hud;
        for (uint32_t i = 0; i < tail.count; ++i) commands[command_count++] = tail.extra[i];
      }
      // HUD-HELP 1219: the help / subtitle box copies + covers (cached buffers; nothing while no part is drawn). Room is
      // kept for the scope (1) and the P2 pass (2).
      if (command_count + 3 < 16)
        command_count += HelpCopy(source, source_right, target, check, capture, dl_pick_.inflight, s.slots[index],
                                  commands + command_count, 16 - 3 - command_count);
    }
    const auto cx_scope=Clock::now();
    unsigned cx_s=command_count;
    // Vr-scope: the RDR1 sniper scope lens over both eye layers (a sniper in a VR hand only), after the HUD.
    if (command_count > 0)
      if (VkCommandBuffer scope = ScopeCopy(source, source_right, target, check, xr2_cur_, dl_pick_.inflight,
                                            s.slots[index].pose))
        commands[command_count++] = scope;
    const auto cx_p2=Clock::now();
    unsigned cx_p=command_count;
    // debug.gta4.xr_appsw 2 live: the MV / depth pass of this pair (+ its capture), same fence_.
    if (command_count > 0) AppswP2BeforeSubmit(index, capture, commands, &command_count);
    const auto submit_start = Clock::now();
    // latch: this copy's record fence (off: fence_, as before).
    VkFence submit_fence = Xr2SubmitFence();
    d.ResetFences(s.device, 1, &submit_fence);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = command_count;
    submit.pCommandBuffers = commands;
    VkTimelineSemaphoreSubmitInfo g3_wait{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    // (ALL_COMMANDS; TOP_OF_PIPE in a wait's second scope orders nothing)
    const VkPipelineStageFlags g3_stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    if (wait_value) {  // G3 only
      g3_wait.waitSemaphoreValueCount = 1;
      g3_wait.pWaitSemaphoreValues = &wait_value;
      submit.pNext = &g3_wait;
      submit.waitSemaphoreCount = 1;
      submit.pWaitSemaphores = &G().timeline;
      submit.pWaitDstStageMask = &g3_stage;
    }
    // D0 injection bit 1 (xr_dtrace_presenter.inc, debug.gta4.xr_dtrace 1 + xr_dt_inject bit 1 only): this XR-2 waits
    // the injection timeline value the recorder's next frame submit signals (30 ms watchdog), at ALL_COMMANDS (see
    // above). Never with the G3 wait, a capture / check, or an empty (xr2_skip) submit.
    VkTimelineSemaphoreSubmitInfo dt_wait{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    uint64_t dt_value = 0;
    VkSemaphore dt_sem = VK_NULL_HANDLE;
    const VkPipelineStageFlags dt_stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    if (dt_on_) [[unlikely]] {
      dt_value = DtInjValue(!wait_value && !capture && !check && command_count > 0, &dt_sem);
      if (dt_value) {
        dt_wait.waitSemaphoreValueCount = 1;
        dt_wait.pWaitSemaphoreValues = &dt_value;
        submit.pNext = &dt_wait;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &dt_sem;
        submit.pWaitDstStageMask = &dt_stage;
      }
    }
    // an in-flight pick only; never with the G3 wait: refused at launch: XR-2 waits xr1_tl >= the pair's serial at
    // ALL_COMMANDS (xr_dl_presenter.inc DlAddWait; a D0 bit-1 wait above is carried over).
    // False = the dependency could not be proven (its CPU-wait replacement failed): this XR-2 is NOT submitted.
    bool dl_dep = !dl_pick_.inflight || DlAddWait(submit);
    if (cxhud_recorded) {
      // On this path DlAddWait has no previous waits to merge. Prove a real, exact
      // ALL_COMMANDS dependency covers all submitted command buffers, including HUD.
      const bool ptr=submit.pWaitSemaphores==dl_sems_ && submit.pWaitDstStageMask==dl_stages_ &&
                     dl_tsi_.pWaitSemaphoreValues==dl_vals_;
      dl_dep=CxHudGate::Dep(dl_dep,submit.pNext==&dl_tsi_,submit.waitSemaphoreCount,
                           dl_tsi_.waitSemaphoreValueCount,ptr,dl_sems_[0]==DlD().tl,
                           dl_pick_.serial,dl_vals_[0],dl_stages_[0]==VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
      if (!dl_dep) cxhud_stop_=true;
    }
    // (measurement only) the time before vkQueueSubmit - the GPU cannot run this pair's ts_begin earlier (the lower
    // side of the late measurement's clock bound, DlRecordSubmitted -> quest_dl::DlObsBound).
    if (dl_launch_) [[unlikely]] dl_presub_ns_ = M29MonoNs();
    const VkResult submitted = dl_dep ? d.QueueSubmit(s.xr_queue, 1, &submit, submit_fence) : VK_NOT_READY;
    if (hg_launch_ && submitted == VK_SUCCESS) [[unlikely]] {
      CxPhaseComplete(true);
      HgXr2Submitted(0, dl_pick_.inflight);
    }  // D2 (stores)
    if (dt_on_) [[unlikely]]  // The XR-2 CPU submit, pending@submit, its ts pair -> this frame
      DtXr2Submitted(!ts_pair_skip_ && submitted == VK_SUCCESS ? ts_pair : -1, Xr2Latch() ? xr2_ring_.Pending() : 0,
                     submitted == VK_SUCCESS, capture || check, command_count == 0);
    if (!ts_pair_skip_) XrTsXr2Submitted(ts_pair, submitted == VK_SUCCESS);  // G0 (nothing when ts_pair < 0)
    const int ts_pair_submitted = !ts_pair_skip_ && submitted == VK_SUCCESS ? ts_pair : -1;  // (latch)
    ts_pair_skip_ = false;
    const auto submit_end = Clock::now();
    {
      auto& a=cx_stat[dl_pick_.inflight?1:0];
      ++a.n; a.h+=(cx_s!=cx_h); a.mask+=cx_mask!=0; a.s+=cx_p-cx_s; a.p2+=command_count-cx_p;
      a.fail+=submitted!=VK_SUCCESS;
      a.sum[0]+=CxNs(record_start,cx_start); a.sum[1]+=CxNs(cx_hud,record_start);
      a.sum[2]+=CxNs(cx_scope,cx_hud); a.sum[3]+=CxNs(cx_p2,cx_scope); a.sum[4]+=CxNs(submit_start,cx_p2);
      a.sum[5]+=CxNs(submit_end,submit_start); a.sum[6]+=cx_mask; a.sum[7]+=cx_alpha; a.sum[8]+=cx_end;
      a.sum[9]+=cx_wait; a.sum[10]+=CxNs(submit_start,record_start);
    }
    record_ms_[mode] += std::chrono::duration<double, std::milli>(submit_start - record_start).count();
    submit_ms_[mode] += std::chrono::duration<double, std::milli>(submit_end - submit_start).count();
    ++prerec_submits_[mode];
    if (capture) ++capture_submits_;
    if (check) ++check_submits_;
    if (cxhud_recorded) {
      if (submitted==VK_SUCCESS) {
        ++cxhud_.submitted;
        if (cxhud_quad) ++cxhud_.quads;
      } else {
        // Release order below stays unchanged. Do not expose an unsubmitted quad.
        ++cxhud_.fail; cxhud_stop_=true;
        if (cxhud_quad) hud_has_image_=false;
      }
    }
    HudReleaseQuad();  // C7 / vr-sw-live C2: the quad image goes back first, the colour image last
    HelpReleaseQuads();  // HUD-HELP 1219: the help / subtitle quad images too (only the ones this copy wrote)
    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    const XrResult cx365_released = x.ReleaseSwapchainImage(ReleaseChain(sc, image_index), &release);
    if (dt_on_ && cx365_.on && !sc) [[unlikely]]
      cx365_.release(dt_cur_, layer_chain_, image_index - (layer_chain_ ? uint32_t(chain0_images_) : 0u),
                     cx365_released, submitted == VK_SUCCESS, DtMonoNs());
    M29ColorAfterSubmit(submitted == VK_SUCCESS);  // P0 a6 (nothing unless M29ColorCopy recorded)
    HudAfterSubmit(submitted == VK_SUCCESS, submit_fence);  // nothing unless HudCopy recorded
    HelpAfterSubmit(submitted == VK_SUCCESS);  // HUD-HELP 1219 (nothing unless HelpCopy appended)
    ScopeAfterSubmit(submitted == VK_SUCCESS, submit_fence);  // Vr-scope (nothing unless ScopeCopy recorded)
    AppswP2AfterSubmit(submitted == VK_SUCCESS);   // Release MV / depth (nothing unless the pass was added)
    if (submitted != VK_SUCCESS) {
      if (dl_dep) QLOG(ANDROID_LOG_ERROR, "XR copy submit failed: %d", int(submitted));
      copy_fail_why_ = dl_dep ? kCfSubmit : kCfDlDepend;
      // fence_ path: keep fence_ signalled for the next copy's wait (CopyToSwapchain, UINT64_MAX). Never on a latch
      // record's fence - the record stays free (the ring never polls it) and the next copy takes it again and resets
      // it, so an empty submit there would leave the fence tied to queue work nobody tracks (reset / resubmitted
      // while pending: VUID-vkResetFences-pFences-01123). Unsignalled and unsubmitted (the reset above; a failed
      // submit leaves it so) is what that next ResetFences expects.
      if (xr2_cur_ < 0) {
        VkSubmitInfo empty{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        const VkResult refilled = d.QueueSubmit(s.xr_queue, 1, &empty, submit_fence);
        if (refilled != VK_SUCCESS) {  // fence_ would never signal: no copy for the session, not a hang
          QLOG(ANDROID_LOG_ERROR, "XR copy: the fence refill submit failed too: %d; XR copies stop", int(refilled));
          failed_ = true;
        }
      }
      if (hg_launch_) [[unlikely]] {
        CxPhaseComplete(false);
        HgXr2Submitted(0, false);
      }  // The frame decided (stores)
      xr2_cur_ = -1;  // (latch: the record stays free; the caller returns the slot)
      xr2d_check_draw_ = false;
      return false;
    }
    const int submit_record = xr2_cur_;  // (A3 XR2D: the check's bounded wait marks its record)
    if (xr2_cur_ >= 0) [[unlikely]] {
      Xr2Submitted(index, ts_pair_submitted);  // latch: the record holds the slot until its fence
      xr2_cur_ = -1;
    } else {
      copy_slot_ = index;
      copy_pending_ = true;
      if (xr2_res_.stats) [[unlikely]] Xr2Submitted(index, -1);  // N 1 with stats: the submit time
    }
    if (xr2d_launch_) [[unlikely]] Xr2dSubmitted(ts_pair_submitted);  // A3 XR2D: counters, pending draw, pair
    last_copy_sc_ = sc;  // The kHeld rule (4.1); unused in mode 0
    last_copy_index_ = int64_t(image_index);
    if (capture || check) {
      const auto stall_start = Clock::now();
      bool waited = true;
      if (check && xr2d_cur_draw_) [[unlikely]] {
        waited = Xr2dBoundedWait(submit_fence, submit_record);  // A3 XR2D (8.4): bounded behind a draw
      } else if (dl_launch_) [[unlikely]] {
        // D1 [7f]: bounded slices, never UINT64_MAX (false only on a device error: nothing written)
        waited = DlBoundedFenceWait(submit_fence, "capture / check");
      } else {
        if (dt_on_) [[unlikely]] DtBoundedFenceWait(submit_fence, "capture / check");  // D0 [ADD 7f]
        d.WaitForFences(s.device, 1, &submit_fence, VK_TRUE, UINT64_MAX);
      }
      // With P2 live only a complete pair (ok, N-1 = the armed colour) is written; others arm
      if (capture && waited && AppswP2CaptureTake(right)) {
        capture_n1_tag_ = s.slots[index].n1_tag;  // (xr_capture_N.txt)
        WriteCapture(right);
        AppswP2WriteCapture(capture_count_);  // xr_capture_mv_N / _depth_N .pfm + xr_capture_p2_N.txt
      }
      if (check && waited) WriteCheck(right, mode);
      if (check && !waited) [[unlikely]] {
        QLOG(ANDROID_LOG_ERROR, "xr2d: the xr_check submit is not done in 2 s; this check is skipped");
        xr2d_check_draw_ = false;
        // latch: no capture / check until that record is reaped (it still writes capture_buffer_); fence_ path: Frame
        // polls fence_ before the next copy (copy_pending_), so nothing reuses the buffer early
        if (submit_record >= 0) xr2d_check_stuck_rec_ = submit_record;
      }
      if (capture)  // The XR thread's stall per capture copy (census cap_us)
        AppswP2CaptureStall(std::chrono::duration<double, std::micro>(Clock::now() - stall_start).count());
    }
    if (right) ++stereo_frames_;
    return true;
  }

  void UpdatePoseLead(double age_ms) {
    if (pace_live_) [[unlikely]] {  // While lockstep is live the lead is the view-ahead A
      pose_lead_ns_ = double(pace_ahead_ns_);
      return;
    }
    static int64_t next_read = 0;
    static double fixed_ms = -1.0;
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now_ms >= next_read) {
      next_read = now_ms + 1000;
      char text[PROP_VALUE_MAX] = {};
      fixed_ms = __system_property_get("debug.gta4.xr_pose_lead", text) > 0
                     ? std::strtod(text, nullptr) : -1.0;
      if (fixed_ms < 0.0 && menu::Setting("head_predict", 0) == 1) fixed_ms = 0.0;
    }
    if (fixed_ms >= 0.0) {
      pose_lead_ns_ = std::min(fixed_ms, 200.0) * 1e6;
      return;
    }
    // Integrator towards a zero mean age (time constant ~1 s at 72 Hz).
    pose_lead_ns_ = std::clamp(pose_lead_ns_ + 0.015 * age_ms * 1e6, 0.0, 150e6);
  }

  void Frame() {
    Xr& x = X();
    XrFrameWaitInfo wait_info{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState frame_state{XR_TYPE_FRAME_STATE};
    if (dt_on_) [[unlikely]] DtFrameStart();  // Inject props (1 Hz), pulse, bit 4 SHAM sleep
    const auto wait_start = std::chrono::steady_clock::now();
    if (XR_FAILED(x.WaitFrame(session_, &wait_info, &frame_state))) return;
    wait_ms_ += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                          wait_start)
                    .count();
    if (pf_launch_) [[unlikely]] PfAfterWaitFrame(frame_state);  // The wake clock (prop set only)
    if (hg_launch_) [[unlikely]] HgAfterWaitFrame(frame_state);  // The wake (stores only)
    M29AfterWaitFrame(frame_state);  // nothing with the props unset
    if (dt_on_) [[unlikely]] DtAfterWait(frame_state, wait_start);
    XrFrameBeginInfo begin_info{XR_TYPE_FRAME_BEGIN_INFO};
    if (XR_FAILED(x.BeginFrame(session_, &begin_info))) return;
    ++frames_;
    period_ms_ = double(frame_state.predictedDisplayPeriod) * 1e-6;
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    touch_.Poll(session_state_ == XR_SESSION_STATE_FOCUSED);
    HudTick();  // HUD MODE (menu / debug.gta4.vr_hud), props once a second
    ScopeTick();  // Vr-scope: SCOPE rows / debug.gta4.vr_scope_* once a second, the 5 s "XR scope" line
    TheaterTick(frame_state);  // VR-HUD2 A: pause / loading -> the RDR1 theater (before the copy)
    PaceBeforePublish(frame_state);  // Grid, AUTO, live, lead = A (debug.gta4.pace unset: nothing)
    PublishHead(frame_state.predictedDisplayTime);
    const auto t1 = Clock::now();
    if (dt_on_) [[unlikely]] DtAfterPublish(t0, t1);  // + injection bit 2: the copy-phase sleep
    if (dl_launch_) [[unlikely]] DlFrameGate(frame_state);  // May in-flight pairs be taken now
    if (hg_launch_) [[unlikely]] {
      HgDev& phase_dev = HgD();
      if (phase_dev.mid.sem) {
        phase_dev.mid_vehicle.store(sw_fourth_live_,std::memory_order_relaxed);
        static const bool guide_mid = cx491::exact("debug.gta4.xr_guide_mid","1");
        const bool short_guide = guide_mid && sw_guide_order_ &&
            (pace_ahead_ns_ == 4*pace_pair_ns_ || pace_ahead_ns_ == 5*pace_pair_ns_);
        phase_dev.mid_guide.store(short_guide,std::memory_order_relaxed);
        static const bool guide_single = !cx491::exact("debug.gta4.xr_guide_k1","0");
        static const bool guide_start = cx491::exact("debug.gta4.xr_k1_start","1");
        static const bool cut_single = !cx491::exact("debug.gta4.xr_cut_k1","0");
        const bool guide = guide_single && (sw_guide_order_ || (guide_start && sw_guide_start_));
        static const bool drive_single = cx491::exact("ro.product.model","Quest 3") &&
            !cx491::exact("debug.gta4.xr_drive_k1","0");
        const bool drive = drive_single && sw_fourth_live_ && pace_ahead_ns_ == 4*pace_pair_ns_;
        const bool scene = (guide || (cut_single && sw_cut_single_)) &&
            (pace_ahead_ns_ == 4*pace_pair_ns_ || pace_ahead_ns_ == 5*pace_pair_ns_);
        phase_dev.mid_single.store(scene || drive, std::memory_order_release);
        phase_dev.mid_live.store(pace_live_ && pace_grid_ && !failed_ && frame_state.shouldRender &&
            session_state_ == XR_SESSION_STATE_FOCUSED && frame_state.predictedDisplayPeriod >= 27000000 &&
            frame_state.predictedDisplayPeriod <= 28500000, std::memory_order_release);
      }
      const bool cx_active = pace_live_ && pace_grid_ && pace_take_mode_ == 0 && pace_half_ == 0 &&
          dl_launch_ && dl_allow_ && !failed_ && session_state_ == XR_SESSION_STATE_FOCUSED &&
          frame_state.shouldRender && frame_state.predictedDisplayPeriod >= 27000000 &&
          frame_state.predictedDisplayPeriod <= 28500000 && hud_split_.enabled && !hud_split_.broken &&
          !hud_split_.entries.empty();
      phase_dev.cxql_epoch.store(cx_active ? phase_dev.xr_wake_epoch.load(std::memory_order_acquire) : 0,
                                 std::memory_order_release);
    }
    bool new_image = false;
    int64_t cm326_shown_ns = 0;
    bool copy_busy = false;
    // G3 (debug.gta4.xr_g3 2, or 3 once its calibration passed): the target decision (4.2 step 3) replaces the
    // copy block below.
    const bool g3_live = G3XrLive();
    if (g3_live) G3FrameImages(&new_image, &copy_busy);
    if (!g3_live && Xr2Latch()) [[unlikely]] {
      // debug.gta4.xr_inflight 2 / 3: every signalled record gives its slot back; busy only when all records are still
      // pending (one late copy no longer costs a whole XR frame and a game image at 36 Hz).
      if (!Xr2FrameReap()) {
        copy_busy = true;
        ++copy_busy_frames_;
      }
    } else if (!g3_live && copy_pending_) {
      if (S().vk.GetFenceStatus(S().device, fence_) == VK_SUCCESS) {
        copy_pending_ = false;
        if (dt_on_) [[unlikely]] DtXr2FenceSeen();
        xr2d_pending_draw_ = false;  // A3 XR2D (always false unless a draw was submitted)
        if (xr2_res_.stats) [[unlikely]] Xr2SingleSeen();  // N 1 with stats (prop 1)
        if (copy_slot_ >= 0) {
          ReturnSlot(copy_slot_);
          copy_slot_ = -1;
        }
      } else {
        copy_busy = true;
        ++copy_busy_frames_;
        if (xr2d_pending_draw_) [[unlikely]] Xr2dWatchPending();  // A3 XR2D (8.3): the 500 ms watchdog
      }
    }
    if (!g3_live && !failed_ && !copy_busy) {
      // While lockstep is live the mailbox takes by target XR frame (xr_pace_presenter.inc).
      const int slot = pace_live_ ? TakeSlotForTarget(frame_state) : TakeNewestSlot(shown_serial_);
      if (dt_on_) [[unlikely]] DtAfterTake(slot);  // pace_take_ still holds this take
      if (slot < 0) {
        ++take_none_;
        ++swb_.no_new;  // SWB
      }
      if (slot >= 0) {
        const HeadPose slot_pose = S().slots[slot].pose;
        // The take owns kReading. CopyToSwapchain may release the slot before we return.
        const int64_t cm326_pick_ns = S().slots[slot].cm326_submit_ns;
        if (CopyToSwapchain(slot)) {
          has_image_ = true;
          new_image = true;
          ++new_images_;
          // A frame without a pose keeps the last pose (projection) instead of
          // falling back to the flat quad for one frame.
          if (slot_pose.valid || !shown_pose_.valid) {
            shown_pose_ = slot_pose;
            if (slot_pose.valid && slot_pose.serial) cm326_shown_ns = cm326_pick_ns;
          } else {
            S().poseless_kept.fetch_add(1, std::memory_order_relaxed);
          }
          if (shown_pose_.valid) S().frames_with_pose.fetch_add(1, std::memory_order_relaxed);
        } else {
          CopyRollback(slot);  // the slot (D1 in-flight: DlRestore) and shown_serial_ back
        }
      }
    }
    if (dl_launch_) [[unlikely]] DlAfterImages(new_image, copy_busy);  // The frame's reason code
    M29AfterImages(new_image, frame_state, cm326_shown_ns);  // M0 first show / P0 repeats (props unset: nothing)
    PaceAfterImages(new_image, copy_busy, frame_state);  // P1a stats (debug.gta4.pace unset: nothing)
    if (hg_launch_) [[unlikely]] {
      CxPhaseComplete(!new_image);
      HgFrameDecided(new_image);
    }  // A no-copy frame decided (stores)
    XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    XrCompositionLayerSettingsFB layer_settings{XR_TYPE_COMPOSITION_LAYER_SETTINGS_FB};
    XrCompositionLayerProjectionView views[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
                                                 {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
    const XrCompositionLayerBaseHeader* layers[8];  // (C7: +2, minimap + ammo quads; HUD-HELP 1219: +2)
    XrCompositionLayerQuad menu_quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerQuad fps_quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerQuad notice_quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    uint32_t layer_count = 0;
    bool help_third = false;
    const HeadPose& rendered = shown_pose_;
    if (rendered.valid && rendered.display_time > 0) {
      const double age_ms = double(frame_state.predictedDisplayTime - rendered.display_time) * 1e-6;
      if (age_ms > -500.0 && age_ms < 1000.0) {
        pose_age_sum_ms_ += age_ms;
        pose_age_max_ms_ = std::max(pose_age_max_ms_, age_ms);
        ++pose_age_count_;
        UpdatePoseLead(age_ms);
      }
    }
    if (TheaterLayer(frame_state, g3_live, layers, layer_count)) {
      // VR-HUD2 A: the RDR1 theater (one opaque world-locked quad, no projection, no HUD quads)
    } else if (has_image_ && frame_state.shouldRender && rendered.valid && rendered.render_tan_w > 0.0f &&
        rendered.render_tan_h > 0.0f) {
      // Mono head-tracked view: both eyes show the frame at the pose and
      // frustum it was rendered with; the compositor reprojects the rotation.
      XrPosef pose;
      pose.orientation = {rendered.orientation[0], rendered.orientation[1],
                          rendered.orientation[2], rendered.orientation[3]};
      pose.position = {rendered.position[0], rendered.position[1], rendered.position[2]};
      const float w = std::atan(rendered.render_tan_w), h = std::atan(rendered.render_tan_h);
      // The left eye is rendered from the head pose, the right eye ipd further
      // along the head's right axis (quest_stereo).
      const float ipd = S().stereo_ipd.load(std::memory_order_relaxed);
      // E0 (vr_eye_center 1): the game camera (left eye) is ipd/2 left of the head point, so the eyes are at -ipd/2
      // / +ipd/2 like the real ones (0 / +ipd). E0 follow-up (xr_eye_logic.h LayerEyeOffsets): the left view at the
      // shift the camera hook tagged on this frame's pose (rendered.eye_shift), the right at tag + the frame's own
      // recorder ipd (rendered.frame_ipd, TagFrameStereoIpd; `ipd` here is usually the next frame's by now;
      // untagged: `ipd`); mode 2 = the first version (-ipd/2 of the present time).
      const quest_eye::LayerOffsets eye_off =
          quest_eye::LayerEyeOffsets(EyeCenterMode(), ipd, rendered.eye_shift, rendered.frame_ipd);
      for (uint32_t eye = 0; eye < 2; ++eye) {
        auto& view = views[eye];
        view.pose = pose;
        // Head position + off * head +x axis (first column of the rotation): xr_eye_logic.h LayerViewPosition, the
        // same arithmetic as (host-tested against it).
        float eye_p[3];
        quest_eye::LayerViewPosition(rendered.orientation, rendered.position, eye_off.off[eye], eye_p);
        view.pose.position = {eye_p[0], eye_p[1], eye_p[2]};
        if (rendered.eye_pos_valid) {  // E0 diagnostic: the submitted eye against the runtime's (same time)
          eye_err_.Add(int(eye), quest_eye::EyePosErr(rendered.orientation, rendered.position,
                                                      rendered.eye_pos[eye], eye_p));
        }
        view.fov = {-w, w, h, -h};
        view.subImage.swapchain = g3_live ? layer_swapchain_ : LayerChain();  // The last release's
        view.subImage.imageRect.extent = {int32_t(swapchain_width_), int32_t(swapchain_height_)};
        view.subImage.imageArrayIndex = eye;
        // Only the eye's own window of the shared frame (the stereo layer
        // renders just that part); the same outward rounding as there.
        float window[4];
        if (EyeWindow(int(eye), window)) {
          const float sw = float(swapchain_width_), sh = float(swapchain_height_);
          const int32_t x0 = int32_t(std::floor(window[0] * sw)),
                        y0 = int32_t(std::floor(window[1] * sh));
          const int32_t x1 = std::min(int32_t(std::ceil(window[2] * sw)), int32_t(swapchain_width_));
          const int32_t y1 = std::min(int32_t(std::ceil(window[3] * sh)), int32_t(swapchain_height_));
          if (x1 > x0 && y1 > y0) {
            const float tw = rendered.render_tan_w, th = rendered.render_tan_h;
            view.fov.angleLeft = std::atan(-tw + 2.0f * tw * float(x0) / sw);
            view.fov.angleRight = std::atan(-tw + 2.0f * tw * float(x1) / sw);
            view.fov.angleUp = std::atan(th - 2.0f * th * float(y0) / sh);
            view.fov.angleDown = std::atan(th - 2.0f * th * float(y1) / sh);
            view.subImage.imageRect.offset = {x0, y0};
            view.subImage.imageRect.extent = {x1 - x0, y1 - y0};
          }
        }
      }
      YawfixTick();  // Mode read (1 / s)
      if (yawfix_mode_ != 0) [[unlikely]] YawfixApply(views, rendered, frame_state.predictedDisplayTime, new_image);
      if (XW().mode.load(std::memory_order_relaxed)) [[unlikely]] XrwNoteShown(views);  // XRW show check
      {  // This XR frame for the AppSW cadence guard (xr_appsw_logic.h AppswStale: RDR1 counts re-submits only,
         // vr-sw-live)
        const int64_t period = int64_t(frame_state.predictedDisplayPeriod);
        if (period > 0 && (!xr_min_period_ns_ || period < xr_min_period_ns_)) xr_min_period_ns_ = period;
        xr_frame_half_ = AppswHalfRate(period, xr_min_period_ns_);
        xr_frame_stale_ = AppswStale(new_image);
      }
      Sw2NoteFrame(frame_state.predictedDisplayTime, rendered, new_image);  // SW2: shown pose age / pose match
      M29ChainViews(views, new_image);  // P0 AppSW probe (debug.gta4.xr_appsw 1 only)
      // POSECHECK: the shown frame's rendered pose against the displayed head (one locate, a log line); after the AppSW
      // chain so the frames the compositor leaves uncorrected (info without FRAME_SKIP) are known.
      PoseCheck(frame_state.predictedDisplayTime, rendered, m29_chained_this_frame_ && !m29_chain_skip_);
      projection.space = local_;
      projection.viewCount = 2;
      projection.views = views;
      // Compositor sharpening, as in the RDR1 port (never a super-sampling bit).
      // debug.gta4.xr_sharpen 0 off, 1 normal, 2 quality (default), 3 auto.
      const uint32_t sharpen = SharpenMode();
      if (S().layer_settings && sharpen) {
        layer_settings.layerFlags = sharpen == 1   ? XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SHARPENING_BIT_FB
                                    : sharpen == 2 ? XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SHARPENING_BIT_FB
                                    : S().auto_layer_filter
                                        ? (XR_COMPOSITION_LAYER_SETTINGS_AUTO_LAYER_FILTER_BIT_META |
                                           XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SHARPENING_BIT_FB)
                                        : XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SHARPENING_BIT_FB;
        projection.next = &layer_settings;
      }
      layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection);
      ++projection_frames_;
      HudLayers(frame_state, layers, layer_count, 3);  // Wrist / car minimap, ammo (CLASSIC: none)
      const uint32_t before_help = layer_count;
      HelpLayers(frame_state, layers, layer_count, 5);
      help_third = before_help == 2 && layer_count == 3;  // HUD-HELP 1219: the help / subtitle panels (CLASSIC: none)
    } else if (has_image_ && frame_state.shouldRender) {
      quad.space = local_;
      quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
      quad.subImage.swapchain = g3_live ? layer_swapchain_ : LayerChain();
      quad.subImage.imageRect.extent = {int32_t(swapchain_width_), int32_t(swapchain_height_)};
      quad.pose.orientation.w = 1.0f;
      quad.pose.position = {0.0f, 0.0f, -kScreenDistance};
      quad.size = {kScreenWidth, kScreenWidth * float(swapchain_height_) / float(swapchain_width_)};
      layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
      if (XW().mode.load(std::memory_order_relaxed)) [[unlikely]] XrwNoteQuad();  // XRW: whole image shown
    }
    if (g3_live && has_image_) G3CheckLayerPose();  // G3 pose oracle (10.3)
    const auto t2 = Clock::now();
    menu::NoteXrFrame(new_image);
    if (const GhostHooks* ghost = g_ghost_hooks.load(std::memory_order_acquire)) [[unlikely]]  // Ghost 'X'
      if (ghost->xr_frame) ghost->xr_frame(new_image);
    // VR menu (world-locked, placed in front of the head when it opens) and FPS
    // counter (head-locked, upper left) panels.
    const bool precomp_panel = frame_state.shouldRender && PrecompPanelUp();  // PRECOMP S5: before the menu
    // The welcome window (quest_welcome.h) opens over running gameplay only, and then is what menu::Visible / Lines show.
    welcome::Frame(welcome::Pending() && frame_state.shouldRender && session_state_ == XR_SESSION_STATE_FOCUSED &&
                   !precomp_panel && !TheaterOn() && !menu::Visible());
    if (precomp_panel || (frame_state.shouldRender && menu::Visible())) {
      uint64_t generation = 0;
      const auto lines = precomp_panel ? PrecompPanelLines(&generation) : menu::Lines(&generation);
      const bool card = !precomp_panel && quest_calib_card::IsCardLines(lines);
      if (UpdateOverlay(menu_overlay_, 1600, 1400, lines, generation)) {
        if (!menu_placed_) PlaceMenu();
        menu_quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        menu_quad.space = local_;
        menu_quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        menu_quad.subImage.swapchain = menu_overlay_.swapchain;
        menu_quad.subImage.imageRect.extent = {int32_t(menu_overlay_.width),
                                               int32_t(menu_overlay_.height)};
        menu_quad.pose = menu_pose_;
        float width = 1.25f * float(menu_overlay_.width) / 1100.0f;
        if (card) {  // LIVE CALIBRATION: small, with the head, in the upper half of the view; the weapon stays in sight
          menu_quad.space = view_;
          menu_quad.pose.orientation = {0.0f, 0.0f, 0.0f, 1.0f};
          menu_quad.pose.position = {0.0f, 0.21f, -1.0f};
          width = quest_calib_card::kCardMetres;
          menu_placed_ = false;  // (the page comes back in front of the head)
        }
        menu_quad.size = {width, width * float(menu_overlay_.height) / float(menu_overlay_.width)};
        layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&menu_quad);
      }
    } else {
      menu_placed_ = false;
    }
    HelpSample(frame_state, layers, layer_count, 7);  // HELP CALIBRATION (one lock while the menu is shut)
    if (frame_state.shouldRender && menu::FpsVisible()) {
      uint64_t generation = 0;
      const auto lines = menu::FpsLines(&generation);
      if (UpdateOverlay(fps_overlay_, 900, 200, lines, generation)) {
        fps_quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        fps_quad.space = view_;
        fps_quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        fps_quad.subImage.swapchain = fps_overlay_.swapchain;
        fps_quad.subImage.imageRect.extent = {int32_t(fps_overlay_.width),
                                              int32_t(fps_overlay_.height)};
        fps_quad.pose.orientation = {0.0f, 0.0f, 0.0f, 1.0f};
        fps_quad.pose.position = {-0.17f, 0.17f, -0.85f};
        const float width = 0.36f * float(fps_overlay_.width) / 700.0f;
        fps_quad.size = {width, width * float(fps_overlay_.height) / float(fps_overlay_.width)};
        layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&fps_quad);
      }
    }
    // The GPU boost notice: small, head-locked, above the middle of the view; takes no input and goes away by itself.
    if (frame_state.shouldRender && welcome::NoticeUp() && layer_count < std::size(layers)) {
      uint64_t generation = 0;
      const auto lines = welcome::NoticeLines(&generation);
      if (UpdateOverlay(notice_overlay_, 720, 200, lines, generation)) {
        notice_quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        notice_quad.space = view_;
        notice_quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        notice_quad.subImage.swapchain = notice_overlay_.swapchain;
        notice_quad.subImage.imageRect.extent = {int32_t(notice_overlay_.width), int32_t(notice_overlay_.height)};
        notice_quad.pose.orientation = {0.0f, 0.0f, 0.0f, 1.0f};
        notice_quad.pose.position = {0.0f, 0.22f, -1.0f};
        const float width = 0.5f;
        notice_quad.size = {width, width * float(notice_overlay_.height) / float(notice_overlay_.width)};
        layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&notice_quad);
      }
    }
    XrFrameEndInfo end_info{XR_TYPE_FRAME_END_INFO};
    end_info.displayTime = frame_state.predictedDisplayTime;
    end_info.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    end_info.layerCount = layer_count;
    HitchXrFrame(new_image, SwAppswLive(), TheaterOn(), help_third && layer_count == 3);
    ++cxhud_.modes[cxhud_mode_];
    HudReport();  // "XR hud" every 5 s (RDR1, or debug.gta4.vr_hud_log 1)
    TheaterReport();  // VR-HUD2 A: "XR theater" every 5 s
    end_info.layers = layers;
    const auto t3 = Clock::now();
    const XrResult r = x.EndFrame(session_, &end_info);
    const auto t4 = Clock::now();
    if (hg_launch_ && HgD().mid.sem) {
      HgDev& v = HgD();
      v.mid_end_ns.store(HgNow(),std::memory_order_relaxed);
      const uint64_t epoch = v.xr_wake_epoch.load(std::memory_order_acquire);
      v.mid_presented.store((epoch<<32)|uint32_t(shown_pose_.serial),std::memory_order_release);
      v.mid_end_epoch.store(epoch,std::memory_order_release);
      v.cv.notify_one();
    }
    const auto ms = [](Clock::time_point a, Clock::time_point b) {
      return std::chrono::duration<double, std::milli>(b - a).count();
    };
    phase_ms_[0] += ms(t0, t1);  // input + head
    phase_ms_[1] += ms(t1, t2);  // ring + copy
    phase_ms_[2] += ms(t2, t3);  // layers, overlays
    phase_ms_[3] += ms(t3, t4);  // xrEndFrame
    if (XR_FAILED(r)) QLOG(ANDROID_LOG_ERROR, "xrEndFrame failed: %d", r);
    if (XR_SUCCEEDED(r) && layer_count > 0) XrQueueVerifyTick(false);  // mode 0: one relaxed load
    // G3 (4.2 step 5): arm the target(s) after xrEndFrame (acquire + bounded wait), setup / calibration once.
    // Mode 3: setup / calibration from the first frame with a swapchain; arming only once live (G3SrgbGoLive).
    if (XrG3Writes(g3_mode_)) G3AfterEndFrame(int64_t(frame_state.predictedDisplayPeriod), t4);
    if (xr2d_launch_) [[unlikely]] Xr2dCalibStep();  // A3 XR2D (4.3): one non-blocking step
    // The colour image prefetch (+ mode 2: the MV / depth below on its deadline; prop set only)
    if (pf_launch_) [[unlikely]] PfAfterEndFrame();
    color_info_since_ = m29_chained_this_frame_ ? 0u : color_info_since_ + (color_info_since_ < ~0u ? 1u : 0u);
    SwPublishState();  // vr-sw-live item 3: the SPACEWARP row / FPS counter feedback (two relaxed stores per frame)
    M29AfterEndFrame(r);  // AppSW prefetch, skip prop, META poll (nothing with the props unset)
    PaceAfterFrame();  // AUTO inputs, hot prop, queue cvar, log lines (debug.gta4.pace unset: nothing)
    SwTick(new_image);  // vr-sw-live item 4: the row read live; arm / on / off here (the frame boundary)
    if (dl_launch_) [[unlikely]] DlAfterEndFrame();  // Synthesizing, 1 Hz props, the hot switch
    if (dt_on_) [[unlikely]] DtFrameEnd(t3, t4, layer_count, new_image, copy_busy, g3_live);
    if (dt_on_ && cx365_.on) [[unlikely]] cx365_.afterFrame();
  }

  // ---- VR menu / FPS panels (quad layers) ----
  struct Overlay {
    XrSwapchain swapchain = XR_NULL_HANDLE;
    std::vector<VkImage> images;
    uint32_t max_width = 0, max_height = 0, width = 0, height = 0;
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    uint64_t generation = 0;
    bool ready = false, failed = false;
  };
  Overlay menu_overlay_, fps_overlay_, notice_overlay_;
  bool menu_placed_ = false;
  XrPosef menu_pose_{{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, -1.3f}};

  bool CreateOverlay(Overlay& o, uint32_t max_width, uint32_t max_height) {
    State& s = S();
    Device& d = s.vk;
    Xr& x = X();
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT |
                      XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    info.format = VK_FORMAT_R8G8B8A8_SRGB;
    info.sampleCount = 1;
    info.width = max_width;
    info.height = max_height;
    info.faceCount = 1;
    info.arraySize = 1;
    info.mipCount = 1;
    if (XR_FAILED(x.CreateSwapchain(session_, &info, &o.swapchain))) return false;
    uint32_t count = 0;
    x.EnumerateSwapchainImages(o.swapchain, 0, &count, nullptr);
    std::vector<XrSwapchainImageVulkan2KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
    x.EnumerateSwapchainImages(o.swapchain, count, &count,
                               reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
    for (const auto& image : images) o.images.push_back(image.image);
    VkCommandBufferAllocateInfo command_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    command_info.commandPool = pool_;
    command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_info.commandBufferCount = 1;
    if (d.AllocateCommandBuffers(s.device, &command_info, &o.command) != VK_SUCCESS) return false;
    VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (d.CreateFence(s.device, &fence_info, nullptr, &o.fence) != VK_SUCCESS) return false;
    VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer_info.size = VkDeviceSize(max_width) * max_height * 4;
    buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (d.CreateBuffer(s.device, &buffer_info, nullptr, &o.buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements requirements;
    d.GetBufferMemoryRequirements(s.device, o.buffer, &requirements);
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex =
        FindMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (allocate.memoryTypeIndex == UINT32_MAX ||
        d.AllocateMemory(s.device, &allocate, nullptr, &o.memory) != VK_SUCCESS ||
        d.BindBufferMemory(s.device, o.buffer, o.memory, 0) != VK_SUCCESS ||
        d.MapMemory(s.device, o.memory, 0, VK_WHOLE_SIZE, 0, &o.mapped) != VK_SUCCESS)
      return false;
    o.max_width = max_width;
    o.max_height = max_height;
    QLOG(ANDROID_LOG_INFO, "VR menu panel swapchain %ux%u, %u images", max_width, max_height, count);
    return true;
  }

  // Uploads the panel when its text changed. False when it cannot be shown.
  bool UpdateOverlay(Overlay& o, uint32_t max_width, uint32_t max_height,
                     const std::vector<std::string>& lines, uint64_t generation) {
    if (o.failed) return false;
    if (o.swapchain == XR_NULL_HANDLE && !CreateOverlay(o, max_width, max_height)) {
      o.failed = true;
      QLOG(ANDROID_LOG_ERROR, "VR menu panel unavailable");
      return false;
    }
    if (o.ready && o.generation == generation) return true;
    State& s = S();
    Device& d = s.vk;
    Xr& x = X();
    const menu::Pixels pixels = menu::Rasterize(lines, o.max_width, o.max_height);
    if (!pixels.width || !pixels.height) return o.ready;
    if (dl_launch_) [[unlikely]] {
      // o.fence's submit is on xr_queue, and a vkQueueSubmit fence's first scope holds every earlier submit on that
      // queue - an XR-2 that waits an in-flight XR-1 included. So this wait depends transitively on XR-1: never
      // unbounded with D1 launched. Busy: the panel keeps its old pixels this frame (the generation is not taken, the
      // next frame retries).
      if (d.GetFenceStatus(s.device, o.fence) != VK_SUCCESS) {
        ++dl_st_.overlay_skips;
        return o.ready;
      }
    } else {
      d.WaitForFences(s.device, 1, &o.fence, VK_TRUE, UINT64_MAX);
    }
    std::memcpy(o.mapped, pixels.rgba.data(), pixels.rgba.size() * 4);
    uint32_t index = 0;
    XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if (XR_FAILED(x.AcquireSwapchainImage(o.swapchain, &acquire, &index))) return o.ready;
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wait.timeout = 100000000;
    if (x.WaitSwapchainImage(o.swapchain, &wait) != XR_SUCCESS) {
      o.failed = true;  // an acquired image that was never waited: give up on the panel
      return false;
    }
    const VkImage target = o.images[index];
    d.ResetCommandBuffer(o.command, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    d.BeginCommandBuffer(o.command, &begin);
    VkImageMemoryBarrier before =
        ImageBarrier(target, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    d.CmdPipelineBarrier(o.command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &before);
    VkBufferImageCopy region{};
    region.bufferRowLength = pixels.width;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {pixels.width, pixels.height, 1};
    d.CmdCopyBufferToImage(o.command, o.buffer, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                           &region);
    VkImageMemoryBarrier after = ImageBarrier(
        target, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    d.CmdPipelineBarrier(o.command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &after);
    d.EndCommandBuffer(o.command);
    d.ResetFences(s.device, 1, &o.fence);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &o.command;
    const VkResult submitted = d.QueueSubmit(s.xr_queue, 1, &submit, o.fence);
    if (hg_launch_) [[unlikely]] HgXr2Submitted(1, false);  // An overlay upload (counted only)
    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    x.ReleaseSwapchainImage(o.swapchain, &release);
    if (submitted != VK_SUCCESS) {
      VkSubmitInfo empty{VK_STRUCTURE_TYPE_SUBMIT_INFO};
      d.QueueSubmit(s.xr_queue, 1, &empty, o.fence);
      if (hg_launch_) [[unlikely]] HgXr2Submitted(1, false);
      return o.ready;
    }
    o.width = pixels.width;
    o.height = pixels.height;
    o.generation = generation;
    o.ready = true;
    return true;
  }

  void DestroyOverlay(Overlay& o) {
    State& s = S();
    Device& d = s.vk;
    if (o.swapchain != XR_NULL_HANDLE) X().DestroySwapchain(o.swapchain);
    if (o.fence) d.DestroyFence(s.device, o.fence, nullptr);
    if (o.buffer) d.DestroyBuffer(s.device, o.buffer, nullptr);
    if (o.memory) d.FreeMemory(s.device, o.memory, nullptr);
    o = Overlay{};
  }
#include "xr_hud_presenter.inc"  // HUD MODE RDR1 - minimap quad (wrist / car), ammo on the gun (CLASSIC: nothing)
#include "xr_hud_help_presenter.inc"  // HUD-HELP 1219: HELP ONLY, the help / subtitle panels (CLASSIC: nothing)
#include "xr_scope_presenter.inc"  // Vr-scope: the RDR1 sniper scope lens (a sniper in a VR hand only)
#include "xr_theater_presenter.inc"  // VR-HUD2 A: RDR1 theater (pause menu / loading screens)

  // The menu stands 1.3 m in front of the head (yaw only), a little low.
  void PlaceMenu() {
    HeadPose head;
    {
      State& s = S();
      std::lock_guard<std::mutex> lock(s.head_mutex);
      head = s.head;
    }
    const float qx = head.orientation[0], qy = head.orientation[1], qz = head.orientation[2],
                qw = head.orientation[3];
    // Forward (-z) rotated by the head, flattened.
    float fx = -(2.0f * (qx * qz + qw * qy)), fz = -(1.0f - 2.0f * (qx * qx + qy * qy));
    const float length = std::sqrt(fx * fx + fz * fz);
    if (!head.valid || length < 1e-3f) {
      fx = 0.0f;
      fz = -1.0f;
    } else {
      fx /= length;
      fz /= length;
    }
    const float yaw = std::atan2(-fx, -fz);
    menu_pose_.orientation = {0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)};
    const float px = head.position_valid ? head.position[0] : 0.0f;
    const float py = head.position_valid ? head.position[1] : 0.0f;
    const float pz = head.position_valid ? head.position[2] : 0.0f;
    menu_pose_.position = {px + fx * 1.3f, py - 0.1f, pz + fz * 1.3f};
    menu_placed_ = true;
  }

  // The lens-visible area of each eye (XR_KHR_visibility_mask hidden triangle
  // mesh, view plane z = -1, i.e. tangents) on a grid over the shared render
  // frustum; logs the hidden share of each eye window.
  void BuildVisibilityGrid(const HeadPose& head) {
    State& s = S();
    static bool tried = false;
    if (tried) return;
    tried = true;
    PFN_xrGetVisibilityMaskKHR get = nullptr;
    if (!s.visibility_mask || !XrLoad("xrGetVisibilityMaskKHR", get) || !get) {
      QLOG(ANDROID_LOG_WARN, "visibility mask: unavailable");
      return;
    }
    constexpr int N = State::kVisGrid;
    const float w = head.render_tan_w, h = head.render_tan_h;
    for (uint32_t eye = 0; eye < 2; ++eye) {
      XrVisibilityMaskKHR mask{XR_TYPE_VISIBILITY_MASK_KHR};
      if (XR_FAILED(get(session_, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, eye,
                        XR_VISIBILITY_MASK_TYPE_HIDDEN_TRIANGLE_MESH_KHR, &mask))) {
        QLOG(ANDROID_LOG_WARN, "visibility mask: query failed");
        return;
      }
      std::vector<XrVector2f> vertices(mask.vertexCountOutput);
      std::vector<uint32_t> indices(mask.indexCountOutput);
      mask.vertexCapacityInput = uint32_t(vertices.size());
      mask.vertices = vertices.data();
      mask.indexCapacityInput = uint32_t(indices.size());
      mask.indices = indices.data();
      if (XR_FAILED(get(session_, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, eye,
                        XR_VISIBILITY_MASK_TYPE_HIDDEN_TRIANGLE_MESH_KHR, &mask))) {
        return;
      }
      float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
      for (const XrVector2f& v : vertices) {
        minx = std::min(minx, v.x); maxx = std::max(maxx, v.x);
        miny = std::min(miny, v.y); maxy = std::max(maxy, v.y);
      }
      const float* f = head.eye_fov[eye];
      uint32_t window = 0, hidden = 0;
      for (int gy = 0; gy < N; ++gy) {
        for (int gx = 0; gx < N; ++gx) {
          const float tx = -w + (float(gx) + 0.5f) * 2.0f * w / float(N);
          const float ty = h - (float(gy) + 0.5f) * 2.0f * h / float(N);
          bool visible = tx >= f[0] && tx <= f[1] && ty <= f[2] && ty >= f[3];
          if (visible) {
            ++window;
            for (size_t i = 0; i + 2 < indices.size() && visible; i += 3) {
              const XrVector2f& a = vertices[indices[i]];
              const XrVector2f& b = vertices[indices[i + 1]];
              const XrVector2f& c = vertices[indices[i + 2]];
              const float d1 = (tx - b.x) * (a.y - b.y) - (a.x - b.x) * (ty - b.y);
              const float d2 = (tx - c.x) * (b.y - c.y) - (b.x - c.x) * (ty - c.y);
              const float d3 = (tx - a.x) * (c.y - a.y) - (c.x - a.x) * (ty - a.y);
              const bool neg = d1 < 0 || d2 < 0 || d3 < 0, pos = d1 > 0 || d2 > 0 || d3 > 0;
              if (!(neg && pos)) visible = false;
            }
            if (!visible) ++hidden;
          }
          s.vis[eye][gy * N + gx] = visible ? 1 : 0;
        }
      }
      QLOG(ANDROID_LOG_WARN,
           "visibility mask eye %u: %u vertices, %u indices, x %.3f..%.3f y %.3f..%.3f; hidden %.1f %% "
           "of the eye FOV rectangle",
           eye, uint32_t(vertices.size()), uint32_t(indices.size()), minx, maxx, miny, maxy,
           window ? 100.0 * hidden / window : 0.0);
    }
    s.vis_ready.store(true, std::memory_order_release);
  }

  // A synthetic head turn in the pose the GAME gets, for the shadow census without a person (on the desk the head never
  // turns, so the turn rule and the yaw dependence of the sun-shadow matrix cannot be seen). MEASUREMENT ONLY: the
  // picture in the headset swims.
  //   setprop debug.gta4.xr_head_sweep 1                   yaw +-30 deg at 0.25 Hz, eyes 0.10 m in front of the pivot
  //   setprop debug.gta4.xr_head_sweep <deg>[,<hz>[,<neck_m>[,<pitch_deg>]]]  custom (45 = +-45 deg, 0.5,0.25 =
  //                                                         +-0,5 deg); empty / 0 = off (read once a second)
  // The yaw is about the LOCAL space's +Y (up), applied on the left of the tracked orientation; the position moves as
  // the eyes do around a pivot neck_m behind them. pitch_deg > 0 adds a pitch about LOCAL +X with the cosine of the
  // same phase (a circle: vertical and horizontal motion at once, for the oracle's Y sign on the desk), applied on the
  // left after the yaw, about the eyes (no neck term).
  void HeadSweep(HeadPose& head, XrTime time) {
    static int64_t next_read = 0;
    static float amplitude_deg = 0.0f, hz = 0.0f, neck_m = 0.0f, pitch_deg = 0.0f;
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now_ms >= next_read) {
      next_read = now_ms + 1000;
      char text[PROP_VALUE_MAX] = {};
      amplitude_deg = 0.0f;
      pitch_deg = 0.0f;
      float a = 0.0f, f = 0.25f, n = 0.10f, pd = 0.0f;
      // "1" = the preset (30 deg); "<deg>[,<hz>[,<neck_m>[,<pitch_deg>]]]" otherwise; empty / 0 / unparsable = off
      if (__system_property_get("debug.gta4.xr_head_sweep", text) > 0 &&
          std::sscanf(text, "%f,%f,%f,%f", &a, &f, &n, &pd) >= 1 && a > 0.0f) {
        if (a == 1.0f && !std::strchr(text, ',')) a = 30.0f;
        amplitude_deg = std::clamp(a, 0.0f, 90.0f);
        hz = std::clamp(f, 0.01f, 2.0f);
        neck_m = std::clamp(n, 0.0f, 0.3f);
        pitch_deg = std::clamp(pd, 0.0f, 45.0f);
      }
    }
    sweep_ = quest_posecheck::Sweep{amplitude_deg, hz, neck_m, pitch_deg};  // POSECHECK: the same sweep on the
    // displayed-head reference (PoseCheck)
    if (amplitude_deg <= 0.0f || !head.valid) [[likely]] return;
    // The arithmetic moved to xr_posecheck_logic.h SweepApply unchanged (host test: bit-identical)
    quest_posecheck::SweepApply(sweep_, double(time) * 1e-9, head.orientation, head.position, head.position_valid);
  }

  // The controllers of one publication: head.hand_* (relative to head's pose) and head.hand_valid.
  void LocateHands(XrTime display_time, HeadPose& head) {
    namespace hl = quest_hand_lead;
    const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                               std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now_ns >= hand_lead_read_ns_) {
      hand_lead_read_ns_ = now_ns + 1000000000;
      char text[PROP_VALUE_MAX] = {};
      hand_lead_mode_ = __system_property_get("debug.gta4.xr_hand_lead", text) > 0 && text[0] >= '0' && text[0] <= '2'
                            ? text[0] - '0' : 1;
    }
    const float lead_s = float(std::min(pose_lead_ns_, 60e6) * 1e-9);
    const XrTime far_time = display_time + XrTime(double(lead_s) * 1e9);
    const hl::Pose view{{head.position[0], head.position[1], head.position[2]},
                        {head.orientation[0], head.orientation[1], head.orientation[2], head.orientation[3]}};
    const bool local_ok = head.valid && head.position_valid;
    const auto locate = [&](int hand, XrSpace base, XrTime time, hl::Pose* o) {
      float p[3], q[4];
      if (!touch_.LocateHand(hand, base, time, p, q)) return false;
      *o = {{p[0], p[1], p[2]}, {q[0], q[1], q[2], q[3]}};
      return hl::Finite(*o);
    };
    const bool sample = (++hand_lead_frame_ & 7u) == 0;  // the 5 s line's runtime reference: every 8th frame
    {  // WEAPON CALIBRATION: the holding hand's
      quest_weapon_calib::Amounts want[2];
      int held = -1, type = -1;
      quest_weapon_calib::Amounts a;
      if (menu::HeldCalibration(&a, &held, &type) && (held == 0 || held == 1)) want[held] = a;
      else held = type = -1;
      const float dt = calib_ns_ ? std::clamp(float(double(int64_t(display_time) - calib_ns_) * 1e-9), 0.f, .1f) : 0.f;
      calib_ns_ = int64_t(display_time);
      if (held >= 0 && (held != calib_held_ || type != calib_type_)) calib_[held] = want[held];  // just taken: at once
      calib_held_ = held;
      calib_type_ = type;
      for (int hand = 0; hand < 2; ++hand) quest_weapon_calib::Approach(calib_[hand], want[hand], dt);
    }
    head.calib_hand = -1;
    for (const int hand : {1, 0}) {
      hl::Pose at, out;
      bool ok = local_ok && locate(hand, local_, display_time, &at) && hl::Len(hl::Sub(at.p, view.p)) < 1.2f;
      if (ok) {
        const hl::Pose ours = hl::LeadStep(hand_lead_[hand], at, int64_t(display_time), lead_s);
        hl::Pose runtime = at;
        const bool have_runtime =
            (sample || hand_lead_mode_ == 2) && lead_s > 0.0f && locate(hand, local_, far_time, &runtime);
        if (sample && have_runtime) hl::NoteLead(hand_lead_stats_[hand], at, runtime, ours);
        out = hand_lead_mode_ == 1 ? ours : hand_lead_mode_ == 2 && have_runtime ? runtime : at;
        // the holding hand, and the support hand while it bends the barrel: steadied together
        const bool steady = ScopeAiming() && (hand == scope_last_hand_ || scope_supported_);
        out = hl::SteadyStep(hand_steady_[hand], out, int64_t(display_time), steady && scope_steady_,
                             float(scope_tuning_.zoom));
        hand_raw_[hand] = out;
        if (!calib_[hand].zero()) out = quest_weapon_calib::Apply(out, calib_[hand]);
        hand_last_[hand] = out;
        hand_last_ns_[hand] = now_ns;
        ++hand_ok_[hand];
      } else if (local_ok && hand_last_ns_[hand] && now_ns - hand_last_ns_[hand] < 400000000) {
        out = hand_last_[hand];  // held in the room, not on the head
        ok = true;
        ++hand_held_[hand];
      } else if (!local_ok && locate(hand, view_, display_time, &at) && hl::Len(at.p) < 1.2f) {
        out = hl::Pose{hl::Add(view.p, hl::Rotate(view.q, at.p)), hl::Normalized(hl::Mul(view.q, at.q))};
        ok = true;  // no head position: the head frame only
        ++hand_near_[hand];
      } else {
        ++hand_lost_[hand];
      }
      if (ok) {
        const hl::Pose v = hl::ToView(view, out);
        const float p[3] = {v.p.x, v.p.y, v.p.z}, q[4] = {v.q.x, v.q.y, v.q.z, v.q.w};
        std::memcpy(head.hand_position[hand], p, sizeof(p));
        std::memcpy(head.hand_orientation[hand], q, sizeof(q));
        if (local_ok && hand == calib_held_ && !calib_[hand].zero()) {
          const hl::Pose r = hl::ToView(view, hand_raw_[hand]);
          const float rp[3] = {r.p.x, r.p.y, r.p.z}, rq[4] = {r.q.x, r.q.y, r.q.z, r.q.w};
          std::memcpy(head.calib_position, rp, sizeof(rp));
          std::memcpy(head.calib_orientation, rq, sizeof(rq));
          head.calib_hand = hand;
        }
      }
      head.hand_valid[hand] = ok;
    }
    if (now_ns < hand_lead_line_ns_) return;
    hand_lead_line_ns_ = now_ns + 5000000000;
    if (hand_lead_stats_[0].n + hand_lead_stats_[1].n)
      QLOG(ANDROID_LOG_WARN,
           "XR hands: lead mode %d %.1f ms | turn past the display pose avg/max deg: runtime L %.1f/%.1f R %.1f/%.1f, ours L "
           "%.1f/%.1f R %.1f/%.1f | max mm: runtime L %.0f R %.0f, ours L %.0f R %.0f | scope steady %.2f",
           hand_lead_mode_, double(lead_s) * 1e3, hand_lead_stats_[0].runtime_sum / std::max(hand_lead_stats_[0].n, 1u),
           hand_lead_stats_[0].runtime_deg, hand_lead_stats_[1].runtime_sum / std::max(hand_lead_stats_[1].n, 1u),
           hand_lead_stats_[1].runtime_deg, hand_lead_stats_[0].ours_sum / std::max(hand_lead_stats_[0].n, 1u),
           hand_lead_stats_[0].ours_deg, hand_lead_stats_[1].ours_sum / std::max(hand_lead_stats_[1].n, 1u),
           hand_lead_stats_[1].ours_deg, hand_lead_stats_[0].runtime_mm, hand_lead_stats_[1].runtime_mm,
           hand_lead_stats_[0].ours_mm, hand_lead_stats_[1].ours_mm, std::max(hand_steady_[0].w, hand_steady_[1].w));
    hand_lead_stats_[0] = hand_lead_stats_[1] = {};
  }

  // Head pose and eye FOVs for the game camera at the frame's display time.
  void PublishHead(XrTime display_time) {
    Xr& x = X();
    HeadPose head;
    const XrTime time = display_time + XrTime(pose_lead_ns_);
    // t_locate (CLOCK_MONOTONIC right before the locate pair that makes this pose).
    const int64_t m29_locate = g_m29_stages.load(std::memory_order_relaxed) ? M29MonoNs() : 0;
    XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
    if (XR_SUCCEEDED(x.LocateSpace(view_, local_, time, &location))) {
      head.valid = (location.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0;
      head.position_valid = (location.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0;
      head.position_tracked = head.position_valid &&  // the lean's Loss re-latch (RDR1: TRACKED bits)
                              (location.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) != 0;
      head.orientation[0] = location.pose.orientation.x;
      head.orientation[1] = location.pose.orientation.y;
      head.orientation[2] = location.pose.orientation.z;
      head.orientation[3] = location.pose.orientation.w;
      head.position[0] = location.pose.position.x;
      head.position[1] = location.pose.position.y;
      head.position[2] = location.pose.position.z;
    }
    XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO};
    locate.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    locate.displayTime = time;
    locate.space = view_;
    XrViewState view_state{XR_TYPE_VIEW_STATE};
    XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    uint32_t count = 0;
    if (XR_SUCCEEDED(x.LocateViews(session_, &locate, &view_state, 2, &count, views)) &&
        count == 2) {
      {
        const float dx = views[1].pose.position.x - views[0].pose.position.x;
        const float dy = views[1].pose.position.y - views[0].pose.position.y;
        const float dz = views[1].pose.position.z - views[0].pose.position.z;
        head.ipd = std::sqrt(dx * dx + dy * dy + dz * dz);
        // E0 diagnostic: the runtime's eyes in VIEW space at `time` (the "XR eye" line composes them with the
        // head pose of the same time: the views located in LOCAL, without another xrLocateViews).
        for (int eye = 0; eye < 2; ++eye) {
          head.eye_pos[eye][0] = views[eye].pose.position.x;
          head.eye_pos[eye][1] = views[eye].pose.position.y;
          head.eye_pos[eye][2] = views[eye].pose.position.z;
        }
        head.eye_pos_valid = (view_state.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) != 0;
      }
      for (int eye = 0; eye < 2; ++eye) {
        head.eye_fov[eye][0] = std::tan(views[eye].fov.angleLeft);
        head.eye_fov[eye][1] = std::tan(views[eye].fov.angleRight);
        head.eye_fov[eye][2] = std::tan(views[eye].fov.angleUp);
        head.eye_fov[eye][3] = std::tan(views[eye].fov.angleDown);
        head.render_tan_w = std::max(head.render_tan_w,
                                     std::max(-head.eye_fov[eye][0], head.eye_fov[eye][1]));
        head.render_tan_h = std::max(head.render_tan_h,
                                     std::max(head.eye_fov[eye][2], -head.eye_fov[eye][3]));
      }
      // EDGE MARGIN (a fast head turn shows the picture's edge). RDR1 runtime/GraphicsResolution.h graphicsFov: the
      // rendered field of view is the eyes' grown by 10 % (20 %) of its tangent span, the SAME image size - the
      // enlarged field is stored with the pair and submitted unchanged, so the compositor's rotation correction has
      // picture beyond the eye's own edge instead of black. Here the eyes' union had 0 deg to spare at the outer and
      // the bottom edge (EYE MARGIN widens an eye's window only up to the union). The price: the same pixels over a
      // wider field (10 %: -9 % per degree). Latched at launch (the visibility grid, the HUD box and the game's frustum
      // are built from these tangents): VR menu EDGE MARGIN (SavedAtLaunch; default by device, q3s_profile_table.h
      // kDevice: 10 % as RDR1 on a Quest 3S, OFF on the Quest 3) or debug.gta4.edge_margin 0 / 10 / 20.
      {
        static const float k = [] {
          int pct = std::clamp(menu::SavedAtLaunch("edge_margin", 0), 0, 2) * 10;
          char v[PROP_VALUE_MAX] = {};
          if (__system_property_get("debug.gta4.edge_margin", v) > 0) {
            const int p = std::atoi(v);
            if (p == 0 || p == 10 || p == 20) pct = p;
          }
          QLOG(ANDROID_LOG_WARN, "edge margin (at launch): %d %% (the render field of view = the eyes' union x %.2f)", pct,
               1.0 + pct / 100.0);
          return 1.0f + float(pct) / 100.0f;
        }();
        head.render_tan_w *= k;
        head.render_tan_h *= k;
      }
      // The frame rectangle both eyes see (normalized, y down) for the VR HUD
      // inset.
      if (head.render_tan_w > 0.0f && head.render_tan_h > 0.0f) {
        const float w = head.render_tan_w, h = head.render_tan_h;
        const auto nx = [w](float t) { return (t + w) / (2.0f * w); };
        const auto ny = [h](float t) { return (h - t) / (2.0f * h); };
        menu::SetVisibleRect(
            std::max(nx(head.eye_fov[0][0]), nx(head.eye_fov[1][0])),
            std::max(ny(head.eye_fov[0][2]), ny(head.eye_fov[1][2])),
            std::min(nx(head.eye_fov[0][1]), nx(head.eye_fov[1][1])),
            std::min(ny(head.eye_fov[0][3]), ny(head.eye_fov[1][3])));
        menu::SetRenderTan(w, h);  // VR-FIXW P.5: the HUD box is placed in degrees (quest_hud_inset.h)
      }
      static std::atomic<bool> fov_logged{false};
      if (head.render_tan_w > 0.0f && head.render_tan_h > 0.0f && !S().vis_ready.load())
        BuildVisibilityGrid(head);
      if (!fov_logged.exchange(true)) {
        constexpr float kDeg = 57.29578f;
        QLOG(ANDROID_LOG_WARN,
             "eye fov deg L(%.1f %.1f %.1f %.1f) R(%.1f %.1f %.1f %.1f) render tan %.3f x %.3f",
             views[0].fov.angleLeft * kDeg, views[0].fov.angleRight * kDeg,
             views[0].fov.angleUp * kDeg, views[0].fov.angleDown * kDeg,
             views[1].fov.angleLeft * kDeg, views[1].fov.angleRight * kDeg,
             views[1].fov.angleUp * kDeg, views[1].fov.angleDown * kDeg, head.render_tan_w,
             head.render_tan_h);
      }
    }
    // The grip poses at the display time in LOCAL (RDR1 XrHarness.cpp locateHands(predictedDisplayTime)), our own lead
    // (xr_hand_lead.h: none for a tremor, the frame's lead for a real swing), the scope's steadying, then relative to THIS
    // head pose. debug.gta4.xr_hand_lead: 0 = the display-time pose, 1 (default) = our lead, 2 = the runtime's prediction
    // up to 60 ms past the display time. A pose farther than 1.2 m from the head is rejected.
    const XrTime hand_time = display_time;
    LocateHands(display_time, head);
    // (quest_hand_inject.h, docs VR_PARITY "WPN3"): setprop debug.gta4.xr_hand_script <name> replaces the located grip
    // poses (VIEW here, LOCAL for the C9 tape below) and their validity with the script's; TouchPad::Read takes its
    // grip / trigger / left stick. A NEW value restarts (set "off" in between to run one script again).
    bool inj = false;
    quest_hand_inject::Placed inj_local[2];
    bool inj_valid[2] = {false, false};
    {
      HandInjectLive& live = HandInject();
      static int64_t next_read = 0;
      static quest_test_prop::LaunchBaseline base;
      static std::string last;
      static int last_phase = -1;
      const int64_t ms = SteadyMs();
      if (ms >= next_read) {
        next_read = ms + 500;
        char text[PROP_VALUE_MAX] = {};
        if (__system_property_get("debug.gta4.xr_hand_script", text) <= 0) text[0] = 0;
        const std::string v = base.Filter(text);
        if (base.IgnoredNow())
          QLOG(ANDROID_LOG_WARN, "baseline: xr_hand_script '%s' was set before this launch - ignored (set a NEW value)", text);
        if (v != last) {
          last = v;
          const int i = quest_hand_inject::Find(v.c_str());
          live.yaw_set.store(false, std::memory_order_relaxed);
          live.start_ms.store(ms, std::memory_order_relaxed);
          live.script.store(i, std::memory_order_release);
          last_phase = -1;
          QLOG(ANDROID_LOG_WARN, "XRINJ script '%s' %s", v.c_str(),
               i >= 0 ? "start (the Touch controllers are scripted)" : "none (the real controllers)");
        }
      }
      quest_hand_inject::Sample m;
      const int i = live.script.load(std::memory_order_acquire);
      if (HandInjectSample(ms, &m)) {
        const quest_hand_inject::V hp{head.position[0], head.position[1], head.position[2]};
        const quest_hand_inject::Q hq{head.orientation[0], head.orientation[1], head.orientation[2], head.orientation[3]};
        if (!live.yaw_set.load(std::memory_order_relaxed)) {
          live.yaw.store(quest_hand_inject::HeadYaw(hq), std::memory_order_relaxed);
          live.yaw_set.store(true, std::memory_order_relaxed);
        }
        const float yaw = live.yaw.load(std::memory_order_relaxed);
        if (m.phase_index != last_phase) {
          last_phase = m.phase_index;
          // (the key's triggers / grips, the scripted input the checks confirm - S7 LT)
          QLOG(ANDROID_LOG_WARN, "XRINJ %s phase %s t %lld ms (head yaw %.1f deg) trig L %.2f R %.2f grip L %.2f R %.2f",
               quest_hand_inject::Scripts()[size_t(i)].name, m.phase,
               (long long)(ms - live.start_ms.load(std::memory_order_relaxed)), yaw * 57.29578f, m.trigger[0],
               m.trigger[1], m.grip[0], m.grip[1]);
        }
        inj = true;
        head.calib_hand = -1;
        for (int hand = 0; hand < 2; ++hand) {
          inj_valid[hand] = m.valid[hand];
          head.hand_valid[hand] = m.valid[hand];
          if (!m.valid[hand]) continue;
          inj_local[hand] = quest_hand_inject::ToLocal(hp, hq, yaw, m.pos[hand], m.rot[hand]);
          if (hand == 1 && m.phase && std::strncmp(m.phase, "door", 4) == 0 &&  // CAR DOORS: where the real handle is
              ms - g_hand_right_local_ms.load(std::memory_order_acquire) < 300)
            inj_local[hand].p = {g_hand_right_local[0].load(std::memory_order_relaxed),
                                 g_hand_right_local[1].load(std::memory_order_relaxed),
                                 g_hand_right_local[2].load(std::memory_order_relaxed)};
          const quest_hand_inject::Placed v = quest_hand_inject::ToView(hp, hq, inj_local[hand]);
          head.hand_position[hand][0] = v.p.x;
          head.hand_position[hand][1] = v.p.y;
          head.hand_position[hand][2] = v.p.z;
          head.hand_orientation[hand][0] = v.q.x;
          head.hand_orientation[hand][1] = v.q.y;
          head.hand_orientation[hand][2] = v.q.z;
          head.hand_orientation[hand][3] = v.q.w;
        }
      } else if (i >= 0) {
        QLOG(ANDROID_LOG_WARN, "XRINJ %s done (the real controllers)", quest_hand_inject::Scripts()[size_t(i)].name);
        live.script.store(-1, std::memory_order_release);
      }
    }
    touch_.SampleAimInGrip(hand_time);  // debug.gta4.xr_aim_pose 1 only; log only
    // THROWABLES: the grip poses in LOCAL at hand_time (one more locate per hand, only while the hook is installed) +
    // the triggers of this frame -> the throw's XR-rate tape (quest_vr_input_hooks.h). `head` here is the LOCAL head
    // pose of this publication (before HeadSweep / the ghost).
    if (const VrInputHooks* vh = g_vr_input_hooks.load(std::memory_order_acquire)) [[unlikely]]
      if (vh->hands_local) {
        float lp[2][3] = {}, lq[2][4] = {{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
        bool lv[2] = {false, false};
        for (int hand = 0; hand < 2; ++hand) {
          lv[hand] = inj ? inj_valid[hand] : touch_.LocateHand(hand, local_, hand_time, lp[hand], lq[hand]);
          if (inj && inj_valid[hand]) {  // The script's LOCAL pose (the tape = the throw's XR-rate velocity)
            const quest_hand_inject::Placed& l = inj_local[hand];
            lp[hand][0] = l.p.x, lp[hand][1] = l.p.y, lp[hand][2] = l.p.z;
            lq[hand][0] = l.q.x, lq[hand][1] = l.q.y, lq[hand][2] = l.q.z, lq[hand][3] = l.q.w;
          }
        }
        // (a calibrated weapon is thrown the way it is shown; the position stays raw for the release speed)
        for (int hand = 0; hand < 2; ++hand)
          if (!inj && lv[hand] && !calib_[hand].zero()) {
            const quest_hand_lead::Pose shown = quest_weapon_calib::Apply(
                {{lp[hand][0], lp[hand][1], lp[hand][2]}, {lq[hand][0], lq[hand][1], lq[hand][2], lq[hand][3]}},
                calib_[hand]);
            lq[hand][0] = shown.q.x, lq[hand][1] = shown.q.y, lq[hand][2] = shown.q.z, lq[hand][3] = shown.q.w;
          }
        const float lt[2] = {S().trigger[0].load(std::memory_order_relaxed), S().trigger[1].load(std::memory_order_relaxed)};
        vh->hands_local(int64_t(hand_time), lp, lq, lv, lt, head);
      }
    {  // Unattended tests: setprop debug.gta4.hands_fake 1 = hands 35 cm ahead,
       // 25 cm low, 20 cm to the sides, pointing forward.
      static int64_t next_read = 0;
      static bool fake = false;
      const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now().time_since_epoch()).count();
      if (now_ms >= next_read) {
        next_read = now_ms + 1000;
        char text[PROP_VALUE_MAX] = {};
        fake = __system_property_get("debug.gta4.hands_fake", text) > 0 && text[0] == '1';
      }
      if (fake) {
        head.calib_hand = -1;
        for (int hand = 0; hand < 2; ++hand) {
          head.hand_valid[hand] = true;
          head.hand_position[hand][0] = hand ? 0.2f : -0.2f;
          head.hand_position[hand][1] = -0.25f;
          head.hand_position[hand][2] = -0.35f;
          head.hand_orientation[hand][0] = head.hand_orientation[hand][1] = 0.0f;
          head.hand_orientation[hand][2] = 0.0f;
          head.hand_orientation[hand][3] = 1.0f;
        }
      }
    }
    HeadSweep(head, time);  // Synthetic head yaw (debug.gta4.xr_head_sweep; off: 1 Hz prop read)
    head.display_time = time;
    State& s = S();
    // BODY-SCALE: the first pose located at or after a pending reference-space change's changeTime starts the new
    // epoch (RDR1 XrHarness.cpp:586-588: predictedDisplayTime >= pendingSpaceChange_).
    if (space_change_pending_ && time >= space_change_time_) {
      space_change_pending_ = false;
      const uint32_t epoch = s.space_epoch.fetch_add(1, std::memory_order_relaxed) + 1;
      QLOG(ANDROID_LOG_WARN, "XR reference space changed: epoch %u at pose time %lld (change time %lld)", epoch,
           (long long)time, (long long)space_change_time_);
    }
    head.space_epoch = s.space_epoch.load(std::memory_order_relaxed);
    head.recenter_requests = s.recenter_requests.load(std::memory_order_relaxed);
    head.session_state = s.session_state.load(std::memory_order_relaxed);
    head.session_changes = s.session_changes.load(std::memory_order_relaxed);
    // GHOST BENCH (quest_ghost.h): record the raw pose; during a replay the ghost's pose replaces it here, at the
    // source, so the camera hook, CommitCamera, the camera FIFO, AppSW and the pacer all see one pose.
    if (const GhostHooks* ghost = g_ghost_hooks.load(std::memory_order_acquire)) [[unlikely]]
      if (ghost->head) ghost->head(&head, int64_t(time));
    {
      std::lock_guard<std::mutex> lock(s.head_mutex);
      head.serial = s.head.serial + 1;
      s.head = head;
      if (m29_locate) [[unlikely]]  // The pose's record (M29S().mutex is a leaf under head_mutex)
        M29Publish(head.serial, m29_locate, m29_t_wait_, int64_t(display_time) + m29_offset_ns_,
                   int64_t(time) + m29_offset_ns_);
    }
    // A grid publication (only while live) wakes the gate; the pace lock is a leaf, taken after head_mutex is
    // released. The pose keeps the exact locate time, including any AUTO SW cadence adjustment.
    if (pace_grid_) [[unlikely]] PaceAfterPublish(head, display_time,
        (location.locationFlags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT) != 0);
  }

  void Destroy() {
    State& s = S();
    Device& d = s.vk;
    Xr& x = X();
    PaceDestroy();  // Leave live (wakes the gates), restore the queue cap (nothing when off)
    // G3 (4.5): retire the targets before DeviceWaitIdle / xrDestroySwapchain (bounded; a timeout is logged and the
    // teardown goes on, DeviceWaitIdle waits for the GPU).
    if (XrG3Writes(g3_mode_) && s.device) G3Retire();
    if (s.device) d.DeviceWaitIdle(s.device);
    if (copy_slot_ >= 0) ReturnSlot(copy_slot_);
    Xr2Destroy();  // The latch's held slots back, its fences gone (nothing made: nothing)
    DlDestroy();  // No more XR-1 signals (xr1_tl stays with the device; never launched: nothing)
    if (hg_launch_) [[unlikely]] HgSessionEnd();  // No XR frame pending (the gate sees "far")
    if (hg_launch_) [[unlikely]] {
      HgD().mid_live.store(false, std::memory_order_release);
      HgD().cxql_epoch.store(0, std::memory_order_release);
      HgD().cxql_snapshot.store(0, std::memory_order_release);
      cx_phase_history_ = {};
    }
    if (dt_on_ && cx365_.on) [[unlikely]] cx365_.finish();
    DtDestroy();  // Staged frame records written (dtrace off: nothing)
    M29Destroy();  // MV / depth / a6 colour swapchains and their Vulkan objects (after the idle)
    HudDestroy();  // The HUD quad swapchain, images, buffers (never made: nothing)
    ScopeDestroy();  // Vr-scope: lens image, views of the swapchain images, pipelines (never made: nothing)
    TheaterDestroy();  // VR-HUD2 A: gate / anchor reset, eye windows back on
    Xr2dDestroy();  // XR2D: every object (after the idle, before the swapchain; never made: nothing)
    if (g3_mode_ >= 1) {  // The UNORM / SRGB views and the second swapchain (B2) go before the swapchains
      G3DestroySwapchainViews();
      if (G().sw[1].swapchain != XR_NULL_HANDLE) x.DestroySwapchain(G().sw[1].swapchain);
      for (G3Sw& sw : G().sw) sw = G3Sw{};
    }
    if (pf_launch_) [[unlikely]] PfDestroy();  // The ticket's image goes with the swapchain
    if (swapchain2_ != XR_NULL_HANDLE) x.DestroySwapchain(swapchain2_);  // vr-sw-live C2 (its views: Xr2dDestroy)
    swapchain2_ = XR_NULL_HANDLE;
    chains_ = quest_chains::Ctl{};
    chain1_acquired_ = -1;
    layer_chain_ = 0;
    if (swapchain_ != XR_NULL_HANDLE) x.DestroySwapchain(swapchain_);
    DestroyOverlay(menu_overlay_);
    DestroyOverlay(fps_overlay_);
    DestroyOverlay(notice_overlay_);
    if (view_ != XR_NULL_HANDLE) x.DestroySpace(view_);
    if (local_ != XR_NULL_HANDLE) x.DestroySpace(local_);
    if (session_ != XR_NULL_HANDLE) x.DestroySession(session_);
    if (fence_) d.DestroyFence(s.device, fence_, nullptr);
    if (s.device) XrTs2().Reset();  // G0 (after DeviceWaitIdle; empty when never on)
    g_xr_ts2_pending = -1;
    g_xr_ts2_next = 0;
    if (pool_) d.DestroyCommandPool(s.device, pool_, nullptr);  // also check_command_
    if (prerec_pool_) d.DestroyCommandPool(s.device, prerec_pool_, nullptr);  // K5-a
    if (frame_pool_) d.DestroyCommandPool(s.device, frame_pool_, nullptr);
    prerec_pool_ = frame_pool_ = VK_NULL_HANDLE;
    prerec_commands_.clear();
    prerec_keys_.clear();
    frame_command_ = check_command_ = VK_NULL_HANDLE;
    if (capture_buffer_) d.DestroyBuffer(s.device, capture_buffer_, nullptr);
    if (capture_memory_) d.FreeMemory(s.device, capture_memory_, nullptr);
    swapchain_ = XR_NULL_HANDLE;
    local_ = XR_NULL_HANDLE;
    view_ = XR_NULL_HANDLE;
    session_ = XR_NULL_HANDLE;
    fence_ = VK_NULL_HANDLE;
    pool_ = VK_NULL_HANDLE;
    capture_buffer_ = VK_NULL_HANDLE;
    capture_memory_ = VK_NULL_HANDLE;
  }

  TouchPad touch_;
  XrSession session_ = XR_NULL_HANDLE;
  XrSpace local_ = XR_NULL_HANDLE;
  XrSpace view_ = XR_NULL_HANDLE;
  XrSwapchain swapchain_ = XR_NULL_HANDLE;
  std::vector<VkImage> swapchain_images_;  // chain 0's images, then (vr-sw-live C2, once made) chain 1's
  // ---- vr-sw-live C2 (xr_chains_logic.h; RDR1 StereoMailbox.h:47-49): the second colour chain ----
  // Made on the first XR frame that wants it (debug.gta4.xr_chains empty: AppSW live; 2: always) and kept for the
  // session (RDR1 keeps its swapchains). Its images are swapchain_images_[chain0_images_ ..]: every per-image cache
  // (pre-recorded copies, XR2D views, XRW) sees one image list, `sc` stays 0. acquired_index_ stays chain 0's image.
  XrSwapchain swapchain2_ = XR_NULL_HANDLE;
  size_t chain0_images_ = 0;
  XrSwapchainCreateInfo color_create_info_{XR_TYPE_SWAPCHAIN_CREATE_INFO};
  quest_chains::Ctl chains_;
  int chain1_acquired_ = -1;  // chain 1's image acquired, its wait not passed yet (local index)
  int layer_chain_ = 0;       // the chain of the last release: the projection layer names it
  int chains_mode_ = -1;      // debug.gta4.xr_chains at the first tick (-1 = not read yet)
  bool chains_refused_ = false;
  uint64_t chains_bytes_ = 0;
  XrSwapchain LayerChain() const { return layer_chain_ ? swapchain2_ : swapchain_; }
  // SubmitCopy's release: the image's swapchain (sc 0: chain 0 / 1 by its index; G3 targets: theirs). Notes the layer's
  // chain (OpenXR shows that swapchain's last released image).
  XrSwapchain ReleaseChain(int sc, uint32_t image_index) {
    if (sc != 0) return G().sw[sc].swapchain;
    layer_chain_ = swapchain2_ != XR_NULL_HANDLE && image_index >= chain0_images_ ? 1 : 0;
    return layer_chain_ ? swapchain2_ : swapchain_;
  }
  uint32_t swapchain_width_ = 0, swapchain_height_ = 0;
  uint32_t ring_width_ = 0, ring_height_ = 0;
  VkCommandPool pool_ = VK_NULL_HANDLE;
  VkCommandBuffer command_ = VK_NULL_HANDLE;
  VkFence fence_ = VK_NULL_HANDLE;
  int copy_slot_ = -1;
  uint64_t shown_serial_ = 0;
  // The take's selection (TakeSelectLocked) and the copy rollbacks of the 5 s window
  uint64_t take_prev_shown_ = 0, take_serial_ = 0;
  int take_slot_ = -1;
  int copy_fail_why_ = 0;  // CopyFail of the last false copy
  uint32_t copy_rb_[2] = {}, copy_rb_why_[kCfCount] = {};  // [0] ready / [1] in-flight picks rolled back; per CopyFail
  XrSessionState session_state_ = XR_SESSION_STATE_UNKNOWN;
  // BODY-SCALE (XR thread): a LOCAL / STAGE reference-space change waiting for its changeTime (PublishHead).
  bool space_change_pending_ = false;
  XrTime space_change_time_ = 0;
  uint32_t space_change_events_ = 0;
  bool running_ = false, exit_ = false, failed_ = false, has_image_ = false;
  uint32_t frames_ = 0, new_images_ = 0, projection_frames_ = 0;
  uint32_t take_none_ = 0, acquire_failures_ = 0, wait_failures_ = 0, stereo_frames_ = 0;
  int acquired_index_ = -1;  // acquired swapchain image still waiting for xrWaitSwapchainImage
  XrResult last_failure_ = XR_SUCCESS;
  // C6: the colour image wait's timeout (xr_appsw_logic.h AppswColorWaitNs). The prop is read once (first copy, after
  // M29SessionCreated decided m29_appsw_); the rule follows m29_appsw_ (a refused probe: 100 ms).
  int64_t color_wait_prop_ns_ = -1;  // -1 = not read yet, 0 = the rule, > 0 = debug.gta4.xr_imgwait_us
  int64_t ColorWaitNs() {
    if (color_wait_prop_ns_ < 0) [[unlikely]] {
      char text[PROP_VALUE_MAX] = {};
      __system_property_get("debug.gta4.xr_imgwait_us", text);
      bool refused = false;
      color_wait_prop_ns_ = AppswParseImgWaitUs(text, &refused);
      QLOG(refused ? ANDROID_LOG_ERROR : ANDROID_LOG_WARN,
           "xr imgwait: colour image wait %.1f ms (AppSW %s; debug.gta4.xr_imgwait_us '%s'%s)",
           double(AppswColorWaitNs(m29_appsw_, color_wait_prop_ns_)) * 1e-6, m29_appsw_ ? "live" : "off", text,
           refused ? " refused: 100..100000 us; the rule" : "");
    }
    // the live state (SPACEWARP row switched live; not the launch probe alone): AppSW live 12 ms (2 ms in the
    // freeze state), row OFF the AppSW-off rule (100 ms).
    return AppswColorWaitNs(SwAppswLive(), color_wait_prop_ns_, color_wait_fail_run_);
  }
  // ---- vr-sw-live C2: the two colour chains (xr_chains_logic.h) ----
  // AppSW live as the chains see it (launch-latched today; the live SPACEWARP switch feeds it per frame).
  bool ChainsAppswLive() const { return m29_appsw_; }
  // CopyToSwapchain, every copy: one chain <-> two by debug.gta4.xr_chains (read once) and AppSW; the second chain is
  // made the first time it is wanted. Refused (one chain, logged once) under G3, the D3 prefetch and the a6 topology:
  // those paths name swapchain_ / its acquired image themselves.
  void ChainsTick() {
    if (chains_mode_ < 0) {
      char text[PROP_VALUE_MAX] = {};
      __system_property_get("debug.gta4.xr_chains", text);
      chains_mode_ = quest_chains::ParseMode(text);
      QLOG(ANDROID_LOG_WARN, "xr chains: debug.gta4.xr_chains '%s' -> %s", text,
           chains_mode_ == quest_chains::kOne ? "one chain" : chains_mode_ == quest_chains::kTwo ? "two chains"
                                                                                                 : "auto (two while AppSW is live)");
    }
    const bool want = !chains_refused_ && quest_chains::Want(quest_chains::Mode(chains_mode_), ChainsAppswLive());
    if (want == (chains_.chains > 1)) return;
    if (!want) {
      chains_.chains = 1;
      chains_.next = 0;
      QLOG(ANDROID_LOG_WARN, "xr chains: one chain (AppSW off); chain 1 kept for the session (layer chain %d)",
           layer_chain_);
      return;
    }
    if (swapchain2_ == XR_NULL_HANDLE) {
      const char* why = g3_mode_ != 0 ? "debug.gta4.xr_g3" : pf_launch_ ? "debug.gta4.xr_prefetch"
                        : M29L().appsw.topo != 0 ? "debug.gta4.xr_appsw_topo" : nullptr;
      if (why) {
        chains_refused_ = true;
        QLOG(ANDROID_LOG_ERROR, "xr chains: second colour chain refused (%s set): one chain for the session", why);
        return;
      }
      Xr& x = X();
      if (XR_FAILED(x.CreateSwapchain(session_, &color_create_info_, &swapchain2_))) {
        swapchain2_ = XR_NULL_HANDLE;
        chains_refused_ = true;
        QLOG(ANDROID_LOG_ERROR, "xr chains: xrCreateSwapchain of the second colour chain failed: one chain");
        return;
      }
      uint32_t count = 0;
      x.EnumerateSwapchainImages(swapchain2_, 0, &count, nullptr);
      std::vector<XrSwapchainImageVulkan2KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
      x.EnumerateSwapchainImages(swapchain2_, count, &count,
                                 reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
      for (const auto& image : images) swapchain_images_.push_back(image.image);
      ++swapchain_generation_;  // the pre-recorded copies rebuild once for the longer image list
      Xr2dAppendViews();
      chains_bytes_ = quest_chains::ChainBytes(count, swapchain_width_, swapchain_height_, 2);
      QLOG(ANDROID_LOG_WARN, "xr chains: second colour chain made: %ux%u SRGB x2 layers, %u images (+%.1f MB); "
           "chain 0 has %zu", swapchain_width_, swapchain_height_, count, double(chains_bytes_) * 1e-6, chain0_images_);
    }
    chains_.chains = 2;
    chains_.next = layer_chain_ ? 0 : 1;  // the other chain after the last release
    chains_.fail_run[0] = color_wait_fail_run_ ? 1u : 0u;
    QLOG(ANDROID_LOG_WARN, "xr chains: two chains (AppSW live), next chain %d", chains_.next);
  }
  // CopyToSwapchain with two chains (after the fence / latch gates): PlanFrame's tries - the first with the bounded
  // wait, the second a poll; the copy goes to the first chain whose image is free. An image whose wait timed out stays
  // acquired on its chain (retried at that chain's next try).
  bool CopyChains(int index) {
    Xr& x = X();
    const quest_chains::Plan plan = quest_chains::PlanFrame(chains_);
    XrResult last = XR_SUCCESS;
    bool acquire_failed = false;
    for (int k = 0; k < plan.n; ++k) {
      const int c = plan.chain[k];
      int& acquired = c == 0 ? acquired_index_ : chain1_acquired_;
      const XrSwapchain chain = c == 0 ? swapchain_ : swapchain2_;
      const bool cx365_fresh = dt_on_ && cx365_.on && acquired < 0;
      if (acquired < 0) {
        uint32_t image_index = 0;
        XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        if (dt_on_) [[unlikely]] DtAcqBegin();
        const XrResult got = x.AcquireSwapchainImage(chain, &acquire, &image_index);
        if (dt_on_) [[unlikely]] DtAcqEnd();
        if (XR_FAILED(got)) {
          ++acquire_failures_;
          last_failure_ = got;
          acquire_failed = true;
          quest_chains::NoteFail(chains_, c);
          continue;
        }
        acquired = int(image_index);
      }
      XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
      wait.timeout = plan.poll[k] ? 0 : XrDuration(ColorWaitNs());
      if (dt_on_ && !plan.poll[k]) [[unlikely]] DtImageSleep();
      const int64_t cx365_begin = dt_on_ && cx365_.on ? DtMonoNs() : 0;
      const XrResult waited = x.WaitSwapchainImage(chain, &wait);
      if (dt_on_ && !plan.poll[k]) [[unlikely]] DtImgWaitEnd();
      if (cx365_begin) [[unlikely]]
        cx365_.observe(dt_cur_, c, uint32_t(acquired), cx365_fresh, 2, wait.timeout,
                       cx365_begin, plan.poll[k] ? DtMonoNs() : dt_cur_.t_img_wait_end, waited);
      if (waited != XR_SUCCESS) {
        last = waited;
        quest_chains::NoteFail(chains_, c);
        continue;
      }
      quest_chains::NoteOk(chains_, c, plan.poll[k]);
      if (color_wait_fail_run_ >= kAppswColorStuckFrames)
        QLOG(ANDROID_LOG_WARN, "xr imgwait: colour image back after %u failed waits in a row (chain %d)",
             color_wait_fail_run_, c);
      color_wait_fail_run_ = 0;
      const uint32_t image_index = uint32_t(acquired) + (c ? uint32_t(chain0_images_) : 0u);
      acquired = -1;
      return SubmitCopy(index, 0, image_index);
    }
    ++chains_.frames_none;
    if (AppswColorStuckLog(++color_wait_fail_run_))
      QLOG(ANDROID_LOG_WARN, "xr imgwait: %u XR frames in a row without a free colour image on either chain (info "
           "chained %u frames ago): the runtime holds both chains", color_wait_fail_run_, color_info_since_);
    if (!acquire_failed || last != XR_SUCCESS) {
      ++wait_failures_;
      ++swb_.wait_fail;  // SWB
      last_failure_ = last;
    }
    copy_fail_why_ = last != XR_SUCCESS ? kCfImageWait : kCfAcquire;
    return false;
  }
  void ChainsReport(double seconds) {
    QLOG(ANDROID_LOG_WARN,
         "xr chains: n %d (%s), copies c0 %u c1 %u (by poll %u), failed tries c0 %u c1 %u, XR frames without an image "
         "%u, failing now c0 %u c1 %u, layer chain %d, chain 1 +%.1f MB (%.1f s)",
         chains_.chains, chains_mode_ == quest_chains::kOne ? "xr_chains 1" : chains_mode_ == quest_chains::kTwo
                                                                                ? "xr_chains 2" : "auto",
         chains_.copies[0], chains_.copies[1], chains_.polls_ok, chains_.fails[0], chains_.fails[1],
         chains_.frames_none, chains_.fail_run[0], chains_.fail_run[1], layer_chain_, double(chains_bytes_) * 1e-6,
         seconds);
    chains_.copies[0] = chains_.copies[1] = chains_.fails[0] = chains_.fails[1] = 0;
    chains_.polls_ok = chains_.frames_none = 0;
  }
  // vr-sw-live: XR frames since space-warp info was last chained (the stuck log, the SPACEWARP row's state), colour
  // waits failed in a row.
  uint32_t color_info_since_ = ~0u;
  // vr-sw-live item 3 (xr_sw_state_logic.h, RDR1 GraphicsMenu.h:335-351): what the SPACEWARP row and the FPS counter's
  // XR line show; the state goes to the menu every XR frame (relaxed atomics; the menu redraws on a change only) and a
  // change is logged ("sw state: A -> B").
  int sw_state_last_ = -1;
  void SwPublishState() {
    quest_sws::StatusIn in;
    in.row = sw_ctl_.controlled ? sw_row_ : SwSaved();  // (item 4: the row now when it governs)
    in.gate = sw_gate_;
    in.arm_failed = sw_ctl_.failed;
    in.prop = M29L().sw_prop;
    in.unsupported = M29L().sw_unsupported;
    in.appsw = m29_appsw_;
    in.tripped = a_trip_.tripped;
    in.guard_suspended = a_guard_on_ && a_guard_.suspended(uint64_t(M29MonoNs()));
    in.since_info = color_info_since_;
    const int st = quest_sws::Status(in);
    menu::SetSpaceWarpState(st, color_info_since_,
                            quest_swl::LatchNote(sw_ctl_.controlled, SwSaved(), in.row) |
                                (in.row == 0 && a_withdraw_ == quest_swl::kWithdrawKeep && m29_info_valid_
                                     ? quest_swl::kLatchHold : 0));
    if (st == sw_state_last_) return;
    ++sw_state_changes_;
    const int64_t now = M29MonoNs();
    if (now - sw_state_log_ns_ >= 1000000000) {  // (at most one line per second; the count carries the rest)
      sw_state_log_ns_ = now;
      QLOG(ANDROID_LOG_WARN, "sw state: %s -> %s (row %s, prop %d, appsw %d, info %u XR frames ago; changes %u)",
           sw_state_last_ < 0 ? "-" : quest_sws::StateName(sw_state_last_), quest_sws::StateName(st),
           quest_sw::RowName(in.row), int(in.prop), int(in.appsw), color_info_since_, sw_state_changes_);
    }
    sw_state_last_ = st;
  }
  uint32_t sw_state_changes_ = 0;
  int64_t sw_state_log_ns_ = 0;
  uint32_t color_wait_fail_run_ = 0;
  // "state:serial" of each ring slot (F free, W writing, R ready, X reading).
  std::string RingStates() {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.ring_mutex);
    std::string text;
    for (const Slot& slot : s.slots) {
      text += "FWRX"[slot.state];
      text += std::to_string(slot.serial) + (slot.fence_pending ? "p " : " ");
    }
    return text + "shown " + std::to_string(shown_serial_);
  }
  HeadPose shown_pose_;
  // Camera yaw re-projection of the layer per showing. debug.gta4.xr_yawfix (unset / -1 = menu "turn_reproj"): 0 OFF
  // (default, the layer untouched), 1 WORLD STABLE, 2 HALF, 3 measure only. Read once per second on this thread; the
  // "XR yawfix" line (mode != 0 only).
  int yawfix_mode_ = 0;
  int64_t yawfix_next_read_ms_ = 0;
  bool yawfix_prev_valid_ = false;
  int64_t yawfix_prev_pdt_ = 0;
  quest_yawfix::Stats yawfix_stats_;
  quest_yawfix::CommitLog yawfix_snap_;    // this showing's copy of State::yawfix_log
  quest_yawfix::LatencyMean yawfix_lat_;   // mean of pdt - commit time (removes the render latency / pose lead)
  quest_yawfix::Residual yawfix_res_;      // measured residual against the later commits
  quest_yawfix::ShownSteps yawfix_shown_;  // the shown world-yaw step per showing (judder; any mode != 0)

  void YawfixTick() {
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now_ms < yawfix_next_read_ms_) return;
    yawfix_next_read_ms_ = now_ms + 1000;
    char text[PROP_VALUE_MAX] = {};
    const int prop = __system_property_get("debug.gta4.xr_yawfix", text) > 0 ? std::atoi(text) : -1;
    const int mode = quest_yawfix::ResolveMode(prop, menu::Setting("turn_reproj", 0));
    if (mode != yawfix_mode_) {
      QLOG(ANDROID_LOG_WARN, "XR yawfix: mode %d -> %d (prop %d)", yawfix_mode_, mode, prop);
      yawfix_mode_ = mode;
      yawfix_prev_valid_ = false;
      yawfix_stats_.Reset();
      yawfix_lat_.Reset();
      yawfix_res_ = quest_yawfix::Residual{};
      yawfix_shown_.Reset();
    }
    S().yawfix_on.store(mode != 0, std::memory_order_relaxed);
  }

  // After the views of a showing are built from `rendered` (eye_err_ already fed the unrotated eyes): rotate both
  // views by R_a(-dpsi) about the head point, a = the pair's basis up in LOCAL, dpsi = omega * dev, dev = this
  // showing's (pdt - the pair's commit time) minus its running mean (xr_yawfix_logic.h). shown_pose_ itself is never
  // changed (G3 oracle, pose age, AppSW). Fail closed: any refusal leaves the layer as built and is counted.
  void YawfixApply(XrCompositionLayerProjectionView (&views)[2], const HeadPose& rendered, XrTime pdt,
                   bool new_image) {
    namespace yf = quest_yawfix;
    {
      std::lock_guard<std::mutex> lock(S().pair_mutex);
      yawfix_snap_ = S().yawfix_log;
    }
    const yf::CommitLog& log = yawfix_snap_;
    const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                               std::chrono::steady_clock::now().time_since_epoch()).count();
    yf::ShowIn in;
    in.scale = yf::EvalScale(yawfix_mode_);
    in.omega = log.rate.omega;
    in.since_commit_ms = log.newest_ns ? double(now_ns - log.newest_ns) * 1e-6 : -1.0;
    in.appsw_live = SwAppswLive();  // (vr-sw-live item 4: the row's gate too)
    in.rec = rendered.valid ? log.Find(rendered.serial) : nullptr;
    if (in.rec && !in.rec->conflict) in.dev_ms = yawfix_lat_.Note(int64_t(pdt) - in.rec->t_ns, &in.warm);
    const yf::Correction c = yf::Compute(in);
    const double dpsi = c.refusal == yf::kApplied ? c.dpsi : 0.0;
    // A gap (quad / no-projection frames in between) leaves a stale previous showing: only consecutive showings
    // (< 100 ms apart) count as a repeat.
    const bool repeat = !new_image && yawfix_prev_valid_ && pdt > yawfix_prev_pdt_ &&
                        pdt - yawfix_prev_pdt_ < XrTime(100000000);
    const double dt_s = repeat ? double(pdt - yawfix_prev_pdt_) * 1e-9 : 0.0;
    const bool tilt = in.rec && in.rec->axis_ok && in.rec->axis[1] < 0.99939f;  // basis up > 2 deg off LOCAL +Y
    yawfix_stats_.Note(c, in.omega, repeat, dt_s, tilt, in.warm, in.dev_ms);
    if (c.refusal == yf::kApplied) {
      yf::Pending pend;
      pend.target_ns = in.rec->t_ns + int64_t(in.dev_ms * 1e6);
      pend.from = *in.rec;
      pend.dpsi = dpsi;
      yawfix_res_.Add(pend);
    }
    yawfix_res_.Resolve(log, now_ns);
    {  // the world yaw this showing shows = the pair's basis yaw + the rotation the layer gets below
      const double applied = (yawfix_mode_ == 1 || yawfix_mode_ == 2) ? dpsi : 0.0;
      yawfix_shown_.Note(in.rec != nullptr && yf::RateValid(c.refusal), in.rec ? in.rec->psi + applied : 0.0,
                         int64_t(pdt), in.omega);
    }
    yawfix_prev_valid_ = true;
    yawfix_prev_pdt_ = pdt;
    if (yawfix_mode_ != 1 && yawfix_mode_ != 2) return;  // mode 3: measure only
    if (dpsi == 0.0) return;  // refused or exactly zero: the layer stays as built
    float q[4];
    yf::RotateOrientationAxis(rendered.orientation, in.rec->axis, dpsi, q);
    for (auto& view : views) {
      const float eye[3] = {view.pose.position.x, view.pose.position.y, view.pose.position.z};
      float p[3];
      yf::RotateAboutHeadAxis(rendered.position, eye, in.rec->axis, dpsi, p);
      view.pose.orientation = {q[0], q[1], q[2], q[3]};
      view.pose.position = {p[0], p[1], p[2]};
    }
  }

  void YawfixReport() {
    namespace yf = quest_yawfix;
    const auto& st = yawfix_stats_;
    const auto& rs = yawfix_res_;
    const auto& lg = yawfix_snap_;
    const double ppd = yf::PxPerDeg(double(swapchain_width_), double(shown_pose_.render_tan_w));
    const double res_n = rs.resolved ? double(rs.resolved) : 1.0;
    QLOG(ANDROID_LOG_WARN,
         "XR yawfix: mode %d scale %.2f; showings %u applied %u repeats %u clamped %u tilted %u; refused appsw %u "
         "stale %u slow %u dev %u nocommit %u ambig %u warm %u tilt %u; omega deg/s avg %.1f max %.1f; corr deg avg "
         "%.2f max %.2f; dev ms avg %.1f max %.1f; model step deg avg %.3f max %.3f; resid n %u unresolved %u deg "
         "before avg %.3f max %.3f after avg %.3f max %.3f; px/deg %.2f (resid max before %.1f px after %.1f px); "
         "cuts %u merged %u conflicts %u restarts %u",
         yawfix_mode_, yf::ModeScale(yawfix_mode_), st.showings, st.applied, st.repeats, st.clamped, st.tilted,
         st.refused[yf::kAppsw], st.refused[yf::kStale], st.refused[yf::kSlow], st.refused[yf::kBadAge],
         st.refused[yf::kNoCommit], st.refused[yf::kAmbig], st.refused[yf::kWarm], st.refused[yf::kTilt],
         st.rate_n ? st.omega_sum / st.rate_n : 0.0, st.omega_max, st.applied ? st.corr_sum / st.applied : 0.0,
         st.corr_max, st.dev_n ? st.dev_sum / st.dev_n : 0.0, st.dev_max, st.step_n ? st.step_sum / st.step_n : 0.0,
         st.step_max, rs.resolved, rs.unresolved, rs.before_sum / res_n, rs.before_max, rs.after_sum / res_n,
         rs.after_max, ppd, rs.before_max * ppd, rs.after_max * ppd, lg.rate.cuts, lg.rate.merged, lg.conflicts,
         lg.restarts);
    yawfix_stats_.Reset();
    yawfix_res_.ResetStats();
    // (STICK): the turn as SHOWN per 72 Hz showing (xr_yawfix_logic.h ShownSteps): even steps = smooth, 0 / 2x =
    // judder (OFF picture: measure with debug.gta4.xr_yawfix 3)
    const auto& sh = yawfix_shown_;
    QLOG(ANDROID_LOG_WARN,
         "XR yawfix shown: mode %d turning showings %u step deg avg %.2f max %.2f expect avg %.2f | zero %u double %u "
         "back %u | judder %.2f (0 even, ~1 = 0/2x)",
         yawfix_mode_, sh.n, sh.n ? sh.step_sum / sh.n : 0.0, sh.step_max, sh.n ? sh.expect_sum / sh.n : 0.0, sh.zero,
         sh.dbl, sh.back, sh.Judder());
    yawfix_shown_.Reset();
  }
  quest_eye::EyeErrWindow eye_err_;  // E0 follow-up: the "XR eye" line's 5 s window
  double wait_ms_ = 0;
  // Head pose prediction: the game renders with the newest published pose, but
  // its frame reaches the display ~100 ms later (game thread, render thread,
  // GPU, ring). Poses are published for the XR frame's display time plus
  // `pose_lead_ns_`, which follows the measured age of the shown pose (auto) so
  // the image is rendered where the head will be: the compositor's rotation
  // correction (and the black border it exposes on head turns) stays small.
  // debug.gta4.xr_pose_lead <ms> fixes it; VR menu HEAD PREDICTION OFF = 0.
  double pose_lead_ns_ = 0.0;
  double pose_age_sum_ms_ = 0.0, pose_age_max_ms_ = 0.0;
  uint32_t pose_age_count_ = 0;
  double copy_block_ms_ = 0.0;
  // The ring -> swapchain copy is not waited for on the CPU. With the GPU
  // saturated by the game (1440x1488) that copy waited ~35 ms behind the game's
  // command buffers and xrWaitFrame/xrEndFrame ran at the game's rate (24 Hz
  // instead of 72): the compositor got no fresh head pose between game frames.
  // Now a copy still in flight just means no new image this XR frame; the last
  // released image is shown again.
  bool copy_pending_ = false;
  uint32_t copy_busy_frames_ = 0;
  // Controller grip poses (LocateHands): the last given pose is held for 0.4 s when tracking is lost.
  quest_hand_lead::Pose hand_last_[2];  // LOCAL
  quest_hand_lead::Pose hand_raw_[2];   // LOCAL, before the weapon calibration
  quest_hand_lead::LeadState hand_lead_[2];
  quest_hand_lead::SteadyState hand_steady_[2];
  quest_hand_lead::LeadStats hand_lead_stats_[2];
  quest_weapon_calib::Amounts calib_[2];
  int64_t calib_ns_ = 0;
  int calib_held_ = -1, calib_type_ = -1;  // the weapon calib_ belongs to: its hand, its type
  int hand_lead_mode_ = 1;
  uint32_t hand_lead_frame_ = 0;
  int64_t hand_lead_read_ns_ = 0, hand_lead_line_ns_ = 0;
  int64_t hand_last_ns_[2] = {0, 0};
  uint32_t hand_ok_[2] = {}, hand_near_[2] = {}, hand_held_[2] = {}, hand_lost_[2] = {};
  double phase_ms_[4] = {};
  double period_ms_ = 0.0;
  // POSECHECK (xr_posecheck_logic.h; debug.gta4.xr_posecheck, empty / 1 = on, 0 = off; read 1 Hz): per shown XR frame
  // the rendered head pose against the head located at this XR frame's predictedDisplayTime (the runtime's
  // short-horizon estimate, the debug sweep applied to it too); the "XR posecheck" line every 5 s. Off during a ghost
  // record / replay (the ghost replaces the rendered pose; the reference would be the still headset).
  // This XR frame for the AppSW cadence guard (Frame, before M29ChainViews)
  bool xr_frame_stale_ = false, xr_frame_half_ = false;
  int64_t xr_min_period_ns_ = 0;
  quest_posecheck::Sweep sweep_;
  quest_posecheck::Window posecheck_;
  int64_t posecheck_next_ms_ = 0, posecheck_read_ms_ = 0;
  bool posecheck_on_ = true;
  void PoseCheck(XrTime display_time, const HeadPose& rendered, bool warp) {
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now_ms >= posecheck_read_ms_) {
      posecheck_read_ms_ = now_ms + 1000;
      char text[PROP_VALUE_MAX] = {};
      posecheck_on_ = !(__system_property_get("debug.gta4.xr_posecheck", text) > 0 && text[0] == '0');
      if (!posecheck_next_ms_) posecheck_next_ms_ = now_ms + 5000;
    }
    if (!posecheck_on_) return;
    if (g_ghost_hooks.load(std::memory_order_relaxed)) {
      ++posecheck_.ghost;
    } else if (rendered.valid && rendered.display_time > 0) {
      XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
      if (XR_SUCCEEDED(X().LocateSpace(view_, local_, display_time, &location)) &&
          (location.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) {
        float aq[4] = {location.pose.orientation.x, location.pose.orientation.y, location.pose.orientation.z,
                       location.pose.orientation.w};
        float ap[3] = {location.pose.position.x, location.pose.position.y, location.pose.position.z};
        const bool apos = (location.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0;
        quest_posecheck::SweepApply(sweep_, double(display_time) * 1e-9, aq, ap, apos);
        const quest_posecheck::Sample smp =
            quest_posecheck::Compare(rendered.orientation, rendered.position, rendered.position_valid,
                                     int64_t(rendered.display_time), aq, ap, apos, int64_t(display_time));
        posecheck_.Add(smp.age_ms, smp.ang_deg, smp.position, smp.pos_cm, smp.near_deg, period_ms_, warp);
      } else {
        ++posecheck_.no_actual;
      }
    }
    if (now_ms < posecheck_next_ms_) return;
    posecheck_next_ms_ = now_ms + 5000;
    const quest_posecheck::Window& w = posecheck_;
    const quest_posecheck::Stat age = quest_posecheck::Percentiles(w.age_ms), ang = quest_posecheck::Percentiles(w.ang_deg),
                                pos = quest_posecheck::Percentiles(w.pos_cm), nr = quest_posecheck::Percentiles(w.near_deg),
                                warp_st = quest_posecheck::Percentiles(w.ang_warp_deg);
    QLOG(ANDROID_LOG_WARN,
         "XR posecheck: frames %u | age ms p50 %.1f p90 %.1f max %.1f, by XR period (%.2f ms) 0:%u 1:%u 2:%u 3+:%u | "
         "rendered-vs-displayed angle deg p50 %.2f p90 %.2f max %.2f (AppSW shows it; ATW corrects it) | position cm "
         "p50 %.2f p90 %.2f max %.2f, at 0.6 m deg p50 %.2f p90 %.2f max %.2f (never corrected: the cabin) | sweep %.0f "
         "deg %.2f Hz | AppSW frames without skip bit %u (late %u): angle left on screen deg p50 %.2f p90 %.2f max %.2f | no "
         "actual %u no position %u ghost %u",
         w.frames, age.p50, age.p90, age.max, period_ms_, w.age_bucket[0], w.age_bucket[1], w.age_bucket[2],
         w.age_bucket[3], ang.p50, ang.p90, ang.max, pos.p50, pos.p90, pos.max, nr.p50, nr.p90, nr.max,
         sweep_.amplitude_deg, sweep_.hz, w.warp_frames, w.warp_late, warp_st.p50, warp_st.p90, warp_st.max, w.no_actual,
         w.no_position, w.ghost);
    posecheck_.Reset();
  }
  VkBuffer capture_buffer_ = VK_NULL_HANDLE;
  VkDeviceMemory capture_memory_ = VK_NULL_HANDLE;
  VkDeviceSize capture_buffer_size_ = 0;
  void* capture_mapped_ = nullptr;
  VkDeviceSize capture_base_ = 0;  // This copy's readback offset (the ping-pong half; 0 otherwise)
  uint32_t capture_gen_ = 0;       // +1 per (re)allocation of the capture buffer
  uint32_t capture_count_ = 0;
  uint8_t capture_n1_tag_ = 0;  // the slot class of the capture being written
  // ---- debug.gta4.xr_prerec (see PrerecMode) ----
  uint64_t ring_generation_ = 0;       // State::ring_generation of the taken slot
  uint64_t swapchain_generation_ = 0;  // bumped by CreateSwapchain
  int prerec_mode_ = 0;                // last mode used (logs a switch)
  // Plan A: buffer [(slot * swapchain images + image) * 2 + has_right] of prerec_pool_.
  struct PrerecKey {
    bool recorded = false;
    VkImage target = VK_NULL_HANDLE, source = VK_NULL_HANDLE, source_right = VK_NULL_HANDLE;
    XrwKey xrw;  // XRW: windowed or not + the layer rects (XRW off: always {false})
    Xr2dKey xr2d;  // XR2D: {conv, neg, set generation} of a draw (a copy / XR2D off: always {})
  };
  VkCommandPool prerec_pool_ = VK_NULL_HANDLE;
  std::vector<VkCommandBuffer> prerec_commands_;
  std::vector<PrerecKey> prerec_keys_;
  uint64_t prerec_ring_generation_ = 0, prerec_swapchain_generation_ = 0;
  uint32_t prerec_extent_[4] = {};  // ring w, h, swapchain w, h of the recorded set
  bool prerec_failed_ = false;
  // Plan B: one pool + buffer (one copy in flight).
  VkCommandPool frame_pool_ = VK_NULL_HANDLE;
  VkCommandBuffer frame_command_ = VK_NULL_HANDLE;
  bool frame_pool_failed_ = false;
  // xr_check
  bool check_swapchain_ = false;  // swapchain made with TRANSFER_SRC (debug.gta4.xr_check 1)
  VkCommandBuffer check_command_ = VK_NULL_HANDLE;  // from pool_
  uint32_t check_count_ = 0;
  // Counters of the "XR prerec" line (per 5 s window; records / rebuilds cumulative too).
  uint32_t prerec_submits_[3] = {}, capture_submits_ = 0, check_submits_ = 0;
  uint32_t prerec_records_ = 0, prerec_records_total_ = 0, prerec_rebuilds_ = 0;
  uint32_t prerec_mismatches_ = 0, prerec_fallbacks_ = 0, pool_resets_ = 0;
  double record_ms_[3] = {}, submit_ms_[3] = {};
};

void ThreadMain() {
  Presenter presenter;
  if (!presenter.Create()) {
    QLOG(ANDROID_LOG_ERROR, "XR presentation unavailable");
    return;
  }
  presenter.Run();
}

}  // namespace

// Instrumentation (quest_m61.h; gta4_quest_m61 0: every call one relaxed load).
#include "xr_m61.inc"
// Q3S TITLE (q3s_title_logic.h): debug.gta4.q3s_sched_update / q3s_corelog (both unset: one counter here).
#include "q3s_title_logic.h"
#include "xr_q3s_title.inc"

bool Active() { return S().active.load(std::memory_order_acquire); }

void CommitCamera(const float right[3], const float up[3], const HeadPose& pose) {
  Q3sTitleCommit();  // Q3S TITLE: the update thread's nice / affinity prop and core log (xr_q3s_title.inc)
  if (g_m29_stages.load(std::memory_order_relaxed)) [[unlikely]] M29CommitMark(pose);
  State& s = S();
  std::lock_guard<std::mutex> lock(s.pair_mutex);
  auto& commit = s.commits[s.commit_count++ % s.commits.size()];
  std::memcpy(commit.right, right, sizeof(commit.right));
  std::memcpy(commit.up, up, sizeof(commit.up));
  commit.pose = pose;
  commit.sequence = s.commit_count;
  if (s.yawfix_on.load(std::memory_order_relaxed)) [[unlikely]] {
    double psi = 0.0;
    if (quest_yawfix::BasisYaw(right, up, pose.orientation, &psi)) {
      float axis[3] = {0.0f, 1.0f, 0.0f};
      const bool axis_ok = quest_yawfix::BasisUpLocal(right, up, pose.orientation, axis);
      const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 std::chrono::steady_clock::now().time_since_epoch()).count();
      s.yawfix_log.Note(now_ns, pose.serial, psi, axis, axis_ok);  // the time the basis yaw was sampled
    }
  }
}

void FrameCamera(const float view_inverse[16]) {
  State& s = S();
  if (!view_inverse) return;
  std::lock_guard<std::mutex> lock(s.pair_mutex);
  if (g_taa_cam.load(std::memory_order_relaxed)) [[unlikely]] {  // TAA camera (HEAD last-wins)
    std::memcpy(s.taa_vi, view_inverse, sizeof(s.taa_vi));
    s.taa_has_vi = true;
  }
  // The committed camera whose right/up rows match the frame's view inverse.
  float best_score = -10.0f;
  const State::Commit* best = nullptr;
  // Frames are rendered in commit order, so the oldest commit after the last
  // paired one wins ties (a still head made every commit match equally and an
  // arbitrary old one won: wrong pose age for the prediction).
  const size_t count = std::min<size_t>(s.commit_count, s.commits.size());
  for (int pass = 0; pass < 2 && !best; ++pass) {
    for (size_t k = count; k-- > 0;) {
      const auto& c = s.commits[(s.commit_count - 1 - k) % s.commits.size()];  // oldest first
      if (pass == 0 && c.sequence <= s.last_paired_commit) continue;
      const float score = c.right[0] * view_inverse[0] + c.right[1] * view_inverse[1] +
                          c.right[2] * view_inverse[2] + c.up[0] * view_inverse[4] +
                          c.up[1] * view_inverse[5] + c.up[2] * view_inverse[6];
      if (score > best_score + 1e-5f) {
        best_score = score;
        best = &c;
      }
    }
    if (best && best_score <= 1.98f) {  // no real match among the newer ones
      if (pass == 0) best = nullptr, best_score = -10.0f;
    }
  }
  if (best && best_score > 1.98f) s.last_paired_commit = best->sequence;
  // Same camera: both rows within ~0.6 degrees (score 2 = identical).
  const bool matched = best && best_score > 1.9999f;
  (matched ? s.tags_matched : s.tags_unmatched).fetch_add(1, std::memory_order_relaxed);
  // A near match (both rows within ~8 degrees: the game nudged its camera after
  // the hook, e.g. shake) still takes that commit's pose; without a pose the
  // frame used to be shown as a flat 2D quad for one frame.
  s.frame_pose = (matched || (best && best_score > 1.98f)) ? best->pose : HeadPose{};
  // M0 title stamp / P0 "appsw delta" (game camera per frame); M29S().mutex is a leaf.
  if (g_m29_camera.load(std::memory_order_relaxed)) [[unlikely]] M29FrameCameraMark(view_inverse, s.frame_pose.serial);
  if (g_q3s_corelog.load(std::memory_order_relaxed)) [[unlikely]] Q3sCoreTitle();  // Q3S TITLE (core log)
  if (g_appsw_p2.load(std::memory_order_relaxed)) [[unlikely]] AppswNoteView(view_inverse);
  // P2 diagnostics D1 / D3 (xr_census.inc): the camera's seq, ring entry and marker tag.
  if (g_census.load(std::memory_order_relaxed)) [[unlikely]] CensusNoteCamera(view_inverse, s.frame_pose);
  // xr_camfifo.inc; debug.gta4.xr_cam_fifo >= 1, else one relaxed load: this camera with the pose just paired into the
  // FIFO (after the census: it reuses the guest counter the census consumed); an unpaired camera keeps the latest
  // commit of this moment (at the camera call, not at Present)
  if (g_cam_fifo.load(std::memory_order_relaxed)) [[unlikely]]
    CamFifoNoteCamera(view_inverse, s.frame_pose,
                      s.commit_count ? &s.commits[(s.commit_count - 1) % s.commits.size()].pose : nullptr);
}

void FramePresented(uint64_t present_id) {
  // F1 positive control (debug.gta4.xr_cam_fifo_spin_us > 0, any mode; else one relaxed load): the render thread
  // presents later, the title's next camera gets further ahead
  if (const uint32_t spin_us = g_cam_fifo_spin_us.load(std::memory_order_relaxed)) [[unlikely]] CamFifoSpin(spin_us);
  if (g_q3s_corelog.load(std::memory_order_relaxed)) [[unlikely]] Q3sCorePresent();  // Q3S TITLE (core log)
  menu::NoteGamePresent();  // FPS counter
  if (const GhostHooks* ghost = g_ghost_hooks.load(std::memory_order_acquire)) [[unlikely]]  // Ghost 'P'
    if (ghost->present) ghost->present(present_id);
  State& s = S();
  std::lock_guard<std::mutex> lock(s.pair_mutex);
  auto& presented = s.presents[s.present_count++ % s.presents.size()];
  presented.id = present_id;
  presented.pose = s.frame_pose;
  // xr_camfifo.inc; debug.gta4.xr_cam_fifo, else one relaxed load: this frame's camera is the oldest unconsumed camera
  // call (the title's main thread runs a frame ahead of this render thread), not the last one; mode 2 also takes its
  // pose as the frame's base pose (quest_camfifo::ChooseBasePose, host-tested: the entry's paired pose, an unpaired
  // entry's camera-time pose, else at Present as below). Off: HEAD's code, unchanged.
  const int fifo_mode = g_cam_fifo.load(std::memory_order_relaxed);
  const quest_camfifo::Pop<HeadPose>* fifo = nullptr;
  bool pose_from_camera;  // (P2 diagnostics D3: the frame's own camera pose, before any fallback)
  if (fifo_mode) [[unlikely]] {
    fifo = CamFifoNotePresented(present_id);
    const quest_camfifo::BaseSrc src = quest_camfifo::ChooseBasePose(
        fifo_mode, fifo, s.frame_pose,
        s.commit_count ? &s.commits[(s.commit_count - 1) % s.commits.size()].pose : nullptr, &presented.pose);
    pose_from_camera = src == quest_camfifo::BaseSrc::kFifo || src == quest_camfifo::BaseSrc::kLast;
    if (src == quest_camfifo::BaseSrc::kM16) s.poses_fallback.fetch_add(1, std::memory_order_relaxed);
    CamFifoNoteBound(src, presented.pose.valid);  // F1 census
  } else {
    pose_from_camera = presented.pose.valid;
    // No camera of this frame was paired: the latest committed head pose (the
    // frame was rendered with the head camera of the last hook call).
    if (!presented.pose.valid && s.commit_count) {
      presented.pose = s.commits[(s.commit_count - 1) % s.commits.size()].pose;
      s.poses_fallback.fetch_add(1, std::memory_order_relaxed);
    }
  }
  if (g_m29_stages.load(std::memory_order_relaxed)) [[unlikely]] {
    M29Stamp(presented.pose.serial, kM29TPresent);
    PaceNotePresent();  // The guest present count (REGRID orphans); pace forces the stages on
  }
  if (g_appsw_p2.load(std::memory_order_relaxed)) [[unlikely]]
    AppswNotePresented(present_id, presented.pose, fifo);  // P2 (F1: the FIFO entry is the record)
  // TAA camera (TaaFrameView): this present's camera, bound as P2 binds its record - the FIFO entry when the FIFO is
  // on (an empty FIFO: no camera, P2's nocam), else HEAD's last FrameCamera since the last Present.
  presented.taa_flags = 0;
  if (g_taa_cam.load(std::memory_order_relaxed)) [[unlikely]] {
    if (fifo_mode) {
      if (fifo && fifo->have && fifo->e.has_view) {
        std::memcpy(presented.taa_vi, fifo->e.vi, sizeof(presented.taa_vi));
        presented.taa_flags |= kTaaViewVi | kTaaViewViFifo;
      }
    } else if (s.taa_has_vi) {
      std::memcpy(presented.taa_vi, s.taa_vi, sizeof(presented.taa_vi));
      presented.taa_flags |= kTaaViewVi;
    }
    if (fifo_mode && fifo && fifo->have && fifo->e.has_proj) {
      std::memcpy(presented.taa_P, fifo->e.P, sizeof(presented.taa_P));
      presented.taa_flags |= kTaaViewP | kTaaViewPFifo;
    } else if (s.taa_has_P) {
      std::memcpy(presented.taa_P, s.taa_P, sizeof(presented.taa_P));
      presented.taa_flags |= kTaaViewP;
    }
  }
  s.taa_has_vi = false;
  // P2 diagnostics D1 / D3 (xr_census.inc): the wall bindings, the pose race.
  if (g_census.load(std::memory_order_relaxed)) [[unlikely]] CensusNotePresented(present_id, presented.pose, pose_from_camera);
  s.frame_pose = HeadPose{};
}

void TagGuestImage(uint64_t image, uint64_t present_id) {
  State& s = S();
  if (!image) return;
  std::lock_guard<std::mutex> lock(s.pair_mutex);
  HeadPose pose;
  for (const auto& presented : s.presents) {
    if (presented.id == present_id && present_id) pose = presented.pose;
  }
  State::Tag* slot = &s.tags[0];
  for (auto& tag : s.tags) {
    if (tag.image == image) {
      slot = &tag;
      break;
    }
    if (tag.sequence < slot->sequence) slot = &tag;
  }
  slot->image = image;
  slot->sequence = ++s.tag_sequence;
  slot->pose = pose;
  if (g_m29_stages.load(std::memory_order_relaxed)) [[unlikely]] M29Stamp(pose.serial, kM29TTag);
  if (DtOn()) [[unlikely]] DtTagged(pose.serial, slot->sequence);  // The recorder frame's pose
  if (M61B() & quest_m61::kBitTl) [[unlikely]] M61RecStamp(quest_m61::kSCbEnter);
  if (g_appsw_p2.load(std::memory_order_relaxed)) [[unlikely]] AppswNoteTag(image, present_id);
}

// The recorder's ipd of the frame just tagged into `image` (stereo_tape BeginFrame, same recorder callback as
// TagGuestImage, before the guest copy / G3 claim read the tag).
void TagFrameStereoIpd(uint64_t image, float ipd) {
  State& s = S();
  if (!image) return;
  std::lock_guard<std::mutex> lock(s.pair_mutex);
  State::Tag* newest = nullptr;
  for (auto& tag : s.tags) {
    if (tag.image == image && tag.sequence && (!newest || tag.sequence > newest->sequence)) newest = &tag;
  }
  if (newest) newest->pose.frame_ipd = ipd;
}

// The clean picture under the panels (quest_hud_clean.h, quest_xr.h). Recorder thread.
uint8_t HudCleanChoose(uint32_t width, uint32_t height, quest_hud_clean::Frame* frame) {
  HudCleanState& h = HC();
  if (!h.on.load(std::memory_order_relaxed) || h.no_slot.load(std::memory_order_relaxed) || !Active() ||
      !quest_hud::On())
    return 0;
  quest_hud_clean::In in;
  in.width = width;
  in.height = height;
  in.on = width == g_n1_ring_w.load(std::memory_order_relaxed) && height == g_n1_ring_h.load(std::memory_order_relaxed);
  if (!in.on) return 0;
  const int64_t now = quest_hud::SteadyMs();
  const auto live = [now](const std::atomic<int64_t>& stamp) {
    const int64_t ms = stamp.load(std::memory_order_relaxed);
    return ms > 0 && now - ms >= 0 && now - ms < quest_hud::kPartShowMs;
  };
  const auto pixels = [&](const std::atomic<float>* box) {
    const float x0 = box[0].load(std::memory_order_relaxed), y0 = box[1].load(std::memory_order_relaxed),
                x1 = box[2].load(std::memory_order_relaxed), y1 = box[3].load(std::memory_order_relaxed);
    quest_hud_clean::Rect r;
    if (!(x1 > x0 && y1 > y0)) return r;
    r.x = int32_t(std::lround(x0 * float(width)));
    r.y = int32_t(std::lround(y0 * float(height)));
    r.w = int32_t(std::lround(x1 * float(width))) - r.x;
    r.h = int32_t(std::lround(y1 * float(height))) - r.y;
    return r;
  };
  in.live[quest_hud_clean::kHelp] = quest_hud::g_part_on[quest_hud::kPartHelp].load(std::memory_order_relaxed) != 0 &&
                                    live(quest_hud::g_part_drawn_ms[quest_hud::kPartHelp]);
  in.live[quest_hud_clean::kRadar] = h.radar.load(std::memory_order_relaxed) && live(quest_hud::g_radar_ms);
  in.box[quest_hud_clean::kHelp] = pixels(quest_hud::g_part_box[quest_hud::kPartHelp]);
  {
    const quest_hud::Box box{quest_hud::g_box[0].load(std::memory_order_relaxed), quest_hud::g_box[1].load(std::memory_order_relaxed),
                             quest_hud::g_box[2].load(std::memory_order_relaxed), quest_hud::g_box[3].load(std::memory_order_relaxed)};
    const quest_hud::PxRect r = quest_hud::BoxPixels(box, width, height);  // (as HudCopy)
    in.box[quest_hud_clean::kRadar] = {r.x, r.y, r.w, r.h};
  }
  const int64_t fade = quest_hud::g_fade_ms.load(std::memory_order_relaxed);
  in.fade_age_ms = fade > 0 ? now - fade : -1;
  return quest_hud_clean::Choose(in, frame);
}
bool HudCleanWanted(uint32_t width, uint32_t height) { return HudCleanChoose(width, height, nullptr) != 0; }
bool HudCleanBegin(uint32_t width, uint32_t height, HudCleanJob* job) {
  HudCleanState& h = HC();
  if (!job || !HudCleanChoose(width, height, &job->frame)) return false;
  std::lock_guard<std::mutex> lock(h.mutex);
  if (!HudCleanEnsure()) return false;
  h.next = (h.next + 1) % quest_hud_clean::kPatches;
  job->frame.patch = int8_t(h.next);
  job->patch = h.patch[h.next];
  job->black = h.black;
  return true;
}
void HudCleanCommit(const HudCleanJob& job) {
  State& s = S();
  std::lock_guard<std::mutex> lock(s.pair_mutex);
  State::Tag* newest = nullptr;
  for (auto& tag : s.tags)
    if (tag.sequence && (!newest || tag.sequence > newest->sequence)) newest = &tag;
  if (!newest) return;
  newest->pose.hud_clean = job.frame;
  HC().saved.fetch_add(1, std::memory_order_relaxed);
}

// TAA camera (quest_head.h). Recorder thread.
// WATER REFL WARP (quest/water/water_warp.inc): a second owner of the same record (WaterCameraWanted). The record
// runs while any owner wants it; it is cleared only when it starts (no owner -> one owner).
namespace {
uint32_t g_frame_cam_owners = 0;  // recorder thread only: bit 0 TAA, bit 1 water warp
void FrameCameraOwner(uint32_t bit, bool on) {
  const uint32_t old = g_frame_cam_owners;
  const uint32_t now = on ? old | bit : old & ~bit;
  if (now == old) return;
  g_frame_cam_owners = now;
  if (bool(now) == g_taa_cam.load(std::memory_order_relaxed)) return;
  State& s = S();
  std::lock_guard<std::mutex> lock(s.pair_mutex);
  s.taa_has_vi = s.taa_has_P = false;  // (nothing stale from an earlier session)
  for (auto& presented : s.presents) presented.taa_flags = 0;
  g_taa_cam.store(now != 0, std::memory_order_relaxed);
}
}  // namespace
void TaaCameraWanted(bool on) { FrameCameraOwner(1u, on); }
void WaterCameraWanted(bool on) { FrameCameraOwner(2u, on); }
bool TaaFrameView(uint64_t present_id, float view_inverse[16], float projection[16], uint32_t* flags) {
  *flags = 0;
  if (!present_id) return false;
  State& s = S();
  std::lock_guard<std::mutex> lock(s.pair_mutex);
  for (const auto& presented : s.presents) {
    if (presented.id != present_id) continue;
    *flags = presented.taa_flags;
    if (presented.taa_flags & kTaaViewVi) std::memcpy(view_inverse, presented.taa_vi, sizeof(presented.taa_vi));
    if (presented.taa_flags & kTaaViewP) std::memcpy(projection, presented.taa_P, sizeof(presented.taa_P));
    return true;
  }
  return false;
}

// FrameProjection, TagGuestDepth, AppswRecOn / AppswRecTarget / AppswRecGpu (exported).
#include "xr_appsw_exports.inc"
// P2 diagnostics: FrameCameraTag, CamCensusOn / CamCensusFrame, AppswDepth2* (exported).
#include "xr_census_exports.inc"
// SDC visibility census: SdcVisWant / SdcVisTagFrame / SdcVisSeq / SdcVisCopy / SdcVisStats (exported).
#include "../sdc/sdc_vis_xr_exports.inc"
// DtRecFrameBegin (quest_dtrace.h, exported), DtWrapDevice (quest_xr.h).
#include "xr_dtrace_exports.inc"
// TDG: TdgCameraFrame / TdgAdd / TdgMax / TdgPresent (quest_turn_diag.h, exported).
#include "xr_tdg.inc"
// HCH: HitchOn / HitchAdd / HitchMax / HitchPipeCreate / HitchPresent / ... (quest_hitch.h).
#include "xr_hitch.inc"

void SetStickHeadRelative(bool on, float basis_offset) {
  S().stick_offset.store(basis_offset, std::memory_order_relaxed);
  S().stick_head_relative.store(on, std::memory_order_relaxed);
}
void SetRightStickTurn(bool on) { S().right_stick_turn.store(on, std::memory_order_relaxed); }
void SetStickDeadZoneLift(float from, float to) {
  S().stick_lift_to.store(to, std::memory_order_relaxed);
  S().stick_lift_from.store(from, std::memory_order_relaxed);
}
void Sticks(float out[4]) {
  for (int i = 0; i < 4; ++i) out[i] = S().stick[i].load(std::memory_order_relaxed);
}
// Driving (quest_head.h).
void GetGripTrigger(int hand, float* grip, float* trigger) {
  const int h = hand == 1 ? 1 : 0;
  if (grip) *grip = S().grip[h].load(std::memory_order_relaxed);
  if (trigger) *trigger = S().trigger[h].load(std::memory_order_relaxed);
  if (const GhostHooks* ghost = g_ghost_hooks.load(std::memory_order_acquire)) [[unlikely]]  // replay
    if (ghost->grip) ghost->grip(h, grip, trigger);
}
void SetCarPad(uint32_t flags) {
  S().car_pad_flags.store(flags, std::memory_order_relaxed);
  S().car_pad_ms.store(SteadyMs(), std::memory_order_release);
}
void SetDriveOverride(bool on, float left_x, uint32_t hand_flags) {
  State& s = S();
  s.drive_left_x.store(std::isfinite(left_x) ? std::clamp(left_x, -1.0f, 1.0f) : 0.0f, std::memory_order_relaxed);
  s.drive_flags.store(hand_flags, std::memory_order_relaxed);
  s.drive_on.store(on, std::memory_order_relaxed);
  s.drive_ms.store(SteadyMs(), std::memory_order_release);
}
void SetSupportGrip(uint32_t hand_flags) {
  State& s = S();
  s.support_flags.store(hand_flags & (kDriveGrabL | kDriveBandL), std::memory_order_relaxed);
  s.support_ms.store(SteadyMs(), std::memory_order_release);
}
bool HandInjectPhase(char* out, int n) {  // (quest_head.h)
  if (out && n > 0) out[0] = 0;
  quest_hand_inject::Sample m;
  if (!HandInjectSample(SteadyMs(), &m)) return false;
  const int i = HandInject().script.load(std::memory_order_acquire);
  if (out && n > 0 && i >= 0) std::snprintf(out, size_t(n), "%s:%s", quest_hand_inject::Scripts()[size_t(i)].name, m.phase);
  return true;
}
void SetGameFrontend(uint32_t word) {  // VR-MENU-NAV (one copy of the word: this library)
  State& s = S();
  s.game_frontend_word.store(word, std::memory_order_relaxed);
  s.game_frontend_ms.store(SteadyMs(), std::memory_order_release);
}
uint32_t GameFrontendWord() {
  const State& s = S();
  const int64_t note = s.game_frontend_ms.load(std::memory_order_acquire);
  return quest_frontend_pad::FreshWord(s.game_frontend_word.load(std::memory_order_relaxed), note, SteadyMs());
}
int64_t GameFrontendAgeMs() {
  const int64_t note = S().game_frontend_ms.load(std::memory_order_acquire);
  return note ? SteadyMs() - note : -1;
}
void SetHolsterGrip(uint32_t own_mask) {  // WPN P1
  State& s = S();
  s.holster_mask.store(own_mask & 15u, std::memory_order_relaxed);
  s.holster_ms.store(SteadyMs(), std::memory_order_release);
}
bool HolsterGrips() { return (HolsterGripMask() & 3u) == 3u; }
void SetScopeWeapon(int type, int hand) {  // Vr-scope
  State& s = S();
  s.scope_type.store(type, std::memory_order_relaxed);
  s.scope_hand.store(hand, std::memory_order_relaxed);
  s.scope_ms.store(SteadyMs(), std::memory_order_release);
}
void SetScopeGun(const ScopeGun& gun) {
  State& s = S();
  std::lock_guard<std::mutex> lock(s.scope_gun_mutex);
  ScopeGun* to = nullptr;
  for (ScopeGun& g : s.scope_guns)  // placed twice in one frame: the last one is drawn
    if (g.ms && g.serial == gun.serial) to = &g;
  if (!to) to = &s.scope_guns[s.scope_gun_next++ % s.scope_guns.size()];
  *to = gun;
  to->ms = SteadyMs();
}
bool ReadScopeSight(ScopeSight* out, int64_t max_age_ms) {
  State& s = S();
  std::lock_guard<std::mutex> lock(s.scope_sight_mutex);
  const int64_t age = SteadyMs() - s.scope_sight_ms;
  if (!s.scope_sight_ms || age < 0 || age > max_age_ms) return false;
  *out = s.scope_sight;
  return true;
}
void Pulse(int hand, float amplitude, int ms) {
  const int h = hand == 1 ? 1 : 0;
  S().pulse_amplitude[h].store(amplitude, std::memory_order_relaxed);
  S().pulse_ms[h].store(ms, std::memory_order_relaxed);
  S().pulse_seq[h].fetch_add(1, std::memory_order_release);
}
void SetStereoIpd(float ipd) { S().stereo_ipd.store(ipd, std::memory_order_relaxed); }
float StereoIpd() { return S().stereo_ipd.load(std::memory_order_relaxed); }
int EyeCenterMode() {  // Re-read every 64 calls (camera hook + XR layer, ~2 per frame)
  static std::atomic<uint32_t> calls{0};
  static std::atomic<int> mode{quest_eye::kEyeCenterTagged};
  if ((calls.fetch_add(1, std::memory_order_relaxed) & 63u) == 0) {
    char text[PROP_VALUE_MAX] = {};
    const bool set = __system_property_get("debug.gta4.vr_eye_center", text) > 0;
    mode.store(quest_eye::EyeCenterModeOf(set ? text : nullptr), std::memory_order_relaxed);
  }
  return mode.load(std::memory_order_relaxed);
}
bool EyeCenter() { return EyeCenterMode() != quest_eye::kEyeCenterOff; }

HeadPose ReadHeadPose() {
  State& s = S();
  std::lock_guard<std::mutex> lock(s.head_mutex);
  return s.head;
}

// BODY-SCALE (quest_head.h): VR menu RECENTER. The count rides on the next published pose (no lock needed).
void RequestRecenter() {
  const uint32_t n = S().recenter_requests.fetch_add(1, std::memory_order_relaxed) + 1;
  QLOG(ANDROID_LOG_WARN, "VR menu recenter requested (%u)", n);
}

int SessionState() { return S().session_state.load(std::memory_order_relaxed); }

// quest_pace.h: the camera hook's head pose. Off / not live: one relaxed load, then ReadHeadPose straight
// into the caller's object (no extra HeadPose is built or copied).
HeadPose PaceReadHeadPose(const void* game_frame_be) {
  const uint32_t flags = g_pace_flags.load(std::memory_order_relaxed);
  if (flags & kPaceFlagLive) [[unlikely]] {
    HeadPose paced;
    // pace_point 1: the gate is after the title Present, the camera takes the latest grid pose
    if ((flags & kPaceFlagPoint1) ? PaceLatestPose(&paced) : PaceGate(kPaceGateUpdate, &paced, game_frame_be))
      return paced;
  }
  return ReadHeadPose();
}

void SetRumble(uint16_t left, uint16_t right) {
  S().rumble.store(uint32_t(left) << 16 | right, std::memory_order_relaxed);
}

PadState ReadPad() {
  // debug.gta4.pad_inject <hex XInput buttons>[:<lx>,<ly>,<rx>,<ry>[,<lt>,<rt>]], read twice
  // a second. Buttons are held (OR-ed into the real pad). census with camera motion, P6: the
  // optional part after ':' REPLACES the sticks (signed decimal, -32768..32767, +y up as
  // XInput) and, when given, the triggers (0..255): e.g. "0:0,0,12000,0" turns the camera
  // right, "0:0,32767,0,0" walks forward, "0:0,0,0,0,0,200" drives (RT). Without ':' the
  // sticks stay the real pad's (as before).
  static std::atomic<int64_t> next_read{0};
  static std::atomic<uint32_t> inject{0};
  // Bit 32 of inject_axes: sticks injected; bit 33: triggers injected; bits 0..31 lx | ly << 16
  // (int16), inject_axes2: rx | ry << 16, inject_triggers: lt | rt << 8.
  static std::atomic<uint64_t> inject_axes{0};
  static std::atomic<uint32_t> inject_axes2{0}, inject_triggers{0};
  // a value already set at the first read after the start is ignored until it changes (quest_test_prop.h
  // LaunchBaseline; one reader per window: the compare-exchange below, the baseline under its mutex).
  static std::mutex base_mu;
  static quest_test_prop::LaunchBaseline base;
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  int64_t due = next_read.load(std::memory_order_relaxed);
  if (now >= due && next_read.compare_exchange_strong(due, now + 500, std::memory_order_relaxed)) {
    char text[PROP_VALUE_MAX] = {};
    uint32_t value = 0;
    uint64_t axes = 0;
    uint32_t axes2 = 0, triggers = 0;
    if (__system_property_get("debug.gta4.pad_inject", text) <= 0) text[0] = 0;
    {
      std::lock_guard<std::mutex> lock(base_mu);
      const std::string v = base.Filter(text);
      if (base.IgnoredNow())
        QLOG(ANDROID_LOG_WARN, "baseline: pad_inject '%s' was set before this launch - ignored (set a NEW value)", text);
      std::snprintf(text, sizeof text, "%s", v.c_str());
    }
    if (text[0]) {
      char* end = nullptr;
      value = uint32_t(std::strtoul(text, &end, 16)) & 0xFFFFu;
      if (end && *end == ':') {
        long v[6] = {};
        int count = 0;
        const char* p = end + 1;
        while (count < 6 && *p) {
          char* next = nullptr;
          v[count] = std::strtol(p, &next, 10);
          if (next == p) break;
          ++count;
          p = *next == ',' ? next + 1 : next;
          if (*next != ',') break;
        }
        const auto axis = [](long a) { return uint16_t(int16_t(std::clamp(a, -32768L, 32767L))); };
        const auto trigger = [](long a) { return uint32_t(std::clamp(a, 0L, 255L)); };
        if (count >= 4) {
          axes = (uint64_t(1) << 32) | axis(v[0]) | uint64_t(axis(v[1])) << 16;
          axes2 = axis(v[2]) | uint32_t(axis(v[3])) << 16;
        }
        if (count >= 6) {
          axes |= uint64_t(1) << 33;
          triggers = trigger(v[4]) | trigger(v[5]) << 8;
        }
      }
    }
    inject.store(value, std::memory_order_relaxed);
    inject_axes2.store(axes2, std::memory_order_relaxed);
    inject_triggers.store(triggers, std::memory_order_relaxed);
    inject_axes.store(axes, std::memory_order_relaxed);
  }
  PadState pad;
  {
    std::lock_guard<std::mutex> lock(S().pad_mutex);
    pad = S().pad;
  }
  // CUTSWEEP (xr_hitch.inc SweepPadPulse): the sweep's skip pulse ORs in like pad_inject (none: one load)
  const uint16_t injected = uint16_t(inject.load(std::memory_order_relaxed)) | SweepPadButtons();
  if (injected) {
    pad.connected = true;
    pad.buttons |= injected;
    pad.packet += 0x10000u * injected;  // a new packet whenever the injection changes
  }
  const uint64_t axes = inject_axes.load(std::memory_order_relaxed);
  if (axes >> 32) {
    const uint32_t axes2 = inject_axes2.load(std::memory_order_relaxed);
    pad.connected = true;
    pad.left_x = int16_t(uint16_t(axes));
    pad.left_y = int16_t(uint16_t(axes >> 16));
    pad.right_x = int16_t(uint16_t(axes2));
    pad.right_y = int16_t(uint16_t(axes2 >> 16));
    if (axes & (uint64_t(1) << 33)) {
      const uint32_t triggers = inject_triggers.load(std::memory_order_relaxed);
      pad.left_trigger = uint8_t(triggers);
      pad.right_trigger = uint8_t(triggers >> 8);
    }
    // A new packet whenever the injected axes change.
    pad.packet += uint32_t(axes) * 0x9E3779B1u + axes2 * 0x85EBCA77u +
                  inject_triggers.load(std::memory_order_relaxed) * 0xC2B2AE3Du;
  }
  // GHOST BENCH: the pad the game sees (record; replaced during a replay with debug.gta4.ghost_pad)
  if (const GhostHooks* ghost = g_ghost_hooks.load(std::memory_order_acquire)) [[unlikely]]
    if (ghost->pad) ghost->pad(&pad);
  // THROWABLES: the RT gate of a throwable in the VR hand (WEAPON AIM RDR1), last. VR-MENU-NAV: not while the game's
  // menu gets the plain pad (no throw sequence / semi-auto gate on a menu trigger).
  if (const VrInputHooks* vh = g_vr_input_hooks.load(std::memory_order_acquire)) [[unlikely]] {
    if (S().menu_route.load(std::memory_order_relaxed))
      S().vr_hooks_skipped.fetch_add(1, std::memory_order_relaxed);
    else if (vh->pad)
      vh->pad(&pad);
  }
  return pad;
}

bool CreateVulkanInstance(PFN_vkGetInstanceProcAddr get_instance_proc_addr,
                          const VkInstanceCreateInfo& info, VkInstance* out, VkResult* result) {
  std::lock_guard<std::mutex> lock(InitMutex());
  State& s = S();
  if (Disabled() || !get_instance_proc_addr || !out || !result) return false;
  if (!InitializeXr()) return false;
  Xr& x = X();
  if (!x.CreateVulkanInstance &&
      (!XrLoad("xrGetVulkanGraphicsRequirements2KHR", x.GetVulkanGraphicsRequirements2) ||
       !XrLoad("xrCreateVulkanInstanceKHR", x.CreateVulkanInstance) ||
       !XrLoad("xrGetVulkanGraphicsDevice2KHR", x.GetVulkanGraphicsDevice2) ||
       !XrLoad("xrCreateVulkanDeviceKHR", x.CreateVulkanDevice) || !LoadSessionFunctions())) {
    x.CreateVulkanInstance = nullptr;
    return false;
  }
  XrGraphicsRequirementsVulkan2KHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
  if (XR_FAILED(x.GetVulkanGraphicsRequirements2(s.instance, s.system, &requirements))) {
    return false;
  }
  XrVulkanInstanceCreateInfoKHR create{XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
  create.systemId = s.system;
  create.pfnGetInstanceProcAddr = get_instance_proc_addr;
  create.vulkanCreateInfo = &info;
  VkResult vk = VK_ERROR_INITIALIZATION_FAILED;
  const XrResult r = x.CreateVulkanInstance(s.instance, &create, out, &vk);
  if (XR_FAILED(r)) {
    QLOG(ANDROID_LOG_ERROR, "xrCreateVulkanInstanceKHR failed: %d (vk %d)", r, int(vk));
    return false;
  }
  *result = vk;
  if (vk == VK_SUCCESS) {
    s.vk_gipa = get_instance_proc_addr;
    s.vk_instance = *out;
    // The split layout's Vulkan 1.1 gate (XrQueueSplitPrecondition).
    s.vk_instance_api = info.pApplicationInfo ? info.pApplicationInfo->apiVersion : 0u;
    QLOG(ANDROID_LOG_INFO, "Vulkan instance created through OpenXR");
  }
  return true;
}

namespace {
// R7 v2 A-full S5: sets shaderSampledImageArrayNonUniformIndexing in the Vulkan12Features the
// SDK chained, when gta4_quest_nd_nonuniform (or debug.gta4.nd_nonuniform) asks and the device
// supports it.
// Off: no query, no write. Logcat GTA4XR: "nd-nonuniform requested=.. supported=.. enabled=.."
NdAfNonUniform NdNonUniformForDevice(VkInstance instance, VkPhysicalDevice physical,
                                     const VkDeviceCreateInfo& augmented) {
  bool requested = REXCVAR_GET(gta4_quest_nd_nonuniform);
  char text[PROP_VALUE_MAX] = {};
  if (__system_property_get("debug.gta4.nd_nonuniform", text) > 0 &&
      (text[0] == '0' || text[0] == '1') && text[1] == 0)
    requested = text[0] == '1';
  if (!requested) return {};
  auto features2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
      S().vk_gipa(instance, "vkGetPhysicalDeviceFeatures2"));
  const NdAfNonUniform r =
      NdAfEnableNonUniform(augmented.pNext, true, NdAfQueryNonUniform(features2, physical));
  QLOG(ANDROID_LOG_WARN, "nd-nonuniform requested=1 supported=%d enabled=%d (%s)",
       int(r.supported), int(r.enabled), r.reason);
  return r;
}

// The XR queue's layout (port of RDR1 native/src/runtime/ VulkanBootstrap.cpp:6-28/146-285,
// VulkanBootstrap.h:39-66, GameVulkanBridge.cpp:27-51). pQueuePriorities are ignored by the Quest 3 driver
// (RDR1: the XR blit started 27.9 ms after its submit, behind the whole game frame), so today's 0.25 / 1.0 in
// one create-info does not help the XR thread. The split layout makes the game's create-info protected-capable
// (VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT, submissions stay unprotected) and gives the XR queue its own flags-0
// create-info of the same family with VK_QUEUE_GLOBAL_PRIORITY_HIGH;
// RDR1: blit start 0.4-4 ms after submit, +0.31 ms per game frame.
// KNOWN SPEC DEVIATION: VUID-VkDeviceCreateInfo-queueFamilyIndex-02802 allows the second create-info of the
// family (protected + flags 0), but VUID-VkDeviceCreateInfo-pQueueCreateInfos-06654 requires every create-info
// of one family to have the same global priority, and the game's one has the implicit default (MEDIUM).
// SPLIT_HIGH (modes 1/2) therefore relies on Adreno driver behaviour, exactly as RDR1 does
// (VulkanBootstrap.cpp:252-256); the validation layers report 06654. SPLIT_NORMAL (mode 3) is spec-valid. The
// legal alternative is the XR queue in a second graphics/compute/transfer-capable family with its own HIGH
// create-info: XrQueueLog prints every family (families=) so the headset log shows whether Quest 3 has one.
// setprop debug.gta4.xr_queue_prio (read at device creation): unset / 0 = today's layout exactly (no query, no
// vkGetDeviceQueue2); 1 = SPLIT_HIGH behind the startup-verified guard; 2 = SPLIT_HIGH, guard bypassed (RDR1's
// property semantics); 3 = SPLIT_NORMAL (the split without the priority struct / extension, a layout control,
// RDR1 VulkanBootstrap.h:45), guarded. Any failed precondition or failed split create = today's layout.
enum class XrQueueLayout { kToday, kSplitHigh, kSplitNormal };
const char* XrQueueLayoutName(XrQueueLayout layout) {
  switch (layout) {
    case XrQueueLayout::kSplitHigh: return "SPLIT_HIGH";
    case XrQueueLayout::kSplitNormal: return "SPLIT_NORMAL";
    default: return "TODAY";
  }
}
struct XrQueuePlan {
  char prop[PROP_VALUE_MAX] = {};
  XrQueueLayout requested = XrQueueLayout::kToday;
  XrQueueLayout active = XrQueueLayout::kToday;
  bool gated = false;      // 1 / 3: the startup-verified guard applies; 2: bypassed
  bool attempt = false;    // every precondition and the guard passed: try the split create
  const char* reason = "OK";
  const char* gate = "NONE";
  uint32_t selected = 0;   // the game's create-info (index in info.pQueueCreateInfos)
  uint32_t game_queues = 0;
  uint32_t game_flags = 0;
  const char* ext = "";    // VK_EXT/KHR_global_priority in the split request
  bool ext_added = false;  // ... added by us (not listed by the SDK)
  bool protected_memory = false;
  bool marker_created = false;
  int split_xr = 0, split_vk = 0;
};

// RDR1 VulkanBootstrap.cpp:9-17 splitChainConflict (VUID-VkDeviceCreateInfo-pNext-02830).
const char* XrQueueChainConflict(const void* next) {
  unsigned n = 0;
  for (auto* p = static_cast<const VkBaseInStructure*>(next); p; p = p->pNext) {
    if (++n > 64) return "DEVICE_CHAIN_TOO_LONG";
    if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES) return "VULKAN11_FEATURES_IN_CHAIN";
    if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES)
      return "PROTECTED_FEATURE_IN_CHAIN";
  }
  return nullptr;
}

// RDR1 VulkanBootstrap.cpp:166-208 splitPrecondition + 216-228 (the family's create-info). Only queries; nullptr =
// all passed. `augmented` is the final request of today's layout (FSR, multiview, nonuniform applied).
const char* XrQueueSplitPrecondition(VkInstance instance, VkPhysicalDevice physical,
                                     const VkDeviceCreateInfo& info, const VkDeviceCreateInfo& augmented,
                                     uint32_t family, const std::vector<VkQueueFamilyProperties>& families,
                                     XrQueuePlan* p) {
  State& s = S();
  if (family >= families.size() || !info.pQueueCreateInfos) return "UNSUPPORTED_QUEUE";
  uint32_t selected = info.queueCreateInfoCount;
  for (uint32_t i = 0; i < info.queueCreateInfoCount; ++i) {
    const VkDeviceQueueCreateInfo& q = info.pQueueCreateInfos[i];
    if (q.queueFamilyIndex != family) continue;
    // One flags-0 create-info of the family only (RDR1 VulkanBootstrap.cpp:222-226).
    if (selected != info.queueCreateInfoCount || q.flags != 0) return "UNSUPPORTED_QUEUE";
    selected = i;
  }
  if (selected == info.queueCreateInfoCount) return "UNSUPPORTED_QUEUE";
  const VkDeviceQueueCreateInfo& game = info.pQueueCreateInfos[selected];
  p->selected = selected;
  p->game_queues = game.queueCount;
  if (game.pNext) return "QUEUE_CREATE_PNEXT";
  if (const char* conflict = XrQueueChainConflict(augmented.pNext)) return conflict;
  if (augmented.enabledExtensionCount > 256 ||
      (augmented.enabledExtensionCount && !augmented.ppEnabledExtensionNames))
    return "EXTENSION_LIST_INVALID";
  if (!(families[family].queueFlags & VK_QUEUE_PROTECTED_BIT)) return "NO_PROTECTED_QUEUE";
  if (!game.queueCount || game.queueCount > State::kSplitMaxGameQueues) return "TOO_MANY_GAME_QUEUES";
  if (game.queueCount + 1 > families[family].queueCount) return "NO_SPARE_QUEUE";
  // PROTECTED_BIT, VkPhysicalDeviceProtectedMemoryFeatures and vkGetDeviceQueue2 are core 1.1; the vk_gipa
  // pointers are trampolines even on a 1.0 instance (the SDK clamps the device to 1.0 then,
  // vulkan_device.cpp:127-141), so the versions are checked, not the pointers.
  {
    auto device_properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
        s.vk_gipa(instance, "vkGetPhysicalDeviceProperties"));
    if (!device_properties) return "VULKAN_1_1_REQUIRED";
    VkPhysicalDeviceProperties properties{};
    device_properties(physical, &properties);
    if (properties.apiVersion < VK_API_VERSION_1_1 || s.vk_instance_api < VK_API_VERSION_1_1)
      return "VULKAN_1_1_REQUIRED";
  }
  auto features2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
      s.vk_gipa(instance, "vkGetPhysicalDeviceFeatures2"));
  if (!features2) return "NO_FEATURES2";
  s.split_get_queue2 =
      reinterpret_cast<PFN_vkGetDeviceQueue2>(s.vk_gipa(instance, "vkGetDeviceQueue2"));
  if (!s.split_get_queue2) return "NO_GET_DEVICE_QUEUE2";
  VkPhysicalDeviceProtectedMemoryFeatures protected_features{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES};
  VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  f2.pNext = &protected_features;
  features2(physical, &f2);
  p->protected_memory = protected_features.protectedMemory == VK_TRUE;
  if (!p->protected_memory) return "NO_PROTECTED_MEMORY";
  if (p->requested != XrQueueLayout::kSplitHigh) return nullptr;
  // The global priority extension: the one the request lists already (never a duplicate), else EXT, else KHR.
  for (uint32_t i = 0; i < augmented.enabledExtensionCount; ++i) {
    const char* name = augmented.ppEnabledExtensionNames[i];
    if (!name) continue;
    if (!std::strcmp(name, VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME)) {
      p->ext = VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME;
      return nullptr;
    }
    if (!std::strcmp(name, VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME)) {
      p->ext = VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME;
      return nullptr;
    }
  }
  auto enumerate = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(
      s.vk_gipa(instance, "vkEnumerateDeviceExtensionProperties"));
  if (!enumerate) return "NO_EXTENSION_QUERY";
  uint32_t count = 0;
  if (enumerate(physical, nullptr, &count, nullptr) != VK_SUCCESS || count > 4096)
    return "EXTENSION_QUERY_FAILED";
  std::vector<VkExtensionProperties> available(count);
  const VkResult listed = enumerate(physical, nullptr, &count, available.data());
  if ((listed != VK_SUCCESS && listed != VK_INCOMPLETE) || count > available.size())
    return "EXTENSION_QUERY_FAILED";
  bool ext = false, khr = false;
  for (uint32_t i = 0; i < count; ++i) {
    ext |= !std::strcmp(available[i].extensionName, VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME);
    khr |= !std::strcmp(available[i].extensionName, VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME);
  }
  if (!ext && !khr) return "NO_GLOBAL_PRIORITY_EXTENSION";
  p->ext = ext ? VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME : VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME;
  p->ext_added = true;
  return nullptr;
}

// The layout decision (RDR1 GameVulkanBridge.cpp:27-51 chooseQueueLayout + splitGate, VulkanBootstrap.cpp:238-244).
// Mode 0 reads the property and only looks for a stale marker (re-arm, RDR1 GameQueues.h:117-121).
XrQueuePlan XrQueueChoose(VkInstance instance, VkPhysicalDevice physical, const VkDeviceCreateInfo& info,
                          const VkDeviceCreateInfo& augmented, uint32_t family,
                          const std::vector<VkQueueFamilyProperties>& families) {
  XrQueuePlan p;
  if (__system_property_get("debug.gta4.xr_queue_prio", p.prop) == 1 && p.prop[1] == 0) {
    if (p.prop[0] == '1') {
      p.requested = XrQueueLayout::kSplitHigh;
      p.gated = true;
    } else if (p.prop[0] == '2') {
      p.requested = XrQueueLayout::kSplitHigh;
    } else if (p.prop[0] == '3') {
      p.requested = XrQueueLayout::kSplitNormal;
      p.gated = true;
    }
  }
  const std::string marker = XrQueueMarkerPath();
  struct stat st {};
  const bool marker_now = !marker.empty() && stat(marker.c_str(), &st) == 0;
  // Latched once per process at the first device creation (RDR1 GameVulkanBridge.cpp:71): a later device of this
  // process does not see its own predecessor's marker as a previous launch's.
  static int prev_unverified = -1;
  if (prev_unverified < 0) prev_unverified = marker_now ? 1 : 0;
  if (p.requested == XrQueueLayout::kToday) {
    if (marker_now) {
      p.gate = std::remove(marker.c_str()) == 0 ? "REARMED" : "REARM_FAILED";
      prev_unverified = 0;
    }
    return p;
  }
  if (!p.gated) {
    p.gate = "BYPASS";
  } else if (prev_unverified == 1) {
    p.gate = "PREV_UNVERIFIED";
    p.reason = "PREV_SPLIT_UNVERIFIED";
    return p;
  }
  if (const char* reason =
          XrQueueSplitPrecondition(instance, physical, info, augmented, family, families, &p)) {
    p.reason = reason;
    p.ext = "";
    p.ext_added = false;
    return p;
  }
  if (p.gated) {
    // The guard: the marker is written before the split create; no marker, no split (RDR1 SPLIT_GATE_REFUSED).
    std::FILE* f = marker.empty() ? nullptr : std::fopen(marker.c_str(), "w");
    if (!f) {
      p.gate = marker.empty() ? "NO_FILES_DIR" : "MARKER_WRITE_FAILED";
      p.reason = "SPLIT_GATE_REFUSED";
      p.ext = "";
      p.ext_added = false;
      return p;
    }
    std::fclose(f);
    p.marker_created = true;
    p.gate = "ARMED";
  }
  p.attempt = true;
  return p;
}

void XrQueueLog(const XrQueuePlan& p, uint32_t family, const std::vector<VkQueueFamilyProperties>& families,
                uint32_t xr_index) {
  const bool known = family < families.size();
  // every family as index:flags/count (the legal SPLIT_HIGH route needs a second graphics/compute/
  // transfer-capable family) and the 06654 status of the active layout.
  char family_list[160] = {};
  size_t used = 0;
  for (size_t i = 0; i < families.size() && used + 24 < sizeof(family_list); ++i) {
    const int n = std::snprintf(family_list + used, sizeof(family_list) - used, "%s%zu:0x%x/%u",
                                i ? ";" : "", i, uint32_t(families[i].queueFlags), families[i].queueCount);
    if (n <= 0) break;
    used += size_t(n);
  }
  QLOG(ANDROID_LOG_WARN,
       "xr-queue-prio: prop=%s requested=%s active=%s reason=%s family=%u familyFlags=0x%x familyQueues=%u "
       "gameQueues=%u gameFlags=0x%x xrIndex=%u globalPriority=%u ext=%s added=%d protectedMemory=%d "
       "splitXr=%d splitVk=%d gate=%s spec06654=%s families=%s",
       p.prop[0] ? p.prop : "unset", XrQueueLayoutName(p.requested), XrQueueLayoutName(p.active), p.reason,
       family, known ? uint32_t(families[family].queueFlags) : 0u, known ? families[family].queueCount : 0u,
       p.game_queues, p.game_flags, xr_index,
       p.active == XrQueueLayout::kSplitHigh ? uint32_t(VK_QUEUE_GLOBAL_PRIORITY_HIGH_KHR) : 0u,
       p.ext[0] ? p.ext : "none", int(p.ext_added), int(p.protected_memory), p.split_xr, p.split_vk, p.gate,
       p.active == XrQueueLayout::kSplitHigh ? "deviation" : "ok", family_list[0] ? family_list : "none");
}
}  // namespace

bool CreateVulkanDevice(VkInstance instance, VkPhysicalDevice physical,
                        const VkDeviceCreateInfo& info, uint32_t family, VkDevice* out,
                        VkResult* result) {
  std::lock_guard<std::mutex> lock(InitMutex());
  State& s = S();
  Xr& x = X();
  if (!s.vk_instance || instance != s.vk_instance || !x.CreateVulkanDevice || !out || !result) {
    return false;
  }
  XrVulkanGraphicsDeviceGetInfoKHR device_info{XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
  device_info.systemId = s.system;
  device_info.vulkanInstance = instance;
  VkPhysicalDevice xr_physical = VK_NULL_HANDLE;
  if (XR_FAILED(x.GetVulkanGraphicsDevice2(s.instance, &device_info, &xr_physical)) ||
      xr_physical != physical) {
    QLOG(ANDROID_LOG_ERROR, "OpenXR physical device differs from the SDK's choice");
    return false;
  }
  auto queue_properties = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
      s.vk_gipa(instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
  uint32_t family_count = 0;
  queue_properties(physical, &family_count, nullptr);
  std::vector<VkQueueFamilyProperties> families(family_count);
  queue_properties(physical, &family_count, families.data());

  // One more queue in the SDK's graphics family, private to the XR thread.
  std::vector<VkDeviceQueueCreateInfo> queues(info.pQueueCreateInfos,
                                              info.pQueueCreateInfos + info.queueCreateInfoCount);
  std::vector<float> priorities;
  uint32_t xr_index = UINT32_MAX;
  for (auto& queue : queues) {
    if (queue.queueFamilyIndex != family) continue;
    if (family < family_count && queue.queueCount < families[family].queueCount) {
      priorities.assign(queue.pQueuePriorities, queue.pQueuePriorities + queue.queueCount);
      // The XR thread's copies must not wait behind a whole game frame on the
      // GPU (xrWaitFrame paces on them: the XR loop ran at 56 Hz with the GPU
      // busy): the SDK's queues get a lower priority than the XR queue.
      for (float& p : priorities) p = std::min(p, 0.25f);
      priorities.push_back(1.0f);
      xr_index = queue.queueCount;
      queue.queueCount += 1;
      queue.pQueuePriorities = priorities.data();
    }
    break;
  }
  if (xr_index == UINT32_MAX) {
    QLOG(ANDROID_LOG_ERROR, "no spare queue in family %u for OpenXR", family);
    return false;
  }
  VkDeviceCreateInfo augmented = info;
  augmented.queueCreateInfoCount = uint32_t(queues.size());
  augmented.pQueueCreateInfos = queues.data();

  // M5 foveation: VK_KHR_fragment_shading_rate with a rate attachment (the
  // RDR1 Quest path; Adreno 740 supports it). Enabled only when the pipeline
  // and attachment rates, an 8..16 px texel and R8_UINT linear attachments are
  // all available; quest_stereo foveates the eye passes with it.
  std::vector<const char*> extensions(info.ppEnabledExtensionNames,
                                      info.ppEnabledExtensionNames + info.enabledExtensionCount);
  VkPhysicalDeviceFragmentShadingRateFeaturesKHR fsr_features{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR};
  {
    auto enumerate = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(
        s.vk_gipa(instance, "vkEnumerateDeviceExtensionProperties"));
    auto features2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
        s.vk_gipa(instance, "vkGetPhysicalDeviceFeatures2"));
    auto properties2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
        s.vk_gipa(instance, "vkGetPhysicalDeviceProperties2"));
    auto format_properties = reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(
        s.vk_gipa(instance, "vkGetPhysicalDeviceFormatProperties"));
    bool has_extension = false, already = false;
    if (enumerate) {
      uint32_t count = 0;
      enumerate(physical, nullptr, &count, nullptr);
      std::vector<VkExtensionProperties> available(count);
      enumerate(physical, nullptr, &count, available.data());
      for (const auto& e : available) {
        if (!std::strcmp(e.extensionName, VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME))
          has_extension = true;
      }
    }
    for (const char* e : extensions) {
      if (!std::strcmp(e, VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME)) already = true;
    }
    VkPhysicalDeviceFragmentShadingRateFeaturesKHR supported{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR};
    VkPhysicalDeviceFragmentShadingRatePropertiesKHR fsr_properties{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_PROPERTIES_KHR};
    if (has_extension && !already && features2 && properties2 && format_properties) {
      VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
      f2.pNext = &supported;
      features2(physical, &f2);
      VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
      p2.pNext = &fsr_properties;
      properties2(physical, &p2);
      VkFormatProperties format{};
      format_properties(physical, VK_FORMAT_R8_UINT, &format);
      const VkExtent2D lo = fsr_properties.minFragmentShadingRateAttachmentTexelSize;
      const VkExtent2D hi = fsr_properties.maxFragmentShadingRateAttachmentTexelSize;
      uint32_t texel = 0;
      for (uint32_t t : {16u, 8u}) {
        if (!texel && t >= lo.width && t <= hi.width && t >= lo.height && t <= hi.height) texel = t;
      }
      const bool linear = (format.linearTilingFeatures &
                           VK_FORMAT_FEATURE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR) != 0;
      QLOG(ANDROID_LOG_INFO,
           "fragment shading rate: pipeline %u primitive %u attachment %u, texel %ux%u..%ux%u, "
           "max fragment %ux%u, non-trivial combiners %u, depth writes %u, linear R8 %u",
           supported.pipelineFragmentShadingRate, supported.primitiveFragmentShadingRate,
           supported.attachmentFragmentShadingRate, lo.width, lo.height, hi.width, hi.height,
           fsr_properties.maxFragmentSize.width, fsr_properties.maxFragmentSize.height,
           fsr_properties.fragmentShadingRateNonTrivialCombinerOps,
           fsr_properties.fragmentShadingRateWithShaderDepthStencilWrites, linear);
      if (supported.pipelineFragmentShadingRate && supported.attachmentFragmentShadingRate &&
          texel && linear && fsr_properties.fragmentShadingRateWithShaderDepthStencilWrites) {
        fsr_features.pipelineFragmentShadingRate = VK_TRUE;
        fsr_features.attachmentFragmentShadingRate = VK_TRUE;
        fsr_features.pNext = const_cast<void*>(augmented.pNext);
        augmented.pNext = &fsr_features;
        extensions.push_back(VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME);
        augmented.enabledExtensionCount = uint32_t(extensions.size());
        augmented.ppEnabledExtensionNames = extensions.data();
        s.fsr_texel = texel;
      }
    }
  }

  // xr_dtrace_dev.inc: VK_EXT_calibrated_timestamps for the trace's clock mapping, when offered (debug.gta4.xr_dtrace
  // 1 only; off: the extension list is untouched).
  if (DtOn()) [[unlikely]] DtDeviceExtension(instance, physical, extensions, augmented);
  // The multiview feature (core 1.1) for the stereo layer's multiview scopes;
  // set in an existing 1.1 / multiview struct, else chained.
  VkPhysicalDeviceMultiviewFeatures multiview_features{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES};
  {
    bool found = false;
    for (auto* n = static_cast<VkBaseOutStructure*>(const_cast<void*>(augmented.pNext)); n;
         n = n->pNext) {
      if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES) {
        reinterpret_cast<VkPhysicalDeviceVulkan11Features*>(n)->multiview = VK_TRUE;
        found = true;
      } else if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES) {
        reinterpret_cast<VkPhysicalDeviceMultiviewFeatures*>(n)->multiview = VK_TRUE;
        found = true;
      }
    }
    if (!found) {
      multiview_features.multiview = VK_TRUE;
      multiview_features.pNext = const_cast<void*>(augmented.pNext);
      augmented.pNext = &multiview_features;
    }
  }
  // R7 v2 A-full S5: NonUniform (default off: chain untouched).
  NdAfNonUniform nonuniform = NdNonUniformForDevice(instance, physical, augmented);
  // timelineSemaphore enabled for a D1 launch (prop set; else untouched), then noted
  VkPhysicalDeviceTimelineSemaphoreFeatures dl_timeline{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
  HgReadLaunch();  // xr_hgate.inc: debug.gta4.xr_hgate latched here (unset: nothing, no line)
  DlEnableTimeline(instance, physical, augmented, &dl_timeline);  // (D2: also for a latched xr_hgate)
  DlNoteDevice(augmented.pNext);  // timelineSemaphore in the final request (a pointer walk)
  // debug.gta4.xr_queue_prio: the queue layout; `augmented` above stays today's request (also the fallback
  // of a failed split). Mode 0: no query, the create below exactly as before.
  XrQueuePlan queue_plan = XrQueueChoose(instance, physical, info, augmented, family, families);
  XrVulkanDeviceCreateInfoKHR create{XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
  create.systemId = s.system;
  create.pfnGetInstanceProcAddr = s.vk_gipa;
  create.vulkanPhysicalDevice = physical;
  create.vulkanCreateInfo = &augmented;
  VkResult vk = VK_ERROR_INITIALIZATION_FAILED;
  bool split_created = false;
  VkQueue split_resolved[State::kSplitMaxGameQueues] = {};  // the game's vkGetDeviceQueue2 handles (split only)
  if (queue_plan.attempt) {
    // Split request (RDR1 VulkanBootstrap.cpp:246-277; storage local to this block): the SDK's create-infos with the
    // game's one protected-capable (its count and 1.0 priorities unchanged, no earlier pQueuePriorities are
    // ignored), plus the XR queue's own flags-0 create-info (HIGH global priority for SPLIT_HIGH: the 06654
    // deviation above), protectedMemory chained in front of today's chain
    // (VUID-VkDeviceQueueCreateInfo-flags-02861), the global priority extension added when the SDK does not list it.
    std::vector<VkDeviceQueueCreateInfo> split_queues(
        info.pQueueCreateInfos, info.pQueueCreateInfos + info.queueCreateInfoCount);
    split_queues[queue_plan.selected].flags = VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT;
    VkDeviceQueueGlobalPriorityCreateInfoKHR priority{
        VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_KHR};
    priority.globalPriority = VK_QUEUE_GLOBAL_PRIORITY_HIGH_KHR;  // RDR1 VulkanBootstrap.h:52 (never REALTIME)
    static const float kXrQueuePriority = 1.0f;
    VkDeviceQueueCreateInfo xr_queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    xr_queue_info.pNext = queue_plan.requested == XrQueueLayout::kSplitHigh ? &priority : nullptr;
    xr_queue_info.flags = 0;
    xr_queue_info.queueFamilyIndex = family;
    xr_queue_info.queueCount = 1;
    xr_queue_info.pQueuePriorities = &kXrQueuePriority;
    split_queues.push_back(xr_queue_info);
    VkPhysicalDeviceProtectedMemoryFeatures protected_features{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES};
    protected_features.protectedMemory = VK_TRUE;
    protected_features.pNext = const_cast<void*>(augmented.pNext);
    // A copy of today's final extension list (SDK + FSR), so `augmented` keeps pointing at valid storage.
    std::vector<const char*> split_extensions;
    if (augmented.enabledExtensionCount)
      split_extensions.assign(augmented.ppEnabledExtensionNames,
                              augmented.ppEnabledExtensionNames + augmented.enabledExtensionCount);
    if (queue_plan.ext_added) split_extensions.push_back(queue_plan.ext);
    VkDeviceCreateInfo split = augmented;
    split.pNext = &protected_features;
    split.queueCreateInfoCount = uint32_t(split_queues.size());
    split.pQueueCreateInfos = split_queues.data();
    split.enabledExtensionCount = uint32_t(split_extensions.size());
    split.ppEnabledExtensionNames = split_extensions.empty() ? nullptr : split_extensions.data();
    XrVulkanDeviceCreateInfoKHR split_create = create;
    split_create.vulkanCreateInfo = &split;
    VkResult split_vk = VK_ERROR_INITIALIZATION_FAILED;
    VkDevice split_device = VK_NULL_HANDLE;
    const XrResult split_r = x.CreateVulkanDevice(s.instance, &split_create, &split_device, &split_vk);
    queue_plan.split_xr = int(split_r);
    queue_plan.split_vk = int(split_vk);
    if (XR_SUCCEEDED(split_r) && split_vk == VK_SUCCESS && split_device) {
      // RDR1 VulkanBootstrap.cpp:146-165 gameQueueHandles: the game's queues are protected-capable, so only
      // vkGetDeviceQueue2 with the same flags returns them (VUID-vkGetDeviceQueue-flags-01841,
      // VUID-VkDeviceQueueInfo2-flags-06225). Resolved here, before the device is handed out, so a null handle
      // falls back to today's layout in this very launch (RDR1 only reports it, GameVulkanBridge.cpp:99, and
      // the SDK's fetch then fails the whole device).
      bool resolved = true;
      for (uint32_t i = 0; i < queue_plan.game_queues; ++i) {
        VkDeviceQueueInfo2 queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_INFO_2};
        queue_info.flags = VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT;
        queue_info.queueFamilyIndex = family;
        queue_info.queueIndex = i;
        s.split_get_queue2(split_device, &queue_info, &split_resolved[i]);
        resolved = resolved && split_resolved[i] != VK_NULL_HANDLE;
      }
      if (resolved) {
        *out = split_device;
        vk = VK_SUCCESS;
        split_created = true;
      } else {
        // Nothing uses the split device yet (no XR thread, no session, the SDK has not seen it).
        auto destroy = reinterpret_cast<PFN_vkDestroyDevice>(s.vk_gipa(instance, "vkDestroyDevice"));
        if (destroy) destroy(split_device, nullptr);
        for (VkQueue& q : split_resolved) q = VK_NULL_HANDLE;
        queue_plan.reason = destroy ? "GAME_QUEUE_RESOLVE_FAILED" : "GAME_QUEUE_RESOLVE_FAILED_DEVICE_LEAKED";
      }
    } else {
      queue_plan.reason = "SPLIT_CREATE_FAILED";
    }
    if (!split_created) {
      // RDR1 VulkanBootstrap.cpp:276-281: today's layout, which enables no extension of its own; the guard's
      // marker goes (no split device exists to verify). Expected for SPLIT_CREATE_FAILED:
      // VK_ERROR_NOT_PERMITTED_KHR (HIGH refused), VK_ERROR_FEATURE_NOT_PRESENT, VK_ERROR_INITIALIZATION_FAILED.
      queue_plan.ext = "";
      queue_plan.ext_added = false;
      if (queue_plan.marker_created) {
        const std::string marker = XrQueueMarkerPath();
        queue_plan.gate = std::remove(marker.c_str()) == 0 ? "UNDONE" : "UNDO_FAILED";
        queue_plan.marker_created = false;
      }
    }
  }
  XrResult r = XR_SUCCESS;
  if (!split_created) r = x.CreateVulkanDevice(s.instance, &create, out, &vk);
  if (split_created) {
    queue_plan.active = queue_plan.requested;
    queue_plan.game_flags = VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT;
  } else {
    queue_plan.game_queues = xr_index;  // today: the XR queue follows the game's queues in one create-info
  }
  if (DtOn()) [[unlikely]] DtNoteLayout(XrQueueLayoutName(queue_plan.active));  // prio=
  if (XR_FAILED(r)) {
    QLOG(ANDROID_LOG_ERROR, "xrCreateVulkanDeviceKHR failed: %d (vk %d)", r, int(vk));
    XrQueueLog(queue_plan, family, families, xr_index);
    NdAfUndoNonUniform(nonuniform);  // The SDK falls back to this very chain
    return false;
  }
  *result = vk;
  if (vk != VK_SUCCESS) {
    XrQueueLog(queue_plan, family, families, xr_index);
    s.fsr_texel = 0;
    return true;
  }
  if (split_created) {
    // GameVulkanBridge.cpp:92-101: the game handles resolved at the split create (all non-null); GameQueue hands
    // them to the SDK's queue fetch, whose plain vkGetDeviceQueue(family, 0) would now return the XR queue. The
    // XR queue: index 0 of its own flags-0 create-info.
    xr_index = 0;
    s.split_device = *out;
    s.split_family = family;
    s.split_game_count = queue_plan.game_queues;
    s.split_redirects.store(0, std::memory_order_relaxed);
    for (uint32_t i = 0; i < State::kSplitMaxGameQueues; ++i) s.split_game_queues[i] = split_resolved[i];
    s.split_active = true;
    if (queue_plan.marker_created) {
      s.split_verify_frames.store(0, std::memory_order_relaxed);
      s.split_verify_xr_frames.store(0, std::memory_order_relaxed);
      s.split_marker_armed.store(true, std::memory_order_release);
    }
  }
  XrQueueLog(queue_plan, family, families, xr_index);
  s.fsr_enabled = s.fsr_texel != 0;
  if (s.fsr_enabled) QLOG(ANDROID_LOG_INFO, "fragment shading rate on, %u px texel", s.fsr_texel);
  s.nd_nonuniform.store(nonuniform.enabled, std::memory_order_release);  // R7 v2 A-full S5
  s.physical = physical;
  s.device = *out;
  s.family = family;
  s.xr_queue_index = xr_index;
  if (!LoadDeviceFunctions()) {
    QLOG(ANDROID_LOG_ERROR, "device functions missing; XR presentation off");
    return true;
  }
  s.vk.GetDeviceQueue(s.device, family, xr_index, &s.xr_queue);
  QLOG(ANDROID_LOG_INFO, "Vulkan device created through OpenXR; XR queue family %u index %u",
       family, xr_index);
  // The launch properties of InitializeXr (mode 0 = today); the whole G3 state starts clean for this device
  // (nothing of a previous device's retire / failure / targets / calibration).
  G3ResetForDevice(G3L().mode, G3L().targets, G3L().format_list);
  s.stop.store(false);
  s.active.store(true, std::memory_order_release);
  s.thread = std::thread(ThreadMain);
  return true;
}

PFN_vkVoidFunction DeviceProc(const char* name) {
  State& s = S();
  return (s.device && s.vk.gdpa) ? s.vk.gdpa(s.device, name) : nullptr;
}

uint32_t GraphicsFamily() { return S().family; }

// The SDK's queue fetch (vulkan_device.cpp), the port of RDR1's vkGetDeviceQueue redirect
// (GameVulkanBridge.cpp:122-129, GameXr.cpp:888-893). False = forwarded (no split device, another device or
// family): the caller uses vkGetDeviceQueue. In the split family it never forwards: an index past the game's
// queues gets VK_NULL_HANDLE, because vkGetDeviceQueue(family, 0) there is the XR thread's queue.
bool GameQueue(VkDevice device, uint32_t family, uint32_t index, VkQueue* out) {
  State& s = S();
  if (!out || !s.split_active || device != s.split_device || family != s.split_family) return false;
  *out = index < s.split_game_count ? s.split_game_queues[index] : VK_NULL_HANDLE;
  s.split_redirects.fetch_add(1, std::memory_order_relaxed);
  return true;
}

// Per-role spins, the burner thread, the fps cap.
#include "m28_sens.inc"

void ThreadRole(const char* role) {
  struct Applied {
    int64_t next_read_ms = 0;
    int sw_nice = 1000;
    unsigned long sw_mask = 0;
    int nice = 1000;  // not applied yet
    unsigned long mask = 0;
    int8_t title = -1;  // This thread is the title's (-1 not known yet)
    M28RoleSpin spin;   // debug.gta4.spin_<role>_us
  };
  // One state per (thread, role). The game render thread plays two roles: "render" at the guest Present hook
  // (sub_82A467D8) and, synchronously inside it, "title" at the captured Present (SubmitTitleCommand). With one
  // state per thread the render call always took the 1 s read and the title call, microseconds later, always
  // found it not due: debug.gta4.sched_title and every title prop were never read.
  struct Slot {
    const char* role = nullptr;
    Applied state;
  };
  thread_local Slot slots[3];
  // debug.gta4.m29_stages: the title / recorder frame marks (xr_m29.inc).
  if (g_m29_stages.load(std::memory_order_relaxed)) [[unlikely]] M29RoleMark(role);
  M61NoteRole(role);  // The sched tids of GtaVkPlay / the retirer (bit 4; else one load)
  HitchNoteRole(role);  // HCH: the recorder thread marks itself (creations by thread)
  Applied* picked = nullptr;
  for (Slot& slot : slots)
    if (slot.role == role) {
      picked = &slot.state;
      break;
    }
  if (!picked) [[unlikely]] {
    for (Slot& slot : slots)
      if (!slot.role || std::strcmp(slot.role, role) == 0) {
        slot.role = role;
        picked = &slot.state;
        if (std::strcmp(role, "recorder") == 0) t_pp_recorder = true;  // PP L0 (xr_m61.inc M61Fence)
        break;
      }
    if (!picked) picked = &slots[2].state;  // (never: no thread plays more than three roles)
  }
  Applied& applied = *picked;
  // The title frame counter and this role's spin (all off by default). The title's own spin and fps cap run in
  // TitleAfterPresent, after SubmitTitleCommand released command_capture_mutex_.
  if (applied.title < 0) [[unlikely]] {
    applied.title = std::strcmp(role, "title") == 0 ? 1 : 0;
    if (applied.title) t_m28_title_spin = &applied.spin;
  }
  if (applied.title) M28TitleFrame();
  else if (applied.spin.us) [[unlikely]] M28RoleTick(applied.spin);
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  if (now < applied.next_read_ms) return;
  applied.next_read_ms = now + 1000;
  // RenderWorkerMain enters "worker" before it can reach
  // RecordNativeFrame. Classify by roles seen on this actual thread,
  // not by its transient thread name or a particular startup order.
  Applied* worker = nullptr;
  bool records = false;
  for (auto& slot : slots) {
    if (!slot.role) continue;
    if (std::strcmp(slot.role, "worker") == 0) worker = &slot.state;
    if (std::strcmp(slot.role, "recorder") == 0) records = true;
  }
  const bool dual = worker && records &&
      (std::strcmp(role,"worker") == 0 || std::strcmp(role,"recorder") == 0);
  if (worker && !worker->sw_mask) {
    cpu_set_t original;
    CPU_ZERO(&original);
    if (sched_getaffinity(0, sizeof(original), &original) == 0) {
      for (int i = 0; i < 32; ++i)
        if (CPU_ISSET(i, &original)) worker->sw_mask |= 1ul << i;
      if (CPU_COUNT(&original) != __builtin_popcountl(worker->sw_mask))
        worker->sw_mask = ~0ul;  // unknown layout, retain legacy handling
    }
  }
  if (const int thr_slot = quest_q3s_thr::SlotOfRole(role); thr_slot >= 0 && !dual)
    g_q3s_thr_tid[thr_slot].store(int(gettid()), std::memory_order_relaxed);
  M28RoleRead(applied.spin, role);
  if (applied.title) M28TitleRead();
  char name[PROP_NAME_MAX] = {};
  std::snprintf(name, sizeof(name), "debug.gta4.sched_%s", role);
  char text[PROP_VALUE_MAX] = {};
  Applied& policy = dual ? *worker : applied;
  if (dual && q3t::WorkerMask(unsigned(worker->sw_mask),true)) {
    // Both role polls share one applied policy. Honour explicit worker
    // and recorder requests, otherwise keep the original worker mask
    // during AUTO SW and switch back to the legacy mask on exit.
    if (__system_property_get("debug.gta4.sched_worker", text) <= 0 &&
        __system_property_get("debug.gta4.sched_recorder", text) <= 0) {
      const bool automatic = quest_sw_distance::percent.load(std::memory_order_relaxed) != 0;
      std::snprintf(text, sizeof(text), "-4:%x", q3t::WorkerMask(unsigned(worker->sw_mask), automatic));
    }
  } else if (__system_property_get(name, text) <= 0) {
    // Default policy when the prop is empty -- the recorder on the big cores (cpu2-5), the right-eye player
    // and the retirer on the little ones (cpu0-1); nice -4 as today. "-4:0" restores all cores.
    const char* fallback = nullptr;
    if (std::strcmp(role, "recorder") == 0) {
      // Recorder CPU spikes overlap both the update and the title.
      // Keep it just below those two in AUTO SW. A debug override
      // has already taken precedence, and leaving restores.
      fallback = quest_sw_distance::percent.load(std::memory_order_relaxed) ? "-7:3c" : "-4:3c";
    }
    else if (std::strcmp(role, "vkplay") == 0 || std::strcmp(role, "retirer") == 0) fallback = "-4:3";
    if (!fallback && applied.title) {
      // The same game thread runs the render and title roles. Give
      // either explicit override priority over this AUTO SW default.
      char other[PROP_VALUE_MAX] = {};
      if (__system_property_get("debug.gta4.sched_render", other) > 0) {
        applied.sw_nice = applied.nice = 1000;
        applied.mask = 0;
        return;
      }
      const bool automatic = quest_sw_distance::percent.load(std::memory_order_relaxed) != 0;
      if (automatic && applied.sw_nice == 1000) {
        cpu_set_t set;
        CPU_ZERO(&set);
        if (sched_getaffinity(0, sizeof(set), &set) != 0) return;
        unsigned long original = 0;
        for (int cpu = 0; cpu < 32; ++cpu)
          if (CPU_ISSET(cpu, &set)) original |= 1ul << cpu;
        if ((original & 0x3cul) == 0 || (original & ~0x3ful)) return;
        errno = 0;
        const int previous = getpriority(PRIO_PROCESS, 0);
        if (previous == -1 && errno) return;
        applied.sw_mask = original;
        applied.sw_nice = previous;
      }
      if (applied.sw_nice == 1000) return;
      std::snprintf(text, sizeof(text), "%d:%lx",
                    automatic ? std::min(-8, applied.sw_nice) : applied.sw_nice,
                    automatic ? applied.sw_mask & 0x3cul : applied.sw_mask);
      if (!automatic) applied.sw_nice = 1000;
    } else {
      if (!fallback) return;
      std::snprintf(text, sizeof(text), "%s", fallback);
    }
  } else if (std::strcmp(role, "vkplay") == 0 &&
             q3t::AutoPriority(q3t::ParseSched(text, int(std::strlen(text))),
                               quest_sw_distance::percent.load(std::memory_order_relaxed) != 0,
                               Q3sRealSchedOverride(name))) {
    // Match the AUTO SW recorder. The next poll outside AUTO SW
    // resolves the unmodified -4:3c profile again.
    std::snprintf(text, sizeof(text), "%s", "-7:3c");
  }
  char* end = nullptr;
  const long nice = std::strtol(text, &end, 10);
  unsigned long mask = 0;
  if (end && *end == ':') mask = std::strtoul(end + 1, nullptr, 16);
  const pid_t tid = gettid();
  if (end != text && nice != policy.nice && nice >= -20 && nice <= 19) {
    const int result = setpriority(PRIO_PROCESS, tid, int(nice));
    __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "sched %s tid %d nice %ld%s", dual ? "assembly" : role, int(tid),
                        nice, result == 0 ? "" : " FAILED");
    if (result == 0) policy.nice = int(nice);
  }
  if (mask != policy.mask) {
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int cpu = 0; cpu < 32; ++cpu)
      if (mask == 0 || (mask >> cpu) & 1) CPU_SET(cpu, &set);
    const int result = sched_setaffinity(tid, sizeof(set), &set);
    __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "sched %s tid %d cpus %lx%s", dual ? "assembly" : role, int(tid),
                        mask, result == 0 ? "" : " FAILED");
    if (result == 0) policy.mask = mask;
  }
  // debug.gta4.sched_others = "cpumask" (render role only): every other thread
  // of the process gets this affinity, so the render thread's CPU stays its own.
  if (std::strcmp(role, "render") == 0) {
    static unsigned long others_applied = 0;
    char others[PROP_VALUE_MAX] = {};
    const unsigned long others_mask =
        __system_property_get("debug.gta4.sched_others", others) > 0 ? std::strtoul(others, nullptr, 16)
                                                                      : 0;
    if (others_mask != 0 || others_applied != 0) {
      cpu_set_t set;
      CPU_ZERO(&set);
      for (int cpu = 0; cpu < 32; ++cpu)
        if (others_mask == 0 || (others_mask >> cpu) & 1) CPU_SET(cpu, &set);
      int count = 0;
      if (DIR* dir = opendir("/proc/self/task")) {
        while (dirent* entry = readdir(dir)) {
          const pid_t other = pid_t(std::atoi(entry->d_name));
          if (other <= 0 || other == tid) continue;
          if (sched_setaffinity(other, sizeof(set), &set) == 0) ++count;
        }
        closedir(dir);
      }
      if (others_mask != others_applied)
        __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "sched others cpus %lx: %d threads",
                            others_mask, count);
      others_applied = others_mask;
    }
  }
}

// quest_m29.h: the optional end mark of a stage's frame (one relaxed load when off).
void M29StageEnd(const char* role) {
  if (role && g_m29_stages.load(std::memory_order_relaxed)) [[unlikely]] M29RoleEnd(role);
  // The probe's dispatcher is the recorder itself, after its frame's hand-off (bit 512)
  if ((M61B() & quest_m61::kBitProbe) && role && std::strcmp(role, "recorder") == 0) [[unlikely]] M61ProbeTick();
}

// m28_sens.inc: the title's spin and fps cap, after its captured Present released command_capture_mutex_
// (SubmitTitleCommand's guard): no other submitting thread waits on them.
void TitleAfterPresent() {
  M61TitleScope m61_title_scope;  // Stages 1 / 2 + the title's blocked time (bits 1 / 4; else 2 loads)
  if (M28RoleSpin* spin = t_m28_title_spin; spin && spin->us) [[unlikely]] M28RoleTick(*spin);
  // While the pacer is live there is no fps_cap on top of it (3.2); pace_point 1 gates here.
  const uint32_t pace = g_pace_flags.load(std::memory_order_relaxed);
  if (pace & kPaceFlagLive) [[unlikely]] {
    static std::atomic<bool> cap_logged{false};
    if (g_m28_cap_fps && !cap_logged.exchange(true))
      QLOG(ANDROID_LOG_WARN, "pace: debug.gta4.fps_cap %u is not applied while the pacer is live", g_m28_cap_fps);
    if (pace & kPaceFlagPoint1) PaceGate(kPaceGateTitle, nullptr);
    return;
  }
  M28TitleCap();
}

bool EyeWindow(int eye, float out[4]) {
  // Props read once a second: debug.gta4.eye_window (0 off, default on) and
  // debug.gta4.eye_window_margin (degrees, default 4).
  static std::atomic<int64_t> next_read{0};
  static std::atomic<bool> enabled{true};
  static std::atomic<float> margin_deg{4.0f};
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  if (now >= next_read.load(std::memory_order_relaxed)) {
    next_read.store(now + 1000, std::memory_order_relaxed);
    char text[PROP_VALUE_MAX] = {};
    enabled.store(!(__system_property_get("debug.gta4.eye_window", text) > 0 && text[0] == '0'),
                  std::memory_order_relaxed);
    float m = float(menu::Setting("eye_margin", 4));  // VR menu
    if (__system_property_get("debug.gta4.eye_window_margin", text) > 0)
      m = std::strtof(text, nullptr);
    // Negative margins (down to -40) shrink the window: pixel-cost tests only.
    margin_deg.store(std::clamp(m, -40.0f, 30.0f), std::memory_order_relaxed);
  }
  if (!enabled.load(std::memory_order_relaxed) || eye < 0 || eye > 1) return false;
  // VR-HUD2 A: the RDR1 theater shows the whole image (pause menu / loading): whole frames.
  if (quest_theater::g_full_frames.load(std::memory_order_relaxed)) return false;
  HeadPose head;
  {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.head_mutex);
    head = s.head;
  }
  const float w = head.render_tan_w, h = head.render_tan_h;
  const float* f = head.eye_fov[eye];  // tangents: left (<0), right, up, down (<0)
  if (!(w > 0.0f) || !(h > 0.0f) || !(f[1] > f[0]) || !(f[2] > f[3])) return false;
  const float m = margin_deg.load(std::memory_order_relaxed) * 0.01745329f;
  const auto widen = [m](float t, float sign) { return std::tan(std::atan(t) + sign * m); };
  const float l = std::max(widen(f[0], -1.0f), -w), r = std::min(widen(f[1], 1.0f), w);
  const float u = std::min(widen(f[2], 1.0f), h), d = std::max(widen(f[3], -1.0f), -h);
  out[0] = (l + w) / (2.0f * w);
  out[2] = (r + w) / (2.0f * w);
  out[1] = (h - u) / (2.0f * h);
  out[3] = (h - d) / (2.0f * h);
  return out[2] > out[0] && out[3] > out[1];
}

int PauseFrameMode() { return quest_theater::g_pause_frame.load(std::memory_order_relaxed); }
bool FlatScreen() { return quest_theater::g_full_frames.load(std::memory_order_relaxed); }
bool FlatPicture() { return quest_theater::g_flat_picture.load(std::memory_order_relaxed); }

bool NonUniformSampledEnabled() {
  return S().nd_nonuniform.load(std::memory_order_acquire);
}

// VR menu PAIR DELIVERY: the host gate latched at device creation (debug.gta4.xr_hgate set, or the menu's EARLY PAIR +
// GATE with the prop empty; xr_hgate.inc HgReadLaunch). For the renderer's "a gate cuts the tape" guards.
bool HostGateLatched() { return HgOn(); }

bool FragmentShadingRate(uint32_t* texel_width, uint32_t* texel_height) {
  const State& s = S();
  if (!s.fsr_enabled) return false;
  if (texel_width) *texel_width = s.fsr_texel;
  if (texel_height) *texel_height = s.fsr_texel;
  return true;
}

void BeforeDestroyDevice(VkDevice device) {
  State& s = S();
  if (s.split_active && device == s.split_device) {
    // RDR1 GameVulkanBridge.cpp:130-133: the redirect ends with its device. An unverified marker stays (the
    // next launch then uses today's layout, PREV_SPLIT_UNVERIFIED).
    s.split_active = false;
    s.split_device = VK_NULL_HANDLE;
    s.split_game_count = 0;
    for (VkQueue& q : s.split_game_queues) q = VK_NULL_HANDLE;
    s.split_marker_armed.store(false, std::memory_order_release);
  }
  if (!s.device || device != s.device) return;
  s.active.store(false, std::memory_order_release);
  s.stop.store(true, std::memory_order_release);
  if (s.thread.joinable()) s.thread.join();
  PaceShutdown();  // Nothing live, the queue cap restored (nothing when debug.gta4.pace is off)
  // xr_hgate.inc: before the idle wait every reserved gate is signalled and the pump joined
  if (HgOn()) [[unlikely]] HgDisarm(device);
  std::lock_guard<std::mutex> lock(s.ring_mutex);
  s.vk.DeviceWaitIdle(s.device);
  DestroyRing();
  HudCleanDestroy();
  AppswShutdown();  // The recorder's small depth targets (after the idle; none unless P2 ran)
  // xr_dtrace_dev.inc; off: nothing: after the idle (the watchdog kept running through it), before XrTsResetDevice
  // drops the query PFNs: threads joined, the recorder query pool and the injection timeline destroyed.
  DtDeviceDestroyed();
  DlDeviceDestroyed();  // xr_dl.inc; never launched: nothing to destroy: xr1_tl, after the idle
  if (HgOn()) [[unlikely]] HgDeviceDestroyed(device);  // gate_tl / prog_tl / kick_tl, after the idle
  // G0 (empty when gta4_quest_xr_ts was never on): XR-1, the armed copy and the device-level PFNs /
  // properties of this VkDevice; a re-created device starts clean (XR-2 was reset by Presenter::Destroy on
  // the joined XR thread; Reset again in case it never ran).
  XrTs1().Reset();
  XrTs1Armed() = XrTsArmed{};
  XrTs2().Reset();
  g_xr_ts2_pending = -1;
  g_xr_ts2_next = 0;
  g_xr_ts_on.store(false, std::memory_order_relaxed);
  XrTsResetDevice();
  XrTs1Lat().Reset();
  G3DestroyDeviceObjects();  // G3 (nothing when debug.gta4.xr_g3 was never 1 / 2)
  s.device = VK_NULL_HANDLE;
}

bool BeginGuestCopy(VkImage guest, uint32_t width, uint32_t height, GuestCopy* out,
                    uint64_t publication, const N1GuestCopy* n1) {
  State& s = S();
  if (!Active() || !guest || !width || !height || !out) return false;
  // `guest` is the image the slot gets (E, or 885 on a control sample); pose_key (885) keys the pose tags, AppSW, XRW
  // and G3. Without n1 both are `guest` (today).
  const VkImage pose = n1 && n1->pose_key ? n1->pose_key : guest;
  // XRW (xr_win.inc): the publish windows, read before ring_mutex (EyeWindow takes head_mutex).
  XrwFractions xrw_windows;
  const bool xrw_on = XW().mode.load(std::memory_order_relaxed) != 0;
  if (xrw_on) [[unlikely]] xrw_windows = XrwReadWindows();
  // (G3: a unique_lock, released only around the first record of a G3 write, xr_g3.inc G3CachedWrite.)
  std::unique_lock<std::mutex> lock(s.ring_mutex);
  if (s.ring_failed) return false;
  if (!s.width) {
    if (!CreateRing(width, height)) {
      QLOG(ANDROID_LOG_ERROR, "guest ring creation failed; XR copies off");
      DestroyRing();
      s.ring_failed = true;
      return false;
    }
  }
  // This copy (or the P2 repeat of the copy that already read it) reads `guest` and its twin past
  // the stereo hooks: consumed for the dead skip, whatever the window paint does.
  quest_stereo::ConsumeOutput(guest);
  if (pose != guest) [[unlikely]] quest_stereo::ConsumeOutput(pose);  // 885 stays an output too
  UpdateFinishedWrites();
  FinishGuestCheck();  // A pending guest_check whose slot finished
  FinishPostCheck();   // A pending oracle sample whose fence signalled
  StepN1Check();       // N1 O-S0: the next chunk of a sample's compare (nothing while none)
  Device& d = s.vk;
  // M4: the right eye (twin of the guest output image) when stereo rendered it.
  uint32_t right_layer = 0;  // 1 when the right eye is layer 1 of `guest`
  const VkImage guest_right = quest_stereo::RightEye(guest, &right_layer);
  // R10-post P2 (gta4_quest_nd_post bit 2): a repaint of the publication the ring already holds is
  // not copied again (NdPostPlanCopy); the oracle item o2 checks such a skip.
  const uint32_t post_bits = PostBits();
  NdPostCopyKey key;
  key.guest = uint64_t(reinterpret_cast<uintptr_t>(guest));
  key.guest_right = uint64_t(reinterpret_cast<uintptr_t>(guest_right));
  key.right_layer = right_layer;
  key.width = width;
  key.height = height;
  key.publication = publication;
  key.ring_generation = s.ring_generation;
  const auto slot_view = [&](int index) {
    NdPostSlotView view;
    if (index >= 0 && index < kSlots) view = {int(s.slots[index].state), s.slots[index].serial};
    // G3 (4.3 step 6): a publication written into a target stays published (released, or replaced by a newer
    // frame): a repeat of it is not written again. (Never taken without G3: post_last.slot < kSlots.)
    if (index == kG3PostSlot && s.post_last.slot == kG3PostSlot) view = {kNdPostSlotReady, s.post_last.serial};
    return view;
  };
  const NdPostCopyReason copy_reason =
      NdPostPlanCopy(post_bits, key, s.post_last, slot_view(s.post_last.slot));
  ++s.post_copies[copy_reason];
  if (copy_reason == kNdPostCopyOff &&
      NdPostPlanCopy(kNdPostCopyOnce, key, s.post_last, slot_view(s.post_last.slot)) ==
          kNdPostCopyRepeat) {
    ++s.post_off_repeats;  // P2 off: a copy P2 would skip (the "XR post" line)
  }
  const uint32_t oracle_n = REXCVAR_GET(gta4_quest_nd_post_oracle);
  const uint32_t oracle_items = REXCVAR_GET(gta4_quest_nd_post_oracle_items);
  const uint32_t oracle_neg = std::min<uint32_t>(REXCVAR_GET(gta4_quest_nd_post_oracle_neg), 2u);
  // (G3: nor while a G3 oracle sample holds the check images; never without G3.)
  const bool oracle_idle =
      s.check_slot < 0 && !CheckObjectsHeld() && G().oracle.state.load(std::memory_order_acquire) == 0;
  if (copy_reason == kNdPostCopyRepeat) {
    // o2 (neg 0 / 1): the slot holding this publication against a fresh reference blit, in a submit
    // of its own (the caller submits `command` with the guest image's access ticket and `fence`).
    if (oracle_idle && oracle_neg != 2 && s.post_last.slot < kSlots &&
        NdPostOracleDue(oracle_n, oracle_items, kNdPostO2Repeat, s.post_oracle_counter[1]) &&
        EnsureGuestCheck() && EnsurePostFence() &&
        d.ResetFences(s.device, 1, &s.post_fence) == VK_SUCCESS) {
      uint32_t eyes = 1;
      const VkCommandBuffer command = RecordPostCheck(s.post_last.slot, guest, guest_right,
                                                      right_layer, width, height, oracle_neg, &eyes);
      if (command) {
        State::PostCheck& p = s.post;
        p = State::PostCheck{};
        p.pending = true;
        p.own_fence = true;
        p.read_slot = s.post_last.slot;
        p.item = 2;
        p.neg = oracle_neg;
        p.eyes = eyes;
        p.publication = publication;
        p.read_serial = s.post_last.serial;
        out->command = command;
        out->check = VK_NULL_HANDLE;
        out->fence = s.post_fence;
        out->slot = -1;
        out->post_check = true;
        return true;
      }
    }
    return false;
  }
  // G3 (debug.gta4.xr_g3 2 / 3 only): the write straight into an armed XR swapchain image. Any miss (gate,
  // epoch, no armed target) is the ring path below, exactly as today.
  // (N1: never for an E publication - G3TryWrite keys on the guest image; the producer refuses S0 under G3.)
  if (G3Writes() && !n1) {
    const bool other_hold = oracle_n != 0 || s.check_slot >= 0 || CheckObjectsHeld() || GuestCheckRequested();
    if (G3TryWrite(lock, guest, guest_right, right_layer, width, height, key, other_hold, out)) return true;
  }
  // A slot that is neither being written nor read, and not the newest ready one (R10-post: nor
  // pinned by a pending oracle sample).
  NdPostSlotView views[kSlots];
  for (int i = 0; i < kSlots; ++i) views[i] = slot_view(i);
  const int chosen = NdPostChooseSlot(views, kSlots, s.post.pending ? s.post.fence_slot : -1,
                                      s.post.pending ? s.post.read_slot : -1);
  if (chosen < 0) {
    s.copy_skips.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  Slot& slot = s.slots[chosen];
  if (slot.fence_pending) {
    d.ResetFences(s.device, 1, &slot.fence);
    slot.fence_pending = false;
  }
  slot.has_right = guest_right != VK_NULL_HANDLE;
  slot.n1_tag = n1 ? n1->tag : uint8_t(0);  // (the capture's class, xr_capture_N.txt)
  // debug.gta4.xr_appsw 2 only; else empty, one relaxed load: the frame's depth into the slot.
  const AppswCopyPlan depth_plan = AppswGuestCopyPlan(chosen, pose);  // (N1: keyed on 885)
  // XRW: the slot's publish windows + the XR-1 plan (nullptr = the whole blit; XRW off: always).
  XrwGuestWin xrw_win;
  const XrwGuestWin* xrw1 = nullptr;
  // (an O-S0 / control sample frame copies the whole slot, as the R10-post oracle does: its compare covers the whole
  // image, and a windowed copy keeps stale periphery outside the rect.)
  if (xrw_on) [[unlikely]]
    xrw1 = XrwGuestPlan(slot, xrw_windows, pose, width, height,
                        quest_n1::N1XrwFullCopy(oracle_n, n1 ? n1->sample : uint8_t(0)) ? 1u : 0u, &xrw_win);
  // debug.gta4.guest_prerec (see RecordGuestCopy). The slot is idle here: its pre-recorded buffers
  // may be reused, rebuilt or released.
  using Clock = std::chrono::steady_clock;
  const auto record_start = Clock::now();
  // (N0: with ceiling bit 1 the copy is recorded per copy - a pre-recorded buffer bakes the blits in.) (N1: ceiling
  // 8192 "xr1" too.)
  const int wanted = (g_nfg_bits.load(std::memory_order_relaxed) & kNfgXr1Bits) ? 0 : GuestPrerecMode();
  // kCopy of E (or an O-S0 sample's slot copy): n1_copy; a sample is recorded per copy (never pre-recorded).
  const bool n1_copy = n1 && n1->copy && width == s.width && height == s.height;
  const bool n1_sample = n1 && n1->sample != 0;
  if (n1_copy) g_n1_copies.fetch_add(1, std::memory_order_relaxed);
  if (wanted != s.guest_mode) {
    QLOG(ANDROID_LOG_WARN, "XR guest prerec: mode %d -> %d", s.guest_mode, wanted);
    s.guest_mode = wanted;
  }
  int mode = n1_sample ? 0 : wanted;
  // The clean picture under the panels: the frame's tag names the patch (quest_hud_clean.h). Not on a sample.
  HudCleanCopy clean;
  slot.hud_frame = {};
  if (slot.has_right && width == s.width && height == s.height && !n1_sample) {
    {
      std::lock_guard<std::mutex> pair_lock(s.pair_mutex);
      const uint64_t image = uint64_t(reinterpret_cast<uintptr_t>(pose));
      for (const auto& tag : s.tags)
        if (tag.image == image && tag.sequence) clean.frame = tag.pose.hud_clean;
    }
    if (clean.frame.mask && clean.frame.patch >= 0 && clean.frame.patch < quest_hud_clean::kPatches) {
      if (!slot.hud && !HC().no_slot.load(std::memory_order_relaxed) &&
          !HudCleanImage(&slot.hud, &slot.hud_memory, quest_hud_clean::kAtlasH)) {
        if (slot.hud) d.DestroyImage(s.device, slot.hud, nullptr);
        if (slot.hud_memory) d.FreeMemory(s.device, slot.hud_memory, nullptr);
        slot.hud = VK_NULL_HANDLE;
        slot.hud_memory = VK_NULL_HANDLE;
        HC().no_slot.store(true, std::memory_order_relaxed);
        QLOG(ANDROID_LOG_ERROR, "XR hud clean: no cut-out image; the covers from now on");
      }
      clean.patch = HC().patch[clean.frame.patch];
      clean.hud = slot.hud;
      if (clean.patch) {
        if (clean.hud) slot.hud_frame = clean.frame;
        mode = 0;  // (the patch changes from frame to frame: recorded per copy)
        HC().restored.fetch_add(1, std::memory_order_relaxed);
      } else {
        HC().lost.fetch_add(1, std::memory_order_relaxed);
      }
    }
  }
  VkCommandBuffer command = VK_NULL_HANDLE;
  uint32_t prerec_uses = 0;
  if (mode == 1) {
    command = PrerecordedGuestCopy(slot, guest, guest_right, right_layer, width, height,
                                   &prerec_uses, depth_plan, xrw1, n1_copy);
    if (command == VK_NULL_HANDLE) {
      ++s.guest_fallbacks;
      mode = 0;
      // after a sticky failure the slot's earlier set would otherwise stay allocated for the
      // life of the ring, naming images that may since have been destroyed.
      if (slot.prerec_pool) {
        ReleaseSlotPrerec(slot);
        ++s.guest_released;
      }
    }
  } else if (slot.prerec_pool && !(clean.frame.mask && clean.patch)) {
    ReleaseSlotPrerec(slot);  // mode 0: the old path with nothing else allocated (per slot)
    ++s.guest_released;
  }
  if (command == VK_NULL_HANDLE) {
    d.ResetCommandBuffer(slot.command, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    d.BeginCommandBuffer(slot.command, &begin);
    RecordGuestCopy(slot.command, guest, guest_right, right_layer, width, height, slot.image,
                    slot.right, nullptr, &depth_plan, xrw1, n1_copy, 0, clean.frame.mask && clean.patch ? &clean : nullptr);
    if (d.EndCommandBuffer(slot.command) != VK_SUCCESS) return false;
    command = slot.command;
  }
  s.guest_record_ms[mode] +=
      std::chrono::duration<double, std::milli>(Clock::now() - record_start).count();
  ++s.guest_copies[mode];
  // guest_check: the reference blit + readback, submitted right after `command`.
  VkCommandBuffer check = VK_NULL_HANDLE;
  if (G().oracle.state.load(std::memory_order_acquire) == 0 && GuestCheckRequested() && EnsureGuestCheck()) {
    check = RecordGuestCheck(chosen, guest, guest_right, right_layer, width, height, mode,
                             prerec_uses);
    if (xrw_on) [[unlikely]] XrwNoteGuestCheck(check != VK_NULL_HANDLE, slot);  // XRW: the verdict's rects
  }
  slot.state = kWriting;
  AppswGuestCopyCommit(chosen, depth_plan);  // The slot's record (nothing unless planned)
  slot.serial = s.next_serial++;
  slot.cm326_submit_ns = 0;
  slot.pose = HeadPose{};
  {
    std::lock_guard<std::mutex> pair_lock(s.pair_mutex);
    const uint64_t key = uint64_t(reinterpret_cast<uintptr_t>(pose));  // (N1: the tag of 885, not of E)
    for (const auto& tag : s.tags) {
      if (tag.image == key && tag.sequence) slot.pose = tag.pose;
    }
  }
  // O-S0: the sample's check, in the same submit after the
  // copy: the oracle blits 885 next to the slot's copy of E; a control copies the damaged E next to the slot's 885.
  if (n1_sample && check == VK_NULL_HANDLE) [[unlikely]] {
    uint32_t eyes = 1;
    uint32_t check_layer = 0;
    const VkImage check_right = quest_stereo::RightEye(n1->check_src, &check_layer);
    if (oracle_idle && n1->check_src && EnsureGuestCheck()) {
      check = RecordN1Check(chosen, n1->check_src, check_right, check_layer, width, height, n1->check_copy,
                            n1->check_shift, &eyes);
      if (check) {
        quest_stereo::ConsumeOutput(n1->check_src);
        State::PostCheck& p = s.post;
        p = State::PostCheck{};
        p.pending = true;
        p.own_fence = false;
        p.fence_slot = chosen;
        p.read_slot = chosen;
        p.item = kN1PostItem;
        p.eyes = eyes;
        p.publication = publication;
        p.read_serial = slot.serial;
        p.n1_sample = n1->sample;
      }
    }
    if (!check) g_n1_busy.fetch_add(1, std::memory_order_relaxed);
  }
  // R10-post oracle o1 (this copy's slot against a fresh reference blit, same submit, after the
  // copy) or, with neg 2, the stale control o3 (the PREVIOUS publication's slot against the
  // reference of this new one: differences required). Only when no guest_check took the objects.
  if (check == VK_NULL_HANDLE && oracle_idle &&
      NdPostOracleDue(oracle_n, oracle_items, kNdPostO1Copy, s.post_oracle_counter[0])) {
    int read_slot = chosen;
    uint32_t item = 1;
    if (oracle_neg == 2) {
      const NdPostSlotView last_view = slot_view(s.post_last.slot);
      // (post_last.slot == kG3PostSlot is a publication written into an XR target, no slot.)
      const bool stale_ok = s.post_last.valid && s.post_last.slot >= 0 && s.post_last.slot < kSlots &&
                            s.post_last.slot != chosen &&
                            s.post_last.key.publication != publication &&
                            last_view.state != kNdPostSlotFree &&
                            last_view.serial == s.post_last.serial;
      read_slot = stale_ok ? s.post_last.slot : -1;
      item = 3;
    }
    uint32_t eyes = 1;
    if (read_slot >= 0 && EnsureGuestCheck()) {
      check = RecordPostCheck(read_slot, guest, guest_right, right_layer, width, height,
                              oracle_neg, &eyes);
      if (check) {
        State::PostCheck& p = s.post;
        p = State::PostCheck{};
        p.pending = true;
        p.own_fence = false;
        p.fence_slot = chosen;
        p.read_slot = read_slot;
        p.item = item;
        p.neg = oracle_neg;
        p.eyes = eyes;
        p.publication = publication;
        p.read_serial = s.slots[read_slot].serial;
      }
    }
  }
  // P2: becomes the last copy when EndGuestCopy reports the submit.
  s.post_next.valid = true;
  s.post_next.key = key;
  s.post_next.slot = chosen;
  s.post_next.serial = slot.serial;
  out->command = command;
  out->check = check;
  out->fence = slot.fence;
  out->slot = chosen;
  out->post_check = false;
  DlArmCopy(slot, out);  // xr1_tl = serial while armed (Xr1Order Begin); else nothing set
  XrTsArmGuest(chosen);  // The one gta4_quest_xr_ts read (GuestCopyTimestamps hands them out)
  return true;
}

bool GuestCopyTimestamps(const GuestCopy& copy, VkCommandBuffer* begin, VkCommandBuffer* end) {
  if (begin) *begin = VK_NULL_HANDLE;
  if (end) *end = VK_NULL_HANDLE;
  // Presenter thread only (as BeginGuestCopy, which armed them under ring_mutex); XrTs1's buffers are
  // created once and never change while armed.
  if (copy.g3_target >= 0) {  // The pair of the write's (swapchain, image), armed by G3TryWrite
    G3& g = G();
    if (!begin || !end || g.ts_armed < 0) return false;
    XrTsPairs& pairs = XrTsG3();
    *begin = pairs.begin[size_t(g.ts_armed)];
    *end = pairs.end[size_t(g.ts_armed)];
    g.ts_handed = true;
    return true;
  }
  XrTsArmed& armed = XrTs1Armed();
  if (!begin || !end || copy.post_check || armed.slot < 0 || armed.slot != copy.slot) return false;
  XrTsPairs& pairs = XrTs1();
  *begin = pairs.begin[size_t(copy.slot)];
  *end = pairs.end[size_t(copy.slot)];
  armed.handed = true;
  return true;
}

uint64_t EndGuestCopy(const GuestCopy& copy, bool submitted) {
  State& s = S();
  // The startup-verified guard counts the game's frames here (paint thread, the frame already went to the game
  // queue); an R10-post sample is no frame. Mode 0: one relaxed load.
  if (submitted && !copy.post_check) XrQueueVerifyTick(true);
  if (copy.post_check) {  // R10-post o2: a sample in a submit of its own
    std::lock_guard<std::mutex> lock(s.ring_mutex);
    if (!submitted) {
      if (s.post.own_fence) s.post.pending = false;
      return 0;
    }
    s.post.ticket = ++s.copy_tickets;
    return s.post.ticket;
  }
  if (copy.g3_target >= 0) {  // A write into a target (xr_g3.inc)
    std::lock_guard<std::mutex> lock(s.ring_mutex);
    return G3EndWrite(copy, submitted);
  }
  if (copy.slot < 0 || copy.slot >= kSlots) return 0;
  std::lock_guard<std::mutex> lock(s.ring_mutex);
  Slot& slot = s.slots[copy.slot];
  XrTsGuestEnded(copy.slot, submitted);  // The pair is pending when it went with the copy
  // Xr1Order End of a signalled copy even after its session ended; the stamps while launched
  if (DlD().launched || slot.dl_signal) [[unlikely]] DlEndCopy(slot, copy.queue, submitted);
  uint64_t ticket = 0;
  if (submitted) {
    slot.fence_pending = true;
    slot.ticket = ticket = ++s.copy_tickets;
    slot.xr1_submit_ns = XrTsXr1Stamp();  // 0 unless gta4_quest_xr_ts is on
    const int64_t xr1_t =
        g_m29_stages.load(std::memory_order_relaxed) ? M29Stamp(slot.pose.serial, kM29TXr1) : 0;
    slot.cm326_submit_ns = xr1_t;
    if (DtOn()) [[unlikely]] DtXr1Submitted(slot, copy.slot, copy.queue, xr1_t);
    if (HgOn()) [[unlikely]] HgNoteXr1Queue(copy.queue);  // XR-1's VkQueue (queues same 1)
    s.copies.fetch_add(1, std::memory_order_relaxed);
    s.guest_submit_ms[copy.command != slot.command ? 1 : 0] += copy.submit_ms;  // 1: pre-recorded
    if (s.post_next.valid && s.post_next.slot == copy.slot) s.post_last = s.post_next;  // R10-post
    if (XW().mode.load(std::memory_order_relaxed)) [[unlikely]] XrwNoteSubmitted(slot);  // XRW: layout at rest
  } else {
    slot.state = kFree;
    slot.serial = 0;
    AppswGuestCopyDropped(copy.slot);  // Its record goes too (one relaxed load when off)
    if (s.check_slot == copy.slot) s.check_slot = -1;  // the check was not submitted either
    // R10-post: an o1 / o3 sample in this submit was not submitted either.
    if (s.post.pending && !s.post.own_fence && s.post.fence_slot == copy.slot) {
      s.post.pending = false;
    }
  }
  s.post_next = NdPostLastCopy{};
  return ticket;
}

uint64_t GuestCopyDoneTicket() { return S().copy_done_ticket.load(std::memory_order_acquire); }

bool SignalGuestCopy(const GuestCopy& copy, VkQueue queue) {
  if (copy.g3_semaphore == VK_NULL_HANDLE || queue == VK_NULL_HANDLE) return false;
  State& s = S();
  VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
  timeline.signalSemaphoreValueCount = 1;
  timeline.pSignalSemaphoreValues = &copy.g3_value;
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.pNext = &timeline;
  submit.signalSemaphoreCount = 1;
  submit.pSignalSemaphores = &copy.g3_semaphore;
  if (s.vk.QueueSubmit(queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS) return true;
  // the value from the host (after every earlier value was reached; bounded 1 s), so nothing ever waits for a
  // value nobody signals (retire, the cache epoch drop, the oracle thread).
  const bool host = G3HostSignal(copy.g3_value);
  QLOG(ANDROID_LOG_ERROR, "g3: timeline signal submit failed; host signal of %llu %s",
       (unsigned long long)copy.g3_value, host ? "ok" : "FAILED");
  return host;
}

void NotePostPaint(uint32_t reason) {
  ::cx546::Note(reason == kNdPostPaintXrOnly, reason == kNdPostPaintUiDrawers);
  if (reason >= kNdPostPaintReasonCount) return;
  State& s = S();
  std::lock_guard<std::mutex> lock(s.paint_mutex);
  ++s.post_paints[reason];
}

void ImageDestroyed(VkImage image) {
  if (!image) return;
  AppswImageDestroyed(image);  // A guest output's small depth target retires (one load when off)
  GuestWatch& w = W();
  if (w.watched_count.load(std::memory_order_acquire) == 0) return;
  std::lock_guard<std::mutex> lock(w.mutex);
  if (std::find(w.watched.begin(), w.watched.end(), image) == w.watched.end()) return;
  ++w.epoch;  // every slot's pre-recorded set is dropped before its next use
  ++w.hits;
  w.watched.clear();
  w.watched_count.store(0, std::memory_order_release);
}

void ImageDestroyWatchInstalled() { W().installed.store(true, std::memory_order_release); }

void NoteWindowPaint(double reset_begin_ms, double end_ms, double record_ms) {
  State& s = S();
  std::lock_guard<std::mutex> lock(s.paint_mutex);
  ++s.paints;
  s.paint_reset_begin_ms += reset_begin_ms;
  s.paint_end_ms += end_ms;
  s.paint_record_ms += record_ms;
  s.paint_record_max_ms = std::max(s.paint_record_max_ms, reset_begin_ms + end_ms + record_ms);
}

// N0 (see g_nfg_bits).
void NfgSetCeiling(uint32_t bits) { g_nfg_bits.store(bits, std::memory_order_relaxed); }
uint64_t NfgXr1Skipped() { return g_nfg_xr1_skipped.load(std::memory_order_relaxed); }
uint64_t NfgXr1OnlySkipped() { return g_nfg_xr1_only_skipped.load(std::memory_order_relaxed); }
// N1 S0 (see quest_xr.h).
uint32_t N1RingCheck(uint32_t width, uint32_t height) {
  if (G3Writes()) return 2;
  const uint32_t w = g_n1_ring_w.load(std::memory_order_relaxed), h = g_n1_ring_h.load(std::memory_order_relaxed);
  return w && w == width && h == height ? 0u : 1u;
}
void N1OracleTotals(uint64_t* words, uint32_t count) {
  if (!words) return;
  uint64_t w[quest_n1::kXwCount];
  {
    std::lock_guard<std::mutex> lock(g_n1_tally_mutex);
    std::memcpy(w, g_n1_tally, sizeof(w));
  }
  w[quest_n1::kXwCopies] = g_n1_copies.load(std::memory_order_relaxed);
  w[quest_n1::kXwBusy] = g_n1_busy.load(std::memory_order_relaxed);
  for (uint32_t i = 0; i < count; ++i) words[i] = i < quest_n1::kXwCount ? w[i] : 0u;
}

// PRECOMP S5 (quest_precomp.h): the renderer's side of the panel.
void PrecompPublish(int state, uint64_t done, uint64_t total, uint64_t eta_ms) {
  if (state != g_pc_state.load(std::memory_order_relaxed)) {
    g_pc_change_us.store(PcNowUs(), std::memory_order_relaxed);
    QLOG(ANDROID_LOG_WARN, "precomp publish: state=%d done=%llu total=%llu eta_ms=%llu", state,
         (unsigned long long)done, (unsigned long long)total, (unsigned long long)eta_ms);
  }
  if (state == quest_precomp::kHidden) g_pc_skip.store(false, std::memory_order_relaxed);
  g_pc_done.store(done, std::memory_order_relaxed);
  g_pc_total.store(total, std::memory_order_relaxed);
  g_pc_eta_ms.store(eta_ms, std::memory_order_relaxed);
  g_pc_state.store(state, std::memory_order_release);
  g_pc_gen.fetch_add(1, std::memory_order_acq_rel);
}
bool PrecompSkipRequested() { return g_pc_skip.load(std::memory_order_relaxed); }

}  // namespace quest_xr

#else  // !__ANDROID__

namespace quest_xr {
bool Active() { return false; }
bool CreateVulkanInstance(PFN_vkGetInstanceProcAddr, const VkInstanceCreateInfo&, VkInstance*,
                          VkResult*) {
  return false;
}
bool CreateVulkanDevice(VkInstance, VkPhysicalDevice, const VkDeviceCreateInfo&, uint32_t,
                        VkDevice*, VkResult*) {
  return false;
}
void BeforeDestroyDevice(VkDevice) {}
bool FragmentShadingRate(uint32_t*, uint32_t*) { return false; }
bool NonUniformSampledEnabled() { return false; }
bool HostGateLatched() { return false; }
bool EyeWindow(int, float*) { return false; }
int PauseFrameMode() { return 0; }
bool FlatScreen() { return false; }
bool FlatPicture() { return false; }
void ThreadRole(const char*) {}
void TitleAfterPresent() {}
void M29StageEnd(const char*) {}
PFN_vkVoidFunction DeviceProc(const char*) { return nullptr; }
uint32_t GraphicsFamily() { return 0; }
bool GameQueue(VkDevice, uint32_t, uint32_t, VkQueue*) { return false; }
bool BeginGuestCopy(VkImage, uint32_t, uint32_t, GuestCopy*, uint64_t, const N1GuestCopy*) { return false; }
bool GuestCopyTimestamps(const GuestCopy&, VkCommandBuffer* begin, VkCommandBuffer* end) {
  if (begin) *begin = VK_NULL_HANDLE;
  if (end) *end = VK_NULL_HANDLE;
  return false;
}
uint64_t EndGuestCopy(const GuestCopy&, bool) { return 0; }
uint64_t GuestCopyDoneTicket() { return 0; }
bool SignalGuestCopy(const GuestCopy&, VkQueue) { return false; }
bool HudCleanWanted(uint32_t, uint32_t) { return false; }
bool HudCleanBegin(uint32_t, uint32_t, HudCleanJob*) { return false; }
void HudCleanCommit(const HudCleanJob&) {}
void NotePostPaint(uint32_t) {}
void ImageDestroyed(VkImage) {}
void ImageDestroyWatchInstalled() {}
void NfgSetCeiling(uint32_t) {}
uint64_t NfgXr1Skipped() { return 0; }
uint64_t NfgXr1OnlySkipped() { return 0; }
uint32_t N1RingCheck(uint32_t, uint32_t) { return 1; }
void N1OracleTotals(uint64_t* words, uint32_t count) {
  for (uint32_t i = 0; words && i < count; ++i) words[i] = 0;
}
void NoteWindowPaint(double, double, double) {}
PadState ReadPad() { return {}; }
HeadPose ReadHeadPose() { return {}; }
void RequestRecenter() {}  // BODY-SCALE
int SessionState() { return 0; }
HeadPose PaceReadHeadPose(const void*) { return {}; }
void SetStickHeadRelative(bool, float) {}
void SetRightStickTurn(bool) {}
void SetCarPad(uint32_t) {}
void SetStickDeadZoneLift(float, float) {}
void Sticks(float out[4]) { out[0] = out[1] = out[2] = out[3] = 0.0f; }
void GetGripTrigger(int, float* grip, float* trigger) {
  if (grip) *grip = 0.0f;
  if (trigger) *trigger = 0.0f;
}
void SetDriveOverride(bool, float, uint32_t) {}
void SetSupportGrip(uint32_t) {}
void SetHolsterGrip(uint32_t) {}  // WPN P1
void SetGameFrontend(uint32_t) {}  // VR-MENU-NAV
uint32_t GameFrontendWord() { return 0; }
int64_t GameFrontendAgeMs() { return -1; }
void SetScopeWeapon(int, int) {}  // Vr-scope
void SetScopeGun(const ScopeGun&) {}
bool ReadScopeSight(ScopeSight*, int64_t) { return false; }
bool HandInjectPhase(char* out, int n) {
  if (out && n > 0) out[0] = 0;
  return false;
}
void Pulse(int, float, int) {}
void SetStereoIpd(float) {}
float StereoIpd() { return 0.0f; }
bool EyeCenter() { return false; }
int EyeCenterMode() { return 0; }
void CommitCamera(const float*, const float*, const HeadPose&) {}
void FrameCamera(const float*) {}
void FramePresented(uint64_t) {}
void TagGuestImage(uint64_t, uint64_t) {}
void TagFrameStereoIpd(uint64_t, float) {}
void TaaCameraWanted(bool) {}  // TAA camera
void WaterCameraWanted(bool) {}  // WATER REFL WARP
// TDG / WATER REFL TURN (quest_turn_diag.h)
void TdgCameraFrame(const TdgCamIn&) {}
void TdgAdd(uint32_t, uint64_t) {}
void TdgMax(uint32_t, uint64_t) {}
void TdgPresent() {}
bool TdgOn() { return false; }
// HCH (quest_hitch.h)
bool HitchOn() { return false; }
void HitchAdd(uint32_t, uint64_t) {}
void HitchMax(uint32_t, uint64_t) {}
void HitchWaitAdd(uint32_t, uint32_t, uint64_t) {}  // fixz F2
void HitchPipeCreate(uint64_t) {}
void HitchPipeKey(const char*, uint64_t, uint64_t, uint64_t) {}
bool HitchPipeKeysOn() { return false; }
void HitchPresent() {}
void HitchCamFrame(bool, bool) {}
void HitchNote(const char*) {}
void PrecompPublish(int, uint64_t, uint64_t, uint64_t) {}  // PRECOMP S5
bool PrecompSkipRequested() { return false; }
void HitchSceneTag(const quest_hitch::SceneTag&, const char*) {}  // CUTSWEEP
void HitchXrFrame(bool, bool, bool, bool) {}
void SweepPadPulse(uint16_t, uint32_t) {}
void WaterFrameSeen(bool) {}
bool WaterSeenRecently() { return true; }
int WaterWarpMode() { return 0; }
bool TaaFrameView(uint64_t, float*, float*, uint32_t* flags) {
  if (flags) *flags = 0;
  return false;
}
void FrameProjection(const float*) {}
bool AppswActorsWanted() { return false; }  // quest_appsw_actors.h
void FrameActors(const quest_actors::ActorSet&, const quest_actors::ScanStats&) {}
bool AppswRecOn() { return false; }
bool AppswRecTarget(uint64_t, AppswRecTargetInfo*) { return false; }
void TagGuestDepth(uint64_t, uint32_t, uint32_t, uint32_t, uint64_t) {}
int AppswWinMode() { return 0; }                        // APPSW_WIN
bool AppswRecWindow(uint64_t, int32_t*) { return false; }
void AppswRecGpu(uint64_t) {}
void DtRecFrameBegin(uint64_t) noexcept {}  // quest_dtrace.h
uint32_t DtRecToken() noexcept { return 0; }  // q3s A/B (quest_dtrace.h)
// quest_m61.h
void M61SetBits(uint32_t, uint32_t, uint32_t) noexcept {}
uint32_t M61BitsNow() noexcept { return 0; }
void M61GuestPresent(uint32_t) noexcept {}
void M61Stamp(uint32_t, uint32_t) noexcept {}
void M61RecStart(uint32_t) noexcept {}
uint32_t M61RecStamp(uint32_t) noexcept { return 0; }
void M61Fence(uint32_t, uint32_t) noexcept {}
void M61SetPrePass(void (*)(void*, uint32_t, uint32_t) noexcept, void*) noexcept {}
uint32_t M61RecEnd(uint8_t) noexcept { return 0; }
void M61GuestFramePoll(uint32_t) noexcept {}
void M61PlayFrame(const quest_m61::PlayAcc&) noexcept {}
void M61FcmdFrame(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) noexcept {}
void DtWrapDevice(VkDevice, PFN_vkEndCommandBuffer*, PFN_vkQueueSubmit*, PFN_vkCmdResetQueryPool,
                  PFN_vkCmdWriteTimestamp) {}
bool CensusOn() { return false; }  // P2 diagnostics (quest_census.h)
void CensusCameraFrame(uint32_t) {}
uint32_t FrameCameraTag() { return 0; }
bool CamCensusOn() { return false; }
void CamCensusFrame(const CamCensusFrameInfo&) {}
bool AppswDepth2On() { return false; }
bool AppswDepth822On() { return false; }  // quest_appsw.h
bool AppswDepth2Begin(uint64_t, uint32_t, AppswDepth2Targets*) { return false; }
void AppswDepth2Recorded(uint32_t, const AppswDepth2Meta&) {}
void AppswDepth2Done(uint32_t, uint64_t) {}
void SdcVisWant(bool) {}
void SdcVisTagFrame(uint32_t) {}
uint32_t SdcVisSeq() { return 0; }
bool SdcVisCopy(SdcVisFrame*) { return false; }
void SdcVisStats(uint32_t* published, uint32_t* unusable) {
  if (published) *published = 0;
  if (unusable) *unusable = 0;
}
void AppswDepth2Census(uint32_t, uint32_t, uint32_t, uint32_t) {}
void SetRumble(uint16_t, uint16_t) {}
}  // namespace quest_xr

#endif

// TAA (quest_head.h): the near-field hint of the VR camera hook, read by the renderer's TAA (both platforms; a
// relaxed atomic: one frame of lag is harmless).
#include <atomic>
namespace quest_xr {
namespace {
std::atomic<uint32_t> g_taa_near_dm{0};
std::atomic<bool> g_taa_on{false};  // (the VR menu's SHARPEN AUTO; quest_head.h SetTaaOn)
}  // namespace
void SetTaaNearDm(uint32_t decimetres) { g_taa_near_dm.store(decimetres, std::memory_order_relaxed); }
uint32_t TaaNearDm() { return g_taa_near_dm.load(std::memory_order_relaxed); }
void SetTaaOn(bool on) { g_taa_on.store(on, std::memory_order_relaxed); }
bool TaaOn() { return g_taa_on.load(std::memory_order_relaxed); }
}  // namespace quest_xr

// HIZ CENSUS (quest/hiz/hiz_shared.h): the renderer <-> title depth channel (both platforms).
#include "../hiz/hiz_xr.inc"

// OCCL 1224 (quest/occl/occl_shared.h): the occluder tiles' channel (both platforms).
#include "../occl/occl_xr.inc"
