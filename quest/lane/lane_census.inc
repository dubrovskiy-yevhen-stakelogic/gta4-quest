// gta4_quest_lane bit 1: the lane census, plus the per-record worker hooks' tail (LaneWorkerWritten /
// LaneWorkerDropped), the old-draw hook and the worker Present (latch, census flush, GTA4LANE lines). Included by
// graphics_system.cpp inside rex::graphics::gta4_native last of the lane files.
//
// CENSUS (per lean record, expansion order; lane_types.h LaneCensusCursor):
//   placed by the real A-full writer (NdAfWorkerWrite's stamp: window_offset, record_k) at q >= 1: kClsMemberPlaced;
//   at q 0 (a chunk's first slot) or named slot 0 by the next record (q 1 = a window opened by a link: the previous
//   record is its head, known one record late): kClsHead;
//   else the first exclusion: diag (audited / compare-refs records), foreign (no pipelined recorder), plan (a plan-role
//   PS), topo (a lean DrawPrimitive), atlas (a VS-only record; C1w-dropped records too, fed apart: the real writer
//   never saw them, so a head named after one is the record before it), dyntex (transient texture set), volatile
//   (volatile stream set); else kClsNonMemberEligible.
//   sum_ok: the records the spans carried (QuestLeanBeginSpan) = the records fed + the failed expansions, counted
//   apart from the classes (a record lost between the span and the hooks breaks it).
//   Old-path draws: up / temporal / light / trace / notlean.
//   mask breaks: a lane record (member or non-member) followed by an expanded record with valid NdCmd masks: without
//   the lane advancing nd_masks_next the successor would lose them ("nomask: A keys break").
//   rskip: members the recorder did not record because their head's run drew them (NdAfHeadSkip) -- the served
//   members per frame the M2 kill rule reads (< 600 per trough frame: M2 is not worth its cost).
// Route parts are the reader's: quest/tools/m47/lane_summary.py maps the 5 s lines to p1 / trough / shadows.
// M2-0 (bit 1 too; lane_m20.inc): every fed record also goes through M2's would-be tail classifier (LaneM20Record), a
// tail ends at a dropped record / span end / Present (LaneM20Break), and a third line "lane m20" follows lane2.

namespace {
quest_lane::LaneCensusCounts g_lane_census;   // render worker (window)
quest_lane::LaneCensusCursor g_lane_census_cursor;
uint64_t g_lane_r_skip_seen = 0;  // g_lane_r_skip at the last line
uint64_t g_lane_p_skip_seen = 0, g_lane_p_would_seen = 0, g_lane_p_poison_seen = 0;
}  // namespace

// The class of one lean record (bit 1).
void Gta4NativeGraphicsSystem::LaneCensusRecord(const NativeCommand& expanded, bool dropped) {
  const LaneCur& cur = g_lane_cur;
  if (!cur.valid) return;
  const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(cur.lean);
  const bool placed = !dropped && expanded.nd_cmd.window_offset != UINT32_MAX;
  const uint32_t q = placed ? expanded.nd_cmd.record_k : 0u;
  uint8_t cls;
  if (dropped) cls = quest_lane::kClsAtlas;  // C1wFilter: a vs0 atlas occluder the worker culled
  else if (placed) cls = q == 0 ? quest_lane::kClsHead : quest_lane::kClsMemberPlaced;
  else if (lean.info & (kQuestLeanInfoAudited | kQuestLeanInfoCompareRefs)) cls = quest_lane::kClsDiagFrame;
  else if (!pipelined_recording_) cls = quest_lane::kClsForeignFrame;
  else if (cur.have_mat && (cur.mat.flags & quest_lane::kMatPlanRole)) cls = quest_lane::kClsPlanRole;
  else if (lean.type == uint8_t(CommandType::kDrawPrimitive)) cls = quest_lane::kClsTopo;
  else if (cur.have_mat && (cur.mat.flags & quest_lane::kMatVsOnly)) cls = quest_lane::kClsAtlas;
  else if (lean.info & kQuestLeanInfoTransient) cls = quest_lane::kClsDynTexset;
  else if (lean.streams && lean.streams->volatile_set) cls = quest_lane::kClsVolatile;
  else cls = quest_lane::kClsNonMemberEligible;
  if (dropped) {
    g_lane_census_cursor.FeedDropped(g_lane_census, cls);
    LaneM20Break();  // M2-0 (lane_m20.inc): a dropped record ends a would-be tail
    return;
  }
  const bool masks_valid = (expanded.nd_cmd.flags & kNdMaskValid) != 0;
  g_lane_census_cursor.Feed(g_lane_census, cls, placed && q == 1, cur.id, masks_valid);
  LaneM20Record(expanded);  // M2-0 (lane_m20.inc): the would-be tail classifier (gates 1-9, LaneMem probe)
}

