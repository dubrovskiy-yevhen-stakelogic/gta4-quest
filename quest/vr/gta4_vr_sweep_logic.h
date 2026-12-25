// CUTSWEEP (plays ALL cutscenes and ALL tutorial cutscenes, to check them). The pure logic of the in-game sweep driver
// quest/vr/gta4_vr_sweep.cpp: the trigger prop, the plan file, the per-pass state machine and the GTA4Sweep line
// formats. Std only; host test quest/vr/tests/vr_sweep_tests.cpp (bash quest/vr/tests/run_vr_sweep_tests.sh).
//
// Trigger (re-read once a second from the IS_PLAYER_PLAYING post-hook; the value seen at the first poll after the
// start is only a baseline, as every debug.gta4 test prop: set a NEW value after "sweep ready"):
//   setprop debug.gta4.cutsweep <KIND>:<name>[:<passes>[:<run>]]
//     CUT:<cutscene>    START_CUTSCENE_NOW(<cutscene>) (the .cut name, e.g. rom1_b); setup from the plan row of that
//                       name when <files>/sweep_plan.tsv has one, else where the player stands
//     EXPL:<model>      a car of <model> (joaat of the lower-case name, e.g. admiral) created 8 m ahead and exploded,
//                       kExplCount times per pass; at the plan row "EXPL <model>" spot, else at kExplSpot (Roman's depot)
//     PLACE:<n>         the TELEPORT place n (gta4_vr_places.h, 0-based as cheat_teleport): no LOAD_SCENE (the cold
//                       streaming cost is the scene), 5 s still, then a 10 s head-yaw pan
//     PLAN:<a>[-<b>]    the plan rows a..b (by idx, kinds CUT / EXPL / PLACE / LIVE) one after the other
//     LIVE:<script>     (S4) the mission / ambient script started out of flow (REQUEST_SCRIPT ->
//                       HAS_SCRIPT_LOADED -> START_NEW_SCRIPT on a hook call made by the thread 'main'), played while it
//                       lives: its own cutscenes are skipped by the game's skip pulse, its scripted cameras counted
//                       (ACTIVATE_SCRIPTED_CAMS wrap), with the assist (plan src token 'assist' / direct LIVE:<s>+) the
//                       gates it waits on are passed for it (LiveAssist below); TERMINATE_ALL_SCRIPTS_WITH_THIS_NAME at
//                       the end. (The help scripts
//                       carfoodrunjack / romanblips) plan src tokens 'hold' (control off at the setup) and
//                       'endhelp=<KEY>' (end when that help is gone, the script held on its poll: OnHelpPoll); the
//                       proof lines (OnHelp / OnCamPos); START's stack falls back once (LiveStackFallback)
//                       'settle=<s>': the setup waits that long after the teleport (streaming of our own move stays out
//                       of ph=cam); a held pass ends kLiveHoldTailMs after the hold starts and is REFUSED
//                       (why=kill-failed) when the script's instance count never reached 0 in its settle
//     SCAM              recognised and refused (the CAMPATH replay is not built; the recorder is: gta4_vr_campath)
//     passes 1..9 (default 2: cold, then warm), run = a free tag [A-Za-z0-9_.-]{1,24} carried into every line
//   setprop debug.gta4.cutsweep off | 0 | stop | (empty)   aborts the scene / batch in flight (end reason=abort)
// While this session's sweep is engaged (SaveGate below: the driver active, a NEW accepted value not yet cleared, or the
// runner's fresh launch hold 'hold:<device epoch s>'; never a launch leftover), DO_AUTO_SAVE and ACTIVATE_SAVE_MENU do
// nothing (gta4_vr_sweep.cpp; "sweep save blocked").
//
// Plan file <files>/sweep_plan.tsv, the contract of quest/tools/cutscene/sweep_plan.py COLS ('#' lines, i.e. its
// "#idx..." header, and a bare "idx..." header are skipped; "-" = empty), 23 tab-separated columns:
//   idx kind name x y z heading room exx exy exz ipl text hour weather ls cap_s timeout_s deadline_s src prio dur_s
//   sections
//   exx exy exz = SET_CUTSCENE_EXTRA_ROOM_POS (all three or none), text = "NAME[:slot]" (LOAD_ADDITIONAL_TEXT only with a
//   slot: the plan's R1AUD-style blocks carry none and are not loaded, a guessed slot could replace live text),
//   ls = 1: LOAD_SCENE after the teleport (only where the game's own start site has one), cap_s '-' / 0 = the full
//   length, timeout_s '-' / 0 = kDefaultCutTimeoutS; deadline_s (the runner's watchdog), prio, dur_s, sections are
//   checked for shape only. EXPL row name EXPL = kExplDefaultModel; PLACE rows stand at their own x y z heading.
#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace gta4_sweep {

// ---- kinds ---------------------------------------------------------------------------------------------------------------
enum class Kind { kNone = 0, kCut, kExpl, kPlace, kPlan, kScam, kLive };
inline const char* KindName(Kind k) {
  switch (k) {
    case Kind::kCut: return "CUT";
    case Kind::kExpl: return "EXPL";
    case Kind::kPlace: return "PLACE";
    case Kind::kPlan: return "PLAN";
    case Kind::kScam: return "SCAM";
    case Kind::kLive: return "LIVE";
    default: return "-";
  }
}
inline std::string Upper(std::string s) {
  for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
  return s;
}
inline std::string Lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}
inline Kind KindFromText(const std::string& t) {
  const std::string u = Upper(t);
  if (u == "CUT") return Kind::kCut;
  if (u == "EXPL") return Kind::kExpl;
  if (u == "PLACE") return Kind::kPlace;
  if (u == "PLAN") return Kind::kPlan;
  if (u == "SCAM") return Kind::kScam;
  if (u == "LIVE") return Kind::kLive;
  return Kind::kNone;
}

// ---- names ---------------------------------------------------------------------------------------------------------------
constexpr size_t kMaxName = 23;  // a .cut / model name (the guest copy is written as a C string into native scratch)
inline bool IsIdent(const std::string& s, size_t max_len) {
  if (s.empty() || s.size() > max_len) return false;
  for (char c : s)
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
  return true;
}
// (tut2-1220) a GXT help key as the scripts pass it to PRINT_HELP (CARSAVE, ROBB_1): read from guest memory, logged
constexpr size_t kMaxHelpKey = 15;
// The key at a guest string (up to kMaxHelpKey + 1 bytes read): "" when it is not an identifier of that length.
inline std::string HelpKeyFrom(const char* p, size_t avail) {
  std::string k;
  for (size_t i = 0; i < avail && i <= kMaxHelpKey && p[i]; ++i) k.push_back(p[i]);
  return IsIdent(k, kMaxHelpKey) && k.size() < avail && !p[k.size()] ? k : std::string();
}
inline bool SameKey(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (std::toupper(static_cast<unsigned char>(a[i])) != std::toupper(static_cast<unsigned char>(b[i]))) return false;
  return true;
}
constexpr size_t kMaxRun = 40;  // the runner's tags are sw<MMDDhhmmss>.L<n>.N<n> (~22)
inline bool IsRunTag(const std::string& s) {
  if (s.empty() || s.size() > kMaxRun) return false;
  for (char c : s)
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == '-')) return false;
  return true;
}
// Strict non-negative decimal (no sign, no junk, at most 6 digits).
inline bool ParseUint(const std::string& s, int* out) {
  if (s.empty() || s.size() > 6) return false;
  int v = 0;
  for (char c : s) {
    if (c < '0' || c > '9') return false;
    v = v * 10 + (c - '0');
  }
  *out = v;
  return true;
}

// GTA IV model hash: Jenkins one-at-a-time of the lower-case name (GET_HASH_KEY).
inline uint32_t Joaat(const std::string& name) {
  uint32_t h = 0;
  for (char ch : name) {
    h += uint32_t(static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(ch))));
    h += h << 10;
    h ^= h >> 6;
  }
  h += h << 3;
  h ^= h >> 11;
  h += h << 15;
  return h;
}

// ---- the trigger prop ----------------------------------------------------------------------------------------------------
constexpr int kDefaultPasses = 2, kMaxPasses = 9;
struct Trigger {
  bool ok = false;     // a scene / batch to start
  bool abort = false;  // stop what runs
  Kind kind = Kind::kNone;
  std::string name;    // CUT: the cutscene, EXPL: the model (lower case), PLACE: the index text, PLAN: "a-b"
  int passes = kDefaultPasses;
  std::string run = "-";
  int place = -1;      // PLACE
  int from = -1, to = -1;  // PLAN
  bool assist = false;     // LIVE:<script>+ (the assist on)
  std::string err;
};
inline std::vector<std::string> Split(const std::string& s, char sep) {
  std::vector<std::string> out;
  size_t at = 0;
  for (;;) {
    const size_t e = s.find(sep, at);
    out.push_back(s.substr(at, e == std::string::npos ? std::string::npos : e - at));
    if (e == std::string::npos) break;
    at = e + 1;
  }
  return out;
}
inline Trigger ParseTrigger(const std::string& raw, int place_count) {
  Trigger t;
  std::string v = raw;
  while (!v.empty() && (v.back() == ' ' || v.back() == '\n' || v.back() == '\r')) v.pop_back();
  const std::string u = Upper(v);
  if (v.empty() || u == "0" || u == "OFF" || u == "STOP" || u == "ABORT") {
    t.abort = true;
    return t;
  }
  const std::vector<std::string> f = Split(v, ':');
  auto bad = [&](const char* why) {
    t.ok = false;
    t.err = why;
    return t;
  };
  if (f.size() < 2 || f.size() > 4) return bad("want <KIND>:<name>[:<passes>[:<run>]]");
  t.kind = KindFromText(f[0]);
  if (t.kind == Kind::kNone) return bad("unknown kind (CUT EXPL PLACE PLAN SCAM LIVE)");
  if (t.kind == Kind::kLive && f.size() >= 2 && !f[1].empty() && f[1].back() == '+') t.assist = true;
  if (f.size() >= 3) {
    int p = 0;
    if (!ParseUint(f[2], &p) || p < 1 || p > kMaxPasses) return bad("passes must be 1..9");
    t.passes = p;
  }
  if (f.size() == 4) {
    if (!IsRunTag(f[3])) return bad("run tag must be [A-Za-z0-9_.-]{1,40}");
    t.run = f[3];
  }
  const std::string& n = f[1];
  switch (t.kind) {
    case Kind::kCut:
      if (!IsIdent(n, kMaxName)) return bad("cutscene name must be [A-Za-z0-9_]{1,23}");
      t.name = n;
      break;
    case Kind::kExpl:
      if (!IsIdent(n, kMaxName)) return bad("model name must be [A-Za-z0-9_]{1,23}");
      t.name = Lower(n);
      break;
    case Kind::kPlace: {
      int i = 0;
      if (!ParseUint(n, &i) || i >= place_count) return bad("place index out of range");
      t.place = i;
      t.name = n;
      break;
    }
    case Kind::kPlan: {
      const size_t dash = n.find('-');
      int a = 0, b = 0;
      if (dash == std::string::npos) {
        if (!ParseUint(n, &a)) return bad("plan range must be <a> or <a>-<b>");
        b = a;
      } else if (!ParseUint(n.substr(0, dash), &a) || !ParseUint(n.substr(dash + 1), &b)) {
        return bad("plan range must be <a> or <a>-<b>");
      }
      if (b < a) return bad("plan range end before start");
      t.from = a;
      t.to = b;
      t.name = std::to_string(a) + "-" + std::to_string(b);
      break;
    }
    case Kind::kLive: {
      const std::string sn = t.assist ? n.substr(0, n.size() - 1) : n;
      if (!IsIdent(sn, kMaxName)) return bad("script name must be [A-Za-z0-9_]{1,23} (+ = assist)");
      if (Lower(sn) == "ambsavebed") return bad("ambsavebed opens the save menu: never started");
      t.name = Lower(sn);
      break;
    }
    case Kind::kScam:
      return bad("SCAM needs the CAMPATH replay (slice S4 part 2): not built");
    default:
      return bad("unknown kind");
  }
  t.ok = true;
  return t;
}

