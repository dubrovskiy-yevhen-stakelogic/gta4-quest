// Instrumentation (the pacer gate model; the
// switches: the header of quest/xr/xr_m61.inc): the pure, std-only part - stage / segment tables of the per-frame timeline, the bound rule,
// nearest-rank percentiles over 100 ns samples (the rank rule of quest_atlas_split::Pct), the per-class windows, the
// guest frame-poll episode machine, the GtaVkPlay frame accumulator and its chunk bins, the PFT walk kind
// attribution, probe statistics, the schedstat parser, the scope-clock choice of gta4_quest_cpu_buckets_clock and
// every line formatter ("GTA4CPU m61-..."; lines <= 1000 bytes, longer ones split into "part=i/n").
// No Android / Vulkan / fmt: host-tested by quest/m61/tests/m61_logic_test.cpp (run_m61_tests.sh), and the formatted
// lines are parsed back by quest/tools/m61/m61_report.py --parse-file (formatter and parser cannot drift).
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

// Host-test mutants (quest/m61/tests/run_m61_tests.sh builds each -DM61_MUTANT=N and expects a FAIL); 0 in every
// device build.
#ifndef M61_MUTANT
#define M61_MUTANT 0
#endif

namespace quest_m61 {

// ---- switches -------------------------------------------------------------------------------------------------------
// gta4_quest_m61 bits (all default 0).
enum Bit : uint32_t {
  kBitTl = 1,       // item 1: per-frame timeline
  kBitDump = 2,     // item 11: raw ring dump (not built in this pass: reserved)
  kBitGw = 4,       // item 4: guest frame poll, title blocked time, schedstat
  kBitPlay = 8,     // item 3: GtaVkPlay per frame
  kBitCls = 16,     // item 2: cpu_buckets deltas per class
  kBitWalk = 32,    // item 6: PFT walk kinds, interval bumps, G over every carrier
  kBitNdpx = 64,    // item 7: phase rotation (reserved: not built in this pass; the solo / head split is always on)
  kBitBind = 128,   // item 10: exact binding-set counter (reserved: not built; the parser derives it from p4a)
  kBitFcmd = 256,   // item 9: FCmd / tape counters
  kBitProbe = 512,  // item 8: dispatch / join probe
  kBitsAll = 1023,
};

// ---- the timeline (item 1) ------------------------------------------------------------------------------------------
enum Stage : uint8_t {
  kSGuestPresent,   // 0 HK, the guest Present hook (game render thread = the title thread)
  kSCaptureEnd,     // 1 TitleAfterPresent entry
  kSTitleReleased,  // 2 TitleAfterPresent exit
  kSWrkPresent,     // 3 GtaRenderWorker, the Present handed to the pipeline
  kSWrkReady,       // 4 ... after WaitForFrameRecorderIdle
  kSJobPosted,      // 5 ... the recorder job posted (inside its frame_recorder_mutex_ scope)
  kSRecStart,       // 6 GtaRecorder, the job taken
  kSCbEnter,        // 7 TagGuestImage (refresh callback entry)
  kSFenceBegin,     // 8 the first slot fence wait of the frame began
  kSFencePass,      // 9 the last slot fence wait of the frame passed
  kSCmdBegin,       // 10 DtRecFrameBegin (after vkBeginCommandBuffer)
  kSHandoff,        // 11 stereo EndFrameImpl (EndFrameAsync / the synchronous end)
  kSRecEnd,         // 12 QcpuRecFrameEnd
  kSEndCb,          // 13 vkEndCommandBuffer returned (device wrapper, debug.gta4.m61_wrap bit 1)
  kSSubmitRet,      // 14 vkQueueSubmit returned (device wrapper)
  kSGuestSignal,    // 15 SignalGuestFrameComplete
  kSGpuDone,        // 16 derived: the fence wait of the slot's next use passed
  kStages
};
inline constexpr const char* kStageNames[kStages] = {
    "guest_present", "capture_end", "title_released", "wrk_present", "wrk_ready", "job_posted",
    "rec_start",     "cb_enter",    "fence_begin",    "fence_pass",  "cmd_begin", "handoff",
    "rec_end",       "end_cb",      "submit_ret",     "guest_signal", "gpu_done"};
// FrameRec::flags
enum : uint32_t {
  kFlGpuExact = 1,   // gpu_done from a fence wait that blocked (> kExactWaitNs)
  kFlParts = 2,      // more than one recorder job carried this frame number (T-hold flush parts)
  kFlTitle = 4,      // the title fields below are set
  kFlPlay = 8,       // the GtaVkPlay replay + tail of the frame is known
  kFlFenceSeen = 16,  // at least one slot fence wait ran inside the recorder frame
  kFlAfterLog = 32,  // the recorder job right after a window log (its rec_idle / q_rec hold the log: not in m61-tl)
  kFlPgGuess = 64    // (round 4) pace_gate paired under a guessed game-frame offset (PgPair: maybe one frame off)
};
inline constexpr int64_t kExactWaitNs = 20000;
// The title thread's blocked time by kind (rex::thread wait primitives, threading_posix.cpp).
enum WaitKind : uint8_t { kWkWait, kWkSignalAndWait, kWkWaitMultiple, kWkSleep, kWkAlertableSleep, kWaitKinds };
inline constexpr const char* kWaitKindNames[kWaitKinds] = {"wait", "sigwait", "waitmulti", "sleep", "asleep"};

// One frame as the finaliser sees it (plain copy of the shared ring entry). 0 = stamp missing.
struct Frame {
  uint32_t frame = 0;
  int64_t t[kStages] = {};
  int64_t fence_ns = 0;         // sum of the slot fence waits inside the recorder frame
  int64_t prev_rec_end = 0;     // rec_end of the previous recorder frame (rec_idle)
  int64_t g_wait_ns = -1;       // the guest's frame-complete wait charged to this frame (item 4a; -1 unknown)
  int64_t replay_tail_ns = -1;  // right-eye replay + tail of the frame on GtaVkPlay (item 3; -1 unknown)
  int64_t pace_gate_ns = -1;  // the lockstep pacer's gate waits at the camera hook (pace_point 0) charged to this
                              // guest frame (its Present); -1 unknown (bits 1 / 4 off)
  int64_t play_wait_ns = -1;  // PlayAcc::PlayWait of the frame: its LAST GtaVkPlay chunk's queue delay (the time the
                              // frame waited behind older GtaVkPlay work after the recorder was done) net of the time
                              // GtaVkPlay slept in the frame (item 3; -1 unknown)
  int64_t prev_fence_ns = -1;  // the previous recorder frame's slot fence waits (fence_ns of F-1; -1 unknown)
  uint32_t flags = 0;
  uint8_t cls = 0;              // quest_atlas_split::Class: 0 other, 1 redraw, 2 hold
  // title (item 4b): per title frame, between two TitleAfterPresent exits
  int64_t title_wall = 0, title_cpu = 0, title_blk[kWaitKinds] = {}, title_fwait = 0;
  int64_t title_pgate = 0;      // the title thread's own camera-hook pacer gate waits (raw pthread condvar: not in blk);
                                // 0 on the device (the hook gates on the update thread: TitleWindow::ugate, round 3)
  int64_t title_fwait_off = 0;  // the off-CPU time of the title's poll episodes outside rex waits (raw nanosleep)
  uint32_t title_calls[kWaitKinds] = {};
};

enum Seg : uint8_t {
  kGtCap, kGtGate, kGqWrk, kGwHand, kGwrkPost, kGqRec, kGrecPre, kGfence, kGcbRest, kGrecBody, kGrecIdle,
  kGplayLag, kGsub, kGsig, kGgpu, kGtotal, kGe2e, kGpGate, kGplayWait, kSegs
};
inline constexpr const char* kSegNames[kSegs] = {"t_cap", "t_gate", "q_wrk", "w_hand", "wrk_post", "q_rec",
                                                 "rec_pre", "fence", "cb_rest", "rec_body", "rec_idle",
                                                 "play_lag", "sub", "sig", "gpu", "total", "e2e",
                                                 "p_gate", "play_wait"};
// Segment values in ns; ok[s] false = na (a stamp missing, or the difference negative: counted in *neg).
inline void Segments(const Frame& f, int64_t out[kSegs], bool ok[kSegs], uint32_t* neg = nullptr) {
  const auto d = [&](Seg s, int a, int b) {  // t[b] - t[a]
    ok[s] = f.t[a] != 0 && f.t[b] != 0 && f.t[b] >= f.t[a];
    if (f.t[a] && f.t[b] && f.t[b] < f.t[a] && neg) ++*neg;
    out[s] = ok[s] ? f.t[b] - f.t[a] : 0;
  };
  d(kGtCap, kSGuestPresent, kSCaptureEnd);
  d(kGtGate, kSCaptureEnd, kSTitleReleased);
  d(kGqWrk, kSGuestPresent, kSWrkPresent);
  d(kGwHand, kSWrkPresent, kSWrkReady);
  d(kGwrkPost, kSWrkReady, kSJobPosted);
  d(kGqRec, kSJobPosted, kSRecStart);
  d(kGrecPre, kSRecStart, kSCbEnter);
  ok[kGfence] = (f.flags & kFlFenceSeen) != 0;
  out[kGfence] = ok[kGfence] ? f.fence_ns : 0;
  d(kGcbRest, kSCbEnter, kSCmdBegin);
  if (ok[kGcbRest]) {
    const int64_t rest = out[kGcbRest] - (ok[kGfence] && M61_MUTANT != 2 ? f.fence_ns : 0);
    if (rest < 0) {
      ok[kGcbRest] = false;
      out[kGcbRest] = 0;
      if (neg) ++*neg;
    } else {
      out[kGcbRest] = rest;
    }
  }
  d(kGrecBody, kSCmdBegin, kSHandoff);
  ok[kGrecIdle] = f.prev_rec_end != 0 && f.t[kSRecStart] != 0 && f.t[kSRecStart] >= f.prev_rec_end;
  out[kGrecIdle] = ok[kGrecIdle] ? (M61_MUTANT == 12 ? f.t[kSRecEnd] : f.t[kSRecStart]) - f.prev_rec_end : 0;
  d(kGplayLag, kSHandoff, kSEndCb);
  d(kGsub, kSEndCb, kSSubmitRet);
  d(kGsig, kSSubmitRet, kSGuestSignal);
  d(kGgpu, kSSubmitRet, kSGpuDone);
  d(kGtotal, kSGuestPresent, kSSubmitRet);
  d(kGe2e, kSGuestPresent, kSGpuDone);
  // values, not stamp differences: the camera-hook pacer gate and the last chunk's GtaVkPlay queue
  ok[kGpGate] = f.pace_gate_ns >= 0;
  out[kGpGate] = ok[kGpGate] ? f.pace_gate_ns : 0;
  ok[kGplayWait] = f.play_wait_ns >= 0;
  out[kGplayWait] = ok[kGplayWait] ? f.play_wait_ns : 0;
}

// w_hand net of the previous recorder frame's slot fence waits: the worker waits for the recorder to finish job F-1;
// had F-1 not waited for the GPU in its slot fence, it would have ended that much earlier, so only w_hand -
// fence(F-1) is the recorder's own (the counterfactual; the fence is F-1's own fence bound).
inline int64_t WHandNet(const Frame& f, int64_t w_hand) {
  if (M61_MUTANT == 23 || f.prev_fence_ns <= 0) return w_hand;
  return std::max<int64_t>(0, w_hand - f.prev_fence_ns);
}

// The bound rule: the dominant WAIT of the frame (each candidate is a wait, never work):
//   up    = rec_idle (the recorder idle because the title / guest was late); when the title waited in the pacer's
//           camera-hook gate in this frame (>= kPacedNs) the same idle is the GATE's: a title that waited for the grid
//           was not late, the grid was (making it faster only lengthens the gate wait);
//   rec   = w_hand net of the previous recorder frame's fence (WHandNet: the worker waited for a busy recorder);
//   fence = the slot fence waits (the GPU of F-2);
//   play  = play_wait: the queue delay of the frame's last GtaVkPlay chunk (publish -> play start), i.e. how long the
//           frame waited behind older GtaVkPlay work after the recorder was done, net of the time GtaVkPlay slept in
//           the frame (PlayAcc::PlayWait: a GtaVkPlay with slack was not the bound). play_lag (hand-off -> end_cb) is NOT
//           a wait: it holds the frame's own last chunk, right-eye replay and End (~5-6 ms in every frame) and won the
//           argmax over the real waits in recorder-bound frames (round-2 MAJOR). Without item 3 (bit 8) play does not
//           compete (counted in play_na);
//   gate  = t_gate (pace_point 1, TitleAfterPresent) + the camera-hook gate (pace_point 0, the lap's default: PaceGate
//           in the camera hook, round-2 MAJOR: before, the lock-36 gate was invisible and its frames printed as up);
//   guest = the title's frame-complete wait, only when no own wait reaches kBoundMinNs (back-pressure of the others).
enum Bound : uint8_t { kBRec, kBFence, kBPlay, kBUp, kBGate, kBGuest, kBNone, kBounds };
inline constexpr const char* kBoundNames[kBounds] = {"rec", "fence", "play", "up", "gate", "guest", "none"};
inline constexpr int64_t kBoundMinNs = 500000;
inline constexpr int64_t kPacedNs = 100000;  // a camera-hook gate wait from which the frame counts as paced
inline Bound BoundOf(const Frame& f, const int64_t seg[kSegs], const bool ok[kSegs]) {
  int64_t best = kBoundMinNs;
  Bound b = kBNone;
  const auto take = [&](bool have, int64_t v, Bound k) {
    if (have && v > best) {
      best = v;
      b = k;
    }
  };
  const int64_t pg = ok[kGpGate] ? seg[kGpGate] : 0;
  take(ok[kGrecIdle], seg[kGrecIdle], pg >= kPacedNs && M61_MUTANT != 22 ? kBGate : kBUp);
  take(ok[kGwHand], WHandNet(f, seg[kGwHand]), kBRec);
  take(ok[kGfence], seg[kGfence], kBFence);
  if (M61_MUTANT == 3) take(ok[kGplayLag], seg[kGplayLag], kBPlay);  // (the fix round's rule: play_lag as a wait)
  else take(ok[kGplayWait], seg[kGplayWait], kBPlay);
  take(ok[kGtGate] || pg > 0, (ok[kGtGate] ? seg[kGtGate] : 0) + (M61_MUTANT == 32 ? 0 : pg), kBGate);
  if (b == kBNone || M61_MUTANT == 15) take(f.g_wait_ns >= 0, f.g_wait_ns, kBGuest);
  return b;
}

// ---- percentiles ----------------------------------------------------------------------------------------------------
// Nearest-rank (q in [0, 100]) of v (reordered); the rank rule of quest_atlas_split::Pct. Empty: false.
inline bool PctU32(std::vector<uint32_t>& v, double q, uint32_t* out) {
  if (v.empty()) return false;
  size_t rank = size_t((double(v.size()) * q + 99.999999) / 100.0) + (M61_MUTANT == 1 ? 1 : 0);
  rank = std::clamp<size_t>(rank, 1, v.size());
  std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(rank - 1), v.end());
  *out = v[rank - 1];
  return true;
}
// Samples are kept in units of 100 ns (uint32: up to ~7 minutes).
inline uint32_t ToTicks(int64_t ns) {
  if (ns <= 0) return 0;
  const int64_t t = (ns + 50) / 100;
  return t > int64_t(UINT32_MAX) ? UINT32_MAX : uint32_t(t);
}
// One series of a window: the first `cap` samples kept (a window has 300 frames; the probe raises it to its N), all
// counted (n / sum / max).
struct Series {
  static constexpr size_t kCap = 1024;
  size_t cap = kCap;
  std::vector<uint32_t> v;
  uint32_t n = 0, na = 0;
  uint32_t max = 0;
  double sum = 0;  // in ticks
  void Add(uint32_t ticks) {
    if (v.capacity() == 0) v.reserve(320);
    if (v.size() < cap) v.push_back(ticks);
    ++n;
    sum += ticks;
    max = std::max(max, ticks);
  }
  void Na() { ++na; }
  void Clear() {
    v.clear();
    n = na = max = 0;
    sum = 0;
  }
  // "p50/p90/max" in ms (2 decimals) or "na"
  std::string Ms(bool p99 = false) {
    uint32_t p50 = 0, p90 = 0, q99 = 0;
    if (!PctU32(v, 50.0, &p50) || !PctU32(v, 90.0, &p90)) return "na";
    char buf[96];
    if (p99) {
      PctU32(v, 99.0, &q99);
      std::snprintf(buf, sizeof(buf), "%.2f/%.2f/%.2f/%.2f", p50 / 1e4, p90 / 1e4, q99 / 1e4, max / 1e4);
    } else {
      std::snprintf(buf, sizeof(buf), "%.2f/%.2f/%.2f", p50 / 1e4, p90 / 1e4, max / 1e4);
    }
    return buf;
  }
  double MeanMs() const { return n ? sum / n / 1e4 : 0.0; }
};

