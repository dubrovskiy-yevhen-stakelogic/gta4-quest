// TRAFFIC DIRECTOR: the pure logic, host tested (quest/traffic/tests/traffic_logic_tests.cpp). No guest memory, no
// engine calls here.
//
// The game's own vehicle population (CVehiclePopulation, sub_823ABAB8) keeps ONE global count: it spawns while
//   desired = int(popcycle MaxCars x zone factors x density) > cars alive
// and picks spawn links at random in a ring around the player. With the Quest density 0.4 that is 2-10 cars spread over
// every street around, most of them where the player does not look: the street he stands on is often empty.
//
// The director keeps the same kind of budget, but spends it where the player is:
//   census   every 250 ms the random (ambient) cars are sorted into FIELD (near the player, or inside the forward wedge
//            of his travel / look direction) and WASTE (the rest);
//   budget   max(game's desired at the user's density, floor of AMBIENT cars + the cars scripts own), never above the
//            game's own desired at density 1.0 (measured on the Quest 3S, Hove Beach: 12 x 0.4 = 4 at night, 2 of them
//            mission cars -> 2 ambient cars where the original keeps 10);
//   allow    spawn while cars alive < budget; when the field is starving and the budget is held by waste, a small
//            overshoot (budget + over);
//   steer    while the field is starving, the game's spawn-point search is aimed into the forward wedge;
//   retire   a waste car nobody has seen for a while is handed to the game's own removal routine early, so its slot
//            returns to the budget.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace gta4_traffic {

enum ModeBit : uint32_t {
  kModeBudget = 1u,  // floor + budget instead of the plain density count
  kModeSteer = 2u,   // aim the spawn search into the wedge while the field is starving
  kModeRetire = 4u,  // early return of unseen waste cars
  kModeAll = 7u,
};

struct Params {
  // FIELD: within near_m of the player, or within far_m and inside the wedge (cos of the half angle).
  float near_m = 60.f;
  float far_m = 170.f;
  float cone_cos = 0.5f;
  // Budget: floor (ambient cars alive), share of the ambient budget wanted inside the field, overshoot while starving.
  int floor_cars = 6;
  float share = 0.7f;
  int over = 2;
  float gain = 1.f;  // budget = desired(user density) x gain (1 = the user's TRAFFIC row as it is)
  // Steering wedge of the spawn search (cos of the half angle around the interest direction).
  float steer_cos = 0.5f;
  // Retire: only waste cars farther than retire_m, not in view now and unseen for unseen_ms.
  float retire_m = 80.f;
  int unseen_ms = 3000;
  // Interest direction = travel direction above this speed (m/s), else the look direction.
  float move_mps = 3.f;
};

// "floor=6,share=0.7,over=2,gain=1,near=60,far=170,cone=0.5,steer=0.5,retire=80,unseen=3000,move=3": unknown keys and
// values out of range are ignored (the default stays). Returns the number of fields applied.
inline int ParseParams(const char* text, Params* p) {
  if (!text || !p) return 0;
  int applied = 0;
  const char* s = text;
  while (*s) {
    while (*s == ',' || *s == ' ') ++s;
    const char* eq = s;
    while (*eq && *eq != '=' && *eq != ',') ++eq;
    if (*eq != '=') {
      s = eq;
      continue;
    }
    char* end = nullptr;
    const float v = std::strtof(eq + 1, &end);
    const size_t n = size_t(eq - s);
    const bool num = end != eq + 1 && std::isfinite(v) && (*end == 0 || *end == ',' || *end == ' ');
    auto is = [&](const char* k) { return std::strlen(k) == n && std::strncmp(s, k, n) == 0; };
    auto setf = [&](float* out, float lo, float hi) {
      if (num && v >= lo && v <= hi) {
        *out = v;
        ++applied;
      }
    };
    auto seti = [&](int* out, float lo, float hi) {
      if (num && v >= lo && v <= hi) {
        *out = int(v);
        ++applied;
      }
    };
    if (is("floor")) seti(&p->floor_cars, 0.f, 40.f);
    else if (is("share")) setf(&p->share, 0.f, 1.f);
    else if (is("over")) seti(&p->over, 0.f, 8.f);
    else if (is("gain")) setf(&p->gain, 0.25f, 3.f);
    else if (is("near")) setf(&p->near_m, 5.f, 200.f);
    else if (is("far")) setf(&p->far_m, 20.f, 500.f);
    else if (is("cone")) setf(&p->cone_cos, -1.f, 0.99f);
    else if (is("steer")) setf(&p->steer_cos, -1.f, 0.99f);
    else if (is("retire")) setf(&p->retire_m, 20.f, 500.f);
    else if (is("unseen")) seti(&p->unseen_ms, 0.f, 60000.f);
    else if (is("move")) setf(&p->move_mps, 0.f, 50.f);
    s = (end && end > eq) ? end : eq + 1;
    while (*s && *s != ',') ++s;
  }
  return applied;
}

