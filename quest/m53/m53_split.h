// Split wiring: the pure logic of the static / dynamic split of the sun atlas, std only, host-tested by
// quest/m53/tests/m53_tests.cpp (mutants -DM53_MUTANT=<n>, quest/m53/tests/run_m53_tests.sh):
//   - the bits a T-hold record carries (Record::drive_bits 0x08..0x80) and the recorder's feedback byte
//     (Feedback::drive_pad),
//   - the plan word main -> render (filter, run, layer id, oracle role),
//   - SplitPlanner: the main thread's per-frame plan (run start / capture / dynamic / end, triggers, refusals, fuse,
//     the oracle sandwich),
//   - Resolve: the render thread's decision table (pairing verdict x plan x T-hold state -> record bits / after-effect),
//   - RecSplit: the recorder's per-title-frame stage machine and refusal list,
//   - TripGuard (GPU time of the copies), OracleCompare (texture 15 of A1 / B / A2).
// Fail closed everywhere: anything not proven is today's T-hold frame (filter All, no bits) or an Abort (texture 15
// keeps the previous complete atlas).
#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "m53/m53_logic.h"

namespace quest_m53 {

// ---- record bits (Record::drive_bits; T-hold uses 1 / 2 / 4) -------------------------------------------------------
inline constexpr uint8_t kM53KindMask = 0x18, kM53IdMask = 0x60, kM53OracleTag = 0x80;
inline constexpr uint8_t kM53Mask = kM53KindMask | kM53IdMask | kM53OracleTag;
inline constexpr uint32_t kM53IdShift = 5;
static_assert((kM53Mask & 7) == 0, "T-hold's drive bits 1 / 2 / 4 stay free");
enum class SplitKind : uint8_t { kNone = 0, kCapture = 1, kDynamic = 2, kAbort = 3 };

inline uint8_t PackBits(SplitKind k, uint32_t id, bool tag) {
  return uint8_t((uint32_t(k) << 3) | ((id & 3u) << kM53IdShift) | (tag ? kM53OracleTag : 0u));
}
inline SplitKind KindOfBits(uint8_t b) { return SplitKind((b & kM53KindMask) >> 3); }
inline uint32_t IdOfBits(uint8_t b) { return (b & kM53IdMask) >> kM53IdShift; }
inline bool TagOfBits(uint8_t b) { return (b & kM53OracleTag) != 0; }

// ---- feedback byte (Feedback::drive_pad, recorder -> title) ---------------------------------------------------------
struct RecFb {
  uint32_t faults = 0;  // 3-bit wrapping counter
  bool tripped = false, snap_valid = false, able = false;
  uint32_t snap_id = 0;
};
inline uint8_t PackFb(const RecFb& f) {
  return uint8_t((f.faults & 7u) | (f.tripped ? 8u : 0u) | (f.snap_valid ? 16u : 0u) | ((f.snap_id & 3u) << 5) |
                 (f.able ? 128u : 0u));
}
inline RecFb UnpackFb(uint8_t b) {
  RecFb f;
  f.faults = b & 7u;
  f.tripped = (b & 8u) != 0;
  f.snap_valid = (b & 16u) != 0;
  f.snap_id = (b >> 5) & 3u;
  f.able = (b & 128u) != 0;
  return f;
}
// New faults between two feedback bytes (the counter wraps at 8; the title reads every Present, the recorder writes
// at most one fault per title frame, so a delta above 7 cannot happen between two reads).
inline uint32_t FaultDelta(uint32_t prev, uint32_t now) { return (now - prev) & 7u; }

// ---- the plan word (main -> render, one per producer parity) -------------------------------------------------------
// 0 = empty (no plan: the frame is today's). bits 0-1 filter, 2 run, 3 run_start, 4 force_redraw, 5 oracle tag,
// 6 abort (the scan raced the publish), 7 always 1 (non-empty), 8-9 layer id, 10-11 oracle role, 16.. seq.
enum OracleRole : uint8_t { kRoleNone = 0, kRoleA1 = 1, kRoleB = 2, kRoleA2 = 3 };
struct PlanWord {
  Filter filter = Filter::kAll;
  bool run = false, run_start = false, force_redraw = false, tag = false, abort = false;
  uint32_t id = 0;
  OracleRole role = kRoleNone;
  uint32_t seq = 0;
};
inline uint64_t PackPlan(const PlanWord& w) {
  return uint64_t(uint32_t(w.filter) & 3u) | (w.run ? 4u : 0u) | (w.run_start ? 8u : 0u) |
         (w.force_redraw ? 16u : 0u) | (w.tag ? 32u : 0u) | (w.abort ? 64u : 0u) | 128u | ((w.id & 3u) << 8) |
         ((uint32_t(w.role) & 3u) << 10) | (uint64_t(w.seq) << 16);
}
inline constexpr uint64_t kPlanAbortBit = 64;
inline PlanWord UnpackPlan(uint64_t v) {
  PlanWord w;
  if (!v) return w;
  w.filter = Filter(v & 3u);
  w.run = (v & 4u) != 0;
  w.run_start = (v & 8u) != 0;
  w.force_redraw = (v & 16u) != 0;
  w.tag = (v & 32u) != 0;
  w.abort = (v & 64u) != 0;
  w.id = uint32_t(v >> 8) & 3u;
  w.role = OracleRole((v >> 10) & 3u);
  w.seq = uint32_t(v >> 16);
  return w;
}

// ---- the plan slots (main -> scans, main -> render), one pair per producer parity ---------------------------------
// Two words per parity (blocking 1): the scan word is cleared / written by the main thread and read only by the scan
// hooks (sub_821D6DD0, the size cull); the render word is written only by the main thread's publish for that parity
// (main frame M overwrites what main frame M-2 left) and emptied only by the render thread's take. Main frame M
// clearing the NEXT parity's scan word can no longer erase the word render frame M-1 is about to take. "May this
// frame be filtered" when the render word is empty is sequence bookkeeping (the last published run word against the
// last taken word), not a time window.
struct SplitSlots {
  std::atomic<uint64_t> scan_word[2] = {0, 0};
  std::atomic<uint64_t> render_word[2] = {0, 0};
  std::atomic<uint64_t> hash[2] = {0, 0};     // SstHash of the producer slot +16..+191 after the hold (main)
  std::atomic<uint32_t> scans[2] = {0, 0};    // sun scans of this parity's main frame so far (the order check)
  std::atomic<uint32_t> pub_run_seq{0};       // seq of the last published run word (0: none yet)

