// N0 "Ceilings and gates": the ceiling arms of debug.gta4.nfg_ceiling. Included by graphics_system.cpp inside
// rex::graphics::gta4_native after quest/nfg/nfg_cvars.inc. A ceiling arm deliberately SKIPS (bit 1024: REPLACES)
// emulation passes to bound what the native renderer can win per class; the picture is wrong on those arms, which is
// expected (every line of an engaged arm says picture=wrong(ceiling); nobody wears the headset on them).
//
// HOW A PASS IS SKIPPED (both eyes, barriers kept):
//   * draws (bits 64 T3 blur, 128 lamps, 256 l2 sun / moon, 512 S3 fog, 32's smartblit): the frame plan
//     (nfg_phase_logic.h Classify over the NdCmdLite records, PrepareFrameTextures) lists their command indices; the
//     record loop does not record them (NfgAtCommand -> kNfgAtSkip, like the bloom-off / L-a drops). A draw never
//     recorded is never taped: the right eye skips it too.
//   * host passes (bits 1, 2, 4, 8, 16, 32): an NfgGuard section around the pass arms the stereo tape
//     (quest_stereo::NfgSkip): every scope begun and every image transfer recorded inside it is dropped for BOTH eyes
//     through the dead-skip path - after the pass' own barriers / layout transitions ran, which are recorded as usual,
//     and with the renderer's bookkeeping (layouts, content, serials) untouched: only the GPU work goes.
//     Guards: RecordPresent (1, T7), RecordPackedDepthAlias (4, P1), RecordResolveConversion (2 T1 / 4 P2: the plan's
//     role of the command; P2 = RT0 by handle, N2), RecordDepthResolveConversion (8, a multisampled depth resolve) and
//     RecordResolve's kCopy case (8, X2: d810 is 1x, so X2 is a depth kCopy - N2; before it arm 8 never skipped X2),
//     RecordDepthSurfaceHandoff (8, P8 rebuild handoffs), RecordSurfaceMaterialization (eye-size, by the plan's phase:
//     16 after the G-buffer = P13 528 -> 813, 32768 "pregclr" at / before it - NfgMatBit, N2), RecordResolveClears (16
//     eye-size after the G-buffer / 32768 at or before it / 32 atlas: the plan's role). Whole commands (kActArmCmd: the
//     atlas resolves 0 -> 13 / 14 -> 15 and atlas clears (32), the eye-size clear commands: post-G (16), the EMPTY
//     G-buffer scopes at / before the G-buffer (32768)) arm the tape for the command (quest_nfg::NfgCmdArm, the order
//     is host-tested): at the command's NFG hook the open scope is ended UNARMED first (what end_rendering flushes -
//     the pending clear, an A-full merged run - belongs to the work before), then the tape is armed; at the very first
//     statement of the next loop iteration (before every loop-top hook: A-full, gmem, shadow-window, R3-chain, BCR,
//     bloom off) the armed command's last scope is ended STILL ARMED and the tape disarmed, so a hook's work for the
//     next command is never dropped and a dropped scope never swallows another command's draws.
//   * The optimizers decide as on the base arm: stereo_tape's GetScopeTreatment does not report an armed scope as a
//     dead skip (D1 / D2 / R4 / R3-clear decisions unchanged; ScopeTreatment::nfg_skip is informational), dropped
//     scopes are W1-stamped as their real begin would stamp them. run_validate.py `opt` compares the GTA4ND D1 / D2 /
//     R4 / W1 decision rates of the armed windows with the base windows (INVALID(optimizer-changed) when they differ).
//   * Nested guards (a guard inside a whole-command arm or another guard) drop the union but count a drop once, under
//     the innermost section's bit (quest_stereo::NfgSkip attr).
//   * XR-1 colour (bit 1, quest_xr.cpp RecordGuestCopy): the two blits are not recorded (barriers and the AppSW depth
//     copy stay); quest_xr::NfgXr1Skipped counts the copies.
//   * N1: bit 1 split into 8192 "xr1" (the XR-1 colour blits only; quest_xr::NfgXr1OnlySkipped counts the copies it
//     alone dropped, skipped[xr1]) and 16384 "t7" (T7 only: the RecordPresent guard tests 1 | 16384, attributed to 1
//     when set). present[xr1] = frames that recorded a present.
//   * bit 1024 (REPLACE, "the atlas pipeline selector"): GetOrCreatePipeline keys an opaque atlas caster (a colourless
//     module without kill / depth / sample-mask writes or side effects: nfg_spirv_pure.h, D32S8 >= 1024 square target,
//     no alpha test / alpha-to-coverage, depth writes on) to the variant key.nfg_variant 1: the pipeline has no
//     fragment stage (same depth, the FS cost gone). The lookup context carries the bit (memo / T5 sets re-key). The
//     variants compile synchronously at their first use (the first armed start of a run: nfg_ceiling.sh runs a warm
//     pair for arm 1024 and n0_summary drops it).
// ENGAGED COUNTERS ("an arm without its counter is INVALID"): skipped[bit] = draws not recorded + tape scopes and
// transfers dropped (stereo_tape NfgTotals) + XR-1 copies (bit 1) + DRAWS issued with a null-FS pipeline (bit 1024,
// counted per draw at GetOrCreateDrawPipeline, next to caster_draws = draws into an atlas-shaped colourless target:
// the share is logged); idle[bit] = guard sections that dropped nothing; norec[bit] = guard sections outside a
// recorded stereo frame (nothing dropped there: e.g. the prepare-time P1 refresh); present[bit] = frames whose plan
// saw the bit's pass OR (guard-only sites: T7, P1, eye-size materializations) whose recorded frame ran the bit's guard
// (the negative control: a bit whose pass is absent must count 0 skips); skip_ps = per draw-skip bit the pixel-shader
// hashes skipped in the window (top 6 + other): the plan-independent check of what the planned draw arms removed
// (run_validate.py --expect-ps). quest/tools/m48/run_validate.py's `ceil` check (quest/tools/m49 copy) reads them.
// SAFETY LIMIT: the GPU trip reads its timestamps after the slot fence (CompleteNativeFrameSlot): it catches slow
// frames (one frame >= 200 ms trips at once), not a hang that never signals the fence. Every arm only removes work
// (bit 1024 is a legal VS-only pipeline), so a hang is not expected; it is not hang-proof.
// LOG (logcat GTA4NFG, every ~5 s while a bit is set, once more when it goes back to 0):
//   ceiling bits=0x.. (names) picture=wrong(ceiling) frames= armed= plan=ok:..,noplan:.. missed= skipped[t7xr1,t1,
//   p1p2,p8x2,p13clr,atlas,t3blur,lamps,l2sun,fog,nullfs,atlas2,blur,xr1,t7,pregclr,n2b16,lampsx,emis,sunx2]=.. ( N5:
//   20 entries; index 16 is N2's reserved bit, always 0) draws[..]= arms[..]= roles[..]= scopes[..]= xfers[..]=
//   norec[..]= idle[..]= present[..]= xr1= nullfs_keys= nullfs_refused= nullfs_draws= caster_draws= nullfs_eligible=
//   nullfs_pipes= tape_eye_scopes_pf= gpu_ms=avg/max n= lost= trips= tripped= refused= plan_us=avg/max verdict[ok,..]=
//   nfg= skip_ps=<idx>:<hash>*n+..;.. blur_roles=ok:,s850:,other:,none: (N3 ceiling 4096: plan frames by the bloom role
//   search's verdict - armed on ok, s850 and other) sunx2_dups= n5_ceil_fam= emis_list= lampsx=c:m:u (N5: 524288's
//   duplicate draws - also in skipped[sunx2] -, lampsx's family mask, the emissive list's size - 262144 with an empty
//   list is refused -, the window's lampsx pairing: paired contributions: their marks: qualifying contributions without
//   an adjacent mark, kept)
//   nfg trip ... / nfg refused ... / nfg ceiling bits a -> b (once each)
//
// HOOKS (graphics_system.cpp; each one line behind a byte / size_t test):
//   * PrepareFrameTextures, before NdLitePlanEnd: NfgPlanFrame (latch + plan + census over the records);
//   * RecordNativeFrame: NfgFrameStart after BloomOffFrameStart (+ scope exit NfgFrameExit); the record loop, after the
//     bloom-off hook: command_index >= nfg_due_ -> NfgAtCommand; after the loop (outside every scope): NfgLoopEnd;
//     after RecordPresent: NfgFrameEnd (the end timestamp, the 5 s lines);
//   * the Record* guards above; GetOrCreatePipeline / the lookup context: bit 1024; RegisterShader's colourless modules:
//     NativeShader::nfg_fs_pure; CompleteNativeFrameSlot: NfgOnSlotCompleted (the trip); teardown: NfgRelease.

