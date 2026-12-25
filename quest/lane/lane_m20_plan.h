// M2-0 "census and cost probe" (gta4_quest_lane bit 1, LOG ONLY): the std-only parts. No renderer type, no include
// outside std and lane_types.h: included at global scope by graphics_system.cpp (next to lane_types.h) and by the
// host test quest/lane/tests/lane_m20_tests.cpp (bash quest/lane/tests/run_lane_tests.sh). The renderer glue is
// quest/lane/lane_m20.inc.
//
// WHAT M2-0 MEASURES. M2 (the G-buffer member lane, bit 16) would take the placed A-full members that directly follow
// a head out of the worker's expansion and serve them at the head on the recorder. Before any of its ~29 days of code
// the census answers section 12's question from the running game: how many members per frame the lane would take
// (L, after admission gates 1-9 and the coverage table), how many of them would go late and why, what a LaneMem
// build from interns costs, how often the P4a keyed bind would miss for a member. Nothing here changes a picture or
// a draw stream: the real path runs as today and the census watches it.
//   * LaneWouldTail / LaneWouldStep: gate 9 (link and placement, from the real writer's step -- M1 proved the
//     record-made step equal to it, 22.4 M checks) and gate 8 (coverage, new tails only) of one record, given the
//     first failure of gates 1-7 (computed by the renderer against the tail's head or the candidate head); the
//     tail state (head, last window slot).
//   * LaneCover: the coverage table (section 1.5): 4096 atomic 64-bit slots, written by the recorder at every A-full
//     head walk it classifies (G-buffer runs), read by the worker once per new tail. Simulated here: its answers
//     gate the census's would-be tails exactly as they would gate M2's real ones.
//   * LaneM20Frame: the would-be tails of one assembly frame (worker writes, follows its frame through
//     SwapAssemblyFrame as P5 / NdLite records do; the recorder marks each member's outcome); LaneM20Tally: the
//     frame's outcome per member -- served (today's head walk skipped it), late by cause, the P4a bind outcome --
//     and per head (never reached the live hook, no run opened, the head issue gated, nothing proven).
//   * LaneSetDeltaSame: gate 5 (the late command's "S_H + delta" snapshot equals SnapshotPipeline).
//   * LaneMem: M2's 64-byte member record, built 1 of 64 would-be members and timed (the cost probe).
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>

#include "lane_types.h"

