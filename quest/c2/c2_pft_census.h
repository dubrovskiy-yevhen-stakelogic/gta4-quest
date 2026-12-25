// The census of PrepareFrameTextures' per-draw binding walk (PFT), the largest per-frame walk of the recorder (4-5 ms
// of a 29-34 ms recorder frame). Counters only, no behaviour change: it sizes the R2 rewrite "persistent bindings per
// texture-set id" (every keyed draw of a static texset takes its descriptor indices from one lookup, as a P4a in-frame
// hit does today) before any code of it is written.
//
// Std-only: the per-window sums, the per-walk texset sets (current / previous walk, epoch-tagged open addressing), the
// line. The renderer glue (cvar gta4_quest_c2_pft_census, the clock, the per-draw probe and the walk guard) is
// quest/c2/c2_pft_census.inc; host test quest/c2/tests/c2_pft_census_test.cpp.
//
// Per draw of the walk (exactly one final class, the path that produced its bindings):
//   lean_in  P4a in-frame hit (QuestLeanTryBindings kInFrame: the texset's earlier draw in this walk)
//   lean_xf  P4a cross-frame hit (kCrossFrame: the static set's stored part)
//   reuse    the old in-frame reuse (previous / cached prepared draw with equal inputs)
//   memo     the binding memo (cross-frame, by the inputs signature)
//   full     the full path (images, samplers, the descriptor key, the working-set assignment)
// plus: keyed (quest_draw_key.texset != 0), lean_tried (went through QuestLeanTryBindings), lean_fb (P4a fell back to
// the old paths: its final class is then reuse / memo / full); per class the keyed draws (k_) and the keyed draws of a
// STATIC texset (ks_: the P4a bind entry exists and is not dynamic at the draw's end; absent = not static, so the
// projection never counts a set the walk has not classified); every `sample`-th draw is timed from the draw's start to
// the end of its iteration (ns_: mean ns of the timed draws of the class; the census's own per-draw work happens after
// the stop and is not in it, but it is in walk_ms).
// The timed span starts at the TOP of the draw's walk iteration (after the previous draw's observe; the draw's own
// resolve / handoff image lookups and the R3 / BCR walk hooks are its cost); a draw that leaves a P4a observation
// pending (lean fallback, or mode 1's keyed old path) is PARKED at the end of its iteration and noted after
// QuestLeanObserveBindings ran for it (the next iteration's top, or before the walk ends): the observe's time is added
// to its ns and its texset is classified AFTER the observe (a first-seen fallback set's entry is created there: before
// this fix it read `absent`). A kFailed P4a outcome (the walk aborts) is counted as lean_failed, in no class. Per walk:
// unique keyed texsets (ts_unique), of them seen in the previous walk (ts_prev), keyed draws whose texset was in the
// previous walk (ts_draws_prev), unique texsets classified dynamic / absent (ts_dynamic / ts_absent); image lookups /
// first preparations in the whole PFT call (img_lookups / img_new: prepared_image, incl. resolve targets); the sum of
// used stages over the keyed draws (stages); the walk's wall time (walk_ms: from the walk's start to the end of the
// command loop; the planners before it are in pft_setup, the publication after it in pft_publish).
#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace quest_c2 {

enum PftCls : uint8_t { kPftLeanIn, kPftLeanXf, kPftReuse, kPftMemo, kPftFull, kPftCount };
inline constexpr const char* kPftClsNames[kPftCount] = {"lean_in", "lean_xf", "reuse", "memo", "full"};
// QuestLeanBindOutcome (graphics_system.h): kFallback 0, kInFrame 1, kCrossFrame 2, kFailed 3.
enum PftLean : uint8_t { kPftLeanFallback = 0, kPftLeanInFrame = 1, kPftLeanCrossFrame = 2, kPftLeanFailed = 3 };

constexpr uint32_t kPftLineWalks = 300;   // one line per 300 census walks (as the GTA4CPU rec line)
constexpr uint32_t kPftSampleEvery = 16;  // every 16th draw timed
constexpr uint32_t kPftSetBits = 13;      // 8192 slots per walk set (unique keyed texsets per walk: ~600-1200)

