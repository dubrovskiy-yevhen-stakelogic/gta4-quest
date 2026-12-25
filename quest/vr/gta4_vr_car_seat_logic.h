// CAR-CAMERA: the first-person seat in a vehicle, ported from the San Andreas VR port ("SA"). Pure logic, no guest
// memory. Host-tested by quest/vr/tests/vr_car_seat_tests.cpp (bash quest/vr/tests/run_vr_body_tests.sh).
//
// What replaces what: the car head latch (gta4_vr_head_latch_logic.h, our own invention: settle / release / blend)
// released and re-settled every 2-5 s on the GTA IV steering clips (the head bone swings 10-30 cm sideways and 18-24 cm
// forward), so the eye followed the live bone 62 % of a drive (the camera was thrown side to side). SA captures the
// seated head ONCE in the vehicle's frame (a 2 s capture window after the seat-in, then frozen until the vehicle or the
// camera reset serial changes) and rebuilds the eye from the vehicle's current matrix every frame, with no smoothing.
//
//  - SeatLatch:   TrackingRecovery.h:18-29, verbatim (void* vehicle -> the guest entity address; the 2000 ms window is a
//                 parameter with SA's value as the default, debug.gta4.vr_car_seat_capture_ms for diagnostics).
//  - SeatStep:    VrCamera.cpp:3673-3826 + :3895 (the flow around the latch): Begin(entering ? none: vehicle, serial,
//                 now); a vehicle change or a Begin clears the cached seat; seated (not entering) the candidate inside
//                 the cabin box (3782-3786; the aircraft box for big airframes) is taken while Capture() (the bike's
//                 lateral term zeroed, :3793-3800); valid -> the frozen seat (3807-3811), else the +0.85 m fallback
//                 (3821-3826); entering / no vehicle -> the live head (3895 "entry-head") and the cache cleared.
//  - SuspensionZ: VrCamera.cpp:3835-3866, verbatim, both SA quirks kept: the statics reset only on a vehicle change
//                 (leaving and re-entering the same car keeps them), and the first frame of a vehicle sets lastTargetZ
//                 without a dt (smoothedMs is written in both branches).
//  - SeatEye:     VrCamera.cpp:4163-4186: the eye = seat + vehicleUp * height + LEVEL forward * (eye forward + seat
//                 distance) + LEVEL right * seat side, in LEVEL and in TILT mode alike (SA's rigid axes are only the
//                 combine harvester's). Our eye up / forward (5 / 8 cm, vr_car_eye_*) take SA's kEyeForward place.
//  - CarBasis:    VrCamera.cpp:4071-4087 (carTilt: the camera base takes the full vehicle basis), orthonormalised; LEVEL
//                 (SA default, Driving.cpp:166-169 g_carCameraTilt false) keeps the flat yaw basis with up = Z.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gta4_vr_seat {

// ---- SA TrackingRecovery.h:18-29 (verbatim; the vehicle is the guest entity address, 0 = none) ------------------------
struct SeatLatch {
    uint32_t vehicle{};
    std::uint64_t resetSerial{~std::uint64_t{0}};
    double captureUntil{};
    bool valid{};
    bool Begin(uint32_t current, std::uint64_t serial, double nowMs, double captureMs = 2000.0) {
        if(current==vehicle && serial==resetSerial)return false;
        vehicle=current;resetSerial=serial;captureUntil=nowMs+captureMs;valid=false;
        return true;
    }
    bool Capture(double nowMs)const{return !valid || nowMs<captureUntil;}
};

// ---- SA VrCamera.cpp:3782-3786: the seated head candidate (vehicle frame: x right, y forward, z up) inside the cabin -----
inline bool SeatCandidateOk(const float c[3], bool large_cabin) {
  return std::abs(c[0]) < (large_cabin ? 3.0f : 1.2f) && std::abs(c[1]) < (large_cabin ? 12.0f : 2.5f) &&
         c[2] > (large_cabin ? -3.0f : -0.5f) && c[2] < (large_cabin ? 5.0f : 2.5f);
}

