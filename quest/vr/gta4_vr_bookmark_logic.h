// VR BOOKMARKS: pure logic, host-tested (quest/vr/tests/vr_bookmark_tests.cpp). The RDR1 TELEPORT spots
// (native/src/stereo/Teleport.h: SAVE SPOT / SPOT k rows, <files>/rdrvr/teleport-spots.txt "n x y z heading label view=
// pitch=", debug.rdrvr.teleport <n>[:tag] | x,y,z[,h], baseline rule, closed-loop view restore tp03) ported to GTA IV:
//   <files>/bookmarks.txt, one line per bookmark:  n x y z heading label key=value key=value ...
//   n = the bookmark number (max + 1 on save; NOT the line order as in RDR1: deleting a line keeps the numbers), x y z =
//   GET_CHAR_COORDINATES (the vehicle's position in a vehicle; world Z up), heading = GET_CHAR_HEADING (deg), label =
//   MENU-/PROP-/CHEAT-<YYYYMMDD_HHMMSS>; then key=value tokens (no blanks; the keys are listed in the doc). Lines
//   starting with '#' and blank lines are skipped; a malformed line is counted and skipped (never fatal).
// Also: the debug.gta4.bookmark_goto value parser and the closed-loop VIEW HOLD (the camera hook's yaw / pitch offsets
// that put the rendered view on the recorded world direction, RDR1 tp03 viewController with its sign learning).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace gta4_bookmark {

inline constexpr int kFormatVersion = 1;
inline constexpr const char* kFileHeader =
    "# GTA IV Quest VR bookmarks v1: n x y z heading label key=value ...";
inline constexpr int kLast = -1;  // "LAST": the last line of the file

struct Bookmark {
  int n = 0;
  double x = 0, y = 0, z = 0, heading = 0;
  std::string label;
  std::vector<std::pair<std::string, std::string>> kv;  // file order

  const std::string* Get(const char* key) const {
    for (const auto& p : kv)
      if (p.first == key) return &p.second;
    return nullptr;
  }
  void Set(const std::string& key, const std::string& value);
};

// A value / label as one token: blanks, '=', '#' and control characters become '_'; empty becomes "-".
inline std::string Sanitize(const std::string& v) {
  std::string s;
  s.reserve(v.size());
  for (unsigned char c : v) s += (c <= ' ' || c == '=' || c == '#' || c == 0x7F) ? '_' : char(c);
  return s.empty() ? std::string("-") : s;
}
// A key: [a-z0-9_.] only (anything else '_'); empty -> "_".
inline std::string SanitizeKey(const std::string& k) {
  std::string s;
  for (unsigned char c : k)
    s += ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.') ? char(c)
         : (c >= 'A' && c <= 'Z')                                                  ? char(c - 'A' + 'a')
                                                                                    : '_';
  return s.empty() ? std::string("_") : s;
}

inline void Bookmark::Set(const std::string& key, const std::string& value) {
  const std::string k = SanitizeKey(key), v = Sanitize(value);
  for (auto& p : kv)
    if (p.first == k) {
      p.second = v;
      return;
    }
  kv.emplace_back(k, v);
}

inline bool ParseNumber(const std::string& t, double* out) {
  if (t.empty()) return false;
  char* end = nullptr;
  const double v = std::strtod(t.c_str(), &end);
  if (end == t.c_str() || *end || !std::isfinite(v)) return false;
  *out = v;
  return true;
}
inline bool ParseInt(const std::string& t, long* out) {
  if (t.empty()) return false;
  char* end = nullptr;
  const long v = std::strtol(t.c_str(), &end, 0);  // 0x.. allowed (model hashes)
  if (end == t.c_str() || *end) return false;
  *out = v;
  return true;
}

inline std::vector<std::string> Split(const std::string& s, char sep) {
  std::vector<std::string> out;
  size_t at = 0;
  for (;;) {
    const size_t k = s.find(sep, at);
    out.push_back(s.substr(at, k == std::string::npos ? std::string::npos : k - at));
    if (k == std::string::npos) return out;
    at = k + 1;
  }
}

