// Track C C-1 LIVE: the std-only rules and counters of the native recording of shadow-atlas casters. No renderer type,
// no include outside std and ndp_types.h: included at global scope by graphics_system.cpp (after ndp_types.h) and by
// the host test quest/ndp/tests/ndp_tests.cpp. The renderer glue: quest/ndp/ndp.inc (worker: the frame latch, the
// group / carrier decision, the native list) and quest/ndp/ndp_live.inc (recorder: the carrier walk, the record view,
// O-CL).
//
// WHAT RUNS with gta4_quest_c bit 1024 (latched by the render worker at each Present for the next assembly frame; a
// frame whose preconditions fail is assembled the old way and counted by reason, LiveFrame):
//   worker   an admitted atlas caster (the shadow's admission, quest/ndp/ndp.inc NdpWorkerPre) that also passes the
//            live gates (LiveGate) either OPENS a group -- it is expanded and recorded the old way, so the recorder
//            has a real atlas draw that opens the atlas scope and carries the binding-walk results -- or JOINS the
//            group behind it (Decide): no QuestLeanExpandRecord, no NativeCommand, no SnapshotPipeline / shader
//            snapshot / versions, no retain_assembled, no A-full writer, no retirer recycle. Its 128-B NdpDraw goes to
//            the frame's native list, behind the group's one carrier command (kQuestNdpCarrierCommand: the frame
//            position of the run, [first, first + count) of the list). Frame order is kept: the carrier sits where
//            the first joined record would have been expanded and nothing else is retained inside a group.
//   recorder at the carrier: every native draw is recorded from its record, through the same pipeline lookup,
//            BindCommonDrawState, stream / index upload and vkCmdDrawIndexed as the old path (a recorder-owned record
//            VIEW filled from the record and its interns, never queued, retained or recycled), inside the scope the
//            opener left open, with the old path's per-draw obligations (window hooks, skips, target memo, claims,
//            counts). A draw the fast path cannot take (no open matching scope, a recorder mode, a due) goes through
//            the whole old loop body with that view (Slow, counted): nothing is ever dropped silently.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

#include "ndp_types.h"

