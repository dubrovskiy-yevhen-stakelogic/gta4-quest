// ACTIONS: the RDR1 VR on-foot control scheme (pure logic and its RDR1 sources: gta4_vr_actions_logic.h).
//
//   P1  post-hook sub_828CC9D0 (the retail pad converter, r3 = controller record; called by sub_828CCD60 for the four
//       records at 0x831C4FF8, stride 56, gta4_recomp.71.cpp:9422-9452): for record 0 (the Touch pad) the record's
//       flags (+4, built by the original from XInput) go through the RDR1 StickClickArbiter + Mapper and are written
//       back; the game's bindings (sub_828D3058) read +4 later in the same poll. One update per game input time
//       ([0x82C6C2A4]): a second poll at the same time re-applies the whole synthesized output of the step (owned bits
//       and the bits the mapper added, e.g. the X-tap D-pad up pulse) without stepping the state.
//       The arbiter's L3+R3 hold chord -> quest_xr::RequestRecenter() (RDR1 recenter).
//       Context gate: the mapper steps, and its one guest call (the melee task query, cached 50 ms) runs, only on the
//       cheats tick's thread while its stamp is <= 250 ms old (gta4_vr_player.h g_tick_ms / g_tick_tid); any other poll
//       writes nothing, drops the latches and counts a refusal (stale = loading / no scripts; foreign thread). Stick
//       magnitude: the record's own LX / LY (+12 / +13); quest_xr::Sticks only when they are at rest.
//   P2  pre-hook sub_823C91E8 (cover entry: r3 task, r4 ped, r5 force, r6, r7 force2; 24.cpp:50401): with AUTO COVER
//       OFF the local player's COVER action record (sub_823CF688(ped) + 2664..2667) is made "up, was up" (RDR1
//       filterIoValue) for the original only and put back after it, so the button never starts cover; in cover (task
//       1054) and forced calls (r5 / r7) pass untouched. NOT the only reader of the record: sub_82423078 (27.cpp:55687)
//       buffers a fresh press as ped+576 |= 0x40000000, which sub_823CCAE0 turns into sub_823C91E8(r5 0, r6 0, r7 1) at
//       lr 0x823CCB5C: that buffered call is answered 0 ("no cover", the caller's own fail path) without the original
//       (RDR1 Route::Task -> Block). sub_824A8960 (32.cpp:44250) uses the press as a task interrupt (ped+576 |= 2), not
//       as a cover entry: stock.
//
// Switches (props win over the VR menu; re-read every 500 ms, the clock checked every 16th hook call). The ONE place
// for the two switch defaults is the "VR ACTIONS (RDR1 port)" block in quest/xr/quest_menu.cpp (fallbacks here literal
// 0); the lever defaults are kDefaultActRun / kDefaultActLog in gta4_vr_actions_logic.h. With both switches 0 the hooks
// only call the originals (byte-identical) and log nothing.
//   debug.gta4.vr_controls 0|1     menu CONTROLS GAME / RDR1. 0 = P1 only calls the original.
//   debug.gta4.vr_cover_block 0|1  menu AUTO COVER NATIVE / OFF. 0 = P2 only calls the original.
//   debug.gta4.vr_act_run 0|1      RunHold lever (OUR GTA IV adaptation, not RDR1; kDefaultActRun while vr_controls 1)
//   debug.gta4.vr_act_log 0|1      GTA4Act / GTA4Cover lines while a switch is on (kDefaultActLog)
// VR-MENU-NAV: while the game's own menu is up (pause visible, or the upstream frontend_active of the last poll,
// quest_frontend_pad.h) P1 and RunOnly leave the record as the original built it (no mapper step: no pulse of a latch,
// no stick-click arbiter) and drop their latches; the cutscene R3 cycle keeps R3 out of the record only outside the
// menu. Gta4VrFrontendNote (called by gta4_input_hooks.cpp sub_828CCD60) publishes the frontend word for the XR thread
// and logs each change ("GTA4Act frontend: ON|OFF ...").
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <android/log.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include "gta4_init.h"
#include "gta4_vr_actions_logic.h"
#include "gta4_vr_loco.h"  // VR parity C5: gta4_vr_loco::Mode() (LOCOMOTION FREE RDR1 = 3)
#include "gta4_vr_player.h"
#include "quest_head.h"
#include "quest_menu.h"
#include "xr_theater_logic.h"  // VR-HUD2 A: quest_theater::PublishBase
#include "xr_cutscene_logic.h"  // VR-HUD3: RDR1 cutscene modes (R3 cycle, the state word for the camera / XR)
#include "quest_frontend_pad.h"  // VR-MENU-NAV: the game's menu = the stock pad record (P1 / RunOnly untouched)

