// P0, oracle O5: the canonical vkCmd tap. See cmd_tap.h.
#include "cmd_tap.h"
#include "tap_compare.h"  // TapCompare (CountSliceCompare), per-kind slices

#include <rex/cvar.h>

REXCVAR_DEFINE_INT32(gta4_quest_cmd_tap, 0, "GTA IV/Quest/Lean",
                     "Oracle O5: canonical vkCmd tap (outermost dfn wrapper, before stereo). "
                     "0 = not installed (read at device creation); 1 = per-frame L1/L2 digests on "
                     "logcat GTA4Lean; 2 = also dump the first frames to <files>/tap_<cb>_<n>.bin. "
                     "setprop debug.gta4.cmd_tap overrides.");

namespace quest_oracle {
std::atomic<int> g_cmd_tap_live{0};
}  // namespace quest_oracle

#if defined(__ANDROID__)

#include <android/log.h>
#include <sys/system_properties.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace quest_oracle {
namespace {

#define TLOG(...) __android_log_print(ANDROID_LOG_INFO, "GTA4Lean", __VA_ARGS__)

// ---- hashing ---------------------------------------------------------------
constexpr uint64_t K0 = 0xa0761d6478bd642full, K1 = 0xe7037ed1a0b428dbull,
                   K2 = 0x8ebc6af09c88c6e3ull, K3 = 0x589965cc75374cc3ull;
inline uint64_t Mum(uint64_t a, uint64_t b) {
  const __uint128_t r = __uint128_t(a) * b;
  return uint64_t(r) ^ uint64_t(r >> 64);
}
inline uint64_t Mix(uint64_t h, uint64_t v) { return Mum(h ^ K0, v ^ K1); }
inline uint64_t Load64(const uint8_t* p) {
  uint64_t v;
  std::memcpy(&v, p, 8);
  return v;
}
uint64_t HashBytes(const void* data, size_t n, uint64_t seed) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  uint64_t h = seed ^ Mum(uint64_t(n) ^ K0, K1);
  while (n >= 32) {
    h = Mum(Load64(p) ^ K0, Load64(p + 8) ^ h) + Mum(Load64(p + 16) ^ K2, Load64(p + 24) ^ K3);
    p += 32;
    n -= 32;
  }
  while (n >= 8) {
    h = Mum(Load64(p) ^ K0, h ^ K1);
    p += 8;
    n -= 8;
  }
  if (n) {
    uint64_t t = 0;
    std::memcpy(&t, p, n);
    h = Mum(t ^ K2, h ^ K3);
  }
  return Mum(h ^ K2, K3);
}
inline uint64_t HashWords(uint32_t op, const std::vector<uint64_t>& w) {
  return HashBytes(w.data(), w.size() * 8, Mum(op ^ K2, K3));
}
inline uint32_t F2U(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}
template <typename T>
inline uint64_t W(T v) {
  if constexpr (std::is_pointer_v<T>) {
    return uint64_t(reinterpret_cast<uintptr_t>(v));
  } else if constexpr (std::is_same_v<T, float>) {
    return F2U(v);
  } else {
    return uint64_t(v);
  }
}
uint64_t PNextTypes(const void* next) {
  uint64_t h = 0;
  for (auto* b = static_cast<const VkBaseInStructure*>(next); b; b = b->pNext) h = Mix(h, b->sType);
  return h;
}
template <typename T>
const T* FindNext(const void* next, VkStructureType type) {
  for (auto* b = static_cast<const VkBaseInStructure*>(next); b; b = b->pNext) {
    if (b->sType == type) return reinterpret_cast<const T*>(b);
  }
  return nullptr;
}

// Token domains.
constexpr uint64_t kTokSerial = 0x5e71a1, kTokNamed = 0x4a3ed, kTokUnknown = 0xdead0bec7,
                   kTokContent = 0xc0e7e47, kTokIdent = 0x1de47, kTokBank = 0xba4c,
                   kTokIndexed = 0x1d8e7ed, kTokMissing = 0x3155;

// Event ops (stable: the dump decoder quest/tools/m25/tap_diff.py knows them).
enum Op : uint32_t {
  kBeginRendering = 1, kEndRendering, kBeginRenderPass, kEndRenderPass, kBindPipeline,
  kBindDescriptorSets, kBindVertexBuffers, kBindIndexBuffer, kPushConstants, kSetViewport,
  kSetScissor, kStencilCompare, kStencilWrite, kStencilRef, kDepthBias, kBlend, kDraw,
  kDrawIndexed, kClearAttachments, kBarrier, kCopyImage, kBlitImage, kResolveImage,
  kClearColorImage, kClearDepthStencilImage, kCopyBufferToImage, kCopyImageToBuffer, kCopyBuffer,
  kFillBuffer, kDispatch,
  kPacket = 0x100,   // | op: an L2 packet (draw, scope, transfer, clear, dispatch)
  kTagRecord = 0x200,
  kEndRecord = 0xFFFF,
};
// tap_kinds.h mirrors these codes (per-kind L1 sub-digests of a slice).
static_assert(uint32_t(kBeginRendering) == kTapOpBeginRendering && uint32_t(kBindIndexBuffer) == kTapOpBindIndexBuffer &&
              uint32_t(kSetViewport) == kTapOpSetViewport && uint32_t(kBlend) == kTapOpBlend &&
              uint32_t(kDrawIndexed) == kTapOpDrawIndexed && uint32_t(kBarrier) == kTapOpBarrier &&
              uint32_t(kFillBuffer) == kTapOpFillBuffer && uint32_t(kDispatch) == kTapOpDispatch,
              "quest/oracle/tap_kinds.h TapOpCode out of step with Op");
// Pipeline dynamic state bits.
enum : uint32_t {
  kDynViewport = 1, kDynScissor = 2, kDynBias = 4, kDynBlend = 8, kDynStencilCompare = 16,
  kDynStencilWrite = 32, kDynStencilRef = 64,
};

// ---- the next layer (quest_stereo W* or the driver) ------------------------
struct Real {
  PFN_vkBeginCommandBuffer BeginCommandBuffer;
  PFN_vkEndCommandBuffer EndCommandBuffer;
  PFN_vkAllocateCommandBuffers AllocateCommandBuffers;
  PFN_vkResetCommandPool ResetCommandPool;
  PFN_vkDestroyCommandPool DestroyCommandPool;
  PFN_vkCmdBeginRendering CmdBeginRendering;
  PFN_vkCmdEndRendering CmdEndRendering;
  PFN_vkCmdBeginRenderPass CmdBeginRenderPass;
  PFN_vkCmdEndRenderPass CmdEndRenderPass;
  PFN_vkCmdBindPipeline CmdBindPipeline;
  PFN_vkCmdBindDescriptorSets CmdBindDescriptorSets;
  PFN_vkCmdBindVertexBuffers CmdBindVertexBuffers;
  PFN_vkCmdBindIndexBuffer CmdBindIndexBuffer;
  PFN_vkCmdPushConstants CmdPushConstants;
  PFN_vkCmdSetViewport CmdSetViewport;
  PFN_vkCmdSetScissor CmdSetScissor;
  PFN_vkCmdSetStencilCompareMask CmdSetStencilCompareMask;
  PFN_vkCmdSetStencilWriteMask CmdSetStencilWriteMask;
  PFN_vkCmdSetStencilReference CmdSetStencilReference;
  PFN_vkCmdSetDepthBias CmdSetDepthBias;
  PFN_vkCmdSetBlendConstants CmdSetBlendConstants;
  PFN_vkCmdDraw CmdDraw;
  PFN_vkCmdDrawIndexed CmdDrawIndexed;
  PFN_vkCmdClearAttachments CmdClearAttachments;
  PFN_vkCmdPipelineBarrier CmdPipelineBarrier;
  PFN_vkCmdCopyImage CmdCopyImage;
  PFN_vkCmdBlitImage CmdBlitImage;
  PFN_vkCmdResolveImage CmdResolveImage;
  PFN_vkCmdClearColorImage CmdClearColorImage;
  PFN_vkCmdClearDepthStencilImage CmdClearDepthStencilImage;
  PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage;
  PFN_vkCmdCopyImageToBuffer CmdCopyImageToBuffer;
  PFN_vkCmdCopyBuffer CmdCopyBuffer;
  PFN_vkCmdFillBuffer CmdFillBuffer;
  PFN_vkCmdDispatch CmdDispatch;
  PFN_vkCmdBeginQuery CmdBeginQuery;
  PFN_vkCmdEndQuery CmdEndQuery;
  PFN_vkCmdResetQueryPool CmdResetQueryPool;
  PFN_vkCmdWriteTimestamp CmdWriteTimestamp;
  PFN_vkCmdCopyQueryPoolResults CmdCopyQueryPoolResults;
  PFN_vkCmdWriteBufferMarkerAMD CmdWriteBufferMarkerAMD;
  PFN_vkCreateImage CreateImage;
  PFN_vkDestroyImage DestroyImage;
  PFN_vkCreateImageView CreateImageView;
  PFN_vkDestroyImageView DestroyImageView;
  PFN_vkCreateSampler CreateSampler;
  PFN_vkDestroySampler DestroySampler;
  PFN_vkCreateBuffer CreateBuffer;
  PFN_vkDestroyBuffer DestroyBuffer;
  PFN_vkCreateBufferView CreateBufferView;
  PFN_vkDestroyBufferView DestroyBufferView;
  PFN_vkAllocateMemory AllocateMemory;
  PFN_vkFreeMemory FreeMemory;
  PFN_vkMapMemory MapMemory;
  PFN_vkUnmapMemory UnmapMemory;
  PFN_vkBindBufferMemory BindBufferMemory;
  PFN_vkBindBufferMemory2 BindBufferMemory2;
  PFN_vkGetBufferDeviceAddress GetBufferDeviceAddress;
  PFN_vkCreateShaderModule CreateShaderModule;
  PFN_vkDestroyShaderModule DestroyShaderModule;
  PFN_vkCreateGraphicsPipelines CreateGraphicsPipelines;
  PFN_vkCreateComputePipelines CreateComputePipelines;
  PFN_vkDestroyPipeline DestroyPipeline;
  PFN_vkCreatePipelineLayout CreatePipelineLayout;
  PFN_vkDestroyPipelineLayout DestroyPipelineLayout;
  PFN_vkCreateDescriptorSetLayout CreateDescriptorSetLayout;
  PFN_vkDestroyDescriptorSetLayout DestroyDescriptorSetLayout;
  PFN_vkAllocateDescriptorSets AllocateDescriptorSets;
  PFN_vkResetDescriptorPool ResetDescriptorPool;
  PFN_vkDestroyDescriptorPool DestroyDescriptorPool;
  PFN_vkUpdateDescriptorSets UpdateDescriptorSets;
};
Real R{};
bool g_installed = false;

// ---- settings (props; read at latch, every 16th poll) -----------------------
int PropInt(const char* name, int fallback) {
  char text[PROP_VALUE_MAX] = {};
  if (__system_property_get(name, text) <= 0) return fallback;
  char* end = nullptr;
  const long v = std::strtol(text, &end, 10);
  return end == text ? fallback : int(v);
}
int ReadModeSetting() {
  int v = PropInt("debug.gta4.cmd_tap", INT_MIN);
  if (v == INT_MIN) v = REXCVAR_GET(gta4_quest_cmd_tap);
  return std::clamp(v, 0, 2);
}
std::atomic<int> g_setting{0}, g_mode{0};
std::atomic<int> g_every{8}, g_dump_frames{4}, g_dump_left{0};
std::atomic<uint64_t> g_hash_budget{64ull << 20}, g_range_cap{256u << 10};
std::atomic<uint32_t> g_bank_window{0};
std::atomic<uint32_t> g_polls{0};
std::atomic<bool> g_present_latch{false};
// Presents seen by CmdTapPresentLatch (NoteBank entries expire after 2).
std::atomic<uint32_t> g_present_gen{0};
std::atomic<int> g_detached{0};
// Real streams inside a tapped recording: digesting continues to their
// vkEndCommandBuffer even when the mode is latched to 0 meanwhile.
std::atomic<int> g_active{0};

void ReadSettings() {
  g_setting.store(ReadModeSetting(), std::memory_order_relaxed);
  g_every.store(std::max(1, PropInt("debug.gta4.cmd_tap_every", 8)), std::memory_order_relaxed);
  g_dump_frames.store(std::max(0, PropInt("debug.gta4.cmd_tap_dump", 4)), std::memory_order_relaxed);
  g_hash_budget.store(uint64_t(std::max(0, PropInt("debug.gta4.cmd_tap_hash_mb", 64))) << 20,
                      std::memory_order_relaxed);
  g_range_cap.store(uint64_t(std::max(0, PropInt("debug.gta4.cmd_tap_range_kb", 256))) << 10,
                    std::memory_order_relaxed);
  g_bank_window.store(uint32_t(std::max(0, PropInt("debug.gta4.cmd_tap_bank", 0))),
                      std::memory_order_relaxed);
}
void UpdateLive() {
  g_cmd_tap_live.store((g_mode.load(std::memory_order_relaxed) > 0 ? 1 : 0) +
                           g_detached.load(std::memory_order_relaxed),
                       std::memory_order_relaxed);
}
void Latch() {
  if ((g_polls.fetch_add(1, std::memory_order_relaxed) & 15) == 0) ReadSettings();
  const int m = g_setting.load(std::memory_order_relaxed);
  const int old = g_mode.exchange(m, std::memory_order_relaxed);
  if (m == old) return;
  if (m == 2) g_dump_left.store(g_dump_frames.load(std::memory_order_relaxed));
  UpdateLive();
  TLOG("tap mode %d -> %d", old, m);
}

// ---- object registry ---------------------------------------------------------
constexpr uint32_t kMaxSets = 8, kMaxVertexBindings = 32, kPushWords = 32;
std::atomic<uint64_t> g_serial{1};
struct ImageInfo {
  uint64_t serial = 0, shape = 0;
  bool named = false;
  uint64_t name[2] = {};
};
struct ViewInfo {
  uint64_t serial = 0;
  VkImage image = VK_NULL_HANDLE;
  uint64_t desc = 0;
};
struct MemInfo {
  VkDeviceSize size = 0;
  uint8_t* map = nullptr;
  VkDeviceSize map_offset = 0, map_size = 0;
};
struct BufInfo {
  uint64_t serial = 0;
  VkDeviceSize size = 0;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize memory_offset = 0;
  VkDeviceAddress address = 0;
  bool named = false;
  uint64_t name[2] = {};
};
struct BufViewInfo {
  VkBuffer buffer = VK_NULL_HANDLE;
  uint64_t desc = 0;
};
struct SetLayoutBinding {
  VkDescriptorType type = VK_DESCRIPTOR_TYPE_SAMPLER;
  uint32_t count = 0;
};
struct SetLayoutInfo {
  uint64_t key = 0;
  std::map<uint32_t, SetLayoutBinding> bindings;
  uint32_t dynamic_count = 0;
};
struct IndexReg {
  uint32_t push_offset = 0;
  uint32_t bank_size = 0;  // 0: unknown (fields only -> unsized)
  std::vector<TapIndexField> fields;
};
struct LayoutInfo {
  uint64_t key = 0;
  std::vector<VkDescriptorSetLayout> set_layouts;
  std::vector<uint64_t> set_keys;
  std::vector<IndexReg> index_regs;
  uint32_t indexed_sets = 0;
  // Per indexed set: the bindings (< 64) some registered field addresses.
  // Bindings >= 64 are never treated as covered.
  uint64_t indexed_bindings[kMaxSets] = {};
};
// Shader stage flags read from the SPIR-V (OpDecorate BuiltIn).
enum : uint32_t { kUsesVertexIndex = 1, kUsesInstanceIndex = 2 };
struct ModuleInfo {
  uint64_t key = 0;
  uint32_t flags = 0;
};
struct VertexBinding {
  uint32_t binding = 0, stride = 0;
  bool instance = false;
};
struct PipelineInfo {
  uint64_t key = 0;
  bool compute = false, restart = false;
  uint32_t dynamic_mask = 0;
  uint32_t builtins = 0;  // kUsesVertexIndex | kUsesInstanceIndex over the stages
  VkPipelineLayout layout = VK_NULL_HANDLE;
  std::vector<VertexBinding> vertex_bindings;
};
struct DynBuf {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceSize offset = 0, range = 0;
};
struct SetInfo {
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSetLayout layout = VK_NULL_HANDLE;
  uint64_t layout_key = 0;
  uint64_t hash = 0;  // XOR over slots of Mix(slot key, token)
  std::unordered_map<uint32_t, uint64_t> binding_hash;  // the same XOR per binding
  std::unordered_map<uint64_t, uint64_t> slots;  // (binding << 32 | element) -> token
  std::map<uint64_t, DynBuf> dynamic;             // dynamic buffer descriptors in binding order
};

struct Registry {
  std::shared_mutex mutex;
  std::unordered_map<VkImage, ImageInfo> images;
  std::unordered_map<VkImageView, ViewInfo> views;
  std::unordered_map<VkSampler, uint64_t> samplers;
  std::unordered_map<VkDeviceMemory, MemInfo> memories;
  std::unordered_map<VkBuffer, BufInfo> buffers;
  std::unordered_map<VkBufferView, BufViewInfo> buffer_views;
  std::unordered_map<VkShaderModule, ModuleInfo> modules;
  std::unordered_map<VkDescriptorSetLayout, SetLayoutInfo> set_layouts;
  std::unordered_map<VkPipelineLayout, LayoutInfo> layouts;
  std::unordered_map<VkPipeline, PipelineInfo> pipelines;
  std::unordered_map<VkDescriptorSet, SetInfo> sets;
  std::unordered_map<VkDescriptorPool, std::unordered_set<VkDescriptorSet>> pool_sets;
  std::map<VkDeviceAddress, std::pair<VkDeviceAddress, VkBuffer>> bda;  // start -> (end, buffer)
  IdentityResolver image_resolver = nullptr, buffer_resolver = nullptr;
  void* image_resolver_user = nullptr;
  void* buffer_resolver_user = nullptr;
} g;
std::mutex g_bank_mutex;
struct BankNote {
  uint32_t size = 0;
  uint32_t gen = 0;  // g_present_gen when noted
};
std::unordered_map<VkDeviceAddress, BankNote> g_banks;
// The noted size of the bank at `address`, 0 when none or expired.
uint32_t NotedBankSize(VkDeviceAddress address) {
  std::lock_guard<std::mutex> lock(g_bank_mutex);
  auto it = g_banks.find(address);
  if (it == g_banks.end()) return 0;
  if (g_present_gen.load(std::memory_order_relaxed) - it->second.gen > 2) return 0;
  return it->second.size;
}

