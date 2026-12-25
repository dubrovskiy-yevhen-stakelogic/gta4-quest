// Pipeline statistics per title render scope, gta4_quest_nd_stats N (every N-th recorded frame; 0 =
// off). Part of quest/deferred (see nd_common.inc).
//
// Every vkCmdBeginRendering of a title scope in RecordNativeFrame (the scopes
// native_gpu_scope_summary_ sees) opens a scope record; inside it, each run of
// draws of one class (G-buffer / stencil mark / local light / sun / ambient
// volume / ps41 / other) gets its own VK_QUERY_TYPE_PIPELINE_STATISTICS query
// (begun before the run's first draw, ended at the class change or right before
// vkCmdEndRendering). Classes come from NdClassifyDraw (nd_common.inc): gbuf =
// draws into this frame's G-buffer target (MRT RT0..RT2 + depth) before the first
// light pass, not the title's kSceneToGBuffer marker. The queries sit inside
// the LEFT scope: the stereo layer replays the right eye after
// vkCmdEndRendering without them, so the value of
// an EYE / MIX / SHR scope is one eye (the left). Exceptions, marked in the key:
//   EMV  a scope begun as one multiview pass (debug.gta4.multiview 1): the query
//        spans 2 indices, both are read and summed -> BOTH eyes; px_window is
//        then the left + right areas;
//   dead-skipped scopes are never begun: no queries, counted in dead=.
// fov=1: the left scope ran with the VRS rate map (debug.gta4.vrs > 0): FS
// invocations are then coarse (one per 2x2 / 4x4 in the periphery), fs_per_px
// and gbuf_overdraw undercount pixel work. Take FS / overdraw with
// setprop debug.gta4.vrs 0. On Adreno (binned rendering) vs= / prim_in= /
// prim_out= may include the binning pass: uncalibrated until draw_floor_bench
// (iaPrims / vsInv / clipPrims vs known geometry) gives the ratio.
// Host passes (resolve-convert, materialize, depth handoff) are not counted.
//
// Results are read after the frame slot's fence (CompleteNativeFrameSlot),
// without waiting. Log (GTA4ND), one line per scope with draws:
//   stats f=<frame> s=<scope#> cmd=<first command> key=<kind>:<w>x<h>:c<formats>:d<format>:<ps1>[+<ps2>]
//         fs=<FS invocations> vs=<VS invocations> prim_in=<clipping invocations>
//         prim_out=<clipping primitives> px_window=<render area px of the measured eye(s)>
//         fs_per_px=<fs/px_window> draws=<n> views=<1|2> fov=<0|1> vrs=<level>
//         [<class>_fs=.. <class>_draws=.. for each class present]
//   kind: EYE (eye scope), EMV (eye scope, multiview: both eyes), MIX (mixed),
//         SHR (shared), UNK (not seen by stereo);
//   formats: VkFormat numbers as in debug.gta4.gpu_scopes keys (37 RGBA8, 97 RGBA16F, 130 D32S8).
// and one summary line per sampled frame:
//   stats-frame f=<frame> scopes=<n> queries=<used> overflow=<dropped segments>
//         fs=<all> gbuf_fs=<..> gbuf_px=<..> gbuf_overdraw=<gbuf_fs/gbuf_px> gbuf_scopes=<n>
//         gbuf_targets=<distinct> mark_fs=.. light_fs=.. sun_fs=.. amb_fs=.. ps41_fs=..
//         other_fs=.. prim_in=.. prim_out=.. vs=.. mv_scopes=<n> fov_scopes=<n>
//         gbuf_fov=<0|1> vrs=<level> dead=<n> skipped_pending=<frames whose slot was
//         still unread> not_ready=<reads that failed>
//   gbuf_px counts each distinct G-buffer target (attachment views + render area)
//   once per frame, so a G-buffer split into several scopes is not divided by the
//   scope count.
// Needs the device feature: launch with --gta4_quest_nd_stats_feature=true.
// A/B check that the queries do not move GPU timings: debug.gta4.gpu_scopes 1
// with gta4_quest_nd_stats 0 vs 1 (queries EVERY frame; 1 in 300 frames would
// not show in averaged timings), same scope keys (plan R0).