// One walk's set of texset ids: open addressing over 2^kPftSetBits slots, cleared by an epoch bump. Ids are the lean
// texset ids (monotonic, never 0). Insert returns true for a new id; a full probe run (more than 1/2 load) counts
// overflow and reports the id as new without storing it (the counts stay conservative: never a false "seen").
class PftTexsetSet {
 public:
  static constexpr uint32_t kSlots = 1u << kPftSetBits;
  static constexpr uint32_t kMaxProbe = 64;
  bool Insert(uint64_t id) {
    if (!id) return false;
    uint32_t i = Hash(id);
    for (uint32_t p = 0; p < kMaxProbe; ++p, i = (i + 1) & (kSlots - 1)) {
      Slot& s = slots_[i];
      if (s.epoch != epoch_) {
        if (count_ * 2 >= kSlots) break;
        s = {id, epoch_};
        ++count_;
        return true;
      }
      if (s.id == id) return false;
    }
    ++overflow_;
    return true;
  }
  bool Contains(uint64_t id) const {
    if (!id) return false;
    uint32_t i = Hash(id);
    for (uint32_t p = 0; p < kMaxProbe; ++p, i = (i + 1) & (kSlots - 1)) {
      const Slot& s = slots_[i];
      if (s.epoch != epoch_) return false;
      if (s.id == id) return true;
    }
    return false;
  }
  void Clear() {
    ++epoch_;
    count_ = 0;
    if (epoch_ == 0) {  // (wrapped: never after 2^32 walks in practice)
      for (Slot& s : slots_) s = {};
      epoch_ = 1;
    }
  }
  uint32_t size() const { return count_; }
  uint64_t overflow() const { return overflow_; }

 private:
  struct Slot {
    uint64_t id = 0;
    uint32_t epoch = 0;
  };
  static uint32_t Hash(uint64_t id) { return uint32_t((id * 0x9E3779B97F4A7C15ull) >> (64 - kPftSetBits)); }
  std::vector<Slot> slots_ = std::vector<Slot>(kSlots);
  uint32_t epoch_ = 1, count_ = 0;
  uint64_t overflow_ = 0;
};

// Sums over the census walks of one line window.
struct PftWindow {
  uint64_t walks = 0, aborted = 0, cmds = 0, draws = 0, keyless = 0, keyed = 0, lean_tried = 0, lean_fb = 0;
  uint64_t lean_failed = 0;  // draws whose P4a outcome was kFailed (the walk aborted): in draws, in no class
  std::array<uint64_t, kPftCount> n{}, k{}, ks{}, timed{}, ns{};
  uint64_t walk_ns = 0, first_start_ns = 0, last_start_ns = 0;
  uint64_t ts_unique = 0, ts_prev = 0, ts_draws_prev = 0, ts_dynamic = 0, ts_absent = 0;
  uint64_t img_lookups = 0, img_new = 0, stages = 0;
};

// The draw facts the probe hands over at the end of the draw's iteration.
struct PftDrawFacts {
  uint64_t texset = 0;       // 0 = keyless
  uint32_t stages = 0;       // popcount(used_texture_mask)
  uint8_t cls = kPftFull;
  bool lean_tried = false, lean_fb = false;
  bool failed = false;       // P4a kFailed (counted as lean_failed, in no class)
  int static_set = -1;       // 1 static, 0 dynamic, -1 no P4a entry (keyed draws only)
  bool timed = false;
  uint64_t ns = 0;
};

class PftCensus {
 public:
  PftWindow w;
  uint32_t sample_every = kPftSampleEvery;