// Counters of unknown objects (registry lock held; relaxed atomics).
std::atomic<uint32_t> g_unknown{0};

// Tokens. The registry lock (shared or exclusive) is held by the caller.
uint64_t ImageTok(VkImage image) {
  auto it = g.images.find(image);
  if (it == g.images.end()) {
    g_unknown.fetch_add(1, std::memory_order_relaxed);
    return Mix(kTokUnknown, W(image));
  }
  const ImageInfo& i = it->second;
  if (i.named) return Mix(Mix(Mix(kTokNamed, i.name[0]), i.name[1]), i.shape);
  if (g.image_resolver) {
    uint64_t out[2] = {};
    if (g.image_resolver(g.image_resolver_user, W(image), out))
      return Mix(Mix(Mix(kTokNamed, out[0]), out[1]), i.shape);
  }
  return Mix(Mix(kTokSerial, i.serial), i.shape);
}
uint64_t ImageShape(VkImage image) {
  auto it = g.images.find(image);
  return it == g.images.end() ? kTokUnknown : it->second.shape;
}
uint64_t ViewTok(VkImageView view) {
  if (!view) return 0;
  auto it = g.views.find(view);
  if (it == g.views.end()) {
    g_unknown.fetch_add(1, std::memory_order_relaxed);
    return Mix(kTokUnknown, W(view));
  }
  return Mix(ImageTok(it->second.image), it->second.desc);
}
uint64_t ViewShape(VkImageView view) {
  if (!view) return 0;
  auto it = g.views.find(view);
  if (it == g.views.end()) return kTokUnknown;
  return Mix(ImageShape(it->second.image), it->second.desc);
}
uint64_t SamplerTok(VkSampler sampler) {
  if (!sampler) return 0;
  auto it = g.samplers.find(sampler);
  if (it == g.samplers.end()) {
    g_unknown.fetch_add(1, std::memory_order_relaxed);
    return Mix(kTokUnknown, W(sampler));
  }
  return it->second;
}
uint64_t BufferTok(VkBuffer buffer) {
  if (!buffer) return 0;
  auto it = g.buffers.find(buffer);
  if (it == g.buffers.end()) {
    g_unknown.fetch_add(1, std::memory_order_relaxed);
    return Mix(kTokUnknown, W(buffer));
  }
  const BufInfo& b = it->second;
  if (b.named) return Mix(Mix(kTokNamed, b.name[0]), b.name[1]);
  if (g.buffer_resolver) {
    uint64_t out[2] = {};
    if (g.buffer_resolver(g.buffer_resolver_user, W(buffer), out))
      return Mix(Mix(kTokNamed, out[0]), out[1]);
  }
  return Mix(kTokSerial, b.serial);
}
uint64_t BufferViewTok(VkBufferView view) {
  if (!view) return 0;
  auto it = g.buffer_views.find(view);
  if (it == g.buffer_views.end()) return Mix(kTokUnknown, W(view));
  return Mix(BufferTok(it->second.buffer), it->second.desc);
}
// Host pointer to [offset, offset + size) of a buffer, or null.
const uint8_t* Mapped(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size) {
  auto bit = g.buffers.find(buffer);
  if (bit == g.buffers.end() || !bit->second.memory) return nullptr;
  const BufInfo& b = bit->second;
  // Overflow-safe: garbage offsets (e.g. a negative vertexOffset + base) fail.
  if (offset > b.size || size > b.size - offset) return nullptr;
  auto mit = g.memories.find(b.memory);
  if (mit == g.memories.end() || !mit->second.map) return nullptr;
  const MemInfo& m = mit->second;
  const VkDeviceSize at = b.memory_offset + offset;
  if (at < b.memory_offset || at < m.map_offset) return nullptr;
  const VkDeviceSize rel = at - m.map_offset;
  if (rel > m.map_size || size > m.map_size - rel) return nullptr;
  return m.map + rel;
}
bool IsMapped(VkBuffer buffer) {
  auto bit = g.buffers.find(buffer);
  if (bit == g.buffers.end() || !bit->second.memory) return false;
  auto mit = g.memories.find(bit->second.memory);
  return mit != g.memories.end() && mit->second.map;
}

// ---- streams ---------------------------------------------------------------
struct Acc {
  uint64_t l1 = 0, l2 = 0, l2s = 0, raw = 0;
  uint32_t events = 0, draws = 0, scopes = 0, transfers = 0;
  // tap_kinds.h: the L1 split by call kind (filled for slices only).
  uint64_t l1k[kTapKindCount] = {};
  uint32_t evk[kTapKindCount] = {};
  TapDigest Digest() const {
    TapDigest d;
    for (uint32_t k = 0; k < kTapKindCount; ++k) {
      d.l1k[k] = l1k[k];
      d.evk[k] = evk[k];
    }
    d.l1 = l1;
    d.l2 = l2;
    d.l2s = l2s;
    d.raw = raw;
    d.events = events;
    d.draws = draws;
    d.scopes = scopes;
    d.transfers = transfers;
    return d;
  }
};
struct BoundState {
  VkPipeline pipeline[2] = {};
  VkDescriptorSet sets[2][kMaxSets] = {};
  VkPipelineLayout set_layout[2][kMaxSets] = {};
  std::vector<uint64_t> dyn_canon[2][kMaxSets];
  VkBuffer vb[kMaxVertexBindings] = {};
  VkDeviceSize vb_offset[kMaxVertexBindings] = {};
  VkBuffer ib = VK_NULL_HANDLE;
  VkDeviceSize ib_offset = 0;
  VkIndexType ib_type = VK_INDEX_TYPE_UINT16;
  VkPipelineLayout push_layout = VK_NULL_HANDLE;
  // Push constant shadow: the bytes as the GPU sees them (history-free). A
  // word's canonical form is cached in push_canon / push_idx and recomputed at
  // the next draw / dispatch when a push only partly covered it (push_stale).
  uint8_t push_bytes[kPushWords * 8] = {};
  uint64_t push_canon[kPushWords] = {};
  uint32_t push_valid = 0, push_stale = 0;
  std::vector<uint64_t> push_idx[kPushWords];  // (set << 56 | binding << 32 | element)
  uint32_t viewport[6] = {}, scissor[4] = {}, stencil[6] = {}, bias[3] = {}, blend[4] = {};
  bool in_scope = false;
  uint64_t scope_tok = 0, scope_stok = 0;
};
struct Stream {
  // Counters at SliceBegin.
  uint32_t slice_budget_hits = 0, slice_fallback = 0, slice_unsized = 0;
  VkCommandBuffer cb = VK_NULL_HANDLE;
  uint64_t serial = 0;
  bool detached = false, active = false, dumping = false, slice_on = false;
  Acc seg, slice;
  BoundState st;
  // Segment counters. ident: identity tokens for buffer ranges (legitimate for
  // device-local buffers); fallback: content expected but identity used
  // (range cap, budget, unsized/unmapped bank, upload bytes, mapped vertex
  // range unknown) -- L1/L2 equality is unreliable while > 0; unsized and
  // budget_hits are parts of it; set_full: indexed sets hashed whole because
  // the draw's push did not unfold their indices.
  uint32_t barriers = 0, diag = 0, content = 0, ident = 0, unsized = 0, budget_hits = 0,
           unfolded = 0, fallback = 0, set_full = 0;
  uint64_t hashed_bytes = 0, budget_left = 0;
  bool has_tag = false;
  uint64_t tag = 0;
  // Scratch.
  std::vector<uint64_t> ev, pk, pks, in;
  std::vector<uint8_t> bank;
  // Frame-to-frame stability (same command buffer).
  std::vector<uint64_t> draw_hashes, prev_draw_hashes;
  uint64_t prev_l1 = 0, prev_l2 = 0, prev_l2s = 0;
  uint32_t prev_fallback = 0;
  bool has_prev = false;
  uint64_t frames = 0;
  std::vector<uint64_t> dump;
};

std::mutex g_streams_mutex;
std::unordered_map<VkCommandBuffer, std::unique_ptr<Stream>> g_streams;
std::atomic<uint32_t> g_stream_gen{1};
std::atomic<uint64_t> g_stream_serial{1};
thread_local VkCommandBuffer t_cb = VK_NULL_HANDLE;
thread_local Stream* t_stream = nullptr;
thread_local uint32_t t_gen = 0;

Stream* Find(VkCommandBuffer cb) {
  const uint32_t gen = g_stream_gen.load(std::memory_order_acquire);
  if (cb == t_cb && gen == t_gen) return t_stream;
  std::lock_guard<std::mutex> lock(g_streams_mutex);
  auto it = g_streams.find(cb);
  t_cb = cb;
  t_gen = gen;
  t_stream = it == g_streams.end() ? nullptr : it->second.get();
  return t_stream;
}
Stream* FindOrCreate(VkCommandBuffer cb) {
  if (Stream* s = Find(cb)) return s;
  {
    std::lock_guard<std::mutex> lock(g_streams_mutex);
    auto& slot = g_streams[cb];
    if (!slot) {
      slot = std::make_unique<Stream>();
      slot->cb = cb;
      slot->serial = g_stream_serial.fetch_add(1, std::memory_order_relaxed);
    }
  }
  g_stream_gen.fetch_add(1, std::memory_order_acq_rel);
  return Find(cb);
}
// The stream to digest into, or null (forward only).
inline Stream* Tapped(VkCommandBuffer cb) {
  if (g_cmd_tap_live.load(std::memory_order_relaxed) <= 0 &&
      g_active.load(std::memory_order_relaxed) <= 0)
    return nullptr;
  Stream* s = Find(cb);
  return (s && (s->active || s->detached)) ? s : nullptr;
}
inline bool Forward(const Stream* s) { return !s || !s->detached; }
void SetActive(Stream& s, bool active) {
  if (s.detached || s.active == active) return;
  s.active = active;
  g_active.fetch_add(active ? 1 : -1, std::memory_order_relaxed);
}

void ResetSegment(Stream& s) {
  s.seg = Acc{};
  s.st = BoundState{};
  s.barriers = s.diag = s.content = s.ident = s.unsized = s.budget_hits = s.unfolded = 0;
  s.fallback = s.set_full = 0;
  s.hashed_bytes = 0;
  // Detached (dry) streams are never budget limited.
  s.budget_left = s.detached ? UINT64_MAX : g_hash_budget.load(std::memory_order_relaxed);
  s.has_tag = false;
  s.draw_hashes.clear();
  s.dump.clear();
}

// ---- digest plumbing -----------------------------------------------------------
template <typename... A>
void Raw(Stream& s, uint32_t op, A... a) {
  uint64_t h = op;
  ((h = Mix(h, W(a))), ...);
  s.seg.raw = Mix(s.seg.raw, h);
  if (s.slice_on) s.slice.raw = Mix(s.slice.raw, h);
}
void RawBytes(Stream& s, const void* p, size_t n) {
  const uint64_t h = HashBytes(p, n, 0x7a3);
  s.seg.raw = Mix(s.seg.raw, h);
  if (s.slice_on) s.slice.raw = Mix(s.slice.raw, h);
}
void DumpRecord(Stream& s, uint32_t op, const std::vector<uint64_t>& w) {
  s.dump.push_back(uint64_t(op) | (uint64_t(w.size()) << 32));
  s.dump.insert(s.dump.end(), w.begin(), w.end());
}
// L1: the event in s.ev.
void Commit(Stream& s, uint32_t op) {
  const uint64_t h = HashWords(op, s.ev);
  s.seg.l1 = Mix(s.seg.l1, h);
  ++s.seg.events;
  if (s.slice_on) {
    s.slice.l1 = Mix(s.slice.l1, h);
    ++s.slice.events;
    TapKindAdd(s.slice.l1k, s.slice.evk, op, h);
  }
  if (s.dumping) DumpRecord(s, op, s.ev);
}
// L2: the packet in s.pk (content) / s.pks (structural). Returns the content hash.
uint64_t CommitPacket(Stream& s, uint32_t op) {
  const uint64_t h = HashWords(op, s.pk), hs = HashWords(op, s.pks);
  s.seg.l2 = Mix(s.seg.l2, h);
  s.seg.l2s = Mix(s.seg.l2s, hs);
  if (s.slice_on) {
    s.slice.l2 = Mix(s.slice.l2, h);
    s.slice.l2s = Mix(s.slice.l2s, hs);
  }
  if (s.dumping) {
    if (s.has_tag && (op == kDraw || op == kDrawIndexed)) {
      s.dump.push_back(uint64_t(kTagRecord) | (1ull << 32));
      s.dump.push_back(s.tag);
    }
    DumpRecord(s, kPacket | op, s.pk);
  }
  return h;
}

// Content of [offset, offset + size) of a buffer: the hash of the mapped bytes
// when allowed, else (identity, offset, size). Registry lock held.
uint64_t RangeCanon(Stream& s, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size) {
  if (size && size <= g_range_cap.load(std::memory_order_relaxed)) {
    if (size > s.budget_left) {
      ++s.budget_hits;
    } else if (const uint8_t* p = Mapped(buffer, offset, size)) {
      s.budget_left -= size;
      s.hashed_bytes += size;
      ++s.content;
      return Mix(Mix(kTokContent, size), HashBytes(p, size_t(size), 0xc0));
    }
  }
  ++s.ident;
  // Host-mapped bytes that were not hashed (cap, budget, range outside the
  // mapping): the content is not compared.
  if (size && IsMapped(buffer)) ++s.fallback;
  return Mix(Mix(Mix(kTokIdent, BufferTok(buffer)), offset), size);
}

