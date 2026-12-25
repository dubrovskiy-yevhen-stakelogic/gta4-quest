// TRAFFIC DIRECTOR (pure logic gta4_traffic_logic.h): the guest side.
//
// The game's vehicle population (TU8 0.0.8.5), as read from the generated code:
//   sub_823ABAB8  CVehiclePopulation::Process: sub_823F4908 (centre = player position, velocity), range =
//                 [0x82A931B4] x [0x82AA1830] x mode factor, then sub_823AA160 (removal pass over 1/6 of the pool ->
//                 sub_823A8468 per vehicle), sub_823AB5C8 (nodes entering the range ahead), sub_823AA718 (3 x
//                 sub_823A8F70 = one random car attempt each).
//   sub_823A6AD0  how many cars may still be spawned = min(pool cap [0x82AA1878] - parked - total,
//                 int(popcycle MaxCars x factors x density [0x82AA1888] x ...) - total, script limit).
//   sub_823A6570 spawn-point search: up to 40 random links of the ring list; a link passes when ((link - centre). dir >
//                 cos) == use_dir (f2 f3 = dir, f4 = cos, r8 = use_dir), then sub_823A6418 (on screen: only at the far
//                 ring; off screen: within [0x82AA1870] x range).
//   sub_823A8468  (vehicle, centre, range, flag): the game's own "remove this car if it may go" (age, CanBeDeleted,
//                 distance against the on / off screen keep distance x range, then sub_823A4818 = delete).
//   sub_823A4870  (vehicle, 0 add / 1 remove): the per-type counters 0x82FC4E28.. (CVehicle+4264: 1 random, 2 mission,
//                 3 parked, 4 other).
//
// Hooks (plain pre / post wrappers reading arguments and memory only; no sync_registers needed):
//   sub_823AA160 pre   the director tick (every 250 ms): census of the vehicle pool, targets, one retire
//   sub_823AA718 pre   the player's velocity for the next tick
//   sub_823A6AD0 post  the allowance
//   sub_823A6570 pre   the steering
//   sub_823A4870 pre   spawn / removal counters for the log
//
// Switch: cvar gta4_quest_traffic_director (bits: 1 budget, 2 steer, 4 retire; VR menu PERFORMANCE > TRAFFIC DIRECTOR
// writes 7 / 0, TRAFFIC MINIMUM writes gta4_quest_traffic_floor); debug.gta4.traffic N wins. debug.gta4.traffic_cfg
// "floor=6,share=0.7,..." (gta4_traffic_logic.h ParseParams) wins over the floor cvar. Log tag GTA4Traffic: one "td" line
// every 5 s while the director runs (debug.gta4.traffic_log 2: every second; 0: none; 1 with the director off: the
// census alone, as a probe) and the tunables once. With mode 0 and no log the hooks cost a relaxed load each and nothing
// is read.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <android/log.h>
#include <sys/system_properties.h>

#include <rex/cvar.h>

#include "gta4_init.h"
#include "traffic/gta4_traffic_director.h"
#include "traffic/gta4_traffic_logic.h"

REXCVAR_DEFINE_UINT32(gta4_quest_traffic_director, 0, "GTA IV/Population",
                      "Quest traffic director bits: 1 floor + budget, 2 steer spawns into the player's field, "
                      "4 early return of unseen cars (0 = the game's own population)")
    .range(0, 7);
REXCVAR_DEFINE_UINT32(gta4_quest_traffic_floor, 6, "GTA IV/Population",
                      "Quest traffic director: ambient cars kept alive around the player (VR menu TRAFFIC MINIMUM)")
    .range(0, 40);

