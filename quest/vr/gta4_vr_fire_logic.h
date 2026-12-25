// WPN FIRE: the trigger of a VR-held firearm like RDR1 VR. Pure, std only (host test quest/vr/tests/vr_fire_tests.cpp,
// run_vr_fire_tests.sh); the glue is quest/vr/gta4_vr_weapon.cpp (camera hook = FIRE AIM, the game's pad read = the
// SEMI-AUTO gate, the shot pre-hooks = the shot events).
//
// 1. FIRE AIM (the shot waited for the arm raise). GTA IV fires a firearm on RT from two states: aiming (the weapon is up)
//    or not aiming, where the held fire button first takes the ped into the aim / fire state (the raise) and only then
//    fires. The game's "is the player aiming" query sub_823C5948 = sub_823C4510 (pad control 6 = LT, pad+2400/2402 vs the
//    threshold) || sub_823C4728 (LT in its band) || sub_823C47D0 (the FORCED AIM bit: ped+580 & 0x10000000 while the
//    current weapon's info+4 slot is not 0 / 6). SET_PLAYER_FORCED_AIM (native sub_825B65C8) writes exactly that bit
//    (playerinfo+1400 = the ped; rlwimi 28,3,3 = 0x10000000 at +580). RDR1 VR holds its force aim (sagPlayerHandle::
//    SetForcePlayerAimMode, player+0x3bc bit1) all the time a firearm is in a VR hand (VrHolsters.h:273-274 ForceAim::Held
//    default, :2209-2213 want, :2233-2237 set / foreign / drop, :2198 lost externally): the gun is always up, the trigger
//    fires at once. AimWant / AimStep below are that port onto ped+580 bit 0x10000000.
// 2. SEMI-AUTO (a held trigger kept firing a pistol). GTA IV's fire input for the on-foot gun is a LEVEL test: sub_823C4640
//    = max(pad control 4, control 5) >= the threshold (pad+2376/2378, +2388/2390); the control's previous-value byte
//    (+3: pad+2379 / +2391) is read nowhere in the generated code, so a held RT keeps re-firing every weapon at the game's
//    rate, the pistol too. RDR1 fires one shot per trigger press for its guns (VrHammer.h:3 "one RT pulse per press -
//    holding never repeats", the press = trigger >= .55 / released < .45, VrHolsters.h:1299; re-armed at <= .15,
//    VrHolsters.h:159 triggerRearm, :1295-1296). Gate below: for a semi-automatic weapon the game sees RT from the press
//    edge until the game's shot is seen (or kFireWindowMs), then RT 0 until the trigger is re-armed; automatics (micro
//    SMG, SMG, AK-47, M4) get the physical trigger (the game's own auto fire).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace gta4_vr_fire {

// ---- RDR1 constants (VrHolsters.h, read-only reference; the runner guards these lines) ----
constexpr float kTriggerDown = .55f;     // VrHolsters.h:1299 fire>=(logical_[1]?.45f:.55f)
constexpr float kTriggerUp = .45f;       // (the same line: held while >= .45)
constexpr float kTriggerRearm = .15f;    // VrHolsters.h:159 triggerRearm=.15f
constexpr float kTriggerActive = .08f;   // VrHolsters.h:165 triggerActive=.08f
constexpr int64_t kTriggerAimHoldMs = 1500;  // VrHolsters.h:166 triggerAimHoldNs=1'500'000'000
// Ours: the longest the game sees RT for one semi press without a shot (the gun not ready: reload, the fire interval,
// FIRE AIM OFF = the raise). A press that gets no shot by then is "lost" (RDR1: one action = one pulse, no retries).
constexpr int64_t kFireWindowMs = 700;
// Ours: the shot pre-hooks are called per fire call; calls closer than this are one shot event (a shotgun's pellets).
constexpr int64_t kShotCoalesceMs = 40;

constexpr uint8_t ToByte(float v) { return uint8_t(std::clamp(v, 0.f, 1.f) * 255.f + .5f); }
constexpr uint8_t kRtDown = ToByte(kTriggerDown);   // 140
constexpr uint8_t kRtUp = ToByte(kTriggerUp);       // 115
constexpr uint8_t kRtRearm = ToByte(kTriggerRearm); // 38

