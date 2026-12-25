// EXACT-R0-RENAME, the renderer side (pure rules quest/rr/rr_logic.h). Included by
// glue/rexglue-sdk-main/src/graphics/gta4_native/graphics_system.cpp after nfg/n3_sh.inc (uses TholdMeta, NdShtState /
// NdShtDepthAlias / NdShtSurfOf, NdLaBarrier, NdLog, quest_n3::N3HashBytes).
//
// gta4_quest_rr (default 0 = every hook is one pointer / bit test, the players' path unchanged):
//   bit 1  R0 (d0 -> 13) by a depth image rename: PlanResolveSwap's r2 refusal is lifted for SH1's remembered chain
//          only (RrPlanDepth), ExecuteResolveSwap rotates the views (RrRotateViews), RecordResolve records a barrier
//          instead of the 1280^2 D32S8 copy (RrRecord), FinalizePlannedResolveSwaps undoes an unexecuted rename and
//          trips the bit (RrFinalizeUnexecuted).
//   bit 2  T4: on A2 night frames a full D+S clear of d0 that d0's image provably holds already is not recorded
//          (RrT4Hold at the head of the record loop's clear, after RrObserve and BEFORE target resolution / the scope
//          open / the depth-clear fold / the claims - a held clear opens no scope and claims nothing; RrT4Tag after
//          each recorded full clear of d0; RrObserve: every recorded command that binds / resolves / releases anything
//          aliasing d0's EDRAM range drops the tag).
// gta4_quest_rr_neg (never in fps runs): 1 13 cleared to depth 0.5 after each rename, 2 the dead rule refuses every
// clear, 4 T4 ignores the serials, 8 an unclaimed depth 0.5 write into d0 after each T4 hold (T4 keeps holding: the
// A2 sample must DIFF), 16 the same write + a depth serial bump before each T4 decision (T4 must miss: PASS).
//
// The GTA4ND line every 300 latched frames while a bit is set (and once after it goes to 0):
//   rr bits= f= depth= acc= exec= fast= late= unexec= dead_ok= dead_pc= dead_bad= view_bad= held_new= held_ret=
//      a2_seen= rej[..] t4[on= tag= drop= why[hold:,notag:,colour:,debt:,pending:,miss:] poison=]
//      orr[n= exact= diff= neg_ok= blind= lost= vbad= skip=] neg= trip=
// gta4_quest_rr_oracle N (never in fps runs): O-RR, every N-th recorded rename is a sample - d0's DEPTH at R0 (what
// the old copy would write into 13) vs the DEPTH of the image behind 13's prepared view right before 13's first reader
// after the post-R0 clear; one line `rr orr ...` per sample; a DIFF trips bit 1.

REXCVAR_DEFINE_UINT32(gta4_quest_rr, 0, "GTA IV/Graphics/Native Renderer",
                      "EXACT-R0-RENAME: bit 1 = R0 (the sun atlas depth resolve d0 "
                      "-> texture 13) by an image rename instead of a 1280^2 D32S8 copy (only on T-hold redraw / "
                      "night frames whose R0 is certainly recorded); bit 2 = T4: on A2 night frames a full depth + "
                      "stencil clear of d0 that d0 provably holds already is not recorded. 0 = off (the default: "
                      "today's path). Hot reload")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_rr_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "EXACT-R0-RENAME negative controls (never in fps runs; WRONG shadows on purpose): 1 = texture 13 "
                      "cleared to depth 0.5 right after each rename (O-RR must DIFF); 2 = the depth dead rule refuses "
                      "every clear (no rename: rej[dead]); 4 = T4 ignores the writer / materialized / owner serials; "
                      "8 = an unclaimed depth 0.5 write into d0 after each T4 hold (T4 keeps holding: the A2 oracle "
                      "sample must DIFF); 16 = the same write plus a depth serial bump before each T4 decision of a "
                      "tagged d0 (T4 must miss: the A2 sample must PASS). Hot reload")
    .range(0, 31)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_rr_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "EXACT-R0-RENAME O-RR (never in fps runs: two 1280^2 depth readbacks per sample): N = every N-th "
                      "recorded R0 rename is a sample - d0's depth at R0 (what the old copy would write into texture "
                      "13) against the depth of the image behind 13's prepared view right before 13's first reader "
                      "after the post-R0 clear, bit for bit (logcat GTA4ND `rr orr`; a DIFF trips bit 1; with "
                      "gta4_quest_rr_neg 1 every sample must DIFF). 0 = off. Hot reload")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

struct Gta4NativeGraphicsSystem::RrState {
  struct Counters {
    uint64_t frames = 0, depth = 0, acc = 0, exec = 0, fast = 0, late = 0, dead_ok = 0, dead_pc = 0, view_bad = 0,
             held_new = 0, held_ret = 0, a2_seen = 0;
    std::array<uint64_t, quest_rr::kRjCount> rej{};
    uint64_t t4_frames = 0, t4_tag = 0, t4_drop = 0, t4_poison = 0;
    std::array<uint64_t, size_t(quest_rr::T4Why::kCount)> t4_why{};
  };
  Counters c, w;  // session, window start
  uint32_t cvar = 0, bits = 0, neg = 0, logged_bits = 0;
  uint32_t latched_frame = UINT32_MAX;
  uint64_t frames_since_log = 0;
  quest_rr::Trip trip;
  // the held D|S attachment view of the image the texture holds, per renamed surface
  struct Held {
    VkImageView view = VK_NULL_HANDLE;
    quest_rr::HeldKey key;
  };
  std::unordered_map<const NativeSurfaceImage*, Held> held;
  std::vector<std::pair<VkImageView, uint64_t>> retired;  // view, submission of its last possible use
  // a rename waiting for d0's full clear (record loop)
  const NativeSurfaceImage* await = nullptr;
  uint64_t await_lifetime = 0;
  NdShtSurf await_d0{};
  // T4
  quest_rr::Tag tag;
  NdShtSurf tag_d0{};
  // O-RR: region 0 = d0's DEPTH at R0, region 1 = 13's view image before its first reader
  struct Orr {
    uint32_t every = 0;
    uint64_t counter = 0;
    NativeUploadBuffer rb;
    bool rb_coherent = false, rb_failed = false;
    VkDeviceSize part = 0;
    bool await2 = false;      // capture 1 recorded, capture 2 not yet
    bool pending = false;     // both recorded: compared once `submission` completed
    bool neg = false;         // rr_neg 1 at capture 1 (13 cleared to 0.5 after the rename: must DIFF)
    uint64_t submission = 0;  // the last submission whose command buffer writes rb
    uint32_t w = 0, h = 0, mask = 0xFFFFFFFFu, frame = 0;
    const NativeTextureImage* tex = nullptr;
    uint64_t gen = 0;
    VkImageView view = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;
    uint64_t n = 0, exact = 0, diff = 0, neg_ok = 0, blind = 0, lost = 0, vbad = 0, skip = 0;
  } orr;
};

