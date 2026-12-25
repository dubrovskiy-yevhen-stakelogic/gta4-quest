// The RECORDER HEAD WALK ACROSS G CARRIERS, behind gta4_quest_c bit 16384 (latched with 1024 | 8192) and
// gta4_quest_c_g bit 2 (stage S2; bit 1 alone is stage S2a: every G native a kSlowG single, unchanged). Included by
// graphics_system.cpp inside rex::graphics::gta4_native after ndp_live.inc (it reads the frame's native list and its
// facts side array, quest/ndp/ndp.inc, and the record views, ndp_live.inc).
//
// WHAT. A G native (the worker wrote its window record with the REAL A-full writer and stamped it, S2) is a member of
// the old-path run whose head precedes its carrier:
//   1. the look-ahead (quest/deferred/nd_af_runs.inc NdAfRunsBeforeDraw) continues into a G carrier's natives -- their
//      class and link items 1-5 from the record-made facts (g_ndp_frame_facts, NdpWalkNativeAt), the window
//      continuity from the native stamps, items 6-8 deferred to the proof -- and past the carrier into the commands
//      after it; NdAfPlacedOf reads the carrier's first native stamp for an unstamped opener (S2b'); the sample stop
//      (7a) keeps a sampled G opener and the mirrored expansions out of any earlier run;
//   2. the head walk (quest/deferred/nd_af_head.inc NdAfHeadIssue -> nd_af_head.h NdAfHeadWalkItems) proves each
//      native on its record view (NdAfHeadProveNative below: NdAfHeadProve's OWN checks -- nd_af_head.inc
//      NdAfHeadProveImpl with the native context -- on the view, the S1 deferral, ndp_sh.inc NdpShTryDefer, being the
//      precedent; plus the deferred link items 6-8, the pure due predicates at the carrier's index, the family's
//      record list and a head-validity tripwire) and copies what the issue reads of it (sampled views, PS); the proven
//      natives are drawn in the head's merged segment (NdAfLiveIssue, unchanged: the same segment form as today's
//      A-full G runs);
//   3. the carrier block (graphics_system.cpp) consumes the carrier's skip entry before its loop-top hook
//      (NdAfHeadSkipCarrier: no kNdAfHeadLost, per-native counts n times), starts at the first unproven native and
//      sends the rest to kSlowG; the A-full feed's run does not end at a G carrier, so the kSlowG natives build next
//      frame's blocks.
// Exactness: a proven native is drawn by the member pipeline from the block of its own key, its window record (the
// real writer's) and the L_sh slots of its own shared key, in title order, inside the head's segment: exactly the
// A-full form its expansion would have taken. Anything not proven stays a kSlowG single (the old body with its view).
// What proves it on the device: the CPU twin (check frames: NdAfHeadProve's code on the mirrored expansion == the
// production proof of the view, every compared field) and O-CL-G's pixel compare -- which sees a merged segment only
// where the run head IS a sampled group's opener (7a keeps every sampled opener out of an earlier run). O-G does NOT
// cover the walk: its sample frames are not quiet (nd_og_frame_ is a quiet reason), so they never walk; heads before a
// carrier are covered by the twin and by the arguments above only.
// O-CL-G walk samples -- the sample's span opens at the head of the walk that reaches its opener, the walk may take
// the sampled opener and pass the skipped mirrors (production arm), no run crosses a span edge (NdpWalkStopsBefore's
// span stop); the natives a walk drew are O-CL-G entries of their mirrors (quest/ndp/ndp_g_oracle.inc
// NdpOclGNoteWalked). Natives behind an earlier head and multi-carrier walks are pixel-checked on sample frames; 7a
// stays exact without walk samples.
// Off (no walk frame): ndp_walk_frame_ false; the look-ahead, the placement and the carrier block test it once.
//
// COUNTERS: `GTA4C c1g-walk side=r` (quest/ndp/ndp_g.h GWalkLine): proven share, fb[why] of the kSlowG natives,
// stop[opener-member], merge_lost, the pipe memo, the bulk skip, the CPU twin; must-zero lost, lost_nat, fx_bad,
// memo_bad, twin_bad.

static_assert(kNdAfHeadWhyCount <= quest_ndp::kGwWhyMax, "c1g-walk pwhy[] holds every head-proof reason");
static_assert(size_t(kNdAfPfCount) == quest_ndp::kGwPfMax, "c1g-walk twin_field[] holds every compared field");

