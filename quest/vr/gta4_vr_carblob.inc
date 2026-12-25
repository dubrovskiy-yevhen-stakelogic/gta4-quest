// The renderer side of the blob sun shadow (gta4_quest_car_blob; pure logic and the block layout:
// quest/vr/gta4_vr_carblob_logic.h; shaders quest/vr/shaders/carblob.vert / .frag -> carblob_shaders_spv.h by
// quest/tools/carblob/build_carblob_shaders.sh). Included by graphics_system.cpp after the N5 files (the D-quad
// template, n5_l.inc N5AtHead "(S3)").
//
//   * worker (SubmitTitleCommand's validation lets op kOpCarBlob through with its magic; the worker's
//     kQuestShadowDecision case -> CarBlobWorkerNote): each part goes into the assembly frame's list (pipelined) or the
//     frame's (the worker records); a list is drawable only when every part of one emission arrived in order;
//     SwapAssemblyFrame -> CarBlobSwap (the list follows its frame), ClearNativeFrameCommands -> CarBlobClear;
//     EnsureFrameConstantArenaCapacity reserves the block's room while the frame has a list (as N5 L);
//   * recorder (nd_after_draw, after any draw while the frame has a list): the FIRST draw of the frame whose pixel
//     shader is ps0 (quest_nd::kNdPs0Hash; the sun / moon global, as nd_d5 / N5 find it) and which was recorded in an open
//     scope -> CarBlobDraw: our own pipeline on nd_pipeline_layout_ (a copy of the N5 D-quad pipeline: no depth test /
//     write, the sun's stencil EQUAL ref 1 / compare mask 1 / write 0 - no sky - but blend ZERO / SRC_COLOR, RGB writes),
//     set 2 = this slot's set on nd_ubo_set_layout_ (binding 0..2 = the block in the slot's arena, one dynamic offset
//     each), sets 0..1 = the carrier's (layout-compatible; the bindless arrays the FS samples the carrier's stage-4
//     depth through), a push of zeros below 64 so the stereo tape's EnsureEye pushes each eye's block (the eye vector k
//     at +160 for both stages), vkCmdDraw(6, entries); then native_draw_state_cache_.Reset() and ubo_bound_layout_ =
//     VK_NULL_HANDLE (the next title draw binds everything again, as after N5's quads).
//   The block (gta4_vr_carblob_logic.h kQ*) carries the carrier's PS c12 / c15 / c17 / c18 / c208 and vs0's ray / uv
//   maps (nd_raymap.h NdSunMapsVs0 from its VS c12..c14 / c208..c209 and the effective viewport, as N5's quads), the
//   stage-4 bindless indices, the eye size, the sun towards-direction and k_eff, and the entries. Every input that is
//   missing refuses the frame's blob (counted by reason, gta4_vr_carblob::Refusal): nothing is recorded then.
// Off (gta4_quest_car_blob 0, or gta4_quest_shadow_moving 0, or no list): the title sends nothing; here one load of
// carblob_frm_.n per draw, one of the lists' totals per SwapAssemblyFrame / ClearNativeFrameCommands, and the op
// compare in the worker's kQuestShadowDecision case.

struct Gta4NativeGraphicsSystem::CarBlobState {
  const ui::vulkan::VulkanDevice* device = nullptr;
  bool modules_tried = false;
  VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
  struct Pipe {
    VkFormat ds = VK_FORMAT_UNDEFINED;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    bool used = false, failed = false;
    VkPipeline pipe = VK_NULL_HANDLE;
  };
  std::array<Pipe, 4> pipes{};
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSetLayout pool_layout = VK_NULL_HANDLE;  // the nd_ubo_set_layout_ the sets were allocated with
  std::array<VkDescriptorSet, NativeFrameContextRing::kSlotCount> sets{};
  std::array<VkBuffer, NativeFrameContextRing::kSlotCount> set_buffers{};
  VkDeviceSize min_ubo_align = 0;
  uint64_t identity = 0;
};

