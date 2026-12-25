// SWB: the AppSW budget and a shake instrument from our own side. Two 5 s lines of quest_xr.cpp (xr_appsw_presenter.inc
// Sw2Report):
//
//   "appsw budget:" what one RENDERED pair costs on the GPU (kgsl busy x wall / guest presents) against what the pacer's
//                   "cost gpu" divides by (shown new pairs: a rendered pair that is dropped costs GPU but is not in the
//                   denominator), our own AppSW passes (MV pass on the XR thread, depth downsample on the recorder; GPU
//                   timestamps), and why rendered pairs were not shown (colour image waits that failed = the runtime held
//                   every image of the chain; no new slot = the game's pair was not ready).
//   "appsw shake:" what the player sees, per XR frame with AppSW live: the CONTENT step of the shown pair against the
//                   previous shown pair in display periods (0 = a repeat: frozen content, the compositor warps an old
//                   pair; 1 = smooth; >= 2 = a jump over pairs that were never shown) and the shown pair's pose age
//                   (pdt - the display time it was rendered for; > half a period = content made for an earlier slot).
//                   Per-second rates, the freeze+jump doublets (a repeat followed by a jump: the visible stutter),
//                   events per wall second, smooth run lengths and the last 36 frames as text.
//
// Measurement only: nothing here changes a decision. std only; host test quest/xr/tests/xr_swb_tests.cpp
// (bash quest/xr/tests/run_xr_swb_tests.sh).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace quest_swb {

constexpr int64_t kMsNs = 1000000;
constexpr int64_t kSecNs = 1000000000;

// The display period from the pdt steps: the most frequent step (1 ms tolerance) of the last kRing steps in 5..60 ms.
// A missed XR slot (2 periods) or a 72 Hz moment does not move it.
struct PeriodTracker {
  static constexpr int kRing = 32;
  int64_t d[kRing] = {};
  int n = 0, next = 0;
  void Add(int64_t step_ns) {
    if (step_ns < 5 * kMsNs || step_ns > 60 * kMsNs) return;
    d[next] = step_ns;
    next = (next + 1) % kRing;
    if (n < kRing) ++n;
  }
  // 0 = no step yet
  int64_t Period() const {
    int best = 0;
    int64_t best_v = 0;
    for (int i = 0; i < n; ++i) {
      int c = 0;
      int64_t sum = 0;
      for (int j = 0; j < n; ++j)
        if (d[j] > d[i] - kMsNs && d[j] < d[i] + kMsNs) {
          ++c;
          sum += d[j];
        }
      if (c > best || (c == best && sum / c < best_v)) {
        best = c;
        best_v = sum / c;
      }
    }
    return best_v;
  }
};

// Steps between two times in periods, rounded to the nearest (half up).
inline int64_t Steps(int64_t dt_ns, int64_t period_ns) {
  if (period_ns <= 0) return 0;
  if (dt_ns >= 0) return (dt_ns + period_ns / 2) / period_ns;
  return -((-dt_ns + period_ns / 2) / period_ns);
}

// One symbol per shown XR frame.
enum Sym : char {
  kSmooth = '.',  // new pair, content step 1, pose age <= T/2
  kRepeat = 'R',  // the same pair again (content step 0)
  kSkip = 'S',    // new pair, content step >= 2 (step - 1 pairs never shown)
  kLate = 'L',    // new pair, content step 1, but made for an earlier slot (age > T/2)
  kBack = 'B',    // new pair older than the previous shown one (should never happen)
  kFirst = '-',   // the first frame after a reset of the history (no previous)
};

struct AgeWin {  // a small exact window (5 s at 36 Hz = 180; at 72 Hz the first 512)
  static constexpr int kCap = 512;
  float v[kCap] = {};
  int n = 0;
  uint32_t all = 0;
  double max = 0.0;
  void Add(double x) {
    if (all == 0 || x > max) max = x;
    ++all;
    if (n < kCap) v[n++] = float(x);
  }
  double Pct(int p) {
    if (!n) return 0.0;
    const int k = std::clamp(int((int64_t(n) * p + 99) / 100) - 1, 0, n - 1);
    std::nth_element(v, v + k, v + n);
    return v[k];
  }
  void Reset() {
    n = 0;
    all = 0;
    max = 0.0;
  }
};

struct Shake {
  static constexpr int kTail = 36;   // 1 s at 36 Hz
  static constexpr int kSecs = 8;    // event buckets per wall second of the window
  // history (kept across the 5 s windows)
  bool have_prev = false;
  int64_t prev_pdt = 0, prev_content = 0;
  char prev_sym = 0;
  uint32_t run = 0;  // smooth frames since the last event
  PeriodTracker period;
  char tail[kTail] = {};
  int tail_n = 0, tail_next = 0;
  // the window
  int64_t win_t0 = 0;  // pdt of the window's first frame
  uint32_t frames = 0, smooth = 0, repeats = 0, skips = 0, lost = 0, late = 0, back = 0, first = 0;
  uint32_t stale = 0;     // any shown frame with age > T/2 (repeats included)
  uint32_t doublets = 0;  // a repeat followed by a skip
  uint32_t xr_miss = 0;   // the XR loop itself stepped >= 2 periods
  uint32_t events = 0;    // frames that are not smooth (first excluded)
  uint32_t runs[4] = {};  // smooth run lengths closed by an event: 0-2, 3-8, 9-35, 36+
  uint32_t sec[kSecs] = {};
  int secs_seen = 0;
  AgeWin age_new, age_rep;

