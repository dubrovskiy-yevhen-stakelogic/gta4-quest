// HIZ CENSUS (gta4_quest_hiz_census, default 0; measurement only):
// the recorder's part. On a sampled frame (quest_hiz::Sampled(submitted_frame, period)) at the Present, outside every
// scope (after NfgLoopEnd, before AppSW P2 / T7): the conservative level 0 of BOTH eyes' opaque depth (the game's X2
// copy 822, found exactly as AppSW P2 F2' / TAA find it: quest_census::Depth2Pick + Depth822Decide; the right eye
// through quest_stereo::NdTwinView) into a host-visible buffer, read at the slot's fence and published to the title
// (quest_xr::HizPublish, by tag). Included by graphics_system.cpp inside namespace rex::graphics::gta4_native (after
// nd_taa.inc). The picture is never changed: the pass reads 822 (barriers to a read layout and back, the tracker
// untouched) and writes only its own buffer.
//
// Off (period 0): HizLatch is one relaxed load per frame; the scope / resolve / Present hooks test hiz_on_ only; no
// Vulkan object exists. Fail closed: every refusal (no depth scope, 822 missing or failing its checks, no twin, size,
// window, slot busy, trip, init, stereo_async, no frame token) skips the whole frame with a counter
// (quest_hiz::Refusal, in the title's line); a readback is published only when its timestamps are available and the
// slot's frame-token generation at the fence is the recording's (a rolled-back recording: 'stale', never published).
// GPU-hang safety: own timestamp pair per slot; one pass > gta4_quest_hiz_trip_ms (12) or 3 in a row >
// gta4_quest_hiz_trip_slow_ms (6) -> off for the launch (quest_hiz::TripGuard); the shader's footprint loop is
// bounded (f <= 32, quest_hiz::L0Of). Follow-up: limits fit a 5-of->=16-frames diagnostic (the first 4 ms / 3 x 1.5 ms
// would likely have latched it off in the first burst); the cost is in the line (gpu_ms min/med/max).
//
// HIZ CULL (gta4_quest_hiz_cull, default 0): the same frame, the same 822, the same refusals, but every frame (or one
// eye per frame, both on every 8th: gta4_quest_hiz_cull_flags 1) and its own two-channel shader (hiz_l0x.comp: far =
// MIN, near = MAX of the footprint), buffer and trip (gta4_quest_hiz_cull_trip_us, default 2000: one pass above it or 3
// in a row above half of it -> off for the launch; the title then gets no pyramid and hides nothing). Published through
// quest_xr::HizCullPublish. The title runs the census or the cull, never both; the descriptor sets, layouts and the
// query pool are shared (one pass per frame).
//
// STEP 0 SPLIT CENSUS (quest/occ/occ_split_rec.inc; gta4_quest_occ_split bit 2, default 0): on a sample frame
// (HizLatch's occ_depth, OccSplitDepthWanted) while the census and the cull are both off, the same two-channel pass of
// both eyes ('occ' slot): its own trip (the census limits), the readback kept in occ_out for OccOnSlotCompleted (right
// after HizOnSlotCompleted) and NEVER published to the title.
//
// gta4_quest_occ_split_zsrc, default 0; quest/occ/ occ_zsrc_logic.h: on such a frame with zsrc 1 / 2 the census'
// reference becomes the image the depth handoff P8 READS (805, or G's depth view inside the R3 D2 rename) instead of
// 822, which P8 writes as a foveated depth-only scope (vrs_mode
// 1: 2x2 / 4x4 blocks lose 1 px poles and close 2 px gaps). HizZsrcFold folds it at P8 (RecordDepthSurfaceHandoff's
// attachment branch, after P8's own barrier to SHADER_READ_ONLY and before its draw / NdR3D3Defer) with the SAME body as
// the passes above (quest/hiz/hiz_fold.h RecordFold: its own COMPUTE barrier pair without a layout change, both eyes
// through NdTwinView) into its own buffer / sets / timestamps / trip ('zs'); HizRecord closes the frame at the Present
// (no P8, a second P8, a buffer-transport P8: the frame is refused, quest_occ::ZsrcFrameRefusal) and runs the 822 pass
// only for zsrc 2 (the census' second window). HizOnSlotCompleted reads the zs slot first (zs_out, never published).
// zsrc 0 (the default): HizLatch keeps hiz_zsrc_ 0 (after its early return: no load on a frame without the census);
// RecordDepthSurfaceHandoff tests hiz_occ_ once per P8; no object of this pass exists.

struct Gta4NativeGraphicsSystem::HizRecState {
  bool tried = false, ok = false;
  quest_hiz::TripGuard trip;  // latched for the launch
  const ui::vulkan::VulkanDevice* device = nullptr;
  VkShaderModule cs = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipeline pipe = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet sets[2][2] = {};  // [frame slot][eye]
  VkQueryPool qp = VK_NULL_HANDLE;  // (T0, T1) x 2 frame slots
  NativeUploadBuffer buf;           // [slot][eye] x kMaxL0^2 floats
  bool coherent = false;
  double tick_ns = 0.0;
  uint64_t mask = ~0ull;
  quest_hiz::SlotGen slot_gen[2];  // pending readback + the recording's frame-token generation
  quest_hiz::DepthFrame meta[2];  // the slot's frame (raw unused here)
  std::unique_ptr<quest_hiz::DepthFrame> out;
  // this frame
  uint32_t frame_w = 0, frame_h = 0;
  NativeSurfaceImage* depth = nullptr;  // the last eye-size depth scope's surface (d810)
  quest_census::Depth2Pick pick;
  // HIZ CULL: own pipeline / buffer / trip; what each slot recorded
  bool cull_ok = false;
  quest_hiz::TripGuard cull_trip;  // latched for the launch
  VkShaderModule cull_cs = VK_NULL_HANDLE;
  VkPipeline cull_pipe = VK_NULL_HANDLE;
  NativeUploadBuffer cull_buf;  // [slot][eye][far, near] x kMaxL0^2 floats (512 KB)
  bool cull_coherent = false;
  bool slot_cull[2] = {};
  uint32_t slot_eyes[2] = {}, slot_flags[2] = {};
  std::unique_ptr<quest_hiz_cull::CullDepth> cull_out;
  // The split census' own pass (never published)
  quest_hiz::TripGuard occ_trip;  // latched for the launch
  bool slot_occ[2] = {};
  std::unique_ptr<quest_hiz_cull::CullDepth> occ_out;  // the last read pass (tag = its submitted frame)
  bool occ_valid = false;
  uint32_t occ_last_refusal = 0;  // the last refusal of an occ frame (quest_hiz reason; 0 none)
  // gta4_quest_occ_split_zsrc: the P8-source pass (the l0x pipeline / layout of the cull; its own sets, buffer
  // [slot][eye][far, near], timestamps, trip, slot generations) and the frame's verdict per slot
  bool zs_tried = false, zs_ok = false;
  quest_hiz::TripGuard zs_trip;  // latched for the launch (the census limits)
  VkDescriptorPool zs_pool = VK_NULL_HANDLE;
  VkDescriptorSet zs_sets[2][2] = {};
  VkQueryPool zs_qp = VK_NULL_HANDLE;
  NativeUploadBuffer zs_buf;
  bool zs_coherent = false;
  quest_hiz::SlotGen zs_gen[2];
  quest_hiz::DepthFrame zs_meta[2];
  uint64_t zs_read[2] = {}, zs_owner[2] = {};  // the slot's image read / the content owner of its depth resolve
  quest_occ::VrsZone zs_vrs[2];                 // ... the rate map of the frame (the zone breakdown)
  struct ZsVerdict {
    uint32_t tag = 0, ref = quest_occ::kZrStale;  // HizZsrcClose: the frame's refusal (0: its fold is the reference)
  } zs_res[2];
  std::unique_ptr<quest_hiz_cull::CullDepth> zs_out;  // the last read fold (tag = its submitted frame)
  bool zs_valid = false;
  uint64_t zs_out_read = 0, zs_out_owner = 0;
  quest_occ::VrsZone zs_out_vrs;
  // this frame (HizLatch)
  quest_occ::ZsrcFrame zf;
  bool zs_recorded = false;
  const void* zs_res_dst = nullptr;  // the last successful depth resolve's destination texture
  uint64_t zs_res_owner = 0;         // ... and its content source's image
};