  // The basis of main frame M (parity pp), before planning: the next main frame's scan side starts empty.
  void MainBegin(uint32_t pp) {
    scan_word[(pp ^ 1u) & 1u].store(0, std::memory_order_seq_cst);
    scans[(pp ^ 1u) & 1u].store(0, std::memory_order_seq_cst);
#if M53_MUTANT == 16
    render_word[(pp ^ 1u) & 1u].store(0, std::memory_order_seq_cst);  // mutant: the old single-word slot clear
#endif
  }
  // The render word main frame M-2 left in this parity, if it was a run word nobody took (the render thread stopped
  // deciding, or it lags two main frames): the main thread refuses (`untaken`) and faults.
  bool Untaken(uint32_t pp) const {
    const uint64_t v = render_word[pp & 1u].load(std::memory_order_seq_cst);
    return v && (v & 4u);  // (bit 2: run)
  }
  void Publish(uint32_t pp, uint64_t word, uint64_t basis_hash, bool run, uint32_t seq) {
    hash[pp & 1u].store(basis_hash, std::memory_order_seq_cst);
    render_word[pp & 1u].store(word, std::memory_order_seq_cst);
    scan_word[pp & 1u].store(word, std::memory_order_seq_cst);
    if (run) pub_run_seq.store(seq, std::memory_order_seq_cst);
  }
  // A scan raced the publish: the render frame of this word aborts.
  void MarkAbort(uint32_t pp, uint64_t abort_bit) {
    render_word[pp & 1u].fetch_or(abort_bit, std::memory_order_seq_cst);
    scan_word[pp & 1u].fetch_or(abort_bit, std::memory_order_seq_cst);
  }
  // The render thread's take for consumer parity c, in two steps (the old order "read p / c, then exchange" let the
  // main thread flip and publish this parity's NEXT word between the two, and the exchange then took a word of main
  // frame R+2 for render frame R; twice in a row that left a filtered frame with the row `none`).
  //   1. RenderPeek(c)  BEFORE the producer index is read: the word as it is now.
  //   2. RenderTakePeeked(c, peeked, &p_eq_c)  AFTER the producer index is read:
  //        p == c (the producer is on the slot being consumed): the peeked word is only read (verdict peqc; the word
  //                stays for its own render frame);
  //        else the slot is emptied ONLY if it still holds the peeked word. A word that changed in between (the main
  //                thread published this parity after the peek, so it is on this slot now) is not taken: *p_eq_c
  //                becomes true and the current word is returned for the log (verdict peqc, fail closed).
  uint64_t RenderPeek(uint32_t c) const { return render_word[c & 1u].load(std::memory_order_seq_cst); }
  uint64_t RenderTakePeeked(uint32_t c, uint64_t peeked, bool* p_eq_c) {
    if (*p_eq_c) return peeked;
    if (!peeked) return 0;  // (empty at the peek: a word published since belongs to a later render frame)
#if M53_MUTANT == 19
    return render_word[c & 1u].exchange(0, std::memory_order_seq_cst);  // mutant: the old unconditional take
#else
    uint64_t v = peeked;
    if (render_word[c & 1u].compare_exchange_strong(v, 0, std::memory_order_seq_cst)) return peeked;
    *p_eq_c = true;
    return v;
#endif
  }
  // Both steps with nothing in between (single-threaded callers: the host tests).
  uint64_t RenderTake(uint32_t c, bool p_eq_c) {
    bool e = p_eq_c;
    return RenderTakePeeked(c, RenderPeek(c), &e);
  }
};
// An empty render word: may this render frame's scans have been filtered? Yes if the last word the render thread took
// was a run word (a repeated render frame of a run frame), or a run word was published after it (not taken yet).
inline bool MaybeFilteredWhenEmpty(uint32_t pub_run_seq, bool have_prev, uint32_t prev_seq, bool prev_run) {
  if (prev_run) return true;
  if (!pub_run_seq) return false;
  return !have_prev || int32_t(pub_run_seq - prev_seq) > 0;
}

// ---- the main-thread planner ---------------------------------------------------------------------------------------
// Refusals (frame All, counted by name). Session refusals come in as `refusal` (computed by the caller); the planner
// adds unstable / noack / fused itself.
enum SplitRef : uint8_t {
  kSrNone = 0,
  kSrOff, kSrSstgOff, kSrNotOwned, kSrNight, kSrFused, kSrPassHash, kSrUnstable, kSrNoAck, kSrScanFirst, kSrScanRace,
  kSrArm, kSrStats, kSrS1On, kSrEvery, kSrTholdNeg, kSrRecUnable, kSrTripped, kSrUntaken,
  kSrNoView,  // the scan's camera view (the basis call's viewport) unreadable / not the scan's camera: fail closed
  kSrCount
};
inline constexpr const char* kSplitRefNames[kSrCount] = {
    "none", "off", "sstg_off", "notowned", "night", "fused", "pass_hash", "unstable", "noack", "scan_first",
    "scan_race", "arm", "stats", "s1_on", "every", "thold_neg", "rec_unable", "tripped", "untaken", "noview"};
enum SplitTrig : uint8_t {
  kStFirst = 0, kStBasis, kStLight, kStInvalid, kStAge, kStTurn, kStMove, kStSet, kStCount
};
inline constexpr const char* kSplitTrigNames[kStCount] = {"first", "basis", "light", "invalid", "age", "turn", "move",
                                                           "set"};

// ---- the static caster set signature (trigger "set") --------------------
// Headset: 18 of 127 sandwiches FAIL with thousands of texels where a static caster is in the full redraws and not in
// the held static layer (or the reverse, or an HD <-> LOD depth step): the set of STATIC sun casters changes while the
// camera stands (LOD range x the draw distance scale, model streaming: separate HD / LOD entities, design part 1
// section 2) and the layer stays stale up to static_ms. The signature: per sun scan of a static-class entity the title
// ACCEPTED (sub_821D6DD0 returned 0, before the class filter: size cull / far cull / S1 already inside), wrapping
// 64-bit sums of a splitmix64 mix:
//   a = sum h, h = Mix(entity << 32 | model << 16 | 1)  (the set: HD <-> LOD, streaming, appear / remove),
//   m = sum Mix(h ^ K1 * (wedge mask byte +98 + 1))     (+ which wedges it is drawn into),
//   o = sum Mix(h ^ Q), Q = the position quantised to 1/8 m (not for buildings: Q = 0),
//   n = accepted statics, cand = static candidates (accepted or not).
// Sums, not xor: a repeated scan of one entity counts the same every frame. Cheap, not exact (blind spots: culls after
// the scan, a drawable swap under the same pointer and model, a prop rotating in place; design part 1 section 4).
inline uint64_t SetMix64(uint64_t x) {  // the splitmix64 finaliser
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  x ^= x >> 31;
  return x;
}
inline constexpr uint64_t kSetK1 = 0x9E3779B97F4A7C15ull, kSetK2 = 0xD6E8FEB86659FD93ull;
struct SetTerms {
  uint64_t a = 0, m = 0, o = 0;
};
// A world coordinate quantised to 1/8 m (non-finite / huge: a fixed sentinel, still deterministic).
inline int32_t SetQuant(float v) {
  if (!(v > -1.0e8f && v < 1.0e8f)) return INT32_MIN;
  return int32_t(std::floor(double(v) * 8.0));
}
// has_pos false (buildings): Q = 0.
inline SetTerms SetTermsOf(uint32_t entity, uint16_t model, uint8_t mask98, bool has_pos, int32_t qx, int32_t qy,
                           int32_t qz) {
  SetTerms t;
#if M53_MUTANT == 25
  (void)model;
  const uint64_t h = SetMix64((uint64_t(entity) << 32) | 1u);  // mutant: the model index (HD <-> LOD) left out
#else
  const uint64_t h = SetMix64((uint64_t(entity) << 32) | (uint64_t(model) << 16) | 1u);
#endif
  t.a = h;
  t.m = SetMix64(h ^ (kSetK1 * (uint64_t(mask98) + 1)));
  uint64_t q = 0;
  if (has_pos)
    q = SetMix64(((uint64_t(uint32_t(qx)) << 32) | uint32_t(qy)) ^ SetMix64(uint64_t(uint32_t(qz)) + kSetK2));
  t.o = SetMix64(h ^ q);
  return t;
}
// One producer parity's sums (scan threads add with relaxed RMWs; the basis hook of the next main frame takes them).
struct SetAcc {
  alignas(64) std::atomic<uint64_t> a{0};
  std::atomic<uint64_t> m{0}, o{0};
  std::atomic<uint32_t> n{0}, cand{0};
  // read by every counting sun scan, written once per basis: on its own cache line, not on the one the scans RMW
  alignas(64) std::atomic<uint32_t> level{0};  // the level this parity's main frame counts with (0: no counting)
  std::atomic<uint32_t> late{0};  // this parity's next take is known to miss terms or to hold another frame's terms
  void AddCand() { cand.fetch_add(1, std::memory_order_relaxed); }
  void Add(const SetTerms& t) {
    a.fetch_add(t.a, std::memory_order_relaxed);
    m.fetch_add(t.m, std::memory_order_relaxed);
    o.fetch_add(t.o, std::memory_order_relaxed);
    n.fetch_add(1, std::memory_order_relaxed);
  }
};
inline constexpr uint8_t kSetTornNone = 0, kSetTornBusy = 1, kSetTornLate = 2;
struct SetSig {
  uint64_t a = 0, m = 0, o = 0;
  uint32_t n = 0, cand = 0, level = 0;
  bool valid = false;  // counted with a non-zero level equal to the level now, and not torn
  uint8_t torn = kSetTornNone;  // the take was invalidated by a scan in flight (busy) / by a late flag
};
// A basis gap above this (no basis calls: the split or the sun stagger was off) restarts the slots.
inline constexpr int64_t kSetResumeNs = 250000000;
// Two parities as the plan slots. The basis of main frame M (parity pp, main thread) takes main frame M-1's sums
// (parity pp ^ 1) and sets this frame's level. The producer index is a 0 / 1 toggle (sub_821B5890 flips *0x82B307A0
// with subfic r11,r11,1, G4:18669-18677); a scan belongs to the frame whose parity it reads at its start (as the plan
// word and the scan counter). Nothing proves that the title joins frame M-1's sun scans before that flip: a scan may
// read parity q = pp ^ 1, be preempted inside __imp__ and add its terms after the take at basis M. (the scan counter
// scans[] is reset by MainBegin(pp) at basis M and never sees such a scan, so scan_first does NOT cover it; before this
// fix the term surfaced in frame M+1's signature, and a capture frame's reference could lack a caster its layer holds
// -> a later real removal of that caster was missed until the age capture.)
// So a counting scan announces itself in `inflight` BEFORE it reads the producer parity (ScanEnter, seq_cst RMW + a
// seq_cst fence) and leaves after its last Add (ScanLeave); the take reads `inflight` after a seq_cst fence. As Dekker:
// either the take sees the scan (the take is torn: invalid, and the parity it took is marked late, so its next take,
// which receives the rest of the scan's terms, is invalid too), or the scan's parity read sees the flip (it is a frame
// M scan: counted into M's sum, or refused as scan_first by the order check if it ran before the basis). An announced
// scan of the PREVIOUS parity can therefore not add after a valid take. Errors only toward an invalid signature, which
// is a capture at level >= 2 (EvalSet). Relied upon, not proven: the main thread has observed the flip before the basis
// hook (it reads the producer index at the hook's entry and passes it as p). The order matters: announcing AFTER the
// parity read (a busy counter per slot) still loses a scan that read q and was preempted before its announcement while
// the take ran (mutant 34).
struct SetSlots {
  SetAcc s[2];
  // set by the basis (level != 0); the scans' gate: at set 0 a scan does one relaxed load of it, nothing else
  alignas(64) std::atomic<uint32_t> counting{0};
  alignas(64) std::atomic<uint32_t> inflight{0};  // announced counting scans (ScanEnter .. ScanLeave)
  uint64_t interrupts = 0;                        // TakeAt restarts (main thread)
  // A sun scan's start: `entered` = this scan counts (it must call ScanLeave(entered) on every path); returns the
  // producer parity read(), read AFTER the announcement.
  template <class ReadParity>
  uint32_t ScanEnter(ReadParity read, bool& entered) {
    entered = counting.load(std::memory_order_relaxed) != 0;
#if M53_MUTANT == 34
    // mutant: the parity read before the announcement (a scan that read q and was preempted before inflight++ adds
    // after a valid take)
    const uint32_t pp = read() & 1u;
    if (entered) {
      inflight.fetch_add(1, std::memory_order_seq_cst);
      std::atomic_thread_fence(std::memory_order_seq_cst);
    }
    return pp;
#else
    if (entered) [[unlikely]] {
      inflight.fetch_add(1, std::memory_order_seq_cst);
      std::atomic_thread_fence(std::memory_order_seq_cst);
    }
    return read() & 1u;
#endif
  }
  // The slot an entered scan of parity pp counts into (null: that parity's frame does not count).
  SetAcc* Slot(bool entered, uint32_t pp) {
    if (!entered) return nullptr;
    SetAcc& q = s[pp & 1u];
    return q.level.load(std::memory_order_seq_cst) != 0 ? &q : nullptr;
  }
  void ScanLeave(bool entered) {
    if (entered) [[unlikely]] inflight.fetch_sub(1, std::memory_order_seq_cst);
  }
  SetSig TakePrev(uint32_t pp, uint32_t level_now) {
    SetAcc& q = s[(pp ^ 1u) & 1u];
    std::atomic_thread_fence(std::memory_order_seq_cst);  // (the flip this thread saw, against ScanEnter's fence)
#if M53_MUTANT == 33
    const bool busy = false;  // mutant: inflight not read (a scan in flight across the take goes unseen)
#else
    // (an announced scan now is a straggler of frame M-1 or earlier; a frame M scan before the basis is scan_first)
    const bool busy = inflight.load(std::memory_order_seq_cst) != 0;
#endif
    const bool late = q.late.exchange(0, std::memory_order_seq_cst) != 0;
    SetSig g;
    g.a = q.a.exchange(0, std::memory_order_seq_cst);
    g.m = q.m.exchange(0, std::memory_order_seq_cst);
    g.o = q.o.exchange(0, std::memory_order_seq_cst);
    g.n = q.n.exchange(0, std::memory_order_seq_cst);
    g.cand = q.cand.exchange(0, std::memory_order_seq_cst);
    g.level = q.level.exchange(0, std::memory_order_seq_cst);
    // the rest of an in-flight scan's terms lands in its parity's next take (q for a frame M-1 straggler, pp for an
    // older one): both next takes are invalid too
    if (busy) {
      s[0].late.store(1, std::memory_order_seq_cst);
      s[1].late.store(1, std::memory_order_seq_cst);
    }
    g.torn = busy ? kSetTornBusy : late ? kSetTornLate : kSetTornNone;
    g.valid = g.level != 0 && g.level == level_now && g.torn == kSetTornNone;
    s[pp & 1u].level.store(level_now, std::memory_order_seq_cst);
    counting.store(level_now != 0 ? 1u : 0u, std::memory_order_seq_cst);
    return g;
  }
  // Both parities' next takes invalid (their sums may hold leftovers of frames before an interruption).
  void Interrupt() {
    s[0].late.store(1, std::memory_order_seq_cst);
    s[1].late.store(1, std::memory_order_seq_cst);
    ++interrupts;
  }
  // The basis' take (main thread) with the restart rule: a split mode switch (restart) or a basis gap above
  // kSetResumeNs (the split or the stagger was off: no basis calls) interrupts first, so no parity's leftovers from
  // before become a signature or a reference.
  // The hot-reload edge level 0 -> L: the scans of the frame whose basis switches counting on may have read `counting`
  // = 0 before this store and the producer parity after the flip (a scan of THIS frame that is neither announced nor
  // counted, and not seen by scan_first when its scans[] increment lands after the basis' read): this frame's sum
  // lacks their terms, its take at the next basis would be a valid partial signature (a capture's partial reference
  // hides a later removal of the missing caster, as B1). Both parities' next takes are marked late on that edge (fail
  // closed: an invalid take is a capture at level >= 2). The first call of a session is not an edge here: the title
  // passes restart (mode 0 -> 1 / 2 is a switch, the same interruption).
  SetSig TakeAt(uint32_t pp, uint32_t level_now, int64_t now_ns, bool restart) {
#if M53_MUTANT == 35
    const bool gap = false;  // mutant: a basis gap does not restart the slots
#else
    const bool gap = have_ns_ && now_ns - last_ns_ > kSetResumeNs;
#endif
#if M53_MUTANT == 40
    const bool edge = false;  // mutant: the 0 -> L edge does not mark the takes late
#else
    const bool edge = have_ns_ && last_level_ == 0 && level_now != 0;
#endif
    have_ns_ = true;
    last_ns_ = now_ns;
    last_level_ = level_now;
    if (restart || gap) Interrupt();
    const SetSig g = TakePrev(pp, level_now);
    if (edge) {
      s[0].late.store(1, std::memory_order_seq_cst);
      s[1].late.store(1, std::memory_order_seq_cst);
      ++edges;
    }
    return g;
  }
  uint64_t edges = 0;  // 0 -> L edges marked late (main thread)

