// PRECOMP S3: the shader precompile at start, std only, so the host test (quest/xr/tests/xr_precomp_tests.cpp,
// run_precomp_tests.sh logic, mutants) runs the decisions graphics_system.cpp PrecompileAtStart and quest_xr's panel
// act on.
//
//   PickMode     debug.gta4.precomp "0"/"1"/"2" > the GRAPHICS > SHADER PRECOMPILE row (latched at launch) > AT START;
//                SAFE (xr_pipe_file_logic.h Boot::safe: a crashed boot, sticky for the install) turns AT START into
//                BACKGROUND.
//   Threads      debug.gta4.precomp_threads 1..5, default 3 (cores 2-5 of the game's 0-5; 2.3).
//   Start/Tick   the blocking loop's state: progress (total = done + in flight + enqueueable, never shrinks), the
//                result rate over the last 2 s (before 16 results: 0.8 K / 57.6 ms, the measured cold mean), the ETA
//                (remaining / rate; on screen it never grows by more than 20 % per second), the reveal rule (the panel
//                only when the work is not done after 0.75 s AND the ETA is >= 1 s, or not done after 2 s whatever the
//                ETA: a warm start never shows it, a cold one never leaves more than 2 s of black), the end
//                (nothing enqueueable and nothing in flight: records waiting for a shader / PVAR module are NOT waited
//                for, the ordinary per-registration replay takes them later), the skip (A on the panel /
//                debug.gta4.precomp_skip: done at once, the queued jobs continue on one background worker), and the
//                time cap (never blocks forever: past it, the same as a skip).
//   Panel        the panel text (title, bar, n / N, %, the ETA rounded to 5 s, the hint) and its visibility.
//   ResultLine   the "precomp:" GTA4XR line.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace quest_precomp {

enum Mode : int { kOff = 0, kBackground = 1, kAtStart = 2 };
inline const char* ModeName(int m) {
  switch (m) {
    case kOff: return "OFF";
    case kBackground: return "BACKGROUND";
    case kAtStart: return "AT START";
    default: return "?";
  }
}
constexpr int kRowDefault = kAtStart;  // the menu row's default index (OFF, BACKGROUND, AT START)
constexpr const char* kRowKey = "precomp";

// prop: the NUL-terminated debug.gta4.precomp text (prop_len = __system_property_get's length); row: the saved row
// (menu::SavedAtLaunch, -1 = none).
inline Mode ModeOf(int prop_len, const char* prop, int row) {
  if (prop && prop_len > 0 && prop[0] >= '0' && prop[0] <= '2' && prop[1] == 0) return Mode(prop[0] - '0');
  return row >= 0 && row <= 2 ? Mode(row) : kAtStart;
}
// crash_guard: SAFE (xr_pipe_file_logic.h Boot::safe: the first crashed boot already, sticky until another APK
// install): no blocking precompile, one worker (OFF stays OFF).
inline Mode PickMode(int prop_len, const char* prop, int row, bool crash_guard) {
  const Mode m = ModeOf(prop_len, prop, row);
  if (crash_guard) return m == kOff ? kOff : kBackground;
  return m;
}

constexpr int kDefaultThreads = 3;
constexpr int kMaxThreads = 5;
inline int ClampThreads(int v) {
  return v < 1 ? 1 : v > kMaxThreads ? kMaxThreads : v;
}
// debug.gta4.precomp_threads: a number 1..5 (clamped); unset / not a number: 3.
inline int ThreadsOf(int prop_len, const char* prop) {
  if (!prop || prop_len <= 0 || prop[0] < '0' || prop[0] > '9') return kDefaultThreads;
  return ClampThreads(std::atoi(prop));
}

constexpr uint64_t kRevealMs = 750;
constexpr uint64_t kRevealEtaMs = 1000;
constexpr uint64_t kTimeCapMs = 180000;    // 3 min (a 4096-record cold seed on 3 threads is ~94 s, 2.3)
constexpr uint64_t kWarmupResults = 16;
constexpr double kColdMeanMs = 57.6;      // cold replay mean per record, one thread
constexpr double kWorkerEfficiency = 0.8;
constexpr uint64_t kRateWindowMs = 2000;
constexpr uint64_t kRateShortMs = 500;
constexpr uint64_t kRevealForceMs = 2000;  // never more than 2 s of black: shown whatever the ETA says
constexpr int kSamples = 64;
constexpr uint64_t kSampleEveryMs = 50;