namespace {
quest_ndp::LiveGWalk g_ndp_gwalk;   // the recorder's window (c1g-walk)
uint32_t g_ndp_gwalk_bits = 0, g_ndp_gwalk_cg = 0;
uint64_t g_ndp_gwalk_t0 = 0;
bool g_ndp_walk_nq = false;         // a G-live frame with the walk bit that does not walk (its natives: fb noquiet)
// this walk latch counts the walks' head positions (c1g-walk wpos / pre_nat / behind_nat): only on an oracle latch
// (kBitLiveOracle -- the laps whose O-CL-G floors read them, W1-W6), so a production walk pays nothing for them
// (ndp_g_tests also times GWalkHeadPos: ~25 ns per walk on the host, ~2.4 us per 93-walk frame)
bool g_ndp_walk_pos = false;
// This frame's walk outcomes per carrier (frame index): natives proven, the refused native's sub and reason.
struct NdpWalkOut {
  size_t index = SIZE_MAX;
  uint32_t proven = 0;
  uint32_t stop_sub = UINT32_MAX;
  uint8_t why = kNdAfHeadOk;
};
std::vector<NdpWalkOut> g_ndp_walk_out;
size_t g_ndp_walk_out_cur = 0;  // NdpWalkNoteSlowG's cursor: carriers and outcomes are both in title order
// The open walk (NdpWalkBegin .. NdpWalkEnd): the pipeline memo and the record-list verdicts (the head family's
// list is fixed for the walk, so a native's verdict is a function of its VS / PS and the record's V_ps).
struct NdpWalkCtx {
  NdAfPipeMemo memo;
  bool memo_on = false;
  struct ListVerdict {
    const void* vs = nullptr;
    const void* ps = nullptr;
    uint64_t v_ps = 0;
    bool same = false;
  };
  std::array<ListVerdict, 4> lists{};
  uint32_t lists_n = 0, lists_next = 0;
} g_ndp_walk_ctx;
uint64_t g_ndp_walk_check_ctr = 0, g_ndp_walk_memo_tick = 0;
uint32_t g_ndp_twin_rot = 0;
std::vector<uint8_t> g_ndp_twin_scratch;  // one record window (L_sh of the twin's two sides)

uint8_t NdpWalkFbOf(uint8_t why) {
  switch (why) {
    case kNdAfHeadDue: return quest_ndp::kGwDue;
    case kNdAfHeadTrip: return quest_ndp::kGwTrip;
    case kNdAfHeadList: return quest_ndp::kGwList;
    case kNdAfHeadLink68: return quest_ndp::kGwLink68;
    default: return quest_ndp::kGwProof;
  }
}
}  // namespace

// RecordNativeFrame, after the quiet test and S1's latch, before the loop: this frame's walk latch. A walk frame is a
// G-live frame (16384 with 1024 | 8192) with gta4_quest_c_g bits 1 | 2 that is quiet (the live fast path's quiet test:
// no diagnostics / probes / oracle samples / stats / GPU profile / lean recorder mode -- every per-member hook a native
// has no command for is off), runs the A-full head issue on the indexed backend (an A-full block frame, lean bits 64
// and the lite facts 2 | 4 | 256) and has no P5 side records (their af_skip marks are per command). A G-live frame
// with the walk bit that is not a walk frame keeps S2a's kSlowG singles (counted per native: fb[noquiet]).
// (`oclg_alt` is the record loop's own latch of gta4_quest_c_oclg_alt -- RecordNativeFrame's ndp_oclg_alt, read once
// per frame; the cvar is hot-reloadable, so a second read could disagree with the loop's mirror skip / identity arm.)
void Gta4NativeGraphicsSystem::NdpWalkFrameLatch(uint32_t bits, bool has_native, bool quiet, bool p5_frame,
                                                 uint32_t oclg_alt) {
  ndp_walk_frame_ = ndp_walk_memo_ = ndp_walk_bulk_ = ndp_walk_check_ = ndp_walk_lost_open_ = false;
  g_ndp_walk_nq = g_ndp_walk_pos = false;
  if (!g_ndp_walk_out.empty()) g_ndp_walk_out.clear();
  g_ndp_walk_out_cur = 0;
  if (!quest_ndp::LiveGOn(bits)) [[likely]] return;
  const uint32_t c_g = REXCVAR_GET(gta4_quest_c_g);
  if (!quest_ndp::GWalkOn(bits, c_g)) return;
  g_ndp_gwalk_bits = bits;
  g_ndp_gwalk_cg = c_g;
  g_ndp_walk_pos = (bits & quest_ndp::kBitLiveOracle) != 0;
  ndp_walk_alt_ = (bits & quest_ndp::kBitLiveOracle) ? oclg_alt : 1u;
  if (!has_native) return;
  constexpr uint32_t kLite = kNdAfLeanFacts | kNdAfLeanSh | kNdAfLeanRLite;
  const bool ok = quiet && !p5_frame && nd_af_block_frame_ && nd_af_block_ && nd_af_mp_ &&
                  (g_nd_af_lean & kNdAfLeanHead) && (g_nd_af_lean & kLite) == kLite &&
                  native_descriptor_backend_ == NativeDescriptorBackend::kIndexed && nd_window_ring_.mapping;
  if (!ok) {
    g_ndp_walk_nq = true;
    ++g_ndp_gwalk.nq_frames;
    return;
  }
  ndp_walk_frame_ = true;
  ndp_walk_memo_ = (c_g & quest_ndp::kCgMemo) != 0;
  ndp_walk_bulk_ = (c_g & quest_ndp::kCgBulk) != 0;
  const uint32_t chk = REXCVAR_GET(gta4_quest_c_g_check);
  ndp_walk_check_ = chk && ++g_ndp_walk_check_ctr % chk == 0;
  ++g_ndp_gwalk.frames;
}

// After the record loop: nothing of a walk outlives its frame.
void Gta4NativeGraphicsSystem::NdpWalkFrameEnd() {
  ndp_walk_frame_ = ndp_walk_memo_ = ndp_walk_bulk_ = ndp_walk_check_ = ndp_walk_lost_open_ = false;
  ndp_oclg_walk_ = false;
  g_ndp_walk_nq = false;
}

// NdpLiveRecorderFrame's window step (ndp_live.inc): the c1g-walk line of the window that ends.
void Gta4NativeGraphicsSystem::NdpWalkWindowLog() {
  if (g_ndp_gwalk.frames || g_ndp_gwalk.nq_frames)
    NdpLog(quest_ndp::GWalkLine(g_ndp_gwalk, g_ndp_gwalk_bits, g_ndp_gwalk_cg, kNdAfHeadWhyNames, kNdAfHeadWhyCount,
                                kNdAfPfNames, kNdAfPfCount));
  g_ndp_gwalk = quest_ndp::LiveGWalk{};
}