// The design / runner prop (quest/tools/vrcheck/cutscene_sweep.sh):
//   setprop debug.gta4.sweep <from>:<to>:<run>   = PLAN:<from>-<to>:2:<run> (each plan row cold, then warm)
//   off | 0 | stop | (empty)                     aborts, as for debug.gta4.cutsweep
inline Trigger ParseSweepProp(const std::string& raw) {
  const std::vector<std::string> f = Split(raw, ':');
  if (f.size() == 3) return ParseTrigger("PLAN:" + f[0] + "-" + f[1] + ":2:" + f[2], 0);
  Trigger t = ParseTrigger(raw, 0);
  if (t.abort) return t;
  Trigger bad;
  bad.err = "want <from>:<to>:<run>";
  return bad;
}

// ---- the save no-op gate ---------------------------------------------------------------------------
// DO_AUTO_SAVE / ACTIVATE_SAVE_MENU are no-ops only while THIS session's sweep is engaged: the driver runs a batch, or a
// prop got a NEW value in this session that its parser accepted (Trigger.ok) and has not since gone back to an abort value
// (empty | 0 | off | stop | abort). A value already set at the first poll (the launch baseline: a killed run's leftover,
// or the runner's 'hold' placeholder) never blocks: props live until a headset reboot, and before this rule an aborted
// sweep followed by a player's session on such a build was a game without saves. A refused new value keeps the state
// it found (it does not abort what runs either, gta4_vr_sweep.cpp HandleTrigger). Props are indexed 0 = cutsweep,
// 1 = sweep.
//
// The launch hold (unify-1220 merge): the runner (cutscene_sweep.sh launch_game) sets 'hold:<device epoch s>' right
// before every am start, the stamp read by the device shell itself. Under the rule above a plain 'hold' was a baseline
// and saves ran between the start and the first row (the runner's comment said the no-ops covered it). A baseline that
// is a FRESH hold - stamped at most kLaunchHoldMaxAgeS before this process started and not after it (kLaunchHoldSkewS)
// - is this launch's own: it blocks (reason launch-hold) from the start, before the first poll too, until the prop
// changes (the runner's range takes over as a session trigger; empty / off releases at once). A killed run's hold read
// by a later launch is stale (older than the window) = a leftover like any other: allowed. Plain 'hold' (older runners)
// is never fresh.
constexpr int64_t kLaunchHoldMaxAgeS = 120;
constexpr int64_t kLaunchHoldSkewS = 2;
inline bool ParseLaunchHold(const std::string& v, int64_t* stamp) {
  static const char kPre[] = "hold:";
  const size_t n = sizeof(kPre) - 1;
  if (v.size() <= n || v.size() > n + 12 || v.compare(0, n, kPre) != 0) return false;
  int64_t x = 0;
  for (size_t i = n; i < v.size(); ++i) {
    if (v[i] < '0' || v[i] > '9') return false;
    x = x * 10 + (v[i] - '0');
  }
  if (stamp) *stamp = x;
  return true;
}
// proc_start_s = this process's start (device epoch s; <= 0 = unknown: never fresh).
inline bool LaunchHoldFresh(const std::string& v, int64_t proc_start_s) {
  int64_t st = 0;
  if (proc_start_s <= 0 || !ParseLaunchHold(v, &st)) return false;
  return st <= proc_start_s + kLaunchHoldSkewS && proc_start_s - st <= kLaunchHoldMaxAgeS;
}
inline bool IsAbortValue(const std::string& v) { return ParseTrigger(v, 0).abort; }
// One poll of one prop (PollProp): first = the baseline poll, changed = differs from the last poll, t = its parse;
// fresh_hold = (first poll only) the baseline is this launch's fresh hold (LaunchHoldFresh).
inline bool SaveEngagedAfterPoll(bool engaged, bool first, bool changed, const Trigger& t, bool fresh_hold = false) {
  if (first) return fresh_hold;
  if (!changed) return engaged;
  if (t.abort) return false;
  if (t.ok) return true;
  return engaged;
}
struct SaveGateIn {
  bool driver_active = false;
  bool engaged[2] = {false, false};
  bool polled[2] = {false, false};  // the baseline taken (else `baseline` is not known yet)
  bool hold[2] = {false, false};    // engaged by the fresh launch hold baseline, unchanged since (the reason only)
  int64_t proc_start_s = 0;         // this process's start (device epoch s): a fresh hold before the first poll
  std::string baseline[2], live[2];  // live = the prop as the save call reads it
};
struct SaveGateOut {
  bool blocked = false;
  const char* reason = "none";  // active | launch-hold | session-trigger | leftover (allowed, a launch value ignored) | none
  int prop = -1;                // session-trigger: the engaged prop; leftover: the ignored prop
};
inline SaveGateOut SaveGate(const SaveGateIn& in) {
  SaveGateOut o;
  if (in.driver_active) {
    o.blocked = true;
    o.reason = "active";
    return o;
  }
  for (int i = 0; i < 2; ++i) {
    if (in.engaged[i] && !IsAbortValue(in.live[i])) {  // cleared by the runner but not polled yet: allowed at once
      o.blocked = true;
      o.reason = in.hold[i] ? "launch-hold" : "session-trigger";
      o.prop = i;
      return o;
    }
    if (!in.polled[i] && LaunchHoldFresh(in.live[i], in.proc_start_s)) {  // this launch's hold, before the first poll
      o.blocked = true;
      o.reason = "launch-hold";
      o.prop = i;
      return o;
    }
  }
  for (int i = 0; i < 2; ++i) {
    if (!IsAbortValue(in.live[i]) && (!in.polled[i] || in.live[i] == in.baseline[i])) {
      o.reason = "leftover";
      o.prop = i;
      return o;
    }
  }
  return o;
}

// ---- the plan file -------------------------------------------------------------------------------------------------------
constexpr int kPlanColumns = 23;
constexpr double kDefaultCutTimeoutS = 480.0;
constexpr double kDefaultLiveTimeoutS = 120.0;  // a LIVE row without a timeout (the design's 120 s)
// Brain scripts: the engine starts them itself near their object / world point (the brain
// context: ambtv and carwash read the brain's object from their last static, 80 of 81 / 284 of 285; ambwardrobe gates
// on IS_WORLD_POINT_WITHIN_BRAIN_ACTIVATION_RANGE). START_NEW_SCRIPT out of flow has no such context: the script ends
// at once (TERMINATE_THIS_SCRIPT at 0x372 / 0x5f6 / 0x58e, live_scan.py). A brain LIVE row is never started: the setup
// puts the player at the row's position (list key at=, else the start spot), the driver waits for the engine's own
// instance (GET_NUMBER_OF_INSTANCES_OF_STREAMED_SCRIPT > 0) and adopts its thread (the first hook call by a thread of
// that name), then plays it with the assist as any LIVE row. The stop never marks the script unneeded (not ours).
inline bool IsBrainScript(const std::string& script) {
  const std::string n = Lower(script);
  return n == "ambtv" || n == "ambwardrobe" || n == "carwash";
}
// EXPL: the car of a plan row named EXPL (design 2.4: a common sedan; GTA IV "admiral").
constexpr const char* kExplDefaultModel = "admiral";  // the longest .cut (intro) is 263 s
struct PlanRow {
  int idx = -1;
  Kind kind = Kind::kNone;
  std::string name;
  bool has_pos = false;
  double x = 0, y = 0, z = 0, heading = 0;
  bool has_heading = false;
  std::string room, ipl, text;
  int text_slot = -1;
  bool has_xroom = false;
  double xroom[3] = {0, 0, 0};
  int hour = -1, weather = -1;
  bool load_scene = false;
  double cap_s = 0, timeout_s = 0;
  std::string src;
  // LIVE (from the src tokens of sweep_plan.py: 'assist', 'playcut', 'brain'): the assist on / the script's own
  // cutscenes played / a brain script (adopted, never started: IsBrainScript)
  bool assist = false, playcut = false, brain = false;
  // (tut2-1220) 'hold': the player control off at the setup (the placement holds until the script takes over);
  // 'endhelp=<KEY>': the pass ends when that help of the LIVE thread is gone (Driver::OnHelpPoll: the script is held
  // on its own IS_THIS_HELP_MESSAGE_BEING_DISPLAYED poll, so its end code - a mission pass - never runs)
  bool hold = false;
  std::string end_help;
  // 'settle=<s>' (0..60): the setup's wait after a teleport, when longer than kSetupSettleMs
  int64_t settle_ms = 0;
};
// One comma-separated token of a plan src field ("live,assist" has "assist").
inline bool SrcHas(const std::string& src, const char* token) {
  for (const std::string& t : Split(src, ','))
    if (t == token) return true;
  return false;
}
// (tut2-1220) The value of a "<key>=<value>" token of a plan src field ("" = none): endhelp=ROBB_1.
inline std::string SrcValue(const std::string& src, const char* key) {
  const std::string k = std::string(key) + "=";
  for (const std::string& t : Split(src, ','))
    if (t.size() > k.size() && t.compare(0, k.size(), k) == 0) return t.substr(k.size());
  return {};
}
struct Plan {
  std::vector<PlanRow> rows;
  int bad = 0, first_bad_line = 0;
  std::string first_bad_why;
};
inline bool ParseDouble(const std::string& s, double* out) {
  if (s.empty() || s.size() > 32) return false;
  char* end = nullptr;
  const double v = std::strtod(s.c_str(), &end);
  if (end == s.c_str() || *end || !std::isfinite(v)) return false;
  *out = v;
  return true;
}
inline bool Empty(const std::string& s) { return s.empty() || s == "-"; }
// One data line -> row; false + why on a malformed one.
inline bool ParsePlanLine(const std::string& line, PlanRow* r, std::string* why) {
  std::vector<std::string> c = Split(line, '\t');
  if (int(c.size()) != kPlanColumns) {
    *why = "want 23 tab-separated columns (sweep_plan.py COLS), got " + std::to_string(c.size());
    return false;
  }
  PlanRow p;
  if (!ParseUint(c[0], &p.idx)) return (*why = "idx"), false;
  p.kind = KindFromText(c[1]);
  if (p.kind != Kind::kCut && p.kind != Kind::kExpl && p.kind != Kind::kPlace && p.kind != Kind::kScam &&
      p.kind != Kind::kLive)
    return (*why = "kind"), false;
  if (!IsIdent(c[2], kMaxName)) return (*why = "name"), false;
  p.name = p.kind == Kind::kExpl ? Lower(c[2]) : c[2];
  const bool any_pos = !Empty(c[3]) || !Empty(c[4]) || !Empty(c[5]);
  if (any_pos) {
    if (!ParseDouble(c[3], &p.x) || !ParseDouble(c[4], &p.y) || !ParseDouble(c[5], &p.z)) return (*why = "x y z"), false;
    p.has_pos = true;
  }
  if (!Empty(c[6])) {
    if (!ParseDouble(c[6], &p.heading)) return (*why = "heading"), false;
    p.has_heading = true;
  }
  if (!Empty(c[7])) {
    if (!IsIdent(c[7], kMaxName)) return (*why = "room"), false;
    p.room = c[7];
  }
  const bool any_x = !Empty(c[8]) || !Empty(c[9]) || !Empty(c[10]);
  if (any_x) {
    if (!ParseDouble(c[8], &p.xroom[0]) || !ParseDouble(c[9], &p.xroom[1]) || !ParseDouble(c[10], &p.xroom[2]))
      return (*why = "exx exy exz"), false;
    p.has_xroom = true;
  }
  if (!Empty(c[11])) {
    if (!IsIdent(c[11], kMaxName)) return (*why = "ipl"), false;
    p.ipl = c[11];
  }
  if (!Empty(c[12])) {
    const size_t colon = c[12].find(':');
    const std::string name = c[12].substr(0, colon);
    if (!IsIdent(name, 15)) return (*why = "text"), false;
    p.text = name;
    if (colon != std::string::npos) {
      int slot = 0;
      if (!ParseUint(c[12].substr(colon + 1), &slot) || slot > 15) return (*why = "text slot"), false;
      p.text_slot = slot;
    }
  }
  if (!Empty(c[13])) {
    if (!ParseUint(c[13], &p.hour) || p.hour > 23) return (*why = "hour"), false;
  }
  if (!Empty(c[14])) {
    if (!ParseUint(c[14], &p.weather) || p.weather > 9) return (*why = "weather"), false;
  }
  if (!Empty(c[15])) {
    if (c[15] != "0" && c[15] != "1") return (*why = "ls"), false;
    p.load_scene = c[15] == "1";
  }
  if (!Empty(c[16]) && (!ParseDouble(c[16], &p.cap_s) || p.cap_s < 0 || p.cap_s > 3600)) return (*why = "cap_s"), false;
  if (!Empty(c[17]) && (!ParseDouble(c[17], &p.timeout_s) || p.timeout_s < 0 || p.timeout_s > 7200))
    return (*why = "timeout_s"), false;
  double ignored = 0;
  if (!Empty(c[18]) && !ParseDouble(c[18], &ignored)) return (*why = "deadline_s"), false;
  p.src = Empty(c[19]) ? "-" : c[19];
  if (!Empty(c[20]) && c[20] != "0" && c[20] != "1") return (*why = "prio"), false;
  if (!Empty(c[21]) && !ParseDouble(c[21], &ignored)) return (*why = "dur_s"), false;
  if (p.kind == Kind::kExpl && (p.name == "expl" || p.name.empty())) p.name = kExplDefaultModel;
  if (p.kind == Kind::kLive) {
    p.name = Lower(p.name);
    if (p.name == "ambsavebed") return (*why = "LIVE ambsavebed (the save menu) is never started"), false;
    p.assist = SrcHas(p.src, "assist");
    p.playcut = SrcHas(p.src, "playcut");
    p.brain = SrcHas(p.src, "brain");
    p.hold = SrcHas(p.src, "hold");
    p.end_help = SrcValue(p.src, "endhelp");
    if (!p.end_help.empty() && !IsIdent(p.end_help, kMaxHelpKey)) return (*why = "endhelp"), false;
    const std::string st = SrcValue(p.src, "settle");
    int settle_s = 0;
    if (!st.empty() && (!ParseUint(st, &settle_s) || settle_s > 60)) return (*why = "settle"), false;
    p.settle_ms = int64_t(settle_s) * 1000;
  }
  if (p.kind == Kind::kPlace && !p.has_pos) {
    int i = 0;
    if (!ParseUint(p.name, &i)) return (*why = "PLACE row needs x y z or a place index name"), false;
  }
  *r = p;
  return true;
}
inline Plan ParsePlan(const std::string& text) {
  Plan plan;
  int line_no = 0;
  size_t at = 0;
  while (at < text.size()) {
    size_t e = text.find('\n', at);
    if (e == std::string::npos) e = text.size();
    std::string line = text.substr(at, e - at);
    at = e + 1;
    ++line_no;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line[0] == '#' || line.rfind("idx\t", 0) == 0) continue;
    PlanRow r;
    std::string why;
    if (ParsePlanLine(line, &r, &why)) {
      bool dup = false;
      for (const PlanRow& o : plan.rows) dup = dup || o.idx == r.idx;
      if (!dup) {
        plan.rows.push_back(r);
        continue;
      }
      why = "duplicate idx";
    }
    if (!plan.bad++) {
      plan.first_bad_line = line_no;
      plan.first_bad_why = why;
    }
  }
  return plan;
}
inline const PlanRow* FindIdx(const Plan& p, int idx) {
  for (const PlanRow& r : p.rows)
    if (r.idx == idx) return &r;
  return nullptr;
}
// The first row of that kind and name (case-insensitive name).
inline const PlanRow* FindByName(const Plan& p, Kind k, const std::string& name) {
  const std::string want = Lower(name);
  for (const PlanRow& r : p.rows)
    if (r.kind == k && Lower(r.name) == want) return &r;
  return nullptr;
}
// FNV-1a 32 of the plan text (the "plan_id" in the lines: proves which plan ran).
inline uint32_t Fnv1a(const std::string& s) {
  uint32_t h = 2166136261u;
  for (unsigned char c : s) {
    h ^= c;
    h *= 16777619u;
  }
  return h;
}