namespace {

using namespace gta4_vr_actions;

uint32_t LoadU32(const uint8_t* base, uint32_t address) {
  uint32_t value;
  std::memcpy(&value, base + address, 4);
  return __builtin_bswap32(value);
}
void StoreU32(uint8_t* base, uint32_t address, uint32_t value) {
  value = __builtin_bswap32(value);
  std::memcpy(base + address, &value, 4);
}
bool GuestPointer(uint32_t p) { return p >= 0x10000u && p < 0xF0000000u; }
uint64_t NowNs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}
// ctx = saved, but the FPSCR shadow keeps the callee's value (as gta4_vr_loco.cpp RestoreContext).
void RestoreContext(PPCContext& ctx, const PPCContext& saved) {
  const uint32_t csr = ctx.fpscr.csr;
  ctx = saved;
  ctx.fpscr.csr = csr;
}
using GuestFn = void (*)(PPCContext&, uint8_t*);
uint32_t GuestCall(PPCContext& ctx, uint8_t* base, GuestFn fn, uint32_t r3, uint32_t r4) {
  const PPCContext saved = ctx;
  const uint32_t frame = (ctx.r1.u32 - 1024u) & ~15u;
  ctx.r1.u32 = frame - 256u;
  ctx.r3.u32 = r3;
  ctx.r4.u32 = r4;
  fn(ctx, base);
  const uint32_t result = ctx.r3.u32;
  RestoreContext(ctx, saved);
  return result;
}

// Guest addresses (TU8).
constexpr uint32_t kRecord0 = 0x831C4FF8;          // retail controller record 0 (gta4_input_hooks.cpp:169)
constexpr uint32_t kRecordFlags = 4;               // current flags
constexpr uint32_t kRecordAxisLX = 12, kRecordAxisLY = 13, kRecordConnected = 36;  // sub_828CC9D0 (71.cpp:9100-9121)
constexpr uint32_t kInputTime = 0x82C6C2A4;        // game input time (gta4_input_hooks.cpp:179)
constexpr uint32_t kPauseVisible = 0x82BFA144;     // IS_PAUSE_MENU_ACTIVE (gta4_input_hooks.cpp:191)
constexpr uint32_t kPhoneCreated = 0x831D4DD4;     // CREATE_MOBILE_PHONE byte (gta4_input_hooks.cpp:208)
constexpr uint32_t kPhoneOffscreen = 0x831D534C;   // SCRIPT_IS_MOVING_MOBILE_PHONE_OFFSCREEN (gta4_input_hooks.cpp:209)
constexpr uint32_t kPhoneRenderIndex = 0x82B3A0F0, kPhoneRenderTable = 0x82B39990, kPhoneRenderCount = 64,
                   kPhoneHidden = 17;              // gta4_input_hooks.cpp:198-204 (ReadPhoneVisibilityContext)
constexpr uint32_t kPedFlags572 = 572, kInVehicleBit = 0x20000000u;  // CPed+572 (gta4_vr_player.h g_vehicle)
constexpr uint32_t kPedIntel = 540;                // *(ped+540): task manager
constexpr uint32_t kCoverRecord = 2664;            // control + 2328 + 12 * 28 (COVER), sub_823C91E8
constexpr int32_t kTaskCover = 1054, kTaskMelee = 431;  // IS_PED_IN_COVER (sub_825BE450), IS_CHAR_IN_MELEE_COMBAT (sub_823C0E88)

// ---- settings ----------------------------------------------------------------------------------------------
std::atomic<int> g_controls{0}, g_cover_block{0}, g_run{kDefaultActRun}, g_log{kDefaultActLog};
int PropInt(const char* name, int fallback) {
  char text[PROP_VALUE_MAX] = {};
  if (__system_property_get(name, text) <= 0) return fallback;
  return std::atoi(text);
}
void RefreshSettings() {
  // OFF-path cost: one relaxed counter per call; the clock only every 16th call, props every 500 ms.
  static std::atomic<uint32_t> calls{0};
  if (calls.fetch_add(1, std::memory_order_relaxed) % 16u != 0) return;
  static std::atomic<int64_t> next{0};
  const int64_t now = int64_t(NowNs() / 1'000'000ull);
  if (now < next.load(std::memory_order_relaxed)) return;
  next.store(now + 500, std::memory_order_relaxed);
  g_controls.store(PropInt("debug.gta4.vr_controls", quest_xr::menu::Setting("vr_controls", 0)) == 1,
                   std::memory_order_relaxed);
  g_cover_block.store(PropInt("debug.gta4.vr_cover_block", quest_xr::menu::Setting("auto_cover", 0)) == 1,
                      std::memory_order_relaxed);
  g_run.store(PropInt("debug.gta4.vr_act_run", kDefaultActRun) != 0, std::memory_order_relaxed);
  g_log.store(PropInt("debug.gta4.vr_act_log", kDefaultActLog) != 0, std::memory_order_relaxed);
}

