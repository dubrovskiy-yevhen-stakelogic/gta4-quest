// R3 "C1 + C2: clears fold into load ops". Part of quest/deferred, included by
// graphics_system.cpp after nd_af_window.inc (inside rex::graphics::gta4_native). Free functions
// only (no members of Gta4NativeGraphicsSystem): the renderer's private surface types reach them
// as deduced template parameters, the device and frame slot through NdR3LatchFrame.
//
// WHAT IT DOES.
//  C2 (gta4_quest_clear_materialize = 1 AND gta4_quest_nd_loads & 1): the T4 case-2 gate
//     (an attachment whose placement owner holds only a full clear of this frame is not
//     materialized; it begins with load-op CLEAR(conv(V))) also accepts an owner written by a
//     resolve clear (WriteKind::kResolveClear, RecordResolveClears). RecordResolveClears records
//     every whole-surface colour resolve clear (NdR3ResolveClearRecord: surface, VkImage, write
//     serial, command index, value bits, the stereo treatment of the clear's scope). Target in
//     the frame: "c528:CS" (P12, a resolve clear) -> "c813:DS materialize c528 f37->f97" (P13)
//     disappears, H1 begins with c813 = CLEAR instead of LOAD (saving 0.235 ms/eye).
//  C1 (gta4_quest_nd_loads & 0x10): turns on the ready T4 pending-clears path (the same code
//     as gta4_quest_pending_clears = 1, which keeps working on its own): the 0-draw scopes
//     P-2 "c526-528:LS + d529:CS/sC" and P-1 "d529:CS/sL" are deferred and their CLEARs move
//     into the load ops of the G-buffer scope (saving 0.38 ms/eye).
//  Both decide per scope; nothing crosses frames (no debts, C1 and C2 are local).
//
// EXACTNESS, C2 (bit-identical picture, both eyes; row C2). Old path at the H1 scope
// S_h: (a) the resolve clear scope S_c writes V into the source s (c528) over its render area
// A_c(e) for each eye e; (b) the materialization scope S_m writes conv(s[p]) into d (c813) for
// every p in A_m(e) (mode-1 direct-physical texel pass: same size, 1 sample, same guest
// placement, each texel copies its own source texel); (c) S_h LOADs d over A_h(e). New path: (a)
// unchanged, (b) not recorded, (c) S_h CLEARs d over A_h(e) to conv(V). d is equal at the start
// of S_h's first draw, inside and outside A_h, iff
//   (1) s[p] = V for all p in A_m(e): the record is the owner's last write (owner serial and the
//       surface's colour writer serial = the record's serial, T4 check), the source image was
//       not rotated by a resolve swap since (VkImage identity, R3 check), nothing ran a host pass
//       or wrote between the clear's command and this one (T4 "quiet" scan: no draw, resolve or
//       clear command in between), the clear covered the whole logical surface and A_c(e)
//       contains A_m(e) (R3 check NdR3Covers on the stereo treatments: an eye clear covers its
//       own eye's window, a shared / unrecorded one the whole image; the right eye's
//       materialization of an eye source reads the right twin, which the right replay of S_c
//       cleared over A_c(right)); S_c was not dead-skipped and not multiview;
//   (2) conv is exact for V: QuestExactClearCopyValue (unorm only 0 / 1, f16 exactly
//       representable, f32 finite; sign of zero kept for float sources) - the bytes the texel
//       pass writes are the bytes the load-op CLEAR writes;
//   (3) A_m(e) = A_h(e) for both eyes: quest_stereo::SameScopeTreatment(treatment of S_m,
//       treatment of S_h) - same kind (eye / shared / unrecorded), same left window and right
//       replay area, neither dead-skipped nor multiview. Then pixels of d outside A_h are
//       written by neither path, inside they hold conv(V) in both. Re-checked right before S_h
//       begins (a materialization of another attachment in between could change S_h's kind);
//       on a mismatch the materialization runs late (order-independent: other images);
//   (4) no stereo side effect differs: S_m is an eye scope (kind 1) or unrecorded (kind 0), or a
//       shared scope whose source is not an eye image (a shared scope sampling an eye image
//       taints its attachments into eye images, M4c, which skipping S_m would not do); the
//       source view is consumed for dead tracking exactly as S_m's host descriptor set would
//       (quest_stereo::NoteSampledViews outside a scope = dead::ConsumeViews only), so the clear
//       scope of s is not dead-skipped later on account of the fold;
//   (5) bookkeeping as RecordSurfaceMaterialization (T4 code: aspect_content.Write, placement
//       owner copy with the owner's write kind, materialized_serial / _placement).
// Not covered by the proof and therefore refused: depth surfaces, partial rectangles, MSAA,
// reflections, the whole-image copy path (gta4_native_materialize_by_copy), scale conversion,
// values not exactly representable (X2 decides whether a calibration table is needed; until then
// they keep the materialization: "inexact" counter).
//
// EXACTNESS, C1 (row C1) = the T4 proof (graphics_system.cpp, "pending clears"):
// the deferred scope's load-op CLEARs move only into a scope that attaches the same views over
// the same render area, would LOAD them, holds current placement content for them, reads none of
// them as a materialization source, nothing records in between, and gets the same stereo
// treatment (checked at the carry test and again with the real attachments at begin). Its
// LOAD / STORE colours with no command are an identity. The micro-oracle below checks it.
//
// MICRO-ORACLES (gta4_quest_nd_r3_micro_oracle N, live). On every N-th latched frame with C1 / C2
// on, the first fold of each item that passes every check is SAMPLED: it runs today's path (C2:
// the materialization; C1: the deferred scope, before the next scope begins), the reference
// content is copied to a host buffer right where the folded load op would act (C2: c813 after the
// materialization; C1: the depth / stencil of the next scope before it begins), both eyes (left
// image over the left render area, the right twin over the right replay area), and compared after
// the slot fence with the bytes the folded CLEAR writes. The picture of a sampled frame is
// today's (it is the reference). Logcat GTA4ND:
//   nd-r3-oracle item=c2|c1 f=<frame> win_diff=<texels differing in the fold areas, both eyes>
//     full_diff=n/a (outside the areas neither path writes: proof (3)) L=<px>/<diff>
//     R=<px>/<diff> fmt=<VkFormat> want=<hex texel> first=<eye>:<x>,<y>=<hex>
//   nd-r3-oracle-skip item=.. reason=..
//
// COUNTERS (every 150 latched frames while gta4_quest_nd_loads or the micro-oracle is set; the
// label differs from nd_r3.inc's "nd-r3/frame:" line):
//   nd-r3/clears: n=150 loads=0x.. c1=carried:..,sampled:..,sample_skip:.. c2=folded:..,
//     admitted:..,late:..,records:..,found:..,no_record:..,inexact:..,image:..,dest:..,
//     source:..,sampled:..,other:.. events=.. (per frame). other = found minus every outcome
//     (the T4 gate's own refusals: not quiet, serial, geometry, by-copy, reflection, size).
//
// HOOKS (graphics_system.cpp, all a latched-bit test while gta4_quest_nd_loads = 0):
//   * RecordNativeFrame top, after NdLaLatch and before NdR3Latch (nd_r3.inc): NdR3LatchFrame
//     (cvars, counters, records reset);
//   * RecordNativeFrame, quest_pending_clears: || NdR3Want(kNdR3LoadC1)  (C1);
//   * T4 carry: NdR3C1TakeSample / NdR3C1Readback (micro-oracle), NdR3C1Carried (events);
//   * RecordResolveClears: NdR3C2BeforeResolveClear before vkCmdBeginRendering (the treatment
//     WBeginRendering will apply), NdR3C2AfterResolveClear after the kResolveClear claim;
//   * clear-materialize gate: NdR3C2FindRecord (owner kResolveClear), NdR3C2Admit, then
//     NdR3C2Recheck before the scope begins, NdR3C2Commit in the bookkeeping loop,
//     NdR3C2AfterMaterialize (micro-oracle readback of a sampled fold);
//   * CompleteNativeFrameSlot: NdR3OnSlotCompleted (readback comparison);
//   * device teardown, next to NdR3Release: NdR3ClearsRelease (readback buffers).
// gta4_quest_nd_loads is defined once, in quest/deferred/nd_r3.inc (R3, included before this
// file); its values 1 (C2) and 16 (C1) are read here (latched in g_nd_r3.loads).
REXCVAR_DEFINE_UINT32(gta4_quest_nd_r3_micro_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "R3 micro-oracles of C1 / C2: every N-th latched frame the first fold "
                      "of each enabled item runs today's path and its result is read back (both "
                      "eyes) and compared with the folded load-op value (logcat GTA4ND "
                      "nd-r3-oracle). The picture is unchanged. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

#include "deferred/nd_r3_common.h"

namespace {

// --- counters -------------------------------------------------------------------------
enum : uint32_t { kNdR3C1Carried = 0, kNdR3C1Sampled, kNdR3C1SampleSkip, kNdR3C1Slots };
const char* const kNdR3C1Names[kNdR3C1Slots] = {"carried", "sampled", "sample_skip"};
enum : uint32_t {
  kNdR3C2Folded = 0,
  kNdR3C2Admitted,
  kNdR3C2Late,
  kNdR3C2Records,
  kNdR3C2Found,
  kNdR3C2NoRecord,
  kNdR3C2Inexact,
  kNdR3C2Image,
  kNdR3C2Dest,
  kNdR3C2Source,
  kNdR3C2Sampled,
  kNdR3C2Other,
  kNdR3C2Slots
};
const char* const kNdR3C2Names[kNdR3C2Slots] = {"folded", "admitted", "late",    "records",
                                                "found",  "no_record", "inexact", "image",
                                                "dest",   "source",   "sampled", "other"};

// --- C2 records -------------------------------------------------------------------------
// A whole-surface colour resolve clear of this frame (RecordResolveClears).
struct NdR3ResolveClearRecord {
  const void* surface = nullptr;  // NativeSurfaceImage*
  uint64_t image = 0;             // its VkImage at the clear (a resolve swap rotates images)
  uint64_t serial = 0;            // the colour write serial the clear claimed
  size_t command_index = SIZE_MAX;
  std::array<uint32_t, 4> bits{};
  quest_stereo::ScopeTreatment treatment{};  // of the clear's own scope
};

// One attachment folded at the current gate (index = render target), pending commit.
struct NdR3C2Fold {
  quest_stereo::ScopeTreatment mat{};  // the skipped materialization scope's treatment
  VkImageView source_view = VK_NULL_HANDLE;
  std::array<float, 4> value{};
  size_t command_index = SIZE_MAX;
};

// A host readback of reference content (micro-oracle).
struct NdR3Readback {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  uint8_t* mapping = nullptr;
  VkDeviceSize capacity = 0;
  bool coherent = false;
  bool failed = false;   // creation failed: this item's oracle is off
  bool pending = false;  // copies recorded, waiting for the slot fence
  uint32_t pending_slot = 0;
  uint64_t pending_latch = 0;
  uint32_t frame = 0;
  uint64_t command_index = 0;
  uint32_t format = 0;
  struct Part {
    VkDeviceSize offset = 0;
    int32_t x = 0, y = 0;
    uint32_t width = 0, height = 0, texel = 0;
    uint32_t eye = 0;  // 0 left (or shared), 1 right
    VkImageAspectFlags aspect = 0;
    std::array<uint8_t, 16> want{};
  };
  std::array<Part, 4> parts{};
  uint32_t part_count = 0;
};

struct NdR3ClearsState {
  const ui::vulkan::VulkanDevice* device = nullptr;
  uint32_t slot = 0;
  uint64_t micro_counter = 0;
  // C2
  std::vector<NdR3ResolveClearRecord> records;
  bool before_valid = false;
  quest_stereo::ScopeTreatment before{};
  std::array<NdR3C2Fold, kRenderTargetCount> folds{};
  struct C2Sample {
    bool armed = false;
    size_t command_index = SIZE_MAX;
    uint32_t index = 0;
    quest_stereo::ScopeTreatment mat{};
    std::array<uint8_t, 16> want{};
    uint32_t texel = 0;
  } c2_sample;
  // C1
  struct C1Sample {
    bool armed = false;
    size_t command_index = SIZE_MAX;
    bool depth = false, stencil = false;
    uint32_t depth_bits = 0, stencil_value = 0;
    quest_stereo::ScopeTreatment treatment{};
  } c1_sample;
  std::array<NdR3Readback, 2> rb{};  // [0] C1, [1] C2
};
NdR3ClearsState g_nd_r3_clears;

bool NdR3RectContains(const VkRect2D& outer, const VkRect2D& inner) {
  if (!inner.extent.width || !inner.extent.height) return true;
  return inner.offset.x >= outer.offset.x && inner.offset.y >= outer.offset.y &&
         int64_t(inner.offset.x) + inner.extent.width <=
             int64_t(outer.offset.x) + outer.extent.width &&
         int64_t(inner.offset.y) + inner.extent.height <=
             int64_t(outer.offset.y) + outer.extent.height;
}
NdR3Rect NdR3ToRect(const VkRect2D& r) {
  NdR3Rect out;
  out.x = r.offset.x;
  out.y = r.offset.y;
  out.width = r.extent.width;
  out.height = r.extent.height;
  return out;
}

// Proof (1): the clear's scope wrote every texel the materialization would read, per eye.
bool NdR3Covers(const quest_stereo::ScopeTreatment& clear, const quest_stereo::ScopeTreatment& mat) {
  if (clear.dead_skip || clear.multiview) return false;
  if (clear.kind == 1) {  // eye source: each eye's twin cleared over its own area
    return mat.kind == 1 && NdR3RectContains(clear.left_area, mat.left_area) &&
           NdR3RectContains(clear.right_area, mat.right_area);
  }
  if (clear.kind == 2) return false;  // mixed: not replayed for the right eye
  // Shared (3) or unrecorded (0): one image for both eyes, cleared over left_area.
  return NdR3RectContains(clear.left_area, mat.left_area) &&
         (mat.kind != 1 || NdR3RectContains(clear.left_area, mat.right_area));
}

// The bytes one texel of `format` holds for an exactly representable value (QuestExactClear
// CopyValue said so: no rounding anywhere). False: format not handled by the oracle.
bool NdR3ColourTexel(VkFormat format, const std::array<float, 4>& v, std::array<uint8_t, 16>& out,
                     uint32_t& size) {
  out = {};
  const auto half = [](float f) -> uint16_t {
    const uint32_t b = std::bit_cast<uint32_t>(f);
    const uint16_t sign = uint16_t((b >> 16) & 0x8000u);
    if ((b & 0x7FFFFFFFu) == 0) return sign;
    const int32_t exponent = int32_t((b >> 23) & 0xFFu) - 127 + 15;  // 1..30 (exact, normal)
    return uint16_t(sign | (uint32_t(exponent) << 10) | ((b >> 13) & 0x3FFu));
  };
  switch (format) {
    case VK_FORMAT_R16G16B16A16_SFLOAT:
      for (uint32_t c = 0; c < 4; ++c) {
        const uint16_t h = half(v[c]);
        std::memcpy(out.data() + 2 * c, &h, 2);
      }
      size = 8;
      return true;
    case VK_FORMAT_R32G32B32A32_SFLOAT:
      std::memcpy(out.data(), v.data(), 16);
      size = 16;
      return true;
    case VK_FORMAT_R8G8B8A8_UNORM:
      for (uint32_t c = 0; c < 4; ++c) out[c] = v[c] == 1.0f ? 0xFF : 0x00;
      size = 4;
      return true;
    case VK_FORMAT_B8G8R8A8_UNORM:
      out[0] = v[2] == 1.0f ? 0xFF : 0x00;
      out[1] = v[1] == 1.0f ? 0xFF : 0x00;
      out[2] = v[0] == 1.0f ? 0xFF : 0x00;
      out[3] = v[3] == 1.0f ? 0xFF : 0x00;
      size = 4;
      return true;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: {
      const uint32_t packed = (v[0] == 1.0f ? 0x3FFu : 0u) | (v[1] == 1.0f ? 0x3FFu << 10 : 0u) |
                              (v[2] == 1.0f ? 0x3FFu << 20 : 0u) | (v[3] == 1.0f ? 0x3u << 30 : 0u);
      std::memcpy(out.data(), &packed, 4);
      size = 4;
      return true;
    }
    default:
      return false;
  }
}

std::string NdR3Hex(const uint8_t* bytes, uint32_t size) {
  std::string text;
  for (uint32_t i = 0; i < size; ++i) text += fmt::format("{:02X}", bytes[i]);
  return text;
}

void NdR3DestroyReadback(NdR3Readback& rb) {
  const ui::vulkan::VulkanDevice* device = g_nd_r3_clears.device;
  if (!device) return;
  const auto& dfn = device->functions();
  if (rb.mapping) dfn.vkUnmapMemory(device->device(), rb.memory);
  if (rb.buffer) dfn.vkDestroyBuffer(device->device(), rb.buffer, nullptr);
  if (rb.memory) dfn.vkFreeMemory(device->device(), rb.memory, nullptr);
  rb.buffer = VK_NULL_HANDLE;
  rb.memory = VK_NULL_HANDLE;
  rb.mapping = nullptr;
  rb.capacity = 0;
}

// Host-visible readback buffer of at least `size` bytes (CPU-cached preferred).
bool NdR3EnsureReadback(NdR3Readback& rb, VkDeviceSize size) {
  const ui::vulkan::VulkanDevice* device = g_nd_r3_clears.device;
  if (rb.failed || !device) return false;
  if (rb.buffer && rb.capacity >= size) return true;
  NdR3DestroyReadback(rb);
  const auto& dfn = device->functions();
  const VkDevice vk_device = device->device();
  const VkDeviceSize capacity = (size + (VkDeviceSize(1) << 20) - 1) & ~((VkDeviceSize(1) << 20) - 1);
  VkBufferCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  info.size = capacity;
  info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  bool ok = dfn.vkCreateBuffer(vk_device, &info, nullptr, &rb.buffer) == VK_SUCCESS;
  VkMemoryRequirements requirements{};
  uint32_t type = UINT32_MAX;
  if (ok) {
    dfn.vkGetBufferMemoryRequirements(vk_device, rb.buffer, &requirements);
    type = ui::vulkan::util::ChooseHostMemoryType(device->memory_types(),
                                                  requirements.memoryTypeBits, true);
    ok = type != UINT32_MAX;
  }
  if (ok) {
    VkMemoryAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = type;
    ok = dfn.vkAllocateMemory(vk_device, &allocate, nullptr, &rb.memory) == VK_SUCCESS &&
         dfn.vkBindBufferMemory(vk_device, rb.buffer, rb.memory, 0) == VK_SUCCESS;
  }
  void* mapping = nullptr;
  if (ok) ok = dfn.vkMapMemory(vk_device, rb.memory, 0, VK_WHOLE_SIZE, 0, &mapping) == VK_SUCCESS;
  if (!ok) {
    NdR3DestroyReadback(rb);
    rb.failed = true;
    NdLog("nd-r3-oracle: readback buffer creation failed (micro-oracle of this item off)");
    return false;
  }
  rb.mapping = static_cast<uint8_t*>(mapping);
  rb.capacity = capacity;
  rb.coherent = (device->memory_types().host_coherent & (1u << type)) != 0;
  NdLog(fmt::format("nd-r3-oracle: readback buffer {} MB", capacity >> 20));
  return true;
}

// Records the reference copies of `surface` (aspects = parts' aspects) over the fold areas of
// both eyes into rb. Outside any rendering scope. The image goes TRANSFER_SRC and back to its
// tracked layout; the stereo layer mirrors both barriers on the twin (queued behind the right
// replay of the scope that wrote it) and flushes the queued right-eye work before each copy
// (WCopyImageToBuffer), so the twin copy sees the right eye's result.
struct NdR3Aspect {
  VkImageAspectFlags aspect = 0;
  uint32_t texel = 0;
  std::array<uint8_t, 16> want{};
};
template <typename Surface>
bool NdR3ScheduleReadback(VkCommandBuffer command_buffer, NdR3Readback& rb, const Surface& surface,
                          const NdR3Aspect* aspects, uint32_t aspect_count,
                          const quest_stereo::ScopeTreatment& treatment, size_t command_index,
                          const char* item) {
  const ui::vulkan::VulkanDevice* device = g_nd_r3_clears.device;
  const auto skip = [&](const char* reason) {
    NdLog(fmt::format("nd-r3-oracle-skip item={} f={} reason={}", item, g_nd_r3.frame, reason));
    return false;
  };
  if (!device) return skip("device");
  if (rb.pending) return skip("busy");
  uint32_t right_layer = 0;
  const VkImage left_image = surface.resource.image;
  const VkImage right_image =
      treatment.kind == 1 ? quest_stereo::RightEye(left_image, &right_layer) : VK_NULL_HANDLE;
  const VkRect2D image_rect{{0, 0}, {surface.width, surface.height}};
  if (!NdR3RectContains(image_rect, treatment.left_area) ||
      (right_image && !NdR3RectContains(image_rect, treatment.right_area)))
    return skip("area");
  rb.part_count = 0;
  VkDeviceSize total = 0;
  for (uint32_t eye = 0; eye < (right_image ? 2u : 1u); ++eye) {
    const VkRect2D& area = eye ? treatment.right_area : treatment.left_area;
    if (!area.extent.width || !area.extent.height) continue;
    for (uint32_t a = 0; a < aspect_count && rb.part_count < rb.parts.size(); ++a) {
      NdR3Readback::Part& part = rb.parts[rb.part_count++];
      part.offset = total;
      part.x = area.offset.x;
      part.y = area.offset.y;
      part.width = area.extent.width;
      part.height = area.extent.height;
      part.texel = aspects[a].texel;
      part.eye = eye;
      part.aspect = aspects[a].aspect;
      part.want = aspects[a].want;
      total = (total + VkDeviceSize(part.width) * part.height * part.texel + 255) & ~VkDeviceSize(255);
    }
  }
  if (!rb.part_count) return skip("empty");
  if (!NdR3EnsureReadback(rb, total)) return skip("buffer");
  const auto& dfn = device->functions();
  VkImageAspectFlags all = 0;
  for (uint32_t a = 0; a < aspect_count; ++a) all |= aspects[a].aspect;
  const VkImageAspectFlags barrier_aspect =
      (all & VK_IMAGE_ASPECT_COLOR_BIT) ? VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT)
                                        : (surface.aspect & (VK_IMAGE_ASPECT_DEPTH_BIT |
                                                             VK_IMAGE_ASPECT_STENCIL_BIT));
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(surface.layout, surface.aspect);
  VkImageMemoryBarrier barrier{};
  barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  barrier.srcAccessMask = sync.access;
  barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barrier.oldLayout = surface.layout;
  barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = left_image;
  barrier.subresourceRange = {barrier_aspect, 0, 1, 0, 1};
  dfn.vkCmdPipelineBarrier(command_buffer, sync.stages, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                           nullptr, 0, nullptr, 1, &barrier);
  for (uint32_t eye = 0; eye < (right_image ? 2u : 1u); ++eye) {
    std::array<VkBufferImageCopy, 4> regions{};
    uint32_t count = 0;
    for (uint32_t p = 0; p < rb.part_count; ++p) {
      const NdR3Readback::Part& part = rb.parts[p];
      if (part.eye != eye) continue;
      VkBufferImageCopy& region = regions[count++];
      region.bufferOffset = part.offset;
      region.imageSubresource = {part.aspect, 0, eye ? right_layer : 0u, 1};
      region.imageOffset = {part.x, part.y, 0};
      region.imageExtent = {part.width, part.height, 1};
    }
    if (count)
      dfn.vkCmdCopyImageToBuffer(command_buffer, eye ? right_image : left_image,
                                 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb.buffer, count,
                                 regions.data());
  }
  barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barrier.dstAccessMask = sync.access;
  barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barrier.newLayout = surface.layout;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, sync.stages, 0, 0,
                           nullptr, 0, nullptr, 1, &barrier);
  VkBufferMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  host.buffer = rb.buffer;
  host.size = VK_WHOLE_SIZE;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &host, 0, nullptr);
  rb.pending = true;
  rb.pending_slot = g_nd_r3_clears.slot;
  rb.pending_latch = g_nd_r3.latch_count;
  rb.frame = g_nd_r3.frame;
  rb.command_index = command_index;
  rb.format = uint32_t(surface.format);
  return true;
}

