// N5 "native light" L: the pure part of the tiled lamp pass.
//   * the light list N5 binds as set 2 binding 1 (one 32 KiB std140 UBO range, NOT a buffer reference: the Adreno PSB
//     phi link bug): header (the head contribution's frame constants PS c12 / c15 / c208 / c209, the z-bin mapping,
//     the counts, the negative-control id), 64 B per lamp (v1, v2 + family, lmul(c[b+2], -1), c[b+11] raw: the vs3
//     varyings of nd_light.glsl ndLocalVaryings with b = 208), 128-bit tile masks over 64 px tiles (the union of both
//     eyes, the right eye from this frame's eye block), 32 z-bin masks over log2(view w);
//   * the CPU Xenos legacy multiply (lmul) bit for bit as the final modules' select;
//   * the conservative screen / depth bound of a lamp's RGB support (the sphere of radius r_eff around v2: RGB is
//     exactly 0 outside it) for the left eye (the mark's VS c8..c11 + the half-pixel offset + the viewport) and the
//     right eye (+ the clip offset o of the eye block, gl_Position += o after the VS's own y negation; both signs of
//     o.y are taken), with a 1-tile / 1-bin guard band;
//   * the caps (<= 128 lamps per draw, <= 32 lamps per tile, <= kN5MaxTiles tiles), the record-time segment split;
//   * the O-N5 compare result (quest/n5/shaders/n5_cmp.comp) -> statistics, percentiles and the verdict per eye, the
//     tally.
// Nothing here touches Vulkan. Pure header: std + quest/deferred/nd_raymap.h (host test quest/n5/tests/n5_list_test.cpp);
// included at global scope (tests) and inside namespace rex::graphics::gta4_native (graphics_system.cpp through
// quest/n5/n5_cvars.inc); every function is inline.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace quest_n5 {

// ---- the variant of the N5 lamp pipeline (GetOrCreatePipeline key.nd_light_variant) ---------------------------------
// Free range: nd_la 1..7, const 0x60, fog 0x90..0x92, D5 0xA0..0xA3, R4 >= 0x80 (the GS static_asserts each). (S2) D's
// B module takes NO variant of its own: the plan's 0x6A is N1 F2's (quest/n1/n1_logic.h kN1F2Variant / Ctl), and any
// new value would change N5IsVariant inside GetOrCreatePipeline, a hot non-N5 function (the first S2
// build: its code and IR PGO CFG hash changed, its profile dropped, the inliner's counts moved two more functions). The
// B pipeline is kN5LampVariant 0x68 with its OWN key - the sun's stencil test on (n5_l.inc N5Pipeline; no L key has the
// stencil on) - and n5_l.inc N5AtHead puts the D module into L's module slot only while it re-records the carrier.
inline constexpr uint8_t kN5LampVariant = 0x68u;
inline constexpr uint8_t kN5SunVariant = 0x69u;  // SUNN (step 8, not built): reserved
inline bool N5IsVariant(uint8_t v) { return v == kN5LampVariant; }
// The record loop's actions (quest/n5/n5_l.inc N5AtHead / N5AtCommand -> graphics_system.cpp).
inline constexpr uint32_t kN5AtSkip = 1u;      // the command is not recorded (`continue`)
inline constexpr uint32_t kN5AtEndScope = 2u;  // the open scope ends first
inline constexpr uint32_t kN5AtSeed = 4u;      // O-N5: seed the twins (outside any scope)
inline constexpr uint32_t kN5AtV = 8u;         // O-N5: V (the N5 draw into H', the compare; outside any scope)
// The head's scope rule (graphics_system.cpp beside nd_la's mark hook): the open scope is the carrier's and the mark
// joins it - its target already equals the open one (the M1 lighting reuse ran first and gave it the scope's
// attachments), or a probe copy of its own colourless target would be given them (`probe`:
// ReuseNativeLightingAttachments on a copy). The first build only probed, on the already mutated target: every head
// was refused. Host test: quest/n5/tests/n5_list_test.cpp TestHeadScope.
template <typename Probe>
inline bool N5HeadInScope(bool rendering, bool open_is_carriers, bool mark_target_equals_open, Probe&& probe) {
  if (!rendering || !open_is_carriers) return false;
  return mark_target_equals_open || probe();
}

// ---- the list layout (std140 vec4 slots; quest/n5/shaders/n5_lamps.frag mirrors it) --------------------------------
inline constexpr uint32_t kN5ListBytes = 32768u;       // the binding-1 range ("Binding": 32 KiB, not 64)
inline constexpr uint32_t kN5ListVec4 = kN5ListBytes / 16u;
inline constexpr uint32_t kN5MaxLamps = 128u;          // per L draw (shader hard bound: 4 x 32-bit words)
inline constexpr uint32_t kN5TilePx = 64u;
inline constexpr uint32_t kN5TileShift = 6u;
inline constexpr uint32_t kN5MaxTiles = 640u;          // 1440 x 1488 -> 23 x 24 = 552 (Quest 3 eye)
inline constexpr uint32_t kN5Bins = 32u;
inline constexpr uint32_t kN5MaxPerTile = 32u;         // CPU cap (else the segment stays title: why tile32)
inline constexpr uint32_t kN5HdrVec4 = 8u;
inline constexpr uint32_t kN5LampVec4 = 4u;
inline constexpr uint32_t kN5LampBase = kN5HdrVec4;                                // 8
inline constexpr uint32_t kN5TileBase = kN5LampBase + kN5MaxLamps * kN5LampVec4;   // 520
inline constexpr uint32_t kN5BinBase = kN5TileBase + kN5MaxTiles;                  // 1160
inline constexpr uint32_t kN5UsedVec4 = kN5BinBase + kN5Bins;                      // 1192
static_assert(kN5UsedVec4 <= kN5ListVec4, "the N5 list must fit its 32 KiB range");
// the bytes written per list: the used slots only (the shader never reads past kN5UsedVec4: tile and lamp indices
// are bounded by the header's counts); the descriptor range stays kN5ListBytes (reserved).
inline constexpr uint32_t kN5UploadBytes = kN5UsedVec4 * 16u;
// The chunks of one frame (n5_l.inc N5LBuildChunks: more stay title, counted chunk_cap); the frame arena reserves
// (kN5MaxChunks + 1) lists while L is latched (EnsureFrameConstantArenaCapacity; + 1: O-N5's V).
inline constexpr uint32_t kN5MaxChunks = 16u;
// Header slots: 0 PS c12, 1 PS c15, 2 PS c208, 3 PS c209,
//   4 (bin_k f32, bin_b f32, lamp_count u32, tiles_x u32), 5 (tiles_y u32, tile_shift u32, control u32, flags u32),
//   6 (bin_s f32: view w = bin_s / lin, lin = depth * c209.z + c209.w; family mask u32; 0, 0), 7 reserved (0).
inline constexpr uint32_t kN5FlagNoBins = 1u;   // every bin mask is all-ones (the z mapping is unusable this draw)
inline constexpr uint32_t kN5FlagNeedS5 = 2u;   // a lamp reads carrier stage 5 (ps5 / ps6: 806; ps9: its stage 4)
// Negative controls (gta4_quest_n5_neg id on O-N5 frames; c1..c9). c1 / c2 / c3 / c8 are applied by the packer, c4..c7
// and c9 by the shader (the header's control word).
enum N5Control : uint32_t {
  kCtlNone = 0,
  kCtlV4 = 1,        // c1: v4 x 1.02 (c[b+11].xyz x 1.02)
  kCtlDropBig = 2,   // c2: the lamp with the most tiles dropped (was "the last entry")
  kCtlTileHole = 3,  // c3: each lamp's bit cleared in the 3 x 3 tiles around its centre's projection (a
                     // one-tile shift stayed inside the 1-tile guard band - it could not fail)
  kCtlRightEye = 4,  // c4: the right eye's N5 output damaged (shader: +1.0 on the right eye: R FAIL, L PASS)
  kCtlDepth = 5,     // c5: depth fetch + 1e-3
  kCtlRt1Swap = 6,   // c6: RT1 channel swap xy (GB1 channel swap)
  kCtlShift = 7,     // c7: fcm + (1, 0) px
  kCtlReverse = 8,   // c8 (informative only, verdict INFO): the list order reversed (expected: class PASS, strict FAIL)
  kCtlS806Inv = 9,   // c9 (the kRfMat retirement's control): the stage-5 806 / MAT stencil byte's low7 pass
                     // inverted (N5S806Inv: every ps5 / ps6 / ps9 gate flips); VACUOUS on a chunk that reads no 806
  kCtlBinNarrow = 10,  // c10 (D only: O-N5 on live B): every listed lamp's z-bin range narrowed 10 % (5 % at each end,
                       // at least one bin: N5DOracleDamage) - catches a cut w pretest; L's packer ignores it
  kCtlCount
};
inline constexpr const char* kControlNames[kCtlCount] = {"none",     "v4x1.02",  "drop_big", "tile_hole",
                                                         "right_eye", "depth+1e-3", "rt1_swap", "shift1px",
                                                         "reverse",  "s806_inv", "bin_narrow"};
// The controls whose CONTROL_OK the L proof needs (c1..c7, c9; c4 on the right eye only); c8, c4's left eye: INFO.
inline bool N5ControlProves(uint32_t control) {
  return (control >= kCtlV4 && control <= kCtlShift) || control == kCtlS806Inv;
}
// the controls whose CONTROL_OK D's O-N5 proof needs ("Control lap": c1..c7, c9 and c10; c4 on the right eye
// only); c8 (the tiles' lamp order reversed) informs.
inline bool N5DControlProves(uint32_t control) { return N5ControlProves(control) || control == kCtlBinNarrow; }
// The header's control word: the shader-applied controls (c4..c7, c9); the packer's own (c1..c3, c8) send 0.
inline uint32_t N5ShaderControl(uint32_t control) {
  return (control >= kCtlRightEye && control <= kCtlShift) || control == kCtlS806Inv ? control : 0u;
}
// c9's damage (n5_lamps.frag, kN5CtlS806Inv, on the fetched stage-5 .z = the stencil byte / 255): bit 7 kept, the low
// 7 bits replaced by 8 when they are < 8 and by 0 otherwise - ndStencilGates' ps6 (7.9 > low7) and ps5 / ps9
// (low7 >= 7.9) pass bits invert for every byte (host test TestS806Inv), the gate itself stays.
inline float N5S806Inv(float z) {
  const float st = std::floor(255.0f * z + 0.5f);
  const float g = st >= 128.0f ? 128.0f : 0.0f;
  return (g + (st - g >= 8.0f ? 0.0f : 8.0f)) / 255.0f;
}

// ---- Xenos legacy multiply (nd_light.glsl lmul): a's exponent field 0 (zero / denormal) -> +0, else a * K ----------
inline float N5Lmul(float a, float k) {
  uint32_t bits;
  std::memcpy(&bits, &a, 4);
  if ((bits & 0x7F800000u) == 0u) return 0.0f;
  volatile float p = a * k;  // (one fp32 multiply, rounded as the GPU's RTE product)
  return p;
}

// ---- one lamp of a segment (the renderer reads the member commands' host banks) -------------------------------------
struct N5LampSrc {
  float vs[12][4] = {};    // the contribution's VS c208..c219 (b = 208): c[b + k] = vs[k]
  float mark_vp[16] = {};  // the mark's VS c8..c11 (c8_11[4 r + j] = c(8 + r).j; NdLaClipOfVs1's matrix)
  uint8_t family = 0xFF;   // quest_nd::NdFamily index (1 ps4, 2 ps5, 3 ps6, 4 ps9)
};
// The RGB support radius: ps4 / ps5 / ps6 gate RGB by sat(a0^4 - 0.1) -> d^2 c[b+5].x < 1 - 0.1^0.25 = 0.437659...; ps9
// by sat(a0^2 - 1/3) -> < 1 - 3^-0.5 = 0.422650...; 0.1 % margin on the radius (fp32 rounding of d^2).
inline double N5SupportK(uint8_t family) { return family == 4 ? 0.4226497308 : 0.4376586749; }
inline constexpr double kN5RadiusMargin = 1.001;
inline double N5Radius(const N5LampSrc& l) {
  const double inv = double(l.vs[5][0]);  // c[b+5].x (invSqrR)
  if (!(inv > 0.0) || !std::isfinite(inv)) return -1.0;
  const double r = std::sqrt(N5SupportK(l.family) / inv) * kN5RadiusMargin;
  return std::isfinite(r) ? r : -1.0;
}
// The packed lamp (4 vec4, 64 B): the shader's NdLocalVaryings v1..v4 (v0 from the carrier's vs0 ray).
struct N5LampGpu {
  float v1[4];   // (c[b].x, c[b+5].x, c[b+9].x, c[b+10].x)
  float v2[4];   // (c[b+1].xyz, family as uint bits)  - nd_light.glsl: NMax(pos, pos) = pos
  float v3[4];   // (lmul(c[b+2].xyz, -1), 0)
  float v4[4];   // c[b+11] raw (the module multiplies xyz * www, as the VS does)
};
static_assert(sizeof(N5LampGpu) == 64);
inline N5LampGpu N5PackLamp(const N5LampSrc& l, float v4_scale = 1.0f) {
  N5LampGpu g{};
  g.v1[0] = l.vs[0][0];
  g.v1[1] = l.vs[5][0];
  g.v1[2] = l.vs[9][0];
  g.v1[3] = l.vs[10][0];
  for (int i = 0; i < 3; ++i) g.v2[i] = l.vs[1][i];
  const uint32_t fam = l.family;
  std::memcpy(&g.v2[3], &fam, 4);
  for (int i = 0; i < 3; ++i) g.v3[i] = N5Lmul(l.vs[2][i], -1.0f);
  g.v3[3] = 0.0f;
  for (int i = 0; i < 4; ++i) g.v4[i] = l.vs[11][i];
  if (v4_scale != 1.0f)
    for (int i = 0; i < 3; ++i) g.v4[i] = g.v4[i] * v4_scale;
  return g;
}

// ---- the projection (left: the mark's VS c8..c11; right: + the eye block's clip offset) -----------------------------
struct N5View {
  // the draw's effective VkViewport (physical px) and the half-pixel clip offsets the VS adds (times w, guest y);
  // quest_nd::NdScreenXform semantics (nd_raymap.h)
  float vx = 0, vy = 0, vw = 1, vh = 1, hx = 0, hy = 0;
  uint32_t width = 0, height = 0;  // the HDR image (tiles cover [0, width) x [0, height))
  bool right = false;              // stereo: the right eye's set is OR-ed in
  float o[2] = {0, 0};             // the right eye's clip offset (g_eye_right + 16: -ipd P00, -ipd P01)
  float w_near = 1e-3f;            // a box corner with w below this: the lamp covers the whole image
  // the depth mapping the z-bin check needs: the carrier's viewport depth range and the clip convention
  // (negative_one_to_one: device z in [-w, w])
  float zmin = 0.0f, zmax = 1.0f;
  bool neg11 = false;
};
struct N5Rect {
  int32_t x0 = 0, y0 = 0, x1 = -1, y1 = -1;  // inclusive tile range; x1 < x0: empty
  bool full = false;
};
struct N5Bound {
  bool ok = false;     // the radius was readable
  bool full = false;   // camera inside / behind: every tile, every bin
  double px[2][4] = {};  // per eye: pixel bbox x0, y0, x1, y1 (continuous)
  bool eye_valid[2] = {false, false};
  double wmin = 0, wmax = 0;  // view w range of the sphere (clip.w)
};
inline double N5ClipW(const float m[16], const double p[3]) {
  return p[0] * m[3] + p[1] * m[7] + p[2] * m[11] + m[15];
}
inline N5Bound N5BoundLamp(const N5LampSrc& l, const N5View& v) {
  N5Bound b;
  const double r = N5Radius(l);
  if (r < 0.0) return b;
  b.ok = true;
  const double c[3] = {l.vs[1][0], l.vs[1][1], l.vs[1][2]};
  const float* m = l.mark_vp;
  for (int e = 0; e < 2; ++e) {
    b.px[e][0] = b.px[e][1] = 1e300;
    b.px[e][2] = b.px[e][3] = -1e300;
  }
  // w range: clip.w is affine in P: wc +- r |grad w|
  const double gw = std::sqrt(double(m[3]) * m[3] + double(m[7]) * m[7] + double(m[11]) * m[11]);
  const double wc = N5ClipW(m, c);
  b.wmin = wc - r * gw;
  b.wmax = wc + r * gw;
  if (!std::isfinite(b.wmin) || !std::isfinite(b.wmax)) {
    b.full = true;
    return b;
  }
  if (b.wmin <= double(v.w_near)) {
    b.full = true;  // (a box corner may be behind the eye: the projection is unbounded)
    return b;
  }
  for (int k = 0; k < 8; ++k) {
    const double p[3] = {c[0] + ((k & 1) ? r : -r), c[1] + ((k & 2) ? r : -r), c[2] + ((k & 4) ? r : -r)};
    const double cx = p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + m[12];
    const double cy = p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + m[13];
    const double w = N5ClipW(m, p);
    if (!(w > double(v.w_near)) || !std::isfinite(cx) || !std::isfinite(cy)) {
      b.full = true;
      return b;
    }
    // device clip: x + hx w, -(y + hy w); right eye: + (o0, +-o1) (gl_Position += o after the y negation)
    const double dx = cx + double(v.hx) * w;
    const double dy = -(cy + double(v.hy) * w);
    const int eyes = v.right ? 2 : 1;
    for (int e = 0; e < eyes; ++e) {
      for (int s = 0; s < (e ? 2 : 1); ++s) {
        const double ox = e ? double(v.o[0]) : 0.0;
        const double oy = e ? (s ? -double(v.o[1]) : double(v.o[1])) : 0.0;
        const double nx = (dx + ox) / w, ny = (dy + oy) / w;
        const double x = double(v.vx) + (nx + 1.0) * double(v.vw) * 0.5;
        const double y = double(v.vy) + (ny + 1.0) * double(v.vh) * 0.5;
        b.px[e][0] = std::min(b.px[e][0], x);
        b.px[e][1] = std::min(b.px[e][1], y);
        b.px[e][2] = std::max(b.px[e][2], x);
        b.px[e][3] = std::max(b.px[e][3], y);
      }
      b.eye_valid[e] = true;
    }
  }
  return b;
}
// The tile range of a pixel bbox with the 1-tile guard band, clamped to the image's tiles.
inline N5Rect N5TileRect(const double px[4], uint32_t tiles_x, uint32_t tiles_y) {
  N5Rect t;
  if (!tiles_x || !tiles_y) return t;
  const double s = double(kN5TilePx);
  const double fx0 = std::floor(px[0] / s) - 1.0, fy0 = std::floor(px[1] / s) - 1.0;
  const double fx1 = std::floor(px[2] / s) + 1.0, fy1 = std::floor(px[3] / s) + 1.0;
  if (fx1 < 0.0 || fy1 < 0.0 || fx0 > double(tiles_x - 1) || fy0 > double(tiles_y - 1)) return t;  // off screen
  t.x0 = int32_t(std::max(fx0, 0.0));
  t.y0 = int32_t(std::max(fy0, 0.0));
  t.x1 = int32_t(std::min(fx1, double(tiles_x - 1)));
  t.y1 = int32_t(std::min(fy1, double(tiles_y - 1)));
  return t;
}
// z-bins over log2(w): bin(w) = clamp(floor(log2(w) * k + b), 0, 31). The shader computes w = s / lin from the depth
// through PS c209 (lin = depth * c209.z + c209.w, nd_light.glsl ndLocalPrefix). By the decoded convention (nd_raymap.h:
// v0 = (c15e - P, clip.w), P = c15e + v0.xyz / (v0.w lin)) w lin = -1, so s = -1 (the first build used s = +1, which
// made w < 0 and switched every bin off without notice). N5BinSign does not trust the convention: it rebuilds the depth
// of three view depths of the list's range through the mark's projection (z affine in w), the viewport depth range and
// c209, and returns the s in {-1, +1} that gives w back within a quarter bin (0: neither - the list's bins are switched
// off, counted bins_off).
inline int32_t N5BinOf(double w, float k, float b) {
  if (!(w > 0.0) || !std::isfinite(w)) return -1;
  const double f = std::floor(std::log2(w) * double(k) + double(b));
  return int32_t(std::clamp(f, 0.0, double(kN5Bins - 1)));
}
// The smallest bin, in log2(w) (2 %): the depth texture's precision and the fp32 log2 stay far inside the guard bin.
inline constexpr double kN5MinBinLog2 = 0.028569152196770894;  // log2(1.02)
inline float N5BinSign(const float m[16], const float c209[4], const N5View& v, double wlo, double whi, float k) {
  const double wz[3] = {m[2], m[6], m[10]}, ww[3] = {m[3], m[7], m[11]};
  const double ww2 = ww[0] * ww[0] + ww[1] * ww[1] + ww[2] * ww[2];
  if (!(ww2 > 0.0) || !std::isfinite(ww2)) return 0.0f;
  const double A = (wz[0] * ww[0] + wz[1] * ww[1] + wz[2] * ww[2]) / ww2;
  double res = 0.0, mag = 0.0;
  for (int i = 0; i < 3; ++i) {
    res += std::fabs(wz[i] - A * ww[i]);
    mag += std::fabs(wz[i]) + std::fabs(A * ww[i]);
  }
  if (res > 1e-5 * mag + 1e-12) return 0.0f;  // (z is not affine in w: an oblique / unusual projection)
  const double B = double(m[14]) - A * double(m[15]);
  if (!(std::fabs(B) > 0.0) || !std::isfinite(A) || !std::isfinite(B)) return 0.0f;
  const double ws[3] = {wlo, std::sqrt(wlo * whi), whi};
  for (const float s : {-1.0f, 1.0f}) {
    bool ok = true;
    for (double w : ws) {
      const double dn = A + B / w;
      const double d01 = v.neg11 ? dn * 0.5 + 0.5 : dn;
      const double dt = double(v.zmin) + d01 * (double(v.zmax) - double(v.zmin));
      const double lin = dt * double(c209[2]) + double(c209[3]);
      const double wp = double(s) / lin;
      if (!(wp > 0.0) || !std::isfinite(wp) || std::fabs(std::log2(wp / w)) * double(k) > 0.25) {
        ok = false;
        break;
      }
    }
    if (ok) return s;
  }
  return 0.0f;
}

