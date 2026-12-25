// A simple sun "blob" shadow under the casters that gta4_quest_shadow_moving (levels 1-3) leaves out of the HELD sun
// atlas. Without it those cars / peds have no sun shadow at all while the hold owns the map (they float). A simple,
// implausible shadow (Gran Turismo on the PS1) is enough as long as it never lags: every input is THIS frame's - the
// caster's matrix read at the title's sun size cull of the frame that draws it, and the per-pixel depth of the frame's
// own G-buffer.
//
// v1 = the ground footprint only (no roof slab, no self shadow). Per pixel (quest/vr/shaders/carblob.frag, a multiply
// pass right after the sun carrier ps0 in the HDR scope): P rebuilt as ps0 does (nd_light.glsl ndPs0: P = c15 + c12 k
// + ray / (lin w)), projected along the direction TO the sun (-c17) onto the caster's mid plane (the plane through the
// bound centre C with the matrix's up axis), t = the distance along that direction; a soft rounded rectangle in the
// matrix's right / forward axes (vehicles: half-width 0.37 r, half-length 0.93 r; peds: round, 0.3 r); pixels inside
// the caster's own box are skipped (the body never shades itself); 0 < t < lmax, faded towards lmax; the output
// colour is 1 - k_eff mask, blended ZERO / SRC_COLOR (RGB): HDR x (1 - k_eff mask). k_eff = k x the sun luminance
// (c18) / sun_ref, clamped to [0, 1]: overcast / dusk fade it.
//
// This header (std only; host test quest/vr/tests/vr_carblob_tests.cpp, run by run_vr_body_tests.sh with mutants):
//   * Entry / MakeEntry: one dropped caster (the title, gta4_sun_stagger_log.inc ScsDropCaster);
//   * Collector: the per-frame lists of the title's cull threads, keyed by the guest's basis double buffer (the cull
//     writes the producer index's list, the render thread takes the consumer index's list at its first cascade begin)
//     - the frame boundary is the producer index's flip, seen by any cull (NoteFrame), with a Present-count age guard;
//   * PackPart / FrameList: the list's trip on QuestShadowDecisionCommand op kOpCarBlob (2 entries per command with
//     the title's k / lmax / sun_ref - the cvars live in the title's libmain.so, the renderer is another .so - no new
//     CommandType: the < 62 budget) into the worker's assembly / frame lists (graphics_system.cpp, carblob.inc);
//   * the pass's block layout (kQ*), the footprint, the screen rect (the VS's), and a CPU model of the pixel test (the
//     FS's: PixelMask / Shade) - the shaders mirror these lines.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace gta4_vr_carblob {

inline constexpr uint32_t kMaxEntries = 16;
inline constexpr uint32_t kTypeVehicle = 2, kTypePed = 3;  // (entity+40 >> 22) & 15, as gta4_vr_carshadow
inline constexpr uint32_t kFlagPed = 1u, kFlagOwn = 2u;

// ---- the footprint (the judge's numbers; a PS1-style approximation from the bound radius) ----------------------------
inline constexpr float kHalfLenK = 0.93f;    // vehicles: half-length along the matrix forward axis, x r
inline constexpr float kHalfWidK = 0.37f;    // vehicles: half-width along the matrix right axis, x r
inline constexpr float kCarHalfHK = 0.35f;   // vehicles: the own box's height above the centre along up, x r
inline constexpr float kCarBelowK = 0.25f;   // vehicles: ... below the centre (stops above the ground: the ground under
                                             // the chassis stays in the blob)