// ---- the weapon in the hand (CWeapon+20 type; = gta4_vr_weapon_aim.h Firearm) ----
enum Class : int { kClassNone = 0, kClassSemi = 1, kClassAuto = 2 };
// 7 pistol, 9 desert eagle, 10 pump shotgun, 11 combat shotgun, 16 combat sniper, 17 sniper rifle, 18 RPG: one shot per
// press. 12 micro SMG, 13 SMG, 14 AK-47, 15 M4: automatic.
inline int ClassOf(int type) {
  switch (type) {
    case 7: case 9: case 10: case 11: case 16: case 17: case 18: return kClassSemi;
    case 12: case 13: case 14: case 15: return kClassAuto;
    default: return kClassNone;
  }
}
inline const char* ClassName(int c) { return c == kClassSemi ? "SEMI" : c == kClassAuto ? "AUTO" : "NONE"; }

// ---- settings: VR menu row (index) or a set debug.gta4.* prop (wins) ----
enum AimMode : int { kAimOff = 0, kAimHeld = 1, kAimTrigger = 2 };  // menu FIRE AIM: OFF / HELD / TRIGGER
inline const char* AimModeName(int m) { return m == kAimHeld ? "HELD" : m == kAimTrigger ? "TRIGGER" : "OFF"; }
// prop: "0" / "off", "1" / "held", "2" / "trigger"; anything else / empty = the row.
inline int ResolveAim(const char* prop, int row) {
  if (prop && prop[0]) {
    if (!std::strcmp(prop, "0") || !std::strcmp(prop, "off")) return kAimOff;
    if (!std::strcmp(prop, "1") || !std::strcmp(prop, "held")) return kAimHeld;
    if (!std::strcmp(prop, "2") || !std::strcmp(prop, "trigger")) return kAimTrigger;
  }
  return row >= kAimOff && row <= kAimTrigger ? row : kAimHeld;
}
// SEMI-AUTO row OFF / ON; prop "0" / "1" wins.
inline bool ResolveSemi(const char* prop, int row) {
  if (prop && prop[0]) return std::atoi(prop) != 0;
  return row != 0;
}

// ---- FIRE AIM: RDR1 VrHolsters.h:2209-2213 (want), :2198 + :2233-2237 (own / foreign / drop) ----
constexpr uint32_t kPedForcedAim580 = 580;         // SET_PLAYER_FORCED_AIM sub_825B65C8: ped+580
constexpr uint32_t kForcedAimBit = 0x10000000u;    // rlwimi r9,r10,28,3,3 ; read by sub_823C47D0 rlwinm r3,r11,4,31,31
constexpr uint32_t kInfoSlot = 4;  // weapon info + 4: the slot; sub_823C47D0 ignores the forced aim for slot 0 / 6 (log)
enum AimWhy : int {
  kAimWant = 0,      // the bit is wanted
  kWhyOff,           // FIRE AIM OFF
  kWhyNotRdr1,       // WEAPON AIM GAME (the game's own aiming, lock-on not disabled)
  kWhyNoPed,
  kWhyNotFirearm,    // nothing / a melee weapon / a throwable in the hand
  kWhyNotOnFoot,
  kWhyNotFirstPerson,
  kWhyNoControl,
  kWhyNoHand,        // the thrown pistol flies (WPN P3): no hand holds it
  kWhyTriggerIdle,   // FIRE AIM TRIGGER: no press within kTriggerAimHoldMs
  kAimWhyCount
};
inline const char* AimWhyName(int w) {
  static const char* const k[kAimWhyCount] = {"WANT", "OFF", "NOT_RDR1", "NO_PED", "NOT_FIREARM", "NOT_ON_FOOT",
                                              "NOT_FP", "NO_CONTROL", "NO_HAND", "TRIGGER_IDLE"};
  return w >= 0 && w < kAimWhyCount ? k[w] : "?";
}
struct AimIn {
  int mode = kAimHeld;
  bool rdr1 = true, ped = false, on_foot = false, first_person = false, control = false, hand = false;
  int type = -1;
  float trigger = 0.f;         // the holding hand's analog trigger (TRIGGER mode)
  int64_t now_ms = 0, last_press_ms = 0;  // the gate's last physical press edge (0 = none)
};
inline int AimWant(const AimIn& in) {
  if (in.mode == kAimOff) return kWhyOff;
  if (!in.rdr1) return kWhyNotRdr1;
  if (!in.ped) return kWhyNoPed;
  if (ClassOf(in.type) == kClassNone) return kWhyNotFirearm;
  if (!in.on_foot) return kWhyNotOnFoot;
  if (!in.first_person) return kWhyNotFirstPerson;
  if (!in.control) return kWhyNoControl;
  if (!in.hand) return kWhyNoHand;
  if (in.mode == kAimTrigger) {  // VrHolsters.h:2211-2212
    const bool recent = in.last_press_ms && in.now_ms >= in.last_press_ms && in.now_ms - in.last_press_ms < kTriggerAimHoldMs;
    if (!(in.trigger > kTriggerActive || recent)) return kWhyTriggerIdle;
  }
  return kAimWant;
}
struct AimOwn {
  uint32_t ped = 0;
  bool ours = false, foreign_seen = false;
};
enum AimAct : int { kAimKeep = 0, kAimSet = 1, kAimClear = 2 };
struct AimEvents {
  bool lost = false, foreign = false;
};
// bit = ped+580 & kForcedAimBit now. Returns what to write this frame (only ever our own bit: a script's is never touched).
inline int AimStep(AimOwn& s, uint32_t ped, bool want, bool bit, AimEvents* ev) {
  if (s.ours && s.ped != ped) s.ours = false;  // another ped (death): the old one is gone, nothing put back
  if (s.ours && !bit) {                        // H:2198 forceAimLostExternally
    s.ours = false;
    if (ev) ev->lost = true;
  }
  int act = kAimKeep;
  if (want && ped && !s.ours) {
    if (bit) {  // H:2234 a script owns it
      if (!s.foreign_seen) {
        s.foreign_seen = true;
        if (ev) ev->foreign = true;
      }
    } else {
      s.ours = true;
      s.ped = ped;
      act = kAimSet;
    }
  } else if (!want && s.ours) {
    s.ours = false;
    act = kAimClear;
  }
  if (!bit && act != kAimSet) s.foreign_seen = false;  // H:2237
  return act;
}

