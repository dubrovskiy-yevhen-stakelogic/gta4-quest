// Clean picture under the panels. The game lays the help text and the minimap into capture boxes; both eyes draw them at
// the same place. The headset shows them on panels, so neither eye picture may contain them.
//
// Before the first interface draw of a frame the renderer saves the boxes of both finished eye pictures into a small
// patch image and paints the boxes black (quest_stereo::HudCleanRecord). When the finished frame is copied into the
// ring, the right eye's boxes (text / map on black) go into the slot's own small image, the source of the panels, and
// each saved picture goes back into its eye. No other part of the picture is repeated, the panels never show the scene.
//
// This header is the pure part: the atlas layout of the patch images and the choice of the parts of a frame.
#pragma once

#include <cstdint>

namespace quest_hud_clean {

struct Rect {
  int32_t x = 0, y = 0, w = 0, h = 0;
  bool operator==(const Rect& o) const { return x == o.x && y == o.y && w == o.w && h == o.h; }
};

enum Part : int { kHelp = 0, kRadar = 1, kParts = 2 };

// The atlas: the help box on top, the minimap box below it.
constexpr int32_t kAtlasW = 640, kAtlasH = 592;
constexpr Rect kCell[kParts] = {{0, 0, 640, 240}, {0, 240, 640, 352}};
// A patch image holds one atlas per eye, the right one on top.
enum Half : int { kRight = 0, kLeft = 1, kHalves = 2 };
constexpr int32_t kPatchH = kHalves * kAtlasH;
// Patch images: one per recorded frame, reused in turn. A frame waits at most for the ring (6 slots) before its copy.
constexpr int kPatches = 8;

// What one frame has in its patch: `mask` bit = part, `box` in frame pixels.
struct Frame {
  uint8_t mask = 0;
  int8_t patch = -1;
  Rect box[kParts];
  bool Has(int part) const { return patch >= 0 && part >= 0 && part < kParts && (mask >> part & 1) != 0; }
};

// The part's place in the atlas (the box's size at the cell's corner).
inline Rect AtlasRect(int part, const Rect& box) { return {kCell[part].x, kCell[part].y, box.w, box.h}; }
inline Rect PatchRect(int half, int part, const Rect& box) {
  return {kCell[part].x, kCell[part].y + half * kAtlasH, box.w, box.h};
}

struct In {
  bool on = false;             // the panels are in use and the ring has the frame's size
  uint32_t width = 0, height = 0;
  bool live[kParts] = {};      // the game drew the part a moment ago
  Rect box[kParts];
  int64_t fade_age_ms = -1;    // since the game last drew its full screen fade (-1: never)
};
// The full screen fade is drawn with the interface over the whole eye: a saved picture would stay bright under it.
constexpr int64_t kFadeHoldMs = 150;

// The parts to save this frame (mask; 0 = leave the frame as it is). `box` of the taken parts is copied to `out`.
inline uint8_t Choose(const In& in, Frame* out) {
  Frame f;
  if (in.on && !(in.fade_age_ms >= 0 && in.fade_age_ms < kFadeHoldMs)) {
    for (int p = 0; p < kParts; ++p) {
      const Rect& b = in.box[p];
      if (!in.live[p] || b.w <= 0 || b.h <= 0 || b.w > kCell[p].w || b.h > kCell[p].h) continue;
      if (b.x < 0 || b.y < 0 || b.x + b.w > int32_t(in.width) || b.y + b.h > int32_t(in.height)) continue;
      f.box[p] = b;
      f.mask |= uint8_t(1u << p);
    }
    // Overlapping boxes: the second would save the first one's black area.
    const Rect &a = f.box[kHelp], &b = f.box[kRadar];
    if (f.mask == 3 && a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h) {
      f.mask = 1u << kHelp;
      f.box[kRadar] = {};
    }
  }
  if (out) *out = f;
  return f.mask;
}

// The game's full screen fade state (object fields): drawn this frame?
inline bool FadeDraws(uint32_t active, uint32_t mode, uint32_t start_alpha, uint32_t end_alpha) {
  if (!active) return start_alpha < end_alpha && mode == 1;
  return mode != 2 && mode != 3;
}

}  // namespace quest_hud_clean
