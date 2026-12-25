// Camera motion vectors + depth for XR_FB_space_warp, the pure logic (std only + the gta4_metal temporal projection
// helpers). Host test: quest/xr/tests/xr_appsw_tests.cpp (bash quest/xr/tests/run_xr_appsw_tests.sh). Used by
// quest_xr.cpp (xr_appsw.inc, xr_appsw_presenter.inc), included at global scope after xr_m29_logic.h.
//
// Conventions (all checked by the host test):
//   * M4 = 4x4 double, COLUMN-MAJOR (m[c * 4 + r]), column vectors (clip = M * x), as RDR1 SpaceWarpMath.h.
//   * The guest projection P (grcViewport + 0x1C0) is row-major and row-vector (clip = v * P): the same 16 floats read
//     column-major ARE the column-vector matrix Pc. The guest view inverse V^-1 (+0x140) is row-major with rows
//     r (right), u (up), b (= -front, view +z), c (position), game world (Z up, metres).
//   * relClip = Pc * diag(Rv, 1), Rv = rows r, u, b: clip = relClip * (X - c_eye, 1). The left eye is the guest
//     camera (c_0 = c); the right eye is ipd metres along r (c_1 = c + ipd * r), as the stereo layer renders it
//     (stereo_tape.cpp UpdateRightMatrix: clip_R = clip - ipd * P[row 0]). E0 (debug.gta4.vr_eye_center 1 / 2): the
//     camera hook moves the guest camera ipd/2 left of the head point, so c is still the LEFT eye and c + ipd * r the
//     right one (never c -/+ ipd/2: vi is the rendered eye, not the head point). Only the delta pose needs the shift
//     (AppswPose::eye_shift, AppswElocal).
//   * R_e = relClip_{N-1} * T(c_{N,e} - c_{N-1,e}) * inv(relClip_N) (SpaceWarpMath.h reprojection, differences in
//     double: no precision loss at world coordinates of thousands of metres); R_sky = relClip_{N-1} * inv(relClip_N)
//     (rotation only: the transpose of gta4_metal temporal BackgroundReprojection).
//   * The shader's current point: cur = (2u - 1, 1 - 2v, d, 1) (guest NDC, y UP; image v DOWN), d = the stored
//     (reverse-Z) depth; prev = (d <= sky_d ? R_sky: R) * cur; delta = cur - prev / prev.w (0 when w <= 1e-6). MV.x =
//     delta.x * sx, MV.y = (mvy == -1 ? delta.y: -delta.y) * sy (mvy -1 = GL NDC, up +, the default), MV.z =
//     delivered-depth delta (depth mode 0: -delta.z, the delivered depth is 1 - d; mode 2: +delta.z).
//     sx = sw / rect_w, sy = sh / rect_h: MV in the NDC of the layer view's fov = the eye window (mvscale 1).
//   * appSpaceDeltaPose: W_k = Eworld_k * inv(Elocal_k) (LOCAL -> game world; Eworld columns r, u, b, c; Elocal =
//     [R(q_head) | p_head]); D = inv(W_{N-1}) * W_N (delta 1, default), metres, LOCAL axes.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#include "../../glue/rexglue-sdk-main/src/graphics/gta4_metal/temporal/projection.h"
#include "xr_m29_logic.h"
#include "xr_appsw_actors_logic.h"  // The actor blocks of the UBO (quest_actors::GpuActor)

using AppswM4 = std::array<double, 16>;

inline AppswM4 AppswIdentity() {
  AppswM4 m{};
  m[0] = m[5] = m[10] = m[15] = 1.0;
  return m;
}
inline AppswM4 AppswMul(const AppswM4& a, const AppswM4& b) {
  AppswM4 m{};
  for (int c = 0; c < 4; ++c)
    for (int r = 0; r < 4; ++r) {
      double s = 0.0;
      for (int k = 0; k < 4; ++k) s += a[k * 4 + r] * b[c * 4 + k];
      m[c * 4 + r] = s;
    }
  return m;
}
// Gauss-Jordan with partial pivoting; false for a singular / non-finite input or result.
inline bool AppswInvert(const AppswM4& in, AppswM4& out) {
  double a[4][8] = {};
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      if (!std::isfinite(in[c * 4 + r])) return false;
      a[r][c] = in[c * 4 + r];
    }
    a[r][4 + r] = 1.0;
  }
  for (int col = 0; col < 4; ++col) {
    int pivot = col;
    for (int r = col + 1; r < 4; ++r)
      if (std::fabs(a[r][col]) > std::fabs(a[pivot][col])) pivot = r;
    if (!(std::fabs(a[pivot][col]) > 1e-300)) return false;
    if (pivot != col)
      for (int k = 0; k < 8; ++k) std::swap(a[pivot][k], a[col][k]);
    const double d = a[col][col];
    for (int k = 0; k < 8; ++k) a[col][k] /= d;
    for (int r = 0; r < 4; ++r)
      if (r != col) {
        const double f = a[r][col];
        if (f != 0.0)
          for (int k = 0; k < 8; ++k) a[r][k] -= f * a[col][k];
      }
  }
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) out[c * 4 + r] = a[r][4 + c];
  for (double v : out)
    if (!std::isfinite(v)) return false;
  return true;
}
inline AppswM4 AppswTranslation(double x, double y, double z) {
  AppswM4 m = AppswIdentity();
  m[12] = x;
  m[13] = y;
  m[14] = z;
  return m;
}
inline void AppswApply(const AppswM4& m, const double v[4], double out[4]) {
  for (int r = 0; r < 4; ++r) {
    double s = 0.0;
    for (int k = 0; k < 4; ++k) s += m[k * 4 + r] * v[k];
    out[r] = s;
  }
}

// ------------------------------------------------------------------------------------------- records --

// The head pose a frame was rendered with (HeadPose of its FramePresented, OpenXR LOCAL, metres).
struct AppswPose {
  bool valid = false, position_valid = false;
  double q[4] = {0.0, 0.0, 0.0, 1.0};  // x, y, z, w
  double p[3] = {0.0, 0.0, 0.0};
  // E0 follow-up: the game camera's (left eye's) offset from the head point along the head +x axis
  // (HeadPose::eye_shift, metres; -ipd/2 with debug.gta4.vr_eye_center 1 / 2, 0 = the earlier version). vi's
  // position c is that eye, so the delta pose's Elocal is the left eye's LOCAL pose (AppswElocal), not the head
  // point's.
  double eye_shift = 0.0;
  uint32_t ride_id = 0, ride_game_ms = 0, space_epoch = 0, recenter_requests = 0, session_changes = 0;
  double ride_origin[3] = {};
};

// Depth flags of a frame (TagGuestDepth): bit 0 left eye written, bit 1 right eye (stereo twin) written, bit 2 the
// right layer is a copy of the left (no twin: mono). kAppswDepthNoted: the recorder reported (even with no depth).
constexpr uint32_t kAppswDepthLeft = 1u, kAppswDepthRight = 2u, kAppswDepthMono = 4u, kAppswDepthNoted = 0x100u;

// One rendered frame, keyed by its present id (hk sub_82A467D8: g_tv_present_id + 1), travelling IN ORDER with the
// frame: FrameCamera (vi) / FrameProjection (P) -> FramePresented (id, pose, time) -> TagGuestImage (image -> id) ->
// TagGuestDepth (ipd, depth flags) -> BeginGuestCopy (slot).
struct AppswRec {
  uint64_t id = 0;
  bool has_view = false, has_proj = false;
  uint32_t views = 0;  // FrameCamera calls of this frame (the last one is kept, as the pose pairing does)
  float vi[16] = {};
  float P[16] = {};
  AppswPose pose;
  float ipd = 0.0f;  // the right eye's offset along r (stereo layer, captured after its BeginFrame)
  int64_t t_ns = 0;  // CLOCK_MONOTONIC at FramePresented
  uint32_t depth = 0;
  uint32_t depth_w = 0, depth_h = 0;  // the downsample's source (census)
  uint64_t depth_src = 0;
  // F2' (debug.gta4.xr_appsw_depth822 1): the depth read was the X2 copy 822 (depth & quest_census::kDepth822Flag) or
  // d810 with this why code (quest_census::Depth822WhyName; 0 with the prop off)
  uint32_t depth822_why = 0;
  // F1 (debug.gta4.xr_cam_fifo >= 1, xr_camfifo.inc): where vi / P / pose came from
  uint8_t cam_src = 0;           // kAppswCamHead (pending / camq), kAppswCamFifo (the entry), kAppswCamFifoEmpty
  uint8_t cam_pose = 0;          // kAppswCamPosePresented / kAppswCamPoseFifo (paired) / kAppswCamPoseFifoM16 (an
                                 // unpaired entry's camera-time commit)
  uint32_t cam_seq = 0, cam_census_seq = 0;  // the entry's seq (FIFO numbering) and the census seq of the same call
  uint64_t cam_ord = 0;          // the entry's ord (presents before its camera call)
  // APPSW_WIN (debug.gta4.xr_appsw_win >= 1, quest_xr::AppswRecWindow): the recorder's downsample window per eye (x0,
  // y0, x1, y1 in MV texels); win_set false = the whole target was written (today)
  bool win_set = false;
  int32_t win[2][4] = {};
  bool Scene() const { return has_view && has_proj && pose.valid; }
};
constexpr uint8_t kAppswCamHead = 0, kAppswCamFifo = 1, kAppswCamFifoEmpty = 2;
inline const char* AppswCamSrcName(uint8_t src) {
  return src == kAppswCamFifo ? "fifo" : src == kAppswCamFifoEmpty ? "empty" : "head";
}
constexpr uint8_t kAppswCamPosePresented = 0, kAppswCamPoseFifo = 1, kAppswCamPoseFifoM16 = 2;
inline const char* AppswCamPoseName(uint8_t p) {
  return p == kAppswCamPoseFifo ? "fifo" : p == kAppswCamPoseFifoM16 ? "fifo_m16" : "presented";
}

