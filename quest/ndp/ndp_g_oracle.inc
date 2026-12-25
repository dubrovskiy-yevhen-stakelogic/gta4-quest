// ============================================================================
// S2 pixels: the O-CL-G pixel compare (as built).
// Part of quest/ndp, included by graphics_system.cpp after ndp_sh.inc (inside namespace rex::graphics::gta4_native): it
// reuses O-G's twins, seed, replay and compare (quest/deferred/
// nd_og_oracle.inc, factored behaviour-identically: NdOgTwins / NdOgSeedTwins / NdOgReplayEntries / NdOgCompareDispatch /
// NdOgCompareRestore) and the std-only rules of quest/ndp/ndp_g.h (GSample, GSpanCover, GEyeVerdict, the GPx skips).
//
// WHAT IS COMPARED. A sampled G group (the worker's O-CL-G sample: the opener as a run head, the group's natives behind
// its carrier, each native's mirrored expansion right behind the carrier) or a run sample (up to 8 such groups, the
// expanded G members between them). The worker's sample book (ndp.inc g_ndp_frame_gs) gives the span [opener, end):
// the sample's first opener up to its last mirrored expansion.
//   A = the visible frame, as recorded: the opener, the natives (production arm, gta4_quest_c_oclg_alt 1: S2a kSlowG
//       singles through the old body; the mirrored expansions skipped) or the mirrors on the old path (identity arm,
//       0: the natives skipped), every expanded member between, the A-full live merges of the frame;
//   B = the span replayed on the OLD path into the O-G twins (NdDrSuspendHooks: A-full live off, the state cache reset,
//       the GB-SYSMEM hold): A's entries in A's order, a native as its mirrored expansion with the MIRROR's target (the
//       old path's, resolved at the native's draw; a native whose own target differs counts tgt_b, a must-zero), each
//       A-full head-skipped member alone; every entry passes O-G's member predicate on A's and B's target (GMember:
//       else the sample is refused `member`);
//   one nd_og_compare per eye (mask RT0..RT2 + depth + stencil; the right eye through quest_stereo::NdTwinView).
// A zero says the natives (and every A-full merge of the span) drew the bits the old path draws, both eyes.
//
// SEQUENCE (recorder thread; off = no G sample in the frame's book: one bool test per command / hook):
//   arm   the loop top reaches the sample's opener index (NdpOclGLoopTop).
//   S     at the opener's draw hook (after the loop top's per-index hooks, R4's E1 and an open live run's issue; before
//         its RIP): the refusals (mode, objects, pending, tripped, second, scope, target, diag, probe, multiview / dead
//         scope, planned dues / pointer hooks in the span), then the caller ends the scope; T0, NdOgSeedTwins (the real
//         RT0..RT2 + depth-stencil -> the EyeLocked twins; the tape repeats the copies on the right eye's twins).
//   A     every draw of the span records its entry (index, target) at its draw hook, its count / recorded flag after it
//         (nd_after_draw); a production native's entry takes its mirror's index (carrier + 1 + k); an A-full member a
//         head drew takes its head's target (NdAfHeadSkip, O-G's rule).
//   V     the loop top of the first command at / past `end`, before anything of it: merged / live_out / span / lost
//         (GSpanCover: every draw of the span exactly once) / rename (a real VkImage changed); the caller ends the
//         scope; B into the twins; the compare dispatches; the layouts back; T1. (a V refusal -- and
//         S's seed failure -- writes T1 too and leaves a trip-only readback: the seed / B work is timed, never judged.)
//   read  after the slot's fence (NdpOclGOnSlotCompleted): the GPU time trip (T1 - T0 over quest_ndp::kGTripNs = 16 ms:
//         O-CL-G off for the session, "TRIPPED"), the per-eye verdict, the counts on c1g-ocl side=r and one
//         `GTA4C c1g-ocl side=px` line per sample.
// CONTROLS (never measured; gta4_quest_c bit 4096 on the sample's carriers, gta4_quest_c_ocl_nc): drop (0 / 1: B leaves
// the sampled natives' mirrors out -- the one with the most indices / all; B-only, the visible frame untouched), NC-T
// (1 only -- with 0 every sample is a drop sample; production arm, a textured native whose binding source is a holder
// with inputs other than the opener's and a non-depth-pure PS: the visible path gives every eligible one the opener's
// binding fields; it takes the sample when one is eligible), kNcAfRec (4: the worker shifted the natives' VS records;
// S2a natives are kSlowG singles that never read their windows, so every such sample is vacuous by construction:
// counted ncaf_vac, never a pass).
// On a frame that walks a native a
// head's walk drew in its merged segment never reaches a draw hook -- the carrier block notes it (NdpOclGNoteWalked: an
// entry of its mirror with the mirror's own target, tgt_b against the head's) and NC-T counts start past it. Walk
// samples (gta4_quest_c_oclg_walk 1 on a walk frame): a sample arms at its span start (the stretch of draws on its
// opener's targets before it, NdpOclGWalkLatch), S is taken at the first draw from there that reaches its hook (per-draw
// refusals before the opener wait: s_defer), no run crosses a span edge (the look-ahead's span stop), and on the
// production arm the walk may take the sampled opener and pass the skipped mirrors -- so one sample covers natives
// behind an earlier head and walks across several carriers; B replays the old path of exactly that span. The walk
// controls: the walk drop (a drop sample whose B left out walk-drawn natives' mirrors only -- B keeps the kSlowG ones
// on such a sample) and kNcAfRec live (a walk-drawn native read its shifted record window:
// kFlagNcShift). A refusal after S inside the span owes its trip (Phase::kOwed): T1 at the span's V point or the frame
// end, never skipped.
// Visibility: the floors and the controls count only natives that produced fragments. B brackets its queried entries
// with an occlusion query per eye (NdOgReplayEntries' vis hook ->
// NdpOclGVisBegin / End: every native's mirror on a sample without a control, the injected natives of an NC-T sample,
// the shifted walk-drawn natives of a kNcAfRec sample); a drop sample's victims (left out of B) are drawn alone over
// B's result after the compare (B2, NdpOclGVisVictims) with their queries. At most kGVisMax records per sample; the
// pool's slot range is reset at S, read with the trip after the slot's fence (availability words, never a wait). A
// control sample whose victims all passed no fragment is vacuous (nc_na), never a PASS; run_validate judges the
// controls over the samples with a visible victim and the oracle floors over visible natives.
// SAFETY: the visible frame is never written by the oracle (twins only; S / V split scopes with LOAD / STORE, the real
// images go back to their tracked layouts); every sample is bracketed by a timestamp pair (no timestamps: refused), a
// pending readback blocks the next sample (counted), the entries are capped (big), nothing waits on a fence.

struct Gta4NativeGraphicsSystem::NdpOclG : Gta4NativeGraphicsSystem::NdOgTwins {
  // kOwed: refused after S inside the span -- T0 is written, T1 is owed; the trip closes at the span's V point (the
  // loop top ends the scope, NdpOclGV) or at the frame end, outside any scope (NdpOclGFrameEnd)
  enum class Phase : uint8_t { kIdle, kArmed, kIn, kOwed };
  // this frame
  Phase phase = Phase::kIdle;
  uint32_t alt = 1;
  size_t next = 0;          // the frame's next sample (g_ndp_frame_gs index)
  bool dispatched = false;  // a sample of this frame reached its dispatch (another one is `second`)
  quest_ndp::GSample cur{};
  // S .. V
  NativeSurfaceImage* real_rt[3] = {};
  NativeSurfaceImage* real_ds = nullptr;
  std::array<VkImage, 4> real_img{};
  uint32_t scope_bits = 0;
  std::vector<NdOgEntry> entries;
  bool entry_open = false;  // the last entry waits for its draw's count (NdpOclGAfterDraw)
  uint64_t live_members_at_s = 0;
  // the sample's composition and its control
  quest_ndp::GCtl ctl_req = quest_ndp::kGcNone, ctl = quest_ndp::kGcNone;
  bool ctl_all = false;  // gta4_quest_c_ocl_nc 1: every eligible / every native
  bool nct_on = true;    // gta4_quest_c_oclg_nct: NC-T may take the sample (0: the drop control only)
  uint32_t carriers = 0, natives = 0, nct_el = 0, nct_inj = 0, tgt_x = 0;
  NativeRenderingTarget group_target{};  // the current group opener's target (tgt_x)
  bool group_ok = false;
  bool tex = false, ps = false, odd = false;
  size_t nct_carrier = SIZE_MAX;  // the carrier whose NC-T choice is below
  uint32_t nct_victim = UINT32_MAX;
  std::vector<uint8_t> nct_elig;
  std::vector<size_t> drop;  // mirror indices B leaves out (ocl_nc 1)
  size_t drop_best = SIZE_MAX;
  uint32_t drop_best_count = 0;
  // the GPU time trip (T0 at S, T1 at V; one pair per frame slot)
  uint8_t trip_init = 0;  // 0 untried, 1 ready, 2 no timestamps (O-CL-G refused: objects)
  VkQueryPool trip_pool = VK_NULL_HANDLE;
  double tick_ns = 0.0;
  uint64_t ts_mask = 0;
  uint32_t trip_slot = 0;
  bool tripped = false;
  // the pending readback (one sample at a time)
  bool pending = false;
  bool trip_only = false;  // the pending sample was refused after S: its trip is read, no verdict
  uint32_t pending_slot = 0;
  uint64_t pending_frame = 0;
  uint32_t eyes = 0, px_expected = 0;
  bool win = false;
  std::string right_note;
  // (walk samples, gta4_quest_c_oclg_walk on a walk frame): the frame's span starts (per book sample: the index it arms
  // at, GWalkSpanStart) and spans (GWalkSpanStop for the look-ahead), the current sample's span start `lo` (its S
  // index; = the opener without walk samples), the head that drew the last command entry (its A target: a proven
  // native's), the walk coverage of the sample
  bool walk = false;  // this frame's samples are walk samples (spans may open before the opener)
  std::vector<size_t> starts;
  std::vector<quest_ndp::GSpan> spans;
  size_t lo = 0;
  size_t head_idx = SIZE_MAX;
  NativeRenderingTarget head_target{};
  quest_ndp::GWalkCov wc;
  std::vector<size_t> walked;  // the mirror indices of the proven natives noted this sample (the walk drop control)
  size_t wbest = SIZE_MAX;     // the walk-drawn native with the most indices (ocl_nc 0's walk drop)
  uint32_t wbest_count = 0;
  std::vector<quest_ndp::GSpan> gmir;  // this frame's G mirror ranges (sorted; walk-sample frames)
  uint8_t owed = quest_ndp::kGxCount;  // the refusal whose trip is owed (Phase::kOwed)
  // (visibility; quest/ndp/ndp_g.h GVis*): the occlusion query pool (two frame slots, reset at S), the sample's natives
  // with their roles (kGvr*), what B queries (vis_want; B2: every entry a drop victim), the records
  uint8_t vis_init = 0;  // 0 untried, 1 ready, 2 no pool (every record unknown: the floors cannot pass)
  VkQueryPool vis_pool = VK_NULL_HANDLE;
  std::vector<quest_ndp::GVisNat> nat;
  uint8_t vis_want = 0;
  bool vis_b2 = false;
  uint32_t vis_open = UINT32_MAX;  // the record whose query brackets the entry being replayed
  uint32_t vis_slot = 0;
  uint32_t vis_over = 0;  // natives / victims of the sample past kGVisMax (never queried)
  std::vector<quest_ndp::GVisRec> vis;
  // RC-P1: the sample's new-path natives (production arm; their kinds also on `nat`), the kNcGNew round robin
  // (session) and this sample's victim kind
  std::vector<quest_ndp::NewNat> newnat;
  uint64_t new_round = 0;
  uint8_t new_kind = quest_ndp::kNkCount;
  // B2's own timestamp (before B2; T1 ends it): one per frame slot, a separate pool so the trip pool's (T0, T1)
  // indices stay as they are; null = B2 untimed (the trip still covers it)
  VkQueryPool b2_pool = VK_NULL_HANDLE;
  struct Snap {
    uint32_t alt = 1, carriers = 0, natives = 0, nct_el = 0, nct_inj = 0, heads = 0, draws = 0, scopes = 0;
    uint32_t dropped = 0, scope_bits = 0, tgt_x = 0;
    size_t opener = 0, end = 0;
    size_t lo = 0;  // the span start (S); before, `opener` was overwritten with it and the opener never logged
    uint8_t why = quest_ndp::kLgGCount, pred = quest_ndp::kGpCount;  // the worker's okind / pred
    quest_ndp::GCtl ctl = quest_ndp::kGcNone;
    bool tex = false, ps = false, odd = false, run = false;
    uint64_t live = 0;
    quest_ndp::GWalkCov wc;
    bool early = false;      // S before the opener
    // the records, natives / victims never queried, which records are victims and how many the sample has
    std::vector<quest_ndp::GVisRec> vis;
    uint32_t vis_over = 0, victims = 0;
    uint8_t victim_flags = 0;
    bool b2 = false;  // B2's timestamp written (a drop sample with victims and the B2 pool)
    uint8_t new_kind = quest_ndp::kNkCount, kinds_in = 0;  // (RC-P1: the kNcGNew victim's kind; the kinds held)
  } p;
  uint64_t samples = 0;  // read samples (session)
};

