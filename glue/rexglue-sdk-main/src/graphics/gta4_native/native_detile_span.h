#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rex::graphics::gta4_native {

// Single capture only. Packed levels often use different x/y origins in
// one tile. Each dispatch has its own output and can read the same raw
// bytes. The newest span is always at the end of the staging vector.
class NativeDetileSpan {
 public:
  // Capacity hint only. SetupMemoryInfo counts full tiled levels after
  // the base, excluding the packed tail (or counting only visible rows
  // of the last unpacked level). For a complete square/2:1 chain the
  // tail occupies one tile. Append remains the authority on actual
  // offsets and lengths, even if a capacity hint is inaccurate.
  static size_t TiledCapacity(size_t base, uint32_t mip_bytes, uint32_t block,
                              uint32_t w, uint32_t h, uint32_t last, bool packed) {
    if (!w || !h || (w & (w-1)) || (h & (h-1)) || w > 8192 || h > 8192 ||
        w > 2*h || h > 2*w || !last || last > 13 || (w>>last)>16 || (h>>last)>16 ||
        (block!=4 && block!=8 && block!=16)) return 0;
    const size_t tile = 1024u * block;
    constexpr size_t cap = 8u << 20;
    if (!base || base>cap || base%tile || mip_bytes>cap || (!packed && !mip_bytes) ||
        (packed && mip_bytes%tile)) return 0;
    const size_t tail = packed ? mip_bytes + tile : (mip_bytes + tile-1) & ~(tile-1);
    return base+tail <= cap ? base+tail : 0;
  }

  // Within one 8x8 cell the 2D tiled offset is monotone along
  // either axis: the bank and half-tile bits are constant and the
  // remaining coordinate bits retain their order. This is NOT true
  // across cell boundaries. Keep the entire prefix to the largest
  // corner, so every shader address remains relative to the tile base.
  template<class Offset>
  static size_t TilePrefix(size_t full, uint32_t x, uint32_t y,
                           uint32_t w, uint32_t h, uint32_t pitch,
                           uint32_t lg, Offset offset) {
    if (lg<2 || lg>4 || full!=(size_t(1024)<<lg) || !pitch || pitch>32 ||
        x>=32 || y>=32 || !w || !h || w>32-x || h>32-y ||
        (w==32 && h==32)) return full;
    size_t end=0;
    for (uint32_t j=y; j<y+h; j=(j|7u)+1) {
      const auto bottom=(j|7u)<y+h ? (j|7u) : y+h-1;
      for (uint32_t i=x; i<x+w; i=(i|7u)+1) {
        const auto right=(i|7u)<x+w ? (i|7u) : x+w-1;
        const size_t off=size_t(offset(right,bottom,pitch,lg));
        if (off>full-(size_t(1)<<lg)) return full;
        const size_t last=off+(size_t(1)<<lg);
        if (last>end) end=last;
      }
    }
    return (end+15u)&~size_t(15);
  }

  size_t Append(std::vector<uint8_t>& bytes, const uint8_t* src, size_t size,
                bool packed) {
    if (packed && src == source_) {
      const size_t have = bytes.size() - offset_;
      if (size > have) bytes.insert(bytes.end(), src + have, src + size);
    } else {
      offset_ = (bytes.size() + 15u) & ~size_t(15);
      if (bytes.size() != offset_) bytes.resize(offset_, 0);
      bytes.insert(bytes.end(), src, src + size);
      source_ = packed ? src : nullptr;
    }
    return offset_;
  }

 private:
  const uint8_t* source_ = nullptr;
  size_t offset_ = 0;
};

}  // namespace rex::graphics::gta4_native
