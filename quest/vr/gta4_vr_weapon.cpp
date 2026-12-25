// WEAPON AIM: the guest glue of gta4_vr_weapon_aim.h.
//  - pre-hooks of the three fire-type functions the fire dispatcher sub_8226F428 calls with r6 / r7 = its own copies of
//    the shot start / end (G11:13400-13482): sub_8226EFD8 (1 instant hit), sub_8226D9B8 (2), sub_8226DA80 (3 projectile).
//    WEAPON AIM RDR1 + the player's own firearm: start = the muzzle (the game's locator 3 under the weapon object matrix,
//    sub_8226A0E0), end = muzzle + barrel * L (DecideShot). Everything else: the game's function only.
//  - Gta4VrWeaponMeasureBore: the barrel axis of the held weapon measured from the weapon update hook (sub_823270D0 in
//    gta4_vr_ik.cpp), published for step 6's auto placement (the gun leads, the hand follows).
//  - Gta4VrWeaponFrame: called from the camera hook every frame: the settings (500 ms), the cameras for the log, the 5 s
//    summary.
// GAME (the default) and debug.gta4.vr_weapon_log unset: each fire hook is two relaxed atomic loads, then the game's
// function (no guest call, no guest write); the settings are re-read by the camera hook (Gta4VrWeaponFrame, 500 ms).
// C2 follow-ups + C9 (docs C2 "follow-up", C9; all under WEAPON AIM RDR1, nothing in GAME):
//  - the rocket leaves the muzzle: the sub_8236DE70 pre-hook gives the rocket of the player's RPG a copy of the matrix
//    whose position is the muzzle (gta4_vr_weapon_aim.h RocketFromMuzzle);
//  - NO AUTO AIM: ped+564 bit 0x100 (DISABLE_PLAYER_LOCKON) while a firearm / throwable is in the hand (NoAimStep);
//  - THROWABLES like RDR1 (gta4_vr_throw.h): the XR-rate right-hand tape + release brain (XR thread, quest_vr_input_hooks.h
//    hands_local), the throw input (LT -> LT + RT -> LT) + the RT gate (the game's pad read, hooks pad), the launch plan (camera hook) and the launch
//    (the sub_8226DA80 pre-hook: end = start + the VR velocity). The hooks are installed only while WEAPON AIM RDR1.
// WPN FIRE (gta4_vr_fire_logic.h; docs "WPN FIRE), both ON by default like RDR1:
//  - FIRE AIM (VR menu FIRE AIM OFF / HELD / TRIGGER, debug.gta4.vr_fire_aim 0/1/2 wins): RDR1's force aim
//    (VrHolsters.h:2209-2237) as GTA IV's SET_PLAYER_FORCED_AIM bit (ped+580 0x10000000, sub_825B65C8), set by the camera
//    hook while a firearm is in a VR hand (WEAPON AIM RDR1, on foot, first person, control): the gun is up, RT fires at
//    once instead of after the raise;
//  - SEMI-AUTO (VR menu SEMI-AUTO OFF / ON, debug.gta4.vr_fire_semi 0/1 wins): the game's pad read (quest_vr_input_hooks.h
//    pad, after the throw gate) gives a semi-automatic weapon RT from the press edge to its shot, then 0 until the
//    trigger is re-armed (RDR1: one shot per press); automatics keep the physical trigger. The shot events come from the
//    shot pre-hooks (ShotPre, the player's shots, any WEAPON AIM);
//  - debug.gta4.vr_fire_test "<presses>,<hold ms>,<gap ms>" (unattended): the pad hook drives the physical RT with that
//    sequence once per new value, then logs "WPN fire test done ...";
//  - one line every 5 s (tag GTA4VR) "WPN fire: ..." (gta4_vr_fire_logic.h FormatLine) while anything happened.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include <sys/system_properties.h>

#include <android/log.h>

#include <rex/runtime.h>  // C2 follow-up: the rocket's matrix copy (SystemHeapAlloc, once)

#include "gta4_init.h"
#include "gta4_vr_fire_logic.h"
#include "gta4_vr_player.h"
#include "gta4_vr_throw.h"
#include "gta4_vr_weapon.h"
#include "quest_hud_aim.h"  // VR-FIXW P.4: the game's reticle / scope widgets under our VR aim
#include "quest_menu.h"
#include "quest_test_prop.h"
#include "quest_vr_input_hooks.h"

