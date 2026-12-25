// Guest-memory glue of
//  - CAR BODY RIGID (gta4_vr_car_rigid_logic.h, RDR1 VrSeat.h seat hold, follow 0): the player's spine chain held in the
//    vehicle frame in first person, the rest of the upper body carried with it; called from the skeleton post-hook;
//  - KNOCK-DOWN VIEW (gta4_vr_knockdown_logic.h, RDR1 VrCamera.h BODY filter + VrHeadShow.h): while ragdolled the eye
//    sits over the ped at eye height (low-passed), the head is drawn again by the distance rule (gta4_vr::g_view_mode).
// Both default OFF (VR menu keys car_rigid / knock_view, quest/xr/quest_menu.cpp); OFF = no guest write, no state.
#include "gta4_vr_car_rigid.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <cstdlib>

#include <android/log.h>
#include <sys/system_properties.h>

#include "gta4_vr_car_rigid_logic.h"
#include "gta4_vr_knockdown_logic.h"
#include "gta4_vr_player.h"
#include "gta4_vr_view_mode.h"
#include "quest_menu.h"

namespace {

using namespace gta4_quest_vr;

uint32_t L32(const uint8_t* base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, base + a, 4);
  return __builtin_bswap32(v);
}
float LF(const uint8_t* base, uint32_t a) {
  const uint32_t v = L32(base, a);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
void SF(uint8_t* base, uint32_t a, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  v = __builtin_bswap32(v);
  std::memcpy(base + a, &v, 4);
}
bool Ptr(uint32_t p) { return p >= 0x1000u && p < 0xF0000000u; }
int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
uint64_t NowNs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}

// IS_PED_RAGDOLL (sub_825C72C8: *(ped+1800) == 6, gta4_recomp.43.cpp:3734-3737): the only ragdoll test that decides.
bool Ragdoll(const uint8_t* base, uint32_t ped) { return L32(base, ped + 1800) == 6u; }
// the ragdoll phInst active (ped+56 == ped+1796, as gta4_vr_loco.cpp NativeHold reads it) is only evidenced on foot
// (SET_CHAR_HEADING); its value while seated is unknown, so it is LOGGED ONLY (5 s lines: phinst / phinst-only).
bool PhInstActive(const uint8_t* base, uint32_t ped) {
  const uint32_t a56 = L32(base, ped + 56);
  return a56 != 0 && a56 == L32(base, ped + 1796);
}

// both modes cached in atomics, refreshed at ~1 Hz (as ReadIkSettings): debug.gta4.vr_car_rigid /
// debug.gta4.vr_knock_view 0/1/2, when set, win over the VR menu keys car_rigid / knock_view (as debug.gta4.vr_drive);
// unset or out of range = the menu. debug.gta4.vr_car_rigid_jump_cm 10..150 (default 100) = Config::max_jump_m.
int PropMode(const char* name, int max = 2) {
  char text[PROP_VALUE_MAX] = {};
  if (__system_property_get(name, text) <= 0) return -1;
  char* end = nullptr;
  const long v = std::strtol(text, &end, 10);
  return end != text && v >= 0 && v <= max ? int(v) : -1;
}
// C4: CAR BODY RIGID values 3 SPINE + FOLLOW / 4 SPINE + HIPS + FOLLOW = the hold mode 1 / 2 with RDR1's follow 1
// (gta4_vr_car_rigid_logic.h FollowStep). debug.gta4.vr_car_rigid 0..4 as the menu; debug.gta4.vr_car_follow 0..1 (RDR1
// .seat.follow), when set, overrides the follow amount of any hold mode.
int HoldMode(int v) { return v == 3 ? 1 : v == 4 ? 2 : std::clamp(v, 0, 2); }
float FollowOf(int v) { return v >= 3 ? 1.0f : 0.0f; }
struct Modes {
  std::atomic<int64_t> next{0};
  std::atomic<int> rigid{0}, knock{0}, rigid_prop{-1}, knock_prop{-1}, rigid_value{0};
  std::atomic<float> jump_m{1.0f}, follow{0.0f};
  std::atomic<bool> follow_prop{false}, stump_log{false};
};
Modes g_modes;
void RefreshModes() {
  const int64_t now = NowMs();
  int64_t next = g_modes.next.load(std::memory_order_relaxed);
  if (now < next || !g_modes.next.compare_exchange_strong(next, now + 1000, std::memory_order_relaxed)) return;
  const int rp = PropMode("debug.gta4.vr_car_rigid", 4), kp = PropMode("debug.gta4.vr_knock_view");
  g_modes.rigid_prop.store(rp, std::memory_order_relaxed);
  g_modes.knock_prop.store(kp, std::memory_order_relaxed);
  const int rv = rp >= 0 ? rp : std::clamp(quest_xr::menu::Setting("car_rigid", 0), 0, 4);
  g_modes.rigid_value.store(rv, std::memory_order_relaxed);
  g_modes.rigid.store(HoldMode(rv), std::memory_order_relaxed);
  {  // C4: the follow amount (RDR1 .seat.follow), the stump log (debug.gta4.vr_stump_log 1: also with the hold OFF)
    char ft[PROP_VALUE_MAX] = {};
    float follow = FollowOf(rv);
    bool fprop = false;
    if (__system_property_get("debug.gta4.vr_car_follow", ft) > 0) {
      char* end = nullptr;
      const float v = std::strtof(ft, &end);
      if (end != ft && std::isfinite(v)) {
        follow = std::clamp(v, 0.0f, 1.0f);
        fprop = true;
      }
    }
    g_modes.follow.store(follow, std::memory_order_relaxed);
    g_modes.follow_prop.store(fprop, std::memory_order_relaxed);
    char sl[PROP_VALUE_MAX] = {};
    g_modes.stump_log.store(__system_property_get("debug.gta4.vr_stump_log", sl) > 0 && sl[0] == '1',
                            std::memory_order_relaxed);
  }
  g_modes.knock.store(kp >= 0 ? kp : std::clamp(quest_xr::menu::Setting("knock_view", 0), 0, 2), std::memory_order_relaxed);
  char text[PROP_VALUE_MAX] = {};
  float jump_cm = 100.0f;  // the animated torso sways 12 cm median / 24 cm p90 / > 35 cm on ~5 % of driving frames
  if (__system_property_get("debug.gta4.vr_car_rigid_jump_cm", text) > 0) {
    char* end = nullptr;
    const float v = std::strtof(text, &end);
    if (end != text && std::isfinite(v)) jump_cm = std::clamp(v, 10.0f, 150.0f);
  }
  g_modes.jump_m.store(jump_cm * 0.01f, std::memory_order_relaxed);
}