namespace {

namespace T = gta4_traffic;

#define TLOG(...) __android_log_print(ANDROID_LOG_INFO, "GTA4Traffic", __VA_ARGS__)

constexpr uint32_t kVehPool = 0x82FB0700u;         // *(pool): +0 storage, +4 flag bytes (0x80 free), +8 count, +12 size
constexpr uint32_t kDensity = 0x82AA1888u;         // random car density (script x user scale)
constexpr uint32_t kPoolCap = 0x82AA1878u;         // int
constexpr uint32_t kCntRandom = 0x82FC4E28u;
constexpr uint32_t kCntMission = 0x82FC4E2Cu;
constexpr uint32_t kCntParked = 0x82FC4E30u;
constexpr uint32_t kCntA = 0x82FC4E3Cu;            // the two other kinds sub_823A6AD0 adds to the total
constexpr uint32_t kCntB = 0x82FC4E40u;
constexpr uint32_t kCamera = 0x82A94760u;          // *(0x82A94754 + 12): the camera sub_823F4908 reads; +32 = forward
constexpr uint32_t kOnScreenKeep = 0x82AA1868u;    // float: on-screen keep distance (x range)
constexpr uint32_t kCreateDist = 0x82AA183Cu;      // float: creation distance (x range)
constexpr uint32_t kVehCreatedBy = 4264;

uint32_t L32(const uint8_t* base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, base + a, 4);
  return __builtin_bswap32(v);
}
void S32(uint8_t* base, uint32_t a, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + a, &v, 4);
}
float LF(const uint8_t* base, uint32_t a) {
  const uint32_t u = L32(base, a);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
uint32_t FBits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}
bool GuestPtr(uint32_t p) { return p >= 0x40000000u && p < 0xF0000000u; }

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
int64_t NowUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
std::string Prop(const char* name) {
  char text[PROP_VALUE_MAX] = {};
  return __system_property_get(name, text) > 0 ? std::string(text) : std::string();
}

// ---- state (game update thread only, except the atomics) ----
std::atomic<uint32_t> g_mode{0};          // effective mode bits (hooks read it relaxed)
std::atomic<uint32_t> g_requested{0};     // bits of the last density the game asked for (before the user scale)
std::atomic<bool> g_requested_valid{false};
std::atomic<uint32_t> g_user_scale{0};    // bits of the user's density scale

struct State {
  T::Params params;
  int log = 1;
  int64_t next_prop_ms = 0, next_tick_ms = 0, next_log_ms = 0;
  bool dumped = false;
  // player
  float vel[3] = {};
  bool vel_valid = false;
  T::Dir dir;
  float far_m = 170.f;
  // census + targets (from the last tick)
  T::StreetView street;
  unsigned search_phase = 0;
  T::Targets targets;
  int full_desired = 0, user_desired = 0;
  int total_at_census = 0;
  T::SeenTable seen;
  // counters for the log window
  uint32_t ticks = 0, allow_calls = 0, allow_raised = 0, coord_calls = 0, steered = 0;
  uint32_t adds = 0, removes = 0, retire_tries = 0, retired = 0;
  int64_t tick_us_sum = 0, tick_us_max = 0;
  int allow_last_game = 0, allow_last = 0;
  bool in_tick = false;  // our own sub_823A6AD0 calls are not director decisions
};
State g;

int Total(const uint8_t* base) {
  return int(L32(base, kCntB)) + int(L32(base, kCntA)) + int(L32(base, kCntMission)) + int(L32(base, kCntRandom));
}
int CapTerm(const uint8_t* base, int total) {
  return std::min(999, int(L32(base, kPoolCap)) - int(L32(base, kCntParked)) - total);
}
// Random cars in the field now: the last census + what was spawned since (a steered spawn lands in the field).
int FieldNow(const uint8_t* base) {
  const int grown = Total(base) - g.total_at_census;
  return g.street.field + std::max(grown, 0);
}

void ReadProps(int64_t now) {
  g.next_prop_ms = now + 1000;
  uint32_t mode = REXCVAR_GET(gta4_quest_traffic_director);
  const std::string m = Prop("debug.gta4.traffic");
  if (!m.empty()) {
    char* end = nullptr;
    const long v = std::strtol(m.c_str(), &end, 10);
    if (end != m.c_str() && v >= 0 && v <= 7) mode = uint32_t(v);
  }
  if (mode != g_mode.load(std::memory_order_relaxed)) {
    TLOG("mode %u -> %u", g_mode.load(std::memory_order_relaxed), mode);
    g_mode.store(mode, std::memory_order_relaxed);
  }
  T::Params p;
  p.floor_cars = int(REXCVAR_GET(gta4_quest_traffic_floor));
  const std::string cfg = Prop("debug.gta4.traffic_cfg");
  if (!cfg.empty()) T::ParseParams(cfg.c_str(), &p);
  g.params = p;
  // Log (and with it the census while the director is off) only on request or while the director runs.
  const std::string l = Prop("debug.gta4.traffic_log");
  g.log = l.empty() ? (mode ? 1 : 0) : std::atoi(l.c_str());
}