namespace quest_lane {

// ---- admission (lane m20 adm_fail[...] order; section 1.2 gates 1-9) ----
enum LaneAdmWhy : uint8_t {
  kAdmOk,
  kAdmFrame,     // 1: frame gates (pipelined, nd_runs >= 2, lean head + lite bits, m46 0, p5 0, C1w off, ...)
  kAdmRec,       // 2: not a DIP / audited / compare refs / transient texset / volatile stream set
  kAdmPre,       // 2: the expansion's preconditions (interns, ring constants) or TitleOpt on
  kAdmMat,       // 3: material: VS-only / plan role / water / VS textures / ps41 / L-a / temporal / light role
  kAdmIso,       // 3: IsoW: a lighting role, a light trace, a water PS
  kAdmHead,      // 4: no head (no open tail and the previous expansion is not the record before / was laned,
                 //    something retained since) or the head's material / fixed / targets / draw word differ
  kAdmObj,       // 4: VS / PS / declaration objects or "no PS" differ from the head snapshot's
  kAdmCore,      // 4: run-key facts (target, core, family, refusal) differ from the head's
  kAdmBool,      // 4: booleans / device differ or the bool revision moved since the head
  kAdmSetDelta,  // 5: the snapshot differs from the head's outside the delta, or the delta from the record
  kAdmPhase,     // 6: record phase != worker stack top or != the head's
  kAdmDyntex,    // 7: a texset stage resource is not a guest snapshot / GPU-produced / a packed depth alias
  kAdmCover,     // 8: (new tail) the coverage table says the recorder's last walk of this key did not serve all
  kAdmLink,      // 9: the real writer did not place the record (no link)
  kAdmPlace,     // 9: placed, but not the run's next slot (new tail: no p.head -- the previous draw is not made
                 //    slot 0 of a window this record opens; open tail: q != last + 1, no rollover)
  kAdmCount
};
inline constexpr std::array<const char*, kAdmCount> kAdmNames{
    "ok", "frame", "rec", "pre", "mat", "iso", "head", "obj", "core", "bool", "setdelta", "phase", "dyntex", "cover",
    "link", "place"};

// ---- late causes (lane m20 would_late_pf[...] order) ----
// A would-be member M2 would NOT serve at its head (it would be built and recorded late, section 3), by the first
// cause that applies: frameoff (a record-time frame-off frame: every tail late), pft (the P4a keyed bind missed or
// was refused for the member: M2 materializes it), then the head walk's own outcome for the member -- key_suffix
// (stop at a per-member geometry reason: its feed key not in the block cache, or the block's count / stride: the
// member and the rest of its tail), cover (stop at a key-level reason the coverage table exists to learn: flags,
// binding, draw, pipeline, stream, window, stencil, shared), marker (the walk met a command other than the tail's
// next member: a tail member not at its title-order place), pred (today's prediction ended inside the tail: the
// recorder's link refused it -- page / copy / rest -- which M2 proves the same way), unreached (the head never
// walked the member: no live hook, no run opened, the head issue gated, the frame ended), other_head (its own head's
// walk never ran, but today another head's walk served it -- M2 serves a tail only at its own head, section 1.3: the
// catch-all sends it late, the served-today kind). key_suffix also takes the other per-member stops (draw, window,
// stream: the member's own draw args, placement and stream set), which LaneCoverDelta leaves at 0.
enum LaneLateWhy : uint8_t {
  kLateCover,
  kLateKeySuffix,
  kLatePft,
  kLateFrameOff,
  kLateUnreached,
  kLateMarker,
  kLatePred,
  kLateOtherHead,
  kLateCount,
  kLateNone = 0xFF
};
inline constexpr std::array<const char*, kLateCount> kLateNames{"cover",     "key_suffix", "pft",  "frameoff",
                                                                "unreached", "marker",     "pred", "other_head"};

// The head walk's stop reasons (nd_af_head.h NdAfHeadWhy, mirrored; lane_m20.inc static_asserts the values).
enum : uint8_t {
  kLaneHwOk,
  kLaneHwBetween,
  kLaneHwEnd,
  kLaneHwFlags,
  kLaneHwBinding,
  kLaneHwDraw,
  kLaneHwPipeline,
  kLaneHwStream,
  kLaneHwKey,
  kLaneHwCount,
  kLaneHwWindow,
  kLaneHwStencil,
  kLaneHwShared,
  kLaneHwWhyCount
};
// The late cause of the member a walk stopped at (and of every later member of its tail). `why` ok = the walk
// proved every PREDICTED member: a tail member past them lay beyond today's prediction (pred).
constexpr uint8_t LaneLateOfHeadWhy(uint8_t why) {
  switch (why) {
    case kLaneHwOk: return kLatePred;
    case kLaneHwBetween: return kLateMarker;
    case kLaneHwEnd: return kLateUnreached;
    case kLaneHwKey:
    case kLaneHwCount:
    case kLaneHwDraw:
    case kLaneHwWindow:
    case kLaneHwStream: return kLateKeySuffix;
    default: return kLateCover;
  }
}
// A stop for a reason that depends on the member's own inputs, not on the head's key (section 1.5 "per-member":
// the feed key, the block's count, the member's draw args, its window slot, its stream set).
constexpr bool LaneHwPerMember(uint8_t why) {
  return why == kLaneHwKey || why == kLaneHwCount || why == kLaneHwDraw || why == kLaneHwWindow ||
         why == kLaneHwStream;
}
// The coverage update of one walk (section 1.5): every predicted member proven +1; a per-member stop or the frame's
// end 0; any other (key-level: class / flags, binding -- it holds the page / copy the design names --, pipeline,
// stencil, shared, between) stop -2.
constexpr int LaneCoverDelta(uint8_t why) {
  return why == kLaneHwOk ? 1 : (LaneHwPerMember(why) || why == kLaneHwEnd) ? 0 : -2;
}
// The update of a walk of a head that carries a would-be tail (K 8): a walk that proved every PREDICTED member but
// stopped inside the tail (`tail_stop`: today's prediction ended there -- the recorder's link refused page / copy /
// rest -- or it proved another command at a member's place) is a key-level stop for M2, which predicts from the tail
// and would stop on those same checks: -2. So a key oscillates as M2's own table would (laned, stop, demoted,
// unlaned full walk, promoted).
constexpr int LaneCoverDeltaOfWalk(uint8_t why, bool tail_stop) {
  return why == kLaneHwOk && tail_stop ? -2 : LaneCoverDelta(why);
}

// ---- the coverage table (section 1.5) ----
// Slot word: key32 << 32 | (lean frame mod 2^28) << 4 | counter (2 bits); 0 = empty. key32 = the high half of
// LaneCoverKey (0: refused, never stored). Recorder (one thread at a time: the recorder, or the worker while the
// recorder is idle) writes with relaxed stores, the worker reads with relaxed loads: a stale read changes the
// census's coverage answer, never anything else (a hint).
// Counter: a key's first walk starts it at 1, a full walk adds 1 (max 3), a key-level stop takes 2 (min 0). Hit =
// counter >= 2 and the slot's frame no more than `horizon` lean frames before the asking frame: so a key is laned
// from the frame after one full walk (section 1.5 "initial state no; laned from the next frame"), a key-level stop
// demotes it until two full walks re-promote it (one from counter 1).
constexpr uint64_t LaneCoverKey(uint64_t targets_id, uint64_t material_id, uint64_t fixed_id) {
  uint64_t h = 0xC0FE12345678ull;
  for (uint64_t w : {targets_id, material_id, fixed_id}) {
    h ^= w + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    h ^= h >> 30;
    h *= 0xBF58476D1CE4E5B9ull;
    h ^= h >> 27;
    h *= 0x94D049BB133111EBull;
    h ^= h >> 31;
  }
  return h;
}

class LaneCover {
 public:
  static constexpr uint32_t kSlots = 4096, kProbe = 8;
  static constexpr uint32_t kFrameMask = 0x0FFFFFFFu;
  enum Result : uint8_t { kUpdated, kInserted, kEvicted, kRefused };

