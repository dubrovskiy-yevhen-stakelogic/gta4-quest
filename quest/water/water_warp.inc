// WATER REFL WARP (the rule and its proof: quest/water/water_warp_logic.h, host test
// quest/water/tests/water_warp_tests.cpp). Included by graphics_system.cpp in namespace rex::graphics::gta4_native
// after nd_taa.inc. Recorder thread only.
//
// On a frame that keeps the water reflection (WATER REFLECTION EVERY 2ND / 4TH: the recorder skips the capture's draws,
// clear and resolve) the kept capture is re-projected to this frame's camera rotation BEFORE the frame's first scope:
//   (1) the frame after a refresh: texture -> pristine (vkCmdCopyImage; the capture of that refresh, its camera kept);
//   (2) a kept frame with scene water: pristine -> warped (one fullscreen draw of the texture's size, 320x180,
//       water_warp_ps.glsl: out(uv) = pristine(H uv)), warped -> texture (vkCmdCopyImage).
// The texture keeps its layout (restored after each transfer), its resolve-reuse record is dropped after a warp (the
// next refresh must write). None of it is an eye image (stereo_tape.h: eye images are the frame's output size), so the
// right eye is not replayed: both eyes read the one capture as before. Camera: quest_xr::TaaFrameView of the present
// (the TAA / AppSW record; WaterCameraWanted keeps it running without TAA).
// GPU: a timestamp pair around (1)+(2) per frame slot, read at the slot's completion; the trip: one sample above
// kWwTripNs turns the warp off for the session (GPU hang safety). 5 s line "water-warp:" (tag GTA4ND).
// Off: WaterWarpMode() & 1 == 0 (VR menu WATER REFL TURN OFF / REBUILD 1 DEG, or debug.gta4.water_warp 0): the state
// resets, nothing is recorded; the images stay until the release.

