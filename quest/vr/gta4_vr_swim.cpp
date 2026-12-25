// SWIM STROKES (the gesture swimming of San Andreas VR): arm strokes move Niko in the water. Algorithm: the San Andreas
// VR port, gta4_vr_swim_motion.h (verbatim) through gta4_vr_swim_logic.h.
//
// Guest side (TU8): the swimming task's physics step sub_823CAF78 (r3 = task, r4 = ped, f1 = dt, every physics substep)
// pulls the ped to right * (ped+224) + forward * (ped+228) (the animation's local velocity; still water: 0) with at most
// 30 m/s^2. That is why a push from outside does not swim: the first try was braked to 8 cm/s. So the glide IS that
// wish: for the player the two floats are replaced around the original call while a glide lives. The walking hooks
// (gta4_vr_loco.cpp H2) never run in water: sub_822F1288 returns at once for a ped that does not stand.
// The heading follows the gaze in gta4_vr_loco.cpp H1 (GlideSpeed), so the game's climb-out looks at the visible ledge.
//
// DIVING (gta4_vr_dive_logic.h; as in San Andreas VR the arms must move to stay up, else the player sinks): the task
// still has an underwater mode, state 5 (task+50), that nothing in GTA IV enters. While he is under water we hold it
// there and give it our velocity as its pitch (task+60) and forward speed. The ped's buoyancy (3.9 g when fully under)
// would throw him out: for the player it is scaled to his weight around sub_826811D0. Breath and its damage are the
// game's (sub_82435328); the eye rides on the ped and follows him down.
//
//   VR menu COMFORT & MOVEMENT > SWIM STROKES, DIVING (default ON); debug.gta4.vr_swim, debug.gta4.vr_dive 0|1 win.
//   logcat GTA4Swim: one line a second while swimming; GTA4Climb "dive": one a second under water.
//   debug.gta4.vr_climb_probe 1: GTA4Climb "probe water", the live guest fields once a second in the water.
#include "gta4_vr_swim.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <sys/system_properties.h>

#include <android/log.h>

#include "gta4_init.h"
#include "gta4_vr_climb.h"
#include "gta4_vr_dive_logic.h"
#include "gta4_vr_guest_call.h"
#include "gta4_vr_loco.h"
#include "gta4_vr_loco_logic.h"
#include "gta4_vr_player.h"
#include "gta4_vr_swim_logic.h"
#include "quest_head.h"
#include "quest_menu.h"

namespace {
using namespace gta4_quest_vr;
using namespace gta4_vr_guest;
constexpr uint32_t kSwimFlag = 0x00100000u;  // ped+624: IS_CHAR_SWIMMING's own test (sub_823C23C0)

std::atomic<float> g_glide_speed{0.0f};
std::atomic<int64_t> g_glide_ms{0};
std::atomic<uint32_t> g_dive_ped{0};  // the player while we hold him under water; 0 = nobody (all other peds: one compare)
std::atomic<int64_t> g_dive_ms{0};
std::atomic<float> g_ground{0.0f};
std::atomic<int64_t> g_ground_ms{0};

struct Switch {  // a menu row that a property overrides, re-read every 500 ms
  const char *prop, *key;
  std::atomic<int64_t> next{0};
  std::atomic<bool> value{true};
  bool On() {
    const int64_t now = NowMs();
    if (now >= next.load(std::memory_order_relaxed)) {
      next.store(now + 500, std::memory_order_relaxed);
      char text[PROP_VALUE_MAX] = {};
      value.store(__system_property_get(prop, text) > 0 ? text[0] != '0' : quest_xr::menu::Setting(key, 1) == 1,
                  std::memory_order_relaxed);
    }
    return value.load(std::memory_order_relaxed);
  }
};
Switch g_strokes{"debug.gta4.vr_swim", "swim_strokes"}, g_diving{"debug.gta4.vr_dive", "diving"};

}  // namespace