  // A walk starts (the command loop of one PrepareFrameTextures call).
  void BeginWalk(uint64_t now_ns) {
    if (!w.walks && !w.aborted) w.first_start_ns = now_ns;
    w.last_start_ns = now_ns;
    walk_t0_ = now_ns;
    cur_->Clear();
  }
  // The loop ended (aborted: a `return false` left it; its draws stay counted).
  void EndWalk(uint64_t now_ns, bool aborted) {
    // a parked draw whose observation never ran (an aborted walk): noted with its end-of-iteration facts
    if (has_parked_) Unpark(0, parked_.static_set);
    if (aborted) {
      ++w.aborted;
    } else {
      ++w.walks;
      w.walk_ns += now_ns >= walk_t0_ ? now_ns - walk_t0_ : 0;
    }
    w.ts_unique += cur_->size();
    std::swap(cur_, prev_);
  }
  // Is this draw one of the timed ones? (call once per draw, at its start)
  bool SampleDraw() { return ++sample_ctr_ % (sample_every ? sample_every : 1) == 0; }
  // Will the next draw be timed? (read at the top of every walk iteration: its span starts there)
  bool NextDrawSampled() const { return (sample_ctr_ + 1) % (sample_every ? sample_every : 1) == 0; }
  // A draw that left a P4a observation pending: held until the observe ran (Unpark). A second Park first notes the
  // held one (never expected: every pending observation runs at the next iteration's top).
  void Park(const PftDrawFacts& f) {
    if (has_parked_) Unpark(0, parked_.static_set);
    parked_ = f;
    has_parked_ = true;
  }
  bool HasParked() const { return has_parked_; }
  bool ParkedTimed() const { return has_parked_ && parked_.timed; }
  uint64_t ParkedTexset() const { return has_parked_ ? parked_.texset : 0; }
  // The observation ran for the parked draw: its time (0 when not timed) joins the draw's ns, its texset class is the
  // one after the observe.
  void Unpark(uint64_t observe_ns, int static_set) {
    if (!has_parked_) return;
    has_parked_ = false;
    if (parked_.timed) parked_.ns += observe_ns;
    if (parked_.texset) parked_.static_set = static_set;
    NoteDraw(parked_);
  }
  void NoteDraw(const PftDrawFacts& f) {
    ++w.draws;
    if (f.failed) {
      ++w.lean_failed;
      if (f.lean_tried) ++w.lean_tried;
      return;
    }
    const uint8_t c = f.cls < kPftCount ? f.cls : uint8_t(kPftFull);
    ++w.n[c];
    if (f.timed) {
      ++w.timed[c];
      w.ns[c] += f.ns;
    }
    if (f.lean_tried) ++w.lean_tried;
    if (f.lean_fb) ++w.lean_fb;
    if (!f.texset) {
      ++w.keyless;
      return;
    }
    ++w.keyed;
    ++w.k[c];
    w.stages += f.stages;
    if (f.static_set == 1) ++w.ks[c];
    const bool in_prev = prev_->Contains(f.texset);
    if (in_prev) ++w.ts_draws_prev;
    if (cur_->Insert(f.texset)) {  // the walk's first draw of this texset
      if (in_prev) ++w.ts_prev;
      if (f.static_set == 0) ++w.ts_dynamic;
      if (f.static_set < 0) ++w.ts_absent;
    }
  }
  bool LineDue() const { return w.walks >= kPftLineWalks; }
  uint64_t overflow() const { return cur_->overflow() + prev_->overflow(); }
  // The line of the window; resets it.
  std::string TakeLine() {
    const double f = double(w.walks ? w.walks : 1);
    const double period =
        w.walks > 1 && w.last_start_ns > w.first_start_ns ? double(w.last_start_ns - w.first_start_ns) / 1e6 / double(w.walks - 1)
                                                         : 0.0;
    std::string s;
    char b[96];
    const auto add = [&](const char* k, double v, int digits) {
      std::snprintf(b, sizeof(b), " %s=%.*f", k, digits, v);
      s += b;
    };
    std::snprintf(b, sizeof(b), "GTA4CPU c2-pft w=%llu frames=%llu", (unsigned long long)++window_,
                  (unsigned long long)w.walks);
    s = b;
    add("period_ms", period, 2);
    std::snprintf(b, sizeof(b), " sample=%u aborted=%llu", sample_every, (unsigned long long)w.aborted);
    s += b;
    add("walk_ms", double(w.walk_ns) / 1e6 / f, 3);
    add("cmds", double(w.cmds) / f, 1);
    add("draws", double(w.draws) / f, 1);
    add("keyless", double(w.keyless) / f, 1);
    add("keyed", double(w.keyed) / f, 1);
    add("lean_tried", double(w.lean_tried) / f, 1);
    add("lean_fb", double(w.lean_fb) / f, 1);
    add("lean_failed", double(w.lean_failed) / f, 1);
    uint64_t k_all = 0, ks_all = 0;
    for (uint32_t c = 0; c < kPftCount; ++c) {
      std::string key = std::string("n_") + kPftClsNames[c];
      add(key.c_str(), double(w.n[c]) / f, 1);
      key = std::string("k_") + kPftClsNames[c];
      add(key.c_str(), double(w.k[c]) / f, 1);
      key = std::string("ks_") + kPftClsNames[c];
      add(key.c_str(), double(w.ks[c]) / f, 1);
      key = std::string("ns_") + kPftClsNames[c];
      if (w.timed[c]) {
        add(key.c_str(), double(w.ns[c]) / double(w.timed[c]), 0);
      } else {
        s += " " + key + "=nan";
      }
      k_all += w.k[c];
      ks_all += w.ks[c];
    }
    add("static_share", k_all ? double(ks_all) / double(k_all) : 0.0, 3);
    add("ts_unique", double(w.ts_unique) / f, 1);
    add("ts_prev", double(w.ts_prev) / f, 1);
    add("ts_draws_prev", double(w.ts_draws_prev) / f, 1);
    add("ts_dynamic", double(w.ts_dynamic) / f, 1);
    add("ts_absent", double(w.ts_absent) / f, 1);
    add("img_lookups", double(w.img_lookups) / f, 1);
    add("img_new", double(w.img_new) / f, 1);
    add("stages", double(w.stages) / f, 1);
    std::snprintf(b, sizeof(b), " set_overflow=%llu", (unsigned long long)overflow());
    s += b;
    w = PftWindow{};
    return s;
  }

 private:
  PftTexsetSet a_, b_;
  PftTexsetSet* cur_ = &a_;
  PftTexsetSet* prev_ = &b_;
  uint64_t walk_t0_ = 0, window_ = 0;
  uint32_t sample_ctr_ = 0;
  PftDrawFacts parked_{};
  bool has_parked_ = false;
};

}  // namespace quest_c2