void DumpTunables(const uint8_t* base) {
  g.dumped = true;
  char line[900];
  int n = 0;
  for (uint32_t a = 0x82AA1830u; a <= 0x82AA1890u && n < int(sizeof line) - 24; a += 4)
    n += std::snprintf(line + n, sizeof line - size_t(n), " %X=%.3f/%d", a & 0xFFFFu, LF(base, a), int(L32(base, a)));
  TLOG("tunables%s", line);
  static const uint32_t kConsts[] = {0x82000D48u, 0x82000DC8u, 0x82000D6Cu, 0x82000E0Cu, 0x820BEF3Cu, 0x820BEDC4u,
                                     0x820BECF4u, 0x820BEDE4u, 0x820BEDDCu, 0x820BEF7Cu, 0x82019670u, 0x8201993Cu,
                                     0x82011C48u, 0x82A931B4u, 0x82AA18C4u, 0x82BF3904u, 0x82BF3908u};
  n = 0;
  for (uint32_t a : kConsts) n += std::snprintf(line + n, sizeof line - size_t(n), " %X=%.4f", a, LF(base, a));
  TLOG("consts%s cap=%d bytes 1854..1857=%u %u %u %u 18C8=%u 18C9=%u", line, int(L32(base, kPoolCap)), base[0x82AA1854u],
       base[0x82AA1855u], base[0x82AA1856u], base[0x82AA1857u], base[0x82AA18C8u], base[0x82AA18C9u]);
}

// The game's answer at density 1.0 x the script's multiplier (the density global holds script x user scale).
int FullDesired(PPCContext& ctx, uint8_t* base, int total, int* user_desired) {
  const PPCContext saved = ctx;
  const uint32_t stack = (saved.r1.u32 - 1024u) & ~15u;
  ctx.r1.u32 = stack;
  __imp__sub_823A6AD0(ctx, base);
  const int user = int(int32_t(ctx.r3.u32));
  *user_desired = user + total;
  int full = *user_desired;
  const float user_scale = [] {
    const uint32_t b = g_user_scale.load(std::memory_order_relaxed);
    float f;
    std::memcpy(&f, &b, 4);
    return f;
  }();
  if (g_requested_valid.load(std::memory_order_relaxed) && std::isfinite(user_scale) && user_scale > 0.f &&
      user_scale < 1.f) {
    const uint32_t scaled_bits = L32(base, kDensity);
    S32(base, kDensity, g_requested.load(std::memory_order_relaxed));
    ctx = saved;
    ctx.r1.u32 = stack;
    __imp__sub_823A6AD0(ctx, base);
    full = int(int32_t(ctx.r3.u32)) + total;
    S32(base, kDensity, scaled_bits);
  }
  ctx = saved;
  return full;
}

bool Visible(PPCContext& ctx, uint8_t* base, uint32_t veh, uint32_t stack) {
  ctx.r1.u32 = stack;
  ctx.r3.u32 = veh;
  ctx.r4.u32 = 0;
  sub_823B1FB0(ctx, base);
  return (ctx.r3.u32 & 0xFF) != 0;
}

