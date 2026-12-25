// The std-only part of the de-duplicated dead-image consumption in quest_stereo::NoteSampledViews
// (stereo_tape.cpp).
//
// dead::ConsumeViews stamps consumed = g_frame on the image of every sampled view. Within one g_frame
// a second stamp of the same image changes nothing (the stamp is the frame number; the Img entry was
// created by the first one), so skipping it is exact. Two layers, both keyed by the frame:
//   - LastViews: the previous call's view array (when that call ran the consumption): an identical
//     array in the same frame is skipped whole (consecutive draws of one texture set);
//   - ViewFrameTable: 4096 direct-mapped (view, frame) slots with a multiplicative hash, in place of
//     the 1024-slot `seen` table whose ((h >> 4) ^ (h >> 14)) index collides for driver handles
//     allocated on large strides (each collision = g_mutex + g_views.find + imgs.try_emplace).
// Neither layer reads any other state: the eye classification, taint, multiview and flow parts of
// NoteSampledViews run unchanged. Host test: quest/cpu/tests/r11_cuts_tests.cpp.
#pragma once

#include <array>
#include <cstdint>
#include <cstring>

#include "../cpu/r11_cuts.h"  // the bits (kViewDedup) and the totals order (ViewTotal)

namespace quest_r11 {

// The previous call's views (up to kMax; a longer array is never de-duplicated).
struct LastViews {
  static constexpr uint32_t kMax = 32;
  uint64_t frame = 0;  // 0 = none
  uint32_t count = 0;
  std::array<uint64_t, kMax> views{};
  bool Same(uint64_t f, const uint64_t* v, uint32_t n) const {
    return frame && frame == f && count == n && n <= kMax && std::memcmp(views.data(), v, n * sizeof(uint64_t)) == 0;
  }
  void Set(uint64_t f, const uint64_t* v, uint32_t n) {
    if (n > kMax) {
      frame = 0;
      return;
    }
    frame = f;
    count = n;
    std::memcpy(views.data(), v, n * sizeof(uint64_t));
  }
  void Clear() { frame = 0; }
};

// (view, frame) slots: Seen(view, frame) is true only when Note(view, frame) was the last write of
// that view's slot, i.e. the view was consumed in this frame.
class ViewFrameTable {
 public:
  static constexpr uint32_t kSlots = 4096;
  static uint32_t Index(uint64_t view) {
    return uint32_t((view * 0x9E3779B97F4A7C15ull) >> 52) & (kSlots - 1);
  }
  bool Seen(uint64_t view, uint64_t frame) const {
    const Slot& s = slots_[Index(view)];
    return s.view == view && s.frame == frame;
  }
  void Note(uint64_t view, uint64_t frame) { slots_[Index(view)] = Slot{view, frame}; }
  void Clear() { slots_ = {}; }

 private:
  struct Slot {
    uint64_t view = 0;
    uint64_t frame = 0;
  };
  std::array<Slot, kSlots> slots_{};
};

}  // namespace quest_r11