// The present-id history: id % kSize with the id checked (eviction = a newer id took the entry).
struct AppswHist {
  static constexpr uint32_t kSize = 64;
  AppswRec r[kSize];
  AppswRec* Find(uint64_t id) {
    if (!id) return nullptr;
    AppswRec& x = r[id % kSize];
    return x.id == id ? &x : nullptr;
  }
  const AppswRec* Find(uint64_t id) const {
    if (!id) return nullptr;
    const AppswRec& x = r[id % kSize];
    return x.id == id ? &x : nullptr;
  }
  AppswRec& Put(uint64_t id) {
    AppswRec& x = r[id % kSize];
    x = AppswRec{};
    x.id = id;
    return x;
  }
  // The newest record with a scene and an id in [id - max_gap, id - 1] (hist 0: "the previous rendered frame by
  // present id"; a present without a scene in between (a lock's flush present, a menu frame) is skipped over).
  // Its ipd is only known when the recorder tagged it (kAppswDepthNoted): AppswPrevIpdFill.
  const AppswRec* PrevScene(uint64_t id, uint64_t max_gap) const {
    for (uint64_t k = 1; k <= max_gap && k < id; ++k) {
      const AppswRec* x = Find(id - k);
      if (x && x->Scene()) return x;
    }
    return nullptr;
  }
  // hist 1 (RDR1 rule): N-1 is the last SHOWN frame itself (by its id), when it has a scene and is older than N.
  const AppswRec* LastShown(uint64_t id, uint64_t shown_id) const {
    if (!shown_id || shown_id >= id) return nullptr;
    const AppswRec* x = Find(shown_id);
    return x && x->Scene() ? x : nullptr;
  }
};
// a record the recorder never tagged (refresh skipped / replaced, no depth) has ipd 0 - its right eye would get a
// fake ipd translation. Its ipd is taken from N (the stereo ipd changes only with the VR menu); true when filled
// (counted in the tail as prev_ipd_fill).
inline bool AppswPrevIpdFill(const AppswRec& cur, AppswRec* prev) {
  if (prev->depth & kAppswDepthNoted) return false;
  prev->ipd = cur.ipd;
  return true;
}
// The ipd a tagged frame's right layer was rendered with: the stereo ipd with a twin (both eyes), 0 when the right
// layer is a copy of the left eye (mono: its image is the left camera's).
inline float AppswTaggedIpd(uint32_t flags, float stereo_ipd) {
  return (flags & kAppswDepthRight) ? stereo_ipd : 0.0f;
}
constexpr uint64_t kAppswMaxGap = 4;  // hist 0: N-1 at most 4 presents back
// PrevScene skips records without a scene. A lock's flush present has no depth either, but a RENDERED frame without
// a scene (a nocam / noscene frame: its depth tagged) between N-1 found and N means the pair spans two frame
// intervals - its MV would be twice the motion of the one interval the runtime extrapolates over (RDR1 SpaceWarp.h
// writes MV only across exactly one rendered frame). true: such a frame lies in (prev_id, cur_id).
inline bool AppswHistGap(const AppswHist& h, uint64_t cur_id, uint64_t prev_id) {
  for (uint64_t id = prev_id + 1; id < cur_id; ++id) {
    const AppswRec* x = h.Find(id);
    if (x && (x->depth & kAppswDepthLeft)) return true;
  }
  return false;
}

// ------------------------------------------------------------------------------------------- matrices --

inline AppswM4 AppswRelClip(const float P[16], const float vi[16]) {
  AppswM4 pc{};
  for (int i = 0; i < 16; ++i) pc[i] = double(P[i]);
  AppswM4 b = AppswIdentity();
  for (int j = 0; j < 3; ++j) {
    b[j * 4 + 0] = double(vi[j]);      // row 0 = r
    b[j * 4 + 1] = double(vi[4 + j]);  // row 1 = u
    b[j * 4 + 2] = double(vi[8 + j]);  // row 2 = b
  }
  return AppswMul(pc, b);
}
// eye 0 = the guest camera = the left eye (also with E0), eye 1 = + ipd along r (the recorder's tagged ipd).
inline void AppswEyePos(const float vi[16], double ipd, int eye, double out[3]) {
  for (int i = 0; i < 3; ++i) out[i] = double(vi[12 + i]) + (eye == 1 ? ipd * double(vi[i]) : 0.0);
}
// R (positional) and R_sky (rotation only) of one eye; false for a degenerate matrix.
inline bool AppswReprojection(const AppswRec& cur, const AppswRec& prev, int eye, AppswM4* R, AppswM4* Rsky) {
  const AppswM4 rc = AppswRelClip(cur.P, cur.vi), rp = AppswRelClip(prev.P, prev.vi);
  AppswM4 inv{};
  if (!AppswInvert(rc, inv)) return false;
  double cc[3], cp[3];
  AppswEyePos(cur.vi, cur.ipd, eye, cc);
  AppswEyePos(prev.vi, prev.ipd, eye, cp);
  if (R) *R = AppswMul(AppswMul(rp, AppswTranslation(cc[0] - cp[0], cc[1] - cp[1], cc[2] - cp[2])), inv);
  if (Rsky) *Rsky = AppswMul(rp, inv);
  const auto finite = [](const AppswM4* m) {
    if (!m) return true;
    for (double v : *m)
      if (!std::isfinite(v) || std::fabs(v) > 3e38) return false;
    return true;
  };
  return finite(R) && finite(Rsky);
}

// The shader's parameters (UBO params + scale) and its CPU reference.
struct AppswMvParams {
  double mvy = -1.0;     // -1 GL NDC (up +, default) / +1
  int depth_mode = 0;    // 0 forward (1 - d), 2 reversed (d as is)
  double sx = 1.0, sy = 1.0;
  double sky_d = 0.0;    // d <= sky_d: the sky (rotation only)
};
inline std::array<double, 3> AppswMvRef(const AppswM4& R, const AppswM4& Rsky, double u, double v, double d,
                                        const AppswMvParams& p) {
  const double cur[4] = {2.0 * u - 1.0, 1.0 - 2.0 * v, d, 1.0};
  double prev[4];
  AppswApply(d <= p.sky_d ? Rsky : R, cur, prev);
  if (!(prev[3] > 1e-6)) return {0.0, 0.0, 0.0};
  const double dx = cur[0] - prev[0] / prev[3], dy = cur[1] - prev[1] / prev[3], dz = cur[2] - prev[2] / prev[3];
  return {dx * p.sx, (p.mvy < 0.0 ? dy : -dy) * p.sy, p.depth_mode == 2 ? dz : -dz};
}
// The depth the compositor gets: mode 0 forward 1 - d, mode 2 d as is.
inline double AppswDeliveredDepth(double d, int depth_mode) { return depth_mode == 2 ? d : 1.0 - d; }

