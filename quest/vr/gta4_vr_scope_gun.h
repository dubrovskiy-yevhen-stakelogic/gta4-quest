#pragma once
// The sniper rifle as drawn, for the scope lens (quest/xr/xr_scope_logic.h). Pure, host-tested in
// quest/vr/tests/vr_arm_wfollow_tests.cpp.
//
// The lens rows (SCOPE FORWARD / UP / RIGHT) are measured from the grip along the controller's aim: the place of the rifle
// in a steady right hand. SteadyGun is that place (the rifle in the grip frame); Correction is the rigid move from it to
// where the rifle was really placed for this frame, in the frame of the grip that holds it: identity in a steady right
// hand, the whole difference while it is drawn, in the left hand, in both hands or out of reach.
#include <cmath>

#include "gta4_vr_arm_aim.h"
#include "gta4_vr_arm_body.h"

namespace gta4_vr_scopegun {
namespace A = gta4_vr_armik;
namespace R = gta4_vr_armrdr;
namespace aim = gta4_vr_armaim;

constexpr float kRelKeepMm = 15.f, kRelKeepDeg = 3.f, kRelEase = .05f;
constexpr int kRelBreak = 8;

// The game's constant wrist -> weapon relation of one weapon type. The first sample counts at once; two phases a
// centimetre apart settle on their mean; another relation replaces it after kRelBreak samples in a row.
struct GripRel {
  bool ok = false;
  int off = 0;
  A::Mat34 rel{};
};
inline void NoteRel(GripRel& g, const A::Mat34& wrist, const A::Mat34& weapon) {
  const A::Mat34 rel = A::InverseAffine(wrist) * weapon;
  if (!A::Finite(rel)) return;
  if (g.ok) {
    const aim::RelDiffV d = aim::RelDiff(rel, g.rel);
    if (d.mm <= kRelKeepMm && d.deg <= kRelKeepDeg) {
      g.off = 0;
      g.rel.d = g.rel.d + (rel.d - g.rel.d) * kRelEase;
      return;
    }
    if (++g.off < kRelBreak) return;
  }
  g.ok = true;
  g.off = 0;
  g.rel = rel;
}

// The rifle in the frame of the right grip while it is held steadily in the right hand (the Derived wrist, unbent).
inline bool SteadyGun(const A::HandFrame& right, const GripRel& g, int type, int bore, A::Mat34* out) {
  if (!right.valid || !g.ok || !bore || type < 0 || type >= R::AimAxisTable::kTypes) return false;
  R::HandInput h;
  h.valid = true;
  aim::RelTracker rel;
  rel.state = aim::RelTracker::kLatched;
  rel.type = type;
  rel.obj = 1;
  rel.latched = g.rel;
  R::AimAxisTable axes;
  axes.auto_barrel[type] = int8_t(bore);
  aim::AimIn in;
  in.mode = 1;
  in.type = type;
  in.obj = 1;
  in.mtx = true;
  in.rel = &rel;
  in.axes = &axes;
  const aim::AimOut o = aim::AimSource(in, h, R::FreeHandTarget(h, right, true));
  if (!o.derived) return false;
  *out = o.target * g.rel;
  return A::Finite(*out);
}

inline bool Correction(const A::Mat34& grip, const A::Mat34& weapon, const A::Mat34& steady, A::Mat34* out) {
  const A::Mat34 m = A::InverseAffine(grip) * weapon * A::InverseAffine(steady);
  if (!A::Finite(m)) return false;
  *out = A::MakeMat34(A::Orthonormalize(m.Rot()), m.d);
  return true;
}

}  // namespace gta4_vr_scopegun