// ::quest_nd::PipelineStatisticsQueryEnabled() (vulkan_device.cpp, global scope) is declared
// in graphics_system.cpp next to quest_stereo: this file sits inside rex::graphics::gta4_native.

bool Gta4NativeGraphicsSystem::NdStatsBeginFrame(VkCommandBuffer command_buffer) {
  NdState& s = *nd_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device =
      vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vulkan_device || !command_buffer) return false;
  if (s.stats_supported < 0) {
    // What the device was created with (not the physical device's support).
    s.stats_supported = ::quest_nd::PipelineStatisticsQueryEnabled() ? 1 : 0;
    NdLog(s.stats_supported
              ? std::string("stats: pipelineStatisticsQuery enabled")
              : std::string("stats: pipelineStatisticsQuery NOT enabled on the device, stats off "
                            "(relaunch with --gta4_quest_nd_stats_feature=true)"));
  }
  if (!s.stats_supported) return false;
  const uint32_t slot_index = active_frame_slot_ & 1u;
  NdState::StatsSlot& slot = s.stats_slots[slot_index];
  if (slot.pending) {
    ++s.stats_skipped_pending;  // the slot's last results were never read (no completion)
    slot.pending = false;
  }
  const auto& dfn = vulkan_device->functions();
  if (!slot.pool) {
    VkQueryPoolCreateInfo create_info{};
    create_info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    create_info.queryType = VK_QUERY_TYPE_PIPELINE_STATISTICS;
    create_info.queryCount = kNdStatsQueries;
    create_info.pipelineStatistics = kNdStatsFlags;
    if (dfn.vkCreateQueryPool(vulkan_device->device(), &create_info, nullptr, &slot.pool) !=
        VK_SUCCESS) {
      slot.pool = VK_NULL_HANDLE;
      s.stats_supported = 0;
      NdLog("stats: vkCreateQueryPool(PIPELINE_STATISTICS) failed, stats off");
      return false;
    }
  }
  dfn.vkCmdResetQueryPool(command_buffer, slot.pool, 0, kNdStatsQueries);
  slot.used = 0;
  slot.overflow = 0;
  slot.dead_scopes = 0;
  slot.scopes.clear();
  slot.segments.clear();
  slot.frame = s.frame;
  slot.submitted = diagnostic_submitted_frame_;
  slot.pending = false;
  s.stats_slot = slot_index;
  s.scope_open = s.segment_open = false;
  return true;
}

// Right after a title scope's vkCmdBeginRendering (the deferred-clear begin
// included). Only the scope record: the first query begins with its first draw.
void Gta4NativeGraphicsSystem::NdScopeBegin(VkCommandBuffer command_buffer,
                                            const VkRenderingInfo& info,
                                            const NativeRenderingTarget& target,
                                            size_t command_index) {
  if (!nd_stats_frame_ || !nd_) return;
  NdState& s = *nd_;
  NdState::StatsSlot& slot = s.stats_slots[s.stats_slot];
  NdState::StatsScope scope;
  scope.command_index = uint32_t(command_index);
  scope.width = info.renderArea.extent.width;
  scope.height = info.renderArea.extent.height;
  scope.px_window = uint64_t(scope.width) * scope.height;
  VkRect2D area = info.renderArea;
#if REX_PLATFORM_ANDROID
  // What the stereo layer did with the begin that just ran (dead skip,
  // multiview, rate map); the treatment for the eye areas.
  const uint32_t begun = quest_stereo::NdScopeInfo(command_buffer);
  if (begun & kNdScopeDead) {
    // Never begun, its draws are dropped: no record, no queries.
    ++slot.dead_scopes;
    s.scope_open = s.segment_open = false;
    return;
  }
  const quest_stereo::ScopeTreatment treatment =
      quest_stereo::GetScopeTreatment(command_buffer, info);
  scope.kind = treatment.kind;
  scope.mv = (begun & kNdScopeMultiview) != 0;
  scope.fov = (begun & kNdScopeFoveated) != 0;
  scope.vrs = (begun >> 8) & 0xFFu;
  if (treatment.kind == 1 || treatment.kind == 2 || treatment.kind == 3) {
    area = treatment.left_area;
    scope.px_window = uint64_t(treatment.left_area.extent.width) * treatment.left_area.extent.height;
  }
  if (scope.mv) {
    scope.px_window +=
        uint64_t(treatment.right_area.extent.width) * treatment.right_area.extent.height;
  }
#else
  (void)command_buffer;
#endif
  uint64_t target_id = NdMix(0x5C, NativeVulkanHandleIdentity(target.depth_view));
  for (uint32_t index = 0; index < kRenderTargetCount; ++index)
    target_id = NdMix(target_id, (target.color_attachment_mask & (1u << index))
                                     ? NativeVulkanHandleIdentity(target.color_views[index])
                                     : 0);
  target_id = NdMix(target_id, uint64_t(uint32_t(area.offset.x)) << 32 | uint32_t(area.offset.y));
  target_id = NdMix(target_id, uint64_t(area.extent.width) << 32 | area.extent.height);
  scope.target_id = target_id;
  std::string attachments = "c";
  for (uint32_t index = 0; index < kRenderTargetCount; ++index) {
    if (!(target.color_attachment_mask & (1u << index))) continue;
    if (scope.color_count) attachments += ',';
    attachments += std::to_string(int(target.color_formats[index]));
    ++scope.color_count;
  }
  if (target.depth_stencil_attachment_active && target.depth_surface) {
    attachments += ":d" + std::to_string(int(target.depth_format));
    scope.depth = true;
  }
  scope.attachments = std::move(attachments);
  scope.first_segment = uint32_t(slot.segments.size());
  slot.scopes.push_back(std::move(scope));
  s.scope_open = true;
  s.segment_open = false;
}