void Tick(PPCContext& ctx, uint8_t* base, uint32_t centre_ptr, float range) {
  const int64_t now = NowMs();
  if (now >= g.next_prop_ms) ReadProps(now);
  const uint32_t mode = g_mode.load(std::memory_order_relaxed);
  if (!mode && g.log <= 0) return;
  if (now < g.next_tick_ms) return;
  g.next_tick_ms = now + 250;
  if (!GuestPtr(centre_ptr) || !std::isfinite(range) || range <= 0.f) return;
  const int64_t t0 = NowUs();
  if (!g.dumped) DumpTunables(base);

  const float cx = LF(base, centre_ptr), cy = LF(base, centre_ptr + 4);
  float look_x = 0.f, look_y = 0.f;
  const uint32_t cam = L32(base, kCamera);
  if (GuestPtr(cam)) {
    look_x = LF(base, cam + 32);
    look_y = LF(base, cam + 36);
  }
  g.dir = T::InterestDir(g.vel_valid ? g.vel[0] : 0.f, g.vel_valid ? g.vel[1] : 0.f, look_x, look_y, g.params);
  // The wedge reaches as far as the game keeps a car that is on screen (never beyond the far_m parameter).
  const float keep = LF(base, kOnScreenKeep) * range;
  g.far_m = (std::isfinite(keep) && keep > g.params.near_m) ? std::min(keep, g.params.far_m) : g.params.far_m;

  const PPCContext saved = ctx;
  const uint32_t stack = (saved.r1.u32 - 1024u) & ~15u;
  g.in_tick = true;

  T::Census c;
  int vis_fwd = 0, vis_near = 0;  // (diagnostic: visible cars ahead of the interest direction / within near_m)
  uint32_t retire_veh = 0;
  float retire_dist = 0.f;
  const uint32_t pool = L32(base, kVehPool);
  if (GuestPtr(pool)) {
    const uint32_t storage = L32(base, pool), flags = L32(base, pool + 4), count = L32(base, pool + 8),
                   size = L32(base, pool + 12);
    if (GuestPtr(storage) && GuestPtr(flags) && count && count <= 1024 && size >= 64 && size <= 0x4000) {
      const uint32_t now32 = uint32_t(now);
      for (uint32_t i = 0; i < count; ++i) {
        const uint8_t flag = base[flags + i];
        if (flag & 0x80u) {
          g.seen.Clear(int(i));
          continue;
        }
        const uint32_t veh = storage + size * i;
        const uint8_t kind = base[veh + kVehCreatedBy];
        const uint32_t mat = L32(base, veh + 32);
        if (!GuestPtr(mat)) continue;
        const float dx = LF(base, mat + 48) - cx, dy = LF(base, mat + 52) - cy;
        const T::Zone zone = T::Classify(dx, dy, g.dir, g.far_m, g.params);
        if (kind == T::kRandom) {
          const bool vis = Visible(ctx, base, veh, stack);
          const uint32_t unseen = g.seen.Update(int(i), flag, vis, now32);
          ++c.random;
          if (vis) {
            ++c.visible;
            if (dx * g.dir.x + dy * g.dir.y > 0.f) ++vis_fwd;
            if (zone == T::kZoneNear) ++vis_near;
          }
          if (zone == T::kZoneNear) ++c.near;
          else if (zone == T::kZoneAhead) ++c.ahead;
          else ++c.waste;
          const float dist = std::sqrt(dx * dx + dy * dy);
          if (T::RetireEligible(kind, zone, dist, vis, unseen, g.params) && dist > retire_dist) {
            retire_veh = veh;
            retire_dist = dist;
          }
        } else if (kind == T::kMission) {
          ++c.mission;
        } else if (kind == T::kParked) {
          ++c.parked;
          if (zone != T::kZoneWaste) ++c.parked_field;
        } else {
          ++c.other;
        }
      }
    }
  }
  ctx = saved;

  const int total = Total(base);
  g.full_desired = FullDesired(ctx, base, total, &g.user_desired);
  g.targets = T::ComputeTargets(g.full_desired, g.user_desired, total - int(L32(base, kCntRandom)), g.params);
  g.street.Update(mode, g.dir, vis_fwd, c, g.targets, g.full_desired, g.params);
  g.search_phase = (g.search_phase + 1) % 4;
  g.total_at_census = total;

  if (retire_veh && T::WantRetire(mode, total, c.field(), g.targets)) {
    ++g.retire_tries;
    // The game's own removal with a tiny range: its distance test passes, every other condition of it (age,
    // CanBeDeleted, mission / player links, its visibility rules) still decides.
    ctx.r1.u32 = stack;
    ctx.r3.u32 = retire_veh;
    ctx.r4.u32 = centre_ptr;
    ctx.r6.u32 = 0;
    ctx.f1.f64 = 0.01;
    sub_823A8468(ctx, base);
    if (ctx.r3.u32 & 0xFF) ++g.retired;
    ctx = saved;
  }
  g.in_tick = false;

  const int64_t us = NowUs() - t0;
  ++g.ticks;
  g.tick_us_sum += us;
  g.tick_us_max = std::max(g.tick_us_max, us);

  if (g.log > 0 && now >= g.next_log_ms) {
    const int period = g.log >= 2 ? 1000 : 5000;
    g.next_log_ms = now + period;
    const float speed = g.vel_valid ? std::sqrt(g.vel[0] * g.vel[0] + g.vel[1] * g.vel[1]) : 0.f;
    float req = 0.f;
    const uint32_t rb = g_requested.load(std::memory_order_relaxed);
    std::memcpy(&req, &rb, 4);
    TLOG("td mode=%u dens=%.2f req=%.2f full=%d user=%d budget=%d floor=%d ftgt=%d | cnt rnd=%d mis=%d prk=%d a=%d b=%d cap=%d | "
         "census rnd=%d near=%d ahead=%d waste=%d vis=%d visfwd=%d visnear=%d prk=%d/%d mis=%d oth=%d | allow calls=%u raised=%u last=%d/%d "
         "coord=%u steer=%u add=%u rem=%u retire=%u/%u | pos=%.0f,%.0f spd=%.1f dir=%.2f,%.2f%s look=%.2f,%.2f range=%.2f "
         "far=%.0f | tick %lld/%lld us n=%u",
         mode, LF(base, kDensity), req, g.full_desired, g.user_desired, g.targets.budget, g.params.floor_cars, g.targets.field_target,
         int(L32(base, kCntRandom)), int(L32(base, kCntMission)), int(L32(base, kCntParked)), int(L32(base, kCntA)),
         int(L32(base, kCntB)), CapTerm(base, total), c.random, c.near, c.ahead, c.waste, c.visible, vis_fwd, vis_near,
         c.parked_field,
         c.parked, c.mission, c.other, g.allow_calls, g.allow_raised, g.allow_last, g.allow_last_game, g.coord_calls,
         g.steered, g.adds, g.removes, g.retired, g.retire_tries, cx, cy, speed, g.dir.x, g.dir.y,
         g.dir.valid ? (g.dir.moving ? " mv" : " lk") : " none", look_x, look_y, range, g.far_m,
         static_cast<long long>(g.ticks ? g.tick_us_sum / g.ticks : 0), static_cast<long long>(g.tick_us_max), g.ticks);
    g.ticks = g.allow_calls = g.allow_raised = g.coord_calls = g.steered = 0;
    g.adds = g.removes = g.retire_tries = g.retired = 0;
    g.tick_us_sum = g.tick_us_max = 0;
  }
}

}  // namespace

