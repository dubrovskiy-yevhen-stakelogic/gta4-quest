// R7 v2 A-full earlier: the HEAD ISSUE of the live run path (gta4_quest_nd_runs_lean bit 64 "issue
// at the head with merged_up_until"). Part of quest/deferred (included by graphics_system.cpp inside
// rex::graphics::gta4_native after nd_og_oracle.inc: the loop-top skip appends O-G block entries).
// The std-only walk, skip machine, feed key and vertex-cache predicate are nd_af_head.h (host test
// nd_af_head_tests.cpp). Off (bit 64 clear, the default): NdAfLiveDraw tests one bit and nothing
// below runs.
//
// WHY. The frame is co-limited by the recorder:
// the GPU savings (-2..-2.5 ms) turn into fps only when its CPU drops. The live and lean paths still
// record every member (the whole record-loop iteration, NdBeforeDraw, BindCommonDrawState, uploads,
// the shared key, the tape), ~750 members a frame at ~8 us each.
//
// WHAT. At the run head's hook (NdAfLiveDraw, the head accepted by NdAfLiveAccept, its own binds
// emitted), NdAfHeadIssue walks the predicted members in title order (nd_af_head.h NdAfHeadWalk)
// and PROVES each from data that exists before it is recorded (NdAfHeadProve):
//   * its command: an uncapped uint16 triangle list without restart inside its index buffer, no
//     isolating flag (temporal / fire / bulb / phone / tv trace, a light trace or role, a water
//     PS: no occlusion query can count it), bindings prepared, no failed texture, the head's
//     descriptor page, the active descriptor copy (and the paging epoch), constant banks present
//     -- BindCommonDrawState's rejections, so the old path would have drawn it;
//   * its stock pipeline (GetOrCreateDrawPipeline, the same call RecordIndexedPrimitive makes)
//     is the head's: the run's member pipeline applies;
//   * exactly the head's vertex stream (QuestRequiredVertexStreams) and ID binding, a stream
//     resource;
//   * its feed key (nd_af_head.h NdAfMemberKeyOf -- the very function NdAfBlockNoteSources uses;
//     the vertex-cache flag from the same predicate and the range's state) is in the block
//     cache (NdAfPositionOfKey: continuing the previous member's block, else the newest entry),
//     with the draw's index count, a stride and a live allocation;
//   * its window slot (the prediction's, written by the worker) continues the previous one and
//     lies in the ring;
//   * its stencil state (SelectNativeStencilMaskRef, as BindCommonDrawState computes it) is
//     representable; the segment carries it;
//   * its L_sh registers (as NdAfLiveAccept: bit 4 observe-mode BuildSharedConstantKey +
//     NdAfLshBytes, else the full fill NdAfRunsShared; the descriptor and sampler indices
//     PrepareFrameTextures assigned before recording, the LOD biases of its key) are written into
//     its record now.
// The S10 blocker ("at the head the later members' textures and descriptor indices do not exist
// yet") does not hold for the indexed backend: PrepareFrameTextures assigns every command's
// texture / sampler indices (and stages its images for the flight) before the first command is
// recorded; the head issue is off for the cached backend.
// A member that is not proven, and any command between two members other than a render phase
// marker, ends the proven prefix: that member and everything after it is recorded by the old path
// (exact fallback, only proven members are merged). No member proven: no head issue, the run stays
// open for the earlier path. Otherwise:
//   1. per proven member, the side effects its bind would have had, batched before the merged
//      draw: quest_stereo::NoteSampledViews (dead-scope consumption, flow, multiview, the tape's
//      taints) and NoteDrawShader, QuestLeanStatsOnRecorderBind (stats mode),
//      ObserveNativeGpuProfileDraw (GPU profile draw keys);
//   2. NdAfLiveIssue(kNdAfIssueHead): head + proven members, one issue (segments as before; the
//      head's push constants and set 2 offsets -- registers outside the record are the head's by the
//      link);
//   3. the title-order feed's run (it started at this head) ends here (kNdAfEndHead: S9 does not
//      compare it; its members are never fed);
//   4. the record loop's top skips each proven member (NdAfLiveLoopTop -> NdAfHeadSkip): no
//      record-loop iteration at all (graphics_system.cpp also advances the GPU profile's
//      attribution observation index). Per skipped member only: an O-G block entry (count 1,
//      recorded) when an O-G block is open -- so the live oracle's replay B records it the old
//      way --, the R0 stats scope's draw count. A marker between members is recorded as usual. A
//      command the walk did not allow (never, by construction) is counted `lost` and logged; the
//      remaining members are then recorded by the old path (drawn twice: visible, not silent).
// Not done for skipped members (and why it is safe): NdBeforeDraw (R7 / E9 / E8 / gcull probes --
// live is off on their frames, gcull gates the head issue --; the feed -- ended at the head --;
// stats -- counted above), the uploads of its VB / IB (the merged draw reads the block; a buffer
// not drawn this frame needs no upload, its validation runs when it is drawn again), descriptor
// work (none in the indexed backend), queries (members never carry one), the census (off on
// census frames), the per-draw diagnostics (live is off on diagnostic frames, g_nd_r3.old_path).
// Also not done: the record loop's per-draw ClaimSurfaceContent (kDrawColor / kDrawDepth /
// kDrawStencil, a write serial each). The head made the same claims on the same surfaces (one
// target, one fixed state by the link) and only markers lie between, so nothing reads a serial in
// between; what differs is the serial count and the placement owner's provenance (command index /
// render phase: diagnostics only). R3 chain hooks keyed on a command (NdR3ChainDue) lie after the
// G-buffer except debt (e)'s e_next: gated (NdAfHeadIssue).
// Gates (nd_af_head.h NdAfHeadGate): bit 64, a live (not replay) run, not a census / gcull frame,
// no debug draw drop; the indexed descriptor backend; not while R3 chain debt (e) awaits its e_next
// (nd_r3_chain_frame_ bit 8: that command may be a member).
// Counters: `af-head` line next to af-member (every 300 frames): heads, gated, fallback, runs_pf,
// members_pf, skipped_pf, markers_pf, og_entries, cut=<why:n> (nd_af_head.h kNdAfHeadWhyNames),
// lost (session). CPU buckets (nd_af_cpu.inc): head (> head_prove > head_pipe), head_skip.