// WATER WARP SNAP (quest/water/water_warp_logic.h ShiftTexels / Step snap_texels): a kept frame whose warp would move
// no texel by more than this shows the capture itself (no bilinear resample: the 9 Hz sharp / soft pulse of the
// reflection with a near-still head is gone). The prop debug.gta4.water_warp_snap <texels> wins when set (0 = off = the
// warp for every turn >= 0.02 deg, as before). WATER DUMP (diagnostic, prop only): debug.gta4.water_dump "<n>:<tag>" (a
// new value arms it; n 1..16) = the water reflection texture as the next n frames showed it (read at the start of the
// following frame, before its own copy / warp / restore) -> <files>/water_dump_<tag>_<k>.pfm (RGB float, PFM bottom-up)
// + water_dump_<tag>.txt (one line per frame: the frame's warp verdict, refresh, turn, shift). R16G16B16A16_SFLOAT
// textures only.
// Tool: quest/tools/vrcheck/vrc20_water_diff.py.
REXCVAR_DEFINE_DOUBLE(gta4_quest_water_warp_snap, quest_water_warp::kSnapDefaultTexels, "GTA IV/Graphics/Reflections",
                      "WATER WARP SNAP: a kept water reflection whose warp would move no texel by more than this "
                      "(texels) shows the capture unfiltered instead of a bilinear resample (0 = warp every turn)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_water_smooth, quest_water_warp::kSmoothAlpha, "GTA IV/Graphics/Reflections",
                      "WATER SMOOTH: a refreshed water reflection is blended into the previous one (turned to the new "
                      "view): the new capture's share, 0..1 (0 or 1 = off: lamps jump at every refresh)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_water_warp_cubic, true, "GTA IV/Graphics/Reflections",
                    "WATER WARP CUBIC: the kept water reflection's warp resamples the capture with a clamped "
                    "Catmull-Rom (4 x 4 texels) instead of the bilinear sampler (keeps the lamps / edges sharp)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint64_t kWwTripNs = 2'000'000;  // one warp sample above 2 ms: off for the session
constexpr uint32_t kWwDumpMax = 16;        // frames per WATER DUMP request
// the props, re-read every 500 ms (recorder thread)
struct WwProps {
  double snap = quest_water_warp::kSnapDefaultTexels;
  bool cubic = true;
  double smooth = quest_water_warp::kSmoothAlpha;  // debug.gta4.water_smooth
  uint32_t dump_n = 0;
  std::string dump_value, dump_tag;
};
const WwProps& WwPollProps() {
  static WwProps p;
  static auto next = std::chrono::steady_clock::time_point{};
  const auto now = std::chrono::steady_clock::now();
  if (now < next) return p;
  next = now + std::chrono::milliseconds(500);
  char text[PROP_VALUE_MAX] = {};
  const bool set = __system_property_get("debug.gta4.water_warp_snap", text) > 0;
  p.snap = quest_water_warp::SnapFromProp(set, set ? std::strtod(text, nullptr) : 0.0,
                                          REXCVAR_GET(gta4_quest_water_warp_snap));
  char cubic[PROP_VALUE_MAX] = {};
  const bool cubic_set = __system_property_get("debug.gta4.water_warp_cubic", cubic) > 0;
  p.cubic = quest_water_warp::CubicFromProp(cubic_set, cubic_set ? std::atoi(cubic) : 0,
                                            REXCVAR_GET(gta4_quest_water_warp_cubic));
  char smooth[PROP_VALUE_MAX] = {};
  const bool smooth_set = __system_property_get("debug.gta4.water_smooth", smooth) > 0;
  p.smooth = quest_water_warp::SmoothFromProp(smooth_set, smooth_set ? std::strtod(smooth, nullptr) : 0.0,
                                              REXCVAR_GET(gta4_quest_water_smooth));
  char dump[PROP_VALUE_MAX] = {};
  __system_property_get("debug.gta4.water_dump", dump);
  p.dump_value = dump;
  const long n = std::strtol(dump, nullptr, 10);
  p.dump_n = n > 0 ? uint32_t(std::min<long>(n, kWwDumpMax)) : 0u;
  const char* colon = std::strchr(dump, ':');
  p.dump_tag.clear();
  for (const char* c = colon ? colon + 1 : ""; *c; ++c)  // file-name safe
    if ((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || *c == '_' || *c == '-')
      p.dump_tag += *c;
  if (p.dump_tag.empty()) p.dump_tag = "x";
  return p;
}
// IEEE half -> float (the dump's R16G16B16A16_SFLOAT texels)
float WwHalf(uint16_t h) {
  const uint32_t sign = uint32_t(h & 0x8000u) << 16, exp = (h >> 10) & 0x1Fu, man = h & 0x3FFu;
  uint32_t bits;
  if (exp == 0) {
    if (!man) {
      bits = sign;
    } else {  // subnormal
      int e = -1;
      uint32_t m = man;
      do {
        ++e;
        m <<= 1;
      } while (!(m & 0x400u));
      bits = sign | uint32_t(127 - 15 - e) << 23 | (m & 0x3FFu) << 13;
    }
  } else if (exp == 31) {
    bits = sign | 0x7F800000u | man << 13;
  } else {
    bits = sign | (exp + 112u) << 23 | man << 13;
  }
  float f;
  std::memcpy(&f, &bits, sizeof(f));
  return f;
}
// the images (the texture's size and format; recreated when it changes; the old set retired kWwRetireFrames later)
struct WwImages {
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t width = 0, height = 0;
  VkImage pristine = VK_NULL_HANDLE, warped = VK_NULL_HANDLE;
  VkDeviceMemory pristine_mem = VK_NULL_HANDLE, warped_mem = VK_NULL_HANDLE;
  VkImageView pristine_view = VK_NULL_HANDLE, warped_view = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet set = VK_NULL_HANDLE;
  // WATER SMOOTH: the raw capture of the refresh, and the set history (pristine) + raw
  VkImage raw = VK_NULL_HANDLE;
  VkDeviceMemory raw_mem = VK_NULL_HANDLE;
  VkImageView raw_view = VK_NULL_HANDLE;
  VkDescriptorSet smooth_set = VK_NULL_HANDLE;
  VkImageLayout pristine_layout = VK_IMAGE_LAYOUT_UNDEFINED;
};
}  // namespace

struct Gta4NativeGraphicsSystem::WaterWarpState {
  const ui::vulkan::VulkanDevice* device = nullptr;
  bool tried = false, ok = false, tripped = false;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkDescriptorSetLayout smooth_set_layout = VK_NULL_HANDLE;  // WATER SMOOTH: two images, 64 bytes of push constants
  VkPipelineLayout smooth_layout = VK_NULL_HANDLE;
  VkSampler sampler = VK_NULL_HANDLE;
  VkQueryPool qp = VK_NULL_HANDLE;
  double tick_ns = 0.0;
  uint64_t mask = ~0ull;
  struct Pipe {
    VkFormat format;
    bool smooth;
    VkPipeline pipeline;
  };
  std::vector<Pipe> pipes;
  WwImages img;
  struct Retired {
    WwImages img;
    uint32_t frames_left;
  };
  std::vector<Retired> retired;
  quest_water_warp::State rule;
  bool cam_wanted = false;
  // the texture the water reads: the last water colour resolve's destination
  std::shared_ptr<const NativeTextureResource> texture;
  // timestamps per frame slot
  bool ts_pending[2] = {};
  // the 5 s window
  uint64_t frames = 0, why[quest_water_warp::kWhyCount] = {}, copies = 0, refused_fmt = 0, refused_img = 0,
           refused_scope = 0, cam_why[quest_water_warp::kCamWhyCount] = {};
  uint64_t cpu_ns = 0, cpu_max_ns = 0, gpu_ns = 0, gpu_max_ns = 0, gpu_n = 0, ts_lost = 0;
  double turn_sum = 0, turn_max = 0;
  // WATER WARP SNAP: restores (pristine -> texture) and the texel shift of the kept frames in the window
  uint64_t restores = 0, shift_n = 0;
  uint64_t smooths = 0, smooth_raw = 0;  // WATER SMOOTH: blended refreshes, refreshes left raw
  double smooth_alpha = 0;
  double shift_sum = 0, shift_max = 0;
  std::chrono::steady_clock::time_point window_start{};
  // WATER DUMP (diagnostic): per frame slot a readback buffer of the texture as the previous frame showed it
  struct DumpSlot {
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    uint32_t mem_type = 0;
    VkDeviceSize mem_size = 0, bytes = 0;
    uint8_t* map = nullptr;
    bool coherent = true, pending = false;
    uint32_t width = 0, height = 0;
    std::string path, meta;
  } dump[2];
  std::string dump_value, dump_tag;  // the request seen last (a new value arms one)
  uint32_t dump_left = 0, dump_k = 0, dump_refused = 0;
  std::string last_info = "first";  // what the previous recorded frame did (the dump's line for it)
  uint64_t frame_serial = 0;         // recorded frames (monotonic; the dump lines' f= shows gaps)
};

namespace {
constexpr uint32_t kWwRetireFrames = 4;  // recorded frames before a replaced image set is destroyed (2 frame slots)

void WwDestroyImages(const ui::vulkan::VulkanDevice* vd, WwImages& im) {
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  if (im.pool) dfn.vkDestroyDescriptorPool(device, im.pool, nullptr);
  if (im.pristine_view) dfn.vkDestroyImageView(device, im.pristine_view, nullptr);
  if (im.warped_view) dfn.vkDestroyImageView(device, im.warped_view, nullptr);
  if (im.raw_view) dfn.vkDestroyImageView(device, im.raw_view, nullptr);
  if (im.raw) dfn.vkDestroyImage(device, im.raw, nullptr);
  if (im.raw_mem) dfn.vkFreeMemory(device, im.raw_mem, nullptr);
  if (im.pristine) dfn.vkDestroyImage(device, im.pristine, nullptr);
  if (im.warped) dfn.vkDestroyImage(device, im.warped, nullptr);
  if (im.pristine_mem) dfn.vkFreeMemory(device, im.pristine_mem, nullptr);
  if (im.warped_mem) dfn.vkFreeMemory(device, im.warped_mem, nullptr);
  im = {};
}

VkImageMemoryBarrier WwBarrier(VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags src,
                               VkAccessFlags dst) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = src;
  b.dstAccessMask = dst;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  return b;
}
}  // namespace

