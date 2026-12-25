// The std-only decisions of the buffer write-watch extension behind gta4_quest_watch_s4 (bits). The watch itself
// (gta4_quest_buffer_watch, graphics_system.cpp QuestBufferWatch*) proves a captured vertex / index buffer
// unwritten since its capture; CaptureBufferResource then skips the per-frame sampled shadow compare. This file
// holds what step 1 adds:
//   * DecideReprove   - the re-proof gate of QuestBufferWatchRangeMatches (today's gate with bit 1 off; bit 1
//                       closes hole (a): a buffer larger than the per-frame re-proof byte budget was never
//                       re-proved, so one whose first-capture arm was refused stayed unwatched for the session);
//   * FrameRefusal / Fallback / GateCounter - which counter a refusal, a fallback or a gate goes to;
//   * Oracle          - the same-frame oracle's sampler (every N-th skip, per-frame byte budget, size cap);
//   * OracleMismatch  - a mismatch the oracle saw: a race (the buffer is no longer watch-clean: a write was
//                       stamped before it landed) or a real miss of the watch;
//   * EqualFull / EqualRange - the oracle compares;
//   * JudgeProt / JudgeAlias - the page-protection control (bit 16; with the SDK's all-alias watch a still-proved
//                       page read-write in another alias is a FAIL: pc_alias_bad);
//   * JudgePos        - the positive control (bit 4: a renderer-owned page written through the watch must stamp);
//   * Verdict / FormatLine - the 5 s "GTA4WATCH s4" line.
// Renderer glue: quest/cpu/watch_s4.inc. Host test: quest/cpu/tests/watch_s4_tests.cpp
// (bash quest/cpu/tests/run_watch_s4_tests.sh). Included at global scope by graphics_system.cpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace quest_ws4 {

// gta4_quest_watch_s4 bits. Every bit only acts while gta4_quest_buffer_watch is latched on. Every answer
// CaptureBufferResource returns is today's answer as long as the watch is sound (every write to a proved
// buffer's bytes is stamped before it lands); the oracle (bit 2) and the controls (bits 4, 16) test that
// assumption, they do not replace it.
enum Bits : uint32_t {
  kReproveBig = 1,      // one re-proof per frame of a buffer larger than the re-proof byte budget (hole (a))
  kOracle = 2,          // same-frame oracle: every N-th skip also runs the sampled and the full compare
  kPosControl = 4,      // positive control: a renderer-owned guest page armed, written by a worker -> must stamp
  kRecaptureSkip = 8,   // a dirty-flagged recapture whose matching entry is still watch-clean skips its full compare
  kProtControl = 16,    // once per window: one page of a clean proved buffer must be read-only (deferred query)
  kAllBits = 31,
};

// Size caps on the title thread (one buffer may be up to 64 MiB): a bit-1 re-proof (protect + full compare) and
// an oracle sample larger than these never run; they stay today's path (gate_huge / or_too_big).
inline constexpr uint64_t kBigReproveMaxBytes = 4u << 20;
inline constexpr uint64_t kOracleMaxBytes = 4u << 20;