// What the blocking loop sees after each wait (graphics_system.cpp PrecompileAtStart).
struct Input {
  uint64_t now_ms = 0;       // since the precompile started
  uint64_t done_total = 0;   // results drained since the start
  uint64_t in_flight = 0;    // jobs admitted and not finished (compiler InFlight: queued + in a driver call)
  uint64_t enqueueable = 0;  // records the last replay scan could not admit (the queue was full), with the one refused
  uint64_t waiting = 0;      // records waiting for a shader / a PVAR module (not waited for)
  bool skip = false;         // A on the panel / debug.gta4.precomp_skip
};

struct Plan {
  int workers = kDefaultThreads;
  uint64_t time_cap_ms = kTimeCapMs;
  uint64_t elapsed_ms = 0, total = 0, done_count = 0, in_flight = 0, waiting = 0;
  uint64_t eta_ms = 0;  // smoothed
  uint64_t eta_at_ms = 0;  // when eta_ms was computed
  bool eta_set = false;
  double rate = 0;      // results per second
  bool revealed = false, skipped = false, timed_out = false, done = false;
  uint64_t revealed_at_ms = 0;
  uint64_t sample_t[kSamples] = {}, sample_done[kSamples] = {};
  int samples = 0, head = 0;
};

inline Plan Start(int workers, uint64_t time_cap_ms = kTimeCapMs) {
  Plan p;
  p.workers = ClampThreads(workers);
  p.time_cap_ms = time_cap_ms;
  return p;
}

inline double FallbackRate(int workers) { return kWorkerEfficiency * double(workers) * 1000.0 / kColdMeanMs; }

// Results per second over the last `window_ms` of samples; false when that span is under 0.2 s or saw no result.
inline bool RateOver(const Plan& p, uint64_t window_ms, double* out) {
  bool have = false;
  uint64_t t0 = 0, d0 = 0;
  for (int i = 0; i < p.samples; ++i) {  // newest first: the oldest sample still inside the window
    const int at = (p.head - 1 - i + kSamples) % kSamples;
    if (p.elapsed_ms - p.sample_t[at] > window_ms) break;
    t0 = p.sample_t[at];
    d0 = p.sample_done[at];
    have = true;
  }
  if (!have || p.elapsed_ms - t0 < 200 || p.done_count <= d0) return false;
  *out = 1000.0 * double(p.done_count - d0) / double(p.elapsed_ms - t0);
  return true;
}
// The rate the ETA uses: the slower of the last 2 s and the last 0.5 s (a warm burst - records the blob already holds
// - must not make a cold remainder look short), the run's average when neither window saw a result (a stall never
// makes the ETA infinite), the cold estimate before 16 results.
inline double Rate(const Plan& p) {
  if (p.done_count < kWarmupResults) return FallbackRate(p.workers);
  double longer = 0, shorter = 0;
  const bool have_long = RateOver(p, kRateWindowMs, &longer);
  const bool have_short = RateOver(p, kRateShortMs, &shorter);
  if (have_long && have_short) return std::min(longer, shorter);
  if (have_long) return longer;
  if (have_short) return shorter;
  if (p.elapsed_ms) return 1000.0 * double(p.done_count) / double(p.elapsed_ms);
  return FallbackRate(p.workers);
}

inline bool Finished(const Input& in) {
  return in.enqueueable == 0 && in.in_flight == 0;
}

inline bool Reveal(const Plan& p) {
  if (p.elapsed_ms >= kRevealForceMs && !p.done) return true;
  return p.elapsed_ms >= kRevealMs && !p.done && p.eta_ms >= kRevealEtaMs;
}

