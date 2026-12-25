#pragma once
#include <atomic>
#include <cstdint>
namespace quest_sw_recover {
// Count new, unloaded entries in the ordinary streaming hook. The
// presenter only samples this relaxed counter once per half second.
// No edits to streaming deadlines, queue order, visibility or traffic.
extern std::atomic<uint32_t> unloaded;
// Only after an early XR wake, if exactly one submitted pair could
// become a normal ready rescue. A single retry can use up to 2 ms
// of excess slack, leaving at least 1.5 frame periods before PDT.
// Reject a stale clock, a fresh submit or a long-running write.
inline int64_t RetryBudget(int64_t now, int64_t pdt, int64_t period, int64_t submitted,
                           int64_t initial) {
  if (period < 25000000 || period > 30000000 || submitted <= 0 || now < submitted ||
      now-submitted < 4000000 || now-submitted >= period || pdt <= now ||
      pdt-now > 4*period || initial <= 0 || now < initial || now-initial >= 2000000) return 0;
  const int64_t spare = pdt-now-period-period/2;
  const int64_t budget = 2000000-(now-initial);
  return spare < 250000 ? 0 : (spare < budget ? spare : budget);
}
// A recent producer stall can end just after the mailbox scan. Spend
// only surplus time on a single rescan, with the ring unlocked. The
// caller still requires an ordinary ready or timeline-backed due pair.
inline int64_t SubmitBudget(int64_t now, int64_t pdt, int64_t t, int64_t submitted,
                            int64_t initial, int64_t step) {
  constexpr int64_t limit=3500000;
  if (t<27000000 || t>28500000 || initial<=0 || now<initial || now-initial>=limit ||
      submitted<=0 || submitted>initial || initial-submitted<t || initial-submitted>4*t ||
      step<t/2 || step>t+t/2 || pdt<=now || pdt-now>4*t) return 0;
  const int64_t spare=pdt-now-7*t/8;
  const int64_t left=limit-(now-initial);
  return spare<250000 || left<250000 ? 0 : (left<spare ? left : spare);
}
// Only a first wait for an ordinary ready pair. On early XR wakes
// reserve at least 1.5 pair periods after this wait for the compositor.
// A timeout, a pinned budget or a stuck chain always uses the stock rule.
inline int64_t EarlyColorBudget(int64_t base, int64_t now, int64_t pdt, int64_t t) {
  if (base!=12000000 || now<=0 || pdt<=now || t<27000000 || t>28500000 ||
      pdt-now>4*t) return base;
  const int64_t slack=pdt-now-t-t/2;
  return slack<=base ? base : (slack<18000000 ? slack : 18000000);
}
// The runtime sometimes issues two application ticks one display
// refresh apart. Only reconsider a mature GPU write if both the
// display clock and the return from xrWaitFrame show that compression.
// Reserve 1 3/8 pairs for XR. The caller drops the mutex and rescans;
// no slot is promoted and no pose threshold changes.
struct ShortTick {
  int64_t last=0, wake=0;
  unsigned run=0;
  bool tail=false;
  bool Observe(int64_t pdt, int64_t now, int64_t t, bool enabled) {
    const int64_t step=pdt-last, wall=now-wake;
    const bool short_tick = enabled && last>0 && wake>0 &&
        t>=27000000 && t<=28500000 && step>=t/3 && step<=3*t/4 &&
        wall>=t/3 && wall<=3*t/4 && step>=wall-t/8 && step<=wall+t/8;
    last=enabled ? pdt : 0;
    wake=enabled ? now : 0;
    // On the first regular tick after a short run the render queue
    // still contains the last poses requested before the compression.
    tail=enabled && run>=2 && !short_tick && step>=3*t/4 && step<=5*t/4 &&
         wall>=3*t/4 && wall<=5*t/4 && step>=wall-t/8 && step<=wall+t/8;
    run=short_tick ? (run<3 ? run+1 : 3) : 0;
    return short_tick;
  }
};
inline int64_t ShortRetry(int64_t now, int64_t pdt, int64_t t,
                          int64_t submitted, int64_t initial) {
  constexpr int64_t limit=3250000;
  if (t<27000000 || t>28500000 || submitted<=0 || initial<submitted ||
      initial-submitted<12000000 || now-submitted>=t || pdt<=now ||
      pdt-now>4*t || now<initial || now-initial>=limit) return 0;
  const int64_t spare=pdt-now-t-3*t/8;
  const int64_t budget=limit-(now-initial);
  const int64_t wait=spare<budget ? spare : budget;
  return wait>=250000 ? wait : 0;
}
struct StreamPressure {
  int64_t last = 0;
  uint32_t previous = 0, vehicle = 0;
  int hold = 0;
  bool Sample(int64_t ms, int64_t stamp, uint32_t car, uint32_t total, double cpu) {
    const uint32_t count = total - previous;
    const bool fresh = car && stamp > 0 && ms >= stamp && ms - stamp <= 250;
    const bool continuous = fresh && car == vehicle && ms - last >= 300 && ms - last <= 800;
    previous = total;
    vehicle = fresh ? car : 0;
    last = ms;
    if (!continuous || count > 4096) hold = 0;
    else if (count >= 40 || (count >= 20 && cpu >= 13.0)) hold = 6;
    else if (hold) --hold;
    return hold != 0;
  }
};
// A run of recovered camera publications is an early CPU load signal,
// even while every display opportunity still gets a new image. Keep
// the existing emergency reserve briefly if this happens in motion.
// Sample a cumulative counter once per half second, independently of
// the five-second telemetry reset. No new synchronization on either thread.
struct CruisePressure {
  uint32_t previous = 0;
  int64_t last_ms = 0;
  int hold = 0;
  bool prior = false;
  bool Sample(int64_t now, uint32_t total, bool moving, bool complete, double cpu_ms) {
    const uint32_t count = total - previous;
    previous = total;
    const bool active = last_ms > 0 && now - last_ms >= 300 && now - last_ms <= 800 &&
                        moving && complete && count <= 24;
    last_ms = now;
    const bool busy = active && count >= 2 && cpu_ms >= 17;
    if (!active) hold = 0;
    else if (busy && (prior || count >= 4)) hold = 6;
    else if (hold) --hold;
    prior = busy;
    return hold != 0;
  }
};
// A cheap close-up tells us little about the next camera cut. Keep
// the normal 50% budget through the shot and the 45% cruise ceiling
// when CPU headroom is small. Hand back to the usual recovery ramp
// on exit. Respect a tighter cruise, panel or emergency reserve.
template <class Controller>
inline void ShotReserve(Controller& c, bool moving, bool panel, bool scene,
                        int64_t now, int64_t activated, double cpu_ms) {
  const bool shot = scene || (activated > 0 && now >= activated && now - activated < 30000);
  if (!shot || moving || panel || cpu_ms >= 22.0) {
    c.Reserve(moving || shot, panel);
  } else if (c.limit > 50) {
    c.limit = c.limit >= 55 ? c.limit - 5 : 50;
    c.clear = c.relief = 0;
  }
}
// Auto lead may drop by a whole pair on a quiet stretch, just as
// traffic or a camera turn enters the view. In a vehicle retain the
// four-pair lead once the measured chain has asked for it. Never
// force an increase, hold a fifth pair or override a manual value.
inline bool KeepLead(int64_t lead, int64_t period, uint32_t car, int64_t age_ms) {
  return period > 0 && lead == 4 * period && car && age_ms >= 0 && age_ms < 500;
}
// A missing vehicle sample while the producer is stalled is not
// evidence of surplus capacity. Suppress one downward vote at most.
inline bool KeepThroughStall(int64_t now, int64_t last, unsigned empty) {
  return last>0 && now>=last && now-last<=2500 && empty>=8;
}
// A loading hitch can latch four pairs even after the car is waiting
// on a full mailbox. Only release the veto on the ordinary downward
// vote after two complete windows on the same car. A lone early frame,
// any other repeat, or a shortage breaks the streak.
struct LeadRelease {
  uint32_t vehicle = 0;
  int64_t stamp = 0;
  bool Sample(int64_t now, uint32_t car, int64_t period, bool supplied,
              uint32_t repeats, uint32_t refused, uint32_t samples, double p95_ms) {
    if (!car || now <= 0 || period < 27000000 || period > 28500000 ||
        !supplied || refused < 2 || repeats != refused || samples < 150 ||
        !(p95_ms > 0 && p95_ms <= (3*period - 5000000)*1e-6)) {
      *this = {};
      return false;
    }
    const bool consecutive = vehicle == car && now - stamp >= 4500 && now - stamp <= 6000;
    vehicle = car;
    stamp = now;
    return consecutive;
  }
};
// The earliest ready pair can land exactly one grid step ahead due to
// jitter or a lead change. Only widen the rescue by one quarter-period
// with a quiet tracked head in the same space. Use both the previous
// display and the latest prediction to reject fast or reversing turns.
template<class Pose>
inline bool Quiet(const Pose& a, const Pose& b, bool rotate_only = false, bool still = false,
                  bool gate_step = false) {
  if (!a.valid || !b.valid || !a.position_valid || !b.position_valid ||
      a.position_tracked != b.position_tracked || (!a.position_tracked && !rotate_only) ||
      !a.serial || !b.serial ||
      a.space_epoch != b.space_epoch || a.recenter_requests != b.recenter_requests ||
      a.session_changes != b.session_changes || a.session_state != b.session_state) return false;
  double dot = 0, d2 = 0;
  for (int i=0; i<4; ++i) dot += double(a.orientation[i]) * b.orientation[i];
  for (int i=0; i<3; ++i) {
    const double d = a.position[i] - b.position[i];
    d2 += d * d;
  }
  if (!a.position_tracked || still) return d2 <= 2.5e-7 && dot * dot >= 0.999990 && dot * dot <= 1.00001;
  if (gate_step) return dot * dot >= 0.99931 && dot * dot <= 1.00001 && d2 <= 0.000225;
  return dot * dot >= 0.99983 && dot * dot <= 1.00001 && d2 <= 0.000025;  // 1.5 degrees / 5 mm
}
// A session with tracked rotation but only a valid fixed position.
// Never enable on a loss of previously tracked translation. Require
// at least one second of consecutive, still tracked rotations before
// using the narrower stationary bounds. No pose fields are modified.
struct FixedOrigin {
  bool tracked = false;
  int64_t since = 0, last = 0, stall = 0;
  double anchor[3]{};
  // Separately qualify timing jitter. Require one full second of
  // consecutive, stationary, rotation-tracked observations with a
  // valid origin. Never infer an observation across a missing serial.
  int64_t steady_since = 0, target = 0;
  uint64_t serial = 0;
  double q[4]{}, p[3]{};
  template<class Pose>
  bool Continuous(int64_t now, bool rotation, const Pose& a, const Pose& b) {
    const bool next = serial && serial == a.serial && target == a.display_time;
    serial = b.serial;
    target = b.display_time;
    if (tracked || !rotation || now <= last || now-last > 80000000 ||
        b.serial <= a.serial || b.serial-a.serial != 1 ||
        a.display_time <= 0 || b.display_time <= a.display_time ||
        b.display_time-a.display_time > 80000000 || !Quiet(a,b,true)) {
      steady_since = 0;
      return false;
    }
    const int64_t skew = (b.display_time-a.display_time) - (now-last);
    double dot = 0, d2 = 0;
    for (int i=0; i<4; ++i) dot += q[i]*b.orientation[i];
    for (int i=0; i<3; ++i) {
      const double d = p[i]-b.position[i];
      d2 += d*d;
    }
    // 0.18 deg, 0.25 mm from the same anchor, not just from
    // the previous view. Also veto a prediction lead step.
    if (!next || !steady_since || skew < -10000000 || skew > 10000000 ||
        !(dot*dot >= 0.9999975 && dot*dot <= 1.00001 && d2 <= 6.25e-8)) {
      steady_since = now;
      for (int i=0; i<4; ++i) q[i] = b.orientation[i];
      for (int i=0; i<3; ++i) p[i] = b.position[i];
      return false;
    }
    return now-steady_since >= 1000000000;
  }
  template<class Pose>
  bool Observe(int64_t now, bool orientation_tracked, const Pose& prev, const Pose& cur) {
    tracked |= cur.position_tracked || prev.position_tracked;
    // A delayed wake can preserve the fixed-origin selector only
    // with the stronger continuous proof. Otherwise exclude that
    // frame and reset on a second stall as before.
    const bool continuous = Continuous(now,orientation_tracked,prev,cur);
    const bool delayed = now > last && now - last > 60000000;
    const bool single = delayed && since && last - since >= 1000000000 &&
                        now - last <= 80000000 && (!stall || now - stall >= 1000000000) &&
                        cur.serial > prev.serial && cur.serial - prev.serial == 1 &&
                        cur.display_time > prev.display_time && cur.display_time - prev.display_time <= 80000000;
    if (tracked || !orientation_tracked || now <= last || (delayed && !single && !continuous) ||
        cur.serial <= prev.serial || cur.display_time <= prev.display_time ||
        !Quiet(prev,cur,true)) {
      last = now;
      since = 0;
      return false;
    }
    last = now;
    // Bound cumulative displacement too: small per-sample changes
    // must not let a slowly moving origin pass the stillness test.
    double displacement = 0;
    for (int i = 0; i < 3; ++i) {
      const double d = cur.position[i] - anchor[i];
      displacement += d*d;
    }
    if (!since || !(displacement <= 2.5e-7)) {
      for (int i = 0; i < 3; ++i) anchor[i] = cur.position[i];
      since = now;
    }
    if (delayed) {
      stall = now;
      if (!continuous) return false;
    }
    return now - since >= 1000000000;
  }
};
template<class Pose>
inline bool Early(int64_t pdt, int64_t period, const Pose& shown, const Pose& next, const Pose& head, bool fixed = false) {
  if (period <= 0 || pdt <= 0 || next.display_time < pdt ||
      next.display_time - pdt >= period + period/2 ||
      shown.display_time <= 0 || shown.display_time >= next.display_time ||
      head.display_time < next.display_time || next.serial == shown.serial) return false;
  // Use the remainder of the existing wide rescue window only within
  // 0.36 degrees and 0.5 mm between all three poses.
  const bool still = next.display_time - pdt > period + period/4;
  return Quiet(shown,next,fixed,still) && Quiet(next,head,fixed,still) && Quiet(shown,head,fixed,still);
}
// A ready successor exactly 1.5 grid periods ahead is outside the
// ordinary wide selector. Only admit the next quarter-period when the
// displayed, next and latest poses describe the same still head.
// Up to exactly two periods requires a second contiguous ready
// pair as well. A gap or a discontinuous target cancels this path.
template<class Pose>
inline bool Edge(int64_t pdt, int64_t period, uint64_t shown_id, uint64_t next_id,
                 const Pose& shown, const Pose& next, const Pose& head, bool fixed,
                 const Pose* queued = nullptr) {
  if (period < 20000000 || period > 28500000 || pdt <= 0 || !shown_id ||
      next_id <= shown_id || next_id - shown_id != 1 || shown.display_time <= 0 ||
      next.display_time <= shown.display_time || next.serial <= shown.serial ||
      head.serial < next.serial || head.display_time < next.display_time ||
      head.display_time - next.display_time > period*4 ||
      next.display_time - shown.display_time > period*3/2 ||
      next.display_time - shown.display_time < period/2 ||
      next.display_time - pdt < period+period/2 ||
      next.display_time - pdt > 2*period) return false;
  const auto still = [fixed](const Pose& a, const Pose& b) {
    if (!Quiet(a,b,fixed,true)) return false;
    double dot = 0, d2 = 0;
    for (int i=0; i<4; ++i) dot += double(a.orientation[i])*b.orientation[i];
    for (int i=0; i<3; ++i) {
      const double d = double(a.position[i]) - b.position[i];
      d2 += d*d;
    }
    return dot*dot >= 0.9999975 && d2 <= 6.25e-8;
  };
  if (next.display_time - pdt >= period+period/2+period/4) {
    if (!queued || queued->serial <= next.serial || queued->serial > head.serial ||
        queued->display_time <= next.display_time || queued->display_time > head.display_time ||
        queued->display_time - next.display_time < period/2 ||
        queued->display_time - next.display_time > period*3/2 ||
        !still(shown,*queued) || !still(next,*queued) || !still(*queued,head)) return false;
  }
  return still(shown,next) && still(next,head) && still(shown,head);
}
// With a four-publication horizon a single delayed runtime wake can make
// two successive images due together. The next shortened tick then has
// no image. Prefer the actual fourth publication when it is the next
// completed stereo pair. This uses the application's own pose serial,
// never a rewritten prediction or a surrogate image.
template<class Pose>
inline bool FourthPair(int64_t pdt, int64_t t, uint64_t shown_id, uint64_t id,
                       const Pose& shown, const Pose& next, const Pose& head,
                       const Pose* alternative = nullptr, bool compressed = false,
                       bool guided_fifth = false) {
  if (!shown_id || id <= shown_id || id-shown_id != 1 || !shown.serial ||
      next.serial <= shown.serial || next.serial-shown.serial != 1 ||
      head.serial <= next.serial || head.serial-next.serial != (guided_fifth ? 5u : 4u) ||
      t < 27000000 || t > 28500000 || pdt <= 0 || shown.display_time <= 0 ||
      next.display_time <= shown.display_time || next.display_time-shown.display_time > t*3 ||
      head.display_time <= next.display_time || head.display_time-next.display_time > t*6 ||
      next.display_time < pdt-2*t || next.display_time > pdt+t+t/2) return false;
  // The script can have five periods of prediction after loading.
  // Never allow the compressed or turning exceptions for this horizon.
  if (guided_fifth && (!Quiet(shown,next) || !Quiet(next,head) || !Quiet(shown,head)))
    return false;
  // Reject invalid tracking, changes of space/focus and sudden head
  // motion. Bound both the actual adjacent step and the four-step span.
  const auto within = [](const Pose& a, const Pose& b, double cos2, double max_d2) {
    if (!a.valid || !b.valid || !a.position_valid || !b.position_valid ||
        !a.position_tracked || !b.position_tracked ||
        a.space_epoch != b.space_epoch || a.recenter_requests != b.recenter_requests ||
        a.session_changes != b.session_changes || a.session_state != b.session_state) return false;
    double dot=0, d2=0;
    for (int j=0;j<4;++j) dot += double(a.orientation[j])*b.orientation[j];
    for (int j=0;j<3;++j) {
      const double d=double(a.position[j])-b.position[j];
      d2 += d*d;
    }
    return dot*dot>=cos2 && dot*dot<=1.00001 && d2<=max_d2;
  };
  // After successive short wakes on both clocks, a monotonic turn may put
  // the fourth pair over one tick ahead. Only use the consecutive ready
  // image if its rotation is closer to the latest pose by at least half
  // the squared chord of this step. Reject reversals, space changes and
  // short / long camera steps. No extension of the 1.5 T time bound.
  if (compressed && !alternative && next.display_time>=pdt+t &&
      next.display_time-shown.display_time>=t/2 &&
      next.display_time-shown.display_time<=t+t/2 &&
      head.display_time-next.display_time<=3*t+t/8 &&
      within(shown,next,0.992404,0.0004) && within(next,head,0.982963,0.0009) &&
      within(shown,head,0.953154,0.0016)) {
    const auto distance=[](const Pose& a, const Pose& b) {
      double dot=0;
      for(int j=0;j<4;++j) dot+=double(a.orientation[j])*b.orientation[j];
      return 1.0-dot*dot;
    };
    const double step=distance(shown,next);
    if (step>0 && distance(next,head)+0.5*step<distance(shown,head)) return true;
  }
  if (!within(shown,next,0.99931,0.000225)) return false;
  if (within(next,head,0.99726,0.0009)) return true;
  // At the start of a turn the furthest prediction can be far away
  // although both available samples are close to the last displayed
  // pose. Only for a due frame, bound the actual choice between neighbours
  // and retain the original tracking and space checks through the head.
  return alternative && next.display_time <= pdt && next.display_time >= pdt-t-t/2 &&
      alternative->serial > next.serial && alternative->serial-next.serial == 1 &&
      alternative->display_time > next.display_time &&
      alternative->display_time-next.display_time <= t+t/2 &&
      alternative->display_time <= head.display_time &&
      ((Quiet(next,*alternative) && within(shown,*alternative,0.99931,0.000225)) ||
       // A turn beginning on the newer sample. Use the smaller
       // consecutive step (already bounded to 3 degrees / 15 mm)
       // when skipping would rotate the view through both steps.
       (!within(next,*alternative,0.999924,0.0004) &&
        within(next,*alternative,0.995135,0.0004) &&
        within(shown,*alternative,0.992404,0.000625))) &&
      // within compares the squared quaternion dot, cos^2(angle/2).
      // Bound only this longer, three-publication span at 30 deg / 50 mm.
      within(*alternative,head,0.933013,0.0025);
}

// After a succession of missed publications the first new image can
// arrive a whole pair before its intended time. Do not start a fresh
// sequence with a speculative rescue. A continuous run never waits.
template<class Pose>
inline bool Reprime(int64_t pdt, int64_t t, const Pose& shown, const Pose& next, const Pose& head) {
  return t >= 27000000 && t <= 28500000 && pdt > 0 && shown.serial && shown.valid &&
      shown.display_time > 0 && shown.display_time < pdt-3*t &&
      next.valid && head.valid && next.serial > shown.serial && next.serial-shown.serial >= 4 &&
      head.serial > next.serial && head.serial-next.serial == 3 &&
      next.display_time >= pdt+t/2 && next.display_time <= pdt+t+t/2 &&
      Quiet(shown,next) && Quiet(next,head);
}
// A single uneven runtime step can make two consecutive game frames
// due together. Keep the newer one for the next tick only when neither
// frame would be over 1.25 periods late (1.5 if all poses are still).
// With timestamps on opposite sides of the due instant the two
// targets can span more than 1.5 periods even though each meets its
// deadline. Require the same stillness for this case. A backlog,
// serial gap, recenter or turn takes newest.
template<class Pose>
inline bool Adjacent(int64_t pdt, int64_t period, uint64_t shown_id, uint64_t a_id, uint64_t b_id,
                     const Pose& shown, const Pose& a, const Pose& b, const Pose& head, bool fixed = false,
                     bool require_still = false) {
  if (period <= 0 || pdt <= 0 || !shown_id || a_id <= shown_id || b_id <= a_id ||
      a_id - shown_id != 1 || b_id - a_id != 1 ||
      shown.display_time <= 0 || shown.display_time >= a.display_time ||
      a.display_time >= b.display_time || b.display_time > head.display_time ||
      a.display_time < pdt - period - period/2 || b.display_time < pdt - period/2 ||
      b.display_time >= pdt + period/2 ||
      a.serial == shown.serial || a.serial == b.serial) return false;
  const bool still = require_still || a.display_time < pdt - period - period/4 || b.display_time < pdt - period/4 ||
                     b.display_time - a.display_time > period + period/2;
  return Quiet(shown,a,fixed,still) && Quiet(a,b,fixed,still) && Quiet(a,head,fixed,still) &&
         Quiet(b,head,fixed,still) && Quiet(shown,head,fixed,still) && Quiet(shown,b,fixed,still);
}
// At a four-pair horizon a late producer can still have two complete
// intervals of camera history ahead of display. Retain just the oldest
// of three pending publications. Each subsequent late start must reduce
// its age, otherwise abandon the extra backlog and return to latest.
template<class Pose>
inline bool BridgeThree(uint64_t consumed, uint64_t seq, int64_t now, int64_t t,
                        int64_t a, int64_t b, int64_t c, int64_t previous_age,
                        const Pose& used, const Pose& first, const Pose& second, const Pose& last) {
  if (!consumed || seq<=consumed || seq-consumed!=3 || t<27000000 || t>28500000 ||
      a<=0 || a>=b || b>=c || c>now || now-a>2*t+t/2 || now-c>3*t/4 ||
      (previous_age && now-a+t/32>=previous_age)) return false;
  const auto step=[t](const Pose& x,const Pose& y) {
    return x.serial && y.serial>x.serial && y.serial-x.serial==1 &&
        x.display_time>0 && y.display_time>x.display_time &&
        y.display_time-x.display_time>=t*3/4 && y.display_time-x.display_time<=t*5/4 &&
        Quiet(x,y,false,false,true);
  };
  return step(used,first) && step(first,second) && step(second,last);
}
// Use one missed camera start only when both publications are real,
// contiguous and well ahead. Do not carry debt through a tracking loss,
// a large movement, a lead adjustment or a gap of more than one tick.
// The ready-image selector remains newest eligible, independently.
template <class Pose>
inline bool CanRecover(uint64_t consumed, uint64_t seq, int64_t now,
                       int64_t prev_ns, int64_t pub_ns, int64_t period,
                       const Pose& used, const Pose& prev, const Pose& latest, bool fixed = false,
                       bool fourth = false) {
  if (!consumed || seq <= consumed || seq - consumed != 2 || !prev_ns ||
      period <= 0 || now < pub_ns || pub_ns <= prev_ns ||
      now - prev_ns > 2*period + period/8 || now - pub_ns > period + period/8 ||
      !prev.valid || !latest.valid || !used.valid ||
      (!fixed && (!prev.position_tracked || !latest.position_tracked || !used.position_tracked)) ||
      !prev.position_valid || !latest.position_valid ||
      !prev.serial || prev.serial == latest.serial || prev.serial == used.serial)
    return false;
  // A recenter or focus change invalidates the comparison even when
  // coordinate values happen to match.
  const auto sameSpace = [&](const Pose& a) {
    return a.space_epoch == latest.space_epoch &&
           a.recenter_requests == latest.recenter_requests &&
           a.session_changes == latest.session_changes &&
           a.session_state == latest.session_state;
  };
  if (!sameSpace(used) || !sameSpace(prev)) return false;
  const auto contiguous = [period](int64_t delta) {
    return delta >= period * 3 / 4 && delta <= period * 5 / 4;
  };
  const int64_t first = prev.display_time - used.display_time;
  const int64_t second = latest.display_time - prev.display_time;
  // With four driving periods of prediction, the previous publication
  // can still be rendered when a producer stall lasts two ticks. Consume
  // exactly one real intermediate pose, never carry multi-frame debt.
  // Two consecutive short locates may span only one pair period.
  // Keep a fresh intermediate sample when the wall clock agrees.
  if (fourth && !fixed && period>=27000000 && period<=28500000 &&
      now-prev_ns<=period && now-pub_ns<=period/2 && pub_ns-prev_ns<=3*period/4 &&
      first>=period/2 && first<=3*period/4 && second>=period/2 && second<=3*period/4 &&
      prev.serial>used.serial && prev.serial-used.serial==1 &&
      latest.serial>prev.serial && latest.serial-prev.serial==1 &&
      Quiet(used,prev) && Quiet(prev,latest) && Quiet(used,latest)) return true;
  const bool extended=now-prev_ns > period + 3*period/4 || now-pub_ns > 3*period/4;
  const auto nearStep=[period](int64_t dt) {
    return dt>=3*period/4-250000 && dt<=5*period/4+250000;
  };
  if (fourth && !fixed && period>=27000000 && period<=28500000 &&
      nearStep(first) && nearStep(second) &&
      prev.serial>used.serial && prev.serial-used.serial==1 &&
      latest.serial>prev.serial && latest.serial-prev.serial==1) {
    // Apply the same two adjacent comparisons at both ages. Do not
    // reject a shorter delay on the sum of two small steps. Within
    // the original time budget and cadence use the normal gate limits
    // (3 degrees and 15 mm) for BOTH steps. At the extended ages or
    // within 250 us outside the interval require 1.5 degrees and 5 mm.
    const bool normal=!extended && contiguous(first) && contiguous(second);
    if (Quiet(used,prev,false,false,normal) && Quiet(prev,latest,false,false,normal)) return true;
  }
  if (extended) return false;
  if (!contiguous(first) || !contiguous(second)) {
    // The runtime may lengthen one predicted interval and shorten
    // the next. Keep the intermediate publication only if the two
    // steps together are still on cadence. No changes to locate time
    // or pose, and no extra age allowed at the camera gate.
    if (first < period/2 || first > period + period/2 ||
        second < period/2 || second > period + period/2 ||
        first + second < 2*period - period/4 || first + second > 2*period + period/4 ||
        prev.serial <= used.serial || prev.serial - used.serial != 1 ||
        latest.serial <= prev.serial || latest.serial - prev.serial != 1) return false;
    return Quiet(used,prev,fixed,true) && Quiet(prev,latest,fixed,true) && Quiet(used,latest,fixed,true);
  }
  if (fixed || now - prev_ns > period + period/2 || now - pub_ns > period/2)
    return Quiet(used,prev,fixed) && Quiet(prev,latest,fixed) && Quiet(used,latest,fixed);
  float dot = 0, d2 = 0;
  for (int i = 0; i < 4; ++i) dot += prev.orientation[i] * latest.orientation[i];
  for (int i = 0; i < 3; ++i) {
    const float d = prev.position[i] - latest.position[i];
    d2 += d * d;
  }
  return dot * dot >= 0.99931f && d2 <= 0.000225f; // 3 degrees and 15 mm
}
} // namespace quest_sw_recover