// The interest direction (unit, XY): travel direction when moving, else the look direction; valid = false when neither
// is usable (the field is then the near disc alone and nothing is steered).
struct Dir {
  float x = 0.f, y = 0.f;
  bool valid = false;
  bool moving = false;
};
inline Dir InterestDir(float vel_x, float vel_y, float look_x, float look_y, const Params& p) {
  Dir d;
  const float speed = std::sqrt(vel_x * vel_x + vel_y * vel_y);
  if (std::isfinite(speed) && speed > p.move_mps && speed < 200.f) {
    d.x = vel_x / speed;
    d.y = vel_y / speed;
    d.valid = d.moving = true;
    return d;
  }
  const float l = std::sqrt(look_x * look_x + look_y * look_y);
  if (std::isfinite(l) && l > 0.2f) {  // (a look straight up / down has no usable XY direction)
    d.x = look_x / l;
    d.y = look_y / l;
    d.valid = true;
  }
  return d;
}

enum Zone : uint8_t { kZoneNear = 0, kZoneAhead = 1, kZoneWaste = 2 };
// (dx, dy) = car position - player position.
inline Zone Classify(float dx, float dy, const Dir& dir, float far_m, const Params& p) {
  const float r2 = dx * dx + dy * dy;
  if (!(r2 > p.near_m * p.near_m)) return kZoneNear;  // (NaN lands here: never retired)
  if (dir.valid && r2 <= far_m * far_m) {
    const float r = std::sqrt(r2);
    if ((dx * dir.x + dy * dir.y) >= p.cone_cos * r) return kZoneAhead;
  }
  return kZoneWaste;
}

// Vehicle types by CVehicle+4264 (the game's counters, sub_823A4870): 1 random, 2 mission, 3 parked, 4 other.
enum CreatedBy : uint8_t { kRandom = 1, kMission = 2, kParked = 3, kPermanent = 4 };

struct Census {
  int random = 0, near = 0, ahead = 0, waste = 0, visible = 0;
  int mission = 0, parked = 0, parked_field = 0, other = 0;
  int field() const { return near + ahead; }
};

struct Targets {
  int budget = 0;        // cars alive the director allows (the game's total: random + mission + ...); 0 = director idle
  int ambient = 0;       // of them random (ambient) cars: budget - the cars scripts own
  int field_target = 0;  // random cars wanted inside the field
};
// full_desired: the game's own desired count at density 1.0 x the script's multiplier (0 while a script switches traffic
// off). user_desired: the same at the user's density (what the game would use without the director). nonrandom: the
// cars in the game's total that are not ambient (mission cars and the like).
inline Targets ComputeTargets(int full_desired, int user_desired, int nonrandom, const Params& p) {
  Targets t;
  if (full_desired <= 0) return t;  // scripts (cutscenes, missions) asked for no traffic: stay out
  const int owned = std::max(nonrandom, 0);
  const int scaled = int(std::lround(double(std::max(user_desired, 0)) * double(p.gain)));
  t.budget = std::min(std::max(scaled, p.floor_cars + owned), std::max(full_desired, std::max(user_desired, 0)));
  t.ambient = std::max(t.budget - owned, 0);
  t.field_target = std::min(t.ambient, int(std::ceil(double(t.ambient) * double(p.share) - 1e-6)));
  return t;
}