// the seat latch of the camera hook (Gta4VrCarRigidSeat), read by the reference capture.
struct SeatPub {
  std::atomic<uint32_t> vehicle{0};
  std::atomic<uint64_t> serial{0};
  std::atomic<int> state{0};
  std::atomic<float> local[3] = {};
  std::atomic<int64_t> ms{0};
};
SeatPub g_seat_pub;
// C4: the camera hook's eye (world), HMD forward (world) and the eye's forward offset (RDR1 BODY BACK), for the follow
// target and the stump report. Fresh = written within 200 ms.
struct HeadPub {
  std::atomic<float> eye[3] = {}, fwd[3] = {};
  std::atomic<float> eye_back{0.0f};
  std::atomic<int64_t> ms{0};
};
HeadPub g_head_pub;
gta4_vr_rigid::FollowIn ReadHead(int64_t now) {
  gta4_vr_rigid::FollowIn f;
  const int64_t ms = g_head_pub.ms.load(std::memory_order_acquire);
  if (!ms || now - ms > 200 || now < ms) return f;
  f.eye = {g_head_pub.eye[0].load(std::memory_order_relaxed), g_head_pub.eye[1].load(std::memory_order_relaxed),
           g_head_pub.eye[2].load(std::memory_order_relaxed)};
  f.head_fwd = {g_head_pub.fwd[0].load(std::memory_order_relaxed), g_head_pub.fwd[1].load(std::memory_order_relaxed),
                g_head_pub.fwd[2].load(std::memory_order_relaxed)};
  f.eye_back = g_head_pub.eye_back.load(std::memory_order_relaxed);
  f.head_ok = gta4_vr_rigid::Finite(f.eye) && gta4_vr_rigid::Finite(f.head_fwd) && std::isfinite(f.eye_back);
  return f;
}
// C4: the 5 s stump / follow window (the neck joint vs the eye, cm), percentiles at the log.
struct StumpWindow {
  static constexpr int kCap = 1024;
  float horiz[kCap], behind[kCap], below[kCap];
  int n = 0;
  uint32_t front = 0, frames = 0, follow_frames = 0, twist_clamped = 0, lean_clamped = 0;
  float twist_abs_max = 0.0f, lean_max = 0.0f, neck_err_max = 0.0f;
  void Add(const gta4_vr_rigid::FollowReport& r) {
    ++frames;
    if (r.ran) {
      ++follow_frames;
      twist_abs_max = std::max(twist_abs_max, std::fabs(r.twist_deg));
      lean_max = std::max(lean_max, r.lean_deg);
      if (r.neck_err_cm >= 0.0f) neck_err_max = std::max(neck_err_max, r.neck_err_cm);
      twist_clamped += r.twist_clamped;
      lean_clamped += r.lean_clamped;
    }
    if (!r.stump) return;
    if (r.stump_behind_cm < 0.0f) ++front;
    if (n < kCap) {
      horiz[n] = r.stump_horiz_cm;
      behind[n] = r.stump_behind_cm;
      below[n] = r.stump_below_cm;
      ++n;
    }
  }
  static float Pct(float* a, int n, float q) {
    if (n <= 0) return -1.0f;
    std::sort(a, a + n);
    return a[std::clamp(int(q * float(n - 1) + 0.5f), 0, n - 1)];
  }
};
gta4_vr_rigid::SeatHint ReadSeat(uint32_t vehicle, uint64_t serial, int64_t now) {
  gta4_vr_rigid::SeatHint h;
  const int state = g_seat_pub.state.load(std::memory_order_acquire);
  const int64_t ms = g_seat_pub.ms.load(std::memory_order_relaxed);
  if (!vehicle || g_seat_pub.vehicle.load(std::memory_order_relaxed) != vehicle ||
      g_seat_pub.serial.load(std::memory_order_relaxed) != serial || now - ms > 500 || now < ms)
    return h;  // no fresh seat for this vehicle / serial (vr_car_seat 0, another car, stale): kNone
  h.state = state == 2 ? gta4_vr_rigid::SeatState::kFrozen
                       : state == 1 ? gta4_vr_rigid::SeatState::kOpen : gta4_vr_rigid::SeatState::kNone;
  h.local = {g_seat_pub.local[0].load(std::memory_order_relaxed), g_seat_pub.local[1].load(std::memory_order_relaxed),
             g_seat_pub.local[2].load(std::memory_order_relaxed)};
  return h;
}

