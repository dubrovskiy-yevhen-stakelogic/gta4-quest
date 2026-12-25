// STEP 0 SPLIT CENSUS (gta4_quest_occ_split, default 0; DIAGNOSTIC census only, the picture never changes): the
// renderer's part. Included by graphics_system.cpp inside namespace rex::graphics::gta4_native right after
// occ/occ_truth_rec.inc (it extends the census and lives on its sample frames only). Pure logic:
// quest/occ/occ_split_logic.h (host tests quest/occ/tests/occ_split_tests.cpp).
//
// Off (gta4_quest_occ_split 0, the default) or without the census (gta4_quest_occ_truth 0): OccSplitLatch leaves
// occ_split_frame_ / occ_split_unmerge_ false and occ_split_cmd_ null, so RecordIndexedPrimitive tests one pointer per
// indexed draw (as E8's nd_cull_draw_), the A-full latch one more bool, HizLatch gets false: no Vulkan object, no call.
//
// On a sample frame with the cvar set (bits, docs section 12):
//   1 GEOM   per G draw, in RecordIndexedPrimitive after BindCommonDrawState and before its draw (OccSplitDraw): the
//            draw's real vertex box (NdCensusBounds), the per-eye affine gl_Position forms of its final VS (the E8 slice
//            machinery: nd_vs_slice.h, NdCullClipVertex, NdCullViews; needs --gta4_quest_nd_cull_probe_keep=true at
//            launch) -> FC / TOP / WIN per eye, the pixel rectangle and depth range (quest_occ::ClassifyEye); the note
//            goes to the stereo layer's mark (quest_stereo::OccSplitNote) and rides on the census draw record.
//            Nothing is recorded: NdEyeDrawInfo and the note only read state (NdEyeDrawInfo flushes a pending R11 draw
//            packet as its separate calls in the same order, exactly as the wrapper itself does).
//   2 DEPTH the frame's final opaque depth (the X2 copy 822) reduced to two channels (hiz_l0x.comp, the HIZ CULL
//            pipeline and buffer) by HizRecord at the Present, read at the slot's fence and kept here (never published
//            to the title: HizOnSlotCompleted branches on slot_occ). Refused (counted, zref) while
//            gta4_quest_hiz_census or gta4_quest_hiz_cull is non-zero. Its own trip (the census limits,
//            gta4_quest_hiz_trip_ms) on top of 's.
//   4 TRI    on 1 of K eligible draws (gta4_quest_occ_split_tri, 0 = 16) the E8 per-triangle verdict (nd_tri_cull.h),
//            computed only: the draw is issued unchanged.
//   8 UNMERGE A-full live runs off on this frame (nd_af_member.inc live condition), so every title G draw is its own
//            Vulkan draw with its own query and note (the run share is the parser's gate g_run; the cvar-0 frames and
//            the other frames of the lap keep A-full). The CPU of such a frame is higher: the trip floor gets
//            quest_occ::kSplitTripExtraMs more while the cvar is set.
// The statistics (quest_occ::SplitWindow) are added at the slot's fence after the verdicts, and one GTA4ND line
// 'occ-split v=3 ...' follows each 'occ-truth v=2' line (quest/tools/occ/occ_truth_report.py parses both).
// Fix round: E8's refusals mirrored in GEOM (a legacy indexed-merged head = run, m1; primitive types other than
// triangle list / strip / fan / quad list = prim, m2; a skipped non-finite POSITION = nan, m3; temporal / trace / R7 /
// E9 = temp, m4); the label (bits / neg) and the census-owned depth refusal are kept per slot (m6, m7), the quest_hiz
// refusal is read once (m7); the fence's statistics are timed with their own trip (m8); a VS hash without a kept module
// is looked up once per split frame (m9). The mirror of the RecordIndexedPrimitive hook in quest/ndp/ndp_r4_rec.inc
// (NdpR4Rip, kNcOccSplit) keeps r4_core_check's B2 core body-equal (m5).
//
// (gta4_quest_occ_split_zsrc, default 0; quest/occ/occ_zsrc_logic.h): the depth reference. 1 / 2: the image the depth
// handoff P8 samples, folded at P8 (quest/hiz/hiz_rec.inc HizZsrcFold), is the reference; 2 also runs the window on 822
// (win822: vz / OB / OBE by the copy, per VRS zone). Refused frames are counted in zrefuse at quest_occ::kZrBase +
// code; the identity guard compares the depth targets OccSplitDraw noted (ZIdTable per slot) with the image read. The
// line gets 'zsrc= zz= z822= zz822=' only when a frame had a mode. vz no longer evaluates depth-biased writers (all
// modes; occ_split_logic.h).
//
// step 7 reads the indices with one width per loop and only from a region it can name (host index payload, reordered
// copy, fan, upload ring) with count * width inside; a skipped pass is counted on the line as
// 'trirefuse=<src>,<short>'.

REXCVAR_DEFINE_UINT32(gta4_quest_occ_split, 0, "GTA IV/Diagnostics",
                      "SPLIT CENSUS (diagnostic, the picture never changes; only on gta4_quest_occ_truth "
                      "sample frames): bit mask 1 per-draw geometry per eye (needs --gta4_quest_nd_cull_probe_keep=true "
                      "at launch), 2 box vs the frame's final depth, 4 per-triangle verdict on 1 of K draws, 8 A-full "
                      "runs off on sample frames. GTA4ND 'occ-split' line. 0 = off. "
                      "Hot reload")
    .range(0, 15)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_occ_split_tri, 0, "GTA IV/Diagnostics",
                      "SPLIT CENSUS bit 4: the per-triangle verdict runs on 1 of this many eligible draws "
                      "(0 = 16). Hot reload")
    .range(0, 4096)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_occ_split_zsrc, 0, "GTA IV/Diagnostics",
                      "SPLIT CENSUS depth reference (with gta4_quest_occ_split bit 2; diagnostic, the "
                      "picture never changes): 0 the X2 copy 822 (as before), 1 the image the depth handoff P8 "
                      "samples (805 / G under R3 D2), folded at P8, 2 both (the census runs on each; the line gets "
                      "zsrc= / zz= / z822= / zz822=). Hot reload")
    .range(0, quest_occ::kZsrcMax)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_occ_split_neg, 0, "GTA IV/Diagnostics",
                      "SPLIT CENSUS negative control (control laps only; each must make its violation "
                      "counter fire): 1 right eye with the left eye's forms, 2 box shrunk to 50 %, 3 depth channels "
                      "swapped, 4 window top moved to its middle. 0 = none. Hot reload")
    .range(0, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// (quest/occ/occ_split_cap.h): violation capture and the unknown breakdown.
REXCVAR_DEFINE_UINT32(gta4_quest_occ_split_vio_log, 0, "GTA IV/Diagnostics",
                      "SPLIT CENSUS violation capture (diagnostic): log the first N violating draw-eyes of "
                      "each kind (vf / vz / vt) per launch with every input of the decision ('occ-split vio' line "
                      "groups; host replay quest/occ/tests/occ_vio_replay.cpp). Keeps one record per noted draw on "
                      "split frames while a kind has budget. 0 = off. Hot reload")
    .range(0, quest_occ::kVioLogMax)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_occ_split_unk_top, 0, "GTA IV/Diagnostics",
                      "SPLIT CENSUS unknown breakdown (diagnostic): after each 'occ-split' line, an "
                      "'occ-split unk' line with the window's N largest unknown groups of opaque draws by (VS module, "
                      "reason, sub-reason). Keeps one record per noted draw on split frames. 0 = off. Hot reload")
    .range(0, quest_occ::kUnkTopMax)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
