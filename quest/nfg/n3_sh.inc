// The SH1 side of N3 - A2's night constant-tail hold, the O-SB kNight oracle, the A0 O-SB identity probe, the A0
// night-shape probe, the A1 / A2 counters.
// Included by graphics_system.cpp right after quest/nfg/n3_cvars.inc (it works on SH1's NdShtState of
// quest/deferred/nd_sh_tail.inc, whose hooks call in here behind one bool / null test each). Pure part: quest/nfg/n3.h.
//
// A2 (gta4_quest_n3 bit 4; refused with gta4_quest_thold 0 or gta4_quest_nd_sh bit 1 off):
//   * TholdBeforePrepare sets thold_night_hold_ on a kNight T-hold record, and thold_night_noswap_ when this frame is
//     predicted to hold (N3NightSwapPredicted: a valid night reference and a previous night frame that held, was
//     sampled, was the first or re-recorded R0 after a 13 write); NdShtSwapRule then plans no R1 swap (a planned swap
//     runs anyway in FinalizePlannedResolveSwaps, and T5(b) refuses kSwapPlanned). Elsewhere R1 keeps today's swap
//     (refusing it on every kNight frame made R1 a copy on the first and every refused frame).
//   * The night seed (N3ShAtResolve): at night the title draws no caster, so SH1 sees no shadow window and R0 used to
//     look like a foreign write of 13. The resolve whose source is the remembered d0 (its HANDLE:
//     not the address word - another handle is another cached image) and whose destination is 13 (the remembered
//     generation) is taken as R0 (f.window set, f.d0 = the remembered d0).
//   * The facts (N3ShAtR0, quest_n3::N3DecideNight): kNight; no draw into d0, no other write and no release of d0
//     after the leading clear before R0; a full depth + stencil leading clear recorded, of the very image R0 reads (the
//     clear's depth_stencil and R0's source: the same handle AND SurfaceDescriptorsEqual - surface images are cached
//     per handle and descriptor; every own clear before R0 the same descriptor); no R0 clear flag (bit 9: the flow form would drop
//     a clear of d0 with R0 - refused, r0clear); the last RECORDED R0 was a constant-eligible night R0 with the same
//     clear values (the ClearCommand bytes hashed) and the same R0 command (the ResolveCommand bytes, 13's generation,
//     d0); 13 not written since that R0 (SH1's t13_writes, which counts recorded R0s and foreign writes) and the same
//     image. Then R0 is not recorded: SH1's kNdShtDrop (no content claim, 13's generation unchanged). Proof: n3.h.
//   * SB and R1 then meet T5(b) as on a hold frame (NdShtAtSb: skip_frame on, shadows_off off for the tail facts):
//     dropped when 15 provably holds SB(13, key), else recorded (reading a 13 that holds what R0 would write).
//   * The leading clear and the post-R0 kClear of d0 stay (the title's; d0's EDRAM base is shared with c14).
//   * NOT the N0 ceiling / tape arm: that keeps the renderer's bookkeeping as if the pass ran (right for a ceiling,
//     wrong for an exact hold).
// O-SB kNight (gta4_quest_n3_oracle N): every N-th would-hold night frame records R0 instead; 13 is captured right
//   before R0 (region 0) and right after it (region 1) and compared bit for bit after the slot fence (a D24 copy: the
//   low 24 bits). PASS = EXACT on every sample (R0 rewrote the bits 13 held), VACUOUS = no sample. A FAIL drops A2 until
//   the cvar changes. Negative control gta4_quest_sh_tail_oracle_neg 1: 13 cleared to 0.5 before the first capture
//   (every sample must DIFF: neg_ok; an EXACT one is BLIND). SB + R1's exactness on the held frames is O-SB mode 1's
//   (gta4_quest_sh_tail_oracle N, mode 1: held samples record the old tail and compare 15). gta4_quest_n3_neg bit 0
//   flips the stored clear value: every hold must refuse (why[clear]), none may hold.
// A0 (bit 1): one redraw frame per 300, after an executed R1: 13 (depth aspect) -> region 0, 15 -> region 1; the slot
//   fence compares them (the identity question: diff_share ~ 1.0 expected) and checks quest_n3::N3SbRef on 64 texels
//   (ref_bad: the ps9 formula, device IEEE; ref_bad_xenos: the guest's 0 * x = 0). A record, not a gate.
// A0 (bit 1): the first 3 night frames per log window - the clears of d0 before R0 (count, hash, full), the R0-like
//   resolve (flags), R1 at night (seen, planned swap), the night seed / chain / SB, the readers of 15.

