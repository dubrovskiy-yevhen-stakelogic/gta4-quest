// HCH (hitch probe): the exports of quest/xr/xr_hitch.inc (logic, counters and the line formats:
// quest/xr/xr_hitch_logic.h). No Vulkan / OpenXR types: the title hooks (libmain), the stereo layer and the
// gta4_native recorder plugin include it. Off (debug.gta4.hitch 0): HitchOn() is one relaxed load and every site
// skips its clock reads. Default ON: one GTA4XR line per frame over debug.gta4.hitch_ms (default 40) and a 5 s "hitch
// sum" line.
#pragma once

#include <time.h>

#include <chrono>
#include <cstdint>

#include "xr_hitch_logic.h"

#ifndef QUEST_XR_EXPORT
#define QUEST_XR_EXPORT __attribute__((visibility("default")))
#endif

namespace quest_xr {

QUEST_XR_EXPORT bool HitchOn();
// Any thread: counter `ctr` (quest_hitch::Ctr) += n in the current frame.
QUEST_XR_EXPORT void HitchAdd(uint32_t ctr, uint64_t n);
// Any thread: max counter `mx` (quest_hitch::Mx) = max(.., v).
QUEST_XR_EXPORT void HitchMax(uint32_t mx, uint64_t v);
// Any thread (fixz F2): one title wait of `us`: n_ctr += 1, us_ctr += us on the title render thread (the thread of
// the latest Present), else kWaitOtherN / kWaitOtherUs (quest_hitch::RouteWait).
QUEST_XR_EXPORT void HitchWaitAdd(uint32_t n_ctr, uint32_t us_ctr, uint64_t us);
// Any thread: one pipeline creation (graphics or compute) of `us`; the thread decides recorder / background
// (the recorder thread is the one that called ThreadRole("recorder")). Counts cold (> 5 ms) and the max.
QUEST_XR_EXPORT void HitchPipeCreate(uint64_t us);
// Any thread, debug.gta4.pipe_keys 1 only: one line for a creation over 5 ms (src: "sync" / "job" / "replay" / ...).
QUEST_XR_EXPORT void HitchPipeKey(const char* src, uint64_t vs_hash, uint64_t ps_hash, uint64_t us);
QUEST_XR_EXPORT bool HitchPipeKeysOn();
// The title's Present (render thread): cuts the frame, prints the hitch line / the 5 s summary.
QUEST_XR_EXPORT void HitchPresent();
// The camera hook (game update thread), once per screen-camera frame: its interval + the frame's context.
QUEST_XR_EXPORT void HitchCamFrame(bool cutscene, bool in_car);
// Any thread: one WARN line "hitch <text>" (GTA4XR) unless the probe is off: the cache startup / checkpoint lines.
QUEST_XR_EXPORT void HitchNote(const char* text);
// CUTSWEEP (quest/vr/gta4_vr_sweep.cpp, debug.gta4.cutsweep; xr_hitch_logic.h SceneTag / SceneAcc / XrSceneAcc):
// the game thread's scene tag of the moment (seq 0 = no scene; `name` is kept per seq). Only the sweep driver calls
// it: with no sweep the tag stays 0 and nothing changes for players.
QUEST_XR_EXPORT void HitchSceneTag(const quest_hitch::SceneTag& tag, const char* name);
// XR thread, once per XR frame (quest_xr.cpp Frame): counts new images / repeats for the "XR scene" line while a scene
// tag is set (else one relaxed load).
QUEST_XR_EXPORT void HitchXrFrame(bool new_image, bool appsw, bool theater, bool help_third);
// Any thread: OR `buttons` (XInput bits; 0x1000 = A, the game's cutscene skip) into the pad ReadPad returns for `ms`.
// The sweep's cap / timeout skip; never called without debug.gta4.cutsweep.
QUEST_XR_EXPORT void SweepPadPulse(uint16_t buttons, uint32_t ms);

inline uint64_t HitchNowUs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}

// STEADY: the calling thread's CPU time (CLOCK_THREAD_CPUTIME_ID, as quest/deferred/nd_af_cpu.inc), microseconds; 0
// if the clock fails. (fixz F5) POSIX thread clock on Android / Linux only, as nd_af_cpu.inc / cpu_buckets.inc guard
// it (this header does not include rex/platform.h, so __ANDROID__); 0 elsewhere (the host tests, a Windows build).
inline uint64_t HitchThreadCpuUs() {
#if defined(__ANDROID__) || defined(__linux__)
  timespec ts{};
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0) return 0;
  return uint64_t(ts.tv_sec) * 1000000ull + uint64_t(ts.tv_nsec) / 1000ull;
#else
  return 0;
#endif
}
// The title's blocking waits (graphics_system.cpp SubmitTitleCommand / the texture lock, quest/lean/lean_builder.inc):
// begin = 0 unless the wait will block and the probe is on (then one clock read on each side of the wait).
inline uint64_t HitchWaitBegin(bool blocks) { return blocks && HitchOn() ? HitchNowUs() : 0; }
// (fixz F2) HitchWaitAdd counts it on the render thread's counters only when the waiting thread is the one of the
// latest Present, else as kWaitOther (quest_hitch::RouteWait).
inline void HitchWaitEnd(uint64_t begin_us, uint32_t n_ctr, uint32_t us_ctr) {
  if (!begin_us) return;
  const uint64_t now = HitchNowUs();
  HitchWaitAdd(n_ctr, us_ctr, now > begin_us ? now - begin_us : 0);
}
// A capacity wait: presents ahead (the recorder hand-off) wins over a full queue when both hold.
inline void HitchCapacityWaitEnd(uint64_t begin_us, bool presents_full) {
  HitchWaitEnd(begin_us, presents_full ? quest_hitch::kWaitPresN : quest_hitch::kWaitQueueN,
               presents_full ? quest_hitch::kWaitPresUs : quest_hitch::kWaitQueueUs);
}

// RAII: count `n_ctr` += 1 and `us_ctr` += the scope's microseconds; nothing (one relaxed load) while off.
class HitchScope {
 public:
  HitchScope(uint32_t n_ctr, uint32_t us_ctr) : n_(n_ctr), us_(us_ctr), t0_(HitchOn() ? HitchNowUs() : 0) {}
  ~HitchScope() {
    if (!t0_) return;
    HitchAdd(n_, 1);
    HitchAdd(us_, HitchNowUs() - t0_);
  }
  bool active() const { return t0_ != 0; }
  uint64_t elapsed_us() const { return t0_ ? HitchNowUs() - t0_ : 0; }
  HitchScope(const HitchScope&) = delete;
  HitchScope& operator=(const HitchScope&) = delete;

 private:
  uint32_t n_, us_;
  uint64_t t0_;
};

}  // namespace quest_xr