void NdR3Report() {
  NdR3FrameState& s = g_nd_r3;
  // C2 "other": the T4 gate's own refusals of a found record.
  auto& c2 = s.counters[kNdR3ItemC2].v;
  const uint64_t outcomes = c2[kNdR3C2Admitted] + c2[kNdR3C2Inexact] + c2[kNdR3C2Image] +
                            c2[kNdR3C2Dest] + c2[kNdR3C2Source] + c2[kNdR3C2Sampled];
  c2[kNdR3C2Other] = c2[kNdR3C2Found] > outcomes ? c2[kNdR3C2Found] - outcomes : 0;
  const double n = double(s.report_frames ? s.report_frames : 1);
  std::string items;
  for (uint32_t item = 0; item < kNdR3ItemCount; ++item) {
    const NdR3ItemCounters& c = s.counters[item];
    uint64_t any = 0;
    for (uint64_t v : c.v) any |= v;
    if (!any) continue;
    items += fmt::format(" {}=", kNdR3ItemNames[item]);
    const uint32_t slots = c.name_count ? c.name_count : 16;
    bool first = true;
    for (uint32_t i = 0; i < slots; ++i) {
      if (!c.name_count && !c.v[i]) continue;
      items += fmt::format("{}{}:{:.2f}", first ? "" : ",",
                          c.name_count ? std::string(c.names[i]) : fmt::format("r{}", i), c.v[i] / n);
      first = false;
    }
  }
  NdLog(fmt::format("nd-r3/clears: n={} loads=0x{:X} micro={}{} events_dropped={}", s.report_frames,
                    s.loads, REXCVAR_GET(gta4_quest_nd_r3_micro_oracle), items, s.events_dropped));
  for (NdR3ItemCounters& c : s.counters) c.v = {};
  s.events_dropped = 0;
  s.report_frames = 0;
}

}  // namespace