namespace {
const char* const kNdpOclGTag = "GTA4C c1g-ocl";
constexpr const char* kNdpOclGCtlNames[5] = {"none", "drop", "nct", "ncaf", "new"};  // [rc~] constexpr const char* kNdpOclGCtlNames[4] = {"none", "drop", "nct", "ncaf"};
}  // namespace

void Gta4NativeGraphicsSystem::NdpOclGSkip(uint8_t why) {
  if (why < quest_ndp::kGxCount) ++g_ndp_goclr.skip[why];
  if (!ndp_oclg_) return;
  NdpOclG& s = *ndp_oclg_;
  s.phase = NdpOclG::Phase::kIdle;
  s.entries.clear();
  s.entry_open = false;
}

// a sample refused after S (the twins seeded; at V possibly after B was recorded) -- outside any scope (S / V's caller
// ended it): T1 closes the sample's GPU interval, the readback reads the trip only (timed_b, no verdict), and the frame
// takes no other sample (second). No experimental work without its time trip.
void Gta4NativeGraphicsSystem::NdpOclGTripClose(VkCommandBuffer command_buffer, uint8_t why) {
  NdpOclG& s = *ndp_oclg_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  vulkan_provider->vulkan_device()->functions().vkCmdWriteTimestamp(
      command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.trip_pool, s.trip_slot * 2 + 1);
  s.pending = true;
  s.trip_only = true;
  s.pending_slot = active_frame_slot_ & 1u;
  s.pending_frame = g_ndp_r_frame;
  s.dispatched = true;
  NdpOclGSkip(why);
}

// a refusal after S at a point INSIDE a scope (a draw hook, the carrier block, NdAfHeadSkip, a loop top that cannot end
// the scope) -- T0 is written and the twins are seeded, so the sample's GPU work must be timed (R5's rule), but a
// timestamp cannot be written here (a multiview scope consumes one query per view; the trip pool holds one pair per
// slot). The sample stops recording (every hook tests Phase::kIn) and owes its trip: NdpOclGLoopTop returns V at the
// span's V point (the caller ends the scope; NdpOclGV closes it with `why`), or NdpOclGFrameEnd closes it after the
// frame's last scope. No other sample is armed while it is owed; the close sets `dispatched` (no second sample).
// Counted once, by the close (NdpOclGTripClose -> NdpOclGSkip).
void Gta4NativeGraphicsSystem::NdpOclGRefuseIn(uint8_t why) {
  NdpOclG& s = *ndp_oclg_;
  s.phase = NdpOclG::Phase::kOwed;
  s.owed = why;
  s.entries.clear();
  s.entry_open = false;
}

// RecordNativeFrame after the record loop, outside any scope: a sample still owing its trip (a pending clear held every
// later loop top) or still in its span (no V: counted no_v) closes its trip here; an armed one never took S
// (live_in_a).
void Gta4NativeGraphicsSystem::NdpOclGFrameEnd(VkCommandBuffer command_buffer) {
  if (!ndp_oclg_) return;
  NdpOclG& s = *ndp_oclg_;
  if (s.phase == NdpOclG::Phase::kOwed) {
    NdpOclGTripClose(command_buffer, s.owed);
  } else if (s.phase == NdpOclG::Phase::kIn) {
    NdpOclGTripClose(command_buffer, quest_ndp::kGxNoV);
  } else if (s.phase == NdpOclG::Phase::kArmed) {
    NdpOclGSkip(quest_ndp::kGxLiveInA);
  }
}

// RecordNativeFrame, before the record loop (16384 with 1024 | 8192 and the O-CL bit 2048): this frame's samples.
// A sample of the previous frame still open had no V (counted no_v). True: the hooks run this frame.
// (NdpOclGFrameEnd closes every open sample of a frame that reached its end; a frame that did not -- none on the
// record path -- leaves T0 without T1: counted here with the trip lost.)
bool Gta4NativeGraphicsSystem::NdpOclGFrameBegin(uint32_t alt) {
  if (ndp_oclg_ && ndp_oclg_->phase != NdpOclG::Phase::kIdle) [[unlikely]] {
    const NdpOclG::Phase ph = ndp_oclg_->phase;
    if (ph != NdpOclG::Phase::kArmed) ++g_ndp_goclr.trip_lost;
    NdpOclGSkip(ph == NdpOclG::Phase::kIn     ? quest_ndp::kGxNoV
                : ph == NdpOclG::Phase::kOwed ? ndp_oclg_->owed
                                              : quest_ndp::kGxLiveInA);
  }
  if (ndp_oclg_ && ndp_oclg_->tripped) g_ndp_goclr.tripped = true;
  if (g_ndp_frame_gs.empty()) return false;
  if (!ndp_oclg_) ndp_oclg_ = std::make_shared<NdpOclG>();
  NdpOclG& s = *ndp_oclg_;
  s.phase = NdpOclG::Phase::kIdle;
  s.alt = alt;
  s.next = 0;
  s.dispatched = false;
  s.entries.clear();
  s.entry_open = false;
  s.walk = false;  // (NdpOclGWalkLatch, after the walk latch)
  s.starts.clear();
  s.spans.clear();
  return true;
}

// (RecordNativeFrame right after NdpWalkFrameLatch; ndp_oclg_on_ only): on a walk frame with gta4_quest_c_oclg_walk 1
// every sample of the book is a walk sample -- it arms at its span start (GWalkSpanStart: the stretch of draws on its
// opener's guest targets before it, so a walk whose head precedes the opener lies inside the span), and the look-ahead
// keeps every run inside or outside each span (GWalkSpanStop, ndp_g_walk.inc NdpWalkStopsBefore). The production arm
// also lets the walk pass a sampled opener and the skipped mirrored expansions (GWalkSampleAct). Off (no walk frame or
// the cvar 0): every sample arms at its opener exactly as stage C's.
void Gta4NativeGraphicsSystem::NdpOclGWalkLatch(bool walk_frame) {
  ndp_oclg_walk_ = false;
  NdpOclG& s = *ndp_oclg_;
  s.gmir.clear();
  if (!walk_frame || !REXCVAR_GET(gta4_quest_c_oclg_walk)) return;
  s.walk = true;
  ndp_oclg_walk_ = true;
  ++g_ndp_goclr.walk_frames;
  // the G mirror ranges [carrier + 1, carrier + 1 + count) of the frame's sampled G carriers: the only mirrored
  // expansions the record loop skips before any hook (an atlas O-CL mirrored expansion carries the same mark and is
  // DRAWN, path A) -- the look-ahead / walk pass only these as transparent (NdpOclGIsGMirror)
  for (size_t i = 0; i < current_frame_.size(); ++i) {
    const NativeCommand& c = CmdC(i);
    if (c.type == kQuestNdpCarrierCommand &&
        (c.quest_ndp_flags & (kNdpCarrierG | kNdpCarrierMirror)) == (kNdpCarrierG | kNdpCarrierMirror) &&
        c.quest_ndp_count)
      s.gmir.push_back({i + 1, i + 1 + c.quest_ndp_count});
  }
  size_t lo_bound = 0;
  s.starts.reserve(g_ndp_frame_gs.size());
  for (const quest_ndp::GSample& g : g_ndp_frame_gs) {
    const size_t opener = g.opener;
    size_t st = opener;
    if (opener < current_frame_.size() && opener >= lo_bound && CmdC(opener).pipeline_state) {
      const NativePipelineState& op = *CmdC(opener).pipeline_state;
      st = quest_ndp::GWalkSpanStart(
          opener, lo_bound, [&](size_t i) { return NdpOclGKindOf(i); },
          [&](size_t i) { return (CmdC(i).quest_ndp_flags & kNdpCmdMirror) != 0; },
          [&](size_t i) {
            const auto& ps = CmdC(i).pipeline_state;
            if (!ps || ps->depth_stencil.handle != op.depth_stencil.handle) return false;
            for (uint32_t k = 0; k < kRenderTargetCount; ++k)
              if (ps->render_targets[k].handle != op.render_targets[k].handle) return false;
            return true;
          });
    }
    s.starts.push_back(st);
    s.spans.push_back({st, g.end});
    if (g.end > lo_bound) lo_bound = g.end;
  }
}

// A sample armed, its S not taken yet (deferred): the look-ahead keeps 7a's opener stop for it.
bool Gta4NativeGraphicsSystem::NdpOclGArmed() const {
  return ndp_oclg_ && ndp_oclg_->phase == NdpOclG::Phase::kArmed;
}

// A walk-sample frame's command at `i` inside a sampled G carrier's mirror range (NdpOclGWalkLatch): the record loop
// skips it before any hook. False for an atlas O-CL mirrored expansion (drawn: 7a's stop keeps it).
bool Gta4NativeGraphicsSystem::NdpOclGIsGMirror(size_t i) const {
  return ndp_oclg_ && quest_ndp::GSpanHas(ndp_oclg_->gmir, i);
}

// The look-ahead on a walk-sample frame: a member at `j` of a run headed at `head` crosses a sample span's edge.
bool Gta4NativeGraphicsSystem::NdpOclGWalkStop(size_t head, size_t j) const {
  return quest_ndp::GWalkSpanStop(head, j, ndp_oclg_->spans);
}

