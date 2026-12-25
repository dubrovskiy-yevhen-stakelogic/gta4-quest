// What the R3 items share. Part of
// quest/deferred. Standalone (std only): included by the nd_r3_*.inc files inside
// rex::graphics::gta4_native (graphics_system.cpp) and by host tests; #pragma once makes a
// second include a no-op.
//
// OWNERSHIP (phases R3..R3.7):
//   * this header: bits of gta4_quest_nd_loads / gta4_quest_nd_chain, the per-frame latch
//     g_nd_r3, the oracle protocol (reference mask, fold events), the shared counters;
//   * the cvar gta4_quest_nd_loads is DEFINED ONCE, in quest/deferred/nd_r3.inc.
//     Everyone else reads it through g_nd_r3.loads (latched by NdR3LatchFrame) or
//     REXCVAR_GET (declared below when rex/cvar.h is in). Do not define it again.
//   * the latch NdR3LatchFrame (nd_r3_clears.inc) runs once per recorded frame at the top of
//     RecordNativeFrame, right after NdLaLatch and before NdR3Latch of nd_r3.inc (before any
//     item decides anything). It is NOT idempotent and has that one call site: other items read g_nd_r3 after it (their own
//     latch goes after it). It clears the per-frame part of the state below.
//   * the cvar gta4_quest_nd_chain is DEFINED ONCE, in quest/deferred/nd_r3_plan.inc (R3, D1
//     + the planner). It is latched once per frame into g_nd_r3.chain by NdR3PlanPrepare at the
//     top of PrepareFrameTextures (the prepare walk plans with it; the record of the same frame
//     keeps it). NdR3PlanFrame (RecordNativeFrame, after NdR3Latch and before NdR3ChainFrameStart / the first
//     command) sets g_nd_r3.old_path / chain_reference_mask and pays the debts the frame cannot
//     carry. D items read their bit through NdR3WantChain (false on old-path frames).
//
// ORACLE PROTOCOL. Items decide through NdR3Want(bit) = the latched bit and not forced to today's path (C1, C2; M1 of
// nd_r3.inc latches nd_r3_m1_ from NdR3Want(kNdR3LoadM1)
// in NdR3Latch, which runs after NdR3LatchFrame). A macro-oracle (R3, gta4_quest_nd_r3_oracle; its NdR3Latch runs after
// NdR3LatchFrame) that records the old path of an item for reference sets the item's bit in g_nd_r3.reference_mask
// after the latch and before the item's decision point (for the whole frame); it is cleared at the next latch. Every
// applied fold appends an NdR3Event (bounded, kNdR3MaxEvents per frame):
// the oracle sees which images an item changed, with which value and over which per-eye
// render areas. Micro-oracles of C1 / C2 (gta4_quest_nd_r3_micro_oracle N, nd_r3_clears.inc)
// sample one fold per item on every N-th latched frame: that fold runs today's path and the
// reference content is read back and compared with the folded value (no event is pushed for a
// sampled fold: it did not happen; `reference` is reserved for oracles that push one). Micro
// samples never change the picture.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "nd_r3_plan_logic.h"

// --- gta4_quest_nd_loads bits -------------------------------------------------
inline constexpr uint32_t kNdR3LoadC2 = 1u << 0;  // clear_materialize takes kResolveClear
inline constexpr uint32_t kNdR3LoadC3 = 1u << 1;  // known clear across frames (R3, conditional)
inline constexpr uint32_t kNdR3LoadM1 = 1u << 2;  // H1 + S1 + H2 one pass
inline constexpr uint32_t kNdR3LoadW1 = 1u << 3;  // eye-window copies
inline constexpr uint32_t kNdR3LoadC1 = 1u << 4;  // pending clears (T4 path) on through nd_loads
inline constexpr uint32_t kNdR3LoadKnown = 0x1Fu;
// quest/nfg/n2_cvars.inc: the nd_loads bits gta4_quest_n2 adds for the frame (bit 4 HDR -> kNdR3LoadC2 with
// gta4_quest_clear_materialize on). Written by N2Latch on the recorder thread before NdR3LatchFrame / NdR3Latch read
// the cvar; 0 while N2 is off (default).
inline uint32_t g_nd_r3_n2_loads = 0;