// NdShtFrameBegin (SH1 active this frame): this frame's N3 switches; a readback whose slot never completed is dropped.
void Gta4NativeGraphicsSystem::N3ShFrameBegin() {
  NdShtState& s = *nd_sht_;
  N3State& n = *n3_;
  if (n.rb_pending && s.frames - n.rb_latch > 8) {
    NfgLog(fmt::format("n3 readback lost (kind {} f={})", n.rb_pending, n.rb_frame));
    n.rb_pending = 0;
  }
  const uint32_t bits = n3_bits_.load(std::memory_order_relaxed);
  if (!bits) return;
  NdShtState::Frame& f = s.f;
  f.n3_on = true;
  f.n3_probe = (bits & quest_n3::kN3Probe) != 0;
  f.n3_night = s.shadows_off && !s.diagnostic && (bits & (quest_n3::kN3A2 | quest_n3::kN3Probe));
}

// NdShtAtCommand, every resolve (before SH1's R0 check): the night seed, d0 writes before R0, R1 at night (probe).
void Gta4NativeGraphicsSystem::N3ShAtResolve(const NativeCommand& command, uint64_t dest) {
  NdShtState& s = *nd_sht_;
  NdShtState::Frame& f = s.f;
  if (!f.n3_night || command.bytes.size() < sizeof(ResolveCommand)) return;
  ResolveCommand r;
  std::memcpy(&r, command.bytes.data(), sizeof(r));
  const bool r0_like = !f.window && f.r0 == SIZE_MAX && (r.flags & 7u) == 4u && s.rem_d0.valid() &&
                       r.source.handle == s.rem_d0.handle && NdShtSameMem(r.source, s.rem_d0) && dest &&
                       dest == s.rem_t13_gen;
  if (r0_like) {
    f.n3_r0_like = true;
    f.n3_r0_like_flags = r.flags;
    if ((n3_bits_.load(std::memory_order_relaxed) & quest_n3::kN3A2) && thold_night_hold_) {
      f.window = true;  // (SH1's R0 check right after this takes it: the remembered d0 -> 13)
      f.d0 = s.rem_d0;
      f.n3_seeded = true;
    }
    return;
  }
  // another resolve of d0 after the leading clear and before R0 (a resolve-clear may write d0): no hold this frame
  if (f.r0 == SIZE_MAX && f.n3_clear_seen && s.rem_d0.valid() && NdShtDepthAlias(r.source, s.rem_d0))
    f.n3_d0_touch = true;
  if (f.n3_probe && s.rem_c14.valid() && r.source.handle == s.rem_c14.handle && dest && dest == s.rem_t15_gen) {
    f.n3_r1_night_seen = true;
    f.n3_r1_night_swap = command.resolve_swap != UINT32_MAX;
  }
}

