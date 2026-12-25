// R7 v2 A-full earlier: the lean live path (gta4_quest_nd_runs_lean). Part of quest/deferred
// (included by nd_af_block.inc after nd_af_cpu.inc, inside rex::graphics::gta4_native); the bits
// and the std-only decisions are in nd_af_lean.h (host test nd_af_lean_tests.cpp). Default 0: every
// hook below is the earlier path (one global test). Users: nd_af_block.inc (feed facts),
// nd_af_runs.inc (O-R gate, look-ahead facts, prediction L_sh, worker), nd_af_member.inc (accept
// L_sh, bind deferral, issue stencil / push), graphics_system.cpp (the deferral scope in
// RecordIndexedPrimitive; BindNativeVertexBuffer, BindUboConstantBanks and the index-buffer bind
// honour NativeDrawStateCache::deferring()).
REXCVAR_DEFINE_UINT32(gta4_quest_nd_runs_lean, 511, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 A-full lean live path (bits; 0 = the earlier path): 1 O-R (live "
                      "frames) only on sampled frames (gta4_quest_nd_runs_or 0 = never) + no shared-bytes hash / "
                      "prediction L_sh writes otherwise, 2 one facts computation per command (feed + "
                      "look-ahead), 4 accept L_sh without the full shared fill, 8 worker family bit "
                      "first, 16 expected run members defer their binds (not emitted, not taped), 32 "
                      "issue stencil only where it changes, 64 head issue: the predicted "
                      "members are proven at the run head and drawn there, the record loop skips "
                      "them entirely (nd_af_head.inc). 63 = the bits, 127 = all; (nd_af_lite.inc): "
                      "128 worker lite (non-A-full-X draws without the ring lock, memoised run-key "
                      "hashes, records written straight from the banks), 256 recorder lite (memoised "
                      "facts hashes, the head proof reuses the look-ahead's LOD bias bits and a "
                      "persistent L_sh scratch); 511 = all")
    .range(0, 511)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// a8f (nd_af_head.h "head-issue consolidation"): N > 0 = a fragmented run issued at its head declines its head at most
// every N frames (and <= 4 heads per frame) so the planner consolidates it; 0 = off (today). Latched per recorded
// frame in NdAfBlockLatch (nd_af_block.inc); needs bit 64 above.
REXCVAR_DEFINE_UINT32(gta4_quest_af_consolidate, 0, "GTA IV/Graphics/Native Renderer",
                      "a8f A-full head-issue consolidation (lean bit 64): N > 0 = a run whose last head issue was "
                      "fragmented (block segments > 1 + n/8) declines its head (the earlier path, members fed) at most "
                      "every N frames, <= 4 heads per frame, and the planner consolidates it into one block (exact); "
                      "0 = off (today). af-head line tail consol=.. when non-zero")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
uint32_t g_nd_af_lean = 0;               // recorder thread, latched in NdAfRunsLatch
uint32_t g_nd_af_consol = 0;             // a8f: gta4_quest_af_consolidate, recorder thread, latched in NdAfBlockLatch
std::atomic<uint32_t> g_nd_af_lean_w{0};  // the render worker's copy (bit 8)

// Bit 2: the facts of command i of current_frame_ under one target (the feed and the look-ahead
// compute the same thing: NdFactsOf, isolated |= the target's temporal shader, NdSharedRest's key
// for A-full X draws; `bytes`: the shared BYTES rest too, only O-R reads it).
struct NdAfFact {
  bool bytes = false;
  NdDrawFacts f{};
  uint64_t bytes_rest = 0;
  // Bit 256 (nd_af_lite.inc): the observe-mode key's sampler LOD bias bits (NdSharedRest) and
  // the gta4_quest_compact_shared_key mode they were built under (it selects the bias formula);
  // lod_ok = captured.
  bool lod_ok = false;
  uint32_t lod_compact = 0;
  std::array<uint32_t, kTextureStageCount> lod{};
};
NdAfEpochCache<NdAfFact> g_nd_af_facts;  // recorder thread

// The target signature the facts depend on (nd_af_runs.inc + the fields BuildSharedConstantKey also
// reads: temporal jitter (material LOD bias) and the reflection family (water flag)).
template <typename Target>
uint64_t NdAfTargetSig(const Target& target, bool lean) {
  uint64_t sig = NdMix(0xFAC7, uint64_t(target.width) << 32 | target.height);
  sig = NdMix(sig, uint64_t(target.logical_width) << 32 | target.logical_height);
  sig = NdMix(sig, uint64_t(target.samples) << 8 | uint64_t(target.temporal_shader) << 1 |
                       uint64_t(target.is_reflection));
  sig = NdMix(sig, target.color_attachment_mask);
  if (lean) sig = NdMix(sig, uint64_t(target.temporal_jitter) << 8 | uint64_t(target.reflection.family));
  return sig;
}

// Bit 4: the L_sh registers of a member's NativeSharedConstants -- registers 0..32 (bytes
// 0x000..0x20F: the four texture index arrays, the sampler indices, descriptor_padding) and 47..53
// (0x2F0..0x35F: sampler_lod_bias + its padding), nd_masks.inc kNdLshMask -- written exactly as
// FillNativeSharedConstants writes them (graphics_system.cpp: the arrays from the command, the
// biases from the key) into zeroed storage; every other byte stays zero (NdAfWriteSlots copies only
// the registers of L, and L's shared registers lie inside kNdLshMask).
static_assert(kNdLshMask == (((1ull << 33) - 1) | (0x7Full << 47)));
static_assert(offsetof(NativeSharedConstants, texture_2d_indices) == 0x000);
static_assert(offsetof(NativeSharedConstants, descriptor_padding) == 0x208);
static_assert(offsetof(NativeSharedConstants, booleans) == 33 * 16);
static_assert(offsetof(NativeSharedConstants, sampler_lod_bias) == 47 * 16);
static_assert(offsetof(NativeSharedConstants, sampler_lod_bias_padding) == 0x358);
static_assert(offsetof(NativeSharedConstants, color_output) == 54 * 16);
template <typename Key, typename Command>
void NdAfLshBytes(const Key& key, const Command& command, uint8_t* out) {
  alignas(NativeSharedConstants) unsigned char storage[sizeof(NativeSharedConstants)];
  std::memset(storage, 0, sizeof(storage));
  auto* block = new (storage) NativeSharedConstants{};
  for (uint32_t stage = 0; stage < kShaderTextureCount; ++stage) {  // FillNativeSharedConstants' loop
    block->texture_2d_indices[stage] = command.texture_descriptor_indices[stage];
    block->texture_2d_array_indices[stage] = command.texture_descriptor_indices[stage];
    block->texture_3d_indices[stage] = command.texture_descriptor_indices[stage];
    block->texture_cube_indices[stage] = command.texture_descriptor_indices[stage];
    block->sampler_indices[stage] = command.sampler_descriptor_indices[stage];
    block->sampler_lod_bias[stage] = std::bit_cast<float>(key.sampler_lod_bias_bits[stage]);
  }
  std::memcpy(out, storage, sizeof(storage));
  block->~NativeSharedConstants();
}

// Bit 32: the stencil calls of NdAfStencilCalls on `command_buffer`; returns how many were made.
template <typename Dfn>
uint32_t NdAfEmitStencil(const Dfn& dfn, VkCommandBuffer command_buffer,
                         const std::optional<std::array<uint32_t, 6>>& bound,
                         const std::array<uint32_t, 6>& want, bool lean) {
  std::array<NdAfStencilCall, 6> calls{};
  const uint32_t n = NdAfStencilCalls(bound, want, lean, calls);
  for (uint32_t i = 0; i < n; ++i) {
    const VkStencilFaceFlags faces = calls[i].faces == 3 ? VK_STENCIL_FACE_FRONT_AND_BACK
                                     : calls[i].faces == 1 ? VK_STENCIL_FACE_FRONT_BIT
                                                           : VK_STENCIL_FACE_BACK_BIT;
    if (calls[i].kind == 0) dfn.vkCmdSetStencilReference(command_buffer, faces, calls[i].value);
    else if (calls[i].kind == 1) dfn.vkCmdSetStencilCompareMask(command_buffer, faces, calls[i].value);
    else dfn.vkCmdSetStencilWriteMask(command_buffer, faces, calls[i].value);
  }
  return n;
}
}  // namespace