  static constexpr uint32_t Key32(uint64_t key) { return uint32_t(key >> 32); }
  static constexpr uint64_t Pack(uint32_t key32, uint32_t frame, uint32_t counter) {
    return uint64_t(key32) << 32 | uint64_t(frame & kFrameMask) << 4 | (counter & 3u);
  }
  static constexpr uint32_t Counter(uint64_t v) { return uint32_t(v & 3u); }
  static constexpr uint32_t Frame(uint64_t v) { return uint32_t(v >> 4) & kFrameMask; }
  // `ask` minus `stored` in lean frames, mod 2^28 (a stored frame "after" the asking one is a huge distance).
  static constexpr uint32_t Age(uint32_t ask, uint32_t stored) { return (ask - stored) & kFrameMask; }

  // Recorder: one walk's outcome for `key` in lean frame `frame` (delta = LaneCoverDelta).
  Result Publish(uint64_t key, uint32_t frame, int delta) {
    const uint32_t k = Key32(key);
    if (!k) return kRefused;
    const uint32_t home = uint32_t(key) & (kSlots - 1);
    std::atomic<uint64_t>* slot = nullptr;
    uint32_t counter = 1;  // a new key: "seen once" before this walk's delta
    Result result = kInserted;
    for (uint32_t i = 0; i < kProbe; ++i) {
      std::atomic<uint64_t>& s = slots_[(home + i) & (kSlots - 1)];
      const uint64_t v = s.load(std::memory_order_relaxed);
      if (!v) {
        slot = &s;
        break;
      }
      if (uint32_t(v >> 32) == k) {
        slot = &s;
        counter = Counter(v);
        result = kUpdated;
        break;
      }
    }
    if (!slot) {  // the probe window is full: the home slot goes
      slot = &slots_[home];
      result = kEvicted;
    }
    const int c = std::clamp(int(counter) + delta, 0, 3);
    slot->store(Pack(k, frame, uint32_t(c)), std::memory_order_relaxed);
    return result;
  }
  // Worker: does the coverage say "lane it" for `key` asked in lean frame `frame`? horizon 0 = always (section 6:
  // gta4_quest_lane_k 0 lanes every admissible member). kAskAbsent: no walk ever published the key (a head that is
  // never a G-buffer run -- reflection, post-light -- or an evicted key), kAskNo: published, not covered.
  enum Ask : uint8_t { kAskHit, kAskNo, kAskAbsent };
  Ask AskKey(uint64_t key, uint32_t frame, uint32_t horizon) const {
    if (!horizon) return kAskHit;
    const uint32_t k = Key32(key);
    if (!k) return kAskAbsent;
    const uint32_t home = uint32_t(key) & (kSlots - 1);
    for (uint32_t i = 0; i < kProbe; ++i) {
      const uint64_t v = slots_[(home + i) & (kSlots - 1)].load(std::memory_order_relaxed);
      if (!v) return kAskAbsent;
      if (uint32_t(v >> 32) == k) return Counter(v) >= 2 && Age(frame, Frame(v)) <= horizon ? kAskHit : kAskNo;
    }
    return kAskAbsent;
  }
  bool Hit(uint64_t key, uint32_t frame, uint32_t horizon) const { return AskKey(key, frame, horizon) == kAskHit; }
  // The stored word of `key` (0: absent; host test).
  uint64_t Peek(uint64_t key) const {
    const uint32_t k = Key32(key);
    const uint32_t home = uint32_t(key) & (kSlots - 1);
    for (uint32_t i = 0; k && i < kProbe; ++i) {
      const uint64_t v = slots_[(home + i) & (kSlots - 1)].load(std::memory_order_relaxed);
      if (!v) return 0;
      if (uint32_t(v >> 32) == k) return v;
    }
    return 0;
  }
  void Reset() {
    for (auto& s : slots_) s.store(0, std::memory_order_relaxed);
  }