 private:
  bool have_ns_ = false;
  int64_t last_ns_ = 0;
  uint32_t last_level_ = 0;
};

// The basis' restart rule for the split mode: the basis hook runs only while the mode is non-zero, so a blip 2 -> 0 ->
// 2 shorter than kSetResumeNs left the planner (its run, layer id and reference) and the set slots as they were, while
// the Present thread's off edge cleared the plan words and the render thread's static layer, and the scans of the blip
// counted nothing. The Present thread counts every latched mode change in a generation; the basis restarts on a mode
// OR generation change (fail closed: a restart is a new run with a new capture). The first call restarts (no mode seen
// yet).
struct ModeEdge {
  bool have = false;
  uint32_t mode = 0, gen = 0;
  bool Restart(uint32_t mode_now, uint32_t gen_now) {
#if M53_MUTANT == 41
    const bool r = !have || mode_now != mode;  // mutant: the generation ignored (a short blip is not a restart)
    (void)gen_now;
#else
    const bool r = !have || mode_now != mode || gen_now != gen;
#endif
    have = true;
    mode = mode_now;
    gen = gen_now;
    return r;
  }
};
// What changed against the reference (kSetChgNone also when nothing was compared).
// kSetChgDd (docs 8.6d): the draw distance scale *0x82A931BC differs from the layer's (a / n equal).
enum SetChg : uint8_t { kSetChgNone = 0, kSetChgSet, kSetChgMask, kSetChgPos, kSetChgInvalid, kSetChgDd };
inline constexpr const char* kSetChgNames[] = {"none", "set", "mask", "pos", "invalid", "dd"};

// ---- the scan's camera view (the turn trigger's source) -----------------------------------------------------------
// The static caster plane sets A / B (0x82C5D480 / 0x82C5D500) are built by sub_82270FB0 from the camera view pyramid
// (the viewport sub_82273280 gets in r3 = phase+1184: rows +64 right, +80 up, +96 back, +112 position; tan x +716,
// tan y +712), swept along the sun. So the static layer depends on the view direction, the roll and the fov: the turn
// trigger compares 5 unit rays of that pyramid (the axis -row2 and the 4 corners sx*tx*row0 + sy*ty*row1 - row2)
// against the capture's. The old source (the axis of kCurrentViewportGlobal read on the main thread) was whatever
// viewport the render thread had current (sun ortho, cascades, 2D, ...): it reports a turn with the headset still.
struct ViewRays {
  std::array<std::array<float, 3>, 5> r{};
  bool valid = false;
};
// rows: 3 rows of 4 floats (+64..+111; the 4th float of each row is padding and is ignored). Valid only if the 9 used
// numbers and both tangents are finite, 1e-4 < tan < 1e3, and every ray is longer than 1e-6 (the rays are normalised).
inline ViewRays ViewRaysFrom(const float rows[12], float tan_x, float tan_y) {
  ViewRays v;
  for (int i = 0; i < 3; ++i)
    for (int k = 0; k < 3; ++k)
      if (!std::isfinite(rows[4 * i + k])) return v;
  if (!std::isfinite(tan_x) || !std::isfinite(tan_y)) return v;
  if (!(tan_x > 1e-4f && tan_x < 1e3f && tan_y > 1e-4f && tan_y < 1e3f)) return v;
  static constexpr float kSx[5] = {0, -1, 1, 1, -1}, kSy[5] = {0, -1, -1, 1, 1};  // axis, then (-,-) (+,-) (+,+) (-,+)
  for (int i = 0; i < 5; ++i) {
    double d[3], l2 = 0;
    for (int k = 0; k < 3; ++k) {
      d[k] = double(kSx[i]) * tan_x * rows[k] + double(kSy[i]) * tan_y * rows[4 + k] - double(rows[8 + k]);
      l2 += d[k] * d[k];
    }
    const double l = std::sqrt(l2);
    if (!(l > 1e-6)) return v;
    for (int k = 0; k < 3; ++k) v.r[size_t(i)][size_t(k)] = float(d[k] / l);
  }
  v.valid = true;
  return v;
}
inline float SplitAngleDeg(const std::array<float, 3>& a, const std::array<float, 3>& b) {
  const double la = std::sqrt(double(a[0]) * a[0] + double(a[1]) * a[1] + double(a[2]) * a[2]);
  const double lb = std::sqrt(double(b[0]) * b[0] + double(b[1]) * b[1] + double(b[2]) * b[2]);
  if (!(la > 1e-6) || !(lb > 1e-6)) return 180.0f;
  double c = (double(a[0]) * b[0] + double(a[1]) * b[1] + double(a[2]) * b[2]) / (la * lb);
  c = c < -1 ? -1 : c > 1 ? 1 : c;
  return float(std::acos(c) * 57.29577951308232);
}
// The view turn between two views: the largest angle over the 5 rays (the axis gives yaw / pitch; the corners also
// catch roll and a fov change). 180 when either view is invalid.
inline float ViewTurnDeg(const ViewRays& a, const ViewRays& b) {
  if (!a.valid || !b.valid) return 180.0f;
#if M53_MUTANT == 22
  return SplitAngleDeg(a.r[0], b.r[0]);  // mutant: the axis only (roll / fov missed)
#else
  float m = 0;
  for (size_t i = 0; i < 5; ++i) {
    const float d = SplitAngleDeg(a.r[i], b.r[i]);
    if (!(d <= m)) m = d;  // (NaN propagates as the max)
  }
  return m;
#endif
}

struct SplitPlanIn {
  uint8_t refusal = kSrNone;  // a session / frame refusal found by the caller (kSrNone: none)
  uint64_t basis_hash = 0;    // SstHash of the producer slot +16..+191 after the hold (what the consumer will hash)
  uint64_t ack_hash = 0;      // the render thread: texture 15 is complete with this basis (0: unknown)
  float sun_delta_deg = 0;    // sun direction change since the static layer's capture (caller: from slot +208)
  std::array<float, 3> cam_pos{};  // the scan's camera (kSstCamera)
  ViewRays view;                   // the scan's view pyramid (the basis call's viewport, ViewRaysFrom)
  // view.valid && finite cam_pos && the viewport's position == kSstCamera (caller). false: refused (kSrNoView): no run
  // starts, a run ends (fail closed: a static layer whose view cannot be compared is never kept).
  bool cam_valid = false;
  bool invalidate = false;    // the render thread lost the static layer (fault, trip, kind not executed)
  int64_t now_ns = 0;
  SetSig set;                 // the static set signature of the PREVIOUS main frame (SetSlots::TakePrev)
  // The draw distance scale *0x82A931BC read at THIS basis (the set trigger's dd rule; the signature's blind spot --
  // the same entities, another LOD / remap range -- coincided with dd stepping 0.85 -> 0.93). Who writes / reads it
  // (generated code, gta4-recomp/src):
  //   - the only writer: our hook of sub_821DFFE8 (gta4_native_hooks.cpp:10988-10998), on every call, from the cvars
  //     gta4_draw_distance_scale x gta4_draw_distance_dynamic_factor; the factor is set by the render thread's
  //     UpdateDynamicDrawDistance (graphics_system.cpp:10088, one step per 1 s window at most). No generated store
  //     (lis -32087 + 12732: only the loads G5:68648 / 68656 inside sub_821DFFE8 itself);
  //   - sub_821DFFE8 is a render phase's scan setup (phase+2340 = phase+2276 x the global, G5:68644-68655; it also
  //     writes the output global 0x82A931B4 = phase+2276 x dd; callers: the phase methods sub_82521FF0 G37:338,
  //     sub_82522CF0 G37:3585, sub_825240A8 G37:7461 via sub_821FC530 G6:70218, sub_821FC468 G6:70130, sub_82663250
  //     G48:49989; main thread);
  //   - the scans read it directly at scan time: our derived copies of sub_821D6260 (path B's LOD pass) and
  //     sub_821D8CD8 (path A) take the 300-unit remap limit from it (gta4_draw_distance_guest.inc:11 / 1034), next to
  //     phase+2340 written by sub_821DFFE8 from it;
  //   - the output 0x82A931B4 has 11 reader functions, among them the drawable LOD selector sub_824F3418 (G35:17291:
  //     drawable+80 / +84 x *0x82A931B4; the forced path of our hook needs gta4_force_highest_lod, default off); its
  //     caller sub_824F34F0 is reached indirectly, its thread is NOT known (docs 8.6d). A render-time read only lags
  //     the main thread: a later change of the value is seen at a later basis and recaptures.
  // The order in the main frame, derived from the generated code (the vtable slot +16 itself is not proven, the slots
  // are not in the generated code): sub_82142F90 -> sub_8222DE88 (G0:9399 / 9696) -> sub_8222DD28 -> sub_822D8E48
  // (G8:55696) -> sub_8239C258 (G23:2197): per viewport phase vcall +20, then vcall +16 with r4 = the viewport
  // container (G23:2257) -- the signature sub_825245A8 reads (lbz 1368(r4), G37:8347) before the basis call
  // sub_82273280; later in the same call sub_8222DFE0 (G0:9750) loops sub_8244E1F8 (G8:56205 / 56245) -> vcall +12 ->
  // sub_821DFFE8 once per phase, then sub_821E0500 (G8:56350) starts path B's jobs. So: basis M -> the writes t1..tn of
  // frame M -> the scans of frame M ("order B"; scans_before_basis 0 on the headset agrees). Several writes per frame:
  // the LOD pass of path B takes phases[0]+2340 (the FIRST write's value), the next basis sees the LAST one; a factor
  // step between them gives a mixed frame. Writers of the factor / scale cvars: the controller
  // (UpdateDynamicDrawDistance, at most one step per 1 s), the thermal guard (android_power.cpp:212-226 sets
  // gta4_draw_distance_scale) and the menu -- "at most one step per frame" holds for the controller only.
  // The rule does not need the order: frame M's scans start after basis M (scans_before_basis / scan_first) and end
  // before basis M+1 (or the take is torn: the inflight guard), the global is written only on the main thread, so
  // every value those scans can read is the value at basis M or one written between basis M and basis M+1, whose last
  // is the value at basis M+1 (exact while at most one step lands inside a frame). Frame M is compared with BOTH
  // samples (basis M: a mixed frame's LOD pass; basis M+1: order B), and the capture frame C's layer is only a
  // reference if dd at basis C == dd at basis C+1. Expected on the headset (order B): per dd step one dynamic frame
  // with the old layer (the frame before the basis that sees the step) + the capture frame.
  float dd = 0;
};
struct SplitParams {
  int64_t stable_ns = 400000000;       // the basis unchanged this long before a run starts
  int64_t static_max_ns = 2000000000;  // static layer age limit
  float sun_deg = 0.25f, turn_deg = 10.0f, move_m = 1.0f;
  uint32_t oracle_n = 0;               // every N-th dynamic frame starts an oracle sandwich (0 = off)
  uint32_t fuse_faults = 3;
  uint64_t fuse_window = 600;
  // the set trigger (gta4_quest_m53_split_set): 0 off, 1 count / log only, 2 trigger on a / n, 3 + the wedge mask,
  // 4 + the position; at most one set capture per set_gap_ns (the flap bound; compared against the reference)
  uint32_t set_level = 0;
  int64_t set_gap_ns = 250000000;
  // a difference of dd alone (PlanOut::set_dd_only) is not held by set_gap_ns (a set capture 28 ms before a dd step
  // kept the layer of the old dd for 16 frames): the flap bound is for the set, dd steps at most once per 1 s window
  // from the controller; this bound counts only from the last dd-only capture and limits the other writers (the DRAW
  // DISTANCE slider dragged, the thermal guard right after a controller step) to 10 captures / s
  int64_t dd_gap_ns = 100000000;
};
struct PlanOut {
  PlanWord w;           // the word to publish (every planned frame publishes one: filter All + !run = today's frame)
  uint8_t refusal = kSrNone;
  int8_t trig = -1;     // the trigger of a capture / run end (-1 none)
  float turn_deg = -1;  // measured this frame against the static layer's capture (a run frame's trigger check; -1 none)
  float move_m = -1;
  // the set signature of the previous main frame against the layer's reference (set_level != 0)
  bool set_cmp = false;         // compared (the previous frame was a run frame after the reference)
  uint8_t set_chg = kSetChgNone;
  bool set_diff = false;        // the change counts at this level (2: set, 3: + mask, 4: + pos; invalid / no reference)
  bool set_f2f = false;         // a != the previous frame's a (the flap metric)
  bool set_gap_wait = false;    // a diff held by set_gap_ns
  bool set_cancel = false;      // a diff cancelled the oracle sandwich
  bool set_invalid = false;     // the previous frame's signature was invalid (level change mid-frame)
  uint32_t set_n = 0, set_n_ref = 0, set_cand = 0;
  float set_age_ms = 0;         // the static layer's age when the change was seen
  // the dd rule (SplitPlanIn::dd): the previous frame's dd samples differ from the layer's, or the capture frame's two
  // samples differ (counted at every level != 0; a set difference at level >= 2)
  bool set_dd = false;
  float set_dd_ref = 0;         // the layer's dd (dd at the capture's basis)
  float set_dd_prev = 0;        // the planner's dd sample at the previous basis (the event line's dd_prev)
  // the difference is dd alone: the signature valid and equal to the reference at this level, both dd samples finite
  // -- held by dd_gap_ns from the last such capture, not by set_gap_ns (SplitParams::dd_gap_ns)
  bool set_dd_only = false;
  // the wedge mask / the position differs from the reference while a / n are equal (counted in set_chg_mask /
  // set_chg_pos whatever dd does; the kind above names only the first difference: set, dd, mask, pos)
  bool set_mask = false, set_pos = false;
  // the static layer of a run frame (every level; the A1 log line, docs 8.6d): its dd (dd at the capture's basis),
  // whether the capture's two dd samples differed (the layer may hold either), its age; layer_age_ms -1 off a run
  float layer_dd = 0;
  bool layer_dd_amb = false;
  float layer_age_ms = -1;
};

class SplitPlanner {
 public:
  SplitParams p;
  std::array<uint64_t, kSrCount> refused{};
  std::array<uint64_t, kStCount> triggers{};
  uint64_t frames = 0, captures = 0, dynamics = 0, all_in_run = 0, run_frames = 0, runs = 0, faults = 0;
  uint64_t oracles = 0;
  double static_age_sum_ms = 0, static_age_max_ms = 0;
  uint64_t static_age_n = 0;