bool Gta4NativeGraphicsSystem::WaterWarpInit() {
  WaterWarpState& s = *water_warp_;
  s.tried = true;
  const ui::vulkan::VulkanDevice* const vd = s.device;
  if (!vd) return false;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  const auto refuse = [&](const char* why) {
    NdLog(fmt::format("water-warp: init refused: {} (the warp stays off)", why));
    return false;
  };
  {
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
    if (props.limits.maxPushConstantsSize < sizeof(quest_water_warp::Push)) return refuse("push constants");
    s.tick_ns = props.limits.timestampPeriod;
    s.mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
    VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = 4;
    if (dfn.vkCreateQueryPool(device, &info, nullptr, &s.qp) != VK_SUCCESS) {
      s.qp = VK_NULL_HANDLE;
      return refuse("query pool");
    }
  }
  VkDescriptorSetLayoutBinding binding{};
  binding.binding = 0;
  binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  binding.descriptorCount = 1;
  binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  set_info.bindingCount = 1;
  set_info.pBindings = &binding;
  if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &s.set_layout) != VK_SUCCESS) {
    s.set_layout = VK_NULL_HANDLE;
    return refuse("set layout");
  }
  VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(quest_water_warp::Push)};
  VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  layout_info.setLayoutCount = 1;
  layout_info.pSetLayouts = &s.set_layout;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push;
  if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &s.layout) != VK_SUCCESS) {
    s.layout = VK_NULL_HANDLE;
    return refuse("pipeline layout");
  }
  VkDescriptorSetLayoutBinding pair[2] = {binding, binding};
  pair[1].binding = 1;
  set_info.bindingCount = 2;
  set_info.pBindings = pair;
  if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &s.smooth_set_layout) != VK_SUCCESS) {
    s.smooth_set_layout = VK_NULL_HANDLE;
    return refuse("smooth set layout");
  }
  push.size = sizeof(quest_water_warp::SmoothPush);
  layout_info.pSetLayouts = &s.smooth_set_layout;
  if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &s.smooth_layout) != VK_SUCCESS) {
    s.smooth_layout = VK_NULL_HANDLE;
    return refuse("smooth pipeline layout");
  }
  VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sampler_info.magFilter = VK_FILTER_LINEAR;
  sampler_info.minFilter = VK_FILTER_LINEAR;
  sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.maxLod = 0.0f;
  if (dfn.vkCreateSampler(device, &sampler_info, nullptr, &s.sampler) != VK_SUCCESS) {
    s.sampler = VK_NULL_HANDLE;
    return refuse("sampler");
  }
  s.ok = true;
  NdLog("water-warp: init ok (rotation re-projection of the kept water reflection; quest/water/water_warp_logic.h)");
  return true;
}

VkPipeline Gta4NativeGraphicsSystem::WaterWarpPipeline(VkFormat format, bool smooth) {
  WaterWarpState& s = *water_warp_;
  for (const auto& p : s.pipes)
    if (p.format == format && p.smooth == smooth) return p.pipeline;
  const ui::vulkan::VulkanDevice* const vd = s.device;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  VkShaderModule vs = gpu_labels::CreateShader(vd, fullscreen_cw_vs, sizeof(fullscreen_cw_vs), "GTA4/fullscreen_cw_vs");
  VkShaderModule ps =
      smooth ? gpu_labels::CreateShader(vd, quest_water_smooth_ps, sizeof(quest_water_smooth_ps),
                                        "GTA4/quest_water_smooth_ps")
             : gpu_labels::CreateShader(vd, quest_water_warp_ps, sizeof(quest_water_warp_ps), "GTA4/quest_water_warp_ps");
  VkPipeline pipeline = VK_NULL_HANDLE;
  if (vs && ps) {
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = ps;
    stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vertex_input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo input_assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport_state{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState attachment{};
    attachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &attachment;
    const VkDynamicState dynamic_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &format;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &rendering;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertex_input;
    info.pInputAssemblyState = &input_assembly;
    info.pViewportState = &viewport_state;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = smooth ? s.smooth_layout : s.layout;
    if (dfn.vkCreateGraphicsPipelines(device, native_pipeline_cache_, 1, &info, nullptr, &pipeline) != VK_SUCCESS)
      pipeline = VK_NULL_HANDLE;
  }
  if (vs) dfn.vkDestroyShaderModule(device, vs, nullptr);
  if (ps) dfn.vkDestroyShaderModule(device, ps, nullptr);
  if (pipeline) s.pipes.push_back({format, smooth, pipeline});
  return pipeline;
}

// The pristine / warped images at the texture's format and size (true: ready).
bool Gta4NativeGraphicsSystem::WaterWarpImages(VkFormat format, uint32_t width, uint32_t height) {
  WaterWarpState& s = *water_warp_;
  if (s.img.pristine && s.img.format == format && s.img.width == width && s.img.height == height) return true;
  if (s.img.pristine) s.retired.push_back({s.img, kWwRetireFrames});
  s.img = {};
  s.rule = {};  // (no pristine in the new images)
  const ui::vulkan::VulkanDevice* const vd = s.device;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  auto& im = s.img;
  im.format = format;
  im.width = width;
  im.height = height;
  const auto make = [&](VkImageUsageFlags usage, VkImage& image, VkDeviceMemory& memory, VkImageView& view) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {width, height, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!ui::vulkan::util::CreateDedicatedAllocationImage(vd, info, ui::vulkan::util::MemoryPurpose::kDeviceLocal,
                                                          image, memory))
      return false;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (dfn.vkCreateImageView(device, &vi, nullptr, &view) != VK_SUCCESS) {
      view = VK_NULL_HANDLE;
      return false;
    }
    return true;
  };
  // (TRANSFER_SRC: the WATER WARP SNAP restore copies the pristine capture back into the texture)
  bool ok = make(VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                 im.pristine, im.pristine_mem, im.pristine_view) &&
            make(VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, im.raw, im.raw_mem, im.raw_view) &&
            make(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, im.warped, im.warped_mem,
                 im.warped_view);
  if (ok) {
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3};
    VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool_info.maxSets = 2;
    pool_info.poolSizeCount = 1;
    pool_info.pPoolSizes = &size;
    ok = dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &im.pool) == VK_SUCCESS;
    if (!ok) im.pool = VK_NULL_HANDLE;
  }
  if (ok) {
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = im.pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &s.set_layout;
    ok = dfn.vkAllocateDescriptorSets(device, &alloc, &im.set) == VK_SUCCESS;
    alloc.pSetLayouts = &s.smooth_set_layout;
    ok = ok && dfn.vkAllocateDescriptorSets(device, &alloc, &im.smooth_set) == VK_SUCCESS;
  }
  if (ok) {
    VkDescriptorImageInfo image_info{s.sampler, im.pristine_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = im.set;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image_info;
    dfn.vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    write.dstSet = im.smooth_set;
    dfn.vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    image_info.imageView = im.raw_view;
    write.dstBinding = 1;
    dfn.vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    NdLog(fmt::format("water-warp: images {}x{} format {}", width, height, uint32_t(format)));
    return true;
  }
  WwDestroyImages(vd, im);  // (nothing recorded with them yet)
  return false;
}

