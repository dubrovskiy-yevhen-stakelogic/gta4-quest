// The renderer arms of the three experiments. Included by graphics_system.cpp inside rex::graphics::gta4_native after
// the deferred/*.inc (uses nd_dr:: of nd_dual_record.inc, NdLog / NdNowNs, quest_nd::NdFamilyOfPs). Std-only logic:
// quest/m28/m28_logic.h (host test quest/m28/tests/m28_logic_tests.cpp). MEASUREMENT ONLY: every arm is off by
// default, none is a feature, the GPU arms break nothing but the frame time (the copy) or the picture (const light).
//
// Cvars (hot reload via live_cvars.txt, latched once per recorded frame in PrepareFrameTextures by M28FrameLatch;
// all 0 = today's code: three cvar reads per frame, m28_gpu_ stays null, one predictable bool test per draw in
// GetOrCreateDrawPipeline and one at the frame end):
//   gta4_quest_m28_gpu_mb N        Exp. 1 GPU arm: two RGBA8 scratch images (4096 x N*64, device local, optimal
//                                  tiling: UBWC as the game's images; the source filled once with noise from a
//                                  4 MiB staging buffer so it does not compress) and, once per recorded frame at the
//                                  end of RecordNativeFrame (outside every scope, before the presenter copy), a copy
//                                  src -> dst in 16 MiB bands (vkCmdCopyImage per band). N in 1..256 (and the device's
//                                  maxImageDimension2D); reads N MiB and writes N MiB per frame.
//   gta4_quest_m28_gpu_trip_ms T   the arm's GPU time trip (0 = auto: max(12, 0.12 x N) ms, at most 32): the copy's
//                                  timestamps (T0 / T1, BOTTOM_OF_PIPE, a 2-slot pool) are read after the slot fence;
//                                  one frame over T -> "m28-gpu TRIPPED", the arm stops and its images go (re-armed
//                                  only by a change of gta4_quest_m28_gpu_mb). No timestamps -> the arm is refused.
//   gta4_quest_m28_light_const B   Exp. 2 (c): light / sun draws whose pixel shader is a light family (NdFamilyOfPs:
//                                  bit 1 local ps4/5/6/9/14, bit 2 globals ps0/1/2/3) use a pipeline whose fragment
//                                  stage is a constant colour (quest_m28::ConstFragmentSpirv; key.nd_light_variant =
//                                  kM28ConstVariant, a pipeline of its own in GetOrCreatePipeline's cache). Raster,
//                                  depth / stencil, blend unchanged; picture WRONG. NdLa contributions (gta4_quest_
//                                  nd_marks) keep their own path. Costs recorder CPU (a full pipeline lookup per light
//                                  draw): compare GPU ms per frame only.
//   gta4_quest_m28_census N        Exp. 3 census every N-th frame (log only, costs recorder CPU; never with fps): the
//                                  coarse first-failing "why not simple" reason of each draw and the texture-signature
//                                  uniqueness (quest_m28::CensusWindow).
// Logs (logcat GTA4ND, every ~5 s while an arm is on, once when a value changes):
//   m28-gpu mb= rows= bands= trip_ms= frames= timed= lost= gpu_ms_avg= gpu_ms_max= tripped= refused= retired=
//   m28-light bits= frames= light/f= replaced/f= failed/f= module=
//   m28-census w= ... (quest_m28::FormatCensus)

REXCVAR_DEFINE_UINT32(gta4_quest_m28_gpu_mb, 0, "GTA IV/Graphics/Native Renderer",
                      "GPU arm (measurement only): copy N MiB between two scratch images once per frame "
                      "at the frame end (16 MiB bands), GPU time trip gta4_quest_m28_gpu_trip_ms. 0 = off")
    .range(0, quest_m28::kMaxMb)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m28_gpu_trip_ms, 0, "GTA IV/Graphics/Native Renderer",
                      "GPU arm trip: one frame whose copy takes longer stops the arm (0 = auto: max(12, "
                      "0.12 ms x MiB), at most 32)")
    .range(0, 100)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m28_light_const, 0, "GTA IV/Graphics/Native Renderer",
                      "(c) (measurement only, breaks the picture): light draws drawn with a constant-colour "
                      "fragment shader: 1 local lights (ps4/5/6/9/14), 2 globals (sun / moon ps0/1/2/3), 3 both. 0 = off")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m28_census, 0, "GTA IV/Graphics/Native Renderer",
                      "Census (log only, costs CPU): every N-th frame the draws' coarse template-class "
                      "reasons and texture_inputs_signature uniqueness; logcat GTA4ND m28-census. 0 = off")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// key.nd_light_variant of the constant light (nd_la.inc uses 1..7, R4 0x80, the fog 0x90).
