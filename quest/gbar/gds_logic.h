// VK_ATTACHMENT_STORE_OP_NONE for a depth / stencil aspect that a right-eye replay provably never writes (stage R
// of the spec: the decision at the scope's close, over the tape the replay plays - no prediction). Pure logic, std
// only.
//
// Exactness (Vulkan semantics): an aspect with loadOp LOAD whose render pass instance contains no write to it keeps
// its memory under STORE_OP_NONE ("not accessed by the store operation as long as no values are written"), the same
// bytes STORE leaves. So the decision needs a PROOF of "no write" over every command of the replay; anything not
// proven is a write (fail closed):
//   * a draw writes depth iff the bound pipeline has depthTestEnable && depthWriteEnable (static state); a
//     pipeline not in the registry, without a VkPipelineDepthStencilStateCreateInfo or with any dynamic state
//     that can change the depth / stencil test, write enable or ops is UNKNOWN = writes both aspects;
//   * a draw writes stencil iff stencilTestEnable and some face has an op != KEEP and a write mask != 0 - the
//     pipeline's static mask, or the live dynamic one when VK_DYNAMIC_STATE_STENCIL_WRITE_MASK (an unknown live
//     mask: -1 = writes). Cull mode is ignored (both faces count). The live mask becomes UNKNOWN when a pipeline
//     whose write mask is static (or an unknown pipeline) is bound: Vulkan does not keep a dynamic value across the
//     bind of a pipeline that has that state static;
//   * vkCmdClearAttachments with the aspect writes it; a query, a subpass step or an unknown tape op = writes both;
//   * the aspect must be attached, loadOp LOAD, storeOp STORE, no resolve; the scope: no flags (suspending /
//     resuming / secondary contents), viewMask 0, not RP2 / O-GM sample / sysmem / sysmem geom / U3.
// NOT built: stage L (left eye, prediction + split) - only if stage R's A/B shows a gain above noise.
#pragma once

#include <cstdint>

#ifndef GBAR_MUTANT  // host tests only (quest/gbar/tests/run_gbar_tests.sh); 0 in every build
#define GBAR_MUTANT 0
#endif

