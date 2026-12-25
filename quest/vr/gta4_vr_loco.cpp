// RDR1-style on-foot locomotion.
//
// The ped's movement chain (TU8 gen): sub_822FB648(ped, .., r6 = substep index, f1 = dt) runs once per physics
// substep. At substep 0 it calls sub_822FAFA8 (16.cpp:40567): +2544 (heading) is turned toward +2548 (desired) by
// a sign-gated animation / move-blender step, then +2528 = the move blender's velocity from animation root motion.
// Tasks may overwrite +2528. Every substep sub_822F1288 calls the move blender's vtable+16 = sub_824138D0
// (27.cpp:17509; r3 = out dv, r4 = move blender, *(r4+36) = ped, f1 = dt): v = +2528 (+ ground velocity, + steep
// slope push), dv = v - velocity (ped vtable+232), dv.z = 0 unless mb+80 & 0x02000000, |dv| <= a*dt
// (a = [0x82AA3090] 30, [0x82AA3094] 100 if ped+624 & 0x80000, ... in the image).
//
//   H1  pre-hook sub_822FAFA8, the player only: with the gate open the body heading (BodyTurn: the camera hook's
//       720 / 270 deg/s rule, now with the latest sticks) goes through SET_CHAR_HEADING's worker sub_825BB0E8 (rebuilds
//       the entity matrix) and +2544 = +2548 = that heading, so the game's own step is zero (no turn-in-place /
//       start-turn arcs). After the original: a heading moved by the anim-rotation branch or the mb+80 & 0x800 step is
//       put back through sub_825BB0E8 again (the entity matrix follows), +2528.xy is turned back by the same angle (it
//       was built from the moved heading) and the anim branch's +240 is taken out of its accumulator 0x82D55340
//       (counted as "restores").
//       Closed by task states (climb 254/287, cover 1054, enter car 734, IS_PLAYER_TARGETTING_ANYTHING); ducking
//       still allows the standing body-follow, a head looking straight down still allows the moving turn / H2
//       (latched head yaw). The camera hook keeps its own heading code while H1 does not run (HeadingByH1).
//   H2  pre-hook sub_824138D0, the player's move blender only: with the gate open +2528.xy = v_vr (head-relative
//       stick, RDR1 speed curve, 0.045 s ramp seeded from the game's velocity, 0.40 s release). The original then
//       still adds the ground velocity, the slope push, native Z and its a*dt clamp. H3 (the clamp) is NOT changed:
//       the GTA4Loco line logs a and |dv| before / after the clamp so E1 can decide.
//
// Settings (props win over the VR menu; read every 500 ms from H1 and from the camera hook):
//   debug.gta4.vr_loco 0|1|2|3  0 (menu LOCOMOTION GAME) = today's behaviour: the hooks only call the
//                               originals (plus the read-only P0 log), the camera hook's heading code runs as before;
//                               1 = H1 heading only; 2 = H1 + H2 velocity (menu LOCOMOTION FREE, the menu default);
//                               3 = 2 with RDR1 VR's stick (menu FREE RDR1, VR parity C5: dead zone 0.15, walk / run
//                               bands, no ramp; gta4_vr_loco_logic.h Rdr1StickSpeed / Rdr1GaitSpeed; the run band holds
//                               pad A through gta4_vr_actions.cpp so the game runs)
//   debug.gta4.vr_loco_speed    percent (100; menu MOVE SPEED 80/100/120/150)
//   debug.gta4.vr_loco_release_ms  zero-target window after the stick goes neutral (400)
//   debug.gta4.vr_loco_sprint_ms   native |+2528| that means the game sprints (6.2; E5 measures it)
//   debug.gta4.vr_loco_log      1 (default) GTA4Loco "loco ..." line once a second from plain memory reads only |
//                               2 = also the velocity probe (calls the ped's vtable+232 getter every substep:
//                               P0 / E1 builds) | 0 off. At vr_loco 0 with log 0 or 1 the hooks write no guest
//                               memory and call no guest code besides the originals.
#include "gta4_vr_loco.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include <sys/system_properties.h>
#include <unistd.h>

#include <android/log.h>

#include "gta4_init.h"
#include "gta4_vr_loco_logic.h"
#include "gta4_vr_player.h"
#include "gta4_vr_swim.h"
#include "quest_head.h"
#include "quest_menu.h"
#include "quest_turn_diag.h"  // TDG
#include "xr_tdg_logic.h"

