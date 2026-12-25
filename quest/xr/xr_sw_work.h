#pragma once
#include <cstddef>
#include <cstdint>

namespace quest_sw_work {
// sub_821F6680: the foreground append is in the parent. Its optional
// shadow (+44, lr 6824) precedes eight outline copies (+52, lr below).
// Keep the lower right edge (696C) on the opaque, separately placed
// help panel. No other text, icons, or unknown callers are filtered.
inline bool ExtraEdge(bool auto_sw, bool help_panel, uint32_t lr) {
  if (!auto_sw || !help_panel) return false;
  switch (lr) {
    case 0x821F6934u: case 0x821F6950u: case 0x821F6988u:
    case 0x821F69A4u: case 0x821F69C0u: case 0x821F69DCu: case 0x821F69F8u:
      return true;
    default: return false;
  }
}

// A11 only: markers after a resolve are still executed. EndRendering
// precedes this check, so the diagnostic stencil clear cannot fire.
// Never extend an armed E redirect or cross real work.
template <typename Marker>
inline bool FinalResolve(size_t index, size_t count, bool allow_markers, Marker marker) {
  if (index >= count) return false;
  if (index + 1 == count) return true;
  if (!allow_markers || count - index > 5) return false;
  for (size_t i = index + 1; i < count; ++i) if (!marker(i)) return false;
  return true;
}
}  // namespace quest_sw_work
