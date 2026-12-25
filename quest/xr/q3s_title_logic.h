// Q3S TITLE: the pure logic of two props for the game stage of the pair ("pose gate -> Present"). Both default OFF:
// without the props the device code (xr_q3s_title.inc) makes no system call but the property read of every 64th camera
// commit, and the game's threads keep the scheduling they have today.
//
//   debug.gta4.q3s_sched_update = "<nice>[:<hex cpu mask>]"   (live, read every 64th camera commit)
//       the nice value and the cpu affinity of the title's MAIN thread (update: simulation + the draw-list build; it
//       calls the camera hook, so CommitCamera runs on it). ThreadRole (debug.gta4.sched_<role>) has no role for this
//       thread: "render" and "title" are both the guest render thread. Same text format as sched_<role>: "-4:3c" =
//       nice -4 on cpu2-5. Without ":<mask>" the affinity is left alone. Emptying the prop restores the nice value and
//       the mask the thread had before the first change. A malformed value changes nothing (and restores).
//       Log: GTA4XR "q3s-sched update tid <t> nice <n>|cpus <m>|restored[ FAILED]".
//
//   debug.gta4.q3s_corelog = 1   (live, same read)
//       measurement only: where the two game threads run and what the main thread does between the camera and the
//       G-buffer phase. Every 5 s one line per thread, tag GTA4XR:
//         q3s-core upd tid <t> n <frames> cam cpu <c0>,<c1>,.. little <pct> | title cpu .. little <pct> mig <n> |
//             cam_title wall <p50>/<p90> cpu <p50>/<p90> | title_cam wall <p50>/<p90> cpu <p50>/<p90> |
//             csw vol <per frame> invol <per frame>
//         q3s-core rnd tid <t> n <frames> pres cpu .. little <pct> mig <n> | frame wall <p50>/<p90> cpu <p50>/<p90> |
//             csw vol <per frame> invol <per frame>
//       cam = the first camera commit after the last title mark (update thread), title = FrameCamera (update thread:
//       the G-buffer phase build), pres = FramePresented (guest render thread). cpu lists the count of marks seen on
//       each core (sched_getcpu at the mark); little = the share on the cores of kLittleMask; mig = marks on another
//       core than the same thread's previous mark. cam_title = the first half of the stage (wall and the thread's own
//       CPU time, ms); title_cam = the rest of the main thread's loop (its wall includes the wait at the pose gate);
//       frame = Present to Present of the render thread. csw = voluntary / involuntary context switches of the thread
//       per frame (getrusage RUSAGE_THREAD): involuntary = it was preempted.
// Std only: included by xr_q3s_title.inc and by the host test quest/xr/tests/q3s_title_tests.cpp.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace quest_q3s_title {

inline constexpr char kPropSched[] = "debug.gta4.q3s_sched_update";
inline constexpr char kPropCore[] = "debug.gta4.q3s_corelog";
inline constexpr int kCpus = 8;                    // cores counted (Quest 3 / 3S: 6)
inline constexpr uint32_t kCpuMaskAll = 0xFFu;
inline constexpr uint32_t kLittleMask = 0x3u;      // cpu0-1 (the split: recorder on 3c, the little ones are 3)
inline constexpr uint32_t kPollEvery = 64;         // camera commits between two property reads
inline constexpr int64_t kReportNs = 5000000000ll;

// ---- debug.gta4.q3s_sched_update -----------------------------------------------------------------------------------
struct Sched {
  bool valid = false;     // a value to apply (else: restore what the thread had)
  int nice = 0;
  bool has_mask = false;  // ":<mask>" given
  uint32_t mask = 0;      // within kCpuMaskAll, non-zero when has_mask
};

