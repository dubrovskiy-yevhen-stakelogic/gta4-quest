// The pure logic of the XR_EXT_performance_settings level request. std only (host test:
// quest/xr/tests/xr_perf_tests.cpp); the XR thread's part is quest/xr/xr_perf_presenter.inc.
//
// Today (quest_xr.cpp PollEvents, XR_SESSION_STATE_READY after a successful xrBeginSession):
// xrPerfSettingsSetPerformanceLevelEXT(CPU, SUSTAINED_HIGH = 50) then (GPU, 50); both XrResults ignored, no line, and
// XR_TYPE_EVENT_DATA_PERF_SETTINGS_EXT events fall through PollEvents unhandled.
//
// debug.gta4.xr_perf_level = "cpu,gpu" (or one value for both), each 0 / 25 / 50 / 75 / 100 (XrPerfSettingsLevelEXT:
// 0 POWER_SAVINGS, 25 SUSTAINED_LOW, 50 SUSTAINED_HIGH, 100 BOOST; 75 is no named level of the spec - RDR1
// RDR1 PerformancePolicy.h:13 requests it for the GPU, so it is passed through as a raw value and the runtime's
// XrResult tells). Unset / "" for the whole process = TODAY EXACTLY: the same two calls at READY, results ignored, no
// line, events unhandled (the only additions are one prop read at READY and one per second while the session runs).
// Once the prop was non-empty at any read ("engaged", for the rest of the process):
//   * READY: the prop's levels (today's 50 / 50 when it is unset again or invalid), one line with both XrResults;
//   * 1 Hz while running (Hot): a changed prop text -> the new levels for both domains, one line with both XrResults
//     (a text change to the same levels: a line, no call); unset again -> today's 50 / 50 with a line. One attempt per
//     change (no retry loop against a runtime policy; the next READY asks again);
//   * PERF_SETTINGS events: one line each (domain, sub-domain, from -> to notification level), the first kEventLogMax
//     of the process, then counted only (the count is in every later level line).
// Invalid text (not 1-3 digits per field, a leading zero, a level not in the list, more than two fields, spaces, a
// sign): today's 50 / 50 and the line says "invalid".
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace quest_xrperf {

constexpr int kToday = 50;  // XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT: today's level for both domains
// XrPerfSettingsDomainEXT / XrPerfSettingsSubDomainEXT / XrPerfSettingsNotificationLevelEXT (static_assert'ed against
// <openxr/openxr.h> in xr_perf_presenter.inc)
constexpr int kDomainCpu = 1, kDomainGpu = 2;
constexpr int kSubCompositing = 1, kSubRendering = 2, kSubThermal = 3;
constexpr int kNotifNormal = 0, kNotifWarning = 25, kNotifImpaired = 75;
constexpr unsigned kEventLogMax = 64;
constexpr size_t kTextMax = 96;  // >= PROP_VALUE_MAX (92)

inline bool IsLevel(long v) { return v == 0 || v == 25 || v == 50 || v == 75 || v == 100; }

struct Prop {
  bool set = false;    // non-empty text
  bool valid = true;   // parsed (false: today's levels)
  int cpu = kToday, gpu = kToday;
};

// One field: 1..3 decimal digits without a leading zero ("0" itself is fine), a listed level. Returns the end (nullptr =
// invalid).
inline const char* ParseField(const char* s, int* out) {
  if (s[0] == '0' && s[1] >= '0' && s[1] <= '9') return nullptr;
  long v = 0;
  int digits = 0;
  while (*s >= '0' && *s <= '9') {
    if (++digits > 3) return nullptr;
    v = v * 10 + (*s - '0');
    ++s;
  }
  if (!digits || !IsLevel(v)) return nullptr;
  *out = int(v);
  return s;
}

inline Prop ParsePerfLevel(const char* text) {
  Prop p;
  if (!text || !text[0]) return p;
  p.set = true;
  int c = 0, g = 0;
  const char* s = ParseField(text, &c);
  if (s && *s == 0) {
    p.cpu = p.gpu = c;  // one value: both domains
    return p;
  }
  if (s && *s == ',') s = ParseField(s + 1, &g);
  else s = nullptr;
  if (!s || *s != 0) {
    p.valid = false;
    return p;  // today's 50 / 50
  }
  p.cpu = c;
  p.gpu = g;
  return p;
}

enum Why : int { kWhyNone = 0, kWhyReady, kWhyHot };

struct Plan {
  bool call = false;   // xrPerfSettingsSetPerformanceLevelEXT(CPU, cpu) then (GPU, gpu)
  bool log = false;    // one "XR perf level:" line (with both XrResults when call)
  int why = kWhyNone;
  int cpu = kToday, gpu = kToday;
  Prop prop;
};

struct Machine {
  bool engaged = false;          // the prop was non-empty at some read of this process
  char text[kTextMax] = {};      // the last text read (Hot compares against it)
  int requested[2] = {-1, -1};   // the last levels asked for (CPU, GPU); -1 = none yet
  int results[2] = {0, 0};       // their XrResults (engaged only)
  unsigned events = 0;           // PERF_SETTINGS events seen while engaged
  unsigned events_logged = 0;

  void Remember(const char* t) {
    std::snprintf(text, sizeof(text), "%s", t ? t : "");
  }
};

// XR_SESSION_STATE_READY, xrBeginSession succeeded (today's call site). Always calls (today: 50 / 50).
inline Plan AtReady(Machine& m, const char* text) {
  m.Remember(text);
  Plan pl;
  pl.prop = ParsePerfLevel(text);
  if (pl.prop.set) m.engaged = true;
  pl.call = true;
  pl.log = m.engaged;
  pl.why = kWhyReady;
  pl.cpu = pl.prop.cpu;
  pl.gpu = pl.prop.gpu;
  m.requested[0] = pl.cpu;
  m.requested[1] = pl.gpu;
  return pl;
}

// The 1 Hz read while the session runs. Nothing (call / log false) while the text is unchanged or never was non-empty.
inline Plan Hot(Machine& m, const char* text) {
  Plan pl;
  const char* t = text ? text : "";
  if (std::strncmp(t, m.text, sizeof(m.text) - 1) == 0) return pl;
  m.Remember(t);
  pl.prop = ParsePerfLevel(t);
  if (!pl.prop.set && !m.engaged) return pl;  // never set: today's state
  m.engaged = true;
  pl.why = kWhyHot;
  pl.log = true;
  pl.cpu = pl.prop.cpu;
  pl.gpu = pl.prop.gpu;
  pl.call = pl.cpu != m.requested[0] || pl.gpu != m.requested[1];
  if (pl.call) {
    m.requested[0] = pl.cpu;
    m.requested[1] = pl.gpu;
  }
  return pl;
}

inline void NoteResults(Machine& m, int r_cpu, int r_gpu) {
  m.results[0] = r_cpu;
  m.results[1] = r_gpu;
}

inline const char* DomainName(int d) { return d == kDomainCpu ? "CPU" : d == kDomainGpu ? "GPU" : "?"; }
inline const char* SubName(int s) {
  return s == kSubCompositing ? "compositing" : s == kSubRendering ? "rendering" : s == kSubThermal ? "thermal" : "?";
}
inline const char* NotifName(int n) {
  return n == kNotifNormal ? "normal" : n == kNotifWarning ? "warning" : n == kNotifImpaired ? "impaired" : "?";
}

// The "XR perf level:" line (without the tag). r_cpu / r_gpu: the XrResults (used when pl.call). has_fn: the extension's
// function was loaded (false: no call was possible).
inline int FormatPlan(char* out, size_t n, const Plan& pl, const char* text, int r_cpu, int r_gpu, bool has_fn,
                      unsigned events) {
  const char* why = pl.why == kWhyReady ? "ready" : pl.why == kWhyHot ? "change" : "?";
  char prop[kTextMax + 32];
  if (!pl.prop.set) std::snprintf(prop, sizeof(prop), "prop unset -> today's");
  else if (!pl.prop.valid)
    std::snprintf(prop, sizeof(prop), "prop '%s' invalid (cpu,gpu of 0/25/50/75/100) -> today's", text ? text : "");
  else std::snprintf(prop, sizeof(prop), "prop '%s' ->", text ? text : "");
  char res[96];
  if (!has_fn) std::snprintf(res, sizeof(res), "not called (XR_EXT_performance_settings not available)");
  else if (pl.call) std::snprintf(res, sizeof(res), "results cpu %d gpu %d", r_cpu, r_gpu);
  else std::snprintf(res, sizeof(res), "same levels, no call");
  return std::snprintf(out, n, "%s, %s cpu %d gpu %d, %s; perf events %u", why, prop, pl.cpu, pl.gpu, res, events);
}

// A PERF_SETTINGS event while engaged: true = log it (FormatEvent); counted either way.
inline bool NoteEvent(Machine& m) {
  if (!m.engaged) return false;
  ++m.events;
  if (m.events_logged >= kEventLogMax) return false;
  ++m.events_logged;
  return true;
}

// The "XR perf event:" line (without the tag).
inline int FormatEvent(char* out, size_t n, const Machine& m, int domain, int sub, int from, int to) {
  return std::snprintf(out, n, "%s %s %s (%d) -> %s (%d), event %u%s", DomainName(domain), SubName(sub),
                       NotifName(from), from, NotifName(to), to, m.events,
                       m.events_logged == kEventLogMax ? " (log cap: further events counted only)" : "");
}

}  // namespace quest_xrperf