// Right before a title scope's vkCmdEndRendering.
void Gta4NativeGraphicsSystem::NdScopeEnd(VkCommandBuffer command_buffer) {
  if (!nd_stats_frame_ || !nd_) return;
  NdState& s = *nd_;
  if (!s.scope_open) return;
  NdState::StatsSlot& slot = s.stats_slots[s.stats_slot];
  if (s.segment_open && !slot.segments.empty()) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    vulkan_provider->vulkan_device()->functions().vkCmdEndQuery(command_buffer, slot.pool,
                                                                slot.segments.back().query);
  }
  s.scope_open = s.segment_open = false;
}

// Before every draw command is recorded (inside its scope): census reset of
// the VS constant capture, statistics segment per draw class.
void Gta4NativeGraphicsSystem::NdBeforeDraw(VkCommandBuffer command_buffer,
                                            const NativeCommand& command,
                                            const NativeRenderingTarget& target) {
  nd_vs_bank_valid_ = false;
  nd_r7_draw_ = nullptr;  // R7 probes (nd_probe.inc): chosen per draw command
  if (nd_r7_frame_) NdR7BeforeDraw(command, target);
  // R7 v2 E9 run probe (nd_probe.inc): a member to leave out / a head to widen.
  nd_e9_skip_ = nd_e9_head_ = nullptr;
  if (nd_e9_frame_) NdE9BeforeDraw(command, target);
  // R7 v2 E8 triangle-cull probe (nd_cull_probe.inc): after R7 / E9 chose (conflicts).
  nd_cull_draw_ = nullptr;
  if (nd_cull_frame_) NdCullBeforeDraw(command, target);
  // R7 v2 D3 GPU cull (nd_gcull.inc): after E8 (conflicts), before the A-full feed.
  nd_gc_draw_ = nd_gc_ind_ = nullptr;
  if (nd_gc_frame_) NdGcBeforeDraw(command, target);
  // R7 v2 A-full S8 (nd_af_block.inc): the runs (title order), the member to note.
  // (C-1 live: a native draw's record view on the slow path is no feed member -- the worker's A-full writer never saw
  // it and the carrier ended the run, as it ends the look-ahead: quest/ndp/ndp_live.inc)
  if (nd_af_block_frame_) {
    if (&command == ndp_view_cmd_) [[unlikely]] {
      // (S2: a G native's view joins the feed -- NdAfBlockBeforeNative -- so the blocks of the G member keys exist
      // for the head walk across carriers; an atlas native's slow view stays out, as before)
      if (ndp_view_feed_) NdAfBlockBeforeNative(command, target);
      else nd_af_member_ = nullptr;
    } else {
      NdAfBlockBeforeDraw(command, target);
    }
  }
  // R7 v2 A-full S9 (nd_af_runs.inc): the recorder's run prediction at an observed head.
  if (nd_af_runs_frame_) NdAfRunsBeforeDraw(command, target);
  if (!nd_stats_frame_ || !nd_) return;
  NdState& s = *nd_;
  // G-buffer by target (NdClassifyDraw, nd_common.inc), as the census counts it;
  // every draw, so the frame's G-buffer state follows title order.
  const uint8_t cls = NdClassifyDraw(command, target);
  if (!s.scope_open) return;
  NdState::StatsSlot& slot = s.stats_slots[s.stats_slot];
  const NativeShader* ps =
      command.pipeline_state ? command.pipeline_state->pixel_shader_resource : nullptr;
  NdState::StatsScope& scope = slot.scopes.back();
  ++scope.draws;
  ++scope.class_draws[cls];
  if (ps) {
    for (uint32_t i = 0; i < 2; ++i) {
      if (scope.ps[i] == ps) break;
      if (!scope.ps[i]) {
        scope.ps[i] = ps;
        scope.ps_name[i] = std::string(NdShortName(ps->filename));
        break;
      }
    }
  }
  if (s.segment_open && cls == s.segment_class) return;
  const auto& dfn =
      static_cast<ui::vulkan::VulkanProvider*>(provider_.get())->vulkan_device()->functions();
  if (s.segment_open) {
    dfn.vkCmdEndQuery(command_buffer, slot.pool, slot.segments.back().query);
    s.segment_open = false;
  }
  if (slot.used + 2 > kNdStatsQueries) {
    ++slot.overflow;
    return;
  }
  dfn.vkCmdBeginQuery(command_buffer, slot.pool, slot.used, 0);
  slot.segments.push_back({slot.used, cls, scope.mv});
  ++scope.segments;
  slot.used += 2;  // a multiview scope would use two consecutive queries
  s.segment_open = true;
  s.segment_class = cls;
}

