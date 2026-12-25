// TAA non-finite diagnostics + the DoF composite black gamma guard. Included by graphics_system.cpp after
// quest/n1/n1_f2.inc (inside rex::graphics::gta4_native): it reads the N1 TAIL counters (N1State) and TaaState.
//
// 1. gta4_quest_taa_nf (debug.gta4.taa_nf; default 0 = nothing, every hook returns at once): per attributed frame (an
//    O-FULL oracle frame of the FULL path; bit 4 adds every whole-eye refresh frame) the CPU facts of THAT frame -
//    frame / present / submitted id, slot, whole-eye, resets, the variant keys, the scene format TAA read (37 = N1 TAIL's
//    RGBA8 E, 97 = the legacy RGBA16F target), N1 TAIL's state and the refusal counters that moved, the composite PS
//    that wrote the scene, its deSatContrastGamma as materialized, split / temporal composite mode, bloom off, modern
//    policy, override mode - printed as ONE "taa-nf: attr" line when the frame slot completes, BEFORE the O-FULL /
//    taa-fp16 sample lines of that slot (TaaOnSlotCompleted, one thread). Bit 2: the GPU scan of both eyes
//    (shaders/nd_taa_nf_cap.comp) - per plane / kind / region non-finite counts of the inputs (scene, depth, previous
//    history) and the outputs, every non-finite output texel classified scene / depth / hist / made, and a dump of the
//    raw bits around one texel ("taa-nf: scan" per eye; "taa-nf: dump*" lines, gta4_quest_taa_nf_dumps per launch, at
//    most one frame per second). The picture is unchanged: the passes read the resolve's images and write only their
//    own buffer; they run after the resolve's write -> read barrier and before the history transition / blit.
// 2. gta4_quest_gamma_guard (debug.gta4.gamma_guard; default 1): RegisterShader takes the DoF composites 7756 / 5D2A
//    from the gamma-guard variant table (assets/shader_overrides/quest_gamma_guard_manifest.json, the same HLSL with
//    -DGTA4_QUEST_BLACK_GAMMA_GUARD: F6AE's black limit) instead of the main table. Read when the shader is registered
//    (game start): a launch-time switch. 0 = the entry as found, byte for byte today's module. CHANGES THE PICTURE
//    where the stock composite wrote NaN (black pixels with 0 < gamma < 1): default ON; 0 restores today's modules byte
//    for byte.

REXCVAR_DEFINE_UINT32(gta4_quest_taa_nf, 0, "GTA IV/Graphics/Native Renderer",
                      "TAA non-finite diagnostics (the picture is unchanged): "
                      "bit 1 = 'taa-nf: attr' line per O-FULL oracle frame of the FULL path (before its sample lines), "
                      "bit 2 = + GPU scan of both eyes (input / output NaN / Inf counts, classes scene / depth / hist / "
                      "made, raw-bit dumps), bit 4 = also every whole-eye refresh frame. 0 = off (default). "
                      "setprop debug.gta4.taa_nf overrides")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_taa_nf_dumps, 16, "GTA IV/Graphics/Native Renderer",
                      "TAA non-finite diagnostics: the most 'taa-nf: dump' frames per launch (at most one per second; "
                      "0 = no dump lines, the scan lines stay)")
    .range(0, 1024)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_gamma_guard, 1, "GTA IV/Graphics/Native Renderer",
                      "DoF composite black gamma guard (CHANGES THE PICTURE "
                      "where the stock composites 7756 / 5D2A write NaN): 1 = register those two from the variant "
                      "table compiled with F6AE's black limit (black pixel, 0 < gamma < 1: black instead of NaN). Read "
                      "at shader registration (launch); default 1. 0 = off (the stock "
                      "modules byte for byte). setprop "
                      "debug.gta4.gamma_guard overrides")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

