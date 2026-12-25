// The player's own car is not a caster of the HELD sun atlas. The atlas is kept whole for up to
// gta4_quest_sun_stagger_cap_ms; a receiver pixel is looked up at its live position, so a moving car is compared with
// its own silhouette from the last redraw: the shadow under it lags and the one on its body and in its cabin flickers
// (a sawtooth at the redraw rate). With level 1 the occupied vehicle and the peds in it are refused at the title's sun
// size cull (sub_82271DE0 -> 1, as the far-caster cull does), only while a map CAN be
// held: with SUN SHADOWS = EVERY FRAME nothing lags and nothing is dropped.
// Shadows flickered on cars while driving with OWN CAR OFF = level 1, which leaves every other car in the held map: the
// default is level 2 + the blob, and level 2 itself no longer lets a moving car in:
//   * a car with no motion history (streamed in, turned back into the light frustum: the title only tests what the
//     view frustum sees) was kept for its first look; when that frame redrew the atlas its silhouette stayed for up to
//     135 ms while the car drove on. Now it is left out until a second look tells (kUnknown); a parked car that comes
//     back into view at its old place is known at once;
//   * the people in a car follow the CAR's verdict, not their own;
//   * "can be held" is the configuration, not T-hold's last decision (an unheld redraw seeds the next held map).
// Pure logic (std only): host test quest/vr/tests/vr_carshadow_tests.cpp.
#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>