namespace {
// Lean bit 256 (nd_af_lite.inc): the frame index of the member NdAfHeadProve proves (set by
// NdAfHeadIssue's walk right before each call; SIZE_MAX outside it).
size_t g_nd_af_head_prove_index = SIZE_MAX;
bool g_nd_af_head_facts_ok = false;  // the facts cache holds this head's target (set per walk)

// log only, no behaviour change: on frames with accepted F2 records, every NdAfHeadProve call of a walk is
// classified as F3 would serve it -- fallback (index / need bits / edited) or served; served VcIndep members by
// their range state; the pipeline check's outcome against the template ids (equal to the head's, and a 4-entry
// per-walk memo seeded with the head's id and fed with members whose check passed). Line `m46-f30` every 300 such
// frames (NdRec1EndFrame).
struct NdF30Census {
  bool on = false;          // gta4_quest_m46_f3_census, latched per recorded frame (NdRec1RecLatch)
  uint8_t pipe_stage = 0;   // NdAfHeadProve: 0 no pipeline check, 1 checked (another pipeline), 2 equal
  uint8_t memo_n = 0;
  uint32_t memo[4]{};       // the walk's simulated pipe memo (tmpl ids)
  uint32_t head_tmpl = 0;   // the head record's tmpl id (0 none)
  uint64_t frames = 0, walks = 0, calls = 0, served = 0, fb_index = 0, fb_need = 0, fb_edit = 0;
  uint64_t vci[4]{};        // served VcIndep members: range kReady / kUnusable / kPending / absent
  uint64_t pipe_calls = 0, pipe_eq = 0, tmpl_head = 0, memo_hit = 0, memo_wrong = 0, ceil = 0, no_tmpl = 0;
  uint64_t why_served[kNdAfHeadWhyCount]{};  // the old verdict of served members
} g_nd_f30;
}  // namespace

REXCVAR_DEFINE_BOOL(gta4_quest_m46_f3_census, false, "GTA IV/Graphics/Native Renderer",
                    "A5 F3-0: count how the head proof's members would be served from the F2 records (vc range "
                    "states, template / pipeline outcome) -- line m46-f30; needs gta4_quest_m46 3. Log only")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
// One NdAfHeadProve call of a walk on a census frame: `why` its verdict, g_nd_f30.pipe_stage its pipeline check.
// Templated on the command type (Gta4NativeGraphicsSystem::NativeCommand is nested).
template <typename Command>
void NdF30Note(const Command& c, size_t i, uint8_t why) {
  NdF30Census& z = g_nd_f30;
  ++z.calls;
  const NdF2State& f2 = g_nd_f2;
  if (i >= f2.n || !f2.recs1) {
    ++z.fb_index;
    return;
  }
  const NdDrawRec1& r = f2.recs1[i];
  constexpr uint32_t kNeed = kNdRec1Valid | kNdRec1Dip | kNdRec1Heavy | kNdRec1Placed | kNdRec1Fit;
  if ((r.bits & kNeed) != kNeed) {
    ++z.fb_need;
    return;
  }
  if (r.bits & kNdRec1Edited) {
    ++z.fb_edit;
    return;
  }
  ++z.served;
  ++z.why_served[why < kNdAfHeadWhyCount ? why : 0];
  if ((r.bits & kNdRec1VcIndep) && c.index_buffer) {
    uint32_t k = 3;
    const auto& ranges = c.index_buffer->vertex_cache_ranges;
    const auto found = ranges.find(uint64_t(r.start) << 32 | r.count);
    if (found != ranges.end() && found->second) {
      const int st = found->second->state.load(std::memory_order_acquire);
      k = st == NativeVertexCacheRange::kReady ? 0u : st == NativeVertexCacheRange::kUnusable ? 1u : 2u;
    }
    ++z.vci[k];
  }
  if (!z.pipe_stage) return;
  ++z.pipe_calls;
  const bool eq = z.pipe_stage == 2;
  if (eq) ++z.pipe_eq;
  if (!(r.bits & kNdRec1TmplOk) || !r.tmpl_id) {
    ++z.no_tmpl;
    return;
  }
  if (z.head_tmpl && r.tmpl_id == z.head_tmpl) ++z.tmpl_head;
  bool hit = false;
  for (uint32_t k = 0; k < z.memo_n; ++k) hit |= z.memo[k] == r.tmpl_id;
  if (hit) {
    ++z.memo_hit;
    if (!eq) ++z.memo_wrong;  // equal tmpl ids, another pipeline: the key misses an input (F3 design: ps_none)
  } else if (eq) {
    ++z.ceil;  // passed with an id the memo did not hold
    if (z.memo_n < 4) z.memo[z.memo_n++] = r.tmpl_id;
  }
}
}  // namespace