// The bulk skip (gta4_quest_c_g bit 8) over [lo, hi): refused when an O-CL-G point lies inside -- the open sample's V
// (its end) or the next sample's arm index (the loop top's O-CL-G hook runs per index; a jump would pass them).
bool Gta4NativeGraphicsSystem::NdpOclGBulkCrosses(size_t lo, size_t hi) const {
  const NdpOclG& s = *ndp_oclg_;
  // (an owed trip closes at the same V point)
  if ((s.phase == NdpOclG::Phase::kIn || s.phase == NdpOclG::Phase::kOwed) && s.cur.end > lo && s.cur.end < hi)
    return true;
  if (s.phase == NdpOclG::Phase::kArmed && s.cur.opener >= lo && s.cur.opener < hi) return true;
  if (s.next < g_ndp_frame_gs.size()) {
    const size_t st = s.next < s.starts.size() ? s.starts[s.next] : g_ndp_frame_gs[s.next].opener;
    if (st >= lo && st < hi) return true;
  }
  return false;
}

// The record loop's top, before anything of the command (next to O-CL's V): arms the sample whose opener this is, counts
// a sample whose opener was passed without its draw (live_in_a: head-skipped / merged / dropped), and returns 1 when V
// is due (the caller ends the scope and calls NdpOclGV) -- or refuses it here (merged: A drew past the span; a pending
// clear: the scope cannot be ended).
// (both refusals come after S -- the sample owes its trip. `merged` still returns 1: the caller ends the scope and
// NdpOclGV only closes the trip. A pending clear keeps it owed until a loop top that can end the scope, or the frame
// end.)
uint32_t Gta4NativeGraphicsSystem::NdpOclGLoopTop(size_t command_index, size_t merged_up_until, bool pending_clear) {
  using namespace quest_ndp;
  NdpOclG& s = *ndp_oclg_;
  if (s.phase == NdpOclG::Phase::kIn || s.phase == NdpOclG::Phase::kOwed) {
    if (command_index < s.cur.end) return 0;
    if (s.phase == NdpOclG::Phase::kIn && merged_up_until > s.cur.end) NdpOclGRefuseIn(kGxMerged);
    if (pending_clear) {
      if (s.phase == NdpOclG::Phase::kIn) NdpOclGRefuseIn(kGxScope);
      return 0;
    }
    return 1;
  }
  if (s.phase == NdpOclG::Phase::kArmed) {
    if (command_index <= s.cur.opener) return 0;
    NdpOclGSkip(kGxLiveInA);  // (the opener never reached its draw hook)
  }
  while (s.phase == NdpOclG::Phase::kIdle && s.next < g_ndp_frame_gs.size()) {
    const GSample& g = g_ndp_frame_gs[s.next];
    // (a walk sample arms at its span start; without walk samples the start is the opener)
    const size_t start = s.next < s.starts.size() ? s.starts[s.next] : g.opener;
    if (start > command_index) break;
    ++s.next;
    if (start < command_index) {
      NdpOclGSkip(kGxLiveInA);
      continue;
    }
    if (!g.natives || !g.end) {
      NdpOclGSkip(kGxNoNat);
      continue;
    }
    s.cur = g;
    s.lo = start;
    s.phase = NdpOclG::Phase::kArmed;
  }
  return 0;
}

// A due of the frame or a pointer-keyed hook inside [lo, hi] (NdR4Due is stateful: its fields are read, never called).
bool Gta4NativeGraphicsSystem::NdpOclGPlanned(size_t lo, size_t hi) const {
  using quest_ndp::GPlannedHit;
  const auto after = [](size_t v) { return v == SIZE_MAX ? SIZE_MAX : v + 1; };  // a hook firing at > v
  if (GPlannedHit(after(nd_d5_v_), lo, hi) || GPlannedHit(after(n5_seft_v_), lo, hi) ||
      GPlannedHit(after(n1_f2_v_), lo, hi) || GPlannedHit(after(nd_fog_v_), lo, hi) ||
      GPlannedHit(after(nd_r3_plan_v_), lo, hi))
    return true;
  if ((nd_bcr_frame_ && GPlannedHit(nd_bcr_due_, lo, hi)) || (bloom_off_frame_ && GPlannedHit(bloom_off_due_, lo, hi)) ||
      (nfg_frame_ && GPlannedHit(nfg_due_, lo, hi)) || (n5_l_frame_ && GPlannedHit(n5_l_due_, lo, hi)) ||
      GPlannedHit(taa_due_, lo, hi) || GPlannedHit(vrs_post_end_, lo, hi) ||
      GPlannedHit(n1_frame_.tail_comp, lo, hi))
    return true;
  const NativeCommand* const base = current_frame_.size() ? &CmdC(0) : nullptr;
  const auto in_span = [&](quest_ndp::NdpId c) {
    if (!c || !base) return false;
    const auto d = static_cast<const NativeCommand*>(c) - base;  // NOT the index: slots are not contiguous
    return d >= 0 && size_t(d) < current_frame_.size() && GPlannedHit(size_t(d), lo, hi);
  };
  if (in_span(nd_r4_cmd_) || in_span(nd_fog_cmd_) || in_span(nd_fog_warm_) || in_span(nd_la_contrib_) ||
      in_span(nd_d5_sample_) || in_span(n5_seft_sample_) || in_span(n1_f2_t4_) || in_span(nd_r7_draw_) ||
      in_span(nd_cull_draw_) || in_span(nd_gc_draw_) || in_span(nd_gc_ind_) || in_span(nd_e9_skip_) ||
      in_span(nd_e9_head_))
    return true;
  if (nd_r4_frame_ && nd_r4_) {
    const NdR4State& r = *nd_r4_;
    if (in_span(r.s2_first) || in_span(r.ps31) || GPlannedHit(after(r.ps41_index), lo, hi) ||
        GPlannedHit(after(r.ps31_index), lo, hi))
      return true;
  }
  return false;
}

// The time trip's 2-slot timestamp pool, once (nd_fog.inc NdFogTripInit's rule). False: no timestamps on the frame's
// queue family -- O-CL-G refuses every sample (objects): no new pass without its trip.
bool Gta4NativeGraphicsSystem::NdpOclGTripInit() {
  NdpOclG& s = *ndp_oclg_;
  if (s.trip_init) return s.trip_init == 1;
  s.trip_init = 2;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vulkan_device) return false;
  const auto& ifn = vulkan_device->vulkan_instance()->functions();
  VkPhysicalDeviceProperties props{};
  ifn.vkGetPhysicalDeviceProperties(vulkan_device->physical_device(), &props);
  uint32_t families = 0;
  ifn.vkGetPhysicalDeviceQueueFamilyProperties(vulkan_device->physical_device(), &families, nullptr);
  std::vector<VkQueueFamilyProperties> family(families);
  ifn.vkGetPhysicalDeviceQueueFamilyProperties(vulkan_device->physical_device(), &families, family.data());
  const uint32_t f = vulkan_device->queue_family_native_offscreen();
  const uint32_t valid_bits = f < families ? family[f].timestampValidBits : 0;
  if (!valid_bits || props.limits.timestampPeriod <= 0.0f) {
    NdpLog("GTA4C c1g-ocl: no timestamps on the frame's queue family: the pixel compare is refused (no pass without "
           "its time trip)");
    return false;
  }
  VkQueryPoolCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  info.queryType = VK_QUERY_TYPE_TIMESTAMP;
  info.queryCount = 4;  // (T0, T1) x 2 frame slots
  if (vulkan_device->functions().vkCreateQueryPool(vulkan_device->device(), &info, nullptr, &s.trip_pool) !=
      VK_SUCCESS) {
    s.trip_pool = VK_NULL_HANDLE;
    NdpLog("GTA4C c1g-ocl: trip query pool failed: the pixel compare is refused");
    return false;
  }
  s.tick_ns = props.limits.timestampPeriod;
  s.ts_mask = valid_bits >= 64 ? ~0ull : (1ull << valid_bits) - 1;
  s.trip_init = 1;
  NdpLog(fmt::format("GTA4C c1g-ocl: trip ready (timestamp {:.2f} ns, {} bits, limit {:.1f} ms)", s.tick_ns,
                     valid_bits, quest_ndp::kGTripNs * 1e-6));
  // the visibility queries (occlusion, not precise: > 0 samples passed is enough). Without the pool the samples run
  // as before and every record is unknown (vis_lost): the visible floors / judged controls cannot pass.
  if (!s.vis_init) {
    s.vis_init = 2;
    VkQueryPoolCreateInfo vinfo{};
    vinfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    vinfo.queryType = VK_QUERY_TYPE_OCCLUSION;
    vinfo.queryCount = quest_ndp::kGVisPoolQueries;
    if (vulkan_device->functions().vkCreateQueryPool(vulkan_device->device(), &vinfo, nullptr, &s.vis_pool) ==
        VK_SUCCESS) {
      s.vis_init = 1;
      NdpLog(fmt::format("GTA4C c1g-ocl: visibility queries ready ({} per frame slot, {} draws per sample)",
                         quest_ndp::kGVisSlotQueries, quest_ndp::kGVisMax));
    } else {
      s.vis_pool = VK_NULL_HANDLE;
      NdpLog("GTA4C c1g-ocl: visibility query pool failed: every visibility unknown (the floors / controls cannot "
             "pass)");
    }
    // B2's timestamp pool: one per frame slot; without it B2 is untimed (b2_n stays 0)
    VkQueryPoolCreateInfo binfo{};
    binfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    binfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
    binfo.queryCount = 2;
    if (vulkan_device->functions().vkCreateQueryPool(vulkan_device->device(), &binfo, nullptr, &s.b2_pool) !=
        VK_SUCCESS)
      s.b2_pool = VK_NULL_HANDLE;
  }
  return true;
}