 private:
  std::array<std::atomic<uint64_t>, kSlots> slots_{};
};

// ---- the would-be tail (gates 8 and 9) ----
struct LaneWouldTail {
  bool open = false;
  uint32_t head = 0;  // record index of the head (the expansion before the first member)
  uint32_t n = 0;     // members so far
  uint32_t last_win = 0, last_q = 0;
  void Close() {
    open = false;
    n = 0;
  }
};
struct LaneWouldIn {
  uint8_t fail = kAdmOk;  // the first failure of gates 1-7 (kAdmOk: passed) against the head the record would join
  bool placed = false;    // the real writer placed it (window offset, q)
  bool head = false;      // the real step's p.head: the previous draw becomes slot 0 of the window this one opens
  uint32_t win = 0, q = 0;
  bool cover = true;      // new tail only: the coverage answer (LaneCover::Hit), ignored for an open tail
  uint32_t record = 0;    // its record index (a new tail's head is record - 1)
};
// One record: kAdmOk = a member (a new tail opens at record - 1 when none was open), else why not (the tail closes:
// a non-member record ends it -- section 1.1). Gate 9: a new tail needs the real step's p.head (the previous draw
// becomes slot 0 of the window this record's link opens; q 1 alone is not enough -- the draw after a chunk
// rollover's slot 0 is q 1 too, with no head); an open tail needs q = last + 1 in the same window, or q 0 of a new
// window (a chunk rollover; NdAfLiveWindowContinues).
inline uint8_t LaneWouldStep(LaneWouldTail& t, const LaneWouldIn& in, bool use_cover) {
  uint8_t why = in.fail;
  if (why == kAdmOk) {
    if (t.open) {
      if (!in.placed) why = kAdmLink;
      else if (!((in.win == t.last_win && in.q == t.last_q + 1) || (in.win != t.last_win && in.q == 0)))
        why = kAdmPlace;
    } else if (use_cover && !in.cover) {
      why = kAdmCover;
    } else if (!in.placed) {
      why = kAdmLink;
    } else if (!in.head || in.q != 1 || in.record == 0) {
      why = kAdmPlace;
    }
  }
  if (why != kAdmOk) {
    t.Close();
    return why;
  }
  if (!t.open) {
    t.open = true;
    t.head = in.record - 1;
    t.n = 0;
  }
  ++t.n;
  t.last_win = in.win;
  t.last_q = in.q;
  return kAdmOk;
}

// p.head of NdAfWorkerStep (nd_af_runs_plan.h) from the stamps the real writer leaves (window offset, q) on this
// draw and the previous one (`prev_*`: its own step's stamp; the writer never stamps a head after the fact). A
// placed q 1 is a head unless the previous draw is slot 0 of the same window (a chunk rollover). (A ring-frame
// change opens a head window with the previous draw placed in the old frame's window: another offset, a head.)
constexpr bool LaneStepHead(bool placed, uint32_t win, uint32_t q, bool prev_placed, uint32_t prev_win,
                            uint32_t prev_q) {
  return placed && q == 1 && !(prev_placed && prev_win == win && prev_q == 0);
}

// ---- gate 5: Set*-delta ----
// The late command's snapshot is the head's S_H with the delta written over it (the member's texset stages, the
// material's required streams, the index buffer, the targets); SnapshotPipeline copies the worker's whole Set*
// state. They are equal exactly when the member's snapshot `m` equals the head's `h` outside the delta -- textures
// of the other stages, the other streams, shader handles and objects, the declaration, the DS trace pair -- and the
// delta equals the record (checked by the renderer, the expansion's XCHECK set). `version` and the recorder memos
// are not compared (section 0.2 #9); RT / DS descriptors are the targets intern's on both (equal targets id).
// State: NativePipelineState (or a host mock with the same field names).
template <class State>
bool LaneSetDeltaSame(const State& m, const State& h, uint64_t delta_textures, uint64_t delta_streams) {
  for (size_t s = 0; s < m.textures.size(); ++s)
    if (!((delta_textures >> s) & 1u) && m.textures[s] != h.textures[s]) return false;
  for (size_t k = 0; k < m.vertex_streams.size(); ++k) {
    if ((delta_streams >> k) & 1u) continue;
    const auto& a = m.vertex_streams[k];
    const auto& b = h.vertex_streams[k];
    if (a.buffer != b.buffer || a.offset != b.offset || a.stride != b.stride || a.stride_words != b.stride_words)
      return false;
  }
  return m.vertex_shader == h.vertex_shader && m.pixel_shader == h.pixel_shader &&
         m.vertex_shader_resource == h.vertex_shader_resource && m.pixel_shader_resource == h.pixel_shader_resource &&
         m.vertex_declaration == h.vertex_declaration &&
         m.vertex_declaration_resource == h.vertex_declaration_resource &&
         m.depth_stencil_trace_wrapper == h.depth_stencil_trace_wrapper &&
         m.depth_stencil_trace_caller == h.depth_stencil_trace_caller;
}

// ---- LaneMem (section 1.1): M2's member record, <= 64 bytes ----
enum : uint16_t {
  kMemConsts = 1u << 0,      // both banks present at their full size
  kMemDrawOk = 1u << 1,      // an uncapped uint16 triangle list without restart inside its index buffer
  kMemStream1 = 1u << 2,     // exactly one required vertex stream
  kMemVcIndep = 1u << 3,     // the vertex-cache-order predicate (NdAfVcOrderIndependent)
  kMemVcCvar = 1u << 4,      // gta4_native_vertex_cache_order at the build
  kMemStencilRep = 1u << 5,  // stencil off or representable (SelectNativeStencilMaskRef)
  kMemFit = 1u << 6,         // every narrowed value fits (NdRec1Fits)
  kMemIsoW = 1u << 7,        // an isolating flag (never on an admitted member: IsoW gate)
  kMemMasksFollow = 1u << 8, // the record's NdCmd masks follow the chain (lean nd_masks)
};
struct LaneMem {
  uint32_t win = 0;
  uint16_t q = 0;
  uint16_t bits = 0;
  uint8_t stream = 0;
  uint8_t stencil[6] = {};
  uint8_t pad = 0;
  uint32_t used_texture_mask = 0;
  uint32_t stride = 0;
  uint32_t vb_offset = 0;
  uint32_t start = 0, count = 0;
  int32_t base_vertex = 0;
  uint32_t sh_off = 0;  // the compact shared-key span of its stream (NdAfShSpan: the Fit inputs)
  const void* streams = nullptr;  // QuestLeanStreamSet
  const void* texset = nullptr;   // QuestLeanTextureSet
};
static_assert(sizeof(LaneMem) <= 64 && std::is_trivially_copyable_v<LaneMem>, "LaneMem is at most 64 bytes");

// ---- one assembly frame's would-be tails (worker -> recorder) ----
enum : uint8_t { kRecNone = 0, kRecHead = 1, kRecMember = 2 };
// Recorder outcome bits of a member.
enum : uint8_t {
  kOutServed = 1u << 0,   // NdAfHeadSkip skipped it (today's head walk served it)
  kOutPftIn = 1u << 1,    // P4a in-frame hit
  kOutPftXf = 1u << 2,    // P4a cross-frame hit
  kOutPftMiss = 1u << 3,  // P4a fallback (M2 would materialize the member)
  kOutPftGate = 1u << 4,  // the keyed bind never ran for it (bind gate, D5 reader, P4a mode != 2)
  kOutOwnProof = 1u << 5, // its OWN tail's head walk proved it at its title-order place (LaneM20MarkWalk)
};
// Head flags (recorder).
enum : uint8_t {
  kTailHook = 1u << 0,     // reached NdAfLiveDraw with no run open (the live hook of a head)
  kTailOpen = 1u << 1,     // a run opened at it (NdAfLiveAccept passed): NdAfHeadIssue was asked
  kTailGated = 1u << 2,    // NdAfHeadIssue's gate refused it
  kTailWalked = 1u << 3,   // its head walk ran
  kTailProven0 = 1u << 4,  // ... and proved nothing (today: the earlier path; M2: the whole tail late)
};
struct LaneM20Slot {
  uint32_t tail = 0;  // 1-based index into LaneM20Frame::tails (0: none)
  uint8_t tag = kRecNone;
  uint8_t out = 0;
  uint8_t cause = kLateNone;  // the walk's verdict for this member (kLateNone: not walked)
  uint8_t pad = 0;
};
struct LaneM20Tail {
  uint32_t head = 0;  // record index of the head
  uint32_t n = 0;     // members: records head + 1 .. head + n
  uint8_t flags = 0;
  uint8_t pad[3] = {};
};
struct LaneM20Frame {
  bool on = false;          // latched with the assembly (gta4_quest_lane bit 1, pipelined)
  bool frameoff = false;    // recorder: a record-time frame-off frame
  uint32_t lean_frame = 0;  // the lean frame of its records (0: none yet)
  uint64_t foreign = 0;     // members of another lean frame in the same assembly (not tagged)
  std::vector<LaneM20Slot> recs;  // by record index
  std::vector<LaneM20Tail> tails;

