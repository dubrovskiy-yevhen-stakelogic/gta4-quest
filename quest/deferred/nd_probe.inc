// The ps41 readback and the one-shot shader dumps. Part of quest/deferred (nd_common.inc).
//
// R0, gta4_quest_nd_probe_ps41 K (edge triggered: each new non-zero value takes one capture; write 1, 2, 3, 4 for
// the four scenes). The next ps41 draw
// (pixel shader hash A11692B372C58D98, deferred_lighting_ps41.bin) is recorded
// in a scope of its own: before it, the scope open at that point ends and EVERY
// bound colour target ps41 may write (non-zero write mask; all bound targets
// when every mask is 0) is copied in full RGBA inside the LEFT eye window (the
// whole image on frames without windows) to a host buffer. After the draw, once
// the draw's own queries (fire / translucency / water) have ended, its scope
// ends and the same rectangles are copied again. The next command begins a new
// scope (LOAD), as after any probe. A draw that is not recorded leaves the
// capture for the next frame; after 30 such frames the capture is abandoned
// (logged). After the slot's fence the host compares the copies, one line per
// target and one summary:
//   ps41 n=<capture#> f=<frame> submitted=<n> rt=<index> surface=<handle> fmt=<VkFormat>
//        rect=<x>,<y>,<w>x<h> windowed=<0/1> px=<n> rgb_changed=<n> a_changed=<n>
//        any_changed=<n> write_mask=<RGBA nibble> masks=<rt0>,<rt1>,<rt2>,<rt3>
//        blend_enable=<0/1> blend=<control> a_before=<v>:<count>,... a_after=<v>:<count>,...
//        (8 most frequent values) da=<after-before>:<count>,... verdict=<no-op|alpha-only|rgb-written>
//   ps41-summary n=<capture#> f=<frame> bound=<colour attachment mask hex>
//        masks=<rt0>,<rt1>,<rt2>,<rt3> rts=<captured rts> changed=<rts that changed|->
//        skipped=<rt:reason,...|-> verdict=<no-op|alpha-only|rgb-written|unknown>
//   (summary verdict: no-op only if NO captured target changed and none was
//   skipped; unknown = nothing changed but a write-masked target was not copied)
// and writes <user folder>/nd_probe/ps41_<n>_rt<k>_{before,after}_alpha.pgm (the
// alpha channel, rect size) for a visual check. Rule (plan R0): no-op -> R4 removes the draw (or a constant under
// its mask); otherwise native transfer in P-A.
//
// R0, gta4_quest_nd_dump_shaders (or setprop debug.gta4.nd_dump_shaders 1;
// shaders register at load: set it before launch): when any deferred_lighting_*
// shader registers (R0: ps0/4/5/6/9/14/41 and vs1-6; R1 E12: all of them), its SPIR-V goes to
// <user folder>/nd_shaders/<name>_<hash>_<variant>.spv, variant = stock (the
// recompiler's output; pixel shaders already carry the native colour-output
// epilogue, as for gta4_native_dump_shaders), stock_late (its late module),
// final / final_late (what the device gets: legacy-mul, descriptor remap,
// watchdog, UBO constants, stereo eye patch, relaxed precision). Log:
//   shader-dump <name> hash=<16 hex> <variant> words=<n> -> <path>
// HLSL: spirv-cross --hlsl on the stock files (offline).
// R7 v2: the same dumps for every gta_*_vs* vertex shader too (BDA leftovers, nd-VS candidates such as
// gta_default_vs4); its "final" variant shows the C1a post-pass below when on.
//
// R7 v2 C1a, gta4_quest_nd_bda_fix 0/1/2 (or setprop debug.gta4.nd_bda_fix 0/1/2,
// which wins; default 1 after O-G PASS): the BDA-hole post-pass (quest/deferred/nd_spirv_clean.h, where the
// exactness argument is) on every stock early/late module right after apply_relaxed (UBO rewrite + stereo patch).
// Latched at the first shader
// registration: modules are built once per shader, so the value holds for the
// whole session (set it before launch; changing it later has no effect).
//   1  the fixed module replaces the stock one. Pipelines need no extra key: the
//      persistent pipeline recipes carry the module code hash
//      (NativeShader::module_code_hashes) and drop recipes built with the other setting.
//   2 "both": the stock modules stay exactly as at 0; the fixed early / late module (and, for pixel shaders, its
//      EarlyFragmentTests and colourless derivatives where the stock module has one) is kept as a variant in
//      NativeShader::nd_c1a_modules (same indices as module_code_hashes) by NdBdaKeepVariants. Nothing draws with
//      them until gta4_quest_nd_bda_live (live switch, pixel oracle O-C1a: quest/deferred/nd_af_oracle.inc)
//      selects them through the pipeline-key byte nd_geom_variant.
// Logcat GTA4ND:
//   bda-fix mode=<1|2> (gta4_quest_nd_bda_fix=<cvar> prop=<value|->)  once, when on
//   bda-variants: shaders=<n> modules=<n>   (mode 2, at 1, 2, 4 ... and every 256 shaders)
//   bda-fix refused <name> hash=<16 hex> <vs|ps> <early|late> camera=<0|1>-><0|1>
//       vs=<status>-><status> c15=<n>-><n> (a latent stereo bug, module left exactly as it is)
//   bda-fix <name> hash=<16 hex> <vs|ps> <early|late> c0=<n> shared0=<n> hole=<n>-><n>
//       bda_left=<n>      (only for shaders NdDumpShaderWanted selects)
//   bda-left <name> hash=<16 hex> <vs|ps> <early|late> loads=<n>  (first 64 modules that
//       still read a constant bank through a PSB pointer after the pass)
//   bda-fix: modules=<n> hole=<n> fixed=<n> refused=<n> c0_vs=<loads> c0_ps=<loads>
//       shared0=<loads> bda_left_modules=<n>   (at 1, 2, 4 ... and every 512 modules)
REXCVAR_DEFINE_UINT32(gta4_quest_nd_bda_fix, 1, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 C1a: move the constant-bank reads at byte offset 0 (VS c0, "
                      "shared word 0) from buffer-device-address loads to the uniform banks, "
                      "after the stereo patch, with a stereo-classifier audit. 1 = in the stock "
                      "modules; 2 = stock modules unchanged, fixed modules kept as variants for "
                      "gta4_quest_nd_bda_live. Read once at the first shader registration "
                      "(setprop debug.gta4.nd_bda_fix 0/1/2 wins). 0 = off")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

namespace {

bool NdDumpShaderWanted(std::string_view filename) {
  // R1 (spec E12): every deferred_lighting_ shader, not only the 13 R0 names
  // (vs0, ps1/2/3/7/8, ps27/28, vs17/18 ... are needed to decode the other light
  // families). R7 v2: and every gta_*_vs* vertex shader.
  const std::string_view name = NdShortName(filename);
  const bool gta_vs = name.substr(0, 4) == "gta_" && name.find("_vs") != std::string_view::npos;
  if (!gta_vs && filename.find("deferred_lighting_") == std::string_view::npos) return false;
  if (REXCVAR_GET(gta4_quest_nd_dump_shaders)) return true;
#if defined(__ANDROID__)
  char text[PROP_VALUE_MAX] = {};
  return __system_property_get("debug.gta4.nd_dump_shaders", text) > 0 && text[0] == '1';
#else
  return false;
#endif
}

void NdDumpShader(std::string_view filename, uint64_t hash, std::string_view variant,
                  const std::vector<uint32_t>& spirv) {
  if (spirv.empty()) return;
  static std::mutex mutex;  // shaders may register from more than one thread
  std::lock_guard<std::mutex> lock(mutex);
  const auto directory = rex::filesystem::GetUserFolder() / "nd_shaders";
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  const auto path =
      directory / fmt::format("{}_{:016X}_{}.spv", NdShortName(filename), hash, variant);
  bool written = false;
  if (FILE* file = std::fopen(path.string().c_str(), "wb")) {
    written = std::fwrite(spirv.data(), sizeof(uint32_t), spirv.size(), file) == spirv.size();
    std::fclose(file);
  }
  NdLog(fmt::format("shader-dump {} hash={:016X} {} words={} -> {}{}", NdShortName(filename), hash,
                    variant, spirv.size(), path.string(), written ? "" : " (write failed)"));
}

// R7 v2 C1a: gta4_quest_nd_bda_fix, latched once (see the header comment): 0, 1 or 2.
uint32_t NdBdaFixMode() {
  static const uint32_t latched = [] {
    uint32_t mode = std::min<uint32_t>(REXCVAR_GET(gta4_quest_nd_bda_fix), 2);
    std::string prop = "-";
#if defined(__ANDROID__)
    char text[PROP_VALUE_MAX] = {};
    if (__system_property_get("debug.gta4.nd_bda_fix", text) > 0 && text[0] >= '0' &&
        text[0] <= '2' && text[1] == 0) {
      prop = text;
      mode = uint32_t(text[0] - '0');
    }
#endif
    if (mode)
      NdLog(fmt::format("bda-fix mode={} (gta4_quest_nd_bda_fix={} prop={}){}", mode,
                        REXCVAR_GET(gta4_quest_nd_bda_fix), prop,
                        mode == 2 ? ": stock modules unchanged, fixed modules kept as variants "
                                    "(gta4_quest_nd_bda_live)"
                                  : ""));
    return mode;
  }();
  return latched;
}
bool NdBdaFixEnabled() { return NdBdaFixMode() != 0; }

// R7 v2 C1a: the post-pass hook (graphics_system.cpp, shader registration, after
// apply_relaxed of the stock early / late module). Off: one latched test.
// Mode 1: `spirv` is fixed in place. Mode 2 (S4): `spirv` stays as it is; the fixed module
// goes to *variant (left empty when the pass changes nothing or the audit refuses).
void NdBdaFixPostPass(std::vector<uint32_t>& spirv, bool vertex, std::string_view filename,
                      uint64_t hash, bool late, std::vector<uint32_t>* variant) {
  if (variant) variant->clear();
  if (!NdBdaFixEnabled() || spirv.empty()) [[likely]] return;
  // Mode 2: the pass runs on a copy; the stock words are never touched.
  std::vector<uint32_t> copy;
  const bool keep_variant = NdBdaFixMode() == 2 && variant;
  if (keep_variant) copy = spirv;
  std::vector<uint32_t>& words = keep_variant ? copy : spirv;
  NdBdaFixParams params;
  params.set = kDescriptorSetCount;
  params.vertex_registers = kVertexConstantsSize / 16;
  params.pixel_registers = kPixelConstantsSize / 16;
  params.shared_registers = uint32_t(sizeof(NativeSharedConstants) / 16);
  // Exactly the gates of apply_ubo_constants: the fix only reads through a
  // block that pass declared (and BindUboConstantBanks binds).
  params.banks = REXCVAR_GET(gta4_native_ubo_constants) && REXCVAR_GET(gta4_native_ubo_layout) &&
                 REXCVAR_GET(gta4_native_constant_align64);
  params.shared = params.banks && REXCVAR_GET(gta4_native_ubo_shared_constants);
  if (!params.banks) return;
  const NdBdaFixResult r = NdApplyBdaFix(words, vertex, params);

  static std::atomic<uint32_t> modules{0}, holes{0}, fixed{0}, refused{0}, left_modules{0};
  static std::atomic<uint64_t> c0_vs{0}, c0_ps{0}, shared0{0};
  const std::string_view name = NdShortName(filename);
  const char* stage = vertex ? "vs" : "ps";
  const char* which = late ? "late" : "early";
  if (r.hole_before) ++holes;
  if (r.refused) {
    ++refused;
    NdLog(fmt::format("bda-fix refused {} hash={:016X} {} {} camera={}->{} vs={}->{} c15={}->{}",
                      name, hash, stage, which, int(r.before.camera()), int(r.after.camera()),
                      ::quest_stereo::SpirvPatchStatusName(r.before.vs_status),
                      ::quest_stereo::SpirvPatchStatusName(r.after.vs_status), r.before.c15_loads,
                      r.after.c15_loads));
  } else if (r.bank_loads || r.shared_loads) {
    ++fixed;
    (vertex ? c0_vs : c0_ps) += r.bank_loads;
    shared0 += r.shared_loads;
  }
  if (NdDumpShaderWanted(filename))
    NdLog(fmt::format("bda-fix {} hash={:016X} {} {} c0={} shared0={} hole={}->{} bda_left={}",
                      name, hash, stage, which, r.bank_loads, r.shared_loads, r.hole_before,
                      r.refused ? r.hole_before : r.hole_after, r.bda_left));
  if (r.bda_left && ++left_modules <= 64)
    NdLog(fmt::format("bda-left {} hash={:016X} {} {} loads={}", name, hash, stage, which,
                      r.bda_left));
  const uint32_t n = ++modules;
  if ((n & (n - 1)) == 0 || n % 512 == 0)
    NdLog(fmt::format("bda-fix: modules={} hole={} fixed={} refused={} c0_vs={} c0_ps={} "
                      "shared0={} bda_left_modules={}",
                      n, holes.load(), fixed.load(), refused.load(), c0_vs.load(), c0_ps.load(),
                      shared0.load(), left_modules.load()));
  // Mode 2: keep the fixed module (only when the pass changed it and the audit agreed).
  if (keep_variant && !r.refused && (r.bank_loads || r.shared_loads)) {
    *variant = std::move(copy);
    if (NdDumpShaderWanted(filename))
      NdDumpShader(filename, hash, late ? "c1a_late" : "c1a", *variant);
  }
}

bool NdIs4ByteColorFormat(VkFormat format) {
  switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
      return true;
    default:
      return false;
  }
}

}  // namespace

