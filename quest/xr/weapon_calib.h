// WEAPON CALIBRATION (VR menu): how a held weapon sits against the controller, per weapon type: an offset along the aim's
// right / up / forward and a turn about the grip point (yaw about the aim's up, pitch about its right, roll about the
// barrel). One profile per weapon, for the right hand; Mirrored gives the left one's. The calibration is applied to the
// holding controller's pose itself (quest_xr.cpp LocateHands), so the hand, the weapon, the barrel, the scope and the shot
// move together. With both hands on the weapon the barrel is found from the hands as they are and the calibration stays
// on top (gta4_vr_arm_aim.h AimIn::bend_from). All zero = the controller's pose, bit for bit. Pure (std only).
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <istream>
#include <ostream>
#include <string>
#include <vector>

#include "xr_hand_lead.h"

namespace quest_weapon_calib {

struct Row {
  const char* key;
  const char* label;
  float step;        // mm or degrees per option
  int half;          // options on each side of 0
  bool mm;
  const char* minus;
  const char* plus;
};
enum Field : int { kX = 0, kY, kZ, kPitch, kYaw, kRoll, kFields };
constexpr std::array<Row, kFields> kRows{{
    {"cal_x", "GRIP LEFT / RIGHT", 2.5f, 100, true, "LEFT", "RIGHT"},
    {"cal_y", "GRIP DOWN / UP", 2.5f, 100, true, "DOWN", "UP"},
    {"cal_z", "GRIP BACK / FORWARD", 2.5f, 100, true, "BACK", "FORWARD"},
    {"cal_pitch", "PITCH DOWN / UP", .5f, 180, false, "DOWN", "UP"},
    {"cal_yaw", "YAW LEFT / RIGHT", .5f, 180, false, "LEFT", "RIGHT"},
    {"cal_roll", "ROLL LEFT / RIGHT", .5f, 360, false, "LEFT", "RIGHT"},
}};
inline int FieldOf(const char* key) {
  for (int i = 0; i < kFields; ++i)
    if (std::strcmp(key, kRows[size_t(i)].key) == 0) return i;
  return -1;
}
constexpr int Count(int f) { return 2 * kRows[size_t(f)].half + 1; }

constexpr int kTypes = 60;  // eWeapon
struct Calib {
  std::array<int, kFields> n{};  // steps from 0
  bool operator==(const Calib&) const = default;
  bool zero() const { return *this == Calib{}; }
};
using Table = std::array<Calib, kTypes>;

// "15 MM RIGHT", "0.5 DEG UP", "0"
inline std::string Label(int f, int steps) {
  const Row& r = kRows[size_t(f)];
  if (steps == 0) return "0";
  const float v = std::fabs(float(steps) * r.step);
  char text[40];
  std::snprintf(text, sizeof text, "%g %s %s", double(v), r.mm ? "MM" : "DEG", steps > 0 ? r.plus : r.minus);
  return text;
}
// The options of a row (static storage: the menu keeps the pointers).
inline std::vector<const char*> Options(int f) {
  static std::array<std::vector<std::string>, kFields> text;
  auto& t = text[size_t(f)];
  if (t.empty())
    for (int i = 0; i < Count(f); ++i) t.push_back(Label(f, i - kRows[size_t(f)].half));
  std::vector<const char*> o;
  for (const auto& s : t) o.push_back(s.c_str());
  return o;
}

// ---- weapon_calib.txt: "type.<eWeapon>=x y z pitch yaw roll" (mm, degrees), only the calibrated types. Two more numbers
// (a fine aim right / up) are read from older files into yaw and pitch. ----
inline void Write(std::ostream& out, const Table& t) {
  out << "# weapon calibration: right up forward (mm), pitch yaw roll (degrees)\n";
  for (int k = 0; k < kTypes; ++k) {
    if (t[size_t(k)].zero()) continue;
    out << "type." << k << "=";
    for (int f = 0; f < kFields; ++f) out << (f ? " " : "") << float(t[size_t(k)].n[size_t(f)]) * kRows[size_t(f)].step;
    out << "\n";
  }
}
inline int Read(std::istream& in, Table* t) {
  *t = Table{};
  int n = 0;
  std::string line;
  while (std::getline(in, line)) {
    int k = -1, used = 0;
    if (std::sscanf(line.c_str(), "type.%d=%n", &k, &used) != 1 || !used || k < 0 || k >= kTypes) continue;
    std::array<float, kFields + 2> v{};
    const char* p = line.c_str() + used;
    int have = 0;
    for (; have < kFields + 2; ++have) {
      char* end = nullptr;
      v[size_t(have)] = std::strtof(p, &end);
      if (end == p || !std::isfinite(v[size_t(have)])) break;
      p = end;
    }
    const bool ok = have >= kFields;
    if (have == kFields + 2) v[kYaw] += v[kFields], v[kPitch] += v[kFields + 1];
    Calib c;
    for (int f = 0; f < kFields && ok; ++f) {
      const float half = float(kRows[size_t(f)].half);
      c.n[size_t(f)] = int(std::lround(std::clamp(v[size_t(f)] / kRows[size_t(f)].step, -half, half)));
    }
    if (!ok) continue;
    (*t)[size_t(k)] = c;
    ++n;
  }
  return n;
}

// ---- the pose ----
struct Amounts {
  std::array<float, kFields> v{};  // metres, degrees
  bool zero() const {
    for (float x : v)
      if (x != 0.f) return false;
    return true;
  }
};
inline Amounts AmountsOf(const Calib& c) {
  Amounts a;
  for (int f = 0; f < kFields; ++f) a.v[size_t(f)] = float(c.n[size_t(f)]) * kRows[size_t(f)].step * (kRows[size_t(f)].mm ? 1e-3f : 1.f);
  return a;
}
// The profile in the other hand: the same picture in a mirror.
constexpr bool MirroredField(int f) { return f == kX || f == kYaw || f == kRoll; }
inline Amounts Mirrored(Amounts a) {
  for (int f = 0; f < kFields; ++f)
    if (MirroredField(f)) a.v[size_t(f)] = -a.v[size_t(f)];
  return a;
}
// Toward `to` (a menu step, a weapon put away): no jump of the hand.
inline void Approach(Amounts& a, const Amounts& to, float dt, float tau = .05f) {
  const float k = dt > 0.f ? 1.f - std::exp(-dt / tau) : 0.f;
  for (int f = 0; f < kFields; ++f) {
    float& x = a.v[size_t(f)];
    const float y = to.v[size_t(f)];
    x += (y - x) * k;
    if (std::fabs(y - x) < (kRows[size_t(f)].mm ? 1e-5f : 1e-3f)) x = y;
  }
}
// The aim frame of a Touch grip: forward (0, -s, -s), up (0, s, -s), right (1, 0, 0).
constexpr float kS = .70710678f;
inline quest_hand_lead::Q Turn(float yaw_deg, float pitch_deg, float roll_deg) {
  namespace hl = quest_hand_lead;
  constexpr float kRad = 3.14159265f / 180.f;
  const hl::Q yaw = hl::Exp(hl::Mul(hl::V{0.f, kS, -kS}, -yaw_deg * kRad)), pitch = hl::Exp(hl::V{pitch_deg * kRad, 0.f, 0.f}),
              roll = hl::Exp(hl::Mul(hl::V{0.f, -kS, -kS}, roll_deg * kRad));
  return hl::Mul(hl::Mul(yaw, pitch), roll);
}
inline quest_hand_lead::Pose Apply(const quest_hand_lead::Pose& grip, const Amounts& a) {
  namespace hl = quest_hand_lead;
  if (a.zero()) return grip;
  const hl::V off{a.v[kX], (a.v[kY] - a.v[kZ]) * kS, (-a.v[kY] - a.v[kZ]) * kS};
  const hl::Q turn = Turn(a.v[kYaw], a.v[kPitch], a.v[kRoll]);
  return {hl::Add(grip.p, hl::Rotate(grip.q, off)), hl::Normalized(hl::Mul(grip.q, turn))};
}

}  // namespace quest_weapon_calib