// sub_82159078 replicated read-only (gta4_vr_loco.cpp HasTask): task list at *(ped+540)+736.
bool HasTask(const uint8_t* base, uint32_t list, int32_t id) {
  uint32_t node = LoadU32(base, list);
  uint32_t last = GuestPointer(node) ? (LoadU32(base, node + 8) >> 28) & 7u : 0u;
  for (int guard = 0; GuestPointer(node) && guard < 64; ++guard) {
    const uint32_t priority = (LoadU32(base, node + 8) >> 28) & 7u;
    if (last < priority && last >= 2) return false;
    last = priority;
    if (int32_t(LoadU32(base, node + 4)) == id) return true;
    node = LoadU32(base, node + 12);
  }
  return false;
}

// Upstream phone predicate, read-only; a created phone whose render object cannot be read = the phone.
PhoneIn ReadPhone(const uint8_t* base) {
  PhoneIn p;
  p.created = base[kPhoneCreated] != 0;
  if (!p.created) return p;
  p.movingOffscreen = base[kPhoneOffscreen] != 0;
  const uint32_t index = LoadU32(base, kPhoneRenderIndex);
  if (index >= kPhoneRenderCount) return p;
  const uint32_t object = LoadU32(base, kPhoneRenderTable + 4 * index);
  if (!GuestPointer(object)) return p;
  p.renderRead = true;
  p.renderVisible = base[object + kPhoneHidden] == 0;
  return p;
}

// ---- P1 state (game thread) -----------------------------------------------------------------------------
struct PadState {
  Mapper mapper;
  StickClickArbiter arbiter;
  bool on = false, have_time = false;
  uint32_t last_time = 0, last_out = 0, last_added = 0;
  uint64_t last_step_ns = 0;
  uint64_t polls = 0, dups = 0, dup_added = 0, noped = 0, recenters = 0;
  uint64_t gate[4] = {};  // ContextGate refusals by kind (index 0 = ok, unused)
  uint64_t phone_readfail = 0, stick_rec = 0, stick_xr = 0, melee_calls = 0;
  uint64_t frontend = 0;  // VR-MENU-NAV: polls left stock because the game's menu was up
  bool melee = false, latched = false;
  int64_t melee_ms = 0;
  uint32_t melee_intel = 0;
  float last_mag = 0.0f;
  int layout = 0;
  void drop() {  // every latch off; the next step starts clean (arbiter blocked until release, RDR1 arming)
    mapper.reset();
    arbiter.invalidate();
    have_time = false;
    latched = false;
    melee_intel = 0;
  }
};
PadState g_pad;

// ---- P2 counters (game thread) --------------------------------------------------------------------------
struct CoverStats {
  uint64_t calls = 0, presses_blocked = 0, frames_blocked = 0, presses_passed = 0, entries = 0, entries_while_off = 0;
  uint64_t restored = 0, buffered_blocked = 0;
  uint64_t verdict[7] = {};
  bool raw_down = false;
  EntryTracker tracker;
};
CoverStats g_cover;

void LogPad(uint64_t now) {
  static uint64_t next = 0;
  static uint64_t polls0 = 0;
  if (!g_log.load(std::memory_order_relaxed) || now < next) return;
  next = now + 1'000'000'000ull;
  const auto& m = g_pad.mapper.c;
  const auto& a = g_pad.arbiter.c;
  __android_log_print(ANDROID_LOG_WARN, "GTA4Act",
                      "on %d layout %s polls/s %llu dup %llu added %llu | tid %d tick %d refuse notick %llu stale %llu "
                      "foreign %llu | sprint %s toggles %llu pumps %llu on_frames %llu "
                      "ends neutral %llu context %llu arm %llu | run %d starts %llu frames %llu | jump %llu crouch %llu "
                      "xtap %llu xhold %llu clicksL %llu clicksR %llu chords %llu recenter %llu | stock frames %llu "
                      "presses %llu melee calls %llu | mag %.2f stick rec %llu xr %llu | phone readfail %llu | "
                      "refuse noped %llu notready %llu | frontend polls %llu (record stock)",
                      int(g_pad.on), g_pad.layout ? "FOOT" : "NATIVE",
                      (unsigned long long)(g_pad.polls - polls0), (unsigned long long)g_pad.dups,
                      (unsigned long long)g_pad.dup_added, int(gettid()),
                      gta4_quest_vr::g_tick_tid.load(std::memory_order_relaxed), (unsigned long long)g_pad.gate[1],
                      (unsigned long long)g_pad.gate[2], (unsigned long long)g_pad.gate[3],
                      kSprintNames[unsigned(g_pad.mapper.sprint())], (unsigned long long)m.sprintToggles,
                      (unsigned long long)m.sprintPumps, (unsigned long long)m.sprintOnFrames,
                      (unsigned long long)m.sprintEndsNeutral, (unsigned long long)m.sprintEndsContext,
                      (unsigned long long)m.sprintArmExpired, int(g_pad.mapper.running()),
                      (unsigned long long)m.runStarts, (unsigned long long)m.runFrames,
                      (unsigned long long)m.jumpPresses, (unsigned long long)m.crouchPulses,
                      (unsigned long long)m.xTaps, (unsigned long long)m.xHolds, (unsigned long long)a.clicksL,
                      (unsigned long long)a.clicksR, (unsigned long long)a.chords, (unsigned long long)a.recenters,
                      (unsigned long long)m.stockFrames, (unsigned long long)m.stockPresses,
                      (unsigned long long)g_pad.melee_calls, g_pad.last_mag, (unsigned long long)g_pad.stick_rec,
                      (unsigned long long)g_pad.stick_xr, (unsigned long long)g_pad.phone_readfail,
                      (unsigned long long)g_pad.noped, (unsigned long long)m.notReady,
                      (unsigned long long)g_pad.frontend);
  polls0 = g_pad.polls;
}

