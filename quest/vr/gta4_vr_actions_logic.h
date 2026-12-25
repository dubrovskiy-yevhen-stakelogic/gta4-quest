// ACTIONS: the RDR1 VR on-foot control scheme, pure logic (no guest memory). Host-tested by
// quest/vr/tests/vr_actions_tests.cpp (bash quest/vr/tests/run_vr_actions_tests.sh), including an oracle that runs the
// ORIGINAL RDR1 rdrvr::vr::controls::Mapper next to this port on random input.
//
// Ported verbatim from RDR1 (native\src\vr):
//   VrControls.h:71-115   StickClickArbiter (L3 / R3 clicks, the L3+R3 recenter chord, 150 / 600 / 120 ms)
//   VrControls.h:216-226  Tuning (moveMin 0.25, neutralMax 0.20, neutralHold 200 ms, armWindow 1500 ms, pump 2/1,
//                         crouchPulse 2, inventoryHold 500 ms, tapPulse 3)
//   VrControls.h:313-500  Mapper::apply for the Foot layout: latch-on-press, A = jump, L3 = sprint toggle (Off / Armed /
//                         On, A pump 2 down / 1 up while the stick is deflected), R3 = crouch pulse, X tap = D-pad up
//                         pulse on release, X held >= 500 ms = the "inventory" bit while held; the lasso-minigame stock
//                         face route is our stockFace (cover / melee: the stock pad).
//   VrCover.h:106-139     ioDown / ioWasDown / filterIoValue / EntryTracker (AUTO COVER OFF).
// Removed (no GTA IV equivalent): Mounted / Gameplay layouts, Dead Eye and its LT + R3 routes, lasso remap, teleport,
// the reload consumer, the R3 diagnostic ring, the jump latency stats.
// GTA IV glue (the adaptations, each named in the doc):
//   - bits are the retail controller record's internal flags (sub_828CC9D0, gta4_recomp.71.cpp:8904..9420);
//   - kOwned = A|B|X|Y|L3|R3 (RDR1 "mapped" also owns DpadUp / Select: here the VR menu layer's D-pad / Back pass);
//   - Touch A -> pad X (GTA IV jump), sprint pump on pad A (GTA IV sprint taps), R3 -> pad L3 pulse (GTA IV duck
//     toggle), X tap -> D-pad up (GTA IV phone, the same bit as the RDR1 whistle), X hold -> D-pad right (GTA IV next
//     weapon; RDR1 Select = inventory, the Touch controllers have no Select and GTA IV Back = camera mode);
//   - Native layout: the stock pad, no X-hold bit (RDR1 adds Select in menus; GTA IV D-pad right in a car = radio);
//   - RunHold (lever, not RDR1): GTA IV's full stick is a walk; the run is pad A held. With the lever on, the stick
//     beyond runOn (0.65, RDR1 VrLocomotion walk edge) holds pad A until it falls below runOff (0.55).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace gta4_vr_actions {

// Retail controller record flags (record + 4), sub_828CC9D0: XInput mask -> internal bit.
namespace bit {
inline constexpr uint32_t LT = 0x1, RT = 0x2, LB = 0x4, RB = 0x8, Y = 0x10, B = 0x20, A = 0x40, X = 0x80, Back = 0x100,
                          L3 = 0x200, R3 = 0x400, Start = 0x800, DpadUp = 0x1000, DpadRight = 0x2000,
                          DpadDown = 0x4000, DpadLeft = 0x8000;
inline constexpr uint32_t kOwned = A | B | X | Y | L3 | R3;  // the only bits the mapper owns
}  // namespace bit

inline constexpr uint64_t ms(uint64_t v) noexcept { return v * 1'000'000ull; }

// ======================================= stick clicks (VrControls.h:62-115) =======================================
struct ClickTiming {
  uint64_t window{ms(150)}, recenterHold{ms(600)}, minPulse{ms(120)};
};
struct ClickResult {
  uint32_t bits{};  // bit::L3 / bit::R3
  bool recenter{};
};
struct ClickCounters {
  uint64_t clicksL{}, clicksR{}, chords{}, recenters{}, chordsAborted{}, clickResets{};
};
class StickClickArbiter {
 public:
  enum class Side : uint8_t { Up, Pending, Active, Consumed, Blocked };
  ClickCounters c{};

 private:
  struct State {
    Side st{Side::Blocked};
    uint64_t t0{}, until{};
  };
  std::array<State, 2> s_{};
  uint64_t chordStart_{};
  bool chordFired_{}, chordLive_{};
  uint64_t last_{};

