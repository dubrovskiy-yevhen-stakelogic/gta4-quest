// gta4_quest_lane bit 8: the record-keyed A-full window writer IN THE SHADOW -- compare only, it writes nothing.
// Included by graphics_system.cpp inside rex::graphics::gta4_native after lane_facts.inc; its std-only part is
// lane_writer_plan.h (host test quest/lane/tests/lane_writer_tests.cpp).
//
// Per lean record (RenderWorkerMain): LaneWorkerExpanded -> LaneWriterPre copies the real writer's cursor state
// (nd_af_runs.inc NdAfWorkerState: the window cursor, `seen`, and lane_w_resets_ = its early returns);
// NdAfWorkerWriteLean runs the real writer, which reports its decision through LaneWorkerRealPlace (under its ring
// lock: on check frames 1 of kLaneBytesEvery placements has the window bytes it wrote copied out and hashed there);
// LaneWorkerWritten -> LaneWriterCompare repeats nd_af_runs.inc NdAfWorkerWrite's decision with record-made inputs:
//   facts   from the record's interns (LaneDrawFactsBase + NdFactsShaders + NdFactsFamily of the material's shader
//           objects, target / core / ref from LaneCoreFactsOf, the NdCmd masks of the slot's nd_masks through the
//           lane's own mirror of the expansion's chain) -- never the command;
//   banks   from the record's ring offsets (lean.vertex_constants / pixel_constants, the bytes the shaders upload);
//   L       from the material's shaders (NdAfRecordList, keyed as the real writer keys it);
//   link    LaneRecordLink: NdRunLinkFail(kNdKeyAfullX) against the previous lean record's record-made facts, items
//           6-8 neutralised as the real writer does; the previous record counts only when the real writer saw no
//           other draw and took no early return in between (its `seen` counter, lane_w_resets_) in the same ring
//           frame (LanePrevValid);
//   place   NdAfWorkerStep on a COPY of the real cursor (p.head = the previous record is slot 0: one record late) --
//           so head / offset / q follow from (real cursor, record-made link, record-made regs);
//   bytes   (sampled check-frame placements) the hash of the prefix / header / record 0 / record q the placement
//           implies, built from the banks (lane_writer_plan.h LaneExpectedBytes). The real writer's lean banks read
//           the same ring copies: this checks list / limit / assembly and the head's bank choice, not the source
//           bytes.
// Then compared with the real decision: bad[link|head|off|q|bytes] ("w_cmp/bad", "w_chk"); the record-made facts are
// also compared with NdFactsOf(expansion) on check frames ("rfx_chk/bad", NdFactsSame with texset / isolated / page
// neutralised: the worker never has them). Negative controls (gta4_quest_lane_nc 1, check frames): the comparator
// control flips one field of a copy of the shadow decision (rotating link / head / offset / q / bytes; "ncc"); the
// input control reruns the shadow from one perturbed input -- the record's VS bank shifted by one register (the
// bytes; a sampled placement) or stride 0 + 4 in its core facts (the link; a linked record) -- and requires bad
// ("nci"; an unchanged result is "vac"). A record the real writer did not reach (gta4_quest_nd_runs 0, the ring
// invalid, no window ring) is not compared ("w_skip") and resets the shadow's previous record.

#include "lane/lane_writer_plan.h"

namespace {
struct LaneWriterState {
  LaneWindowShadow shadow;
  NdDrawFacts prev{};  // the previous record's record-made facts (link item inputs)
  std::unordered_map<uint64_t, std::vector<NdAfSlotSrc>> lists;  // (VS, PS) hashes -> L (never erased)
  // The real writer before / at this record.
  bool pre_valid = false;
  NdAfWorkerWindow pre_win;
  uint64_t pre_seen = 0;
  uint64_t pre_resets = 0;
  bool real_seen = false;
  bool real_bytes = false;  // the real side hashed its window bytes for this record (a sampled placement)
  LaneWriterDecision real;
  uint32_t nc_rot = 0, nci_rot = 0;
  uint32_t bytes_tick = 0;  // check-frame placements seen (1 of kLaneBytesEvery is sampled)
  // After a reset the shadow has no previous record while the real writer may have one: the next record re-seeds
  // the shadow's previous record without being compared (counted in w_skip).
  bool resync = true;
};
LaneWriterState g_lane_ws;  // render worker only

// NdRunLinkFail(kNdKeyAfullX) for LaneRecordLink (0 = kNdLinkOk).
uint32_t LaneLinkFailAfx(const NdDrawFacts& a, const NdDrawFacts& b) {
  static_assert(kNdLinkOk == 0);
  return NdRunLinkFail(a, b, kNdKeyAfullX);
}
}  // namespace