// NdShtAtCommand, every clear (recorded or dropped): the night frame's clears of d0 before R0.
void Gta4NativeGraphicsSystem::N3ShAtClear(const NativeCommand& command, const ClearCommand& c, bool dropped) {
  NdShtState& s = *nd_sht_;
  NdShtState::Frame& f = s.f;
  if (!f.n3_night || f.r0 != SIZE_MAX || !s.rem_d0.valid()) return;
  const NativePipelineState* state = command.pipeline_state.get();
  if (!state || !NdShtDepthAlias(state->depth_stencil, s.rem_d0)) return;
  const bool ours = state->depth_stencil.handle == s.rem_d0.handle &&
                    NdShtShadowTargets(state->render_targets[0], state->depth_stencil);
  if (!ours || dropped || command.bytes.size() < sizeof(ClearCommand)) {
    if (f.n3_clear_seen) f.n3_d0_touch = true;  // (before the leading clear: overwritten by it)
    return;
  }
  // (every leading clear the same image - handle and descriptor; R0's source is checked against it)
  if (f.n3_clear_seen && !SurfaceDescriptorsEqual(state->depth_stencil, f.n3_clear_desc)) f.n3_clear_full = false;
  if (!f.n3_clear_seen) f.n3_clear_desc = state->depth_stencil;
  ++f.n3_clears;
  f.n3_clear_seen = true;
  f.n3_clear_hash = quest_n3::N3Mix(f.n3_clear_hash ? f.n3_clear_hash : 0xC1EAull, quest_n3::N3HashBytes(&c, sizeof(c)));
  f.n3_clear_full = f.n3_clear_full && NdShtFullDepthStencilClear(c.flags, c.left, c.top, c.right, c.bottom,
                                                                 state->depth_stencil.width,
                                                                 state->depth_stencil.height, true);
}

// NdShtAtCommand, every draw outside the shadow window: a draw into d0 after the leading clear before R0 (night), the
// readers of 15 at night (probe).
void Gta4NativeGraphicsSystem::N3ShAtDraw(const NativeCommand& command) {
  NdShtState& s = *nd_sht_;
  NdShtState::Frame& f = s.f;
  if (!f.n3_night) return;
  const NativePipelineState* state = command.pipeline_state.get();
  if (!state) return;
  if (f.r0 == SIZE_MAX && f.n3_clear_seen && s.rem_d0.valid() && NdShtDepthAlias(state->depth_stencil, s.rem_d0))
    f.n3_d0_touch = true;
  if (f.n3_probe && s.rem_t15_gen) {
    for (uint32_t t = 0; t < kTextureStageCount; ++t) {
      if (command.textures[t] && command.textures[t]->generation == s.rem_t15_gen) {
        ++f.n3_t15_readers;
        if (!f.n3_t15_ps && state->pixel_shader_resource) f.n3_t15_ps = state->pixel_shader_resource->hash;
        break;
      }
    }
  }
}

// SH1's R0 branch on a seeded night R0 (f.r0 / f.t13_gen / f.r0_clear_flag set): the A2 decision.
// Returns kNdShtDrop (R0 not recorded), kNdShtOutside (an O-SB kNight sample: 13 captured before R0) or 0.
uint32_t Gta4NativeGraphicsSystem::N3ShAtR0(const NativeCommand& command) {
  NdShtState& s = *nd_sht_;
  NdShtState::Frame& f = s.f;
  N3State& n = *n3_;
  ResolveCommand r{};
  if (command.bytes.size() >= sizeof(r)) std::memcpy(&r, command.bytes.data(), sizeof(r));
  const auto it = native_texture_images_.find(f.t13_gen);
  const VkImage t13 = it != native_texture_images_.end() && it->second ? it->second->resource.image : VK_NULL_HANDLE;
  quest_n3::N3NightFacts nf;
  nf.night = f.n3_night && thold_night_hold_;
  nf.chain = f.n3_seeded && command.bytes.size() >= sizeof(r);
  nf.window_draws = f.draws;
  nf.d0_touched = f.n3_d0_touch || s.pc.pending;  // (SH1(c)'s pending clear: R0 is its touch)
  // (the leading clear cleared the image R0 reads: R0's source descriptor equals the clear's - R0's source is also in
  // the hashed ResolveCommand, so the reference's key carries the cleared descriptor too)
  nf.leading_clear = f.n3_clear_seen && f.n3_clear_full && command.bytes.size() >= sizeof(r) &&
                     SurfaceDescriptorsEqual(r.source, f.n3_clear_desc);
  nf.r0_clear_flag = f.r0_clear_flag;
  f.n3_key = quest_n3::N3Mix(quest_n3::N3HashBytes(&r, sizeof(r)),
                             quest_n3::N3Mix(f.t13_gen, uint64_t(f.d0.handle) << 32 | f.d0.address));
  // gta4_quest_n3_neg bit 0: the stored clear value flipped -> every hold refuses (why[clear])
  const uint64_t ref_clear = s.n3_ref.clear_hash ^ ((n.neg & 1u) ? 1ull : 0ull);
  nf.last_night = s.n3_ref.valid;
  nf.clear_equal = ref_clear == f.n3_clear_hash;
  nf.key_equal = s.n3_ref.key == f.n3_key;
  nf.t13_untouched = s.n3_ref.t13_writes == s.t13_writes && t13 && t13 == s.n3_ref.t13_image;
  nf.rename = rr_ && RrRenamePlanned(command);  // EXACT-R0-RENAME (quest/rr/rr.inc): R0 must be recorded (off: one load)
  quest_n3::N3NightWhy why = quest_n3::N3DecideNight(nf);
  const bool a2 = (n3_bits_.load(std::memory_order_relaxed) & quest_n3::kN3A2) != 0;
  if (why == quest_n3::N3NightWhy::kHold && a2 && n.oracle && !n.rb_pending && !n.rb_failed &&
      ++n.night_counter % n.oracle == 0) {
    nf.sample = true;
    why = quest_n3::N3DecideNight(nf);  // kSample: R0 runs, 13 captured around it
  }
  f.n3_why = uint8_t(why);
  f.n3_ref_ok = quest_n3::N3NightRefEligible(nf);
  if (why == quest_n3::N3NightWhy::kHold && a2) {
    f.n3_r0_held = true;
    return kNdShtDrop;
  }
  if (why == quest_n3::N3NightWhy::kSample) {
    f.n3_cap_before_r0 = f.n3_cap_after_r0 = true;
    f.n3_neg = s.neg != 0;  // gta4_quest_sh_tail_oracle_neg 1: 13 cleared to 0.5 before the first capture
    return kNdShtOutside;
  }
  return 0;
}