inline constexpr float kCornerK = 0.5f;      // vehicles: the corner radius, x the half-width
inline constexpr float kPedK = 0.3f;         // peds: the round footprint's radius, x r
inline constexpr float kPedHalfHK = 1.0f;    // peds: the own box's height above the centre, x r
inline constexpr float kPedBelowK = 0.8f;    // peds: ... below the centre (stops above the feet's ground)
inline constexpr float kOwnBoxPad = 1.20f;   // the own box's right / forward extents, x the footprint's
inline constexpr float kSoft0 = 0.08f;       // the edge softness (half width of the ramp) at t = 0, metres
inline constexpr float kSoftK = 0.06f;       // ... growing with t (metres per metre)
inline constexpr float kFadeK = 0.35f;       // the fade towards lmax: over the last kFadeK x lmax of t
inline constexpr float kMinDen = 0.05f;      // L . u below this: the sun along the caster's mid plane (no blob)
inline constexpr float kMinSunZ = 0.05f;     // the sun (towards it) must be this far above the horizon (world z)
inline constexpr float kMinRadius = 0.1f, kMaxRadius = 15.0f;

// One dropped caster: the bound centre (the cull's r3), the radius (its f1), the matrix's unit axes (*(entity+32): rows
// right / forward / up, Z-up world), flags (ped / own). 14 words: the command's entry.
struct Entry {
  float c[3] = {};
  float radius = 0;
  float r[3] = {}, f[3] = {}, u[3] = {};
  uint32_t flags = 0;
};
static_assert(sizeof(Entry) == 14 * 4, "Entry = 14 words (PackPart)");

inline float Dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline bool Finite3(const float* a) { return std::isfinite(a[0]) && std::isfinite(a[1]) && std::isfinite(a[2]); }
inline bool Unit3(const float* in, float* out) {
  const float l2 = Dot3(in, in);
  if (!std::isfinite(l2) || !(l2 > 0.25f && l2 < 4.0f)) return false;  // the guest's matrices are near-orthonormal
  const float il = 1.0f / std::sqrt(l2);
  for (int i = 0; i < 3; ++i) out[i] = in[i] * il;
  return true;
}

// Which dropped casters get a blob (the title, CarBlobCollect): a ped sitting in a vehicle (OccupiedVehicle != 0) gets
// none - the car's blob covers the ground, and a ped's own disc (its own box only ~0.3 r) would darken the cabin seat
// next to the VR player and the doors of traffic cars. Vehicles and walking peds (level 3) keep theirs.
inline bool BlobCaster(bool ped, uint32_t ped_vehicle) { return !(ped && ped_vehicle); }
// The matrix pointer *(entity+32): the guest heap range the VR readers use (gta4_vr_ghost.cpp GuestPtr: 0x40000000
// .. 0xF0000000), the whole 48-byte matrix inside, 4-aligned. 0 = not built yet (sub_8217DA38 builds it lazily).
inline bool MatrixPtrOk(uint32_t m) { return m >= 0x40000000u && m <= 0xF0000000u - 48u && !(m & 3u); }

// The title's day / night gate at the emission (the Present thread, CarBlobEmit): the frame's T-hold verdict once it
// is decided, else the last decided one (the decision usually comes at the frame's first shadow command, after the
// cascade begin that emits; night lasts many frames). Night (kNight: the title draws no sun shadows, ps0 may carry
// the moon): no blob.
struct NightGate {
  bool last_night = false;
  bool Night(bool decided, bool night_verdict) {
    if (decided) last_night = night_verdict;
    return last_night;
  }
};

// The title's entry: false = refused (a non-finite / degenerate matrix, an implausible radius, a skewed basis).
inline bool MakeEntry(const float r[3], const float f[3], const float u[3], const float c[3], float radius, bool ped,
                      bool own, Entry& out) {
  if (!Finite3(c) || !std::isfinite(radius) || radius < kMinRadius || radius > kMaxRadius) return false;
  Entry e;
  if (!Unit3(r, e.r) || !Unit3(f, e.f) || !Unit3(u, e.u)) return false;
  if (std::fabs(Dot3(e.r, e.f)) > 0.2f || std::fabs(Dot3(e.r, e.u)) > 0.2f || std::fabs(Dot3(e.f, e.u)) > 0.2f)
    return false;
  for (int i = 0; i < 3; ++i) e.c[i] = c[i];
  e.radius = radius;
  e.flags = (ped ? kFlagPed : 0u) | (own ? kFlagOwn : 0u);
  out = e;
  return true;
}