// ---- the record-made decision, factored out of
// LaneWriterCompare (which runs it on its shadow: its own list map, its previous record, a copy of the real cursor --
// behaviour unchanged) so the native G path (quest/ndp/ndp.inc) runs it on the REAL writer (nd_af_runs.inc
// NdAfWorkerState: its list map and lite memo, its previous draw, its cursor). Nothing of the decision state moves: the
// cursor is stepped on a copy (LaneShadowPlace); the only write is a new (VS, PS) list into the given node map, which
// is harmless (never erased, the writer would insert the same list for the same key). ----
// Inputs and the result (`out`): the record (a LaneCur: lane_facts.inc LaneWorkerExpanded / LaneRecordFill), the list
// map with the writer's last-lookup memo (null: none), the cursor, the ring serial, the previous draw's facts / list and
// whether it counts (the writer's prev_ok in this ring frame; the shadow's LanePrevValid).
namespace {
struct LaneRecIn {
  const LaneCur* cur = nullptr;
  LaneListMap* lists = nullptr;
  const std::vector<NdAfSlotSrc>* memo = nullptr;
  uint64_t memo_key = 0;
  const NdAfWorkerWindow* cursor = nullptr;
  uint32_t serial = 0;
  const NdDrawFacts* prev = nullptr;
  bool prev_valid = false;
  const std::vector<NdAfSlotSrc>* prev_list = nullptr;
  LaneRecDecision<NdDrawFacts> out;
  // RC-0: look the list up without inserting (memo, then the node map); a key the map does not hold leaves out.list
  // null and sets list_absent (peek unknown)
  bool find_only = false;
  bool list_absent = false;
};
}  // namespace

void Gta4NativeGraphicsSystem::LaneRecordDecision(void* in_out) const {
  LaneRecIn& in = *static_cast<LaneRecIn*>(in_out);
  const LaneCur& cur = *in.cur;
  LaneRecDecision<NdDrawFacts>& d = in.out;
  d = LaneRecDecision<NdDrawFacts>{};
  const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(cur.lean);
  const NativeShader* vs = static_cast<const NativeShader*>(cur.mat.vs);
  const NativeShader* ps = static_cast<const NativeShader*>(cur.mat.ps);
  // Facts from the record.
  NdDrawFacts& fr = d.facts;
  fr = LaneDrawFactsBase(lean);
  NdFactsShaders(fr, vs, ps);
  fr.target = cur.core.target;
  fr.core = cur.core.core;
  fr.ref = cur.ref;
  fr.mask_flags = cur.rec_mask_flags;
  if ((fr.mask_flags & kNdMaskValid) && cur.masks) {
    const QuestLeanNdMasks& m = *static_cast<const QuestLeanNdMasks*>(cur.masks);
    fr.vs_changed = m.vs_changed;
    fr.ps_changed = m.ps_changed;
    fr.vs_dirty = m.vs_dirty;
    fr.ps_dirty = m.ps_dirty;
  }
  NdFactsFamily(fr, vs, ps);
  // Banks from the record's ring copies (NdAfBankOf of the expansion's lazy versions: their host bytes are these).
  const uint8_t* const ring = worker_constant_ring_.mapping;
  const bool partial = REXCVAR_GET(gta4_native_partial_constant_upload);
  const auto bank = [ring](uint32_t offset, uint32_t have, uint32_t want) {
    NdAfBankSrc b;
    if (ring && want && have >= want) {
      b.host = ring + offset;
      b.bytes = want;
    }
    return b;
  };
  if ((fr.family & 4u) && vs) {
    d.vsb = bank(lean.vertex_constants, lean.vertex_constant_bytes,
                 partial ? NativeConstantUploadPrefix(vs, kVertexConstantsSize) : uint32_t(kVertexConstantsSize));
    if (ps)
      d.psb = bank(lean.pixel_constants, lean.pixel_constant_bytes,
                   partial ? NativeConstantUploadPrefix(ps, kPixelConstantsSize) : uint32_t(kPixelConstantsSize));
    d.list_key = NdMix(NdMix(0xAF5, vs->hash), ps ? ps->hash : 0);
    if (in.find_only) [[unlikely]]
      d.list = quest_ndp::RcListFind(*in.lists, d.list_key, in.memo, in.memo_key, fr.regs, in.list_absent);
    else
    d.list = LaneListOf(*in.lists, d.list_key, in.memo, in.memo_key, fr.regs, [&]() {
      const uint64_t shared = (vs->nd_shared_regs[0] | (ps ? ps->nd_shared_regs[0] : 0)) & kNdLshMask;
      return NdAfRecordList(ps ? ps->nd_read_regs : std::array<uint64_t, 4>{}, fr.v_ps, shared);
    });
  }
  LaneDecide(d, ps != nullptr, *in.cursor, in.serial, *in.prev, in.prev_valid, in.prev_list, LaneLinkFailAfx);
}