namespace gta4_vr_carshadow {

inline constexpr uint32_t kTypeVehicle = 2, kTypePed = 3;  // (entity+40 >> 22) & 15
inline constexpr uint32_t kPedInVehicle = 0x20000000u;     // CPed+572
inline constexpr uint32_t kSunPhaseVtable = 0x82023814u;   // quest/m28/m28_thold.h kSunVtable
inline constexpr uint32_t kOwnVehicleMaxAge = 8;           // Presents without a camera-hook write: not valid

// The vehicle a ped sits in (the loads of PlayerAnchor, gta4_vr_player.h): 0 = none / not valid.
inline uint32_t OccupiedVehicle(uint32_t ped_flags572, uint32_t ped_vehicle2688) {
  if (!(ped_flags572 & kPedInVehicle) || !ped_vehicle2688 || ped_vehicle2688 >= 0xF0000000u) return 0;
  return ped_vehicle2688;
}

// Levels (gta4_quest_shadow_moving): 1 = the own car and the peds in it; 2 = also every MOVING vehicle and every moving
// ped sitting in a vehicle; 3 = also every moving ped on foot. (Level 1 leaves the flicker on the other moving cars.)
// 4 = every vehicle and the people in it, moving or parked, whatever the update mode (the menu's OFF).
inline constexpr uint32_t kLevelOwnCar = 1, kLevelMovingCars = 2, kLevelMovingAll = 3, kLevelNoCars = 4;
inline constexpr uint32_t kLevelMax = 4;

// Can the sun map be kept over a frame? (gta4_quest_shadow_update, gta4_native_shadow_interval; 0 = no sun shadows.)
inline bool CanHold(uint32_t shadow_update, uint32_t shadow_interval) {
  return shadow_interval > 1 || (shadow_interval == 1 && shadow_update == 1);
}
// debug.gta4.car_shadow (0..4) wins over the cvar; empty or malformed = the cvar.
inline uint32_t LevelOf(const char* prop, uint32_t cvar) {
  if (prop && prop[0] >= '0' && prop[0] <= char('0' + kLevelMax) && !prop[1]) return uint32_t(prop[0] - '0');
  return cvar <= kLevelMax ? cvar : 0;
}
// The blob replaces a shadow that was left out of a held map; with the cars' shadows OFF there is nothing to replace.
inline bool BlobOn(uint32_t level, bool blob_cvar) { return blob_cvar && level >= kLevelOwnCar && level <= kLevelMovingAll; }

enum class Motion : uint32_t { kStill = 0, kMoving, kUnknown };

struct Query {
  uint32_t level = 0;             // LevelOf
  bool can_hold = false;          // CanHold: a map drawn now may be sampled on later frames
  bool sun_phase = false;         // the visibility test runs for the sun shadow phase
  uint32_t type = 0, entity = 0;  // the tested caster
  uint32_t own_vehicle = 0;       // OwnVehicle::Get
  uint32_t ped_vehicle = 0;       // type 3 only: OccupiedVehicle of the tested ped
  // levels 2-3: MotionTable::Look != kStill (an unknown caster counts as moving); of a ped in a vehicle: his or the
  // vehicle's (MotionTable::Peek)
  bool moving = false;
};

// True: the caster is left out of the sun atlas.
inline bool Drop(const Query& q) {
  if (q.level < kLevelOwnCar || !q.sun_phase || !q.entity) return false;
  if (q.type != kTypeVehicle && q.type != kTypePed) return false;
  if (q.level >= kLevelNoCars) return q.type == kTypeVehicle || q.ped_vehicle != 0;
  if (!q.can_hold) return false;
  if (q.own_vehicle && (q.type == kTypeVehicle ? q.entity : q.ped_vehicle) == q.own_vehicle) return true;
  if (q.level < kLevelMovingCars || !q.moving) return false;
  if (q.type == kTypeVehicle) return true;
  return q.ped_vehicle != 0 || q.level >= kLevelMovingAll;
}

// Which casters move: the centre of the caster's bound (the sun size cull's argument) between two looks at most
// kMoveMaxGap Presents apart. A caster stays "moving" kMoveHoldFrames after its last motion, so a car stopping at a
// light keeps its (dropped) state for a second instead of popping its stale shadow in and out. Entities are only
// compared, never read through. Thread-safe (the cull may run on several title threads): one spin lock, short.
inline constexpr float kMoveMetersPerFrame = 0.01f;  // 0.36 m/s at 36 fps; a held 110 ms atlas lags 4 cm
inline constexpr uint32_t kMoveHoldFrames = 36, kMoveMaxGap = 4, kMoveStale = 64, kMoveSlots = 1024, kMoveProbe = 16;
inline constexpr float kSamePlaceMeters = 0.03f;  // back in view after a gap within this of the old place: parked

class MotionTable {
 public:
  // The verdict for this entity at Present `frame`; several looks in one frame keep the first position.
  Motion Look(uint32_t entity, float x, float y, float z, uint32_t frame) {
    if (!entity) return Motion::kStill;
    Lock();
    Slot* hit = nullptr;
    Slot* free_slot = nullptr;
    for (uint32_t i = 0, h = Hash(entity); i < kMoveProbe; ++i) {
      Slot& s = slots_[(h + i) % kMoveSlots];
      if (s.entity == entity) {
        hit = &s;
        break;
      }
      if (!free_slot && (!s.entity || frame - s.frame > kMoveStale)) free_slot = &s;
    }
    Motion m = Motion::kStill;
    if (hit) {
      const uint32_t gap = frame - hit->frame;
      const float dx = x - hit->x, dy = y - hit->y, dz = z - hit->z;
      const float d2 = dx * dx + dy * dy + dz * dz;
      if (gap >= 1 && gap <= kMoveMaxGap) {
        const float limit = kMoveMetersPerFrame * float(gap);
        if (d2 > limit * limit) hit->moving_until = frame + kMoveHoldFrames;
        hit->known = true;
      } else if (gap > kMoveMaxGap) {
        hit->known = d2 <= kSamePlaceMeters * kSamePlaceMeters;  // (elsewhere: no speed yet, never "still")
      }
      if (gap != 0) {
        hit->x = x, hit->y = y, hit->z = z;
        hit->frame = frame;
      }
      m = Verdict(*hit, frame);
    } else if (free_slot) {
      *free_slot = Slot{entity, frame, 0, x, y, z, false};
      m = Motion::kUnknown;
    } else {
      full_.fetch_add(1, std::memory_order_relaxed);  // table full around this hash: kept (the game's shadow)
    }
    Unlock();
    return m;
  }
  bool Note(uint32_t entity, float x, float y, float z, uint32_t frame) {
    return Look(entity, x, y, z, frame) == Motion::kMoving;
  }
  // The last verdict without a position (a passenger asks for his car, whichever of the two is tested first): a car not
  // looked at lately is kUnknown.
  Motion Peek(uint32_t entity, uint32_t frame) {
    Motion m = Motion::kUnknown;
    if (!entity) return m;
    Lock();
    for (uint32_t i = 0, h = Hash(entity); i < kMoveProbe; ++i) {
      const Slot& s = slots_[(h + i) % kMoveSlots];
      if (s.entity != entity) continue;
      if (frame - s.frame <= kMoveMaxGap) m = Verdict(s, frame);
      break;
    }
    Unlock();
    return m;
  }
  uint64_t TakeFull() { return full_.exchange(0, std::memory_order_relaxed); }