// R7 v2 C1a live. Shader registration, right before the shader is published
// (graphics_system.cpp): with gta4_quest_nd_bda_fix=2 the fixed early / late SPIR-V
// NdBdaFixPostPass kept becomes VkShaderModules in shader.nd_c1a_modules, at the indices of
// module_code_hashes: 0 early, 1 late, and for pixel shaders 4 / 5 its EarlyFragmentTests
// and 8 / 9 its colourless derivative, each made exactly as the registration makes the
// stock one, and only where the stock module has that derivative (the pipeline path picks
// the derivative of the module it would use; nd_af_oracle.inc NdGeomSelectModules).
// Override modules get no variant (C1a never ran on them).
// Off (mode 0 / 1, or nothing fixed): nothing is created.
void Gta4NativeGraphicsSystem::NdBdaKeepVariants(
    NativeShader& shader, const std::array<std::vector<uint32_t>, 2>& fixed) {
  if (fixed[0].empty() && fixed[1].empty()) [[likely]] return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device =
      vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vulkan_device) return;
  const auto create = [&](const std::vector<uint32_t>& words, uint32_t index) {
    if (words.empty() || shader.nd_c1a_modules[index]) return;
    shader.nd_c1a_modules[index] = ui::vulkan::util::CreateShaderModule(
        vulkan_device, words.data(), words.size() * sizeof(uint32_t));
    if (shader.nd_c1a_modules[index]) shader.nd_c1a_mask |= uint16_t(1u << index);
  };
  for (uint32_t i = 0; i < 2; ++i) {
    if (fixed[i].empty()) continue;
    create(fixed[i], i);
    if (shader.stage != ShaderStage::kPixel) continue;
    if (shader.early_test_modules[i])
      if (auto early = AddSpirvEarlyFragmentTests(fixed[i])) create(*early, 4 + i);
    if (shader.colorless_modules[i])
      if (auto colorless = StripSpirvColorOutputs(fixed[i])) create(*colorless, 8 + i);
  }
  static std::atomic<uint32_t> shaders{0}, modules{0};
  modules += uint32_t(std::popcount(uint32_t(shader.nd_c1a_mask)));
  const uint32_t n = shader.nd_c1a_mask ? ++shaders : shaders.load();
  if (shader.nd_c1a_mask && ((n & (n - 1)) == 0 || n % 256 == 0))
    NdLog(fmt::format("bda-variants: shaders={} modules={}", n, modules.load()));
}

// DestroyShaderResources (after the pipeline compiler stopped): the variant modules.
void Gta4NativeGraphicsSystem::NdBdaDestroyModules() {
  NdAfMemberDestroyModules();  // R7 v2 A-full S10 (nd_af_member.inc): family modules, their thread
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device =
      vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vulkan_device) return;
  const auto& dfn = vulkan_device->functions();
  for (const auto& shader : shader_resources_) {
    for (VkShaderModule& module : shader->nd_c1a_modules) {
      if (module) dfn.vkDestroyShaderModule(vulkan_device->device(), module, nullptr);
      module = VK_NULL_HANDLE;
    }
    shader->nd_c1a_mask = 0;
  }
}

bool Gta4NativeGraphicsSystem::NdIsPs41(const NativeCommand& command) const {
  const NativeShader* ps =
      command.pipeline_state ? command.pipeline_state->pixel_shader_resource : nullptr;
  // R11 R2 (gta4_quest_r112 bit 1): the file-name test from the shader's class byte.
  return ps && (ps->hash == kNdPs41Hash || NdIsPs41File(ps));
}

bool Gta4NativeGraphicsSystem::NdProbePs41Capture(VkCommandBuffer command_buffer,
                                                  const NativeCommand& command,
                                                  const NativeRenderingTarget& target,
                                                  bool after) {
  if (!nd_) return false;
  NdState& s = *nd_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device =
      vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vulkan_device || !command_buffer) return false;
  const auto& dfn = vulkan_device->functions();
  const NativeFixedFunctionState& f = command.fixed_function_state;
  const auto cancel = [&](const std::string& reason) {
    NdLog(fmt::format("ps41 capture skipped: {} (frame {})", reason, s.frame));
    s.probe_before = false;
    s.probe_requested = false;  // write a new value to try again
    nd_probe_armed_ = false;
    return false;
  };
  if (!after) {
    s.probe_targets.clear();
    s.probe_skipped.clear();
    s.probe_bound = target.color_attachment_mask;
    for (uint32_t index = 0; index < 4; ++index)
      s.probe_masks[index] = NativeColorWriteMaskForTarget(f.color_write_mask, index);
    // Every bound target with a non-zero write mask; all bound ones if none has.
    uint32_t candidates = 0;
    for (uint32_t index = 0; index < kRenderTargetCount; ++index) {
      if ((target.color_attachment_mask & (1u << index)) && target.color_surfaces[index] &&
          NativeColorWriteMaskForTarget(f.color_write_mask, index))
        candidates |= 1u << index;
    }
    if (!candidates) {
      for (uint32_t index = 0; index < kRenderTargetCount; ++index)
        if ((target.color_attachment_mask & (1u << index)) && target.color_surfaces[index])
          candidates |= 1u << index;
    }
    if (!candidates) return cancel("no colour target");
    float offset[4], left[4], right[4];
    bool have_window = false;
#if REX_PLATFORM_ANDROID
    have_window = quest_stereo::NdEyeClipInfo(offset, left, right);
#else
    (void)offset;
    (void)right;
#endif
    VkDeviceSize total = 0;
    for (uint32_t index = 0; index < kRenderTargetCount; ++index) {
      if (!(candidates & (1u << index))) continue;
      const NativeSurfaceImage* surface = target.color_surfaces[index];
      const char* problem = nullptr;
      if (surface->samples != VK_SAMPLE_COUNT_1_BIT) problem = "msaa";
      else if (!NdIs4ByteColorFormat(surface->format)) problem = "format";
      else if (surface->layout == VK_IMAGE_LAYOUT_UNDEFINED || !surface->resource.image)
        problem = "no-content";
      if (problem) {
        s.probe_skipped += fmt::format("{}rt{}:{}", s.probe_skipped.empty() ? "" : ",", index,
                                       problem);
        continue;
      }
      NdState::ProbeTarget t;
      t.rt = index;
      t.surface = surface->descriptor.handle;
      t.format = surface->format;
      t.rect = {{0, 0}, {surface->width, surface->height}};
      if (have_window) {
        const int32_t x0 = std::max(0, int32_t(std::floor(left[0] * float(surface->width))));
        const int32_t y0 = std::max(0, int32_t(std::floor(left[1] * float(surface->height))));
        const int32_t x1 = std::min(int32_t(surface->width),
                                    int32_t(std::ceil(left[2] * float(surface->width))));
        const int32_t y1 = std::min(int32_t(surface->height),
                                    int32_t(std::ceil(left[3] * float(surface->height))));
        if (x1 > x0 && y1 > y0) {
          t.rect = {{x0, y0}, {uint32_t(x1 - x0), uint32_t(y1 - y0)}};
          t.windowed = true;
        }
      }
      t.bytes = VkDeviceSize(t.rect.extent.width) * t.rect.extent.height * 4;
      if (!t.bytes) {
        s.probe_skipped += fmt::format("{}rt{}:empty", s.probe_skipped.empty() ? "" : ",", index);
        continue;
      }
      t.offset = total;
      total += 2 * t.bytes;
      t.write_mask = NativeColorWriteMaskForTarget(f.color_write_mask, index);
      t.blend = f.blend_controls[index];
      t.blend_enable = (NativeBlendEnableMask(f.blend_controls, 1u << index) != 0) ? 1u : 0u;
      s.probe_targets.push_back(t);
    }
    if (s.probe_targets.empty())
      return cancel(fmt::format("no copyable colour target ({})", s.probe_skipped));
    if (s.probe_capacity < total) {
      if (s.probe_mapping) dfn.vkUnmapMemory(vulkan_device->device(), s.probe_memory);
      if (s.probe_buffer) dfn.vkDestroyBuffer(vulkan_device->device(), s.probe_buffer, nullptr);
      if (s.probe_memory) dfn.vkFreeMemory(vulkan_device->device(), s.probe_memory, nullptr);
      s.probe_mapping = nullptr;
      s.probe_buffer = VK_NULL_HANDLE;
      s.probe_memory = VK_NULL_HANDLE;
      s.probe_capacity = 0;
      if (!ui::vulkan::util::CreateDedicatedAllocationBuffer(
              vulkan_device, total, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
              ui::vulkan::util::MemoryPurpose::kReadback, s.probe_buffer, s.probe_memory,
              &s.probe_memory_type, &s.probe_allocation)) {
        s.probe_buffer = VK_NULL_HANDLE;
        s.probe_memory = VK_NULL_HANDLE;
        return cancel("readback buffer allocation failed");
      }
      if (dfn.vkMapMemory(vulkan_device->device(), s.probe_memory, 0, VK_WHOLE_SIZE, 0,
                          reinterpret_cast<void**>(&s.probe_mapping)) != VK_SUCCESS) {
        s.probe_mapping = nullptr;
        return cancel("readback buffer map failed");
      }
      s.probe_capacity = total;
    }
  } else if (!s.probe_before) {
    return false;
  }
  if (!s.probe_buffer) return cancel("no readback buffer");
  for (const NdState::ProbeTarget& t : s.probe_targets) {
    const NativeSurfaceImage* surface = target.color_surfaces[t.rt];
    if (!surface || surface->descriptor.handle != t.surface ||
        surface->layout == VK_IMAGE_LAYOUT_UNDEFINED || !surface->resource.image)
      return cancel(fmt::format("target rt{} changed between the copies", t.rt));
  }
  for (const NdState::ProbeTarget& t : s.probe_targets) {
    const NativeSurfaceImage* surface = target.color_surfaces[t.rt];
    const NativeImageLayoutSynchronization sync =
        ImageLayoutSynchronization(surface->layout, VK_IMAGE_ASPECT_COLOR_BIT);
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = sync.access;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.oldLayout = surface->layout;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = surface->resource.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    dfn.vkCmdPipelineBarrier(command_buffer, sync.stages, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &barrier);
    VkBufferImageCopy copy{};
    copy.bufferOffset = t.offset + (after ? t.bytes : 0);
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {t.rect.offset.x, t.rect.offset.y, 0};
    copy.imageExtent = {t.rect.extent.width, t.rect.extent.height, 1};
    dfn.vkCmdCopyImageToBuffer(command_buffer, surface->resource.image,
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.probe_buffer, 1, &copy);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.dstAccessMask = sync.access;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.newLayout = surface->layout;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, sync.stages, 0, 0,
                             nullptr, 0, nullptr, 1, &barrier);
  }
  if (!after) {
    s.probe_before = true;
    return true;
  }
  VkBufferMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  host.buffer = s.probe_buffer;
  host.offset = 0;
  host.size = VK_WHOLE_SIZE;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &host, 0, nullptr);
  s.probe_before = false;
  s.probe_pending = true;
  s.probe_slot = active_frame_slot_ & 1u;
  s.probe_frame = s.frame;
  s.probe_submitted = diagnostic_submitted_frame_;
  s.probe_requested = false;
  s.probe_misses = 0;
  nd_probe_armed_ = false;
  return true;
}