void LogCover(uint64_t now, bool event) {
  static uint64_t next = 0;
  if (!g_log.load(std::memory_order_relaxed) || (!event && now < next)) return;
  next = now + 2'000'000'000ull;
  const auto& c = g_cover;
  __android_log_print(ANDROID_LOG_WARN, "GTA4Cover",
                      "block %d calls %llu | off %llu readfail %llu notlocal %llu busy %llu forced %llu filter %llu "
                      "buffered %llu | presses blocked %llu passed %llu frames blocked %llu restored %llu | buffered "
                      "blocked %llu | entries %llu while_off %llu%s",
                      g_cover_block.load(std::memory_order_relaxed), (unsigned long long)c.calls,
                      (unsigned long long)c.verdict[0], (unsigned long long)c.verdict[1],
                      (unsigned long long)c.verdict[2], (unsigned long long)c.verdict[3],
                      (unsigned long long)c.verdict[4], (unsigned long long)c.verdict[5],
                      (unsigned long long)c.verdict[6], (unsigned long long)c.presses_blocked,
                      (unsigned long long)c.presses_passed, (unsigned long long)c.frames_blocked,
                      (unsigned long long)c.restored, (unsigned long long)c.buffered_blocked,
                      (unsigned long long)c.entries, (unsigned long long)c.entries_while_off, event ? " (event)" : "");
}

// ---- VR parity C5 (A3): RunHold under CONTROLS GAME for LOCOMOTION FREE RDR1 (game thread) ----------------------------
// gta4_vr_actions_logic.h GameRunHold: only pad A in the stick's run band, every other bit the stock pad. The same context
// gate (cheats tick thread, fresh tick), dup-poll rule, Foot layout and cover / melee test as the RDR1 mapper.
struct RunOnlyState {
  GameRunHold hold;
  bool on = false, have_time = false, melee = false;
  uint32_t last_time = 0, last_out = 0, melee_intel = 0;
  uint64_t last_step_ns = 0, dups = 0, refused = 0, melee_calls = 0, frontend = 0;
  int64_t melee_ms = 0;
  float last_mag = 0.0f;
  int layout = 0;
};
RunOnlyState g_ro;

