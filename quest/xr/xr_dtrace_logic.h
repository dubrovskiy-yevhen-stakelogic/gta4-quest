// The pure logic of the delivery trace. std only (host test quest/xr/tests/xr_dtrace_tests.cpp,
// run_xr_dtrace_tests.sh); the device parts: quest/xr/xr_dtrace.inc (rings, stamp hooks, launch props),
// xr_dtrace_dev.inc (recorder GPU timestamps, clock mapping, injection timeline + watchdog, dump thread),
// xr_dtrace_presenter.inc (the XR thread's frame record, the take scan, injections 2 / 4 / 8, the bit-1 wait),
// xr_dtrace_exports.inc (the recorder's calls, quest/xr/quest_dtrace.h). Host parser: quest/tools/dtrace/dtrace.py
// (python -I; it mirrors the classifier and the repeat attribution below, its selftest checks the same vectors).
//
// MEASUREMENT ONLY. debug.gta4.xr_dtrace (launch) "1" = on; unset / "" / anything else = off (byte-identical: every hook
// tests a latched bool first; no Vulkan object, submit, wait or log line; an explicit non-"1" value logs one "off" line).
//
// Records (all times CLOCK_MONOTONIC ns, the clock M29MonoNs / steady_clock; 0 = not reached / unknown):
//  * FrameRec: one per XR frame (XR thread only; staged until its XR-2 pair was read, at most kStageFrames frames).
//  * PairEv: one event of a pair (keyed by the POSE serial; ring serial and slot where known), written by the thread
//    that saw it into the ring of its role (gate / recorder / paint / XR). Every ring is multi-producer safe (an
//    atomic claim of the index) and every cell is a seqlock (the dump thread rejects a torn read), so a role whose
//    thread changes (thread_changes in the m29 lines) is still correct. The parser joins the rings by serial.
//  * ClockRec: 1 Hz clock samples (dump thread): CLOCK_MONOTONIC / RAW / REALTIME / BOOTTIME read together, the
//    calibrated (device tick, host) pair when VK_EXT_calibrated_timestamps is enabled, the fence-anchored minimum-filter
//    offset (fallback), and the mapping in use (mono = ticks * period + offset_ns).
// The stage stamps are reused (ADD 2): the cam / title / present / tag / xr1 / gpu stamps go into the pair rings with
// the very time took (no second clock); dtrace forces debug.gta4.m29_stages on.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>