// The look-ahead / placement: a G carrier the walk may enter (natives, not an identity-arm sample whose natives the
// record loop skips).
bool Gta4NativeGraphicsSystem::NdpWalkCarrier(const NativeCommand& carrier) const {
  return (carrier.quest_ndp_flags & kNdpCarrierG) && carrier.quest_ndp_count &&
         !((carrier.quest_ndp_flags & kNdpCarrierMirror) && !ndp_walk_alt_);
}

// The sub-th native of `carrier` as a look-ahead item: its record-made facts (NdDrawFacts, opaque in the header) and
// its window stamp; null when it has neither (the look-ahead stops there).
const void* Gta4NativeGraphicsSystem::NdpWalkNativeAt(const NativeCommand& carrier, uint32_t sub, uint32_t& window,
                                                     uint32_t& q) const {
  const uint64_t di = uint64_t(carrier.quest_ndp_first) + sub;
  if (sub >= carrier.quest_ndp_count || di >= g_ndp_frame_draws.size()) return nullptr;
  const quest_ndp::NdpDraw& d = g_ndp_frame_draws[size_t(di)];
  if (!quest_ndp::NdpStamped(d, d.ring_serial) || d.aux >= g_ndp_frame_facts.size()) return nullptr;
  window = d.af_window;
  q = d.af_q;
  return &g_ndp_frame_facts[d.aux];
}

// NdAfPlacedOf across a carrier (plan S2b'): the first native's stamp (window UINT32_MAX: unstamped).
void Gta4NativeGraphicsSystem::NdpWalkFirstStamp(const NativeCommand& carrier, uint32_t& window, uint32_t& q,
                                                 uint32_t& vs_off, uint32_t& serial) const {
  window = UINT32_MAX;
  q = vs_off = serial = 0;
  if (!carrier.quest_ndp_count || carrier.quest_ndp_first >= g_ndp_frame_draws.size()) return;
  const quest_ndp::NdpDraw& d = g_ndp_frame_draws[carrier.quest_ndp_first];
  if (!quest_ndp::NdpStamped(d, d.ring_serial)) return;
  window = d.af_window;
  q = d.af_q;
  vs_off = d.vs_off;
  serial = d.ring_serial;
}

// The sample stop: the look-ahead never takes as a member the opener of a sampled G group (the command right before
// a G mirror carrier: O-CL-G's replay B must hold it) nor a mirrored expansion (the production arm skips them; the
// identity arm draws them). Counted stop[opener-member].
static_assert(quest_ndp::kGwCmdMirror == kNdpCmdMirror && quest_ndp::kGwCarrierMirror == kNdpCarrierMirror &&
                  quest_ndp::kCarrierG == kNdpCarrierG,
              "quest_ndp::GWalkSampleStop reads the ndp.inc flags");
// (O-CL-G walk samples, ndp_oclg_walk_: gta4_quest_c_oclg_walk on a walk frame with an O-CL-G sample): first the span
// stop -- no run enters a sample's span from before its start nor leaves it (quest_ndp::GWalkSpanStop; counted
// stop_span) --, then the act of quest_ndp::GWalkSampleAct: on the production arm a sampled opener may be a member and
// a sampled G carrier's mirrored expansion is transparent (2: skipped at the loop top before any hook, it draws nothing
// in A; any other mirrored expansion -- atlas O-CL, drawn -- stops, 7a); the identity arm and every frame without walk
// samples keep 7a (GWalkSampleStop) exactly. Returns 0 member, 1 stop, 2 transparent.
uint8_t Gta4NativeGraphicsSystem::NdpWalkStopsBefore(size_t head, size_t index) {
  if (index >= current_frame_.size()) return 0;
  if (ndp_oclg_walk_ && NdpOclGWalkStop(head, index)) [[unlikely]] {
    ++g_ndp_gwalk.stop_span;
    return 1;
  }
  const bool has_next = index + 1 < current_frame_.size();
  const NativeCommand* const n = has_next ? &CmdC(index + 1) : nullptr;
  // (a sample still ARMED -- its S deferred at this head's draw hook, GSDeferrable -- keeps 7a: the head must not take
  // its opener, or the sample could never be taken; the look-ahead runs after the head's O-CL-G hook)
  const bool ws = ndp_oclg_walk_ && !NdpOclGArmed();
  // (transparent only inside a sampled G carrier's mirror range -- an atlas O-CL mirrored expansion carries the same
  // mark but is drawn: 7a's stop)
  const uint8_t cf = CmdC(index).quest_ndp_flags;
  const uint8_t act = quest_ndp::GWalkSampleAct(ws, ndp_walk_alt_ != 0, cf, n && n->type == kQuestNdpCarrierCommand,
                                                n ? n->quest_ndp_flags : 0,
                                                ws && (cf & kNdpCmdMirror) && NdpOclGIsGMirror(index));
  if (act == 1) ++g_ndp_gwalk.stop_om;
  return act;
}

// the walk (nd_af_head.inc NdAfHeadIssue's NdAfHeadWalkItems) passes a production-arm mirrored expansion of a
// walk-sample frame like a marker: the record loop skips it before NdAfLiveLoopTop (the skip machine never sees it).
// (only a sampled G carrier's mirror, NdpOclGIsGMirror -- an atlas O-CL mirror is drawn, no marker.)
bool Gta4NativeGraphicsSystem::NdpWalkTransparent(size_t index) const {
  return ndp_oclg_walk_ && ndp_walk_alt_ && index < current_frame_.size() &&
         (CmdC(index).quest_ndp_flags & kNdpCmdMirror) &&
         CmdC(index).type != kQuestNdpCarrierCommand && NdpOclGIsGMirror(index);
}

void Gta4NativeGraphicsSystem::NdpWalkNotePred(uint32_t natives) {
  ++g_ndp_gwalk.preds;
  g_ndp_gwalk.pred_natives += natives;
}

