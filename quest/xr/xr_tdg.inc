// TDG (turn diagnosis): the exports of quest/xr/quest_turn_diag.h. Included by quest_xr.cpp in namespace quest_xr
// (outside the anonymous namespace), after xr_dtrace_exports.inc. Logic and the
// line: quest/xr/xr_tdg_logic.h. debug.gta4.tdg 0 = off (read once a second by the camera hook; unset = on).

namespace {
std::atomic<bool> g_tdg_on{true};
std::atomic<uint32_t> g_tdg_cls{quest_tdg::kStill};
std::array<std::array<std::atomic<uint64_t>, quest_tdg::kCtrCount>, quest_tdg::kClsCount> g_tdg_c{};
std::array<std::array<std::atomic<uint64_t>, quest_tdg::kMxCount>, quest_tdg::kClsCount> g_tdg_mx{};

int TdgReadKgslBusy() {
  FILE* f = std::fopen("/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage", "r");
  if (!f) return -1;
  int v = -1;
  if (std::fscanf(f, "%d", &v) != 1) v = -1;
  std::fclose(f);
  return v;
}
}  // namespace

bool TdgOn() { return g_tdg_on.load(std::memory_order_relaxed); }

namespace {
std::atomic<int64_t> g_water_seen_ms{0};
std::atomic<bool> g_water_reported{false};
int64_t TdgNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
}  // namespace

void WaterFrameSeen(bool has_water) {
  if (!g_water_reported.load(std::memory_order_relaxed)) g_water_reported.store(true, std::memory_order_relaxed);
  if (has_water) g_water_seen_ms.store(TdgNowMs(), std::memory_order_relaxed);
}

bool WaterSeenRecently() {
  if (!g_water_reported.load(std::memory_order_relaxed)) return true;
  return TdgNowMs() - g_water_seen_ms.load(std::memory_order_relaxed) < 500;
}

void TdgAdd(uint32_t ctr, uint64_t n) {
  if (!g_tdg_on.load(std::memory_order_relaxed) || ctr >= quest_tdg::kCtrCount) return;
  const uint32_t cls = g_tdg_cls.load(std::memory_order_relaxed);
  g_tdg_c[cls < quest_tdg::kClsCount ? cls : 0][ctr].fetch_add(n, std::memory_order_relaxed);
}

void TdgMax(uint32_t mx, uint64_t v) {
  if (!g_tdg_on.load(std::memory_order_relaxed) || mx >= quest_tdg::kMxCount) return;
  const uint32_t cls = g_tdg_cls.load(std::memory_order_relaxed);
  auto& a = g_tdg_mx[cls < quest_tdg::kClsCount ? cls : 0][mx];
  uint64_t cur = a.load(std::memory_order_relaxed);
  while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {
  }
}

void TdgPresent() {
  if (!g_tdg_on.load(std::memory_order_relaxed)) return;
  static thread_local int64_t last_us = 0;
  const int64_t now = std::chrono::duration_cast<std::chrono::microseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  const int64_t d = last_us ? now - last_us : 0;
  last_us = now;
  if (d <= 0 || d > 1000000) return;  // the first Present, or a pause (menu / load): not a frame
  TdgAdd(quest_tdg::kPresents, 1);
  TdgAdd(quest_tdg::kPresentUs, uint64_t(d));
  TdgMax(quest_tdg::kMaxPresentUs, uint64_t(d));
}