// A draw at its draw hook (graphics_system.cpp, after O-G's; `index`: the mirror's for a production native, else the
// command's). Armed and this is the opener (no view): the S refusals; true = S is due (the caller ends the scope and
// calls NdpOclGS). In the span: the entry of this draw (its count after the draw). `mirror`: a sampled production
// native (index = its mirror's); `mirror_target`: the mirror's target as the old path resolves it at this point (null:
// it did not resolve) -- B replays the mirror with it.
bool Gta4NativeGraphicsSystem::NdpOclGAtDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                                            const NativeRenderingTarget& target, size_t index, bool view, bool mirror,
                                            const NativeRenderingTarget* mirror_target, bool in_scope, bool n2_fresh,
                                            bool diag, bool quiet) {
  using namespace quest_ndp;
  NdpOclG& s = *ndp_oclg_;
  if (s.phase == NdpOclG::Phase::kIn) {
    // (every refusal here is after S, inside a scope -- NdpOclGRefuseIn: the trip is owed)
    if (diag) {
      NdpOclGRefuseIn(kGxDiag);
      return false;
    }
    if (index < s.lo || index >= s.cur.end || s.entries.size() >= kGEntriesMax) {
      NdpOclGRefuseIn(index >= s.cur.end || index < s.lo ? kGxSpan : kGxBig);
      return false;
    }
    // B's target: a production native's mirror's own (the old path's); a native target that differs in any field the
    // replay consumes is tgt_b (must 0) -- counted before any refusal
    if (mirror && mirror_target && !GReplayTargetSame(target, *mirror_target)) ++g_ndp_goclr.tgt_b;
    const NativeRenderingTarget* const b_target = mirror ? mirror_target : &target;
    // O-G's member predicate on A's and B's target: B draws slot i into twin RT i, depth into the twin
    if (!b_target || !GMember(target, s.real_rt, s.real_ds) || !GMember(*b_target, s.real_rt, s.real_ds)) {
      NdpOclGRefuseIn(kGxMember);
      return false;
    }
    NdOgEntry& e = s.entries.emplace_back();
    e.index = index;
    e.target = *b_target;
    s.entry_open = true;
    // (a native's target against its group opener's: the mirrors share its GroupKey, so A's natives resolve the same)
    if (view && s.group_ok && !NativeRenderingAttachmentsEqual(s.group_target, target)) ++s.tgt_x;
    // a command at its own hook: a head or a single -- the A target of the natives a head's walk drew
    if (!view && !mirror) {
      s.head_idx = index;
      s.head_target = target;
    }
    return false;
  }
  // (a walk sample's S is taken at the first draw from its span start to its opener that reaches its hook)
  if (s.phase != NdpOclG::Phase::kArmed || view || index < s.lo || index > s.cur.opener) return false;
  (void)command;
  // --- S's refusals (each counted; the sample is not taken) ---
  // before the opener, a refusal that says "not at this draw" waits for the next draw (s_defer); at the opener every
  // refusal is stage C's
  const bool early = index < s.cur.opener;
  const auto refuse = [&](uint8_t why) {
    if (early && GSDeferrable(why)) {
      ++g_ndp_goclr.s_defer;
      return false;
    }
    NdpOclGSkip(why);
    return false;
  };
  if (!quiet) return refuse(kGxMode);
  if (s.tripped) return refuse(kGxTripped);
  if (s.dispatched) return refuse(kGxSecond);
  if (s.pending) return refuse(kGxPending);
  if (s.failed || !NdpOclGTripInit()) return refuse(kGxObjects);
  // (in scope = begun on the device with this target, no T4 deferred clear: S cannot wait a draw as O-G does; N2-CLR:
  // a scope re-begun before any draw claimed would turn LOAD into its known CLEAR)
  if (!in_scope || n2_fresh) return refuse(kGxScope);
  if (diag) return refuse(kGxDiag);
  if (nd_r7_frame_ || nd_e9_frame_ || nd_cull_frame_) return refuse(kGxProbe);
  if (target.color_attachment_mask != 0x7u || target.width < 1024 || target.is_reflection || target.uses_presenter ||
      target.samples != VK_SAMPLE_COUNT_1_BIT || !target.depth_stencil_attachment_active || !target.depth_surface ||
      !(target.depth_surface->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) || target.temporal_motion ||
      target.temporal_reactive || target.temporal_jitter)
    return refuse(kGxTarget);
  for (uint32_t k = 0; k < 3; ++k) {
    if (!target.color_surfaces[k] || !NdIsGbufColorFormat(target.color_surfaces[k]->format) ||
        target.color_formats[k] != target.color_surfaces[k]->format)
      return refuse(kGxTarget);
  }
  if (target.depth_format != target.depth_surface->format) return refuse(kGxTarget);
  {  // the opener is a member of its own G-buffer (its extent = the depth-stencil's)
    NativeSurfaceImage* const rt[3] = {target.color_surfaces[0], target.color_surfaces[1], target.color_surfaces[2]};
    if (!GMember(target, rt, target.depth_surface)) return refuse(kGxTarget);
  }
#if REX_PLATFORM_ANDROID
  s.scope_bits = quest_stereo::NdScopeInfo(command_buffer);  // (the opener's scope is open)
  if (s.scope_bits & kNdScopeMultiview) return refuse(kGxMultiview);
  if (s.scope_bits & kNdScopeDead) return refuse(kGxDead);
#else
  (void)command_buffer;
  s.scope_bits = 0;
#endif
  if (NdpOclGPlanned(index, s.cur.end)) return refuse(kGxPlanned);
  // proven A-full members still to skip at S would be drawn before the seed (never: a draw reaching its hook ended
  // any pending skip at its loop top; a guard)
  if (nd_af_mp_ && nd_af_mp_->head.skip.pending) return refuse(kGxLiveOut);
  for (uint32_t k = 0; k < 3; ++k) s.real_rt[k] = target.color_surfaces[k];
  s.real_ds = target.depth_surface;
  s.entries.clear();
  NdOgEntry& e = s.entries.emplace_back();
  e.index = index;
  e.target = target;
  s.entry_open = true;
  s.lo = index;  // (the span is [S, end); stage C's S is at the opener)
  s.head_idx = index;
  s.head_target = target;
  return true;
}

// S (the caller ended the opener's scope): T0, the seed of the twins; the sample's control.
void Gta4NativeGraphicsSystem::NdpOclGS(VkCommandBuffer command_buffer) {
  using namespace quest_ndp;
  NdpOclG& s = *ndp_oclg_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  s.trip_slot = active_frame_slot_ & 1u;
  dfn.vkCmdResetQueryPool(command_buffer, s.trip_pool, s.trip_slot * 2, 2);
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.trip_pool, s.trip_slot * 2);
  // this slot's visibility queries, reset outside any scope (S's caller ended it); read with the trip
  s.vis_slot = s.trip_slot;
  if (s.vis_pool)
    dfn.vkCmdResetQueryPool(command_buffer, s.vis_pool, GVisIndex(s.vis_slot, 0, 0), kGVisSlotQueries);
  if (s.b2_pool) dfn.vkCmdResetQueryPool(command_buffer, s.b2_pool, s.trip_slot, 1);
  s.nat.clear();
  s.newnat.clear();
  s.new_kind = quest_ndp::kNkCount;
  s.vis.clear();
  s.vis_over = 0;
  s.vis_want = 0;
  s.vis_b2 = false;
  s.vis_open = UINT32_MAX;
  // ("objects": a real image missing / undefined; "scratch": the twins could not be made -- both counted objects)
  // (T0 is written -- a refusal from here on closes the trip)
  if (NdOgSeedTwins(command_buffer, s, s.real_rt, s.real_ds, {kNdpOclGTag, &NdpLog}))
    return NdpOclGTripClose(command_buffer, kGxObjects);
  for (uint32_t k = 0; k < 3; ++k) s.real_img[k] = s.real_rt[k]->resource.image;
  s.real_img[3] = s.real_ds->resource.image;
  s.live_members_at_s = g_nd_af_live_members;
  // the sample's composition and control
  s.carriers = s.natives = s.nct_el = s.nct_inj = s.tgt_x = 0;
  s.group_ok = false;
  s.tex = s.ps = s.odd = false;
  s.nct_carrier = SIZE_MAX;
  s.nct_victim = UINT32_MAX;
  s.nct_elig.clear();
  s.drop.clear();
  s.drop_best = SIZE_MAX;
  s.drop_best_count = 0;
  s.ctl = kGcNone;
  s.ctl_req = kGcNone;
  s.ctl_all = false;
  s.wc = GWalkCov{};
  s.walked.clear();
  s.wbest = SIZE_MAX;
  s.wbest_count = 0;
  if (s.cur.flags & kGsNc) {
    const uint32_t ocl_nc = OclNcEffectiveRc(REXCVAR_GET(gta4_quest_c_ocl_nc), g_ndp_r_bits, g_ndp_ocl_nc_ok, g_ndp_rc_r);  // [rc~] const uint32_t ocl_nc = OclNcEffective(REXCVAR_GET(gta4_quest_c_ocl_nc), g_ndp_r_bits, g_ndp_ocl_nc_ok);
    if (ocl_nc == kNcAfRec) {
      s.ctl_req = s.ctl = kGcNcAf;
    } else if (ocl_nc <= 1) {
      s.ctl_req = kGcDrop;  // (NC-T takes the sample at a carrier with an eligible native, production arm)
      s.ctl_all = ocl_nc == 1;
      // (NC-T for G only with ocl_nc 1 -- every eligible native injected, so a sample can reach the >= 3 injected rule;
      // with 0 a sample is a drop sample and the drop control's floor judges the lap)
      s.nct_on = s.ctl_all && REXCVAR_GET(gta4_quest_c_oclg_nct) != 0;
    }
    // RC-P1: kNcGNew (gta4_quest_c_ocl_nc 7 with 16384 and rc bit 1 / 32) -- the victim at V
    if (ocl_nc == kNcGNew) s.ctl_req = s.ctl = kGcNew;
  }
  s.phase = NdpOclG::Phase::kIn;
}

void Gta4NativeGraphicsSystem::NdpOclGAfterDraw(size_t count, bool recorded) {
  NdpOclG& s = *ndp_oclg_;
  if (s.phase != NdpOclG::Phase::kIn || !s.entry_open || s.entries.empty()) return;
  s.entry_open = false;
  s.entries.back().count = uint32_t(count);
  s.entries.back().recorded = recorded;
}

// RC-GO1 (the carrier block, production arm): a sampled native drawn by GFAST is of the solo kind (kFlagGSolo) or the
// fast kind -- decided at its draw, after the carrier's composition (NdpOclGCarrier marked the alias kind from the
// source): the kinds are disjoint by priority solo > fast > alias, so the draw's kind replaces the alias mark; the
// kNcGNew pool follows (ascending mirror index).
void Gta4NativeGraphicsSystem::NdpOclGNoteNewKind(size_t mirror_index, uint32_t draw_index, bool solo) {
  using namespace quest_ndp;
  NdpOclG& s = *ndp_oclg_;
  if (s.phase != NdpOclG::Phase::kIn || mirror_index < s.lo || mirror_index >= s.cur.end) return;
  GVisNat* const n = GVisNatEntry(s.nat, mirror_index);
  if (!n || draw_index >= g_ndp_frame_draws.size()) return;
  const uint8_t kinds = NewKindBits(solo, !solo, false);
  n->kind = kinds;
  const auto it = std::lower_bound(s.newnat.begin(), s.newnat.end(), mirror_index,
                                   [](const NewNat& x, size_t i) { return x.index < i; });
  if (it != s.newnat.end() && it->index == mirror_index) it->kinds = kinds;
  else s.newnat.insert(it, NewNat{mirror_index, kinds, g_ndp_frame_draws[draw_index].count});
}
// GFAST: an O-CL-G entry still waiting for its draw's count at the next AtDraw (fastg_entry_open).
bool Gta4NativeGraphicsSystem::NdpOclGEntryOpen() const {
  return ndp_oclg_ && ndp_oclg_->phase == NdpOclG::Phase::kIn && ndp_oclg_->entry_open;
}
// NdAfHeadSkip: an A-full member its head drew (merged in A) is an entry B draws alone, with the head's target.
void Gta4NativeGraphicsSystem::NdpOclGNoteSkipped(size_t index) {
  NdpOclG& s = *ndp_oclg_;
  if (s.phase != NdpOclG::Phase::kIn || s.entries.empty() || index < s.lo || index >= s.cur.end) return;
  if (s.entries.size() >= quest_ndp::kGEntriesMax) return NdpOclGRefuseIn(quest_ndp::kGxBig);
  NdOgEntry e = s.entries.back();
  e.index = index;
  e.count = 1;
  e.recorded = true;
  s.entries.push_back(std::move(e));
}