// VR-MENU-NAV: the game's own menu is up - the pause menu visible (u8 0x82BFA144, read now) or the upstream frontend_active
// of the last poll (Gta4VrFrontendNote, fresh 250 ms).
bool GameMenuUp(const uint8_t* base) {
  if (base[kPauseVisible] != 0) return true;
  const uint32_t word = quest_xr::GameFrontendWord();  // the one copy lives in librexruntime (quest_head.h)
  return (word & quest_frontend_pad::kGameFrontend) != 0;
}
void LogRunOnly(uint64_t now) {
  static uint64_t next = 0;
  if (!g_log.load(std::memory_order_relaxed) || now < next) return;
  next = now + 1'000'000'000ull;
  const auto& c = g_ro.hold.c;
  __android_log_print(ANDROID_LOG_WARN, "GTA4Act",
                      "runonly loco %d layout %s run %d | polls %llu starts %llu frames %llu taps %llu dups %llu "
                      "refused %llu melee calls %llu | mag %.2f | frontend polls %llu (record stock)",
                      gta4_vr_loco::Mode(), g_ro.layout ? "FOOT" : "NATIVE", int(g_ro.hold.running()),
                      (unsigned long long)c.polls, (unsigned long long)c.starts, (unsigned long long)c.frames,
                      (unsigned long long)c.taps, (unsigned long long)g_ro.dups, (unsigned long long)g_ro.refused,
                      (unsigned long long)g_ro.melee_calls, g_ro.last_mag, (unsigned long long)g_ro.frontend);
}
void RunOnly(PPCContext& ctx, uint8_t* base, uint32_t record) {
  if (!g_ro.on) {
    g_ro.on = true;
    g_ro.hold.reset();
    g_ro.have_time = false;
    g_ro.melee_intel = 0;
  }
  const uint64_t now = NowNs();
  const int64_t now_ms = int64_t(now / 1'000'000ull);
  if (GameMenuUp(base)) {  // VR-MENU-NAV: the stock record in the game's menu
    ++g_ro.frontend;
    g_ro.hold.reset();
    g_ro.have_time = false;
    LogRunOnly(now);
    return;
  }
  const ContextGate gate =
      GateContext(int(gettid()), gta4_quest_vr::g_tick_tid.load(std::memory_order_relaxed), now_ms,
                  gta4_quest_vr::g_tick_ms.load(std::memory_order_relaxed));
  if (gate != ContextGate::Ok) {
    ++g_ro.refused;
    g_ro.hold.reset();
    g_ro.have_time = false;
    LogRunOnly(now);
    return;
  }
  const uint32_t flags = LoadU32(base, record + kRecordFlags);
  const uint32_t time = LoadU32(base, kInputTime);
  if (g_ro.have_time && time == g_ro.last_time && now - g_ro.last_step_ns < 8'000'000ull) {
    ++g_ro.dups;
    StoreU32(base, record + kRecordFlags, (flags & ~bit::A) | (g_ro.last_out & bit::A));
    return;
  }
  g_ro.have_time = true;
  g_ro.last_time = time;
  g_ro.last_step_ns = now;
  using namespace gta4_quest_vr;
  LayoutIn li;
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  li.ped = GuestPointer(ped);
  li.vehicle = li.ped && (LoadU32(base, ped + kPedFlags572) & kInVehicleBit) != 0;
  li.swimming = g_player_swimming.load(std::memory_order_relaxed);
  li.control = g_player_control.load(std::memory_order_relaxed);
  li.paused = base[kPauseVisible] != 0;
  li.phone = PhoneActive(ReadPhone(base));
  li.vrMenu = quest_xr::menu::Visible();
  const bool foot = LayoutFor(li) == Layout::Foot;
  bool stock = false;
  if (foot) {
    const uint32_t intel = LoadU32(base, ped + kPedIntel);
    if (GuestPointer(intel)) {
      if (HasTask(base, intel + 736, kTaskCover)) {
        stock = true;
      } else {
        if (intel != g_ro.melee_intel || now_ms - g_ro.melee_ms >= kMeleeEveryMs || now_ms < g_ro.melee_ms) {
          g_ro.melee = GuestCall(ctx, base, sub_82158F28, intel + 68, uint32_t(kTaskMelee)) != 0;
          g_ro.melee_ms = now_ms;
          g_ro.melee_intel = intel;
          ++g_ro.melee_calls;
        }
        stock = g_ro.melee;
      }
    }
  }
  float sx = 0.0f, sy = 0.0f;
  if (!RecordStick(base[record + kRecordConnected] != 0, base[record + kRecordAxisLX], base[record + kRecordAxisLY],
                   &sx, &sy)) {
    float sticks[4] = {};
    quest_xr::Sticks(sticks);
    sx = sticks[0];
    sy = sticks[1];
  }
  const float mag = std::isfinite(sx) && std::isfinite(sy) ? std::hypot(sx, sy) : 0.0f;
  const uint32_t out = g_ro.hold.apply(flags, mag, foot, stock);
  if (out != flags) StoreU32(base, record + kRecordFlags, out);
  g_ro.last_out = out;
  g_ro.last_mag = mag;
  g_ro.layout = foot ? 1 : 0;
  LogRunOnly(now);
}