inline constexpr uint32_t kNfgAtEndScope = 1u;  // NfgAtCommand: end the open scope before this command
inline constexpr uint32_t kNfgAtSkip = 2u;      // NfgAtCommand: do not record this command (a draw)
inline constexpr uint32_t kNfgAtArm = 4u;       // NfgAtCommand: after the scope ended, NfgArmCmd (a whole command)

class Gta4NativeGraphicsSystem::NfgGuard {
 public:
  NfgGuard(Gta4NativeGraphicsSystem* gs, VkCommandBuffer cb, uint32_t bit) : gs_(gs), cb_(cb), bit_(bit) {
    if (bit_) [[unlikely]] Begin();
  }
  ~NfgGuard() {
    if (bit_) [[unlikely]] End();
  }
  NfgGuard(const NfgGuard&) = delete;
  NfgGuard& operator=(const NfgGuard&) = delete;

 private:
  uint64_t Dropped() const {
#if REX_PLATFORM_ANDROID
    static_assert(quest_nfg::kCeilBitCount <= quest_stereo::kNfgCounterBits,
                  "stereo NfgSkip counters must cover every ceiling bit (else NfgTotals reads 0: a VACUOUS arm)");
#endif
    uint64_t sc = 0, xf = 0, nr = 0;
#if REX_PLATFORM_ANDROID
    quest_stereo::NfgTotals(idx_, &sc, &xf, &nr);
#endif
    return sc + xf;
  }
  void Begin() {
    prev_ = gs_->nfg_tape_bits_;
    prev_attr_ = gs_->nfg_tape_attr_;
    idx_ = uint32_t(std::countr_zero(bit_));
    before_ = Dropped();
    gs_->NfgTapeArm(cb_, prev_ | bit_, bit_);  // (drops counted under this, the innermost section's bit)
    if (gs_->nfg_ && idx_ < quest_nfg::kCeilBitCount) {
      ++gs_->nfg_->c.guards[idx_];
      if (gs_->nfg_recording_) gs_->nfg_->frame_guard_bits |= bit_;  // (present[] of the guard-only sites)
    }
  }
  void End() {
    gs_->NfgTapeArm(cb_, prev_, prev_attr_);
    if (gs_->nfg_ && idx_ < quest_nfg::kCeilBitCount && Dropped() == before_) ++gs_->nfg_->c.idle[idx_];
  }
  Gta4NativeGraphicsSystem* gs_;
  VkCommandBuffer cb_;
  uint32_t bit_;
  uint32_t prev_ = 0, prev_attr_ = 0, idx_ = 0;
  uint64_t before_ = 0;
};

void Gta4NativeGraphicsSystem::NfgTapeArm(VkCommandBuffer command_buffer, uint32_t bits, uint32_t attr) {
  nfg_tape_bits_ = bits;
  nfg_tape_attr_ = bits ? attr : 0u;
#if REX_PLATFORM_ANDROID
  quest_stereo::NfgSkip(command_buffer, bits, nfg_tape_attr_);
#else
  (void)command_buffer;
#endif
}