namespace {
constexpr uint64_t kCarBlobIdentityTag = 0xCB10000000000000ull;  // (the arena identities of the blocks: never a bank's)
inline uint32_t CarBlobOpOf(const NativeCommandBytes& bytes) {
  uint32_t op = 0;
  if (bytes.size() >= sizeof(QuestShadowDecisionCommand))
    std::memcpy(&op, bytes.data() + offsetof(QuestShadowDecisionCommand, op), sizeof(op));
  return op;
}
inline void CarBlobRefuse(gta4_vr_carblob::Refusal why) {
  gta4_vr_carblob::g_render_stats.refused[why].fetch_add(1, std::memory_order_relaxed);
}
// The renderer's line every 300 frames with a list (the recorder, CarBlobClear): what the title's car-blob line sent,
// drawn or refused by reason (gta4_vr_carblob::Refusal), the CPU model's left-eye rect pixels, the sun luminance.
void CarBlobRenderLog() {
  namespace cb = gta4_vr_carblob;
  auto& st = cb::g_render_stats;
  using ull = unsigned long long;
  const auto x = [](std::atomic<uint64_t>& a) { return (ull)a.exchange(0, std::memory_order_relaxed); };
  std::string refused;
  for (uint32_t i = 0; i < cb::kRefusals; ++i)
    refused += fmt::format("{}{}:{}", i ? "," : "", cb::kRefusalNames[i], x(st.refused[i]));
  const ull lf = x(st.list_frames), drawn = x(st.drawn_frames), de = x(st.drawn_entries), px = x(st.rect_px),
            fr = x(st.full_rects), multi = x(st.multi), nocar = x(st.no_carrier), dark = x(st.dark),
            badp = x(st.bad_parts), sun_n = x(st.sun_n), sun_sum = x(st.sun_y_milli);
  const ull ps1 = x(st.ps1), ps2 = x(st.ps2), ps3 = x(st.ps3), ps1_nb = x(st.ps1_no_blob);
  const std::string line = fmt::format(
      "car-blob-render: per {} frames with a list: drawn_frames={} drawn_entries={} rect_kpx_per_drawn={:.1f} "
      "full_rects={} multi={} no_carrier={} dark={} bad_parts={} sun_y_avg={:.3f} refused[{}] "
      "other_sun[ps1:{},ps2:{},ps3:{},ps1_no_blob:{}]",
      lf, drawn, de, drawn ? double(px) / 1000.0 / double(drawn) : 0.0, fr, multi, nocar, dark, badp,
      sun_n ? double(sun_sum) / 1000.0 / double(sun_n) : 0.0, refused, ps1, ps2, ps3, ps1_nb);
#if REX_PLATFORM_ANDROID
  __android_log_write(ANDROID_LOG_WARN, "gta4-quest", line.c_str());
#else
  REXLOG_INFO("{}", line);
#endif
}
}  // namespace

// The worker's kQuestShadowDecision case: true when the command was a blob part (handled here).
bool Gta4NativeGraphicsSystem::CarBlobWorkerNote(const NativeCommand& command) {
  if (CarBlobOpOf(command.bytes) != gta4_vr_carblob::kOpCarBlob) [[likely]] return false;
  QuestShadowDecisionCommand c;
  std::memcpy(&c, command.bytes.data(), sizeof(c));
  gta4_vr_carblob::FrameList& list = pipelined_recording_ ? carblob_asm_ : carblob_frm_;
  if (!list.Note(c.record)) gta4_vr_carblob::g_render_stats.bad_parts.fetch_add(1, std::memory_order_relaxed);
  return true;
}

// SwapAssemblyFrame (the recorder idle), only while a list exists: the list follows its frame (as N5WorkerSwap).
void Gta4NativeGraphicsSystem::CarBlobSwap(bool assembly_empty) {
  std::swap(carblob_asm_, carblob_frm_);
  if (assembly_empty) carblob_asm_.Clear();
}

// ClearNativeFrameCommands, only while the frame has a list: it goes with its frame (a list no carrier reached counted).
void Gta4NativeGraphicsSystem::CarBlobClear() {
  auto& st = gta4_vr_carblob::g_render_stats;
  if (carblob_frm_.n) {
    if (!carblob_frm_.done) st.no_carrier.fetch_add(1, std::memory_order_relaxed);
    if ((carblob_frm_.sun_seen & gta4_vr_carblob::kSeenPs1) && !carblob_frm_.drawn)
      st.ps1_no_blob.fetch_add(1, std::memory_order_relaxed);
    if (st.list_frames.fetch_add(1, std::memory_order_relaxed) + 1 >= 300) CarBlobRenderLog();
  }
  carblob_frm_.Clear();
}