struct Footprint {
  float hx = 0, hy = 0, round = 0;  // half extents along right / forward; the corner radius
  float hz = 0, hb = 0;             // the own box along up: above / below the centre
};
inline Footprint FootprintOf(const Entry& e) {
  Footprint fp;
  if (e.flags & kFlagPed) {
    fp.hx = fp.hy = fp.round = kPedK * e.radius;
    fp.hz = kPedHalfHK * e.radius;
    fp.hb = kPedBelowK * e.radius;
  } else {
    fp.hx = kHalfWidK * e.radius;
    fp.hy = kHalfLenK * e.radius;
    fp.hz = kCarHalfHK * e.radius;
    fp.hb = kCarBelowK * e.radius;
    fp.round = kCornerK * fp.hx;
  }
  return fp;
}

// The sun: L = the unit direction TOWARDS the sun = -c17 (ps0: N . (-c17) is N . L); false = no blob (a non-finite /
// zero register, the sun at or below kMinSunZ).
inline bool SunToward(const float c17[4], float L[3]) {
  const float m[3] = {-c17[0], -c17[1], -c17[2]};
  const float l2 = Dot3(m, m);
  if (!std::isfinite(l2) || !(l2 > 1e-6f)) return false;
  const float il = 1.0f / std::sqrt(l2);
  for (int i = 0; i < 3; ++i) L[i] = m[i] * il;
  return L[2] > kMinSunZ;
}
// k_eff = k x clamp(Y(c18.xyz c18.w) / sun_ref, 0, 1) (ps0's sun colour: c18.xyz x c18.w).
inline float SunLuminance(const float c18[4]) {
  return (0.2126f * c18[0] + 0.7152f * c18[1] + 0.0722f * c18[2]) * c18[3];
}
inline float StrengthOf(float k, const float c18[4], float sun_ref) {
  const float y = SunLuminance(c18);
  if (!std::isfinite(y) || !std::isfinite(k) || !(sun_ref > 0.0f)) return 0.0f;
  return std::clamp(k, 0.0f, 1.0f) * std::clamp(y / sun_ref, 0.0f, 1.0f);
}

// ---- the pixel test (carblob.frag mirrors these lines) ---------------------------------------------------------------
// The signed distance of (qx, qy) to the rounded rectangle +-hx x +-hy with corner radius rr (< 0 inside).
inline float RoundRectSd(float qx, float qy, float hx, float hy, float round) {
  const float rr = std::min(round, std::min(hx, hy));
  const float ax = std::fabs(qx) - (hx - rr), ay = std::fabs(qy) - (hy - rr);
  const float ox = std::max(ax, 0.0f), oy = std::max(ay, 0.0f);
  return std::sqrt(ox * ox + oy * oy) + std::min(std::max(ax, ay), 0.0f) - rr;
}
// The blob's coverage of the world point P (0 = untouched, 1 = full): L = towards the sun (unit), lmax = the longest
// throw along L (metres).
inline float PixelMask(const Entry& e, const Footprint& fp, const float P[3], const float L[3], float lmax) {
  const float d[3] = {P[0] - e.c[0], P[1] - e.c[1], P[2] - e.c[2]};
  const float lx = Dot3(d, e.r), ly = Dot3(d, e.f), lz = Dot3(d, e.u);
  // the caster's own box: its body is never shaded by its own blob (v1: no self shadow)
  if (std::fabs(lx) <= fp.hx * kOwnBoxPad && std::fabs(ly) <= fp.hy * kOwnBoxPad && lz <= fp.hz && lz >= -fp.hb)
    return 0.0f;
  const float den = Dot3(L, e.u);
  if (!(den >= kMinDen)) return 0.0f;
  const float t = -lz / den;  // along L from P to the mid plane
  if (!(t > 0.0f) || !(t < lmax)) return 0.0f;  // (t >= lmax: the fade below is 0 there too; an early out)
  const float qx = lx + t * Dot3(L, e.r), qy = ly + t * Dot3(L, e.f);
  const float soft = kSoft0 + kSoftK * t;
  const float sd = RoundRectSd(qx, qy, fp.hx, fp.hy, fp.round);
  const float s = std::clamp(0.5f - sd / (2.0f * soft), 0.0f, 1.0f);
  const float m = s * s * (3.0f - 2.0f * s);
  const float fade = std::clamp((lmax - t) / (kFadeK * lmax), 0.0f, 1.0f);
  return m * fade;
}
// The multiply factor of the pixel (the FS output; blended ZERO / SRC_COLOR).
inline float Shade(float k_eff, float mask) { return 1.0f - k_eff * mask; }

