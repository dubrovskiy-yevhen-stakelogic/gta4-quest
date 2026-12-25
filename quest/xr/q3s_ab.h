// q3s A/B inside one lap: the same traffic for both arms of a lever. The pairs of a lap alternate between phase 0 and
// phase 1 in blocks of P pairs, P = debug.gta4.q3s_ab (0 / unset = off).
//
//   phase(pair) = (N / P) & 1      N = the pair's REC token: the `a` field of its D0 events kEvRecBegin / kEvRecSubmit
//                                  (quest/xr/xr_dtrace_logic.h; DtRecBegin, xr_dtrace_dev.inc) - the judge computes the
//                                  phase from the D0 dump alone, no log line needed.
//
// The phase is fixed ONCE per recorded frame (= one pair: both eyes, every MARK / CONTRIB of it) at the first
// Q3sAbPhase(frame) call of that frame, which must come after the frame's vkBeginCommandBuffer (DtRecFrameBegin: the
// token exists by then) - the N5 walk end (PrepareFrameTextures) is such a caller. Without D0 (debug.gta4.xr_dtrace
// unset: no token) N = the renderer's submitted frame number and the line below says src=frame (the judge then has no
// D0 to read it from). P is re-read every 64th frame. One log line per phase change (for a cross-check, not for the
// judge: the headset loses log lines):
//   Q3SAB phase=<0|1> token=<N> period=<P> src=<d0|frame>
// Header only, std + the Android property / log API (no project headers). Recorder thread only (no locks).
#pragma once

#include <cstdint>

#if defined(__ANDROID__)
#include <android/log.h>
#include <sys/system_properties.h>
#endif

namespace quest_q3s_ab {

// The phase of pair token N for period P (0: off -> phase 0).
inline bool PhaseOf(uint32_t token, uint32_t period) { return period != 0 && ((token / period) & 1u) != 0; }

// debug.gta4.q3s_ab's value: a decimal number (at most 1000000), anything else / empty = 0 (off).
inline uint32_t ParsePeriod(const char* s, int len) {
  if (!s || len <= 0) return 0;
  uint32_t v = 0;
  for (int i = 0; i < len && s[i]; ++i) {
    if (s[i] < '0' || s[i] > '9') return 0;
    v = v * 10u + uint32_t(s[i] - '0');
    if (v > 1000000u) v = 1000000u;
  }
  return v;
}

// A lever value "ab:<v>" (q3s A/B): v applies in phase 1 only, phase 0 = the lever off. Returns the text after "ab:"
// (and sets *ab) or s itself (*ab = false).
inline const char* StripAb(const char* s, int* len, bool* ab) {
  *ab = false;
  if (s && *len >= 3 && s[0] == 'a' && s[1] == 'b' && s[2] == ':') {
    *ab = true;
    *len -= 3;
    return s + 3;
  }
  return s;
}

struct State {
  uint32_t frame = 0xFFFFFFFFu;  // the frame the phase was fixed for
  uint32_t token = 0, period = 0, reads = 0;
  bool phase = false, said = false, d0 = false;
};
inline State& S() {
  static State s;
  return s;
}

// The pure latch (the host test drives it): fixes the phase of `frame` from its token (0 = no D0 token: the frame
// number) and the period. Returns true when the phase differs from the previous frame's (the caller logs then).
inline bool Latch(State& s, uint32_t frame, uint32_t d0_token, uint32_t period) {
  if (s.frame == frame) return false;
  s.frame = frame;
  s.d0 = d0_token != 0;
  s.token = d0_token ? d0_token : frame;
  const bool was = s.phase, had = s.said;
  s.period = period;
  s.phase = PhaseOf(s.token, period);
  s.said = true;
  return period && (!had || was != s.phase);
}

// The renderer's call: the phase of this frame (pair). d0_token: quest_xr::DtRecToken() (0 without D0).
inline bool Q3sAbPhase(uint32_t frame, uint32_t d0_token) {
  State& s = S();
  if (s.frame == frame) return s.phase;
  uint32_t period = s.period;
#if defined(__ANDROID__)
  if ((s.reads++ & 63u) == 0) {
    char b[PROP_VALUE_MAX] = {};
    const int n = __system_property_get("debug.gta4.q3s_ab", b);
    period = ParsePeriod(b, n);
  }
#endif
  if (Latch(s, frame, d0_token, period)) {
#if defined(__ANDROID__)
    __android_log_print(ANDROID_LOG_WARN, "Q3SAB", "Q3SAB phase=%u token=%u period=%u src=%s", s.phase ? 1u : 0u,
                        s.token, s.period, s.d0 ? "d0" : "frame");
#endif
  }
  return s.phase;
}

}  // namespace quest_q3s_ab