// NdAfRunsBeforeDraw on every draw while a kSlowG native passed (merge_lost): a command draw is recorded singly unless
// the feed starts a run at it (its own look-ahead); a view (a later kSlowG native) is not counted here.
void Gta4NativeGraphicsSystem::NdpWalkNoteCmd(const NativeCommand& command, bool run_start) {
  const size_t i = nd_e9_index_;
  if (i >= current_frame_.size() || &CmdC(i) != &command) return;
  if (run_start) {
    ndp_walk_lost_open_ = false;
    return;
  }
  if (command.type == CommandType::kDrawIndexedPrimitive) ++g_ndp_gwalk.merge_lost;
}

void Gta4NativeGraphicsSystem::NdpWalkBegin(const NativeCommand& head, const NativeRenderingTarget& target,
                                            VkPipeline pipeline) {
  if (sdc_memo_bits_) [[unlikely]] SdcMemoWalkBegin(head, target, pipeline);  // SDC SR1 step 2a
  NdpWalkCtx& w = g_ndp_walk_ctx;
  w.memo.Reset();
  w.memo_on = ndp_walk_memo_ && NdpShPipePlain();
  w.lists_n = w.lists_next = 0;
}

// SDC SR1 step 2a (quest/sdc/sdc_memo.inc): the proof's two per-frame tests that read nothing of the native but
// its carrier's index, factored unchanged so the memo's hit path runs the same expressions.
// The carrier's index in the record loop's fast-path due list, through the PURE predicates (nd_due_pure.h: the
// stateful ones write recorder state; a due lying before the carrier refuses it and every later one: correct).
// `view`: the native's record view -- or, while D3 is idle, any view object: NdR3ChainDuePure and NdR4DuePure then
// read only its address (never a planned pointer). `depth_rw`: its depth test and depth write are on.
bool Gta4NativeGraphicsSystem::NdpWalkDue(size_t idx, const NativeCommand* view, bool depth_rw) const {
  return (nd_d5_v_ != SIZE_MAX && idx > nd_d5_v_) || (n5_seft_v_ != SIZE_MAX && idx > n5_seft_v_) ||
         (n1_f2_v_ != SIZE_MAX && idx > n1_f2_v_) || (nd_r3_chain_frame_ && NdR3ChainDuePure(view)) ||
         (nd_bcr_frame_ && idx >= nd_bcr_due_) || (bloom_off_frame_ && idx >= bloom_off_due_) ||
         (nfg_frame_ && idx >= nfg_due_) || (n5_l_frame_ && idx >= n5_l_due_) ||
         quest_vrspost::EndDue(idx, vrs_post_end_) || idx >= taa_due_ || (nd_r4_frame_ && NdR4DuePure(view, idx)) ||
         (nd_fog_v_ != SIZE_MAX && idx > nd_fog_v_) || idx == n1_frame_.tail_comp || n1_frame_.f2_need_t1 ||
         n1_frame_.tail == quest_n1::kTsArmed || (nd_r3_m1_ && !depth_rw);
}
// The head-validity tripwire (S2-K graft): the set 2 binding and its offsets are still the ones the head bound when
// it was accepted (NdAfLiveAccept saved them on the head member and the run), and the walk's pipeline is the head's
// stock pipeline.
bool Gta4NativeGraphicsSystem::NdpWalkHeadIntact(VkPipeline pipeline) const {
  const NdAfMemberState::Run& run = nd_af_mp_->run;
  const NdAfMemberState::Member& h0 = run.members.front();
  return !(ubo_bound_layout_ != h0.ubo_layout || ubo_bound_set_ != h0.ubo_set || ubo_bound_offsets_ != h0.ubo_offsets ||
           ubo_bound_offsets_[1] != run.pixel_offset || ubo_bound_offsets_[2] != run.shared_offset ||
           pipeline != run.base);
}

// The native proof's pipeline check with the pipe memo (gta4_quest_c_g bit 4; nd_af_head.inc NdAfHeadProveImpl with
// NdAfProveCtx::memo): a key (cost D's 14 words, NdpShPipeKey) that returned the head's pipeline in this walk skips
// the lookup; 1 of 16 hits looks it up again (memo_bad must 0; a bad hit turns the memo off for the walk).
bool Gta4NativeGraphicsSystem::NdpWalkPipeEq(const NativeCommand& c, uint32_t primitive_type,
                                             const NativeRenderingTarget& target, VkPipeline pipeline) {
  NdpWalkCtx& w = g_ndp_walk_ctx;
  std::array<uint64_t, 14> pk{};
  uint64_t key = 0;
  if (w.memo_on && NdpShPipeKey(c, primitive_type, target, pk)) {
    key = 0x5E6;
    for (const uint64_t word : pk) key = NdMix(key, word);
  }
  if (key && w.memo.Hit(key)) {
    ++g_ndp_gwalk.memo_hit;
    if ((++g_ndp_walk_memo_tick & 15u) == 0) [[unlikely]] {
      ++g_ndp_gwalk.memo_chk;
      if (GetOrCreateDrawPipeline(c, primitive_type, target, 0, false) != pipeline) {
        ++g_ndp_gwalk.memo_bad;
        w.memo_on = false;  // (the key is no identity of the lookup: no more hits this walk)
        return false;
      }
    }
    return true;
  }
  ++g_ndp_gwalk.memo_miss;
  if (GetOrCreateDrawPipeline(c, primitive_type, target, 0, false) != pipeline) return false;
  if (key) w.memo.Add(key);
  return true;
}