// ---- object wrappers ---------------------------------------------------------
VKAPI_ATTR VkResult VKAPI_CALL TCreateImage(VkDevice d, const VkImageCreateInfo* ci,
                                            const VkAllocationCallbacks* a, VkImage* out) {
  const VkResult r = R.CreateImage(d, ci, a, out);
  if (r == VK_SUCCESS && ci && out && *out) {
    ImageInfo i;
    i.serial = g_serial.fetch_add(1, std::memory_order_relaxed);
    uint64_t h = Mix(ci->flags, ci->imageType);
    h = Mix(h, ci->format);
    h = Mix(h, (uint64_t(ci->extent.width) << 32) | ci->extent.height);
    h = Mix(h, ci->extent.depth);
    h = Mix(h, (uint64_t(ci->mipLevels) << 32) | ci->arrayLayers);
    h = Mix(h, ci->samples);
    h = Mix(h, ci->tiling);
    h = Mix(h, ci->usage);
    h = Mix(h, PNextTypes(ci->pNext));
    i.shape = h;
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    g.images[*out] = i;
  }
  return r;
}
VKAPI_ATTR void VKAPI_CALL TDestroyImage(VkDevice d, VkImage image, const VkAllocationCallbacks* a) {
  if (image) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    g.images.erase(image);
  }
  R.DestroyImage(d, image, a);
}
VKAPI_ATTR VkResult VKAPI_CALL TCreateImageView(VkDevice d, const VkImageViewCreateInfo* ci,
                                                const VkAllocationCallbacks* a, VkImageView* out) {
  const VkResult r = R.CreateImageView(d, ci, a, out);
  if (r == VK_SUCCESS && ci && out && *out) {
    ViewInfo v;
    v.serial = g_serial.fetch_add(1, std::memory_order_relaxed);
    v.image = ci->image;
    uint64_t h = Mix(ci->flags, ci->viewType);
    h = Mix(h, ci->format);
    h = Mix(h, (uint64_t(ci->components.r) << 48) | (uint64_t(ci->components.g) << 32) |
                   (uint64_t(ci->components.b) << 16) | ci->components.a);
    const VkImageSubresourceRange& sr = ci->subresourceRange;
    h = Mix(h, sr.aspectMask);
    h = Mix(h, (uint64_t(sr.baseMipLevel) << 32) | sr.levelCount);
    h = Mix(h, (uint64_t(sr.baseArrayLayer) << 32) | sr.layerCount);
    h = Mix(h, PNextTypes(ci->pNext));
    v.desc = h;
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    g.views[*out] = v;
  }
  return r;
}
VKAPI_ATTR void VKAPI_CALL TDestroyImageView(VkDevice d, VkImageView view,
                                             const VkAllocationCallbacks* a) {
  if (view) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    g.views.erase(view);
  }
  R.DestroyImageView(d, view, a);
}
VKAPI_ATTR VkResult VKAPI_CALL TCreateSampler(VkDevice d, const VkSamplerCreateInfo* ci,
                                              const VkAllocationCallbacks* a, VkSampler* out) {
  const VkResult r = R.CreateSampler(d, ci, a, out);
  if (r == VK_SUCCESS && ci && out && *out) {
    uint64_t h = Mix(0x5a4, ci->flags);
    h = Mix(h, (uint64_t(ci->magFilter) << 32) | ci->minFilter);
    h = Mix(h, ci->mipmapMode);
    h = Mix(h, (uint64_t(ci->addressModeU) << 40) | (uint64_t(ci->addressModeV) << 20) |
                   ci->addressModeW);
    h = Mix(h, F2U(ci->mipLodBias));
    h = Mix(h, (uint64_t(ci->anisotropyEnable) << 32) | F2U(ci->maxAnisotropy));
    h = Mix(h, (uint64_t(ci->compareEnable) << 32) | ci->compareOp);
    h = Mix(h, (uint64_t(F2U(ci->minLod)) << 32) | F2U(ci->maxLod));
    h = Mix(h, (uint64_t(ci->borderColor) << 32) | ci->unnormalizedCoordinates);
    h = Mix(h, PNextTypes(ci->pNext));
    if (auto* red = FindNext<VkSamplerReductionModeCreateInfo>(
            ci->pNext, VK_STRUCTURE_TYPE_SAMPLER_REDUCTION_MODE_CREATE_INFO))
      h = Mix(h, red->reductionMode);
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    g.samplers[*out] = h;
  }
  return r;
}
VKAPI_ATTR void VKAPI_CALL TDestroySampler(VkDevice d, VkSampler sampler,
                                           const VkAllocationCallbacks* a) {
  if (sampler) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    g.samplers.erase(sampler);
  }
  R.DestroySampler(d, sampler, a);
}
VKAPI_ATTR VkResult VKAPI_CALL TCreateBuffer(VkDevice d, const VkBufferCreateInfo* ci,
                                             const VkAllocationCallbacks* a, VkBuffer* out) {
  const VkResult r = R.CreateBuffer(d, ci, a, out);
  if (r == VK_SUCCESS && ci && out && *out) {
    BufInfo b;
    b.serial = g_serial.fetch_add(1, std::memory_order_relaxed);
    b.size = ci->size;
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    g.buffers[*out] = b;
  }
  return r;
}
VKAPI_ATTR void VKAPI_CALL TDestroyBuffer(VkDevice d, VkBuffer buffer,
                                          const VkAllocationCallbacks* a) {
  if (buffer) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    auto it = g.buffers.find(buffer);
    if (it != g.buffers.end()) {
      if (it->second.address) {
        auto bit = g.bda.find(it->second.address);
        if (bit != g.bda.end() && bit->second.second == buffer) g.bda.erase(bit);
      }
      g.buffers.erase(it);
    }
  }
  R.DestroyBuffer(d, buffer, a);
}
VKAPI_ATTR VkResult VKAPI_CALL TCreateBufferView(VkDevice d, const VkBufferViewCreateInfo* ci,
                                                 const VkAllocationCallbacks* a, VkBufferView* out) {
  const VkResult r = R.CreateBufferView(d, ci, a, out);
  if (r == VK_SUCCESS && ci && out && *out) {
    BufViewInfo v;
    v.buffer = ci->buffer;
    v.desc = Mix(Mix(Mix(ci->format, ci->offset), ci->range), ci->flags);
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    g.buffer_views[*out] = v;
  }
  return r;
}
VKAPI_ATTR void VKAPI_CALL TDestroyBufferView(VkDevice d, VkBufferView view,
                                              const VkAllocationCallbacks* a) {
  if (view) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    g.buffer_views.erase(view);
  }
  R.DestroyBufferView(d, view, a);
}
VKAPI_ATTR VkResult VKAPI_CALL TAllocateMemory(VkDevice d, const VkMemoryAllocateInfo* ai,
                                               const VkAllocationCallbacks* a, VkDeviceMemory* out) {
  const VkResult r = R.AllocateMemory(d, ai, a, out);
  if (r == VK_SUCCESS && ai && out && *out) {
    MemInfo m;
    m.size = ai->allocationSize;
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    g.memories[*out] = m;
  }
  return r;
}
VKAPI_ATTR void VKAPI_CALL TFreeMemory(VkDevice d, VkDeviceMemory memory,
                                       const VkAllocationCallbacks* a) {
  if (memory) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    g.memories.erase(memory);
  }
  R.FreeMemory(d, memory, a);
}
VKAPI_ATTR VkResult VKAPI_CALL TMapMemory(VkDevice d, VkDeviceMemory memory, VkDeviceSize offset,
                                          VkDeviceSize size, VkMemoryMapFlags flags, void** data) {
  const VkResult r = R.MapMemory(d, memory, offset, size, flags, data);
  if (r == VK_SUCCESS && data && *data) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    auto it = g.memories.find(memory);
    if (it != g.memories.end()) {
      MemInfo& m = it->second;
      m.map = static_cast<uint8_t*>(*data);
      m.map_offset = offset;
      m.map_size = size == VK_WHOLE_SIZE ? (m.size > offset ? m.size - offset : 0) : size;
    }
  }
  return r;
}
VKAPI_ATTR void VKAPI_CALL TUnmapMemory(VkDevice d, VkDeviceMemory memory) {
  {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    auto it = g.memories.find(memory);
    if (it != g.memories.end()) it->second.map = nullptr;
  }
  R.UnmapMemory(d, memory);
}
void NoteBind(VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize offset) {
  std::unique_lock<std::shared_mutex> lock(g.mutex);
  auto it = g.buffers.find(buffer);
  if (it != g.buffers.end()) {
    it->second.memory = memory;
    it->second.memory_offset = offset;
  }
}
VKAPI_ATTR VkResult VKAPI_CALL TBindBufferMemory(VkDevice d, VkBuffer buffer, VkDeviceMemory memory,
                                                 VkDeviceSize offset) {
  const VkResult r = R.BindBufferMemory(d, buffer, memory, offset);
  if (r == VK_SUCCESS) NoteBind(buffer, memory, offset);
  return r;
}
VKAPI_ATTR VkResult VKAPI_CALL TBindBufferMemory2(VkDevice d, uint32_t count,
                                                  const VkBindBufferMemoryInfo* infos) {
  const VkResult r = R.BindBufferMemory2(d, count, infos);
  if (r == VK_SUCCESS && infos) {
    for (uint32_t i = 0; i < count; ++i)
      NoteBind(infos[i].buffer, infos[i].memory, infos[i].memoryOffset);
  }
  return r;
}
VKAPI_ATTR VkDeviceAddress VKAPI_CALL TGetBufferDeviceAddress(VkDevice d,
                                                              const VkBufferDeviceAddressInfo* info) {
  const VkDeviceAddress address = R.GetBufferDeviceAddress(d, info);
  if (address && info && info->buffer) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    auto it = g.buffers.find(info->buffer);
    if (it != g.buffers.end()) {
      it->second.address = address;
      g.bda[address] = {address + it->second.size, info->buffer};
    }
  }
  return address;
}
VKAPI_ATTR VkResult VKAPI_CALL TCreateShaderModule(VkDevice d, const VkShaderModuleCreateInfo* ci,
                                                   const VkAllocationCallbacks* a,
                                                   VkShaderModule* out) {
  const VkResult r = R.CreateShaderModule(d, ci, a, out);
  if (r == VK_SUCCESS && ci && out && *out) {
    ModuleInfo m;
    m.key = HashBytes(ci->pCode, ci->codeSize, 0x5b1);
    // OpDecorate (71) <id> BuiltIn (11) VertexIndex (42) / InstanceIndex (43):
    // the draw's firstVertex / vertexOffset / firstInstance reach the shader.
    const uint32_t* w = ci->pCode;
    const size_t n = ci->codeSize / 4;
    if (w && n > 5 && w[0] == 0x07230203u) {
      for (size_t i = 5; i < n;) {
        const uint32_t op = w[i] & 0xFFFFu, wc = w[i] >> 16;
        if (!wc || i + wc > n) break;
        if (op == 71 && wc >= 4 && w[i + 2] == 11) {
          if (w[i + 3] == 42) m.flags |= kUsesVertexIndex;
          if (w[i + 3] == 43) m.flags |= kUsesInstanceIndex;
        }
        if (op == 54) break;  // OpFunction: decorations are all before it
        i += wc;
      }
    }
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    g.modules[*out] = m;
  }
  return r;
}
VKAPI_ATTR void VKAPI_CALL TDestroyShaderModule(VkDevice d, VkShaderModule module,
                                                const VkAllocationCallbacks* a) {
  if (module) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    g.modules.erase(module);
  }
  R.DestroyShaderModule(d, module, a);
}
VKAPI_ATTR VkResult VKAPI_CALL TCreateDescriptorSetLayout(VkDevice d,
                                                          const VkDescriptorSetLayoutCreateInfo* ci,
                                                          const VkAllocationCallbacks* a,
                                                          VkDescriptorSetLayout* out) {
  const VkResult r = R.CreateDescriptorSetLayout(d, ci, a, out);
  if (r == VK_SUCCESS && ci && out && *out) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    SetLayoutInfo info;
    uint64_t h = Mix(0x5e7, ci->flags);
    auto* flags = FindNext<VkDescriptorSetLayoutBindingFlagsCreateInfo>(
        ci->pNext, VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO);
    for (uint32_t i = 0; i < ci->bindingCount; ++i) {
      const VkDescriptorSetLayoutBinding& b = ci->pBindings[i];
      h = Mix(h, (uint64_t(b.binding) << 32) | b.descriptorType);
      h = Mix(h, (uint64_t(b.descriptorCount) << 32) | b.stageFlags);
      if (b.pImmutableSamplers) {
        for (uint32_t k = 0; k < b.descriptorCount; ++k) h = Mix(h, SamplerTok(b.pImmutableSamplers[k]));
      }
      if (flags && i < flags->bindingCount && flags->pBindingFlags)
        h = Mix(h, flags->pBindingFlags[i]);
      info.bindings[b.binding] = {b.descriptorType, b.descriptorCount};
      if (b.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC ||
          b.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC)
        info.dynamic_count += b.descriptorCount;
    }
    info.key = h;
    g.set_layouts[*out] = std::move(info);
  }
  return r;
}
VKAPI_ATTR void VKAPI_CALL TDestroyDescriptorSetLayout(VkDevice d, VkDescriptorSetLayout layout,
                                                       const VkAllocationCallbacks* a) {
  if (layout) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    g.set_layouts.erase(layout);
  }
  R.DestroyDescriptorSetLayout(d, layout, a);
}
VKAPI_ATTR VkResult VKAPI_CALL TCreatePipelineLayout(VkDevice d, const VkPipelineLayoutCreateInfo* ci,
                                                     const VkAllocationCallbacks* a,
                                                     VkPipelineLayout* out) {
  const VkResult r = R.CreatePipelineLayout(d, ci, a, out);
  if (r == VK_SUCCESS && ci && out && *out) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    LayoutInfo info;
    uint64_t h = Mix(0x1a7, ci->flags);
    for (uint32_t i = 0; i < ci->setLayoutCount; ++i) {
      auto it = g.set_layouts.find(ci->pSetLayouts[i]);
      const uint64_t key = it == g.set_layouts.end() ? Mix(kTokUnknown, i) : it->second.key;
      info.set_layouts.push_back(ci->pSetLayouts[i]);
      info.set_keys.push_back(key);
      h = Mix(h, key);
    }
    for (uint32_t i = 0; i < ci->pushConstantRangeCount; ++i) {
      const VkPushConstantRange& p = ci->pPushConstantRanges[i];
      h = Mix(h, (uint64_t(p.stageFlags) << 40) | (uint64_t(p.offset) << 20) | p.size);
    }
    info.key = h;
    g.layouts[*out] = std::move(info);
  }
  return r;
}
VKAPI_ATTR void VKAPI_CALL TDestroyPipelineLayout(VkDevice d, VkPipelineLayout layout,
                                                  const VkAllocationCallbacks* a) {
  if (layout) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    g.layouts.erase(layout);
  }
  R.DestroyPipelineLayout(d, layout, a);
}
uint64_t LayoutKey(VkPipelineLayout layout) {
  auto it = g.layouts.find(layout);
  return it == g.layouts.end() ? Mix(kTokUnknown, W(layout)) : it->second.key;
}
uint64_t StageKey(const VkPipelineShaderStageCreateInfo& st) {
  uint64_t h = Mix(st.stage, st.flags);
  auto it = g.modules.find(st.module);
  h = Mix(h, it == g.modules.end() ? Mix(kTokUnknown, W(st.module)) : it->second.key);
  if (st.pName) h = Mix(h, HashBytes(st.pName, std::strlen(st.pName), 0));
  if (const VkSpecializationInfo* sp = st.pSpecializationInfo) {
    for (uint32_t i = 0; i < sp->mapEntryCount; ++i) {
      const VkSpecializationMapEntry& e = sp->pMapEntries[i];
      h = Mix(h, (uint64_t(e.constantID) << 32) | e.offset);
      h = Mix(h, e.size);
    }
    if (sp->pData && sp->dataSize) h = Mix(h, HashBytes(sp->pData, sp->dataSize, 0));
  }
  return Mix(h, PNextTypes(st.pNext));
}
PipelineInfo GraphicsPipelineKey(const VkGraphicsPipelineCreateInfo& ci) {
  PipelineInfo p;
  uint64_t h = Mix(0x9f, ci.flags);
  for (uint32_t i = 0; i < ci.stageCount; ++i) {
    h = Mix(h, StageKey(ci.pStages[i]));
    auto mit = g.modules.find(ci.pStages[i].module);
    // Unknown module: assume it reads both (never absorb the draw's firsts).
    p.builtins |= mit == g.modules.end() ? (kUsesVertexIndex | kUsesInstanceIndex)
                                         : mit->second.flags;
  }
  if (const auto* vi = ci.pVertexInputState) {
    for (uint32_t i = 0; i < vi->vertexBindingDescriptionCount; ++i) {
      const VkVertexInputBindingDescription& b = vi->pVertexBindingDescriptions[i];
      h = Mix(h, (uint64_t(b.binding) << 40) | (uint64_t(b.stride) << 8) | b.inputRate);
      p.vertex_bindings.push_back({b.binding, b.stride, b.inputRate == VK_VERTEX_INPUT_RATE_INSTANCE});
    }
    for (uint32_t i = 0; i < vi->vertexAttributeDescriptionCount; ++i) {
      const VkVertexInputAttributeDescription& at = vi->pVertexAttributeDescriptions[i];
      h = Mix(h, (uint64_t(at.location) << 48) | (uint64_t(at.binding) << 32) | at.offset);
      h = Mix(h, at.format);
    }
    h = Mix(h, PNextTypes(vi->pNext));
  }
  if (const auto* ia = ci.pInputAssemblyState) {
    h = Mix(h, (uint64_t(ia->topology) << 8) | ia->primitiveRestartEnable);
    p.restart = ia->primitiveRestartEnable;
  }
  if (const auto* ts = ci.pTessellationState) h = Mix(h, ts->patchControlPoints);
  uint32_t dynamic = 0;
  if (const auto* ds = ci.pDynamicState) {
    for (uint32_t i = 0; i < ds->dynamicStateCount; ++i) {
      const VkDynamicState s = ds->pDynamicStates[i];
      h = Mix(h, s);
      switch (s) {
        case VK_DYNAMIC_STATE_VIEWPORT: dynamic |= kDynViewport; break;
        case VK_DYNAMIC_STATE_SCISSOR: dynamic |= kDynScissor; break;
        case VK_DYNAMIC_STATE_DEPTH_BIAS: dynamic |= kDynBias; break;
        case VK_DYNAMIC_STATE_BLEND_CONSTANTS: dynamic |= kDynBlend; break;
        case VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK: dynamic |= kDynStencilCompare; break;
        case VK_DYNAMIC_STATE_STENCIL_WRITE_MASK: dynamic |= kDynStencilWrite; break;
        case VK_DYNAMIC_STATE_STENCIL_REFERENCE: dynamic |= kDynStencilRef; break;
        default: break;
      }
    }
  }
  p.dynamic_mask = dynamic;
  if (const auto* vp = ci.pViewportState) {
    h = Mix(h, (uint64_t(vp->viewportCount) << 32) | vp->scissorCount);
    if (vp->pViewports && !(dynamic & kDynViewport)) {
      for (uint32_t i = 0; i < vp->viewportCount; ++i)
        h = Mix(h, HashBytes(&vp->pViewports[i], sizeof(VkViewport), 0));
    }
    if (vp->pScissors && !(dynamic & kDynScissor)) {
      for (uint32_t i = 0; i < vp->scissorCount; ++i)
        h = Mix(h, HashBytes(&vp->pScissors[i], sizeof(VkRect2D), 0));
    }
  }
  if (const auto* rs = ci.pRasterizationState) {
    h = Mix(h, (uint64_t(rs->depthClampEnable) << 32) | rs->rasterizerDiscardEnable);
    h = Mix(h, (uint64_t(rs->polygonMode) << 32) | rs->cullMode);
    h = Mix(h, (uint64_t(rs->frontFace) << 32) | rs->depthBiasEnable);
    h = Mix(h, (uint64_t(F2U(rs->depthBiasConstantFactor)) << 32) | F2U(rs->depthBiasClamp));
    h = Mix(h, (uint64_t(F2U(rs->depthBiasSlopeFactor)) << 32) | F2U(rs->lineWidth));
    h = Mix(h, PNextTypes(rs->pNext));
  }
  if (const auto* ms = ci.pMultisampleState) {
    h = Mix(h, (uint64_t(ms->rasterizationSamples) << 32) | ms->sampleShadingEnable);
    h = Mix(h, F2U(ms->minSampleShading));
    if (ms->pSampleMask) h = Mix(h, ms->pSampleMask[0]);
    h = Mix(h, (uint64_t(ms->alphaToCoverageEnable) << 32) | ms->alphaToOneEnable);
  }
  if (const auto* dss = ci.pDepthStencilState) {
    h = Mix(h, (uint64_t(dss->depthTestEnable) << 40) | (uint64_t(dss->depthWriteEnable) << 32) |
                   dss->depthCompareOp);
    h = Mix(h, (uint64_t(dss->depthBoundsTestEnable) << 32) | dss->stencilTestEnable);
    h = Mix(h, HashBytes(&dss->front, sizeof(VkStencilOpState), 0));
    h = Mix(h, HashBytes(&dss->back, sizeof(VkStencilOpState), 0));
    h = Mix(h, (uint64_t(F2U(dss->minDepthBounds)) << 32) | F2U(dss->maxDepthBounds));
  }
  if (const auto* cb = ci.pColorBlendState) {
    h = Mix(h, (uint64_t(cb->logicOpEnable) << 32) | cb->logicOp);
    for (uint32_t i = 0; i < cb->attachmentCount; ++i)
      h = Mix(h, HashBytes(&cb->pAttachments[i], sizeof(VkPipelineColorBlendAttachmentState), 0));
    if (!(dynamic & kDynBlend)) h = Mix(h, HashBytes(cb->blendConstants, 16, 0));
  }
  h = Mix(h, LayoutKey(ci.layout));
  h = Mix(h, (uint64_t(ci.renderPass ? 1 : 0) << 32) | ci.subpass);
  if (auto* rc = FindNext<VkPipelineRenderingCreateInfo>(
          ci.pNext, VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO)) {
    h = Mix(h, (uint64_t(rc->viewMask) << 32) | rc->colorAttachmentCount);
    for (uint32_t i = 0; i < rc->colorAttachmentCount; ++i)
      h = Mix(h, rc->pColorAttachmentFormats ? rc->pColorAttachmentFormats[i] : 0);
    h = Mix(h, (uint64_t(rc->depthAttachmentFormat) << 32) | rc->stencilAttachmentFormat);
  }
  h = Mix(h, PNextTypes(ci.pNext));
  p.key = h;
  p.layout = ci.layout;
  return p;
}
VKAPI_ATTR VkResult VKAPI_CALL TCreateGraphicsPipelines(VkDevice d, VkPipelineCache cache,
                                                        uint32_t n,
                                                        const VkGraphicsPipelineCreateInfo* ci,
                                                        const VkAllocationCallbacks* a,
                                                        VkPipeline* out) {
  const VkResult r = R.CreateGraphicsPipelines(d, cache, n, ci, a, out);
  if (ci && out) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    for (uint32_t i = 0; i < n; ++i) {
      if (out[i]) g.pipelines[out[i]] = GraphicsPipelineKey(ci[i]);
    }
  }
  return r;
}
VKAPI_ATTR VkResult VKAPI_CALL TCreateComputePipelines(VkDevice d, VkPipelineCache cache,
                                                       uint32_t n,
                                                       const VkComputePipelineCreateInfo* ci,
                                                       const VkAllocationCallbacks* a,
                                                       VkPipeline* out) {
  const VkResult r = R.CreateComputePipelines(d, cache, n, ci, a, out);
  if (ci && out) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    for (uint32_t i = 0; i < n; ++i) {
      if (!out[i]) continue;
      PipelineInfo p;
      p.compute = true;
      p.layout = ci[i].layout;
      p.key = Mix(Mix(Mix(0xc0b, ci[i].flags), StageKey(ci[i].stage)), LayoutKey(ci[i].layout));
      g.pipelines[out[i]] = std::move(p);
    }
  }
  return r;
}
VKAPI_ATTR void VKAPI_CALL TDestroyPipeline(VkDevice d, VkPipeline pipeline,
                                            const VkAllocationCallbacks* a) {
  if (pipeline) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    g.pipelines.erase(pipeline);
  }
  R.DestroyPipeline(d, pipeline, a);
}
VKAPI_ATTR VkResult VKAPI_CALL TAllocateDescriptorSets(VkDevice d,
                                                       const VkDescriptorSetAllocateInfo* ai,
                                                       VkDescriptorSet* out) {
  const VkResult r = R.AllocateDescriptorSets(d, ai, out);
  if (r == VK_SUCCESS && ai && out) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    auto& pool = g.pool_sets[ai->descriptorPool];
    for (uint32_t i = 0; i < ai->descriptorSetCount; ++i) {
      // A reused handle (vkFreeDescriptorSets is not in the SDK table) may
      // still be listed under another pool: move it.
      auto old = g.sets.find(out[i]);
      if (old != g.sets.end() && old->second.pool != ai->descriptorPool) {
        auto pit = g.pool_sets.find(old->second.pool);
        if (pit != g.pool_sets.end()) pit->second.erase(out[i]);
      }
      SetInfo s;
      s.pool = ai->descriptorPool;
      s.layout = ai->pSetLayouts[i];
      auto it = g.set_layouts.find(s.layout);
      s.layout_key = it == g.set_layouts.end() ? Mix(kTokUnknown, W(s.layout)) : it->second.key;
      g.sets[out[i]] = std::move(s);
      pool.insert(out[i]);
    }
  }
  return r;
}
void DropPool(VkDescriptorPool pool) {
  auto it = g.pool_sets.find(pool);
  if (it == g.pool_sets.end()) return;
  for (VkDescriptorSet s : it->second) g.sets.erase(s);
  g.pool_sets.erase(it);
}
VKAPI_ATTR VkResult VKAPI_CALL TResetDescriptorPool(VkDevice d, VkDescriptorPool pool,
                                                    VkDescriptorPoolResetFlags flags) {
  {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    DropPool(pool);
  }
  return R.ResetDescriptorPool(d, pool, flags);
}
VKAPI_ATTR void VKAPI_CALL TDestroyDescriptorPool(VkDevice d, VkDescriptorPool pool,
                                                  const VkAllocationCallbacks* a) {
  if (pool) {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    DropPool(pool);
  }
  R.DestroyDescriptorPool(d, pool, a);
}
// The next (binding, element) after overflowing a binding (consecutive binding
// updates); returns false past the last binding.
bool NextSlot(const SetLayoutInfo* layout, uint32_t& binding, uint32_t& element) {
  if (!layout) return true;  // unknown layout: no overflow handling
  auto it = layout->bindings.find(binding);
  while (it != layout->bindings.end() && element >= it->second.count) {
    element -= it->second.count;
    ++it;
    if (it == layout->bindings.end()) return false;
    binding = it->first;
  }
  return true;
}
void SetSlot(SetInfo& set, uint64_t key, uint64_t token) {
  uint64_t& per_binding = set.binding_hash[uint32_t(key >> 32)];
  auto it = set.slots.find(key);
  if (it != set.slots.end()) {
    const uint64_t old = Mix(key, it->second);
    set.hash ^= old;
    per_binding ^= old;
    it->second = token;
  } else {
    set.slots.emplace(key, token);
  }
  const uint64_t now = Mix(key, token);
  set.hash ^= now;
  per_binding ^= now;
}
VKAPI_ATTR void VKAPI_CALL TUpdateDescriptorSets(VkDevice d, uint32_t nw,
                                                 const VkWriteDescriptorSet* writes, uint32_t nc,
                                                 const VkCopyDescriptorSet* copies) {
  {
    std::unique_lock<std::shared_mutex> lock(g.mutex);
    for (uint32_t i = 0; writes && i < nw; ++i) {
      const VkWriteDescriptorSet& w = writes[i];
      auto sit = g.sets.find(w.dstSet);
      if (sit == g.sets.end()) continue;
      SetInfo& set = sit->second;
      auto lit = g.set_layouts.find(set.layout);
      const SetLayoutInfo* layout = lit == g.set_layouts.end() ? nullptr : &lit->second;
      if (w.descriptorType == VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK) {
        auto* block = FindNext<VkWriteDescriptorSetInlineUniformBlock>(
            w.pNext, VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_INLINE_UNIFORM_BLOCK);
        const uint64_t key = (uint64_t(w.dstBinding) << 32) | w.dstArrayElement;
        SetSlot(set, key, block ? HashBytes(block->pData, block->dataSize, 0x1b) : 0);
        continue;
      }
      uint32_t binding = w.dstBinding, element = w.dstArrayElement;
      for (uint32_t k = 0; k < w.descriptorCount; ++k, ++element) {
        if (!NextSlot(layout, binding, element)) break;
        const uint64_t key = (uint64_t(binding) << 32) | element;
        uint64_t token = Mix(0x7e, w.descriptorType);
        switch (w.descriptorType) {
          case VK_DESCRIPTOR_TYPE_SAMPLER:
            token = Mix(token, w.pImageInfo ? SamplerTok(w.pImageInfo[k].sampler) : 0);
            break;
          case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
            if (w.pImageInfo)
              token = Mix(Mix(Mix(token, ViewTok(w.pImageInfo[k].imageView)),
                              SamplerTok(w.pImageInfo[k].sampler)),
                          w.pImageInfo[k].imageLayout);
            break;
          case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
          case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
          case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
            if (w.pImageInfo)
              token = Mix(Mix(token, ViewTok(w.pImageInfo[k].imageView)), w.pImageInfo[k].imageLayout);
            break;
          case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
          case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
            token = Mix(token, w.pTexelBufferView ? BufferViewTok(w.pTexelBufferView[k]) : 0);
            break;
          case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
          case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
          case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
          case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
            if (w.pBufferInfo) {
              const VkDescriptorBufferInfo& b = w.pBufferInfo[k];
              token = Mix(Mix(Mix(token, BufferTok(b.buffer)), b.offset), b.range);
              if (w.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC ||
                  w.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC)
                set.dynamic[key] = {b.buffer, b.offset, b.range};
            }
            break;
          default:
            break;
        }
        SetSlot(set, key, token);
      }
    }
    for (uint32_t i = 0; copies && i < nc; ++i) {
      const VkCopyDescriptorSet& c = copies[i];
      auto src = g.sets.find(c.srcSet), dst = g.sets.find(c.dstSet);
      if (src == g.sets.end() || dst == g.sets.end()) continue;
      for (uint32_t k = 0; k < c.descriptorCount; ++k) {
        const uint64_t skey = (uint64_t(c.srcBinding) << 32) | (c.srcArrayElement + k);
        const uint64_t dkey = (uint64_t(c.dstBinding) << 32) | (c.dstArrayElement + k);
        auto it = src->second.slots.find(skey);
        SetSlot(dst->second, dkey, it == src->second.slots.end() ? kTokMissing : it->second);
        auto dit = src->second.dynamic.find(skey);
        if (dit != src->second.dynamic.end()) dst->second.dynamic[dkey] = dit->second;
      }
    }
  }
  R.UpdateDescriptorSets(d, nw, writes, nc, copies);
}

