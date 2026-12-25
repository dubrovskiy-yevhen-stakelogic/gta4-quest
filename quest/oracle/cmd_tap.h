// P0, oracle O5: the canonical vkCmd tap.
//
// The tap is the OUTERMOST wrapper of the SDK device function table (dfn). It
// is installed in VulkanDevice::CreateIfSupported right after
// quest_stereo::InstallDeviceHooks: QSTEREO_WRAP saved the previous slot and
// wrote its wrapper into it, the tap now saves the stereo wrapper and writes
// its own. A renderer call dfn.vkCmdX(...) therefore reaches the tap first, on
// the recorder thread, before the stereo transformations and the FCmd
// (GtaVkPlay) encoding:
//
//   renderer -> tap (this file) -> quest_stereo W* -> command counters -> driver
//
// Every call on a tapped command buffer is canonicalized:
// - image / view    -> renderer identity (NameImage or the image resolver:
//                      surface identity, (texture, generation)) or else the
//                      per-object creation serial, plus the create-info shape;
// - pipeline        -> hash of the creation key (shader SPIR-V hashes, all
//                      fixed state, layout key, rendering formats);
// - descriptor set  -> canonical content of its writes (view/sampler/buffer
//                      identities), never the VkDescriptorSet handle;
//                      bindless indices addressed through a constant bank are
//                      unfolded to view+sampler identity when the renderer
//                      registers the index fields (RegisterBankIndexFields);
// - buffer + offset -> content hash of the mapped bytes that the draw/copy
//                      reads, when the buffer is host-mapped and the range is
//                      under the caps; else (buffer identity, offset);
// - push constants  -> bytes (a 256-byte shadow per bind point, canonicalized
//                      word by word, so the state never depends on the push
//                      history); 8-byte words that are buffer device addresses
//                      become a content hash of the addressed bank (exact size
//                      from NoteBank or the registered bank size; otherwise the
//                      bank counts as a fallback, see below).
// - draws           -> counts, plus firstVertex / vertexOffset / firstInstance
//                      (always in L1; in L2 unless absorbed by a vertex /
//                      instance input range whose content or offset is hashed
//                      and the shaders do not read VertexIndex / InstanceIndex).
//
// Fallbacks: a content hash that was expected (host-mapped range, constant
// bank, upload source) but replaced by (identity, offset) -- range cap, hash
// budget, unknown bank size, bank not mapped, upload bytes not hashed -- is a
// "fallback". While a recording or slice has fallbacks its L1/L2 equality is
// NOT a proof of identical content (fb= in the log, TapDigest::degraded).
//
// Digests (per recording = per command buffer Begin..End, which is one title
// frame for the native recorder's frame command buffer):
// - L1  strict canonical stream: every call, in order, with canonical args;
// - L2  semantic: one packet per draw (the effective state at the draw) plus
//       the ordered scopes, out-of-scope transfers/clears and dispatches;
//       redundant binds and barriers do not change it;
// - L2s structural: L2 without content hashes/identities (scopes, pipelines,
//       layouts, dynamic state, draw counts): stable even without NoteBank;
// - R   raw: the raw argument words (handles as values) -- strict, same run.
//
// cvar gta4_quest_cmd_tap (default 0) or setprop debug.gta4.cmd_tap N:
//   0  the tap is not installed at all (zero cost; read at device creation);
//   1  per-frame digest line on logcat GTA4Lean + a counter line every ~5 s;
//   2  as 1, and the first debug.gta4.cmd_tap_dump (4) frames after the mode
//      becomes 2 are dumped to <files>/tap_<cb>_<n>.bin
//      (quest/tools/m25/tap_diff.py prints / diffs them).
// When installed (mode >= 1 at device creation) the mode can be changed at
// runtime (setprop debug.gta4.cmd_tap 0|1|2); it is latched at Present
// (CmdTapPresentLatch(), called by ui::Presenter::RefreshGuestOutput on the
// guest Present path). Before the first Present it is latched at each
// vkBeginCommandBuffer. A recording is never half tapped.
//
// The old-vs-old stability check and the mode 1 dual-run (detached stream)
// comparisons of the later phases.
#pragma once

