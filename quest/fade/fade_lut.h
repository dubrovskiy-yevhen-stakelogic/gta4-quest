// SHORT FADE: the distance fade of buildings and props.
//
// The title crosses its HD / LOD models over the last 20 m of a model's distance through a dot pattern (entity +99 =
// 0..255; the draw call at vtable +136 turns it into the pattern). A player who stands still inside those 20 m looks at a
// house or a fence made of dots for as long as they stand (a house seen from the terrace, the docks fence). The fade
// value handed to the draw is made steeper: out = 255 - (255 - in) * k, so the child appears and its parent leaves
// within 1/k of the way, both at the middle of the band where the other model still covers - no hole. A model with
// neither a parent (e+76) nor children (e+97) - fences, lamps, crates - has nothing that covers for it: it stays whole
// through the band to the very end of its distance instead (out = in * k), so nothing disappears earlier than in the
// stock game. Scan logic (the stored +99) is untouched. Vehicles, peds and everything else keep the stock fade. A table
// by entity type (e+40 bits 22..25: 1 building, 2 vehicle, 3 ped, 4 object, 5 dummy; + 16 for a model that stands
// alone): no branch at the call.
#pragma once
#include <cstdint>

namespace quest_fade {
inline constexpr int kDefault = 32;
inline constexpr bool Shortened(uint32_t type) { return type == 1 || type == 4 || type == 5; }
inline constexpr uint8_t Steeper(uint32_t in, int k) {
  const int out = 255 - int(255 - in) * k;
  return uint8_t(out < 0 ? 0 : out);
}
inline constexpr uint8_t Longer(uint32_t in, int k) { return uint8_t(in * uint32_t(k) > 255u ? 255u : in * uint32_t(k)); }
// debug.gta4.fade_k: 1..64 (1 = the stock fade); unset / malformed = the default
inline constexpr int FromProp(const char* s) {
  int v = 0, n = 0;
  for (; s && s[n] >= '0' && s[n] <= '9' && n < 3; ++n) v = v * 10 + (s[n] - '0');
  return n && !s[n] && v >= 1 && v <= 64 ? v : kDefault;
}
inline void Fill(uint8_t (&lut)[32][256], int k) {
  for (uint32_t row = 0; row < 32; ++row)
    for (uint32_t a = 0; a < 256; ++a)
      lut[row][a] = !Shortened(row & 15) ? uint8_t(a) : row & 16 ? Longer(a, k) : Steeper(a, k);
}
}  // namespace quest_fade