// Once per RecordNativeFrame, before any item decides (hook after NdLaLatch). Not idempotent:
// call it from that one place only (nd_r3_common.h).
void NdR3LatchFrame(uint32_t frame, const ui::vulkan::VulkanDevice* device, uint32_t slot) {
  NdR3FrameState& s = g_nd_r3;
  NdR3ClearsState& c = g_nd_r3_clears;
  const uint32_t loads = (REXCVAR_GET(gta4_quest_nd_loads) | g_nd_r3_n2_loads) & kNdR3LoadKnown;
  const uint32_t micro = REXCVAR_GET(gta4_quest_nd_r3_micro_oracle);
  if (s.report_frames && (s.report_frames >= 150 || (!loads && !micro))) NdR3Report();
  ++s.latch_count;
  s.frame = frame;
  s.loads = loads;
  s.reference_mask = 0;
  s.sample_mask = 0;
  s.micro_frame = false;
  s.event_count = 0;
  c.device = device;
  c.slot = slot & 1u;
  c.before_valid = false;
  c.c2_sample.armed = false;
  c.c1_sample.armed = false;
  if (!c.records.empty()) c.records.clear();
  if (!loads && !micro) return;
  if (!s.counters[kNdR3ItemC1].names) {
    NdR3RegisterReasons(kNdR3ItemC1, kNdR3C1Names, kNdR3C1Slots);
    NdR3RegisterReasons(kNdR3ItemC2, kNdR3C2Names, kNdR3C2Slots);
  }
  ++s.report_frames;
  for (NdR3Readback& rb : c.rb) {
    if (rb.pending && s.latch_count - rb.pending_latch > 8) {  // the slot never completed
      rb.pending = false;
      NdLog(fmt::format("nd-r3-oracle-skip f={} reason=lost", rb.frame));
    }
  }
  const uint32_t sampled = loads & (kNdR3LoadC1 | kNdR3LoadC2);
  if (micro && sampled && ++c.micro_counter % micro == 0) {
    s.micro_frame = true;
    s.sample_mask = sampled & ~(c.rb[0].pending || c.rb[0].failed ? kNdR3LoadC1 : 0u) &
                    ~(c.rb[1].pending || c.rb[1].failed ? kNdR3LoadC2 : 0u);
  }
}

