// The pure logic of the XR-2 in-flight latch. std only (host test: quest/xr/tests/xr_inflight_tests.cpp); the XR
// thread's part is quest/xr/xr_inflight_presenter.inc.
//
// The ceiling it removes (AppSW P2 alone): with AppSW the runtime runs the XR loop at 36 Hz and only ~27.7 NEW
// images/s reached the display at L0 (game 33.9 fps) and L1 (game 36.1) alike. Frame() polls the previous XR-2
// submit's fence_ once; still pending (it queues behind the game's GPU work, ~97 % busy) = "copy busy": no slot is
// taken, the layer re-shows the old swapchain image, and on the next frame the newest ready slot wins
// (TakeNewestSlot), so the image published in between is never shown. At 72 Hz a busy frame only delays a take by 13.9
// ms; at 36 Hz a fence pending ~25 ms after its submit costs a whole 27.78 ms slot + one game image (~27 % of copies,
// ~7.7/s): new/s = 36 - busy/s - no_new/s ~= 27.7. Exact frame identity in every 5 s window: XR frames = shown + copy
// busy + no new slot.
//
// The latch: up to N (2 / 3) XR-2 submits in flight, each a Record {fence, held ring slot}. A frame reaps every
// signalled record (returns its slot) and takes a new slot whenever ONE record is free; it skips only when all N are
// pending ("full", counted as copy busy). N = 1 is exactly today's gate (one record = fence_ + copy_slot_ +
// copy_pending_). The in-order XR queue keeps the copies in order; a slot stays kReading until its own fence
// signalled, so every command buffer keyed by the slot (plan-A copy, P2 pass) is never resubmitted while pending.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace quest_xr2 {

constexpr int kMaxRecords = 3;

// debug.gta4.xr_inflight (launch: read once when the XR session is created):
//   unset / "" / "0" / not starting with a digit -> 0: today's single fence_ gate, no "XR inflight" line (HEAD exactly);
//   "1" -> today's gate + the "XR inflight" line (the A/B control: fence latency, dropped images, full frames);
//   "2" / "3" -> the latch with 2 / 3 XR-2 submits in flight (+ the line); larger values -> 3.
inline int ParseInflight(const char* text) {
  if (!text || text[0] < '0' || text[0] > '9') return 0;
  const long v = std::strtol(text, nullptr, 10);
  return int(std::clamp<long>(v, 0, kMaxRecords));
}

enum Refuse : int { kRefuseNone = 0, kRefuseG3, kRefuseTopo2, kRefuseFence };
inline const char* RefuseName(int why) {
  switch (why) {
    case kRefuseG3: return "debug.gta4.xr_g3 != 0 (G3 has its own XR-2 target logic)";
    case kRefuseTopo2: return "xr_appsw_topo 2 (the a6 colour copy shares fence_)";
    case kRefuseFence: return "vkCreateFence failed";
    default: return "";
  }
}

struct Resolved {
  int records = 1;      // XR-2 submits in flight (1 = today's gate)
  bool stats = false;   // the "XR inflight" line (prop >= 1)
  int refused = kRefuseNone;
};
// wanted: ParseInflight; g3_mode: debug.gta4.xr_g3 (launch); appsw_mode / topo: M29L().appsw after its resolve.
inline Resolved ResolveInflight(int wanted, int g3_mode, int appsw_mode, int appsw_topo) {
  Resolved r;
  r.stats = wanted >= 1;
  if (wanted >= 2) {
    if (g3_mode != 0) {
      r.refused = kRefuseG3;
    } else if (appsw_mode != 0 && appsw_topo == 2) {
      r.refused = kRefuseTopo2;
    } else {
      r.records = std::min(wanted, kMaxRecords);
    }
  }
  return r;
}

struct Record {
  bool pending = false;
  int slot = -1;          // the ring slot this copy holds (kReading) until its fence signalled
  int64_t submit_ns = 0;  // CPU time of the vkQueueSubmit
  uint64_t seq = 0;       // submission order (1, 2, ...)
};

class Ring {
 public:
  void Init(int n) {
    n_ = std::clamp(n, 1, kMaxRecords);
    for (Record& r : rec_) r = Record{};
    seq_ = 0;
  }
  int Size() const { return n_; }
  int Pending() const {
    int k = 0;
    for (int i = 0; i < n_; ++i) k += rec_[i].pending ? 1 : 0;
    return k;
  }
  // A record a new copy may use (the lowest free index), -1 when all n are pending.
  int FreeRecord() const {
    for (int i = 0; i < n_; ++i)
      if (!rec_[i].pending) return i;
    return -1;
  }
  bool Full() const { return FreeRecord() < 0; }
  // The pending record submitted first, -1 when none.
  int Oldest() const {
    int best = -1;
    for (int i = 0; i < n_; ++i)
      if (rec_[i].pending && (best < 0 || rec_[i].seq < rec_[best].seq)) best = i;
    return best;
  }
  // Record r (free) now carries the copy of `slot` submitted at now_ns. false: r is not a free record (nothing done).
  bool Submit(int r, int slot, int64_t now_ns) {
    if (r < 0 || r >= n_ || rec_[r].pending) return false;
    rec_[r].pending = true;
    rec_[r].slot = slot;
    rec_[r].submit_ns = now_ns;
    rec_[r].seq = ++seq_;
    return true;
  }
  // One poll of every pending record, in submission order: signalled(r) -> true = its fence signalled; then
  // done(r, record, now_ns - submit_ns) and the record is free. Returns how many were freed.
  template <class Signalled, class Done>
  int Reap(int64_t now_ns, Signalled&& signalled, Done&& done) {
    int order[kMaxRecords];
    int k = 0;
    for (int i = 0; i < n_; ++i)
      if (rec_[i].pending) order[k++] = i;
    std::sort(order, order + k, [this](int a, int b) { return rec_[a].seq < rec_[b].seq; });
    int freed = 0;
    for (int j = 0; j < k; ++j) {
      const int r = order[j];
      if (!signalled(r)) continue;
      const Record copy = rec_[r];
      rec_[r].pending = false;
      rec_[r].slot = -1;
      done(r, copy, now_ns - copy.submit_ns);
      ++freed;
    }
    return freed;
  }
  const Record& At(int r) const { return rec_[r]; }