// --- gta4_quest_nd_chain bits (owners R3..R3.7) -------------------------------
inline constexpr uint32_t kNdR3ChainD1 = 1u << 0;
inline constexpr uint32_t kNdR3ChainD2 = 1u << 1;
inline constexpr uint32_t kNdR3ChainD3 = 1u << 2;
inline constexpr uint32_t kNdR3ChainD4 = 1u << 3;
inline constexpr uint32_t kNdR3ChainD5 = 1u << 4;
inline constexpr uint32_t kNdR3ChainKnown = 0x1Fu;

// Items (counters, events). Order fixed: logs and tests use the indices.
enum NdR3ItemId : uint32_t {
  kNdR3ItemC1 = 0,
  kNdR3ItemC2,
  kNdR3ItemC3,
  kNdR3ItemM1,
  kNdR3ItemW1,
  kNdR3ItemD1,
  kNdR3ItemD2,
  kNdR3ItemD3,
  kNdR3ItemD4,
  kNdR3ItemD5,
  kNdR3ItemCount
};
inline constexpr const char* kNdR3ItemNames[kNdR3ItemCount] = {"c1", "c2", "c3", "m1", "w1",
                                                                "d1", "d2", "d3", "d4", "d5"};

// NdR3Rect (a per-eye render area), the W1 / D1a decisions and the debt table NdR3Debts:
// nd_r3_plan_logic.h (std only; also included by the stereo layer and the host tests).

// One applied (or micro-sampled) fold. Identities are Vulkan handles as integers.
struct NdR3Event {
  uint32_t item = kNdR3ItemCount;
  uint32_t frame = 0;
  uint64_t command_index = 0;    // the command whose scope took the fold
  uint64_t image = 0;            // VkImage written by the fold (left eye / shared)
  uint64_t right_image = 0;      // its right-eye twin (0: shared / not stereo)
  uint32_t right_layer = 0;      // Layered twin: layer of the right eye
  uint32_t format = 0;           // VkFormat of `image`
  uint32_t aspects = 0;          // VkImageAspectFlags folded (colour 1, depth 2, stencil 4)
  uint32_t stereo_kind = 0;      // quest_stereo::ScopeTreatment::kind
  NdR3Rect left, right;          // render areas of the fold, per eye
  std::array<uint32_t, 4> bits{};  // colour: VkClearColorValue.float32 bits; depth: [0] float
                                   // bits, [1] stencil
  bool reference = false;        // micro-oracle sample: today's path ran, value checked
};
inline constexpr size_t kNdR3MaxEvents = 64;

// Counters: per item, up to 16 named slots (slot 0 = applied by convention).
struct NdR3ItemCounters {
  const char* const* names = nullptr;  // registered by the item's owner (NdR3RegisterReasons)
  uint32_t name_count = 0;
  std::array<uint64_t, 16> v{};
};

// Recorder thread only (RecordNativeFrame and what it calls); no locking.
struct NdR3FrameState {
  uint64_t latch_count = 0;        // latches since start (readback guards)
  uint32_t frame = UINT32_MAX;     // submitted frame of the last latch
  uint32_t loads = 0;              // gta4_quest_nd_loads & kNdR3LoadKnown, latched
  uint32_t chain = 0;              // gta4_quest_nd_chain & kNdR3ChainKnown, latched by
                                   // NdR3PlanFrame (nd_r3_plan.inc; 0 until then / when off)
  uint32_t reference_mask = 0;     // loads bits forced to today's path this frame (oracles)
  uint32_t chain_reference_mask = 0;  // chain bits forced to today's path this frame
  bool old_path = false;           // NdR3PlanFrame: this frame takes the old path for every
                                   // chain item (oracle / diagnostic / probe frame)
  uint32_t sample_mask = 0;        // micro-oracle: items whose next fold is sampled this frame
  bool micro_frame = false;        // this frame is a micro-oracle frame
  std::array<NdR3Event, kNdR3MaxEvents> events{};
  size_t event_count = 0;
  uint64_t events_dropped = 0;
  uint32_t report_frames = 0;      // latched frames since the last counter line
  std::array<NdR3ItemCounters, kNdR3ItemCount> counters{};
};
inline NdR3FrameState g_nd_r3;