// ---- SEMI-AUTO gate (the game's pad read; one object, under the caller's lock) ----
struct GateStats {
  uint32_t reads = 0, presses[3] = {}, shots = 0;   // presses by class (none = raw / gate off)
  uint32_t semi_press_shots[3] = {};                // finished semi presses with 0 / 1 / 2+ shots
  uint32_t auto_repeats = 0;                        // shots of an automatic beyond the first of its press
  uint32_t timeouts = 0, merged = 0, withheld = 0;  // semi: window ended without a shot; a press inside a firing one;
                                                    // reads with the trigger down and RT withheld (spent / not re-armed)
  uint32_t carried = 0;                             // a semi weapon taken with the trigger held (no shot until released)
  uint32_t not_rearmed = 0;                         // semi: a press edge before the trigger went back to <= .15
  std::array<int16_t, 32> delay_ms{};               // press edge -> first shot of that press (ms), first 32 of the window
  uint32_t delays = 0;
};
enum Phase : int { kArmed = 0, kFiring = 1, kSpent = 2 };
struct GateIn {
  int64_t now_ms = 0;
  uint8_t rt = 0;          // the physical RT of the holding hand (0..255; the trigger swap of a left-hand weapon done)
  int cls = kClassNone;    // the weapon in the VR hand (fresh), kClassNone = not gated
  bool semi = true;        // SEMI-AUTO on
  uint32_t shot_seq = 0;   // the player's shot events so far
  int64_t shot_ms = 0;     // the last shot event (steady ms)
};
struct GateOut {
  uint8_t rt = 0;
  bool edge = false;       // a physical press edge this read
  bool first_shot = false; // the first shot of the current press this read
  int64_t delay_ms = -1;
};
class Gate {
 public:
  GateOut Step(const GateIn& in, GateStats* st) {
    GateOut o;
    ++st->reads;
    const bool semi = in.semi && in.cls == kClassSemi;
    // new shot events since the last read: the current press's (the press runs from its edge to the next edge)
    uint32_t fresh = in.shot_seq - seq_seen_;
    if (!seq_init_) {
      fresh = 0;
      seq_init_ = true;
    }
    seq_seen_ = in.shot_seq;
    if (fresh) {
      st->shots += fresh;
      if (open_) {
        if (!press_shots_ && in.shot_ms >= edge_ms_) {
          o.first_shot = true;
          o.delay_ms = in.shot_ms - edge_ms_;
          if (st->delays < st->delay_ms.size()) st->delay_ms[st->delays] = int16_t(std::min<int64_t>(o.delay_ms, 32767));
          ++st->delays;
        }
        if (press_cls_ == kClassAuto && press_shots_ + fresh > 1) st->auto_repeats += press_shots_ ? fresh : fresh - 1;
        press_shots_ += fresh;
        last_shot_ms_ = in.shot_ms;
      }
    }
    // the physical press (RDR1 hysteresis .55 / .45)
    const bool down = in.rt >= (down_ ? kRtUp : kRtDown);
    const bool edge = down && !down_;
    down_ = down;
    // a class change: a semi weapon taken with the trigger squeezed is not re-armed (RDR1 NOT_REARMED latch, H:1289-1296)
    const int gcls = semi ? kClassSemi : in.cls == kClassAuto ? kClassAuto : kClassNone;
    if (gcls != gcls_) {
      if (gcls == kClassSemi) {
        phase_ = in.rt <= kRtRearm ? kArmed : kSpent;
        if (phase_ == kSpent) ++st->carried;
      }
      gcls_ = gcls;
    }
    if (edge) {
      o.edge = true;
      if (semi && phase_ == kFiring) {
        ++st->merged;  // pressed again before the first press's shot: one shot for both (no retries)
      } else if (semi && phase_ == kSpent) {
        ++st->not_rearmed;  // let go only partly (> kTriggerRearm) and squeezed again: RDR1 NOT_REARMED, no shot
      } else {
        ClosePress(st);
        open_ = true;
        press_cls_ = gcls;
        edge_ms_ = in.now_ms;
        press_shots_ = 0;
        ++st->presses[gcls];
        if (semi && phase_ == kArmed) phase_ = kFiring;
      }
    }
    if (!semi) {
      o.rt = in.rt;
      return o;
    }
    // semi: RT only while firing
    if (phase_ == kFiring) {
      if (press_shots_) {
        phase_ = kSpent;  // the shot is out: RT 0 until re-armed
      } else if (in.now_ms - edge_ms_ > kFireWindowMs) {
        phase_ = kSpent;
        ++st->timeouts;
      }
    }
    if (phase_ == kSpent && in.rt <= kRtRearm) phase_ = kArmed;
    o.rt = phase_ == kFiring ? 255 : 0;
    if (!o.rt && down) ++st->withheld;
    return o;
  }
  // The 5 s line / the end of a test: a finished press (trigger up, not firing, its last shot or edge at least
  // kFireWindowMs ago) is counted now instead of at the next press.
  void Flush(int64_t now_ms, GateStats* st) {
    if (open_ && !down_ && phase_ != kFiring && now_ms - std::max(edge_ms_, last_shot_ms_) >= kFireWindowMs)
      ClosePress(st);
  }
  int phase() const { return phase_; }
  bool down() const { return down_; }
  uint32_t press_shots() const { return press_shots_; }