// Once per present, before TholdBeforePrepare / PrepareFrameTextures (next to NfgLatch).
void Gta4NativeGraphicsSystem::RrLatch(uint32_t submitted_frame) {
  const uint32_t cvar = REXCVAR_GET(gta4_quest_rr);
  if (!rr_) [[likely]] {
    if (!cvar) {
      rr_bits_ = 0;
      return;
    }
    rr_ = std::make_shared<RrState>();
  }
  RrState& s = *rr_;
  if (s.latched_frame == submitted_frame) return;
  s.latched_frame = submitted_frame;
  rr_frame_ = submitted_frame;
  if (cvar != s.cvar) {
    NdLog(fmt::format("rr gta4_quest_rr {:#x} -> {:#x}", s.cvar, cvar));
    s.cvar = cvar;
  }
  s.neg = REXCVAR_GET(gta4_quest_rr_neg);
  s.orr.every = REXCVAR_GET(gta4_quest_rr_oracle);
  const uint32_t before = s.bits;
  s.bits = quest_rr::RrLatchBits(s.trip, cvar);
  if (before != s.bits && s.trip.tripped && (before & quest_rr::kRrRename))
    NdLog(fmt::format("rr trip: bit 1 off until gta4_quest_rr changes (unexec={} dead_bad={} oracle={})",
                      s.trip.unexec, s.trip.dead_bad, s.trip.oracle));
  rr_bits_ = s.bits;
  if (!(s.bits & quest_rr::kRrT4)) quest_rr::RrTagTouch(s.tag);
  ++s.c.frames;
  // retired held views whose last possible use completed
  if (!s.retired.empty()) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
    if (vulkan_device) {
      const auto& dfn = vulkan_device->functions();
      std::erase_if(s.retired, [&](const std::pair<VkImageView, uint64_t>& r) {
        if (r.second > completed_command_buffer_submission_) return false;
        dfn.vkDestroyImageView(vulkan_device->device(), r.first, nullptr);
        return true;
      });
    }
  }
  if (++s.frames_since_log >= 300 && (s.bits || s.logged_bits || s.cvar)) {
    s.frames_since_log = 0;
    RrLog();
  }
}

void Gta4NativeGraphicsSystem::RrLog() {
  RrState& s = *rr_;
  s.logged_bits = s.bits;
  const RrState::Counters& c = s.c;
  const RrState::Counters& w = s.w;
  std::string rej;
  for (uint32_t r = 1; r < quest_rr::kRjCount; ++r)
    if (const uint64_t d = c.rej[r] - w.rej[r])
      rej += fmt::format("{}{}:{}", rej.empty() ? "" : ",", quest_rr::kReasonNames[r], d);
  std::string t4why;
  for (size_t r = 0; r < c.t4_why.size(); ++r)
    t4why += fmt::format("{}{}:{}", r ? "," : "", quest_rr::kT4WhyNames[r], c.t4_why[r] - w.t4_why[r]);
  NdLog(fmt::format(
      "rr bits={:#x} f={} depth={} acc={} exec={} fast={} late={} unexec={} dead_ok={} dead_pc={} dead_bad={} "
      "view_bad={} held_new={} held_ret={} a2_seen={} rej[{}] t4[on={} tag={} drop={} why[{}] poison={}] {} neg={} "
      "trip={}",
      s.bits, c.frames - w.frames, c.depth - w.depth, c.acc - w.acc, c.exec - w.exec, c.fast - w.fast,
      c.late - w.late, s.trip.unexec, c.dead_ok - w.dead_ok, c.dead_pc - w.dead_pc, s.trip.dead_bad,
      c.view_bad - w.view_bad, c.held_new - w.held_new, c.held_ret - w.held_ret, c.a2_seen - w.a2_seen, rej,
      c.t4_frames - w.t4_frames, c.t4_tag - w.t4_tag, c.t4_drop - w.t4_drop, t4why, c.t4_poison - w.t4_poison,
      RrOrrLine(), s.neg, s.trip.tripped ? 1 : 0));
  s.w = s.c;
}

std::string Gta4NativeGraphicsSystem::RrOrrLine() const {
  const RrState::Orr& o = rr_->orr;
  return fmt::format("orr[n={} exact={} diff={} neg_ok={} blind={} lost={} vbad={} skip={}]", o.n, o.exact, o.diff,
                     o.neg_ok, o.blind, o.lost, o.vbad, o.skip);
}

// A2 (quest/nfg/n3_sh.inc N3ShAtR0): this R0 has a planned, not yet executed depth rename.
bool Gta4NativeGraphicsSystem::RrRenamePlanned(const NativeCommand& command) const {
  if (command.resolve_swap >= planned_resolve_swaps_.size()) return false;
  const PlannedResolveSwap& plan = planned_resolve_swaps_[command.resolve_swap];
  const bool planned = plan.depth_rename && !plan.executed;
  if (planned && rr_) ++rr_->c.a2_seen;  // (night R0s A2 decided with a planned rename; its refusals: why[rename])
  return planned;
}
// A2's night reference (N3ShR0Recorded, before RecordResolve): the image 13 will hold after this R0's rename.
VkImage Gta4NativeGraphicsSystem::RrRenameImage(const NativeCommand& command) const {
  if (command.resolve_swap >= planned_resolve_swaps_.size()) return VK_NULL_HANDLE;
  const PlannedResolveSwap& plan = planned_resolve_swaps_[command.resolve_swap];
  return plan.depth_rename && !plan.executed && plan.surface ? plan.surface->resource.image : VK_NULL_HANDLE;
}