// N2 step 0b (RecordSurfaceMaterialization's guard): an eye-size materialization of the command being recorded -
// after the plan's G-buffer -> 16 (P13, 528 -> 813), at / before it -> 32768 (pregclr). 0 without a plan of this
// frame with a G-buffer (nfg_gbuf_last_ SIZE_MAX) or outside the record loop.
uint32_t Gta4NativeGraphicsSystem::NfgMatBit(uint32_t width, uint32_t height) const {
  if (!(nfg_ceiling_bits_ & (quest_nfg::kCeilP13 | quest_nfg::kCeilPreGClear))) [[likely]] return 0u;
  if (width != nfg_eye_w_ || height != nfg_eye_h_ || nfg_gbuf_last_ == SIZE_MAX ||
      diagnostic_command_index_ == SIZE_MAX)
    return 0u;
  return nfg_ceiling_bits_ &
         (diagnostic_command_index_ > nfg_gbuf_last_ ? quest_nfg::kCeilP13 : quest_nfg::kCeilPreGClear);
}

// Once per present (PrepareFrameTextures, else RecordNativeFrame's start).
void Gta4NativeGraphicsSystem::NfgLatch(uint32_t submitted_frame) {
  if (!nfg_) nfg_ = std::make_shared<NfgState>();
  NfgState& s = *nfg_;
  if (s.latched_frame == submitted_frame) return;
  s.latched_frame = submitted_frame;
  ++s.find_tick;
  s.prop_bits = NfgReadProp("debug.gta4.nfg_ceiling", s.serial_nfg, s.prop_bits, s.find_tick, s.pi_nfg);
  const uint32_t pd = NfgReadProp("debug.gta4.pd_ceiling", s.serial_pd, s.pd_bits, s.find_tick, s.pi_pd);
  if (pd != s.pd_bits && pd)
    NfgLog(fmt::format("nfg pd_ceiling alias: debug.gta4.pd_ceiling {} -> nfg bits {} (one property, one number set: "
                       "use debug.gta4.nfg_ceiling)",
                       pd, quest_nfg::MergePdCeiling(0, pd)));
  s.pd_bits = pd;
  const uint32_t want = quest_nfg::MergePdCeiling(s.prop_bits, s.pd_bits);
  if (want != s.want) {
    NfgLog(fmt::format("nfg ceiling bits {:#x} ({}) -> {:#x} ({}){}", s.want, quest_nfg::BitsText(s.want), want,
                       quest_nfg::BitsText(want), want ? " picture=wrong(ceiling): nobody wears the headset" : ""));
    // (the shared trip restarts only when the dirty part changes - quest_nfg::CeilTripReset)
    if (quest_nfg::CeilTripReset(s.want, want)) s.trip.Reset();
    s.want = want;
    s.tripped = s.refused = 0;
  }
  // Ceiling 262144 emis with an empty emissive list measures nothing - refused (logged once per property change; the
  // list is kN5EmissivePs[] + gta4_quest_n5_emis_ps).
  if ((want & quest_nfg::kCeilEmis) && !(s.refused & quest_nfg::kCeilEmis)) [[unlikely]] {
    if (!N5EmisCount()) {
      s.refused |= quest_nfg::kCeilEmis;
      NfgLog("nfg refused bits 0x40000 (emis): the emissive list is empty (fill kN5EmissivePs[] from the census or "
             "set gta4_quest_n5_emis_ps at launch)");
    }
  }
  const uint32_t cvar = REXCVAR_GET(gta4_quest_nfg);
  if (cvar != s.cvar)
    NfgLog(fmt::format("nfg gta4_quest_nfg {:#x} -> {:#x} (N0: no bit does anything yet)", s.cvar, cvar));
  s.cvar = cvar;
  s.census = REXCVAR_GET(gta4_quest_nfg_census);
  nfg_ceiling_bits_ = want & ~(s.tripped | s.refused);
#if REX_PLATFORM_ANDROID
  quest_xr::NfgSetCeiling(nfg_ceiling_bits_);
#endif
  N3Latch(submitted_frame);  // quest/nfg/n3_cvars.inc: gta4_quest_n3, after the ceiling bits
  N1Latch(submitted_frame);  // quest/n1/n1_cvars.inc: gta4_quest_n1, after the ceiling bits
  N2Latch(submitted_frame);  // quest/nfg/n2_cvars.inc: gta4_quest_n2, after the ceiling bits
  N5Latch(submitted_frame);  // quest/n5/n5_cvars.inc: gta4_quest_n5, after N2 (reads its MAT bit)
}

// PrepareFrameTextures, before NdLitePlanEnd (the records' view is open): the latch, the frame plan, the census.
void Gta4NativeGraphicsSystem::NfgPlanFrame(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame) {
  NfgLatch(submitted_frame);
  NfgState& s = *nfg_;
  s.plan_ok = false;
  s.acts.clear();
  s.cursor = 0;
  if (!(nfg_ceiling_bits_ & quest_nfg::kCeilPlanned) && !s.census) [[likely]] return;
  s.plan_frame = submitted_frame;
  if (!nd_lite_view_) {
    ++s.c.noplan_frames;  // (gta4_quest_nd_lite off or the frame's records refused: no plan, nothing skipped)
    return;
  }
  const uint64_t t0 = NdNowNs();
  quest_nfg::NfgFrameIn in;
  in.eye_w = nfg_eye_w_;  // (the last recorded frame's output extent; 0 on the very first frame)
  in.eye_h = nfg_eye_h_;
  // The live packed aliases (lazy[806] at any stage of any draw)
  s.alias_gens.assign(packed_alias_generations_.begin(), packed_alias_generations_.end());
  in.packed_alias = s.alias_gens.data();
  in.packed_alias_n = uint32_t(s.alias_gens.size());
  // Lampsx's families and emis's list (quest/n5/n5.inc; the census reads the list too)
  N5CeilIn(&in.n5_ceil_fam, &in.emis_ps, &in.emis_n);
  const quest_nfg::NfgLiteAccess access{nd_lite_view_, uint32_t(CommandType::kPresent)};
  s.plan = quest_nfg::Classify(access, in);
  s.c.lampsx_c += s.plan.lampsx_contribs;  // (N5: the lampsx pairing, logged per window)
  s.c.lampsx_m += s.plan.lampsx_marks;
  s.c.lampsx_u += s.plan.lampsx_unpaired;
  // N3 narrow ceiling 4096 (B1 + X1 + B2 + X2): the bloom chain's roles over the same records (ps_any: the roles
  // decide, not the blur hash gate; skip_ps shows the hashes).
  // A ceiling may give a wrong picture: it arms whenever step 4 named the roles, whatever a later exactness step (4b
  // alias, 5 s850, 6 readers, ...) refused (gated on ok() it measured nothing while s850 refuses). The line counts
  // the frames by role verdict: blur_roles=ok:,s850:,other:,none:.
  if (nfg_ceiling_bits_ & quest_nfg::kCeilBlur) [[unlikely]] {
    const NdBloomRoles br = NdBloomFindRoles(*nd_lite_view_, true);
    if (br.blur_roles_known()) quest_nfg::AddBlurActions(s.plan, br.b1, br.x1, br.b2, br.x2, br.b1_ps, br.b2_ps);
    ++s.c.blur_roles[br.ok() ? 0 : !br.blur_roles_known() ? 3 : br.why == kNdBloomRejS850 ? 1 : 2];
  }
  s.acts = quest_nfg::ActionsFor(s.plan, nfg_ceiling_bits_ & quest_nfg::kCeilPlanned);
  s.plan_ok = true;
  ++s.c.plan_frames;
  s.frame_present |= s.plan.present_bits;  // (counted at the frame's exit, with the guard-only sites)
  if (s.census) NfgCensusPlan(commands);
  // quest/n1/n1_cvars.inc N1F2CensusPlan: F2's census sources from this plan - T1's exponent / shape and the
  // order-aware lazy-823 readers (n1 bit 8 = quest_n1::kN1Census; n1_cvars.inc follows).
  if (s.census && n1_ && (n1_bits_ & 8u)) [[unlikely]] N1F2CensusPlan(commands);
  const uint64_t ns = NdNowNs() - t0;
  s.c.plan_ns += ns;
  s.c.plan_ns_max = std::max(s.c.plan_ns_max, ns);
}

