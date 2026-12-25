// Per-frame CPU of the recorder (GtaRecorder) and of the title's D3D thread (the XThread that runs the D3D hooks and
// SubmitTitleCommand) split by the frame's sun-atlas class: REDRAW (T-hold redraws the atlas: +~1880 commands), HOLD
// (the kept atlas: the casters are dropped / skipped) and OTHER (night, no data, not owned, no record, T-hold off, a
// flush part). The recorder / title p90 sit in the redraw frames (~29 % of trough frames, frames bimodal ~1830 vs ~3700
// commands), but no per-frame line tied the redraw flag to the cost.
// Std-only (host test quest/cpu/tests/atlas_split_tests.cpp, run_atlas_split_tests.sh). The glue is quest/cpu/
// cpu_buckets.inc (the samples, the cvar gta4_quest_atlas_split) and quest/m28/m28_thold.inc (the recorder part's
// verdict); the parser quest/tools/m49/atlas_split.py (per route part and arm).
//
// Line (logcat GTA4CPU, every >= 5 s of wall time per thread, only while gta4_quest_atlas_split 1 or
// gta4_quest_cpu_buckets >= 1):
//   GTA4CPU atlas-split <rec|title> w=<n> s=<window s> frames=<n> | redraw n= p50= p90= mean= max= | hold n= p50= p90=
//   mean= max= | other n= p50= p90= mean= max= | redraw_share=<redraw / (redraw + hold)>
// ms = the thread's CLOCK_THREAD_CPUTIME_ID per title frame (recorder: summed over the frame's flush parts; title:
// Present to Present). p50 / p90 are nearest-rank over the window's samples; "-" when a class has none.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
// quest/m61/m61.inc, quest/xr/xr_m61.inc: the instrumentation exports, reached by graphics_system.cpp here (a top-level
// include no re-base check pins; quest_m29.h is pinned by c0_rebase_check (m51x)).
#include "../xr/quest_m61.h"

namespace quest_atlas_split {

enum Class : uint8_t { kOther = 0, kRedraw = 1, kHold = 2, kClasses = 3 };
inline const char* ClassName(uint32_t c) {
  static const char* const kNames[] = {"other", "redraw", "hold"};
  return c < kClasses ? kNames[c] : "?";
}
// quest_thold::Verdict (m28_thold.h: kHold = 1, kRedraw = 2) -> the class. Every other verdict (none, night, no data,
// not owned) is OTHER: the title does not decide the atlas there, or there is none.
inline Class ClassOfVerdict(uint8_t verdict) {
  return verdict == 2 ? kRedraw : verdict == 1 ? kHold : kOther;
}

inline constexpr int64_t kWindowNs = 5000000000LL;  // ~5 s per line
inline constexpr size_t kMaxSamples = 1024;           // per class and window (5 s x <= 90 fps fits; the rest is counted)

// Nearest-rank percentile (q in [0, 100]) of v (reordered); -1 when empty.
inline double Pct(std::vector<float>& v, double q) {
  if (v.empty()) return -1.0;
  size_t rank = size_t((double(v.size()) * q + 99.999999) / 100.0);  // ceil(n q / 100), at least 1
  rank = std::clamp<size_t>(rank, 1, v.size());
  std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(rank - 1), v.end());
  return double(v[rank - 1]);
}

struct ClassStats {
  std::vector<float> ms;
  uint64_t n = 0;  // all samples (ms keeps the first kMaxSamples)
  double sum = 0.0, max = 0.0;
};

// One thread's window (single writer).
struct Window {
  std::array<ClassStats, kClasses> c;
  int64_t t0_ns = 0;
  uint64_t frames = 0, window = 0;
  bool started = false;
  void Start(int64_t now_ns) {
    for (ClassStats& s : c) {
      s.ms.clear();
      s.n = 0;
      s.sum = s.max = 0.0;
    }
    frames = 0;
    t0_ns = now_ns;
    started = true;
  }
  void Add(Class k, double ms) {
    if (!(ms >= 0.0) || ms > 10000.0) return;  // (a clock failure or a thread switch: no sample)
    ClassStats& s = c[k < kClasses ? k : kOther];
    if (s.ms.size() < kMaxSamples) s.ms.push_back(float(ms));
    ++s.n;
    s.sum += ms;
    s.max = std::max(s.max, ms);
    ++frames;
  }
  bool Due(int64_t now_ns) const { return started && frames > 0 && now_ns - t0_ns >= kWindowNs; }
  // The line (without the "GTA4CPU " tag); Start() the next window afterwards.
  std::string Line(const char* thread, int64_t now_ns) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "atlas-split %s w=%llu s=%.1f frames=%llu", thread,
                  static_cast<unsigned long long>(++window), double(now_ns - t0_ns) * 1e-9,
                  static_cast<unsigned long long>(frames));
    std::string out = buf;
    for (uint32_t k : {uint32_t(kRedraw), uint32_t(kHold), uint32_t(kOther)}) {
      ClassStats& s = c[k];
      if (!s.n) {
        out += std::string(" | ") + ClassName(k) + " n=0 p50=- p90=- mean=- max=-";
        continue;
      }
      const double p50 = Pct(s.ms, 50.0), p90 = Pct(s.ms, 90.0);
      std::snprintf(buf, sizeof(buf), " | %s n=%llu p50=%.2f p90=%.2f mean=%.2f max=%.2f", ClassName(k),
                    static_cast<unsigned long long>(s.n), p50, p90, s.sum / double(s.n), s.max);
      out += buf;
    }
    const uint64_t rh = c[kRedraw].n + c[kHold].n;
    std::snprintf(buf, sizeof(buf), " | redraw_share=%.3f", rh ? double(c[kRedraw].n) / double(rh) : 0.0);
    out += buf;
    return out;
  }
};

// The recorder's per-job accounting: a title frame may be recorded in several jobs (a texture lock's device-0 Present
// flushes a part first); the parts' CPU is summed into the title frame's sample, classed by the title frame's verdict.
struct RecFrames {
  double pending_ms = 0.0;
  uint32_t pending_parts = 0;
  // One recorder job: its CPU and whether it ended a title frame (unknown = true: T-hold off). Returns true and sets
  // *ms when a title frame's sample is complete (the caller classes it by that frame's verdict).
  bool Job(double job_ms, bool title_present, double* ms) {
    if (!(job_ms >= 0.0)) job_ms = 0.0;
    pending_ms += job_ms;
    ++pending_parts;
    if (!title_present) return false;
    *ms = pending_ms;
    pending_ms = 0.0;
    pending_parts = 0;
    return true;
  }
};

}  // namespace quest_atlas_split