// (OUR adaptation, NOT from SA; debug.gta4.vr_car_seat_long 1 default, 0 = the strict SA box): SA's car box is sized
// for SA's cars. In GTA IV the driver's head of a long vehicle (bus, coach, Mule / Benson, the flatbed / Packer cabs,
// fire truck, garbage truck) is probably more than 2.5 m ahead of the vehicle origin, and a big boat's bridge (Tug,
// Reefer) can sit above 2.5 m: every candidate would be rejected and the eye would stay on SA's +0.85 m fallback (the
// middle of the vehicle, metres from the driver, no roll / pitch) for the whole ride, where the earlier version
// followed the head. The long tier keeps SA's car LATERAL limit (|x| < 1.2: a head beside the car is still refused) and
// takes the longitudinal / vertical limits of SA's own big-airframe box (|y| < 12, -3 < z < 5). It is consulted only
// when SA's box refuses the candidate, so every candidate SA accepts is unchanged.
inline bool SeatCandidateLongOk(const float c[3]) {
  return std::abs(c[0]) < 1.2f && std::abs(c[1]) < 12.0f && c[2] > -3.0f && c[2] < 5.0f;
}

// SA kVehicleFallbackEyeHeight (VrCamera.cpp:3590): no seat yet -> the vehicle position + 0.85 m world up.
constexpr float kVehicleFallbackEyeHeight = 0.85f;

enum class Source : int { kNone = 0, kEntry, kSeat, kFallback };
inline const char* SourceName(Source s) {
  switch (s) {
    case Source::kNone: return "none";
    case Source::kEntry: return "entry-head";
    case Source::kSeat: return "head-local";
    case Source::kFallback: return "vehicle-fallback";
  }
  return "?";
}