// ---- scenes --------------------------------------------------------------------------------------------------------------
// Roman's depot street (rom2_a origin), the default EXPL spot.
constexpr double kExplSpot[4] = {810.72, -272.60, 14.10, 0.0};
struct Scene {
  int idx = -1;  // plan row (-1: a direct trigger)
  Kind kind = Kind::kNone;
  std::string name;
  int place = -1;
  bool has_row = false;
  PlanRow row;  // the setup (has_row)
  double cap_s = 0, timeout_s = 0;
  bool assist = false, playcut = false;  // LIVE
  bool brain = false;  // LIVE: the engine's brain starts the script (wait for its instance, adopt the thread)
  bool hold = false;   // LIVE (tut2-1220): control off at the setup (PlanRow::hold)
  std::string end_help;  // LIVE (tut2-1220): end when this help of the LIVE thread is gone (PlanRow::end_help)
  int64_t settle_ms = 0;  // LIVE: the setup's wait after a teleport (PlanRow::settle_ms)
};
inline Scene SceneFromRow(const PlanRow& r, int place) {
  Scene s;
  s.idx = r.idx;
  s.kind = r.kind;
  s.name = r.name;
  s.place = place;
  s.has_row = true;
  s.row = r;
  s.cap_s = r.cap_s;
  s.timeout_s = r.timeout_s > 0 ? r.timeout_s : r.kind == Kind::kLive ? kDefaultLiveTimeoutS : kDefaultCutTimeoutS;
  s.assist = r.assist;
  s.playcut = r.playcut;
  s.brain = r.brain;
  s.hold = r.hold;
  s.end_help = r.end_help;
  s.settle_ms = r.settle_ms;
  return s;
}
// The scenes a trigger plays. A direct CUT / EXPL / LIVE takes the setup of the plan row of the same name (when the plan
// has one). PLAN rows of kinds the driver cannot play (SCAM) and PLACE rows with a bad name are listed in `skipped`.
struct Batch {
  std::vector<Scene> scenes;
  std::vector<std::string> skipped;  // "idx:why"
};
inline Batch BuildBatch(const Trigger& t, const Plan& plan, int place_count) {
  Batch b;
  auto place_of = [&](const std::string& n) {
    int i = -1;
    return ParseUint(n, &i) && i < place_count ? i : -1;
  };
  if (!t.ok) return b;
  if (t.kind == Kind::kPlan) {
    for (int i = t.from; i <= t.to; ++i) {
      const PlanRow* r = FindIdx(plan, i);
      if (!r) continue;  // gaps in the idx space are allowed
      if (r->kind == Kind::kScam) {
        b.skipped.push_back(std::to_string(i) + ":" + KindName(r->kind) + "-not-built");
        continue;
      }
      // a PLACE row stands at its own position (sweep_plan.py copies gta4_vr_places.h); a bare row names an index
      const int pl = r->kind == Kind::kPlace && !r->has_pos ? place_of(r->name) : -1;
      if (r->kind == Kind::kPlace && !r->has_pos && pl < 0) {
        b.skipped.push_back(std::to_string(i) + ":bad-place");
        continue;
      }
      b.scenes.push_back(SceneFromRow(*r, pl));
    }
    return b;
  }
  const PlanRow* r = t.kind == Kind::kPlace ? nullptr : FindByName(plan, t.kind, t.name);
  Scene s;
  if (r) {
    s = SceneFromRow(*r, -1);
    s.name = t.name;
  } else {
    s.kind = t.kind;
    s.name = t.name;
    s.place = t.place;
    s.timeout_s = t.kind == Kind::kLive ? kDefaultLiveTimeoutS : kDefaultCutTimeoutS;
    s.brain = t.kind == Kind::kLive && IsBrainScript(t.name);  // (a plan row's own token wins)
  }
  if (t.kind == Kind::kPlace) s.place = t.place;
  if (t.kind == Kind::kLive && t.assist) s.assist = true;  // LIVE:<s>+ (a plan row's own assist is kept)
  b.scenes.push_back(s);
  return b;
}

