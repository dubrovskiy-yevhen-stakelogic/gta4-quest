// FP16 probe: the cvar, the GPU objects and the hooks of TaaFrameStart / TaaAtCommand / TaaOnSlotCompleted /
// TaaRelease. Included by quest/deferred/nd_taa.inc right after nd_taa_full_v.inc (inside
// rex::graphics::gta4_native); the pure part is nd_taa_fp16_logic.h (the modes, the eligibility, the comparator's
// words, the verdicts, the line).
//
// PGO (quest/ndp/tests/c0_pgo_check.py): every hook is an UNCONDITIONAL call of a [[gnu::noinline]] noexcept function
// (no branch, no select, no invoke edge in the renderer's functions); every decision is inside these functions. The
// state is NOT a member of TaaState: a TaaState member (even this POD) changed TaaState's constructor CFG hash (its
// default member initializers add array-init edges; PGO gen: CHANGED TaaStateC2Ev). It is one constinit
// namespace-scope object g_taa_fp16 (constant-initialized: no static-initializer code, no guard); one TaaState per
// process (the graphics system's taa_), TaaFp16Release puts it back to its initial value.
//
// Mode 0 (default) creates nothing: TaaFp16Real / TaaFp16Shadow return the pipeline they were given, TaaFp16Compare
// and TaaFp16OnSlotCompleted return at once, TaaFp16Report prints nothing.

