#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>

namespace quest_sw_distance {
// The XR thread owns the controller. The title reads only the published percent.
// Zero hands control back to the regular dynamic-distance setting.
extern std::atomic<int> percent;
// Published while the AppSW helpers run. Only an "active" flag: the draw distance is
// fixed by the menu and no load sample may change what is drawn.
inline constexpr int kActive = 80;
// The renderer reports a pair of unusually large Present batches.
// No per-draw walk. One isolated reflection refresh is insufficient.
extern std::atomic<int64_t> dense_ms;
// Last AUTO XR observation of a scripted camera with a sustained help overlay.
// The recorder uses a short lease so a stopped XR session cannot inhibit work.
extern std::atomic<int64_t> guided_ns;
// Script or tutorial camera. Optional background memory preparation only.
extern std::atomic<int64_t> snapshot_scene_ns;
// Fresh car state for overlapping unfinished commands. Never a frame permit.
extern std::atomic<int64_t> vehicle_stage_ns;
inline bool ProtectGuided(int64_t now, int64_t stamp, uint64_t elapsed_s, bool boot, bool persisted) {
  return !boot && persisted && elapsed_s >= 30 && elapsed_s < 50 && stamp > 0 &&
         now >= stamp && now - stamp <= 750000000;
}

// Two actual shortages within six pair intervals. Early but available frames,
// copy contention and a single grid excursion must never arm the reserve.
struct GuidedPressure {
  int64_t prior = 0, fired = 0;
  bool Sample(int64_t ms, bool guided, bool complete, double cpu, bool shortage) {
    if (!guided || !complete || !(cpu >= 18.) || ms <= 0 || ms < prior || ms < fired) {
      *this = {};
      return false;
    }
    if (!shortage || (fired && ms-fired < 1000)) return false;
    const bool pair = prior && ms > prior && ms-prior <= 168;
    prior = ms;
    if (!pair) return false;
    fired = ms;
    return true;
  }
};
struct BatchPressure {
  int64_t previous = 0;
  bool Observe(int64_t ms, uint64_t commands, int cap) {
    const bool large = cap >= 40 && cap <= 50 && commands >= 1750 && ms > 0;
    const bool pair = large && previous && ms > previous && ms-previous <= 140;
    previous = large ? ms : 0;
    return pair;
  }
};
// Title-side reserve for a sustained high draw count during a shot.
// Release on leaving the cinematic, after a pause or on loss of
// automatic control. A single old notification cannot renew the hold.
struct DenseShot {
  int64_t last = 0, changed = 0, accepted = 0, cpu = 0;
  int percent = 50;
  bool recurring = false, repeated_batch = false;
  bool Busy(int64_t now) const {
    return cpu && now >= cpu && now-cpu <= (recurring ? 2600 : 1600);
  }
  double Apply(double normal, int cap, bool scene, int64_t now, int64_t stamp, int64_t busy = 0) {
    if (!scene || cap < 40 || cap > 50 || now <= 0 || now < last || (last && now-last > 500)) {
      *this = {};
      return normal;
    }
    if (last && stamp > last && stamp <= now && now-stamp <= 150) {
      // If a second burst follows just as geometry starts coming back,
      // bridge the gap. Adjacent frames within one burst do not arm it.
      const auto gap = stamp-accepted;
      repeated_batch = accepted && gap <= 1400 && (repeated_batch || gap > 500);
      accepted = stamp;
    }
    if (last && busy > last && busy <= now && now-busy <= 150) {
      // A recovery that immediately makes the same view too expensive
      // again is visible as repeated changes in distant geometry.
      recurring = cpu && busy-cpu <= 3000;
      cpu = busy;
    }
    last = now;
    const bool heavy = accepted && now-accepted <= 550;
    const bool missed = Busy(now);
    // Bridging two busy intervals holds 30%, never the lower overlap floor.
    const bool bridge = repeated_batch && accepted && now-accepted <= 1250;
    if (heavy || missed || bridge) {
      // Keep the minimum scale specific to the overlap. A long
      // CPU-only hold should restore the normal shot reserve.
      const int floor = heavy && missed ? 25 : 30;
      if (percent > floor && (!changed || now-changed >= 40)) {
        // The camera-cut reserve may already be showing 35%. Start
        // there instead of descending through several invisible steps.
        const int current = normal <= .350001 ? 35 : cap;
        percent = std::max(floor, std::min(percent,current)-5);
        changed = now;
      } else if (percent < floor && now-changed >= 150) {
        ++percent;
        changed = now;
      }
    } else if (percent < 50 && now-changed >= 75) {
      percent = std::min(50,percent+2);
      changed = now;
    }
    return std::min(normal, percent * 0.01);
  }
};
// A jittery xrWaitFrame can overrun the legacy T + 4 ms deadline.
// Under AUTO SW, arm the no-duplicate rule, but never let this wait exceed 2
// pairs (55.56 ms at 72 Hz) except with four driving periods of reserve. There
// a delayed xrWaitFrame can return after 65-70 ms. The original publication
// stale deadline remains the outer bound.
inline int64_t Deadline(bool automatic, int64_t begin, int64_t period, int64_t armed,
                        bool fourth=false) {
  const int64_t extra=fourth && period>=27000000 && period<=28500000 ? period/2 : 0;
  return automatic ? std::min(armed, begin + period*2 + extra) : armed;
}
inline bool AutoHold(bool menu, bool appsw, const char* prop) {
  return menu && appsw && (!prop || !prop[0]);
}
inline unsigned StageLimit(int cap) { return cap >= 40 && cap <= 80 ? 64u : 32u; }

// A sustained help panel and a scripted look-around often overlap.
// Do not spend this reserve for a transient toast or an old panel.
inline bool SustainedHelp(bool panel, int64_t now, int64_t start, int64_t last) {
  return panel && start > 0 && last >= start && last - start >= 800 &&
         now >= last && now - last <= 180;
}

struct Cruise {
  int64_t ms = 0;
  uint32_t vehicle = 0;
  double x = 0, y = 0;
  int hold = 0;
  bool Sample(int64_t now, int64_t stamp, uint32_t id, double px, double py) {
    if (!id || stamp <= 0 || now < stamp || now - stamp > 250) {
      *this = {};
      return false;
    }
    const double dt = (stamp - ms) * 0.001;
    if (vehicle == id && dt >= 0.25 && dt <= 0.8) {
      const double dx = px - x, dy = py - y;
      const double v2 = (dx * dx + dy * dy) / (dt * dt);
      // Detect a rolling vehicle, reject cuts and teleports. Keep the
      // reserve through a short slowdown or a brief stop at a corner.
      hold = v2 >= 36 && v2 <= 10000 ? 6 : v2 < 36 ? std::max(0, hold - 1) : 0;
    } else hold = 0;
    x = px; y = py; ms = stamp; vehicle = id;
    return hold != 0;
  }
};

// A walking player can be CPU bound while GPU time is still short.
// Sample actual game presents over adjacent half-second intervals. A
// rejected early pair or one XR stall alone must not reduce distance.
struct StreetLoad {
  int64_t ms = 0, until = 0;
  uint64_t count = 0;
  bool prior = false;
  bool Sample(int64_t now, uint64_t frames, bool foot, bool complete,
              double cpu, int misses) {
    if (!foot || !complete || now <= 0) { *this = {}; return false; }
    const int64_t elapsed = now - ms;
    if (!ms || elapsed < 400 || elapsed > 650 || frames < count) {
      *this = {now, 0, frames, false};
      return false;
    }
    const bool shortfall = frames > count && (frames-count)*1000.0 < 35.0*elapsed;
    const bool heavy = cpu >= 16.0 && (shortfall || misses >= 2);
    if (heavy && prior) until = now + 2000;
    prior = heavy;
    count = frames;
    ms = now;
    return now < until;
  }
};

struct Controller {
  Cruise cruise;
  void Reserve(bool moving, bool help = false) {
    // Avoid expanding the visibility set between two beats of a tutorial.
    // The normal recovery path takes over once the panel goes away.
    // A 55% cruise cap put the city traversal back over budget.
    // Keep 45 on the move, but let stationary and on-foot views recover.
    const int ceiling = help ? 40 : moving ? 45 : 80;
    if (limit > ceiling) {
      limit = std::max(ceiling, limit - 5);
      clear = relief = 0;
    }
  }
  int limit = 65;
  int ticks = 0, misses = 0, stressed = 0, clear = 0;
  int severe = 0, relief = 0, persistent = 0;
  int64_t last_ns = 0;