// ======================================= CAR BODY RIGID =======================================
gta4_vr_rigid::Mat34 LoadMat(const uint8_t* base, uint32_t m) {
  gta4_vr_rigid::Mat34 o;
  o.r = {LF(base, m), LF(base, m + 4), LF(base, m + 8)};
  o.f = {LF(base, m + 16), LF(base, m + 20), LF(base, m + 24)};
  o.u = {LF(base, m + 32), LF(base, m + 36), LF(base, m + 40)};
  o.p = {LF(base, m + 48), LF(base, m + 52), LF(base, m + 56)};
  return o;
}
void StoreMat(uint8_t* base, uint32_t m, const gta4_vr_rigid::Mat34& x) {
  const gta4_vr_rigid::V3 rows[4] = {x.r, x.f, x.u, x.p};
  for (int row = 0; row < 4; ++row) {
    SF(base, m + row * 16, rows[row].x);
    SF(base, m + row * 16 + 4, rows[row].y);
    SF(base, m + row * 16 + 8, rows[row].z);
  }
}

struct RigidStats {
  uint32_t calls = 0, want = 0, applied = 0, refused = 0, writes_off = 0;
  uint32_t capture_refused = 0, ramp_out = 0, phinst = 0, phinst_only = 0;
  const char* last_why = "-";
  float max_hip_cm = 0.0f, max_move_cm = 0.0f;
};

