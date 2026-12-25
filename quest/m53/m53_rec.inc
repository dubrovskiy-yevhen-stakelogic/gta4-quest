// the renderer side. Included by glue/rexglue-sdk-main/src/graphics/gta4_native/graphics_system.cpp after
// deferred/nd_sh_held.inc (uses NdShtState, ShImageToTransfer, nd_dr::Image / CreateImage, NdLaBarrier, NdLog).
//
//   gta4_quest_m53_rdump N        a new non-zero value: texture 15 (the sun atlas every receiver samples, R32F after
//                                 smartblit) of the next 2 held and the next 2 drawn frames is read back and written
//                                 to m53_atlas_<N>_<k>.r32 (raw, row-major, width*4 bytes per row) + .txt (header:
//                                 frame, kind, size, format, min / max / count of texels < 1.0). The capture runs at
//                                 the first command of the FOLLOWING frame (texture 15 then still holds exactly what
//                                 the frame's receivers sampled). Set it to the same N as the title's
//                                 gta4_quest_m53_dump (two .so, two cvars).
//   gta4_quest_m53_merge_probe 1  the cost arm of the split's restore: every frame one private D32S8 copy of d0's
//                                 size (depth + stencil) plus a stencil clear, on private images only (the game's
//                                 images are never touched: no picture change). Fuse: a frame interval > 250 ms while
//                                 the probe ran counts a trip; 3 trips turn it off for the session. Line "m53-merge".
// Both default 0; off = two cvar reads per frame.

REXCVAR_DEFINE_UINT32(gta4_quest_m53_rdump, 0, "GTA IV/Graphics/Shadows",
                      "S1 diagnostic (renderer): a new non-zero value reads back texture 15 (the sun atlas) of "
                      "the next 2 held and 2 drawn frames to m53_atlas_<N>_<k>.r32/.txt in the app files dir. Use "
                      "the same N as gta4_quest_m53_dump.");
REXCVAR_DEFINE_UINT32(gta4_quest_m53_merge_probe, 0, "GTA IV/Graphics/Shadows",
                      "Cost arm: 1 = every frame one private D32S8 depth+stencil copy of d0's size + stencil clear "
                      "(the static layer restore of the split, on private images; no picture change; needs the "
                      "nd_sh tail on, else refused_d0). 0 = off.");

struct Gta4NativeGraphicsSystem::M53RecState {
  uint64_t frames = 0;
  // dump
  quest_m53::DumpRequest req;
  uint32_t k = 0;
  bool prev_valid = false, prev_held = false;
  uint64_t prev_frame = 0;
  bool capture = false, cap_held = false;
  uint64_t cap_frame = 0;
  NativeUploadBuffer rb;
  bool rb_coherent = false, pending = false;
  uint32_t pend_slot = 0, pend_k = 0, w = 0, h = 0;
  uint64_t pend_latch = 0, pend_frame = 0;
  bool pend_held = false;
  VkFormat pend_format = VK_FORMAT_UNDEFINED;
  // merge probe
  bool probe = false, probe_ran = false, fused = false;
  nd_dr::Image P, Q;
  int64_t last_ns = 0;
  uint64_t probe_frames = 0, trips = 0, refused_d0 = 0, refused_alloc = 0, cap_refused = 0;
  uint32_t log_countdown = 300;
};

namespace {
int64_t M53NowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
std::string M53RecFilesDir() {
  if (const char* home = std::getenv("HOME"); home && *home) return home;
  return "/sdcard/Android/data/io.github.gta4.quest/files";
}
}  // namespace

// Frame begin (the record loop's frame setup, after T-hold's seed). held: this frame keeps the atlas (T-hold hold or
// skip_shadows).
void Gta4NativeGraphicsSystem::M53FrameBegin(uint32_t submitted_frame, bool held) {
  const uint32_t dump = REXCVAR_GET(gta4_quest_m53_rdump);
  const uint32_t probe = REXCVAR_GET(gta4_quest_m53_merge_probe);
  m53_frame_ = false;
  if (!m53_) {
    if (!dump && !probe) [[likely]] return;
    m53_ = std::make_shared<M53RecState>();
  }
  M53RecState& s = *m53_;
  ++s.frames;
  const int64_t now = M53NowNs();
  // GPU-hang fuse of the probe: a frame interval > 250 ms right after a probe frame
  if (s.probe_ran && s.last_ns && now - s.last_ns > 250000000) {
    ++s.trips;
    NdLog(fmt::format("m53-merge: trip {} (frame interval {} ms after a probe frame)", s.trips,
                      (now - s.last_ns) / 1000000));
    if (s.trips >= 3 && !s.fused) {
      s.fused = true;
      NdLog("m53-merge: fused off for the session (3 trips)");
    }
  }
  s.last_ns = now;
  s.probe_ran = false;
  if (s.req.Arm(dump, 2)) {
    s.k = 0;
    NdLog(fmt::format("m53-dump: request {} (texture 15 of 2 held + 2 drawn frames)", s.req.serial));
  }
  // texture 15 at this frame's first command = what the previous frame's receivers sampled
  s.capture = false;
  if (s.req.pending() && s.prev_valid && !s.pending && s.req.Take(s.prev_held)) {
    s.capture = true;
    s.cap_held = s.prev_held;
    s.cap_frame = s.prev_frame;
  }
  s.prev_valid = true;
  s.prev_held = held;
  s.prev_frame = submitted_frame;
  s.probe = probe != 0 && !s.fused;
  m53_frame_ = s.capture || s.probe;
  if (probe && --s.log_countdown == 0) {
    s.log_countdown = 300;
    NdLog(fmt::format("m53-merge: probe={} per 300 frames: copies={} refused_d0={} refused_alloc={} trips={} fused={} "
                      "size={}x{}",
                      probe, s.probe_frames, s.refused_d0, s.refused_alloc, s.trips, s.fused ? 1 : 0, s.P.width,
                      s.P.height));
    s.probe_frames = s.refused_d0 = s.refused_alloc = 0;
  }
}