namespace gta4_vr_swim {
bool Enabled() { return g_strokes.On(); }
float GlideSpeed() {
  return NowMs() - g_glide_ms.load(std::memory_order_relaxed) < 200 ? g_glide_speed.load(std::memory_order_relaxed) : 0.0f;
}
bool Under() {
  return g_dive_ped.load(std::memory_order_relaxed) && NowMs() - g_dive_ms.load(std::memory_order_relaxed) < 200;
}
void WaterUpdate(PPCContext& ctx, uint8_t* base, uint32_t ped) {
  if (!g_diving.On()) return;
  const int64_t now = NowMs();
  static int64_t next = 0;
  const uint32_t m = Load(base, ped + 32);
  if (now < next || !Guest(m)) return;
  next = now + 100;
  float ground = 0.0f;
  if (GroundZ(ctx, base, LoadF(base, m + 48), LoadF(base, m + 52), LoadF(base, m + 56) + 0.5f, &ground)) {
    g_ground.store(ground, std::memory_order_relaxed);
    g_ground_ms.store(now, std::memory_order_relaxed);
  }
}
}  // namespace gta4_vr_swim

extern "C" void sub_823CAF78(PPCContext& ctx, uint8_t* base) {
  const uint32_t task = ctx.r3.u32, ped = ctx.r4.u32;
  const float dt = float(ctx.f1.f64);
  const uint32_t handle = g_player_ped.load(std::memory_order_relaxed);
  // cheats tick: the player swims and the row is on (switched off while he dives: bring him up first)
  if (!(g_swim_vr.load(std::memory_order_relaxed) || g_dive_ped.load(std::memory_order_relaxed)) || !ped || !handle || ped != PedPointer(base, handle)) {
    __imp__sub_823CAF78(ctx, base);
    return;
  }

  static gta4_vr_swim::Sampler sampler;
  static gta4_vr_swim::Glide glide;
  static gta4_vr_swim::Diver diver;
  static int64_t last_ms = 0, next_log = 0;
  static float log_impulse = 0.0f;
  static uint32_t log_steps = 0, log_pushes = 0;
  const int64_t now = NowMs();
  if (now - last_ms > 250) {  // out of the water / paused since the last step
    sampler.Reset();
    glide.Reset();
    if (LoadS16(base, task + 50) != 5) diver.Reset();  // paused under water: he is still down there
  }
  last_ms = now;

  gta4_vr_swim::GateIn in;
  float sticks[4], yaw = 0.0f;
  quest_xr::Sticks(sticks);
  in.enabled = gta4_vr_swim::Enabled();
  in.swimming = (Load(base, ped + 624) & kSwimFlag) != 0;
  in.first_person = g_first_person.load(std::memory_order_relaxed);
  in.control = g_player_control.load(std::memory_order_relaxed);
  in.menu = quest_xr::menu::Visible();
  in.ragdoll = Load(base, ped + 1800) == 6u;
  in.climbing = gta4_vr_loco::Climbing(base, ped);
  in.stick = gta4_vr_loco::StickMoving(sticks[0], sticks[1], gta4_vr_loco::SpeedParams{});
  in.head = gta4_vr_loco::HeadYaw(&yaw);
  in.holding = gta4_vr_climb::Holding();
  const uint32_t gate = gta4_vr_swim::Gate(in);

  float impulse = 0.0f;
  const quest_xr::HeadPose head = quest_xr::ReadHeadPose();
  if (head.valid && (gate & ~256u) == 0)  // the stick keeps the recogniser warm: strokes work the moment it is released
    impulse = sampler.Update(head.display_time, head.orientation, head.hand_position, head.hand_valid);
  else
    sampler.Reset();

  float body[3] = {};
  bool pushed = false;
  const uint32_t matrix = Load(base, ped + 32);

  const bool diving = g_diving.On(), was_under = diver.under;
  float level = 0.0f;
  bool level_ok = false;
  gta4_vr_swim::Vec at, dive_v;
  if ((diving || was_under) && Guest(matrix) && Velocity(ctx, base, ped, body)) {
    at = {LoadF(base, matrix + 48), LoadF(base, matrix + 52), LoadF(base, matrix + 56)};
    level_ok = WaterLevel(ctx, base, at.x, at.y, at.z, &level);
    gta4_vr_swim::DiveIn d;
    d.mode = gta4_vr_swim::ModeOf(gate, diving);
    d.dt = dt;
    const float flat = std::sqrt(std::max(0.0f, 1.0f - sampler.pitch_z * sampler.pitch_z));
    d.gaze = {std::cos(yaw) * flat, std::sin(yaw) * flat, sampler.pitch_z};
    d.impulse = impulse;
    d.support = sampler.support;
    d.hands = sampler.hands;
    if (in.stick) d.stick[0] = sticks[0], d.stick[1] = sticks[1];
    d.body = {body[0], body[1], body[2]};
    d.z = at.z;
    d.level = level;
    d.level_ok = level_ok;
    d.ground = g_ground.load(std::memory_order_relaxed);
    d.ground_ok = now - g_ground_ms.load(std::memory_order_relaxed) < 600;
    const gta4_vr_swim::Vec before = diver.v;
    if (diver.Step(d)) dive_v = diver.v;
    if (was_under && !diver.under && gate == 0) glide.on = true, glide.v = {before.x, before.y};  // the glide goes on on top
  }
  const bool under = diver.under;
  if (under) {
    Store16(base, task + 50, 5);
  } else if (was_under) {
    Store16(base, task + 50, 0);
    StoreF(base, task + 60, 0.0f);
    StoreF(base, task + 76, 0.0f);
  }
  g_dive_ped.store(under ? ped : 0u, std::memory_order_relaxed);
  g_dive_ms.store(now, std::memory_order_relaxed);

  uint32_t kept[2];  // the game's own wish, put back after the call (raw guest bytes)
  std::memcpy(&kept[0], base + ped + 224, 4);
  std::memcpy(&kept[1], base + ped + 228, 4);
  if (under) {
    glide.Reset();
    const gta4_vr_swim::Swim5 w = gta4_vr_swim::ToSwim5(
        dive_v, {LoadF(base, matrix), LoadF(base, matrix + 4), LoadF(base, matrix + 8)},
        {LoadF(base, matrix + 16), LoadF(base, matrix + 20), LoadF(base, matrix + 24)});
    StoreF(base, ped + 224, w.side);
    StoreF(base, ped + 228, w.fwd);
    StoreF(base, task + 60, w.pitch);
    StoreF(base, task + 76, 0.0f);
    pushed = true;
  } else if (gate != 0) {
    glide.Reset();
  } else if ((glide.on || impulse > 0.0f) && Guest(matrix)) {
    gta4_vr_swim::V2 local;
    const gta4_vr_swim::V2 right{LoadF(base, matrix), LoadF(base, matrix + 4)};
    const gta4_vr_swim::V2 front{LoadF(base, matrix + 16), LoadF(base, matrix + 20)};
    if (Velocity(ctx, base, ped, body) && glide.Step(impulse, {std::cos(yaw), std::sin(yaw)}, {body[0], body[1]}, dt) &&
        gta4_vr_swim::ToLocal(glide.v, right, front, &local)) {
      StoreF(base, ped + 224, local.x);
      StoreF(base, ped + 228, local.y);
      pushed = true;
    }
  }
  __imp__sub_823CAF78(ctx, base);
  if (pushed) {
    std::memcpy(base + ped + 224, &kept[0], 4);
    std::memcpy(base + ped + 228, &kept[1], 4);
  }
  g_glide_speed.store(under ? gta4_vr_swim::Len({dive_v.x, dive_v.y}) : glide.on ? gta4_vr_swim::Len(glide.v) : 0.0f, std::memory_order_relaxed);
  g_glide_ms.store(now, std::memory_order_relaxed);

  log_impulse += impulse;
  ++log_steps;
  log_pushes += pushed;
  if (now >= next_log) {
    next_log = now + 1000;
    const uint32_t m = Load(base, ped + 32);
    __android_log_print(ANDROID_LOG_WARN, "GTA4Swim",
                        "swim state %u gate %x impulse %.2f m/s glide %.2f (%.2f %.2f) body %.2f %.2f %.2f yaw %.2f steps %u/%u "
                        "p620 %08x p624 %08x pos %.2f %.2f %.2f",
                        unsigned(LoadS16(base, task + 50)), gate, log_impulse, gta4_vr_swim::Len(glide.v), glide.v.x, glide.v.y, body[0], body[1], body[2], yaw,
                        log_pushes, log_steps, Load(base, ped + 620), Load(base, ped + 624),
                        Guest(m) ? LoadF(base, m + 48) : 0.0f, Guest(m) ? LoadF(base, m + 52) : 0.0f,
                        Guest(m) ? LoadF(base, m + 56) : 0.0f);
    if (under)
      __android_log_print(ANDROID_LOG_WARN, "GTA4Climb",
                          "dive state %d depth %.2f (level %.2f%s z %.2f ground %.2f) ask %.2f %.2f %.2f body vz %.2f support %.2f "
                          "gaze z %.2f gate %x status %u buoyancy %.2f health %.0f",
                          LoadS16(base, task + 50), level - at.z, level, level_ok ? "" : "?", at.z,
                          g_ground.load(std::memory_order_relaxed), dive_v.x, dive_v.y, dive_v.z, body[2], sampler.support,
                          sampler.pitch_z, gate, Load(base, ped + 324), LoadF(base, ped + 292), LoadF(base, ped + 484));
    log_impulse = 0.0f;
    log_steps = log_pushes = 0;
  }
}