// ---- lines ----------------------------------------------------------------------------------------------------------
inline constexpr size_t kMaxLine = 1000;
inline constexpr int kClasses = 3;
inline constexpr const char* kClassNames[kClasses] = {"other", "redraw", "hold"};
// Splits `head | body` into lines of at most kMaxLine bytes at field (space) boundaries; continuation lines repeat
// the head with "part=i/n". A field longer than the room is cut (never happens with these formatters).
inline std::vector<std::string> SplitLine(const std::string& head, const std::string& body) {
  std::vector<std::string> fields;
  for (size_t i = 0; i < body.size();) {
    size_t j = body.find(' ', i);
    if (j == std::string::npos) j = body.size();
    if (j > i) fields.push_back(body.substr(i, j - i));
    i = j + 1;
  }
  const size_t room = kMaxLine - (M61_MUTANT == 9 ? 0 : head.size()) - 16;  // " part=99/99 |" + spaces
  std::vector<std::string> bodies(1);
  for (const std::string& f : fields) {
    const std::string g = f.size() > room ? f.substr(0, room) : f;
    if (!bodies.back().empty() && bodies.back().size() + 1 + g.size() > room) bodies.emplace_back();
    if (!bodies.back().empty()) bodies.back() += ' ';
    bodies.back() += g;
  }
  std::vector<std::string> out;
  for (size_t i = 0; i < bodies.size(); ++i) {
    std::string l = head;
    if (bodies.size() > 1) l += " part=" + std::to_string(i + 1) + "/" + std::to_string(bodies.size());
    l += " | " + bodies[i];
    out.push_back(l);
  }
  return out;
}