// RecordIndexedPrimitive -> NdAfLiveDraw, right after `head` opened a live run (accepted, its own
// binds emitted): true = the run was issued here with its proven members (the head's draw is part
// of it); false = no head issue (gated / nothing proven): the run stays open (path).
bool Gta4NativeGraphicsSystem::NdAfHeadIssue(VkCommandBuffer command_buffer, const NativeCommand& head,
                                             const NativeRenderingTarget& target, VkPipeline pipeline) {
  NdAfCpuScope timer(kAfcHead);
  NdAfMemberState& s = *nd_af_mp_;
  NdAfMemberState::Run& run = s.run;
  NdAfMemberState::Head& h = s.head;
  ++h.heads;
  // S3 E4 (quest/cpu/e4_templates.inc, gta4_quest_e4; log only): every head (issued or not) is a run record.
  if (g_e4) [[unlikely]] E4NoteHead(head, run);
  // R3 chain bit 8: debt (e) awaits its discharge and NdR3ChainDue pays it / takes the D4e sample
  // at e_next = the command AFTER the discharging scope's first command -- a member when that
  // command is a run head; a skipped member never reaches NdR3ChainDue. Until e_next passed (the
  // bit clears there) runs take the earlier path. (Off unless gta4_quest_nd_chain D4.)
  if (!NdAfHeadGate(g_nd_af_lean, run.replay, nd_census_frame_, nd_gc_frame_, g_quest_debug_draw.drop_active) ||
      (nd_r3_chain_frame_ & 8u) ||
      h.skip.pending || !nd_af_block_ || native_descriptor_backend_ != NativeDescriptorBackend::kIndexed ||
      !run.open || run.members.size() != 1 || run.predicted.size() < 2 || !run.entry || !run.entry->family) {
    ++h.gated;
    // quest/ndp/ndp_g_walk.inc: a prediction with native items whose head does not walk
    if (run.open && !run.predicted_nat.empty()) [[unlikely]] NdpWalkNoteNoWalk(quest_ndp::kGnGated);
    if (lane_m20_r_) [[unlikely]] LaneM20HeadGated(head);  // quest/lane/lane_m20.inc
    return false;
  }
  // The head's frame index (NdObserveCommand set it for this command).
  const size_t head_index = nd_e9_index_;
  if (head_index >= current_frame_.size() || Id(head_index) != &head) {
    ++h.gated;
    if (lane_m20_r_) [[unlikely]] LaneM20HeadGated(head);
    return false;
  }
  // a8f (gta4_quest_af_consolidate, nd_af_head.h "head-issue consolidation"; 0: none of this runs): the run id of
  // this G-class head (the feed's NdAfBlockFlush key: NdMix(core, head key); the feed holds only the head, noted ok)
  // and, when its last head issue was fragmented, the decline -- before the walk, so nothing is undone: the run stays
  // open for the earlier path (its members are fed) and the flush consolidates it.
  uint64_t consol_id = 0;
  bool consol_ok = false;
  if (g_nd_af_consol && !run.shadow && !run.refl && run.predicted_nat.empty()) [[unlikely]] {
    const NdAfBlockState& fb = *nd_af_block_;
    if (fb.run_active && fb.run_cls == kNdAfRunGbuf && fb.run.size() == 1 && fb.run[0].command == &head &&
        fb.run[0].why == kNdAfWhyOk) {
      consol_id = NdMix(fb.last.core, fb.run[0].key);
      consol_ok = true;
      const uint64_t frame = fb.cache.frame;
      if (h.consol_frame != frame) {
        h.consol_frame = frame;
        h.consol_now = 0;
      }
      const auto it = h.consol.find(consol_id);
      if (it != h.consol.end() && NdAfConsolDue(it->second, frame, g_nd_af_consol, h.consol_now)) {
        NdAfConsolDecline(it->second, frame);
        ++h.consol_now;
        ++h.consol_declined;
        nd_af_block_->force_consolidate = true;
        nd_af_block_->force_run_id = consol_id;
        return false;
      }
    }
  }
  const uint32_t predicted = uint32_t(run.predicted.size() - 1);
  const bool f30 = g_nd_f30.on && g_nd_f2.on;  // A5 F3-0 census (log only)
  if (f30) [[unlikely]] {
    NdF30Census& z = g_nd_f30;
    ++z.walks;
    z.memo_n = 0;
    z.head_tmpl = 0;
    if (head_index < g_nd_f2.n && g_nd_f2.recs1) {
      const NdDrawRec1& hr = g_nd_f2.recs1[head_index];
      if ((hr.bits & kNdRec1TmplOk) && hr.tmpl_id) z.memo[z.memo_n++] = z.head_tmpl = hr.tmpl_id;
    }
  }
  // Bit 256: the facts cache entries were taken under this target (checked once per walk).
  g_nd_af_head_facts_ok =
      (g_nd_af_lean & kNdAfLeanRLite) && g_nd_af_facts.key == NdAfTargetSig(target, true);
  // quest/ndp/ndp_g_walk.inc: a prediction with native items (a G walk frame) walks across the G carriers --
  // nd_af_head.h NdAfHeadWalkItems, each native proven on its view by NdAfHeadProveNative; the proven natives
  // become members of this head's merged segment and the carrier's skip entry carries their count. Without native
  // items (every value without 16384): NdAfHeadWalk exactly as before.
  std::vector<uint32_t> n_native;  // (S2: per proven index, the carrier's proven natives; empty: none)
  const NdAfHeadWalkResult w = run.predicted_nat.empty() ? NdAfHeadWalk(
      head_index, current_frame_.size(), predicted,
      [&](size_t i, uint32_t k) { return &current_frame_[i] == run.predicted[k + 1]; },
      [&](size_t i) {
        ND_CMD_TOUCH(kNdTouchWalkType);  // A5 (nd_rec1.h)
        return current_frame_[i].type == CommandType::kRenderPhaseMarker;
      },
      [&](size_t i, uint32_t) {
        g_nd_af_head_prove_index = i;
        const uint8_t why = NdAfHeadProve(View(i), head, target, pipeline);
        g_nd_af_head_prove_index = SIZE_MAX;
        if (f30) [[unlikely]] NdF30Note(Cmd(i), i, why);
        return why;
      }) : [&]() {
        NdpWalkBegin(head, target, pipeline);
        const std::vector<NdAfPredNative>& nat = run.predicted_nat;
        NdAfHeadWalkItemsResult wi = NdAfHeadWalkItems(
            head_index, current_frame_.size(), predicted,
            [&](size_t i, uint32_t k) -> uint8_t {
              if (&CmdC(i) != run.predicted[k + 1]) return kNdAfItemOther;
              const uint32_t sub = nat[k + 1].sub;
              return sub == UINT32_MAX ? kNdAfItemCommand : sub == 0 ? kNdAfItemCarrier : kNdAfItemOther;
            },
            [&](size_t i, uint32_t k) {
              uint32_t n = 0;
              while (k + 1 + n < run.predicted.size() && run.predicted[k + 1 + n] == &CmdC(i) &&
                     nat[k + 1 + n].sub == n)
                ++n;
              return n;
            },
            // (a production-arm mirrored expansion of an O-CL-G walk-sample frame passes like a marker -- the record
            // loop skips it before NdAfLiveLoopTop, so the skip machine never sees it)
            [&](size_t i) {
              return CmdC(i).type == CommandType::kRenderPhaseMarker || NdpWalkTransparent(i);
            },
            [&](size_t i, uint32_t) {
              g_nd_af_head_prove_index = i;
              const uint8_t why = NdAfHeadProve(CmdC(i), head, target, pipeline);
              g_nd_af_head_prove_index = SIZE_MAX;
              return why;
            },
            [&](size_t i, uint32_t k, uint32_t sub) {
              return NdAfHeadProveNative(i, sub, nat[k + 1].page, nat[k + 1].rest, head, target, pipeline);
            });
        NdpWalkEnd(head_index, wi.proven, wi.natives, wi.why, wi.stop_index, wi.stop_sub, wi.indices.data(),
                   wi.n_native.data(), wi.indices.size());
        NdAfHeadWalkResult r;
        r.proven = wi.proven;
        r.why = wi.why;
        r.markers = wi.markers;
        r.indices = std::move(wi.indices);
        if (wi.natives) n_native = std::move(wi.n_native);
        return r;
      }();
  ++h.why[w.why];
  // quest/lane/lane_m20.inc, bit 1, log only: the would-be tail's member causes, the simulated coverage
  // update of a G-buffer walk.
  if (lane_m20_r_) [[unlikely]]
    LaneM20HeadWalk(head, head_index, w.indices.data(), w.proven, w.why, !run.shadow && !run.refl);
  if (!w.proven) {
    ++h.fallback;  // the earlier path takes the run (it is still open, members accepted at their hooks)
    return false;
  }
  // S3 E4 (quest/cpu/e4_templates.inc, gta4_quest_e4; log only): the head was issued with these members.
  if (g_e4) [[unlikely]] E4NoteRun(run.members);
  // 1. The proven members' bind side effects, before the merged draw.
  for (size_t m = 1; m < run.members.size(); ++m) {
    // A proven G native's side effects from its copies (its view is gone). A walk frame is quiet (no stats mode, no GPU
    // profile: NdpWalkFrameLatch), so only the stereo tape's notes apply.
    if (run.members[m].native != UINT32_MAX) [[unlikely]] {
#if REX_PLATFORM_ANDROID
      const NdAfMemberState::NativeCopy& nc = run.native_copies[run.members[m].native];
      quest_stereo::NoteSampledViews(command_buffer, nc.views.data(), uint32_t(nc.views.size()));
      if (nc.ps) quest_stereo::NoteDrawShader(command_buffer, nc.ps->filename.c_str());
#endif
      continue;
    }
    const NativeCommand& c = *run.members[m].command;
    ND_CMD_TOUCH(kNdTouchIssue);  // A5 (nd_rec1.h)
#if REX_PLATFORM_ANDROID
    quest_stereo::NoteSampledViews(command_buffer, c.quest_sampled_views.data(),
                                   uint32_t(c.quest_sampled_views.size()));
    if (const NativeShader* ps = c.pipeline_state->pixel_shader_resource)
      quest_stereo::NoteDrawShader(command_buffer, ps->filename.c_str());
#endif
    if (quest_lean_recorder_mode_) QuestLeanStatsOnRecorderBind(c, pipeline, target);
    ObserveNativeGpuProfileDraw(c, pipeline, target.samples, 0, run.members[m].m.icount);
  }
  // 2. One issue: the head and its proven members (closes the run, resets the state cache).
  run.head = true;
  // (route profile), gta4_quest_af_scratch 1: the skipper's own lists lend their capacity (not
  // pending: gated above; nothing reads them until Start moves them back) instead of a fresh
  // `commands` and a copy of w.indices per head; 0 as before.
  std::vector<const void*> commands;
  std::vector<size_t> indices;
  if (g_nd_af_scratch) {
    commands = std::move(h.skip.commands);
    indices = std::move(h.skip.indices);
    commands.clear();
    indices.assign(w.indices.begin(), w.indices.end());
  } else {
    indices = w.indices;
  }
  commands.reserve(w.indices.size());
  for (const size_t i : w.indices) commands.push_back(Id(i));
  if (consol_ok) [[unlikely]] {  // a8f: this issue's block segments (head + proven members), before the issue closes the run
    if (h.consol.size() > kNdAfConsolMaxEntries) h.consol.clear();
    NdAfConsolEntry& e = h.consol[consol_id];
    e.frame = nd_af_block_->cache.frame;
    e.n = uint32_t(run.members.size());
    e.segments = NdAfHeadSegments(run.members.size(), [&run](size_t i) {
      return std::pair<uint64_t, uint32_t>(run.members[i].m.block, run.members[i].m.j);
    });
    ++h.consol_rec;
  }
  NdAfLiveIssue(command_buffer, kNdAfIssueHead);
  // 3. The feed's run ends at its head (its members are never fed; S9 skips the comparison).
  NdAfBlockEndRun(kNdAfEndHead);
  // 4. The record loop's top skips the proven members.
  h.shadow = run.shadow;  // The skipped members are shadow-atlas draws (stats class, O-SH entries)
  h.refl = run.refl;      // REFL: ... reflection-capture draws (stats class, O-RF entries)
  if (g_p5_frame) [[unlikely]] P5AfSkipMark(w.indices);  // S3 P5-1 (quest/cpu/p5_side.inc): the af_skip marks
  if (!n_native.empty()) [[unlikely]]  // Carrier entries carry their proven natives (NdAfHeadSkipCarrier)
    h.skip.Start(std::move(commands), std::move(indices), std::move(n_native));
  else
    h.skip.Start(std::move(commands), std::move(indices));
  nd_af_live_open_ = true;
  ++h.runs;
  h.members += w.proven;
  h.markers += w.markers;
  if (!run.shadow && !run.refl) {  // The G-buffer class (the S2 parity rule's base)
    ++h.runs_g;
    h.members_g += w.proven;
  }
  return true;
}

