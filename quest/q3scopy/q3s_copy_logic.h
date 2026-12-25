// Q3SCOPY (Quest 3S): the depth handoff P8 "in one touch".
// Std only: graphics_system.cpp (quest/q3scopy/q3s_copy.inc: the frame latch, the decision, the log line),
// vulkan_device.cpp (the launch-time extension request), host tests (quest/q3scopy/tests/q3s_copy_tests.cpp).
// Analysis:
//
// What P8 does today (RecordDepthSurfaceHandoff, the attachment transport; per eye, 1440 x 1488 D32_SFLOAT_S8):
//   a pass with d810 only, load ops CLEAR depth 0.0 / stencil 0x80, then one full-screen triangle with
//   scene_depth_handoff_ps.glsl: depth = texelFetch(G depth); packed = the guest 24-bit encoding of it;
//   `if (packed == 0) discard; gl_FragDepth = depth;` with depth ALWAYS + write and stencil ALWAYS / REPLACE 0xFF.
//   Every pixel is touched twice: by the load-op clear (D32 + S8) and by the draw.
//
// The lever (debug.gta4.q3s_copy). The same pass, barriers, descriptor, triangle and pipeline state; another
// fragment shader (q3s_copy_p8_ps.glsl) with no discard that writes EVERY fragment:
//   packed == 0 ? (depth 0.0, stencil 0x80): (depth, stencil 0xFF)
// (the stencil byte through gl_FragStencilRefARB, VK_EXT_shader_stencil_export), and load ops DONT_CARE.
//
// Exactness (OldPixel / NewPixel below are the per-fragment model; the conditions are the refusals of Decide).
//  * Old result of a fragment = packed == 0 ? the clear values: (depth, 0xFF); the clear values are (0.0, 0x80).
//    The new shader writes exactly that function; the `packed` expression is the same text in both shaders.
//  * Every pixel of the pass's render area must be covered by the draw (else DONT_CARE leaves it undefined where
//    CLEAR gave the clear values). The triangle covers the whole target, viewport and scissor are the whole target.
//    The stereo layer clamps the scissor to the eye window together with the render area (WSetScissor) - the
//    covered set stays the render area - but the lever still takes only scopes whose areas are the whole target in
//    both eyes (kWhyWindow otherwise): then nothing about the window's copies has to be argued. The one treatment
//    that scissors below the area is CXMRT tiny mode (debug.gta4.gmrt 11 / 15, a ceiling diagnostic of the G
//    scope): not combined with this lever.
//  * Outside the render area neither form touches anything. A skipped scope (dead, a ceiling arm) runs neither.
//  * Under a VRS rate map the decision is per coarse fragment in both forms (discard kills the whole coarse
//    fragment, the write covers it), provided the driver shades a stencil-exporting shader at the same rate as a
//    FragDepth-writing one (both are "shader depth / stencil writes" of
//    fragmentShadingRateWithShaderDepthStencilWrites). NOT verifiable without a headset: see the doc's risks.
//  * A multisampled target, a non-rebuild policy and a D3 frame (the handoff folded into P11, nd_r3_chain.inc) keep
//    today's path.
//
// Value of debug.gta4.q3s_copy: empty / "0" / anything else = today (and no log line); "1" = on; "ab" = on in
// phase 1 of the q3s A/B pairs (quest/xr/q3s_ab.h). The device extension is requested at device creation only when
// the value asks for the lever (WantsExtension): set the property BEFORE the launch, else every handoff is refused
// "noext".
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace quest_q3scopy {

constexpr const char* kProp = "debug.gta4.q3s_copy";
constexpr uint8_t kEmptyStencil = 0x80;    // = kForwardEmptySceneStencil (forward_stencil.h; static_assert in the .inc)
constexpr uint8_t kCoveredStencil = 0xFF;  // = kForwardCoveredSceneStencil

enum Mode : uint8_t { kOff = 0, kOn = 1, kAb = 2 };

// `len` / `value` as __system_property_get returns them.
inline Mode Parse(int len, const char* value) {
  if (!value || len <= 0) return kOff;
  if (len == 1 && value[0] == '1') return kOn;
  if (len == 2 && value[0] == 'a' && value[1] == 'b') return kAb;
  return kOff;
}
// Device creation: the stencil-export extension is asked for only when the lever is.
inline bool WantsExtension(Mode m) { return m != kOff; }
// This frame: on, or phase 1 of an A/B pair.
inline bool Resolve(Mode m, bool phase1) { return m == kOn || (m == kAb && phase1); }

enum Why : uint8_t {
  kTake = 0,
  kWhyOff,     // the frame's latch is off (A/B phase 0)
  kWhyNoExt,   // VK_EXT_shader_stencil_export is not enabled on the device (prop set after the launch / no driver support)
  kWhyPolicy,  // not ForwardStencilHandoffPolicy::kRebuildSceneCoverage
  kWhyMsaa,    // a multisampled destination
  kWhyD3,      // gta4_quest_nd_chain & 4 owns the handoff this frame
  kWhyWindow,  // the scope's area is not the whole target in both eyes, or a multiview candidate
  kWhyPipe,    // the one-touch pipeline could not be created (latched until the restart)
  kWhyCount
};
constexpr const char* kWhyName[kWhyCount] = {"take", "off", "noext", "policy", "msaa", "d3", "window", "pipe"};

struct In {
  bool on = false;             // the frame's latch (Resolve)
  bool ext = false;            // the device extension is enabled
  bool rebuild = false;        // kRebuildSceneCoverage
  bool single_sample = false;  // destination samples == 1
  bool d3_frame = false;       // nd_r3_chain_frame_ & 2
  bool pipe_failed = false;    // the latch of a failed pipeline creation
};
// Before the pipeline is asked for (the area is checked later, at the scope: AreaWhy).
inline Why Decide(const In& in) {
  if (!in.on) return kWhyOff;
  if (!in.ext) return kWhyNoExt;
  if (!in.rebuild) return kWhyPolicy;
  if (!in.single_sample) return kWhyMsaa;
  if (in.d3_frame) return kWhyD3;
  if (in.pipe_failed) return kWhyPipe;
  return kTake;
}

struct Rect {
  int32_t x = 0, y = 0;
  uint32_t w = 0, h = 0;
};
// The stereo layer's treatment of the scope (quest_stereo::ScopeTreatment): kind 0 = not a recorded stereo frame
// (begun as recorded), 1 = eye scope (left + right areas), 2 = mixed, 3 = shared. The draw covers the whole target;
// the scope is taken only when its area is the whole target in every eye it runs for.
inline Why AreaWhy(uint8_t kind, bool multiview, const Rect& left, const Rect& right, uint32_t width,
                   uint32_t height) {
  const auto whole = [&](const Rect& r) { return r.x == 0 && r.y == 0 && r.w == width && r.h == height; };
  if (multiview || !width || !height) return kWhyWindow;
  if (!whole(left)) return kWhyWindow;
  if (kind == 1 && !whole(right)) return kWhyWindow;
  return kTake;
}

struct Counts {
  uint32_t frames = 0;    // frames of the window
  uint32_t asked = 0;     // frames whose property value asked for the lever (kOn / kAb)
  uint32_t handoffs = 0;  // depth handoffs seen while asked
  uint32_t taken = 0;     // handoffs recorded in one touch
  uint32_t why[kWhyCount] = {};
  uint32_t fov = 0;       // taken handoffs whose left scope begins with the VRS rate map (informational)
};

// The line every 120 frames (tag GTA4ND). Returns the length (0: nothing to say - the lever was never asked for).
inline int Format(char* out, size_t size, Mode mode, const Counts& c) {
  if (!out || !size || !c.asked) return 0;
  return std::snprintf(out, size,
                       "Q3SCOPY mode=%u frames=%u taken=%u refused=off:%u,noext:%u,policy:%u,msaa:%u,d3:%u,"
                       "window:%u,pipe:%u handoffs=%u fov=%u",
                       unsigned(mode), c.frames, c.taken, c.why[kWhyOff], c.why[kWhyNoExt], c.why[kWhyPolicy],
                       c.why[kWhyMsaa], c.why[kWhyD3], c.why[kWhyWindow], c.why[kWhyPipe], c.handoffs, c.fov);
}

// ---- The per-fragment model of both shaders (host tests; IEEE single, no flush-to-zero).
inline uint32_t Bits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}
// depth20e4 of scene_depth_handoff_ps.glsl / q3s_copy_p8_ps.glsl (the guest's 20e4 float24 depth).
inline uint32_t Depth20e4(float depth) {
  if (!(depth > 0.0f)) return 0u;
  uint32_t bits = Bits(depth);
  if (bits >= 0x3FFFFFF8u) return 0xFFFFFFu;
  if (bits < 0x38800000u) {
    uint32_t shift = 113u - (bits >> 23u);
    if (shift > 24u) shift = 24u;
    bits = (0x800000u | (bits & 0x7FFFFFu)) >> shift;
  } else {
    bits += 0xC8000000u;
  }
  return (bits >> 3u) & 0xFFFFFFu;
}
// uint(roundEven(clamp(depth, 0.0, 1.0) * 16777215.0)) (a NaN clamps to 0 here; on the GPU the expression is the
// same instruction sequence in both shaders, whatever it gives).
inline uint32_t Unorm24(float depth) {
  float c = depth > 0.0f ? (depth < 1.0f ? depth : 1.0f) : 0.0f;
  const float v = c * 16777215.0f;
  float f = float(uint32_t(v));  // v in [0, 2^24): floor
  const float frac = v - f;
  if (frac > 0.5f || (frac == 0.5f && (uint32_t(f) & 1u))) f += 1.0f;
  return uint32_t(f);
}
inline uint32_t Packed(float depth, bool float24) { return float24 ? Depth20e4(depth) : Unorm24(depth); }

