// The Quest 3 side of CXVS2 (cxvs.h + the registration block in graphics_system.cpp) - launch props, the oracle
// modules and the device pixel oracle. Included by graphics_system.cpp before deferred/nd_r3.inc.
//
// Launch props (read once, at the registration of the first of VS2 22f0ab2b742f2053 / VS5 09f5443e94b30486 /
// VS6 0872615bd9e7930d; a change needs a new process; CxvsLatched in graphics_system.cpp, logcat tag CXVS):
//   debug.gta4.cxvs       exactly 2 = node 2 replaces the early module of the three VS when the final
//                         module's SHA-256 matches its pin; anything else = stock.
//   debug.gta4.cxvs_nc    exactly 1, with cxvs 2 = install CXVS2-NC instead (node 2 + NoContraction on the 8
//                         additions the rewrite made contractable; cxvs_variants.h). Not CXVS2's bytes: its own pin.
//                         NC unavailable -> stock (installed=0), never node 2 silently.
//   debug.gta4.cxvs_keep  exactly 1 = keep three more modules per VS for the oracle below (ALT, NEG, NC). Nothing
//                         draws with them unless gta4_quest_cxvs_oracle is set.
//   With cxvs 2 or cxvs_keep 1 the three VS get TODAY's loop-watchdog form whatever debug.gta4.wdstruct says: the
//   tables are pinned to it. The CXVS line says wd=legacy / wd=struct.
// All unset (default): one property read per target VS registration, the modules and pipelines are today's.
//
// Device oracle A ("the same commands, both eyes") - an extension of O-M1 (nd_r3.inc NdR3OracleV): on a sampled
// frame the eye HDR block is recorded a second time into scratch images and compared bit for bit (HDR, depth,
// stencil; left and right eye). With gta4_quest_cxvs_oracle != 0 the replay's lamp VS2 / VS5 / VS6 draws (vkCmdDraw,
// 8400 vertices) take a variant pipeline that differs from the visible one in the vertex module only:
//   1 ALT   the other of stock / node 2 (cxvs 0: node 2; cxvs 2: stock)            expect 0 differences
//   2 SAME  the visible module in a separately created variant pipeline (null)      must be 0
//   3 NEG   ALT with gl_Position.xy * (1 + 2^-6) (negative control)                 must differ (stencil + colour)
//   4 NC    CXVS2-NC (or node 2 when NC is the visible module)                      expect 0 differences
// Run it with debug.gta4.cxmark 2 and gta4_quest_cxmark_oracle 2 (the replay then keeps the merged scope, so the
// vertex module is the only difference; with cxmark 0 the VS2 / VS5 marks close the HDR block and the block holds no
// target draw: coverage 0, which the judge reports as N/A, not PASS), gta4_quest_nd_r3_oracle N and
// gta4_quest_nd_r3_oracle_flags 1 (both eyes every sample). The nd-r3-oracle line carries
//   cxvs=<mode> alt2=<n> alt5=<n> alt6=<n> miss=<n>
// = replayed target draws per VS that really bound the variant pipeline, and target draws that did not (a missing
// module / a refused pipeline also fails the replay: nd-r3-oracle-skip reason=replay-failed). The variant pipelines
// are created synchronously (no background compile: a pending variant would compare stock with stock) and are never
// stored as recipes. Judge: quest/cxvs/cxvs_oracle_judge.py.
// NOT covered here: the per-vertex VS output comparison. A pixel comparison is weakly sensitive to last-bit changes
// of the vertex stage; CXVS2-NC removes the one known mechanism by construction.