// After a span's records (bit 1): what the span carried and how many expansions failed (never fed to a class).
void Gta4NativeGraphicsSystem::LaneCensusSpan(uint32_t records, uint32_t failed) {
  g_lane_census.span_records += records;
  g_lane_census.exp_fail += failed;
  LaneM20Break();  // M2-0: a tail closes at a span end (section 1.1)
}

// C1wFilter dropped the expansion (never retained): the census counts it, the facts / writer hooks stand down.
void Gta4NativeGraphicsSystem::LaneWorkerDropped(NativeCommand& expanded) {
  lane_w_rec_ = nullptr;
  lane_w_real_on_ = false;
  if (g_lane_w & quest_lane::kBitCensus) LaneCensusRecord(expanded, true);
  g_lane_cur.valid = false;
}

// After NdAfWorkerWriteLean: bit 4's tally (its check ran before serving, in LaneWorkerHashes), bit 8's comparison,
// bit 1's class, the sampled hook span (LaneWorkerExpanded .. here: C1wFilter and the real writer included).
void Gta4NativeGraphicsSystem::LaneWorkerWritten(NativeCommand& expanded) {
  LaneCur& cur = g_lane_cur;
  lane_w_rec_ = nullptr;
  lane_w_real_on_ = false;
  if (!cur.valid) return;
  if (g_lane_w & quest_lane::kBitFacts) {
    if (!lane_w_served_) ++g_lane_wc.unused;  // the lite path asked nothing, the guard refused, F1, or a fallback
    lane_w_served_ = false;
  }
  if (g_lane_w & quest_lane::kBitShadowWriter) LaneWriterCompare(expanded);
  if (g_lane_w & quest_lane::kBitCensus) LaneCensusRecord(expanded, false);
  if (cur.t0) [[unlikely]] {
    g_lane_wc.hook_ns += QcpuNowNs() - cur.t0;
    ++g_lane_wc.hook_samples;
  }
  cur.valid = false;
}

// An old-path draw (bit 1): its exclusion reason; it also ends the record chain (no A-full link crosses it).
void Gta4NativeGraphicsSystem::LaneWorkerOldDraw(const NativeCommand& command) {
  uint8_t cls;
  if (command.type == CommandType::kDrawPrimitiveUp) cls = quest_lane::kClsUp;
  else if (command.temporal_instance) cls = quest_lane::kClsTemporal;
  else if (command.lighting.role != LightPassRole::kNone) cls = quest_lane::kClsLightRole;
  else if (command.fire_trace || command.tv_trace || command.phone_trace || command.bulb_trace ||
           command.gpu_pass_origin.source != GpuPassOriginSource::kNone)
    cls = quest_lane::kClsTrace;
  else cls = quest_lane::kClsNotLean;
  g_lane_census_cursor.FeedOld(g_lane_census, cls);
}