// The armed ps41 draw was reached but not recorded (lineage rejected, record
// failed): logged once per arm; NdEndFrame counts the miss.
void Gta4NativeGraphicsSystem::NdProbePs41Missed(const char* reason) {
  if (!nd_) return;
  NdState& s = *nd_;
  if (!s.probe_before || s.probe_miss_logged) return;
  s.probe_miss_logged = true;
  NdLog(fmt::format("ps41 capture deferred: {} (frame {}); retrying for up to 30 frames", reason,
                    s.frame));
}

void Gta4NativeGraphicsSystem::NdProbePs41Analyze() {
  NdState& s = *nd_;
  s.probe_pending = false;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device =
      vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vulkan_device || !s.probe_mapping) return;
  if (!(vulkan_device->memory_types().host_coherent & (1u << s.probe_memory_type))) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = s.probe_memory;
    range.offset = 0;
    range.size = VK_WHOLE_SIZE;
    vulkan_device->functions().vkInvalidateMappedMemoryRanges(vulkan_device->device(), 1, &range);
  }
  const uint32_t n = ++s.probe_count;
  const std::string masks = fmt::format("{:X},{:X},{:X},{:X}", s.probe_masks[0], s.probe_masks[1],
                                        s.probe_masks[2], s.probe_masks[3]);
  const auto top = [](const std::array<uint64_t, 256>& histogram) {
    std::vector<std::pair<uint64_t, int>> values;
    for (int v = 0; v < 256; ++v)
      if (histogram[v]) values.emplace_back(histogram[v], v);
    std::sort(values.rbegin(), values.rend());
    std::string text;
    for (size_t i = 0; i < values.size() && i < 8; ++i)
      text += fmt::format("{}{}:{}", i ? "," : "", values[i].second, values[i].first);
    if (values.size() > 8) text += fmt::format(",+{} values", values.size() - 8);
    return text.empty() ? std::string("-") : text;
  };
  const auto directory = rex::filesystem::GetUserFolder() / "nd_probe";
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  bool any_rgb = false, any_alpha = false;
  std::string rts, changed;
  for (const NdState::ProbeTarget& t : s.probe_targets) {
    const uint64_t pixels = uint64_t(t.rect.extent.width) * t.rect.extent.height;
    const uint8_t* before = s.probe_mapping + t.offset;
    const uint8_t* after = before + t.bytes;
    // Alpha is byte 3 of RGBA8 / BGRA8 (A2B10G10R10: the top 2 bits; compared as
    // whole words for "any", per byte otherwise).
    const bool packed10 = t.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ||
                          t.format == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
    const uint32_t alpha_mask = packed10 ? 0xC0000000u : 0xFF000000u;
    uint64_t rgb_changed = 0, a_changed = 0, any_changed = 0;
    std::array<uint64_t, 256> a_before{}, a_after{};
    std::map<int, uint64_t> delta;
    for (uint64_t i = 0; i < pixels; ++i) {
      const uint8_t* b = before + i * 4;
      const uint8_t* a = after + i * 4;
      uint32_t wb, wa;
      std::memcpy(&wb, b, 4);
      std::memcpy(&wa, a, 4);
      const bool rgb = ((wb ^ wa) & ~alpha_mask) != 0;
      const bool alpha = ((wb ^ wa) & alpha_mask) != 0;
      rgb_changed += rgb;
      a_changed += alpha;
      any_changed += rgb || alpha;
      ++a_before[b[3]];
      ++a_after[a[3]];
      if (alpha) ++delta[int(a[3]) - int(b[3])];
    }
    std::vector<std::pair<uint64_t, int>> deltas;
    for (const auto& [d, count] : delta) deltas.emplace_back(count, d);
    std::sort(deltas.rbegin(), deltas.rend());
    std::string delta_text;
    for (size_t i = 0; i < deltas.size() && i < 8; ++i)
      delta_text += fmt::format("{}{}:{}", i ? "," : "", deltas[i].second, deltas[i].first);
    const char* verdict = !any_changed ? "no-op" : !rgb_changed ? "alpha-only" : "rgb-written";
    any_rgb |= rgb_changed != 0;
    any_alpha |= a_changed != 0;
    rts += fmt::format("{}{}", rts.empty() ? "" : ",", t.rt);
    if (any_changed) changed += fmt::format("{}{}", changed.empty() ? "" : ",", t.rt);
    NdLog(fmt::format(
        "ps41 n={} f={} submitted={} rt={} surface={:08X} fmt={} rect={},{},{}x{} windowed={} "
        "px={} rgb_changed={} a_changed={} any_changed={} write_mask={:X} masks={} "
        "blend_enable={} blend={:08X} a_before={} a_after={} da={} verdict={}",
        n, s.probe_frame, s.probe_submitted, t.rt, t.surface, int(t.format), t.rect.offset.x,
        t.rect.offset.y, t.rect.extent.width, t.rect.extent.height, int(t.windowed), pixels,
        rgb_changed, a_changed, any_changed, t.write_mask, masks, t.blend_enable, t.blend,
        top(a_before), top(a_after), delta_text.empty() ? std::string("-") : delta_text,
        verdict));
    // Alpha planes as PGM, for a look at the mask.
    for (int which = 0; which < 2; ++which) {
      const auto path = directory / fmt::format("ps41_{}_rt{}_{}_alpha.pgm", n, t.rt,
                                                which ? "after" : "before");
      FILE* file = std::fopen(path.string().c_str(), "wb");
      if (!file) continue;
      std::fprintf(file, "P5\n%u %u\n255\n", t.rect.extent.width, t.rect.extent.height);
      const uint8_t* source = which ? after : before;
      std::vector<uint8_t> row(t.rect.extent.width);
      for (uint32_t y = 0; y < t.rect.extent.height; ++y) {
        for (uint32_t x = 0; x < t.rect.extent.width; ++x)
          row[x] = source[(uint64_t(y) * t.rect.extent.width + x) * 4 + 3];
        std::fwrite(row.data(), 1, row.size(), file);
      }
      std::fclose(file);
    }
  }
  const char* verdict = any_rgb                       ? "rgb-written"
                        : any_alpha                   ? "alpha-only"
                        : !s.probe_skipped.empty()    ? "unknown"
                                                      : "no-op";
  NdLog(fmt::format("ps41-summary n={} f={} bound={:X} masks={} rts={} changed={} skipped={} "
                    "verdict={}",
                    n, s.probe_frame, s.probe_bound, masks, rts.empty() ? std::string("-") : rts,
                    changed.empty() ? std::string("-") : changed,
                    s.probe_skipped.empty() ? std::string("-") : s.probe_skipped, verdict));
  NdLog(fmt::format("ps41 n={} alpha planes -> {}", n, directory.string()));
}