// Buoyancy (r3 = CBuoyancy at entity+292, r4 = entity, f1 = dt; every floating thing of the game). Only for the player under
// water: the constant that carries his weight, put back after the call.
extern "C" void sub_826811D0(PPCContext& ctx, uint8_t* base) {
  const uint32_t ped = g_dive_ped.load(std::memory_order_relaxed);
  const uint32_t buoyancy = ctx.r3.u32;
  if (!ped || ctx.r4.u32 != ped || buoyancy != ped + 292 || !gta4_vr_swim::Under()) {
    __imp__sub_826811D0(ctx, base);
    return;
  }
  // how much of him was under water in the last step: samples of 32 bytes, +20 = the submerged height
  float submerged = 0.0f;
  const uint32_t samples = Load(base, buoyancy + 4), count = Load(base, buoyancy + 8);
  if (Guest(samples) && count <= 16u)
    for (uint32_t i = 0; i < count; ++i) submerged += LoadF(base, samples + 32 * i + 20);
  const uint32_t kept = Load(base, buoyancy);
  StoreF(base, buoyancy, gta4_vr_swim::NeutralBuoyancy(LoadF(base, buoyancy), submerged > 0.05f ? submerged : 1.23f));
  __imp__sub_826811D0(ctx, base);
  Store(base, buoyancy, kept);
}