 private:
  struct Slot {
    uint32_t entity = 0, frame = 0, moving_until = 0;
    float x = 0, y = 0, z = 0;
    bool known = false;  // two looks at most kMoveMaxGap apart, or found again at its old place
  };
  static Motion Verdict(const Slot& s, uint32_t frame) {
    if (s.moving_until != 0 && int32_t(s.moving_until - frame) >= 0) return Motion::kMoving;
    return s.known ? Motion::kStill : Motion::kUnknown;
  }
  static uint32_t Hash(uint32_t e) { return (e >> 4) * 2654435761u >> 22; }  // 10 bits = kMoveSlots
  void Lock() {
    while (lock_.test_and_set(std::memory_order_acquire)) {
    }
  }
  void Unlock() { lock_.clear(std::memory_order_release); }
  std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
  std::atomic<uint64_t> full_{0};
  Slot slots_[kMoveSlots];
};
inline MotionTable g_motion;
inline std::atomic<uint32_t> g_motion_frame{0};  // Presents (the Present thread increments)

// The player's occupied vehicle: written by the camera hook every frame (0 on foot), aged by every Present, so a frame
// without the camera hook (cutscene, menu, theater mode) cannot leave a stale pointer behind. Only compared, never read
// through.
struct OwnVehicle {
  std::atomic<uint32_t> vehicle{0}, age{kOwnVehicleMaxAge};
  void Publish(uint32_t v) {
    vehicle.store(v, std::memory_order_relaxed);
    age.store(0, std::memory_order_relaxed);
  }
  void OnPresent() {
    const uint32_t a = age.load(std::memory_order_relaxed);
    if (a < kOwnVehicleMaxAge) age.store(a + 1, std::memory_order_relaxed);
  }
  uint32_t Get() const {
    return age.load(std::memory_order_relaxed) < kOwnVehicleMaxAge ? vehicle.load(std::memory_order_relaxed) : 0;
  }
};
inline OwnVehicle g_own_vehicle;

// ---- the flicker log (debug.gta4.car_shadow_log 1; opt-in) -----------------------------------------------------------
// The artefact itself, measured: which vehicles are IN the atlas the receivers sample this frame, and how far each has
// moved since that atlas was drawn. offset > 5 cm on a held frame = the car is compared with its own stale silhouette
// (what the eye sees as flicker: a sawtooth that returns to 0 at every redraw). The fixed picture has stale=0 on every
// line. Filled by the cull (main frame, producer parity), read at T-hold's decision of the same frame (consumer parity).
inline constexpr float kStaleMeters = 0.05f;
struct LogCar {
  uint32_t entity = 0;
  float x = 0, y = 0, z = 0;
  bool kept = false;       // a caster of this frame's list
  Motion motion = Motion::kStill;
  uint32_t cascades = 0;   // the title's per-entity cascade mask (entity+98), kept casters only
};
struct LogFrame {
  bool redraw = false, have_map = false;
  double age_ms = 0;
  uint32_t seen = 0, kept = 0, kept_moving = 0, dropped = 0, unknown = 0, in_map = 0, stale = 0, lost = 0;
  uint32_t cascade[4] = {};
  float worst_m = 0;
  uint32_t worst = 0, worst_cascades = 0;
};
class FlickerLog {
 public:
  static constexpr uint32_t kCars = 128;
  void Look(uint32_t parity, uint32_t present, const LogCar& car) {
    Lock();
    Bucket& b = Open(parity, present);
    LogCar* c = Find(b, car.entity);
    if (c) *c = car;
    else if (b.n < kCars) b.cars[b.n++] = car;
    else ++b.lost;
    Unlock();
  }
  void Mask(uint32_t parity, uint32_t entity, uint32_t mask) {
    Lock();
    if (LogCar* c = Find(b_[parity & 1u], entity)) c->cascades = mask & 15u;
    Unlock();
  }
  // Every cull of a main frame (as gta4_vr_carblob::Collector::NoteFrame): the parity flipped = its list starts empty.
  void NoteFrame(uint32_t parity, uint32_t present) {
    Lock();
    Open(parity, present);
    Unlock();
  }
  // The decision of the render frame that consumes `parity`: `redraw` = its casters become the atlas; `map` = there is
  // an atlas after it (false: night / no data - the atlas is cleared).
  LogFrame Decide(uint32_t parity, bool redraw, bool map, int64_t now_ns) {
    LogFrame f;
    Lock();
    const Bucket& b = b_[parity & 1u];
    if (!map) {
      drawn_.n = 0;
      have_ = false;
    } else if (redraw) {
      drawn_.n = 0;
      for (uint32_t i = 0; i < b.n; ++i)
        if (b.cars[i].kept) drawn_.cars[drawn_.n++] = b.cars[i];
      drawn_ns_ = now_ns;
      have_ = true;
    }
    f.redraw = redraw;
    f.have_map = have_;
    f.age_ms = have_ ? double(now_ns - drawn_ns_) * 1e-6 : 0.0;
    f.seen = b.n;
    f.lost = b.lost;
    f.in_map = drawn_.n;
    for (uint32_t i = 0; i < b.n; ++i) {
      const LogCar& c = b.cars[i];
      if (c.kept) {
        ++f.kept;
        f.kept_moving += c.motion != Motion::kStill ? 1u : 0u;
        for (uint32_t k = 0; k < 4; ++k) f.cascade[k] += (c.cascades >> k) & 1u;
      } else {
        ++f.dropped;
      }
      f.unknown += c.motion == Motion::kUnknown ? 1u : 0u;
      const LogCar* d = have_ ? Find(drawn_, c.entity) : nullptr;
      if (!d) continue;
      const float dx = c.x - d->x, dy = c.y - d->y, dz = c.z - d->z;
      const float m2 = dx * dx + dy * dy + dz * dz;
      if (!(m2 > kStaleMeters * kStaleMeters)) continue;
      ++f.stale;
      if (m2 > f.worst_m) {  // (squared until the end)
        f.worst_m = m2;
        f.worst = c.entity;
        f.worst_cascades = d->cascades;
      }
    }
    Unlock();
    f.worst_m = std::sqrt(f.worst_m);
    return f;
  }

 private:
  struct Bucket {
    uint32_t n = 0, lost = 0;
    LogCar cars[kCars];
  };
  static LogCar* Find(Bucket& b, uint32_t entity) {
    for (uint32_t i = 0; i < b.n; ++i)
      if (b.cars[i].entity == entity) return &b.cars[i];
    return nullptr;
  }
  Bucket& Open(uint32_t parity, uint32_t present) {
    parity &= 1u;
    if (last_ != parity || present - stamp_ > kMoveMaxGap) b_[parity].n = b_[parity].lost = 0;
    last_ = parity;
    stamp_ = present;
    return b_[parity];
  }
  void Lock() {
    while (lock_.test_and_set(std::memory_order_acquire)) {
    }
  }
  void Unlock() { lock_.clear(std::memory_order_release); }
  std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
  uint32_t last_ = 2, stamp_ = 0;
  bool have_ = false;
  int64_t drawn_ns_ = 0;
  Bucket b_[2], drawn_;
};

}  // namespace gta4_vr_carshadow
