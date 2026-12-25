// The std-only parts of the second round of CPU cuts on the title and recorder threads behind
// gta4_quest_r112 (bits) / gta4_quest_r112_check (the same bits: self-checks). Renderer glue:
// quest/cpu/r112_cuts.inc (cvars, latches, counters, line), the cuts at their sites (lean_builder.inc,
// nd_af_lite.inc, nd_common.inc / nd_probe.inc, GS RecordNativeFrame, stereo_tape.cpp,
// lean_state_shared.cpp). Host test: quest/cpu/tests/r112_cuts_tests.cpp (bash
// quest/cpu/tests/run_r112_cuts_tests.sh).
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <unordered_set>

namespace quest_r112 {

// gta4_quest_r112 / gta4_quest_r112_check bits (thread that gains in brackets).
enum Bits : uint32_t {
  kNameClass = 1,         // R2 [rec]   shader file-name classes as one byte set at RegisterShader (no string scans)
  kPrefetch = 2,          // R5 [rec]   RecordNativeFrame / A-full look-ahead prefetch of the lines actually read
  kHookSlim = 4,          // R3 [rec]   stereo W-hooks: rec_global path, owner eye state without TLS, one Rec() per
                          //            hook, appends without zero-fill (stereo_tape.cpp)
  kWorkerFacts = 8,       // R1 [rec]   A-full run facts taken from the render worker's copy in the command
  kCompactSets = 16,      // T1 [title] stream-set node: only present slots written, no dead inline-buffer attempt
  kCapturePrefetch = 32,  // T2 [title] two-stage prefetch of the buffer-capture state of a stream-set miss
  kWakeGate = 64,         // T3 [title] the worker is woken only while it sleeps (flag under render_mutex_)
  kTitleNoTls = 128,      // T5 [title] lean-state owner identity / noted command without dynamic TLS
  kTileProbe = 256,       // [rec]      ndtile::Probe: the seen shape returns before the lock and the strings
                          //            (only with gta4_quest_nd_tile_properties: the measurement launch)
  kAllBits = 511,
  kTitleBits = kCompactSets | kCapturePrefetch | kWakeGate | kTitleNoTls,
  kStereoBits = kHookSlim | kTileProbe,
};

// ---- R2: shader file-name classes (NativeShader::quest_nd_name_class) -------------------------------
// The two string tests of the recorder's per-draw classification, on the immutable file name:
//   kNcLighting  NdShortName(filename).starts_with("deferred_lighting")   (nd_common.inc / nd_probe.inc /
//                nd_validate.inc / nd_capture.inc)
//   kNcPs41File  filename.find("deferred_lighting_ps41.bin") != npos       (NdIsPs41)
// kNcKnown marks a computed byte (0 = not computed: the caller takes the string path).
enum NameClass : uint8_t { kNcLighting = 1, kNcPs41File = 2, kNcKnown = 0x80 };
// nd_common.inc NdShortName, verbatim (kept here so the host test runs it).
inline std::string_view ShortName(std::string_view filename) {
  if (filename.empty()) return "-";
  const size_t slash = filename.find_last_of("/\\");
  if (slash != std::string_view::npos) filename.remove_prefix(slash + 1);
  if (filename.size() > 4 && filename.substr(filename.size() - 4) == ".bin") filename.remove_suffix(4);
  return filename;
}
inline uint8_t NameClassOf(std::string_view filename) {
  uint8_t c = kNcKnown;
  if (ShortName(filename).starts_with("deferred_lighting")) c |= kNcLighting;
  if (filename.find("deferred_lighting_ps41.bin") != std::string_view::npos) c |= kNcPs41File;
  return c;
}

// ---- T1: compact stream sets ------------------------------------------------------------------------
// One stream of a set as its readers see it. A compact set stores the resource part only for the slots
// of `present` (a nonzero guest handle); every Set* part comes from the node's packed bindings
// ({buffer, offset, stride, stride_words} per stream, the very words the full write copied from the
// view), and an absent slot reads as the full write left it: no resource, handle / generation / hash 0.
struct StreamValues {
  uint32_t state_handle = 0, offset = 0, stride = 0, stride_words = 0, handle = 0;
  uint64_t generation = 0, content_hash = 0;
  const void* resource = nullptr;
  bool operator==(const StreamValues&) const = default;
};
inline StreamValues CompactStream(const uint32_t* bindings, uint32_t present, uint32_t slot,
                                  const StreamValues& stored) {
  StreamValues v;
  if (present & (uint32_t{1} << slot)) v = stored;
  else v = StreamValues{};
  v.state_handle = bindings[slot * 4 + 0];
  v.offset = bindings[slot * 4 + 1];
  v.stride = bindings[slot * 4 + 2];
  v.stride_words = bindings[slot * 4 + 3];
  return v;
}

// ---- T3: worker wake gating -------------------------------------------------------------------------
// The producer's notify after a publish is needed only while the worker waits on render_condition_: the
// flag is written by the worker inside the wait predicate (under render_mutex_: true when it is about to
// block, false once the predicate holds) and read by the producer under the same lock right after its
// push, so a worker that is not asleep then re-checks the predicate under the lock and sees the queue.
inline bool GatedWake(bool old_wake, bool gate, bool worker_sleeping) { return old_wake && (!gate || worker_sleeping); }

// ---- kTileProbe: the seen-shape cache in front of ndtile::Probe --------------------------------------
// The old probe hashes the shape with every attachment's FORMAT (a g_views lookup under g_mutex) and
// builds a description string before its `seen` early-out. The fast key hashes the same inputs with the
// attachment VIEW handles instead of their formats; it is trusted only while no view was created or
// destroyed since it was noted (the view-table serial), so equal fast keys imply equal formats and the
// old key -- already in `seen`. Recorder thread only.
class TileFastSeen {
 public:
  bool Seen(uint64_t view_serial, uint64_t fast_key) {
    if (view_serial != serial_) return false;
    return keys_.count(fast_key) != 0;
  }
  void Note(uint64_t view_serial, uint64_t fast_key) {
    if (view_serial != serial_) {
      keys_.clear();
      serial_ = view_serial;
    }
    if (keys_.size() < 1024) keys_.insert(fast_key);
  }