// LaneWorkerExpanded (bit 8): the real writer's cursor before its step for this record.
void Gta4NativeGraphicsSystem::LaneWriterPre() {
  LaneWriterState& s = g_lane_ws;
  s.real_seen = false;
  s.real_bytes = false;
  s.real = LaneWriterDecision{};
  s.pre_valid = nd_af_worker_ != nullptr;
  if (s.pre_valid) {
    s.pre_win = nd_af_worker_->win;
    s.pre_seen = nd_af_worker_->seen.load(std::memory_order_relaxed);
  }
  s.pre_resets = lane_w_resets_;
  lane_w_real_on_ = true;
}

// NdAfWorkerWrite (bit 8, lane_w_real_on_): the real decision for this draw; on sampled check-frame placements the
// bytes it wrote (`window` = the window's first byte, read under worker_ring_mutex_ -- the caller holds it). The
// window ring is uncached: LaneWindowBytes copies each region out with one memcpy, and only when the shadow will
// compare it (not resyncing) and 1 of kLaneBytesEvery placements.
void Gta4NativeGraphicsSystem::LaneWorkerRealPlace(bool link, bool placed, bool head, bool open_window, uint64_t start,
                                                   uint32_t q, uint32_t nwin, uint32_t offset, const uint8_t* window,
                                                   uint32_t regs) {
  LaneWriterState& s = g_lane_ws;
  s.real_seen = true;
  LaneWriterDecision& d = s.real;
  d.link = link;
  d.placed = placed;
  d.head = head;
  d.open_window = open_window;
  d.start = placed ? start : 0;
  d.q = placed ? q : 0;
  d.nwin = placed ? nwin : 0;
  d.offset = placed ? offset : UINT32_MAX;
  d.bytes = 0;
  if (placed && g_lane_w_check && !s.resync && (s.bytes_tick++ % kLaneBytesEvery) == 0) [[unlikely]] {
    const uint64_t t0 = QcpuNowNs();
    d.bytes = LaneWindowBytes(window, open_window, head, q, regs);
    s.real_bytes = true;
    g_lane_wc.w_bytes_ns += QcpuNowNs() - t0;
  }
}