namespace {
std::string LaneLines(uint32_t bits, uint32_t check, bool nc, double seconds, uint64_t frames, uint32_t worker_done,
                      uint32_t recorder_done) {
  const double pf = frames ? 1.0 / double(frames) : 0.0;
  const quest_lane::LaneCensusCounts& c = g_lane_census;
  const uint64_t total = c.Total();
  uint64_t m2 = 0, m3 = 0, m4 = 0;
  std::string cls;
  for (uint32_t k = 0; k < quest_lane::kClsCount; ++k) {
    if (k) cls += ',';
    cls += fmt::format("{:.1f}", double(c.cls[k]) * pf);
    if (quest_lane::LaneIsM2(uint8_t(k))) m2 += c.cls[k];
    if (quest_lane::LaneIsM3(uint8_t(k))) m3 += c.cls[k];
    if (quest_lane::LaneIsM4(uint8_t(k))) m4 += c.cls[k];
  }
  const auto pct = [total](uint64_t n) { return total ? 100.0 * double(n) / double(total) : 0.0; };
  const uint64_t rskip = g_lane_r_skip.load(std::memory_order_relaxed);
  const uint64_t rskip_d = rskip - g_lane_r_skip_seen;
  g_lane_r_skip_seen = rskip;
  std::string line1 = fmt::format(
      "lane b={} chk={} nc={} s={:.1f} frames={} rec_pf={:.1f} old_pf={:.1f} "
      "cls[mem,head,nonmem,up,notlean,temporal,light,trace,plan,topo,atlas,refl,dyntex,volatile,diag,foreign]={} "
      "share m2/m3/m4={:.1f}/{:.1f}/{:.1f} breaks_pf={:.1f} head_late_pf={:.1f} rskip_pf={:.1f} drop_pf={:.1f} "
      "span_pf={:.1f} xfail={} sum_ok={}",
      bits, check, nc ? 1 : 0, seconds, frames, double(c.lean_records) * pf, double(c.old_draws) * pf, cls, pct(m2),
      pct(m3), pct(m4), double(c.mask_breaks) * pf, double(c.head_late) * pf, double(rskip_d) * pf,
      double(c.dropped) * pf, double(c.span_records) * pf, c.exp_fail,
      (bits & quest_lane::kBitCensus) ? (c.SumOk() ? 1 : 0) : -1);
  const LaneWorkerCounts& w = g_lane_wc;
  const uint64_t skip = g_lane_p_skip.load(std::memory_order_relaxed);
  const uint64_t would = g_lane_p_skip_would.load(std::memory_order_relaxed);
  const uint64_t poison = g_lane_p_poison.load(std::memory_order_relaxed);
  std::string line2 = fmt::format(
      "lane2 memo mat {}/{} core {}/{} clr={}/{} ev={}/{} served={} unused={} guard={} fallback={} "
      "fx_chk/bad={}/{} rfx_chk/bad={}/{} w_cmp/bad={}/{} w_chk={} bad[link,head,off,q,bytes]={},{},{},{},{} "
      "w_skip={} ncc inj/caught={}/{} nci inj/caught/vac={}/{}/{} skip={} skip_would={} slot_hw={} slot_hw_w={} "
      "poison={} hook_span_ns/rec(1/64)={:.0f} w_bytes_ns/chk={:.0f} rec_done={} wk_done={}",
      w.mat_hit, w.mat_miss, w.core_hit, w.core_miss, g_lane_mat_memo.clears, g_lane_core_memo.clears,
      g_lane_mat_memo.evictions, g_lane_core_memo.evictions, w.served, w.unused, g_lane_w_guard, w.fallback,
      w.fx_chk, w.fx_bad, w.rfx_chk, w.rfx_bad, w.w_cmp, w.w_bad, w.w_chk, w.w_bad_bits[0], w.w_bad_bits[1],
      w.w_bad_bits[2], w.w_bad_bits[3], w.w_bad_bits[4], w.w_skip, w.nc_inj, w.nc_caught, w.nci_inj, w.nci_caught,
      w.nci_vac, skip - g_lane_p_skip_seen, would - g_lane_p_would_seen,
      g_lane_p_slot_hw.load(std::memory_order_relaxed), g_lane_p_slot_hw_w.load(std::memory_order_relaxed),
      poison - g_lane_p_poison_seen, w.hook_samples ? double(w.hook_ns) / double(w.hook_samples) : 0.0,
      w.w_chk ? double(w.w_bytes_ns) / double(w.w_chk) : 0.0, recorder_done, worker_done);
  g_lane_p_skip_seen = skip;
  g_lane_p_would_seen = would;
  g_lane_p_poison_seen = poison;
  // M2-0 (lane_m20.inc, bit 1): the census and cost probe line.
  if (bits & quest_lane::kBitCensus) return line1 + '\n' + line2 + '\n' + LaneM20Line(frames);
  return line1 + '\n' + line2;
}

void LaneResetWindow() {
  g_lane_census = {};
  g_lane_wc = {};
  g_lane_w_guard = 0;
  for (auto* memo_counts : {&g_lane_mat_memo.clears, &g_lane_mat_memo.evictions, &g_lane_mat_memo.hits,
                            &g_lane_mat_memo.misses, &g_lane_mat_memo.inserts, &g_lane_core_memo.clears,
                            &g_lane_core_memo.evictions, &g_lane_core_memo.hits, &g_lane_core_memo.misses,
                            &g_lane_core_memo.inserts})
    *memo_counts = 0;  // (per line, like every other counter)
  LaneM20ResetWindow();  // M2-0 (lane_m20.inc)
}
}  // namespace