// The per-frame GPU time trip's timestamps (as m28_gpu.inc: the frame's queue family must have them).
bool Gta4NativeGraphicsSystem::NfgTripInit() {
  NfgState& s = *nfg_;
  if (s.ts_init) return s.ts_init == 1;
  s.ts_init = 2;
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
  if (!valid_bits || props.limits.timestampPeriod <= 0.0f) return false;
  VkQueryPoolCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  info.queryType = VK_QUERY_TYPE_TIMESTAMP;
  info.queryCount = 4;  // (start, end) x 2 frame slots
  if (vulkan_device->functions().vkCreateQueryPool(vulkan_device->device(), &info, nullptr, &s.pool) != VK_SUCCESS) {
    s.pool = VK_NULL_HANDLE;
    return false;
  }
  s.device = vulkan_device;
  s.tick_ns = props.limits.timestampPeriod;
  s.tick_mask = valid_bits >= 64 ? ~0ull : (1ull << valid_bits) - 1;
  s.ready = {};
  s.ts_init = 1;
  return true;
}

// RecordNativeFrame, after BloomOffFrameStart (inside the stereo frame, before the first command, outside any scope).
void Gta4NativeGraphicsSystem::NfgFrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame, uint32_t width,
                                            uint32_t height) {
  nfg_eye_w_ = width;
  nfg_eye_h_ = height;
  nfg_frame_ = false;
  nfg_due_ = SIZE_MAX;
  nfg_cmd_bits_ = 0;
  nfg_cmd_index_ = SIZE_MAX;
  nfg_arm_armed_ = nfg_arm_pending_ = 0;
  nfg_gbuf_last_ = SIZE_MAX;
  NfgLatch(submitted_frame);  // (a no-op when PrepareFrameTextures latched this frame)
  NfgState& s = *nfg_;
  ++s.c.frames;
  s.ts_open = false;
  nfg_recording_ = nfg_ceiling_bits_ != 0;
  if (nfg_ceiling_bits_) [[unlikely]] {
    ++s.c.armed_frames;
    if (!NfgTripInit()) {
      s.refused |= nfg_ceiling_bits_;
      NfgLog(fmt::format("nfg refused bits {:#x}: no timestamps on the frame's queue family (no arm without its trip)",
                         nfg_ceiling_bits_));
      nfg_ceiling_bits_ = 0;
#if REX_PLATFORM_ANDROID
      quest_xr::NfgSetCeiling(0);
#endif
    } else {
      const uint32_t slot = active_frame_slot_ & 1u;
      const auto& dfn = s.device->functions();
      s.ready[slot] = 0;
      dfn.vkCmdResetQueryPool(command_buffer, s.pool, slot * 2, 2);
      dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, s.pool, slot * 2);
      s.ts_open = true;
    }
  } else if (n3_bits_.load(std::memory_order_relaxed) || N1NeedsTimestamps() || (n2_bits_ & quest_n2::kN2Work) ||
             (n5_bits_ & quest_n5::kN5Work))  // (N5: S-EFT / O-SEFT feed N5's own trip)
      [[unlikely]] {
    // (N2: the same bracket feeds N2's own trip, quest/nfg/n2_cvars.inc N2OnFrameGpu)
    // quest/nfg/n3_cvars.inc: the same frame bracket feeds N3's trip (the latch refused every GPU-changing bit when
    // NfgTripInit failed; a ceiling bit refuses N3, so the two never share a frame). N1 (quest/n1/n1_cvars.inc) the
    // same way for its GPU bits.
    if (NfgTripInit()) {
      const uint32_t slot = active_frame_slot_ & 1u;
      const auto& dfn = s.device->functions();
      s.ready[slot] = 0;
      dfn.vkCmdResetQueryPool(command_buffer, s.pool, slot * 2, 2);
      dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, s.pool, slot * 2);
      s.ts_open = true;
    }
  }
  const bool planned = s.plan_ok && s.plan_frame == submitted_frame;
  if (!planned && (nfg_ceiling_bits_ & quest_nfg::kCeilPlanned) && s.plan_frame != submitted_frame) ++s.c.noplan_frames;
  if (planned) {
#if REX_PLATFORM_ANDROID
    uint64_t serial = 0;
    if (quest_stereo::NdEyeWindowFrame(command_buffer, &serial) & 2u) s.plan.reasons |= 1u << quest_nfg::kRsWholeEye;
#endif
    s.plan.verdict = quest_nfg::kRsOk;
    for (uint8_t r = 1; r < quest_nfg::kRsCount; ++r)
      if (s.plan.reasons >> r & 1u) {
        s.plan.verdict = r;
        break;
      }
    ++s.c.verdict[s.plan.verdict];
    // The materialization guard's phase split (NfgMatBit); a frame without a G-buffer keeps SIZE_MAX
    if (s.plan.roles.gbuf_first != kNdGmNone) nfg_gbuf_last_ = s.plan.roles.gbuf_last;
    if (s.census) NfgCensusFrame();
    // (an action list planned under other bits than this frame's - the trip dropped them in between - is not walked)
    if (!s.acts.empty() && (nfg_ceiling_bits_ & quest_nfg::kCeilPlanned)) {
      nfg_frame_ = true;
      nfg_due_ = s.acts[0].index;
    }
  }
}

