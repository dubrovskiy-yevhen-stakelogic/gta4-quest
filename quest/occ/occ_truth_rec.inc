// OCCLUSION TRUTH (gta4_quest_occ_truth N, default 0): the renderer's part of the DIAGNOSTIC census of the hidden
// G-buffer work. Included by graphics_system.cpp inside namespace rex::graphics::gta4_native (after hiz/hiz_rec.inc).
// The picture never changes: on a sample frame every G-buffer-class Vulkan draw is bracketed by occlusion queries (one
// per eye; quest/occ/occ_stereo.inc) and nothing else is recorded but the queries' pool reset and a timestamp pair
// outside every scope.
//
// Off (gta4_quest_occ_truth 0, the default): OccLatch reads the cvar once per frame and returns; occ_on_ /
// occ_frame_ stay false, so the three hooks in the record loop / Present test one bool each; no Vulkan object exists
// (the pools are created on the first frame with the cvar set) and the stereo layer's slots are never touched.
//
// Per frame while on: the frame slot is claimed (quest_hiz::SlotGen, the frame token's generation, as the Hi-Z census)
// and the frame's GPU span (TOP_OF_PIPE at RecordNativeFrame's start -> BOTTOM_OF_PIPE at the Present) and recording
// time are taken - the baseline medians of the trip on non-sample frames. On a sample frame (quest_occ::Sampled) the
// slot's occlusion pool is reset (2 x cap queries) and quest_stereo::OccArm swaps the draw slots; each command of the
// record loop marks its class (OccMarkDraw: NdClassifyDraw == kNdClassGbuf -> G, + alpha test / blend / stencil side
// effect / SDC item / native view; OccMarkCarrier: a G carrier's natives); the Present disarms and keeps the draws.
// The slot's fence (OccOnSlotCompleted): timestamps and queries read WITHOUT waiting (VK_QUERY_RESULT_WITH_AVAILABILITY:
// an unavailable query = a lost draw, counted), the trip, the statistics, the 5-s GTA4ND line 'occ-truth v=2 ...'.
// Every other command's loop top flags the mark stale (OccLoopTop); the A-full run issue lifts it for its own draws
// (OccIssue).
//
// Safety: a sample frame whose recording time or GPU span exceeds 2 x the running median of non-sample frames +
// gta4_quest_occ_truth_trip_ms (default 8), or 100 ms CPU / 150 ms GPU outright, latches the census off for the launch
// with one loud line; at most gta4_quest_occ_truth_cap (4096) draws get queries per frame (the overflow is counted).
// The stereo layer refuses every draw where a query would be illegal or nested (its header).
//
// quest/occ/occ_ctl_logic.h; gta4_quest_occ_truth_ctl / gta4_quest_occ_truth_precise, default 0: nothing below runs,
// OccArm gets no ctl and the census records exactly its old calls: the truth instrument. Bits 1 / 2 put an empty
// bracket / a 0 x 0 scissor twin around picked census draws, in their OWN pool per frame slot (ctl[slot], 2 x
// quest_occ::kCtlCapMax queries, created on the first frame that asks, reset on each such sample frame); the fence
// reads them (no wait) into the window and the 'occ-truth ctl v=1' line after each 'occ-truth' line. Bit 4 dumps a
// frame whose controls counted or whose split census logged violation hits (OccCtlDump, quest/occ/occ_split_rec.inc).
// _precise 1: VK_QUERY_CONTROL_PRECISE_BIT on every census / control bracket of both eyes, only when the device enabled
// occlusionQueryPrecise (native path: gta4_quest_occ_precise_feature at launch); else refused, counted (pr=).