// ---- the screen rect (carblob.vert mirrors these lines) --------------------------------------------------------------
// ps0's pixel -> world map (nd_raymap.h NdSunMapsVs0 + nd_light.glsl ndPs0): n = p ndc.xy + ndc.zw (p = gl_FragCoord),
// ray(n) = ray0 + n.x rx + n.y ry, P = c15 + c12 k + ray(n) / (lin ray0.w). `front`: the sign of lin over the depth range
// (the CPU checks it is one sign; a point is in front when its ray parameter has that sign).
struct Camera {
  float c12[4] = {}, c15[4] = {};
  float ray0[4] = {}, rx[4] = {}, ry[4] = {}, ndc[4] = {};
  float eye[4] = {};  // the PS push +160 eye vector k (left 0)
  float front = 1.0f;
  float w = 0, h = 0;  // the eye image (px)
};
inline void CameraOrigin(const Camera& cam, float o[3]) {
  for (int i = 0; i < 3; ++i) o[i] = cam.c15[i] + cam.c12[i] * cam.eye[i];
}
inline void Cross3(const float* a, const float* b, float* o) {
  o[0] = a[1] * b[2] - a[2] * b[1];
  o[1] = a[2] * b[0] - a[0] * b[2];
  o[2] = a[0] * b[1] - a[1] * b[0];
}
// The pixel of world point X (false: behind / beside the camera, or a degenerate map). Solves
// nx rx + ny ry - t (X - origin) = -ray0 (Cramer), so ray(n) = t (X - origin) with t = lin.
inline bool ToPixel(const Camera& cam, const float X[3], float out[2]) {
  float o[3];
  CameraOrigin(cam, o);
  const float a3[3] = {o[0] - X[0], o[1] - X[1], o[2] - X[2]};  // -(X - origin)
  const float b[3] = {-cam.ray0[0], -cam.ray0[1], -cam.ray0[2]};
  float c23[3], cb3[3], c2b[3];
  Cross3(cam.ry, a3, c23);
  const float det = Dot3(cam.rx, c23);
  const float scale = std::sqrt(Dot3(cam.rx, cam.rx) * Dot3(cam.ry, cam.ry) * Dot3(a3, a3));
  if (!std::isfinite(det) || !(std::fabs(det) > 1e-6f * scale)) return false;
  Cross3(b, a3, cb3);
  Cross3(cam.ry, b, c2b);
  const float nx = Dot3(b, c23) / det, ny = Dot3(cam.rx, cb3) / det, t = Dot3(cam.rx, c2b) / det;
  if (!(t * cam.front > 0.0f) || !std::isfinite(nx) || !std::isfinite(ny)) return false;
  if (!(cam.ndc[0] != 0.0f) || !(cam.ndc[1] != 0.0f)) return false;
  out[0] = (nx - cam.ndc[2]) / cam.ndc[0];
  out[1] = (ny - cam.ndc[3]) / cam.ndc[1];
  return std::isfinite(out[0]) && std::isfinite(out[1]);
}
struct PxRect {
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool full = false;  // a corner behind the camera: the whole eye
  bool Empty() const { return !(x1 > x0) || !(y1 > y0); }
  float Area() const { return Empty() ? 0.0f : (x1 - x0) * (y1 - y0); }
};
// The pixels the blob can touch: the footprint (grown by the widest edge ramp) on the mid plane, extruded by lmax away
// from the sun - every P with 0 < t < lmax and Q inside lies in that prism (P = Q - t L).
inline PxRect RectOf(const Entry& e, const Footprint& fp, const float L[3], float lmax, const Camera& cam) {
  PxRect r;
  const float m = kSoft0 + kSoftK * lmax;
  float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
  for (int k = 0; k < 8; ++k) {
    const float sx = (k & 1) ? 1.0f : -1.0f, sy = (k & 2) ? 1.0f : -1.0f, sl = (k & 4) ? lmax : 0.0f;
    float X[3];
    for (int i = 0; i < 3; ++i) X[i] = e.c[i] + sx * (fp.hx + m) * e.r[i] + sy * (fp.hy + m) * e.f[i] - sl * L[i];
    float p[2];
    if (!ToPixel(cam, X, p)) {
      r.full = true;
      break;
    }
    lo[0] = std::min(lo[0], p[0]);
    lo[1] = std::min(lo[1], p[1]);
    hi[0] = std::max(hi[0], p[0]);
    hi[1] = std::max(hi[1], p[1]);
  }
  if (r.full) {
    r.x1 = cam.w;
    r.y1 = cam.h;
    return r;
  }
  r.x0 = std::clamp(std::floor(lo[0]), 0.0f, cam.w);
  r.y0 = std::clamp(std::floor(lo[1]), 0.0f, cam.h);
  r.x1 = std::clamp(std::ceil(hi[0]), 0.0f, cam.w);
  r.y1 = std::clamp(std::ceil(hi[1]), 0.0f, cam.h);
  return r;
}