namespace {

using namespace gta4_vr_loco;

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
V3 LoadV3(const uint8_t* base, uint32_t address) {
  return {LoadF32(base, address), LoadF32(base, address + 4), LoadF32(base, address + 8)};
}
bool GuestPointer(uint32_t p) { return p >= 0x10000u && p < 0xF0000000u; }

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// Guest addresses (TU8).
constexpr uint32_t kAccel = 0x82AA3090;      // a (dv clamp), sub_824138D0
constexpr uint32_t kAccelFast = 0x82AA3094;  // a when ped+624 & 0x80000
constexpr uint32_t kSubsteps = 0x82AA4578;   // physics substeps per update (sub_822FB648 caller)
constexpr uint32_t kAnimRotationSum = 0x82D55340;  // sub_822FAFA8's anim-rotation accumulator (16.cpp:40903)
constexpr uint32_t kHeading = 2544, kDesired = 2548, kMoveVelocity = 2528, kMoveBlender = 2512;

// ctx = saved, but the FPSCR shadow keeps the callee's value: it mirrors the host FP control register, which the
// callee may have switched (flush mode); restoring the stale shadow would make later enable/disableFlushMode()
// calls skip the real switch.
void RestoreContext(PPCContext& ctx, const PPCContext& saved) {
  const uint32_t csr = ctx.fpscr.csr;
  ctx = saved;
  ctx.fpscr.csr = csr;
}

// ---- settings ------------------------------------------------------------------------------------------
std::atomic<int> g_mode{0}, g_speed{100}, g_release_ms{400}, g_log{1};
// VR bug 1: debug.gta4.vr_arm_knock (1 default = fixed; 0 = the old gate without the get-up bit). The same prop
// switches the skeleton hook's knock release (gta4_vr_arm_rdr.inc ReadArmRdrSettings).
std::atomic<bool> g_getup_gate{true};
std::atomic<float> g_sprint_ms{6.2f};
std::mutex g_body_cfg_mutex;  // The body yaw settings (camera + skeleton hooks read them)
gta4_vr_body::BodyYawConfig g_body_cfg;
bool Prop(const char* name, float* out) {
  char text[PROP_VALUE_MAX] = {};
  if (__system_property_get(name, text) <= 0) return false;
  *out = std::strtof(text, nullptr);
  return true;
}
void RefreshSettings() {
  static std::atomic<int64_t> next{0};
  const int64_t now = NowMs();
  if (now < next.load(std::memory_order_relaxed)) return;
  next.store(now + 500, std::memory_order_relaxed);
  float v = 0.0f;
  g_mode.store(std::clamp(Prop("debug.gta4.vr_loco", &v) ? int(v) : quest_xr::menu::Setting("loco", 2), 0, 3),
               std::memory_order_relaxed);
  g_speed.store(
      std::clamp(Prop("debug.gta4.vr_loco_speed", &v) ? int(v) : quest_xr::menu::Setting("move_speed", 100), 30, 300),
      std::memory_order_relaxed);
  g_release_ms.store(std::clamp(Prop("debug.gta4.vr_loco_release_ms", &v) ? int(v) : 400, 0, 5000),
                     std::memory_order_relaxed);
  g_sprint_ms.store(std::clamp(Prop("debug.gta4.vr_loco_sprint_ms", &v) ? v : 6.2f, 1.0f, 50.0f),
                    std::memory_order_relaxed);
  g_log.store(Prop("debug.gta4.vr_loco_log", &v) ? int(v) : 1, std::memory_order_relaxed);
  g_getup_gate.store(Prop("debug.gta4.vr_arm_knock", &v) ? int(v) != 0 : true, std::memory_order_relaxed);
  // LOCO-BACKWARD: the body yaw settings (RDR1 debug.rdrvr.vr.body.* ranges, gta4_vr_body_logic.h).
  const gta4_vr_body::BodyYawConfig body = gta4_vr_body::ReadBodyYawConfig(Prop);
  std::lock_guard<std::mutex> lock(g_body_cfg_mutex);
  g_body_cfg = body;
}

// ---- camera hook publication --------------------------------------------------------------------------
std::atomic<bool> g_view_on{false}, g_head_valid{false};
std::atomic<float> g_view_yaw{0.0f}, g_head_yaw{0.0f};
std::atomic<int64_t> g_view_ms{0};
HeadLatch g_head_latch;  // camera thread only (PublishView)
std::atomic<uint32_t> g_cam_frames{0};
std::atomic<int> g_cam_tid{0};

// ---- H1 -> H2 ------------------------------------------------------------------------------------------------
std::atomic<uint32_t> g_h1_ped{0};        // the player CPed H1 last saw (0: hooks idle)
std::atomic<uint32_t> g_h1_mask{kGateOff};  // H1 gate (0 = open)
std::atomic<uint32_t> g_h2_since_h1{0};   // H2 calls since the last player H1 (0 = right after it)
std::atomic<bool> g_h1_seen{false};
std::atomic<uint32_t> g_h1_calls{0}, g_h1_restores{0};
std::atomic<int> g_h1_tid{0};
std::atomic<float> g_h1_heading{0.0f};
std::atomic<int64_t> g_h1_ms{0};  // last player H1 call (HeadingByH1)

// sub_82159078 (task list query, r5 = 0) replicated: the list head at *(list), node {+4 id, +8 priority in bits
// 28-30, +12 next}; a lower-priority node after a priority >= 2 ends the search.
bool HasTask(const uint8_t* base, uint32_t list, int32_t id) {
  uint32_t node = LoadU32(base, list);
  uint32_t last = GuestPointer(node) ? (LoadU32(base, node + 8) >> 28) & 7u : 0u;
  for (int guard = 0; GuestPointer(node) && guard < 64; ++guard) {
    const uint32_t priority = (LoadU32(base, node + 8) >> 28) & 7u;
    if (last < priority && last >= 2) return false;
    last = priority;
    if (int32_t(LoadU32(base, node + 4)) == id) return true;
    node = LoadU32(base, node + 12);
  }
  return false;
}
// sub_822FAFA8 keeps the heading itself (16.cpp:40739-40798): ped+104 object with byte +14 and (mb+80 & 0x04000000 or
// mb+72 != -1), or task 241 / 254 / 210 in *(ped+540)+736. sub_825BB0E8 (the setter) ignores ped+56 == ped+1796.
bool NativeHold(const uint8_t* base, uint32_t ped, uint32_t mb) {
  const uint32_t object = LoadU32(base, ped + 104);
  if (GuestPointer(object) && base[object + 14] &&
      ((LoadU32(base, mb + 80) & 0x04000000u) || int32_t(LoadU32(base, mb + 72)) != -1))
    return true;
  const uint32_t tasks = LoadU32(base, ped + 540);
  if (GuestPointer(tasks)) {
    for (int32_t id : {241, 254, 210})
      if (HasTask(base, tasks + 736, id)) return true;
  }
  const uint32_t a56 = LoadU32(base, ped + 56);
  return a56 != 0 && a56 == LoadU32(base, ped + 1796);
}

// the TU8 natives' own tests, replicated read-only (no 20 Hz lag): IS_PED_CLIMBING (sub_825C1C18: task 254 or 287),
// IS_PED_IN_COVER (sub_825BE450: task 1054), IS_CHAR_GETTING_IN_TO_A_CAR (sub_825BF0C8: task 734; the native also
// wants the task's state >= 15, we close from the walk to the door on), IS_CHAR_DUCKING (sub_822F03C0: *(mb+60) in
// 53/54/55/57).
void TaskStates(const uint8_t* base, uint32_t ped, uint32_t mb, GateIn* in) {
  const uint32_t tasks = LoadU32(base, ped + 540);
  if (GuestPointer(tasks)) {
    in->climbing = HasTask(base, tasks + 736, 254) || HasTask(base, tasks + 736, 287);
    in->cover = HasTask(base, tasks + 736, 1054);
    in->entering_car = HasTask(base, tasks + 736, 734);
    in->leaving_car = HasTask(base, tasks + 736, 738);  // the get-out task (sub_825BC980's second test)
  }
  in->ducking = GuestPointer(mb) && IsDuckingState(int32_t(LoadU32(base, mb + 60)));
}

// The ped's velocity: its vtable+232 (r3 = out, r4 = ped), as sub_824138D0 reads it.
bool GameVelocity(PPCContext& ctx, uint8_t* base, uint32_t ped, V3* out) {
  const uint32_t vtable = LoadU32(base, ped);
  if (!GuestPointer(vtable)) return false;
  const uint32_t fn = LoadU32(base, vtable + 232);
  if (!GuestPointer(fn)) return false;
  const PPCContext saved = ctx;
  const uint32_t frame = (ctx.r1.u32 - 1024u) & ~15u;
  std::memset(base + frame, 0, 16);
  ctx.r1.u32 = frame - 256u;
  ctx.r3.u32 = frame;
  ctx.r4.u32 = ped;
  REX_CALL_INDIRECT_FUNC(fn);
  const uint32_t result = ctx.r3.u32;
  RestoreContext(ctx, saved);
  *out = LoadV3(base, GuestPointer(result) ? result : frame);
  return std::isfinite(out->x) && std::isfinite(out->y) && std::isfinite(out->z);
}

struct H1State {
  BodyTurnState turn;
  std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
};

// ---- P0 log accumulators (H2 thread) -------------------------------------------------------------------
struct LogStats {
  uint32_t h2 = 0, clamped = 0, max_index = 0, cam0 = 0, h10 = 0, restores0 = 0;
  float dv_pre = 0, dv_post = 0, dv_pre_max = 0, dv_post_max = 0;
  int64_t next = 0;
};

}  // namespace