REXCVAR_DEFINE_UINT32(gta4_quest_occ_truth, 0, "GTA IV/Diagnostics",
                      "OCCLUSION TRUTH (diagnostic census, the picture never changes): N = sample period in frames "
                      "(0 off; odd, >= 3: an even N runs as N + 1). On every N-th frame (and the next one with "
                      "gta4_quest_occ_truth_pair) each G-buffer-class Vulkan draw gets an occlusion query per eye; GTA4ND "
                      "'occ-truth' line every ~5 s: draws / indices hidden in both eyes, one eye, by class, by size, "
                      "persistence. Hot reload")
    .range(0, 100001)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_occ_truth_cap, 4096, "GTA IV/Diagnostics",
                      "OCCLUSION TRUTH: at most this many draws get queries per sample frame (16..16384; 0 = 4096); "
                      "the rest are drawn without one and counted (sc over). Hot reload")
    .range(0, 16384)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_occ_truth_trip_ms, 8, "GTA IV/Diagnostics",
                      "OCCLUSION TRUTH GPU-hang safety: a sample frame whose recording time or GPU span exceeds 2 x "
                      "the median of non-sample frames + this many ms (or 100 ms CPU / 150 ms GPU) switches the census "
                      "off for the launch (0 = default 8). Hot reload")
    .range(0, 1000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_occ_truth_trip_cpu_ms, 0, "GTA IV/Diagnostics",
                      "Census, the CPU side of the trip only: N > 0 = a sample frame's recording may take up to "
                      "N ms (replaces 2 x median + trip_ms and the 100 ms limit for the recording time; a split census "
                      "sample frame takes ~90 ms on the Quest 3). The GPU rule is unchanged. 0 = the common rule. Hot reload")
    .range(0, 2000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_occ_truth_pair, 1, "GTA IV/Diagnostics",
                      "OCCLUSION TRUTH: 1 = also sample the frame after each sample frame (persistence over one "
                      "frame, p1); 0 = every N-th frame only. Hot reload")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_occ_truth_ctl, 0, "GTA IV/Diagnostics",
                      "3.2 truth instrument (diagnostic; the census' own queries keep their slots): bits 1 = an "
                      "empty query bracket before, 2 = the draw again with a 0 x 0 scissor in its own bracket after, each "
                      "census draw that is out in an eye and every 16th (own pool; any nonzero control makes the lap "
                      "TRUTH INVALID); 4 = dump the slots / scopes of a frame with a nonzero control or a violation hit "
                      "(8 frames per launch). GTA4ND 'occ-truth ctl' line. 0 = off. Hot reload")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_occ_truth_precise, 0, "GTA IV/Diagnostics",
                      "1 = VK_QUERY_CONTROL_PRECISE_BIT on every census / control query of both eyes, only "
                      "when the device enabled occlusionQueryPrecise (launch with gta4_quest_occ_precise_feature); "
                      "else refused and counted (pr= on the 'occ-truth ctl' line). Hot reload")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

struct Gta4NativeGraphicsSystem::OccTruthState {
  bool tried = false, ok = false, tripped = false;
  const ui::vulkan::VulkanDevice* device = nullptr;
  VkQueryPool occ[2] = {};          // occlusion, 2 queries per draw (left, right / multiview pair), per frame slot
  VkQueryPool ts = VK_NULL_HANDLE;  // timestamps (T0, T1) x 2 frame slots
  uint32_t pool_pairs = 0;
  double tick_ns = 0.0;
  uint64_t mask = ~0ull;
  quest_hiz::SlotGen slot_gen[2];
  struct Slot {
    bool done = false;    // the Present was reached (the frame's T1 and counters are recorded)
    bool armed = false;   // a sample frame the stereo layer armed
    uint64_t frame = 0;
    uint64_t cpu_ns = 0;
    uint32_t used = 0, wbits = 0;
    std::vector<quest_occ::Draw> draws;
    std::array<uint64_t, quest_occ::kScCount> sc{};
    bool split = false;         // The split census ran on this frame (quest/occ/occ_split_rec.inc)
    uint64_t split_cpu_ns = 0;  // ... its hooks' CPU time
    uint32_t split_bits = 0, split_neg = 0;  // ... its own cvars (not the latest latch's)
    bool split_zcensus = false;  // ... its depth pass was refused because the census / cull own it
    uint32_t split_zsrc = 0;     // ... its depth reference (gta4_quest_occ_split_zsrc: 0 = 822)
    // (quest/occ/occ_ctl_logic.h): the frame's controls / PRECISE (wanted, engaged), records, refusals
    uint32_t ctl_bits = 0;
    bool precise = false, precise_on = false;
    std::vector<quest_occ::CtlRec> ctls;
    std::array<uint64_t, quest_occ::kCrCount> ctl_ref{};
  } slot[2];
  uint32_t cur = 0;  // this frame's slot
  uint64_t t0 = 0;   // this frame's recording start (steady ns)
  uint32_t period = 0, cap = 0;
  bool pair = true;
  uint64_t floor_ns = 0;
  uint64_t cpu_limit_ns = 0;  // gta4_quest_occ_truth_trip_cpu_ms (0 = the common rule)
  std::array<uint64_t, 10> arm_refused{};  // quest_stereo::OccArm codes 1..8, [9] slot busy
  quest_occ::Trip cpu, gpu;
  quest_occ::Persist persist;
  quest_occ::Window win;
  uint64_t win_t0 = 0;
  std::vector<quest_occ::QueryResult> results;
  std::vector<quest_occ::Verdict> verdicts;
  uint64_t conflicts = 0;  // marks refused because another occlusion user samples this frame
  // The controls' pools (created on the first frame that asks), PRECISE support, the window, the dumps
  VkQueryPool ctl[2] = {};
  bool ctl_tried = false, ctl_ok = false;
  bool precise_ok = false, precise_logged = false;
  quest_occ::CtlWindow cwin;
  uint32_t dumps = 0;  // frames dumped this launch (<= quest_occ::kDumpFramesMax)
  std::vector<quest_occ::QueryResult> ctl_results;
};