// ---- frame statistics --------------------------------------------------------
struct Summary {
  std::mutex mutex;
  std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
  // rel: frames whose L1/L2 comparison with the previous frame is reliable
  // (no fallback in either); eq_l1 / eq_l2 count only those.
  uint32_t frames = 0, rel = 0, eq_l1 = 0, eq_l2 = 0, eq_l2s = 0, aux = 0, budget_hits = 0,
           dumps = 0;
  uint64_t draws = 0, scopes = 0, transfers = 0, events = 0, barriers = 0, hashed = 0, content = 0,
           ident = 0, unsized = 0, unfolded = 0, fallback = 0, set_full = 0;
} g_sum;
std::atomic<uint32_t> g_cmp{0}, g_cmp_l1{0}, g_cmp_l2{0}, g_cmp_l2s{0}, g_cmp_degraded{0},
    g_cmp_skipped{0};
std::atomic<uint64_t> g_dump_serial{0};

std::string FilesDir() {
  if (const char* home = std::getenv("HOME")) {
    if (*home) return home;
  }
  return "/sdcard/Android/data/io.github.gta4.quest/files";
}

void WriteDump(Stream& s) {
  const uint64_t n = g_dump_serial.fetch_add(1, std::memory_order_relaxed);
  char path[512];
  // tap_<command buffer serial>_<dump n>.bin: diff only files of one cb.
  std::snprintf(path, sizeof(path), "%s/tap_%llu_%llu.bin", FilesDir().c_str(),
                (unsigned long long)s.serial, (unsigned long long)n);
  FILE* f = std::fopen(path, "wb");
  if (!f) {
    TLOG("tap dump: cannot write %s", path);
    return;
  }
  const uint64_t header[4] = {0x3130307650415447ull /* "GTAPv001" */, s.serial, s.frames,
                              s.dump.size()};
  std::fwrite(header, 8, 4, f);
  std::fwrite(s.dump.data(), 8, s.dump.size(), f);
  const uint64_t end[10] = {uint64_t(kEndRecord) | (9ull << 32), s.seg.l1, s.seg.l2, s.seg.l2s,
                            s.seg.raw, s.seg.events, s.seg.draws, s.seg.scopes, s.seg.transfers,
                            s.barriers};
  std::fwrite(end, 8, 10, f);
  std::fclose(f);
  TLOG("tap dump %s: cb=%llu f=%llu words=%zu", path, (unsigned long long)s.serial,
       (unsigned long long)s.frames, s.dump.size());
}

void EndSegment(Stream& s) {
  const bool frame = s.seg.draws > 0 || s.seg.scopes > 0;
  if (!frame) {
    std::lock_guard<std::mutex> lock(g_sum.mutex);
    ++g_sum.aux;
    s.dump.clear();
    return;
  }
  ++s.frames;
  // L1/L2 equality proves equal content only without fallbacks on both sides.
  const bool rel = s.has_prev && s.fallback == 0 && s.prev_fallback == 0;
  const bool eq1 = s.has_prev && s.seg.l1 == s.prev_l1;
  const bool eq2 = s.has_prev && s.seg.l2 == s.prev_l2;
  const bool eq2s = s.has_prev && s.seg.l2s == s.prev_l2s;
  int first_diff = -1;
  uint32_t diffs = 0;
  if (s.has_prev) {
    const size_t n = std::min(s.draw_hashes.size(), s.prev_draw_hashes.size());
    for (size_t i = 0; i < n; ++i) {
      if (s.draw_hashes[i] != s.prev_draw_hashes[i]) {
        if (first_diff < 0) first_diff = int(i);
        ++diffs;
      }
    }
    const size_t m = std::max(s.draw_hashes.size(), s.prev_draw_hashes.size());
    if (m != n) {
      if (first_diff < 0) first_diff = int(n);
      diffs += uint32_t(m - n);
    }
  }
  const uint32_t every = uint32_t(g_every.load(std::memory_order_relaxed));
  if (s.frames % every == 0) {
    TLOG("tap f=%llu cb=%llu dr=%u sc=%u tr=%u ev=%u bar=%u L1=%016llx L2=%016llx L2s=%016llx "
         "R=%016llx eq=%d%d%d rel=%d d1st=%d ddiff=%u hashed=%lluK content=%u ident=%u fb=%u "
         "unsized=%u budget=%u unfold=%u setfull=%u",
         (unsigned long long)s.frames, (unsigned long long)s.serial, s.seg.draws, s.seg.scopes,
         s.seg.transfers, s.seg.events, s.barriers, (unsigned long long)s.seg.l1,
         (unsigned long long)s.seg.l2, (unsigned long long)s.seg.l2s,
         (unsigned long long)s.seg.raw, eq1, eq2, eq2s, rel, first_diff, diffs,
         (unsigned long long)(s.hashed_bytes >> 10), s.content, s.ident, s.fallback, s.unsized,
         s.budget_hits, s.unfolded, s.set_full);
  }
  if (s.dumping) {
    int left = g_dump_left.load(std::memory_order_relaxed);
    while (left > 0 && !g_dump_left.compare_exchange_weak(left, left - 1)) {
    }
    if (left > 0) WriteDump(s);
  }
  s.dump.clear();
  s.prev_l1 = s.seg.l1;
  s.prev_l2 = s.seg.l2;
  s.prev_l2s = s.seg.l2s;
  s.prev_fallback = s.fallback;
  s.has_prev = true;
  s.prev_draw_hashes.swap(s.draw_hashes);
  s.draw_hashes.clear();

  std::lock_guard<std::mutex> lock(g_sum.mutex);
  ++g_sum.frames;
  g_sum.rel += rel;
  g_sum.eq_l1 += rel && eq1;
  g_sum.eq_l2 += rel && eq2;
  g_sum.eq_l2s += eq2s;
  g_sum.draws += s.seg.draws;
  g_sum.scopes += s.seg.scopes;
  g_sum.transfers += s.seg.transfers;
  g_sum.events += s.seg.events;
  g_sum.barriers += s.barriers;
  g_sum.hashed += s.hashed_bytes;
  g_sum.content += s.content;
  g_sum.ident += s.ident;
  g_sum.unsized += s.unsized;
  g_sum.unfolded += s.unfolded;
  g_sum.fallback += s.fallback;
  g_sum.set_full += s.set_full;
  g_sum.budget_hits += s.budget_hits;
  const auto now = std::chrono::steady_clock::now();
  if (now - g_sum.last < std::chrono::seconds(5)) return;
  const double f = g_sum.frames ? double(g_sum.frames) : 1.0;
  TLOG("tap5s mode=%d frames=%u rel=%u eqL1=%u eqL2=%u eqL2s=%u aux=%u draws/f=%.0f "
       "scopes/f=%.1f tr/f=%.1f ev/f=%.0f bar/f=%.0f hashedMB/f=%.2f content/f=%.0f ident/f=%.0f "
       "fb/f=%.1f unsized/f=%.1f unfold/f=%.0f setfull/f=%.1f budget=%u unknown=%u cmp=%u "
       "cmpL1=%u cmpL2=%u cmpL2s=%u cmpDegraded=%u cmpSkipped=%u detached=%d",
       g_mode.load(std::memory_order_relaxed), g_sum.frames, g_sum.rel, g_sum.eq_l1, g_sum.eq_l2,
       g_sum.eq_l2s, g_sum.aux, g_sum.draws / f, g_sum.scopes / f, g_sum.transfers / f,
       g_sum.events / f, g_sum.barriers / f, g_sum.hashed / f / 1048576.0, g_sum.content / f,
       g_sum.ident / f, g_sum.fallback / f, g_sum.unsized / f, g_sum.unfolded / f,
       g_sum.set_full / f, g_sum.budget_hits, g_unknown.exchange(0, std::memory_order_relaxed),
       g_cmp.exchange(0), g_cmp_l1.exchange(0), g_cmp_l2.exchange(0), g_cmp_l2s.exchange(0),
       g_cmp_degraded.exchange(0), g_cmp_skipped.exchange(0),
       g_detached.load(std::memory_order_relaxed));
  const auto last = now;
  g_sum.frames = g_sum.rel = g_sum.eq_l1 = g_sum.eq_l2 = g_sum.eq_l2s = g_sum.aux =
      g_sum.budget_hits = 0;
  g_sum.draws = g_sum.scopes = g_sum.transfers = g_sum.events = g_sum.barriers = g_sum.hashed =
      g_sum.content = g_sum.ident = g_sum.unsized = g_sum.unfolded = g_sum.fallback =
          g_sum.set_full = 0;
  g_sum.last = last;
}

