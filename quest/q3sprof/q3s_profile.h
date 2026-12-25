// Q3S PROFILE: what the rest of the code asks the built-in Quest 3S configuration (the property hand-out itself needs
// no call: q3s_prop.h).
//   Active()            - the profile is on in this process (latched at the first property read; never changes):
//                         kProps are handed out, the kHeld rows show them
//   Full()              - on AND whole: kCvars + kRows taken too (a Quest 3S; any device with debug.gta4.q3s_profile 2).
//                         A Quest 3 by its row (default ON, q3prof-def-1220) is Active() && !Full(): the property part
//   Device3S()          - ro.product.device is "panther" (kDevice / kCheck key on it, never on the profile)
//   DeviceQ3()          - ro.product.device is "eureka" (q3prof-def-1220)
//   RowDevice()         - the 3S PROFILE row is shown: a Quest 3S or a Quest 3
//   Source()            - q3s_profile::Src of the decision
//   RowDefaultNow(k, f) - a VR menu row's default under the WHOLE profile (q3s_profile_table.h kRows), else f
//   Log(at)             - the "Q3SPROFILE ..." line now (+ the unread names; + every pair with q3s_profile_dump 1)
//   NoteCvars(n)        - gta4_app.cpp: n table cvars were applied (the line's cvars=)
// Android: the state lives in librexruntime.so (q3s_prop.cpp, exported C functions). Elsewhere (desktop builds, host
// tests): the profile is off and the device is neither a 3S nor a Quest 3 (no 3S PROFILE row) unless a host test sets
// HostState().
#pragma once

#include "q3s_profile_logic.h"

#if defined(__ANDROID__) || defined(Q3S_PROP_HOST_TEST)
#define Q3S_PROFILE_DEVICE_STATE 1
#if !defined(__ANDROID__)
#define Q3S_PROFILE_EXPORT
#else
#define Q3S_PROFILE_EXPORT __attribute__((visibility("default")))
#endif
extern "C" {
// bit 0 = on, bit 1 = the device is a 3S, bit 2 = the property part only (on, not whole: kCvars / kRows not taken),
// bit 3 = the device is a Quest 3 (eureka), bits 8.. = q3s_profile::Src
Q3S_PROFILE_EXPORT int q3s_profile_state(void);
Q3S_PROFILE_EXPORT void q3s_profile_log(const char* at);
Q3S_PROFILE_EXPORT void q3s_profile_note_cvars(int applied);
// kHeld: a VR menu row's value in place of the table's property value (q3s_prop.cpp); 1 = taken
Q3S_PROFILE_EXPORT int q3s_prop_row_override(const char* name, const char* text);
}
#endif

namespace q3s_profile {

#if defined(Q3S_PROFILE_DEVICE_STATE)
inline int State() { return ::q3s_profile_state(); }
inline void Log(const char* at) { ::q3s_profile_log(at); }
inline void NoteCvars(int applied) { ::q3s_profile_note_cvars(applied); }
inline int RowOverride(const char* name, const char* text) { return ::q3s_prop_row_override(name, text); }
#else
// Not Android: bit 0 = on, bit 1 = 3S, bit 2 = property part only, bit 3 = Quest 3, bits 8.. = Src (kStatePart /
// kStateQ3 below). Default 0 = what every device but a Quest 3S / Quest 3 has; the menu's host test
// (quest/xr/tests/xr_menu_tests.cpp) sets 2 before the first layout to have the row on its pages.
inline int& HostState() {
  static int state = 0;
  return state;
}
inline int State() { return HostState(); }
inline void Log(const char*) {}
inline void NoteCvars(int) {}
// (host: the last override, for the menu's test)
inline const char*& HostOverrideName() {
  static const char* name = nullptr;
  return name;
}
inline const char*& HostOverrideText() {
  static const char* text = nullptr;
  return text;
}
inline int RowOverride(const char* name, const char* text) {
  HostOverrideName() = name;
  HostOverrideText() = text;
  return 1;
}
#endif

inline constexpr int kStateOn = 1, kState3S = 2, kStatePart = 4, kStateQ3 = 8;
inline bool Active() { return (State() & kStateOn) != 0; }
inline bool Full() { return (State() & (kStateOn | kStatePart)) == kStateOn; }
inline bool Device3S() { return (State() & kState3S) != 0; }
inline bool DeviceQ3() { return (State() & kStateQ3) != 0; }
inline bool RowDevice() { return Device3S() || DeviceQ3(); }
inline int Source() { return (State() >> 8) & 0xff; }
inline int RowDefaultNow(const char* key, int fallback) { return RowDefault(Full(), key, fallback); }
inline int DeviceDefaultNow(const char* key, int fallback) { return DeviceDefault(Device3S(), key, fallback); }
inline const Held* HeldRowNow(const char* key) { return HeldRow(Active(), key); }
inline bool CheckRowNow(const char* key) { return CheckRow(Device3S(), key); }

}  // namespace q3s_profile