// ---- building one draw's list -----------------------------------------------------------------------------------------
struct N5ListIn {
  float ps_c12[4] = {}, ps_c15[4] = {}, ps_c208[4] = {}, ps_c209[4] = {};  // the head contribution's frame constants
  N5View view;
  uint32_t control = kCtlNone;  // O-N5 frames only (the damage of H''s draw)
  bool bins = true;             // (debug: false = every bin all-ones)
};
enum N5ListWhy : uint8_t { kLwOk = 0, kLwEmpty, kLwTooMany, kLwRadius, kLwTile32, kLwTiles, kLwCount };
inline constexpr const char* kListWhyNames[kLwCount] = {"ok", "empty", "gt128", "radius", "tile32", "tiles"};
// Why a list carries no z-bins (N5List::bins_state).
enum N5BinsState : uint8_t { kBinsUsed = 0, kBinsOffCheck, kBinsOffRange, kBinsOffDebug };
struct N5List {
  uint8_t why = kLwOk;
  uint32_t lamps = 0, tiles_x = 0, tiles_y = 0;
  float bin_k = 0.0f, bin_b = 0.0f, bin_s = 0.0f;
  uint32_t flags = 0, fam_mask = 0;
  uint8_t bins_state = kBinsOffRange;
  std::array<N5LampGpu, kN5MaxLamps> lamp{};
  std::vector<std::array<uint32_t, 4>> tile;           // tiles_x * tiles_y masks
  std::array<std::array<uint32_t, 4>, kN5Bins> bin{};  // per bin
  uint32_t max_per_tile = 0;
  uint64_t tiles_set = 0;        // sum over lamps of set tiles (the union)
  uint64_t tiles_eye_max = 0;    // sum over lamps of max(left tiles, right tiles)
  uint32_t full_lamps = 0;       // lamps that cover the whole image (camera inside the sphere box)
  uint32_t dropped = UINT32_MAX; // c2: the source index dropped
  std::vector<uint32_t> order;   // list position -> source index
  // header / packing
  float hdr[kN5HdrVec4][4] = {};
};
inline void N5SetBit(std::array<uint32_t, 4>& m, uint32_t i) { m[i >> 5] |= 1u << (i & 31u); }
inline void N5ClearBit(std::array<uint32_t, 4>& m, uint32_t i) { m[i >> 5] &= ~(1u << (i & 31u)); }
inline bool N5HasBit(const std::array<uint32_t, 4>& m, uint32_t i) { return (m[i >> 5] >> (i & 31u)) & 1u; }
inline bool N5RectEmpty(const N5Rect& r) { return r.x1 < r.x0 || r.y1 < r.y0; }
inline bool N5RectHas(const N5Rect& r, int32_t x, int32_t y) {
  return !N5RectEmpty(r) && x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1;
}
// The left eye's projection of the lamp centre as a tile (c3's hole); the image centre when it is behind the eye.
inline void N5CentreTile(const N5LampSrc& l, const N5View& v, uint32_t tiles_x, uint32_t tiles_y, int32_t* tx,
                         int32_t* ty) {
  const double p[3] = {l.vs[1][0], l.vs[1][1], l.vs[1][2]};
  const float* m = l.mark_vp;
  const double w = N5ClipW(m, p);
  double x = double(v.width) * 0.5, y = double(v.height) * 0.5;
  if (w > double(v.w_near) && std::isfinite(w)) {
    const double cx = p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + m[12];
    const double cy = p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + m[13];
    const double nx = (cx + double(v.hx) * w) / w, ny = -(cy + double(v.hy) * w) / w;
    const double px = double(v.vx) + (nx + 1.0) * double(v.vw) * 0.5;
    const double py = double(v.vy) + (ny + 1.0) * double(v.vh) * 0.5;
    if (std::isfinite(px) && std::isfinite(py)) {
      x = px;
      y = py;
    }
  }
  *tx = int32_t(std::clamp(std::floor(x / double(kN5TilePx)), 0.0, double(tiles_x - 1)));
  *ty = int32_t(std::clamp(std::floor(y / double(kN5TilePx)), 0.0, double(tiles_y - 1)));
}
// One draw's list. `src` is never copied (the CPU cost per chunk); c2 / c8 work on the order.
inline N5List N5BuildList(const std::vector<N5LampSrc>& src, const N5ListIn& in) {
  N5List L;
  if (src.empty()) {
    L.why = kLwEmpty;
    return L;
  }
  if (src.size() > kN5MaxLamps) {
    L.why = kLwTooMany;
    return L;
  }
  const N5View& v = in.view;
  L.tiles_x = (v.width + kN5TilePx - 1) / kN5TilePx;
  L.tiles_y = (v.height + kN5TilePx - 1) / kN5TilePx;
  if (!L.tiles_x || !L.tiles_y || uint64_t(L.tiles_x) * L.tiles_y > kN5MaxTiles) {
    L.why = kLwTiles;
    return L;
  }
  // the bounds and the eyes' tile rects of every source lamp
  std::vector<N5Bound> bounds(src.size());
  std::vector<std::array<N5Rect, 2>> rects(src.size());
  std::vector<uint64_t> area(src.size(), 0);
  const uint64_t all_tiles = uint64_t(L.tiles_x) * L.tiles_y;
  const auto rect_n = [](const N5Rect& r) {
    return N5RectEmpty(r) ? uint64_t(0) : uint64_t(r.x1 - r.x0 + 1) * uint64_t(r.y1 - r.y0 + 1);
  };
  for (size_t i = 0; i < src.size(); ++i) {
    bounds[i] = N5BoundLamp(src[i], v);
    if (!bounds[i].ok) {
      L.why = kLwRadius;
      return L;
    }
    if (bounds[i].full) {
      area[i] = all_tiles;
      continue;
    }
    for (int e = 0; e < 2; ++e)
      if (bounds[i].eye_valid[e]) rects[i][e] = N5TileRect(bounds[i].px[e], L.tiles_x, L.tiles_y);
    const N5Rect& a = rects[i][0];
    const N5Rect& b = rects[i][1];
    uint64_t overlap = 0;
    if (!N5RectEmpty(a) && !N5RectEmpty(b)) {
      const int32_t x0 = std::max(a.x0, b.x0), x1 = std::min(a.x1, b.x1), y0 = std::max(a.y0, b.y0),
                    y1 = std::min(a.y1, b.y1);
      if (x1 >= x0 && y1 >= y0) overlap = uint64_t(x1 - x0 + 1) * uint64_t(y1 - y0 + 1);
    }
    area[i] = rect_n(a) + rect_n(b) - overlap;
  }
  // the order: title order; c8 reversed; c2 drops the lamp with the most tiles (the first such one)
  L.order.resize(src.size());
  for (size_t i = 0; i < src.size(); ++i) L.order[i] = uint32_t(i);
  if (in.control == kCtlReverse) std::reverse(L.order.begin(), L.order.end());
  if (in.control == kCtlDropBig) {
    size_t big = 0;
    for (size_t i = 1; i < src.size(); ++i)
      if (area[i] > area[big]) big = i;
    L.dropped = uint32_t(big);
    L.order.erase(std::find(L.order.begin(), L.order.end(), uint32_t(big)));
    if (L.order.empty()) {
      L.why = kLwEmpty;
      return L;
    }
  }
  L.tile.assign(size_t(all_tiles), std::array<uint32_t, 4>{0, 0, 0, 0});
  double wlo = 1e300, whi = 0.0;
  for (uint32_t i : L.order)
    if (!bounds[i].full) {
      wlo = std::min(wlo, bounds[i].wmin);
      whi = std::max(whi, bounds[i].wmax);
    }
  // the z mapping: 32 bins over [wlo, whi] in log2, each at least kN5MinBinLog2 wide; the depth -> w sign checked
  bool bins = in.bins;
  if (!bins) L.bins_state = kBinsOffDebug;
  if (bins && whi > 0.0 && wlo < 1e299) {
    wlo = std::max(wlo, double(v.w_near));
    const double l0 = std::log2(wlo);
    const double l1 = std::max(std::log2(std::max(whi, wlo)), l0 + double(kN5Bins) * kN5MinBinLog2);
    L.bin_k = float(double(kN5Bins) / (l1 - l0));
    L.bin_b = float(-l0 * double(L.bin_k));
    if (!std::isfinite(L.bin_k) || !std::isfinite(L.bin_b) || !(L.bin_k > 0.0f)) {
      bins = false;
      L.bins_state = kBinsOffRange;
    } else {
      L.bin_s = N5BinSign(src[L.order[0]].mark_vp, in.ps_c209, v, wlo, std::exp2(l1), L.bin_k);
      if (L.bin_s == 0.0f) {
        bins = false;
        L.bins_state = kBinsOffCheck;
      } else {
        L.bins_state = kBinsUsed;
      }
    }
  } else if (bins) {
    bins = false;
    L.bins_state = kBinsOffRange;  // (every lamp covers the whole image: no w range)
  }
  if (!bins) {
    L.flags |= kN5FlagNoBins;
    L.bin_k = L.bin_b = L.bin_s = 0.0f;
  }
  std::vector<uint32_t> per_tile(L.tile.size(), 0);
  for (uint32_t pos = 0; pos < uint32_t(L.order.size()); ++pos) {
    const uint32_t i = L.order[pos];
    const N5Bound& b = bounds[i];
    uint64_t set = 0, eye_tiles[2] = {0, 0};
    if (b.full) {
      ++L.full_lamps;
      for (size_t t = 0; t < L.tile.size(); ++t) {
        N5SetBit(L.tile[t], pos);
        ++per_tile[t];
      }
      set = L.tile.size();
      eye_tiles[0] = eye_tiles[1] = set;
      for (uint32_t k = 0; k < kN5Bins; ++k) N5SetBit(L.bin[k], pos);
    } else {
      // the union of the eyes' tile rects (each with its guard band): only the rects' tiles are visited
      for (int e = 0; e < 2; ++e) {
        const N5Rect& r = rects[i][e];
        if (N5RectEmpty(r)) continue;
        eye_tiles[e] = rect_n(r);
        for (int32_t ty = r.y0; ty <= r.y1; ++ty)
          for (int32_t tx = r.x0; tx <= r.x1; ++tx) {
            if (e == 1 && N5RectHas(rects[i][0], tx, ty)) continue;  // (already set by the left rect)
            const size_t t = size_t(ty) * L.tiles_x + uint32_t(tx);
            N5SetBit(L.tile[t], pos);
            ++per_tile[t];
            ++set;
          }
      }
      if (bins) {
        const int32_t b0 = N5BinOf(b.wmin, L.bin_k, L.bin_b), b1 = N5BinOf(b.wmax, L.bin_k, L.bin_b);
        const int32_t lo = std::max(0, (b0 < 0 ? 0 : b0) - 1);
        const int32_t hi = std::min(int32_t(kN5Bins) - 1, (b1 < 0 ? int32_t(kN5Bins) - 1 : b1) + 1);
        for (int32_t k = lo; k <= hi; ++k) N5SetBit(L.bin[uint32_t(k)], pos);
      }
    }
    L.tiles_set += set;
    L.tiles_eye_max += std::max(eye_tiles[0], eye_tiles[1]);
    L.fam_mask |= 1u << (src[i].family & 31u);
  }
  if (!bins)
    for (uint32_t k = 0; k < kN5Bins; ++k) L.bin[k] = {~0u, ~0u, ~0u, ~0u};
  for (uint32_t n : per_tile) L.max_per_tile = std::max(L.max_per_tile, n);
  if (L.max_per_tile > kN5MaxPerTile) {
    L.why = kLwTile32;
    return L;
  }
  // c3: each lamp's bit cleared in the 3 x 3 tiles around its centre's (left-eye) projection - the brightest part of
  // its support; larger than the 1-tile guard band, so a compare that sees tile losses must FAIL
  if (in.control == kCtlTileHole)
    for (uint32_t pos = 0; pos < uint32_t(L.order.size()); ++pos) {
      int32_t cx = 0, cy = 0;
      N5CentreTile(src[L.order[pos]], v, L.tiles_x, L.tiles_y, &cx, &cy);
      for (int32_t ty = std::max(0, cy - 1); ty <= std::min(int32_t(L.tiles_y) - 1, cy + 1); ++ty)
        for (int32_t tx = std::max(0, cx - 1); tx <= std::min(int32_t(L.tiles_x) - 1, cx + 1); ++tx)
          N5ClearBit(L.tile[size_t(ty) * L.tiles_x + uint32_t(tx)], pos);
    }
  L.lamps = uint32_t(L.order.size());
  const float v4_scale = in.control == kCtlV4 ? 1.02f : 1.0f;
  for (uint32_t pos = 0; pos < L.lamps; ++pos) L.lamp[pos] = N5PackLamp(src[L.order[pos]], v4_scale);
  for (uint32_t i : L.order)
    if (src[i].family != 1) L.flags |= kN5FlagNeedS5;  // (ps5 / ps6 read 806 at 5; ps9 maps its 4 -> 5)
  std::memcpy(L.hdr[0], in.ps_c12, 16);
  std::memcpy(L.hdr[1], in.ps_c15, 16);
  std::memcpy(L.hdr[2], in.ps_c208, 16);
  std::memcpy(L.hdr[3], in.ps_c209, 16);
  const uint32_t w4[4] = {0, 0, L.lamps, L.tiles_x};
  std::memcpy(L.hdr[4], w4, 16);
  L.hdr[4][0] = L.bin_k;
  L.hdr[4][1] = L.bin_b;
  const uint32_t ctl = N5ShaderControl(in.control);
  const uint32_t w5[4] = {L.tiles_y, kN5TileShift, ctl, L.flags};
  std::memcpy(L.hdr[5], w5, 16);
  const uint32_t w6[4] = {0, L.fam_mask, 0, 0};
  std::memcpy(L.hdr[6], w6, 16);
  L.hdr[6][0] = L.bin_s;
  return L;
}
// The used part of the range as uint32 words (kN5UploadBytes; unused slots 0). The rest of the 32 KiB is never read.
inline void N5PackList(const N5List& L, uint32_t* words /* >= kN5UsedVec4 * 4 */) {
  std::memset(words, 0, kN5UploadBytes);
  std::memcpy(words, L.hdr, sizeof(L.hdr));
  for (uint32_t i = 0; i < L.lamps; ++i) std::memcpy(words + (kN5LampBase + i * kN5LampVec4) * 4, &L.lamp[i], 64);
  for (size_t t = 0; t < L.tile.size(); ++t) std::memcpy(words + (kN5TileBase + t) * 4, L.tile[t].data(), 16);
  for (uint32_t k = 0; k < kN5Bins; ++k) std::memcpy(words + (kN5BinBase + k) * 4, L.bin[k].data(), 16);
}
// The packed header's flags (word 5.w): does a lamp of the list read carrier stage 5 (806 / N2-MAT's view)?
inline bool N5WordsNeedS5(const uint32_t* words /* >= 24 */) { return (words[5 * 4 + 3] & kN5FlagNeedS5) != 0; }
// Unpack (host test round trip).
inline bool N5UnpackLamp(const uint32_t* words, uint32_t i, N5LampGpu* out) {
  if (i >= kN5MaxLamps) return false;
  std::memcpy(out, words + (kN5LampBase + i * kN5LampVec4) * 4, 64);
  return true;
}

// ---- coverage diagnostics: the shader's gates read back from a packed list --------------------------------
// An O-N5 FAIL with cov_miss (the title lit a px, N5 added nothing) names its gate from one line: for the first missed
// px (n5_cmp.comp words 53..56: the px and the D/S twin's depth there) and each lamp of the sampled chunk, the tile bit
// and the z-bin bit the SHADER reads there (n5_lamps.frag :130-134 and :158-167, from the packed words, not from the
// CPU's intent), the lamp's N5Bound / tile rect, and rho = |P - centre| / r_support of the scene point P under the px
// (P from the mark's c8..c11, the view and the depth: rho < 1 = inside the lamp's RGB support). Diagnostics only.
inline float N5WordF(const uint32_t* words, uint32_t i) {
  float f;
  std::memcpy(&f, words + i, 4);
  return f;
}
// The tile mask the shader reads at the px index (x, y) (fcm = gl_FragCoord - 0.5 = the index; c7's shift not
// modelled): 0 off the list's tiles.
inline std::array<uint32_t, 4> N5WordsTileMask(const uint32_t* words, int32_t x, int32_t y) {
  std::array<uint32_t, 4> m{0, 0, 0, 0};
  const uint32_t tx = uint32_t(std::max(x, 0)) >> kN5TileShift, ty = uint32_t(std::max(y, 0)) >> kN5TileShift;
  const uint32_t tiles_x = words[4 * 4 + 3], tiles_y = words[5 * 4 + 0];
  if (tx < tiles_x && ty < tiles_y && uint64_t(tiles_x) * tiles_y <= kN5MaxTiles)
    std::memcpy(m.data(), words + (kN5TileBase + ty * tiles_x + tx) * 4, 16);
  return m;
}
// The shader's z-bin of a fetched depth (fp32: lin = depth * c209.z + c209.w - `fused` = one fma, as a GPU may
// contract it -, w = bin_s / lin, floor(log2(w) * bin_k + bin_b) clamped to 0..31). -1 = the all-ones mask (the list's
// NoBins flag, or w not finite / <= 0). *w_out = the shader's w (0 with NoBins).
inline int32_t N5ShaderBin(const uint32_t* words, float depth, bool fused = false, float* w_out = nullptr) {
  if (w_out) *w_out = 0.0f;
  if (words[5 * 4 + 3] & kN5FlagNoBins) return -1;
  const float cz = N5WordF(words, 3 * 4 + 2), cw = N5WordF(words, 3 * 4 + 3);
  const float k = N5WordF(words, 4 * 4 + 0), b = N5WordF(words, 4 * 4 + 1), bs = N5WordF(words, 6 * 4 + 0);
  float lin;
  if (fused) {
    lin = std::fma(depth, cz, cw);
  } else {
    volatile float prod = depth * cz;  // (no contraction: two roundings)
    lin = prod + cw;
  }
  volatile float wv = bs / lin;
  const float w = wv;
  if (w_out) *w_out = w;
  if (!(w > 0.0f) || std::isinf(w) || std::isnan(w)) return -1;
  float t;
  if (fused) {
    t = std::fma(std::log2(w), k, b);
  } else {
    volatile float l2k = std::log2(w) * k;
    t = l2k + b;
  }
  const float bf = std::floor(t);
  return int32_t(std::clamp(bf, 0.0f, float(kN5Bins - 1)));
}
inline std::array<uint32_t, 4> N5WordsBinMask(const uint32_t* words, int32_t bin) {
  std::array<uint32_t, 4> m{~0u, ~0u, ~0u, ~0u};
  if (bin >= 0 && bin < int32_t(kN5Bins)) std::memcpy(m.data(), words + (kN5BinBase + uint32_t(bin)) * 4, 16);
  return m;
}
// A lamp's set tiles in the packed list: bounding box (tx0, ty0, tx1, ty1) and count; n = 0: none.
struct N5WordsTiles {
  uint32_t n = 0;
  int32_t box[4] = {0, 0, -1, -1};
};
inline N5WordsTiles N5LampTilesOf(const uint32_t* words, uint32_t pos) {
  N5WordsTiles t;
  const uint32_t tiles_x = words[4 * 4 + 3], tiles_y = words[5 * 4 + 0];
  if (pos >= kN5MaxLamps || uint64_t(tiles_x) * tiles_y > kN5MaxTiles) return t;
  for (uint32_t ty = 0; ty < tiles_y; ++ty)
    for (uint32_t tx = 0; tx < tiles_x; ++tx) {
      const uint32_t* m = words + (kN5TileBase + ty * tiles_x + tx) * 4;
      if (!((m[pos >> 5] >> (pos & 31u)) & 1u)) continue;
      if (!t.n) {
        t.box[0] = t.box[2] = int32_t(tx);
        t.box[1] = t.box[3] = int32_t(ty);
      }
      t.box[0] = std::min(t.box[0], int32_t(tx));
      t.box[1] = std::min(t.box[1], int32_t(ty));
      t.box[2] = std::max(t.box[2], int32_t(tx));
      t.box[3] = std::max(t.box[3], int32_t(ty));
      ++t.n;
    }
  return t;
}
// A lamp's set z-bins in the packed list: the first and last set bin and the count (n = 0: none).
inline void N5LampBinsOf(const uint32_t* words, uint32_t pos, int32_t* lo, int32_t* hi, uint32_t* n) {
  *lo = -1;
  *hi = -1;
  *n = 0;
  if (pos >= kN5MaxLamps) return;
  for (uint32_t k = 0; k < kN5Bins; ++k) {
    const uint32_t* m = words + (kN5BinBase + k) * 4;
    if (!((m[pos >> 5] >> (pos & 31u)) & 1u)) continue;
    if (*lo < 0) *lo = int32_t(k);
    *hi = int32_t(k);
    ++*n;
  }
}
inline bool N5Invert4d(const double a[16], double out[16]) {
  double m[4][8];
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 8; ++c) m[r][c] = c < 4 ? a[4 * r + c] : (c - 4 == r ? 1.0 : 0.0);
  for (int c = 0; c < 4; ++c) {
    int piv = c;
    for (int r = c + 1; r < 4; ++r)
      if (std::fabs(m[r][c]) > std::fabs(m[piv][c])) piv = r;
    if (!(std::fabs(m[piv][c]) > 1e-300)) return false;
    if (piv != c)
      for (int k = 0; k < 8; ++k) std::swap(m[c][k], m[piv][k]);
    const double inv = 1.0 / m[c][c];
    for (int k = 0; k < 8; ++k) m[c][k] *= inv;
    for (int r = 0; r < 4; ++r) {
      if (r == c) continue;
      const double f = m[r][c];
      if (f != 0.0)
        for (int k = 0; k < 8; ++k) m[r][k] -= f * m[c][k];
    }
  }
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) out[4 * r + c] = m[r][4 + c];
  return true;
}
// The scene point under the CENTRE of px (x, y) of `eye` at the device depth `depth` (the inverse of N5BoundLamp's
// map: the mark's c8..c11 row-vector projection, the half-pixel offsets, the VS's y negation, the eye's clip offset o
// after it - eye 1: + (o0, +o1), the sign N5BoundLamp's s = 0 takes, and only when the view models the right eye -,
// the viewport and its depth range): world P and the guest clip.w. False: a singular matrix or depth range.
inline bool N5UnprojectPx(const float mf[16], const N5View& v, uint32_t eye, int32_t x, int32_t y, double depth,
                          double P[3], double* w_out) {
  if (!(v.vw != 0.0f) || !(v.vh != 0.0f) || v.zmax == v.zmin) return false;
  double m[16], inv[16];
  for (int i = 0; i < 16; ++i) m[i] = mf[i];
  if (!N5Invert4d(m, inv)) return false;
  const double nx = (double(x) + 0.5 - double(v.vx)) * 2.0 / double(v.vw) - 1.0;
  const double ny = (double(y) + 0.5 - double(v.vy)) * 2.0 / double(v.vh) - 1.0;
  const double d01 = (depth - double(v.zmin)) / (double(v.zmax) - double(v.zmin));
  const double dn = v.neg11 ? 2.0 * d01 - 1.0 : d01;
  const bool shift = eye == 1 && v.right;
  const double ox = shift ? double(v.o[0]) : 0.0, oy = shift ? double(v.o[1]) : 0.0;
  // guest clip = w a + b (device x = cx + hx w + ox, device y = -(cy + hy w) + oy, device z = cz)
  const double a[4] = {nx - double(v.hx), -(ny + double(v.hy)), dn, 1.0}, b[4] = {-ox, oy, 0.0, 0.0};
  double ai[4] = {0, 0, 0, 0}, bi[4] = {0, 0, 0, 0};
  for (int j = 0; j < 4; ++j)
    for (int r = 0; r < 4; ++r) {
      ai[j] += a[r] * inv[4 * r + j];
      bi[j] += b[r] * inv[4 * r + j];
    }
  if (!(std::fabs(ai[3]) > 0.0)) return false;
  const double w = (1.0 - bi[3]) / ai[3];
  for (int j = 0; j < 3; ++j) P[j] = w * ai[j] + bi[j];
  if (w_out) *w_out = w;
  return std::isfinite(w) && std::isfinite(P[0]) && std::isfinite(P[1]) && std::isfinite(P[2]);
}
// rho of a scene point for a lamp: |P - centre| / the exact RGB support radius (no margin; < 1: inside). -1: unread.
inline double N5SupportRho(const N5LampSrc& l, const double P[3]) {
  const double inv = double(l.vs[5][0]);
  if (!(inv > 0.0) || !std::isfinite(inv)) return -1.0;
  const double r = std::sqrt(N5SupportK(l.family) / inv);
  const double d[3] = {P[0] - l.vs[1][0], P[1] - l.vs[1][1], P[2] - l.vs[1][2]};
  return std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) / r;
}
// One lamp of a FAIL sample's chunk at its first missed px (x, y) of `eye` (depth: the D/S twin's there, NaN: none):
// "k= pair= fam= r= full= px=x0,y0,x1,y1|full|L-only|- w=wmin..wmax|- trect=tx0,ty0,tx1,ty1|- tset=tx0,ty0,tx1,ty1/n|-
// bset=lo-hi/n|- in_px= tile= bin= rho= wP= pk=" - px / trect = N5BoundLamp / N5TileRect for that eye (the CPU's intent;
// L-only: the list modelled no right eye), tset / bset = the lamp's tiles / bins as packed (what the shader reads),
// in_px = the px centre inside the eye's pixel bbox (-1: no bbox), tile / bin = the lamp's bit at the px's tile / at the
// shader's bin of `depth` (bin 1 also for the all-ones mask; -1: no depth), rho / wP = the scene point under the px
// (N5UnprojectPx with the lamp's own c8..c11; rho -1: no depth / unprojectable), pk = the packed lamp at `pos` is this
// lamp (v2 centre, family, v1.y = c[b+5].x bit for bit; -1: pos out of range).
inline std::string N5CoverLampText(const N5LampSrc& l, uint32_t pos, uint32_t pair, const N5View& v,
                                   const uint32_t* words, uint32_t eye, int32_t x, int32_t y, double depth) {
  char buf[640];
  const N5Bound b = N5BoundLamp(l, v);
  const uint32_t tiles_x = words[4 * 4 + 3], tiles_y = words[5 * 4 + 0];
  const double r = N5Radius(l);
  std::string px = "-", trect = "-", wr = "-";
  int in_px = -1;
  if (b.ok && b.full) {
    px = "full";
  } else if (b.ok && eye < 2 && b.eye_valid[eye]) {
    std::snprintf(buf, sizeof(buf), "%.1f,%.1f,%.1f,%.1f", b.px[eye][0], b.px[eye][1], b.px[eye][2], b.px[eye][3]);
    px = buf;
    const N5Rect t = N5TileRect(b.px[eye], tiles_x, tiles_y);
    if (!N5RectEmpty(t)) {
      std::snprintf(buf, sizeof(buf), "%d,%d,%d,%d", t.x0, t.y0, t.x1, t.y1);
      trect = buf;
    }
    in_px = double(x) + 0.5 >= b.px[eye][0] && double(x) + 0.5 <= b.px[eye][2] && double(y) + 0.5 >= b.px[eye][1] &&
                    double(y) + 0.5 <= b.px[eye][3]
                ? 1
                : 0;
  } else if (b.ok && eye == 1 && b.eye_valid[0]) {
    px = "L-only";
  }
  if (b.ok && !b.full) {
    std::snprintf(buf, sizeof(buf), "%.4g..%.4g", b.wmin, b.wmax);
    wr = buf;
  }
  const N5WordsTiles ts = N5LampTilesOf(words, pos);
  std::string tset = "-";
  if (ts.n) {
    std::snprintf(buf, sizeof(buf), "%d,%d,%d,%d/%u", ts.box[0], ts.box[1], ts.box[2], ts.box[3], ts.n);
    tset = buf;
  }
  int32_t blo = -1, bhi = -1;
  uint32_t bn = 0;
  N5LampBinsOf(words, pos, &blo, &bhi, &bn);
  std::string bset = "-";
  if (bn) {
    std::snprintf(buf, sizeof(buf), "%d-%d/%u", blo, bhi, bn);
    bset = buf;
  }
  const std::array<uint32_t, 4> tm = N5WordsTileMask(words, x, y);
  const int tile = pos < kN5MaxLamps ? int((tm[pos >> 5] >> (pos & 31u)) & 1u) : -1;
  int bin = -1;
  double rho = -1.0, wp = 0.0;
  if (std::isfinite(depth)) {
    const std::array<uint32_t, 4> bm = N5WordsBinMask(words, N5ShaderBin(words, float(depth)));
    bin = pos < kN5MaxLamps ? int((bm[pos >> 5] >> (pos & 31u)) & 1u) : -1;
    double P[3];
    if (N5UnprojectPx(l.mark_vp, v, eye, x, y, depth, P, &wp)) rho = N5SupportRho(l, P);
  }
  int pk = -1;
  if (pos < kN5MaxLamps) {
    const uint32_t* g = words + (kN5LampBase + pos * kN5LampVec4) * 4;
    uint32_t sv[3], inv;
    std::memcpy(sv, l.vs[1], 12);
    std::memcpy(&inv, &l.vs[5][0], 4);
    pk = g[4] == sv[0] && g[5] == sv[1] && g[6] == sv[2] && g[7] == uint32_t(l.family) && g[1] == inv ? 1 : 0;
  }
  std::snprintf(buf, sizeof(buf),
                "k=%u pair=%u fam=%u r=%.4g full=%d px=%s w=%s trect=%s tset=%s bset=%s in_px=%d tile=%d bin=%d "
                "rho=%.4f wP=%.4g pk=%d",
                pos, pair, unsigned(l.family), r, b.ok && b.full ? 1 : 0, px.c_str(), wr.c_str(), trect.c_str(),
                tset.c_str(), bset.c_str(), in_px, tile, bin, rho, wp, pk);
  return buf;
}

