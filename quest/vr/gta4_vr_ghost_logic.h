// GHOST BENCH: the pure logic of the ghost recorder / replayer.
// No game, Android or OpenXR types: the game module quest/vr/gta4_vr_ghost.cpp, the host tests
// (quest/vr/tests/vr_ghost_tests.cpp) and, by the same byte layout, quest/tools/m41/ghost_compare.py use it.
//
//   file      = header + records
//   header    = "GTA4GHST" (8) + u32 version + u32 text length + text (key=value lines, [live_cvars], [vr_settings])
//   record    = u8 tag + u16 body length + body; every body starts with i64 t_ns (steady ns since the file start)
//   all little-endian, floats IEEE-754 binary32; a body may be LONGER than this version writes (readers skip the rest),
//   a truncated last record (crash) is ignored.
//
// Records: T camera frame (car / ped / head the frame took), H XR head publication, I pad the game saw, S script tick
// (clock, weather, car speed), P game Present, X XR frame (new image), M 1 Hz machine (GPU busy / MHz, CPU kHz, power),
// R replay event (run start / end, preroll, lap end, replay end), C xr_capture written (PPM file I/O on the XR thread: a
// frame hitch; ghost_compare.py leaves the segments around it out).
//
// Math: the car basis rows right / forward / up are the COLUMNS of the rotation local -> world (x right, y forward,
// z up, right-handed: right x forward = up); quaternions (x, y, z, w) of that rotation. Positions interpolate with a
// cubic Hermite spline (finite-difference tangents on non-uniform times), orientations with slerp (shortest arc).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace gta4_ghost {

inline constexpr char kMagic[8] = {'G', 'T', 'A', '4', 'G', 'H', 'S', 'T'};
inline constexpr uint32_t kVersion = 1;
inline constexpr int64_t kNsPerS = 1000000000;

enum Tag : uint8_t {
  kTagT = 'T',
  kTagH = 'H',
  kTagI = 'I',
  kTagS = 'S',
  kTagP = 'P',
  kTagX = 'X',
  kTagM = 'M',
  kTagR = 'R',
  kTagC = 'C',
};

// T flags.
enum TFlag : uint32_t {
  kTPed = 1u,            // player ped found
  kTInVehicle = 2u,      // CPed+572 & 0x20000000 and CPed+2688 set
  kTDriver = 4u,         // g_is_driver (GET_DRIVER_OF_CAR == the player)
  kTFirstPerson = 8u,    // g_first_person of the previous camera frame
  kTControl = 16u,       // g_player_control
  kTOnFoot = 32u,        // g_on_foot
  kTMenu = 64u,          // VR menu open
  kTReplay = 128u,       // a replay run is going (route_ns valid)
  kTApplied = 256u,      // the ghost set the car pose since the previous camera frame
  kTPreroll = 512u,      // replay preroll / teleport (excluded from segments)
  kTHeadGhost = 1024u,   // the head pose of this frame was the ghost's
  kTSessionVisible = 2048u,  // XR session state 4 (VISIBLE: system menu) when the head was published
};

// R events.
enum REvent : int32_t {
  kRRunStart = 1,
  kRRunEnd = 2,
  kRPrerollStart = 3,
  kRLapEnd = 4,
  kRReplayEnd = 5,
  kRAbort = 6,
};

struct TRec {
  int64_t t_ns = 0;
  uint32_t frame = 0, game_timer = 0, flags = 0;
  float ped_pos[3] = {}, ped_fwd[3] = {};
  uint32_t veh = 0, model = 0;
  int32_t kind = -1;
  float veh_r[3] = {}, veh_f[3] = {}, veh_u[3] = {}, veh_p[3] = {};
  uint32_t head_serial = 0;
  float head_q[4] = {0.0f, 0.0f, 0.0f, 1.0f};
  float head_p[3] = {};
  float eye_shift = 0.0f;
  int64_t route_ns = -1;  // replay: the recording's time this frame stands for; -1 otherwise
  float err_pos = -1.0f, err_ang = -1.0f, err_head = -1.0f;  // replay errors vs the recording (m, deg, deg); -1 = none
};
inline constexpr size_t kTBody = 8 + 4 * 3 + 4 * 6 + 4 * 3 + 4 * 12 + 4 + 4 * 4 + 4 * 3 + 4 + 8 + 4 * 3;

