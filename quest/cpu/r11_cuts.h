// The std-only parts of the first recorder CPU cuts behind gta4_quest_r11 (bits) /
// gta4_quest_r11_check (the same bits: self-checks). The renderer glue is quest/cpu/r11_cuts.inc; the
// stereo part (bit 8) quest/stereo/r11_view_dedup.h. Host test: quest/cpu/tests/r11_cuts_tests.cpp
// (bash quest/cpu/tests/run_r11_cuts_tests.sh).
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace quest_r11 {

// gta4_quest_r11 / gta4_quest_r11_check bits.
enum Bits : uint32_t {
  kDynPersist = 1,        // (a) dynamic state survives a bind between all-dynamic pipelines
  kSharedMap = 2,         // (b1) shared identity -> arena reservation by a direct array; no probe of a fresh identity
  kSharedNoCompare = 4,   // (b3) a new shared block is written without the compare-upload reads
  kViewDedup = 8,         // (3) NoteSampledViews: the dead-image consumption de-duplicated (stereo layer)
  kAllBits = 15
};

// (b1) The shared-constant identities of one frame-constant arena are dense (next_shared_identity++
// from 1 after every arena reset), so identity -> (offset, size) of its reservation is a direct array
// tagged with the arena generation (quest_compact_generation, bumped by every reset). An entry is
// written only right after a successful reservation of {kShared, identity} in that generation; the
// arena index never drops a reservation inside a generation, so a hit equals FrameConstantArenaIndex
// ::Find. A miss (other generation, identity past the cap, never noted) falls back to the probe.
class SharedSlotMap {
 public:
  static constexpr uint64_t kMaxIdentities = 1u << 16;  // 1.5 MiB at most per arena; past it: the probe
  struct Slot {
    uint64_t generation = 0;  // 0 = empty (generations start at 1)
    uint64_t offset = 0;
    uint64_t size = 0;
  };
  bool Find(uint64_t generation, uint64_t identity, uint64_t& offset, uint64_t& size) const {
    if (!generation || !identity || identity >= slots_.size()) return false;
    const Slot& s = slots_[size_t(identity)];
    if (s.generation != generation) return false;
    offset = s.offset;
    size = s.size;
    return true;
  }
  void Note(uint64_t generation, uint64_t identity, uint64_t offset, uint64_t size) {
    if (!generation || !identity || identity >= kMaxIdentities) return;
    if (identity >= slots_.size()) {
      size_t n = slots_.empty() ? 4096 : slots_.size();
      while (n <= identity) n *= 2;
      slots_.resize(n);
    }
    slots_[size_t(identity)] = Slot{generation, offset, size};
  }
  size_t capacity() const { return slots_.size(); }

 private:
  std::vector<Slot> slots_;
};

// (a) the self-check of gta4_quest_r11_check bit 1: the state cache's values against the stereo
// layer's live command-buffer state (what really went into this command buffer, every path). The
// cache's layout: viewport 6 float bits, scissor x / y / w / h, depth bias {constant, clamp, slope}
// bits, stencil {front ref, cmp, write, back ref, cmp, write}, blend 4 float bits.
struct DynValues {
  uint32_t have = 0;  // kDv* bits: which of the groups below are set
  uint32_t viewport[6] = {};
  int64_t scissor[4] = {};
  uint32_t bias[3] = {};
  uint32_t stencil[6] = {};
  uint32_t blend[4] = {};
};
enum DynGroup : uint32_t { kDvViewport = 1, kDvScissor = 2, kDvBias = 4, kDvStencil = 8, kDvBlend = 16 };
// Groups the cache holds (`expect`) that the live state lacks or holds differently. A live group the
// cache does not hold is not compared (the cache then re-emits before it relies on it).
inline uint32_t DynMismatch(const DynValues& expect, const DynValues& live) {
  uint32_t bad = 0;
  const auto cmp = [&](uint32_t bit, const auto* a, const auto* b, int n) {
    if (!(expect.have & bit)) return;
    if (!(live.have & bit)) {
      bad |= bit;
      return;
    }
    for (int i = 0; i < n; ++i)
      if (a[i] != b[i]) {
        bad |= bit;
        return;
      }
  };
  cmp(kDvViewport, expect.viewport, live.viewport, 6);
  cmp(kDvScissor, expect.scissor, live.scissor, 4);
  cmp(kDvBias, expect.bias, live.bias, 3);
  cmp(kDvStencil, expect.stencil, live.stencil, 6);
  cmp(kDvBlend, expect.blend, live.blend, 4);
  return bad;
}

// Per-window counters (recorder thread; the line "GTA4CPU r11 ..." every 300 recorded frames while
// gta4_quest_r11 or gta4_quest_r11_check is non-zero).
enum Counter : uint8_t {
  kCPipeChanges,     // pipeline changes through the cache (BindCommonDrawState)
  kCDynKept,         // of those, the dynamic trackers kept (bit 1)
  kCDynSkipped,      // dynamic-state calls not emitted because the trackers were kept
  kCDynChecked,      // check 1: draws compared with the live state
  kCDynBad,          // check 1: draws whose cache value differs from the live state (must be 0)
  kCDynExtBind,      // check 1: the live pipeline before the bind is not the cache's (a bind behind the cache)
  kCDynUnverified,   // check 1: no stereo recorder for the command buffer (not compared)
  kCDynCtl,          // check 1: negative controls (a perturbed expectation every 64th checked draw)
  kCDynCtlSeen,      // check 1: of those, detected (must equal kCDynCtl)
  kCShHits,          // bit 2: identities resolved by the direct array
  kCShFresh,         // bit 2: fresh identities (the first FindFrameConstantBuffer probe skipped)
  kCShFallback,      // bit 2: array misses (the probe ran)
  kCShChecked,       // check 2: lookups compared with FindFrameConstantBuffer
  kCShBad,           // check 2: differences (must be 0; the probe's answer is used)
  kCShRaw,           // bit 4: new shared blocks written without compare
  kCCount
};
inline constexpr const char* kCounterNames[kCCount] = {
    "pipe_chg", "dyn_kept", "dyn_skip", "dyn_chk", "dyn_bad", "dyn_extbind", "dyn_unver", "dyn_ctl", "dyn_ctl_seen",
    "sh_hit", "sh_fresh", "sh_fallback", "sh_chk", "sh_bad", "sh_raw"};
// The failure counters (a non-zero value in a window = FAIL of that window's self-check).
inline bool IsFailureCounter(uint32_t c) { return c == kCDynBad || c == kCShBad; }

// The stereo layer's bit-8 totals (quest_stereo::R11ViewTotals, running since launch).
enum ViewTotal : uint8_t {
  kVCalls,       // NoteSampledViews calls that reached the dead-image consumption
  kVDedup,       // of those, skipped whole: same views as the previous call in the same frame
  kVTableHits,   // views skipped by the 4096-slot (view, frame) table
  kVLocked,      // views looked up under g_mutex (the work the bit removes)
  kVChecked,     // check 8: skipped views re-verified under the lock
  kVBad,         // check 8: of those, an image not yet consumed this frame (must be 0; it is stamped)
  kVCount
};
inline constexpr const char* kViewTotalNames[kVCount] = {"nv_calls", "nv_dedup", "nv_hits", "nv_locked",
                                                         "nv_chk", "nv_bad"};

struct Window {
  uint64_t frames = 0;
  uint64_t c[kCCount] = {};
  uint64_t v0[kVCount] = {};  // view totals at the window start
};

// The line (counts per frame with one decimal; failure counters and controls as totals).
inline std::string FormatLine(const Window& w, uint32_t bits, uint32_t check, const uint64_t* view_now) {
  std::string s;
  char buf[96];
  std::snprintf(buf, sizeof(buf), "GTA4CPU r11 frames=%llu bits=%u check=%u", (unsigned long long)w.frames, bits, check);
  s += buf;
  const double f = w.frames ? double(w.frames) : 1.0;
  bool fail = false;
  for (uint32_t i = 0; i < kCCount; ++i) {
    const bool total = IsFailureCounter(i) || i == kCDynExtBind || i == kCDynCtl || i == kCDynCtlSeen;
    if (total)
      std::snprintf(buf, sizeof(buf), " %s=%llu", kCounterNames[i], (unsigned long long)w.c[i]);
    else
      std::snprintf(buf, sizeof(buf), " %s=%.1f", kCounterNames[i], double(w.c[i]) / f);
    s += buf;
    if (IsFailureCounter(i) && w.c[i]) fail = true;
  }
  if (w.c[kCDynCtlSeen] != w.c[kCDynCtl]) fail = true;
  for (uint32_t i = 0; i < kVCount; ++i) {
    const uint64_t d = view_now ? view_now[i] - w.v0[i] : 0;
    if (i == kVBad)
      std::snprintf(buf, sizeof(buf), " %s=%llu", kViewTotalNames[i], (unsigned long long)d);
    else
      std::snprintf(buf, sizeof(buf), " %s=%.1f", kViewTotalNames[i], double(d) / f);
    s += buf;
    if (i == kVBad && d) fail = true;
  }
  // Verdict of the self-checks that ran: FAIL on any failure counter; NONE when no check ran.
  const bool checked = w.c[kCDynChecked] || w.c[kCShChecked] || (view_now && view_now[kVChecked] != w.v0[kVChecked]);
  const bool ctl_missing = (check & kDynPersist) && w.c[kCDynChecked] && !w.c[kCDynCtl];
  s += fail ? " check_verdict=FAIL" : !checked ? " check_verdict=NONE" : ctl_missing ? " check_verdict=INCONCLUSIVE"
                                                                                    : " check_verdict=PASS";
  return s;
}

}  // namespace quest_r11