// The record loop, command_index >= nfg_due_ (after the loop-top hooks, before the command's own work): applies this
// command's action. Returns kNfgAtEndScope / kNfgAtSkip / kNfgAtArm (the caller ends the open scope, unarmed, then
// calls NfgArmCmd; the loop top of the next command ends the armed command's scope and disarms: NfgCmdDisarm).
uint32_t Gta4NativeGraphicsSystem::NfgAtCommand(size_t command_index) {
  NfgState& s = *nfg_;
  uint32_t out = 0;
  nfg_cmd_bits_ = 0;
  nfg_cmd_index_ = SIZE_MAX;
  while (s.cursor < s.acts.size() && s.acts[s.cursor].index < command_index) {
    ++s.cursor;
    ++s.c.missed_acts;  // its command was never reached by this hook (a lazy-resolve skip before it, ...)
  }
  if (s.cursor < s.acts.size() && s.acts[s.cursor].index == command_index) {
    const quest_nfg::NfgAction a = s.acts[s.cursor++];
    for (uint32_t m = a.bit; m; m &= m - 1u) {
      const uint32_t i = uint32_t(std::countr_zero(m));
      if (i >= quest_nfg::kCeilBitCount) continue;
      if (a.kind == quest_nfg::kActSkipDraw) {
        ++s.c.draws[i];
        NfgNoteSkipPs(i, a.ps);
      } else if (a.kind == quest_nfg::kActArmCmd) {
        ++s.c.arms[i];
      } else {
        ++s.c.roles[i];
      }
    }
    switch (a.kind) {
      case quest_nfg::kActSkipDraw:
        out |= kNfgAtSkip;
        break;
      case quest_nfg::kActArmCmd:
        // the open scope ends (unarmed: its flushes belong to the work before), then the tape is armed (NfgArmCmd)
        out |= kNfgAtEndScope | kNfgAtArm;
        quest_nfg::NfgCmdArm{nfg_arm_armed_, nfg_arm_pending_}.Choose(a.bit);
        break;
      default:
        nfg_cmd_bits_ = a.bit;
        nfg_cmd_index_ = command_index;
        break;
    }
  }
  nfg_due_ = nfg_cmd_bits_                 ? command_index + 1
             : s.cursor < s.acts.size() ? size_t(s.acts[s.cursor].index)
                                        : SIZE_MAX;
  return out;
}

// After NfgAtCommand's kNfgAtArm and the caller's end of the open scope: the tape armed for the whole command.
void Gta4NativeGraphicsSystem::NfgArmCmd(VkCommandBuffer command_buffer) {
  const uint32_t bits = quest_nfg::NfgCmdArm{nfg_arm_armed_, nfg_arm_pending_}.Arm();
  NfgTapeArm(command_buffer, bits, bits & (0u - bits));  // (attributed to its lowest bit)
}

// The loop top of the command after an armed one (the caller ended the armed command's scope, still armed): off.
void Gta4NativeGraphicsSystem::NfgCmdDisarm(VkCommandBuffer command_buffer) {
  quest_nfg::NfgCmdArm{nfg_arm_armed_, nfg_arm_pending_}.Disarm();
  NfgTapeArm(command_buffer, 0, 0);
}

// After the record loop (every scope ended, the last one still armed): the last command's arm off, nothing planned
// past the loop.
void Gta4NativeGraphicsSystem::NfgLoopEnd(VkCommandBuffer command_buffer) {
  if (nfg_arm_armed_) NfgCmdDisarm(command_buffer);
  nfg_arm_armed_ = nfg_arm_pending_ = 0;
  if (nfg_) {
    for (; nfg_->cursor < nfg_->acts.size(); ++nfg_->cursor) ++nfg_->c.missed_acts;
  }
  nfg_frame_ = false;
  nfg_due_ = SIZE_MAX;
  nfg_cmd_bits_ = 0;
  nfg_cmd_index_ = SIZE_MAX;
}

// RecordNativeFrame's scope exit (also on an early return): nothing stays armed past the frame; the end timestamp of
// a frame that did not reach NfgFrameEnd (early return / temporal path); present[] of the frame.
void Gta4NativeGraphicsSystem::NfgFrameExit(VkCommandBuffer command_buffer) {
  if (nfg_tape_bits_) [[unlikely]] NfgTapeArm(command_buffer, 0, 0);
  nfg_arm_armed_ = nfg_arm_pending_ = 0;
  nfg_recording_ = false;
  N2FrameExit();  // quest/nfg/n2_cvars.inc: nothing of the recorded frame stays set
  if (n5_seft_sample_ || n5_seft_v_ != SIZE_MAX || n5_dry_frame_ || n5_seft_capture_ || n5_l_frame_ || n5_bind_ ||
      n5_l_rec_) [[unlikely]]
    N5FrameExit();  // quest/n5/n5.inc: O-SEFT's sample / B pointers, L's cursors off
  if (nfg_) {
    NfgState& s = *nfg_;
    if (s.ts_open) [[unlikely]] NfgWriteEndTimestamp(command_buffer);
    if (const uint32_t present = s.frame_present | s.frame_guard_bits) [[unlikely]] {
      for (uint32_t m = present & ((1u << quest_nfg::kCeilBitCount) - 1u); m; m &= m - 1u)
        ++s.c.present[std::countr_zero(m)];
      s.frame_present = s.frame_guard_bits = 0;
    }
  }
  nfg_frame_ = false;
  nfg_due_ = SIZE_MAX;
  nfg_cmd_bits_ = 0;
  nfg_cmd_index_ = SIZE_MAX;
}

