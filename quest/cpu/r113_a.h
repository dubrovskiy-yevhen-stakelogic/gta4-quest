// The std-only parts of R6 (the command pool's prefetch plan) and R8 (the shared-constant memo). Renderer glue:
// quest/cpu/r113_a.inc. Host test: quest/cpu/tests/r113_a_tests.cpp (bash quest/cpu/tests/run_r113_a_tests.sh).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace quest_r113a {

// ---- R6: the allocator's prefetch of the next free slot (NativeCommandPool, SetQuestPrefetch) -----------
// fn(offset) per PRFM in issue order; returns their number. mode 0: every line from the slot start (the
// slot header -- `constructed`, after the object -- comes last); 1: the header's line first, then every
// line; 2: the header's line first, then the lines of [0, hot_bytes) only.
template <typename Fn>
uint32_t PoolPrefetchPlan(uint32_t mode, size_t slot_bytes, size_t header_offset, size_t hot_bytes, Fn&& fn) {
  uint32_t n = 0;
  if (mode) {
    fn(header_offset);
    ++n;
  }
  size_t end = slot_bytes;
  if (mode == 2) end = hot_bytes < slot_bytes ? hot_bytes : slot_bytes;
  for (size_t offset = 0; offset < end; offset += 64) {
    fn(offset);
    ++n;
  }
  return n;
}

// ---- R8: the shared-constant memo (BindCommonDrawState) -------------------------------------------------
// Every input BuildSharedConstantKey reads, plus the context ResolveSharedIdentity resolves in (arena slot and
// generation), as plain words: values, or the identity (address) of an object that is immutable while the
// recorded frame's commands pin it (the pipeline-state snapshot, the texture resources). Equal inputs within
// one recorded frame => an equal shared key => the same identity in the same arena generation => the same
// reservation (identities are inserted once per generation; a reservation never moves inside it). The memo is
// cleared every recorded frame (pointers are compared only while both draws' pins hold them).
struct R8Inputs {
  static constexpr uint32_t kMaxStages = 8;  // more bias stages: not memoized (bypass)
  // 64-bit words
  uint64_t generation = 0;        // the arena's quest_compact_generation
  uint64_t binding_id = 0;        // quest_binding_id (compact key: equal ids carry equal index arrays)
  uint64_t image_epoch = 0, sampler_epoch = 0, cached_epoch = 0;
  uint64_t env_hash = 0, env_sequence = 0;
  uint64_t tone_lut_address = 0, cloud_address = 0;
  uint64_t pipeline_state = 0;    // the snapshot (immutable): render-target addresses, VS / PS objects
  uint64_t boolean_epoch = 0, boolean_revision = 0;
  uint64_t ps_hash = 0;           // the PS object's hash (fusion sky / edge-blur composite tests)
  uint64_t binding_floor = 0;     // quest_binding_id_floor_ (the compact-key decision)
  std::array<uint64_t, kMaxStages> textures{};  // per bias stage (increasing): the texture resource
  // 32-bit words (an even number: no padding)
  uint32_t slot = 0, compact_mode = 0, backend = 0, flags = 0;
  uint32_t width = 0, height = 0, logical_width = 0, logical_height = 0, samples = 0;
  uint32_t color_attachment_mask = 0, cloud_width = 0, cloud_height = 0;
  uint32_t lod_bias_cvar_bits = 0, composite_filter = 0;
  uint32_t render_width = 0, render_height = 0, output_width = 0, output_height = 0;  // temporal extents
  uint32_t vertex_booleans = 0, pixel_booleans = 0, vs_mask = 0, ps_mask = 0, used_mask = 0, bias_stages = 0;
  uint32_t device = 0, descriptor_copy = 0, descriptor_page = 0;
  std::array<uint32_t, 6> viewport{};
  uint32_t alpha_reference_bits = 0, alpha_to_mask = 0;
  std::array<uint32_t, 4> clip_bits{};
  uint32_t clip_enable = 0, composite_mode = 0, split_postfx_applied = 0, stage_count = 0;
  std::array<uint32_t, kMaxStages> lod_bias{};  // per bias stage: the fetch constant's lod_bias field
  uint32_t pad = 0;
};
// flags
enum R8Flag : uint32_t {
  kR8TemporalJitter = 1u << 0,
  kR8Reflection = 1u << 1,
  kR8WaterReflection = 1u << 2,
  kR8Modern = 1u << 3,
  kR8EnvPresent = 1u << 4,
  kR8CloudReady = 1u << 5,
  kR8ToneLutBuffer = 1u << 6,
  kR8SampledStageBiases = 1u << 7,
  kR8HasPipeline = 1u << 8,
  kR8HasVs = 1u << 9,
  kR8HasPs = 1u << 10,
};
static_assert(std::is_trivially_copyable_v<R8Inputs>);
static_assert(std::has_unique_object_representations_v<R8Inputs>, "R8Inputs must have no padding (memcmp)");
inline constexpr uint32_t kR8Words = uint32_t(sizeof(R8Inputs) / 4);