/// The other ways NdAfHeadProveImpl runs besides NdAfHeadProve's own call (ctx null: exactly the earlier proof, every
// side effect). ONE check sequence serves the command proof, the G native's proof on its record view
// (quest/ndp/ndp_g_walk.inc NdAfHeadProveNative) and the CPU twin's mirror side, so the twin compares NdAfHeadProve's
// own code on the mirrored expansion against the production proof of the view.
struct NdAfProveCtx {
  bool native = false;         // a G native's view: the checks only, L_sh source = one observe-mode key
                               // (NdSharedRest: the shared rest + the LOD bias bits); nothing written, no counter
  bool memo = false;           // native: the walk's pipe memo may serve the lookup (gta4_quest_c_g bit 4)
  bool bind_relaxed = false;   // the twin: descriptor page / copy / epoch recorded, not tested
  uint8_t* scratch = nullptr;  // a DRY command proof (the twin's mirror side): NdAfHeadProve's own L_sh path into this
                               // record window (kNdAfRingWindowBytes) instead of the ring; no counter, append, f30 note
  NdAfProveFields pf;          // out: the compared fields (`why` set by the caller)
  bool strict_bind = false;    // out: refused by the head page / copy / epoch tests (the ones bind_relaxed skips)
  uint32_t window = 0, q = 0;  // out: the member's predicted slot
  uint64_t rest = 0;           // out (native): the shared rest (link item 6)
  std::array<uint32_t, kShaderTextureCount> lod{};  // out (native): the LOD bias bits of its L_sh slots
};