// Typed reads of a key (false: missing or malformed).
inline bool GetDouble(const Bookmark& b, const char* key, double* out) {
  const std::string* v = b.Get(key);
  return v && ParseNumber(*v, out);
}
inline bool GetInt(const Bookmark& b, const char* key, long* out) {
  const std::string* v = b.Get(key);
  return v && ParseInt(*v, out);
}
inline bool GetVec(const Bookmark& b, const char* key, double* out, int count) {
  const std::string* v = b.Get(key);
  if (!v) return false;
  const auto parts = Split(*v, ',');
  if (int(parts.size()) != count) return false;
  for (int i = 0; i < count; ++i)
    if (!ParseNumber(parts[size_t(i)], &out[i])) return false;
  return true;
}
inline std::string FormatVec(const double* v, int count, int decimals) {
  std::string s;
  char t[48];
  for (int i = 0; i < count; ++i) {
    std::snprintf(t, sizeof(t), "%s%.*f", i ? "," : "", decimals, v[i]);
    s += t;
  }
  return s;
}

inline std::string FormatLine(const Bookmark& b) {
  char head[160];
  std::snprintf(head, sizeof(head), "%d %.3f %.3f %.3f %.2f ", b.n, b.x, b.y, b.z, b.heading);
  std::string s = head;
  s += Sanitize(b.label);
  for (const auto& p : b.kv) s += " " + SanitizeKey(p.first) + "=" + Sanitize(p.second);
  return s;
}

enum class LineKind { kBookmark, kSkip, kBad };
// One line (without the newline; a trailing CR is ignored). kBad sets *why.
inline LineKind ParseLine(const std::string& raw, Bookmark* out, std::string* why) {
  std::string line = raw;
  while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
  size_t first = line.find_first_not_of(" \t");
  if (first == std::string::npos || line[first] == '#') return LineKind::kSkip;
  std::vector<std::string> tok;
  for (size_t at = first; at < line.size();) {
    const size_t e = line.find_first_of(" \t", at);
    const std::string t = line.substr(at, e == std::string::npos ? std::string::npos : e - at);
    if (!t.empty()) tok.push_back(t);
    if (e == std::string::npos) break;
    at = line.find_first_not_of(" \t", e);
    if (at == std::string::npos) break;
  }
  const auto bad = [&](const char* w) {
    if (why) *why = w;
    return LineKind::kBad;
  };
  if (tok.size() < 6) return bad("fewer than 6 fields");
  Bookmark b;
  long n = 0;
  if (!ParseInt(tok[0], &n) || n <= 0 || n > 1000000) return bad("bad number");
  b.n = int(n);
  if (!ParseNumber(tok[1], &b.x) || !ParseNumber(tok[2], &b.y) || !ParseNumber(tok[3], &b.z) ||
      !ParseNumber(tok[4], &b.heading))
    return bad("bad x y z heading");
  if (std::fabs(b.x) > 1e5 || std::fabs(b.y) > 1e5 || std::fabs(b.z) > 1e5) return bad("coordinate out of range");
  if (tok[5].find('=') != std::string::npos) return bad("label missing");
  b.label = tok[5];
  for (size_t i = 6; i < tok.size(); ++i) {
    const size_t eq = tok[i].find('=');
    if (eq == std::string::npos || eq == 0) return bad("token without key=value");
    const std::string k = tok[i].substr(0, eq), v = tok[i].substr(eq + 1);
    if (v.empty()) return bad("empty value");
    if (b.Get(k.c_str())) return bad("duplicate key");
    b.kv.emplace_back(k, v);
  }
  *out = b;
  return LineKind::kBookmark;
}

struct ParsedFile {
  std::vector<Bookmark> items;  // file order
  int bad = 0, first_bad_line = 0;
  std::string first_bad_why;
};
inline ParsedFile ParseText(const std::string& text) {
  ParsedFile f;
  size_t at = 0;
  int line_no = 0;
  while (at <= text.size()) {
    const size_t e = text.find('\n', at);
    const std::string line = text.substr(at, e == std::string::npos ? std::string::npos : e - at);
    ++line_no;
    Bookmark b;
    std::string why;
    const LineKind k = ParseLine(line, &b, &why);
    if (k == LineKind::kBookmark) {
      f.items.push_back(b);
    } else if (k == LineKind::kBad) {
      if (!f.bad) {
        f.first_bad_line = line_no;
        f.first_bad_why = why;
      }
      ++f.bad;
    }
    if (e == std::string::npos) break;
    at = e + 1;
  }
  return f;
}

