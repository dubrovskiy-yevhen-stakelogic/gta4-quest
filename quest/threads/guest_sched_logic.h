// Nice / CPU mask of the title's own helper threads (pure logic, host-tested).
//
// Why: sched trace of the drive replay at 80 % distance (Quest 3, 36 pairs/s): the main thread needs 17.6 ms of a 27.8 ms
// frame, but in the long frames it waited twice as long for its three job workers, which were runnable without a core:
// they have the same nice (-4) as the audio mixer and the other helpers, while the main thread that waits for them has -8.
#pragma once
#include <cstdint>
#include "../xr/q3s_title_logic.h"

namespace quest_guest_sched {

enum Role : int { kJob, kMix, kSynth, kPath, kStream, kRoles };
struct RoleInfo {
  const char* prop;      // debug.gta4.<...> = "<nice>[:<hex cpu mask>]"; malformed = the default; "off" = untouched
  const char* fallback;  // "" = untouched
};
inline constexpr RoleInfo kInfo[kRoles] = {
    {"debug.gta4.sched_job", ""},     // sub_8285D368: the 3 job workers the main thread waits for
    {"debug.gta4.sched_mix", ""},     // sub_821909D0: the audio mixer
    {"debug.gta4.sched_synth", ""},   // sub_82902728: the second audio thread
    {"debug.gta4.sched_path", ""},    // sub_82555FF8: path search, wakes about 950 times a second
    {"debug.gta4.sched_stream", ""},  // sub_8284C5E8: streaming, unpacks LZX
};

struct Plan {
  bool act = false;
  int nice = 0;
  uint32_t mask = 0;
};

// had_*: what the thread had before our first change. Empty property -> the default; nothing to apply -> what it had.
inline Plan Decide(int role, const char* text, int len, int had_nice, uint32_t had_mask) {
  const auto want = [&](const char* s, int n) {
    const auto p = quest_q3s_title::ParseSched(s, n);
    Plan out;
    if (p.valid) out = {true, p.nice, p.has_mask ? p.mask : had_mask};
    return out;
  };
  const Plan untouched{true, had_nice, had_mask};
  if (len == 3 && text[0] == 'o' && text[1] == 'f' && text[2] == 'f') return untouched;
  if (len > 0)
    if (const Plan p = want(text, len); p.act) return p;
  int n = 0;
  while (kInfo[role].fallback[n]) ++n;
  if (const Plan p = want(kInfo[role].fallback, n); p.act) return p;
  return untouched;
}

}  // namespace quest_guest_sched