// SH1's R0 branch after a RECORDED R0 (t13_writes already counted it): the night reference, or none.
// EXACT-R0-RENAME (quest/rr/rr.inc): this runs before RecordResolve; an R0 with a planned depth rename leaves 13 with
// the surface's current image (RrRenameImage), which is the image the next frame's t13_untouched must see.
void Gta4NativeGraphicsSystem::N3ShR0Recorded(const NativeCommand& command) {
  NdShtState& s = *nd_sht_;
  NdShtState::Frame& f = s.f;
  if (!f.n3_seeded || !f.n3_ref_ok) {
    s.n3_ref = NdShtState::N3NightRef{};
    return;
  }
  const auto it = native_texture_images_.find(f.t13_gen);
  s.n3_ref.valid = it != native_texture_images_.end() && it->second && it->second->resource.image;
  s.n3_ref.clear_hash = f.n3_clear_hash;
  s.n3_ref.key = f.n3_key;
  s.n3_ref.t13_writes = s.t13_writes;
  s.n3_ref.t13_gen = f.t13_gen;
  s.n3_ref.t13_image = s.n3_ref.valid ? it->second->resource.image : VK_NULL_HANDLE;
  if (s.n3_ref.valid && rr_) [[unlikely]]
    if (const VkImage renamed = RrRenameImage(command)) s.n3_ref.t13_image = renamed;
}

// NdShtAtCommand's kReleaseResource (n3 on): a release of d0 between the leading clear and the night R0 is a touch (the
// emulated R0 would read a recreated / materialized image, not the cleared one - SH1(c) treats it the same way); a
// release of 13's texture generation ends the night reference.
void Gta4NativeGraphicsSystem::N3ShAtRelease(const NativeCommand& command, uint32_t resource) {
  NdShtState& s = *nd_sht_;
  NdShtState::Frame& f = s.f;
  if (f.n3_night && f.n3_clear_seen && f.r0 == SIZE_MAX && resource && s.rem_d0.valid() &&
      resource == s.rem_d0.handle)
    f.n3_d0_touch = true;
  if (s.n3_ref.valid && command.released_texture_generation &&
      command.released_texture_generation == s.n3_ref.t13_gen)
    s.n3_ref = NdShtState::N3NightRef{};
}