// ---- the record-time split of a plan segment ("Segments"): a pair refused at record time breaks it ------------
struct N5Chunk {
  uint32_t first = 0, count = 0;  // pairs of the plan segment [first, first + count)
};
// admitted[k]: pair k of the segment passed the record-time admission. Runs of admitted pairs shorter than `min_lamps`
// stay title; longer runs split into draws of <= max_lamps (<= kN5MaxLamps).
// keys[k] (optional; empty = one key): the pair's raster key (n5_plan.h N5ScissorKey: the contribution's scissor
// rect). A run also ends where the key changes: every chunk is drawn with ONE scissor, its members'. `title`: pairs
// left to the title (refused + short runs); `short_runs`: the admitted pairs among them (why[short]). Into `out`
// (cleared; its capacity kept: no allocation per segment on the frame path).
inline void N5SplitSegmentKeyedInto(const std::vector<uint8_t>& admitted, const std::vector<uint64_t>& keys,
                                    uint32_t min_lamps, uint32_t max_lamps, std::vector<N5Chunk>& out,
                                    uint32_t* title = nullptr, uint32_t* short_runs = nullptr) {
  out.clear();
  const uint32_t cap = std::clamp(max_lamps, 1u, kN5MaxLamps);
  const bool keyed = keys.size() == admitted.size();
  uint32_t t = 0, sh = 0;
  for (size_t k = 0; k < admitted.size();) {
    if (!admitted[k]) {
      ++t;
      ++k;
      continue;
    }
    size_t e = k;
    while (e < admitted.size() && admitted[e] && (!keyed || keys[e] == keys[k])) ++e;
    const uint32_t n = uint32_t(e - k);
    if (n < std::max(1u, min_lamps)) {
      t += n;
      sh += n;
    } else {
      for (uint32_t s = 0; s < n; s += cap) out.push_back({uint32_t(k) + s, std::min(cap, n - s)});
    }
    k = e;
  }
  if (title) *title = t;
  if (short_runs) *short_runs = sh;
}
inline std::vector<N5Chunk> N5SplitSegmentKeyed(const std::vector<uint8_t>& admitted, const std::vector<uint64_t>& keys,
                                                uint32_t min_lamps, uint32_t max_lamps, uint32_t* title = nullptr,
                                                uint32_t* short_runs = nullptr) {
  std::vector<N5Chunk> out;
  N5SplitSegmentKeyedInto(admitted, keys, min_lamps, max_lamps, out, title, short_runs);
  return out;
}
inline std::vector<N5Chunk> N5SplitSegment(const std::vector<uint8_t>& admitted, uint32_t min_lamps, uint32_t max_lamps,
                                           uint32_t* title = nullptr) {
  return N5SplitSegmentKeyed(admitted, {}, min_lamps, max_lamps, title);
}

// ---- O-N5: the compare result (n5_cmp.comp; uint words) ---------------------------------------------------------------
inline constexpr uint32_t kN5CmpWords = 64u;
inline constexpr uint32_t kN5HistBins = 12u;
enum N5CmpWord : uint32_t {
  kCwPx = 0, kCwLit, kCwLitWin, kCwLitPer, kCwDiff, kCwExactLit, kCwCovMiss, kCwCovExtra, kCwADiff, kCwStencil,
  kCwMaxWin, kCwMaxPer, kCwClass, kCwFirst, kCwCovMissWin, kCwCovExtraWin, kCwHistWin = 16, kCwHistPer = 28,
  // light missing / extra where both sides added some: |REF - BEFORE| exceeds |ALT - BEFORE| (or the converse) by
  // more than kN5LostUlp, in the window (a lamp lost where another one lights the pixel)
  kCwLostWin = 40, kCwGainWin = 41,
  // (diagnostics only) the d810 stencil term: the first differing px (row-major; atomicMin on N5StKey, so both keys
  // hold the same px and its REF / BEFORE byte), the differing px by class (N5StClass), the OR of REF ^ BEFORE over
  // them, those in the window, their bounding box (x0 / y0 start at ~0, x1 / y1 at 0)
  kCwStRefKey = 42, kCwStBeforeKey, kCwStClsFF, kCwStClsToFF, kCwStClsOther, kCwStBits, kCwStWin, kCwStX0, kCwStY0,
  kCwStX1, kCwStY1,
  // (diagnostics only) the first cov_miss px (row-major, any window: REF moved > 2 ULP from BEFORE, ALT == BEFORE)
  // with the D/S twin's depth there: four atomicMin keys N5StKey(x, y, byte i of floatBitsToUint(depth)), so all
  // four name the same px and carry one byte each (0xFF bytes when the depth was not bound: push flags bit 1)
  kCwCovKey0 = 53, kCwCovKey1, kCwCovKey2, kCwCovKey3,
  // (diagnostics only) V's 1-px sentinel (push word 3, N5SentinelPush): the fp16 R bits of ALT / BEFORE / REF at the
  // sentinel px, each OR kN5SentFlag (0: the px was not compared - no sentinel armed or outside the image); the px is
  // left out of the RGB words (alpha / stencil keep it: V writes RGB only)
  kCwSentAlt = 57, kCwSentBefore, kCwSentRef,
  // (diagnostics only) the first cov_extra px IN THE WINDOW (N5 lit it, the title left BEFORE) with the D/S twin's
  // depth there: four atomicMin keys as 53..56 (N5StKey(x, y, byte i of the depth bits)); the l-cover kind=extra line
  // names the lamp whose support holds it
  kCwExtKey0 = 60, kCwExtKey1, kCwExtKey2, kCwExtKey3, kCwUsed  // (64: every word in use)
};
static_assert(kCwUsed <= 64u, "n5_cmp.comp: one workgroup of 64 invocations clears and flushes the 64 words");
// (the whole-lamp term of the tolerance verdict) after the 64 statistics words, per lamp of the sample chunk (chunk
// order, at most kN5CmpMaxLamps) four words: 0 / 1 the lamp's px rect in the compared eye (the host writes them before
// the dispatch: n5_plan.h N5WholeLampRects; lo = x0 | y0 << 16, hi = x1 | y1 << 16, inclusive), 2 t4 = the px
// EXCLUSIVE to this lamp's rect (no other chunk lamp's rect holds it) where the title moved RGB by more than kN5TolUlp
// from BEFORE, 3 n5 = the exclusive px where N5 moved RGB at all (ALT != BEFORE). The push flags' bits 8..15 = the
// lamps with a rect (0: the term is off). n5_cmp.comp counts them; N5CmpLampCpu is its CPU mirror (host tests).
// kN5CmpMaxLamps = 255 rects (the push flags' 8 bits), not L's kN5MaxLamps 128: D's B list holds up to kN5DMaxLamps
// 255 lamps (far_pf 117-128+ in the trough), every one of them now has its rect; the eye's words are padded to 256
// lamps (a multiple of 256 B per eye: the storage-buffer offset alignment).
inline constexpr uint32_t kCwLampBase = 64u;
inline constexpr uint32_t kN5CmpLampStride = 4u;
inline constexpr uint32_t kN5CmpMaxLamps = 255u;
inline constexpr uint32_t kN5CmpLampWords = 256u * kN5CmpLampStride;      // 1024 (lamp 255's words unused)
// after the lamp words a block of kN5CmpXWords counter words (kCwXBase..: c2's probe - kCwProbeT4 .. kCwProbeLit - in
// words of its own; the rest spare), so one eye's words are 1152 (a multiple of 64
// words: 256 B, the storage-buffer offset alignment). Before R8: 1088 (the probe counted in its lamp's own words).
inline constexpr uint32_t kCwXBase = kCwLampBase + kN5CmpLampWords;  // 1088
inline constexpr uint32_t kN5CmpXWords = 64u;
inline constexpr uint32_t kN5CmpEyeWords = kCwXBase + kN5CmpXWords;  // 1152: one eye's result words
static_assert(kN5CmpEyeWords % 64u == 0u, "One eye's words fill a 256 B aligned stride");
static_assert(kN5CmpMaxLamps <= 255u, "n5_cmp.comp: the lamp count rides in the push flags' bits 8..15");
static_assert(kN5CmpMaxLamps >= kN5MaxLamps, "every L chunk lamp has its rect");
inline constexpr uint32_t kN5LampRectEmptyLo = 0xFFFFFFFFu, kN5LampRectEmptyHi = 0u;
inline bool N5LampRectHas(uint32_t lo, uint32_t hi, uint32_t x, uint32_t y) {
  return x >= (lo & 0xFFFFu) && x <= (hi & 0xFFFFu) && y >= (lo >> 16) && y <= (hi >> 16);
}
// the rect words hold every px of the w x h image (N5WholeLampRects leaves such a lamp out: the empty rect)
inline bool N5LampRectIsImage(uint32_t lo, uint32_t hi, uint32_t w, uint32_t h) {
  if (!w || !h) return false;
  const uint32_t wm = std::min(w, 0x10000u) - 1u, hm = std::min(h, 0x10000u) - 1u;
  return lo == 0u && (hi & 0xFFFFu) >= wm && (hi >> 16) >= hm;
}
// A continuous px rect (x0, y0, x1, y1: px i covers [i, i + 1)) grown by `margin` px -> the inclusive integer rect of
// the px it may touch, clamped to the w x h image (lo / hi; the empty rect when it misses the image). full: the image.
inline void N5LampRectWords(const double r[4], bool full, double margin, uint32_t w, uint32_t h, uint32_t& lo,
                            uint32_t& hi) {
  lo = kN5LampRectEmptyLo;
  hi = kN5LampRectEmptyHi;
  if (!w || !h) return;
  const uint32_t wm = std::min(w, 0x10000u) - 1u, hm = std::min(h, 0x10000u) - 1u;
  if (full) {
    lo = 0u;
    hi = wm | (hm << 16);
    return;
  }
  for (int k = 0; k < 4; ++k)
    if (!std::isfinite(r[k])) {  // (unknown: the image, conservative)
      lo = 0u;
      hi = wm | (hm << 16);
      return;
    }
  const double fx0 = std::ceil(r[0] - margin - 1.0), fy0 = std::ceil(r[1] - margin - 1.0);
  const double fx1 = std::floor(r[2] + margin), fy1 = std::floor(r[3] + margin);
  if (fx1 < 0.0 || fy1 < 0.0 || fx0 > double(wm) || fy0 > double(hm) || fx1 < fx0 || fy1 < fy0) return;
  const uint32_t x0 = uint32_t(std::max(fx0, 0.0)), y0 = uint32_t(std::max(fy0, 0.0));
  const uint32_t x1 = uint32_t(std::min(fx1, double(wm))), y1 = uint32_t(std::min(fy1, double(hm)));
  lo = x0 | (y0 << 16);
  hi = x1 | (y1 << 16);
}
// THE TOLERANCE of O-N5: a sample FAILs when more than 1 / kN5TolPxDen (0.05 %) of the eye's px (px=) differ REF vs
// ALT by more than kN5TolUlp codes (the fp16 ULP of the compared HDR target, the n5_cmp.comp histogram bins 4..11 of
// the window AND the periphery, class mismatches included), or when a lamp of the chunk is lost whole (the title lit
// it, N5 did not: the lamp words). One
// definition: quest/tools/m49/run_validate.py N5_TOL_ULP / N5_TOL_PX_DEN (its selftest reads these two lines).
inline constexpr uint32_t kN5TolUlp = 4u;
inline constexpr uint64_t kN5TolPxDen = 2000u;
// The most px above the tolerance a sample of `px` eye px may carry (1071 for the 1440 x 1488 eye: 1071 x 2000 <=
// 2142720 < 1072 x 2000).
inline uint64_t N5TolMax(uint64_t px) { return px / kN5TolPxDen; }
// The whole-lamp term's minimum evidence: a lamp is LOST only when the title moved at least this many px exclusive to
// its rect by more than the tolerance (t4) and N5 moved none of them. Fewer: undecidable (the px budget judges it).
// One or two px at the edge sliver of a lamp nested among others (a 1 px rounding / edge cut) is a partial loss left
// to the budget, never "lost whole". run_validate N5_TOL_LAMP_MIN_T4 (its selftest reads this line; it checks wl_t4=
// >= it on every line with a lost lamp).
inline constexpr uint32_t kN5TolLampMinT4 = 4u;
// The whole-lamp term of one lit px on the CPU (host tests; n5_cmp.comp mirrors it): `w` = one eye's kN5CmpEyeWords,
// n lamps with rects; ur = the max RGB ULP REF vs BEFORE there, alt_lit = ALT's RGB bits differ from BEFORE's. The px
// counts only when exactly one lamp's rect holds it.
// probe = p + 1 (0: none): every lit px of lamp p's rect (exclusive or not) is counted - n5_cmp.comp's push flags bits
// 16..23, c2's dropped lamp (N5DOracleDamage c2_also: no B lamp left that could light that rect). into the probe's OWN
// words (kCwProbeT4 / kCwProbeN5 / kCwProbeLit, below: ref_lit = REF's RGB bits differ from BEFORE's - kd's l, the
// proof that B light existed in the rect); lamp p keeps its production words (its exclusive px, the whole-lamp term's
// lost / alive as on an oracle sample). Before R8 the probe replaced lamp p's own words (the lamp term then judged p by
// its rect-wide counts).
inline constexpr uint32_t kCwProbeT4 = kCwXBase + 0u;   // 1088: the probed rect's lit px REF > kN5TolUlp from BEFORE
inline constexpr uint32_t kCwProbeN5 = kCwXBase + 1u;   // 1089: ... where ALT's RGB bits differ from BEFORE's
inline constexpr uint32_t kCwProbeLit = kCwXBase + 2u;  // 1090: ... where REF's RGB bits differ from BEFORE's (kd l)
inline void N5CmpLampCpu(uint32_t* w, uint32_t n, uint32_t x, uint32_t y, uint32_t ur, bool alt_lit,
                         uint32_t probe = 0, bool ref_lit = false) {
  n = std::min(n, kN5CmpMaxLamps);
  if (probe && probe <= n) {
    const uint32_t* l = w + kCwLampBase + kN5CmpLampStride * (probe - 1u);
    if (N5LampRectHas(l[0], l[1], x, y)) {
      if (ur > kN5TolUlp) ++w[kCwProbeT4];
      if (alt_lit) ++w[kCwProbeN5];
      if (ref_lit) ++w[kCwProbeLit];
    }
  }
  uint32_t hit = UINT32_MAX;
  for (uint32_t k = 0; k < n; ++k) {
    const uint32_t* l = w + kCwLampBase + kN5CmpLampStride * k;
    if (!N5LampRectHas(l[0], l[1], x, y)) continue;
    if (hit != UINT32_MAX) return;  // (two rects: not exclusive)
    hit = k;
  }
  if (hit == UINT32_MAX) return;
  uint32_t* l = w + kCwLampBase + kN5CmpLampStride * hit;
  if (ur > kN5TolUlp) ++l[2];
  if (alt_lit) ++l[3];
}
inline constexpr uint32_t kN5CmpProbeShift = 16u;  // push flags bits 16..23: the probed lamp + 1
// va: lamp 255's two counter words (no lamp has a rect there: kN5CmpMaxLamps 255) carry the eye's visible light against
// BEFORE - va_t4 = the lit px where REF's RGB is more than kN5TolUlp ULP from BEFORE's (the title's light above the
// tolerance; on a D sample BEFORE is T, so this is the B lamps' light as the title draws it), va_n4 = those where ALT's
// is (N5's, after a control's damage); class mismatches count (ULP ~0). n5_cmp.comp counts them over every lit px (L
// and D alike; only D's line prints them); the host zeroes the two words before each dispatch (n5_l.inc). N5CmpVaCpu is
// the shader's term on the CPU (host tests).
inline constexpr uint32_t kCwVaT4 = kCwLampBase + kN5CmpLampStride * kN5CmpMaxLamps + 2u;  // 1086
inline constexpr uint32_t kCwVaN4 = kCwVaT4 + 1u;                                          // 1087
static_assert(kCwVaN4 < kCwXBase, "va rides in lamp 255's words");
static_assert(kCwXBase == kCwVaN4 + 1u, "va and the probe words are one run (the host zeroes 1086..1090)");
// the host zeroes va and the probe words before each dispatch: one run of kN5CmpZeroRun words from kCwVaT4
inline constexpr uint32_t kN5CmpZeroRun = kCwProbeLit + 1u - kCwVaT4;  // 5
inline void N5CmpVaCpu(uint32_t* w, uint32_t ur, uint32_t ua) {
  if (ur > kN5TolUlp) ++w[kCwVaT4];
  if (ua > kN5TolUlp) ++w[kCwVaN4];
}
// The value a result word starts at (the host fill before the dispatch; the shader's shared init): ~0 for the
// atomicMin words, else 0.
inline uint32_t N5CmpInitWord(uint32_t w) {
  return w == kCwFirst || w == kCwStRefKey || w == kCwStBeforeKey || w == kCwStX0 || w == kCwStY0 ||
                 (w >= kCwCovKey0 && w <= kCwCovKey3) || (w >= kCwExtKey0 && w <= kCwExtKey3)
             ? 0xFFFFFFFFu
             : 0u;
}
// the stencil first-px key: y << 21 | x << 10 | byte (x, y < 2048: the 1440 x 1488 eye fits; 2 bits spare). Row-major
// order is the key order, so the atomicMin over a key carrying the REF byte and the one carrying the BEFORE byte pick
// the same px.
inline constexpr uint32_t kN5StKeyDim = 2048u;
inline uint32_t N5StKey(uint32_t x, uint32_t y, uint32_t byte) {
  return ((y & 0x7FFu) << 21) | ((x & 0x7FFu) << 10) | (byte & 0xFFu);
}
inline uint32_t N5StKeyX(uint32_t k) { return (k >> 10) & 0x7FFu; }
inline uint32_t N5StKeyY(uint32_t k) { return k >> 21; }
inline uint32_t N5StKeyByte(uint32_t k) { return k & 0xFFu; }
// The class of a differing stencil byte (the C3 question: who left it): 0 BEFORE 0xFF -> REF != 0xFF (a mark's INCR /
// DECR the contribution did not restore), 1 BEFORE != 0xFF -> REF 0xFF (a contribution's REPLACE where the mark left
// the byte as it was), 2 other.
enum N5StCls : uint8_t { kStClsFF = 0, kStClsToFF, kStClsOther, kStClsCount };
inline constexpr const char* kStClsNames[kStClsCount] = {"ff_to_x", "x_to_ff", "other"};
inline uint8_t N5StClass(uint32_t ref, uint32_t before) {
  ref &= 0xFFu;
  before &= 0xFFu;
  return before == 0xFFu ? kStClsFF : ref == 0xFFu ? kStClsToFF : kStClsOther;
}
struct N5StFirst {
  bool valid = false;       // a differing px with a key (x, y < kN5StKeyDim)
  bool consistent = true;   // both keys name the same px (always, unless the words are damaged)
  int32_t x = -1, y = -1, ref = -1, before = -1;
  uint8_t cls = kStClsCount;
};
inline N5StFirst N5DecodeStFirst(uint32_t ref_key, uint32_t before_key) {
  N5StFirst f;
  if (ref_key == 0xFFFFFFFFu || before_key == 0xFFFFFFFFu) return f;
  f.consistent = (ref_key >> 10) == (before_key >> 10);
  f.valid = f.consistent;
  f.x = int32_t(N5StKeyX(ref_key));
  f.y = int32_t(N5StKeyY(ref_key));
  f.ref = int32_t(N5StKeyByte(ref_key));
  f.before = int32_t(N5StKeyByte(before_key));
  f.cls = N5StClass(uint32_t(f.ref), uint32_t(f.before));
  return f;
}
// The shader's stencil term on the CPU (host tests; n5_cmp.comp mirrors it): REF / BEFORE bytes of a w x h eye, the
// window [x0, x1) x [y0, y1); adds to words that start at N5CmpInitWord.
inline void N5CmpStencilCpu(const uint8_t* ref, const uint8_t* before, uint32_t w, uint32_t h, const int32_t win[4],
                            uint32_t* words) {
  for (uint32_t y = 0; y < h; ++y)
    for (uint32_t x = 0; x < w; ++x) {
      const uint32_t r = ref[size_t(y) * w + x], b = before[size_t(y) * w + x];
      if (r == b) continue;
      ++words[kCwStencil];
      if (int32_t(x) >= win[0] && int32_t(y) >= win[1] && int32_t(x) < win[2] && int32_t(y) < win[3]) ++words[kCwStWin];
      ++words[kCwStClsFF + N5StClass(r, b)];
      words[kCwStBits] |= r ^ b;
      if (x < kN5StKeyDim && y < kN5StKeyDim) {
        words[kCwStRefKey] = std::min(words[kCwStRefKey], N5StKey(x, y, r));
        words[kCwStBeforeKey] = std::min(words[kCwStBeforeKey], N5StKey(x, y, b));
      }
      words[kCwStX0] = std::min(words[kCwStX0], x);
      words[kCwStY0] = std::min(words[kCwStY0], y);
      words[kCwStX1] = std::max(words[kCwStX1], x);
      words[kCwStY1] = std::max(words[kCwStY1], y);
    }
}
// the first cov_miss px and the D/S twin's depth bits there (words 53..56); valid: the four keys are set and name
// the same px (always, unless the words are damaged). depth_bits 0xFFFFFFFF: the depth was not bound.
struct N5CovFirst {
  bool valid = false, consistent = true;
  int32_t x = -1, y = -1;
  uint32_t depth_bits = 0xFFFFFFFFu;
};
// base: kCwCovKey0 (the first cov_miss px, any window) or kCwExtKey0 (the first cov_extra px in the window).
inline N5CovFirst N5DecodeCovFirst(const uint32_t* w /* the 64 result words */, uint32_t base = kCwCovKey0) {
  N5CovFirst f;
  for (uint32_t i = 0; i < 4; ++i)
    if (w[base + i] == 0xFFFFFFFFu) return f;
  for (uint32_t i = 1; i < 4; ++i)
    if ((w[base + i] >> 10) != (w[base] >> 10)) f.consistent = false;
  if (!f.consistent) return f;
  f.valid = true;
  f.x = int32_t(N5StKeyX(w[base]));
  f.y = int32_t(N5StKeyY(w[base]));
  f.depth_bits = 0;
  for (uint32_t i = 0; i < 4; ++i) f.depth_bits |= N5StKeyByte(w[base + i]) << (8u * i);
  return f;
}
// The compare's cov_miss key term on the CPU (host tests; n5_cmp.comp mirrors it): a missed px (x, y) and its depth.
// base kCwExtKey0: the cov_extra key term (the shader feeds it extra px inside the window only).
inline void N5CmpCovKeyCpu(uint32_t x, uint32_t y, uint32_t depth_bits, uint32_t* words, uint32_t base = kCwCovKey0) {
  if (x >= kN5StKeyDim || y >= kN5StKeyDim) return;
  for (uint32_t i = 0; i < 4; ++i)
    words[base + i] = std::min(words[base + i], N5StKey(x, y, (depth_bits >> (8u * i)) & 0xFFu));
}
// The compare's cov_extra key term on the CPU (n5_cmp.comp mirrors it): an extra px (x, y) - N5 moved it > 2 ULP
// from BEFORE, REF bit-equal to BEFORE - feeds words 60..63 only inside the window [x0, x1) x [y0, y1).
inline void N5CmpExtraKeyCpu(uint32_t x, uint32_t y, uint32_t depth_bits, const int32_t win[4], uint32_t* words) {
  if (int32_t(x) < win[0] || int32_t(y) < win[1] || int32_t(x) >= win[2] || int32_t(y) >= win[3]) return;
  N5CmpCovKeyCpu(x, y, depth_bits, words, kCwExtKey0);
}
inline constexpr uint32_t kN5LostUlp = 16u;
// The coverage budget of one sample (cov_* / lost / gain did not gate anything): window pixels with light on one side
// only (> 2 ULP from BEFORE, the other side exactly BEFORE) or one-sided by > kN5LostUlp, at most kN5CovBudget x lit
// window px. Not part of the per-sample verdict (a calibration question must not latch L off); run_validate gates it
// over the run (`cov`).
inline constexpr double kN5CovBudget = 1e-4;
// ULP bins: 0, 1, 2, 3-4, 5-8, 9-16, 17-32, 33-64, 65-256, 257-1024, > 1024, class mismatch (NaN / inf vs finite)
inline constexpr uint32_t kN5HistUpper[kN5HistBins] = {0, 1, 2, 4, 8, 16, 32, 64, 256, 1024, 65535, 0xFFFFFFFFu};
inline uint32_t N5UlpBin(uint32_t u) {
  for (uint32_t b = 0; b < kN5HistBins; ++b)
    if (u <= kN5HistUpper[b]) return b;
  return kN5HistBins - 1;
}
// fp16 ordered-integer distance (value-equal +-0: distance 0); a NaN / inf on one side only = class mismatch.
inline uint32_t N5Ord16(uint32_t h) {
  h &= 0xFFFFu;
  return (h & 0x8000u) ? 0x8000u - (h & 0x7FFFu) : 0x8000u + h;
}
inline bool N5NonFinite16(uint32_t h) { return (h & 0x7C00u) == 0x7C00u; }
inline uint32_t N5Ulp16(uint32_t a, uint32_t b) {
  if (N5NonFinite16(a) != N5NonFinite16(b)) return 0xFFFFFFFFu;
  if (N5NonFinite16(a)) return (a & 0xFFFFu) == (b & 0xFFFFu) ? 0u : 0xFFFFFFFFu;
  const uint32_t x = N5Ord16(a), y = N5Ord16(b);
  return x > y ? x - y : y - x;
}
struct N5CmpStats {
  uint64_t px = 0, lit = 0, lit_win = 0, lit_per = 0, diff = 0, exact_lit = 0, cov_miss = 0, cov_extra = 0, a_diff = 0,
           stencil = 0, cls = 0, cov_miss_win = 0, cov_extra_win = 0, lost_win = 0, gain_win = 0;
  uint32_t max_win = 0, max_per = 0, first = 0xFFFFFFFFu;
  std::array<uint64_t, kN5HistBins> hist_win{}, hist_per{};
  // the stencil diagnostics: the first differing px, the counts by N5StCls, the OR of the byte XORs, the window
  // count, the bounding box (st_box_ok false: none)
  N5StFirst st_first;
  std::array<uint64_t, kStClsCount> st_cls{};
  uint32_t st_bits = 0;
  uint64_t st_win = 0;
  bool st_box_ok = false;
  uint32_t st_box[4] = {0, 0, 0, 0};
  // the first px whose RGB differs REF vs ALT (word 13, y << 16 | x; -1: none) and the first cov_miss px with the D/S
  // twin's depth there (words 53..56)
  int32_t rgb_x = -1, rgb_y = -1;
  N5CovFirst cov_first;
  N5CovFirst extra_first;  // the first cov_extra px in the window (words 60..63)
  // the sentinel px's fp16 R bits (sent_valid: the compare saw the px; -1 otherwise)
  bool sent_valid = false;
  int32_t sent_alt = -1, sent_before = -1, sent_ref = -1;
  // the tolerance's count: px whose RGB differs REF vs ALT by more than kN5TolUlp (histogram bins 4..11, the class
  // mismatches included) in the window / the periphery; d4 = both (the whole eye)
  uint64_t d4_win = 0, d4_per = 0, d4 = 0;
  // the whole-lamp term (N5ParseLampWords; n = 0: not measured)
  struct WholeLamp {
    uint32_t n = 0;      // lamps with a rect
    uint32_t lost = 0;   // title light above the tolerance on >= kN5TolLampMinT4 exclusive px, N5 light on none
    uint32_t alive = 0;  // N5 light on an exclusive px
    uint32_t undec = 0;  // no exclusive evidence (no exclusive px, or the title lit fewer than kN5TolLampMinT4 of
                         // them above the tolerance)
    int32_t first = -1;  // the first lost lamp (chunk position) and its t4
    uint32_t first_t4 = 0;
    std::array<int32_t, 4> lost_pos{-1, -1, -1, -1};  // the first four lost lamps
  } wl;
  // va (kCwVaT4 / kCwVaN4): lit px more than kN5TolUlp from BEFORE on REF / on ALT (va_ok: read from a whole eye's
  // words - N5ParseCmp(w, lamps))
  bool va_ok = false;
  uint64_t va_t4 = 0, va_n4 = 0;
  // c2's probe over its dropped lamp's rect (kCwProbeT4 / N5 / Lit; 0 when no probe)
  uint64_t probe_t4 = 0, probe_n5 = 0, probe_lit = 0;
  // d8 = the lit px more than 2 x kN5TolUlp (8) ULP apart, the window and the periphery (histogram bins
  // kN5R8D8Bin..11, class mismatches - bin 11 - included): on the twin compare dm a px of d8 that REF holds within
  // kN5TolUlp of ALT0 (not a px of o0's d4) is > kN5TolUlp from ALT, so REF vs ALT must see it
  uint64_t d8 = 0;
};
// the first histogram bin above the tolerance (kN5HistUpper[3] = 4: bins 4..11 are > 4 ULP)
inline constexpr uint32_t kN5TolBin = 4u;
static_assert(kN5HistUpper[kN5TolBin - 1] == kN5TolUlp && kN5HistUpper[kN5TolBin] > kN5TolUlp,
              "The tolerance bin edge is kN5TolUlp");