namespace {
inline uint64_t OccNowNs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}
}  // namespace

bool Gta4NativeGraphicsSystem::OccInit() {
  OccTruthState& s = *occ_;
  s.tried = true;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vd = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vd) return false;
  s.device = vd;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  const auto refuse = [&](const char* why) {
    NdLog(fmt::format("occ-truth: census refused at init: {} (gta4_quest_occ_truth stays off)", why));
    return false;
  };
  const auto& ifn = vd->vulkan_instance()->functions();
  VkPhysicalDeviceProperties props{};
  ifn.vkGetPhysicalDeviceProperties(vd->physical_device(), &props);
  uint32_t families = 0;
  ifn.vkGetPhysicalDeviceQueueFamilyProperties(vd->physical_device(), &families, nullptr);
  std::vector<VkQueueFamilyProperties> family(families);
  ifn.vkGetPhysicalDeviceQueueFamilyProperties(vd->physical_device(), &families, family.data());
  const uint32_t f = vd->queue_family_native_offscreen();
  const uint32_t bits = f < families ? family[f].timestampValidBits : 0;
  if (!bits || props.limits.timestampPeriod <= 0.0f) return refuse("no timestamps on the frame's queue family");
  s.tick_ns = props.limits.timestampPeriod;
  s.mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
  VkQueryPoolCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  info.queryType = VK_QUERY_TYPE_TIMESTAMP;
  info.queryCount = 4;
  if (dfn.vkCreateQueryPool(device, &info, nullptr, &s.ts) != VK_SUCCESS) {
    s.ts = VK_NULL_HANDLE;
    return refuse("timestamp pool");
  }
  // Boolean occlusion queries (no VK_QUERY_CONTROL_PRECISE_BIT: no device feature needed, a non-zero value is all the
  // census reads). One pool per frame slot: a slot is reset only after its fence was read.
  info.queryType = VK_QUERY_TYPE_OCCLUSION;
  info.queryCount = 2 * quest_occ::kCapMax;
  for (uint32_t k = 0; k < 2; ++k) {
    if (dfn.vkCreateQueryPool(device, &info, nullptr, &s.occ[k]) != VK_SUCCESS) {
      s.occ[k] = VK_NULL_HANDLE;
      return refuse("occlusion query pool");
    }
  }
  s.pool_pairs = quest_occ::kCapMax;
  s.precise_ok = vd->properties().occlusionQueryPrecise;  // (enabled at device creation, not merely supported)
  s.ok = true;
  NdLog(fmt::format("occ-truth: census ready (boolean occlusion queries, 2 pools x {} queries, timestamps {:.2f} ns; "
                    "trip 2 x median + gta4_quest_occ_truth_trip_ms, or {} ms CPU / {} ms GPU)",
                    2 * quest_occ::kCapMax, s.tick_ns, quest_occ::kTripAbsCpuNs / 1000000,
                    quest_occ::kTripAbsGpuNs / 1000000));
  return true;
}

// The controls' pools, once per launch on the first sample frame with gta4_quest_occ_truth_ctl bits 1 / 2 (a
// refusal is logged once; the frame's picked draws are then refused as kCrCap, counted on the ctl line).
bool Gta4NativeGraphicsSystem::OccCtlInit() {
  OccTruthState& s = *occ_;
  if (s.ctl_tried) return s.ctl_ok;
  s.ctl_tried = true;
  const auto& dfn = s.device->functions();
  VkQueryPoolCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  info.queryType = VK_QUERY_TYPE_OCCLUSION;
  info.queryCount = 2 * quest_occ::kCtlCapMax;
  for (uint32_t k = 0; k < 2; ++k) {
    if (dfn.vkCreateQueryPool(s.device->device(), &info, nullptr, &s.ctl[k]) != VK_SUCCESS) {
      s.ctl[k] = VK_NULL_HANDLE;
      NdLog("occ-truth ctl: control pool refused at init (every picked draw's control is refused, ref= cap)");
      return false;
    }
  }
  s.ctl_ok = true;
  NdLog(fmt::format("occ-truth ctl: control pools ready (2 x {} queries); PRECISE {}", 2 * quest_occ::kCtlCapMax,
                    s.precise_ok ? "available" : "not enabled on the device"));
  return true;
}