// ---- VR-HUD3: RDR1 cutscene modes - the state word and the R3 cycle (quest/xr/xr_cutscene_logic.h) ----
// RDR1 engine/GameXr.cpp:2924-2938: inside a cutscene R3 (the stick-click arbiter's single click: an L3+R3 recenter
// chord never cycles) cycles CINEMATIC -> FIRST PERSON -> SCREEN -> CINEMATIC and saves the row like the menu; a press
// begun before the cutscene does not count; debug.rdrvr.vr.cutscene.force N sets the row once per new value. Here:
// every record-0 poll, under both CONTROLS rows (before the CONTROLS GAME early return); the R3 bit is taken out of the
// record while a cutscene plays (it belongs to the cycle; GTA IV has no R3 action in cutscenes). Outside cutscenes the
// record is untouched. debug.gta4.vr_cutscene_off 1 = none of this (old behaviour); debug.gta4.vr_cutscene_force N
// (1 SCREEN, 2 CINEMATIC, 3 FIRST PERSON) = the RDR1 lever (the value seen at the first read is a baseline only).
struct CutsceneInput {
  StickClickArbiter arbiter;
  quest_cutscene::R3Cycle cycle;
  int64_t next_read_ms = 0;
  bool kill = false, have_force = false;
  int force_last = -1;
  bool was_active = false;
  uint64_t r3_taken = 0;
} g_cs;
void CutsceneStep(uint8_t* base, uint32_t record) {
  const uint64_t now = NowNs();
  const int64_t now_ms = int64_t(now / 1'000'000ull);
  if (now_ms >= g_cs.next_read_ms) {
    g_cs.next_read_ms = now_ms + 500;
    g_cs.kill = PropInt("debug.gta4.vr_cutscene_off", 0) == 1;
    quest_cutscene::g_kill.store(g_cs.kill, std::memory_order_relaxed);
    const int force = PropInt("debug.gta4.vr_cutscene_force", 0);
    if (!g_cs.have_force) {  // the launch value is a baseline (quest_test_prop.h LaunchBaseline rule)
      g_cs.have_force = true;
      g_cs.force_last = force;
    } else {
      const int v = quest_cutscene::ForceValue(force, g_cs.force_last);
      g_cs.force_last = force;
      if (v >= 0 && quest_xr::menu::SetAndSave("cutscenes", v, "debug.gta4.vr_cutscene_force"))
        __android_log_print(ANDROID_LOG_WARN, "GTA4Cutscene", "force %d -> CUTSCENES %s (saved)", force,
                            quest_cutscene::ModeName(v));
    }
    quest_cutscene::g_mode.store(quest_cutscene::ClampMode(quest_xr::menu::Setting("cutscenes", 1)),
                                 std::memory_order_relaxed);
  }
  const bool active = LoadU32(base, quest_cutscene::kCutsceneState) != 0;
  quest_cutscene::g_active.store(active, std::memory_order_relaxed);
  if (active != g_cs.was_active) {
    g_cs.was_active = active;
    __android_log_print(ANDROID_LOG_WARN, "GTA4Cutscene", "state %s (word %08x prep %08x) mode %s kill %d",
                        active ? "START" : "END", LoadU32(base, quest_cutscene::kCutsceneState),
                        LoadU32(base, quest_cutscene::kCutscenePrep),
                        quest_cutscene::ModeName(quest_cutscene::g_mode.load(std::memory_order_relaxed)), int(g_cs.kill));
  }
  const uint32_t flags = LoadU32(base, record + kRecordFlags);
  const ClickResult click = g_cs.arbiter.sample((flags & bit::L3) != 0, (flags & bit::R3) != 0, now);
  const bool paused = base[kPauseVisible] != 0;
  const bool cycling = active && !g_cs.kill && !paused && !quest_xr::menu::Visible();
  if (g_cs.cycle.Step((click.bits & bit::R3) != 0, cycling)) {
    const int cur = quest_cutscene::g_mode.load(std::memory_order_relaxed);
    const int next = quest_cutscene::NextMode(cur);
    quest_cutscene::g_mode.store(next, std::memory_order_relaxed);
    const bool saved = quest_xr::menu::SetAndSave("cutscenes", next, "R3 in a cutscene");
    quest_cutscene::g_r3_cycles.fetch_add(1, std::memory_order_relaxed);
    quest_cutscene::g_r3_ms.store(now_ms, std::memory_order_relaxed);
    __android_log_print(ANDROID_LOG_WARN, "GTA4Cutscene", "R3 cycle %llu: %s -> %s (saved %d)",
                        (unsigned long long)g_cs.cycle.cycles, quest_cutscene::ModeName(cur),
                        quest_cutscene::ModeName(next), int(saved));
  }
  // R3 belongs to the cycle while the cutscene plays (with L3 also down it stays: the L3+R3 recenter chord)
  if (active && !g_cs.kill && !paused && (flags & bit::R3) && !(flags & bit::L3)) {  // VR-MENU-NAV: not in the menu
    StoreU32(base, record + kRecordFlags, flags & ~bit::R3);
    ++g_cs.r3_taken;
  }
}

}  // namespace