// nearZ / farZ of XrCompositionLayerSpaceWarpInfoFB from the guest P (metres). false: not a perspective P, or not
// reverse-Z (the shader's sky test and 1 - d assume reverse-Z: the frame goes as "noscene").
struct AppswDepthDesc {
  bool ok = false, reversed = false;
  float near_m = 0.0f, far_m = 0.0f;
  float nearZ = 0.1f, farZ = 1000.0f;  // what the info carries (mode 2: swapped)
};
inline AppswDepthDesc AppswDescribeDepth(const float P[16], int depth_mode) {
  AppswDepthDesc out;
  std::array<float, 16> p{};
  std::memcpy(p.data(), P, sizeof(float) * 16);
  const auto d = rex::graphics::gta4_metal::temporal::DescribeProjection(p);
  if (!d) return out;
  out.reversed = d->reversed;
  out.near_m = d->near_plane;
  out.far_m = d->far_plane;
  out.ok = d->reversed;
  if (depth_mode == 2) {
    out.nearZ = d->far_plane;
    out.farZ = d->near_plane;
  } else {
    out.nearZ = d->near_plane;
    out.farZ = d->far_plane;
  }
  return out;
}

// ------------------------------------------------------------------------------------------- delta pose --

inline AppswM4 AppswEworld(const float vi[16]) {
  AppswM4 m = AppswIdentity();
  for (int c = 0; c < 4; ++c)
    for (int r = 0; r < 3; ++r) m[c * 4 + r] = double(vi[c * 4 + r]);  // columns r, u, b, c (rows of V^-1)
  return m;
}
inline AppswM4 AppswRotation(const double q_in[4]) {
  double q[4] = {q_in[0], q_in[1], q_in[2], q_in[3]};
  double n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
  if (!(n > 0.0)) {
    q[0] = q[1] = q[2] = 0.0;
    q[3] = n = 1.0;
  }
  for (double& v : q) v /= n;
  const double x = q[0], y = q[1], z = q[2], w = q[3];
  AppswM4 m = AppswIdentity();
  m[0] = 1 - 2 * (y * y + z * z);
  m[1] = 2 * (x * y + z * w);
  m[2] = 2 * (x * z - y * w);
  m[4] = 2 * (x * y - z * w);
  m[5] = 1 - 2 * (x * x + z * z);
  m[6] = 2 * (y * z + x * w);
  m[8] = 2 * (x * z + y * w);
  m[9] = 2 * (y * z - x * w);
  m[10] = 1 - 2 * (x * x + y * y);
  return m;
}
// The LOCAL pose of the eye the guest camera (vi) was rendered from: [R(q) | p + eye_shift * R(q) x]. E0 follow-up:
// with the shift the camera is ipd/2 left of the head point; W = Eworld * inv(Elocal) with Elocal at the head point
// would be G * T_local(eye_shift * x_N) - D picked up a fake translation of |eye_shift| * |x_N - x_{N-1}| from head
// rotation alone (~2.8 mm for a 5 deg turn between frames). eye_shift 0 = the P2 matrix exactly.
inline AppswM4 AppswElocal(const AppswPose& pose) {
  AppswM4 e = AppswRotation(pose.q);
  if (pose.position_valid) {
    e[12] = pose.p[0];
    e[13] = pose.p[1];
    e[14] = pose.p[2];
  }
  if (pose.eye_shift != 0.0) {
    for (int r = 0; r < 3; ++r) e[12 + r] += pose.eye_shift * e[0 * 4 + r];  // column 0 = the head +x axis
  }
  return e;
}
inline AppswM4 AppswRigidInverse(const AppswM4& e) {
  AppswM4 inv = AppswIdentity();
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) inv[c * 4 + r] = e[r * 4 + c];
  for (int r = 0; r < 3; ++r) inv[12 + r] = -(inv[0 * 4 + r] * e[12] + inv[1 * 4 + r] * e[13] + inv[2 * 4 + r] * e[14]);
  return inv;
}
// LOCAL -> game world of a frame.
inline AppswM4 AppswWorldFromLocal(const AppswRec& rec) {
  return AppswMul(AppswEworld(rec.vi), AppswRigidInverse(AppswElocal(rec.pose)));
}
inline void AppswQuaternionFrom(const AppswM4& m, double q[4]) {
  const double r00 = m[0], r11 = m[5], r22 = m[10], r10 = m[1], r01 = m[4], r20 = m[2], r02 = m[8], r21 = m[6],
               r12 = m[9];
  const double t = r00 + r11 + r22;
  if (t > 0) {
    const double s = std::sqrt(t + 1) * 2;
    q[3] = 0.25 * s;
    q[0] = (r21 - r12) / s;
    q[1] = (r02 - r20) / s;
    q[2] = (r10 - r01) / s;
  } else if (r00 > r11 && r00 > r22) {
    const double s = std::sqrt(1 + r00 - r11 - r22) * 2;
    q[3] = (r21 - r12) / s;
    q[0] = 0.25 * s;
    q[1] = (r01 + r10) / s;
    q[2] = (r02 + r20) / s;
  } else if (r11 > r22) {
    const double s = std::sqrt(1 + r11 - r00 - r22) * 2;
    q[3] = (r02 - r20) / s;
    q[0] = (r01 + r10) / s;
    q[1] = 0.25 * s;
    q[2] = (r12 + r21) / s;
  } else {
    const double s = std::sqrt(1 + r22 - r00 - r11) * 2;
    q[3] = (r10 - r01) / s;
    q[0] = (r02 + r20) / s;
    q[1] = (r12 + r21) / s;
    q[2] = 0.25 * s;
  }
  const double n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
  if (n > 0)
    for (int i = 0; i < 4; ++i) q[i] /= n;
  if (q[3] < 0)
    for (int i = 0; i < 4; ++i) q[i] = -q[i];
}
struct AppswDelta {
  bool ok = false;
  double q[4] = {0.0, 0.0, 0.0, 1.0};  // orthonormalised (unit, w >= 0)
  double t[3] = {0.0, 0.0, 0.0};       // metres, LOCAL axes
  double rho_deg[3] = {0.0, 0.0, 0.0}; // rotation vector (axis * angle), degrees
  double Metres() const { return std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]); }
  double Degrees() const {
    return std::sqrt(rho_deg[0] * rho_deg[0] + rho_deg[1] * rho_deg[1] + rho_deg[2] * rho_deg[2]);
  }
};
// mode (debug.gta4.xr_appsw_delta): 1 inv(W_prev) * W_cur (default), 0 identity, 2 inv(W_cur) * W_prev (A/B).
inline AppswDelta AppswDeltaPose(const AppswRec& prev, const AppswRec& cur, int mode) {
  AppswDelta out;
  if (mode == 0) {
    out.ok = true;
    return out;
  }
  const AppswM4 wp = AppswWorldFromLocal(prev), wc = AppswWorldFromLocal(cur);
  AppswM4 inv{};
  if (!AppswInvert(mode == 2 ? wc : wp, inv)) return out;
  const AppswM4 d = AppswMul(inv, mode == 2 ? wp : wc);
  for (double v : d)
    if (!std::isfinite(v)) return out;
  AppswQuaternionFrom(d, out.q);
  for (int i = 0; i < 3; ++i) out.t[i] = d[12 + i];
  const double w = std::clamp(out.q[3], -1.0, 1.0);
  const double angle = 2.0 * std::acos(w) * 57.29577951308232;
  const double s = std::sqrt(std::max(0.0, 1.0 - w * w));
  for (int i = 0; i < 3; ++i) out.rho_deg[i] = s > 1e-12 ? out.q[i] / s * angle : 0.0;
  out.ok = true;
  return out;
}

// The seated tracking origin travels with the vehicle. Express the
// compositor's reference-space delta in that translating frame. In world
// coordinates this is inv(Wprev) * T(originPrev-originCur) * Wcur.
// Keep the actual world delta for cut detection, camera/object motion
// vectors and depth. The translation does not affect the sky at infinity.
// A seat change, lost history, discontinuity or independent camera jump
// uses the original world frame.
inline bool AppswRideDelta(const AppswRec& prev, const AppswRec& cur, AppswDelta& delta) {
  const auto& a = prev.pose;
  const auto& b = cur.pose;
  if (!delta.ok || !a.ride_id || a.ride_id != b.ride_id || !a.valid || !b.valid ||
      !a.position_valid || !b.position_valid || a.space_epoch != b.space_epoch ||
      a.session_changes != b.session_changes || a.recenter_requests != b.recenter_requests ||
      !prev.id || cur.id <= prev.id || cur.id - prev.id != 1 ||
      prev.t_ns <= 0 || cur.t_ns <= prev.t_ns || cur.t_ns - prev.t_ns > 60000000) return false;
  double shift[3], d2 = 0;
  for (int j = 0; j < 3; ++j) {
    shift[j] = b.ride_origin[j] - a.ride_origin[j];
    d2 += shift[j] * shift[j];
  }
  if (!(d2 > 0 && d2 <= 9.0)) return false;
  AppswM4 inverse{};
  if (!AppswInvert(AppswWorldFromLocal(prev), inverse)) return false;
  double local[3], s2 = 0;
  for (int i = 0; i < 3; ++i) {
    local[i] = delta.t[i];
    for (int j = 0; j < 3; ++j) local[i] -= inverse[4*j+i] * shift[j];
    s2 += local[i] * local[i];
  }
  if (!(s2 <= 0.25 * 0.25)) return false;
  for (int i = 0; i < 3; ++i) delta.t[i] = local[i];
  return true;
}