void CarRigid(uint8_t* base, uint32_t skeleton) {
  static gta4_vr_rigid::State st;
  static gta4_vr_rigid::Chain chain;
  static uint32_t chain_data = 0, chain_skeleton = 0;
  static int32_t chain_key[6] = {};
  static RigidStats stats;
  static int64_t last_ms = 0, next_log = 0, next_refuse_log = 0, mount_ms = 0;
  static gta4_vr_rigid::Mat34 g[gta4_vr_rigid::kMaxBones];

  RefreshModes();
  gta4_vr_rigid::Config cfg;
  cfg.mode = g_modes.rigid.load(std::memory_order_relaxed);
  const bool stump_log = g_modes.stump_log.load(std::memory_order_relaxed);  // C4 (default off)
  if (cfg.mode == 0 && st.vehicle == 0 && !st.have_ref && !stump_log) return;  // OFF: the earlier skeleton, nothing read
  cfg.max_jump_m = g_modes.jump_m.load(std::memory_order_relaxed);
  cfg.follow = g_modes.follow.load(std::memory_order_relaxed);
  static StumpWindow stump;
  gta4_vr_rigid::FollowReport frep;
  const gta4_vr_rigid::FollowIn fin = ReadHead(NowMs());

  const int64_t now = NowMs();
  const float dt = last_ms ? float(now - last_ms) * 0.001f : 0.0f;
  last_ms = now;
  ++stats.calls;

  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  Anchor anchor;
  const bool anchored = ped && PlayerAnchor(base, ped, &anchor);
  const bool vehicle = anchored && anchor.vehicle;
  const bool ragdoll = ped && Ragdoll(base, ped);
  if (ped && PhInstActive(base, ped)) {  // logged only
    ++stats.phinst;
    if (!ragdoll) ++stats.phinst_only;
  }
  const float health = ped ? LF(base, ped + 484) : 0.0f;  // GET_CHAR_HEALTH
  const bool fp = g_first_person.load(std::memory_order_relaxed);
  const bool control = g_player_control.load(std::memory_order_relaxed);
  const int kind = g_vehicle_kind.load(std::memory_order_relaxed);

  gta4_vr_rigid::In in;
  in.dt = dt;
  in.vehicle = vehicle ? anchor.entity : 0u;
  in.serial = g_car_reset_serial.load(std::memory_order_relaxed);
  if (vehicle) {
    in.veh.r = {anchor.r[0], anchor.r[1], anchor.r[2]};
    in.veh.f = {anchor.f[0], anchor.f[1], anchor.f[2]};
    in.veh.u = {anchor.u[0], anchor.u[1], anchor.u[2]};
    in.veh.p = {anchor.p[0], anchor.p[1], anchor.p[2]};
  }
  in.cut = !fp || !control || !vehicle || ragdoll || !(health > 0.0f);
  // RDR1 eligibility: the rider / the coach driver (here: the seated driver of a car or a bike; passengers are not held,
  // as in RDR1), not during enter / exit / seat shuffle / drive-by (g_driver_seated && !g_driver_driveby).
  in.want = !in.cut && g_vehicle.load(std::memory_order_relaxed) == anchor.entity &&
            g_is_driver.load(std::memory_order_relaxed) && g_driver_seated.load(std::memory_order_relaxed) &&
            !g_driver_driveby.load(std::memory_order_relaxed) && (kind == kVehCar || kind == kVehBike);
  if (in.want) ++stats.want;
  const uint32_t mounts_before = st.mounts;
  const gta4_vr_rigid::StepOut step = gta4_vr_rigid::Step(st, in, cfg);
  if (st.mounts != mounts_before) mount_ms = now;
  // Apply / store with the mode of this frame (the held mode while ramping out after a switch to OFF).
  gta4_vr_rigid::Config acfg = cfg;
  acfg.mode = step.mode;
  if (cfg.mode == 0 && step.apply) ++stats.ramp_out;

  if (step.capture || step.apply) {
    const uint32_t data = L32(base, skeleton + 4);
    const uint32_t globals = L32(base, skeleton + 20);
    uint32_t table = 0;
    int count = 0;
    if (Ptr(data)) {
      table = L32(base, data + 4);
      uint16_t raw;
      std::memcpy(&raw, base + data + 20, 2);
      count = __builtin_bswap16(raw);
    }
    const char* why = nullptr;
    if (!Ptr(globals) || !Ptr(table) || count < 2 || count > gta4_vr_rigid::kMaxBones) why = "SKELETON";
    int32_t key[6] = {g_ik_index[kIkHead].load(std::memory_order_relaxed),
                      g_ik_index[kIkNeck].load(std::memory_order_relaxed),
                      g_spine_index[0].load(std::memory_order_relaxed), g_spine_index[1].load(std::memory_order_relaxed),
                      g_spine_index[2].load(std::memory_order_relaxed), g_spine_index[3].load(std::memory_order_relaxed)};
    if (!why && (data != chain_data || skeleton != chain_skeleton || std::memcmp(key, chain_key, sizeof key) != 0)) {
      chain_data = data;
      chain_skeleton = skeleton;
      std::memcpy(chain_key, key, sizeof key);
      const auto parent_at = [&](int i) { return int(int32_t(L32(base, table + uint32_t(i) * 4u))); };
      const auto in_chain = [&](int i) { return i == key[1] || i == key[2] || i == key[3] || i == key[4] || i == key[5]; };
      gta4_vr_rigid::BuildChain(count, key[0], key[1], g_ik_index[kIkArm0 + 6].load(std::memory_order_relaxed),
                                g_ik_index[kIkArm0].load(std::memory_order_relaxed), parent_at, in_chain, chain);
      __android_log_print(ANDROID_LOG_WARN, "GTA4Rigid",
                          "car rigid chain: skeleton %08X bones %d head %d neck %d spine %d %d %d %d -> %s n %d "
                          "[%d %d %d %d %d] base parent %d subtree %d (clavicles %d)",
                          skeleton, count, key[0], key[1], key[2], key[3], key[4], key[5], chain.why, chain.n,
                          chain.bone[0], chain.bone[1], chain.bone[2], chain.bone[3], chain.bone[4], chain.base_parent,
                          chain.sub_count, chain.clavicles);
    }
    if (!why && !chain.ok) why = chain.why;
    if (!why) {
      for (int i = 0; i < count; ++i) g[i] = LoadMat(base, globals + uint32_t(i) * 64u);
      if (step.capture) {
        // reference sanity against the frozen seat (else the neck-over-base limits); a refused frame is retried on the
        // next eligible frame (Step keeps asking until a capture succeeds).
        const gta4_vr_rigid::SeatHint seat = ReadSeat(in.vehicle, in.serial, now);
        const gta4_vr_rigid::CaptureReport cr = gta4_vr_rigid::CaptureCheck(chain, g, count, in.veh, seat, cfg);
        const char* cwhy = cr.why;
        if (!cwhy && !gta4_vr_rigid::Capture(st, chain, g, count, in.veh, &cwhy) && !cwhy) cwhy = "CAPTURE";
        if (cwhy) {
          why = cwhy;
          ++stats.capture_refused;
          if (now >= next_refuse_log) {
            next_refuse_log = now + 1000;
            __android_log_print(ANDROID_LOG_WARN, "GTA4Rigid",
                                "car rigid capture refused: %s (retry) | vehicle %08X %.2f s after mount speed %.2f "
                                "m/s | seat %d head-seat %.1f cm | neck-base %.1f %.1f %.1f cm",
                                cwhy, in.vehicle, float(now - mount_ms) * 0.001f, st.speed, int(seat.state),
                                cr.seat_m * 100.0f, cr.neck_base.x * 100.0f, cr.neck_base.y * 100.0f,
                                cr.neck_base.z * 100.0f);
          }
        } else {
          __android_log_print(ANDROID_LOG_WARN, "GTA4Rigid",
                              "car rigid capture: vehicle %08X serial %llu %.2f s after mount (%s) speed %.2f m/s | "
                              "seat %d head-seat %.1f cm | neck-base %.1f %.1f %.1f cm | captures %u refused before %u",
                              in.vehicle, (unsigned long long)in.serial, float(now - mount_ms) * 0.001f,
                              st.ref_fallback ? "3 s fallback" : "calm", st.speed, int(seat.state), cr.seat_m * 100.0f,
                              cr.neck_base.x * 100.0f, cr.neck_base.y * 100.0f, cr.neck_base.z * 100.0f, st.captures,
                              stats.capture_refused);
        }
      }
    }
    // No reference yet and this frame failed (bad chain / bone / vehicle basis): restart the ramp so the first good
    // capture fades in over ramp_s instead of landing at the weight accumulated while the capture kept failing.
    if (why && !st.have_ref) st.weight = 0.0f;
    if (!why && step.apply) {
      const gta4_vr_rigid::ApplyReport rep =
          gta4_vr_rigid::Apply(st, chain, g, count, in.veh, step.weight, acfg, &st, &fin, dt, &frep);
      if (!rep.ok) {
        why = rep.why;
      } else {
        if (acfg.mode >= 2) {
          for (int i = 0; i < count; ++i) StoreMat(base, globals + uint32_t(i) * 64u, g[i]);
        } else {  // mode 1 (also the mode-1 ramp-out)
          for (int k = 0; k < chain.n; ++k)
            StoreMat(base, globals + uint32_t(chain.bone[size_t(k)]) * 64u, g[chain.bone[size_t(k)]]);
          for (int j = 0; j < chain.sub_count; ++j)
            StoreMat(base, globals + uint32_t(chain.sub[size_t(j)]) * 64u, g[chain.sub[size_t(j)]]);
        }
        ++stats.applied;
        stats.max_hip_cm = std::max(stats.max_hip_cm, rep.hip_shift_m * 100.0f);
        stats.max_move_cm = std::max(stats.max_move_cm, rep.chain_move_m * 100.0f);
      }
    }
    if (why) {
      ++stats.refused;
      stats.last_why = why;
    }
  }
  if (stump_log && vehicle && fp && !frep.stump) {  // C4: the native (or refused) pose's neck against the eye
    const uint32_t globals = L32(base, skeleton + 20);
    const int neck = g_ik_index[kIkNeck].load(std::memory_order_relaxed);
    if (Ptr(globals) && neck >= 0 && neck < gta4_vr_rigid::kMaxBones) {
      gta4_vr_rigid::Mat34 v = in.veh;
      if (gta4_vr_rigid::Orthonormalize(v))
        gta4_vr_rigid::StumpReport(LoadMat(base, globals + uint32_t(neck) * 64u).p, fin, v.u, v.f, frep);
    }
  }
  if (vehicle && fp) stump.Add(frep);
  if (now >= next_log && stump.frames) {
    const int sn = stump.n;
    const float h50 = StumpWindow::Pct(stump.horiz, sn, 0.5f), h90 = StumpWindow::Pct(stump.horiz, sn, 0.9f),
                hmax = StumpWindow::Pct(stump.horiz, sn, 1.0f);
    const float b10 = StumpWindow::Pct(stump.behind, sn, 0.1f), bmin = StumpWindow::Pct(stump.behind, sn, 0.0f),
                b50 = StumpWindow::Pct(stump.behind, sn, 0.5f);
    const float d50 = StumpWindow::Pct(stump.below, sn, 0.5f), dmin = StumpWindow::Pct(stump.below, sn, 0.0f);
    __android_log_print(ANDROID_LOG_WARN, "GTA4Rigid",
                        "car rigid stump 5 s: value %d mode %d follow %.2f (%s) frames %u samples %d | neck vs eye cm: "
                        "horiz p50 %.1f p90 %.1f max %.1f | behind p50 %.1f p10 %.1f min %.1f (in front %u) | below "
                        "p50 %.1f min %.1f | follow frames %u twist |max| %.1f deg lean max %.1f deg neck err max %.1f "
                        "cm clamped twist %u lean %u",
                        g_modes.rigid_value.load(std::memory_order_relaxed), cfg.mode, cfg.follow,
                        g_modes.follow_prop.load(std::memory_order_relaxed) ? "prop" : "menu", stump.frames, sn, h50,
                        h90, hmax, b50, b10, bmin, stump.front, d50, dmin, stump.follow_frames, stump.twist_abs_max,
                        stump.lean_max, stump.neck_err_max, stump.twist_clamped, stump.lean_clamped);
    stump = StumpWindow{};
  }
  if (now >= next_log) {
    next_log = now + 5000;
    __android_log_print(ANDROID_LOG_WARN, "GTA4Rigid",
                        "car rigid 5 s: mode %d (%s) calls %u want %u applied %u refused %u (last %s) capture refused "
                        "%u ramp-out %u | weight %.2f ref %d (captures %u fallback %u, mounts %u, cuts %u) speed %.2f "
                        "m/s | max chain move %.1f cm hip shift %.1f cm (jump limit %.0f cm) | vehicle %08X kind %d fp "
                        "%d control %d ragdoll %d phinst %u phinst-only %u",
                        cfg.mode, g_modes.rigid_prop.load(std::memory_order_relaxed) >= 0 ? "prop" : "menu",
                        stats.calls, stats.want, stats.applied, stats.refused, stats.last_why, stats.capture_refused,
                        stats.ramp_out, st.weight, int(st.have_ref), st.captures, st.fallbacks, st.mounts, st.cuts,
                        st.speed, stats.max_move_cm, stats.max_hip_cm, cfg.max_jump_m * 100.0f, in.vehicle, kind,
                        int(fp), int(control), int(ragdoll), stats.phinst, stats.phinst_only);
    stats = RigidStats{};
  }
}