// One native item of a walk (NdAfHeadWalkItems' prove_native): kNdAfHeadOk = proven and appended to the open run (its
// L_sh slots written into its window record, its block touched, its issue inputs copied), else why not -- the native
// and the rest of its carrier are then kSlowG singles. `ci` = the carrier's frame index, `sub` its native, `exp_page`
// / `exp_rest` the link items 6-8 the look-ahead deferred (the previous member's descriptor page / copy and shared
// rest, which this native's view must equal).
// (the checks are NdAfHeadProve's own code -- nd_af_head.inc NdAfHeadProveImpl with the native context --, not a
// transcription; the CPU twin runs the same code DRY on the mirrored expansion.)
uint8_t Gta4NativeGraphicsSystem::NdAfHeadProveNative(size_t ci, uint32_t sub, uint64_t exp_page, uint64_t exp_rest,
                                                      const NativeCommand& head, const NativeRenderingTarget& target,
                                                      VkPipeline pipeline) {
  using namespace quest_ndp;
  NdAfCpuScope timer(kAfcHeadProve);
  NdAfMemberState& s = *nd_af_mp_;
  NdAfMemberState::Run& run = s.run;
  NdAfBlockState& b = *nd_af_block_;
  if (!ndp_walk_frame_ || ci == 0 || ci >= current_frame_.size() || run.members.empty() || !run.entry ||
      !run.entry->family)
    return kNdAfHeadNative;
  const NativeCommand& carrier = CmdC(ci);
  // (SDC SR1 step 2b: a split carrier stands behind other G carriers of its group -- the opener is the draw before
  // the first of them, as the record loop resolves it; without split carriers the loop never runs)
  size_t oi = ci;
  while (oi > 1 && CmdC(oi - 1).type == kQuestNdpCarrierCommand && (CmdC(oi - 1).quest_ndp_flags & kNdpCarrierG)) --oi;
  const NativeCommand& opener = CmdC(oi - 1);
  if (!(carrier.quest_ndp_flags & kNdpCarrierG) || sub >= carrier.quest_ndp_count ||
      opener.type != CommandType::kDrawIndexedPrimitive || !opener.pipeline_state)
    return kNdAfHeadNative;
  const uint32_t di = carrier.quest_ndp_first + sub;
  if (di >= g_ndp_frame_draws.size()) return kNdAfHeadNative;
  const NdpDraw& d = g_ndp_frame_draws[di];
  if (d.aux >= g_ndp_frame_facts.size()) return kNdAfHeadNative;
  const NdDrawFacts& rx = g_ndp_frame_facts[d.aux];
  // The ring path of BindCommonDrawState (the record's window prefix is the ring copy) and the binding source (T1:
  // a holder or the opener), as the carrier block decides them for the native's single.
  const bool ring_ok = (d.flags & kFlagRing) && d.vs_off && d.ps_off && d.ring_serial == recording_ring_serial_ &&
                       worker_ring_valid_.load(std::memory_order_acquire) && worker_constant_ring_.buffer;
  if (!ring_ok) return kNdAfHeadNative;
  const NativeCommand* src = nullptr;
  bool src_none = false;
  if (carrier.quest_ndp_flags & kNdpCarrierTex) src = NdpBindSourceOf(di, src_none);
  if (src_none || (src && (!src->bindings_prepared || src->failed_texture_mask))) return kNdAfHeadBinding;
  // SDC SR1 step 2a (quest/sdc/sdc_memo.inc; gta4_quest_sdc 2048 shadow / 4096 live): the member proof memo. Live
  // hit: the native is appended from its item's entry -- no view, no proof. Else the proof below runs and its result
  // is compared with the memo's decision and learned (SdcMemoAfter at every exit).
  quest_sdc_memo::Try sdc_try;
  if (sdc_memo_bits_) [[unlikely]] {
    if (SdcMemoNative(ci, di, d, carrier, opener, src, exp_page, exp_rest, head, pipeline, sdc_try))
      return kNdAfHeadOk;
    if (sdc_try.on && (++g_ndp_walk_memo_tick & 63u) == 0) sdc_try.t0 = QcpuNowNs();
  }
  const NativeCommand* const vp = NdpFillView(d, opener, src, src_none, false, true);  // (a G view)
  if (!vp) {
    if (sdc_try.on) [[unlikely]] SdcMemoAfter(sdc_try, kNdAfHeadNative, nullptr, nullptr);
    return kNdAfHeadNative;
  }
  const NativeCommand& view = *vp;
  const NdAfFam& f = *run.entry->family;
  // NdAfHeadProve's checks on the view in its verdict order (the head's descriptor page / copy / epoch, the pipe memo
  // with bit 4), nothing written; the L_sh source is one observe-mode key (shared rest + LOD bits).
  NdAfProveCtx x;
  x.native = true;
  x.memo = ndp_walk_memo_;
  uint8_t why = NdAfHeadProveImpl(view, head, target, pipeline, &x);
  x.pf.why = why;
  if (why == kNdAfHeadOk) {
    // Link items 6-8 on the view (deferred by the look-ahead): not isolated, the previous member's descriptor page /
    // copy and shared rest (nd_masks.inc NdRunLinkFail items 6-8 with NdFactsOf's page and NdSharedRest's rest).
    // The same test, split for the c1g-walk line (quest_ndp::GLink68Of; l68[] sums to pwhy[link68]). The view's rest
    // hashes its boolean stamp (ndp_live.inc NdpFillView, quest_ndp::GViewBoolStamp: the opener's when the booleans are
    // equal); rest_x = equal booleans and still another rest -- a 1-of-16 sample diffs the two observe-mode keys word
    // by word (rdiff[]: which key field differs, view against head) and logs the first few.
    const uint64_t page = uint64_t(view.descriptor_page) << 32 | uint32_t(view.descriptor_copy);
    const bool bools_eq = head.shader_state && view.shader_state->vertex_booleans == head.shader_state->vertex_booleans &&
                          view.shader_state->pixel_booleans == head.shader_state->pixel_booleans;
    const uint8_t l68 = quest_ndp::GLink68Of(NdFactsIsolatedOf(view) || target.temporal_shader, page == exp_page,
                                             exp_rest, x.rest, bools_eq);
    if (l68 != quest_ndp::kGlOk) {
      why = kNdAfHeadLink68;
      ++g_ndp_gwalk.l68[l68];
      if (l68 == quest_ndp::kGlRestX && (g_ndp_gwalk.l68[l68] % quest_ndp::kGrSample) == 1) [[unlikely]]
        NdpWalkRestDiff(view, head, target, ci, sub);
    }
  }
  if (why == kNdAfHeadOk) {
    // The carrier's index in the record loop's fast-path due list, through the PURE predicates (nd_due_pure.h: the
    // stateful ones write recorder state; a due lying before the carrier refuses it and every later one: correct).
    // (SDC SR1 step 2a: the expression is NdpWalkDue above, factored unchanged)
    if (NdpWalkDue(ci, &view,
                   view.fixed_function_state.depth_enable && view.fixed_function_state.depth_write_enable))
      why = kNdAfHeadDue;
  }
  if (why == kNdAfHeadOk) {
    // kGWhyList: the native's record list (its VS / PS, the record-made V_ps) is the head family's, key and size.
    // (one verdict per (VS, PS, V_ps) and walk -- the family's list is the walk's.)
    const NativeShader* vs = view.pipeline_state->vertex_shader_resource;
    const NativeShader* ps = view.pipeline_state->pixel_shader_resource;
    bool same = vs != nullptr;
    if (same) {
      NdpWalkCtx& w = g_ndp_walk_ctx;
      bool found = false;
      for (uint32_t k = 0; k < w.lists_n && !found; ++k)
        if (w.lists[k].vs == vs && w.lists[k].ps == ps && w.lists[k].v_ps == rx.v_ps) {
          same = w.lists[k].same;
          found = true;
        }
      if (!found) {
        const uint64_t shared = (vs->nd_shared_regs[0] | (ps ? ps->nd_shared_regs[0] : 0)) & kNdLshMask;
        const std::vector<NdAfSlotSrc> list =
            NdAfRecordList(ps ? ps->nd_read_regs : std::array<uint64_t, 4>{}, rx.v_ps, shared);
        same = list.size() == f.list.size();
        for (size_t i = 0; same && i < list.size(); ++i)
          same = list[i].bank == f.list[i].bank && list[i].reg == f.list[i].reg;
        w.lists[w.lists_next] = {vs, ps, rx.v_ps, same};
        w.lists_next = (w.lists_next + 1) % uint32_t(w.lists.size());
        if (w.lists_n < w.lists.size()) ++w.lists_n;
      }
    }
    if (!same) why = kNdAfHeadList;
  }
  if (why == kNdAfHeadOk) {
    // The head-validity tripwire (S2-K graft): the set 2 binding and its offsets are still the ones the head bound
    // when it was accepted (NdAfLiveAccept saved them on the head member and the run), and the walk's pipeline is the
    // head's stock pipeline. In today's code nothing between the head's accept and this proof binds (the walk records
    // nothing), so it never fires: a guard against code added in that span, not an exactness check. (SDC SR1 step 2a:
    // the test is NdpWalkHeadIntact above, factored unchanged)
    if (!NdpWalkHeadIntact(pipeline)) why = kNdAfHeadTrip;
  }
  // The CPU twin (plan S2; check frames, a production-arm mirror native): NdAfHeadProve's OWN code run dry on the
  // mirrored expansion of this native (page / copy / epoch recorded only, its own L_sh path -- the facts cache or the
  // full key -- into a scratch record) against the production proof of the view above (the view's L_sh bytes as the
  // acceptance writes them, hashed from a scratch record). A view refused only by the head page / copy / epoch tests
  // is compared through a relaxed run of the same code (bind_diff reports those fields). gta4_quest_c_g_check_neg 1:
  // one field of the mirror side flipped (rotating; `why` when a side refused, the only field compared then), which
  // must trip.
  if (ndp_walk_check_ && (carrier.quest_ndp_flags & kNdpCarrierMirror) && ci + 1 + sub < current_frame_.size())
      [[unlikely]] {
    const size_t mi = ci + 1 + sub;
    const NativeCommand& mirror = CmdC(mi);
    if ((mirror.quest_ndp_flags & kNdpCmdMirror) && mirror.quest_lean_record == view.quest_lean_record) {
      const size_t rbytes = f.list.size() * 16;
      const uint32_t q = run.next < run.slots.size() ? run.slots[run.next].second : 0;
      const size_t at = kNdAfWinRecords + size_t(q) * rbytes;
      if (at + rbytes <= kNdAfRingWindowBytes) {
        if (g_ndp_twin_scratch.size() != kNdAfRingWindowBytes) g_ndp_twin_scratch.assign(kNdAfRingWindowBytes, 0);
        uint8_t* const scratch = g_ndp_twin_scratch.data();
        // The mirror side: the command proof, dry (the facts cache is looked up by the mirror's own index).
        NdAfProveCtx mx;
        mx.bind_relaxed = true;
        mx.scratch = scratch;
        std::memset(scratch + at, 0, rbytes);
        const size_t saved_index = g_nd_af_head_prove_index;
        g_nd_af_head_prove_index = mi;
        mx.pf.why = NdAfHeadProveImpl(mirror, head, target, pipeline, &mx);
        g_nd_af_head_prove_index = saved_index;
        NdAfProveFields a = mx.pf;
        if (a.why == kNdAfHeadOk) a.lsh = XXH3_64bits(scratch + at, rbytes);
        // The view side: the production proof's fields (its front verdict; link items 6-8 / dues / list / tripwire
        // are native-only checks the command proof does not make).
        NdAfProveCtx vx_relaxed;
        const NdAfProveCtx* vx = &x;
        if (x.strict_bind) {
          vx_relaxed.native = true;
          vx_relaxed.bind_relaxed = true;
          vx_relaxed.pf.why = NdAfHeadProveImpl(view, head, target, pipeline, &vx_relaxed);
          vx = &vx_relaxed;
        }
        NdAfProveFields v = vx->pf;  // (its why: the front's verdict, x.pf.why)
        if (v.why == kNdAfHeadOk) {
          std::memset(scratch + at, 0, rbytes);
          NdAfLshSlotsLite(scratch, q, f.list, view, vx->lod.data());
          v.lsh = XXH3_64bits(scratch + at, rbytes);
        }
        const uint32_t neg = REXCVAR_GET(gta4_quest_c_g_check_neg);
        if (neg == 1) NdAfProveFieldsFlip(a, NdAfProveFieldsCtlField(a, v, g_ndp_twin_rot++));
        const uint32_t diff = NdAfProveFieldsDiff(a, v);
        ++g_ndp_gwalk.twin_chk;
        if (NdAfProveBindDiff(a, v)) ++g_ndp_gwalk.bind_diff;
        if (neg == 1) {
          ++g_ndp_gwalk.twin_neg;
          if (diff) ++g_ndp_gwalk.twin_neg_trip;
        } else if (diff) {
          ++g_ndp_gwalk.twin_bad;
          for (uint32_t k = 0; k < kNdAfPfCount; ++k)
            if (diff & (1u << k)) ++g_ndp_gwalk.twin_field[k];
          if (g_ndp_gwalk.twin_bad <= 4)
            NdpLog(fmt::format("GTA4C c1g-walk twin DIFF f={} carrier={} sub={} fields=0x{:x} why={}/{} key={:x}/{:x}",
                               diagnostic_submitted_frame_, ci, sub, diff, a.why, v.why, a.key, v.key));
        }
      }
    }
  }
  if (sdc_try.on) [[unlikely]] SdcMemoAfter(sdc_try, why, &x, &view);  // SDC SR1 step 2a: compare and learn
  if (why != kNdAfHeadOk) return why;
  // Accepted: its L_sh slots into its window record (the writer wrote the rest), its block kept, its issue inputs
  // copied (the side-effect loop of NdAfHeadIssue reads these, never the view).
  NdAfMemberState::Member m;
  m.command = &carrier;  // (stable: the view is one of two alternating objects)
  m.m.block = x.pf.block;
  m.m.j = x.pf.j;
  m.m.window = x.window;
  m.m.q = x.q;
  m.m.ibase = x.pf.ibase;
  m.m.icount = x.pf.icount;
  m.m.stencil = x.pf.stencil;
  m.vbase = x.pf.vbase;
  m.vcount = x.pf.vcount;
  NdAfLshSlotsLite(nd_window_ring_.mapping + m.m.window, m.m.q, f.list, view, x.lod.data());
  NdAfBlock& blk = b.cache.blocks.at(m.m.block);
  blk.last_use = b.cache.frame;
  blk.gpu_last_use = std::max(blk.gpu_last_use, b.cache.stamp);
  NdAfMemberState::NativeCopy nc;
  nc.views = view.quest_sampled_views;
  nc.ps = view.pipeline_state->pixel_shader_resource;
  nc.icount = m.m.icount;
  m.native = uint32_t(run.native_copies.size());
  run.native_copies.push_back(nc);
  run.members.push_back(m);
  ++run.next;
  return kNdAfHeadOk;
}