  // pdt: the XR frame's predictedDisplayTime; content: the display time the shown pair was rendered for (XrTime ns);
  // new_image: this frame shows a pair it did not show before. Returns the frame's symbol.
  Sym Note(int64_t pdt, int64_t content, bool new_image) {
    if (have_prev) period.Add(pdt - prev_pdt);
    const int64_t T = period.Period();
    Sym s = kSmooth;
    if (!have_prev || T <= 0) {
      s = kFirst;
    } else {
      const int64_t cstep = new_image ? Steps(content - prev_content, T) : 0;
      const int64_t age = pdt - content;
      if (Steps(pdt - prev_pdt, T) >= 2) ++xr_miss;
      if (!new_image || cstep == 0) {
        s = kRepeat;
      } else if (cstep < 0) {
        s = kBack;
      } else if (cstep >= 2) {
        s = kSkip;
        lost += uint32_t(std::min<int64_t>(cstep - 1, 1000));
      } else if (age > T / 2) {
        s = kLate;
      }
      if (age > T / 2) ++stale;
    }
    if (T > 0 && have_prev) (new_image ? age_new : age_rep).Add(double(pdt - content) * 1e-6);
    // counters
    if (frames == 0) win_t0 = pdt;
    ++frames;
    switch (s) {
      case kSmooth: ++smooth; break;
      case kRepeat: ++repeats; break;
      case kSkip: ++skips; if (prev_sym == kRepeat) ++doublets; break;
      case kLate: ++late; break;
      case kBack: ++back; break;
      case kFirst: ++first; break;
    }
    if (s == kSmooth) {
      ++run;
    } else if (s != kFirst) {
      ++events;
      ++runs[run <= 2 ? 0 : run <= 8 ? 1 : run <= 35 ? 2 : 3];
      run = 0;
      const int64_t k = (pdt - win_t0) / kSecNs;
      if (k >= 0 && k < kSecs) ++sec[k];
    }
    if (frames) {
      const int64_t k = (pdt - win_t0) / kSecNs;
      if (k >= 0 && k < kSecs) secs_seen = std::max(secs_seen, int(k) + 1);
    }
    tail[tail_next] = char(s);
    tail_next = (tail_next + 1) % kTail;
    if (tail_n < kTail) ++tail_n;
    have_prev = true;
    prev_pdt = pdt;
    if (new_image || s == kFirst) prev_content = content;
    prev_sym = char(s);
    return s;
  }
  // The history ends (AppSW off, session change): the next frame is a first frame again.
  void Break() {
    have_prev = false;
    prev_sym = 0;
    run = 0;
  }
  // The window (keeps the history, the period and the tail).
  void ResetWindow() {
    frames = smooth = repeats = skips = lost = late = back = first = stale = doublets = xr_miss = events = 0;
    for (uint32_t& r : runs) r = 0;
    for (uint32_t& k : sec) k = 0;
    secs_seen = 0;
    win_t0 = 0;
    age_new.Reset();
    age_rep.Reset();
  }
  // The last kTail symbols, oldest first.
  void Tail(char* out, int size) const {
    int k = 0;
    const int start = tail_n < kTail ? 0 : tail_next;
    for (int i = 0; i < tail_n && k < size - 1; ++i) out[k++] = tail[(start + i) % kTail];
    if (size > 0) out[k] = 0;
  }
};

inline double Per(uint32_t n, double seconds) { return seconds > 0.0 ? double(n) / seconds : 0.0; }

// "frames N (x/s) T ms | smooth P% | stale ... | ..." (without the tag). Does not reset.
inline int FormatShake(char* out, size_t size, Shake& s, double seconds) {
  const int64_t T = s.period.Period();
  char secs[96] = {};
  int k = 0;
  uint32_t emax = 0;
  for (int i = 0; i < s.secs_seen && i < Shake::kSecs; ++i) {
    k += std::snprintf(secs + k, sizeof(secs) - size_t(k), "%s%u", i ? " " : "", s.sec[i]);
    emax = std::max(emax, s.sec[i]);
    if (k >= int(sizeof(secs)) - 8) break;
  }
  char tail[Shake::kTail + 1];
  s.Tail(tail, sizeof(tail));
  const uint32_t judged = s.frames - s.first;
  return std::snprintf(
      out, size,
      "frames %u (%.1f/s) T %.2f ms | smooth %.1f%% | stale %.2f/s (age > T/2; repeats %.2f/s late-new %.2f/s) | "
      "skips %.2f/s (pairs never shown %.2f/s) back %u xr_miss %u | freeze+jump %.2f/s | events/s [%s] max %u | "
      "smooth runs 0-2 %u 3-8 %u 9-35 %u 36+ %u (now %u) | age ms new n=%u p50 %.2f p90 %.2f max %.2f; repeat n=%u "
      "p50 %.2f p90 %.2f max %.2f | tail %s",
      s.frames, Per(s.frames, seconds), double(T) * 1e-6, judged ? 100.0 * s.smooth / judged : 0.0,
      Per(s.stale, seconds), Per(s.repeats, seconds), Per(s.late, seconds), Per(s.skips, seconds),
      Per(s.lost, seconds), s.back, s.xr_miss, Per(s.doublets, seconds), secs, emax, s.runs[0], s.runs[1], s.runs[2],
      s.runs[3], s.run, s.age_new.all, s.age_new.Pct(50), s.age_new.Pct(90), s.age_new.max, s.age_rep.all,
      s.age_rep.Pct(50), s.age_rep.Pct(90), s.age_rep.max, tail);
}