// ---- LIVE assist (S4): pass the gates a script started out of flow waits on ------------------------------
// The tutorial cameras of the story scripts come after the player did something (quest/tools/cutscene/live_scan.py on
// the disc: roman2 CREATE_CAM after IS_CHAR_IN_CAR + LOCATE_CHAR_IN_CAR_3D, ambtv after LOCATE_CHAR_ANY_MEANS_3D +
// a control press, ...). The .cpp wraps those natives; a call made by the LIVE row's own thread about the player is
// one Poll here (the wrap passes it through unchanged and reports the result). A gate = the same native kind with the
// same arguments; it WAITS while every poll of it returns false. Decide picks, among the gates that waited
// kAssistWaitMs and are still polled, car gates first (the drive needs the car), then a locate near a blip the script
// placed (ADD_BLIP_FOR_COORD = the objective marker), then any locate, then a control; the newest wait first within a
// rank (the current objective):
//   kInCar (IS_CHAR_IN_CAR / IS_CHAR_SITTING_IN_CAR(player, car))   -> WARP_CHAR_INTO_CAR(player, car)
//   kLocate (LOCATE_CHAR_* 2D / 3D about the player, LOCATE_CAR_* about a car) -> teleport there (the car with its
//                                                                     occupants when the player sits in one)
//   kControl (IS_CONTROL_PRESSED / _JUST_PRESSED (pad, control))      -> that poll answers true once
// A gate passed kAssistMaxPerGate times and still waiting is given up (no loops). Pure; host-tested.
enum class GateKind { kNone = 0, kInCar, kLocate, kControl };
inline const char* GateKindName(GateKind k) {
  return k == GateKind::kInCar ? "incar" : k == GateKind::kLocate ? "locate" : k == GateKind::kControl ? "control" : "-";
}
enum class EntityTarget : uint8_t { kCoords, kChar, kCar };
struct Poll {
  GateKind kind = GateKind::kNone;
  const char* native = "-";  // the native's name (static string, for the log)
  double x = 0, y = 0, z = 0;
  bool has_z = false;        // 3D locate (2D: no z; the .cpp probes the ground)
  uint32_t handle = 0;       // kInCar / LOCATE_CAR: the car; kControl: pad << 16 | control
  bool car_subject = false;  // LOCATE_CAR_*: the car moves (else the player)
  // LOCATE_CHAR_*_CHAR_2D / _CAR_2D: the target is an entity (handle), its position read at the assist (x y unused)
  EntityTarget target = EntityTarget::kCoords;
  bool result = false;
  int64_t now_ms = 0;
};
struct AssistAction {
  GateKind kind = GateKind::kNone;
  const char* native = "-";
  double x = 0, y = 0, z = 0;
  bool has_z = false, car_subject = false, near_blip = false;
  EntityTarget target = EntityTarget::kCoords;  // kChar / kCar: go to that entity (handle)
  uint32_t handle = 0;
  int64_t waited_ms = 0;
  int gate_tries = 0;
};
constexpr int64_t kAssistWaitMs = 5000;      // a gate false that long ...
constexpr int64_t kAssistFreshMs = 1500;     // ... and polled within this (the script still waits on it)
constexpr int64_t kAssistCooldownMs = 4000;  // between two assists
constexpr int kAssistMax = 16, kAssistMaxPerGate = 3, kAssistGates = 48, kAssistBlips = 16;
constexpr double kAssistBlipM = 30.0;        // a locate within this of a script blip (2D) = the objective
class LiveAssist {
 public:
  void Reset() {
    gates_.clear();
    blips_.clear();
  }
  void OnPoll(const Poll& p) {
    if (p.kind == GateKind::kNone) return;
    Gate* g = Find(p);
    if (!g) {
      if (gates_.size() >= size_t(kAssistGates)) {  // evict the stalest
        size_t old = 0;
        for (size_t i = 1; i < gates_.size(); ++i)
          if (gates_[i].last_ms < gates_[old].last_ms) old = i;
        gates_.erase(gates_.begin() + long(old));
      }
      gates_.push_back(Gate{});
      g = &gates_.back();
      g->p = p;
    }
    g->p.result = p.result;
    g->last_ms = p.now_ms;
    ++g->polls;
    if (p.result) {
      g->waiting = false;  // passed (by the player, by the assist or by itself): waits no more
      g->tries = 0;
    } else if (!g->waiting) {
      g->waiting = true;
      g->first_false_ms = p.now_ms;
    }
  }
  void OnBlip(double x, double y, double z, int64_t now_ms) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
    if (blips_.size() >= size_t(kAssistBlips)) blips_.erase(blips_.begin());
    blips_.push_back({x, y, z, now_ms});
  }
  // The gate to pass now (kind kNone = none). Marks the chosen gate tried.
  AssistAction Decide(int64_t now_ms) {
    AssistAction a;
    Gate* best = nullptr;
    int best_rank = -1;
    for (Gate& g : gates_) {
      if (!g.waiting || now_ms - g.last_ms > kAssistFreshMs || now_ms - g.first_false_ms < kAssistWaitMs) continue;
      if (g.tries >= kAssistMaxPerGate) continue;
      const bool blip = g.p.kind == GateKind::kLocate && NearBlip(g.p);
      // car gates first, then an objective locate, then any locate, then a control
      const int rank = g.p.kind == GateKind::kInCar ? 3 : g.p.kind == GateKind::kLocate ? (blip ? 2 : 1) : 0;
      if (rank > best_rank || (rank == best_rank && g.first_false_ms > best->first_false_ms)) {
        best = &g;
        best_rank = rank;
      }
    }
    if (!best) return a;
    ++best->tries;
    a.kind = best->p.kind;
    a.native = best->p.native;
    a.x = best->p.x;
    a.y = best->p.y;
    a.z = best->p.z;
    a.has_z = best->p.has_z;
    a.car_subject = best->p.car_subject;
    a.target = best->p.target;
    a.handle = best->p.handle;
    a.near_blip = best_rank == 2;
    a.waited_ms = now_ms - best->first_false_ms;
    a.gate_tries = best->tries;
    if (!a.has_z && a.kind == GateKind::kLocate && a.target == EntityTarget::kCoords) {  // 2D: the z of a blip by it
      for (const Blip& b : blips_)
        if (Dist2d(b.x, b.y, a.x, a.y) <= kAssistBlipM) {
          a.z = b.z;
          a.has_z = true;
        }
    }
    best->first_false_ms = now_ms;  // the next try only after another full wait
    return a;
  }
  size_t Gates() const { return gates_.size(); }
  size_t Blips() const { return blips_.size(); }

 private:
  struct Gate {
    Poll p;
    bool waiting = false;  // every poll since first_false_ms returned false
    int64_t first_false_ms = 0, last_ms = 0;
    int polls = 0, tries = 0;
  };
  struct Blip {
    double x, y, z;
    int64_t now_ms;
  };
  static double Dist2d(double ax, double ay, double bx, double by) { return std::hypot(ax - bx, ay - by); }
  bool NearBlip(const Poll& p) const {
    if (p.target != EntityTarget::kCoords) return false;  // (an entity's position is not known here)
    for (const Blip& b : blips_)
      if (Dist2d(b.x, b.y, p.x, p.y) <= kAssistBlipM) return true;
    return false;
  }
  static bool Same(const Poll& a, const Poll& b) {
    auto q = [](double v) { return std::llround(v * 2.0); };  // 0.5 m
    return a.kind == b.kind && std::string(a.native) == b.native && a.handle == b.handle && a.has_z == b.has_z &&
           a.target == b.target &&
           q(a.x) == q(b.x) && q(a.y) == q(b.y) && (!a.has_z || q(a.z) == q(b.z));
  }
  Gate* Find(const Poll& p) {
    for (Gate& g : gates_)
      if (Same(g.p, p)) return &g;
    return nullptr;
  }
  std::vector<Gate> gates_;
  std::vector<Blip> blips_;
};

// ---- the per-pass state machine ------------------------------------------------------------------------------------------
enum class St { kIdle = 0, kGate, kSetup, kLoad, kPlay, kSettle, kStuck };
inline const char* StName(St s) {
  switch (s) {
    case St::kGate: return "gate";
    case St::kSetup: return "setup";
    case St::kLoad: return "load";
    case St::kPlay: return "play";
    case St::kSettle: return "settle";
    case St::kStuck: return "stuck";
    default: return "idle";
  }
}
// xr_hitch_logic.h ScenePhase values (the tag): kept equal by a static check in the .cpp.
inline uint32_t PhaseOf(St s) {
  switch (s) {
    case St::kGate: return 1;
    case St::kSetup: return 2;
    case St::kLoad: return 3;
    case St::kPlay: return 4;
    case St::kSettle: return 5;
    default: return 0;
  }
}

// The hitch tag's sec field (findings 0): a cutscene's section, an EXPL row's explosions done so far.
inline int32_t TagSec(Kind kind, int32_t cut_section, int explosions_done) {
  return kind == Kind::kExpl ? int32_t(explosions_done) : cut_section;
}

// Timings (ms).
constexpr int64_t kGateTimeoutMs = 30000;
constexpr int64_t kSetupSettleMs = 2000;     // after a teleport (streaming round the new spot)
constexpr int64_t kNoStartMs = 8000;         // START_CUTSCENE_NOW and the state word never left 0
constexpr int64_t kLoadTimeoutMs = 60000;
constexpr int64_t kPulseEveryMs = 3000;      // the skip pulse repeats while the cutscene still plays
constexpr int kPulseMax = 5;
constexpr int64_t kPulseMs = 300;
constexpr int64_t kStuckAfterMs = 10000;     // after the timeout pulse
constexpr int64_t kSettleMs = 3000;
constexpr int64_t kModelTimeoutMs = 15000;
constexpr int kExplCount = 3;
constexpr int64_t kExplArmMs = 3000, kExplWatchMs = 10000;
constexpr int64_t kPlaceStillMs = 5000, kPlacePanMs = 10000;
constexpr float kPlacePanDegPerS = 72.0f;
// LIVE (S4): REQUEST_SCRIPT -> loaded, START_NEW_SCRIPT on a 'main' tick, the script's life, its end.
constexpr int64_t kLiveLoadTimeoutMs = 15000;   // HAS_SCRIPT_LOADED never true
constexpr int64_t kLiveStartTimeoutMs = 10000;  // no hook call by the thread 'main' to start it on
constexpr int64_t kLiveMinAliveMs = 10000;      // the design's fidelity rule: alive after 10 s
constexpr int64_t kLiveAfterCamMs = 40000;      // the last camera segment closed this long ago: the scene is over
                                                // (40 s: a drive between two tutorial camera scenes fits)
constexpr int64_t kLiveCutSkipMs = 1500;        // the script's own cutscene (a CUT row of its own) is skipped after this
constexpr int kLiveGoneTicks = 3;               // GET_NUMBER_OF_INSTANCES_OF_STREAMED_SCRIPT == 0 that many ticks
constexpr int64_t kLiveBrainWaitMs = 30000;     // brain: no instance of the script this long at the row's position
constexpr int64_t kLiveAdoptTimeoutMs = 10000;  // brain: no hook call by a thread of that name to adopt
// The tag's ph=cam (the script's own camera segment, xr_hitch_logic.h kPhCam) waits this long after an assist that
// moved the player (teleport / warp): the first streaming burst of our own move stays in ph=play.
constexpr int64_t kLiveCamMoveGuardMs = 3000;
constexpr uint32_t kPhaseCam = 6;  // xr_hitch_logic.h kPhCam (the .cpp checks it statically)
// START_NEW_SCRIPT's stack (words): main.sco starts its missions with a stack of 1828 (the PushS 0x0724 before the
// call at code 0x168ee, quest/tools/cutscene/live_scan.py), the ambient launchers (initial.sco) use 512 / 1024.
constexpr uint32_t kLiveMissionStack = 1828, kLiveAmbientStack = 1024;
// (tut2-1220) the two help scripts get main.sco's own sizes: its launcher gives a help / standalone script 1024 and the
// strand-1 standalone carfoodrunjack 128 (f_2b95d's list; the script restarts itself with 128 too); romanblips is a
// help script of strand 0 in none of those lists: 1024.
constexpr uint32_t kLiveHelpStack = 1024, kLiveMicroStack = 128;
inline uint32_t LiveStackSize(const std::string& script) {
  const std::string n = Lower(script);
  if (n == "carfoodrunjack") return kLiveMicroStack;
  if (n == "romanblips") return kLiveHelpStack;
  return n.rfind("amb", 0) == 0 || n == "carwash" ? kLiveAmbientStack : kLiveMissionStack;
}
// (tut2-1220) After START_NEW_SCRIPT refused (no free thread of that stack size): one more try with the next larger
// pool (128 / 512 -> 1024 -> 1828); 0 = none (a mission's 1828 has no fallback).
inline uint32_t LiveStackFallback(uint32_t stack) {
  return stack < kLiveHelpStack ? kLiveHelpStack : stack < kLiveMissionStack ? kLiveMissionStack : 0;
}
// (tut2-1220) the LIVE proof lines: SET_CAM_POS of the LIVE thread logged when it moved this far from the last logged
// one (at most kLiveCamPosLogMax per pass), PRINT_HELP / _FOREVER of the LIVE thread at most kLiveHelpLogMax per pass;
// the endhelp hold starts when that help is gone (it was seen displayed, or kLiveHelpHoldMinMs after its print: the
// scripts' own wait, TIMERA() > 500 before !IS_THIS_HELP_MESSAGE_BEING_DISPLAYED counts).
constexpr double kLiveCamPosLogM = 0.5;
constexpr int kLiveCamPosLogMax = 24, kLiveHelpLogMax = 32;
constexpr int64_t kLiveHelpHoldMinMs = 500;
// the held pass ends this long after the hold starts: the script itself moves on only when its blip blink phase also
// says so (romanblips S487, up to ~300 ms later); it stays held meanwhile.
constexpr int64_t kLiveHoldTailMs = 300;
// the setup's wait after a teleport: the row's settle= when longer than kSetupSettleMs
inline int64_t SetupSettleMs(const Scene& s) { return s.settle_ms > kSetupSettleMs ? s.settle_ms : kSetupSettleMs; }

// What the game shows (one sample; the .cpp reads it from guest memory / natives).
struct Obs {
  int64_t now_ms = 0;
  bool player_valid = false, player_dead = false;
  uint32_t state = 0, prep = 0;  // the cutscene manager's state / preparation words
  bool init = false;             // INIT_CUTSCENE flag u8 0x82B95EE7
  bool mission = false;          // GET_MISSION_FLAG (script tick only; the camera passes false)
  bool loading = false, paused = false;
  bool skipped = false;          // WAS_CUTSCENE_SKIPPED u8 0x82B95EE6
  int32_t ct_ms = -1, sec = -1;
  bool model_loaded = false;     // EXPL: HAS_MODEL_LOADED (script tick)
  // LIVE (script tick; the camera passes the defaults)
  bool script_loaded = false;    // HAS_SCRIPT_LOADED(name)
  int live_instances = -1;       // GET_NUMBER_OF_INSTANCES_OF_STREAMED_SCRIPT(name), -1 = not read
  bool scripted_cams = false;    // ACTIVATE_SCRIPTED_CAMS(1, ..) in force (the wrap's flag; both ticks)
  bool cams_by_live = false;     // ... and its last (1) came from the LIVE thread (no ambient camera counts)
  bool faded = false;            // IS_SCREEN_FADED_OUT (the assist waits)
};

