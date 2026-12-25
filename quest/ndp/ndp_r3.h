// Track C C-0 step 3 slice R3 (as built): the Lite planners on NdCmdLite. Each planner SCAN R3 becomes a CORE templated
// on the frame access `fa`, copied textually from its old loop (old bodies untouched, beside them: Part B), and two
// accesses:
//   CmdFrame  the old path: every accessor is the very expression the old loop read off the command (production:
//             Gta4NativeGraphicsSystem::NdpR3CmdFrame, quest/ndp/ndp_r3_cmd.inc; host: the harness's model);
//   LiteFrame (NdpLiteFrame below) the planner record: every fact NdCmdLite holds is read from the frame's records
//             (an NdLiteView, kCmd and -- from C-1 on -- kDraw items alike); a fact NdCmdLite does not hold is asked of
//             the frame's CmdFrame at that item ("Cmd on the match": only at kCmd items in C-1, the harness counts a
//             question at a kDraw item as cmd_on_draw, a must-zero).
// core<CmdFrame> is body-equal to the old loop: quest/ndp/tests/r3_core_check.py applies each core's substitution list
// to the old region (whitespace-normalized) and requires the core's region, and pins every CmdFrame accessor body.
// core<LiteFrame> = core<CmdFrame> is the host oracle (quest/ndp/tests/ndp_items_tests.cpp TestR3 on H9's corpus:
// old-vs-old on every lite-on frame; new-vs-old on mixed frames whose shadow entries are kDraw items read from their
// PERSISTED record-made NdCmdLite -- ShadowLiteStore below; negative controls: slice 2's kind 8, RT0 write mask ^ 0xF,
// and a texture generation + 1 on one record).
//
// EXACTNESS of LiteFrame against CmdFrame, per accessor (NdLiteFactsOf, nd_cmd_lite_fill.inc, is the record's
// builder): type tests read the raw type (NdCmdLite::type, never the kind: a G carrier record has kind kDraw);
// the pipeline-state facts of draws / clears (and the resolve's bound depth) are the record's; every other kind asks
// its CmdFrame. Premises ("Exactness"): P0 a texture generation is never 0 (next_texture_generation_ starts at 1, a
// resolve without destination records 0); P1 a generation names one texture object and packed_depth_source is fixed at
// its creation (packed_alias_generations_ inserts a generation only when packed_depth_source: so is_alias(gen) implies
// the packed source -- N2 MAT's reader test); P2 a hash compared for equality is never 0 (the record holds 0 for "no
// pixel / vertex shader"); P3 an accepted lite frame names every command of the walk in order (NdLitePlanBegin), so no
// element of the list is null.
//
// std-only, namespace quest_r3 (NOT quest_ndp: in the renderer this header is included inside namespace
// rex::graphics::gta4_native, where a nested quest_ndp would hide ::quest_ndp from every later `quest_ndp::` name; its
// ShadowFrame is named ::quest_ndp::ShadowFrame). Included after quest/deferred/nd_cmd_lite.h, nd_taa_logic.h and
// ndp_items.h: by the host tests (global scope) and by quest/ndp/ndp_items_shadow.inc inside namespace
// rex::graphics::gta4_native (all three are #pragma once and already in the TU there). Nothing of the cores is called
// by the renderer before the swap (R9, the post-C-0 PGO re-take): until then their production instances are compiled
// (NdpR3CmdFrame::Instantiate, never called) and emit no code. ShadowLitePersist is the one function the renderer runs
// (check frames of the shadow table only, persistence); the command-sequence dump (R3Seq*) runs only on request (the
// file ndp_r3_seq_request) on shadow check frames.
//
// INCLUDES: inside the renderer's namespace (NDP_R3_IN_NAMESPACE, defined by ndp_items_shadow.inc) this header includes
// NOTHING: a std or project header first included here would be declared inside rex::graphics::gta4_native. Everything
// it names is already in that TU (graphics_system.cpp includes the std headers and nd_cmd_lite.h / nd_taa_logic.h /
// ndp_items.h before it); a missing one is a compile error at its first use, never a silent nested declaration.
// Everywhere else (the host tests) it includes what it uses.
#pragma once

#ifndef NDP_R3_IN_NAMESPACE
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "../deferred/nd_cmd_lite.h"
#include "../deferred/nd_taa_logic.h"
#include "ndp_items.h"
#endif

namespace quest_r3 {

inline constexpr uint32_t kNdpRtCount = 4;  // render targets per draw (= kRenderTargetCount; NdCmdLite keys 1..4)

// A surface identity as the planners compare it (SurfaceDescriptor's handle / address; NdLiteKey's).
struct NdpSurf {
  uint32_t handle = 0, address = 0;
};

// The raw CommandType codes LiteFrame tests (the glue fills them from CommandType, the harness from its own codes).
struct NdpLiteTypes {
  uint32_t dp = 0, dpup = 0, dip = 0, clear = 0, resolve = 0, handoff = 0;
  uint32_t tex_stages = 32;  // NativeCommand::textures.size() (kTextureStageCount)
  uint32_t marker = 0, carrier = 0;  // kRenderPhaseMarker, kQuestNdpCarrierCommand (63)
};

// The CommandType codes a `switch` of a core names (K24): CommandType's own values (static_assert in
// ndp_r3_cmd.inc); LiteFrame maps its raw codes onto them, every other code to kOther.
enum class NdpType : uint32_t {
  kDrawPrimitive = 14,
  kDrawPrimitiveUp = 15,
  kDrawIndexedPrimitive = 16,
  kResolve = 17,
  kClear = 19,
  kRenderPhaseMarker = 20,
  kDepthSurfaceHandoff = 26,
  kOther = 0xFFFFFFFFu,
};

// NdR3SameSurface (nd_r3_plan.inc) over the identity it reads (r3_core_check: the bodies are equal).
inline bool NdpSame(const NdpSurf& a, const NdpSurf& b) {
  return a.handle && b.handle && (a.handle == b.handle || (a.address && a.address == b.address));
}
// NdR3PlanPrepare's reason codes (= kNdR3PlanOk .. kNdR3PlanBetween: static_assert in ndp_r3_cmd.inc).
enum : uint32_t { kNdpR3PlanOk = 0, kNdpR3PlanNoPs41, kNdpR3PlanNoDs, kNdpR3PlanState, kNdpR3PlanNoP4,
                  kNdpR3PlanBetween };

// ---- LiteFrame: the planner record of every item, the CmdFrame `Cmd` for facts the record does not hold ----------
template <class Cmd>
struct NdpLiteFrame {
  const NdLiteView* v = nullptr;
  NdpLiteTypes t{};
  const Cmd* cmd = nullptr;  // Cmd on the match (kCmd items only from C-1 on)