namespace {
namespace W = gta4_vr_weapon;
namespace T = gta4_vr_throw;
namespace FR = gta4_vr_fire;

constexpr uint32_t kGuestLimit = 0xF0000000u;
bool GuestPtr(uint32_t p) { return p != 0 && p < kGuestLimit; }
uint32_t Be32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}
float BeF(const uint8_t* p) {
  const uint32_t u = Be32(p);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
void StoreBeF(uint8_t* p, float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  u = __builtin_bswap32(u);
  std::memcpy(p, &u, 4);
}
void StoreBe32(uint8_t* p, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(p, &v, 4);
}
W::V3 LoadV3(const uint8_t* p) { return {BeF(p), BeF(p + 4), BeF(p + 8)}; }
void StoreV3(uint8_t* p, W::V3 v) {  // x y z; the w lane stays what the slot held
  StoreBeF(p, v.x);
  StoreBeF(p + 4, v.y);
  StoreBeF(p + 8, v.z);
}
W::Frame LoadFrame(const uint8_t* m) { return {LoadV3(m), LoadV3(m + 16), LoadV3(m + 32), LoadV3(m + 48)}; }
int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
int64_t SteadyNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
T::V3 TV(W::V3 v) { return {v.x, v.y, v.z}; }
W::V3 WV(T::V3 v) { return {v.x, v.y, v.z}; }

// ---- C9 THROWABLES: shared state (gta4_vr_throw.h) ----
std::mutex g_throw_cfg_mu;
T::Config g_throw_cfg;     // under g_throw_cfg_mu (Refresh writes, the XR / pad hooks copy)
T::FakeCfg g_fake;         // debug.gta4.vr_throw_fake, under g_throw_cfg_mu
bool g_fake_on = false;
std::atomic<bool> g_throw_on{true};
std::atomic<int64_t> g_armed_until_ms{0};  // camera hook: a throwable in the hand (RDR1, on foot, first person)
std::atomic<int64_t> g_tape_ms{0};         // XR hook: the last hand sample
std::atomic<bool> g_brain_reset{true};     // Refresh -> XR hook: drop a hold carried over a GAME stretch
std::atomic<uint32_t> g_input_seq{0};      // XR hook -> pad hook: the throw input of a release (T::InputSeq)
std::atomic<int64_t> g_input_ms{0};
thread_local uint32_t g_throw_task = 0;    // sub_82687A78 (the 1018 throw task) -> ThrowPre, same thread: task+76 = type
std::atomic<uint32_t> g_gated_reads{0};
struct Pending {
  bool active = false, planned = false;
  T::Release rel;
  int64_t pub_ns = 0;  // steady ns of the publication (staleness)
  T::Plan plan;
};
std::mutex g_rel_mu;
Pending g_pending;  // under g_rel_mu
float g_learned_native = 0.f;  // main thread (fire hook): the last native throw speed
void ThrowHandsLocal(int64_t t_ns, const float (*p)[3], const float (*q)[4], const bool* valid, const float* trig,
                     const quest_xr::HeadPose& head);
void ThrowPad(quest_xr::PadState* pad);
void ThrowFrame(uint8_t* base, int mode, int log, bool first_person, const float* basis9);
void FireFrame(uint8_t* base, bool first_person);  // WPN FIRE: FIRE AIM + the gate's weapon class + the 5 s line
void PadHook(quest_xr::PadState* pad);  // ThrowPad, then FirePad
const quest_xr::VrInputHooks kThrowHooks = {ThrowHandsLocal, PadHook};
const quest_xr::VrInputHooks kFireHooks = {nullptr, PadHook};  // WEAPON AIM GAME: only the SEMI-AUTO gate / the test
const quest_xr::VrInputHooks* g_hooks_installed = nullptr;     // Refresh only

// ---- WPN FIRE: shared state (gta4_vr_fire_logic.h) ----
std::atomic<int> g_fire_aim_mode{FR::kAimHeld};   // Refresh
std::atomic<bool> g_fire_semi{true};              // Refresh
std::atomic<int> g_fire_cls{FR::kClassNone};      // camera hook -> pad hook: the class of the firearm in the VR hand
std::atomic<int64_t> g_fire_cls_ms{0};
std::atomic<int64_t> g_fire_press_ms{0};          // pad hook -> camera hook: the last physical press edge (TRIGGER aim)
std::mutex g_shot_mu;                             // the shot pre-hooks (any thread)
FR::ShotEvents g_shot_events;
std::atomic<uint32_t> g_shot_seq{0};
std::atomic<int64_t> g_shot_event_ms{0};
std::mutex g_gate_mu;                             // the pad hook's gate + its 5 s window (the camera hook takes it)
FR::Gate g_gate;
FR::GateStats g_gate_window;
std::atomic<uint32_t> g_test_gen{0};              // Refresh -> pad hook: a new debug.gta4.vr_fire_test value
std::mutex g_test_cfg_mu;
FR::TestSeq g_test_cfg;                           // under g_test_cfg_mu
char g_test_text[PROP_VALUE_MAX] = {};            // under g_test_cfg_mu
std::atomic<bool> g_test_running{false};
void NoteShot(int64_t now) {
  std::lock_guard<std::mutex> lock(g_shot_mu);
  if (!g_shot_events.Note(now)) return;
  g_shot_event_ms.store(g_shot_events.last_event_ms, std::memory_order_relaxed);
  g_shot_seq.store(g_shot_events.seq, std::memory_order_release);
}

// ---- settings (Refresh: any thread, at most every 500 ms) ----
std::atomic<int64_t> g_next_refresh{0};
std::mutex g_cfg_mu;
int8_t g_barrel_override[W::kTypes] = {};  // debug.gta4.vr_arm_aim_axes (barrel), under g_cfg_mu

std::atomic<bool> g_scope_shot{true};  // debug.gta4.vr_scope_shot: 0 = a sniper shoots along the barrel's own line

int old_src = -1;
void Refresh() {
  const int64_t now = NowMs();
  int64_t next = g_next_refresh.load(std::memory_order_relaxed);
  if (now < next || !g_next_refresh.compare_exchange_strong(next, now + 500, std::memory_order_relaxed)) return;
  char text[PROP_VALUE_MAX] = {};
  if (__system_property_get("debug.gta4.vr_weapon_aim", text) <= 0) text[0] = 0;
  const int row = quest_xr::menu::Setting("weapon_aim", W::kGame);
  const W::ModeResolved r = W::ResolveMode(text, row);
  char log_text[PROP_VALUE_MAX] = {};
  const int log = __system_property_get("debug.gta4.vr_weapon_log", log_text) > 0 ? std::atoi(log_text) : 0;
  char scope_shot[PROP_VALUE_MAX] = {};
  g_scope_shot.store(!(__system_property_get("debug.gta4.vr_scope_shot", scope_shot) > 0 && scope_shot[0] == '0'),
                     std::memory_order_relaxed);
  char axes[PROP_VALUE_MAX] = {};
  if (__system_property_get("debug.gta4.vr_arm_aim_axes", axes) <= 0) axes[0] = 0;
  {
    std::lock_guard<std::mutex> lock(g_cfg_mu);
    W::ParseBarrelAxes(axes, g_barrel_override);
  }
  // C9 THROWABLES: debug.gta4.vr_throw (0 = the game's own throw), vr_throw_gain (THROW POWER, 1.0 = 100 %),
  // vr_throw_minspeed (MIN SWING m/s), vr_throw_aimed (0 = a slow release throws nothing), vr_throw_fake (the synthetic
  // swing "<peak m/s>[,<pitch deg>[,<period s>]]", unattended tests only), vr_throw_seq (the throw input's phases
  // "<aim>,<fire>,<tail>" ms, T::ParseSeq).
  {
    const auto prop = [](const char* name, char* out) {
      if (__system_property_get(name, out) <= 0) out[0] = 0;
      return out[0] != 0;
    };
    char t_on[PROP_VALUE_MAX], t_gain[PROP_VALUE_MAX], t_min[PROP_VALUE_MAX], t_aim[PROP_VALUE_MAX],
        t_fake[PROP_VALUE_MAX], t_seq[PROP_VALUE_MAX];
    T::Config c;
    if (prop("debug.gta4.vr_throw_seq", t_seq)) T::ParseSeq(t_seq, &c);
    if (prop("debug.gta4.vr_throw", t_on)) c.on = std::atoi(t_on) != 0;
    if (prop("debug.gta4.vr_throw_gain", t_gain)) {
      const float g = std::strtof(t_gain, nullptr);
      if (std::isfinite(g) && g >= .3f && g <= 5.f) c.gain = g;
    }
    if (prop("debug.gta4.vr_throw_minspeed", t_min)) {
      const float m = std::strtof(t_min, nullptr);
      if (std::isfinite(m) && m >= .5f && m <= 6.f) c.min_speed = m;
    }
    if (prop("debug.gta4.vr_throw_aimed", t_aim)) c.aimed = std::atoi(t_aim) != 0;
    T::FakeCfg f;
    // a vr_throw_fake left set before this launch (a killed check) is ignored until it changes (quest_test_prop.h
    // LaunchBaseline): it replaced the player's right hand and threw every few seconds.
    bool fake = false;
    {
      static std::mutex base_mu;
      static quest_test_prop::LaunchBaseline base;
      std::lock_guard<std::mutex> lock(base_mu);
      const std::string v = base.Filter(prop("debug.gta4.vr_throw_fake", t_fake) ? t_fake : "");
      if (base.IgnoredNow())
        __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon",
                            "baseline: vr_throw_fake '%s' was set before this launch - ignored (set a NEW value to act)",
                            base.Base().c_str());
      std::snprintf(t_fake, sizeof t_fake, "%s", v.c_str());
      fake = !v.empty() && T::ParseFake(t_fake, &f);
    }
    bool changed;
    {
      std::lock_guard<std::mutex> lock(g_throw_cfg_mu);
      changed = c.on != g_throw_cfg.on || c.gain != g_throw_cfg.gain || c.min_speed != g_throw_cfg.min_speed ||
                c.aimed != g_throw_cfg.aimed || fake != g_fake_on || f.peak != g_fake.peak ||
                c.seq_aim_ms != g_throw_cfg.seq_aim_ms || c.seq_fire_ms != g_throw_cfg.seq_fire_ms ||
                c.seq_tail_ms != g_throw_cfg.seq_tail_ms;
      g_throw_cfg = c;
      g_fake = f;
      g_fake_on = fake;
    }
    g_throw_on.store(c.on, std::memory_order_relaxed);
    if (changed)
      __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon",
                          "throw settings: on %d power %.2f (x%.2f) min swing %.2f m/s aimed %d fake %s input %lld,%lld,%lld ms",
                          int(c.on), c.gain, T::GainFactor(c), c.min_speed, int(c.aimed), fake ? t_fake : "off",
                          (long long)c.seq_aim_ms, (long long)c.seq_fire_ms, (long long)c.seq_tail_ms);
  }
  // VR-FIXW P.4 (quest/xr/quest_hud_aim.h): RDR1's two levers - 1 keeps the game's reticle / scope overlay under our aim.
  {
    char kr[PROP_VALUE_MAX], ks[PROP_VALUE_MAX];
    if (__system_property_get("debug.gta4.vr_native_reticle", kr) <= 0) kr[0] = 0;
    if (__system_property_get("debug.gta4.vr_native_scope", ks) <= 0) ks[0] = 0;
    const bool keep_r = quest_hud_aim::LeverKeep(kr), keep_s = quest_hud_aim::LeverKeep(ks);
    const bool old_r = quest_hud_aim::g_keep_reticle.exchange(keep_r, std::memory_order_relaxed);
    const bool old_s = quest_hud_aim::g_keep_scope.exchange(keep_s, std::memory_order_relaxed);
    static bool logged = false;
    if (!logged || old_r != keep_r || old_s != keep_s)
      __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon",
                          "hudaim levers: game reticle %s (vr_native_reticle '%s'), game scope overlay %s "
                          "(vr_native_scope '%s') while WEAPON AIM RDR1 holds a firearm / throwable",
                          keep_r ? "KEPT" : "HIDDEN", kr, keep_s ? "KEPT" : "HIDDEN", ks);
    logged = true;
  }
  // WPN FIRE: FIRE AIM / SEMI-AUTO (menu rows, a set prop wins) and the unattended test sequence (a new value starts it).
  bool test_new = false;
  {
    char fa[PROP_VALUE_MAX], fs[PROP_VALUE_MAX], ft[PROP_VALUE_MAX];
    if (__system_property_get("debug.gta4.vr_fire_aim", fa) <= 0) fa[0] = 0;
    if (__system_property_get("debug.gta4.vr_fire_semi", fs) <= 0) fs[0] = 0;
    if (__system_property_get("debug.gta4.vr_fire_test", ft) <= 0) ft[0] = 0;
    const int aim_row = quest_xr::menu::Setting("fire_aim", FR::kAimHeld);
    const int semi_row = quest_xr::menu::Setting("semi_auto", 1);
    const int aim = FR::ResolveAim(fa, aim_row);
    const bool semi = FR::ResolveSemi(fs, semi_row);
    const int old_aim = g_fire_aim_mode.exchange(aim, std::memory_order_relaxed);
    const bool old_semi = g_fire_semi.exchange(semi, std::memory_order_relaxed);
    static bool logged = false;
    if (!logged || old_aim != aim || old_semi != semi)
      __android_log_print(ANDROID_LOG_WARN, "GTA4VR",
                          "WPN fire settings: FIRE AIM %s (menu %d, prop '%s') SEMI-AUTO %s (menu %d, prop '%s')",
                          FR::AimModeName(aim), aim_row, fa, semi ? "ON" : "OFF", semi_row, fs);
    logged = true;
    // the test: a launch value is ignored until it changes (quest_test_prop.h); a new non-empty value starts one run
    static quest_test_prop::LaunchBaseline base;
    static std::string last;
    const std::string v = base.Filter(ft);
    if (base.IgnoredNow())
      __android_log_print(ANDROID_LOG_WARN, "GTA4VR",
                          "baseline: vr_fire_test '%s' was set before this launch - ignored (set a NEW value to act)",
                          base.Base().c_str());
    if (v != last) {
      last = v;
      FR::TestSeq t;
      if (!v.empty() && FR::ParseTest(v.c_str(), &t)) {
        {
          std::lock_guard<std::mutex> lock(g_test_cfg_mu);
          g_test_cfg = t;
          std::snprintf(g_test_text, sizeof g_test_text, "%s", v.c_str());
        }
        g_test_gen.fetch_add(1, std::memory_order_release);
        test_new = true;
      } else if (!v.empty()) {
        __android_log_print(ANDROID_LOG_WARN, "GTA4VR",
                            "WPN fire test '%s' refused: want <presses 1..50>,<hold ms 20..3000>,<gap ms 20..5000>",
                            v.c_str());
      }
    }
  }
  const int old_mode = W::g_mode.exchange(r.mode, std::memory_order_relaxed);
  const int old_log = W::g_log.exchange(log, std::memory_order_relaxed);
  // C9: the XR-side hooks only while WEAPON AIM RDR1 (GAME: nothing new on the XR thread). WPN FIRE: the pad hook also
  // while SEMI-AUTO is on or a test runs (GAME: kFireHooks, no XR-thread hook).
  {
    const bool fire_pad = g_fire_semi.load(std::memory_order_relaxed) || test_new ||
                          g_test_running.load(std::memory_order_relaxed);
    const quest_xr::VrInputHooks* want = r.mode == W::kRdr1 ? &kThrowHooks : fire_pad ? &kFireHooks : nullptr;
    if (r.mode != old_mode && r.mode == W::kRdr1) g_brain_reset.store(true, std::memory_order_release);
    if (want != g_hooks_installed || old_src == -1) {
      quest_xr::SetVrInputHooks(want);
      g_hooks_installed = want;
    }
  }
  if (old_mode != r.mode || old_log != log || old_src != r.src)
    __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon",
                        "weapon aim: VR menu WEAPON AIM %d, prop '%s' -> %s from %s; log %d (hot: re-read every 500 ms)",
                        row, text, W::ModeName(r.mode),
                        r.src == W::kSrcProp ? "prop" : r.src == W::kSrcMenu ? "menu" : "default", log);
  old_src = r.src;
}

