// The stereo patch's view of a module, so that a SPIR-V rewrite applied AFTER the stereo patch can
// prove it would not have changed the stereo patch's decision.
//
// The stereo patch (quest/stereo/stereo_spirv.h, run by quest_stereo::PatchGuestShader
// from apply_relaxed in graphics_system.cpp) decides two things per module:
//  * VS only, PatchVertexEyeMatrix: "camera" = the module reads a projection
//    register c0..c11 of the vertex bank, either as a UBO access chain into
//    binding 0 with a constant register index < 12, or as a BDA load
//    ConvertUToPtr/Bitcast(IAdd(push.VertexShaderConstants, const < 192))
//    (stereo_spirv.h, the `camera` block before "Position: a plain Output").
//    Camera -> gl_Position = m * gl_Position + o; no camera -> unchanged. (K1-S,
//    gta4_quest_k1_eye_affine: the tail is gl_Position + o instead -- only the tail's form differs,
//    the decision is the same; the audit always runs the default form on its copies.)
//  * VS and PS, PatchEyeCameraPosition: the whole-register loads of c15 of the
//    stage's own bank (UBO binding 0/1 index 15, or BDA bank + 240) become
//    c15 + c12 * k.
//
// The audit runs both functions on COPIES (nothing is written back) and reports
// the camera decision and the c15 load count. Running them on a module the
// stereo patch already patched is fine for a before/after comparison: its
// own additions are push-constant chains with member index >= 3 (never the
// bank member 0/1 a BDA camera read starts from) and FAdd/FMul after the c15
// loads (the c15 loads themselves stay), so the decision and the count are
// those of the module the stereo patch saw. The K1-S tail (one push chain to o,
// one FAdd) is of the same kind, and K1-R(a) (k1_spirv.h) runs after the audit
// and changes only integer conversions of dynamic indices, never a constant
// register index the classifier resolves (host test quest/m28/tests/k1_tests.cpp).
//
// Include at global scope (it includes stereo/stereo_spirv.h, namespace
// quest_stereo). Cost: two extra stereo-patch runs per module, at shader
// registration, only while the caller's rewrite is enabled.
#pragma once

#include <cstdint>
#include <vector>

#include "stereo/stereo_spirv.h"

struct NdStereoView {
  quest_stereo::SpirvPatchStatus vs_status = quest_stereo::SpirvPatchStatus::kNotVertex;
  quest_stereo::SpirvPatchStatus c15_status = quest_stereo::SpirvPatchStatus::kInvalid;
  uint32_t c15_loads = 0;
  // VS: true when PatchVertexEyeMatrix took the module for a camera shader. Its
  // only status that means "classified, no camera" is kNoCamera; kNotVertex and
  // the kUnsupported returned before classification are the same for any module
  // a rewrite of loads produces (they depend only on entry points and types).
  bool camera() const { return vs_status != quest_stereo::SpirvPatchStatus::kNoCamera; }
};

inline NdStereoView NdStereoClassify(const std::vector<uint32_t>& words, bool vertex) {
  NdStereoView view;
  if (vertex) {
    std::vector<uint32_t> copy = words;
    view.vs_status = quest_stereo::PatchVertexEyeMatrix(copy);
  }
  std::vector<uint32_t> copy = words;
  const quest_stereo::CameraPatchResult c15 = quest_stereo::PatchEyeCameraPosition(copy, vertex);
  view.c15_status = c15.status;
  view.c15_loads = c15.loads;
  return view;
}

// The stereo decision changed between `before` and `after` (VS camera
// classification, or the set of c15 loads the camera-position patch rewrites).
inline bool NdStereoViewChanged(const NdStereoView& before, const NdStereoView& after) {
  return before.camera() != after.camera() || before.c15_status != after.c15_status ||
         before.c15_loads != after.c15_loads;
}