// Window counters (totals over one "GTA4WATCH s4" line). The first block mirrors the per-frame counts
// (BufferWatchCounts), the rest is step 1's own.
enum Counter : uint32_t {
  kFrames,          // captured Presents with the watch latched on
  kArms,            // protect calls (first captures + re-proofs)
  kSkipCalls,       // sampled compares skipped (clean proved buffers)
  kSkipBytes,       // bytes those compares would have read (the slice length)
  kValidated,       // Validate mode: clean buffers still compared
  kMissed,          // ... found different (must be 0)
  kFullChecked,     // Validate mode: clean buffers compared in full
  kMissedFull,      // ... found different (must be 0)
  kDirty,           // proved buffers found written (proof dropped)
  kReproved,        // re-proved after a write / a late enable (incl. kReprovedBig)
  kRefused,         // arms refused (sum of the kRef* below)
  kCallbacks,       // watch invalidation callbacks (write faults, Release/Decommit/Protect, file reads, readback)
  kArmFirst,        // arms on a handle's first capture
  kBorrowed,        // recaptures that kept the matching entry's clean proof
  kReprovedBig,     // bit 1: re-proofs of buffers over the byte budget
  kFbUnproved,      // fallbacks to today's compare: never proved
  kFbWritten,       // ... proved, then written (the dirty case)
  kFbValidate,      // ... clean, but validate mode
  kFbDistrust,      // ... clean, but the session distrusts the watch (an oracle miss)
  kRefVma,          // arm refusals: VMA guard
  kRefFrameArms,    // ... 16 arms per frame used
  kRefZero,         // ... size 0
  kRefBlacklist,    // ... handle armed 4 times (for good)
  kRefNotPhysical,  // ... not guest physical memory / two heaps / past 512 MiB (for good)
  kRefAccess,       // ... pages not read-write in this alias (for good)
  kRefProtect,      // ... the SDK's all-alias arm failed to protect (mprotect, the VMA limit; retried later)
  kGateKnown,       // call-site gates: a known handle's recapture does not arm (re-proved later)
  kGateLocked,      // ... guest-locked or the session fast-path fallback
  kGateMismatch,    // re-proof gate: today's compare did not match
  kGateNoGuest,     // ... no guest pointer
  kGateRefused,     // ... refused for good before
  kGateYoung,       // ... captured < 8 frames ago
  kGateBudget,      // ... the frame's 256 KiB re-proof budget used (retried next frame)
  kGateBig,         // ... larger than the budget: never (bit 1 off) / this frame's big re-proof used (bit 1)
  kGateHuge,        // ... bit 1: larger than kBigReproveMaxBytes (never re-proved)
  kRecapSkip,       // bit 8: recapture full compares skipped
  kRecapBytes,      // ... their bytes
  kOrChecks,        // bit 2: oracle samples
  kOrBytes,         // ... bytes compared in full
  kOrPending,       // ... samples deferred by the frame byte budget
  kOrTooBig,        // ... picks larger than kOracleMaxBytes (not sampled, the next skip is)
  kOrRace,          // ... a mismatch on a buffer no longer clean: a write raced the sample (stamped; not a miss)
  kOrBadSampled,    // ... the sampled compare differed on a still-clean buffer (must be 0)
  kOrBadFull,       // ... the full compare differed on a still-clean buffer (must be 0)
  kPosChecks,       // bit 4: positive controls judged
  kPosMissed,       // ... the worker's write left no newer epoch (must be 0)
  kPosUnprotected,  // ... the armed page was not read-only before the write (must be 0)
  kPosInconclusive, // ... allocation / query failed or the task was dropped
  kPosCross,        // ... of them written through another alias of the page (all-alias watch: every other window)
  kPcChecks,        // bit 16: protection queries judged (the proof's own alias)
  kPcProtected,     // ... page read-only (good)
  kPcInconclusive,  // ... written since (epoch newer) or the query failed
  kPcBad,           // ... read-write with no newer epoch: a write would not have been seen (must be 0)
  kPcAliasRo,       // ... the same physical page in another alias: read-only
  kPcAliasRw,       // ... read-write (SDK without the all-alias watch: a title write there would be missed, the
                    //     normal state; with it: only after a stamped write since the proof)
  kPcAliasBad,      // ... all-alias watch: read-write with no newer epoch (must be 0: hole 1b open)
  kPcAliasOther,    // ... no access / query failed / not mapped
  // The SDK's all-alias watch (rex::memory::g_physical_watch_stats, per window; 0 without it).
  kSdkAliasArm,     // system pages protected in an alias whose page table does not have them committed
  kSdkXalias,       // write faults stamped on such a page (a write the old SDK would have missed)
  kSdkCommit,       // commits with write access over watched pages, stamped first (hole 1a)
  kSdkRecov,        // stale-protection recoveries, stamped and unwatched in all aliases first
  kSdkSibPages,     // system pages unwatched in another alias by one invalidation
  kSdkProtFail,     // mprotect failures on arm / unwatch (must be 0)
  kCount
};