// ---- the muzzle: the game's own locator 3 under a matrix (sub_8226A0E0(&out, CWeapon, matrix, 3)) ----
// `out` 320 bytes below the caller's r1 (below the 224-byte dead frame of sub_823270D0, whose out-matrix slot wfollow
// still reads after this call), the callee frame 512 bytes below; lr = the game's return address of its own call in
// sub_8226A7F0. In a pre-hook nothing of the game lives below r1 yet. ctx restored as it was.
bool Muzzle(PPCContext& ctx, uint8_t* base, uint32_t cweapon, uint32_t mtx, W::V3* out) {
  const PPCContext saved = ctx;
  const uint32_t buf = (saved.r1.u32 - 320u) & ~0xFu;
  ctx.r1.u32 = (saved.r1.u32 - 512u) & ~0xFu;
  ctx.r3.u64 = buf;
  ctx.r4.u64 = cweapon;
  ctx.r5.u64 = mtx;
  ctx.r6.u64 = uint64_t(W::kMuzzleLocator);
  ctx.lr = W::kRetMuzzle;
  sub_8226A0E0(ctx, base);
  const uint32_t ret = ctx.r3.u32;
  *out = LoadV3(base + buf);
  ctx = saved;
  return ret == buf && W::Finite(*out);
}

// ---- stats / log ----
std::mutex g_stats_mu;
W::Stats g_stats;
T::Stats g_tstats;          // C9, under g_stats_mu
W::NoAimStats g_nstats;     // C2 follow-up NO AUTO AIM, under g_stats_mu
W::AxisLatch g_latch;
uint32_t g_shot_n = 0;
int64_t g_line_window = 0;
int g_line_used = 0;
int64_t g_next_sum = 0;

void PublishAxis(int type, int axis) {  // under g_stats_mu
  const int pub = W::AxisMeasure(g_latch, type, axis);
  if (type >= 0 && type < W::kTypes) W::g_auto_axis[type].store(pub, std::memory_order_relaxed);
}

// ---- C2 follow-up: the rocket from the muzzle (the sub_8236DE70 pre-hook takes this token, same thread) ----
struct RocketToken {
  bool active = false;
  uint32_t ped = 0, mtx = 0;
  W::V3 muzzle;
  W::HandRay hand;  // WPN: the VR hand's ray at the shot (the independent spawn check)
  int type = -1;
};
// WPN: the aim ray of the hand that holds the weapon, from the VR hands of the last camera frame (game world; the
// controller pose, independent of the weapon object).
// `grip` (optional): that hand's grip point as published, before the two-hand bend.
W::HandRay ShootHandRay(W::V3* grip = nullptr) {
  gta4_quest_vr::VrHands h;
  {
    std::lock_guard<std::mutex> lock(gta4_quest_vr::g_hands_mutex);
    h = gta4_quest_vr::g_hands;
  }
  const int sh = W::g_shoot_hand.load(std::memory_order_relaxed);
  if (sh < 0) return W::HandRay{};  // WPN P3: the thrown pistol flies - no hand holds it (REFUSED)
  const int i = sh == 0 ? 0 : 1;
  const auto v = [](const float* p) { return W::V3{p[0], p[1], p[2]}; };
  W::HandRay r = W::HandRayFrom(h.valid[i], v(h.pos[i]), v(h.y[i]), v(h.z[i]));
  if (grip) *grip = r.pos;
  if (i == 1) {  // WPN P4: the two-hand grip turns the right hand's barrel (the bend of the earlier version)
    W::BendPub b;
    {
      std::lock_guard<std::mutex> lock(W::g_bend_mu);
      b = W::g_bend;
    }
    const int64_t now = NowMs();
    bool bent = false;
    if (b.on && now >= b.ms && now - b.ms <= W::kBendFreshMs) 
      r = b.calibrated ? W::BendRayAbout(r, b.from, b.pivot, b.to, &bent) : W::BendRay(r, b.to, &bent);
    if (bent) W::g_bent_shots.fetch_add(1, std::memory_order_relaxed);
  }
  return r;
}
// The sniper scope's sight line in the game world: the last shown pair's line (LOCAL, relative to the grip) on the
// holding hand's grip and this frame's LOCAL -> world basis.
std::mutex g_basis_mu;
float g_basis[9] = {};
int64_t g_basis_ms = 0;
W::SightRay ScopeSightRay(const W::HandRay& hand, W::V3 grip) {
  W::SightRay r;
  quest_xr::ScopeSight s;
  if (!hand.ok || !g_scope_shot.load(std::memory_order_relaxed) || !quest_xr::ReadScopeSight(&s, 150)) return r;
  if ((s.hand == 0 ? 0 : 1) != (W::g_shoot_hand.load(std::memory_order_relaxed) == 0 ? 0 : 1)) return r;
  float b[9];
  {
    std::lock_guard<std::mutex> lock(g_basis_mu);
    if (!g_basis_ms || NowMs() - g_basis_ms > 250) return r;
    std::memcpy(b, g_basis, sizeof b);
  }
  const auto world = [&](const float* v) {
    return W::V3{b[0], b[1], b[2]} * v[0] + W::V3{b[3], b[4], b[5]} * v[1] + W::V3{b[6], b[7], b[8]} * -v[2];
  };
  r.dir = world(s.dir);
  r.eye = grip + world(s.eye_from_grip);
  r.ok = W::Finite(r.dir) && W::Finite(r.eye);
  return r;
}
thread_local RocketToken g_rocket;
// A shot along the scope line: the game's scatter of it is undone (sub_8226ACC8 below). Set by ShotPre, cleared when the
// fire function returns.
struct ScopeShotToken {
  bool active = false;
  uint32_t cweapon = 0, ped = 0;
};
thread_local ScopeShotToken t_scope_shot;
std::atomic<uint32_t> g_rocket_buf{0};
uint32_t RocketBuffer() {  // 64 bytes of guest memory (16-aligned: lvx128 masks the address), allocated once
  uint32_t b = g_rocket_buf.load(std::memory_order_acquire);
  if (b) return b;
  static std::mutex mu;
  std::lock_guard<std::mutex> lock(mu);
  b = g_rocket_buf.load(std::memory_order_relaxed);
  if (b) return b;
  rex::Runtime* rt = rex::Runtime::instance();
  if (!rt || !rt->memory()) return 0;
  b = rt->memory()->SystemHeapAlloc(64, 16);
  if (b && (b & 15u)) b = 0;  // never: the allocator honours the alignment
  g_rocket_buf.store(b, std::memory_order_release);
  return b;
}