enum HFlag : uint32_t {
  kHValid = 1u,
  kHPosValid = 2u,
  kHPosTracked = 4u,
  kHHand0 = 8u,
  kHHand1 = 16u,
  kHGhost = 32u,  // replaced by the ghost
};
struct HRec {
  int64_t t_ns = 0;
  int64_t display_time = 0;  // XrTime the pose was located for
  uint32_t serial = 0, flags = 0;
  float q[4] = {0.0f, 0.0f, 0.0f, 1.0f};
  float p[3] = {};
  float hand_p[2][3] = {};
  float hand_q[2][4] = {{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
  uint32_t space_epoch = 0, recenter = 0;
  int32_t session_state = 0;
  float ipd = 0.0f;
};
inline constexpr size_t kHBody = 8 + 8 + 4 + 4 + 16 + 12 + 24 + 32 + 4 + 4 + 4 + 4;

struct IRec {
  int64_t t_ns = 0;
  uint8_t connected = 0, flags = 0;  // flags bit 0: replaced by the ghost
  uint16_t buttons = 0;
  uint8_t lt = 0, rt = 0;
  int16_t lx = 0, ly = 0, rx = 0, ry = 0;
  float grip[2] = {}, trigger[2] = {};
};
inline constexpr size_t kIBody = 8 + 1 + 1 + 2 + 1 + 1 + 8 + 16;

struct SRec {
  int64_t t_ns = 0;
  int32_t hour = -1, minute = -1, ovr_hour = -1, ovr_minute = -1;
  uint32_t weather_prev = 0, weather_next = 0;
  float weather_interp = 0.0f;
  uint32_t car = 0;
  float speed = -1.0f;
  uint32_t model = 0;
};
inline constexpr size_t kSBody = 8 + 16 + 8 + 4 + 4 + 4 + 4;

struct PRec {
  int64_t t_ns = 0;
  uint64_t present_id = 0;
};
inline constexpr size_t kPBody = 16;

struct XRec {
  int64_t t_ns = 0;
  uint8_t new_image = 0;
};
inline constexpr size_t kXBody = 9;

struct MRec {
  int64_t t_ns = 0;
  int32_t gpu_busy = -1, gpu_mhz = -1, cpu4_khz = -1, cpu0_khz = -1, battery = -1, temp_dc = -1, ac = -1, usb = -1;
};
inline constexpr size_t kMBody = 8 + 32;

struct RRec {
  int64_t t_ns = 0;
  int64_t route_ns = -1;
  int32_t lap = 0, run = 0, event = 0;
  uint32_t model = 0;
};
inline constexpr size_t kRBody = 8 + 8 + 12 + 4;

// An xr_capture image was written (quest_xr WriteCapture; count = quest_xr's capture number).
struct CRec {
  int64_t t_ns = 0;
  uint32_t count = 0;
};
inline constexpr size_t kCBody = 8 + 4;

// ---- byte layout ---------------------------------------------------------------------------------------------------
class Out {
 public:
  explicit Out(std::vector<uint8_t>* v) : v_(v) {}
  void U8(uint8_t x) { v_->push_back(x); }
  void U16(uint16_t x) {
    U8(uint8_t(x));
    U8(uint8_t(x >> 8));
  }
  void U32(uint32_t x) {
    for (int i = 0; i < 4; ++i) U8(uint8_t(x >> (8 * i)));
  }
  void U64(uint64_t x) {
    for (int i = 0; i < 8; ++i) U8(uint8_t(x >> (8 * i)));
  }
  void I16(int16_t x) { U16(uint16_t(x)); }
  void I32(int32_t x) { U32(uint32_t(x)); }
  void I64(int64_t x) { U64(uint64_t(x)); }
  void F32(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    U32(u);
  }
  void F(const float* f, int n) {
    for (int i = 0; i < n; ++i) F32(f[i]);
  }

 private:
  std::vector<uint8_t>* v_;
};

class In {
 public:
  In(const uint8_t* p, size_t n) : p_(p), n_(n) {}
  bool ok() const { return ok_; }
  uint8_t U8() {
    if (i_ + 1 > n_) {
      ok_ = false;
      return 0;
    }
    return p_[i_++];
  }
  uint16_t U16() {
    const uint16_t a = U8();
    return uint16_t(a | uint16_t(U8()) << 8);
  }
  uint32_t U32() {
    uint32_t x = 0;
    for (int i = 0; i < 4; ++i) x |= uint32_t(U8()) << (8 * i);
    return x;
  }
  uint64_t U64() {
    uint64_t x = 0;
    for (int i = 0; i < 8; ++i) x |= uint64_t(U8()) << (8 * i);
    return x;
  }
  int16_t I16() { return int16_t(U16()); }
  int32_t I32() { return int32_t(U32()); }
  int64_t I64() { return int64_t(U64()); }
  float F32() {
    const uint32_t u = U32();
    float f;
    std::memcpy(&f, &u, 4);
    return f;
  }
  void F(float* f, int n) {
    for (int i = 0; i < n; ++i) f[i] = F32();
  }

 private:
  const uint8_t* p_;
  size_t n_, i_ = 0;
  bool ok_ = true;
};

// Frames one record: tag, u16 length, body (written by `body`).
template <class Body>
inline void AppendRecord(std::vector<uint8_t>* out, uint8_t tag, Body&& body) {
  const size_t at = out->size();
  out->push_back(tag);
  out->push_back(0);
  out->push_back(0);
  Out o(out);
  body(o);
  const size_t len = out->size() - at - 3;
  (*out)[at + 1] = uint8_t(len);
  (*out)[at + 2] = uint8_t(len >> 8);
}

inline void Append(std::vector<uint8_t>* out, const TRec& r) {
  AppendRecord(out, kTagT, [&](Out& o) {
    o.I64(r.t_ns);
    o.U32(r.frame);
    o.U32(r.game_timer);
    o.U32(r.flags);
    o.F(r.ped_pos, 3);
    o.F(r.ped_fwd, 3);
    o.U32(r.veh);
    o.U32(r.model);
    o.I32(r.kind);
    o.F(r.veh_r, 3);
    o.F(r.veh_f, 3);
    o.F(r.veh_u, 3);
    o.F(r.veh_p, 3);
    o.U32(r.head_serial);
    o.F(r.head_q, 4);
    o.F(r.head_p, 3);
    o.F32(r.eye_shift);
    o.I64(r.route_ns);
    o.F32(r.err_pos);
    o.F32(r.err_ang);
    o.F32(r.err_head);
  });
}
inline bool Decode(const uint8_t* b, size_t n, TRec* r) {
  if (n < kTBody) return false;
  In i(b, n);
  r->t_ns = i.I64();
  r->frame = i.U32();
  r->game_timer = i.U32();
  r->flags = i.U32();
  i.F(r->ped_pos, 3);
  i.F(r->ped_fwd, 3);
  r->veh = i.U32();
  r->model = i.U32();
  r->kind = i.I32();
  i.F(r->veh_r, 3);
  i.F(r->veh_f, 3);
  i.F(r->veh_u, 3);
  i.F(r->veh_p, 3);
  r->head_serial = i.U32();
  i.F(r->head_q, 4);
  i.F(r->head_p, 3);
  r->eye_shift = i.F32();
  r->route_ns = i.I64();
  r->err_pos = i.F32();
  r->err_ang = i.F32();
  r->err_head = i.F32();
  return i.ok();
}

inline void Append(std::vector<uint8_t>* out, const HRec& r) {
  AppendRecord(out, kTagH, [&](Out& o) {
    o.I64(r.t_ns);
    o.I64(r.display_time);
    o.U32(r.serial);
    o.U32(r.flags);
    o.F(r.q, 4);
    o.F(r.p, 3);
    o.F(r.hand_p[0], 3);
    o.F(r.hand_p[1], 3);
    o.F(r.hand_q[0], 4);
    o.F(r.hand_q[1], 4);
    o.U32(r.space_epoch);
    o.U32(r.recenter);
    o.I32(r.session_state);
    o.F32(r.ipd);
  });
}
inline bool Decode(const uint8_t* b, size_t n, HRec* r) {
  if (n < kHBody) return false;
  In i(b, n);
  r->t_ns = i.I64();
  r->display_time = i.I64();
  r->serial = i.U32();
  r->flags = i.U32();
  i.F(r->q, 4);
  i.F(r->p, 3);
  i.F(r->hand_p[0], 3);
  i.F(r->hand_p[1], 3);
  i.F(r->hand_q[0], 4);
  i.F(r->hand_q[1], 4);
  r->space_epoch = i.U32();
  r->recenter = i.U32();
  r->session_state = i.I32();
  r->ipd = i.F32();
  return i.ok();
}

inline void Append(std::vector<uint8_t>* out, const IRec& r) {
  AppendRecord(out, kTagI, [&](Out& o) {
    o.I64(r.t_ns);
    o.U8(r.connected);
    o.U8(r.flags);
    o.U16(r.buttons);
    o.U8(r.lt);
    o.U8(r.rt);
    o.I16(r.lx);
    o.I16(r.ly);
    o.I16(r.rx);
    o.I16(r.ry);
    o.F(r.grip, 2);
    o.F(r.trigger, 2);
  });
}
inline bool Decode(const uint8_t* b, size_t n, IRec* r) {
  if (n < kIBody) return false;
  In i(b, n);
  r->t_ns = i.I64();
  r->connected = i.U8();
  r->flags = i.U8();
  r->buttons = i.U16();
  r->lt = i.U8();
  r->rt = i.U8();
  r->lx = i.I16();
  r->ly = i.I16();
  r->rx = i.I16();
  r->ry = i.I16();
  i.F(r->grip, 2);
  i.F(r->trigger, 2);
  return i.ok();
}

inline void Append(std::vector<uint8_t>* out, const SRec& r) {
  AppendRecord(out, kTagS, [&](Out& o) {
    o.I64(r.t_ns);
    o.I32(r.hour);
    o.I32(r.minute);
    o.I32(r.ovr_hour);
    o.I32(r.ovr_minute);
    o.U32(r.weather_prev);
    o.U32(r.weather_next);
    o.F32(r.weather_interp);
    o.U32(r.car);
    o.F32(r.speed);
    o.U32(r.model);
  });
}
inline bool Decode(const uint8_t* b, size_t n, SRec* r) {
  if (n < kSBody) return false;
  In i(b, n);
  r->t_ns = i.I64();
  r->hour = i.I32();
  r->minute = i.I32();
  r->ovr_hour = i.I32();
  r->ovr_minute = i.I32();
  r->weather_prev = i.U32();
  r->weather_next = i.U32();
  r->weather_interp = i.F32();
  r->car = i.U32();
  r->speed = i.F32();
  r->model = i.U32();
  return i.ok();
}

inline void Append(std::vector<uint8_t>* out, const PRec& r) {
  AppendRecord(out, kTagP, [&](Out& o) {
    o.I64(r.t_ns);
    o.U64(r.present_id);
  });
}
inline bool Decode(const uint8_t* b, size_t n, PRec* r) {
  if (n < kPBody) return false;
  In i(b, n);
  r->t_ns = i.I64();
  r->present_id = i.U64();
  return i.ok();
}

inline void Append(std::vector<uint8_t>* out, const XRec& r) {
  AppendRecord(out, kTagX, [&](Out& o) {
    o.I64(r.t_ns);
    o.U8(r.new_image);
  });
}
inline bool Decode(const uint8_t* b, size_t n, XRec* r) {
  if (n < kXBody) return false;
  In i(b, n);
  r->t_ns = i.I64();
  r->new_image = i.U8();
  return i.ok();
}

inline void Append(std::vector<uint8_t>* out, const MRec& r) {
  AppendRecord(out, kTagM, [&](Out& o) {
    o.I64(r.t_ns);
    o.I32(r.gpu_busy);
    o.I32(r.gpu_mhz);
    o.I32(r.cpu4_khz);
    o.I32(r.cpu0_khz);
    o.I32(r.battery);
    o.I32(r.temp_dc);
    o.I32(r.ac);
    o.I32(r.usb);
  });
}
inline bool Decode(const uint8_t* b, size_t n, MRec* r) {
  if (n < kMBody) return false;
  In i(b, n);
  r->t_ns = i.I64();
  r->gpu_busy = i.I32();
  r->gpu_mhz = i.I32();
  r->cpu4_khz = i.I32();
  r->cpu0_khz = i.I32();
  r->battery = i.I32();
  r->temp_dc = i.I32();
  r->ac = i.I32();
  r->usb = i.I32();
  return i.ok();
}

inline void Append(std::vector<uint8_t>* out, const RRec& r) {
  AppendRecord(out, kTagR, [&](Out& o) {
    o.I64(r.t_ns);
    o.I64(r.route_ns);
    o.I32(r.lap);
    o.I32(r.run);
    o.I32(r.event);
    o.U32(r.model);
  });
}
inline bool Decode(const uint8_t* b, size_t n, RRec* r) {
  if (n < kRBody) return false;
  In i(b, n);
  r->t_ns = i.I64();
  r->route_ns = i.I64();
  r->lap = i.I32();
  r->run = i.I32();
  r->event = i.I32();
  r->model = i.U32();
  return i.ok();
}

inline void Append(std::vector<uint8_t>* out, const CRec& r) {
  AppendRecord(out, kTagC, [&](Out& o) {
    o.I64(r.t_ns);
    o.U32(r.count);
  });
}
inline bool Decode(const uint8_t* b, size_t n, CRec* r) {
  if (n < kCBody) return false;
  In i(b, n);
  r->t_ns = i.I64();
  r->count = i.U32();
  return i.ok();
}

inline void AppendHeader(std::vector<uint8_t>* out, const std::string& text) {
  out->insert(out->end(), kMagic, kMagic + 8);
  Out o(out);
  o.U32(kVersion);
  o.U32(uint32_t(text.size()));
  out->insert(out->end(), text.begin(), text.end());
}
// Returns the header size (0: not a ghost file / truncated).
inline size_t ParseHeader(const uint8_t* p, size_t n, uint32_t* version, std::string* text) {
  if (n < 16 || std::memcmp(p, kMagic, 8) != 0) return 0;
  In i(p + 8, 8);
  const uint32_t v = i.U32();
  const uint32_t len = i.U32();
  if (16 + size_t(len) > n) return 0;
  if (version) *version = v;
  if (text) text->assign(reinterpret_cast<const char*>(p + 16), len);
  return 16 + size_t(len);
}
// Calls f(tag, body, length) for every complete record; returns the bytes consumed (a truncated tail is left).
template <class F>
inline size_t ForEachRecord(const uint8_t* p, size_t n, F&& f) {
  size_t i = 0;
  while (i + 3 <= n) {
    const size_t len = size_t(p[i + 1]) | size_t(p[i + 2]) << 8;
    if (i + 3 + len > n) break;
    f(p[i], p + i + 3, len);
    i += 3 + len;
  }
  return i;
}

// ---- vector / quaternion math ----------------------------------------------------------------------------------------
struct Quat {
  float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
};
inline float QDot(const Quat& a, const Quat& b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
inline Quat QNormalize(Quat q) {
  const float n = std::sqrt(QDot(q, q));
  if (!(n > 1e-12f)) return Quat{};
  return {q.x / n, q.y / n, q.z / n, q.w / n};
}
inline Quat QMul(const Quat& a, const Quat& b) {
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Quat QConj(const Quat& q) { return {-q.x, -q.y, -q.z, q.w}; }
inline Quat QFrom(const float q[4]) { return {q[0], q[1], q[2], q[3]}; }
inline void QTo(const Quat& q, float out[4]) {
  out[0] = q.x;
  out[1] = q.y;
  out[2] = q.z;
  out[3] = q.w;
}
// Angle between two orientations, degrees (0..180; q and -q are the same rotation).
inline float QAngleDeg(const Quat& a, const Quat& b) {
  // 2 atan2(|v|, |w|) of the relative rotation (the acos of the dot loses ~0.05 deg to float rounding near 1).
  const Quat d = QMul(QConj(QNormalize(a)), QNormalize(b));
  const float v = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
  return 2.0f * std::atan2(v, std::fabs(d.w)) * 57.2957795f;
}
// Shortest-arc slerp (nlerp when the rotations are almost equal).
inline Quat Slerp(Quat a, Quat b, float t) {
  a = QNormalize(a);
  b = QNormalize(b);
  float d = QDot(a, b);
  if (d < 0.0f) {
    b = {-b.x, -b.y, -b.z, -b.w};
    d = -d;
  }
  float wa, wb;
  if (d > 0.9995f) {
    wa = 1.0f - t;
    wb = t;
  } else {
    const float th = std::acos(std::min(1.0f, d));
    const float s = std::sin(th);
    wa = std::sin((1.0f - t) * th) / s;
    wb = std::sin(t * th) / s;
  }
  return QNormalize({wa * a.x + wb * b.x, wa * a.y + wb * b.y, wa * a.z + wb * b.z, wa * a.w + wb * b.w});
}
inline void Cross(const float a[3], const float b[3], float out[3]) {
  const float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
  out[0] = x;
  out[1] = y;
  out[2] = z;
}
inline bool Normalize3(float v[3]) {
  const float n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (!(n > 1e-9f)) return false;
  v[0] /= n;
  v[1] /= n;
  v[2] /= n;
  return true;
}
// Re-orthonormalizes a basis keeping the forward direction and the up plane (right = forward x up, up = right x fwd).
inline bool Orthonormalize(float r[3], float f[3], float u[3]) {
  if (!Normalize3(f)) return false;
  Cross(f, u, r);
  if (!Normalize3(r)) return false;
  Cross(r, f, u);
  return Normalize3(u);
}
// Rotation with columns right, forward, up -> quaternion (Shepperd). The basis is re-orthonormalized on a copy.
inline Quat QuatFromBasis(const float r_in[3], const float f_in[3], const float u_in[3]) {
  float r[3] = {r_in[0], r_in[1], r_in[2]}, f[3] = {f_in[0], f_in[1], f_in[2]}, u[3] = {u_in[0], u_in[1], u_in[2]};
  if (!Orthonormalize(r, f, u)) return Quat{};
  // m[row][col]: col 0 = r, col 1 = f, col 2 = u.
  const float m00 = r[0], m01 = f[0], m02 = u[0];
  const float m10 = r[1], m11 = f[1], m12 = u[1];
  const float m20 = r[2], m21 = f[2], m22 = u[2];
  const float tr = m00 + m11 + m22;
  Quat q;
  if (tr > 0.0f) {
    const float s = std::sqrt(tr + 1.0f) * 2.0f;
    q = {(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s};
  } else if (m00 > m11 && m00 > m22) {
    const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
    q = {0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
  } else if (m11 > m22) {
    const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
    q = {(m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s};
  } else {
    const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
    q = {(m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s};
  }
  return QNormalize(q);
}
inline void BasisFromQuat(Quat q, float r[3], float f[3], float u[3]) {
  q = QNormalize(q);
  const float x = q.x, y = q.y, z = q.z, w = q.w;
  r[0] = 1 - 2 * (y * y + z * z);
  r[1] = 2 * (x * y + z * w);
  r[2] = 2 * (x * z - y * w);
  f[0] = 2 * (x * y - z * w);
  f[1] = 1 - 2 * (x * x + z * z);
  f[2] = 2 * (y * z + x * w);
  u[0] = 2 * (x * z + y * w);
  u[1] = 2 * (y * z - x * w);
  u[2] = 1 - 2 * (x * x + y * y);
}
// Rotation vector (axis * angle, radians) of q (shortest arc).
inline void QLog(Quat q, float out[3]) {
  q = QNormalize(q);
  if (q.w < 0.0f) q = {-q.x, -q.y, -q.z, -q.w};
  const float s = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
  const float angle = 2.0f * std::atan2(s, q.w);
  const float k = s > 1e-9f ? angle / s : 2.0f;
  out[0] = q.x * k;
  out[1] = q.y * k;
  out[2] = q.z * k;
}

// ---- pose tracks ------------------------------------------------------------------------------------------------------
struct PoseKey {
  int64_t t = 0;
  float p[3] = {};
  Quat q;
};
struct PoseSample {
  bool valid = false;
  float p[3] = {};
  Quat q;
  float v[3] = {};  // m/s (Hermite derivative)
  float w[3] = {};  // rad/s, world axes (constant over a slerp interval)
};

// Index i with t[i] <= t < t[i+1] (clamped to [0, n-2]); n >= 2.
template <class Key>
inline size_t Bracket(const std::vector<Key>& keys, int64_t t) {
  size_t lo = 0, hi = keys.size() - 1;
  if (t <= keys[0].t) return 0;
  if (t >= keys[hi].t) return hi - 1;
  while (hi - lo > 1) {
    const size_t mid = (lo + hi) / 2;
    if (keys[mid].t <= t) lo = mid;
    else hi = mid;
  }
  return lo;
}

class PoseTrack {
 public:
  // Keys must come in increasing time; a key at the same time replaces the previous one.
  void Add(const PoseKey& k) {
    if (!keys_.empty() && k.t <= keys_.back().t) {
      if (k.t == keys_.back().t) keys_.back() = k;
      return;
    }
    keys_.push_back(k);
  }
  void Clear() { keys_.clear(); }
  size_t size() const { return keys_.size(); }
  const std::vector<PoseKey>& keys() const { return keys_; }
  // Hermite position + slerp orientation at t (clamped to the track's ends: velocity 0 outside).
  PoseSample Sample(int64_t t) const {
    PoseSample s;
    if (keys_.empty()) return s;
    s.valid = true;
    if (keys_.size() == 1 || t <= keys_.front().t || t >= keys_.back().t) {
      const PoseKey& k = (keys_.size() == 1 || t <= keys_.front().t) ? keys_.front() : keys_.back();
      std::memcpy(s.p, k.p, sizeof(s.p));
      s.q = k.q;
      return s;
    }
    const size_t i = Bracket(keys_, t);
    const PoseKey& a = keys_[i];
    const PoseKey& b = keys_[i + 1];
    const double h = double(b.t - a.t) * 1e-9;
    const double u = double(t - a.t) / double(b.t - a.t);
    float ma[3], mb[3];
    Tangent(i, ma);
    Tangent(i + 1, mb);
    const double u2 = u * u, u3 = u2 * u;
    const double h00 = 2 * u3 - 3 * u2 + 1, h10 = u3 - 2 * u2 + u, h01 = -2 * u3 + 3 * u2, h11 = u3 - u2;
    const double d00 = 6 * u2 - 6 * u, d10 = 3 * u2 - 4 * u + 1, d01 = -6 * u2 + 6 * u, d11 = 3 * u2 - 2 * u;
    for (int c = 0; c < 3; ++c) {
      s.p[c] = float(h00 * a.p[c] + h10 * h * ma[c] + h01 * b.p[c] + h11 * h * mb[c]);
      s.v[c] = float((d00 * a.p[c] + d10 * h * ma[c] + d01 * b.p[c] + d11 * h * mb[c]) / h);
    }
    s.q = Slerp(a.q, b.q, float(u));
    // World angular velocity: the rotation from a to b (b = d * a) over h.
    Quat bq = b.q;
    if (QDot(a.q, bq) < 0.0f) bq = {-bq.x, -bq.y, -bq.z, -bq.w};
    float rv[3];
    QLog(QMul(bq, QConj(QNormalize(a.q))), rv);
    for (int c = 0; c < 3; ++c) s.w[c] = float(rv[c] / h);
    return s;
  }
  // Linear position (the negative control of the tests: what plain lerp would give).
  void SampleLinear(int64_t t, float p[3]) const {
    if (keys_.size() < 2) {
      if (!keys_.empty()) std::memcpy(p, keys_[0].p, 12);
      return;
    }
    const size_t i = Bracket(keys_, t);
    const PoseKey& a = keys_[i];
    const PoseKey& b = keys_[i + 1];
    const double u = std::clamp(double(t - a.t) / double(b.t - a.t), 0.0, 1.0);
    for (int c = 0; c < 3; ++c) p[c] = float(a.p[c] + (b.p[c] - a.p[c]) * u);
  }

 private:
  // Finite-difference tangent (m/s) on non-uniform times; one-sided at the ends.
  void Tangent(size_t k, float m[3]) const {
    const size_t a = k > 0 ? k - 1 : k, b = k + 1 < keys_.size() ? k + 1 : k;
    const double dt = double(keys_[b].t - keys_[a].t) * 1e-9;
    for (int c = 0; c < 3; ++c) m[c] = dt > 0 ? float((keys_[b].p[c] - keys_[a].p[c]) / dt) : 0.0f;
  }
  std::vector<PoseKey> keys_;
};

inline PoseKey CarKey(const TRec& r, int64_t t) {
  PoseKey k;
  k.t = t;
  std::memcpy(k.p, r.veh_p, 12);
  k.q = QuatFromBasis(r.veh_r, r.veh_f, r.veh_u);
  return k;
}
inline float Dist3(const float a[3], const float b[3]) {
  const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
  return std::sqrt(x * x + y * y + z * z);
}

// ---- head track (H records, keyed by their publish time t_ns) -------------------------------------------------------
struct HeadSample {
  bool valid = false;
  HRec h;  // interpolated: q slerp, p lerp, hands slerp / lerp when both ends are valid, flags / counters of the nearer
};
inline HeadSample SampleHead(const std::vector<HRec>& keys, int64_t t) {
  HeadSample s;
  if (keys.empty()) return s;
  s.valid = true;
  if (keys.size() == 1 || t <= keys.front().t_ns) {
    s.h = keys.front();
    return s;
  }
  if (t >= keys.back().t_ns) {
    s.h = keys.back();
    return s;
  }
  size_t lo = 0, hi = keys.size() - 1;
  while (hi - lo > 1) {
    const size_t mid = (lo + hi) / 2;
    if (keys[mid].t_ns <= t) lo = mid;
    else hi = mid;
  }
  const HRec& a = keys[lo];
  const HRec& b = keys[lo + 1];
  const float u = float(double(t - a.t_ns) / double(b.t_ns - a.t_ns));
  s.h = u < 0.5f ? a : b;
  QTo(Slerp(QFrom(a.q), QFrom(b.q), u), s.h.q);
  for (int c = 0; c < 3; ++c) s.h.p[c] = a.p[c] + (b.p[c] - a.p[c]) * u;
  for (int hand = 0; hand < 2; ++hand) {
    const uint32_t bit = hand ? kHHand1 : kHHand0;
    if ((a.flags & bit) && (b.flags & bit)) {
      for (int c = 0; c < 3; ++c) s.h.hand_p[hand][c] = a.hand_p[hand][c] + (b.hand_p[hand][c] - a.hand_p[hand][c]) * u;
      QTo(Slerp(QFrom(a.hand_q[hand]), QFrom(b.hand_q[hand]), u), s.h.hand_q[hand]);
      s.h.flags |= bit;
    }
  }
  s.h.t_ns = t;
  return s;
}

// Pad / grip replay: the last record at or before t (a step function: the game saw exactly these values).
template <class Rec>
inline const Rec* StepAt(const std::vector<Rec>& keys, int64_t t) {
  if (keys.empty() || t < keys.front().t_ns) return nullptr;
  size_t lo = 0, hi = keys.size();
  while (hi - lo > 1) {
    const size_t mid = (lo + hi) / 2;
    if (keys[mid].t_ns <= t) lo = mid;
    else hi = mid;
  }
  return &keys[lo];
}

// ---- drive runs and segments ----------------------------------------------------------------------------------------
struct Run {
  int64_t start = 0, end = 0;  // recording time, after the margins
  uint32_t model = 0;
};
struct RunParams {
  int64_t margin_ns = 5 * kNsPerS;  // left out after a car entry / before an exit or a break (design: +-5 s)
  int64_t min_ns = 10 * kNsPerS;    // shorter runs are dropped
  int64_t gap_ns = kNsPerS;         // no camera frame for this long (pause, load): break
  float teleport_m = 25.0f;         // a jump this big between two camera frames: break
  float teleport_mps = 90.0f;       // ... or faster than this
};
inline bool Driving(const TRec& r) {
  const uint32_t need = kTPed | kTInVehicle | kTDriver;
  return (r.flags & need) == need && r.veh != 0 && !(r.flags & kTPreroll);
}
// Maximal stretches of "the player drives the same car" without a teleport or a gap, trimmed by the margin.
inline std::vector<Run> DriveRuns(const std::vector<TRec>& t, const RunParams& prm = RunParams()) {
  std::vector<Run> runs;
  size_t i = 0;
  while (i < t.size()) {
    if (!Driving(t[i])) {
      ++i;
      continue;
    }
    size_t j = i;
    while (j + 1 < t.size() && Driving(t[j + 1]) && t[j + 1].veh == t[i].veh && t[j + 1].model == t[i].model) {
      const int64_t dt = t[j + 1].t_ns - t[j].t_ns;
      if (dt <= 0 || dt > prm.gap_ns) break;
      const float d = Dist3(t[j + 1].veh_p, t[j].veh_p);
      if (d > prm.teleport_m || d / (double(dt) * 1e-9) > prm.teleport_mps) break;
      ++j;
    }
    Run r;
    r.start = t[i].t_ns + prm.margin_ns;
    r.end = t[j].t_ns - prm.margin_ns;
    r.model = t[i].model;
    if (r.end - r.start >= prm.min_ns) runs.push_back(r);
    i = j + 1;
  }
  return runs;
}
// Restricts runs to [span0, span1) (recording time; span1 <= 0 = to the end).
inline std::vector<Run> ClipRuns(const std::vector<Run>& runs, int64_t span0, int64_t span1, int64_t min_ns) {
  std::vector<Run> out;
  for (Run r : runs) {
    r.start = std::max(r.start, span0);
    if (span1 > 0) r.end = std::min(r.end, span1);
    if (r.end - r.start >= min_ns) out.push_back(r);
  }
  return out;
}

struct Segment {
  int id = 0, run = 0;
  int64_t t0 = 0, t1 = 0;  // recording / route time
  float d0 = 0.0f, d1 = 0.0f;  // path length from the run start (m)
};
// Consecutive seg_ns windows inside every run; a last partial window shorter than half is dropped.
inline std::vector<Segment> TimeSegments(const std::vector<Run>& runs, int64_t seg_ns) {
  std::vector<Segment> out;
  int id = 0;
  for (size_t r = 0; r < runs.size(); ++r) {
    for (int64_t t0 = runs[r].start; t0 < runs[r].end; t0 += seg_ns) {
      const int64_t t1 = std::min(t0 + seg_ns, runs[r].end);
      if (t1 - t0 < seg_ns / 2) break;
      Segment s;
      s.id = id++;
      s.run = int(r);
      s.t0 = t0;
      s.t1 = t1;
      out.push_back(s);
    }
  }
  return out;
}
// Windows of seg_m path length of the car (T records) inside every run; boundary times are interpolated where the
// cumulative length crosses a multiple of seg_m; a last partial window shorter than half is dropped.
inline std::vector<Segment> DistanceSegments(const std::vector<TRec>& t, const std::vector<Run>& runs, float seg_m) {
  std::vector<Segment> out;
  int id = 0;
  for (size_t r = 0; r < runs.size(); ++r) {
    double cum = 0.0;
    int64_t seg_t0 = runs[r].start;
    double seg_d0 = 0.0;
    const TRec* prev = nullptr;
    for (const TRec& x : t) {
      if (x.t_ns < runs[r].start) continue;
      if (x.t_ns > runs[r].end) break;
      if (prev) {
        const double d = Dist3(prev->veh_p, x.veh_p);
        while (cum + d >= seg_d0 + seg_m) {
          const double need = seg_d0 + seg_m - cum;
          const double u = d > 0 ? need / d : 1.0;
          const int64_t tc = prev->t_ns + int64_t(double(x.t_ns - prev->t_ns) * u);
          Segment s;
          s.id = id++;
          s.run = int(r);
          s.t0 = seg_t0;
          s.t1 = tc;
          s.d0 = float(seg_d0);
          s.d1 = float(seg_d0 + seg_m);
          out.push_back(s);
          seg_t0 = tc;
          seg_d0 += seg_m;
        }
        cum += d;
      }
      prev = &x;
    }
    if (cum - seg_d0 >= seg_m * 0.5) {
      Segment s;
      s.id = id++;
      s.run = int(r);
      s.t0 = seg_t0;
      s.t1 = runs[r].end;
      s.d0 = float(seg_d0);
      s.d1 = float(cum);
      out.push_back(s);
    }
  }
  return out;
}

// ---- frame statistics -------------------------------------------------------------------------------------------------
// Percentile with linear interpolation between closest ranks (numpy's default): idx = p / 100 * (n - 1).
inline double Percentile(std::vector<double> v, double p) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  const double idx = std::clamp(p, 0.0, 100.0) / 100.0 * double(v.size() - 1);
  const size_t lo = size_t(idx);
  const size_t hi = std::min(lo + 1, v.size() - 1);
  return v[lo] + (v[hi] - v[lo]) * (idx - double(lo));
}
struct FrameStats {
  int n = 0;           // presents in the window
  double fps = 0.0;    // (n - 1) / (last - first), as the VR menu FPS counter (quest_menu.cpp FpsLines)
  double p50_ms = 0.0, p90_ms = 0.0, p99_ms = 0.0, max_ms = 0.0;  // present-to-present periods inside the window
};
// presents: sorted present times (ns); the window is [t0, t1).
inline FrameStats WindowStats(const std::vector<int64_t>& presents, int64_t t0, int64_t t1) {
  FrameStats s;
  const auto a = std::lower_bound(presents.begin(), presents.end(), t0);
  const auto b = std::lower_bound(presents.begin(), presents.end(), t1);
  s.n = int(b - a);
  if (s.n < 2) return s;
  const double span = double(*(b - 1) - *a) * 1e-9;
  s.fps = span > 0 ? double(s.n - 1) / span : 0.0;
  std::vector<double> periods;
  periods.reserve(size_t(s.n));
  for (auto it = a + 1; it != b; ++it) periods.push_back(double(*it - *(it - 1)) * 1e-6);
  s.p50_ms = Percentile(periods, 50);
  s.p90_ms = Percentile(periods, 90);
  s.p99_ms = Percentile(periods, 99);
  s.max_ms = *std::max_element(periods.begin(), periods.end());
  return s;
}

// ---- replay clock / world state ---------------------------------------------------------------------------------------
// The replay runs on the real clock: route = rec_start + (now - t0), so the ghost's fps cannot change its path.
struct PlayClock {
  int64_t t0 = 0, rec_start = 0, rec_end = 0;
  int64_t Route(int64_t now) const { return rec_start + (now - t0); }
  bool Done(int64_t now) const { return Route(now) >= rec_end; }
};
// The pose to set before physics: `lead` earlier than the route time (physics then moves the car one step on with the
// set velocity, so the frame's camera sees ~ the route time's pose), never before the run start.
inline int64_t ApplyTime(int64_t route, int64_t lead_ns, int64_t rec_start) {
  return std::max(rec_start, route - std::max<int64_t>(lead_ns, 0));
}
// Game clock difference a - b in game minutes, wrapped to [-720, 720).
inline int GameMinutesDiff(int ha, int ma, int hb, int mb) {
  int d = (ha * 60 + ma) - (hb * 60 + mb);
  d %= 1440;
  if (d < -720) d += 1440;
  if (d >= 720) d -= 1440;
  return d;
}
inline bool NeedTimeResync(int rec_h, int rec_m, int live_h, int live_m, int tolerance_min = 1) {
  if (rec_h < 0 || rec_m < 0 || live_h < 0 || live_m < 0) return false;
  const int d = GameMinutesDiff(rec_h, rec_m, live_h, live_m);
  return d > tolerance_min || d < -tolerance_min;
}
// The weather a recording shows: the previous type until the blend is half way, then the next one.
inline uint32_t DominantWeather(uint32_t prev, uint32_t next, float interp) { return interp < 0.5f ? prev : next; }

// "path[:start_s,end_s][#nonce]" (debug.gta4.ghost_play). Start / end in recording seconds (end 0 = to the end).
struct PlaySpec {
  std::string path;
  double start_s = 0.0, end_s = 0.0;
};
inline bool ParsePlaySpec(const std::string& value, PlaySpec* out) {
  std::string v = value;
  const size_t hash = v.find('#');
  if (hash != std::string::npos) v.resize(hash);
  while (!v.empty() && (v.back() == ' ' || v.back() == '\r' || v.back() == '\n')) v.pop_back();
  if (v.empty()) return false;
  PlaySpec s;
  const size_t colon = v.rfind(':');
  if (colon != std::string::npos && colon + 1 < v.size() && v.find('/', colon) == std::string::npos) {
    const std::string span = v.substr(colon + 1);
    const size_t comma = span.find(',');
    char* end = nullptr;
    s.start_s = std::strtod(span.c_str(), &end);
    if (comma != std::string::npos) s.end_s = std::strtod(span.c_str() + comma + 1, &end);
    v.resize(colon);
  }
  if (v.empty() || s.start_s < 0 || (s.end_s > 0 && s.end_s <= s.start_s)) return false;
  s.path = v;
  *out = s;
  return true;
}

// ---- pinned game clock: debug.gta4.ghost_clock=HH:MM
//  -------------
// Every ghost lap replays the recorded REAL clock (05:04-07:30); debug.gta4.force_hour writes only the hour / minute
// OVERRIDE words (0x82DF3928 / 0x82DF3920), while the street lamps (sub_8244A258 / sub_82207118: off at 06:45), the sky
// sun (the night rule, the sun atlas) and the ped / object hour tests follow the REAL clock (0x82DF3924 hour, 0x82DF391C
// minute, 0x82DF3918 seconds). So "h13" / "h23" laps were dawn hybrids. With a pin the replay holds the REAL clock at
// HH:MM instead of the recorded S time and leaves the override words alone (force_hour must be empty: refused otherwise).
// The game's clock tick sub_8233CA00 (gta4_recomp.19.cpp:3) advances the minute while timer 0x82C6C2BC - last advance
// 0x82DF3910 > ms per game minute 0x82DF3934 (2000 in the image) and DERIVES the seconds every frame as
// (timer - last) * 60.0f (0x82073D04) / ms per minute: so a hold writes the hour, the minute, seconds 0 AND last = timer
// (what SET_TIME_OF_DAY's sub_8233C8B8 stores too), without SET_TIME_OF_DAY's time-jump flag (sub_8257E448: 2 at
// [0x82D475D0]+624) every frame. One SET_TIME_OF_DAY at the run start when the clock is more than 1 game minute off.
struct ClockPin {
  bool on = false;
  int hour = -1, minute = -1;
};
// "" (blanks / CR / LF only) = no pin (true, on false); "H:MM" / "HH:MM" with hour 0..23 and minute 0..59 = the pin
// (true); anything else is refused (false: the replay does not start - a typo must not measure the recorded clock).
inline bool ParseClockPin(const std::string& value, ClockPin* out) {
  std::string v;
  for (char c : value)
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n') v += c;
  ClockPin p;
  if (v.empty()) {
    *out = p;
    return true;
  }
  const size_t colon = v.find(':');
  if (colon == std::string::npos || colon < 1 || colon > 2 || v.size() - colon - 1 != 2) return false;
  int h = 0, m = 0;
  for (size_t i = 0; i < v.size(); ++i) {
    if (i == colon) continue;
    if (v[i] < '0' || v[i] > '9') return false;
    if (i < colon) h = h * 10 + (v[i] - '0');
    else m = m * 10 + (v[i] - '0');
  }
  if (h > 23 || m > 59) return false;
  p.on = true;
  p.hour = h;
  p.minute = m;
  *out = p;
  return true;
}
// Why a replay start is refused because of the pin (nullptr = not refused): a bad value, or a pin together with a set
// force_hour (prop or VR menu) - the override words would then still drive the timecycle / sky / headlights at another
// hour than the lamps / sun, the very hybrid the pin removes.
inline const char* ClockPinRefusal(bool parsed, const ClockPin& pin, bool force_hour_set) {
  if (!parsed) return "bad debug.gta4.ghost_clock (HH:MM, empty = the recorded clock)";
  if (pin.on && force_hour_set) return "debug.gta4.ghost_clock and force_hour are both set (clear force_hour)";
  return nullptr;
}
// The run start under a pin: SET_TIME_OF_DAY (a time jump) only when the live clock is more than 1 game minute off the
// pin (the first start; a later lap / run start finds the held clock and does not jump again).
inline bool PinNeedsJump(const ClockPin& pin, int live_h, int live_m) {
  return pin.on && (live_h < 0 || live_m < 0 || NeedTimeResync(pin.hour, pin.minute, live_h, live_m));
}
// The REAL clock words one hold writes (hour 0x82DF3924, minute 0x82DF391C, seconds 0x82DF3918, last advance
// 0x82DF3910 = the timer 0x82C6C2BC now).
struct ClockWords {
  int32_t hour = -1, minute = -1, seconds = 0;
  uint32_t last_tick = 0;
};
inline ClockWords HoldWords(const ClockPin& pin, uint32_t timer_now) {
  ClockWords w;
  w.hour = pin.hour;
  w.minute = pin.minute;
  w.seconds = 0;
  w.last_tick = timer_now;
  return w;
}
// Engagement counters of one start (logged on GTA4Ghost and GTA4XR: the stream.log of every lock / A/B run has GTA4XR).
struct ClockPinStats {
  uint64_t held = 0;     // holds written (one per game frame from the first run start on)
  uint64_t drifted = 0;  // holds that found the live clock off the pin (the tick advanced a minute between two holds:
                         // a game frame longer than one game minute, ~2 s; or another script set the time)
  int max_drift = 0;     // the largest such offset, game minutes
  int jumps = 0;         // SET_TIME_OF_DAY calls (run starts > 1 game minute off)
  bool have_frame = false;
  uint32_t last_frame = 0;  // the game frame counter of the last counted hold (HoldAt)
  // A hold in game frame `frame` (0x82C6C2B8): counted once per frame. A later run start holds twice in one frame (the
  // per-frame hold at the top of StepPlay, then EngagePinnedClock's after its possible SET_TIME_OF_DAY): only the first
  // counts (held = game frames, not hold calls).
  void HoldAt(uint32_t frame, const ClockPin& pin, int live_h, int live_m) {
    if (have_frame && frame == last_frame) return;
    have_frame = true;
    last_frame = frame;
    Hold(pin, live_h, live_m);
  }
  void Hold(const ClockPin& pin, int live_h, int live_m) {
    ++held;
    if (live_h < 0 || live_m < 0) return;
    const int d = std::abs(GameMinutesDiff(live_h, live_m, pin.hour, pin.minute));
    if (d) {
      ++drifted;
      max_drift = std::max(max_drift, d);
    }
  }
};

}  // namespace gta4_ghost