// ------------------------------------------------------------------------------------------- cuts --

// Cut thresholds (launch props xr_appsw_cut_m / _deg / _fov / _rel). A cut is a JERK of the per-pair delta
// (|D_N - D_{N-1}|), CameraDiscontinuity (> 10 m or > ~60 deg) or a FOV change; not RDR1's absolute 0.5 m / 5 deg per
// pair (that cuts every pair of a fast drive).
// The game's step need not follow the Present interval (one frame of lag, its own jitter), so the jerk is the smaller
// of the interval-normalised one (|D_N - D_{N-1} dt_N / dt_{N-1}|: exact when the step follows the Present clock) and
// the plain one (|D_N - D_{N-1}|: exact for a constant step, and the lagged case is within one interval change of
// it), and the threshold is relative: max(cut, rel * max(|D_N|, |D_{N-1}|)) - a jump j on top of a per-pair motion v
// cuts when j > rel / (1 - rel) * v (rel 0.6: 1.5 v; 200 km/h at 33 ms: 2.8 m;
// standing: cut_m). Interval ratios up to 1 + rel / (1 - rel) = 2.5 between pairs never cut on their own.
struct AppswCutConfig {
  double m = 0.5;       // jerk of the per-pair translation, metres (floor)
  double deg = 12.0;    // jerk of the per-pair rotation, degrees (floor)
  double fov = 0.02;    // |P5_N / P5_{N-1} - 1|
  double rel = 0.6;     // relative part of both thresholds (0 = absolute floors only)
};
enum AppswCutWhy : uint32_t {
  kAppswCutJerkT = 1u,
  kAppswCutJerkR = 2u,
  kAppswCutDisc = 4u,
  kAppswCutFov = 8u,
};
struct AppswCutInfo {
  uint32_t why = 0;           // AppswCutWhy bits (0 = no cut)
  bool continuous_ride = false;
  bool have_n2 = false;       // the jerk tests ran (N-2 known)
  double jerk_t = 0.0, jerk_r = 0.0, fov_rel = 0.0;
  double thr_t = 0.0, thr_r = 0.0;  // the thresholds used (relative part included)
  AppswDelta d;               // D_N (mode 1) for the "appsw p2 delta" line
};
// n2 = N-2 (nullptr: only the discontinuity / FOV tests), n1 = N-1, n = N.
inline AppswCutInfo AppswCut(const AppswRec* n2, const AppswRec& n1, const AppswRec& n, const AppswCutConfig& c) {
  AppswCutInfo out;
  out.d = AppswDeltaPose(n1, n, 1);
  std::array<float, 16> a{}, b{};
  std::memcpy(a.data(), n1.vi, sizeof(n1.vi));
  std::memcpy(b.data(), n.vi, sizeof(n.vi));
  if (rex::graphics::gta4_metal::temporal::CameraDiscontinuity(a, b)) out.why |= kAppswCutDisc;
  const double p5a = double(n1.P[5]), p5b = double(n.P[5]);
  out.fov_rel = std::fabs(p5a) > 1e-9 ? std::fabs(p5b / p5a - 1.0) : 1.0;
  if (out.fov_rel > c.fov) out.why |= kAppswCutFov;
  if (!out.d.ok) out.why |= kAppswCutJerkT;
  if (n2 && n2->Scene()) {
    const AppswDelta d1 = AppswDeltaPose(*n2, n1, 1);
    const double dt = double(n.t_ns - n1.t_ns), dt1 = double(n1.t_ns - n2->t_ns);
    const double ratio = (dt > 0.0 && dt1 > 0.0) ? std::clamp(dt / dt1, 0.5, 2.0) : 1.0;
    if (d1.ok && out.d.ok) {
      out.have_n2 = true;
      double et_ratio = 0.0, er_ratio = 0.0, et_plain = 0.0, er_plain = 0.0;
      for (int i = 0; i < 3; ++i) {
        const double a1 = out.d.t[i] - d1.t[i] * ratio, a2 = out.d.rho_deg[i] - d1.rho_deg[i] * ratio;
        const double b1 = out.d.t[i] - d1.t[i], b2 = out.d.rho_deg[i] - d1.rho_deg[i];
        et_ratio += a1 * a1;
        er_ratio += a2 * a2;
        et_plain += b1 * b1;
        er_plain += b2 * b2;
      }
      out.jerk_t = std::sqrt(std::min(et_ratio, et_plain));
      out.jerk_r = std::sqrt(std::min(er_ratio, er_plain));
      out.thr_t = std::max(c.m, c.rel * std::max(out.d.Metres(), d1.Metres()));
      out.thr_r = std::max(c.deg, c.rel * std::max(out.d.Degrees(), d1.Degrees()));
      if (out.jerk_t > out.thr_t) out.why |= kAppswCutJerkT;
      if (out.jerk_r > out.thr_r) out.why |= kAppswCutJerkR;
    }
  }
  return out;
}
// The vehicle integrates on game time. A 13 ms step followed by a
// 34 ms step can cross the jerk threshold at constant speed even if
// the two Present intervals are both near 28 ms. Require independent
// evidence from the seat origin, time and camera on both steps.
inline bool AppswSteadyRide(const AppswRec& a, const AppswRec& b, const AppswRec& c) {
  const auto ma=a.pose.ride_game_ms, mb=b.pose.ride_game_ms, mc=c.pose.ride_game_ms;
  if (!ma || mb<=ma || mc<=mb || mb-ma<12 || mb-ma>67 || mc-mb<12 || mc-mb>67)
    return false;
  double aa=0, bb=0, ab=0;
  for (int i=0; i<3; ++i) {
    const double u=(b.pose.ride_origin[i]-a.pose.ride_origin[i])*1000.0/(mb-ma);
    const double v=(c.pose.ride_origin[i]-b.pose.ride_origin[i])*1000.0/(mc-mb);
    aa+=u*u;
    bb+=v*v;
    ab+=u*v;
  }
  // 9..40 m/s, within two degrees and 20% in velocity. Also reject
  // large steps, lost history, recenter and independent camera motion.
  if (!(aa>=81 && aa<=1600 && bb>=81 && bb<=1600 && ab>0 &&
        ab*ab>=0.99879*aa*bb && aa+bb-2*ab<=0.04*std::max(aa,bb))) return false;
  auto p=AppswDeltaPose(a,b,1), q=AppswDeltaPose(b,c,1);
  return p.Metres()<=2 && q.Metres()<=2 && p.Degrees()<=2 && q.Degrees()<=2 &&
         AppswRideDelta(a,b,p) && AppswRideDelta(b,c,q) &&
         p.Metres()<=0.04 && q.Metres()<=0.04;
}

// The XR thread's cut state over consecutive new pairs: a jerk test against a pair that was itself a cut would flag
// the pair after every step again (the delta "returns" to its old value), so after a cut the next pair runs only the
// discontinuity / FOV tests (as without N-2).
struct AppswCutTracker {
  uint64_t last_cut_id = 0;
  AppswCutInfo Step(const AppswRec* n2, const AppswRec& n1, const AppswRec& n, const AppswCutConfig& c,
                    bool check_ride = false) {
    if (n1.id && n1.id == last_cut_id) n2 = nullptr;
    AppswCutInfo info = AppswCut(n2, n1, n, c);
    if (check_ride && n2 && info.have_n2 && info.why == kAppswCutJerkT &&
        AppswSteadyRide(*n2,n1,n)) {
      info.continuous_ride = true;
      info.why = 0;
    }
    if (info.why) last_cut_id = n.id;
    return info;
  }
};
// RDR1 SpaceWarpMath.h cameraCut (absolute per pair): only the negative control of the host test uses it.
inline bool AppswRdr1Cut(const AppswDelta& d, double metres = 0.5, double degrees = 5.0) {
  return d.Metres() > metres || d.Degrees() > degrees;
}

// ------------------------------------------------------------------------------------------- decision --