// ======================================= KNOCK-DOWN VIEW =======================================
// sub_82159078 replicated as gta4_vr_loco.cpp HasTask (read-only): node {+4 id, +8 priority bits 28-30, +12 next}.
bool HasTask(const uint8_t* base, uint32_t list, int32_t id) {
  uint32_t node = L32(base, list);
  uint32_t last = Ptr(node) ? (L32(base, node + 8) >> 28) & 7u : 0u;
  for (int guard = 0; Ptr(node) && guard < 64; ++guard) {
    const uint32_t priority = (L32(base, node + 8) >> 28) & 7u;
    if (last < priority && last >= 2) return false;
    last = priority;
    if (int32_t(L32(base, node + 4)) == id) return true;
    node = L32(base, node + 12);
  }
  return false;
}
// IS_CHAR_GETTING_UP (sub_825A3E20, gta4_recomp.41.cpp:67466-67606): tasks 2117, 207, 205, 208, 206.
bool GettingUp(const uint8_t* base, uint32_t ped) {
  const uint32_t tasks = L32(base, ped + 540);
  if (!Ptr(tasks)) return false;
  for (int32_t id : {2117, 207, 205, 208, 206})
    if (HasTask(base, tasks + 736, id)) return true;
  return false;
}

struct KnockGlue {
  gta4_vr_knock::KnockState st;
  gta4_vr_knock::KnockIn in;
  gta4_vr_knock::KnockConfig cfg;
  bool stepped = false;
  int64_t last_ms = 0, next_log = 0;
  uint32_t speed_ped = 0;
  float last_p[3] = {}, speed = 0.0f;
  uint32_t frames = 0, overrides = 0, shown_frames = 0, refused = 0;
  // the phInst clause (logged only), ejection from a vehicle (the same RDR1 episode, logged), first person lost during
  // an episode (the game camera takes over: Gta4VrKnockOff).
  uint32_t phinst = 0, phinst_only = 0, ejections = 0, fp_lost = 0;
  uint32_t last_vehicle = 0, episode_vehicle = 0;
  int64_t last_vehicle_ms = 0, episode_ms = 0;
  uint32_t episode_shown = 0;
};
KnockGlue g_knock;  // camera hook thread only

}  // namespace

