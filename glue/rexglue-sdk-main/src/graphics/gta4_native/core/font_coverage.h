#pragma once
#include "font_atlas.h"
#include <bit>

namespace rex::graphics::gta4_native::core {
// All levels share one allocation. Downsample the previous level, including
// its rounding, so the packed representation is byte identical to the old
// per-level coverage images. The GPU upload never sees a new filter or pitch.
inline std::vector<uint8_t> PackedFontCoverage(std::span<const uint8_t> alpha,
                                                uint32_t extent, uint32_t levels) {
  if (!extent || !std::has_single_bit(extent) || extent > kFontAtlasExtent ||
      !levels || levels > std::bit_width(extent) || alpha.size() != size_t(extent) * extent)
    return {};
  size_t bytes = 0;
  for (uint32_t i = 0; i < levels; ++i) bytes += size_t(extent >> i) * (extent >> i);
  std::vector<uint8_t> result;
  result.reserve(bytes);
  result.insert(result.end(), alpha.begin(), alpha.end());
  result.resize(bytes);
  size_t offset = 0;
  for (uint32_t level = 1; level < levels; ++level) {
    const auto* input = result.data() + offset;
    offset += size_t(extent) * extent;
    auto* output = result.data() + offset;
    const uint32_t next = extent >> 1;
    for (uint32_t y = 0; y < next; ++y) {
      const auto* row = input + size_t(2 * y) * extent;
      for (uint32_t x = 0; x < next; ++x) {
        const uint32_t a = x * 2;
        const uint32_t sum = uint32_t(row[a]) + row[a + 1] + row[a + extent] + row[a + extent + 1];
        output[size_t(y) * next + x] = uint8_t((sum + 2) / 4);
      }
    }
    extent = next;
  }
  return result;
}
}  // namespace rex::graphics::gta4_native::core