inline int NextNumber(const std::vector<Bookmark>& items) {
  int m = 0;
  for (const auto& b : items) m = std::max(m, b.n);
  return m + 1;
}
// kLast: the last line; otherwise the LAST line carrying that number (an appended duplicate wins). -1 = none.
inline int FindIndex(const std::vector<Bookmark>& items, int n) {
  if (items.empty()) return -1;
  if (n == kLast) return int(items.size()) - 1;
  for (int i = int(items.size()) - 1; i >= 0; --i)
    if (items[size_t(i)].n == n) return i;
  return -1;
}
// Up to `count` distinct numbers, newest (last line) first: the GO TO POSITION row's options after LAST.
inline std::vector<int> Newest(const std::vector<Bookmark>& items, int count) {
  std::vector<int> out;
  for (int i = int(items.size()) - 1; i >= 0 && int(out.size()) < count; --i)
    if (std::find(out.begin(), out.end(), items[size_t(i)].n) == out.end()) out.push_back(items[size_t(i)].n);
  return out;
}
// The GO TO POSITION option index -> bookmark number: 0 = LAST, k = newest[k - 1]; 0 = none (unused option).
inline int OptionToNumber(int option, const std::vector<int>& newest) {
  if (option <= 0) return kLast;
  return option <= int(newest.size()) ? newest[size_t(option - 1)] : 0;
}

// ---- debug.gta4.bookmark_goto -------------------------------------------------------------------------------------
// ""/"0"/"-"  -> release (no hold, nothing restored)
// "N[:tag]"   -> bookmark N (any new value acts once; a new :tag repeats the same N)
// "LAST[:tag]"-> the last line
// "@x,y,z[,heading][,foot][:tag]" -> those coordinates (moves the player's vehicle unless ",foot"; no world, no hold)
struct GotoRequest {
  enum Kind { kRelease, kNumber, kLastOne, kCoords } kind = kRelease;
  int n = 0;
  double x = 0, y = 0, z = 0, heading = 0;
  bool has_heading = false, foot = false;
  std::string tag;
};
inline bool ParseGoto(const std::string& value, GotoRequest* out) {
  std::string v;
  for (char c : value)
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n') v += c;
  GotoRequest r;
  const size_t colon = v.find(':');
  if (colon != std::string::npos) {
    r.tag = v.substr(colon + 1);
    v = v.substr(0, colon);
  }
  if (v.empty() || v == "0" || v == "-") {
    if (!r.tag.empty() && v.empty()) return false;  // ":x" alone is a typo
    *out = r;
    return true;
  }
  if (v == "LAST" || v == "last") {
    r.kind = GotoRequest::kLastOne;
    *out = r;
    return true;
  }
  if (v[0] == '@') {
    auto parts = Split(v.substr(1), ',');
    if (!parts.empty() && (parts.back() == "foot" || parts.back() == "FOOT")) {
      r.foot = true;
      parts.pop_back();
    }
    if (parts.size() != 3 && parts.size() != 4) return false;
    double c[4] = {};
    for (size_t i = 0; i < parts.size(); ++i)
      if (!ParseNumber(parts[i], &c[i])) return false;
    if (std::fabs(c[0]) > 1e5 || std::fabs(c[1]) > 1e5 || std::fabs(c[2]) > 1e5) return false;
    r.kind = GotoRequest::kCoords;
    r.x = c[0];
    r.y = c[1];
    r.z = c[2];
    r.has_heading = parts.size() == 4;
    r.heading = c[3];
    *out = r;
    return true;
  }
  long n = 0;
  if (!ParseInt(v, &n) || n <= 0 || n > 1000000 || v.find_first_not_of("0123456789") != std::string::npos) return false;
  r.kind = GotoRequest::kNumber;
  r.n = int(n);
  *out = r;
  return true;
}

// ---- angles ---------------------------------------------------------------------------------------------------------
inline double WrapDeg(double a) {
  a = std::fmod(a, 360.0);
  if (a <= -180.0) a += 360.0;
  if (a > 180.0) a -= 360.0;
  return a;
}
// World forward (Z up) -> the GTA heading convention: 0 = +Y, 90 = -X (counter-clockwise seen from above).
inline double YawFromForward(double fx, double fy) { return std::atan2(-fx, fy) * 57.29577951308232; }
inline double PitchFromForward(double fx, double fy, double fz) {
  const double l = std::sqrt(fx * fx + fy * fy + fz * fz);
  if (!(l > 1e-9)) return 0.0;
  return std::asin(std::clamp(fz / l, -1.0, 1.0)) * 57.29577951308232;
}
// Yaw / pitch of an OpenXR orientation (x right, y up, -z forward) in tracking space (the HMD's own direction).
inline void HmdYawPitch(const float q[4], double* yaw, double* pitch) {
  const double x = q[0], y = q[1], z = q[2], w = q[3];
  // forward = q * (0,0,-1)
  const double fx = -(2.0 * (x * z + w * y)), fy = -(2.0 * (y * z - w * x)), fz = -(1.0 - 2.0 * (x * x + y * y));
  *yaw = std::atan2(-fx, -fz) * 57.29577951308232;  // + = turned left (about +Y)
  *pitch = std::asin(std::clamp(fy, -1.0, 1.0)) * 57.29577951308232;
}

