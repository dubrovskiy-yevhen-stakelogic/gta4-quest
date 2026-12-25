#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rex::graphics::gta4_native {

// Same addresses and per-word endian conversion as texture_detile_cs.glsl.
// Input is the owned capture, never an address in the running title. Reject
// ambiguous jobs as a whole and leave the original GPU upload path available.
inline constexpr size_t kSmallTextureBlocks = 16384;
inline constexpr size_t kSceneTextureBlocks = 32768;
inline bool CanOfferTextureBlocks(size_t size, size_t raw, size_t jobs, bool scene) {
  return size && raw <= 65536 && jobs &&
         (size <= kSmallTextureBlocks || (scene && jobs >= 4 && size <= kSceneTextureBlocks));
}

struct PreparedBlocks {
  std::vector<uint8_t> data;
  size_t bytes = 0;
};

template <class Texture, class Tiled, class Swap>
bool PrepareTextureBlocks(const Texture& src, PreparedBlocks& out, Tiled tiled, Swap swap) {
  const size_t size = src.converted_payload_size;
  if (!CanOfferTextureBlocks(size, src.payload.size(), src.detile_jobs.size(), true)) return false;
  out.data.resize(size);
  for (const auto& job : src.detile_jobs) {
    const uint32_t lg = job.flags >> 8;
    if (job.depth != 1 || (job.flags & 2) || lg < 2 || lg > 4 ||
        !job.block_width || !job.block_height || job.block_width > 512 || job.block_height > 512 ||
        job.packed_x > 512 || job.packed_y > 512 || !job.pitch_h || job.pitch_h > 8192 ||
        job.destination_pitch < job.block_width || job.destination_offset > size ||
        job.raw_offset > src.payload.size()) return false;
    const size_t block = 1u << lg;
    const size_t span = (size_t(job.block_height - 1) * job.destination_pitch + job.block_width) * block;
    if (span > size - job.destination_offset) return false;
    const size_t available = src.payload.size() - job.raw_offset;
    const uint32_t endian = (job.flags >> 4) & 3u;
    for (uint32_t y = 0; y < job.block_height; ++y) {
      const uint32_t sy = y + job.packed_y;
      auto* dst = out.data.data() + job.destination_offset + size_t(y) * job.destination_pitch * block;
      if (!(job.flags & 1u)) {
        const size_t offset = (size_t(sy) * job.pitch_h + job.packed_x) * block;
        const size_t length = size_t(job.block_width) * block;
        if (offset > available || length > available - offset) return false;
        swap(endian, dst, src.payload.data() + job.raw_offset + offset, length);
        continue;
      }
      for (uint32_t x = 0; x < job.block_width; ++x) {
        const size_t offset = size_t(tiled(x + job.packed_x, sy, job.pitch_h, lg));
        if (offset > available || block > available - offset) return false;
        swap(endian, dst + x * block, src.payload.data() + job.raw_offset + offset, block);
      }
    }
  }
  out.bytes = size;
  return true;
}
}  // namespace rex::graphics::gta4_native