// PlanResolveSwap's depth branch (instead of reject(2) while bit 1 is latched). true = planned.
bool Gta4NativeGraphicsSystem::RrPlanDepth(NativeCommand& command, NativeTextureImage& texture,
                                           const std::vector<NativeCommand*>& commands, size_t command_index,
                                           const ResolveCommand& resolve, uint32_t flags, bool paged,
                                           bool stable_slots) {
  RrState& s = *rr_;
  (void)flags;  // (normalized depth flags: the r2 test already ran; kept for the signature's symmetry)
  ++s.c.depth;
  const auto refuse = [&](quest_rr::Reason r) {
    ++s.c.rej[r];
    return false;
  };
  // ---- the frame: R0 certainly recorded ----
  {
    quest_rr::FrameFacts f;
    f.bit = (s.bits & quest_rr::kRrRename) != 0;
    const TholdMeta* t = thold_meta_.load(std::memory_order_acquire);
    f.thold_on = t && REXCVAR_GET(gta4_quest_thold) != 0 && REXCVAR_GET(gta4_quest_thold_neg) == 0;
    const quest_thold::Record* rec = !t ? nullptr : t->slots.frame.has ? &t->slots.frame.rec
                                                  : t->m.live          ? &t->m.live_rec
                                                                       : nullptr;
    f.has_record = rec != nullptr;
    f.verdict = rec ? rec->verdict : 0;
    f.a2_predict_hold = thold_night_noswap_ || ((n3_bits_.load(std::memory_order_relaxed) & quest_n3::kN3A2) &&
                                                N3NightSwapPredicted());
    f.shadow_interval = REXCVAR_GET(gta4_native_shadow_interval);
    f.shadow_held = REXCVAR_GET(gta4_quest_shadow_held) != 0 || sh_held_on_;
    f.m53 = m53s_ != nullptr || m53s_on_ || REXCVAR_GET(gta4_quest_m53_rdump) != 0 ||
            REXCVAR_GET(gta4_quest_m53_merge_probe) != 0;
    f.shskip = REXCVAR_GET(gta4_quest_m28_title_shskip) != 0;
    f.lazy = REXCVAR_GET(gta4_native_lazy_resolves);
    f.diagnostic = ShouldCaptureDiagnosticFrame(rr_frame_) || fire_frame_;
    if (const quest_rr::Reason r = quest_rr::RrFrameGate(f); r != quest_rr::kOk) return refuse(r);
  }
  // ---- SH1's remembered chain only ----
  const uint64_t dest_gen = command.resolve_destination ? command.resolve_destination->generation : 0;
  if (!nd_sht_ || !nd_sht_->rem_d0.valid() || !dest_gen || dest_gen != nd_sht_->rem_t13_gen ||
      resolve.source.handle != nd_sht_->rem_d0.handle || !NdShtSameMem(resolve.source, nd_sht_->rem_d0))
    return refuse(quest_rr::kRjNotR0);
  // ---- the pair ----
  GuestSurfaceView view{};
  const bool decoded = DecodeGuestSurfaceView(resolve.source, true, view);
  NativeSurfaceImage* surface =
      decoded ? GetOrCreateSurfaceImage(resolve.source, true, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false) : nullptr;
  quest_rr::PairFacts p;
  p.params = resolve.parameters_valid != 0;
  p.exponent = false;  // (depth: no exponent)
  p.level_or_slice = resolve.destination_level || resolve.destination_slice_or_face;
  p.msaa_view = !decoded || view.msaa_samples != xenos::MsaaSamples::k1X;
  p.tex_aspect = texture.aspect;
  p.tex_reflection = texture.is_reflection;
  p.tex_mips1 = texture.mip_levels == 1;
  p.tex_1x = texture.samples == VK_SAMPLE_COUNT_1_BIT;
  p.tex_2d = texture.source && texture.source->info.dimension == xenos::DataDimension::k2DOrStacked &&
             !texture.source->info.is_stacked && texture.view_type == VK_IMAGE_VIEW_TYPE_2D;
  p.tex_packed_depth = !texture.source || texture.source->packed_depth_source;
  p.tex_retiring = texture.descriptor_retirement_queued ||
                   (stable_slots && !native_stable_image_descriptor_table_->IsLive(texture.descriptor_slot));
  p.tex_view = texture.resource.view != VK_NULL_HANDLE && texture.resource.image != VK_NULL_HANDLE;
  const auto identity = [](VkComponentSwizzle swizzle, VkComponentSwizzle self) {
    return swizzle == VK_COMPONENT_SWIZZLE_IDENTITY || swizzle == self;
  };
  p.tex_identity = identity(texture.view_components.r, VK_COMPONENT_SWIZZLE_R) &&
                   identity(texture.view_components.g, VK_COMPONENT_SWIZZLE_G) &&
                   identity(texture.view_components.b, VK_COMPONENT_SWIZZLE_B) &&
                   identity(texture.view_components.a, VK_COMPONENT_SWIZZLE_A) &&
                   texture.view_range.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT &&
                   texture.view_range.baseMipLevel == 0 && texture.view_range.levelCount == 1 &&
                   texture.view_range.baseArrayLayer == 0 && texture.view_range.layerCount == 1;
  p.tex_stencil_view = texture.packed_stencil_view != VK_NULL_HANDLE;
  // RefreshPackedDepthAliases runs after this plan (right after PrepareFrameTextures) and creates a packed
  // alias's packed_stencil_view lazily on 13's CURRENT image: a live alias of 13 refuses the rename
  for (const uint64_t alias_gen : packed_alias_generations_) {
    const auto alias = native_texture_images_.find(alias_gen);
    if (alias != native_texture_images_.end() && alias->second && alias->second->source &&
        alias->second->source->packed_depth_source && dest_gen &&
        alias->second->source->packed_depth_source->generation == dest_gen) {
      p.tex_packed_alias = true;
      break;
    }
  }
  p.tex_usage = texture.usage;
  p.tex_format = uint32_t(texture.format), p.tex_w = texture.width, p.tex_h = texture.height;
  p.tex_lw = texture.logical_width, p.tex_lh = texture.logical_height;
  p.surf = surface != nullptr;
  if (surface) {
    p.surf_aspect = surface->aspect;
    p.surf_1x = surface->samples == VK_SAMPLE_COUNT_1_BIT;
    p.surf_reflection = surface->is_reflection;
    p.surf_sampled_view = surface->sampled_view != VK_NULL_HANDLE;
    p.surf_att_view = surface->resource.view != VK_NULL_HANDLE && surface->resource.image != VK_NULL_HANDLE;
    p.surf_released = pending_surface_release_ids_.contains(surface->lifetime_id);
    p.surf_usage = surface->quest_usage;
    p.surf_format = uint32_t(surface->format), p.surf_w = surface->width, p.surf_h = surface->height;
    p.surf_lw = surface->logical_width, p.surf_lh = surface->logical_height;
    const NativePlacementOwner* owner = FindPlacementOwner(resolve.source, true);
    p.own_owner = !owner || owner->image == surface;
    p.ever_written = surface->ever_written;
    p.depth_init = surface->aspect_content.Has(VK_IMAGE_ASPECT_DEPTH_BIT);
    p.full_rect = !resolve.source_rectangle_valid ||
                  (resolve.source_rectangle.left <= 0 && resolve.source_rectangle.top <= 0 &&
                   resolve.source_rectangle.right >= int32_t(surface->logical_width) &&
                   resolve.source_rectangle.bottom >= int32_t(surface->logical_height));
  }
  p.point0 = !resolve.destination_point_valid || (!resolve.destination_point.x && !resolve.destination_point.y);
  if (const quest_rr::Reason r = quest_rr::RrPairGate(p); r != quest_rr::kOk) return refuse(r);
  // ---- the dead rule: the first later touch of d0 is a full D+S clear of d0 ----
  {
    const NdShtSurf d0s = NdShtSurfOf(surface->descriptor);
    const bool stencil = (surface->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0;
    bool dead = false, decided = false;
    for (size_t next = command_index + 1, walked = 0; next < commands.size() && !decided; ++next) {
      const NativeCommand& later = *View(commands, next);
      quest_rr::ScanCmd sc;
      if (later.type == CommandType::kReleaseResource && later.bytes.size() >= sizeof(ReleaseResourceCommand)) {
        ReleaseResourceCommand release{};
        std::memcpy(&release, later.bytes.data(), sizeof(release));
        if (release.resource && release.resource == d0s.handle) sc.touch = quest_rr::Touch::kRelease;
      } else if (later.type == CommandType::kResolve && later.bytes.size() >= sizeof(ResolveCommand)) {
        ResolveCommand lr{};
        std::memcpy(&lr, later.bytes.data(), sizeof(lr));
        if (NdShtDepthAlias(lr.source, d0s)) sc.touch = quest_rr::Touch::kResolveSource;
      } else if (later.pipeline_state) {
        const auto& ps = *later.pipeline_state;
        const bool ds = NdShtDepthAlias(ps.depth_stencil, d0s);
        for (uint32_t slot = 0; slot < kRenderTargetCount; ++slot)
          if (ps.render_targets[slot].handle && NdShtDepthAlias(ps.render_targets[slot], d0s)) sc.colour_alias = true;
        if (ds || sc.colour_alias) {
          sc.touch = quest_rr::Touch::kBind;
          if (later.type == CommandType::kClear && later.bytes.size() >= sizeof(ClearCommand)) {
            ClearCommand clear{};
            std::memcpy(&clear, later.bytes.data(), sizeof(clear));
            sc.clear = true;
            sc.full_ds_of_d0 = !(clear.flags & 0xFu) && SurfaceDescriptorsEqual(ps.depth_stencil, surface->descriptor) &&
                               quest_rr::RrFullDsClear(clear.flags, clear.left, clear.top, clear.right, clear.bottom,
                                                       surface->logical_width, surface->logical_height, stencil);
          }
        }
      }
      if (sc.touch == quest_rr::Touch::kNone) {
        // (commands that touch nothing of d0 do not count against the walk's bound only when they are cheap to skip;
        // the bound is on scanned commands, kRrDeadWalk)
        if (++walked >= quest_rr::kRrDeadWalk) decided = true;
        continue;
      }
      const quest_rr::Scan step = quest_rr::RrDeadStep(sc, (s.neg & quest_rr::kRrNegDead) != 0);
      if (step == quest_rr::Scan::kContinue) continue;
      dead = step == quest_rr::Scan::kDead;
      decided = true;
    }
    if (!dead) return refuse(quest_rr::kRjDead);
  }
  // ---- one rotation per pair per frame ----
  for (const PlannedResolveSwap& planned : planned_resolve_swaps_)
    if (planned.surface == surface || planned.texture == &texture) return refuse(quest_rr::kRjTwice);
  // ---- the texture's attachment view (the view the surface will need after the rename) ----
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vulkan_device) return refuse(quest_rr::kRjView);
  {
    RrState::Held& h = s.held[surface];
    const quest_rr::HeldKey now{&texture, NativeVulkanHandleIdentity(texture.resource.image),
                                texture.descriptor_lifetime};
    if (!quest_rr::RrHeldValid(h.view != VK_NULL_HANDLE, h.key, now)) {
      if (h.view) {
        s.retired.emplace_back(h.view, submission_tracker_ ? submission_tracker_->GetCurrentSubmission() : 0);
        h.view = VK_NULL_HANDLE;
        ++s.c.held_ret;
      }
      VkImageViewCreateInfo vi{};
      vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
      vi.image = texture.resource.image;
      vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
      vi.format = texture.format;
      vi.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1};
      const auto& dfn = vulkan_device->functions();
      if (dfn.vkCreateImageView(vulkan_device->device(), &vi, nullptr, &h.view) != VK_SUCCESS) {
        h.view = VK_NULL_HANDLE;
        return refuse(quest_rr::kRjView);
      }
      h.key = now;
      ++s.c.held_new;
    }
  }
  if (!surface->swap_descriptor_lifetime) {
    if (next_native_image_lifetime_ == std::numeric_limits<uint64_t>::max()) return refuse(quest_rr::kRjLifetime);
    surface->swap_descriptor_lifetime = ++next_native_image_lifetime_;
  }
  if (paged) {
    // Draws after R0 bind what 13 will hold by then: d0's image through its DEPTH sampled view.
    prepared_texture_views_[&texture] = PreparedImageView{surface->sampled_view, surface->swap_descriptor_lifetime};
    prepared_surface_views_[surface] = PreparedImageView{texture.resource.view, texture.descriptor_lifetime};
    command.resolve_swap = uint32_t(planned_resolve_swaps_.size());
    PlannedResolveSwap plan{surface, &texture, &command, false};
    plan.depth_rename = true;
    plan.rr_view = surface->sampled_view;
    plan.rr_image = surface->resource.image;  // (the image rr_view views: O-RR reads it back)
    planned_resolve_swaps_.push_back(plan);
    ++s.c.acc;
    return true;
  }
  if (!native_stable_image_descriptor_table_->IsLive(surface->swap_descriptor_slot)) {
    const NativeDescriptorAllocation allocation = native_stable_image_descriptor_table_->Allocate();
    if (!allocation) return refuse(quest_rr::kRjLifetime);
    const std::array<VkImageView, 4> views = {surface->sampled_view, null_texture_2d_array_.view,
                                              null_texture_3d_.view, null_texture_cube_.view};
    if (!UpdateIndexedImageDescriptor(allocation.handle, views)) {
      native_stable_image_descriptor_table_->AbortUnsubmitted(allocation.handle);
      return refuse(quest_rr::kRjLifetime);
    }
    surface->swap_descriptor_slot = allocation.handle;
  }
  std::swap(texture.descriptor_slot, surface->swap_descriptor_slot);
  command.resolve_swap = uint32_t(planned_resolve_swaps_.size());
  PlannedResolveSwap plan{surface, &texture, &command, false, true};
  plan.depth_rename = true;
  plan.rr_view = surface->sampled_view;
  plan.rr_image = surface->resource.image;
  planned_resolve_swaps_.push_back(plan);
  ++s.c.acc;
  return true;
}

