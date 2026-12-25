// Vr-sw-live C2: TWO colour chains, RDR1 runtime/StereoMailbox.h:47-49 / StereoMailbox.cpp:726, 816 ("A second
// swapchain used on alternate blits ... The compositor holds an image until it picked up the next frame, so ... all 3
// images of one chain can be busy and xrWaitSwapchainImage would block the XR thread"; the next blit goes to the other
// chain). Note: RDR1's code default is ONE chain (StereoMailbox.cpp:493 propertyInt("debug.rdrvr.xrchains",1)) although
// its comment says 2; ours is 2 only while AppSW is live (the freeze: after a guard trip the runtime held all 3 images
// of our one chain ~28.6 s).
//
// The XR thread's copy (quest_xr.cpp CopyChains) asks PlanFrame which chain(s) to try this XR frame:
//   * one chain (OFF, or debug.gta4.xr_chains 1): chain 0 with today's wait - byte for byte today's path;
//   * two chains: the chain after the last successful copy first with the bounded wait (AppswColorWaitNs, 2 ms), the
//     other one second with a POLL (timeout 0: never more blocking than today). A chain whose last wait failed
//     (held by the runtime) goes first as a poll and the free chain is waited second, so a held chain costs one
//     non-blocking call per XR frame and new pairs keep reaching the eyes through the other chain.
// An image whose wait timed out stays acquired on its chain (releasing an image that was not waited is invalid); the
// next try of that chain waits it again. The projection layer names the chain of the last release (OpenXR shows that
// swapchain's last released image). std only; host test quest/xr/tests/xr_chains_tests.cpp (run_xr_chains_tests.sh).
#pragma once

#include <cstdint>

namespace quest_chains {

struct Ctl {
  int chains = 1;               // 1 = today, 2 = the second chain exists and is used
  int next = 0;                 // the chain tried first (the other one after a successful copy: alternate blits)
  uint32_t fail_run[2] = {};    // waits failed in a row per chain (0 = its last wait succeeded / never tried)
  uint32_t copies[2] = {}, fails[2] = {}, polls_ok = 0, frames_none = 0;  // statistics (5 s window)
};
struct Plan {
  int n = 1;
  int chain[2] = {0, 0};
  bool poll[2] = {false, false};  // true: wait timeout 0
};
inline Plan PlanFrame(const Ctl& c) {
  Plan p;
  if (c.chains < 2) return p;  // today: chain 0, today's wait
  const int first = c.next & 1, second = 1 - first;
  p.n = 2;
  if (c.fail_run[first] > 0 && c.fail_run[second] == 0) {
    p.chain[0] = first;  // held: a poll costs nothing, the free chain is waited
    p.poll[0] = true;
    p.chain[1] = second;
    p.poll[1] = false;
  } else {
    p.chain[0] = first;
    p.poll[0] = false;
    p.chain[1] = second;
    p.poll[1] = true;
  }
  return p;
}
// A wait on `chain` succeeded: the copy goes there and the next one to the other chain.
inline void NoteOk(Ctl& c, int chain, bool poll) {
  chain &= 1;
  c.fail_run[chain] = 0;
  ++c.copies[chain];
  if (poll) ++c.polls_ok;
  c.next = c.chains > 1 ? 1 - chain : 0;
}
inline void NoteFail(Ctl& c, int chain) {
  chain &= 1;
  ++c.fail_run[chain];
  ++c.fails[chain];
}
// debug.gta4.xr_chains at launch: "a" = auto (2 while AppSW is live), "2" = two always (also OFF: a test of the
// second chain without AppSW), anything else (empty, "1") = ONE chain, like RDR1's code default
// (StereoMailbox.cpp:493 debug.rdrvr.xrchains = 1). Measured with two chains, guard 1: the runtime held the images of
// BOTH chains (failing now c0 1712 c1 790) - two chains do not prevent the freeze, so they are opt-in only.
enum Mode : int { kAuto = 0, kOne = 1, kTwo = 2 };
inline Mode ParseMode(const char* text) {
  if (text && text[0] == '2' && !text[1]) return kTwo;
  if (text && text[0] == 'a' && !text[1]) return kAuto;
  return kOne;
}
inline bool Want(Mode m, bool appsw_live) { return m == kTwo || (m == kAuto && appsw_live); }
// Memory of one RGBA8 chain (bytes): images x width x height x 4 x layers.
inline uint64_t ChainBytes(uint32_t images, uint32_t w, uint32_t h, uint32_t layers) {
  return uint64_t(images) * w * h * 4u * layers;
}

}  // namespace quest_chains