// Strict: "<decimal nice in [-20, 19]>" or "<nice>:<1..8 hex digits, at least one of cpu0-7>". Anything else (empty,
// spaces, a sign alone, trailing text, a mask without a counted core) = not valid.
inline Sched ParseSched(const char* s, int len) {
  Sched out;
  if (!s || len <= 0) return out;
  int i = 0;
  bool neg = false;
  if (s[i] == '-' || s[i] == '+') neg = s[i++] == '-';
  if (i >= len || s[i] < '0' || s[i] > '9') return out;
  int v = 0;
  for (; i < len && s[i] >= '0' && s[i] <= '9'; ++i) {
    v = v * 10 + (s[i] - '0');
    if (v > 20) return out;
  }
  const int nice = neg ? -v : v;
  if (nice < -20 || nice > 19) return out;
  bool has_mask = false;
  uint32_t mask = 0;
  if (i < len && s[i] == ':') {
    ++i;
    int digits = 0;
    for (; i < len; ++i, ++digits) {
      const char c = s[i];
      uint32_t d;
      if (c >= '0' && c <= '9') d = uint32_t(c - '0');
      else if (c >= 'a' && c <= 'f') d = uint32_t(c - 'a') + 10u;
      else if (c >= 'A' && c <= 'F') d = uint32_t(c - 'A') + 10u;
      else return out;
      if (digits >= 8) return out;
      mask = (mask << 4) | d;
    }
    if (digits == 0) return out;
    mask &= kCpuMaskAll;
    if (mask == 0) return out;
    has_mask = true;
  }
  if (i != len) return out;
  out.valid = true;
  out.nice = nice;
  out.has_mask = has_mask;
  out.mask = mask;
  return out;
}

// What the thread has from us now, and what it had before the first change.
struct Applied {
  bool nice_set = false;
  int nice = 0;
  bool mask_set = false;
  uint32_t mask = 0;
  bool have_orig = false;
  int orig_nice = 0;
  uint32_t orig_mask = kCpuMaskAll;
};
// Both the update thread and GtaVkPlay (which submits both eyes)
// may use the built-in profile. Leave custom nice and mask untouched.
inline bool AutoPriority(const Sched& s, bool auto_sw, bool pinned) {
  return auto_sw && !pinned && s.valid && s.has_mask && s.mask == 0x3c && s.nice == -4;
}
// Match the title render thread under AUTO SW.
inline Sched UpdatePriority(Sched s, bool auto_sw, bool explicit_request) {
  if (AutoPriority(s, auto_sw, explicit_request)) s.nice = -8;
  return s;
}
// The assembly worker sometimes records the first frame inline.
// It must not inherit the dedicated recorder's scheduling policy.
inline unsigned WorkerMask(unsigned original, bool automatic) {
  // Only govern the Quest CPU layout. Never enlarge the original set.
  if (!original || (original & ~0x3fu) || !(original & 0x3cu)) return 0;
  return automatic ? original : original & 0x3cu;
}
struct Plan {
  bool need_orig = false;  // read the thread's nice / mask before anything else (first change only)
  bool set_nice = false;
  int nice = 0;
  bool set_mask = false;
  uint32_t mask = 0;
  bool restored = false;   // this plan returns the thread to what it had (for the log)
};
// The system calls that bring the thread from `a` to `want`. Nothing at all while the prop is unset / malformed and we
// never changed the thread. A failed call is not retried every second: Commit records the request as applied.
inline Plan Decide(const Applied& a, const Sched& want) {
  Plan p;
  if (!want.valid) {
    if (a.nice_set) p.set_nice = true, p.nice = a.orig_nice, p.restored = true;
    if (a.mask_set) p.set_mask = true, p.mask = a.orig_mask, p.restored = true;
    return p;
  }
  if (!a.nice_set || a.nice != want.nice) p.set_nice = true, p.nice = want.nice;
  if (want.has_mask) {
    if (!a.mask_set || a.mask != want.mask) p.set_mask = true, p.mask = want.mask;
  } else if (a.mask_set) {
    p.set_mask = true, p.mask = a.orig_mask;  // the mask part was removed: the thread's own mask back
  }
  p.need_orig = !a.have_orig && (p.set_nice || p.set_mask);
  return p;
}
inline void Commit(Applied* a, const Sched& want, const Plan& p) {
  if (!want.valid) {
    if (p.set_nice) a->nice_set = false;
    if (p.set_mask) a->mask_set = false;
    return;
  }
  if (p.set_nice) a->nice_set = true, a->nice = want.nice;
  if (p.set_mask) {
    a->mask_set = want.has_mask;
    a->mask = want.has_mask ? want.mask : 0;
  }
}