// ---- C9: the player's throw launch (fire type 3 of a throwable; gta4_vr_throw.h DecideLaunch) ----
// Returns false when the fired weapon is not a throwable (the firearm path follows).
bool ThrowPre(uint8_t* base, int mode, int log, bool player, int type, uint32_t info, uint32_t ps, uint32_t pe) {
  const uint32_t flags = Be32(base + info + W::kInfoFlags);
  if (W::Firearm(type) || !T::ThrowableType(type, flags)) return false;
  const int proj = int32_t(Be32(base + info + W::kInfoProjType));
  const int kind = int32_t(Be32(base + W::InfoAddr(proj > 0 ? proj : type) + W::kInfoProjKind));
  T::Config c;
  {
    std::lock_guard<std::mutex> lock(g_throw_cfg_mu);
    c = g_throw_cfg;
  }
  T::LaunchIn in;
  in.rdr1 = mode == W::kRdr1;
  in.player = player;
  in.throwable = true;
  in.kind = kind;
  in.start = TV(LoadV3(base + ps));
  in.end = TV(LoadV3(base + pe));
  in.now_ns = SteadyNs();
  in.learned = g_learned_native;
  in.info_speed = BeF(base + info + T::kInfoThrowSpeed);  // sub_82685B10: lfs f1,24(info)
  if (GuestPtr(g_throw_task)) in.task_type = int32_t(Be32(base + g_throw_task + T::kTask1018Type));
  int64_t pub_ns = 0;
  {
    std::lock_guard<std::mutex> lock(g_rel_mu);
    in.pending = g_pending.active;
    if (in.pending) {
      in.plan = g_pending.plan;
      in.plan.seq = g_pending.rel.seq;
      in.plan.ns = g_pending.pub_ns;
      if (!g_pending.planned) {
        in.plan.valid = false;
        in.plan.verdict = g_pending.rel.verdict;
      }
      pub_ns = g_pending.pub_ns;
    }
    if (player && in.pending && mode == W::kRdr1) g_pending.active = false;  // this launch is that release's
  }
  const T::LaunchOut o = T::DecideLaunch(in, c);
  if (player && T::Len(o.v_game) > 1.f && std::isfinite(T::Len(o.v_game))) g_learned_native = T::Len(o.v_game);
  if (o.why == T::kLOk) StoreV3(base + pe, WV(o.end));
  uint32_t n;
  {
    std::lock_guard<std::mutex> lock(g_stats_mu);
    ++g_tstats.launches;
    if (o.why == T::kLOk) ++g_tstats.overridden;
    else ++g_tstats.why[o.why];
    n = g_tstats.launches;
  }
  if (player && (mode == W::kRdr1 || log > 0)) {
    char text[600];
    const int64_t delay_ms = pub_ns ? (in.now_ns - pub_ns) / 1000000 : -1;
    T::FormatLaunch(text, sizeof text, n, type, kind, o, in.plan, delay_ms);
    __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon", "%s (mode %s flags 0x%x proj %d)", text, W::ModeName(mode),
                        flags, proj);
  }
  return true;
}

bool ShotPre(PPCContext& ctx, uint8_t* base, int fire_fn) {
  {  // WPN P3: the player's last shot (the holsters' toss guard), whatever WEAPON AIM is
    const uint32_t pp = gta4_quest_vr::PedPointer(base, gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed));
    if (pp && ctx.r4.u32 == pp) {
      const int64_t now = NowMs();
      W::g_last_shot_ms.store(now, std::memory_order_relaxed);
      NoteShot(now);  // WPN FIRE: the shot events of the SEMI-AUTO gate / the delay line
    }
  }
  const int mode = W::g_mode.load(std::memory_order_relaxed);
  const int log = W::g_log.load(std::memory_order_relaxed);
  if (mode != W::kRdr1 && log <= 0) return false;
  using namespace gta4_quest_vr;
  const uint32_t cweapon = ctx.r3.u32, ped_arg = ctx.r4.u32, ps = ctx.r6.u32, pe = ctx.r7.u32;
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  W::ShotIn in;
  in.mode = mode;
  in.player = GuestPtr(ped) && ped_arg == ped && GuestPtr(cweapon) && GuestPtr(ps) && GuestPtr(pe);
  if (!in.player) {
    std::lock_guard<std::mutex> lock(g_stats_mu);
    ++g_stats.calls;
    ++g_stats.why[W::kNotPlayer];
    return false;
  }
  in.type = int32_t(Be32(base + cweapon + W::kWeaponType));
  const uint32_t info = W::InfoAddr(in.type);
  in.fire = int32_t(Be32(base + info + W::kInfoFireType));
  // C9: the player's throwable (fire type 3): the VR throw launch, not the firearm path.
  if (fire_fn == W::kFireProjectile && in.fire == W::kFireProjectile && ThrowPre(base, mode, log, true, in.type, info, ps, pe))
    return false;
  if (in.fire != fire_fn) in.fire = 0;  // the dispatcher picked this function by info+8: a mismatch is refused
  in.range = BeF(base + info + W::kInfoRange);
  const uint32_t obj = Be32(base + ped + W::kPedWeaponObject);
  in.object = GuestPtr(obj) && Be32(base + obj + W::kObjOwner) == ped;
  in.match = in.object && Be32(base + obj + W::kObjWeapon) == cweapon;
  const uint32_t mtx = in.object ? Be32(base + obj + W::kObjMatrix) : 0;
  in.matrix = GuestPtr(mtx);
  if (in.matrix) in.w = LoadFrame(base + mtx);
  in.game_start = LoadV3(base + ps);
  in.game_end = LoadV3(base + pe);
  if (in.match && in.matrix && W::Firearm(in.type)) in.muzzle_ok = Muzzle(ctx, base, cweapon, mtx, &in.muzzle);
  if (in.type >= 0 && in.type < W::kTypes) {
    std::lock_guard<std::mutex> lock(g_cfg_mu);
    in.barrel_override = g_barrel_override[in.type];
  }
  const W::ShotOut o = W::DecideShot(in);
  // WPN: never from the centre - the muzzle path only on the VR hand's ray, else the hand ray, else no shot.
  W::V3 grip;
  const W::HandRay hand = ShootHandRay(&grip);
  W::CentreOut c = W::NeverCentre(in, o, hand);
  const W::SightOut sight = W::AimThroughScope(in, ScopeSightRay(hand, grip), hand.pos, c);
  if (sight.used) t_scope_shot = {true, cweapon, ped};
  if (c.src == W::kSrcMuzzle || c.src == W::kSrcHandRay) {  // the dispatcher's own copies: the function starts there
    StoreV3(base + ps, c.start);
    StoreV3(base + pe, c.end);
  }
  // C2 follow-up: the rocket spawns at the muzzle (sub_8226DA80's r5 = the matrix sub_8236DE70 spawns it at); WPN: or at
  // the hand ray's start.
  if (fire_fn == W::kFireProjectile && (c.src == W::kSrcMuzzle || c.src == W::kSrcHandRay) && W::Finite(c.start)) {
    g_rocket.active = true;
    g_rocket.ped = ped;
    g_rocket.mtx = ctx.r5.u32;
    g_rocket.muzzle = c.start;
    g_rocket.hand = hand;
    g_rocket.type = in.type;
  }
  // The log (every player shot is counted; lines rate-limited).
  W::ShotLog s;
  s.mode = mode;
  s.type = in.type;
  s.fire = fire_fn;
  s.why = o.why;
  s.game_start = in.game_start;
  const W::V3 gd = in.game_end - in.game_start;
  s.game_len = W::Len(gd);
  s.game_dir = s.game_len > 1e-6f ? gd * (1.f / s.game_len) : W::V3{};
  s.measured = in.muzzle_ok && in.matrix && W::Rigid(in.w);
  if (s.measured) {
    s.muzzle = in.muzzle;
    W::Bore b;
    s.bore_why = W::BoreFromLocal(W::LocalOf(in.w, in.muzzle), &b);
    s.axis = in.barrel_override ? in.barrel_override : b.axis;
    s.along = b.along;
    s.off = b.off;
    s.barrel = W::AxisDir(in.w, s.axis);
  }
  if (o.why == W::kOk) {
    s.out_start = o.start;
    s.out_dir = o.dir;
    s.out_len = o.len;
  }
  {
    std::lock_guard<std::mutex> lock(W::g_cam_mu);
    const int64_t now = NowMs();
    if (W::g_cam.valid && now - W::g_cam.ms < 250) {
      s.cam_ok = s.eye_ok = true;
      s.cam_pos = W::g_cam.game_pos;
      s.cam_fwd = W::g_cam.game_fwd;
      s.eye_pos = W::g_cam.eye_pos;
      s.eye_fwd = W::g_cam.eye_fwd;
    }
  }
  bool line = false;
  {
    std::lock_guard<std::mutex> lock(g_stats_mu);
    ++g_stats.calls;
    ++g_stats.player;
    if (fire_fn >= 1 && fire_fn <= 3) ++g_stats.fire[fire_fn];
    if (o.why == W::kOk) ++g_stats.override_n;
    else ++g_stats.why[o.why];
    if (s.measured && s.axis) {
      g_stats.d_start_cm_max = std::max(g_stats.d_start_cm_max, W::Len(in.game_start - in.muzzle) * 100.f);
      const float a = W::AngleDeg(s.game_dir, s.barrel);
      if (a >= 0.f) g_stats.d_dir_deg_max = std::max(g_stats.d_dir_deg_max, a);
    }
    if (s.measured && s.bore_why == W::kBoreOk && !in.barrel_override && W::Firearm(in.type))
      PublishAxis(in.type, s.axis);
    s.n = ++g_shot_n;
    line = W::ShotLineAllowed(NowMs(), &g_line_window, &g_line_used);
  }
  if (line) {
    char text[900];
    W::FormatShot(text, sizeof text, s);
    __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon", "%s", text);
  }
  // WPN: the independent check (the shot as the game gets it vs the VR hand's ray from g_hands, vs the game camera)
  if (W::OurShot(in) || log > 0) {
    const W::V3 start = c.src == W::kSrcMuzzle || c.src == W::kSrcHandRay ? c.start : in.game_start;
    const W::V3 dir = c.src == W::kSrcMuzzle || c.src == W::kSrcHandRay ? c.dir : s.game_dir;
    const W::Chk k = W::CheckShot(hand, s.cam_ok, s.cam_pos, s.cam_fwd, start, dir);
    uint32_t i;
    {
      std::lock_guard<std::mutex> lock(W::g_chk_mu);
      W::ChkNote(W::g_chk, c.src, k, c.muzzle_off_hand);
      i = W::g_chk.n;
    }
    if (line) {
      char text[400];
      W::FormatChk(text, sizeof text, i, c.src == W::kSrcRefused ? "shot(refused)" : "shot", in.type, c.src, k, start, dir);
      char scope[96] = "";
      if (sight.deg >= 0.f)
        std::snprintf(scope, sizeof scope, " | scope line %s: barrel off by %.1f cm %.2f deg", sight.used ? "USED" : "REFUSED",
                      sight.cm, sight.deg);
      __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon", "%s%s%s", text, c.muzzle_off_hand ? " (muzzle was off the hand)" : "",
                          scope);
    }
  }
  return c.src == W::kSrcRefused;
}

}  // namespace