// Every worker Present (after the records it carries): the census flush (a frame ends the record chain), the latch
// for the next assembly frame, the GTA4LANE lines every ~5 s.
void Gta4NativeGraphicsSystem::LaneWorkerPresent() {
  if (g_lane_w & quest_lane::kBitCensus) {
    g_lane_census_cursor.Flush(g_lane_census);
    LaneM20Break();  // M2-0: a Present ends every would-be tail
  }
  const uint32_t bits = REXCVAR_GET(gta4_quest_lane);
  if (!bits && !g_lane_w) [[likely]] return;
  const uint32_t ucp = REXCVAR_GET(gta4_quest_ucp_canon);
  const uint64_t now = QcpuNowNs();
  if (bits != g_lane_w || ucp != g_lane_w_ucp) {
    ++g_lane_w_epoch;  // keys built under the old latch never hit (LaneCtxWord)
    if (g_lane_w && g_lane_w_window_frames) {
      // The closing window (a latch change flushes it).
      const std::string lines =
          LaneLines(g_lane_w, g_lane_w_check_n, false, double(now - g_lane_w_window_ns) / 1e9, g_lane_w_window_frames,
                    quest_lean_worker_done_.load(std::memory_order_relaxed),
                    quest_lean_recorder_done_.load(std::memory_order_relaxed));
      for (size_t at = 0, next; at < lines.size(); at = next + 1) {
        next = lines.find('\n', at);
        if (next == std::string::npos) next = lines.size();
        LaneLog(lines.substr(at, next - at));
      }
    }
    if (!g_lane_w) g_lane_nd_known = false;  // the mask-chain mirror restarts at a record 0
    LaneResetWindow();
    g_lane_census_cursor = {};
    g_lane_ws = LaneWriterState{};
    g_lane_w_window_ns = now;
    g_lane_w_window_frames = 0;
    g_lane_w_ucp = ucp;
  }
  g_lane_w = bits;
  g_lane_w_rec = (bits & (quest_lane::kBitCensus | quest_lane::kBitFacts | quest_lane::kBitShadowWriter)) != 0;
  lane_w_rec_ = nullptr;
  lane_w_real_on_ = false;
  if (!bits) {
    g_lane_w_check = g_lane_w_nc = false;
    return;
  }
  g_lane_w_check_n = LaneCheckPeriod();
  if (bits & quest_lane::kBitCensus) LaneM20WorkerLatch();  // M2-0: gate 1's per-frame part
  ++g_lane_w_frame;
  ++g_lane_w_window_frames;
  g_lane_w_check = quest_lane::LaneCheckFrame(g_lane_w_frame, g_lane_w_check_n);
  g_lane_w_nc = g_lane_w_check && REXCVAR_GET(gta4_quest_lane_nc) != 0;
  if (now - g_lane_w_window_ns < kLaneWindowNs) return;
  const std::string lines = LaneLines(bits, g_lane_w_check_n, REXCVAR_GET(gta4_quest_lane_nc) != 0,
                                      double(now - g_lane_w_window_ns) / 1e9, g_lane_w_window_frames,
                                      quest_lean_worker_done_.load(std::memory_order_relaxed),
                                      quest_lean_recorder_done_.load(std::memory_order_relaxed));
  for (size_t at = 0, next; at < lines.size(); at = next + 1) {
    next = lines.find('\n', at);
    if (next == std::string::npos) next = lines.size();
    LaneLog(lines.substr(at, next - at));
  }
  LaneResetWindow();
  g_lane_w_window_ns = now;
  g_lane_w_window_frames = 0;
}