// ---- debug.gta4.q3s_corelog ----------------------------------------------------------------------------------------
inline bool ParseOn(const char* s, int len) { return s && len == 1 && s[0] == '1'; }

struct CoreHist {
  uint32_t n[kCpus] = {};
  uint32_t other = 0;  // sched_getcpu failed or a core >= kCpus
  uint32_t total = 0;
  void Add(int cpu) {
    ++total;
    if (cpu >= 0 && cpu < kCpus) ++n[cpu];
    else ++other;
  }
  uint32_t Little() const {
    uint32_t sum = 0;
    for (int c = 0; c < kCpus; ++c)
      if ((kLittleMask >> c) & 1u) sum += n[c];
    return sum;
  }
  // Percent of the marks with a known core (0 when none).
  double LittlePct() const {
    const uint32_t known = total - other;
    return known ? 100.0 * double(Little()) / double(known) : 0.0;
  }
  void Reset() { *this = CoreHist{}; }
  // "c0,c1,..,c<cpus-1>" (cpus <= kCpus); returns the length written (always terminated).
  int Format(char* out, int size, int cpus) const {
    if (!out || size <= 0) return 0;
    int at = 0;
    out[0] = 0;
    for (int c = 0; c < cpus && c < kCpus; ++c) {
      const int w = std::snprintf(out + at, size_t(size - at), c ? ",%u" : "%u", n[c]);
      if (w < 0 || w >= size - at) break;
      at += w;
    }
    return at;
  }
};

// The last kCap samples of a window; nearest-rank quantiles (the report sorts a copy).
struct Quant {
  static constexpr int kCap = 256;
  float v[kCap] = {};
  uint32_t count = 0;  // samples added since Reset (the first kCap are kept: a 5 s window has ~180)
  void Add(double ms) {
    if (count < uint32_t(kCap)) v[count] = float(ms);
    ++count;
  }
  int Kept() const { return int(std::min<uint32_t>(count, uint32_t(kCap))); }
  double At(double q) const {
    const int n = Kept();
    if (n == 0) return 0.0;
    float tmp[kCap];
    std::copy(v, v + n, tmp);
    std::sort(tmp, tmp + n);
    int k = int(q * double(n - 1) + 0.5);
    k = std::clamp(k, 0, n - 1);
    return double(tmp[k]);
  }
  void Reset() { count = 0; }
};

// One mark of a thread: the core and the migration count against the same thread's previous mark.
struct MarkTrack {
  CoreHist hist;
  uint32_t migrations = 0;
};
inline void NoteCore(MarkTrack* t, int cpu, int* last_cpu) {
  t->hist.Add(cpu);
  if (*last_cpu >= 0 && cpu >= 0 && cpu != *last_cpu) ++t->migrations;
  if (cpu >= 0) *last_cpu = cpu;
}