// One predicted member at the head (title order, after the previous one was proven): kNdAfHeadOk
// = proven and appended to the open run (its L_sh written, its block touched), else why not.
uint8_t Gta4NativeGraphicsSystem::NdAfHeadProve(const NativeCommand& c, const NativeCommand& head,
                                                const NativeRenderingTarget& target, VkPipeline pipeline) {
  NdAfCpuScope timer(kAfcHeadProve);
  const uint8_t why = NdAfHeadProveImpl(c, head, target, pipeline, nullptr);
  // SDC SR1 step 1 (count only): a tagged static member the head could not prove, by reason.
  if (why != kNdAfHeadOk && c.quest_sdc_item) [[unlikely]] QuestSdcItemRefuse(c.quest_sdc_item, SdcItemFrame(), why);
  return why;
}

// The proof itself (factored out of NdAfHeadProve, unchanged for ctx null; `x`: NdAfProveCtx).
uint8_t Gta4NativeGraphicsSystem::NdAfHeadProveImpl(const NativeCommand& c, const NativeCommand& head,
                                                    const NativeRenderingTarget& target, VkPipeline pipeline,
                                                    NdAfProveCtx* x) {
  ND_CMD_TOUCH(kNdTouchProve);  // A5 (nd_rec1.h): the proof reads the member's command
  // prove_front = up to the member key (what F3 serves from records; head_pipe nested); cal_nest = an empty child
  // scope (one child's cost on its parent). Level 2 only. (the command proof's only.)
  NdAfCpuScope front_timer(x ? uint8_t(kAfcCount) : uint8_t(kAfcProveFront));
  if (!x) {
    { NdAfCpuScope cal_timer(kAfcCalNest); }
    g_nd_f30.pipe_stage = 0;
  }
  NdAfProveFields* const pf = x ? &x->pf : nullptr;
  NdAfMemberState& s = *nd_af_mp_;
  NdAfMemberState::Run& run = s.run;
  NdAfBlockState& b = *nd_af_block_;
  if (c.type != CommandType::kDrawIndexedPrimitive || !c.pipeline_state || !c.shader_state || !c.index_buffer ||
      c.bytes.size() < sizeof(DrawIndexedPrimitiveCommand) || run.members.empty())
    return kNdAfHeadDraw;
  // Nothing that isolates a draw or opens a query around it (fire: fire_trace; water: the PS).
  if (c.temporal_scene_binding || c.temporal_instance || c.fire_trace || c.bulb_trace || c.phone_trace ||
      c.tv_trace || c.light_trace_id || c.lighting.role != LightPassRole::kNone)
    return kNdAfHeadFlags;
  const NativeShader* ps = c.pipeline_state->pixel_shader_resource;
  if (ps && ps->water_surface) return kNdAfHeadFlags;
  if (pf) [[unlikely]] {
    pf->page = c.descriptor_page;
    pf->copy = c.descriptor_copy;
    pf->epoch = c.image_descriptor_epoch;
  }
  // BindCommonDrawState's rejections (the old path would not draw it).
  if (!c.bindings_prepared || c.failed_texture_mask) return kNdAfHeadBinding;
  if (!(x && x->bind_relaxed)) {
    if (c.descriptor_page != head.descriptor_page || c.descriptor_page >= native_descriptor_pages_.size() ||
        c.descriptor_copy != active_descriptor_copy_) {
      if (x) x->strict_bind = true;
      return kNdAfHeadBinding;
    }
    if (native_descriptor_paging_) {
      const NativeDescriptorPage& page = native_descriptor_pages_[c.descriptor_page];
      if (page.frame_epoch != c.image_descriptor_epoch ||
          c.descriptor_page % NativeFrameContextRing::kSlotCount != active_frame_slot_) {
        if (x) x->strict_bind = true;
        return kNdAfHeadBinding;
      }
    }
  }
  if (!c.shader_state->vertex_constants || !c.shader_state->pixel_constants ||
      c.shader_state->vertex_constants->byte_size != kVertexConstantsSize ||
      c.shader_state->pixel_constants->byte_size != kPixelConstantsSize)
    return kNdAfHeadBinding;
  DrawIndexedPrimitiveCommand draw{};
  std::memcpy(&draw, c.bytes.data(), sizeof(draw));
  if (draw.primitive_type != uint32_t(xenos::PrimitiveType::kTriangleList) || draw.primitive_restart_enabled ||
      !draw.index_count || (c.index_buffer->flags & kIndex32Flag) ||
      (uint64_t(draw.start_index) + draw.index_count) * sizeof(uint16_t) > c.index_buffer->payload.size())
    return kNdAfHeadDraw;
  {
    NdAfCpuScope pipe_timer(kAfcHeadPipe);
    if (!x) g_nd_f30.pipe_stage = 1;
    if (x && x->memo) [[unlikely]] {
      // S2 (gta4_quest_c_g bit 4, quest/ndp/ndp_g_walk.inc NdpWalkPipeEq): a key that returned the head's
      // pipeline in this walk skips the lookup (1 of 16 hits looked up again).
      if (!NdpWalkPipeEq(c, draw.primitive_type, target, pipeline)) return kNdAfHeadPipeline;
    } else if (GetOrCreateDrawPipeline(c, draw.primitive_type, target, 0, false) != pipeline) {
      return kNdAfHeadPipeline;
    }
    if (!x) g_nd_f30.pipe_stage = 2;
    if (pf) pf->pipe_eq = true;
  }
  std::array<bool, kVertexStreamCount> required{};
  if (!QuestRequiredVertexStreams(c, required)) return kNdAfHeadStream;
  uint32_t stream = UINT32_MAX, streams = 0;
  for (uint32_t i = 0; i < kVertexStreamCount; ++i) {
    if (!required[i]) continue;
    stream = i;
    ++streams;
  }
  if (streams != 1 || stream != run.stream || NdAfIdBindingOf(*c.pipeline_state) != run.id_binding)
    return kNdAfHeadStream;
  const auto& stream_state = c.pipeline_state->vertex_streams[stream];
  const auto& resource = c.vertex_buffers[stream];
  if (!stream_state.stride || !resource || stream_state.offset >= resource->payload.size()) return kNdAfHeadStream;
  // The feed key (NdAfBlockNoteSources): the vertex-cache flag as RecordIndexedPrimitive would select
  // the reordered range (its persistent copy assumed available; design, "vc").
  // (S1a: the same computation, factored into nd_af_head.h NdAfMemberKeyOfCommand; host-tested equal.)
  const NativePipelineState& state = *c.pipeline_state;
  bool vc = false;  // (the flag the key took, a twin field)
  uint64_t key = NdAfMemberKeyOfCommand(
      [](uint64_t hash, uint64_t value) { return NdMix(hash, value); }, c, stream, draw.start_index, draw.index_count,
      draw.base_vertex,
      NdAfVcOrderIndependent(c.fixed_function_state, draw.index_count, REXCVAR_GET(gta4_native_vertex_cache_order),
                             NativeBlendEnableMask(c.fixed_function_state.blend_controls, 0xFu)),
      [&vc](const NativeVertexCacheRange& range) {
        vc = range.state.load(std::memory_order_acquire) == NativeVertexCacheRange::kReady;
        return vc;
      });
  // SH3 (nd_af_shadow.inc): a shadow member's key carries its compact span, as the feed's
  // (nd_af_block.inc NdAfBlockNoteSources: the same tag of the same state).
  if (run.shadow) [[unlikely]] {
    NdShSpan sp;
    if ((sp.compact = NdAfShSpan(state, stream, sp.off, sp.span))) key = NdMix(key, NdShSpanKeyTag(sp));
  }
  front_timer.Stop();
  if (pf) [[unlikely]] {
    pf->key = key;
    pf->vc = vc;
  }
  const NdAfMemberState::Member& prev = run.members.back();
  uint64_t block = 0;
  uint32_t j = 0;
  if (!NdAfPositionOfKey(b, key, true, prev.m.block, prev.m.j, block, j)) return kNdAfHeadKey;
  NdAfBlock& blk = b.cache.blocks.at(block);
  if (j >= blk.icount.size() || draw.index_count != blk.icount[j] || blk.layout.stride == 0 ||
      !b.allocs.count(blk.alloc) || (run.shadow && blk.layout.stride != run.stride))  // (SH3: the head's stride)
    return kNdAfHeadCount;
  if (run.next >= run.slots.size()) return kNdAfHeadWindow;
  const auto [window, q] = run.slots[run.next];
  const NdAfFam& f = *run.entry->family;
  if (!NdAfLiveWindowContinues(false, prev.m.window, prev.m.q, window, q) ||
      uint64_t(window) + kNdAfRingWindowBytes > nd_window_ring_.capacity ||
      kNdAfWinRecords + (uint64_t(q) + 1) * f.list.size() * 16 > kNdAfRingWindowBytes)
    return kNdAfHeadWindow;
  // The stencil state BindCommonDrawState would set (UpdateStencil's six values).
  const NativeFixedFunctionState& fixed = c.fixed_function_state;
  const NativeStencilMaskRefState front_ref = {fixed.stencil_reference, fixed.stencil_mask, fixed.stencil_write_mask};
  const NativeStencilMaskRefState back_ref = {fixed.back_stencil_reference, fixed.back_stencil_mask,
                                              fixed.back_stencil_write_mask};
  const NativeStencilMaskRefSelection sel = SelectNativeStencilMaskRef(
      fixed.two_sided_stencil != 0,
      static_cast<ui::vulkan::VulkanProvider*>(provider_.get())->vulkan_device()->properties().separateStencilMaskRef,
      fixed.cull_mode, front_ref, back_ref);
  if (fixed.stencil_enable && !sel.representable) return kNdAfHeadStencil;
  const NativeStencilMaskRefState& back = sel.use_separate_faces ? sel.back : sel.front;
  NdAfMemberState::Member m;
  m.command = &c;
  m.m.block = block;
  m.m.j = j;
  m.m.window = window;
  m.m.q = q;
  m.m.ibase = blk.ibase[j];
  m.m.icount = blk.icount[j];
  m.m.stencil = {sel.front.reference, sel.front.compare_mask, sel.front.write_mask,
                 back.reference,      back.compare_mask,      back.write_mask};
  m.vbase = blk.vbase[j];
  m.vcount = blk.vcount[j];
  if (x) [[unlikely]] {
    pf->block = block;
    pf->j = j;
    pf->ibase = m.m.ibase;
    pf->icount = m.m.icount;
    pf->vbase = m.vbase;
    pf->vcount = m.vcount;
    pf->stencil = m.m.stencil;
    x->window = window;
    x->q = q;
  }
  if (!NdAfLiveAcceptable(m.m)) return kNdAfHeadCount;
  const bool lite = (g_nd_af_lean & (kNdAfLeanRLite | kNdAfLeanSh | kNdAfLeanFacts)) ==
                        (kNdAfLeanRLite | kNdAfLeanSh | kNdAfLeanFacts) &&
                    !g_nd_af_lite_counts.key_off && provider_;
  // A G native's L_sh source -- one observe-mode key gives both the shared rest (link item 6) and the LOD bias bits
  // of the slots (the lite equivalence); its caller writes them on acceptance. Nothing written here.
  if (x && x->native) [[unlikely]] {
    if (!lite) return kNdAfHeadShared;
    x->rest = NdSharedRest(c, target, nullptr, x->lod.data());
    if (!x->rest) return kNdAfHeadShared;
    return kNdAfHeadOk;
  }
  // a dry command proof writes its L_sh bytes into the caller's scratch window and nothing else.
  uint8_t* const lsh_window = x ? x->scratch : nd_window_ring_.mapping + window;
  if (x && !lsh_window) return kNdAfHeadShared;
  // L_sh (the recorder's part of the record), exactly as NdAfLiveAccept would write it at the
  // member's hook: bit 4 the bytes from the observe-mode key, else the full fill (LEAN=64 must be the head issue
  // on top of the earlier path, the bisect step).
  // lean bit 256 (with bits 2 + 4; nd_af_lite.inc): the look-ahead took this member's facts under this very
  // target signature and kept the observe-mode key's LOD bias bits -- the only key field L_sh reads -- with the
  // compact-key mode (it selects the bias formula): the L_sh slots come from them and a persistent scratch block
  // (no second BuildSharedConstantKey, no per-member 1.25 KiB zero / init / copy). Every kNdAfLiteKeyCheck-th
  // reuse is checked against a fresh key;
  // a difference takes the fresh bits and turns the reuse off for the session (exact for the checked member and
  // every later one; the up to 63 reuses since the previous check are not re-checked -- the live oracle is the
  // proof, a DIFF fails af_run.sh step live).
  // (a dry proof takes the cached bits as they are; the periodic check is a sampler with state.)
  if (lite) {
    const size_t index = g_nd_af_head_prove_index;
    const NdAfFact* fact =
        g_nd_af_head_facts_ok && index < current_frame_.size() && Id(index) == &c
            ? g_nd_af_facts.Find(index)
            : nullptr;
    const uint32_t compact = REXCVAR_GET(gta4_quest_compact_shared_key);
    if (fact && fact->lod_ok && fact->lod_compact == compact) {
      NdAfLiteCounts& t = g_nd_af_lite_counts;
      const uint32_t* lod = fact->lod.data();
      std::array<uint32_t, kShaderTextureCount> fresh_lod;
      if (!x && ++t.key_reuse % kNdAfLiteKeyCheck == 0) {
        NativeSharedConstantSemanticKey fresh{};
        bool fresh_compact = false;
        ++t.key_checks;
        ND_CMD_TOUCH(kNdTouchLsh);  // The sampled fresh key
        if (!BuildSharedConstantKey(c, target, target.width, target.height, target.logical_width,
                                    target.logical_height, target.samples, compact, true, fresh, fresh_compact))
          return kNdAfHeadShared;
        if (std::memcmp(fresh.sampler_lod_bias_bits.data(), lod, sizeof(uint32_t) * kShaderTextureCount) != 0) {
          ++t.key_diffs;
          t.key_off = true;
          NdLog(fmt::format("af-lite key DIFF f={} member={}: the look-ahead's LOD bias bits differ from a "
                            "fresh key -- lean bit 256 key reuse OFF for the session (the fresh bits used)",
                            diagnostic_submitted_frame_, index));
          std::memcpy(fresh_lod.data(), fresh.sampler_lod_bias_bits.data(), sizeof(fresh_lod));
          lod = fresh_lod.data();
        }
      }
      ND_CMD_TOUCH(kNdTouchLsh);  // The descriptor / sampler index arrays
      NdAfLshSlotsLite(lsh_window, q, f.list, c, lod);
      if (x) return kNdAfHeadOk;
      if (c.quest_sdc_item) [[unlikely]]  // SDC SR1 step 1 (count only)
        SdcItemTap(c, quest_sdc_item::kMember, pipeline, run.entry, key, vc, &m.m, m.vbase, m.vcount, lod);
      blk.last_use = b.cache.frame;
      blk.gpu_last_use = std::max(blk.gpu_last_use, b.cache.stamp);
      run.members.push_back(m);
      ++run.next;
      return kNdAfHeadOk;
    }
    if (!x) ++g_nd_af_lite_counts.key_fresh;
  }
  // Not zeroed first -- both fills below write every byte (NdAfLshBytes / NdAfRunsShared memcpy a
  // whole zeroed NativeSharedConstants) or fail before use.
  std::array<uint8_t, sizeof(NativeSharedConstants)> sh;
  ND_CMD_TOUCH(kNdTouchLsh);  // The full key / fill
  if (g_nd_af_lean & kNdAfLeanSh) {
    NativeSharedConstantSemanticKey shared_key{};
    bool compact = false;
    if (!provider_ ||
        !BuildSharedConstantKey(c, target, target.width, target.height, target.logical_width,
                                target.logical_height, target.samples, REXCVAR_GET(gta4_quest_compact_shared_key),
                                true, shared_key, compact))
      return kNdAfHeadShared;
    NdAfLshBytes(shared_key, c, sh.data());
  } else if (!NdAfRunsShared(c, target, sh.data())) {
    return kNdAfHeadShared;
  }
  NdAfWriteSlots(lsh_window, q, f.list, 2, sh.data(), uint32_t(sh.size()));
  if (x) return kNdAfHeadOk;
  if (c.quest_sdc_item) [[unlikely]]  // SDC SR1 step 1 (count only)
    SdcItemTap(c, quest_sdc_item::kMember, pipeline, run.entry, key, vc, &m.m, m.vbase, m.vcount, nullptr);
  // The block stays (LRU) and lives until this submission completed.
  blk.last_use = b.cache.frame;
  blk.gpu_last_use = std::max(blk.gpu_last_use, b.cache.stamp);
  run.members.push_back(m);
  ++run.next;
  return kNdAfHeadOk;
}