REXCVAR_DEFINE_UINT32(gta4_quest_fp16_probe, 0, "GTA IV/Graphics/Native Renderer",
                      "FP16 probe (research, NOT the same values): B = the plain "
                      "FULL TAA module with its colour segment in float16_t. 0 = off (default, nothing created). 1 = B "
                      "is the real FULL resolve of an eligible key (the default 35 is; the price arm). 2 = on O-FULL "
                      "oracle frames (gta4_quest_taa_full_oracle N, gta4_quest_taa_full_trip 0) B fills the shadow set "
                      "and the comparator measures it against the real images ('taa-fp16 ...' lines; the O-FULL lines "
                      "say FAIL there, expected). 3 = the A/A control (the shadow run stays A; the comparator must find "
                      "nothing). 4 = the negative control (B + 8 codes in a 64 x 64 square of the shadow set). Needs "
                      "shaderFloat16. setprop debug.gta4.fp16_probe overrides")
    .range(0, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {

inline constexpr uint32_t kTaaFp16Pipes = 8;  // (key, neg) pairs a launch may meet: 35 / 35 | 2048, each +- neg

struct TaaFp16Gpu {
  const ui::vulkan::VulkanDevice* device = nullptr;
  // switches
  int prop = -1;
  uint32_t prop_tick = 0, mode = 0, mode_prev = 0;
  // objects (created on the first frame that needs B or the comparator; a failure is latched for the launch)
  bool tried = false, ok = false, failed = false, feature = false;
  VkShaderModule cs_b = VK_NULL_HANDLE, cs_cmp = VK_NULL_HANDLE;
  VkPipeline cmp_pipe = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet sets[2][2] = {};  // [frame slot][eye]: the comparator (the O-FULL compare set layout)
  uint32_t pkey[kTaaFp16Pipes] = {};
  VkPipeline pipe[kTaaFp16Pipes] = {};
  uint32_t npipe = 0;
  bool stats_done = false;
  VkBuffer buf = VK_NULL_HANDLE;
  VkDeviceMemory mem = VK_NULL_HANDLE;
  uint8_t* map = nullptr;
  uint32_t mem_type = UINT32_MAX, stride = 0;
  VkDeviceSize mem_size = 0;
  bool coherent = false;
  // this frame: TaaFp16Shadow armed the comparator (consumed by TaaFp16Compare of the same frame)
  bool armed = false;
  uint32_t armed_mode = 0, armed_key = 0;
  // per slot: the eyes compared, what was compared, where
  uint8_t pending[2] = {};
  uint32_t pmode[2] = {}, pkey_cmp[2] = {}, pox[2] = {}, poy[2] = {}, pew[2] = {}, peh[2] = {};
  uint32_t pwin[2][2][4] = {};  // [slot][eye]: win_min x, y, win_max x, y
  // counters: 5 s window / launch
  uint64_t real_frames = 0, real_launch = 0, shadow_frames = 0, shadow_launch = 0, stale = 0;
  uint64_t refused[kNdTaaHpRCount] = {}, refused_launch[kNdTaaHpRCount] = {};
  NdTaaHpTotals win, launch;
};

constinit TaaFp16Gpu g_taa_fp16{};  // (see the PGO note at the top)

uint32_t TaaFp16Fnv(const uint32_t* w, size_t bytes) {
  uint32_t h = 0x811C9DC5u;
  for (size_t i = 0; i < bytes / 4; ++i)
    for (uint32_t k = 0; k < 4; ++k) {
      h ^= (w[i] >> (8 * k)) & 0xFFu;
      h *= 0x01000193u;
    }
  return h;
}

void TaaFp16Count(TaaFp16Gpu& g, uint32_t why) {
  if (why >= kNdTaaHpRCount) return;
  ++g.refused[why];
  ++g.refused_launch[why];
}

// Init once per launch (modules, the comparator's pipeline / pool / sets / readback buffer). Needs the FULL variant
// objects (fv.ok: its compare set layout and pipeline layout).
bool TaaFp16Init(TaaFp16Gpu& g, TaaFullVGpu& fv) {
  if (g.tried) return g.ok;
  if (!g.device || !fv.ok) return false;  // (not latched: the FULL objects come first)
  g.tried = true;
  const ui::vulkan::VulkanDevice* vd = g.device;
  g.feature = vd->properties().shaderFloat16;
  NdLog(fmt::format("taa-fp16: modules A=0x{:08x} ({} words, kNdTaaFullVPlainCsSpv) B=0x{:08x} ({} words) cmp=0x{:08x} "
                    "({} words) spv_valid={} shaderFloat16={}",
                    TaaFp16Fnv(::quest_nd::kNdTaaFullVPlainCsSpv, sizeof(::quest_nd::kNdTaaFullVPlainCsSpv)),
                    sizeof(::quest_nd::kNdTaaFullVPlainCsSpv) / 4,
                    TaaFp16Fnv(::quest_nd::kNdTaaFp16CsSpv, sizeof(::quest_nd::kNdTaaFp16CsSpv)),
                    sizeof(::quest_nd::kNdTaaFp16CsSpv) / 4,
                    TaaFp16Fnv(::quest_nd::kNdTaaFp16CmpCsSpv, sizeof(::quest_nd::kNdTaaFp16CmpCsSpv)),
                    sizeof(::quest_nd::kNdTaaFp16CmpCsSpv) / 4, ::quest_nd::kNdTaaFp16SpvValid ? 1 : 0,
                    g.feature ? 1 : 0));
  if (!::quest_nd::kNdTaaFp16SpvValid || !g.feature) {
    NdLog(fmt::format("taa-fp16: REFUSED for this launch ({}): A runs everywhere",
                      !::quest_nd::kNdTaaFp16SpvValid ? "spv" : "feature: no shaderFloat16"));
    return false;
  }
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  const auto fail = [&](const char* why) {
    g.failed = true;
    NdLog(fmt::format("taa-fp16: {} FAILED (refused gpu for this launch: A runs everywhere)", why));
    return false;
  };
  g.cs_b = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaFp16CsSpv, sizeof(::quest_nd::kNdTaaFp16CsSpv));
  if (!g.cs_b) return fail("B shader module");
  g.cs_cmp =
      ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaFp16CmpCsSpv, sizeof(::quest_nd::kNdTaaFp16CmpCsSpv));
  if (!g.cs_cmp) return fail("comparator shader module");
  VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  info.stage.module = g.cs_cmp;
  info.stage.pName = "main";
  info.layout = fv.cmp_layout;  // (the O-FULL compare's layout: 6 storage images + the words, 16-byte push)
  if (QuestNdCreateCompute(dfn.vkCreateComputePipelines, device, &info, &g.cmp_pipe) != VK_SUCCESS) {
    g.cmp_pipe = VK_NULL_HANDLE;
    return fail("comparator pipeline");
  }
  const std::array<VkDescriptorPoolSize, 2> sizes{
      {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4 * 6}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4}}};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 4;
  pool_info.poolSizeCount = uint32_t(sizes.size());
  pool_info.pPoolSizes = sizes.data();
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &g.pool) != VK_SUCCESS) {
    g.pool = VK_NULL_HANDLE;
    return fail("descriptor pool");
  }
  const VkDescriptorSetLayout layouts[4] = {fv.cmp_set_layout, fv.cmp_set_layout, fv.cmp_set_layout,
                                            fv.cmp_set_layout};
  VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  allocate.descriptorPool = g.pool;
  allocate.descriptorSetCount = 4;
  allocate.pSetLayouts = layouts;
  if (dfn.vkAllocateDescriptorSets(device, &allocate, &g.sets[0][0]) != VK_SUCCESS) return fail("descriptor sets");
  g.stride = NdTaaHpStride(vd->properties().minStorageBufferOffsetAlignment);
  const VkDeviceSize bytes = VkDeviceSize(g.stride) * kNdTaaHpBlocks;
  if (!ui::vulkan::util::CreateDedicatedAllocationBuffer(vd, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                                         ui::vulkan::util::MemoryPurpose::kReadback, g.buf, g.mem,
                                                         &g.mem_type, &g.mem_size)) {
    g.buf = VK_NULL_HANDLE;
    g.mem = VK_NULL_HANDLE;
    return fail("readback buffer");
  }
  void* mapping = nullptr;
  if (dfn.vkMapMemory(device, g.mem, 0, VK_WHOLE_SIZE, 0, &mapping) != VK_SUCCESS || !mapping)
    return fail("readback mapping");
  g.map = static_cast<uint8_t*>(mapping);
  g.coherent = (vd->memory_types().host_coherent & (1u << g.mem_type)) != 0;
  std::memset(g.map, 0, size_t(bytes));
  if (!g.coherent) ui::vulkan::util::FlushMappedMemoryRange(vd, g.mem, g.mem_type, 0, g.mem_size);
  // binding 6 of each (slot, eye) set: its block (static); 0..5 are copied from the O-FULL compare set per frame
  std::array<VkDescriptorBufferInfo, 4> bi{};
  std::array<VkWriteDescriptorSet, 4> w{};
  for (uint32_t k = 0; k < 4; ++k) {
    bi[k] = {g.buf, VkDeviceSize(k) * g.stride, VkDeviceSize(kNdTaaHpWords) * 4};
    w[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[k].dstSet = g.sets[k / 2][k % 2];
    w[k].dstBinding = 6;
    w[k].descriptorCount = 1;
    w[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w[k].pBufferInfo = &bi[k];
  }
  dfn.vkUpdateDescriptorSets(device, uint32_t(w.size()), w.data(), 0, nullptr);
  g.ok = true;
  NdLog(fmt::format("taa-fp16: ready (B + comparator; readback {} B, stride {}, coherent {})", uint64_t(bytes),
                    g.stride, g.coherent ? 1 : 0));
  return true;
}

// A compute pipeline of the FULL variant layout for key (normalized mask | kNdTaaFvNeg): the same specialization data
// as TaaFullVPipeline (ids 0..5, 10, 11); B adds id 13 (kHpNeg). flags: VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR
// for the statistics copies.
VkPipeline TaaFp16MakePipe(const TaaFp16Gpu& g, const TaaFullVGpu& fv, VkShaderModule module, uint32_t key, bool b,
                           bool neg, VkPipelineCreateFlags flags) {
  const NdTaaFullVSpec s = NdTaaFullVSpecOf(key);
  VkSpecializationMapEntry entries[kNdTaaFvSpecBools + 3];
  uint32_t data[kNdTaaFvSpecBools + 3];
  for (uint32_t i = 0; i < kNdTaaFvSpecBools; ++i) {
    entries[i] = {i, i * 4u, 4u};
    data[i] = s.b[i] ? VK_TRUE : VK_FALSE;
  }
  entries[kNdTaaFvSpecBools] = {kNdTaaFvSpecLocalX, kNdTaaFvSpecBools * 4u, 4u};
  entries[kNdTaaFvSpecBools + 1] = {kNdTaaFvSpecLocalY, (kNdTaaFvSpecBools + 1) * 4u, 4u};
  entries[kNdTaaFvSpecBools + 2] = {kNdTaaHpSpecNeg, (kNdTaaFvSpecBools + 2) * 4u, 4u};
  data[kNdTaaFvSpecBools] = s.local_x;
  data[kNdTaaFvSpecBools + 1] = s.local_y;
  data[kNdTaaFvSpecBools + 2] = neg ? VK_TRUE : VK_FALSE;
  const VkSpecializationInfo spec{kNdTaaFvSpecBools + (b ? 3u : 2u), entries, sizeof(data), data};
  VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  info.flags = flags;
  info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  info.stage.module = module;
  info.stage.pName = "main";
  info.stage.pSpecializationInfo = &spec;
  info.layout = fv.layout;
  VkPipeline p = VK_NULL_HANDLE;
  // (no pipeline cache: B is a research module, kept out of the persistent cache)
  if (QuestNdCreateCompute(g.device->functions().vkCreateComputePipelines, g.device->device(), &info, &p) !=
      VK_SUCCESS)
    return VK_NULL_HANDLE;
  return p;
}

// The driver's statistics of A and B of the same key (VK_KHR_pipeline_executable_properties; capture copies, destroyed
// at once): instruction counts, registers, waves - the static half of "is the pass ALU-bound" on the device.
std::string TaaFp16Describe(const ui::vulkan::VulkanDevice* vd, VkPipeline p) {
  const auto& ifn = vd->vulkan_instance()->functions();
  const auto props = reinterpret_cast<PFN_vkGetPipelineExecutablePropertiesKHR>(
      ifn.vkGetDeviceProcAddr(vd->device(), "vkGetPipelineExecutablePropertiesKHR"));
  const auto stats = reinterpret_cast<PFN_vkGetPipelineExecutableStatisticsKHR>(
      ifn.vkGetDeviceProcAddr(vd->device(), "vkGetPipelineExecutableStatisticsKHR"));
  if (!props || !stats || !p) return "n/a";
  VkPipelineInfoKHR info{VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR};
  info.pipeline = p;
  uint32_t count = 0;
  if (props(vd->device(), &info, &count, nullptr) != VK_SUCCESS || !count) return "no-executables";
  std::vector<VkPipelineExecutablePropertiesKHR> ex(count, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR});
  props(vd->device(), &info, &count, ex.data());
  std::string out;
  for (uint32_t i = 0; i < count; ++i) {
    VkPipelineExecutableInfoKHR e{VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR};
    e.pipeline = p;
    e.executableIndex = i;
    uint32_t n = 0;
    stats(vd->device(), &e, &n, nullptr);
    std::vector<VkPipelineExecutableStatisticKHR> st(n, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR});
    stats(vd->device(), &e, &n, st.data());
    out += fmt::format("[{} sg={}:", ex[i].name, ex[i].subgroupSize);
    for (const auto& x : st) {
      switch (x.format) {
        case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR:
          out += fmt::format(" {}={}", x.name, x.value.b32 ? 1 : 0);
          break;
        case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR:
          out += fmt::format(" {}={}", x.name, x.value.i64);
          break;
        case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR:
          out += fmt::format(" {}={}", x.name, x.value.u64);
          break;
        case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_FLOAT64_KHR:
          out += fmt::format(" {}={:.4g}", x.name, x.value.f64);
          break;
        default:
          break;
      }
    }
    out += "]";
  }
  return out;
}
void TaaFp16Stats(TaaFp16Gpu& g, const TaaFullVGpu& fv, uint32_t key) {
  if (g.stats_done) return;
  g.stats_done = true;
  if (!g.device->pipeline_statistics_enabled()) {
    NdLog("taa-fp16: driver stats n/a (pipelineExecutableInfo not enabled)");
    return;
  }
  const uint32_t module_a = NdTaaFullVModule(key & kNdTaaFvMax);
  const VkPipeline a = TaaFp16MakePipe(g, fv, fv.cs[module_a], key, false, false,
                                       VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR);
  const VkPipeline b = TaaFp16MakePipe(g, fv, g.cs_b, key, true, false, VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR);
  NdLog(fmt::format("taa-fp16: driver stats key={} A {}", key, TaaFp16Describe(g.device, a)));
  NdLog(fmt::format("taa-fp16: driver stats key={} B {}", key, TaaFp16Describe(g.device, b)));
  const auto& dfn = g.device->functions();
  if (a) dfn.vkDestroyPipeline(g.device->device(), a, nullptr);
  if (b) dfn.vkDestroyPipeline(g.device->device(), b, nullptr);
}