// ---- the pass's block (set 2 binding 0, std140 uvec4 q[kQWords]; carblob.vert / .frag) ------------------------------
inline constexpr uint32_t kQC12 = 0;    // PS c12 (the eye shift axis)
inline constexpr uint32_t kQC15 = 1;    // PS c15 (the camera)
inline constexpr uint32_t kQSun = 2;    // (L towards the sun, k_eff)
inline constexpr uint32_t kQShape = 3;  // (lmax, kSoft0, kSoftK, kFadeK)
inline constexpr uint32_t kQC208 = 4;   // PS c208 (lin = depth z + w)
inline constexpr uint32_t kQRay0 = 5, kQRayX = 6, kQRayY = 7, kQNdc = 8, kQUv = 9;
inline constexpr uint32_t kQSize = 10;  // (W, H, 2 / W, 2 / H)
inline constexpr uint32_t kQHead = 11;  // uvec4 (count, depth texture index, sampler index, 0)
inline constexpr uint32_t kQMisc = 12;  // (front, kOwnBoxPad, kMinDen, 0)
inline constexpr uint32_t kQEntries = 16, kQPerEntry = 5;  // (C, round) (r, hx) (f, hy) (u, hz) (hb, 0, 0, 0)
inline constexpr uint32_t kQWords = kQEntries + kQPerEntry * kMaxEntries;  // 96 vec4
inline constexpr uint32_t kBlockBytes = kQWords * 16;

// ---- the title's per-frame lists (any cull thread; the render thread takes) ------------------------------------------
inline constexpr uint32_t kMaxAge = 3;  // Presents: an older list is stale (night, menus: no cull flipped it)
enum TakeWhy : uint32_t { kTakeOk = 0, kTakeEmpty, kTakeStale, kTakeWhyCount };

