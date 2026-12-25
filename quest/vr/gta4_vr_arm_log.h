#pragma once
// The GTA4Arm 5 s summary lines. Pure (no Android headers), host-tested (quest/vr/tests/vr_arm_ik_steps68_tests.inc
// TestLogLines: every line under the logcat limit with worst-case numbers).
//
// __android_log_print cuts one message at 1023 characters (the archive's GTA4Wheel lines end mid-field at exactly 1023).
// The base line "rdr foot frames ..." (the arms, refusals, drift, gates, car) is printed as before; every optional group
// (lock 7W, wprobe WP / WP2, IK3 aim / 2h / wfake, IK4 wfollow) goes on an own line "rdr foot ext | <group> ...", printed only when its
// text is not empty. With every switch off the groups are "" and the only line is the previous one, byte for byte.
#include <cstddef>
#include <cstdio>

// Format strings as macros (string literals: printf format checking stays on). Arguments: see gta4_vr_arm_rdr.inc
// ArmRdrLogSummary and gta4_vr_head_lock.inc ArmRdrLockLog.
#define GTA4_ARM_ARM_FMT                                                                                               \
  "%s applied %u w %.2f clamp %u (max %.1f cm) stretch %u clav %u fingers %u native %u fblend %u "                     \
  "fail %u notarget %u release %u g %.2f t %.2f"
#define GTA4_ARM_CAR_FMT "%s calls %u applied %u fail %u rim %u fblend %u w %.2f wrim %.2f"
#define GTA4_ARM_FOOT_FMT                                                                                              \
  "rdr foot frames %u rig=%s weapon=%d | %s | %s | refuse rig %u r5 %u ptr %u vehicle %u pose %u | "                   \
  "drift frames %u >1cm %u max %.2f cm %.2f deg | fdrift frames %u max %.2f cm %.2f deg | "                            \
  "gates %d closed %u bits 0x%x | car %d %s | %s | refuse rig %u r5 %u ptr %u | cdrift frames %u "                     \
  "max %.2f cm"
#define GTA4_ARM_LOCK_FMT                                                                                              \
  " | lock w %.2f cm %.1f max %.1f ap %u cl %u held %u nopiv %u brk %u snap %u ysnap %u frz %u sub %u n %u "            \
  "| lrefuse r5 %u ptr %u veh %u view %u nan %u | lwait stale %u anchor %u local %u pos %u knock %u axes %u "          \
  "neck %u gate %u"

namespace gta4_vr_armlog {

constexpr size_t kLogcatMax = 1023;  // characters of one __android_log_print message that reach logcat
constexpr size_t kLineBuf = 1100;    // a line buffer (> kLogcatMax: a too long line is still detectable on the host)
// The group buffers of ArmRdrLogSummary (the host test checks that worst-case text fits each without truncation).
constexpr size_t kArmBuf = 260, kCarBuf = 120, kLockBuf = 400, kWprobeBuf = 960, kAimBuf = 400, kTwoBuf = 400,
                 kFakeBuf = 80, kWfollowBuf = 1000,  // kWfollowBuf: IK4 group (gta4_vr_arm_wfollow.h Format)
                 kWfd6Buf = 600;                      // the sub_823D6EE8 group (FormatD6)

// One extra line: "rdr foot ext" followed by the groups (each "" or " | ..."). False (and out "") when all are empty.
inline bool ExtraLine(char* out, size_t n, const char* a, const char* b = "", const char* c = "") {
  out[0] = 0;
  if (!*a && !*b && !*c) return false;
  std::snprintf(out, n, "rdr foot ext%s%s%s", a, b, c);
  return true;
}

}  // namespace gta4_vr_armlog