// The barrel axis of the player's held weapon, from the weapon update hook (gta4_vr_ik.cpp sub_823270D0, main thread,
// after the game's function): only while WEAPON AIM RDR1, at most every 250 ms. obj = the player's weapon object.
void Gta4VrWeaponMeasureBore(PPCContext& ctx, uint8_t* base, uint32_t ped, uint32_t obj) {
  if (W::g_mode.load(std::memory_order_relaxed) != W::kRdr1) return;
  static int64_t next = 0;
  const int64_t now = NowMs();
  if (now < next) return;
  next = now + 250;
  if (!GuestPtr(ped) || !GuestPtr(obj) || Be32(base + obj + W::kObjOwner) != ped) return;
  const uint32_t cweapon = Be32(base + obj + W::kObjWeapon);
  const uint32_t mtx = Be32(base + obj + W::kObjMatrix);
  if (!GuestPtr(cweapon) || !GuestPtr(mtx)) return;
  const int type = int32_t(Be32(base + cweapon + W::kWeaponType));
  if (!W::Firearm(type)) return;
  const W::Frame w = LoadFrame(base + mtx);
  if (!W::Rigid(w)) return;
  W::V3 muzzle;
  if (!Muzzle(ctx, base, cweapon, mtx, &muzzle)) return;
  W::Bore b;
  const int why = W::BoreFromLocal(W::LocalOf(w, muzzle), &b);
  if (why == W::kBoreOk && type >= 0 && type < W::kTypes) {  // The bore line of the support hand
    const W::V3 l = W::LocalOf(w, muzzle);
    std::lock_guard<std::mutex> lock(W::g_muzzle_mu);
    W::g_muzzle[type].ok = true;
    W::g_muzzle[type].p[0] = l.x;
    W::g_muzzle[type].p[1] = l.y;
    W::g_muzzle[type].p[2] = l.z;
  }
  std::lock_guard<std::mutex> lock(g_stats_mu);
  const int before = type < W::kTypes ? W::g_auto_axis[type].load(std::memory_order_relaxed) : 0;
  PublishAxis(type, why == W::kBoreOk ? b.axis : 0);
  const int after = type < W::kTypes ? W::g_auto_axis[type].load(std::memory_order_relaxed) : 0;
  if (after != before)
    __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon",
                        "bore w %d axis %s (muzzle local %.3f %.3f %.3f m, along %.1f off %.1f cm, %s)", type,
                        W::AxisName(after), W::LocalOf(w, muzzle).x, W::LocalOf(w, muzzle).y, W::LocalOf(w, muzzle).z,
                        b.along * 100.f, b.off * 100.f, why == W::kBoreOk ? "ok" : "refused");
}

// The camera hook (gta4_vr_camera.cpp sub_8223C288), every frame before it restores the game's vectors: vr = the frame's
// vectors as we wrote them (the VR eye), game = the game's own (its aim camera). Both 64 bytes: right, front, up, pos.
// basis9 = the LOCAL -> world basis of this frame (right, up, front; OpenXR x, y, -z), first_person = the VR camera.
void Gta4VrWeaponFrame(uint8_t* base, const uint8_t* vr, const uint8_t* game, bool first_person, const float* basis9) {
  if (basis9) {
    std::lock_guard<std::mutex> lock(g_basis_mu);
    std::memcpy(g_basis, basis9, sizeof g_basis);
    g_basis_ms = NowMs();
  }
  Refresh();
  const int mode = W::g_mode.load(std::memory_order_relaxed);
  const int log = W::g_log.load(std::memory_order_relaxed);
  ThrowFrame(base, mode, log, first_person, basis9);  // C9 + NO AUTO AIM (GAME, no log, nothing owned: returns at once)
  FireFrame(base, first_person);                     // WPN FIRE (any WEAPON AIM: FIRE AIM itself wants RDR1)
  {  // VR-FIXW P.4: the hidden / kept game reticle + scope widgets, every 5 s while anything counted (any WEAPON AIM)
    static int64_t next_line = 0;
    const int64_t t = NowMs();
    if (t >= next_line) {
      next_line = t + 5000;
      const quest_hud_aim::Snapshot s = quest_hud_aim::TakeSnapshot();
      if (s.Any()) {
        char line[300];
        quest_hud_aim::FormatLine(line, sizeof line, s);
        __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon", "%s", line);
      }
    }
  }
  if (mode != W::kRdr1 && log <= 0) return;
  const int64_t now = NowMs();
  {
    std::lock_guard<std::mutex> lock(W::g_cam_mu);
    W::g_cam.valid = true;
    W::g_cam.ms = now;
    W::g_cam.eye_fwd = LoadV3(vr + 16);
    W::g_cam.eye_pos = LoadV3(vr + 48);
    W::g_cam.game_fwd = LoadV3(game + 16);
    W::g_cam.game_pos = LoadV3(game + 48);
  }
  char text[600] = {}, ttext[600] = {}, ntext[300] = {};
  {
    std::lock_guard<std::mutex> lock(g_stats_mu);
    if (now < g_next_sum) return;
    g_next_sum = now + 5000;
    if (g_stats.calls) W::FormatStats(text, sizeof text, g_stats, mode);
    g_stats = W::Stats{};
    T::Stats& ts = g_tstats;
    ts.gated_reads = g_gated_reads.exchange(0, std::memory_order_relaxed);
    uint32_t rel = 0;
    for (uint32_t v : ts.verdict) rel += v;
    if (rel || ts.launches || ts.expired || ts.gated_reads) T::FormatStats(ttext, sizeof ttext, ts);
    ts = T::Stats{};
    if (g_nstats.want || g_nstats.target_frames || g_nstats.set || g_nstats.cleared)
      W::FormatNoAim(ntext, sizeof ntext, g_nstats, mode);
    g_nstats = W::NoAimStats{};
  }
  if (text[0]) __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon", "%s", text);
  {
    W::ChkStats cs;
    {
      std::lock_guard<std::mutex> lock(W::g_chk_mu);
      cs = W::g_chk;
      W::g_chk = W::ChkStats{};
    }
    if (cs.n || cs.rockets) {
      char ctext[400];
      W::FormatChkStats(ctext, sizeof ctext, cs);
      __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon", "%s", ctext);
    }
  }
  if (ttext[0]) __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon", "%s", ttext);
  if (ntext[0]) __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon", "%s", ntext);
}