// Commands for the game thread (bit set). Native ones are only returned to a script tick (Tick(..., true)); the
// camera tick gets kCmdPulse only (no native call).
enum Cmd : uint32_t {
  kCmdNone = 0,
  kCmdSetup = 1u << 0,        // control off, teleport (+ LOAD_SCENE when row.ls), room, IPL, extra room, text, hour
  kCmdStartCut = 1u << 1,     // START_CUTSCENE_NOW(name)
  kCmdPulse = 1u << 2,        // SweepPadPulse(A, kPulseMs)
  kCmdClearCut = 1u << 3,     // CLEAR_NAMED_CUTSCENE(name)
  kCmdRestore = 1u << 4,      // fade in if faded, back to the start spot, control as it was, camera behind
  kCmdModelReq = 1u << 5,     // REQUEST_MODEL
  kCmdExplCreate = 1u << 6,   // CREATE_CAR 8 m ahead
  kCmdExplBoom = 1u << 7,     // EXPLODE_CAR
  kCmdExplDelete = 1u << 8,   // DELETE_CAR
  kCmdModelFree = 1u << 9,    // MARK_MODEL_AS_NO_LONGER_NEEDED
  kCmdPlaceGo = 1u << 10,     // teleport to the place (no LOAD_SCENE), freeze
  kCmdPanOn = 1u << 11,       // the head-yaw pan (camera)
  kCmdPanOff = 1u << 12,
  kCmdUnfreeze = 1u << 13,
  kCmdLiveRequest = 1u << 14,  // REQUEST_SCRIPT(name)
  kCmdLiveStart = 1u << 15,    // START_NEW_SCRIPT(name) on the next hook call by 'main' (the .cpp reports LiveStarted)
  kCmdLiveStop = 1u << 16,     // cancel a pending start, TERMINATE_ALL_SCRIPTS_WITH_THIS_NAME, MARK_SCRIPT_..., the
                               // leftovers (scripted cams off, HUD / radar on, borders off, help / prints cleared,
                               // mission flag back to 0)
  kCmdAssist = 1u << 17,       // run Driver::Assist() (LiveAssist::Decide's action)
  kCmdLiveAdopt = 1u << 18,    // brain: adopt the engine's thread of the script on the next hook call by a thread of
                               // that name (the .cpp reports LiveAdopted)
};

// One pass of one scene; the batch (scenes x passes) is driven by Driver below.
struct PassTimes {
  int64_t begin = 0, gate = 0, setup = 0, load = 0, play = 0, settle = 0;  // state entry times
};

enum class EvType { kNone = 0, kBegin, kState, kEnd, kPulse, kExpl, kBatchDone, kLiveCam, kAssist };
// A snapshot of the pass at the event (the driver may already be in the next pass when the caller prints it).
struct Event {
  EvType type = EvType::kNone;
  St state = St::kIdle;        // kState: the new state; kEnd: the state the pass ended in
  std::string reason, detail;  // kEnd; kPulse: detail = why; kBatchDone: reason = done / abort / empty
  int n = 0;                   // kPulse / kExpl: the number; kBatchDone: passes run
  size_t scene = 0;            // index into the batch
  int pass = 0;
  uint32_t seq = 0;
  PassTimes times;
  int64_t now_ms = 0;
  int32_t ct = -1, sec_max = -1;
  bool skipped = false;
  int pulses = 0, expl = 0;
  // kLiveCam: n = segment number, reason "on" / "off", detail "ms=<segment ms>"; kAssist: the action (n = assist number)
  AssistAction assist;
};

class Driver {
 public:
  bool Active() const { return st_ != St::kIdle; }
  bool Stuck() const { return st_ == St::kStuck; }
  St State() const { return st_; }
  const Scene* Current() const { return cur_ < batch_.scenes.size() ? &batch_.scenes[cur_] : nullptr; }
  int Pass() const { return pass_; }
  int Passes() const { return passes_; }
  uint32_t Seq() const { return seq_; }
  int Pulses() const { return pulses_; }
  int ExplDone() const { return expl_n_; }
  int64_t PassBegin() const { return times_.begin; }
  const PassTimes& Times() const { return times_; }
  const Batch& CurrentBatch() const { return batch_; }
  bool Teleported() const { return teleported_; }
  const std::string& EndReason() const { return end_reason_; }

  // A new batch (from IDLE or STUCK: a stuck pass is given up, the runner relaunches).
  void Start(const Batch& b, int passes, int64_t now_ms, std::vector<Event>* ev) {
    batch_ = b;
    passes_ = passes < 1 ? 1 : passes > kMaxPasses ? kMaxPasses : passes;
    cur_ = 0;
    pass_ = 0;
    batch_t0_ = now_ms;
    passes_run_ = 0;
    if (batch_.scenes.empty()) {
      st_ = St::kIdle;
      ev->push_back(Snap(EvType::kBatchDone, St::kIdle, "empty", "", 0, now_ms));
      return;
    }
    BeginPass(now_ms, ev);
  }

  // Abort what runs: the open pass ends (reason abort) and the batch is dropped. Returns the commands that undo the
  // pass (script tick only: the caller runs them when it can). A cutscene that loads or plays is only skipped (the
  // game's own skip pulse; never STOP / CLEAR_CUTSCENE, and no CLEAR_NAMED_CUTSCENE or teleport under a running one):
  // the runner force-stops the game after an abort anyway.
  uint32_t Abort(int64_t now_ms, std::vector<Event>* ev) {
    if (st_ == St::kIdle) return kCmdNone;
    uint32_t cmds = kCmdNone;
    if (st_ != St::kStuck) {
      const bool cut_running = batch_.scenes[cur_].kind == Kind::kCut && (st_ == St::kLoad || st_ == St::kPlay);
      cmds = cut_running ? kCmdPulse : UndoCmds();
      End("abort", cut_running ? "why=prop undo=skip-pulse" : "why=prop", now_ms, ev);
    }
    st_ = St::kIdle;  // (the batch stays readable for the caller's lines; Start replaces it)
    ev->push_back(Snap(EvType::kBatchDone, St::kIdle, "abort", "", passes_run_, now_ms));
    return cmds;
  }

  // One step. script: called from the script tick (natives allowed); false = the camera hook (only observation, the
  // PLAY monitor and the skip pulse). Returns the commands to run now.
  uint32_t Tick(const Obs& o, bool script, std::vector<Event>* ev) {
    if (st_ == St::kIdle || st_ == St::kStuck) return kCmdNone;
    const Scene& s = batch_.scenes[cur_];
    const int64_t now = o.now_ms;
    last_ct_ = o.ct_ms >= 0 ? o.ct_ms : last_ct_;
    if (o.sec > sec_max_) sec_max_ = o.sec;
    // WAS_CUTSCENE_SKIPPED stays set until the next START_CUTSCENE_NOW: latched only while this pass's own cutscene
    // loads / plays, never from the previous pass's byte in GATE / SETUP / SETTLE.
    if (o.skipped && (st_ == St::kLoad || st_ == St::kPlay)) skipped_ = true;
    switch (st_) {
      case St::kGate: {
        if (!script) return kCmdNone;  // the mission flag is a native
        const bool clear = o.player_valid && !o.player_dead && o.state == 0 && o.prep == 0 && !o.init && !o.mission &&
                           !o.loading && !o.paused;
        if (clear) {
          Enter(St::kSetup, now, ev);
          setup_done_ = false;
          return s.kind == Kind::kExpl ? (kCmdSetup | kCmdModelReq) : kCmdSetup;
        }
        if (now - times_.gate >= kGateTimeoutMs) {
          End("gate", GateWhy(o), now, ev);
          return Next(now, ev);
        }
        return kCmdNone;
      }
      case St::kSetup: {
        if (!script) return kCmdNone;
        // the caller reported the setup done (SetupDone) in the tick that returned kCmdSetup
        const int64_t wait = teleported_ ? SetupSettleMs(s) : 0;
        if (now - times_.setup < wait) return kCmdNone;
        if (s.kind == Kind::kCut) {
          Enter(St::kLoad, now, ev);
          seen_state_ = false;
          return kCmdStartCut;
        }
        if (s.kind == Kind::kLive) {
          Enter(St::kLoad, now, ev);
          if (s.brain) {  // never requested / started: the engine's own instance (IsBrainScript)
            live_step_ = LiveStep::kBrainWait;
            return kCmdNone;
          }
          live_step_ = LiveStep::kRequest;
          return kCmdLiveRequest;
        }
        if (s.kind == Kind::kExpl) {
          if (!o.model_loaded) {
            if (now - times_.setup >= kModelTimeoutMs) {
              End("refused", "why=model", now, ev);
              const uint32_t undo = UndoCmds();
              return undo | Next(now, ev);
            }
            return kCmdNone;
          }
          Enter(St::kPlay, now, ev);
          expl_n_ = 0;
          expl_step_ = 0;
          expl_t_ = now;
          return kCmdExplCreate;
        }
        // PLACE
        Enter(St::kPlay, now, ev);
        place_pan_ = false;
        return kCmdPlaceGo;
      }
      case St::kLoad: {
        if (s.kind == Kind::kLive) return LoadLive(o, script, ev);
        if (o.state != 0) seen_state_ = true;
        if (o.state != 0 && o.prep == 0) {
          Enter(St::kPlay, now, ev);
          return kCmdNone;
        }
        if (!script) return kCmdNone;
        if (!seen_state_ && o.prep == 0 && now - times_.load >= kNoStartMs) {
          End("refused", "why=no-start", now, ev);
          const uint32_t undo = kCmdClearCut | UndoCmds();
          return undo | Next(now, ev);
        }
        if (now - times_.load >= kLoadTimeoutMs) {
          End("load-timeout", "", now, ev);
          const uint32_t undo = kCmdClearCut | UndoCmds();
          return undo | Next(now, ev);
        }
        return kCmdNone;
      }
      case St::kPlay:
        return s.kind == Kind::kCut    ? PlayCut(s, o, script, ev)
               : s.kind == Kind::kExpl ? PlayExpl(o, script, ev)
               : s.kind == Kind::kLive ? PlayLive(s, o, script, ev)
                                       : PlayPlace(o, script, ev);
      case St::kSettle: {
        if (!script) return kCmdNone;
        // a held pass: its script must be gone (the stop's TERMINATE took effect) within the settle
        if (help_hold_ && o.live_instances == 0) kill_seen_ = true;
        if (now - times_.settle < kSettleMs) return kCmdNone;
        if (help_hold_ && !kill_seen_) {
          // why=<the end's own why> -> why=kill-failed held_why=<it> (the rest of the detail kept)
          end_reason_ = "refused";
          std::string was = "-", rest = end_detail_;
          if (rest.compare(0, 4, "why=") == 0) {
            const size_t sp = rest.find(' ');
            was = rest.substr(4, sp == std::string::npos ? std::string::npos : sp - 4);
            rest = sp == std::string::npos ? std::string() : rest.substr(sp);
          } else if (!rest.empty()) {
            rest = " " + rest;
          }
          end_detail_ = "why=kill-failed held_why=" + was + rest;
        }
        End(end_reason_.c_str(), end_detail_, now, ev);
        return Next(now, ev);
      }
      default:
        return kCmdNone;
    }
  }

  // The .cpp tells whether the setup moved the player (the settle wait after a teleport).
  void SetupDone(bool teleported) {
    teleported_ = teleported;
    setup_done_ = true;
  }