  // the set trigger's counters (since the planner was made)
  uint64_t set_compared = 0, set_changes = 0, set_chg_mask = 0, set_chg_pos = 0, set_f2f = 0, set_gap_waits = 0,
           set_cancels = 0, set_invalids = 0, set_chg_dd = 0;

  PlanOut Plan(const SplitPlanIn& in) {
    ++frame_;
    ++frames;
    // the previous main frame's static set against the layer's reference (before Decide: it uses the run state of the
    // previous frame)
    const PlanOut s = EvalSet(in);
#if M53_MUTANT == 26
    set_trig_ = false;  // mutant: the set trigger never fires
#else
    set_trig_ = s.set_diff;
#endif
    set_dd_only_ = s.set_diff && s.set_dd_only;
    set_cancel_now_ = set_gap_wait_now_ = false;
    PlanOut o = Decide(in);
    o.set_cmp = s.set_cmp;
    o.set_chg = s.set_chg;
    o.set_diff = s.set_diff;
    o.set_f2f = s.set_f2f;
    o.set_invalid = s.set_invalid;
    o.set_n = s.set_n;
    o.set_n_ref = s.set_n_ref;
    o.set_cand = s.set_cand;
    o.set_age_ms = s.set_age_ms;
    o.set_dd = s.set_dd;
    o.set_dd_ref = s.set_dd_ref;
    o.set_dd_prev = s.set_dd_prev;
    o.set_dd_only = s.set_dd_only;
    o.set_mask = s.set_mask;
    o.set_pos = s.set_pos;
    o.set_cancel = set_cancel_now_;
    o.set_gap_wait = set_gap_wait_now_;
    prev_cap_ = o.w.run && o.w.filter == Filter::kStaticOnly;
    if (o.refusal != kSrNone) ++refused[o.refusal];
    if (o.trig >= 0) ++triggers[size_t(o.trig)];
    if (run_) {
      ++run_frames;
      const double age = double(in.now_ns - static_ns_) * 1e-6;
      o.layer_dd = layer_dd_;
      o.layer_dd_amb = layer_dd_amb_;
      o.layer_age_ms = float(age);
      static_age_sum_ms += age;
      ++static_age_n;
      if (age > static_age_max_ms) static_age_max_ms = age;
    }
    return o;
  }
  // A fault reported by the render thread / recorder (pairing, abort, corner row, recorder refusal, trip): the run
  // ends, the static layer is dropped; 3 faults within 600 frames switch the split off for the session.
  void Fault() {
    ++faults;
    EndRun();
    fault_frames_[fault_head_++ % fault_frames_.size()] = frame_;
    if (FuseNow()) fused_ = true;
  }
  bool fused() const { return fused_; }
  bool in_run() const { return run_; }
  uint32_t layer_id() const { return id_; }