// After RecordPresent (T7): the end timestamp; the 5 s lines.
void Gta4NativeGraphicsSystem::NfgWriteEndTimestamp(VkCommandBuffer command_buffer) {
  NfgState& s = *nfg_;
  const uint32_t slot = active_frame_slot_ & 1u;
  s.device->functions().vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.pool, slot * 2 + 1);
  s.ready[slot] = 1;
  s.ts_open = false;
}

void Gta4NativeGraphicsSystem::NfgFrameEnd(VkCommandBuffer command_buffer) {
  if (!nfg_) return;
  NfgState& s = *nfg_;
  if (s.ts_open) NfgWriteEndTimestamp(command_buffer);
  const uint64_t now = NdNowNs();
  if (!s.win_ns) s.win_ns = now;
  if (now - s.win_ns < 5000000000ull) return;
  const double seconds = double(now - s.win_ns) * 1e-9;
  s.win_ns = now;
  if (s.census) NfgCensusLog(seconds);
  if (nfg_ceiling_bits_ || s.last_logged_bits || s.tripped || s.refused) NfgCeilingLog(seconds);
  s.last_logged_bits = nfg_ceiling_bits_;
  if (n3_) [[unlikely]] N3Log(seconds);  // The GTA4NFG n3 line (quest/nfg/n3_cvars.inc)
  if (n1_) [[unlikely]] N1Log(seconds);  // The GTA4NFG n1 line (quest/n1/n1_cvars.inc)
  if (n2_) [[unlikely]] N2Log(seconds);  // The GTA4NFG n2 line (quest/nfg/n2_cvars.inc)
  if (n5_) [[unlikely]] N5Log(seconds);  // The GTA4NFG n5 line (quest/n5/n5.inc)
}