// The frame's first command, outside any scope (the caller ended it).
void Gta4NativeGraphicsSystem::M53Outside(VkCommandBuffer command_buffer) {
  m53_frame_ = false;
  if (m53s_) [[unlikely]] M53SplitOracleOutside(command_buffer);  // the split's oracle (quest/m53/m53_split_rec.inc)
  if (!m53_) return;
  M53RecState& s = *m53_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!device) return;
  const auto& dfn = device->functions();
  if (s.capture) {
    s.capture = false;
    const char* refused = nullptr;
    NativeTextureImage* t15 = nullptr;
    if (!nd_sht_ || !nd_sht_->rem_t15_gen) {
      refused = "no-t15 (gta4_quest_nd_sh tail state off or no chain yet)";
    } else if (const auto it = native_texture_images_.find(nd_sht_->rem_t15_gen);
               it == native_texture_images_.end() || !it->second) {
      refused = "t15-gone";
    } else {
      t15 = it->second.get();
      if (t15->aspect != VK_IMAGE_ASPECT_COLOR_BIT || t15->layout == VK_IMAGE_LAYOUT_UNDEFINED || !t15->resource.image ||
          (t15->format != VK_FORMAT_R32_SFLOAT && t15->format != VK_FORMAT_R32_UINT &&
           t15->format != VK_FORMAT_R32_SINT))
        refused = "t15-format";
    }
    const VkDeviceSize bytes = t15 ? VkDeviceSize(t15->width) * t15->height * 4 : 0;
    if (!refused && (!s.rb.buffer || s.rb.capacity < bytes)) {
      if (s.rb.buffer) DestroyNativeUploadBuffer(s.rb);  // (no readback pending: s.pending is false here)
      s.rb = NativeUploadBuffer{};
      if (!CreateNativeUploadBuffer(NdLaAlign(bytes, 1u << 20), s.rb, true)) {
        s.rb = NativeUploadBuffer{};
        refused = "readback-alloc";
      } else {
        s.rb_coherent = (device->memory_types().host_coherent & (1u << s.rb.memory_type)) != 0;
      }
    }
    if (refused) {
      ++s.cap_refused;
      NdLog(fmt::format("m53-dump: capture refused ({}) for frame {} kind={}", refused, s.cap_frame,
                        s.cap_held ? "held" : "drawn"));
    } else {
      const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(t15->layout, VK_IMAGE_ASPECT_COLOR_BIT);
      NdLaBarrier(dfn, command_buffer, t15->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, t15->layout,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sync.stages | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, sync.access,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
      VkBufferImageCopy copy{};
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {t15->width, t15->height, 1};
      dfn.vkCmdCopyImageToBuffer(command_buffer, t15->resource.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 s.rb.buffer, 1, &copy);
      NdLaBarrier(dfn, command_buffer, t15->resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t15->layout, VK_PIPELINE_STAGE_TRANSFER_BIT,
                  VK_ACCESS_TRANSFER_READ_BIT, sync.stages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                                   VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                  sync.access | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
      s.pending = true;
      s.pend_slot = active_frame_slot_ & 1u;
      s.pend_latch = s.frames;
      s.pend_frame = s.cap_frame;
      s.pend_held = s.cap_held;
      s.pend_k = s.k++;
      s.w = t15->width;
      s.h = t15->height;
      s.pend_format = t15->format;
    }
  }
  if (s.probe) {
    const NdShtSurf d0 = nd_sht_ ? nd_sht_->rem_d0 : NdShtSurf{};
    if (!d0.valid() || !d0.width || !d0.height || d0.width > 4096 || d0.height > 4096) {
      ++s.refused_d0;
      return;
    }
    constexpr VkImageAspectFlags kDS = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    for (nd_dr::Image* im : {&s.P, &s.Q}) {
      if (im->image && (im->width != d0.width || im->height != d0.height)) {
        // (shape changed: the old images may be in flight; the probe is a cost arm, keep it simple: leak-free
        // destroy after an idle wait is not available here, so the old pair is kept and the probe refuses)
        ++s.refused_alloc;
        return;
      }
      if (!im->image &&
          !nd_dr::CreateImage(device, VK_FORMAT_D32_SFLOAT_S8_UINT, kDS, d0.width, d0.height, *im)) {
        ++s.refused_alloc;
        s.fused = true;  // no retry every frame
        NdLog("m53-merge: private image allocation refused (probe off)");
        return;
      }
    }
    ShImageToTransfer(dfn, command_buffer, s.P, false);
    ShImageToTransfer(dfn, command_buffer, s.Q, true);
    std::array<VkImageCopy, 2> regions{};
    regions[0].srcSubresource = regions[0].dstSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
    regions[1].srcSubresource = regions[1].dstSubresource = {VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1};
    regions[0].extent = regions[1].extent = {d0.width, d0.height, 1};
    dfn.vkCmdCopyImage(command_buffer, s.P.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.Q.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2, regions.data());
    NdLaBarrier(dfn, command_buffer, s.Q.image, kDS, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    const VkClearDepthStencilValue value{0.0f, 0};
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1};
    dfn.vkCmdClearDepthStencilImage(command_buffer, s.Q.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &range);
    ++s.probe_frames;
    s.probe_ran = true;
  }
}

// Readback of a texture-15 capture: the file pair.
void Gta4NativeGraphicsSystem::M53OnSlotCompleted(uint32_t slot) {
  if (m53s_) [[unlikely]] M53SplitOnSlotCompleted(slot);  // the split (quest/m53/m53_split_rec.inc)
  if (!m53_) [[likely]] return;
  M53RecState& s = *m53_;
  if (!s.pending || slot != s.pend_slot || s.frames == s.pend_latch || !s.rb.mapping) return;
  s.pending = false;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider->vulkan_device();
  if (!s.rb_coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = s.rb.memory;
    range.size = VK_WHOLE_SIZE;
    device->functions().vkInvalidateMappedMemoryRanges(device->device(), 1, &range);
  }
  const size_t texels = size_t(s.w) * s.h;
  float mn = 0, mx = 0;
  uint64_t below1 = 0, nan = 0;
  if (s.pend_format == VK_FORMAT_R32_SFLOAT) {
    const float* p = reinterpret_cast<const float*>(s.rb.mapping);
    bool first = true;
    for (size_t i = 0; i < texels; ++i) {
      const float v = p[i];
      if (!(v == v)) {
        ++nan;
        continue;
      }
      if (first) mn = mx = v, first = false;
      mn = std::min(mn, v);
      mx = std::max(mx, v);
      if (v < 1.0f) ++below1;
    }
  }
  const std::string stem =
      fmt::format("{}/m53_atlas_{}_{}", M53RecFilesDir(), s.req.serial, s.pend_k);
  bool ok = false;
  if (FILE* f = std::fopen((stem + ".r32").c_str(), "wb")) {
    ok = std::fwrite(s.rb.mapping, 1, texels * 4, f) == texels * 4;
    std::fclose(f);
    ::chmod((stem + ".r32").c_str(), 0666);
  }
  const std::string header = fmt::format(
      "m53 atlas dump serial={} k={} frame={} kind={} size={}x{} vk_format={} min={} max={} below1={} nan={} "
      "(texture 15 as the frame's receivers sampled it; raw little-endian 32-bit texels, row-major)\n",
      s.req.serial, s.pend_k, s.pend_frame, s.pend_held ? "held" : "drawn", s.w, s.h, int(s.pend_format), mn, mx,
      below1, nan);
  if (FILE* f = std::fopen((stem + ".txt").c_str(), "wb")) {
    std::fwrite(header.data(), 1, header.size(), f);
    std::fclose(f);
    ::chmod((stem + ".txt").c_str(), 0666);
  }
  NdLog(fmt::format("m53-dump: atlas {} write={} {}", stem, ok ? "ok" : "FAILED", header.substr(0, header.size() - 1)));
}

void Gta4NativeGraphicsSystem::M53Release() {
  M53SplitRelease();  // the split (quest/m53/m53_split_rec.inc)
  m53_frame_ = false;
  if (!m53_) return;
  if (m53_->rb.buffer) DestroyNativeUploadBuffer(m53_->rb);
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  nd_dr::DestroyImage(device, m53_->P);
  nd_dr::DestroyImage(device, m53_->Q);
  m53_.reset();
}
