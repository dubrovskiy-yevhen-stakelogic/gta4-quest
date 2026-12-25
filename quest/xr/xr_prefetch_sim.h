// A deterministic simulator of the XR thread's colour image waits, inline (today's CopyToSwapchain) against the
// prefetch after xrEndFrame (xr_prefetch_logic.h: the real Budget / WakeClock / Ticket / CopyDecide / PrefetchDecide /
// Valve). std only, host tests only (quest/xr/tests/xr_prefetch_tests.cpp); quest_xr.cpp never includes it.
//
// Model (an input, not a claim about the runtime): XR frames wake on a grid of `period` (36 Hz under AppSW); a frame
// whose thread is still busy at the next grid point skips to the following one (a "late wake": xrWaitFrame returned
// later). PDT = wake + lead (the runtime lead is an INPUT, 35 or 80 ms: the plan never lets the simulator predict it).
// The swapchain has n images handed out in FIFO order. A released image is on display until a later frame releases a
// new one; it becomes waitable at that later frame's PDT + ret_off + jitter (uniform [0, jitter], own xorshift so MSVC
// STL and libc++ agree) - "image return = display - lead" read on the app's clock: the return trails the replacing
// frame's wake by lead + ret_off. A frame with a new pair copies at wake + copy_at (its image calls: acquire_cost /
// wait_cost CPU each, the wait itself until the image is returned), then copy_cost, then end_cost to the return of
// xrEndFrame; prefetch mode then runs the after-EndFrame decision with the clamp(wake + interval - 2 ms - now, 1..20 ms)
// budget. Outputs per run: the image part of the copy phase (acquire + wait inside the frame), xrEndFrame - wake, the
// prefetch block before xrWaitFrame, late wakes, waits / timeouts / valve trips, and the invariants (at most one image
// held by the app, no wait on a waited ticket).
#pragma once

#include "xr_prefetch_logic.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace quest_xrpf_sim {

struct Params {
  int64_t period_ns = 27777778;
  int64_t lead_ns = 35000000;
  int n_images = 3;
  int64_t ret_off_ns = 0;
  int64_t ret_jitter_ns = 0;
  int repeat_pct = 0;              // XR frames without a new pair (%)
  int64_t copy_at_ns = 300000;     // wake -> the copy's image calls
  int64_t acquire_cost_ns = 0;     // CPU of xrAcquireSwapchainImage
  int64_t wait_cost_ns = 0;        // CPU of xrWaitSwapchainImage beyond the block
  int64_t copy_cost_ns = 150000;   // record + submit + release
  int64_t end_cost_ns = 450000;    // layers + xrEndFrame
  int mode = 0;                    // 0 inline (today), 1 prefetch
  int frames = 2000;
  uint32_t seed = 1;
};

struct Result {
  int frames = 0, new_images = 0, copy_failed = 0, late_wakes = 0, max_outstanding = 0;
  uint32_t waits = 0, timeouts = 0, done = 0, acquires = 0, used = 0, finish = 0, today = 0, held = 0, rewait = 0,
           valve_trips = 0, valve_frames = 0;
  std::vector<double> copy_ms;   // per frame with a new pair: the image part of the copy phase (-1: no copy)
  std::vector<double> end_ms;    // per frame: xrEndFrame return - wake
  std::vector<double> block_ms;  // per prefetch: its block after xrEndFrame
  double CopyMean() const { return Mean(copy_ms); }
  double CopyPct(double p) const { return Pct(copy_ms, p); }
  double EndMean() const { return Mean(end_ms); }
  double BlockMean() const { return Mean(block_ms); }
  double BlockMax() const { return block_ms.empty() ? 0.0 : *std::max_element(block_ms.begin(), block_ms.end()); }
  static double Mean(const std::vector<double>& v) {
    double s = 0.0;
    int n = 0;
    for (double x : v)
      if (x >= 0.0) {
        s += x;
        ++n;
      }
    return n ? s / n : 0.0;
  }
  static double Pct(const std::vector<double>& v, double p) {
    std::vector<double> t;
    for (double x : v)
      if (x >= 0.0) t.push_back(x);
    if (t.empty()) return 0.0;
    std::sort(t.begin(), t.end());
    int k = int(std::clamp(p, 0.0, 100.0) * 0.01 * double(t.size()) + 0.999999) - 1;
    return t[size_t(std::clamp(k, 0, int(t.size()) - 1))];
  }
};

class Rng {
 public:
  explicit Rng(uint32_t s) : s_(s ? s : 1u) {}
  uint32_t Next() {
    s_ ^= s_ << 13;
    s_ ^= s_ >> 17;
    s_ ^= s_ << 5;
    return s_;
  }

 private:
  uint32_t s_;
};