inline constexpr uint32_t kOccSplitCapPool = 2048;  // records per frame slot (a split frame notes ~1100 G draws)

struct Gta4NativeGraphicsSystem::OccSplitRecState {
  uint32_t bits = 0, neg = 0, tri_k = quest_occ::kTriKDefault;
  std::unordered_map<uint64_t, std::unique_ptr<::quest_nd::NdVsSlice>> slices;  // final VS code hash -> slice
  uint32_t slice_logs = 0;
  uint64_t tri_count = 0;
  uint64_t frame_cpu_ns = 0;  // this recorded frame's split hooks
  std::vector<::quest_nd::NdClipVertex> vtx[2];
  std::vector<uint32_t> stamp;
  uint32_t stamp_serial = 0;
  quest_occ::SplitWindow win;
  std::array<uint64_t, 32> zrefuse{};  // the depth pass' refusals by quest_hiz reason (+ [31] census / cull on, [30]
                                       // no reason recorded)
  bool announced = false;
  // OccSplitDepthWanted's census / cull refusal of THIS frame, consumed by OccSplitLatch into the slot (counted once,
  // at the slot's fence, as [31]; the old code counted it at the latch AND re-counted the last stale quest_hiz refusal
  // at the fence)
  bool zref_latch = false;
  // final VS code hashes with no kept module, by the latch serial of the last miss (one locked lookup per hash per
  // split frame, not one per draw; a module kept later is still found on the next frame)
  std::unordered_map<uint64_t, uint64_t> slice_miss;
  uint64_t latch_serial = 0;
  quest_occ::FenceTrip fence_trip;  // the fence-side statistics' own trip
  // (occ_split_cap.h): records per frame slot (sized once to kOccSplitCapPool on the first capturing frame;
  // SplitInfo::cap = index + 1), the latched cvars, the per-launch budget of each violation kind, the hit sink
  // (reserved once), the window's unknown breakdown.
  std::vector<quest_occ::SplitCap> caps[2];
  uint32_t cap_used[2] = {0, 0};
  bool cap_slot_on[2] = {false, false};
  uint32_t cap_slot = 0;
  bool cap_on = false;  // this split frame keeps records
  uint32_t vio_log = 0, unk_top = 0;
  uint32_t vio_done[quest_occ::kVioKinds] = {};
  uint64_t vio_seen[quest_occ::kVioKinds] = {}, vio_nocap = 0;
  uint32_t vio_id = 0;
  uint64_t launch = 0;  // the lines' L= token (set on the first logged hit)
  bool vio_spent_logged = false;
  std::vector<quest_occ::VioHit> hits;
  uint64_t hits_tag = ~0ull;  // The frame whose fence filled `hits` (OccCtlDump reads only its own)
  std::unordered_map<uint64_t, quest_occ::UnkAgg> unk;
  // (gta4_quest_occ_split_zsrc): the depth targets of each slot's census draws (the identity guard), the window on
  // 822 of zsrc 2
  quest_occ::ZIdTable ids[2];
  uint32_t id_slot = 0;
  bool id_on = false;
  quest_occ::SplitWindow win822;
  // the window's per-triangle passes skipped by the index bound (src / short)
  quest_occ::TriIndexRefusals tri_refuse;
  bool VioBudget() const {
    for (uint32_t k = 0; k < quest_occ::kVioKinds; ++k)
      if (vio_done[k] < vio_log) return true;
    return false;
  }
};

// HizLatch's argument (RecordNativeFrame start, before OccLatch): the split census wants this frame's depth pass. One
// cvar read while the census is off.
bool Gta4NativeGraphicsSystem::OccSplitDepthWanted(uint32_t submitted_frame) {
  const uint32_t v = REXCVAR_GET(gta4_quest_occ_truth);
  if (!v) [[likely]] return false;
  if (occ_split_) occ_split_->zref_latch = false;  // (this frame's; OccSplitLatch consumes it)
  if (!(REXCVAR_GET(gta4_quest_occ_split) & quest_occ::kSplitDepth)) return false;
  if (occ_ && occ_->tripped) return false;
  if (occ_split_ && occ_split_->fence_trip.tripped) return false;
  if (!quest_occ::Sampled(submitted_frame, quest_occ::PeriodOf(v), REXCVAR_GET(gta4_quest_occ_truth_pair) != 0))
    return false;
  if (quest_xr::HizPeriod() || quest_xr::HizCullPass()) {  // the census / cull own the pass: refused (counted at
    if (!occ_split_) occ_split_ = std::make_shared<OccSplitRecState>();  // the fence of a split frame, [31])
    occ_split_->zref_latch = true;
    return false;
  }
  return true;
}

// HizLatch of a split-depth frame (after OccSplitDepthWanted): the frame's depth reference.
uint32_t Gta4NativeGraphicsSystem::OccSplitZsrcWanted() {
  return std::min<uint32_t>(REXCVAR_GET(gta4_quest_occ_split_zsrc), quest_occ::kZsrcMax);
}

uint64_t Gta4NativeGraphicsSystem::OccSplitTripExtraNs() {
  return REXCVAR_GET(gta4_quest_occ_split) ? uint64_t(quest_occ::kSplitTripExtraMs) * 1000000ull : 0ull;
}
uint64_t Gta4NativeGraphicsSystem::OccSplitTakeCpuNs() {
  if (!occ_split_) return 0;
  const uint64_t ns = occ_split_->frame_cpu_ns;
  occ_split_->frame_cpu_ns = 0;
  return ns;
}