// P1: the retail pad converter (r3 = controller record).
extern "C" void sub_828CC9D0(PPCContext& ctx, uint8_t* base) {
  const uint32_t record = ctx.r3.u32;
  __imp__sub_828CC9D0(ctx, base);
  quest_theater::PublishBase(base);  // VR-HUD2 A: the XR thread reads the pause / loading flags (one relaxed load)
  if (record != kRecord0) return;
  CutsceneStep(base, record);  // VR-HUD3: before the CONTROLS GAME early return (both CONTROLS rows)
  RefreshSettings();
  if (!g_controls.load(std::memory_order_relaxed)) {
    if (g_pad.on) {  // switched off: drop every latch, the next switch-on starts clean
      g_pad.drop();
      g_pad.on = false;
    }
    // VR parity C5: LOCOMOTION FREE RDR1 (vr_loco 3) under CONTROLS GAME: the stick's run band holds pad A (vr_act_run
    // 0 turns it off as for CONTROLS RDR1). Any other LOCOMOTION: nothing (as before).
    if (gta4_vr_loco::Mode() == 3 && g_run.load(std::memory_order_relaxed) != 0) {
      RunOnly(ctx, base, record);
    } else if (g_ro.on) {
      g_ro.on = false;
      g_ro.hold.reset();
    }
    return;
  }
  if (g_ro.on) {
    g_ro.on = false;
    g_ro.hold.reset();
  }
  if (!g_pad.on) {
    g_pad.on = true;
    g_pad.drop();
  }
  ++g_pad.polls;
  const uint64_t now = NowNs();
  const int64_t now_ms = int64_t(now / 1'000'000ull);
  // VR-MENU-NAV: in the game's own menu the record stays as the original built it from the pad (A select, B back, the
  // stick / D-pad / shoulders as sent by the XR menu route); every latch dropped, the next gameplay poll starts clean.
  if (GameMenuUp(base)) {
    ++g_pad.frontend;
    if (g_pad.latched) g_pad.drop();
    g_pad.have_time = false;
    LogPad(now);
    return;
  }
  // Context gate: only the cheats tick's thread with a fresh tick steps the mapper; anything else writes nothing
  // (the record stays as the original built it) and the latches are dropped.
  const ContextGate gate =
      GateContext(int(gettid()), gta4_quest_vr::g_tick_tid.load(std::memory_order_relaxed), now_ms,
                  gta4_quest_vr::g_tick_ms.load(std::memory_order_relaxed));
  if (gate != ContextGate::Ok) {
    ++g_pad.gate[unsigned(gate)];
    if (g_pad.latched) g_pad.drop();
    LogPad(now);
    return;
  }
  const uint32_t flags = LoadU32(base, record + kRecordFlags);
  const uint32_t time = LoadU32(base, kInputTime);
  // A second poll in the same game update (same input time, < 8 ms after the step: a game frame is >= 13.9 ms) gets
  // the same synthesized output (owned bits + the bits the step added) without stepping the state; an input time
  // that does not advance per frame cannot freeze the mapper.
  if (g_pad.have_time && time == g_pad.last_time && now - g_pad.last_step_ns < 8'000'000ull) {
    ++g_pad.dups;
    if (g_pad.last_added) ++g_pad.dup_added;
    StoreU32(base, record + kRecordFlags, DupOutput(flags, g_pad.last_out, g_pad.last_added));
    return;
  }
  g_pad.have_time = true;
  g_pad.last_time = time;
  g_pad.last_step_ns = now;

  // Context (plain reads + one cached read-only task query; any failure = Native, the stock pad).
  using namespace gta4_quest_vr;
  LayoutIn li;
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  li.ped = GuestPointer(ped);
  if (!li.ped) ++g_pad.noped;
  li.vehicle = li.ped && (LoadU32(base, ped + kPedFlags572) & kInVehicleBit) != 0;
  li.swimming = g_player_swimming.load(std::memory_order_relaxed);
  li.control = g_player_control.load(std::memory_order_relaxed);
  li.paused = base[kPauseVisible] != 0;
  const PhoneIn phone = ReadPhone(base);
  if (phone.created && !phone.movingOffscreen && !phone.renderRead) ++g_pad.phone_readfail;
  li.phone = PhoneActive(phone);
  li.vrMenu = quest_xr::menu::Visible();
  const Layout layout = LayoutFor(li);
  bool stock = false;
  if (layout == Layout::Foot) {
    const uint32_t intel = LoadU32(base, ped + kPedIntel);
    if (GuestPointer(intel)) {
      if (HasTask(base, intel + 736, kTaskCover)) {
        stock = true;
      } else {
        // The melee query walks the task tree with virtual calls: on this (tick) thread only, at most every 50 ms.
        if (intel != g_pad.melee_intel || now_ms - g_pad.melee_ms >= kMeleeEveryMs || now_ms < g_pad.melee_ms) {
          g_pad.melee = GuestCall(ctx, base, sub_82158F28, intel + 68, uint32_t(kTaskMelee)) != 0;
          g_pad.melee_ms = now_ms;
          g_pad.melee_intel = intel;
          ++g_pad.melee_calls;
        }
        stock = g_pad.melee;
      }
    }
  }
  // Stick magnitude: the record just built; the raw Touch stick only when the record is at rest.
  float sx = 0.0f, sy = 0.0f;
  if (RecordStick(base[record + kRecordConnected] != 0, base[record + kRecordAxisLX], base[record + kRecordAxisLY],
                  &sx, &sy)) {
    ++g_pad.stick_rec;
  } else {
    float sticks[4] = {};
    quest_xr::Sticks(sticks);
    sx = sticks[0];
    sy = sticks[1];
    if (sx != 0.0f || sy != 0.0f) ++g_pad.stick_xr;
  }

  // RDR1: the arbiter decides what the stick clicks are; the mapper sees its result.
  const ClickResult clicks =
      g_pad.arbiter.sample((flags & bit::L3) != 0, (flags & bit::R3) != 0, now);
  if (clicks.recenter) {
    quest_xr::RequestRecenter();
    ++g_pad.recenters;
  }
  MapIn in;
  in.ready = true;
  in.buttons = (flags & ~(bit::L3 | bit::R3)) | clicks.bits;
  in.stickX = sx;
  in.stickY = sy;
  in.layout = layout;
  in.now = now;
  in.stockFace = stock;
  g_pad.mapper.tuning.runHold = g_run.load(std::memory_order_relaxed) != 0;
  g_pad.mapper.tuning.xHoldBit = quest_xr::HolsterGrips() ? bit::LB : bit::DpadRight;
  const uint32_t mapped_in = flags & ~(bit::L3 | bit::R3);
  const uint32_t out = g_pad.mapper.apply(in, mapped_in);
  StoreU32(base, record + kRecordFlags, out);
  g_pad.last_out = out;
  g_pad.last_added = MapperAdded(mapped_in, out);
  g_pad.latched = true;
  g_pad.layout = layout == Layout::Foot ? 1 : 0;
  g_pad.last_mag = std::isfinite(sx) && std::isfinite(sy) ? std::hypot(sx, sy) : 0.0f;
  LogPad(now);
}