void Gta4NativeGraphicsSystem::NfgCeilingLog(double seconds) {
  NfgState& s = *nfg_;
  const NfgState::Counters& c = s.c;
  const NfgState::Counters& w = s.w0;
  const uint64_t frames = c.frames - w.frames;
  uint64_t sc[quest_nfg::kCeilBitCount] = {}, xf[quest_nfg::kCeilBitCount] = {}, nr[quest_nfg::kCeilBitCount] = {};
  uint64_t eye = 0, tframes = 0, xr1 = 0, xr1_only = 0;
#if REX_PLATFORM_ANDROID
  for (uint32_t i = 0; i < quest_nfg::kCeilBitCount; ++i) quest_stereo::NfgTotals(i, &sc[i], &xf[i], &nr[i]);
  quest_stereo::NfgTapeScopes(&eye, &tframes);
  xr1 = quest_xr::NfgXr1Skipped();
  xr1_only = quest_xr::NfgXr1OnlySkipped();  // The copies ceiling 8192 alone dropped
#endif
  const auto list = [](const uint64_t* v) {
    std::string out;
    for (uint32_t i = 0; i < quest_nfg::kCeilBitCount; ++i) out += fmt::format("{}{}", i ? "," : "", v[i]);
    return out;
  };
  uint64_t d_draws[quest_nfg::kCeilBitCount], d_arms[quest_nfg::kCeilBitCount], d_roles[quest_nfg::kCeilBitCount],
      d_sc[quest_nfg::kCeilBitCount], d_xf[quest_nfg::kCeilBitCount], d_nr[quest_nfg::kCeilBitCount],
      d_idle[quest_nfg::kCeilBitCount], d_present[quest_nfg::kCeilBitCount], skipped[quest_nfg::kCeilBitCount];
  std::string guards;
  for (uint32_t i = 0; i < quest_nfg::kCeilBitCount; ++i) {
    d_draws[i] = c.draws[i] - w.draws[i];
    d_arms[i] = c.arms[i] - w.arms[i];
    d_roles[i] = c.roles[i] - w.roles[i];
    d_sc[i] = sc[i] - s.tape_scopes0[i];
    d_xf[i] = xf[i] - s.tape_xfers0[i];
    d_nr[i] = nr[i] - s.tape_norec0[i];
    d_idle[i] = c.idle[i] - w.idle[i];
    d_present[i] = c.present[i] - w.present[i];
    skipped[i] = d_draws[i] + d_sc[i] + d_xf[i];
    guards += fmt::format("{}{}/{}", i ? "," : "", c.guards[i] - w.guards[i], d_idle[i]);
  }
  const uint64_t d_xr1 = xr1 - s.xr1_0, d_null = c.nullfs_keys - w.nullfs_keys;
  const uint64_t d_xr1_only = xr1_only - s.xr1_only0;
  const uint64_t d_null_draws = c.nullfs_draws - w.nullfs_draws, d_casters = c.caster_draws - w.caster_draws;
  skipped[0] += d_xr1;
  skipped[quest_nfg::CeilIndex(quest_nfg::kCeilXr1Only)] += d_xr1_only;  // (N1: attributed to its bit)
  skipped[quest_nfg::CeilIndex(quest_nfg::kCeilAtlasNullFs)] += d_null_draws;  // (per draw, not per lookup)
  // 524288 sunx2 is "engaged" by the duplicate draws it issued (one per vkCmdDraw* repeated)
  const uint64_t d_sunx2 = c.sunx2_dups - w.sunx2_dups;
  skipped[quest_nfg::CeilIndex(quest_nfg::kCeilSunX2)] += d_sunx2;
  std::string skip_ps;
  for (uint32_t i = 0; i < quest_nfg::kCeilBitCount; ++i) {
    const auto& v = s.skip_ps[i];
    if (v.empty() && !s.skip_ps_other[i]) continue;
    skip_ps += fmt::format("{}{}:", skip_ps.empty() ? "" : ";", i);
    for (size_t k = 0; k < v.size(); ++k) skip_ps += fmt::format("{}{:016X}*{}", k ? "+" : "", v[k].first, v[k].second);
    if (s.skip_ps_other[i]) skip_ps += fmt::format("{}other*{}", v.empty() ? "" : "+", s.skip_ps_other[i]);
  }
  size_t pipes = 0;
  {
    std::lock_guard<std::mutex> lock(s.nullfs_mutex);
    pipes = s.nullfs_pipes.size();
  }
  const uint64_t gpu_n = c.gpu_frames - w.gpu_frames;
  const double gpu_avg = gpu_n ? (c.gpu_ms_sum - w.gpu_ms_sum) / double(gpu_n) : 0.0;
  const uint64_t plans = c.plan_frames - w.plan_frames;
  std::string verdict;
  for (uint32_t r = 0; r < quest_nfg::kRsCount; ++r)
    verdict += fmt::format("{}{}:{}", r ? "," : "", quest_nfg::ReasonName(r), c.verdict[r] - w.verdict[r]);
  NfgLog(fmt::format(
      "ceiling bits={:#x} ({}) picture={} s={:.1f} frames={} armed={} plan=ok:{},noplan:{} missed={} "
      "skipped[{}]={} "
      "draws[]={} arms[]={} "
      "roles[]={} scopes[]={} xfers[]={} norec[]={} guards/idle[]={} present[]={} xr1={} nullfs_keys={} "
      "nullfs_refused={} nullfs_draws={} caster_draws={} nullfs_eligible={} nullfs_pipes={} "
      "tape_eye_scopes_pf={:.1f} gpu_ms={:.2f}/{:.2f} n={} lost={} trips={} tripped={:#x} refused={:#x} "
      "plan_us={:.0f}/{:.0f} verdict[{}] nfg={:#x} skip_ps={} blur_roles=ok:{},s850:{},other:{},none:{} "
      "sunx2_dups={} n5_ceil_fam={:#x} emis_list={} lampsx={}:{}:{}",
      nfg_ceiling_bits_, quest_nfg::BitsText(nfg_ceiling_bits_), nfg_ceiling_bits_ ? "wrong(ceiling)" : "shipped",
      seconds, frames, c.armed_frames - w.armed_frames, plans, c.noplan_frames - w.noplan_frames,
      c.missed_acts - w.missed_acts, quest_nfg::kCeilNamesCsv, list(skipped), list(d_draws), list(d_arms), list(d_roles), list(d_sc), list(d_xf),
      list(d_nr), guards, list(d_present), d_xr1, d_null, c.nullfs_refused - w.nullfs_refused, d_null_draws,
      d_casters, c.nullfs_eligible - w.nullfs_eligible, pipes, tframes - s.tape_frames0 ? double(eye - s.tape_eye0) / double(tframes - s.tape_frames0) : 0.0, gpu_avg,
      c.gpu_ms_max, gpu_n, c.gpu_lost - w.gpu_lost, c.trips - w.trips, s.tripped, s.refused,
      plans ? double(c.plan_ns - w.plan_ns) / double(plans) / 1000.0 : 0.0, double(c.plan_ns_max) / 1000.0, verdict,
      s.cvar, skip_ps.empty() ? "-" : skip_ps, c.blur_roles[0] - w.blur_roles[0], c.blur_roles[1] - w.blur_roles[1],
      c.blur_roles[2] - w.blur_roles[2], c.blur_roles[3] - w.blur_roles[3], d_sunx2, N5CeilFam(), N5EmisCount(),
      c.lampsx_c - w.lampsx_c, c.lampsx_m - w.lampsx_m, c.lampsx_u - w.lampsx_u));
  for (uint32_t i = 0; i < quest_nfg::kCeilBitCount; ++i) {
    s.skip_ps[i].clear();
    s.skip_ps_other[i] = 0;
  }
  s.w0 = c;
  s.w0.gpu_ms_max = 0.0;
  s.c.gpu_ms_max = 0.0;
  s.c.plan_ns_max = 0;
  for (uint32_t i = 0; i < quest_nfg::kCeilBitCount; ++i) {
    s.tape_scopes0[i] = sc[i];
    s.tape_xfers0[i] = xf[i];
    s.tape_norec0[i] = nr[i];
  }
  s.tape_eye0 = eye;
  s.tape_frames0 = tframes;
  s.xr1_0 = xr1;
  s.xr1_only0 = xr1_only;
}