namespace quest_ndp {

// ---- frame latch: why a frame with bit 1024 is assembled the old way (worker, counted per frame) ----
enum LiveFrame : uint8_t {
  kLfLive,    // live
  kLfPipe,    // not pipelined recording
  kLfMode,    // a worker frame mode the shadow refuses (lean stats, e4, p5, m46)
  kLfLane,    // gta4_quest_lane is not exactly bit 2 (the recorder_done lifetime protocol keeps records and interns
              // alive until the recorder has read them; other lane bits hook the expansion)
  kLfAudit,   // gta4_quest_lean_audit (O7 checks expansions in place)
  kLfC1,      // C1 / C1w (the worker reads the expansion of every atlas caster)
  kLfShadow,  // a shadow mode with a per-draw hook on the command (held / census / O-SH / m28 / m30 / min_indices)
  kLfDebug,   // debug drop / index cap / GPU attribution / R11 R8 shared memo / C1a geometry
  kLfRing,    // worker constant hash, ring or partial upload off (native draws bind ring constants)
  kLfTlock,   // a TextureLock flushed part of this assembly frame (the rest of the frame goes the old way)
  kLfCount
};
inline constexpr std::array<const char*, kLfCount> kLfNames{"live",   "pipe",  "mode",  "lane", "audit",
                                                           "c1",     "shadow", "debug", "ring", "tlock"};

// ---- the live gates of one admitted atlas record (after the shadow's nine; the first failure is counted) ----
enum LiveGate : uint8_t {
  kLgOk,
  kLgRing,    // no ring constants for this record (kFlagRing): the view could only bind versions
  kLgTex,     // the material samples a texture (VS or PS stage): the view carries the opener's binding results
  kLgDecl,    // no worker declaration object, or its handle / content / maximum stream is not the material's ( the
              // producer mirror owns a separate copy; the view carries the worker's object, NdpDeclSide)
  kLgPrefix,  // the record's bank copy is shorter than the shader's upload prefix
  kLgPrim,    // a point list (no pipeline on either path)
  kLgCount
};
inline constexpr std::array<const char*, kLgCount> kLgNames{"ok", "ring", "tex", "decl", "prefix", "prim"};

struct LiveRecFacts {
  uint16_t flags = 0;              // NdpDraw::flags
  uint32_t used_texture_mask = 0;  // material
  bool vs_tex = false;             // the VS samples (kMatVsTex)
  bool decl_same = false;          // worker object present, same handle / content_hash / maximum_stream as the material's
  bool point_list = false;
  bool tex_ok = false;             // C-1 T1: bit 8192 latched with 1024 -- a textured record gets a binding source
};
inline LiveGate LiveGateOf(const LiveRecFacts& r) {
  if (!(r.flags & kFlagRing)) return kLgRing;
  if (!r.tex_ok && (r.used_texture_mask || r.vs_tex || (r.flags & kFlagVsTex))) return kLgTex;
  if (!r.decl_same) return kLgDecl;
  if (r.flags & kFlagPrefixShort) return kLgPrefix;
  if (r.point_list) return kLgPrim;
  return kLgOk;
}

// ---- groups: one opener (old path) + one carrier + its native draws, contiguous in the assembly frame ----
// The key: what makes the old path's target of every draw of the group the opener's (the same targets intern, the
// same usage inputs of the fixed state, the same render phase / object). With an equal key the recorder resolves
// the same NativeRenderingTarget for every draw, so the opener's open scope is the draw's own.
struct GroupKey {
  const void* targets = nullptr;
  uint32_t usage = 0;   // UsageKey of the fixed state
  uint32_t phase = 0;   // RenderPhase
  uint32_t phase_object = 0;
  bool operator==(const GroupKey&) const = default;
};
// The fixed-state inputs of the target's attachment usage (SelectNativeDrawAttachmentUsage: colour write mask, depth /
// stencil enable; the PS colour outputs are none for a VS-only material). C-1 T1 (open question 6):
// GetRenderingTargetUsage DOES read the PS colour outputs (graphics_system.cpp, `pixel_shader->color_output_mask`
// passed to SelectNativeDrawAttachmentUsage), and NormalizeNativeColorWriteMask keeps an output target only where the
// write mask selects it -- so the outputs are a term of the key only with a non-zero write mask. A VS-only key (outputs
// 0) is the old key bit for bit.
constexpr uint32_t UsageKey(uint32_t color_write_mask, bool depth_enable, bool stencil_enable,
                            uint32_t ps_color_out = 0) {
  return (color_write_mask & 0xFFFFu) << 2 | (depth_enable ? 1u : 0u) | (stencil_enable ? 2u : 0u) |
         ((color_write_mask & 0xFFFFu) ? (ps_color_out & 0xFu) << 18 : 0u);
}
static_assert(UsageKey(0xF, true, true) == UsageKey(0xF, true, true, 0) && UsageKey(0, true, false, 0xF) ==
                                                                              UsageKey(0, true, false),
              "C-1 T1: a VS-only key is unchanged; outputs never split a group whose draws write no colour");
inline constexpr size_t kNoPos = ~size_t(0);
struct Group {
  bool open = false;
  bool mirror = false;          // O-CL sample: the joined records are ALSO expanded behind the carrier
  size_t last_pos = kNoPos;     // assembly index of the group's last retained command (opener / carrier / mirrored)
  size_t carrier_pos = kNoPos;  // the carrier (kNoPos: none yet)
  GroupKey key{};
  uint32_t count = 0;           // native draws behind the carrier
};
inline constexpr uint32_t kMaxGroupDraws = 4096;  // a carrier's list length (one frame's atlas is ~1 900 draws)
enum Join : uint8_t {
  kJoinOpen,         // the record opens a new group: it is expanded (the opener)
  kJoinFirst,        // it joins and is the group's first native draw: the carrier is created before it
  kJoinNative,       // it joins behind the existing carrier
};
// `assembly_size` = the assembly frame's length before this record. A group continues only while it is the frame's
// tail (no other command was retained since), its key is the record's and its list has room.
inline Join Decide(const Group& g, const GroupKey& k, size_t assembly_size, uint32_t max_draws = kMaxGroupDraws) {
  if (!g.open || g.last_pos == kNoPos || g.last_pos + 1 != assembly_size || !(g.key == k) || g.count >= max_draws)
    return kJoinOpen;
  return g.carrier_pos == kNoPos ? kJoinFirst : kJoinNative;
}
// The transitions the worker glue applies (quest/ndp/ndp.inc), shared with the host model (ndp_live_tests.cpp).
// An opener was retained at `pos` (a new group; `mirror`: an O-CL sample).
inline void OpenGroup(Group& g, const GroupKey& k, size_t pos, bool mirror) {
  g = Group{};
  g.open = true;
  g.key = k;
  g.last_pos = pos;
  g.mirror = mirror;
}
// The group's carrier was retained at `pos` (right behind the opener).
inline void CarrierRetained(Group& g, size_t pos) {
  g.carrier_pos = pos;
  g.last_pos = pos;
}
// A native draw joined (not expanded: nothing retained).
inline void NativeJoined(Group& g) { ++g.count; }
// A mirror group's record was expanded and retained at `pos` behind the carrier (its native draw joins too).
inline void MirrorRetained(Group& g, size_t pos) {
  ++g.count;
  g.last_pos = pos;
}

// ---- C-1 T1 (bit 8192 with 1024; as built): binding sources ----
// A live textured caster's binding-walk results cannot be the opener's. The recorder's texture walk (PFT) prepares one
// HOLDER command per new binding source inside a carrier, visited at the carrier's walk index through the step trick
// (HoldCursor); each native draw then copies its source's results (a holder, or the opener). The source of a draw is
// the previous draw's (opener included) while its BindKey is equal -- the consecutive dedupe -- else a new holder.
constexpr bool LiveTexOn(uint32_t bits) { return (bits & (kBitLive | kBitLiveTex)) == (kBitLive | kBitLiveTex); }
// S1 (bit 32768 with 1024; as built): the native atlas casters that link are drawn as A-full SH3 segments at the
// carrier (quest/ndp/ndp_sh.h / ndp_sh.inc). Without 1024 the bit means nothing.
constexpr bool LiveShOn(uint32_t bits) { return (bits & (kBitLive | kBitLiveSh)) == (kBitLive | kBitLiveSh); }
struct BindKey {
  bool texless = true;   // no sampled stage (VS or PS): every textureless key is equal
  uint64_t texset = 0;   // the texset intern's id (process-monotonic)
  uint32_t used = 0;     // the material's used_texture_mask (VS | PS stages)
  uint64_t tex_sig = 0;  // texture_inputs_signature (the stage inputs' hash: handles, resources, fetch words)
  constexpr bool operator==(const BindKey&) const = default;
};
// `used_eff` = the stages the draw samples (material used_texture_mask, which includes the VS stages, | VsTex): 0 gives
// the textureless key, which keeps today's proven "textureless after a textureless opener" copy bit for bit (a
// textureless walk result is its predecessor's under prepared_inputs_equal whatever the texset id).
constexpr BindKey BindKeyOf(uint32_t used_eff, uint64_t texset_id, uint32_t used, uint64_t tex_sig) {
  if (!used_eff) return BindKey{};
  return BindKey{false, texset_id, used, tex_sig};
}
enum BindStep : uint8_t { kBindReusePrev, kBindNewHolder };
constexpr BindStep BindSourceStep(const BindKey& prev, const BindKey& key) {
  return prev == key ? kBindReusePrev : kBindNewHolder;
}
// The binding source of a native draw (recorder side list parallel to the frame's native list).
inline constexpr int32_t kSrcOpener = -1;  // the opener's results (today's rule)
inline constexpr int32_t kSrcNone = -2;    // none: the record was stale / unbuildable, or the walk never built it
// The texture walk's step trick: the loop increment is Step(); a carrier's visit Arm()s its n holders, which the
// following iterations visit at the SAME command index (Visiting()), then the index advances. n = 0: one visit.
struct HoldCursor {
  uint32_t first = 0, n = 0, next = 0;
  bool active = false, visiting = false;
  void Arm(uint32_t f, uint32_t count) {
    if (!count) return;
    first = f;
    n = count;
    next = f;
    active = true;
    visiting = false;
  }
  constexpr bool Visiting() const { return visiting; }  // this iteration visits holder `next`
  uint32_t Step() {  // the loop increment: 0 while a holder is still to be visited
    if (!active) return 1;
    if (!visiting) {
      visiting = true;
      return 0;
    }
    if (++next < first + n) return 0;
    active = visiting = false;
    return 1;
  }
  void Reset() { *this = HoldCursor{}; }
};

// O-CL-T parity: ONE parity per assembly frame that makes a mirror carrier, flipped at its first mirror carrier and
// shared by the frame's others. The recorder samples at most the first mirror carrier of a frame (the second's V finds
// the first's readback pending: o_skip[objects]); a per-carrier flip gave every armed frame (two mirror carriers) an
// odd first carrier, so the sampled carriers were all odd and the production (even) path went unsampled. FrameBegin at
// the worker's Present latch of a textured live frame; Carrier() at each mirror carrier made under it.
struct OclParity {
  uint64_t n = 0;  // frames whose parity was chosen
  bool chosen = false, odd = false;
  void FrameBegin() { chosen = false; }
  bool Carrier() {
    if (!chosen) {
      chosen = true;
      odd = (++n & 1u) != 0;
    }
    return odd;
  }
};
// NC-T victim eligibility: a textured native whose binding source is a HOLDER whose binding inputs (used mask, texset
// intern, texture_inputs_signature: what the holder's walk result is a function of) differ from the opener's. An
// opener-sourced victim, or a holder equal to the opener in those inputs, records the same fields whether or not NC-T
// injects the opener's: a guaranteed PASS that says nothing about the oracle. No eligible native: the sample keeps the
// drop control.
// A native whose pixel shader is depth-pure (every colourless module without kill / depth / sample-mask write / side
// effect, NativeShader::nfg_fs_pure) cannot change the atlas's depth or stencil through its bindings at all -- the
// oracle compares exactly those, so the injection is a guaranteed PASS too. (Its bindings reach no pixel of the
// depth-only atlas either: nothing to verify.)
constexpr bool NctEligible(bool tex_bind, bool holder_source, bool inputs_equal_opener, bool depth_pure = false) {
  return tex_bind && holder_source && !inputs_equal_opener && !depth_pure;
}
struct NctCand {
  bool tex_bind = false, holder = false, same = false;
  uint32_t count = 0;
  bool pure = false;  // (day 7: last, so the {tex_bind, holder, same, count} initialisers stay valid)
};
// The eligible candidate with the most indices (the first on a tie), or UINT32_MAX.
template <class Cands>
uint32_t NctVictim(const Cands& c, uint32_t n) {
  uint32_t v = UINT32_MAX, best = 0;
  for (uint32_t i = 0; i < n; ++i)
    if (NctEligible(c[i].tex_bind, c[i].holder, c[i].same, c[i].pure) && (v == UINT32_MAX || c[i].count > best)) {
      v = i;
      best = c[i].count;
    }
  return v;
}
// NC-T blind: fewer than 95 % of the compared injected samples DIFF (diff < 0.95 (pass + diff) <=> diff < 19 pass,
// overflow-free); the same rule as run_validate C_MIN_NCT_DIFF over the run.
constexpr bool NctBlind(uint64_t pass, uint64_t diff) { return pass > diff / 19u; }

// ---- the recorder's DIP merge of consecutive native draws (the old loop's rule on the records' interns) ----
// The old path merges consecutive triangle-list DIPs of one mesh whose pipeline / shader snapshots, buffers, texture
// state, phase, lighting and fixed state are equal and whose index ranges continue each other (up to 64). For two
// native draws of one group (same targets / phase by the key) the snapshots are equal when the streams, material,
// texset and fixed interns and the constant ring copies / booleans are; the lighting intern is compared by the glue.
inline bool CanMerge(const NdpDraw& head, uint32_t next_start, uint32_t merged_indices, uint32_t merged_count,
                     const NdpDraw& x, uint32_t triangle_list) {
  if (merged_count >= 64 || head.prim != triangle_list || x.prim != triangle_list || !x.count) return false;
  if (x.streams != head.streams || x.fixed != head.fixed || x.texset != head.texset || x.vs != head.vs ||
      x.ps != head.ps || x.targets != head.targets)
    return false;
  if (x.vs_off != head.vs_off || x.ps_off != head.ps_off || x.vs_bytes != head.vs_bytes ||
      x.ps_bytes != head.ps_bytes || x.vs_bool != head.vs_bool || x.ps_bool != head.ps_bool ||
      x.ring_serial != head.ring_serial || ((x.flags ^ head.flags) & kFlagRing))
    return false;
  if (x.phase != head.phase || x.phase_object != head.phase_object) return false;
  if (x.base_vertex != head.base_vertex || x.start != next_start) return false;
  return merged_indices <= UINT32_MAX - x.count;
}

// ---- recorder: why a native draw took the slow path (the whole old loop body with its view) ----
enum Slow : uint8_t {
  kSlowScope,   // no open scope, or the open one is not the draw's target
  kSlowMode,    // a recorder frame mode the fast path does not implement (diagnostics, probes, oracles of others)
  kSlowDue,     // a planner's due fell on the carrier's index
  kSlowOutside, // SH1 asked for work outside any scope at this draw (the scope ended)
  kSlowOpener,  // the command before the carrier is not a recorded draw (no binding-walk results to carry)
  kSlowCount
};
inline constexpr std::array<const char*, kSlowCount> kSlowNames{"scope", "mode", "due", "outside", "opener"};
// C-1 T1 (bit 8192): a textured native draw whose binding source has no prepared bindings (a failed binding walk, or
// no source at all): it goes through the old body, where BindCommonDrawState refuses it exactly as it refuses an
// expansion with a failed mask. Counted on the c1tex-r line (slow_bind), NOT in slow[...]: the c1live-r line keeps
// its golden format (run_validate C_LIVE_R_GOLDEN), so kSlowBind sits past the array on purpose.
inline constexpr uint8_t kSlowBind = kSlowCount;
// ... and why one was not recorded (each is what the old path does for that draw)
enum Skip : uint8_t {
  kSkWindow,  // the frame keeps / drops the shadow map (skip, shadows off)
  kSkDrop,    // SH1 dropped it
  kSkTarget,  // its target did not resolve (the old path rejects the draw)
  kSkStale,   // its arena slot was reopened (a lifetime violation: must-zero)
  kSkCount
};
inline constexpr std::array<const char*, kSkCount> kSkNames{"window", "drop", "target", "stale"};
// O-CL sample skips
enum OSkip : uint8_t {
  kOsMode,     // not a quiet frame (B is the production fast path, which a non-quiet frame does not take)
  kOsWindow,   // the window is skipped / off on this frame
  kOsScope,    // no open atlas scope at the carrier, or a deferred clear scope is pending
  kOsObjects,  // twins / compare objects unavailable
  kOsNoV,      // the frame ended before V (the mirrored expansions' end)
  kOsMerged,   // V's command was merged into an earlier draw (A drew more than B)
  kOsSlow,     // a draw of B left the fast path (a due / scope change): B stopped, A draws the group
  kOsSh1,      // SH1 dropped a draw or did work outside the scope between S and V (A applied it, B does not see it)
  kOsCount
};
inline constexpr std::array<const char*, kOsCount> kOsNames{"mode",   "window", "scope", "objects",
                                                           "no_v",   "merged", "slow",  "sh1"};

// ---- recorder: why a frame with native draws is not quiet (the fast path is off: every native draw goes slow) ----
// The first group that holds is counted once per such frame (c1live-r noquiet[...]); the groups are the terms of the
// record loop's ndp_quiet (graphics_system.cpp), which the glue fills.
enum NoQuiet : uint8_t {
  kNqDiag,    // diagnostics, traces, breadcrumbs, translucent / water queries, fire / bulb / cloud / phone / fonts
  kNqNd,      // ND per-draw hooks: census, stats, light capture, probes (R7, E9, E8 cull, D3 GC, GM, O-V)
  kNqOracle,  // another oracle's sample frame (R3, O-G, O-SH, O-RF, L-a, O-C1, N5 L)
  kNqShadow,  // shadow modes with per-draw hooks (held / census / stagger, m28 shskip, m30 probes, min indices)
  kNqProf,    // GPU profile frame, renderer event trace
  kNqDebug,   // debug drop / cap, E4, C1a geometry, N0 null-FS ceiling, N3 bit 1, light const, lean stats, split
  kNqCount
};
inline constexpr std::array<const char*, kNqCount> kNqNames{"diag", "nd", "oracle", "shadow", "prof", "debug"};
struct QuietIn {
  bool diag = false, nd = false, oracle = false, shadow = false, prof = false, debug = false;
};
constexpr uint8_t QuietReason(const QuietIn& q) {
  return q.diag     ? uint8_t(kNqDiag)
         : q.nd     ? uint8_t(kNqNd)
         : q.oracle ? uint8_t(kNqOracle)
         : q.shadow ? uint8_t(kNqShadow)
         : q.prof   ? uint8_t(kNqProf)
         : q.debug  ? uint8_t(kNqDebug)
                    : uint8_t(kNqCount);
}
// B (O-CL) runs the production walk; the negative control's victim is skipped there and no DIP merge spans it.
// kNcVictimAll (gta4_quest_c_ocl_nc 1) skips every native draw of B: the single-victim control is blind where the
// largest caster is hidden by others or lies outside the wedge, the whole group much less.
inline constexpr uint32_t kNcVictimAll = UINT32_MAX - 1u;
constexpr bool MergeStopsAt(uint32_t j, uint32_t victim) { return victim == kNcVictimAll || j == victim; }
// D3 (day 6): with gta4_quest_c_ocl_nc 1 NC-T injects the opener's fields into EVERY eligible textured native of
// the sample (nct == kNcVictimAll, eligibility per draw): the single victim was blind on 44 % of the samples (197 /
// 453 PASS: occluded or alpha-equal in the atlas), like the drop control before.
constexpr bool NctHit(uint32_t j, uint32_t nct, bool eligible_j) { return nct == kNcVictimAll ? eligible_j : j == nct; }
// gta4_quest_c_ocl_nc as the O-CL control reads it. 2 / 3 (the S1 control, range 0..3) only with 32768 latched with
// 1024; without it a value the old range 0..1 rejected keeps the last accepted one (rex keeps a cvar's value when a set
// fails its range: the build's 0 at launch, or the 0 / 1 set before), so every gta4_quest_c without 32768 runs the drop
// control exactly as before and never the S1-only branch.
// S2: range 0..4; 4 = kNcAfRec (the G record-window control, ndp_g.h) only with LiveGOn (16384 with 1024 | 8192), 2 / 3
// only with 32768 as before -- every value 0..3 reads exactly as before. S1 range 0..5; 5 = the S1 L-fetch control
// (ShNegOf(5)), like 2 / 3 only with 32768.
// (S1 submit GATHER; ocl_nc 5 on its branch, 6 where 5 is the L-fetch control): range 0..6; 6 = kNcShGather, the gather
// control (B's records gathered from their ring bank shifted by one register), only with 32768 as 2 / 3 / 5 -- every
// value 0..5 reads exactly as before.
inline constexpr uint32_t kNcShGather = 6;
constexpr uint32_t OclNcEffective(uint32_t ocl_nc, uint32_t bits, uint32_t last_ok) {
  return ocl_nc <= 1u || ((ocl_nc <= 3u || ocl_nc == 5u || ocl_nc == kNcShGather) && LiveShOn(bits)) ||
                 (ocl_nc == 4u && (bits & (kBitLive | kBitLiveTex | kBitLiveG)) == (kBitLive | kBitLiveTex | kBitLiveG))
             ? ocl_nc
             : last_ok;
}
// The S1 control's branch: exactly 2, 3, 5 or 6 (S2: 4 is the G control, never an S1 one -- ShNegOf(4) = 0 would make
// the atlas sample's control silently vacuous; 5 = the L-fetch control; 6 = kNcShGather -- B's segments are drawn as
// production draws them, the gather wrote their records shifted; ShNegOf(6) = kShNegGather).
constexpr bool OclNcS1(uint32_t ocl_nc) {
  return ocl_nc == 2u || ocl_nc == 3u || ocl_nc == 5u || ocl_nc == kNcShGather;
}

// The compare words of nd_og_compare.comp (mask depth | stencil): PASS = every pixel compared and equal.
enum OVerdict : uint8_t { kOPass, kODiff, kOInvalid };
inline constexpr std::array<const char*, 3> kOVerdictNames{"PASS", "DIFF", "INVALID"};
constexpr OVerdict OracleVerdict(uint32_t px, uint32_t expected, uint32_t diff_depth, uint32_t diff_stencil) {
  return px != expected || !expected ? kOInvalid : (diff_depth || diff_stencil) ? kODiff : kOPass;
}
// The negative control's victim among a carrier's draws: the one with the most indices (the most likely to leave a
// visible depth difference when it is dropped); ties keep the first.
template <class Counts>
inline uint32_t NcVictim(const Counts& counts, uint32_t n) {
  uint32_t best = 0;
  for (uint32_t i = 1; i < n; ++i)
    if (counts[i] > counts[best]) best = i;
  return best;
}

// ---- C-1 T1 (bit 8192): the binding-walk outcome of a holder (the texture walk's path for it) ----
enum HoldPath : uint8_t {
  kHpInFrame,  // P4a in-frame (the walk's earlier draw with this texset)
  kHpXf,       // P4a cross-frame (static set)
  kHpReuse,    // the walk's in-frame reuse (previous / cached prepared draw with equal inputs)
  kHpMemo,     // the cross-frame binding memo
  kHpFull,     // the full path
  kHpFailed,   // a required binding failed (failed_texture_mask: the draw is refused like an expansion)
  kHpCount
};
inline constexpr std::array<const char*, kHpCount> kHpNames{"in", "xf", "reuse", "memo", "full", "fail"};

// ---- worker window counters (reset after each line) ----
struct LiveW {
  uint64_t frames = 0;                     // assembly frames with bit 1024 latched
  std::array<uint64_t, kLfCount> fb{};     // ... by latch result (kLfLive = live frames)
  uint64_t natives = 0;                    // records not expanded (expansions saved)
  uint64_t openers = 0, carriers = 0;      // groups opened / carriers created
  uint64_t mirrored = 0, mirror_carriers = 0;  // O-CL: joined records also expanded / mirror carriers
  std::array<uint64_t, kLgCount> gate{};   // admitted atlas records refused by a live gate (stay old path)
  uint64_t nat_timed = 0, nat_ns = 0;      // 1 of 64 native appends (decision + list append + retain-lite)
  uint64_t exp_timed = 0, exp_ns = 0;      // 1 of 64 old-path expansions of the same frames (expansion..retain)
  // C-1 T1 (bit 8192; the c1tex-w line, LiveTexWLine)
  uint64_t tex_frames = 0;                 // live frames with bit 8192 latched
  uint64_t adm_ps = 0;                     // VS+PS records into shadow-map targets admitted as atlas casters (gate 5)
  uint64_t tex_natives = 0, ps_natives = 0;  // native draws appended with kFlagTexBind / with a pixel shader
  uint64_t prot = 0;                       // native draws whose texset went through the retain protection
  uint64_t prot_chk = 0, prot_bad = 0;     // mirrored records: the native's protection set vs the expansion's (must 0)
};
// ---- recorder window counters (reset after each line) ----
struct LiveR {
  uint64_t frames = 0, carriers = 0, mirror_carriers = 0;
  uint64_t draws = 0;                      // native draws reached
  uint64_t fast = 0;                       // recorded by the fast path (vkCmdDrawIndexed issued)
  uint64_t merged = 0;                     // of them, merged into the previous native draw (one vkCmdDrawIndexed)
  std::array<uint64_t, kSlowCount> slow{};
  std::array<uint64_t, kSkCount> skip{};
  uint64_t fail = 0;                       // RecordIndexedPrimitive refused a fast draw (the old path fails it too)
  uint64_t ring_fb = 0;                    // fresh constant versions (the ring copy was not this frame's)
  uint64_t fast_timed = 0, fast_ns = 0;    // 1 of 16 fast native draws (view + hooks + record + claims)
  uint64_t leg_timed = 0, leg_ns = 0;      // 1 of 16 old-path atlas DIP iterations of the same frames
  uint64_t slow_timed = 0, slow_ns = 0;    // 1 of 16 slow native draws (the old loop body with the view)
  std::array<uint64_t, kNqCount> noquiet{};  // frames with native draws whose fast path was off, by first reason
  uint64_t o_samples = 0, o_pass = 0, o_diff = 0, o_invalid = 0, o_draws = 0, o_nc = 0;
  std::array<uint64_t, kOsCount> o_skip{};
  // C-1 T1 (bit 8192; the c1tex-r line, LiveTexRLine)
  uint64_t tex_draws = 0, ps_draws = 0;    // native draws reached with kFlagTexBind / with a pixel shader
  uint64_t holders = 0;                    // binding holders built by the texture walk (PFT, at the carriers)
  uint64_t src_copy = 0;                   // native draws whose source is the previous native draw's holder
  std::array<uint64_t, kHpCount> hold_path{};  // the holders' binding-walk outcomes
  uint64_t hold_forced = 0;                // holders of odd O-CL samples forced onto the full path
  uint64_t fail_hold = 0;                  // a textured native draw without a binding source (must 0)
  uint64_t tex_fail = 0;                   // ... whose source has no prepared bindings (must 0; slow_bind)
  uint64_t slow_bind = 0;                  // native draws sent through the old body for their bindings (kSlowBind)
  uint64_t o_tex = 0, o_tex_odd = 0;       // O-CL samples with >= 1 textured native draw (odd: forced full path)
  uint64_t o_tex_pass = 0, o_tex_diff = 0, o_ps = 0;
  uint64_t field_chk = 0, field_bad = 0;   // the field side check: native source vs its mirrored expansion
  uint64_t nct_inj = 0, nct_pass = 0, nct_diff = 0, nct_even_diff = 0;  // NC-T (4096 | 8192): opener fields on the victim
};
// The texture walk's (PFT) T1 counters of ONE recorded frame: PFT runs before RecordNativeFrame, whose
// NdpLiveRecorderFrame logs and resets the window; counting into LiveR directly put a frame's holders / hold paths in
// the window before its frames, and the cached-backend replay (PFT called again) counted them twice. Zeroed at every
// PFT entry (NdpPftBegin: only the call that returns counts), added to the window after NdpLiveRecorderFrame's reset.
struct PftCounts {
  uint64_t holders = 0;
  std::array<uint64_t, kHpCount> hold_path{};
  uint64_t hold_forced = 0;
  void AddTo(LiveR& r) const {
    r.holders += holders;
    for (size_t i = 0; i < kHpCount; ++i) r.hold_path[i] += hold_path[i];
    r.hold_forced += hold_forced;
  }
  bool Any() const {
    if (holders || hold_forced) return true;
    for (uint64_t v : hold_path)
      if (v) return true;
    return false;
  }
};

inline std::string LiveWLine(const LiveW& w, uint32_t bits) {
  const double f = w.frames ? double(w.frames) : 1.0;
  const double live = w.fb[kLfLive] ? double(w.fb[kLfLive]) : 1.0;
  char buf[1024];
  size_t n = 0;
  const auto put = [&](const char* fmt, auto... args) {
    if (n >= sizeof(buf)) return;
    const int k = std::snprintf(buf + n, sizeof(buf) - n, fmt, args...);
    if (k > 0) n = (n + size_t(k) < sizeof(buf)) ? n + size_t(k) : sizeof(buf) - 1;
  };
  put("GTA4C c1live-w b=%u frames=%llu live_pf=%.3f fb[", bits, (unsigned long long)w.frames,
      double(w.fb[kLfLive]) / f);
  for (size_t i = 1; i < kLfCount; ++i) put("%s%s", i > 1 ? "," : "", kLfNames[i]);
  put("%s", "]=");
  for (size_t i = 1; i < kLfCount; ++i) put("%s%llu", i > 1 ? "," : "", (unsigned long long)w.fb[i]);
  put(" native_pf=%.1f openers_pf=%.2f carriers_pf=%.2f mirrored=%llu mirror_carriers=%llu gate[", double(w.natives) / live,
      double(w.openers) / live, double(w.carriers) / live, (unsigned long long)w.mirrored,
      (unsigned long long)w.mirror_carriers);
  for (size_t i = 1; i < kLgCount; ++i) put("%s%s", i > 1 ? "," : "", kLgNames[i]);
  put("%s", "]=");
  for (size_t i = 1; i < kLgCount; ++i) put("%s%.2f", i > 1 ? "," : "", double(w.gate[i]) / live);
  const auto avg = [](uint64_t ns, uint64_t k) { return k ? double(ns) / double(k) : 0.0; };
  put(" nat_ns=%.0f nat_timed=%llu exp_ns=%.0f exp_timed=%llu saved=%llu", avg(w.nat_ns, w.nat_timed),
      (unsigned long long)w.nat_timed, avg(w.exp_ns, w.exp_timed), (unsigned long long)w.exp_timed,
      (unsigned long long)w.natives);
  return std::string(buf, n);
}

// The recorder window's verdict: OFF (no live bit), LIVE_FAIL (a stale record or a refused fast draw), the O-CL
// verdicts while bit 2048 is latched (O_FAIL any DIFF, O_PASS, NC_OK / NC_FAIL with bit 4096: a PASS sample is a
// control that did not trip, O_VACUOUS none compared), LIVE_OK (native draws recorded), LIVE_IDLE (none reached).
inline const char* LiveVerdict(const LiveR& r, uint32_t bits) {
  if (!(bits & kBitLive)) return "OFF";
  if (r.skip[kSkStale] || r.fail) return "LIVE_FAIL";
  if (bits & kBitLiveOracle) {
    if (bits & kBitLiveNeg) return r.o_pass ? "NC_FAIL" : r.o_diff ? "NC_OK" : "O_VACUOUS";
    return r.o_diff ? "O_FAIL" : r.o_pass ? "O_PASS" : "O_VACUOUS";
  }
  return r.draws ? "LIVE_OK" : "LIVE_IDLE";
}

inline std::string LiveRLine(const LiveR& r, uint32_t bits) {
  const double f = r.frames ? double(r.frames) : 1.0;
  char buf[1536];
  size_t n = 0;
  const auto put = [&](const char* fmt, auto... args) {
    if (n >= sizeof(buf)) return;
    const int k = std::snprintf(buf + n, sizeof(buf) - n, fmt, args...);
    if (k > 0) n = (n + size_t(k) < sizeof(buf)) ? n + size_t(k) : sizeof(buf) - 1;
  };
  uint64_t slow = 0;
  for (uint64_t v : r.slow) slow += v;
  put("GTA4C c1live-r b=%u frames=%llu carriers_pf=%.2f native_draws_pf=%.1f fast_pf=%.1f slow_pf=%.2f merged_pf=%.2f",
      bits, (unsigned long long)r.frames, double(r.carriers) / f, double(r.draws) / f, double(r.fast) / f,
      double(slow) / f, double(r.merged) / f);
  put("%s", " slow[");
  for (size_t i = 0; i < kSlowCount; ++i) put("%s%s", i ? "," : "", kSlowNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kSlowCount; ++i) put("%s%llu", i ? "," : "", (unsigned long long)r.slow[i]);
  put("%s", " skip[");
  for (size_t i = 0; i < kSkCount; ++i) put("%s%s", i ? "," : "", kSkNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kSkCount; ++i) put("%s%llu", i ? "," : "", (unsigned long long)r.skip[i]);
  put("%s", " noquiet[");
  for (size_t i = 0; i < kNqCount; ++i) put("%s%s", i ? "," : "", kNqNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kNqCount; ++i) put("%s%llu", i ? "," : "", (unsigned long long)r.noquiet[i]);
  const auto avg = [](uint64_t ns, uint64_t k) { return k ? double(ns) / double(k) : 0.0; };
  put(" fail=%llu ring_fb=%llu rec_ns_native=%.0f native_timed=%llu rec_ns_legacy=%.0f legacy_timed=%llu",
      (unsigned long long)r.fail, (unsigned long long)r.ring_fb, avg(r.fast_ns, r.fast_timed),
      (unsigned long long)r.fast_timed, avg(r.leg_ns, r.leg_timed), (unsigned long long)r.leg_timed);
  put(" rec_ns_slow=%.0f slow_timed=%llu", avg(r.slow_ns, r.slow_timed), (unsigned long long)r.slow_timed);
  put(" o_samples=%llu o_pass=%llu o_diff=%llu o_invalid=%llu o_draws=%llu o_nc=%llu mirror_carriers=%llu o_skip[",
      (unsigned long long)r.o_samples, (unsigned long long)r.o_pass, (unsigned long long)r.o_diff,
      (unsigned long long)r.o_invalid, (unsigned long long)r.o_draws, (unsigned long long)r.o_nc,
      (unsigned long long)r.mirror_carriers);
  for (size_t i = 0; i < kOsCount; ++i) put("%s%s", i ? "," : "", kOsNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kOsCount; ++i) put("%s%llu", i ? "," : "", (unsigned long long)r.o_skip[i]);
  put(" verdict=%s", LiveVerdict(r, bits));
  return std::string(buf, n);
}

// ---- C-1 T1 (bit 8192): the c1tex-w / c1tex-r lines (separate lines: the c1live-w / c1live-r formats are golden,
// shared with run_validate C_LIVE_W_GOLDEN / C_LIVE_R_GOLDEN). Logged next to the c1live lines while 8192 is latched
// with 1024; keys parsed by quest/tools/m49/run_validate.py (parse_c_tex) and c_summary.py. ----
inline std::string LiveTexWLine(const LiveW& w, uint32_t bits) {
  const double live = w.fb[kLfLive] ? double(w.fb[kLfLive]) : 1.0;
  char buf[512];
  const int k = std::snprintf(
      buf, sizeof(buf),
      "GTA4C c1tex-w b=%u frames=%llu tex_frames=%llu adm_ps_pf=%.2f tex_natives_pf=%.2f ps_natives_pf=%.2f prot=%llu "
      "prot_chk=%llu prot_bad=%llu",
      bits, (unsigned long long)w.frames, (unsigned long long)w.tex_frames, double(w.adm_ps) / live,
      double(w.tex_natives) / live, double(w.ps_natives) / live, (unsigned long long)w.prot,
      (unsigned long long)w.prot_chk, (unsigned long long)w.prot_bad);
  return std::string(buf, k > 0 ? std::min(size_t(k), sizeof(buf) - 1) : 0);
}
// The T1 verdict of a recorder window: TEX_FAIL on any must-zero (a draw without / with a failed binding source, a field
// difference against the mirrored expansion), NC-T verdicts with 4096 (NCT_FAIL: < 95 % of the window's compared
// NC-T samples DIFF, NctBlind -- the validator's rule; a single legitimately passing sample no longer fails a window),
// TEX_OK (textured native draws recorded), TEX_IDLE (none reached).
inline const char* LiveTexVerdict(const LiveR& r, uint32_t bits) {
  if (!LiveTexOn(bits)) return "OFF";
  if (r.fail_hold || r.tex_fail || r.slow_bind || r.field_bad) return "TEX_FAIL";
  if ((bits & kBitLiveOracle) && (bits & kBitLiveNeg) && r.nct_inj)
    return NctBlind(r.nct_pass, r.nct_diff) ? "NCT_FAIL" : "NCT_OK";
  return r.tex_draws ? "TEX_OK" : "TEX_IDLE";
}
inline std::string LiveTexRLine(const LiveR& r, uint32_t bits) {
  const double f = r.frames ? double(r.frames) : 1.0;
  char buf[1024];
  size_t n = 0;
  const auto put = [&](const char* fmt, auto... args) {
    if (n >= sizeof(buf)) return;
    const int k = std::snprintf(buf + n, sizeof(buf) - n, fmt, args...);
    if (k > 0) n = (n + size_t(k) < sizeof(buf)) ? n + size_t(k) : sizeof(buf) - 1;
  };
  put("GTA4C c1tex-r b=%u frames=%llu tex_pf=%.1f ps_pf=%.1f holders_pf=%.2f src_copy_pf=%.1f hold[", bits,
      (unsigned long long)r.frames, double(r.tex_draws) / f, double(r.ps_draws) / f, double(r.holders) / f,
      double(r.src_copy) / f);
  for (size_t i = 0; i < kHpCount; ++i) put("%s%s", i ? "," : "", kHpNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kHpCount; ++i) put("%s%llu", i ? "," : "", (unsigned long long)r.hold_path[i]);
  put(" hold_forced=%llu fail_hold=%llu tex_fail=%llu slow_bind=%llu", (unsigned long long)r.hold_forced,
      (unsigned long long)r.fail_hold, (unsigned long long)r.tex_fail, (unsigned long long)r.slow_bind);
  put(" ocl_tex=%llu ocl_tex_odd=%llu ocl_tex_pass=%llu ocl_tex_diff=%llu ocl_ps=%llu field_chk=%llu field_bad=%llu",
      (unsigned long long)r.o_tex, (unsigned long long)r.o_tex_odd, (unsigned long long)r.o_tex_pass,
      (unsigned long long)r.o_tex_diff, (unsigned long long)r.o_ps, (unsigned long long)r.field_chk,
      (unsigned long long)r.field_bad);
  put(" nc_t_inj=%llu nc_t_pass=%llu nc_t_diff=%llu nc_t_even_diff=%llu", (unsigned long long)r.nct_inj,
      (unsigned long long)r.nct_pass, (unsigned long long)r.nct_diff, (unsigned long long)r.nct_even_diff);
  put(" verdict=%s", LiveTexVerdict(r, bits));
  return std::string(buf, n);
}

// ---- S1 (bit 32768 with 1024): the c1sh line ----
// Why a recorded frame with 32768 latched (and native carriers) does not run S1 (the frame's natives stay singles).
enum ShOff : uint8_t {
  kShOffQuiet,    // not a quiet frame: every native goes slow, nothing to defer
  kShOffBlock,    // no A-full block frame (gta4_quest_nd_runs 0: no feed, no block cache)
  kShOffAdmit,    // the SH3 shadow scope is not admitted (gta4_quest_nd_sh bit 8, held / night, live path, lean bits)
  kShOffMp,       // no member-pipeline frame (nd_af_mp_frame_: window layout / runs window off)
  kShOffLayout,   // no nd pipeline / set layout
  kShOffOracle,   // an O-SH period is set (gta4_quest_sh_oracle: its block entries are per command)
  kShOffMasks,    // the R7 NdCmd masks are not produced (g_quest_nd_masks_wanted)
  kShOffObjects,  // the S1 window buffer / sets / pre-command buffer could not be made
  kShOffCount
};
inline constexpr std::array<const char*, kShOffCount> kShOffNames{"quiet",  "block",  "admit", "mp",
                                                                  "layout", "oracle", "masks", "objects"};
// Why a native draw that reached the deferral point was not deferred as a segment member (it is drawn as a single).
enum ShWhy : uint8_t {
  kShWhyHead,     // no valid head since the last flush (or the previous native is not the chain's last element)
  kShWhyCls,      // not class K (NdAfRunClass), or not a blockable draw (prim, restart, index32, range)
  kShWhyRing,     // not ring constants of this recording (ring_fb): the record copy needs the ring bytes
  kShWhyTex,      // kFlagTexBind / kFlagVsTex: T1 casters stay singles (members and heads)
  kShWhyLink,     // NdRunLinkFail(chain last, this) != ok (target, core, family, vs, ps, page, shared)
  kShWhyRecGap,   // the record is not the chain last's record + 1 in the same arena slot / lean frame
  kShWhyMasks,    // no valid NdCmd masks on either side (kNdLinkMask)
  kShWhyPipe,     // another stock pipeline than the head's (explicit GetOrCreateDrawPipeline equality)
  kShWhyStream,   // not exactly the head's vertex stream / ID binding
  kShWhyStride,   // the block's stride is not the compact span (first member) / the run's
  kShWhyNoBlock,  // the member key is in no cached block (NdAfPositionOfKey)
  kShWhyIcount,   // the block's index count is not the draw's, or q / j out of range
  kShWhyStencil,  // the stencil masks / references are not representable
  kShWhyRegs,     // the head's family record is not R = 12 VS registers (L_ps / L_sh slots) or not a ready shadow family
  kShWhyCap,      // the frame slot's window buffer is full
  kShWhyVictim,   // O-CL B on an S1 frame: a drop-control victim (gta4_quest_c_ocl_nc 0 / 1; B's other refusals are
                  // not counted in why[]: the walk counts the real atlas only)
  // F1 (always on with 32768): the bytes a member would read from the head's banks, compared byte for byte
  kShWhyPsBank,   // its PS ring bank differs from the head's in a group the PS reads (or reads past the head's upload)
  kShWhyShBank,   // its shared block outside the unread index / LOD arrays differs from the head's (bytes rest)
  // L (gta4_quest_c_sh_cost bit 128): the previous single headed no chain because the peek proved this native cannot
  // continue it -- its VS / PS object, primitive or declaration content differs (link item 2, core: today's `link`
  // core; a non-list primitive: today's `cls`). The peek's gap / ring / tex reasons keep their own names, and
  // NdpShTryDefer replays its own earlier tests first (ring, tex, class, draw checks: cls; the target: link), so
  // `lone` is exactly a refusal the reference arm names at link item 2.
  kShWhyLone,
  kShWhyCount
};
inline constexpr std::array<const char*, kShWhyCount> kShWhyNames{
    "head",   "cls",     "ring",   "tex",     "link", "rec_gap", "masks",  "pipe",   "stream",
    "stride", "noblock", "icount", "stencil", "regs", "cap",     "victim", "psbank", "shbank", "lone"};
// (report section 4 'Verify in the same run'): the parts of a timed single (1 of 16 natives of the fast path that are
// drawn as singles on an S1 frame) and of a timed accepted deferral, and the link refusals by item. The single's parts
// are disjoint: refuse = NdpShTryDefer's refusal, flush = NdpShFlush, feed = everything from the flush to the end of
// NdpShBeforeSingle (a pending clear's begin, the merge scan, the feed entry), rip = RecordIndexedPrimitive WITHOUT
// NdpShAtDraw's part, atdraw = NdpShAtDraw (called inside RecordIndexedPrimitive).
enum ShSinglePart : uint8_t { kShSpRefuse, kShSpFlush, kShSpFeed, kShSpRip, kShSpAtDraw, kShSpCount };
inline constexpr std::array<const char*, kShSpCount> kShSpNames{"refuse", "flush", "feed", "rip", "atdraw"};
enum ShDeferPart : uint8_t { kShDpFacts, kShDpShared, kShDpPipe, kShDpKey, kShDpPlace, kShDpCount };
inline constexpr std::array<const char*, kShDpCount> kShDpNames{"facts", "shared", "pipe", "key", "place"};
// NdRunLinkFail's afull_x refusals (nd_masks.inc NdLinkFail) as the histogram counts them (mask: kShWhyMasks too)
enum ShLinkItem : uint8_t {
  kShLkTarget,
  kShLkCore,
  kShLkFamily,
  kShLkMask,
  kShLkVs,
  kShLkPs,
  kShLkBetween,
  kShLkPage,
  kShLkShared,
  kShLkOther,
  kShLkCount
};
inline constexpr std::array<const char*, kShLkCount> kShLkNames{"target", "core", "family", "mask",   "vs",
                                                                "ps",     "between", "page", "shared", "other"};
// nd_masks.inc NdLinkFail codes (ok 0, target 1, core 2, exact 3, family 4, mask 5, vs 6, tex_ps 7, ps 8, between 9,
// page 10, shared 11, break 12) -> the histogram's item (ndp_sh_tests pins it against the enum's order).
constexpr uint8_t ShLinkItemOf(uint8_t nd_link_fail) {
  switch (nd_link_fail) {
    case 1: return kShLkTarget;
    case 2: return kShLkCore;
    case 4: return kShLkFamily;
    case 5: return kShLkMask;
    case 6: return kShLkVs;
    case 8: return kShLkPs;
    case 9: return kShLkBetween;
    case 10: return kShLkPage;
    case 11: return kShLkShared;
    default: return kShLkOther;
  }
}
// gta4_quest_c_sh_cost (report section 4): the recorder-cost items, one bit each (A..G and M on earlier; the default
// is kShCostDefault = round 2 | L1 | GATHER; 0 = the code path). None changes what is drawn; F drops redundant state
// commands only.
enum ShCostBit : uint32_t {
  kShCostA = 1u,    // A: the refused native's facts / run class reused by its single (no second facts computation)
  kShCostB = 2u,    // B: the shared rest only when link items 1-7 passed
  kShCostC = 4u,    // C: the shared-rest memo (exact input identity, R113R8Gather's words; 1-of-16 recompute)
  kShCostD = 8u,    // D: the member's stock pipeline from the chain's memo (equal draw key; 1-of-16 lookup)
  kShCostE = 16u,   // E: the feed run's end at a deferral only while a run is open
  kShCostF = 32u,   // F: flush scratch vectors, the head's stencil seeds the segment loop, partial state invalidation
  kShCostG = 64u,   // G: S1's built key from the feed (1-of-16 recomputed)
  // (S1 cost round 2): L / K / W / V change the command stream (A/B knobs, off before, on since); M answers exactly as
  // the code it short-cuts (on; 1 of 16 recomputed, pos_bad 0).
  kShCostL = 128u,   // L: the lone peek -- a single whose next native provably cannot continue it heads no chain (no
                     //    head capture, no S1, no feed entry while the feed has no open run); a fed single without
                     //    the refusal's facts gets them memoised (A2)
  kShCostK = 256u,   // K: after a flush the state cache keeps the dynamic trackers (the member pipeline is all-dynamic)
  kShCostW = 512u,   // W: the windows' zero fills and headers as one staging copy (the same bytes; host test)
  kShCostV = 1024u,  // V: link item 4 (vs) refuses no member: it opens a fresh window (its own prefix; vs_fresh)
  kShCostM = 2048u,  // M: a member continuing its chain's block reuses the chain's block pointer (no map lookups)
  // (S1 cost round 3): A/B knobs (L1, L4 off). Both convert link item 2 (core) when the cores differ only in the vertex
  // declaration / strides (the core without them is the chain's), and a member whose stock pipeline is not the head's:
  kShCostL1 = 4096u,  // L1: drawn with the head's member pipeline when proven equivalent -- the stock pipeline keys equal
                      //     outside the vertex fields and the member vertex input state (GetOrCreatePipeline's own build
                      //     + the compact span transform) equal, word for word
  kShCostL4 = 8192u,  // L4: drawn with its OWN member pipeline (its stock pipeline's ready R = 12 shadow family member),
                      //     bound at the flush where it changes: a foreign single no longer ends the chain (resume)
  // the record-window copies of NdpShRecordInto as ONE compute dispatch (quest/ndp/ndp_sh_gather.comp, uint words), the
  // fills and headers written by the host; the same window bytes (host-proven; byte check ga_chk / ga_bad on the
  // device). On by default. It gathers whatever records the chains placed -- with L1 / L4 too (every bit live, nothing
  // masked).
  kShCostGa = 16384u,                                    // GATHER
  kShCostAll = 4095u | kShCostL1 | kShCostL4 | kShCostGa,  // (32767)
  kShCostRound2 = 4095u,            // A..M: the cvar's old range
  kShCostDefault = kShCostRound2 | kShCostL1 | kShCostGa,  // the cvar default (24575; no L4)
  kShCostDefault2175 = 127u | kShCostM  // the default earlier (2175; the c1sh / c1sh2 goldens' cost)
};
// why an L1 / L4 conversion was refused (c1sh2 l_why[...]; the native stays a single as before: why[] `link` for
// `core`, `pipe` for the rest, `stride` for L4's own stride)
enum ShLWhy : uint8_t {
  kShLwCore,    // link item 2: the cores differ beyond the declaration / strides (another VS / PS / fixed state / prim)
  kShLwPlain,   // the pipeline lookup has a special path (NdpShPipePlain false: a variant pipeline, a census)
  kShLwKey,     // L1: the stock pipeline keys differ outside the vertex fields (or a key is not in the pipeline cache)
  kShLwVi,      // L1: the member vertex input states differ (or one cannot be built)
  kShLwEntry,   // L4: no ready R = 12 shadow-family member pipeline of its own stock pipeline
  kShLwStride,  // L4: the block's stride is not its own compact span
  kShLwCount
};
inline constexpr std::array<const char*, kShLwCount> kShLwNames{"core", "plain", "key", "vi", "entry", "stride"};
// (the S1 drop control, gta4_quest_c_ocl_nc 3). the control is JUDGED over every injected sample (one change per
// experiment: the largest-member victim is the fix, the >= 99 % rule over all samples stays). The samples with fewer
// than kShNcMinSegs changed segments -- counted BEFORE the L4 split (ShPreSegOf), so the population does not depend on
// the L bits -- are only reported (c1sh2 nc_small_*, and nc_gated = the verdict without them, never a pass condition).
// N = 3 is NC-T's C_NCT_MIN_INJ: the old last-member control was 98.93 % >= 3 (fails) and 99.02 % >= 4.
inline constexpr uint64_t kShNcMinSegs = 3;
// GATHER: why a frame whose cost has kShCostGa took the copy path (counted per committed frame on c1sh2)
enum ShGaFallback : uint8_t {
  kShGaFbBda,    // no device address / mapping of the ring or the slot's window buffer
  kShGaFbPipe,   // the gather pipeline is missing (header placeholder, module / pipeline creation refused)
  kShGaFbTable,  // the slot's op table / timestamp objects could not be made
  kShGaFbUnal,   // a copy region breaks the 4-byte alignment precondition (src / dst / size % 4; ga_unal must 0)
  kShGaFbSize,   // a copy region of 0 B or more than 4096 B (the shader's fixed 16 x 64 words; ga_unal must 0)
  kShGaFbRange,  // a copy region outside the ring or the window area
  kShGaFbOps,    // more ops than the table holds (kShGaMaxOps)
  kShGaFbTrip,   // the GPU-time trip fired (an earlier gather frame took > kShGaTripNs): copies for the session
  kShGaFbFix5,   // gta4_quest_c_sh_fix 4 (F5: the CPU writes the windows) wins
  kShGaFbCount
};
inline constexpr std::array<const char*, kShGaFbCount> kShGaFbNames{"bda",   "pipe", "table", "unal", "size",
                                                                    "range", "ops",  "trip",  "fix5"};
// L: why the peek (NdpShBeforeSingle) found that the next native cannot continue a single's chain, in the order
// NdpShTryDefer would refuse it (Continues, ring, tex, then link item 2's parts the NdpDraw carries)
enum ShPeek : uint8_t { kShPkAbsent, kShPkGap, kShPkRing, kShPkTex, kShPkVs, kShPkPs, kShPkPrim, kShPkDecl, kShPkCount };
inline constexpr std::array<const char*, kShPkCount> kShPkNames{"absent", "gap", "ring", "tex",
                                                               "vs",     "ps",  "prim", "decl"};
// D-core (gta4_quest_c_sh_diag bit 2): the first part of link item 2 (nd_masks.inc NdFactsCoreHashOf) that differs
// between the chain's last element and a native refused as `core` (quest/ndp/ndp_sh.h ShCorePartsOf; `none`: every
// part equal although the cores differ -- must 0: the split would miss a field)
enum ShCorePart : uint8_t {
  kShCpVs, kShCpPs, kShCpDecl, kShCpStride, kShCpPrim, kShCpCull, kShCpVpSc, kShCpBias, kShCpDepth, kShCpStencil,
  kShCpBlend, kShCpOther, kShCpNone, kShCpCount
};
inline constexpr std::array<const char*, kShCpCount> kShCpNames{"vs",   "ps",    "decl",  "stride", "prim",
                                                               "cull", "vpsc",  "bias",  "depth",  "stencil",
                                                               "blend", "other", "none"};
inline constexpr uint32_t kShRejoin = 4;  // D-core: a core refusal equal (target, core) to one of the last 4 chains'
// the round-2 counters (the c1sh2 line, logged right after c1sh for the same window; kept off the c1sh line so its
// worst case stays inside one logcat entry)
struct LiveS2 {
  std::array<uint64_t, kShPkCount> peek{};  // L: singles the peek kept from heading a chain, by reason
  uint64_t peek_chk = 0, peek_bad = 0;      // L: 1 of 16 peeked singles headed anyway / ... whose next native joined
  uint64_t feed_skip = 0, a2 = 0;           // L: peeked singles not fed (no open run) / feeds given memoised facts
  uint64_t vs_fresh = 0;                    // V: placed members a link item 4 refusal would have left single
  uint64_t pos_hit = 0, pos_chk = 0, pos_bad = 0;  // M: chain-block hits / 1-of-16 NdAfPositionOfKey rechecks / misses
  uint64_t k_keep = 0;                      // K: flushes that left the dynamic trackers valid
  uint64_t w_frames = 0, w_regions = 0;     // W: frames whose fills / headers went as one staging copy / its regions
                                            // (counted once their pre-command buffer ended, as copy_bytes)
  std::array<uint64_t, kShCpCount> core_why{};  // D-core (diag bit 2)
  std::array<uint64_t, kShRejoin> rejoin{};     // D-core: ... equal to the chain 1..4 before the current one
  uint64_t core_m = 0;                      // D-core: refusals whose cores differ only in declaration / strides (L1)
  // a timed single's RecordIndexedPrimitive (1 of 16), after a flush that drew segments / without one
  uint64_t rip_fl_ns = 0, rip_fl_timed = 0, rip_nf_ns = 0, rip_nf_timed = 0;
  // (appended to c1sh2): probed singles that captured a head (probe_head / peek_chk = the share of peeked singles
  // that would have headed a chain); M rechecks on B walks (pos_bad counts both); NdpShRecordInto calls whose
  // pre-command buffer ended (rec_frames: frames with window work), of them with W on and fills / headers to write
  // (w_want: w_frames must equal it), and its whole time (rec_ns over rec_timed: every call with
  // gta4_quest_cpu_buckets >= 1; submit-time S1 work outside every per-native timer, c_summary's net_sub)
  uint64_t probe_head = 0, pos_chk_b = 0;
  uint64_t rec_frames = 0, w_want = 0, rec_ns = 0, rec_timed = 0;
  // (L1 / L4; appended to c1sh2). Conversions (placed members, not B): l1 = drawn with the head's member pipeline
  // proven equivalent, l4 = with their own member pipeline, l_link = link item 2 converted (the cores differ only in
  // the declaration / strides; such a member is l1 or l4 too, or its stock pipeline is the head's), l_sw =
  // member-pipeline binds after a flush's first (L4 runs). Refusals by reason (ShLWhy). Must-zeros: l_bad (1 of 16 L1
  // equivalence answers recomputed from scratch on both sides -- the member's and the head's key re-found in the cache
  // by value, the plain / shader / declaration checks redone, the stripped key and the vertex input rebuilt), l_cp_bad
  // (a link item 2 conversion whose D-core parts are not declaration / strides only; D-core laps). l_ns /
  // l_timed: the L work of 1-of-16 timed deferrals. O-CL: samples whose B drew >= 1 L member (o_s1_l, by verdict); the
  // S1 control's injected samples that changed >= 1 L1 / L4 member (nc_l_inj; a drop / a shifted fetch counts only when
  // its victim is one), its injected samples with fewer than kShNcMinSegs changed pre-split segments by verdict
  // (nc_small_*: reported; judged like every other sample, only nc_gated leaves them out).
  uint64_t l1 = 0, l4 = 0, l_link = 0, l_sw = 0;
  std::array<uint64_t, kShLwCount> l_why{};
  uint64_t l_chk = 0, l_bad = 0, l_cp_bad = 0, l_ns = 0, l_timed = 0;
  uint64_t o_s1_l = 0, o_s1_l_pass = 0, o_s1_l_diff = 0, nc_l_inj = 0, nc_small_pass = 0, nc_small_diff = 0;
  // (appended to c1sh2). F5: O-CL samples whose B drew >= 1 L1 member / >= 1 L4 member (a multi-pipeline
  // flush: an L4 member always has its own pipeline) by verdict. F2 / F6: the S1 control's injected samples that changed
  // >= 1 L1 / L4 MEMBER (the k shift: every member of a changed segment; the drop / the shifted fetch: the victim only --
  // nc_l_inj above now counts the same, any kind). F8: stock pipelines first seen by L1 (StockInfoOf misses: the reverse
  // index lookup + the vertex input build). F7: timed (1 of 16) flushes with L4 runs and their whole time.
  uint64_t o_s1_l1 = 0, o_s1_l1_pass = 0, o_s1_l1_diff = 0, o_s1_l4 = 0, o_s1_l4_pass = 0, o_s1_l4_diff = 0;
  uint64_t nc_l1_inj = 0, nc_l4_inj = 0, l_new = 0, l4_fl_ns = 0, l4_fl_timed = 0;
  // GATHER (cost bit 16384; appended to c1sh2): committed frames that wanted it (the bit latched, window work) / that
  // gathered; their ops (= copy regions: records + prefixes), words, host-written bytes (fills + headers); fallbacks by
  // reason (frames); unaligned / oversized copy regions seen (must 0); the byte check of gathered and host-written
  // ranges once the slot's submission completed (chk / bad: bad must 0; skip: its timestamps were not available, so the
  // frame may never have run); the gather control (gta4_quest_c_ocl_nc 6, O-CL B): records gathered shifted, vacuous
  // ones (the shifted bytes equal the real: not shifted), their checks / catches (must be equal), frames whose shift a
  // fallback voided; NdpShRecordInto's time on gather frames; the dispatch's GPU time (timestamps, mean / max) and the
  // trip.
  uint64_t ga_want = 0, ga_frames = 0, ga_ops = 0, ga_words = 0, ga_host_bytes = 0;
  std::array<uint64_t, kShGaFbCount> ga_fb{};
  uint64_t ga_unal = 0, ga_chk = 0, ga_bad = 0, ga_chk_skip = 0;
  uint64_t ga_nc_ops = 0, ga_nc_vac = 0, ga_nc_chk = 0, ga_nc_bad = 0, ga_nc_void = 0;
  uint64_t ga_rec_ns = 0, ga_rec_timed = 0, ga_gpu_ns = 0, ga_gpu_timed = 0, ga_gpu_max_ns = 0, ga_trip = 0;
  // the gathered ops among the checks (ga_chk / ga_bad count them with the host-written fills and headers), committed
  // buffers whose frame never reached vkQueueSubmit (their readback dropped: ga_chk_skip), the byte check's own CPU
  // (expectation hashing at the submit + the slot's readback; kept out of ga_rec_ns, published here: per gather frame,
  // and its timed events), and the one-time creation of the gather objects (pipeline compile, tables, query pools) on
  // the recorder.
  uint64_t ga_chk_ops = 0, ga_bad_ops = 0, ga_unsub = 0, ga_chk_ns = 0, ga_chk_timed = 0, ga_obj_ns = 0;
};
// The recorder window of S1 (reset after each line).
struct LiveS {
  uint64_t frames = 0;                    // recorded frames with 32768 latched and native carriers
  uint64_t s1_frames = 0;                 // ... that ran S1
  std::array<uint64_t, kShOffCount> off{};
  uint64_t members = 0;                   // natives drawn as segment members (heads placed in segments included, S1)
  uint64_t segments = 0, seg2 = 0;        // segments issued / of them with >= 2 members
  uint64_t singles = 0;                   // natives of S1 frames drawn as singles (RecordIndexedPrimitive)
  uint64_t heads = 0;                     // flushes that drew >= 1 deferred member (ShHeadMerged: an S1 head-only
                                          // segment is in runs / head_seg, not here)
  uint64_t head_seg = 0;                  // S1: heads drawn inside their segment (their own vkCmdDrawIndexed skipped)
  uint64_t runs = 0;                      // flushes that issued >= 1 segment
  uint64_t lone = 0;                      // singles that headed no chain (open question 5)
  std::array<uint64_t, kShWhyCount> why{};
  uint64_t copy_bytes = 0, windows = 0;   // GPU copy / fill / header bytes of the record windows; windows opened
                                          // (counted once their pre-command buffer ended: NdpShRecordCommitted)
  uint64_t fed = 0;                       // natives fed to the title-order block feed (singles)
  uint64_t built_bytes = 0;               // block bytes the feed built on S1 frames
  // must-zero
  uint64_t issue_fail = 0;                // a flush drew fewer members than it deferred (window set / block missing)
  uint64_t key_bad = 0;                   // a fed single's predicted member key != the feed's own (NoteSources)
  uint64_t s1_lost = 0;                   // deferred members whose window copies never reached a pre-command buffer
  uint64_t head_x = 0;                    // a flush found its head state stale (an emitter slipped in unflushed)
  uint64_t a_members = 0;                 // SH3 members issued inside an O-CL path-A range (A must be pure singles)
  uint64_t key_chk = 0;                   // fed singles whose key was compared
  // CPU (1 of 16, gta4_quest_cpu_buckets >= 1)
  uint64_t defer_timed = 0, defer_ns = 0, flush_timed = 0, flush_ns = 0;
  // O-CL (bit 2048): samples whose B drew S1 segments (>= 1 / one of >= 2 members), their members / segments, verdicts
  uint64_t o_s1 = 0, o_s1_seg2 = 0, o_s1_members = 0, o_s1_segs = 0, o_s1_pass = 0, o_s1_diff = 0;
  // S1 negative control (gta4_quest_c_ocl_nc 2 = k shifted, 3 = largest member dropped; bit 4096): samples whose B
  // issued >= 1 changed segment (inj) by verdict, samples without one (na: vacuous, never a pass)
  uint64_t nc_inj = 0, nc_pass = 0, nc_diff = 0, nc_na = 0, o_s1_nc_segs = 0;
  // F1 (always on): fresh windows a member opened because its VS bank differs from its window's first member's in a
  // read group above c11 (f1_pfx: the R7 masks missed a write) or it reads past that member's upload (f1_vsb)
  uint64_t f1_pfx = 0, f1_vsb = 0;
  // F4 / D7: members whose window writes were lost on a formerly silent path (also in s1_lost): a left-over frame at
  // the latch, a submit list after the block frame closed, a pending frame of another slot
  uint64_t s1_nosub = 0;
  // cost items C / D / G: memo hits / misses, 1-of-16 recompute checks and their disagreements (must 0)
  uint64_t memo_hit = 0, memo_miss = 0, memo_chk = 0, memo_bad = 0;
  uint64_t pipe_hit = 0, pipe_chk = 0, pipe_bad = 0;
  uint64_t g_chk = 0, g_bad = 0;
  // 'Verify in the same run' (1 of 16, gta4_quest_cpu_buckets >= 1): a deferred member's recorder time (view to its
  // bookkeeping), a single's parts, an accepted deferral's parts (per defer_timed), the link refusals by item
  uint64_t member_timed = 0, member_ns = 0;
  // a recorded single's whole recorder time on an S1 frame (the fast-path stamp to its bookkeeping: c1live-r's
  // rec_ns_native restricted to S1 frames, which c_summary's net recorder cost uses)
  uint64_t single_full_timed = 0, single_full_ns = 0;
  uint64_t single_timed = 0;
  std::array<uint64_t, kShSpCount> single_ns{};
  std::array<uint64_t, kShDpCount> defer_part_ns{};
  std::array<uint64_t, kShLkCount> link{};
  uint32_t cost = 0, diag = 0;  // gta4_quest_c_sh_cost / gta4_quest_c_sh_diag of the window's last S1 frame
  LiveS2 r2;                    // (the c1sh2 line)
  bool AnyMustZero() const {
    return issue_fail || key_bad || s1_lost || head_x || a_members || memo_bad || pipe_bad || g_bad || r2.pos_bad ||
           r2.l_bad || r2.l_cp_bad || r2.ga_unal || r2.ga_bad;  // (ga_* 0 without the gather bit)
  }
};
// The S1 negative control is blind when fewer than 99 % of its injected samples DIFF: diff < 0.99 (pass + diff) <=>
// 99 pass > diff, written overflow-free as pass > diff / 99 (equal for integer counts); run_validate C_SH_NC_MIN_DIFF.
constexpr bool ShNcBlind(uint64_t pass, uint64_t diff) { return pass > diff / 99u; }
// The window verdict: OFF (no 32768 with 1024), SH_FAIL (a must-zero); with 2048 | 4096 and an S1 control (nc 2 / 3):
// SHNC_OK / SHNC_FAIL (ShNcBlind) / SHNC_VACUOUS (no injected sample); with 2048 alone: SH_O_FAIL (an S1 sample DIFF)
// / SH_O_PASS / SH_O_VACUOUS; else SH_OK (members drawn as segments) / SH_IDLE.
// Every S1 control (ocl_nc 2 / 3 / 5 / 6) is judged over EVERY injected sample; the small samples only feed
// LiveShNcGated (c1sh2 nc_gated: reported, never the verdict).
inline const char* LiveShVerdict(const LiveS& s, uint32_t bits, uint32_t ocl_nc) {
  if (!LiveShOn(bits)) return "OFF";
  if (s.AnyMustZero()) return "SH_FAIL";
  if ((bits & kBitLiveOracle) && (bits & kBitLiveNeg) && OclNcS1(ocl_nc)) {
    if (!s.nc_inj) return "SHNC_VACUOUS";
    return ShNcBlind(s.nc_pass, s.nc_diff) ? "SHNC_FAIL" : "SHNC_OK";
  }
  if ((bits & kBitLiveOracle) && !(bits & kBitLiveNeg))
    return s.o_s1_diff ? "SH_O_FAIL" : s.o_s1_pass ? "SH_O_PASS" : "SH_O_VACUOUS";
  return s.members ? "SH_OK" : "SH_IDLE";
}
// the S1 control's verdict over its samples with >= kShNcMinSegs changed (pre-split) segments only -- a report beside
// the verdict (c1sh2 nc_gated; "-" when no S1 control ran), never a pass condition.
inline const char* LiveShNcGated(const LiveS& s, uint32_t bits, uint32_t ocl_nc) {
  if (!LiveShOn(bits) || !(bits & kBitLiveOracle) || !(bits & kBitLiveNeg) || !OclNcS1(ocl_nc)) return "-";
  const uint64_t pass = s.nc_pass - std::min(s.nc_pass, s.r2.nc_small_pass);
  const uint64_t diff = s.nc_diff - std::min(s.nc_diff, s.r2.nc_small_diff);
  if (!pass && !diff) return "SHNC_VACUOUS";
  return ShNcBlind(pass, diff) ? "SHNC_FAIL" : "SHNC_OK";
}
// GTA4C c1sh (recorder, next to c1live-r while 32768 is latched with 1024; the c1live-r / c1tex-r formats are golden).
// Keys parsed by quest/tools/m49/run_validate.py (parse_c_sh) and c_summary.py; golden in ndp_sh_tests.cpp.
inline std::string LiveShLine(const LiveS& s, uint32_t bits, uint32_t ocl_nc) {
  const double on = s.s1_frames ? double(s.s1_frames) : 1.0;
  char buf[3584];
  size_t n = 0;
  const auto put = [&](const char* fmt, auto... args) {
    if (n >= sizeof(buf)) return;
    const int k = std::snprintf(buf + n, sizeof(buf) - n, fmt, args...);
    if (k > 0) n = (n + size_t(k) < sizeof(buf)) ? n + size_t(k) : sizeof(buf) - 1;
  };
  put("GTA4C c1sh b=%u nc=%u frames=%llu s1_frames=%llu off[", bits, ocl_nc, (unsigned long long)s.frames,
      (unsigned long long)s.s1_frames);
  for (size_t i = 0; i < kShOffCount; ++i) put("%s%s", i ? "," : "", kShOffNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kShOffCount; ++i) put("%s%llu", i ? "," : "", (unsigned long long)s.off[i]);
  put(" members_pf=%.1f segments_pf=%.1f seg2_pf=%.1f singles_pf=%.1f heads_pf=%.1f head_seg_pf=%.1f runs_pf=%.1f "
      "lone_pf=%.1f",
      double(s.members) / on, double(s.segments) / on, double(s.seg2) / on, double(s.singles) / on,
      double(s.heads) / on, double(s.head_seg) / on, double(s.runs) / on, double(s.lone) / on);
  put("%s", " why[");
  for (size_t i = 0; i < kShWhyCount; ++i) put("%s%s", i ? "," : "", kShWhyNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kShWhyCount; ++i) put("%s%llu", i ? "," : "", (unsigned long long)s.why[i]);
  put(" copy_kb_pf=%.1f windows_pf=%.1f fed_pf=%.1f built_kb_pf=%.1f", double(s.copy_bytes) / 1024.0 / on,
      double(s.windows) / on, double(s.fed) / on, double(s.built_bytes) / 1024.0 / on);
  put(" issue_fail=%llu key_bad=%llu key_chk=%llu s1_lost=%llu head_x=%llu a_members=%llu",
      (unsigned long long)s.issue_fail, (unsigned long long)s.key_bad, (unsigned long long)s.key_chk,
      (unsigned long long)s.s1_lost, (unsigned long long)s.head_x, (unsigned long long)s.a_members);
  const auto avg = [](uint64_t ns, uint64_t k) { return k ? double(ns) / double(k) : 0.0; };
  put(" rec_ns_defer=%.0f defer_timed=%llu rec_ns_flush=%.0f flush_timed=%llu", avg(s.defer_ns, s.defer_timed),
      (unsigned long long)s.defer_timed, avg(s.flush_ns, s.flush_timed), (unsigned long long)s.flush_timed);
  put(" o_s1=%llu o_s1_seg2=%llu o_s1_members=%llu o_s1_segs=%llu o_s1_pass=%llu o_s1_diff=%llu",
      (unsigned long long)s.o_s1, (unsigned long long)s.o_s1_seg2, (unsigned long long)s.o_s1_members,
      (unsigned long long)s.o_s1_segs, (unsigned long long)s.o_s1_pass, (unsigned long long)s.o_s1_diff);
  put(" nc_inj=%llu nc_pass=%llu nc_diff=%llu nc_na=%llu o_s1_nc_segs=%llu", (unsigned long long)s.nc_inj,
      (unsigned long long)s.nc_pass, (unsigned long long)s.nc_diff, (unsigned long long)s.nc_na,
      (unsigned long long)s.o_s1_nc_segs);
  // (appended: every key above keeps its text and place)
  put(" f1_pfx=%llu f1_vsb=%llu s1_nosub=%llu memo_hit=%llu memo_miss=%llu memo_chk=%llu memo_bad=%llu pipe_hit=%llu "
      "pipe_chk=%llu pipe_bad=%llu g_chk=%llu g_bad=%llu",
      (unsigned long long)s.f1_pfx, (unsigned long long)s.f1_vsb, (unsigned long long)s.s1_nosub,
      (unsigned long long)s.memo_hit, (unsigned long long)s.memo_miss, (unsigned long long)s.memo_chk,
      (unsigned long long)s.memo_bad, (unsigned long long)s.pipe_hit, (unsigned long long)s.pipe_chk,
      (unsigned long long)s.pipe_bad, (unsigned long long)s.g_chk, (unsigned long long)s.g_bad);
  put(" rec_ns_member=%.0f member_timed=%llu", avg(s.member_ns, s.member_timed), (unsigned long long)s.member_timed);
  put(" rec_ns_single=%.0f single_full_timed=%llu", avg(s.single_full_ns, s.single_full_timed),
      (unsigned long long)s.single_full_timed);
  put("%s", " single_ns[");
  for (size_t i = 0; i < kShSpCount; ++i) put("%s%s", i ? "," : "", kShSpNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kShSpCount; ++i) put("%s%.0f", i ? "," : "", avg(s.single_ns[i], s.single_timed));
  put(" single_timed=%llu defer_ns[", (unsigned long long)s.single_timed);
  for (size_t i = 0; i < kShDpCount; ++i) put("%s%s", i ? "," : "", kShDpNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kShDpCount; ++i) put("%s%.0f", i ? "," : "", avg(s.defer_part_ns[i], s.defer_timed));
  put("%s", " link[");
  for (size_t i = 0; i < kShLkCount; ++i) put("%s%s", i ? "," : "", kShLkNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kShLkCount; ++i) put("%s%llu", i ? "," : "", (unsigned long long)s.link[i]);
  put(" cost=%u diag=%u", s.cost, s.diag);
  put(" verdict=%s", LiveShVerdict(s, bits, ocl_nc));
  return std::string(buf, n);
}
// GTA4C c1sh2 (logged right after c1sh, the same window): the round-2 counters (LiveS2), per S1 frame where a rate is
// meant. Parsed by run_validate.py parse_c_sh (into the c1sh row before it); golden in ndp_sh_tests.cpp.
inline std::string LiveSh2Line(const LiveS& s, uint32_t bits, uint32_t ocl_nc = 0) {
  const LiveS2& r = s.r2;
  const double on = s.s1_frames ? double(s.s1_frames) : 1.0;
  char buf[3584];  // (the L1 / L4 fields; the per-kind fields; the GATHER fields; both, worst case 3327 B in
                   // ndp_sh_tests TestMergeLGa)
  size_t n = 0;
  const auto put = [&](const char* fmt, auto... args) {
    if (n >= sizeof(buf)) return;
    const int k = std::snprintf(buf + n, sizeof(buf) - n, fmt, args...);
    if (k > 0) n = (n + size_t(k) < sizeof(buf)) ? n + size_t(k) : sizeof(buf) - 1;
  };
  const auto arr = [&](const char* key, const auto& names, const auto& values) {
    put(" %s[", key);
    for (size_t i = 0; i < names.size(); ++i) put("%s%s", i ? "," : "", names[i]);
    put("%s", "]=");
    for (size_t i = 0; i < values.size(); ++i) put("%s%llu", i ? "," : "", (unsigned long long)values[i]);
  };
  const auto avg = [](uint64_t ns, uint64_t k) { return k ? double(ns) / double(k) : 0.0; };
  uint64_t peeked = 0;
  for (const uint64_t v : r.peek) peeked += v;
  put("GTA4C c1sh2 b=%u s1_frames=%llu cost=%u peek_pf=%.1f", bits, (unsigned long long)s.s1_frames, s.cost,
      double(peeked) / on);
  arr("peek", kShPkNames, r.peek);
  put(" peek_chk=%llu peek_bad=%llu feed_skip_pf=%.1f a2_pf=%.1f vs_fresh_pf=%.1f pos_hit_pf=%.1f pos_chk=%llu "
      "pos_bad=%llu k_keep_pf=%.1f w_frames=%llu w_regions_pf=%.1f",
      (unsigned long long)r.peek_chk, (unsigned long long)r.peek_bad, double(r.feed_skip) / on, double(r.a2) / on,
      double(r.vs_fresh) / on, double(r.pos_hit) / on, (unsigned long long)r.pos_chk, (unsigned long long)r.pos_bad,
      double(r.k_keep) / on, (unsigned long long)r.w_frames, double(r.w_regions) / on);
  arr("core_why", kShCpNames, r.core_why);
  put("%s", " rejoin[1,2,3,4]=");
  for (size_t i = 0; i < r.rejoin.size(); ++i) put("%s%llu", i ? "," : "", (unsigned long long)r.rejoin[i]);
  put(" core_m=%llu rip_fl_ns=%.0f rip_fl_timed=%llu rip_nf_ns=%.0f rip_nf_timed=%llu", (unsigned long long)r.core_m,
      avg(r.rip_fl_ns, r.rip_fl_timed), (unsigned long long)r.rip_fl_timed, avg(r.rip_nf_ns, r.rip_nf_timed),
      (unsigned long long)r.rip_nf_timed);
  put(" probe_head=%llu pos_chk_b=%llu rec_frames=%llu w_want=%llu rec_ns=%.0f rec_timed=%llu",
      (unsigned long long)r.probe_head, (unsigned long long)r.pos_chk_b, (unsigned long long)r.rec_frames,
      (unsigned long long)r.w_want, avg(r.rec_ns, r.rec_timed), (unsigned long long)r.rec_timed);
  // (appended: every key above keeps its text and place; a line before it parses with these 0)
  put(" l1_pf=%.1f l4_pf=%.1f l_link_pf=%.1f l_sw_pf=%.1f", double(r.l1) / on, double(r.l4) / on,
      double(r.l_link) / on, double(r.l_sw) / on);
  arr("l_why", kShLwNames, r.l_why);
  put(" l_chk=%llu l_bad=%llu l_cp_bad=%llu l_ns=%.0f l_timed=%llu o_s1_l=%llu o_s1_l_pass=%llu o_s1_l_diff=%llu "
      "nc_l_inj=%llu nc_small_pass=%llu nc_small_diff=%llu",
      (unsigned long long)r.l_chk, (unsigned long long)r.l_bad, (unsigned long long)r.l_cp_bad, avg(r.l_ns, r.l_timed),
      (unsigned long long)r.l_timed, (unsigned long long)r.o_s1_l, (unsigned long long)r.o_s1_l_pass,
      (unsigned long long)r.o_s1_l_diff, (unsigned long long)r.nc_l_inj, (unsigned long long)r.nc_small_pass,
      (unsigned long long)r.nc_small_diff);
  // (appended: every key above keeps its text and place; a line before it parses with these 0 / "-")
  put(" o_s1_l1=%llu o_s1_l1_pass=%llu o_s1_l1_diff=%llu o_s1_l4=%llu o_s1_l4_pass=%llu o_s1_l4_diff=%llu nc_l1_inj=%llu "
      "nc_l4_inj=%llu l_new=%llu l4_fl_ns=%.0f l4_fl_timed=%llu nc_gated=%s",
      (unsigned long long)r.o_s1_l1, (unsigned long long)r.o_s1_l1_pass, (unsigned long long)r.o_s1_l1_diff,
      (unsigned long long)r.o_s1_l4, (unsigned long long)r.o_s1_l4_pass, (unsigned long long)r.o_s1_l4_diff,
      (unsigned long long)r.nc_l1_inj, (unsigned long long)r.nc_l4_inj, (unsigned long long)r.l_new,
      avg(r.l4_fl_ns, r.l4_fl_timed), (unsigned long long)r.l4_fl_timed, LiveShNcGated(s, bits, ocl_nc));
  // GATHER (appended: every key above keeps its text and place)
  put(" ga_want=%llu ga_frames=%llu ga_ops_pf=%.1f ga_words_pf=%.1f ga_host_kb_pf=%.2f", (unsigned long long)r.ga_want,
      (unsigned long long)r.ga_frames, double(r.ga_ops) / on, double(r.ga_words) / on,
      double(r.ga_host_bytes) / 1024.0 / on);
  arr("ga_fb", kShGaFbNames, r.ga_fb);
  put(" ga_unal=%llu ga_chk=%llu ga_bad=%llu ga_chk_skip=%llu ga_nc_ops=%llu ga_nc_vac=%llu ga_nc_chk=%llu "
      "ga_nc_bad=%llu ga_nc_void=%llu",
      (unsigned long long)r.ga_unal, (unsigned long long)r.ga_chk, (unsigned long long)r.ga_bad,
      (unsigned long long)r.ga_chk_skip, (unsigned long long)r.ga_nc_ops, (unsigned long long)r.ga_nc_vac,
      (unsigned long long)r.ga_nc_chk, (unsigned long long)r.ga_nc_bad, (unsigned long long)r.ga_nc_void);
  put(" ga_rec_ns=%.0f ga_rec_timed=%llu ga_gpu_ns=%.0f ga_gpu_max_ns=%llu ga_gpu_timed=%llu ga_trip=%llu",
      avg(r.ga_rec_ns, r.ga_rec_timed), (unsigned long long)r.ga_rec_timed, avg(r.ga_gpu_ns, r.ga_gpu_timed),
      (unsigned long long)r.ga_gpu_max_ns, (unsigned long long)r.ga_gpu_timed, (unsigned long long)r.ga_trip);
  // (appended: every key above keeps its text and place)
  put(" ga_chk_ops=%llu ga_bad_ops=%llu ga_unsub=%llu ga_chk_ns_pf=%.0f ga_chk_timed=%llu ga_obj_ns=%llu",
      (unsigned long long)r.ga_chk_ops, (unsigned long long)r.ga_bad_ops, (unsigned long long)r.ga_unsub,
      r.ga_frames ? double(r.ga_chk_ns) / double(r.ga_frames) : 0.0, (unsigned long long)r.ga_chk_timed,
      (unsigned long long)r.ga_obj_ns);
  return std::string(buf, n);
}

// ---- the expected per-frame CPU of the atlas on a redraw frame (units: ms per redraw frame) ----
// `cmds` atlas commands per redraw frame; legacy per command: recorder `rec_us`, worker expansion `wrk_us`, retirer
// `ret_us`; native per draw: recorder `nat_rec_us` (fast path), worker `nat_wrk_us` (admission + build + append);
// `share` = the share of atlas commands the live gates admit and the groups do not leave as openers. `fast` = the
// share of native draws the fast path records (the rest go slow: the old body `rec_us` plus the view fill
// `slow_extra_us`); the worker also pays the admission's refusal of every other lean record of a live frame
// (`refused_pf` records x `ref_us`: arm a of an A/B runs no admission).
struct AtlasMs {
  double rec = 0, wrk = 0, ret = 0;
};
struct AtlasMsIn {
  double cmds = 0, share = 0, rec_us = 0, wrk_us = 0, ret_us = 0, nat_rec_us = 0, nat_wrk_us = 0;
  double fast = 1.0, slow_extra_us = 0;
  double refused_pf = 0, ref_us = 0;
};
constexpr AtlasMs ExpectedAtlasMs(const AtlasMsIn& in) {
  const double native = in.cmds * in.share, legacy = in.cmds - native;
  const double nat_rec = in.fast * in.nat_rec_us + (1.0 - in.fast) * (in.rec_us + in.slow_extra_us);
  return AtlasMs{(legacy * in.rec_us + native * nat_rec) / 1000.0,
                 (legacy * in.wrk_us + native * in.nat_wrk_us + in.refused_pf * in.ref_us) / 1000.0,
                 legacy * in.ret_us / 1000.0};
}
constexpr AtlasMs ExpectedAtlasMs(double cmds, double share, double rec_us, double wrk_us, double ret_us,
                                  double nat_rec_us, double nat_wrk_us) {
  AtlasMsIn in;
  in.cmds = cmds;
  in.share = share;
  in.rec_us = rec_us;
  in.wrk_us = wrk_us;
  in.ret_us = ret_us;
  in.nat_rec_us = nat_rec_us;
  in.nat_wrk_us = nat_wrk_us;
  return ExpectedAtlasMs(in);
}

}  // namespace quest_ndp
#include "../pp/pp_plan.h"  // PP-1: the pre-fence pass's pure logic (quest/pp/pp.inc)