// (the stage C x stage D interaction, finding I1): a G native a head's walk proved and drew in its merged segment never
// reaches a draw hook -- the carrier block skips it (NdAfHeadSkipCarrier) -- so without an entry its mirror was never
// covered and every such sample was refused `lost`. The carrier block calls this per proven native k of a sampled
// carrier (production arm), before the carrier's composition: an entry at the mirror's index (carrier + 1 + k) that B
// replays with the MIRROR's own target (resolved by the caller as the old path would, as at a kSlowG native's hook); A
// drew it with the head's target (the last command entry's), so a mirror target unlike it counts tgt_b (must 0); both
// pass O-G's member predicate (R3) or the sample is refused `member`. `mirror_target` null: it did not resolve
// (member).
void Gta4NativeGraphicsSystem::NdpOclGNoteWalked(size_t carrier_index, uint32_t k, uint32_t proven,
                                                 const NativeRenderingTarget* mirror_target) {
  using namespace quest_ndp;
  NdpOclG& s = *ndp_oclg_;
  if (s.phase != NdpOclG::Phase::kIn || carrier_index < s.lo || carrier_index >= s.cur.end) return;
  const size_t index = carrier_index + 1 + k;
  // (refusals after S inside the carrier block -- the trip is owed, NdpOclGRefuseIn)
  if (index >= s.cur.end) return NdpOclGRefuseIn(kGxSpan);
  if (s.entries.size() >= kGEntriesMax) return NdpOclGRefuseIn(kGxBig);
  const NativeCommand& carrier = CmdC(carrier_index);
  if (k == 0) {
    // (the head that drew them is the last command at its own hook, at / after S: a run never enters a span from
    // before its start -- 7a keeps the opener out of earlier runs, GWalkSpanStop the span start on walk-sample frames;
    // `before` = that head lies before the sample's first opener)
    s.wc.Carrier(s.head_idx, carrier_index, proven, s.cur.opener);
    // kNcAfRec: the proven natives whose record window the worker wrote from the shifted bank (kFlagNcShift) read it
    for (uint32_t j = 0; j < proven && carrier.quest_ndp_first + j < g_ndp_frame_draws.size(); ++j)
      if (g_ndp_frame_draws[carrier.quest_ndp_first + j].flags & kFlagNcShift) ++s.wc.ncaf_live;
  }
  if (mirror_target && !GReplayTargetSame(s.head_target, *mirror_target)) ++g_ndp_goclr.tgt_b;
  if (!mirror_target || !GMember(s.head_target, s.real_rt, s.real_ds) ||
      !GMember(*mirror_target, s.real_rt, s.real_ds))
    return NdpOclGRefuseIn(kGxMember);
  NdOgEntry& e = s.entries.emplace_back();
  e.index = index;
  e.target = *mirror_target;
  e.count = 1;
  e.recorded = true;
  s.walked.push_back(index);
  // its roles: walk-drawn, behind a head before the sample's first opener (GWalkCov's `before` rule), read from a
  // shifted record (kNcAfRec live)
  // (and the head / carrier, for kGvrMulti -- GVisMarkMulti before B)
  if (GVisNat* n = GVisNatEntry(s.nat, index)) {
    n->flags |= kGvrWalk;
    if (s.head_idx < s.cur.opener) n->flags |= kGvrBefore;
    if (carrier.quest_ndp_first + k < g_ndp_frame_draws.size() &&
        (g_ndp_frame_draws[carrier.quest_ndp_first + k].flags & kFlagNcShift))
      n->flags |= kGvrNcLive;
    n->head = s.head_idx;
    n->carrier = carrier_index;
  }
  // ocl_nc 0's walk drop: the walk-drawn native with the most indices
  if (s.ctl_req == kGcDrop && !s.ctl_all && carrier.quest_ndp_first + k < g_ndp_frame_draws.size()) {
    const uint32_t count = g_ndp_frame_draws[carrier.quest_ndp_first + k].count;
    if (count > s.wbest_count) {
      s.wbest_count = count;
      s.wbest = index;
    }
  }
}

// the bulk skip (gta4_quest_c_g bit 8) passed `n` members from `first` (each through NdAfHeadSkip: their entries are
// noted there); counted when the open sample's span holds them.
// SDC (gta4_quest_sdc_ocl 1): native `k` of a sampled carrier was drawn by an SDC head run -- a NATIVE head's merged
// segment (quest/sdc/sdc_memo.inc SdcSoloBefore, gta4_quest_sdc 524288), not an expanded head's walk -- so it reached
// no draw hook either. As NdpOclGNoteWalked: an entry at its mirror's index that B replays with the mirror's own
// target; A drew it with the native head's target `a_target` (the head's view), so a mirror target unlike it counts
// tgt_b (must 0) and both must pass O-G's member predicate. The walk coverage book (s.wc: the expanded head's) is not
// touched: these are counted by the sdc-solo line's mirror_runs.
void Gta4NativeGraphicsSystem::NdpOclGNoteRunMember(size_t carrier_index, uint32_t k,
                                                    const NativeRenderingTarget& a_target,
                                                    const NativeRenderingTarget* mirror_target) {
  using namespace quest_ndp;
  NdpOclG& s = *ndp_oclg_;
  if (s.phase != NdpOclG::Phase::kIn || carrier_index < s.lo || carrier_index >= s.cur.end) return;
  const size_t index = carrier_index + 1 + k;
  if (index >= s.cur.end) return NdpOclGRefuseIn(kGxSpan);
  if (s.entries.size() >= kGEntriesMax) return NdpOclGRefuseIn(kGxBig);
  if (mirror_target && !GReplayTargetSame(a_target, *mirror_target)) ++g_ndp_goclr.tgt_b;
  if (!mirror_target || !GMember(a_target, s.real_rt, s.real_ds) || !GMember(*mirror_target, s.real_rt, s.real_ds))
    return NdpOclGRefuseIn(kGxMember);
  NdOgEntry& e = s.entries.emplace_back();
  e.index = index;
  e.target = *mirror_target;
  e.count = 1;
  e.recorded = true;
  s.walked.push_back(index);
  if (GVisNat* n = GVisNatEntry(s.nat, index)) n->flags |= kGvrWalk;
}

void Gta4NativeGraphicsSystem::NdpOclGNoteBulk(size_t first, size_t n) {
  NdpOclG& s = *ndp_oclg_;
  if (s.phase != NdpOclG::Phase::kIn || first < s.lo || first >= s.cur.end) return;
  s.wc.wbulk += uint32_t(n);
}

// A sampled G carrier's first visit (graphics_system.cpp, before the identity arm's skip): the sample's composition, the
// drop control's mirrors (B-only) and, production arm, NC-T's eligible natives (textured, a holder source with inputs
// other than the opener's, not depth-pure: quest_ndp::NctEligible, the atlas rule).
// `proven` = the natives a head's walk drew before this visit. They never pass the carrier walk's NC-T hook (their
// binding is the walk's view, NdpBindSourceOf), so only natives from `proven` on can be NC-T eligible / injected
// (before, every eligible native was counted injected: nct_inj and the >= 3 rule over-counted). The drop control
// collects every native here (B leaves the mirrors out whoever drew them in A); at V a sample holding walk-drawn
// natives leaves out only those (quest_ndp::GDropSet) -- a walk drop sample (wdrop) whose DIFF can only be theirs.
void Gta4NativeGraphicsSystem::NdpOclGCarrier(const NativeCommand& carrier, size_t carrier_index, uint32_t alt,
                                              uint32_t proven) {
  using namespace quest_ndp;
  NdpOclG& s = *ndp_oclg_;
  if (s.phase != NdpOclG::Phase::kIn || carrier_index < s.lo || carrier_index >= s.cur.end) return;
  const uint32_t first = carrier.quest_ndp_first, count = carrier.quest_ndp_count;
  ++s.carriers;
  // (the group opener's entry: a native's target is compared with it, tgt_x)
  s.group_ok = !s.entries.empty() && s.entries.back().index + 1 == carrier_index;
  if (s.group_ok) s.group_target = s.entries.back().target;
  s.natives += count;
  // the natives' mirrors, ascending (carriers in index order): B's native entries, their roles
  for (uint32_t i = 0; i < count; ++i) s.nat.push_back({carrier_index + 1 + i, kGvrNative});
  // RC-P1 plan 4 (per-path data): production arm, each native's new-path kind -- RC-P1: alias, its binding source an
  // aliased slot (NdpP1AliasOf); the kNcGNew victims' pool. The identity arm draws the mirrors: none.
  if (ndp_p1_pft_ && alt) [[unlikely]]
    for (uint32_t i = 0; i < count && first + i < g_ndp_frame_draws.size(); ++i) {
      const uint8_t kinds = NewKindBits(false, false, NdpP1AliasOf(first + i));
      if (!kinds) continue;
      if (GVisNat* n = GVisNatEntry(s.nat, carrier_index + 1 + i)) n->kind = kinds;
      s.newnat.push_back({carrier_index + 1 + i, kinds, g_ndp_frame_draws[first + i].count});
    }
  if (s.carriers == 1) s.odd = (carrier.quest_ndp_flags & kNdpCarrierOdd) != 0;
  const NativeCommand* const opener = carrier_index ? &CmdC(carrier_index - 1) : nullptr;
  std::vector<NctCand> cands(count);
  for (uint32_t i = 0; i < count && first + i < g_ndp_frame_draws.size(); ++i) {
    const NdpDraw& d = g_ndp_frame_draws[first + i];
    if (d.ps) s.ps = true;
    if (d.flags & kFlagTexBind) s.tex = true;
    if (s.ctl_req != kGcDrop) continue;
    if (!s.ctl_all && d.count > s.drop_best_count) {
      s.drop_best_count = d.count;
      s.drop_best = carrier_index + 1 + i;
    }
    if (s.ctl_all) s.drop.push_back(carrier_index + 1 + i);
    if (i < proven) continue;  // (drawn by a walk -- never through the NC-T hook)
    if (!alt || !s.nct_on || !opener || !(d.flags & kFlagTexBind)) continue;  // (NC-T: the production path only)
    bool none = false;
    const NativeCommand* const src = NdpBindSourceOf(first + i, none);
    NctCand& c = cands[i];
    c.tex_bind = true;
    c.holder = src && !none;
    c.same = c.holder && src->used_texture_mask == opener->used_texture_mask &&
             uint64_t(src->quest_draw_key.texset) == uint64_t(opener->quest_draw_key.texset) &&
             src->texture_inputs_signature == opener->texture_inputs_signature;
    c.pure = NdpPsDepthPure(d.ps);
    c.count = d.count;
  }
  if (s.ctl_req != kGcDrop || !alt || !s.nct_on) return;
  // NC-T: this carrier's eligible natives (all with ocl_nc 1; the sample's first eligible victim with 0)
  uint32_t el = 0;
  for (uint32_t i = 0; i < count; ++i)
    if (NctEligible(cands[i].tex_bind, cands[i].holder, cands[i].same, cands[i].pure)) ++el;
  s.nct_el += el;
  if (!el || (!s.ctl_all && s.ctl == kGcNct)) return;
  s.nct_carrier = carrier_index;
  s.nct_elig.assign(count, 0);
  for (uint32_t i = 0; i < count; ++i)
    s.nct_elig[i] = NctEligible(cands[i].tex_bind, cands[i].holder, cands[i].same, cands[i].pure) ? 1 : 0;
  s.nct_victim = s.ctl_all ? kNcVictimAll : NctVictim(cands, count);
  s.ctl = kGcNct;
  s.nct_inj += s.ctl_all ? el : 1u;
  // the injected natives (NdpOclGNctHit's rule): the NC-T sample's victims, queried in B
  for (uint32_t i = 0; i < count; ++i)
    if (NctHit(i, s.nct_victim, s.nct_elig[i] != 0))
      if (uint8_t* f = GVisNatFind(s.nat, carrier_index + 1 + i)) *f |= kGvrNct;
}