namespace {

// ---- the gamma guard (RegisterShader) -------------------------------------------------------------------------------
bool QuestGammaGuardOn() {
  int prop = -1;
#if REX_PLATFORM_ANDROID
  char text[PROP_VALUE_MAX] = {};
  if (__system_property_get("debug.gta4.gamma_guard", text) > 0 && text[0]) prop = std::atoi(text) ? 1 : 0;
#endif
  return prop >= 0 ? prop != 0 : REXCVAR_GET(gta4_quest_gamma_guard) != 0;
}

bool QuestGammaGuardEntry(const ShaderOverrideCacheEntry* e) {
  return e && g_questGammaGuardOverrideEntryCount && e >= g_questGammaGuardOverrideEntries &&
         e < g_questGammaGuardOverrideEntries + g_questGammaGuardOverrideEntryCount;
}

uint32_t QuestGammaGuardFnv(const uint32_t* w, size_t bytes) {
  uint32_t h = 0x811C9DC5u;
  for (size_t i = 0; i < bytes / 4; ++i)
    for (uint32_t k = 0; k < 4; ++k) {
      h ^= (w[i] >> (8 * k)) & 0xFFu;
      h *= 0x01000193u;
    }
  return h;
}

// RegisterShader, right after the main table's lookup (an unconditional noinline call; registration time only).
// Returns the entry to use: the variant of (stage, hash) when the guard is on and the variant has the same contract,
// else the entry given (null stays null: a shader without an override gets none).
[[gnu::noinline]] const ShaderOverrideCacheEntry* QuestGammaGuardSelect(const ShaderOverrideCacheEntry* entry,
                                                                        uint32_t stage, uint64_t hash) noexcept {
  if (!entry || (hash != 0x7756A65D296806FFull && hash != 0x5D2A71133DA823F7ull)) return entry;
  if (!QuestGammaGuardOn()) {
    NdLog(fmt::format("gamma-guard: off {:016X} (main table: {} early words fnv 0x{:08x})", hash,
                      entry->spirv_size / 4, QuestGammaGuardFnv(entry->spirv, entry->spirv_size)));
    return entry;
  }
  const ShaderOverrideCacheEntry* v = nullptr;
  for (size_t i = 0; i < g_questGammaGuardOverrideEntryCount; ++i)
    if (g_questGammaGuardOverrideEntries[i].stage == stage && g_questGammaGuardOverrideEntries[i].hash == hash)
      v = &g_questGammaGuardOverrideEntries[i];
  const char* why = !v                                                   ? "no variant"
                    : v->specialization_constants_mask != entry->specialization_constants_mask ? "spec mask"
                    : v->activation != entry->activation                 ? "activation"
                    : v->used_texture_mask != entry->used_texture_mask   ? "texture mask"
                    : (v->late_spirv == nullptr) != (entry->late_spirv == nullptr) ? "late module"
                                                                         : nullptr;
  if (why) {
    NdLog(fmt::format("gamma-guard: REFUSED {:016X} ({}): the main table's module", hash, why));
    return entry;
  }
  NdLog(fmt::format("gamma-guard: ON {:016X} -> variant {} ({} early words fnv 0x{:08x}; main 0x{:08x})", hash,
                    v->filename, v->spirv_size / 4, QuestGammaGuardFnv(v->spirv, v->spirv_size),
                    QuestGammaGuardFnv(entry->spirv, entry->spirv_size)));
  return v;
}

// ---- the TAA non-finite diagnostics: state ---------------------------------------------------------------------------
struct TaaNfAttrSlot {  // the attribution of the frame recorded in a slot (POD: constinit)
  ::quest_nd::NdTaaNfAttr a{};
  char tail_why[160] = {};
};

struct TaaNfGpu {
  const ui::vulkan::VulkanDevice* device = nullptr;
  int prop = -1;
  uint32_t prop_tick = 0, bits = 0;
  uint64_t seq = 0;
  // the N1 TAIL counters at the last call (the reasons that moved belong to the frames since)
  uint64_t tail_refuse[quest_n1::kRsCount] = {}, late_refuse[quest_n1::kArCount] = {};
  bool tail_snap = false;
  // objects (created on the first scanned frame; a failure is latched for the launch)
  bool tried = false, ok = false;
  VkShaderModule cs = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipeline pipe = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet sets[2][2] = {};  // [slot][eye]
  VkBuffer buf = VK_NULL_HANDLE;
  VkDeviceMemory mem = VK_NULL_HANDLE;
  uint8_t* map = nullptr;
  uint32_t mem_type = UINT32_MAX, stride = 0;
  VkDeviceSize mem_size = 0;
  bool coherent = false;
  // per slot
  uint8_t pending_attr[2] = {}, pending_scan[2] = {};  // pending_scan: eye mask
  TaaNfAttrSlot attr[2] = {};
  uint32_t ext[2][4] = {};       // x0, y0, w, h
  uint32_t win[2][2][2] = {};    // [slot][eye]: win_min, win_max
  uint32_t push[2][2][34] = {};  // [slot][eye]: the eye's resolve push block as dispatched (vflags OR-ed)
  // counters (5 s window and launch)
  uint64_t frames = 0, attributed = 0, scanned = 0, stale = 0, dumps = 0, lost = 0;
  uint64_t refused[::quest_nd::kNdTaaNfRCount] = {};
  uint64_t out_nf_frames = 0, made_frames = 0, scene_frames = 0;
  uint64_t last_report_ns = 0, last_dump_ns = 0;
};
constinit TaaNfGpu g_taa_nf{};

struct TaaNfPushX {  // the capture's push block: the resolve's 136 bytes + 16
  NdTaaResolvePush r;
  uint32_t ext_origin, ext_size, mode, pad;
};
static_assert(sizeof(TaaNfPushX) == 152, "nd_taa_nf_cap.comp push block");
static_assert(sizeof(NdTaaResolvePush) == 34 * 4, "the push copy");

bool TaaNfInit(TaaNfGpu& g) {
  if (g.tried) return g.ok;
  if (!g.device) return false;
  g.tried = true;
  const ui::vulkan::VulkanDevice* vd = g.device;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  const auto fail = [&](const char* why) {
    NdLog(fmt::format("taa-nf: {} FAILED (the scan is refused for this launch; attribution lines stay)", why));
    return false;
  };
  if (!::quest_nd::kNdTaaNfSpvValid) return fail("spv");
  {
    VkPhysicalDeviceProperties props{};
    vd->vulkan_instance()->functions().vkGetPhysicalDeviceProperties(vd->physical_device(), &props);
    if (props.limits.maxPushConstantsSize < sizeof(TaaNfPushX)) return fail("push constants size");
  }
  g.cs = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaNfCapCsSpv, sizeof(::quest_nd::kNdTaaNfCapCsSpv));
  if (!g.cs) return fail("shader module");
  VkDescriptorSetLayoutBinding b[8] = {};
  for (uint32_t i = 0; i < 8; ++i) {
    b[i].binding = i;
    b[i].descriptorCount = 1;
    b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    b[i].descriptorType = i < 4 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                          : i < 7 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                  : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  }
  VkDescriptorSetLayoutCreateInfo sl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  sl.bindingCount = 8;
  sl.pBindings = b;
  if (dfn.vkCreateDescriptorSetLayout(device, &sl, nullptr, &g.set_layout) != VK_SUCCESS) {
    g.set_layout = VK_NULL_HANDLE;
    return fail("set layout");
  }
  const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(TaaNfPushX)};
  VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pl.setLayoutCount = 1;
  pl.pSetLayouts = &g.set_layout;
  pl.pushConstantRangeCount = 1;
  pl.pPushConstantRanges = &range;
  if (dfn.vkCreatePipelineLayout(device, &pl, nullptr, &g.layout) != VK_SUCCESS) {
    g.layout = VK_NULL_HANDLE;
    return fail("pipeline layout");
  }
  VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  info.stage.module = g.cs;
  info.stage.pName = "main";
  info.layout = g.layout;
  // (no pipeline cache: a diagnostics module, kept out of the persistent cache)
  if (QuestNdCreateCompute(dfn.vkCreateComputePipelines, device, &info, &g.pipe) != VK_SUCCESS) {
    g.pipe = VK_NULL_HANDLE;
    return fail("pipeline");
  }
  const std::array<VkDescriptorPoolSize, 3> sizes{{{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4 * 4},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4 * 3},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4}}};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 4;
  pool_info.poolSizeCount = uint32_t(sizes.size());
  pool_info.pPoolSizes = sizes.data();
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &g.pool) != VK_SUCCESS) {
    g.pool = VK_NULL_HANDLE;
    return fail("descriptor pool");
  }
  const VkDescriptorSetLayout layouts[4] = {g.set_layout, g.set_layout, g.set_layout, g.set_layout};
  VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  allocate.descriptorPool = g.pool;
  allocate.descriptorSetCount = 4;
  allocate.pSetLayouts = layouts;
  if (dfn.vkAllocateDescriptorSets(device, &allocate, &g.sets[0][0]) != VK_SUCCESS) return fail("descriptor sets");
  g.stride = ::quest_nd::NdTaaNfStride(vd->properties().minStorageBufferOffsetAlignment);
  const VkDeviceSize bytes = VkDeviceSize(g.stride) * 4;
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
  for (uint32_t k = 0; k < 4; ++k)
    ::quest_nd::NdTaaNfReset(reinterpret_cast<uint32_t*>(g.map + size_t(k) * g.stride));
  if (!g.coherent) ui::vulkan::util::FlushMappedMemoryRange(vd, g.mem, g.mem_type, 0, g.mem_size);
  std::array<VkDescriptorBufferInfo, 4> bi{};
  std::array<VkWriteDescriptorSet, 4> w{};
  for (uint32_t k = 0; k < 4; ++k) {
    bi[k] = {g.buf, VkDeviceSize(k) * g.stride, VkDeviceSize(::quest_nd::kNdTaaNfWords) * 4};
    w[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[k].dstSet = g.sets[k / 2][k % 2];
    w[k].dstBinding = 7;
    w[k].descriptorCount = 1;
    w[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w[k].pBufferInfo = &bi[k];
  }
  dfn.vkUpdateDescriptorSets(device, uint32_t(w.size()), w.data(), 0, nullptr);
  g.ok = true;
  NdLog(fmt::format("taa-nf: ready (capture module {} words fnv 0x{:08x}; readback {} B, stride {}, coherent {})",
                    sizeof(::quest_nd::kNdTaaNfCapCsSpv) / 4,
                    QuestGammaGuardFnv(::quest_nd::kNdTaaNfCapCsSpv, sizeof(::quest_nd::kNdTaaNfCapCsSpv)),
                    uint64_t(bytes), g.stride, g.coherent ? 1 : 0));
  return true;
}

void TaaNfFlush(TaaNfGpu& g) {
  if (!g.coherent && g.device) ui::vulkan::util::FlushMappedMemoryRange(g.device, g.mem, g.mem_type, 0, g.mem_size);
}

// The 5 s line (while on or counting).
void TaaNfReport(TaaNfGpu& g) {
  const uint64_t now = NdNowNs();
  if (now - g.last_report_ns < 5000000000ull) return;
  g.last_report_ns = now;
  if (!g.bits && !g.frames) return;
  std::string r;
  for (uint32_t i = 0; i < ::quest_nd::kNdTaaNfRCount; ++i)
    r += fmt::format("{}{}={}", i ? " " : "", ::quest_nd::kNdTaaNfRNames[i], g.refused[i]);
  NdLog(fmt::format("taa-nf: bits={} ok={} frames={} attributed={} scanned={} refused[{}] out_nf_frames={} made={} "
                    "scene_only={} dumps={} stale={} lost={}",
                    g.bits, g.ok ? 1 : 0, g.frames, g.attributed, g.scanned, r, g.out_nf_frames, g.made_frames,
                    g.scene_frames, g.dumps, g.stale, g.lost));
  g.frames = g.attributed = g.scanned = 0;
  for (uint64_t& x : g.refused) x = 0;
  g.out_nf_frames = g.made_frames = g.scene_frames = 0;
}

}  // namespace

