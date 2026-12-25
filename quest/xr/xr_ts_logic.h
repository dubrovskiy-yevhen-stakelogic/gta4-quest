// The pure part of the XR-1 / XR-2 GPU timestamps (quest/xr/xr_ts.inc): decoding one query pair read
// with VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT, and the 5 s statistics window
// of the "XR present" line (n, mean, p90, max in microseconds). Only std; host test
// quest/xr/tests/xr_ts_tests.cpp.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>

enum XrTsPairStatus : int {
  kXrTsPairOk = 0,
  kXrTsPairUnavailable = 1,  // a query of the pair has no value (availability word 0)
  kXrTsPairBad = 2,          // no valid bits / period, or a duration above the sanity limit
};

// Mask of the valid low bits of a timestamp (VkQueueFamilyProperties::timestampValidBits).
inline uint64_t XrTsValidMask(uint32_t valid_bits) {
  if (valid_bits == 0) return 0;
  if (valid_bits >= 64) return ~uint64_t(0);
  return (uint64_t(1) << valid_bits) - 1;
}

// raw = {begin value, begin availability, end value, end availability} (two queries, stride 16 bytes).
// The difference is taken modulo 2^valid_bits (a counter that wrapped between the two writes).
// max_ns: durations above it are rejected as bogus (kXrTsPairBad).
inline XrTsPairStatus XrTsDecodePair(const uint64_t raw[4], uint32_t valid_bits, double period_ns,
                                     double max_ns, double* out_ns) {
  if (out_ns) *out_ns = 0.0;
  if (raw[1] == 0 || raw[3] == 0) return kXrTsPairUnavailable;
  const uint64_t mask = XrTsValidMask(valid_bits);
  if (mask == 0 || !(period_ns > 0.0)) return kXrTsPairBad;
  const uint64_t ticks = ((raw[2] & mask) - (raw[0] & mask)) & mask;
  const double ns = double(ticks) * period_ns;
  if (ns > max_ns) return kXrTsPairBad;
  if (out_ns) *out_ns = ns;
  return kXrTsPairOk;
}

// Statistics window (owner thread / mutex of the caller). Mean and max over every sample; p90 (nearest
// rank) over the first kCap samples of the window (5 s at <= 90 Hz stays below it).
struct XrTsWindow {
  static constexpr uint32_t kCap = 1024;
  float us[kCap] = {};
  uint32_t kept = 0;         // samples in us[]
  uint32_t n = 0;            // all samples
  double sum_us = 0.0, max_us = 0.0;
  uint32_t unavailable = 0, bad = 0;

  void Add(double sample_us) {
    if (kept < kCap) us[kept++] = float(sample_us);
    ++n;
    sum_us += sample_us;
    max_us = std::max(max_us, sample_us);
  }
  void Note(XrTsPairStatus status, double ns) {
    if (status == kXrTsPairOk) {
      Add(ns * 1e-3);
    } else if (status == kXrTsPairUnavailable) {
      ++unavailable;
    } else {
      ++bad;
    }
  }
  void Reset() {
    kept = n = 0;
    sum_us = max_us = 0.0;
    unavailable = bad = 0;
  }
};

struct XrTsStats {
  uint32_t n = 0;
  double mean_us = 0.0, p90_us = 0.0, max_us = 0.0;
};

// Reorders w.us[0..kept) (the window is reset after a report anyway).
inline XrTsStats XrTsSummarize(XrTsWindow& w) {
  XrTsStats st;
  st.n = w.n;
  if (w.n == 0) return st;
  st.mean_us = w.sum_us / double(w.n);
  st.max_us = w.max_us;
  if (w.kept > 0) {
    // nearest rank: the ceil(0.9 * kept)-th smallest sample
    uint32_t rank = uint32_t((uint64_t(w.kept) * 9 + 9) / 10);
    if (rank < 1) rank = 1;
    float* nth = w.us + (rank - 1);
    std::nth_element(w.us, nth, w.us + w.kept);
    st.p90_us = *nth;
  }
  return st;
}

// "<name> n=.. mean_us=.. p90_us=.. max_us=.. na=.. bad=.." (no leading separator). Returns snprintf's value.
inline int XrTsFormat(char* out, size_t size, const char* name, XrTsWindow& w) {
  const uint32_t unavailable = w.unavailable, bad = w.bad;
  const XrTsStats st = XrTsSummarize(w);
  return std::snprintf(out, size, "%s n=%u mean_us=%.0f p90_us=%.0f max_us=%.0f na=%u bad=%u", name, st.n,
                       st.mean_us, st.p90_us, st.max_us, unavailable, bad);
}

// Nearest-rank percentile (1..100) over the first kCap samples (reorders w.us[0..kept)); 0 when empty.
inline double XrTsPercentile(XrTsWindow& w, uint32_t pct) {
  if (w.kept == 0) return 0.0;
  pct = std::min<uint32_t>(std::max<uint32_t>(pct, 1u), 100u);
  uint32_t rank = uint32_t((uint64_t(w.kept) * pct + 99) / 100);
  if (rank < 1) rank = 1;
  float* nth = w.us + (rank - 1);
  std::nth_element(w.us, nth, w.us + w.kept);
  return *nth;
}

// "<name> n=.. p50_ms=.. p90_ms=.. max_ms=.." of a window of microsecond samples (S0 xr1_lat). Reorders w.us.
inline int XrTsFormatLatency(char* out, size_t size, const char* name, XrTsWindow& w) {
  const double p50 = XrTsPercentile(w, 50), p90 = XrTsPercentile(w, 90);
  return std::snprintf(out, size, "%s n=%u p50_ms=%.1f p90_ms=%.1f max_ms=%.1f", name, w.n, p50 * 1e-3, p90 * 1e-3,
                       w.max_us * 1e-3);
}
