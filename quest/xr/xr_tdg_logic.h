// TDG (turn diagnosis). The smooth stick turn dropped the FPS a lot, a sharp head turn did not. The diagnosis is built
// into the game: every camera frame is put in ONE class (still / head turn / stick turn / walk), and the counters of
// every subsystem that could cost more while the view turns are summed per class, whatever thread they come from (the
// class of the moment: a render-side counter lands one or two frames late, negligible over a turn of a second or more).
// Every 5 s one logcat line per class that had frames (tag GTA4XR). Std only; host test quest/xr/tests/xr_tdg_tests.cpp
// (bash quest/xr/tests/run_xr_tdg_tests.sh).
//
// Line (one per class with frames in the window):
//   tdg w=<n> cls=<still|head|stick|move> share=<% of camera frames> | cam f=<frames> <ms>ms(max <ms>)
//     yaw v/c/h/p=<deg per camera frame: rendered view basis / the game's own camera / HMD / ped heading>
//     hset=<our heading sets per frame> (<us> us) | game <fps>fps <ms>ms(max <ms>) sh r/h=<sun redraws / holds per Present>
//     sstg=<re-centres per Present> water b/s/t=<lists built / kept / turn-forced per Present> env b/s=<..>
//     strm=<new streaming requests per Present> | rec <ms>ms(max <ms>) cmds=<per frame> pipe=<misses per frame>
//     (<wait ms per frame>) tex=<textures created per frame> sdc n/s/l=<memo natives / served / learned per frame>
//     | gpu=<kgsl busy %, 0.5 s samples>
// How to read it: compare cls=stick with cls=head and cls=still. A cost that appears only in cls=stick and follows the
// GAME camera (yaw c) or the ped (yaw p, hset), not the rendered view (yaw v moves in both head and stick), is the one
// the player feels.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace quest_tdg {

enum Cls : uint32_t { kStill = 0, kHead, kStick, kMove, kClsCount };
inline const char* ClsName(uint32_t c) {
  static const char* const k[kClsCount] = {"still", "head", "stick", "move"};
  return c < kClsCount ? k[c] : "?";
}

enum Ctr : uint32_t {
  // camera hook (main thread), once per screen-camera frame
  kCamFrames = 0,
  kCamUs,        // frame-to-frame interval of the camera hook (the game's update period)
  kViewMdeg,     // |yaw change| of the rendered view basis (stick turn + car / game camera; not the HMD)
  kGameCamMdeg,  // |yaw change| of the game's own camera (the follow camera behind the ped)
  kHeadMdeg,     // |yaw change| of the HMD (LOCAL)
  kPedMdeg,      // |yaw change| of the player ped's heading
  kHeadingSets,  // SET_CHAR_HEADING worker calls of the VR body turn (H1 and the camera hook's rule)
  kHeadingUs,    // ... their CPU time
  kGpuBusySum,   // kgsl gpu_busy_percentage samples (every 0.5 s)
  kGpuBusyN,
  kOnFoot,       // camera frames with the player on foot (gta4_quest_vr::g_on_foot; validity)
  kInCar,        // ... in a vehicle (gta4_quest_vr::g_vehicle != 0)
  // Present (render thread of the title)
  kPresents,
  kPresentUs,    // Present-to-Present interval (the GAME fps of the VR FPS COUNTER)
  kShRedraw,     // T-hold sun-shadow verdicts
  kShHold,
  kSstgRecentre, // sun stagger re-centres (a held basis replaced: a redraw follows)
  kWaterBuilt,   // water reflection list built (main thread, phase 17 builder)
  kWaterSkipped, // ... kept (the interval)
  kWaterForced,  // ... built only because the view turned (WATER REFL TURN)
  kEnvBuilt,
  kEnvSkipped,
  kStreamReq,    // streaming requests of an unloaded entry (sub_825120E8, state 0)
  // renderer (recorder thread)
  kRecFrames,
  kRecUs,        // RecordNativeFrame wall time
  kRecCmds,      // commands of the recorded frame
  kPipeMiss,     // pipeline creations / compile waits (RecordNativePipelineTiming)
  kPipeWaitUs,
  kTexCreate,    // native texture images created
  kSdcNatives,   // SDC memo: native proofs asked
  kSdcServed,    // ... served from the memo (live)
  kSdcLearn,     // ... entries learned / relearned
  kCtrCount
};
enum Mx : uint32_t { kMaxCamUs = 0, kMaxPresentUs, kMaxRecUs, kMxCount };

using Counts = std::array<std::array<uint64_t, kCtrCount>, kClsCount>;
using Maxes = std::array<std::array<uint64_t, kMxCount>, kClsCount>;

// ---- classification (one per camera frame) ----------------------------------------------------------------------
struct ClassifyIn {
  float turn_delta_rad = 0.0f;   // the right-stick turn applied this frame (smooth or snap; car turn included)
  float head_yaw_dps = 0.0f;     // |HMD yaw rate| (deg/s)
  float left_mag = 0.0f;         // |left stick|
};
struct ClassifyParams {
  float head_dps = 30.0f;   // above: a head turn
  float move_mag = 0.25f;   // the game's walk threshold
};
inline Cls Classify(const ClassifyIn& in, const ClassifyParams& p = {}) {
  if (std::fabs(in.turn_delta_rad) > 1e-6f) return kStick;  // a stick turn wins over a head turn at the same time
  if (std::isfinite(in.head_yaw_dps) && in.head_yaw_dps > p.head_dps) return kHead;
  if (std::isfinite(in.left_mag) && in.left_mag >= p.move_mag) return kMove;
  return kStill;
}