// OccLatch, after the stereo layer armed (or refused) the sample frame: this frame's split census.
void Gta4NativeGraphicsSystem::OccSplitLatch(bool sample, uint32_t slot) {
  occ_split_frame_ = occ_split_unmerge_ = false;
  occ_split_cmd_ = nullptr;
  const bool zcensus = occ_split_ && std::exchange(occ_split_->zref_latch, false);
  if (occ_split_ && slot < 2) occ_split_->cap_slot_on[slot] = false;  // (this slot's records)
  if (occ_split_) occ_split_->cap_on = false;
  if (occ_split_) occ_split_->id_on = false;
  const uint32_t bits = REXCVAR_GET(gta4_quest_occ_split) & quest_occ::kSplitBits;
  if (!bits || !sample) return;
  if (!occ_split_) occ_split_ = std::make_shared<OccSplitRecState>();
  OccSplitRecState& s = *occ_split_;
  if (s.fence_trip.tripped) return;  // (latched off for the launch: the fence-side statistics were too slow)
  ++s.latch_serial;
  s.bits = bits;
  s.neg = std::min<uint32_t>(REXCVAR_GET(gta4_quest_occ_split_neg), quest_occ::kNegCount - 1);
  const uint32_t k = REXCVAR_GET(gta4_quest_occ_split_tri);
  s.tri_k = k ? k : quest_occ::kTriKDefault;
  s.frame_cpu_ns = 0;
  if (!s.announced) {
    s.announced = true;
    size_t kept = 0;
    {
      std::lock_guard<std::mutex> lock(g_nd_cull_spirv_mutex);
      kept = g_nd_cull_spirv.size();
    }
    NdLog(fmt::format("occ-split: armed bits={} neg={} K={} (geometry {} / depth {} / triangles {} / unmerge {}); kept "
                      "VS modules={}{}",
                      bits, s.neg, s.tri_k, bits & 1, (bits >> 1) & 1, (bits >> 2) & 1, (bits >> 3) & 1, kept,
                      kept ? "" : " (none: every draw is unknown 'slice'; relaunch with "
                                  "--gta4_quest_nd_cull_probe_keep=true)"));
  }
  // (occ_split_cap.h): records on this frame while a violation kind has budget or the unknown breakdown is on
  // (two cvar reads; the pool is sized once, never per draw)
  s.vio_log = std::min<uint32_t>(REXCVAR_GET(gta4_quest_occ_split_vio_log), quest_occ::kVioLogMax);
  s.unk_top = std::min<uint32_t>(REXCVAR_GET(gta4_quest_occ_split_unk_top), quest_occ::kUnkTopMax);
  if (slot < 2 && ((s.vio_log && s.VioBudget()) || s.unk_top)) [[unlikely]] {
    if (s.caps[slot].size() < kOccSplitCapPool) s.caps[slot].resize(kOccSplitCapPool);
    if (s.hits.capacity() < quest_occ::kVioHitCap) s.hits.reserve(quest_occ::kVioHitCap);
    s.cap_used[slot] = 0;
    s.cap_slot = slot;
    s.cap_slot_on[slot] = s.cap_on = true;
  }
  occ_split_frame_ = true;
  occ_split_unmerge_ = (bits & quest_occ::kSplitUnmerge) != 0;
  // the slot keeps this frame's own label and depth refusal (the fence reads them, not the latest latch)
  if (occ_ && slot < 2) {
    OccTruthState::Slot& sl = occ_->slot[slot];
    sl.split_bits = s.bits, sl.split_neg = s.neg, sl.split_zcensus = zcensus;
    // The frame's depth reference (HizLatch latched it) and the identity guard's table of this slot
    sl.split_zsrc = (s.bits & quest_occ::kSplitDepth) ? hiz_zsrc_ : 0u;
    if (sl.split_zsrc) {
      s.ids[slot].Clear();
      s.id_slot = slot;
      s.id_on = true;
    }
  }
}