// ---- budget ----
struct Budget {
  double busy_sum = 0.0;  // kgsl busy % samples (the pacer's 250 ms sampler)
  uint32_t busy_n = 0;
  uint32_t shown_new = 0;   // XR frames that showed a new pair (live or not)
  uint32_t xr_frames = 0;
  uint32_t wait_fail = 0;   // colour image waits that failed (one chain, two chains, D3 prefetch had none)
  uint32_t no_new = 0;      // XR frames with no ready slot
  void Reset() { *this = Budget(); }
};
struct PassUs {  // our own AppSW passes, GPU timestamps (us)
  double mv_p50 = 0.0, mv_p95 = 0.0;
  uint32_t mv_n = 0;
  double depth_p50 = 0.0, depth_p95 = 0.0;
  uint32_t depth_n = 0;
};
struct BudgetOut {
  double busy_pct = -1.0;      // < 0: no sample
  double rendered_per_s = 0.0, shown_per_s = 0.0, lost_per_s = 0.0;
  double gpu_rendered_ms = -1.0, gpu_shown_ms = -1.0;  // GPU ms per rendered / per shown pair (< 0: unknown)
  double ours_ms = 0.0;        // (mv p50 x mv share + depth p50) per rendered pair
};
// rendered: guest presents in the window. The MV pass runs once per SHOWN new pair (the XR thread's copy), the depth
// downsample once per rendered pair (the recorder), so our cost per rendered pair = depth + mv x shown / rendered.
inline BudgetOut MakeBudget(const Budget& b, const PassUs& p, uint32_t rendered, double seconds) {
  BudgetOut o;
  if (seconds <= 0.0) return o;
  o.rendered_per_s = double(rendered) / seconds;
  o.shown_per_s = double(b.shown_new) / seconds;
  o.lost_per_s = std::max(0.0, o.rendered_per_s - o.shown_per_s);
  if (b.busy_n) {
    o.busy_pct = b.busy_sum / b.busy_n;
    if (o.rendered_per_s > 0.5) o.gpu_rendered_ms = o.busy_pct * 10.0 / o.rendered_per_s;
    if (o.shown_per_s > 0.5) o.gpu_shown_ms = o.busy_pct * 10.0 / o.shown_per_s;
  }
  const double mv_share = rendered ? std::min(1.0, double(p.mv_n) / double(rendered)) : 0.0;
  o.ours_ms = (p.mv_p50 * mv_share + (p.depth_n ? p.depth_p50 : 0.0)) * 1e-3;
  return o;
}
inline int FormatBudget(char* out, size_t size, const Budget& b, const PassUs& p, uint32_t rendered, double seconds,
                        bool live) {
  const BudgetOut o = MakeBudget(b, p, rendered, seconds);
  char busy[32], gr[32], gs[32];
  if (o.busy_pct >= 0.0) std::snprintf(busy, sizeof(busy), "%.1f%%", o.busy_pct); else std::snprintf(busy, sizeof(busy), "na");
  if (o.gpu_rendered_ms >= 0.0) std::snprintf(gr, sizeof(gr), "%.2f", o.gpu_rendered_ms); else std::snprintf(gr, sizeof(gr), "na");
  if (o.gpu_shown_ms >= 0.0) std::snprintf(gs, sizeof(gs), "%.2f", o.gpu_shown_ms); else std::snprintf(gs, sizeof(gs), "na");
  return std::snprintf(
      out, size,
      "appsw %s | kgsl busy %s | rendered %.2f/s -> gpu %s ms per rendered pair | shown new %.2f/s -> %s ms per shown "
      "pair (the pacer's 'cost gpu' basis) | rendered not shown %.2f/s | ours: mv pass p50 %.0f p95 %.0f us n %u, depth "
      "downsample p50 %.0f p95 %.0f us n %u = %.2f ms per rendered pair | why not shown: colour wait fail %.2f/s, no new "
      "slot %.2f/s | xr frames %.1f/s",
      live ? "live" : "off", busy, o.rendered_per_s, gr, o.shown_per_s, gs, o.lost_per_s, p.mv_p50, p.mv_p95, p.mv_n,
      p.depth_p50, p.depth_p95, p.depth_n, o.ours_ms, Per(b.wait_fail, seconds), Per(b.no_new, seconds),
      Per(b.xr_frames, seconds));
}

}  // namespace quest_swb