enum AppswReason : int {
  kAppswOk = 0,       // a written pair with its motion vectors and delta
  kAppswRepeat = 1,   // no new pair this XR frame
  kAppswWait = 2,     // a new pair, the MV / depth set not waited yet (prefetch)
  kAppswMenu = 3,     // the VR menu is open
  kAppswAll = 4,      // skip 2 (control): the bit on every frame
  kAppswCutR = 5,     // camera cut (zero MV, real depth)
  kAppswNohist = 6,   // no N-1 (zero MV, real depth)
  kAppswNodepth = 7,  // the slot has no depth of this frame (nothing written)
  kAppswNoscene = 8,  // no pose / a P that is not reverse-Z, or no camera record and no depth (bit)
  kAppswNocam = 9,    // the camera record is missing (view or P), the depth is there (zero MV, real depth)
  kAppswGap = 10,     // hist 0's N-1 skipped a rendered frame (nocam / noscene): zero MV, real depth
  kAppswReasonCount = 11,
};
inline const char* AppswReasonName(int r) {
  static const char* const kNames[kAppswReasonCount] = {"ok",  "repeat", "wait",    "menu",    "all",  "cut",
                                                         "nohist", "nodepth", "noscene", "nocam", "gap"};
  return r >= 0 && r < kAppswReasonCount ? kNames[r] : "?";
}
// debug.gta4.xr_appsw_skip in P2 (mode 2). 0 (unset, default) no bit on repeats, `wait`, `nocam` or `gap`; 1 = 0 + the
// bit on repeats; 2 the bit on every frame (control); 3 = the build's BIT AND MV RULE (the bit on every new pair that
// is not ok, `wait` / `nocam` included, no bit on repeats; no `gap`: hist 0 takes N-2 with real MV as that build did).
// NOT the whole older behaviour: the poll before the decision (AppswPollWanted) and the attach rule (AppswAttach: only
// `noscene` is bad, a `nocam` pair is not) are the new ones in every skip mode, so an A/B skip 3 vs 0 isolates the bit
// (and the gap MV), with `wait` already small in both arms.
// Every mode: menu / cut / nohist / nodepth / noscene carry the bit.
// VrApi ASW = 57.4 - 1.39 * bits/s (R^2 0.91); the bits were `wait` (6-7/s, a prefetch artefact) and `noscene` (1-6/s,
// a camera record missing although depth and image are real).
constexpr int kAppswSkipStrict = 3;
inline bool AppswReasonBit(int reason, int skip_mode) {
  switch (reason) {
    case kAppswOk:
      return false;
    case kAppswRepeat:
      return skip_mode == 1;
    case kAppswWait:
    case kAppswNocam:
      return skip_mode == kAppswSkipStrict;
    case kAppswGap:  // (never decided under skip 3)
      return false;
    default:
      return true;
  }
}
struct AppswDecideIn {
  int skip_mode = 0;      // AppswReasonBit (0 default, 1 repeats, 2 all, 3 strict)
  bool new_pair = false;  // this XR frame shows a new ring slot
  bool menu = false;
  bool scene = false;     // view + projection + pose + reverse-Z P of N
  bool cam_missing = false;  // N's record has no view or no P (FrameCamera / FrameProjection not paired with it)
  bool hist = false;      // N-1 found (by the hist rule)
  bool hist_gap = false;  // hist 0: a rendered frame lies between N-1 found and N (AppswHistGap)
  bool depth = false;     // the slot's depth of N is complete (both eyes / mono) and was copied
  bool set_ready = false; // the MV / depth swapchain images are acquired and waited
  bool cut = false;
  // debug.gta4.xr_appsw_mvwait_skip 1 (opt-in; unset = false = today exactly): a new colour pair whose MV / depth set
  // is not ready (nothing written: the runtime would pair this colour with the LAST released MV / depth set) carries
  // FRAME_SKIP. Look / quality class: needs a worn look before any default.
  bool mvwait_skip = false;
};
struct AppswDecision {
  bool write = false;    // record the MV / depth pass and release the set
  bool zero_mv = false;  // R = R_sky = identity (MV 0, depth real)
  bool skip_bit = false;
  bool delta = false;    // appSpaceDeltaPose = D (else identity)
  int reason = kAppswOk;
};
// Order (design 4): skip 2 -> all; menu; repeat; noscene / nocam; nohist; nodepth; wait; gap (not under skip 3); cut.
// noscene / nocam / nohist / gap / cut still write the real depth with zero MV; nodepth / wait / menu / repeat write
// nothing: the runtime keeps the last released MV / depth set with this frame's colour and an identity
// appSpaceDeltaPose - NOT P0 a4's zero MV / far depth. The bit: AppswReasonBit (none on wait / nocam / gap unless
// skip 3).
inline AppswDecision AppswP2Decide(const AppswDecideIn& in) {
  AppswDecision d;
  if (in.menu) {
    d.reason = kAppswMenu;
    d.skip_bit = true;
  } else if (!in.new_pair) {
    d.reason = kAppswRepeat;
    d.skip_bit = AppswReasonBit(kAppswRepeat, in.skip_mode);
  } else {
    if (!in.scene) {
      d.reason = (in.cam_missing && in.depth) ? kAppswNocam : kAppswNoscene;
    } else if (!in.hist) {
      d.reason = kAppswNohist;
    } else if (!in.depth) {
      d.reason = kAppswNodepth;
    } else if (!in.set_ready) {
      d.reason = kAppswWait;
    } else if (in.hist_gap && in.skip_mode != kAppswSkipStrict) {
      d.reason = kAppswGap;
    } else if (in.cut) {
      d.reason = kAppswCutR;
    }
    d.write = in.depth && in.set_ready;
    d.zero_mv = d.write && d.reason != kAppswOk;
    d.delta = d.reason == kAppswOk;
    d.skip_bit = AppswReasonBit(d.reason, in.skip_mode);
    if (in.mvwait_skip && !in.set_ready) d.skip_bit = true;  // (opt-in) no MV / depth of this colour
  }
  if (in.skip_mode == 2) {
    d.skip_bit = true;
    d.reason = kAppswAll;
  }
  return d;
}

// SpaceWarpInfo attachment (6.1). Per projection frame the caller passes whether a set was written, the reason of THIS
// frame's new pair (-1 on a repeat: the last new pair's reason is kept through repeats, so a no-scene state is not
// reset by every repeat frame) and whether the menu is up. "bad" = the menu, or the last new pair was noscene. Detached
// when nothing was written for more than 1 s, or a bad state lasts more than 1 s (whether or not its zero-MV sets are
// written); re-attached only by a written pair that is not bad.
struct AppswAttach {
  static constexpr int64_t kHoldNs = 1000000000;
  bool attached = false, last_pair_bad = false;
  int64_t last_write_ns = 0, bad_since_ns = 0;
  uint32_t detaches = 0;
  // stale_detach (vr-sw-live withdraw, xr_sw_live_logic.h): false = no detach after kHoldNs without a write (RDR1
  // keeps the info of a re-submitted pair; the arm keeps true).
  bool Update(int64_t now, bool wrote, int pair_reason, bool menu, bool stale_detach = true) {
    if (pair_reason >= 0 && pair_reason != kAppswMenu) last_pair_bad = pair_reason == kAppswNoscene;
    const bool bad = menu || last_pair_bad;
    if (bad) {
      if (!bad_since_ns) bad_since_ns = now;
    } else {
      bad_since_ns = 0;
    }
    if (wrote) {
      last_write_ns = now;
      if (!bad) attached = true;
    }
    if (attached && ((stale_detach && now - last_write_ns > kHoldNs) || (bad_since_ns && now - bad_since_ns > kHoldNs))) {
      attached = false;
      ++detaches;
    }
    return attached;
  }
};

