// REPORT 2.2 "test props fire at every launch": the launch baseline of the unattended-test properties. A check that
// dies mid-step (killed session, adb lost, battery) leaves its debug.gta4.* test props set, and the next launch -
// possibly a player's session - acted on them: vr_hands_spawn / vr_hands_test (a ped / car spawned in front of the
// player, a synthetic hit), vr_throw_fake (a synthetic swing throwing every few seconds), grip_inject / stick_inject /
// pad_inject (held grips, stick, buttons).
//
// The rule (RDR1's bookmark rule, gta4_vr_bookmark.cpp PollProps): the value seen at the FIRST read after the start is
// only a baseline. A non-empty baseline is ignored (read as empty) until the property changes once; from then on every
// value counts as usual (also the same value set again later). An empty baseline changes nothing. Unattended checks set
// these props after `am start` (quest/tools/vrcheck/*: all clear them before the launch), so they are unaffected.
//
// Pure, std only (host test quest/xr/tests/quest_test_prop_tests.cpp). One object per property, used by one thread.
#pragma once

#include <string>

namespace quest_test_prop {

class LaunchBaseline {
 public:
  // The value to act on for this read of the property (`now` = its current text, "" = unset).
  std::string Filter(const std::string& now) {
    if (!read_) {
      read_ = true;
      base_ = now;
      stale_ = !now.empty();
      ignored_ = stale_;
    } else {
      ignored_ = false;
      if (stale_ && now != base_) stale_ = false;
    }
    return stale_ ? std::string() : now;
  }
  // The first read found a value left from before this launch (true for that read only: the log line).
  bool IgnoredNow() const { return ignored_; }
  // A launch value is still being ignored.
  bool Stale() const { return stale_; }
  const std::string& Base() const { return base_; }

 private:
  bool read_ = false, stale_ = false, ignored_ = false;
  std::string base_;
};

// The edge use with the baseline (debug.gta4.cheat, gta4_vr_cheats.cpp Tick): a filtered value that is non-empty and
// differs from the last filtered read acts once (a new value acts again; the same value after a clear acts again).
// Before K2b the cheat prop compared the raw value with a `last` that starts empty, so a value left from an earlier
// session (cheat_ragdoll_self, cheat_weapons:0, cheat_teleport, cheat_money...) ran once at every launch in the
// player's save.
class EdgeProp {
 public:
  // True when `now` (the property's current text) should act; *act = the value to act on.
  bool Take(const std::string& now, std::string* act) {
    const std::string v = base_.Filter(now);
    const bool fire = !v.empty() && v != last_;
    last_ = v;
    if (fire && act) *act = v;
    return fire;
  }
  const LaunchBaseline& Baseline() const { return base_; }

 private:
  LaunchBaseline base_;
  std::string last_;
};

}  // namespace quest_test_prop