void TdgCameraFrame(const TdgCamIn& in) {
  using namespace quest_tdg;
  // (camera hook thread only: plain statics)
  static int64_t last_us = 0, next_prop_us = 0, next_gpu_us = 0, window_start_us = 0;
  static float prev_hmd = NAN, prev_view = NAN, prev_cam = NAN, prev_ped = NAN;
  static uint64_t window = 0;
  const int64_t now = std::chrono::duration_cast<std::chrono::microseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  if (now >= next_prop_us) {
    next_prop_us = now + 1000000;
    char text[PROP_VALUE_MAX] = {};
    const bool on = !(__system_property_get("debug.gta4.tdg", text) > 0 && std::atoi(text) == 0);
    if (on != g_tdg_on.load(std::memory_order_relaxed)) {
      g_tdg_on.store(on, std::memory_order_relaxed);
      window_start_us = 0;  // a fresh window after a switch
    }
  }
  if (!g_tdg_on.load(std::memory_order_relaxed)) {
    last_us = 0;
    return;
  }
  const int64_t dt = last_us ? now - last_us : 0;
  last_us = now;
  const float hmd = in.hmd_valid ? HmdYaw(in.hmd_q) : NAN;
  ClassifyIn ci;
  ci.turn_delta_rad = in.turn_delta_rad;
  ci.left_mag = in.left_mag;
  ci.head_yaw_dps = (dt > 0 && dt < 200000 && std::isfinite(hmd) && std::isfinite(prev_hmd))
                        ? float(double(YawDeltaMdeg(hmd, prev_hmd)) / 1000.0 / (double(dt) * 1e-6))
                        : 0.0f;
  const Cls cls = Classify(ci);
  g_tdg_cls.store(cls, std::memory_order_relaxed);
  if (dt > 0 && dt < 1000000) {
    TdgAdd(kCamFrames, 1);
    TdgAdd(kCamUs, uint64_t(dt));
    TdgMax(kMaxCamUs, uint64_t(dt));
    TdgAdd(kViewMdeg, YawDeltaMdeg(in.view_yaw, prev_view));
    TdgAdd(kGameCamMdeg, YawDeltaMdeg(in.game_cam_yaw, prev_cam));
    TdgAdd(kHeadMdeg, YawDeltaMdeg(hmd, prev_hmd));
    TdgAdd(kPedMdeg, YawDeltaMdeg(in.ped_heading, prev_ped));
    if (in.on_foot) TdgAdd(kOnFoot, 1);
    if (in.in_vehicle) TdgAdd(kInCar, 1);
  }
  prev_hmd = hmd;
  prev_view = in.view_yaw;
  prev_cam = in.game_cam_yaw;
  prev_ped = in.ped_heading;
  if (now >= next_gpu_us) {
    next_gpu_us = now + 500000;
    const int busy = TdgReadKgslBusy();
    if (busy >= 0) {
      TdgAdd(kGpuBusySum, uint64_t(busy));
      TdgAdd(kGpuBusyN, 1);
    }
  }
  if (!window_start_us) {
    window_start_us = now;
    for (auto& c : g_tdg_c)
      for (auto& v : c) v.store(0, std::memory_order_relaxed);
    for (auto& c : g_tdg_mx)
      for (auto& v : c) v.store(0, std::memory_order_relaxed);
    return;
  }
  if (now - window_start_us < 5000000) return;
  window_start_us = now;
  Counts c{};
  Maxes m{};
  uint64_t cam_total = 0;
  for (uint32_t k = 0; k < kClsCount; ++k) {
    for (uint32_t j = 0; j < kCtrCount; ++j) c[k][j] = g_tdg_c[k][j].exchange(0, std::memory_order_relaxed);
    for (uint32_t j = 0; j < kMxCount; ++j) m[k][j] = g_tdg_mx[k][j].exchange(0, std::memory_order_relaxed);
    cam_total += c[k][kCamFrames];
  }
  ++window;
  for (uint32_t k = 0; k < kClsCount; ++k) {
    const std::string line = ClassLine(window, k, c, m, cam_total);
    if (!line.empty()) __android_log_write(ANDROID_LOG_WARN, kTag, line.c_str());
  }
  __android_log_write(ANDROID_LOG_WARN, kTag, PoseLine(window, in.view_yaw, in.game_cam_yaw).c_str());
}

// WATER REFL WARP (quest/water/water_warp.inc): the VR menu row WATER REFL TURN (water_turn2) or the props, re-read
// every 500 ms (the recorder calls it once per frame).
int WaterWarpMode() {
  static thread_local int64_t next_ms = 0;
  static thread_local int cached = 0;
  const int64_t now = TdgNowMs();
  if (now < next_ms) return cached;
  next_ms = now + 500;
  bool on = gta4_vr_reflturn::WarpFromRow(menu::Setting(gta4_vr_reflturn::kMenuKey, gta4_vr_reflturn::kRowDefault));
  char text[PROP_VALUE_MAX] = {};
  if (__system_property_get("debug.gta4.water_warp", text) > 0) on = std::atoi(text) != 0;
  // the texture's orientation: the water shader's (u mirrored, quest_water_warp::kShaderFlip) unless the prop is set
  const bool flip_set = __system_property_get("debug.gta4.water_warp_flip", text) > 0;
  const uint32_t flip = quest_water_warp::FlipFromProp(flip_set, flip_set ? std::atoi(text) : 0);
  cached = (on ? 1 : 0) | int(flip << 8);
  return cached;
}