void Gta4VrCarRigid(uint8_t* base, uint32_t skeleton) { CarRigid(base, skeleton); }

bool Gta4VrKnockHead(uint8_t* base, uint32_t ped, bool on_foot_anchor, const float raw_head[3], bool raw_ok,
                     const float eye_head[3], const float view_fwd[3], float out_head[3]) {
  KnockGlue& k = g_knock;
  k.stepped = false;
  RefreshModes();
  k.cfg.mode = g_modes.knock.load(std::memory_order_relaxed);
  if (k.cfg.mode == 0) {  // OFF: the earlier eye; the view mode stays 0
    if (k.st.episode || k.st.filter.init) gta4_vr_knock::KnockReset(k.st);
    gta4_vr::g_view_mode.store(0, std::memory_order_relaxed);
    gta4_vr::g_knock_override_ms.store(0, std::memory_order_relaxed);
    return false;
  }
  const int64_t now = NowMs();
  const float dt = k.last_ms ? float(now - k.last_ms) * 0.001f : 0.0f;
  k.last_ms = now;
  gta4_vr_knock::KnockIn& in = k.in;
  in = {};
  in.dt = dt;
  in.now_ns = NowNs();
  const uint32_t m = ped ? L32(base, ped + 32) : 0u;  // CEntity matrix (gta4_vr_player.h Anchor)
  if (Ptr(m)) {
    in.ped = {LF(base, m + 48), LF(base, m + 52), LF(base, m + 56)};
    in.ped_ok = std::isfinite(in.ped.x) && std::isfinite(in.ped.y) && std::isfinite(in.ped.z);
  }
  if (in.ped_ok) {
    const float dx = in.ped.x - k.last_p[0], dy = in.ped.y - k.last_p[1];
    const float d = std::sqrt(dx * dx + dy * dy);
    if (k.speed_ped != ped || d > 10.0f) {
      k.speed = 1e9f;  // unknown until the next frame
    } else if (dt > 1e-4f) {
      k.speed = d / dt;
    }
    k.speed_ped = ped;
    k.last_p[0] = in.ped.x;
    k.last_p[1] = in.ped.y;
    k.last_p[2] = in.ped.z;
  }
  in.ped_speed = k.speed;
  in.ragdoll = ped && Ragdoll(base, ped);
  if (ped && PhInstActive(base, ped)) {  // logged only
    ++k.phinst;
    if (!in.ragdoll) ++k.phinst_only;
  }
  in.getting_up = ped && GettingUp(base, ped);
  // the player's vehicle (GET_CAR_CHAR_IS_USING, cheats tick): an episode that starts within 1 s of it is an EJECTION
  // (thrown through the windshield / off the bike / out of the car); the same RDR1 episode, only logged apart
  const uint32_t veh_now = g_vehicle.load(std::memory_order_relaxed);
  if (veh_now) {
    k.last_vehicle = veh_now;
    k.last_vehicle_ms = now;
  }
  const uint32_t episodes_before = k.st.episodes;
  const bool episode_before = k.st.episode;
  in.on_foot = on_foot_anchor && g_on_foot.load(std::memory_order_relaxed);
  in.head_ok = raw_ok && std::isfinite(raw_head[0] + raw_head[1] + raw_head[2]);
  in.head = {raw_head[0], raw_head[1], raw_head[2]};
  in.head_ns = in.now_ns;
  in.eye_head = {eye_head[0], eye_head[1], eye_head[2]};
  in.view_fwd = {view_fwd[0], view_fwd[1], view_fwd[2]};
  const gta4_vr_knock::KnockOut o = gta4_vr_knock::KnockStep(k.st, in, k.cfg);
  k.stepped = true;
  ++k.frames;
  if (in.ragdoll && !in.ped_ok) ++k.refused;
  if (k.st.episodes != episodes_before) {
    const bool ejected = k.last_vehicle_ms && now - k.last_vehicle_ms <= 1000;
    if (ejected) ++k.ejections;
    k.episode_vehicle = ejected ? k.last_vehicle : 0u;
    k.episode_ms = now;
    k.episode_shown = 0;
    __android_log_print(ANDROID_LOG_WARN, "GTA4Knock",
                        "knock episode %u start: %s (vehicle %08X, %lld ms ago) | mode %d ped speed %.1f m/s "
                        "getting up %d phinst %d | ejections %u",
                        k.st.episodes, ejected ? "EJECTED from a vehicle" : "knocked down on foot", k.last_vehicle,
                        (long long)(k.last_vehicle_ms ? now - k.last_vehicle_ms : -1), k.cfg.mode,
                        k.speed < 1e8f ? k.speed : -1.0f, int(in.getting_up), int(ped && PhInstActive(base, ped)),
                        k.ejections);
  } else if (episode_before && !k.st.episode) {
    __android_log_print(ANDROID_LOG_WARN, "GTA4Knock",
                        "knock episode %u end: %s %.2f s, head shown %u frames, grace bridges %u (ped ok %d)",
                        k.st.episodes, k.episode_vehicle ? "ejection" : "knock-down",
                        float(now - k.episode_ms) * 0.001f, k.episode_shown, k.st.graces, int(in.ped_ok));
  }
  const bool knock_override = o.override_head && std::isfinite(o.head.x + o.head.y + o.head.z);
  gta4_vr::g_knock_override_ms.store(knock_override ? now : 0, std::memory_order_relaxed);  // VR bug 1: arm release
  if (!knock_override) return false;
  ++k.overrides;
  out_head[0] = o.head.x;
  out_head[1] = o.head.y;
  out_head[2] = o.head.z;
  return true;
}