// The pre-hooks (strong symbols over the generated weak aliases; the only callers are sub_8226F428's switch).
extern "C" void sub_8226EFD8(PPCContext& ctx, uint8_t* base) {
  if (ShotPre(ctx, base, W::kFireInstant)) {  // WPN: refused (no VR hand pose) - no shot, never the camera ray
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_8226EFD8(ctx, base);
  t_scope_shot.active = false;
}
extern "C" void sub_8226D9B8(PPCContext& ctx, uint8_t* base) {
  if (ShotPre(ctx, base, W::kFireType2)) {  // WPN: refused (no VR hand pose) - no shot, never the camera ray
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_8226D9B8(ctx, base);
  t_scope_shot.active = false;
}
// sub_8226ACC8(r3 CWeapon, r4 ped, r5 start, r6 end): both functions above scatter their own copy of the shot's end with it,
// AFTER the pre-hook: end += a random direction across the ray * the weapon's spread * the length, always at the full
// radius, so a shot aimed at the centre never lands there. For a shot along the scope line the end is put back (RDR1's
// forced barrel aim: spread 0). The function still runs: the game's random sequence stays as it is.
extern "C" void sub_8226ACC8(PPCContext& ctx, uint8_t* base) {
  const uint32_t start = ctx.r5.u32, end = ctx.r6.u32;
  const bool undo = t_scope_shot.active && ctx.r3.u32 == t_scope_shot.cweapon && ctx.r4.u32 == t_scope_shot.ped &&
                    GuestPtr(start) && GuestPtr(end);
  if (!undo) [[likely]] {
    __imp__sub_8226ACC8(ctx, base);
    return;
  }
  uint8_t kept[16];
  std::memcpy(kept, base + end, sizeof kept);
  const W::V3 from = LoadV3(base + start), aimed = LoadV3(base + end);
  __imp__sub_8226ACC8(ctx, base);
  const W::V3 moved = LoadV3(base + end);
  std::memcpy(base + end, kept, sizeof kept);
  __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon", "scope shot: the game's scatter of %.2f deg undone",
                      W::AngleDeg(moved - from, aimed - from));
}
extern "C" void sub_8226DA80(PPCContext& ctx, uint8_t* base) {
  if (ShotPre(ctx, base, W::kFireProjectile)) {  // WPN: refused (no VR hand pose) - no rocket, never from the camera
    ctx.r3.u64 = 0;
    g_rocket.active = false;
    return;
  }
  __imp__sub_8226DA80(ctx, base);
  g_rocket.active = false;  // one projectile per fire call; never carried to another
}
// C2 follow-up: sub_8226DA80 -> sub_8236DE70(r3 ped, r4 projectile type, r5 matrix, r6 start, r7 end, ...) spawns the
// projectile at the matrix position (G21:16662 loc_8236DFC4). For the player's rocket (token set by ShotPre under WEAPON
// AIM RDR1) it gets a copy whose position is the muzzle; the matrix itself (the weapon object's / the caller's) and the
// muzzle effects (sub_8226C308, locator 3 under the original) stay untouched. Other callers: the game's function only.
extern "C" void sub_8236DE70(PPCContext& ctx, uint8_t* base) {
  RocketToken& t = g_rocket;
  if (t.active && ctx.r3.u32 == t.ped && ctx.r5.u32 == t.mtx && GuestPtr(t.mtx)) [[unlikely]] {
    t.active = false;
    const W::V3 game_pos = LoadV3(base + t.mtx + 48);
    const uint32_t buf = RocketBuffer();
    const bool ok = buf && W::RocketMoveOk(game_pos, t.muzzle);
    __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon",
                        "rocket spawn %s: game %.2f %.2f %.2f -> muzzle %.2f %.2f %.2f (%.1f cm)%s",
                        ok ? "MUZZLE" : "refused", game_pos.x, game_pos.y, game_pos.z, t.muzzle.x, t.muzzle.y,
                        t.muzzle.z, W::Len(t.muzzle - game_pos) * 100.f, buf ? "" : " (no guest buffer)");
    if (ok) {
      std::memcpy(base + buf, base + t.mtx, 64);
      StoreV3(base + buf + 48, t.muzzle);
      ctx.r5.u64 = buf;
    }
    // WPN: the independent spawn check: the matrix position the game now spawns the rocket at, its flight direction
    // (end - start, the game's own rule for kind 3) vs the VR hand's ray at the shot and vs the game camera.
    const W::V3 spawn = LoadV3(base + ctx.r5.u32 + 48);
    W::V3 dir = LoadV3(base + ctx.r7.u32) - LoadV3(base + ctx.r6.u32);
    if (W::Len(dir) > 1e-6f) dir = dir * (1.f / W::Len(dir));
    W::CamSnap cam;
    {
      std::lock_guard<std::mutex> lock(W::g_cam_mu);
      cam = W::g_cam;
    }
    const W::Chk k = W::CheckShot(t.hand, cam.valid && NowMs() - cam.ms < 250, cam.game_pos, cam.game_fwd, spawn, dir);
    uint32_t i;
    {
      std::lock_guard<std::mutex> lock(W::g_chk_mu);
      ++W::g_chk.rockets;
      i = W::g_chk.rockets;
    }
    char text[400];
    W::FormatChk(text, sizeof text, i, "rocket-spawn", t.type, ok ? W::kSrcMuzzle : W::kSrcGameShot, k, spawn, dir);
    __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon", "%s", text);
  }
  __imp__sub_8236DE70(ctx, base);
}

// C9 observers (read-only): the player's throw task 1039 (ProcessPed sub_82686860, r3 task / r4 ped; state task+20, type
// task+52: 4 = the drop, 1 / 2 = a throw) - every state / type change of the player's task is logged under WEAPON AIM
// RDR1 or vr_weapon_log > 0; the throw task 1018 (ProcessPed sub_82687A78, type task+76) hands its task to ThrowPre.
extern "C" void sub_82686860(PPCContext& ctx, uint8_t* base) {
  const uint32_t task = ctx.r3.u32, ped_arg = ctx.r4.u32;
  const int mode = W::g_mode.load(std::memory_order_relaxed);
  const bool watch = (mode == W::kRdr1 || W::g_log.load(std::memory_order_relaxed) > 0) && GuestPtr(task) &&
                     ped_arg == gta4_quest_vr::PedPointer(base, gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed));
  const int s0 = watch ? int32_t(Be32(base + task + T::kTask1039State)) : 0;
  const int t0 = watch ? int32_t(Be32(base + task + T::kTask1039Type)) : 0;
  __imp__sub_82686860(ctx, base);
  if (!watch) return;
  static std::atomic<uint32_t> last_task{0};
  const int s1 = int32_t(Be32(base + task + T::kTask1039State)), t1 = int32_t(Be32(base + task + T::kTask1039Type));
  const bool fresh = last_task.exchange(task, std::memory_order_relaxed) != task;
  if (!fresh && s1 == s0 && t1 == t0) return;
  {
    std::lock_guard<std::mutex> lock(g_stats_mu);
    if (s1 == 5 && s0 != 5) ++g_tstats.task_end[T::TaskEndIndex(t1)];
  }
  __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon", "throw task 1039 0x%08x%s state %d -> %d (%s) type %d -> %d (%s)",
                      task, fresh ? " new" : "", s0, s1, T::Task1039StateName(s1), t0, t1, T::TaskTypeName(t1));
}
extern "C" void sub_82687A78(PPCContext& ctx, uint8_t* base) {
  const uint32_t prev = g_throw_task;
  g_throw_task = ctx.r3.u32;
  __imp__sub_82687A78(ctx, base);
  g_throw_task = prev;
}

namespace {
// ---- C9: the XR thread (quest_vr_input_hooks.h hands_local, every XR frame while WEAPON AIM RDR1) ----
T::Brain g_brain;
int64_t g_fake_t0 = 0;
void ThrowHandsLocal(int64_t t_ns, const float (*p)[3], const float (*q)[4], const bool* valid, const float* trig,
                     const quest_xr::HeadPose& head) {
  const int64_t now = NowMs();
  g_tape_ms.store(now, std::memory_order_relaxed);
  {  // Both grips for the holsters' release estimate (W::g_hand_tape)
    W::HandTapeEntry e;
    e.ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count());
    for (int h = 0; h < 2; ++h) {
      e.valid[h] = valid[h];
      for (int k = 0; k < 3; ++k) e.p[h][k] = p[h][k];
      for (int k = 0; k < 4; ++k) e.q[h][k] = q[h][k];
    }
    std::lock_guard<std::mutex> lock(W::g_hand_tape_mu);
    W::g_hand_tape[size_t(W::g_hand_tape_head % W::g_hand_tape.size())] = e;
    ++W::g_hand_tape_head;
  }
  if (g_brain_reset.exchange(false, std::memory_order_acq_rel)) g_brain.Reset();  // (keeps the release counter)
  T::Config c;
  T::FakeCfg f;
  bool fake;
  {
    std::lock_guard<std::mutex> lock(g_throw_cfg_mu);
    c = g_throw_cfg;
    f = g_fake;
    fake = g_fake_on;
  }
  const bool armed = W::g_mode.load(std::memory_order_relaxed) == W::kRdr1 && c.on &&
                     g_armed_until_ms.load(std::memory_order_relaxed) > now && !quest_xr::menu::Visible();
  T::Sample smp;
  smp.ns = t_ns;
  if (fake) {  // debug.gta4.vr_throw_fake: the synthetic swing ahead of the head (unattended tests; the real hand ignored)
    if (!g_fake_t0) g_fake_t0 = t_ns;
    const T::FakePose fp = T::FakeAt(f, double(t_ns - g_fake_t0) * 1e-9);
    const std::array<float, 4> hq{head.orientation[0], head.orientation[1], head.orientation[2], head.orientation[3]};
    const T::V3 fw = T::Rotate(hq, {0.f, 0.f, -1.f});
    T::V3 fh = T::Norm({fw.x, 0.f, fw.z});
    if (!(T::Len(fh) > .5f)) fh = {0.f, 0.f, -1.f};
    const T::V3 up{0.f, 1.f, 0.f}, right{-fh.z, 0.f, fh.x};
    const float pr = f.pitch_deg / 57.29578f;
    const T::V3 dir = fh * std::cos(pr) + up * std::sin(pr);
    const T::V3 hp{head.position[0], head.position[1], head.position[2]};
    smp.p = hp + right * .2f + up * -.25f + fh * -.05f + dir * fp.along;
    const float a = std::atan2(-fh.x, -fh.z);
    smp.q = {0.f, std::sin(a * .5f), 0.f, std::cos(a * .5f)};
    smp.trigger = fp.trigger;
    smp.tracked = head.valid;
  } else {
    g_fake_t0 = 0;
    const int h = W::g_shoot_hand.load(std::memory_order_relaxed) == 0 ? 0 : 1;  // WPN P2: the hand holding it
    smp.tracked = valid[h];
    smp.p = {p[h][0], p[h][1], p[h][2]};
    smp.q = {q[h][0], q[h][1], q[h][2], q[h][3]};
    smp.trigger = trig[h];
  }
  T::Release r;
  if (!g_brain.Step(smp, armed, /*exploding: GTA IV grenade / molotov*/ true, c, &r)) return;
  if (T::Pulses(r.verdict)) {
    {
      std::lock_guard<std::mutex> lock(g_rel_mu);
      g_pending = Pending{};
      g_pending.active = true;
      g_pending.rel = r;
      g_pending.pub_ns = SteadyNs();
    }
    g_input_ms.store(now, std::memory_order_relaxed);
    g_input_seq.store(r.seq, std::memory_order_release);
  }
  {
    std::lock_guard<std::mutex> lock(g_stats_mu);
    ++g_tstats.verdict[r.verdict];
    if (T::Pulses(r.verdict)) ++g_tstats.inputs;
  }
  char text[400];
  T::FormatRelease(text, sizeof text, r, fake);
  __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon", "%s", text);
}