namespace gta4_vr_loco {
int Mode() { return g_mode.load(std::memory_order_relaxed); }
void NoteCameraFrame() {
  RefreshSettings();
  g_cam_frames.fetch_add(1, std::memory_order_relaxed);
  g_cam_tid.store(gettid(), std::memory_order_relaxed);
}
bool HeadingByH1() { return Mode() != 0 && H1Live(NowMs(), g_h1_ms.load(std::memory_order_relaxed)); }
void PublishView(bool on, float view_yaw, float head_yaw, bool head_valid) {
  float yaw = view_yaw;
  const bool valid = on && g_head_latch.Update(head_valid, head_yaw, view_yaw, NowMs(), &yaw);
  if (!on) g_head_latch = {};
  g_view_yaw.store(view_yaw, std::memory_order_relaxed);
  g_head_yaw.store(yaw, std::memory_order_relaxed);
  g_head_valid.store(valid, std::memory_order_relaxed);
  g_view_ms.store(NowMs(), std::memory_order_relaxed);
  g_view_on.store(on, std::memory_order_release);
}
bool EnteringCar(const uint8_t* base, uint32_t ped) {
  if (!GuestPointer(ped)) return false;
  const uint32_t tasks = LoadU32(base, ped + 540);
  return GuestPointer(tasks) && HasTask(base, tasks + 736, 734);
}
bool HeadYaw(float* yaw) {
  *yaw = g_head_yaw.load(std::memory_order_relaxed);
  return g_view_on.load(std::memory_order_acquire) && g_head_valid.load(std::memory_order_relaxed) &&
         NowMs() - g_view_ms.load(std::memory_order_relaxed) < 250 && std::isfinite(*yaw);
}
bool Climbing(const uint8_t* base, uint32_t ped) {
  if (!GuestPointer(ped)) return false;
  const uint32_t tasks = LoadU32(base, ped + 540), mb = LoadU32(base, ped + kMoveBlender);
  if (GuestPointer(mb) && (LoadU32(base, mb + 80) & 0x02000000u)) return true;
  return GuestPointer(tasks) && (HasTask(base, tasks + 736, 254) || HasTask(base, tasks + 736, 287));
}
bool LeavingCar(const uint8_t* base, uint32_t ped) {
  if (!GuestPointer(ped)) return false;
  const uint32_t tasks = LoadU32(base, ped + 540);
  return GuestPointer(tasks) && HasTask(base, tasks + 736, 738);
}

bool GettingUp(const uint8_t* base, uint32_t ped) {
  if (!GuestPointer(ped)) return false;
  const uint32_t tasks = LoadU32(base, ped + 540);
  if (!GuestPointer(tasks)) return false;
  for (int32_t id : kGetUpTasks)
    if (HasTask(base, tasks + 736, id)) return true;
  return false;
}

gta4_vr_body::BodyYawConfig BodyYawSettings() {
  std::lock_guard<std::mutex> lock(g_body_cfg_mutex);
  return g_body_cfg;
}
uint32_t BodyYawGate(const uint8_t* base, uint32_t ped, bool first_person) {
  using namespace gta4_quest_vr;
  BodyGateIn in;
  in.yaw_on = BodyYawSettings().yaw;
  in.have_ped = GuestPointer(ped);
  in.first_person = first_person;
  in.swimming = g_player_swimming.load(std::memory_order_relaxed);
  in.player_control = g_player_control.load(std::memory_order_relaxed);
  in.menu_open = quest_xr::menu::Visible();
  in.targetting = g_player_targetting.load(std::memory_order_relaxed);
  if (in.have_ped) {
    in.in_vehicle = (LoadU32(base, ped + 572) & 0x20000000u) != 0;
    const uint32_t mb = LoadU32(base, ped + kMoveBlender);
    GateIn tasks;
    TaskStates(base, ped, mb, &tasks);  // cover 1054, climbing 254 / 287, enter 734 / leave 738, ducking (read-only)
    in.cover = tasks.cover;
    in.climbing = tasks.climbing;
    in.entering_car = tasks.entering_car;
    in.leaving_car = tasks.leaving_car;
    in.ducking = tasks.ducking;
    in.climb = GuestPointer(mb) && (LoadU32(base, mb + 80) & 0x02000000u);
    in.ragdoll = LoadU32(base, ped + 1800) == 6u;  // IS_PED_RAGDOLL (sub_825C72C8)
    in.getting_up = g_getup_gate.load(std::memory_order_relaxed) && GettingUp(base, ped);  // VR bug 1
    in.health = LoadF32(base, ped + 484);          // GET_CHAR_HEALTH (sub_825CDB50)
  }
  return GateBodyYaw(in);
}
namespace {
std::mutex g_head_mutex;
HeadSample g_head_sample;
}  // namespace
void PublishHead(bool valid, const float world_fwd[3], float pitch_deg, uint32_t gate) {
  HeadSample s;
  s.valid = valid && std::isfinite(world_fwd[0] + world_fwd[1] + world_fwd[2]);
  for (int i = 0; i < 3; ++i) s.fwd[i] = world_fwd[i];
  s.pitch_deg = pitch_deg;
  s.gate = gate;
  s.ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
             .count();
  std::lock_guard<std::mutex> lock(g_head_mutex);
  g_head_sample = s;
}
HeadSample ReadHead() {
  std::lock_guard<std::mutex> lock(g_head_mutex);
  return g_head_sample;
}
}  // namespace gta4_vr_loco