// RecordIndexedPrimitive, after BindCommonDrawState and before the index bind / draw, for the command OccMarkDraw marked
// G on a split frame: the geometric note. Reads only; records nothing.
void Gta4NativeGraphicsSystem::OccSplitDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                                            const NativeRenderingTarget& target, const uint8_t* index_bytes,
                                            uint32_t index_count, VkIndexType index_type, int32_t base_vertex,
                                            uint32_t primitive_type, bool restart) {
  using namespace ::quest_nd;
  occ_split_cmd_ = nullptr;
  if (!occ_split_ || !nd_) return;
  OccSplitRecState& s = *occ_split_;
  const auto begin = std::chrono::steady_clock::now();
  quest_occ::SplitInfo sp;
  sp.st = occ_split_st_;
  // (the target's LOGICAL size by the rule HizRecord applies to 822 - the grid's sw / sh - so a padded image is
  // compared like for like; a real mismatch is zsz, gated by the parser)
  const uint32_t tw = target.logical_width && target.logical_width <= target.width ? target.logical_width : target.width;
  const uint32_t th =
      target.logical_height && target.logical_height <= target.height ? target.logical_height : target.height;
  sp.tw = uint16_t(std::min<uint32_t>(tw, 65535u));
  sp.th = uint16_t(std::min<uint32_t>(th, 65535u));
  // The depth target of the draw (the identity guard of the P8-source reference; zsrc frames only)
  if (s.id_on && target.depth_surface && target.depth_stencil_attachment_active) [[unlikely]]
    s.ids[s.id_slot].Add(uint64_t(target.depth_surface->resource.image), tw, th);
  const auto finish = [&] {
    s.frame_cpu_ns += uint64_t(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - begin).count());
#if REX_PLATFORM_ANDROID
    quest_stereo::OccSplitNote(command_buffer, sp);
#endif
  };
  // (occ_split_cap.h): this draw's record (only on a capturing frame; null otherwise)
  quest_occ::SplitCap* cap = nullptr;
  if (s.cap_on && s.cap_slot < 2 && s.cap_used[s.cap_slot] < s.caps[s.cap_slot].size()) [[unlikely]] {
    cap = &s.caps[s.cap_slot][s.cap_used[s.cap_slot]++];
    *cap = quest_occ::SplitCap{};
    sp.cap = s.cap_used[s.cap_slot];
    quest_occ::SplitCap& c = *cap;
    c.neg = s.neg, c.tw = sp.tw, c.th = sp.th, c.samples = uint32_t(target.samples);
    c.host_count = index_count;
    const NativePipelineState* cs = command.pipeline_state.get();
    if (const NativeShader* cvs = cs ? cs->vertex_shader_resource : nullptr) {
      c.vs_hash = cvs->hash, c.code_hash = cvs->module_code_hashes[0];
      const std::string_view name = NdShortName(cvs->filename);
      std::snprintf(c.vs_name, sizeof(c.vs_name), "%.*s", int(std::min<size_t>(name.size(), 39)), name.data());
    }
    DrawIndexedPrimitiveCommand cd{};
    if (command.bytes.size() >= sizeof(cd)) std::memcpy(&cd, command.bytes.data(), sizeof(cd));
    const auto* ibuf = command.index_buffer.get();
    quest_occ::CapDrawIdentity(c, cd.primitive_type, cd.primitive_restart_enabled != 0, cd.primitive_restart_index,
                               cd.index_count, cd.start_index, cd.base_vertex,
                               ibuf && (ibuf->flags & kIndex32Flag) != 0, ibuf ? ibuf->payload.data() : nullptr,
                               ibuf ? ibuf->payload.size() : 0);
    if (const NativeVertexDeclaration* cdecl_ = cs ? cs->vertex_declaration_resource.get() : nullptr)
      for (const VertexElement& el : cdecl_->elements)
        if (el.usage == 0 && el.usage_index == 0) {
          c.pos_type = el.type, c.pos_off = el.offset, c.pos_stream = el.stream;
          c.stride = el.stream < kVertexStreamCount ? cs->vertex_streams[el.stream].stride : 0;
          c.comps = GetFloat32VertexElementComponentCount(el.type);
          break;
        }
    quest_occ::CapFixedFunction(command.fixed_function_state, c.ff);
  }
  const auto unknown = [&](uint32_t why, uint32_t sub = quest_occ::kSubNone, uint32_t refuse = 0) {
    sp.SetUnk(why);
    if (cap) cap->unk = why, cap->sub = sub, cap->why = refuse;
    finish();
  };
  if (!(s.bits & (quest_occ::kSplitGeom | quest_occ::kSplitDepth | quest_occ::kSplitTri)))
    return unknown(quest_occ::kUnkSlice, quest_occ::kSubNoBits);
  // 0. What E8 (nd_cull_probe.inc NdCullBeforeDraw / NdCullBindIndex) refuses, refused here too. A legacy
  //    indexed-merged head (gta4_native_merge_indexed_draws) draws more indices than its own command: its box is not
  //    what the Vulkan draw covers -> a run.
  if (indexed_merge_count_override_) return unknown(quest_occ::kUnkRun);
  if (command.temporal_scene_binding || command.temporal_instance || target.temporal_shader || command.fire_trace ||
      command.bulb_trace || command.phone_trace || command.tv_trace || nd_r7_draw_ == &command ||
      nd_e9_skip_ == &command || nd_e9_head_ == &command)
    return unknown(quest_occ::kUnkTemp);
  // the hull argument holds for triangles cut from the indexed vertices only (points / lines have width; a rectangle
  // list's 4th vertex is implied, outside the hull)
  if (primitive_type != uint32_t(xenos::PrimitiveType::kTriangleList) &&
      primitive_type != uint32_t(xenos::PrimitiveType::kTriangleStrip) &&
      primitive_type != uint32_t(xenos::PrimitiveType::kTriangleFan) &&
      primitive_type != uint32_t(xenos::PrimitiveType::kQuadList))
    return unknown(quest_occ::kUnkPrim);
  // 1. the box: the indexed vertices' POSITION (cached per buffer generation / range); a skipped non-finite POSITION
  //    makes it unknown, as E8 keeps such a draw
  float mn[3], mx[3];
  bool nonfinite = false;
  const uint32_t bst = NdCensusBounds(command, mn, mx, &nonfinite);
  if (cap) cap->bst = bst, cap->nonfinite = nonfinite ? 1u : 0u;
  if (bst) return unknown(quest_occ::kUnkB1 + std::min(bst, 6u) - 1);
  if (nonfinite) return unknown(quest_occ::kUnkNan);
  if (s.neg == quest_occ::kNegShrink) quest_occ::ShrinkBox(mn, mx);
  if (cap) std::memcpy(cap->mn, mn, sizeof(cap->mn)), std::memcpy(cap->mx, mx, sizeof(cap->mx));
  // 2. the eyes: taped scope, windows, eye blocks; the draw's viewport / scissor
  VkRect2D windows[2] = {};
  float blocks[2][28] = {};
  const uint32_t info = quest_stereo::NdEyeDrawInfo(command_buffer, &windows[0], &windows[1], blocks[0], blocks[1]);
  if (cap) std::memcpy(cap->blk, blocks, sizeof(cap->blk)), cap->blk_ok = 1;
  if (!(info & 1)) return unknown(quest_occ::kUnkView);
  const auto& viewport_bits = native_draw_state_cache_.last_viewport();
  const auto& scissor_rect = native_draw_state_cache_.last_scissor();
  if (!viewport_bits || !scissor_rect) return unknown(quest_occ::kUnkView);
  // 3. the final VS's affine gl_Position slice, evaluated per eye with the bank bytes this draw reads (E8)
  const NativePipelineState* state = command.pipeline_state.get();
  const NativeShader* vs = state ? state->vertex_shader_resource : nullptr;
  if (!vs) return unknown(quest_occ::kUnkSlice, quest_occ::kSubVsNull);
  if (vs->override_entry) return unknown(quest_occ::kUnkSlice, quest_occ::kSubVsOverride);
  if (vs->late_module) return unknown(quest_occ::kUnkSlice, quest_occ::kSubVsLate);
  if (vs->uses_vertex_index) return unknown(quest_occ::kUnkSlice, quest_occ::kSubVsVidx);
  const uint64_t code_hash = vs->module_code_hashes[0];
  auto slice_it = s.slices.find(code_hash);
  if (slice_it == s.slices.end()) {
    // (a hash that missed on THIS split frame is not looked up again under the lock until the next one)
    if (auto miss = s.slice_miss.find(code_hash); miss != s.slice_miss.end() && miss->second == s.latch_serial)
      return unknown(quest_occ::kUnkSlice, quest_occ::kSubNoSpirv);
    std::shared_ptr<const std::vector<uint32_t>> words;
    {
      std::lock_guard<std::mutex> lock(g_nd_cull_spirv_mutex);
      if (auto found = g_nd_cull_spirv.find(code_hash); found != g_nd_cull_spirv.end()) words = found->second;
    }
    if (!words) {  // (not cached as a slice: kept modules may arrive later)
      if (s.slice_miss.size() > 65536) s.slice_miss.clear();
      s.slice_miss[code_hash] = s.latch_serial;
      return unknown(quest_occ::kUnkSlice, quest_occ::kSubNoSpirv);
    }
    auto slice = std::make_unique<NdVsSlice>();
    const bool built = slice->Build(words->data(), words->size());
    if (s.slice_logs < 200) {
      ++s.slice_logs;
      NdLog(fmt::format("occ-split slice {} hash={:016X} {}", NdShortName(vs->filename), vs->hash,
                        built ? "ok" : NdVsSlice::RefuseName(slice->refuse())));
    }
    slice_it = s.slices.emplace(code_hash, std::move(slice)).first;
  }
  NdVsSlice& slice = *slice_it->second;
  if (slice.refuse() != NdVsSlice::kOk) return unknown(quest_occ::kUnkSlice, quest_occ::kSubBuild, slice.refuse());
  uint64_t layout_identity = 0;
  std::array<uint64_t, 3> addresses{};
  if (!native_draw_state_cache_.last_push(layout_identity, addresses))
    return unknown(quest_occ::kUnkSlice, quest_occ::kSubPush);
  const auto source = [&](uint64_t address, uint32_t bytes) -> const uint8_t* {
    const NativeUploadBuffer* buffers[2] = {
        &worker_constant_ring_,
        active_frame_slot_ < frame_constant_arenas_.size() ? &frame_constant_arenas_[active_frame_slot_].storage : nullptr};
    for (const NativeUploadBuffer* b : buffers) {
      if (b && b->buffer && b->mapping && b->device_address && address >= b->device_address &&
          address - b->device_address <= b->capacity && bytes <= b->capacity - (address - b->device_address))
        return b->mapping + (address - b->device_address);
    }
    return nullptr;
  };
  const uint32_t vs_bytes = REXCVAR_GET(gta4_native_partial_constant_upload)
                                ? NativeConstantUploadPrefix(vs, kVertexConstantsSize)
                                : kVertexConstantsSize;
  NdSliceBanks banks;
  banks.bank[0] = source(addresses[0], vs_bytes);
  banks.bank_size[0] = banks.bank[0] ? vs_bytes : 0;
  banks.bank[2] = source(addresses[2], uint32_t(sizeof(NativeSharedConstants)));
  banks.bank_size[2] = banks.bank[2] ? uint32_t(sizeof(NativeSharedConstants)) : 0;
  if (!banks.bank[0] || !banks.bank[2]) return unknown(quest_occ::kUnkSlice, quest_occ::kSubBank);
  if (cap) {  // (occ_split_cap.h CapBanks): the words of the 'occ-split vio-bank' line and the banks' buffers
    uint32_t src[2] = {2, 2};
    uint64_t off[2] = {0, 0};
    const uint64_t at[2] = {addresses[0], addresses[2]};
    const NativeUploadBuffer* buffers[2] = {
        &worker_constant_ring_,
        active_frame_slot_ < frame_constant_arenas_.size() ? &frame_constant_arenas_[active_frame_slot_].storage : nullptr};
    for (int b = 0; b < 2; ++b)
      for (uint32_t i = 0; i < 2 && src[b] == 2; ++i)
        if (buffers[i] && buffers[i]->device_address && at[b] >= buffers[i]->device_address &&
            at[b] - buffers[i]->device_address <= buffers[i]->capacity)
          src[b] = i, off[b] = at[b] - buffers[i]->device_address;
    quest_occ::CapBanks(*cap, banks.bank[0], vs_bytes, banks.bank[2], uint32_t(sizeof(NativeSharedConstants)), src, off);
  }
  NdAff aff[2][4];
  for (int eye = 0; eye < 2; ++eye) {
    banks.eye_block = blocks[eye];
    uint8_t why = 0;
    if (!slice.Evaluate(banks, aff[eye], &why)) return unknown(quest_occ::kUnkSlice, quest_occ::kSubEval, why);
  }
  if (cap) {
    std::memcpy(cap->aff, aff, sizeof(cap->aff));
    cap->aff_ok = 1;
    cap->form_eye[1] = s.neg == quest_occ::kNegLeftForms ? 0u : 1u;
  }
  // 4. the slice's position attribute (Location 0) must be the bounds' POSITION 0, FLOAT3 (w = 1)
  const NativeVertexDeclaration* declaration = state->vertex_declaration_resource.get();
  const VertexElement* position = nullptr;
  const VertexElement* bounds_position = nullptr;
  if (declaration)
    for (const VertexElement& element : declaration->elements) {
      if (!position && ConvertVertexUsageToLocation(element.usage, element.usage_index) == 0) position = &element;
      if (!bounds_position && element.usage == 0 && element.usage_index == 0) bounds_position = &element;
    }
  const uint32_t components = position ? GetFloat32VertexElementComponentCount(position->type) : 0;
  if (!position || position != bounds_position) return unknown(quest_occ::kUnkPos, quest_occ::kSubPosAttr);
  if (components != 3) return unknown(quest_occ::kUnkPos, quest_occ::kSubPosComps);
  // 5. the box's corners per eye (negative control 1: the right eye with the left eye's forms)
  double p[8][4];
  quest_occ::BoxCorners(mn, mx, p);
  NdClipVertex corners[2][8];
  for (int eye = 0; eye < 2; ++eye) {
    const int form = s.neg == quest_occ::kNegLeftForms ? 0 : eye;
    for (int k = 0; k < 8; ++k) {
      NdCullClipVertex(aff[form], p[k], true, corners[eye][k]);
      if (!corners[eye][k].ok) return unknown(quest_occ::kUnkCorner);
    }
  }
  if (cap) std::memcpy(cap->corners, corners, sizeof(cap->corners)), cap->corners_ok = 1;
  // 6. per-eye views (negative control 4: the window's top edge moved to its middle)
  if ((info & 2) && s.neg == quest_occ::kNegWinHalf)
    for (VkRect2D& w : windows) {
      const uint32_t half = w.extent.height / 2;
      w.offset.y += int32_t(half);
      w.extent.height -= half;
    }
  NdCullView view[2];
  NdCullViews(*viewport_bits, *scissor_rect, info, windows, command.fixed_function_state, target, view);
  quest_occ::EyeOut out[2];
  for (int eye = 0; eye < 2; ++eye) {
    quest_occ::EyeIn in;
    in.view = view[eye];
    in.win_on = (info & 2) != 0;
    in.win_y0 = windows[eye].offset.y;
    in.dmin = std::bit_cast<float>((*viewport_bits)[4]);
    in.dmax = std::bit_cast<float>((*viewport_bits)[5]);
    out[eye] = quest_occ::ClassifyEye(corners[eye], in);
  }
  sp.word = quest_occ::ComposeWord(out[0], out[1], (info & 2) != 0, (info & 2) != 0);
  if (cap) {
    std::memcpy(cap->view, view, sizeof(cap->view));
    cap->view_ok = 1;
    cap->info = info, cap->win_on = (info & 2) ? 1u : 0u;
    for (int eye = 0; eye < 2; ++eye) {
      cap->win_y0[eye] = windows[eye].offset.y;
      cap->win[eye][0] = windows[eye].offset.x, cap->win[eye][1] = windows[eye].offset.y;
      cap->win[eye][2] = int32_t(windows[eye].extent.width), cap->win[eye][3] = int32_t(windows[eye].extent.height);
      cap->eye_bits[eye] = out[eye].bits;
    }
    cap->dmin = std::bit_cast<float>((*viewport_bits)[4]), cap->dmax = std::bit_cast<float>((*viewport_bits)[5]);
    for (int i = 0; i < 6; ++i) cap->vp[i] = (*viewport_bits)[i];
    for (int i = 0; i < 4; ++i) cap->sc[i] = (*scissor_rect)[i];
  }
  for (int eye = 0; eye < 2; ++eye) {
    std::memcpy(sp.rect[eye], out[eye].rect, sizeof(sp.rect[eye]));
    sp.zn[eye] = out[eye].zn, sp.zf[eye] = out[eye].zf, sp.zp[eye] = out[eye].zp;
  }
  // 7. the per-triangle verdict on 1 of K eligible draws (E8 dry: computed only)
  const bool tri_ok = (s.bits & quest_occ::kSplitTri) && index_bytes && index_count >= 3 && !(index_count % 3) &&
                      (primitive_type == uint32_t(xenos::PrimitiveType::kTriangleList) ||
                       primitive_type == uint32_t(xenos::PrimitiveType::kQuadList) ||
                       (primitive_type == uint32_t(xenos::PrimitiveType::kTriangleFan) && !restart)) &&
                      command.fixed_function_state.polygon_mode == uint32_t(NativePolygonMode::kFill) &&
                      DecodeNativeCullRasterState(command.fixed_function_state.cull_mode).valid() &&
                      !indexed_merge_count_override_;
  if (tri_ok && (++s.tri_count % s.tri_k) == 0) {
    const uint32_t stream_index = position->stream < kVertexStreamCount ? position->stream : 0;
    const auto& stream = state->vertex_streams[stream_index];
    const std::vector<uint8_t>* payload =
        position->stream < kVertexStreamCount && command.vertex_buffers[stream_index] && stream.stride
            ? &command.vertex_buffers[stream_index]->payload
            : nullptr;
    const bool index32 = index_type == VK_INDEX_TYPE_UINT32;
    // the indices are read only from a region named here, count * width inside it; else the pass is skipped for this
    // draw and the reason counted (the line's trirefuse=). The regions RecordIndexedPrimitive selects index_bytes
    // from: this width's host index payload (the default / memo upload), the reordered copy
    // (gta4_native_vertex_cache_order), the fan, the frame's upload ring (quad list, restart, the upload fallback).
    // Each loop reads one width only (the old two-width lambda vectorized into loads of both).
    uint32_t why = quest_occ::kTriIdxSrc;
    if (payload) {
      size_t avail = 0;
      if (const auto* ib = command.index_buffer.get()) {
        const std::vector<uint8_t>& host = index32 ? ib->host_index32_payload : ib->host_index16_payload;
        avail = quest_occ::TriIndexAvail(index_bytes, host.data(), host.size());
        if (!avail && primitive_type == uint32_t(xenos::PrimitiveType::kTriangleList)) {
          DrawIndexedPrimitiveCommand td{};
          if (command.bytes.size() >= sizeof(td)) std::memcpy(&td, command.bytes.data(), sizeof(td));
          const auto found = ib->vertex_cache_ranges.find(uint64_t(td.start_index) << 32 | td.index_count);
          if (found != ib->vertex_cache_ranges.end() && found->second &&
              found->second->state.load(std::memory_order_acquire) == NativeVertexCacheRange::kReady)
            avail = quest_occ::TriIndexAvail(index_bytes, found->second->indices.data(),
                                             found->second->indices.size());
        }
        if (!avail && primitive_type == uint32_t(xenos::PrimitiveType::kTriangleFan))
          if (const std::vector<uint8_t>* fan = ib->triangle_fan_cache.FindBytes(index_bytes))
            avail = quest_occ::TriIndexAvail(index_bytes, fan->data(), fan->size());
      }
      if (!avail) avail = quest_occ::TriIndexAvail(index_bytes, upload_buffer_.mapping, size_t(upload_buffer_.capacity));
      for (size_t k = 0; !avail && k < overflow_upload_buffers_.size(); ++k)
        avail = quest_occ::TriIndexAvail(index_bytes, overflow_upload_buffers_[k].mapping,
                                         size_t(overflow_upload_buffers_[k].capacity));
      why = quest_occ::TriIndexCheck(index_bytes, avail, index_count, index32);
      if (why) s.tri_refuse.Note(why);
    }
    const auto pass = [&](auto width) {
      using Index = decltype(width);
      uint32_t lo = UINT32_MAX, hi = 0;
      quest_occ::TriIndexMinMax<Index>(index_bytes, index_count, lo, hi);
      if (lo > hi || hi - lo >= kNdCullMaxSpan) return;
      const uint32_t span = hi - lo + 1;
      for (int eye = 0; eye < 2; ++eye)
        if (s.vtx[eye].size() < span) s.vtx[eye].resize(span);
      if (s.stamp.size() < span) s.stamp.resize(span, 0);
      if (++s.stamp_serial == 0) {
        std::fill(s.stamp.begin(), s.stamp.end(), 0);
        s.stamp_serial = 1;
      }
      const auto vertex = [&](uint32_t index) {
        const uint32_t slot = index - lo;
        if (s.stamp[slot] == s.stamp_serial) return slot;
        s.stamp[slot] = s.stamp_serial;
        double q[4] = {0.0, 0.0, 0.0, 1.0};
        bool ok = true;
        const int64_t at = int64_t(stream.offset) + (int64_t(index) + int64_t(base_vertex)) * int64_t(stream.stride) +
                           int64_t(position->offset);
        if (at < 0 || uint64_t(at) + 12 > payload->size()) {
          ok = false;
        } else {
          for (uint32_t k = 0; k < 3; ++k) {
            const float value = NdCullGuestFloat(payload->data() + at + k * 4);
            ok &= std::isfinite(value);
            q[k] = value;
          }
        }
        for (int eye = 0; eye < 2; ++eye)
          NdCullClipVertex(aff[s.neg == quest_occ::kNegLeftForms ? 0 : eye], q, ok, s.vtx[eye][slot]);
        return slot;
      };
      uint32_t kept[2] = {0, 0};
      const uint32_t tris = index_count / 3;
      for (uint32_t t = 0; t < tris; ++t) {
        const uint32_t s0 = vertex(quest_occ::TriIndexLoad<Index>(index_bytes, t * 3)),
                       s1 = vertex(quest_occ::TriIndexLoad<Index>(index_bytes, t * 3 + 1)),
                       s2 = vertex(quest_occ::TriIndexLoad<Index>(index_bytes, t * 3 + 2));
        for (int eye = 0; eye < 2; ++eye) {
          if (kept[eye]) continue;  // (one survivor is enough: the eye is not empty)
          const NdClipVertex* tri[3] = {&s.vtx[eye][s0], &s.vtx[eye][s1], &s.vtx[eye][s2]};
          if (NdCullTriangle(view[eye], tri) == kNdKeep) ++kept[eye];
        }
        if (kept[0] && kept[1]) break;
      }
      sp.word |= quest_occ::kSpTri;
      if (!kept[0]) sp.word |= quest_occ::kSpGeL;
      if (!kept[1]) sp.word |= quest_occ::kSpGeR;
      if (cap) cap->tri_ran = 1, cap->tri_lo = lo, cap->tri_hi = hi, cap->tri_n = tris, cap->tri_kept[0] = kept[0],
               cap->tri_kept[1] = kept[1];
    };
    if (why == quest_occ::kTriIdxOk) {
      if (index32)
        pass(uint32_t{});
      else
        pass(uint16_t{});
    }
  }
  finish();
}