// The item's bit is latched and not forced to today's path by an oracle.
inline bool NdR3Want(uint32_t load_bit) {
  return ((g_nd_r3.loads & ~g_nd_r3.reference_mask) & load_bit) != 0;
}
// The same for gta4_quest_nd_chain items (D1..D5): latched, not forced to today's path by an
// oracle, and not an old-path frame (NdR3PlanFrame latches both after NdR3LatchFrame).
inline bool NdR3WantChain(uint32_t chain_bit) {
  return !g_nd_r3.old_path && ((g_nd_r3.chain & ~g_nd_r3.chain_reference_mask) & chain_bit) != 0;
}

// ---- R3 D1 / planner contract with the other D items (nd_r3_plan.inc) -----------------------
// * Debt (a) (kNdR3DebtA, D1a: d529 = P4's depth / stencil values over P4's per-eye areas) is
//   opened with NdR3DebtSet when P4 (the resolve clear of d529 before ps41) is not recorded; its
//   payload (value, areas, VkImage / view) lives in nd_r3_plan.inc. It is settled
//     - discharged (NdR3DebtSupersede): the first later scope attaching d529 load-op CLEARs depth
//       and stencil over areas containing the debt's (NdR3AreaCovered; normally next frame's P-2);
//     - paid (an explicit per-eye-area clear, quest_stereo::NdClearEyeDepthStencil) before any
//       other observer: a scope attaching d529 otherwise, a resolve reading / clearing d529, the
//       start of a frame where D1 is off or the frame takes the old path (g_nd_r3.old_path).
// * Every payment of (a) and every write of G that D1's list (g_nd_r3_plan) named as dropped but
//   that is recorded after all (P4 kept, ps41 with its depth-stencil) is preceded by
//   NdR3PayDebts(command_buffer, mask incl. kNdR3DebtB, ...): an open debt (b) (805 served from G)
//   is paid first (copies before clears).
// * g_nd_r3_plan (ND_R3_PLAN_SHARED) is filled by NdR3PlanPrepare at the top of
//   PrepareFrameTextures (before NdR3ChainPlanFrame) with P4's and ps41's NativeCommand* when D1 is
//   on (gta4_quest_nd_chain & 1, latched there into g_nd_r3.chain for the frame).
inline void NdR3Count(uint32_t item, uint32_t slot, uint64_t n = 1) {
  if (item < kNdR3ItemCount && slot < 16) g_nd_r3.counters[item].v[slot] += n;
}
inline void NdR3RegisterReasons(uint32_t item, const char* const* names, uint32_t count) {
  if (item >= kNdR3ItemCount) return;
  g_nd_r3.counters[item].names = names;
  g_nd_r3.counters[item].name_count = count < 16 ? count : 16;
}
inline NdR3Event* NdR3PushEvent(uint32_t item) {
  if (g_nd_r3.event_count >= kNdR3MaxEvents) {
    ++g_nd_r3.events_dropped;
    return nullptr;
  }
  NdR3Event& e = g_nd_r3.events[g_nd_r3.event_count++];
  e = NdR3Event{};
  e.item = item;
  e.frame = g_nd_r3.frame;
  return &e;
}

#ifdef REXCVAR_DECLARE
// Defined once in quest/deferred/nd_r3.inc (same namespace as the including .inc).
REXCVAR_DECLARE(uint32_t, gta4_quest_nd_loads);
#endif

// --- Cross-frame debts ----------------------------------------------------------
// ND_R3_DEBTS_API guards the definition. A D-item that skipped a write the old path would have
// made records it as an open debt; the exact skipped operation is recorded "before its first
// observer" by the debt's PAYER, a callback the item's owner registers. NdR3PayDebts pays in
// the spec order (b) -> (c) -> (d) -> (a) -> (e): copies before clears (805 and 807 are copied
// from G / RT0 before those are cleared). Recorder thread only.
#ifndef ND_R3_DEBTS_API
#define ND_R3_DEBTS_API 1
enum NdR3DebtId : uint32_t {
  kNdR3DebtA = 0,  // (a) d529 = values of P4 (D1a) / = Z (D1b)       owner D1
  kNdR3DebtB,      // (b) 805 = copy of G                              owner D2
  kNdR3DebtC,      // (c) 806 = alias(G)                               owner D5
  kNdR3DebtD,      // (d) 807 = RT0                                    owner D4
  kNdR3DebtE,      // (e) RT0 = V with the treatment of P7             owner D4
  kNdR3DebtCount
};
inline constexpr const char* kNdR3DebtNames[kNdR3DebtCount] = {"a", "b", "c", "d", "e"};
inline constexpr uint32_t kNdR3DebtPayOrder[kNdR3DebtCount] = {kNdR3DebtB, kNdR3DebtC, kNdR3DebtD,
                                                                kNdR3DebtA, kNdR3DebtE};