// The AppSW CADENCE GUARD, a verbatim port of RDR1 runtime/SpaceWarpMath.h CadenceGuard (the RDR1 VR kit; window 72,
// maxRepeats 7, back-off 5 s doubling to 40 s, back to 5 s after 30 s calm). More than maxRepeats re-submitted pairs
// among the last `window` counted XR frames suspend the space-warp info for the back-off; while suspended nothing is
// chained and the runtime returns to 72 Hz. Only XR frames inside the runtime's half-rate loop are counted (the 72 <->
// 36 Hz transitions after a resume would trip it).
// (vr-sw-live): exactly RDR1's use of it - OFF by default (RDR1 SpaceWarp.h guardEnabled_{0},
// debug.rdrvr.spacewarp.guard default 0; noteCadence returns at once) and, when on, it counts RE-SUBMITS ONLY
// (XrHarness.cpp: resubmit = w.frame == lastSubmittedFrame). The deviation that also counted a new pair shown a
// quarter period late as stale is gone: at 33-34 new pairs/s it tripped again and again, the runtime fell back to 72
// Hz ATW (VrApi 72/72) and SPACEWARP ON looked like OFF. debug.gta4.xr_appsw_guard: AppswGuardOn (empty / 0 / garbage
// = off, a non-zero integer = on; read at 1 Hz).
struct AppswCadenceGuard {
  static constexpr unsigned window = 72, maxRepeats = 7;
  static constexpr uint64_t baseNs = 5'000'000'000ull, maxNs = 40'000'000'000ull, calmNs = 30'000'000'000ull;
  std::array<uint8_t, window> bits{};
  unsigned next{}, repeats{}, samples{};
  uint64_t until{}, backoff{baseNs}, trips{}, counted{}, lastSuspendNs{};
  bool suspended(uint64_t now) const noexcept { return now < until; }
  void reset() noexcept { *this = AppswCadenceGuard{}; }
  void clearWindow() noexcept {
    bits = {};
    next = repeats = samples = 0;
  }
  // One XR frame with space-warp info chained (resubmit: stale). True = suspension started.
  bool note(bool resubmit, bool halfRate, uint64_t now) noexcept {
    if (!halfRate || suspended(now)) return false;
    ++counted;
    repeats -= bits[next];
    bits[next] = uint8_t(resubmit);
    repeats += bits[next];
    next = (next + 1) % window;
    if (samples < window) ++samples;
    if (repeats <= maxRepeats) return false;
    if (trips && now - until > calmNs) backoff = baseNs;  // calm since the last resume: start over
    lastSuspendNs = backoff;
    until = now + backoff;
    backoff = std::min(backoff * 2, maxNs);
    ++trips;
    clearWindow();
    return true;
  }
};
// A shown XR frame counts for the guard when it re-submits the last pair (RDR1: resubmit; a new pair is never stale).
inline bool AppswStale(bool new_image) { return !new_image; }
// debug.gta4.xr_appsw_guard as RDR1 reads debug.rdrvr.spacewarp.guard (SpaceWarp.h intProperty(.., 0) != 0): a whole
// decimal integer (strtol, the whole text) other than 0 = on; empty, "0" or anything else = off (the default).
inline bool AppswGuardOn(const char* text) {
  if (!text || !text[0]) return false;
  char* end = nullptr;
  const long x = std::strtol(text, &end, 10);
  return end && end != text && !*end && x != 0;
}
// One chained XR frame through the guard (RDR1 XrHarness.cpp: chain = !overBudget(now); ... if (chain) noteCadence;
// noteCadence returns at once while the guard is off). Returns whether the info stays chained this frame; *tripped =
// a suspension started on this frame; *withheld = the guard took the info away this frame.
inline bool AppswGuardStep(AppswCadenceGuard& g, bool guard_on, bool attached, bool resubmit, bool half_rate,
                           uint64_t now, bool* tripped = nullptr, bool* withheld = nullptr) {
  if (tripped) *tripped = false;
  if (withheld) *withheld = false;
  if (!attached || !guard_on) return attached;
  if (g.suspended(now)) {
    if (withheld) *withheld = true;
    return false;
  }
  const bool t = g.note(resubmit, half_rate, now);
  if (tripped) *tripped = t;
  return true;  // RDR1: the frame that trips is still chained (chain was decided before noteCadence)
}
// The XR frame is inside the runtime's half-rate loop: its period is more than 1.5 x the shortest period seen.
inline bool AppswHalfRate(int64_t period_ns, int64_t min_period_ns) {
  return min_period_ns > 0 && period_ns > min_period_ns + min_period_ns / 2;
}

// C6: the timeout of the colour swapchain's xrWaitSwapchainImage in CopyToSwapchain, which runs BETWEEN xrBeginFrame
// and xrEndFrame. With the space-warp info chained the runtime queues frames 46-50 ms ahead (half rate) and holds the
// image of a queued frame until a newer one is displayed, so all 3 images of the one colour swapchain can be busy (RDR1
// StereoMailbox.h: "all 3 images of one chain can be busy and xrWaitSwapchainImage would block the XR thread" - RDR1
// alternates two chains and waits after xrEndFrame on a wake budget). Here the 100 ms wait then ran inside the frame:
// XR frame = ~97 ms wait + 28 ms xrEndFrame, the runtime's display lead grew to 115 ms, the images stayed held about as
// long as the timeout -> a stable loop at 8 XR frames/s, 0.6 new images/s, shown poses 1-2.4 s old, surviving the
// cadence guard's suspensions. With AppSW live the wait is bounded like the MV / depth prefetch (kM29WaitNs 2 ms,
// "nothing between xrBeginFrame and xrEndFrame blocks"): a timeout keeps the image acquired, the XR frame goes out on
// time with the last image (a repeat) and the wait is retried next frame.
// AppSW off: today's 100 ms (r0 never timed out). debug.gta4.xr_imgwait_us (read at launch): empty = this rule;
// an integer 100..100000 = that timeout in us in both modes (100000 = the old behaviour, the negative control);
// anything else is refused (the rule).
constexpr int64_t kAppswColorWaitNs = 12'000'000;   // AppSW live
constexpr int64_t kColorWaitTodayNs = 100'000'000;  // AppSW off (today's)
// prop_ns: 0 = the rule, > 0 = the prop's value (AppswParseImgWaitUs).
// The freeze state (the runtime holds every colour image, xrEndFrame ~28 ms): after kAppswColorStuckFrames failed waits
// in a row (1 s; D-1 / D-2 on the route: at most 2) the wait falls back to the old 2 ms, so the XR loop keeps one
// half-rate period there as before; the next successful wait resets the run (12 ms again).
constexpr int64_t kAppswColorWaitStuckNs = 2'000'000;
constexpr uint32_t kAppswColorStuckFramesDecl = 36;  // = kAppswColorStuckFrames (declared below)
inline int64_t AppswColorWaitNs(bool appsw_live, int64_t prop_ns, uint32_t fails_in_row = 0) {
  if (prop_ns > 0) return prop_ns;
  if (!appsw_live) return kColorWaitTodayNs;
  return fails_in_row >= kAppswColorStuckFramesDecl ? kAppswColorWaitStuckNs : kAppswColorWaitNs;
}
// (vr-sw-live; device runs, row ON, guard on): the picture froze about 4 min after launch, both times within 1 s of
// guard trip 8 (info withdrawn just as the runtime entered its half-rate loop). From then on every colour image wait
// timed out ("wait fail 167" per 5 s, copy rollbacks imgwait 167 = the pacer's ready_refused 167), xrEndFrame blocked
// 27.5 ms (2 refresh periods) per XR frame, and the runtime gave the colour images back only in bursts of exactly 3
// (the chain's length) every ~28.6-30 s (posecheck max age 28.5 s, then 2.4 s) - it holds every image of the ONE
// colour chain (RDR1 runtime/StereoMailbox.h:47-49: "all 3 images of one chain can be busy"; RDR1 alternates two
// chains). A longer wait does not get an image back (r1/r2, 100 ms: the same state at 8 XR frames/s), so the rule
// stays AppswColorWaitNs; a long run of failures is only logged: once at kAppswColorStuckFrames, then every
// kAppswColorStuckRepeat failures ("xr imgwait: N colour image waits failed in a row").
constexpr uint32_t kAppswColorStuckFrames = 36, kAppswColorStuckRepeat = 360;  // 1 s / 10 s at 36 Hz
static_assert(kAppswColorStuckFrames == kAppswColorStuckFramesDecl, "AppswColorWaitNs stuck threshold");
inline bool AppswColorStuckLog(uint32_t fails_in_row) {
  return fails_in_row == kAppswColorStuckFrames ||
         (fails_in_row > kAppswColorStuckFrames && (fails_in_row - kAppswColorStuckFrames) % kAppswColorStuckRepeat == 0);
}
// The prop text -> ns (0: empty or refused; *refused set for a non-empty text that is not an integer 100..100000).
inline int64_t AppswParseImgWaitUs(const char* text, bool* refused) {
  *refused = false;
  if (!text || !text[0]) return 0;
  int64_t v = 0;
  int digits = 0;
  for (const char* p = text; *p; ++p) {
    if (*p < '0' || *p > '9' || ++digits > 7) {
      *refused = true;
      return 0;
    }
    v = v * 10 + (*p - '0');
  }
  if (v < 100 || v > 100000) {
    *refused = true;
    return 0;
  }
  return v * 1000;
}