bool Gta4NativeGraphicsSystem::HizInit() {
  HizRecState& s = *hiz_rec_;
  s.tried = true;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vd = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vd) return false;
  s.device = vd;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  const auto refuse = [&](const char* why) {
    NdLog(fmt::format("hiz: census pass refused at init: {} (gta4_quest_hiz_census stays without depth)", why));
    return false;
  };
  {  // timestamps (GPU hang safety: no new GPU pass without its trip)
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
    if (dfn.vkCreateQueryPool(device, &info, nullptr, &s.qp) != VK_SUCCESS) {
      s.qp = VK_NULL_HANDLE;
      return refuse("query pool");
    }
  }
  if (!::quest_nd::kHizSpvValid) return refuse("no SPIR-V");
  s.cs = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kHizL0CsSpv, sizeof(::quest_nd::kHizL0CsSpv));
  if (!s.cs) return refuse("shader module");
  std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
  bindings[0].binding = 0;
  bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
  bindings[0].descriptorCount = 1;
  bindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  bindings[1].binding = 1;
  bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  bindings[1].descriptorCount = 1;
  bindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  VkDescriptorSetLayoutCreateInfo set_info{};
  set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  set_info.bindingCount = uint32_t(bindings.size());
  set_info.pBindings = bindings.data();
  if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &s.set_layout) != VK_SUCCESS) {
    s.set_layout = VK_NULL_HANDLE;
    return refuse("set layout");
  }
  VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 48};
  VkPipelineLayoutCreateInfo layout_info{};
  layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layout_info.setLayoutCount = 1;
  layout_info.pSetLayouts = &s.set_layout;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push;
  if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &s.layout) != VK_SUCCESS) {
    s.layout = VK_NULL_HANDLE;
    return refuse("pipeline layout");
  }
  VkComputePipelineCreateInfo pipeline_info{};
  pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
  pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline_info.stage.module = s.cs;
  pipeline_info.stage.pName = "main";
  pipeline_info.layout = s.layout;
  if (QuestNdCreateCompute(dfn.vkCreateComputePipelines, device, &pipeline_info, &s.pipe) != VK_SUCCESS) {
    s.pipe = VK_NULL_HANDLE;
    return refuse("compute pipeline");
  }
  const std::array<VkDescriptorPoolSize, 2> sizes{{{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4}}};
  VkDescriptorPoolCreateInfo pool_info{};
  pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool_info.maxSets = 4;
  pool_info.poolSizeCount = uint32_t(sizes.size());
  pool_info.pPoolSizes = sizes.data();
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &s.pool) != VK_SUCCESS) {
    s.pool = VK_NULL_HANDLE;
    return refuse("descriptor pool");
  }
  const std::array<VkDescriptorSetLayout, 4> layouts{s.set_layout, s.set_layout, s.set_layout, s.set_layout};
  VkDescriptorSetAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocate.descriptorPool = s.pool;
  allocate.descriptorSetCount = 4;
  allocate.pSetLayouts = layouts.data();
  if (dfn.vkAllocateDescriptorSets(device, &allocate, &s.sets[0][0]) != VK_SUCCESS) return refuse("descriptor sets");
  constexpr VkDeviceSize kBytes = VkDeviceSize(4) * quest_hiz::kMaxL0 * quest_hiz::kMaxL0 * sizeof(float);
  if (!CreateNativeUploadBuffer(kBytes, s.buf, true) || !s.buf.mapping) {
    s.buf = NativeUploadBuffer{};
    return refuse("readback buffer");
  }
  s.coherent = (vd->memory_types().host_coherent & (1u << s.buf.memory_type)) != 0;
  s.out = std::make_unique<quest_hiz::DepthFrame>();
  s.ok = true;
  {  // HIZ CULL: its pipeline and buffer (a failure here leaves the census working; the cull refuses 'init')
    const auto cull_refuse = [&](const char* why) {
      NdLog(fmt::format("hiz: cull pass refused at init: {} (gta4_quest_hiz_cull stays without depth)", why));
    };
    VkComputePipelineCreateInfo cull_info = pipeline_info;
    s.cull_cs = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kHizL0xCsSpv, sizeof(::quest_nd::kHizL0xCsSpv));
    cull_info.stage.module = s.cull_cs;
    if (!s.cull_cs) {
      cull_refuse("shader module");
    } else if (QuestNdCreateCompute(dfn.vkCreateComputePipelines, device, &cull_info, &s.cull_pipe) !=
               VK_SUCCESS) {
      s.cull_pipe = VK_NULL_HANDLE;
      cull_refuse("compute pipeline");
    } else if (!CreateNativeUploadBuffer(2 * kBytes, s.cull_buf, true) || !s.cull_buf.mapping) {
      s.cull_buf = NativeUploadBuffer{};
      cull_refuse("readback buffer");
    } else {
      s.cull_coherent = (vd->memory_types().host_coherent & (1u << s.cull_buf.memory_type)) != 0;
      s.cull_out = std::make_unique<quest_hiz_cull::CullDepth>();
      s.cull_ok = true;
    }
  }
  NdLog(fmt::format("hiz: census pass ready (conservative min-of-footprint level 0, both eyes, <= {}^2 per eye, "
                    "timestamps {:.2f} ns, coherent {}, trip: gta4_quest_hiz_trip_ms once / "
                    "gta4_quest_hiz_trip_slow_ms {} in a row, defaults {} / {} ms)",
                    quest_hiz::kMaxL0, s.tick_ns, s.coherent, quest_hiz::kTripRun, quest_hiz::kTripOnceMs,
                    quest_hiz::kTripSlowMs));
  return true;
}