// ============================================================================
// R7 in-game probes E2 / E3 / E4. They measure the title itself: where the ~3.6 us
// per G-buffer draw per eye goes (geometry, bin repeat, draw packet, state). One
// probe at a time: geom > tinycap > split when more than one cvar is set (logged).
// All cvars are hot-reloadable (live_cvars.txt), default 0, latched once per
// recorded frame (NdLatch -> NdR7Latch). Off, the hooks cost one pointer compare
// (nd_r7_draw_ == &command, null) per draw and one cvar read per frame in
// EnsureFrameConstantArenaCapacity; nd_r7_ stays null.
//
// Which draws: G-buffer draws by target (NdClassifyDraw, nd_common.inc: what the
// R0 census and statistics call G-buffer), recorded by RecordIndexedPrimitive,
// not temporal (temporal_scene_binding / temporal_instance / temporal-shader
// target) and not a diagnostic trace draw (fire / bulb / phone / tv). A merged
// indexed run is one draw (r7_probes.sh turns the merges off). Chosen in
// NdBeforeDraw while the left eye records; every command a probe adds or changes
// goes through the stereo tape's W-hooks, so the right eye replays the same draws,
// instance counts, binds and scissors (with its own eye-window clamp): all counts
// below are per eye.
//
//  * E2 gta4_quest_nd_geom_probe k (1..4; the design runs 1, 2, 4): an eligible
//    draw is recorded with instanceCount = k. Eligible: host triangle list (guest
//    list, or quad list / fan expanded to a list), no blend on any RT, depth test
//    and write with LEQUAL or GEQUAL, stencil off or stable per face (write mask
//    0, or ALWAYS with pass KEEP / ZERO / REPLACE and depth-fail KEEP or equal to
//    pass), a VS that reads neither VertexIndex nor InstanceIndex
//    (NativeShader::uses_vertex_index), no occlusion query open (fire /
//    translucency / water). Binding 15 (the instance-rate default-attribute
//    record: 16 zero bytes at offset 0 of the upload buffer) is bound to a zero
//    buffer of 4 strides for these draws, so copy i reads zeros as copy 0 always
//    did (it would otherwise read upload data at i * 16). k = 1 records the same
//    rebinding: T(1) is the reference of the fit, T(1) - off the cost of the rebind.
//    Exact (byte-identical image): copy i runs the same VS on the same inputs, so
//    it rasterizes the same fragments with the same depth, colour, coverage and
//    discard. Let m be the depth-test winner of a sample after copy 0 (max for
//    GEQUAL, min for LEQUAL). A copy-i fragment passes iff its depth equals m;
//    those write in the same primitive order and the last of them is the last
//    fragment copy 0 wrote, so colour and depth stay. Stencil: whether the LAST
//    fragment of the draw passes the depth test is the same in every copy (in
//    copy 0 it passed iff its depth was m), and every write is the same constant
//    (ref or 0) under an ALWAYS test, so the value stays (pass KEEP with
//    depth-fail REPLACE would not: excluded). Occlusion-query draws are excluded
//    because k copies multiply the sample count the title reads back (visibility,
//    hence the image, of later frames).
//    Fit (offline, r7_probes.sh): per stage (binning, render) per eye
//    T(k) = max(CP, k * G) and T(k) = CP + k * G; G = geometry of the probed draws.
//  * E3 gta4_quest_nd_tinycap 1: chosen G-buffer draws (triangle topologies, no
//    occlusion query) are capped to 3 indices (one triangle) and get the scissor
//    1x1 at the top-left corner of the intersection of the two eye windows (both
//    eyes' tape clamps keep that pixel; frames without windows: (0, 0)); the draw
//    count is unchanged. The scissor is replaced in BindCommonDrawState BEFORE
//    the dynamic state cache compares it, so the cache holds what is bound:
//    consecutive tiny draws dedupe, the next normal draw re-emits its own scissor;
//    an empty original scissor stays empty. NOT exact by design (the cap removes
//    the geometry, like gta4_quest_debug_index_cap): measurement only. Run it with
//    gta4_quest_debug_index_cap 3 and compare with the cap alone: the only
//    difference is then the scissor; render(cap 3) - render(tinycap) = bin repeat.
//  * E4 gta4_quest_nd_split_probe m (1..3): every chosen G-buffer draw whose host
//    triangle list has >= 2 triangles is drawn as two consecutive vkCmdDrawIndexed,
//    split after triangle floor(n / 2) (after gta4_quest_debug_index_cap when set:
//    cap 6 gives 3 + 3; shorter draws are drawn whole and counted). m = 1: nothing
//    between the halves (delta = c_pkt). m = 2: before the second half the same
//    stencil reference / compare / write masks (3 commands; 6 with separate faces),
//    the push constants, set 2 (3 dynamic UBOs) on FRESH arena copies of the same
//    bank bytes (the push addresses point at the copies too), the vertex buffers
//    the draw uses (+ binding 15) and the index buffer (delta = c_pkt + c_state).
//    m = 3: as 2 without set 2, the push re-sends the same addresses (splits
//    c_state into constants and the rest). Exact: the same primitives in the same
//    order (Vulkan primitive order runs across draws; no translated shader reads
//    PrimitiveID; VertexIndex is still index + vertexOffset, InstanceIndex 0), and
//    every re-issued state is byte-identical to what is bound: the copies hold the
//    same bytes over the range the shaders read (the upload prefix,
//    NativeConstantUploadPrefix, as the title's own uploads; the whole shared
//    bank). Occlusion queries are fine (same samples). The copies come from the
//    slot's constant arena, whose capacity EnsureFrameConstantArenaCapacity raises
//    by three banks per draw while m = 2 is set (NdR7SplitArenaDraws, at most 2048
//    draws, never past maxStorageBufferRange), so the title's own reservations
//    never run short; a draw past that reservation (or a frame whose capacity pass
//    ran before the cvar changed) records the m = 3 commands and is counted
//    (no_room). The copies read the ring / arena mappings on the CPU (cpu_us in
//    the log): judge m = 2 by the GPU stages, not by fps.
// Log (logcat GTA4ND): "r7probe armed ..." on every change of setting (what is
// affected, exact or not), "r7probe frame ..." for the first probed frame with
// G-buffer draws, "r7probe avg ..." every 300 probed frames and when the setting
// changes (per-frame means, per eye).

REXCVAR_DEFINE_UINT32(gta4_quest_nd_geom_probe, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 E2: eligible G-buffer draws (opaque triangle lists, depth "
                      "test+write LEQUAL/GEQUAL, stable stencil) recorded with instanceCount = k, "
                      "binding 15 on a zero buffer; image exact; logcat GTA4ND r7probe. 0 = off")
    .range(0, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_tinycap, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 E3: G-buffer draws capped to 3 indices with a 1x1 scissor at the "
                      "eye-window corner (draw count unchanged); breaks the image (measurement); "
                      "pair with gta4_quest_debug_index_cap 3. 0 = off")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_split_probe, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 E4: each G-buffer triangle-list draw split into two consecutive "
                      "draws; 1 nothing between, 2 + stencil/push/set 2 on fresh bank copies/VB/IB, "
                      "3 as 2 without set 2; image exact. 0 = off")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {

enum NdR7Mode : uint8_t { kNdR7Off, kNdR7Geom, kNdR7Tiny, kNdR7Split };
constexpr const char* kNdR7ModeNames[] = {"off", "geom", "tinycap", "split"};
constexpr uint32_t kNdR7MaxArenaDraws = 2048;  // ~1050 G-buffer draws per frame (census)
constexpr uint32_t kNdR7LogFrames = 300;

// One stencil face leaves the same value whatever the number of copies of a draw
// (E2 above): no writes, or a constant write under an ALWAYS test (Xenos:
// function 7 always; ops 0 keep, 1 zero, 2 replace).
constexpr bool NdR7StencilFaceStable(uint32_t write_mask, uint32_t function, uint32_t pass,
                                     uint32_t depth_fail) {
  return !(write_mask & 0xFFu) ||
         (function == 7 && pass <= 2 && (depth_fail == 0 || depth_fail == pass));
}

template <typename Handle>
Handle NdR7Handle(uint64_t identity) {  // inverse of NativeVulkanHandleIdentity
  if constexpr (std::is_pointer_v<Handle>) {
    return reinterpret_cast<Handle>(uintptr_t(identity));
  } else {
    return Handle(identity);
  }
}

}  // namespace