// ---- TaaAtCommand, FULL path, after the resolve (and O-FULL / the FP16 comparator) of this frame -------------------
// An unconditional noinline call. Off: one prop read every 64th call, one cvar load, return.
[[gnu::noinline]] void Gta4NativeGraphicsSystem::TaaNfAtResolve(VkCommandBuffer command_buffer,
                                                                const void* args) noexcept {
  TaaNfGpu& g = g_taa_nf;
  const TaaNfArgs& a = *static_cast<const TaaNfArgs*>(args);
  if (!taa_) return;
  TaaState& s = *taa_;
#if REX_PLATFORM_ANDROID
  if ((g.prop_tick++ & 63u) == 0) {
    char text[PROP_VALUE_MAX] = {};
    g.prop = __system_property_get("debug.gta4.taa_nf", text) > 0 && text[0]
                 ? std::clamp(std::atoi(text), 0, int(::quest_nd::kNdTaaNfMax))
                 : -1;
  }
#endif
  g.bits = g.prop >= 0 ? uint32_t(g.prop) : std::min<uint32_t>(REXCVAR_GET(gta4_quest_taa_nf), ::quest_nd::kNdTaaNfMax);
  if (!g.bits) {
    g.tail_snap = false;
    return;
  }
  g.device = s.device;
  ++g.frames;
  // N1 TAIL: the refusal counters that moved since the last call (this frame's plan, and the frames TAA skipped)
  char tail_why[160] = {};
  if (n1_) {
    size_t used = 0;
    const auto add = [&](const char* name, uint64_t d) {
      if (used + 1 < sizeof(tail_why)) {
        const auto res =
            fmt::format_to_n(tail_why + used, sizeof(tail_why) - 1 - used, "{}{}+{}", used ? "," : "", name, d);
        used = std::min<size_t>(sizeof(tail_why) - 1, used + res.size);
      }
    };
    for (uint32_t i = 0; i < quest_n1::kRsCount; ++i) {
      const uint64_t v = n1_->c.tail_refuse[i];
      if (g.tail_snap && v > g.tail_refuse[i]) add(quest_n1::N1ReasonName(i), v - g.tail_refuse[i]);
      g.tail_refuse[i] = v;
    }
    for (uint32_t i = 0; i < quest_n1::kArCount; ++i) {
      const uint64_t v = n1_->c.late_refuse[i];
      if (g.tail_snap && v > g.late_refuse[i]) add(quest_n1::kN1ArmRefuseNames[i], v - g.late_refuse[i]);
      g.late_refuse[i] = v;
    }
    g.tail_snap = true;
  }
  if (!::quest_nd::NdTaaNfWanted(g.bits, a.oracle, a.windowed) || a.slot >= 2 || !a.eyes || a.eyes > 2) {
    TaaNfReport(g);
    return;
  }
  const uint32_t slot = a.slot;
  const auto* push = static_cast<const NdTaaResolvePush*>(a.push);
  const auto* x = static_cast<const NativeSurfaceImage*>(a.target);
  // ---- the attribution (CPU) ----
  TaaNfAttrSlot& at = g.attr[slot];
  at = TaaNfAttrSlot{};
  ::quest_nd::NdTaaNfAttr& r = at.a;
  r.seq = ++g.seq;
  r.taa_frame = s.frame;
  r.present = s.present_id;
  r.submitted = a.submitted_frame;
  r.slot = slot;
  r.eyes = a.eyes;
  r.oracle = a.oracle;
  r.whole = !a.windowed;
  for (uint32_t e = 0; e < a.eyes; ++e) {
    if (push[e].flags & kNdTaaFlagReset) r.reset_bits |= 1u << e;
    r.reasons[e] = a.reasons ? a.reasons[e] : 0;
  }
  r.vrun = a.vrun;
  r.okey = a.okey;
  r.vflags = a.vflags;
  r.scene_format = x ? uint32_t(x->format) : 0;
  r.tail_state = n1_frame_.tail;
  std::memcpy(at.tail_why, tail_why, sizeof(tail_why));
  r.tail_why = at.tail_why;
  if (a.comp_index < current_frame_.size()) {
    const NativeCommand& comp = Cmd(a.comp_index);
    const NativeShader* ps = comp.pipeline_state ? comp.pipeline_state->pixel_shader_resource : nullptr;
    if (ps) {
      r.ps = ps->hash;
      r.ps_override = ps->override_entry != nullptr;
      r.ps_guard = QuestGammaGuardEntry(ps->override_entry);
    }
    // deSatContrastGamma as materialized (guest byte order; the recorder reads it as nd_r4.inc's c208 does)
    const ConstantStateVersion* pc = comp.shader_state ? comp.shader_state->pixel_constants.get() : nullptr;
    const auto bytes = pc ? pc->materialized : nullptr;
    const uint32_t off = ::quest_nd::NdTaaNfGammaOffset(r.ps);
    if (bytes && off && (!pc->materialized_bytes || pc->materialized_bytes >= size_t(off) + 16))
      r.gamma_ok = ::quest_nd::NdTaaNfReadReg(bytes->data(), bytes->size(), off, r.dsg);
    r.split = comp.split_postfx_applied ? 1u : 0u;
    r.tcm = comp.temporal_composite_mode;
  }
  r.bloom_off = REXCVAR_GET(gta4_quest_bloom_off);
  r.modern = modern_shader_frame_.settings().enabled ? 1u : 0u;
  r.ovmode = ShaderOverrideModeName(shader_override_mode_);
  ++g.attributed;
  // ---- the GPU scan ----
  uint32_t why = ::quest_nd::kNdTaaNfRCount;
  if (!(g.bits & ::quest_nd::kNdTaaNfScan)) {
    why = ::quest_nd::kNdTaaNfROff;
  } else if (a.vfrag || a.vs8 || a.variant || !x || !a.push) {
    why = ::quest_nd::kNdTaaNfRPath;
  } else if (!::quest_nd::kNdTaaNfSpvValid) {
    why = ::quest_nd::kNdTaaNfRSpv;
  } else if (!TaaNfInit(g)) {
    why = ::quest_nd::kNdTaaNfRGpu;
  }
  if (why == ::quest_nd::kNdTaaNfRCount && g.pending_scan[slot]) {  // (a slot never read: its words dropped)
    for (uint32_t e = 0; e < 2; ++e)
      ::quest_nd::NdTaaNfReset(reinterpret_cast<uint32_t*>(g.map + size_t(slot * 2 + e) * g.stride));
    TaaNfFlush(g);
    g.pending_scan[slot] = 0;
    ++g.stale;
  }
  if (why < ::quest_nd::kNdTaaNfRCount) {
    ++g.refused[why];
    r.scan = 100 + why;
    g.pending_attr[slot] = 1;
    TaaNfReport(g);
    return;
  }
  const auto& dfn = s.device->functions();
  const VkDevice device = s.device->device();
  const NdTaaOracleExt ext = NdTaaOracleExtent(uint32_t(a.x0), uint32_t(a.y0), a.rw, a.rh, x->width, x->height);
  for (uint32_t e = 0; e < a.eyes; ++e) {
    const VkDescriptorImageInfo images[7] = {
        {VK_NULL_HANDLE, a.depth_views[e], a.depth_read},
        {VK_NULL_HANDLE, a.scene_views[e], a.scene_read},
        {VK_NULL_HANDLE, s.hist_view[a.read][e], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {VK_NULL_HANDLE, s.hdepth_view[a.read][e], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {VK_NULL_HANDLE, s.hist_view[a.out][e], VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, s.hdepth_view[a.out][e], VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, a.display_views[e], VK_IMAGE_LAYOUT_GENERAL}};
    std::array<VkWriteDescriptorSet, 7> w{};
    for (uint32_t i = 0; i < 7; ++i) {
      w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      w[i].dstSet = g.sets[slot][e];
      w[i].dstBinding = i;
      w[i].descriptorCount = 1;
      w[i].descriptorType = i < 4 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
      w[i].pImageInfo = &images[i];
    }
    dfn.vkUpdateDescriptorSets(device, uint32_t(w.size()), w.data(), 0, nullptr);
  }
  // the resolve's (and O-FULL's / the comparator's) shader writes -> these reads (global: nothing queued for the twin)
  VkMemoryBarrier written{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  written.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  written.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           0, 1, &written, 0, nullptr, 0, nullptr);
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, g.pipe);
  TaaNfPushX px[2]{};
  for (uint32_t e = 0; e < a.eyes; ++e) {
    px[e].r = push[e];
    if (a.vrun) px[e].r.flags |= a.vflags;  // (as the real dispatch: TaaAtCommand's pe.flags)
    px[e].ext_origin = NdTaaPack(uint32_t(a.x0), uint32_t(a.y0));
    px[e].ext_size = NdTaaPack(ext.w, ext.h);
    px[e].mode = 0;
    std::memcpy(g.push[slot][e], &px[e].r, sizeof(NdTaaResolvePush));
    g.win[slot][e][0] = push[e].win_min;
    g.win[slot][e][1] = push[e].win_max;
    dfn.vkCmdPushConstants(command_buffer, g.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(TaaNfPushX), &px[e]);
    dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, g.layout, 0, 1, &g.sets[slot][e], 0,
                                nullptr);
    dfn.vkCmdDispatch(command_buffer, (ext.w + 15) / 16, (ext.h + 7) / 8, 1);
  }
  VkMemoryBarrier counted{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  counted.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  counted.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           0, 1, &counted, 0, nullptr, 0, nullptr);
  for (uint32_t e = 0; e < a.eyes; ++e) {
    px[e].mode = 1;
    dfn.vkCmdPushConstants(command_buffer, g.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(TaaNfPushX), &px[e]);
    dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, g.layout, 0, 1, &g.sets[slot][e], 0,
                                nullptr);
    dfn.vkCmdDispatch(command_buffer, 1, 1, 1);
  }
  VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host,
                           0, nullptr, 0, nullptr);
  g.ext[slot][0] = uint32_t(a.x0);
  g.ext[slot][1] = uint32_t(a.y0);
  g.ext[slot][2] = ext.w;
  g.ext[slot][3] = ext.h;
  g.pending_scan[slot] = uint8_t((1u << a.eyes) - 1u);
  g.pending_attr[slot] = 1;
  r.scan = 1;
  ++g.scanned;
  TaaNfReport(g);
}