// RecordNativeFrame start, after quest_stereo::BeginFrame, before NdLatch and every scope: one cvar read when off.
void Gta4NativeGraphicsSystem::OccLatch(VkCommandBuffer command_buffer, uint32_t submitted_frame) {
  occ_on_ = occ_frame_ = false;
  occ_split_frame_ = occ_split_unmerge_ = false;  // quest/occ/occ_split_rec.inc
  occ_split_cmd_ = nullptr;
  const uint32_t value = REXCVAR_GET(gta4_quest_occ_truth);
  if (!value) [[likely]] return;
  if (!occ_) occ_ = std::make_shared<OccTruthState>();
  OccTruthState& s = *occ_;
  if (s.tripped) return;  // latched off for the launch
  if (!s.tried) OccInit();
  if (!s.ok) return;
  s.period = quest_occ::PeriodOf(value);
  s.pair = REXCVAR_GET(gta4_quest_occ_truth_pair) != 0;
  s.cap = quest_occ::CapOf(REXCVAR_GET(gta4_quest_occ_truth_cap), s.pool_pairs);
  const uint32_t floor_ms = REXCVAR_GET(gta4_quest_occ_truth_trip_ms);
  s.floor_ns = uint64_t(floor_ms ? floor_ms : quest_occ::kTripFloorMsDefault) * 1000000ull;
  // Split frames record more (A-full off, the hooks): the floor says so explicitly
  s.floor_ns += OccSplitTripExtraNs();
  s.cpu_limit_ns = uint64_t(REXCVAR_GET(gta4_quest_occ_truth_trip_cpu_ms)) * 1000000ull;
  if (!s.win_t0) s.win_t0 = OccNowNs();
  const uint32_t slot = active_frame_slot_;
  if (slot >= 2 || slot >= frame_context_tokens_.size() || !frame_context_tokens_[slot]) return;
  const uint64_t gen = frame_context_tokens_[slot]->generation;
  const bool sample = quest_occ::Sampled(submitted_frame, s.period, s.pair);
  switch (quest_hiz::OnSlotRecord(s.slot_gen[slot], gen)) {
    case quest_hiz::SlotRecord::kBusy:
      if (sample) ++s.win.refused, ++s.arm_refused[9];
      return;
    case quest_hiz::SlotRecord::kStaleCleared:  // a rolled-back recording's leftover: never read
      if (s.slot[slot].armed) ++s.win.stale;
      break;
    case quest_hiz::SlotRecord::kFree:
      break;
  }
  OccTruthState::Slot& sl = s.slot[slot];
  sl.done = sl.armed = false;
  sl.frame = submitted_frame;
  sl.used = sl.wbits = 0;
  sl.sc = {};
  sl.draws.clear();
  sl.split = false;
  sl.split_cpu_ns = 0;
  sl.split_bits = sl.split_neg = 0;
  sl.split_zcensus = false;
  sl.split_zsrc = 0;
  sl.ctl_bits = 0;
  sl.precise = sl.precise_on = false;
  sl.ctls.clear();
  sl.ctl_ref = {};
  const auto& dfn = s.device->functions();
  dfn.vkCmdResetQueryPool(command_buffer, s.ts, slot * 2, 2);
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, s.ts, slot * 2);
  if (sample) {
    // NdClassifyDraw needs the frame's G-buffer state (NdLatch resets it right after this; the default A-full frame
    // has nd_ already).
    if (!nd_) nd_ = std::make_shared<NdState>();
    dfn.vkCmdResetQueryPool(command_buffer, s.occ[slot], 0, 2 * s.cap);
    // (quest/occ/occ_ctl_logic.h): the frame's controls / PRECISE (both 0: OccArm without ctl, as before)
    const uint32_t ctl_bits = REXCVAR_GET(gta4_quest_occ_truth_ctl) & quest_occ::kCtlMax;
    const bool precise = REXCVAR_GET(gta4_quest_occ_truth_precise) != 0;
    quest_stereo::OccCtlArm ca;
    if (ctl_bits || precise) [[unlikely]] {
      ca.bits = ctl_bits;
      if ((ctl_bits & (quest_occ::kCtlEmpty | quest_occ::kCtlTwin)) && OccCtlInit()) {
        dfn.vkCmdResetQueryPool(command_buffer, s.ctl[slot], 0, 2 * quest_occ::kCtlCapMax);
        ca.pool = s.ctl[slot];
        ca.cap = quest_occ::kCtlCapMax;
      }
      if (precise && s.precise_ok) {
        ca.flags = VK_QUERY_CONTROL_PRECISE_BIT;
      } else if (precise && !s.precise_logged) {
        s.precise_logged = true;
        NdLog("occ-truth ctl: PRECISE refused: the device did not enable occlusionQueryPrecise (launch with "
              "gta4_quest_occ_precise_feature); the census stays boolean, counted as pr= refused");
      }
    }
    OccPsLatch(command_buffer, slot);  // (quest/occ/occ_ps_rec.inc): noinline; one cvar read when off
#if REX_PLATFORM_ANDROID
    const uint32_t why =
        quest_stereo::OccArm(command_buffer, s.occ[slot], s.cap, (ctl_bits || precise) ? &ca : nullptr);
#else
    const uint32_t why = 1;
    (void)ca;
#endif
    if (why) {
      ++s.win.refused;
      ++s.arm_refused[std::min<uint32_t>(why, 8)];
    } else {
      sl.ctl_bits = ctl_bits;
      sl.precise = precise;
      sl.precise_on = ca.flags != 0;
      sl.armed = true;
      occ_frame_ = true;
      ++s.win.sampled;
    }
    OccSplitLatch(sl.armed, slot);  // quest/occ/occ_split_rec.inc: one cvar read when off
    sl.split = occ_split_frame_;
  }
  s.slot_gen[slot] = quest_hiz::SlotGen{true, gen};
  s.cur = slot;
  s.t0 = OccNowNs();
  occ_on_ = true;
}