// NdAfLiveLoopTop while proven members are pending: true = `command` is the next one (not
// recorded at all). The caller (graphics_system.cpp) advances the GPU profile's observation index.
// S3 P5-1: `type` is command.type (from its side record with gta4_quest_p5 bit 2): the skip itself needs only the
// address; the type tells a marker between members from a lost walk.
bool Gta4NativeGraphicsSystem::NdAfHeadSkip(const NativeCommand& command, CommandType type) {
  NdAfCpuScope timer(kAfcHeadSkip);
  NdAfMemberState& s = *nd_af_mp_;
  NdAfMemberState::Head& h = s.head;
  size_t index = SIZE_MAX;
  const NdAfHeadAt at = h.skip.Step(&command, type == CommandType::kRenderPhaseMarker, &index);
  if (!h.skip.pending) nd_af_live_open_ = s.run.open;
  if (at == kNdAfHeadPass) return false;
  if (at == kNdAfHeadLost) {
    // Never (the walk allowed only markers between members): the rest is recorded by the old path.
    if (h.lost++ < 8)
      NdLog(fmt::format("af-head LOST f={} at a {} command: {} proven members left unskipped (recorded again)",
                        diagnostic_submitted_frame_, CommandTypeName(type),
                        h.skip.commands.size() - h.skip.next));
    // On a walk frame a lost walk is a c1g-walk must-zero wherever it is lost (a carrier entry left pending draws
    // its proven natives again: fb[lost] / lost_nat at the carrier).
    if (ndp_walk_frame_) [[unlikely]] NdpWalkNoteSkipped(0, true);
    return false;
  }
  ++h.skipped;
  if (!h.shadow && !h.refl) ++h.skipped_g;  // The G-buffer class
  if (lane_r_census_) [[unlikely]] LaneNoteHeadSkip(command);  // quest/lane, bit 1
  // O-G (alt 4 live oracle): inside an open block the member is an entry the old-path replay B
  // records (same target as the head's entry before it).
  if (nd_og_frame_ && nd_og_) {
    NdOgState& o = *nd_og_;
    if (o.phase == NdOgState::Phase::kInBlock && !o.entries.empty() && index < current_frame_.size()) {
      NdOgState::Entry e = o.entries.back();
      e.index = index;
      e.count = 1;
      e.recorded = true;
      o.entries.push_back(std::move(e));
      ++h.og_entries;
    }
  }
  // SH3 (nd_af_shadow.inc): inside an O-SH sample's block the member is an entry the old-path
  // replay B records (as the O-G entry above).
  if (nd_sh_frame_) [[unlikely]] NdShNoteSkipped(index);
  // S2 pixels (quest/ndp/ndp_g_oracle.inc): the same inside an O-CL-G sample's span.
  if (ndp_oclg_on_) [[unlikely]] NdpOclGNoteSkipped(index);
  // C1 Sh1 P-C1b (nd_sh_probe.inc): a census frame's out-of-clip draw that is a proven member (the share m).
  if (nd_c1b_frame_) [[unlikely]] NdC1bNoteSkipped(index);
  // REFL (nd_af_refl.inc): the same inside an O-RF sample's block.
  if (nd_rf_frame_) [[unlikely]] NdRfNoteSkipped(index);
  // R0 stats: the scope's draw count (the head's segment class: a G-buffer draw; SH3: other).
  if (nd_stats_frame_ && nd_ && nd_->scope_open) {
    NdState::StatsSlot& slot = nd_->stats_slots[nd_->stats_slot];
    if (!slot.scopes.empty()) {
      ++slot.scopes.back().draws;
      ++slot.scopes.back().class_draws[h.shadow || h.refl ? kNdClassOther : kNdClassGbuf];
    }
  }
  return true;
}