void Gta4NativeGraphicsSystem::NdStatsReport(uint32_t slot_index) {
  NdState& s = *nd_;
  NdState::StatsSlot& slot = s.stats_slots[slot_index];
  slot.pending = false;
  if (!slot.pool || slot.segments.empty()) return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device =
      vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vulkan_device) return;
  // One query (kNdStatsValues uint64) per segment, two for a multiview
  // segment (one index per view; the implementation may put the whole sum in
  // the first and 0 in the second, or split it: the sum is right either way).
  std::vector<std::array<uint64_t, kNdStatsValues>> values(slot.segments.size());
  for (size_t i = 0; i < slot.segments.size(); ++i) {
    const uint32_t count = slot.segments[i].mv ? 2u : 1u;
    std::array<std::array<uint64_t, kNdStatsValues>, 2> pair{};
    const VkResult result = vulkan_device->functions().vkGetQueryPoolResults(
        vulkan_device->device(), slot.pool, slot.segments[i].query, count, sizeof(pair),
        pair.data(), sizeof(pair[0]), VK_QUERY_RESULT_64_BIT);
    for (uint32_t v = 0; v < kNdStatsValues; ++v) values[i][v] = pair[0][v] + pair[1][v];
    if (result != VK_SUCCESS) {
      ++s.stats_not_ready;
      NdLog(fmt::format("stats f={} not ready (segment {} of {}): result {}", slot.frame, i,
                        slot.segments.size(), int(result)));
      return;
    }
  }
  // Values in bit order: VS invocations, clipping invocations, clipping
  // primitives, FS invocations.
  enum { kVs, kPrimIn, kPrimOut, kFs };
  std::array<uint64_t, kNdClassCount> class_fs{};
  uint64_t total_fs = 0, total_vs = 0, total_in = 0, total_out = 0;
  uint64_t gbuf_fs = 0, gbuf_px = 0;
  uint32_t reported = 0, gbuf_scopes = 0, mv_scopes = 0, fov_scopes = 0, vrs = 0;
  bool gbuf_fov = false;
  std::vector<uint64_t> gbuf_targets;
  for (size_t scope_index = 0; scope_index < slot.scopes.size(); ++scope_index) {
    const NdState::StatsScope& scope = slot.scopes[scope_index];
    if (!scope.segments) continue;
    std::array<uint64_t, kNdStatsValues> sum{};
    std::array<uint64_t, kNdClassCount> fs_by_class{};
    for (uint32_t k = 0; k < scope.segments; ++k) {
      const size_t segment = scope.first_segment + k;
      if (segment >= values.size()) break;
      for (uint32_t v = 0; v < kNdStatsValues; ++v) sum[v] += values[segment][v];
      fs_by_class[slot.segments[segment].cls] += values[segment][kFs];
    }
    const char* kind = scope.mv            ? "EMV"
                       : scope.kind == 1 ? "EYE"
                       : scope.kind == 2 ? "MIX"
                       : scope.kind == 3 ? "SHR"
                                         : "UNK";
    std::string key = fmt::format("{}:{}x{}:{}", kind, scope.width, scope.height, scope.attachments);
    key += ':';
    key += scope.ps_name[0].empty() ? std::string("-") : scope.ps_name[0];
    if (!scope.ps_name[1].empty()) key += "+" + scope.ps_name[1];
    std::string line = fmt::format(
        "stats f={} s={} cmd={} key={} fs={} vs={} prim_in={} prim_out={} px_window={} "
        "fs_per_px={:.2f} draws={} views={} fov={} vrs={}",
        slot.frame, scope_index, scope.command_index, key, sum[kFs], sum[kVs], sum[kPrimIn],
        sum[kPrimOut], scope.px_window,
        scope.px_window ? double(sum[kFs]) / double(scope.px_window) : 0.0, scope.draws,
        scope.mv ? 2 : 1, int(scope.fov), scope.vrs);
    for (uint32_t c = 0; c < kNdClassCount; ++c) {
      if (!scope.class_draws[c]) continue;
      line += fmt::format(" {}_fs={} {}_draws={}", kNdClassNames[c], fs_by_class[c],
                          kNdClassNames[c], scope.class_draws[c]);
      class_fs[c] += fs_by_class[c];
    }
    NdLog(line);
    ++reported;
    total_fs += sum[kFs];
    total_vs += sum[kVs];
    total_in += sum[kPrimIn];
    total_out += sum[kPrimOut];
    mv_scopes += scope.mv;
    fov_scopes += scope.fov;
    vrs = std::max(vrs, scope.vrs);
    if (scope.class_draws[kNdClassGbuf]) {
      gbuf_fs += fs_by_class[kNdClassGbuf];
      ++gbuf_scopes;
      gbuf_fov |= scope.fov;
      // Each distinct G-buffer target once (a G-buffer split into several
      // scopes would otherwise divide the overdraw by the scope count).
      if (std::find(gbuf_targets.begin(), gbuf_targets.end(), scope.target_id) ==
          gbuf_targets.end()) {
        gbuf_targets.push_back(scope.target_id);
        gbuf_px += scope.px_window;
      }
    }
  }
  NdLog(fmt::format(
      "stats-frame f={} submitted={} scopes={} queries={} overflow={} fs={} gbuf_fs={} gbuf_px={} "
      "gbuf_overdraw={:.2f} gbuf_scopes={} gbuf_targets={} mark_fs={} light_fs={} sun_fs={} "
      "amb_fs={} ps41_fs={} other_fs={} prim_in={} prim_out={} vs={} mv_scopes={} fov_scopes={} "
      "gbuf_fov={} vrs={} dead={} skipped_pending={} not_ready={}",
      slot.frame, slot.submitted, reported, slot.used, slot.overflow, total_fs, gbuf_fs, gbuf_px,
      gbuf_px ? double(gbuf_fs) / double(gbuf_px) : 0.0, gbuf_scopes, gbuf_targets.size(),
      class_fs[kNdClassMark], class_fs[kNdClassLight], class_fs[kNdClassSun],
      class_fs[kNdClassAmb], class_fs[kNdClassPs41], class_fs[kNdClassOther], total_in, total_out,
      total_vs, mv_scopes, fov_scopes, int(gbuf_fov), vrs, slot.dead_scopes,
      s.stats_skipped_pending, s.stats_not_ready));
}
