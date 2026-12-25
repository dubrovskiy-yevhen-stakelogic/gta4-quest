// Plan 4 (gta4_quest_occ_truth_ps, default 0; DIAGNOSTIC only, the picture never changes): the renderer's part of the
// second truth instrument - the census on PIPELINE_STATISTICS queries (quest/occ/occ_ps_logic.h; the stereo layer's
// part: quest/occ/occ_stereo.inc). Included by graphics_system.cpp right after quest/occ/occ_truth_rec.inc (namespace
// rex::graphics::gta4_native).
//
// PGO (quest/ndp/tests/c0_pgo_check.py): the existing functions of occ_truth_rec.inc only CALL the six hooks below,
// unconditionally - [[gnu::noinline]] and noexcept (graphics_system.h), so no caller gains a block, an edge, a select or
// an unwind edge. All state is in this file's own object (no member is added to Gta4NativeGraphicsSystem or
// OccTruthState).
//   OccPsLatch     OccLatch, a census sample frame, before quest_stereo::OccArm: off (cvar 0) one cvar read and return;
//                  else the refusals (no device feature / nd_stats on / no pool: the one-shot refuses the frame), the
//                  pools' reset, the one-shot (pools, mode, ramp cap).
//   OccPsFrameEnd  OccFrameEnd after OccDisarm: the mode the stereo layer ran, its skip / over counts.
//   OccPsFence     OccOnSlotCompleted after the census pool's read, before the verdicts: a PS frame's census pool read
//                  (no wait), its answers' FS into the census results (the verdicts / split census read them as
//                  before), the window; an occlusion frame is only noted (mixing).
//   OccPsCtlFence  OccCtlFence after the control pool's read, before CtlWindow::AddFrame: the PS control pool instead.
//   OccPsLog       the 5-s line block: 'occ-truth ps v=1 ...' when the window saw a PS frame or a PS refusal.
//   OccPsRelease   OccRelease: the pools.
// The per-frame time trip is the census' own (a PS frame is a census sample frame: OccFrameEnd / OccOnSlotCompleted's
// CPU / GPU rule latches the census off); the launch's first kPsRampFrames PS frames bracket <= kPsRampDraws draws.

REXCVAR_DEFINE_UINT32(gta4_quest_occ_truth_ps, 0, "GTA IV/Diagnostics",
                      "Second truth instrument (diagnostic): 1 = the census frames of gta4_quest_occ_truth "
                      "bracket every census draw and control with a PIPELINE_STATISTICS query instead of an occlusion "
                      "query (the answer: fragment shader invocations; IA / VS counters self-check); 2 = only the "
                      "draws out in an eye and every 16th. Needs the launch flag --gta4_quest_nd_stats_feature=true "
                      "(else the census frames are refused, counted) and gta4_quest_nd_stats 0. GTA4ND 'occ-truth ps' "
                      "line. 0 = off (the occlusion census as before). Hot reload")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
struct OccPsState {
  const ui::vulkan::VulkanDevice* device = nullptr;
  bool tried = false, ok = false;
  bool logged_feat = false, logged_stats = false;
  VkQueryPool census[2] = {}, ctl[2] = {};  // per frame slot: 2 x quest_occ::kCapMax / 2 x quest_occ::kCtlCapMax
  struct Slot {
    bool primed = false, engaged = false, ramp = false;
    uint32_t mode = 0;
    uint64_t frame = 0, skip = 0, over = 0;
  } slot[2];
  bool fence_ps[2] = {};  // OccPsFence -> OccPsCtlFence of the same read
  uint64_t frames_read = 0;  // PS frames read this launch (the ramp)
  quest_occ::PsWindow win;
  std::vector<uint64_t> words;
  std::vector<quest_occ::PsAnswer> ans, cans;
};
OccPsState g_occ_ps;