// ---- command buffer lifetime -------------------------------------------------
// Command buffer -> pool (only while installed), to drop streams whose pool is
// reset / destroyed without a vkEndCommandBuffer (else g_active leaks and
// every vkCmd* keeps looking streams up in mode 0).
std::unordered_map<VkCommandBuffer, VkCommandPool> g_cb_pool;  // g_streams_mutex
VKAPI_ATTR VkResult VKAPI_CALL TAllocateCommandBuffers(VkDevice d,
                                                      const VkCommandBufferAllocateInfo* ai,
                                                      VkCommandBuffer* out) {
  const VkResult r = R.AllocateCommandBuffers(d, ai, out);
  if (r == VK_SUCCESS && ai && out) {
    std::lock_guard<std::mutex> lock(g_streams_mutex);
    for (uint32_t i = 0; i < ai->commandBufferCount; ++i) g_cb_pool[out[i]] = ai->commandPool;
  }
  return r;
}
// Streams of `pool`: deactivated (reset) or forgotten (destroy).
void DropPoolStreams(VkCommandPool pool, bool destroy) {
  bool erased = false;
  {
    std::lock_guard<std::mutex> lock(g_streams_mutex);
    for (auto it = g_streams.begin(); it != g_streams.end();) {
      Stream& s = *it->second;
      auto pit = g_cb_pool.find(s.cb);
      const bool in_pool = !s.detached && pit != g_cb_pool.end() && pit->second == pool;
      if (in_pool) {
        SetActive(s, false);
        s.slice_on = false;
        s.dumping = false;
        s.dump.clear();
      }
      if (in_pool && destroy) {
        it = g_streams.erase(it);
        erased = true;
      } else {
        ++it;
      }
    }
    if (destroy) {
      for (auto it = g_cb_pool.begin(); it != g_cb_pool.end();)
        it = it->second == pool ? g_cb_pool.erase(it) : std::next(it);
    }
  }
  if (erased) g_stream_gen.fetch_add(1, std::memory_order_acq_rel);
}
VKAPI_ATTR VkResult VKAPI_CALL TResetCommandPool(VkDevice d, VkCommandPool pool,
                                                VkCommandPoolResetFlags flags) {
  if (pool) DropPoolStreams(pool, false);
  return R.ResetCommandPool(d, pool, flags);
}
VKAPI_ATTR void VKAPI_CALL TDestroyCommandPool(VkDevice d, VkCommandPool pool,
                                              const VkAllocationCallbacks* a) {
  if (pool) DropPoolStreams(pool, true);
  R.DestroyCommandPool(d, pool, a);
}
VKAPI_ATTR VkResult VKAPI_CALL TBeginCommandBuffer(VkCommandBuffer cb,
                                                  const VkCommandBufferBeginInfo* info) {
  if (Stream* s = Find(cb); s && s->detached) {
    ResetSegment(*s);
    return VK_SUCCESS;
  }
  if (!g_present_latch.load(std::memory_order_relaxed)) Latch();
  const int mode = g_mode.load(std::memory_order_relaxed);
  if (mode > 0) {
    Stream* s = FindOrCreate(cb);
    ResetSegment(*s);
    SetActive(*s, true);
    s->slice_on = false;
    s->dumping = mode == 2 && g_dump_left.load(std::memory_order_relaxed) > 0;
  } else if (Stream* s = Find(cb)) {
    SetActive(*s, false);
  }
  return R.BeginCommandBuffer(cb, info);
}
VKAPI_ATTR VkResult VKAPI_CALL TEndCommandBuffer(VkCommandBuffer cb) {
  Stream* s = (g_cmd_tap_live.load(std::memory_order_relaxed) > 0 ||
               g_active.load(std::memory_order_relaxed) > 0)
                  ? Find(cb)
                  : nullptr;
  if (s && s->detached) return VK_SUCCESS;
  if (s && s->active) {
    EndSegment(*s);
    SetActive(*s, false);
  }
  return R.EndCommandBuffer(cb);
}

// ---- commands ----------------------------------------------------------------
void AttachmentWords(Stream& s, const VkRenderingAttachmentInfo& at, bool depth_stencil,
                     uint64_t& raw) {
  s.ev.push_back(ViewTok(at.imageView));
  s.pks.push_back(ViewShape(at.imageView));
  const uint64_t ops = (uint64_t(at.imageLayout) << 40) | (uint64_t(at.loadOp) << 20) | at.storeOp;
  s.ev.push_back(ops);
  s.pks.push_back(ops);
  s.ev.push_back(at.resolveMode);
  s.pks.push_back(at.resolveMode);
  if (at.resolveMode != VK_RESOLVE_MODE_NONE) {
    s.ev.push_back(ViewTok(at.resolveImageView));
    s.ev.push_back(at.resolveImageLayout);
    s.pks.push_back(ViewShape(at.resolveImageView));
  }
  if (at.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR) {
    // The union's unused half may hold garbage: depth/stencil reads 8 bytes.
    uint32_t c[4] = {};
    std::memcpy(c, &at.clearValue, depth_stencil ? 8 : 16);
    s.ev.push_back((uint64_t(c[0]) << 32) | c[1]);
    s.ev.push_back((uint64_t(c[2]) << 32) | c[3]);
    raw = Mix(Mix(raw, (uint64_t(c[0]) << 32) | c[1]), (uint64_t(c[2]) << 32) | c[3]);
  }
  raw = Mix(Mix(Mix(raw, W(at.imageView)), ops), W(at.resolveImageView));
}
VKAPI_ATTR void VKAPI_CALL TCmdBeginRendering(VkCommandBuffer cb, const VkRenderingInfo* info) {
  if (Stream* s = Tapped(cb); s && info) {
    s->ev.clear();
    s->pks.clear();
    uint64_t raw = kBeginRendering;
    {
      std::shared_lock<std::shared_mutex> lock(g.mutex);
      const VkRect2D& ra = info->renderArea;
      const uint64_t head[4] = {
          info->flags, (uint64_t(uint32_t(ra.offset.x)) << 32) | uint32_t(ra.offset.y),
          (uint64_t(ra.extent.width) << 32) | ra.extent.height,
          (uint64_t(info->layerCount) << 32) | info->viewMask};
      for (uint64_t v : head) {
        s->ev.push_back(v);
        s->pks.push_back(v);
        raw = Mix(raw, v);
      }
      s->ev.push_back(info->colorAttachmentCount);
      s->pks.push_back(info->colorAttachmentCount);
      for (uint32_t i = 0; i < info->colorAttachmentCount; ++i)
        AttachmentWords(*s, info->pColorAttachments[i], false, raw);
      const VkRenderingAttachmentInfo* ds[2] = {info->pDepthAttachment, info->pStencilAttachment};
      for (const VkRenderingAttachmentInfo* at : ds) {
        if (at && at->imageView) {
          s->ev.push_back(1);
          s->pks.push_back(1);
          AttachmentWords(*s, *at, true, raw);
        } else {
          s->ev.push_back(0);
          s->pks.push_back(0);
        }
      }
      s->ev.push_back(PNextTypes(info->pNext));
    }
    s->seg.raw = Mix(s->seg.raw, raw);
    if (s->slice_on) s->slice.raw = Mix(s->slice.raw, raw);
    Commit(*s, kBeginRendering);
    s->st.in_scope = true;
    s->st.scope_tok = HashWords(kBeginRendering, s->ev);
    s->st.scope_stok = HashWords(kBeginRendering, s->pks);
    s->pk = s->ev;
    CommitPacket(*s, kBeginRendering);
    ++s->seg.scopes;
    if (s->slice_on) ++s->slice.scopes;
  }
  if (Forward(Tapped(cb))) R.CmdBeginRendering(cb, info);
}
VKAPI_ATTR void VKAPI_CALL TCmdEndRendering(VkCommandBuffer cb) {
  Stream* s = Tapped(cb);
  if (s) {
    s->ev.clear();
    s->pk.clear();
    s->pks.clear();
    Raw(*s, kEndRendering);
    Commit(*s, kEndRendering);
    CommitPacket(*s, kEndRendering);
    s->st.in_scope = false;
  }
  if (Forward(s)) R.CmdEndRendering(cb);
}
VKAPI_ATTR void VKAPI_CALL TCmdBeginRenderPass(VkCommandBuffer cb, const VkRenderPassBeginInfo* info,
                                               VkSubpassContents contents) {
  Stream* s = Tapped(cb);
  if (s && info) {
    s->ev.clear();
    s->ev.push_back(Mix(kTokUnknown, W(info->renderPass)));
    s->ev.push_back(Mix(kTokUnknown, W(info->framebuffer)));
    s->ev.push_back(HashBytes(&info->renderArea, sizeof(VkRect2D), 0));
    s->ev.push_back(info->clearValueCount);
    if (info->pClearValues)
      s->ev.push_back(HashBytes(info->pClearValues, info->clearValueCount * sizeof(VkClearValue), 0));
    s->ev.push_back(contents);
    Raw(*s, kBeginRenderPass, info->renderPass, info->framebuffer, contents);
    Commit(*s, kBeginRenderPass);
    s->st.in_scope = true;
    s->st.scope_tok = s->st.scope_stok = HashWords(kBeginRenderPass, s->ev);
    s->pk = s->ev;
    s->pks = s->ev;
    CommitPacket(*s, kBeginRenderPass);
    ++s->seg.scopes;
    if (s->slice_on) ++s->slice.scopes;
  }
  if (Forward(s)) R.CmdBeginRenderPass(cb, info, contents);
}
VKAPI_ATTR void VKAPI_CALL TCmdEndRenderPass(VkCommandBuffer cb) {
  Stream* s = Tapped(cb);
  if (s) {
    s->ev.clear();
    s->pk.clear();
    s->pks.clear();
    Raw(*s, kEndRenderPass);
    Commit(*s, kEndRenderPass);
    CommitPacket(*s, kEndRenderPass);
    s->st.in_scope = false;
  }
  if (Forward(s)) R.CmdEndRenderPass(cb);
}
// Binding a graphics pipeline that declares a dynamic state STATIC makes the command buffer's value
// of that state undefined for later pipelines that declare it dynamic (Vulkan: dynamic state is
// invalidated by a bind with that state static). The shadow then holds a sentinel, so a draw that
// relies on a value set before such a bind (an elision across it, gta4_quest_r11 bit 1) hashes the
// sentinel into L2 and differs from the old path, which re-emits after every bind. Pipelines the
// tap never saw created: unchanged.
constexpr uint32_t kStaticSentinel = 0x7FDEAD11u;  // a NaN pattern no renderer value carries
void InvalidateStaticDynamic(BoundState& st, uint32_t dynamic_mask) {
  const auto fill = [](uint32_t* v, int n) {
    for (int i = 0; i < n; ++i) v[i] = kStaticSentinel;
  };
  if (!(dynamic_mask & kDynViewport)) fill(st.viewport, 6);
  if (!(dynamic_mask & kDynScissor)) fill(st.scissor, 4);
  if (!(dynamic_mask & kDynStencilCompare)) fill(st.stencil + 0, 2);
  if (!(dynamic_mask & kDynStencilWrite)) fill(st.stencil + 2, 2);
  if (!(dynamic_mask & kDynStencilRef)) fill(st.stencil + 4, 2);
  if (!(dynamic_mask & kDynBias)) fill(st.bias, 3);
  if (!(dynamic_mask & kDynBlend)) fill(st.blend, 4);
}
VKAPI_ATTR void VKAPI_CALL TCmdBindPipeline(VkCommandBuffer cb, VkPipelineBindPoint bp,
                                            VkPipeline pipeline) {
  Stream* s = Tapped(cb);
  if (s) {
    const uint32_t b = bp == VK_PIPELINE_BIND_POINT_COMPUTE ? 1 : 0;
    s->st.pipeline[b] = pipeline;
    s->ev.clear();
    s->ev.push_back(bp);
    {
      std::shared_lock<std::shared_mutex> lock(g.mutex);
      auto it = g.pipelines.find(pipeline);
      s->ev.push_back(it == g.pipelines.end() ? Mix(kTokUnknown, W(pipeline)) : it->second.key);
      if (b == 0 && it != g.pipelines.end()) InvalidateStaticDynamic(s->st, it->second.dynamic_mask);
    }
    Raw(*s, kBindPipeline, bp, pipeline);
    Commit(*s, kBindPipeline);
  }
  if (Forward(s)) R.CmdBindPipeline(cb, bp, pipeline);
}
// Canonical identity of a bound set (registry lock held): the content of its
// writes. For a set the layout marks indexed (RegisterBankIndexFields) whose
// indices the draw's push really unfolded (`unfolded`): only the bindings no
// index field covers -- the descriptors the indices select come with the
// unfolded push words instead.
uint64_t SetCanon(VkDescriptorSet set, uint32_t index, const LayoutInfo* layout, bool unfolded) {
  auto it = g.sets.find(set);
  const bool indexed = unfolded && layout && index < kMaxSets &&
                       (layout->indexed_sets & (1u << index));
  if (!indexed) {
    if (it == g.sets.end()) return set ? Mix(kTokUnknown, W(set)) : 0;
    return Mix(it->second.layout_key, it->second.hash);
  }
  const uint64_t h =
      Mix(kTokIndexed, index < layout->set_keys.size() ? layout->set_keys[index] : 0);
  if (it == g.sets.end()) return Mix(h, set ? Mix(kTokUnknown, W(set)) : 0);
  const uint64_t covered = layout->indexed_bindings[index];
  uint64_t rest = 0;
  for (const auto& [binding, bh] : it->second.binding_hash) {
    if (binding < 64 && ((covered >> binding) & 1)) continue;
    rest ^= Mix(binding, bh);  // XOR: independent of the map order
  }
  return Mix(h, rest);
}
VKAPI_ATTR void VKAPI_CALL TCmdBindDescriptorSets(VkCommandBuffer cb, VkPipelineBindPoint bp,
                                                  VkPipelineLayout layout, uint32_t first,
                                                  uint32_t count, const VkDescriptorSet* sets,
                                                  uint32_t dyn_count, const uint32_t* dyn) {
  Stream* s = Tapped(cb);
  if (s) {
    const uint32_t b = bp == VK_PIPELINE_BIND_POINT_COMPUTE ? 1 : 0;
    s->ev.clear();
    {
      std::shared_lock<std::shared_mutex> lock(g.mutex);
      auto lit = g.layouts.find(layout);
      const LayoutInfo* li = lit == g.layouts.end() ? nullptr : &lit->second;
      s->ev.push_back(bp);
      s->ev.push_back(LayoutKey(layout));
      s->ev.push_back((uint64_t(first) << 32) | count);
      uint32_t d = 0;
      for (uint32_t i = 0; i < count; ++i) {
        const uint32_t index = first + i;
        s->ev.push_back(SetCanon(sets[i], index, li, false));  // L1: whole content
        if (index >= kMaxSets) continue;
        s->st.sets[b][index] = sets[i];
        s->st.set_layout[b][index] = layout;
        std::vector<uint64_t>& canon = s->st.dyn_canon[b][index];
        canon.clear();
        auto sit = g.sets.find(sets[i]);
        if (sit == g.sets.end()) continue;
        auto slit = g.set_layouts.find(sit->second.layout);
        if (slit == g.set_layouts.end()) continue;
        // Dynamic offsets: one per dynamic descriptor, set by set, in binding
        // then element order (written or not).
        for (const auto& [binding, info] : slit->second.bindings) {
          if (info.type != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC &&
              info.type != VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC)
            continue;
          for (uint32_t e = 0; e < info.count; ++e, ++d) {
            if (!dyn || d >= dyn_count) break;
            auto dit = sit->second.dynamic.find((uint64_t(binding) << 32) | e);
            if (dit == sit->second.dynamic.end()) {
              canon.push_back(kTokMissing);
              continue;
            }
            const DynBuf& buf = dit->second;
            VkDeviceSize range = buf.range;
            if (range == VK_WHOLE_SIZE) {
              auto bit = g.buffers.find(buf.buffer);
              const VkDeviceSize size = bit == g.buffers.end() ? 0 : bit->second.size;
              range = size > buf.offset + dyn[d] ? size - buf.offset - dyn[d] : 0;
            }
            canon.push_back(RangeCanon(*s, buf.buffer, buf.offset + dyn[d], range));
          }
        }
        s->ev.insert(s->ev.end(), canon.begin(), canon.end());
      }
    }
    Raw(*s, kBindDescriptorSets, bp, layout, first, count, dyn_count);
    if (sets && count) RawBytes(*s, sets, count * sizeof(VkDescriptorSet));
    if (dyn && dyn_count) RawBytes(*s, dyn, dyn_count * 4);
    Commit(*s, kBindDescriptorSets);
  }
  if (Forward(s)) R.CmdBindDescriptorSets(cb, bp, layout, first, count, sets, dyn_count, dyn);
}
VKAPI_ATTR void VKAPI_CALL TCmdBindVertexBuffers(VkCommandBuffer cb, uint32_t first, uint32_t count,
                                                 const VkBuffer* buffers,
                                                 const VkDeviceSize* offsets) {
  Stream* s = Tapped(cb);
  if (s) {
    s->ev.clear();
    s->ev.push_back((uint64_t(first) << 32) | count);
    {
      std::shared_lock<std::shared_mutex> lock(g.mutex);
      for (uint32_t i = 0; i < count; ++i) {
        const uint32_t binding = first + i;
        // Offsets into host-mapped buffers are resolved to content at the draw.
        const bool mapped = IsMapped(buffers[i]);
        s->ev.push_back(Mix(BufferTok(buffers[i]), mapped ? kTokContent : offsets[i]));
        if (binding < kMaxVertexBindings) {
          s->st.vb[binding] = buffers[i];
          s->st.vb_offset[binding] = offsets[i];
        }
      }
    }
    Raw(*s, kBindVertexBuffers, first, count);
    if (count) {
      RawBytes(*s, buffers, count * sizeof(VkBuffer));
      RawBytes(*s, offsets, count * sizeof(VkDeviceSize));
    }
    Commit(*s, kBindVertexBuffers);
  }
  if (Forward(s)) R.CmdBindVertexBuffers(cb, first, count, buffers, offsets);
}
VKAPI_ATTR void VKAPI_CALL TCmdBindIndexBuffer(VkCommandBuffer cb, VkBuffer buffer,
                                               VkDeviceSize offset, VkIndexType type) {
  Stream* s = Tapped(cb);
  if (s) {
    s->st.ib = buffer;
    s->st.ib_offset = offset;
    s->st.ib_type = type;
    s->ev.clear();
    {
      std::shared_lock<std::shared_mutex> lock(g.mutex);
      s->ev.push_back(Mix(BufferTok(buffer), IsMapped(buffer) ? kTokContent : offset));
    }
    s->ev.push_back(type);
    Raw(*s, kBindIndexBuffer, buffer, offset, type);
    Commit(*s, kBindIndexBuffer);
  }
  if (Forward(s)) R.CmdBindIndexBuffer(cb, buffer, offset, type);
}
// A push word that may address a constant bank (registry lock held).
// Every way the bank's content is not compared counts one fallback.
uint64_t PushWordCanon(Stream& s, const LayoutInfo* layout, uint32_t byte_offset, uint64_t value,
                       std::vector<uint64_t>* idx) {
  if (!value || g.bda.empty()) return value;
  auto it = g.bda.upper_bound(VkDeviceAddress(value));
  if (it == g.bda.begin()) return value;
  --it;
  if (value >= it->second.first) return value;
  const VkBuffer buffer = it->second.second;
  const VkDeviceSize offset = value - it->first;
  const IndexReg* reg = nullptr;
  if (layout) {
    for (const IndexReg& r : layout->index_regs) {
      if (r.push_offset == byte_offset) reg = &r;
    }
  }
  // Size: NoteBank (exact), else the registered bank size (exact), else a
  // guess (the window, or up to the last index field) -> unsized + fallback.
  uint32_t size = NotedBankSize(VkDeviceAddress(value));
  bool sized = size != 0;
  if (!sized && reg && reg->bank_size) {
    size = reg->bank_size;
    sized = true;
  }
  if (!sized) {
    ++s.unsized;
    size = g_bank_window.load(std::memory_order_relaxed);
    if (reg) {
      for (const TapIndexField& f : reg->fields)
        size = std::max(size, f.bank_offset + (f.count ? (f.count - 1) * f.stride + 4 : 0));
    }
  }
  if (!size) {
    ++s.ident;
    ++s.fallback;
    return Mix(Mix(kTokBank, BufferTok(buffer)), offset);
  }
  if (size > s.budget_left) {
    ++s.budget_hits;
    ++s.ident;
    ++s.fallback;
    return Mix(Mix(Mix(kTokBank, BufferTok(buffer)), offset), size);
  }
  const uint8_t* p = Mapped(buffer, offset, size);
  if (!p) {
    ++s.ident;
    ++s.fallback;
    return Mix(Mix(Mix(kTokBank, BufferTok(buffer)), offset), size);
  }
  if (!sized) ++s.fallback;  // hashed, but the size is a guess (false PASS possible)
  s.budget_left -= size;
  s.hashed_bytes += size;
  ++s.content;
  if (!reg) return Mix(Mix(kTokBank, size), HashBytes(p, size, 0xba));
  s.bank.assign(p, p + size);
  for (const TapIndexField& f : reg->fields) {
    for (uint32_t i = 0; i < f.count; ++i) {
      const uint32_t at = f.bank_offset + i * f.stride;
      if (at + 4 > size) break;
      uint32_t element;
      std::memcpy(&element, s.bank.data() + at, 4);
      std::memset(s.bank.data() + at, 0, 4);
      if (idx)
        idx->push_back((uint64_t(f.set & 0xFF) << 56) | (uint64_t(f.binding & 0xFFFFFF) << 32) |
                       element);
    }
  }
  return Mix(Mix(kTokBank, size), HashBytes(s.bank.data(), size, 0xbb));
}
// Push words only partly written by their last push: canonical form from the
// shadow bytes now (before a draw / dispatch reads them). Registry lock held.
void RefreshPush(Stream& s) {
  BoundState& st = s.st;
  if (!st.push_stale) return;
  auto lit = g.layouts.find(st.push_layout);
  const LayoutInfo* li = lit == g.layouts.end() ? nullptr : &lit->second;
  for (uint32_t w = 0; w < kPushWords; ++w) {
    if (!(st.push_stale & (1u << w))) continue;
    st.push_idx[w].clear();
    st.push_canon[w] = PushWordCanon(s, li, w * 8, Load64(st.push_bytes + w * 8), &st.push_idx[w]);
  }
  st.push_stale = 0;
}
VKAPI_ATTR void VKAPI_CALL TCmdPushConstants(VkCommandBuffer cb, VkPipelineLayout layout,
                                             VkShaderStageFlags stages, uint32_t offset,
                                             uint32_t size, const void* values) {
  Stream* s = Tapped(cb);
  if (s && values) {
    s->ev.clear();
    {
      std::shared_lock<std::shared_mutex> lock(g.mutex);
      auto lit = g.layouts.find(layout);
      const LayoutInfo* li = lit == g.layouts.end() ? nullptr : &lit->second;
      s->ev.push_back(LayoutKey(layout));
      s->ev.push_back((uint64_t(stages) << 40) | (uint64_t(offset) << 20) | size);
      const uint8_t* bytes = static_cast<const uint8_t*>(values);
      BoundState& st = s->st;
      st.push_layout = layout;
      // The shadow holds the bytes as the GPU sees them; the canonical state
      // is a function of the shadow only (a repeated identical push changes
      // nothing).
      constexpr uint32_t kCap = kPushWords * 8;
      const uint32_t end = offset < kCap ? std::min<uint32_t>(kCap, offset + size) : offset;
      if (end > offset) std::memcpy(st.push_bytes + offset, bytes, end - offset);
      if (offset + size > end)  // beyond the shadow (not on Quest: max 128/256 B)
        s->ev.push_back(HashBytes(bytes + (end - offset), offset + size - end, 0x9b));
      for (uint32_t w = offset / 8; w < kPushWords && w * 8 < end; ++w) {
        st.push_valid |= 1u << w;
        st.push_idx[w].clear();
        if (w * 8 >= offset && w * 8 + 8 <= offset + size) {
          // Whole word written by this push: canonical now (L1 and the cache).
          const uint64_t canon =
              PushWordCanon(*s, li, w * 8, Load64(st.push_bytes + w * 8), &st.push_idx[w]);
          st.push_canon[w] = canon;
          st.push_stale &= ~(1u << w);
          s->ev.push_back(canon);
          // L1 is strict: the raw bindless indices zeroed out of the bank hash.
          s->ev.insert(s->ev.end(), st.push_idx[w].begin(), st.push_idx[w].end());
        } else {
          // Partly written: L1 gets this call's bytes; the canonical form is
          // taken from the shadow at the next draw / dispatch.
          st.push_stale |= 1u << w;
          const uint32_t lo = std::max(offset, w * 8), hi = std::min(end, w * 8 + 8);
          s->ev.push_back(HashBytes(bytes + (lo - offset), hi - lo, 0x9a00 | w));
        }
      }
    }
    Raw(*s, kPushConstants, layout, stages, offset, size);
    RawBytes(*s, values, size);
    Commit(*s, kPushConstants);
  }
  if (Forward(s)) R.CmdPushConstants(cb, layout, stages, offset, size, values);
}
VKAPI_ATTR void VKAPI_CALL TCmdSetViewport(VkCommandBuffer cb, uint32_t first, uint32_t count,
                                           const VkViewport* vps) {
  Stream* s = Tapped(cb);
  if (s && vps) {
    s->ev.clear();
    s->ev.push_back((uint64_t(first) << 32) | count);
    for (uint32_t i = 0; i < count; ++i) {
      const VkViewport& v = vps[i];
      const uint32_t u[6] = {F2U(v.x), F2U(v.y), F2U(v.width), F2U(v.height), F2U(v.minDepth),
                             F2U(v.maxDepth)};
      for (int k = 0; k < 6; k += 2) s->ev.push_back((uint64_t(u[k]) << 32) | u[k + 1]);
      if (first + i == 0) std::memcpy(s->st.viewport, u, sizeof(u));
    }
    Raw(*s, kSetViewport, first, count);
    RawBytes(*s, vps, count * sizeof(VkViewport));
    Commit(*s, kSetViewport);
  }
  if (Forward(s)) R.CmdSetViewport(cb, first, count, vps);
}
VKAPI_ATTR void VKAPI_CALL TCmdSetScissor(VkCommandBuffer cb, uint32_t first, uint32_t count,
                                          const VkRect2D* rects) {
  Stream* s = Tapped(cb);
  if (s && rects) {
    s->ev.clear();
    s->ev.push_back((uint64_t(first) << 32) | count);
    for (uint32_t i = 0; i < count; ++i) {
      const VkRect2D& r = rects[i];
      const uint32_t u[4] = {uint32_t(r.offset.x), uint32_t(r.offset.y), r.extent.width,
                             r.extent.height};
      s->ev.push_back((uint64_t(u[0]) << 32) | u[1]);
      s->ev.push_back((uint64_t(u[2]) << 32) | u[3]);
      if (first + i == 0) std::memcpy(s->st.scissor, u, sizeof(u));
    }
    Raw(*s, kSetScissor, first, count);
    RawBytes(*s, rects, count * sizeof(VkRect2D));
    Commit(*s, kSetScissor);
  }
  if (Forward(s)) R.CmdSetScissor(cb, first, count, rects);
}
void StencilState(Stream& s, uint32_t op, uint32_t index, VkStencilFaceFlags faces, uint32_t value) {
  if (faces & VK_STENCIL_FACE_FRONT_BIT) s.st.stencil[index] = value;
  if (faces & VK_STENCIL_FACE_BACK_BIT) s.st.stencil[index + 1] = value;
  s.ev.clear();
  s.ev.push_back((uint64_t(faces) << 32) | value);
  Raw(s, op, faces, value);
  Commit(s, op);
}
VKAPI_ATTR void VKAPI_CALL TCmdSetStencilCompareMask(VkCommandBuffer cb, VkStencilFaceFlags f,
                                                     uint32_t v) {
  Stream* s = Tapped(cb);
  if (s) StencilState(*s, kStencilCompare, 0, f, v);
  if (Forward(s)) R.CmdSetStencilCompareMask(cb, f, v);
}
VKAPI_ATTR void VKAPI_CALL TCmdSetStencilWriteMask(VkCommandBuffer cb, VkStencilFaceFlags f,
                                                   uint32_t v) {
  Stream* s = Tapped(cb);
  if (s) StencilState(*s, kStencilWrite, 2, f, v);
  if (Forward(s)) R.CmdSetStencilWriteMask(cb, f, v);
}
VKAPI_ATTR void VKAPI_CALL TCmdSetStencilReference(VkCommandBuffer cb, VkStencilFaceFlags f,
                                                   uint32_t v) {
  Stream* s = Tapped(cb);
  if (s) StencilState(*s, kStencilRef, 4, f, v);
  if (Forward(s)) R.CmdSetStencilReference(cb, f, v);
}
VKAPI_ATTR void VKAPI_CALL TCmdSetDepthBias(VkCommandBuffer cb, float c, float clamp, float slope) {
  Stream* s = Tapped(cb);
  if (s) {
    s->st.bias[0] = F2U(c);
    s->st.bias[1] = F2U(clamp);
    s->st.bias[2] = F2U(slope);
    s->ev.clear();
    s->ev.push_back((uint64_t(F2U(c)) << 32) | F2U(clamp));
    s->ev.push_back(F2U(slope));
    Raw(*s, kDepthBias, c, clamp, slope);
    Commit(*s, kDepthBias);
  }
  if (Forward(s)) R.CmdSetDepthBias(cb, c, clamp, slope);
}
VKAPI_ATTR void VKAPI_CALL TCmdSetBlendConstants(VkCommandBuffer cb, const float constants[4]) {
  Stream* s = Tapped(cb);
  if (s && constants) {
    for (int i = 0; i < 4; ++i) s->st.blend[i] = F2U(constants[i]);
    s->ev.clear();
    s->ev.push_back((uint64_t(s->st.blend[0]) << 32) | s->st.blend[1]);
    s->ev.push_back((uint64_t(s->st.blend[2]) << 32) | s->st.blend[3]);
    Raw(*s, kBlend, constants[0], constants[1], constants[2], constants[3]);
    Commit(*s, kBlend);
  }
  if (Forward(s)) R.CmdSetBlendConstants(cb, constants);
}