constexpr uint8_t kM28ConstVariant = 0x60u;
static_assert(kM28ConstVariant != kNdFogVariant && kM28ConstVariant < kNdR4VariantBase);

struct Gta4NativeGraphicsSystem::M28GpuState {
  // ---- GPU arm ----
  uint32_t want_mb = 0;            // the latched cvar
  uint32_t refused_mb = 0;         // the arm failed to start at this size (no retry until the cvar changes)
  bool tripped = false;
  quest_m28::GpuGeometry geo;      // the live pair (mb 0: none)
  nd_dr::Image src, dst;
  NativeUploadBuffer noise;
  bool initialized = false;        // src filled and both layouts set (recorded)
  uint64_t trip_ns = 0;
  uint32_t last_frame = UINT32_MAX;
  struct Retired {
    nd_dr::Image src, dst;
    NativeUploadBuffer noise;
    uint32_t completions = 0;      // slot fences since the retirement (2: no frame in flight used it)
  };
  std::vector<Retired> retired;
  uint8_t trip_init = 0;           // 0 untried, 1 ready, 2 no timestamps
  VkQueryPool pool = VK_NULL_HANDLE;
  double tick_ns = 0.0;
  uint64_t tick_mask = 0;
  std::array<uint8_t, 2> ready{};  // the slot's pair was written
  struct GpuWin {
    uint64_t frames = 0, timed = 0, lost = 0, sum_ns = 0, max_ns = 0;
  } gw;
  // ---- constant light ----
  VkShaderModule const_module = VK_NULL_HANDLE;
  bool const_tried = false;
  struct LightWin {
    uint64_t frames = 0, light = 0, replaced = 0, failed = 0;
  } lw;
  // ---- census ----
  uint32_t census_n = 0, census_phase = 0;
  quest_m28::CensusWindow cw;
  std::vector<uint64_t> prev, cur, simple;
  bool have_prev = false;
  // ---- log window ----
  uint64_t window_ns = 0, serial = 0;
};

// PrepareFrameTextures, before the walk (recorder): the cvars of this frame, the census, the 5 s log.
void Gta4NativeGraphicsSystem::M28FrameLatch(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame) {
  (void)submitted_frame;
  const uint32_t mb = REXCVAR_GET(gta4_quest_m28_gpu_mb);
  const uint32_t light = REXCVAR_GET(gta4_quest_m28_light_const) & (quest_m28::kLightLocal | quest_m28::kLightGlobal);
  const uint32_t census = REXCVAR_GET(gta4_quest_m28_census);
  if (!m28_gpu_) [[likely]] {
    if (!(mb | light | census)) return;
    m28_gpu_ = std::make_shared<M28GpuState>();
    m28_gpu_->window_ns = NdNowNs();
  }
  M28GpuState& s = *m28_gpu_;
  if (mb != s.want_mb) {
    NdLog(fmt::format("m28-gpu: gta4_quest_m28_gpu_mb {} -> {}{}", s.want_mb, mb, s.tripped ? " (re-armed after a trip)" : ""));
    if (s.geo.mb) M28GpuRetire();
    s.want_mb = mb;
    s.refused_mb = 0;
    s.tripped = false;
  }
  if (light != m28_light_const_) {
    NdLog(fmt::format("m28-light: gta4_quest_m28_light_const {} -> {}", m28_light_const_, light));
    m28_light_const_ = light;
  }
  if (census != s.census_n) {
    NdLog(fmt::format("m28-census: gta4_quest_m28_census {} -> {}", s.census_n, census));
    s.census_n = census;
    s.census_phase = 0;
    s.have_prev = false;
  }
  m28_gpu_on_ = s.want_mb && !s.tripped && s.refused_mb != s.want_mb;
  if (m28_light_const_) ++s.lw.frames;
  if (s.census_n && ++s.census_phase >= s.census_n) {
    s.census_phase = 0;
    M28Census(commands);
  }
  const uint64_t now = NdNowNs();
  if (now - s.window_ns >= 5000000000ull) M28Log(now);
}