// ---- VIEW HOLD (camera hook; RDR1 tp03 viewController) --------------------------------------------------------------
// The camera post-multiplies the head rotation by yaw `off_yaw` (about +Y) then pitch `off_pitch` (about +X) and measures
// the rendered world forward in the same frame; Step() moves the offsets toward the recorded view. The sign between an
// offset and the measured angle is learnt (an unimproved error after a step flips it, at most kMaxFlips per axis).
struct ViewHold {
  bool active = false, hold_pitch = true;
  double target_yaw = 0, target_pitch = 0;
  double off_yaw = 0, off_pitch = 0;
  int sign_yaw = 1, sign_pitch = 1, flips_yaw = 0, flips_pitch = 0;
  double last_err_yaw = 0, last_step_yaw = 0, last_err_pitch = 0, last_step_pitch = 0;
  double err_yaw = 0, err_pitch = 0;
  uint32_t steps = 0, settled = 0;  // settled = consecutive steps within kTolDeg on both axes
};
inline constexpr double kGain = 0.8, kMaxStepDeg = 45.0, kTolDeg = 1.0, kLearnDeg = 2.0, kMaxPitchOff = 80.0;
inline constexpr int kMaxFlips = 4;

inline void Engage(ViewHold& h, double yaw, double pitch, bool hold_pitch) {
  ViewHold n;
  n.active = true;
  n.hold_pitch = hold_pitch;
  n.target_yaw = WrapDeg(yaw);
  n.target_pitch = std::clamp(pitch, -85.0, 85.0);
  h = n;
}
inline void Release(ViewHold& h) { h = ViewHold{}; }

inline void StepAxis(double err, double* off, int* sign, int* flips, double* last_err, double* last_step, bool wrap,
                     double limit) {
  if (*last_step != 0.0 && std::fabs(*last_err) > kLearnDeg && *flips < kMaxFlips &&
      std::fabs(err) > std::fabs(*last_err) - 0.25 * std::fabs(*last_step)) {
    *sign = -*sign;
    ++*flips;
  }
  double step = *sign * kGain * err;
  step = std::clamp(step, -kMaxStepDeg, kMaxStepDeg);
  double o = *off + step;
  o = wrap ? WrapDeg(o) : std::clamp(o, -limit, limit);
  *last_step = o - *off;
  *off = o;
  *last_err = err;
}
inline void Step(ViewHold& h, double measured_yaw, double measured_pitch) {
  if (!h.active || !std::isfinite(measured_yaw) || !std::isfinite(measured_pitch)) return;
  h.err_yaw = WrapDeg(h.target_yaw - measured_yaw);
  h.err_pitch = h.hold_pitch ? h.target_pitch - measured_pitch : 0.0;
  StepAxis(h.err_yaw, &h.off_yaw, &h.sign_yaw, &h.flips_yaw, &h.last_err_yaw, &h.last_step_yaw, true, 180.0);
  if (h.hold_pitch)
    StepAxis(h.err_pitch, &h.off_pitch, &h.sign_pitch, &h.flips_pitch, &h.last_err_pitch, &h.last_step_pitch, false,
             kMaxPitchOff);
  ++h.steps;
  h.settled = (std::fabs(h.err_yaw) < kTolDeg && std::fabs(h.err_pitch) < kTolDeg) ? h.settled + 1 : 0;
}

// ---- result of a restore --------------------------------------------------------------------------------------------
inline double HorizontalError(double ax, double ay, double bx, double by) {
  return std::sqrt((ax - bx) * (ax - bx) + (ay - by) * (ay - by));
}
inline constexpr double kDoneHorizontalM = 2.0;  // RDR1 tp02: DONE when the horizontal distance < 2 m (z: ground snap)

// FNV-1a 32 of a text (args.txt / live_cvars.txt identity in a record).
inline uint32_t Fnv1a(const std::string& s) {
  uint32_t h = 2166136261u;
  for (unsigned char c : s) h = (h ^ c) * 16777619u;
  return h;
}

}  // namespace gta4_bookmark