// Why a debt is paid (counters, logcat).
enum NdR3PayReason : uint32_t {
  kNdR3PayFrameStart = 0,  // this frame goes the old way for the item / an observer precedes it
  kNdR3PayObserver,        // a reader outside the known set (host pass) right before it reads
  kNdR3PayWriter,          // copy-on-write: a writer of the debt's source is about to record
  kNdR3PayFrameEnd,        // the next frame cannot pay it exactly (window change predicted)
  kNdR3PayRelease,         // an image of the debt is about to be released / device teardown
  kNdR3PayReasonCount
};
inline constexpr const char* kNdR3PayReasonNames[kNdR3PayReasonCount] = {
    "start", "observer", "writer", "end", "release"};
// Payer: records the debt's operation into `command_buffer` (a VkCommandBuffer, outside any
// rendering scope). True: paid (closed). False: could not pay (the debt is dropped as LOST and
// counted: a correctness loss the oracle and the counters must show).
using NdR3DebtPayer = bool (*)(void* context, void* command_buffer, uint32_t debt, uint32_t reason);
struct NdR3Debts {
  uint32_t open = 0;  // bit per NdR3DebtId
  std::array<uint32_t, kNdR3DebtCount> since_frame{};
  std::array<NdR3DebtPayer, kNdR3DebtCount> payer{};
  std::array<void*, kNdR3DebtCount> context{};
  std::array<std::array<uint64_t, kNdR3PayReasonCount>, kNdR3DebtCount> paid{};
  std::array<uint64_t, kNdR3DebtCount> opened{}, superseded{}, lost{};
};
inline NdR3Debts g_nd_r3_debts;

inline bool NdR3DebtOpen(uint32_t debt) {
  return debt < kNdR3DebtCount && (g_nd_r3_debts.open >> debt) & 1u;
}
// Opens (or re-opens: the newer skipped write replaces the older one) a debt with its payer.
inline void NdR3DebtSet(uint32_t debt, NdR3DebtPayer payer, void* context, uint32_t frame) {
  if (debt >= kNdR3DebtCount) return;
  NdR3Debts& d = g_nd_r3_debts;
  if ((d.open >> debt) & 1u) ++d.superseded[debt];
  d.open |= 1u << debt;
  d.payer[debt] = payer;
  d.context[debt] = context;
  d.since_frame[debt] = frame;
  ++d.opened[debt];
}
// Closes a debt without paying: its content was overwritten by the old path's own write (e.g.
// the next resolve into 805 copies G again) before any observer.
inline void NdR3DebtSupersede(uint32_t debt) {
  if (!NdR3DebtOpen(debt)) return;
  g_nd_r3_debts.open &= ~(1u << debt);
  ++g_nd_r3_debts.superseded[debt];
}
// Pays the open debts of `mask` in the spec order. Returns the mask paid.
inline uint32_t NdR3PayDebts(void* command_buffer, uint32_t mask, uint32_t reason) {
  NdR3Debts& d = g_nd_r3_debts;
  uint32_t paid = 0;
  for (uint32_t i = 0; i < kNdR3DebtCount; ++i) {
    const uint32_t debt = kNdR3DebtPayOrder[i];
    if (!((d.open & mask) >> debt & 1u)) continue;
    d.open &= ~(1u << debt);  // before the call: a payer may open another debt
    const bool ok = d.payer[debt] && d.payer[debt](d.context[debt], command_buffer, debt, reason);
    if (ok) {
      paid |= 1u << debt;
      if (reason < kNdR3PayReasonCount) ++d.paid[debt][reason];
    } else {
      ++d.lost[debt];
    }
  }
  return paid;
}
#endif  // ND_R3_DEBTS_API