// ---------------------------------------------------------------- GPU arm --
// The live pair goes to the retired list (destroyed after two slot fences: no frame in flight uses it).
void Gta4NativeGraphicsSystem::M28GpuRetire() {
  M28GpuState& s = *m28_gpu_;
  if (s.src.image || s.dst.image || s.noise.buffer) {
    M28GpuState::Retired r;
    r.src = s.src;
    r.dst = s.dst;
    r.noise = s.noise;
    s.retired.push_back(r);
  }
  s.src = s.dst = nd_dr::Image{};
  s.noise = NativeUploadBuffer{};
  s.geo = {};
  s.initialized = false;
  s.ready = {};
}

bool Gta4NativeGraphicsSystem::M28GpuTripInit() {
  M28GpuState& s = *m28_gpu_;
  if (s.trip_init) return s.trip_init == 1;
  s.trip_init = 2;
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
  if (!valid_bits || props.limits.timestampPeriod <= 0.0f) {
    NdLog("m28-gpu: no timestamps on the frame's queue family: the GPU arm is refused (no pass without its trip)");
    return false;
  }
  VkQueryPoolCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  info.queryType = VK_QUERY_TYPE_TIMESTAMP;
  info.queryCount = 4;  // (T0, T1) x 2 frame slots
  if (vulkan_device->functions().vkCreateQueryPool(vulkan_device->device(), &info, nullptr, &s.pool) != VK_SUCCESS) {
    s.pool = VK_NULL_HANDLE;
    NdLog("m28-gpu: trip query pool failed: the GPU arm is refused");
    return false;
  }
  s.tick_ns = props.limits.timestampPeriod;
  s.tick_mask = valid_bits >= 64 ? ~0ull : (1ull << valid_bits) - 1;
  s.ready = {};
  s.trip_init = 1;
  return true;
}