inline uint64_t N5AboveTol(const std::array<uint64_t, kN5HistBins>& h) {
  uint64_t n = 0;
  for (uint32_t b = kN5TolBin; b < kN5HistBins; ++b) n += h[b];
  return n;
}
// the first bin above 2 x kN5TolUlp (kN5HistUpper[4] = 8: bins 5..11 are > 8 ULP)
inline constexpr uint32_t kN5R8D8Bin = 5u;
static_assert(kN5HistUpper[kN5R8D8Bin - 1] == 2u * kN5TolUlp && kN5HistUpper[kN5R8D8Bin] > 2u * kN5TolUlp,
              "The d8 bin edge is 2 x kN5TolUlp");
inline uint64_t N5AboveD8(const std::array<uint64_t, kN5HistBins>& h) {
  uint64_t n = 0;
  for (uint32_t b = kN5R8D8Bin; b < kN5HistBins; ++b) n += h[b];
  return n;
}
// the lamp words of one eye (kCwLampBase.., n lamps) -> the whole-lamp term. A lamp is LOST when the title moved at
// least kN5TolLampMinT4 px exclusive to its rect by more than the tolerance (was t4 > 0) and N5 moved none of its
// exclusive px (n5 = 0); ALIVE when N5 lit an exclusive px; else undecidable here (the px budget still applies). A
// lamp whose rect is the whole image or unknown has the empty rect (N5WholeLampRects): no exclusive px, undecidable,
// and it never takes exclusivity from the others.
inline N5CmpStats::WholeLamp N5ParseLampWords(const uint32_t* w /* one eye's kN5CmpEyeWords */, uint32_t n) {
  N5CmpStats::WholeLamp r;
  r.n = std::min(n, kN5CmpMaxLamps);
  for (uint32_t k = 0; k < r.n; ++k) {
    const uint32_t* l = w + kCwLampBase + kN5CmpLampStride * k;
    if (l[3]) {
      ++r.alive;
    } else if (l[2] >= kN5TolLampMinT4) {
      if (r.lost < r.lost_pos.size()) r.lost_pos[r.lost] = int32_t(k);
      if (!r.lost) {
        r.first = int32_t(k);
        r.first_t4 = l[2];
      }
      ++r.lost;
    } else {
      ++r.undec;
    }
  }
  return r;
}
inline N5CmpStats N5ParseCmp(const uint32_t* w) {
  N5CmpStats s;
  s.px = w[kCwPx];
  s.lit = w[kCwLit];
  s.lit_win = w[kCwLitWin];
  s.lit_per = w[kCwLitPer];
  s.diff = w[kCwDiff];
  s.exact_lit = w[kCwExactLit];
  s.cov_miss = w[kCwCovMiss];
  s.cov_extra = w[kCwCovExtra];
  s.a_diff = w[kCwADiff];
  s.stencil = w[kCwStencil];
  s.max_win = w[kCwMaxWin];
  s.max_per = w[kCwMaxPer];
  s.cls = w[kCwClass];
  s.first = w[kCwFirst];
  s.cov_miss_win = w[kCwCovMissWin];
  s.cov_extra_win = w[kCwCovExtraWin];
  s.lost_win = w[kCwLostWin];
  s.gain_win = w[kCwGainWin];
  if (s.stencil) s.st_first = N5DecodeStFirst(w[kCwStRefKey], w[kCwStBeforeKey]);
  for (uint32_t c = 0; c < kStClsCount; ++c) s.st_cls[c] = w[kCwStClsFF + c];
  s.st_bits = w[kCwStBits];
  s.st_win = w[kCwStWin];
  s.st_box_ok = s.stencil && w[kCwStX0] != 0xFFFFFFFFu && w[kCwStX1] >= w[kCwStX0] && w[kCwStY1] >= w[kCwStY0];
  if (s.st_box_ok) {
    s.st_box[0] = w[kCwStX0];
    s.st_box[1] = w[kCwStY0];
    s.st_box[2] = w[kCwStX1];
    s.st_box[3] = w[kCwStY1];
  }
  if (s.first != 0xFFFFFFFFu) {
    s.rgb_x = int32_t(s.first & 0xFFFFu);
    s.rgb_y = int32_t(s.first >> 16);
  }
  s.cov_first = N5DecodeCovFirst(w);
  s.extra_first = N5DecodeCovFirst(w, kCwExtKey0);
  if ((w[kCwSentAlt] & 0x10000u) && (w[kCwSentBefore] & 0x10000u) && (w[kCwSentRef] & 0x10000u)) {
    s.sent_valid = true;
    s.sent_alt = int32_t(w[kCwSentAlt] & 0xFFFFu);
    s.sent_before = int32_t(w[kCwSentBefore] & 0xFFFFu);
    s.sent_ref = int32_t(w[kCwSentRef] & 0xFFFFu);
  }
  for (uint32_t b = 0; b < kN5HistBins; ++b) {
    s.hist_win[b] = w[kCwHistWin + b];
    s.hist_per[b] = w[kCwHistPer + b];
  }
  s.d4_win = N5AboveTol(s.hist_win);
  s.d4_per = N5AboveTol(s.hist_per);
  s.d4 = s.d4_win + s.d4_per;
  s.d8 = N5AboveD8(s.hist_win) + N5AboveD8(s.hist_per);
  return s;
}
// one eye's result words with the lamp words (`lamps` lamps with a rect; 0: the term was off)
inline N5CmpStats N5ParseCmp(const uint32_t* w, uint32_t lamps) {
  N5CmpStats s = N5ParseCmp(w);
  if (lamps) s.wl = N5ParseLampWords(w, lamps);
  s.va_ok = true;  // (the eye's words hold va)
  s.va_t4 = w[kCwVaT4];
  s.va_n4 = w[kCwVaN4];
  s.probe_t4 = w[kCwProbeT4];
  s.probe_n5 = w[kCwProbeN5];
  s.probe_lit = w[kCwProbeLit];
  return s;
}
// The ULP bound at quantile q (0..1) of a histogram: the upper edge of the bin holding it (conservative); 0 if empty.
inline uint32_t N5Quantile(const std::array<uint64_t, kN5HistBins>& h, double q) {
  uint64_t n = 0;
  for (uint64_t c : h) n += c;
  if (!n) return 0;
  const double target = q * double(n);
  uint64_t acc = 0;
  for (uint32_t b = 0; b < kN5HistBins; ++b) {
    acc += h[b];
    if (double(acc) >= target) return kN5HistUpper[b];
  }
  return kN5HistUpper[kN5HistBins - 1];
}
// the size-invariant p99 of the PASS rule: the quantile over max(n, kN5P99Floor) px, the missing ones counted bit-exact
// (bin 0). For n >= kN5P99Floor it is N5Quantile itself (no large-sample verdict changes); a smaller sample keeps the
// same absolute budget the floor sample has: p99 <= 4 iff at most kN5P99Floor / 100 = 50 window px are above 4 ULP.
// Why: the device's large PASS samples carry the same handful of outlier px (max_win 23..5340, 123 samples of >= 10k
// lit px provably > 50 px above 4 ULP) that FAILed samples of ~300 lit px on the plain p99 (<= 20 px above 4 ULP).
// 5000: above the 2000 that clears them, below the 10000 at which a 100 px outlier patch on a small sample (the
// negative control) would pass, and a lost-light FAIL (>= 129 px above 4 ULP) keeps a 2.6x margin. (N5JudgeExact only,
// the old= of the line; under the tolerance a V-zero sample is INVALID without a sentinel proof that V ran - that build
// had no sentinel - and judged, a FAIL, with sent=ok: N5VZeroOf.)
inline constexpr uint64_t kN5P99Floor = 5000u;
// The per-sample extra-light count's bound: a judged sample with more than kN5LExtraMax extra window px
// (cov_extra_win) is counted by the validator - a NOTE (quest/tools/m49/run_validate.py N5_L_EXTRA_MAX - its
// selftest reads this line), and the renderer names the lamp of every such sample (n5_l.inc cover_log kind=extra):
// one constant.
inline constexpr uint64_t kN5LExtraMax = 8u;
inline uint32_t N5QuantileFloored(const std::array<uint64_t, kN5HistBins>& h, double q, uint64_t floor_px) {
  uint64_t n = 0;
  for (uint64_t c : h) n += c;
  if (!n || n >= floor_px) return N5Quantile(h, q);  // (empty: 0, as N5Quantile - VACUOUS decides such a sample)
  std::array<uint64_t, kN5HistBins> g = h;
  g[0] += floor_px - n;
  return N5Quantile(g, q);
}
// the floor forgives precision outliers, never missing light: a sample with any window px whose light is missing on the
// N5 side (cov_miss_win: REF lit, ALT == BEFORE - a tile / bin / lamp miss; lost_win: REF above ALT by > 16 ULP - a
// lamp lost where another one lights the px) keeps the plain p99. Without this a small lamp lost from a small sample
// (<= 50 px above 4 ULP) PASSed: the per-sample verdict reads no coverage term and run_validate's coverage gate sums
// 1e-4 x the lit px of EVERY PASS sample of the eye (~1e8+ px on a drive), far above such a loss. Device data (/25, 9
// oracle runs): the small PASS samples carry cov_miss_win 0 and lost_win <= 1, the two small FAILs the floor clears
// (f=34393 / f=27813) carry 0 / 0 - no verdict there moves; the lost-light FAIL f=27239 stays FAIL under this exact
// rule (under the tolerance see N5VZeroOf).
inline bool N5FloorAllowed(const N5CmpStats& s) { return s.cov_miss_win == 0 && s.lost_win == 0; }
// (moved above N5Judge, which reads them)
// The sentinel per eye: off (none armed), unseen (armed, the compare did not see the px - or BEFORE there is inf /
// NaN, where + value cannot move the bits), ok (ALT != BEFORE: V's fragment ran into H'), miss (ALT == BEFORE: V
// rasterised nothing there - must-zero).
enum N5SentState : uint8_t { kSentOff = 0, kSentUnseen, kSentOk, kSentMiss, kSentCount };
inline constexpr const char* kSentNames[kSentCount] = {"off", "unseen", "ok", "miss"};
inline bool N5Half16NotFinite(int32_t bits) { return (uint32_t(bits) & 0x7C00u) == 0x7C00u; }
inline N5SentState N5SentinelState(bool armed, const N5CmpStats& st) {
  if (!armed) return kSentOff;
  if (!st.sent_valid || N5Half16NotFinite(st.sent_before)) return kSentUnseen;
  return st.sent_alt != st.sent_before ? kSentOk : kSentMiss;
}
// The V-zero shape: the title lit px and N5 added nothing anywhere. With ALT == BEFORE everywhere every lit px is REF's
// alone: none bit-exact, no extra / gained light, and a cov_miss wherever REF moved > 2 ULP: at least 90 % of the lit
// px.
inline bool N5VZeroShape(const N5CmpStats& st) {
  return st.lit > 0 && st.exact_lit == 0 && st.cov_extra == 0 && st.gain_win == 0 && st.cov_miss * 10 >= st.lit * 9;
}
// V zero is an oracle failure: a sample whose V draw is ZERO - V's sentinel missed H' (sent=miss: V's fragments never
// reached H'), or the V-zero shape while the sentinel cannot say whether V ran (off / unseen) - is INVALID (N5Judge's
// vzero), never a FAIL of L, never a proof. With sent=ok V provably ran into H': the shape then is N5 lighting
// nothing where the title lit - every lamp of the chunk lost whole (FAIL; the c9 / c3 / c2 damage looks exactly like
// it: CONTROL_OK) - judged, not INVALID (an earlier build made it INVALID, which turned ~99 % of c9's CONTROL_OK into
// INVALID and hid a chunk-wide light loss). run_validate mirrors it (n5_l_vzero_sample) from sent= and the l-sample
// counters; the l-vzero kind=fail line is written for both.
inline bool N5VZeroOf(N5SentState ss, const N5CmpStats& st) {
  return ss == kSentMiss || (ss != kSentOk && N5VZeroShape(st));
}
// Verdicts of one eye. N5Judge is THE TOLERANCE (kN5TolUlp / kN5TolPxDen, the whole-lamp term); the earlier
// exact-class rule is N5JudgeExact (PASS rule: window RGB p99 <= 4 ULP and d810 stencil equal - the p99 over at least
// kN5P99Floor px, N5QuantileFloored; VACUOUS = nothing lit in the window): kept for the l-sample line's old= and the
// informative flags. INFO = an informative control sample: c8 (reverse) and c4's left eye - never a proof, never
// BLIND.
enum N5LVerdict : uint8_t {
  kLvPass = 0, kLvFail, kLvControlOk, kLvControlBlind, kLvInvalid, kLvVacuous, kLvInfo, kLvCount
};
inline constexpr const char* kLVerdictNames[kLvCount] = {"PASS", "FAIL", "CONTROL_OK", "CONTROL_BLIND", "INVALID",
                                                         "VACUOUS", "INFO"};
struct N5LJudge {
  N5LVerdict v = kLvInvalid;
  uint32_t p50 = 0, p99 = 0, p999 = 0, p99_per = 0;
  uint32_t p99f = 0;         // the window p99 over max(lit_win, kN5P99Floor) px: the one tol_pass reads (= p99
                             // when the sample misses light, N5FloorAllowed)
  bool tol_pass = false;     // the class: window p99f <= 4, no class mismatch and stencil equal
  bool strict_pass = false;  // bit exact on every lit pixel and stencil equal
  bool ext_pass = false;     // the proposed additions: p99.9 <= 16, max <= 64, cov_miss = cov_extra = 0
  bool cov_pass = false;     // the coverage budget (kN5CovBudget; run_validate's `cov` gate)
  uint64_t cov_bad = 0;      // window px against the budget (cov_miss_win + cov_extra_win + lost_win + gain_win)
  // the tolerance (N5Judge): d4 = eye px above kN5TolUlp, d4_max = N5TolMax(px); lamp_lost = the whole-lamp term found
  // a lost lamp; tol4_pass = d4 <= d4_max and no lamp lost; vzero = V's draw is zero (N5VZeroOf: a sentinel miss, or
  // the V-zero shape without a sentinel proof that V ran) - an oracle failure, INVALID; v_exact = the earlier rule's
  // verdict (old=)
  // chunk_lost = the V-zero shape with sent=ok (V ran into H', N5 lit nothing where the title moved at least
  // kN5TolLampMinT4 px by more than the tolerance): every lamp of the chunk lost whole - part of lamp_lost
  uint64_t d4 = 0, d4_max = 0;
  bool lamp_lost = false, tol4_pass = false, vzero = false, chunk_lost = false;
  N5LVerdict v_exact = kLvInvalid;
  uint8_t noreach = 0;  // N5DNoReach: why a D control's BLIND became VACUOUS (0: it did not)
  uint8_t r8 = 0;       // N5DR8: the undamaged twin's verdict on a D control sample (0: not measured)
};
// eye: 0 left, 1 right (c4 damages the right eye only: its LEFT eye is INFO). reads_s5: the sampled list reads carrier
// stage 5 - c9 damages only that fetch, so on a list without it the sample is VACUOUS (never BLIND, no proof).
inline N5LJudge N5JudgeExact(const N5CmpStats& s, uint32_t control, bool unavailable, uint32_t eye = 0,
                             bool reads_s5 = true) {
  N5LJudge j;
  if (unavailable || !s.px) {
    j.v = kLvInvalid;
    return j;
  }
  j.p50 = N5Quantile(s.hist_win, 0.5);
  j.p99 = N5Quantile(s.hist_win, 0.99);
  j.p999 = N5Quantile(s.hist_win, 0.999);
  j.p99_per = N5Quantile(s.hist_per, 0.99);
  // (p99f <= p99; equal for lit_win >= the floor; equal when the sample misses light)
  j.p99f = N5FloorAllowed(s) ? N5QuantileFloored(s.hist_win, 0.99, kN5P99Floor) : j.p99;
  j.tol_pass = s.stencil == 0 && s.cls == 0 && j.p99f <= 4;
  j.strict_pass = s.stencil == 0 && s.exact_lit == s.lit;
  j.ext_pass = j.tol_pass && j.p999 <= 16 && s.max_win <= 64 && s.cov_miss == 0 && s.cov_extra == 0;
  j.cov_bad = s.cov_miss_win + s.cov_extra_win + s.lost_win + s.gain_win;
  j.cov_pass = double(j.cov_bad) <= std::floor(kN5CovBudget * double(s.lit_win));
  if (control == kCtlReverse || (control == kCtlRightEye && eye == 0)) {
    j.v = kLvInfo;  // (informative only - its outcome proves nothing about the compare's power)
    return j;
  }
  // VACUOUS only when the sample holds NO evidence: nothing lit in the window AND the stencil equal AND no class
  // mismatch. A d810 byte left off the title (C3) or a NaN / inf on one side only is evidence whatever is lit: such a
  // sample is judged (tol_pass is false: a FAIL, CONTROL_OK for a control).
  if ((!s.lit_win && !s.stencil && !s.cls) || (control == kCtlS806Inv && !reads_s5)) {
    // (nothing lit IN THE WINDOW - the p99 would come from an empty histogram; c9 on a list that never fetches 806
    // damages nothing)
    j.v = kLvVacuous;  // (counted, never a PASS)
    return j;
  }
  if (control == kCtlNone) j.v = j.tol_pass ? kLvPass : kLvFail;
  else j.v = j.tol_pass && j.cov_pass ? kLvControlBlind : kLvControlOk;  // c1..c7 must FAIL (class or coverage)
  // a control whose damage the plain p99 sees (p99 > 4) but the floor forgives (<= 50 px above 4 ULP on a sample of <
  // kN5P99Floor lit px, no coverage / class / stencil evidence): the PASS rule is blind there BY DESIGN, so the sample
  // is no evidence of the compare's power either way - VACUOUS (counted, never a proof), not BLIND (which fails the
  // milestone). c1 (v4 x 1.02, ~8-16 ULP, no coverage) on small lamps. A BLIND the plain p99 would also give (p99 <= 4)
  // stays BLIND.
  if (j.v == kLvControlBlind && j.p99 > 4) j.v = kLvVacuous;
  return j;
}
// THE VERDICT of one eye: the tolerance.
//   INVALID: unavailable / nothing compared, or vzero (N5VZeroOf: V's draw is zero - a sentinel miss, or N5VZeroShape
//            while the sentinel cannot prove V ran (off / unseen); an oracle failure, never a FAIL of L, never a proof
//            - on controls too: a control whose V never rasterised proves nothing). The V-zero shape WITH sent=ok is no
//            oracle failure: V ran into H' and N5 lit nothing - every lamp of the chunk lost whole, judged below (FAIL;
//            CONTROL_OK for c9 / c3 / c2, whose damage looks exactly like that);
//   INFO:    c8, c4's left eye (as before);
//   VACUOUS: nothing lit in the whole eye (no colour evidence; a stencil-only difference is no evidence any more), or
//            c9 on a list that reads no 806 (as before);
//   ctl=none: FAIL iff more than N5TolMax(px) eye px differ by more than kN5TolUlp (window + periphery, class
//            mismatches included) or a chunk lamp is lost whole (wl.lost, or chunk_lost: the V-zero shape with sent=ok
//            and d4 >= kN5TolLampMinT4 - every lamp lost); else PASS. The d810 stencil, the window p99, the coverage
//            counters and G7's extra light do not decide it (logged as before);
//   controls: CONTROL_OK iff the tolerance FAILs; else BLIND when even the exact class did not see the damage (window /
//            periphery p99 <= 4, no class mismatch, the coverage budget kept), VACUOUS when it did (the tolerance is
//            blind to it by design: no proof either way - the rule carried over).
// `sent` = the eye's sentinel state (N5SentinelState; the host tests' default kSentOk: V provably ran).
inline N5LJudge N5Judge(const N5CmpStats& s, uint32_t control, bool unavailable, uint32_t eye = 0, bool reads_s5 = true,
                        N5SentState sent = kSentOk) {
  N5LJudge j = N5JudgeExact(s, control, unavailable, eye, reads_s5);
  j.v_exact = j.v;
  if (unavailable || !s.px) {
    j.v = kLvInvalid;
    return j;
  }
  j.d4 = s.d4;
  j.d4_max = N5TolMax(s.px);
  j.chunk_lost = sent == kSentOk && N5VZeroShape(s) && s.d4 >= kN5TolLampMinT4;
  j.lamp_lost = s.wl.lost > 0 || j.chunk_lost;
  j.tol4_pass = j.d4 <= j.d4_max && !j.lamp_lost;
  if (N5VZeroOf(sent, s)) {
    j.vzero = true;
    j.v = kLvInvalid;
    return j;
  }
  if (control == kCtlReverse || (control == kCtlRightEye && eye == 0)) {
    j.v = kLvInfo;
    return j;
  }
  if (!s.lit || (control == kCtlS806Inv && !reads_s5)) {
    j.v = kLvVacuous;
    return j;
  }
  if (control == kCtlNone) {
    j.v = j.tol4_pass ? kLvPass : kLvFail;
  } else if (!j.tol4_pass) {
    j.v = kLvControlOk;
  } else {
    const bool seen = j.p99 > 4 || j.p99_per > 4 || s.cls || !j.cov_pass;
    j.v = seen ? kLvVacuous : kLvControlBlind;
  }
  return j;
}
struct N5LTally {
  uint64_t n[kLvCount] = {};
  uint64_t pass_eye[2] = {}, ok_eye[2] = {}, eye[2] = {};
  uint64_t strict_pass = 0;
  void Add(const N5LJudge& j, uint32_t e) {
    ++n[j.v];
    if (j.strict_pass && j.v != kLvVacuous && j.v != kLvInvalid && j.v != kLvInfo) ++strict_pass;
    if (e < 2) {
      ++eye[e];
      if (j.v == kLvPass) ++pass_eye[e];
      if (j.v == kLvControlOk) ++ok_eye[e];
    }
  }
  // "P/F/OK/BLIND/INVALID/VACUOUS/INFO,L<n>,R<n>,pass=L:R,ok=L:R,strict=<n>"
  std::string Text() const {
    std::string s;
    for (uint32_t v = 0; v < kLvCount; ++v) s += (v ? "/" : "") + std::to_string(n[v]);
    s += ",L" + std::to_string(eye[0]) + ",R" + std::to_string(eye[1]) + ",pass=" + std::to_string(pass_eye[0]) + ":" +
         std::to_string(pass_eye[1]) + ",ok=" + std::to_string(ok_eye[0]) + ":" + std::to_string(ok_eye[1]) +
         ",strict=" + std::to_string(strict_pass);
    return s;
  }
};


// ---- O-N5 V zero: the diagnostics of a V draw that added no light at all ---------------------------------------
// The first lit sample of a process can fail with cov_miss = lit in both eyes and cov_extra 0: N5's V draw into H'
// added nothing, while the bin / tile path passes at the missed px. Nothing here decides a verdict; n5_l.inc logs these
// facts ("n5 l-vzero") and counts the must-zero ones (the n5 line's vz=).
//
// The sentinel: V's own copy of the list (never a live chunk's: their header word 7 stays 0) carries kN5SentinelMagic,
// a px and a value in header vec4 7; n5_lamps.frag replaces that px's sum with (value, 0, 0, 0) after everything else
// (no early exit: the quad's derivatives stay intact), so ALT != BEFORE there iff V's fragment ran into H'. n5_cmp.comp
// gets the px in push word 3 (N5SentinelPush), keeps it out of every word but px and stores the three fp16 R bits in
// words 57..59 (kCwSent*).
inline constexpr uint32_t kN5SentFlag = 0x10000u;
inline constexpr uint32_t kN5SentinelMagic = 0x544E4553u;  // "SENT"
inline constexpr uint32_t kN5SentinelWord = 7u * 4u;       // header vec4 7: magic, x, y, value bits
// 4096, not 1: V blends ONE / ONE, so ALT = BEFORE + value; + 1 is lost to rounding on a bright px (fp16 spacing 2
// from 2048, R11G11B10's from 128), + 4096 moves every finite BEFORE (more than half the fp16 spacing anywhere;
// above 61408 it overflows to inf - different bits too). The px is out of the compare's RGB terms.
inline constexpr float kN5SentinelValue = 4096.0f;
static_assert(kN5SentinelWord + 4u <= kN5HdrVec4 * 4u, "the sentinel sits in the header's last vec4 (unused by the packer)");

