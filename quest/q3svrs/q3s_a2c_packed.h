#pragma once
#include "q3s_a2c_coarse.h"
#include <zstd.h>
#include <utility>

namespace q3svrs {
// Keep an owning compressed copy, never a pointer into the registration
// scratch space. The create callback has the same lifetime as the device.
// A poor compression ratio or an error uses the original eager path.
template <class Handle>
struct PackTwin {
  template <class Create>
  PendingTwin<Handle> operator()(const std::vector<uint32_t>& words, Create create) const {
    const size_t count = words.size(), bytes = count * sizeof(uint32_t);
    if (!bytes) return {};
    std::vector<uint8_t> tmp(ZSTD_compressBound(bytes));
    const size_t n = ZSTD_compress(tmp.data(), tmp.size(), words.data(), bytes, 1);
    if (ZSTD_isError(n) || n >= bytes * 3 / 4) return {};
    std::vector<uint8_t> compressed(tmp.begin(), tmp.begin() + n);
    return {n, [data = std::move(compressed), count, create = std::move(create)]() -> Handle {
      std::vector<uint32_t> restored(count);
      const size_t expected = count * sizeof(uint32_t);
      const size_t got = ZSTD_decompress(restored.data(), expected, data.data(), data.size());
      if (ZSTD_isError(got) || got != expected) return {};
      return create(restored);
    }};
  }
};
}  // namespace q3svrs