void Gta4NativeGraphicsSystem::WaterWarpFrame(VkCommandBuffer command_buffer, bool rendering, bool interval_kept,
                                              bool water_off, bool has_water) {
  const int mode = quest_xr::WaterWarpMode();
  const bool on = (mode & 1) != 0;
  if (!on && !water_warp_) [[likely]] return;
  const WwProps& props = WwPollProps();  // (WATER WARP SNAP threshold, WATER DUMP request; cached 500 ms)
  if (!water_warp_) {
    water_warp_ = std::make_shared<WaterWarpState>();
    water_warp_->device = static_cast<ui::vulkan::VulkanProvider*>(provider_.get())->vulkan_device();
    water_warp_->window_start = std::chrono::steady_clock::now();
  }
  WaterWarpState& s = *water_warp_;
  const uint64_t t0 = NdNowNs();
  // retired image sets: destroyed once their last frame slot completed
  for (size_t i = 0; i < s.retired.size();) {
    if (s.retired[i].frames_left-- == 0) {
      WwDestroyImages(s.device, s.retired[i].img);
      s.retired[i] = s.retired.back();
      s.retired.pop_back();
    } else {
      ++i;
    }
  }
  const bool want_cam = on && !s.tripped;
  if (want_cam != s.cam_wanted) {
    quest_xr::WaterCameraWanted(want_cam);
    s.cam_wanted = want_cam;
  }
  ++s.frames;
  ++s.frame_serial;
  const auto& dfn = s.device->functions();
  // The water colour resolve of this frame (present on a refresh; on a kept frame the title may not even build it):
  // its destination is the texture the water samples (the reflection registry's kWater / kColor entry).
  bool refresh = false;
  for (size_t index = 0; index < current_frame_.size(); ++index) {
    const NativeCommand& pending = Cmd(index);
    if (pending.type != CommandType::kResolve || !pending.resolve_destination) continue;
    ResolveCommand resolve{};
    std::memcpy(&resolve, pending.bytes.data(), sizeof(resolve));
    const NativeReflectionTarget* registration = FindNativeReflectionTexture(
        reflection_resources_, pending.resolve_destination->handle, pending.resolve_destination->info.width + 1,
        pending.resolve_destination->info.height + 1);
    if (!registration || registration->family != ReflectionFamily::kWater ||
        registration->role != ReflectionRole::kColor || (resolve.flags & 7u) == 4u)
      continue;
    s.texture = pending.resolve_destination;
    refresh = !interval_kept && !water_off && has_water;
    break;
  }
  quest_water_warp::FrameIn in;
  in.on = on && !s.tripped;
  in.interval_kept = interval_kept && !water_off;
  in.refresh = refresh;
  in.has_water = has_water;
  // WATER DUMP: a new request value arms n frames (also with the warp off: the W0 arm)
  if (props.dump_value != s.dump_value) {
    s.dump_value = props.dump_value;
    if (props.dump_n) {
      s.dump_left = props.dump_n;
      s.dump_k = 0;
      s.dump_tag = props.dump_tag;
      s.last_info = "why=unknown (the frame before the request)";
      NdLog(fmt::format("water-warp: dump armed tag={} frames={} snap={:.2f}", s.dump_tag, s.dump_left, props.snap));
    }
  }
  const bool dumping = s.dump_left > 0;
  // the texture image (cache hit after its first resolve) and whether the transfers may touch it
  NativeTextureImage* texture = nullptr;
  if ((in.on || dumping) && s.texture && !rendering) {
    texture = GetOrCreateTextureImage(command_buffer, s.texture);
    if (texture && (texture->layout == VK_IMAGE_LAYOUT_UNDEFINED || !texture->resource.image ||
                    texture->samples != VK_SAMPLE_COUNT_1_BIT || texture->aspect != VK_IMAGE_ASPECT_COLOR_BIT ||
                    !(texture->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
                    !(texture->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) || !texture->width || !texture->height)) {
      ++s.refused_img;
      texture = nullptr;
    }
    if (texture && !(GetNativeFormatProperties(texture->format).optimalTilingFeatures &
                     VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)) {
      ++s.refused_fmt;
      texture = nullptr;
    }
  }
  if (in.on && rendering) ++s.refused_scope;
  if (dumping) WaterWarpDumpRecord(command_buffer, texture);  // (before this frame's copy / warp / restore)
  if (in.on && texture && !s.tried) WaterWarpInit();
  in.texture_ok = texture && s.ok && WaterWarpImages(texture->format, texture->width, texture->height);
  if (in.on) {
    float vi[16] = {}, p[16] = {};
    uint32_t flags = 0;
    const bool have = quest_xr::TaaFrameView(taa_present_id_, vi, p, &flags);
    const uint32_t cw = quest_water_warp::CamFrom(have && (flags & quest_xr::kTaaViewVi), vi,
                                                  have && (flags & quest_xr::kTaaViewP), p, &in.now);
    ++s.cam_why[cw < quest_water_warp::kCamWhyCount ? cw : 0];
  }
  const quest_water_warp::FrameOut out =
      quest_water_warp::Step(s.rule, in, uint32_t(mode >> 8) & 3u, 60.0, props.snap,
                             texture && texture->width ? texture->width : 320u,
                             texture && texture->height ? texture->height : 180u);
  ++s.why[out.why];
  if (out.why == quest_water_warp::kWarped || out.why == quest_water_warp::kSnapped) {
    s.shift_sum += std::min(out.shift_tex, 1e3);
    s.shift_max = std::max(s.shift_max, std::min(out.shift_tex, 1e3));
    ++s.shift_n;
  }
  if (s.dump_left > 0)  // (the next frame's WATER DUMP line describes this frame)
    s.last_info = fmt::format("why={} refresh={} kept={} water={} turn={:.4f} shift={:.3f} snap={:.2f} cubic={} restore={}",
                            quest_water_warp::WhyName(out.why), int(in.refresh), int(in.interval_kept),
                            int(in.has_water), out.turn_deg, std::min(out.shift_tex, 1e3), props.snap, int(props.cubic),
                            int(out.restore && in.texture_ok));
  if ((out.copy_pristine || out.warp || out.restore) && in.texture_ok) {
    auto& im = s.img;
    const uint32_t slot = active_frame_slot_ & 1u;
    dfn.vkCmdResetQueryPool(command_buffer, s.qp, slot * 2, 2);
    dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, s.qp, slot * 2);
    const VkImageLayout tl = texture->layout;
    constexpr VkAccessFlags kAnyRead = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT |
                                       VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
    constexpr VkAccessFlags kAnyWrite = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                                        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    const VkImageCopy region{{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                             {0, 0, 0}, {im.width, im.height, 1}};
    if (out.copy_pristine) {  // (1) texture -> pristine
      ++s.copies;
      const VkImageMemoryBarrier before[2] = {
          WwBarrier(texture->resource.image, tl, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kAnyWrite,
                    VK_ACCESS_TRANSFER_READ_BIT),
          WwBarrier(im.pristine, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
                    VK_ACCESS_TRANSFER_WRITE_BIT)};
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                               nullptr, 0, nullptr, 2, before);
      dfn.vkCmdCopyImage(command_buffer, texture->resource.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, im.pristine,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
      const VkImageMemoryBarrier after[2] = {
          WwBarrier(texture->resource.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, tl, 0, kAnyRead | kAnyWrite),
          WwBarrier(im.pristine, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT)};
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                               nullptr, 0, nullptr, 2, after);
      im.pristine_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    const VkPipeline pipeline = out.warp ? WaterWarpPipeline(im.format, false) : VK_NULL_HANDLE;
    if (out.warp && !pipeline) ++s.refused_fmt;
    if (out.warp && pipeline && im.pristine_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {  // (2)
      s.turn_sum += out.turn_deg;
      s.turn_max = std::max(s.turn_max, out.turn_deg);
      const VkImageMemoryBarrier to_target = WwBarrier(im.warped, VK_IMAGE_LAYOUT_UNDEFINED,
                                                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
                                                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_target);
      VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
      color.imageView = im.warped_view;
      color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
      color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      VkRenderingInfo rendering_info{VK_STRUCTURE_TYPE_RENDERING_INFO};
      rendering_info.renderArea = {{0, 0}, {im.width, im.height}};
      rendering_info.layerCount = 1;
      rendering_info.colorAttachmentCount = 1;
      rendering_info.pColorAttachments = &color;
      dfn.vkCmdBeginRendering(command_buffer, &rendering_info);
      const VkViewport viewport{0.0f, 0.0f, float(im.width), float(im.height), 0.0f, 1.0f};
      const VkRect2D scissor{{0, 0}, {im.width, im.height}};
      dfn.vkCmdSetViewport(command_buffer, 0, 1, &viewport);
      dfn.vkCmdSetScissor(command_buffer, 0, 1, &scissor);
      dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
      dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s.layout, 0, 1, &im.set, 0, nullptr);
      const quest_water_warp::Push push = quest_water_warp::BuildPush(out.h, im.width, im.height, props.cubic);
      dfn.vkCmdPushConstants(command_buffer, s.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
      dfn.vkCmdDraw(command_buffer, 3, 1, 0, 0);
      dfn.vkCmdEndRendering(command_buffer);
      const VkImageMemoryBarrier before[2] = {
          WwBarrier(im.warped, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
          WwBarrier(texture->resource.image, tl, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kAnyRead | kAnyWrite,
                    VK_ACCESS_TRANSFER_WRITE_BIT)};
      dfn.vkCmdPipelineBarrier(command_buffer,
                               VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                               VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, before);
      dfn.vkCmdCopyImage(command_buffer, im.warped, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, texture->resource.image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
      const VkImageMemoryBarrier after =
          WwBarrier(texture->resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, tl, VK_ACCESS_TRANSFER_WRITE_BIT,
                    kAnyRead | kAnyWrite);
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                               nullptr, 0, nullptr, 1, &after);
      // the content changed: the next refresh's resolve must write (no identical-resolve reuse)
      texture->identical_resolve.reset();
    }
    // WATER WARP SNAP: the texture held an earlier warp, this frame's turn is sub-texel: the pristine capture back into
    // the texture unchanged (an exact copy, no filtering)
    if (out.restore && im.pristine_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
      ++s.restores;
      const VkImageMemoryBarrier before[2] = {
          WwBarrier(im.pristine, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT),
          WwBarrier(texture->resource.image, tl, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kAnyRead | kAnyWrite,
                    VK_ACCESS_TRANSFER_WRITE_BIT)};
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                               nullptr, 0, nullptr, 2, before);
      dfn.vkCmdCopyImage(command_buffer, im.pristine, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, texture->resource.image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
      const VkImageMemoryBarrier after[2] = {
          WwBarrier(im.pristine, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT),
          WwBarrier(texture->resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, tl, VK_ACCESS_TRANSFER_WRITE_BIT,
                    kAnyRead | kAnyWrite)};
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                               nullptr, 0, nullptr, 2, after);
      texture->identical_resolve.reset();
    }
    dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2 + 1);
    s.ts_pending[slot] = true;
  }
  const uint64_t ns = NdNowNs() - t0;
  s.cpu_ns += ns;
  s.cpu_max_ns = std::max(s.cpu_max_ns, ns);
  const auto now = std::chrono::steady_clock::now();
  if (now - s.window_start >= std::chrono::seconds(5)) {
    const double secs = std::chrono::duration<double>(now - s.window_start).count();
    std::string why, cam;
    for (uint32_t i = 0; i < quest_water_warp::kWhyCount; ++i)
      if (s.why[i]) why += fmt::format("{}{}={}", why.empty() ? "" : " ", quest_water_warp::WhyName(i), s.why[i]);
    for (uint32_t i = 0; i < quest_water_warp::kCamWhyCount; ++i)
      if (s.cam_why[i]) cam += fmt::format("{}{}={}", cam.empty() ? "" : " ", quest_water_warp::CamWhyName(i), s.cam_why[i]);
    const uint64_t warped = s.why[quest_water_warp::kWarped];
    NdLog(fmt::format(
        "water-warp: on={} flip={} {:.1f}s frames={} warps/s={:.2f} copies/s={:.2f} [{}] cam[{}] turn_avg={:.2f} "
        "turn_max={:.2f} gpu_us avg={:.1f} max={:.1f} n={} lost={} cpu_us avg={:.1f} max={:.1f} "
        "refused img={} fmt={} scope={} tripped={} snap={:.2f} cubic={} restores/s={:.2f} shift_avg={:.3f} shift_max={:.3f} "
        "dump_refused={} smooth={:.2f}: {} raw {} alpha_avg={:.2f}",
        int(on), (mode >> 8) & 3, secs, s.frames, warped / secs, s.copies / secs, why, cam,
        warped ? s.turn_sum / double(warped) : 0.0, s.turn_max, s.gpu_n ? s.gpu_ns / 1e3 / double(s.gpu_n) : 0.0,
        s.gpu_max_ns / 1e3, s.gpu_n, s.ts_lost, s.frames ? s.cpu_ns / 1e3 / double(s.frames) : 0.0,
        s.cpu_max_ns / 1e3, s.refused_img, s.refused_fmt, s.refused_scope, int(s.tripped), props.snap, int(props.cubic),
        s.restores / secs, s.shift_n ? s.shift_sum / double(s.shift_n) : 0.0, s.shift_max, s.dump_refused, props.smooth, s.smooths,
        s.smooth_raw, s.smooths ? s.smooth_alpha / double(s.smooths) : 0.0));
    s.window_start = now;
    s.frames = s.copies = s.refused_fmt = s.refused_img = s.refused_scope = 0;
    s.cpu_ns = s.cpu_max_ns = s.gpu_ns = s.gpu_max_ns = s.gpu_n = s.ts_lost = 0;
    s.turn_sum = s.turn_max = 0;
    s.restores = s.shift_n = s.smooths = s.smooth_raw = 0;
    s.smooth_alpha = 0;
    s.shift_sum = s.shift_max = 0;
    for (auto& v : s.why) v = 0;
    for (auto& v : s.cam_why) v = 0;
  }
}

// WATER SMOOTH (quest/water/water_warp_logic.h SmoothStep): right after the refresh frame's resolve wrote the
// reflection texture and before the water reads it: texture -> raw, out = mix(history in `pristine` turned to this
// frame's rotation, raw, alpha) -> `warped`, `warped` -> texture and -> pristine (the next history = what the water
// shows).
void Gta4NativeGraphicsSystem::WaterSmoothAfterResolve(VkCommandBuffer command_buffer, const NativeCommand& command,
                                                       bool rendering, bool recorded) {
  WaterWarpState& s = *water_warp_;
  if (!s.rule.prev_refresh || !recorded || command.resolve_destination != s.texture) return;
  const WwProps& props = WwPollProps();
  const uint32_t slot = active_frame_slot_ & 1u;
  if (!(props.smooth > 0.0) || !s.ok || s.tripped || rendering || s.ts_pending[slot] || !s.img.pristine ||
      s.img.pristine_layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
    ++s.smooth_raw;
    return;
  }
  auto& im = s.img;
  NativeTextureImage* const texture = GetOrCreateTextureImage(command_buffer, s.texture);
  if (!texture || !texture->resource.image || texture->layout == VK_IMAGE_LAYOUT_UNDEFINED ||
      texture->samples != VK_SAMPLE_COUNT_1_BIT || texture->format != im.format || texture->width != im.width ||
      texture->height != im.height || !(texture->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
      !(texture->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
    ++s.smooth_raw;
    return;
  }
  const VkPipeline pipeline = WaterWarpPipeline(im.format, true);
  if (!pipeline) {
    ++s.smooth_raw;
    return;
  }
  const quest_water_warp::SmoothOut out = quest_water_warp::SmoothStep(
      s.rule, props.smooth, uint32_t(quest_xr::WaterWarpMode() >> 8) & 3u, im.width, im.height);
  if (!out.run) {
    ++s.smooth_raw;
    return;
  }
  ++s.smooths;
  s.smooth_alpha += out.alpha;
  const auto& dfn = s.device->functions();
  const VkImage image = texture->resource.image;
  const VkImageLayout tl = texture->layout;
  constexpr VkAccessFlags kAny = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT |
                                 VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                                 VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  const VkImageCopy region{{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                           {0, 0, 0}, {im.width, im.height, 1}};
  dfn.vkCmdResetQueryPool(command_buffer, s.qp, slot * 2, 2);
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, s.qp, slot * 2);
  {  // texture -> raw
    const VkImageMemoryBarrier before[2] = {
        WwBarrier(image, tl, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kAny, VK_ACCESS_TRANSFER_READ_BIT),
        WwBarrier(im.raw, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
                  VK_ACCESS_TRANSFER_WRITE_BIT)};
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                             nullptr, 0, nullptr, 2, before);
    dfn.vkCmdCopyImage(command_buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, im.raw,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    const VkImageMemoryBarrier after[2] = {
        WwBarrier(im.raw, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT),
        WwBarrier(im.warped, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT)};
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0,
                             nullptr, 0, nullptr, 2, after);
  }
  VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  color.imageView = im.warped_view;
  color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo rendering_info{VK_STRUCTURE_TYPE_RENDERING_INFO};
  rendering_info.renderArea = {{0, 0}, {im.width, im.height}};
  rendering_info.layerCount = 1;
  rendering_info.colorAttachmentCount = 1;
  rendering_info.pColorAttachments = &color;
  dfn.vkCmdBeginRendering(command_buffer, &rendering_info);
  const VkViewport viewport{0.0f, 0.0f, float(im.width), float(im.height), 0.0f, 1.0f};
  const VkRect2D scissor{{0, 0}, {im.width, im.height}};
  dfn.vkCmdSetViewport(command_buffer, 0, 1, &viewport);
  dfn.vkCmdSetScissor(command_buffer, 0, 1, &scissor);
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s.smooth_layout, 0, 1, &im.smooth_set, 0,
                              nullptr);
  const quest_water_warp::SmoothPush push{quest_water_warp::BuildPush(out.h, im.width, im.height, out.resample),
                                          {float(out.alpha), 0.0f, 0.0f, 0.0f}};
  dfn.vkCmdPushConstants(command_buffer, s.smooth_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
  dfn.vkCmdDraw(command_buffer, 3, 1, 0, 0);
  dfn.vkCmdEndRendering(command_buffer);
  {  // the result -> texture and -> pristine
    const VkImageMemoryBarrier before[3] = {
        WwBarrier(im.warped, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
        WwBarrier(image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT),
        WwBarrier(im.pristine, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT)};
    dfn.vkCmdPipelineBarrier(command_buffer,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                 VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 3, before);
    for (const VkImage to : {image, im.pristine})
      dfn.vkCmdCopyImage(command_buffer, im.warped, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    const VkImageMemoryBarrier after[2] = {
        WwBarrier(image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, tl, VK_ACCESS_TRANSFER_WRITE_BIT, kAny),
        WwBarrier(im.pristine, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT)};
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                             nullptr, 0, nullptr, 2, after);
  }
  texture->identical_resolve.reset();  // (the content changed: the next refresh's resolve must write)
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2 + 1);
  s.ts_pending[slot] = true;
  // the next title draw binds everything again (our pipeline / set replaced the bound ones)
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
}

// WATER DUMP: record the copy of the texture (as the previous frame showed it) into this slot's readback buffer;
// written to the files when the slot completes (WaterWarpOnSlotCompleted). Recorder thread, outside scopes.
void Gta4NativeGraphicsSystem::WaterWarpDumpRecord(VkCommandBuffer command_buffer, NativeTextureImage* texture) {
  WaterWarpState& s = *water_warp_;
  const uint32_t slot = active_frame_slot_ & 1u;
  auto& d = s.dump[slot];
  if (!texture || texture->format != VK_FORMAT_R16G16B16A16_SFLOAT || d.pending) {
    ++s.dump_refused;
    return;
  }
  const ui::vulkan::VulkanDevice* const vd = s.device;
  const auto& dfn = vd->functions();
  const VkDeviceSize bytes = VkDeviceSize(texture->width) * texture->height * 8;
  if (d.bytes != bytes) {
    if (d.buf) dfn.vkDestroyBuffer(vd->device(), d.buf, nullptr);
    if (d.mem) dfn.vkFreeMemory(vd->device(), d.mem, nullptr);
    d.buf = VK_NULL_HANDLE;
    d.mem = VK_NULL_HANDLE;
    d.map = nullptr;
    d.bytes = 0;
    if (!ui::vulkan::util::CreateDedicatedAllocationBuffer(vd, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                           ui::vulkan::util::MemoryPurpose::kReadback, d.buf, d.mem,
                                                           &d.mem_type, &d.mem_size)) {
      d.buf = VK_NULL_HANDLE;
      d.mem = VK_NULL_HANDLE;
      ++s.dump_refused;
      return;
    }
    void* mapping = nullptr;
    if (dfn.vkMapMemory(vd->device(), d.mem, 0, VK_WHOLE_SIZE, 0, &mapping) != VK_SUCCESS || !mapping) {
      dfn.vkDestroyBuffer(vd->device(), d.buf, nullptr);
      dfn.vkFreeMemory(vd->device(), d.mem, nullptr);
      d.buf = VK_NULL_HANDLE;
      d.mem = VK_NULL_HANDLE;
      ++s.dump_refused;
      return;
    }
    d.map = static_cast<uint8_t*>(mapping);
    d.coherent = (vd->memory_types().host_coherent & (1u << d.mem_type)) != 0;
    d.bytes = bytes;
  }
  const VkImageLayout tl = texture->layout;
  constexpr VkAccessFlags kAny = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT |
                                 VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                                 VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  const VkImageMemoryBarrier before =
      WwBarrier(texture->resource.image, tl, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kAny, VK_ACCESS_TRANSFER_READ_BIT);
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                           nullptr, 0, nullptr, 1, &before);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {texture->width, texture->height, 1};
  dfn.vkCmdCopyImageToBuffer(command_buffer, texture->resource.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, d.buf, 1,
                             &region);
  const VkImageMemoryBarrier after =
      WwBarrier(texture->resource.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, tl, VK_ACCESS_TRANSFER_READ_BIT, kAny);
  VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  host.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  host.buffer = d.buf;
  host.size = VK_WHOLE_SIZE;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &host, 1,
                           &after);
  d.pending = true;
  d.width = texture->width;
  d.height = texture->height;
  d.path = fmt::format("/sdcard/Android/data/io.github.gta4.quest/files/water_dump_{}_{}", s.dump_tag, s.dump_k);
  d.meta = fmt::format("k={} f={} {}", s.dump_k, s.frame_serial - 1, s.last_info);  // the previous frame: what it did with the texture
  ++s.dump_k;
  --s.dump_left;
}