// OccOnSlotCompleted (the slot's fence, after the verdicts of this sample frame): the split statistics, with the
// depth grid when the split census' own pass of THIS frame was read (HizOnSlotCompleted ran just before).
void Gta4NativeGraphicsSystem::OccSplitFence(uint32_t slot, bool whole) {
  if (!occ_ || !occ_split_ || slot >= 2) return;
  OccTruthState& o = *occ_;
  OccSplitRecState& s = *occ_split_;
  const OccTruthState::Slot& sl = o.slot[slot];
  if (s.fence_trip.tripped) return;
  quest_occ::DepthGrid grid;  // (the X2 copy 822: the reference of zsrc 0, the second window's of zsrc 2)
  quest_occ::DepthGrid zgrid;  // The P8 source (the reference of zsrc 1 / 2)
  quest_occ::VrsZone zvrs;
  const uint32_t zsrc = sl.split_zsrc;
  // (the slot's own bits / neg - a prop change after this frame's latch never relabels it)
  if (sl.split_bits & quest_occ::kSplitDepth) {
    HizRecState* h = hiz_rec_.get();
    if (sl.split_zcensus) {
      ++s.zrefuse[31];  // the census / cull owned the pass on this frame (once)
    } else {
      if (zsrc) [[unlikely]] {  // The P8-source fold of THIS frame, its verdict, the identity guard
        uint32_t ref = h && h->zs_res[slot].tag == uint32_t(sl.frame) ? h->zs_res[slot].ref : quest_occ::kZrStale;
        const quest_hiz_cull::CullDepth* d = h && h->zs_valid && h->zs_out ? h->zs_out.get() : nullptr;
        if (!ref && (!d || d->tag != uint32_t(sl.frame))) ref = quest_occ::kZrStale;
        if (!ref && !quest_occ::ZIdentOk(s.ids[slot], h->zs_out_read, h->zs_out_owner, d->sw, d->sh))
          ref = quest_occ::kZrIdent;
        if (ref) {
          ++s.zrefuse[quest_occ::kZrBase + std::min<uint32_t>(ref, quest_occ::kZrCount - 1)];
        } else {
          zgrid.ok = d->l0.f && d->l0.w && d->l0.h;
          zgrid.sw = d->sw, zgrid.sh = d->sh, zgrid.f = d->l0.f, zgrid.w = d->l0.w, zgrid.h = d->l0.h;
          for (int e = 0; e < 2; ++e) zgrid.far[e] = d->far[e], zgrid.near[e] = d->near[e];
          zvrs = h->zs_out_vrs;
          s.win.zgpu_ns += d->gpu_ns, ++s.win.zgpu_n;
        }
        if (h) h->zs_valid = false;  // (one frame, one use)
      }
      if (zsrc != quest_occ::kZsrcP8) {
        quest_occ::SplitWindow& zw = zsrc ? s.win822 : s.win;  // (zsrc 2: 822 is the second window's)
        if (h && h->occ_valid && h->occ_out && h->occ_out->tag == uint32_t(sl.frame)) {
          const quest_hiz_cull::CullDepth& d = *h->occ_out;
          grid.ok = d.l0.f && d.l0.w && d.l0.h;
          grid.sw = d.sw, grid.sh = d.sh, grid.f = d.l0.f, grid.w = d.l0.w, grid.h = d.l0.h;
          for (int e = 0; e < 2; ++e) grid.far[e] = d.far[e], grid.near[e] = d.near[e];
          zw.zgpu_ns += d.gpu_ns, ++zw.zgpu_n;
          h->occ_valid = false;  // (one frame, one use)
        } else {
          // the reason is read once and cleared (it was never cleared: one refusal was re-counted on every later
          // frame without a grid); none recorded = [30]
          ++s.zrefuse[h && h->occ_last_refusal ? std::min<uint32_t>(h->occ_last_refusal, 29) : 30];
          if (h) h->occ_last_refusal = 0;
        }
      }
    }
  }
  const quest_occ::DepthGrid *ref_grid = nullptr, *second = nullptr;
  quest_occ::ZsrcPick(zsrc, &zgrid, &grid, &ref_grid, &second);
  s.win.cpu_ns += sl.split_cpu_ns;
  // (occ_split_cap.h): the hit sink only on a frame with records and budget left
  const bool vio = s.cap_slot_on[slot] && s.vio_log && s.VioBudget();
  s.hits.clear();
  s.hits_tag = sl.frame;  // (empty unless this frame captures - vio)
  // the fence-side statistics are timed (fence_ms on the line) and have their own trip
  const auto t0 = std::chrono::steady_clock::now();
  s.win.NoteZsrc(zsrc, zgrid.ok);  // (mode 0 on every frame leaves the window's zsrc fields 0)
  s.win.vrs = zvrs;
  s.win.AddFrame(sl.draws, o.verdicts, !whole, ref_grid->ok ? ref_grid : nullptr, sl.split_neg,
                 quest_occ::kDepthMargin, sl.split_bits, vio ? &s.hits : nullptr);
  if (second) [[unlikely]] {  // 3.1 zsrc 2: the same frame on 822 (no capture: the line's vio= is the reference's)
    s.win822.vrs = zvrs;
    s.win822.AddFrame(sl.draws, o.verdicts, !whole, second->ok ? second : nullptr, sl.split_neg,
                      quest_occ::kDepthMargin, sl.split_bits, nullptr);
  }
  const uint64_t ns =
      uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
  s.win.fence_ns += ns;
  if (s.fence_trip.Step(ns))
    NdLog(fmt::format("occ-split: fence TRIPPED: {:.2f} ms for one sample frame's statistics ({} over {} ms in a row; "
                      "limits {} ms once / {} ms x {}); the split census is off for this launch",
                      double(ns) * 1e-6, s.fence_trip.slow, quest_occ::kFenceSlowNs / 1000000,
                      quest_occ::kFenceOnceNs / 1000000, quest_occ::kFenceSlowNs / 1000000, quest_occ::kFenceRun));
  // (occ_split_cap.h; outside the fence trip's timing): the unknown breakdown of this frame and the first violating
  // draw-eyes of each kind, each with its record (cap=0: the draw had none - a run, no note, or the pool was full).
  if (!s.cap_slot_on[slot]) return;
  const quest_occ::SplitCap* caps = s.caps[slot].data();
  const size_t ncaps = std::min<size_t>(s.cap_used[slot], s.caps[slot].size());
  if (s.unk_top) quest_occ::AddUnknownByModule(sl.draws, o.verdicts, caps, ncaps, s.unk);
  if (!vio) return;
  uint32_t logged = 0;
  for (const quest_occ::VioHit& h : s.hits) {
    if (h.kind >= quest_occ::kVioKinds || h.k >= sl.draws.size() || h.k >= o.verdicts.size()) continue;
    ++s.vio_seen[h.kind];
    if (s.vio_done[h.kind] >= s.vio_log || logged >= quest_occ::kVioPerFence) continue;
    const quest_occ::Draw& d = sl.draws[h.k];
    const quest_occ::SplitCap* c = d.sp.cap && d.sp.cap <= ncaps ? &caps[d.sp.cap - 1] : nullptr;
    if (!c) ++s.vio_nocap;
    const quest_occ::QueryResult none{};
    const size_t q = 2 * size_t(h.k);
    if (!s.launch)  // (the per-launch token of the lines: ids restart at 0 on every launch)
      s.launch = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                              std::chrono::system_clock::now().time_since_epoch()).count()) | 1u;
    for (const std::string& line : quest_occ::FormatVio(s.launch, s.vio_id, h, sl.frame, d, o.verdicts[h.k],
                                                         q < o.results.size() ? o.results[q] : none,
                                                         q + 1 < o.results.size() ? o.results[q + 1] : none, c))
      NdLog(line);
    ++s.vio_id, ++s.vio_done[h.kind], ++logged;
  }
  if (!s.VioBudget() && !s.vio_spent_logged) {
    s.vio_spent_logged = true;
    NdLog(fmt::format("occ-split vio: budget spent ({} per kind; seen vf {} vz {} vt {} while capturing, {} logged "
                      "without a record); capture off for this launch",
                      s.vio_log, s.vio_seen[0], s.vio_seen[1], s.vio_seen[2], s.vio_nocap));
  }
}

