// The std-only part of the record-keyed A-full window writer in the shadow (gta4_quest_lane bit 8) -- the shadow
// cursor state, its placement decision from a COPY of the real writer's cursor, and the window bytes the decision
// implies, built from the record's own constant ring copies and hashed. Host test:
// quest/lane/tests/lane_writer_tests.cpp.
//
// Needs the A-full window types: it includes ../deferred/nd_af_lite.h (which includes nd_af_runs_plan.h). In the
// renderer it is included by lane_writer.inc inside rex::graphics::gta4_native, after nd_af_runs.inc included both
// there (their #pragma once makes these lines no-ops; the std headers are already included by graphics_system.cpp).
//
// WHAT THE REAL WRITER DOES (nd_af_runs.inc NdAfWorkerWrite, per draw the worker sees, in command order):
//   link = the draw continues the previous one (NdRunLinkFail kNdKeyAfullX with items 6-8 neutralised; both cur_ok);
//   p = NdAfWorkerStep(cursor, serial, link, cur_ok ? regs: 0);
//   placed: prefix (open_window) from (head ? previous: current) VS bank; record 0 from the previous draw's banks
//   (head: the head is known one record late); record q from the current banks; header {nwin - 1}.
// THE SHADOW (this header + lane_writer.inc): the record-made inputs -- link (facts from the record's interns, the
// previous record's record-made facts), regs / L (the material's shaders) and the banks (its ring offsets) -- stepped
// on a COPY of the real cursor taken before the real step (the real one stays the only cursor: old-path draws move it
// too). So head / offset / start / q / nwin follow from (real cursor, record-made link, record-made regs); what the
// comparison proves independently is the link, the regs and the window bytes' assembly. After the real step both
// decisions and the sampled bytes hashes are compared (bad[link|head|off|q|bytes]).
// The bytes: the real writer's lean banks are versions whose host bytes are the same ring copies the shadow reads
// (lean.vertex_constants / pixel_constants), so bad[bytes] checks list / limit / assembly and the head's
// previous-bank choice, not the source bytes themselves -- which is what M2's writer reuses.
#pragma once

#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "../deferred/nd_af_lite.h"
#include "lane_types.h"

// The shadow's own state between lean records (the plan's "copy of the NdAfWorkerWrite cursor state": prev,
// prev_vs, prev_ps, prev_list): the previous record's banks / list / ok as the RECORD gives them (the real writer's
// copy is not read), valid only when the real writer saw no other draw in between (its `seen` counter after our last
// record) in the same ring frame. (The window cursor itself is copied from the real writer before each step; the
// expansion's NdCmd-mask chain is mirrored by lane_facts.inc.)
struct LaneWindowShadow {
  bool prev_ok = false;
  uint32_t prev_serial = 0;
  uint64_t prev_seen = ~0ull;  // the real writer's seen counter right after our previous record
  // The real writer's early-return counter (Gta4NativeGraphicsSystem::lane_w_resets_: gta4_quest_nd_runs off / the
  // worker ring invalid / no window ring) right after our previous record. Those returns clear the real prev_ok
  // without moving `seen`: a draw in between that hit one breaks the shadow's previous record too.
  uint64_t prev_resets = ~0ull;
  uint64_t prev_list_key = 0;
  const std::vector<NdAfSlotSrc>* prev_list = nullptr;
  NdAfBankSrc prev_vs, prev_ps;
  void Reset() {
    prev_ok = false;
    prev_list = nullptr;
    prev_list_key = 0;
    prev_vs = {};
    prev_ps = {};
    prev_seen = ~0ull;
    prev_resets = ~0ull;
  }
};

// Does the shadow's previous record stand for the real writer's previous draw at this record? Only when the real
// writer saw no other draw since (`seen` unchanged), took no early return since (`resets` unchanged) and the ring
// frame is the same (the real writer clears prev_ok at a serial change).
inline bool LanePrevValid(const LaneWindowShadow& s, uint64_t real_seen_before, uint64_t real_resets_before,
                          uint32_t serial) {
  return s.prev_ok && s.prev_seen == real_seen_before && s.prev_resets == real_resets_before &&
         s.prev_serial == serial;
}

// The record-made link (nd_af_runs.inc NdAfWorkerWrite's rule): both draws A-full X with a list and banks, the same
// L (the real writer compares the list pointer of its node map, keyed as `list_key`), and the run key continues --
// NdRunLinkFail(kNdKeyAfullX) with items 6-8 neutralised (the recorder's). `link_fail(a, b)` is
// NdRunLinkFail(a, b, kNdKeyAfullX) in the renderer (0 = kNdLinkOk) and a verbatim mock in the host test.
template <class Facts, class LinkFail>
bool LaneRecordLink(const Facts& prev, const Facts& cur, bool prev_valid, bool cur_ok, uint64_t prev_list_key,
                    uint64_t list_key, LinkFail&& link_fail) {
  if (!cur_ok || !prev_valid || prev_list_key != list_key) return false;
  Facts a = prev, b = cur;
  a.isolated = b.isolated = false;
  a.page = b.page = 0;
  a.shared_rest = b.shared_rest = 1;
  return link_fail(a, b) == 0;
}