// B of a key (with / without the negative control), created on first use; null = refused (counted by the caller).
VkPipeline TaaFp16Pipe(TaaFp16Gpu& g, TaaFullVGpu& fv, uint32_t key, bool neg) {
  const uint32_t id = key | (neg ? (1u << kNdTaaHpSpecNeg) : 0u);
  for (uint32_t i = 0; i < g.npipe; ++i)
    if (g.pkey[i] == id) return g.pipe[i];
  if (g.npipe >= kTaaFp16Pipes) return VK_NULL_HANDLE;
  const VkPipeline p = TaaFp16MakePipe(g, fv, g.cs_b, key, true, neg, 0);
  g.pkey[g.npipe] = id;
  g.pipe[g.npipe] = p;
  ++g.npipe;
  NdLog(fmt::format("taa-fp16: B pipeline key={} neg={} {}", key, neg ? 1 : 0, p ? "ready" : "FAILED (refused gpu)"));
  if (p) TaaFp16Stats(g, fv, key);
  return p;
}

}  // namespace

// ---- the hooks (unconditional calls; see the PGO note at the top) --------------------------------------------------
namespace {

// TaaFrameStart: the switch (the prop every 64th frame), the mode-change line; the comparator disarmed. A change into or
// out of mode 1 (the real resolve A <-> B) resets both eyes' FULL history (views[e].valid, counted resets[e][mode]):
// each arm starts from a fresh history, as at a TAA family switch (the shadow modes never touch the real history).
[[gnu::noinline]] void TaaFp16FrameStart(TaaFp16Gpu& g, const ui::vulkan::VulkanDevice* vd, NdTaaView* views,
                                         std::array<uint64_t, kNdTaaResetCount>* resets) noexcept {
  g.device = vd;
  g.armed = false;
#if REX_PLATFORM_ANDROID
  if ((g.prop_tick++ & 63u) == 0) {
    char text[PROP_VALUE_MAX] = {};
    g.prop = __system_property_get("debug.gta4.fp16_probe", text) > 0 && text[0]
                 ? std::clamp(std::atoi(text), 0, int(kNdTaaHpModeMax))
                 : -1;
  }
#endif
  g.mode = g.prop >= 0 ? uint32_t(g.prop) : std::min<uint32_t>(REXCVAR_GET(gta4_quest_fp16_probe), kNdTaaHpModeMax);
  if (g.mode != g.mode_prev) {
    NdLog(fmt::format("taa-fp16: mode {} -> {} ({})", NdTaaHpModeName(g.mode_prev), NdTaaHpModeName(g.mode),
                      g.mode == kNdTaaHpReal     ? "B is the real FULL resolve of an eligible key"
                      : NdTaaHpShadowMode(g.mode) ? "O-FULL oracle frames: shadow run + comparator; the picture is A"
                                                  : "A everywhere"));
    if ((g.mode == kNdTaaHpReal) != (g.mode_prev == kNdTaaHpReal)) {
      for (uint32_t e = 0; e < 2; ++e) {
        if (views[e].valid) ++resets[e][kNdTaaResetMode];
        views[e].valid = false;
      }
      NdLog("taa-fp16: FULL history reset (the real resolve switched between A and B)");
    }
    g.mode_prev = g.mode;
  }
}

// TaaAtCommand, after the FULL plan: mode 1 swaps the real pipeline of an eligible key for B (vrun = the normalized
// mask the real dispatch runs, 0 = today's module / diag / an oracle frame). Returns the pipeline to bind.
[[gnu::noinline]] VkPipeline TaaFp16Real(TaaFp16Gpu& g, TaaFullVGpu& fv, VkPipeline vpipe, uint32_t vrun) noexcept {
  if (g.mode != kNdTaaHpReal) return vpipe;
  if (!vpipe || !vrun) {
    TaaFp16Count(g, kNdTaaHpRKey);
    return vpipe;
  }
  TaaFp16Init(g, fv);
  const uint32_t why = NdTaaHpRefuse(::quest_nd::kNdTaaFp16SpvValid, g.feature, g.failed || !g.ok, vrun);
  if (why < kNdTaaHpRCount) {
    TaaFp16Count(g, why);
    return vpipe;
  }
  const VkPipeline b = TaaFp16Pipe(g, fv, vrun, false);
  if (!b) {
    TaaFp16Count(g, kNdTaaHpRGpu);
    return vpipe;
  }
  ++g.real_frames;
  ++g.real_launch;
  return b;
}

// TaaAtCommand, after the FULL plan: modes 2 / 4 swap the O-FULL shadow pipeline of an eligible key for B (4: with the
// negative control); 3 keeps A. Arms the comparator for this frame. Returns the pipeline the shadow run binds.
[[gnu::noinline]] VkPipeline TaaFp16Shadow(TaaFp16Gpu& g, TaaFullVGpu& fv, VkPipeline opipe, bool oracle,
                                           uint32_t okey) noexcept {
  g.armed = false;
  if (!NdTaaHpShadowMode(g.mode) || !oracle || !opipe) return opipe;
  TaaFp16Init(g, fv);
  const uint32_t why = NdTaaHpRefuse(::quest_nd::kNdTaaFp16SpvValid, g.feature, g.failed || !g.ok, okey);
  if (why < kNdTaaHpRCount) {
    TaaFp16Count(g, why);
    return opipe;
  }
  VkPipeline p = opipe;
  if (g.mode != kNdTaaHpAA) {
    p = TaaFp16Pipe(g, fv, okey, g.mode == kNdTaaHpNeg);
    if (!p) {
      TaaFp16Count(g, kNdTaaHpRGpu);
      return opipe;
    }
  }
  g.armed = true;
  g.armed_mode = g.mode;
  g.armed_key = okey;
  ++g.shadow_frames;
  ++g.shadow_launch;
  return p;
}

// TaaAtCommand, after the O-FULL block (the shadow run and the O-FULL compare are recorded; their images are in
// GENERAL and the shader-write -> read barrier is recorded): the comparator per eye over O-FULL's extent, into this
// slot's blocks (read at TaaOnSlotCompleted). Bindings 0..5 are copied from the O-FULL compare set of the same
// (slot, eye) - the real display / history / history depth and the shadow set - written this frame.
[[gnu::noinline]] void TaaFp16Compare(TaaFp16Gpu& g, const TaaFullVGpu& fv, VkCommandBuffer cb, bool oracle,
                                      uint32_t slot, uint32_t eyes, const NdTaaResolvePush* push, int32_t x0,
                                      int32_t y0, uint32_t rw, uint32_t rh, uint32_t width, uint32_t height) noexcept {
  if (!g.armed) return;
  g.armed = false;
  if (!oracle || !g.ok || slot >= 2 || !eyes || eyes > 2) return;
  const auto& dfn = g.device->functions();
  const VkDevice device = g.device->device();
  if (g.pending[slot]) {  // (a slot never read: its words dropped)
    std::memset(g.map + size_t(slot) * 2 * g.stride, 0, size_t(g.stride) * 2);
    if (!g.coherent) ui::vulkan::util::FlushMappedMemoryRange(g.device, g.mem, g.mem_type, 0, g.mem_size);
    g.pending[slot] = 0;
    ++g.stale;
  }
  std::array<VkCopyDescriptorSet, 12> copies{};
  for (uint32_t e = 0; e < eyes; ++e)
    for (uint32_t i = 0; i < 6; ++i) {
      VkCopyDescriptorSet& c = copies[e * 6 + i];
      c.sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET;
      c.srcSet = fv.csets[slot][e];
      c.srcBinding = i;
      c.dstSet = g.sets[slot][e];
      c.dstBinding = i;
      c.descriptorCount = 1;
    }
  dfn.vkUpdateDescriptorSets(device, 0, nullptr, eyes * 6, copies.data());
  const NdTaaOracleExt oext = NdTaaOracleExtent(uint32_t(x0), uint32_t(y0), rw, rh, width, height);
  dfn.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g.cmp_pipe);
  for (uint32_t e = 0; e < eyes; ++e) {
    const uint32_t cp[4] = {NdTaaPack(uint32_t(x0), uint32_t(y0)), NdTaaPack(oext.w, oext.h), push[e].win_min,
                            push[e].win_max};
    dfn.vkCmdPushConstants(cb, fv.cmp_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(cp), cp);
    dfn.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, fv.cmp_layout, 0, 1, &g.sets[slot][e], 0, nullptr);
    dfn.vkCmdDispatch(cb, (oext.w + kNdTaaHpTile - 1) / kNdTaaHpTile, (oext.h + kNdTaaHpTile - 1) / kNdTaaHpTile, 1);
    g.pwin[slot][e][0] = push[e].win_min & 0xFFFFu;
    g.pwin[slot][e][1] = push[e].win_min >> 16;
    g.pwin[slot][e][2] = push[e].win_max & 0xFFFFu;
    g.pwin[slot][e][3] = push[e].win_max >> 16;
  }
  // the words -> the host (a global memory barrier: nothing is queued for the right eye's twin)
  VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0,
                           nullptr, 0, nullptr);
  g.pending[slot] = uint8_t((1u << eyes) - 1u);
  g.pmode[slot] = g.armed_mode;
  g.pkey_cmp[slot] = g.armed_key;
  g.pox[slot] = uint32_t(x0);
  g.poy[slot] = uint32_t(y0);
  g.pew[slot] = oext.w;
  g.peh[slot] = oext.h;
}