 public:
  void invalidate() noexcept {
    for (auto& s : s_) {
      s.st = Side::Blocked;
      s.t0 = s.until = 0;
    }
    chordStart_ = 0;
    chordFired_ = chordLive_ = false;
    last_ = 0;
    ++c.clickResets;
  }
  Side side(unsigned i) const noexcept { return s_[i & 1].st; }
  ClickResult sample(bool left, bool right, uint64_t now, const ClickTiming& t = {}) noexcept {
    ClickResult out{};
    if (!now || (last_ && now < last_)) {
      invalidate();
      return out;
    }
    last_ = now;
    const bool phys[2]{left, right};
    for (unsigned i = 0; i < 2; ++i)
      if (s_[i].st == Side::Up && phys[i]) {
        s_[i].st = Side::Pending;
        s_[i].t0 = now;
      }
    if (s_[0].st == Side::Pending && s_[1].st == Side::Pending && phys[0] && phys[1]) {
      s_[0].st = s_[1].st = Side::Consumed;
      chordStart_ = now;
      chordFired_ = false;
      chordLive_ = true;
      ++c.chords;
    }
    for (unsigned i = 0; i < 2; ++i) {
      auto& s = s_[i];
      switch (s.st) {
        case Side::Blocked:
        case Side::Consumed:
          if (!phys[i]) s.st = Side::Up;
          break;
        case Side::Pending:
          if (!phys[i] || now - s.t0 >= t.window) {
            s.st = Side::Active;
            s.until = now + t.minPulse;
            ++(i ? c.clicksR : c.clicksL);
          }
          break;
        case Side::Active:
          if (!phys[i] && now >= s.until) s.st = Side::Up;
          break;
        case Side::Up:
          break;
      }
    }
    if (chordLive_) {
      const bool both = s_[0].st == Side::Consumed && s_[1].st == Side::Consumed && phys[0] && phys[1];
      if (both && !chordFired_ && now - chordStart_ >= t.recenterHold) {
        chordFired_ = true;
        out.recenter = true;
        ++c.recenters;
      }
      if (!both) {
        if (!chordFired_) ++c.chordsAborted;
        chordLive_ = false;
      }
    }
    if (s_[0].st == Side::Active) out.bits |= bit::L3;
    if (s_[1].st == Side::Active) out.bits |= bit::R3;
    return out;
  }
};

// ======================================= layout mapper (VrControls.h:117-500) =======================================
enum class Layout : uint8_t { Native, Foot };
// Native: no player / in a vehicle / swimming / no control / pause / phone / VR menu. Foot: the player on foot (air and
// ragdoll included, as RDR1 keeps player state 2 there).
struct LayoutIn {
  bool ped{}, vehicle{}, swimming{}, control{}, paused{}, phone{}, vrMenu{};
};
inline Layout LayoutFor(const LayoutIn& in) noexcept {
  if (!in.ped || in.vehicle || in.swimming || !in.control || in.paused || in.phone || in.vrMenu) return Layout::Native;
  return Layout::Foot;
}

// Phone gate: the upstream predicate gta4_input_hooks.cpp ReadPhoneVisibilityContext / PhoneOwnsKeyboard (:745-765):
// created [0x831D4DD4] && !moving offscreen [0x831D534C] && the render object's byte +17 == 0. GTA IV adaptation of
// fail closed: a created phone whose render object cannot be read (index >= 64, null / bad pointer) counts as the phone
// (Native = the stock pad), where upstream says "not visible".
struct PhoneIn {
  bool created{}, movingOffscreen{}, renderRead{}, renderVisible{};
};
inline constexpr bool PhoneActive(const PhoneIn& p) noexcept {
  if (!p.created || p.movingOffscreen) return false;
  return !p.renderRead || p.renderVisible;
}

// Lever defaults: the ONE place for the prop-only levers. The two menu switches (CONTROLS, AUTO COVER) keep their one
// place in quest/xr/quest_menu.cpp ("VR ACTIONS (RDR1 port)" block, default GAME / NATIVE = OFF).
//   vr_act_run  RunHold (OUR GTA IV adaptation, not RDR1): on whenever CONTROLS RDR1 is on unless the prop says 0.
//   vr_act_log  GTA4Act / GTA4Cover lines while a switch is on (nothing is ever logged with both switches off).
// Tuning::runHold below stays false = the pure RDR1 mapper (the oracle compares against it); the runtime overwrites it
// at every step from vr_act_run.
inline constexpr int kDefaultActRun = 1;
inline constexpr int kDefaultActLog = 1;