// NdAfHeadIssue after a walk over native items: the counters and this frame's per-carrier outcome (the carrier block
// reads it for its kSlowG natives' fb reason).
void Gta4NativeGraphicsSystem::NdpWalkEnd(size_t head_index, uint32_t proven, uint32_t natives, uint8_t why,
                                          size_t stop_index, uint32_t stop_sub, const size_t* indices,
                                          const uint32_t* n_native, size_t count) {
  ++g_ndp_gwalk.walks;
  g_ndp_gwalk.walk_items += proven;
  g_ndp_gwalk.proven += natives;
  // (the outcome list factored into quest_ndp::GWalkEndPush, host-tested with the device frame shape)
  const uint32_t carriers = quest_ndp::GWalkEndPush(g_ndp_walk_out, uint8_t(kNdAfHeadOk), why, stop_index, stop_sub,
                                                    indices, n_native, count);
  if (carriers >= 2) ++g_ndp_gwalk.walks_mc;  // (a multi-carrier walk -- what a run walk sample must cover)
  // the head's position against its first carrier's opener: a head before it (pre) drew natives of a carrier whose
  // opener was its command member -- what a walk sample's px_wbefore covers (oracle latches only: g_ndp_walk_pos)
  if (!g_ndp_walk_pos) return;
  const quest_ndp::GWalkPosOut pos = quest_ndp::GWalkHeadPos(head_index, indices, n_native, count);
  if (pos.pos < quest_ndp::kGwpCount) ++g_ndp_gwalk.wpos[pos.pos];
  g_ndp_gwalk.pre_nat += pos.pre_nat;
  g_ndp_gwalk.behind_nat += pos.behind;
}