class Collector {
 public:
  // Every cull while the blob is on: the producer index's parity flipped = a new main frame -> its list starts empty.
  void NoteFrame(uint32_t parity, uint32_t present) {
    parity &= 1u;
    if (last_.load(std::memory_order_relaxed) == parity) [[likely]] return;
    Lock();
    if (last_.load(std::memory_order_relaxed) != parity) StartLocked(parity, present);
    Unlock();
  }
  // A dropped caster of the frame whose producer index has `parity`. The same entity twice in one frame keeps the
  // newest. kAddFull: the list is full (the farthest goes). kAddOtherFrame: `parity` is not the current frame's (last_) -
  // a cull that read the producer index before another cull's NoteFrame saw the flip: dropped, never a restart (a
  // restart would wipe the previous frame's list before the render thread took it and flip last_ back, so the next
  // NoteFrame would wipe the new frame's list too - ). Both counted by the caller. A full list keeps the nearest (d2 =
  // the squared distance to the camera, 0 = always first): the farthest entry goes.
  enum AddResult : uint32_t { kAdded = 0, kAddFull, kAddOtherFrame };
  AddResult Add(uint32_t parity, uint32_t present, uint32_t entity, const Entry& e, float d2 = 0.0f) {
    parity &= 1u;
    Lock();
    if (last_.load(std::memory_order_relaxed) != parity) {
      Unlock();
      return kAddOtherFrame;
    }
    if (present - b_[parity].stamp > kMaxAge) StartLocked(parity, present);
    Bucket& b = b_[parity];
    AddResult res = kAdded;
    uint32_t i = 0;
    while (i < b.n && b.entity[i] != entity) ++i;
    if (i < b.n) {
      b.e[i] = e;
      b.d2[i] = d2;
    } else if (b.n < kMaxEntries) {
      b.entity[b.n] = entity;
      b.d2[b.n] = d2;
      b.e[b.n++] = e;
    } else {
      res = kAddFull;  // (someone goes without a blob: counted)
      uint32_t far_i = 0;
      for (uint32_t k = 1; k < kMaxEntries; ++k)
        if (b.d2[k] > b.d2[far_i]) far_i = k;
      if (d2 < b.d2[far_i]) {
        b.entity[far_i] = entity;
        b.d2[far_i] = d2;
        b.e[far_i] = e;
      }
    }
    Unlock();
    return res;
  }
  // The render thread at its frame's first cascade begin: the list of the frame whose consumer index has `parity`.
  uint32_t Take(uint32_t parity, uint32_t present, Entry* out, TakeWhy& why) {
    parity &= 1u;
    Lock();
    const Bucket& b = b_[parity];
    uint32_t n = 0;
    if (!b.used || present - b.stamp > kMaxAge) {
      why = kTakeStale;
    } else {
      n = b.n;
      for (uint32_t i = 0; i < n; ++i) out[i] = b.e[i];
      why = n ? kTakeOk : kTakeEmpty;
    }
    Unlock();
    return n;
  }
  bool HasForTest(uint32_t parity, uint32_t entity) const {
    const Bucket& b = b_[parity & 1u];
    for (uint32_t i = 0; i < b.n; ++i)
      if (b.entity[i] == entity) return true;
    return false;
  }
  uint64_t TakeFlips() { return flips_.exchange(0, std::memory_order_relaxed); }

 private:
  struct Bucket {
    bool used = false;
    uint32_t stamp = 0, n = 0;
    uint32_t entity[kMaxEntries] = {};
    float d2[kMaxEntries] = {};
    Entry e[kMaxEntries];
  };
  void StartLocked(uint32_t parity, uint32_t present) {
    Bucket& b = b_[parity];
    b.used = true;
    b.stamp = present;
    b.n = 0;
    last_.store(parity, std::memory_order_relaxed);
    flips_.fetch_add(1, std::memory_order_relaxed);
  }
  void Lock() {
    while (lock_.test_and_set(std::memory_order_acquire)) {
    }
  }
  void Unlock() { lock_.clear(std::memory_order_release); }
  std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
  std::atomic<uint32_t> last_{2};  // no parity yet
  std::atomic<uint64_t> flips_{0};
  Bucket b_[2];
};