struct Tuning {
  float moveMin{0.25f};
  float neutralMax{0.20f};
  uint64_t neutralHold{ms(200)};
  uint64_t armWindow{ms(1500)};
  unsigned pumpDown{2}, pumpUp{1};
  unsigned crouchPulse{2};
  uint64_t inventoryHold{ms(500)};
  // X held on foot: next weapon; LB ("accept", "pick up") while the holsters own both grips - no other button gives it then
  uint32_t xHoldBit{bit::DpadRight};
  unsigned tapPulse{3};
  // GTA IV RunHold (lever, ours, not RDR1): pad A held from runOn down to runOff. false here = RDR1; runtime value =
  // debug.gta4.vr_act_run (kDefaultActRun).
  bool runHold{false};
  float runOn{0.65f}, runOff{0.55f};
};
struct MapIn {
  bool ready{};
  uint32_t buttons{};  // the record's flags as the game built them (physical pad)
  float stickX{}, stickY{};
  Layout layout{Layout::Native};
  uint64_t now{};
  bool stockFace{};  // cover / melee: face buttons and stick clicks are the stock pad, no sprint (RDR1 lassoMinigame)
};
enum class Sprint : uint8_t { Off, Armed, On };
inline constexpr std::array<const char*, 3> kSprintNames{"OFF", "ARMED", "ON"};

struct MapCounters {
  uint64_t updates{}, jumpPresses{}, sprintToggles{}, sprintPumps{}, sprintOnFrames{}, sprintEndsNeutral{},
      sprintEndsContext{}, sprintArmExpired{}, crouchPulses{}, notReady{}, stockFrames{}, stockPresses{}, xTaps{},
      xHolds{}, runFrames{}, runStarts{};
  std::array<uint64_t, 2> layoutFrames{};
};

class Mapper {
  struct Latch {
    bool held{};
    uint32_t out{};
  };
  std::array<Latch, 6> latch_{};  // A B X Y L3 R3
  Sprint sprint_{Sprint::Off};
  uint64_t armedUntil_{}, neutralSince_{};
  unsigned pump_{}, crouch_{};
  bool xPending_{}, xDeferred_{};
  uint64_t xSince_{};
  uint32_t xTapBit_{}, tapBit_{};
  unsigned tap_{};
  bool run_{};
  void endSprint(uint64_t* reason) noexcept {
    if (sprint_ != Sprint::Off && reason) ++*reason;
    sprint_ = Sprint::Off;
    pump_ = 0;
    neutralSince_ = 0;
  }