// The scissor a re-record's BindCommonDrawState applies (graphics_system.cpp, the N5 branch of raw_scissor): the raw
// window scissor clamped to the logical extent, scaled to physical px (ScaleCoordinateFloor / Ceil). Zero area = the
// draw rasterises nothing (n5_l.inc refuses it: l_zsc).
struct N5PxRect {
  int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool Empty() const { return x1 <= x0 || y1 <= y0; }
};
inline int32_t N5ScaleFloor(int32_t v, uint32_t logical, uint32_t physical) {
  if (v <= 0 || !logical || logical == physical) return v;
  return int32_t((uint64_t(uint32_t(v)) * physical) / logical);
}
inline int32_t N5ScaleCeil(int32_t v, uint32_t logical, uint32_t physical) {
  if (v <= 0 || !logical || logical == physical) return v;
  return int32_t((uint64_t(uint32_t(v)) * physical + logical - 1) / logical);
}
inline N5PxRect N5EffectiveScissor(const std::array<int32_t, 4>& raw, uint32_t lw, uint32_t lh, uint32_t w, uint32_t h) {
  const int32_t l = std::clamp(raw[0], int32_t(0), int32_t(lw));
  const int32_t t = std::clamp(raw[1], int32_t(0), int32_t(lh));
  const int32_t r = std::clamp(raw[2], l, int32_t(lw));
  const int32_t b = std::clamp(raw[3], t, int32_t(lh));
  return {N5ScaleFloor(l, lw, w), N5ScaleFloor(t, lh, h), N5ScaleCeil(r, lw, w), N5ScaleCeil(b, lh, h)};
}
// The sentinel px: the centre of the effective scissor intersected with both eyes' windows (fractions x0, y0, x1, y1
// of the eye image, quest_stereo::NdEyeClipInfo; the stereo tape may clip an eye's scope to its window), inside the
// w x h image and the compare's key range. False: no px qualifies (no sentinel armed: sent=off).
inline bool N5SentinelPx(const N5PxRect& sc, const float wl[4], const float wr[4], uint32_t w, uint32_t h, int32_t& x,
                         int32_t& y) {
  int32_t x0 = std::max(sc.x0, 0), y0 = std::max(sc.y0, 0);
  int32_t x1 = std::min(sc.x1, int32_t(w)), y1 = std::min(sc.y1, int32_t(h));
  for (const float* f : {wl, wr}) {
    if (!f) continue;
    x0 = std::max(x0, int32_t(std::ceil(f[0] * float(w))));
    y0 = std::max(y0, int32_t(std::ceil(f[1] * float(h))));
    x1 = std::min(x1, int32_t(std::floor(f[2] * float(w))));
    y1 = std::min(y1, int32_t(std::floor(f[3] * float(h))));
  }
  x1 = std::min(x1, int32_t(kN5StKeyDim));
  y1 = std::min(y1, int32_t(kN5StKeyDim));
  if (x1 <= x0 || y1 <= y0) return false;
  x = x0 + (x1 - x0) / 2;
  y = y0 + (y1 - y0) / 2;
  return true;
}
// n5_cmp.comp push word 3: bit 31 armed, bits 11..21 y, 0..10 x (0: none).
inline uint32_t N5SentinelPush(int32_t x, int32_t y) {
  if (x < 0 || y < 0 || x >= int32_t(kN5StKeyDim) || y >= int32_t(kN5StKeyDim)) return 0u;
  return 0x80000000u | (uint32_t(y) << 11) | uint32_t(x);
}
inline void N5SentinelArm(uint32_t* words, int32_t x, int32_t y) {
  float v = kN5SentinelValue;
  uint32_t vb;
  std::memcpy(&vb, &v, 4);
  words[kN5SentinelWord + 0] = kN5SentinelMagic;
  words[kN5SentinelWord + 1] = uint32_t(x);
  words[kN5SentinelWord + 2] = uint32_t(y);
  words[kN5SentinelWord + 3] = vb;
}
inline bool N5SentinelArmed(const uint32_t* words) { return words[kN5SentinelWord] == kN5SentinelMagic; }
// The compare's sentinel term on the CPU (host tests; n5_cmp.comp mirrors it): true = (x, y) is the armed sentinel px
// (its fp16 R bits stored, the caller leaves it out of the RGB words; alpha / stencil keep it).
inline bool N5CmpSentinelCpu(uint32_t push, uint32_t x, uint32_t y, uint32_t alt_r, uint32_t before_r, uint32_t ref_r,
                             uint32_t* words) {
  if (!(push & 0x80000000u) || x != (push & 0x7FFu) || y != ((push >> 11) & 0x7FFu)) return false;
  words[kCwSentAlt] = (alt_r & 0xFFFFu) | kN5SentFlag;
  words[kCwSentBefore] = (before_r & 0xFFFFu) | kN5SentFlag;
  words[kCwSentRef] = (ref_r & 0xFFFFu) | kN5SentFlag;
  return true;
}
// FNV-1a 64 (the fence-time compare of V's VS bank / shared block against their bytes at the bind).
inline uint64_t N5Fnv64(const void* p, size_t n) {
  const uint8_t* b = static_cast<const uint8_t*>(p);
  uint64_t h = 0xCBF29CE484222325ull;
  for (size_t i = 0; i < n; ++i) {
    h ^= b[i];
    h *= 0x100000001B3ull;
  }
  return h;
}
// The carrier's shared block as N5 reads it (n5_lamps.frag kNdShared*; host order): the per-stage texture / sampler
// indices, the fragment scale, the RT0 colour output.
inline constexpr uint32_t kN5ShTex = 0x000u, kN5ShSmp = 0x1A0u, kN5ShFragScale = 0x2E8u, kN5ShColorOut = 0x360u;
inline constexpr uint32_t kN5ShBytesRead = kN5ShColorOut + 16u;
inline uint32_t N5ShWord(const uint8_t* sh, uint32_t byte_offset) {
  uint32_t v;
  std::memcpy(&v, sh + byte_offset, 4);
  return v;
}
// A fence-time check: -1 not checked, 1 the same, 0 differs (must-zero).
inline const char* N5Tri(int8_t v) { return v < 0 ? "-" : v ? "1" : "0"; }

// =====================================================================================================================
// ---- (S0) D: the lamp pass replacement's support bound and list v2 ----
// The support of a lamp (the region where its RGB can be non-zero) for the D planner (n5_plan.h N5DClassify) and the
// 64 KiB list v2 the B module will read (S2; in S0 the list is built and packed every frame, never uploaded):
//   * N5DSupportOf: the r_eff ball (N5Radius, as L) and, for the spot families ps4 / ps9, the cone-segment ball: the
//     segment (apex v2, length r_eff, half-angle theta) lies in the ball of radius r_eff / (2 cos theta) centred on the
//     axis at that distance from the apex (theta <= 60 deg: never larger than the r_eff ball), grown by the fp32
//     position error; the smaller of the two is used. nd_light.glsl ndPs4 / ndPs9: spot = sat((dot(Ln, v3) - v1.z) *
//     v1.w), sa = attF * spotK: outside the cone (dot <= v1.z with v1.w > 0) spot = 0 => colF = 0 => RGB = 0, given a
//     finite v4 (0 * inf = NaN) - specP = exp2(g512 * logLR) <= 1 is finite (g512 >= 0, logLR <= 0). The fallbacks
//     (the plain ball): v1.w <= 0 (the lit side flips), a non-finite v1 / v3 / v4 / centre, |v3| = 0, theta > 60 deg.
//   * the layout: one std140 UBO range of uvec4[4096] (64 KiB, maxUniformBufferRange 65536 on the Quest 3):
//       vec4 0..3  PS c12, c15, c208, c209 (the head contribution's frame constants, as v1)
//       vec4 4     (bin_k f32, bin_b f32, lamp count u32, tiles_x u32)
//       vec4 5     (tiles_y u32, tile shift u32 = 5, control u32, flags u32)
//       vec4 6     (bin_s f32, family mask u32, pool bytes used u32, version u32 = 2)
//       vec4 7     reserved 0 (the O-N5 sentinel slot of v1)
//       vec4 8 + 4 i      lamp i < 255: v1, v2 (+ family bits in .w), v3 (.w = bin_lo | bin_hi << 8, u32), v4 (as v1)
//       vec4 1028 ..      the tile table: one u32 per 32 px tile (offset:20 | count:6 << 20), 4 per vec4, 529 vec4 =
//                         2116 entries (the Quest 3 eye 1440 x 1488: 45 x 47 = 2115), row-major, the UNION of both eyes
//       vec4 1557 ..      the index pool: u8 lamp indices, 16 per vec4 (byte b of word w: (w >> 8 b) & 0xFF), 40624
//                         indices; a tile's indices ascend (title order)
//   * overflow -> NEAR victims: more than 255 listed lamps, more than 32 per tile, the pool over its capacity: the lamp
//     with the most tiles (of the overflowing tile; of the list) moves to NEAR, until it fits (victims off: the whole
//     frame is refused, kDlwOverflow).
//   * the z-bins (the w pretest): 256 bins over log2(view w) of the listed lamps (bin_k / bin_b, the depth -> w sign
//     N5BinSign as v1); per lamp [bin(w_min) - 1, bin(w_max) + 1]; bins off: [0, 255].
inline constexpr uint32_t kN5DListBytes = 65536u;
inline constexpr uint32_t kN5DListVec4 = kN5DListBytes / 16u;  // 4096
inline constexpr uint32_t kN5DListWords = kN5DListVec4 * 4u;   // 16384
inline constexpr uint32_t kN5DMaxLamps = 255u;
inline constexpr uint32_t kN5DTilePx = 32u;
inline constexpr uint32_t kN5DTileShift = 5u;
inline constexpr uint32_t kN5DTileVec4 = 529u;
inline constexpr uint32_t kN5DMaxTilesV2 = kN5DTileVec4 * 4u;  // 2116
// (n5res) the XL layout class: lists of 2117..2916 tiles (the VR menu's 1600 x 1664 = 50 x 52 = 2600 and 1680 x 1744 =
// 53 x 55 = 2915 tiles) keep the 32 px tile and the 64 KiB range; the tile table grows to 729 vec4 and the pool moves
// to vec4 1757 (37424 indices), version word 3. Lists of <= 2116 tiles stay v2 byte for byte. The XL list is read only
// by the XL builds of the B module (-DN5D_XL: n5_xl_shaders_spv.h);
inline constexpr uint32_t kN5DTileVec4Xl = 729u;
inline constexpr uint32_t kN5DMaxTiles = kN5DTileVec4Xl * 4u;  // 2916: the format's limit (both classes)
inline constexpr uint32_t kN5DMaxPerTile = 32u;
inline constexpr uint32_t kN5DBins = 256u;
inline constexpr uint32_t kN5DHdrVec4 = 8u;
inline constexpr uint32_t kN5DLampBase = kN5DHdrVec4;                         // 8
inline constexpr uint32_t kN5DTileBase = kN5DLampBase + kN5DMaxLamps * 4u;    // 1028
inline constexpr uint32_t kN5DPoolBase = kN5DTileBase + kN5DTileVec4;         // 1557
inline constexpr uint32_t kN5DPoolCap = (kN5DListVec4 - kN5DPoolBase) * 16u;  // 40624
inline constexpr uint32_t kN5DVersion = 2u;
inline constexpr uint32_t kN5DPoolBaseXl = kN5DTileBase + kN5DTileVec4Xl;         // 1757
inline constexpr uint32_t kN5DPoolCapXl = (kN5DListVec4 - kN5DPoolBaseXl) * 16u;  // 37424
inline constexpr uint32_t kN5DVersionXl = 3u;
static_assert(kN5DPoolBaseXl == 1757u && kN5DPoolCapXl == 37424u && kN5DMaxTiles == 2916u, "the XL layout");
static_assert(kN5DPoolBaseXl + kN5DPoolCapXl / 16u == kN5DListVec4 && kN5DPoolCapXl < (1u << 20), "XL pool");
// The layout of a list of `nt` tiles: v2 for 1..2116, XL for 2117..2916; false otherwise (refused: kDlwTiles).
struct N5DLayout {
  uint32_t tile_vec4 = kN5DTileVec4, pool_base = kN5DPoolBase, pool_cap = kN5DPoolCap, version = kN5DVersion;
  uint32_t max_tiles = kN5DMaxTilesV2;
  bool xl = false;
};
inline constexpr N5DLayout kN5DLayoutV2{};
inline constexpr N5DLayout kN5DLayoutXl{kN5DTileVec4Xl, kN5DPoolBaseXl, kN5DPoolCapXl, kN5DVersionXl, kN5DMaxTiles, true};
inline bool N5DLayoutOf(uint64_t nt, N5DLayout* lay) {
  if (!nt || nt > kN5DMaxTiles) return false;
  *lay = nt > kN5DMaxTilesV2 ? kN5DLayoutXl : kN5DLayoutV2;
  return true;
}
// The packed list's layout by its version word (27): 3 = XL, anything else = v2 (the readers of v2 lists unchanged).
inline bool N5DWordsXl(const uint32_t* words) { return words[27] == kN5DVersionXl; }
inline const N5DLayout& N5DWordsLayout(const uint32_t* words) { return N5DWordsXl(words) ? kN5DLayoutXl : kN5DLayoutV2; }
// The packed list consistent with its class: version 2 or 3, its tile grid inside the class's range, the pool used part
// inside the class's capacity (the head refuses kDbList otherwise).
inline bool N5DWordsLayoutOk(const uint32_t* words) {
  if (words[27] != kN5DVersion && words[27] != kN5DVersionXl) return false;
  const N5DLayout& lay = N5DWordsLayout(words);
  const uint64_t nt = uint64_t(words[19]) * words[20];
  if (!nt || nt > lay.max_tiles || (lay.xl && nt <= kN5DMaxTilesV2)) return false;
  return words[26] <= lay.pool_cap;
}
// The head's gate (n5_l.inc draw()): 0 ok, 1 the list's layout inconsistent (kDbList), 2 the process's B module built
// for the other class (kDbModule).
inline uint8_t N5DModuleGate(bool module_xl, const uint32_t* words) {
  if (!N5DWordsLayoutOk(words)) return 1;
  return module_xl != N5DWordsXl(words) ? 2 : 0;
}
inline constexpr uint32_t kN5DOffBits = 20u, kN5DCountBits = 6u;
static_assert(kN5DTileBase == 1028u && kN5DPoolBase == 1557u && kN5DPoolCap == 40624u, "The v2 layout");
// (S2) live B binds the N5 set's binding 1 with kN5DListBytes (n5_l.inc N5BindUbo: the range per slot follows the
// latched mode; L keeps kN5ListBytes) and reserves it per B list in L's arena room (2 x kN5ListBytes of it)
static_assert(kN5DListBytes == 2u * kN5ListBytes, "S2: the D list's range");
// (S2) header flag (vec4 5 .w) of the B module: the discard arm (gta4_quest_n5d_discard) - an empty tile, the sky and a
// zero sum write nothing (n5_lamps_d.glsl n5dShade)
inline constexpr uint32_t kN5DFlagDiscard = 4u;
static_assert((kN5DFlagDiscard & (kN5FlagNoBins | kN5FlagNeedS5)) == 0, "S2: the header flags");
static_assert(kN5DPoolCap < (1u << kN5DOffBits) && kN5DMaxPerTile < (1u << kN5DCountBits), "tile entry");
inline uint32_t N5DTileEntry(uint32_t off, uint32_t count) { return off | count << kN5DOffBits; }
inline uint32_t N5DEntryOff(uint32_t e) { return e & ((1u << kN5DOffBits) - 1u); }
inline uint32_t N5DEntryCount(uint32_t e) { return (e >> kN5DOffBits) & ((1u << kN5DCountBits) - 1u); }

// Test mutations (host tests only; the renderer passes 0): each one must fail a host test (S0 "Mutations").
inline constexpr uint32_t kN5DMutNoMargin = 1u;   // no NDC margin, no radius margin, no cone tolerance / pad
inline constexpr uint32_t kN5DMutConeNoV1w = 2u;  // the cone bound without the v1.w > 0 check
inline constexpr uint32_t kN5DMutNoShift = 4u;    // the eye union without the right eye's shift
inline constexpr uint32_t kN5DMutNoVictims = 8u;  // overflow lamps dropped instead of moved to NEAR
// one mutation per margin / rule, each failing its own host test:
inline constexpr uint32_t kN5DMutShiftHalf = 16u;        // the right eye's shift 0.5 |o| / w_min instead of 1.25
inline constexpr uint32_t kN5DMutNoViewport = 32u;       // the footprint ignores the viewport's vx / vy
inline constexpr uint32_t kN5DMutNoO1 = 64u;             // the footprint ignores the eye block's o.y
inline constexpr uint32_t kN5DMutNoConeTol = 128u;       // the cone without its dot tolerance
inline constexpr uint32_t kN5DMutNoConePad = 256u;       // the cone ball without its position pad
inline constexpr uint32_t kN5DMutNoRadiusMargin = 512u;  // the support radius without kN5RadiusMargin
inline constexpr uint32_t kN5DMutNoBinSlack = 1024u;     // the z-bins [bin(w_min), bin(w_max)] without the +-1 bin
inline constexpr uint32_t kN5DMutVictimFewest = 2048u;   // the overflow victim = the lamp with the FEWEST tiles

// ---- the support ------------------------------------------------------------------------------------------------------
// The dot product's error in the shader (fp32: inversesqrt of |L|^2, three products, two sums), relative to |v3|; the
// fp32 position error of P / Lv = v2 - P (metres: relative to the coordinates' size + absolute), as G7's margin.
inline constexpr double kN5DConeDotTol = 4e-5;
inline constexpr double kN5DConePosRel = 1e-5, kN5DConePosAbs = 1e-3;
inline constexpr double kN5DConeMinCos = 0.5;  // theta <= 60 deg: the cone ball is never larger than the r_eff ball
enum N5DConeWhy : uint8_t { kN5DConeNone = 0, kN5DConeUsed, kN5DConeWide, kN5DConeV1w, kN5DConeNonFinite, kN5DConeAxis,
                            kN5DConeOff, kN5DConeCount };
inline constexpr const char* kN5DConeNames[kN5DConeCount] = {"none", "used", "wide", "v1w", "nonfinite", "axis", "off"};
inline bool N5DSpotFamily(uint8_t family) { return family == 1 || family == 4; }  // ps4 / ps9
struct N5DSupport {
  bool ok = false;            // the radius was readable (c[b+5].x > 0, finite)
  double c[3] = {0, 0, 0};    // the support ball used
  double r = 0.0;
  double r_ball = 0.0;        // the r_eff ball (centre v2)
  uint8_t cone = kN5DConeNone;
  double cos_t = 0.0;         // the cone's cos(theta) with the dot tolerance (cone used / wide)
};
inline N5DSupport N5DSupportOf(const N5LampSrc& l, bool cone_enable = true, uint32_t mut = 0) {
  N5DSupport s;
  const double inv = double(l.vs[5][0]);
  if (!(inv > 0.0) || !std::isfinite(inv)) return s;
  const double r = std::sqrt(N5SupportK(l.family) / inv) *
                   ((mut & (kN5DMutNoMargin | kN5DMutNoRadiusMargin)) ? 1.0 : kN5RadiusMargin);
  if (!std::isfinite(r)) return s;
  s.ok = true;
  s.r = s.r_ball = r;
  for (int i = 0; i < 3; ++i) s.c[i] = double(l.vs[1][i]);
  if (!N5DSpotFamily(l.family)) return s;
  if (!cone_enable) {
    s.cone = kN5DConeOff;
    return s;
  }
  const float v1z = l.vs[9][0], v1w = l.vs[10][0];
  float v3[3];
  for (int i = 0; i < 3; ++i) v3[i] = N5Lmul(l.vs[2][i], -1.0f);
  bool fin = std::isfinite(v1z) && std::isfinite(v1w) && std::isfinite(s.c[0]) && std::isfinite(s.c[1]) &&
             std::isfinite(s.c[2]);
  for (int i = 0; i < 3; ++i) {
    volatile float p = l.vs[11][i] * l.vs[11][3];  // (v4 = col.xyz * col.www, as the VS / ndLocalVaryings)
    const float pv = p;
    fin = fin && std::isfinite(v3[i]) && std::isfinite(pv);
  }
  if (!fin) {
    s.cone = kN5DConeNonFinite;
    return s;
  }
  if (!(v1w > 0.0f) && !(mut & kN5DMutConeNoV1w)) {
    s.cone = kN5DConeV1w;
    return s;
  }
  const double n = std::sqrt(double(v3[0]) * v3[0] + double(v3[1]) * v3[1] + double(v3[2]) * v3[2]);
  if (!(n > 0.0) || !std::isfinite(n)) {
    s.cone = kN5DConeAxis;
    return s;
  }
  // lit: dot(Ln, v3) > v1.z (the computed dot; the exact one is within kN5DConeDotTol |v3| of it), Ln = (v2 - P) / |..|
  // <=> cos(angle(P - v2, d)) > (v1.z - tol) / |v3| with the axis d = -v3 / |v3|
  const double cos_t =
      std::min(1.0, (double(v1z) - ((mut & (kN5DMutNoMargin | kN5DMutNoConeTol)) ? 0.0 : kN5DConeDotTol * n)) / n);
  s.cos_t = cos_t;
  if (!(cos_t >= kN5DConeMinCos)) {
    s.cone = kN5DConeWide;
    return s;
  }
  const double R = r / (2.0 * cos_t);
  const double cn = std::sqrt(s.c[0] * s.c[0] + s.c[1] * s.c[1] + s.c[2] * s.c[2]);
  const double pad = (mut & (kN5DMutNoMargin | kN5DMutNoConePad)) ? 0.0 : kN5DConePosRel * (cn + r) + kN5DConePosAbs;
  if (!(R + pad < r)) {
    s.cone = kN5DConeWide;
    return s;
  }
  for (int i = 0; i < 3; ++i) s.c[i] += R * (-double(v3[i]) / n);
  s.r = R + pad;
  s.cone = kN5DConeUsed;
  return s;
}