// a prediction with native items whose head did not walk (quest_ndp::GNoWalk: nd_af_member.inc's accept cut,
// nd_af_head.inc's gate).
void Gta4NativeGraphicsSystem::NdpWalkNoteNoWalk(uint8_t why) {
  if (ndp_walk_frame_ && why < quest_ndp::kGnCount) ++g_ndp_gwalk.nowalk[why];
}

// a sampled rest_x refusal (equal booleans, another shared rest): the two observe-mode shared keys as NdSharedRest
// hashes them (index arrays and LOD bits zeroed), the groups of differing words counted on rdiff[]; the first 4 per
// window logged with the differing word indices. Diagnostics only (nothing written but the counters).
void Gta4NativeGraphicsSystem::NdpWalkRestDiff(const NativeCommand& view, const NativeCommand& head,
                                               const NativeRenderingTarget& target, size_t ci, uint32_t sub) {
  if (!provider_ || !view.pipeline_state || !view.shader_state || !head.pipeline_state || !head.shader_state) return;
  const auto words_of = [&](const NativeCommand& c, bool& ok) {
    NativeSharedConstantSemanticKey key{};
    bool compact = false;
    ok = BuildSharedConstantKey(c, target, target.width, target.height, target.logical_width, target.logical_height,
                                target.samples, REXCVAR_GET(gta4_quest_compact_shared_key), true, key, compact);
    key.texture_descriptor_indices = {};
    key.sampler_descriptor_indices = {};
    key.sampler_lod_bias_bits = {};
    return NativeSharedKeyWords(key);
  };
  bool ok_v = false, ok_h = false;
  const auto wv = words_of(view, ok_v);
  const auto wh = words_of(head, ok_h);
  if (!ok_v || !ok_h) return;
  const uint32_t m = quest_ndp::GRestDiffGroups(wv, wh);
  ++g_ndp_gwalk.rdiff_n;
  for (uint32_t k = 0; k < quest_ndp::kGrCount; ++k)
    if (m & (1u << k)) ++g_ndp_gwalk.rdiff[k];
  if (g_ndp_gwalk.rdiff_n <= 4) {
    std::string idx;
    for (size_t w = 0; w < wv.size(); ++w)
      if (wv[w] != wh[w]) idx += fmt::format("{}{}:{:x}/{:x}", idx.empty() ? "" : ",", w, wv[w], wh[w]);
    NdpLog(fmt::format("GTA4C c1g-walk rest DIFF f={} carrier={} sub={} groups=0x{:x} words={}",
                       diagnostic_submitted_frame_, ci, sub, m, idx.empty() ? "-" : idx));
  }
}