// The per-class timeline window (item 1).
struct TlWindow {
  Series seg[kClasses][kSegs];
  // gpu / e2e over the exact samples only (kFlGpuExact: the next fence wait on the slot blocked, so gpu_done is the
  // completion; the others are upper bounds); printed as gpu_x / e2e_x next to the mixed gpu / e2e
  Series gpu_x[kClasses], e2e_x[kClasses];
  uint32_t n[kClasses] = {}, na[kClasses] = {};  // frames, frames with any segment na
  uint32_t bound[kClasses][kBounds] = {};
  uint32_t gpu_exact[kClasses] = {};
  uint32_t neg = 0, missing = 0;  // negative differences, frames never claimed / overwritten
  uint32_t logskip = 0;           // frames right after a window log (kFlAfterLog): left out
  uint32_t play_na = 0;           // frames whose play_wait is unknown (item 3 off / no GtaVkPlay frame): play did not compete
  // the pacer gate pairing of the window's guest Presents (PgRing / PgPair; set by the glue before Lines; round 3 / 4):
  // Presents without a gate pass (pace off / not live / pace_point 1 / no camera: 0 at pace_point 0 in game), passes
  // dropped as stale (their frame's Present is gone), passes dropped because the ring was full; (round 4) Presents
  // that took a pass under a guessed game-frame offset (maybe one frame off), offset changes, second passes of a frame
  uint32_t pg_empty = 0, pg_stale = 0, pg_over = 0;
  uint32_t pg_unpin = 0, pg_repin = 0, pg_dup = 0;
  // PP-1: the slot fence wait histogram per class -- frames whose wait was seen, and those that waited >= 0.5 / 1 / 2
  // ms (the m61-fh line, before m61-bound)
  uint32_t fh[kClasses][4] = {};
  void Add(const Frame& f) {
    if ((f.flags & kFlAfterLog) && M61_MUTANT != 14) {
      ++logskip;
      return;
    }
    int64_t s[kSegs];
    bool ok[kSegs];
    Segments(f, s, ok, &neg);
    const int c = f.cls < kClasses ? f.cls : 0;
    ++n[c];
    bool any_na = false;
    for (int i = 0; i < kSegs; ++i) {
      if (ok[i]) seg[c][i].Add(ToTicks(s[i]));
      else {
        seg[c][i].Na();
        any_na = true;
      }
    }
    if (any_na) ++na[c];
    if (!ok[kGplayWait]) ++play_na;
    if (ok[kGfence]) {
      ++fh[c][0];
      fh[c][1] += s[kGfence] >= 500000 ? 1u : 0u;
      fh[c][2] += s[kGfence] >= (M61_MUTANT == 48 ? 500000 : 1000000) ? 1u : 0u;
      fh[c][3] += s[kGfence] >= 2000000 ? 1u : 0u;
    }
    ++bound[c][BoundOf(f, s, ok)];
    const bool exact = (f.flags & kFlGpuExact) != 0;
    if (ok[kGgpu] && exact) ++gpu_exact[c];
    if (exact && ok[kGgpu]) gpu_x[c].Add(ToTicks(s[kGgpu]));
    if (exact && ok[kGe2e]) e2e_x[c].Add(ToTicks(s[kGe2e]));
  }
  void Clear() { *this = TlWindow{}; }
  std::vector<std::string> Lines(uint32_t w) {
    std::vector<std::string> out;
    for (int c : {1, 2, 0}) {
      if (!n[c]) continue;
      char head[96];
      std::snprintf(head, sizeof(head), "GTA4CPU m61-tl w=%u cls=%s n=%u na=%u", w, kClassNames[c], n[c], na[c]);
      std::string body;
      for (int i = 0; i < kSegs; ++i) {
        if (!body.empty()) body += ' ';
        body += std::string(kSegNames[i]) + "=" + seg[c][i].Ms();
        if (i == kGgpu && seg[c][i].n) body += "(x" + std::to_string(100 * gpu_exact[c] / seg[c][i].n) + ")";
      }
      body += " gpu_x=" + gpu_x[c].Ms() + " e2e_x=" + e2e_x[c].Ms();
      for (std::string& l : SplitLine(head, body)) out.push_back(l);
    }
    // GTA4CPU m61-fh w=<w> | redraw n=<frames> f=<fence seen> ge05= ge1= ge2= | hold .. | other ..
    {
      std::string l = "GTA4CPU m61-fh w=" + std::to_string(w);
      for (int c : {1, 2, 0}) {
        char sec[128];
        std::snprintf(sec, sizeof(sec), " | %s n=%u f=%u ge05=%u ge1=%u ge2=%u", kClassNames[c], n[c], fh[c][0],
                      fh[c][1], fh[c][2], fh[c][3]);
        l += sec;
      }
      out.push_back(l);
    }
    std::string b;
    char head[64];
    std::snprintf(head, sizeof(head), "GTA4CPU m61-bound w=%u", w);
    std::string body;
    for (int c : {1, 2, 0}) {
      if (!body.empty()) body += " | ";
      body += kClassNames[c];
      for (int k = 0; k < kBounds; ++k) body += std::string(" ") + kBoundNames[k] + "=" + std::to_string(bound[c][k]);
    }
    char tail[256];
    std::snprintf(tail, sizeof(tail),
                  " | neg=%u missing=%u logskip=%u play_na=%u pg_empty=%u pg_stale=%u pg_over=%u pg_unpin=%u pg_repin=%u"
                  " pg_dup=%u",
                  neg, missing, logskip, play_na, pg_empty, pg_stale, pg_over, pg_unpin, pg_repin, pg_dup);
    out.push_back(std::string(head) + " | " + body + tail);
    return out;
  }
};

// ---- item 2: cpu_buckets deltas per class ---------------------------------------------------------------------------
enum ClsKey : uint8_t {
  kCFrame, kCWait, kCFinish, kCPublish, kCCbSetup, kCCbSetupCpu, kCPrepTex, kCPrepTexCpu, kCRecord, kCRecordCpu,
  kCStereoEnd, kCSubmit, kCNdp, kCNdpAf, kCIdx, kCUp, kCDraw, kCResolve, kCOther, kCPftWalk, kClsKeys
};
inline constexpr const char* kClsNames[kClsKeys] = {
    "frame",      "wait",   "finish_present", "publish", "cb_setup", "cb_setup_cpu", "prep_tex",
    "prep_tex_cpu", "record", "record_cpu",   "stereo_end", "submit", "c_ndp",      "c_ndp_af",
    "c_idx",      "c_up",   "c_draw",         "c_resolve", "c_other", "pft_walk"};
// A running total's per-frame delta; a total below the previous one = the window was reset (previous := 0).
inline uint64_t Delta(uint64_t cur, uint64_t prev) { return cur >= prev || M61_MUTANT == 4 ? cur - prev : cur; }
struct ClsWindow {
  Series s[kClasses][kClsKeys];
  uint32_t n[kClasses] = {};
  uint8_t level = 0;
  bool mixed = false;  // the cpu_buckets level or clock changed inside the window
  // vals: ns per key; have: bit k = key k ran (level-dependent).
  void Add(uint8_t cls, const uint64_t vals[kClsKeys], uint32_t have) {
    const int c = cls < kClasses ? cls : 0;
    ++n[c];
    for (int k = 0; k < kClsKeys; ++k) {
      if (have & (1u << k)) s[c][k].Add(ToTicks(int64_t(vals[k])));
      else s[c][k].Na();
    }
  }
  void Clear() { *this = ClsWindow{}; }
  std::vector<std::string> Lines(uint32_t w, const char* clk) {
    std::vector<std::string> out;
    for (int c : {1, 2, 0}) {
      if (!n[c]) continue;
      char head[128];
      std::snprintf(head, sizeof(head), "GTA4CPU m61-cls w=%u cls=%s n=%u lvl=%u clk=%s mixed=%d", w, kClassNames[c],
                    n[c], level, clk, mixed ? 1 : 0);
      std::string body;
      for (int k = 0; k < kClsKeys; ++k) {
        if (!body.empty()) body += ' ';
        body += std::string(kClsNames[k]) + "=" + s[c][k].Ms();
      }
      for (std::string& l : SplitLine(head, body)) out.push_back(l);
    }
    return out;
  }
};