// ------------------------------------------------------------------------------- C1 ----
// A carried clear (T4 path; counted whatever turned the path on). Event for the oracle.
template <typename Surface>
void NdR3C1Carried(const Surface* depth_surface, bool depth, bool stencil, float depth_value,
                   uint32_t stencil_value, const quest_stereo::ScopeTreatment& treatment,
                   size_t command_index) {
  if (!g_nd_r3.loads) return;
  NdR3Count(kNdR3ItemC1, kNdR3C1Carried);
  if (NdR3Event* e = NdR3PushEvent(kNdR3ItemC1)) {
    e->command_index = command_index;
    if (depth_surface && (depth || stencil)) {
      e->image = NativeVulkanHandleIdentity(depth_surface->resource.image);
      e->right_image = NativeVulkanHandleIdentity(
          treatment.kind == 1 ? quest_stereo::RightEye(depth_surface->resource.image, &e->right_layer)
                              : VK_NULL_HANDLE);
      e->format = uint32_t(depth_surface->format);
    }
    e->aspects = (depth ? uint32_t(VK_IMAGE_ASPECT_DEPTH_BIT) : 0u) |
                 (stencil ? uint32_t(VK_IMAGE_ASPECT_STENCIL_BIT) : 0u);
    e->stereo_kind = treatment.kind;
    e->left = NdR3ToRect(treatment.left_area);
    e->right = NdR3ToRect(treatment.right_area);
    e->bits[0] = std::bit_cast<uint32_t>(depth_value);
    e->bits[1] = stencil_value;
  }
}