  size_t size() const { return v->size(); }
  const NdCmdLite& R(size_t i) const { return v->Rec(i); }
  uint32_t T(size_t i) const { return R(i).type; }
  bool Present(size_t) const { return true; }  // (P3)
  bool IsDraw(size_t i) const { return T(i) == t.dp || T(i) == t.dpup || T(i) == t.dip; }
  bool IsClear(size_t i) const { return T(i) == t.clear; }
  bool IsResolve(size_t i) const { return T(i) == t.resolve; }
  bool IsHandoff(size_t i) const { return T(i) == t.handoff; }
  bool DrawOrClear(size_t i) const { return IsDraw(i) || IsClear(i); }
  // pipeline_state != null: the record's bit for draws / clears, and for resolves with their bytes (NdLiteFactsOf
  // sets it there only: a resolve without its ResolveCommand bytes asks the command)
  bool HasPs(size_t i) const {
    if (DrawOrClear(i)) return (R(i).bits & kNdLiteHasPs) != 0;
    if (IsResolve(i) && (R(i).bits & kNdLiteBytesOk)) return (R(i).bits & kNdLiteHasPs) != 0;
    return cmd->HasPs(i);
  }
  // pipeline_state && pixel_shader_resource && its hash == h (P2: h != 0; the record holds 0 without a pixel shader)
  bool PsIs(size_t i, uint64_t h) const {
    if (DrawOrClear(i)) return (R(i).bits & kNdLiteHasPs) && R(i).a == h;
    return cmd->PsIs(i, h);
  }
  // NdIsFinalCompositeDraw (a draw, a pixel shader, one of the composite hashes: none is 0)
  bool IsFinalCompositeDraw(size_t i) const {
    return IsDraw(i) && (R(i).bits & kNdLiteHasPs) && NdTaaCompositePs(R(i).a);
  }
  bool IsD1Ps41(size_t i) const { return IsDraw(i) && (R(i).bits & kNdLiteHasPs) && R(i).a == kNdGmPs41; }
  // R4's is_ps41 (ps41 and vs20; the bit is the draw branch's, a carrier record copies it: hence the type test)
  bool IsPs41Vs20(size_t i) const { return IsDraw(i) && (R(i).bits & kNdLitePs41Vs20) != 0; }
  NdpSurf Key(uint16_t k) const {
    if (!k) return {};
    const NdLiteKey& x = v->Key(k);
    return {x.handle, x.address};
  }
  // pipeline_state->depth_stencil / render_targets[k] (asked only with HasPs; a resolve records its bound depth only)
  NdpSurf Depth(size_t i) const {
    if (DrawOrClear(i)) return Key(R(i).key[0]);
    if (IsResolve(i) && (R(i).bits & kNdLiteBytesOk)) return Key(R(i).key[1]);
    return cmd->Depth(i);
  }
  NdpSurf Rt(size_t i, uint32_t k) const {
    if (DrawOrClear(i)) return Key(R(i).key[1 + k]);
    return cmd->Rt(i, k);
  }
  // textures: the record holds the used stages with a texture of draws (NdLiteFactsOf: draws only)
  uint32_t TexStages(size_t i) const { return IsDraw(i) ? t.tex_stages : cmd->TexStages(i); }
  uint32_t UsedMask(size_t i) const { return IsDraw(i) ? R(i).tex_mask : cmd->UsedMask(i); }
  bool TexUsed(size_t i, uint32_t st) const {
    return IsDraw(i) ? (R(i).tex_mask >> st & 1u) != 0 : cmd->TexUsed(i, st);
  }
  uint64_t TexGen(size_t i, uint32_t st) const {
    if (!IsDraw(i)) return cmd->TexGen(i, st);
    const NdCmdLite& r = R(i);
    return v->Gen(r.tex_off + uint32_t(std::popcount(r.tex_mask & ((1u << st) - 1u))));
  }
  // a used stage whose texture is a live packed-alias generation (P1)
  template <class IsAlias>
  bool AliasAt(size_t i, uint32_t st, const IsAlias& is_alias) const {
    if (!IsDraw(i)) return cmd->AliasAt(i, st, is_alias);
    return TexUsed(i, st) && is_alias(TexGen(i, st));
  }
  // resolves (asked only of resolves): the bytes hold a ResolveCommand; its source; its normalized flags; the
  // destination (P0)
  bool ResolveBytesOk(size_t i) const { return (R(i).bits & kNdLiteBytesOk) != 0; }
  NdpSurf ResolveSrc(size_t i) const { return Key(R(i).key[0]); }
  uint32_t ResolveNormFlags(size_t i) const { return R(i).b0; }
  bool HasResolveDest(size_t i) const { return R(i).a != 0; }
  uint64_t ResolveDestGen(size_t i) const { return R(i).a; }
  // the record's fog / gmem / nfg facts (what NfgLiteAccess::at(i).gm reads)
  NdGmCmd Gm(size_t i) const { return NdLiteUnpackGm(*v, i); }
  // ---- R3's second batch (K12-K24)
  uint32_t Type(size_t i) const { return T(i); }  // the raw type
  NdpType TypeCode(size_t i) const {
    const uint32_t x = T(i);
    return x == t.dp        ? NdpType::kDrawPrimitive
           : x == t.dpup    ? NdpType::kDrawPrimitiveUp
           : x == t.dip     ? NdpType::kDrawIndexedPrimitive
           : x == t.resolve ? NdpType::kResolve
           : x == t.clear   ? NdpType::kClear
           : x == t.marker  ? NdpType::kRenderPhaseMarker
           : x == t.handoff ? NdpType::kDepthSurfaceHandoff
                            : NdpType::kOther;
  }
  bool IsMarker(size_t i) const { return T(i) == t.marker; }
  bool IsCarrier(size_t i) const { return T(i) == t.carrier; }
  // the pixel shader's hash, 0 without one (P2); the record holds it for draws / clears
  uint64_t PsHash(size_t i) const {
    if (DrawOrClear(i)) return (R(i).bits & kNdLiteHasPs) ? R(i).a : 0u;
    return cmd->PsHash(i);
  }
  // GetRenderingTargetUsage(c).depth_stencil_aspects != 0: the record's when it took the usage (draws with a pipeline
  // state; clears with their ClearCommand bytes)
  bool DsUsed(size_t i) const {
    if (DrawOrClear(i) && (R(i).bits & kNdLiteUsage)) return (R(i).used & 0x10u) != 0;
    return cmd->DsUsed(i);
  }
  // NdR3D1aNoDepthStencilEffect of the fixed state: the record's bit for draws with a pipeline state
  bool NoDsEffect(size_t i) const {
    if (IsDraw(i) && (R(i).bits & kNdLiteHasPs)) return (R(i).bits & kNdLiteDsEffect) == 0;
    return cmd->NoDsEffect(i);
  }
  // a used stage whose texture has a packed depth source (P4: is_packed = the frame's packed generations, with P1)
  template <class IsPacked>
  bool PackedAt(size_t i, uint32_t st, const IsPacked& is_packed) const {
    if (!IsDraw(i)) return cmd->PackedAt(i, st, is_packed);
    return TexUsed(i, st) && is_packed(TexGen(i, st));
  }
  // textures[st] != null at a USED stage (K25; asked only at a stage of UsedMask: the record's tex_mask is "used and
  // non-null", NdLiteFactsOf)
  bool TexAt(size_t i, uint32_t st) const { return IsDraw(i) ? (R(i).tex_mask >> st & 1u) != 0 : cmd->TexAt(i, st); }
  uint32_t ResolveRawFlags(size_t i) const { return R(i).w; }  // (asked only of resolves with their bytes)
  // handoffs (asked only of handoffs): the bytes hold a DepthSurfaceHandoffCommand; its destination
  bool HandoffBytesOk(size_t i) const { return (R(i).bits & kNdLiteBytesOk) != 0; }
  NdpSurf HandoffDest(size_t i) const { return Key(R(i).key[0]); }
  // NdGmBuildOne of the item (P5): the record unpacked; a carrier (a G carrier's record is its opener's) asks the
  // command
  template <class Out>
  void GmBuild(size_t i, Out& out) const {
    if (IsCarrier(i)) {
      cmd->GmBuild(i, out);
      return;
    }
    NdGmCmd& o = out;
    o = NdLiteUnpackGm(*v, i);
  }
  // not in NdCmdLite: Cmd on the match
  bool CarrierG(size_t i) const { return cmd->CarrierG(i); }
  uint32_t CarrierCount(size_t i) const { return cmd->CarrierCount(i); }
  bool TemporalComposite(size_t i) const { return cmd->TemporalComposite(i); }
  bool StencilOn(size_t i) const { return cmd->StencilOn(i); }
  uint64_t StencilKey(size_t i) const { return cmd->StencilKey(i); }
};

// =====================================================================================================================
// The cores. Each region between `// [r3 core NAME]` and `// [r3 end NAME]` is the old loop of its planner after the
// substitutions of r3_core_check.py (the old file and lines are named on the marker line's comment).
// =====================================================================================================================

// K1 nd_r3_plan.inc 333-341 NdR3PlanPrepare: the first ps41 draw when the lite view is not open (the fallback scan)
template <class F>
inline size_t NdpR3FirstPs41(const F& fa, bool lite_open, uint64_t ps41) {
  size_t j = SIZE_MAX;
  // [r3 core K1]
  for (size_t i = 0; !lite_open && i < fa.size(); ++i) {
    if (fa.IsDraw(i) &&
        fa.PsIs(i, ps41)) {
      j = i;
      break;
    }
  }
  // [r3 end K1]
  return j;
}

// K2 nd_taa.inc 948-953 NdFinalCompositeIndex: the last composite draw, SIZE_MAX if none or temporal
template <class F>
inline size_t NdpR3FinalComposite(const F& fa) {
  // [r3 core K2]
  for (size_t i = fa.size(); i-- > 0;) {
    if (!fa.IsFinalCompositeDraw(i)) continue;
    return fa.TemporalComposite(i) ? SIZE_MAX : i;
  }
  return SIZE_MAX;
  // [r3 end K2]
}

// K3 n1_cvars.inc 1149-1154 N1F2CensusPlan: the same over the first n of the passed list
template <class F>
inline size_t NdpR3N1F2CensusComposite(const F& fa, size_t n) {
  size_t comp = SIZE_MAX;
  // [r3 core K3]
  for (size_t i = n; i-- > 0;) {
    if (fa.Present(i) && fa.IsFinalCompositeDraw(i)) {
      comp = fa.TemporalComposite(i) ? SIZE_MAX : i;
      break;
    }
  }
  // [r3 end K3]
  return comp;
}

// K4 nd_sh_tail.inc 878-887 NdShtAtSb: R1, the next resolve of c14 within 8 commands, no draw or clear in between
template <class F, class Surf, class Frame>
inline void NdpR3ShtR1Peek(const F& fa, size_t index, const Surf& c14, Frame& f) {
  // [r3 core K4]
  for (size_t j = index + 1; j < fa.size() && j < index + 9; ++j) {
    if (fa.IsResolve(j) && fa.ResolveBytesOk(j)) {
      if (c14.handle && fa.ResolveSrc(j).handle == c14.handle) f.r1_peek = j;  // (the same handle = the same image)
      break;
    }
    if (fa.IsDraw(j) || fa.IsClear(j)) break;
  }
  // [r3 end K4]
}

// K5 nd_cmd_lite_fill.inc 332-338 NdLiteCheck: the hint lists (resolves, handoffs, D1's ps41, R4's ps41 / vs20)
template <class F>
inline void NdpR3LiteHints(const F& fa, size_t n, std::vector<uint32_t>& res, std::vector<uint32_t>& hof,
                           uint32_t& p41, uint32_t& p41v) {
  // [r3 core K5]
  for (size_t i = 0; i < n; ++i) {
    if (fa.IsResolve(i)) res.push_back(uint32_t(i));
    if (fa.IsHandoff(i)) hof.push_back(uint32_t(i));
    if (p41 == kNdLiteNone32 && fa.IsD1Ps41(i)) p41 = uint32_t(i);
    if (p41v == kNdLiteNone32 && fa.IsPs41Vs20(i)) p41v = uint32_t(i);
  }
  // [r3 end K5]
}

// K6 n2_cvars.inc 527-547 N2MatPlan: the MAT readers (every draw binding a live packed-alias generation at a used
// stage): {index, stage mask, alias} in order, and the frame's alias census (f.aliases 0 / 1 / 2, first_alias). The
// per-reader work after `if (!mask) continue;` (shader memo, sampler, reader_cmds) stays on the command: R4 / R5.
struct NdpR3MatReader {
  size_t i = 0;
  uint32_t mask = 0;
  uint64_t alias = 0;
};
template <class F, class IsAlias, class Frame>
inline void NdpR3N2MatReaders(const F& fa, size_t n, const IsAlias& is_alias, Frame& f, uint64_t& first_alias,
                              std::vector<NdpR3MatReader>& out) {
  // [r3 core K6]
  for (size_t i = 0; i < n; ++i) {
    if (!fa.IsDraw(i))
      continue;
    uint32_t mask = 0;
    uint64_t alias = 0;
    for (uint32_t m = fa.UsedMask(i); m; m &= m - 1u) {
      const uint32_t st = uint32_t(std::countr_zero(m));
      if (st >= fa.TexStages(i)) break;
      if (!fa.AliasAt(i, st, is_alias)) continue;
      mask |= 1u << st;
      alias = fa.TexGen(i, st);
      if (!f.aliases) {
        first_alias = alias;
        f.aliases = 1;
      } else if (alias != first_alias) {
        f.aliases = 2;
      }
    }
    // [r3 end K6]
    if (!mask) continue;
    out.push_back({i, mask, alias});
  }
}

// K7 n1_f2.inc 227-244 N1F2WalkPlan: T1 = the producer (the last resolve before T4 into its generation) of a texture
// T4 (item comp) samples, when it resolves rt0; exactly one such stage
template <class F>
inline void NdpR3N1F2Producer(const F& fa, size_t comp, const NdpSurf& rt0, size_t& t1i, uint32_t& stage,
                              uint32_t& candidates) {
  // [r3 core K7]
  for (uint32_t st = 0; st < fa.TexStages(comp); ++st) {
    if (!fa.TexUsed(comp, st)) continue;
    const uint64_t gen = fa.TexGen(comp, st);
    for (size_t i = comp; i-- > 0;) {
      if (!fa.IsResolve(i) || !fa.HasResolveDest(i) || fa.ResolveDestGen(i) != gen ||
          !fa.ResolveBytesOk(i))
        continue;
      if (rt0.handle && fa.ResolveSrc(i).handle == rt0.handle) {
        ++candidates;
        t1i = i;
        stage = st;
      }
      break;  // (the producer: the last resolve into the generation before T4)
    }
  }
  // [r3 end K7]
}

// K8 n1_f2.inc 299-310 N1F2WalkPlan: prev823 -- draws sampling 823's generation before the first resolve into it
template <class F, class In>
inline void NdpR3N1F2Prev823(const F& fa, size_t t1i, uint64_t gen, In& in) {
  // [r3 core K8]
  for (size_t i = 0; i < t1i; ++i) {
    if (fa.IsResolve(i)) {
      if (fa.HasResolveDest(i) && fa.ResolveDestGen(i) == gen) break;
      continue;
    }
    for (uint32_t st = 0; st < fa.TexStages(i); ++st)
      if (fa.TexUsed(i, st) && fa.TexGen(i, st) == gen) {
        ++in.prev823;
        break;
      }
  }
  // [r3 end K8]
}

// K9 n1_f2.inc 315-341 N1F2WalkPlan: lazy823 (after T1, other than T4, resolving into or sampling 823) and write813
// (before T4, writing 813 = rt0 by a clearing resolve or as a target)
template <class F, class In>
inline void NdpR3N1F2Lazy(const F& fa, size_t n, size_t comp, size_t t1i, uint64_t gen, const NdpSurf& rt0, In& in) {
  // [r3 core K9a]
  const auto same813 = [&](const NdpSurf& d) {
    return d.handle && (d.handle == rt0.handle || (rt0.address && d.address == rt0.address));
  };
  // [r3 end K9a]
  // [r3 core K9b]
  for (size_t i = t1i + 1; i < n; ++i) {
    if (i == comp) continue;
    if (fa.IsResolve(i)) {
      if (fa.HasResolveDest(i) && fa.ResolveDestGen(i) == gen) ++in.lazy823;
      if (i < comp && fa.ResolveBytesOk(i)) {
        const uint32_t fo = fa.ResolveNormFlags(i);
        if ((fo & 0x300u) && same813(fa.ResolveSrc(i))) ++in.write813;
      }
      continue;
    }
    for (uint32_t st = 0; st < fa.TexStages(i); ++st)
      if (fa.TexUsed(i, st) && fa.TexGen(i, st) == gen) {
        ++in.lazy823;
        break;
      }
    if (i < comp && fa.HasPs(i)) {
      bool w813 = same813(fa.Depth(i));
      for (uint32_t k = 0; k < kNdpRtCount; ++k) w813 |= same813(fa.Rt(i, k));
      if (w813) ++in.write813;
    }
  }
  // [r3 end K9b]
}

// K10 n1_cvars.inc 774-779 / 781-797 N1TailPlan: one command of TAIL's scan (N1TailScan's callback): resolve_813,
// mrt_813, presenter
template <class F, class TailCmd>
inline void NdpR3N1TailCmd(const F& fa, size_t i, uint32_t h813, TailCmd& tc) {
  // [r3 core K10a]
  const auto mrt813 = [&](size_t i) {
    if (!fa.HasPs(i)) return false;
    for (uint32_t k = 1; k < kNdpRtCount; ++k)
      if (fa.Rt(i, k).handle == h813) return true;
    return fa.Depth(i).handle == h813;
  };
  // [r3 end K10a]
  // [r3 core K10b]
  if (fa.IsResolve(i) && fa.ResolveBytesOk(i)) {
    tc.resolve_813 = fa.ResolveSrc(i).handle == h813;
  } else if (fa.IsDraw(i) || fa.IsClear(i)) {
    tc.mrt_813 = mrt813(i);
    if (!fa.IsClear(i) && fa.HasPs(i)) {
      bool bound = fa.Depth(i).handle != 0;
      for (uint32_t k = 0; k < kNdpRtCount; ++k) bound |= fa.Rt(i, k).handle != 0;
      tc.presenter = !bound;
    }
  }
  // [r3 end K10b]
}

// K11 nfg_census.inc 56-81 NfgCensusPlan: the fixed-state census (Light / Forward stencil keys: Cmd on the match, never
// a G / atlas item) and the G-phase alpha writers of RT0 / RT2 (the records: NfgLiteAccess's gm). `tally(k, key, cap)`
// is NfgTally into w.stencil (0) / w.rt0a_ps (1) / w.rt2a_ps (2).
struct NdpR3NfgPhases {
  uint8_t light = 0, forward = 0, gbuffer = 0, gbpost = 0;
};
template <class F, class Tally>
inline void NdpR3NfgCensus(const F& fa, size_t n, const std::vector<uint8_t>& phase, const NdpR3NfgPhases& phc,
                           bool lite_open, const NdGmKey& rt0, const NdGmKey& rt2, Tally&& tally) {
  // [r3 core K11]
  for (size_t i = 0; i < n; ++i) {
    const uint8_t ph = phase[i];
    if (!fa.Present(i)) continue;
    const bool draw = fa.IsDraw(i);
    if (!draw) continue;
    if (ph == phc.light || ph == phc.forward) {
      if (fa.StencilOn(i)) {
        const uint64_t key = uint64_t(ph == phc.forward ? 1u : 0u) << 40 | fa.StencilKey(i);
        tally(0, key, 8);
      }
    }
    if ((ph == phc.gbuffer || ph == phc.gbpost) && lite_open) {
      const NdGmCmd g = fa.Gm(i);
      for (uint32_t k = 0; k < 4; ++k) {
        if (!(g.color_used >> k & 1u) || !(g.write_mask >> (k * 4 + 3) & 1u)) continue;
        if (g.color[k].Same(rt0)) tally(1, g.ps, 6);
        if (g.color[k].Same(rt2)) tally(2, g.ps, 6);
      }
    }
  }
  // [r3 end K11]
}

// ---- the second batch: the rest R3's list outside quest/n5 ----------------------------------------------

// K12 nd_r3_plan.inc 342-397 NdR3PlanPrepare: from D1's ps41 (item j) back to the resolve clearing its depth (P4)
// within 64 commands, no other use of the depth in between. `reason` the plan outcome, `p4` the resolve, `ps41_ok`
// the plan holds; `ownable(k)` is the caller's p4_ownable at the resolve (its source rectangle, two cvars: Cmd on the
// match, a resolve).
template <class F, class Ownable>
inline void NdpR3PlanP4(const F& fa, size_t j, uint32_t& reason, size_t& p4, bool& ps41_ok, Ownable&& ownable) {
  // [r3 core K12]
  if (j != SIZE_MAX) {
    const NdpSurf g = fa.Depth(j);
    reason = kNdpR3PlanNoDs;
    if (g.handle && fa.DsUsed(j)) {
      reason = kNdpR3PlanState;
      if (fa.NoDsEffect(j)) {
        reason = kNdpR3PlanNoP4;
        for (size_t k = j; k-- > 0 && j - k <= 64;) {
          if (fa.IsResolve(k)) {
            if (!fa.ResolveBytesOk(k)) continue;
            if ((fa.ResolveRawFlags(k) & (1u << 9)) && fa.HasPs(k) && NdpSame(fa.Depth(k), g)) {
              p4 = k;
              reason = kNdpR3PlanOk;
              ownable(k);
              break;
            }
            if (NdpSame(fa.ResolveSrc(k), g)) {
              reason = kNdpR3PlanBetween;
              break;
            }
            continue;
          }
          if (fa.IsHandoff(k) && fa.HandoffBytesOk(k)) {
            if (NdpSame(fa.HandoffDest(k), g)) {
              reason = kNdpR3PlanBetween;
              break;
            }
            continue;
          }
          if ((fa.IsDraw(k) || fa.IsClear(k)) && fa.HasPs(k) && NdpSame(fa.Depth(k), g) && fa.DsUsed(k)) {
            reason = kNdpR3PlanBetween;
            break;
          }
        }
      }
    }
    if (reason == kNdpR3PlanOk) ps41_ok = true;
  }
  // [r3 end K12]
}

// K13 nd_d5.inc 495-519 NdD5PlanFrame: the D5 readers (every draw with a pipeline state binding a packed-depth alias
// at a used stage) and the frame's resolves {index, destination generation}; the alias census (alias_count 0 / 1 / 2,
// first_alias). The per-reader work after `if (!mask) continue;` (shader proof, pipelines, sampler) stays on the
// command: R4 / R5. `is_packed(gen)`: the frame's packed-alias generations (P4).
template <class F, class IsPacked, class Res>
inline void NdpR3D5Readers(const F& fa, size_t n, const IsPacked& is_packed, Res& resolves, uint64_t& first_alias,
                           uint32_t& alias_count, std::vector<NdpR3MatReader>& out) {
  // [r3 core K13]
  for (size_t i = 0; i < n; ++i) {
    if (fa.IsResolve(i)) {
      if (fa.HasResolveDest(i)) resolves.emplace_back(i, fa.ResolveDestGen(i));
      continue;
    }
    const bool draw = fa.IsDraw(i);
    if (!draw || !fa.HasPs(i)) continue;
    uint32_t mask = 0;
    uint64_t alias = 0;
    for (uint32_t m = fa.UsedMask(i); m; m &= m - 1) {
      const uint32_t st = uint32_t(std::countr_zero(m));
      if (st >= fa.TexStages(i)) break;
      if (!fa.PackedAt(i, st, is_packed)) continue;
      mask |= 1u << st;
      alias = fa.TexGen(i, st);
      if (!alias_count) {
        first_alias = alias;
        alias_count = 1;
      } else if (alias != first_alias) {
        alias_count = 2;
      }
    }
    if (!mask) continue;
    // [r3 end K13]
    out.push_back({i, mask, alias});
  }
}

// K14 nd_r3_chain.inc 1112-1118 NdR3ChainPlanFrame: D3's handoff scan, the handoffs to rebuild (over the records'
// handoff list when the lite view is open). `at(i)` is the chain access (NdR3ChainAccess::at: its own Lite path,
// NdLiteAtR3); the loop body after the selection (refusals, the plan) stays the chain's.
template <class F, class At>
inline void NdpR3ChainHandoffs(const F& fa, const std::vector<uint32_t>* lite_handoffs, const At& at,
                               std::vector<size_t>& out) {
  // [r3 core K14]
  const size_t handoff_scan = lite_handoffs ? lite_handoffs->size() : fa.size();
  for (size_t hi = 0; hi < handoff_scan; ++hi) {
    const size_t i = lite_handoffs ? size_t((*lite_handoffs)[hi]) : hi;
    if (!fa.IsHandoff(i)) continue;
    const auto h = at(i);
    if (!h.rebuild) continue;
    // [r3 end K14]
    out.push_back(i);
  }
}

// K15 nd_r3_chain.inc 1094-1106 NdR3ChainPlanFrame: D3's window description (the log): the window as item indices
// and, per item, `put(k, type, ps hash, chain record)` -- the caller formats the text (CommandTypeName, fmt).
template <class F, class At, class Put>
inline void NdpR3ChainDescribe(const F& fa, size_t first, size_t last, const At& at, std::vector<size_t>& window,
                               Put&& put) {
  // [r3 core K15]
  for (size_t k = first; k < last && k < fa.size(); ++k) {
    const auto pc = at(k);
    window.push_back(k);
    const uint64_t ps = fa.PsHash(k);
    put(k, fa.Type(k), ps, pc);
  }
  // [r3 end K15]
}

// K16 nd_gmem_probe.inc 246-248 NdGmBuildCmds: the gmem / fog fallback's abstract commands (the lite-off path today;
// C-1 keeps lite-off frames on the command path; over LiteFrame: the records, P5).
template <class F, class Cmd>
inline void NdpR3GmBuildCmds(const F& fa, std::vector<Cmd>& cmds) {
  // [r3 core K16]
  const size_t n = fa.size();
  cmds.resize(n);
  for (size_t i = 0; i < n; ++i) fa.GmBuild(i, cmds[i]);
  // [r3 end K16]
}

// K17 nd_gmem_probe.inc 454-460 NdGmPlan: the sampler census's selection over the frame's abstract commands (K16's);
// `census(i, g_mask)` is NdGmSamplerCensus of item i (Cmd on the match: the walk's samplers / images of a sun /
// light / P11 draw, never a G / atlas native).
template <class Census>
inline void NdpR3GmSamplerCensus(const std::vector<NdGmCmd>& cmds, size_t n, const std::vector<uint64_t>& g_gens,
                                 Census&& census) {
  // [r3 core K17]
  for (size_t i = 0; i < n; ++i) {
    const NdGmCmd& c = cmds[i];
    if (!c.IsDraw() || !NdGmCensusStages(c.ps)) continue;
    const uint32_t g_mask = NdGmFamilyOf(c.ps) == kNdGmFamP11 ? NdGmStagesSampling(c, g_gens)
                                                              : NdGmCensusStages(c.ps);
    census(i, g_mask);
  }
  // [r3 end K17]
}

// K18 nd_r3.inc 641-649 NdR3MaterializeReject: a draw / resolve / clear / G carrier between the known clear and the
// item (R0's Lite site 643; the carrier clause 648 asks the command: a carrier is a kCmd item)
template <class F>
inline bool NdpR3MatRNoisy(const F& fa, bool noisy, size_t command_index, size_t k_index) {
  // [r3 core K18]
  for (size_t between = noisy ? command_index : k_index + 1;
       !noisy && between < command_index && between < fa.size(); ++between) {
    noisy = fa.IsDraw(between) || fa.IsResolve(between) || fa.IsClear(between) ||
            (fa.IsCarrier(between) && fa.CarrierG(between));
  }
  // [r3 end K18]
  return noisy;
}

// K19 graphics_system.cpp 43320-43330 RecordNativeFrame (scope begin, clear materialisation): the quiet scan between
// the clear's record and the item (R0's Lite site 43323; the carrier clause 43329 asks the command)
template <class F>
inline bool NdpR3ClearQuiet(const F& fa, bool quiet, size_t rec_index, size_t command_index) {
  // [r3 core K19]
  for (size_t between = quiet ? rec_index + 1 : command_index;
       quiet && between < command_index; ++between) {
    quiet = !fa.IsDraw(between) && !fa.IsResolve(between) && !fa.IsClear(between) &&
            !(fa.IsCarrier(between) && fa.CarrierG(between));
  }
  // [r3 end K19]
  return quiet;
}

// K20 nd_af_head.inc 224 NdAfHeadWalk (NdAfHeadIssue's marker lambda; the site stays raw for PGO: R0)
template <class F>
inline bool NdpR3AfHeadMarker(const F& fa, size_t i) {
  // [r3 core K20]
  return fa.IsMarker(i);
  // [r3 end K20]
}

// K21 nd_af_runs.inc 946 NdAfRunsBeforeDraw (the placed lambda's successor-scan type test)
template <class F>
inline bool NdpR3AfRunsIsDraw(const F& fa, size_t k) {
  // [r3 core K21]
  return fa.IsDraw(k);
  // [r3 end K21]
}

// K22 graphics_system.cpp 38080-38081 RecordNativeFrame (loop top): the carrier test
template <class F>
inline bool NdpR3CarrierHere(const F& fa, bool ndp_frame_native, size_t command_index) {
  // [r3 core K22]
  const bool ndp_carrier_here =
      ndp_frame_native && fa.IsCarrier(command_index);
  // [r3 end K22]
  return ndp_carrier_here;
}

// K23 graphics_system.cpp 40200-40202 RecordNativeFrame (kResolve, the frontbuffer note's look-ahead): the next
// item's raw type, 0xFF at the frame's end
template <class F>
inline uint8_t NdpR3FbNextType(const F& fa, size_t command_index) {
  return
      // [r3 core K23]
      command_index + 1 < fa.size()
          ? uint8_t(fa.Type(command_index + 1))
          : uint8_t(0xFF)
      // [r3 end K23]
      ;
}

// K24 ndp_items.inc 276-295 NdpItemsRecorderCheck: the census by command type (carriers stand for their native
// draws: their count asks the command, a carrier is a kCmd item)
template <class F, class W>
inline void NdpR3ItemsCensus(const F& fa, size_t n, W& w) {
  // [r3 core K24]
  for (size_t i = 0; i < n; ++i) {
    switch (fa.TypeCode(i)) {
      case NdpType::kDrawPrimitive:
      case NdpType::kDrawPrimitiveUp:
      case NdpType::kDrawIndexedPrimitive: ++w.draw; break;
      case NdpType::kResolve: ++w.res; break;
      case NdpType::kClear: ++w.clr; break;
      case NdpType::kDepthSurfaceHandoff: ++w.hof; break;
      case NdpType::kRenderPhaseMarker: ++w.mrk; break;
      default:
        if (fa.IsCarrier(i)) {
          ++w.car;
          w.nat += fa.CarrierCount(i);
        } else {
          ++w.oth;
        }
        break;
    }
  }
  // [r3 end K24]
}

// ---- N2MatPlan's "+ range-for" -------------------------------------------------
// K25 n2_cvars.inc 393-409 N2ReaderFirst: is the first reader of the alias `alias_gen` before the first in-frame
// refresh of it (a resolve into its source generation `source_gen`)? `has_reader` as the old one. The alias / source
// lookup before the loop (native_texture_images_, the alias image's packed source) stays the caller's.
template <class F>
inline bool NdpR3N2ReaderFirst(const F& fa, uint64_t source_gen, uint64_t alias_gen, bool* has_reader) {
  // [r3 core K25]
  for (size_t i = 0; i < fa.size(); ++i) {
    if (fa.IsResolve(i) && fa.HasResolveDest(i) &&
        fa.ResolveDestGen(i) == source_gen)
      return false;  // (refreshed before any reader)
    if (!fa.IsDraw(i))
      continue;
    for (uint32_t m = fa.UsedMask(i); m; m &= m - 1u) {
      const uint32_t st = uint32_t(std::countr_zero(m));
      if (st >= fa.TexStages(i)) break;
      if (fa.TexAt(i, st) && fa.TexGen(i, st) == alias_gen) {
        if (has_reader) *has_reader = true;
        return true;
      }
    }
  }
  return false;
  // [r3 end K25]
}

// =====================================================================================================================
// The per-entry record-made NdCmdLite (R3: "slice 2 keeps record-made lite facts only in a one-slot scratch compared at
// the attach, so R3 first persists them per entry"). On a check frame of the shadow table (bit 1024 with
// 256) the worker builds each admitted record's NdLiteFacts from the record (NdpLiteFactsOfRecord) right after the
// entry's facts; ShadowLitePersist packs them as record j of a slot's own NdLiteFrame (its own key / generation
// tables). A slot belongs to the shadow frame whose `facts` buffer it names (`owner`): the buffer follows its frame
// through every swap (std::swap of the item frames moves the vectors) and keeps its address across Clear (capacity
// kept); the worker writes only a slot that does not name the recorder's frame, so the recorder reads its frame's slot
// without a lock (ShadowLiteOf). Entries popped after their persist (trace / unattached / reload) leave their record
// behind and are truncated at the next persist; ShadowLiteOf hands out the first facts.size() records, which are the
// frame's entries 0..n-1 in order. Kept in ONE [[gnu::used]] global by the glue (against GlobalMerge).
// =====================================================================================================================
// a slot also holds every persisted entry's identity (ids[j] = ShadowDrawId of the frame's draws[j]), and the
// recorder's read checks them, so a slot that names a reused buffer address (a freed facts buffer allocated again for
// another frame) never serves another frame's records: it is refused (nullptr) instead. `owner` is atomic: the recorder
// reads both slots' owners while the worker may write the other slot (it reads the size, the identities and the records
// only of the slot that names its own frame, which the worker never writes: no data race).
struct ShadowLiteSlot {
  std::atomic<const void*> owner{nullptr};  // ShadowFrame::facts.data() of the frame this slot holds (nullptr: none)
  NdLiteFrame lite;                         // recs[j] = entry j's record-made record
  NdLitePacker packer;
  std::vector<uint64_t> ids;                // ids[j] = ShadowDrawId(draws[j]) of the frame at its persist
};
struct ShadowLiteStore {
  ShadowLiteSlot slot[2];
  uint32_t w = 0;  // the slot the worker filled last
  uint64_t persisted = 0, frames = 0, bad = 0;
  // the command-sequence dump's state (the recorder's: NdpR3CmdFrame::SeqDump): the frames the request asked, the
  // frames written, the request poll. Here, not in new globals: a new global joins the backend's merged-globals block
  // and moves every old global's offset (~300 old functions would change).
  uint32_t seq_want = 0, seq_done = 0, seq_poll = 0;
};
// The frame's first j records only (entries popped after their persist: trace / unattached / reload): the records,
// their pointers and generations, and the hints NdLitePack derived from them (the hints were left naming a popped
// index).
inline void NdpLiteTruncate(NdLiteFrame& f, size_t j) {
  if (j >= f.recs.size()) return;
  f.gens.resize(f.recs[j].tex_off);
  f.recs.resize(j);
  f.ptrs.resize(j);
  const auto cut = [j](std::vector<uint32_t>& v) {
    while (!v.empty() && v.back() >= j) v.pop_back();
  };
  cut(f.resolves);
  cut(f.handoffs);
  if (f.first_ps41 != kNdLiteNone32 && f.first_ps41 >= j) f.first_ps41 = kNdLiteNone32;
  if (f.first_ps41_vs20 != kNdLiteNone32 && f.first_ps41_vs20 >= j) f.first_ps41_vs20 = kNdLiteNone32;
}
// The worker, on a check frame, right after ShadowAdmitFacts (facts[j] is the opened entry's): `a` the assembly's
// shadow frame, `frm` the recorder's (read only: it changes only at the worker's own swaps).
inline void ShadowLitePersist(ShadowLiteStore& st, const ::quest_ndp::ShadowFrame& a,
                              const ::quest_ndp::ShadowFrame& frm, const NdLiteFacts& x) {
  if (a.facts.empty()) return;
  const void* own = a.facts.data();
  const void* rec = frm.facts.data();
  const size_t j = a.facts.size() - 1;
  if (j >= a.draws.size()) {  // (never: ShadowAdmit pushed draws[j] before its facts)
    ++st.bad;
    return;
  }
  uint32_t w = 2;
  for (uint32_t k = 0; k < 2; ++k)
    if (st.slot[k].owner.load(std::memory_order_relaxed) == own) w = k;
  if (j == 0) {
    // a new frame: a slot that does not hold the recorder's frame (its own one when it already names this buffer)
    if (w == 2) w = st.slot[0].owner.load(std::memory_order_relaxed) == rec && rec ? 1u : 0u;
    ShadowLiteSlot& s = st.slot[w];
    s.owner.store(nullptr, std::memory_order_relaxed);
    s.lite.Clear();
    s.packer.Reset();
    s.ids.clear();
    ++st.frames;
  } else if (w == 2) {
    // the facts buffer moved (its growth at this entry): the slot filled last, if it holds this frame's entries
    w = st.w;
    if (st.slot[w].owner.load(std::memory_order_relaxed) == rec && rec) {
      ++st.bad;
      return;
    }
  }
  ShadowLiteSlot& s = st.slot[w];
  if (j > s.lite.recs.size() || j > s.ids.size()) {  // an entry without its record (from the middle of a frame)
    s.owner.store(nullptr, std::memory_order_relaxed);
    ++st.bad;
    return;
  }
  NdpLiteTruncate(s.lite, j);
  s.ids.resize(j);
  s.ids.push_back(::quest_ndp::ShadowDrawId(a.draws[j]));
  NdLiteFacts y = x;
  y.cmd = nullptr;  // (no command: the record of a would-be native)
  NdLitePack(s.lite, s.packer, y);
  s.owner.store(own, std::memory_order_release);
  st.w = w;
  ++st.persisted;
}
// The recorder: the record-made records of `s`'s entries (recs[0 .. s.facts.size())), or nullptr. Only the slot that
// names `s`'s buffer is read beyond its owner, and only when every entry's identity is the one persisted.
inline const NdLiteFrame* ShadowLiteOf(const ShadowLiteStore& st, const ::quest_ndp::ShadowFrame& s) {
  if (!s.chk || s.facts.empty()) return nullptr;
  for (const ShadowLiteSlot& k : st.slot) {
    if (k.owner.load(std::memory_order_acquire) != s.facts.data()) continue;
    const size_t n = s.facts.size();
    if (k.lite.bad || k.lite.recs.size() < n || k.ids.size() < n || s.draws.size() < n) return nullptr;
    for (size_t j = 0; j < n; ++j)
      if (k.ids[j] != ::quest_ndp::ShadowDrawId(s.draws[j])) return nullptr;
    return &k.lite;
  }
  return nullptr;
}

// ---- the mixed frame (oracle; C-1's worker packs a kDraw item's record-made facts in place) ------------------------
// The facts of record i of `v` (NdLitePack's inverse: keys by value, generations by stage).
inline void NdpLiteFactsOfRec(const NdLiteView& v, size_t i, NdLiteFacts& x) {
  const NdCmdLite& r = v.Rec(i);
  std::memset(x.tex_gen, 0, sizeof(x.tex_gen));
  x.cmd = r.cmd;
  x.type = r.type;
  x.kind = NdGmKind(r.kind);
  x.ps_identity = nullptr;
  x.vs = r.vs;
  x.key_set = 0;
  for (uint32_t k = 0; k < 5; ++k) {
    x.keys[k] = r.key[k] ? v.Key(r.key[k]) : NdLiteKey{};
    if (r.key[k]) x.key_set |= uint8_t(1u << k);
  }
  x.color_used = uint8_t(r.used & 0xFu);
  x.depth_used = (r.used & 0x10u) != 0;
  x.tex_mask = r.tex_mask;
  uint32_t g = r.tex_off;
  for (uint32_t m = r.tex_mask; m; m &= m - 1u, ++g) x.tex_gen[std::countr_zero(m)] = v.Gen(g);
  x.bits = r.bits;
  x.prim_type = r.prim_type;
  x.prim_count = r.prim_count;
  const bool attach = x.kind == NdGmKind::kDraw || x.kind == NdGmKind::kClear;
  x.ps = attach ? r.a : 0;
  x.a = attach ? 0 : r.a;
  x.write_mask = attach ? r.w : 0;
  x.blend0 = attach ? r.b0 : 0;
  x.raw_flags = attach ? 0 : r.w;
  x.norm_flags = attach ? 0 : r.b0;
}
// `main` with item at[j] replaced by entry j's record of `entries` (j < entries.recs.size(); at[j] strictly
// increasing, < main's size), re-packed through NdLitePack (its hints recomputed, as C-1's worker would make them).
// `edit(j, facts)` may change an entry's facts (the controls). Returns the mixed frame (on / closed as main).
template <class Edit>
inline NdLiteFrame NdpLiteMix(const NdLiteFrame& main, const std::vector<uint32_t>& at, const NdLiteFrame& entries,
                              Edit&& edit) {
  NdLiteFrame m;
  NdLitePacker p;
  const NdLiteView mv{&main}, ev{&entries};
  size_t j = 0;
  for (size_t i = 0; i < main.recs.size(); ++i) {
    NdLiteFacts x;
    if (j < at.size() && at[j] == i && j < entries.recs.size()) {
      NdpLiteFactsOfRec(ev, j, x);
      edit(j, x);
      ++j;
    } else {
      NdpLiteFactsOfRec(mv, i, x);
    }
    NdLitePack(m, p, x);
  }
  m.on = main.on;
  m.closed = main.closed;
  return m;
}

// =====================================================================================================================
// The command-sequence dump (Q8: R3's oracles on recorded device frames, not only the synthetic corpus).
// On a compared shadow check frame, after a request (the file ndp_r3_seq_request in the user folder: N frames), the
// recorder writes the frame (NdpR3CmdFrame::SeqDump, ndp_r3_cmd.inc): every item's CmdFrame facts (R3SeqFill over the
// production NdpR3CmdFrame: what each accessor answers there, asked only where a core may ask it), the frame's records
// (NdpLiteFactsOfRec of the lite view), the shadow entries' items and their persisted record-made records
// (ShadowLiteOf), the frame's live
// packed-alias generations (packed_alias_generations_: K6's is_alias) and its packed set (frame_constant_bound_: K13's
// is_packed, P4), and the production LiteTypes. The host replays a frame (R3SeqCmdFrame: every accessor answers from
// the dump) and runs TestR3's oracles on it: ndp_items_tests --r3seq FILE. Raw structs: the head carries their sizes,
// and a reader refuses a frame whose sizes differ (both ends are LP64 little-endian: Quest arm64, host x64).
// =====================================================================================================================
inline constexpr uint32_t kR3SeqMagic = 0x33515352u;  // "RSQ3"
inline constexpr uint32_t kR3SeqVersion = 1;
enum : uint32_t {
  kR3sDraw = 1u << 0, kR3sClear = 1u << 1, kR3sResolve = 1u << 2, kR3sHandoff = 1u << 3, kR3sMarker = 1u << 4,
  kR3sCarrier = 1u << 5, kR3sHasPs = 1u << 6, kR3sComposite = 1u << 7, kR3sD1Ps41 = 1u << 8, kR3sPs41Vs20 = 1u << 9,
  kR3sTemporal = 1u << 10, kR3sStencilOn = 1u << 11, kR3sDsUsed = 1u << 12, kR3sNoDsEffect = 1u << 13,
  kR3sCarrierG = 1u << 14, kR3sResBytes = 1u << 15, kR3sResDest = 1u << 16, kR3sHofBytes = 1u << 17,
};
// One used stage below TexStages: bits 1 = textures[st] != null, 2 = its packed depth source; gen when present.
struct R3SeqStage {
  uint32_t st = 0, bits = 0;
  uint64_t gen = 0;
};
struct R3SeqCmd {
  uint32_t type = 0, flags = 0, tex_stages = 0, used_mask = 0, stage0 = 0, stages = 0, carrier_count = 0;
  uint32_t norm_flags = 0, raw_flags = 0, type_code = 0;  // type_code: TypeCode (K24's switch subject)
  uint64_t ps_hash = 0, dest_gen = 0, stencil_key = 0;
  NdpSurf depth{}, rt[kNdpRtCount]{}, res_src{}, hof_dest{};
  NdGmCmd gm{};
};
struct R3SeqFrame {
  uint32_t seq = 0, submitted = 0;
  NdpLiteTypes types{};
  std::vector<R3SeqCmd> cmds;
  std::vector<R3SeqStage> stages;  // cmds[i]'s at [stage0, stage0 + stages)
  std::vector<NdLiteFacts> lite;   // the frame's records (cmd / ps_identity null)
  std::vector<uint32_t> items;     // the shadow entries' items (ShadowFrame::item)
  std::vector<NdLiteFacts> ents;   // their persisted record-made records (empty: none served)
  std::vector<uint64_t> aliases, packed;
};
// Every accessor the cores call, asked of `fa` at every item where a core may ask it (its precondition).
template <class F>
inline void R3SeqFill(const F& fa, R3SeqFrame& o) {
  const size_t n = fa.size();
  o.cmds.assign(n, R3SeqCmd{});
  o.stages.clear();
  const auto none = [](uint64_t) { return false; };
  for (size_t i = 0; i < n; ++i) {
    R3SeqCmd& c = o.cmds[i];
    c.type = fa.Type(i);
    c.type_code = uint32_t(fa.TypeCode(i));
    const bool draw = fa.IsDraw(i), clear = fa.IsClear(i), res = fa.IsResolve(i), hof = fa.IsHandoff(i);
    const bool ps = fa.HasPs(i);
    uint32_t f = (draw ? kR3sDraw : 0u) | (clear ? kR3sClear : 0u) | (res ? kR3sResolve : 0u) |
                 (hof ? kR3sHandoff : 0u) | (ps ? kR3sHasPs : 0u);
    if (fa.IsMarker(i)) f |= kR3sMarker;
    if (fa.IsCarrier(i)) f |= kR3sCarrier;
    if (fa.IsFinalCompositeDraw(i)) f |= kR3sComposite;
    if (fa.IsD1Ps41(i)) f |= kR3sD1Ps41;
    if (fa.IsPs41Vs20(i)) f |= kR3sPs41Vs20;
    if (fa.TemporalComposite(i)) f |= kR3sTemporal;
    if (fa.StencilOn(i)) f |= kR3sStencilOn;
    if (fa.NoDsEffect(i)) f |= kR3sNoDsEffect;
    if (fa.CarrierG(i)) f |= kR3sCarrierG;
    c.ps_hash = fa.PsHash(i);
    c.stencil_key = fa.StencilKey(i);
    c.carrier_count = fa.CarrierCount(i);
    if (ps) {
      c.depth = fa.Depth(i);
      for (uint32_t k = 0; k < kNdpRtCount; ++k) c.rt[k] = fa.Rt(i, k);
      if ((draw || clear) && fa.DsUsed(i)) f |= kR3sDsUsed;
    }
    c.tex_stages = fa.TexStages(i);
    c.used_mask = fa.UsedMask(i);
    c.stage0 = uint32_t(o.stages.size());
    for (uint32_t m = c.used_mask; m; m &= m - 1u) {
      const uint32_t st = uint32_t(std::countr_zero(m));
      if (st >= c.tex_stages) break;
      R3SeqStage s;
      s.st = st;
      if (fa.TexAt(i, st)) {
        s.bits |= 1u;
        s.gen = fa.TexGen(i, st);
        if (fa.PackedAt(i, st, none)) s.bits |= 2u;
      }
      o.stages.push_back(s);
      ++c.stages;
    }
    if (res) {
      if (fa.ResolveBytesOk(i)) {
        f |= kR3sResBytes;
        c.res_src = fa.ResolveSrc(i);
        c.norm_flags = fa.ResolveNormFlags(i);
        c.raw_flags = fa.ResolveRawFlags(i);
      }
      if (fa.HasResolveDest(i)) {
        f |= kR3sResDest;
        c.dest_gen = fa.ResolveDestGen(i);
      }
    }
    if (hof && fa.HandoffBytesOk(i)) {
      f |= kR3sHofBytes;
      c.hof_dest = fa.HandoffDest(i);
    }
    fa.GmBuild(i, c.gm);
    c.flags = f;
  }
}
// The replayed CmdFrame: every accessor answers from the dump (the production CmdFrame's answers).
struct R3SeqCmdFrame {
  const R3SeqFrame* f = nullptr;
  const NdLiteView* lite = nullptr;  // the frame's records (Gm: NfgLiteAccess's NdLiteUnpackGm)
  const R3SeqCmd& X(size_t i) const { return f->cmds[i]; }
  bool B(size_t i, uint32_t b) const { return (X(i).flags & b) != 0; }
  const R3SeqStage* S(size_t i, uint32_t st) const {
    const R3SeqCmd& c = X(i);
    for (uint32_t k = c.stage0; k < c.stage0 + c.stages; ++k)
      if (f->stages[k].st == st) return &f->stages[k];
    return nullptr;
  }
  size_t size() const { return f->cmds.size(); }
  bool Present(size_t) const { return true; }
  bool IsDraw(size_t i) const { return B(i, kR3sDraw); }
  bool IsClear(size_t i) const { return B(i, kR3sClear); }
  bool IsResolve(size_t i) const { return B(i, kR3sResolve); }
  bool IsHandoff(size_t i) const { return B(i, kR3sHandoff); }
  bool IsMarker(size_t i) const { return B(i, kR3sMarker); }
  bool IsCarrier(size_t i) const { return B(i, kR3sCarrier); }
  uint32_t Type(size_t i) const { return X(i).type; }
  NdpType TypeCode(size_t i) const { return NdpType(X(i).type_code); }
  bool HasPs(size_t i) const { return B(i, kR3sHasPs); }
  bool PsIs(size_t i, uint64_t h) const { return HasPs(i) && h && X(i).ps_hash == h; }  // (P2: h != 0)
  uint64_t PsHash(size_t i) const { return X(i).ps_hash; }
  bool IsFinalCompositeDraw(size_t i) const { return B(i, kR3sComposite); }
  bool IsD1Ps41(size_t i) const { return B(i, kR3sD1Ps41); }
  bool IsPs41Vs20(size_t i) const { return B(i, kR3sPs41Vs20); }
  NdpSurf Depth(size_t i) const { return X(i).depth; }
  NdpSurf Rt(size_t i, uint32_t k) const { return X(i).rt[k]; }
  uint32_t TexStages(size_t i) const { return X(i).tex_stages; }
  uint32_t UsedMask(size_t i) const { return X(i).used_mask; }
  bool TexAt(size_t i, uint32_t st) const {
    const R3SeqStage* s = S(i, st);
    return s && (s->bits & 1u);
  }
  bool TexUsed(size_t i, uint32_t st) const { return (X(i).used_mask >> st & 1u) && TexAt(i, st); }
  uint64_t TexGen(size_t i, uint32_t st) const {
    const R3SeqStage* s = S(i, st);
    return s ? s->gen : 0u;
  }
  template <class IsAlias>
  bool AliasAt(size_t i, uint32_t st, const IsAlias& is_alias) const {
    const R3SeqStage* s = S(i, st);
    return s && (s->bits & 1u) && (s->bits & 2u) && is_alias(s->gen);
  }
  template <class IsPacked>
  bool PackedAt(size_t i, uint32_t st, const IsPacked&) const {
    const R3SeqStage* s = S(i, st);
    return s && (s->bits & 1u) && (s->bits & 2u);
  }
  bool ResolveBytesOk(size_t i) const { return B(i, kR3sResBytes); }
  NdpSurf ResolveSrc(size_t i) const { return X(i).res_src; }
  uint32_t ResolveNormFlags(size_t i) const { return X(i).norm_flags; }
  uint32_t ResolveRawFlags(size_t i) const { return X(i).raw_flags; }
  bool HasResolveDest(size_t i) const { return B(i, kR3sResDest); }
  uint64_t ResolveDestGen(size_t i) const { return X(i).dest_gen; }
  bool HandoffBytesOk(size_t i) const { return B(i, kR3sHofBytes); }
  NdpSurf HandoffDest(size_t i) const { return X(i).hof_dest; }
  bool DsUsed(size_t i) const { return B(i, kR3sDsUsed); }
  bool NoDsEffect(size_t i) const { return B(i, kR3sNoDsEffect); }
  bool TemporalComposite(size_t i) const { return B(i, kR3sTemporal); }
  bool StencilOn(size_t i) const { return B(i, kR3sStencilOn); }
  uint64_t StencilKey(size_t i) const { return X(i).stencil_key; }
  bool CarrierG(size_t i) const { return B(i, kR3sCarrierG); }
  uint32_t CarrierCount(size_t i) const { return X(i).carrier_count; }
  NdGmCmd Gm(size_t i) const { return NdLiteUnpackGm(*lite, i); }
  template <class Out>
  void GmBuild(size_t i, Out& out) const {
    NdGmCmd& o = out;
    o = X(i).gm;
  }
};
// One frame as bytes (appended to `out`): the head (magic, version, the struct sizes, the counts), the types, the
// arrays. The facts' pointers are written as null.
struct R3SeqHead {
  uint32_t magic = kR3SeqMagic, version = kR3SeqVersion;
  uint32_t sz_cmd = uint32_t(sizeof(R3SeqCmd)), sz_stage = uint32_t(sizeof(R3SeqStage)),
           sz_facts = uint32_t(sizeof(NdLiteFacts)), sz_gm = uint32_t(sizeof(NdGmCmd)),
           sz_types = uint32_t(sizeof(NdpLiteTypes));
  uint32_t seq = 0, submitted = 0;
  uint32_t n_cmds = 0, n_stages = 0, n_lite = 0, n_items = 0, n_ents = 0, n_aliases = 0, n_packed = 0;
};
inline void R3SeqWrite(const R3SeqFrame& f, std::vector<uint8_t>& out) {
  R3SeqHead h;
  h.seq = f.seq;
  h.submitted = f.submitted;
  h.n_cmds = uint32_t(f.cmds.size());
  h.n_stages = uint32_t(f.stages.size());
  h.n_lite = uint32_t(f.lite.size());
  h.n_items = uint32_t(f.items.size());
  h.n_ents = uint32_t(f.ents.size());
  h.n_aliases = uint32_t(f.aliases.size());
  h.n_packed = uint32_t(f.packed.size());
  const auto put = [&out](const void* p, size_t n) {
    const uint8_t* b = static_cast<const uint8_t*>(p);
    out.insert(out.end(), b, b + n);
  };
  put(&h, sizeof h);
  put(&f.types, sizeof f.types);
  if (!f.cmds.empty()) put(f.cmds.data(), f.cmds.size() * sizeof(R3SeqCmd));
  if (!f.stages.empty()) put(f.stages.data(), f.stages.size() * sizeof(R3SeqStage));
  for (const std::vector<NdLiteFacts>* v : {&f.lite, &f.ents})
    for (NdLiteFacts x : *v) {
      x.cmd = nullptr;
      x.ps_identity = nullptr;
      put(&x, sizeof x);
    }
  if (!f.items.empty()) put(f.items.data(), f.items.size() * sizeof(uint32_t));
  if (!f.aliases.empty()) put(f.aliases.data(), f.aliases.size() * sizeof(uint64_t));
  if (!f.packed.empty()) put(f.packed.data(), f.packed.size() * sizeof(uint64_t));
}
// The next frame of [p, end) into `f`; false at the end, or on a head that does not match (magic, version, sizes) or
// a truncated / inconsistent frame.
inline bool R3SeqRead(const uint8_t*& p, const uint8_t* end, R3SeqFrame& f) {
  R3SeqHead h;
  const R3SeqHead want;
  if (size_t(end - p) < sizeof h) return false;
  std::memcpy(&h, p, sizeof h);
  if (h.magic != want.magic || h.version != want.version || h.sz_cmd != want.sz_cmd || h.sz_stage != want.sz_stage ||
      h.sz_facts != want.sz_facts || h.sz_gm != want.sz_gm || h.sz_types != want.sz_types)
    return false;
  const uint64_t need = sizeof h + sizeof(NdpLiteTypes) + uint64_t(h.n_cmds) * sizeof(R3SeqCmd) +
                        uint64_t(h.n_stages) * sizeof(R3SeqStage) +
                        (uint64_t(h.n_lite) + h.n_ents) * sizeof(NdLiteFacts) + uint64_t(h.n_items) * 4u +
                        (uint64_t(h.n_aliases) + h.n_packed) * 8u;
  if (uint64_t(end - p) < need) return false;
  p += sizeof h;
  const auto get = [&p](void* d, size_t n) {
    if (n) std::memcpy(d, p, n);
    p += n;
  };
  f.seq = h.seq;
  f.submitted = h.submitted;
  get(&f.types, sizeof f.types);
  f.cmds.resize(h.n_cmds);
  get(f.cmds.data(), f.cmds.size() * sizeof(R3SeqCmd));
  f.stages.resize(h.n_stages);
  get(f.stages.data(), f.stages.size() * sizeof(R3SeqStage));
  f.lite.resize(h.n_lite);
  get(f.lite.data(), f.lite.size() * sizeof(NdLiteFacts));
  f.ents.resize(h.n_ents);
  get(f.ents.data(), f.ents.size() * sizeof(NdLiteFacts));
  f.items.resize(h.n_items);
  get(f.items.data(), f.items.size() * 4u);
  f.aliases.resize(h.n_aliases);
  get(f.aliases.data(), f.aliases.size() * 8u);
  f.packed.resize(h.n_packed);
  get(f.packed.data(), f.packed.size() * 8u);
  for (const R3SeqCmd& c : f.cmds)  // (a stage range outside the stage array: a broken frame)
    if (uint64_t(c.stage0) + c.stages > f.stages.size()) return false;
  return true;
}

}  // namespace quest_r3