// ExecuteResolveSwap's depth part, AFTER std::swap(surface.resource, texture.resource): each object gets the views
// of the image it now holds (quest_rr::RrRotate). The swap moved the views with the resources, so the pre-swap
// surface attachment view is texture.resource.view now and the pre-swap texture view is surface.resource.view.
void Gta4NativeGraphicsSystem::RrRotateViews(PlannedResolveSwap& swap) {
  RrState& s = *rr_;
  NativeSurfaceImage& surface = *swap.surface;
  NativeTextureImage& texture = *swap.texture;
  RrState::Held& h = s.held[&surface];
  quest_rr::Views<VkImageView> v;
  v.surf_att = texture.resource.view;
  v.surf_smp = surface.sampled_view;
  v.tex_view = surface.resource.view;
  v.held = h.view;
  quest_rr::RrRotate(v);  // (its image members stay null here: the caller already exchanged the images)
  surface.resource.view = v.surf_att;
  surface.sampled_view = v.surf_smp;
  texture.resource.view = v.tex_view;
  h.view = v.held;
  // (the lifetimes are swapped AFTER this call - the key names the lifetime the texture receives)
  h.key = quest_rr::RrHeldKeyAfterRename(&texture, NativeVulkanHandleIdentity(texture.resource.image),
                                         texture.descriptor_lifetime, surface.swap_descriptor_lifetime);
  ++s.c.exec;
  // the CPU identity check: 13's draws after R0 were prepared with swap.rr_view, which must view 13's new image
  if (texture.resource.view != swap.rr_view || !surface.resource.view || !surface.sampled_view) ++s.c.view_bad;
}

