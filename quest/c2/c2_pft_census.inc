// The PFT census glue - cvar, latch, the per-draw probe and the walk guard of PrepareFrameTextures
// (graphics_system.cpp). The counters, sets and the line are std-only in quest/c2/c2_pft_census.h (host test
// quest/c2/tests/c2_pft_census_test.cpp). Included by graphics_system.cpp inside rex::graphics::gta4_native after
// cpu/m1_async_submit.inc (QcpuNowNs / QcpuLogLines of cpu/cpu_buckets.inc).
//
// gta4_quest_c2_pft_census (hot, latched per PrepareFrameTextures call; default 0): 1 = count the walk (log only, the
// bindings and every decision are today's). Off: one cvar read per PFT call, a null pointer test per command and per
// draw of the walk, and three predictable branches at the outcome sites (no clock read, no store).
// Logcat GTA4CPU every 300 census walks: "GTA4CPU c2-pft w=.. frames=.. period_ms=.. sample=16 aborted=.. walk_ms=..
// cmds= draws= keyless= keyed= lean_tried= lean_fb= lean_failed= n_<cls>= k_<cls>= ks_<cls>= ns_<cls>= ... static_share=
// ts_unique= ts_prev= ts_draws_prev= ts_dynamic= ts_absent= img_lookups= img_new= stages= set_overflow=" (per walk;
// ns_ per timed draw). Parser / projection: quest/tools/m49/c2_recmap.py map.
// Threads: PrepareFrameTextures runs on the recorder (or on the render worker while the recorder is idle: one writer at
// a time, as every other recorder-side census); the census state is one global.
#include "c2/c2_pft_census.h"

REXCVAR_DEFINE_UINT32(gta4_quest_c2_pft_census, 0, "GTA IV/Graphics/Native Renderer",
                      "C2 R2: 1 = census of the PrepareFrameTextures binding walk (per-draw path classes, timed "
                      "samples, texset persistence; log only, "
                      "GTA4CPU c2-pft every 300 walks)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
quest_c2::PftCensus& C2PftState() {
  static quest_c2::PftCensus census;
  return census;
}
// The latch of one PrepareFrameTextures call: the census, or null (off).
inline quest_c2::PftCensus* C2PftLatch() {
  if (!REXCVAR_GET(gta4_quest_c2_pft_census)) [[likely]] return nullptr;
  return &C2PftState();
}

// The walk's RAII guard: Begin at construction, End() after the loop; a `return false` out of the loop ends it as
// aborted. Writes the line when due.
class C2PftWalkGuard {
 public:
  explicit C2PftWalkGuard(quest_c2::PftCensus* c) : c_(c) {
    if (c_) [[unlikely]] c_->BeginWalk(QcpuNowNs());
  }
  void End() {
    if (!c_) [[likely]] return;
    c_->EndWalk(QcpuNowNs(), false);
    Flush();
    c_ = nullptr;
  }
  ~C2PftWalkGuard() {
    if (!c_) [[likely]] return;
    c_->EndWalk(QcpuNowNs(), true);
    Flush();
  }
  C2PftWalkGuard(const C2PftWalkGuard&) = delete;
  C2PftWalkGuard& operator=(const C2PftWalkGuard&) = delete;

 private:
  void Flush() {
    if (c_->LineDue()) QcpuLogLines({c_->TakeLine()});
  }
  quest_c2::PftCensus* c_;
};

// The top of a walk iteration (after the previous draw's observe): the start of the next draw's timed span when that
// draw will be sampled (its resolve / handoff lookups and the R3 / BCR hooks are its cost). 0 off.
inline uint64_t C2PftIterStart(quest_c2::PftCensus* c) {
  if (!c) [[likely]] return 0;
  return c->NextDrawSampled() ? QcpuNowNs() : 0;
}

// QuestLeanObserveBindings for the pending draw; on a census walk with a parked draw (the one that left the
// observation pending) the observe's time joins that draw's ns and its texset is classified after the observe.
template <class Classify, class Observe>
inline void C2PftObserve(quest_c2::PftCensus* c, const Classify& classify, Observe&& observe) {
  if (!c || !c->HasParked()) [[likely]] {
    observe();
    return;
  }
  const bool timed = c->ParkedTimed();
  const uint64_t t0 = timed ? QcpuNowNs() : 0;
  observe();
  const uint64_t t1 = timed ? QcpuNowNs() : 0;
  const uint64_t texset = c->ParkedTexset();
  c->Unpark(t1 >= t0 ? t1 - t0 : 0, texset ? classify(texset) : -1);
}

// One draw of the walk: constructed right after the walk knows the command is a draw, destroyed at the end of its
// iteration (every `continue` and the `return false` paths run the destructor). Classify(texset) -> 1 static, 0
// dynamic, -1 no P4a entry; called only on census walks, after the timed stop. t_iter: C2PftIterStart of this
// iteration (the timed span's start when non-zero). Pending(): the draw left a P4a observation pending -> parked at
// the destructor, noted by C2PftObserve.
template <class Classify>
class C2PftDrawProbe {
 public:
  C2PftDrawProbe(quest_c2::PftCensus* c, const Classify* classify, uint64_t texset, uint32_t used_mask,
                 uint64_t t_iter)
      : c_(c), classify_(classify) {
    if (!c_) [[likely]] return;
    f_.texset = texset;
    f_.stages = uint32_t(std::popcount(used_mask));
    if (c_->SampleDraw()) t0_ = t_iter ? t_iter : QcpuNowNs();
  }
  // QuestLeanTryBindings' outcome (quest_c2::PftLean values).
  void Lean(uint8_t outcome) {
    if (!c_) [[likely]] return;
    f_.lean_tried = true;
    if (outcome == quest_c2::kPftLeanInFrame) f_.cls = quest_c2::kPftLeanIn;
    else if (outcome == quest_c2::kPftLeanCrossFrame) f_.cls = quest_c2::kPftLeanXf;
    else if (outcome == quest_c2::kPftLeanFallback) f_.lean_fb = true;
    else if (outcome == quest_c2::kPftLeanFailed) f_.failed = true;
  }
  // lean_walk.pending was set to this draw (its observation runs after its iteration).
  void Pending() {
    if (c_) [[unlikely]] pending_ = true;
  }
  void Set(uint8_t cls) {
    if (c_) [[unlikely]] f_.cls = cls;
  }
  ~C2PftDrawProbe() {
    if (!c_) [[likely]] return;
    if (t0_) {
      const uint64_t t1 = QcpuNowNs();
      f_.timed = true;
      f_.ns = t1 >= t0_ ? t1 - t0_ : 0;
    }
    if (f_.texset) f_.static_set = (*classify_)(f_.texset);
    if (pending_) {
      c_->Park(f_);
      return;
    }
    c_->NoteDraw(f_);
  }
  C2PftDrawProbe(const C2PftDrawProbe&) = delete;
  C2PftDrawProbe& operator=(const C2PftDrawProbe&) = delete;

 private:
  quest_c2::PftCensus* c_;
  const Classify* classify_;
  quest_c2::PftDrawFacts f_{};
  uint64_t t0_ = 0;
  bool pending_ = false;
};
}  // namespace