// The record loop, every command of a sample frame right after NdBeforeDraw (inside its scope when it draws): the
// class of the draws it records. A command that draws nothing (a clear, a resolve) marks 0.
void Gta4NativeGraphicsSystem::OccMarkDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                                           const NativeRenderingTarget& target, bool draw_command) {
  uint16_t cls = 0;
  // Another occlusion user's sample on this frame (its NdQueryEyesBegin brackets draws of the G scope: the census
  // would nest inside it) and the probes that draw per eye past the device slots: nothing is marked.
  const bool conflict = nd_og_frame_ || ndp_oclg_on_ || n5_l_or_frame_ || nd_cull_frame_ || nd_gc_frame_;
  if (conflict) [[unlikely]] {
    ++occ_->conflicts;
  } else if (draw_command && nd_ && NdClassifyDraw(command, target) == kNdClassGbuf) {
    const NativeFixedFunctionState& f = command.fixed_function_state;
    cls = quest_occ::kClsG;
    if (f.blend_enable && (f.source_blend != 1u || f.destination_blend != 0u)) cls |= quest_occ::kClsBlend;
    if (f.alpha_test_enable || f.alpha_to_mask_enable) cls |= quest_occ::kClsAlpha;
    if (f.stencil_enable &&
        (f.stencil_fail || f.stencil_depth_fail || (f.two_sided_stencil && (f.ccw_stencil_fail || f.ccw_stencil_depth_fail))))
      cls |= quest_occ::kClsSide;  // (xenos::StencilOp::kKeep == 0)
    if (command.quest_sdc_item) cls |= quest_occ::kClsSdc;
    if (&command == ndp_view_cmd_) cls |= quest_occ::kClsNative;
  }
  // quest/occ/occ_split_rec.inc: a G command of a split frame gets its geometric note in RecordIndexedPrimitive
  // (OccSplitDraw); every other command clears the pointer.
  occ_split_cmd_ = nullptr;
  if (occ_split_frame_ && (cls & quest_occ::kClsG) && !(cls & quest_occ::kClsNative)) [[unlikely]] {
    occ_split_cmd_ = &command;
    occ_split_st_ = quest_occ::StateBits(command.fixed_function_state,
                                         command.fixed_function_state.polygon_mode == uint32_t(NativePolygonMode::kFill));
  }
#if REX_PLATFORM_ANDROID
  quest_stereo::OccMark(command_buffer, cls);
#else
  (void)command_buffer;
#endif
}