// The carrier walk, production arm: native k of `carrier_index` takes the opener's binding fields (NC-T).
bool Gta4NativeGraphicsSystem::NdpOclGNctHit(size_t carrier_index, uint32_t k) const {
  const NdpOclG& s = *ndp_oclg_;
  if (s.phase != NdpOclG::Phase::kIn || s.ctl != quest_ndp::kGcNct || s.nct_carrier != carrier_index) return false;
  return quest_ndp::NctHit(k, s.nct_victim, k < s.nct_elig.size() && s.nct_elig[k]);
}

// V's view of one command of the span.
uint8_t Gta4NativeGraphicsSystem::NdpOclGKindOf(size_t i) const { return NdpOclGKindOfCmd(CmdC(i)); }
uint8_t Gta4NativeGraphicsSystem::NdpOclGKindOfCmd(const NativeCommand& c) {
  using namespace quest_ndp;
  if (c.type == CommandType::kDrawIndexedPrimitive || c.type == CommandType::kDrawPrimitive ||
      c.type == CommandType::kDrawPrimitiveUp)
    return kGkDraw;
  if (c.type == kQuestNdpCarrierCommand)
    return (c.quest_ndp_flags & (kNdpCarrierG | kNdpCarrierMirror)) == (kNdpCarrierG | kNdpCarrierMirror) ? kGkCarrier
                                                                                                        : kGkBreak;
  if (c.type == CommandType::kClear || c.type == CommandType::kResolve ||
      c.type == CommandType::kDepthSurfaceHandoff || c.type == CommandType::kPresent ||
      c.type == CommandType::kTextureLock || c.type == CommandType::kTemporalUpdate ||
      c.type == CommandType::kQueryTemporalUpscaler || c.type == CommandType::kDeviceCreated ||
      c.type == CommandType::kDeviceDestroyed)
    return kGkBreak;
  return kGkQuiet;
}

// The worker, at a G opener's decision (NdpLiveDecideG; the opener not retained yet: it will be
// assembly_frame_.size()): its writer predecessor's kind -- quest_ndp::GPredOf over the assembly frame with the rules
// of the recorder's span start (NdpOclGWalkLatch: V's kinds, the expansion mark, the opener's guest targets, the
// previous sample's span end, kGWalkBack), so `draw` here is exactly a span that opens before the opener on a walk
// frame.
uint8_t Gta4NativeGraphicsSystem::NdpOclGPredW() const {
  const size_t opener = assembly_frame_.size();
  size_t lo_bound = 0;
  for (const quest_ndp::GSample& g : g_ndp_asm_gs)
    if (g.end > lo_bound) lo_bound = g.end;
  if (opener < lo_bound) return quest_ndp::kGpNone;
  const NativePipelineState& op = pipeline_state_;
  return quest_ndp::GPredOf(
      opener, lo_bound, [&](size_t i) { return NdpOclGKindOfCmd(assembly_frame_[i]); },
      [&](size_t i) { return (assembly_frame_[i].quest_ndp_flags & kNdpCmdMirror) != 0; },
      [&](size_t i) {
        const auto& ps = assembly_frame_[i].pipeline_state;
        if (!ps || ps->depth_stencil.handle != op.depth_stencil.handle) return false;
        for (uint32_t k = 0; k < kRenderTargetCount; ++k)
          if (ps->render_targets[k].handle != op.render_targets[k].handle) return false;
        return true;
      },
      [&](size_t i) {
        const NativeCommand& c = assembly_frame_[i];
        return c.type == kQuestNdpCarrierCommand && (c.quest_ndp_flags & kNdpCarrierG) != 0;
      });
}

// NdOgReplayEntries' per-entry hook (vis), inside the replay's open scope right before the entry's Record*: B queries
// the entry when it is a native of the sample with the roles vis_want asks for (natives on a sample without a
// control, the victims of an NC-T / kNcAfRec sample); B2 queries every entry (each a drop victim). Record r takes
// indices GVisIndex(slot, r, 0 / 1): the left eye's query and the right eye's taped one (quest_stereo::
// NdQueryEyesBegin), or one multiview query over both views (it uses both indices); past kGVisMax: counted over.
void Gta4NativeGraphicsSystem::NdpOclGVisBegin(VkCommandBuffer command_buffer, size_t index) {
  using namespace quest_ndp;
  NdpOclG& s = *ndp_oclg_;
  s.vis_open = UINT32_MAX;
  const uint8_t* nf = GVisNatFind(s.nat, index);
  const uint8_t roles = nf ? *nf : 0;
  if (!s.vis_b2 && (!s.vis_want || (roles & s.vis_want) != s.vis_want)) return;
  if (s.vis.size() >= kGVisMax) {
    ++s.vis_over;
    return;
  }
  const uint32_t rec = uint32_t(s.vis.size());
  GVisRec& v = s.vis.emplace_back();
  v.flags = uint8_t(roles | (s.vis_b2 ? kGvrVictim : 0));
  if (const GVisNat* const ndp_rc_n = GVisNatEntry(s.nat, index)) v.kind = ndp_rc_n->kind;
  if (!s.vis_pool) {
    v.mode = kGvmRefused;  // (no pool: unknown)
    return;
  }
  const uint32_t left = GVisIndex(s.vis_slot, rec, 0), right = GVisIndex(s.vis_slot, rec, 1);
#if REX_PLATFORM_ANDROID
  v.mode = uint8_t(quest_stereo::NdQueryEyesBegin(command_buffer, s.vis_pool, left, right));
#else
  (void)right;
  v.mode = kGvmNone;
#endif
  if (v.mode == kGvmNone) {  // (not a recorded stereo frame: the plain left query)
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    vulkan_provider->vulkan_device()->functions().vkCmdBeginQuery(command_buffer, s.vis_pool, left, 0);
    v.mode = kGvmLeft;
    s.vis_open = rec | 0x80000000u;  // (bit 31: the renderer began it -- End ends it through dfn)
    return;
  }
  if (v.mode == kGvmTaped || v.mode == kGvmMv || v.mode == kGvmLeft) s.vis_open = rec;
}
// After the entry's Record* (still inside the scope): the query ends; `recorded` false = the draw was not recorded
// (its 0 would read as "no fragment": the record is unknown).
void Gta4NativeGraphicsSystem::NdpOclGVisEnd(VkCommandBuffer command_buffer, bool recorded) {
  using namespace quest_ndp;
  NdpOclG& s = *ndp_oclg_;
  if (s.vis_open == UINT32_MAX) return;
  const bool own = (s.vis_open & 0x80000000u) != 0;
  const uint32_t rec = s.vis_open & 0x7FFFFFFFu;
  s.vis_open = UINT32_MAX;
  GVisRec& v = s.vis[rec];
  v.recorded = recorded;
  const uint32_t left = GVisIndex(s.vis_slot, rec, 0), right = GVisIndex(s.vis_slot, rec, 1);
  if (own) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    vulkan_provider->vulkan_device()->functions().vkCmdEndQuery(command_buffer, s.vis_pool, left);
    return;
  }
#if REX_PLATFORM_ANDROID
  quest_stereo::NdQueryEyesEnd(command_buffer, s.vis_pool, left, right, v.mode);
#else
  (void)command_buffer;
  (void)right;