 private:
  bool FuseNow() const {
    if (p.fuse_faults == 0 || faults < p.fuse_faults) return false;
    const size_t n = fault_frames_.size();
    const uint64_t newest = fault_frames_[(fault_head_ + n - 1) % n];
    const uint64_t oldest = fault_frames_[(fault_head_ + n - p.fuse_faults) % n];
#if M53_MUTANT == 8
    return newest - oldest > p.fuse_window;  // mutant: the fuse window inverted
#else
    return newest - oldest < p.fuse_window;
#endif
  }
  void EndRun() {
    run_ = false;
    sandwich_ = 0;
    set_ref_valid_ = set_ref_dd_valid_ = false;
  }
  // The set signature of main frame M-1 (in.set, taken at M's basis) against the reference: the signature of the
  // capture frame's own scans (the layer was drawn with exactly those), known one basis after the capture. A dynamic
  // frame D that differs plans a capture at D+1 (texture 15 there = D's atlas, R0 not written): the stale static
  // layer is shown on 2 frames (D, D+1) instead of up to static_ms. Compared against the reference, not the previous
  // frame: a set that comes back needs no capture.
  // The dd rule (SplitPlanIn::dd): frame M-1's scans read dd at basis M-1 (dd_prev) or at basis M (in.dd). A capture
  // frame whose two samples differ may hold either value: no dd reference (kind dd, a difference at level >= 2: the
  // layer's dd is marked unknown, every frame after it differs until the next capture, not silently adopted; the set
  // reference itself stays, so the recapture is dd-only). A compared frame differs when either sample differs from the
  // layer's dd; dd is compared only against a reference made by a capture at level != 0 (set_ref_valid_: a level
  // switch 0 -> 2 inside a run has none -- kind invalid, no dd counted). NaN never compares equal (fail closed).
  // (The first Plan returns at !run_ before any use of dd_prev_, so no "have a previous sample" flag is needed.)
  PlanOut EvalSet(const SplitPlanIn& in) {
    PlanOut e;
    const uint32_t lvl = p.set_level;
    const float dd_prev = dd_prev_;
    e.set_dd_prev = dd_prev;
#if M53_MUTANT == 46
    if (lvl != 0) dd_prev_ = in.dd;  // mutant: dd tracked only while the set level is on
#else
    dd_prev_ = in.dd;  // (tracked at every level: a capture planned at level 0, compared at level 2, has its sample)
#endif
    // the run's layer (every level, the A1 line): dd at the capture's basis, ambiguous when the next basis differs
    if (run_ && prev_cap_) {
      layer_dd_ = dd_prev;
      layer_dd_amb_ = !(in.dd == dd_prev);
    }
    if (lvl == 0) {
      set_ref_valid_ = set_ref_dd_valid_ = set_prev_valid_ = false;
      return e;
    }
    const SetSig& g = in.set;
    if (g.valid && set_prev_valid_ && g.a != set_prev_.a) {
      e.set_f2f = true;
      ++set_f2f;
    }
    const SetSig before = set_prev_;
    const bool before_valid = set_prev_valid_;
    set_prev_ = g;
    set_prev_valid_ = g.valid;
    if (!run_) return e;  // the previous main frame was no run frame: nothing drawn from a layer
    if (prev_cap_) {
      // the previous frame drew the layer: its own scans are the reference
#if M53_MUTANT == 30
      set_ref_ = set_cap_in_;  // mutant: the reference from the input of the frame the capture was planned on
      set_ref_valid_ = set_cap_in_.valid;
#else
      set_ref_ = g;
      set_ref_valid_ = g.valid;
#endif
      // the layer's dd = dd at the capture's basis; the capture's scans may have read the value at this basis instead
      set_ref_dd_ = dd_prev;
      set_ref_dd_valid_ = true;
      e.set_dd_ref = dd_prev;
      // the event line's fields (the reference is this frame's own signature)
      e.set_n = e.set_n_ref = g.n;
      e.set_cand = g.cand;
      e.set_age_ms = float(double(in.now_ns - static_ns_) * 1e-6);
      if (!g.valid) {
        e.set_invalid = true;
        ++set_invalids;
      }
#if M53_MUTANT != 37
      if (!(in.dd == dd_prev)) {
        e.set_dd = true;
        ++set_chg_dd;
        if (e.set_chg == kSetChgNone) e.set_chg = kSetChgDd;
        if (lvl >= 2) {  // (level 1 counts only: the dd reference stays as dd at the capture's basis)
          set_ref_dd_valid_ = false;
          e.set_diff = true;
          // the set reference is this frame's own signature: dd is the only difference (unless a sample is not finite)
          e.set_dd_only = g.valid && std::isfinite(in.dd) && std::isfinite(dd_prev);
        }
      }
#endif
      return e;
    }
    e.set_cmp = true;
    ++set_compared;
    e.set_n = g.n;
    e.set_n_ref = set_ref_.n;
    e.set_cand = g.cand;
    e.set_age_ms = float(double(in.now_ns - static_ns_) * 1e-6);
    e.set_dd_ref = set_ref_dd_;
#if M53_MUTANT == 48
    const bool ref_ok = true;  // mutant: dd compared without a reference (level 0 -> 2 inside a run: dd_ref 0, chg_dd)
#else
    const bool ref_ok = set_ref_valid_;
#endif
#if M53_MUTANT == 36
    const bool dd_ne = false;  // mutant: dd not compared
    (void)ref_ok;
#elif M53_MUTANT == 38
    // mutant: only the sample at the frame's own basis
    const bool dd_ne = ref_ok && (!set_ref_dd_valid_ || !(dd_prev == set_ref_dd_));
#elif M53_MUTANT == 43
    // mutant: only the sample at the next basis (a one-basis blip under the dd gap / a mixed frame missed)
    const bool dd_ne = ref_ok && (!set_ref_dd_valid_ || !(in.dd == set_ref_dd_));
#else
    // the sample at the frame's own basis matters in the order derived from the code too: the LOD pass of path B takes
    // phases[0]+2340, the FIRST sub_821DFFE8 write of the frame, which still holds dd at the frame's basis when the
    // factor steps between two writes of one frame (docs 8.6d, the mixed frame)
    const bool dd_ne = ref_ok && (!set_ref_dd_valid_ || !(dd_prev == set_ref_dd_) || !(in.dd == set_ref_dd_));
#endif
    if (dd_ne) {
      e.set_dd = true;
      ++set_chg_dd;
    }
    if (!g.valid || !set_ref_valid_) {
      // no comparable signature (a level change mid-frame, an invalid reference): fail closed at level >= 2
      if (!g.valid) {
        e.set_invalid = true;
        ++set_invalids;
      }
      e.set_chg = kSetChgInvalid;
      e.set_diff = lvl >= 2;
      return e;
    }
#if M53_MUTANT == 29
    (void)before;
    const SetSig& r = before_valid ? before : set_ref_;  // mutant: compared with the previous frame, not the reference
#else
    (void)before, (void)before_valid;
    const SetSig& r = set_ref_;
#endif
#if M53_MUTANT == 32
    const bool a_ne = g.a != r.a;  // mutant: the count n not compared
#else
    const bool a_ne = g.a != r.a || g.n != r.n;
#endif
    const bool m_ne = g.m != r.m, o_ne = g.o != r.o;
    // the kind names the first difference (set, dd, mask, pos); the mask / position counters count whatever dd does
    // (after one dd step every frame up to the age capture was kind dd and chg_mask / chg_pos -- the counters that
    // decide whether levels 3 / 4 are needed -- stayed 0)
    if (a_ne) {
      e.set_chg = kSetChgSet;
      ++set_changes;
    } else if (dd_ne) {
      e.set_chg = kSetChgDd;  // (counted above in set_chg_dd, also under a set change)
    } else if (m_ne) {
      e.set_chg = kSetChgMask;
    } else if (o_ne) {
      e.set_chg = kSetChgPos;
    }
#if M53_MUTANT == 49
    const bool count_mo = !a_ne && !dd_ne;  // mutant: dd silences the mask / position counters
#else
    const bool count_mo = !a_ne;
#endif
    if (count_mo && m_ne) {
      e.set_mask = true;
      ++set_chg_mask;
    } else if (count_mo && o_ne) {
      e.set_pos = true;
      ++set_chg_pos;
    }
#if M53_MUTANT == 39
    e.set_diff = (lvl >= 1 && dd_ne) || (lvl >= 2 && a_ne) || (lvl >= 3 && m_ne) || (lvl >= 4 && o_ne);  // mutant
#else
    // dd at level >= 2, as the set itself (the same entities drawn with another LOD / remap range)
    e.set_diff = (lvl >= 2 && (a_ne || dd_ne)) || (lvl >= 3 && m_ne) || (lvl >= 4 && o_ne);
#endif
    // dd alone: nothing else differs at this level and both samples are finite (a NaN keeps the set's flap bound)
    e.set_dd_only = dd_ne && !a_ne && !(lvl >= 3 && m_ne) && !(lvl >= 4 && o_ne) && std::isfinite(dd_prev) &&
                    std::isfinite(in.dd);
    return e;
  }
  PlanOut Refuse(uint8_t r) {
    PlanOut o;
    o.refusal = r;
    EndRun();
    return o;
  }
  PlanOut Capture(const SplitPlanIn& in, bool start, int8_t trig) {
    PlanOut o;
    o.trig = trig;
    id_ = (id_ + 1) & 3u;
    run_ = true;
    static_hash_ = in.basis_hash;
    static_ns_ = in.now_ns;
    static_pos_ = in.cam_pos;
    static_view_ = in.view;
    set_ref_valid_ = set_ref_dd_valid_ = false;  // the reference comes with the next basis (this frame's own scans)
#if M53_MUTANT == 30
    set_cap_in_ = in.set;
#endif
    o.w.filter = Filter::kStaticOnly;
    o.w.run = true;
    o.w.run_start = start;
    o.w.id = id_;
    ++captures;
    if (start) ++runs;
    return o;
  }
  PlanOut Decide(const SplitPlanIn& in) {
    if (fused_) return Refuse(kSrFused);
    if (in.refusal != kSrNone) return Refuse(in.refusal);
    // stability of the basis (also counted while a run is on: a change ends it below)
    if (!have_hash_ || in.basis_hash != last_hash_) {
      have_hash_ = true;
      last_hash_ = in.basis_hash;
      hash_since_ = in.now_ns;
    }
    // the view the static caster set is built from must be readable: else no run starts and a run ends (fail closed;
    // in earlier versions an unreadable camera only skipped the turn / move triggers and kept the layer)
#if M53_MUTANT != 21
    if (!in.cam_valid) return Refuse(kSrNoView);
#endif
    if (!run_) {
      if (in.now_ns - hash_since_ < p.stable_ns) return Refuse(kSrUnstable);
#if M53_MUTANT == 9
      (void)in.ack_hash;  // mutant: a run starts without the render thread's ack (texture 15 of another basis)
#else
      if (in.ack_hash != in.basis_hash) return Refuse(kSrNoAck);
#endif
      return Capture(in, true, kStFirst);
    }
    // inside a run: a basis change or an invalidation ends it (fail closed; the next run needs stable + ack again)
    if (in.basis_hash != static_hash_) {
      PlanOut o = Refuse(kSrNone);
      o.trig = kStBasis;
      return o;
    }
    if (in.invalidate) {
      PlanOut o = Refuse(kSrNone);
      o.trig = kStInvalid;
      return o;
    }
    // the oracle sandwich: A1 (All + redraw), B (dynamic), A2 (All + redraw); refresh triggers wait until it ends --
    // except a static set change (set_level >= 2): the sandwich would only measure the known 2-frame lag, it is
    // cancelled and the frame is planned by the chain below. The recorder does NOT count a cancel as skip order
    // (OracleSeq restarts on the next tagged A1 and counts it in `restarts`, the m53-oracle line's restart=); the
    // title counts it as cancel in set=[...]. Consequence: at level >= 2 every completed sandwich has A1 / B
    // signatures equal to the reference, so the oracle never samples a frame with a known set change: its fail 0 is
    // "no blind spot of the signature", not "the picture is right" (docs 8.6d, smoke step 3)
    // (a dd-only difference cancels too: the sandwich would measure the known stale dd, the oracle would print a FAIL
    // at an equal signature -- exactly the blind spot the dd rule closes)
#if M53_MUTANT == 47
    const bool cancel = set_trig_ && !set_dd_only_;  // mutant: a dd-only difference does not cancel the sandwich
#else
    const bool cancel = set_trig_;
#endif
#if M53_MUTANT != 31
    if (sandwich_ && cancel) {
      sandwich_ = 0;
      set_cancel_now_ = true;
      ++set_cancels;
    }
#else
    (void)cancel;
#endif
    if (sandwich_) {
      PlanOut o;
      o.w.run = true;
      o.w.id = id_;
      o.w.tag = true;
      if (sandwich_ == 1) {
        o.w.filter = Filter::kDynamicOnly;
        o.w.role = kRoleB;
        sandwich_ = 2;
        ++dynamics;
      } else {
        o.w.filter = Filter::kAll;
        o.w.force_redraw = true;
        o.w.role = kRoleA2;
        sandwich_ = 0;
        ++all_in_run;
      }
      return o;
    }
    // the turn / move against the capture (not the previous frame), measured on every run frame for the log
    const float turn = ViewTurnDeg(in.view, static_view_);
    const double dx = double(in.cam_pos[0]) - static_pos_[0], dy = double(in.cam_pos[1]) - static_pos_[1],
                 dz = double(in.cam_pos[2]) - static_pos_[2];
    const float move = float(std::sqrt(dx * dx + dy * dy + dz * dz));
    int8_t trig = -1;
    if (in.sun_delta_deg > p.sun_deg) trig = kStLight;
    else if (in.now_ns - static_ns_ >= p.static_max_ns) trig = kStAge;
#if M53_MUTANT == 21
    // mutant: today's fail-open path (an unreadable camera skips turn / move and keeps the run)
    else if (in.cam_valid && !(turn <= p.turn_deg)) trig = kStTurn;
    else if (in.cam_valid && !(move <= p.move_m)) trig = kStMove;
#else
    else if (!(turn <= p.turn_deg)) trig = kStTurn;  // (NaN = trigger)
    else if (!(move <= p.move_m)) trig = kStMove;
#endif
    else if (set_trig_) {
#if M53_MUTANT == 28
      trig = kStSet;  // mutant: no flap bound
#else
      // the set's flap bound; a dd-only difference has its own bound instead, counted from the last dd-only capture
      // (SplitParams::dd_gap_ns)
      const bool set_ok = !set_have_last_ || in.now_ns - set_last_ns_ >= p.set_gap_ns;
#if M53_MUTANT == 44
      const bool dd_ok = set_ok;  // mutant: a dd-only difference held by set_gap_ns (up to 250 ms of a known stale dd)
#elif M53_MUTANT == 45
      const bool dd_ok = true;  // mutant: no bound on dd-only captures (a slider drag: a capture every frame)
#else
      const bool dd_ok = !dd_have_last_ || in.now_ns - dd_last_ns_ >= p.dd_gap_ns;
#endif
      if (set_dd_only_ ? dd_ok : set_ok) {
        trig = kStSet;
      } else {
        set_gap_wait_now_ = true;
        ++set_gap_waits;
      }
#endif
    }
    if (trig == kStSet) {
      // a dd-only capture starts only the dd bound (a set change right after it is not held for set_gap_ms)
      if (set_dd_only_) {
        dd_have_last_ = true;
        dd_last_ns_ = in.now_ns;
#if M53_MUTANT == 50
        set_have_last_ = true;  // mutant: a dd-only capture also starts the set's bound
        set_last_ns_ = in.now_ns;
#endif
      } else {
        set_have_last_ = true;
        set_last_ns_ = in.now_ns;
      }
    }
    if (trig >= 0) {
      PlanOut c = Capture(in, false, trig);
      c.turn_deg = turn;
      c.move_m = move;
      return c;
    }
    PlanOut o;
    o.turn_deg = turn;
    o.move_m = move;
    o.w.run = true;
    o.w.id = id_;
    // (no new sandwich while a known set change waits for its capture: it would be cancelled on the next frame)
    if (p.oracle_n && !set_trig_ && ++dyn_count_ % p.oracle_n == 0) {
      // A1 now: the reference before the split frame under test
      o.w.filter = Filter::kAll;
      o.w.force_redraw = true;
      o.w.tag = true;
      o.w.role = kRoleA1;
      sandwich_ = 1;
      ++oracles;
      ++all_in_run;
      return o;
    }
    o.w.filter = Filter::kDynamicOnly;
    ++dynamics;
    return o;
  }