// RecordNativeFrame start (next to AppswRecLatch): one relaxed load while the census is off.
void Gta4NativeGraphicsSystem::HizLatch(uint32_t width, uint32_t height, bool occ_depth) {
  hiz_on_ = false;
  hiz_occ_ = false;
  // (+ HIZ CULL; + occ_depth only when both are off, OccSplitDepthWanted)
  if (!quest_xr::HizPeriod() && !quest_xr::HizCullPass() && !occ_depth) [[likely]] return;
  hiz_occ_ = occ_depth && !quest_xr::HizPeriod() && !quest_xr::HizCullPass();
  if (!hiz_rec_) hiz_rec_ = std::make_shared<HizRecState>();
  HizRecState& s = *hiz_rec_;
  s.frame_w = width, s.frame_h = height;
  s.depth = nullptr;
  s.pick.Reset();
  hiz_on_ = true;
  // The split census' depth reference of this frame (0 = 822, today)
  hiz_zsrc_ = hiz_occ_ ? uint8_t(OccSplitZsrcWanted()) : uint8_t(0);
  s.zf = quest_occ::ZsrcFrame{};
  s.zs_recorded = false;
  s.zs_res_dst = nullptr;
  s.zs_res_owner = 0;
}

// Scope begin while hiz_on_ (as AppswRecNoteScope / TaaNoteScope): the last eye-size depth attachment of the frame.
void Gta4NativeGraphicsSystem::HizNoteScope(const NativeRenderingTarget& target) {
  NativeSurfaceImage* d = target.depth_surface;
  if (!d || !target.depth_stencil_attachment_active || target.is_reflection || target.uses_presenter ||
      d->is_reflection || d->samples != VK_SAMPLE_COUNT_1_BIT || !(d->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ||
      !d->sampled_view || !d->resource.image)
    return;
  HizRecState& s = *hiz_rec_;
  if (uint64_t(d->width) * d->height * 2 < uint64_t(s.frame_w) * s.frame_h) return;  // shadow maps, mirrors, phone
  s.depth = d;
  s.pick.ScopeMark();
}

// RecordResolve's every outcome while hiz_on_: the eye-size depth resolves are the X2 (d810 -> 822) candidates.
void Gta4NativeGraphicsSystem::HizNoteResolve(bool depth, bool ok, const void* source, const void* content_source,
                                              const NativeTextureImage* destination, uint64_t generation) {
  if (!hiz_rec_ || !destination) return;
  HizRecState& s = *hiz_rec_;
  s.pick.Note(depth, ok, source, content_source, generation, destination->width, destination->height, s.frame_w,
              s.frame_h);
  // The content owner of the last depth resolve (805 <- d810: the identity guard's second image)
  if (hiz_zsrc_ && depth && ok && content_source) [[unlikely]] {
    s.zs_res_dst = destination;
    s.zs_res_owner = uint64_t(static_cast<const NativeSurfaceImage*>(content_source)->resource.image);
  }
}

// The Present, outside every scope, while hiz_on_.
void Gta4NativeGraphicsSystem::HizRecord(VkCommandBuffer command_buffer, uint32_t submitted_frame) {
  HizRecState& s = *hiz_rec_;
  NativeSurfaceImage* d = s.depth;
  s.depth = nullptr;
  // HIZ CULL: every frame (both eyes, or one eye per frame and both on every 8th) instead of sampled bursts
  const uint32_t cull_pass = quest_xr::HizCullPass();
  const bool cull = cull_pass != 0;
  const uint32_t cull_flags = cull_pass & quest_hiz_cull::kPassFlags;
  const uint32_t eyes = cull ? quest_hiz_cull::PassEyes(submitted_frame, cull_flags) : 3u;
  // The split census' own two-channel pass (census and cull off: HizLatch)
  const bool occ = hiz_occ_ && !cull;
  hiz_occ_ = false;
  if (hiz_zsrc_) [[unlikely]] {  // The P8-source frame's verdict; zsrc 1 runs no 822 pass
    const uint32_t zsrc = std::exchange(hiz_zsrc_, uint8_t(0));
    HizZsrcClose(submitted_frame);
    if (zsrc == quest_occ::kZsrcP8 && occ) return;
  }
  if (!cull && !occ && !quest_hiz::Sampled(submitted_frame, quest_xr::HizPeriod())) return;
  const bool two = cull || occ;  // the two-channel pipeline / buffer
  const auto note = [&s](bool to_cull, bool to_occ, bool engaged, uint32_t why) {
    if (to_occ) {
      if (!engaged) s.occ_last_refusal = why ? why : 1u;
    } else if (to_cull) {
      quest_xr::HizCullRecNote(engaged, why);
    } else {
      quest_xr::HizRecNote(engaged, why);
    }
  };
  const auto refuse = [&](uint32_t why) { note(cull, occ, false, why); };
  if ((cull ? s.cull_trip : occ ? s.occ_trip : s.trip).tripped) return refuse(quest_hiz::kRTripped);
#if REX_PLATFORM_ANDROID
  {  // debug.gta4.stereo_async 1 (default off; stereo_tape's own test): the first barrier below holds only the eye
     // image, the right eye's queued replay is flushed at the first dispatch, after T0 -> a false time. Refused.
    char text[PROP_VALUE_MAX] = {};
    if (__system_property_get("debug.gta4.stereo_async", text) > 0 && text[0] == '1')
      return refuse(quest_hiz::kRAsync);
  }
#endif
  if (!s.tried) HizInit();
  if (!s.ok || (two && !s.cull_ok)) return refuse(quest_hiz::kRInit);
  const uint32_t slot = active_frame_slot_ & 1u;
  if (active_frame_slot_ >= frame_context_tokens_.size() || !frame_context_tokens_[active_frame_slot_])
    return refuse(quest_hiz::kRNoToken);
  const uint64_t gen = frame_context_tokens_[active_frame_slot_]->generation;
  switch (quest_hiz::OnSlotRecord(s.slot_gen[slot], gen)) {
    case quest_hiz::SlotRecord::kBusy:
      return refuse(quest_hiz::kRSlotBusy);
    case quest_hiz::SlotRecord::kStaleCleared:  // a rolled-back recording's leftover: never published
      note(s.slot_cull[slot], s.slot_occ[slot], false, quest_hiz::kRStale);
      break;
    case quest_hiz::SlotRecord::kFree:
      break;
  }
  if (!d || d->layout == VK_IMAGE_LAYOUT_UNDEFINED) return refuse(quest_hiz::kRNoScope);
  const uint32_t src_w = d->logical_width && d->logical_width <= d->width ? d->logical_width : d->width;
  const uint32_t src_h = d->logical_height && d->logical_height <= d->height ? d->logical_height : d->height;
  // 822 (as AppswRecRecord's F2' block): never d810's own image; both eyes must have their own image.
  quest_census::Depth822Check c;
  c.gen = s.pick.Pick(d);
  c.after_match = s.pick.after_match;
  c.src_w = src_w;
  c.src_h = src_h;
#if REX_PLATFORM_ANDROID
  c.d_twin = quest_stereo::NdTwinView(d->sampled_view) != VK_NULL_HANDLE;
#endif
  NativeTextureImage* tex = nullptr;
  VkImageView twin = VK_NULL_HANDLE;
  if (c.gen) {
    auto it = native_texture_images_.find(c.gen);
    if (it != native_texture_images_.end() && it->second && it->second->resource.image && it->second->resource.view &&
        it->second->resource.image != d->resource.image)
      tex = it->second.get();
  }
  if (tex) {
    c.found = true;
    c.view_depth = tex->view_range.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT;
    c.view_2d = tex->view_type == VK_IMAGE_VIEW_TYPE_2D;
    c.single_sample = tex->samples == VK_SAMPLE_COUNT_1_BIT;
    c.layout_defined = tex->layout != VK_IMAGE_LAYOUT_UNDEFINED;
    c.b_w = tex->logical_width && tex->logical_width <= tex->width ? tex->logical_width : tex->width;
    c.b_h = tex->logical_height && tex->logical_height <= tex->height ? tex->logical_height : tex->height;
#if REX_PLATFORM_ANDROID
    twin = quest_stereo::NdTwinView(tex->resource.view);
#endif
    c.b_twin = twin != VK_NULL_HANDLE;
  }
  const uint32_t why = quest_census::Depth822Decide(c);
  if (why == quest_census::k822NoMatch || why == quest_census::k822AfterScope || why == quest_census::k822Gone)
    return refuse(quest_hiz::kRNo822);
  if (why != quest_census::k822Ok) return refuse(quest_hiz::kR822Check);
  if (!c.d_twin || !twin) return refuse(quest_hiz::kRNoTwin);  // (mono: the right eye would be the left again)
  quest_hiz::DepthFrame& m = s.meta[slot];
  m.tag = submitted_frame;
  m.sw = src_w, m.sh = src_h;
  if (!quest_hiz::L0Of(src_w, src_h, &m.l0)) return refuse(quest_hiz::kRSize);
  // The eye windows of the FRAME (stereo_tape: bit 1 windows on, bit 2 whole eyes; the fractions from
  // NdEyeClipInfo, rounded as EyeWindowRect for 822's size) - never quest_stereo::NfgEyeWindow, which reports the
  // last begun scope (quest/nfg/n2.h). A windowed frame without fractions, or a rect outside the image, refuses
  // the frame.
  const uint32_t wbits = quest_stereo::NdEyeWindowFrame(command_buffer, nullptr);
  const bool whole = !(wbits & 1u) || (wbits & 2u);
  float clip_offset[4] = {}, frac[2][4] = {};
  bool fractions = false;
#if REX_PLATFORM_ANDROID
  if (!whole) fractions = quest_stereo::NdEyeClipInfo(clip_offset, frac[0], frac[1]);
#endif
  (void)clip_offset;
  bool windowed = false;
  if (!quest_hiz::FrameWindows(whole, fractions ? frac[0] : nullptr, fractions ? frac[1] : nullptr, src_w, src_h,
                               m.win, &windowed))
    return refuse(quest_hiz::kRWindow);
  m.flags = windowed ? quest_hiz::kDepthWindowed : 0u;
  for (int eye = 0; eye < 2; ++eye)
    if (!quest_hiz::WindowOk(m.win[eye], src_w, src_h)) return refuse(quest_hiz::kRWindow);
  // (the fold body: quest/hiz/hiz_fold.h RecordFold, shared with the P8-source pass and its host sync test - the
  // same calls in the same order as before the extraction)
  quest_hiz_fold::FoldArgs fa;
  fa.device = s.device->device();
  fa.image = tex->resource.image;
  fa.range = ui::vulkan::util::InitializeSubresourceRange(tex->aspect);
  fa.from = tex->layout;
  fa.read = AppswRecReadLayout(fa.from, (tex->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0);
  // 822 from its tracked layout to the read layout (kept when already readable; all mips / layers) and back right after
  // (the tracker is not touched). The eye image barrier is mirrored onto its twin by the stereo layer (as P2's).
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(fa.from, tex->aspect);
  fa.sync_stages = sync.stages, fa.sync_access = sync.access;
  fa.views[0] = tex->resource.view, fa.views[1] = twin;
  fa.sets[0] = s.sets[slot][0], fa.sets[1] = s.sets[slot][1];
  fa.buffer = two ? s.cull_buf.buffer : s.buf.buffer;
  fa.pipe = two ? s.cull_pipe : s.pipe;
  fa.layout = s.layout;
  fa.qp = s.qp, fa.q0 = slot * 2;
  fa.eyes = eyes;
  const uint32_t skeleton = cull && (cull_flags & quest_hiz_cull::kFlagSkeleton) ? 1u : 0u;
  for (uint32_t eye = 0; eye < 2; ++eye) {
    const quest_hiz::Rect& w = m.win[eye];
    constexpr uint32_t kPlane = quest_hiz::kMaxL0 * quest_hiz::kMaxL0;
    // census: one plane per [slot][eye]; cull: the far and the near plane per [slot][eye]
    const uint32_t first = two ? (slot * 2 + eye) * 2 * kPlane : (slot * 2 + eye) * kPlane;
    const int32_t push[12] = {int32_t(src_w), int32_t(src_h), int32_t(m.l0.f), int32_t(first),
                              int32_t(m.l0.w), int32_t(m.l0.h), int32_t(skeleton),
                              two ? int32_t(first + kPlane) : 0, w.x0, w.y0, w.x1, w.y1};
    std::memcpy(fa.push[eye], push, sizeof(push));
    fa.groups[eye][0] = (m.l0.w + 7) / 8, fa.groups[eye][1] = (m.l0.h + 7) / 8;
  }
  quest_hiz_fold::RecordFold(s.device->functions(), command_buffer, fa);
  s.slot_gen[slot] = quest_hiz::SlotGen{true, gen};
  s.slot_cull[slot] = cull, s.slot_eyes[slot] = eyes;
  s.slot_occ[slot] = occ;
  s.slot_flags[slot] = (m.flags & quest_hiz::kDepthWindowed) | (skeleton ? quest_hiz_cull::kDepthSkeleton : 0u);
  note(cull, occ, true, 0);
}

// CompleteNativeFrameSlot (the slot's fence signalled): GPU time, trip, the readback -> quest_xr.
void Gta4NativeGraphicsSystem::HizOnSlotCompleted(uint32_t slot) {
  if (!hiz_rec_ || slot >= 2) [[likely]] return;
  HizRecState& s = *hiz_rec_;
  if (!s.device) return;
  if (s.zs_ok) [[unlikely]] HizZsrcOnSlotCompleted(slot);  // The P8-source fold first
  // (the token of the completed submission is still set here: CompleteNativeFrameSlot resets it after this call)
  const auto& token = frame_context_tokens_[slot];
  const quest_hiz::SlotVerdict verdict =
      quest_hiz::OnSlotFence(s.slot_gen[slot], token.has_value(), token ? token->generation : 0);
  if (verdict == quest_hiz::SlotVerdict::kNone) return;
  const bool cull = s.slot_cull[slot];  // HIZ CULL: the slot's pass
  const bool occ = s.slot_occ[slot];    // The split census' pass (never published)
  s.slot_occ[slot] = false;
  const auto note = [cull, occ, &s](uint32_t why) {
    if (occ) s.occ_last_refusal = why ? why : 1u;
    else if (cull) quest_xr::HizCullRecNote(false, why);
    else quest_xr::HizRecNote(false, why);
  };
  if (verdict == quest_hiz::SlotVerdict::kStale) return note(quest_hiz::kRStale);
  const auto& dfn = s.device->functions();
  uint64_t ts[2] = {};
  if (dfn.vkGetQueryPoolResults(s.device->device(), s.qp, slot * 2, 2, sizeof(ts), ts, sizeof(uint64_t),
                                VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
    return note(quest_hiz::kRNoTs);  // (no time, no trip sample, nothing published)
  const uint64_t ns = uint64_t(double((ts[1] - ts[0]) & s.mask) * s.tick_ns);
  if (occ) {  // Own trip (the census limits), both channels kept for OccOnSlotCompleted
    uint32_t once_ms = 0, slow_ms = 0;
    quest_xr::HizTripCvars(&once_ms, &slow_ms);
    const quest_hiz::TripLimits limits = quest_hiz::TripOf(once_ms, slow_ms);
    if (s.occ_trip.Step(ns, limits)) {
      NdLog(fmt::format("occ-split: depth pass TRIPPED: {:.2f} ms ({} slow in a row; limits {:.1f} ms once / {:.1f} ms "
                        "x {}); the depth classes are off for this launch",
                        double(ns) * 1e-6, s.occ_trip.slow, double(limits.once_ns) * 1e-6,
                        double(limits.slow_ns) * 1e-6, limits.run));
    }
    if (!s.cull_coherent) {
      VkMappedMemoryRange range{};
      range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
      range.memory = s.cull_buf.memory;
      range.size = VK_WHOLE_SIZE;
      dfn.vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
    }
    if (!s.occ_out) s.occ_out = std::make_unique<quest_hiz_cull::CullDepth>();
    quest_hiz_cull::CullDepth& out = *s.occ_out;
    const quest_hiz::DepthFrame& m = s.meta[slot];
    out.tag = m.tag, out.eyes = 3u, out.flags = s.slot_flags[slot], out.sw = m.sw, out.sh = m.sh;
    out.l0 = m.l0, out.win[0] = m.win[0], out.win[1] = m.win[1];
    out.gpu_ns = uint32_t(std::min<uint64_t>(ns, UINT32_MAX));
    constexpr size_t kPlane = size_t(quest_hiz::kMaxL0) * quest_hiz::kMaxL0;
    const size_t n = size_t(m.l0.w) * m.l0.h;
    for (uint32_t eye = 0; eye < 2; ++eye) {
      const size_t first = (size_t(slot) * 2 + eye) * 2 * kPlane * sizeof(float);
      std::memcpy(out.far[eye], s.cull_buf.mapping + first, n * sizeof(float));
      std::memcpy(out.near[eye], s.cull_buf.mapping + first + kPlane * sizeof(float), n * sizeof(float));
    }
    s.occ_valid = !s.occ_trip.tripped;
    return;
  }
  if (cull) {  // HIZ CULL: own trip (latched for the launch), both channels of the eyes it rendered
    quest_xr::HizCullRecGpu(ns);
    const quest_hiz::TripLimits limits = quest_hiz_cull::CullTripOf(quest_xr::HizCullTripUs());
    if (s.cull_trip.Step(ns, limits)) {
      quest_xr::HizCullRecTripped();
      NdLog(fmt::format("hiz: cull pass TRIPPED: {:.3f} ms ({} slow in a row; limits {:.3f} ms once / {:.3f} ms x {}); "
                        "off for this launch (nothing is hidden without new pyramids)",
                        double(ns) * 1e-6, s.cull_trip.slow, double(limits.once_ns) * 1e-6,
                        double(limits.slow_ns) * 1e-6, limits.run));
    }
    if (!s.cull_coherent) {
      VkMappedMemoryRange range{};
      range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
      range.memory = s.cull_buf.memory;
      range.size = VK_WHOLE_SIZE;
      dfn.vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
    }
    quest_hiz_cull::CullDepth& out = *s.cull_out;
    const quest_hiz::DepthFrame& m = s.meta[slot];
    out.tag = m.tag, out.eyes = s.slot_eyes[slot], out.flags = s.slot_flags[slot], out.sw = m.sw, out.sh = m.sh;
    out.l0 = m.l0, out.win[0] = m.win[0], out.win[1] = m.win[1];
    out.gpu_ns = uint32_t(std::min<uint64_t>(ns, UINT32_MAX));
    constexpr size_t kPlane = size_t(quest_hiz::kMaxL0) * quest_hiz::kMaxL0;
    const size_t n = size_t(m.l0.w) * m.l0.h;
    for (uint32_t eye = 0; eye < 2; ++eye) {
      if (!(out.eyes & (1u << eye))) continue;
      const size_t first = (size_t(slot) * 2 + eye) * 2 * kPlane * sizeof(float);
      std::memcpy(out.far[eye], s.cull_buf.mapping + first, n * sizeof(float));
      std::memcpy(out.near[eye], s.cull_buf.mapping + first + kPlane * sizeof(float), n * sizeof(float));
    }
    quest_xr::HizCullPublish(out);
    return;
  }
  quest_xr::HizRecGpu(ns);
  uint32_t once_ms = 0, slow_ms = 0;
  quest_xr::HizTripCvars(&once_ms, &slow_ms);
  const quest_hiz::TripLimits limits = quest_hiz::TripOf(once_ms, slow_ms);
  if (s.trip.Step(ns, limits)) {
    quest_xr::HizRecTripped();
    NdLog(fmt::format("hiz: census pass TRIPPED: {:.2f} ms ({} slow in a row; limits {:.1f} ms once / {:.1f} ms x {}); "
                      "off for this launch",
                      double(ns) * 1e-6, s.trip.slow, double(limits.once_ns) * 1e-6, double(limits.slow_ns) * 1e-6,
                      limits.run));
  }
  if (!s.coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = s.buf.memory;
    range.size = VK_WHOLE_SIZE;
    dfn.vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
  }
  quest_hiz::DepthFrame& out = *s.out;
  const quest_hiz::DepthFrame& m = s.meta[slot];
  out.tag = m.tag, out.sw = m.sw, out.sh = m.sh, out.l0 = m.l0, out.flags = m.flags;
  out.win[0] = m.win[0], out.win[1] = m.win[1];
  out.gpu_ns = uint32_t(std::min<uint64_t>(ns, UINT32_MAX));
  const size_t n = size_t(m.l0.w) * m.l0.h;
  for (uint32_t eye = 0; eye < 2; ++eye)
    std::memcpy(out.raw[eye],
                s.buf.mapping + size_t(slot * 2 + eye) * quest_hiz::kMaxL0 * quest_hiz::kMaxL0 * sizeof(float),
                n * sizeof(float));
  quest_xr::HizPublish(out);
}

// ---- the P8-source pass (gta4_quest_occ_split_zsrc; quest/occ/occ_zsrc_logic.h) ----------------
// Its own sets / buffer / timestamps (the l0x pipeline and layout of the cull, HizInit). False: refused 'init'.
bool Gta4NativeGraphicsSystem::HizZsrcInit() {
  HizRecState& s = *hiz_rec_;
  s.zs_tried = true;
  if (!s.ok || !s.cull_ok || !s.device) return false;
  const auto& dfn = s.device->functions();
  const VkDevice device = s.device->device();
  const auto refuse = [&](const char* why) {
    NdLog(fmt::format("occ-split: P8-source pass refused at init: {} (gta4_quest_occ_split_zsrc frames refuse 'init')",
                      why));
    return false;
  };
  VkQueryPoolCreateInfo qinfo{};
  qinfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  qinfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
  qinfo.queryCount = 4;
  if (dfn.vkCreateQueryPool(device, &qinfo, nullptr, &s.zs_qp) != VK_SUCCESS) {
    s.zs_qp = VK_NULL_HANDLE;
    return refuse("query pool");
  }
  const std::array<VkDescriptorPoolSize, 2> sizes{{{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4}}};
  VkDescriptorPoolCreateInfo pool_info{};
  pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool_info.maxSets = 4;
  pool_info.poolSizeCount = uint32_t(sizes.size());
  pool_info.pPoolSizes = sizes.data();
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &s.zs_pool) != VK_SUCCESS) {
    s.zs_pool = VK_NULL_HANDLE;
    return refuse("descriptor pool");
  }
  const std::array<VkDescriptorSetLayout, 4> layouts{s.set_layout, s.set_layout, s.set_layout, s.set_layout};
  VkDescriptorSetAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocate.descriptorPool = s.zs_pool;
  allocate.descriptorSetCount = 4;
  allocate.pSetLayouts = layouts.data();
  if (dfn.vkAllocateDescriptorSets(device, &allocate, &s.zs_sets[0][0]) != VK_SUCCESS)
    return refuse("descriptor sets");
  constexpr VkDeviceSize kBytes = VkDeviceSize(4) * quest_hiz::kMaxL0 * quest_hiz::kMaxL0 * sizeof(float);
  if (!CreateNativeUploadBuffer(2 * kBytes, s.zs_buf, true) || !s.zs_buf.mapping) {
    s.zs_buf = NativeUploadBuffer{};
    return refuse("readback buffer");
  }
  s.zs_coherent = (s.device->memory_types().host_coherent & (1u << s.zs_buf.memory_type)) != 0;
  s.zs_out = std::make_unique<quest_hiz_cull::CullDepth>();
  s.zs_ok = true;
  NdLog(fmt::format("occ-split: P8-source pass ready (the view P8 samples, both eyes, two channels, <= {}^2 per eye, "
                    "coherent {})",
                    quest_hiz::kMaxL0, s.zs_coherent));
  return true;
}

// RecordDepthSurfaceHandoff, attachment branch, on a split-depth frame (hiz_occ_): one P8 (after its barrier to
// SHADER_READ_ONLY, before its draw / NdR3D3Defer). `view` is the view P8's descriptor names (805's, or G's inside D2
// with g = G's surface). Only the first P8 of the frame is folded; HizZsrcClose refuses a frame with another.
void Gta4NativeGraphicsSystem::HizZsrcP8(VkCommandBuffer command_buffer, NativeTextureImage* texture,
                                         NativeSurfaceImage* g, VkImageView view, uint32_t submitted_frame) {
  HizRecState& s = *hiz_rec_;
  if (!hiz_zsrc_) return;
  if (!texture) {  // (the buffer transport: no sampled view)
    ++s.zf.p8;
    s.zf.buffer = true;
    return;
  }
  if (++s.zf.p8 > 1) return;
  const uint32_t ref = HizZsrcFold(command_buffer, *texture, g, view, submitted_frame);
  if (ref) s.zf.fold_ref = ref;
  else s.zf.folded = true;
}

uint32_t Gta4NativeGraphicsSystem::HizZsrcFold(VkCommandBuffer command_buffer, NativeTextureImage& tex,
                                               NativeSurfaceImage* g, VkImageView view, uint32_t submitted_frame) {
  HizRecState& s = *hiz_rec_;
  if (s.zs_trip.tripped) return quest_occ::kZrTripped;
#if REX_PLATFORM_ANDROID
  {  // (as HizRecord: the right eye's queued replay could land inside the timestamp pair)
    char text[PROP_VALUE_MAX] = {};
    if (__system_property_get("debug.gta4.stereo_async", text) > 0 && text[0] == '1') return quest_occ::kZrAsync;
  }
#endif
  if (!s.tried) HizInit();
  if (s.ok && s.cull_ok && !s.zs_tried) HizZsrcInit();
  if (!s.zs_ok) return quest_occ::kZrInit;
  const uint32_t slot = active_frame_slot_ & 1u;
  if (active_frame_slot_ >= frame_context_tokens_.size() || !frame_context_tokens_[active_frame_slot_])
    return quest_occ::kZrNoToken;
  const uint64_t gen = frame_context_tokens_[active_frame_slot_]->generation;
  // the image behind the view P8 samples: G inside D2 (NdR3D2SampledView named G's depth view), else 805 itself
  VkImage image = VK_NULL_HANDLE;
  VkImageAspectFlags aspect = 0;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  uint32_t src_w = 0, src_h = 0;
  bool shape = false;
  if (view == tex.resource.view) {
    image = tex.resource.image, aspect = tex.aspect, layout = tex.layout;
    src_w = tex.logical_width && tex.logical_width <= tex.width ? tex.logical_width : tex.width;
    src_h = tex.logical_height && tex.logical_height <= tex.height ? tex.logical_height : tex.height;
    shape = tex.view_range.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT && tex.view_type == VK_IMAGE_VIEW_TYPE_2D &&
            tex.samples == VK_SAMPLE_COUNT_1_BIT;
  } else if (g) {
    image = g->resource.image, aspect = g->aspect, layout = g->layout;
    src_w = g->logical_width && g->logical_width <= g->width ? g->logical_width : g->width;
    src_h = g->logical_height && g->logical_height <= g->height ? g->logical_height : g->height;
    shape = g->samples == VK_SAMPLE_COUNT_1_BIT;  // (gviews.depth: nd_r3_chain.inc's depth-aspect 2D view of G)
  }
  if (!view || !image || !shape || !(aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ||
      layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
    return quest_occ::kZrView;
  VkImageView twin = VK_NULL_HANDLE;
#if REX_PLATFORM_ANDROID
  twin = quest_stereo::NdTwinView(view);
#endif
  if (!twin) return quest_occ::kZrNoTwin;  // (mono: the right eye would be the left again)
  quest_hiz::DepthFrame& m = s.zs_meta[slot];
  if (!quest_hiz::L0Of(src_w, src_h, &m.l0)) return quest_occ::kZrSize;
  // the frame's eye windows at the image's size (as HizRecord)
  const uint32_t wbits = quest_stereo::NdEyeWindowFrame(command_buffer, nullptr);
  const bool whole = !(wbits & 1u) || (wbits & 2u);
  float clip_offset[4] = {}, frac[2][4] = {};
  bool fractions = false;
#if REX_PLATFORM_ANDROID
  if (!whole) fractions = quest_stereo::NdEyeClipInfo(clip_offset, frac[0], frac[1]);
#endif
  (void)clip_offset;
  bool windowed = false;
  quest_hiz::Rect win[2];
  if (!quest_hiz::FrameWindows(whole, fractions ? frac[0] : nullptr, fractions ? frac[1] : nullptr, src_w, src_h, win,
                               &windowed))
    return quest_occ::kZrSize;
  for (int eye = 0; eye < 2; ++eye)
    if (!quest_hiz::WindowOk(win[eye], src_w, src_h)) return quest_occ::kZrSize;
  switch (quest_hiz::OnSlotRecord(s.zs_gen[slot], gen)) {
    case quest_hiz::SlotRecord::kBusy:
      return quest_occ::kZrBusy;
    case quest_hiz::SlotRecord::kStaleCleared:  // (a rolled-back recording's leftover: never read)
    case quest_hiz::SlotRecord::kFree:
      break;
  }
  m.tag = submitted_frame;
  m.sw = src_w, m.sh = src_h;
  m.win[0] = win[0], m.win[1] = win[1];
  m.flags = windowed ? quest_hiz::kDepthWindowed : 0u;
  quest_hiz_fold::FoldArgs fa;
  fa.device = s.device->device();
  fa.image = image;
  fa.range = ui::vulkan::util::InitializeSubresourceRange(aspect);
  fa.from = fa.read = layout;  // (P8's own barrier put it there: no layout change, a COMPUTE dependency only)
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(layout, aspect);
  fa.sync_stages = sync.stages, fa.sync_access = sync.access;
  quest_occ::FoldViews(view, twin, fa.views);
  fa.sets[0] = s.zs_sets[slot][0], fa.sets[1] = s.zs_sets[slot][1];
  fa.buffer = s.zs_buf.buffer;
  fa.pipe = s.cull_pipe;
  fa.layout = s.layout;
  fa.qp = s.zs_qp, fa.q0 = slot * 2;
  fa.eyes = 3u;
  for (uint32_t eye = 0; eye < 2; ++eye) {
    const quest_hiz::Rect& w = m.win[eye];
    quest_occ::ZsrcPush(slot, eye, quest_hiz::kMaxL0 * quest_hiz::kMaxL0, src_w, src_h, m.l0.f, m.l0.w, m.l0.h, w.x0,
                        w.y0, w.x1, w.y1, fa.push[eye]);  // ([slot][eye][far, near]: the cull buffer's layout)
    fa.groups[eye][0] = (m.l0.w + 7) / 8, fa.groups[eye][1] = (m.l0.h + 7) / 8;
  }
  quest_hiz_fold::RecordFold(s.device->functions(), command_buffer, fa);
  s.zs_gen[slot] = quest_hiz::SlotGen{true, gen};
  s.zs_recorded = true;
  s.zs_read[slot] = uint64_t(image);
  // the identity guard's second image: d810 when P8 reads 805 and the frame's last depth resolve wrote 805
  s.zs_owner[slot] = view == tex.resource.view && s.zs_res_dst == &tex ? s.zs_res_owner : 0;
  int level = 0;
  uint32_t texel = 0, eye_w = 0, eye_h = 0;
  float periph = 0.0f;
  const bool fov = quest_stereo::NdVrsInfo(&level, &texel, &periph, &eye_w, &eye_h);
  s.zs_vrs[slot] = quest_occ::VrsZoneOf(fov, level, texel, periph, eye_w, eye_h, src_w, src_h);
  return quest_occ::kZrNone;
}

// HizRecord (the Present) of a zsrc frame: its verdict for the slot (OccSplitFence reads it by tag).
void Gta4NativeGraphicsSystem::HizZsrcClose(uint32_t submitted_frame) {
  HizRecState& s = *hiz_rec_;
  const uint32_t slot = active_frame_slot_ & 1u;
  s.zs_res[slot].tag = submitted_frame;
  s.zs_res[slot].ref = quest_occ::ZsrcFrameRefusal(s.zf);
}

// HizOnSlotCompleted: the P8-source fold of this slot (GPU time, trip, readback into zs_out unless the frame was
// refused at its Present).
void Gta4NativeGraphicsSystem::HizZsrcOnSlotCompleted(uint32_t slot) {
  HizRecState& s = *hiz_rec_;
  const auto& token = frame_context_tokens_[slot];
  const quest_hiz::SlotVerdict verdict =
      quest_hiz::OnSlotFence(s.zs_gen[slot], token.has_value(), token ? token->generation : 0);
  if (verdict == quest_hiz::SlotVerdict::kNone) return;
  const quest_hiz::DepthFrame& m = s.zs_meta[slot];
  HizRecState::ZsVerdict& res = s.zs_res[slot];
  if (verdict == quest_hiz::SlotVerdict::kStale) {
    if (res.tag == m.tag) res.ref = quest_occ::kZrStale;
    return;
  }
  const auto& dfn = s.device->functions();
  uint64_t ts[2] = {};
  if (dfn.vkGetQueryPoolResults(s.device->device(), s.zs_qp, slot * 2, 2, sizeof(ts), ts, sizeof(uint64_t),
                                VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
    if (res.tag == m.tag) res.ref = quest_occ::kZrStale;
    return;
  }
  const uint64_t ns = uint64_t(double((ts[1] - ts[0]) & s.mask) * s.tick_ns);
  uint32_t once_ms = 0, slow_ms = 0;
  quest_xr::HizTripCvars(&once_ms, &slow_ms);
  const quest_hiz::TripLimits limits = quest_hiz::TripOf(once_ms, slow_ms);
  if (s.zs_trip.Step(ns, limits)) {
    NdLog(fmt::format("occ-split: P8-source pass TRIPPED: {:.2f} ms ({} slow in a row; limits {:.1f} ms once / {:.1f} "
                      "ms x {}); gta4_quest_occ_split_zsrc frames are refused for this launch",
                      double(ns) * 1e-6, s.zs_trip.slow, double(limits.once_ns) * 1e-6,
                      double(limits.slow_ns) * 1e-6, limits.run));
  }
  if (res.tag != m.tag || res.ref) return;  // (the frame was refused at its Present: the fold is not its reference)
  if (!s.zs_coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = s.zs_buf.memory;
    range.size = VK_WHOLE_SIZE;
    dfn.vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
  }
  quest_hiz_cull::CullDepth& out = *s.zs_out;
  out.tag = m.tag, out.eyes = 3u, out.flags = m.flags & quest_hiz::kDepthWindowed, out.sw = m.sw, out.sh = m.sh;
  out.l0 = m.l0, out.win[0] = m.win[0], out.win[1] = m.win[1];
  out.gpu_ns = uint32_t(std::min<uint64_t>(ns, UINT32_MAX));
  constexpr size_t kPlane = size_t(quest_hiz::kMaxL0) * quest_hiz::kMaxL0;
  const size_t n = size_t(m.l0.w) * m.l0.h;
  for (uint32_t eye = 0; eye < 2; ++eye) {
    const size_t first = (size_t(slot) * 2 + eye) * 2 * kPlane * sizeof(float);
    std::memcpy(out.far[eye], s.zs_buf.mapping + first, n * sizeof(float));
    std::memcpy(out.near[eye], s.zs_buf.mapping + first + kPlane * sizeof(float), n * sizeof(float));
  }
  s.zs_out_read = s.zs_read[slot], s.zs_out_owner = s.zs_owner[slot], s.zs_out_vrs = s.zs_vrs[slot];
  s.zs_valid = !s.zs_trip.tripped;
}

// Device teardown (next to AppswRecRelease).
void Gta4NativeGraphicsSystem::HizRelease() {
  hiz_on_ = false;
  if (!hiz_rec_) return;
  HizRecState& s = *hiz_rec_;
  if (s.device) {
    const auto& dfn = s.device->functions();
    const VkDevice device = s.device->device();
    if (s.pool) dfn.vkDestroyDescriptorPool(device, s.pool, nullptr);
    if (s.pipe) dfn.vkDestroyPipeline(device, s.pipe, nullptr);
    if (s.layout) dfn.vkDestroyPipelineLayout(device, s.layout, nullptr);
    if (s.set_layout) dfn.vkDestroyDescriptorSetLayout(device, s.set_layout, nullptr);
    if (s.cs) dfn.vkDestroyShaderModule(device, s.cs, nullptr);
    if (s.qp) dfn.vkDestroyQueryPool(device, s.qp, nullptr);
    if (s.cull_pipe) dfn.vkDestroyPipeline(device, s.cull_pipe, nullptr);
    if (s.cull_cs) dfn.vkDestroyShaderModule(device, s.cull_cs, nullptr);
    if (s.zs_pool) dfn.vkDestroyDescriptorPool(device, s.zs_pool, nullptr);
    if (s.zs_qp) dfn.vkDestroyQueryPool(device, s.zs_qp, nullptr);
  }
  if (s.buf.buffer || s.buf.memory) DestroyNativeUploadBuffer(s.buf);
  if (s.cull_buf.buffer || s.cull_buf.memory) DestroyNativeUploadBuffer(s.cull_buf);
  if (s.zs_buf.buffer || s.zs_buf.memory) DestroyNativeUploadBuffer(s.zs_buf);
  hiz_rec_.reset();
}