// ---- the list v2 --------------------------------------------------------------------------------------------------
// One lamp offered to the list (a FAR lamp of the plan, title order): its tile rects per eye (N5Rect, inclusive; x1 <
// x0 = empty), its view-w range.
struct N5DListLamp {
  const N5LampSrc* src = nullptr;
  uint32_t id = 0;  // the caller's index (the plan pair)
  N5Rect rect[2];
  double wmin = 0.0, wmax = 0.0;
};
struct N5DListIn {
  float ps_c12[4] = {}, ps_c15[4] = {}, ps_c208[4] = {}, ps_c209[4] = {};
  N5View view;               // width / height (the tiles), zmin / zmax / neg11 (the bin sign)
  uint32_t control = kCtlNone;
  bool bins = true;
  bool victims = true;       // false: an overflow refuses the list (kDlwOverflow)
  uint32_t mut = 0;          // (host tests: kN5DMut*)
  // the tile limit: kN5DMaxTilesV2 = today's (gta4_quest_n5d_xl 0: larger eyes refused, kDlwTiles), kN5DMaxTiles = the
  // XL class allowed. The renderer always sets it (n5.inc); the host default is the format's limit.
  uint32_t max_tiles = kN5DMaxTiles;
};
enum N5DListWhy : uint8_t { kDlwOk = 0, kDlwTiles, kDlwOverflow, kDlwCount };
inline constexpr const char* kN5DListWhyNames[kDlwCount] = {"ok", "tiles", "overflow"};
enum N5DVictimWhy : uint8_t { kDvLamps = 0, kDvTile, kDvPool, kDvCount };
inline constexpr const char* kN5DVictimNames[kDvCount] = {"lamps", "tile", "pool"};
struct N5DList {
  uint8_t why = kDlwOk;
  uint32_t tiles_x = 0, tiles_y = 0;
  std::vector<uint32_t> lamp;     // list position -> input index (title order)
  std::vector<uint32_t> victims;  // input indices moved to NEAR, in the order taken
  std::array<uint32_t, kDvCount> victim_why{};
  uint32_t dropped = 0;           // (kN5DMutNoVictims only: lamps dropped without a class change)
  uint32_t off_screen = 0;        // input lamps with no tile in either eye (not listed)
  std::vector<uint32_t> entry;    // per tile: N5DTileEntry
  std::vector<uint8_t> pool;      // the index pool (used part)
  std::vector<uint16_t> bins;     // per list lamp: lo | hi << 8
  float bin_k = 0.0f, bin_b = 0.0f, bin_s = 0.0f;
  uint8_t bins_state = kBinsOffRange;
  uint32_t flags = 0, fam_mask = 0;
  uint32_t nonempty = 0, max_per_tile = 0;
  uint64_t tiles_union = 0, tiles_left = 0, tiles_right = 0;  // sums over the listed lamps
  uint32_t bytes = 0;  // the upload size: the header .. the last pool byte, 16 B rounded (<= kN5DListBytes)
  N5DLayout lay;       // the layout class (v2 unless the list has > 2116 tiles)
  // scratch (kept by the caller: no allocation per frame once warm)
  std::vector<uint16_t> cnt;
  std::vector<uint32_t> fill, ntiles;
  std::vector<uint8_t> alive;
};
inline uint64_t N5DRectN(const N5Rect& r) {
  return N5RectEmpty(r) ? 0u : uint64_t(r.x1 - r.x0 + 1) * uint64_t(r.y1 - r.y0 + 1);
}
inline uint64_t N5DRectUnionN(const N5Rect& a, const N5Rect& b) {
  uint64_t ov = 0;
  if (!N5RectEmpty(a) && !N5RectEmpty(b)) {
    const int32_t x0 = std::max(a.x0, b.x0), x1 = std::min(a.x1, b.x1), y0 = std::max(a.y0, b.y0),
                  y1 = std::min(a.y1, b.y1);
    if (x1 >= x0 && y1 >= y0) ov = uint64_t(x1 - x0 + 1) * uint64_t(y1 - y0 + 1);
  }
  return N5DRectN(a) + N5DRectN(b) - ov;
}
// The 32 px tile range of a continuous px rect (x0, y0, x1, y1; a px index x is covered when its centre x + 0.5 lies in
// [x0, x1]: tiles floor((x0 - 1) / 32) .. floor(x1 / 32), one px of slack below), clamped to the image's tiles.
inline N5Rect N5DTileRect(const double px[4], uint32_t tiles_x, uint32_t tiles_y) {
  N5Rect t;
  if (!tiles_x || !tiles_y) return t;
  if (!std::isfinite(px[0]) || !std::isfinite(px[1]) || !std::isfinite(px[2]) || !std::isfinite(px[3])) {
    t.x0 = t.y0 = 0;
    t.x1 = int32_t(tiles_x) - 1;
    t.y1 = int32_t(tiles_y) - 1;
    return t;
  }
  const double s = double(kN5DTilePx);
  const double fx0 = std::floor((px[0] - 1.0) / s), fy0 = std::floor((px[1] - 1.0) / s);
  const double fx1 = std::floor(px[2] / s), fy1 = std::floor(px[3] / s);
  if (fx1 < 0.0 || fy1 < 0.0 || fx0 > double(tiles_x - 1) || fy0 > double(tiles_y - 1) || fx1 < fx0 || fy1 < fy0)
    return t;
  t.x0 = int32_t(std::max(fx0, 0.0));
  t.y0 = int32_t(std::max(fy0, 0.0));
  t.x1 = int32_t(std::min(fx1, double(tiles_x - 1)));
  t.y1 = int32_t(std::min(fy1, double(tiles_y - 1)));
  return t;
}
// Visit the tiles of a lamp's eye union (the left rect, then the right rect's tiles outside it): f(tile index).
template <typename Fn>
inline void N5DForTiles(const N5DListLamp& l, uint32_t tiles_x, Fn&& f) {
  for (int e = 0; e < 2; ++e) {
    const N5Rect& r = l.rect[e];
    if (N5RectEmpty(r)) continue;
    for (int32_t ty = r.y0; ty <= r.y1; ++ty)
      for (int32_t tx = r.x0; tx <= r.x1; ++tx) {
        if (e == 1 && N5RectHas(l.rect[0], tx, ty)) continue;
        f(size_t(ty) * tiles_x + uint32_t(tx));
      }
  }
}
// The tile lists of one frame's FAR lamps (in title order), the victims, the bins. L keeps its scratch.
inline void N5DBuildTileLists(const std::vector<N5DListLamp>& lamps, const N5DListIn& in, N5DList& L) {
  L.why = kDlwOk;
  L.lamp.clear();
  L.victims.clear();
  L.victim_why.fill(0);
  L.dropped = L.off_screen = 0;
  L.pool.clear();
  L.bins.clear();
  L.bin_k = L.bin_b = L.bin_s = 0.0f;
  L.bins_state = kBinsOffRange;
  L.flags = L.fam_mask = 0;
  L.nonempty = L.max_per_tile = 0;
  L.tiles_union = L.tiles_left = L.tiles_right = 0;
  L.bytes = kN5DPoolBase * 16u;
  L.lay = kN5DLayoutV2;
  const N5View& v = in.view;
  L.tiles_x = (v.width + kN5DTilePx - 1) / kN5DTilePx;
  L.tiles_y = (v.height + kN5DTilePx - 1) / kN5DTilePx;
  const uint64_t nt = uint64_t(L.tiles_x) * L.tiles_y;
  if (!nt || nt > std::min(in.max_tiles, kN5DMaxTiles) || !N5DLayoutOf(nt, &L.lay)) {
    L.why = kDlwTiles;
    L.entry.clear();
    return;
  }
  L.entry.assign(size_t(nt), 0u);
  L.cnt.assign(size_t(nt), 0u);
  const size_t n = lamps.size();
  L.alive.assign(n, 0);
  L.ntiles.assign(n, 0);
  for (size_t i = 0; i < n; ++i) {
    const uint64_t k = N5DRectUnionN(lamps[i].rect[0], lamps[i].rect[1]);
    L.ntiles[i] = uint32_t(k);
    if (!k) {
      ++L.off_screen;
      continue;
    }
    L.alive[i] = 1;
    N5DForTiles(lamps[i], L.tiles_x, [&](size_t t) { ++L.cnt[t]; });
  }
  // the victims: > 255 lamps, then the first tile (row-major) over 32, then the pool
  const bool fewest = (in.mut & kN5DMutVictimFewest) != 0;  // (a host-test mutation)
  const auto most_tiles = [&](auto&& pred) {
    size_t best = SIZE_MAX;
    for (size_t i = 0; i < n; ++i)
      if (L.alive[i] && pred(i) &&
          (best == SIZE_MAX || (fewest ? L.ntiles[i] < L.ntiles[best] : L.ntiles[i] > L.ntiles[best])))
        best = i;
    return best;
  };
  for (;;) {
    size_t alive_n = 0;
    for (size_t i = 0; i < n; ++i) alive_n += L.alive[i];
    size_t victim = SIZE_MAX;
    uint8_t why = kDvLamps;
    if (alive_n > kN5DMaxLamps) {
      victim = most_tiles([](size_t) { return true; });
    } else {
      size_t over = SIZE_MAX;
      uint64_t pool = 0;
      for (size_t t = 0; t < L.cnt.size(); ++t) {
        pool += L.cnt[t];
        if (over == SIZE_MAX && L.cnt[t] > kN5DMaxPerTile) over = t;
      }
      if (over != SIZE_MAX) {
        why = kDvTile;
        const int32_t tx = int32_t(over % L.tiles_x), ty = int32_t(over / L.tiles_x);
        victim = most_tiles([&](size_t i) {
          return N5RectHas(lamps[i].rect[0], tx, ty) || N5RectHas(lamps[i].rect[1], tx, ty);
        });
      } else if (pool > L.lay.pool_cap) {
        why = kDvPool;
        victim = most_tiles([](size_t) { return true; });
      }
    }
    if (victim == SIZE_MAX) break;
    if (!in.victims) {
      L.why = kDlwOverflow;
      return;
    }
    L.alive[victim] = 0;
    N5DForTiles(lamps[victim], L.tiles_x, [&](size_t t) { --L.cnt[t]; });
    if (in.mut & kN5DMutNoVictims) {
      ++L.dropped;
    } else {
      L.victims.push_back(uint32_t(victim));
      ++L.victim_why[why];
    }
  }
  for (size_t i = 0; i < n; ++i)
    if (L.alive[i]) L.lamp.push_back(uint32_t(i));
  // the z mapping over the listed lamps (as v1: log2 w, each bin at least kN5MinBinLog2; the sign checked)
  double wlo = 1e300, whi = 0.0;
  for (uint32_t i : L.lamp) {
    wlo = std::min(wlo, lamps[i].wmin);
    whi = std::max(whi, lamps[i].wmax);
  }
  bool bins = in.bins && !L.lamp.empty();
  if (!in.bins) L.bins_state = kBinsOffDebug;
  if (bins && whi > 0.0 && wlo < 1e299) {
    wlo = std::max(wlo, double(v.w_near));
    const double l0 = std::log2(wlo);
    const double l1 = std::max(std::log2(std::max(whi, wlo)), l0 + double(kN5DBins) * kN5MinBinLog2);
    L.bin_k = float(double(kN5DBins) / (l1 - l0));
    L.bin_b = float(-l0 * double(L.bin_k));
    if (!std::isfinite(L.bin_k) || !std::isfinite(L.bin_b) || !(L.bin_k > 0.0f)) {
      bins = false;
      L.bins_state = kBinsOffRange;
    } else {
      L.bin_s = N5BinSign(lamps[L.lamp[0]].src->mark_vp, in.ps_c209, v, wlo, std::exp2(l1), L.bin_k);
      if (L.bin_s == 0.0f) {
        bins = false;
        L.bins_state = kBinsOffCheck;
      } else {
        L.bins_state = kBinsUsed;
      }
    }
  } else if (bins) {
    bins = false;
    L.bins_state = kBinsOffRange;
  }
  if (!bins) {
    L.flags |= kN5FlagNoBins;
    L.bin_k = L.bin_b = L.bin_s = 0.0f;
  }
  const auto bin_of = [&](double w) -> int32_t {
    if (!(w > 0.0) || !std::isfinite(w)) return -1;
    const double f = std::floor(std::log2(w) * double(L.bin_k) + double(L.bin_b));
    return int32_t(std::clamp(f, 0.0, double(kN5DBins - 1)));
  };
  const int32_t slack = (in.mut & kN5DMutNoBinSlack) ? 0 : 1;  // (the +-1 bin: the module's fp32 depth -> w)
  for (uint32_t i : L.lamp) {
    uint32_t lo = 0, hi = kN5DBins - 1;
    if (bins) {
      const int32_t b0 = bin_of(lamps[i].wmin), b1 = bin_of(lamps[i].wmax);
      lo = uint32_t(std::max(0, (b0 < 0 ? 0 : b0) - slack));
      hi = uint32_t(std::min(int32_t(kN5DBins) - 1, (b1 < 0 ? int32_t(kN5DBins) - 1 : b1) + slack));
    }
    L.bins.push_back(uint16_t(lo | hi << 8));
    L.fam_mask |= 1u << (lamps[i].src->family & 31u);
    if (lamps[i].src->family != 1) L.flags |= kN5FlagNeedS5;
    L.tiles_union += L.ntiles[i];
    L.tiles_left += N5DRectN(lamps[i].rect[0]);
    L.tiles_right += N5DRectN(lamps[i].rect[1]);
  }
  // the tile table and the pool (title order within a tile: the lamps are appended in list order)
  uint32_t off = 0;
  for (size_t t = 0; t < L.entry.size(); ++t) {
    const uint32_t c = L.cnt[t];
    L.entry[t] = N5DTileEntry(off, c);
    off += c;
    if (c) ++L.nonempty;
    L.max_per_tile = std::max(L.max_per_tile, c);
  }
  L.pool.assign(off, 0);
  L.fill.assign(L.entry.size(), 0);
  for (uint32_t pos = 0; pos < uint32_t(L.lamp.size()); ++pos)
    N5DForTiles(lamps[L.lamp[pos]], L.tiles_x,
                [&](size_t t) { L.pool[N5DEntryOff(L.entry[t]) + L.fill[t]++] = uint8_t(pos); });
  L.bytes = L.lay.pool_base * 16u + ((off + 15u) & ~15u);
}
// The list into the 64 KiB range (words: kN5DListWords; the used part [0, L.bytes) written whole, the rest untouched -
// the module never reads past the counts). lamps: the N5DBuildTileLists input.
inline void N5PackListV2(const N5DList& L, const N5DListIn& in, const std::vector<N5DListLamp>& lamps,
                         uint32_t* words) {
  std::memset(words, 0, L.bytes);
  std::memcpy(words + 0, in.ps_c12, 16);
  std::memcpy(words + 4, in.ps_c15, 16);
  std::memcpy(words + 8, in.ps_c208, 16);
  std::memcpy(words + 12, in.ps_c209, 16);
  std::memcpy(words + 16, &L.bin_k, 4);
  std::memcpy(words + 17, &L.bin_b, 4);
  words[18] = uint32_t(L.lamp.size());
  words[19] = L.tiles_x;
  words[20] = L.tiles_y;
  words[21] = kN5DTileShift;
  words[22] = N5ShaderControl(in.control);
  words[23] = L.flags;
  std::memcpy(words + 24, &L.bin_s, 4);
  words[25] = L.fam_mask;
  words[26] = uint32_t(L.pool.size());
  words[27] = L.lay.version;
  for (uint32_t pos = 0; pos < uint32_t(L.lamp.size()); ++pos) {
    N5LampGpu g = N5PackLamp(*lamps[L.lamp[pos]].src);
    const uint32_t b = L.bins[pos];
    std::memcpy(&g.v3[3], &b, 4);
    std::memcpy(words + (kN5DLampBase + pos * 4u) * 4u, &g, 64);
  }
  if (!L.entry.empty()) std::memcpy(words + kN5DTileBase * 4u, L.entry.data(), L.entry.size() * 4u);
  if (!L.pool.empty()) std::memcpy(words + L.lay.pool_base * 4u, L.pool.data(), L.pool.size());
}
// ---- the module's reads (the host model of S2's n5_lamps_d.frag: the round trip / conservativeness tests, the sim) ----
inline bool N5DWordsTile(const uint32_t* words, int32_t x, int32_t y, uint32_t* off, uint32_t* count) {
  *off = *count = 0;
  if (x < 0 || y < 0) return false;
  const uint32_t tx = uint32_t(x) >> kN5DTileShift, ty = uint32_t(y) >> kN5DTileShift;
  const uint32_t tiles_x = words[19], tiles_y = words[20];
  const N5DLayout& lay = N5DWordsLayout(words);
  if (tx >= tiles_x || ty >= tiles_y || uint64_t(tiles_x) * tiles_y > lay.max_tiles) return false;
  const uint32_t e = words[kN5DTileBase * 4u + ty * tiles_x + tx];
  *off = N5DEntryOff(e);
  // as the module: the count clamped to 32, a run past the pool's end reads nothing
  *count = std::min(N5DEntryCount(e), kN5DMaxPerTile);
  if (*off > lay.pool_cap - *count) *count = 0;
  return true;
}
inline uint32_t N5DWordsIndex(const uint32_t* words, uint32_t i) {
  return (words[N5DWordsLayout(words).pool_base * 4u + (i >> 2)] >> (8u * (i & 3u))) & 0xFFu;
}
// (O-N5 on the XL class) the coverage facts of one O-N5 D sample's packed list, so a device lap can PROVE its samples
// ran on the XL layout and reached the tiles only the XL table holds. Diagnostics only: read at V from the list as
// packed (before a control's damage), printed on the sample's l-sample line as xl= (only when the list is XL: a v2
// sample's line is unchanged) and summed on the n5d-xl line (or=). Fields:
//   xl        the list's class (version word 27 == 3); tx / ty its grid (words 19 / 20)
//   ne        non-empty tiles (entry count > 0) of the grid
//   hi        non-empty tiles with index >= kN5DMaxTilesV2 (2116): entries the v2 layout has no room for - in an XL list
//             they sit in the vec4 range [1557, 1757) where a v2 list keeps its pool; a module reading the list as v2
//             would take them as pool bytes (the XL build reads them as tiles)
//   edge_r / edge_b   non-empty tiles of the last column / the last row
//   part      non-empty tiles that are partial (the eye's width / height not a multiple of 32: the last column / row
//             covers fewer px; 0 by construction at 1600 x 1664 = 50 x 52 whole tiles, > 0 possible at 1680 x 1744)
//   last      the largest non-empty tile index (UINT32_MAX: none)
//   vic       the frame's overflow victims (FAR lamps moved to NEAR: the title draws them in place - inside the compare)
//   rc        ("the list's tiles, not the tiles B rasterised") non-empty tiles whose
//             px meet `reach` - the px B's fragments can land on (n5_l.inc: the B draw's effective scissor, cut to both
//             eye windows when the stereo layer clips the eyes, N5DXlReach). hi / edge_r / edge_b / part / last count
//             REACHED tiles only (a listed tile outside the scissor / window is drawn by nobody and proves nothing);
//             ne still counts every non-empty tile of the list
//   hole      the XL control variant V applied to this sample (gta4_quest_n5_neg_xl with c3: N5DXlHoleDamage; 0 none)
// The grid is clamped to the layout's capacity as the module reads it (N5DWordsTile); w / h are the eye's px.
struct N5DXlCov {
  bool valid = false, xl = false;
  uint32_t tx = 0, ty = 0, ne = 0, hi = 0, edge_r = 0, edge_b = 0, part = 0, vic = 0;
  uint32_t last = UINT32_MAX;
  uint32_t rc = 0, hole = 0;
};
// tile t's px rect [x0, x1) x [y0, y1) in a w x h eye (the last column / row cut to the image) meets r
inline bool N5DXlTileMeets(uint32_t tx, uint32_t ty, uint32_t w, uint32_t h, const N5PxRect& r) {
  const int64_t x0 = int64_t(tx) * kN5DTilePx, y0 = int64_t(ty) * kN5DTilePx;
  const int64_t x1 = std::min<int64_t>(x0 + kN5DTilePx, w), y1 = std::min<int64_t>(y0 + kN5DTilePx, h);
  return x0 < r.x1 && r.x0 < x1 && y0 < r.y1 && r.y0 < y1 && x1 > x0 && y1 > y0;
}
// The px B's fragments can land on: the effective scissor `sc` (physical px), cut to the w x h image and - when the
// stereo layer clips the eyes (wl / wr: the window fractions x0, y0, x1, y1, quest_stereo::NdEyeClipInfo; nullptr: no
// window) - to BOTH eye windows, rounded outward as stereo_tape EyeWindowRect rounds the scissor it clamps to. Both
// windows (not the sample's own eye): a tile counts as reached only where each eye draws it - fewer reached tiles, never
// more (fail closed: a floor the lap cannot meet is NOT CONCLUSIVE, never a false PASS).
inline N5PxRect N5DXlReach(const N5PxRect& sc, const float* wl, const float* wr, uint32_t w, uint32_t h) {
  N5PxRect r{std::max(sc.x0, 0), std::max(sc.y0, 0), std::min(sc.x1, int32_t(w)), std::min(sc.y1, int32_t(h))};
  for (const float* f : {wl, wr}) {
    if (!f) continue;
    r.x0 = std::max(r.x0, int32_t(std::floor(f[0] * float(w))));
    r.y0 = std::max(r.y0, int32_t(std::floor(f[1] * float(h))));
    r.x1 = std::min(r.x1, int32_t(std::ceil(f[2] * float(w))));
    r.y1 = std::min(r.y1, int32_t(std::ceil(f[3] * float(h))));
  }
  if (r.Empty()) r = N5PxRect{};
  return r;
}
inline N5DXlCov N5DXlCoverOf(const uint32_t* words, uint32_t w, uint32_t h, uint32_t victims, const N5PxRect& reach) {
  N5DXlCov c;
  if (!words) return c;
  c.xl = N5DWordsXl(words);
  c.tx = words[19];
  c.ty = words[20];
  c.vic = victims;
  const N5DLayout& lay = N5DWordsLayout(words);
  const uint64_t nt = uint64_t(c.tx) * c.ty;
  if (!c.tx || !c.ty || nt > lay.max_tiles) return c;  // (an inconsistent grid: valid stays false)
  c.valid = true;
  const bool part_x = (w % kN5DTilePx) != 0, part_y = (h % kN5DTilePx) != 0;
  for (uint32_t ty = 0; ty < c.ty; ++ty)
    for (uint32_t tx = 0; tx < c.tx; ++tx) {
      const uint32_t t = ty * c.tx + tx;
      if (!N5DEntryCount(words[kN5DTileBase * 4u + t])) continue;
      ++c.ne;
      if (!N5DXlTileMeets(tx, ty, w, h, reach)) continue;
      ++c.rc;
      c.last = t;
      if (t >= kN5DMaxTilesV2) ++c.hi;
      const bool er = tx + 1u == c.tx, eb = ty + 1u == c.ty;
      if (er) ++c.edge_r;
      if (eb) ++c.edge_b;
      if ((er && part_x) || (eb && part_y)) ++c.part;
    }
  return c;
}
// " xl=t:<tx>x<ty>,ne:,rc:,hi:,er:,eb:,part:,last:,vic:[,hole:]" (last: - none; hole: only on an XL control-variant
// sample); empty for a v2 / invalid sample
inline std::string N5DXlCovText(const N5DXlCov& c) {
  if (!c.valid || !c.xl) return std::string();
  return " xl=t:" + std::to_string(c.tx) + "x" + std::to_string(c.ty) + ",ne:" + std::to_string(c.ne) +
         ",rc:" + std::to_string(c.rc) +
         ",hi:" + std::to_string(c.hi) + ",er:" + std::to_string(c.edge_r) + ",eb:" + std::to_string(c.edge_b) +
         ",part:" + std::to_string(c.part) + ",last:" + (c.last == UINT32_MAX ? std::string("-") : std::to_string(c.last)) +
         ",vic:" + std::to_string(c.vic) + (c.hole ? ",hole:" + std::to_string(c.hole) : std::string());
}
inline void N5DWordsBins(const uint32_t* words, uint32_t pos, uint32_t* lo, uint32_t* hi) {
  const uint32_t b = words[(kN5DLampBase + pos * 4u) * 4u + 11u];
  *lo = b & 0xFFu;
  *hi = (b >> 8) & 0xFFu;
}
// The module's bin of a fetched depth (fp32, as N5ShaderBin; 256 bins): -1 = every bin (NoBins / w not finite / <= 0).
inline int32_t N5DShaderBin(const uint32_t* words, float depth) {
  if (words[23] & kN5FlagNoBins) return -1;
  const float cz = N5WordF(words, 14), cw = N5WordF(words, 15);
  const float k = N5WordF(words, 16), b = N5WordF(words, 17), bs = N5WordF(words, 24);
  volatile float prod = depth * cz;
  const float lin = prod + cw;
  volatile float wv = bs / lin;
  const float w = wv;
  if (!(w > 0.0f) || std::isinf(w) || std::isnan(w)) return -1;
  volatile float l2k = std::log2(w) * k;
  const float t = l2k + b;
  return int32_t(std::clamp(std::floor(t), 0.0f, float(kN5DBins - 1)));
}

// ---- (S2) the B draw's scissor: the bbox of the union of the B tiles ------------------------------------------
// The listed tiles' physical bbox [tx0 * 32, min((tx1 + 1) * 32, W)) x (y alike) in the LOGICAL scissor units
// BindCommonDrawState scales (N5EffectiveScissor: floor at the low edge, ceil at the high one): l = floor(px0 lw / W),
// r = ceil(px1 lw / W) - so the effective rect holds every listed tile px - intersected with the B contributions' own
// window scissor (raw, logical; the title draws its lamps through it). floor / ceil are monotone, so the effective rect
// of the intersection is the intersection of the effective rects (host test: n5d_test TestBScissor). false: no listed
// tile, or the intersection is empty (the frame's B draw would rasterise nothing).
// N5DBScissorWhy tells the two false cases apart: kDbsEmpty - the listed tiles miss the B contributions' window scissor
// (every listed lamp shares it: the title draws nothing of them there either, the frame's B chunk is EMPTY - the FAR
// pairs skipped, nothing drawn, exact); kDbsBad - no listed tile or no size (refused).
enum N5DBScissorRes : uint8_t { kDbsOk = 0, kDbsEmpty, kDbsBad };
inline uint8_t N5DBScissorWhy(const N5DList& L, uint32_t width, uint32_t height, uint32_t lw, uint32_t lh,
                              const std::array<int32_t, 4>& con, std::array<int32_t, 4>& out) {
  if (!width || !height || !lw || !lh || L.entry.empty() || !L.tiles_x) return kDbsBad;
  uint32_t tx0 = UINT32_MAX, ty0 = UINT32_MAX, tx1 = 0, ty1 = 0;
  for (size_t t = 0; t < L.entry.size(); ++t) {
    if (!N5DEntryCount(L.entry[t])) continue;
    const uint32_t tx = uint32_t(t % L.tiles_x), ty = uint32_t(t / L.tiles_x);
    tx0 = std::min(tx0, tx);
    ty0 = std::min(ty0, ty);
    tx1 = std::max(tx1, tx);
    ty1 = std::max(ty1, ty);
  }
  if (tx0 == UINT32_MAX) return kDbsBad;
  const uint64_t px0 = uint64_t(tx0) * kN5DTilePx, py0 = uint64_t(ty0) * kN5DTilePx;
  const uint64_t px1 = std::min<uint64_t>(uint64_t(tx1 + 1) * kN5DTilePx, width);
  const uint64_t py1 = std::min<uint64_t>(uint64_t(ty1 + 1) * kN5DTilePx, height);
  const int32_t l = int32_t(px0 * lw / width), t = int32_t(py0 * lh / height);
  const int32_t r = int32_t((px1 * lw + width - 1) / width), b = int32_t((py1 * lh + height - 1) / height);
  out = {std::max(l, con[0]), std::max(t, con[1]), std::min(r, con[2]), std::min(b, con[3])};
  return out[2] > out[0] && out[3] > out[1] ? kDbsOk : kDbsEmpty;
}
inline bool N5DBScissor(const N5DList& L, uint32_t width, uint32_t height, uint32_t lw, uint32_t lh,
                        const std::array<int32_t, 4>& con, std::array<int32_t, 4>& out) {
  return N5DBScissorWhy(L, width, height, lw, lh, con, out) == kDbsOk;
}

// ---- (S3) B's diagnostic arms (gta4_quest_n5d_bdiag) -----------------------------------------------------------
// The picture is WRONG on both (no lamp of B reaches the image): cost measurements against live B only.
//   1 = the list emptied: every tile entry 0 (count 0) - the B draw runs as built (the full-screen carrier, or the tile
//       quads of the REAL list when gta4_quest_n5d_quads 1: the quads are taken before the list is emptied), every
//       fragment exits at its tile's count before any fetch: B's constant cost (launch, the stencil, the tile read);
//   2 = B shaded, its output discarded: the header flag kN5DFlagDiagShade (vec4 5 .w) and the word vec4 7 .x = 1; the
//       module shades as built, then writes nothing (n5_lamps_d.glsl: `(bits(sum.x) | bits(sum.y) | bits(sum.z) |
//       word) != 0` is always true - integer bits, no NaN / fast-math rule can fold it - and needs every channel of the
//       sum, so the shading stays): the shading cost without the blend. That test lives only in the bdiag 2 BUILDS
//       (-DN5D_BDIAG2: kN5LampsDDiagFsSpv / kN5LampsDQDiagFsSpv); the shipped modules ignore the flag and word.
inline constexpr uint32_t kN5DFlagDiagShade = 8u;
static_assert((kN5DFlagDiagShade & (kN5FlagNoBins | kN5FlagNeedS5 | kN5DFlagDiscard)) == 0, "S3: header flags");
inline constexpr uint32_t kN5DDiagWord = 28u;  // (vec4 7 .x: the v1 sentinel slot, reserved 0 in v2)
inline void N5DBDiagApply(uint32_t* words, uint32_t mode) {
  if (mode == 1) {
    const uint64_t tiles = std::min<uint64_t>(uint64_t(words[19]) * words[20], N5DWordsLayout(words).max_tiles);
    std::memset(words + kN5DTileBase * 4u, 0, size_t(tiles) * 4u);
  } else if (mode == 2) {
    words[23] |= kN5DFlagDiagShade;
    words[kN5DDiagWord] = 1u;
  }
}