struct SeatState {
  SeatLatch latch;              // SA static seatLatch
  uint32_t cached_vehicle = 0;  // SA static cachedSeatVehicle
  float local[3] = {};          // SA static cachedSeatLocal (vehicle frame); latch.valid = cachedSeatLocalValid
  // diagnostics (not in SA)
  uint32_t captures = 0;        // first captures (one per ride, plus one per reset)
  uint32_t begins = 0;          // Begin() returned true
  double captured_ms = 0.0;     // time of the last first capture
  // Diagnostics (not in SA): candidates refused by the box(es) (with the last one, vehicle frame), whether the current
  // seat came from the long tier, and the window-close edge (the frozen pose is the window's LAST sample).
  uint32_t rejects = 0;
  float last_reject[3] = {};
  bool long_seat = false;
  uint32_t long_captures = 0;
  bool window_open = false;     // the previous frame was inside a capture window with a valid seat
};
struct SeatIn {
  uint32_t vehicle = 0;          // the anchor vehicle entity (0: on foot)
  bool entering = false;         // the get-in task 734 runs (SA enteringVehicle)
  // EYE (ours, not SA): the get-out task 738 runs. Treated like the get-in: the live head (kEntry), the seat cache
  // cleared, so the eye leaves the car with Niko's head instead of staying on the frozen seat (the back of the head /
  // the neck stump filled the view during the exit).
  // An aborted get-out (738 gone, still seated) re-opens the capture window (Begin with the vehicle again).
  bool leaving = false;
  std::uint64_t serial = 0;      // g_car_reset_serial (SA g_cameraResetSerial)
  double now_ms = 0.0;
  bool head_valid = false;       // the candidate below is this frame's head bone in the vehicle frame
  float head[3] = {};
  bool large_cabin = false;      // SA bigAirframe (helicopter / plane): the wide box
  bool bike = false;             // SA appearance 2: the lateral term is zeroed
  double capture_ms = 2000.0;    // SA 2000 ms
  bool long_box = false;         // the long-vehicle tier (SeatCandidateLongOk); false = SA's box only
};
struct SeatOut {
  Source source = Source::kNone;
  float local[3] = {};     // kSeat: the frozen seat; kEntry: the live head (both in the vehicle frame)
  bool reset = false;      // Begin() opened a new capture window this frame
  bool first_capture = false;
  bool capturing = false;  // a sample was taken this frame
  bool long_box = false;   // this frame's sample came from the long tier
  bool rejected = false;   // this frame's candidate was refused by the box(es)
  bool window_closed = false;  // first frame after the window closed on a valid seat (the frozen pose is final now)
};
// One camera frame. kFallback: the caller puts the eye at the vehicle position + kVehicleFallbackEyeHeight (world Z);
// kEntry with head_valid false: the caller keeps the live head bone it has (SA "entry-head" from GetBonePosition).
// The live head instead of the seat: the get-in (SA) or the get-out (ours).
inline bool LiveHead(const SeatIn& in) { return in.entering || in.leaving; }
inline SeatOut SeatStep(SeatState& st, const SeatIn& in) {
  SeatOut out;
  const bool live = LiveHead(in);
  const bool resetSeat = st.latch.Begin(live ? 0u : in.vehicle, in.serial, in.now_ms, in.capture_ms);
  if (resetSeat) ++st.begins;
  out.reset = resetSeat;
  if (in.vehicle != st.cached_vehicle || resetSeat) {
    st.cached_vehicle = in.vehicle;
    st.local[0] = st.local[1] = st.local[2] = 0.0f;
    st.latch.valid = false;
    st.long_seat = false;
  }
  if (in.vehicle && !live) {
    const bool sa_box = in.head_valid && SeatCandidateOk(in.head, in.large_cabin);
    const bool long_box = in.head_valid && !sa_box && in.long_box && !in.large_cabin && SeatCandidateLongOk(in.head);
    if (in.head_valid && !sa_box && !long_box) {
      out.rejected = true;
      ++st.rejects;
      for (int i = 0; i < 3; ++i) st.last_reject[i] = in.head[i];
    }
    if (sa_box || long_box) {
      if (st.latch.Capture(in.now_ms)) {
        const bool firstCapture = !st.latch.valid;
        for (int i = 0; i < 3; ++i) st.local[i] = in.head[i];
        if (in.bike) st.local[0] = 0.0f;
        st.latch.valid = true;
        st.long_seat = long_box;
        out.capturing = true;
        out.long_box = long_box;
        out.first_capture = firstCapture;
        if (firstCapture) {
          ++st.captures;
          if (long_box) ++st.long_captures;
          st.captured_ms = in.now_ms;
        }
      }
    }
    const bool open = st.latch.valid && st.latch.Capture(in.now_ms);
    out.window_closed = st.window_open && st.latch.valid && !open;
    st.window_open = open;
    if (st.latch.valid) {
      out.source = Source::kSeat;
      for (int i = 0; i < 3; ++i) out.local[i] = st.local[i];
    } else {
      out.source = Source::kFallback;
    }
    return out;
  }
  // entering / leaving (or no vehicle): the live head, the cache cleared (SA :3887-3889)
  st.cached_vehicle = 0;
  st.latch.valid = false;
  st.window_open = false;
  out.source = in.vehicle || in.head_valid ? Source::kEntry : Source::kNone;
  for (int i = 0; i < 3; ++i) out.local[i] = in.head[i];
  return out;
}

// ---- SA VrCamera.cpp:3835-3866 suspension Z limiter (verbatim; SA statics -> members) ----------------------------------
struct SuspensionZ {
  uint32_t smoothedVehicle = 0;
  float smoothedZ = 0.0f;
  float lastTargetZ = 0.0f;
  float trendRate = 0.0f;  // m/s vertical trend
  double smoothedMs = 0.0;
  // the anchor's world Z this frame -> the limited Z
  float Step(uint32_t vehicle, float target, double nowMs) {
    float z = target;
    if (smoothedVehicle != vehicle) {
      smoothedVehicle = vehicle;
      smoothedZ = target;
      lastTargetZ = target;
      trendRate = 0.0f;
    } else {
      const float dt = static_cast<float>(std::clamp((nowMs - smoothedMs) / 1000.0, 0.001, 0.1));
      const float rawRate = (target - lastTargetZ) / dt;
      trendRate += (rawRate - trendRate) * std::min(1.0f, dt * 8.0f);
      const float allowance = (std::abs(trendRate) * 2.0f + 2.0f) * dt;
      const float error = target - smoothedZ;
      if (std::abs(error) > 3.0f)
        smoothedZ = target;  // teleport/respawn
      else
        smoothedZ += std::clamp(error, -allowance, allowance);
      lastTargetZ = target;
      z = smoothedZ;
    }
    smoothedMs = nowMs;
    return z;
  }
};