void Gta4VrKnockView(const float eye[3], bool eye_ok) {
  KnockGlue& k = g_knock;
  if (!k.stepped || k.cfg.mode == 0) {
    gta4_vr::g_view_mode.store(0, std::memory_order_relaxed);
    return;
  }
  const int view = gta4_vr_knock::KnockView(k.st, k.in, eye, eye_ok, k.cfg);
  gta4_vr::g_view_mode.store(view, std::memory_order_relaxed);
  if (view) {
    ++k.shown_frames;
    if (k.st.episode) ++k.episode_shown;
  }
  const int64_t now = NowMs();
  if (now >= k.next_log) {
    k.next_log = now + 5000;
    __android_log_print(ANDROID_LOG_WARN, "GTA4Knock",
                        "knock view 5 s: mode %d (%s) frames %u eye overridden %u head shown %u refused %u | episode %d "
                        "(episodes %u ejections %u graces %u fp lost %u) recovering %d eye height %.2f m (calibrated "
                        "%d) | head show d %.0f cm max %.0f shows %llu hides %llu guards %llu band %llu stale %llu | "
                        "ragdoll %d getting up %d phinst %u phinst-only %u",
                        k.cfg.mode, g_modes.knock_prop.load(std::memory_order_relaxed) >= 0 ? "prop" : "menu", k.frames,
                        k.overrides, k.shown_frames, k.refused, int(k.st.episode), k.st.episodes, k.ejections,
                        k.st.graces, k.fp_lost, int(k.st.filter.recovering), k.st.eye.Value(k.cfg.eye),
                        int(k.st.eye.calibrated), k.st.show.last_m * 100.0f, k.st.show.max_m * 100.0f,
                        (unsigned long long)k.st.show.shows, (unsigned long long)k.st.show.hides,
                        (unsigned long long)k.st.show.inside_guards, (unsigned long long)k.st.show.band_hides,
                        (unsigned long long)k.st.show.stale_hides, int(k.in.ragdoll), int(k.in.getting_up), k.phinst,
                        k.phinst_only);
    k.frames = k.overrides = k.shown_frames = k.refused = k.phinst = k.phinst_only = 0;
  }
}