// The bound sets of bind point `b` and the push words, as a draw / dispatch
// reads them, appended to `out` (content) and `outs` (structural, optional).
// Registry lock held (shared).
void SetsAndPush(Stream& s, uint32_t b, const PipelineInfo* pipe, std::vector<uint64_t>& out,
                 std::vector<uint64_t>* outs) {
  BoundState& st = s.st;
  RefreshPush(s);
  const LayoutInfo* li = nullptr;
  if (pipe) {
    auto lit = g.layouts.find(pipe->layout);
    if (lit != g.layouts.end()) li = &lit->second;
  }
  // Sets whose bindless indices this draw's push words really unfolded (the
  // push was made on this layout or one with the same key).
  uint32_t unfolded_sets = 0;
  if (li) {
    bool push_ok = st.push_layout == pipe->layout;
    if (!push_ok) {
      auto pit = g.layouts.find(st.push_layout);
      push_ok = pit != g.layouts.end() && pit->second.key == li->key;
    }
    for (uint32_t w = 0; push_ok && w < kPushWords; ++w) {
      if (!(st.push_valid & (1u << w))) continue;
      for (uint64_t ref : st.push_idx[w]) {
        const uint32_t set = uint32_t(ref >> 56);
        if (set < 32) unfolded_sets |= 1u << set;
      }
    }
    out.push_back(li->key);
    if (outs) outs->push_back(li->key);
    for (uint32_t i = 0; i < li->set_keys.size() && i < kMaxSets; ++i) {
      if (outs) outs->push_back(li->set_keys[i]);
      const bool indexed = (li->indexed_sets >> i) & 1;
      const bool unfolded = indexed && ((unfolded_sets >> i) & 1);
      // Indices not unfolded (bank not hashed, no push on this layout): the
      // whole set content, never nothing.
      if (indexed && !unfolded) ++s.set_full;
      out.push_back(SetCanon(st.sets[b][i], i, li, unfolded));
      const std::vector<uint64_t>& dyn = st.dyn_canon[b][i];
      out.insert(out.end(), dyn.begin(), dyn.end());
    }
  }
  // Push words (and the bindless indices they carry, resolved now).
  out.push_back(st.push_valid);
  for (uint32_t w = 0; w < kPushWords; ++w) {
    if (!(st.push_valid & (1u << w))) continue;
    out.push_back(st.push_canon[w]);
    for (uint64_t ref : st.push_idx[w]) {
      const uint32_t set = uint32_t(ref >> 56), binding = uint32_t(ref >> 32) & 0xFFFFFF,
                     element = uint32_t(ref);
      uint64_t token = kTokMissing;
      if (set < kMaxSets) {
        auto sit = g.sets.find(st.sets[b][set]);
        if (sit != g.sets.end()) {
          auto it = sit->second.slots.find((uint64_t(binding) << 32) | element);
          if (it != sit->second.slots.end()) token = it->second;
        }
      }
      out.push_back(Mix(ref >> 32, token));
      ++s.unfolded;
    }
  }
}
// The draw's vertex/index inputs (registry lock held, shared). `vertex` /
// `instance`: the draw's first vertex / first instance is absorbed by a
// per-vertex / per-instance input range (content or offset hashed) and no
// stage reads VertexIndex / InstanceIndex; otherwise the packet carries it.
struct DrawAbsorb {
  bool vertex = false, instance = false;
  uint64_t elem_first = 0;  // first vertex element the draw reads
};
DrawAbsorb DrawInputs(Stream& s, const PipelineInfo* pipe, bool indexed, uint32_t count,
                      uint32_t instances, uint32_t first, int32_t vertex_offset,
                      uint32_t first_instance, std::vector<uint64_t>& out) {
  DrawAbsorb ab;
  // Vertex element range of the draw.
  uint64_t elem_first = first, elem_count = count;
  bool vertex_content = true;
  if (indexed) {
    const uint32_t isize = s.st.ib_type == VK_INDEX_TYPE_UINT32 ? 4
                           : s.st.ib_type == VK_INDEX_TYPE_UINT8_EXT ? 1 : 2;
    const VkDeviceSize ioff = s.st.ib_offset + VkDeviceSize(first) * isize;
    const VkDeviceSize ibytes = VkDeviceSize(count) * isize;
    const uint8_t* p = nullptr;
    if (ibytes && ibytes <= g_range_cap.load(std::memory_order_relaxed)) {
      if (ibytes > s.budget_left) {
        ++s.budget_hits;
      } else {
        p = Mapped(s.st.ib, ioff, ibytes);
      }
    }
    if (p) {
      s.budget_left -= ibytes;
      s.hashed_bytes += ibytes;
      ++s.content;
      const uint32_t restart = isize == 4 ? 0xFFFFFFFFu : isize == 2 ? 0xFFFFu : 0xFFu;
      const bool use_restart = pipe && pipe->restart;
      auto read = [&](uint32_t i) -> uint32_t {
        if (isize == 4) {
          uint32_t v;
          std::memcpy(&v, p + size_t(i) * 4, 4);
          return v;
        }
        if (isize == 2) {
          uint16_t v;
          std::memcpy(&v, p + size_t(i) * 2, 2);
          return v;
        }
        return p[i];
      };
      uint32_t lo = UINT32_MAX, hi = 0;
      for (uint32_t i = 0; i < count; ++i) {
        const uint32_t v = read(i);
        if (use_restart && v == restart) continue;
        lo = std::min(lo, v);
        hi = std::max(hi, v);
      }
      // Indices relative to the lowest one: the same mesh at another ring
      // offset (vertexOffset / base) hashes the same.
      uint32_t chunk[256];
      uint64_t h = Mix(kTokContent, count);
      for (uint32_t i = 0; i < count;) {
        const uint32_t n = std::min<uint32_t>(256, count - i);
        for (uint32_t k = 0; k < n; ++k) {
          const uint32_t v = read(i + k);
          chunk[k] = (use_restart && v == restart) ? 0xFFFFFFFFu : v - lo;
        }
        h = HashBytes(chunk, n * 4, h);
        i += n;
      }
      out.push_back(h);
      if (lo > hi) {
        elem_first = 0;
        elem_count = 0;
      } else {
        elem_first = uint64_t(int64_t(vertex_offset) + int64_t(lo));
        elem_count = uint64_t(hi - lo) + 1;
      }
    } else {
      ++s.ident;
      if (ibytes && IsMapped(s.st.ib)) ++s.fallback;  // host-mapped indices not hashed
      out.push_back(Mix(Mix(Mix(kTokIdent, BufferTok(s.st.ib)), ioff), count));
      out.push_back(uint64_t(uint32_t(vertex_offset)));
      elem_first = uint64_t(uint32_t(vertex_offset));
      vertex_content = false;
    }
    out.push_back(s.st.ib_type);
  }
  ab.elem_first = elem_first;
  if (!pipe) return ab;
  bool has_vertex = false, has_instance = false;
  for (const VertexBinding& vb : pipe->vertex_bindings) {
    if (vb.binding >= kMaxVertexBindings) continue;
    const VkBuffer buffer = s.st.vb[vb.binding];
    const VkDeviceSize base = s.st.vb_offset[vb.binding];
    const uint64_t ef = vb.instance ? first_instance : elem_first;
    const uint64_t ec = vb.instance ? instances : elem_count;
    const uint32_t stride = vb.stride ? vb.stride : 16;
    if (vb.instance) {
      has_instance = true;
    } else {
      has_vertex = true;
    }
    if (vertex_content || vb.instance) {
      out.push_back(RangeCanon(s, buffer, base + ef * vb.stride, ec * stride));
    } else {
      ++s.ident;
      if (IsMapped(buffer)) ++s.fallback;  // the vertex range is unknown: not hashed
      out.push_back(Mix(Mix(kTokIdent, BufferTok(buffer)), base));
    }
  }
  ab.vertex = has_vertex && vertex_content && !(pipe->builtins & kUsesVertexIndex);
  ab.instance = has_instance && !(pipe->builtins & kUsesInstanceIndex);
  return ab;
}
// The draw: L1 event (counts, the raw firsts, resolved vertex/index inputs)
// and the L2 packet (the whole effective state).
void OnDraw(Stream& s, bool indexed, uint32_t count, uint32_t instances, uint32_t first,
            int32_t vertex_offset, uint32_t first_instance) {
  const uint32_t op = indexed ? kDrawIndexed : kDraw;
  s.ev.clear();
  s.pk.clear();
  s.pks.clear();
  s.in.clear();
  {
    std::shared_lock<std::shared_mutex> lock(g.mutex);
    auto pit = g.pipelines.find(s.st.pipeline[0]);
    const PipelineInfo* pipe = pit == g.pipelines.end() ? nullptr : &pit->second;
    const uint64_t pipe_key = pipe ? pipe->key : Mix(kTokUnknown, W(s.st.pipeline[0]));
    const DrawAbsorb ab = DrawInputs(s, pipe, indexed, count, instances, first, vertex_offset,
                                     first_instance, s.in);
    // L1 (strict): counts, firstVertex/firstIndex, vertexOffset, firstInstance,
    // resolved inputs (the state came earlier through binds).
    s.ev.push_back((uint64_t(count) << 32) | instances);
    s.ev.push_back((uint64_t(first) << 32) | uint32_t(vertex_offset));
    s.ev.push_back(first_instance);
    s.ev.insert(s.ev.end(), s.in.begin(), s.in.end());
    // L2 content packet / L2s structural packet.
    s.pk.push_back((uint64_t(count) << 32) | instances);
    s.pks.push_back((uint64_t(count) << 32) | instances);
    s.pk.push_back(s.st.scope_tok);
    s.pks.push_back(s.st.scope_stok);
    s.pk.push_back(pipe_key);
    s.pks.push_back(pipe_key);
    s.pk.insert(s.pk.end(), s.in.begin(), s.in.end());  // resolved inputs
    // The firsts the inputs did not absorb (rectangles drawn from
    // gl_VertexIndex, instanced data fetched by InstanceIndex, ...).
    if (!ab.vertex) s.pk.push_back(Mix(0xf1257, ab.elem_first));
    if (!ab.instance) s.pk.push_back(Mix(0xf1258, first_instance));
    SetsAndPush(s, 0, pipe, s.pk, &s.pks);
    // Dynamic state the pipeline reads.
    const uint32_t dynamic = pipe ? pipe->dynamic_mask : 0x7F;
    auto put = [&](uint32_t bit, const uint32_t* v, int n) {
      if (!(dynamic & bit)) return;
      for (int i = 0; i < n; ++i) {
        s.pk.push_back((uint64_t(bit) << 32) | v[i]);
        s.pks.push_back((uint64_t(bit) << 32) | v[i]);
      }
    };
    put(kDynViewport, s.st.viewport, 6);
    put(kDynScissor, s.st.scissor, 4);
    put(kDynStencilCompare, s.st.stencil + 0, 2);
    put(kDynStencilWrite, s.st.stencil + 2, 2);
    put(kDynStencilRef, s.st.stencil + 4, 2);
    put(kDynBias, s.st.bias, 3);
    put(kDynBlend, s.st.blend, 4);
  }
  Raw(s, op, count, instances, first, vertex_offset, first_instance);
  Commit(s, op);
  s.draw_hashes.push_back(CommitPacket(s, op));
  s.has_tag = false;
  ++s.seg.draws;
  if (s.slice_on) ++s.slice.draws;
}
VKAPI_ATTR void VKAPI_CALL TCmdDraw(VkCommandBuffer cb, uint32_t vc, uint32_t ic, uint32_t fv,
                                    uint32_t fi) {
  Stream* s = Tapped(cb);
  if (s) OnDraw(*s, false, vc, ic, fv, 0, fi);
  if (Forward(s)) R.CmdDraw(cb, vc, ic, fv, fi);
}
VKAPI_ATTR void VKAPI_CALL TCmdDrawIndexed(VkCommandBuffer cb, uint32_t ic, uint32_t inst,
                                           uint32_t fi, int32_t vo, uint32_t finst) {
  Stream* s = Tapped(cb);
  if (s) OnDraw(*s, true, ic, inst, fi, vo, finst);
  if (Forward(s)) R.CmdDrawIndexed(cb, ic, inst, fi, vo, finst);
}
// A transfer/clear/dispatch: L1 event = s.ev, L2 packet = s.ev (content) and
// s.pks (structural).
void CommitTransfer(Stream& s, uint32_t op) {
  Commit(s, op);
  s.pk = s.ev;
  CommitPacket(s, op);
  ++s.seg.transfers;
  if (s.slice_on) ++s.slice.transfers;
}
VKAPI_ATTR void VKAPI_CALL TCmdClearAttachments(VkCommandBuffer cb, uint32_t n,
                                                const VkClearAttachment* atts, uint32_t rn,
                                                const VkClearRect* rects) {
  Stream* s = Tapped(cb);
  if (s) {
    s->ev.clear();
    s->pks.clear();
    s->ev.push_back(s->st.scope_tok);
    s->pks.push_back(s->st.scope_stok);
    s->ev.push_back((uint64_t(n) << 32) | rn);
    s->pks.push_back((uint64_t(n) << 32) | rn);
    for (uint32_t i = 0; atts && i < n; ++i) {
      uint32_t c[4] = {};
      std::memcpy(c, &atts[i].clearValue,
                  (atts[i].aspectMask & VK_IMAGE_ASPECT_COLOR_BIT) ? 16 : 8);
      s->ev.push_back((uint64_t(atts[i].aspectMask) << 32) | atts[i].colorAttachment);
      s->pks.push_back((uint64_t(atts[i].aspectMask) << 32) | atts[i].colorAttachment);
      s->ev.push_back((uint64_t(c[0]) << 32) | c[1]);
      s->ev.push_back((uint64_t(c[2]) << 32) | c[3]);
    }
    if (rects && rn) s->ev.push_back(HashBytes(rects, rn * sizeof(VkClearRect), 0));
    Raw(*s, kClearAttachments, n, rn);
    for (size_t i = 2; i < s->ev.size(); ++i) Raw(*s, kClearAttachments, s->ev[i]);
    if (rects && rn) RawBytes(*s, rects, rn * sizeof(VkClearRect));
    CommitTransfer(*s, kClearAttachments);
  }
  if (Forward(s)) R.CmdClearAttachments(cb, n, atts, rn, rects);
}
uint64_t RangeWord(const VkImageSubresourceRange& r) {
  return (uint64_t(r.aspectMask) << 48) | (uint64_t(r.baseMipLevel) << 40) |
         (uint64_t(r.levelCount & 0xFF) << 32) | (uint64_t(r.baseArrayLayer) << 16) |
         (r.layerCount & 0xFFFF);
}
VKAPI_ATTR void VKAPI_CALL TCmdPipelineBarrier(VkCommandBuffer cb, VkPipelineStageFlags src,
                                               VkPipelineStageFlags dst, VkDependencyFlags dep,
                                               uint32_t mn, const VkMemoryBarrier* mb, uint32_t bn,
                                               const VkBufferMemoryBarrier* bb, uint32_t in,
                                               const VkImageMemoryBarrier* ib) {
  Stream* s = Tapped(cb);
  if (s) {
    s->ev.clear();
    uint64_t raw = Mix(Mix(Mix(kBarrier, src), dst), dep);
    s->ev.push_back((uint64_t(src) << 32) | dst);
    s->ev.push_back((uint64_t(dep) << 48) | (uint64_t(mn) << 32) | (uint64_t(bn) << 16) | in);
    for (uint32_t i = 0; mb && i < mn; ++i) {
      const uint64_t v = (uint64_t(mb[i].srcAccessMask) << 32) | mb[i].dstAccessMask;
      s->ev.push_back(v);
      raw = Mix(raw, v);
    }
    {
      std::shared_lock<std::shared_mutex> lock(g.mutex);
      for (uint32_t i = 0; bb && i < bn; ++i) {
        const VkBufferMemoryBarrier& b = bb[i];
        s->ev.push_back(BufferTok(b.buffer));
        s->ev.push_back(b.offset);
        s->ev.push_back(b.size);
        const uint64_t v = (uint64_t(b.srcAccessMask) << 32) | b.dstAccessMask;
        s->ev.push_back(v);
        s->ev.push_back((uint64_t(b.srcQueueFamilyIndex) << 32) | b.dstQueueFamilyIndex);
        raw = Mix(Mix(Mix(Mix(raw, W(b.buffer)), b.offset), b.size), v);
      }
      for (uint32_t i = 0; ib && i < in; ++i) {
        const VkImageMemoryBarrier& b = ib[i];
        s->ev.push_back(ImageTok(b.image));
        const uint64_t layouts = (uint64_t(b.oldLayout) << 32) | b.newLayout;
        const uint64_t access = (uint64_t(b.srcAccessMask) << 32) | b.dstAccessMask;
        const uint64_t qf = (uint64_t(b.srcQueueFamilyIndex) << 32) | b.dstQueueFamilyIndex;
        const uint64_t range = RangeWord(b.subresourceRange);
        s->ev.push_back(layouts);
        s->ev.push_back(access);
        s->ev.push_back(qf);
        s->ev.push_back(range);
        raw = Mix(Mix(Mix(Mix(Mix(raw, W(b.image)), layouts), access), qf), range);
      }
    }
    s->seg.raw = Mix(s->seg.raw, raw);
    if (s->slice_on) s->slice.raw = Mix(s->slice.raw, raw);
    Commit(*s, kBarrier);
    ++s->barriers;
  }
  if (Forward(s)) R.CmdPipelineBarrier(cb, src, dst, dep, mn, mb, bn, bb, in, ib);
}
// Image-to-image transfers share one encoding.
template <typename Region>
void ImageTransfer(Stream& s, uint32_t op, VkImage src, VkImageLayout sl, VkImage dst,
                   VkImageLayout dl, uint32_t n, const Region* regions, uint64_t extra) {
  s.ev.clear();
  s.pks.clear();
  {
    std::shared_lock<std::shared_mutex> lock(g.mutex);
    s.ev.push_back(ImageTok(src));
    s.ev.push_back(ImageTok(dst));
    s.pks.push_back(ImageShape(src));
    s.pks.push_back(ImageShape(dst));
  }
  const uint64_t layouts = (uint64_t(sl) << 32) | dl;
  s.ev.push_back(layouts);
  s.pks.push_back(layouts);
  s.ev.push_back((uint64_t(n) << 32) | extra);
  s.pks.push_back((uint64_t(n) << 32) | extra);
  if (regions && n) {
    const uint64_t h = HashBytes(regions, n * sizeof(Region), 0);
    s.ev.push_back(h);
    s.pks.push_back(h);
  }
  Raw(s, op, src, sl, dst, dl, n, extra);
  if (regions && n) RawBytes(s, regions, n * sizeof(Region));
  CommitTransfer(s, op);
}
VKAPI_ATTR void VKAPI_CALL TCmdCopyImage(VkCommandBuffer cb, VkImage src, VkImageLayout sl,
                                         VkImage dst, VkImageLayout dl, uint32_t n,
                                         const VkImageCopy* r) {
  Stream* s = Tapped(cb);
  if (s) ImageTransfer(*s, kCopyImage, src, sl, dst, dl, n, r, 0);
  if (Forward(s)) R.CmdCopyImage(cb, src, sl, dst, dl, n, r);
}
VKAPI_ATTR void VKAPI_CALL TCmdBlitImage(VkCommandBuffer cb, VkImage src, VkImageLayout sl,
                                         VkImage dst, VkImageLayout dl, uint32_t n,
                                         const VkImageBlit* r, VkFilter filter) {
  Stream* s = Tapped(cb);
  if (s) ImageTransfer(*s, kBlitImage, src, sl, dst, dl, n, r, filter);
  if (Forward(s)) R.CmdBlitImage(cb, src, sl, dst, dl, n, r, filter);
}
VKAPI_ATTR void VKAPI_CALL TCmdResolveImage(VkCommandBuffer cb, VkImage src, VkImageLayout sl,
                                            VkImage dst, VkImageLayout dl, uint32_t n,
                                            const VkImageResolve* r) {
  Stream* s = Tapped(cb);
  if (s) ImageTransfer(*s, kResolveImage, src, sl, dst, dl, n, r, 0);
  if (Forward(s)) R.CmdResolveImage(cb, src, sl, dst, dl, n, r);
}
void ClearImage(Stream& s, uint32_t op, VkImage image, VkImageLayout layout, const void* value,
                uint32_t n, const VkImageSubresourceRange* ranges) {
  s.ev.clear();
  s.pks.clear();
  {
    std::shared_lock<std::shared_mutex> lock(g.mutex);
    s.ev.push_back(ImageTok(image));
    s.pks.push_back(ImageShape(image));
  }
  s.ev.push_back((uint64_t(layout) << 32) | n);
  s.pks.push_back((uint64_t(layout) << 32) | n);
  uint32_t c[4] = {};
  if (value) std::memcpy(c, value, op == kClearColorImage ? 16 : 8);
  s.ev.push_back((uint64_t(c[0]) << 32) | c[1]);
  s.ev.push_back((uint64_t(c[2]) << 32) | c[3]);
  for (uint32_t i = 0; ranges && i < n; ++i) {
    s.ev.push_back(RangeWord(ranges[i]));
    s.pks.push_back(RangeWord(ranges[i]));
  }
  Raw(s, op, image, layout, n, (uint64_t(c[0]) << 32) | c[1], (uint64_t(c[2]) << 32) | c[3]);
  if (ranges && n) RawBytes(s, ranges, n * sizeof(VkImageSubresourceRange));
  CommitTransfer(s, op);
}
VKAPI_ATTR void VKAPI_CALL TCmdClearColorImage(VkCommandBuffer cb, VkImage image, VkImageLayout l,
                                               const VkClearColorValue* v, uint32_t n,
                                               const VkImageSubresourceRange* r) {
  Stream* s = Tapped(cb);
  if (s) ClearImage(*s, kClearColorImage, image, l, v, n, r);
  if (Forward(s)) R.CmdClearColorImage(cb, image, l, v, n, r);
}
VKAPI_ATTR void VKAPI_CALL TCmdClearDepthStencilImage(VkCommandBuffer cb, VkImage image,
                                                      VkImageLayout l,
                                                      const VkClearDepthStencilValue* v, uint32_t n,
                                                      const VkImageSubresourceRange* r) {
  Stream* s = Tapped(cb);
  if (s) ClearImage(*s, kClearDepthStencilImage, image, l, v, n, r);
  if (Forward(s)) R.CmdClearDepthStencilImage(cb, image, l, v, n, r);
}
VKAPI_ATTR void VKAPI_CALL TCmdCopyBufferToImage(VkCommandBuffer cb, VkBuffer buffer, VkImage image,
                                                 VkImageLayout layout, uint32_t n,
                                                 const VkBufferImageCopy* r) {
  Stream* s = Tapped(cb);
  if (s) {
    s->ev.clear();
    s->pks.clear();
    {
      std::shared_lock<std::shared_mutex> lock(g.mutex);
      // Upload bytes are not hashed (the texel size needs a format table):
      // (buffer identity, offset) per region.
      s->ev.push_back(BufferTok(buffer));
      s->ev.push_back(ImageTok(image));
      s->pks.push_back(ImageShape(image));
      // The upload bytes are not compared: a fallback when they are host bytes.
      if (IsMapped(buffer)) ++s->fallback;
    }
    s->ev.push_back((uint64_t(layout) << 32) | n);
    s->pks.push_back((uint64_t(layout) << 32) | n);
    for (uint32_t i = 0; r && i < n; ++i) {
      s->ev.push_back(HashBytes(&r[i], sizeof(VkBufferImageCopy), 0));
      VkBufferImageCopy shape = r[i];
      shape.bufferOffset = 0;
      s->pks.push_back(HashBytes(&shape, sizeof(shape), 0));
    }
    ++s->ident;
    Raw(*s, kCopyBufferToImage, buffer, image, layout, n);
    if (r && n) RawBytes(*s, r, n * sizeof(VkBufferImageCopy));
    CommitTransfer(*s, kCopyBufferToImage);
  }
  if (Forward(s)) R.CmdCopyBufferToImage(cb, buffer, image, layout, n, r);
}
VKAPI_ATTR void VKAPI_CALL TCmdCopyImageToBuffer(VkCommandBuffer cb, VkImage image,
                                                 VkImageLayout layout, VkBuffer buffer, uint32_t n,
                                                 const VkBufferImageCopy* r) {
  Stream* s = Tapped(cb);
  if (s) {
    s->ev.clear();
    s->pks.clear();
    {
      std::shared_lock<std::shared_mutex> lock(g.mutex);
      s->ev.push_back(ImageTok(image));
      s->ev.push_back(BufferTok(buffer));
      s->pks.push_back(ImageShape(image));
    }
    s->ev.push_back((uint64_t(layout) << 32) | n);
    s->pks.push_back((uint64_t(layout) << 32) | n);
    if (r && n) s->ev.push_back(HashBytes(r, n * sizeof(VkBufferImageCopy), 0));
    Raw(*s, kCopyImageToBuffer, image, layout, buffer, n);
    if (r && n) RawBytes(*s, r, n * sizeof(VkBufferImageCopy));
    CommitTransfer(*s, kCopyImageToBuffer);
  }
  if (Forward(s)) R.CmdCopyImageToBuffer(cb, image, layout, buffer, n, r);
}
VKAPI_ATTR void VKAPI_CALL TCmdCopyBuffer(VkCommandBuffer cb, VkBuffer src, VkBuffer dst, uint32_t n,
                                          const VkBufferCopy* r) {
  Stream* s = Tapped(cb);
  if (s) {
    s->ev.clear();
    s->pks.clear();
    s->ev.push_back(n);
    s->pks.push_back(n);
    {
      std::shared_lock<std::shared_mutex> lock(g.mutex);
      const uint64_t dst_tok = BufferTok(dst);
      for (uint32_t i = 0; r && i < n; ++i) {
        s->ev.push_back(RangeCanon(*s, src, r[i].srcOffset, r[i].size));
        s->ev.push_back(Mix(dst_tok, r[i].dstOffset));
        s->ev.push_back(r[i].size);
        s->pks.push_back(r[i].size);
      }
    }
    Raw(*s, kCopyBuffer, src, dst, n);
    if (r && n) RawBytes(*s, r, n * sizeof(VkBufferCopy));
    CommitTransfer(*s, kCopyBuffer);
  }
  if (Forward(s)) R.CmdCopyBuffer(cb, src, dst, n, r);
}
VKAPI_ATTR void VKAPI_CALL TCmdFillBuffer(VkCommandBuffer cb, VkBuffer dst, VkDeviceSize offset,
                                          VkDeviceSize size, uint32_t data) {
  Stream* s = Tapped(cb);
  if (s) {
    s->ev.clear();
    s->pks.clear();
    {
      std::shared_lock<std::shared_mutex> lock(g.mutex);
      s->ev.push_back(Mix(BufferTok(dst), offset));
    }
    s->ev.push_back(size);
    s->ev.push_back(data);
    s->pks.push_back(size);
    s->pks.push_back(data);
    Raw(*s, kFillBuffer, dst, offset, size, data);
    CommitTransfer(*s, kFillBuffer);
  }
  if (Forward(s)) R.CmdFillBuffer(cb, dst, offset, size, data);
}
VKAPI_ATTR void VKAPI_CALL TCmdDispatch(VkCommandBuffer cb, uint32_t x, uint32_t y, uint32_t z) {
  Stream* s = Tapped(cb);
  if (s) {
    s->ev.clear();
    s->pks.clear();
    s->ev.push_back((uint64_t(x) << 40) | (uint64_t(y) << 20) | z);
    s->pks.push_back((uint64_t(x) << 40) | (uint64_t(y) << 20) | z);
    {
      std::shared_lock<std::shared_mutex> lock(g.mutex);
      auto pit = g.pipelines.find(s->st.pipeline[1]);
      const PipelineInfo* pipe = pit == g.pipelines.end() ? nullptr : &pit->second;
      const uint64_t key = pipe ? pipe->key : Mix(kTokUnknown, W(s->st.pipeline[1]));
      s->ev.push_back(key);
      s->pks.push_back(key);
      // Sets (bindless indices unfolded as for draws) and push words.
      SetsAndPush(*s, 1, pipe, s->ev, nullptr);
    }
    Raw(*s, kDispatch, x, y, z);
    CommitTransfer(*s, kDispatch);
  }
  if (Forward(s)) R.CmdDispatch(cb, x, y, z);
}
// Profiling/diagnostic commands: counted, not digested (they follow profiler
// settings, not the frame's content). Never forwarded for detached streams.
VKAPI_ATTR void VKAPI_CALL TCmdBeginQuery(VkCommandBuffer cb, VkQueryPool pool, uint32_t q,
                                          VkQueryControlFlags f) {
  Stream* s = Tapped(cb);
  if (s) ++s->diag;
  if (Forward(s)) R.CmdBeginQuery(cb, pool, q, f);
}
VKAPI_ATTR void VKAPI_CALL TCmdEndQuery(VkCommandBuffer cb, VkQueryPool pool, uint32_t q) {
  Stream* s = Tapped(cb);
  if (s) ++s->diag;
  if (Forward(s)) R.CmdEndQuery(cb, pool, q);
}
VKAPI_ATTR void VKAPI_CALL TCmdResetQueryPool(VkCommandBuffer cb, VkQueryPool pool, uint32_t first,
                                              uint32_t count) {
  Stream* s = Tapped(cb);
  if (s) ++s->diag;
  if (Forward(s)) R.CmdResetQueryPool(cb, pool, first, count);
}
VKAPI_ATTR void VKAPI_CALL TCmdWriteTimestamp(VkCommandBuffer cb, VkPipelineStageFlagBits stage,
                                              VkQueryPool pool, uint32_t q) {
  Stream* s = Tapped(cb);
  if (s) ++s->diag;
  if (Forward(s)) R.CmdWriteTimestamp(cb, stage, pool, q);
}
VKAPI_ATTR void VKAPI_CALL TCmdCopyQueryPoolResults(VkCommandBuffer cb, VkQueryPool pool,
                                                    uint32_t first, uint32_t count, VkBuffer dst,
                                                    VkDeviceSize offset, VkDeviceSize stride,
                                                    VkQueryResultFlags flags) {
  Stream* s = Tapped(cb);
  if (s) ++s->diag;
  if (Forward(s)) R.CmdCopyQueryPoolResults(cb, pool, first, count, dst, offset, stride, flags);
}
VKAPI_ATTR void VKAPI_CALL TCmdWriteBufferMarkerAMD(VkCommandBuffer cb, VkPipelineStageFlagBits stage,
                                                    VkBuffer dst, VkDeviceSize offset,
                                                    uint32_t marker) {
  Stream* s = Tapped(cb);
  if (s) ++s->diag;
  if (Forward(s)) R.CmdWriteBufferMarkerAMD(cb, stage, dst, offset, marker);
}

}  // namespace