// ---- vectors -----------------------------------------------------------------------------------------------------------
struct V3 {
  float x, y, z;
};
inline V3 Add(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 Scale(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline V3 Normalized(V3 a) {
  const float l = std::sqrt(Dot(a, a));
  return l > 1e-6f ? Scale(a, 1.0f / l) : a;
}

// SA VrCamera.cpp:4163-4186: base.pos = anchor + heightAxis * seatHeight + seatForwardAxis * (eyeForward +
// seatDistance) + seatRightAxis * seatSide; heightAxis = vehicleUp in a vehicle, forward / right = the LEVEL camera axes
// (rigid axes only for SA's combine). up_m = our car eye up + seat height, fwd_m = our car eye forward + seat forward.
inline V3 SeatEye(V3 seat, V3 vehicle_up, V3 level_fwd, V3 level_right, float up_m, float fwd_m, float side_m) {
  return Add(Add(Add(seat, Scale(Normalized(vehicle_up), up_m)), Scale(level_fwd, fwd_m)), Scale(level_right, side_m));
}

// ---- CAR VIEW (VR menu: 0 LOCKED, 1 GAME CAMERA, 2 LOCKED + TILT) and debug.gta4.vr_car_tilt (-1 menu, 0 level, 1 tilt) --
struct CarView {
  bool locked = true;  // the view yaw is the vehicle's (LOCKED)
  bool tilt = false;   // the view basis is the vehicle's full basis (SA carTilt)
};
inline CarView ResolveCarView(int menu, int tilt_prop) {
  CarView v;
  v.tilt = tilt_prop == -1 ? menu == 2 : tilt_prop == 1;
  v.locked = menu != 1 || v.tilt;  // TILT is the vehicle's basis, its yaw included
  return v;
}
// SA carTilt: base.forward = vehicleForward, base.up = vehicleUp (base.right = -vehicleRight is RW's camera-LEFT),
// orthonormalised here (forward first, then up, right = forward x up: x right, y forward, z up). False: degenerate.
inline bool CarBasis(V3 r, V3 f, V3 u, V3* right, V3* front, V3* up) {
  const float fl = std::sqrt(Dot(f, f));
  if (!(fl > 0.5f)) return false;
  const V3 fn = Scale(f, 1.0f / fl);
  V3 un = Add(u, Scale(fn, -Dot(u, fn)));
  const float ul = std::sqrt(Dot(un, un));
  if (!(ul > 0.5f)) return false;
  un = Scale(un, 1.0f / ul);
  V3 rn = Cross(fn, un);
  if (Dot(rn, r) < 0.0f) return false;  // a left-handed matrix: keep LEVEL
  *right = rn;
  *front = fn;
  *up = un;
  return true;
}
// FP hold restore (camera hook): the stored basis as it was given (LEVEL: up = Z; TILT: the car's) instead of forcing
// up = Z, the right axis normalised (falls back to the level right of the stored forward when degenerate).
inline void HoldBasis(V3 stored_front, V3 stored_up, V3 stored_right, V3* front, V3* up, V3* right) {
  *front = stored_front;
  *up = stored_up;
  const float rl = std::sqrt(Dot(stored_right, stored_right));
  *right = rl > 1e-3f ? Scale(stored_right, 1.0f / rl) : V3{stored_front.y, -stored_front.x, 0.0f};
}
// Roll / pitch of the vehicle in degrees (log): pitch = nose up > 0, roll = right side up > 0.
inline void RollPitchDeg(V3 r, V3 f, float* roll, float* pitch) {
  constexpr float kDeg = 57.2957795f;
  const V3 rn = Normalized(r), fn = Normalized(f);
  *pitch = std::asin(std::clamp(fn.z, -1.0f, 1.0f)) * kDeg;
  *roll = std::asin(std::clamp(rn.z, -1.0f, 1.0f)) * kDeg;
}

}  // namespace gta4_vr_seat