struct Gta4NativeGraphicsSystem::NdR7State {
  uint8_t mode = kNdR7Off;
  uint32_t value = 0;            // k (geom), 1 (tinycap), m (split)
  uint32_t key = 0;              // mode << 8 | value of the last latch (arm / disarm logs)
  bool conflict_logged = false;
  NativeUploadBuffer zero_vb{};  // E2: binding 15 of the instanced copies
  bool zero_vb_failed = false;
  bool windows = false;          // E3: this frame's eye windows (normalized x0, y0, x1, y1)
  float left[4] = {}, right[4] = {};
  uint32_t split_budget = 0;     // E4 m=2: draws' worth of bank copies reserved this frame
  uint64_t copy_serial = 0;      // E4 m=2: arena identities of the fresh copies
  struct Counters {
    uint64_t draws = 0;          // draw commands seen (NdBeforeDraw)
    uint64_t gbuf = 0;           // of them G-buffer (NdClassifyDraw)
    uint64_t chosen = 0;         // chosen in NdBeforeDraw (and not dropped for a query)
    uint64_t probed = 0;         // recorded by NdR7Draw
    uint64_t indices = 0;        // index count of the probed draws (after any cap), per copy
    uint64_t instances = 0;      // E2: instances drawn
    // G-buffer draws not chosen, by the first reason.
    uint64_t not_indexed = 0, not_list = 0, blend = 0, depth = 0, stencil = 0, vidx = 0;
    uint64_t query = 0, temporal = 0, other = 0;
    uint64_t tiny_scissor = 0, tiny_right_empty = 0;  // E3: scissors replaced; no pixel in both windows
    uint64_t short_draws = 0;    // E4: < 2 triangles, drawn whole
    uint64_t set2 = 0, no_room = 0, no_source = 0, no_alloc = 0, no_ubo = 0;  // E4 m=2
    uint64_t copy_bytes = 0, cpu_ns = 0;  // E4 m >= 2: bank bytes copied, time in the state emission
    void Add(const Counters& o) {
      draws += o.draws; gbuf += o.gbuf; chosen += o.chosen; probed += o.probed;
      indices += o.indices; instances += o.instances;
      not_indexed += o.not_indexed; not_list += o.not_list; blend += o.blend; depth += o.depth;
      stencil += o.stencil; vidx += o.vidx; query += o.query; temporal += o.temporal;
      other += o.other; tiny_scissor += o.tiny_scissor; tiny_right_empty += o.tiny_right_empty;
      short_draws += o.short_draws; set2 += o.set2; no_room += o.no_room;
      no_source += o.no_source; no_alloc += o.no_alloc; no_ubo += o.no_ubo;
      copy_bytes += o.copy_bytes; cpu_ns += o.cpu_ns;
    }
    std::string Text(uint8_t mode, uint32_t frames) const {
      const double n = double(std::max<uint32_t>(frames, 1));
      std::string text = fmt::format(
          "draws={:.1f} gbuf={:.1f} chosen={:.1f} probed={:.1f} indices={:.0f}", draws / n,
          gbuf / n, chosen / n, probed / n, indices / n);
      if (mode == kNdR7Geom) text += fmt::format(" instances={:.1f}", instances / n);
      if (mode == kNdR7Split) text += fmt::format(" draws_added={:.1f}", probed / n);
      text += fmt::format(
          " excl: not_indexed={:.1f} not_list={:.1f} blend={:.1f} depth={:.1f} stencil={:.1f} "
          "vidx={:.1f} query={:.1f} temporal={:.1f} other={:.1f}",
          not_indexed / n, not_list / n, blend / n, depth / n, stencil / n, vidx / n, query / n,
          temporal / n, other / n);
      if (mode == kNdR7Tiny)
        text += fmt::format(" scissors={:.1f} right_eye_empty={:.1f}", tiny_scissor / n,
                            tiny_right_empty / n);
      if (mode == kNdR7Split)
        text += fmt::format(" short={:.1f} set2_fresh={:.1f} no_room={:.1f} no_source={:.1f} "
                            "no_alloc={:.1f} no_ubo_set={:.1f} copy_kb={:.1f} cpu_us={:.0f}",
                            short_draws / n, set2 / n, no_room / n, no_source / n, no_alloc / n,
                            no_ubo / n, copy_bytes / n / 1024.0, cpu_ns / n / 1000.0);
      return text;
    }
  };
  Counters frame{}, window{};
  uint32_t window_frames = 0;
  bool first_frame_logged = false;
  bool budget_retry_used = false;  // E4 m=2: one 'frame' line retry after a budget-0 frame
};

// EnsureFrameConstantArenaCapacity (before RecordNativeFrame of the same slot):
// with gta4_quest_nd_split_probe 2 (and no probe before it in priority), room for
// three fresh banks per draw, bounded by the bytes left under maxStorageBufferRange.
uint32_t Gta4NativeGraphicsSystem::NdR7SplitArenaDraws(size_t draw_count, VkDeviceSize room) {
  nd_r7_arena_draws_ = 0;
  if (REXCVAR_GET(gta4_quest_nd_split_probe) != 2 || REXCVAR_GET(gta4_quest_nd_geom_probe) ||
      REXCVAR_GET(gta4_quest_nd_tinycap))
    return 0;
  const VkDeviceSize alignment = NativeConstantArenaAlignment();
  const VkDeviceSize per_draw = kVertexConstantsSize + kPixelConstantsSize +
                                sizeof(NativeSharedConstants) + 3 * alignment;
  // EnsureFrameConstantArenaCapacity rounds the total up to the growth granularity
  // and fails above maxStorageBufferRange: leave one granularity of the free room
  // unused (plus one draw for the alignment of the first copy, below).
  room = room > kNativeConstantArenaGrowthGranularity ? room - kNativeConstantArenaGrowthGranularity
                                                      : 0;
  const uint64_t fits = per_draw ? room / per_draw : 0;
  nd_r7_arena_draws_ = uint32_t(std::min<uint64_t>(
      {uint64_t(draw_count), uint64_t(kNdR7MaxArenaDraws), fits > 0 ? fits - 1 : 0}));
  return nd_r7_arena_draws_;
}

bool Gta4NativeGraphicsSystem::NdR7Latch() {
  nd_r7_frame_ = false;
  nd_r7_draw_ = nullptr;
  const uint32_t budget = nd_r7_arena_draws_;
  nd_r7_arena_draws_ = 0;
  const uint32_t geom = REXCVAR_GET(gta4_quest_nd_geom_probe);
  const uint32_t tiny = REXCVAR_GET(gta4_quest_nd_tinycap);
  const uint32_t split = REXCVAR_GET(gta4_quest_nd_split_probe);
  if (!geom && !tiny && !split && !nd_r7_) return false;
  if (!nd_r7_) nd_r7_ = std::make_shared<NdR7State>();
  NdR7State& r = *nd_r7_;
  uint8_t mode = geom ? kNdR7Geom : tiny ? kNdR7Tiny : split ? kNdR7Split : kNdR7Off;
  const uint32_t value = geom ? std::min<uint32_t>(geom, 4) : tiny ? 1u : std::min<uint32_t>(split, 3);
  const int set = int(geom != 0) + int(tiny != 0) + int(split != 0);
  if (set > 1 && !r.conflict_logged) {
    NdLog(fmt::format("r7probe: geom={} tinycap={} split={} set together; only {} runs (priority "
                      "geom > tinycap > split)",
                      geom, tiny, split, kNdR7ModeNames[mode]));
  }
  r.conflict_logged = set > 1;
  if (mode == kNdR7Geom && !r.zero_vb.buffer && !r.zero_vb_failed) {
    // 4 strides of zeros (k <= 4); the stride is the one pipelines declare for binding 15.
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* vulkan_device =
        vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
    const uint32_t stride =
        vulkan_device ? NativeDefaultVertexStride(
                            vulkan_device->properties().minVertexInputBindingStrideAlignment,
                            vulkan_device->properties().maxVertexInputBindingStride)
                      : 0;
    const VkDeviceSize bytes = std::max<VkDeviceSize>(256, VkDeviceSize(4) * stride);
    if (!vulkan_device || !stride || !CreateNativeUploadBuffer(bytes, r.zero_vb, false)) {
      r.zero_vb = {};
      r.zero_vb_failed = true;
      NdLog("r7probe: geom probe off: the zero vertex buffer could not be created");
    } else {
      std::memset(r.zero_vb.mapping, 0, size_t(bytes));
      VkMappedMemoryRange range{};
      range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
      range.memory = r.zero_vb.memory;
      range.size = VK_WHOLE_SIZE;
      vulkan_device->functions().vkFlushMappedMemoryRanges(vulkan_device->device(), 1, &range);
    }
  }
  if (mode == kNdR7Geom && !r.zero_vb.buffer) mode = kNdR7Off;
  const uint32_t key = mode == kNdR7Off ? 0u : (uint32_t(mode) << 8 | value);
  if (key != r.key) {
    if (r.key && r.window_frames)
      NdLog(fmt::format("r7probe avg {} {} over {} frames (per eye): {}", kNdR7ModeNames[r.mode],
                        r.value, r.window_frames, r.window.Text(r.mode, r.window_frames)));
    r.window = {};
    r.window_frames = 0;
    r.first_frame_logged = false;
    r.budget_retry_used = false;
    r.key = key;
    switch (mode) {
      case kNdR7Geom:
        NdLog(fmt::format(
            "r7probe armed: E2 gta4_quest_nd_geom_probe k={}: eligible G-buffer draws (indexed "
            "host triangle lists, no blend, depth test+write LEQUAL/GEQUAL, stable stencil, VS "
            "without VertexIndex/InstanceIndex, no occlusion query, not temporal/diagnostic) "
            "recorded with instanceCount={}, binding 15 on a zero buffer; image exact; draw count "
            "per eye unchanged, instances per eye in 'r7probe frame' (right eye = left tape)",
            value, value));
        break;
      case kNdR7Tiny:
        NdLog("r7probe armed: E3 gta4_quest_nd_tinycap: G-buffer draws (indexed triangles, no "
              "occlusion query, not temporal/diagnostic) capped to 3 indices + scissor 1x1 at the "
              "corner of both eye windows; draw count per eye unchanged; NOT exact (measurement; "
              "pair with gta4_quest_debug_index_cap 3 and compare with the cap alone)");
        break;
      case kNdR7Split:
        NdLog(fmt::format(
            "r7probe armed: E4 gta4_quest_nd_split_probe m={}: G-buffer indexed triangle-list "
            "draws with >= 2 triangles drawn as two consecutive draws (split at triangle n/2){}; "
            "image exact; draws per eye +1 per split (count in 'r7probe frame')",
            value,
            value == 1   ? ", nothing between the halves"
            : value == 2 ? ", second half after stencil(3) + push + set 2 on fresh copies of the "
                           "same bank bytes + VB + IB"
                         : ", second half after stencil(3) + push (same addresses) + VB + IB, "
                           "no set 2"));
        break;
      default:
        NdLog("r7probe off");
        break;
    }
  }
  r.mode = mode;
  r.value = value;
  if (mode == kNdR7Off) return false;
  r.frame = {};
  r.split_budget = mode == kNdR7Split && value == 2 ? budget : 0;
  r.windows = false;
#if REX_PLATFORM_ANDROID
  if (mode == kNdR7Tiny) {
    float offset[4];
    r.windows = quest_stereo::NdEyeClipInfo(offset, r.left, r.right);
  }
#endif
  nd_r7_frame_ = true;
  return true;
}

void Gta4NativeGraphicsSystem::NdR7EndFrame() {
  nd_r7_draw_ = nullptr;
  const bool frame = nd_r7_frame_;
  nd_r7_frame_ = false;
  if (!frame || !nd_r7_) return;
  NdR7State& r = *nd_r7_;
  r.window.Add(r.frame);
  ++r.window_frames;
  if (!r.first_frame_logged && r.frame.gbuf) {
    // E4 m=2: the arena room is reserved in EnsureFrameConstantArenaCapacity, the mode
    // latched later in the same frame; a hot reload between the two gives a frame with
    // budget 0 (every split draw no_room). Skip that one frame for the 'frame' line; a
    // budget that stays 0 is logged on the next frame (budget=0 in the line).
    const bool split2 = r.mode == kNdR7Split && r.value == 2;
    if (split2 && !r.split_budget && !r.budget_retry_used) {
      r.budget_retry_used = true;
    } else {
      r.first_frame_logged = true;
      NdLog(fmt::format("r7probe frame {} {} f={} (per eye): {}{}", kNdR7ModeNames[r.mode],
                        r.value, nd_ ? nd_->frame : 0u, r.frame.Text(r.mode, 1),
                        split2 ? fmt::format(" budget={}", r.split_budget) : std::string()));
    }
  }
  if (r.window_frames >= kNdR7LogFrames) {
    NdLog(fmt::format("r7probe avg {} {} over {} frames (per eye): {}", kNdR7ModeNames[r.mode],
                      r.value, r.window_frames, r.window.Text(r.mode, r.window_frames)));
    r.window = {};
    r.window_frames = 0;
  }
}