// The record loop's top of every other command of a sample frame: the previous command's mark goes stale until this
// command marks its own class (OccMarkDraw), so a fast path that draws and leaves the loop before it never lends its
// draws the previous command's class (they are counted in the 'stalemk' group / sc stale0).
void Gta4NativeGraphicsSystem::OccLoopTop(VkCommandBuffer command_buffer) {
#if REX_PLATFORM_ANDROID
  quest_stereo::OccLoopTop(command_buffer);
#else
  (void)command_buffer;
#endif
}
// NdAfLiveIssue (quest/deferred/nd_af_member.inc) of a sample frame: begin / end of the run's draws (the last member's
// mark, not stale: an issue at the next command's loop top comes after OccLoopTop).
void Gta4NativeGraphicsSystem::OccIssue(VkCommandBuffer command_buffer, bool begin) {
#if REX_PLATFORM_ANDROID
  quest_stereo::OccIssue(command_buffer, begin);
#else
  (void)command_buffer;
  (void)begin;
#endif
}

// The record loop's top, a native carrier of a sample frame: a G carrier's natives are G-buffer draws (the worker's
// G class); an atlas carrier's are not.
void Gta4NativeGraphicsSystem::OccMarkCarrier(VkCommandBuffer command_buffer, const NativeCommand& carrier) {
  const bool conflict = nd_og_frame_ || ndp_oclg_on_ || n5_l_or_frame_ || nd_cull_frame_ || nd_gc_frame_;
  const uint16_t cls =
      !conflict && (carrier.quest_ndp_flags & quest_ndp::kCarrierG) ? uint16_t(quest_occ::kClsG | quest_occ::kClsNative) : 0;
  occ_split_cmd_ = nullptr;  // A carrier's natives get no note (unknown 'note')
#if REX_PLATFORM_ANDROID
  quest_stereo::OccMark(command_buffer, cls);
#else
  (void)command_buffer;
  (void)cls;
#endif
}

// The Present, outside every scope (before HizRecord), while occ_on_: disarm, T1, the recording time, the CPU trip.
void Gta4NativeGraphicsSystem::OccFrameEnd(VkCommandBuffer command_buffer) {
  OccTruthState& s = *occ_;
  OccTruthState::Slot& sl = s.slot[s.cur];
  if (occ_frame_) {
    const quest_occ::Draw* draws = nullptr;
#if REX_PLATFORM_ANDROID
    sl.used = quest_stereo::OccDisarm(command_buffer, &draws, sl.sc.data(), &sl.wbits);
#endif
    if (draws && sl.used) sl.draws.assign(draws, draws + sl.used);
    OccPsFrameEnd(s.cur);  // (quest/occ/occ_ps_rec.inc): the PS mode the stereo layer ran (noinline)
#if REX_PLATFORM_ANDROID
    if (sl.ctl_bits) [[unlikely]] {  // The frame's control records and refusals
      const quest_occ::CtlRec* recs = nullptr;
      const uint32_t n = quest_stereo::OccCtlTake(&recs, sl.ctl_ref.data());
      if (recs && n) sl.ctls.assign(recs, recs + n);
    }
#endif
    occ_frame_ = false;
    if (sl.split) sl.split_cpu_ns = OccSplitTakeCpuNs();
  }
  occ_split_frame_ = occ_split_unmerge_ = false;
  occ_split_cmd_ = nullptr;
  const auto& dfn = s.device->functions();
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.ts, s.cur * 2 + 1);
  sl.cpu_ns = OccNowNs() - s.t0;
  sl.done = true;
  occ_on_ = false;
  if (!sl.armed) {
    s.cpu.Base(sl.cpu_ns);
  } else if (s.cpu.OverCpu(sl.cpu_ns, s.floor_ns, quest_occ::kTripAbsCpuNs, s.cpu_limit_ns)) {
    s.tripped = true;
    NdLog(fmt::format("occ-truth: census TRIPPED (CPU): sample frame {} recorded in {:.2f} ms > 2 x median {:.2f} ms + "
                      "{:.1f} ms (or {} ms; trip_cpu_ms {}); OFF for this launch",
                      sl.frame, sl.cpu_ns * 1e-6, s.cpu.Median() * 1e-6, s.floor_ns * 1e-6,
                      quest_occ::kTripAbsCpuNs / 1000000, s.cpu_limit_ns / 1000000));
  }
}

// RecordNativeFrame's exit (scope exit after OccLatch): a frame that did not reach the Present (failed recording)
// gives the slots back and keeps nothing.
void Gta4NativeGraphicsSystem::OccAbort(VkCommandBuffer command_buffer) {
  if (occ_frame_) {
#if REX_PLATFORM_ANDROID
    quest_stereo::OccDisarm(command_buffer, nullptr, nullptr, nullptr);
#else
    (void)command_buffer;
#endif
    occ_frame_ = false;
  }
  if (occ_on_ && occ_) occ_->slot[occ_->cur].done = false;
  occ_on_ = false;
  occ_split_frame_ = occ_split_unmerge_ = false;
  occ_split_cmd_ = nullptr;
}