// ---- C9: the game's pad read (ReadPad, last): the throw input of a release + the RT gate while armed ----
// The input (T::InputSeq: LT -> LT + RT -> LT, see gta4_vr_throw.h) runs to its end once started, armed or not (a
// half input would leave the game aiming or winding up); while it drives the pad the pad is marked connected (an
// unattended run has no Touch controller: GetState would report the pad unplugged) and every change is a new packet.
void ThrowPad(quest_xr::PadState* pad) {
  const int64_t now = NowMs();
  if (W::g_mode.load(std::memory_order_relaxed) != W::kRdr1 || !g_throw_on.load(std::memory_order_relaxed)) return;
  const bool armed = g_armed_until_ms.load(std::memory_order_relaxed) > now;
  const bool tape = g_tape_ms.load(std::memory_order_relaxed) + 250 > now;
  int phase = T::kSeqNone;
  bool finished = false;
  T::InputSeq done_seq;
  {
    static std::mutex mu;
    static T::InputSeq in_seq;
    T::Config c;
    {
      std::lock_guard<std::mutex> lock(g_throw_cfg_mu);
      c = g_throw_cfg;
    }
    std::lock_guard<std::mutex> lock(mu);
    const uint32_t seq = g_input_seq.load(std::memory_order_acquire);
    if (T::SeqIsNew(in_seq, seq)) in_seq = T::SeqStart(seq, g_input_ms.load(std::memory_order_relaxed));
    if (in_seq.seq && !in_seq.done) {
      phase = T::SeqRead(in_seq, now, c);
      if (in_seq.done) {
        finished = true;
        done_seq = in_seq;
      }
    }
  }
  const uint8_t lt_real = pad->left_trigger, rt_real = pad->right_trigger;
  const T::GateOut g = T::GatePad(armed, tape, phase, lt_real, rt_real);
  if (armed && tape) g_gated_reads.fetch_add(1, std::memory_order_relaxed);
  if (g.inject) pad->connected = true;
  if (g.lt != lt_real || g.rt != rt_real) {
    pad->left_trigger = g.lt;
    pad->right_trigger = g.rt;
    // a new packet whenever the gate changes what the game sees
    pad->packet += 0x01000000u + (uint32_t(g.rt) << 8) + (uint32_t(g.lt) << 16) + uint32_t(phase);
  }
  if (finished) {
    if (done_seq.capped) {
      std::lock_guard<std::mutex> lock(g_stats_mu);
      ++g_tstats.inputs_capped;
    }
    char text[300];
    T::FormatSeq(text, sizeof text, done_seq);
    __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon", "%s", text);
  }
}

// ---- WPN FIRE: the SEMI-AUTO gate in the game's pad read (after the throw gate; gta4_vr_fire_logic.h Gate) ----
// pad->right_trigger is the holding hand's trigger (quest_xr.cpp swaps the triggers for a weapon in the left hand). The
// class comes from the camera hook (fresh 250 ms: none in a vehicle, where RT is the throttle). Every change the gate
// makes to RT is a new packet (as ThrowPad).
void FirePad(quest_xr::PadState* pad) {
  const int64_t now = NowMs();
  // the unattended test: a new debug.gta4.vr_fire_test value replaces the physical RT with its press sequence
  static uint32_t test_seen = 0;
  static FR::TestSeq test;
  static bool test_on = false;
  static FR::GateStats test_stats;
  static char test_text[PROP_VALUE_MAX] = {};
  const uint32_t gen = g_test_gen.load(std::memory_order_acquire);
  if (gen != test_seen) {
    test_seen = gen;
    {
      std::lock_guard<std::mutex> lock(g_test_cfg_mu);
      test = g_test_cfg;
      std::snprintf(test_text, sizeof test_text, "%s", g_test_text);
    }
    test.t0 = now;
    test_on = true;
    test_stats = FR::GateStats{};
    g_test_running.store(true, std::memory_order_relaxed);
    __android_log_print(ANDROID_LOG_WARN, "GTA4VR", "WPN fire test start '%s': %d presses, hold %d ms, gap %d ms",
                        test_text, test.presses, test.hold_ms, test.gap_ms);
  }
  uint8_t rt = pad->right_trigger;
  bool test_done = false;
  if (test_on) {
    const int v = FR::TestRt(test, now);
    if (v < 0) {
      test_on = false;
      test_done = true;
      g_test_running.store(false, std::memory_order_relaxed);
    } else {
      rt = uint8_t(v);
      pad->connected = true;  // an unattended run may have no Touch controller awake
    }
  }
  const int64_t cls_ms = g_fire_cls_ms.load(std::memory_order_relaxed);
  FR::GateIn in;
  in.now_ms = now;
  in.rt = rt;
  in.cls = now >= cls_ms && now - cls_ms < 250 ? g_fire_cls.load(std::memory_order_relaxed) : FR::kClassNone;
  in.semi = g_fire_semi.load(std::memory_order_relaxed);
  in.shot_seq = g_shot_seq.load(std::memory_order_acquire);
  in.shot_ms = g_shot_event_ms.load(std::memory_order_relaxed);
  FR::GateOut o;
  FR::GateStats d, done_stats;
  int phase;
  {
    std::lock_guard<std::mutex> lock(g_gate_mu);
    o = g_gate.Step(in, &d);
    if (test_done) g_gate.Flush(now + FR::kFireWindowMs, &d);
    phase = g_gate.phase();
    FR::Accumulate(g_gate_window, d);
  }
  if (test_on || test_done) FR::Accumulate(test_stats, d);
  if (o.edge) g_fire_press_ms.store(now, std::memory_order_relaxed);
  if (o.rt != pad->right_trigger) {
    pad->right_trigger = o.rt;
    pad->packet += 0x02000000u + (uint32_t(o.rt) << 8) + uint32_t(phase) + (test_on ? 0x40u : 0u);
  }
  if (test_done) {
    char text[700];
    FR::FormatLine(text, sizeof text, g_fire_aim_mode.load(std::memory_order_relaxed),
                   g_fire_semi.load(std::memory_order_relaxed), in.cls, -1, -1, false, FR::AimStats{}, test_stats);
    __android_log_print(ANDROID_LOG_WARN, "GTA4VR", "WPN fire test done '%s' (%d presses sent): %s", test_text,
                        test.presses, text);
  }
}
void PadHook(quest_xr::PadState* pad) {
  ThrowPad(pad);  // C9 (returns at once unless WEAPON AIM RDR1)
  FirePad(pad);
}