void Gta4NativeGraphicsSystem::NdR7Destroy() {
  nd_r7_draw_ = nullptr;
  nd_r7_frame_ = false;
  if (!nd_r7_) return;
  if (nd_r7_->zero_vb.buffer || nd_r7_->zero_vb.memory) DestroyNativeUploadBuffer(nd_r7_->zero_vb);
  nd_r7_.reset();
}

// NdBeforeDraw (every draw command of a probed frame, title order, before any of
// its recording): classify, choose.
void Gta4NativeGraphicsSystem::NdR7BeforeDraw(const NativeCommand& command,
                                              const NativeRenderingTarget& target) {
  if (!nd_r7_ || !nd_) return;
  NdR7State& r = *nd_r7_;
  NdR7State::Counters& f = r.frame;
  ++f.draws;
  // Every draw, so the frame's G-buffer state follows title order (idempotent per draw).
  // SH0 P-S2 / P-S3 (nd_sh_probe.inc, gta4_quest_nd_sh_probe & 8): shadow-window draws INSTEAD of the
  // G-buffer's ("gbuf" counts them then).
  const bool nd_sht_scope = nd_sht_probe_scope_ && NdShtProbeScopeDraw(command);
  if (NdClassifyDraw(command, target) != kNdClassGbuf || nd_sht_probe_scope_) {
    if (!nd_sht_scope) return;
  }
  ++f.gbuf;
  if (command.type != CommandType::kDrawIndexedPrimitive || !command.pipeline_state ||
      !command.index_buffer || !command.shader_state) {
    ++f.not_indexed;
    return;
  }
  if (command.temporal_scene_binding || command.temporal_instance || target.temporal_shader ||
      command.fire_trace || command.bulb_trace || command.phone_trace || command.tv_trace) {
    ++f.temporal;
    return;
  }
  DrawIndexedPrimitiveCommand draw{};
  if (command.bytes.size() < sizeof(draw)) {
    ++f.other;
    return;
  }
  std::memcpy(&draw, command.bytes.data(), sizeof(draw));
  const bool host_list = draw.primitive_type == uint32_t(xenos::PrimitiveType::kTriangleList) ||
                         draw.primitive_type == uint32_t(xenos::PrimitiveType::kQuadList) ||
                         draw.primitive_type == uint32_t(xenos::PrimitiveType::kTriangleFan);
  const bool triangles =
      host_list || draw.primitive_type == uint32_t(xenos::PrimitiveType::kTriangleStrip);
  const NativeFixedFunctionState& x = command.fixed_function_state;
  switch (r.mode) {
    case kNdR7Geom: {
      if (!host_list) {
        ++f.not_list;
        return;
      }
      if (NativeBlendEnableMask(x.blend_controls, 0xFu)) {
        ++f.blend;
        return;
      }
      if (!x.depth_enable || !x.depth_write_enable ||
          (x.depth_function != 3 && x.depth_function != 6)) {
        ++f.depth;
        return;
      }
      const bool stencil_stable =
          !x.stencil_enable ||
          (NdR7StencilFaceStable(x.stencil_write_mask, x.stencil_function, x.stencil_pass,
                                 x.stencil_depth_fail) &&
           (!x.two_sided_stencil ||
            NdR7StencilFaceStable(x.back_stencil_write_mask, x.ccw_stencil_function,
                                  x.ccw_stencil_pass, x.ccw_stencil_depth_fail)));
      // (SH0: a shadow occluder's EQUAL test with all-KEEP ops never writes the stencil either.)
      if (!stencil_stable && !(nd_sht_scope && NdShtProbeStencilStable(command))) {
        ++f.stencil;
        return;
      }
      const NativeShader* vs = command.pipeline_state->vertex_shader_resource;
      // uses_vertex_index scans only the stock module; an accepted override VS (its own
      // SPIR-V) is not scanned, so it could read InstanceIndex: excluded.
      if (!vs || vs->uses_vertex_index || vs->override_entry) {
        ++f.vidx;
        return;
      }
      break;
    }
    case kNdR7Tiny:
      if (!triangles) {
        ++f.not_list;
        return;
      }
      break;
    case kNdR7Split:
      if (!host_list) {
        ++f.not_list;
        return;
      }
      break;
    default:
      return;
  }
  ++f.chosen;
  nd_r7_draw_ = &command;
}

// The record loop, after the draw's queries began: E2 / E3 leave a draw an
// occlusion query counts alone (E4 keeps it: the same samples).
void Gta4NativeGraphicsSystem::NdR7QueryActive() {
  if (!nd_r7_ || nd_r7_->mode == kNdR7Split) return;
  nd_r7_draw_ = nullptr;
  --nd_r7_->frame.chosen;
  ++nd_r7_->frame.query;
}

// RecordIndexedPrimitive, binding 15 of the chosen draw.
VkBuffer Gta4NativeGraphicsSystem::NdR7DefaultVertexBuffer(VkBuffer upload_buffer) {
  return nd_r7_ && nd_r7_->mode == kNdR7Geom && nd_r7_->zero_vb.buffer ? nd_r7_->zero_vb.buffer
                                                                        : upload_buffer;
}

// BindCommonDrawState, the chosen draw's scissor (physical pixels of the target)
// before the dynamic state cache sees it.
void Gta4NativeGraphicsSystem::NdR7Scissor(VkRect2D& scissor, uint32_t width, uint32_t height) {
  if (!nd_r7_ || nd_r7_->mode != kNdR7Tiny) return;
  NdR7State& r = *nd_r7_;
  if (!scissor.extent.width || !scissor.extent.height) return;  // draws nothing: stays so
  // The stereo tape's eye-window rectangle (stereo_tape.cpp EyeWindowRect).
  const auto window = [&](const float* f, int32_t rect[4]) {
    if (width < 32 || height < 32) return false;
    rect[0] = std::max(int32_t(std::floor(f[0] * float(width))), 0);
    rect[1] = std::max(int32_t(std::floor(f[1] * float(height))), 0);
    rect[2] = std::min(int32_t(std::ceil(f[2] * float(width))), int32_t(width));
    rect[3] = std::min(int32_t(std::ceil(f[3] * float(height))), int32_t(height));
    return rect[2] > rect[0] && rect[3] > rect[1];
  };
  int32_t x = 0, y = 0;
  int32_t l[4], rr[4];
  if (r.windows && window(r.left, l)) {
    if (window(r.right, rr) && std::max(l[0], rr[0]) < std::min(l[2], rr[2]) &&
        std::max(l[1], rr[1]) < std::min(l[3], rr[3])) {
      x = std::max(l[0], rr[0]);
      y = std::max(l[1], rr[1]);
    } else {
      x = l[0];  // the right eye's clamp leaves an empty scissor (counted)
      y = l[1];
      ++r.frame.tiny_right_empty;
    }
  }
  scissor = {{x, y}, {1, 1}};
  ++r.frame.tiny_scissor;
}