// RecordResolve, before the colour swap path. >= 0: done (the caller records the resolve clears and logs);
// < 0: the rename was executed but the content lives elsewhere: the copy path writes the swapped-in image.
int Gta4NativeGraphicsSystem::RrRecord(VkCommandBuffer command_buffer, const NativeCommand& command,
                                       const ResolveCommand& resolve, NativeSurfaceImage* source,
                                       NativeTextureImage& destination, uint32_t submitted_frame) {
  RrState& s = *rr_;
  PlannedResolveSwap& plan = planned_resolve_swaps_[command.resolve_swap];
  if (plan.executed || plan.texture != &destination || !plan.surface) {
    ++s.c.late;
    return -1;  // (FinalizePlannedResolveSwaps undoes an unexecuted plan and trips)
  }
  NativeSurfaceImage& surface = *plan.surface;
  const NativePlacementOwner* owner = FindPlacementOwner(resolve.source, true);
  const bool ready = (owner ? owner->image == &surface : source == &surface) && surface.ever_written &&
                     surface.aspect_content.Has(VK_IMAGE_ASPECT_DEPTH_BIT);
  // (the copy would read d0 now: an open R3 debt on it is paid first, as RecordResolve's copy path does)
  if (g_nd_r3_debts.open && ready) [[unlikely]] NdR3DebtTouch(command_buffer, &surface, kNdR3PayObserver);
  MarkNativeSurfaceImageUsed(surface);
  const VkImageLayout surface_layout = surface.layout;
  const uint64_t source_serial = owner ? owner->serial : surface.materialized_serial;
  ExecuteResolveSwap(plan);
  if (!ready) {
    ++s.c.late;
    return -1;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  const VkImageAspectFlags ds = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
  // O-RR capture 1: d0's image (13 holds it now) at R0, before the rename barrier = the old kCopy's source
  if (s.orr.every && !s.orr.await2 && !s.orr.pending && !s.orr.rb_failed &&
      completed_command_buffer_submission_ >= s.orr.submission) [[unlikely]] {
    if (quest_rr::RrOrrDue(s.orr.counter, s.orr.every)) {
      if (plan.rr_image == destination.resource.image &&
          RrOrrCopy(command_buffer, destination.resource.image, destination.aspect, destination.format, surface_layout,
                    destination.width, destination.height, 0)) {
        s.orr.await2 = true;
        rr_orr_due_ = true;
        s.orr.neg = (s.neg & quest_rr::kRrNegClear13) != 0;
        s.orr.tex = &destination;
        s.orr.gen = command.resolve_destination->generation;
        s.orr.view = plan.rr_view;
        s.orr.image = plan.rr_image;
        s.orr.frame = submitted_frame;
      } else {
        ++s.orr.skip;
      }
    }
  }
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(surface_layout, ds);
  M58BarSite(quest_gbar::kSiteRrDepth);  // (its own census site, not the colour swap's)
  NdLaBarrier(dfn, command_buffer, destination.resource.image, destination.aspect, surface_layout,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, sync.stages, sync.access,
              VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  destination.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  if (s.neg & quest_rr::kRrNegClear13) [[unlikely]] {
    NdLaBarrier(dfn, command_buffer, destination.resource.image, destination.aspect,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    const VkClearDepthStencilValue half{0.5f, 0};
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    dfn.vkCmdClearDepthStencilImage(command_buffer, destination.resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                    &half, 1, &range);
    NdLaBarrier(dfn, command_buffer, destination.resource.image, destination.aspect,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  }
  // the copy's bookkeeping (mark_completed_resolve over the destination's aspects)
  destination.content.CommitResolve(submitted_frame, source_serial);
  PresentStaleNoteResolve(destination, destination.content_frame, command.resolve_destination->generation,
                          kPsWriteSwapFast);
  destination.aspect_content.CopyFrom(surface.aspect_content, destination.aspect, next_surface_write_serial_++);
  // d0 now holds 13's old image: a new writer serial for its depth / stencil, so neither the frame's repeated-clear
  // memo nor T4 can treat the post-R0 clear as a repeat
  surface.aspect_content.Write(surface.aspect & ds, next_surface_write_serial_++);
  ++s.c.fast;
  s.await = &surface;
  s.await_lifetime = surface.lifetime_id;
  s.await_d0 = NdShtSurfOf(surface.descriptor);
  return 0;
}

// FinalizePlannedResolveSwaps: a depth rename whose R0 never executed is undone (the texture keeps its image = what
// a dropped R0 leaves; stable slots back) instead of executed; bit 1 trips.
void Gta4NativeGraphicsSystem::RrFinalizeUnexecuted(PlannedResolveSwap& swap) {
  RrState& s = *rr_;
  if (swap.slots_swapped) std::swap(swap.texture->descriptor_slot, swap.surface->swap_descriptor_slot);
  if (swap.command) swap.command->resolve_swap = UINT32_MAX;
  swap.executed = true;  // (consumed: FinalizePlannedResolveSwaps clears the list)
  quest_rr::RrTripNote(s.trip, quest_rr::TripWhy::kUnexec, s.cvar);
  s.bits &= ~quest_rr::kRrRename;
  rr_bits_ = s.bits;
  NdLog(fmt::format("rr trip: an unexecuted rename (R0 dropped after planning) f={} unexec={}", s.c.frames,
                    s.trip.unexec));
}

// The record loop, every command that reaches the recorder after the drops (SH1 / S1 / skipped shadows / lazy),
// while a rename waits for its clear or a T4 tag is held. Off: one pointer test at the caller.
void Gta4NativeGraphicsSystem::RrObserve(const NativeCommand& command) {
  RrState& s = *rr_;
  const auto touch_of = [&](const NdShtSurf& d0, bool& full_clear) {
    full_clear = false;
    if (command.type == CommandType::kReleaseResource && command.bytes.size() >= sizeof(ReleaseResourceCommand)) {
      ReleaseResourceCommand release{};
      std::memcpy(&release, command.bytes.data(), sizeof(release));
      return release.resource && release.resource == d0.handle;
    }
    if (command.type == CommandType::kResolve && command.bytes.size() >= sizeof(ResolveCommand)) {
      ResolveCommand r{};
      std::memcpy(&r, command.bytes.data(), sizeof(r));
      return NdShtDepthAlias(r.source, d0);
    }
    if (!command.pipeline_state) return false;
    const auto& ps = *command.pipeline_state;
    bool colour = false;
    for (uint32_t slot = 0; slot < kRenderTargetCount; ++slot)
      if (ps.render_targets[slot].handle && NdShtDepthAlias(ps.render_targets[slot], d0)) colour = true;
    const bool ds = NdShtDepthAlias(ps.depth_stencil, d0);
    if (!ds && !colour) return false;
    if (command.type == CommandType::kClear && !colour && ps.depth_stencil.handle == d0.handle &&
        command.bytes.size() >= sizeof(ClearCommand)) {
      ClearCommand clear{};
      std::memcpy(&clear, command.bytes.data(), sizeof(clear));
      full_clear = !(clear.flags & 0xFu) && quest_rr::RrFullDsClear(clear.flags, clear.left, clear.top, clear.right,
                                                                    clear.bottom, d0.width, d0.height, true);
    }
    return true;
  };
  if (s.await) {
    bool full = false;
    if (nd_sht_ && nd_sht_->pc.pending && nd_sht_->pc_d0.handle == s.await_d0.handle) {
      ++s.c.dead_pc;  // SH1(c) dropped the clear and keeps it pending: d0 is never observed without it
      s.await = nullptr;
    } else if (touch_of(s.await_d0, full)) {
      if (full) {
        ++s.c.dead_ok;
      } else {
        quest_rr::RrTripNote(s.trip, quest_rr::TripWhy::kDeadBad, s.cvar);
        s.bits &= ~quest_rr::kRrRename;
        rr_bits_ = s.bits;
        NdLog(fmt::format("rr trip: d0 touched (type {}) between a rename and its full clear", uint32_t(command.type)));
      }
      s.await = nullptr;
    }
  }
  if (s.tag.valid) {
    bool full = false;
    // (a full D+S clear of d0 itself is decided right after this hook: held by T4 = tag kept, recorded = re-tagged)
    if (touch_of(s.tag_d0, full) && !full) {
      quest_rr::RrTagTouch(s.tag);
      ++s.c.t4_drop;
    }
  }
}

// The record loop's frame start (after NdShtFrameBegin): T4's frame gate; a frame SH1 does not observe drops the tag.
void Gta4NativeGraphicsSystem::RrRecordFrameBegin(bool diagnostic_frame) {
  RrState& s = *rr_;
  if (s.await && nd_sht_ && nd_sht_->pc.pending && nd_sht_->pc_d0.handle == s.await_d0.handle) {
    ++s.c.dead_pc;  // (SH1(c) holds the dropped post-R0 clear across the frame: its repair / dead rule decides)
    s.await = nullptr;
  }
  if (s.await) {  // (a rename from an earlier part / frame never met its clear: nothing guaranteed it)
    quest_rr::RrTripNote(s.trip, quest_rr::TripWhy::kDeadBad, s.cvar);
    s.bits &= ~quest_rr::kRrRename;
    rr_bits_ = s.bits;
    s.await = nullptr;
    NdLog("rr trip: a rename reached the next record pass without its clear");
  }
  if (s.orr.await2) {  // (O-RR: no reader of 13 after the post-R0 clear reached the recorder in that pass)
    s.orr.await2 = false;
    ++s.orr.lost;
  }
  rr_orr_due_ = false;
  quest_rr::T4Frame t;
  t.bit = (s.bits & quest_rr::kRrT4) != 0;
  t.a2 = (n3_bits_.load(std::memory_order_relaxed) & quest_n3::kN3A2) != 0;
  t.night_hold = thold_night_hold_;
  t.sht_frame = nd_sht_frame_ && nd_sht_ && nd_sht_->rem_d0.valid();
  t.skip_allowed = !diagnostic_frame && !fire_frame_ && REXCVAR_GET(gta4_native_skip_repeated_clears);
  // mechanisms with an unclaimed writer of d0's image / a dropper: S1 / S2-A, split / probes, shskip
  t.dropper = REXCVAR_GET(gta4_quest_shadow_held) != 0 || sh_held_on_ || m53s_ != nullptr || m53s_on_ ||
              REXCVAR_GET(gta4_quest_m53_rdump) != 0 || REXCVAR_GET(gta4_quest_m53_merge_probe) != 0 ||
              REXCVAR_GET(gta4_quest_m28_title_shskip) != 0;
  rr_t4_frame_ = quest_rr::RrT4FrameOn(t);
  rr_t4_neg_ = rr_t4_frame_ && (s.neg & (quest_rr::kRrNegPoisonHeld | quest_rr::kRrNegPoisonBump)) != 0;
  if (rr_t4_frame_) ++s.c.t4_frames;
  // the tag is only kept across frames SH1 observes (the touch hook runs there) and while bit 2 is on
  if (!t.bit || !t.sht_frame || diagnostic_frame) quest_rr::RrTagTouch(s.tag);
}

namespace {
template <typename Surface>
quest_rr::ClearFacts RrClearFactsOf(const Surface& d, const SurfaceDescriptor& desc, const ClearCommand& clear,
                                    uint64_t owner_serial) {
  quest_rr::ClearFacts f;
  f.surface = &d;
  f.lifetime = d.lifetime_id;
  f.image = NativeVulkanHandleIdentity(d.resource.image);
  f.depth_serial = d.aspect_content.depth.writer_serial;
  f.stencil_serial = d.aspect_content.stencil.writer_serial;
  f.materialized = d.materialized_serial;
  f.owner_serial = owner_serial;
  f.descriptor = quest_n3::N3HashBytes(&desc, sizeof(desc));
  f.depth_bits = clear.depth_bits;  // (all 64 bits)
  f.stencil = clear.stencil;
  f.full_ds = !(clear.flags & 0xFu) && (d.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) &&
              quest_rr::RrFullDsClear(clear.flags, clear.left, clear.top, clear.right, clear.bottom, d.logical_width,
                                      d.logical_height, true);
  return f;
}
}  // namespace

// d0 owns its placement key with current content (HasCurrentPlacementContent): the owner's serial, else 0.
uint64_t Gta4NativeGraphicsSystem::RrOwnerSerial(const NativeSurfaceImage& d, const SurfaceDescriptor& desc) const {
  const NativePlacementOwner* owner = FindPlacementOwner(desc, true);
  if (!owner || owner->image != &d || !HasCurrentPlacementContent(d, desc, true, rr_frame_)) return 0;
  return owner->serial;
}

// rr_neg 8 / 16: an UNCLAIMED depth 0.5 write into d0's image (outside any scope: the caller ended it).
void Gta4NativeGraphicsSystem::RrT4Poison(VkCommandBuffer command_buffer, NativeSurfaceImage& d) {
  RrState& s = *rr_;
  if (!d.resource.image || d.layout == VK_IMAGE_LAYOUT_UNDEFINED || !(d.aspect & VK_IMAGE_ASPECT_DEPTH_BIT)) return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  const VkImageLayout layout = d.layout;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(layout, d.aspect);
  NdLaBarrier(dfn, command_buffer, d.resource.image, d.aspect, layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              sync.stages | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_WRITE_BIT);
  const VkClearDepthStencilValue half{0.5f, 0};
  const VkImageSubresourceRange range{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
  dfn.vkCmdClearDepthStencilImage(command_buffer, d.resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &half, 1,
                                  &range);
  NdLaBarrier(dfn, command_buffer, d.resource.image, d.aspect, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, layout,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
              sync.access | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                  VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
  MarkNativeSurfaceImageUsed(d);
  ++s.c.t4_poison;
}

// The record loop, a kClear right after RrObserve, BEFORE target resolution / scope open / the depth-clear fold / any
// claim, on T4 frames only (rr_t4_frame_). true = not recorded at all (no scope, no claim, no GPU work): the clear is
// a full D+S clear of SH1's remembered d0 whose facts equal the tag. `pending_scope` = a deferred clear scope is still
// open after the caller's end (rr_neg 8 / 16 then write nothing).
bool Gta4NativeGraphicsSystem::RrT4Hold(VkCommandBuffer command_buffer, const NativeCommand& command,
                                        bool pending_scope) {
  RrState& s = *rr_;
  if (!command.pipeline_state || command.bytes.size() < sizeof(ClearCommand) || !nd_sht_ ||
      !nd_sht_->rem_d0.valid())
    return false;
  const NativePipelineState& ps = *command.pipeline_state;
  const SurfaceDescriptor& desc = ps.depth_stencil;
  if (!desc.handle || desc.handle != nd_sht_->rem_d0.handle || !NdShtSameMem(desc, nd_sht_->rem_d0)) return false;
  NativeSurfaceImage* d0 = GetOrCreateSurfaceImage(desc, true, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
  if (!d0) return false;
  ClearCommand clear{};
  std::memcpy(&clear, command.bytes.data(), sizeof(clear));
  const bool neg_ok = !pending_scope;
  // rr_neg 16: an unclaimed write + a depth serial bump before the decision of a tagged d0 (T4 must miss)
  if ((s.neg & quest_rr::kRrNegPoisonBump) && s.tag.valid && neg_ok) [[unlikely]] {
    RrT4Poison(command_buffer, *d0);
    d0->aspect_content.Write(VK_IMAGE_ASPECT_DEPTH_BIT, next_surface_write_serial_++);
  }
  quest_rr::T4Gates g;
  for (uint32_t slot = 0; slot < kRenderTargetCount; ++slot) g.colour_bound |= ps.render_targets[slot].handle != 0;
  g.r3_debt = g_nd_r3_debts.open != 0;
  g.sht_pending = nd_sht_->pc.pending;
  const quest_rr::ClearFacts now = RrClearFactsOf(*d0, desc, clear, RrOwnerSerial(*d0, desc));
  const quest_rr::T4Why why = quest_rr::RrT4Decide(s.tag, now, g, (s.neg & quest_rr::kRrNegT4) != 0);
  ++s.c.t4_why[size_t(why)];
  if (why != quest_rr::T4Why::kHold) return false;
  // rr_neg 8: an unclaimed write after the hold (T4 keeps holding: the A2 sample must DIFF)
  if ((s.neg & quest_rr::kRrNegPoisonHeld) && neg_ok) [[unlikely]] RrT4Poison(command_buffer, *d0);
  return true;
}

// After a recorded clear's claims: a full D+S clear of SH1's d0 tags d0 (bit 2 on, SH1 observing the frame).
void Gta4NativeGraphicsSystem::RrT4Tag(const ClearCommand& clear, const NativeSurfaceImage* depth,
                                       const SurfaceDescriptor& desc) {
  RrState& s = *rr_;
  if (!(s.bits & quest_rr::kRrT4) || !nd_sht_frame_ || !nd_sht_ || !depth) return;
  if (!nd_sht_->rem_d0.valid() || desc.handle != nd_sht_->rem_d0.handle || !NdShtSameMem(desc, nd_sht_->rem_d0)) return;
  const quest_rr::ClearFacts after = RrClearFactsOf(*depth, desc, clear, RrOwnerSerial(*depth, desc));
  quest_rr::RrTagSet(s.tag, after);
  if (s.tag.valid) {
    s.tag_d0 = NdShtSurfOf(desc);
    ++s.c.t4_tag;
  }
}

// ------------------------------------------------------------------------------------- O-RR --
// One whole-image readback of `image`'s DEPTH aspect (4 B/texel: D32F of D32S8, or D24 in 32 bits) into region 0 / 1
// of the O-RR buffer, outside any scope; the image returns to `layout`.
bool Gta4NativeGraphicsSystem::RrOrrCopy(VkCommandBuffer command_buffer, VkImage image, VkImageAspectFlags aspect,
                                         VkFormat format, VkImageLayout layout, uint32_t width, uint32_t height,
                                         uint32_t region) {
  RrState::Orr& o = rr_->orr;
  if (!image || layout == VK_IMAGE_LAYOUT_UNDEFINED || !(aspect & VK_IMAGE_ASPECT_DEPTH_BIT) || !width || !height)
    return false;
  uint32_t mask = 0xFFFFFFFFu;
  switch (format) {
    case VK_FORMAT_D32_SFLOAT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT: break;
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D24_UNORM_S8_UINT: mask = 0x00FFFFFFu; break;
    default: return false;
  }
  if (region == 0) {
    o.w = width, o.h = height, o.mask = mask;
  } else if (o.w != width || o.h != height || o.mask != mask) {
    return false;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDeviceSize part = NdLaAlign(VkDeviceSize(width) * height * 4, 256);
  if (!o.rb.buffer || o.rb.capacity < 2 * part) {
    if (region != 0) return false;
    // (capture 1 starts only after the last submission that wrote rb completed: nothing in flight)
    if (o.rb.buffer) DestroyNativeUploadBuffer(o.rb);
    o.rb = NativeUploadBuffer{};
    if (!CreateNativeUploadBuffer(NdLaAlign(2 * part, 1u << 20), o.rb, true)) {
      o.rb = NativeUploadBuffer{};
      o.rb_failed = true;
      NdLog("rr orr: readback buffer refused (O-RR off)");
      return false;
    }
    o.rb_coherent = (vulkan_device->memory_types().host_coherent & (1u << o.rb.memory_type)) != 0;
  }
  o.part = part;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(layout, aspect);
  NdLaBarrier(dfn, command_buffer, image, aspect, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              sync.stages | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy copy{};
  copy.bufferOffset = VkDeviceSize(region) * part;
  copy.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
  copy.imageExtent = {width, height, 1};
  dfn.vkCmdCopyImageToBuffer(command_buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, o.rb.buffer, 1, &copy);
  NdLaBarrier(dfn, command_buffer, image, aspect, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT,
              sync.stages | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
              sync.access | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT |
                  VK_ACCESS_TRANSFER_WRITE_BIT);
  o.submission = submission_tracker_ ? submission_tracker_->GetCurrentSubmission() : 0;
  return true;
}

// The record loop after RrObserve (rr_orr_due_): capture 2 runs before the first reader of 13 after the post-R0 clear
// was observed (a draw sampling 13's generation = SB), or before the next resolve (R1, when SB was recorded on a path
// this hook does not see).
bool Gta4NativeGraphicsSystem::RrOrrTrigger(const NativeCommand& command) const {
  const RrState& s = *rr_;
  if (!s.orr.await2 || s.await) return false;  // (the post-R0 clear first: its record must precede capture 2)
  if (command.type == CommandType::kResolve) return true;
  if (command.type != CommandType::kDrawPrimitive && command.type != CommandType::kDrawPrimitiveUp &&
      command.type != CommandType::kDrawIndexedPrimitive)
    return false;
  for (uint32_t t = 0; t < kTextureStageCount; ++t)
    if (command.textures[t] && command.textures[t]->generation == s.orr.gen) return true;
  return false;
}

// Capture 2, outside any scope (the caller ended it). `pending_scope`: a deferred clear scope is still open (the
// post-R0 clear may not have run yet): the sample is skipped.
void Gta4NativeGraphicsSystem::RrOrrCapture2(VkCommandBuffer command_buffer, bool pending_scope) {
  RrState::Orr& o = rr_->orr;
  o.await2 = false;
  rr_orr_due_ = false;
  if (pending_scope) {
    ++o.skip;
    return;
  }
  // the CPU identity: 13 is the same texture object, holds the image rr_view views, and its draws are prepared with
  // rr_view (paged mode; stable-slot mode: the image check only)
  const auto it = native_texture_images_.find(o.gen);
  const NativeTextureImage* t = it != native_texture_images_.end() ? it->second.get() : nullptr;
  bool vbad = !t || t != o.tex || t->resource.image != o.image;
  if (!vbad) {
    const auto pv = prepared_texture_views_.find(t);
    if (pv != prepared_texture_views_.end() && pv->second.view != o.view) vbad = true;
  }
  if (vbad) {
    ++o.vbad;
    NdLog(fmt::format("rr orr vbad f={} gen={:#x} tex={} image={}", o.frame, o.gen, t == o.tex ? "same" : "other",
                      t && t->resource.image == o.image ? "same" : "other"));
    return;
  }
  if (!RrOrrCopy(command_buffer, o.image, t->aspect, t->format, t->layout, t->width, t->height, 1)) {
    ++o.skip;
    return;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  VkMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0,
                           nullptr, 0, nullptr);
  o.pending = true;
}

// CompleteNativeFrameSlot: the compare once the capture's submission completed.
void Gta4NativeGraphicsSystem::RrOnSlotCompleted(uint64_t submission) {
  RrState& s = *rr_;
  RrState::Orr& o = s.orr;
  if (!o.pending || submission < o.submission || !o.rb.mapping) return;
  o.pending = false;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  if (!o.rb_coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = o.rb.memory;
    range.size = VK_WHOLE_SIZE;
    vulkan_device->functions().vkInvalidateMappedMemoryRanges(vulkan_device->device(), 1, &range);
  }
  const uint8_t* a = o.rb.mapping;
  const uint8_t* b = a + o.part;
  const quest_rr::OrrDiff d = quest_rr::RrOrrCompare(a, b, o.w, o.h, size_t(o.w) * 4, o.mask);
  const quest_rr::OrrVerdict v = quest_rr::RrOrrVerdict(o.neg, d.diff);
  ++o.n;
  switch (v) {
    case quest_rr::OrrVerdict::kExact: ++o.exact; break;
    case quest_rr::OrrVerdict::kDiff: ++o.diff; break;
    case quest_rr::OrrVerdict::kNegOk: ++o.neg_ok; break;
    case quest_rr::OrrVerdict::kBlind: ++o.blind; break;
  }
  NdLog(fmt::format("rr orr n={} f={} neg={} size={}x{} mask={:#x} px={} diff={} first={},{} got={:08X} want={:08X} "
                    "verdict={} cum: exact={} diff={} neg_ok={} blind={} lost={} vbad={} skip={}",
                    o.n, o.frame, o.neg ? 1 : 0, o.w, o.h, o.mask, d.px, d.diff, d.first_x, d.first_y, d.got, d.want,
                    quest_rr::kOrrVerdictNames[size_t(v)], o.exact, o.diff, o.neg_ok, o.blind, o.lost, o.vbad,
                    o.skip));
  if (v == quest_rr::OrrVerdict::kDiff) {
    quest_rr::RrTripNote(s.trip, quest_rr::TripWhy::kOracle, s.cvar);
    s.bits &= ~quest_rr::kRrRename;
    rr_bits_ = s.bits;
    NdLog("rr trip: O-RR DIFF (a renamed 13 is not what the copy would have produced) - bit 1 off until "
          "gta4_quest_rr changes");
  }
}

// DestroyNativeSurfaceImage (surfaces are destroyed after their last submission completed): its held view goes too.
void Gta4NativeGraphicsSystem::RrSurfaceDestroyed(const NativeSurfaceImage& image) {
  RrState& s = *rr_;
  if (s.await == &image) s.await = nullptr;
  const auto it = s.held.find(&image);
  if (it == s.held.end()) return;
  if (it->second.view) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
    if (vulkan_device) vulkan_device->functions().vkDestroyImageView(vulkan_device->device(), it->second.view, nullptr);
  }
  s.held.erase(it);
}

void Gta4NativeGraphicsSystem::RrRelease() {
  if (!rr_) return;
  RrState& s = *rr_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (vulkan_device) {
    const auto& dfn = vulkan_device->functions();
    for (auto& [surface, h] : s.held)
      if (h.view) dfn.vkDestroyImageView(vulkan_device->device(), h.view, nullptr);
    for (auto& r : s.retired) dfn.vkDestroyImageView(vulkan_device->device(), r.first, nullptr);
  }
  if (s.orr.rb.buffer) DestroyNativeUploadBuffer(s.orr.rb);
  rr_orr_due_ = false;
  s.held.clear();
  s.retired.clear();
  rr_.reset();
  rr_bits_ = 0;
  rr_t4_frame_ = false;
  rr_t4_neg_ = false;
}