// Micro-oracle: is this carry (about to be applied: matched) the frame's C1 sample? Only a
// carry into a scope with commands (not another clear scope) that folds depth and / or stencil
// of a D32 surface and no colour. True: the caller runs the deferred scope as today and calls
// NdR3C1Readback before beginning this scope.
template <typename Surface>
bool NdR3C1TakeSample(bool next_is_clear, const VkRenderingAttachmentInfo* pending_colors,
                      uint32_t pending_color_count, const Surface* depth_surface, bool fold_depth,
                      bool fold_stencil, float depth_value, uint32_t stencil_value,
                      const quest_stereo::ScopeTreatment& treatment, size_t command_index) {
  if (!(g_nd_r3.sample_mask & kNdR3LoadC1) || !NdR3Want(kNdR3LoadC1) || next_is_clear ||
      !depth_surface || (!fold_depth && !fold_stencil) || treatment.dead_skip || treatment.multiview)
    return false;
  for (uint32_t i = 0; i < pending_color_count && i < kRenderTargetCount; ++i)
    if (pending_colors[i].imageView && pending_colors[i].loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR)
      return false;
  if (fold_depth && depth_surface->format != VK_FORMAT_D32_SFLOAT &&
      depth_surface->format != VK_FORMAT_D32_SFLOAT_S8_UINT) {
    NdR3Count(kNdR3ItemC1, kNdR3C1SampleSkip);
    return false;
  }
  NdR3ClearsState::C1Sample& sample = g_nd_r3_clears.c1_sample;
  sample.armed = true;
  sample.command_index = command_index;
  sample.depth = fold_depth;
  sample.stencil = fold_stencil;
  sample.depth_bits = std::bit_cast<uint32_t>(depth_value);
  sample.stencil_value = stencil_value & 0xFFu;
  sample.treatment = treatment;
  g_nd_r3.sample_mask &= ~kNdR3LoadC1;
  NdR3Count(kNdR3ItemC1, kNdR3C1Sampled);
  return true;
}