// TaaOnSlotCompleted: this slot's words per eye -> one "taa-fp16 ..." line per eye, the totals; then zero them. The line
// carries the layout-2 non-finite diagnostics (per plane NaN / +Inf / -Inf of the reference / shadow / strip, the new /
// gone / changed non-finite differences, the first / worst tile and the box; nd_taa_fp16_logic.h NdTaaHpLine).
[[gnu::noinline]] void TaaFp16OnSlotCompleted(TaaFp16Gpu& g, uint32_t slot) noexcept {
  if (slot >= 2 || !g.pending[slot] || !g.map) return;
  if (!g.coherent) {
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = g.mem;
    range.size = VK_WHOLE_SIZE;
    g.device->functions().vkInvalidateMappedMemoryRanges(g.device->device(), 1, &range);
  }
  const uint32_t tiles_x = (g.pew[slot] + kNdTaaHpTile - 1) / kNdTaaHpTile;
  const uint32_t tiles_y = (g.peh[slot] + kNdTaaHpTile - 1) / kNdTaaHpTile;
  for (uint32_t e = 0; e < 2; ++e) {
    if (!(g.pending[slot] & (1u << e))) continue;
    uint8_t* block = g.map + size_t(slot * 2 + e) * g.stride;
    const uint32_t* w = reinterpret_cast<const uint32_t*>(block);
    const NdTaaHpSample s = NdTaaHpParse(w);
    const uint32_t* wn = g.pwin[slot][e];
    // the own window inside the extent: the texels the comparator must have covered
    const uint32_t ox = g.pox[slot], oy = g.poy[slot];
    const uint32_t ax = std::max(wn[0], ox), ay = std::max(wn[1], oy);
    const uint32_t bx = std::min(wn[2], ox + g.pew[slot]), by = std::min(wn[3], oy + g.peh[slot]);
    const uint64_t expect = bx > ax && by > ay ? uint64_t(bx - ax) * (by - ay) : 0;
    uint32_t neg_in = 0, neg_hit = 0;
    if (g.pmode[slot] == kNdTaaHpNeg)
      NdTaaHpNegTiles(w, tiles_x, tiles_y, ox, oy, wn[0], wn[1], wn[2], wn[3], &neg_in, &neg_hit);
    const uint32_t v = NdTaaHpVerdict(g.pmode[slot], s, expect, neg_in, neg_hit);
    uint32_t top_tile[3] = {}, top_code[3] = {};
    const uint32_t ntop = NdTaaHpTopTiles(w, tiles_x * tiles_y, 3, top_tile, top_code);
    g.win.Add(s, v);
    g.launch.Add(s, v);
    std::string line =
        NdTaaHpLine(g.pmode[slot], g.pkey_cmp[slot], e, s, expect, v, ox, oy, top_tile, top_code, ntop, wn);
    if (g.pmode[slot] == kNdTaaHpNeg) line += fmt::format(" neg_tiles={}/{}", neg_hit, neg_in);
    NdLog(line);
    std::memset(block, 0, size_t(kNdTaaHpWords) * 4);
  }
  if (!g.coherent) ui::vulkan::util::FlushMappedMemoryRange(g.device, g.mem, g.mem_type, 0, g.mem_size);
  g.pending[slot] = 0;
}