// ---- item 3: GtaVkPlay per frame ------------------------------------------------------------------------------------
inline constexpr int kPlayBins = 8;
inline int PlayBin(uint32_t ordinal) {
  return int(std::min<uint32_t>(ordinal / (M61_MUTANT == 6 ? 4u : 8u), kPlayBins - 1));
}
// GtaVkPlay-private until handed over at the frame's close (the M1 tail, or the synchronous Drain's return).
struct PlayAcc {
  uint32_t frame = 0;  // the recorder frame handed off (quest_xr::M61RecStamp's return), 0 unknown
  uint32_t chunks = 0;
  uint32_t backlog_cmds = 0;  // published, unplayed commands at the hand-off (recorder)
  int64_t qdelay_sum = 0, qdelay_max = 0;
  int64_t idle_ns = 0;     // GtaVkPlay slept for a chunk while the frame was open
  int64_t play_ns = 0;     // chunk play wall (right-eye replays inside it excluded)
  int64_t replay_ns = 0;   // right-eye replay wall
  int64_t tail_ns = 0;     // the M1 tail (End + Submit + publication)
  int64_t tail_in_play_ns = 0;  // the part of tail_ns that ran INSIDE a played chunk (so inside play_ns; round 2)
  int64_t last_qdelay = 0;      // the queue delay of the frame's last chunk (publish -> play start; round 2)
  int64_t lead_idle_ns = 0;     // GtaVkPlay slept right before the frame's first chunk (round 2)
  bool partial = false;         // the first frame after bit 8 came on: some of its chunks were not framed (round 2)
  int64_t cpu_ns = -1;     // GtaVkPlay thread CPU of the frame (-1 unknown)
  int64_t wall_ns = -1;    // first chunk start .. close
  int64_t bin_qd[kPlayBins] = {}, bin_idle[kPlayBins] = {};
  uint32_t bin_n[kPlayBins] = {};
  // one played chunk: its ordinal in the frame, queue delay (play start - publish), idle slept before it (open frame
  // only), play wall (incl. any replay inside it: subtract the replay separately)
  void Chunk(int64_t qdelay, int64_t idle, int64_t play) {
    const int b = PlayBin(chunks);
    ++chunks;
    if (qdelay < 0) qdelay = 0;
    last_qdelay = qdelay;
    qdelay_sum += qdelay;
    qdelay_max = std::max(qdelay_max, qdelay);
    idle_ns += idle;
    play_ns += play;
    bin_qd[b] += qdelay;
    bin_idle[b] += idle;
    ++bin_n[b];
  }
  void Replay(int64_t ns) { replay_ns += ns; }
  // the bound rule's play_wait (round 2): the last chunk's queue delay net of the time GtaVkPlay slept in the frame
  // (before its first chunk and between its chunks). A GtaVkPlay that slept was not saturated: its queue at the
  // hand-off is publication timing (commands published late in the recording), a latency, not the frame's bound.
  int64_t PlayWait() const {
    const int64_t slack = M61_MUTANT == 28 ? 0 : M61_MUTANT == 29 ? idle_ns : lead_idle_ns + idle_ns;
    return std::max<int64_t>(0, last_qdelay - slack);
  }
  // play wall net of the replays run inside the chunks and of the M1 tail run inside the tail chunk (the tail is
  // printed as tail; before, it was in play too and the report's right share counted it twice)
  int64_t PlayNet() const {
    return std::max<int64_t>(0, play_ns - replay_ns - (M61_MUTANT == 24 ? 0 : tail_in_play_ns));
  }
};
// Two recorder parts of one frame (T-hold flush parts): their GtaVkPlay accumulators summed.
inline void AddPlay(PlayAcc* to, const PlayAcc& a) {
  to->chunks += a.chunks;
  to->backlog_cmds = std::max(to->backlog_cmds, a.backlog_cmds);
  to->qdelay_sum += a.qdelay_sum;
  to->qdelay_max = std::max(to->qdelay_max, a.qdelay_max);
  to->idle_ns += a.idle_ns;
  to->play_ns += a.play_ns;
  to->replay_ns += a.replay_ns;
  to->tail_ns += a.tail_ns;
  to->tail_in_play_ns += a.tail_in_play_ns;
  to->last_qdelay = std::max(to->last_qdelay, a.last_qdelay);
  if (M61_MUTANT != 30) to->lead_idle_ns += a.lead_idle_ns;
  to->partial = to->partial || a.partial;
  to->cpu_ns = to->cpu_ns >= 0 && a.cpu_ns >= 0 ? to->cpu_ns + a.cpu_ns : -1;
  to->wall_ns = to->wall_ns >= 0 && a.wall_ns >= 0 ? to->wall_ns + a.wall_ns : -1;
  for (int b = 0; b < kPlayBins; ++b) {
    to->bin_qd[b] += a.bin_qd[b];
    to->bin_idle[b] += a.bin_idle[b];
    to->bin_n[b] += a.bin_n[b];
  }
}
// GtaVkPlay's frame framing (quest/stereo/stereo_tape.cpp). DeferWorker calls Begin before a chunk and End after it;
// the M1 tail lambda runs INSIDE the frame's last chunk and calls Tail: the frame then closes at that chunk's End (the
// tail chunk belongs to its frame; the sleep before the next frame's first chunk is outside every frame). Tail outside
// a chunk (the worker's bit latched off) returns false: the caller closes at once. The synchronous Drain path closes
// from the recorder with Close directly (GtaVkPlay idle).
// The frame's backlog (the commands its hand-off left unplayed) comes with its own tail / close (it was one global the
// next hand-off could overwrite after the M1 tail released the recorder, before the old frame's chunk ended and closed
// it): Tail keeps it with the pending frame.
struct PlayFramer {
  PlayAcc acc;
  int64_t t0 = 0, cpu0 = -1;  // the frame's first chunk start / thread CPU there
  bool in_chunk = false, pend = false, was_open = false;
  bool partial = false;  // Restart(): the frame being framed began before bit 8 came on (round 2)
  int64_t chunk_idle = 0;
  uint32_t pend_frame = 0;
  int64_t pend_tail = 0;
  uint32_t pend_backlog = 0;  // the pending frame's hand-off backlog (F5)
  bool Open() const { return acc.chunks != 0; }
  // tc0: the chunk's start; idle0: when the worker began to sleep for it (0: it did not); cpu: the thread CPU now when
  // !Open() (the caller reads it only then), else ignored
  void Begin(int64_t tc0, int64_t idle0, int64_t cpu) {
    in_chunk = true;
    was_open = Open();
    if (!was_open) {
      t0 = tc0;
      cpu0 = cpu;
      acc.lead_idle_ns = idle0 && tc0 > idle0 ? tc0 - idle0 : 0;
    }
    // idle counts only while the frame is open (a chunk of it was played before the sleep)
    chunk_idle = idle0 && was_open && tc0 > idle0 ? tc0 - idle0 : 0;
  }
  // the M1 tail ran inside the current chunk: the frame closes at End. False: not inside a chunk (close now).
  bool Tail(uint32_t frame, int64_t tail_ns, uint32_t backlog) {
    if (!in_chunk || M61_MUTANT == 16) return false;
    pend = true;
    pend_frame = frame;
    pend_tail = tail_ns;
    if (M61_MUTANT != 47) pend_backlog = backlog;
    return true;
  }
  // the chunk played (qdelay: its start - publish, 0 unknown; tc0 / t1 its start / end). True: a Tail is pending,
  // the caller closes the frame now with Close(pend_frame, pend_tail, t1, cpu, pend_backlog).
  bool End(int64_t qdelay, int64_t tc0, int64_t t1) {
    in_chunk = false;
    acc.Chunk(qdelay, chunk_idle, t1 - tc0);
    chunk_idle = 0;
    return pend;
  }
  // the frame's accumulator, closed at `now` (cpu_now < 0: no CPU read, e.g. the recorder after the Drain); resets
  PlayAcc Close(uint32_t frame, int64_t tail_ns, int64_t now, int64_t cpu_now, uint32_t backlog) {
    PlayAcc out = acc;
    out.tail_ns = tail_ns;
    // (closed at the tail chunk's End: the tail ran inside that chunk; a synchronous / outside-chunk close: not)
    out.tail_in_play_ns = pend || M61_MUTANT == 33 ? tail_ns : 0;
    out.partial = partial && M61_MUTANT != 25;
    out.backlog_cmds = backlog;
    if (out.chunks) {
      out.wall_ns = now - t0;
      out.cpu_ns = cpu_now >= 0 && cpu0 >= 0 && cpu_now >= cpu0 ? cpu_now - cpu0 : -1;
    }
    out.frame = frame;
    Reset();
    return out;
  }
  // GtaVkPlay saw bit 8 come on (it was off for at least one chunk): a frame left open by the earlier on period is
  // dropped, and the frame now starting is marked partial (its first chunks may have played unframed) (round 2)
  void Restart() {
    Reset();
    partial = true;
  }
  void Reset() {
    acc = PlayAcc{};
    partial = false;
    t0 = 0;
    cpu0 = -1;
    pend = false;
    pend_frame = 0;
    pend_tail = 0;
    pend_backlog = 0;
    chunk_idle = 0;
  }
};

