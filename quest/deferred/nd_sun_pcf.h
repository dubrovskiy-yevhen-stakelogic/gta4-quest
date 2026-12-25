#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

namespace quest_sun {
// The two stock sun shaders use exactly one scalar sin/cos pair to rotate
// the four shadow comparisons by a screen-space hash. In stereo even the
// two views of one world point pick different patterns. Keep the guest's
// cascade, reference, weights and taps, with a fixed diagonal footprint
// (~1.35 texels per axis for the outer tap on the 1280 atlas).
inline bool StablePcf(std::vector<uint32_t>& w, uint64_t hash) {
  if ((hash != 0x7B14CAC2A31D4199ull && hash != 0xFF4B1BA4B364BCD3ull) ||
      w.size() < 6 || w[0] != 0x07230203u || !w[3] || w[3] >= 0x3fffffu) return false;
  size_t fn = 0, pair[2] = {};
  uint32_t glsl = 0, fp = 0;
  for (size_t i = 5; i < w.size();) {
    const size_t n = w[i] >> 16;
    if (!n || n > w.size() - i) return false;
    const unsigned op = w[i] & 65535u;
    if (op == 11 && n == 6 && !std::memcmp(&w[i + 2], "GLSL.std.450", 13)) glsl = w[i + 1];
    if (op == 22 && n == 3 && w[i + 2] == 32) fp = w[i + 1];
    if (op == 54 && !fn) fn = i;
    if (op == 12 && n >= 5 && glsl && w[i + 3] == glsl && (w[i + 4] == 13 || w[i + 4] == 14)) {
      auto& pos = pair[w[i + 4] - 13];
      if (pos || !fn || n != 6 || !fp || w[i + 1] != fp) return false;
      pos = i;
    }
    i += n;
  }
  if (!pair[0] || !pair[1]) return false;
  const uint32_t k = w[3]++;
  for (size_t i : pair) {
    w[i] = (4u << 16) | 83u; // OpCopyObject, preserve result id
    w[i + 3] = k;
    w[i + 4] = w[i + 5] = 1u << 16; // OpNop
  }
  w.insert(w.begin() + fn, {(4u << 16) | 43u, fp, k, 0x3ee66666u}); // 0.45f
  return true;
}
}  // namespace quest_sun
