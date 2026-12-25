// Track C RC: the std-only part of the recorder cuts behind gta4_quest_c_rc (default 0 = the code before RC, bit for
// bit) -- the switch's bits and its two latches' ignore rules, the in-group solo decision of the worker (W1 GSoloOf, W4
// GRoleKey; computed dry under the PROBE bit 256 in RC-0, acted on from GO1), the head-opener link census (A0 hfail),
// and the windows / log lines of RC-0's probes: `GTA4C c1rc` (recorder), `GTA4C c1g-rc side=r` (recorder, G) and `GTA4C
// c1g-rc side=w` (worker, G). No renderer type, no include outside std and the ndp headers: included at global scope by
// graphics_system.cpp (after ndp_g.h) and by the host test quest/ndp/tests/ndp_g_tests.cpp. The renderer glue is
// quest/ndp/ndp.inc (worker: the latch, hfail, the dry solo census and its peek) and quest/ndp/ndp_live.inc +
// graphics_system.cpp's record loop / PFT walk (recorder: the latch, the stamps, the lines).
//
// Lines (every key below is parsed by quest/tools/m49/run_validate.py parse_c_rc and c_summary.py; goldens in
// ndp_g_tests.cpp). As built in RC-0 (deviation from 7.1, recorded): the worker keys of "c1g side=w" and the recorder G
// keys of "c1g side=r" sit on their own c1g-rc lines (2.1 names c1g-rc as the worker side's line), so the golden c1g
// lines stay byte-identical; pred_ns sits on c1rc, not on af-cpu (the af-cpu format is untouched). Keys of slices not
// built yet (L1, L2, P2, O-0; GFAST / solos before RC-GO1) print 0: their must-zeros pass and their ran-floors fail, so
// a lap that asks for an unbuilt bit is refused twice (rc_ign and the floor).
// RC-P1 (as built): the in-frame holder alias' gate, slots and twin compare (glue: quest/ndp/ndp_bind.inc +
// graphics_system.cpp's PFT walk), p1_why on c1rc; the new-path kinds of the O-CL-G per-path data and kNcGNew
// (gta4_quest_c_ocl_nc 7; glue: quest/ndp/ndp_g_oracle.inc), whose per-kind counters sit on c1g-rc side=r (not c1g-ocl
// side=r: that golden line stays byte-identical, as RC-0's deviation 2).
// RC-GO1 (as built): GFAST's frame gate / per-draw refusals / skip counters and the solo kinds (glue:
// graphics_system.cpp's carrier block + quest/ndp/ndp_live.inc), the worker's real solo decision (GSoloDecide: GSoloOf,
// the check-frame refusal, the W6 slow-shape guard; glue: quest/ndp/ndp.inc).
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "ndp_g.h"
#include "ndp_live.h"
#include "ndp_types.h"

