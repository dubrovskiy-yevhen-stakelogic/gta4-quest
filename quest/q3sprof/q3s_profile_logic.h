// Q3S PROFILE: the pure logic of the built-in Quest 3S configuration (q3s_profile_table.h). std only, no state, no
// Android: host-tested by quest/q3sprof/tests/q3s_profile_tests.cpp; the device part is q3s_prop.cpp.
//
// The rule of q3s_prop_get(name, value) = the app's __system_property_get (q3s_prop.h):
//   1. the real system property is read first; a non-empty one is returned as it is - ALWAYS (the stand, a manual
//      setprop, "0" too);
//   2. otherwise, when the profile is on and `name` is "debug.gta4.<a kProps name>", the table's value is returned as
//      the property would be (the text, NUL-terminated, the length as the result);
//   3. otherwise the real (empty) result.
// The profile is on (Decide, once per process, at the first property read of the process):
//   debug.gta4.q3s_profile "0"  -> off on every device (the stand's own runs)
//   debug.gta4.q3s_profile "2"  -> on on every device, WHOLE (a check; never a default)
//   empty / "1" / anything else -> ro.product.device "panther" (Quest 3S) or "eureka" (Quest 3, q3prof-def-1220) AND the
//                                  VR menu row PERFORMANCE > 3S PROFILE (key q3s_profile in <files>/vr_settings.txt,
//                                  default ON on both) not OFF; every other device: off
// What "on" takes (Decision::full; q3prof-def-1220):
//   full  = the whole configuration: kProps (+ the kHeld rows that show them), kCvars, kRows. A Quest 3S by its row,
//           and every device with debug.gta4.q3s_profile "2" (the measured Quest 3 lap X).
//   !full = the PROPERTY PART only: kProps + kHeld. A Quest 3 by its row (the default): kRows (SPACEWARP ON RDR1 as a
//           new player's default; TAA stays LITE either way) and kCvars (draw distance target 72, lum every 6) are not
//           taken there, the Quest 3 menu / cvar defaults stay as they were. kDevice (EDGE MARGIN / TRAFFIC DIRECTOR) and
//           kCheck key on the device alone (Device3S), never on the profile.
// debug.gta4.q3s_profile_live_s N (1..600; a diagnostic, default 0): the 'V' pairs - the ones the stand set after the
// scene had loaded - are handed out only N seconds after the first property read, the 'L' / 'D' pairs at once.
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "q3s_profile_table.h"