// The 5 s report block of TaaFrameStart: one "taa-fp16: ..." line while the probe is on or counted anything in the
// window; the window's counters reset.
[[gnu::noinline]] void TaaFp16Report(TaaFp16Gpu& g) noexcept {
  const bool any = g.mode || g.real_frames || g.shadow_frames || g.win.samples;
  uint64_t refused_any = 0;
  for (uint64_t r : g.refused) refused_any += r;
  if (any || refused_any) {
    std::string r;
    for (uint32_t i = 0; i < kNdTaaHpRCount; ++i)
      r += fmt::format("{}{}={}", i ? " " : "", kNdTaaHpRNames[i], g.refused[i]);
    std::string v;
    for (uint32_t i = 0; i < kNdTaaHpVCount; ++i)
      if (g.win.verdict[i]) v += fmt::format(" {}={}", kNdTaaHpVNames[i], g.win.verdict[i]);
    NdLog(fmt::format("taa-fp16: mode={} feature={} ok={} real={} (launch {}) shadow={} (launch {}) refused[{}] "
                      "samples={}{} le1_min={:.4f}% max={} hmax={} nonfin={} rnonfin={} xnonfin={} nfnew={} "
                      "strip_diff={} stale={} launch_samples={}",
                      NdTaaHpModeName(g.mode), g.feature ? 1 : 0, g.ok ? 1 : 0, g.real_frames, g.real_launch,
                      g.shadow_frames, g.shadow_launch, r, g.win.samples, v, 100.0 * g.win.min_le1, g.win.max_code,
                      g.win.max_hcode, g.win.nonfin, g.win.rnonfin, g.win.xnonfin, g.win.nfnew, g.win.strip_diff,
                      g.stale, g.launch.samples));
  }
  g.real_frames = g.shadow_frames = 0;
  for (uint64_t& x : g.refused) x = 0;
  g.win = NdTaaHpTotals{};
}

// TaaRelease (the device idle): every object of the probe.
[[gnu::noinline]] void TaaFp16Release(TaaFp16Gpu& g) noexcept {
  if (!g.device) return;
  const auto& dfn = g.device->functions();
  const VkDevice device = g.device->device();
  for (uint32_t i = 0; i < g.npipe; ++i)
    if (g.pipe[i]) dfn.vkDestroyPipeline(device, g.pipe[i], nullptr);
  if (g.cmp_pipe) dfn.vkDestroyPipeline(device, g.cmp_pipe, nullptr);
  if (g.pool) dfn.vkDestroyDescriptorPool(device, g.pool, nullptr);  // (frees the sets)
  if (g.cs_b) dfn.vkDestroyShaderModule(device, g.cs_b, nullptr);
  if (g.cs_cmp) dfn.vkDestroyShaderModule(device, g.cs_cmp, nullptr);
  if (g.map) dfn.vkUnmapMemory(device, g.mem);
  if (g.buf) dfn.vkDestroyBuffer(device, g.buf, nullptr);
  if (g.mem) dfn.vkFreeMemory(device, g.mem, nullptr);
  g = TaaFp16Gpu{};
}

}  // namespace