inline constexpr std::array<const char*, kCount> kCounterNames = {
    "frames",        "arms",           "skip",         "skip_bytes",    "validated",       "missed",
    "full",          "missed_full",    "dirty",        "reproved",      "refused",         "callbacks",
    "arm_first",     "borrowed",       "reproved_big", "fb_unproved",   "fb_written",      "fb_validate",
    "fb_distrust",   "ref_vma",        "ref_frame",    "ref_zero",      "ref_black",       "ref_nonphys",
    "ref_access",    "ref_prot",       "gate_known",     "gate_locked",  "gate_mismatch", "gate_noguest",    "gate_refused",
    "gate_young",    "gate_budget",    "gate_big",     "gate_huge",     "recap_skip",      "recap_bytes",
    "or_checks",     "or_bytes",       "or_pending",   "or_too_big",    "or_race",         "or_bad_sampled",
    "or_bad_full",   "pos",            "pos_missed",   "pos_unprot",    "pos_inconclusive", "pos_xalias",
    "pc_checks",     "pc_ro",          "pc_inconclusive", "pc_bad",     "pc_alias_ro",     "pc_alias_rw",
    "pc_alias_bad",  "pc_alias_other", "sdk_alias_arm", "sdk_xalias",   "sdk_commit",      "sdk_recov",
    "sdk_sib_pages", "sdk_protfail"};
static_assert(kCounterNames[kCount - 1] != nullptr, "a counter without a name");

// ---- re-proof gate (QuestBufferWatchRangeMatches) -------------------------------------------------------------
enum class Reprove : uint8_t { kGo, kGoBig, kMismatch, kNoGuest, kRefused, kYoung, kBudget, kBig, kHuge };

// Today's gate is
//   matches && guest && !refused && age >= min_age && frame_bytes + size <= budget
// and DecideReprove returns kGo exactly then (host test). With reprove_big a buffer that can never fit the
// budget (size > budget) and is at most big_cap gets kGoBig once per frame (big_used: one was armed this frame);
// it is not charged to the byte budget, so the small re-proofs of the frame keep theirs. kGoBig only changes
// when a proof appears, never an answer: a re-proof arms first and then compares in full, as today's.
constexpr Reprove DecideReprove(bool matches, bool has_guest, bool refused, uint32_t age, uint32_t min_age,
                                uint64_t size, uint64_t frame_bytes, uint64_t budget, bool big_used,
                                bool reprove_big, uint64_t big_cap = kBigReproveMaxBytes) {
  if (!matches) return Reprove::kMismatch;
  if (!has_guest) return Reprove::kNoGuest;
  if (refused) return Reprove::kRefused;
  if (age < min_age) return Reprove::kYoung;
  if (frame_bytes + size <= budget) return Reprove::kGo;
  if (size > budget) {
    if (!reprove_big) return Reprove::kBig;
    if (size > big_cap) return Reprove::kHuge;
    return big_used ? Reprove::kBig : Reprove::kGoBig;
  }
  return Reprove::kBudget;
}
constexpr bool IsGo(Reprove r) { return r == Reprove::kGo || r == Reprove::kGoBig; }
// The counter of a non-go gate (kCount for kGo / kGoBig).
constexpr Counter GateCounter(Reprove r) {
  switch (r) {
    case Reprove::kMismatch: return kGateMismatch;
    case Reprove::kNoGuest: return kGateNoGuest;
    case Reprove::kRefused: return kGateRefused;
    case Reprove::kYoung: return kGateYoung;
    case Reprove::kBudget: return kGateBudget;
    case Reprove::kBig: return kGateBig;
    case Reprove::kHuge: return kGateHuge;
    default: return kCount;
  }
}

// ---- refusals and fallbacks ----------------------------------------------------------------------------------
// QuestBufferWatchArm's first test is `vma_guard || frame_full || !size`; the counter of the reason in that
// order (called only when the test held).
constexpr Counter FrameRefusal(bool vma_guard, bool frame_full) {
  return vma_guard ? kRefVma : frame_full ? kRefFrameArms : kRefZero;
}
// QuestBufferWatchRangeMatches past its skip: why today's compare runs. A clean buffer reaches it only in
// validate mode or while the session distrusts the watch.
constexpr Counter Fallback(bool clean, bool proved_before, bool validate) {
  if (clean) return validate ? kFbValidate : kFbDistrust;
  return proved_before ? kFbWritten : kFbUnproved;
}