// The G carrier `carrier` (frame index `command_index`) reached the record loop while proven members may be pending
// (graphics_system.cpp's carrier block, BEFORE its loop-top hook: NdAfLiveLoopTop would Step the carrier as a
// foreign command -- kNdAfHeadLost, the proven rest drawn twice -- or, when it is the next entry, count the
// per-member skip effects once). Returns the number of the carrier's natives the head drew (the carrier block starts
// at that native and sends the rest to kSlowG), 0 = none (no skip pending -- the caller runs the loop-top hook as
// before --, or a lost walk, logged and counted). Per skipped native the counts NdAfHeadSkip keeps per member
// (skipped, skipped_g); its per-member hooks need a command (lane census, O-G / O-SH / O-RF entries, R0 stats, c1b)
// and never run on a walk frame (a quiet G-live
// frame: NdpWalkFrameLatch; O-G is a G frame reason), checked on the c1g-walk line (fx_bad, a must-zero).
uint32_t Gta4NativeGraphicsSystem::NdAfHeadSkipCarrier(const NativeCommand& carrier, size_t command_index) {
  if (!nd_af_mp_) return 0;
  NdAfCpuScope timer(kAfcHeadSkip);
  NdAfMemberState& s = *nd_af_mp_;
  NdAfMemberState::Head& h = s.head;
  uint32_t n = 0;
  size_t index = SIZE_MAX;
  const NdAfHeadAt at = h.skip.StepCarrier(&carrier, &n, &index);
  if (!h.skip.pending) nd_af_live_open_ = s.run.open;
  if (at == kNdAfHeadPass) return 0;
  if (at == kNdAfHeadLost) {
    if (h.lost++ < 8)
      NdLog(fmt::format("af-head LOST f={} at a G carrier (index {}): {} proven members left unskipped (recorded "
                        "again)",
                        diagnostic_submitted_frame_, command_index, h.skip.commands.size() - h.skip.next));
    NdpWalkNoteSkipped(0, true);
    return 0;
  }
  h.skipped += n;
  if (!h.shadow && !h.refl) h.skipped_g += n;
  const bool fx = lane_r_census_ || (nd_og_frame_ && nd_og_) || nd_sh_frame_ || nd_c1b_frame_ || nd_rf_frame_ ||
                  (nd_stats_frame_ && nd_ && nd_->scope_open);
  NdpWalkNoteSkipped(n, fx);
  return n;
}