struct Px {
  uint32_t depth_bits = 0;
  uint8_t stencil = 0;
  bool operator==(const Px& o) const { return depth_bits == o.depth_bits && stencil == o.stencil; }
};
// What the attachment stores for a written FragDepth: clamped to the viewport's [0, 1] (both forms alike).
inline uint32_t Stored(float depth) { return Bits(depth > 1.0f ? 1.0f : depth); }
// Today: the load-op clear, then the draw (discard keeps the clear values).
inline Px OldPixel(float depth, bool float24) {
  Px p{Bits(0.0f), kEmptyStencil};  // CLEAR 0.0 / 0x80
  if (Packed(depth, float24) == 0u) return p;  // discard
  p.depth_bits = Stored(depth);                // gl_FragDepth = depth
  p.stencil = kCoveredStencil;                 // ALWAYS / REPLACE 0xFF
  return p;
}
// One touch: load ops DONT_CARE (the incoming values are arbitrary), every fragment written.
inline Px NewPixel(float depth, bool float24, Px undefined_before) {
  Px p = undefined_before;
  const bool covered = Packed(depth, float24) != 0u;
  p.depth_bits = covered ? Stored(depth) : Bits(0.0f);       // gl_FragDepth = covered ? depth : 0.0
  p.stencil = covered ? kCoveredStencil : kEmptyStencil;     // gl_FragStencilRefARB, ALWAYS / REPLACE
  return p;
}

}  // namespace quest_q3scopy