// ---- O-N5 on live B: the control lap's damage of V's own list (gta4_quest_n5_neg id on O-N5 frames) ------- V draws
// B from the frame's packed list v2 (`words`, the used part); the damage is applied to it after the head's eye re-plan
// and before the tile quads are taken, on O-N5 sample frames only (the live B draw never sees a control). The
// shader-applied controls (c4..c7, c9) go into the header's control word (vec4 5 .z), as v1; the list-side ones edit
// the list:
//   c1 v4 x 1.02: every listed lamp's colour (lamp vec4 3 .xyz, c[b+11].xyz; the module's v4 = col.xyz * col.www);
//   c2 drop the biggest lamp: the listed lamp with the most tiles (ties: the first in list order) taken out of every
//      tile run (the run compacted, its count lowered: the lamp reaches no px - exactly as if it were not listed);
//      (no title-avoid rule: T holds the title pairs' light on both sides of the compare) with `c2_excl` (per list
//      position: the lamp's px exclusive against the other B lamps' rects, the smaller of the two eyes - n5_plan.h
//      N5DExclusivePx, the whole-lamp term's own rects) the BIGGEST lamp (most tiles; ties: the first in list order)
//      among those with at least kN5DC2MinExcl exclusive px - a lamp whose whole loss the term can decide; none: the
//      biggest of all (the fallback; `*c2_fallback` set); `*c2_pos` = the dropped lamp. (Not "the most exclusive px":
//      the GPU pre-screen with the device's choice - n5d_gpu_equiv.cpp - showed that lamp can light nothing (d4 0 =
//      BLIND), because an exclusive RECT is a conservative support bound, not light);
//   c3 tile hole: each listed lamp taken out of the 3 x 3 tiles around the centre tile of its tile bbox (the union of
//      both eyes' rects: about its centre's projection, L's c3);
//   c8 (informative) every tile's run reversed (only the fp32 sum's order changes: D-BLEND);
//   c10 bin range narrowed: every listed lamp's [lo, hi] -> [lo + c, hi - c], c = N5DBinCut(n), n = hi - lo + 1
//      (c = 1 + max(1, ceil((n - 2) / 4)) per end - the +-1 slack bin the packer adds at each end, then a quarter of
//      the rest, at least one bin: the cut max(1, ceil(n / 20)) removed only the slack bin on the usual short ranges,
//      BLIND by construction; a range of <= 4 bins becomes empty: the lamp is skipped everywhere); without bins
//      (kN5FlagNoBins: every lamp in every bin) nothing to narrow.
// Returns the damage count (dmg= on the l-sample line): lamps changed (c1 / c3 / c10), 1 for the dropped lamp (c2),
// tiles reversed (c8), the listed lamps for a shader control (c4..c7, c9), 0 when the control could not apply (no listed
// lamp, no tile, bins off for c10) - such a control sample is VACUOUS, never BLIND (run_validate n5_l_tol_verdict).
// Bounded like the module's reads: the tile count <= kN5DMaxTiles, a run clamped to 32 and to the pool.
inline uint32_t N5DPoolGet(const uint32_t* words, uint32_t i) {
  return (words[N5DWordsLayout(words).pool_base * 4u + (i >> 2)] >> (8u * (i & 3u))) & 0xFFu;
}
inline void N5DPoolSet(uint32_t* words, uint32_t i, uint32_t v) {
  uint32_t& w = words[N5DWordsLayout(words).pool_base * 4u + (i >> 2)];
  w = (w & ~(0xFFu << (8u * (i & 3u)))) | ((v & 0xFFu) << (8u * (i & 3u)));
}
// The tile entry ti's run (off, count) as the module reads it (the count clamped to 32, a run past the pool's end 0).
inline void N5DRunOf(const uint32_t* words, uint32_t ti, uint32_t* off, uint32_t* count) {
  const uint32_t e = words[kN5DTileBase * 4u + ti];
  *off = N5DEntryOff(e);
  *count = std::min(N5DEntryCount(e), kN5DMaxPerTile);
  if (*off > N5DWordsLayout(words).pool_cap - *count) *count = 0;
}
// Lamp `pos` taken out of tile ti's run (the order of the others kept); true when it was there.
inline bool N5DRunRemove(uint32_t* words, uint32_t ti, uint32_t pos) {
  uint32_t off = 0, count = 0;
  N5DRunOf(words, ti, &off, &count);
  uint32_t j = 0;
  bool hit = false;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t v = N5DPoolGet(words, off + i);
    if (v == pos && !hit) {
      hit = true;
      continue;
    }
    if (j != i) N5DPoolSet(words, off + j, v);
    ++j;
  }
  if (hit) words[kN5DTileBase * 4u + ti] = N5DTileEntry(off, j);
  return hit;
}
// (O-N5 on the XL class) c3's XL VARIANT (gta4_quest_n5_neg_xl with gta4_quest_n5_neg 3; default 0 = c3 as it was):
// instead of the 3 x 3 hole at each lamp's centre, every REACHED tile (N5DXlTileMeets on `reach`, the px B can draw - a
// tile nobody draws would make a blind control) of the chosen class loses its whole run:
//   mask 1 (kN5DXlHoleHi)    the tiles with index >= kN5DMaxTilesV2 (2116) - the entries the v2 layout keeps its pool on;
//   mask 2 (kN5DXlHoleEdge)  the last column and the last row (the partial tiles at an eye that is not a multiple of 32);
// so its CONTROL_OK proves the oracle sees damage confined to exactly those tiles (their px are rasterised by B and
// inside the compare). Only an XL list (version word 27 == 3): a v2 list, no reached tile of the class or no run there
// damages nothing (0: the sample is VACUOUS - never a proof). Returns the lamps that lost at least one tile.
inline constexpr uint32_t kN5DXlHoleHi = 1u, kN5DXlHoleEdge = 2u;
inline uint32_t N5DXlHoleDamage(uint32_t* words, uint32_t mask, uint32_t w, uint32_t h, const N5PxRect& reach) {
  if (!words || !(mask & (kN5DXlHoleHi | kN5DXlHoleEdge)) || !N5DWordsXl(words)) return 0;
  const uint32_t tx = words[19], ty = words[20];
  if (!tx || !ty || uint64_t(tx) * ty > N5DWordsLayout(words).max_tiles) return 0;
  const uint32_t lamps = std::min(words[18], kN5DMaxLamps);
  std::vector<uint8_t> hit(lamps, 0);
  for (uint32_t y = 0; y < ty; ++y)
    for (uint32_t x = 0; x < tx; ++x) {
      const uint32_t t = y * tx + x;
      const bool in = ((mask & kN5DXlHoleHi) && t >= kN5DMaxTilesV2) ||
                      ((mask & kN5DXlHoleEdge) && (x + 1u == tx || y + 1u == ty));
      if (!in || !N5DXlTileMeets(x, y, w, h, reach)) continue;
      uint32_t off = 0, count = 0;
      N5DRunOf(words, t, &off, &count);
      if (!count) continue;
      for (uint32_t i = 0; i < count; ++i) {
        const uint32_t p = N5DPoolGet(words, off + i);
        if (p < lamps) hit[p] = 1;
      }
      words[kN5DTileBase * 4u + t] = N5DTileEntry(off, 0);
    }
  uint32_t dmg = 0;
  for (uint32_t p = 0; p < lamps; ++p) dmg += hit[p];
  return dmg;
}
// c10's cut per end of a z-bin range of n bins: the slack bin plus a quarter of the rest, at least one.
inline uint32_t N5DBinCut(uint32_t n) { return 1u + std::max(1u, n > 2u ? (n - 2u + 3u) / 4u : 0u); }
// c2's eligibility: a lamp with at least this many exclusive px (an 8 x 8 px block - room for the
// kN5TolLampMinT4 px the whole-lamp term needs to call it lost)
inline constexpr uint64_t kN5DC2MinExcl = 64u;
// c2's choice on the packed list (no edit; UINT32_MAX: no listed lamp reaches a tile). The list position of the
// biggest lamp (most tiles; ties: the first) - first among the ISOLATED lamps (`c2_iso`, n5_plan.h
// N5DIsolatedLamps: in every eye its rect all its own, >= kN5DC2MinExcl px, no image-wide rect in the eye; a single
// lamp's loss, `*c2_isolated` set), then among those with >= kN5DC2MinExcl exclusive px (`c2_excl`), then of all
// (`*c2_fallback` set when `c2_excl` was given and no lamp had them).
inline uint32_t N5DC2Pick(const uint32_t* words, const uint64_t* c2_excl = nullptr, const uint8_t* c2_iso = nullptr,
                          bool* c2_fallback = nullptr, bool* c2_isolated = nullptr) {
  if (c2_fallback) *c2_fallback = false;
  if (c2_isolated) *c2_isolated = false;
  const uint32_t lamps = std::min(words[18], kN5DMaxLamps);
  const uint32_t tx = words[19], ty = words[20];
  const uint32_t mt = N5DWordsLayout(words).max_tiles;
  const uint32_t tiles = tx <= mt && ty <= mt && uint64_t(tx) * ty <= mt ? tx * ty : 0u;
  if (!lamps) return UINT32_MAX;
  std::vector<uint32_t> n(lamps, 0);
  for (uint32_t t = 0; t < tiles; ++t) {
    uint32_t off = 0, count = 0;
    N5DRunOf(words, t, &off, &count);
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t p = N5DPoolGet(words, off + i);
      if (p < lamps) ++n[p];
    }
  }
  uint32_t big = 0;
  for (uint32_t p = 1; p < lamps; ++p)
    if (n[p] > n[big]) big = p;
  if (!n[big]) return UINT32_MAX;
  uint32_t iso = UINT32_MAX;
  if (c2_iso)
    for (uint32_t p = 0; p < lamps; ++p)
      if (n[p] && c2_iso[p] && (iso == UINT32_MAX || n[p] > n[iso])) iso = p;
  if (iso != UINT32_MAX) {
    if (c2_isolated) *c2_isolated = true;
    return iso;
  }
  if (c2_excl) {
    uint32_t best = UINT32_MAX;
    for (uint32_t p = 0; p < lamps; ++p)
      if (n[p] && c2_excl[p] >= kN5DC2MinExcl && (best == UINT32_MAX || n[p] > n[best])) best = p;
    if (best != UINT32_MAX) return best;
    if (c2_fallback) *c2_fallback = true;
  }
  return big;
}
// `c2_also` (per list position, 1 = drop too; n5_plan.h N5DC2Neighbours: every other B lamp whose rect meets the
// dropped lamp's rect in some eye, and every lamp with an image-wide / unknown rect): with them gone NO B lamp can
// light the dropped lamp's rect on ALT, so the compare's probe there (n5_cmp.comp, push flags bits 16..23: the
// rect-wide t4 / n5 of that lamp - kd=) measures exactly the light the damage took: lost (t4 >= kN5TolLampMinT4, n5
// 0: CONTROL_OK), dark (t4 < it, n5 0: VACUOUS, N5DNoReachOf) or not taken (n5 > 0: the damage did not reach the
// draw - run_validate fails the lap). An isolated lamp has none (a single lamp's loss). `*c2_nb` = the lamps dropped
// with it (they had a tile); the damage count is 1 + that.
inline uint32_t N5DOracleDamage(uint32_t* words, uint32_t control, const uint64_t* c2_excl = nullptr,
                                bool* c2_fallback = nullptr, uint32_t* c2_pos = nullptr,
                                const uint8_t* c2_iso = nullptr, bool* c2_isolated = nullptr,
                                const uint8_t* c2_also = nullptr, uint32_t* c2_nb = nullptr) {
  if (c2_fallback) *c2_fallback = false;
  if (c2_pos) *c2_pos = UINT32_MAX;
  if (c2_isolated) *c2_isolated = false;
  if (c2_nb) *c2_nb = 0;
  words[22] = N5ShaderControl(control);
  const uint32_t lamps = std::min(words[18], kN5DMaxLamps);
  const uint32_t tx = words[19], ty = words[20];
  const uint32_t mt = N5DWordsLayout(words).max_tiles;
  const uint32_t tiles = tx <= mt && ty <= mt && uint64_t(tx) * ty <= mt ? tx * ty : 0u;
  if (control == kCtlNone) return 0;
  if (N5ShaderControl(control)) return lamps;
  if (!lamps) return 0;
  uint32_t dmg = 0;
  switch (control) {
    case kCtlV4:
      for (uint32_t pos = 0; pos < lamps; ++pos)
        for (uint32_t c = 0; c < 3; ++c) {
          uint32_t& w = words[(kN5DLampBase + pos * 4u + 3u) * 4u + c];
          float f;
          std::memcpy(&f, &w, 4);
          f *= 1.02f;
          std::memcpy(&w, &f, 4);
          if (c == 0) ++dmg;
        }
      return dmg;
    case kCtlDropBig: {
      const uint32_t big = N5DC2Pick(words, c2_excl, c2_iso, c2_fallback, c2_isolated);
      if (big == UINT32_MAX) return 0;
      if (c2_pos) *c2_pos = big;
      if (!c2_also) {
        for (uint32_t t = 0; t < tiles; ++t) N5DRunRemove(words, t, big);
        return 1;
      }
      // the dropped lamp and the lamps of `c2_also` out of every tile run (each run compacted in order)
      std::vector<uint8_t> gone(lamps, 0);
      for (uint32_t t = 0; t < tiles; ++t) {
        uint32_t off = 0, count = 0;
        N5DRunOf(words, t, &off, &count);
        uint32_t j = 0;
        for (uint32_t i = 0; i < count; ++i) {
          const uint32_t v = N5DPoolGet(words, off + i);
          if (v < lamps && (v == big || c2_also[v])) {
            gone[v] = 1;
            continue;
          }
          if (j != i) N5DPoolSet(words, off + j, v);
          ++j;
        }
        if (j != count) words[kN5DTileBase * 4u + t] = N5DTileEntry(off, j);
      }
      uint32_t nb = 0;
      for (uint32_t p = 0; p < lamps; ++p) nb += p != big && gone[p] ? 1u : 0u;
      if (c2_nb) *c2_nb = nb;
      return 1u + nb;
    }
    case kCtlTileHole: {
      std::vector<int32_t> box(size_t(lamps) * 4u);
      for (uint32_t p = 0; p < lamps; ++p) {
        box[p * 4 + 0] = box[p * 4 + 1] = INT32_MAX;
        box[p * 4 + 2] = box[p * 4 + 3] = -1;
      }
      for (uint32_t t = 0; t < tiles; ++t) {
        uint32_t off = 0, count = 0;
        N5DRunOf(words, t, &off, &count);
        for (uint32_t i = 0; i < count; ++i) {
          const uint32_t p = N5DPoolGet(words, off + i);
          if (p >= lamps) continue;
          const int32_t x = int32_t(t % tx), y = int32_t(t / tx);
          box[p * 4 + 0] = std::min(box[p * 4 + 0], x);
          box[p * 4 + 1] = std::min(box[p * 4 + 1], y);
          box[p * 4 + 2] = std::max(box[p * 4 + 2], x);
          box[p * 4 + 3] = std::max(box[p * 4 + 3], y);
        }
      }
      for (uint32_t p = 0; p < lamps; ++p) {
        if (box[p * 4 + 2] < 0) continue;
        const int32_t cx = (box[p * 4 + 0] + box[p * 4 + 2]) / 2, cy = (box[p * 4 + 1] + box[p * 4 + 3]) / 2;
        bool hit = false;
        for (int32_t y = cy - 1; y <= cy + 1; ++y)
          for (int32_t x = cx - 1; x <= cx + 1; ++x)
            if (x >= 0 && y >= 0 && x < int32_t(tx) && y < int32_t(ty))
              hit = N5DRunRemove(words, uint32_t(y) * tx + uint32_t(x), p) || hit;
        dmg += hit ? 1u : 0u;
      }
      return dmg;
    }
    case kCtlReverse:
      for (uint32_t t = 0; t < tiles; ++t) {
        uint32_t off = 0, count = 0;
        N5DRunOf(words, t, &off, &count);
        if (count < 2) continue;
        for (uint32_t i = 0, j = count - 1; i < j; ++i, --j) {
          const uint32_t a = N5DPoolGet(words, off + i), b = N5DPoolGet(words, off + j);
          N5DPoolSet(words, off + i, b);
          N5DPoolSet(words, off + j, a);
        }
        ++dmg;
      }
      return dmg;
    case kCtlBinNarrow:
      if (words[23] & kN5FlagNoBins) return 0;
      for (uint32_t pos = 0; pos < lamps; ++pos) {
        uint32_t& w = words[(kN5DLampBase + pos * 4u) * 4u + 11u];
        const uint32_t lo = w & 0xFFu, hi = (w >> 8) & 0xFFu;
        if (hi < lo) continue;
        const uint32_t c = N5DBinCut(hi - lo + 1u);
        const uint32_t lo2 = lo + c, hi2 = hi >= c ? hi - c : 0u;
        // (an emptied range: lo2 > hi2, both inside a byte - every bin misses it)
        w = (w & ~0xFFFFu) | std::min(lo2, 255u) | (std::min(hi2, 255u) << 8);
        ++dmg;
      }
      return dmg;
    default:
      return 0;
  }
}
// a D control sample whose damage could not apply (N5DOracleDamage returned 0) damaged nothing: its control verdict
// (CONTROL_OK / CONTROL_BLIND) becomes VACUOUS - counted, never a proof, never BLIND (run_validate n5_l_tol_verdict
// mirrors it from the line's dmg:0). Any other verdict (INVALID, INFO, VACUOUS) stays. BLIND dilution: a D control
// sample the tolerance passed although the compare SAW its damage above the tolerance (d4 > 0: px more than kN5TolUlp
// codes off, within the 0.05 % budget) is no evidence that the oracle is blind to it - VACUOUS (counted, never a
// proof), not BLIND; BLIND stays for a damage nothing saw (d4 0 and the exact rule's seen-terms clean). run_validate
// n5_l_tol_verdict mirrors it (d= present and d4 > 0: seen).
inline void N5DOracleVacuous(N5LJudge& j, uint32_t control, uint32_t dmg, const N5CmpStats& st) {
  if (control != kCtlNone && !dmg && (j.v == kLvControlOk || j.v == kLvControlBlind)) j.v = kLvVacuous;
  if (control != kCtlNone && j.v == kLvControlBlind && st.d4 > 0) j.v = kLvVacuous;
}
// NO REACH: a D control sample that is BLIND (nothing moved beyond the tolerance anywhere) although its own compare
// PROVES that no damage of this control could have FAILed it is no evidence of a blind oracle: VACUOUS (counted, never
// a proof). The reasons (the line's nr=; run_validate n5_l_noreach mirrors them):
//   1 lit:    lit < kN5TolLampMinT4 - every FAIL path needs >= 4 lit px (d4 counts lit px only: REF != ALT means one
//             of them left BEFORE; a lamp lost needs t4 >= 4 lit px; the chunk lost needs d4 >= 4);
//   2 budget: c1 (colour x 1.02) with lit <= N5TolMax(px) - c1 keeps every lamp's light (where the title's is above the
//             tolerance, 1.02 x of it is too: n5 > 0, never lost; ALT != BEFORE wherever REF moved > 2 ULP: never the
//             V-zero shape), so its only path is the budget, and d4 cannot exceed the lit px. (was min(lit, va_t4 +
//             va_n4) - va counts px > 4 ULP from BEFORE, but REF 3 ULP above it and ALT 3 below are 6 apart: a px of d4
//             need not be a px of va; lit only);
//   3 faint: the controls that cannot ADD light (N5DNoAddControl: c1 scales B's light by 1.02, c2 / c3 / c10 take light
//             away) with va_t4 < kN5TolLampMinT4 (va read) - the title's B light is above the tolerance on < 4 px, and
//             ALT is no farther from BEFORE than REF on the others (by 2 % at most: c1), so no px can move > 4 codes on
//             4 px and no lamp has t4 >= 4. Before R8 any control with va_t4 + va_n4 < 4 (va_n4 is ALT's side: a
//             control that adds light - c4 / c5 / c6 / c7 / c9 - can light where the title shows nothing, so its own
//             faint ALT proves nothing);
//   4 dark:   c2 whose dropped lamp's rect no remaining B lamp can light (kd.clear: it and every lamp meeting its rect
//             dropped - N5DOracleDamage's c2_also -, the compare's probe over the whole rect), N5 lit none of it (kd.n5
//             0: the damage reached the draw), the title lit < kN5TolLampMinT4 of its px above the tolerance (kd.t4)
//             AND the title lit >= kN5TolLampMinT4 px of it at all (kd.l: B light existed in R_k - an eye where R_k is
//             empty / off-image counts nothing there and is never dark): the light the damage took is invisible -
//             nothing to lose.
// The dropped lamp's probe words (N5DKd): t4 / n5 / l over its rect (n5_cmp.comp's probe words kCwProbeT4..Lit; push
// flags bits 16..23). A clear rect N5 still lit (kd.n5 > 0) keeps its verdict: run_validate fails such a lap (the
// damage did not reach the draw).
// On a sample with the undamaged twin (N5DOracleR8 below) these reasons are notes only: R8 measures the damage itself
// and decides every control sample (a no-reach VACUOUS whose damage R8 sees above the tolerance is BLIND).
enum N5DNoReach : uint8_t { kN5NrNone = 0, kN5NrLit, kN5NrBudget, kN5NrFaint, kN5NrDark };
struct N5DKd {
  bool on = false;     // c2 dropped a lamp with a rect on this eye
  bool clear = false;  // ... and the probe measured its whole rect with no B lamp left to light it
  uint32_t t4 = 0, n5 = 0;
  uint32_t l = 0;  // the rect's lit px where REF's RGB bits differ from BEFORE's (kCwProbeLit)
};
// the controls whose damage only scales (c1 x 1.02) or removes B's light (c2 drop, c3 the tile hole, c10 the
// narrowed z-bins): ALT is nowhere farther from BEFORE than REF (c1: by 2 %)
inline bool N5DNoAddControl(uint32_t control) {
  return control == kCtlV4 || control == kCtlDropBig || control == kCtlTileHole || control == kCtlBinNarrow;
}
inline uint8_t N5DNoReachOf(uint32_t control, const N5CmpStats& st, const N5DKd& kd) {
  if (control == kCtlNone) return kN5NrNone;
  if (st.lit < kN5TolLampMinT4) return kN5NrLit;
  if (st.va_ok && N5DNoAddControl(control) && st.va_t4 < kN5TolLampMinT4) return kN5NrFaint;
  if (control == kCtlV4 && st.lit <= N5TolMax(st.px)) return kN5NrBudget;
  if (control == kCtlDropBig && kd.on && kd.clear && !kd.n5 && kd.t4 < kN5TolLampMinT4 && kd.l >= kN5TolLampMinT4)
    return kN5NrDark;
  return kN5NrNone;
}
inline void N5DOracleNoReach(N5LJudge& j, uint32_t control, const N5CmpStats& st, const N5DKd& kd) {
  if (control == kCtlNone || j.v != kLvControlBlind) return;
  j.noreach = N5DNoReachOf(control, st, kd);
  if (j.noreach) j.v = kLvVacuous;
}
// THE UNDAMAGED TWIN of a D control sample. V draws B a second time with the list UNDAMAGED into a third colour twin
// ALT0 (its own D/S twin, both seeded at the head as ALT / its twin; then the block's title commands re-recorded into
// it as into ALT and T: ALT0 = B0 + undamaged B + title, exactly what an oracle sample's ALT is), and two more compares
// per eye (n5_cmp.comp unchanged, their own words):
//   dm: REF := ALT0, ALT := ALT, BEFORE := T - the DAMAGE itself: diff (word 4) = dmg_any, the px where ALT and ALT0
//       differ at any ULP over the whole eye; d4 = dmg_px, the lit px > kN5TolUlp apart; its lamp words, its V-zero
//       shape - judged by the tolerance as if REF were ALT0 (N5DR8TolFail): would a perfect oracle see it?
//   o0: REF vs ALT0 against T - the oracle compare of the undamaged twin (what an oracle sample of this frame shows).
// The verdict of the eye (N5DR8Of, applied after N5DOracleNoReach and before N5DTitleDemote; INFO / INVALID untouched):
//   o0fail (5): o0 outside the tolerance - REF is not the undamaged B here (an oracle FAIL on a control lap, or ALT0
//               broken): INVALID, and run_validate FAILs the lap (report it);
//   none (2):   dmg_any 0 - ALT == ALT0 bit for bit: the damage had no effect (provable): VACUOUS;
//   sub (3):    the damage is below the tolerance (dm judged PASS: a perfect oracle REF == ALT0 could not FAIL it):
//               VACUOUS - also a CONTROL_OK then (its FAIL is the oracle's residual plus a sub-tolerance damage);
//   ok (1):     dm FAILs and REF vs ALT FAILs: CONTROL_OK;
//   blind (4): dm FAILs (the damage is visible against the undamaged twin) and REF vs ALT does not, AND REF itself
//               proves the damage visible (N5DR8BlindProven) or the damage count was 0 (ALT != ALT0 with nothing
//               damaged - a determinism / twin break):
//               a TRUE blind oracle - CONTROL_BLIND whatever the rules before decided (dilution, no reach):
//               run_validate FAILs the lap;
//   resid (6): dm FAILs, REF vs ALT does not, and REF does not prove the damage visible: the damage is outside the
//               tolerance against ALT0 only, so it rests on what REF lacks or adds - a lamp the undamaged B draws that
//               REF does not (lamp-gain), or a damage near the tolerance hidden by REF's own residual (masked). Not
//               oracle blindness: VACUOUS, reported with its kind; run_validate's lap is NOT CONCLUSIVE above 5 % of
//               the control eye-samples (resid alone does not FAIL it).
// Only control laps pay for it (N5DR8Armed: a D sample with a proving control, c8 excluded); oracle laps are unchanged
// unless the twin self-check (gta4_quest_n5d_twin, N5DR8TwinArmed) arms it there.
enum N5DR8 : uint8_t { kN5R8Off = 0, kN5R8Ok, kN5R8None, kN5R8Sub, kN5R8Blind, kN5R8O0Fail, kN5R8Resid, kN5R8Count };
inline constexpr const char* kN5R8Names[kN5R8Count] = {"off", "ok", "none", "sub", "blind", "o0fail", "resid"};
inline bool N5DR8Armed(bool d, uint32_t control) { return d && N5DControlProves(control); }
// THE TWIN SELF-CHECK: gta4_quest_n5d_twin 1 on an oracle lap (control none) draws ALT0 exactly as on a control sample
// - ALT is then undamaged too, so dm (ALT0 vs ALT) must be 0 px on every eye-sample (V's B draw and title re-record are
// deterministic, and the preceding ALT0 scope leaves ALT's draw as it was) and o0 must equal the main compare. The
// verdict is unchanged (r8 off: not a control); run_validate --n5d-twin judges the lap (n5_ab.sh dtwin).
inline bool N5DR8TwinArmed(bool d, uint32_t control, bool twin) { return d && twin && control == kCtlNone; }
// why a control sample carries no R8 (the line's r8w=; 0: ALT0 drawn): not armed (an oracle sample, c8), the twins not
// made (seed), the undamaged B draw refused (draw), its title re-record failed or counted differently from ALT's (rerec),
// the eye's right twin views missing - ALT0's or its D/S twin's (views: that eye only), ALT0's title re-record not
// proven on this eye by its own occlusion pair against T's (title: N5DTitleProof on kN5DqAlt0)
enum N5DR8Why : uint8_t { kN5R8WhyOk = 0, kN5R8WhyOff, kN5R8WhySeed, kN5R8WhyDraw, kN5R8WhyRerec, kN5R8WhyViews,
                          kN5R8WhyTitle, kN5R8WhyCount };