 public:
  Tuning tuning{};
  MapCounters c{};
  Sprint sprint() const noexcept { return sprint_; }
  bool running() const noexcept { return run_; }
  void reset() noexcept {
    latch_ = {};
    endSprint(nullptr);
    crouch_ = 0;
    xPending_ = xDeferred_ = false;
    tap_ = 0;
    run_ = false;
  }
  // Returns the new flag word: bits outside bit::kOwned are passed unchanged.
  uint32_t apply(const MapIn& in, uint32_t buttons) noexcept {
    ++c.updates;
    if (!in.ready) {
      if (sprint_ != Sprint::Off) endSprint(&c.sprintEndsContext);
      latch_ = {};
      crouch_ = 0;
      xPending_ = xDeferred_ = false;
      tap_ = 0;
      run_ = false;
      ++c.notReady;
      return buttons & ~bit::kOwned;
    }
    const auto L = in.layout;
    ++c.layoutFrames[L == Layout::Foot ? 1 : 0];
    const float mag = std::isfinite(in.stickX) && std::isfinite(in.stickY) ? std::hypot(in.stickX, in.stickY) : 0.f;
    static constexpr uint32_t touch[6]{bit::A, bit::B, bit::X, bit::Y, bit::L3, bit::R3};
    bool rising[6]{}, falling[6]{};
    for (unsigned i = 0; i < 6; ++i) {
      const bool down = (in.buttons & touch[i]) != 0;
      auto& l = latch_[i];
      if (down && !l.held) {
        l.held = true;
        rising[i] = true;
        l.out = 0;
      } else if (!down && l.held) {
        l.held = false;
        falling[i] = true;
        l.out = 0;
      }
    }
    const bool foot = L == Layout::Foot;
    const bool stock = foot && in.stockFace;
    if (stock) ++c.stockFrames;
    // A: jump (pad X) on foot; stock A in cover / melee and in Native
    if (rising[0] && stock) {
      latch_[0].out = bit::A;
      ++c.stockPresses;
    } else if (rising[0]) {
      latch_[0].out = foot ? bit::X : bit::A;
      if (foot) ++c.jumpPresses;
    }
    if (rising[1]) latch_[1].out = bit::B;
    // X: tap = D-pad up pulse on release (phone); hold = D-pad right while held (next weapon); stock in cover / Native
    if (rising[2] && stock) {
      latch_[2].out = bit::X;
      xPending_ = false;
      ++c.stockPresses;
    } else if (rising[2]) {
      xPending_ = foot;  // Native: stock X, no hold bit (GTA IV adaptation)
      xDeferred_ = foot;
      xSince_ = in.now;
      xTapBit_ = bit::DpadUp;
      latch_[2].out = xDeferred_ ? 0 : bit::X;
    }
    if (xPending_ && latch_[2].held && in.now >= xSince_ && in.now - xSince_ >= tuning.inventoryHold) {
      xPending_ = false;
      latch_[2].out = tuning.xHoldBit;
      ++c.xHolds;
    } else if (xPending_ && falling[2]) {
      xPending_ = false;
      ++c.xTaps;
      if (xDeferred_) {
        tapBit_ = xTapBit_;
        tap_ = tuning.tapPulse;
      }
    }
    if (rising[3]) latch_[3].out = bit::Y;
    // L3: sprint toggle on foot
    if (rising[4] && stock)
      latch_[4].out = bit::L3;
    else if (rising[4]) {
      if (foot) {
        ++c.sprintToggles;
        if (sprint_ == Sprint::Off) {
          sprint_ = mag >= tuning.moveMin ? Sprint::On : Sprint::Armed;
          armedUntil_ = in.now + tuning.armWindow;
          neutralSince_ = 0;
          pump_ = 0;
        } else
          endSprint(nullptr);
        latch_[4].out = 0;
      } else
        latch_[4].out = bit::L3;
    }
    // R3: crouch (pad L3 pulse) on foot; the R3 bit never reaches the game on foot
    if (rising[5]) {
      if (!foot || stock)
        latch_[5].out = bit::R3;
      else {
        latch_[5].out = 0;
        crouch_ = tuning.crouchPulse;
        ++c.crouchPulses;
      }
    }
    // Sprint state
    if (sprint_ != Sprint::Off && (!foot || stock)) endSprint(&c.sprintEndsContext);
    if (sprint_ == Sprint::Armed) {
      if (mag >= tuning.moveMin)
        sprint_ = Sprint::On;
      else if (in.now >= armedUntil_) {
        sprint_ = Sprint::Off;
        ++c.sprintArmExpired;
      }
    }
    if (sprint_ == Sprint::On) {
      if (mag < tuning.neutralMax) {
        if (!neutralSince_)
          neutralSince_ = in.now ? in.now : 1;
        else if (in.now - neutralSince_ >= tuning.neutralHold)
          endSprint(&c.sprintEndsNeutral);
      } else
        neutralSince_ = 0;
    }
    uint32_t out = buttons & ~bit::kOwned;
    for (const auto& l : latch_)
      if (l.held) out |= l.out;
    if (sprint_ == Sprint::On) {
      ++c.sprintOnFrames;
      if (mag >= tuning.moveMin) {
        const unsigned period = tuning.pumpDown + tuning.pumpUp;
        if (pump_ % period < tuning.pumpDown) {
          out |= bit::A;
          if (pump_ % period == 0) ++c.sprintPumps;
        }
        ++pump_;
      } else
        pump_ = 0;
    }
    // RunHold (GTA IV lever): the stick's run band holds pad A while no sprint pumps.
    const bool runAllowed = tuning.runHold && foot && !stock && sprint_ != Sprint::On;
    const bool was = run_;
    run_ = runAllowed && (run_ ? mag >= tuning.runOff : mag >= tuning.runOn);
    if (run_) {
      out |= bit::A;
      ++c.runFrames;
      if (!was) ++c.runStarts;
    }
    if (crouch_) {
      out |= bit::L3;
      --crouch_;
    }
    if (tap_) {
      out |= tapBit_;
      --tap_;
    }
    return out;
  }
};