// The player's update in the water (r3 = task 268, r4 = ped; JUMP / ENTER at a ledge, a ladder, a boat).
extern "C" void sub_8243C668(PPCContext& ctx, uint8_t* base) {
  const uint32_t task = ctx.r3.u32, ped = ctx.r4.u32;
  gta4_vr_swim::WaterUpdate(ctx, base, ped);
  static int64_t probe = 0;
  if (gta4_vr_climb::Probe(&probe))
    __android_log_print(ANDROID_LOG_WARN, "GTA4Climb",
                        "probe water p288 %.2f p292 %.2f p312 %.2f %.2f %.2f status %u p560 %08x p572 %08x p620 %08x p624 %08x air %.1f "
                        "of %.1f s in water %.1f of %.1f s health %.0f",
                        LoadF(base, ped + 288), LoadF(base, ped + 292), LoadF(base, ped + 312), LoadF(base, ped + 316),
                        LoadF(base, ped + 320), Load(base, ped + 324), Load(base, ped + 560), Load(base, ped + 572),
                        Load(base, ped + 620), Load(base, ped + 624), LoadF(base, task + 96), LoadF(base, ped + 2684),
                        LoadF(base, task + 92), LoadF(base, ped + 2680), LoadF(base, ped + 484));
  const gta4_vr_climb::WaterPress press = gta4_vr_climb::WaterBefore(ctx, base, ped);
  __imp__sub_8243C668(ctx, base);
  gta4_vr_climb::WaterAfter(base, press);
}