#endif
}
// B2 (NdpOclGV, a drop sample after the compare, outside any scope): the dropped entries (A's order, at most
// kGVisMax), each drawn alone over B's result into the twins (scratch after the compare: the next S re-seeds them) on
// the old path, each with its query. A victim that passes no fragment here is hidden behind / under every other draw
// of the span, or outside the eye -- dropping it cannot change the compared pixels (up to equal-depth ties and stencil
// writes on a failed depth test: counted na_diff when such a sample still DIFFs). The twins go to their attachment
// layouts and back to sampled (as the compare left them).
void Gta4NativeGraphicsSystem::NdpOclGVisVictims(VkCommandBuffer command_buffer, const std::vector<NdOgEntry>& victims) {
  NdpOclG& s = *ndp_oclg_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  const auto to = [&](nd_dr::Image& im, bool attach) {
    const VkImageLayout sampled = nd_dr::SampledLayout(im.aspect), att = nd_dr::AttachmentLayout(im);
    if (attach) {
      NdLaBarrier(dfn, command_buffer, im.image, im.aspect, sampled, att, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                  VK_ACCESS_SHADER_READ_BIT, nd_dr::AttachmentStages(im), nd_dr::AttachmentAccess(im));
    } else {
      NdLaBarrier(dfn, command_buffer, im.image, im.aspect, att, sampled, nd_dr::AttachmentStages(im),
                  nd_dr::AttachmentAccess(im), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    }
    im.layout = attach ? att : sampled;
  };
  for (nd_dr::Image& im : s.rt) to(im, true);
  to(s.ds, true);
  s.vis_b2 = true;
  NdDrHooks hooks;
  NdDrSuspendHooks(hooks);
  NdOgReplayEntries(command_buffer, s, victims, 0, true);
  NdDrRestoreHooks(hooks);
  s.vis_b2 = false;
  for (nd_dr::Image& im : s.rt) to(im, false);
  to(s.ds, false);
}

// V (the caller ended the scope): the refusals, B = the span on the old path into the twins, the compare, T1.
void Gta4NativeGraphicsSystem::NdpOclGV(VkCommandBuffer command_buffer) {
  using namespace quest_ndp;
  NdpOclG& s = *ndp_oclg_;
  // (every refusal below closes the trip T0 opened at S -- the seed and B, if recorded, are timed)
  const auto refuse = [&](uint8_t why) { NdpOclGTripClose(command_buffer, why); };
  // refused after S inside the span: the caller ended the scope -- the owed trip closes here
  if (s.phase == NdpOclG::Phase::kOwed) return refuse(s.owed);
  // a real image renamed between S and V (an R4 E1 / E2 or an R3 chain copy-on-write), or undefined
  for (uint32_t k = 0; k < 3; ++k) {
    if (s.real_rt[k]->resource.image != s.real_img[k] || s.real_rt[k]->layout == VK_IMAGE_LAYOUT_UNDEFINED)
      return refuse(kGxRename);
  }
  if (s.real_ds->resource.image != s.real_img[3] || s.real_ds->layout == VK_IMAGE_LAYOUT_UNDEFINED)
    return refuse(kGxRename);
  // proven A-full members left to skip after the span: A drew them (merged at their head) inside the span, B would not
  if (nd_af_mp_ && nd_af_mp_->head.skip.pending) return refuse(kGxLiveOut);
  // every draw of the span exactly once (a production native covers its mirror), no break
  std::vector<GCov> cov;
  cov.reserve(s.entries.size());
  for (const NdOgEntry& e : s.entries) cov.push_back({e.index, e.count, e.recorded});
  if (const uint8_t why = GSpanCover(s.lo, s.cur.end, [&](size_t i) { return NdpOclGKindOf(i); }, cov);
      why != kGxCount)
    return refuse(why);
  // B's entries: A's, the drop control's mirrors left out (B-only; only the walk-drawn natives' when the sample holds
  // any -- GDropSet; stage C's set otherwise)
  if (s.ctl == kGcDrop || (s.ctl_req == kGcDrop && s.ctl != kGcNct)) {
    s.ctl = kGcDrop;
    GDropSet(s.ctl_all, s.drop_best, s.wbest, s.walked, s.drop);
  }
  // RC-P1 plan 5 (kNcGNew): B leaves out the round robin's new-path native (its mirror); none: nc_none (a plain
  // sample from here)
  if (s.ctl == kGcNew) {
    const NewVictim nv = NewVictimOf(s.new_round++, s.newnat);
    s.drop.clear();
    if (nv.index != SIZE_MAX) {
      s.drop.push_back(nv.index);
      s.new_kind = nv.kind;
    } else {
      RcNewNone(g_ndp_rcgr, nv.turn);
    }
  }
  std::vector<NdOgEntry> b;
  b.reserve(s.entries.size());
  uint32_t dropped = 0, wdrop = 0;
  for (const NdOgEntry& e : s.entries) {
    if ((s.ctl == kGcDrop || s.ctl == kGcNew) && std::find(s.drop.begin(), s.drop.end(), e.index) != s.drop.end()) {  // [rc~] if (s.ctl == kGcDrop && std::find(s.drop.begin(), s.drop.end(), e.index) != s.drop.end()) {
      ++dropped;
      if (std::find(s.walked.begin(), s.walked.end(), e.index) != s.walked.end()) ++wdrop;
      continue;
    }
    b.push_back(e);
  }
  if (s.ctl == kGcDrop && !dropped) s.ctl = kGcNone;  // (nothing to drop: a plain sample)
  // (RC-P1: a kNcGNew victim not among the span's entries -- nothing dropped: nc_none, a plain sample)
  if (s.ctl == kGcNew && !dropped) {
    if (s.new_kind < kNkCount) RcNewNone(g_ndp_rcgr, s.new_kind);
    s.new_kind = kNkCount;
    s.ctl = kGcNone;
  }
  if (!NdOgEnsureCompare(s, {kNdpOclGTag, &NdpLog})) return refuse(kGxObjects);
  // what B queries: every native on a sample without a control (the floors), the victims of an NC-T / kNcAfRec
  // sample (B entries); a drop sample's victims are not in B -- B2 below
  GVisMarkMulti(s.nat);  // (a native of a multi-carrier walk, before B copies the roles)
  s.vis_want = GVisWantB(s.ctl);
  s.vis.clear();
  s.vis_over = 0;
  s.vis_b2 = false;
  NdDrHooks hooks;
  NdDrSuspendHooks(hooks);
  const uint64_t live_before_b = g_nd_af_live_members;
  const NdOgReplay rp = NdOgReplayEntries(command_buffer, s, b, 0, true);
  NdDrRestoreHooks(hooks);
  if (rp.failed) return refuse(kGxReplay);
  if (g_nd_af_live_members != live_before_b) return refuse(kGxReplay);  // (B must be the old path)
  if (!rp.heads) return refuse(kGxNoDraws);
#if REX_PLATFORM_ANDROID
  float right_offset[4], win_left[4], win_right[4];
  s.win = quest_stereo::NdEyeClipInfo(right_offset, win_left, win_right);
#else
  s.win = false;
#endif
  uint32_t eyes = 0;
  std::array<NdOgImg, 8> imgs{};
  if (!NdOgCompareDispatch(command_buffer, s, s.real_rt, s.real_ds, false, eyes, s.right_note, imgs))
    return refuse(kGxViews);
  NdOgCompareRestore(command_buffer, s, imgs, false);
  // B2: a drop sample's victims (A's dropped entries, A's order; the first kGVisMax), each alone over B's result --
  // the twins are scratch after the compare -- with its query; before T1 (timed with the sample)
  const uint32_t victims = (s.ctl == kGcDrop || s.ctl == kGcNew) ? dropped  // [rc~] const uint32_t victims = s.ctl == kGcDrop ? dropped
                           : GVisVictimFlags(s.ctl) ? GVisNatCount(s.nat, GVisVictimFlags(s.ctl))
                                                    : 0u;
  bool b2_timed = false;
  if (s.ctl == kGcDrop || s.ctl == kGcNew) {  // [rc~] if (s.ctl == kGcDrop) {
    std::vector<NdOgEntry> vict;
    for (const NdOgEntry& e : s.entries) {
      if (std::find(s.drop.begin(), s.drop.end(), e.index) == s.drop.end()) continue;
      if (vict.size() < kGVisMax) vict.push_back(e);
    }
    s.vis_over += dropped - uint32_t(vict.size());
    if (!vict.empty()) {
      // B2's share of the sample's GPU time: a timestamp before it, T1 after it
      if (s.b2_pool) {
        auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
        vp->vulkan_device()->functions().vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                                                             s.b2_pool, s.trip_slot);
        b2_timed = true;
      }
      NdpOclGVisVictims(command_buffer, vict);
    }
  }
  // (the compute pass ran in the frame's command buffer: the recorder binds everything again)
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  vulkan_provider->vulkan_device()->functions().vkCmdWriteTimestamp(
      command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.trip_pool, s.trip_slot * 2 + 1);
  s.eyes = eyes;
  s.px_expected = s.ds.width * s.ds.height;
  s.pending = true;
  s.trip_only = false;
  s.pending_slot = active_frame_slot_ & 1u;
  s.pending_frame = g_ndp_r_frame;
  s.p.alt = s.alt;
  s.p.carriers = s.carriers;
  s.p.natives = s.natives;
  s.p.nct_el = s.nct_el;
  s.p.nct_inj = s.ctl == kGcNct ? s.nct_inj : 0;
  s.p.heads = rp.heads;
  s.p.draws = rp.draws;
  s.p.scopes = rp.scopes;
  s.p.dropped = dropped;
  s.p.scope_bits = s.scope_bits;
  s.p.tgt_x = s.tgt_x;
  s.p.opener = s.cur.opener;
  s.p.end = s.cur.end;
  s.p.why = s.cur.why;
  s.p.pred = s.cur.pred;
  s.p.ctl = s.ctl;
  s.p.tex = s.tex;
  s.p.ps = s.ps;
  s.p.odd = s.odd;
  s.p.run = s.carriers >= 2;
  s.p.live = g_nd_af_live_members - s.live_members_at_s;
  s.p.wc = s.wc;
  s.p.wc.wdrop = GWalkDropOnly(dropped, wdrop) ? wdrop : 0;  // (every dropped mirror walk-drawn)
  s.p.early = s.lo < s.cur.opener;
  s.p.lo = s.lo;
  s.p.vis = s.vis;
  s.p.vis_over = s.vis_over;
  s.p.victims = victims;
  s.p.victim_flags = GVisVictimFlags(s.ctl);
  s.p.b2 = b2_timed;
  // (RC-P1: the victim's kind, the kinds the sample's natives hold)
  s.p.new_kind = s.ctl == kGcNew ? s.new_kind : uint8_t(kNkCount);
  s.p.kinds_in = 0;
  for (const GVisNat& n : s.nat) s.p.kinds_in |= n.kind;
  s.dispatched = true;
  s.phase = NdpOclG::Phase::kIdle;
  s.entries.clear();
  s.entry_open = false;
}