// ---- the hot threads' census of the core log (the update thread's report reads /proc/self/task/<tid>/...) ------------
// Line (one per thread whose name starts with "Gta", plus the two game threads), per update frame of the 5 s window:
//   q3s-core thr <comm> tid <t> run <ms> delay <ms> slices <n> vol <n> invol <n> cpu <last core>
// run / delay / slices = schedstat (time on a core, time runnable but waiting for one, times scheduled in);
// vol / invol = voluntary (the thread blocked) / involuntary (it was preempted) context switches. delay with invol ~ 0
// is the latency of wake-ups; delay that comes with invol is competition for the cores.
struct ThreadStat {
  bool ok_sched = false, ok_csw = false;
  uint64_t run_ns = 0, delay_ns = 0, slices = 0, vol = 0, invol = 0;
  int cpu = -1;
};
inline bool IsDigit(char c) { return c >= '0' && c <= '9'; }
inline const char* ReadU64(const char* p, uint64_t* out) {
  while (*p == ' ' || *p == '\t') ++p;
  if (!IsDigit(*p)) return nullptr;
  uint64_t v = 0;
  for (; IsDigit(*p); ++p) v = v * 10u + uint64_t(*p - '0');
  *out = v;
  return p;
}
// "/proc/<pid>/task/<tid>/schedstat": "<run ns> <delay ns> <timeslices>".
inline bool ParseSchedstat(const char* text, ThreadStat* out) {
  if (!text) return false;
  uint64_t a = 0, b = 0, c = 0;
  const char* p = ReadU64(text, &a);
  if (p) p = ReadU64(p, &b);
  if (p) p = ReadU64(p, &c);
  if (!p) return false;
  out->run_ns = a, out->delay_ns = b, out->slices = c, out->ok_sched = true;
  return true;
}
// The value of "<key>:\t<n>" at the start of a line of ".../status" (false: no such line).
inline bool StatusValue(const char* text, const char* key, uint64_t* out) {
  if (!text || !key) return false;
  size_t klen = 0;
  while (key[klen]) ++klen;
  for (const char* line = text; *line;) {
    size_t i = 0;
    while (i < klen && line[i] == key[i]) ++i;
    if (i == klen && line[i] == ':') return ReadU64(line + i + 1, out) != nullptr;
    while (*line && *line != '\n') ++line;
    if (*line == '\n') ++line;
  }
  return false;
}
inline bool ParseStatusCsw(const char* text, ThreadStat* out) {
  uint64_t vol = 0, invol = 0;
  if (!StatusValue(text, "voluntary_ctxt_switches", &vol) || !StatusValue(text, "nonvoluntary_ctxt_switches", &invol))
    return false;
  out->vol = vol, out->invol = invol, out->ok_csw = true;
  return true;
}
// ".../stat": the core the thread last ran on = field 39 (the name in parentheses may hold spaces and ')': the
// fields are counted after the LAST ')', which closes field 2). -1 when the line is too short.
inline int ParseStatCpu(const char* text) {
  if (!text) return -1;
  const char* close = nullptr;
  for (const char* p = text; *p; ++p)
    if (*p == ')') close = p;
  if (!close) return -1;
  const char* p = close + 1;
  for (int field = 3; field <= 39; ++field) {
    while (*p == ' ') ++p;
    if (!*p || *p == '\n') return -1;
    if (field == 39) {
      uint64_t v = 0;
      return ReadU64(p, &v) && v < 1024 ? int(v) : -1;
    }
    while (*p && *p != ' ' && *p != '\n') ++p;
  }
  return -1;
}
// The census takes the threads whose name starts with this (GtaRecorder, GtaRenderWorker, GtaVkPlay, GtaRetirer..).
inline bool CensusName(const char* comm) { return comm && comm[0] == 'G' && comm[1] == 't' && comm[2] == 'a'; }
inline constexpr int kCensusMax = 12;        // threads kept (the two game threads included)
inline constexpr uint32_t kCensusRescan = 6;  // reports between two scans of /proc/self/task (30 s)

// A segment's sample is taken only when both ends are sane (the thread's CPU clock and the wall clock moved forward,
// the segment is shorter than kMaxSegNs: a pause / loading screen is not a frame).
inline constexpr int64_t kMaxSegNs = 500000000ll;
inline bool SegOk(int64_t wall0, int64_t wall1, int64_t cpu0, int64_t cpu1) {
  return wall0 > 0 && wall1 > wall0 && wall1 - wall0 <= kMaxSegNs && cpu1 >= cpu0;
}

}  // namespace quest_q3s_title