// GPU trips (GPU hang safety): P2 stops for the session (XR falls back to the P0 mode-1 probe with skip 1, the info
// stays chained). One sample over 2 ms can be the compositor's preemption or the game's GPU-bound queue, so a source
// trips on kConsecutive samples in a row over kGpuLimitMs, or one sample over kGpuHardMs (still far below the 2.6
// s/frame pass that rebooted the Quest 3); the samples are logged.
// Fence: a P2 submit still pending kFenceLimitNs after it was made (the XR thread's bounded wait before its next
// copy, AppswP2FenceGate).
struct AppswGpuGuard {
  static constexpr double kGpuLimitMs = 2.0, kGpuHardMs = 20.0;
  static constexpr int kConsecutive = 3;
  int over = 0;
  double last[kConsecutive] = {};
  // true: trip now (`why` filled).
  bool Sample(const char* who, double ms, char* why, size_t why_size) {
    if (!(ms > kGpuLimitMs) && std::isfinite(ms)) {
      over = 0;
      return false;
    }
    if (over < kConsecutive) last[over] = ms;
    ++over;
    if (!(ms <= kGpuHardMs)) {
      std::snprintf(why, why_size, "%s gpu %.3f ms > %.0f (one sample)", who, ms, kGpuHardMs);
      return true;
    }
    if (over >= kConsecutive) {
      std::snprintf(why, why_size, "%s gpu %.3f / %.3f / %.3f ms > %.1f (%d in a row)", who, last[0], last[1], last[2],
                    kGpuLimitMs, kConsecutive);
      return true;
    }
    return false;
  }
};
struct AppswTrip {
  static constexpr double kGpuLimitMs = AppswGpuGuard::kGpuLimitMs;
  static constexpr int64_t kFenceLimitNs = 250000000;
  bool tripped = false;
  char why[128] = {};
  AppswGpuGuard xr;  // the XR MV pass
  bool Gpu(const char* who, double ms) {
    if (tripped) return false;
    char text[sizeof(why)] = {};
    if (!xr.Sample(who, ms, text, sizeof(text))) return false;
    tripped = true;
    std::memcpy(why, text, sizeof(why));
    return true;
  }
  bool Fence(int64_t pending_ns) {
    if (tripped || pending_ns <= kFenceLimitNs) return false;
    tripped = true;
    std::snprintf(why, sizeof(why), "xr fence pending %.1f ms > %.0f", double(pending_ns) * 1e-6,
                  double(kFenceLimitNs) * 1e-6);
    return true;
  }
  void Set(const char* text) {
    tripped = true;
    std::snprintf(why, sizeof(why), "%s", text);
  }
};
// The skip mode after P2 left (refusal or trip): the P0 probe's default (1) unless xr_appsw_skip was given (mode 2's
// default 0 would make the fallback not the P0 reference probe).
// skip 3 (strict) exists only in P2: the P0 probe takes 1 for it.
inline int AppswFallbackSkip(bool skip_set, int skip_prop) {
  return skip_set ? (skip_prop == kAppswSkipStrict ? 1 : skip_prop) : 1;
}
// The 1 Hz re-read of debug.gta4.xr_appsw_skip (xr_m29_presenter.inc): 0 / 2 as given, 3 only while P2 is live, else 1
// (byte-identical to P0's rule when P2 is not live).
inline int AppswSkipReread(long v, bool p2_live) {
  return (v == 0 || v == 2) ? int(v) : (v == kAppswSkipStrict && p2_live) ? kAppswSkipStrict : 1;
}

// ------------------------------------------------------------------------------------------- MV / depth poll --

// the prefetch after xrEndFrame (2 ms budget) leaves ~20 % of the MV / depth waits timed out (3 images per swapchain,
// the compositor still holds frame k-2); the pair was then decided on that stale chain state (`wait`). Right before the
// decision (the same point of the frame where the colour image is waited without a failure) the XR thread polls again
// with at most kAppswPollNs for both images together. Wanted: a new pair with a record, no menu, set not ready.
constexpr int64_t kAppswPollNs = 1000000;
inline bool AppswPollWanted(bool slot_valid, bool menu, bool set_ready) { return slot_valid && !menu && !set_ready; }

// ------------------------------------------------------------------------------------------- camera queue --

// HYPOTHESIS (not proven): `noscene` ~= `pose fallbacks` (r 0.98) and the FrameCamera calls seemed to equal the
// presents (that premise assumed presents == presenter copies; the real `presents` were in the tail logcat cut) - so
// some presents would get two FrameCamera calls and the next none; with one `pending` record the last call wins (frame
// N takes the camera of N+1, N+1 has none). The census (AppswViewCensus; presents against views1 + 2 views2+) and the
// oracle under the head sweep next to a `two_then_zero` event decide it. debug.gta4.xr_appsw_camq 1 (P2 only, A/B,
// default off): a FIFO of cameras; FrameProjection completes the newest entry, FramePresented takes the oldest. A
// backlog of >= 2 after kDriftPresents presents in a row (two calls per frame for good, e.g. a second view) collapses
// to the newest entry (counted); a steady backlog of 1 stays - by call ORDER the queue cannot tell "camera N+1 before
// Present N" from "one extra camera without a present" (Cx C1 P1 C2 P2 ...: every frame then takes the camera before
// its own until a present without a camera empties the queue). A frame key (the guest frame counter in the camera hook)
// would; until then camq stays an A/B arm only.
struct AppswCam {
  bool has_view = false, has_proj = false;
  float vi[16] = {};
  float P[16] = {};
};
struct AppswCamQueue {
  static constexpr int kCap = 4, kDriftPresents = 3;
  AppswCam q[kCap];
  int n = 0, backlog_run = 0;
  uint32_t overflow = 0, collapses = 0, empty = 0;  // counters (the tail reads and clears them)
  void Drop(int k) {
    for (int i = 0; i + k < n; ++i) q[i] = q[i + k];
    n -= k;
  }
  void View(const float vi[16]) {
    if (n == kCap) {
      Drop(1);
      ++overflow;
    }
    q[n] = AppswCam{};
    std::memcpy(q[n].vi, vi, sizeof(q[n].vi));
    q[n].has_view = true;
    ++n;
  }
  void Proj(const float P[16]) {
    if (n == 0) {  // a P without its view (the view's load failed): an entry of its own, as `pending` had
      q[0] = AppswCam{};
      n = 1;
    }
    std::memcpy(q[n - 1].P, P, sizeof(q[n - 1].P));
    q[n - 1].has_proj = true;
  }
  AppswCam Present() {
    if (n == 0) {
      ++empty;
      backlog_run = 0;
      return AppswCam{};
    }
    const AppswCam out = q[0];
    Drop(1);
    if (n >= 2) {
      if (++backlog_run >= kDriftPresents) {
        Drop(n - 1);
        ++collapses;
        backlog_run = 0;
      }
    } else {
      backlog_run = 0;
    }
    return out;
  }
};
// The FrameCamera census per present (both modes): calls since the previous present, and "2 then 0" pairs.
struct AppswViewCensus {
  uint32_t views0 = 0, views1 = 0, views2 = 0, two_then_zero = 0;
  uint32_t last = 1;
  void Present(uint32_t views) {
    ++(views == 0 ? views0 : views == 1 ? views1 : views2);
    if (last >= 2 && views == 0) ++two_then_zero;
    last = views;
  }
};

// ------------------------------------------------------------------------------------------- capture series --

// A P2 capture is a self-contained pair (the synchronous capture stalls the XR thread, consecutive captures were
// 3-5 ids apart and almost never an own-MV pair): while the request lasts every new pair's colour is kept
// ("armed"); a capture is written only for an ok, written pair whose N-1 is the armed colour, with that colour as
// xr_capture_prev_N.ppm. Other pairs only re-arm; kMaxSkips such pairs end the series (request removed, logged).
inline bool AppswCaptureComplete(const AppswDecision& d, bool have_prev, uint64_t prev_id, uint64_t armed_id) {
  return d.write && d.reason == kAppswOk && have_prev && armed_id != 0 && prev_id == armed_id;
}
constexpr uint32_t kAppswCaptureMaxSkips = 150;  // ~5.5 s of new pairs at 27/s

// ------------------------------------------------------------------------------------------- window --