// CompleteNativeFrameSlot (the slot's fence signalled): GPU span, the GPU trip, the queries (no wait), the line.
void Gta4NativeGraphicsSystem::OccOnSlotCompleted(uint32_t slot) {
  if (!occ_ || slot >= 2) [[likely]] return;
  OccTruthState& s = *occ_;
  if (!s.device) return;
  // (the token of the completed submission is still set here: CompleteNativeFrameSlot resets it after this call)
  const auto& token = frame_context_tokens_[slot];
  const quest_hiz::SlotVerdict verdict =
      quest_hiz::OnSlotFence(s.slot_gen[slot], token.has_value(), token ? token->generation : 0);
  if (verdict == quest_hiz::SlotVerdict::kNone) return;
  OccTruthState::Slot& sl = s.slot[slot];
  if (verdict == quest_hiz::SlotVerdict::kStale || !sl.done) {
    if (sl.armed) ++s.win.stale;
    sl.armed = sl.done = false;
    return;
  }
  const auto& dfn = s.device->functions();
  const VkDevice device = s.device->device();
  uint64_t ts[2] = {};
  uint64_t gpu_ns = 0;
  if (dfn.vkGetQueryPoolResults(device, s.ts, slot * 2, 2, sizeof(ts), ts, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) ==
      VK_SUCCESS)
    gpu_ns = uint64_t(double((ts[1] - ts[0]) & s.mask) * s.tick_ns);
  if (!sl.armed) {
    if (gpu_ns) s.gpu.Base(gpu_ns);
  } else {
    if (gpu_ns) {
      s.win.gpu_smp_ns += gpu_ns, ++s.win.gpu_n;
      if (!s.tripped && s.gpu.Over(gpu_ns, s.floor_ns, quest_occ::kTripAbsGpuNs)) {
        s.tripped = true;
        NdLog(fmt::format("occ-truth: census TRIPPED (GPU): sample frame {} took {:.2f} ms on the GPU > 2 x median "
                          "{:.2f} ms + {:.1f} ms (or {} ms); OFF for this launch",
                          sl.frame, gpu_ns * 1e-6, s.gpu.Median() * 1e-6, s.floor_ns * 1e-6,
                          quest_occ::kTripAbsGpuNs / 1000000));
      }
    }
    s.win.cpu_smp_ns += sl.cpu_ns, ++s.win.cpu_n;
    // The queries: never waited for (no VK_QUERY_RESULT_WAIT_BIT); an unavailable one leaves its draw 'lost'.
    // (VK_NOT_READY also comes from a left-only draw's never-begun right query: only lost draws count)
    const uint32_t n = 2 * sl.used;
    s.results.assign(n, quest_occ::QueryResult{});
    if (n) {
      const VkResult r = dfn.vkGetQueryPoolResults(
          device, s.occ[slot], 0, n, n * sizeof(quest_occ::QueryResult), s.results.data(),
          sizeof(quest_occ::QueryResult), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
      if (r != VK_SUCCESS && r != VK_NOT_READY)
        s.results.assign(n, quest_occ::QueryResult{});  // (an error: every draw lost)
    }
    OccPsFence(slot);  // (quest/occ/occ_ps_rec.inc): a PS frame's answers replace the results (noinline)
    s.verdicts.resize(sl.draws.size());
    for (size_t k = 0; k < sl.draws.size(); ++k)
      s.verdicts[k] = quest_occ::Judge(sl.draws[k].mode, s.results[2 * k], s.results[2 * k + 1]);
    if (quest_occ::AnyLost(s.verdicts)) ++s.win.notready;
    s.win.AddSample(sl.draws, s.verdicts);
    // persistence on whole-eye frames only (a windowed frame's off-window draws read hidden)
    const bool whole = quest_occ::WholeEye(sl.wbits);
    quest_occ::PersistOut p;
    const uint64_t gap = s.persist.FeedFrame(sl.frame, whole, sl.draws, s.verdicts, &p);
    if (gap) (gap == 1 ? s.win.p1 : s.win.pn).Add(p);
    if (sl.split) OccSplitFence(slot, whole);  // quest/occ/occ_split_rec.inc
    // (after the split's hits). A frame WITHOUT controls inside a window that already has some is noted too
    // (CtlWindow::NoteFrame: mix=1) - ctl / precise switched off mid-window must not pass unseen.
    if (sl.ctl_bits || sl.precise || s.cwin.frames) [[unlikely]] OccCtlFence(slot);
    ++s.win.read;
    if (whole) ++s.win.whole;
    s.win.queries += sl.used;
    for (uint32_t k = 0; k < quest_occ::kScCount; ++k) s.win.sc[k] += sl.sc[k];
  }
  sl.armed = sl.done = false;
  sl.split = false;
  const uint64_t now = OccNowNs();
  if (now - s.win_t0 >= 5'000'000'000ull && (s.win.sampled || s.win.read || s.win.refused)) {
    NdLog(quest_occ::FormatLine(s.win, s.period, s.pair, s.cap, 2 * s.pool_pairs, s.tripped, s.cpu.Median(),
                                s.gpu.Median()) +
          fmt::format(" armref={},{},{},{},{},{},{},{},{} conflict={}", s.arm_refused[1], s.arm_refused[2],
                      s.arm_refused[3], s.arm_refused[4], s.arm_refused[5], s.arm_refused[6], s.arm_refused[7],
                      s.arm_refused[8], s.arm_refused[9], s.conflicts));
    OccSplitLog();  // The 'occ-split' line of the same window (none when it saw no frame)
    if (s.cwin.frames) NdLog(quest_occ::FormatCtlLine(s.cwin));  // (none without controls / PRECISE)
    OccPsLog();  // (quest/occ/occ_ps_rec.inc): the 'occ-truth ps' line (none without a PS frame / refusal)
    s.cwin = {};
    s.win = {};
    s.arm_refused = {};
    s.conflicts = 0;
    s.win_t0 = now;
  }
}

// The fence of a read census frame with controls / PRECISE: the control pool's answers (no wait: an
// unavailable one is 'lost'), the window, the frame dump (bit 4).
void Gta4NativeGraphicsSystem::OccCtlFence(uint32_t slot) {
  OccTruthState& s = *occ_;
  const OccTruthState::Slot& sl = s.slot[slot];
  s.cwin.NoteFrame(sl.ctl_bits, sl.precise ? 1u : 0u, sl.precise_on);
  const uint32_t n = uint32_t(sl.ctls.size());
  s.ctl_results.assign(2 * size_t(n), quest_occ::QueryResult{});
  if (n && s.ctl[slot]) {
    const auto& dfn = s.device->functions();
    const VkResult r = dfn.vkGetQueryPoolResults(
        s.device->device(), s.ctl[slot], 0, 2 * n, 2 * n * sizeof(quest_occ::QueryResult), s.ctl_results.data(),
        sizeof(quest_occ::QueryResult), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (r != VK_SUCCESS && r != VK_NOT_READY) s.ctl_results.assign(2 * size_t(n), quest_occ::QueryResult{});
  }
  OccPsCtlFence(slot);  // (quest/occ/occ_ps_rec.inc): a PS frame's control answers (noinline)
  const uint32_t hot = s.cwin.AddFrame(sl.ctls.data(), n, s.ctl_results.data(), sl.ctl_ref.data());
  if ((sl.ctl_bits & quest_occ::kCtlDump) && s.dumps < quest_occ::kDumpFramesMax && OccCtlDump(slot, hot))
    ++s.dumps, ++s.cwin.dumps;
}

// Device teardown (next to HizRelease).
void Gta4NativeGraphicsSystem::OccRelease() {
  OccPsRelease();  // (quest/occ/occ_ps_rec.inc): its pools (noinline)
  if (occ_frame_) {
#if REX_PLATFORM_ANDROID
    quest_stereo::OccDisarm(VK_NULL_HANDLE, nullptr, nullptr, nullptr);
#endif
    occ_frame_ = false;
  }
  occ_on_ = false;
  occ_split_frame_ = occ_split_unmerge_ = false;
  occ_split_cmd_ = nullptr;
  occ_split_.reset();
  if (!occ_) return;
  OccTruthState& s = *occ_;
  if (s.device) {
    const auto& dfn = s.device->functions();
    const VkDevice device = s.device->device();
    for (VkQueryPool& p : s.occ)
      if (p) dfn.vkDestroyQueryPool(device, p, nullptr);
    for (VkQueryPool& p : s.ctl)
      if (p) dfn.vkDestroyQueryPool(device, p, nullptr);
    if (s.ts) dfn.vkDestroyQueryPool(device, s.ts, nullptr);
  }
  occ_.reset();
}