 private:
  uint64_t serial_ = ~0ull;
  std::unordered_set<uint64_t> keys_;
};

// ---- counters -----------------------------------------------------------------------------------------
// Running totals since launch, each with ONE writer thread (a relaxed load + store, no RMW); the line
// prints the difference over a window of 300 recorded frames. Stereo-layer counters (kH*, kTp*) are
// filled by quest_stereo::R112Totals, the lean-state ones (kTl*) by quest_lean::StateTlsTotals.
enum Counter : uint8_t {
  kNcChecked,     // [rec]   check 1: class byte vs the string path
  kNcBad,         // [rec]   ... differing (must be 0; the string answer is used)
  kFxUsed,        // [rec]   bit 8: facts taken from the worker's copy
  kFxMiss,        // [rec]   bit 8: no usable copy (not stamped / other dyn_m0 / not lite): computed
  kFxChecked,     // [rec]   check 8: copies compared with a recorder recomputation
  kFxBad,         // [rec]   ... differing (must be 0; the recomputation is used)
  kFxStamped,     // [wrk]   bit 8: commands the worker stamped
  kSetsCompact,   // [title] bit 16: stream sets written compact
  kSetsChecked,   // [title] check 16: compact sets compared with a full write
  kSetsBad,       // [title] ... differing (must be 0)
  kPfSets,        // [title] bit 32: stream-set misses prefetched
  kPfData,        // [title] bit 32: of their buffers, validation ranges prefetched
  kWakeOld,       // [title] bit 64: wakes the old rule asked for
  kWakeSkipped,   // [title] bit 64: ... skipped (worker not asleep)
  kWakeChecked,   // [title] check 64: skipped wakes re-verified (queue non-empty under the lock)
  kWakeBad,       // [title] ... failing (must be 0)
  kHkChecked,     // [rec]   check 4 (stereo): Rec() / eye state of the slim path vs the TLS path
  kHkBad,         // [rec]   ... differing (must be 0; the TLS answer is used)
  kTpFast,        // [rec]   bit 256 (stereo): probes answered by the fast seen-cache
  kTpChecked,     // [rec]   check 256 (stereo): fast answers re-run the old way
  kTpBad,         // [rec]   ... the old way did not find the shape seen (must be 0)
  kTlChecked,     // [title] check 128 (lean state): TLS-free identity / noted vs the TLS answer
  kTlBad,         // [title] ... differing (must be 0)
  kCount
};
inline constexpr const char* kCounterNames[kCount] = {
    "nc_chk",  "nc_bad",  "fx_used", "fx_miss",  "fx_chk",   "fx_bad",   "fx_stamp", "set_compact",
    "set_chk", "set_bad", "pf_sets", "pf_data",  "wake_old", "wake_skip", "wake_chk", "wake_bad",
    "hk_chk",  "hk_bad",  "tp_fast", "tp_chk",   "tp_bad",   "tl_chk",   "tl_bad"};
inline bool IsFailureCounter(uint32_t c) {
  return c == kNcBad || c == kFxBad || c == kSetsBad || c == kWakeBad || c == kHkBad || c == kTpBad || c == kTlBad;
}
inline bool IsCheckCounter(uint32_t c) {
  return c == kNcChecked || c == kFxChecked || c == kSetsChecked || c == kWakeChecked || c == kHkChecked ||
         c == kTpChecked || c == kTlChecked;
}

// A single-writer running total (readers on other threads see a torn-free value). AddShared: a counter
// that a second thread may reach too (the stereo hooks' reuse checks), as an atomic RMW.
struct Total {
  std::atomic<uint64_t> v{0};
  void Add(uint64_t n = 1) { v.store(v.load(std::memory_order_relaxed) + n, std::memory_order_relaxed); }
  void AddShared(uint64_t n = 1) { v.fetch_add(n, std::memory_order_relaxed); }
  uint64_t Get() const { return v.load(std::memory_order_relaxed); }
};

// "GTA4CPU r112 frames= bits= check= <counter>=<per frame | total> check_verdict=": per frame with one
// decimal, the failure and check counters as window totals. Verdict: FAIL on any failure counter;
// NONE when no check counter moved; else PASS.
inline std::string FormatLine(uint64_t frames, uint32_t bits, uint32_t check, const uint64_t* now,
                              const uint64_t* start) {
  std::string s;
  char buf[96];
  std::snprintf(buf, sizeof(buf), "GTA4CPU r112 frames=%llu bits=%u check=%u", (unsigned long long)frames, bits, check);
  s += buf;
  const double f = frames ? double(frames) : 1.0;
  bool fail = false, checked = false;
  for (uint32_t i = 0; i < kCount; ++i) {
    const uint64_t d = now[i] - start[i];
    if (IsFailureCounter(i) || IsCheckCounter(i))
      std::snprintf(buf, sizeof(buf), " %s=%llu", kCounterNames[i], (unsigned long long)d);
    else
      std::snprintf(buf, sizeof(buf), " %s=%.1f", kCounterNames[i], double(d) / f);
    s += buf;
    if (IsFailureCounter(i) && d) fail = true;
    if (IsCheckCounter(i) && d) checked = true;
  }
  s += fail ? " check_verdict=FAIL" : !checked ? " check_verdict=NONE" : " check_verdict=PASS";
  return s;
}

}  // namespace quest_r112