// ======================================= AUTO COVER OFF (VrCover.h:104-139) =======================================
// GTA IV action record (control + 2328 + 12 * action): b0 = polarity, b1 = stamp, b2 = this update, b3 = previous;
// pressed = ((b2 ^ b0) & 0xFF) > 127, as sub_823C91E8 tests COVER (action 28, control + 2664..2667) - the rage::ioValue
// layout of RDR1.
inline constexpr bool ioDown(const unsigned char* v) noexcept { return ((v[0] ^ v[2]) & 0x80u) != 0; }
inline constexpr bool ioWasDown(const unsigned char* v) noexcept { return ((v[0] ^ v[3]) & 0x80u) != 0; }
struct IoFilter {
  bool down{}, newPress{}, modified{};
};
inline IoFilter filterIoValue(unsigned char* v) noexcept {
  IoFilter r{};
  r.down = ioDown(v);
  r.newPress = r.down && !ioWasDown(v);
  if (r.down || ioWasDown(v)) {
    v[2] = v[0];
    v[3] = v[0];
    r.modified = true;
  }
  return r;
}
// sub_823C91E8(r3 task, r4 ped, r5 force, r6, r7 force2) pre-hook verdict. Only the local player's button entry is
// filtered: in cover already (task 1054: leaving cover is the same function's other path) or a forced call (r5 / r7,
// scripts and tasks) passes; any failed read passes (fail closed = the stock game).
// The BUFFERED button route is blocked too (RDR1 VrCover.h requestVerdict Route::Task -> Block). Readers of the COVER
// record in generated/: sub_823C91E8 itself (24.cpp:50450), sub_82423078 (27.cpp:55687, player, task state <= 11: a
// fresh press sets ped+576 |= 0x40000000) and sub_824A8960 (32.cpp:44250: a task interrupt, ped+576 |= 2, returns 1; it
// neither calls sub_823C91E8 nor sets 0x40000000 = not a cover entry, passed stock). sub_823CCAE0 turns the 0x40000000
// request into sub_823C91E8(task, ped, r5 0, r6 0, r7 1) at lr 0x823CCB5C after clearing the bit; that call (buffered =
// the caller's lr and r5 = r6 = 0, r7 != 0) is answered 0 ("no cover") without the original.
inline constexpr uint32_t kBufferedCoverLr = 0x823CCB5C;
inline constexpr bool CoverBufferedCall(uint64_t lr, uint32_t r5, uint32_t r6, uint32_t r7) noexcept {
  return lr == kBufferedCoverLr && (r5 & 0xFF) == 0 && (r6 & 0xFF) == 0 && (r7 & 0xFF) != 0;
}
enum class CoverVerdict : uint8_t { Off, ReadFail, NotLocal, Busy, Forced, Filter, Buffered };
inline constexpr std::array<const char*, 7> kCoverVerdictNames{"off",    "readfail", "notlocal", "busy",
                                                               "forced", "filter",   "buffered"};
inline constexpr CoverVerdict CoverDecide(bool block, bool readOk, bool local, bool inCover, bool forced,
                                          bool buffered = false) noexcept {
  if (!block) return CoverVerdict::Off;
  if (!readOk) return CoverVerdict::ReadFail;
  if (!local) return CoverVerdict::NotLocal;
  if (inCover) return CoverVerdict::Busy;
  if (buffered) return CoverVerdict::Buffered;
  if (forced) return CoverVerdict::Forced;
  return CoverVerdict::Filter;
}
// The filter's b2 / b3 are put back after the original ran (only if nobody rewrote them), so every other reader of the
// record (before or after the hook, this update or the next roll) sees the true button: no fake fresh edge per frame of a
// held grip, no edge when the switch goes back to NATIVE.
struct IoSaved {
  unsigned char b2{}, b3{}, w2{}, w3{};
  bool saved{};
};
inline IoSaved FilterSave(unsigned char* v) noexcept {
  IoSaved s{v[2], v[3], 0, 0, false};
  if (filterIoValue(v).modified) {
    s.w2 = v[2];
    s.w3 = v[3];
    s.saved = true;
  }
  return s;
}
inline bool FilterRestore(unsigned char* v, const IoSaved& s) noexcept {
  if (!s.saved || v[2] != s.w2 || v[3] != s.w3) return false;
  v[2] = s.b2;
  v[3] = s.b3;
  return true;
}
struct EntryTracker {
  uint8_t last{};
  bool primed{};
  bool sample(uint8_t inCover) noexcept {
    const bool edge = primed && !last && inCover;
    last = inCover;
    primed = true;
    return edge;
  }
  void reset() noexcept {
    last = 0;
    primed = false;
  }
};