// RecordIndexedPrimitive, in place of its vkCmdDrawIndexed for the chosen draw
// (index_count after gta4_quest_debug_index_cap). false = record the draw as usual.
bool Gta4NativeGraphicsSystem::NdR7Draw(VkCommandBuffer command_buffer, const NativeCommand& command,
                                        uint32_t index_count, uint32_t first_index,
                                        int32_t base_vertex, VkBuffer index_buffer,
                                        VkDeviceSize index_offset, VkIndexType index_type,
                                        const bool* required_streams) {
  if (!nd_r7_ || !index_count) return false;
  NdR7State& r = *nd_r7_;
  NdR7State::Counters& f = r.frame;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  switch (r.mode) {
    case kNdR7Geom: {
      // Binding 15 again, past the dedupe of BindNativeVertexBuffer: the stereo tape keeps
      // only bindings 0..7 in a scope's start state, so a bind deduped at the start of a
      // scope would leave the right-eye replay on the binding the previous scope ended
      // with (upload_buffer_: copies 1..k-1 would read frame data instead of zeros). Every
      // probed draw carries its bind on the tape, for every k (T(1) included). The cache
      // already holds zero_vb (hook in RecordIndexedPrimitive).
      const VkDeviceSize zero_offset = 0;
      dfn.vkCmdBindVertexBuffers(command_buffer, kDefaultVertexBinding, 1, &r.zero_vb.buffer,
                                 &zero_offset);
      dfn.vkCmdDrawIndexed(command_buffer, index_count, r.value, first_index, base_vertex, 0);
      ++f.probed;
      f.indices += index_count;
      f.instances += r.value;
      return true;
    }
    case kNdR7Tiny: {
      // R7 v2 E9 m=2 with tinycap: a run head keeps the min(3n, count) indices
      // NdE9HeadCount gave it (n tiny triangles in one draw instead of n draws).
      const uint32_t capped = nd_e9_head_ == &command ? index_count : std::min<uint32_t>(index_count, 3);
      dfn.vkCmdDrawIndexed(command_buffer, capped, 1, first_index, base_vertex, 0);
      ++f.probed;
      f.indices += capped;
      return true;
    }
    case kNdR7Split:
      break;
    default:
      return false;
  }
  if (index_count < 6) {
    ++f.short_draws;
    return false;
  }
  const uint32_t first_half = index_count / 3 / 2 * 3;
  dfn.vkCmdDrawIndexed(command_buffer, first_half, 1, first_index, base_vertex, 0);
  if (r.value >= 2) {
    const auto begin = std::chrono::steady_clock::now();
    // Stencil reference, compare and write masks as bound (the cache's last values).
    if (const auto& stencil = native_draw_state_cache_.last_stencil()) {
      const std::array<uint32_t, 6>& v = *stencil;
      if (v[0] == v[3] && v[1] == v[4] && v[2] == v[5]) {
        dfn.vkCmdSetStencilReference(command_buffer, VK_STENCIL_FACE_FRONT_AND_BACK, v[0]);
        dfn.vkCmdSetStencilCompareMask(command_buffer, VK_STENCIL_FACE_FRONT_AND_BACK, v[1]);
        dfn.vkCmdSetStencilWriteMask(command_buffer, VK_STENCIL_FACE_FRONT_AND_BACK, v[2]);
      } else {
        for (uint32_t face = 0; face < 2; ++face) {
          const VkStencilFaceFlags flag = face ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT;
          dfn.vkCmdSetStencilReference(command_buffer, flag, v[face * 3 + 0]);
          dfn.vkCmdSetStencilCompareMask(command_buffer, flag, v[face * 3 + 1]);
          dfn.vkCmdSetStencilWriteMask(command_buffer, flag, v[face * 3 + 2]);
        }
      }
    }
    // Push constants (and for m = 2 set 2 on fresh copies of the same bank bytes).
    uint64_t layout_identity = 0;
    std::array<uint64_t, 3> addresses{};
    if (native_draw_state_cache_.last_push(layout_identity, addresses)) {
      const VkPipelineLayout layout = NdR7Handle<VkPipelineLayout>(layout_identity);
      NativePushConstants push{addresses[0], addresses[1], addresses[2]};
      if (r.value == 2) {
        const NativePipelineState* state = command.pipeline_state.get();
        const bool partial = REXCVAR_GET(gta4_native_partial_constant_upload) && state;
        const uint32_t bank_bytes[3] = {
            partial ? NativeConstantUploadPrefix(state->vertex_shader_resource, kVertexConstantsSize)
                    : kVertexConstantsSize,
            partial ? NativeConstantUploadPrefix(state->pixel_shader_resource, kPixelConstantsSize)
                    : kPixelConstantsSize,
            uint32_t(sizeof(NativeSharedConstants))};
        const uint32_t bank_size[3] = {kVertexConstantsSize, kPixelConstantsSize,
                                       uint32_t(sizeof(NativeSharedConstants))};
        const NativeConstantBufferKind kinds[3] = {NativeConstantBufferKind::kVertex,
                                                   NativeConstantBufferKind::kPixel,
                                                   NativeConstantBufferKind::kShared};
        // The mapped bytes behind a pushed bank address: the worker ring or the slot arena.
        const auto source = [&](uint64_t address, uint32_t bytes) -> const uint8_t* {
          const NativeUploadBuffer* buffers[2] = {
              &worker_constant_ring_, active_frame_slot_ < frame_constant_arenas_.size()
                                          ? &frame_constant_arenas_[active_frame_slot_].storage
                                          : nullptr};
          for (const NativeUploadBuffer* b : buffers) {
            if (b && b->buffer && b->mapping && b->device_address && address >= b->device_address &&
                address - b->device_address <= b->capacity &&
                bytes <= b->capacity - (address - b->device_address))
              return b->mapping + (address - b->device_address);
          }
          return nullptr;
        };
        bool fresh = false;
        if (!r.split_budget) {
          ++f.no_room;
        } else {
          --r.split_budget;
          std::array<NativeUploadAllocation, 3> copies{};
          bool ok = true;
          for (uint32_t bank = 0; bank < 3 && ok; ++bank) {
            const uint8_t* bytes = source(addresses[bank], bank_bytes[bank]);
            if (!bytes) {
              ++f.no_source;
              ok = false;
              break;
            }
            const uint64_t identity =
                0xD7A7000000000000ull | (uint64_t(bank) << 44) | (++r.copy_serial & 0xFFFFFFFFFFull);
            if (!GetOrCreateFrameConstantBuffer(kinds[bank], identity,
                                                std::span<const uint8_t>(bytes, bank_bytes[bank]),
                                                false, copies[bank], bank_size[bank])) {
              ++f.no_alloc;
              ok = false;
              break;
            }
            f.copy_bytes += bank_bytes[bank];
          }
          if (ok) {
            push = {copies[0].device_address, copies[1].device_address, copies[2].device_address};
            // BindUboConstantBanks keeps ubo_bound_* in step (the next draw rebinds its own).
            if (active_frame_slot_ < ubo_constants_sets_.size() &&
                ubo_constants_sets_[active_frame_slot_] &&
                BindUboConstantBanks(command_buffer, layout, copies[0], copies[1], copies[2])) {
              ++f.set2;
            } else {
              ++f.no_ubo;
            }
            fresh = true;
          }
        }
        if (fresh)  // the cache must know the copies' addresses: the next draw re-pushes its own
          native_draw_state_cache_.UpdatePushConstants(
              layout_identity, {push.vertex_constants, push.pixel_constants, push.shared_constants});
      }
      dfn.vkCmdPushConstants(command_buffer, layout,
                             VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                             sizeof(push), &push);
    }
    // The vertex buffers the draw reads, as bound, and binding 15.
    const uint64_t cb_identity = NativeVulkanHandleIdentity(command_buffer);
    const auto rebind = [&](uint32_t binding) {
      const auto& bound = native_draw_state_cache_.last_vertex_buffer(binding);
      if (!bound || (*bound)[0] != cb_identity) return;
      const VkBuffer buffer = NdR7Handle<VkBuffer>((*bound)[1]);
      const VkDeviceSize offset = VkDeviceSize((*bound)[2]);
      dfn.vkCmdBindVertexBuffers(command_buffer, binding, 1, &buffer, &offset);
    };
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream)
      if (required_streams[stream]) rebind(stream);
    if (kDefaultVertexBinding >= kVertexStreamCount || !required_streams[kDefaultVertexBinding])
      rebind(kDefaultVertexBinding);
    dfn.vkCmdBindIndexBuffer(command_buffer, index_buffer, index_offset, index_type);
    f.cpu_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now() - begin)
                             .count());
  }
  dfn.vkCmdDrawIndexed(command_buffer, index_count - first_half, 1, first_index + first_half,
                       base_vertex, 0);
  ++f.probed;
  f.indices += index_count;
  return true;
}

// ============================================================================
// R7 v2 E9, the in-game ceiling of run merging:
// gta4_quest_nd_run_probe m (0 off, default),
// gta4_quest_nd_run_probe_key k (run key of nd_masks.inc: 0 exact, 1 avs_m0, 2 avs_m1,
// 3 afull_m0, 4 afull_m1, 5 afull_x, 6 afull_xb; default 1). Hot-reloadable, latched per
// recorded frame.
// NOT exact: a measurement of the GPU stages only (the image loses the members).
//
// Runs: consecutive G-buffer draws (NdClassifyDraw) in title order that link under the
// key (NdRunLinks), found by looking ahead from the head over the queued frame
// (current_frame_) the way the census walks it: a clear, resolve, texture lock, temporal
// update or depth handoff, or a draw that is not an eligible G-buffer draw ends the run.
// Eligible: indexed host triangle list (list, quad list, fan), not temporal / trace
// (fire, bulb, phone, tv), no light role of NdClassifyDraw (mark, light, sun, ambient),
// no deferred_lighting shader. Every run of
// n >= 2 draws:
//  * m = 1: only the head is recorded; RecordIndexedPrimitive returns before any command
//    for each member (no binds, no draw: what the A route removes per member);
//  * m = 2: the same, and the head draws min(3n, count) of its own indices (n triangles
//    in one draw, after gta4_quest_debug_index_cap) - the n draws' worth of triangles in
//    one packet.
// A member an occlusion query counts (fire / water / translucency query open) is
// recorded as usual, and such a head keeps its own count (both counted: query_kept). With the old indexed merge on, a merged head
// keeps its merged count (needs merges off, as r7_probes.sh runs).
// Use with tinycap (design P7: tinycap = cap 3 + scissor 1x1, E3 above):
// --gta4_quest_debug_index_cap=3 --gta4_quest_nd_tinycap=1 and run_probe 1 / 2 against the
// same without run_probe: the GPU difference is the per-draw part of the removed members
// at constant (tiny) geometry; NdR7Draw keeps the head's 3n indices under tinycap. Without
// tinycap it measures the removal of the members' whole draws.
// E9b: key afull_x (5; afull_xb 6), the A-full link rule of
// in the look-ahead: items 1-5 from the command (NdFactsOf), item 6 the shared rest of each candidate (nd_af_shared.inc
// NdSharedRest with the head's target; ~1-3 us per candidate, probe frames only), item 7 the descriptor page, item 8
// trace / temporal draws (not eligible) and occlusion queries (drawn as is, query_kept). Run m = 2 at cap 3 WITHOUT
// tinycap
// (each draw one triangle at its real position, so in its real 384^2 bins) against cap 3 alone,
// and at cap 0 against cap 0: the difference to the tinycap pair (scissor 1x1, one bin) is the
// part a merged run saves on repeated (draw, bin) pairs (census_v2.sh settings *_cap3 / *_cap0).
// Off (0): NdE9Latch reads two cvars per frame; the record hooks test two pointers (null).
// The A keys need the NdCmd masks: the probe asks the lean producer for them
// (g_nd_masks_e9 -> NdMasksLatch).
// Log (GTA4ND): "e9 armed ..." on every change, "e9 frame ..." for the first probed frame
// with G-buffer draws, "e9 avg ..." every 300 frames and on a change; counts per eye per
// frame (the right eye replays the left eye's tape, so it gets the same draws):
//   gbuf=<draws> eligible=<heads tried> runs=<runs n>=2> singles=<n> skipped=<members>
//   gbuf_drawn=<gbuf - skipped> head_indices=<m=2 indices of the widened heads>
//   query_kept=<n> lost=<members not reached> hist=1:..,2-3:..,4-7:..,8-15:..,16-31:..,32+:..

REXCVAR_DEFINE_UINT32(gta4_quest_nd_run_probe, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 E9: G-buffer runs (key gta4_quest_nd_run_probe_key) drawn as "
                      "their head only (1) or the head with min(3n, count) indices (2); members "
                      "not recorded; NOT exact (measurement); logcat GTA4ND e9. 0 = off")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_run_probe_key, 1, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 E9 run key: 0 exact (pipeline + stencil ref), 1 A-vs M={0,1,2}, "
                      "2 A-vs M={0,1,2,9,10,52}, 3 A-full M0, 4 A-full M1, 5 A-full X ( "
                      "shared rest by key), 6 A-full X with the shared rest by bytes")
    .range(0, 6)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint32_t kNdE9LogFrames = 300;
constexpr size_t kNdE9MaxMembers = 1023;
}  // namespace