#include <atomic>
#include <cstdint>

#include "tap_kinds.h"  // Per-kind L1 sub-digests of a slice

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#ifndef VK_ENABLE_BETA_EXTENSIONS
#define VK_ENABLE_BETA_EXTENSIONS
#endif
#if defined(__ANDROID__) && !defined(VK_USE_PLATFORM_ANDROID_KHR)
#define VK_USE_PLATFORM_ANDROID_KHR
#endif
#include <vulkan/vulkan.h>

// Called from the renderer plugin (rexgpu-gta4-native, hidden visibility
// preset) while defined in rexui/rexruntime: keep the entry points exported.
#if defined(__GNUC__) || defined(__clang__)
#define QUEST_ORACLE_API __attribute__((visibility("default")))
#else
#define QUEST_ORACLE_API
#endif

namespace quest_oracle {

// ---- installation (SDK VulkanDevice) ---------------------------------------
// Pointers to the dfn slots the tap wraps (filled by TapSlotsFrom).
struct TapSlots {
  VkDevice device = VK_NULL_HANDLE;
  VkPhysicalDeviceMemoryProperties memory{};
  // Command buffer lifetime.
  PFN_vkBeginCommandBuffer* BeginCommandBuffer = nullptr;
  PFN_vkEndCommandBuffer* EndCommandBuffer = nullptr;
  PFN_vkAllocateCommandBuffers* AllocateCommandBuffers = nullptr;
  PFN_vkResetCommandPool* ResetCommandPool = nullptr;
  PFN_vkDestroyCommandPool* DestroyCommandPool = nullptr;
  // Commands.
  PFN_vkCmdBeginRendering* CmdBeginRendering = nullptr;
  PFN_vkCmdEndRendering* CmdEndRendering = nullptr;
  PFN_vkCmdBeginRenderPass* CmdBeginRenderPass = nullptr;
  PFN_vkCmdEndRenderPass* CmdEndRenderPass = nullptr;
  PFN_vkCmdBindPipeline* CmdBindPipeline = nullptr;
  PFN_vkCmdBindDescriptorSets* CmdBindDescriptorSets = nullptr;
  PFN_vkCmdBindVertexBuffers* CmdBindVertexBuffers = nullptr;
  PFN_vkCmdBindIndexBuffer* CmdBindIndexBuffer = nullptr;
  PFN_vkCmdPushConstants* CmdPushConstants = nullptr;
  PFN_vkCmdSetViewport* CmdSetViewport = nullptr;
  PFN_vkCmdSetScissor* CmdSetScissor = nullptr;
  PFN_vkCmdSetStencilCompareMask* CmdSetStencilCompareMask = nullptr;
  PFN_vkCmdSetStencilWriteMask* CmdSetStencilWriteMask = nullptr;
  PFN_vkCmdSetStencilReference* CmdSetStencilReference = nullptr;
  PFN_vkCmdSetDepthBias* CmdSetDepthBias = nullptr;
  PFN_vkCmdSetBlendConstants* CmdSetBlendConstants = nullptr;
  PFN_vkCmdDraw* CmdDraw = nullptr;
  PFN_vkCmdDrawIndexed* CmdDrawIndexed = nullptr;
  PFN_vkCmdClearAttachments* CmdClearAttachments = nullptr;
  PFN_vkCmdPipelineBarrier* CmdPipelineBarrier = nullptr;
  PFN_vkCmdCopyImage* CmdCopyImage = nullptr;
  PFN_vkCmdBlitImage* CmdBlitImage = nullptr;
  PFN_vkCmdResolveImage* CmdResolveImage = nullptr;
  PFN_vkCmdClearColorImage* CmdClearColorImage = nullptr;
  PFN_vkCmdClearDepthStencilImage* CmdClearDepthStencilImage = nullptr;
  PFN_vkCmdCopyBufferToImage* CmdCopyBufferToImage = nullptr;
  PFN_vkCmdCopyImageToBuffer* CmdCopyImageToBuffer = nullptr;
  PFN_vkCmdCopyBuffer* CmdCopyBuffer = nullptr;
  PFN_vkCmdFillBuffer* CmdFillBuffer = nullptr;
  PFN_vkCmdDispatch* CmdDispatch = nullptr;
  PFN_vkCmdBeginQuery* CmdBeginQuery = nullptr;
  PFN_vkCmdEndQuery* CmdEndQuery = nullptr;
  PFN_vkCmdResetQueryPool* CmdResetQueryPool = nullptr;
  PFN_vkCmdWriteTimestamp* CmdWriteTimestamp = nullptr;
  PFN_vkCmdCopyQueryPoolResults* CmdCopyQueryPoolResults = nullptr;
  PFN_vkCmdWriteBufferMarkerAMD* CmdWriteBufferMarkerAMD = nullptr;  // may hold null
  // Object tracking (canonical identities).
  PFN_vkCreateImage* CreateImage = nullptr;
  PFN_vkDestroyImage* DestroyImage = nullptr;
  PFN_vkCreateImageView* CreateImageView = nullptr;
  PFN_vkDestroyImageView* DestroyImageView = nullptr;
  PFN_vkCreateSampler* CreateSampler = nullptr;
  PFN_vkDestroySampler* DestroySampler = nullptr;
  PFN_vkCreateBuffer* CreateBuffer = nullptr;
  PFN_vkDestroyBuffer* DestroyBuffer = nullptr;
  PFN_vkCreateBufferView* CreateBufferView = nullptr;
  PFN_vkDestroyBufferView* DestroyBufferView = nullptr;
  PFN_vkAllocateMemory* AllocateMemory = nullptr;
  PFN_vkFreeMemory* FreeMemory = nullptr;
  PFN_vkMapMemory* MapMemory = nullptr;
  PFN_vkUnmapMemory* UnmapMemory = nullptr;
  PFN_vkBindBufferMemory* BindBufferMemory = nullptr;
  PFN_vkBindBufferMemory2* BindBufferMemory2 = nullptr;  // may hold null
  PFN_vkGetBufferDeviceAddress* GetBufferDeviceAddress = nullptr;  // may hold null
  PFN_vkCreateShaderModule* CreateShaderModule = nullptr;
  PFN_vkDestroyShaderModule* DestroyShaderModule = nullptr;
  PFN_vkCreateGraphicsPipelines* CreateGraphicsPipelines = nullptr;
  PFN_vkCreateComputePipelines* CreateComputePipelines = nullptr;
  PFN_vkDestroyPipeline* DestroyPipeline = nullptr;
  PFN_vkCreatePipelineLayout* CreatePipelineLayout = nullptr;
  PFN_vkDestroyPipelineLayout* DestroyPipelineLayout = nullptr;
  PFN_vkCreateDescriptorSetLayout* CreateDescriptorSetLayout = nullptr;
  PFN_vkDestroyDescriptorSetLayout* DestroyDescriptorSetLayout = nullptr;
  PFN_vkAllocateDescriptorSets* AllocateDescriptorSets = nullptr;
  PFN_vkResetDescriptorPool* ResetDescriptorPool = nullptr;
  PFN_vkDestroyDescriptorPool* DestroyDescriptorPool = nullptr;
  PFN_vkUpdateDescriptorSets* UpdateDescriptorSets = nullptr;
};

// The SDK device function table (rex::ui::vulkan::VulkanDevice::Functions)
// -> slots. A template so this header needs no SDK include.
template <typename Dfn>
TapSlots TapSlotsFrom(Dfn& d, VkDevice device, const VkPhysicalDeviceMemoryProperties& memory) {
  TapSlots s;
  s.device = device;
  s.memory = memory;
  s.BeginCommandBuffer = &d.vkBeginCommandBuffer;
  s.EndCommandBuffer = &d.vkEndCommandBuffer;
  s.AllocateCommandBuffers = &d.vkAllocateCommandBuffers;
  s.ResetCommandPool = &d.vkResetCommandPool;
  s.DestroyCommandPool = &d.vkDestroyCommandPool;
  s.CmdBeginRendering = &d.vkCmdBeginRendering;
  s.CmdEndRendering = &d.vkCmdEndRendering;
  s.CmdBeginRenderPass = &d.vkCmdBeginRenderPass;
  s.CmdEndRenderPass = &d.vkCmdEndRenderPass;
  s.CmdBindPipeline = &d.vkCmdBindPipeline;
  s.CmdBindDescriptorSets = &d.vkCmdBindDescriptorSets;
  s.CmdBindVertexBuffers = &d.vkCmdBindVertexBuffers;
  s.CmdBindIndexBuffer = &d.vkCmdBindIndexBuffer;
  s.CmdPushConstants = &d.vkCmdPushConstants;
  s.CmdSetViewport = &d.vkCmdSetViewport;
  s.CmdSetScissor = &d.vkCmdSetScissor;
  s.CmdSetStencilCompareMask = &d.vkCmdSetStencilCompareMask;
  s.CmdSetStencilWriteMask = &d.vkCmdSetStencilWriteMask;
  s.CmdSetStencilReference = &d.vkCmdSetStencilReference;
  s.CmdSetDepthBias = &d.vkCmdSetDepthBias;
  s.CmdSetBlendConstants = &d.vkCmdSetBlendConstants;
  s.CmdDraw = &d.vkCmdDraw;
  s.CmdDrawIndexed = &d.vkCmdDrawIndexed;
  s.CmdClearAttachments = &d.vkCmdClearAttachments;
  s.CmdPipelineBarrier = &d.vkCmdPipelineBarrier;
  s.CmdCopyImage = &d.vkCmdCopyImage;
  s.CmdBlitImage = &d.vkCmdBlitImage;
  s.CmdResolveImage = &d.vkCmdResolveImage;
  s.CmdClearColorImage = &d.vkCmdClearColorImage;
  s.CmdClearDepthStencilImage = &d.vkCmdClearDepthStencilImage;
  s.CmdCopyBufferToImage = &d.vkCmdCopyBufferToImage;
  s.CmdCopyImageToBuffer = &d.vkCmdCopyImageToBuffer;
  s.CmdCopyBuffer = &d.vkCmdCopyBuffer;
  s.CmdFillBuffer = &d.vkCmdFillBuffer;
  s.CmdDispatch = &d.vkCmdDispatch;
  s.CmdBeginQuery = &d.vkCmdBeginQuery;
  s.CmdEndQuery = &d.vkCmdEndQuery;
  s.CmdResetQueryPool = &d.vkCmdResetQueryPool;
  s.CmdWriteTimestamp = &d.vkCmdWriteTimestamp;
  s.CmdCopyQueryPoolResults = &d.vkCmdCopyQueryPoolResults;
  s.CmdWriteBufferMarkerAMD = &d.vkCmdWriteBufferMarkerAMD;
  s.CreateImage = &d.vkCreateImage;
  s.DestroyImage = &d.vkDestroyImage;
  s.CreateImageView = &d.vkCreateImageView;
  s.DestroyImageView = &d.vkDestroyImageView;
  s.CreateSampler = &d.vkCreateSampler;
  s.DestroySampler = &d.vkDestroySampler;
  s.CreateBuffer = &d.vkCreateBuffer;
  s.DestroyBuffer = &d.vkDestroyBuffer;
  s.CreateBufferView = &d.vkCreateBufferView;
  s.DestroyBufferView = &d.vkDestroyBufferView;
  s.AllocateMemory = &d.vkAllocateMemory;
  s.FreeMemory = &d.vkFreeMemory;
  s.MapMemory = &d.vkMapMemory;
  s.UnmapMemory = &d.vkUnmapMemory;
  s.BindBufferMemory = &d.vkBindBufferMemory;
  s.BindBufferMemory2 = &d.vkBindBufferMemory2;
  s.GetBufferDeviceAddress = &d.vkGetBufferDeviceAddress;
  s.CreateShaderModule = &d.vkCreateShaderModule;
  s.DestroyShaderModule = &d.vkDestroyShaderModule;
  s.CreateGraphicsPipelines = &d.vkCreateGraphicsPipelines;
  s.CreateComputePipelines = &d.vkCreateComputePipelines;
  s.DestroyPipeline = &d.vkDestroyPipeline;
  s.CreatePipelineLayout = &d.vkCreatePipelineLayout;
  s.DestroyPipelineLayout = &d.vkDestroyPipelineLayout;
  s.CreateDescriptorSetLayout = &d.vkCreateDescriptorSetLayout;
  s.DestroyDescriptorSetLayout = &d.vkDestroyDescriptorSetLayout;
  s.AllocateDescriptorSets = &d.vkAllocateDescriptorSets;
  s.ResetDescriptorPool = &d.vkResetDescriptorPool;
  s.DestroyDescriptorPool = &d.vkDestroyDescriptorPool;
  s.UpdateDescriptorSets = &d.vkUpdateDescriptorSets;
  return s;
}

// Reads cvar gta4_quest_cmd_tap / setprop debug.gta4.cmd_tap; when either is
// >= 1 wraps the slots in place (after quest_stereo::InstallDeviceHooks), else
// does nothing. Returns true when installed.
QUEST_ORACLE_API bool InstallCmdTap(const TapSlots& slots);

// ---- cheap gate for the renderer --------------------------------------------
// > 0 while the tap digests (latched mode >= 1) or a detached stream exists.
// Renderer-side notes below are only worth making while this is true.
QUEST_ORACLE_API extern std::atomic<int> g_cmd_tap_live;
inline bool CmdTapLive() { return g_cmd_tap_live.load(std::memory_order_relaxed) > 0; }

// ---- renderer registration API (all optional; thread-safe) -----------------
// Canonical identity of an image / buffer (e.g. surface identity, or (guest
// texture handle, generation)). Overrides the creation serial in every token
// from now on (descriptor writes made earlier keep the token they had).
QUEST_ORACLE_API void NameImage(VkImage image, uint64_t a, uint64_t b);
QUEST_ORACLE_API void NameBuffer(VkBuffer buffer, uint64_t a, uint64_t b);
// Pull-style alternative: called (under the tap's object lock, shared, on the
// thread that records) for objects without a NameImage/NameBuffer identity.
// It must not call back into the tap and MUST NOT TAKE ANY LOCK (read an
// atomic or immutable table only): a renderer lock taken here can deadlock
// against a thread that holds it and calls NameImage / vkCreate* /
// vkUpdateDescriptorSets (the tap's exclusive lock). Return false to keep the
// creation serial.
using IdentityResolver = bool (*)(void* user, uint64_t handle, uint64_t out[2]);
QUEST_ORACLE_API void SetImageResolver(IdentityResolver fn, void* user);
QUEST_ORACLE_API void SetBufferResolver(IdentityResolver fn, void* user);
// Exact size of a constant bank at a buffer device address (the bytes the
// shader can read). Push words equal to `address` hash exactly `size` bytes.
// Call when the bank is written (worker / recorder), before the push. A note
// expires after 2 Presents (ring addresses are reused).
QUEST_ORACLE_API void NoteBank(VkDeviceAddress address, uint32_t size);
// Bindless indices inside a bank: for pushes on `layout`, the 8-byte push word
// at `push_offset` addresses a bank whose u32 fields at
// bank_offset + i * stride (i < count) are array elements of (set, binding)
// in the descriptor set bound at draw time. The tap hashes the bank with the
// fields zeroed and mixes the descriptor identities they select instead; the
// draw packet then carries, for `set`, only the bindings no field covers.
// When a draw's push did not unfold (bank not hashed), the whole-content hash
// of the set is used. `bank_size` is the full bank size (e.g.
// sizeof(NativeSharedConstants)) used when there is no NoteBank for the
// address; 0 = unknown (the bank is then hashed up to the last field and
// counted as a fallback).
struct TapIndexField {
  uint32_t bank_offset = 0;
  uint32_t count = 1;
  uint32_t stride = 4;
  uint32_t set = 0;
  uint32_t binding = 0;
};
QUEST_ORACLE_API void RegisterBankIndexFields(VkPipelineLayout layout, uint32_t push_offset,
                                              uint32_t bank_size, const TapIndexField* fields,
                                              uint32_t field_count);
// A renderer tag (draw_id, command index) stored with the next draw packet of
// `command_buffer` in dumps and slices (not hashed).
QUEST_ORACLE_API void NoteDrawTag(VkCommandBuffer command_buffer, uint64_t tag);
// Present: latch the mode here (from the first call on, BeginCommandBuffer
// stops latching).
QUEST_ORACLE_API void CmdTapPresentLatch();

// ---- slices and detached streams (mode 1 dual-run comparisons) -------------
struct TapDigest {
  uint64_t l1 = 0, l2 = 0, l2s = 0, raw = 0;
  uint32_t events = 0, draws = 0, scopes = 0, transfers = 0;
  // True only for a slice really digested (SliceEnd on a tapped stream with a
  // slice open). CountSliceCompare skips invalid digests (cmpSkipped).
  bool valid = false;
  // Fallbacks in the slice (content expected, identity used: range cap,
  // budget, unsized or unmapped bank, upload bytes). > 0: L1/L2 are not
  // comparable (cmpDegraded), only L2s is. unsized / budget: the parts of it
  // from banks without a known size / from the exhausted hash budget.
  uint32_t degraded = 0, unsized = 0, budget = 0;
  // tap_kinds.h, tap_compare.h: the slice's L1 split by call kind -- one sub-digest and one
  // event count per TapKind (slices only; zero for whole recordings).
  uint64_t l1k[kTapKindCount] = {};
  uint32_t evk[kTapKindCount] = {};
  bool operator==(const TapDigest& o) const {
    return l1 == o.l1 && l2 == o.l2 && l2s == o.l2s && events == o.events && draws == o.draws &&
           scopes == o.scopes && transfers == o.transfers;
  }
};
// A fake command buffer: every dfn.vkCmd* call made with it is canonicalized
// by the tap and NEVER forwarded (no stereo, no driver). VK_NULL_HANDLE when
// the tap is not installed (then do not call dfn with it). Detached streams
// are always digested, whatever the mode. The dry sink must not pass it to
// quest_stereo:: functions (NoteSampledViews etc.).
QUEST_ORACLE_API VkCommandBuffer CreateDetachedStream();
QUEST_ORACLE_API void DestroyDetachedStream(VkCommandBuffer detached);
// Starts a slice on a real (tapped) or detached command buffer. With
// `inherit_from`, the bound state (scope, pipeline, sets, buffers, push words,
// dynamic state) is first copied from that stream, so a dry slice starts from
// the real stream's state at the same point.
QUEST_ORACLE_API void SliceBegin(VkCommandBuffer command_buffer, VkCommandBuffer inherit_from = VK_NULL_HANDLE);
// Ends the slice; its digests. valid == false (and zero hashes) when the
// stream is not tapped or no slice is open -- e.g. the mode was latched to 0:
// a dual-run must check CmdTapLive() and only compare valid digests.
QUEST_ORACLE_API TapDigest SliceEnd(VkCommandBuffer command_buffer);
// Counts a slice comparison into the 5 s line: invalid pair -> cmpSkipped;
// degraded pair -> cmpDegraded (only L2s compared, cmpL2s); else cmp and the
// L1 / L2 / L2s differences (cmpL1 / cmpL2 / cmpL2s). The decision is
// quest_oracle::TapCompare (tap_compare.h, host-tested).
QUEST_ORACLE_API void CountSliceCompare(const TapDigest& old_path, const TapDigest& new_path);

}  // namespace quest_oracle
