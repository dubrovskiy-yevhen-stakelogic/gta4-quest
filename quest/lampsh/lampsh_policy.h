// Q3S LAMPSH: the policy of the lever debug.gta4.lampsh - the local shadow of a world lamp (dual paraboloid 256^2,
// shadowz shaders) gets NO dynamic casters drawn: the per-frame record of type 4 takes the title's own branch "no
// casters" (sub_82524810 after sub_821D9030 returned 0). Std only: included by
// glue/rexglue-sdk-main/gta4-recomp/src/gta4_native_hooks.cpp (the two hooks) and by the host test
// quest/lampsh/tests/lampsh_tests.cpp. Cvar default 0 (mode 0: the hooks only call the originals); the VR menu row LAMP
// DYN SHADOWS defaults to index 0 = ON = cvar 0 (kRowDefault below: 0: no measurable gain).
//
// WHAT THE GENERATED CODE DOES (checked; the host test pins the text):
//  * sub_82273B08 (gta4_recomp.11.cpp) fills the frame list at 0x82C58DC0, 256 B per record: record 0 = the cache
//    fill (type 3), records 1..8 = type 4 (+252 = 4, +237 draw = 1, +240 = the lamp's static cache slot = light+100,
//    or -1 when the lamp has no static cache, +248 id).
//  * sub_82524810 (gta4_recomp.37.cpp, the phase builder; reached only through the function table) reads the record
//    index from phase+2352 and calls sub_821D9030 ONCE (lr 0x82524C04; no other caller in the generated code). The
//    leaf (gta4_recomp.5.cpp) returns r3 = u16[T+20] + u16[T+28], T = 0x82FFDFB0 + 84 * (phase+2344): the caster
//    counts of the phase; no side effects.
//  * type 4, r19 (= that count) == 0 (the title's own branch, taken whenever no dynamic caster is visible): ONE
//    command sub_82274520(slot, face 0, 1, 0) and then the publication sub_82274708(record + 56) (the copy of the
//    256^2 target into the 2048^2 atlas). With a cache slot that is the blit of the static map (colour, no depth
//    write); with slot -1 (no static) it is the fill of the target with (1, 1, 0, 1) = R = G = 1.0 (both
//    paraboloid faces at the far value), the same fill the casters branch starts with (sub_82274520(-1, 0, 1, 1) =
//    fill + depth clear). Either way the published cell has defined content of this frame, so the lever applies to
//    records without a static cache too (has_static is counted, not refused: kZeroWithoutStatic).
//  * type 4, r19 > 0: blit face 0, viewport 1, sub_821FC538(face 0) draws the casters, blit face 1 (depth only),
//    viewport 2, sub_821FC538(face 1), then the same publication.
//  * type 3 also reads r19 (the cache refill when the count changed, record+244) and the type 5 path never reads
//    it: the lever is armed only for type 4, so neither changes.
#pragma once
#include <cstdint>