  // Only counted pair opportunities enter this window. A late copy is not
  // evidence of scene load. Do not integrate pauses or loading stalls.
  int Tick(int64_t now, bool missed, double cost_ms, bool complete) {
    if (last_ns && (now <= last_ns || now - last_ns > 250000000)) *this = {};
    last_ns = now;
    misses += missed;
    if (++ticks < 18) return limit;
    const bool high = complete && cost_ms >= 25.0;
    const bool tight = (misses >= 2 && complete && cost_ms >= 15.0) || high;
    stressed = tight ? stressed + 1 : 0;
    clear = complete && !misses && cost_ms > 0 && cost_ms < 22.0 ? clear + 1 : 0;
    // Short emergency reserve for sustained misses even at half distance.
    // A single camera cut or isolated compile hitch cannot consume it.
    // The slowest individual stage can be below 25 ms while two
    // serialized parts of the game still miss 27.8 ms together.
    const bool overloaded = complete && cost_ms >= 18 && misses >= 2;
    severe = limit > 45 && limit <= 50 && overloaded ? severe + 1 : 0;
    if (limit > 40 && limit <= 45 && complete && cost_ms >= 20 && misses >= 3)
      persistent = std::min(persistent + 2, 8);
    else
      persistent = std::max(0, persistent - 1);
    // Do not bring another ring of objects into range just because
    // a 3-miss half second became a 2-miss half second. Require spare
    // time, then feed in one point per tick instead of five at once.
    const bool spare = complete && cost_ms > 0 && cost_ms < 24 && misses <= 1;
    relief = limit < 50 && spare ? std::min(relief + 1, 4) : 0;
    if (severe >= 2) {
      limit = 45;
      relief = severe = stressed = clear = persistent = 0;
    } else if (limit < 50) {
      if (persistent >= 6) {
        limit = 40;
        relief = clear = stressed = persistent = 0;
      } else if (relief >= 4) {
        ++limit;
        clear = stressed = persistent = 0;
      }
    } else if (stressed >= 2 || (misses >= 4 && high)) {
      limit = std::max(50, limit - (misses >= 4 ? 10 : 5));
      stressed = 0;
    } else if (clear >= 8) {
      limit = std::min(80, limit + 2);
      clear = 0;
    }
    ticks = misses = 0;
    return limit;
  }
};
// Keep the two families staggered on their existing frame counters. All
// multiples of eight are multiples of four, even across a mode transition.
// Explicit OFF, full-rate and every-other-frame choices are left alone.
inline uint32_t ReflectionInterval(uint32_t interval, int cap) {
  return interval == 4 && cap >= 40 && cap <= 55 ? 8u : interval;
}
inline double Factor(double regular, int cap) {
  return cap >= 40 && cap <= 80 ? std::min(regular, cap * 0.01) : regular;
}
}  // namespace quest_sw_distance