struct PlayWindow {
  Series qdelay[kClasses], idle[kClasses], play[kClasses], replay[kClasses], tail[kClasses], vk_cpu[kClasses],
      vk_wall[kClasses], backlog[kClasses];
  double chunks[kClasses] = {};
  double bin_qd[kClasses][kPlayBins] = {}, bin_idle[kClasses][kPlayBins] = {};
  uint32_t bin_n[kClasses][kPlayBins] = {};
  uint32_t n[kClasses] = {};
  void Add(uint8_t cls, const PlayAcc& a) {
    const int c = cls < kClasses ? cls : 0;
    ++n[c];
    chunks[c] += a.chunks;
    qdelay[c].Add(ToTicks(a.chunks ? a.qdelay_sum / a.chunks : 0));
    idle[c].Add(ToTicks(a.idle_ns));
    play[c].Add(ToTicks(a.PlayNet()));
    replay[c].Add(ToTicks(a.replay_ns));
    tail[c].Add(ToTicks(a.tail_ns));
    if (a.cpu_ns >= 0) vk_cpu[c].Add(ToTicks(a.cpu_ns));
    else vk_cpu[c].Na();
    if (a.wall_ns >= 0) vk_wall[c].Add(ToTicks(a.wall_ns));
    else vk_wall[c].Na();
    backlog[c].Add(a.backlog_cmds * 10000u);  // (commands, printed through Ms(): x 1e4 ticks = the count)
    for (int b = 0; b < kPlayBins; ++b) {
      bin_qd[c][b] += double(a.bin_qd[b]);
      bin_idle[c][b] += double(a.bin_idle[b]);
      bin_n[c][b] += a.bin_n[b];
    }
  }
  void Clear() { *this = PlayWindow{}; }
  std::vector<std::string> Lines(uint32_t w) {
    std::vector<std::string> out;
    for (int c : {1, 2, 0}) {
      if (!n[c]) continue;
      char head[96];
      std::snprintf(head, sizeof(head), "GTA4CPU m61-play w=%u cls=%s n=%u", w, kClassNames[c], n[c]);
      char b0[64];
      std::snprintf(b0, sizeof(b0), "chunks=%.1f", chunks[c] / n[c]);
      std::string bl = backlog[c].Ms();
      if (bl != "na") {  // counts: drop the two decimals
        std::string r;
        for (size_t i = 0; i < bl.size();) {
          size_t j = bl.find('/', i);
          if (j == std::string::npos) j = bl.size();
          const std::string f = bl.substr(i, j - i);
          if (!r.empty()) r += '/';
          r += f.substr(0, f.find('.'));
          i = j + 1;
        }
        bl = r;
      }
      std::string body = std::string(b0) + " backlog_cmds=" + bl + " qdelay=" + qdelay[c].Ms() +
                         " play_idle=" + idle[c].Ms() + " play=" + play[c].Ms() + " replay=" + replay[c].Ms() +
                         " tail=" + tail[c].Ms() + " vk_cpu=" + vk_cpu[c].Ms() + " vk_wall=" + vk_wall[c].Ms();
      std::string qd = " qd_bin=", id = " idle_bin=";
      for (int b = 0; b < kPlayBins; ++b) {
        char x[32];
        // mean per chunk of that bin (ms); idle: per frame (ms)
        std::snprintf(x, sizeof(x), "%s%.2f", b ? "," : "", bin_n[c][b] ? bin_qd[c][b] / bin_n[c][b] / 1e6 : 0.0);
        qd += x;
        std::snprintf(x, sizeof(x), "%s%.2f", b ? "," : "", bin_idle[c][b] / n[c] / 1e6);
        id += x;
      }
      body += " |" + qd + id;
      for (std::string& l : SplitLine(head, body)) out.push_back(l);
    }
    return out;
  }
};
// Parser twin (m61_report.py): reach = 1 when play_idle p50 > 1 ms and the qd bins are flat.
inline bool QdFlat(const double bins[kPlayBins]) { return bins[kPlayBins - 1] < 2.0 * bins[0] + 0.2; }

// ---- item 4a: the guest frame-complete poll -------------------------------------------------------------------------
// Per polling thread: an episode opens at the first poll with pending >= 2, closes at the first poll with pending < 2.
// A poll more than kPollGapNs after the previous one means the guest stopped polling (it left its wait loop); an open
// episode then ends at its LAST poll (counted in `cut`; a single isolated poll with pending >= 2 is no episode).
// The only caller (sub_828BF420) polls in a loop with a 250 us sleep, so a gap of a few ms is the scheduler preempting
// the poller INSIDE one wait, not a new episode: the gap is 15 ms now (above any preemption seen, below one frame at 45
// fps), it was 2 ms (that cut real waits and moved them into title unexpl). Poll's optional cpu (the poller's thread
// CPU, < 0 unknown) and blk (its rex wait-accounting sum) give each closed episode's off-CPU time OUTSIDE rex waits
// (the hook's raw nanosleep): last_off, summed in off_ns (the title subtracts its own from unexpl).
inline constexpr int64_t kPollGapNs = 15000000;
struct PollEp {
  bool open = false;
  int64_t t_open = 0, t_last = 0;
  int64_t cpu_open = -1, blk_open = 0, cpu_last = -1, blk_last = 0;
  bool last_cut = false;  // the episode returned by the last Poll ended at a gap (its sig_to_seen is not "now")
  int64_t last_off = 0;   // the off-CPU time outside rex waits of the episode returned by the last Poll (0 unknown)
  // window totals
  uint64_t polls = 0, episodes = 0, cut = 0;
  int64_t wait_ns = 0, off_ns = 0;
  // off-CPU outside rex waits of an episode of wall d from (cpu0, blk0) to (cpu1, blk1); 0 when the CPU is unknown
  static int64_t Off(int64_t d, int64_t cpu0, int64_t blk0, int64_t cpu1, int64_t blk1) {
    if (cpu0 < 0 || cpu1 < cpu0 || blk1 < blk0) return 0;
    const int64_t off = d - (cpu1 - cpu0) - (M61_MUTANT == 26 ? 0 : blk1 - blk0);
    return off > 0 ? off : 0;
  }
  // returns the closed episode's wall (> 0) at a closing poll, else 0
  int64_t Poll(int64_t now, uint32_t pending, int64_t cpu = -1, int64_t blk = 0) {
    ++polls;
    last_cut = false;
    last_off = 0;
    int64_t closed = 0;
    if (open && now - t_last > kPollGapNs && M61_MUTANT != 17) {  // (open: t_last is set)
      open = false;
      ++cut;
      if (t_last > t_open) {
        closed = t_last - t_open;
        ++episodes;
        wait_ns += closed;
        last_cut = true;
        last_off = M61_MUTANT == 31 ? Off(closed, cpu_open, blk_open, cpu, blk)
                                    : Off(closed, cpu_open, blk_open, cpu_last, blk_last);
        off_ns += last_off;
      }
    }
    t_last = now;
    cpu_last = cpu;
    blk_last = blk;
    if (pending >= (M61_MUTANT == 5 ? 1u : 2u)) {
      if (!open) {
        open = true;
        t_open = now;
        cpu_open = cpu;
        blk_open = blk;
      }
      return closed;
    }
    if (!open) return closed;
    open = false;
    const int64_t d = std::max<int64_t>(1, now - t_open);
    ++episodes;
    wait_ns += d;
    last_off = Off(d, cpu_open, blk_open, cpu, blk);
    off_ns += last_off;
    return d;
  }
};
struct GwWindow {
  int32_t tid = 0;
  char comm[20] = {};
  bool same_as_title = false;
  uint64_t polls = 0, episodes = 0, cut = 0;
  int64_t wait_ns = 0;
  Series ep, sig_to_seen;
  double wait_cls[kClasses] = {};
  uint32_t n_cls[kClasses] = {};
  void Clear() { *this = GwWindow{}; }
  std::string Line(uint32_t w, double frames) {
    char buf[640];
    const double f = frames > 0 ? frames : 1;
    std::snprintf(buf, sizeof(buf),
                  "GTA4CPU m61-gw w=%u tid=%d comm=%s same_as_title=%d | polls_pf=%.1f episodes_pf=%.2f cut_pf=%.2f "
                  "ep_ms=%s wait_ms_pf=%.2f sig_to_seen_ms=%s | redraw wait_ms_pf=%.2f hold wait_ms_pf=%.2f "
                  "other wait_ms_pf=%.2f",
                  w, tid, comm[0] ? comm : "na", same_as_title ? 1 : 0, polls / f, episodes / f, cut / f,
                  ep.Ms().c_str(), wait_ns / 1e6 / f, sig_to_seen.Ms().c_str(),
                  n_cls[1] ? wait_cls[1] / 1e6 / n_cls[1] : 0.0, n_cls[2] ? wait_cls[2] / 1e6 / n_cls[2] : 0.0,
                  n_cls[0] ? wait_cls[0] / 1e6 / n_cls[0] : 0.0);
    return buf;
  }
};