  // LIVE: the .cpp ran the start (kCmdLiveStart) on a 'main' hook call: thread id != 0 = started, 0 = refused by the
  // game (START_NEW_SCRIPT returned no thread). Ignored outside the start wait.
  void LiveStarted(uint32_t thread_id, int64_t now_ms) {
    if (st_ != St::kLoad || live_step_ != LiveStep::kStartPending) return;
    live_tid_ = thread_id;
    live_step_ = thread_id ? LiveStep::kStarted : LiveStep::kStartFailed;
    live_start_ms_ = now_ms;
  }
  // LIVE brain: the .cpp adopted the engine's thread of the script (kCmdLiveAdopt; thread id != 0). Ignored outside
  // the adopt wait.
  void LiveAdopted(uint32_t thread_id, int64_t now_ms) {
    if (st_ != St::kLoad || live_step_ != LiveStep::kAdoptPending || !thread_id) return;
    live_tid_ = thread_id;
    live_step_ = LiveStep::kStarted;
    live_start_ms_ = now_ms;
  }
  bool LiveAdoptDue() const { return st_ == St::kLoad && live_step_ == LiveStep::kAdoptPending; }
  // The hitch tag's phase: PhaseOf(state), and kPhaseCam while a LIVE pass shows its own scripted camera segment (no
  // cutscene of its own on screen, kLiveCamMoveGuardMs after the last assist move). The LIVE numbers are the camera
  // segments, not the assist's teleports.
  uint32_t TagPhase(int64_t now_ms) const {
    if (st_ == St::kPlay && cur_ < batch_.scenes.size() && batch_.scenes[cur_].kind == Kind::kLive && cam_on_ &&
        !cut_t0_ && (!last_move_ms_ || now_ms - last_move_ms_ >= kLiveCamMoveGuardMs))
      return kPhaseCam;
    return PhaseOf(st_);
  }
  uint32_t LiveThread() const { return st_ == St::kPlay || st_ == St::kLoad ? live_tid_ : 0; }
  // The start is due (kCmdLiveStart returned, no LiveStarted yet): the .cpp's 'main' hook path runs it.
  bool LiveStartDue() const { return st_ == St::kLoad && live_step_ == LiveStep::kStartPending; }
  // A gate poll / blip of the LIVE thread (the .cpp's wraps): fed to the assist while the pass plays with it on.
  void OnPoll(const Poll& p) {
    if (st_ == St::kPlay && cur_ < batch_.scenes.size() && batch_.scenes[cur_].kind == Kind::kLive &&
        batch_.scenes[cur_].assist)
      assist_.OnPoll(p);
  }
  void OnBlip(double x, double y, double z, int64_t now_ms) {
    if (st_ == St::kPlay && cur_ < batch_.scenes.size() && batch_.scenes[cur_].kind == Kind::kLive)
      assist_.OnBlip(x, y, z, now_ms);
  }
  // kCmdAssist: the action to run (valid until the next Tick).
  const AssistAction& Assist() const { return assist_action_; }
  int LiveCams() const { return cam_segments_; }
  int LiveAssists() const { return assists_; }
  // (tut2-1220) START_NEW_SCRIPT's stack for the start due (LiveStackSize, then LiveStackFallback after a refusal)
  uint32_t LiveStack() const { return live_stack_; }
  int LiveStartTries() const { return live_start_tries_; }
  // (tut2-1220) the LIVE proof (the judge: the row's own camera at its expected position, its help keys in order).
  // SET_CAM_POS by the LIVE thread: kept for the next camera-on line (pos=); > 0 = log it as campos n.
  int OnCamPos(double x, double y, double z, int64_t now_ms) {
    if (!LivePlaying() || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return 0;
    (void)now_ms;
    has_campos_ = true;
    campos_[0] = x;
    campos_[1] = y;
    campos_[2] = z;
    if (campos_logged_ >= kLiveCamPosLogMax) return 0;
    if (campos_logged_ && std::hypot(std::hypot(x - campos_log_[0], y - campos_log_[1]), z - campos_log_[2]) <
                              kLiveCamPosLogM)
      return 0;
    campos_log_[0] = x;
    campos_log_[1] = y;
    campos_log_[2] = z;
    return ++campos_logged_;
  }
  // PRINT_HELP / PRINT_HELP_FOREVER by the LIVE thread: > 0 = log it as help n.
  int OnHelp(const std::string& key, int64_t now_ms) {
    if (!LivePlaying() || key.empty()) return 0;
    ++helps_;
    const Scene& s = batch_.scenes[cur_];
    if (!s.end_help.empty() && SameKey(key, s.end_help)) {  // (printed again: its wait starts again)
      end_help_printed_ = true;
      end_help_shown_ = false;
      end_help_ms_ = now_ms;
    }
    return helps_ <= kLiveHelpLogMax ? helps_ : 0;
  }
  // IS_THIS_HELP_MESSAGE_BEING_DISPLAYED(key) by the LIVE thread, the game's answer `displayed`: 0 = pass it through,
  // 1 = answer true (the hold: the script waits on its end help while the pass ends), 2 = the same, the hold's start.
  // The hold stays until the next pass begins, whatever the state: the pass ends at the next script tick, but its stop
  // (TERMINATE) may wait for a hook call by another thread, and the held script must not see the help gone before it
  // (its next poll can come in the same frame, right after the tick that ended the pass).
  int OnHelpPoll(const std::string& key, bool displayed, int64_t now_ms) {
    if (!hold_key_.empty()) return SameKey(key, hold_key_) ? 1 : 0;
    if (!LivePlaying()) return 0;
    const Scene& s = batch_.scenes[cur_];
    if (s.end_help.empty() || !SameKey(key, s.end_help) || !end_help_printed_) return 0;
    if (displayed) {
      end_help_shown_ = true;
      return 0;
    }
    if (!end_help_shown_ && now_ms - end_help_ms_ < kLiveHelpHoldMinMs) return 0;
    help_hold_ = true;
    hold_key_ = s.end_help;
    hold_ms_ = now_ms;
    return 2;
  }
  bool HelpHold() const { return help_hold_; }
  // a held pass saw its script's instance count 0 in its settle (the kill took effect)
  bool KillSeen() const { return kill_seen_; }
  bool LiveCamOn() const { return cam_on_; }
  int LiveHelps() const { return helps_; }

 private:
  bool LivePlaying() const {
    return st_ == St::kPlay && cur_ < batch_.scenes.size() && batch_.scenes[cur_].kind == Kind::kLive;
  }
  uint32_t UndoCmds() const {
    const Scene& s = batch_.scenes[cur_];
    uint32_t c = kCmdRestore;
    if (s.kind == Kind::kExpl) c |= kCmdExplDelete | kCmdModelFree;
    if (s.kind == Kind::kPlace) c |= kCmdPanOff | kCmdUnfreeze;
    if (s.kind == Kind::kLive && (st_ == St::kLoad || st_ == St::kPlay)) c |= kCmdLiveStop;
    return c;
  }
  static std::string GateWhy(const Obs& o) {
    std::string w = "why=";
    if (!o.player_valid) w += "noplayer,";
    if (o.player_dead) w += "dead,";
    if (o.state) w += "cutscene,";
    if (o.prep) w += "prep,";
    if (o.init) w += "init,";
    if (o.mission) w += "mission,";
    if (o.loading) w += "loading,";
    if (o.paused) w += "paused,";
    if (w.back() == ',') w.pop_back();
    return w;
  }
  void Enter(St s, int64_t now, std::vector<Event>* ev) {
    st_ = s;
    switch (s) {
      case St::kGate: times_.gate = now; break;
      case St::kSetup: times_.setup = now; break;
      case St::kLoad: times_.load = now; break;
      case St::kPlay: times_.play = now; break;
      case St::kSettle: times_.settle = now; break;
      default: break;
    }
    ev->push_back(Snap(EvType::kState, s, "", "", 0, now));
  }
  void BeginPass(int64_t now, std::vector<Event>* ev) {
    ++pass_;
    ++seq_;
    ++passes_run_;
    times_ = PassTimes{};
    times_.begin = now;
    pulses_ = 0;
    last_pulse_ = 0;
    // (PVAR branch, findings 0: a CUT pass after an EXPL pass printed that pass's stale expl= count)
    expl_n_ = 0;
    expl_step_ = 0;
    skipped_ = false;
    capped_ = timed_out_ = false;
    seen_state_ = false;
    sec_max_ = -1;
    last_ct_ = -1;
    teleported_ = false;
    end_seen_ms_ = 0;
    end_reason_.clear();
    end_detail_.clear();
    live_step_ = LiveStep::kNone;
    live_tid_ = 0;
    live_start_ms_ = live_load_ms_ = 0;
    cam_on_ = ocam_on_ = false;
    cam_segments_ = cuts_ = cut_pulses_ = assists_ = gone_ticks_ = ocams_ = 0;
    last_move_ms_ = 0;
    cam_t0_ = cam_last_ = cam_ms_ = first_cam_ms_ = cut_t0_ = assist_next_ = 0;
    live_stack_ = 0;
    live_start_tries_ = 0;
    has_campos_ = false;
    campos_logged_ = helps_ = 0;
    end_help_printed_ = end_help_shown_ = help_hold_ = kill_seen_ = false;
    end_help_ms_ = hold_ms_ = 0;
    hold_key_.clear();
    assist_.Reset();
    assist_action_ = AssistAction{};
    ev->push_back(Snap(EvType::kBegin, St::kGate, "", "", pass_, now));
    Enter(St::kGate, now, ev);
  }
  void End(const char* reason, const std::string& detail, int64_t now, std::vector<Event>* ev) {
    ev->push_back(Snap(EvType::kEnd, st_, reason, detail, pass_, now));
  }
  Event Snap(EvType type, St st, const std::string& reason, const std::string& detail, int n, int64_t now) const {
    Event e;
    e.type = type;
    e.state = st;
    e.reason = reason;
    e.detail = detail;
    e.n = n;
    e.scene = cur_;
    e.pass = pass_;
    e.seq = seq_;
    e.times = times_;
    e.now_ms = now;
    e.ct = last_ct_;
    e.sec_max = sec_max_;
    e.skipped = skipped_;
    e.pulses = pulses_;
    e.expl = expl_n_;
    return e;
  }
  // After an end: the next pass, the next scene, or the batch end.
  uint32_t Next(int64_t now, std::vector<Event>* ev) {
    if (pass_ < passes_) {
      BeginPass(now, ev);
      return kCmdNone;
    }
    ++cur_;
    pass_ = 0;
    if (cur_ < batch_.scenes.size()) {
      BeginPass(now, ev);
      return kCmdNone;
    }
    st_ = St::kIdle;
    ev->push_back(Snap(EvType::kBatchDone, St::kIdle, "done", "", passes_run_, now));
    return kCmdNone;
  }
  // The end of the play phase: the reason is kept for the end line printed after SETTLE.
  uint32_t ToSettle(const char* reason, const std::string& detail, int64_t now, std::vector<Event>* ev, uint32_t cmds) {
    end_reason_ = reason;
    end_detail_ = detail;
    Enter(St::kSettle, now, ev);
    return cmds;
  }
  uint32_t PlayCut(const Scene& s, const Obs& o, bool script, std::vector<Event>* ev) {
    const int64_t now = o.now_ms;
    if (o.state == 0) {
      // the cutscene ended (first seen here, maybe by the camera hook); the clear needs natives: a script tick
      if (!end_seen_ms_) end_seen_ms_ = now;
      if (!script) return kCmdNone;
      const char* reason = timed_out_ ? "timeout" : capped_ ? "cap" : skipped_ ? "skipped" : "finished";
      return ToSettle(reason, "end_lag_ms=" + std::to_string(now - end_seen_ms_), now, ev, kCmdClearCut | kCmdRestore);
    }
    const int64_t played = now - times_.play;
    const bool cap_due = s.cap_s > 0 && played >= int64_t(s.cap_s * 1000.0);
    const bool timeout_due = s.timeout_s > 0 && played >= int64_t(s.timeout_s * 1000.0);
    if (timeout_due && played >= int64_t(s.timeout_s * 1000.0) + kStuckAfterMs) {
      End("stuck", "why=still-playing", now, ev);
      st_ = St::kStuck;  // no clear: the runner force-stops and relaunches
      return kCmdNone;
    }
    if ((cap_due || timeout_due) && pulses_ < kPulseMax && (!pulses_ || now - last_pulse_ >= kPulseEveryMs)) {
      if (timeout_due) timed_out_ = true;
      else capped_ = true;
      ++pulses_;
      last_pulse_ = now;
      ev->push_back(Snap(EvType::kPulse, St::kPlay, "", timeout_due ? "timeout" : "cap", pulses_, now));
      return kCmdPulse;
    }
    return kCmdNone;
  }
  uint32_t PlayExpl(const Obs& o, bool script, std::vector<Event>* ev) {
    if (!script) return kCmdNone;
    const int64_t now = o.now_ms;
    if (o.player_dead || !o.player_valid) return ToSettle("death", "", now, ev, kCmdExplDelete | kCmdModelFree | kCmdRestore);
    // expl_step_: 0 created (arming), 1 exploded (watching)
    if (expl_step_ == 0 && now - expl_t_ >= kExplArmMs) {
      expl_step_ = 1;
      expl_t_ = now;
      ++expl_n_;
      ev->push_back(Snap(EvType::kExpl, St::kPlay, "", "", expl_n_, now));
      return kCmdExplBoom;
    }
    if (expl_step_ == 1 && now - expl_t_ >= kExplWatchMs) {
      if (expl_n_ >= kExplCount) return ToSettle("finished", "", now, ev, kCmdExplDelete | kCmdModelFree | kCmdRestore);
      expl_step_ = 0;
      expl_t_ = now;
      return kCmdExplDelete | kCmdExplCreate;
    }
    return kCmdNone;
  }
  uint32_t PlayPlace(const Obs& o, bool script, std::vector<Event>* ev) {
    if (!script) return kCmdNone;
    const int64_t now = o.now_ms, t = now - times_.play;
    if (!place_pan_ && t >= kPlaceStillMs) {
      place_pan_ = true;
      return kCmdPanOn;
    }
    if (t >= kPlaceStillMs + kPlacePanMs) return ToSettle("finished", "", now, ev, kCmdPanOff | kCmdUnfreeze | kCmdRestore);
    return kCmdNone;
  }

  // ---- LIVE ----
  uint32_t LoadLive(const Obs& o, bool script, std::vector<Event>* ev) {
    if (!script) return kCmdNone;
    const int64_t now = o.now_ms;
    switch (live_step_) {
      case LiveStep::kRequest:
        if (o.script_loaded) {
          live_step_ = LiveStep::kStartPending;
          live_load_ms_ = now;
          live_stack_ = LiveStackSize(batch_.scenes[cur_].name);
          live_start_tries_ = 1;
          return kCmdLiveStart;
        }
        if (now - times_.load >= kLiveLoadTimeoutMs) {
          End("refused", "why=script-load", now, ev);
          const uint32_t undo = UndoCmds();
          return undo | Next(now, ev);
        }
        return kCmdLiveRequest;  // REQUEST_SCRIPT again (as the scripts do while they wait)
      case LiveStep::kStartPending:
        if (now - live_load_ms_ >= kLiveStartTimeoutMs) {
          End("refused", "why=no-main-tick", now, ev);
          const uint32_t undo = UndoCmds();
          return undo | Next(now, ev);
        }
        return kCmdNone;
      case LiveStep::kStartFailed: {
        // (tut2-1220) no free thread of that stack size: once more with the next larger pool
        const uint32_t next = LiveStackFallback(live_stack_);
        if (next && live_start_tries_ < 2) {
          live_stack_ = next;
          ++live_start_tries_;
          live_step_ = LiveStep::kStartPending;
          live_load_ms_ = now;
          return kCmdLiveStart;
        }
        End("refused", "why=start-failed", now, ev);
        const uint32_t undo = UndoCmds();
        return undo | Next(now, ev);
      }
      case LiveStep::kBrainWait:
        if (o.live_instances > 0) {
          live_step_ = LiveStep::kAdoptPending;
          live_load_ms_ = now;
          return kCmdLiveAdopt;
        }
        if (now - times_.load >= kLiveBrainWaitMs) {
          End("refused", "why=no-brain", now, ev);
          const uint32_t undo = UndoCmds();
          return undo | Next(now, ev);
        }
        return kCmdNone;
      case LiveStep::kAdoptPending:
        if (now - live_load_ms_ >= kLiveAdoptTimeoutMs) {
          End("refused", "why=no-adopt", now, ev);
          const uint32_t undo = UndoCmds();
          return undo | Next(now, ev);
        }
        return kCmdNone;
      case LiveStep::kStarted:
        Enter(St::kPlay, now, ev);
        return kCmdNone;
      default:
        return kCmdNone;
    }
  }
  std::string LiveDetail(const char* why, int64_t now) const {
    const int64_t cam_ms = cam_ms_ + (cam_on_ ? now - cam_t0_ : 0);
    char b[256];
    std::snprintf(b, sizeof(b),
                  "why=%s cams=%d cam_ms=%lld first_cam_ms=%lld cuts=%d assists=%d alive_ms=%lld ocams=%d helps=%d "
                  "campos=%d",
                  why, cam_segments_, (long long)cam_ms, cam_segments_ ? (long long)first_cam_ms_ : -1LL, cuts_,
                  assists_, (long long)(now - times_.play), ocams_, helps_, campos_logged_);
    return b;
  }
  uint32_t EndLive(const char* reason, const char* why, int64_t now, std::vector<Event>* ev) {
    if (cam_on_) {  // the open segment closes with the pass
      cam_on_ = false;
      cam_ms_ += now - cam_t0_;
      Event e = Snap(EvType::kLiveCam, St::kPlay, "off", "ms=" + std::to_string(now - cam_t0_), cam_segments_, now);
      ev->push_back(e);
    }
    const std::string d = LiveDetail(why, now);
    return ToSettle(reason, d, now, ev, kCmdLiveStop | kCmdRestore);
  }
  uint32_t PlayLive(const Scene& s, const Obs& o, bool script, std::vector<Event>* ev) {
    const int64_t now = o.now_ms, t = now - times_.play;
    // the scripted camera segments (both ticks see the wrap's flag). A segment opens only on the LIVE thread's own
    // ACTIVATE_SCRIPTED_CAMS(1) (cams_by_live); another thread's camera is counted apart (ocams=), never a segment.
    if (o.scripted_cams && !cam_on_ && !o.cams_by_live) {
      if (!ocam_on_) ++ocams_;
      ocam_on_ = true;
    } else if (!o.scripted_cams) {
      ocam_on_ = false;
    }
    if (o.scripted_cams && !cam_on_ && o.cams_by_live) {
      cam_on_ = true;
      ocam_on_ = false;
      cam_t0_ = now;
      if (!cam_segments_++) first_cam_ms_ = t;
      // (tut2-1220) pos= the LIVE thread's last SET_CAM_POS (the judge's camera proof), '-' = none yet
      char pos[64] = "-";
      if (has_campos_) std::snprintf(pos, sizeof(pos), "%.2f,%.2f,%.2f", campos_[0], campos_[1], campos_[2]);
      ev->push_back(Snap(EvType::kLiveCam, St::kPlay, "on", "t=" + std::to_string(t) + " pos=" + pos, cam_segments_, now));
    } else if (!o.scripted_cams && cam_on_) {
      cam_on_ = false;
      cam_ms_ += now - cam_t0_;
      ev->push_back(Snap(EvType::kLiveCam, St::kPlay, "off", "ms=" + std::to_string(now - cam_t0_), cam_segments_, now));
    }
    if (cam_on_) cam_last_ = now;
    // the script's own cutscene: skipped by the game's skip pulse (it is a CUT row of its own) unless playcut
    if (o.state != 0) {
      if (!cut_t0_) {
        cut_t0_ = now;
        ++cuts_;
        cut_pulses_ = 0;
      }
      if (!s.playcut && now - cut_t0_ >= kLiveCutSkipMs && cut_pulses_ < kPulseMax &&
          (!cut_pulses_ || now - last_pulse_ >= kPulseEveryMs)) {
        ++cut_pulses_;
        ++pulses_;
        last_pulse_ = now;
        ev->push_back(Snap(EvType::kPulse, St::kPlay, "", "cut", pulses_, now));
        return kCmdPulse;
      }
    } else {
      cut_t0_ = 0;
    }
    if (!script) return kCmdNone;
    if (o.player_dead || !o.player_valid) return EndLive("death", "player", now, ev);
    // (tut2-1220) the row's end help is gone and the script is held on it (OnHelpPoll): the scene is over, before the
    // script's own end code (romanblips: the friend-mission pass) can run
    if (help_hold_ && now - hold_ms_ >= kLiveHoldTailMs) return EndLive("finished", "help-done", now, ev);
    if (o.live_instances == 0) {
      if (++gone_ticks_ >= kLiveGoneTicks) {
        if (cam_segments_) return EndLive("finished", "script-ended", now, ev);
        return EndLive("refused", t < kLiveMinAliveMs ? "script-died" : "no-cams", now, ev);
      }
    } else if (o.live_instances > 0) {
      gone_ticks_ = 0;
    }
    if (cam_segments_ && !cam_on_ && o.state == 0 && now - cam_last_ >= kLiveAfterCamMs)
      return EndLive("finished", "cams-done", now, ev);
    const double lim_s = s.cap_s > 0 && s.cap_s < s.timeout_s ? s.cap_s : s.timeout_s;
    if (lim_s > 0 && t >= int64_t(lim_s * 1000.0)) {
      if (cam_segments_) return EndLive("cap", s.cap_s > 0 && s.cap_s < s.timeout_s ? "cap" : "timeout", now, ev);
      return EndLive("refused", "no-cams", now, ev);
    }
    if (s.assist && !o.scripted_cams && o.state == 0 && !o.faded && !o.loading && !o.paused && now >= assist_next_ &&
        assists_ < kAssistMax) {
      const AssistAction a = assist_.Decide(now);
      if (a.kind != GateKind::kNone) {
        assist_action_ = a;
        ++assists_;
        assist_next_ = now + kAssistCooldownMs;
        if (a.kind != GateKind::kControl) last_move_ms_ = now;  // a teleport / warp (TagPhase's guard)
        Event e = Snap(EvType::kAssist, St::kPlay, GateKindName(a.kind), a.native, assists_, now);
        e.assist = a;
        ev->push_back(e);
        return kCmdAssist;
      }
    }
    return kCmdNone;
  }

  Batch batch_;
  size_t cur_ = 0;
  int pass_ = 0, passes_ = kDefaultPasses, passes_run_ = 0;
  uint32_t seq_ = 0;
  St st_ = St::kIdle;
  PassTimes times_;
  int64_t batch_t0_ = 0, last_pulse_ = 0, expl_t_ = 0, end_seen_ms_ = 0;
  int pulses_ = 0, expl_n_ = 0, expl_step_ = 0;
  bool skipped_ = false, capped_ = false, timed_out_ = false, seen_state_ = false, teleported_ = false,
       setup_done_ = false, place_pan_ = false;
  // LIVE
  enum class LiveStep { kNone = 0, kRequest, kStartPending, kStarted, kStartFailed, kBrainWait, kAdoptPending };
  LiveStep live_step_ = LiveStep::kNone;
  uint32_t live_tid_ = 0;
  int64_t live_start_ms_ = 0, live_load_ms_ = 0;
  bool cam_on_ = false, ocam_on_ = false;
  int cam_segments_ = 0, cuts_ = 0, cut_pulses_ = 0, assists_ = 0, gone_ticks_ = 0, ocams_ = 0;
  int64_t last_move_ms_ = 0;
  int64_t cam_t0_ = 0, cam_last_ = 0, cam_ms_ = 0, first_cam_ms_ = 0, cut_t0_ = 0, assist_next_ = 0;
  // (tut2-1220) the start's stack / tries, the proof (SET_CAM_POS, help prints) and the endhelp hold
  uint32_t live_stack_ = 0;
  int live_start_tries_ = 0;
  bool has_campos_ = false;
  double campos_[3] = {0, 0, 0}, campos_log_[3] = {0, 0, 0};
  int campos_logged_ = 0, helps_ = 0;
  bool end_help_printed_ = false, end_help_shown_ = false, help_hold_ = false, kill_seen_ = false;
  int64_t end_help_ms_ = 0, hold_ms_ = 0;
  std::string hold_key_;  // the held help key (OnHelpPoll), until the next BeginPass
  LiveAssist assist_;
  AssistAction assist_action_;
  int32_t sec_max_ = -1, last_ct_ = -1;
  std::string end_reason_, end_detail_;

 public:
  int32_t SecMax() const { return sec_max_; }
  int32_t LastCt() const { return last_ct_; }
  bool Skipped() const { return skipped_; }
  int64_t BatchT0() const { return batch_t0_; }
};

// ---- GTA4Sweep line formats ----------------------------------------------------------------------------------------------
inline char PassLetter(int pass) {
  return pass == 1 ? 'c' : pass == 2 ? 'w' : (pass >= 3 && pass <= 9) ? char('0' + pass) : '?';
}
// "sweep scene i=<idx> pass=<c|w|n> q=<seq> kind=<K> name=<n> run=<r>"
// The scene lines name the pass as the design and the runner do (cold / warm; pass 3+ = p<n>); the probe lines keep
// the letter (PassLetter, xr_hitch_logic.h PassChar).
inline std::string PassName(int pass) {
  return pass == 1 ? "cold" : pass == 2 ? "warm" : "p" + std::to_string(pass);
}
// The CUTSCENES menu row (quest_xr::menu "cutscenes": 0 SCREEN, 1 CINEMATIC, 2 FIRST PERSON).
inline const char* CutsceneModeName(int v) {
  return v == 0 ? "screen" : v == 1 ? "cinematic" : v == 2 ? "first_person" : "unknown";
}
inline std::string ScenePrefix(const Scene& s, int pass, uint32_t seq, const std::string& run) {
  char b[192];
  std::snprintf(b, sizeof(b), "sweep scene i=%d pass=%s q=%u kind=%s name=%s run=%s", s.idx, PassName(pass).c_str(),
                unsigned(seq), KindName(s.kind), s.name.c_str(), run.c_str());
  return b;
}
inline std::string BeginLine(const Scene& s, int pass, int passes, uint32_t seq, const std::string& run,
                             int cutscenes_mode, const char* setup) {
  char b[352];
  std::snprintf(b, sizeof(b), "%s begin t=0 passes=%d mode=%s cutscenes=%d setup=%s cap_s=%.0f timeout_s=%.0f",
                ScenePrefix(s, pass, seq, run).c_str(), passes, CutsceneModeName(cutscenes_mode), cutscenes_mode,
                setup, s.cap_s, s.timeout_s);
  return b;
}
// Per accepted trigger (the runner waits for it: "sweep ready ... run=<run>"); md5 of the plan file as read.
inline std::string ReadyLine(const Trigger& t, size_t scenes, size_t plan_rows, int plan_bad, const std::string& md5,
                             const std::string& skipped) {
  char b[400];
  std::snprintf(b, sizeof(b),
                "sweep ready plan=%zu plan_bad=%d md5=%s from=%d to=%d run=%s kind=%s name=%s passes=%d scenes=%zu "
                "skipped=%s",
                plan_rows, plan_bad, md5.empty() ? "-" : md5.c_str(), t.kind == Kind::kPlan ? t.from : -1,
                t.kind == Kind::kPlan ? t.to : -1, t.run.c_str(), KindName(t.kind), t.name.c_str(), t.passes, scenes,
                skipped.empty() ? "-" : skipped.c_str());
  return b;
}
inline std::string BatchDoneLine(const Trigger& t, const std::string& reason, int passes_run, int64_t t_ms) {
  char b[256];
  std::snprintf(b, sizeof(b), "sweep batch done from=%d to=%d run=%s reason=%s kind=%s name=%s passes=%d t=%lld",
                t.kind == Kind::kPlan ? t.from : -1, t.kind == Kind::kPlan ? t.to : -1, t.run.c_str(), reason.c_str(),
                KindName(t.kind), t.name.c_str(), passes_run, (long long)t_ms);
  return b;
}
inline std::string StateLine(const Scene& s, int pass, uint32_t seq, const std::string& run, St st, int64_t t_ms) {
  char b[256];
  std::snprintf(b, sizeof(b), "%s %s t=%lld", ScenePrefix(s, pass, seq, run).c_str(), StName(st), (long long)t_ms);
  return b;
}
// t = ms since begin; the phase spans from the state entry times (0 = never entered).
inline std::string EndLine(const Scene& s, int pass, uint32_t seq, const std::string& run, const std::string& reason,
                           const std::string& detail, const PassTimes& pt, int64_t now_ms, int32_t ct_end,
                           int32_t sec_max, bool skipped, int pulses, int expl) {
  // (kEnd event e: EndLine(scene, e.pass, e.seq, run, e.reason, e.detail, e.times, e.now_ms, e.ct, e.sec_max,
  // e.skipped, e.pulses, e.expl))
  auto span = [&](int64_t a, int64_t b) -> long long { return a && b >= a ? (long long)(b - a) : -1; };
  const int64_t gate_end = pt.setup ? pt.setup : now_ms;
  const int64_t setup_end = pt.load ? pt.load : pt.play ? pt.play : now_ms;
  const int64_t load_end = pt.play ? pt.play : now_ms;
  const int64_t play_end = pt.settle ? pt.settle : now_ms;
  char b[512];
  std::snprintf(b, sizeof(b),
                "%s end t=%lld reason=%s%s%s gate_ms=%lld setup_ms=%lld load_ms=%lld play_ms=%lld settle_ms=%lld "
                "ct_end=%d sec_max=%d skipped=%d pulses=%d expl=%d",
                ScenePrefix(s, pass, seq, run).c_str(), (long long)(now_ms - pt.begin), reason.c_str(),
                detail.empty() ? "" : " ", detail.c_str(), span(pt.gate, gate_end), pt.setup ? span(pt.setup, setup_end) : -1LL,
                pt.load ? span(pt.load, load_end) : -1LL, pt.play ? span(pt.play, play_end) : -1LL,
                pt.settle ? span(pt.settle, now_ms) : -1LL, int(ct_end), int(sec_max), skipped ? 1 : 0, pulses, expl);
  return b;
}

// LIVE lines (S4). "sweep live cam i=<idx> pass=<p> q=<seq> run=<r> n=<segment> on t=<ms in play>" /
// "... n=<segment> off ms=<segment ms>"; "sweep live assist i= pass= q= run= n=<k> gate=<incar|locate|control>
// native=<N> at=<x,y,z|x,y,-> handle=<h> blip=<0|1> waited_ms=<ms> tries=<n>".
inline std::string LiveCamLine(const Scene& s, int pass, uint32_t seq, const std::string& run, int n, bool on,
                               const std::string& detail) {
  char b[256];
  std::snprintf(b, sizeof(b), "sweep live cam i=%d pass=%s q=%u run=%s n=%d %s %s", s.idx, PassName(pass).c_str(),
                unsigned(seq), run.c_str(), n, on ? "on" : "off", detail.c_str());
  return b;
}
// (tut2-1220) the LIVE proof lines (the judge: cutscene_sweep_judge.py live_proof):
// "sweep live help i= pass= q= run= n=<k> key=<KEY> forever=<0|1> cam=<0|1> t=<ms in play>"  (PRINT_HELP[_FOREVER] of
//   the LIVE thread; cam = a camera segment of its own is open)
// "sweep live campos i= pass= q= run= n=<k> seg=<segments so far> on=<0|1> at=<x,y,z> t=<ms>"  (its SET_CAM_POS)
// "sweep live hold i= pass= q= run= key=<KEY> t=<ms>"  (the endhelp hold started: the pass ends at the next tick)
inline std::string LiveHelpLine(const Scene& s, int pass, uint32_t seq, const std::string& run, int n,
                                const std::string& key, bool forever, bool cam_on, int64_t t_ms) {
  char b[256];
  std::snprintf(b, sizeof(b), "sweep live help i=%d pass=%s q=%u run=%s n=%d key=%s forever=%d cam=%d t=%lld", s.idx,
                PassName(pass).c_str(), unsigned(seq), run.c_str(), n, key.c_str(), forever ? 1 : 0, cam_on ? 1 : 0,
                (long long)t_ms);
  return b;
}
inline std::string LiveCamPosLine(const Scene& s, int pass, uint32_t seq, const std::string& run, int n, int seg,
                                  bool on, double x, double y, double z, int64_t t_ms) {
  char b[256];
  std::snprintf(b, sizeof(b), "sweep live campos i=%d pass=%s q=%u run=%s n=%d seg=%d on=%d at=%.2f,%.2f,%.2f t=%lld",
                s.idx, PassName(pass).c_str(), unsigned(seq), run.c_str(), n, seg, on ? 1 : 0, x, y, z,
                (long long)t_ms);
  return b;
}
inline std::string LiveHoldLine(const Scene& s, int pass, uint32_t seq, const std::string& run, const std::string& key,
                                int64_t t_ms) {
  char b[224];
  std::snprintf(b, sizeof(b), "sweep live hold i=%d pass=%s q=%u run=%s key=%s t=%lld", s.idx, PassName(pass).c_str(),
                unsigned(seq), run.c_str(), key.c_str(), (long long)t_ms);
  return b;
}
inline std::string AssistLine(const Scene& s, int pass, uint32_t seq, const std::string& run, int n,
                              const AssistAction& a) {
  char at[96];
  if (a.target != EntityTarget::kCoords)
    std::snprintf(at, sizeof(at), "%s:%u", a.target == EntityTarget::kChar ? "char" : "car", unsigned(a.handle));
  else if (a.has_z) std::snprintf(at, sizeof(at), "%.2f,%.2f,%.2f", a.x, a.y, a.z);
  else std::snprintf(at, sizeof(at), "%.2f,%.2f,-", a.x, a.y);
  char b[320];
  std::snprintf(b, sizeof(b),
                "sweep live assist i=%d pass=%s q=%u run=%s n=%d gate=%s native=%s at=%s handle=%u blip=%d "
                "waited_ms=%lld tries=%d",
                s.idx, PassName(pass).c_str(), unsigned(seq), run.c_str(), n, GateKindName(a.kind), a.native,
                a.kind == GateKind::kLocate ? at : "-", unsigned(a.handle), a.near_blip ? 1 : 0, (long long)a.waited_ms,
                a.gate_tries);
  return b;
}

// MD5 (RFC 1321) of the plan text: the "sweep ready md5=" the runner compares with the file it pushed.
inline std::string Md5Hex(const std::string& msg) {
  static const uint32_t K[64] = {
      0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
      0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
      0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
      0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
      0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
      0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
      0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
      0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
  static const int R[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,
                            14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                            4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
  std::string m = msg;
  const uint64_t bits = uint64_t(msg.size()) * 8;
  m.push_back(char(0x80));
  while (m.size() % 64 != 56) m.push_back('\0');
  for (int i = 0; i < 8; ++i) m.push_back(char((bits >> (8 * i)) & 0xFF));
  uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
  for (size_t off = 0; off < m.size(); off += 64) {
    uint32_t w[16];
    for (int i = 0; i < 16; ++i) {
      const unsigned char* q = reinterpret_cast<const unsigned char*>(m.data() + off + 4 * i);
      w[i] = uint32_t(q[0]) | uint32_t(q[1]) << 8 | uint32_t(q[2]) << 16 | uint32_t(q[3]) << 24;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 64; ++i) {
      uint32_t f;
      int g;
      if (i < 16) f = (b & c) | (~b & d), g = i;
      else if (i < 32) f = (d & b) | (~d & c), g = (5 * i + 1) % 16;
      else if (i < 48) f = b ^ c ^ d, g = (3 * i + 5) % 16;
      else f = c ^ (b | ~d), g = (7 * i) % 16;
      const uint32_t x = a + f + K[i] + w[g];
      a = d;
      d = c;
      c = b;
      b = b + ((x << R[i]) | (x >> (32 - R[i])));
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
  }
  char out[33];
  for (int i = 0; i < 16; ++i) std::snprintf(out + 2 * i, 3, "%02x", (h[i / 4] >> (8 * (i % 4))) & 0xFF);
  return std::string(out, 32);
}

}  // namespace gta4_sweep