// After each 'occ-truth' line: the split census' line of the same window.
void Gta4NativeGraphicsSystem::OccSplitLog() {
  if (!occ_split_ || !occ_split_->win.frames) return;
  OccSplitRecState& s = *occ_split_;
  bool keep = false;
  {
    std::lock_guard<std::mutex> lock(g_nd_cull_spirv_mutex);
    keep = !g_nd_cull_spirv.empty();
  }
  std::string zr;
  for (uint32_t k = 0; k < s.zrefuse.size(); ++k)
    if (s.zrefuse[k]) zr += fmt::format("{}{}:{}", zr.empty() ? "" : ",", k, s.zrefuse[k]);
  // The depth reference's fields only when a frame of the window had gta4_quest_occ_split_zsrc != 0
  const std::string ztail =
      s.win.zs_frames || s.win.zmix
          ? quest_occ::FormatZsrcTail(s.win, s.win822.frames ? &s.win822 : nullptr)
          : std::string();
  NdLog(quest_occ::FormatSplitLine(s.win, s.tri_k, quest_occ::kDepthMargin, keep) + ztail +
        fmt::format(" zrefuse={}", zr.empty() ? "-" : zr) + s.tri_refuse.Token());
  // (occ_split_cap.h): the window's unknown breakdown
  if (s.unk_top && !s.unk.empty()) NdLog(quest_occ::FormatUnkLine(s.unk, s.unk_top));
  s.unk.clear();
  s.win = {};
  s.win822 = {};
  s.zrefuse = {};
  s.tri_refuse = {};
}