// ---- item 4b: the title's blocked time ------------------------------------------------------------------------------
// unexpl = wall - cpu - sum(blk) - gate - pgate - fwait_off (clamped at 0, counted in *neg). blk is the OFF-CPU time
// inside the rex wait primitives (threading_posix.cpp subtracts the thread's CPU inside a wait, e.g. APCs of an
// alertable wait: they are in cpu). fwait (the poll episodes' wall) is not subtracted as a whole: its CPU and any rex
// wait are in cpu / blk already; its off-CPU part OUTSIDE rex waits (the frame-wait hook's raw nanosleep,
// title_fwait_off) and the camera-hook pacer gate on the title thread (pthread condvar, title_pgate) are subtracted -
// neither is seen by the rex wait accounting, so both landed in unexpl before.
inline int64_t Unexplained(const Frame& f, int64_t gate_ns, uint32_t* neg) {
  int64_t u = f.title_wall - f.title_cpu - gate_ns - (M61_MUTANT == 18 ? f.title_fwait : 0);
  if (M61_MUTANT != 27) u -= f.title_pgate + f.title_fwait_off;
  for (int k = 0; k < kWaitKinds; ++k) u -= f.title_blk[k];
  if (u < 0 && M61_MUTANT != 7) {
    if (neg) ++*neg;
    return 0;
  }
  return u;
}
struct TitleWindow {
  Series wall[kClasses], cpu[kClasses], blk[kClasses][kWaitKinds], gate[kClasses], fwait[kClasses], unexpl[kClasses];
  // (round 3, N2) the UPDATE thread's camera-hook gate wait paired with this title frame's Present (Frame::pace_gate_ns,
  // PgRing): at pace_point 0 the lock-36 hold is there, not in `gate` (the title's OWN pacer waits: t_gate at
  // pace_point 1 + camera-hook waits only if the hook ran on the title thread). Not a term of the title's wall: the
  // title sees the hold as time blocked on the update thread (its rex waits); ugate says how much of that was the grid.
  Series ugate[kClasses];
  double calls[kClasses][kWaitKinds] = {};
  uint32_t n[kClasses] = {}, neg = 0;
  int32_t tid = 0;
  void Add(const Frame& f) {
    if (!(f.flags & kFlTitle)) return;
    const int c = f.cls < kClasses ? f.cls : 0;
    ++n[c];
    const int64_t g = f.t[kSCaptureEnd] && f.t[kSTitleReleased] >= f.t[kSCaptureEnd]
                          ? f.t[kSTitleReleased] - f.t[kSCaptureEnd] : 0;
    wall[c].Add(ToTicks(f.title_wall));
    cpu[c].Add(ToTicks(f.title_cpu));
    for (int k = 0; k < kWaitKinds; ++k) {
      blk[c][k].Add(ToTicks(f.title_blk[k]));
      calls[c][k] += f.title_calls[k];
    }
    gate[c].Add(ToTicks(g + f.title_pgate));  // (both gates: TitleAfterPresent's and the camera hook's on this thread)
    if (f.pace_gate_ns >= 0 && M61_MUTANT != 40) ugate[c].Add(ToTicks(f.pace_gate_ns));
    else ugate[c].Na();
    fwait[c].Add(ToTicks(f.title_fwait));
    unexpl[c].Add(ToTicks(Unexplained(f, g, &neg)));
  }
  void Clear() { *this = TitleWindow{}; }
  std::vector<std::string> Lines(uint32_t w) {
    std::vector<std::string> out;
    for (int c : {1, 2, 0}) {
      if (!n[c]) continue;
      char head[112];
      std::snprintf(head, sizeof(head), "GTA4CPU m61-title w=%u cls=%s n=%u tid=%d neg=%u", w, kClassNames[c], n[c],
                    tid, neg);
      std::string body = "wall=" + wall[c].Ms() + " cpu=" + cpu[c].Ms();
      for (int k = 0; k < kWaitKinds; ++k) body += std::string(" ") + kWaitKindNames[k] + "=" + blk[c][k].Ms();
      body += " gate=" + gate[c].Ms() + " fwait=" + fwait[c].Ms() + " unexpl=" + unexpl[c].Ms() + " ugate=" + ugate[c].Ms() +
              " | calls_pf";
      for (int k = 0; k < kWaitKinds; ++k) {
        char x[48];
        std::snprintf(x, sizeof(x), " %s=%.1f", kWaitKindNames[k], calls[c][k] / n[c]);
        body += x;
      }
      for (std::string& l : SplitLine(head, body)) out.push_back(l);
    }
    return out;
  }
};

// ---- item 4c: schedstat ---------------------------------------------------------------------------------------------
struct SchedStat {
  uint64_t run_ns = 0, delay_ns = 0, slices = 0;
};
// "/proc/<pid>/task/<tid>/schedstat": "<run ns> <run-queue wait ns> <timeslices>\n". False on short / bad text.
inline bool ParseSchedStat(const char* text, SchedStat* out) {
  if (!text) return false;
  unsigned long long a = 0, b = 0, c = 0;
  int used = 0;
  const int got = std::sscanf(text, "%llu %llu %llu%n", &a, &b, &c, &used);
  if (got != 3 && !(M61_MUTANT == 11 && got == 2)) return false;
  out->run_ns = a;
  out->delay_ns = b;
  out->slices = c;
  return true;
}
enum SchedRole : uint8_t { kRoleRec, kRoleWrk, kRoleTitle, kRoleVkplay, kRoleRetirer, kRoleGpoll, kSchedRoles };
inline constexpr const char* kSchedRoleNames[kSchedRoles] = {"rec", "wrk", "title", "vkplay", "retirer", "gpoll"};
// One role's part of the m61-sched line from two reads over `frames` recorder frames.
inline std::string SchedPart(int role, bool have, const SchedStat& a, const SchedStat& b, double frames) {
  char buf[128];
  if (!have || frames <= 0 || b.run_ns < a.run_ns || b.delay_ns < a.delay_ns || b.slices < a.slices) {
    std::snprintf(buf, sizeof(buf), "%s na", kSchedRoleNames[role]);
  } else {
    std::snprintf(buf, sizeof(buf), "%s run=%.2f delay=%.2f slices=%.1f", kSchedRoleNames[role],
                  double(b.run_ns - a.run_ns) / 1e6 / frames, double(b.delay_ns - a.delay_ns) / 1e6 / frames,
                  double(b.slices - a.slices) / frames);
  }
  return buf;
}

// ---- item 5: the scope clock of gta4_quest_cpu_buckets_clock --------------------------------------------------------
// Thread roles of the scope clock (thread-local byte): 0 other (title, ...), 1 recorder, 2 worker. The clock is the
// thread's CPU clock when the role's bit is set (title: never), else the wall clock.
inline bool ScopeClockCpu(uint8_t role, uint32_t clock_bits) {
  return (role != 0 || M61_MUTANT == 10) && (clock_bits & (role ? role : 1u)) != 0;
}
inline const char* ClockName(uint32_t clock_bits, uint8_t role_bit, bool mixed) {
  if (mixed) return "mixed";
  return (clock_bits & role_bit) ? "cpu" : "wall";
}

// ---- item 6: the PFT walk kinds -------------------------------------------------------------------------------------
enum WalkKind : uint8_t { kWkNone, kWkAlias, kWkNonDraw, kWkCarrier, kWkDraw, kWkHFill, kWalkKinds };
inline constexpr const char* kWalkKindNames[kWalkKinds] = {"other", "alias", "nondraw", "carrier", "draw", "hfill"};
static_assert(kWkHFill == kWkDraw + 1, "the draw site stores kWkDraw + holder flag");
// One walk: Top(now, kind) at every iteration's top charges the time since the previous top to the kind the previous
// iteration stored; End(now, kind) closes the last iteration.
struct WalkAcc {
  bool open = false;
  int64_t t_prev = 0;
  uint32_t interval0 = 0;
  // window totals
  int64_t ns[kWalkKinds] = {};
  uint64_t n[kWalkKinds] = {};
  uint64_t walks = 0, replays = 0, reads = 0;
  void Begin(int64_t now, uint32_t interval) {
    if (open) ++replays;  // a walk restarted without its end (capacity fallback replays the walk): the first discarded
    open = true;
    t_prev = 0;
    interval0 = interval;
    (void)now;
  }
  void Top(int64_t now, uint8_t prev_kind) {
    if (!open) return;
    ++reads;
    if (t_prev || M61_MUTANT == 8) {
      const int k = prev_kind < kWalkKinds ? prev_kind : 0;
      ns[k] += now - t_prev;
      ++n[k];
    }
    t_prev = now;
  }
  // returns the interval bumps of the walk (end - begin), or -1 without a begin
  int64_t End(int64_t now, uint8_t last_kind, uint32_t interval) {
    if (!open) return -1;
    ++reads;
    if (t_prev) {
      const int k = last_kind < kWalkKinds ? last_kind : 0;
      ns[k] += now - t_prev;
      ++n[k];
    }
    open = false;
    ++walks;
    return int64_t(interval - interval0);
  }
};
struct WalkWindow {
  WalkAcc acc[kClasses];  // (the totals of one class: the walk's frame class is known at its end)
  Series bumps[kClasses];
  uint32_t frames[kClasses] = {};
  double read_ns = 33.5;  // one QcpuNowNs read (measured by quest/m61/m61.inc with the walk's own clock)
  void Clear() {
    const double r = read_ns;
    *this = WalkWindow{};
    read_ns = r;
  }
  // A kind's time net of the instrument: every charged interval holds exactly one clock read (the Top / End that
  // closed it), so n[k] reads come off; clamped at 0. walk_reads_ms stays the total.
  double NetMs(const WalkAcc& a, int k) const {
    const double net = double(a.ns[k]) - (M61_MUTANT == 19 ? 0.0 : double(a.n[k]) * read_ns);
    return net > 0 ? net / 1e6 : 0.0;
  }
  std::vector<std::string> Lines(uint32_t w) {
    std::vector<std::string> out;
    for (int c : {1, 2, 0}) {
      if (!frames[c]) continue;
      const WalkAcc& a = acc[c];
      const double f = frames[c];
      char head[96];
      std::snprintf(head, sizeof(head), "GTA4CPU m61-walk w=%u cls=%s n=%u", w, kClassNames[c], frames[c]);
      uint64_t iters = 0;
      double sum = 0;
      for (int k = 0; k < kWalkKinds; ++k) {
        iters += a.n[k];
        sum += NetMs(a, k) / f;
      }
      char b[128];
      std::snprintf(b, sizeof(b), "iters=%.0f", iters / f);
      std::string body = b;
      for (int k = kWkAlias; k < kWalkKinds; ++k) {
        std::snprintf(b, sizeof(b), " %s=%.3f(%.0f)", kWalkKindNames[k], NetMs(a, k) / f, a.n[k] / f);
        body += b;
      }
      std::snprintf(b, sizeof(b), " other=%.3f(%.0f) sum=%.3f | bumps=", NetMs(a, 0) / f, a.n[0] / f, sum);
      body += b;
      body += bumps[c].Ms();  // (counts x 1e4 ticks: printed as count.00)
      std::snprintf(b, sizeof(b), " | walk_reads_ms=%.3f replays=%llu", a.reads * read_ns / 1e6 / f,
                    (unsigned long long)a.replays);
      body += b;
      for (std::string& l : SplitLine(head, body)) out.push_back(l);
    }
    return out;
  }
};