// ---- compares --------------------------------------------------------------------------------------------------
// NativeBufferShadowPayloadRangeMatches (native_frame_scheduling.h), restated std-only.
inline bool EqualRange(const uint8_t* guest, const uint8_t* captured, size_t size, size_t offset, size_t length) {
  if (!guest || !captured || !length || offset > size || length > size - offset) return false;
  return !std::memcmp(guest + offset, captured + offset, length);
}
// NativeBufferShadowPayloadMatches, restated std-only.
inline bool EqualFull(const uint8_t* guest, const uint8_t* captured, size_t size) {
  if (!guest || !captured) return false;
  return !std::memcmp(guest, captured, size);
}

// ---- oracle sampler --------------------------------------------------------------------------------------------
// Every period-th skip is compared in full in the same frame (before the skip's answer is used). A pick that
// would pass the frame byte budget is deferred to the next skip (kPending); the first pick of a frame may pass
// the budget up to max_bytes; a pick larger than max_bytes is never sampled (kTooBig) and the next skip is due.
enum class Pick : uint8_t { kNo, kPick, kPending, kTooBig };
struct Oracle {
  uint32_t since = 0;        // skips since the last pick
  uint64_t frame_bytes = 0;  // bytes compared this frame
  void NewFrame() { frame_bytes = 0; }
  Pick Next(uint32_t period, uint64_t size, uint64_t budget, uint64_t max_bytes = kOracleMaxBytes) {
    if (++since < (period ? period : 1)) return Pick::kNo;
    if (size > max_bytes) {
      since = period;  // stays due
      return Pick::kTooBig;
    }
    if (frame_bytes && frame_bytes + size > budget) {
      since = period;  // stays due
      return Pick::kPending;
    }
    since = 0;
    frame_bytes += size;
    return Pick::kPick;
  }
};

// A sample that differed. Writes to a watched page are stamped before they land (the fault's callback stamps,
// then unprotects; Release / Decommit / Protect stamp before the change), so a buffer whose bytes differ while
// it is still clean (re-checked after the compare, behind an acquire fence) is a real miss of the watch; one no
// longer clean was written concurrently, legitimately: a race, today's answer, no distrust.
constexpr Counter OracleMismatch(bool still_clean, bool sampled_equal) {
  if (!still_clean) return kOrRace;
  return sampled_equal ? kOrBadFull : kOrBadSampled;
}

// ---- protection control ----------------------------------------------------------------------------------------
enum class ProtAccess : uint8_t { kPending, kReadOnly, kReadWrite, kOther, kFailed };
// One page of a clean proved buffer, queried off the hot threads (QueryProtect) in the alias the proof armed,
// judged later with the page's write epoch at judge time: read-only = protected (good); read-write while the
// epoch is still <= the proof's serial = the protection is gone and nothing stamped it (a write there would be
// missed: must never happen; e.g. a commit over committed pages); read-write with a newer epoch = written
// legitimately since; anything else inconclusive.
constexpr Counter JudgeProt(ProtAccess access, uint64_t page_epoch, uint64_t serial) {
  if (access == ProtAccess::kReadOnly) return kPcProtected;
  if (access == ProtAccess::kReadWrite) return page_epoch <= serial ? kPcBad : kPcInconclusive;
  return kPcInconclusive;
}
// The same physical page in another alias (0xA0 / 0xC0 / 0xE0). The SDK maps every view read-write at start
// (Memory::MapViews). Without the all-alias watch (exact false: rex::runtime::g_physical_watch_all_aliases unset)
// EnableAccessCallbacks protects only the aliases whose page table has the page committed, so another alias is
// normally read-write: a title write through it would fault nowhere and stamp nothing (hole 1b); counted, not a
// verdict (the SDK's normal state). With it (exact) every alias of a watched page is protected and every
// invalidation unwatches all of them, so read-write while the page's epoch is still <= the proof's serial means a
// write there would be missed: pc_alias_bad (must be 0); read-write with a newer epoch was written legitimately.
constexpr Counter JudgeAlias(ProtAccess access, bool exact = false, uint64_t page_epoch = 0, uint64_t serial = 0) {
  if (access == ProtAccess::kReadOnly) return kPcAliasRo;
  if (access == ProtAccess::kReadWrite) return exact && page_epoch <= serial ? kPcAliasBad : kPcAliasRw;
  return kPcAliasOther;
}