inline Result Run(const Params& p) {
  using namespace quest_xrpf;
  constexpr int64_t kNever = INT64_MAX / 4;
  struct Img {
    int64_t free_at = 0;  // waitable from (kNever while on display)
    bool app = false;     // acquired by the app, not released
  };
  std::vector<Img> img(size_t(std::max(p.n_images, 1)));
  const int n = int(img.size());
  int next_acq = 0, on_display = -1, today_acq = -1;
  Rng rng_new(p.seed), rng_ret(p.seed * 2654435761u + 7u);
  WakeClock clk;
  Ticket tk;
  Valve valve;
  Result res;
  const auto outstanding = [&]() {
    int k = 0;
    for (const Img& i : img) k += i.app ? 1 : 0;
    return k;
  };
  const auto acquire = [&](int64_t* now) {
    const int i = next_acq;
    next_acq = (next_acq + 1) % n;
    img[size_t(i)].app = true;
    *now += p.acquire_cost_ns;
    res.max_outstanding = std::max(res.max_outstanding, outstanding());
    return i;
  };
  // A wait of image i at *now with `timeout`: true = waited (*now = its end), false = timed out (*now += timeout).
  const auto wait = [&](int i, int64_t* now, int64_t timeout) {
    const int64_t f = img[size_t(i)].free_at;
    if (f <= *now + timeout) {
      *now = std::max(*now, f) + p.wait_cost_ns;
      return true;
    }
    *now += timeout + p.wait_cost_ns;
    return false;
  };
  int64_t w = p.period_ns;
  for (int k = 0; k < p.frames; ++k) {
    clk.Observe(w, p.period_ns);
    const int64_t pdt = w + p.lead_ns;
    const bool new_pair = int(rng_new.Next() % 100u) >= p.repeat_pct;
    int64_t t = w + p.copy_at_ns;
    int released = -1;
    if (new_pair) {
      const int64_t c0 = t;
      bool ok = false;
      int i = -1;
      const int path = CopyDecide(p.mode == 1, tk.state);
      if (path == kCopyWaited) {
        uint32_t idx = 0;
        tk.Take(&idx);
        i = int(idx);
        ok = true;
        ++res.used;
      } else if (path == kCopyFinish) {
        ++res.finish;
        const bool got = wait(int(tk.index), &t, kInlineCapNs);
        if (tk.Waited(got ? kWaitOk : kWaitTimeout)) {
          uint32_t idx = 0;
          tk.Take(&idx);
          i = int(idx);
          ok = true;
        }
      } else {
        if (today_acq < 0) today_acq = acquire(&t);
        if (wait(today_acq, &t, kInlineCapNs)) {
          i = today_acq;
          today_acq = -1;
          ok = true;
          ++res.today;
        }
      }
      res.copy_ms.push_back(double(t - c0) * 1e-6);
      if (ok) {
        t += p.copy_cost_ns;
        released = i;
        ++res.new_images;
      } else {
        ++res.copy_failed;
      }
    }
    t += p.end_cost_ns;
    res.end_ms.push_back(double(t - w) * 1e-6);
    if (released >= 0) {  // the layer names it from this frame's PDT; the image it replaces returns later
      img[size_t(released)].app = false;
      img[size_t(released)].free_at = kNever;
      if (on_display >= 0 && on_display != released) {
        const int64_t jit = p.ret_jitter_ns > 0 ? int64_t(rng_ret.Next() % uint32_t(p.ret_jitter_ns + 1)) : 0;
        img[size_t(on_display)].free_at = pdt + p.ret_off_ns + jit;
      }
      on_display = released;
    }
    if (p.mode == 1) {
      PfIn in;
      in.launch = true;
      in.mode = 1;
      in.valve = valve.Active(t);
      in.swapchain = true;
      in.ticket_state = tk.state;
      in.today_acquired = today_acq >= 0;
      const int act = PrefetchDecide(in);
      if (act == kPfValve) ++res.valve_frames;
      if (act == kPfHeld) ++res.held;
      if (PfWaits(act)) {
        const int64_t b0 = t;
        const int64_t deadline = t + Budget(clk.last, clk.interval, t);
        if (act == kPfAdopt) {
          tk.Adopt(uint32_t(today_acq), 0);
          today_acq = -1;
        }
        if (tk.NextCall() == 1) {
          tk.Acquired(true, uint32_t(acquire(&t)), 0);
          ++res.acquires;
        }
        if (tk.NextCall() == 2) {
          const int64_t t0 = t;
          const bool got = wait(int(tk.index), &t, std::max<int64_t>(deadline - t, 0));
          ++res.waits;
          if (!got) ++res.timeouts;
          if (tk.Waited(got ? kWaitOk : kWaitTimeout)) ++res.done;
          if (valve.NoteWait(t, got ? kWaitOk : kWaitTimeout, LateWait(t0, t, clk.NextWake())) != Valve::kNoteNone)
            ++res.valve_trips;
        } else {
          ++res.rewait;
        }
        res.block_ms.push_back(double(t - b0) * 1e-6);
      }
    }
    int64_t next = w + p.period_ns;
    while (next < t) {
      next += p.period_ns;
      ++res.late_wakes;
    }
    w = next;
    ++res.frames;
  }
  return res;
}

}  // namespace quest_xrpf_sim
