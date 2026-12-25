// R7 v2 A-full, step S7:
// the nd layout, its per-slot window sets and the record window ring. Part of quest/deferred
// (included by graphics_system.cpp inside rex::graphics::gta4_native after nd_la.inc). Nothing draws
// through them yet (S9); the only user is the self-test below.
//
// OBJECTS (created only with gta4_quest_nd_af_layout = 1 at launch; setprop
// debug.gta4.nd_af_layout 0/1 wins; default 0 = none of them exists, the device, the layouts
// and every command are exactly as before):
//  * nd_ubo_set_layout_: the three bindings of ubo_constants_set_layout_ (UNIFORM_BUFFER_DYNAMIC,
//    binding 0 VS bank, 1 PS bank, 2 shared), but binding 0 is VERTEX | FRAGMENT ("b0ext": the
//    nd-PS reads its record from binding 0). Three dynamic offsets, so the stereo tape keeps its
//    TrackSets fast path (one set per bind);
//  * nd_pipeline_layout_: sets 0..1 and the push range of pipeline_layout_ plus nd_ubo_set_layout_
//    as set 2. Sets 0..1 and the pushes stay valid across nd <-> stock pipelines (layout
//    compatibility); only set 2 is rebound, which the recorder does anyway (ubo_bound_layout_);
//  * nd_window_sets_[slot] (pool nd_window_pool_): binding 0 = nd_window_ring_ with range 65536
//    (the window), binding 1 = worker_constant_ring_ with range kPixelConstantsSize (the head's PS
//    bank in the worker ring), binding 2 = the slot's arena with range sizeof(NativeSharedConstants)
//    (the head's shared identity), written when the slot first binds (as worker_ring_ubo_sets_);
//  * nd_window_ring_: host-visible, kNdAfRingSegments (= kWorkerRingSegments) segments of
//    4 MiB + 64 KiB (nd_af_layout.h): the worker writes windows into the segment it writes bank
//    copies to (worker_ring_segment_, S9), so the worker ring's reuse rule covers the windows.
//    First window of every segment zeroed at creation (header {nwin - 1 = 0}: an "empty window").
// Refusals (logged once, the objects are not created, A-full stays off): the uniform banks are
// off (gta4_native_ubo_constants / _ubo_layout / _constant_align64), the worker constant ring is
// off, the descriptor backend is not indexed, or the device limits (nd_af_layout.h
// NdAfLayoutLimitsRefusal: maxUniformBufferRange >= 65536, minUniformBufferOffsetAlignment
// divides 64, maxDescriptorSetUniformBuffersDynamic >= 3).
// The stereo tape knows nd_pipeline_layout_ as its third draw layout (SetDrawLayouts).
//
// SELF-TEST gta4_quest_nd_af_selftest N (live; 0 = off): on every N-th recorded frame, the first
// draw that binds the uniform banks with pipeline_layout_ first binds nd_window_sets_[slot] at
// set 2 through nd_pipeline_layout_ (offsets: the window at the start of segment frame % 6, the
// draw's own PS bank offset when it lies in the worker ring else 0, the draw's shared offset),
// then BindUboConstantBanks binds the stock set 2 as always (ubo_bound_layout_ is cleared). No
// shader reads the window: the picture is unchanged by construction; the test proves the set
// layout, pool, descriptor writes, dynamic offsets and ranges are valid, that sets 0..1 survive
// an nd bind (layout compatibility) and that the stereo tape records and replays the nd bind for
// the right eye as a draw bind. Logcat GTA4ND:
//   af-window ready layout=<handle> ring=<segments>x<bytes> range=65536 nonuniform=<0|1>
//       max_ubo_range=<n> ubo_align=<n>                                      once, when created
//   af-window refused <reason>                                               once
//   af-window selftest binds=<n> frame=<f> slot=<s> window=+<off> ps=+<off> shared=+<off>
//                                                         (first bind, then every 600 binds)
REXCVAR_DEFINE_BOOL(gta4_quest_nd_af_layout, true, "GTA IV/Graphics/Native Renderer",
                    "R7 v2 A-full S7: create the nd pipeline layout (set 2 with binding 0 "
                    "visible to VS and FS), its window sets and the record window ring (24 MiB "
                    "host-visible); nothing draws with them yet. Needs a relaunch (setprop "
                    "debug.gta4.nd_af_layout 0/1 wins). 0 = nothing created")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_af_selftest, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 A-full S7 self-test (needs gta4_quest_nd_af_layout): on every N-th "
                      "recorded frame bind an empty window set before one draw (the stock set is "
                      "bound again before the draw; no visual change). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

#include "deferred/nd_af_layout.h"