 private:
  void ClosePress(GateStats* st) {
    if (open_ && press_cls_ == kClassSemi) ++st->semi_press_shots[std::min<uint32_t>(press_shots_, 2)];
    open_ = false;
  }
  int phase_ = kSpent, gcls_ = kClassNone, press_cls_ = kClassNone;
  bool down_ = false, open_ = false, seq_init_ = false;
  int64_t edge_ms_ = 0, last_shot_ms_ = 0;
  uint32_t press_shots_ = 0, seq_seen_ = 0;
};

// The shot events (the shot pre-hooks, any thread under the caller's lock): calls closer than kShotCoalesceMs = one.
struct ShotEvents {
  uint32_t seq = 0;
  int64_t last_call_ms = 0, last_event_ms = 0;
  bool Note(int64_t now_ms) {
    const bool event = !seq || now_ms - last_call_ms >= kShotCoalesceMs || now_ms < last_call_ms;
    last_call_ms = now_ms;
    if (event) {
      ++seq;
      last_event_ms = now_ms;
    }
    return event;
  }
};

// to += d (the per-read delta into the 5 s window and into an unattended test's own tally).
inline void Accumulate(GateStats& to, const GateStats& d) {
  to.reads += d.reads;
  for (int i = 0; i < 3; ++i) {
    to.presses[i] += d.presses[i];
    to.semi_press_shots[i] += d.semi_press_shots[i];
  }
  to.shots += d.shots;
  to.auto_repeats += d.auto_repeats;
  to.timeouts += d.timeouts;
  to.merged += d.merged;
  to.withheld += d.withheld;
  to.carried += d.carried;
  to.not_rearmed += d.not_rearmed;
  const uint32_t n = std::min<uint32_t>(d.delays, uint32_t(d.delay_ms.size()));
  for (uint32_t i = 0; i < n; ++i) {
    if (to.delays < to.delay_ms.size()) to.delay_ms[to.delays] = d.delay_ms[i];
    ++to.delays;
  }
}