namespace {

// TaaOnSlotCompleted (first, before the O-FULL / taa-fp16 lines of the slot): the attribution line, then per eye the
// scan line and (rate-limited) the dump lines; the words reset.
[[gnu::noinline]] void TaaNfOnSlotCompleted(uint32_t slot) noexcept {
  TaaNfGpu& g = g_taa_nf;
  if (slot >= 2 || !g.pending_attr[slot]) return;
  g.pending_attr[slot] = 0;
  TaaNfAttrSlot& at = g.attr[slot];
  ::quest_nd::NdTaaNfAttr& r = at.a;
  r.tail_why = at.tail_why;
  NdLog(::quest_nd::NdTaaNfAttrLine(r));
  if (!g.pending_scan[slot] || !g.map) return;
  if (!g.coherent) {
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = g.mem;
    range.size = VK_WHOLE_SIZE;
    g.device->functions().vkInvalidateMappedMemoryRanges(g.device->device(), 1, &range);
  }
  const uint64_t now = NdNowNs();
  const bool dump_ok = g.dumps < REXCVAR_GET(gta4_quest_taa_nf_dumps) && now - g.last_dump_ns >= 1000000000ull;
  bool dumped = false, any_out = false, any_made = false, scene_only = true;
  for (uint32_t e = 0; e < 2; ++e) {
    if (!(g.pending_scan[slot] & (1u << e))) continue;
    uint32_t* w = reinterpret_cast<uint32_t*>(g.map + size_t(slot * 2 + e) * g.stride);
    const ::quest_nd::NdTaaNfScan sc = ::quest_nd::NdTaaNfParse(w);
    if (!sc.scanned) ++g.lost;
    NdLog(::quest_nd::NdTaaNfScanLine(r.seq, e, sc, g.ext[slot][0], g.ext[slot][1], g.ext[slot][2], g.ext[slot][3],
                                      g.win[slot][e][0], g.win[slot][e][1]));
    if (sc.OutAny()) {
      any_out = true;
      if (sc.cls[3][0] + sc.cls[3][1]) any_made = true;
      if (uint64_t(sc.cls[0][0]) + sc.cls[0][1] != sc.OutAny()) scene_only = false;
    }
    if (sc.dumped && sc.target != ::quest_nd::kNdTaaNfNone && dump_ok) {
      NdLog(::quest_nd::NdTaaNfDumpMeta(r.seq, e, sc, w, g.push[slot][e], 34));
      NdLog(::quest_nd::NdTaaNfDumpScene(r.seq, e, w));
      NdLog(::quest_nd::NdTaaNfDumpHist(r.seq, e, w));
      dumped = true;
    }
    ::quest_nd::NdTaaNfReset(w);
  }
  if (any_out) {
    ++g.out_nf_frames;
    if (any_made) ++g.made_frames;
    if (scene_only) ++g.scene_frames;
  }
  if (dumped) {
    ++g.dumps;
    g.last_dump_ns = now;
  }
  TaaNfFlush(g);
  g.pending_scan[slot] = 0;
}

// TaaRelease (the device idle): every object of the capture.
[[gnu::noinline]] void TaaNfRelease() noexcept {
  TaaNfGpu& g = g_taa_nf;
  if (g.device) {
    const auto& dfn = g.device->functions();
    const VkDevice device = g.device->device();
    if (g.pipe) dfn.vkDestroyPipeline(device, g.pipe, nullptr);
    if (g.layout) dfn.vkDestroyPipelineLayout(device, g.layout, nullptr);
    if (g.pool) dfn.vkDestroyDescriptorPool(device, g.pool, nullptr);  // (frees the sets)
    if (g.set_layout) dfn.vkDestroyDescriptorSetLayout(device, g.set_layout, nullptr);
    if (g.cs) dfn.vkDestroyShaderModule(device, g.cs, nullptr);
    if (g.map) dfn.vkUnmapMemory(device, g.mem);
    if (g.buf) dfn.vkDestroyBuffer(device, g.buf, nullptr);
    if (g.mem) dfn.vkFreeMemory(device, g.mem, nullptr);
  }
  g = TaaNfGpu{};
}

}  // namespace