void Gta4VrCarRigidHead(const float eye[3], const float fwd[3], float eye_back, bool ok) {
  if (!ok || (g_modes.rigid.load(std::memory_order_relaxed) == 0 && !g_modes.stump_log.load(std::memory_order_relaxed)))
    return;  // nothing reads it (a stale publish is refused by ReadHead's 200 ms age)
  for (int i = 0; i < 3; ++i) {
    g_head_pub.eye[i].store(eye[i], std::memory_order_relaxed);
    g_head_pub.fwd[i].store(fwd[i], std::memory_order_relaxed);
  }
  g_head_pub.eye_back.store(eye_back, std::memory_order_relaxed);
  g_head_pub.ms.store(NowMs(), std::memory_order_release);
}

void Gta4VrCarRigidSeat(uint32_t vehicle, uint64_t serial, int state, const float local[3]) {
  if (g_modes.rigid.load(std::memory_order_relaxed) == 0 && g_seat_pub.state.load(std::memory_order_relaxed) == 0)
    return;  // OFF: nothing published (a stale publish is refused by the reader's 500 ms age / vehicle / serial test)
  for (int i = 0; i < 3; ++i) g_seat_pub.local[i].store(local[i], std::memory_order_relaxed);
  g_seat_pub.vehicle.store(vehicle, std::memory_order_relaxed);
  g_seat_pub.serial.store(serial, std::memory_order_relaxed);
  g_seat_pub.ms.store(NowMs(), std::memory_order_relaxed);
  g_seat_pub.state.store(std::clamp(state, 0, 2), std::memory_order_release);
}

void Gta4VrKnockOff() {
  KnockGlue& k = g_knock;
  if (k.st.episode) ++k.fp_lost;  // the game camera takes over mid-episode (no first person: control / view lost)
  k.stepped = false;
  if (k.st.episode || k.st.filter.init) gta4_vr_knock::KnockReset(k.st);
  gta4_vr::g_view_mode.store(0, std::memory_order_relaxed);
  gta4_vr::g_knock_override_ms.store(0, std::memory_order_relaxed);
}