// After the sampled deferred scope ran (its right replay is queued): copy the folded aspects.
template <typename Surface>
void NdR3C1Readback(VkCommandBuffer command_buffer, const Surface& depth_surface) {
  NdR3ClearsState::C1Sample& sample = g_nd_r3_clears.c1_sample;
  if (!sample.armed) return;
  sample.armed = false;
  std::array<NdR3Aspect, 2> aspects{};
  uint32_t count = 0;
  if (sample.depth) {
    aspects[count].aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
    aspects[count].texel = 4;
    std::memcpy(aspects[count].want.data(), &sample.depth_bits, 4);
    ++count;
  }
  if (sample.stencil) {
    aspects[count].aspect = VK_IMAGE_ASPECT_STENCIL_BIT;
    aspects[count].texel = 1;
    aspects[count].want[0] = uint8_t(sample.stencil_value);
    ++count;
  }
  NdR3ScheduleReadback(command_buffer, g_nd_r3_clears.rb[0], depth_surface, aspects.data(), count,
                       sample.treatment, sample.command_index, "c1");
}

// ------------------------------------------------------------------------------- C2 ----
// RecordResolveClears, right before vkCmdBeginRendering of the clear's scope: the treatment
// WBeginRendering is about to apply (dead skip and eye window are decided there).
inline void NdR3C2BeforeResolveClear(VkCommandBuffer command_buffer, const VkRenderingInfo& info,
                                     bool depth) {
  NdR3ClearsState& c = g_nd_r3_clears;
  c.before_valid = false;
  if (depth || !NdR3Want(kNdR3LoadC2) ||
      !(REXCVAR_GET(gta4_quest_clear_materialize) || (g_nd_r3_n2_loads & kNdR3LoadC2)))
    return;
  c.before = quest_stereo::GetScopeTreatment(command_buffer, info);
  c.before_valid = true;
}