// gta4_quest_occ_truth_ctl bit 4; quest/occ/occ_ctl_logic.h DumpScopes / DumpRec: the dump of a read census frame whose
// controls counted (hot > 0) or whose split fence logged violation hits (the capture's hit sink of THIS frame:
// gta4_quest_occ_split_vio_log > 0 with budget left). 'occ-truth dump v=1 n= frame= slot= draws= ctl= hits= nzctl=
// recs= scopes=' then 'occ-truth dump-q v=1 n= part= q=...' lines of 8 records: each hit (hit-<kind><eye>, pool d = the
// census pool, its slot 2k), its census neighbours k +- 2 (near), its draw's controls (empty / twin, pool c, slot 2j),
// every nonzero control; at most kDumpRecMax records. Returns true when it logged.
bool Gta4NativeGraphicsSystem::OccCtlDump(uint32_t slot, uint32_t hot) {
  if (!occ_ || slot >= 2) return false;
  const OccTruthState& o = *occ_;
  const OccTruthState::Slot& sl = o.slot[slot];
  const std::vector<quest_occ::VioHit>* hits =
      occ_split_ && occ_split_->hits_tag == sl.frame && !occ_split_->hits.empty() ? &occ_split_->hits : nullptr;
  if (!hot && !hits) return false;
  const uint32_t n = uint32_t(sl.draws.size()), nc = uint32_t(sl.ctls.size());
  const quest_occ::QueryResult none{};
  const auto qd = [&](size_t i) -> const quest_occ::QueryResult& { return i < o.results.size() ? o.results[i] : none; };
  const auto qc = [&](size_t i) -> const quest_occ::QueryResult& {
    return i < o.ctl_results.size() ? o.ctl_results[i] : none;
  };
  std::vector<std::string> recs;
  std::unordered_map<uint64_t, bool> listed;  // (pool << 32 | index): each slot once
  bool capped = false;
  const auto add_draw = [&](const char* what, uint32_t k) {
    if (k >= n || !listed.emplace(uint64_t(k), true).second) return;
    if (recs.size() >= quest_occ::kDumpRecMax) return void(capped = true);
    const quest_occ::Draw& d = sl.draws[k];
    recs.push_back(quest_occ::DumpRec(what, k, 'd', 2 * k, d.mode, d.cls, d.sp.scope, qd(2 * size_t(k)),
                                      qd(2 * size_t(k) + 1)));
  };
  const auto add_ctl = [&](uint32_t j) {
    if (j >= nc || !listed.emplace(1ull << 32 | j, true).second) return;
    if (recs.size() >= quest_occ::kDumpRecMax) return void(capped = true);
    const quest_occ::CtlRec& c = sl.ctls[j];
    const quest_occ::Draw* d = c.draw < n ? &sl.draws[c.draw] : nullptr;
    recs.push_back(quest_occ::DumpRec(quest_occ::CkName(c.kind), c.draw, 'c', 2 * j, c.mode, d ? d->cls : 0,
                                      d ? d->sp.scope : 0, qc(2 * size_t(j)), qc(2 * size_t(j) + 1)));
  };
  uint32_t nhits = 0;
  if (hits)
    for (const quest_occ::VioHit& h : *hits) {
      if (h.k >= n || h.kind >= quest_occ::kVioKinds) continue;
      ++nhits;
      const std::string what = std::string("hit-") + quest_occ::kVioName[h.kind] + char('0' + (h.eye & 1));
      add_draw(what.c_str(), h.k);
      for (uint32_t k = h.k >= 2 ? h.k - 2 : 0; k <= h.k + 2 && k < n; ++k) add_draw("near", k);
      for (uint32_t j = 0; j < nc; ++j)
        if (sl.ctls[j].draw == h.k) add_ctl(j);
    }
  for (uint32_t j = 0; j < nc; ++j) {
    const quest_occ::CtlAnswer a = quest_occ::CtlJudge(sl.ctls[j].mode, qc(2 * size_t(j)), qc(2 * size_t(j) + 1));
    if (a.l == quest_occ::kCaNonzero || a.r == quest_occ::kCaNonzero) add_ctl(j);
  }
  NdLog(fmt::format("occ-truth dump v=1 n={} frame={} slot={} draws={} ctl={} hits={} nzctl={} recs={}{} scopes={}",
                    o.dumps, sl.frame, slot, n, nc, nhits, hot, recs.size(), capped ? "+" : "",
                    quest_occ::DumpScopes(sl.draws.data(), n)));
  for (size_t i = 0; i < recs.size(); i += 8) {
    std::string line = fmt::format("occ-truth dump-q v=1 n={} part={}", o.dumps, i / 8);
    for (size_t k = i; k < recs.size() && k < i + 8; ++k) line += ' ', line += recs[k];
    NdLog(line);
  }
  return true;
}