// One decision (shadow or real) for one draw.
struct LaneWriterDecision {
  bool link = false, placed = false, head = false, open_window = false;
  uint64_t start = 0;
  uint32_t q = 0, nwin = 0;
  uint32_t offset = UINT32_MAX;  // ring offset of the window (segment base + start), UINT32_MAX unplaced
  uint64_t bytes = 0;            // window bytes hash (0: not computed)
};

// The mismatch bits of a comparison (GTA4LANE bad[link,head,off,q,bytes]).
enum : uint32_t { kLaneWBadLink = 1, kLaneWBadHead = 2, kLaneWBadOff = 4, kLaneWBadQ = 8, kLaneWBadBytes = 16 };
inline uint32_t LaneCompareDecisions(const LaneWriterDecision& shadow, const LaneWriterDecision& real,
                                     bool with_bytes) {
  uint32_t bad = 0;
  if (shadow.link != real.link) bad |= kLaneWBadLink;
  if (shadow.head != real.head || shadow.open_window != real.open_window) bad |= kLaneWBadHead;
  if (shadow.placed != real.placed || shadow.offset != real.offset || shadow.start != real.start) bad |= kLaneWBadOff;
  if (shadow.q != real.q || shadow.nwin != real.nwin) bad |= kLaneWBadQ;
  if (with_bytes && shadow.bytes != real.bytes) bad |= kLaneWBadBytes;
  return bad;
}

// The shadow placement: NdAfWorkerStep on a copy of the cursor as it was before the real step.
inline NdAfWorkerPlace LaneShadowPlace(const NdAfWorkerWindow& real_before, uint32_t serial, bool link,
                                       uint32_t regs) {
  NdAfWorkerWindow copy = real_before;
  return NdAfWorkerStep(copy, serial, link, regs);
}

// ---- the record-made decision, factored out of LaneWriterCompare so the
// native G path (quest/ndp/ndp.inc) runs the SAME decision on the real writer's own cursor and list map ----
// The (VS, PS) list map of a writer (nd_af_runs.inc NdAfWorkerState::lists / lane_writer.inc LaneWriterState::lists):
// node-based, lists never erased, so a key's list pointer never moves.
using LaneListMap = std::unordered_map<uint64_t, std::vector<NdAfSlotSrc>>;
// The record-made link as the real writer decides it (NdAfWorkerWrite: `w.prev_list == list`, the POINTER of its node
// map): LaneRecordLink's rule with the list identity instead of its key. With one node map the two are the same
// predicate wherever the previous record counts (prev_valid implies its list was non-null; equal keys <=> equal nodes):
// host-proven in lane_writer_tests 6.
template <class Facts, class List, class LinkFail>
bool LaneRecordLinkList(const Facts& prev, const Facts& cur, bool prev_valid, bool cur_ok, const List* prev_list,
                        const List* list, LinkFail&& link_fail) {
  if (!cur_ok || !prev_valid || prev_list != list) return false;
  Facts a = prev, b = cur;
  a.isolated = b.isolated = false;
  a.page = b.page = 0;
  a.shared_rest = b.shared_rest = 1;
  return link_fail(a, b) == 0;
}
// The list of a record from a writer's map, as nd_af_runs.inc NdAfWorkerWrite looks it up: the writer's last-lookup
// memo (lean bit 128 lite: `memo` / `memo_key`, read only here) when its key matches, else the node map (a new key's
// list is built by `make()`, NdAfRecordList); null when its size is not the facts' register count (the writer's nolist).
template <class Make>
const std::vector<NdAfSlotSrc>* LaneListOf(LaneListMap& lists, uint64_t key, const std::vector<NdAfSlotSrc>* memo,
                                           uint64_t memo_key, uint32_t regs, Make&& make) {
  const std::vector<NdAfSlotSrc>* list = nullptr;
  if (memo && memo_key == key) {
    list = memo;
  } else {
    auto [it, inserted] = lists.try_emplace(key);
    if (inserted) it->second = make();
    list = &it->second;
  }
  return list->size() == regs ? list : nullptr;
}
// What the writer's step would decide for one record, from record-made inputs (filled by the renderer: facts, banks,
// list), on a CONST cursor (LaneShadowPlace steps a copy): nothing of the writer's decision state moves.
template <class Facts>
struct LaneRecDecision {
  Facts facts{};
  NdAfBankSrc vsb, psb;
  const std::vector<NdAfSlotSrc>* list = nullptr;
  uint64_t list_key = 0;
  bool cur_ok = false, link = false;
  NdAfWorkerPlace p{};
};
// The link and the placement of `d` (its facts / banks / list filled): cur_ok as the writer's (a list, a VS bank, a PS
// bank when the draw has a PS), the link against the previous draw (`prev`, valid only when the writer's previous draw
// is that record in this ring frame), the step on a copy of `cursor`.
template <class Facts, class LinkFail>
void LaneDecide(LaneRecDecision<Facts>& d, bool has_ps, const NdAfWorkerWindow& cursor, uint32_t serial,
                const Facts& prev, bool prev_valid, const std::vector<NdAfSlotSrc>* prev_list, LinkFail&& link_fail) {
  d.cur_ok = d.list && d.vsb && (d.psb || !has_ps);
  d.link = LaneRecordLinkList(prev, d.facts, prev_valid, d.cur_ok, prev_list, d.list, link_fail);
  d.p = LaneShadowPlace(cursor, serial, d.link, d.cur_ok ? d.facts.regs : 0);
}