struct Gta4NativeGraphicsSystem::NdE9State {
  uint32_t mode = 0, key = kNdKeyAvs0;
  uint32_t armed = 0;  // mode << 8 | key of the last latch (0: off)
  std::vector<size_t> members;  // queued indices of the current run's members
  size_t next = 0;              // the next member to leave out
  struct Counters {
    uint64_t gbuf = 0, eligible = 0, runs = 0, singles = 0, skipped = 0, head_indices = 0;
    uint64_t query_kept = 0, lost = 0, merged_heads = 0;
    uint64_t hist[6] = {};
    void Add(const Counters& o) {
      gbuf += o.gbuf; eligible += o.eligible; runs += o.runs; singles += o.singles;
      skipped += o.skipped; head_indices += o.head_indices; query_kept += o.query_kept;
      lost += o.lost; merged_heads += o.merged_heads;
      for (int i = 0; i < 6; ++i) hist[i] += o.hist[i];
    }
    std::string Text(uint32_t frames) const {
      const double n = double(std::max<uint32_t>(frames, 1));
      return fmt::format(
          "gbuf={:.1f} eligible={:.1f} runs={:.1f} singles={:.1f} skipped={:.1f} gbuf_drawn={:.1f} "
          "head_indices={:.0f} query_kept={:.1f} lost={:.1f} merged_heads={:.1f} "
          "hist=1:{:.1f},2-3:{:.1f},4-7:{:.1f},8-15:{:.1f},16-31:{:.1f},32+:{:.1f}",
          gbuf / n, eligible / n, runs / n, singles / n, skipped / n, (gbuf - skipped) / n,
          head_indices / n, query_kept / n, lost / n, merged_heads / n, hist[0] / n, hist[1] / n,
          hist[2] / n, hist[3] / n, hist[4] / n, hist[5] / n);
    }
  };
  Counters frame{}, window{};
  uint32_t window_frames = 0;
  bool first_frame_logged = false;
};

bool Gta4NativeGraphicsSystem::NdE9Latch() {
  nd_e9_frame_ = false;
  nd_e9_skip_ = nd_e9_head_ = nullptr;
  const uint32_t mode = REXCVAR_GET(gta4_quest_nd_run_probe);
  if (!mode && !nd_e9_) {
    g_nd_masks_e9 = false;
    return false;
  }
  const uint32_t key = std::min<uint32_t>(REXCVAR_GET(gta4_quest_nd_run_probe_key), kNdKeyCount - 1);
  g_nd_masks_e9 = mode && key != kNdKeyExact;
  if (!nd_e9_) nd_e9_ = std::make_shared<NdE9State>();
  NdE9State& r = *nd_e9_;
  const uint32_t armed = mode ? (std::min<uint32_t>(mode, 2) << 8 | key) : 0u;
  if (armed != r.armed) {
    if (r.armed && r.window_frames)
      NdLog(fmt::format("e9 avg m={} key={} over {} frames (per eye): {}", r.mode,
                        kNdRunKeyNames[r.key], r.window_frames, r.window.Text(r.window_frames)));
    r.window = {};
    r.window_frames = 0;
    r.first_frame_logged = false;
    r.armed = armed;
    if (armed)
      NdLog(fmt::format(
          "e9 armed: gta4_quest_nd_run_probe m={} key={}: G-buffer runs (indexed host triangle "
          "lists, not temporal/trace/light) of n >= 2 draws linked by the key are drawn as the "
          "head only{}; members are not recorded (no binds, no draw) unless an occlusion query "
          "counts them; NOT exact (GPU stage measurement; pair with gta4_quest_debug_index_cap 3 "
          "+ gta4_quest_nd_tinycap 1 and compare with them alone); merges must be off",
          std::min<uint32_t>(mode, 2), kNdRunKeyNames[key],
          mode >= 2 ? " with min(3n, count) of its indices" : ""));
    else
      NdLog("e9 off");
  }
  r.mode = std::min<uint32_t>(mode, 2);
  r.key = key;
  r.members.clear();
  r.next = 0;
  r.frame = {};
  if (!mode) return false;
  nd_e9_frame_ = true;
  return true;
}

void Gta4NativeGraphicsSystem::NdE9EndFrame() {
  nd_e9_skip_ = nd_e9_head_ = nullptr;
  const bool frame = nd_e9_frame_;
  nd_e9_frame_ = false;
  if (!frame || !nd_e9_) return;
  NdE9State& r = *nd_e9_;
  r.frame.lost += r.members.size() - std::min(r.next, r.members.size());
  r.members.clear();
  r.next = 0;
  r.window.Add(r.frame);
  ++r.window_frames;
  if (!r.first_frame_logged && r.frame.gbuf) {
    r.first_frame_logged = true;
    NdLog(fmt::format("e9 frame m={} key={} f={} (per eye): {}", r.mode, kNdRunKeyNames[r.key],
                      nd_ ? nd_->frame : 0u, r.frame.Text(1)));
  }
  if (r.window_frames >= kNdE9LogFrames) {
    NdLog(fmt::format("e9 avg m={} key={} over {} frames (per eye): {}", r.mode,
                      kNdRunKeyNames[r.key], r.window_frames, r.window.Text(r.window_frames)));
    r.window = {};
    r.window_frames = 0;
  }
}

void Gta4NativeGraphicsSystem::NdE9Destroy() {
  nd_e9_skip_ = nd_e9_head_ = nullptr;
  nd_e9_frame_ = false;
  nd_e9_.reset();
  g_nd_masks_e9 = false;
}

// NdBeforeDraw, every draw command of a probed frame (title order, before any recording).
void Gta4NativeGraphicsSystem::NdE9BeforeDraw(const NativeCommand& command,
                                              const NativeRenderingTarget& target) {
  if (!nd_e9_ || !nd_) return;
  NdE9State& r = *nd_e9_;
  NdE9State::Counters& c = r.frame;
  // Every draw, so the frame's G-buffer state follows title order (idempotent per draw).
  if (NdClassifyDraw(command, target) != kNdClassGbuf) return;
  ++c.gbuf;
  const size_t index = nd_e9_index_;
  const bool queued = index < current_frame_.size() && Id(index) == &command;
  // Members the record loop never brought here (skipped draws): passed.
  while (queued && r.next < r.members.size() && r.members[r.next] < index) {
    ++r.next;
    ++c.lost;
  }
  if (queued && r.next < r.members.size() && r.members[r.next] == index) {
    ++r.next;
    nd_e9_skip_ = &command;
    ++c.skipped;
    return;
  }
  // The eligible G-buffer draws of a run (the head is G-buffer by NdClassifyDraw; a
  // follower by the same command-level target, no light role, no lighting shader).
  const auto eligible = [](const NativeCommand& other) {
    if (other.type != CommandType::kDrawIndexedPrimitive || !other.pipeline_state ||
        !other.index_buffer || !other.shader_state)
      return false;
    if (other.temporal_scene_binding || other.temporal_instance || other.fire_trace ||
        other.bulb_trace || other.phone_trace || other.tv_trace)
      return false;
    // The light roles NdClassifyDraw ends the G-buffer at.
    const LightPassRole role = other.lighting.role;
    if (role == LightPassRole::kLocalStencilSetup || role == LightPassRole::kLocalContribution ||
        role == LightPassRole::kGlobalContribution || role == LightPassRole::kAmbientVolume)
      return false;
    const auto lighting = [](const NativeShader* shader) {
      return NdIsLightingShader(shader);  // R11 R2 (bit 1); off: the string test as before
    };
    return !lighting(other.pipeline_state->vertex_shader_resource) &&
           !lighting(other.pipeline_state->pixel_shader_resource);
  };
  if (!queued || target.temporal_shader || !eligible(command)) return;
  NdDrawFacts last = NdFactsOf(command);
  if (!last.host_list) return;
  // E9b (A-full X): item 6, the shared rest (the members share the head's target).
  const bool afx = NdKeyIsAfullX(r.key);
  const auto shared_rest = [&](const NativeCommand& draw, NdDrawFacts& facts) {
    if (afx && (facts.family & 4u))
      facts.shared_rest = NdSharedRest(draw, target, r.key == kNdKeyAfullXb ? &facts.shared_bytes_rest
                                                                           : nullptr);
  };
  shared_rest(command, last);
  ++c.eligible;
  r.members.clear();
  r.next = 0;
  for (size_t j = index + 1; j < current_frame_.size() && r.members.size() < kNdE9MaxMembers; ++j) {
    const NativeCommand& other = View(j);
    const CommandType type = other.type;
    if (type == CommandType::kClear || type == CommandType::kResolve ||
        type == CommandType::kTextureLock || type == CommandType::kTemporalUpdate ||
        type == CommandType::kDepthSurfaceHandoff)
      break;
    if (type != CommandType::kDrawIndexedPrimitive && type != CommandType::kDrawPrimitive &&
        type != CommandType::kDrawPrimitiveUp)
      continue;  // state only: no break (as the census)
    if (!eligible(other) || NdIsPs41(other)) break;
    NdDrawFacts facts = NdFactsOf(other);
    if (!facts.host_list) break;
    // A-full X: the rest only when items 1-5, 7, 8 hold (without it the link fails at item 6).
    if (afx && NdRunLinkFail(last, facts, r.key) != kNdLinkShared) break;
    shared_rest(other, facts);
    if (!NdRunLinks(last, facts, r.key)) break;
    r.members.push_back(j);
    last = facts;
  }
  const size_t n = r.members.size() + 1;
  ++c.hist[NdRunBucket(uint32_t(std::min<size_t>(n, UINT32_MAX)))];
  if (n < 2) {
    ++c.singles;
    return;
  }
  ++c.runs;
  if (r.mode >= 2) {
    nd_e9_head_ = &command;
    nd_e9_head_count_ = uint32_t(std::min<size_t>(n * 3, UINT32_MAX / 2));
  }
}

// The record loop, after the draw's queries began: a member an occlusion query counts is
// drawn; a head it counts keeps its own index count (the query would count the widening).
void Gta4NativeGraphicsSystem::NdE9QueryActive(const NativeCommand& command) {
  if (!nd_e9_) return;
  if (nd_e9_skip_ == &command) {
    nd_e9_skip_ = nullptr;
    --nd_e9_->frame.skipped;
    ++nd_e9_->frame.query_kept;
  }
  if (nd_e9_head_ == &command) {
    nd_e9_head_ = nullptr;
    ++nd_e9_->frame.query_kept;
  }
}

// RecordIndexedPrimitive of a member: nothing recorded ("recorded": the head drew the run).
bool Gta4NativeGraphicsSystem::NdE9SkipDraw() {
  nd_e9_skip_ = nullptr;
  return true;
}

// RecordIndexedPrimitive of an m = 2 head, after the debug index cap.
void Gta4NativeGraphicsSystem::NdE9HeadCount(uint32_t host_index_count,
                                             uint32_t& quest_index_count) {
  if (!nd_e9_) return;
  if (indexed_merge_count_override_) {  // a merged head keeps the merge
    ++nd_e9_->frame.merged_heads;
    nd_e9_head_ = nullptr;
    return;
  }
  quest_index_count = std::min(host_index_count, nd_e9_head_count_);
  nd_e9_->frame.head_indices += quest_index_count;
}