// ---- public API ----------------------------------------------------------------
bool InstallCmdTap(const TapSlots& s) {
  ReadSettings();
  const int mode = g_setting.load(std::memory_order_relaxed);
  if (mode <= 0 || g_installed) return g_installed;
#define TAP_WRAP(name)              \
  do {                              \
    if (s.name && *s.name) {        \
      R.name = *s.name;             \
      *s.name = T##name;            \
    }                               \
  } while (0)
  TAP_WRAP(BeginCommandBuffer);
  TAP_WRAP(EndCommandBuffer);
  TAP_WRAP(AllocateCommandBuffers);
  TAP_WRAP(ResetCommandPool);
  TAP_WRAP(DestroyCommandPool);
  TAP_WRAP(CmdBeginRendering);
  TAP_WRAP(CmdEndRendering);
  TAP_WRAP(CmdBeginRenderPass);
  TAP_WRAP(CmdEndRenderPass);
  TAP_WRAP(CmdBindPipeline);
  TAP_WRAP(CmdBindDescriptorSets);
  TAP_WRAP(CmdBindVertexBuffers);
  TAP_WRAP(CmdBindIndexBuffer);
  TAP_WRAP(CmdPushConstants);
  TAP_WRAP(CmdSetViewport);
  TAP_WRAP(CmdSetScissor);
  TAP_WRAP(CmdSetStencilCompareMask);
  TAP_WRAP(CmdSetStencilWriteMask);
  TAP_WRAP(CmdSetStencilReference);
  TAP_WRAP(CmdSetDepthBias);
  TAP_WRAP(CmdSetBlendConstants);
  TAP_WRAP(CmdDraw);
  TAP_WRAP(CmdDrawIndexed);
  TAP_WRAP(CmdClearAttachments);
  TAP_WRAP(CmdPipelineBarrier);
  TAP_WRAP(CmdCopyImage);
  TAP_WRAP(CmdBlitImage);
  TAP_WRAP(CmdResolveImage);
  TAP_WRAP(CmdClearColorImage);
  TAP_WRAP(CmdClearDepthStencilImage);
  TAP_WRAP(CmdCopyBufferToImage);
  TAP_WRAP(CmdCopyImageToBuffer);
  TAP_WRAP(CmdCopyBuffer);
  TAP_WRAP(CmdFillBuffer);
  TAP_WRAP(CmdDispatch);
  TAP_WRAP(CmdBeginQuery);
  TAP_WRAP(CmdEndQuery);
  TAP_WRAP(CmdResetQueryPool);
  TAP_WRAP(CmdWriteTimestamp);
  TAP_WRAP(CmdCopyQueryPoolResults);
  TAP_WRAP(CmdWriteBufferMarkerAMD);
  TAP_WRAP(CreateImage);
  TAP_WRAP(DestroyImage);
  TAP_WRAP(CreateImageView);
  TAP_WRAP(DestroyImageView);
  TAP_WRAP(CreateSampler);
  TAP_WRAP(DestroySampler);
  TAP_WRAP(CreateBuffer);
  TAP_WRAP(DestroyBuffer);
  TAP_WRAP(CreateBufferView);
  TAP_WRAP(DestroyBufferView);
  TAP_WRAP(AllocateMemory);
  TAP_WRAP(FreeMemory);
  TAP_WRAP(MapMemory);
  TAP_WRAP(UnmapMemory);
  TAP_WRAP(BindBufferMemory);
  TAP_WRAP(BindBufferMemory2);
  TAP_WRAP(GetBufferDeviceAddress);
  TAP_WRAP(CreateShaderModule);
  TAP_WRAP(DestroyShaderModule);
  TAP_WRAP(CreateGraphicsPipelines);
  TAP_WRAP(CreateComputePipelines);
  TAP_WRAP(DestroyPipeline);
  TAP_WRAP(CreatePipelineLayout);
  TAP_WRAP(DestroyPipelineLayout);
  TAP_WRAP(CreateDescriptorSetLayout);
  TAP_WRAP(DestroyDescriptorSetLayout);
  TAP_WRAP(AllocateDescriptorSets);
  TAP_WRAP(ResetDescriptorPool);
  TAP_WRAP(DestroyDescriptorPool);
  TAP_WRAP(UpdateDescriptorSets);
#undef TAP_WRAP
  g_installed = true;
  g_mode.store(mode, std::memory_order_relaxed);
  if (mode == 2) g_dump_left.store(g_dump_frames.load(std::memory_order_relaxed));
  UpdateLive();
  TLOG("cmd tap installed (outermost dfn wrapper, before stereo): mode %d (gta4_quest_cmd_tap / "
       "setprop debug.gta4.cmd_tap 0|1|2), dump %d frames, hash budget %llu MB/frame, range cap "
       "%llu KB, bank window %u",
       mode, g_dump_frames.load(), (unsigned long long)(g_hash_budget.load() >> 20),
       (unsigned long long)(g_range_cap.load() >> 10), g_bank_window.load());
  return true;
}