// nd_after_draw (the recorder), while the frame has a list: the first recorded ps0 draw of the frame carries the blob.
void Gta4NativeGraphicsSystem::CarBlobAfterDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                                                const NativeRenderingTarget& active, bool rendering, bool recorded) {
  const NativeShader* ps = command.pipeline_state ? command.pipeline_state->pixel_shader_resource : nullptr;
  if (!ps) [[likely]] return;
  const uint64_t hash = ps->hash;
  if (hash != ::quest_nd::kNdPs0Hash) [[likely]] {
    // the other sun / moon globals (ps1 "sun (day, partial)", ps2 / ps3 moon): counted only, no blob on them - the
    // render line shows whether frames whose day sun is ps1 go without a blob (ps1_no_blob)
    if ((hash == ::quest_nd::kNdPs1Hash || hash == ::quest_nd::kNdPs2Hash || hash == ::quest_nd::kNdPs3Hash) &&
        !active.is_reflection) [[unlikely]] {
      auto& st = gta4_vr_carblob::g_render_stats;
      if (hash == ::quest_nd::kNdPs1Hash) {
        st.ps1.fetch_add(1, std::memory_order_relaxed);
        carblob_frm_.sun_seen |= gta4_vr_carblob::kSeenPs1;
      } else if (hash == ::quest_nd::kNdPs2Hash) {
        st.ps2.fetch_add(1, std::memory_order_relaxed);
        carblob_frm_.sun_seen |= gta4_vr_carblob::kSeenPs2;
      } else {
        st.ps3.fetch_add(1, std::memory_order_relaxed);
        carblob_frm_.sun_seen |= gta4_vr_carblob::kSeenPs3;
      }
    }
    return;
  }
  // a reflection's lighting (its own camera) is not the eye's: it neither carries the blob nor uses up the frame's
  if (active.is_reflection) return;
  if (carblob_frm_.done) {
    gta4_vr_carblob::g_render_stats.multi.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  carblob_frm_.done = true;
  if (!rendering || !recorded) return CarBlobRefuse(gta4_vr_carblob::kRScope);
  CarBlobDraw(command_buffer, command, active);
}

void Gta4NativeGraphicsSystem::CarBlobDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                                           const NativeRenderingTarget& active) {
  namespace cb = gta4_vr_carblob;
  auto& st = cb::g_render_stats;
  auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vd = vp ? vp->vulkan_device() : nullptr;
  // the scope: the indexed backend's nd layout (sets 0..1 the carrier's bindless arrays), the state cache not deferring
  // (the carrier's binds were issued), one RGBA16F colour + depth / stencil, 1 sample
  if (!vd || !nd_pipeline_layout_ || !nd_ubo_set_layout_ ||
      native_descriptor_backend_ != NativeDescriptorBackend::kIndexed || native_draw_state_cache_.deferring() ||
      active_frame_slot_ >= frame_constant_arenas_.size())
    return CarBlobRefuse(cb::kRScope);
  if (active.color_attachment_mask != 1u || active.color_formats[0] != VK_FORMAT_R16G16B16A16_SFLOAT ||
      active.depth_format == VK_FORMAT_UNDEFINED || active.samples != VK_SAMPLE_COUNT_1_BIT || !active.width ||
      !active.height)
    return CarBlobRefuse(cb::kRFormat);
  // the carrier's registers: PS c12..c18 (c12 / c15 camera, c17 sun direction, c18 sun colour) and c208; vs0's c12..c14
  // and c208..c209 (the ray / uv maps)
  float ps12_18[28], ps208[4], vs12_14[12], vs208_209[8];
  if (!N5Registers(command, true, 12, 7, ps12_18) || !N5Registers(command, true, 208, 1, ps208) ||
      !N5Registers(command, false, 12, 3, vs12_14) || !N5Registers(command, false, 208, 2, vs208_209))
    return CarBlobRefuse(cb::kRBank);
  const float* c12 = ps12_18;
  const float* c15 = ps12_18 + 12;
  const float* c17 = ps12_18 + 20;
  const float* c18 = ps12_18 + 24;
  float L[3];
  if (!cb::SunToward(c17, L)) return CarBlobRefuse(cb::kRSun);
  const NativeShader* cvs = command.pipeline_state->vertex_shader_resource;
  if (!cvs || !::quest_nd::NdSunVsSupported(cvs->hash)) return CarBlobRefuse(cb::kRRay);
  const NativeFixedFunctionState& cf = command.fixed_function_state;
  const std::array<float, 6> rv = {
      std::bit_cast<float>(cf.viewport_bits[0]), std::bit_cast<float>(cf.viewport_bits[1]),
      std::bit_cast<float>(cf.viewport_bits[2]), std::bit_cast<float>(cf.viewport_bits[3]),
      std::bit_cast<float>(cf.viewport_bits[4]), std::bit_cast<float>(cf.viewport_bits[5])};
  const float vsx = active.logical_width ? float(active.width) / float(active.logical_width) : 1.0f;
  const float vsy = active.logical_height ? float(active.height) / float(active.logical_height) : 1.0f;
  const NativeViewportSelection sel = SelectNativeViewport(rv, vsx, vsy, active.width, active.height, vd->properties());
  const float vk[4] = {sel.viewport.x, sel.viewport.y, sel.viewport.width, sel.viewport.height};
  const ::quest_nd::NdScreenXform x =
      ::quest_nd::NdMakeScreenXform(vk, active.logical_width, active.logical_height, ::quest_nd::kNdConvDefault);
  float uv_map[4];
  ::quest_nd::NdRayMap rm{};
  if (sel.empty || !::quest_nd::NdSunMapsVs0(vs12_14, vs208_209, x, uv_map, &rm)) return CarBlobRefuse(cb::kRRay);
  // lin = depth c208.z + c208.w must keep one sign over the depth range (it is the ray parameter: its sign = in front)
  const float l0 = 1e-4f * ps208[2] + ps208[3], l1 = 0.5f * ps208[2] + ps208[3], l2 = ps208[2] + ps208[3];
  const bool pos = l0 > 0.0f && l1 > 0.0f && l2 > 0.0f, neg = l0 < 0.0f && l1 < 0.0f && l2 < 0.0f;
  if (!pos && !neg) return CarBlobRefuse(cb::kRRay);
  // the carrier's stage 4 (ps0's depth)
  if (!command.textures[4] || command.texture_descriptor_indices[4] == native_null_image_descriptor_.index)
    return CarBlobRefuse(cb::kRTex);
  // the title's cvars of this frame (gta4_quest_car_blob_k / _lmax_m / _sun_ref, carried by the list's parts)
  const cb::Params& prm = carblob_frm_.prm;
  const float k_eff = cb::StrengthOf(prm.k, c18, prm.sun_ref);
  const float lmax = prm.lmax;
  const float sun_y = cb::SunLuminance(c18);
  if (std::isfinite(sun_y) && sun_y > 0.0f) {
    st.sun_y_milli.fetch_add(uint64_t(double(sun_y) * 1000.0), std::memory_order_relaxed);
    st.sun_n.fetch_add(1, std::memory_order_relaxed);
  }
  if (!(k_eff >= 0.01f)) {
    st.dark.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // the block
  const uint32_t n = std::min(carblob_frm_.n, cb::kMaxEntries);
  std::array<uint32_t, cb::kQWords * 4> words{};
  const auto put = [&](uint32_t q, float a, float b, float c, float d) {
    const float v[4] = {a, b, c, d};
    std::memcpy(&words[q * 4], v, 16);
  };
  put(cb::kQC12, c12[0], c12[1], c12[2], c12[3]);
  put(cb::kQC15, c15[0], c15[1], c15[2], c15[3]);
  put(cb::kQSun, L[0], L[1], L[2], k_eff);
  put(cb::kQShape, lmax, cb::kSoft0, cb::kSoftK, cb::kFadeK);
  put(cb::kQC208, ps208[0], ps208[1], ps208[2], ps208[3]);
  put(cb::kQRay0, rm.ray0[0], rm.ray0[1], rm.ray0[2], rm.ray0[3]);
  put(cb::kQRayX, rm.ray_x[0], rm.ray_x[1], rm.ray_x[2], rm.ray_x[3]);
  put(cb::kQRayY, rm.ray_y[0], rm.ray_y[1], rm.ray_y[2], rm.ray_y[3]);
  put(cb::kQNdc, rm.ndc_map[0], rm.ndc_map[1], rm.ndc_map[2], rm.ndc_map[3]);
  put(cb::kQUv, uv_map[0], uv_map[1], uv_map[2], uv_map[3]);
  put(cb::kQSize, float(active.width), float(active.height), 2.0f / float(active.width), 2.0f / float(active.height));
  words[cb::kQHead * 4 + 0] = n;
  words[cb::kQHead * 4 + 1] = command.texture_descriptor_indices[4];
  words[cb::kQHead * 4 + 2] = command.sampler_descriptor_indices[4];
  put(cb::kQMisc, pos ? 1.0f : -1.0f, cb::kOwnBoxPad, cb::kMinDen, 0.0f);
  // the CPU model's rect of the left eye (the counters: pixels a frame; the VS computes each eye's own)
  cb::Camera cam;
  for (int i = 0; i < 4; ++i) {
    cam.c12[i] = c12[i];
    cam.c15[i] = c15[i];
    cam.ray0[i] = rm.ray0[i];
    cam.rx[i] = rm.ray_x[i];
    cam.ry[i] = rm.ray_y[i];
    cam.ndc[i] = rm.ndc_map[i];
  }
  cam.front = pos ? 1.0f : -1.0f;
  cam.w = float(active.width);
  cam.h = float(active.height);
  double px = 0.0;
  uint64_t full = 0;
  for (uint32_t i = 0; i < n; ++i) {
    const cb::Entry& e = carblob_frm_.e[i];
    const cb::Footprint fp = cb::FootprintOf(e);
    const uint32_t q = cb::kQEntries + cb::kQPerEntry * i;
    put(q + 0, e.c[0], e.c[1], e.c[2], fp.round);
    put(q + 1, e.r[0], e.r[1], e.r[2], fp.hx);
    put(q + 2, e.f[0], e.f[1], e.f[2], fp.hy);
    put(q + 3, e.u[0], e.u[1], e.u[2], fp.hz);
    put(q + 4, fp.hb, 0.0f, 0.0f, 0.0f);
    const cb::PxRect r = cb::RectOf(e, fp, L, lmax, cam);
    px += double(r.Area());
    full += r.full ? 1u : 0u;
  }
  // the module, the pipeline (synchronous on the recorder thread: the first blob frame hitches once, as N5's quads;
  // one pipeline per depth / stencil format x layout in a small cache, a failed one stays failed)
  if (!carblob_) carblob_ = std::make_shared<CarBlobState>();
  CarBlobState& s = *carblob_;
  s.device = vd;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  if (!s.modules_tried) {
    s.modules_tried = true;
    if (::quest_nd::kCarBlobShadersSpvValid) {
      s.vs = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kCarBlobVsSpv, sizeof(::quest_nd::kCarBlobVsSpv));
      s.fs = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kCarBlobFsSpv, sizeof(::quest_nd::kCarBlobFsSpv));
    }
    VkPhysicalDeviceProperties pp{};
    vd->vulkan_instance()->functions().vkGetPhysicalDeviceProperties(vd->physical_device(), &pp);
    s.min_ubo_align = pp.limits.minUniformBufferOffsetAlignment;
    NfgLog(fmt::format("car-blob modules: vs {} ({} words), fs {} ({} words), min ubo align {}",
                       s.vs ? "created" : "FAILED", sizeof(::quest_nd::kCarBlobVsSpv) / 4,
                       s.fs ? "created" : "FAILED", sizeof(::quest_nd::kCarBlobFsSpv) / 4, uint64_t(s.min_ubo_align)));
  }
  if (!s.vs || !s.fs) return CarBlobRefuse(cb::kRPipe);
  CarBlobState::Pipe* pp = nullptr;
  for (CarBlobState::Pipe& e : s.pipes)
    if (e.used && e.ds == active.depth_format && e.layout == nd_pipeline_layout_) pp = &e;
  if (!pp) {
    for (CarBlobState::Pipe& e : s.pipes)
      if (!e.used && !pp) pp = &e;
    if (!pp) return CarBlobRefuse(cb::kRPipe);  // (the cache is full: no compile on a live frame)
    *pp = CarBlobState::Pipe{};
    pp->used = true;
    pp->ds = active.depth_format;
    pp->layout = nd_pipeline_layout_;
  }
  if (!pp->pipe && !pp->failed) {
    VkPipelineShaderStageCreateInfo st2[2]{};
    for (int i = 0; i < 2; ++i) {
      st2[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      st2[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
      st2[i].module = i ? s.fs : s.vs;
      st2[i].pName = "main";
    }
    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vps{};
    vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vps.viewportCount = vps.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.stencilTestEnable = VK_TRUE;
    ds.front = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_EQUAL, 1u, 0u, 1u};
    ds.back = ds.front;
    // HDR x (1 - k mask): dst = src x 0 + dst x src (RGB); alpha not written
    VkPipelineColorBlendAttachmentState cba{};
    cba.blendEnable = VK_TRUE;
    cba.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
    cba.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
    cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cba.colorBlendOp = cba.alphaBlendOp = VK_BLEND_OP_ADD;
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
    VkPipelineColorBlendStateCreateInfo cbs{};
    cbs.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cbs.attachmentCount = 1;
    cbs.pAttachments = &cba;
    // the draw layouts' 7 dynamic states (as N5's quads)
    const std::array<VkDynamicState, 7> dyn = {
        VK_DYNAMIC_STATE_VIEWPORT,          VK_DYNAMIC_STATE_SCISSOR,           VK_DYNAMIC_STATE_DEPTH_BIAS,
        VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
        VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_BLEND_CONSTANTS};
    VkPipelineDynamicStateCreateInfo dy{};
    dy.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dy.dynamicStateCount = uint32_t(dyn.size());
    dy.pDynamicStates = dyn.data();
    const VkFormat color = VK_FORMAT_R16G16B16A16_SFLOAT;
    VkPipelineRenderingCreateInfo ri{};
    ri.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachmentFormats = &color;
    ri.depthAttachmentFormat = ri.stencilAttachmentFormat = active.depth_format;
    VkGraphicsPipelineCreateInfo gi{};
    gi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gi.pNext = &ri;
    gi.stageCount = 2;
    gi.pStages = st2;
    gi.pVertexInputState = &vi;
    gi.pInputAssemblyState = &ia;
    gi.pViewportState = &vps;
    gi.pRasterizationState = &rs;
    gi.pMultisampleState = &ms;
    gi.pDepthStencilState = &ds;
    gi.pColorBlendState = &cbs;
    gi.pDynamicState = &dy;
    gi.layout = nd_pipeline_layout_;
    VkPipeline pipe = VK_NULL_HANDLE;
    const VkResult r = dfn.vkCreateGraphicsPipelines(device, native_pipeline_cache_, 1, &gi, nullptr, &pipe);
    if (r == VK_SUCCESS && pipe) {
      pp->pipe = pipe;
    } else {
      pp->failed = true;
      if (pipe) dfn.vkDestroyPipeline(device, pipe, nullptr);
    }
    NfgLog(fmt::format("car-blob pipeline: {} (vk {}, depth/stencil format {})", pp->pipe ? "created" : "FAILED",
                       int(r), int(active.depth_format)));
  }
  if (!pp->pipe) return CarBlobRefuse(cb::kRPipe);
  // this slot's set on nd_ubo_set_layout_: bindings 0..2 = the block in the slot's arena (dynamic offsets), rewritten
  // when the arena's buffer changes (the slot has no work in flight then)
  const uint32_t slot = active_frame_slot_;
  if (slot >= s.sets.size()) return CarBlobRefuse(cb::kRPipe);
  if (s.pool && s.pool_layout != nd_ubo_set_layout_) return CarBlobRefuse(cb::kRPipe);  // (the layout was recreated)
  if (!s.pool) {
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 3 * uint32_t(s.sets.size())};
    VkDescriptorPoolCreateInfo pi{};
    pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pi.maxSets = uint32_t(s.sets.size());
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &size;
    if (dfn.vkCreateDescriptorPool(device, &pi, nullptr, &s.pool) != VK_SUCCESS) {
      s.pool = VK_NULL_HANDLE;
      return CarBlobRefuse(cb::kRPipe);
    }
    std::array<VkDescriptorSetLayout, NativeFrameContextRing::kSlotCount> layouts;
    layouts.fill(nd_ubo_set_layout_);
    VkDescriptorSetAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    ai.descriptorPool = s.pool;
    ai.descriptorSetCount = uint32_t(layouts.size());
    ai.pSetLayouts = layouts.data();
    if (dfn.vkAllocateDescriptorSets(device, &ai, s.sets.data()) != VK_SUCCESS) {
      s.sets.fill(VK_NULL_HANDLE);
      return CarBlobRefuse(cb::kRPipe);
    }
    s.pool_layout = nd_ubo_set_layout_;
    s.set_buffers.fill(VK_NULL_HANDLE);
  }
  const VkDescriptorSet set = s.sets[slot];
  if (!set) return CarBlobRefuse(cb::kRPipe);
  // the block into the slot's frame arena
  NativeUploadAllocation alloc;
  const uint64_t id = kCarBlobIdentityTag | (++s.identity & 0x0000FFFFFFFFFFFFull);
  const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(words.data()), cb::kBlockBytes);
  if (!GetOrCreateFrameConstantBuffer(NativeConstantBufferKind::kPixel, id, bytes, false, alloc, cb::kBlockBytes,
                                      false))
    return CarBlobRefuse(cb::kRAlloc);
  const NativeFrameConstantArena& arena = frame_constant_arenas_[slot];
  if (alloc.buffer != arena.storage.buffer || alloc.offset + cb::kBlockBytes > arena.storage.capacity ||
      (s.min_ubo_align && alloc.offset % s.min_ubo_align != 0))
    return CarBlobRefuse(cb::kRAlloc);
  if (s.set_buffers[slot] != arena.storage.buffer) {
    std::array<VkDescriptorBufferInfo, 3> bi{};
    bi.fill({arena.storage.buffer, 0, cb::kBlockBytes});
    std::array<VkWriteDescriptorSet, 3> wr{};
    for (uint32_t i = 0; i < 3; ++i) {
      wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      wr[i].dstSet = set;
      wr[i].dstBinding = i;
      wr[i].descriptorCount = 1;
      wr[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
      wr[i].pBufferInfo = &bi[i];
    }
    dfn.vkUpdateDescriptorSets(device, uint32_t(wr.size()), wr.data(), 0, nullptr);
    s.set_buffers[slot] = arena.storage.buffer;
  }
  // the draw (N5's quads' sequence, n5_l.inc N5AtHead)
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pp->pipe);
  const std::array<uint32_t, 3> offsets = {uint32_t(alloc.offset), uint32_t(alloc.offset), uint32_t(alloc.offset)};
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, nd_pipeline_layout_, kDescriptorSetCount,
                              1, &set, uint32_t(offsets.size()), offsets.data());
  // a push below 64 on this draw layout: the stereo tape's EnsureEye pushes the eye block (64..176) - the left eye's
  // now, the right eye's at its replay (bytes 24..39: zeros, as N5's quads; no shader reads them without its own push)
  const uint32_t zero[4] = {0u, 0u, 0u, 0u};
  dfn.vkCmdPushConstants(command_buffer, nd_pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                         24, sizeof(zero), zero);
  const VkViewport qvp{0.0f, 0.0f, float(active.width), float(active.height), 0.0f, 1.0f};
  dfn.vkCmdSetViewport(command_buffer, 0, 1, &qvp);
  const VkRect2D qsc{{0, 0}, {active.width, active.height}};
  dfn.vkCmdSetScissor(command_buffer, 0, 1, &qsc);
  dfn.vkCmdSetStencilCompareMask(command_buffer, VK_STENCIL_FACE_FRONT_AND_BACK, 1u);
  dfn.vkCmdSetStencilWriteMask(command_buffer, VK_STENCIL_FACE_FRONT_AND_BACK, 0u);
  dfn.vkCmdSetStencilReference(command_buffer, VK_STENCIL_FACE_FRONT_AND_BACK, 1u);
  dfn.vkCmdDraw(command_buffer, 6, n, 0, 0);
  // the next title draw binds everything again
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  carblob_frm_.drawn = true;
  st.drawn_frames.fetch_add(1, std::memory_order_relaxed);
  st.drawn_entries.fetch_add(n, std::memory_order_relaxed);
  st.rect_px.fetch_add(uint64_t(px), std::memory_order_relaxed);
  st.full_rects.fetch_add(full, std::memory_order_relaxed);
}

// Teardown (the device idle).
void Gta4NativeGraphicsSystem::CarBlobRelease() {
  carblob_asm_.Clear();
  carblob_frm_.Clear();
  if (!carblob_) return;
  CarBlobState& s = *carblob_;
  if (s.device) {
    const auto& dfn = s.device->functions();
    const VkDevice device = s.device->device();
    for (const CarBlobState::Pipe& p : s.pipes)
      if (p.pipe) dfn.vkDestroyPipeline(device, p.pipe, nullptr);
    if (s.vs) dfn.vkDestroyShaderModule(device, s.vs, nullptr);
    if (s.fs) dfn.vkDestroyShaderModule(device, s.fs, nullptr);
    if (s.pool) dfn.vkDestroyDescriptorPool(device, s.pool, nullptr);
  }
  carblob_.reset();
}