namespace {

// gta4_quest_nd_af_layout, latched at the first call (CreateNativeDescriptors).
bool NdAfLayoutWanted() {
  static const bool wanted = [] {
    bool on = REXCVAR_GET(gta4_quest_nd_af_layout);
#if defined(__ANDROID__)
    char text[PROP_VALUE_MAX] = {};
    if (__system_property_get("debug.gta4.nd_af_layout", text) > 0 &&
        (text[0] == '0' || text[0] == '1') && text[1] == 0)
      on = text[0] == '1';
#endif
    return on;
  }();
  return wanted;
}

}  // namespace

// CreateNativeDescriptors, after the uniform-bank set layout and sets (before
// InitializeWorkerConstantRing): the nd set layout, pool and per-slot sets.
void Gta4NativeGraphicsSystem::NdAfCreateSetLayout(bool indexed) {
  if (!NdAfLayoutWanted()) [[likely]] return;
  static bool refusal_logged = false;
  const auto refuse = [this](const char* reason) {
    if (!refusal_logged) NdLog(fmt::format("af-window refused {}", reason));
    refusal_logged = true;
    NdAfWindowDestroy();
  };
  if (!REXCVAR_GET(gta4_native_ubo_constants) || !REXCVAR_GET(gta4_native_ubo_layout) ||
      !REXCVAR_GET(gta4_native_constant_align64))
    return refuse("ubo_banks_off");
  if (!REXCVAR_GET(gta4_native_worker_constant_ring)) return refuse("worker_ring_off");
  if (!indexed) return refuse("descriptors_not_indexed");
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  VkPhysicalDeviceProperties properties{};
  vulkan_device->vulkan_instance()->functions().vkGetPhysicalDeviceProperties(
      vulkan_device->physical_device(), &properties);
  if (const char* reason = NdAfLayoutLimitsRefusal(
          properties.limits.maxUniformBufferRange,
          properties.limits.minUniformBufferOffsetAlignment,
          properties.limits.maxDescriptorSetUniformBuffersDynamic))
    return refuse(reason);

  std::array<VkDescriptorSetLayoutBinding, 3> bindings{};
  for (uint32_t index = 0; index < 3; ++index) {
    bindings[index].binding = index;
    bindings[index].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    bindings[index].descriptorCount = 1;
    // As ubo_constants_set_layout_, except binding 0 (b0ext): VS and FS.
    bindings[index].stageFlags = index == 1 ? VK_SHADER_STAGE_FRAGMENT_BIT
                                            : VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  }
  VkDescriptorSetLayoutCreateInfo layout_info{};
  layout_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  layout_info.bindingCount = uint32_t(bindings.size());
  layout_info.pBindings = bindings.data();
  if (dfn.vkCreateDescriptorSetLayout(device, &layout_info, nullptr, &nd_ubo_set_layout_) !=
      VK_SUCCESS) {
    nd_ubo_set_layout_ = VK_NULL_HANDLE;
    return refuse("set_layout");
  }
  VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
                                 3 * uint32_t(nd_window_sets_.size())};
  VkDescriptorPoolCreateInfo pool_info{};
  pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool_info.maxSets = uint32_t(nd_window_sets_.size());
  pool_info.poolSizeCount = 1;
  pool_info.pPoolSizes = &pool_size;
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &nd_window_pool_) != VK_SUCCESS) {
    nd_window_pool_ = VK_NULL_HANDLE;
    return refuse("pool");
  }
  std::array<VkDescriptorSetLayout, std::tuple_size_v<decltype(nd_window_sets_)>> layouts;
  layouts.fill(nd_ubo_set_layout_);
  VkDescriptorSetAllocateInfo allocate_info{};
  allocate_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocate_info.descriptorPool = nd_window_pool_;
  allocate_info.descriptorSetCount = uint32_t(layouts.size());
  allocate_info.pSetLayouts = layouts.data();
  if (dfn.vkAllocateDescriptorSets(device, &allocate_info, nd_window_sets_.data()) != VK_SUCCESS) {
    nd_window_sets_.fill(VK_NULL_HANDLE);
    return refuse("sets");
  }
  nd_window_set_shared_buffers_.fill(VK_NULL_HANDLE);
}