// P2: cover entry by button (pre-hook).
extern "C" void sub_823C91E8(PPCContext& ctx, uint8_t* base) {
  RefreshSettings();
  const bool block = g_cover_block.load(std::memory_order_relaxed) != 0;
  if (!block) {
    __imp__sub_823C91E8(ctx, base);
    return;
  }
  const uint64_t now = NowNs();
  ++g_cover.calls;
  const uint32_t ped = ctx.r4.u32;
  const bool forced = (ctx.r5.u32 & 0xFF) != 0 || (ctx.r7.u32 & 0xFF) != 0;
  const bool buffered = CoverBufferedCall(ctx.lr, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
  const uint32_t player = gta4_quest_vr::PedPointer(base, gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed));
  const bool local = GuestPointer(ped) && ped == player;
  bool read_ok = true, in_cover = false;
  uint32_t control = 0;
  if (local) {
    const uint32_t intel = LoadU32(base, ped + kPedIntel);
    read_ok = GuestPointer(intel);
    if (read_ok) in_cover = HasTask(base, intel + 736, kTaskCover);
    if (read_ok) {
      control = GuestCall(ctx, base, sub_823CF688, ped, 0);  // the function's own first call (24.cpp:50401)
      read_ok = GuestPointer(control);
    }
    if (g_cover.tracker.sample(in_cover ? 1 : 0)) {
      ++g_cover.entries;
      ++g_cover.entries_while_off;  // leak detector: entered while the block was on (scripts / forced count too)
      LogCover(now, true);
    }
  }
  const CoverVerdict v = CoverDecide(true, read_ok, local, in_cover, forced, buffered);
  ++g_cover.verdict[unsigned(v)];
  if (v == CoverVerdict::Buffered) {
    // The buffered button request (sub_82423078 -> ped+576 0x40000000 -> sub_823CCAE0, which already cleared the bit):
    // answer "no cover" without the original; the caller then runs its normal path (24.cpp:59320 -> loc_823CCB64).
    ++g_cover.buffered_blocked;
    LogCover(now, true);
    ctx.r3.u64 = 0;
    return;
  }
  IoSaved saved;
  unsigned char* rec = nullptr;
  if (v == CoverVerdict::Filter) {
    rec = base + control + kCoverRecord;
    const bool fresh = ioDown(rec) && !g_cover.raw_down;
    g_cover.raw_down = ioDown(rec);
    saved = FilterSave(rec);  // b2 / b3 only; the original reads them right after
    if (saved.saved) ++g_cover.frames_blocked;
    if (fresh) {
      ++g_cover.presses_blocked;
      LogCover(now, true);
    }
  } else if (local && read_ok && control) {
    const unsigned char* r = base + control + kCoverRecord;
    const bool fresh = ioDown(r) && !g_cover.raw_down;
    g_cover.raw_down = ioDown(r);
    if (fresh) ++g_cover.presses_passed;
  }
  LogCover(now, false);
  __imp__sub_823C91E8(ctx, base);
  // Every other reader of the record sees the true button again (no fake fresh edge per frame of a held grip).
  if (rec && FilterRestore(rec, saved)) ++g_cover.restored;
}

// VR-MENU-NAV: the poll's frontend context from gta4_input_hooks.cpp sub_828CCD60 (after CaptureEpoch), for the XR
// thread's menu route (quest_frontend_pad.h) and GameMenuUp above. One line per change (human rate).
void Gta4VrFrontendNote(bool frontend_active, bool map_active, bool pause_visible, uint32_t screen) {
  const uint32_t word = quest_frontend_pad::GameWord(frontend_active, map_active, pause_visible, screen);
  static uint32_t old = 0;  // the game thread's last word (this function's only caller is the pad poll)
  const uint32_t prev = old;
  old = word;
  quest_xr::SetGameFrontend(word);
  static bool primed = false;
  constexpr uint32_t kFlags = quest_frontend_pad::kGameFrontend | quest_frontend_pad::kGameMap | quest_frontend_pad::kGamePause;
  if (!primed || ((prev ^ word) & kFlags) != 0) {
    primed = true;
    __android_log_print(ANDROID_LOG_WARN, "GTA4Act",
                        "frontend: %s (upstream frontend_active %d map %d pause visible %d screen %u) controls %d | P1 "
                        "frontend polls %llu runonly %llu",
                        frontend_active ? "ON" : "OFF", int(frontend_active), int(map_active), int(pause_visible), screen,
                        g_controls.load(std::memory_order_relaxed), (unsigned long long)g_pad.frontend,
                        (unsigned long long)g_ro.frontend);
  }
}