// ---- positive control ------------------------------------------------------------------------------------------
// A renderer-owned guest physical page (never seen by the title) is armed through the watch, then a worker thread
// queries its protection and writes one byte through the page's own alias: the fault must stamp the page with an
// epoch newer than the arm's serial. State the worker leaves (atomic): kPending until it ran.
enum class PosState : uint8_t { kPending, kWroteProtected, kWroteUnprotected, kWroteUnknown };
// The counters of one judged control (kPosChecks is counted by the caller). n_out: how many were written.
inline uint32_t JudgePos(PosState state, uint64_t page_epoch, uint64_t serial, Counter out[2]) {
  uint32_t n = 0;
  if (state == PosState::kWroteUnprotected) out[n++] = kPosUnprotected;
  if (state == PosState::kWroteUnknown) out[n++] = kPosInconclusive;
  if (page_epoch <= serial) out[n++] = kPosMissed;
  return n;
}

// ---- line ------------------------------------------------------------------------------------------------------
// FAIL on any must-be-zero counter; otherwise PASS once every enabled check has judged samples in the window.
inline const char* Verdict(uint32_t bits, const uint64_t* c) {
  if (c[kOrBadSampled] || c[kOrBadFull] || c[kPosMissed] || c[kPosUnprotected] || c[kPcBad] || c[kMissed] ||
      c[kMissedFull] || c[kPcAliasBad] || c[kSdkProtFail])
    return "FAIL";
  if (!(bits & (kOracle | kPosControl | kProtControl))) return "no-oracle";
  if ((bits & kOracle) && !c[kOrChecks]) return "no-samples";
  if ((bits & kPosControl) && !c[kPosChecks]) return "no-control";
  if ((bits & kProtControl) && !c[kPcChecks]) return "no-control";
  return "PASS";
}

// alias_exact: the SDK's all-alias watch in effect (rex::memory::PhysicalWatchAllAliases).
inline std::string FormatLine(double seconds, bool active, bool validate, uint32_t bits, uint32_t period,
                              bool distrust, const uint64_t* c, bool alias_exact = false) {
  char head[256];
  const double frames = c[kFrames] ? double(c[kFrames]) : 1.0;
  std::snprintf(head, sizeof(head),
                "GTA4WATCH s4 secs=%.1f watch=%u validate=%u bits=%u n=%u distrust=%u alias_exact=%u "
                "skip/f=%.1f skip_kb/f=%.2f fallback/f=%.1f callbacks/f=%.2f",
                seconds, unsigned(active), unsigned(validate), unsigned(bits), unsigned(period),
                unsigned(distrust), unsigned(alias_exact), double(c[kSkipCalls]) / frames, double(c[kSkipBytes]) / frames / 1024.0,
                double(c[kFbUnproved] + c[kFbWritten] + c[kFbValidate] + c[kFbDistrust]) / frames,
                double(c[kCallbacks]) / frames);
  std::string line = head;
  char item[48];
  for (uint32_t i = 0; i < kCount; ++i) {
    std::snprintf(item, sizeof(item), " %s=%llu", kCounterNames[i], (unsigned long long)c[i]);
    line += item;
  }
  line += " verdict=";
  line += Verdict(bits, c);
  return line;
}

// ---- small helpers ---------------------------------------------------------------------------------------------
// Rotation of the bit-16 candidate (which skip of a window, which page of its buffer): Fibonacci hashing.
constexpr uint32_t Mix(uint32_t seq) { return uint32_t((uint64_t(seq) * 0x9E3779B97F4A7C15ull) >> 32); }

}  // namespace quest_ws4