// gta4_quest_c_g bit 8, plan S2h: at the record loop's top, the pending proven COMMAND members at the consecutive
// frame indices command_index, command_index + 1, ... are skipped at once -- each through NdAfHeadSkip (the address
// check and today's per-member skip effects, unchanged), without the loop-top work in between (prefetch, the
// per-command records). Returns how many were skipped (0: none, the loop takes the command as before; fewer than two
// are left to the loop). The caller refuses it where the loop top does per-index work for a skipped member
// (graphics_system.cpp: P5 frames, X-CMD, touch counts, an O-CL V point or a mirror span inside the range, an armed
// NFG ceiling). A shadow / reflection run's members are left to the loop (G runs only).
size_t Gta4NativeGraphicsSystem::NdAfHeadSkipBulk(size_t command_index) {
  if (!nd_af_mp_) return 0;
  NdAfMemberState::Head& h = nd_af_mp_->head;
  if (!h.skip.pending || h.shadow || h.refl) return 0;
  const size_t n = h.skip.BulkRun(command_index);
  if (n < 2) return 0;
  size_t done = 0;
  for (; done < n && command_index + done < current_frame_.size(); ++done) {
    const NativeCommand& c = CmdC(command_index + done);
    if (!NdAfHeadSkip(c, c.type)) break;  // (a lost walk: never; that command is recorded by the loop)
  }
  return done;
}