namespace quest_ndp {

// ---- 2.1 the switch: gta4_quest_c_rc (UINT32 0..1023, default 0, hot reload) ----
inline constexpr uint32_t kRcP1 = 1;          // P1 in-frame holder alias (rec PFT; needs 8192 + 16384)
inline constexpr uint32_t kRcP2 = 2;          // P2 lean holder fill (rec PFT; needs 8192)
inline constexpr uint32_t kRcL1 = 4;          // L1 atlas micro-cuts (rec loop; needs 1024)
inline constexpr uint32_t kRcL2 = 8;          // L2 atlas state-delta (rec loop; needs 1024)
inline constexpr uint32_t kRcL3 = 16;         // L3 G proven loop O(1) (rec loop; the walk configured)
inline constexpr uint32_t kRcGFast = 32;      // GFAST: the G fast single instead of kSlowG (rec; the walk configured)
inline constexpr uint32_t kRcSoloList = 64;   // SOLO_LIST (wrk; needs 32 at the worker latch)
inline constexpr uint32_t kRcSoloLone = 128;  // SOLO_LONE, the exact peek (wrk; needs 32 at the worker latch)
inline constexpr uint32_t kRcProbe = 256;     // PROBE: solo_dry census, peek check, extra stamps; never an fps arm
inline constexpr uint32_t kRcO0 = 512;        // O-0 look-ahead shortcut (rec; gated)
inline constexpr uint32_t kRcKnown = 1023;
// The two latches: the recorder latches its bits in NdpLiveRecorderFrame once per recorded frame, the worker its bits
// at the G latch (NdpWorkerPresent). 32 is latched by both: the recorder draws GFAST natives, the worker reads it as
// the solos' precondition. A disagreement costs performance only, never pixels.
inline constexpr uint32_t kRcRecBits = kRcP1 | kRcP2 | kRcL1 | kRcL2 | kRcL3 | kRcGFast | kRcProbe | kRcO0;
inline constexpr uint32_t kRcWrkBits = kRcGFast | kRcSoloList | kRcSoloLone | kRcProbe;
static_assert((kRcRecBits | kRcWrkBits) == kRcKnown, "every bit belongs to a latch");
// The bits this build implements. RC-0: the probes; RC-P1: the in-frame holder alias; RC-GO1: GFAST and the in-group
// solos. A latched bit outside it is ignored and counted (rc_ign), so a lap that asks for a slice the build does not
// have is refused by run_validate (rc_ign must be 0).
inline constexpr uint32_t kRcBuilt = kRcProbe | kRcP1 | kRcGFast | kRcSoloList | kRcSoloLone;

// The recorder latch's ignored bits of one recorded frame: an unbuilt bit, or a bit whose precondition the config lacks
// (the "Needs" column of the earlier version). `c_bits` = the latched gta4_quest_c, `walk_on` = the walk is configured
// (GWalkOn(c_bits, gta4_quest_c_g): 16384 with 1024 | 8192 and c_g bits 1 | 2).
// 16 / 32 "need a walk frame" is read as a static need -- the walk configured. A frame NdpWalkFrameLatch finds without
// a walk (no native, not quiet: fire / water / translucent queries, ...) is a per-frame refusal, counted once in
// gfast_frame_why[walk] (the frame gate tests `walk` first), never an ignored bit: rc_ign must stay 0 on every real
// GFAST lap, and kNcGNew stays effective on those frames (OclNcEffectiveRc reads the latched bits).
constexpr uint32_t RcIgnoredR(uint32_t rc, uint32_t c_bits, bool walk_on) {
  rc &= kRcRecBits;
  uint32_t ign = rc & ~kRcBuilt;
  if ((rc & kRcP1) && (c_bits & (kBitLiveTex | kBitLiveG)) != (kBitLiveTex | kBitLiveG)) ign |= kRcP1;
  if ((rc & kRcP2) && !(c_bits & kBitLiveTex)) ign |= kRcP2;
  if ((rc & (kRcL1 | kRcL2)) && !(c_bits & kBitLive)) ign |= rc & (kRcL1 | kRcL2);
  if ((rc & (kRcL3 | kRcGFast)) && !walk_on) ign |= rc & (kRcL3 | kRcGFast);
  return ign;
}
// The worker latch's ignored bits (latched under LiveGOn only): an unbuilt bit; 64 / 128 without 32.
constexpr uint32_t RcIgnoredW(uint32_t rc) {
  rc &= kRcWrkBits;
  uint32_t ign = rc & ~kRcBuilt & ~kRcGFast;  // (32 is the recorder's slice: on the worker only a precondition)
  if ((rc & (kRcSoloList | kRcSoloLone)) && !(rc & kRcGFast)) ign |= rc & (kRcSoloList | kRcSoloLone);
  return ign;
}

// One latch's window: the frames it latched, the value of the window's first frame, the frames whose value differed
// from it (a hot reload inside the window: rc_mix), the frames with an ignored bit and their union, the PROBE frames.
struct RcLatch {
  uint64_t frames = 0, mix = 0, ign_frames = 0, probe_frames = 0;
  uint32_t rc = 0, ign_mask = 0;
  void Note(uint32_t value, uint32_t ignored) {
    if (!frames) rc = value;
    else if (value != rc) ++mix;
    ++frames;
    if (ignored) {
      ++ign_frames;
      ign_mask |= ignored;
    }
    if ((value & ~ignored) & kRcProbe) ++probe_frames;
  }
};

// ---- W1: the in-group solo decision (worker, NdpLiveDecideG after GRefuseOf) ----
// The first failing reason in the plan's order; kGsOk = the opener would be drawn as a native of the open G group
// (behind its carrier). kGsFirst is implied: an in-group solo always follows the group's opener.
enum GSoloWhy : uint8_t {
  kGsOk,
  kGsWhy,          // the opener's refusal is neither kLgGHead nor kLgGList
  kGsBit,          // its bit (128 head / 64 list) is off, or 32 is off at the worker latch (never on a dry census)
  kGsJoin,         // gin.join == kJoinOpen: not the open G group's tail with an equal GroupKey
  kGsSerial,       // !serial_ok
  kGsMergePrev,    // gin.merge: the old loop would DIP-merge it with the previous G record
  kGsMode,         // M1 latched and its fixed state is not depth_enable && depth_write_enable (GS:38383-38384)
  kGsPeekUnknown,  // head only: the peek could not decide
  kGsPeekLinks,    // head only: N+1 would link to N
  kGsMergeNext,    // CanMerge(N, N+1) with lighting equal (or N+1 unknown: conservative)
  kGsRole,         // GRoleKey(N) != GRoleKey(the group's opener record)
  kGsMirrorWalk,   // an O-CL-G walk sample's span edge (GOclKeepLink configs keep openers)
  kGsCheck,        // the 1-in-8 deliberate refusal on check frames (W2 peek check); with 128 only
  kGsShape,        // the slow-shape guard fired (W6)
  kGsCount
};
inline constexpr std::array<const char*, kGsCount> kGsNames{"ok",   "why",       "bit",   "join",  "serial",
                                                            "mprev", "mode",     "punk",  "plink", "mnext",
                                                            "role", "mwalk",     "check", "shape"};
struct GSoloIn {
  uint8_t why = kLgGCount;   // GRefuseOf's result for the record
  bool bits_ok = false;      // the record's bit (128 head / 64 list) and 32 latched (a dry census passes true)
  Join join = kJoinOpen;     // gin.join
  bool serial_ok = false;    // gin.serial_ok
  bool merge_prev = false;   // gin.merge
  bool m1 = false;           // M1 at the worker's view of the cvar
  bool depth_write = false;  // fixed state depth_enable && depth_write_enable
  bool peek_known = false;   // head: the peek decided
  bool peek_links = false;   // head: N+1 would link to N
  bool merge_next = false;   // CanMerge(N, N+1) with lighting equal, or N+1 unknown
  bool role_eq = false;      // GRoleKey(N) == GRoleKey(the group's opener record)
  bool mirror_walk = false;  // an O-CL-G walk sample's span edge
  bool check = false;        // the deliberate check-frame refusal
  bool shape = false;        // the slow-shape guard
};
constexpr uint8_t GSoloOf(const GSoloIn& in) {
  const bool head = in.why == kLgGHead;
  return (in.why != kLgGHead && in.why != kLgGList) ? uint8_t(kGsWhy)
         : !in.bits_ok                              ? uint8_t(kGsBit)
         : in.join == kJoinOpen                     ? uint8_t(kGsJoin)
         : !in.serial_ok                            ? uint8_t(kGsSerial)
         : in.merge_prev                            ? uint8_t(kGsMergePrev)
         : (in.m1 && !in.depth_write)               ? uint8_t(kGsMode)
         : (head && !in.peek_known)                 ? uint8_t(kGsPeekUnknown)
         : (head && in.peek_links)                  ? uint8_t(kGsPeekLinks)
         : in.merge_next                            ? uint8_t(kGsMergeNext)
         : !in.role_eq                              ? uint8_t(kGsRole)
         : in.mirror_walk                           ? uint8_t(kGsMirrorWalk)
         : in.check                                 ? uint8_t(kGsCheck)
         : in.shape                                 ? uint8_t(kGsShape)
                                                    : uint8_t(kGsOk);
}

// ---- RC-GO1: the worker's real solo decision on top of GSoloOf ----
// W2: on a G check frame with bit 128, 1 head opener in kGsCheckEvery that GSoloOf would admit is refused on purpose
// (kGsCheck: expanded as today), so N + 1's real decision with prev = N checks the peek (peek_chk).
inline constexpr uint32_t kGsCheckEvery = 8;
// W6, the slow-shape guard (a runtime throttle, never an exactness rule and never a project kill rule: no piece is
// closed by it): the recorder's share of solos drawn kSlowG over its window (> 5 %) picks the shape the worker refuses
// until the next window -- the dominant slow reason's predicate the worker can evaluate (mode: no depth write; bind: a
// textured solo), else every solo.
enum SoloShape : uint8_t { kShpNone, kShpNoDepthWrite, kShpTex, kShpAll, kShpCount };
inline constexpr std::array<const char*, kShpCount> kShpNames{"none", "nodw", "tex", "all"};
inline constexpr uint64_t kSoloShapePct = 5;
// (SoloSlowWhy below: mode, due, scope, bind, refuse -- its first two values are what the worker can see)
template <class Why>
constexpr uint8_t SoloShapeOf(uint64_t solo_nat, uint64_t solo_slowg, const Why& why) {
  if (!solo_nat || solo_slowg * 100 <= solo_nat * kSoloShapePct) return kShpNone;
  size_t top = 0;
  for (size_t i = 1; i < why.size(); ++i)
    if (why[i] > why[top]) top = i;
  return top == 0 ? uint8_t(kShpNoDepthWrite) : top == 3 ? uint8_t(kShpTex) : uint8_t(kShpAll);
}
constexpr bool SoloShapeRefuses(uint8_t shape, bool depth_write, bool tex) {
  return shape == kShpAll || (shape == kShpNoDepthWrite && !depth_write) || (shape == kShpTex && tex);
}
// The real decision (NdpLiveDecideG's refusal branch with bit 64 / 128): GSoloOf on the record's facts, then -- only
// for a record GSoloOf admits -- the deliberate check-frame refusal (a head on a G check frame, 1 in kGsCheckEvery of
// the admissible ones: `tick` counts them) and the slow-shape guard, in W1's order (check before shape).
struct GSoloReal {
  uint8_t why = kGsCount;
  bool peek_pending = false;  // N stays an expanded head whose peek N + 1's real decision checks (kGsCheck)
};
constexpr GSoloReal GSoloDecide(GSoloIn in, bool check_frame, uint32_t& tick, uint8_t shape, bool tex) {
  GSoloReal r;
  in.check = in.shape = false;
  r.why = GSoloOf(in);
  if (r.why != kGsOk) return r;
  if (in.why == kLgGHead && check_frame && (tick++ % kGsCheckEvery) == 0) {
    r.why = kGsCheck;
    r.peek_pending = in.peek_known;
    return r;
  }
  if (SoloShapeRefuses(shape, in.depth_write, tex)) r.why = kGsShape;
  return r;
}
// W2: N + 1's real decision checks N's peek only where N stays an expanded opener -- a head whose peek decided,
// under PROBE (the dry census) or refused on purpose on a check frame. An admitted solo arms nothing (N + 1 then
// decides with prev_valid false: PeekCheckOf would say nochk anyway).
constexpr bool PeekArmOf(bool admitted, bool head, bool known, bool probe, bool check_refusal) {
  return !admitted && head && known && (probe || check_refusal);
}

// ---- W4: GRoleKey -- the NdCmdLite facts a consumer of the S2 scanner table reads from a
// G-phase kDraw record (nd_cmd_lite.h NdLiteFacts, the worker's record-made facts: ndp.inc NdpLiteFactsOfRecord).
// Readers (file granularity; run_ndp_tests.sh pins the list, a new reader file fails the check): nd_bcr / nd_bcr_plan,
// nd_bloom_off / _logic, nd_g2b_logic, nd_rec1 (.h / .inc), m28 g05 (_logic / .inc), nfg n2 / n3 / nfg_ceiling /
// nfg_census / nfg_cvars / nfg_phase (.h / _logic), nd_cmd_lite (.h / .inc / _fill), ndp.inc / ndp_g.h, the renderer;
// C-0 slice 1's ndp_items (.h / .inc) reads only a record's command pointer (no key field). The key: shader hashes (fog
// / bloom / D1 / NfgMatBit roles), write mask and attachment use, blend0 and the flag bits (R3 C2, blend / alpha /
// depth readers), kind / type (NdGmFindRoles), primitive type, the texture stage mask. Excluded as per-draw (I2, gate
// 8): prim_count and the texture generations. Targets / depth-stencil enable are equal by GroupKey and stay in through
// `used` / write_mask anyway.
struct GRoleKey {
  uint64_t ps = 0, vs = 0;
  uint32_t write_mask = 0, tex_mask = 0, blend0 = 0, prim_type = 0, type = 0;
  uint16_t bits = 0;
  uint8_t kind = 0, color_used = 0;
  bool depth_used = false;
  bool operator==(const GRoleKey& o) const {
    return ps == o.ps && vs == o.vs && write_mask == o.write_mask && tex_mask == o.tex_mask && blend0 == o.blend0 &&
           prim_type == o.prim_type && type == o.type && bits == o.bits && kind == o.kind &&
           color_used == o.color_used && depth_used == o.depth_used;
  }
};

// ---- A0: hfail -- the first failing link item of a kLgGHead / kLgGList opener (the real writer's decision,
// LaneRecordLinkList's order: cur_ok, prev_valid, the list, then NdRunLinkFail(kNdKeyAfullX) on the neutralised facts,
// nd_masks.inc:467-494 -- under A-full X with isolated / page / shared_rest neutralised only items 1..6 can fail). ----
enum HFail : uint8_t { kHfTarget, kHfCore, kHfFamily, kHfMask, kHfVs, kHfPs, kHfPrevInvalid, kHfListX, kHfList, kHfOther,
                       kHfCount };
inline constexpr std::array<const char*, kHfCount> kHfNames{"target", "core",         "family", "mask", "vs",
                                                            "ps",     "prev_invalid", "list_x", "list", "other"};
// nd_masks.inc NdLinkFail values (static_asserted against the enum in ndp.inc)
inline constexpr uint8_t kRcLinkTarget = 1, kRcLinkCore = 2, kRcLinkFamily = 4, kRcLinkMask = 5, kRcLinkVs = 6,
                         kRcLinkPs = 8;
constexpr uint8_t HFailOf(bool cur_ok, bool prev_valid, bool list_same, uint8_t link_fail) {
  if (!cur_ok) return kHfList;
  if (!prev_valid) return kHfPrevInvalid;
  if (!list_same) return kHfListX;
  switch (link_fail) {
    case kRcLinkTarget: return kHfTarget;
    case kRcLinkCore: return kHfCore;
    case kRcLinkFamily: return kHfFamily;
    case kRcLinkMask: return kHfMask;
    case kRcLinkVs: return kHfVs;
    case kRcLinkPs: return kHfPs;
    default: return kHfOther;
  }
}

// ---- W2: why the peek could not decide (dry census detail) ----
enum PeekUnk : uint8_t { kPkSpan, kPkDip, kPkRec, kPkMat, kPkCls, kPkFill, kPkList, kPkWriter, kPkCount };
inline constexpr std::array<const char*, kPkCount> kPkNames{"span", "dip", "rec", "mat", "cls", "fill", "list", "writer"};
// The peek's list lookup (lane_writer.inc LaneRecordDecision with find_only): LaneListOf's answer without its insert --
// the writer's last-lookup memo when its key matches, else the node map; a key the map does not hold is `absent` (the
// peek is unknown: LaneListOf would build the list, the peek must not). Null when the size is not the register count.
template <class Map, class List>
const List* RcListFind(Map& lists, uint64_t key, const List* memo, uint64_t memo_key, uint32_t regs, bool& absent) {
  const List* l = nullptr;
  if (memo && memo_key == key) {
    l = memo;
  } else if (const auto it = lists.find(key); it != lists.end()) {
    l = &it->second;
  } else {
    absent = true;
  }
  return l && l->size() == regs ? l : nullptr;
}
// W2 peek check: the outcome at the real decision of the record after a head opener whose peek decided.
enum PeekChk : uint8_t { kPcNoChk, kPcOk, kPcOver, kPcBad };
constexpr uint8_t PeekCheckOf(bool same_record, bool prev_valid, bool link, bool peek_links) {
  return !(same_record && prev_valid) ? uint8_t(kPcNoChk)
         : (link && !peek_links)      ? uint8_t(kPcBad)
         : (!link && peek_links)      ? uint8_t(kPcOver)
                                      : uint8_t(kPcOk);
}

// ---- RC-P1: the in-frame holder alias (recorder PFT, bit 1) ----
// A G carrier's holder slot is RESERVED at the carrier's PFT visit (ndp_bind.inc NdpBuildCarrierHolders: the BindKey
// walk and the declaration-object test exactly as the eager fill, kBindReusePrev followers on the slot as today) and
// decided at its own visit, before any read of its fields: ALIASED to the P4a entry's in-frame source when the visit's
// own in-frame hit is certain and leaves the holder's binding results equal to the source's (GAliasGateOf), else
// filled then (NdpFillHolder at the slot) and visited by the unchanged body. The record view copies an aliased slot's
// results from the source itself (NdpBindSourceOf).
// Why a gate term fails (the first failing one, in this order; p1_why[] on c1rc). kP1Mode .. kP1Census: the walk / call
// site; kP1Audit: a binding audit counts the in-frame source (P1AuditCounts; kept at its place, p1_why's order);
// kP1Bind:QuestLeanBindGate on the holder's facts (lean_recorder.inc:323-330); kP1Absent .. kP1Page: the lookup and the
// in-frame branch of QuestLeanTryBindings (lean_recorder.inc:402-421) as the holder's visit would take them; kP1Sig ..
// kP1Inputs: the P1-only terms -- the holder's results and its later use as previous_prepared_draw /
// prepared_draw_cache equal the source's (CopyNativePreparedTextureBindings sets bindings_prepared and copies the rest;
// sampled views only under copy_views, the binding id only under issue_binding_ids; prepared_draw_slot and
// prepared_inputs_equal read the signature, or with a signature-less next draw the stage inputs).
enum P1Why : uint8_t {
  kP1Ok,
  kP1Mode,      // lean_walk.mode != 2 (mode 1 compares through the old path: O4)
  kP1Full,      // the holder takes the full path (an odd O-CL sample; never reserved lazily: defensive)
  kP1Stable,    // a stable (non-paged) walk: the hit publishes the holder with the walk's stable draws (refused
                // unless GAliasIn::allow_stable: SDC slice 2c step 0, gta4_quest_c_p1_stable)
  kP1SelfChk,   // walk.self_check: the hit's O4 compares the holder itself
  kP1Census,    // a C2 PFT census walk
  kP1Audit,     // a binding audit counts the source (N2-MAT / E9 BCR key a later reuse by its identity: P1AuditCounts)
  kP1Bind,      // QuestLeanBindGate on the holder's facts
  kP1Absent,    // no P4a entry for the texset
  kP1Mask,      // the entry's used mask is not the holder's
  kP1Guard,     // the inputs_signature guard
  kP1NoFrame,   // no in-frame source of this walk
  kP1Interval,  // a dynamic set outside its resolve-swap interval
  kP1SrcMask,   // the source failed a stage or its used mask differs
  kP1Page,      // the source is not on the current page (the visit would demote to the cross-frame part)
  kP1Sig,       // the record's texture signature is 0 or not the source's
  kP1Prepared,  // the source is not bindings_prepared (the holder's copy would be)
  kP1Views,     // !walk.copy_views (the holder would keep null sampled views)
  kP1Id,        // !walk.issue_binding_ids and the source has a binding id (the holder would keep 0)
  kP1Inputs,    // the record's stage inputs differ from the source's (textures, PS texture handles, fetch words)
  kP1Count
};
inline constexpr std::array<const char*, kP1Count> kP1Names{
    "ok",   "mode",    "full",     "stable",   "selfchk", "census",   "audit", "bind",  "absent", "mask",
    "guard", "noframe", "interval", "srcmask", "page",    "sig",      "prepared", "views", "id",  "inputs"};
// The holder visit's facts, raw (the glue fills them from the walk, the holder's record and the P4a entry; the host
// test drives them against a line-by-line transcription of the call site and QuestLeanTryBindings).
struct GAliasIn {
  // the walk / call site (PFT: lean_walk, ndp_full_only, the C2 census); `audit` = P1AuditCounts on the in-frame source
  // (false without one: the alias is refused by a later term then)
  uint32_t mode = 0;
  bool full_only = false, stable = false, self_check = false, census = false, audit = false;
  bool copy_views = false, issue_ids = false;
  // SDC slice 2c step 0 (gta4_quest_c_p1_stable): the alias is allowed on a stable walk too. There an in-frame
  // hit leaves the holder unpublished (bindings_prepared false) exactly as its source of the same walk still is,
  // and the walk's end publishes every stable draw with the same page, epochs and copy - so the holder's results
  // equal the source's at the visit and after the publication, and an aliased slot (the source itself) is what
  // the record loop would have read from the holder.
  bool allow_stable = false;
  uint64_t serial = 0;
  uint32_t interval = 0;
  // QuestLeanBindGate on the holder (a fresh command: no temporal edit, no TV lineage; its own state object)
  uint64_t texset = 0;
  bool pipeline = false, temporal = false, indexed = false, paging = false, tv_role = false;
  // the holder's lookup facts (NdpFillHolder: used = the material's, the signature = the record's tex_sig)
  uint32_t used = 0;
  uint64_t sig = 0;
  // the P4a entry (QuestLeanBindLookup, find only)
  bool entry = false;
  uint32_t e_used = 0;
  uint64_t e_sig = 0, e_frame_walk = 0;
  bool e_source = false, e_dynamic = false;
  uint32_t e_interval = 0;
  // its in-frame source
  uint32_t s_failed = 0, s_used = 0;
  bool s_on_page = false;
  uint64_t s_sig = 0;
  bool s_prepared = false;
  uint64_t s_id = 0;
  bool s_inputs_eq = false;
};
constexpr uint8_t GAliasGateOf(const GAliasIn& in) {
  if (in.mode != 2) return kP1Mode;
  if (in.full_only) return kP1Full;
  if (in.stable && !in.allow_stable) return kP1Stable;
  if (in.self_check) return kP1SelfChk;
  if (in.census) return kP1Census;
  if (in.audit) return kP1Audit;
  if (!(in.texset && in.pipeline && !in.temporal && in.indexed && in.stable == !in.paging && !in.tv_role)) return kP1Bind;
  if (!in.entry) return kP1Absent;
  if (in.e_used != in.used) return kP1Mask;
  if (in.e_sig && in.sig && in.e_sig != in.sig) return kP1Guard;
  if (!(in.e_frame_walk == in.serial && in.e_source)) return kP1NoFrame;
  if (in.e_dynamic && in.e_interval != in.interval) return kP1Interval;
  if (in.s_failed || in.s_used != in.used) return kP1SrcMask;
  if (!in.stable && !in.s_on_page) return kP1Page;  // (paged walks only, as QuestLeanTryBindings' in-frame branch)
  if (!in.sig || in.s_sig != in.sig) return kP1Sig;
  if (in.s_prepared == in.stable) return kP1Prepared;  // (paged: the source is prepared; stable: it waits for the
                                                       // walk's publication, as the holder's copy would)
  if (!in.copy_views) return kP1Views;
  if (!in.issue_ids && in.s_id) return kP1Id;
  if (!in.s_inputs_eq) return kP1Inputs;
  return kP1Ok;
}
// kP1Audit (without it every try is refused at `audit` while N2-MAT, on by default, counts the G phase). The binding
// audits count a later old-path reuse D by its source's identity: N2NoteReuse / NdBcrNoteReuse count D when the draw D
// copies from is counted. The lazy fill's in-frame hit leaves previous / cache naming the holder, which is never
// counted (QuestLeanTryBindings calls no audit hook; a lean hit skips the reuse block; holders are no audit's
// readers); the alias leaves them naming the in-frame source S. So D's count differs exactly when S is counted, and
// S's own visit is over (an observed P4a source), so that state is final. Counting the holder instead ("notify as the
// in-frame reuse does") would add draws the baseline never counts. N2-MAT: S in `bound` while the audit counts
// (n2_mat_audit_ never re-arms inside a walk: only N2PlanFrame sets it, N2NoteBound / N2NoteReuse only lower it). E9
// BCR: S in the audit list for an item still active (NdBcrNoteReuse's own test; an item is active once, the flag
// re-arms at a later install, so the list is read whatever the flag says). Null states (the feature off): nothing
// counts.
// The result is a mask of the audits that count S (kP1AuditBcr | kP1AuditN2; 0 = none: the term holds), so a refusal
// names its audit on c1rc (p1_audit_bcr / p1_audit_n2); `scanned` (optional) adds the entries read (p1_audit_scan: the
// term's cost on the recorder thread, about 0 while `bound` is empty in the G phase).
inline constexpr uint8_t kP1AuditBcr = 1, kP1AuditN2 = 2;
template <class Cmd, class N2Bound, class BcrAudit, class BcrItems>
uint8_t P1AuditCounts(const Cmd* src, bool n2_audit, const N2Bound* n2_bound, const BcrAudit* bcr_audit,
                      const BcrItems* bcr_items, uint32_t bcr_count, uint64_t* scanned = nullptr) {
  if (!src) return 0;
  uint8_t m = 0;
  uint64_t n = 0;
  if (bcr_audit && bcr_items)
    for (const auto& e : *bcr_audit) {
      ++n;
      if (e.first == src && e.second < bcr_count && (*bcr_items)[e.second].active) {
        m |= kP1AuditBcr;
        break;
      }
    }
  if (n2_audit && n2_bound)
    for (const Cmd* b : *n2_bound) {
      ++n;
      if (b == src) {
        m |= kP1AuditN2;
        break;
      }
    }
  if (scanned) *scanned += n;
  return m;
}
// A holder slot's P1 state (per PFT call; NdpBindSourceOf reads it only while the last PFT call ran P1): filled (eager,
// or lazily filled at its visit), lazy (reserved, not visited yet), aliased, a GCHECK twin (filled and visited for real;
// production uses it, NdpBindSourceOf compares it with the source it would have aliased), none (the lazy fill failed).
enum P1Slot : uint8_t { kPsFilled, kPsLazy, kPsAlias, kPsTwin, kPsNone };
// What NdpBindSourceOf returns for a slot: the pool slot, the alias, or none (fail_hold -- never a stale slot).
enum P1Use : uint8_t { kPuSlot, kPuAlias, kPuNone };
constexpr uint8_t P1UseOf(uint8_t state) {
  return state == kPsAlias ? uint8_t(kPuAlias) : (state == kPsLazy || state == kPsNone) ? uint8_t(kPuNone) : uint8_t(kPuSlot);
}
// The slots (parallel to the holder pool; grown with it). Every reservation and every eager fill of a P1 call rewrites
// its slot's state, alias and twin, so nothing of an earlier PFT call survives.
template <class Cmd, class Lazy>
struct P1Slots {
  std::vector<uint8_t> state;
  std::vector<const Cmd*> alias, twin;
  std::vector<Lazy> lazy;
  void Ensure(size_t n) {
    if (state.size() >= n) return;
    state.resize(n, kPsFilled);
    alias.resize(n, nullptr);
    twin.resize(n, nullptr);
    lazy.resize(n);
  }
  void Set(uint32_t k, uint8_t st, const Cmd* a = nullptr, const Cmd* t = nullptr) {
    Ensure(size_t(k) + 1);
    state[k] = st;
    alias[k] = a;
    twin[k] = t;
    if (st != kPsLazy) lazy[k] = Lazy{};
  }
  void Reserve(uint32_t k, const Lazy& z) {
    Set(k, kPsLazy);
    lazy[k] = z;
  }
  bool IsLazy(uint32_t k) const { return k < state.size() && state[k] == kPsLazy; }
  uint8_t StateOf(uint32_t k) const { return k < state.size() ? state[k] : uint8_t(kPsFilled); }
  void Clear() {
    state.clear();
    alias.clear();
    twin.clear();
    lazy.clear();
  }
};
// The binding results a record view copies from its source (ndp_live.inc NdpFillView, its last 16 statements): the
// twin compares a GCHECK twin's real holder with the source it would have aliased, field by field (a bit per field).
enum P1Field : uint8_t { kPfPrepared, kPfFailed, kPfRealImg, kPfRealSmp, kPfGuestNull, kPfViews, kPfPage, kPfCopy,
                         kPfImgEpoch, kPfSmpEpoch, kPfCacheEpoch, kPfTexIdx, kPfSmpIdx, kPfRealization, kPfSets,
                         kPfId, kPfCount };
template <class C>
uint32_t P1FieldDiff(const C& a, const C& b) {
  uint32_t bad = 0;
  const auto f = [&bad](bool differ, uint8_t bit) { bad |= differ ? (1u << bit) : 0u; };
  f(a.bindings_prepared != b.bindings_prepared, kPfPrepared);
  f(a.failed_texture_mask != b.failed_texture_mask, kPfFailed);
  f(a.realized_image_mask != b.realized_image_mask, kPfRealImg);
  f(a.realized_sampler_mask != b.realized_sampler_mask, kPfRealSmp);
  f(a.guest_null_texture_mask != b.guest_null_texture_mask, kPfGuestNull);
  f(a.quest_sampled_views != b.quest_sampled_views, kPfViews);
  f(a.descriptor_page != b.descriptor_page, kPfPage);
  f(a.descriptor_copy != b.descriptor_copy, kPfCopy);
  f(a.image_descriptor_epoch != b.image_descriptor_epoch, kPfImgEpoch);
  f(a.sampler_descriptor_epoch != b.sampler_descriptor_epoch, kPfSmpEpoch);
  f(a.cached_descriptor_epoch != b.cached_descriptor_epoch, kPfCacheEpoch);
  f(a.texture_descriptor_indices != b.texture_descriptor_indices, kPfTexIdx);
  f(a.sampler_descriptor_indices != b.sampler_descriptor_indices, kPfSmpIdx);
  f(a.binding_realization != b.binding_realization, kPfRealization);
  f(a.draw_descriptor_sets != b.draw_descriptor_sets, kPfSets);
  f(a.quest_binding_id != b.quest_binding_id, kPfId);
  return bad;
}
inline constexpr uint32_t kP1TwinEvery = 8;  // GCHECK frames: 1 eligible slot in 8 is the twin ( "Twin")

// ---- plan 4 / 5: the new paths' kinds in the O-CL-G oracle (per-path data) and kNcGNew ----
// A sampled native's new-path kind, disjoint by priority solo (an in-group solo drawn by GFAST; GO1) > fast (a non-solo
// native drawn by GFAST; GO1) > alias (any other native whose binding source is an aliased slot: P1). RC-P1 builds the
// alias kind; solo / fast exist as kinds (lines, rules, the round robin) and stay 0 until GO1 marks them.
enum NewKind : uint8_t { kNkSolo, kNkFast, kNkAlias, kNkCount };
inline constexpr std::array<const char*, kNkCount> kNkNames{"solo", "fast", "alias"};
constexpr uint8_t NkBit(uint8_t kind) { return uint8_t(1u << kind); }
constexpr uint8_t NewKindBits(bool solo, bool fast, bool alias) {
  return solo ? NkBit(kNkSolo) : fast ? NkBit(kNkFast) : alias ? NkBit(kNkAlias) : uint8_t(0);
}
// gta4_quest_c_ocl_nc 7 = kNcGNew: a B-only drop of one new-path native per G sample. Effective only with the G path
// (LiveGOn) and an rc bit that makes new-path natives (1: alias, 32: fast / solo); else the last 0 / 1 (as every value
// the bits do not admit, OclNcEffective). An atlas O-CL sample has no kNcGNew control: for it 7 is a value no bit
// admits, so it keeps the last 0 / 1 the atlas control read (OclNcAtlas).
inline constexpr uint32_t kNcGNew = 7;
constexpr uint32_t OclNcEffectiveRc(uint32_t ocl_nc, uint32_t bits, uint32_t last_ok, uint32_t rc) {
  return ocl_nc == kNcGNew ? ((LiveGOn(bits) && (rc & (kRcP1 | kRcGFast))) ? kNcGNew : last_ok)
                           : OclNcEffective(ocl_nc, bits, last_ok);
}
// The atlas O-CL control's value (ndp_live.inc NdpOclBBegin; RC-1): 7 keeps `last_ok` -- the last 0 / 1 the atlas
// read, as the base's range 0..6 kept the last accepted value when a stale args.txt set 7 after 1 -- with or without
// the rc bits (the base had no 7 at all); every other value reads exactly as OclNcEffective.
constexpr uint32_t OclNcAtlas(uint32_t ocl_nc, uint32_t bits, uint32_t last_ok) {
  return ocl_nc == kNcGNew ? last_ok : OclNcEffective(ocl_nc, bits, last_ok);
}
// The sample's new-path natives (their mirrors' indices, ascending; kind bits; index counts), filled at the sampled
// carriers' visits.
struct NewNat {
  size_t index = 0;
  uint8_t kinds = 0;
  uint32_t count = 0;
};
// The kNcGNew victim: the kind whose turn it is (round robin over the control samples: solo -> fast -> alias); a
// sample without a native of that kind tries the next kind; within the kind the native with the most indices (the
// first on a tie). None of any kind: nc_none, counted under the turn's kind.
struct NewVictim {
  size_t index = SIZE_MAX;
  uint8_t kind = kNkCount;
  uint8_t turn = kNkSolo;
};
inline NewVictim NewVictimOf(uint64_t round, const std::vector<NewNat>& nat) {
  NewVictim v;
  v.turn = uint8_t(round % kNkCount);
  for (uint8_t step = 0; step < kNkCount; ++step) {
    const uint8_t kind = uint8_t((v.turn + step) % kNkCount);
    const NewNat* best = nullptr;
    for (const NewNat& n : nat)
      if ((n.kinds & NkBit(kind)) && (!best || n.count > best->count)) best = &n;
    if (best) {
      v.index = best->index;
      v.kind = kind;
      return v;
    }
  }
  return v;
}
// One eye's visibility of a kNcGNew sample's victims (its B2 records, kGvrVictim): visible (one passed a fragment in
// the eye), invisible (every victim known to pass none in the eye), unknown (else: past kGVisMax, not available,
// refused, or a multiview record whose summed views passed fragments).
inline uint8_t NewVictimEye(const std::vector<GVisRec>& recs, const std::vector<GVisOut>& outs, uint32_t victims,
                            uint32_t eye) {
  uint32_t n = 0, invis = 0;
  for (size_t i = 0; i < recs.size() && i < outs.size(); ++i) {
    if (!(recs[i].flags & kGvrVictim)) continue;
    ++n;
    if (outs[i].eye[eye & 1u] == kGvVisible) return kGvVisible;
    if (outs[i].eye[eye & 1u] == kGvInvisible) ++invis;
  }
  return n && invis == n && n >= victims ? uint8_t(kGvInvisible) : uint8_t(kGvUnknown);
}
// The per-eye kNcGNew counters of one kind: vis (a visible victim: judged) with its PASS / DIFF, na (hidden: vacuous),
// unk (unknown) with its PASS (counted against the control: GVisJudged's rule), none (no new-path native: nc_none),
// inv (the eye INVALID).
enum New7 : uint8_t { kN7Vis, kN7VPass, kN7VDiff, kN7Na, kN7Unk, kN7UPass, kN7None, kN7Inv, kN7Count };
inline constexpr std::array<const char*, kN7Count> kN7Names{"vis", "vpass", "vdiff", "na", "unk", "upass", "none", "inv"};
using New7Eye = std::array<uint64_t, kN7Count>;

// ---- the windows (reset after each line) ----
// Worker (c1g-rc side=w): per assembly frame with LiveGOn latched whose G latch went live.
struct RcW {
  RcLatch latch;
  uint64_t g_live = 0;                         // G-live frames (the _pf denominator)
  uint64_t solo = 0, solo_list = 0, solo_head = 0;  // admitted solos (GO1; 0 in RC-0)
  std::array<uint64_t, kGsCount> solo_why{};   // the real decisions with 64 / 128 (GO1; 0 in RC-0)
  std::array<uint64_t, kGsCount> solo_dry{};   // PROBE: GSoloOf computed, not acted on
  uint64_t dry_n = 0;                          // ... decisions counted (sum of solo_dry)
  uint64_t peek_n = 0, peek_known = 0, peek_links = 0;  // PROBE: peeks taken / decided / N+1 linking
  std::array<uint64_t, kPkCount> peek_unk{};
  uint64_t peek_ns = 0, peek_timed = 0;        // 1 of 64 peeks timed
  // W2 peek check: at N+1's decision with prev = N valid, the real link against the peek
  uint64_t peek_chk = 0, peek_over = 0, peek_nochk = 0;
  uint64_t solo_peek_bad = 0;                  // a real link where the peek said none (must-zero)
  std::array<uint64_t, kHfCount> hfail{};      // PROBE: the head / list openers' first failing link item
  uint8_t shape = kShpNone;                    // RC-GO1 W6: the slow-shape guard the last G latch applied
  bool AnyMustZero() const { return solo_peek_bad != 0; }
};
// Recorder (c1rc): per recorded frame with gta4_quest_c latched with 1024.
inline constexpr size_t kFaCount = 5;
inline constexpr std::array<const char*, kFaCount> kFaNames{"src", "due", "merge", "rip", "after"};
struct RcR {
  RcLatch latch;
  // P1: lazily reserved slots visited (the gate evaluated), aliased, why each visit was (not) aliased (ok = aliased or
  // the twin), lazy fills (gate refusals and twins), lazy fills that failed (must 0), twin comparisons and their
  // mismatches (must 0), the field side check on even G mirror carriers (ran / mismatches, must 0)
  uint64_t p1_try = 0, p1_alias = 0, p1_lazy_fill = 0, p1_lazy_fail = 0, p1_twin = 0, p1_twin_bad = 0;
  // the audit-gate fix: visits / aliases while a binding audit counted (nd_bcr_audit_ || n2_mat_audit_, the term
  // that refused every such visit before the fix); p1_why[audit] = the visits whose source an audit counts
  uint64_t p1_audit_try = 0, p1_audit_alias = 0;
  // the refusals at `audit` the term really cost (the gate without it, the inputs compare included, would alias: <=
  // p1_why[audit], which also books visits a later term refuses), each audit's share of the refusals (a visit both
  // count adds to both), the audit entries P1AuditCounts scanned (sum over the tries)
  uint64_t p1_audit_lost = 0, p1_audit_n2 = 0, p1_audit_bcr = 0, p1_audit_scan = 0;
  uint64_t g_field_chk = 0, field_bad = 0;
  std::array<uint64_t, kP1Count> p1_why{};
  // A0 NdpRecMatOf (PROBE): calls, MRU misses, scanned entries (sum / max of one call), 512-clears
  uint64_t rm_calls = 0, rm_mru_miss = 0, rm_scan_sum = 0, rm_scan_max = 0, rm_clears = 0;
  // A0 the atlas fast native in five parts (PROBE, 1 of 16 under ndp_timed)
  std::array<uint64_t, kFaCount> fa_ns{};
  uint64_t fa_timed = 0;
  // A0 NdAfRunsBeforeDraw's look-ahead by its final n (PROBE, 1 of 16 under ndp_timed): [n1, run]
  std::array<uint64_t, 2> pred_ns{}, pred_timed{};
  // L1 / L2 / P2 / O-0 (0 before their slices)
  uint64_t tmemo = 0, tmemo_bad = 0, l1_merge_chk = 0, l1_merge_bad = 0, l1_claim_chk = 0, l1_claim_bad = 0;
  uint64_t l2_delta = 0, l2_twin = 0, l2_twin_bad = 0, fill_twin = 0, fill_bad = 0, o0_twin = 0, o0_bad = 0;
  bool AnyMustZero() const {
    return p1_twin_bad || p1_lazy_fail || field_bad || tmemo_bad || l1_merge_bad || l1_claim_bad || l2_twin_bad ||
           fill_bad || o0_bad;
  }
};
// Recorder (c1g-rc side=r): per recorded frame with LiveGOn latched.
enum GFastWhy : uint8_t { kFwNct, kFwOclgS, kFwClsChk, kFwQuery, kFwCount };
inline constexpr std::array<const char*, kFwCount> kFwNames{"nct", "oclg_s", "cls_chk", "query"};
enum GFastFrameWhy : uint8_t { kFfBit, kFfWalk, kFfHead, kFfR3Debt, kFfR7, kFfE9, kFfCull, kFfS1, kFfOg, kFfR3Oracle,
                               kFfSh, kFfRf, kFfLight, kFfGmXcmd, kFfCount };
inline constexpr std::array<const char*, kFfCount> kFfNames{"bit", "walk", "head", "r3_debt", "r7", "e9", "cull",
                                                            "s1", "og", "r3_oracle", "sh", "rf", "light", "gm_xcmd"};
enum SoloSlowWhy : uint8_t { kSsMode, kSsDue, kSsScope, kSsBind, kSsRefuse, kSsCount };
inline constexpr std::array<const char*, kSsCount> kSsNames{"mode", "due", "scope", "bind", "refuse"};
static_assert(kSsMode == 0 && kSsBind == 3, "SoloShapeOf reads the slow reasons by index");
// ---- RC-GO1 R1: GFAST, the G fast single (recorder, bit 32) ----
// The frame gate (ndp_live.inc NdpGFastFrameLatch, once per recorded frame after the rc latch): first failing term,
// counted gfast_frame_why[] on frames that request bit 32. `walk` first: a frame without a walk (NdpWalkFrameLatch: no
// native, not quiet, or the walk not configured) is counted there and only there (RC-1: RcIgnoredR keeps 32 latched
// while the walk is configured); `bit` = 32 not in the recorder latch for another reason (a tripwire). head =
// NdAfHeadGate's frame terms (lean bit 64, no census / gcull / debug drop); r3_debt = R3 chain debt (e) awaits its
// e_next (nd_r3_chain_frame_ & 8); then the probe frames, S1 (the S1 tail calls have no G guard) and every per-draw
// oracle / census hook of the old body (O-G, O-M1, O-SH, O-RF, R1 light, X-CMD): their hooks are no-ops on production
// frames, refusing them here keeps the R1 table short.
struct GFastFrameIn {
  bool bit = false, walk = false, head = false, r3_debt = false, r7 = false, e9 = false, cull = false, s1 = false;
  bool og = false, r3_oracle = false, sh = false, rf = false, light = false, gm_xcmd = false;
};
constexpr uint8_t GFastFrameWhyOf(const GFastFrameIn& f) {
  return !f.walk      ? uint8_t(kFfWalk)
         : !f.bit     ? uint8_t(kFfBit)
         : !f.head    ? uint8_t(kFfHead)
         : f.r3_debt  ? uint8_t(kFfR3Debt)
         : f.r7       ? uint8_t(kFfR7)
         : f.e9       ? uint8_t(kFfE9)
         : f.cull     ? uint8_t(kFfCull)
         : f.s1       ? uint8_t(kFfS1)
         : f.og       ? uint8_t(kFfOg)
         : f.r3_oracle ? uint8_t(kFfR3Oracle)
         : f.sh       ? uint8_t(kFfSh)
         : f.rf       ? uint8_t(kFfRf)
         : f.light    ? uint8_t(kFfLight)
         : f.gm_xcmd  ? uint8_t(kFfGmXcmd)
                      : uint8_t(kFfCount);
}
// The per-draw refusals (NdpGFastOk; fastg_why[]): an NC-T hit (the native takes the opener's fields on the visible
// path), an O-CL-G sample whose S would be this draw (S is taken only at a non-view command: NdpOclGAtDraw returns at
// once for a view, so this stays 0 by construction -- evaluated, never assumed), the class-check sample on G check
// frames (1 in kFastClsEvery G natives stays kSlowG, so the old body keeps class coverage), an occlusion query (fire /
// water / translucent queries: frames with them are not quiet, so never on a walk frame -- a tripwire).
inline constexpr uint32_t kFastClsEvery = 16;
inline constexpr uint32_t kFastMergeEvery = 64;  // F7: 1 in 64 GFAST natives runs the merge scan (fastg_merge_chk)
constexpr uint8_t GFastWhyOf(bool nct, bool oclg_s, bool cls_chk, bool query) {
  return nct ? uint8_t(kFwNct) : oclg_s ? uint8_t(kFwOclgS) : cls_chk ? uint8_t(kFwClsChk) : query ? uint8_t(kFwQuery)
                                                                                               : uint8_t(kFwCount);
}
// W6: why a solo native was drawn kSlowG (the fast chain's slow reason, a failed binding source, or a GFAST refusal --
// frame gate, per-draw, or the latch without 32).
constexpr uint8_t SoloSlowOf(bool bind, bool refused, uint8_t slow_mode_due_scope) {
  return bind ? uint8_t(kSsBind) : refused ? uint8_t(kSsRefuse) : slow_mode_due_scope;
}
// The GFAST path's own skip / fail counters (the atlas path's c1live-r skip[] / fail stay the atlas'; F9: "G variants
// of every fail / skip counter"): the shadow skip, the off checks, an unresolved target, an SH1 drop, a draw
// RecordIndexedPrimitive refused.
enum GFastSk : uint8_t { kFsSkip, kFsOff, kFsTarget, kFsDrop, kFsFail, kFsCount };
inline constexpr std::array<const char*, kFsCount> kFsNames{"skip", "off", "target", "drop", "fail"};
struct RcGR {
  RcLatch latch;
  // GFAST (R1; 0 before RC-GO1)
  uint64_t fastg = 0;
  std::array<uint64_t, kFwCount> fastg_why{};
  std::array<uint64_t, kFfCount> gfast_frame_why{};
  uint64_t fastg_ns = 0, fastg_timed = 0, fastg_skip = 0, fastg_win = 0, fastg_win_chk = 0, fastg_merge_chk = 0;
  uint64_t fastg_merge_bad = 0, fastg_entry_open = 0, fastg_cut_other = 0;
  std::array<uint64_t, kFsCount> fastg_sk{};  // (RC-GO1: the GFAST path's skips / fails, GFastSk)
  // W6 the recorder side of the solos (0 before RC-GO1): solo natives reached, drawn by GFAST, drawn kSlowG (by slow
  // reason); the slow-shape guard this window's counts publish for the worker's next windows (SoloShapeOf)
  uint64_t solo_nat = 0, solo_fast = 0, solo_slowg = 0;
  std::array<uint64_t, kSsCount> solo_slow_why{};
  uint8_t solo_shape = kShpNone;
  // A0 (PROBE, 1 of 16 under ndp_timed): an expanded G opener's loop iteration [lone, head] and its PFT visit; the G
  // carrier block
  std::array<uint64_t, 2> op_ns{}, op_timed{};
  uint64_t op_pft_ns = 0, op_pft_timed = 0, g_blk_ns = 0, g_blk_timed = 0;
  // plan 4 (per-path data; RC-P1 builds the alias kind): on control-free O-CL-G samples, per kind, the natives of the
  // kind that passed fragments in an eye the sample is exact in ([kind][eye]), and the both-eye exact samples holding a
  // native of the kind
  std::array<std::array<uint64_t, 2>, kNkCount> px_vnat{};
  std::array<uint64_t, kNkCount> px_nsmp{};
  // plan 5 (kNcGNew, gta4_quest_c_ocl_nc 7): per kind, per eye ([kind][eye][New7])
  std::array<std::array<New7Eye, 2>, kNkCount> new7{};
  bool AnyMustZero() const { return fastg_win || fastg_merge_bad || fastg_entry_open || fastg_cut_other; }
};

// One control-free O-CL-G sample with both eyes compared (`ev` per eye; `kinds_in` = the kinds its natives hold) --
// per kind, the natives of the kind that passed fragments in an eye the sample is exact in, and the both-eye exact
// sample holding the kind (the per-kind floors count these:, run_validate C_RC_PX_FLOOR).
inline void RcKindsPlain(RcGR& r, const std::vector<GVisRec>& recs, const std::vector<GVisOut>& outs,
                         const std::array<GEye, 2>& ev, uint8_t kinds_in) {
  for (size_t i = 0; i < recs.size() && i < outs.size(); ++i) {
    if (!(recs[i].flags & kGvrNative) || !recs[i].kind) continue;
    for (uint8_t k = 0; k < kNkCount; ++k) {
      if (!(recs[i].kind & NkBit(k))) continue;
      for (uint32_t e = 0; e < 2; ++e)
        if (ev[e] == kGeExact && outs[i].eye[e] == kGvVisible) ++r.px_vnat[k][e];
    }
  }
  if (ev[0] == kGeExact && ev[1] == kGeExact)
    for (uint8_t k = 0; k < kNkCount; ++k)
      if (kinds_in & NkBit(k)) ++r.px_nsmp[k];
}
// One kNcGNew sample whose victim is of `kind` (B left its mirror out, B2 queried it), per eye by the victim's
// visibility in that eye.
inline void RcNewSample(RcGR& r, uint8_t kind, const std::vector<GVisRec>& recs, const std::vector<GVisOut>& outs,
                        uint32_t victims, const std::array<GEye, 2>& ev) {
  if (kind >= kNkCount) return;
  for (uint32_t e = 0; e < 2; ++e) {
    New7Eye& c = r.new7[kind][e];
    if (ev[e] == kGeInvalid) {
      ++c[kN7Inv];
      continue;
    }
    const uint8_t v = NewVictimEye(recs, outs, victims, e);
    const bool pass = ev[e] == kGeExact;
    if (v == kGvVisible) {
      ++c[kN7Vis];
      ++c[pass ? kN7VPass : kN7VDiff];
    } else if (v == kGvInvisible) {
      ++c[kN7Na];
    } else {
      ++c[kN7Unk];
      if (pass) ++c[kN7UPass];
    }
  }
}
// A kNcGNew sample with no new-path native of any kind (nc_none, under the turn's kind, both eyes).
inline void RcNewNone(RcGR& r, uint8_t turn) {
  if (turn >= kNkCount) return;
  ++r.new7[turn][0][kN7None];
  ++r.new7[turn][1][kN7None];
}

// A scope-exit call (the glue's stamps that must close on every return of a long function, e.g. nd_af_runs.inc's
// look-ahead: the lambda reaches the renderer's private members where a separate RAII type could not).
template <class F>
struct RcAtExit {
  F f;
  ~RcAtExit() { f(); }
};
template <class F>
RcAtExit(F) -> RcAtExit<F>;

// Verdicts: OFF (the line's slice not latched), RC_*_FAIL (a must-zero or an ignored bit), RC_*_OK.
inline const char* RcVerdict(const RcLatch& l, bool must, const char* fail, const char* ok) {
  if (!l.frames) return "OFF";
  return (must || l.ign_frames) ? fail : ok;
}

namespace rc_detail {
struct Put {
  char* buf;
  size_t cap, n = 0;
  template <class... A>
  void operator()(const char* fmt, A... args) {
    if (n >= cap) return;
    const int k = std::snprintf(buf + n, cap - n, fmt, args...);
    if (k > 0) n = (n + size_t(k) < cap) ? n + size_t(k) : cap - 1;
  }
};
template <class Names, class Arr>
void Array(Put& put, const char* key, const Names& names, const Arr& v) {
  put(" %s[", key);
  for (size_t i = 0; i < names.size(); ++i) put("%s%s", i ? "," : "", names[i]);
  put("%s", "]=");
  for (size_t i = 0; i < names.size(); ++i) put("%s%llu", i ? "," : "", (unsigned long long)v[i]);
}
inline double Avg(uint64_t ns, uint64_t k) { return k ? double(ns) / double(k) : 0.0; }
inline void Latch(Put& put, const RcLatch& l, const char* side) {
  put(" frames=%llu rc_%s=%u rc_mix_%s=%llu rc_ign_%s=%llu rc_ign_mask_%s=%u probe_frames=%llu",
      (unsigned long long)l.frames, side, l.rc, side, (unsigned long long)l.mix, side, (unsigned long long)l.ign_frames,
      side, l.ign_mask, (unsigned long long)l.probe_frames);
}
}  // namespace rc_detail

// `GTA4C c1rc b=<gta4_quest_c> ...` (recorder, every window while 1024 is latched).
inline std::string RcLineR(const RcR& r, uint32_t bits) {
  char buf[2048];
  rc_detail::Put put{buf, sizeof(buf)};
  using rc_detail::Avg;
  put("GTA4C c1rc b=%u", bits);
  rc_detail::Latch(put, r.latch, "r");
  put(" p1_try=%llu p1_alias=%llu p1_lazy_fill=%llu p1_lazy_fail=%llu p1_twin=%llu p1_twin_bad=%llu p1_audit_try=%llu "
      "p1_audit_alias=%llu p1_audit_lost=%llu p1_audit_n2=%llu p1_audit_bcr=%llu p1_audit_scan=%llu g_field_chk=%llu "
      "field_bad=%llu",
      (unsigned long long)r.p1_try, (unsigned long long)r.p1_alias, (unsigned long long)r.p1_lazy_fill,
      (unsigned long long)r.p1_lazy_fail, (unsigned long long)r.p1_twin, (unsigned long long)r.p1_twin_bad,
      (unsigned long long)r.p1_audit_try, (unsigned long long)r.p1_audit_alias, (unsigned long long)r.p1_audit_lost,
      (unsigned long long)r.p1_audit_n2, (unsigned long long)r.p1_audit_bcr, (unsigned long long)r.p1_audit_scan,
      (unsigned long long)r.g_field_chk, (unsigned long long)r.field_bad);
  rc_detail::Array(put, "p1_why", kP1Names, r.p1_why);
  put(" rm[calls,mru_miss,scan_sum,scan_max,clears]=%llu,%llu,%llu,%llu,%llu", (unsigned long long)r.rm_calls,
      (unsigned long long)r.rm_mru_miss, (unsigned long long)r.rm_scan_sum, (unsigned long long)r.rm_scan_max,
      (unsigned long long)r.rm_clears);
  put("%s", " fa_ns[");
  for (size_t i = 0; i < kFaCount; ++i) put("%s%s", i ? "," : "", kFaNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kFaCount; ++i) put("%s%.0f", i ? "," : "", Avg(r.fa_ns[i], r.fa_timed));
  put(" fa_timed=%llu pred_ns[n1,run]=%.0f,%.0f pred_timed[n1,run]=%llu,%llu", (unsigned long long)r.fa_timed,
      Avg(r.pred_ns[0], r.pred_timed[0]), Avg(r.pred_ns[1], r.pred_timed[1]), (unsigned long long)r.pred_timed[0],
      (unsigned long long)r.pred_timed[1]);
  put(" tmemo=%llu tmemo_bad=%llu l1_merge_chk=%llu l1_merge_bad=%llu l1_claim_chk=%llu l1_claim_bad=%llu "
      "l2_delta=%llu l2_twin=%llu l2_twin_bad=%llu fill_twin=%llu fill_bad=%llu o0_twin=%llu o0_bad=%llu",
      (unsigned long long)r.tmemo, (unsigned long long)r.tmemo_bad, (unsigned long long)r.l1_merge_chk,
      (unsigned long long)r.l1_merge_bad, (unsigned long long)r.l1_claim_chk, (unsigned long long)r.l1_claim_bad,
      (unsigned long long)r.l2_delta, (unsigned long long)r.l2_twin, (unsigned long long)r.l2_twin_bad,
      (unsigned long long)r.fill_twin, (unsigned long long)r.fill_bad, (unsigned long long)r.o0_twin,
      (unsigned long long)r.o0_bad);
  put(" verdict=%s", RcVerdict(r.latch, r.AnyMustZero(), "RC_R_FAIL", "RC_R_OK"));
  return std::string(buf, put.n);
}
// `GTA4C c1g-rc side=r b=<gta4_quest_c> ...` (recorder, every window while LiveGOn is latched).
inline std::string RcGLineR(const RcGR& r, uint32_t bits) {
  char buf[4096];  // (RC-P1: the per-kind px / kNcGNew arrays)
  rc_detail::Put put{buf, sizeof(buf)};
  using rc_detail::Avg;
  const double f = r.latch.frames ? double(r.latch.frames) : 1.0;
  put("GTA4C c1g-rc side=r b=%u", bits);
  rc_detail::Latch(put, r.latch, "r");
  put(" fastg=%llu", (unsigned long long)r.fastg);
  rc_detail::Array(put, "fastg_why", kFwNames, r.fastg_why);
  rc_detail::Array(put, "gfast_frame_why", kFfNames, r.gfast_frame_why);
  put(" fastg_ns=%.0f fastg_timed=%llu fastg_skip=%llu fastg_win=%llu fastg_win_chk=%llu fastg_merge_chk=%llu "
      "fastg_merge_bad=%llu fastg_entry_open=%llu fastg_cut_other=%llu",
      Avg(r.fastg_ns, r.fastg_timed), (unsigned long long)r.fastg_timed, (unsigned long long)r.fastg_skip,
      (unsigned long long)r.fastg_win, (unsigned long long)r.fastg_win_chk, (unsigned long long)r.fastg_merge_chk,
      (unsigned long long)r.fastg_merge_bad, (unsigned long long)r.fastg_entry_open,
      (unsigned long long)r.fastg_cut_other);
  rc_detail::Array(put, "fastg_sk", kFsNames, r.fastg_sk);  // (RC-GO1)
  put(" solo_nat_pf=%.2f solo_fast_pf=%.2f solo_slowg_pf=%.2f", double(r.solo_nat) / f, double(r.solo_fast) / f,
      double(r.solo_slowg) / f);
  rc_detail::Array(put, "solo_slow_why", kSsNames, r.solo_slow_why);
  put(" solo_shape=%s", kShpNames[r.solo_shape < kShpCount ? r.solo_shape : 0]);  // (RC-GO1 W6)
  put(" op_ns[lone,head]=%.0f,%.0f op_timed[lone,head]=%llu,%llu op_pft_ns=%.0f op_pft_timed=%llu g_blk_ns=%.0f "
      "g_blk_timed=%llu",
      Avg(r.op_ns[0], r.op_timed[0]), Avg(r.op_ns[1], r.op_timed[1]), (unsigned long long)r.op_timed[0],
      (unsigned long long)r.op_timed[1], Avg(r.op_pft_ns, r.op_pft_timed), (unsigned long long)r.op_pft_timed,
      Avg(r.g_blk_ns, r.g_blk_timed), (unsigned long long)r.g_blk_timed);
  {
    std::array<uint64_t, kNkCount> l{}, rr{};
    for (size_t k = 0; k < kNkCount; ++k) {
      l[k] = r.px_vnat[k][0];
      rr[k] = r.px_vnat[k][1];
    }
    rc_detail::Array(put, "px_vnat_l", kNkNames, l);
    rc_detail::Array(put, "px_vnat_r", kNkNames, rr);
    rc_detail::Array(put, "px_nsmp", kNkNames, r.px_nsmp);
    static constexpr const char* kEye[2] = {"l", "r"};
    char key[32];
    for (size_t k = 0; k < kNkCount; ++k)
      for (size_t e = 0; e < 2; ++e) {
        std::snprintf(key, sizeof(key), "new7_%s_%s", kNkNames[k], kEye[e]);
        rc_detail::Array(put, key, kN7Names, r.new7[k][e]);
      }
  }
  put(" verdict=%s", RcVerdict(r.latch, r.AnyMustZero(), "RC_GR_FAIL", "RC_GR_OK"));
  return std::string(buf, put.n);
}
// `GTA4C c1g-rc side=w b=<gta4_quest_c> g=<gta4_quest_c_g> ...` (worker, every window while LiveGOn is latched).
inline std::string RcGLineW(const RcW& w, uint32_t bits, uint32_t c_g) {
  char buf[2048];
  rc_detail::Put put{buf, sizeof(buf)};
  const double f = w.g_live ? double(w.g_live) : 1.0;
  put("GTA4C c1g-rc side=w b=%u g=%u", bits, c_g);
  rc_detail::Latch(put, w.latch, "w");
  put(" g_live=%llu solo_pf=%.2f solo_list_pf=%.2f solo_head_pf=%.2f", (unsigned long long)w.g_live,
      double(w.solo) / f, double(w.solo_list) / f, double(w.solo_head) / f);
  rc_detail::Array(put, "solo_why", kGsNames, w.solo_why);
  rc_detail::Array(put, "solo_dry", kGsNames, w.solo_dry);
  put(" dry_n=%llu peek_n=%llu peek_known=%llu peek_links=%llu", (unsigned long long)w.dry_n,
      (unsigned long long)w.peek_n, (unsigned long long)w.peek_known, (unsigned long long)w.peek_links);
  rc_detail::Array(put, "peek_unk", kPkNames, w.peek_unk);
  put(" peek_ns=%.0f peek_timed=%llu peek_chk=%llu peek_over=%llu peek_nochk=%llu solo_peek_bad=%llu",
      rc_detail::Avg(w.peek_ns, w.peek_timed), (unsigned long long)w.peek_timed, (unsigned long long)w.peek_chk,
      (unsigned long long)w.peek_over, (unsigned long long)w.peek_nochk, (unsigned long long)w.solo_peek_bad);
  rc_detail::Array(put, "hfail", kHfNames, w.hfail);
  put(" solo_shape_w=%s", kShpNames[w.shape < kShpCount ? w.shape : 0]);  // (RC-GO1 W6)
  put(" verdict=%s", RcVerdict(w.latch, w.AnyMustZero(), "RC_W_FAIL", "RC_W_OK"));
  return std::string(buf, put.n);
}

}  // namespace quest_ndp