namespace quest_lampsh {

// --- the generated-code facts the hooks use
inline constexpr uint32_t kCountCallLr = 0x82524C04;    // sub_82524810's bl sub_821D9030
inline constexpr uint32_t kRecordBase = 0x82C58DC0;     // the frame list of lamp shadow records
inline constexpr uint32_t kRecordStride = 256;
inline constexpr uint32_t kRecordDraw = 237;            // u8: 1 = the builder handles the record
inline constexpr uint32_t kRecordSlot = 240;            // s32: static cache slot, -1 = none
inline constexpr uint32_t kRecordType = 252;            // u32: 3 cache fill, 4 dynamic, 5 dynamic without cache
inline constexpr uint32_t kPhaseRecordIndex = 2352;     // s32 in the phase: the record index (-1 = none)
inline constexpr uint32_t kTypeDynamic = 4;
inline constexpr int32_t kMaxRecordIndex = 8;           // records 0..8 (sub_82273B08 writes 1..8)
inline constexpr bool kZeroWithoutStatic = true;        // see the header: the slot -1 branch fills (1, 1, 0, 1)

inline constexpr const char* kProp = "debug.gta4.lampsh";
inline constexpr const char* kCvar = "gta4_quest_lamp_dynsh";
inline constexpr const char* kRowKey = "lamp_dynsh";

// The mode:
//   0 never (default; the hooks only call the originals);
//   1 only while gta4_quest_dof is false (the only light reader of the atlas, technique 8 lightVolumeShadowPoint
//     PS 2673E2AF61956ECD, returns 0 RGB when c211.y = c211.z = 0 - the designer's reading, see the report): the
//     picture does not change (device oracle ps12-or run 3 L2, night ghost route: EXACT_A, no other atlas reader K1
//     keeps; ps13 / ps15 off that route unproven, q3-ps12); the VR menu row LAMP DYN SHADOWS "OFF WHILE DOF OFF"
//     (this build has no DOF row: gta4_quest_dof stays false, so the row means OFF);
//   2 always (look lever: with DOF on the dynamic lamp shadows disappear; not in the menu).
enum Source : uint8_t { kFromDefault = 0, kFromProp = 1, kFromCvar = 2 };
struct Parsed {
  int mode = 0;
  bool set = false;      // the property is set (non-empty): it wins over the cvar, garbage included (-> 0)
  bool garbage = false;  // set but not one of 0 / 1 / 2 / ab:<0..2>
  bool ab = false;       // "ab:<d>": an alternation request (see Q3SAB below)
};

// Parse the property as __system_property_get gives it (len = its return value, 0 = unset or empty).
inline Parsed ParseProp(int len, const char* text) {
  Parsed p;
  if (len <= 0 || !text || !text[0]) return p;
  p.set = true;
  if (len == 1 && text[0] >= '0' && text[0] <= '2') {
    p.mode = text[0] - '0';
    return p;
  }
  if (len == 4 && text[0] == 'a' && text[1] == 'b' && text[2] == ':' && text[3] >= '0' && text[3] <= '2') {
    // Q3SAB (time form): "ab:<d>" = mode <d> while AbPhase(now) is 1, mode 0 while it is 0. The decision is the
    // TITLE's (the builder runs on the game's render thread, before the pair has a REC token), so the phase is taken
    // from CLOCK_MONOTONIC, the clock of the D0 trace: the judge recomputes it from the pair's title stamp
    // (quest/tools/q3s/judge/q3s_stages.py --abt). The period is debug.gta4.q3s_abt in ms (unset / 0 = phase 0).
    p.ab = true;
    p.mode = text[3] - '0';
    return p;
  }
  p.garbage = true;
  p.mode = 0;
  return p;
}

// Q3SAB (time form): the phase of a CLOCK_MONOTONIC time for the period in ms (0 = off -> phase 0).
inline bool AbPhase(int64_t mono_ms, uint32_t period_ms) {
  return period_ms != 0 && mono_ms >= 0 && ((uint64_t(mono_ms) / period_ms) & 1u) != 0;
}
// debug.gta4.q3s_abt: a decimal number of ms, 20..600000; anything else = 0 (off).
inline uint32_t ParseAbPeriod(int len, const char* text) {
  if (len <= 0 || !text) return 0;
  uint32_t v = 0;
  for (int i = 0; i < len && text[i]; ++i) {
    if (text[i] < '0' || text[i] > '9') return 0;
    v = v * 10u + uint32_t(text[i] - '0');
    if (v > 600000u) return 0;
  }
  return v >= 20u ? v : 0;
}
// The mode of one frame: an ab request gives its mode in phase 1 only.
inline int AbMode(int mode, bool ab, int64_t mono_ms, uint32_t period_ms) {
  return !ab ? mode : (AbPhase(mono_ms, period_ms) ? mode : 0);
}

// The cvar value (any int32): 0..2 as is, anything else 0.
inline int CvarMode(int32_t v) { return v >= 0 && v <= 2 ? int(v) : 0; }

// Precedence: a set property (also "0", also garbage -> 0) > the cvar (the VR menu row writes it) > 0.
struct Resolved {
  int mode = 0;
  Source source = kFromDefault;
  bool garbage = false;
  bool ab = false;
};
inline Resolved Resolve(int prop_len, const char* prop_text, int32_t cvar) {
  const Parsed p = ParseProp(prop_len, prop_text);
  Resolved r;
  if (p.set) {
    r.mode = p.mode;
    r.source = kFromProp;
    r.garbage = p.garbage;
    r.ab = p.ab;
    return r;
  }
  r.mode = CvarMode(cvar);
  r.source = r.mode ? kFromCvar : kFromDefault;
  return r;
}

// The decision for one builder call. rec_type / rec_draw are the record's +252 / +237, dof_on = gta4_quest_dof,
// has_static = record+240 != -1.
inline bool LampShZero(int mode, uint32_t rec_type, uint32_t rec_draw, bool dof_on, bool has_static) {
  if (mode != 1 && mode != 2) return false;
  if (rec_type != kTypeDynamic || rec_draw != 1) return false;
  if (mode == 1 && dof_on) return false;
  if (!has_static && !kZeroWithoutStatic) return false;
  return true;
}

// The record index as the builder reads it (phase+2352): only 0..kMaxRecordIndex is ever armed.
inline bool RecordIndexOk(int32_t index) { return index >= 0 && index <= kMaxRecordIndex; }

// The menu row: 0 = "ON" (cvar 0, dynamic casters drawn; nothing written at startup), 1 = "OFF WHILE DOF OFF" = cvar 1
// (written at startup). kRowDefault is THE default of the row: 0 = ON (no measurable gain from OFF); a set
// debug.gta4.lampsh still wins over the row's cvar.
inline constexpr int kRowDefault = 0;  // ROW DEFAULT: 1 = OFF WHILE DOF OFF (lampsh 1), 0 = ON (lampsh 0)
inline const char* RowCvarValue(int row) { return row == 1 ? "1" : "0"; }
inline bool RowWritesAtStartup(int row) { return row == 1; }

}  // namespace quest_lampsh