// The near disc includes entire blocks behind the player. A full disc can
// hide an empty street. After six consistent censuses on foot, spend up to
// the existing overshoot on the missing forward cars. No new retire rule.
struct StreetView {
  Dir gaze{};
  int samples = 0;
  int field = 0;
  void Update(uint32_t mode, const Dir& d, int forward, const Census& c,
              const Targets& t, int full, const Params& p) {
    field = c.field();
    if ((mode & (kModeBudget | kModeSteer)) != (kModeBudget | kModeSteer) ||
        !d.valid || d.moving || forward >= 2 || !t.field_target || !p.over) {
      samples = 0;
      return;
    }
    if (!samples || gaze.x * d.x + gaze.y * d.y < .866f) {
      gaze = d;
      samples = 0;
    }
    samples = std::min(6, samples + 1);
    if (samples < 6) return;
    const int need = std::min({2 - forward, p.over, std::max(0, full - t.budget)});
    if (need > 0) field = std::min(field, std::max(0, t.field_target - need));
  }
};

// Leave complete batches of searches to the original lane picker. A fixed
// forward wedge can lack a legal road link even with a free car budget.
inline bool BiasSearch(int phase, int total, const Targets& t) {
  return total >= t.budget || phase % 4 < 2;
}

// How many cars may still be spawned (the game's sub_823A6AD0 result replaced).
//   game      the game's own answer at the user's density
//   cap_term  the game's pool cap term (pool cap - parked - total); never exceeded
//   total     cars alive as the game counts them now
//   field     random cars in the field (last census + cars spawned since)
inline int Allowance(uint32_t mode, int game, int cap_term, int total, int field, const Targets& t, const Params& p) {
  if (!(mode & kModeBudget) || t.budget <= 0) return game;
  int a = t.budget - total;
  if (field < t.field_target) {
    const int starving = t.field_target - field;
    a = std::max(a, std::min(starving, t.budget + p.over - total));
  }
  return std::min(a, cap_term);
}

inline bool Starving(int field, const Targets& t) { return t.budget > 0 && field < t.field_target; }

inline bool WantSteer(uint32_t mode, int field, const Targets& t, const Dir& dir) {
  return (mode & kModeSteer) && dir.valid && Starving(field, t);
}

// Retire pressure: the budget is (nearly) spent while the field starves, or the total is above the budget.
inline bool WantRetire(uint32_t mode, int total, int field, const Targets& t) {
  if (!(mode & kModeRetire) || t.budget <= 0) return false;
  if (total > t.budget) return true;
  return Starving(field, t) && total >= t.budget - 1;
}

// One retire candidate: a random waste car, far enough, not in view now, unseen for long enough.
inline bool RetireEligible(uint8_t created_by, Zone zone, float dist_m, bool visible_now, uint32_t unseen_ms,
                           const Params& p) {
  return created_by == kRandom && zone == kZoneWaste && std::isfinite(dist_m) && dist_m >= p.retire_m &&
         !visible_now && unseen_ms >= uint32_t(std::max(p.unseen_ms, 0));
}

// Per-vehicle "last seen" history keyed by pool slot + generation byte (a new car in a reused slot starts unseen-from-
// now, as the Vice City director's aVrVehicleHandle).
struct SeenTable {
  static constexpr int kSlots = 256;
  uint8_t gen[kSlots] = {};
  bool used[kSlots] = {};
  uint32_t last_seen_ms[kSlots] = {};
  // Returns ms since the car was last seen (0 when visible now or the slot is new / out of range).
  uint32_t Update(int slot, uint8_t generation, bool visible_now, uint32_t now_ms) {
    if (slot < 0 || slot >= kSlots) return 0;
    if (!used[slot] || gen[slot] != generation || visible_now) {
      used[slot] = true;
      gen[slot] = generation;
      last_seen_ms[slot] = now_ms;
      return 0;
    }
    return now_ms - last_seen_ms[slot];
  }
  void Clear(int slot) {
    if (slot >= 0 && slot < kSlots) used[slot] = false;
  }
};

}  // namespace gta4_traffic