// H1: the ped's heading step + move-blender velocity (r3 = ped), substep 0 of every ped update.
extern "C" void sub_822FAFA8(PPCContext& ctx, uint8_t* base) {
  using namespace gta4_quest_vr;
  const uint32_t ped = ctx.r3.u32;
  const uint32_t handle = g_player_ped.load(std::memory_order_relaxed);
  if (!ped || !handle || ped != PedPointer(base, handle)) {
    __imp__sub_822FAFA8(ctx, base);
    return;
  }
  RefreshSettings();
  g_h1_ms.store(NowMs(), std::memory_order_relaxed);  // H1 runs for the player (HeadingByH1)
  const int mode = g_mode.load(std::memory_order_relaxed);
  if (mode == 0 && !g_log.load(std::memory_order_relaxed)) {
    g_h1_ped.store(0, std::memory_order_relaxed);  // H2 idle too
    __imp__sub_822FAFA8(ctx, base);
    return;
  }
  static H1State st;
  const auto now = std::chrono::steady_clock::now();
  const float dt = std::clamp(std::chrono::duration<float>(now - st.last).count(), 0.0f, 0.1f);
  st.last = now;
  const uint32_t mb = LoadU32(base, ped + kMoveBlender);
  GateIn in;
  in.mode = mode;
  in.camera_on = g_view_on.load(std::memory_order_acquire) &&
                 NowMs() - g_view_ms.load(std::memory_order_relaxed) < 250;
  in.first_person = g_first_person.load(std::memory_order_relaxed);
  // (g_on_foot is 20 Hz: CPed+572 & 0x20000000 = in a vehicle now, where sub_825BB0E8 would turn the vehicle.)
  // SWIM STROKES: in water too, while the stick is still: the body faces the gaze (the stick keeps the game's swimming)
  const bool swim = g_swim_vr.load(std::memory_order_relaxed);
  in.on_foot = FootOrSwimVr() && !(LoadU32(base, ped + 572) & 0x20000000u);
  in.player_control = g_player_control.load(std::memory_order_relaxed);
  in.head_valid = g_head_valid.load(std::memory_order_relaxed);
  if (mode != 0) {  // read-only probes; at vr_loco 0 the gate stays closed by kGateOff anyway
    in.menu_open = quest_xr::menu::Visible();
    in.native_hold = !GuestPointer(mb) || NativeHold(base, ped, mb);
    in.climb = GuestPointer(mb) && (LoadU32(base, mb + 80) & 0x02000000u);
    TaskStates(base, ped, mb, &in);
    in.targetting = g_player_targetting.load(std::memory_order_relaxed);
  }
  const uint32_t mask = GateH1(in);
  g_h1_mask.store(mask, std::memory_order_relaxed);
  g_h2_since_h1.store(0, std::memory_order_relaxed);
  g_h1_seen.store(true, std::memory_order_relaxed);
  g_h1_ped.store(ped, std::memory_order_relaxed);
  g_h1_calls.fetch_add(1, std::memory_order_relaxed);
  g_h1_tid.store(gettid(), std::memory_order_relaxed);
  // The body heading (the camera hook's rule, gta4_vr_camera.cpp:300-343, with the latest sticks).
  float sticks[4];
  quest_xr::Sticks(sticks);
  const float lx = sticks[0], ly = sticks[1];
  // one threshold with H2's drive / release and SpeedCurve (0.25; FREE RDR1: RDR1's 0.15)
  const bool moving = StickMoving(lx, ly, mode == 3 ? Rdr1MoveParams() : SpeedParams{});
  const bool glide = swim && !moving && gta4_vr_swim::GlideSpeed() > 0.3f;  // strokes: turn to the gaze like a walk
  if (!H1Allows(mask, moving || glide) || (swim && moving)) {
    st.turn = {};
    __imp__sub_822FAFA8(ctx, base);
    return;
  }
  const float head_yaw = g_head_yaw.load(std::memory_order_relaxed);
  const V2 dir = moving ? StickToWorld(head_yaw, lx, ly) : ViewFront(head_yaw);
  const BodyTurnOut turn =
      BodyTurn(st.turn, moving || glide, quest_xr::menu::Setting("body_turn", 1) == 1,
               quest_xr::menu::Setting("body_follow", 1) == 1, LoadF32(base, ped + kHeading), DirToPedHeading(dir), dt);
  // SET_CHAR_HEADING's worker: +2544, +2548 and the entity matrix (vtable+12); then the exact value (the setter
  // stores degrees * k), so the error is zero and the game's own step does nothing.
  auto set_heading = [&](float heading) {
    const PPCContext saved = ctx;
    ctx.r1.u32 = ((ctx.r1.u32 - 1024u) & ~15u) - 256u;
    ctx.r3.u32 = handle;
    ctx.f1.f64 = double(heading * (180.0f / kPi));
    const auto t0 = std::chrono::steady_clock::now();
    sub_825BB0E8(ctx, base);
    quest_xr::TdgAdd(quest_tdg::kHeadingSets, 1);  // TDG
    quest_xr::TdgAdd(quest_tdg::kHeadingUs, uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                                                       std::chrono::steady_clock::now() - t0).count()));
    RestoreContext(ctx, saved);
    StoreF32(base, ped + kHeading, heading);
    StoreF32(base, ped + kDesired, heading);
  };
  {  // TDG A/B arm debug.gta4.tdg_ab_hold_ped 1 (diagnosis only, default 0): while the right stick turns (the
     // camera hook's last turn < 100 ms ago) the body heading is not written: the ped and the game's follow camera
     // stay, only the view turns. Compare the tdg cls=stick line with and without.
    static int64_t next_ms = 0;
    static bool hold_ped = false;
    const int64_t now_ms = NowMs();
    if (now_ms >= next_ms) {
      next_ms = now_ms + 500;
      char text[PROP_VALUE_MAX] = {};
      hold_ped = __system_property_get("debug.gta4.tdg_ab_hold_ped", text) > 0 && std::atoi(text) == 1;
    }
    const int64_t turn_ns = g_stick_turn_ns.load(std::memory_order_relaxed);
    const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
    if (hold_ped && turn.write && turn_ns && now_ns - turn_ns < 100000000) {
      __imp__sub_822FAFA8(ctx, base);
      return;
    }
  }
  if (turn.write) {
    if (std::fabs(turn.diff) > 1e-4f) {
      set_heading(turn.heading);
    } else {
      StoreF32(base, ped + kHeading, turn.heading);
      StoreF32(base, ped + kDesired, turn.heading);
    }
    g_h1_heading.store(turn.heading, std::memory_order_relaxed);
  }
  const float r240 = LoadF32(base, ped + 240);
  __imp__sub_822FAFA8(ctx, base);
  if (!turn.write) return;
  const float after = LoadF32(base, ped + kHeading);
  const float moved = WrapPi(after - turn.heading);
  if (!(std::fabs(moved) > 1e-4f)) return;
  // The anim-rotation branch (+2544 = +2548 = +2544 + +240, accumulator 0x82D55340 += +240) or the mb+80 & 0x800
  // step moved it. Back through the setter (the entity matrix follows, design 4.2 H1: never +2544 raw); +2528 was
  // built from the moved heading's matrix (16.cpp:41106-41200): turn it back by the same angle.
  // (+240 as the branch read it: before or after the original, whichever matches the move exactly.)
  const float h2548 = LoadF32(base, ped + kDesired);
  for (const float r : {LoadF32(base, ped + 240), r240}) {
    if (AnimRotationRan(turn.heading, r, after, h2548)) {
      StoreF32(base, kAnimRotationSum, LoadF32(base, kAnimRotationSum) - r);
      break;
    }
  }
  set_heading(turn.heading);
  const V2 v = RotateXY({LoadF32(base, ped + kMoveVelocity), LoadF32(base, ped + kMoveVelocity + 4)}, -moved);
  StoreF32(base, ped + kMoveVelocity, v.x);
  StoreF32(base, ped + kMoveVelocity + 4, v.y);
  g_h1_restores.fetch_add(1, std::memory_order_relaxed);
}