// The pools, once per launch (the device is the census' own).
bool OccPsPools(const ui::vulkan::VulkanDevice* vd) {
  OccPsState& p = g_occ_ps;
  if (p.tried) return p.ok;
  p.tried = true;
  p.device = vd;
  const auto& dfn = vd->functions();
  VkQueryPoolCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  info.queryType = VK_QUERY_TYPE_PIPELINE_STATISTICS;
  info.pipelineStatistics = quest_occ::kPsStatBits;
  for (uint32_t k = 0; k < 2; ++k) {
    info.queryCount = 2 * quest_occ::kCapMax;
    if (dfn.vkCreateQueryPool(vd->device(), &info, nullptr, &p.census[k]) != VK_SUCCESS) p.census[k] = VK_NULL_HANDLE;
    info.queryCount = 2 * quest_occ::kCtlCapMax;
    if (dfn.vkCreateQueryPool(vd->device(), &info, nullptr, &p.ctl[k]) != VK_SUCCESS) p.ctl[k] = VK_NULL_HANDLE;
  }
  p.ok = p.census[0] && p.census[1] && p.ctl[0] && p.ctl[1];
  NdLog(p.ok ? fmt::format("occ-truth ps: pools ready (PIPELINE_STATISTICS 0x{:x}: 2 x {} census + 2 x {} control "
                           "queries; ramp {} frames x {} draws)",
                           quest_occ::kPsStatBits, 2 * quest_occ::kCapMax, 2 * quest_occ::kCtlCapMax,
                           quest_occ::kPsRampFrames, quest_occ::kPsRampDraws)
             : std::string("occ-truth ps: pool creation FAILED: every PS census frame is refused (ref pool)"));
  return p.ok;
}
}  // namespace

void Gta4NativeGraphicsSystem::OccPsLatch(VkCommandBuffer command_buffer, uint32_t slot) noexcept {
  const uint32_t mode = quest_occ::PsModeOf(REXCVAR_GET(gta4_quest_occ_truth_ps));
  if (!mode) [[likely]] return;  // (the stereo layer's one-shot is empty: OccArm's last take cleared it)
  OccPsState& p = g_occ_ps;
  if (!occ_ || slot >= 2) return;
  OccTruthState& s = *occ_;
  p.slot[slot] = OccPsState::Slot{};
  const auto refuse = [&](uint32_t why) {
    p.win.NoteRefused(why);
#if REX_PLATFORM_ANDROID
    quest_stereo::OccPsNext(VK_NULL_HANDLE, VK_NULL_HANDLE, mode, 0, true);
#endif
  };
  if (!::quest_nd::PipelineStatisticsQueryEnabled()) {
    if (!p.logged_feat) {
      p.logged_feat = true;
      NdLog("occ-truth ps: REFUSED: the device did not enable pipelineStatisticsQuery (launch with "
            "--gta4_quest_nd_stats_feature=true); PS census frames are not sampled (ref feat)");
    }
    return refuse(quest_occ::kPrFeat);
  }
  if (REXCVAR_GET(gta4_quest_nd_stats)) {
    if (!p.logged_stats) {
      p.logged_stats = true;
      NdLog("occ-truth ps: REFUSED while gta4_quest_nd_stats != 0 (its PIPELINE_STATISTICS queries would nest the "
            "census'); PS census frames are not sampled (ref stats)");
    }
    return refuse(quest_occ::kPrStats);
  }
  if (!s.device || !OccPsPools(s.device)) return refuse(quest_occ::kPrPool);
  if (REXCVAR_GET(gta4_quest_occ_truth_precise)) p.win.NoteRefused(quest_occ::kPrPrecise);  // (counted, not refused)
  const auto& dfn = s.device->functions();
  dfn.vkCmdResetQueryPool(command_buffer, p.census[slot], 0, 2 * s.cap);
  if (REXCVAR_GET(gta4_quest_occ_truth_ctl) & (quest_occ::kCtlEmpty | quest_occ::kCtlTwin))
    dfn.vkCmdResetQueryPool(command_buffer, p.ctl[slot], 0, 2 * quest_occ::kCtlCapMax);
  OccPsState::Slot& ps = p.slot[slot];
  ps.primed = true;
  ps.mode = mode;
  ps.frame = s.slot[slot].frame;
  ps.ramp = p.frames_read < quest_occ::kPsRampFrames;
#if REX_PLATFORM_ANDROID
  quest_stereo::OccPsNext(p.census[slot], p.ctl[slot], mode, quest_occ::PsCap(p.frames_read, s.cap), false);
#endif
}

void Gta4NativeGraphicsSystem::OccPsFrameEnd(uint32_t slot) noexcept {
  if (slot >= 2) return;
  OccPsState::Slot& ps = g_occ_ps.slot[slot];
  if (!ps.primed) return;
#if REX_PLATFORM_ANDROID
  uint64_t skip = 0, over = 0;
  const uint32_t ran = quest_stereo::OccPsTake(&skip, &over);
  ps.engaged = ran != 0 && ran == ps.mode;
  ps.skip = skip, ps.over = over;
#endif
}