// RecordNativeFrame end (outside every scope, after NdFogEndFrame): the copy of this frame (m28_gpu_on_).
void Gta4NativeGraphicsSystem::M28GpuArmRecord(VkCommandBuffer command_buffer, uint32_t submitted_frame) {
  M28GpuState& s = *m28_gpu_;
  if (s.last_frame == submitted_frame) return;  // once per submitted frame
  s.last_frame = submitted_frame;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vulkan_device) return;
  const auto& dfn = vulkan_device->functions();
  const auto refuse = [&](const char* why) {
    NdLog(fmt::format("m28-gpu: arm of {} MiB refused: {}", s.want_mb, why));
    s.refused_mb = s.want_mb;
    m28_gpu_on_ = false;
    M28GpuRetire();
  };
  if (!s.geo.mb) {
    if (!s.retired.empty()) return;  // the previous pair goes first (memory)
    if (!M28GpuTripInit()) return refuse("no timestamps");
    const quest_m28::GpuGeometry geo =
        quest_m28::GpuGeometryFor(s.want_mb, vulkan_device->properties().maxImageDimension2D);
    if (!geo.mb) return refuse("size");
    if (!nd_dr::CreateImage(vulkan_device, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT,
                            quest_m28::kWidth, geo.rows, s.src) ||
        !nd_dr::CreateImage(vulkan_device, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT,
                            quest_m28::kWidth, geo.rows, s.dst))
      return refuse("image allocation");
    if (!CreateNativeUploadBuffer(quest_m28::kNoiseBytes, s.noise, false) || !s.noise.mapping)
      return refuse("noise staging buffer");
    quest_m28::FillNoise(reinterpret_cast<uint8_t*>(s.noise.mapping), quest_m28::kNoiseBytes);
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = s.noise.memory;
    range.size = VK_WHOLE_SIZE;
    dfn.vkFlushMappedMemoryRanges(vulkan_device->device(), 1, &range);
    s.geo = geo;
    s.initialized = false;
    s.trip_ns = quest_m28::GpuTripNs(geo.mb, REXCVAR_GET(gta4_quest_m28_gpu_trip_ms));
    NdLog(fmt::format("m28-gpu armed: {} MiB ({}x{} RGBA8 x2), {} bands, trip {:.1f} ms (timestamp {:.2f} ns)",
                      geo.mb, quest_m28::kWidth, geo.rows, geo.bands, s.trip_ns * 1e-6, s.tick_ns));
  }
  const auto barrier = [&](VkImage image, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags src_stage,
                           VkAccessFlags src_access, VkAccessFlags dst_access) {
    VkImageMemoryBarrier b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcAccessMask = src_access;
    b.dstAccessMask = dst_access;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    dfn.vkCmdPipelineBarrier(command_buffer, src_stage, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                             &b);
  };
  const uint32_t slot = active_frame_slot_ & 1u;
  s.ready[slot] = 0;
  dfn.vkCmdResetQueryPool(command_buffer, s.pool, slot * 2, 2);
  if (!s.initialized) {
    // First frame of the pair: both to TRANSFER_DST, the noise down the source, the source to TRANSFER_SRC.
    barrier(s.src.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    barrier(s.dst.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    std::vector<VkBufferImageCopy> fills;
    for (uint32_t y = 0; y < s.geo.rows; y += quest_m28::kNoiseRows) {
      VkBufferImageCopy r{};
      r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      r.imageOffset = {0, int32_t(y), 0};
      r.imageExtent = {quest_m28::kWidth, std::min(quest_m28::kNoiseRows, s.geo.rows - y), 1};
      fills.push_back(r);
    }
    dfn.vkCmdCopyBufferToImage(command_buffer, s.noise.buffer, s.src.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               uint32_t(fills.size()), fills.data());
    barrier(s.src.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    s.initialized = true;
  } else {
    // The previous frame's copy into dst before this one's (write after write).
    barrier(s.dst.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  }
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.pool, slot * 2);
  for (uint32_t y = 0; y < s.geo.rows; y += quest_m28::kBandRows) {
    VkImageCopy r{};
    r.srcSubresource = r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.srcOffset = r.dstOffset = {0, int32_t(y), 0};
    r.extent = {quest_m28::kWidth, std::min(quest_m28::kBandRows, s.geo.rows - y), 1};
    dfn.vkCmdCopyImage(command_buffer, s.src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.dst.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
  }
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.pool, slot * 2 + 1);
  s.ready[slot] = 1;
  ++s.gw.frames;
}

// After the slot fence (CompleteNativeFrameSlot): the trip, retired pairs.
void Gta4NativeGraphicsSystem::M28OnSlotCompleted(uint32_t slot) {
  if (!m28_gpu_) [[likely]] return;
  M28GpuState& s = *m28_gpu_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vulkan_device) return;
  if (!s.retired.empty()) {
    for (M28GpuState::Retired& r : s.retired) ++r.completions;
    for (size_t i = 0; i < s.retired.size();) {
      M28GpuState::Retired& r = s.retired[i];
      if (r.completions < 2) {
        ++i;
        continue;
      }
      nd_dr::DestroyImage(vulkan_device, r.src);
      nd_dr::DestroyImage(vulkan_device, r.dst);
      if (r.noise.buffer) DestroyNativeUploadBuffer(r.noise);
      s.retired.erase(s.retired.begin() + ptrdiff_t(i));
    }
  }
  if (slot >= 2 || !s.ready[slot] || !s.pool) return;
  s.ready[slot] = 0;
  uint64_t ts[2] = {};
  if (vulkan_device->functions().vkGetQueryPoolResults(vulkan_device->device(), s.pool, slot * 2, 2, sizeof(ts), ts,
                                                       sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
    ++s.gw.lost;
    return;
  }
  const uint64_t ns = uint64_t(double((ts[1] - ts[0]) & s.tick_mask) * s.tick_ns);
  ++s.gw.timed;
  s.gw.sum_ns += ns;
  s.gw.max_ns = std::max(s.gw.max_ns, ns);
  if (ns > s.trip_ns && !s.tripped) {
    s.tripped = true;
    m28_gpu_on_ = false;
    NdLog(fmt::format("m28-gpu TRIPPED: the copy of {} MiB took {:.2f} ms of GPU in one frame > {:.1f} ms -> the arm is "
                      "off until gta4_quest_m28_gpu_mb changes",
                      s.geo.mb, ns * 1e-6, s.trip_ns * 1e-6));
    M28GpuRetire();
  }
}

// ---------------------------------------------------------- constant light --
VkShaderModule Gta4NativeGraphicsSystem::M28ConstLightModule() {
  if (!m28_gpu_) return VK_NULL_HANDLE;
  M28GpuState& s = *m28_gpu_;
  if (s.const_tried) return s.const_module;
  s.const_tried = true;
  static constexpr float kColour[4] = {0.25f, 0.25f, 0.25f, 0.5f};  // HDR-linear grey (lights add ONE/ONE)
  const std::vector<uint32_t> words = quest_m28::ConstFragmentSpirv(kColour);
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (vulkan_device && quest_m28::SpirvWellFormed(words))
    s.const_module = ui::vulkan::util::CreateShaderModule(vulkan_device, words.data(), words.size() * sizeof(uint32_t));
  NdLog(fmt::format("m28-light: constant module {} ({} words)", s.const_module ? "created" : "FAILED", words.size()));
  return s.const_module;
}

// GetOrCreateDrawPipeline (m28_light_const_ != 0), after the NdLa / R4 / fog paths: a light-family draw gets the
// constant variant of its pipeline; VK_NULL_HANDLE = not a light of the latched families, or the variant failed
// (the draw then takes today's pipeline).
VkPipeline Gta4NativeGraphicsSystem::M28ConstLightPipeline(const NativeCommand& command, uint32_t primitive_type,
                                                          const NativeRenderingTarget& target,
                                                          uint32_t user_pointer_stride, bool primitive_restart_enable) {
  const NativePipelineState* state = command.pipeline_state.get();
  const NativeShader* ps = state ? state->pixel_shader_resource : nullptr;
  if (!ps || !m28_gpu_) return VK_NULL_HANDLE;
  const ::quest_nd::NdFamily family = ::quest_nd::NdFamilyOfPs(ps->hash);
  uint32_t cls = 0;
  switch (family) {
    case ::quest_nd::kNdFamPs4: case ::quest_nd::kNdFamPs5: case ::quest_nd::kNdFamPs6:
    case ::quest_nd::kNdFamPs9: case ::quest_nd::kNdFamPs14:
      cls = quest_m28::kLightLocal;
      break;
    case ::quest_nd::kNdFamPs0: case ::quest_nd::kNdFamPs1: case ::quest_nd::kNdFamPs2: case ::quest_nd::kNdFamPs3:
      cls = quest_m28::kLightGlobal;
      break;
    default:
      return VK_NULL_HANDLE;
  }
  if (!(cls & m28_light_const_)) return VK_NULL_HANDLE;
  M28GpuState& s = *m28_gpu_;
  ++s.lw.light;
  if (target.temporal_shader) {
    ++s.lw.failed;
    return VK_NULL_HANDLE;
  }
  if (primitive_type == uint32_t(xenos::PrimitiveType::kTriangleFan)) {
    primitive_type = uint32_t(xenos::PrimitiveType::kTriangleList);
    primitive_restart_enable = false;  // (as GetOrCreateDrawPipelineCore: restart segments expanded on the CPU)
  }
  nd_variant_override_ = kM28ConstVariant;
  const VkPipeline pipeline = GetOrCreatePipeline(*state, command.fixed_function_state, primitive_type, target,
                                                  user_pointer_stride, primitive_restart_enable, false);
  nd_variant_override_ = 0;
  if (pipeline) ++s.lw.replaced;
  else ++s.lw.failed;
  return pipeline;
}

// ------------------------------------------------------------------ census --
void Gta4NativeGraphicsSystem::M28Census(const std::vector<NativeCommand*>& commands) {
  M28GpuState& s = *m28_gpu_;
  const uint64_t start = NdNowNs();
  quest_m28::CensusWindow& w = s.cw;
  s.cur.clear();
  s.simple.clear();
  ++w.frames;
  w.commands += commands.size();
  for (const NativeCommand* pointer : commands) {
    if (!pointer) continue;
    const NativeCommand& c = *pointer;
    if (c.type != CommandType::kDrawIndexedPrimitive && c.type != CommandType::kDrawPrimitive &&
        c.type != CommandType::kDrawPrimitiveUp)
      continue;
    ++w.draws;
    const NativeShader* ps = c.pipeline_state ? c.pipeline_state->pixel_shader_resource : nullptr;
    quest_m28::Why why = quest_m28::kWhySimple;
    if (c.type == CommandType::kDrawPrimitiveUp) why = quest_m28::kWhyUp;
    else if (c.type == CommandType::kDrawPrimitive) why = quest_m28::kWhyPrim;
    else if (!c.quest_lean_record) why = quest_m28::kWhyOld;
    else if (c.fire_trace || c.bulb_trace || c.phone_trace || c.tv_trace) why = quest_m28::kWhyTrace;
    else if (c.temporal_instance || c.temporal_composite_mode || c.temporal_scene_binding) why = quest_m28::kWhyTemporal;
    else if (c.lighting.role != LightPassRole::kNone) why = quest_m28::kWhyLight;
    else if (ps && ps->hash == ::quest_nd::kNdPs41Hash) why = quest_m28::kWhyPs41;
    else if (c.nd_cmd.window_offset != UINT32_MAX) why = quest_m28::kWhyRun;
    ++w.why[why];
    if (const uint64_t sig = c.texture_inputs_signature) {
      ++w.sig_draws;
      s.cur.push_back(sig);
      if (why == quest_m28::kWhySimple) {
        ++w.sig_simple;
        s.simple.push_back(sig);
      }
    }
  }
  w.sig_unique += quest_m28::SortUnique(s.cur);
  w.sig_simple_unique += quest_m28::SortUnique(s.simple);
  if (s.have_prev) {
    w.sig_kept += quest_m28::CountKept(s.prev, s.cur);
    w.sig_kept_base += s.cur.size();
  }
  std::swap(s.prev, s.cur);
  s.have_prev = true;
  w.cost_ns += NdNowNs() - start;
}

// ---------------------------------------------------------------------- log --
void Gta4NativeGraphicsSystem::M28Log(uint64_t now) {
  M28GpuState& s = *m28_gpu_;
  const double seconds = double(now - s.window_ns) * 1e-9;
  if (s.want_mb || s.gw.frames) {
    const auto& g = s.gw;
    NdLog(fmt::format("m28-gpu mb={} rows={} bands={} trip_ms={:.1f} frames={} timed={} lost={} gpu_ms_avg={:.3f} "
                      "gpu_ms_max={:.3f} tripped={} refused={} retired={} s={:.1f}",
                      s.geo.mb, s.geo.rows, s.geo.bands, s.trip_ns * 1e-6, g.frames, g.timed, g.lost,
                      g.timed ? double(g.sum_ns) / double(g.timed) * 1e-6 : 0.0, double(g.max_ns) * 1e-6,
                      s.tripped ? 1 : 0, s.refused_mb, s.retired.size(), seconds));
  }
  if (m28_light_const_ || s.lw.frames) {
    const auto& l = s.lw;
    const double f = l.frames ? double(l.frames) : 1.0;
    NdLog(fmt::format("m28-light bits={} frames={} light/f={:.1f} replaced/f={:.1f} failed/f={:.1f} module={} s={:.1f}",
                      m28_light_const_, l.frames, double(l.light) / f, double(l.replaced) / f, double(l.failed) / f,
                      s.const_module ? 1 : 0, seconds));
  }
  if (s.census_n || s.cw.frames) NdLog(quest_m28::FormatCensus(++s.serial, seconds, s.census_n, s.cw));
  s.gw = {};
  s.lw = {};
  s.cw = {};
  s.window_ns = now;
}

// Teardown (the device is idle): images, staging, pool, module.
void Gta4NativeGraphicsSystem::M28Release() {
  if (!m28_gpu_) return;
  M28GpuState& s = *m28_gpu_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  M28GpuRetire();
  for (M28GpuState::Retired& r : s.retired) {
    nd_dr::DestroyImage(vulkan_device, r.src);
    nd_dr::DestroyImage(vulkan_device, r.dst);
    if (r.noise.buffer) DestroyNativeUploadBuffer(r.noise);
  }
  s.retired.clear();
  if (vulkan_device) {
    if (s.pool) vulkan_device->functions().vkDestroyQueryPool(vulkan_device->device(), s.pool, nullptr);
    if (s.const_module) vulkan_device->functions().vkDestroyShaderModule(vulkan_device->device(), s.const_module, nullptr);
  }
  m28_gpu_.reset();
  m28_light_const_ = 0;
  m28_gpu_on_ = false;
}