// H2: the move blender's velocity change (r3 = out dv, r4 = move blender, f1 = substep dt), every substep.
extern "C" void sub_824138D0(PPCContext& ctx, uint8_t* base) {
  const uint32_t mb = ctx.r4.u32;
  const uint32_t ped = g_h1_ped.load(std::memory_order_relaxed);
  if (!ped || !GuestPointer(mb) || LoadU32(base, mb + 36) != ped) {
    __imp__sub_824138D0(ctx, base);
    return;
  }
  static ReleaseWindow release;
  static VelocityRamp ramp;
  static bool sprint = false;
  static LogStats ls;
  static V3 native0, last_vr, last_vel, last_post;
  static int last_run = 0;
  static float last_curve = 0.0f, last_target = 0.0f, last_mag = 0.0f;  // C5 FREE RDR1 (GTA4Loco line)
  const int mode = g_mode.load(std::memory_order_relaxed);
  const int log_level = g_log.load(std::memory_order_relaxed);
  const bool log = log_level != 0;
  const bool probe = log_level >= 2;  // the velocity getter: only on request (P0 / E1), never by default
  const uint32_t out = ctx.r3.u32;
  const float dt = std::clamp(float(ctx.f1.f64), 0.0f, 0.1f);
  const uint32_t index = g_h2_since_h1.fetch_add(1, std::memory_order_relaxed);
  const uint32_t substeps = LoadU32(base, kSubsteps);
  const V3 pre = LoadV3(base, ped + kMoveVelocity);
  if (index == 0) {
    native0 = pre;
    sprint = SprintLatch(sprint, std::sqrt(pre.x * pre.x + pre.y * pre.y), g_sprint_ms.load(std::memory_order_relaxed));
  }
  const uint32_t mb80 = LoadU32(base, mb + 80);
  const uint32_t ground = LoadU32(base, ped + 2560);
  const bool ground_vehicle = GuestPointer(ground) && IsVehicleEntity(LoadU32(base, ground + 40));
  const bool fresh = H1Fresh(g_h1_seen.load(std::memory_order_relaxed), index, substeps);
  const uint32_t mask = GateH2FromH1(g_h1_mask.load(std::memory_order_relaxed), mode, (mb80 & 0x02000000u) != 0,
                                     ground_vehicle, fresh);
  V3 vel{};
  bool have_vel = false;
  int run = 0;
  if (mask == 0) {
    float sticks[4];
    quest_xr::Sticks(sticks);
    const float lx = sticks[0], ly = sticks[1];
    const float magnitude = std::sqrt(lx * lx + ly * ly);
    last_mag = magnitude;
    last_curve = last_target = 0.0f;
    const SpeedParams sp = mode == 3 ? Rdr1MoveParams() : SpeedParams{};
    const Drive drive = release.Update(!StickMoving(lx, ly, sp), dt,
                                       float(g_release_ms.load(std::memory_order_relaxed)) * 0.001f);
    if (drive == Drive::kTransparent) {
      ramp.Reset();
    } else {
      if (!ramp.seeded) {
        have_vel = GameVelocity(ctx, base, ped, &vel);
        ramp.Seed(have_vel ? V2{vel.x, vel.y} : V2{pre.x, pre.y});
      }
      V2 target{};
      if (drive == Drive::kDrive) {
        const V2 d = StickToWorld(g_head_yaw.load(std::memory_order_relaxed), lx, ly);
        const float l = Len(d);
        const float scale = float(g_speed.load(std::memory_order_relaxed)) * 0.01f;
        const float native = std::sqrt(native0.x * native0.x + native0.y * native0.y);
        float speed;
        if (mode == 3) {
          // C5 FREE RDR1: RDR1's stick curve (walk / run bands, the game's sprint = 5.5), kept under the game's walk while
          // its animation walks and never below its own speed once it runs / sprints (Rdr1GaitSpeed).
          last_curve = Rdr1StickSpeed(magnitude, sprint) * scale;
          speed = Rdr1GaitSpeed(last_curve, native, Gta4Gait().walk_max * scale);
        } else {
          // Gait match (E5): walk from the stick, run / sprint from the game's own +2528 (feet never slide).
          const SpeedParams gait = Gta4Gait();
          speed = GaitSpeed(SpeedCurve(magnitude, false, scale, gait), native, gait);
          last_curve = speed;
        }
        last_target = speed;
        if (l > 1e-6f) target = {d.x / l * speed, d.y / l * speed};
      }
      const V2 v = ramp.Update(target, dt, RampTau(mode));
      StoreF32(base, ped + kMoveVelocity, v.x);
      StoreF32(base, ped + kMoveVelocity + 4, v.y);
      last_vr = {v.x, v.y, pre.z};
      run = drive == Drive::kDrive ? 1 : 2;
    }
  } else {
    release.Reset();
    ramp.Reset();
    last_mag = last_curve = last_target = 0.0f;
  }
  if (probe && !have_vel) have_vel = GameVelocity(ctx, base, ped, &vel);
  __imp__sub_824138D0(ctx, base);
  if (!log) return;
  // P0 GTA4Loco (E1-E5): |dv| before the clamp is estimated from +2528 (as used) - velocity (ground velocity and
  // slope push left out); after it is the original's output.
  const V3 used = LoadV3(base, ped + kMoveVelocity);
  const bool keep_z = (mb80 & 0x02000000u) != 0;
  if (have_vel) {
    const float px = used.x - vel.x, py = used.y - vel.y, pz = keep_z ? used.z - vel.z : 0.0f;
    ls.dv_pre = std::sqrt(px * px + py * py + pz * pz);
    last_vel = vel;
  }
  const V3 post = GuestPointer(out) ? LoadV3(base, out) : V3{};
  ls.dv_post = std::sqrt(post.x * post.x + post.y * post.y + post.z * post.z);
  last_post = post;
  ls.dv_pre_max = std::max(ls.dv_pre_max, ls.dv_pre);
  ls.dv_post_max = std::max(ls.dv_post_max, ls.dv_post);
  if (have_vel && ls.dv_post < ls.dv_pre - 1e-3f) ++ls.clamped;
  ++ls.h2;
  ls.max_index = std::max(ls.max_index, index);
  last_run = run;
  const int64_t now = NowMs();
  if (now < ls.next) return;
  ls.next = now + 1000;
  const uint32_t cam = g_cam_frames.load(std::memory_order_relaxed);
  const uint32_t h1 = g_h1_calls.load(std::memory_order_relaxed);
  const uint32_t restores = g_h1_restores.load(std::memory_order_relaxed);
  const V3 ext = LoadV3(base, ped + 224);
  const V3 n = LoadV3(base, ped + 2640);
  __android_log_print(
      ANDROID_LOG_WARN, "GTA4Loco",
      "loco gate=%x/%x mode=%d run=%d ext224=(%.2f %.2f %.2f) r240=%.4f d2528_pre=(%.2f %.2f %.2f) "
      "d2528_vr=(%.2f %.2f) vel=(%.2f %.2f %.2f) |dv|pre/post=%.3f/%.3f max %.3f/%.3f clamped %u/%u dv=(%.3f %.3f "
      "%.3f) a=%.1f/%.1f(3090/3094) dt=%.4f mb112=%.2f mb76=%.3f mb48=%.3f mb80=%08x p620=%08x p624=%08x "
      "n2640=(%.2f %.2f %.2f) ground=%08x type %u substeps=%u/%u h1/s=%u h2/s=%u cam/s=%u restores=%u sprint=%d "
      "|native|=%.2f heading=%.3f/%.3f thr h1=%d h2=%d cam=%d | c5 mag=%.2f curve=%.2f target=%.2f |vr|=%.2f",
      g_h1_mask.load(std::memory_order_relaxed), mask, mode, last_run, ext.x, ext.y, ext.z, LoadF32(base, ped + 240),
      native0.x, native0.y, native0.z, last_vr.x, last_vr.y, last_vel.x, last_vel.y, last_vel.z, ls.dv_pre,
      ls.dv_post, ls.dv_pre_max, ls.dv_post_max, ls.clamped, ls.h2, last_post.x, last_post.y, last_post.z,
      LoadF32(base, kAccel), LoadF32(base, kAccelFast), dt, LoadF32(base, mb + 112), LoadF32(base, mb + 76),
      LoadF32(base, mb + 48), mb80, LoadU32(base, ped + 620), LoadU32(base, ped + 624), n.x, n.y, n.z, ground,
      GuestPointer(ground) ? EntityType(LoadU32(base, ground + 40)) : 0u, ls.max_index + 1, substeps, h1 - ls.h10,
      ls.h2, cam - ls.cam0, restores - ls.restores0, int(sprint), std::sqrt(native0.x * native0.x + native0.y * native0.y),
      LoadF32(base, ped + kHeading), LoadF32(base, ped + kDesired), g_h1_tid.load(std::memory_order_relaxed),
      int(gettid()), g_cam_tid.load(std::memory_order_relaxed), last_mag, last_curve, last_target,
      std::sqrt(last_vr.x * last_vr.x + last_vr.y * last_vr.y));
  ls.h10 = h1;
  ls.cam0 = cam;
  ls.restores0 = restores;
  ls.h2 = ls.clamped = ls.max_index = 0;
  ls.dv_pre_max = ls.dv_post_max = 0.0f;
}
