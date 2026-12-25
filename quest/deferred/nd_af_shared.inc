// R7 v2 A-full, item 6 of the link: the shared rest. Included by nd_census.inc (inside
// namespace rex::graphics::gta4_native, after graphics_system.cpp's
// FillNativeSharedConstants). CPU only, records nothing.
//
// A-full members share the head's shared block (binding 2) except the registers of L_sh (the
// texture / sampler index arrays and the LOD biases, copied per member into the record). So a
// member continues the run only when everything else in its shared block equals the head's:
//  * rest (the spec's NdSharedRest): XXH3 of the shared key (BuildSharedConstantKey, observe
//    mode: no counter, log or buffer) with texture_descriptor_indices,
//    sampler_descriptor_indices and sampler_lod_bias_bits zeroed. The block's bytes are a
//    function of that key and of fields `core` covers, so an equal rest gives equal bytes
//    outside the three arrays (a sufficient condition; it also compares versions/epochs);
//  * bytes rest (*bytes_rest, census key afull_xb): XXH3 of the block itself
//    (FillNativeSharedConstants, the bytes BindCommonDrawState uploads) with bytes [0x000,
//    0x208) (2d / 2d_array / 3d / cube indices, sampler indices, padding) and [0x2F0, 0x358)
//    (LOD bias + padding) zeroed: the exact condition, what O-R checks.
// Both are never 0 (bit 0 set); 0 = unknown (no state, no device): the link fails.
// Cost ~1-3 us per call (key build + 1.25 KiB fill + two hashes): census / probe frames only.

namespace {
constexpr size_t kNdShIndexEnd = 0x208, kNdShBiasBegin = 0x2F0, kNdShBiasEnd = 0x358;
static_assert(offsetof(NativeSharedConstants, sampler_indices) + sizeof(uint32_t) * kShaderTextureCount <=
              kNdShIndexEnd);
static_assert(offsetof(NativeSharedConstants, booleans) == kNdShIndexEnd + 8);
static_assert(offsetof(NativeSharedConstants, sampler_lod_bias) == kNdShBiasBegin &&
              offsetof(NativeSharedConstants, sampler_lod_bias) + sizeof(float) * kShaderTextureCount <=
                  kNdShBiasEnd &&
              kNdShBiasEnd <= offsetof(NativeSharedConstants, color_output));
}  // namespace

// (gta4_quest_nd_runs_lean bit 256, nd_af_lite.h): `lod_bias_bits` (optional) receives the
// observe-mode key's sampler LOD bias bits (kShaderTextureCount words) -- the only key field the
// L_sh registers take from the key (nd_af_lean.inc NdAfLshBytes) -- before the rest zeroes them.
uint64_t Gta4NativeGraphicsSystem::NdSharedRest(const NativeCommand& command,
                                                const NativeRenderingTarget& target,
                                                uint64_t* bytes_rest, uint32_t* lod_bias_bits) {
  if (bytes_rest) *bytes_rest = 0;
  if (!command.pipeline_state || !command.shader_state || !provider_) return 0;
  NativeSharedConstantSemanticKey key{};
  bool compact = false;
  if (!BuildSharedConstantKey(command, target, target.width, target.height, target.logical_width,
                              target.logical_height, target.samples,
                              REXCVAR_GET(gta4_quest_compact_shared_key), true, key, compact))
    return 0;
  if (bytes_rest) {
    // Zeroed storage first: the hash must not see indeterminate padding.
    alignas(NativeSharedConstants) unsigned char storage[sizeof(NativeSharedConstants)];
    std::memset(storage, 0, sizeof(storage));
    auto* block = new (storage) NativeSharedConstants{};
    FillNativeSharedConstants(key, command, target.width, target.height, target.logical_width,
                              target.logical_height, target.samples, *block);
    std::memset(storage, 0, kNdShIndexEnd);
    std::memset(storage + kNdShBiasBegin, 0, kNdShBiasEnd - kNdShBiasBegin);
    *bytes_rest = XXH3_64bits(storage, sizeof(storage)) | 1u;
    block->~NativeSharedConstants();
  }
  if (lod_bias_bits) {
    static_assert(std::tuple_size_v<decltype(key.sampler_lod_bias_bits)> == kShaderTextureCount);
    std::memcpy(lod_bias_bits, key.sampler_lod_bias_bits.data(), sizeof(uint32_t) * kShaderTextureCount);
  }
  key.texture_descriptor_indices = {};
  key.sampler_descriptor_indices = {};
  key.sampler_lod_bias_bits = {};
  const auto words = NativeSharedKeyWords(key);
  return XXH3_64bits(words.data(), sizeof(words)) | 1u;
}