namespace quest_dt {

constexpr uint32_t kVersion = 1;
// xr-hgate, quest/xr/xr_hgate.inc: a launch with debug.gta4.xr_hgate set writes version 2 (its rec ring may carry
// kEvHgGate / kEvHgChunk); every other launch writes version 1 exactly as before (dtrace.py reads both).
constexpr uint32_t kVersionHg = 2;
constexpr uint32_t kFrameRing = 8192;   // XR frames (227 s at 36 Hz, 113 s at 72 Hz)
constexpr uint32_t kPairRing = 8192;    // events per role ring
constexpr uint32_t kClockRing = 1024;   // 1 Hz clock samples
constexpr int kStageFrames = 8;         // frame records held for their XR-2 pair at most this many frames
constexpr int64_t kDumpPeriodNs = 120000000000LL;  // a dump every 120 s while the request file exists
constexpr uint32_t kDumpFillTrigger = 4096;         // ... and early once any ring has this many new records
constexpr int64_t kSecNs = 1000000000LL;

enum Ring : int { kRingGate = 0, kRingRec = 1, kRingPaint = 2, kRingXr = 3, kRingCount = 4 };
inline const char* RingName(int r) {
  static const char* const kNames[kRingCount] = {"gate", "rec", "paint", "xr"};
  return r >= 0 && r < kRingCount ? kNames[r] : "?";
}

// ------------------------------------------------------------------------------------------------ props --

// debug.gta4.xr_dtrace: only "1" (optionally followed by spaces) is on.
inline int ParseOn(const char* text) {
  if (!text || text[0] != '1') return 0;
  for (const char* p = text + 1; *p; ++p)
    if (*p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') return 0;
  return 1;
}

// debug.gta4.xr_dt_inject: bit field (decimal or 0x..). Unknown bits are dropped (reported in *unknown).
enum InjectBit : uint32_t {
  kInjBehind = 1u,     // GPU-side: XR-2 waits the injection timeline the recorder's next frame submit signals
  kInjCopySleep = 2u,  // XR thread sleeps 1..10 ms at the start of the copy phase
  kInjSham = 4u,       // SHAM: sleep 1..10 ms before xrWaitFrame (absorbed by the wait; checks the machinery only)
  kInjImageWait = 8u,  // sleep 1..10 ms between xrAcquireSwapchainImage and xrWaitSwapchainImage (H-image)
  kInjKnown = 15u,
};
inline uint32_t ParseInject(const char* text, uint32_t* unknown = nullptr) {
  if (unknown) *unknown = 0;
  if (!text || !text[0]) return 0;
  char* end = nullptr;
  const long long v = std::strtoll(text, &end, 0);
  if (end == text || v <= 0) return 0;
  const uint64_t u = uint64_t(v);
  if (unknown) *unknown = uint32_t(u & ~uint64_t(kInjKnown) & 0xffffffffu);
  return uint32_t(u & kInjKnown);
}
// debug.gta4.xr_dt_pulse: "1" = pulsed (5 s on / 25 s off), else continuous.
inline bool ParsePulse(const char* text) { return text && text[0] == '1'; }

enum InjRefuse : uint32_t {
  kInjOk = 0,
  kInjNoDtrace = 1,    // every bit: debug.gta4.xr_dtrace is not 1
  kInjNoTimeline = 2,  // bit 1: the injection timeline semaphore could not be made
  kInjG3 = 3,          // bit 1: debug.gta4.xr_g3 != 0 (its XR-2 wait path is exclusive)
  kInjTripStall = 4,   // bit 1 tripped: a requested value unreached for > kInjTripNs (InjTrip; latched for the session)
  kInjTripFail = 5,    // bit 1 tripped: a GPU claim submit / host signal / counter read failed (latched)
  kInjSameQueue = 6,   // bit 1: the recorder submits on XR-2's own VkQueue (a wait ahead of its signal: latched)
};
inline const char* InjRefuseName(uint32_t why) {
  switch (why) {
    case kInjNoDtrace: return "debug.gta4.xr_dtrace is not 1";
    case kInjNoTimeline: return "bit 1: injection timeline semaphore unavailable";
    case kInjG3: return "bit 1: debug.gta4.xr_g3 != 0 (its XR-2 wait path is exclusive)";
    case kInjTripStall: return "bit 1 tripped: a requested value unreached for > 150 ms (latched for the session)";
    case kInjTripFail: return "bit 1 tripped: a claim submit / host signal / counter read failed (latched for the session)";
    case kInjSameQueue: return "bit 1: the recorder submits on XR-2's queue (latched for the session)";
    default: return "";
  }
}
struct InjResolved {
  uint32_t bits = 0;     // the bits that run
  uint32_t refused = 0;  // the wanted bits that do not
  uint32_t why = kInjOk;
};
// bit1_trip: the latched bit-1 refusal (kInjTripStall / kInjTripFail / kInjSameQueue) or kInjOk.
inline InjResolved ResolveInject(bool dtrace_on, uint32_t wanted, bool timeline_ok, int g3_mode,
                                 uint32_t bit1_trip = kInjOk) {
  InjResolved r;
  wanted &= kInjKnown;
  if (!dtrace_on) {
    r.refused = wanted;
    r.why = wanted ? kInjNoDtrace : kInjOk;
    return r;
  }
  r.bits = wanted;
  if (wanted & kInjBehind) {
    if (g3_mode != 0) {
      r.bits &= ~kInjBehind;
      r.refused |= kInjBehind;
      r.why = kInjG3;
    } else if (bit1_trip != kInjOk) {
      r.bits &= ~kInjBehind;
      r.refused |= kInjBehind;
      r.why = bit1_trip;
    } else if (!timeline_ok) {
      r.bits &= ~kInjBehind;
      r.refused |= kInjBehind;
      r.why = kInjNoTimeline;
    }
  }
  return r;
}

// The pulse: period 30 s from the first frame with injection bits, ON during its last 5 s (so every pulse has 25 s of
// base before it; the parser counts a pulse only if the 3 s before it were low).
constexpr int64_t kPulsePeriodNs = 30 * kSecNs;
constexpr int64_t kPulseOnNs = 5 * kSecNs;
struct PulseState {
  bool on = false;
  uint32_t index = 0;    // pulse number (period index), counted from 1
  int64_t since_ns = 0;  // time into the current phase
};
inline PulseState PulseAt(int64_t now_ns, int64_t start_ns, bool pulsed) {
  PulseState p;
  if (!pulsed) {
    p.on = true;
    p.since_ns = now_ns > start_ns ? now_ns - start_ns : 0;
    return p;
  }
  const int64_t t = now_ns > start_ns ? now_ns - start_ns : 0;
  const int64_t in = t % kPulsePeriodNs;
  p.index = uint32_t(t / kPulsePeriodNs) + 1;
  p.on = in >= kPulsePeriodNs - kPulseOnNs;
  p.since_ns = p.on ? in - (kPulsePeriodNs - kPulseOnNs) : in;
  return p;
}

// The injected delay of a frame: 1..10 ms, deterministic in (frame, salt) (splitmix64; the same on every STL).
inline uint64_t SplitMix64(uint64_t x) {
  x += 0x9E3779B97F4A7C15ull;
  x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
  x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
  return x ^ (x >> 31);
}
inline uint32_t InjDelayUs(uint64_t frame, uint32_t salt) {
  return uint32_t(1000u * (1u + uint32_t(SplitMix64(frame * 0x100000001B3ull ^ salt) % 10u)));
}

// --------------------------------------------------------------------------------------------- records --

enum FrameFlag : uint32_t {
  kFfNewImage = 1u << 0,
  kFfCopyBusy = 1u << 1,
  kFfPaceLive = 1u << 2,
  kFfGrid = 1u << 3,
  kFfLate = 1u << 4,
  kFfRescued = 1u << 5,
  kFfShouldRender = 1u << 6,
  kFfLatch = 1u << 7,        // xr_inflight latch (records > 1)
  kFfCaptureCheck = 1u << 8, // an xr_capture / xr_check copy (no injection)
  kFfPulseOn = 1u << 9,
  kFfInj1Wait = 1u << 10,    // this XR-2 submit waited the injection timeline
  kFfInj1Skip = 1u << 11,    // bit 1 active but this copy could not carry the wait (capture / check / G3 / skip)
  kFfG3 = 1u << 12,
  kFfXr2Collected = 1u << 13,  // the XR-2 GPU pair of this frame was read (xr2_* valid)
  kFfTaken = 1u << 14,       // a slot was taken this frame (new image or a failed copy)
  kFfXr2Skip = 1u << 15,     // debug.gta4.xr2_skip submitted nothing
  kFfFifo = 1u << 16,        // pace-rules (a): a paced slot taken by the FIFO rule (debug.gta4.xr_pace_take 6 / 7)
};

// The repeat cause of an XR frame (single source: Attribute below; dtrace.py mirrors it).
enum Cause : uint32_t {
  kCauseNew = 0,           // a new pair shown
  kCauseBusy = 1,          // every XR-2 record pending (copy busy): no take
  kCauseRefused = 2,       // a ready newer pair was refused early (target rule; early_held > 0)
  kCauseOffGrid = 3,       // only off-grid holds (72 Hz pacing frames)
  kCauseInflightLate = 4,  // nothing ready, a newer pair's XR-1 was submitted but not finished
  kCauseUnsubmitted = 5,   // nothing ready, a newer pair is being written (XR-1 not submitted yet)
  kCauseNothing = 6,       // nothing newer at all
  kCauseCopyFail = 7,      // a slot was taken but CopyToSwapchain failed (acquire / image wait / latch gate)
  kCauseG3 = 8,            // G3 live (not classified)
  kCauseFailed = 9,        // the presenter failed (no copies)
  kCauseCount = 10,
};
inline const char* CauseName(uint32_t c) {
  static const char* const kNames[kCauseCount] = {"new",     "busy",        "refused", "offgrid",  "inflight_late",
                                                  "unsubmitted", "nothing", "copyfail", "g3",       "failed"};
  return c < kCauseCount ? kNames[c] : "?";
}
struct TakeScan {  // the ring at the take (newer than the shown pair), ring_mutex held
  uint32_t ready_newer = 0, inflight_newer = 0, writing_newer = 0;
};
struct AttributeIn {
  bool g3_live = false, failed = false, copy_busy = false, taken = false, new_image = false;
  TakeScan scan;
  uint32_t early_held = 0, off_grid_held = 0;
};
inline uint32_t Attribute(const AttributeIn& in) {
  if (in.new_image) return kCauseNew;
  if (in.g3_live) return kCauseG3;
  if (in.copy_busy) return kCauseBusy;
  if (in.failed) return kCauseFailed;
  if (in.taken) return kCauseCopyFail;
  if (in.scan.ready_newer > 0) return in.early_held == 0 && in.off_grid_held > 0 ? kCauseOffGrid : kCauseRefused;
  if (in.scan.inflight_newer > 0) return kCauseInflightLate;
  if (in.scan.writing_newer > 0) return kCauseUnsubmitted;
  return kCauseNothing;
}

struct FrameRec {
  uint64_t frame = 0;          // the presenter's frames_ index (UINT64_MAX in a dump = torn / lost cell)
  int64_t t_wait_call = 0;     // before xrWaitFrame (after the sham sleep)
  int64_t t_wait_ret = 0;      // xrWaitFrame returned (m29_t_wait_)
  int64_t pdt = 0;             // predictedDisplayTime on CLOCK_MONOTONIC (m29 offset)
  int64_t period_ns = 0;       // predictedDisplayPeriod
  int64_t t_begin_ret = 0;     // xrBeginFrame returned
  int64_t t_publish = 0;       // PublishHead done
  int64_t t_take = 0;          // the take decision
  int64_t t_acq_begin = 0;     // CopyToSwapchain: before xrAcquireSwapchainImage (0: acquired on an earlier frame)
  int64_t t_acq_end = 0;       // after it
  int64_t t_img_wait_end = 0;  // xrWaitSwapchainImage returned
  int64_t t_xr2_submit = 0;    // XR-2 vkQueueSubmit returned
  int64_t t_end_call = 0;      // before xrEndFrame
  int64_t t_end_ret = 0;       // xrEndFrame returned
  int64_t t_after_end = 0;     // the after-EndFrame block done (end of Frame)
  int64_t xr2_gpu_begin = 0;   // XR-2 GPU begin / end on CLOCK_MONOTONIC (mapped at the read; 0 = unknown)
  int64_t xr2_gpu_end = 0;
  uint64_t xr2_tick_begin = 0; // raw GPU ticks (timestampPeriod ns each)
  uint64_t xr2_tick_end = 0;
  int64_t t_xr2_seen = 0;      // the XR-2 fence seen signalled (Frame's poll / the latch reap)
  int64_t target = 0;          // the taken pair's target (its pose display time, CLOCK_MONOTONIC)
  uint64_t inj1_value = 0;     // the injection timeline value this XR-2 waited (0 none)
  int64_t xr2_end_to_pdt = 0;  // [ADD 7j] pdt - xr2_gpu_end (> 0: XR-2 ended before the display time; 0 unknown)
  uint32_t published_serial = 0;  // the pose serial published this frame (0 none)
  uint32_t shown_serial = 0;      // shown_serial after the take (the slot's pose serial)
  uint32_t ring_serial = 0;       // the taken slot's ring serial (low 32 bits; 0 none)
  uint32_t cause = 0;             // Cause
  uint32_t ready_newer = 0, inflight_newer = 0, writing_newer = 0, early_held = 0;
  uint32_t off_grid_held = 0, dropped = 0, pending_at_submit = 0, flags = 0;
  uint32_t layer_count = 0, session_state = 0;
  uint32_t inj_bits = 0;          // injection bits active this frame
  uint32_t inj_delay_us = 0;      // the sleep of bit 2 / 4 / 8 this frame
};
static_assert(std::is_trivially_copyable_v<FrameRec> && sizeof(FrameRec) == 248, "FrameRec: 23 words + 16 u32 (dtrace.py)");

enum PairKind : uint16_t {
  kEvNone = 0,
  kEvStamp = 1,      // a stamp: aux = stamp index (0 cam, 1 title, 2 present, 3 tag, 4 xr1, 5 gpu), t = its time
  kEvPublish = 2,    // XR: t = t_locate, a = t_wait, b = pdt of the publication, c = target, d = frame index
  kEvGate = 3,       // gate: t = release, a = gate begin, b = who, aux = action | waited << 8 | woke << 9
  kEvRecBegin = 4,   // rec: t = DtRecFrameBegin, a = token, b = command buffer, c = tag sequence, aux = ts armed
  kEvRecSubmit = 5,  // rec: t = vkQueueSubmit returned, a = token, b = VkQueue, c = injection value signalled, aux = site
  kEvRecGpu = 6,     // rec: t = read time, a = token, b / c = tick begin / end, d / e = mono begin / end (0 unmapped)
  kEvXr1 = 7,        // paint: t = the xr1 stamp time, a = ring serial, b = slot, c = VkQueue of XR-1
  kEvXr1Gpu = 8,     // xr: t = the gpu stamp (fence seen), a = ring serial, b / c = tick begin / end, d / e = mono
  kEvElig = 9,       // xr: t = take time, a = frame, b = ring serial, c = target, aux = 1 ready / 2 in flight / 3 writing
  kEvInj = 10,       // any: injection timeline: aux = 1 request (XR) 2 gpu claim (rec) 3 host signal (watchdog) 4 fail
                     //      a = value, b = counter value seen, c = age ns of the request
  // xr-hgate; encodings: xr_hgate_logic.h GateAux / ChunkAux, decoded by dtrace.py hgate:
  kEvHgGate = 11,   // rec: t = host signal, a = g, b = D0 token, c = submit ns, d = release ns, e = prog at release,
                    //      aux = reason | k << 8 | K << 12
  kEvHgChunk = 12,  // rec: t = seen (prog >= g), a = g, b = token, c = release ns, d = predicted end ns (0 unknown),
                    //      e = duration sample ns (0 none), aux = k | K << 8
  kEvKindCount = 13,
};
struct PairEv {
  uint32_t serial = 0;  // pose serial (0 unknown)
  uint16_t kind = 0;
  uint16_t aux = 0;
  int64_t t = 0;
  uint64_t a = 0, b = 0, c = 0, d = 0, e = 0;
};
static_assert(std::is_trivially_copyable_v<PairEv> && sizeof(PairEv) == 56, "PairEv is 7 words");

enum ClockSource : int32_t { kClkNone = 0, kClkCalibMono = 1, kClkCalibRaw = 2, kClkMinFilter = 3 };
inline const char* ClockSourceName(int32_t s) {
  switch (s) {
    case kClkCalibMono: return "calib_mono";
    case kClkCalibRaw: return "calib_raw";
    case kClkMinFilter: return "min_filter";
    default: return "none";
  }
}
struct ClockRec {
  int64_t mono_ns = 0, raw_ns = 0, real_ns = 0, boot_ns = 0;  // read back to back (mono first and last: mono = avg)
  uint64_t dev_ticks = 0;     // calibrated pair: device ticks ...
  int64_t host_ns = 0;        // ... and the host domain's ns at the same instant
  uint64_t max_dev_ns = 0;    // its maxDeviation
  int64_t raw_to_mono_ns = 0; // mono - raw (the 1 Hz offset sample)
  int64_t offset_ns = 0;      // the mapping in use: mono = ticks * period + offset_ns
  int64_t minf_offset_ns = 0; // the fence-anchored minimum filter's offset (last complete 1 s window)
  int32_t host_domain = 0;    // VkTimeDomainEXT of host_ns (-1 none)
  int32_t source = 0;         // ClockSource of offset_ns
  uint32_t minf_n = 0, pad = 0;
};
static_assert(std::is_trivially_copyable_v<ClockRec> && sizeof(ClockRec) == 96, "ClockRec: 10 words + 4 x 32 bit (dtrace.py)");

// ------------------------------------------------------------------------------------------ seqlock ring --

// N cells of T (packed into 64-bit words). Write: claim an index (fetch_add, multi-producer), seq = 2 * (idx + 1) - 1
// (writing), the words, seq = 2 * (idx + 1) (complete). Read(idx): ok only when seq == 2 * (idx + 1) before AND after
// the copy (else torn: being written, overwritten by idx + N, or never written). All accesses are atomics (no data
// race in the C++ model). A writer stalled for N claims of the same ring could be overtaken by idx + N (documented,
// detected unless both write the same words in lockstep; N = 8192 records ~ minutes).
enum ReadStatus : int { kReadOk = 0, kReadTorn = 1, kReadOverwritten = 2, kReadEmpty = 3 };

template <typename T, uint32_t N>
class SeqRing {
 public:
  static constexpr uint32_t kWords = uint32_t(sizeof(T) / 8);
  static_assert(sizeof(T) % 8 == 0, "T must pack into words");
  static_assert((N & (N - 1)) == 0, "N is a power of two");

  uint64_t Write(const T& rec) {
    const uint64_t idx = head_.fetch_add(1, std::memory_order_relaxed);
    Cell& c = cells_[idx & (N - 1)];
    uint64_t w[kWords];
    std::memcpy(w, &rec, sizeof(T));
    c.seq.store(2 * (idx + 1) - 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    for (uint32_t i = 0; i < kWords; ++i) c.w[i].store(w[i], std::memory_order_relaxed);
    c.seq.store(2 * (idx + 1), std::memory_order_release);
    return idx;
  }
  int Read(uint64_t idx, T* out) const {
    if (idx >= head_.load(std::memory_order_acquire)) return kReadEmpty;
    const Cell& c = cells_[idx & (N - 1)];
    const uint64_t want = 2 * (idx + 1);
    const uint64_t s1 = c.seq.load(std::memory_order_acquire);
    if (s1 != want) return s1 > want ? kReadOverwritten : kReadTorn;
    uint64_t w[kWords];
    for (uint32_t i = 0; i < kWords; ++i) w[i] = c.w[i].load(std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_acquire);
    const uint64_t s2 = c.seq.load(std::memory_order_relaxed);
    if (s2 != want) return s2 > want ? kReadOverwritten : kReadTorn;
    std::memcpy(out, w, sizeof(T));
    return kReadOk;
  }
  uint64_t Head() const { return head_.load(std::memory_order_acquire); }
  static constexpr uint32_t Capacity() { return N; }
  // Host tests only: the writer's first half (seq odd), to prove a torn read is rejected.
  uint64_t TestBeginWrite() {
    const uint64_t idx = head_.fetch_add(1, std::memory_order_relaxed);
    cells_[idx & (N - 1)].seq.store(2 * (idx + 1) - 1, std::memory_order_relaxed);
    return idx;
  }
  void TestPoke(uint64_t idx, uint32_t word, uint64_t v) { cells_[idx & (N - 1)].w[word].store(v); }

 private:
  struct Cell {
    std::atomic<uint64_t> seq{0};
    std::atomic<uint64_t> w[kWords];
    Cell() {
      for (auto& x : w) x.store(0, std::memory_order_relaxed);
    }
  };
  std::atomic<uint64_t> head_{0};
  Cell cells_[N];
};

// Pack / unpack (the dump writes records as their words; dtrace.py reads the same layout).
template <typename T>
inline void Pack(const T& rec, uint64_t* words) {
  std::memcpy(words, &rec, sizeof(T));
}
template <typename T>
inline T Unpack(const uint64_t* words) {
  T rec;
  std::memcpy(&rec, words, sizeof(T));
  return rec;
}

// The incremental dump of one ring: records [from, to) since the last dump; lost = overwritten before the dump got to
// them; a pending (torn) record within kTailGrace of the head ends the chunk there (it is re-read next dump), older
// torn ones are written as an empty record (kind 0 / frame UINT64_MAX) so the chunk stays contiguous.
constexpr uint64_t kTailGrace = 64;
struct ChunkPlan {
  uint64_t from = 0, to = 0, lost = 0;
};
inline ChunkPlan PlanChunk(uint64_t next, uint64_t head, uint32_t capacity) {
  ChunkPlan p;
  p.from = next;
  if (head > capacity && p.from < head - capacity) {
    p.lost = (head - capacity) - p.from;
    p.from = head - capacity;
  }
  p.to = std::max(head, p.from);
  return p;
}

// ------------------------------------------------------------------------------------- clocks / mapping --

// GPU ticks -> ns with timestampValidBits: the tick difference is taken modulo 2^bits (a wrap between the reference and
// the sample is undone); ticks_ref / ns_ref: a calibrated pair (or offset form: ns = ticks * period + offset).
inline int64_t TicksDeltaNs(uint64_t ticks, uint64_t ticks_ref, uint32_t valid_bits, double period_ns) {
  const uint64_t mask = valid_bits >= 64 ? ~0ull : ((1ull << valid_bits) - 1);
  uint64_t d = (ticks - ticks_ref) & mask;
  int64_t signed_d = int64_t(d);
  if (valid_bits < 64 && d > (mask >> 1)) signed_d = -int64_t((mask + 1) - d);  // the sample is before the reference
  return int64_t(double(signed_d) * period_ns);
}
// Offset form: mono_ns = ticks * period + offset (valid for 64-bit ticks; with fewer bits the offset is re-derived each
// second by the dump thread from a fresh calibrated pair, so the products stay far from a wrap in practice).
inline int64_t MapTicks(uint64_t ticks, double period_ns, int64_t offset_ns) {
  return int64_t(double(ticks) * period_ns) + offset_ns;
}
// The fence-anchored minimum filter (fallback without calibrated timestamps): every observation "the CPU saw the fence
// / query of a GPU interval at seen_ns, its end tick is E" bounds the offset from above: offset <= seen - E * period.
// The minimum over a 1 s window is the estimate (biased by the smallest poll delay in the window).
class MinFilter {
 public:
  void Note(int64_t seen_ns, uint64_t end_ticks, double period_ns) {
    if (!seen_ns || !end_ticks || period_ns <= 0.0) return;
    const int64_t cand = seen_ns - int64_t(double(end_ticks) * period_ns);
    if (window_start_ == 0) window_start_ = seen_ns;
    if (seen_ns - window_start_ >= kSecNs) {
      if (n_) {
        last_ = cur_;
        last_n_ = n_;
        have_ = true;
      }
      window_start_ = seen_ns;
      n_ = 0;
    }
    if (n_ == 0 || cand < cur_) cur_ = cand;
    ++n_;
  }
  bool Have() const { return have_ || n_ > 0; }
  int64_t Offset() const { return have_ ? last_ : cur_; }
  uint32_t Count() const { return have_ ? last_n_ : n_; }

 private:
  int64_t window_start_ = 0, cur_ = 0, last_ = 0;
  uint32_t n_ = 0, last_n_ = 0;
  bool have_ = false;
};

// ---------------------------------------------------------------------------- injection timeline (bit 1) --

// One timeline semaphore, two signallers that never overlap (the plan's "only one owner per value"):
//   * XR thread, per XR-2 submit under bit 1: Request() -> v (= requested + 1; the submit waits >= v);
//   * the recorder, after its frame submit (queue lock held): ClaimForGpu() -> v > claimed, or 0 (nothing to do); then
//     an empty batch on the same queue signals v (its first scope covers the frame: "behind" the recorder's frame);
//     GpuSubmitted(v, ok) records it (ok false: the value is still owed: the watchdog host-signals it);
//   * the watchdog, every ms while a request is outstanding: ClaimForHost(counter, now) -> v or 0: only when no GPU
//     signal is pending (counter >= last GPU value: VUID-VkSemaphoreSignalInfo-value-03259, a host value must stay
//     below every pending signal) and the request is >= 30 ms old (or a GPU claim failed).
// Values only grow: every value is signalled once, by exactly one of them (claimed is a CAS max).
constexpr int64_t kInjWatchdogNs = 30000000;  // 30 ms
class InjTimeline {
 public:
  uint64_t Request(int64_t now_ns) {
    // (the time first: a watchdog that sees the new value also sees a time at least this new, never the older one)
    request_ns_.store(now_ns, std::memory_order_release);
    return requested_.fetch_add(1, std::memory_order_acq_rel) + 1;
  }
  uint64_t ClaimForGpu() {
    const uint64_t want = requested_.load(std::memory_order_acquire);
    uint64_t cur = claimed_.load(std::memory_order_acquire);
    while (want > cur) {
      if (claimed_.compare_exchange_weak(cur, want, std::memory_order_acq_rel)) return want;
    }
    return 0;
  }
  void GpuSubmitted(uint64_t v, bool ok) {
    if (ok) {
      uint64_t cur = gpu_last_.load(std::memory_order_acquire);
      while (v > cur && !gpu_last_.compare_exchange_weak(cur, v, std::memory_order_acq_rel)) {
      }
    } else {
      uint64_t cur = owed_.load(std::memory_order_acquire);
      while (v > cur && !owed_.compare_exchange_weak(cur, v, std::memory_order_acq_rel)) {
      }
    }
  }
  // counter: vkGetSemaphoreCounterValue now. Returns the value to host-signal (0: none / not allowed yet).
  // The device serialises ClaimForGpu + its submit + GpuSubmitted and ClaimForHost + vkSignalSemaphore + HostSignalled
  // under one leaf mutex, so a host value is never signalled while a higher GPU value is queued (VUID 03258 / 03259).
  uint64_t ClaimForHost(uint64_t counter, int64_t now_ns) {
    if (counter < gpu_last_.load(std::memory_order_acquire)) return 0;  // a GPU signal is pending
    const uint64_t owed = owed_.load(std::memory_order_acquire);
    const uint64_t want_req = requested_.load(std::memory_order_acquire);
    uint64_t cur = claimed_.load(std::memory_order_acquire);
    if (owed > counter) {  // a failed GPU claim: host-signal it (and any newer request with it)
      const uint64_t v = std::max(owed, want_req);
      while (v > cur && !claimed_.compare_exchange_weak(cur, v, std::memory_order_acq_rel)) {
      }
      return v;
    }
    if (want_req <= cur) return 0;  // nothing unclaimed
    if (now_ns - request_ns_.load(std::memory_order_acquire) < kInjWatchdogNs) return 0;
    while (want_req > cur) {
      if (claimed_.compare_exchange_weak(cur, want_req, std::memory_order_acq_rel)) return want_req;
    }
    return 0;
  }
  void HostSignalled(uint64_t v) {
    uint64_t cur = host_last_.load(std::memory_order_acquire);
    while (v > cur && !host_last_.compare_exchange_weak(cur, v, std::memory_order_acq_rel)) {
    }
    uint64_t o = owed_.load(std::memory_order_acquire);
    if (v >= o) owed_.compare_exchange_strong(o, 0, std::memory_order_acq_rel);
  }
  bool Outstanding(uint64_t counter) const {
    return requested_.load(std::memory_order_acquire) > counter || owed_.load(std::memory_order_acquire) > counter;
  }
  uint64_t Requested() const { return requested_.load(std::memory_order_acquire); }
  uint64_t Claimed() const { return claimed_.load(std::memory_order_acquire); }
  uint64_t GpuLast() const { return gpu_last_.load(std::memory_order_acquire); }
  int64_t RequestNs() const { return request_ns_.load(std::memory_order_acquire); }

 private:
  std::atomic<uint64_t> requested_{0}, claimed_{0}, gpu_last_{0}, host_last_{0}, owed_{0};
  std::atomic<int64_t> request_ns_{0};
};

// Bit 1's fail-fast trip (the GPU hang rule): once a value is GPU-claimed the watchdog may not host-signal it (VUID
// 03259), so a hung / pathologically long recorder frame would hold every XR-2 behind it. The watchdog steps this at
// every poll (1 ms while anything is outstanding, else 10 ms): the oldest outstanding value (counter + 1) not reached
// within kInjTripNs of the poll that first saw it outstanding, or any failed claim submit / host signal / counter read
// (fails > 0), trips it ONCE; the device latches bit 1 off for the session (ResolveInject bit1_trip, DtInjValue /
// DtInjRequest refuse, the recorder stops claiming; values already outstanding still complete).
// kInjTripNs: a healthy GPU-bound lap reaches a value within ~1 recorder frame (the claim at its next submit, <= ~36 ms)
// + 2 GPU frames (the frame queued behind the running one, ~70 ms) = ~105 ms, so the limit is 150 ms here. A continuous
// counter < requested is normal under pipelining (a new request every XR frame) and is NOT the test.
constexpr int64_t kInjTripNs = 150000000;  // 150 ms
class InjTrip {
 public:
  // Returns the refusal (kInjTripStall / kInjTripFail) when it trips at this step (once), else kInjOk.
  uint32_t Step(uint64_t counter, uint64_t requested, uint64_t fails, int64_t now_ns) {
    if (why_ != kInjOk) return kInjOk;
    if (fails > 0) return why_ = kInjTripFail;
    if (counter >= requested) {
      oldest_ = 0;
      return kInjOk;
    }
    if (oldest_ != counter + 1) {  // a new oldest outstanding value: its clock starts now
      oldest_ = counter + 1;
      since_ns_ = now_ns;
      return kInjOk;
    }
    if (now_ns - since_ns_ > kInjTripNs) return why_ = kInjTripStall;
    return kInjOk;
  }
  uint32_t Why() const { return why_; }
  uint64_t Oldest() const { return oldest_; }
  int64_t SinceNs() const { return since_ns_; }

 private:
  uint64_t oldest_ = 0;
  int64_t since_ns_ = 0;
  uint32_t why_ = kInjOk;
};

// ------------------------------------------------------------------------------------- offline mechanics --

// The high / low state of the runtime lead (pdt - xrWaitFrame return), the parser's classifier (dtrace.py Hysteresis):
// UP after 6 consecutive frames >= 60 ms, DOWN after 6 consecutive <= 45 ms; in between the state holds.
struct Hysteresis {
  static constexpr double kUpMs = 60.0, kDownMs = 45.0;
  static constexpr int kRun = 6;
  bool high = false;
  int run = 0;
  // Returns +1 on an UP transition, -1 on DOWN, 0 otherwise.
  int Step(double lead_ms) {
    const bool toward = high ? lead_ms <= kDownMs : lead_ms >= kUpMs;
    run = toward ? run + 1 : 0;
    if (run >= kRun) {
      high = !high;
      run = 0;
      return high ? 1 : -1;
    }
    return 0;
  }
};

// xr2_behind: an XR-2 submitted at s (CPU) while a recorder GPU interval [b, e) is running queues behind it when its
// GPU begin g is at or after e - tol: behind_ns = e - s (the overlap of the recorder interval past the submit).
inline int64_t BehindNs(int64_t xr2_submit, int64_t xr2_gpu_begin, int64_t rec_begin, int64_t rec_end,
                        int64_t tol_ns = 500000) {
  if (!xr2_submit || !xr2_gpu_begin || !rec_begin || !rec_end || rec_end <= rec_begin) return 0;
  if (!(rec_begin <= xr2_submit && xr2_submit < rec_end)) return 0;
  if (xr2_gpu_begin < rec_end - tol_ns) return 0;
  return rec_end - xr2_submit;
}

// ------------------------------------------------------------------ recorder stamp arming (D0 crash fix) --

// DtRecBegin (xr_dtrace_dev.inc) arms a recorder frame's GPU begin stamp only after these tests, in this order; no
// vkCmd* goes into the command buffer otherwise (the refusal is counted, its first occurrence per kind logged). The
// D0 crash: the stamps were recorded with the DRIVER's vkCmd* (XrTsDev, vkGetDeviceProcAddr) on the recorder
// thread, while the stereo tape had deferred that frame's vkResetCommandPool + vkBeginCommandBuffer to its
// GtaVkPlay worker: the buffer was not recording, and the driver read a null object (SIGSEGV addr 0x4dc in
// vulkan.adreno.so under DtRecFrameBegin). The stamps now go through the SDK table's vkCmdResetQueryPool /
// vkCmdWriteTimestamp (handed over by DtWrapDevice; the tape defers them in order), and only when the query pool's
// VkDevice is that table's device and the command buffer belongs to it.
enum RecArm : uint32_t {
  kArmOk = 0,
  kArmNoCb = 1,           // no command buffer
  kArmOff = 2,            // the trace's device part is not up (DtEnsureDev) or the device has no timestamps
  kArmNoTable = 3,        // the SDK table's vkCmdResetQueryPool / vkCmdWriteTimestamp were not handed over
  kArmForeignDevice = 4,  // the pool's VkDevice is not the table's, or the command buffer's dispatch key is not its
  kArmNoPool = 5,         // the query pool could not be made
  kArmBusy = 6,           // the entry's previous use is still unread (counted as rec_ts_skipped, not refused)
  kArmCount = 7
};
inline const char* RecArmName(uint32_t r) {
  static const char* const kNames[kArmCount] = {"ok", "no_cb", "off", "no_table", "foreign_device", "no_pool", "busy"};
  return r < kArmCount ? kNames[r] : "?";
}
struct RecArmIn {
  uint64_t cb = 0;
  bool alive = false;          // DtEnsureDev done and the timestamp period known
  bool table = false;          // both SDK-table vkCmd* PFNs present (DtWrapDevice)
  uint64_t pool_device = 0;    // the VkDevice the trace's query pool is (or will be) made on (S().device)
  uint64_t table_device = 0;   // the VkDevice whose SDK table DtWrapDevice wrapped
  uint64_t cb_key = 0;         // the command buffer's dispatch key (its first word; DispatchKey)
  uint64_t device_key = 0;     // the table device's dispatch key
};
// The tests before the pool step (nothing is made or recorded unless kArmOk).
inline uint32_t RecArmGate(const RecArmIn& in) {
  if (!in.cb) return kArmNoCb;
  if (!in.alive) return kArmOff;
  if (!in.table) return kArmNoTable;
  if (!in.pool_device || in.pool_device != in.table_device) return kArmForeignDevice;
  if (!in.cb_key || in.cb_key != in.device_key) return kArmForeignDevice;
  return kArmOk;
}
// The whole arming order: the gate, then ops.MakePool() (true: the pool exists, made now or before; only after the gate
// passed), then ops.EntryUnread() (true: the entry's previous use is still Submitted / Reading). kArmOk: the caller
// marks the entry Armed and records the reset + TOP_OF_PIPE stamp through the SDK table.
template <typename Ops>
inline uint32_t RecArmRun(const RecArmIn& in, Ops& ops) {
  const uint32_t gate = RecArmGate(in);
  if (gate != kArmOk) return gate;
  if (!ops.MakePool()) return kArmNoPool;
  if (ops.EntryUnread()) return kArmBusy;
  return kArmOk;
}
// The dispatch key of a dispatchable Vulkan handle: its first pointer-sized word. The loader (Android libvulkan and the
// desktop loader alike) stores the owning device's dispatch pointer there in every VkDevice / VkQueue /
// VkCommandBuffer it hands out, so two handles of one device share it. 0 for a null handle.
inline uint64_t DispatchKey(uint64_t handle) {
  if (!handle) return 0;
  uintptr_t key = 0;
  std::memcpy(&key, reinterpret_cast<const void*>(static_cast<uintptr_t>(handle)), sizeof(key));
  return uint64_t(key);
}

// ------------------------------------------------------------------------------------------- dump format --

// File <files>/xr_dtrace_<launch>_<n>.bin: Header (kHeaderSize bytes), then the sections in order frames, gate, rec,
// paint, xr, clock; section i holds count[i] records starting at ring index first[i] (torn cells as empty records).
constexpr uint32_t kHeaderSize = 512;
constexpr int kSecFrames = 0, kSecClock = 5, kSections = 6;
struct DumpHeader {
  char magic[8] = {'G', 'T', 'A', '4', 'D', 'T', 'R', '1'};
  uint32_t version = kVersion;
  uint32_t header_size = kHeaderSize;
  uint32_t frame_rec_size = sizeof(FrameRec);
  uint32_t pair_rec_size = sizeof(PairEv);
  uint32_t clock_rec_size = sizeof(ClockRec);
  uint32_t sections = kSections;
  uint64_t dump_index = 0;
  uint64_t launch_id = 0;      // CLOCK_REALTIME seconds of the dtrace start (the file name's <launch>)
  int64_t mono_ns = 0, real_ns = 0, boot_ns = 0, raw_ns = 0;  // read together at the dump (the sync point)
  int64_t start_mono_ns = 0;
  uint64_t xr1_queue = 0, rec_queue = 0;
  uint32_t same_queue = 0;     // 1 same VkQueue, 0 different, 2 unknown
  uint32_t calib_enabled = 0;  // VK_EXT_calibrated_timestamps enabled at device creation
  double gpu_period_ns = 0.0;
  uint32_t valid_bits = 0;
  int32_t clock_source = 0;
  int64_t clock_offset_ns = 0;
  uint64_t first[kSections] = {};
  uint64_t count[kSections] = {};
  uint64_t lost[kSections] = {};
  uint64_t torn[kSections] = {};
  uint32_t inject_bits = 0, pulse = 0;
  char prio[24] = {};          // the xr_queue_prio layout (TODAY / SPLIT_HIGH / SPLIT_NORMAL)
  char calib[64] = {};         // the calibrateable time domains ("DEVICE,CLOCK_MONOTONIC_RAW" / "none: ...")
};
static_assert(sizeof(DumpHeader) <= kHeaderSize, "the header fits its block");

inline void CopyName(char* dst, size_t n, const char* src) {
  if (!n) return;
  std::snprintf(dst, n, "%s", src ? src : "");
}

// "XR dtrace queues xr1=<q> rec=<q> same=<0|1> prio=<layout> calib=<domains>" (the device proof line, ADD).
inline int FormatQueuesLine(char* out, size_t n, uint64_t xr1, uint64_t rec, const char* prio, const char* calib) {
  return std::snprintf(out, n, "XR dtrace queues xr1=0x%llx rec=0x%llx same=%d prio=%s calib=%s",
                       (unsigned long long)xr1, (unsigned long long)rec, xr1 && rec && xr1 == rec ? 1 : 0,
                       prio && prio[0] ? prio : "?", calib && calib[0] ? calib : "?");
}

}  // namespace quest_dt
