// The verdict of the stereo layer on the FULL resolve's fragment scope (quest/stereo/stereo_tape.cpp
// NdHostScopeNoTaint). Std-free, header-only: included by stereo_tape.cpp (global scope) and by the host test
// quest/deferred/tests/nd_taa_tests.cpp.
//
//   has_recorder  the command buffer is recorded by the stereo layer (Rec(cb) != nullptr). Without one WBeginRendering
//                 passed the scope straight to the driver: it is open, nothing is taped - draw, no taint.
//   in_scope      the recorder opened this scope (r->in_scope). A recorder WITHOUT an open scope means the layer dropped
//                 the begin (dead_skip / nfg_skip, stereo_tape.cpp WBeginRendering): the binds and the draw would be
//                 dropped too, the attachments stay unwritten - REFUSE (this answered "draw" before, and the frame was
//                 counted as a resolve whose display / history nobody wrote).
//   eye_scope     an eye scope (taped, replayed for the right eye): REFUSE.
// Otherwise: draw, and the caller marks the open scope read-tainted (scope_read_tainted = true): the scope samples the eye
// images into non-eye attachments by design, and the M4c read taint (CheckHostSetTaint / NoteSampledViews) would turn
// those attachments into eye images; a scope already marked read-tainted is skipped by both.
#pragma once

enum NdTaaFragScopeVerdict : unsigned {
  kNdTaaFragScopeDraw = 0,       // no recorder: draw, nothing to mark
  kNdTaaFragScopeDrawTaint = 1,  // an open non-eye scope of the recorder: mark it read-tainted, then draw
  kNdTaaFragScopeRefuse = 2,     // no open scope (dropped) or an eye scope: draw nothing
};
inline NdTaaFragScopeVerdict NdTaaFragScopeJudge(bool has_recorder, bool in_scope, bool eye_scope) {
  if (!has_recorder) return kNdTaaFragScopeDraw;
  if (!in_scope || eye_scope) return kNdTaaFragScopeRefuse;
  return kNdTaaFragScopeDrawTaint;
}