 private:
  Record rec_[kMaxRecords];
  int n_ = 1;
  uint64_t seq_ = 0;
};

// "submit -> first poll that saw the fence signalled" in ms: 0.5 ms bins up to 100 ms + an overflow bin.
class LatHist {
 public:
  static constexpr int kBins = 200;
  static constexpr double kBinMs = 0.5;
  void Add(double ms) {
    if (!(ms >= 0.0)) ms = 0.0;
    const int b = ms >= kBins * kBinMs ? kBins : int(ms / kBinMs);
    ++bins_[b];
    ++n_;
    max_ = std::max(max_, ms);
  }
  uint32_t N() const { return n_; }
  double Max() const { return max_; }
  // The upper edge of the bin where the cumulative share reaches p % (overflow bin: the max). 0 when empty.
  double Percentile(double p) const {
    if (!n_) return 0.0;
    const double want = std::clamp(p, 0.0, 100.0) * 0.01 * double(n_);
    uint32_t cum = 0;
    for (int b = 0; b <= kBins; ++b) {
      cum += bins_[b];
      if (cum > 0 && double(cum) >= want) return b == kBins ? max_ : std::min((b + 1) * kBinMs, max_);
    }
    return max_;
  }
  // Samples in bins whose lower edge is >= ms (bin resolution).
  uint32_t AtLeast(double ms) const {
    const int first = std::clamp(int(ms / kBinMs + 0.999999), 0, kBins);
    uint32_t k = 0;
    for (int b = first; b <= kBins; ++b) k += bins_[b];
    return k;
  }
  void Reset() { *this = LatHist{}; }

 private:
  uint32_t bins_[kBins + 1] = {};
  uint32_t n_ = 0;
  double max_ = 0.0;
};

enum DrainWhy : int { kDrainCapture = 0, kDrainMode, kDrainRebuild, kDrainP2, kDrainOther, kDrainCount };

struct Stats {
  uint32_t submits = 0;                            // XR-2 copies submitted (the window)
  uint32_t pending_at_submit[kMaxRecords] = {};    // records already pending when a copy was submitted
  uint32_t max_pending = 0;                        // after a submit
  uint32_t reaped = 0;                             // records freed by the per-frame poll
  uint32_t drains[kDrainCount] = {};               // waits for every record (capture / check, mode 0 / 2, rebuilds)
  uint32_t p2_trips = 0;                           // AppSW P2 fence trips raised by a record
  LatHist seen;                                    // submit -> first poll that saw the fence signalled
  void Reset() { *this = Stats{}; }
};

// The 5 s "XR inflight" line (after "XR present"). busy = copy_busy_frames_ of the window (= all records pending);
// new / copies = new images and presenter (guest -> ring) copies of the window; dropped = copies - new (>= 0): ring
// images never shown (with AppSW at 36 Hz the ceiling's signature: ~8/s).
inline int FormatReport(char* out, size_t size, const Stats& st, const Resolved& r, int wanted, double seconds,
                        uint32_t frames, uint32_t new_images, uint32_t presenter_copies, uint32_t busy,
                        double period_ms) {
  const double sec = seconds > 0.0 ? seconds : 1.0;
  const uint32_t dropped = presenter_copies > new_images ? presenter_copies - new_images : 0u;
  return std::snprintf(
      out, size,
      "XR inflight: n %d (prop %d%s%s), xr %.1f Hz, new %.2f/s, presenter copies %.2f/s, dropped %.2f/s (%u), "
      "full %u (%.2f/s), submits %u pending@submit %u/%u/%u max %u, seen n %u p50 %.1f p90 %.1f p99 %.1f max %.1f ms "
      ">=period %u, reaped %u, drains cap %u mode %u rebuild %u p2 %u other %u, p2 trips %u",
      r.records, wanted, r.refused ? ", refused: " : "", RefuseName(r.refused), frames / sec, new_images / sec,
      presenter_copies / sec, dropped / sec, dropped, busy, busy / sec, st.submits, st.pending_at_submit[0],
      st.pending_at_submit[1], st.pending_at_submit[2], st.max_pending, st.seen.N(), st.seen.Percentile(50.0),
      st.seen.Percentile(90.0), st.seen.Percentile(99.0), st.seen.Max(),
      st.seen.AtLeast(period_ms > 0.0 ? period_ms : 27.78), st.reaped, st.drains[kDrainCapture], st.drains[kDrainMode],
      st.drains[kDrainRebuild], st.drains[kDrainP2], st.drains[kDrainOther], st.p2_trips);
}

}  // namespace quest_xr2