REXCVAR_DEFINE_UINT32(gta4_quest_cxvs_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "CXVS device oracle (launch with debug.gta4.cxvs_keep 1; with debug.gta4.cxmark 2, "
                      "gta4_quest_cxmark_oracle 2 and gta4_quest_nd_r3_oracle N). The O-M1 replay draws the lamp VS2 / "
                      "VS5 / VS6 volumes with another vertex module: 1 = ALT (the other of stock / CXVS2; expect 0 "
                      "diffs), 2 = SAME (null control, must be 0), 3 = NEG (position scaled, must differ), 4 = NC "
                      "(CXVS2-NC; expect 0 diffs). 0 = off (today)")
    .range(0, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace cxvs_ora {
// key.nd_geom_variant bits 4..6 (bits 0..3: C1a / A-full member / store variants; bit 7 free).
constexpr uint8_t kVariantShift = 4, kVariantMask = 0x70;
enum : uint8_t { kVariantAlt = 1, kVariantNeg = 2, kVariantNc = 3, kVariantSame = 4 };
// gta4_quest_cxvs_oracle -> variant (0: none).
constexpr uint8_t OracleVariant(uint32_t mode) {
  return mode == 1 ? kVariantAlt : mode == 2 ? kVariantSame : mode == 3 ? kVariantNeg : mode == 4 ? kVariantNc
                                                                                                  : uint8_t(0);
}
// 2 / 5 / 6 for a lamp VS hash of CXVS2's plans, else 0.
inline uint32_t SlotOfHash(uint64_t hash) {
#if REX_PLATFORM_ANDROID
  if (const auto* p = cxvs::Find(hash)) return p->slot;
#else
  (void)hash;
#endif
  return 0;
}
}  // namespace cxvs_ora

// Shader registration (debug.gta4.cxvs_keep 1 only; all three vectors empty otherwise): the oracle modules.
void Gta4NativeGraphicsSystem::CxvsKeepVariants(NativeShader& shader,
                                                const std::array<std::vector<uint32_t>, 3>& keep,
                                                const std::array<const char*, 3>& names, const char* visible) {
  if (keep[0].empty() && keep[1].empty() && keep[2].empty()) [[likely]] return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vulkan_device) return;
  uint64_t hashes[3] = {};
  for (uint32_t i = 0; i < 3; ++i) {
    if (keep[i].empty() || shader.cxvs_modules[i]) continue;
    shader.cxvs_modules[i] = ui::vulkan::util::CreateShaderModule(vulkan_device, keep[i].data(),
                                                                  keep[i].size() * sizeof(uint32_t));
    hashes[i] = XXH3_64bits(keep[i].data(), keep[i].size() * sizeof(uint32_t));
  }
#if REX_PLATFORM_ANDROID
  __android_log_print(ANDROID_LOG_WARN, "CXVS",
                      "CXVS keep vs=%u key=%016llx visible=%s alt=%s:%016llx:%u neg=%s:%016llx:%u nc=%s:%016llx:%u",
                      cxvs_ora::SlotOfHash(shader.hash), (unsigned long long)shader.hash, visible ? visible : "-",
                      names[0] ? names[0] : "-", (unsigned long long)hashes[0], unsigned(!!shader.cxvs_modules[0]),
                      names[1] ? names[1] : "-", (unsigned long long)hashes[1], unsigned(!!shader.cxvs_modules[1]),
                      names[2] ? names[2] : "-", (unsigned long long)hashes[2], unsigned(!!shader.cxvs_modules[2]));
#else
  (void)names;
  (void)visible;
  (void)hashes;
#endif
}

// DestroyShaderResources (after the pipeline compiler stopped).
void Gta4NativeGraphicsSystem::CxvsDestroyModules() {
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vulkan_device) return;
  const auto& dfn = vulkan_device->functions();
  for (const auto& shader : shader_resources_) {
    for (VkShaderModule& module : shader->cxvs_modules) {
      if (module) dfn.vkDestroyShaderModule(vulkan_device->device(), module, nullptr);
      module = VK_NULL_HANDLE;
    }
  }
}

// GetOrCreatePipeline (key.nd_geom_variant & 0x70), after the stages' modules were chosen: the vertex stage's module
// becomes the oracle module of that variant. Only when the stage holds the shader's own early module (the visible
// one): anything else (an override, a temporal module) refuses, and the caller gets no pipeline (the replay fails
// closed). SAME changes nothing.
bool Gta4NativeGraphicsSystem::CxvsOracleSelectModule(uint8_t variant, const NativePipelineState& state,
                                                      std::array<VkPipelineShaderStageCreateInfo, 2>& stages,
                                                      uint32_t stage_count) {
  const NativeShader* vs = state.vertex_shader_resource;
  const uint8_t which = uint8_t((variant & cxvs_ora::kVariantMask) >> cxvs_ora::kVariantShift);
  if (!vs || !stage_count || stages[0].stage != VK_SHADER_STAGE_VERTEX_BIT || !vs->early_module ||
      stages[0].module != vs->early_module || !cxvs_ora::SlotOfHash(vs->hash))
    return false;
  if (which == cxvs_ora::kVariantSame) return true;
  if (which < cxvs_ora::kVariantAlt || which > cxvs_ora::kVariantNc) return false;
  const VkShaderModule module = vs->cxvs_modules[which - 1];
  if (!module) return false;
  stages[0].module = module;
  return true;
}

// GetOrCreateDrawPipeline (cxvs_ora_variant_ != 0: the O-M1 replay's record of a lamp VS2 / VS5 / VS6 draw).
VkPipeline Gta4NativeGraphicsSystem::CxvsOraclePipeline(const NativeCommand& command, uint32_t primitive_type,
                                                        const NativeRenderingTarget& target,
                                                        uint32_t user_pointer_stride, bool primitive_restart_enable) {
  const NativePipelineState* state = command.pipeline_state.get();
  VkPipeline pipeline = VK_NULL_HANDLE;
  if (state && state->vertex_shader_resource && cxvs_ora::SlotOfHash(state->vertex_shader_resource->hash) &&
      !target.temporal_shader) {
    if (primitive_type == uint32_t(xenos::PrimitiveType::kTriangleFan)) {
      primitive_type = uint32_t(xenos::PrimitiveType::kTriangleList);
      primitive_restart_enable = false;  // as GetOrCreateDrawPipelineCore
    }
    const uint8_t saved = nd_geom_override_;
    nd_geom_override_ = uint8_t((cxvs_ora_variant_ << cxvs_ora::kVariantShift) & cxvs_ora::kVariantMask);
    pipeline = GetOrCreatePipeline(*state, command.fixed_function_state, primitive_type, target, user_pointer_stride,
                                   primitive_restart_enable, false);
    nd_geom_override_ = saved;
  }
  if (pipeline) ++cxvs_ora_bound_;
  else ++cxvs_ora_miss_;
  return pipeline;
}