inline bool R8Equal(const R8Inputs& a, const R8Inputs& b) { return std::memcmp(&a, &b, sizeof(R8Inputs)) == 0; }

// Table index: a mix of the words that vary most between draws (the comparison is over all of them).
inline uint32_t R8Index(const R8Inputs& in, uint32_t mask) {
  uint64_t h = in.binding_id * 0x9E3779B97F4A7C15ull;
  h ^= (in.pipeline_state >> 4) * 0xC2B2AE3D27D4EB4Full;
  h ^= (uint64_t(in.viewport[0]) << 32 | in.viewport[1]) * 0x165667B19E3779F9ull;
  h ^= (uint64_t(in.viewport[2]) << 32 | in.viewport[3]) * 0x27D4EB2F165667C5ull;
  h ^= (in.env_sequence ^ in.env_hash ^ (uint64_t(in.descriptor_page) << 40)) * 0x94D049BB133111EBull;
  h ^= h >> 29;
  h *= 0xBF58476D1CE4E5B9ull;
  h ^= h >> 32;
  return uint32_t(h) & mask;
}

// Direct-mapped memo: inputs -> the shared block's allocation. An entry is live only in the epoch it was
// stored in (the recorder starts a new epoch every recorded frame: R113ALatch).
template <typename Alloc, uint32_t kEntries = 256>
struct R8Table {
  static_assert((kEntries & (kEntries - 1)) == 0);
  struct Entry {
    R8Inputs in{};
    Alloc alloc{};
    uint64_t epoch = 0;
  };
  std::array<Entry, kEntries> entries{};
  uint64_t epoch = 1;
  void NewEpoch() { ++epoch; }
  const Alloc* Find(const R8Inputs& in) const {
    const Entry& e = entries[R8Index(in, kEntries - 1)];
    return e.epoch == epoch && R8Equal(e.in, in) ? &e.alloc : nullptr;
  }
  void Store(const R8Inputs& in, const Alloc& alloc) {
    Entry& e = entries[R8Index(in, kEntries - 1)];
    e.in = in;
    e.alloc = alloc;
    e.epoch = epoch;
  }
};

// Negative control of check 2: the inputs with one 32-bit word changed (word index rotating over all words)
// must not find the entry stored for the original.
inline R8Inputs R8Mutated(const R8Inputs& in, uint32_t word) {
  R8Inputs out = in;
  uint32_t w = 0;
  std::memcpy(&w, reinterpret_cast<const uint8_t*>(&out) + size_t(word % kR8Words) * 4, 4);
  w ^= 0x00010001u;
  std::memcpy(reinterpret_cast<uint8_t*>(&out) + size_t(word % kR8Words) * 4, &w, 4);
  return out;
}

}  // namespace quest_r113a
