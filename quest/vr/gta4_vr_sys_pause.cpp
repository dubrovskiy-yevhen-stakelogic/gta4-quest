// PAUSE ON SYSTEM MENU (quest/xr/quest_sys_pause.h says how and why).
//   sub_821B38D8  the start of every pass of the main loop and of the loading loop (it calls CTimer::Update), paused or
//                 not -> the state machine runs before it
//   sub_8227FA90  the title sets the user pause itself (pause menu, controller alert) -> it is no longer ours
// The welcome window (quest/xr/quest_welcome.h) lives here too: this pass tells it when real gameplay runs, and holds the
// game while it is open. After the window or its notice is over: two relaxed loads per pass.
// Both run on the title's main thread. debug.gta4.sys_pause 0 / 1 overrides the VR menu row.
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <thread>
#include <android/log.h>
#include <sys/system_properties.h>
#include "gta4_init.h"
#include "gta4_vr_player.h"
#include "quest_head.h"
#include "quest_menu.h"
#include "quest_sys_pause.h"
#include "quest_welcome.h"
#include "quest_welcome_logic.h"
#include "xr_sw_script.h"
#include "xr_theater_logic.h"

namespace {

namespace sp = quest_sys_pause;

sp::Machine g_machine;
int64_t g_paused_ms = 0;

int64_t NowMs() {  // the clock of gta4_quest_vr::g_tick_ms
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

bool Flag(const uint8_t* base, uint32_t address) {
  return *reinterpret_cast<const volatile uint8_t*>(base + address) != 0;
}

struct Settings {
  bool enabled = false;
  int hold_ms = sp::kHoldMs;
};
Settings ReadSettings(int64_t now) {  // twice a second, only while the focus is away
  static Settings s;
  static int64_t next = 0;
  if (now < next) return s;
  next = now + 500;
  char text[PROP_VALUE_MAX] = {};
  __system_property_get("debug.gta4.sys_pause", text);
  s.enabled = sp::Enabled(text, quest_xr::menu::Setting("sys_pause", 1));
  char hold[PROP_VALUE_MAX] = {};
  s.hold_ms = __system_property_get("debug.gta4.sys_pause_hold_ms", hold) > 0 ? std::atoi(hold) : sp::kHoldMs;
  return s;
}

bool InNetworkSession(PPCContext& ctx, uint8_t* base) {
  const PPCContext saved = ctx;
  sub_826C4CA8(ctx, base);
  const bool active = (ctx.r3.u32 & 0xFF) != 0;
  ctx = saved;
  return active;
}

// IS_SCREEN_FADED_IN: both of the title's faders are open.
constexpr uint32_t kFaders = 0x82BEFA54;  // -> the object that holds them
bool FadedIn(PPCContext& ctx, uint8_t* base) {
  if (quest_theater::LoadBe32(base + kFaders) == 0) return false;
  const PPCContext saved = ctx;
  sub_824EB6D0(ctx, base);
  const bool in = (ctx.r3.u32 & 0xFF) != 0;
  ctx = saved;
  return in;
}

// What the welcome window waits for (quest_welcome_logic.h).
void WelcomeMoment(PPCContext& ctx, uint8_t* base) {
  namespace gv = gta4_quest_vr;
  const auto get = [](const auto& a) { return a.load(std::memory_order_relaxed); };
  const quest_theater::GuestFlags f = quest_theater::ReadFlags(base);
  quest_welcome::Moment m;
  m.player = get(gv::g_player_ped) != 0;
  m.control = get(gv::g_player_control);
  m.scripts = NowMs() - get(gv::g_tick_ms) <= 1000;
  m.foot_or_vehicle = get(gv::g_on_foot) || get(gv::g_vehicle) != 0;
  m.loading = f.loading;
  m.cutscene = f.cutscene != 0 || f.cutscene_prep != 0;
  m.pause_menu = f.pause_visible || Flag(base, sp::kUserPause) || Flag(base, sp::kCodePause);
  m.first_person_row = quest_xr::menu::Setting("view", 1) != 0;
  m.first_person = get(gv::g_first_person);
  m.scripted_camera = get(quest_sw_script::activated_ms) != 0;
  m.faded_in = m.player && !m.loading && FadedIn(ctx, base);  // the title's functions only in a running game
  m.network = m.player && !m.loading && InNetworkSession(ctx, base);
  quest_xr::welcome::SetMoment(m);
}

void Step(PPCContext& ctx, uint8_t* base) {
  if (quest_xr::welcome::WantsMoment()) [[unlikely]] WelcomeMoment(ctx, base);
  sp::In in;
  in.hold = quest_xr::welcome::Open();
  in.session = quest_xr::SessionState();
  in.now_ms = NowMs();
  Settings settings;
  if (in.session != sp::kStateFocused || in.hold) {
    settings = ReadSettings(in.now_ms);
    const quest_theater::GuestFlags f = quest_theater::ReadFlags(base);
    in.enabled = settings.enabled;
    in.menu = f.pause_visible;
    in.loading = f.loading;
    in.network = InNetworkSession(ctx, base);
    in.playing = gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed) != 0 &&
                 in.now_ms - gta4_quest_vr::g_tick_ms.load(std::memory_order_relaxed) <= sp::kPlayingMs;
  } else if (g_machine.owned()) {
    in.menu = quest_theater::ReadFlags(base).pause_visible;
  }
  in.user_pause = Flag(base, sp::kUserPause);
  in.code_pause = Flag(base, sp::kCodePause);
  switch (g_machine.Step(in)) {
    case sp::Act::kPause:
      base[sp::kUserPause] = 1;
      g_paused_ms = in.now_ms;
      __android_log_print(ANDROID_LOG_WARN, "GTA4SysPause", "paused: %sXR session state %d",
                          in.hold ? "welcome window, " : "", in.session);
      break;
    case sp::Act::kResume:
      base[sp::kUserPause] = 0;
      __android_log_print(ANDROID_LOG_WARN, "GTA4SysPause", "resumed after %lld ms: XR session state %d",
                          (long long)(in.now_ms - g_paused_ms), in.session);
      break;
    case sp::Act::kNone:
      break;
  }
  if (g_machine.owned() && in.session != sp::kStateFocused) {  // under our own window the picture stays live
    if (const int64_t ms = sp::SleepMs(in.session, settings.hold_ms); ms > 0)
      std::this_thread::sleep_for(std::chrono::milliseconds(ms));
  }
}

}  // namespace

extern "C" void sub_821B38D8(PPCContext& ctx, uint8_t* base) {
  Step(ctx, base);
  __imp__sub_821B38D8(ctx, base);
}

extern "C" void sub_8227FA90(PPCContext& ctx, uint8_t* base) {
  if (g_machine.owned()) {
    g_machine.TitlePaused();
    __android_log_print(ANDROID_LOG_WARN, "GTA4SysPause", "the title paused itself: left to it");
  }
  __imp__sub_8227FA90(ctx, base);
}
