#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>

namespace quest_sw_script {
// Published only by the real ACTIVATE_SCRIPTED_CAMS call. No sweep,
// scene ID, text key or test clock participates in this decision.
inline std::atomic<int64_t> activated_ms{0};
// A large edit can replace almost the entire visibility set. Publish
// the event from the cinematic camera, before the first expensive
// Present, without inspecting a scene name or changing its transform.
inline std::atomic<int64_t> relocated_ms{0};
// The pose is located 4-5 *future* periods ahead. Extrapolating one
// unusually long (or short) runtime step into that future can give
// consecutive requests an uneven cadence, even as the runtime settles.
// Use a median of three independent one-step-spaced forecasts, bounded
// to a quarter period from the current forecast. Only the locate input
// changes. The pose always keeps the timestamp actually requested.
struct LocateCadence {
  int64_t prev = 0, older = 0, period = 0, lead = 0, last_delta = 0;
  int64_t Sample(int64_t pdt, int64_t t, int64_t ahead, bool enabled) {
    if (!enabled || pdt <= 0 || t < 25000000 || t > 28500000 ||
        (ahead != 4*t && ahead != 5*t)) {
      *this = {};
      return 0;
    }
    const int64_t step = pdt-prev;
    if (t != period || ahead != lead || !prev || step < t/3 || step > t+t*2/3) {
      *this = {pdt,0,t,ahead,0};
      return 0;
    }
    int64_t delta = 0;
    if (older) {
      const int64_t a = t-step, b = 2*t-(pdt-older);
      const int64_t med = std::clamp<int64_t>(0,std::min(a,b),std::max(a,b));
      if (med <= -t/16 || med >= t/16) delta = std::clamp(med,-(t/4),t/4);
      // Do not make an already short/long interval worse, or exceed
      // the ordinary prediction horizon.
      delta = std::clamp(delta,std::min<int64_t>(0,t/2-step+last_delta),
                               std::max<int64_t>(0,t+t/2-step+last_delta));
      if (ahead == 5*t && delta > 0) delta=0;
    }
    older=prev; prev=pdt; last_delta=delta;
    return delta;
  }
};
// The runtime can return after >2 periods, then issue a run of very
// short ticks. The three-point filter deliberately resets across such
// gaps. Only if both clocks agree, request a less distant pose on
// that first tick and repay the difference over subsequent locates.
// Preserve the minimum three-pair horizon and the original take rules.
struct GapForecast {
  int64_t pdt=0, wake=0, lead=0, period=0, correction=0;
  unsigned vehicle_tail=0;
  int64_t Apply(int64_t display, int64_t now, int64_t t, int64_t ahead,
                int64_t normal, bool enabled, bool tracked, bool driving=false) {
    // With rotation-only tracking keep the ordinary constant horizon.
    // FixedOrigin explicitly checks wall vs target deltas to reject
    // changes of horizon. A forecast correction could invalidate that
    // test even with perfectly stationary consecutive poses.
    if (!tracked) {
      *this={};
      return 0;
    }
    if (!enabled || display<=0 || now<=0 || t<25000000 || t>28500000 ||
        (ahead!=4*t && ahead!=5*t)) {
      *this={};
      return normal;
    }
    const int64_t step=display-pdt, wall=now-wake;
    const bool continuous=pdt && t==period && ahead==lead &&
        step>=t/3 && step<=t*11/4 && wall>=t/3 && wall<=t*11/4 &&
        wall>=step-t/4 && wall<=step+t/4;
    const bool vehicle = driving && ahead==4*t && t>=27000000;
    if (!vehicle || !continuous) vehicle_tail=0;
    if (continuous && step>=t*7/4 && wall>=t*7/4) {
      correction=-std::min(t,step-t);
      vehicle_tail=vehicle && step>=2*t && wall>=2*t ? 2u : 0u;
    } else if (continuous && correction<0) {
      // A double wake gap in the car can be followed by a normal
      // interval and two half intervals. Do not repay the full period
      // on the first two locates while the display clock catches up.
      const int64_t rise=vehicle_tail ?
          std::clamp(t+t/8-step,int64_t{0},t/2) :
          std::clamp(t+t/2-step,int64_t{0},t*2/3);
      if (vehicle_tail) --vehicle_tail;
      correction=std::min<int64_t>(0,correction+rise);
    } else {
      vehicle_tail=0;
      correction=0;
    }
    pdt=display; wake=now; period=t; lead=ahead;
    return correction<0 ? std::min(normal,correction) : normal;
  }
};
struct ShotOrigin {
  int64_t last = 0;
  float x = 0, y = 0, z = 0;
  float fx = 0, fy = 0, fz = 0;
  bool Sample(int64_t now, bool cut, float a, float b, float c, float u, float v, float w) {
    const float dx=a-x, dy=b-y, dz=c-z;
    const float norm=u*u+v*v+w*w, previous=fx*fx+fy*fy+fz*fz;
    // Only the game's camera. A head turn must not move the horizon.
    const bool reverse = norm>.99f && norm<1.01f && previous>.99f && previous<1.01f &&
                         u*fx+v*fy+w*fz < .5f;
    const bool changed = cut && last > 0 && now > last && now-last <= 200 &&
                         (dx*dx + dy*dy + dz*dz >= 6*6 || reverse);
    x=a; y=b; z=c; last=now;
    fx=u; fy=v; fz=w;
    return changed;
  }
};
// Only bridge the time until the first 18-tick cost sample. Release
// gradually, never increase detail if the batch rule is tighter.
inline int ShotStart(int64_t now, int64_t cut, bool scene) {
  if (!scene || cut <= 0 || now < cut || now-cut >= 1200) return 50;
  const int64_t dt = now-cut;
  return dt < 500 ? 35 : 36 + int((dt-500)/50);
}
// Separate timestamp from a live scripted camera. Only the XR thread
// writes it, and the draw hook can never carry it through a long pause.
inline std::atomic<int64_t> driving_ms{0};
// A cold camera cut can replace the visibility set well before the
// two-second pace feed reflects the new shot. Require two consecutive
// expensive title CPU samples entirely after the cut and independent
// confirmation by large command batches or recorder CPU saturation.
// Publish at most once per cut.
struct CutPressure {
  int64_t last=0, fired=0;
  double previous=0;
  int64_t recorder_cut=0, overrun=0;
  bool by_recorder=false;
  // Serialized by the same mutex as Sample. Only thread CPU, excluding recorder
  // fence waits and the wall-time busy estimate.
  void Recorder(int64_t now, int64_t start, int64_t cut, double cpu) {
    if (cut>0 && start>=cut && now>start && now-start<=90 && now-cut<=350 &&
        cpu>=28 && cpu<=now-start+1) {
      recorder_cut=cut;
      overrun=now;
    }
  }
  bool Sample(int64_t now, int64_t start, int64_t cut, int64_t dense, double ms) {
    const bool hot = cut>0 && cut!=fired && start>=cut && now>start &&
        now-cut<=1100 && now-start<=90 && ms>=20 && ms<=now-start+1;
    const bool batches = dense>=cut && dense<=now && now-dense<=150;
    by_recorder = hot && last==start && !batches && previous+ms>=46 &&
        recorder_cut==cut && now>=overrun && now-overrun<=100 && now-cut<=400;
    const bool fire = by_recorder || (hot && last==start && previous+ms>=44 && batches);
    last=hot ? now : 0;
    previous=hot ? ms : 0;
    if (fire) fired=cut;
    return fire;
  }
};
inline std::atomic<int64_t> cut_pressure_ms{0};
// The slow path publishes after actual pair losses and expensive title + recorder
// work. An xrWaitFrame excursion alone is not rendering pressure.
inline std::atomic<int64_t> cpu_shot_ms{0};
inline bool CpuShot(bool scene, bool complete, double title, double rec, int misses) {
  return scene && complete &&
      ((misses >= 2 && title >= 20.0 && rec >= 18.0) ||
       (misses >= 1 && title >= 26.0 && rec >= 23.0));
}
// The half-second controller can finish reacting after a short
// junction has already passed. Three recovered publications in
// six grid ticks flag a frame producer falling behind. Keep this
// independent of menu settings and the five-second report reset.
inline std::atomic<int64_t> rapid_ms{0};
inline bool Rapid(int64_t now, int64_t at) {
  return at > 0 && now >= at && now-at <= 1600;
}
struct CameraRun {
  uint32_t previous = 0, vehicle = 0;
  int64_t last = 0;
  unsigned ticks = 0, count = 0;
  bool Sample(int64_t ns, uint32_t total, uint32_t car, int cap) {
    const uint32_t delta = total - previous;
    const bool valid = last && ns > last && ns-last <= 100000000 &&
        car && car == vehicle && cap == 40 && delta <= 2;
    previous = total;
    last = ns;
    vehicle = cap == 40 ? car : 0;
    if (!valid) {
      ticks = count = 0;
      return false;
    }
    count += delta;
    const bool busy = count >= 3;
    if (++ticks >= 6 || busy) ticks = count = 0;
    return busy;
  }
};
// Timing rejection has already been charged to pace and XR delivery.
// It cannot establish load for the distance controller. A failed
// copy, missing slot or unfinished write is not a timing rejection.
template<class Take>
inline bool ReadyAhead(const Take& t) {
  return t.index < 0 && t.ready_newer && !t.off_grid_held &&
         t.early_held == t.ready_newer + t.inflight_newer;
}
// Several stages can exhaust the big cores while each remains below
// one period. Require two consecutive samples from the same car.
struct Junction {
  int64_t last = 0;
  uint32_t vehicle = 0;
  bool previous = false;
  bool Sample(int64_t ms, uint32_t car, bool complete, double update, double title, double record) {
    const bool busy = car && complete && update>=13.5 && title>=18 && record>=17;
    const bool sustained = previous && busy && car==vehicle && ms-last>=300 && ms-last<=800;
    last=ms; vehicle=car; previous=busy;
    return sustained;
  }
};
struct Driving {
  uint32_t car = 0;
  int64_t last = 0;
  int prior = 0, hold = 0;
  bool Sample(int64_t ms, uint32_t vehicle, int cap, double cpu, int misses, bool loaded = false, bool stream = false,
              bool junction = false) {
    const bool same = vehicle && car == vehicle && ms - last >= 300 && ms - last <= 800;
    car = vehicle;
    last = ms;
    if (!same || cap < 40 || cap > 45 || !(cpu > 0)) prior = hold = 0;
    else {
      // A single stutter or a light CPU must not move the horizon.
      const bool busy = cpu >= 16 && misses > 0;
      // At the existing floor, simultaneous streaming and multiple
      // recovered camera starts flag CPU pressure before repeats.
      // Both signals have their own short, vehicle-specific history.
      const bool overlap = cap == 40 && loaded && stream && cpu >= 17.0;
      if ((busy && misses + prior >= 2) || overlap || junction) hold = 6;
      else if (hold) --hold;
      prior = busy ? misses : 0;
    }
    return hold > 0;
  }
};

// A scripted switch can come just as the main controller starts to
// expand after a quiet view. Confirm actual placement over multiple
// frames, then hold through a short gap between two instructions.
inline bool ActivePanel(bool panel, int64_t now, int64_t start, int64_t last) {
  return panel && start > 0 && last >= start && last - start >= 120 &&
         now >= last && now - last <= 400;
}

// The sustained help vote needs 800 ms of samples and the distance
// controller polls it twice a second. Bridge only that startup gap
// for unsplit GPU work. This never affects pose selection or lead.
inline bool SingleStart(int64_t now, int64_t activated) {
  return activated > 0 && now >= activated && now - activated < 1400;
}

inline bool Guided(bool hint, int64_t now, int64_t activated) {
  return hint && activated > 0 && now >= activated && now - activated < 30000;
}

// Track the actual game camera, not SET_CAM_POS: scripts may prepare
// several inactive cameras, and the player may move their head independently.
inline std::atomic<int64_t> guided_jump_ms{0};
struct GuidedOrigin {
  int64_t last = 0, session = 0;
  float x=0, y=0, z=0;
  bool Sample(int64_t now, int64_t activated, float a, float b, float c) {
    const float dx=a-x, dy=b-y, dz=c-z;
    const float d2=dx*dx+dy*dy+dz*dz;
    const bool jump = session == activated && Guided(true,now,activated) &&
        last >= activated && now > last && now-last <= 200 &&
        d2 >= 12*12 && d2 <= 512*512;
    last=now; session=activated; x=a; y=b; z=c;
    return jump;
  }
};
// Bridge the burst of streaming after a camera jump. Blend back
// to the usual panel reserve. No extension after the panel closes.
inline int GuidedStart(bool hint, int64_t now, int64_t activated, int64_t jump) {
  if (!Guided(hint,now,activated) || jump < activated || jump > now || now-jump >= 2000) return 50;
  return now-jump < 1500 ? 30 : 31 + int((now-jump-1500)/100);
}

struct Reserve {
  int64_t changed = 0;
  int percent = 40;
  double Apply(double normal, int cap, int64_t now, int64_t activated, bool hint) {
    if (cap < 40 || cap > 50 || now <= 0 || now < changed || (changed && now - changed > 1000)) {
      *this = {};
      return normal;
    }
    // Limit the scripted reserve to the overlap of a scripted camera
    // with a live help panel. A stale activation cannot stick forever.
    const int64_t driving = driving_ms.load(std::memory_order_relaxed);
    const bool fast = cap == 40 && Rapid(now, rapid_ms.load(std::memory_order_relaxed));
    const bool on = fast || Guided(hint, now, activated) ||
                    (cap == 40 && driving > 0 && now >= driving && now - driving <= 800);
    if (!on && percent == 40) {
      changed = now;
      return normal;
    }
    const int target = on ? 35 : 40;
    if (percent != target && (!changed || now - changed >= (fast ? 30 : 120))) {
      percent += on ? -1 : 1;
      changed = now;
    } else if (percent == target) {
      changed = now;
    }
    return std::min(normal, percent * .01);
  }
};
}  // namespace quest_sw_script