// After the slot fence (CompleteNativeFrameSlot): the frame's GPU time, the trip.
void Gta4NativeGraphicsSystem::NfgOnSlotCompleted(uint32_t slot) {
  if (!nfg_) [[likely]] return;
  NfgState& s = *nfg_;
  if (slot >= 2 || !s.ready[slot] || !s.pool || !s.device) return;
  s.ready[slot] = 0;
  uint64_t ts[2] = {};
  if (s.device->functions().vkGetQueryPoolResults(s.device->device(), s.pool, slot * 2, 2, sizeof(ts), ts,
                                                  sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
    ++s.c.gpu_lost;
    return;
  }
  const double ms = double((ts[1] - ts[0]) & s.tick_mask) * s.tick_ns * 1e-6;
  ++s.c.gpu_frames;
  s.c.gpu_ms_sum += ms;
  s.c.gpu_ms_max = std::max(s.c.gpu_ms_max, ms);
  const bool trip = s.trip.Feed(ms);
  if (n3_) [[unlikely]] N3OnFrameGpu(ms, trip);  // The same trip drops every n3 bit
  if (n1_) [[unlikely]] N1OnFrameGpu(ms, trip);  // And every n1 GPU bit
  if (n2_) [[unlikely]] N2OnFrameGpu(ms);  // Its own trip instance (quest/nfg/n2_cvars.inc)
  if (n5_) [[unlikely]] N5OnFrameGpu(ms);  // Its own trip instance (quest/n5/n5.inc)
  if (trip && nfg_ceiling_bits_) {
    ++s.c.trips;
    s.tripped |= s.want;
    NfgLog(fmt::format("nfg trip: frame GPU {:.2f} ms (median {:.2f} ms, {} in a row over 2x, abs {:.0f} ms) -> bits "
                       "{:#x} dropped until debug.gta4.nfg_ceiling changes",
                       ms, s.trip.last_median, s.trip.over_run, s.trip.abs_ms, s.want));
    nfg_ceiling_bits_ = 0;
#if REX_PLATFORM_ANDROID
    quest_xr::NfgSetCeiling(0);
#endif
  }
}

// N5 step 0 ceiling 524288 sunx2 (the old-path draw emission of RecordPrimitive / RecordPrimitiveUp /
// RecordIndexedPrimitive, NfgRoleBit(kCeilSunX2)): one vkCmdDraw* issued a second time with the same bound state.
void Gta4NativeGraphicsSystem::NfgNoteSunX2() {
  if (nfg_) ++nfg_->c.sunx2_dups;
}

// A planned draw skip of ceiling bit index i: its pixel shader in the window's list (top 6 by first seen, + other).
void Gta4NativeGraphicsSystem::NfgNoteSkipPs(uint32_t i, uint64_t ps) {
  auto& v = nfg_->skip_ps[i];
  for (auto& e : v)
    if (e.first == ps) {
      ++e.second;
      return;
    }
  if (v.size() < 6) v.emplace_back(ps, 1u);
  else ++nfg_->skip_ps_other[i];
}

// Bit 1024, GetOrCreateDrawPipeline (per draw, after the lookup): a draw into an atlas-shaped colourless target is a
// caster; one whose pipeline is a null-FS variant counts as engaged (the share is logged next to it).
// N3 B0 (the re-gate of arm 1024): eligible = the draws whose pipeline NfgNullFsVariant judged with the same inputs it
// keys on, minus the purity test (an atlas-shaped colourless target, the BOUND variant's colourless module, the key's
// alpha test / alpha-to-coverage off, the key's depth write on; one predicate, not a second copy over the raw command
// state). The pipelines are marked at their lookup (NfgNoteEligiblePipeline) and each draw binding one counts here.
// run_validate.py judges nullfs_draws / nullfs_eligible >= 0.8: the share of the replaceable casters whose fragment
// stage N0's purity rule actually removed (0 eligible = VACUOUS).
void Gta4NativeGraphicsSystem::NfgNoteDraw(VkPipeline pipeline, const NativeRenderingTarget& target,
                                           const NativeCommand& command) {
  (void)command;
  if (!nfg_ || !pipeline) return;
  bool any_color = false;
  for (VkFormat format : target.color_formats) any_color |= format != VK_FORMAT_UNDEFINED;
  const bool atlas = !any_color && target.width >= 1024 && target.width == target.height &&
                     (target.depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT ||
                      target.depth_format == VK_FORMAT_D32_SFLOAT);
  if (!atlas) return;
  NfgState& s = *nfg_;
  ++s.c.caster_draws;
  std::lock_guard<std::mutex> lock(s.nullfs_mutex);
  if (s.nullfs_pipes.count(pipeline)) ++s.c.nullfs_draws;
  if (s.eligible_pipes.count(pipeline)) ++s.c.nullfs_eligible;
}

// Bit 1024, GetOrCreateDrawPipelineCore around its GetOrCreatePipeline call (the memo is re-keyed while the bit is on,
// so the first lookup of every draw key runs it): NfgNullFsVariant leaves its eligibility (minus purity) in a
// thread-local flag; the returned pipeline is marked eligible. Reset before the call, consumed after it.
namespace {
thread_local bool nfg_key_eligible_tl = false;
}
void Gta4NativeGraphicsSystem::NfgKeyEligibleReset() { nfg_key_eligible_tl = false; }
void Gta4NativeGraphicsSystem::NfgNoteEligiblePipeline(VkPipeline pipeline) {
  const bool eligible = nfg_key_eligible_tl;
  nfg_key_eligible_tl = false;
  if (!eligible || !pipeline || !nfg_) return;
  std::lock_guard<std::mutex> lock(nfg_->nullfs_mutex);
  nfg_->eligible_pipes.insert(pipeline);
}

// Bit 1024, GetOrCreatePipeline: a null-FS variant was created (any thread).
void Gta4NativeGraphicsSystem::NfgNoteNullFsPipeline(VkPipeline pipeline) {
  if (!nfg_ || !pipeline) return;
  std::lock_guard<std::mutex> lock(nfg_->nullfs_mutex);
  nfg_->nullfs_pipes.insert(pipeline);
}

void Gta4NativeGraphicsSystem::NfgRelease() {
  if (!nfg_) return;
  if (nfg_->pool && nfg_->device)
    nfg_->device->functions().vkDestroyQueryPool(nfg_->device->device(), nfg_->pool, nullptr);
  nfg_.reset();
  nfg_ceiling_bits_ = 0;
  nfg_tape_bits_ = nfg_tape_attr_ = 0;
  nfg_arm_armed_ = nfg_arm_pending_ = 0;
  nfg_recording_ = false;
  nfg_frame_ = false;
  nfg_due_ = SIZE_MAX;
}

// Bit 1024 (GetOrCreatePipeline, after the colourless decision): 1 = the null-FS variant of an opaque atlas caster.
uint8_t Gta4NativeGraphicsSystem::NfgNullFsVariant(const NativeShader* pixel_shader, uint32_t pixel_variant,
                                                  bool colorless, bool alpha_test, bool alpha_to_mask,
                                                  bool depth_write, VkFormat depth_format, uint32_t width,
                                                  uint32_t height, bool prewarm) {
  if (prewarm || !colorless || !pixel_shader || !nfg_) return 0;
  const bool atlas = width >= 1024 && width == height &&
                     (depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT || depth_format == VK_FORMAT_D32_SFLOAT);
  if (!atlas || !depth_write) return 0;
  // (N3 B0: the eligible set is this predicate minus the purity test; NfgNoteEligiblePipeline marks the pipeline)
  if (!alpha_test && !alpha_to_mask && pixel_variant < 4) nfg_key_eligible_tl = true;
  if (alpha_test || alpha_to_mask || pixel_variant >= 4 || !(pixel_shader->nfg_fs_pure >> pixel_variant & 1u)) {
    ++nfg_->c.nullfs_refused;
    return 0;
  }
  ++nfg_->c.nullfs_keys;
  return 1;
}