// NdOnSlotCompleted (nd_common.inc): the pending sample after its slot's fence -- the time trip, the per-eye verdict.
void Gta4NativeGraphicsSystem::NdpOclGOnSlotCompleted(uint32_t slot) {
  if (!ndp_oclg_) [[likely]] return;
  using namespace quest_ndp;
  NdpOclG& s = *ndp_oclg_;
  if (!s.pending) return;
  if (g_ndp_r_frame - s.pending_frame > 8) {  // the slot never completed
    s.pending = false;
    NdOgDropViews(s);
    // (a trip-only sample was already counted by its refusal: only its trip is lost)
    ++(s.trip_only ? g_ndp_goclr.trip_lost : g_ndp_goclr.skip[kGxLostRb]);
    s.trip_only = false;
    return;
  }
  // (a completion of this slot in the sample's own frame is the previous submission's)
  if (slot != s.pending_slot || g_ndp_r_frame == s.pending_frame || (!s.trip_only && !s.result.mapping)) return;
  s.pending = false;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  // the time trip: S .. V of this sample (L + R with the tape's deferral)
  uint64_t ts[2] = {};
  uint64_t gpu_ns = UINT64_MAX, b2_ns = UINT64_MAX;  // (this sample's S..T1 and B2..T1)
  if (s.trip_pool && vulkan_device->functions().vkGetQueryPoolResults(vulkan_device->device(), s.trip_pool, slot * 2, 2,
                                                                      sizeof(ts), ts, sizeof(uint64_t),
                                                                      VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
    const uint64_t ns = uint64_t(double((ts[1] - ts[0]) & s.ts_mask) * s.tick_ns);
    gpu_ns = ns;
    uint64_t tb2 = 0;
    if (!s.trip_only && s.p.b2 && s.b2_pool &&
        vulkan_device->functions().vkGetQueryPoolResults(vulkan_device->device(), s.b2_pool, slot, 1, sizeof(tb2),
                                                         &tb2, sizeof(uint64_t),
                                                         VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
      b2_ns = uint64_t(double((ts[1] - tb2) & s.ts_mask) * s.tick_ns);
    ++g_ndp_goclr.timed;
    g_ndp_goclr.gpu_max_us = std::max<uint64_t>(g_ndp_goclr.gpu_max_us, ns / 1000);
    if (ns > kGTripNs && !s.tripped) {
      s.tripped = true;
      g_ndp_goclr.tripped = true;
      NdpLog(fmt::format("GTA4C c1g-ocl TRIPPED: a sample took {:.2f} ms of GPU from S to V (> {:.1f} ms): the O-CL-G "
                         "pixel compare is off for this session",
                         ns * 1e-6, kGTripNs * 1e-6));
    }
  } else {
    ++g_ndp_goclr.trip_lost;
  }
  if (s.trip_only) {  // (refused after S -- the trip read, no verdict; counted by its refusal)
    s.trip_only = false;
    ++g_ndp_goclr.timed_b;
    NdOgDropViews(s);
    return;
  }
  if (!s.result_coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = s.result.memory;
    range.size = VK_WHOLE_SIZE;
    vulkan_device->functions().vkInvalidateMappedMemoryRanges(vulkan_device->device(), 1, &range);
  }
  ++s.samples;
  GOclR& r = g_ndp_goclr;
  const NdpOclG::Snap& p = s.p;
  std::array<GEye, 2> ev{kGeInvalid, kGeInvalid};
  std::array<std::array<uint32_t, 32>, 2> v{};
  for (uint32_t eye = 0; eye < 2; ++eye) {
    if (!(s.eyes & (1u << eye))) continue;
    std::memcpy(v[eye].data(), s.result.mapping + eye * kNdOgResultStride, sizeof(v[eye]));
    ev[eye] = GEyeVerdict(v[eye][6], s.px_expected, v[eye][5]);
  }
  const bool both = (s.eyes & 3u) == 3u;
  const GEye sv = GSampleVerdict(ev[0], ev[1], s.eyes);
  // the sample's visibility records (after the slot's fence; no wait -- an unavailable query is unknown)
  std::vector<GVisOut> vo(p.vis.size());
  if (!p.vis.empty() && s.vis_pool) {
    std::vector<uint64_t> q(p.vis.size() * 2 * kGVisPerRec, 0);  // per index: value, availability
    const VkResult vr = vulkan_device->functions().vkGetQueryPoolResults(
        vulkan_device->device(), s.vis_pool, GVisIndex(s.pending_slot, 0, 0), uint32_t(p.vis.size()) * kGVisPerRec,
        q.size() * sizeof(uint64_t), q.data(), 2 * sizeof(uint64_t),
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (vr == VK_SUCCESS || vr == VK_NOT_READY) {
      for (size_t i = 0; i < p.vis.size(); ++i)
        vo[i] = GVisRead(p.vis[i].mode, p.vis[i].recorded, q[4 * i], q[4 * i + 1] != 0, q[4 * i + 2], q[4 * i + 3] != 0);
    }
  }
  const GVisSum vs = GVisSummarise(p.vis, vo, p.natives, p.victim_flags, p.victims);
  const uint8_t vv = GVisVictims(vs);
  r.vis_q += p.vis.size();
  r.vis_over += p.vis_over;
  r.vis_lost += vs.lost;
  r.vis_left += vs.left;
  r.vis_mv += vs.mv;
  if (p.ctl == kGcDrop && gpu_ns != UINT64_MAX) {  // (the drop samples' trip margin, B2's share)
    r.drop_gpu_max_us = std::max<uint64_t>(r.drop_gpu_max_us, gpu_ns / 1000);
    if (b2_ns != UINT64_MAX) {
      ++r.b2_n;
      r.b2_max_us = std::max<uint64_t>(r.b2_max_us, b2_ns / 1000);
    }
  }
  // RC-P1: a control-free sample's visible natives per new-path kind (c1g-rc side=r px_vnat_* / px_nsmp)
  if (both && p.ctl == kGcNone && p.kinds_in) RcKindsPlain(g_ndp_rcgr, p.vis, vo, ev, p.kinds_in);
  if (!both) {
    ++r.skip[kGxMono];  // (never a both-eye verdict: no right-eye twin views)
  } else if (p.ctl == kGcNone) {
    for (uint32_t eye = 0; eye < 2; ++eye) {
      ++r.px_n[eye];
      if (ev[eye] == kGeExact) {
        ++r.px_exact[eye];
        r.px_nat[eye] += p.natives;
        if (p.natives) ++r.px_nat_samples[eye];
        if (p.wc.wnat) {  // (natives a walk drew in a head's merged segment, compared with B's mirrors)
          ++r.px_wsamp[eye];
          r.px_wnat[eye] += p.wc.wnat;
        }
        // of those, the natives that passed fragments in this eye (the floors count these)
        r.px_vnat[eye] += vs.nat_vis[eye];
        if (vs.nat_vis[eye]) ++r.px_vsamp[eye];
        r.px_vunk[eye] += vs.nat_unk[eye];
        if (vs.wnat_vis[eye]) {
          ++r.px_wvsamp[eye];
          r.px_wvnat[eye] += vs.wnat_vis[eye];
        }
      } else if (ev[eye] == kGeDiff) {
        ++r.px_diff[eye];
      } else {
        ++r.px_inv[eye];
      }
    }
    if (p.run) ++r.px_run;
    if (p.tex) ++r.px_tex;
    if (p.ps) ++r.px_ps;
    if (p.odd) ++r.px_odd;
    if (p.live) ++r.px_live;
    r.tgt_x += p.tgt_x;
    if (sv == kGeExact && p.wc.wnat) {  // (both eyes exact)
      if (p.wc.before) ++r.px_wbefore;
      if (p.wc.multi) ++r.px_wmc;
      if (p.wc.wbulk) ++r.px_wbulk;
      if (vs.wbefore) ++r.px_wvbefore;           // (a visible native of a walk headed before the opener)
      if (p.wc.multi && vs.wmc) ++r.px_wvmc;  // (a visible native OF a multi-carrier walk)
    }
    if (sv == kGeExact && p.early) ++r.px_early;
  } else if (p.ctl == kGcDrop) {
    ++r.drop_n;
    (sv == kGeExact ? r.drop_pass : sv == kGeDiff ? r.drop_diff : r.drop_inv)++;
    r.drop_v.Add(sv, vv);  // (judged only with a visible victim; all hidden = nc_na, never a PASS)
    if (p.wc.wdrop && sv != kGeInvalid) {  // (B left out only walk-drawn natives' mirrors)
      ++r.wdrop_n;
      (sv == kGeExact ? r.wdrop_pass : r.wdrop_diff)++;
      r.wdrop_v.Add(sv, vv);
    }
  } else if (p.ctl == kGcNct) {
    ++r.nct_n;
    r.nct_el += p.nct_el;
    r.nct_inj += p.nct_inj;
    (sv == kGeExact ? r.nct_pass : sv == kGeDiff ? r.nct_diff : r.nct_inv)++;
    if (sv == kGeDiff && !p.odd) ++r.nct_even_diff;
    if (p.nct_inj >= kGNctMinInj && sv != kGeInvalid) {
      ++r.nct3_n;
      if (sv == kGeDiff) ++r.nct3_diff;
      r.nct3_v.Add(sv, vv);  // (the injected natives' visibility in B)
    }
  // RC-P1: a kNcGNew sample, per eye by its victim's visibility (c1g-rc side=r new7_*)
  } else if (p.ctl == kGcNew) {
    RcNewSample(g_ndp_rcgr, p.new_kind, p.vis, vo, p.victims, ev);
  } else {
    // kNcAfRec: a kSlowG native never reads its window (S2a: every sample vacuous); a native a walk drew in a head's
    // merged segment reads its record window -- a sample with such a native whose record the worker wrote shifted
    // (kFlagNcShift) is live: the pixel rule (>= 99 % DIFF) judges these, a DIFF on a vacuous one fails
    ++r.ncaf_n;
    (sv == kGeExact ? r.ncaf_pass : sv == kGeDiff ? r.ncaf_diff : r.ncaf_inv)++;
    if (p.wc.ncaf_live && sv != kGeInvalid) {
      ++r.ncaf_live_n;
      (sv == kGeExact ? r.ncaf_live_pass : r.ncaf_live_diff)++;
      r.ncaf_v.Add(sv, vv);  // (the shifted walk-drawn natives' visibility in B)
    } else if (!p.wc.ncaf_live) {
      ++r.ncaf_vac;
    }
  }
  static constexpr const char* kClass[5] = {"rt0", "rt1", "rt2", "depth", "stencil"};
  const auto xy = [](uint32_t key) {
    return key == 0xFFFFFFFFu ? std::string("-") : fmt::format("{},{}", key & 0xFFFFu, key >> 16);
  };
  for (uint32_t eye = 0; eye < 2; ++eye) {
    if (!(s.eyes & (1u << eye))) continue;
    const auto& w = v[eye];
    std::string first;
    for (uint32_t c = 0; c < 5; ++c) {
      if (w[7 + c] == 0xFFFFFFFFu) continue;
      first += fmt::format("{}{}:{}", first.empty() ? "" : ";", kClass[c], xy(w[7 + c]));
    }
    NdpLog(fmt::format(
        "GTA4C c1g-ocl side=px n={} f={} eye={} alt={} ctl={} span={}..{} opener={} whead={} okind={} pred={} "
        "carriers={} natives={} heads={} draws={} "
        "scopes={} dropped={} nct_inj={} tex={} ps={} odd={} live={} tgt_x={} wnat={} wcar={} wbefore={} wmc={} "
        "wbulk={} wdrop={} ncaf_live={} early={} vq={} vnat={} vunk={} vover={} vict={} vict_vis={} vict_hid={} "
        "victims={} gpu_us={} b2_us={} px={}/{} diff_rt0={} diff_rt1={} "
        "diff_rt2={} diff_depth={} diff_stencil={} diff_any={} first={} bbox={} vrs={} win={} verdict={}{}",
        s.samples, s.pending_frame, eye ? "R" : "L", p.alt, kNdpOclGCtlNames[p.ctl],
        p.lo, p.end, p.opener,
        p.wc.first_head == SIZE_MAX ? std::string("-") : std::to_string(p.wc.first_head),
        p.why < quest_ndp::kLgGCount ? quest_ndp::kLgGNames[p.why] : "-",
        p.pred < quest_ndp::kGpCount ? quest_ndp::kGpNames[p.pred] : "-", p.carriers, p.natives,
        p.heads, p.draws, p.scopes, p.dropped, p.nct_inj, p.tex ? 1 : 0,
        p.ps ? 1 : 0, p.odd ? 1 : 0, p.live, p.tgt_x, p.wc.wnat, p.wc.wcar, p.wc.before ? 1 : 0, p.wc.multi ? 1 : 0,
        p.wc.wbulk, p.wc.wdrop, p.wc.ncaf_live, p.early ? 1 : 0, p.vis.size(), vs.nat_vis[eye], vs.nat_unk[eye],
        p.vis_over, vs.vict, vs.vict_vis, vs.vict_invis,
        !p.victim_flags          ? "-"
        : vv == kGvVisible       ? "visible"
        : vv == kGvInvisible     ? "hidden"
                                 : "unknown",
        gpu_ns == UINT64_MAX ? std::string("-") : std::to_string(gpu_ns / 1000),
        b2_ns == UINT64_MAX ? std::string("-") : std::to_string(b2_ns / 1000), w[6], s.px_expected, w[0], w[1], w[2],
        w[3], w[4], w[5],
        first.empty() ? "-" : first,
        ev[eye] == kGeExact ? std::string("-") : fmt::format("{},{},{},{}", w[13], w[14], w[15], w[16]),
        (p.scope_bits >> 8) & 0xFFu, s.win ? 1 : 0,
        ev[eye] == kGeExact ? "exact" : ev[eye] == kGeDiff ? "DIFF" : "INVALID",
        eye == 0 ? s.right_note : std::string()));
  }
  NdOgDropViews(s);
}

// NdpLiveRelease (device teardown): the twins, the compare objects, the trip pool.
void Gta4NativeGraphicsSystem::NdpOclGRelease() {
  ndp_oclg_on_ = false;
  if (!ndp_oclg_) return;
  NdpOclG& s = *ndp_oclg_;
  NdOgDropViews(s);
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  for (nd_dr::Image& image : s.rt) nd_dr::DestroyImage(vulkan_device, image);
  nd_dr::DestroyImage(vulkan_device, s.ds);
  if (vulkan_device) {
    const auto& dfn = vulkan_device->functions();
    const VkDevice device = vulkan_device->device();
    if (s.pipeline) dfn.vkDestroyPipeline(device, s.pipeline, nullptr);
    if (s.pipeline_layout) dfn.vkDestroyPipelineLayout(device, s.pipeline_layout, nullptr);
    if (s.sampler) dfn.vkDestroySampler(device, s.sampler, nullptr);
    if (s.pool) dfn.vkDestroyDescriptorPool(device, s.pool, nullptr);
    if (s.set_layout) dfn.vkDestroyDescriptorSetLayout(device, s.set_layout, nullptr);
    if (s.trip_pool) dfn.vkDestroyQueryPool(device, s.trip_pool, nullptr);
    if (s.vis_pool) dfn.vkDestroyQueryPool(device, s.vis_pool, nullptr);
    if (s.b2_pool) dfn.vkDestroyQueryPool(device, s.b2_pool, nullptr);
  }
  if (s.result.buffer) DestroyNativeUploadBuffer(s.result);
  ndp_oclg_.reset();
}