  void Clear() {
    frameoff = false;
    lean_frame = 0;
    foreign = 0;
    recs.clear();
    tails.clear();
  }
  // Worker: a new tail at head record `head` of lean frame `frame` (false: another lean frame -- not tagged).
  bool OpenTail(uint32_t frame, uint32_t head) {
    if (!lean_frame) lean_frame = frame;
    if (frame != lean_frame) {
      ++foreign;
      return false;
    }
    if (recs.size() <= head) recs.resize(size_t(head) + 1);
    tails.push_back(LaneM20Tail{head, 0, 0, {}});
    recs[head].tail = uint32_t(tails.size());
    recs[head].tag = kRecHead;
    return true;
  }
  // Worker: the next member of the last tail (record = head + n + 1).
  bool AddMember(uint32_t frame, uint32_t record) {
    if (frame != lean_frame || tails.empty()) {
      ++foreign;
      return false;
    }
    LaneM20Tail& t = tails.back();
    if (record != t.head + t.n + 1) return false;  // (never: members are consecutive records)
    if (recs.size() <= record) recs.resize(size_t(record) + 1);
    recs[record].tail = uint32_t(tails.size());
    recs[record].tag = kRecMember;
    ++t.n;
    return true;
  }
  // Recorder: the slot of a command's quest_lean_record (frame << 32 | record + 1), or null.
  LaneM20Slot* At(uint64_t quest_lean_record) {
    const uint32_t r1 = uint32_t(quest_lean_record);
    if (!r1 || uint32_t(quest_lean_record >> 32) != lean_frame || r1 - 1 >= recs.size()) return nullptr;
    LaneM20Slot& s = recs[r1 - 1];
    return s.tag ? &s : nullptr;
  }
  LaneM20Tail* TailOf(const LaneM20Slot& s) { return s.tail && s.tail <= tails.size() ? &tails[s.tail - 1] : nullptr; }
};

// SwapAssemblyFrame (worker, recorder idle): the would-be tails follow their frame (quest_p5::SwapRecs semantics):
// a new, empty assembly is cleared and latched; the recorder_sync swap pair keeps the partly assembled frame's.
inline void LaneM20SwapFrames(LaneM20Frame& assembly, LaneM20Frame& frame, bool assembly_empty, bool latch) {
  std::swap(assembly, frame);
  if (assembly_empty) {
    assembly.Clear();
    assembly.on = latch;
  }
}

// Recorder, a head walk of the tail at `tail` (head at frame index `head_index`; `proven` members proven, their frame
// indices `indices`, the walk's stop `why`): the members it proved at their title-order places get kOutOwnProof (the
// loop-top skip then marks them served); the first one it did not prove and every later one get
// LaneLateOfHeadWhy(why) -- marker when the walk proved a command at that place that is not the member. Returns
// true when the walk stopped inside the tail (a member left unproven: LaneCoverDeltaOfWalk).
inline bool LaneM20MarkWalk(LaneM20Frame& f, LaneM20Tail& t, size_t head_index, const size_t* indices,
                            uint32_t proven, uint8_t why) {
  t.flags |= kTailWalked;
  if (!proven) t.flags |= kTailProven0;
  uint32_t k = 0;
  while (k < t.n && k < proven && indices[k] == head_index + 1 + k) ++k;
  for (uint32_t m = 0; m < k; ++m) {
    const size_t r = size_t(t.head) + 1 + m;
    if (r < f.recs.size()) f.recs[r].out |= kOutOwnProof;
  }
  const uint8_t cause = k < proven ? kLateMarker : LaneLateOfHeadWhy(why);
  for (uint32_t m = k; m < t.n; ++m) {
    const size_t r = size_t(t.head) + 1 + m;
    if (r < f.recs.size()) f.recs[r].cause = cause;
  }
  return k < t.n;
}

// ---- the recorder's per-frame tally ----
enum LaneT20 : uint32_t {
  kT20Frames,         // frames tallied (on)
  kT20FrameOff,       // ... frame-off frames
  kT20Tails,
  kT20Would,          // members tagged
  kT20Served,         // served at its own head (today's skip after its own tail's walk proved it; no P4a miss)
  kT20Late,           // late (every cause)
  kT20LateServed,     // ... of which today's walk served (the +10-13 us kind)
  kT20ServedOther,    // members today's skip served without their own tail's walk proving them (whatever the cause)
  kT20LateCause0,     // + kLateCount causes
  kT20BindIn = kT20LateCause0 + kLateCount,
  kT20BindXf,
  kT20BindMiss,
  kT20BindGate,
  kT20BindNone,       // never reached the PFT walk's keyed bind
  kT20ExitHook,       // head never reached the live hook unopened
  kT20ExitNoOpen,     // ... reached it, no run opened (no prediction / old path / accept cut / shadow-refl gate)
  kT20ExitGated,      // ... NdAfHeadIssue's gate
  kT20Proven0,        // walked, nothing proven
  kT20Foreign,
  kT20Count
};
struct LaneM20Tally {
  std::array<uint64_t, kT20Count> v{};
};
inline void LaneM20TallyFrame(const LaneM20Frame& f, LaneM20Tally& t) {
  auto& v = t.v;
  ++v[kT20Frames];
  if (f.frameoff) ++v[kT20FrameOff];
  v[kT20Foreign] += f.foreign;
  for (const LaneM20Tail& tail : f.tails) {
    ++v[kT20Tails];
    if (!(tail.flags & kTailHook)) ++v[kT20ExitHook];
    else if (!(tail.flags & kTailOpen)) ++v[kT20ExitNoOpen];
    else if (tail.flags & kTailGated) ++v[kT20ExitGated];
    else if (tail.flags & kTailProven0) ++v[kT20Proven0];
    for (uint32_t m = 0; m < tail.n; ++m) {
      const size_t r = size_t(tail.head) + 1 + m;
      if (r >= f.recs.size() || f.recs[r].tag != kRecMember) continue;  // (never)
      const LaneM20Slot& s = f.recs[r];
      ++v[kT20Would];
      if (s.out & kOutPftIn) ++v[kT20BindIn];
      else if (s.out & kOutPftXf) ++v[kT20BindXf];
      else if (s.out & kOutPftMiss) ++v[kT20BindMiss];
      else if (s.out & kOutPftGate) ++v[kT20BindGate];
      else ++v[kT20BindNone];
      // Served = today's skip AND its own tail's walk proved it at its place (M2 serves a tail only at its own
      // head, section 1.3). Today's skip without that: another head's walk served it (other_head, or the own walk's
      // stop cause when the own walk ran).
      const bool served_today = (s.out & kOutServed) != 0;
      const bool own = (s.out & kOutOwnProof) != 0;
      if (served_today && !own) ++v[kT20ServedOther];
      uint8_t cause;
      if (f.frameoff) cause = kLateFrameOff;
      else if (s.out & (kOutPftMiss | kOutPftGate)) cause = kLatePft;
      else if (served_today && own) cause = kLateNone;
      else if (s.cause != kLateNone) cause = s.cause;
      else cause = served_today ? uint8_t(kLateOtherHead) : uint8_t(kLateUnreached);
      if (cause == kLateNone) {
        ++v[kT20Served];
        continue;
      }
      ++v[kT20Late];
      if (served_today) ++v[kT20LateServed];
      ++v[kT20LateCause0 + (cause < kLateCount ? cause : uint8_t(kLateUnreached))];
    }
  }
}

}  // namespace quest_lane