// ======================================= P1 glue (gta4_vr_actions.cpp), host-tested =================================
// what the mapper ADDED outside kOwned at a step (X-tap D-pad up pulse, X-hold D-pad right, ...). A second poll in the
// same game update re-applies the whole synthesized output: its own non-owned bits, the owned bits of the step and the
// added bits.
inline constexpr uint32_t MapperAdded(uint32_t in, uint32_t out) noexcept { return out & ~bit::kOwned & ~in; }
inline constexpr uint32_t DupOutput(uint32_t flags, uint32_t lastOut, uint32_t lastAdded) noexcept {
  return (flags & ~bit::kOwned) | (lastOut & bit::kOwned) | lastAdded;
}

// the left stick from the pad record just built (sub_828CC9D0, gta4_recomp.71.cpp:9100-9121: +12 = (LX >> 8)
// + 128, +13 = ~((LY >> 8) + 128); sub_828CAB90 resets both to 128 each poll; +36 = connected). Works for the Touch, a
// Bluetooth pad, pad_inject and the ghost replay. Returns false (= no axes: the caller falls back to quest_xr::Sticks)
// when the record is not connected or both axes are within one count of rest.
inline bool RecordStick(bool connected, uint8_t b12, uint8_t b13, float* x, float* y) noexcept {
  const int ix = int(b12) - 128;   // -128..127
  const int iy = 127 - int(b13);  // up = +, -128..127
  if (!connected || (std::abs(ix) <= 1 && std::abs(iy) <= 1)) return false;
  *x = std::clamp(float(ix) / 127.0f, -1.0f, 1.0f);
  *y = std::clamp(float(iy) / 127.0f, -1.0f, 1.0f);
  return true;
}

// P1 makes its one guest call (the melee task query) and steps the mapper only on the thread of the cheats tick
// (IS_PLAYER_PLAYING, the script / game thread) while that tick is fresh (scripts run = not loading); any other poll
// writes nothing and is counted. The melee query is cached for kMeleeEveryMs between game frames.
enum class ContextGate : uint8_t { Ok, NoTick, Stale, Foreign };
inline constexpr std::array<const char*, 4> kContextGateNames{"ok", "notick", "stale", "foreign"};
inline constexpr int64_t kTickFreshMs = 250, kMeleeEveryMs = 50;
inline constexpr ContextGate GateContext(int tid, int tickTid, int64_t nowMs, int64_t tickMs) noexcept {
  if (!tickTid || !tickMs) return ContextGate::NoTick;
  const int64_t age = nowMs - tickMs;  // a tick stamped right after our clock read is a few us in the future
  if (age > kTickFreshMs || age < -kTickFreshMs) return ContextGate::Stale;
  if (tid != tickTid) return ContextGate::Foreign;
  return ContextGate::Ok;
}

// ======================= VR parity C5 (A3): RunHold under CONTROLS GAME for LOCOMOTION FREE RDR1 =====================
// OUR GTA IV adaptation, not RDR1 (RDR1's stick runs by itself; GTA IV's full stick is a walk, its run = pad A held).
// With LOCOMOTION FREE RDR1 (debug.gta4.vr_loco 3) and CONTROLS GAME the stick's run band holds pad A exactly like the
// mapper's RunHold (runOn 0.65 / runOff 0.55, Foot layout, not in cover / melee), and nothing else of the RDR1 scheme
// runs: every other bit stays the stock pad. A physical A press while the hold is on gets ONE poll of A up (the press
// edge the game's sprint counts: GTA IV sprints by tapping A), then A is held again.
struct GameRunCounters {
  uint64_t polls{}, starts{}, frames{}, taps{};
};
class GameRunHold {
  bool run_{}, physPrev_{};

 public:
  GameRunCounters c{};
  bool running() const noexcept { return run_; }
  void reset() noexcept { run_ = physPrev_ = false; }
  uint32_t apply(uint32_t flags, float mag, bool foot, bool stock, const Tuning& t = {}) noexcept {
    ++c.polls;
    const bool phys = (flags & bit::A) != 0;
    const bool was = run_;
    run_ = foot && !stock && std::isfinite(mag) && (run_ ? mag >= t.runOff : mag >= t.runOn);
    uint32_t out = flags;
    if (run_) {
      ++c.frames;
      if (!was) ++c.starts;
      out |= bit::A;
      if (phys && !physPrev_) {
        out &= ~bit::A;
        ++c.taps;
      }
    }
    physPrev_ = phys;
    return out;
  }
};

}  // namespace gta4_vr_actions