// LaneWorkerWritten (bit 8): the shadow decision from record-made inputs, compared with the real one.
void Gta4NativeGraphicsSystem::LaneWriterCompare(const NativeCommand& expanded) {
  LaneWriterState& s = g_lane_ws;
  const LaneCur& cur = g_lane_cur;
  // (chain_known: right after the latch turned on mid-frame the mask-chain mirror waits for a record 0.)
  if (!s.pre_valid || !s.real_seen || !cur.valid || !cur.have_core || !cur.chain_known || !nd_af_worker_) {
    ++g_lane_wc.w_skip;
    s.shadow.Reset();
    s.resync = true;
    return;
  }
  const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(cur.lean);
  const NativeShader* vs = static_cast<const NativeShader*>(cur.mat.vs);
  const NativeShader* ps = static_cast<const NativeShader*>(cur.mat.ps);
  // The record-made decision (S2, LaneRecordDecision: facts from the record, banks from its ring copies, the list
  // from the shadow's own map, the link against the shadow's previous record, the step on a copy of the real
  // cursor before its step) -- the code that was here, moved.
  const uint32_t serial = worker_ring_serial_;
  const bool prev_valid = LanePrevValid(s.shadow, s.pre_seen, s.pre_resets, serial);
  LaneRecIn rec_in;
  rec_in.cur = &cur;
  rec_in.lists = &s.lists;
  rec_in.cursor = &s.pre_win;
  rec_in.serial = serial;
  rec_in.prev = &s.prev;
  rec_in.prev_valid = prev_valid;
  rec_in.prev_list = s.shadow.prev_list;
  LaneRecordDecision(&rec_in);
  const NdDrawFacts& fr = rec_in.out.facts;
  const NdAfBankSrc& vsb = rec_in.out.vsb;
  const NdAfBankSrc& psb = rec_in.out.psb;
  const std::vector<NdAfSlotSrc>* const list = rec_in.out.list;
  const uint64_t list_key = rec_in.out.list_key;
  const bool cur_ok = rec_in.out.cur_ok;
  const bool link = rec_in.out.link;
  const NdAfWorkerPlace p = rec_in.out.p;
  const uint64_t base = NdAfRingSegmentBase(worker_ring_segment_ % kNdAfRingSegments);
  LaneWriterDecision shadow = LaneDecisionOf(p, link, base);
  const bool resync = std::exchange(s.resync, false);
  if (resync) ++g_lane_wc.w_skip;
  else ++g_lane_wc.w_cmp;
  const bool with_bytes = !resync && s.real_bytes && p.placed && s.real.placed;
  if (with_bytes) {
    const uint64_t t0 = QcpuNowNs();
    shadow.bytes = LaneExpectedBytes(p, *list, s.shadow.prev_vs, s.shadow.prev_ps, vsb, psb, kVertexConstantsSize,
                                     kPixelConstantsSize);
    g_lane_wc.w_bytes_ns += QcpuNowNs() - t0;
    ++g_lane_wc.w_chk;
  }
  const uint32_t bad = resync ? 0u : LaneCompareDecisions(shadow, s.real, with_bytes);
  if (bad) {
    ++g_lane_wc.w_bad;
    for (uint32_t bit = 0; bit < 5; ++bit)
      if (bad & (1u << bit)) ++g_lane_wc.w_bad_bits[bit];
    if (g_lane_w_bad_logs < 16) {
      ++g_lane_w_bad_logs;
      LaneLog(fmt::format(
          "lane w BAD frame={} record={} bad={:#x} link={}/{} head={}/{} placed={}/{} off={}/{} q={}/{} nwin={}/{} "
          "bytes={:016X}/{:016X} (shadow/real) cur_ok={} prev_valid={} regs={} family={}",
          cur.frame, cur.record, bad, shadow.link, s.real.link, shadow.head, s.real.head, shadow.placed,
          s.real.placed, shadow.offset, s.real.offset, shadow.q, s.real.q, shadow.nwin, s.real.nwin, shadow.bytes,
          s.real.bytes, cur_ok, prev_valid, fr.regs, fr.family));
    }
  }
  if (g_lane_w_nc && !resync && !bad) [[unlikely]] {
    // Comparator control: one field of the decision flipped.
    LaneWriterDecision control = shadow;
    switch (s.nc_rot++ % (with_bytes ? 5 : 4)) {
      case 0: control.link = !control.link; break;
      case 1: control.head = !control.head; break;
      case 2: control.offset ^= 64; break;
      case 3: control.q ^= 1; break;
      default: control.bytes ^= 1; break;
    }
    ++g_lane_wc.nc_inj;
    if (LaneCompareDecisions(control, s.real, with_bytes)) ++g_lane_wc.nc_caught;
    // Input control: the shadow rerun from one perturbed input (bytes: the VS bank one register off; link: stride 0
    // + 4 in the record's core facts). Alternates between the two where both apply.
    const bool can_bytes = with_bytes && vsb.host;
    const bool can_link = link && list;
    if (can_bytes || can_link) {
      const bool do_bytes = can_bytes && (!can_link || (s.nci_rot++ & 1) == 0);
      LaneWriterDecision in = shadow;
      if (do_bytes) {
        NdAfBankSrc shifted = vsb;
        shifted.host = lean.vertex_constants >= 16 ? vsb.host - 16 : vsb.host + 16;
        in.bytes = LaneExpectedBytes(p, *list, s.shadow.prev_vs, s.shadow.prev_ps, shifted, psb, kVertexConstantsSize,
                                     kPixelConstantsSize);
      } else {
        auto strides = lean.material->strides;
        strides[0] += 4;
        const quest_lane::LaneCoreFacts c =
            LaneCoreCompute(lean, lean.targets->descriptors, cur.mat.decl_hash, strides, lean.fixed->state, vs, ps);
        NdDrawFacts fc = fr;
        fc.target = c.target;
        fc.core = c.core;
        const bool link_c =
            LaneRecordLink(s.prev, fc, prev_valid, cur_ok, s.shadow.prev_list_key, list_key, LaneLinkFailAfx);
        in = LaneDecisionOf(LaneShadowPlace(s.pre_win, serial, link_c, fr.regs), link_c, base);
        in.bytes = shadow.bytes;
      }
      if (LaneCompareDecisions(in, shadow, with_bytes) == 0) {
        ++g_lane_wc.nci_vac;  // the perturbed input changed nothing (equal registers / an equal core)
      } else {
        ++g_lane_wc.nci_inj;
        if (LaneCompareDecisions(in, s.real, with_bytes)) ++g_lane_wc.nci_caught;
      }
    }
  }
  // Check frames: the record-made facts against the expansion's (the old way), the neutralised fields aside.
  if (g_lane_w_check) {
    NdDrawFacts old = NdFactsOf(expanded);
    NdDrawFacts mine = fr;
    old.texset = mine.texset = 0;
    old.isolated = mine.isolated = false;
    old.page = mine.page = 0;
    ++g_lane_wc.rfx_chk;
    if (!NdFactsSame(mine, old)) {
      ++g_lane_wc.rfx_bad;
      if (g_lane_w_bad_logs < 16) {
        ++g_lane_w_bad_logs;
        LaneLog(fmt::format(
            "lane rfx BAD frame={} record={} target={}/{} core={}/{} masks={:#x}/{:#x} family={}/{} regs={}/{} "
            "v_ps={:X}/{:X} prim={}/{} indexed={}/{} start={}/{} count={}/{} (record/old)",
            cur.frame, cur.record, mine.target == old.target, mine.core == old.core, mine.mask_flags, old.mask_flags,
            mine.family, old.family, mine.regs, old.regs, mine.v_ps, old.v_ps, mine.prim, old.prim, mine.indexed,
            old.indexed, mine.start, old.start, mine.count, old.count));
      }
    }
  }
  // The shadow's previous record = this one, as the record gives it.
  s.shadow.prev_ok = cur_ok;
  s.shadow.prev_serial = serial;
  s.shadow.prev_seen = nd_af_worker_->seen.load(std::memory_order_relaxed);
  s.shadow.prev_resets = lane_w_resets_;
  s.shadow.prev_list_key = list_key;
  s.shadow.prev_list = list;
  s.shadow.prev_vs = vsb;
  s.shadow.prev_ps = psb;
  s.prev = fr;
}