// ---- WPN FIRE: the camera hook's part (main thread, every frame): the class for the gate, FIRE AIM, the 5 s line ----
FR::AimOwn g_aim_own;
FR::AimStats g_aim_stats;
int64_t g_fire_next_line = 0;
int g_aim_logs = 0;
void FireFrame(uint8_t* base, bool first_person) {
  using namespace gta4_quest_vr;
  const int64_t now = NowMs();
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  int type = -1, slot = -1;
  if (GuestPtr(ped)) {
    const uint32_t obj = Be32(base + ped + W::kPedWeaponObject);
    if (GuestPtr(obj) && Be32(base + obj + W::kObjOwner) == ped) {
      const uint32_t cw = Be32(base + obj + W::kObjWeapon);
      if (GuestPtr(cw)) {
        type = int32_t(Be32(base + cw + W::kWeaponType));
        slot = int32_t(Be32(base + W::InfoAddr(type) + FR::kInfoSlot));
      }
    }
  }
  const bool on_foot = g_on_foot.load(std::memory_order_relaxed);
  const bool control = g_player_control.load(std::memory_order_relaxed);
  const int hand = W::g_shoot_hand.load(std::memory_order_relaxed);
  // the gate's class: a firearm in a VR hand on foot with control (in a car RT is the throttle; the pistol in flight: none)
  const int cls = GuestPtr(ped) && on_foot && control && hand >= 0 ? FR::ClassOf(type) : FR::kClassNone;
  g_fire_cls.store(cls, std::memory_order_relaxed);
  g_fire_cls_ms.store(now, std::memory_order_relaxed);
  // vr-scope (RDR1 GameXr.cpp:2386-2387: the scope only while a sniper rifle is in the VR hand): the XR presenter draws
  // the lens on that hand (quest/xr/xr_scope_presenter.inc) and withholds LT (the game's full-screen scope)
  quest_xr::SetScopeWeapon(GuestPtr(ped) && on_foot && control && first_person && hand >= 0 &&
                                   W::g_mode.load(std::memory_order_relaxed) == W::kRdr1 && (type == 16 || type == 17)
                               ? type
                               : -1,
                           hand);
  quest_xr::menu::SetHeldWeapon(GuestPtr(ped) && on_foot && first_person && hand >= 0 &&
                                        W::g_mode.load(std::memory_order_relaxed) == W::kRdr1
                                    ? type
                                    : -1,
                                hand);  // WEAPON CALIBRATION
  // FIRE AIM (RDR1 VrHolsters.h:2209-2237 on ped+580 bit 0x10000000 = SET_PLAYER_FORCED_AIM)
  const int aim_mode = g_fire_aim_mode.load(std::memory_order_relaxed);
  FR::AimIn a;
  a.mode = aim_mode;
  a.rdr1 = W::g_mode.load(std::memory_order_relaxed) == W::kRdr1;
  a.ped = GuestPtr(ped);
  a.type = type;
  a.on_foot = on_foot;
  a.first_person = first_person;
  a.control = control;
  a.hand = hand >= 0;
  if (aim_mode == FR::kAimTrigger && hand >= 0) {
    float g = 0.f, t = 0.f;
    quest_xr::GetGripTrigger(hand, &g, &t);
    a.trigger = t;
  }
  a.now_ms = now;
  a.last_press_ms = g_fire_press_ms.load(std::memory_order_relaxed);
  const int why = FR::AimWant(a);
  const uint32_t f580 = GuestPtr(ped) ? Be32(base + ped + FR::kPedForcedAim580) : 0u;
  const bool bit = (f580 & FR::kForcedAimBit) != 0;
  FR::AimEvents ev;
  const int act = FR::AimStep(g_aim_own, GuestPtr(ped) ? ped : 0u, why == FR::kAimWant, bit, &ev);
  if (act == FR::kAimSet) StoreBe32(base + ped + FR::kPedForcedAim580, f580 | FR::kForcedAimBit);
  if (act == FR::kAimClear) StoreBe32(base + ped + FR::kPedForcedAim580, f580 & ~FR::kForcedAimBit);
  if ((act != FR::kAimKeep || ev.lost || ev.foreign) && g_aim_logs < 24) {
    ++g_aim_logs;
    __android_log_print(ANDROID_LOG_WARN, "GTA4VR",
                        "WPN fire aim %s (ped+580 0x%08x, weapon %d slot %d, FIRE AIM %s, %s)%s%s",
                        act == FR::kAimSet ? "SET" : act == FR::kAimClear ? "CLEARED" : "-", f580, type, slot,
                        FR::AimModeName(aim_mode), FR::AimWhyName(why), ev.lost ? " (ours was cleared by the game)" : "",
                        ev.foreign ? " (a script holds the bit: left alone)" : "");
  }
  FR::AimStats& st = g_aim_stats;
  ++st.frames;
  ++st.why[why];
  if (why == FR::kAimWant) ++st.want;
  if (bit || act == FR::kAimSet) ++st.bit_frames;
  if (act == FR::kAimSet) ++st.set;
  if (act == FR::kAimClear) ++st.cleared;
  if (ev.lost) ++st.lost;
  if (ev.foreign) ++st.foreign;
  if (now < g_fire_next_line) return;
  g_fire_next_line = now + 5000;
  FR::GateStats gs;
  {
    std::lock_guard<std::mutex> lock(g_gate_mu);
    g_gate.Flush(now, &g_gate_window);
    gs = g_gate_window;
    g_gate_window = FR::GateStats{};
  }
  const bool any = st.want || st.set || st.cleared || st.lost || st.foreign || g_aim_own.ours || gs.shots ||
                   gs.presses[0] || gs.presses[1] || gs.presses[2] || cls != FR::kClassNone;
  if (any) {
    char text[700];
    FR::FormatLine(text, sizeof text, aim_mode, g_fire_semi.load(std::memory_order_relaxed), cls, type, slot,
                   g_aim_own.ours, st, gs);
    __android_log_print(ANDROID_LOG_WARN, "GTA4VR", "%s", text);
  }
  st = FR::AimStats{};
  g_aim_logs = 0;
}

// ---- C9 + NO AUTO AIM: the camera hook's part (main thread, every frame) ----
W::NoAim g_noaim;
float g_last_heading = NAN;
void ThrowFrame(uint8_t* base, int mode, int log, bool first_person, const float* basis9) {
  using namespace gta4_quest_vr;
  if (mode != W::kRdr1 && log <= 0 && !g_noaim.owned) return;  // GAME, no log, nothing of ours to put back
  const int64_t now = NowMs();
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  int type = -1;
  bool throwable = false;
  if (GuestPtr(ped)) {
    const uint32_t obj = Be32(base + ped + W::kPedWeaponObject);
    if (GuestPtr(obj) && Be32(base + obj + W::kObjOwner) == ped) {
      const uint32_t cw = Be32(base + obj + W::kObjWeapon);
      if (GuestPtr(cw)) {
        type = int32_t(Be32(base + cw + W::kWeaponType));
        const uint32_t info = W::InfoAddr(type);
        throwable = int32_t(Be32(base + info + W::kInfoFireType)) == W::kFireProjectile && !W::Firearm(type) &&
                    T::ThrowableType(type, Be32(base + info + W::kInfoFlags));
      }
    }
  }
  // armed: the XR brain holds / releases, the pad gate withholds RT
  if (mode == W::kRdr1 && g_throw_on.load(std::memory_order_relaxed) && throwable && first_person &&
      g_on_foot.load(std::memory_order_relaxed))
    g_armed_until_ms.store(now + 250, std::memory_order_relaxed);
  // NO AUTO AIM
  const bool want = W::NoAimWant(mode, GuestPtr(ped), type, throwable);
  // VR-FIXW P.4: the same condition, on foot (the VR hand holds the gun; a drive-by keeps the game's reticle), hides the
  // game's reticle / scope widgets (gta4_aspect_hooks.cpp DrawHud, quest/xr/quest_hud_aim.h).
  if (want && g_on_foot.load(std::memory_order_relaxed)) {
    quest_hud_aim::g_want_until_ms.store(now + quest_hud_aim::kFreshMs, std::memory_order_relaxed);
    quest_hud_aim::g_want_frames.fetch_add(1, std::memory_order_relaxed);
  }
  const uint32_t f564 = GuestPtr(ped) ? Be32(base + ped + W::kPedFlags564) : 0u;
  const int act = W::NoAimStep(g_noaim, GuestPtr(ped) ? ped : 0u, want, (f564 & W::kLockOffBit) != 0);
  if (act == W::kNoAimSet) StoreBe32(base + ped + W::kPedFlags564, f564 | W::kLockOffBit);
  if (act == W::kNoAimClear) StoreBe32(base + ped + W::kPedFlags564, f564 & ~W::kLockOffBit);
  if (act != W::kNoAimKeep)
    __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon", "noaim %s lock-on (ped+564 0x%08x, weapon %d, mode %s)",
                        act == W::kNoAimSet ? "OFF: set" : "back: cleared", f564, type, W::ModeName(mode));
  {
    float heading = NAN;
    bool target = false;
    if (GuestPtr(ped)) {
      target = Be32(base + ped + W::kPedTarget) != 0;
      const uint32_t m = Be32(base + ped + W::kObjMatrix);
      if (GuestPtr(m)) heading = W::HeadingDeg(LoadV3(base + m + 16));
    }
    std::lock_guard<std::mutex> lock(g_stats_mu);
    ++g_nstats.frames;
    if (want) ++g_nstats.want;
    if (act == W::kNoAimSet) ++g_nstats.set;
    if (act == W::kNoAimClear) ++g_nstats.cleared;
    if (target) ++g_nstats.target_frames;
    if (target && want) ++g_nstats.target_want;
    g_nstats.yaw_travel_deg += W::HeadingStep(g_last_heading, heading);
    g_last_heading = heading;
  }
  // the launch plan of a fresh release (the LOCAL -> world basis of this frame), the expiry of an old one
  T::Config c;
  {
    std::lock_guard<std::mutex> lock(g_throw_cfg_mu);
    c = g_throw_cfg;
  }
  bool expired = false;
  uint32_t expired_seq = 0;
  {
    std::lock_guard<std::mutex> lock(g_rel_mu);
    Pending& pd = g_pending;
    if (pd.active && SteadyNs() - pd.pub_ns > T::MaxDelayNs(c, true)) {
      pd.active = false;
      expired = true;
      expired_seq = pd.rel.seq;
    } else if (pd.active && !pd.planned && basis9) {
      T::Basis b;
      b.right = {basis9[0], basis9[1], basis9[2]};
      b.up = {basis9[3], basis9[4], basis9[5]};
      b.front = {basis9[6], basis9[7], basis9[8]};
      if (pd.rel.verdict == T::kVPhysical)
        pd.plan = T::PlanPhysical(T::LocalToWorld(b, pd.rel.v), T::Len(pd.rel.v), b.up, c);
      else if (pd.rel.verdict == T::kVAimed)
        pd.plan = T::PlanAimed(T::LocalToWorld(b, pd.rel.aim));
      else
        pd.plan = T::Plan{};
      pd.plan.verdict = pd.rel.verdict;
      pd.plan.seq = pd.rel.seq;
      pd.plan.ns = pd.pub_ns;
      pd.planned = true;
    }
  }
  if (expired) {
    {
      std::lock_guard<std::mutex> lock(g_stats_mu);
      ++g_tstats.expired;
    }
    __android_log_print(ANDROID_LOG_WARN, "GTA4Weapon", "throw release #%u expired: no game launch within %lld ms",
                        expired_seq, (long long)(T::MaxDelayNs(c, true) / 1000000));
  }
}
}  // namespace
