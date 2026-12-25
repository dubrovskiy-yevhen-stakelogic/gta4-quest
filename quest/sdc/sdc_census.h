// SDC stage 0 (static draw cache: census + ceiling). Pure logic, std
// only: included by glue/rexglue-sdk-main/gta4-recomp/src/gta4_native_hooks.cpp (Android, the hook on sub_821BB6D8)
// and by the host test quest/sdc/tests/sdc_census_tests.cpp.
//
// WHY. Every earlier cache (XF, K4, MT1, retained rigid RJ1) sat BESIDE the guest's per-draw work: the material Apply,
// the D3D Set* stream and the capture still ran, the cache only added lookups and proofs. The boundary here is one
// level above all of that: the draw-list command "draw this model with this pose" (sub_821BB6D8, G4:33930; in the
// route profiles its callees sub_828D41A8 + sub_828CC1A0 are 55-61 % of the D3D thread's CPU). The command is a plain
// record:
//     +16 quaternion (4 floats, normalised in place by the routine)   +32 position (4 floats)
//     +48 u16 model index (table 0x82B3A1A0)   +50 / +51 ambient scales (u8)   +52 lighting flag   +53 bucket
//     +54 flags (& 3: which drawable virtual)
// A building's command is bit-identical every frame; a car's is not. So "static" needs no engine knowledge: the same
// 39 bytes in the same render phase as in an earlier frame. Returning before the routine runs is the routine's own
// path for a model that is not loaded (loc_821BB888), so a skipped command leaves the guest exactly as retail does.
//
// WHAT STAGE 0 DOES (gta4_quest_sdc, bits; 0 = off = one thread_local test in the hook):
//   1  census: per retail phase, commands / static commands / title commands (Set* + draws: the D3D-level stream the
//      capture pays for) submitted under them, a GTA4ND line every ~5 s
//   2  CEILING: static commands are not executed at all (the static world disappears). The title / recorder /
//      worker CPU and GPU deltas against mode 1 are the upper bound of ANY cache of static objects.
//   4  time each command: wall (steady_clock) and this thread's CPU (CLOCK_THREAD_CPUTIME_ID, a syscall pair per
//      command: only with this bit; wall includes the submit back-pressure wait, CPU does not)
//   8  CEILING-ALL: no sub_821BB6D8 command is executed (the reference: every model command free)
//  32  PROGRAMS (stage 1, quest/sdc/sdc_prog.h): every static model's geometries are recorded and compared with
//      the previous recording (a GTA4ND "sdc-prog" line); the guest still runs everything
//  64  REPLAY: a model whose programs were confirmed is replayed without the guest's sub_828C6620 (verified
//      again every N uses and after a resource release)
//  16  VISIBILITY census (quest/sdc/sdc_vis.h): every static command of the main scene phase is tested against the
//      previous frames' depth; a GTA4ND "sdc-vis" line every ~5 s. Nothing is skipped. Needs the launch props
//      debug.gta4.pace 2, debug.gta4.xr_appsw 2, debug.gta4.xr_appsw_depth2 1 (quest/sdc/sdc_vis_shared.h)
// gta4_quest_sdc_phase: 0 = every phase, N = only retail phase N - 1 (the skip bits; the census always sees all).
// gta4_quest_sdc_streak: frames a key must have been seen before it counts as static (default 2).
// Nothing here is a cache yet: stage 0 answers "how much is there to win" before the replay path is built.
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace quest_sdc {

inline constexpr uint32_t kRoutine = 0x821BB6D8;      // the model draw command's Execute (G4:33930)
inline constexpr uint32_t kKeyOffset = 16;            // quaternion .. flags
inline constexpr uint32_t kKeyBytes = 39;             // +16 .. +54 (byte +55 is not read by the routine)
inline constexpr uint32_t kModeCensus = 1, kModeSkipStatic = 2, kModeTime = 4, kModeSkipAll = 8;
inline constexpr uint32_t kModeVis = 16;              // the visibility census (quest/sdc/sdc_vis.h), main phase only
inline constexpr uint32_t kMainPhase = 31;            // retail scene-to-gbuffer (gpu_pass_origin.h)
inline constexpr uint32_t kModeProg = 32;             // stage 1: programs of static models are recorded and verified
inline constexpr uint32_t kModeReplay = 64;           // stage 1: ... and replayed instead of the guest routine
inline constexpr uint32_t kModeOracle = 128;          // stage 1: record calls also check "a replay would have been exact"
inline constexpr uint32_t kPhaseSlots = 48;           // gta4::gpu_pass::kQuestPhaseSlots (retail 0..46 + unknown)
inline constexpr uint32_t kTableBits = 15;            // 32768 slots: ~3000 commands a frame over all phases
inline constexpr uint32_t kTableSize = 1u << kTableBits;
inline constexpr uint32_t kProbe = 8;
inline constexpr uint32_t kStaleFrames = 16;          // a key unseen this long may be replaced (staggered phases)
inline constexpr uint32_t kQueryEvery = 8;            // cvars are read every 8th present

// 64-bit mix of the 39 key bytes and the phase (wyhash-style folded multiply; not cryptographic: a collision only
// miscounts one command as static in a census, and in ceiling mode hides one moving model for a frame).
inline uint64_t Mix(uint64_t a, uint64_t b) {
  const __uint128_t m = static_cast<__uint128_t>(a ^ 0x9E3779B97F4A7C15ull) * (b ^ 0xD6E8FEB86659FD93ull);
  return static_cast<uint64_t>(m) ^ static_cast<uint64_t>(m >> 64);
}

inline uint64_t KeyOf(const uint8_t* bytes, uint32_t phase) {
  uint64_t w[5] = {};
  std::memcpy(w, bytes, kKeyBytes);  // 39 bytes: the 40th stays 0
  uint64_t h = Mix(w[0], w[1]);
  h = Mix(h ^ w[2], w[3]);
  h = Mix(h ^ w[4], 0x1000193ull + phase);
  return h ? h : 1;  // 0 = empty slot
}

struct Slot {
  uint64_t key = 0;
  uint32_t last_frame = 0;   // frame serial of the last sighting
  uint32_t streak = 0;       // sightings in consecutive "alive" windows (see Touch)
};

struct Table {
  std::array<Slot, kTableSize> slots{};
  uint64_t inserts = 0, replaced = 0, full = 0;

  // Notes one sighting in `frame`; returns the streak BEFORE this sighting (0 = never seen / forgotten). A second
  // sighting in the same frame (the same model in two lists of one phase) does not grow the streak.
  uint32_t Touch(uint64_t key, uint32_t frame) {
    uint32_t index = static_cast<uint32_t>(key) & (kTableSize - 1);
    Slot* victim = nullptr;
    Slot* oldest = nullptr;
    for (uint32_t i = 0; i < kProbe; ++i, index = (index + 1) & (kTableSize - 1)) {
      Slot& s = slots[index];
      if (s.key == key) {
        const uint32_t age = frame - s.last_frame;
        const uint32_t before = age > kStaleFrames ? 0 : s.streak;
        if (age != 0) {
          s.streak = before + 1;
          s.last_frame = frame;
        }
        return before;
      }
      if (!victim && (s.key == 0 || frame - s.last_frame > kStaleFrames)) victim = &s;
      if (!oldest || frame - s.last_frame > frame - oldest->last_frame) oldest = &s;
    }
    if (!victim) {  // a full probe window of live keys: the least recently seen one goes (it restarts its streak)
      ++full;
      victim = oldest;
    }
    if (victim->key) ++replaced;
    ++inserts;
    *victim = {key, frame, 1};
    return 0;
  }
};

struct PhaseCounters {
  uint64_t cmds = 0, stat = 0, skipped = 0;
  uint64_t subs = 0, subs_stat = 0;     // title commands submitted under executed commands (all / static ones)
  uint64_t ns = 0, ns_stat = 0;         // wall ns inside executed commands (bit 4)
  uint64_t cpu = 0, cpu_stat = 0;       // this thread's CPU ns inside executed commands (bit 4)
};

struct Window {
  std::array<PhaseCounters, kPhaseSlots> phase{};
  uint64_t frames = 0, foreign = 0, bad_span = 0;
};

inline constexpr uint32_t PhaseSlot(uint32_t phase) { return phase < kPhaseSlots - 1 ? phase : kPhaseSlots - 1; }

struct Decision {
  bool is_static = false;
  bool skip = false;
};

// The whole per-command decision: is this key static, and does the ceiling mode drop the command.
inline Decision Decide(uint32_t mode, uint32_t phase_filter, uint32_t streak_need, uint32_t phase,
                       uint32_t streak_before) {
  Decision d;
  d.is_static = streak_before >= (streak_need ? streak_need : 1u);
  const bool phase_ok = phase_filter == 0 || phase_filter - 1 == phase;
  if (phase_ok) d.skip = (mode & kModeSkipAll) != 0 || ((mode & kModeSkipStatic) != 0 && d.is_static);
  return d;
}

// "sdc mode=5 frames=180 tot cmds/f=1412.3 static/f=1203.9 (85.2%) skipped/f=0.0 subs/f=9630.1 static_subs/f=..
//  ms/f=5.21 static_ms/f=4.40 cpu_ms/f=4.9 static_cpu_ms/f=4.1 | p3 c=612.0 s=590.1 k=0.0 d=4802.2 sd=4771.0 ms=2.61
//  sms=2.48 cms=2.4 scms=2.3 | p7 ..
//  | table ins=.. repl=.. full=.. foreign=.. bad=.."
inline std::string Line(const Window& w, const Table& t, uint32_t mode, uint32_t phase_filter, uint32_t streak) {
  const double per = w.frames ? 1.0 / double(w.frames) : 0.0;
  PhaseCounters sum;
  for (const PhaseCounters& p : w.phase) {
    sum.cmds += p.cmds, sum.stat += p.stat, sum.skipped += p.skipped;
    sum.subs += p.subs, sum.subs_stat += p.subs_stat, sum.ns += p.ns, sum.ns_stat += p.ns_stat;
    sum.cpu += p.cpu, sum.cpu_stat += p.cpu_stat;
  }
  std::string out;
  char buf[400];
  std::snprintf(buf, sizeof(buf),
                "sdc mode=%u phase=%u streak=%u frames=%llu tot cmds/f=%.1f static/f=%.1f (%.1f%%) skipped/f=%.1f "
                "subs/f=%.1f static_subs/f=%.1f ms/f=%.3f static_ms/f=%.3f cpu_ms/f=%.3f static_cpu_ms/f=%.3f",
                mode, phase_filter, streak, (unsigned long long)w.frames, double(sum.cmds) * per,
                double(sum.stat) * per, sum.cmds ? 100.0 * double(sum.stat) / double(sum.cmds) : 0.0,
                double(sum.skipped) * per, double(sum.subs) * per, double(sum.subs_stat) * per,
                double(sum.ns) * per * 1e-6, double(sum.ns_stat) * per * 1e-6, double(sum.cpu) * per * 1e-6,
                double(sum.cpu_stat) * per * 1e-6);
  out += buf;
  for (uint32_t i = 0; i < kPhaseSlots; ++i) {
    const PhaseCounters& p = w.phase[i];
    if (!p.cmds) continue;
    std::snprintf(buf, sizeof(buf), " | p%u c=%.1f s=%.1f k=%.1f d=%.1f sd=%.1f ms=%.3f sms=%.3f cms=%.3f scms=%.3f",
                  i, double(p.cmds) * per, double(p.stat) * per, double(p.skipped) * per, double(p.subs) * per,
                  double(p.subs_stat) * per, double(p.ns) * per * 1e-6, double(p.ns_stat) * per * 1e-6,
                  double(p.cpu) * per * 1e-6, double(p.cpu_stat) * per * 1e-6);
    out += buf;
  }
  std::snprintf(buf, sizeof(buf), " | table ins=%llu repl=%llu full=%llu foreign=%llu bad=%llu",
                (unsigned long long)t.inserts, (unsigned long long)t.replaced, (unsigned long long)t.full,
                (unsigned long long)w.foreign, (unsigned long long)w.bad_span);
  out += buf;
  return out;
}

}  // namespace quest_sdc