// RecordResolveClears, after the kResolveClear claim: record a whole-surface colour clear.
template <typename Surface>
void NdR3C2AfterResolveClear(const Surface& surface, bool depth, bool full_rectangle,
                             const uint32_t bits[4], size_t command_index) {
  NdR3ClearsState& c = g_nd_r3_clears;
  const bool valid = c.before_valid;
  c.before_valid = false;
  if (!valid || depth || !full_rectangle || surface.is_reflection ||
      surface.aspect != VK_IMAGE_ASPECT_COLOR_BIT || surface.samples != VK_SAMPLE_COUNT_1_BIT ||
      c.before.dead_skip || c.before.multiview)
    return;
  std::erase_if(c.records, [&](const NdR3ResolveClearRecord& r) { return r.surface == &surface; });
  NdR3ResolveClearRecord& record = c.records.emplace_back();
  record.surface = &surface;
  record.image = NativeVulkanHandleIdentity(surface.resource.image);
  record.serial = surface.aspect_content.color.writer_serial;
  record.command_index = command_index;
  std::copy(bits, bits + 4, record.bits.begin());
  record.treatment = c.before;
  NdR3Count(kNdR3ItemC2, kNdR3C2Records);
}

// The clear-materialize gate, owner written by a resolve clear this frame.
template <typename Surface>
const NdR3ResolveClearRecord* NdR3C2FindRecord(const Surface* source) {
  if (!NdR3Want(kNdR3LoadC2)) return nullptr;
  const NdR3ResolveClearRecord* found = nullptr;
  for (const NdR3ResolveClearRecord& r : g_nd_r3_clears.records)
    if (r.surface == source) found = &r;
  NdR3Count(kNdR3ItemC2, found ? kNdR3C2Found : kNdR3C2NoRecord);
  return found;
}
inline void NdR3C2Inexact() { NdR3Count(kNdR3ItemC2, kNdR3C2Inexact); }

// The R3 checks of a resolve-clear record after the T4 gate accepted it (quiet, serial,
// texel-copy geometry, exact value): proof steps (1), (3), (4). True: fold attachment `index`
// (the caller sets its bit in the T4 mask and in its nd_r3 mask). False with the micro-oracle
// sample armed: today's materialization runs and NdR3C2AfterMaterialize reads it back.
template <typename Surface>
bool NdR3C2Admit(const NdR3ResolveClearRecord& record, VkCommandBuffer command_buffer,
                 const Surface& source, const Surface& destination,
                 const quest_stereo::ScopeTreatment& scope, size_t command_index, uint32_t index,
                 const std::array<float, 4>& value) {
  if (NativeVulkanHandleIdentity(source.resource.image) != record.image) {
    NdR3Count(kNdR3ItemC2, kNdR3C2Image);
    return false;
  }
  // The scope RecordSurfaceMaterialization would begin: destination view, full extent.
  VkRenderingAttachmentInfo attachment{};
  attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  attachment.imageView = destination.resource.view;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea.extent = {destination.width, destination.height};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &attachment;
  const quest_stereo::ScopeTreatment mat = quest_stereo::GetScopeTreatment(command_buffer, info);
  const bool kind_ok = mat.kind == 0 || mat.kind == 1 || (mat.kind == 3 && record.treatment.kind != 1);
  if (!kind_ok || mat.dead_skip || mat.multiview || scope.dead_skip ||
      !quest_stereo::SameScopeTreatment(mat, scope)) {
    NdR3Count(kNdR3ItemC2, kNdR3C2Dest);
    return false;
  }
  if (!NdR3Covers(record.treatment, mat)) {
    NdR3Count(kNdR3ItemC2, kNdR3C2Source);
    return false;
  }
  NdR3ClearsState& c = g_nd_r3_clears;
  if (g_nd_r3.sample_mask & kNdR3LoadC2) {
    NdR3ClearsState::C2Sample& sample = c.c2_sample;
    if (NdR3ColourTexel(destination.format, value, sample.want, sample.texel)) {
      g_nd_r3.sample_mask &= ~kNdR3LoadC2;
      sample.armed = true;
      sample.command_index = command_index;
      sample.index = index;
      sample.mat = mat;
      NdR3Count(kNdR3ItemC2, kNdR3C2Sampled);
      return false;
    }
  }
  NdR3C2Fold& fold = c.folds[index];
  fold.mat = mat;
  fold.source_view = source.resource.view;
  fold.value = value;
  fold.command_index = command_index;
  NdR3Count(kNdR3ItemC2, kNdR3C2Admitted);
  return true;
}