inline constexpr const char* kN5R8WhyNames[kN5R8WhyCount] = {"ok", "off", "seed", "draw", "rerec", "views", "title"};
// the tolerance's FAIL of one compare (N5Judge's tol4 with sent judged: a D sample, N5DSentJudged)
inline bool N5DR8TolFail(const N5CmpStats& s) {
  return s.d4 > N5TolMax(s.px) || s.wl.lost > 0 || (N5VZeroShape(s) && s.d4 >= kN5TolLampMinT4);
}
// a lamp the damage lost whole against the twin (dm: ALT0 lit >= kN5TolLampMinT4 of its exclusive px above the
// tolerance, ALT none) that REF lights too (o0's t4 of it - REF vs T - >= kN5TolLampMinT4): REF vs ALT then has the
// same t4 and the same n5 0, so it loses the lamp whole - its FAIL is proven from REF
inline bool N5DR8LampLostProven(uint32_t dm_t4, uint32_t dm_n5, uint32_t o0_t4) {
  return !dm_n5 && dm_t4 >= kN5TolLampMinT4 && o0_t4 >= kN5TolLampMinT4;
}
inline uint32_t N5DR8LampsProven(const uint32_t* dm_w, const uint32_t* o0_w, uint32_t n) {
  n = std::min(n, kN5CmpMaxLamps);
  uint32_t c = 0;
  for (uint32_t k = 0; k < n; ++k) {
    const uint32_t* a = dm_w + kCwLampBase + kN5CmpLampStride * k;
    const uint32_t* b = o0_w + kCwLampBase + kN5CmpLampStride * k;
    if (N5DR8LampLostProven(a[2], a[3], b[2])) ++c;
  }
  return c;
}
struct N5DR8In {
  bool on = false;  // the eye's dm and o0 words were read (ALT0 drawn, both compares dispatched on this eye)
  N5CmpStats dm, o0;
  // the damage count (0 = nothing damaged, so ALT must equal ALT0), the main compare's class mismatches, the lamps dm
  // lost whole that REF lights (N5DR8LampsProven), and armed = the sample was armed for the twin (N5DR8Armed on an R8
  // build; without the twin a no-reach VACUOUS stays BLIND)
  uint32_t dmg = 0;
  uint64_t main_cls = 0;
  uint32_t lp = 0;
  bool armed = false;
};
// REF itself proves the damage visible: (a) dm's px more than 8 ULP apart minus the px where REF is more than
// kN5TolUlp from ALT0 (o0's d4) exceed the budget - on each remaining px REF is within 4 of ALT0 and ALT more than 8
// from it, so REF vs ALT is more than 4 apart there (the ULP distance is a metric; a class mismatch of ALT0 / ALT
// stays one against a REF of ALT0's class): main.d4 >= dm.d8 - o0.d4 > the budget; (b) a lamp dm lost whole that REF
// lights (N5DR8LampLostProven); (c) dm has class mismatches and the main compare none.
inline bool N5DR8BlindProven(const N5DR8In& r) {
  const uint64_t budget = N5TolMax(r.dm.px);
  return (r.dm.d8 > r.o0.d4 && r.dm.d8 - r.o0.d4 > budget) || r.lp > 0 || (r.dm.cls > 0 && r.main_cls == 0);
}
inline uint8_t N5DR8Of(uint32_t control, uint32_t v, const N5DR8In& r) {
  if (!r.on || !N5DR8Armed(true, control) || v == kLvInfo || v == kLvInvalid) return kN5R8Off;
  if (N5DR8TolFail(r.o0)) return kN5R8O0Fail;
  if (!r.dm.diff) return kN5R8None;
  if (!N5DR8TolFail(r.dm)) return kN5R8Sub;
  if (v == kLvControlOk) return kN5R8Ok;
  // REF vs ALT within the tolerance: blind only when REF proves the damage visible (C1) or nothing was damaged and
  // ALT still differs from ALT0 (C5: a twin break); else the residual of REF explains it (resid)
  return !r.dmg || N5DR8BlindProven(r) ? kN5R8Blind : kN5R8Resid;
}
inline void N5DOracleR8(N5LJudge& j, uint32_t control, const N5DR8In& r) {
  j.r8 = N5DR8Of(control, j.v, r);
  if (j.r8 == kN5R8O0Fail) j.v = kLvInvalid;
  else if (j.r8 == kN5R8None || j.r8 == kN5R8Sub || j.r8 == kN5R8Resid) j.v = kLvVacuous;
  else if (j.r8 == kN5R8Blind) j.v = kLvControlBlind;
  // an R8-armed eye WITHOUT the twin (r8w seed / draw / rerec / views / title) whose BLIND the no-reach heuristics
  // turned VACUOUS stays CONTROL_BLIND: on an R8 build only the twin may clear a BLIND (0 tolerance)
  else if (j.r8 == kN5R8Off && r.armed && !r.on && j.noreach && j.v == kLvVacuous) j.v = kLvControlBlind;
}
// THE V-RAN RULE OF A D SAMPLE. The D modules carry no sentinel (their bytes are the ones the win A/Bs measured), so
// every D sample has sent=off, and by the general rule the V-zero shape (N5VZeroShape: ALT == T on every lit px) was
// INVALID. With T in place that shape is exactly a WHOLE-BLOCK light loss of B - the c9 (806 inverted), c3 / c2 on
// few-lamp blocks and c10 damage, or a real B that lights nothing - so those control samples (and an oracle FAIL of
// that kind) turned INVALID: a control lap NOT CONCLUSIVE, an oracle FAIL hidden under the 5 % INVALID gate. The rule
// now: a D sample's V-zero shape is judged as with sent=ok (chunk_lost: FAIL / CONTROL_OK). Sound because V's B IS live
// B's own draw() (N5AtHead's vcall: the same pipeline, list, quads and stencil test live records - not a separate
// replay that could silently not run), and the oracle lap must PASS >= 30 samples with B lamps per eye whose shape is
// NOT the V-zero one (run_validate / n0_summary: the PASS floor counts only those) - V provably draws on that build. An
// occlusion query around V's B draw cannot prove "V ran" here: the laps run the discard arm (gta4_quest_n5d_discard 1),
// where a zero sum is discarded, so a whole-block loss counts 0 samples exactly like a V that never rasterised (the B
// query is logged, dq=b:, as a diagnostic only). Any other sentinel state (an L sample) is returned unchanged.
inline N5SentState N5DSentJudged(bool d_sample, N5SentState ss) {
  return d_sample && ss == kSentOff ? kSentOk : ss;
}
// the per-eye proof that T (and ALT) got the title commands. V records the title commands twice (scope 1: ALT after B;
// scope 2: T); the right eye of each scope is the stereo tape's replay, so nothing in the compare showed that the
// right eye's T really holds the title light (an ALT with it and a T without it brings back a false PASS on that eye).
// Each title re-record is bracketed by an occlusion query per eye (quest_stereo::NdQueryEyesBegin: the left eye's
// query recorded, the right eye's taped into the replay; one query over both views in a multiview scope), and so is
// V's B draw (diagnostic only, see N5DSentJudged). Query pairs: [0, 1] B, [2, 3] ALT's title commands, [4, 5] T's
// (left, right; a multiview scope's one query uses both indices); [6, 7] ALT0's title commands (the undamaged twin's
// re-record: its own proof against T's, N5DTitleProof(t, ALT0's, T's) - without it that eye has no R8, r8w title).
// N5DqMode = how a query pair was begun (NdQueryEyesBegin's answer 0..4, kN5DqOwn: no recorded stereo frame - the
// renderer's own left query).
enum N5DqMode : uint8_t { kN5DqNone = 0, kN5DqTaped, kN5DqMv, kN5DqLeft, kN5DqRefused, kN5DqOwn, kN5DqModeCount };
inline constexpr uint32_t kN5DqQueries = 8;
inline constexpr uint32_t kN5DqB = 0, kN5DqAlt = 1, kN5DqT = 2, kN5DqAlt0 = 3;
inline constexpr uint32_t kN5DqPairs = kN5DqQueries / 2;
// The samples passed in eye `eye` of query pair (q0, q1) begun in `mode` (a0 / a1: availability); -1 = unknown (not
// begun, refused, not available, an eye the mode has no query for). A multiview pair's count is both views' total, for
// either eye (the views are one recording: no per-eye split).
inline int64_t N5DqEyeCount(uint8_t mode, uint32_t eye, bool a0, uint64_t q0, bool a1, uint64_t q1) {
  switch (mode) {
    case kN5DqTaped:
      return eye == 0 ? (a0 ? int64_t(q0) : -1) : (a1 ? int64_t(q1) : -1);
    case kN5DqMv:
      return a0 && a1 ? int64_t(q0 + q1) : -1;
    case kN5DqLeft:
    case kN5DqOwn:
      return eye == 0 && a0 ? int64_t(q0) : -1;
    default:
      return -1;
  }
}
// The eye's title proof: no title command (t 0: T = B0, nothing to prove), or both scopes' title counts known and either
// both 0 (the title commands drew nothing visible in this eye, in ALT and T alike) or both > 0. Anything else (unknown,
// ALT lit by them and T not, or T and not ALT) means the two re-records differ on this eye: the sample is INVALID there
// (an oracle failure, counted by the 5 % INVALID gate; run_validate n5_d_title_proof mirrors it from dq=).
inline bool N5DTitleProof(uint32_t t, int64_t alt_q, int64_t t_q) {
  if (!t) return true;
  if (alt_q < 0 || t_q < 0) return false;
  return (alt_q > 0) == (t_q > 0);
}
// (check D1) the eye's verdict without the title proof: a D eye whose ALT / T title re-records may differ is INVALID
// (an oracle failure) - but only a verdict that is NOT a FAIL is demoted. The missing proof can make ALT lack or
// carry title light T has not, never prove live B right: a FAIL there stays FAIL (counted as one, and it latches D
// off); demoting every verdict would hide a real FAIL under the 5 % INVALID gate and the FAIL latch. run_validate
// n5_l_tol_verdict mirrors it.
inline N5LVerdict N5DTitleDemote(bool d, bool available, bool t_proof, N5LVerdict v) {
  return d && available && !t_proof && v != kLvFail ? kLvInvalid : v;
}
// (check D3) the ALT / T title occlusion count ratio of an eye (dq= r:, a note: the proof itself is only 0 vs > 0 on
// both sides): -1 when unknown (either count unknown) or T's count is 0
inline double N5DqRatio(int64_t alt_q, int64_t t_q) {
  if (alt_q < 0 || t_q <= 0) return -1.0;
  return double(alt_q) / double(t_q);
}

// ---- (S3) the tile quads (gta4_quest_n5d_quads 1) ---------------------------------------------------------------
// B drawn by our own pipeline (n5_l.inc N5AtHead: n5_lamps_dq.vert / n5_lamps_dq.frag on nd_pipeline_layout_) as one
// instanced quad (two triangles, 6 vertices) per NON-EMPTY 32 px tile within the B scissor, in place of the carrier's
// full-screen primitive: only the listed tiles are rasterised. The fragment stage runs the same body (n5_lamps_d.glsl)
// with the ANALYTIC ray (nd_raymap.h NdSunMapsVs0: vs0's own affine map ray = c14 + n.x (-c209.x c12) + n.y (-c209.y
// c13), n = the pixel centre's guest NDC; evaluated per pixel in nd_ov.comp's ndRayAt order, `precise`) in place of
// vs0's interpolated ray. The quad block (set 2 binding 0, VS | FS on nd_ubo_set_layout_; 4608 B = uvec4[288]):
//   vec4 0..3  ray0 (xyz, w = vs0's v1.w = 1), ray_x, ray_y, ndc_map (guest ndc.xy = (gid + 0.5) * map.xy + map.zw)
//   vec4 4     (2 / W, 2 / H, W, H) f32 - the VS's px -> NDC (the pipeline's viewport is the whole eye image)
//   vec4 5     (tiles_x, quad count, W, H) u32
//   vec4 6..7  reserved 0
//   vec4 8 ..  the quads' tile indices, u16, 8 per vec4 (quad i: vec4 8 + i / 8, component (i / 2) % 4, half i % 2)
inline constexpr uint32_t kN5DQuadVec4 = 288u;
inline constexpr uint32_t kN5DQuadBytes = kN5DQuadVec4 * 16u;  // 4608
inline constexpr uint32_t kN5DQuadWords = kN5DQuadVec4 * 4u;
inline constexpr uint32_t kN5DQuadHdrVec4 = 8u;
inline constexpr uint32_t kN5DQuadMax = (kN5DQuadVec4 - kN5DQuadHdrVec4) * 8u;  // 2240
// every tile of a v2 list fits; an XL list may have more non-empty tiles than the block: the caller checks
// N5DQuadsFit and refuses the quads (kDbQuad) - never a truncated quad list
static_assert(kN5DQuadMax >= kN5DMaxTilesV2 && kN5DMaxTiles <= 0xFFFFu, "S3: every v2 tile fits the quad block");
inline bool N5DQuadsFit(uint32_t nq) { return nq <= kN5DQuadMax; }
struct N5DQuadRay {
  float ray0[4] = {0, 0, 0, 1}, ray_x[4] = {}, ray_y[4] = {}, ndc_map[4] = {};
};
// The quads: every tile whose module-read count is non-zero (N5DWordsTile: the clamp to 32, the pool bound) and whose
// px rect [tx 32, min((tx + 1) 32, W)) x (y alike) meets the effective scissor `sc` (physical px; the rest the scissor
// drops anyway), row-major. Returns their count (out.size()).
inline uint32_t N5DQuadTiles(const uint32_t* words, uint32_t width, uint32_t height, const N5PxRect& sc,
                             std::vector<uint16_t>& out) {
  out.clear();
  const uint32_t tiles_x = words[19], tiles_y = words[20];
  if (!width || !height || !tiles_x || !tiles_y || uint64_t(tiles_x) * tiles_y > N5DWordsLayout(words).max_tiles ||
      sc.Empty())
    return 0;
  for (uint32_t ty = 0; ty < tiles_y; ++ty) {
    const int32_t y0 = int32_t(ty * kN5DTilePx), y1 = int32_t(std::min((ty + 1) * kN5DTilePx, height));
    if (y1 <= sc.y0 || y0 >= sc.y1 || y0 >= int32_t(height)) continue;
    for (uint32_t tx = 0; tx < tiles_x; ++tx) {
      const int32_t x0 = int32_t(tx * kN5DTilePx), x1 = int32_t(std::min((tx + 1) * kN5DTilePx, width));
      if (x1 <= sc.x0 || x0 >= sc.x1 || x0 >= int32_t(width)) continue;
      uint32_t off = 0, count = 0;
      if (!N5DWordsTile(words, x0, y0, &off, &count) || !count) continue;
      out.push_back(uint16_t(ty * tiles_x + tx));
    }
  }
  return uint32_t(out.size());
}
inline void N5DPackQuads(const N5DQuadRay& r, uint32_t width, uint32_t height, uint32_t tiles_x,
                         const std::vector<uint16_t>& tiles, uint32_t* q) {
  std::memset(q, 0, kN5DQuadBytes);
  std::memcpy(q + 0, r.ray0, 16);
  std::memcpy(q + 4, r.ray_x, 16);
  std::memcpy(q + 8, r.ray_y, 16);
  std::memcpy(q + 12, r.ndc_map, 16);
  const float s[4] = {width ? 2.0f / float(width) : 0.0f, height ? 2.0f / float(height) : 0.0f, float(width),
                      float(height)};
  std::memcpy(q + 16, s, 16);
  const uint32_t n = uint32_t(std::min<size_t>(tiles.size(), kN5DQuadMax));
  q[20] = tiles_x;
  q[21] = n;
  q[22] = width;
  q[23] = height;
  for (uint32_t i = 0; i < n; ++i) q[kN5DQuadHdrVec4 * 4u + (i >> 1)] |= uint32_t(tiles[i]) << (16u * (i & 1u));
}
// The VS's corner (host twin of n5_lamps_dq.vert, fp32 in its order): quad `inst`, vertex `vtx` (0..5: (0,0) (1,0)
// (0,1) / (1,0) (1,1) (0,1)) -> NDC. false: the instance holds no tile (the VS collapses it to a point).
inline bool N5DQuadCorner(const uint32_t* q, uint32_t inst, uint32_t vtx, float out[2]) {
  out[0] = out[1] = 0.0f;
  const uint32_t tiles_x = q[20], n = std::min(q[21], kN5DQuadMax), w = q[22], h = q[23];
  if (inst >= n || !tiles_x) return false;
  const uint32_t tile = (q[kN5DQuadHdrVec4 * 4u + (inst >> 1)] >> (16u * (inst & 1u))) & 0xFFFFu;
  const uint32_t tiles_y = (h + kN5DTilePx - 1u) / kN5DTilePx;
  if (tile >= tiles_x * tiles_y) return false;
  const uint32_t c = vtx % 6u;
  const uint32_t cx = (c == 1u || c == 3u || c == 4u) ? 1u : 0u, cy = (c == 2u || c == 4u || c == 5u) ? 1u : 0u;
  const uint32_t px = std::min((tile % tiles_x + cx) * kN5DTilePx, w), py = std::min((tile / tiles_x + cy) * kN5DTilePx, h);
  float sx, sy;
  std::memcpy(&sx, &q[16], 4);
  std::memcpy(&sy, &q[17], 4);
  volatile float ax = float(px) * sx, ay = float(py) * sy;
  out[0] = ax - 1.0f;
  out[1] = ay - 1.0f;
  return true;
}
// The fragment stage's analytic ray at image pixel (gx, gy) (host twin of n5_lamps_dq.frag: nd_raymap.h NdRayAt's
// operations and order, each rounded to fp32: the module's `precise`).
inline void N5DQuadRayAt(const N5DQuadRay& r, uint32_t gx, uint32_t gy, float out[3]) {
  const float px = float(gx) + 0.5f, py = float(gy) + 0.5f;
  volatile float mx = px * r.ndc_map[0], my = py * r.ndc_map[1];
  const float nx = mx + r.ndc_map[2], ny = my + r.ndc_map[3];
  for (int i = 0; i < 3; ++i) {
    volatile float a = nx * r.ray_x[i];
    volatile float b = r.ray0[i] + a;
    volatile float c = ny * r.ray_y[i];
    out[i] = b + c;
  }
}

// ---- the carrier's coverage: the px S2's full-screen primitive rasterises ---
// The quads rasterise the listed tiles within their scissor; S2 rasterises vs0's primitive within the B scissor. Equal
// output needs the quads' scissor = the B scissor intersected with the px the carrier covers. vs0 (nd_light_families.h
// NdSunVsSupported): n = 2 a - 1, gl_Position.xy = (n.x + hx, -(n.y + hy)) (w = 1; hx = 1 / lw, hy = -1 / lh, the
// final VS's half-pixel offsets, nd_raymap.h NdHalfPixelOffsets), v0 = a + 0.5 c208.zw' (the G-buffer uv).
// PREMISE [A] 1: the primitive spans exactly a in [0, 1]^2 (the full-screen quad / rect whose uv covers the image
// once). Device NDC: x in [-1 + hx, 1 + hx], y in [-1 - hy, 1 - hy] (each corner rounded once to fp32, as the module
// adds), clipped to [-1, 1]; the effective VkViewport (SelectNativeViewport: height > 0) maps it to fb = v.xy +
// (ndc + 1) v.wh / 2; the rasteriser snaps an edge to 2^-bits px (VkPhysicalDeviceLimits::subPixelPrecisionBits).
// A px (centre i + 0.5) is covered when its centre lies inside; on an edge the tie rule decides. PREMISE [A] 2: the
// top-left rule (left / top edges include their centres, right / bottom exclude them: the D3D rule; the PC GPU's
// harness run checks this function against its rasteriser, run_n5d_gpu_equiv.sh "vs0 coverage").
// `ties` (bits 1 left, 2 top, 4 right, 8 bottom): edges that fall on a px centre of the image after the snap - the
// tie rule decided that column / row. ok = false: an edge lies a quarter .. one subpixel step from a px centre (where
// rounding and truncating snaps disagree), or an edge made by the VIEWPORT clip (the bound of a fractional viewport)
// where the two known clip models disagree - the geometric clip (a px centre inside the clipped primitive, the tie
// rule on the bound) and the guard-band clip with the viewport rounded out to whole px (a px overlapping the
// viewport: what the PC GPU does, the harness' "vs0 coverage"); they agree when the bound is a px boundary (the
// device's eye: 0 / W / H) or lies on the right side of a px centre. Never ambiguous on the device's eye (vs0's
// edges 0.5, the viewport's 0 / W / H).
struct N5DCarrierCover {
  N5PxRect rect;      // [x0, x1) x [y0, y1), clamped to the image
  uint32_t ties = 0;  // (bits 1 left, 2 top, 4 right, 8 bottom)
  bool ok = false;
};
inline N5DCarrierCover N5DCarrierCoverOf(const float vk_viewport[4], float hx, float hy, uint32_t width,
                                         uint32_t height, uint32_t subpx_bits) {
  N5DCarrierCover c;
  const double vx = vk_viewport[0], vy = vk_viewport[1], vw = vk_viewport[2], vh = vk_viewport[3];
  if (!(vw > 0.0) || !(vh > 0.0) || !std::isfinite(vx) || !std::isfinite(vy) || !std::isfinite(hx) ||
      !std::isfinite(hy) || !width || !height || subpx_bits > 16)
    return c;
  // the module's corners in fp32 (n = -1 / +1 exactly: (a - 1) + a)
  volatile float xl = -1.0f + hx, xr = 1.0f + hx;
  volatile float yn = -1.0f + hy, yp = 1.0f + hy;
  const double nx0 = std::max(-1.0, double(xl)), nx1 = std::min(1.0, double(xr));
  const double ny0 = std::max(-1.0, std::min(-double(yn), -double(yp)));
  const double ny1 = std::min(1.0, std::max(-double(yn), -double(yp)));
  if (!(nx1 > nx0) || !(ny1 > ny0)) {
    c.ok = true;  // (nothing covered: an empty rect)
    return c;
  }
  const double grid = std::ldexp(1.0, int(subpx_bits));
  bool ok = true;
  // the px index where coverage starts (left / top edge, `lo`) or ends (right / bottom edge, exclusive) for an edge at
  // fb e: a tie (e on the centre after the snap) -> that centre's px (included as a start, excluded as an end: the
  // top-left rule); else the first px whose centre lies past e. A viewport-clip edge (`clip`): that index must equal
  // the rounded-out viewport's (lo: floor(e), else ceil(e)) - else ambiguous
  const auto at = [&](double e, uint32_t bit, bool clip, bool lo) -> int64_t {
    const double cs = std::floor(e) + 0.5;  // (the px centre nearest e)
    const double d = std::fabs(e - cs) * grid;  // (subpixel steps)
    int64_t i;
    if (d < 0.25) {
      c.ties |= bit;
      i = int64_t(std::floor(e));
    } else {
      if (d < 1.0) ok = false;
      i = int64_t(std::ceil(e - 0.5));
    }
    if (clip) {
      const double eb = std::round(e * grid) / grid;  // (the snapped bound)
      if (i != int64_t(lo ? std::floor(eb) : std::ceil(eb))) ok = false;
    }
    return i;
  };
  const bool cx0 = !(double(xl) > -1.0), cx1 = !(double(xr) < 1.0);
  const bool cy0 = ny0 == -1.0, cy1 = ny1 == 1.0;
  const int64_t x0 = at(vx + (nx0 + 1.0) * vw * 0.5, 1u, cx0, true);
  const int64_t y0 = at(vy + (ny0 + 1.0) * vh * 0.5, 2u, cy0, true);
  const int64_t x1 = at(vx + (nx1 + 1.0) * vw * 0.5, 4u, cx1, false);
  const int64_t y1 = at(vy + (ny1 + 1.0) * vh * 0.5, 8u, cy1, false);
  const auto clampi = [](int64_t v, uint32_t hi) { return int32_t(std::clamp<int64_t>(v, 0, int64_t(hi))); };
  c.rect = {clampi(x0, width), clampi(y0, height), clampi(x1, width), clampi(y1, height)};
  // (only a tie on a centre inside the image decided a px)
  if (x0 < 0 || x0 >= int64_t(width)) c.ties &= ~1u;
  if (y0 < 0 || y0 >= int64_t(height)) c.ties &= ~2u;
  if (x1 < 0 || x1 >= int64_t(width)) c.ties &= ~4u;
  if (y1 < 0 || y1 >= int64_t(height)) c.ties &= ~8u;
  c.ok = ok;
  return c;
}
inline N5PxRect N5PxIntersect(const N5PxRect& a, const N5PxRect& b) {
  return {std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
}
// Does a tie line of `cv` (a column / row the tie rule decided) lie inside the scissor `sc`?
inline bool N5DCoverTieIn(const N5DCarrierCover& cv, const N5PxRect& sc) {
  if (sc.Empty()) return false;
  const bool cols = ((cv.ties & 1u) && cv.rect.x0 >= sc.x0 && cv.rect.x0 < sc.x1) ||
                    ((cv.ties & 4u) && cv.rect.x1 >= sc.x0 && cv.rect.x1 < sc.x1);
  const bool rows = ((cv.ties & 2u) && cv.rect.y0 >= sc.y0 && cv.rect.y0 < sc.y1) ||
                    ((cv.ties & 8u) && cv.rect.y1 >= sc.y0 && cv.rect.y1 < sc.y1);
  return cols || rows;
}

}  // namespace quest_n5