// InitializeWorkerConstantRing (under worker_ring_mutex_), once the worker ring exists and its
// own sets are written: the window ring and bindings 0 / 1 of the nd sets.
void Gta4NativeGraphicsSystem::NdAfInitWindowRing(uint32_t segments) {
  if (!nd_window_sets_[0]) [[likely]] return;
  if (segments != kNdAfRingSegments) {
    NdLog(fmt::format("af-window refused ring_segments={} (nd_af_layout.h expects {})", segments,
                      kNdAfRingSegments));
    NdAfWindowDestroy(true);  // under worker_ring_mutex_ (InitializeWorkerConstantRing)
    return;
  }
  if (!nd_window_ring_.buffer) {
    if (!CreateNativeUploadBuffer(NdAfRingBytes(segments), nd_window_ring_, false) ||
        !nd_window_ring_.mapping) {
      if (nd_window_ring_.buffer) DestroyNativeUploadBuffer(nd_window_ring_);
      nd_window_ring_ = NativeUploadBuffer{};
      NdLog("af-window refused ring_allocation");
      NdAfWindowDestroy(true);  // under worker_ring_mutex_
      return;
    }
    // The first window of every segment: zero VS prefix and header {nwin - 1 = 0, 0, 0, 0}.
    for (uint32_t segment = 0; segment < segments; ++segment)
      std::memset(nd_window_ring_.mapping + NdAfRingSegmentBase(segment), 0, kNdAfRingWindowBytes);
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  std::array<VkDescriptorBufferInfo, 2> buffers{};
  buffers[0] = {nd_window_ring_.buffer, 0, kNdAfRingWindowBytes};
  buffers[1] = {worker_constant_ring_.buffer, 0, kPixelConstantsSize};
  for (VkDescriptorSet set : nd_window_sets_) {
    std::array<VkWriteDescriptorSet, 2> writes{};
    for (uint32_t index = 0; index < 2; ++index) {
      writes[index].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      writes[index].dstSet = set;
      writes[index].dstBinding = index;
      writes[index].descriptorCount = 1;
      writes[index].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
      writes[index].pBufferInfo = &buffers[index];
    }
    vulkan_device->functions().vkUpdateDescriptorSets(vulkan_device->device(),
                                                      uint32_t(writes.size()), writes.data(), 0,
                                                      nullptr);
  }
  nd_window_set_shared_buffers_.fill(VK_NULL_HANDLE);
}

// CreateNativeDescriptors, after pipeline_layout_ (`draw_set_layouts`: its kDescriptorSetCount + 1
// set layouts; `eligible`: indexed backend with the uniform-bank set). Returns the layout the
// stereo tape gets as its third draw layout (VK_NULL_HANDLE when off or refused).
VkPipelineLayout Gta4NativeGraphicsSystem::NdAfCreatePipelineLayout(
    const VkDescriptorSetLayout* draw_set_layouts, const VkPushConstantRange& push_range,
    bool eligible) {
  nd_af_window_ready_ = false;
  if (!nd_ubo_set_layout_) [[likely]] return VK_NULL_HANDLE;
  if (!eligible || !nd_window_ring_.buffer) {
    NdLog(fmt::format("af-window refused {}", eligible ? "no_window_ring" : "pipeline_layout"));
    NdAfWindowDestroy();
    return VK_NULL_HANDLE;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  std::array<VkDescriptorSetLayout, kDescriptorSetCount + 1> layouts{};
  std::copy(draw_set_layouts, draw_set_layouts + kDescriptorSetCount, layouts.begin());
  layouts[kDescriptorSetCount] = nd_ubo_set_layout_;
  VkPipelineLayoutCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  info.setLayoutCount = uint32_t(layouts.size());
  info.pSetLayouts = layouts.data();
  info.pushConstantRangeCount = 1;
  info.pPushConstantRanges = &push_range;
  if (vulkan_device->functions().vkCreatePipelineLayout(vulkan_device->device(), &info, nullptr,
                                                        &nd_pipeline_layout_) != VK_SUCCESS) {
    nd_pipeline_layout_ = VK_NULL_HANDLE;
    NdLog("af-window refused pipeline_layout_create");
    NdAfWindowDestroy();
    return VK_NULL_HANDLE;
  }
  VkPhysicalDeviceProperties properties{};
  vulkan_device->vulkan_instance()->functions().vkGetPhysicalDeviceProperties(
      vulkan_device->physical_device(), &properties);
  nd_af_window_ready_ = true;
  nd_af_selftest_frame_ = UINT64_MAX;
  {
    // (BAKE pilot, quest/bake/bake_vk.h) the field draw's layout is made from these sets 0..1 and this push range
    quest_bake::BakeVkLayouts& bl = quest_bake::DrawLayouts();
    bl = quest_bake::BakeVkLayouts{};
    for (uint32_t i = 0; i < kDescriptorSetCount && i < 4; ++i) bl.sets[i] = draw_set_layouts[i];
    bl.count = kDescriptorSetCount;
    bl.push = push_range;
    bl.ok = kDescriptorSetCount <= 4;
  }
  NdLog(fmt::format("af-window ready layout={:#x} ring={}x{} range={} nonuniform={} "
                    "max_ubo_range={} ubo_align={}",
                    uint64_t(nd_pipeline_layout_), kNdAfRingSegments, kNdAfRingSegmentBytes,
                    kNdAfRingWindowBytes, int(::quest_xr::NonUniformSampledEnabled()),
                    properties.limits.maxUniformBufferRange,
                    uint64_t(properties.limits.minUniformBufferOffsetAlignment)));
  return nd_pipeline_layout_;
}

// DestroyNativeRendererObjects (device idle) and the refusals above.
void Gta4NativeGraphicsSystem::NdAfWindowDestroy(bool ring_locked) {
  // R7 v2 A-full S9: the render worker writes record windows into nd_window_ring_ under
  // worker_ring_mutex_ (nd_af_runs.inc NdAfWorkerWrite); the ring leaves under it too.
  std::unique_lock<std::mutex> ring_lock(worker_ring_mutex_, std::defer_lock);
  if (!ring_locked) ring_lock.lock();
  nd_af_window_ready_ = false;
  quest_bake::DrawLayouts() = quest_bake::BakeVkLayouts{};  // (BAKE pilot: no field draw without the nd layout)
  auto* vulkan_provider = provider_ ? static_cast<ui::vulkan::VulkanProvider*>(provider_.get()) : nullptr;
  const ui::vulkan::VulkanDevice* vulkan_device =
      vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (vulkan_device) {
    const auto& dfn = vulkan_device->functions();
    const VkDevice device = vulkan_device->device();
    if (nd_pipeline_layout_) dfn.vkDestroyPipelineLayout(device, nd_pipeline_layout_, nullptr);
    if (nd_window_pool_) dfn.vkDestroyDescriptorPool(device, nd_window_pool_, nullptr);
    if (nd_ubo_set_layout_) dfn.vkDestroyDescriptorSetLayout(device, nd_ubo_set_layout_, nullptr);
    if (nd_window_ring_.buffer) DestroyNativeUploadBuffer(nd_window_ring_);
  }
  nd_pipeline_layout_ = VK_NULL_HANDLE;
  nd_window_pool_ = VK_NULL_HANDLE;
  nd_ubo_set_layout_ = VK_NULL_HANDLE;
  nd_window_ring_ = NativeUploadBuffer{};
  nd_window_sets_.fill(VK_NULL_HANDLE);  // freed with their pool
  nd_window_set_shared_buffers_.fill(VK_NULL_HANDLE);
}

// BindUboConstantBanks (nd_af_window_ready_ only), after its buffer checks, before its own bind.
void Gta4NativeGraphicsSystem::NdAfSelfTestBind(VkCommandBuffer command_buffer,
                                                VkPipelineLayout layout,
                                                const NativeUploadAllocation& pixel,
                                                const NativeUploadAllocation& shared) {
  const uint32_t period = REXCVAR_GET(gta4_quest_nd_af_selftest);
  if (!period || layout != pipeline_layout_) return;
  // (nd_af_lean.inc bit 16): never inside a deferring draw -- its direct bind would stay in the
  // command buffer while NdAfLeanEnd restores the set 2 tracking (the next draw takes it).
  if (native_draw_state_cache_.deferring()) return;
  const uint64_t frame = diagnostic_submitted_frame_;
  if (frame == nd_af_selftest_frame_) return;
  nd_af_selftest_frame_ = frame;
  if (frame % period) return;
  const uint32_t slot = active_frame_slot_;
  if (slot >= nd_window_sets_.size() || !nd_window_sets_[slot]) return;
  const NativeFrameConstantArena& arena = frame_constant_arenas_[slot];
  if (!arena.storage.buffer || shared.buffer != arena.storage.buffer) return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDescriptorSet set = nd_window_sets_[slot];
  if (nd_window_set_shared_buffers_[slot] != arena.storage.buffer) {
    // Same rule as worker_ring_ubo_sets_: the slot has no work in flight when its arena changes.
    VkDescriptorBufferInfo shared_info{arena.storage.buffer, 0, sizeof(NativeSharedConstants)};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set;
    write.dstBinding = 2;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    write.pBufferInfo = &shared_info;
    dfn.vkUpdateDescriptorSets(vulkan_device->device(), 1, &write, 0, nullptr);
    nd_window_set_shared_buffers_[slot] = arena.storage.buffer;
  }
  const bool ring_pixel = worker_constant_ring_.buffer && pixel.buffer == worker_constant_ring_.buffer;
  const std::array<uint32_t, 3> offsets = {
      uint32_t(NdAfRingSegmentBase(uint32_t(frame % kNdAfRingSegments))),
      ring_pixel ? uint32_t(pixel.offset) : 0u, uint32_t(shared.offset)};
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, nd_pipeline_layout_,
                              kDescriptorSetCount, 1, &set, uint32_t(offsets.size()),
                              offsets.data());
  ubo_bound_layout_ = VK_NULL_HANDLE;  // the stock set 2 is bound next, as for any new layout
  if (nd_af_selftest_binds_++ % 600 == 0)
    NdLog(fmt::format("af-window selftest binds={} frame={} slot={} window=+{} ps=+{} shared=+{}",
                      nd_af_selftest_binds_, frame, slot, offsets[0], offsets[1], offsets[2]));
}