// --- Plan-time channel between D-items (prepare walk, before recording) --------------------
// ND_R3_PLAN_SHARED: D1 lists the commands (NativeCommand*, as const void*: the prepare walk's
// texture_commands and the record loop's current_frame_ entries are the same objects; their
// INDICES differ by temporal prefilter draws) of the frame being prepared whose writes of G
// (d529) it will NOT record (P4's depth clear, ps41's depth-stencil attachment): D2 (R3,
// nd_r3_chain.inc) then does not end its rename of 805 -> G at them. D1's planner fills it before
// NdR3ChainPlanFrame runs (top of PrepareFrameTextures) and sets `frame`; D2 reads it only when
// `frame` is the frame being prepared. Empty (the default, D1 absent / off): every write of G
// ends the rename with a copy-on-write (correct, no saving).
#ifndef ND_R3_PLAN_SHARED
#define ND_R3_PLAN_SHARED 1
struct NdR3PlanShared {
  uint32_t frame = UINT32_MAX;                // submitted frame the list belongs to
  std::array<const void*, 8> g_writes_dropped{};  // NativeCommand* of the dropped writes
  uint32_t g_writes_dropped_count = 0;
  // D2 at VRS >= 2x2 (R4 0x10 only): the submitted frame whose D2 window (NdR3ChainPlanFrame)
  // passed D1's dropped writes, and which of them (bit i = g_writes_dropped[i], the window may
  // end between P4 and ps41). From that prepare on D2 OWNS
  // them: at record P4 is deferred as debt (a) and ps41 keeps G attached without writing it
  // ("transparent") whatever D1 / R4 decide later (NdR3D1Defer / NdR3D1Ps41 / NdR3DebtScope).
  // Reset by NdR3PlanPrepare. UINT32_MAX / 0: none.
  uint32_t d2_through_frame = UINT32_MAX;
  uint32_t d2_through_mask = 0;
  // P4 (g_writes_dropped[0]) may become debt (a) by its prepare-time shape (NdR3D2P4Ownable; set by
  // NdR3PlanPrepare): under 0x10 D2's window passes P4 only then.
  bool p4_ownable = false;
  // R4 fault injection, negative control (gta4_quest_nd_r4_force_miss_mode & 4): the frame whose
  // record side ignores d2_through_frame (today's path: a miss is a wrong frame). Set by
  // NdR4FrameStart.
  uint32_t d2_failsafe_off_frame = UINT32_MAX;
};
inline NdR3PlanShared g_nd_r3_plan;
// Index of `command` in the frame's dropped-write list (-1: not listed).
inline int NdR3PlanGWriteDroppedIndex(uint32_t frame, const void* command) {
  if (g_nd_r3_plan.frame != frame || !command) return -1;
  for (uint32_t i = 0; i < g_nd_r3_plan.g_writes_dropped_count && i < 8; ++i)
    if (g_nd_r3_plan.g_writes_dropped[i] == command) return int(i);
  return -1;
}
inline bool NdR3PlanGWriteDropped(uint32_t frame, const void* command) {
  return NdR3PlanGWriteDroppedIndex(frame, command) >= 0;
}
// D2's window passed THIS dropped write of the frame (plan side, the fail-safe ignored).
inline bool NdR3D2Owns(uint32_t frame, const void* command) {
  if (g_nd_r3_plan.d2_through_frame != frame) return false;
  const int i = NdR3PlanGWriteDroppedIndex(frame, command);
  return i >= 0 && ((g_nd_r3_plan.d2_through_mask >> i) & 1u) != 0;
}
// ... and the fail-safe is not switched off (the record side also requires D2's window to be open
// at that command: NdR3D2InWindow).
inline bool NdR3D2Through(uint32_t frame, const void* command) {
  return NdR3D2Owns(frame, command) && g_nd_r3_plan.d2_failsafe_off_frame != frame;
}
#endif  // ND_R3_PLAN_SHARED

// gta4_quest_nd_chain is defined once in quest/deferred/nd_r3_plan.inc, included before
// nd_r3_chain.inc, which reads it with REXCVAR_GET.