void Gta4NativeGraphicsSystem::WaterWarpOnSlotCompleted(uint32_t slot) {
  if (!water_warp_ || slot >= 2) [[likely]] return;
  WaterWarpState& s = *water_warp_;
  if (auto& d = s.dump[slot]; d.pending && s.device) [[unlikely]] {  // WATER DUMP: the readback -> files
    d.pending = false;
    if (!d.coherent) {
      VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
      range.memory = d.mem;
      range.size = VK_WHOLE_SIZE;
      s.device->functions().vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
    }
    bool ok = false;
    if (FILE* f = std::fopen((d.path + ".pfm").c_str(), "wb")) {
      std::fprintf(f, "PF\n%u %u\n-1.0\n", d.width, d.height);
      std::vector<float> row(size_t(d.width) * 3);
      ok = true;
      for (uint32_t y = d.height; y-- > 0 && ok;) {  // PFM: bottom row first
        const uint16_t* src = reinterpret_cast<const uint16_t*>(d.map + size_t(y) * d.width * 8);
        for (uint32_t x = 0; x < d.width; ++x)
          for (int c = 0; c < 3; ++c) row[size_t(x) * 3 + c] = WwHalf(src[size_t(x) * 4 + c]);
        ok = std::fwrite(row.data(), sizeof(float), row.size(), f) == row.size();
      }
      std::fclose(f);
    }
    const std::string list =
        fmt::format("/sdcard/Android/data/io.github.gta4.quest/files/water_dump_{}.txt", s.dump_tag);
    if (FILE* f = std::fopen(list.c_str(), "ab")) {
      std::fprintf(f, "%s file=%s.pfm ok=%d\n", d.meta.c_str(), d.path.c_str(), int(ok));
      std::fclose(f);
    }
    if (!s.dump_left && !s.dump[slot ^ 1u].pending)
      NdLog(fmt::format("water-warp: dump done tag={} frames={} ({})", s.dump_tag, s.dump_k, list));
  }
  if (!s.ts_pending[slot] || !s.qp || !s.device) return;
  s.ts_pending[slot] = false;
  uint64_t ts[2] = {};
  if (s.device->functions().vkGetQueryPoolResults(s.device->device(), s.qp, slot * 2, 2, sizeof(ts), ts,
                                                  sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
    ++s.ts_lost;
    return;
  }
  const uint64_t ns = uint64_t(double((ts[1] - ts[0]) & s.mask) * s.tick_ns);
  s.gpu_ns += ns;
  s.gpu_max_ns = std::max(s.gpu_max_ns, ns);
  ++s.gpu_n;
  if (ns > kWwTripNs && !s.tripped) {
    s.tripped = true;
    NdLog(fmt::format("water-warp: TRIP gpu {:.0f} us > {:.0f} us: the warp is off for the session", ns / 1e3,
                      kWwTripNs / 1e3));
  }
}

void Gta4NativeGraphicsSystem::WaterWarpRelease() {
  if (!water_warp_) return;
  WaterWarpState& s = *water_warp_;
  if (s.cam_wanted) quest_xr::WaterCameraWanted(false);
  if (s.device) {
    const auto& dfn = s.device->functions();
    const VkDevice device = s.device->device();
    WwDestroyImages(s.device, s.img);
    for (auto& r : s.retired) WwDestroyImages(s.device, r.img);
    for (auto& d : s.dump) {  // WATER DUMP readback buffers
      if (d.buf) dfn.vkDestroyBuffer(device, d.buf, nullptr);
      if (d.mem) dfn.vkFreeMemory(device, d.mem, nullptr);
      d = {};
    }
    for (const auto& p : s.pipes)
      if (p.pipeline) dfn.vkDestroyPipeline(device, p.pipeline, nullptr);
    if (s.layout) dfn.vkDestroyPipelineLayout(device, s.layout, nullptr);
    if (s.smooth_layout) dfn.vkDestroyPipelineLayout(device, s.smooth_layout, nullptr);
    if (s.smooth_set_layout) dfn.vkDestroyDescriptorSetLayout(device, s.smooth_set_layout, nullptr);
    if (s.set_layout) dfn.vkDestroyDescriptorSetLayout(device, s.set_layout, nullptr);
    if (s.sampler) dfn.vkDestroySampler(device, s.sampler, nullptr);
    if (s.qp) dfn.vkDestroyQueryPool(device, s.qp, nullptr);
  }
  water_warp_.reset();
}