  uint64_t frame_ = 0;
  bool fused_ = false, run_ = false, have_hash_ = false;
  uint64_t last_hash_ = 0, static_hash_ = 0;
  int64_t hash_since_ = 0, static_ns_ = 0;
  std::array<float, 3> static_pos_{};
  ViewRays static_view_;
  uint32_t id_ = 0, sandwich_ = 0;
  uint64_t dyn_count_ = 0;
  std::array<uint64_t, 8> fault_frames_{};
  size_t fault_head_ = 0;
  // the set trigger
  bool prev_cap_ = false;  // the previous plan was a capture (its in.set is the reference)
  SetSig set_ref_, set_prev_;
#if M53_MUTANT == 30
  SetSig set_cap_in_;
#endif
  bool set_ref_valid_ = false, set_prev_valid_ = false;
  bool set_trig_ = false, set_cancel_now_ = false, set_gap_wait_now_ = false;
  bool set_have_last_ = false;
  int64_t set_last_ns_ = 0;
  // the dd rule: dd at the previous basis, the layer's dd (at the capture's basis; valid: made by a capture at level
  // != 0 whose two samples agreed), the last dd-only capture (dd_gap_ns), this frame's difference is dd alone
  float dd_prev_ = 0, set_ref_dd_ = 0;
  bool set_ref_dd_valid_ = false, set_dd_only_ = false, dd_have_last_ = false;
  int64_t dd_last_ns_ = 0;
  // the run's layer at every level (PlanOut::layer_dd)
  float layer_dd_ = 0;
  bool layer_dd_amb_ = false;
};

// ---- the render thread: pairing + decision table --------------------------------------------------------------------
// kPairPass: content hash and seq proven, but the consumer slot is a stagger pass-through basis (decided_pass). Before,
// every pass basis was kPairHash ("unknown"); right after a run frame that made the planner's own pass_hash refusal
// word (All, no run) a corner_pair + fault.
enum Pair : uint8_t { kPairOk = 0, kPairHash, kPairPeqc, kPairStale, kPairEmpty, kPairPass, kPairCount };
inline constexpr const char* kPairNames[kPairCount] = {"ok", "hash", "peqc", "stale", "empty", "pass"};

// The pairing verdict of the word taken for the render frame being decided.
//   word_seq / prev_seq: the taken word's seq and the last taken seq (have_prev: one was taken before),
//   slot_hash: the hash main stored with the word, decided: SstHash of the consumer slot now (decided_valid / pass).
inline Pair PairOf(bool empty, bool p_eq_c, bool decided_valid, bool decided_pass, uint64_t slot_hash,
                   uint64_t decided, bool have_prev, uint32_t prev_seq, uint32_t word_seq) {
  if (empty) return kPairEmpty;
  if (p_eq_c) return kPairPeqc;
#if M53_MUTANT == 10
  (void)slot_hash, (void)decided;  // mutant: no content check
  if (!decided_valid) return kPairHash;
#else
  if (!decided_valid || slot_hash != decided) return kPairHash;
#endif
  if (have_prev) {
    const uint32_t d = word_seq - prev_seq;
    if (d != 1 && d != 2) return kPairStale;
  }
#if M53_MUTANT == 24
  return decided_pass ? kPairHash : kPairOk;  // mutant: a proven word on a pass-through basis is "unknown" again
#else
  return decided_pass ? kPairPass : kPairOk;
#endif
}
// The run's end seen by the render thread: the previous taken word was a run word, this one is a proven non-run word
// (ok, or pass: the planner's own pass_hash refusal for this basis).
inline bool RunEnded(bool prev_run, bool word, Pair pair, bool run) {
  return prev_run && word && (pair == kPairOk || pair == kPairPass) && !run;
}

enum Row : uint8_t {
  kRowNone = 0,      // nothing planned / today's frame
  kRowAll,           // filter All in a run (or force_redraw: an oracle reference)
  kRowAfterKept,     // All, but the previous executed kind kept texture 15 (capture / abort): forced redraw
  kRowCap,           // capture
  kRowDyn,           // dynamic, layer acked
  kRowDynUnacked,    // dynamic, the recorder's ack not seen yet
  kRowAbort,         // fail closed, texture 15 kept (R0 dropped at the recorder)
  kRowCornerCap,     // statics only reach 15 for one frame
  kRowCornerDyn,     // dynamics only reach 15 for one frame
  kRowCornerPair,    // an unknown (maybe filtered) frame drawn
  kRowNotOwned,      // filtered, but T-hold does not own the frame (decided late / recorder's rule)
  kRowLate,          // filtered, decided at the Present: no window drawn this frame
  kRowNotRedraw,     // Decide returned night / no data / inverted / no drop: bits cleared
  kRowNeg,           // a T-hold negative control on
  kRowRunEnd,        // the first frame after a run: forced redraw (S1 / the car blob act again on a fresh atlas)
  kRowCount
};
inline constexpr const char* kRowNames[kRowCount] = {
    "none", "all", "after_kept", "cap", "dyn", "dyn_unacked", "abort", "corner_cap", "corner_dyn", "corner_pair",
    "notowned", "late", "not_redraw", "neg", "run_end"};
enum After : uint8_t {
  kAfterToday = 0,  // SstgT1After's own code
  kAfterKeep,       // drawn / drawn_ns / have_drawn untouched (texture 15 not redrawn with this basis this frame)
  kAfterForget,     // have_drawn = false (the next decision redraws)
  kAfterCapture,    // drawn untouched; the static layer = {decided, id}
};
struct ResolveIn {
  uint8_t mode = 0;           // 1 plan only, 2 live
  Pair pair = kPairEmpty;
  PlanWord w;
  bool inflight_filtered = false;  // an unknown frame may be filtered (MaybeFilteredWhenEmpty / a run word in flight)
  bool run_ended = false;          // the previous taken word was a run word, this one is not (the run's last atlas)
  bool owned = false, late = false, neg = false;
  bool same = false;             // s.have_drawn && s.decided == s.drawn
  bool static_ok = false;        // the render thread executed the capture of w.id with this basis (decided)
  bool static_acked = false;     // the recorder reported a valid snapshot of w.id
  bool rec_able = false;         // feedback bit 7 and not tripped
  bool prev_kept = false;        // the previous executed kind was capture / abort (15 kept, not redrawn)
};
struct ResolveOut {
  Row row = kRowNone;
  SplitKind kind = SplitKind::kNone;
  bool tag = false;
  bool sst_redraw = false;  // force T-hold's redraw (the kDriveBitSst path)
  After after = kAfterToday;
  bool fault = false;
  bool static_lost = false;
};

inline ResolveOut Resolve(const ResolveIn& in) {
  ResolveOut o;
  const bool filtered = in.w.filter != Filter::kAll;
  // kPairPass with the planner's own refusal word (All, no run): the word is proven this frame's, its scans read it or
  // an empty scan word -> unfiltered, today's frame (SstgT1Before redraws a pass basis itself). Not unknown. A run /
  // filtered word on a pass basis stays unknown (the planner did not see the pass): a fault as before.
  const bool known = in.pair == kPairOk || (in.pair == kPairPass && !filtered && !in.w.run);
  const auto abort_or_corner = [&](Row corner) {
    o.fault = true;
    o.static_lost = true;
    if (in.same) {
      o.row = kRowAbort;
      o.kind = SplitKind::kAbort;
      o.sst_redraw = true;  // a redraw record (window present; the recorder drops R0)
      o.after = kAfterKeep;
    } else {
      o.row = corner;
      o.sst_redraw = true;
      o.after = kAfterForget;
    }
  };
  if (in.neg) {
    // T-hold's negative controls (N2 no drop / N3 inverted) make the record's kind bits void: a maybe-filtered frame
    // cannot be aborted, only forgotten
    o.row = kRowNeg;
    const bool unknown = in.pair == kPairEmpty ? in.inflight_filtered : (!known || in.w.abort);
    if (filtered || unknown) {
      o.row = kRowCornerPair;
      o.sst_redraw = true;
      o.after = kAfterForget;
      o.fault = true;
      o.static_lost = true;
    }
    return o;
  }
  if (in.late) {
    // no shadow command reached the hooks: nothing was drawn, nothing to keep (SstgT1After forgets on its own)
    if (in.pair != kPairEmpty && (filtered || in.w.run)) {
      o.row = kRowLate;
      o.static_lost = filtered && in.w.filter == Filter::kStaticOnly;
    }
    return o;
  }
  if (in.pair == kPairEmpty) {
    if (in.inflight_filtered) {
      // an empty slot while filtered words are in flight: this render frame's scan may have read a filter the
      // render thread cannot see any more
      abort_or_corner(kRowCornerPair);
      return o;
    }
    if (in.prev_kept) {
      o.row = kRowAfterKept;
      o.sst_redraw = true;
    }
    return o;
  }
  if (!known || in.w.abort) {
    if (!filtered && !in.w.run && !in.inflight_filtered) return o;  // an unfiltered frame outside any run: today's
    abort_or_corner(kRowCornerPair);
    return o;
  }
  if (!in.owned) {
    if (filtered) {
      o.row = kRowNotOwned;
      o.fault = true;
      o.static_lost = true;
      o.after = kAfterForget;
    }
    return o;
  }
  if (!filtered) {
    o.row = in.w.run || in.w.force_redraw ? kRowAll : kRowNone;
    if (in.w.force_redraw) {
      o.sst_redraw = true;
      o.tag = in.w.tag;
    } else if (in.prev_kept) {
      o.row = kRowAfterKept;
      o.sst_redraw = true;
    } else if (in.run_ended && !in.w.run) {
      // the last run frame's atlas holds the moving casters' real silhouettes while S1 / the blob act again from
      // this frame on: redraw instead of letting T-hold keep it (no double shadow at the run's end)
      o.row = kRowRunEnd;
      o.sst_redraw = true;
    }
    return o;
  }
  if (in.w.filter == Filter::kStaticOnly) {
    if (!in.same) {
      o.row = kRowCornerCap;
      o.sst_redraw = true;
      o.after = kAfterForget;
      o.fault = true;
      o.static_lost = true;
      return o;
    }
    if (!in.rec_able) {
      abort_or_corner(kRowCornerCap);
      return o;
    }
    o.row = kRowCap;
    o.kind = SplitKind::kCapture;
    o.sst_redraw = true;
    o.after = kAfterCapture;
    o.tag = in.w.tag;
    return o;
  }
  // dynamic only
#if M53_MUTANT == 11
  if (true) {  // mutant: the static layer's existence is not checked
#else
  if (in.static_ok && in.rec_able) {
#endif
    o.kind = SplitKind::kDynamic;
    o.sst_redraw = true;
    o.tag = in.w.tag;
    o.row = in.static_acked ? kRowDyn : kRowDynUnacked;
    o.after = in.static_acked ? kAfterToday : kAfterKeep;
    return o;
  }
  abort_or_corner(kRowCornerDyn);
  return o;
}

// Mode 1 (plan only) never forces T-hold's redraw, so its bookkeeping counts a plain hold on a row that asks for the
// redraw as the plain redraw mode 2 would get (the title glue ORs this into redraw_plain before ApplyVerdict).
inline bool Mode1CountsHoldAsRedraw(uint32_t mode, bool row_wants_redraw, bool verdict_hold, bool flags_plain) {
#if M53_MUTANT == 20
  (void)mode, (void)row_wants_redraw, (void)verdict_hold, (void)flags_plain;
  return false;  // mutant: every held capture = not_redraw + fault
#else
  return mode == 1 && row_wants_redraw && verdict_hold && flags_plain;
#endif
}

// After quest_thold::Decide: kind bits survive only on a plain redraw record (no N2 / N3 flags).
inline void ApplyVerdict(ResolveOut& o, bool redraw_plain, bool filtered) {
  if (redraw_plain) return;
  if (o.kind == SplitKind::kNone && !filtered) return;
  o.kind = SplitKind::kNone;
  o.row = kRowNotRedraw;
  o.static_lost = true;
  if (filtered) {  // a filtered window that is not a redraw record: night drops it; no data / N2 / N3 cannot keep 15
    o.after = kAfterForget;
    o.fault = true;
  }
}

// ---- the recorder: one title frame's stage machine ------------------------------------------------------------------
enum RecRef : uint8_t {
  kRrNone = 0,
  kRrTailOff, kRrTripped, kRrNoTs, kRrShHeld, kRrDiag, kRrSkip, kRrN3, kRrD0, kRrAlloc, kRrShape, kRrLostId,
  kRrNoLead, kRrPart, kRrNoR0, kRrNegctl,
  kRrCount
};
inline constexpr const char* kRecRefNames[kRrCount] = {
    "none", "tail_off", "tripped", "no_ts", "sh_held", "diag", "skip", "n3", "d0", "alloc", "shape", "lost_id",
    "no_lead", "part", "no_r0", "negctl"};
enum class RecStage : uint8_t { kIdle = 0, kArmed, kRestored, kDone };
enum RecAct : uint8_t { kRaNone = 0, kRaRestore = 1, kRaSnapshot = 2, kRaDropR0 = 4 };

struct RecEnv {        // facts of the part / window at the hook
  bool tail = false;   // the tail runs this part with T5(b)
  bool tripped = false, ts = false, sh_held = false, diag = false, skip = false, n3 = false;
  bool d0_ok = false;  // depth aspect, 1 sample, defined layout, an image
  bool lead = false;   // a full leading clear of d0 was seen in this part before the first window draw
  bool snap_valid = false, snap_shape = false;  // S valid; S matches d0 (image / size / format)
  uint32_t snap_id = 0;
};
struct RecSplit {
  SplitKind kind = SplitKind::kNone;
  uint32_t id = 0;
  bool tag = false;
  RecStage stage = RecStage::kIdle;
  uint8_t refusal = kRrNone;
  bool faulted = false;
  // a new title frame's record (kind bits of a live redraw record; kNone otherwise)
  void Begin(SplitKind k, uint32_t i, bool t) {
    kind = k;
    id = i;
    tag = t;
    stage = k == SplitKind::kNone ? RecStage::kIdle : RecStage::kArmed;
    refusal = kRrNone;
    faulted = false;
  }
  void Refuse(uint8_t r) {
    if (refusal == kRrNone) refusal = r;
    faulted = true;
    kind = SplitKind::kAbort;
  }
  static uint8_t Common(const RecEnv& e) {
    if (!e.tail) return kRrTailOff;
    if (e.tripped) return kRrTripped;
    if (!e.ts) return kRrNoTs;
    if (e.sh_held) return kRrShHeld;
    if (e.diag) return kRrDiag;
    if (e.skip) return kRrSkip;
    if (e.n3) return kRrN3;
    if (!e.d0_ok) return kRrD0;
    return kRrNone;
  }
  // The first window draw of the part (the stage survives the part boundary only as kArmed: a window drawn in an
  // earlier part with the restore not done is a refusal).
  uint8_t AtWindow(const RecEnv& e, bool first_part_window) {
    if (kind != SplitKind::kDynamic || stage != RecStage::kArmed) return kRaNone;
    if (!first_part_window) {
      Refuse(kRrPart);
      return kRaNone;
    }
    uint8_t r = Common(e);
    if (!r && !e.lead) r = kRrNoLead;
    if (!r && !e.snap_valid) r = kRrLostId;
    if (!r && e.snap_id != id) r = kRrLostId;
    if (!r && !e.snap_shape) r = kRrShape;
    if (r) {
      Refuse(r);
      return kRaNone;
    }
    stage = RecStage::kRestored;
    return kRaRestore;
  }
  // R0 (d0 -> 13). Capture: snapshot then drop; abort: drop. Dynamic: restored at the window -> R0 recorded; no window
  // draw in this title frame before R0 (blocking 2: an empty DynamicOnly caster list, the title still issues R0) ->
  // the restore right before R0 (kRaRestore: S -> d0, then R0 recorded = statics only), refused -> drop; a window seen
  // but not restored -> drop (part).
  uint8_t AtR0(const RecEnv& e, bool window_seen) {
    if (kind == SplitKind::kNone || stage == RecStage::kDone) return kRaNone;
    if (kind == SplitKind::kCapture) {
      const uint8_t r = Common(e);
      stage = RecStage::kDone;
      if (r) {
        Refuse(r);
        return kRaDropR0;
      }
      return kRaSnapshot | kRaDropR0;
    }
    if (kind == SplitKind::kDynamic) {
#if M53_MUTANT == 12
      (void)window_seen;
      stage = RecStage::kDone;  // mutant: R0 of an unrestored dynamic frame recorded (dynamics only reach 15)
      return kRaNone;
#else
      if (stage == RecStage::kRestored) {
        stage = RecStage::kDone;
        return kRaNone;
      }
      if (stage == RecStage::kArmed && !window_seen) {
        uint8_t r = Common(e);
        if (!r && (!e.snap_valid || e.snap_id != id)) r = kRrLostId;
        if (!r && !e.snap_shape) r = kRrShape;
        if (!r) {
          stage = RecStage::kDone;
#if M53_MUTANT == 17
          return kRaNone;  // mutant: R0 of a window-less dynamic frame recorded without the restore (statics lost)
#else
          return kRaRestore;
#endif
        }
        Refuse(r);
      } else {
        Refuse(kRrPart);
      }
#endif
    }
    stage = RecStage::kDone;
    return kRaDropR0;  // abort
  }
  // The title frame ends: a planned kind without its R0 = texture 15 not updated (as a hold), a fault.
  bool End() {
    const bool no_r0 = kind != SplitKind::kNone && stage != RecStage::kDone;
    if (no_r0) Refuse(kRrNoR0);
    return faulted;
  }
};

// ---- GPU time trip (as quest_hiz::TripGuard, quest/hiz/hiz_logic.h) -------------------------------------------------
struct TripGuard {
  uint32_t slow = 0;
  bool tripped = false;
  // one measured copy; true exactly on the sample that trips: one above `once_ns` or `run` in a row above `slow_ns`
  bool Step(uint64_t ns, uint64_t once_ns, uint64_t slow_ns, uint32_t run) {
    slow = ns > slow_ns ? slow + 1 : 0;
#if M53_MUTANT == 13
    (void)run;
    if (tripped || !(ns > once_ns)) return false;  // mutant: the run of slow copies never trips
#else
    if (tripped || !(ns > once_ns || slow >= run)) return false;
#endif
    tripped = true;
    return true;
  }
};

// ---- oracle compare --------------------------------------------------------------------------------------------------
enum class OracleVerdict : uint8_t { kPass = 0, kFail, kSkipMoving, kSkipEmpty };
// Why a sample failed: a real far texel, or more jitter texels than OracleTol::jitter_max.
enum OracleWhy : uint8_t { kOwNone = 0, kOwReal, kOwJitterMany, kOwCount };
inline constexpr const char* kOracleWhyNames[kOwCount] = {"none", "real", "jitter_many"};
// The jitter tolerance. Texture 15 holds the hardware depth x Wc = the linear depth along the sun (1.0 = 1024 m by day,
// slot+20 = 512); the depth is 24-bit, so the value grid is 2^-24 x Wc(x, y), Wc = 2 / (1 - m), m = the texel's
// distance from the atlas centre over the half size along the leading axis, m = max(|x - w/2| / (w/2), |y - h/2| /
// (h/2)) with the integer texel index (no half-texel offset: this reproduces the logged empty values exactly, (859,26)
// 49.2308, (1255,336) 51.2, (1253,276) 47.4074, (1252,210) 45.7143; the earlier "+ 0.5" was half a texel off): 0.125 mm
// at the apex, ~1.9 mm at 230 m. A far bad texel with |A1 - B| <= `steps` grid steps there (default 2: 0.25 mm at the
// apex .. 7.8 mm at the Wc clamp 64) is `jitter`, not `real`; more than `jitter_max` of them fail the sample
// (jitter_many:
// a systematic loss of precision). A missing / extra caster or an HD <-> LOD step (the smallest real deltas in the
// logs 5.4e-4 .. 2e-3 = 0.55 .. 2 m) stays real. eps_abs > 0 replaces the per-texel bound by |A1 - B| <= eps_abs.
// The default-constructed tolerance is none (every far bad texel is real: the behaviour before).
struct OracleTol {
  double eps_abs = 0;        // > 0: a fixed bound instead of the per-texel steps
  float steps = 0;           // the per-texel bound in 24-bit depth grid steps (0 with eps_abs 0: no jitter class)
  uint32_t jitter_max = 16;  // more jitter texels than this: FAIL jitter_many
  float wc_max = 64.0f;      // Wc clamp (the outermost texels: m -> 1)
  static OracleTol Design() {
    OracleTol t;
    t.steps = 2.0f;
    return t;
  }
};
// Wc at texel (x, y) of a w x h atlas (without a size: the apex value 2).
inline float OracleWc(uint32_t x, uint32_t y, uint32_t w, uint32_t h, float wc_max) {
  if (!w || !h) return 2.0f;
  const double hx = 0.5 * w, hy = 0.5 * h;
  const double mx = std::fabs(double(x) - hx) / hx, my = std::fabs(double(y) - hy) / hy;
  const double one_m = 1.0 - (mx > my ? mx : my);
  if (!(one_m > 2.0 / wc_max)) return wc_max;
  return float(2.0 / one_m);
}
// The bound on |A1 - B| at texel (x, y): eps_abs, or steps x 2^-24 x Wc; 0 = no jitter class.
inline double OracleTolAt(const OracleTol& t, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
#if M53_MUTANT == 27
  (void)t, (void)x, (void)y, (void)w, (void)h;
  return INFINITY;  // mutant: the jitter bound infinite (every far bad texel is jitter)
#else
  if (t.eps_abs > 0) return t.eps_abs;
  if (!(t.steps > 0)) return 0;
  return double(t.steps) * (1.0 / 16777216.0) * OracleWc(x, y, w, h, t.wc_max);
#endif
}
struct OracleResult {
  OracleVerdict v = OracleVerdict::kSkipMoving;
  OracleWhy why = kOwNone;
  uint64_t stable = 0, moving = 0, bad = 0;
  uint64_t shadowed = 0;  // stable texels below the stable maximum (the far / lit value): a shadow both A1 and A2 hold
  int64_t first_bad = -1;
  uint32_t a1 = 0, b = 0;  // the first bad texel's bits
  // : a bad texel with a moving texel (A1 != A2) within `halo` texels is `bad_near` -- a caster that moves by a few
  // ULP per frame leaves texels where A1 == A2 by coincidence; only far texels can fail the sample. Without a width
  // every bad texel is far.
  uint64_t bad_near = 0, bad_far = 0;
  int64_t first_far = -1;
  float far_delta_max = 0, near_delta_max = 0;  // |A1 - B| as floats
  uint32_t bad_box[4] = {~0u, ~0u, 0, 0};      // x0, y0, x1, y1 of the bad texels (needs a width)
  uint32_t moving_box[4] = {~0u, ~0u, 0, 0};
  // far = real + jitter (OracleTol); only real texels (or too many jitter texels) fail the sample. first_real with its
  // bits (the FAIL line printed first_bad's bits: a near texel there).
  uint64_t bad_real = 0, bad_jitter = 0;
  int64_t first_real = -1;
  uint32_t real_a1 = 0, real_b = 0;
  float real_delta_max = 0, jitter_delta_max = 0;
  float jitter_steps_max = 0;                  // max |A1 - B| / (2^-24 x Wc) of the jitter texels
  uint32_t real_box[4] = {~0u, ~0u, 0, 0};
};
// The near class's halo (gta4_quest_m53_split_oracle_halo, default 2): Chebyshev radius in texels, clamped to 8.
inline constexpr uint32_t kOracleHaloDefault = 2, kOracleHaloMax = 8;
// a1 / b / a2: texture 15 (32-bit float texels) after the reference before, the split frame, the reference after.
// A PASS needs `min_shadowed` stable texels that hold a shadow (value below the stable maximum, as floats): a scene
// without a held shadow cannot show a missing static layer (such a scene was a blind PASS, now kSkipEmpty).
inline OracleResult OracleCompare(const uint32_t* a1, const uint32_t* b, const uint32_t* a2, size_t n,
                                  double min_stable = 0.9, uint64_t min_shadowed = 64, uint32_t w = 0,
                                  uint32_t halo = kOracleHaloDefault, const OracleTol& tol = OracleTol{}) {
  OracleResult r;
  const auto as_float = [](uint32_t u) {
    float f;
    static_assert(sizeof f == 4);
    std::memcpy(&f, &u, 4);
    return f;
  };
  const size_t h = w ? n / w : 0;
  const auto grow = [w](uint32_t* box, size_t i) {
    const uint32_t x = uint32_t(i % w), y = uint32_t(i / w);
    if (x < box[0]) box[0] = x;
    if (y < box[1]) box[1] = y;
    if (x > box[2]) box[2] = x;
    if (y > box[3]) box[3] = y;
  };
  // a moving texel within `halo` texels (Chebyshev) of texel i; without a width nothing is near
  const auto near_moving = [&](size_t i) {
#if M53_MUTANT == 23
    if (w) return true;  // mutant: every bad texel counts as near a moving one (the oracle never fails)
#endif
    if (!w || !h) return false;
#if M53_MUTANT == 42
    (void)halo;
    const int64_t x = int64_t(i % w), y = int64_t(i / w), k = 2;  // mutant: the halo fixed at today's 2
#else
    const int64_t x = int64_t(i % w), y = int64_t(i / w), k = int64_t(halo < kOracleHaloMax ? halo : kOracleHaloMax);
#endif
    for (int64_t yy = y - k; yy <= y + k; ++yy) {
      if (yy < 0 || yy >= int64_t(h)) continue;
      for (int64_t xx = x - k; xx <= x + k; ++xx) {
        if (xx < 0 || xx >= int64_t(w)) continue;
        const size_t j = size_t(yy) * w + size_t(xx);
        if (a1[j] != a2[j]) return true;
      }
    }
    return false;
  };
  float stable_max = -INFINITY;
  for (size_t i = 0; i < n; ++i) {
#if M53_MUTANT == 14
    const bool stable = a2 != nullptr;  // mutant: the stable mask ignored
#else
    const bool stable = a1[i] == a2[i];
#endif
    if (!stable) {
      ++r.moving;
      if (w) grow(r.moving_box, i);
      continue;
    }
    ++r.stable;
    if (const float v = as_float(a1[i]); v > stable_max) stable_max = v;
#if M53_MUTANT == 15
    if (a2[i] != a1[i]) {  // mutant: A1 compared with A2 instead of B
#else
    if (b[i] != a1[i]) {
#endif
      if (r.first_bad < 0) {
        r.first_bad = int64_t(i);
        r.a1 = a1[i];
        r.b = b[i];
      }
      ++r.bad;
      const float d = std::fabs(as_float(a1[i]) - as_float(b[i]));
      if (w) grow(r.bad_box, i);
      if (near_moving(i)) {
        ++r.bad_near;
        if (d > r.near_delta_max) r.near_delta_max = d;
      } else {
        ++r.bad_far;
        if (r.first_far < 0) r.first_far = int64_t(i);
        if (d > r.far_delta_max) r.far_delta_max = d;
        const uint32_t x = w ? uint32_t(i % w) : 0u, y = w ? uint32_t(i / w) : 0u;
        if (double(d) <= OracleTolAt(tol, x, y, w, uint32_t(h))) {  // (NaN: real)
          ++r.bad_jitter;
          if (d > r.jitter_delta_max) r.jitter_delta_max = d;
          const float step = float((1.0 / 16777216.0) * OracleWc(x, y, w, uint32_t(h), tol.wc_max));
          if (const float st = d / step; st > r.jitter_steps_max) r.jitter_steps_max = st;
        } else {
          ++r.bad_real;
          if (r.first_real < 0) {
            r.first_real = int64_t(i);
            r.real_a1 = a1[i];
            r.real_b = b[i];
          }
          if (!(d <= r.real_delta_max)) r.real_delta_max = d;  // (NaN propagates)
          if (w) grow(r.real_box, i);
        }
      }
    }
  }
  for (size_t i = 0; i < n; ++i)
    if (a1[i] == a2[i] && as_float(a1[i]) < stable_max) ++r.shadowed;
  if (r.bad_real) {
    r.v = OracleVerdict::kFail;
    r.why = kOwReal;
  } else if (r.bad_jitter > tol.jitter_max) {
    r.v = OracleVerdict::kFail;
    r.why = kOwJitterMany;
  } else if (!(n && double(r.stable) >= min_stable * double(n))) r.v = OracleVerdict::kSkipMoving;
#if M53_MUTANT == 18
  else if ((void)min_shadowed, true) r.v = OracleVerdict::kPass;  // mutant: a scene without any held shadow passes
#else
  else if (r.shadowed < min_shadowed) r.v = OracleVerdict::kSkipEmpty;
  else r.v = OracleVerdict::kPass;
#endif
  return r;
}

// The oracle dump budget (gta4_quest_m53_split_oracle_dump K): the first K real FAILs of a session write texture 15
// of A1 / B / A2. A failed write consumes its slot too (no retry storm).
// K is capped at kOracleDumpMax (one dump = 3 x 6.55 MB and a recorder-thread hitch).
inline constexpr uint32_t kOracleDumpMax = 8;
struct OracleDumpBudget {
  uint32_t done = 0;
  bool Take(uint32_t k, OracleWhy why) {
    if (k > kOracleDumpMax) k = kOracleDumpMax;
    if (why != kOwReal || done >= k) return false;
    ++done;
    return true;
  }
};

// The recorder's sandwich bookkeeping: tagged title frames must be A1 (kind none), B (kind dynamic), A2 (kind none)
// on consecutive title frames. Returns the role of this tagged frame or kRoleNone (a tagged non-none frame out of
// order: the caller skips the sample with reason `order`). A tagged none frame while a sandwich is unfinished (the
// title cancelled it at set level >= 2, or a frame was lost) restarts as A1: not a skip, counted in `restarts`.
struct OracleSeq {
  uint32_t next = kRoleA1;
  uint64_t last_frame = 0;
  uint64_t restarts = 0;  // unfinished sandwiches dropped by a new A1 (the title's cancels show up here)
  OracleRole Note(uint64_t title_frame, SplitKind k) {
    const bool consecutive = next == kRoleA1 || title_frame == last_frame + 1;
    OracleRole role = kRoleNone;
    if (next == kRoleA1 && k == SplitKind::kNone) role = kRoleA1;
    else if (next == kRoleB && consecutive && k == SplitKind::kDynamic) role = kRoleB;
    else if (next == kRoleA2 && consecutive && k == SplitKind::kNone) role = kRoleA2;
    if (role == kRoleNone) {
      // restart: a tagged none frame may begin a new sandwich
      if (k == SplitKind::kNone) ++restarts;
      next = k == SplitKind::kNone ? kRoleB : kRoleA1;
      last_frame = title_frame;
      return k == SplitKind::kNone ? kRoleA1 : kRoleNone;
    }
    next = role == kRoleA2 ? kRoleA1 : role + 1;
    last_frame = title_frame;
    return role;
  }
};

}  // namespace quest_m53