// ---- delay summary (min / median / max of the recorded samples; -1 = none) ----
struct DelaySum {
  int n = 0, min = -1, med = -1, max = -1;
};
inline DelaySum SumDelays(const GateStats& s) {
  DelaySum d;
  const int n = int(std::min<uint32_t>(s.delays, uint32_t(s.delay_ms.size())));
  if (n <= 0) return d;
  std::array<int16_t, 32> v = s.delay_ms;
  std::sort(v.begin(), v.begin() + n);
  d.n = int(s.delays);
  d.min = v[0];
  d.max = v[size_t(n - 1)];
  d.med = v[size_t(n / 2)];
  return d;
}

// ---- unattended test: debug.gta4.vr_fire_test "<presses>,<hold ms>,<gap ms>" drives the physical RT ----
struct TestSeq {
  int presses = 0, hold_ms = 0, gap_ms = 0;
  int64_t t0 = 0;
};
// 1..50 presses, hold 20..3000 ms, gap 20..5000 ms; false = not a test value.
inline bool ParseTest(const char* text, TestSeq* out) {
  if (!text || !text[0]) return false;
  int p = 0, h = 0, g = 0;
  if (std::sscanf(text, "%d,%d,%d", &p, &h, &g) != 3) return false;
  if (p < 1 || p > 50 || h < 20 || h > 3000 || g < 20 || g > 5000) return false;
  out->presses = p;
  out->hold_ms = h;
  out->gap_ms = g;
  return true;
}
// The simulated RT at now: 255 during a press, 0 in a gap; -1 = the sequence is over (after its last gap).
inline int TestRt(const TestSeq& t, int64_t now_ms) {
  if (t.presses <= 0 || now_ms < t.t0) return -1;
  const int64_t period = int64_t(t.hold_ms) + t.gap_ms;
  const int64_t k = (now_ms - t.t0) / period;
  if (k >= t.presses) return -1;
  return (now_ms - t.t0) - k * period < t.hold_ms ? 255 : 0;
}

// ---- the 5 s line (tag GTA4VR) ----
struct AimStats {
  uint32_t frames = 0, want = 0, bit_frames = 0, set = 0, cleared = 0, lost = 0, foreign = 0;
  uint32_t why[kAimWhyCount] = {};
};
inline int FormatLine(char* out, size_t n, int aim_mode, bool semi_on, int cls, int type, int slot, bool ours,
                      const AimStats& a, const GateStats& g) {
  const DelaySum d = SumDelays(g);
  int top = -1;  // the most frequent refusal
  for (int i = 1; i < kAimWhyCount; ++i)
    if (a.why[i] && (top < 0 || a.why[i] > a.why[top])) top = i;
  return std::snprintf(
      out, n,
      "WPN fire: aim %s ours %d want %u/%u bit %u set %u clr %u lost %u foreign %u refused %s %u | w %d %s slot %d "
      "semi %s | presses semi %u auto %u raw %u shots %u | semi per press 0:%u 1:%u 2+:%u timeout %u merged %u "
      "withheld %u carried %u notrearmed %u | auto repeats %u | delay ms n %d min %d med %d max %d",
      AimModeName(aim_mode), int(ours), a.want, a.frames, a.bit_frames, a.set, a.cleared, a.lost, a.foreign,
      top < 0 ? "-" : AimWhyName(top), top < 0 ? 0u : a.why[top], type, ClassName(cls), slot, semi_on ? "ON" : "OFF",
      g.presses[kClassSemi], g.presses[kClassAuto], g.presses[kClassNone], g.shots, g.semi_press_shots[0],
      g.semi_press_shots[1], g.semi_press_shots[2], g.timeouts, g.merged, g.withheld, g.carried, g.not_rearmed,
      g.auto_repeats, d.n,
      d.min, d.med, d.max);
}

}  // namespace gta4_vr_fire