// Called after every wait of the loop (WaitAnyResult returns at the first result, so ticks can be ~1 ms apart): the
// progress and the end every tick; the rate sample and the ETA every kSampleEveryMs (64 samples = 3.2 s of history).
inline void Tick(Plan& p, const Input& in) {
  p.elapsed_ms = std::max(p.elapsed_ms, in.now_ms);
  p.done_count = in.done_total;
  p.in_flight = in.in_flight;
  p.waiting = in.waiting;
  p.total = std::max(p.total, in.done_total + in.in_flight + in.enqueueable);
  const uint64_t last_t = p.samples ? p.sample_t[(p.head - 1 + kSamples) % kSamples] : 0;
  if (!p.samples || p.elapsed_ms - last_t >= kSampleEveryMs) {
    const uint64_t dt_ms = p.eta_set ? p.elapsed_ms - p.eta_at_ms : 0;
    p.rate = Rate(p);  // (before this tick's sample: the window ends at the previous one)
    p.sample_t[p.head] = p.elapsed_ms;
    p.sample_done[p.head] = p.done_count;
    p.head = (p.head + 1) % kSamples;
    p.samples = std::min(p.samples + 1, kSamples);
    const uint64_t remaining = p.total > p.done_count ? p.total - p.done_count : 0;
    uint64_t eta = p.rate > 0 ? uint64_t(1000.0 * double(remaining) / p.rate) : 0;
    if (p.eta_set && p.revealed) {  // on screen: grows at most 20 % per second (before the reveal: the raw estimate)
      eta = std::min(eta, p.eta_ms + p.eta_ms * dt_ms / 5000 + 1);
    }
    p.eta_ms = eta;
    p.eta_at_ms = p.elapsed_ms;
    p.eta_set = true;
  }
  // the end
  if (p.elapsed_ms >= p.time_cap_ms) {
    p.timed_out = true;
    p.done = true;
  }
  if (in.skip && !p.skipped) {
    p.skipped = true;
    p.done = true;  // at once: the queued jobs continue on the background worker
  }
  if (Finished(in)) {
    p.done = true;
    p.total = p.done_count;  // (the scan's enqueueable over-counts; the bar ends at 100 %)
  }
  if (!p.revealed && Reveal(p)) {
    p.revealed = true;
    p.revealed_at_ms = p.elapsed_ms;
  }
}

// ---- the panel (quest_xr, S5) -------------------------------------------------------------------------------------
enum PanelState : int { kHidden = 0, kCompiling = 1, kSkipped = 2 };
struct View {
  int state = kHidden;
  uint64_t done = 0, total = 0, eta_ms = 0;
};
struct PanelText {
  std::string title, bar, count, eta, hint;
};
constexpr int kBarCells = 20;
constexpr uint64_t kSkipNoteMs = 2000;

inline PanelText Panel(const View& v) {
  PanelText t;
  t.title = "PREPARING SHADERS";
  const uint64_t pct = v.total ? std::min<uint64_t>(100, v.done * 100 / v.total) : 100;
  const int cells = int(pct * kBarCells / 100);
  t.bar = "[" + std::string(size_t(cells), '#') + std::string(size_t(kBarCells - cells), '-') + "]";
  char buf[96];
  std::snprintf(buf, sizeof buf, "%llu / %llu   %llu %%", (unsigned long long)std::min(v.done, v.total),
                (unsigned long long)v.total, (unsigned long long)pct);
  t.count = buf;
  if (v.state == kSkipped) {
    t.eta = "continuing in the background";
    t.hint = "";
    return t;
  }
  const uint64_t s = (v.eta_ms + 999) / 1000;
  if (v.eta_ms < 5000) {
    t.eta = "a few seconds left";
  } else {
    const uint64_t r = (s + 4) / 5 * 5;  // up to a multiple of 5 s
    if (r >= 120) std::snprintf(buf, sizeof buf, "about %llu min %02llu s left", (unsigned long long)(r / 60),
                                (unsigned long long)(r % 60));
    else std::snprintf(buf, sizeof buf, "about %llu s left", (unsigned long long)r);
    t.eta = buf;
  }
  t.hint = "A  -  continue in the background";
  return t;
}
// state: the published state; ms_since_change: since the state last changed (the skip note shows 2 s).
inline bool PanelVisible(int state, uint64_t ms_since_change) {
  return state == kCompiling || (state == kSkipped && ms_since_change < kSkipNoteMs);
}

// The "precomp:" result line (GTA4XR, quest_xr::HitchNote; a contract with the headset checks, docs 5.1). guard = SAFE;
// skip_leftover: debug.gta4.precomp_skip held a value from before this launch, ignored until it changes
// (quest_test_prop.h LaunchBaseline).
inline std::string ResultLine(int mode, const Plan& p, uint64_t cold, bool crash_guard, bool skip_leftover = false) {
  char buf[340];
  std::snprintf(buf, sizeof buf,
                "precomp: mode=%s K=%d total=%llu done=%llu waiting=%llu in_flight=%llu skipped=%d timed_out=%d "
                "revealed=%d reveal_ms=%llu ms=%llu cold=%llu rate=%.1f/s guard=%d skip_leftover=%d",
                ModeName(mode), p.workers, (unsigned long long)p.total, (unsigned long long)p.done_count,
                (unsigned long long)p.waiting, (unsigned long long)p.in_flight, p.skipped ? 1 : 0,
                p.timed_out ? 1 : 0, p.revealed ? 1 : 0, (unsigned long long)p.revealed_at_ms,
                (unsigned long long)p.elapsed_ms, (unsigned long long)cold, p.rate, crash_guard ? 1 : 0,
                skip_leftover ? 1 : 0);
  return buf;
}

}  // namespace quest_precomp