// |a - b| of two yaws (radians) in milli-degrees, wrapped; 0 for non-finite input.
inline uint64_t YawDeltaMdeg(float a, float b) {
  if (!std::isfinite(a) || !std::isfinite(b)) return 0;
  const double d = std::fabs(std::remainder(double(a) - double(b), 2.0 * 3.14159265358979323846));
  return uint64_t(d * (180.0 / 3.14159265358979323846) * 1000.0 + 0.5);
}

// The HMD yaw (radians, about OpenXR +y) of a unit quaternion {x, y, z, w}: the heading of its -z (forward) on the
// x/z plane. Looking straight down / up has no yaw: returns NaN there (|forward.xz| < 0.2).
inline float HmdYaw(const float q[4]) {
  const float x = q[0], y = q[1], z = q[2], w = q[3];
  // forward = R * (0, 0, -1)
  const float fx = -(2.0f * (x * z + w * y));
  const float fz = -(1.0f - 2.0f * (x * x + y * y));
  if (fx * fx + fz * fz < 0.04f) return NAN;
  return std::atan2(-fx, -fz);  // 0 = straight ahead (-z), positive = turned left (counter-clockwise from above)
}

// ---- the window line ----------------------------------------------------------------------------------------------
inline double Per(uint64_t v, uint64_t n) { return n ? double(v) / double(n) : 0.0; }

// One class's line; empty when the class had no frame on any thread.
inline std::string ClassLine(uint64_t window, uint32_t cls, const Counts& c, const Maxes& m, uint64_t cam_total) {
  if (cls >= kClsCount) return {};
  const auto& k = c[cls];
  const auto& x = m[cls];
  if (!k[kCamFrames] && !k[kPresents] && !k[kRecFrames]) return {};
  const uint64_t cf = k[kCamFrames], pf = k[kPresents], rf = k[kRecFrames];
  const double game_fps = k[kPresentUs] ? double(pf) * 1e6 / double(k[kPresentUs]) : 0.0;
  char b[900];
  std::snprintf(
      b, sizeof(b),
      "tdg w=%llu cls=%s share=%.0f%% | cam f=%llu %.1fms(max %.0f) yaw v/c/h/p=%.2f/%.2f/%.2f/%.2f hset=%.2f (%.0f us) | "
      "game %.1ffps %.1fms(max %.0f) sh r/h=%.2f/%.2f sstg=%.2f water b/s/t=%.2f/%.2f/%.2f env b/s=%.2f/%.2f "
      "strm=%.1f | rec %.1fms(max %.0f) cmds=%.0f pipe=%.2f (%.2fms) tex=%.2f sdc n/s/l=%.0f/%.0f/%.1f | gpu=%.0f%% "
      "foot=%.2f car=%.2f",
      (unsigned long long)window, ClsName(cls), cam_total ? 100.0 * double(cf) / double(cam_total) : 0.0,
      (unsigned long long)cf, Per(k[kCamUs], cf) / 1000.0, double(x[kMaxCamUs]) / 1000.0,
      Per(k[kViewMdeg], cf) / 1000.0, Per(k[kGameCamMdeg], cf) / 1000.0, Per(k[kHeadMdeg], cf) / 1000.0,
      Per(k[kPedMdeg], cf) / 1000.0, Per(k[kHeadingSets], cf), Per(k[kHeadingUs], cf), game_fps,
      Per(k[kPresentUs], pf) / 1000.0, double(x[kMaxPresentUs]) / 1000.0, Per(k[kShRedraw], pf), Per(k[kShHold], pf),
      Per(k[kSstgRecentre], pf), Per(k[kWaterBuilt], pf), Per(k[kWaterSkipped], pf), Per(k[kWaterForced], pf),
      Per(k[kEnvBuilt], pf), Per(k[kEnvSkipped], pf), Per(k[kStreamReq], pf), Per(k[kRecUs], rf) / 1000.0,
      double(x[kMaxRecUs]) / 1000.0, Per(k[kRecCmds], rf), Per(k[kPipeMiss], rf), Per(k[kPipeWaitUs], rf) / 1000.0,
      Per(k[kTexCreate], rf), Per(k[kSdcNatives], rf), Per(k[kSdcServed], rf), Per(k[kSdcLearn], rf),
      Per(k[kGpuBusySum], k[kGpuBusyN]), Per(k[kOnFoot], cf), Per(k[kInCar], cf));
  return b;
}

// The window's pose line (direction-matched baselines): the view / game camera yaw (deg, game world) at the window's
// last camera frame.
inline std::string PoseLine(uint64_t window, float view_yaw_rad, float game_cam_yaw_rad) {
  char b[160];
  std::snprintf(b, sizeof(b), "tdg w=%llu pose vyaw=%.1f gyaw=%.1f", (unsigned long long)window,
                double(view_yaw_rad) * (180.0 / 3.14159265358979323846),
                double(game_cam_yaw_rad) * (180.0 / 3.14159265358979323846));
  return b;
}

// A delta of a monotonic counter that may be reset under us (a window restart): a smaller value starts over.
inline uint64_t MonoDelta(uint64_t now, uint64_t& prev) {
  const uint64_t d = now >= prev ? now - prev : now;
  prev = now;
  return d;
}

}  // namespace quest_tdg