// TholdBeforePrepare (a kNight record, A2 on): is this frame predicted to hold? Only then NdShtSwapRule refuses R1's
// swap (quest_n3::N3PredictNightHold). Runs on the recorder before PrepareFrameTextures; SH1's state is from the last
// observed frame.
bool Gta4NativeGraphicsSystem::N3NightSwapPredicted() const {
  if (!nd_sht_ || !n3_ || (n3_->oracle_off & quest_n3::kN3A2)) return false;
  return quest_n3::N3PredictNightHold(nd_sht_->n3_ref.valid, nd_sht_->n3_last_why);
}

// SH1's R1 branch (an executed R1, probe on): one redraw frame per 300 gets the A0 identity capture after it.
void Gta4NativeGraphicsSystem::N3ShAtR1() {
  NdShtState& s = *nd_sht_;
  NdShtState::Frame& f = s.f;
  N3State& n = *n3_;
  if (n.rb_pending || n.rb_failed || s.skip_frame || s.shadows_off || s.diagnostic || !f.chain || !f.sb_executed ||
      f.osb)
    return;
  if (n.ident_counter++ % 300 != 0) return;
  f.n3_ident_after_r1 = true;
}

// One whole-image readback of texture generation `gen` (13: its depth aspect, 4 B/texel; 15: R32) into region 0 / 1
// of N3's buffer, outside any scope. The barriers name the image's whole aspect (a D32S8 layout covers both aspects).
bool Gta4NativeGraphicsSystem::N3Capture(VkCommandBuffer command_buffer, uint64_t gen, uint32_t region) {
  N3State& n = *n3_;
  const auto it = native_texture_images_.find(gen);
  if (!gen || it == native_texture_images_.end() || !it->second) return false;
  NativeTextureImage& t = *it->second;
  if (!t.resource.image || t.layout == VK_IMAGE_LAYOUT_UNDEFINED || t.samples != VK_SAMPLE_COUNT_1_BIT) return false;
  VkImageAspectFlags copy_aspect = VK_IMAGE_ASPECT_COLOR_BIT;
  bool d24 = false;
  switch (t.format) {
    case VK_FORMAT_R32_SFLOAT:
    case VK_FORMAT_R32_UINT:
    case VK_FORMAT_R32_SINT:
      if (!(t.aspect & VK_IMAGE_ASPECT_COLOR_BIT)) return false;
      break;
    case VK_FORMAT_D32_SFLOAT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
      copy_aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
      break;
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D24_UNORM_S8_UINT:
      copy_aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
      d24 = true;
      break;
    default:
      return false;  // (another texel size: not compared)
  }
  if (copy_aspect == VK_IMAGE_ASPECT_DEPTH_BIT && !(t.aspect & VK_IMAGE_ASPECT_DEPTH_BIT)) return false;
  const VkDeviceSize bytes = VkDeviceSize(t.width) * t.height * 4;
  const VkDeviceSize part = NdLaAlign(bytes, 256);
  if (region == 0) {
    n.rb_w = t.width;
    n.rb_h = t.height;
    n.rb_d24 = d24 && gen == nd_sht_->f.t13_gen;
    n.rb_fmt13 = t.format;
  } else if (n.rb_w != t.width || n.rb_h != t.height) {
    return false;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  if (!n.rb.buffer || n.rb.capacity < 2 * part) {
    if (region != 0) return false;
    // (rb_pending == 0 does not mean idle - a region-0 copy of a frame whose region-1 capture was skipped, or a
    // readback dropped as lost, may still be in flight. Regrow only when no slot holds a copy.)
    if (n.rb_inflight) {
      ++n.rb_regrow_busy;
      return false;
    }
    if (n.rb.buffer) DestroyNativeUploadBuffer(n.rb);
    n.rb = NativeUploadBuffer{};
    if (!CreateNativeUploadBuffer(NdLaAlign(2 * part, 1u << 20), n.rb, true)) {
      n.rb = NativeUploadBuffer{};
      n.rb_failed = true;
      NfgLog("n3 readback buffer refused (A0 / O-SB kNight off)");
      return false;
    }
    n.rb_coherent = (vulkan_device->memory_types().host_coherent & (1u << n.rb.memory_type)) != 0;
  }
  n.rb_part = part;
  const VkImageLayout layout = t.layout;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(layout, t.aspect);
  NdLaBarrier(dfn, command_buffer, t.resource.image, t.aspect, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              sync.stages | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy copy{};
  copy.bufferOffset = VkDeviceSize(region) * part;
  copy.imageSubresource = {copy_aspect, 0, 0, 1};
  copy.imageExtent = {t.width, t.height, 1};
  dfn.vkCmdCopyImageToBuffer(command_buffer, t.resource.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, n.rb.buffer, 1,
                             &copy);
  {  // the slot whose command buffer now writes rb (cleared at that slot's completion in a later frame)
    const uint32_t slot = active_frame_slot_ & 1u;
    n.rb_inflight |= 1u << slot;
    n.rb_inflight_frame[slot] = nd_sht_->frames;
  }
  NdLaBarrier(dfn, command_buffer, t.resource.image, t.aspect, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT,
              sync.stages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
              sync.access | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
  return true;
}

// The readback is complete in the command buffer: the host barrier; compared at the slot fence (N3OnSlotCompleted).
void Gta4NativeGraphicsSystem::N3CaptureFinish(VkCommandBuffer command_buffer, uint8_t kind, bool neg) {
  N3State& n = *n3_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  VkMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0,
                           nullptr, 0, nullptr);
  n.rb_pending = kind;
  n.rb_slot = active_frame_slot_ & 1u;
  n.rb_latch = nd_sht_->frames;
  n.rb_frame = nd_sht_->frames;
  n.rb_neg = neg;
}

// NdShtOutside (outside any scope, before `index`): the O-SB kNight captures, the A0 identity capture.
void Gta4NativeGraphicsSystem::N3ShOutside(VkCommandBuffer command_buffer, size_t index) {
  NdShtState& s = *nd_sht_;
  NdShtState::Frame& f = s.f;
  N3State& n = *n3_;
  const auto skip = [&](const char* why) {
    f.n3_cap_before_r0 = f.n3_cap_after_r0 = f.n3_ident_after_r1 = false;
    NfgLog(fmt::format("n3 capture-skip f={} why={}", s.frames, why));
  };
  if (f.n3_cap_before_r0 && index == f.r0) {
    f.n3_cap_before_r0 = false;
    if (n.rb_pending) return skip("busy");
    if (f.n3_neg && !NdShtClear13(command_buffer)) return skip("neg-clear13");
    if (!N3Capture(command_buffer, f.t13_gen, 0)) return skip("capture-13-before");
    return;
  }
  if (f.n3_cap_after_r0 && f.r0 < kNdShtSeededR0 && index > f.r0) {
    f.n3_cap_after_r0 = false;
    if (n.rb_pending) return skip("busy");
    {
      // (a lazily skipped R0 leaves 13 as it was: a vacuous EXACT)
      const auto it = native_texture_images_.find(f.t13_gen);
      if (it == native_texture_images_.end() || !it->second || it->second->content.last_resolved_frame != s.submitted)
        return skip("r0-lazy");
    }
    if (!N3Capture(command_buffer, f.t13_gen, 1)) return skip("capture-13-after");
    N3CaptureFinish(command_buffer, 2, f.n3_neg);
    return;
  }
  if (f.n3_ident_after_r1 && f.r1 != SIZE_MAX && index > f.r1) {
    f.n3_ident_after_r1 = false;
    if (n.rb_pending) return skip("busy");
    {
      const auto it = native_texture_images_.find(f.t15_gen);
      if (it == native_texture_images_.end() || !it->second || it->second->content.last_resolved_frame != s.submitted)
        return skip("r1-lazy");
    }
    if (!N3Capture(command_buffer, f.t13_gen, 0) || !N3Capture(command_buffer, f.t15_gen, 1))
      return skip("capture-ident");
    N3CaptureFinish(command_buffer, 1, false);
  }
}

// NdShtEndFrame (SH1 active): the A1 / A2 counters of the frame, the A0 night shape.
void Gta4NativeGraphicsSystem::N3ShEndFrame() {
  NdShtState& s = *nd_sht_;
  NdShtState::Frame& f = s.f;
  N3State& n = *n3_;
  if (!f.n3_on) return;
  quest_n3::N3A1Frame a;
  // (a hold frame: the atlas is not redrawn. A1 changes T-hold kHold frames only (thold_sbr_hold_ follows the same
  // record): those are `hold`, the gates' denominator; holds by the own rule alone are hold_m12 - R1 stays a
  // planned swap there and T5(b) refuses kSwapPlanned, as today.)
  const bool held = s.skip_frame && !s.shadows_off && !s.diagnostic;
  a.hold = held && n3_thold_hold_;
  a.hold_m12 = held && !n3_thold_hold_;
  a.night = s.shadows_off;
  a.redraw = !s.skip_frame && !s.shadows_off;
  a.sb_dropped = f.sb_dropped;
  a.r1_copy = f.r1_executed && !f.r1_swap_planned;
  a.r1_swap = f.r1_executed && f.r1_swap_planned;
  a.seed_armed = f.m28_armed;
  a.seed_fired = f.m28_seeded;
  a.tail_why = uint8_t(f.tail);
  n.c.a1.Note(a);
  s.n3_last_why = f.n3_night ? f.n3_why : uint8_t(0xFF);  // (N3PredictNightHold: the next frame's swap refusal)
  if (!f.n3_night) return;
  ++n.c.a2_night;
  // the A2 swap refusal (TholdBeforePrepare predicted a hold): its new cost, an R1 copy where today swaps
  if (n3_night_swap_refused_) {
    ++n.c.a2_noswap;
    if (f.r1_executed && !f.r1_swap_planned) ++n.c.a2_r1_copy_new;
  }
  if (f.n3_seeded) ++n.c.a2_seeded;
  if (f.n3_r0_held) {
    ++n.c.a2_hold;
    if (f.sb_dropped) ++n.c.a2_sb_dropped;
    if (f.tail == NdShtTailWhy::kSwapPlanned) ++n.c.a2_swap;
    if (f.tail == NdShtTailWhy::kSample) ++n.c.a2_osb;  // (O-SB mode 1 recorded the old tail on this held frame)
  }
  if (f.r1_executed && !f.r1_swap_planned) ++n.c.a2_r1_copy;
  if (f.n3_why < n.c.a2_why.size()) {
    ++n.c.a2_why[f.n3_why];
  } else if (n3_bits_.load(std::memory_order_relaxed) & quest_n3::kN3A2) {
    // (no seeded R0: the T-hold record was not kNight, casters were drawn, or no R0-like resolve was seen)
    const quest_n3::N3NightWhy why = !thold_night_hold_ ? quest_n3::N3NightWhy::kNotNight
                                     : f.draws          ? quest_n3::N3NightWhy::kDraws
                                                        : quest_n3::N3NightWhy::kNoChain;
    ++n.c.a2_why[size_t(why)];
  }
  if (f.n3_probe && n.night_shape_logged < 3) {
    ++n.night_shape_logged;
    NfgLog(fmt::format(
        "n3 night-shape f={} thold_night={} seeded={} draws={} clears={} clear_hash={:016X} full={} d0_touch={} "
        "r0_like={} r0_flags={:#x} r0_clear={} clear_cmd_after_r0={} r1_seen={} r1_swap={} chain={} sb={} r0_held={} "
        "why={} tail={} t15_readers={} t15_ps={:016X} ref={}",
        s.frames, thold_night_hold_ ? 1 : 0, f.n3_seeded ? 1 : 0, f.draws, f.n3_clears, f.n3_clear_hash,
        f.n3_clear_full ? 1 : 0, f.n3_d0_touch ? 1 : 0, f.n3_r0_like ? 1 : 0,
        f.n3_seeded ? f.r0_flags : f.n3_r0_like_flags,
        (f.n3_seeded ? f.r0_flags : f.n3_r0_like_flags) & (1u << 9) ? "flag" : "none", f.clear_cmd_after_r0 ? 1 : 0,
        f.n3_r1_night_seen ? 1 : 0, f.n3_r1_night_swap ? 1 : 0, f.chain ? 1 : 0, f.sb == SIZE_MAX ? 0 : 1,
        f.n3_r0_held ? 1 : 0,
        f.n3_why < size_t(quest_n3::N3NightWhy::kCount) ? quest_n3::N3NightWhyName(quest_n3::N3NightWhy(f.n3_why)) : "-",
        NdShtTailWhyName(f.tail), f.n3_t15_readers, f.n3_t15_ps, s.n3_ref.valid ? 1 : 0));
  }
}

// CompleteNativeFrameSlot: a pending readback's compare (A0 identity / O-SB kNight).
void Gta4NativeGraphicsSystem::N3OnSlotCompleted(uint32_t slot) {
  if (!n3_ || !nd_sht_) [[likely]] return;
  N3State& n = *n3_;
  NdShtState& s = *nd_sht_;
  if (slot < 2 && (n.rb_inflight >> slot & 1u) && s.frames != n.rb_inflight_frame[slot]) n.rb_inflight &= ~(1u << slot);
  if (!n.rb_pending || slot != n.rb_slot || s.frames == n.rb_latch || !n.rb.mapping) return;
  const uint8_t kind = n.rb_pending;
  n.rb_pending = 0;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  if (!n.rb_coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = n.rb.memory;
    range.size = VK_WHOLE_SIZE;
    vulkan_device->functions().vkInvalidateMappedMemoryRanges(vulkan_device->device(), 1, &range);
  }
  const uint8_t* a = n.rb.mapping;
  const uint8_t* b = a + n.rb_part;
  const size_t pitch = size_t(n.rb_w) * 4;
  if (kind == 1) {
    const quest_n3::N3SbIdent id = quest_n3::N3CompareSbIdent(a, b, n.rb_w, n.rb_h, pitch, pitch, n.rb_d24);
    ++n.c.ident;
    NfgLog(fmt::format("n3 sb-ident n={} f={} size={}x{} fmt13={} d24={} px={} diff={} diff_share={:.4f} max_rel={:.3g} "
                       "ref_n={} ref_bad={} ref_bad_xenos={} first_bad={},{} got={:08X} want={:08X} identity={}",
                       n.c.ident, n.rb_frame, n.rb_w, n.rb_h, uint32_t(n.rb_fmt13), n.rb_d24 ? 1 : 0, id.px, id.diff,
                       id.DiffShare(), id.max_rel, id.ref_n, id.ref_bad, id.ref_bad_xenos, id.first_bad_i,
                       id.first_bad_j, id.first_bad_got, id.first_bad_want, id.diff ? "no" : "yes"));
    return;
  }
  const quest_n3::N3RawDiff d =
      quest_n3::N3CompareRaw32(a, b, n.rb_w, n.rb_h, pitch, n.rb_d24 ? 0x00FFFFFFu : 0xFFFFFFFFu);
  const bool equal = d.diff == 0;
  n.c.or_a2.Note(n.rb_neg, equal);
  const char* verdict = n.rb_neg ? (equal ? "BLIND" : "NEG_OK") : (equal ? "EXACT" : "DIFF");
  NfgLog(fmt::format("n3 osb-night n={} f={} neg={} size={}x{} d24={} px={} diff={} first={},{} verdict={} "
                     "cum: exact={} diff={} neg_ok={} blind={}",
                     n.c.or_a2.n, n.rb_frame, n.rb_neg ? 1 : 0, n.rb_w, n.rb_h, n.rb_d24 ? 1 : 0, d.px, d.diff,
                     d.first_x, d.first_y, verdict, n.c.or_a2.exact, n.c.or_a2.diff, n.c.or_a2.neg_ok,
                     n.c.or_a2.blind));
  if (!n.rb_neg && !equal) {
    n.oracle_off |= quest_n3::kN3A2;
    nd_sht_->n3_ref = NdShtState::N3NightRef{};
    NfgLog("n3 A2 off: O-SB kNight DIFF (R0 did not rewrite the bits 13 held) - until gta4_quest_n3 changes");
  }
}