// ---- item 8: the probe ----------------------------------------------------------------------------------------------
struct ProbeTrip {
  int64_t wake = 0, back = 0, rt = 0;
  int32_t cpu = -1;
};
struct ProbeStats {
  static constexpr size_t kMaxTrips = 4096;  // gta4_quest_m61_probe range: every trip of a phase kept
  Series wake, back, rt;
  int64_t disp_cpu_ns = 0;
  uint32_t n = 0;
  uint32_t cpu_n[16] = {};
  ProbeStats() { wake.cap = back.cap = rt.cap = kMaxTrips; }
  void Add(const ProbeTrip& t) {
    ++n;
    wake.Add(ToTicks(t.wake));
    back.Add(ToTicks(t.back));
    rt.Add(ToTicks(t.rt));
    if (t.cpu >= 0 && t.cpu < 16) ++cpu_n[t.cpu];
  }
  // microseconds, p50/p90/p99/max
  static std::string Us(Series& s) {
    uint32_t a = 0, b = 0, c = 0;
    if (!PctU32(s.v, 50, &a) || !PctU32(s.v, 90, &b) || !PctU32(s.v, 99, &c)) return "na";
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%.1f/%.1f/%.1f/%.1f", a / 10.0, b / 10.0, c / 10.0, s.max / 10.0);
    return buf;
  }
  std::string Line(const char* set, const char* phase, const char* join) {
    char head[160];
    std::snprintf(head, sizeof(head), "GTA4CPU m61-probe set=%s phase=%s join=%s n=%u", set, phase, join, n);
    char d[48];
    std::snprintf(d, sizeof(d), "%.2f", n ? disp_cpu_ns / 1e3 / n : 0.0);
    std::string body = "wake_us=" + Us(wake) + " back_us=" + Us(back) + " rt_us=" + Us(rt) + " disp_cpu_us=" + d +
                       " | cpu=";
    bool first = true;
    for (int i = 0; i < 16; ++i) {
      if (!cpu_n[i]) continue;
      if (!first) body += ',';
      body += std::to_string(i) + ":" + std::to_string(cpu_n[i]);
      first = false;
    }
    if (first) body += "na";
    return std::string(head) + " | " + body;
  }
};
// The cpu bits a probe worker pins to: mask 0 = unpinned = every core (the worker is created by the recorder and
// would otherwise inherit its ThreadRole pin, 3c), as mask 0 means everywhere else.
inline uint32_t ProbeCpuBits(uint32_t mask) { return mask || M61_MUTANT == 20 ? mask : 0xFFFFFFFFu; }
// "3,3c,0" -> masks (hex, at most 8); a bad entry is skipped.
inline std::vector<uint32_t> ParseProbeSets(const char* text) {
  std::vector<uint32_t> out;
  if (!text || !*text) text = "3,3c,0";
  const char* p = text;
  while (*p && out.size() < 8) {
    char* end = nullptr;
    const unsigned long v = std::strtoul(p, &end, 16);
    if (end != p) out.push_back(uint32_t(v));
    p = end && end != p ? end : p + 1;
    while (*p == ',' || *p == ' ') ++p;
  }
  return out;
}

// ---- item 9: FCmd / tape counters -----------------------------------------------------------------------------------
struct FcmdWindow {
  uint64_t frames = 0, fcmd = 0, blob = 0, calls = 0, tape = 0, tape_bytes = 0;
  void Clear() { *this = FcmdWindow{}; }
  std::string Line(uint32_t w) const {
    char buf[320];
    const double f = frames ? double(frames) : 1.0;
    std::snprintf(buf, sizeof(buf),
                  "GTA4CPU m61-fcmd w=%u n=%llu rate=0 | fcmd_pf=%.0f blob_kb_pf=%.1f calls_pf=%.1f tape_pf=%.0f "
                  "tape_kb_pf=%.1f | est_ms_pf=na",
                  w, (unsigned long long)frames, fcmd / f, blob / 1024.0 / f, calls / f, tape / f,
                  tape_bytes / 1024.0 / f);
    return buf;
  }
};

// ---- self -----------------------------------------------------------------------------------------------------------
struct SelfInfo {
  uint32_t bits = 0, wrap = 0;
  const char* clk = "wall";
  double now_ns = 0, cpu_ns = 0;
  uint64_t stamps[4] = {};  // rec, wrk, title, play
  double frames = 0;
  double fin_us = 0, log_us = 0;
  uint32_t fence_outside = 0, lost = 0, probe = 0;
  uint32_t jobs0 = 0;  // recorder jobs of the window without a timeline frame (T-hold flush parts; in `frames`)
  std::string Line(uint32_t w) const {
    char buf[560];
    const double f = frames > 0 ? frames : 1;
    std::snprintf(buf, sizeof(buf),
                  "GTA4CPU m61-self w=%u bits=%u wrap=%u clk=%s now_ns=%.1f cpu_ns=%.0f | stamps_pf rec=%.1f wrk=%.1f "
                  "title=%.1f play=%.1f | est_ms_pf rec=%.4f wrk=%.4f title=%.4f play=%.4f | fin_us_pf=%.2f log_us_pw=%.0f "
                  "fence_outside=%u lost=%u probe=%u jobs0=%u",
                  w, bits, wrap, clk, now_ns, cpu_ns, stamps[0] / f, stamps[1] / f, stamps[2] / f, stamps[3] / f,
                  stamps[0] / f * now_ns / 1e6, stamps[1] / f * now_ns / 1e6, stamps[2] / f * now_ns / 1e6,
                  stamps[3] / f * now_ns / 1e6, fin_us / f, log_us, fence_outside, lost, probe, jobs0);
    return buf;
  }
};

// ---- device glue logic (quest/xr/xr_m61.inc; host-tested here) -----------------------------------------------------
// The command buffer -> frame map of the End / Submit wrappers. The renderer records into two command buffers (slot =
// frame % 2), so one buffer is reused every second frame: Note() keeps ONE entry per buffer (the newest frame), never a
// stale entry of an older frame that a first-match lookup could return. Written by the recorder (DtRecFrameBegin, after
// the slot's fence wait: the buffer's previous End / Submit have returned), read by the wrappers' thread (GtaVkPlay).
struct CbMap {
  static constexpr int kEntries = 4;
  std::atomic<uint64_t> cb[kEntries] = {};
  std::atomic<uint32_t> frame[kEntries] = {};
  uint32_t next = 0;
  void Note(uint64_t c, uint32_t f) {
    if (!c) return;
    for (int i = 0; i < kEntries && M61_MUTANT != 13; ++i)
      if (cb[i].load(std::memory_order_relaxed) == c) {
        frame[i].store(f, std::memory_order_release);
        return;
      }
    const int i = int(next++ % kEntries);
    cb[i].store(0, std::memory_order_release);  // (a reader of the old buffer misses it meanwhile: no stamp, never a wrong one)
    frame[i].store(f, std::memory_order_release);
    cb[i].store(c, std::memory_order_release);
  }
  uint32_t FrameOf(uint64_t c) const {
    if (!c) return 0;
    for (int i = 0; i < kEntries; ++i)
      if (cb[i].load(std::memory_order_acquire) == c) return frame[i].load(std::memory_order_acquire);
    return 0;
  }
};
// The slot fence owners (gpu_done): a passed fence wait of `slot` marks the frame that last used the slot (returned,
// 0: none) and the slot's owner becomes `frame` - also 0 for a recorder job without a timeline frame (the next wait
// on that slot waits for THAT job, not for the frame before it). Round 2: the texture-lock flush present passes a
// slot fence on the render worker (outside a recorder job) with frame 0 too, so the owners are atomics (two writer
// threads; the worker runs it only while the recorder is idle).
inline uint32_t FenceOwnerPass(std::atomic<uint32_t> owners[4], uint32_t slot, uint32_t frame) {
  std::atomic<uint32_t>& o = owners[slot & 3u];
  const uint32_t old = (frame || M61_MUTANT != 21) ? o.exchange(frame, std::memory_order_acq_rel)
                                                   : o.load(std::memory_order_acquire);
  return old && (old != frame || M61_MUTANT == 34) ? old : 0;
}