inline LaneWriterDecision LaneDecisionOf(const NdAfWorkerPlace& p, bool link, uint64_t segment_base) {
  LaneWriterDecision d;
  d.link = link;
  d.placed = p.placed;
  d.head = p.head;
  d.open_window = p.open_window;
  if (p.placed) {
    d.start = p.start;
    d.q = p.q;
    d.nwin = p.nwin;
    d.offset = uint32_t(segment_base + p.start);
  }
  return d;
}

// Record bytes exactly as nd_af_lite.h NdAfWriteRecordFrom assembles them (VS slots from `vs` limited to 192 bytes,
// PS slots from `ps` limited to `ps_limit`, shared slots zero), into `out` (list.size() * 16 bytes, <= 256 regs).
inline void LaneRecordBytes(uint8_t* out, const std::vector<NdAfSlotSrc>& list, const NdAfBankSrc& vs,
                            const NdAfBankSrc& ps, uint32_t ps_limit) {
  const uint32_t regs = uint32_t(list.size());
  for (uint32_t i = 0; i < regs && i < 256; ++i) {
    uint8_t* reg = out + i * 16;
    const NdAfSlotSrc s = list[i];
    if (s.bank == 0) NdAfRegFrom(vs, 192, s.reg, reg);
    else if (s.bank == 1) NdAfRegFrom(ps, ps_limit, s.reg, reg);
    else std::memset(reg, 0, 16);
  }
}

// The hash of the regions a placement writes, in a fixed order: prefix (open_window, kNdAfWinPrefix bytes), header
// (16 bytes), record 0 (head), record q. `Region(offset, bytes)` hands each region's bytes to the hash.
template <typename Region>
uint64_t LaneWindowRegions(bool open_window, bool head, uint32_t q, uint32_t regs, Region&& region) {
  uint64_t h = 0;
  if (open_window) h = region(h, uint64_t(0), uint32_t(kNdAfWinPrefix));
  h = region(h, uint64_t(kNdAfWinHeader), 16u);
  if (head) h = region(h, uint64_t(kNdAfWinRecords), regs * 16);
  h = region(h, uint64_t(kNdAfWinRecords) + uint64_t(q) * regs * 16, regs * 16);
  return h;
}

// What the shadow expects the window to hold after the writer's step `p` (placed): built from the banks.
inline uint64_t LaneExpectedBytes(const NdAfWorkerPlace& p, const std::vector<NdAfSlotSrc>& list,
                                  const NdAfBankSrc& prev_vs, const NdAfBankSrc& prev_ps, const NdAfBankSrc& vs,
                                  const NdAfBankSrc& ps, uint32_t vs_limit, uint32_t ps_limit) {
  const uint32_t regs = uint32_t(list.size());
  if (!p.placed || !regs || regs > 256) return 0;
  uint8_t prefix[kNdAfWinPrefix];
  if (p.open_window) NdAfWritePrefixFrom(prefix, p.head ? prev_vs : vs, vs_limit);
  uint8_t header[16];
  {
    const uint32_t words[4] = {p.nwin ? p.nwin - 1 : 0, 0, 0, 0};
    std::memcpy(header, words, 16);
  }
  uint8_t head_record[256 * 16];
  if (p.head) LaneRecordBytes(head_record, list, prev_vs, prev_ps, ps_limit);
  uint8_t record[256 * 16];
  LaneRecordBytes(record, list, vs, ps, ps_limit);
  // LaneWindowRegions' order: prefix (open), header, record 0 (head), record q.
  uint64_t h = 0;
  if (p.open_window) h = quest_lane::LaneBytesHash(h, prefix, kNdAfWinPrefix);
  h = quest_lane::LaneBytesHash(h, header, 16);
  if (p.head) h = quest_lane::LaneBytesHash(h, head_record, regs * 16);
  return quest_lane::LaneBytesHash(h, record, regs * 16);
}

// The same regions read from a written window (`window` = its first byte). The window ring is uncached host memory
// on the Quest (nd_af_window.inc prefer_cached false): each region is copied out with one memcpy (wide loads) and
// hashed from the stack copy, never read byte by byte.
inline uint64_t LaneWindowBytes(const uint8_t* window, bool open_window, bool head, uint32_t q, uint32_t regs) {
  if (!window || !regs || regs > 256) return 0;
  static_assert(kNdAfWinPrefix <= 256 * 16, "one stack buffer holds the prefix and a record");
  return LaneWindowRegions(open_window, head, q, regs, [&](uint64_t h, uint64_t offset, uint32_t bytes) {
    uint8_t copy[256 * 16];
    std::memcpy(copy, window + offset, bytes);
    return quest_lane::LaneBytesHash(h, copy, bytes);
  });
}