// ---- the list's trip: QuestShadowDecisionCommand::op kOpCarBlob, record[44] ------------------------------------------
inline constexpr uint32_t kOpCarBlob = 0xCB1u;          // (T-hold: 1 record, 2 feedback; C1: 0xC1)
inline constexpr uint32_t kCmdMagic = 0x43424C31u;      // 'CBL1'
inline constexpr uint32_t kRecordWords = 44, kEntryWords = 14, kPerCmd = 2, kHeadWords = 5;
static_assert(kHeadWords + kPerCmd * kEntryWords <= kRecordWords, "a part fits the record");
// The title's cvars for the frame (gta4_quest_car_blob_k / _lmax_m / _sun_ref), carried by every part.
struct Params {
  float k = 0.55f, lmax = 6.0f, sun_ref = 1.0f;
};
inline bool ParamsValid(const Params& p) {
  return std::isfinite(p.k) && p.k >= 0.0f && p.k <= 1.0f && std::isfinite(p.lmax) && p.lmax >= 0.5f &&
         p.lmax <= 30.0f && std::isfinite(p.sun_ref) && p.sun_ref > 0.0f;
}
// Word 0 magic, word 1: total | first << 8 | count << 16 | seq << 24, words 2..4 the params, then the entries.
// Returns the entries packed (<= kPerCmd).
inline uint32_t PackPart(const Entry* list, uint32_t total, uint32_t first, uint32_t seq, const Params& prm,
                         uint32_t out[kRecordWords]) {
  std::memset(out, 0, kRecordWords * 4);
  if (total > kMaxEntries || first >= total) return 0;
  const uint32_t count = std::min(kPerCmd, total - first);
  out[0] = kCmdMagic;
  out[1] = total | first << 8 | count << 16 | (seq & 0xFFu) << 24;
  std::memcpy(out + 2, &prm.k, 4);
  std::memcpy(out + 3, &prm.lmax, 4);
  std::memcpy(out + 4, &prm.sun_ref, 4);
  for (uint32_t i = 0; i < count; ++i)
    std::memcpy(out + kHeadWords + i * kEntryWords, &list[first + i], sizeof(Entry));
  return count;
}
inline bool EntryValid(const Entry& e) {
  return Finite3(e.c) && Finite3(e.r) && Finite3(e.f) && Finite3(e.u) && std::isfinite(e.radius) &&
         e.radius >= kMinRadius && e.radius <= kMaxRadius && !(e.flags & ~(kFlagPed | kFlagOwn));
}
// FrameList::sun_seen: the deferred sun / moon globals other than the carrier ps0 (nd_light_families.h ps1 "sun (day,
// partial)", ps2 "moon / sky light", ps3 "moon"), counted only - the blob rides on ps0 alone.
inline constexpr uint32_t kSeenPs1 = 1u, kSeenPs2 = 2u, kSeenPs3 = 4u;
// The worker's list of one frame (assembly or frame): complete only when every part of one emission arrived in order.
struct FrameList {
  uint32_t n = 0;       // complete entries (0 until the emission is whole)
  uint32_t got = 0, total = 0, seq = 0;
  bool done = false;    // the recorder drew (or refused) at this frame's carrier
  bool drawn = false;   // ... and drew (the render line's ps1_no_blob)
  uint32_t sun_seen = 0;  // the frame's other sun / moon globals recorded (kSeenPs1 / 2 / 3; the render line)
  Params prm;           // the first part's
  Entry e[kMaxEntries];
  void Clear() {
    n = got = total = seq = 0;
    done = drawn = false;
    sun_seen = 0;
  }
  // False: a malformed or out-of-order part (the whole list is dropped; the worker counts it: bad_parts).
  bool Note(const uint32_t rec[kRecordWords]) {
    const uint32_t w = rec[1], t = w & 0xFFu, first = (w >> 8) & 0xFFu, count = (w >> 16) & 0xFFu, s = w >> 24;
    const auto fail = [&] {
      Clear();
      return false;
    };
    if (rec[0] != kCmdMagic || t == 0 || t > kMaxEntries || count == 0 || count > kPerCmd || first + count > t)
      return fail();
    Params p;
    std::memcpy(&p.k, rec + 2, 4);
    std::memcpy(&p.lmax, rec + 3, 4);
    std::memcpy(&p.sun_ref, rec + 4, 4);
    if (!ParamsValid(p)) return fail();
    if (first == 0) {
      Clear();
      total = t;
      seq = s;
      prm = p;
    } else if (t != total || s != seq || first != got) {
      return fail();
    }
    for (uint32_t i = 0; i < count; ++i) {
      Entry x;
      std::memcpy(&x, rec + kHeadWords + i * kEntryWords, sizeof(Entry));
      if (!EntryValid(x)) return fail();
      e[first + i] = x;
    }
    got = first + count;
    n = got == total ? total : 0;
    return true;
  }
};