// The camera-hook pacer gate -> guest Present pairing. The gate runs on the UPDATE thread (the game's main thread:
// PaceGate(kPaceGateUpdate) in the camera hook, pace_point 0), the guest Present on the title (render) thread; the two
// pipeline (update k+1 runs while the title renders k). Round 3 paired the k-th pass with the k-th Present by call
// order (the camera FIFO's rule): after a frame without a pass (no camera, the pacer going live, the earlier version
// switched on) a pass that already leads its Present (latency above one pair period) bound one frame early for the
// whole regime, and no counter showed it. Round 4 pairs by identity:
//   * every pass carries U, the game frame of its update (GET_FRAME_COUNT, guest 0x82C6C2B8, read by the camera hook);
//     every Present carries sf, the guest submitted-frame counter (the Present hook bumps it). The game runs one update
//     and one Present per frame, so the frame a Present shows is U = sf + C, C a constant of the game;
//   * a Present takes the pass whose U is sf + C and drops older ones (stale: a pass whose Present is gone); it takes
//     none when that frame had no pass (empty). Frames without a pass, a second pass of one frame (a stale gate on a
//     camera hook called twice: dup), or the pacer switching on mid-stream shift no later frame;
//   * C is learned from the order of passes and Presents. The consumer drains the ring at every Present, so a pass
//     first seen at Present sf, when Present sf-1 drained too, came between the two drains: ord = sf - 1. Update k
//     passes after Present k-2 (it starts when the title starts rendering k-1) and before Present k (the title renders
//     k from the draw list update k built after its gate): v = U - ord is C + 1 (the pass trails its Present: latency
//     below one period) or C + 2 (it leads). Seeing both values pins C (proven). A pass made on the presenting thread
//     itself (the hook on the title thread) trails by construction and pins C at once;
//   * until then C is a guess: the first pairing in call order (right when the two streams start together), else
//     v - 1 (the pass trails). A pass that contradicts the guess replaces it, one that contradicts a pinned C (U - sf
//     moved: the game updated without presenting or the reverse, e.g. loading) re-pins (`repin`). A Present that took
//     a pass under a guess is `unproven` (counted, its frame flagged kFlPgGuess): when every pass leads (or every pass
//     trails) the guess can be one frame early (late) for as long as that lasts;
//   * a pinned C is kept while the earlier version is off (no drain then). A drift of U - sf during that time stays
//     unseen until a pass contradicts it, which takes the other kind of pass (one that trails when all led, or the
//     reverse).
// Lock-free single producer / single consumer ring (PgRing): the producer is whichever thread holds the pace mutex in
// PaceGate (the mutex orders successive producers), the consumer the guest Present (one thread), which keeps the
// pairing state (PgPair) to itself. Full: the new pass is dropped and counted (`over`). Never blocks.
struct PgEntry {
  int64_t ns = 0;
  uint32_t u = 0;    // the game frame of the pass
  bool own = false;  // made on the presenting thread (its own Present is the next one)
};
struct PgRing {
  static constexpr uint32_t kCap = 8;  // (power of two; a drain finds 1-2 passes, 4 with a stale gate's doubles)
  PgEntry e[kCap];
  std::atomic<uint32_t> head{0};  // next write (the producer)
  std::atomic<uint32_t> tail{0};  // next read (the consumer)
  std::atomic<uint32_t> over{0};  // passes dropped because the ring (or the consumer's queue) was full (cumulative)
  // producer: one gate pass that waited ns (< 0 is taken as 0) in game frame u
  bool Push(int64_t ns, uint32_t u, bool own) {
    const uint32_t h = head.load(std::memory_order_relaxed);
    const uint32_t t = tail.load(std::memory_order_acquire);
    if (h - t >= kCap && M61_MUTANT != 39) {
      over.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    PgEntry& x = e[h & (kCap - 1)];
    x.ns = ns > 0 ? ns : 0;
    x.u = u;
    x.own = own;
    head.store(h + 1, std::memory_order_release);
    return true;
  }
  // consumer: the passes pushed before this call (`end` = head, loaded once per drain)
  uint32_t End() const { return head.load(std::memory_order_acquire); }
  bool Pop(uint32_t end, PgEntry* out) {
    const uint32_t t = tail.load(std::memory_order_relaxed);
    if (t == end) return false;
    *out = e[t & (kCap - 1)];
    tail.store(t + 1, std::memory_order_release);
    return true;
  }
  uint32_t Depth() const { return head.load(std::memory_order_acquire) - tail.load(std::memory_order_acquire); }
};
struct PgPop {
  bool have = false;    // a pass was paired with this Present
  int64_t ns = 0;       // its gate wait (0 when !have)
  bool proven = false;    // C was pinned (else a guess: a pass taken now may belong to the next / previous frame)
  bool repin = false;     // C changed at this Present (a pass contradicted the pinned C or the guess)
  bool unproven = false;  // this Present's result (a pass or none) rests on a guess: it took a pass under a guessed C,
                          // or got none under a guess while a pass waits (a late guess) or right after a Present that
                          // took one under a guess (an early guess), or C changed now
  uint32_t stale = 0;   // passes dropped: their frame's Present is gone
  uint32_t dup = 0;     // passes dropped: a second pass of a game frame (a stale gate on a hook called twice)
  uint32_t over = 0;    // passes dropped: the consumer's queue was full
};
struct PgPair {
  static constexpr uint32_t kQ = 8;
  struct Q {
    int64_t ns = 0;
    uint32_t u = 0;
  };
  Q q[kQ];
  uint32_t n = 0;
  bool sf_ok = false;  // a Present drained before (last_sf)
  uint32_t last_sf = 0;
  bool u_ok = false;  // a pass was drained before (last_u: its game frame)
  uint32_t last_u = 0;
  bool pinned = false, guessed = false;  // C known exactly / guessed
  uint32_t c = 0;                        // C = U - sf of the frame a Present shows
  bool vset = false;                     // v = U - ord of the passes with a known ord since the last (re)pin
  uint32_t vlo = 0, vhi = 0;
  bool took_guess = false;               // the previous Present took a pass under a guessed C

  void DropHead() {
    for (uint32_t i = 1; i < n; ++i) q[i - 1] = q[i];
    --n;
  }
  void Guess(uint32_t cc, PgPop* p) {
    if (guessed && cc != c) p->repin = true;
    guessed = true;
    c = cc;
  }
  // one pass with a known ord: v = U - ord
  void NoteV(uint32_t v, bool own, PgPop* p) {
    if (own && M61_MUTANT != 42) {  // made on the presenting thread: it trails its Present by construction
      if ((pinned || guessed) && c != v - 1) p->repin = true;
      pinned = true;
      c = v - 1;
      vset = false;
      return;
    }
    if (pinned) {
      const uint32_t d = v - c;
      if (d == 1 || d == 2 || M61_MUTANT == 44) return;
      p->repin = true;  // U - sf moved: start over from this pass
      pinned = false;
      guessed = true;
      c = v - 1;
      vset = true;
      vlo = vhi = v;
      return;
    }
    if (!vset) {
      vset = true;
      vlo = vhi = v;
    } else {
      if (int32_t(v - vlo) < 0) vlo = v;
      if (int32_t(v - vhi) > 0) vhi = v;
      if (vhi - vlo >= 2) {  // (no C fits both: U - sf moved meanwhile; start over from this pass)
        p->repin = true;
        vlo = vhi = v;
      }
    }
    if (vhi - vlo == 1) {  // a pass that trails and one that leads: C exactly
      const uint32_t cc = M61_MUTANT == 38 ? vlo : vlo - 1;
      if (guessed && cc != c) p->repin = true;
      pinned = true;
      c = cc;
      vset = false;
      return;
    }
    // the guess must fit every such pass (v - C in {1, 2}); else: the pass trails (v - 1)
    if (!guessed || int32_t(vlo - c) < 1 || int32_t(vhi - c) > 2) Guess(vhi - 1, p);
  }
  // The guest Present with submitted frame sf: drains the passes pushed since the last Present, takes this frame's.
  PgPop Present(PgRing& r, uint32_t sf) {
    PgPop p;
    const bool exact = (sf_ok && sf == last_sf + 1) || M61_MUTANT == 45;  // (the previous Present drained too)
    sf_ok = true;
    last_sf = sf;
    const uint32_t end = r.End();
    PgEntry x;
    while (r.Pop(end, &x)) {
      if (u_ok && x.u == last_u && M61_MUTANT != 41) {
        ++p.dup;
        continue;
      }
      u_ok = true;
      last_u = x.u;
      if (exact || x.own) NoteV(x.u - sf + (M61_MUTANT == 37 ? 0u : 1u), x.own, &p);
      if (n == kQ) {
        DropHead();
        ++p.over;
      }
      q[n].ns = x.ns;
      q[n].u = x.u;
      ++n;
    }
    if (!pinned && !guessed) {
      if (!n) {  // (no pass seen yet: pace off / not live / pace_point 1)
        took_guess = false;
        return p;
      }
      Guess(q[0].u - sf - (M61_MUTANT == 43 ? 1u : 0u), &p);  // the first pairing in call order
    }
    const uint32_t want = sf + c;
    while (n && int32_t(q[0].u - want) < 0 && M61_MUTANT != 36 && M61_MUTANT != 35) {
      DropHead();
      ++p.stale;
    }
    if (n && (q[0].u == want || M61_MUTANT == 35)) {  // (35: round 3's call order, the oldest pass whatever its frame)
      p.have = true;
      p.ns = q[0].ns;
      DropHead();
    }
    p.proven = pinned;
    p.unproven = p.repin || (!pinned && (p.have || n || took_guess) && M61_MUTANT != 46);
    took_guess = p.have && !pinned;
    return p;
  }
};

}  // namespace quest_m61