// The carrier block: a G native that goes to kSlowG (on a walk frame, or on a G-live frame with the walk bit that is
// not one: noquiet). Its fb reason from the walk's outcome for its carrier; a later expanded draw is merge_lost.
void Gta4NativeGraphicsSystem::NdpWalkNoteSlowG(size_t carrier_index, uint32_t sub, bool) {
  if (!ndp_walk_frame_) {
    if (g_ndp_walk_nq) {
      ++g_ndp_gwalk.slowg;
      ++g_ndp_gwalk.fb[quest_ndp::kGwNoquiet];
    }
    return;
  }
  ++g_ndp_gwalk.slowg;
  ndp_walk_lost_open_ = true;
  // The outcome of this carrier: the walks run in title order and a new walk starts only after the previous skip
  // ended, so g_ndp_walk_out is in index order; the carriers reach here in index order too. The last entry of the
  // carrier's index is its outcome (as the backward scan found it).
  const NdpWalkOut* const o = quest_ndp::GWalkOutcomeAt(g_ndp_walk_out, g_ndp_walk_out_cur, carrier_index);
  // (the classification factored into quest_ndp::GWalkFbAt, host-tested with the device frame shape)
  uint8_t fb = quest_ndp::GWalkFbAt(o, sub);
  if (fb == quest_ndp::kGwCount) {  // the native the walk refused
    fb = NdpWalkFbOf(o->why);
    ++g_ndp_gwalk.pwhy[o->why < quest_ndp::kGwWhyMax ? o->why : 0];
  } else if (fb == quest_ndp::kGwLost) {
    // A proven native drawn again (the head drew it in its segment; its carrier's skip entry was never consumed: a
    // walk lost at this carrier or at a command before it). A must-zero (LiveGWalk::lost_nat).
    ++g_ndp_gwalk.lost_nat;
  }
  ++g_ndp_gwalk.fb[fb];
}

// NdAfHeadSkipCarrier: `n` natives skipped (fx: on a frame with a per-member skip hook -- a must-zero), or a lost
// walk (n 0, fx true).
void Gta4NativeGraphicsSystem::NdpWalkNoteSkipped(uint32_t n, bool fx) {
  if (!n) {
    if (fx) ++g_ndp_gwalk.lost;
    return;
  }
  g_ndp_gwalk.skipped += n;
  if (fx) g_ndp_gwalk.fx_bad += n;
}

void Gta4NativeGraphicsSystem::NdpWalkNoteBulk(size_t members, uint8_t refused) {
  if (refused < quest_ndp::kGbCount) {
    ++g_ndp_gwalk.bulk_ref[refused];
    return;
  }
  ++g_ndp_gwalk.bulk_runs;
  g_ndp_gwalk.bulk_members += members;
}

// The old DIP merge's scan reached a G carrier (its natives are no commands). An upper bound of the merges a carrier
// cuts: the worker's kLgMerge keeps a record that is DIP-mergeable with the group's previous G record expanded, so the
// natives behind a carrier are no merge partners of the command before it by construction -- reported, not merge_lost.
void Gta4NativeGraphicsSystem::NdpWalkNoteMergeStop() { ++g_ndp_gwalk.merge_stop; }

// The carrier block on a walk frame: the carrier's natives reached (the proven share's base; after the identity
// arm's skip of a sampled carrier, whose natives are not drawn and never walkable).
void Gta4NativeGraphicsSystem::NdpWalkNoteCarrier(uint32_t natives) {
  g_ndp_gwalk.natives += natives;
}