void NameImage(VkImage image, uint64_t a, uint64_t b) {
  if (!g_installed || !image) return;
  std::unique_lock<std::shared_mutex> lock(g.mutex);
  auto it = g.images.find(image);
  if (it == g.images.end()) return;
  it->second.named = true;
  it->second.name[0] = a;
  it->second.name[1] = b;
}
void NameBuffer(VkBuffer buffer, uint64_t a, uint64_t b) {
  if (!g_installed || !buffer) return;
  std::unique_lock<std::shared_mutex> lock(g.mutex);
  auto it = g.buffers.find(buffer);
  if (it == g.buffers.end()) return;
  it->second.named = true;
  it->second.name[0] = a;
  it->second.name[1] = b;
}
void SetImageResolver(IdentityResolver fn, void* user) {
  std::unique_lock<std::shared_mutex> lock(g.mutex);
  g.image_resolver = fn;
  g.image_resolver_user = user;
}
void SetBufferResolver(IdentityResolver fn, void* user) {
  std::unique_lock<std::shared_mutex> lock(g.mutex);
  g.buffer_resolver = fn;
  g.buffer_resolver_user = user;
}
void NoteBank(VkDeviceAddress address, uint32_t size) {
  if (!g_installed || !address) return;
  std::lock_guard<std::mutex> lock(g_bank_mutex);
  g_banks[address] = {size, g_present_gen.load(std::memory_order_relaxed)};
}
void RegisterBankIndexFields(VkPipelineLayout layout, uint32_t push_offset, uint32_t bank_size,
                             const TapIndexField* fields, uint32_t field_count) {
  if (!g_installed || !layout) return;
  std::unique_lock<std::shared_mutex> lock(g.mutex);
  auto it = g.layouts.find(layout);
  if (it == g.layouts.end()) return;
  LayoutInfo& li = it->second;
  IndexReg reg;
  reg.push_offset = push_offset;
  reg.bank_size = bank_size;
  if (fields && field_count) reg.fields.assign(fields, fields + field_count);
  auto& regs = li.index_regs;
  regs.erase(std::remove_if(regs.begin(), regs.end(),
                            [&](const IndexReg& r) { return r.push_offset == push_offset; }),
             regs.end());
  regs.push_back(std::move(reg));
  // Indexed sets / covered bindings from all registrations of the layout.
  li.indexed_sets = 0;
  for (uint64_t& b : li.indexed_bindings) b = 0;
  for (const IndexReg& r : regs) {
    for (const TapIndexField& f : r.fields) {
      if (f.set >= kMaxSets) continue;  // never unfolded (no bound state kept)
      li.indexed_sets |= 1u << f.set;
      if (f.binding < 64) li.indexed_bindings[f.set] |= 1ull << f.binding;
    }
  }
}
void NoteDrawTag(VkCommandBuffer cb, uint64_t tag) {
  if (Stream* s = Tapped(cb)) {
    s->has_tag = true;
    s->tag = tag;
  }
}
void CmdTapPresentLatch() {
  if (!g_installed) return;
  g_present_latch.store(true, std::memory_order_relaxed);
  const uint32_t gen = g_present_gen.fetch_add(1, std::memory_order_relaxed) + 1;
  Latch();
  // Expired bank notes (ring addresses are reused): bound the table.
  std::lock_guard<std::mutex> lock(g_bank_mutex);
  if (g_banks.size() > (1u << 16)) {
    for (auto it = g_banks.begin(); it != g_banks.end();)
      it = gen - it->second.gen > 2 ? g_banks.erase(it) : std::next(it);
  }
}
VkCommandBuffer CreateDetachedStream() {
  if (!g_installed) return VK_NULL_HANDLE;
  auto stream = std::make_unique<Stream>();
  Stream* s = stream.get();
  s->detached = true;
  s->active = true;
  s->serial = g_stream_serial.fetch_add(1, std::memory_order_relaxed);
  s->cb = reinterpret_cast<VkCommandBuffer>(s);  // never a driver handle
  ResetSegment(*s);
  {
    std::lock_guard<std::mutex> lock(g_streams_mutex);
    g_streams[s->cb] = std::move(stream);
  }
  g_detached.fetch_add(1, std::memory_order_relaxed);
  UpdateLive();
  g_stream_gen.fetch_add(1, std::memory_order_acq_rel);
  return s->cb;
}
void DestroyDetachedStream(VkCommandBuffer cb) {
  if (!cb) return;
  {
    std::lock_guard<std::mutex> lock(g_streams_mutex);
    auto it = g_streams.find(cb);
    if (it == g_streams.end() || !it->second->detached) return;
    g_streams.erase(it);
  }
  g_stream_gen.fetch_add(1, std::memory_order_acq_rel);
  g_detached.fetch_sub(1, std::memory_order_relaxed);
  UpdateLive();
}
void SliceBegin(VkCommandBuffer cb, VkCommandBuffer inherit_from) {
  Stream* s = Tapped(cb);
  if (!s) return;
  if (inherit_from) {
    Stream* from = Find(inherit_from);
    if (from && from != s) s->st = from->st;
  }
  s->slice = Acc{};
  s->slice_on = true;
  s->slice_budget_hits = s->budget_hits;
  s->slice_fallback = s->fallback;
  s->slice_unsized = s->unsized;
}
TapDigest SliceEnd(VkCommandBuffer cb) {
  Stream* s = Tapped(cb);
  if (!s || !s->slice_on) return TapDigest{};  // valid == false
  s->slice_on = false;
  TapDigest d = s->slice.Digest();
  d.valid = true;
  d.degraded = s->fallback - s->slice_fallback;
  d.unsized = s->unsized - s->slice_unsized;
  d.budget = s->budget_hits - s->slice_budget_hits;
  return d;
}
void CountSliceCompare(const TapDigest& a, const TapDigest& b) {
  // The decision is TapCompare (tap_compare.h, host-tested); same counts.
  const TapCompareResult r = TapCompare(a, b);
  if (r.skipped) {  // a side was not digested (mode 0, no slice open)
    g_cmp_skipped.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // Only the structure is comparable when a content hash fell back.
  if (r.l2s) g_cmp_l2s.fetch_add(1, std::memory_order_relaxed);
  if (r.degraded) {
    g_cmp_degraded.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  g_cmp.fetch_add(1, std::memory_order_relaxed);
  if (r.l1) g_cmp_l1.fetch_add(1, std::memory_order_relaxed);
  if (r.l2) g_cmp_l2.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace quest_oracle

#else  // !__ANDROID__: the tap is Quest-only.

namespace quest_oracle {
bool InstallCmdTap(const TapSlots&) { return false; }
void NameImage(VkImage, uint64_t, uint64_t) {}
void NameBuffer(VkBuffer, uint64_t, uint64_t) {}
void SetImageResolver(IdentityResolver, void*) {}
void SetBufferResolver(IdentityResolver, void*) {}
void NoteBank(VkDeviceAddress, uint32_t) {}
void RegisterBankIndexFields(VkPipelineLayout, uint32_t, uint32_t, const TapIndexField*, uint32_t) {}
void NoteDrawTag(VkCommandBuffer, uint64_t) {}
void CmdTapPresentLatch() {}
VkCommandBuffer CreateDetachedStream() { return VK_NULL_HANDLE; }
void DestroyDetachedStream(VkCommandBuffer) {}
void SliceBegin(VkCommandBuffer, VkCommandBuffer) {}
TapDigest SliceEnd(VkCommandBuffer) { return TapDigest{}; }
void CountSliceCompare(const TapDigest&, const TapDigest&) {}
}  // namespace quest_oracle

#endif