namespace q3s_profile {

inline constexpr char kPrefix[] = "debug.gta4.";
inline constexpr int kPrefixLen = 11;
inline constexpr char kDevice3S[] = "panther";
inline constexpr char kDeviceQ3[] = "eureka";  // (q3prof-def-1220) the Quest 3: the profile's property part by default
inline constexpr char kDeviceProp[] = "ro.product.device";
inline constexpr char kSwitchProp[] = "debug.gta4.q3s_profile";
inline constexpr char kDumpProp[] = "debug.gta4.q3s_profile_dump";
inline constexpr char kLiveDelayProp[] = "debug.gta4.q3s_profile_live_s";
inline constexpr char kRowKey[] = "q3s_profile";  // quest_menu.cpp Defs(): PERFORMANCE > 3S PROFILE
inline constexpr int kRowDefault = 1;             // ON
inline constexpr int kValueMax = 92;              // PROP_VALUE_MAX
inline constexpr int kNameMax = 31;               // the longest name after "debug.gta4." a table entry may have

constexpr uint32_t Hash(const char* s) {
  uint32_t h = 2166136261u;
  for (; *s; ++s) h = (h ^ uint8_t(*s)) * 16777619u;
  return h;
}
inline constexpr std::array<uint32_t, kPropCount> kHash = [] {
  std::array<uint32_t, kPropCount> a{};
  for (int i = 0; i < kPropCount; ++i) a[size_t(i)] = Hash(kProps[i].name);
  return a;
}();

constexpr bool Equal(const char* a, const char* b) {
  for (; *a && *a == *b; ++a, ++b) {}
  return *a == *b;
}
constexpr bool StartsWith(const char* s, const char* prefix) {
  for (; *prefix; ++s, ++prefix)
    if (*s != *prefix) return false;
  return true;
}
constexpr int Length(const char* s) {
  int n = 0;
  while (s[n]) ++n;
  return n;
}

// The kProps index of a full property name ("debug.gta4.cx558"), -1 = not a table property.
constexpr int Find(const char* full_name) {
  if (!full_name || !StartsWith(full_name, kPrefix)) return -1;
  const char* n = full_name + kPrefixLen;
  const uint32_t h = Hash(n);
  for (int i = 0; i < kPropCount; ++i)
    if (kHash[size_t(i)] == h && Equal(kProps[i].name, n)) return i;
  return -1;
}

// ---- the switch -------------------------------------------------------------------------------------------------------
enum Src { kSrcDevice = 0, kSrcDefault = 1, kSrcMenu = 2, kSrcProp = 3 };
constexpr const char* SrcName(int src) {
  return src == kSrcDefault ? "default" : src == kSrcMenu ? "menu" : src == kSrcProp ? "prop" : "device";
}
struct Decision {
  bool on;
  int src;    // what decided: the switch property, the menu row, the device (neither 3S nor Quest 3: off), the default
  bool full;  // on AND the whole configuration (kCvars + kRows too); on && !full = the property part (a Quest 3's row)
};
constexpr bool Is3S(const char* device) { return device && Equal(device, kDevice3S); }
constexpr bool IsQ3(const char* device) { return device && Equal(device, kDeviceQ3); }
// device: ro.product.device; sw: debug.gta4.q3s_profile ("" = unset); row_present / row: the q3s_profile line of
// vr_settings.txt (present = the file has the key; row = its index, 0 OFF: a saved OFF stays OFF on both devices).
constexpr Decision Decide(const char* device, const char* sw, bool row_present, int row) {
  if (sw && Equal(sw, "0")) return {false, kSrcProp, false};
  if (sw && Equal(sw, "2")) return {true, kSrcProp, true};
  const bool is_3s = Is3S(device);
  if (!is_3s && !IsQ3(device)) return {false, kSrcDevice, false};
  const bool on = row_present ? row > 0 : kRowDefault != 0;
  return {on, row_present ? kSrcMenu : kSrcDefault, on && is_3s};
}

// One line of vr_settings.txt ("key=index"; '#' comments; quest_menu.cpp Init): true and *value when it is `key`'s.
inline bool RowLine(const char* line, const char* key, int* value) {
  if (!line || !key) return false;
  const size_t n = std::strlen(key);
  if (std::strncmp(line, key, n) != 0 || line[n] != '=') return false;
  int v = 0;
  bool neg = false;
  const char* p = line + n + 1;
  while (*p == ' ' || *p == '\t') ++p;
  if (*p == '-') neg = true, ++p;
  else if (*p == '+') ++p;
  for (int digits = 0; *p >= '0' && *p <= '9' && digits < 9; ++p, ++digits) v = v * 10 + (*p - '0');
  *value = neg ? -v : v;
  return true;
}
// The first `key` line of a whole vr_settings.txt text (quest_menu.cpp SavedAtLaunch takes the first too).
inline bool RowText(const char* text, const char* key, int* value) {
  for (const char* p = text; p && *p;) {
    if (RowLine(p, key, value)) return true;
    const char* e = std::strchr(p, '\n');
    p = e ? e + 1 : nullptr;
  }
  return false;
}

// debug.gta4.q3s_profile_live_s: 1..600 seconds, anything else 0 (no delay).
inline int LiveDelay(const char* text) {
  if (!text || !*text) return 0;
  int v = 0;
  for (const char* p = text; *p; ++p) {
    if (*p < '0' || *p > '9' || v > 100000) return 0;
    v = v * 10 + (*p - '0');
  }
  return v >= 1 && v <= 600 ? v : 0;
}

// ---- the hand-out -----------------------------------------------------------------------------------------------------
// on: Decide().on; index: Find(name); sys_len: what the real __system_property_get returned; live_open: the 'V' part
// is handed out (no delay, or it has passed).
constexpr bool FromTable(bool on, int index, int sys_len, bool live_open) {
  return on && index >= 0 && index < kPropCount && sys_len <= 0 && (kProps[index].kind != 'V' || live_open);
}
// Writes the table value as the property would be read (out: PROP_VALUE_MAX bytes); the length.
inline int Copy(int index, char* out) {
  const int n = Length(kProps[index].value);
  std::memcpy(out, kProps[index].value, size_t(n) + 1);
  return n;
}
// The whole rule in one call, for the host test (the device code is q3s_prop.cpp q3s_prop_get, the same order):
// `sys_len` / `sys_value` = the real property; `out` gets what the caller sees; the result is the length it gets.
inline int Resolve(bool on, bool live_open, const char* name, int sys_len, const char* sys_value, char* out, bool* from_table = nullptr) {
  if (from_table) *from_table = false;
  const int index = on ? Find(name) : -1;
  if (!FromTable(on, index, sys_len, live_open)) {
    if (sys_len > 0) std::memcpy(out, sys_value, size_t(sys_len) + 1);
    else out[0] = 0;
    return sys_len;
  }
  if (from_table) *from_table = true;
  return Copy(index, out);
}

// ---- the menu rows' defaults under the profile ---------------------------------------------------------------------------
// kHeld / kCheck (q3s_profile_table.h): the held row of `key` while the profile is on (nullptr = none); whether the menu
// marks `key` "check now" on a 3S.
constexpr const Held* HeldRow(bool on, const char* key) {
  if (!on || !key) return nullptr;
  for (int i = 0; i < kHeldCount; ++i)
    if (Equal(kHeld[i].key, key)) return &kHeld[i];
  return nullptr;
}
constexpr bool CheckRow(bool is_3s, const char* key) {
  if (!is_3s || !key) return false;
  for (int i = 0; i < kCheckCount; ++i)
    if (Equal(kCheck[i], key)) return true;
  return false;
}
// (unify-1220) a row's build default on this device (q3s_profile_table.h kDevice), else fallback
constexpr int DeviceDefault(bool is_3s, const char* key, int fallback) {
  if (!key) return fallback;
  for (int i = 0; i < kDeviceCount; ++i)
    if (Equal(kDevice[i].key, key)) return is_3s ? kDevice[i].quest3s : kDevice[i].quest3;
  return fallback;
}
constexpr int RowDefault(bool on, const char* key, int fallback) {
  if (!on || !key) return fallback;
  for (int i = 0; i < kRowCount; ++i)
    if (Equal(kRows[i].key, key)) return kRows[i].value;
  return fallback;
}

// ---- the cvars ---------------------------------------------------------------------------------------------------------
// args.txt (one "--name=value" per line, '#' comments; QuestActivity.readArguments) names the cvar `name`: then the
// player's / the bench's own line stays ("--name=...", "--name" alone, any number of leading dashes or blanks).
inline bool ArgsHas(const char* text, const char* name) {
  if (!text || !name || !*name) return false;
  const size_t n = std::strlen(name);
  for (const char* p = text; p && *p;) {
    const char* e = std::strchr(p, '\n');
    const char* q = p;
    while (*q == ' ' || *q == '\t') ++q;
    if (*q != '#') {
      while (*q == '-') ++q;
      if (std::strncmp(q, name, n) == 0 && (q[n] == '=' || q[n] == 0 || q[n] == '\n' || q[n] == '\r' || q[n] == ' ' || q[n] == '\t'))
        return true;
    }
    p = e ? e + 1 : nullptr;
  }
  return false;
}

// ---- the table's own rules (host test) ---------------------------------------------------------------------------------
constexpr bool Forbidden(const char* name) {
  for (const char* f : kForbidden) {
    const int n = Length(f);
    if (n && f[n - 1] == '*') {
      bool same = true;
      for (int i = 0; i < n - 1; ++i)
        if (name[i] != f[i]) { same = false; break; }
      if (same) return true;
    } else if (Equal(f, name)) {
      return true;
    }
  }
  return false;
}
constexpr bool ForbiddenValue(const char* name, const char* value) {
  for (const Prop& f : kForbiddenValues)
    if (Equal(f.name, name) && Equal(f.value, value)) return true;
  return false;
}
// A property name Android accepts after the prefix: [a-z0-9_]+, at most kNameMax characters.
constexpr bool ValidName(const char* name) {
  const int n = Length(name);
  if (n < 1 || n > kNameMax) return false;
  for (int i = 0; i < n; ++i) {
    const char c = name[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
  }
  return true;
}
// A value the reader can get: non-empty (an empty one is "unset"), printable ASCII, shorter than PROP_VALUE_MAX.
constexpr bool ValidValue(const char* value) {
  const int n = Length(value);
  if (n < 1 || n >= kValueMax) return false;
  for (int i = 0; i < n; ++i)
    if (value[i] < 0x21 || value[i] > 0x7e) return false;
  return true;
}

// ---- the log line -------------------------------------------------------------------------------------------------------
// "Q3SPROFILE on=1 device=panther src=default props=54 used=47 overridden=cx9,cxf2 cvars=1/1 rows=2 at=30s"
// flags[i]: bit 0 = kProps[i] was handed out from the table, bit 1 = its system property was set (it won).
inline constexpr unsigned kUsed = 1u, kOverridden = 2u;
// full (q3prof-def-1220): the whole configuration; on && !full (a Quest 3's property part) adds " part=props" and
// counts rows=0 (kRows not taken). The format text itself is unchanged (the APK string checks of the build scripts).
inline int FormatLine(char* out, size_t size, bool on, const char* device, int src, const uint8_t* flags, int cvars_applied,
                      int live_s, const char* at, bool full = true) {
  int used = 0;
  char over[1024] = "";
  size_t o = 0;
  for (int i = 0; i < kPropCount; ++i) {
    if (flags[i] & kUsed) ++used;
    if (flags[i] & kOverridden) {
      const int n = std::snprintf(over + o, sizeof(over) - o, "%s%s", o ? "," : "", kProps[i].name);
      if (n > 0 && size_t(n) < sizeof(over) - o) o += size_t(n);
    }
  }
  char live[48] = "";
  const bool part = on && !full;
  if (live_s > 0) std::snprintf(live, sizeof(live), " live_s=%d%s", live_s, part ? " part=props" : "");
  else if (part) std::snprintf(live, sizeof(live), " part=props");
  return std::snprintf(out, size, "Q3SPROFILE on=%d device=%s src=%s props=%d used=%d overridden=%s cvars=%d/%d rows=%d%s at=%s",
                       on ? 1 : 0, device && *device ? device : "?", SrcName(src), kPropCount, used, o ? over : "-",
                       cvars_applied, kCvarCount, on && full ? kRowCount : 0, live, at ? at : "?");
}
// The names never asked for so far (neither handed out nor overridden): "a,b,c" or "-".
inline int FormatUnread(char* out, size_t size, const uint8_t* flags) {
  size_t o = 0;
  out[0] = 0;
  for (int i = 0; i < kPropCount; ++i) {
    if (flags[i] & (kUsed | kOverridden)) continue;
    const int n = std::snprintf(out + o, size - o, "%s%s", o ? "," : "", kProps[i].name);
    if (n > 0 && size_t(n) < size - o) o += size_t(n);
  }
  if (!o) std::snprintf(out, size, "-");
  return int(o);
}

}  // namespace q3s_profile
