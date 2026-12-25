// TREE1 (quest/tree1/tree1_logic.h): the stereo layer's scope gate for a held tree draw (stereo_tape.cpp T1Scope /
// Tree1Hold / Tree1Take), std only, host-tested (tests/tree1_tests.cpp).
//
// Codes (Tree1Hold's return, the TREE1 line's lwhy=): 1 ok, 2 no hooks, 3 no scope, 4 a scope condition (sub below),
// 5 a global mode (sub below), 6 a right-eye pipeline that is not the left one (NdRightPipeline), 7 bad arguments or the
// bound pipeline is not the recorder's, 8 the one slot is taken by another thread.
//
// What does NOT refuse (second pass, the 3S measurement profile; each with its proof):
//  * the host gate's tape chunks (HgLatched: debug.gta4.xr_hgate set, hg-split / CX491 K2 parts). Every part edge is a
//    kHgCut* record (hg_split.inc PutRecord -> Put(FOp::kHgCut)) made OUTSIDE a scope: kCut0 at the frame's taped
//    begin, kCut / kCutLast at the exit of WEndRendering after `legal = !r->in_scope ...` and after its own
//    PkFlushOwner (which emits a held draw first), kCutLast at a prefix BeginQuery (before the stereo BeginFrame), kSeal
//    at EndFrameImpl. A held draw lives only inside a scope (code 3 otherwise) and is emitted by the PkGuard of every
//    wrapped entry (CmdEndRendering included) and by Put's safety net (late) before any record. So a held draw is always
//    on the tape before the part edge that follows it, in the part where its cull-6 position was; Take succeeds only
//    when nothing was recorded since the hold (same command buffer, same open chunk), so the merged draw replaces the
//    two draws inside one part. The escape drains (a foreign pNext begin / barrier) are wrapped entries too (PkGuard).
//  * RP2 twins existing on the device (ndrp2::TwinFlags): a twin is used only inside an RP2 instance (left: WBindPipeline
//    ndrp2::LeftBind when nd_inst.active; right: ReplayScope's kPipeline when the job's inst.active, i.e. nd_rp2_job).
//    Both are refused per scope (sub inst / rp2_job), so in the scopes that hold the taped pipeline is bound as is in
//    both eyes; twins are made only for 1 x RGBA16F pipelines anyway (the G-buffer has 3 colours).
//  * CXMRT mode 0 (debug.gta4.gmrt_build=1, gmrt empty/0: cx_mrt.live on every G eye scope): mode 0 picks lane 0 =
//    the original pipeline for both eyes (cxmrt::PipeOf(0) = 0), no index cap (14/15), no scissor (Tiny 11/15). It only
//    counts draws (Scope::Count in WDrawIndexed: the emitted held draw and the merged draw are counted like any draw)
//    and times the G intervals. The private pipeline is created through the hooked vkCreateGraphicsPipelines, so
//    cxmrt::Create gives it its bundle like every G pipeline (no lane miss). Modes 7..15 (diagnostic variants: writes
//    off, empty FS, cull FRONT_AND_BACK, index cap 3, tiny scissor) still refuse (sub cx_mrt).
// Still refusing: mv (the multiview variant map), dead_skip, nd_u3 (the 4-attachment U3 variant), an RP2 instance /
// stale twin / RP2 job, async secondaries, CXMRT modes != 0, global multiview / layered twins.
#pragma once
#include <cstdint>

namespace quest_tree1 {

enum ScopeSub : uint32_t {
  kSubMv = 0, kSubDead, kSubU3, kSubInst, kSubRp2Job, kSubCxMrt, kSubAsync, kSubMultiview, kSubLayered, kSubCount
};
inline const char* ScopeSubName(uint32_t s) {
  static const char* const kNames[kSubCount] = {"mv", "dead_skip", "nd_u3", "nd_inst", "rp2_job",
                                                "cx_mrt", "async", "multiview", "layered"};
  return s < kSubCount ? kNames[s] : "?";
}
// Modes that are on but do not refuse (counted at a hold: the TREE1 line's lon=).
enum ScopeOn : uint32_t { kOnHg = 0, kOnTwins, kOnCxMrt0, kOnCount };

// Tree1Refusals' slots: codes 0..8, then kSubCount subs, then kOnCount modes.
inline constexpr int kRefusalSlots = 9 + int(kSubCount) + int(kOnCount);

struct ScopeIn {
  bool hooks = true, rec = true, in_scope = true;
  bool mv = false, dead_skip = false, u3 = false, inst_active = false, inst_stale = false, rp2_job = false;
  bool cx_mrt_live = false;
  uint32_t cx_mrt_mode = 0;
  bool async = false;
  bool hg_latched = false, twins = false, multiview = false, layered = false;
};

// 1 ok, 2 / 3 / 4 / 5 (sub: the first refusing condition, kSubCount when none).
inline uint32_t ScopeWhy(const ScopeIn& s, uint32_t* sub) {
  *sub = kSubCount;
  if (!s.hooks) return 2;
  if (!s.rec || !s.in_scope) return 3;
  const bool scope[] = {s.mv, s.dead_skip, s.u3, s.inst_active || s.inst_stale, s.rp2_job,
                        s.cx_mrt_live && s.cx_mrt_mode != 0, s.async};
  for (uint32_t i = 0; i < sizeof(scope) / sizeof(scope[0]); ++i)
    if (scope[i]) { *sub = i; return 4; }
  if (s.multiview) { *sub = kSubMultiview; return 5; }
  if (s.layered) { *sub = kSubLayered; return 5; }
  return 1;
}
// The modes on at an accepted hold (bits of ScopeOn).
inline uint32_t ScopeOnBits(const ScopeIn& s) {
  return (s.hg_latched ? 1u << kOnHg : 0u) | (s.twins ? 1u << kOnTwins : 0u) |
         (s.cx_mrt_live && s.cx_mrt_mode == 0 ? 1u << kOnCxMrt0 : 0u);
}

}  // namespace quest_tree1