// The eye window in swapchain pixels with Frame's rounding (quest_xr.cpp Frame: floor / ceil, clamped to the
// swapchain); false: no window (the whole swapchain).
inline bool AppswWindowRect(const float window[4], uint32_t sw, uint32_t sh, M29Rect* out) {
  const float fw = float(sw), fh = float(sh);
  const int32_t x0 = int32_t(std::floor(window[0] * fw)), y0 = int32_t(std::floor(window[1] * fh));
  const int32_t x1 = std::min(int32_t(std::ceil(window[2] * fw)), int32_t(sw));
  const int32_t y1 = std::min(int32_t(std::ceil(window[3] * fh)), int32_t(sh));
  if (!(x1 > x0 && y1 > y0)) return false;
  *out = {x0, y0, x1 - x0, y1 - y0};
  return true;
}
// MV scale of an eye (design 0.8): sw / rect_w, sh / rect_h (mvscale 1), 1 (mvscale 0 or no window).
inline void AppswWindowScale(const M29Rect& rect, uint32_t sw, uint32_t sh, int mvscale, double* sx, double* sy) {
  *sx = *sy = 1.0;
  if (mvscale == 0 || rect.w <= 0 || rect.h <= 0 || !sw || !sh) return;
  *sx = double(sw) / double(rect.w);
  *sy = double(sh) / double(rect.h);
}

// ------------------------------------------------------------------------------------------- props --

struct AppswP2Config {
  int mvy = -1, depth = 0, delta = 1, hist = 0, mvscale = 1, dumpxr = 0;
  int mvwait_skip = 0;  // debug.gta4.xr_appsw_mvwait_skip (AppswParseMvwaitSkip; 0 = today)
  int camq = 0;  // debug.gta4.xr_appsw_camq: 0 one pending camera (last call wins), 1 AppswCamQueue (A/B)
  AppswCutConfig cut;
  uint32_t refused = 0;  // bit per prop whose value was refused (order of AppswP2Parse's arguments)
};
constexpr int kAppswPropCount = 11;
// nullptr / "" = unset (the default). Values outside the list are refused (logged by the caller) to the default;
// depth 1 (farZ = inf in RDR1) is refused to 0. cut_rel: [0, 0.95]. camq: 0 / 1.
inline AppswP2Config AppswP2Parse(const char* mvy, const char* depth, const char* cut_m, const char* cut_deg,
                                  const char* cut_fov, const char* delta, const char* hist, const char* mvscale,
                                  const char* dumpxr, const char* cut_rel = nullptr, const char* camq = nullptr) {
  AppswP2Config c;
  const auto integer = [&](const char* text, int bit, int fallback, std::initializer_list<int> allowed) {
    if (!text || !text[0]) return fallback;
    char* end = nullptr;
    const long v = std::strtol(text, &end, 10);
    if (end != text)
      for (int a : allowed)
        if (v == a) return a;
    c.refused |= 1u << bit;
    return fallback;
  };
  const auto real = [&](const char* text, int bit, double fallback, double lo, double hi) {
    if (!text || !text[0]) return fallback;
    char* end = nullptr;
    const double v = std::strtod(text, &end);
    if (end != text && std::isfinite(v) && v > lo && v <= hi) return v;
    c.refused |= 1u << bit;
    return fallback;
  };
  c.mvy = integer(mvy, 0, -1, {-1, 1});
  c.depth = integer(depth, 1, 0, {0, 2});
  c.cut.m = real(cut_m, 2, 0.5, 0.0, 1000.0);
  c.cut.deg = real(cut_deg, 3, 12.0, 0.0, 180.0);
  c.cut.fov = real(cut_fov, 4, 0.02, 0.0, 10.0);
  c.delta = integer(delta, 5, 1, {0, 1, 2});
  c.hist = integer(hist, 6, 0, {0, 1});
  c.mvscale = integer(mvscale, 7, 1, {0, 1});
  c.dumpxr = integer(dumpxr, 8, 0, {0, 1});
  if (cut_rel && cut_rel[0]) {  // [0, 0.95] (0 allowed: the absolute floors only)
    char* end = nullptr;
    const double v = std::strtod(cut_rel, &end);
    if (end != cut_rel && std::isfinite(v) && v >= 0.0 && v <= 0.95) {
      c.cut.rel = v;
    } else {
      c.refused |= 1u << 9;
    }
  }
  c.camq = integer(camq, 10, 0, {0, 1});
  return c;
}
// debug.gta4.xr_appsw_mvwait_skip (launch, read once with the P2 props): unset / "" / "0" = 0 (today exactly), "1" = 1
// (AppswDecideIn::mvwait_skip); anything else refused (*refused, the caller logs it) to 0.
inline int AppswParseMvwaitSkip(const char* text, bool* refused) {
  if (refused) *refused = false;
  if (!text || !text[0]) return 0;
  if ((text[0] == '0' || text[0] == '1') && text[1] == 0) return text[0] - '0';
  if (refused) *refused = true;
  return 0;
}
inline const char* AppswP2PropName(int bit) {
  static const char* const kNames[kAppswPropCount] = {
      "xr_appsw_mvy",   "xr_appsw_depth", "xr_appsw_cut_m",   "xr_appsw_cut_deg", "xr_appsw_cut_fov",
      "xr_appsw_delta", "xr_appsw_hist",  "xr_appsw_mvscale", "xr_appsw_dumpxr",  "xr_appsw_cut_rel",
      "xr_appsw_camq"};
  return bit >= 0 && bit < kAppswPropCount ? kNames[bit] : "?";
}

// ------------------------------------------------------------------------------------------- UBO --

// The MV pass's uniform block (std140, xr_appsw_mv.frag): mat4 R[2]; mat4 Rsky[2]; vec4 scale[2] (x sx, y sy);
// vec4 params (x mvy, y depth mode, z sky_d, w 0); C6: vec4 actor_n (x / y = actor blocks of eye 0 / 1,
// 0 = camera-only vectors exactly); Actor actors[2 * kMaxGpu] (eye e's block i at e * kMaxGpu + i,
// quest_actors::GpuActor); actor_n.z = actors of a cutscene's cast, GpuCast. 15616 bytes (< 16384, the Vulkan minimum of maxUniformBufferRange).
struct AppswUbo {
  float R[2][16];
  float Rsky[2][16];
  float scale[2][4];
  float params[4];
  float actor_n[4];
  quest_actors::GpuActor actors[2][quest_actors::kMaxGpu];
  quest_actors::GpuCast cast;
};
static_assert(sizeof(AppswUbo) == 304 + 16 + 2 * 16 * 176 + sizeof(quest_actors::GpuCast), "std140 layout of xr_appsw_mv.frag");
static_assert(sizeof(AppswUbo) <= 16384, "maxUniformBufferRange minimum");
inline void AppswUboEye(AppswUbo& u, int eye, const AppswM4& R, const AppswM4& Rsky, double sx, double sy) {
  for (int i = 0; i < 16; ++i) {
    u.R[eye][i] = float(R[i]);
    u.Rsky[eye][i] = float(Rsky[i]);
  }
  u.scale[eye][0] = float(sx);
  u.scale[eye][1] = float(sy);
  u.scale[eye][2] = u.scale[eye][3] = 0.0f;
}

// ------------------------------------------------------------------------------------------- capture --

// IEEE half -> float (the MV readback).
inline float AppswHalfToFloat(uint16_t h) {
  const uint32_t sign = uint32_t(h >> 15) << 31, exp = (h >> 10) & 0x1Fu, mant = h & 0x3FFu;
  uint32_t bits;
  if (exp == 0) {
    if (mant == 0) {
      bits = sign;
    } else {  // subnormal
      int e = -1;
      uint32_t m = mant;
      do {
        ++e;
        m <<= 1;
      } while (!(m & 0x400u));
      bits = sign | (uint32_t(127 - 15 - e) << 23) | ((m & 0x3FFu) << 13);
    }
  } else if (exp == 31) {
    bits = sign | 0x7F800000u | (mant << 13);
  } else {
    bits = sign | ((exp + 112u) << 23) | (mant << 13);
  }
  float f;
  std::memcpy(&f, &bits, sizeof(f));
  return f;
}
// One depth texel of a readback (VkFormat numbers as xr_m29_logic.h): D24 formats = 24-bit UNORM in the low bits of
// a 32-bit word, D32F (and D32F_S8 depth aspect) = float, D16 = 16-bit UNORM. Bytes per texel in *stride.
inline double AppswDecodeDepth(int64_t format, const uint8_t* p, uint32_t* stride) {
  if (format == kM29FmtD16) {
    *stride = 2;
    uint16_t v;
    std::memcpy(&v, p, 2);
    return double(v) / 65535.0;
  }
  *stride = 4;
  if (format == kM29FmtD32F || format == kM29FmtD32FS8) {
    float f;
    std::memcpy(&f, p, 4);
    return double(f);
  }
  uint32_t v;
  std::memcpy(&v, p, 4);
  return double(v & 0xFFFFFFu) / 16777215.0;
}