// Right before the scope begins (after the other attachments' materializations): the folds
// whose materialization treatment is no longer the scope's (proof (3)). Their bits are to be
// materialized late by the caller.
inline uint32_t NdR3C2Recheck(uint32_t mask, const quest_stereo::ScopeTreatment& scope) {
  uint32_t late = 0;
  for (uint32_t index = 0; index < kRenderTargetCount; ++index) {
    if ((mask & (1u << index)) && !quest_stereo::SameScopeTreatment(g_nd_r3_clears.folds[index].mat, scope))
      late |= 1u << index;
  }
  if (late) NdR3Count(kNdR3ItemC2, kNdR3C2Late, uint64_t(std::popcount(late)));
  return late;
}

// The scope begins with attachment `index` folded: the consumption the materialization's
// host set would have made (proof (4)) and the oracle event.
template <typename Surface>
void NdR3C2Commit(VkCommandBuffer command_buffer, uint32_t index, const Surface& destination) {
  const NdR3C2Fold& fold = g_nd_r3_clears.folds[index];
  if (fold.source_view) quest_stereo::NoteSampledViews(command_buffer, &fold.source_view, 1);
  NdR3Count(kNdR3ItemC2, kNdR3C2Folded);
  if (NdR3Event* e = NdR3PushEvent(kNdR3ItemC2)) {
    e->command_index = fold.command_index;
    e->image = NativeVulkanHandleIdentity(destination.resource.image);
    e->right_image = NativeVulkanHandleIdentity(
        fold.mat.kind == 1 ? quest_stereo::RightEye(destination.resource.image, &e->right_layer)
                           : VK_NULL_HANDLE);
    e->format = uint32_t(destination.format);
    e->aspects = VK_IMAGE_ASPECT_COLOR_BIT;
    e->stereo_kind = fold.mat.kind;
    e->left = NdR3ToRect(fold.mat.left_area);
    e->right = NdR3ToRect(fold.mat.right_area);
    for (uint32_t i = 0; i < 4; ++i) e->bits[i] = std::bit_cast<uint32_t>(fold.value[i]);
  }
}

// After today's materialization of a sampled fold, before the scope begins: read c813 back.
template <typename SurfaceArray>
void NdR3C2AfterMaterialize(VkCommandBuffer command_buffer, const SurfaceArray& color_surfaces,
                            size_t command_index) {
  NdR3ClearsState::C2Sample& sample = g_nd_r3_clears.c2_sample;
  if (!sample.armed || sample.command_index != command_index) return;
  sample.armed = false;
  if (sample.index >= kRenderTargetCount || !color_surfaces[sample.index]) return;
  NdR3Aspect aspect{};
  aspect.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
  aspect.texel = sample.texel;
  aspect.want = sample.want;
  NdR3ScheduleReadback(command_buffer, g_nd_r3_clears.rb[1], *color_surfaces[sample.index], &aspect, 1,
                       sample.mat, command_index, "c2");
}

// --------------------------------------------------------------- readback comparison ----
// CompleteNativeFrameSlot (after the slot's fence): compare the pending readbacks of `slot`.
void NdR3OnSlotCompleted(uint32_t slot) {
  NdR3ClearsState& c = g_nd_r3_clears;
  for (uint32_t item = 0; item < c.rb.size(); ++item) {
    NdR3Readback& rb = c.rb[item];
    // (A completion of this slot before the next latch is the previous submission's.)
    if (!rb.pending || slot != rb.pending_slot || g_nd_r3.latch_count == rb.pending_latch ||
        !rb.mapping || !c.device)
      continue;
    rb.pending = false;
    if (!rb.coherent) {
      VkMappedMemoryRange range{};
      range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
      range.memory = rb.memory;
      range.size = VK_WHOLE_SIZE;
      c.device->functions().vkInvalidateMappedMemoryRanges(c.device->device(), 1, &range);
    }
    uint64_t px[2] = {}, diff[2] = {};
    std::string first;
    for (uint32_t p = 0; p < rb.part_count; ++p) {
      const NdR3Readback::Part& part = rb.parts[p];
      const uint8_t* base = rb.mapping + part.offset;
      for (uint32_t y = 0; y < part.height; ++y) {
        for (uint32_t x = 0; x < part.width; ++x) {
          const uint8_t* texel = base + (uint64_t(y) * part.width + x) * part.texel;
          ++px[part.eye];
          if (std::memcmp(texel, part.want.data(), part.texel) == 0) continue;
          ++diff[part.eye];
          if (first.empty())
            first = fmt::format("{}:{},{}={}", part.eye ? "R" : "L", part.x + int32_t(x),
                                part.y + int32_t(y), NdR3Hex(texel, part.texel));
        }
      }
    }
    std::string want;
    for (uint32_t p = 0; p < rb.part_count; ++p)
      if (rb.parts[p].eye == 0) want += (want.empty() ? "" : "/") + NdR3Hex(rb.parts[p].want.data(), rb.parts[p].texel);
    NdLog(fmt::format("nd-r3-oracle item={} f={} cmd={} win_diff={} full_diff=n/a L={}/{} R={}/{} "
                      "fmt={} want={} first={}",
                      item ? "c2" : "c1", rb.frame, rb.command_index, diff[0] + diff[1], px[0],
                      diff[0], px[1], diff[1], rb.format, want, first.empty() ? "-" : first));
  }
}

// Device teardown (next to NdR3Release): the micro-oracle's readback buffers.
void NdR3ClearsRelease() {
  for (NdR3Readback& rb : g_nd_r3_clears.rb) {
    NdR3DestroyReadback(rb);
    rb.pending = false;
    rb.failed = false;
  }
  g_nd_r3_clears.records.clear();
  g_nd_r3_clears.device = nullptr;
}