// ---- counters: the title's (its 300-Present `car-blob:` line) and the renderer's (its `car-blob-render:` line every 300
// frames with a list) - two objects, each touched by one side only (the title and the renderer are separate .so files)
enum Refusal : uint32_t {
  kRScope = 0,  // no open scope / not recorded / deferring state cache / not the indexed backend / no nd layout
  kRFormat,     // the scope is not one RGBA16F colour + depth / stencil, 1 sample
  kRBank,       // the carrier's PS / VS registers not readable
  kRRay,        // vs0 not the hashed one / no ray map / lin changes sign over the depth range
  kRSun,        // no sun (c17 invalid or below the horizon)
  kRTex,        // the carrier's stage-4 depth texture not bound
  kRAlloc,      // the block not in the slot's arena
  kRPipe,       // module / pipeline / set not available
  kRefusals
};
inline const char* const kRefusalNames[kRefusals] = {"scope", "format", "bank", "ray", "sun", "tex", "alloc", "pipe"};
struct TitleStats {
  std::atomic<uint64_t> drops{0}, entries{0}, full{0}, bad_matrix{0}, bad_entry{0};
  std::atomic<uint64_t> in_vehicle{0};   // peds sitting in a vehicle: no blob (BlobCaster)
  std::atomic<uint64_t> other_frame{0};  // Collector::kAddOtherFrame (a cull that read the parity before the flip)
  std::atomic<uint64_t> emit_frames{0}, emit_entries{0}, emit_cmds{0}, stale{0}, empty{0}, peqc{0}, no_device{0},
      capture{0}, no_cascade{0};
  std::atomic<uint64_t> night{0};         // emissions suppressed by NightGate (T-hold kNight)
  std::atomic<uint64_t> other_thread{0};  // cascade begins off the Present thread (not emitted)
};
inline TitleStats g_title_stats;
struct RenderStats {  // (recorder; bad_parts: the worker)
  std::atomic<uint64_t> list_frames{0}, drawn_frames{0}, drawn_entries{0}, rect_px{0}, full_rects{0}, multi{0},
      no_carrier{0}, dark{0}, bad_parts{0};
  // the other sun / moon globals in frames with a list (draws; not reflections), and the frames with a ps1 draw where
  // no blob was drawn
  std::atomic<uint64_t> ps1{0}, ps2{0}, ps3{0}, ps1_no_blob{0};
  std::atomic<uint64_t> sun_y_milli{0}, sun_n{0};  // the drawn frames' sun luminance (x 1000), for k / sun_ref
  std::atomic<uint64_t> refused[kRefusals]{};
};
inline RenderStats g_render_stats;

}  // namespace gta4_vr_carblob