void Gta4NativeGraphicsSystem::OccPsFence(uint32_t slot) noexcept {
  OccPsState& p = g_occ_ps;
  if (!occ_ || slot >= 2) return;
  OccTruthState& s = *occ_;
  const OccTruthState::Slot& sl = s.slot[slot];
  OccPsState::Slot ps = p.slot[slot];
  p.slot[slot] = OccPsState::Slot{};
  p.fence_ps[slot] = false;
  if (!ps.engaged || ps.frame != sl.frame || !p.ok) {
    p.win.NoteOq();  // (an occlusion census frame: the line shows it only next to PS frames / refusals - mixing)
    return;
  }
  p.fence_ps[slot] = true;
  const uint32_t n = 2 * uint32_t(std::min<size_t>(sl.used, sl.draws.size()));
  p.words.assign(size_t(n) * quest_occ::kPsWords, 0);
  if (n) {
    const VkResult r = s.device->functions().vkGetQueryPoolResults(
        s.device->device(), p.census[slot], 0, n, p.words.size() * sizeof(uint64_t), p.words.data(),
        quest_occ::kPsWords * sizeof(uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (r != VK_SUCCESS && r != VK_NOT_READY) p.words.assign(p.words.size(), 0);  // (an error: every draw lost)
  }
  p.ans.resize(n);
  for (uint32_t i = 0; i < n; ++i) p.ans[i] = quest_occ::PsParse(&p.words[size_t(i) * quest_occ::kPsWords]);
  // the census' results: the FS answers (OccOnSlotCompleted sized them 2 x used and read the unused occlusion pool)
  for (uint32_t i = 0; i < n && i < s.results.size(); ++i) s.results[i] = quest_occ::PsToQuery(p.ans[i]);
  p.win.AddCensus(ps.mode, quest_occ::WholeEye(sl.wbits), ps.ramp, sl.draws.data(), n / 2, p.ans.data(), ps.skip,
                  ps.over);
  ++p.frames_read;
}

void Gta4NativeGraphicsSystem::OccPsCtlFence(uint32_t slot) noexcept {
  OccPsState& p = g_occ_ps;
  if (!occ_ || slot >= 2 || !p.fence_ps[slot]) return;
  p.fence_ps[slot] = false;
  OccTruthState& s = *occ_;
  const OccTruthState::Slot& sl = s.slot[slot];
  const uint32_t n = uint32_t(sl.ctls.size());
  p.words.assign(size_t(2) * n * quest_occ::kPsWords, 0);
  if (n && p.ctl[slot]) {
    const VkResult r = s.device->functions().vkGetQueryPoolResults(
        s.device->device(), p.ctl[slot], 0, 2 * n, p.words.size() * sizeof(uint64_t), p.words.data(),
        quest_occ::kPsWords * sizeof(uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (r != VK_SUCCESS && r != VK_NOT_READY) p.words.assign(p.words.size(), 0);
  }
  p.cans.resize(size_t(2) * n);
  for (uint32_t i = 0; i < 2 * n; ++i) p.cans[i] = quest_occ::PsParse(&p.words[size_t(i) * quest_occ::kPsWords]);
  // the controls' results for CtlWindow::AddFrame / the dump: the FS answers (the occlusion control pool was unused)
  s.ctl_results.assign(size_t(2) * n, quest_occ::QueryResult{});
  for (uint32_t i = 0; i < 2 * n; ++i) s.ctl_results[i] = quest_occ::PsToQuery(p.cans[i]);
  p.win.AddCtl(sl.ctls.data(), n, p.cans.data(), sl.draws.data(), uint32_t(sl.draws.size()));
}

void Gta4NativeGraphicsSystem::OccPsLog() noexcept {
  OccPsState& p = g_occ_ps;
  if (p.win.Any()) NdLog(quest_occ::FormatPsLine(p.win, ::quest_nd::PipelineStatisticsQueryEnabled()));
  p.win = quest_occ::PsWindow{};
}

void Gta4NativeGraphicsSystem::OccPsRelease() noexcept {
  OccPsState& p = g_occ_ps;
  if (p.device) {
    const auto& dfn = p.device->functions();
    for (VkQueryPool& q : p.census)
      if (q) dfn.vkDestroyQueryPool(p.device->device(), q, nullptr), q = VK_NULL_HANDLE;
    for (VkQueryPool& q : p.ctl)
      if (q) dfn.vkDestroyQueryPool(p.device->device(), q, nullptr), q = VK_NULL_HANDLE;
  }
  p = OccPsState{};
}