namespace quest_gbar {

inline constexpr uint32_t kVkLoadLoad = 0, kVkLoadClear = 1, kVkLoadDontCare = 2;
inline constexpr uint32_t kVkStoreStore = 0, kVkStoreDontCare = 1, kVkStoreNone = 1000301000;
inline constexpr uint32_t kVkStencilKeep = 0;
inline constexpr uint32_t kVkFaceFront = 0x1u, kVkFaceBack = 0x2u;
inline constexpr uint32_t kVkResolveNone = 0;
// VkDynamicState values. A pipeline's depth / stencil writes are read from its static state; the write mask may
// be dynamic (the live value is tracked); every other dynamic state outside a short list that cannot turn a write
// on (viewport, scissor, line width, depth bias / bounds values, compare mask, reference, blend constants, shading
// rate, cull mode, front face, topology, viewport / scissor with count, vertex stride) makes the class UNKNOWN
// (fail closed: e.g. depth test / write enable, stencil test enable / op, and anything newer).
inline constexpr uint32_t kVkDynStencilWriteMask = 7;
inline constexpr uint32_t kVkDynDepthTestEnable = 1000267006, kVkDynDepthWriteEnable = 1000267007,
                          kVkDynStencilTestEnable = 1000267010, kVkDynStencilOp = 1000267011;
inline constexpr bool GdsDynamicHarmless(uint32_t s) {
  return s <= 6u || s == 8u ||             // VIEWPORT..STENCIL_COMPARE_MASK, STENCIL_REFERENCE
         s == 1000226000u ||               // FRAGMENT_SHADING_RATE_KHR
         (s >= 1000267000u && s <= 1000267005u);  // CULL_MODE, FRONT_FACE, TOPOLOGY, VP / SC WITH_COUNT, STRIDE
}
inline constexpr bool GdsDynamicMakesUnknown(uint32_t s) {
  return s != kVkDynStencilWriteMask && !GdsDynamicHarmless(s);
}

// ---- pipeline class -------------------------------------------------------------------------------------
struct GdsFace {
  uint32_t fail = 0, pass = 0, depth_fail = 0, write_mask = 0;
};
struct GdsState {  // what WCreateGraphicsPipelines reads from one create info
  bool has_ds_state = false;   // pDepthStencilState != null
  bool depth_test = false, depth_write = false, stencil_test = false;
  GdsFace front, back;
  bool dyn_write_mask = false;  // VK_DYNAMIC_STATE_STENCIL_WRITE_MASK
  bool dyn_unknown = false;     // any GdsDynamicMakesUnknown state
};
enum GdsWrite : uint8_t { kGwNever = 0, kGwAlways = 1, kGwLiveMask = 2, kGwUnknown = 3 };
struct GdsClass {
  uint8_t depth = kGwUnknown;    // kGwNever / kGwAlways / kGwUnknown
  uint8_t stencil = kGwUnknown;  // any GdsWrite
  uint8_t faces = 0x3;           // kGwLiveMask: faces with an op != KEEP (bit 0 front, bit 1 back)
  bool known = false;            // false: not in the registry / no state (counted as "nopipe")
  bool dyn_mask = false;         // known && VK_DYNAMIC_STATE_STENCIL_WRITE_MASK: binding it keeps the live mask
};
inline bool GdsFaceOps(const GdsFace& f) {
  return (f.fail != kVkStencilKeep && GBAR_MUTANT != 18) || f.pass != kVkStencilKeep ||
         f.depth_fail != kVkStencilKeep;
}
inline GdsClass GdsClassify(const GdsState& s) {
  GdsClass c;
  if (!s.has_ds_state || (s.dyn_unknown && GBAR_MUTANT != 6)) return c;  // unknown: writes both
  c.known = true;
  c.dyn_mask = s.dyn_write_mask;
  c.depth = ((s.depth_test || GBAR_MUTANT == 5) && s.depth_write) ? kGwAlways : kGwNever;
  const bool fo = GdsFaceOps(s.front), bo = GdsFaceOps(s.back);
  if (!s.stencil_test || (!fo && !bo)) {
    c.stencil = kGwNever;
    c.faces = 0;
  } else if (s.dyn_write_mask) {
    c.stencil = kGwLiveMask;
    c.faces = uint8_t((fo ? 1u : 0u) | (bo ? 2u : 0u));
  } else {
    const bool w = GBAR_MUTANT == 15 ? (fo || bo) : ((fo && s.front.write_mask) || (bo && s.back.write_mask));
    c.stencil = w ? kGwAlways : kGwNever;
    c.faces = uint8_t((fo ? 1u : 0u) | (bo ? 2u : 0u));
  }
  return c;
}
inline bool GdsDrawWritesDepth(const GdsClass& c) { return c.depth != kGwNever; }
// live[0] front, live[1] back: the dynamic write mask (-1: never set = unknown).
inline bool GdsDrawWritesStencil(const GdsClass& c, const int64_t live[2]) {
  switch (c.stencil) {
    case kGwNever: return false;
    case kGwLiveMask:
      for (int f = 0; f < 2; ++f)
        if ((c.faces & (1u << f)) && (live[f] < 0 || live[f] != 0) && GBAR_MUTANT != 7) return true;
      return false;
    default: return true;  // always / unknown
  }
}

// ---- one scope ------------------------------------------------------------------------------------------
enum GdsWhy : uint8_t {
  kGdsOk = 0,
  kGdsLoad,       // loadOp != LOAD (a CLEAR is a write; DONT_CARE leaves undefined content)
  kGdsStore,      // storeOp != STORE (nothing to replace)
  kGdsResolve,    // resolveMode != NONE
  kGdsFlags,      // VkRenderingInfo flags != 0
  kGdsMultiview,  // viewMask != 0
  kGdsMode,       // RP2 / O-GM sample / sysmem / sysmem geom / U3 replay
  kGdsQuery,      // a query in the tape
  kGdsOp,         // a subpass step or an op the walker does not know
  kGdsNoPipe,     // a draw with an unknown pipeline (or none bound)
  kGdsClearAtt,   // vkCmdClearAttachments with the aspect
  kGdsWrite,      // a draw of a known pipeline writes the aspect
  kGdsWhyCount
};
inline constexpr const char* kGdsWhyNames[kGdsWhyCount] = {"ok",    "load",  "store",  "resolve",
                                                           "flags", "mv",    "mode",   "query",
                                                           "op",    "nopipe", "clearatt", "write"};
struct GdsAspectIn {
  bool attached = false;
  uint32_t load = kVkLoadLoad, store = kVkStoreStore, resolve_mode = kVkResolveNone;
};
struct GdsScopeIn {
  GdsAspectIn depth, stencil;
  uint32_t flags = 0, view_mask = 0;
  bool special = false;  // RP2 / go / sysmem / geom / U3
};
// Walks one scope's commands in order. Begin with the scope's inputs and the start state (the pipeline bound
// when the scope began - its class - and the live write masks), then one call per taped command.
struct GdsTracker {
  GdsWhy why[2] = {kGdsOk, kGdsOk};  // [0] depth, [1] stencil: the first reason (kGdsOk: still eligible)
  bool attached[2] = {false, false};
  GdsClass pipe{};
  int64_t mask[2] = {-1, -1};
  void Begin(const GdsScopeIn& in, const GdsClass& start_pipe, const int64_t start_mask[2]) {
    const GdsAspectIn* a[2] = {&in.depth, &in.stencil};
    for (int i = 0; i < 2; ++i) {
      attached[i] = a[i]->attached;
      why[i] = kGdsOk;
      if (!attached[i]) continue;
      if (in.special) why[i] = kGdsMode;
      else if (in.flags) why[i] = kGdsFlags;
      else if (in.view_mask) why[i] = kGdsMultiview;
      else if (a[i]->load != kVkLoadLoad && GBAR_MUTANT != 9) why[i] = kGdsLoad;
      else if (a[i]->store != kVkStoreStore) why[i] = kGdsStore;
      else if (a[i]->resolve_mode != kVkResolveNone) why[i] = kGdsResolve;
    }
    pipe = start_pipe;
    mask[0] = start_mask[0];
    mask[1] = start_mask[1];
    if (!start_pipe.known || !start_pipe.dyn_mask) mask[0] = mask[1] = -1;  // (no proof of the order: unknown)
  }
  // True while some aspect is still eligible (the walker may stop when false).
  bool Open() const { return (attached[0] && why[0] == kGdsOk) || (attached[1] && why[1] == kGdsOk); }
  void Mark(int i, GdsWhy w) {
    if (attached[i] && why[i] == kGdsOk) why[i] = w;
  }
  // A pipeline whose write mask is static (or unknown) leaves the dynamic value undefined for a later dynamic
  // pipeline: the live mask becomes unknown (= writes) until the tape sets it again.
  void Pipeline(const GdsClass& c) {
    pipe = c;
    if ((!c.known || !c.dyn_mask) && GBAR_MUTANT != 22) mask[0] = mask[1] = -1;
  }
  void StencilWrite(uint32_t faces, uint32_t value) {
    const int f = GBAR_MUTANT == 19 ? 1 : 0;  // (mutant: FRONT / BACK swapped)
    if (faces & kVkFaceFront) mask[f] = int64_t(value);
    if (faces & kVkFaceBack) mask[1 - f] = int64_t(value);
  }
  void Draw() {
    if (!pipe.known && GBAR_MUTANT != 10) {
      Mark(0, kGdsNoPipe);
      Mark(1, kGdsNoPipe);
      return;
    }
    const bool d = GdsDrawWritesDepth(pipe);
    if (d) Mark(0, kGdsWrite);
    if ((!d || GBAR_MUTANT != 21) && GdsDrawWritesStencil(pipe, mask)) Mark(1, kGdsWrite);
    if (GBAR_MUTANT == 20) mask[0] = mask[1] = 0;  // (mutant: a draw forgets the live mask)
  }
  void ClearAttachment(uint32_t aspect_mask) {
    if ((aspect_mask & 0x2u) && GBAR_MUTANT != 8) Mark(0, kGdsClearAtt);
    if (aspect_mask & 0x4u) Mark(1, kGdsClearAtt);
  }
  void Unknown(GdsWhy w) {  // a query / subpass step / unknown op
    Mark(0, w);
    Mark(1, w);
  }
  // The decision: NONE for aspect i.
  bool TakeNone(int i) const { return attached[i] && why[i] == kGdsOk; }
};

// gta4_quest_ds_store_none as the layer runs it (the cvar's range is 0..1): 0 today, 1 stage R.
inline constexpr uint32_t GdsEffectiveMode(uint32_t cvar) { return cvar ? 1u : 0u; }
// The one decision of the stereo layer (stereo_tape.cpp GdsRight): storeOp NONE only with the mode on (low byte of
// the layer's bits) AND the aspect proven unwritten; the census bit (0x100) alone never edits the job.
inline constexpr bool GdsApply(uint32_t bits, bool take) {
  return ((bits & 0xFFu) != 0 || (GBAR_MUTANT == 29 && (bits & 0x100u))) && take;
}

// Census counters (cumulative).
enum GdsCount : uint32_t {
  kGdsScopes = 0,     // right-eye replays walked
  kGdsScopesDs,       // ... with a depth or stencil attachment
  kGdsEligD,          // depth aspects proven unwritten (eligible)
  kGdsEligS,
  kGdsTakenD,         // depth storeOp set to NONE (mode 1)
  kGdsTakenS,
  kGdsWalkOps,        // tape commands walked (recorder CPU proxy)
  kGdsWhyD,           // + GdsWhy: first reason per attached depth aspect
  kGdsWhyS = kGdsWhyD + uint32_t(kGdsWhyCount),
  kGdsCountN = kGdsWhyS + uint32_t(kGdsWhyCount)
};
static_assert(kGdsWhyD == 7 && kGdsWhyS == kGdsWhyD + uint32_t(kGdsWhyCount) &&
              kGdsCountN == kGdsWhyS + uint32_t(kGdsWhyCount));

}  // namespace quest_gbar