void GTA4_TrafficDirector_OnDensity(float requested, double user_scale) {
  g_requested.store(FBits(requested), std::memory_order_relaxed);
  g_user_scale.store(FBits(float(user_scale)), std::memory_order_relaxed);
  g_requested_valid.store(std::isfinite(requested) && requested >= 0.f, std::memory_order_relaxed);
}

// Removal pass of the population update (centre r3, range f1): the director tick runs right before it.
extern "C" void sub_823AA160(PPCContext& ctx, uint8_t* base) {
  Tick(ctx, base, ctx.r3.u32, float(ctx.f1.f64));
  __imp__sub_823AA160(ctx, base);
}

// Random car generation of the population update (centre r3, velocity r4, range f1).
extern "C" void sub_823AA718(PPCContext& ctx, uint8_t* base) {
  const uint32_t v = ctx.r4.u32;
  if (GuestPtr(v)) {
    g.vel[0] = LF(base, v);
    g.vel[1] = LF(base, v + 4);
    g.vel[2] = LF(base, v + 8);
    g.vel_valid = std::isfinite(g.vel[0]) && std::isfinite(g.vel[1]);
  }
  __imp__sub_823AA718(ctx, base);
}

// How many cars may still be spawned.
extern "C" void sub_823A6AD0(PPCContext& ctx, uint8_t* base) {
  __imp__sub_823A6AD0(ctx, base);
  const uint32_t mode = g_mode.load(std::memory_order_relaxed);
  if (!(mode & T::kModeBudget) || g.in_tick) return;
  const int game = int(int32_t(ctx.r3.u32));
  const int total = Total(base);
  const int out = T::Allowance(mode, game, CapTerm(base, total), total, FieldNow(base), g.targets, g.params);
  ++g.allow_calls;
  if (out > game) ++g.allow_raised;
  g.allow_last = out;
  g.allow_last_game = game;
  ctx.r3.s64 = out;
}

// Spawn-point search (f2 f3 = direction, f4 = cos, r8 = 1: links ahead only / 0: links not ahead only).
extern "C" void sub_823A6570(PPCContext& ctx, uint8_t* base) {
  const uint32_t mode = g_mode.load(std::memory_order_relaxed);
  if (mode) {
    ++g.coord_calls;
    if (T::WantSteer(mode, FieldNow(base), g.targets, g.dir) &&
        T::BiasSearch(int(g.search_phase), Total(base), g.targets)) {
      ++g.steered;
      ctx.f2.f64 = double(g.dir.x);
      ctx.f3.f64 = double(g.dir.y);
      ctx.f4.f64 = double(g.params.steer_cos);
      ctx.r8.u64 = 1;
    }
  }
  __imp__sub_823A6570(ctx, base);
}

// Per-type counters (vehicle r3, r4 = 0 add / else remove): random cars spawned / removed, for the log.
extern "C" void sub_823A4870(PPCContext& ctx, uint8_t* base) {
  const uint32_t veh = ctx.r3.u32;
  if (GuestPtr(veh) && base[veh + kVehCreatedBy] == T::kRandom) {
    if (ctx.r4.u32 == 0) ++g.adds;
    else ++g.removes;
  }
  __imp__sub_823A4870(ctx, base);
}
