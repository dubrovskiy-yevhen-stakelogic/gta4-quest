// The std-only part of the three measurement experiments. MEASUREMENT ONLY: nothing here is a feature; every arm is
// off by default.
//   * Exp. 1 sensitivity: the calibrated per-frame spin of a thread role and of the burner thread (quest/xr/
//     m28_sens.inc), the frame-rate cap of the title thread, the GPU copy arm's geometry and its time trip
//     (quest/m28/m28_gpu.inc);
//   * Exp. 2 GPU ceilings: the constant-colour fragment shader of the light / sun arm (SPIR-V words built here);
//   * Exp. 3 census: the coarse "why not simple" reasons and the texture-signature uniqueness of a frame.
// Pure header: standard library only (host test quest/m28/tests/m28_logic_tests.cpp).
// Included at global scope (tests, quest_xr.cpp) and inside namespace rex::graphics::gta4_native (graphics_system.cpp
// through quest/m28/*.inc); every function is inline.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

namespace quest_m28 {

// ---- Exp. 1: spins ------------------------------------------------------------------------------------------------
// debug.gta4.spin_<role>_us / spin_burner_us are clamped to [0, kSpinMaxUs]; a spin stops at the requested thread CPU
// time or at its wall cap (2 x us + 2 ms: a preempted spinner never holds its thread longer), whichever comes first.
inline constexpr int64_t kSpinMaxUs = 8000;
inline int64_t SpinClampUs(int64_t us) { return us <= 0 ? 0 : (us > kSpinMaxUs ? kSpinMaxUs : us); }
inline int64_t SpinWallCapNs(int64_t us) { return (2 * SpinClampUs(us) + 2000) * 1000; }

// ---- Exp. 1b: frame-rate cap (debug.gta4.fps_cap, the title thread at its Present) --------------------------------
// fps in [kCapMinFps, kCapMaxFps] (else off). Deadline pacing: the frame after `deadline` waits until it; a frame
// later than one whole period re-anchors at `now` (no catch-up burst). Returns the wall time to wait until (0: none)
// and advances `deadline`.
inline constexpr uint32_t kCapMinFps = 10, kCapMaxFps = 120;
inline bool CapValid(uint32_t fps) { return fps >= kCapMinFps && fps <= kCapMaxFps; }
inline int64_t CapPeriodNs(uint32_t fps) { return CapValid(fps) ? int64_t(1000000000) / int64_t(fps) : 0; }
struct CapState {
  uint32_t fps = 0;
  int64_t deadline_ns = 0;  // the earliest start of the next frame (0: not anchored)
};
inline int64_t CapPlan(CapState& s, uint32_t fps, int64_t now_ns) {
  if (!CapValid(fps)) {
    s = {};
    return 0;
  }
  const int64_t period = CapPeriodNs(fps);
  if (s.fps != fps || s.deadline_ns == 0) {
    s.fps = fps;
    s.deadline_ns = now_ns + period;
    return 0;
  }
  if (now_ns < s.deadline_ns) {
    const int64_t wait_until = s.deadline_ns;
    s.deadline_ns += period;
    return wait_until;
  }
  // Late: one missed period continues the grid, more re-anchors.
  s.deadline_ns = now_ns - s.deadline_ns < period ? s.deadline_ns + period : now_ns + period;
  return 0;
}

// ---- Exp. 1: GPU copy arm (gta4_quest_m28_gpu_mb) ------------------------------------------------------------------
// Two RGBA8 images kWidth wide; N MiB = N * 64 rows (16 KiB a row), copied src -> dst once per frame in bands of
// kBandRows rows (one vkCmdCopyImage per band: a preemption point every 16 MiB). N is clamped to [0, kMaxMb] and to
// the device's maxImageDimension2D rows. The src is filled once with noise (UBWC must not compress it) from a
// kNoiseRows-row staging buffer repeated down the image.
inline constexpr uint32_t kWidth = 4096, kBytesPerRow = kWidth * 4, kRowsPerMb = (1u << 20) / kBytesPerRow;
inline constexpr uint32_t kMaxMb = 256, kBandRows = 1024, kNoiseRows = 256;
inline constexpr uint64_t kNoiseBytes = uint64_t(kNoiseRows) * kBytesPerRow;  // 4 MiB
struct GpuGeometry {
  uint32_t mb = 0;     // effective MiB per copy (0: off)
  uint32_t rows = 0;   // image height
  uint32_t bands = 0;  // vkCmdCopyImage calls per frame
};
inline GpuGeometry GpuGeometryFor(uint32_t mb, uint32_t max_dimension) {
  GpuGeometry g;
  mb = std::min(mb, kMaxMb);
  const uint32_t max_mb = max_dimension / kRowsPerMb;
  mb = std::min(mb, max_mb);
  if (!mb) return g;
  g.mb = mb;
  g.rows = mb * kRowsPerMb;
  g.bands = (g.rows + kBandRows - 1) / kBandRows;
  return g;
}
// The arm's GPU time trip (hang guard, the nd_fog / nd_gcull rule): override_ms if set, else max(12 ms, 0.12 ms per
// MiB) capped at 32 ms (a copy of N MiB reads N and writes N: ~0.06-0.07 ms per MiB at ~30 GB/s; 2x margin).
inline uint64_t GpuTripNs(uint32_t mb, uint32_t override_ms) {
  if (override_ms) return uint64_t(std::min(override_ms, 100u)) * 1000000ull;
  const uint64_t auto_ns = std::max<uint64_t>(12000000ull, uint64_t(mb) * 120000ull);
  return std::min<uint64_t>(auto_ns, 32000000ull);
}
// xorshift64* noise for the staging buffer (deterministic: same bytes every session).
inline void FillNoise(uint8_t* data, uint64_t bytes, uint64_t seed = 0x9E3779B97F4A7C15ull) {
  uint64_t x = seed ? seed : 1;
  uint64_t i = 0;
  for (; i + 8 <= bytes; i += 8) {
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    const uint64_t v = x * 0x2545F4914F6CDD1Dull;
    std::memcpy(data + i, &v, 8);
  }
  for (; i < bytes; ++i) data[i] = uint8_t(i * 131u + 7u);
}

// ---- Exp. 2 (c): the constant-colour fragment shader ---------------------------------------------------------------
// SPIR-V 1.0, Shader, entry point "shaderMain" (the name the renderer passes for title pixel shaders), Fragment,
// OriginUpperLeft, one vec4 output at Location 0 storing a constant. No inputs, no descriptors, no discard: every
// light / sun draw keeps its raster, depth / stencil tests and ONE/ONE blend; only the shader's ALU and texture
// reads go. The picture is WRONG by design (flat light): a ceiling, never a candidate.
inline std::vector<uint32_t> ConstFragmentSpirv(const float rgba[4]) {
  enum : uint32_t { kVoid = 1, kFn, kFloat, kVec4, kPtr, kOut, kC0, kC1, kC2, kC3, kComp, kMain, kLabel, kBound };
  const auto op = [](uint32_t words, uint32_t opcode) { return (words << 16) | opcode; };
  std::vector<uint32_t> w = {0x07230203u, 0x00010000u, 0u, kBound, 0u};
  const auto add = [&w](std::initializer_list<uint32_t> list) { w.insert(w.end(), list.begin(), list.end()); };
  add({op(2, 17), 1});                       // OpCapability Shader
  add({op(3, 14), 0, 1});                    // OpMemoryModel Logical GLSL450
  // OpEntryPoint Fragment %main "shaderMain" %out ("shad" "erMa" "in\0\0")
  add({op(7, 15), 4, kMain, 0x64616873u, 0x614D7265u, 0x00006E69u, kOut});
  add({op(3, 16), kMain, 7});                // OpExecutionMode %main OriginUpperLeft
  add({op(4, 71), kOut, 30, 0});             // OpDecorate %out Location 0
  add({op(2, 19), kVoid});                   // OpTypeVoid
  add({op(3, 33), kFn, kVoid});              // OpTypeFunction %void
  add({op(3, 22), kFloat, 32});              // OpTypeFloat 32
  add({op(4, 23), kVec4, kFloat, 4});        // OpTypeVector %float 4
  add({op(4, 32), kPtr, 3, kVec4});          // OpTypePointer Output %v4
  add({op(4, 59), kPtr, kOut, 3});           // OpVariable %ptr Output
  for (uint32_t i = 0; i < 4; ++i) {
    uint32_t bits;
    std::memcpy(&bits, &rgba[i], 4);
    add({op(4, 43), kFloat, kC0 + i, bits});  // OpConstant %float
  }
  add({op(7, 44), kVec4, kComp, kC0, kC1, kC2, kC3});  // OpConstantComposite %v4
  add({op(5, 54), kVoid, kMain, 0, kFn});    // OpFunction %void None %fn
  add({op(2, 248), kLabel});                 // OpLabel
  add({op(3, 62), kOut, kComp});             // OpStore %out %comp
  add({op(1, 253)});                         // OpReturn
  add({op(1, 56)});                          // OpFunctionEnd
  return w;
}
// Structural check of a module (header, every instruction's word count inside the module): the host test runs it on
// ConstFragmentSpirv; graphics_system.cpp refuses a module that fails it.
inline bool SpirvWellFormed(const std::vector<uint32_t>& w) {
  if (w.size() < 5 || w[0] != 0x07230203u || w[3] == 0) return false;
  size_t i = 5;
  while (i < w.size()) {
    const uint32_t count = w[i] >> 16;
    if (!count || i + count > w.size()) return false;
    i += count;
  }
  return i == w.size();
}

// gta4_quest_m28_light_const bits: which light shader families are replaced (NdFamily of the pixel shader hash,
// quest/deferred/nd_light_families.h): 1 local lights (ps4 ps5 ps6 ps9 ps14), 2 globals (ps0 sun / moon, ps1 sun
// partial, ps2 / ps3 night).
inline constexpr uint32_t kLightLocal = 1, kLightGlobal = 2;

// ---- Exp. 3 census (gta4_quest_m28_census) -------------------------------------------------------------------------
// Coarse first-failing reason of a draw for the simple template class (M3 S1: class None, no probe, no ps41, no
// temporal, no light role). The exact admission predicates are P5's census (gta4_quest_p5_check 1); this one needs no
// P5 records and runs on the PrepareFrameTextures command list of a census frame.
enum Why : uint8_t {
  kWhySimple = 0,
  kWhyUp,        // DrawPrimitiveUp (inline vertices)
  kWhyPrim,      // DrawPrimitive (not indexed)
  kWhyOld,       // no lean record: the old capture path (ValidateAndCopy)
  kWhyTrace,     // a fire / bulb / phone / tv trace context
  kWhyTemporal,  // temporal instance / composite / scene binding
  kWhyLight,     // lighting role != None
  kWhyPs41,      // the ps41 edge pass
  kWhyRun,       // an A-full run window (head or member: nd_cmd.window_offset)
  kWhyCount,
};
inline constexpr const char* kWhyNames[kWhyCount] = {"simple", "up", "prim", "old", "trace",
                                                     "temporal", "light", "ps41", "run"};
// Sorted, unique copy of `v` (in place); returns the unique count.
inline size_t SortUnique(std::vector<uint64_t>& v) {
  std::sort(v.begin(), v.end());
  v.erase(std::unique(v.begin(), v.end()), v.end());
  return v.size();
}
// Elements of sorted-unique `cur` also in sorted-unique `prev`.
inline size_t CountKept(const std::vector<uint64_t>& prev, const std::vector<uint64_t>& cur) {
  size_t kept = 0;
  auto p = prev.begin();
  for (uint64_t x : cur) {
    p = std::lower_bound(p, prev.end(), x);
    if (p == prev.end()) break;
    if (*p == x) ++kept;
  }
  return kept;
}
// One census window (sums over its census frames).
struct CensusWindow {
  uint64_t frames = 0, commands = 0, draws = 0;
  uint64_t why[kWhyCount] = {};
  uint64_t sig_draws = 0;    // draws with a texture_inputs_signature
  uint64_t sig_unique = 0;   // distinct signatures per frame (summed)
  uint64_t sig_simple = 0;   // signatures of simple-class draws
  uint64_t sig_simple_unique = 0;
  uint64_t sig_kept = 0;     // this frame's distinct signatures also in the previous census frame
  uint64_t sig_kept_base = 0;  // ... out of (frames with a previous census frame)
  uint64_t cost_ns = 0;
};
inline std::string FormatCensus(uint64_t serial, double seconds, uint32_t period, const CensusWindow& w) {
  const double f = w.frames ? double(w.frames) : 1.0;
  const double d = w.draws ? double(w.draws) : 1.0;
  std::string s = "m28-census w=" + std::to_string(serial) + " s=" + std::to_string(int(seconds + 0.5)) +
                  " n=" + std::to_string(period) + " frames=" + std::to_string(w.frames);
  char buf[160];
  std::snprintf(buf, sizeof(buf), " cmds/f=%.0f draws/f=%.0f |", double(w.commands) / f, double(w.draws) / f);
  s += buf;
  for (uint32_t i = 0; i < kWhyCount; ++i) {
    std::snprintf(buf, sizeof(buf), " %s=%.1f%%", kWhyNames[i], 100.0 * double(w.why[i]) / d);
    s += buf;
  }
  std::snprintf(buf, sizeof(buf),
                " | sig draws/f=%.0f uniq/f=%.0f uniq_share=%.1f%% simple/f=%.0f simple_uniq/f=%.0f kept_prev=%.1f%%"
                " | cost_us/f=%.0f",
                double(w.sig_draws) / f, double(w.sig_unique) / f,
                w.sig_draws ? 100.0 * double(w.sig_unique) / double(w.sig_draws) : 0.0, double(w.sig_simple) / f,
                double(w.sig_simple_unique) / f,
                w.sig_kept_base ? 100.0 * double(w.sig_kept) / double(w.sig_kept_base) : 0.0,
                double(w.cost_ns) / f * 1e-3);
  s += buf;
  return s;
}

}  // namespace quest_m28
