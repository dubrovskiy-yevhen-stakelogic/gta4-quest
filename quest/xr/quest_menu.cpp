// VR menu. See quest_menu.h.
#include "quest_menu.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <utility>
#include <vector>

#include <rex/cvar.h>

#include "quest_head.h"  // BODY-SCALE: RequestRecenter
#include "quest_hud.h"  // HELP CALIBRATION: the help rows' tables (std only)
#include "quest_hud_inset.h"  // VR-FIXW P.5: the HUD inset like RDR1's HEAD HUD (std only)
#include "../vr/gta4_vr_spawn.h"
#include "quest_menu_logic.h"  // VR MENU 2: groups, navigation, the GTA IV look (std only)
#include "weapon_calib.h"
#include "quest_calib_card.h"  // LIVE CALIBRATION
#include "../vr/gta4_vr_holsters_layout.h"  // HOLSTERS page: the body places and weapon classes (std only)
#include "../vr/gta4_vr_places.h"  // TELEPORT: the known places (std only)
#include "quest_pad.h"
#include "quest_taa_menu.h"
#include "quest_welcome.h"
#include "quest_test_prop.h"  // VR MENU 2: debug.gta4.vrmenu / vrmenu_nav launch baseline  // earlier: TAA row index -> gta4_quest_taa (OFF / LITE / FULL)
#include "xr_pair_rule_logic.h"  // PAIR DELIVERY: quest_pair::RestartNeeded (std only)
#include "xr_sw_state_logic.h"  // vr-sw-live item 3: the SPACEWARP row's feedback, the FPS counter's SW tag (std only)
#include "xr_sw_live_logic.h"  // vr-sw-live item 4: the live row's restart notes (std only)
#include "../cxvs/lamp_fast_logic.h"  // -DEF: the LAMP FAST row's key / default (std only)
#include "../tree1/tree1_logic.h"     // TREE1: the TREE LEAVES: ONE DRAW row's key / default (std only)
#include "../deferred/taa_direct_logic.h"  // -DEF: the TAA DIRECT row's key / default (std only)
#include "../stereo/q3s_vrscov_logic.h"  // Q3 VRSCOV: the FOLIAGE VRS row's key / default (std only)
#include "../ps12/ps12_k1.h"  // PS12 port: the LAMP VOLUMES: SKIP PAIR row's key / default (std only)
#include "../lampsh/lampsh_policy.h"  // PS12 port: the LAMP DYN SHADOWS row's key / cvar / default (std only)
#include "../bake/lamp_static_logic.h"  // STATIC LAMPS Q3: the row's key / default, gta4_quest_bake of two rows (std only)
#include "../cab256/cab256_logic.h"  // CAB256: the INTERIOR REFL REUSE row's key / cvar / default (std only)
#include "../q3sprof/q3s_profile.h"  // Q3S PROFILE: the 3S PROFILE row, the rows' defaults under the profile

#if defined(__ANDROID__)
#include <android/log.h>
#include <sys/system_properties.h>
#define MLOG(...) __android_log_print(ANDROID_LOG_WARN, "GTA4Menu", __VA_ARGS__)
#else
#define MLOG(...) ((void)0)
#endif

// dsys-default: the device switches in force (quest/deferred/nd_gmem_device.cpp, rexui; the host menu test defines a
// stub). DIRECT PASSES needs 0x80 (geometryShader), which only a launch can give.
namespace quest_nd {
uint32_t GmemDeviceFlags();
}  // namespace quest_nd

namespace quest_xr {
namespace menu {
namespace {

using Clock = std::chrono::steady_clock;

// ---- settings ----------------------------------------------------------------
// The old flat sections. VR MENU 2 (quest_menu_logic.h Tree) shows the rows in groups; `page` below only places a row
// that is not in the tree yet (FallbackGroup) and keeps the row texts the source checks read (vrc6_check.sh ...).
enum Page { kMain = 0, kGraphics, kPerformance, kWorld, kCheats, kPageCount };
// VR-FIXW P.5 (quest_hud_inset.h): the HUD inset in degrees, like RDR1's HEAD HUD (width 0 = FULL FRAME).
std::atomic<float> g_hud_width_deg{50.0f};
std::atomic<float> g_hud_down_deg{10.0f};
std::atomic<float> g_hud_right_deg{0.0f};

struct Def {
  const char* key;
  const char* label;
  Page page;
  std::vector<const char*> options;
  int fallback;
  bool restart;
  void (*apply)(int index, bool startup);
  bool action = false;  // CHEATS: A runs it (with the chosen option); not saved
  // a RESTART row whose change needs the restart only for some moves (PAIR DELIVERY: the gate part,
  // quest_pair::RestartNeeded); nullptr = every change (all other rows, as before)
  bool (*restart_if)(int from, int to) = nullptr;
  // (AIM ARM) the key of a row that must be non-zero for this one to act; while that row reads 0 here, a non-zero value
  // of this row is shown with " (NEEDS <label> <option 1>)". nullptr = none (all other rows, as before).
  const char* needs_key = nullptr;
};
std::vector<std::pair<std::string, int>> g_cheat_queue;

std::mutex g_mutex;  // everything below
std::string g_files;
std::map<std::string, int> g_values;      // key -> option index
// (unify-1220) the lines of the loaded vr_settings.txt whose key this build does not know (not a Defs() key, not the
// RDR1 marker, not a renamed row's old key), raw text, in file order: SaveLocked writes them back as they were, so a
// save on an older / other line's build (the Quest 3 line has no edge_margin / traffic_dir / q3s_profile rows, the 3S
// line had no hud_elements / foliage_vrs ...) no longer erases the other build's settings.
std::vector<std::pair<std::string, std::string>> g_foreign;
std::map<std::string, int> g_published;   // Setting() values for other modules
uint64_t g_generation = 1;
bool g_restart_pending = false;
std::string g_status;  // last action (cheats)
std::atomic<int> g_game_clock_minutes{-1};  // VR TIME CHEAT: SetGameClock (game thread), -1 = not yet
// -DEF: the LAMP FAST row for the renderer (LampFastRow; lock-free, the recorder reads it per frame). -1 = Init has not
// applied the rows yet.
std::atomic<int> g_lamp_fast_row{-1};
std::atomic<int> g_taa_direct_row{-1};  // -DEF: the TAA DIRECT row for the renderer (TaaDirectRow), -1 = before Init
std::atomic<int> g_tree1_row{-1};  // TREE1: the TREE LEAVES: ONE DRAW row for the renderer (Tree1Row), -1 = before Init

// rename(tmp, path) replaces `path` atomically on Android; the Windows CRT refuses an existing target (host tests).
void ReplaceFile(const std::string& tmp, const std::string& path) {
#if defined(_WIN32)
  std::remove(path.c_str());
#endif
  std::rename(tmp.c_str(), path.c_str());
}

void Cvar(const char* name, const char* value) {
  if (!rex::cvar::SetFlagByName(name, value)) MLOG("cvar %s=%s rejected", name, value);
}

// M1AUTO-DEF: gta4_quest_dsys is written from two rows (DIRECT PASSES on / off, M1 AUTO on / off); the row actions run
// under g_mutex (Init, StepLocked), so plain ints. DIRECT PASSES OFF = 0 whatever M1 AUTO says;
// ON = 13 (fwd | P11 | refl, as before) or 47 = 13 | 0x22 (M1 bit 2 + the online chooser 0x20, quest/stereo/
// dsys_auto_logic.h) with M1 AUTO ON. Both rows rewrite the cvar, so the startup order of the two applies does not matter.
int g_direct_passes_row = 1;
int g_m1_auto_row = 1;
const char* DsysValue(int direct_passes, int m1_auto) { return direct_passes == 1 ? (m1_auto == 1 ? "47" : "13") : "0"; }
// Q3S-PROF: under the 3S profile M1 AUTO acts as OFF (13 with DIRECT PASSES ON: the profile was tuned without M1 AUTO).
void ApplyDsys() { Cvar("gta4_quest_dsys", DsysValue(g_direct_passes_row, Quest3sOff(kQuest3sKeepM1Auto) ? 0 : g_m1_auto_row)); }
// (GPU7 F2N) a row's current value != 0 (g_mutex held: every apply runs under it); `fallback` when never set.
bool RowOnLocked(const char* key, int fallback) {
  const auto it = g_values.find(key);
  return (it == g_values.end() ? fallback : it->second) != 0;
}
// F2C-DEF: gta4_quest_n1 is written from two rows, TAIL (N1) (ADVANCED) and HDR COPY SKIP (PERFORMANCE). TAIL ON = 3
// (S0 + TAIL), or 7 (+ F2) with HDR COPY SKIP ON; TAIL OFF = 1 (S0; F2 needs TAIL). Each row passes its own new value
// and reads the other from g_values (every caller - Init, ChangeLocked, SetForTest, SetAndSave - sets g_values before
// the apply; a missing key = that row's default), so the startup order of the two applies does not matter. At startup 3
// is not written (wx0-def's boot: TAIL ON left the cvar at its default 3, so benches keep their args.txt value); 1 / 7
// are. Live every value is written.
constexpr int kTailRowDefault = 1, kHdrCopySkipRowDefault = 1;
// HUD CACHE and HDR COPY SKIP changed their default OFF -> ON under the SAME key (hud_cache: OFF in hud-v10-row, ON
// since -DEF;
// hdr_copy_skip: OFF since gpu7-f2n, ON since F2C-DEF). SaveLocked writes every key, so a file saved on an OFF-default
// build pins OFF for good. The file's own rule (vrs2 / boost2 / water_refl2): new keys; the old key is read only by the
// migration below (kRenamedKeys). The published names (Setting("hud_cache") for HudTick, Setting("hdr_copy_skip")) do
// not change.
constexpr const char* kHudCacheKey = "hud_cache2";
constexpr const char* kHdrCopySkipKey = "hdr_copy_skip2";
const char* N1RowsValue(int tail, int hdr_copy_skip) { return tail == 1 ? (hdr_copy_skip == 1 ? "7" : "3") : "1"; }
void ApplyN1Rows(int tail, int hdr_copy_skip, bool startup) {
  if (Quest3sProfile()) hdr_copy_skip = 0;  // Q3S-PROF: HDR COPY SKIP acts as OFF (the profile's CXF2 needs n1 3 + F2 cvars 0)
  const char* v = N1RowsValue(tail, hdr_copy_skip);
  if (startup && std::strcmp(v, "3") == 0) return;
  Cvar("gta4_quest_n1", v);
}
// A2-ROW: SHADOW TAIL HOLD = gta4_quest_n3 6 (A1 | A2) ON, 2 (A1, the cvar default)
// OFF. A saved OFF at startup writes nothing (the boot of the build before this row, args.txt included).
constexpr int kShadowHoldRowDefault = 1;
const char* ShadowHoldValue(int shadow_hold) { return shadow_hold == 1 ? "6" : "2"; }
void ApplyShadowHold(int shadow_hold, bool startup) {
  if (Quest3sOff(kQuest3sKeepA2Hold)) return;  // Q3S-PROF: SHADOW TAIL HOLD writes nothing (n3 = args / default)
  if (startup && shadow_hold != 1) return;
  Cvar("gta4_quest_n3", ShadowHoldValue(shadow_hold));
}

// HOLSTERS page (quest/vr/gta4_vr_holsters_layout.h): the five place rows are choices (AUTO, a class, EMPTY); with the
// weapons the game reports they resolve to the layout in force, published as "holster_layout". g_mutex held for all of these.
namespace hl = gta4_vr_holsters;
int g_holster_types[hl::kSockets] = {-1, -1, -1, -1, -1, -1, -1, -1};  // SetHolsterWeapons; -1 = not known yet
hl::Layout g_holster_layout = hl::kNoLayout;                          // in force
hl::Layout g_holster_memory = hl::kNoLayout;  // hl::Remember: what hangs somewhere stays there; kept in holster_auto.txt
int HolsterOptionLocked(int row) {
  const auto it = g_values.find(hl::kPlaceRows[size_t(row)].key);
  return it == g_values.end() ? hl::kAutoOption : std::clamp(it->second, 0, hl::kOptions - 1);
}
hl::Choices HolsterChoicesLocked() {
  hl::Choices c;
  for (int r = 0; r < hl::kPlaces; ++r) c.at[size_t(hl::kPlaceRows[size_t(r)].place)] = hl::ClassOfOption(HolsterOptionLocked(r));
  return c;
}
uint32_t HolsterOwnedLocked() {  // (before the game reports them: all, so the rows show the defaults)
  uint32_t owned = 0;
  for (int k = 0; k < hl::kSockets; ++k)
    if (g_holster_types[k] != 0) owned |= 1u << unsigned(k);
  return owned;
}
// An own file: saving vr_settings.txt here would write every row's default into it.
void SaveHolsterMemoryLocked() {
  if (g_files.empty()) return;
  const std::string path = g_files + "/holster_auto.txt";
  std::ofstream out(path + ".tmp", std::ios::trunc);
  out << "hol5_auto=" << hl::Pack(g_holster_memory) << "\n";
  out.close();
  if (out) ReplaceFile(path + ".tmp", path);
  else MLOG("holsters: holster_auto.txt NOT SAVED");
}
hl::Layout ReadHolsterMemory(const std::string& files_dir) {
  std::ifstream in(files_dir + "/holster_auto.txt");
  std::string line;
  if (!std::getline(in, line) || line.rfind("hol5_auto=", 0) != 0) return hl::kNoLayout;
  return hl::Unpack(std::atoi(line.c_str() + 10));
}
void SetHolstersLocked(const hl::Choices& c, const hl::Layout& before) {
  for (const hl::PlaceRow& r : hl::kPlaceRows) g_values[r.key] = hl::OptionOf(c.at[size_t(r.place)]);
  g_holster_layout = hl::Resolve(c, HolsterOwnedLocked(), before);
  g_published["holster_layout"] = hl::Pack(g_holster_layout);
  // (before the game reports the weapons the layout is a guess: not remembered)
  const hl::Layout memory = g_holster_types[0] < 0 ? before : hl::Remember(before, g_holster_layout);
  if (memory == g_holster_memory) return;
  g_holster_memory = memory;
  SaveHolsterMemoryLocked();
}
// Init: each saved row as a choice in the menu (a swap), so a file with a doubled class gives valid rows.
void LoadHolstersLocked() {
  hl::Choices c;
  for (int r = 0; r < hl::kPlaces; ++r)
    c = hl::Assign(c, hl::kPlaceRows[size_t(r)].place, hl::ClassOfOption(HolsterOptionLocked(r)));
  SetHolstersLocked(c, g_holster_memory);
}
// The row being changed: the page as it was entered with. Every step starts from THAT, so passing SMG, SHOTGUN ... on the
// way to SNIPER leaves the other places as they were. Ends when the selection moves.
struct HolsterEdit {
  int row = -1;
  hl::Choices choices;
  hl::Layout layout;
} g_holster_edit;
void SetHolsterRowLocked(int row, int option) {
  if (g_holster_edit.row != row) g_holster_edit = {row, HolsterChoicesLocked(), g_holster_memory};
  const HolsterEdit& e = g_holster_edit;
  const int place = hl::kPlaceRows[size_t(row)].place, cls = hl::ClassOfOption(option);
  // back to AUTO from a chosen weapon: the automatic places are given out anew
  const bool anew = cls == hl::kAutoClass && e.choices.at[size_t(place)] != hl::kAutoClass;
  SetHolstersLocked(hl::Assign(e.choices, place, cls), anew ? hl::kNoLayout : e.layout);
}
bool g_holster_reset_note = false;  // RESET TO DEFAULT ran and the selection is still on it
const std::vector<const char*>& HolsterOptions() {
  static const std::vector<const char*> v(hl::kOptionNames.begin(), hl::kOptionNames.end());
  return v;
}
// "RIFLE - M4", "RIFLE - NOT OWNED", "EMPTY"; AUTO with what hangs there now: "AUTO - M4", "AUTO - EMPTY"
std::string HolsterValueLocked(int row) {
  const int option = HolsterOptionLocked(row);
  const bool automatic = option == hl::kAutoOption;
  const int cls = automatic ? g_holster_layout.classAt(hl::kPlaceRows[size_t(row)].place) : hl::ClassOfOption(option);
  const int type = cls >= 0 ? g_holster_types[cls] : -1;
  const std::string kind = hl::kOptionNames[size_t(hl::OptionOf(cls))];
  const std::string weapon = type > 0 && type != 18 && *hl::WeaponName(type) ? hl::WeaponName(type) : "";
  if (automatic) return "AUTO - " + (weapon.empty() ? kind : weapon);
  if (type == 0) return kind + " - NOT OWNED";
  if (type == 18) return kind + " - OWNED";
  return weapon.empty() || weapon == kind ? kind : kind + " - " + weapon;
}
// The second detail line of the page: the owned weapons that hang nowhere.
std::string HolsterNoteLocked(bool* warn) {
  std::string missing;
  for (int i = 0; i < hl::kOptions; ++i) {
    const int cls = hl::ClassOfOption(i);
    if (cls >= 0 && g_holster_types[cls] > 0 && g_holster_layout.placeOf(cls) < 0)
      missing += (missing.empty() ? "" : ", ") + std::string(hl::kOptionNames[size_t(i)]);
  }
  *warn = !missing.empty();
  return missing.empty() ? missing : "NO PLACE FOR: " + missing + ". CHOOSE IT ON A ROW TO CARRY IT";
}
quest_holster_figure::Figure HolsterFigureLocked(int place) {
  quest_holster_figure::Figure f;
  static_assert(quest_holster_figure::kZones == hl::kPlaces);
  f.on = true;
  f.selected = place;
  f.off = !RowOnLocked("holsters", 1);
  for (int p = 0; p < hl::kPlaces; ++p) {
    f.cls[size_t(p)] = g_holster_layout.classAt(p);
    f.owned[size_t(p)] = f.cls[size_t(p)] < 0 || g_holster_types[f.cls[size_t(p)]] != 0;
  }
  return f;
}

// WEAPON CALIBRATION page (weapon_calib.h): the cal_* rows show and change the weapon in the hand (the last held one while
// the hands are empty); they live in weapon_calib.txt, not in vr_settings.txt. g_mutex held for all of these.
namespace wc = quest_weapon_calib;
wc::Table g_calib{};
int g_calib_type = -1;                                  // the weapon the rows show, -1 = none held yet
std::atomic<int> g_held_type{-1}, g_held_hand{-1};
bool g_calib_confirm = false;                           // RESET ALL was pressed once
std::string g_calib_note;                               // the last reset, while the selection stays
namespace cc = quest_calib_card;
cc::Live g_live;           // LIVE CALIBRATION
bool g_live_dirty = false;  // values it changed since the last save
// The rows show and change what the hand that holds the weapon sees: right is right in the left hand too, the profile
// (kept for the right hand) gets the mirrored step.
int CalibSignLocked(int field) {
  return wc::MirroredField(field) && g_held_hand.load(std::memory_order_relaxed) == 0 ? -1 : 1;
}
int CalibOptionLocked(int field) {
  return wc::kRows[size_t(field)].half +
         (g_calib_type < 0 ? 0 : CalibSignLocked(field) * g_calib[size_t(g_calib_type)].n[size_t(field)]);
}
bool SaveCalibLocked() {
  if (g_files.empty()) return true;
  const std::string path = g_files + "/weapon_calib.txt";
  std::ofstream out(path + ".tmp", std::ios::trunc);
  wc::Write(out, g_calib);
  out.close();
  if (!out) {
    std::remove((path + ".tmp").c_str());
    MLOG("weapon calibration: NOT SAVED");
    g_calib_note = "NOT SAVED: THE FILE CANNOT BE WRITTEN";
    return false;
  }
  ReplaceFile(path + ".tmp", path);
  return true;
}
std::string CalibWeaponName(int type) {
  const char* name = type == 18 ? "ROCKET LAUNCHER" : hl::WeaponName(type);
  return *name ? name : "WEAPON " + std::to_string(type);
}

// DIRECT PASSES (dsys-default): a RESTART only when it goes ON on a device created without geometryShader (0x80).
bool DirectPassesRestart(int /*from*/, int to) { return to == 1 && !(quest_nd::GmemDeviceFlags() & 0x80u); }

// Eye frames shaped like the eye FOV (tan 1.376 x 1.428, ~0.96:1) give square
// pixels; 1440x1080 (4:3) had 28 % fewer pixels per degree vertically.
const int kSizes[][2] = {{1440, 1080}, {1280, 1328}, {1440, 1488}, {1600, 1664}, {1680, 1744}};

// args.txt holds the render size (read at launch): rewrite those three lines.
void WriteRenderSize(int index) {
  if (g_files.empty()) return;
  const std::string path = g_files + "/args.txt";
  std::ifstream in(path);
  std::vector<std::string> lines;
  std::string line;
  while (std::getline(in, line)) {
    if (line.rfind("--android_surface=", 0) == 0 || line.rfind("--video_mode_width=", 0) == 0 ||
        line.rfind("--video_mode_height=", 0) == 0)
      continue;
    lines.push_back(line);
  }
  in.close();
  char text[64];
  std::snprintf(text, sizeof(text), "--android_surface=%dx%d", kSizes[index][0], kSizes[index][1]);
  lines.push_back(text);
  std::snprintf(text, sizeof(text), "--video_mode_width=%d", kSizes[index][0]);
  lines.push_back(text);
  std::snprintf(text, sizeof(text), "--video_mode_height=%d", kSizes[index][1]);
  lines.push_back(text);
  std::ofstream out(path + ".tmp", std::ios::trunc);
  for (const auto& l : lines) out << l << "\n";
  out.close();
  ReplaceFile(path + ".tmp", path);
}

void WriteBoost(int level) {
  if (g_files.empty()) return;
  std::ofstream out(g_files + "/boost.txt", std::ios::trunc);
  if (level < 0) out << "auto\n";  // The helper's AUTO policy (quest/tools/gta4_boost.sh)
  else out << level << "\n";
}

// HUD offsets: -20%..+20% of the frame in 2% steps (index 10 = 0). The labels
// say where the HUD goes (UP/LEFT for negative values).
// VR BOOKMARKS: GO TO POSITION's options = LAST + 10 slots whose text SetBookmarkNumbers rewrites (under
// g_mutex: Lines() reads the options under it too). The pointers stay fixed: Defs() keeps them.
char g_bookmark_labels[10][16];
std::vector<const char*> BookmarkOptions() {
  std::vector<const char*> o = {"LAST"};
  for (auto& l : g_bookmark_labels) {
    std::snprintf(l, sizeof(l), "NONE");
    o.push_back(l);
  }
  return o;
}

// Vr-scope: the SCOPE lens position rows (xr_scope_logic.h FwdM / UpM / RightM / SizeM), labels made once.
std::vector<const char*> ScopeStepOptions(char (*labels)[12], int n, int start_mm, int step_mm, bool cm, bool sign) {
  std::vector<const char*> o;
  for (int i = 0; i < n; ++i) {
    const int mm = start_mm + i * step_mm;
    if (cm)
      std::snprintf(labels[i], 12, sign && mm > 0 ? "+%d.%d CM" : mm < 0 ? "-%d.%d CM" : "%d.%d CM", std::abs(mm) / 10,
                    std::abs(mm) % 10);
    else
      std::snprintf(labels[i], 12, "%d MM", mm);
    o.push_back(labels[i]);
  }
  return o;
}
char g_scope_fwd_labels[33][12], g_scope_up_labels[49][12], g_scope_right_labels[21][12], g_scope_size_labels[12][12];

// VR-FIXW P.5: option labels from a static table (quest_hud_inset.h).
std::vector<const char*> Opts(const char* const* labels, int n) { return std::vector<const char*>(labels, labels + n); }

const std::vector<Def>& Defs() {
  static const std::vector<Def> defs = {
      {"render_size2", "RENDER SIZE", kGraphics,
       {"1440X1080 (OLD 4:3)", "1280X1328", "1440X1488", "1600X1664", "1680X1744"}, 2, true,
       [](int i, bool startup) {
         if (!startup) WriteRenderSize(i);
       }},
      {"aa", "ANTI-ALIASING", kGraphics, {"OFF", "FXAA", "SMAA"}, 0, false,
       [](int i, bool) {
         Cvar("gta4_native_anti_aliasing_unified", "true");
         Cvar("gta4_native_anti_aliasing", i == 0 ? "off" : i == 1 ? "fxaa" : "smaa");
       }},
      // TAA on both eyes before the HUD (quest/deferred/nd_taa.inc): LITE =
      // the RDR1 TAA LITE port (gta4_quest_taa 3), FULL = an earlier port TAA
      // port (1). Stored index 1 (the old ON) is now LITE: quest_taa_menu.h.
      // setprop debug.gta4.taa overrides (A/B tests).
      // LITE WIDE = LITE over the whole eye window with FULL's weights (gta4_quest_taa_lite_wide). TAA LITE2
      // (quest_taa_menu.h): key "taa2", LITE = mode 4 (70 % per axis, ~51 % of the area; the 30 % border per axis
      // without AA, as in RDR1), default LITE; LITE WIDE = TAA over the whole eye window. The old key "taa" is renamed
      // (RenamedKeys) and still written for older builds (SaveLocked).
      {kTaa2MenuKey, "TAA", kGraphics, {"OFF", "LITE", "FULL", "LITE WIDE"}, kTaa2MenuDefault, false,
       [](int i, bool) {
         Cvar("gta4_quest_taa", Taa2MenuCvar(i));
         Cvar("gta4_quest_taa_lite_wide", TaaMenuWideCvar(i));
       }},
      // TAA on the flat screen (quest_taa_menu.h; nd_taa_logic.h NdTaaFlat). setprop debug.gta4.taa_2d overrides.
      {kTaa2dMenuKey, "TAA IN 2D", kGraphics, {"WIDE", "AS IN VR"}, 0, false,
       [](int i, bool) { Cvar("gta4_quest_taa_2d", Taa2dMenuCvar(i)); }},
      // TAA LITE: RDR1's TAA sharpness (sub-pixel weight k 1 / 2 / 4).
      {"taa_sharp", "TAA LITE SHARPNESS", kGraphics, {"NORMAL", "SHARP", "SHARPER"}, 0, false,
       [](int i, bool) { Cvar("gta4_quest_taa_lite_sharp", TaaSharpCvar(i)); }},
      // Final composite neighbour filters (the "watercolor"): NONE = the centre
      // pixel only, STIPPLE = blends the dither of alpha / LOD fades, XBOX =
      // stipple + edge blur + DoF (stock).
      {"image_filter", "IMAGE FILTER", kGraphics, {"NONE (SHARP)", "STIPPLE ONLY", "XBOX"}, 1, false,
       [](int i, bool) { Cvar("gta4_quest_composite_filter", i == 0 ? "0" : i == 1 ? "1" : "2"); }},
      {"tex_detail", "TEXTURE DETAIL", kGraphics, {"GAME", "SHARPER", "SHARPEST"}, 1, false,
       [](int i, bool) {
         Cvar("gta4_quest_texture_lod_bias", i == 0 ? "0.0" : i == 1 ? "-0.5" : "-1.0");
       }},
      {"stereo_depth", "STEREO DEPTH", kGraphics,
       {"50%", "60%", "70%", "80%", "90%", "100%", "110%", "120%", "130%", "140%", "150%"}, 5,
       false, [](int i, bool) { g_published["stereo_depth"] = i; }},
      {"head_predict", "HEAD PREDICTION", kGraphics, {"AUTO", "OFF"}, 0, false,
       [](int i, bool) { g_published["head_predict"] = i; }},
      // The view-ahead A under lock 36 + AppSW (debug.gta4.pace 2 only; no effect unlocked). 139 MS = 5 pairs,
      // AUTO = the chain p95 (the old default). Read at 1 Hz by xr_pace_presenter.inc (PaceResolveAheadMs);
      // debug.gta4.pace_ahead_ms wins when set.
      {"pace_ahead", "LOCK PREDICTION", kGraphics, {"139 MS", "AUTO"}, 0, false,
       [](int i, bool) { g_published["pace_ahead"] = i; }},
      // RDR1's SPACEWARP row (GraphicsMenu.h: SPACEWARP forces LOCK 36). ON = lock 36 + AppSW = debug.gta4.pace 2 +
      // debug.gta4.xr_appsw 2 when those props are EMPTY (a set prop wins: the bench tools set them). Launch-only
      // (XR_FB_space_warp is an instance extension): the saved row is read by SavedAtLaunch in InitializeXr, hence
      // RESTART.
      // (C6, xr_sw_menu_logic.h) ON RDR1 = ON + RDR1's pose scheme (the submit-time in-flight latch, view-ahead from
      // the chain, FRAME_SKIP on repeats) + the actor / vehicle rigid motion vectors (xr_appsw_actors_logic.h), each
      // while its own prop is EMPTY. Index 1 keeps today's ON. (vr-sw-live item 3, RDR1 GraphicsMenu.h:335-351): the
      // row shows what AppSW does now - " - 36 SPACEWARP" (info chained: the runtime's 36 Hz loop), " - SPACEWARP
      // IDLE", " - GPU OVER BUDGET" (guard), " - UNSUPPORTED", " - PROP", " - REFUSED", " - ZERO MV"
      // (xr_sw_state_logic.h; SetSpaceWarpState from the XR thread). (vr-sw-live item 4, RDR1 XrHarness.cpp:528): LIVE,
      // no restart - the XR thread reads the row every frame (xr_sw_live_logic.h). What stays as at launch is listed on
      // the row (quest_swl::LatchText): launched OFF and ON now = " (XR DEPTH 2: RESTART)" (the XR-2 submit runs 1 deep
      // instead of AppSW's 2 records), ON <-> ON RDR1 = " (RDR1 PARTS: RESTART)" (submit-time latch, view-ahead from
      // the chain, actor / vehicle MVs). With debug.gta4.xr_appsw / debug.gta4.pace set the props govern (" - PROP").
      {"spacewarp", "SPACEWARP (LOCK 36)", kGraphics, {"OFF", "ON", "ON RDR1"}, 0, false,
       [](int i, bool) { g_published["spacewarp"] = i; }},
      // (owner: the pair delivery rule as a switchable row FIRST, never a build default; judged in the headset). STRICT
      // (the default) = today's rule (debug.gta4.xr_pace_take 0, no host gate). EARLY PAIR = take mode 4 (the early
      // rescue of a ready pair instead of a repeat) while debug.gta4.xr_pace_take is EMPTY: hot, read at 1 Hz by
      // xr_pace_presenter.inc (PaceReadTake). EARLY PAIR + GATE = that + the host gate mode 2 while debug.gta4.xr_hgate
      // is EMPTY: the gate is latched at device creation (xr_hgate.inc HgReadLaunch reads this row with SavedAtLaunch),
      // hence RESTART (the take part still applies at once). A set prop wins, "0" too. Only under the lock (SPACEWARP
      // ON or debug.gta4.pace 2): with the lock off the row does nothing (the menu has no inactive-row display). the
      // RESTART notice only when the gate part moves (into / out of row 2): 0 <-> 1 applies at once. Changed without a
      // restart, the gate stays the launch's (the "pair rule:" line says MIXED).
      {"pair_rule", "PAIR DELIVERY", kGraphics, {"STRICT", "EARLY PAIR", "EARLY PAIR + GATE", "IN ORDER"}, 0, true,
       [](int i, bool) { g_published["pair_rule"] = i; }, false, &quest_pair::RestartNeeded},
      // PERIPHERY = 2x2 shading only beyond ~42 deg (default); new key, the old "vrs" index is ignored.
      // Default HIGH (VRS level 3, seam-aligned): the RDR1-level stack. Since level 3 shades the G-buffer only
      // (vrs_mode 0: light / composite / ps41 1x1, no 2-4 px stairs).
      {"vrs2", "FOVEATION", kGraphics, {"OFF", "PERIPHERY", "LOW", "MEDIUM", "HIGH"}, 4, false,
       [](int i, bool) { g_published["vrs2"] = i; }},
      // Q3 VRSCOV (quest/stereo/q3s_vrscov_logic.h; q3s_vrscov 1): FOLIAGE VRS ALPHA-TEST = coverage pipelines that
      // only alpha-test (alpha-to-mask off) take the FOVEATION rate map like every other draw; alpha-to-mask foliage
      // stays 1x1. Not exact against outside the 1x1 circle: alpha-test cutout edges (foliage, fences) at the coarse
      // size of the map there. 3S: REC p50 -0.7 ms, 1x1 pipelines 272 -> 57. Default ALPHA-TEST (a measured gain is ON
      // behind its row; Quest 3 at night: ~-0.5 ms GPU); OFF = as it is. Launch-only (the renderer latches the SAVED
      // row at its first pipeline creation, SavedAtLaunch; the pipelines are built once), hence RESTART. A set
      // debug.gta4.q3s_vrscov ("0" too) wins over the row (price runs set it per arm). Not a Cvar: the renderer reads
      // the saved file.
      {quest_vrscov::kRowKey, "FOLIAGE VRS", kGraphics, {"OFF", "ALPHA-TEST"}, quest_vrscov::kRowDefault, true,
       [](int i, bool) { g_published[quest_vrscov::kRowKey] = i; }},
      // (quest_taa_menu.h "SHARPEN row"): AUTO = OFF while TAA runs (RDR1's default; the compositor sharpens after
      // TAA), QUALITY otherwise; new key, the old "xr_sharpen" index is ignored (it was saved by any menu change,
      // so it cannot tell an explicit QUALITY from the default).
      {"xr_sharpen2", "SHARPEN", kGraphics, {"AUTO", "OFF", "NORMAL", "QUALITY"}, kSharpenMenuAuto, false,
       [](int i, bool) { g_published["xr_sharpen"] = SharpenMenuPublished(i); }},
      {"eye_margin", "EYE MARGIN", kGraphics, {"0 DEG", "2 DEG", "4 DEG", "6 DEG", "8 DEG"}, 2,
       false, [](int i, bool) { g_published["eye_margin"] = i * 2; }},
      // EDGE MARGIN (RDR1 GraphicsMenu.h "EDGE MARGIN", GraphicsSettings.h edgeMarginPercent 10): the render field of
      // view = the eyes' union grown by 10 / 20 %, the same image size, so a fast head turn finds picture beyond the
      // eye's edge instead of a black strip (quest_xr.cpp PublishHead). Launch-latched: RESTART. unify-1220: the
      // default depends on the device (q3s_profile_table.h kDevice): 10 % on a Quest 3S, OFF elsewhere.
      {"edge_margin", "EDGE MARGIN", kGraphics, {"OFF", "10%", "20%"}, 0, true,
       [](int i, bool) { g_published["edge_margin"] = i * 10; }},
      {"shadows", "SUN SHADOWS", kGraphics, {"ADAPTIVE", "EVERY FRAME", "OFF"}, 0, false,
       [](int i, bool) {
         Cvar("gta4_quest_shadow_update", i == 0 ? "1" : "0");
         Cvar("gta4_native_shadow_interval", i == 2 ? "0" : "1");
       }},
      // The sun-shadow age cap of the held atlas (gta4_quest_sun_stagger_cap_ms; 135 ms keeps the shadow under 0.14
      // s old; the age redraw is a period-4 GPU spike). Index 0 is the cvar default: at startup it is left alone, so
      // args / live cvars of a bench still decide; only a menu change (or a saved non-default) writes the cvar.
      {"sun_age", "SUN SHADOW AGE", kGraphics, {"110 MS", "135 MS"}, 0, false,
       [](int i, bool startup) {
         if (startup && i == 0) return;
         Cvar("gta4_quest_sun_stagger_cap_ms", i == 1 ? "135" : "110");
       }},
      // TREE1 (quest/tree1/tree1_logic.h): ON = the cull-6 / cull-2 sides of a two-sided tree leaf block drawn as ONE
      // draw with a private cull-NONE pipeline (the second side's vertex work and draw go away). Exact up to
      // equal-depth ties of opposite faces (see the header); OFF by default until the pixel oracle passed. Hot: the
      // recorder latches debug.gta4.tree1 or, when that prop is empty, this row at every frame start (no cvar; a set
      // prop wins, "0" too).
      {quest_tree1::kRowKey, "TREE LEAVES: ONE DRAW", kGraphics, {"OFF", "ON"}, quest_tree1::kRowDefault, false,
       [](int i, bool) {
         g_published[quest_tree1::kRowKey] = i;
         g_tree1_row.store(i, std::memory_order_relaxed);
       }},
      // CAR SUN SHADOW: the sun map is kept for up to 110 / 135 ms, so a moving car was compared with its own old
      // silhouette. STEADY (the default) = no moving car, and nobody in it, is drawn into a map that is kept
      // (gta4_quest_shadow_moving 2; the CAR BLOB SHADOW below is drawn under it from this frame's position); parked
      // cars keep their real shadow; with SUN SHADOWS EVERY FRAME every car does. OFF = no vehicle casts a sun shadow
      // at all, moving or parked, no blob either (4). STEADY + PEDS = also walking peds (3). ORIGINAL = the game's (0,
      // flickers with ADAPTIVE). New key: the saved "car_shadow" (1 = OWN CAR OFF: only the player's own car, the
      // others went on flickering) is dropped once (RenamedKeys). STEADY leaves the cvar alone at startup.
      // debug.gta4.car_shadow 0..4 wins over the row.
      {"car_shadow2", "CAR SUN SHADOW", kGraphics, {"STEADY", "OFF", "STEADY + PEDS", "ORIGINAL (FLICKERS)"}, 0, false,
       [](int i, bool startup) {
         if (startup && i == 0) return;
         static const char* const kValue[] = {"2", "4", "3", "0"};
         Cvar("gta4_quest_shadow_moving", kValue[i < 0 || i > 3 ? 0 : i]);
       }},
      // CAR BLOB SHADOW: a simple dark footprint under the casters CAR SUN SHADOW leaves out of the kept sun map
      // (gta4_quest_car_blob; nothing with OFF / ORIGINAL). Default ON with STEADY, else moving cars float; new key,
      // the old "car_blob" was saved with its OFF default.
      {"car_blob2", "CAR BLOB SHADOW", kGraphics, {"OFF", "ON"}, 1, false,
       [](int i, bool startup) {
         if (startup && i == 1) return;
         Cvar("gta4_quest_car_blob", i == 1 ? "1" : "0");
       }},
      // The shadows of the other moving cars lag and flicker, seen standing on the street: CAR SHADOWS LIVE ON = the
      // sun shadow split: while the camera stands, the static casters are kept as a layer and the cars / peds are
      // redrawn into the sun map on every frame (gta4_quest_m53_split 2 + the static set trigger
      // gta4_quest_m53_split_set 2). Inside such a run CAR SUN SHADOW / CAR BLOB SHADOW yield; when the camera moves,
      // the frame goes the usual way. Changes the look: OFF is the default and leaves the cvars alone at startup (a
      // bench sets them in the live cvars).
      {"car_live", "CAR SHADOWS LIVE", kGraphics, {"OFF", "ON"}, 0, false,
       [](int i, bool startup) {
         if (startup && i == 0) return;
         Cvar("gta4_quest_m53_split", i == 1 ? "2" : "0");
         if (i == 1) Cvar("gta4_quest_m53_split_set", "2");
       }},
      // FAR LAMPS ON = N5 D live B: the far / small street lamps of the night are drawn by one native tiled pass per
      // eye instead of the title's mark + contribution pairs (gta4_quest_n5_families 30 = ps4/ps5/ps6/ps9,
      // gta4_quest_n5_d 2, gta4_quest_n5 512; near lamps stay the title's). Tolerance class, not bit-exact (FP32 sum in
      // list order against the title's FP16 blends; O-N5 p99 <= 4 ULP at vrs 0); -0.79 ms GPU. All
      // three are hot; ON writes families and mode before the latch bit, OFF clears the latch bit first, so every
      // intermediate mix is a configuration that ran on its own.
      // ON is the menu default for players, still switchable -- the precedent of STATIC CACHE below. Applied at startup
      // either way, so a saved OFF really boots off (n5 0 / n5_d 0 / families 8 = the cvars' own defaults). The order
      // at launch (traced): args.txt = the command line, parsed before the runtime is built; then this apply, from
      // menu::Init on the XR thread right after xrCreateSession (quest_xr.cpp Presenter::Create; the thread starts at
      // the Vulkan device creation inside the runtime setup); then <files>/live_cvars.txt, whose watcher starts in
      // GTA4App::OnPostSetup (after the xex load) and reads first after 1 s, and again on every change (logcat m42
      // full_switch_1516: "VR menu: 38 saved settings applied" 15:16:16.49, first "live-cvar" 15:16:18.56). So the menu
      // overrides n5 cvars given in args.txt, and live cvars override the menu: a bench sets the n5 configuration per
      // arm in its live cvars (n5_ab.sh does), and the measurement tools pin the key OFF in the pushed vr_settings
      // (quest/tools/m41/ghost_replay.sh, MENU_FAR_LAMPS=1 keeps the recording's value).
      {"far_lamps", "FAR LAMPS (N5)", kGraphics, {"OFF", "ON"}, 1, false,
       [](int i, bool) {
         if (i == 1) {
           Cvar("gta4_quest_n5_families", "30");
           Cvar("gta4_quest_n5_d", "2");
           Cvar("gta4_quest_n5", "512");
         } else {
           Cvar("gta4_quest_n5", "0");
           Cvar("gta4_quest_n5_d", "0");
           Cvar("gta4_quest_n5_families", "8");
         }
       }},
      // dsys-default (GPU4 DSYS "all"): the geom Direct trigger (one no-op draw with a pass-through geometry shader
      // moves the Adreno 740 driver from binning to Direct for that render pass; exact by construction: the draw writes
      // nothing) on the G-buffer (gta4_quest_gb_sysmem 16), the forward H3 / H4 + P11 + water / env reflection passes
      // (gta4_quest_dsys 13 = fwd | P11 | refl; the M1 measuring bit 2 stays off) and the HUD T6 + night lights ps16 /
      // 17 (gta4_quest_hud_sysmem 3). Recorded drive at 690 MHz: GPU -2.20 ms at night, -1.77 ms by day. An exact lever
      // (the same picture), proven on the device: ON is
      // the default, still switchable, applied at startup either way (a saved OFF boots with 0 / 0 / 0 = the cvars' own
      // defaults). The three cvars are hot. The device part is NOT: the triggers need the feature geometryShader
      // (gta4_quest_nd_gmem_flags 0x80), which nd_gmem_device.cpp ORs in at device creation when this row's SAVED value
      // is ON (SavedAtLaunch, fallback ON = a fresh install too). Turned ON in a session launched OFF the triggers
      // refuse (ref_dev, scopes stay stock) until a restart, hence the RESTART note only for that move
      // (DirectPassesRestart). Each trigger has its own GPU time trip (gta4_quest_dsys: per lane, an incomplete sum
      // never judged). The measurement tools pin the key OFF and set the configuration per arm
      // (quest/tools/m41/ghost_replay.sh MENU_DIRECT_PASSES); live cvars override the menu (launch order: FAR LAMPS).
      {"direct_passes", "DIRECT PASSES", kGraphics, {"OFF", "ON"}, 1, true,
       [](int i, bool) {
         Cvar("gta4_quest_gb_sysmem", i == 1 ? "16" : "0");
         g_direct_passes_row = i;
         ApplyDsys();  // M1AUTO-DEF: 13, or 47 with M1 AUTO ON; 0 when OFF
         Cvar("gta4_quest_hud_sysmem", i == 1 ? "3" : "0");
       },
       false, &DirectPassesRestart},
      // HUD CACHE: HUD V10 command cache (xr_hud_presenter.inc HudSplit: 18 reusable HUD command buffers instead of
      // re-recording the minimap copy + box cover every pair). HUD record 4.4-5.0 -> 0.02 ms per ready pair. The cached
      // path is not seen by captures. Hot: read by the XR thread once a second (HudTick, quest_hud.h HudCacheDecide); a
      // non-empty debug.gta4.xr_hud_split wins (the A/B runner; "1" = on, any other non-empty = off). No action at
      // startup.
      // -DEF: ON is the default, still switchable (OFF = the uncached path); a settings file without the key = ON.
      // Caveats: a cold-start build hitch of 5-15 s (the 18 entries), and the cached path is not seen by the capture
      // oracle (xr_capture_request takes the old path).
      // Key hud_cache2 (a saved "hud_cache" is the old OFF default unless the file proves an ON-default
      // build: kRenamedKeys); published as "hud_cache" as before.
      {kHudCacheKey, "HUD CACHE", kPerformance, {"OFF", "ON"}, 1, false,
       [](int i, bool) { g_published["hud_cache"] = i; }},
      // M1AUTO-DEF: M1 AUTO ON = gta4_quest_dsys 47 instead of 13 (with DIRECT PASSES ON): the game measures the
      // deferred light pass M1 both ways (Adreno Direct vs binning, live trip timestamps) and keeps the cheaper one; it
      // re-measures when the cost drifts. Exact (only the driver's tiling mode changes). ON is the default, still
      // switchable (OFF = 13 =). Hot (the recorder reads the cvar per frame; each switch restarts the chooser). Without
      // DIRECT PASSES it does nothing (dsys 0). Live cvars (gta4_quest_dsys) still win over both rows.
      {"m1_auto", "M1 AUTO", kPerformance, {"OFF", "ON"}, 1, false,
       [](int i, bool) {
         g_m1_auto_row = i;
         g_published["m1_auto"] = i;
         ApplyDsys();
       },
       false, nullptr, "direct_passes"},
      // WX0-DEF (a measured gain, ON by default behind its row): WHOLE FRAME SKIP ON = gta4_quest_n1_whole 1 (WX0): on
      // the whole-eye frame (every 32nd, debug.gta4.eye_window_refresh) S0 drops the 885 half of its T7 double write
      // (the screen shows E there) once this mailbox image's 885 had one whole write; the age bound
      // (gta4_quest_n1_whole_age_max 4) and the window / theater rules keep the dual write where 885 could be shown.
      // Exact on screen. Quest 3: whole frames -1.0 ms GPU (p99 -0.9..-1.0), regular frames +0.08 +- 0.06 (unclear),
      // delivery flat SW OFF and ON. TAA DIRECT never runs on whole-eye frames (TAIL refuses them, so its T4 hook
      // counts gate=), so its path and WX0 do not meet. Needs S0 (gta4_quest_n1 bit 1: TAIL ON or OFF both have it;
      // without S0 the latch drops it). Hot (latched with gta4_quest_n1 every frame). Applied at startup either way
      // (OFF = 0 = the cvar default); live cvars (gta4_quest_n1_whole, the wx0 runner) still win.
      {"whole_skip", "WHOLE FRAME SKIP", kPerformance, {"OFF", "ON"}, 1, false,
       [](int i, bool) {
         g_published["whole_skip"] = i;
         if (Quest3sOff(kQuest3sKeepWx0)) return;  // Q3S-PROF: WHOLE FRAME SKIP writes nothing
         Cvar("gta4_quest_n1_whole", i == 1 ? "1" : "0");
       }},
      // GPU7 F2N + F2C-DEF (a measured gain, ON by default behind its row): N1 F2 (-0.41 ms GPU by day): T4 samples the
      // HDR scene in 813 through HdrTap and T1 (813 -> 823) is not recorded (gta4_quest_n1 bit 4 + F2-K key rule + F2-E
      // exact band + the lite walk plan over the NdCmdLite records). Exact by construction (O-F2 pixel oracle +
      // controls). F2C: TAA DIRECT keeps working on F2 frames (its T4 into P, F2-E's band into P; gta4_quest_n1_f2_taa
      // 0 = the kill switch: F2 refuses TAA DIRECT).
      // ON (default) = f2_lite / f2_edge / f2_key 1, then gta4_quest_n1 7 with TAIL ON (bit 4 needs bit 2: with TAIL
      // OFF only the three F2 cvars; n1 stays 1). OFF = gta4_quest_n1 3 (TAIL ON) / 1 ONLY: the three F2 cvars stay as
      // they are (n1 is latched once per frame, f2_edge was read later at T1, so "n1 3, then edge 0" let a frame
      // latched at 7 run F2 without F2-E = HdrTap's band shown and kept in TAA history; the walk / plan / band all need
      // bit 4, so the cvars are inert while it is clear, and N1Latch now latches f2_edge / f2_band right after n1 as
      // well). A saved OFF at startup writes nothing (= wx0-def's boot exactly). All four cvars are hot (no
      // RESTART: the composite shaders are registered for HdrTap whatever the bits; the walk / pipelines start on the
      // next latched frame). Live cvars (gta4_quest_n1, the oracle / bench runners) still win.
      // Key hdr_copy_skip2 (see kRenamedKeys); published as "hdr_copy_skip" as before.
      {kHdrCopySkipKey, "HDR COPY SKIP", kPerformance, {"OFF", "ON"}, kHdrCopySkipRowDefault, false,
       [](int i, bool startup) {
         g_published["hdr_copy_skip"] = i;
         const int tail = RowOnLocked("tail", kTailRowDefault) ? 1 : 0;
         if (i == 1 && !Quest3sProfile()) {  // Q3S-PROF: no F2 cvars under the 3S profile (ApplyN1Rows: n1 as OFF)
           Cvar("gta4_quest_n1_f2_lite", "1");
           Cvar("gta4_quest_n1_f2_edge", "1");
           Cvar("gta4_quest_n1_f2_key", "1");
           ApplyN1Rows(tail, 1, startup);
         } else {
           ApplyN1Rows(tail, 0, startup);  // (only n1: see above - never edge 0 while a frame may hold bit 4)
         }
       },
       false, nullptr, "tail"},
      // A2-ROW (a measured gain, ON by default behind its row): SHADOW TAIL HOLD ON = gta4_quest_n3 6 = A1 (2, the cvar
      // default) | A2 (4): N3 A2, the night constant shadow-atlas tail hold (quest/nfg/n3_sh.inc: at night the title
      // draws no caster, so once R0 (d0 -> 13) is provably the same constant as the last recorded one, R0 is not
      // recorded and SB / R1 meet T5(b) as on a hold frame). Exact by the A2 oracle (a2n 841 / 841 EXACT, O-SB kNight;
      // quest/tools/gpu7/a2_oracle.sh). OFF = 2 (A1 only, the build default). Hot: N3Latch reads the cvar once per
      // present (n3_cvars.inc, before TholdBeforePrepare), so a frame sees one value; turned ON, A2 first records R0 to
      // build its night reference, then holds; turned OFF, the reference is dead at the next 13 write (t13_writes) and
      // the swap prediction resets (n3_last_why), so OFF -> ON never holds on a stale reference. Refused by the latch
      // (bit dropped, "n3 refused") with gta4_quest_thold 0 / nd_sh bit 1 off / a ceiling - the shipped args have
      // neither. Startup: ON writes 6; a saved OFF writes nothing (= the boot of the build before this row, an args.txt
      // n3 kept). Live cvars (gta4_quest_n3: a2_oracle, a2_price, cm1pass n-arms, CEIL_PIN) still win.
      {"shadow_hold", "SHADOW TAIL HOLD", kPerformance, {"OFF", "ON"}, kShadowHoldRowDefault, false,
       [](int i, bool startup) {
         g_published["shadow_hold"] = i;
         ApplyShadowHold(i, startup);
       }},
      // N1 TAIL (gta4_quest_n1 3 = S0 + TAIL:
      // T4 / TAA / HUD into the RGBA8 eye image, T7 not recorded; look class, -1.2 ms pair GPU in the trough under
      // the lock). ON = 3, the cvar default; OFF = 1 (S0). Startup with ON leaves the cvar alone (as SUN SHADOW AGE
      // with its default).
      // (GPU7 F2N / F2C-DEF) ON keeps F2's bit while HDR COPY SKIP (PERFORMANCE) is ON: 7 instead of 3 (ApplyN1Rows:
      // startup with ON + HDR COPY SKIP OFF still leaves the cvar alone).
      {"tail", "TAIL (N1)", kGraphics, {"OFF", "ON"}, kTailRowDefault, false,
       [](int i, bool startup) {
         ApplyN1Rows(i, RowOnLocked(kHdrCopySkipKey, kHdrCopySkipRowDefault) ? 1 : 0, startup);
       }},
      // Luminance decimation, gta4_quest_lum_every 3 = the exposure (luminance) chain runs on every 3rd frame (look
      // class: adaptation steps 3x coarser). ON = 3, the cvar default; OFF = 1. Index 1 retains the startup override.
      // Index 2 opts in to every sixth frame.
      {"lum_every", "EXPOSURE INTERVAL", kGraphics, {"EVERY FRAME", "3 FRAMES", "6 FRAMES"}, 1, false,
       [](int i, bool startup) {
         if (startup && i == 1) return;
         Cvar("gta4_quest_lum_every", i == 2 ? "6" : i == 1 ? "3" : "1");
       }},
      // Deferred light volume PS 2673E2AF61956ECD is skipped by default (it hung Turnip on Adreno 650); the Quest 3
      // system driver draws it. It costs ~0.1 ms GPU a frame.
      // OFF = skip (the cvar default "2673E2AF", kept for Turnip); ON = draw it (empty skip list), the menu default:
      // applied at startup, so a bench that needs the skip sets it in the live cvars.
      {"lamp_halo", "LAMP LIGHT VOLUMES", kGraphics, {"OFF", "ON"}, 1, false,
       [](int i, bool startup) {
         if (startup && i == 0) return;
         Cvar("gta4_native_skip_pixel_shaders", i == 1 ? "00000000" : "2673E2AF");
       }},
      // PS12 (LAMPSH; quest/lampsh/lampsh_policy.h),
      // GRAPHICS right before LAMP LIGHT VOLUMES: ON = cvar gta4_quest_lamp_dynsh 0 (today: the dynamic casters are
      // drawn into the lamp local shadow maps); OFF WHILE DOF OFF = cvar 1 (mode 1): the type-4 lamp shadow records get
      // no dynamic casters while gta4_quest_dof is false - this build has no DOF row, so that is always. The only light
      // reader of those maps on the oracle route, PS12 (LAMP LIGHT VOLUMES), adds 0 RGB while DOF is off (the c211
      // hook), so the picture did not change there; ps13 / ps15 off that route are unproven. Default =
      // quest_lampsh::kRowDefault (0 = ON); startup writes the cvar only for index 1. A set debug.gta4.lampsh ("0" too)
      // wins over the row. Mode 2 (look) is prop/cvar only.
      {quest_lampsh::kRowKey, "LAMP DYN SHADOWS", kGraphics, {"ON", "OFF WHILE DOF OFF"}, quest_lampsh::kRowDefault, false,
       [](int i, bool startup) {
         if (startup && !quest_lampsh::RowWritesAtStartup(i)) return;
         Cvar(quest_lampsh::kCvar, quest_lampsh::RowCvarValue(i));
       }},
      // BAKE city (the static night light baked: it loses its dynamics and keeps a similar overall look): BAKED NIGHT
      // LIGHT ON = the static street lamps of the streamed field set (<files>/bake_city/index.bks,
      // quest/tools/bake/bk_city.py; or the pilot's <files>/bake_field.bkf) leave the title's lamp pairs AND the N5 FAR
      // list and are lit by one field draw per eye after FAR's (gta4_quest_bake 3 = the field + its aggregated
      // specular). Works only with FAR LAMPS ON (the field draw rides on N5 live B); without a field set on the headset
      // it does nothing (the bake line says "missing"). Look class: OFF is the default and leaves the cvar alone at
      // startup.
      // The measurement tools pin the key to 0 in a pushed recording's settings (quest/tools/m41/ghost_replay.sh
      // MENU_BAKE_NIGHT) and set gta4_quest_bake per arm in the live cvars (chainBKC_price.sh).
      // STATIC LAMPS Q3: gta4_quest_bake is written from this row and STATIC LAMPS below; each passes its own value and
      // reads the other from g_values (quest/bake/lamp_static_logic.h BakeCvarValue: STATIC LAMPS ON = 11 wins, else
      // this row's 3 / 0), so OFF here no longer turns the live field off while its row says ON.
      {quest_lamp_static::kBakeNightKey, "BAKED NIGHT LIGHT", kGraphics, {"OFF", "ON"}, quest_lamp_static::kBakeNightDefault, false,
       [](int i, bool startup) {
         const int ls = RowOnLocked(quest_lamp_static::kRowKey, quest_lamp_static::kRowDefault) ? 1 : 0;
         if (startup && !quest_lamp_static::WritesAtStartup(i, ls)) return;
         Cvar(quest_lamp_static::kCvar, quest_lamp_static::BakeCvarValue(i, ls));
       }},
      // STATIC LAMPS Q3 (quest/bake/live_field.h, quest/bake/lamp_static_logic.h, the light of a static lamp needs no
      // per-lamp pass): ON = the static street lamps (ps6) leave the title's lamp pairs AND the N5 FAR list and are lit
      // by ONE field draw per eye whose cost does not depend on their number; the game builds the field itself from the
      // lamps it emits (no files; gta4_quest_bake 11 = the live source + its specular). A lamp not in the field yet
      // (new, flickering, moving, far) is drawn as before - nothing goes dark. Works only with FAR LAMPS ON. Not exact
      // (look change: softer pools of light, the cone on a wall less sharp). Quest 3S night docks: -1.05 ms GPU per
      // pair; the Quest 3 price is not measured yet. Default ON. No restart: OFF / ON act at once; only a switch of the
      // field's SOURCE (files <-> live) needs one. A set debug.gta4.lamp_static ("0" / "1", launch) wins over both rows
      // (bake_renderer.cpp BakeMode).
      {quest_lamp_static::kRowKey, "STATIC LAMPS", kPerformance, {"OFF", "ON"}, quest_lamp_static::kRowDefault, false,
       [](int i, bool startup) {
         const int bn = RowOnLocked(quest_lamp_static::kBakeNightKey, quest_lamp_static::kBakeNightDefault) ? 1 : 0;
         if (startup && !quest_lamp_static::WritesAtStartup(bn, i)) return;
         Cvar(quest_lamp_static::kCvar, quest_lamp_static::BakeCvarValue(bn, i));
       }},
      // (unify) the 3S line's own STATIC LAMPS row (kGraphics, wrote "11" / "0" itself, no RB F1) was auto-merged here
      // as a second "lamp_static" row: dropped; the Quest 3 port above (same key, index, default ON) is its superset
      // (the composed gta4_quest_bake, debug.gta4.lamp_static, RB F1).
      // -DEF (+ CXVS2 ON by default; quest/cxvs/lamp_fast_logic.h): LAMP FAST ON = (cxmark 2: the night lamp MARK draws
      // stay inside the HDR / M1 lighting scope, 5 HDR regions -> 1) + CXVS2 (the 3S profile's replacement lamp vertex
      // shaders VS2 / VS5 / VS6). Both pixel-exact on the Quest 3 by the CXO oracle (turn, x97, x98, SW ON and OFF); SW
      // OFF at turn new pairs/s 31.3 -> 35.6. ON is the default, still switchable -- the precedent of STATIC CACHE /
      // FAR LAMPS. A set debug prop wins over the row, "0" too (debug.gta4.cxmark for the earlier version,
      // debug.gta4.cxvs for CXVS2): the measurement tools keep working, but a stock arm on this build must now set "0"
      // explicitly (empty = the row = ON).
      // The part is hot: the recorder reads the row on every frame (LampFastRow below; "CXMARK switch" line). The CXVS2
      // part is launch-only: it is latched at the first lamp VS registration from the SAVED row (SavedAtLaunch, as
      // DIRECT PASSES / SPACEWARP read theirs; no race with this Init), hence RESTART (the part still applies at once).
      // Not a Cvar: the renderer plugin reads LampFastRow (one relaxed atomic load per recorded frame).
      {quest_lamp_fast::kRowKey, "LAMP FAST", kGraphics, {"OFF", "ON"}, quest_lamp_fast::kRowDefault, true,
       [](int i, bool) {
         g_published[quest_lamp_fast::kRowKey] = i;
         g_lamp_fast_row.store(i, std::memory_order_relaxed);
       }},
      // -DEF (quest/deferred/taa_direct_logic.h; NOT the prop debug.gta4.taa_direct): TAA DIRECT ON = taafuse windowed:
      // FULL TAA resolves straight into the eye buffer (T4 into a private pair P, the bands outside the eye windows
      // copied E -> P, FULL 259 writes E; no display image, no blit) = the measured taaeye arm B
      // (debug.gta4.taa_full_img 1 + cxwin 1 + taa_eye 1). Works only with TAA FULL (the players' setting; LITE / OFF
      // are not eligible) and without the host gate (PAIR DELIVERY EARLY PAIR + GATE). Not bit-exact: the visible
      // colour is rounded once more (about +-1..2 levels; the histories are equal). ON is the default, still
      // switchable. A set debug.gta4.taa_eye ("0" too) takes the row out (all three props as before); a set cxwin /
      // taa_full_img keeps its own value. Hot (nd_taa.inc reads TaaDirectRow with the TAA props every 64th frame; the
      // image class switch re-creates the FULL images: a few frames without TAA).
      {quest_taa_direct::kRowKey, "TAA DIRECT", kGraphics, {"OFF", "ON"}, quest_taa_direct::kRowDefault, false,
       [](int i, bool) {
         g_published[quest_taa_direct::kRowKey] = i;
         g_taa_direct_row.store(i, std::memory_order_relaxed);
       }},
      // PS12 (LAMPVOL K1, without K2 LAMP LIMIT; quest/ps12/ps12_k1.h, quest/n5/n5.inc
      // N5LampLever), GRAPHICS right after TAA DIRECT: ON = gta4_quest_lamp_vol 2:
      // every PS12 light volume pair (the one LAMP LIGHT VOLUMES draws; its output is zeroed while DOF is off) leaves the
      // title - mark AND contribution - through N5 live B's role skip; it does nothing with FAR LAMPS OFF (no live B,
      // the option text says so) and nothing while gta4_quest_dof is true (K1Allowed). OFF = cvar 0 (today). Default =
      // quest_ps12::kLampVolRowDefault (0 = OFF);
      // startup writes the cvar only for a non-0 index. A set debug.gta4.lampvol ("0" too) wins over the row. Hot (the walk end reads the cvar every frame).
      {quest_ps12::kLampVolRowKey, "LAMP VOLUMES: SKIP PAIR", kGraphics, {"OFF", "ON (NEEDS FAR LAMPS)"},
       quest_ps12::kLampVolRowDefault, false,
       [](int i, bool startup) {
         g_published["lamp_vol_drop"] = i;  // (3S line: published like LAMP LIMIT)
         if (startup && i == 0) return;  // (LAMPVOL: OFF at startup leaves the cvar alone)
         Cvar("gta4_quest_lamp_vol", quest_ps12::LampVolRowCvarValue(i));
       }},
      // LAMPVOL K2 (3S line, q3s-lampvol): LAMP LIMIT = at most 12 / 8 / 5 lamp pairs drawn by the title per frame
      // (gta4_quest_lamp_max; the rest - least screen share x brightness, 1.25 hysteresis - removed: a look lever).
      // Default OFF, leaves the cvar alone at startup; a set debug.gta4.lampmax wins. New key (unify: after the Quest 3
      // port's LAMP VOLUMES: SKIP PAIR row).
      {"lamp_max", "LAMP LIMIT", kGraphics, {"OFF", "12", "8", "5"}, 0, false,
       [](int i, bool startup) {
         g_published["lamp_max"] = i;
         if (startup && i == 0) return;
         static const char* v[] = {"0", "12", "8", "5"};
         Cvar("gta4_quest_lamp_max", v[i]);
       }},
      // EVERY 4TH (interval 4, the RDR1-level default and the cvars' own default, graphics_system.cpp) is the
      // menu default; before, the menu applied EVERY 2ND at startup over the cvar default, so 4 only arrived
      // through a script-left live_cvars.txt. New keys "water_refl2" / "car_refl2" (as "vrs2" / "boost2"):
      // SaveLocked writes every key on any menu change, so a stored "water_refl" / "car_refl" index 1 cannot tell
      // an explicit EVERY 2ND from the old default; the old keys are ignored.
      {"water_refl2", "WATER REFLECTION", kGraphics, {"EVERY FRAME", "EVERY 2ND", "EVERY 4TH", "OFF"}, 2, false,
       [](int i, bool) {
         Cvar("gta4_native_water_reflection_interval", i == 0 ? "1" : i == 1 ? "2" : i == 2 ? "4" : "0");
       }},
      // WATER REFL TURN v2 (quest/vr/gta4_vr_refl_turn_logic.h, quest/water/water_warp_logic.h): with WATER REFLECTION
      // EVERY 2ND / 4TH the water reflection swam with the head and snapped back.
      // WARP: on a kept frame the recorder re-projects the kept capture to the frame's rotation (two 320x180 copies + one
      // 320x180 draw). WARP+REBUILD (default): plus the v1 rebuild beyond 10 deg since the capture. REBUILD 1 DEG: v1
      // only (rebuild the water list on every frame turned > 1 deg: exact, ~5 ms while turning). RDR1 renders its
      // reflections every frame. Props: debug.gta4.water_warp 0/1, debug.gta4.water_refl_turn <deg> (win when set). New
      // key water_turn2: a saved v1 "water_turn" row (0.5 / 1 / 2 deg) is not reread as a v2 row.
      {"water_turn2", "WATER REFL TURN", kGraphics, {"OFF", "WARP", "WARP+REBUILD", "REBUILD 1 DEG"}, 2, false,
       [](int i, bool) { g_published["water_turn2"] = i; }},
      {"car_refl2", "CAR REFLECTION", kGraphics, {"EVERY FRAME", "EVERY 2ND", "EVERY 4TH", "OFF"}, 2, false,
       [](int i, bool) {
         Cvar("gta4_native_environment_reflection_interval", i == 0 ? "1" : i == 1 ? "2" : i == 2 ? "4" : "0");
       }},
      // One fixed scale (80 %), never lowered by load, a car, a camera cut or a help panel. New
      // key: the saved "draw_distance" index 5 (AUTO SW: 25-80 %) hid the docks fence and must not be read again.
      {"draw_dist", "DRAW DISTANCE", kGraphics, {"60%", "70%", "80%", "90%", "100%"}, 2, false,
       [](int i, bool) {
         static const char* v[] = {"0.60", "0.70", "0.80", "0.90", "1.00"};
         g_published["sw_distance"] = 1;  // the AppSW pacing helpers (not the distance)
         Cvar("gta4_quest_draw_distance", v[i]);
       }},
      // SMALL OBJECTS (a 16 px cull) : RDR1's row (runtime/GraphicsSettings.h:76 smallObjectsPx 16, values
      // {0,2,4,8,16,24,32}, GraphicsMenu.h "SMALL OBJECTS"). Static props / objects whose bound sphere is under N eye
      // pixels leave the title's visibility scan (eyes + water reflection) before any draw exists
      // (gta4_quest_small_cull_px; quest/smc/smc_title.inc). Peds, vehicles, the player, lit / effect entities, LOD
      // entities, weapons / time objects and dynamic objects nearer than 40 m are never culled. Default 16 like RDR1,
      // gated by the device check quest/tools/vrcheck/smc_check.sh. Applied at startup either way (a saved OFF boots
      // off); debug.gta4.small_cull_px overrides it for benches.
      {"small_objects", "SMALL OBJECTS", kGraphics, {"OFF", "2 PX", "4 PX", "8 PX", "16 PX", "24 PX", "32 PX"}, 0, false,
       [](int i, bool) {
         static const char* v[] = {"0", "2", "4", "8", "16", "24", "32"};
         Cvar("gta4_quest_small_cull_px", v[i]);
       }},
      {"traffic", "TRAFFIC", kGraphics, {"20%", "40%", "60%", "80%", "100%"}, 1, false,
       [](int i, bool) {
         static const char* v[] = {"0.2", "0.4", "0.6", "0.8", "1.0"};
         Cvar("gta4_traffic_density_scale", v[i]);
         Cvar("gta4_parked_car_density_scale", v[i]);
       }},
      {"peds", "PEDESTRIANS", kGraphics, {"20%", "40%", "60%", "80%", "100%"}, 1, false,
       [](int i, bool) {
         static const char* v[] = {"0.2", "0.4", "0.6", "0.8", "1.0"};
         Cvar("gta4_ped_density_scale", v[i]);
         Cvar("gta4_scenario_ped_density_scale", v[i]);
       }},
      // TRAFFIC DIRECTOR (quest/traffic; keeps the streets filled within the frame budget): the TRAFFIC row's car count
      // stays the budget, with a floor of 6 cars (never above the game's own count at 100 %); spawns are aimed into the
      // player's travel / look wedge while it is short of cars and cars nobody has seen for 3 s go back to the budget
      // early (the game's own removal routine). OFF = the game's population as before. Applied live.
      // unify-1220: the default depends on the device (q3s_profile_table.h kDevice): ON on a Quest 3S, OFF elsewhere.
      //  Startup writes the cvar either way (0 = the cvar's own default).
      {"traffic_dir", "TRAFFIC DIRECTOR", kGraphics, {"OFF", "ON"}, 0, false,
       [](int i, bool) { Cvar("gta4_quest_traffic_director", i ? "7" : "0"); }},
      // The director's floor: ambient cars kept alive around the player where the TRAFFIC row alone leaves fewer (never
      // above the game's own count at 100%). Quest 3S, Broker at night: 2 cars without it, the row's count with it.
      {"traffic_floor", "TRAFFIC MINIMUM", kGraphics, {"4 CARS", "6 CARS", "8 CARS", "10 CARS"}, 1, false,
       [](int i, bool) {
         static const char* v[] = {"4", "6", "8", "10"};
         Cvar("gta4_quest_traffic_floor", v[i]);
       }},
      {"aniso", "TEXTURE FILTER", kGraphics, {"4X", "8X", "16X"}, 2, false,
       [](int i, bool) { Cvar("gta4_anisotropic_filtering", i == 0 ? "4x" : i == 1 ? "8x" : "16x"); }},
      // SDC (ON by default and switchable): the static object cache's working configuration -- G-buffer records of
      // static geometry drawn from retained items (gta4_quest_c 58372 + gta4_quest_c_rc 225 + gta4_quest_sdc
      // 4182016; -4..-6 ms of CPU a frame on the Quest 3, the picture pixel-checked equal). ON is the default; OFF =
      // the path before it (33796 / 0 / 0, the cvars' own defaults). Applied live, either way in an order whose
      // every intermediate mix is a configuration that ran on its own. The measurement tools pin the key OFF and set
      // the configuration per arm (quest/tools/m41/ghost_replay.sh).
      {"static_cache", "STATIC CACHE", kGraphics, {"OFF", "ON"}, 1, false,
       [](int i, bool) {
         if (i) {
           Cvar("gta4_quest_c", "58372");
           Cvar("gta4_quest_c_rc", "225");
           Cvar("gta4_quest_sdc", "4182016");
         } else {
           Cvar("gta4_quest_sdc", "0");
           Cvar("gta4_quest_c_rc", "0");
           Cvar("gta4_quest_c", "33796");
         }
       }},
      // Q3S PROFILE (quest/q3sprof): the built-in Quest 3S configuration = the measured lap's launch properties
      // (q3s_profile_table.h kProps, handed out by q3s_prop_get while the system property itself is empty), its live
      // cvar and its SPACEWARP / TAA row defaults. ON is the default on a Quest 3S (ro.product.device panther) and,
      // since q3prof-def-1220 on a Quest 3 (eureka) too - there only the PROPERTY PART (kProps + the kHeld rows that
      // show them; no kCvars, no kRows: the Quest 3 SPACEWARP / TAA / cvar defaults stay); a saved OFF stays OFF. Every
      // other device never takes the table and does not show the row (Pages below). The decision is taken ONCE per
      // process, at its first property read, from the
      // SAVED row (q3s_prop.cpp reads vr_settings.txt itself, long before Init), hence RESTART: the row says what is in
      // force in this launch (" - ACTIVE" / " - NOT ACTIVE" / " - PROP" when debug.gta4.q3s_profile 0 / 2 decided).
      // No cvar, no action at startup.
      {q3s_profile::kRowKey, "3S PROFILE", kPerformance, {"OFF", "ON"}, q3s_profile::kRowDefault, true,
       [](int i, bool) { g_published[q3s_profile::kRowKey] = i; }},
      // AUTO = no levels on the wall charger (BOOST there ran into Horizon 2.10 thermal mitigation, 45/90 Hz),
      // level 7 on battery stepped down by the CPU temperature (quest/tools/gta4_boost.sh). New key "boost2" so
      // the new default replaces the stored LEVEL 7 of the old "boost".
      {"boost2", "GPU/CPU BOOST", kGraphics, {"AUTO", "OFF", "LEVEL 6", "LEVEL 7"}, 0, false,
       [](int i, bool) { WriteBoost(i == 0 ? -1 : i == 1 ? 0 : i == 2 ? 6 : 7); }},
      {"fps", "FPS COUNTER", kPerformance, {"OFF", "ON"}, 0, false,
       [](int i, bool) { g_published["fps"] = i; }},
      // (quest_sys_pause.h): the game stands still while a Quest system window is over it (session not FOCUSED).
      {"sys_pause", "PAUSE ON SYSTEM MENU", kPerformance, {"OFF", "ON"}, 1, false,
       [](int i, bool) { g_published["sys_pause"] = i; }},
      {"view", "VIEW", kWorld, {"THIRD PERSON", "FIRST PERSON"}, 1, false,
       [](int i, bool) { g_published["view"] = i; }},
      {"move_dir", "MOVE DIRECTION", kWorld, {"CAMERA", "HEAD"}, 1, false,
       [](int i, bool) { g_published["move_dir"] = i; }},
      {"body_turn", "BODY TURN", kWorld, {"GAME", "FAST"}, 1, false,
       [](int i, bool) { g_published["body_turn"] = i; }},
      {"turn", "TURN (RIGHT STICK)", kWorld, {"SNAP 30", "SNAP 45", "SMOOTH"}, 0, false,
       [](int i, bool) { g_published["turn"] = i; }},
      // VR parity C5 (quest/vr/gta4_vr_turn_logic.h). The ONE place of these defaults (index after the options): TURN
      // MODEL OLD = the turn unchanged; RDR1 = RDR1 VR's smooth turn (GameXr.cpp:4106-4123: dead zone 0.15
      // renormalised, dt <= 50 ms, TURN SPEED) and snap (SnapTurn.h: neutral stick after a context change). TURN SPEED
      // = the RDR1 smooth rate (RDR1 debug.rdrvr.vr.turn.speed 30..360, default 150; RDR1 has no row), used by TURN
      // MODEL RDR1 only. TURN IN CAR ON = the right stick X turns the view on the car's locked basis (RDR1 turns on the
      // horse too) instead of the game's look. debug.gta4.vr_turn_model / vr_turn_speed / vr_turn_car win when set.
      {"turn_model", "TURN MODEL", kWorld, {"OLD", "RDR1"}, 1, false,
       [](int i, bool) { g_published["turn_model"] = i; }},
      {"turn_speed", "TURN SPEED", kWorld,
       {"30 DEG/S", "60 DEG/S", "90 DEG/S", "120 DEG/S", "150 DEG/S", "180 DEG/S", "240 DEG/S", "300 DEG/S",
        "360 DEG/S"},
       4, false,
       [](int i, bool) {
         static const int v[] = {30, 60, 90, 120, 150, 180, 240, 300, 360};  // = gta4_vr_turn::kSpeedTable
         g_published["turn_speed"] = v[std::clamp(i, 0, 8)];
       }},
      {"turn_car", "TURN IN CAR", kWorld, {"OFF", "ON"}, 0, false,
       [](int i, bool) { g_published["turn_car"] = i; }},
      {"hide_head", "HIDE HEAD", kWorld, {"OFF", "ON"}, 1, false,
       [](int i, bool) { g_published["hide_head"] = i; }},
      // HEAD-HIDE FULL: where the head is collapsed. OLD = HideHead on the skeleton after its update; MATRIX SET = in
      // the player's matrix-set build sub_828CB038 (RDR1 hook C site), after every writer.
      {"head_hide_path", "HEAD HIDE PATH", kWorld, {"OLD", "MATRIX SET"}, 1, false,
       [](int i, bool) { g_published["head_hide_path"] = i; }},
      // quest/vr/gta4_vr_head_hide.cpp: Defaults = the previous behaviour (the one place).
      // HEAD SHADOW ON (needs HEAD HIDE PATH = MATRIX SET): the head collapsed only in the eye draws, whole in the sun
      // shadow / reflections / mirror (RDR1 HEAD SHADOW). debug.gta4.head_shadow 0 / 1, when set, wins.
      {"head_shadow", "HEAD SHADOW", kWorld, {"OFF", "ON"}, 1, false,
       [](int i, bool) { g_published["head_shadow"] = i; }},
      // HEAD SHOW RDR1: RDR1's distance rule always on (head shown when the eye is > 40 cm from it for 100 ms, hidden
      // under 28 cm; off in vehicles); KNOCK-DOWN ONLY = only the KNOCK-DOWN VIEW episode shows it (today).
      // debug.gta4.vr_head_show 0 / 1, when set, wins.
      {"head_show", "HEAD SHOW", kWorld, {"KNOCK-DOWN ONLY", "RDR1"}, 1, false,
       [](int i, bool) { g_published["head_show"] = i; }},
      // EYE (quest/vr/gta4_vr_body_eye_logic.h; RDR1 VrSettings.h:79 CAMERA, default BODY): BODY = the on-foot eye on
      // the ped + a calibrated eye height (no head bob / idle sway), the head lock moves the body under it; HEAD = the
      // animated head bone (before). Hot, no restart. debug.gta4.vr_camera_mode 0 / 1 wins.
      {"camera_mode", "CAMERA", kWorld, {"BODY", "HEAD"}, 0, false,
       [](int i, bool) { g_published["camera_mode"] = i; }},
      // DIP (quest/vr/gta4_vr_body_dip_logic.h; RDR1 VrBody.h ride steady, default ON): with CAMERA BODY the head lock
      // also lifts / lowers the whole body so the head joint stays at the eye's steady height (the walk start / stop /
      // walk-back clips no longer drop the hidden-head neck away from the eye; the feet take the dip, <= 15 cm). OFF =
      // the clip's own height. Hot. debug.gta4.vr_body_dip 0 / 1 wins.
      {"body_dip", "BODY UNDER EYE", kWorld, {"OFF", "ON"}, 1, false,
       [](int i, bool) { g_published["body_dip"] = i; }},
      // CAR-CAMERA: 2 = LOCKED + TILT, the view takes the car's full basis (SA FULL TILT, VrCamera.cpp:4071-4087;
      // default stays LEVEL as in SA); stored indices 0 / 1 unchanged. debug.gta4.vr_car_tilt 0 / 1, when set, forces
      // level / tilt.
      {"car_view", "CAR VIEW", kWorld, {"LOCKED TO CAR", "GAME CAMERA", "LOCKED + TILT"}, 0, false,
       [](int i, bool) { g_published["car_view"] = i; }},
      // The layer of a repeated pair is turned by the camera's own yaw (car, smooth stick) since its render, so the
      // far world does not double; the cabin / HUD take the error instead. Read by the XR thread (YawfixTick);
      // debug.gta4.xr_yawfix 0..3, when set, overrides.
      {"turn_reproj", "TURN REPROJECTION", kWorld, {"OFF", "WORLD STABLE", "HALF"}, 0, false,
       [](int i, bool) { g_published["turn_reproj"] = i; }},
      // BODY-SCALE (SA RequestRecenter): A re-latches the 6DoF lean reference at the headset's current position and
      // re-opens the car seat capture (the same path as the Oculus recenter's reference-space change). An action: not
      // saved.
      {"recenter", "RECENTER", kWorld, {"A: NOW"}, 0, false, [](int, bool) {}, true},
      {"body_follow", "BODY FOLLOWS HEAD", kWorld, {"OFF", "ON"}, 1, false,
       [](int i, bool) { g_published["body_follow"] = i; }},
      // P2 (quest/vr/gta4_vr_loco.cpp; debug.gta4.vr_loco / vr_loco_speed win when set): GAME = the game's own
      // on-foot movement (vr_loco 0), FREE = our heading and XY velocity (vr_loco 2). Default FREE (instant start /
      // stop, gait-matched speed, as in RDR1).
      // VR parity C5 (A3): FREE RDR1 = FREE with RDR1 VR's stick (vr/VrLocomotion.h:132-139: dead zone 0.15
      // renormalised, walk 0.5 -> 1.6 m/s up to 0.65, run band 1.6 -> 3.6 m/s, no ramp) and the stick's run band asks
      // the game for its run (pad A held, RunHold) so the run animation plays (feet: the game's own speed wins when
      // faster, gta4_vr_loco_logic.h Rdr1Gait); vr_loco 3. Default stays FREE (index 1).
      {"loco", "LOCOMOTION", kWorld, {"GAME", "FREE", "FREE RDR1"}, 2, false,
       [](int i, bool) { g_published["loco"] = i == 2 ? 3 : i == 1 ? 2 : 0; }},
      {"move_speed", "MOVE SPEED", kWorld, {"80%", "100%", "120%", "150%"}, 1, false,
       [](int i, bool) {
         static const int v[] = {80, 100, 120, 150};
         g_published["move_speed"] = v[i];
       }},
      // (quest/vr/gta4_vr_swim.cpp; the row and default of the San Andreas VR port): arm strokes swim.
      {"swim_strokes", "SWIM STROKES", kWorld, {"OFF", "ON"}, 1, false,
       [](int i, bool) { g_published["swim_strokes"] = i; }},
      // (gta4_vr_dive_logic.h; San Andreas' rules): still hands sink, moving arms carry, strokes dive along the gaze.
      // OFF = the game's water: always at the surface. Needs SWIM STROKES.
      {"diving", "DIVING", kWorld, {"OFF", "ON"}, 1, false, [](int i, bool) { g_published["diving"] = i; }, false, nullptr,
       "swim_strokes"},
      // (quest/vr/gta4_vr_climb.cpp): a squeeze at an edge / a ladder holds it; pulling down climbs.
      {"climb_hand", "CLIMB BY HAND", kWorld, {"OFF", "ON"}, 1, false, [](int i, bool) { g_published["climb_hand"] = i; }},
      {"vr_hands", "VR HANDS", kWorld, {"OFF", "ON FOOT", "ALWAYS"}, 1, false,
       [](int i, bool) { g_published["vr_hands"] = i; }},
      // RDR1 = RDR1 VR's arm / hand / finger IK on foot (fist and pointing from grip / trigger). Index 0 here is the
      // ONLY default. debug.gta4.vr_arm_rdr, when set, wins.
      {"arm_ik", "ARM IK", kWorld, {"CLASSIC", "RDR1"}, 1, false, [](int i, bool) { g_published["arm_ik"] = i; }},
      // IK4 hook B (quest/vr/gta4_vr_aim_arm_menu.h, owner rule: a switchable row first, default = today). GAME (the
      // ONLY default) = nothing new runs. HAND = the re-assert at P that put the game hand on ours while aiming
      // (debug.gta4.vr_arm_hookb 4, _how 0 re-solve, _when 2, vr_arm_wfollow 3); HAND RIGID = the same with _how 1.
      // Only with the RDR1 arm IK on (ARM IK RDR1 or debug.gta4.vr_arm_rdr 1); the row then shows "(NEEDS ARM IK RDR1)"
      // when ARM IK reads CLASSIC here. Hot: read every 500 ms by ReadArmRdrSettings (gta4_vr_arm_rdr.inc), no restart.
      // Any of those four props set wins (all four).
      {"aim_arm", "AIM ARM", kWorld, {"GAME", "HAND", "HAND RIGID"}, 1, false,
       [](int i, bool) { g_published["aim_arm"] = i; }, false, nullptr, "arm_ik"},
      // quest/vr/gta4_vr_weapon.cpp: RDR1 = RDR1 VR's shot: from the muzzle of the weapon in the hand along its barrel
      // (not the game camera), and with ARM IK RDR1 the gun leads, the hand follows (step 6 + AIM ARM HAND). GAME (the
      // ONLY default) = today. debug.gta4.vr_weapon_aim wins.
      {"weapon_aim", "WEAPON AIM", kWorld, {"GAME", "RDR1"}, 1, false,
       [](int i, bool) { g_published["weapon_aim"] = i; }},
      // WPN FIRE (quest/vr/gta4_vr_fire_logic.h): FIRE AIM HELD = RDR1 VR's force aim (VrHolsters.h:273-274, default
      // Held): while a firearm is in a VR hand (WEAPON AIM RDR1, on foot, first person) the game's forced-aim bit
      // (SET_PLAYER_FORCED_AIM) is held: the gun is up and the trigger fires at once. TRIGGER = only from a trigger
      // press for 1.5 s (RDR1 Trigger). OFF = the game's raise before the first shot. debug.gta4.vr_fire_aim 0/1/2,
      // when set, wins.
      {"fire_aim", "FIRE AIM", kWorld, {"OFF", "HELD", "TRIGGER"}, 1, false,
       [](int i, bool) { g_published["fire_aim"] = i; }},
      // WPN FIRE: SEMI-AUTO ON = one shot per trigger press for the pistols, shotguns, snipers and the RPG (RDR1: holding
      // never repeats); micro SMG / SMG / AK-47 / M4 keep firing while held. OFF = the game's rule (held = repeats).
      // debug.gta4.vr_fire_semi 0/1, when set, wins.
      {"semi_auto", "SEMI-AUTO", kWorld, {"OFF", "ON"}, 1, false, [](int i, bool) { g_published["semi_auto"] = i; }},
      // Vr-scope (quest/xr/xr_scope_presenter.inc): the RDR1 VR sniper scope lens on a sniper rifle in a VR hand
      // (WEAPON AIM RDR1, on foot, first person): the magnified view along the barrel in the eyepiece; the game's
      // full-screen scope (LT) is off meanwhile. SCOPE ZOOM = RDR1 ZOOM (base 4.0X, VrMenuPages.h:526); FULL ZOOM =
      // RDR1 FULL ZOOM (VrSettings.h:204 default ON: the eye close behind the eyepiece sees the zoomed picture over a
      // wide disc, black around it); FULL ZOOM DIST = how far behind the eyepiece that starts (VrSettings.h:211 default
      // 12 CM). FORWARD / UP / RIGHT / SIZE = RDR1's SCOPE LENS page (VrMenuPages.h:512-546): the eyepiece from the
      // controller grip along / above / right of the barrel, its radius. Read once a second by the XR thread
      // (ScopeTick); debug.gta4.vr_scope_* props, when set, win.
      {"scope_zoom", "SCOPE ZOOM", kWorld, {"2X", "3X", "4X", "5X", "6X", "8X", "10X"}, 2, false,
       [](int i, bool) { g_published["scope_zoom"] = i; }},
      {"scope_full", "SCOPE FULL ZOOM", kWorld, {"OFF", "ON"}, 1, false,
       [](int i, bool) { g_published["scope_full"] = i; }},
      {"scope_full_dist", "FULL ZOOM DIST", kWorld,
       {"6 CM", "8 CM", "10 CM", "12 CM", "14 CM", "16 CM", "18 CM", "20 CM"}, 3, false,
       [](int i, bool) { g_published["scope_full_dist"] = i; }},
      {"scope_fwd", "SCOPE FORWARD", kWorld, ScopeStepOptions(g_scope_fwd_labels, 33, -80, 5, true, true), 5, false,
       [](int i, bool) { g_published["scope_fwd"] = i; }},
      {"scope_up", "SCOPE UP", kWorld, ScopeStepOptions(g_scope_up_labels, 49, 0, 5, true, false), 32, false,
       [](int i, bool) { g_published["scope_up"] = i; }},
      {"scope_right", "SCOPE RIGHT", kWorld, ScopeStepOptions(g_scope_right_labels, 21, -50, 5, true, true), 6, false,
       [](int i, bool) { g_published["scope_right"] = i; }},
      {"scope_size", "SCOPE SIZE", kWorld, ScopeStepOptions(g_scope_size_labels, 12, 8, 2, false, false), 5, false,
       [](int i, bool) { g_published["scope_size"] = i; }},
      // WPN P1 (quest/vr/gta4_vr_holsters.cpp): HOLSTERS ON = RDR1 VR's body holsters (VrSettings.h:85 default ON):
      // squeeze a grip at a socket around the body to draw that weapon (sidearm right hip, SMG left hip, knife / bat
      // left chest, grenades chest, rifle / shotgun / sniper / RPG behind the shoulders), the game's own weapon
      // switching blocked, on-foot grips never LB / RB. WEAPON GRIP HOLD (VrSettings.h:86 default HOLD) = opening the
      // hand puts the weapon away; TOGGLE = it stays until its socket is squeezed again. debug.gta4.vr_holsters 0/1 and
      // debug.gta4.vr_holsters_grip 0/1, when set, win.
      {"holsters", "HOLSTERS", kWorld, {"OFF", "ON"}, 1, false, [](int i, bool) { g_published["holsters"] = i; }},
      {"weapon_grip", "WEAPON GRIP", kWorld, {"HOLD", "TOGGLE"}, 0, false,
       [](int i, bool) { g_published["weapon_grip"] = i; }},
      // WPN P2: DUAL WIELD ON (RDR1 VrSettings.h:101 default ON) = the other hand takes the held weapon by squeezing at it
      // (hand-to-hand transfer, RDR1 VrHolsters.h:1646-1669). Either hand draws from the holsters regardless.
      // debug.gta4.vr_holsters_dual 0/1, when set, wins.
      {"dual_wield", "DUAL WIELD", kWorld, {"OFF", "ON"}, 1, false, [](int i, bool) { g_published["dual_wield"] = i; }},
      // WPN P4: TWO HAND AIM ON (RDR1 VrSettings.h:88 default ON) = the port of RDR1's foregrip (VrHolsters.h:158,
      // 1576-1582, 1727-1729, 1856-1857, 1964-1975): the free left hand squeezed 25..60 cm along the barrel of a
      // two-handed weapon in the right hand holds it there and turns the barrel (90 deg arc). Was prop-only (vr_arm_2h
      // / _2h_aim, default 0). debug.gta4.vr_arm_2h / debug.gta4.vr_arm_2h_aim, when set, win (each its own part).
      {"two_hand", "TWO HAND AIM", kWorld, {"OFF", "ON"}, 1, false, [](int i, bool) { g_published["two_hand"] = i; }},
      // WPN P3: THROW WEAPON ON (RDR1 VrSettings.h:113 default ON) = a pistol released from a fast hand flies (RDR1 VrThrow.h:
      // gravity 0.6 g, bounce, rest on the ground) and either hand catches it (closing at it, or already closed when it
      // arrives; magnet 0.55 m); not caught = into its holster. debug.gta4.vr_holsters_toss 0/1, when set, wins.
      {"throw_weapon", "THROW WEAPON", kWorld, {"OFF", "ON"}, 1, false,
       [](int i, bool) { g_published["throw_weapon"] = i; }},
      // HOLSTERS page: one row per body place, the value = the weapon class there or AUTO (quest/vr/gta4_vr_holsters_layout.h).
      // The five rows are published together as "holster_layout" (gta4_vr_holsters.cpp, within a second, no restart).
      {"hol5_right_hip", "RIGHT HIP", kWorld, HolsterOptions(), hl::kAutoOption, false, [](int, bool) {}},
      {"hol5_left_hip", "LEFT HIP", kWorld, HolsterOptions(), hl::kAutoOption, false, [](int, bool) {}},
      {"hol5_left_chest", "LEFT CHEST", kWorld, HolsterOptions(), hl::kAutoOption, false, [](int, bool) {}},
      {"hol5_left_back", "LEFT BACK", kWorld, HolsterOptions(), hl::kAutoOption, false, [](int, bool) {}},
      {"hol5_right_back", "RIGHT BACK", kWorld, HolsterOptions(), hl::kAutoOption, false, [](int, bool) {}},
      // the closeDraw pockets and the reach behind the shoulders, x1 / x1.25 / x1.5 (gta4_vr_holsters.cpp, within a second)
      {"holst_size", "HOLSTER SIZE", kWorld, {"NORMAL", "LARGE", "VERY LARGE"}, 0, false,
       [](int i, bool) { g_published["holst_size"] = i; }},
      {"cal_live", "START LIVE CALIBRATION", kWorld, {"PRESS A"}, 0, false, [](int, bool) {}, true},
      {"cal_x", wc::kRows[0].label, kWorld, wc::Options(0), wc::kRows[0].half, false, [](int, bool) {}},
      {"cal_y", wc::kRows[1].label, kWorld, wc::Options(1), wc::kRows[1].half, false, [](int, bool) {}},
      {"cal_z", wc::kRows[2].label, kWorld, wc::Options(2), wc::kRows[2].half, false, [](int, bool) {}},
      {"cal_pitch", wc::kRows[3].label, kWorld, wc::Options(3), wc::kRows[3].half, false, [](int, bool) {}},
      {"cal_yaw", wc::kRows[4].label, kWorld, wc::Options(4), wc::kRows[4].half, false, [](int, bool) {}},
      {"cal_roll", wc::kRows[5].label, kWorld, wc::Options(5), wc::kRows[5].half, false, [](int, bool) {}},
      {"cal_reset", "RESET THIS WEAPON", kWorld, {"PRESS A"}, 0, false, [](int, bool) {}, true},
      {"cal_reset_all", "RESET ALL WEAPONS + SCOPE", kWorld, {"PRESS A TWICE"}, 0, false, [](int, bool) {}, true},
      {"holst_reset", "RESET TO DEFAULT", kWorld, {"PRESS A"}, 0, false, [](int, bool) {}, true},
      // WHEEL = grab the car's steering wheel with the Touch grips and turn it (only while a hand holds the rim;
      // otherwise the stick steers as before). debug.gta4.vr_drive, when set, wins.
      {"bike_gas", "BIKE THROTTLE", kWorld, {"TRIGGER", "TWIST OR TRIGGER"}, 0, false,
       [](int i, bool) { g_published["bike_gas"] = i; }},
      {"vr_drive", "VR DRIVE", kWorld, {"OFF", "WHEEL"}, 1, false,
       [](int i, bool) { g_published["vr_drive"] = i; }},
      // C1: FREE = the driver's free hands follow the controllers and go onto the rim only when they grip it (clip_gate
      // 0); CLIP GATE = the rule (a free hand is handed to the steer clip when the animated hand leaves the wheel).
      // debug.gta4.vr_drive_clip_gate, when set, wins.
      {"car_hands", "CAR HANDS", kWorld, {"FREE", "CLIP GATE"}, 0, false,
       [](int i, bool) { g_published["car_hands"] = i; }},
      // defaults OFF here = the only default: CAR BODY RIGID holds the driver's spine in the vehicle frame (RDR1 seat
      // hold, follow 0; + HIPS adds the RDR1 hip shift); KNOCK-DOWN VIEW moves the eye off the head while ragdolled
      // (RDR1 BODY filter + head show; BEHIND = + RDR1's third-person offset).
      // C4: + FOLLOW = RDR1's follow 1 (the held torso twists toward the HMD heading and leans the head joint under the
      // eye: VrSeat.h); indices 0..2 unchanged. debug.gta4.vr_car_rigid 0..4 / vr_car_follow 0..1 win.
      {"car_rigid", "CAR BODY RIGID", kWorld, {"OFF", "SPINE", "SPINE + HIPS", "SPINE + FOLLOW", "SPINE + HIPS + FOLLOW"},
       3, false, [](int i, bool) { g_published["car_rigid"] = i; }},
      {"knock_view", "KNOCK-DOWN VIEW", kWorld, {"OFF", "RDR", "BEHIND"}, 1, false,
       [](int i, bool) { g_published["knock_view"] = i; }},
      // VR ACTIONS (RDR1 port) - (quest/vr/gta4_vr_actions.cpp). The ONE place of these defaults (index after the
      // options). CONTROLS RDR1 = Touch A jump, L3 click sprint toggle (no tapping), R3 crouch, X tap phone / hold
      // next weapon, L3+R3 hold recenter; AUTO COVER OFF = the cover button never starts cover (RDR1 AUTO COVER OFF).
      // debug.gta4.vr_controls / vr_cover_block win when set.
      {"vr_controls", "CONTROLS", kWorld, {"GAME", "RDR1"}, 1, false,
       [](int i, bool) { g_published["vr_controls"] = i; }},
      {"auto_cover", "AUTO COVER", kWorld, {"NATIVE", "OFF"}, 1, false,
       [](int i, bool) { g_published["auto_cover"] = i; }},
      // quest/vr/gta4_vr_hands.cpp: PHYSICAL HANDS RDR1 = RDR1 VR's fist strikes / slaps / shoves on nearby peds, side
      // windows broken by a fast hand, small props kicked. OFF (the ONLY default) = nothing runs. debug.gta4.vr_hands
      // 0/1, when set, wins.
      {"phys_hands", "PHYSICAL HANDS", kWorld, {"OFF", "RDR1"}, 1, false,
       [](int i, bool) { g_published["phys_hands"] = i; }},
      // HCAR (gta4_vr_hands.cpp): RDR1 hands vs cars, all ON like RDR1 (switchable). HAND STOP: the drawn free hand
      // stops on the car body (oriented hull from the model box) and, with
      // + PEDS, on ped bodies (RDR1 visualPlane / pushOut). CAR PUSH: a hand driven into a car pushes it
      // (APPLY_FORCE_TO_CAR, RDR1 2 kg hand). CAR DOORS: a squeeze at a door handle opens / swings / shuts the door.
      // debug.gta4.vr_hand_stop / vr_car_push / vr_car_doors, when set, win. All need PHYSICAL HANDS RDR1.
      {"hand_stop", "HAND STOP", kWorld, {"OFF", "CARS", "CARS + PEDS"}, 2, false,
       [](int i, bool) { g_published["hand_stop"] = i; }, false, nullptr, "phys_hands"},
      {"car_push", "CAR PUSH", kWorld, {"OFF", "RDR1"}, 1, false,
       [](int i, bool) { g_published["car_push"] = i; }, false, nullptr, "phys_hands"},
      {"car_doors", "CAR DOORS", kWorld, {"OFF", "HANDLE"}, 1, false,
       [](int i, bool) { g_published["car_doors"] = i; }, false, nullptr, "phys_hands"},
      // MELEE WEAPONS (quest/vr/gta4_vr_melee_weapon_logic.h): PHYSICS (default) = the bat / cue / knife in the hand hits peds
      // and cars itself when swung; GAME = a swing presses the game's own melee attack. debug.gta4.vr_melee_game 0 / 1, when
      // set, wins. Needs PHYSICAL HANDS RDR1. (New key: the saved GAME of the old row is not taken over.)
      {"hand_melee2", "MELEE WEAPONS", kWorld, {"GAME", "PHYSICS"}, 1, false,
       [](int i, bool) { g_published["hand_melee2"] = i; }, false, nullptr, "phys_hands"},
      // VR-FIXW P.5 (quest_hud_inset.h): the HUD composition as RDR1 VR's HEAD HUD (VrSettings.h:163 HUD SIZE SMALL 40
      // / MEDIUM 50 / LARGE 62 deg, VrHud.cpp:33 10 deg below the eyes): a 16:9 box WIDTH deg wide, its centre DOWN deg
      // below / RIGHT deg right of the view axis, fit inside what both eyes
      // see. New keys: the old hud_scale / hud_x / hud_y (fractions of the frame) put the top row at +42 deg up.
      // debug.gta4.vr_hud_inset ("old" / "<width>,<down>[,<right>]"), when set, wins (quest_menu.cpp HudRect).
      {"hud_size2", "HUD SIZE", kWorld, Opts(quest_hud_inset::SizeNames(), quest_hud_inset::kSizeCount),
       quest_hud_inset::kSizeDefault, false,
       [](int i, bool) { g_hud_width_deg.store(quest_hud_inset::SizeDeg(i), std::memory_order_relaxed); }},
      {"hud_x2", "HUD LEFT/RIGHT", kWorld, Opts(quest_hud_inset::XNames(), quest_hud_inset::kXCount),
       quest_hud_inset::kXDefault, false,
       [](int i, bool) { g_hud_right_deg.store(quest_hud_inset::XDeg(i), std::memory_order_relaxed); }},
      {"hud_y2", "HUD UP/DOWN", kWorld, Opts(quest_hud_inset::YNames(), quest_hud_inset::kYCount),
       quest_hud_inset::kYDefault, false,
       [](int i, bool) { g_hud_down_deg.store(quest_hud_inset::DownDeg(i), std::memory_order_relaxed); }},
      // quest/xr/quest_hud.h: RDR1 = the minimap on the left wrist (in a vehicle: beside the wheel) and the ammo on
      // the gun, as RDR1 VR. CLASSIC (index 0, the ONLY default) = today's HUD. debug.gta4.vr_hud 0 / 1, when set,
      // wins.
      {"hud_mode", "HUD MODE", kWorld, {"CLASSIC", "RDR1"}, 1, false,
       [](int i, bool) { g_published["hud_mode"] = i; }},
      // HUD-HELP 1219 (quest/xr/quest_hud.h "HUD-HELP 1219"; only the help messages and the map stay on the HUD, ammo
      // is on the gun). All need HUD MODE RDR1, all hot (xr_hud_presenter.inc HudTick reads them every second). HUD
      // ELEMENTS HELP ONLY (the default): wanted stars, cash, ammo, weapon icon, area / street / vehicle names, clock
      // and the phone message box / icons are not drawn (radar, help, subtitles, big messages, mission counters, aim
      // widgets stay). HELP TEXT PANEL (default): the help box at native size on a stable panel (RDR1 head panel
      // follow, centred). SUBTITLES PANEL: the subtitles on a panel below it (IN VIEW = today, the default: not yet
      // proven on a device). debug.gta4.vr_hud_elements / vr_hud_help_panel / vr_hud_sub_panel 0 / 1, when set, win.
      {"hud_elements", "HUD ELEMENTS", kWorld, {"ALL", "HELP ONLY"}, 1, false,
       [](int i, bool) { g_published["hud_elements"] = i; }, false, nullptr, "hud_mode"},
      {"help_panel", "HELP TEXT", kWorld, {"IN VIEW", "PANEL"}, 1, false,
       [](int i, bool) { g_published["help_panel"] = i; }, false, nullptr, "hud_mode"},
      // HELP CALIBRATION (quest_hud.h): instead of HELP POSITION (RenamedKeys drops a saved help_pos once). Live; while
      // one of these rows is selected a sample panel stands at the calibrated place (HelpCalibrating).
      {"help_y", "HELP UP/DOWN", kWorld, Opts(quest_hud::HelpYNames(), quest_hud::kHelpYCount), quest_hud::kHelpYDefault,
       false, [](int i, bool) { g_published["help_y"] = i; }, false, nullptr, "hud_mode"},
      {"help_x", "HELP LEFT/RIGHT", kWorld, Opts(quest_hud::HelpXNames(), quest_hud::kHelpXCount),
       quest_hud::kHelpXDefault, false, [](int i, bool) { g_published["help_x"] = i; }, false, nullptr, "hud_mode"},
      {"help_size", "HELP SIZE", kWorld, Opts(quest_hud::HelpSizeNames(), quest_hud::kHelpSizeCount),
       quest_hud::kHelpSizeDefault, false, [](int i, bool) { g_published["help_size"] = i; }, false, nullptr, "hud_mode"},
      {"help_dist", "HELP DISTANCE", kWorld, Opts(quest_hud::HelpDistNames(), quest_hud::kHelpDistCount),
       quest_hud::kHelpDistDefault, false, [](int i, bool) { g_published["help_dist"] = i; }, false, nullptr, "hud_mode"},
      {"help_reset", "HELP RESET", kWorld, {"A: DEFAULTS"}, 0, false, [](int, bool) {}, true},
      {"sub_panel", "SUBTITLES", kWorld, {"IN VIEW", "PANEL"}, 0, false,
       [](int i, bool) { g_published["sub_panel"] = i; }, false, nullptr, "hud_mode"},
      // VR-HUD2 B: where the HUD MODE RDR1 minimap stands. HEAD (index 0, the default = RDR1 VR's default HUD mode,
      // VrSettings.h:162): the radar square of RDR1's head panel, 1.4 m out, 10 deg down, lazy yaw follow, transparent
      // corners. HAND: the C7 wrist / beside-the-wheel quads. debug.gta4.vr_hud_place 0 / 1 / 2, when set, wins.
      // HUD-HELP 1219 (a minimap on the wrist like RDR1): HUD (index 0, default) = the head panel as before; WRIST +
      // WHEEL (1) = the old HAND / WHEEL (wrist on foot, beside the wheel in a vehicle); WRIST (2, new) = the inside of
      // the left wrist on foot AND in a vehicle (RDR1 HAND). Saved indices 0 / 1 keep their meaning.
      {"hud_place", "MINIMAP", kWorld, {"HUD (HEAD)", "WRIST + WHEEL", "WRIST"}, 0, false,
       [](int i, bool) { g_published["hud_place"] = i; }, false, nullptr, "hud_mode"},
      // VR FONT: the AMMO ON GUN text (HUD MODE RDR1) is drawn in the ammo font of the Syphon Filter 2 / Vice City VR
      // ports; its colour and size (the quad's width, 75-200 %). WHITE / 100% = the look before. xr_hud_presenter.inc
      // HudTick reads them every second (live).
      {"ammo_colour", "AMMO COLOUR", kWorld, quest_menu_logic::AmmoColourNames(), 0, false,
       [](int i, bool) { g_published["ammo_colour"] = i; }, false, nullptr, "hud_mode"},
      {"ammo_size", "AMMO SIZE", kWorld, quest_menu_logic::AmmoSizeNames(), 1, false,
       [](int i, bool) { g_published["ammo_size"] = i; }, false, nullptr, "hud_mode"},
      // VR-HUD2 A: the pause menu (its map / brief / stats / settings pages) and the loading screens on RDR1's world-locked
      // cinema screen (2.56 m wide at 2 m, black void around it). RDR1 (index 1) is the default; OFF = the old path (the
      // flat image follows the head pose). debug.gta4.vr_theater 0 / 1, when set, wins.
      {"theater", "PAUSE / LOADING SCREEN", kWorld, {"OFF", "RDR1 THEATER"}, 1, false,
       [](int i, bool) { g_published["theater"] = i; }},
      // VR-HUD3 (quest/xr/xr_cutscene_logic.h): RDR1 VrSettings.h:159 "cutscenes" CUTSCENES {SCREEN, CINEMATIC,
      // FIRST PERSON}, default CINEMATIC; R3 inside a cutscene cycles it and saves (gta4_vr_actions.cpp).
      {"cutscenes", "CUTSCENES", kWorld, {"SCREEN", "CINEMATIC", "FIRST PERSON"}, 1, false,
       [](int i, bool) { g_published["cutscenes"] = i; }},
      // CHEATS (gta4_vr_cheats.cpp runs them on the game thread through the
      // game's script natives). Actions: A runs; toggles: saved and kept.
      {"cheat_heal", "HEALTH AND ARMOR", kCheats, {"A: GIVE"}, 0, false, [](int, bool) {}, true},
      {"cheat_weapons", "WEAPONS", kCheats, {"SET 1", "SET 2"}, 0, false, [](int, bool) {}, true},
      {"cheat_money", "MONEY", kCheats, {"+10000 $"}, 0, false, [](int, bool) {}, true},
      {"cheat_wanted", "WANTED LEVEL", kCheats, {"CLEAR", "+1 STAR"}, 0, false, [](int, bool) {}, true},
      {quest_spawn::Groups()[0].key, quest_spawn::Groups()[0].label, kCheats, quest_spawn::Labels(0), 0, false, [](int, bool) {}, true},
      {quest_spawn::Groups()[1].key, quest_spawn::Groups()[1].label, kCheats, quest_spawn::Labels(1), 0, false, [](int, bool) {}, true},
      {quest_spawn::Groups()[2].key, quest_spawn::Groups()[2].label, kCheats, quest_spawn::Labels(2), 0, false, [](int, bool) {}, true},
      {quest_spawn::Groups()[3].key, quest_spawn::Groups()[3].label, kCheats, quest_spawn::Labels(3), 0, false, [](int, bool) {}, true},
      {quest_spawn::Groups()[4].key, quest_spawn::Groups()[4].label, kCheats, quest_spawn::Labels(4), 0, false, [](int, bool) {}, true},
      {quest_spawn::Groups()[5].key, quest_spawn::Groups()[5].label, kCheats, quest_spawn::Labels(5), 0, false, [](int, bool) {}, true},
      {quest_spawn::Groups()[6].key, quest_spawn::Groups()[6].label, kCheats, quest_spawn::Labels(6), 0, false, [](int, bool) {}, true},
      {quest_spawn::Groups()[7].key, quest_spawn::Groups()[7].label, kCheats, quest_spawn::Labels(7), 0, false, [](int, bool) {}, true},
      {quest_spawn::Groups()[8].key, quest_spawn::Groups()[8].label, kCheats, quest_spawn::Labels(8), 0, false, [](int, bool) {}, true},
      {quest_spawn::Groups()[9].key, quest_spawn::Groups()[9].label, kCheats, quest_spawn::Labels(9), 0, false, [](int, bool) {}, true},
      {quest_spawn::Groups()[10].key, quest_spawn::Groups()[10].label, kCheats, quest_spawn::Labels(10), 0, false, [](int, bool) {}, true},
      {quest_spawn::Groups()[11].key, quest_spawn::Groups()[11].label, kCheats, quest_spawn::Labels(11), 0, false, [](int, bool) {}, true},
      {"cheat_fix_car", "FIX VEHICLE", kCheats, {"A: FIX"}, 0, false, [](int, bool) {}, true},
      // SET GAME TIME = the game's own SET_TIME_OF_DAY (the script native) on the REAL clock: street lamps, the sun and
      // the sky follow it and the clock runs on from there (unlike WORLD AND HUD > TIME OF DAY, which forces only the
      // sky / light override and leaves the lamps on the real clock). Action: pick the hour, A sets it.
      // VR TIME CHEAT: 1-hour steps (option index = the hour, quest/vr/gta4_vr_time_logic.h HourLabel; LT/RT from
      // 12:00), once; the weather of the moment kept; the TIME OF DAY row goes back to GAME CLOCK. The row's note shows
      // the game clock NOW.
      {"cheat_time", "SET GAME TIME", kCheats,
       {"00:00", "01:00", "02:00", "03:00", "04:00", "05:00", "06:00", "07:00", "08:00", "09:00", "10:00", "11:00",
        "12:00", "13:00", "14:00", "15:00", "16:00", "17:00", "18:00", "19:00", "20:00", "21:00", "22:00", "23:00"},
       12, false, [](int, bool) {}, true},
      // VR BOOKMARKS (as RDR1's GRAPHICS > TELEPORT SAVE SPOT / SPOT k): SAVE POSITION appends the place, view, clock,
      // weather, vehicle, fps and settings to <files>/bookmarks.txt ("POSITION N SAVED"); GO TO POSITION restores one
      // (teleport + heading + time + weather, the car when it was in one). quest/vr/gta4_vr_bookmark.cpp.
      {"cheat_bookmark_save", "SAVE POSITION", kCheats, {"A: SAVE"}, 0, false, [](int, bool) {}, true},
      {"cheat_bookmark_goto", "GO TO POSITION", kCheats, BookmarkOptions(), 0, false, [](int, bool) {}, true},
      // TELEPORT (to the known GTA IV places, not only to saved positions): LT/RT choose a place
      // (quest/vr/gta4_vr_places.h), A teleports there once on foot through GO TO POSITION's machine (coordinates path
      // + ground snap + land / water verdict). An action: not saved.
      {"cheat_teleport", "TELEPORT", kCheats, gta4_vr_places::MenuLabels(), 0, false, [](int, bool) {}, true},
      {"god", "GOD MODE", kCheats, {"OFF", "ON"}, 0, false,
       [](int i, bool) { g_published["god"] = i; }},
      {"never_wanted", "NEVER WANTED", kCheats, {"OFF", "ON"}, 0, false,
       [](int i, bool) { g_published["never_wanted"] = i; }},
      {"weather", "WEATHER", kCheats,
       {"GAME", "EXTRA SUNNY", "SUNNY", "WINDY", "CLOUDY", "RAIN", "DRIZZLE", "FOG", "STORM"}, 0,
       false, [](int i, bool) { g_published["weather"] = i - 1; }},
      {"force_hour", "TIME OF DAY", kWorld,
       {"GAME CLOCK", "06:00", "09:00", "12:00", "15:00", "18:00", "21:00", "00:00"}, 0, false,
       [](int i, bool) {
         static const int hours[] = {-1, 6, 9, 12, 15, 18, 21, 0};
         g_published["force_hour"] = hours[i];
       }},
      // PRECOMP (unify-1220: appended at the end of Defs() so no older row moves; shown last in GRAPHICS by Tree();
      // full shader compilation with a progress screen, like modern games): AT START (the default) = at boot the stored
      // + bundled pipeline recipes are compiled on 3 threads before the game goes on, with a progress panel (only if it
      // takes longer than 0.75 s; A = continue in the background); BACKGROUND = before (one thread while playing); OFF
      // = no prewarm at all (diagnosis only). Latched at launch (graphics_system.cpp reads the SAVED row with
      // SavedAtLaunch; debug.gta4.precomp 0/1/2 wins), hence RESTART. Cold-cache measurement tools pin BACKGROUND
      // (prop).
      {"precomp", "SHADER PRECOMPILE", kGraphics, {"OFF", "BACKGROUND", "AT START"}, 2, true, [](int, bool) {}},
      // CAB256 (quest/cab256/cab256_logic.h; full cutscene sweep fullx: the cabaret show_1..8 ran at ~50 ms/frame,
      // recorder-bound by ~6400 interior-reflection draws into the 256x256 REFLECTION_MAP per frame): ON = the interior
      // reflection (phase 20) is built only on the frames CAR REFLECTION refreshes the same map (EVERY 4TH: 1 in 4); on
      // the other frames the recorder dropped its draws anyway, so the picture is the same and the CPU work leaves. A
      // fresh refresh on an interior start / camera cut. OFF = built every frame (before). New key (unify-1220 merge:
      // appended at the end of Defs() so no older row moves; shown right after CAR REFLECTION by Tree()); startup
      // writes the cvar either way (a saved OFF boots off). Hot.
      {quest_cab256::kRowKey, "INTERIOR REFL REUSE", kGraphics, {"OFF", "ON"}, quest_cab256::kRowDefault, false,
       [](int i, bool) { Cvar(quest_cab256::kCvar, quest_cab256::RowCvarValue(i)); }},
  };
  return defs;
}

// Q3S PROFILE: the 3S PROFILE row exists only on a Quest 3S and (q3prof-def-1220) a Quest 3 - elsewhere it could do
// nothing: the table is never taken. The row stays in Defs() (a saved key is loaded and kept like every row's); it is
// left out of the pages, and of the saved file while it has no saved key (SaveLocked) - such a device's
// vr_settings.txt is what it was before the row.
bool RowHidden(const char* key) { return std::strcmp(key, q3s_profile::kRowKey) == 0 && !q3s_profile::RowDevice(); }

// Q3S PROFILE: a row's default = the build's, or the profile's (q3s_profile_table.h kRows: SPACEWARP ON RDR1, TAA LITE)
// while the WHOLE built-in Quest 3S configuration is on in this process (a Quest 3's property part takes no kRows,
// q3prof-def-1220). A saved key wins either way.
// (unify-1220) the row's build default on this device (q3s_profile_table.h kDevice: EDGE MARGIN / TRAFFIC DIRECTOR
// ON on a Quest 3S only), then the 3S profile's default over it
int DeviceFallback(const Def& d) { return q3s_profile::DeviceDefaultNow(d.key, d.fallback); }
int DefFallback(const Def& d) { return q3s_profile::RowDefaultNow(d.key, DeviceFallback(d)); }

int ValueLocked(const Def& d) {
  if (const int field = wc::FieldOf(d.key); field >= 0) return CalibOptionLocked(field);
  auto it = g_values.find(d.key);
  const int v = it == g_values.end() ? DefFallback(d) : it->second;
  return std::clamp(v, 0, int(d.options.size()) - 1);
}

// Rows whose default moved to the RDR1 variant. A vr_settings.txt written before that (no "rdr1_defaults=1" line)
// holds the OLD defaults explicitly (every row is saved): those values are dropped once so the new defaults apply;
// the marker is then saved and every later choice in the menu is kept.
constexpr const char* kRdr1DefaultsMarker = "rdr1_defaults";
constexpr const char* kRdr1DefaultKeys[] = {"turn_model", "head_hide_path", "head_shadow", "head_show", "loco", "arm_ik", "aim_arm", "weapon_aim", "car_rigid", "knock_view", "vr_controls", "auto_cover", "phys_hands", "hud_mode"};
bool IsRdr1DefaultKey(const std::string& key) {
  for (const char* k : kRdr1DefaultKeys)
    if (key == k) return true;
  return false;
}

// rows renamed because their default moved OFF -> ON under the old key. At Init a saved OLD key is dropped (it may be
// the old OFF default, written by SaveLocked with every other key) - unless the file itself proves it was written by a
// build on which the row ALREADY defaulted ON: then the value was the player's (or the build's ON default) and is kept
// under the new key. Proof = a key that only exists in files written by such
// builds: a row introduced in a commit that descends from the default switch (git merge-base --is-ancestor):
//   hud_cache (ON): taa_direct, m1_auto, whole_skip, shadow_hold (the A2 row); NOT lamp_fast (it came by another line
//     of builds);
//   hdr_copy_skip (ON by default later): shadow_hold only (files of the builds in between carry whole_skip / m1_auto
//     with hdr_copy_skip still OFF by default; an OFF chosen on the last of them cannot be told from the default and is
//     dropped once: the row shows ON, switch it off again).
// The new key, when present, always wins. The file is not rewritten by the migration (the old line stays until the
// next save, which writes the new key only); the result is the same on every launch.
struct RenamedKey {
  const char* key;
  const char* old_key;
  std::vector<const char*> on_proof;
};
const std::vector<RenamedKey>& RenamedKeys() {
  static const std::vector<RenamedKey> keys = {
      {kHudCacheKey, "hud_cache", {"taa_direct", "m1_auto", "whole_skip", "shadow_hold"}},
      {kHdrCopySkipKey, "hdr_copy_skip", {"shadow_hold"}},
      // TAA LITE2: the TAA row's default is LITE (mode 4) now; no ON-proof - a saved "taa" (FULL too) is ignored once
      {kTaa2MenuKey, "taa", {}},
      // CAR SUN SHADOW's default is STEADY and CAR BLOB SHADOW's is ON; no ON-proof (the old options meant something
      // else, the old blob default was OFF)
      {"car_shadow2", "car_shadow", {}},
      {"car_blob2", "car_blob", {}},
      // HELP CALIBRATION: HELP POSITION became HELP UP/DOWN with a higher default. No ON-proof: every build that had
      // the row saved MIDDLE (its default), which sat too low.
      {"help_y", "help_pos", {}},
  };
  return keys;
}
// (unify-1220) a key this build writes itself or drops on purpose: a Defs() row, the RDR1 marker, a renamed row's old
// key (the rename drops it at the next save; TAA LITE2's legacy "taa" line is written by SaveLocked itself)
bool OwnKey(const std::string& key) {
  if (key == kRdr1DefaultsMarker) return true;
  for (const RenamedKey& r : RenamedKeys())
    if (key == r.old_key) return true;
  for (const auto& d : Defs())
    if (key == d.key) return true;
  return false;
}
// file_keys: the keys present in the loaded vr_settings.txt. Returns {kept, dropped}.
std::pair<int, int> MigrateRenamedLocked(const std::set<std::string>& file_keys) {
  int kept = 0, dropped = 0;
  for (const RenamedKey& r : RenamedKeys()) {
    const auto old = g_values.find(r.old_key);
    if (old == g_values.end() || !file_keys.count(r.old_key)) continue;
    bool proof = false;
    for (const char* k : r.on_proof) proof = proof || file_keys.count(k) != 0;
    if (!file_keys.count(r.key) && proof) {
      g_values[r.key] = old->second;
      ++kept;
      MLOG("VR menu: %s=%d kept as %s (the file was saved on a build where the row defaulted ON)", r.old_key,
           old->second, r.key);
    } else {
      ++dropped;
      // (TAA) a row renamed WITHOUT an ON-proof (taa -> taa2: its default moved to LITE2, any saved value is
      // dropped once) gets its own wording; the line repeats each launch until a menu change saves
      if (r.on_proof.empty())
        MLOG("VR menu: %s=%d ignored (%s): the row moved to key %s with a new default (dropped once; a menu change "
             "saves the new key)", r.old_key, old->second,
             file_keys.count(r.key) ? "the new key wins" : "the old key is not read", r.key);
      else
        MLOG("VR menu: %s=%d ignored (%s): the row's default is ON now (old key)", r.old_key,
             old->second, file_keys.count(r.key) ? "the new key wins" : "saved on an OFF-default build");
    }
    g_values.erase(old);
  }
  return {kept, dropped};
}

void SaveLocked() {
  if (g_files.empty()) return;
  const std::string path = g_files + "/vr_settings.txt";
  std::ofstream out(path + ".tmp", std::ios::trunc);
  out << "# GTA IV Quest VR menu settings (option index per key)\n";
  out << kRdr1DefaultsMarker << "=1\n";
  for (const auto& d : Defs()) {
    if (d.action || wc::FieldOf(d.key) >= 0) continue;  // (cal_*: weapon_calib.txt)
    // Q3S PROFILE: a row that stands at the PROFILE's default and was never chosen (no saved key) is not written, so it
    // keeps following the profile - 3S PROFILE OFF brings it back to the build default. Profile off: never skipped,
    // the file is what it always was.
    if (g_values.find(d.key) == g_values.end() && DefFallback(d) != DeviceFallback(d)) continue;
    // (unify) the same for a device row (q3s_profile_table.h kDevice) that stands at the device's build default and
    // was never chosen: no line, so it keeps following the device. A 3S file carried to a Quest 3 (a user's save /
    // rollback copy, a runner's foreign file) no longer turns on EDGE MARGIN 10 % / TRAFFIC DIRECTOR there. A chosen
    // value (a saved key, also one written by a 3S-line build that saved every row) is written and wins on any
    // device, as for every row. On a Quest 3 DeviceFallback = the Def's own: the file is what it was.
    if (g_values.find(d.key) == g_values.end() && DeviceFallback(d) != d.fallback) continue;
    // Q3S PROFILE kHeld: a row the profile sets at every launch is not written while the profile is on (a stored index
    // would stay in force after 3S PROFILE OFF); the line the file had before is dropped with it.
    if (q3s_profile::HeldRowNow(d.key)) continue;
    if (g_values.find(d.key) == g_values.end() && RowHidden(d.key)) continue;  // (neither a 3S nor a Quest 3: no line for the hidden row)
    out << d.key << "=" << ValueLocked(d) << "\n";
  }
  // (unify-1220) the other builds' keys, as the file had them (g_foreign: never a Defs() key, so the profile's kHeld /
  // default / hidden-row rules above are untouched)
  for (const auto& kv : g_foreign) out << kv.first << "=" << kv.second << "\n";
  // TAA LITE2: the legacy "taa" line for builds that read only the old key (runners restore). A file with both keys
  // runs "taa2" on this build (the old key is dropped at Init) and "taa" on older ones.
  for (const auto& d : Defs())
    if (!std::strcmp(d.key, kTaa2MenuKey)) out << "taa=" << Taa2LegacyIndex(ValueLocked(d)) << "\n";
  out.close();
  ReplaceFile(path + ".tmp", path);
}

// ---- statistics ----------------------------------------------------------------
std::mutex g_stats_mutex;
std::vector<double> g_present_times;  // seconds, last 2 s
uint32_t g_xr_frames = 0, g_xr_new = 0;
double g_xr_window_start = 0;
double g_xr_hz = 0, g_xr_new_rate = 0;
std::atomic<int> g_sw_state{0};             // vr-sw-live item 3: quest_sws::State (XR thread -> menu / FPS counter)
std::atomic<uint32_t> g_sw_since_info{~0u};
std::atomic<int> g_sw_latch_note{0};  // vr-sw-live item 4: quest_swl::Latch bits (what of the live row needs a restart)

double Now() {
  return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}

int ReadInt(const char* path) {
  FILE* f = std::fopen(path, "r");
  if (!f) return -1;
  long v = -1;
  if (std::fscanf(f, "%ld", &v) != 1) v = -1;
  std::fclose(f);
  return int(v);
}

// ---- pages (VR MENU 2, quest_menu_logic.h: ROOT lists the groups, a group only its rows) ------------------------------
namespace ml = quest_menu_logic;

int DefIndex(const char* key) {
  const auto& defs = Defs();
  for (int i = 0; i < int(defs.size()); ++i)
    if (std::strcmp(defs[size_t(i)].key, key) == 0) return i;
  return -1;
}

struct Layout {
  std::vector<std::vector<int>> group_rows;  // Defs() indices of each group, in the tree's order (+ unlisted keys last)
  std::vector<int> root_actions;             // Defs() indices of ROOT's own action rows (RECENTER)
  std::vector<std::string> unlisted;         // keys not in the tree (a row added on another branch): by FallbackGroup
};
const Layout& Pages() {
  static const Layout layout = [] {
    Layout l;
    const auto& defs = Defs();
    l.group_rows.resize(ml::Tree().size());
    for (size_t g = 0; g < ml::Tree().size(); ++g)
      for (const char* k : ml::Tree()[g].keys)
        if (const int i = DefIndex(k); i >= 0 && !RowHidden(k)) l.group_rows[g].push_back(i);
    for (const char* k : ml::RootActions())
      if (const int i = DefIndex(k); i >= 0) l.root_actions.push_back(i);
    for (int i = 0; i < int(defs.size()); ++i)
      if (ml::GroupOfKey(defs[size_t(i)].key) == -1) {
        l.group_rows[size_t(ml::FallbackGroup(defs[size_t(i)].page))].push_back(i);
        l.unlisted.push_back(defs[size_t(i)].key);
      }
    return l;
  }();
  return layout;
}
// Rows per page: [0] = ROOT (groups + root actions), [g + 1] = group g.
std::vector<int> RowCounts() {
  const Layout& l = Pages();
  std::vector<int> counts = {int(l.group_rows.size() + l.root_actions.size())};
  for (const auto& g : l.group_rows) counts.push_back(int(g.size()));
  return counts;
}
// The Defs() index of (page, row); -1 = a ROOT group row (or nothing).
int DefAt(int page, int row) {
  const Layout& l = Pages();
  if (page == 0) {
    const int r = row - int(l.group_rows.size());
    return r >= 0 && r < int(l.root_actions.size()) ? l.root_actions[size_t(r)] : -1;
  }
  if (page < 1 || page > int(l.group_rows.size())) return -1;
  const auto& rows = l.group_rows[size_t(page - 1)];
  return row >= 0 && row < int(rows.size()) ? rows[size_t(row)] : -1;
}

ml::Nav g_nav;
// Input counters since the menu last opened (the 5 s "VR menu input" line: the device proof of the controls).
struct NavStats {
  int scroll = 0, sideways = 0, rt = 0, lt = 0, a = 0, b = 0, xy = 0, changes = 0, at_end = 0;
} g_nav_stats;

// Q3S PROFILE kHeld: the row stands for a property the profile hands out - a change of the row replaces the handed-out
// value until the process ends (the property won over the row's cvar before, so the row could not switch the lever).
void HeldOverrideLocked(const Def& d, int v) {
  const q3s_profile::Held* h = q3s_profile::HeldRowNow(d.key);
  if (!h || !h->prop || v < 0 || v >= 4 || !h->values[v]) return;
  q3s_profile::RowOverride(h->prop, h->values[v]);
}

// A row's new value; a place row of the HOLSTERS page moves the class there (a swap with the place it was at).
void SetValueLocked(const Def& d, int v) {
  if (const int field = wc::FieldOf(d.key); field >= 0) {
    if (g_calib_type >= 0) g_calib[size_t(g_calib_type)].n[size_t(field)] = CalibSignLocked(field) * (v - wc::kRows[size_t(field)].half);
    if (g_live.on()) g_live_dirty = true;
    else SaveCalibLocked();
  } else if (const int place = hl::PlaceRowOf(d.key); place >= 0) SetHolsterRowLocked(place, v);
  else g_values[d.key] = v;
}

void ChangeLocked(const Def& d, int delta, bool wrap, const char* source) {
  if (g_calib_type < 0 && wc::FieldOf(d.key) >= 0) return;  // no weapon was held yet
  const int count = int(d.options.size());
  const int from = ValueLocked(d);
  const int v = ml::StepValue(from, count, delta, wrap);
  if (v == from) {  // a trigger at the end of the options: nothing changes, nothing is saved
    ++g_nav_stats.at_end;
    return;
  }
  SetValueLocked(d, v);
  d.apply(v, false);
  HeldOverrideLocked(d, v);
  if (d.restart && (!d.restart_if || d.restart_if(from, v))) g_restart_pending = true;
  SaveLocked();
  ++g_nav_stats.changes;
  MLOG("%s = %s (%s)", d.key, d.options[v], source);
}

// A trigger on a row: a value row steps (clamped); an action row chooses its option (clamped; A runs it).
void StepRowLocked(const Def& d, int delta) {
  if (d.action) {
    const int count = int(d.options.size());
    g_values[d.key] = ml::StepValue(ValueLocked(d), count, delta, false);
    return;
  }
  ChangeLocked(d, delta, false, delta > 0 ? "RT" : "LT");
}

// HELP CALIBRATION: the rows HELP RESET puts back.
bool HelpPlaceKey(const char* key) {
  return !std::strcmp(key, "help_x") || !std::strcmp(key, "help_y") || !std::strcmp(key, "help_size") ||
         !std::strcmp(key, "help_dist");
}

// A on a row: an action runs (with its chosen option), a value row goes to the next value (wraps, RDR1's A).
void ActivateRowLocked(const Def& d) {
  if (d.action && std::strcmp(d.key, "recenter") == 0) {  // BODY-SCALE: not a cheat
    RequestRecenter();
    g_status = "RECENTER: DONE";
    MLOG("recenter");
    return;
  }
  if (d.action && std::strcmp(d.key, "holst_reset") == 0) {  // HOLSTERS page: not a cheat
    for (const char* k : ml::Tree()[size_t(ml::GroupOfKey(d.key))].keys)
      if (const int i = DefIndex(k); i >= 0 && !Defs()[size_t(i)].action && hl::PlaceRowOf(k) < 0) {
        const Def& r = Defs()[size_t(i)];
        g_values[r.key] = DefFallback(r);
        r.apply(DefFallback(r), false);
      }
    SetHolstersLocked(hl::Choices{}, hl::kNoLayout);
    g_holster_edit.row = -1;
    SaveLocked();
    g_holster_reset_note = true;
    ++g_nav_stats.changes;
    MLOG("holsters: reset to default");
    return;
  }
  if (d.action && std::strcmp(d.key, "cal_live") == 0) {
    if (g_held_type.load(std::memory_order_relaxed) < 0) {
      g_calib_note = "TAKE A WEAPON IN YOUR HAND FIRST";
      return;
    }
    g_calib_note.clear();
    g_live.Open(0xffff);
    g_live_dirty = false;
    MLOG("live calibration: on, type %d", g_calib_type);
    return;
  }
  if (d.action && std::strcmp(d.key, "cal_reset") == 0) {
    if (g_calib_type < 0) return;
    g_calib[size_t(g_calib_type)] = wc::Calib{};
    if (SaveCalibLocked()) g_calib_note = "DONE: " + CalibWeaponName(g_calib_type) + " IS BACK TO 0";
    ++g_nav_stats.changes;
    MLOG("weapon calibration: type %d reset", g_calib_type);
    return;
  }
  if (d.action && std::strcmp(d.key, "cal_reset_all") == 0) {
    if (!g_calib_confirm) {
      g_calib_confirm = true;
      g_calib_note = "PRESS A AGAIN: EVERY WEAPON AND THE SCOPE ROWS GO BACK TO THE DEFAULT";
      return;
    }
    g_calib = wc::Table{};
    const bool saved = SaveCalibLocked();
    for (const char* k : ml::Tree()[size_t(ml::GroupOfKey(d.key))].keys)
      if (const int i = DefIndex(k); i >= 0 && !Defs()[size_t(i)].action && wc::FieldOf(k) < 0) {
        const Def& r = Defs()[size_t(i)];
        g_values[r.key] = DefFallback(r);
        r.apply(DefFallback(r), false);
      }
    SaveLocked();
    g_calib_confirm = false;
    if (saved) g_calib_note = "DONE: EVERY WEAPON AND THE SCOPE ARE BACK TO THE DEFAULT";
    ++g_nav_stats.changes;
    MLOG("weapon calibration: all reset");
    return;
  }
  if (d.action && std::strcmp(d.key, "help_reset") == 0) {  // HELP CALIBRATION: not a cheat
    for (const Def& r : Defs()) {
      if (!HelpPlaceKey(r.key)) continue;
      g_values[r.key] = r.fallback;
      r.apply(r.fallback, false);
    }
    SaveLocked();
    g_status = "HELP RESET: DONE";
    MLOG("help calibration reset");
    return;
  }
  if (d.action) {  // run the cheat with the chosen option
    g_cheat_queue.emplace_back(d.key, ValueLocked(d));
    g_status = std::string(d.label) + ": ...";
    return;
  }
  ChangeLocked(d, 1, true, "A");
}

// LIVE CALIBRATION: an axis is a row of the page, changed the way the row is; the files are written when the trigger comes
// up and when the mode ends.
cc::Card LiveCardLocked() {
  cc::Card c;
  const int held = g_held_type.load(std::memory_order_relaxed);
  c.weapon = CalibWeaponName(g_calib_type);
  c.hand = held == g_calib_type ? g_held_hand.load(std::memory_order_relaxed) : -1;
  c.axes = cc::AxisCount(g_calib_type);
  c.axis = std::min(g_live.axis(), c.axes - 1);
  if (const int i = DefIndex(cc::kAxis[size_t(c.axis)].key); i >= 0)
    c.value = Defs()[size_t(i)].options[size_t(ValueLocked(Defs()[size_t(i)]))];
  return c;
}
void LiveStepLocked(const ml::Raw& in, int64_t now_ms) {
  const cc::Event e = g_live.Step(in, now_ms, cc::AxisCount(g_calib_type));
  if (e.step) {
    if (const int i = DefIndex(cc::kAxis[size_t(g_live.axis())].key); i >= 0) {
      const Def& d = Defs()[size_t(i)];
      const int from = ValueLocked(d), v = ml::StepValue(from, int(d.options.size()), e.step, false);
      if (v != from) {
        SetValueLocked(d, v);
        d.apply(v, false);
        g_live_dirty = true;
        ++g_nav_stats.changes;
      }
    }
  }
  if ((e.released || e.close) && g_live_dirty) {
    g_live_dirty = false;
    g_calib_note.clear();
    SaveCalibLocked();
    SaveLocked();
  }
  if (e.close) {
    g_nav.Resume(in);
    if (g_calib_note.empty()) g_calib_note = "DONE: " + CalibWeaponName(g_calib_type) + " IS SAVED";
    MLOG("live calibration: off");
  }
  if (e.step || e.moved || e.close) ++g_generation;
}

// One input sample through the navigation; true = the menu took it (open).
bool StepLocked(const ml::Raw& in, int64_t now_ms) {
  if (g_live.on()) {
    if (g_nav.open()) {
      LiveStepLocked(in, now_ms);
      return true;
    }
    g_live.Close();
  }
  const ml::Event e = g_nav.Step(in, now_ms, RowCounts());
  if (e.opened) {
    g_nav_stats = NavStats{};
    MLOG("VR menu opened");
  }
  if (e.closed) MLOG("VR menu closed");
  g_nav_stats.scroll += e.scroll != 0;
  g_nav_stats.sideways += e.sideways;
  g_nav_stats.rt += e.step > 0;
  g_nav_stats.lt += e.step < 0;
  g_nav_stats.a += e.activate || e.entered >= 0;
  g_nav_stats.b += (e.back || e.closed) && (in.buttons & ml::kBtnB) != 0;
  g_nav_stats.xy += e.jump != 0;
  if (e.opened || e.closed || e.scroll || e.back || e.jump || e.entered >= 0) {  // the selection moved: the edit ends
    g_holster_edit.row = -1;
    g_holster_reset_note = false;
    g_calib_confirm = false;
    g_calib_note.clear();
  }
  if (e.step || e.activate) {
    const int i = DefAt(g_nav.page(), g_nav.row());
    if (i >= 0) {
      const Def& d = Defs()[size_t(i)];
      if (e.step) StepRowLocked(d, e.step);
      if (e.activate) ActivateRowLocked(d);
    }
  }
  if (e.changed) ++g_generation;
  return e.consumed;
}

// What the panel shows now.
ml::View ViewLocked() {
  ml::View v;
  const Layout& l = Pages();
  const int page = g_nav.page(), row = g_nav.row();
  const int groups = int(l.group_rows.size());
  std::vector<ml::ViewRow> all;
  std::string note;  // the selected row's notes (detail line 1)
  if (page == 0) {
    v.title = "VR SETTINGS";
    v.crumb = "VR SETTINGS - CHOOSE A GROUP";
    for (int g = 0; g < groups; ++g) {
      ml::ViewRow r;
      r.kind = ml::ViewRow::kGroup;
      r.label = ml::Tree()[size_t(g)].title;
      r.value = ml::Tree()[size_t(g)].blurb;
      r.arrows = false;
      for (int i : l.group_rows[size_t(g)])  // CHECK NOW: a group that holds such a row
        if (q3s_profile::CheckRowNow(Defs()[size_t(i)].key)) r.check = true;
      all.push_back(r);
      if (g == row) note = "A: OPEN - " + std::to_string(l.group_rows[size_t(g)].size()) + " SETTINGS";
    }
  } else {
    v.title = ml::Tree()[size_t(page - 1)].title;
    v.crumb = "VR SETTINGS > " + v.title;
  }
  const std::vector<int>& defs_here = page == 0 ? l.root_actions : l.group_rows[size_t(page - 1)];
  const int base = page == 0 ? groups : 0;
  for (int k = 0; k < int(defs_here.size()); ++k) {
    const Def& d = Defs()[size_t(defs_here[size_t(k)])];
    ml::ViewRow r;
    r.kind = d.action ? ml::ViewRow::kAction : ml::ViewRow::kValue;
    r.label = std::string(d.label) + (d.restart ? " *" : "");
    r.value = d.options[size_t(ValueLocked(d))];
    const int place = hl::PlaceRowOf(d.key);  // HOLSTERS page: + the weapon owned now
    if (place >= 0) r.value = HolsterValueLocked(place);
    r.arrows = !d.action || d.options.size() > 1;
    r.check = q3s_profile::CheckRowNow(d.key);
    std::string text;  // the row's notes, as the flat menu appended them to the row
    switch (r.kind) {
      case ml::ViewRow::kValue: {
        if (std::strcmp(d.key, q3s_profile::kRowKey) == 0)  // Q3S PROFILE: what is in force in this launch
          text += q3s_profile::Source() == q3s_profile::kSrcProp ? " - PROP" : q3s_profile::Active() ? " - ACTIVE" : " - NOT ACTIVE";
        if (std::strcmp(d.key, "spacewarp") == 0) {
          text += quest_sws::RowSuffix(g_sw_state.load(std::memory_order_relaxed));
          text += quest_swl::LatchText(g_sw_latch_note.load(std::memory_order_relaxed));
        }
        if (d.needs_key && ValueLocked(d) != 0)  // (AIM ARM) the row it needs reads 0 in the menu: no effect
          for (const Def& n : Defs())
            if (std::strcmp(n.key, d.needs_key) == 0 && ValueLocked(n) == 0 && n.options.size() > 1)
              text += std::string(" (NEEDS ") + n.label + " " + n.options[1] + ")";
        r.dim = text.find("(NEEDS ") != std::string::npos;
        if (g_calib_type < 0 && wc::FieldOf(d.key) >= 0) r.dim = true;
        if (d.restart) text += " (RESTART)";
        if (place >= 0) {
          text += std::string(" - ") + hl::kPlaceRows[size_t(place)].where;
          if (g_holster_layout.classAt(hl::kPlaceRows[size_t(place)].place) == hl::kHeavy) text += " - RIGHT HAND ONLY";
          if (!RowOnLocked("holsters", 1)) text += " (NEEDS HOLSTERS ON)", r.dim = true;
        }
        if (r.check) text += " - NEW: CHECK IN THE HEADSET";
        if (q3s_profile::HeldRowNow(d.key)) text += " - 3S PROFILE SETS IT AT EVERY LAUNCH";
        break;
      }
      case ml::ViewRow::kAction:
        text = d.options.size() > 1 ? " LT/RT: CHOOSE, A: RUN" : " A: RUN";
        if (std::strcmp(d.key, "cheat_time") == 0) {  // VR TIME CHEAT: the game clock now (cheats tick)
          const int now = g_game_clock_minutes.load(std::memory_order_relaxed);
          if (now >= 0) {
            char clock[24];
            std::snprintf(clock, sizeof(clock), " - NOW %02d:%02d", (now / 60) % 24, now % 60);
            text += clock;
          }
        }
        break;
      case ml::ViewRow::kGroup: break;
    }
    if (base + k == row) {
      while (!text.empty() && (text[0] == ' ' || text[0] == '-')) text.erase(0, 1);
      note = d.action ? text : "DEFAULT " + std::string(d.options[size_t(std::clamp(DefFallback(d), 0, int(d.options.size()) - 1))]);
      if (!d.action && !text.empty()) note += " - " + text;
    }
    all.push_back(r);
  }
  for (const auto& r : all)  // CHECK NOW: the legend, only on a page that has such a row
    if (r.check) {
      v.crumb += "   -   GREEN = NEW, CHECK IT";
      break;
    }
  v.total = int(all.size());
  const int sel = std::clamp(row, 0, std::max(0, v.total - 1));
  v.first = ml::WindowFirst(sel, v.total);
  for (int i = v.first; i < v.total && i < v.first + ml::kVisibleRows; ++i) {
    v.rows.push_back(all[size_t(i)]);
    v.rows.back().selected = i == sel;
  }
  v.detail.push_back({note, false});
  const bool status_page = page == 0 || (page >= 1 && (std::strcmp(ml::Tree()[size_t(page - 1)].title, "CHEATS") == 0 ||
                                      std::strcmp(ml::Tree()[size_t(page - 1)].title, "SPAWN VEHICLE") == 0 ||
                                                       std::strcmp(ml::Tree()[size_t(page - 1)].title, "WORLD") == 0));
  bool holster_warn = false;
  std::string holster_note;
  if (page >= 1 && std::strcmp(ml::Tree()[size_t(page - 1)].title, "HOLSTERS") == 0) {
    const int i = DefAt(page, sel);
    const int place_row = i >= 0 ? hl::PlaceRowOf(Defs()[size_t(i)].key) : -1;
    v.figure = HolsterFigureLocked(place_row >= 0 ? hl::kPlaceRows[size_t(place_row)].place : -1);
    holster_note = HolsterNoteLocked(&holster_warn);
    if (g_holster_reset_note) holster_note = "DONE: EVERY ROW OF THIS PAGE IS BACK TO ITS DEFAULT", holster_warn = false;
  }
  if (page >= 1 && std::strcmp(ml::Tree()[size_t(page - 1)].title, "WEAPON CALIBRATION") == 0) {
    const bool held = g_held_type.load(std::memory_order_relaxed) == g_calib_type;
    v.crumb = g_calib_type < 0 ? "TAKE A WEAPON IN YOUR HAND TO CALIBRATE IT"
                               : "WEAPON: " + CalibWeaponName(g_calib_type) + (held ? " (IN YOUR HAND)" : " (THE LAST ONE HELD)");
    holster_note = !g_calib_note.empty() ? g_calib_note : "SAVED FOR THIS WEAPON, MIRRORED IN THE OTHER HAND";
    holster_warn = g_calib_confirm;
  }
  if (!holster_note.empty()) v.detail.push_back({holster_note, holster_warn});
  else if (status_page && !g_status.empty()) v.detail.push_back({g_status, false});
  else if (g_restart_pending) v.detail.push_back({"* RESTART THE GAME TO APPLY THE CHANGE", true});
  const bool action_row = [&] {
    const int i = DefAt(page, sel);
    return i >= 0 && Defs()[size_t(i)].action;
  }();
  if (page == 0)
    v.hints = {{"STICK", "MOVE"}, {"A", "OPEN"}, {"B", "CLOSE"}, {"X/Y", "GROUP"}};
  else
    v.hints = {{"STICK", "MOVE"}, {"LT/RT", "CHANGE"}, {"A", action_row ? "RUN" : "NEXT"}, {"B", "BACK"}, {"X/Y", "GROUP"}};
  return v;
}
// ---- unattended tests: debug.gta4.vrmenu_nav, the panel capture -------------------------------------------------------
// A queued test step: a Raw sample through StepLocked, or OPEN / CLOSE / CAP (capture) / W (wait one step).
struct TestStep {
  enum Kind { kSample, kOpen, kClose, kHome, kCapture, kWait } kind = kSample;
  ml::Raw raw;
};
std::vector<TestStep> g_test_steps;
size_t g_test_next = 0;
double g_test_due = 0;
int g_capture_count = 0;

// "OPEN D2 RT CAP B" -> steps; false (nothing queued) on an unknown token.
bool QueueTestNavLocked(const std::string& text) {
  std::vector<TestStep> steps;
  std::istringstream in(text);
  std::string token;
  while (in >> token) {
    for (char& ch : token) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    const auto [name, count] = ml::SplitCount(token);
    for (int n = 0; n < count; ++n) {
      if (name == "OPEN") steps.push_back({TestStep::kOpen, {}});
      else if (name == "CLOSE") steps.push_back({TestStep::kClose, {}});
      else if (name == "HOME") steps.push_back({TestStep::kHome, {}});
      else if (name == "CAP") steps.push_back({TestStep::kCapture, {}});
      else if (name == "W") steps.push_back({TestStep::kWait, {}});
      else {
        const auto samples = ml::TokenSamples(name);
        if (samples.empty()) {
          MLOG("VR menu nav: unknown token '%s' in '%s': nothing queued", token.c_str(), text.c_str());
          return false;
        }
        for (const auto& s : samples) steps.push_back({TestStep::kSample, s});
      }
    }
  }
  g_test_steps = std::move(steps);
  g_test_next = 0;
  MLOG("VR menu nav: %zu steps queued: %s", g_test_steps.size(), text.c_str());
  return true;
}

// <files>/vr_menu_capture_<n>.ppm (the panel's pixels over a flat grey) + .txt (its text, the page, the row).
void CaptureLocked(const char* why) {
  if (g_files.empty()) return;
  const ml::View v = ViewLocked();
  const ml::Image img = g_live.on() ? cc::Rasterize(LiveCardLocked(), uint32_t(cc::kCardW), uint32_t(cc::kCardH))
                                    : ml::RasterizeView(v, uint32_t(ml::kPanelW), uint32_t(ml::kPanelH));
  ++g_capture_count;
  const std::string base = g_files + "/vr_menu_capture_" + std::to_string(g_capture_count);
  {
    std::ofstream out(base + ".ppm", std::ios::binary | std::ios::trunc);
    const std::string ppm = ml::Ppm(img);
    out.write(ppm.data(), std::streamsize(ppm.size()));
  }
  {
    std::ofstream out(base + ".txt", std::ios::trunc);
    out << "# VR menu capture " << g_capture_count << " (" << why << "): page " << g_nav.page() << " row " << g_nav.row()
        << " open " << int(g_nav.open()) << " generation " << g_generation << "\n";
    for (const auto& line : ml::PlainText(v)) out << line << "\n";
  }
  MLOG("VR menu capture %d (%s): %s.ppm %ux%u page %d row %d open %d", g_capture_count, why, base.c_str(), img.width,
       img.height, g_nav.page(), g_nav.row(), int(g_nav.open()));
}

// One queued step when due (every 80 ms: the stick repeat never fires inside a press, each token is one step).
void PumpTestLocked(double now) {
  if (g_test_next >= g_test_steps.size() || now < g_test_due) return;
  g_test_due = now + 0.08;
  const TestStep& s = g_test_steps[g_test_next++];
  switch (s.kind) {
    case TestStep::kSample: StepLocked(s.raw, int64_t(now * 1000.0)); break;
    case TestStep::kOpen:
      g_nav.OpenAt(0, RowCounts());
      g_nav_stats = NavStats{};
      ++g_generation;
      MLOG("VR menu opened (nav prop)");
      break;
    case TestStep::kClose:
      g_nav.Close();
      ++g_generation;
      MLOG("VR menu closed (nav prop)");
      break;
    case TestStep::kHome:
      g_nav.Select(0, RowCounts());
      ++g_generation;
      break;
    case TestStep::kCapture: CaptureLocked("nav prop"); break;
    case TestStep::kWait: break;
  }
  if (g_test_next == g_test_steps.size()) MLOG("VR menu nav: done (page %d row %d)", g_nav.page(), g_nav.row());
}

// "3" / "GRAPHICS" / "HANDS" -> page (0 = ROOT, g + 1 = group g; a name matches a group title's start); -1 = none.
int ParsePage(const std::string& text) {
  if (text.empty()) return -1;
  if (std::isdigit(static_cast<unsigned char>(text[0]))) {
    const int p = std::atoi(text.c_str());
    return p >= 0 && p <= ml::GroupCount() ? p : -1;
  }
  std::string want = text;
  for (char& ch : want) ch = char(std::toupper(static_cast<unsigned char>(ch)));
  if (want == "ROOT") return 0;
  for (int g = 0; g < ml::GroupCount(); ++g)
    if (std::string(ml::Tree()[size_t(g)].title).rfind(want, 0) == 0) return g + 1;
  return -1;
}

int64_t NowMs() { return int64_t(Now() * 1000.0); }
}  // namespace

void Init(const std::string& files_dir) {
  welcome::Init(files_dir);
  std::lock_guard<std::mutex> lock(g_mutex);
  g_files = files_dir;
  std::ifstream in(files_dir + "/vr_settings.txt");
  std::string line;
  int loaded = 0;
  std::set<std::string> file_keys;  // (the renamed-key migration's proof)
  g_foreign.clear();
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line[0] == '#') continue;
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string key = line.substr(0, eq);
    g_values[key] = std::atoi(line.c_str() + eq + 1);
    if (!file_keys.count(key) && !OwnKey(key)) g_foreign.emplace_back(key, line.substr(eq + 1));  // (unify-1220)
    else if (!OwnKey(key))
      for (auto& kv : g_foreign)
        if (kv.first == key) kv.second = line.substr(eq + 1);  // (a repeated key: the last line wins, as g_values)
    file_keys.insert(key);
    ++loaded;
  }
  in.close();  // (the migration below rewrites the file; Windows host tests cannot replace an open file)
  MigrateRenamedLocked(file_keys);  // (before any apply: the rows read their new keys)
  int migrated = 0;
  if (!g_values.count(kRdr1DefaultsMarker)) {
    for (const char* k : kRdr1DefaultKeys) migrated += int(g_values.erase(k));
    g_values[kRdr1DefaultsMarker] = 1;
  }
  // Q3S PROFILE kHeld: the rows that show a lever the profile turns on read the profile's value at every launch,
  // whatever the file stored (the property was in force anyway; the row showed the stored index).
  int held = 0;
  for (const auto& d : Defs())
    if (const q3s_profile::Held* h = q3s_profile::HeldRowNow(d.key)) {
      g_values[d.key] = std::clamp(h->value, 0, int(d.options.size()) - 1);
      ++held;
    }
  if (held) MLOG("VR menu: %d rows show the 3S PROFILE's levers (q3s_profile_table.h kHeld; a change holds until restart)", held);
  g_holster_memory = ReadHolsterMemory(files_dir);
  LoadHolstersLocked();
  {
    std::ifstream calib(files_dir + "/weapon_calib.txt");
    if (const int n = wc::Read(calib, &g_calib)) MLOG("weapon calibration: %d weapons loaded", n);
  }
  for (const auto& d : Defs()) d.apply(ValueLocked(d), true);
  MLOG("VR menu: %d saved settings applied (hold MENU 1 s to open)", loaded);
  MLOG("VR MENU 2: %d groups, %zu rows, %zu not in the group tree (%s); stick = rows only, LT/RT = values",
       ml::GroupCount(), Defs().size(), Pages().unlisted.size(),
       Pages().unlisted.empty() ? "-" : Pages().unlisted.front().c_str());
  if (migrated) {
    MLOG("VR menu: RDR1 defaults: %d saved OLD values of the RDR1 rows dropped once (file without rdr1_defaults=1)",
         migrated);
    SaveLocked();
  }
}

bool HandleInput(const PadState& raw, bool menu_held, bool menu_chord) {
  if (welcome::TakesPad((raw.buttons & ml::kBtnA) != 0)) return true;
  ml::Raw in;
  in.buttons = raw.buttons;
  in.lx = float(raw.left_x) / 32767.0f;
  in.ly = float(raw.left_y) / 32767.0f;
  in.rx = float(raw.right_x) / 32767.0f;
  in.ry = float(raw.right_y) / 32767.0f;
  in.lt = float(raw.left_trigger) / 255.0f;
  in.rt = float(raw.right_trigger) / 255.0f;
  in.menu_held = menu_held;
  in.menu_chord = menu_chord;
  std::lock_guard<std::mutex> lock(g_mutex);
  return StepLocked(in, NowMs());
}

bool Visible() {
  if (welcome::Open()) return true;  // everything that stands back for the menu does so for the welcome window
  std::lock_guard<std::mutex> lock(g_mutex);
  const double now = Now();
#if defined(__ANDROID__)
  // Unattended tests (read twice a second; a value left from before this launch is ignored until it changes,
  // quest_test_prop.h):
  //   setprop debug.gta4.vrmenu <page>        opens the menu on a page: 0 / ROOT, 1..10 or a group name's start
  //                                           (GRAPHICS, HANDS, ADVANCED ...); clearing it closes the menu again.
  //   setprop debug.gta4.vrmenu_nav "<steps>" runs the steps through the real navigation, one per 80 ms: U D (stick
  //                                           up / down), L R (stick left / right: changes nothing), RU RD RL RR (right
  //                                           stick), LT RT, A B X Y START, OPEN CLOSE, HOME (row 0 of the page),
  //                                           CAP (panel capture), W (wait);
  //                                           a count repeats ("D5"). A new value restarts the queue.
  static double next_read = 0;
  static std::string last_menu, last_nav;
  static quest_test_prop::LaunchBaseline base_menu, base_nav;
  if (now >= next_read) {
    next_read = now + 0.5;
    char text[PROP_VALUE_MAX] = {};
    if (__system_property_get("debug.gta4.vrmenu", text) <= 0) text[0] = 0;
    const std::string menu_prop = base_menu.Filter(text);
    if (base_menu.IgnoredNow()) MLOG("baseline: vrmenu '%s' was set before this launch - ignored (set a NEW value)", text);
    if (menu_prop != last_menu) {
      const int page = ParsePage(menu_prop);
      if (page >= 0) {
        g_nav.OpenAt(page, RowCounts());
        g_nav_stats = NavStats{};
        MLOG("VR menu opened on page %d (debug.gta4.vrmenu %s)", page, menu_prop.c_str());
      } else if (!last_menu.empty()) {
        g_nav.Close();
        MLOG("VR menu closed (debug.gta4.vrmenu cleared)");
      }
      last_menu = menu_prop;
      ++g_generation;
    }
    char nav[PROP_VALUE_MAX] = {};
    if (__system_property_get("debug.gta4.vrmenu_nav", nav) <= 0) nav[0] = 0;
    const std::string nav_prop = base_nav.Filter(nav);
    if (base_nav.IgnoredNow()) MLOG("baseline: vrmenu_nav '%s' was set before this launch - ignored (set a NEW value)", nav);
    if (nav_prop != last_nav) {
      if (!nav_prop.empty()) QueueTestNavLocked(nav_prop);
      last_nav = nav_prop;
    }
  }
#endif
  PumpTestLocked(now);
  // <files>/vr_menu_capture_request (any content): the open panel is written to vr_menu_capture_<n>.ppm / .txt and the
  // request removed (xr_capture_request does not show the menu: the panel is a compositor quad layer, not in the eye
  // image).
  static double next_capture_check = 0;
  if (g_nav.open() && !g_files.empty() && now >= next_capture_check) {
    next_capture_check = now + 0.5;
    const std::string request = g_files + "/vr_menu_capture_request";
    if (std::FILE* f = std::fopen(request.c_str(), "r")) {
      std::fclose(f);
      CaptureLocked("request file");
      std::remove(request.c_str());
    }
  }
  // The device proof of the controls: one line per 5 s while the menu is open.
  static double next_log = 0;
  if (g_nav.open() && now >= next_log) {
    next_log = now + 5.0;
    const auto& s = g_nav_stats;
    (void)s;  // MLOG is empty off Android
    MLOG("VR menu input: page %d row %d | since open: scroll %d, stick sideways %d (ignored), RT %d, LT %d, A %d, B %d, "
         "X/Y %d, values changed %d, at end %d",
         g_nav.page(), g_nav.row(), s.scroll, s.sideways, s.rt, s.lt, s.a, s.b, s.xy, s.changes, s.at_end);
  }
  return g_nav.open();
}

bool HelpCalibrating(uint64_t* generation) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_nav.open()) return false;
  const int i = DefAt(g_nav.page(), g_nav.row());
  if (i < 0) return false;
  const Def& d = Defs()[size_t(i)];
  if (generation) *generation = g_generation;
  return HelpPlaceKey(d.key) || !std::strcmp(d.key, "help_reset");
}

std::vector<std::string> Lines(uint64_t* generation) {
  if (welcome::Open()) return welcome::Lines(generation);
  std::lock_guard<std::mutex> lock(g_mutex);
  if (generation) *generation = g_generation;
  if (g_live.on()) return cc::Encode(LiveCardLocked());
  return ml::Encode(ViewLocked());
}

bool FpsVisible() {
  std::lock_guard<std::mutex> lock(g_mutex);
  auto it = g_published.find("fps");
  return it != g_published.end() && it->second;
}

std::vector<std::string> FpsLines(uint64_t* generation) {
  static std::vector<std::string> cached;
  static double cached_at = 0;
  static uint64_t cached_generation = 0;
  const double now = Now();
  if (now - cached_at >= 0.5) {
    cached_at = now;
    double fps = 0, frame_ms = 0, worst_ms = 0;
    {
      std::lock_guard<std::mutex> lock(g_stats_mutex);
      while (!g_present_times.empty() && now - g_present_times.front() > 1.0)
        g_present_times.erase(g_present_times.begin());
      if (g_present_times.size() >= 2) {
        const double span = g_present_times.back() - g_present_times.front();
        fps = span > 0 ? double(g_present_times.size() - 1) / span : 0;
        frame_ms = fps > 0 ? 1000.0 / fps : 0;
        for (size_t i = 1; i < g_present_times.size(); ++i)
          worst_ms = std::max(worst_ms, (g_present_times[i] - g_present_times[i - 1]) * 1000.0);
      }
    }
    const int busy = ReadInt("/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage");
    const int gpu_mhz = ReadInt("/sys/class/kgsl/kgsl-3d0/clock_mhz");
    const int cpu_khz = ReadInt("/sys/devices/system/cpu/cpu4/cpufreq/scaling_cur_freq");
    const int battery = ReadInt("/sys/class/power_supply/battery/capacity");
    char text[96];
    cached.clear();
    std::snprintf(text, sizeof(text), "GAME %.1f FPS  %.1f MS  (MAX %.0f)", fps, frame_ms, worst_ms);
    cached.push_back(text);
    std::snprintf(text, sizeof(text), "XR %.0f HZ  NEW %.1f/S%s", g_xr_hz, g_xr_new_rate,
                  quest_sws::FpsTag(g_sw_state.load(std::memory_order_relaxed),
                                    g_sw_since_info.load(std::memory_order_relaxed)));
    cached.push_back(text);
    if (busy >= 0) std::snprintf(text, sizeof(text), "GPU %d%%  %d MHZ", busy, gpu_mhz);
    else std::snprintf(text, sizeof(text), "GPU %d MHZ", gpu_mhz);
    cached.push_back(text);
    (void)battery;
    std::snprintf(text, sizeof(text), "CPU %d MHZ", cpu_khz / 1000);
    cached.push_back(text);
    ++cached_generation;
  }
  if (generation) *generation = cached_generation;
  return cached;
}

void NoteGamePresent() {
  std::lock_guard<std::mutex> lock(g_stats_mutex);
  g_present_times.push_back(Now());
  if (g_present_times.size() > 400) g_present_times.erase(g_present_times.begin());
}

void NoteXrFrame(bool new_image) {
  const double now = Now();
  std::lock_guard<std::mutex> lock(g_stats_mutex);
  if (g_xr_window_start == 0) g_xr_window_start = now;
  ++g_xr_frames;
  g_xr_new += new_image ? 1 : 0;
  if (now - g_xr_window_start >= 1.0) {
    g_xr_hz = g_xr_frames / (now - g_xr_window_start);
    g_xr_new_rate = g_xr_new / (now - g_xr_window_start);
    g_xr_frames = g_xr_new = 0;
    g_xr_window_start = now;
  }
}

void SetSpaceWarpState(int state, uint32_t since_info, int latch_note) {
  g_sw_since_info.store(since_info, std::memory_order_relaxed);
  const bool note_same = g_sw_latch_note.exchange(latch_note, std::memory_order_relaxed) == latch_note;
  if (g_sw_state.exchange(state, std::memory_order_relaxed) == state && note_same) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  ++g_generation;  // the open menu redraws the row
}

void SetHolsterWeapons(const int types[8]) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (std::equal(types, types + hl::kSockets, g_holster_types)) return;
  std::copy(types, types + hl::kSockets, g_holster_types);
  if (HolsterEdit& e = g_holster_edit; e.row >= 0) e.layout = hl::Remember(e.layout, hl::Resolve(e.choices, HolsterOwnedLocked(), e.layout));
  SetHolstersLocked(HolsterChoicesLocked(), g_holster_memory);
  ++g_generation;  // the open menu redraws the HOLSTERS page
}

void SetHeldWeapon(int type, int hand) {
  if (type < 0 || type >= wc::kTypes || hand < 0 || hand > 1) type = hand = -1;
  const bool same_hand = g_held_hand.exchange(hand, std::memory_order_relaxed) == hand;
  if (g_held_type.exchange(type, std::memory_order_acq_rel) == type && same_hand) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (type >= 0) g_calib_type = type;
  ++g_generation;  // the open menu redraws the page
}
bool LiveCalibration() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_live.on() && g_nav.open() && !welcome::Open();
}
bool HeldCalibration(wc::Amounts* out, int* hand, int* held) {
  const int type = g_held_type.load(std::memory_order_acquire), h = g_held_hand.load(std::memory_order_relaxed);
  if (type < 0 || h < 0) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  *out = wc::AmountsOf(g_calib[size_t(type)]);
  if (h == 0) *out = wc::Mirrored(*out);
  *hand = h;
  if (held) *held = type;
  return true;
}

void SetGameClock(int minutes_of_day) {
  const int was = g_game_clock_minutes.exchange(minutes_of_day, std::memory_order_relaxed);
  if (was == minutes_of_day) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  ++g_generation;  // the open menu redraws the SET GAME TIME note
}

bool TakeCheat(std::string* key, int* option) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_cheat_queue.empty()) return false;
  *key = g_cheat_queue.front().first;
  *option = g_cheat_queue.front().second;
  g_cheat_queue.erase(g_cheat_queue.begin());
  return true;
}
void CheatDone(const std::string& text) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_status = text;
  ++g_generation;
  MLOG("cheat: %s", text.c_str());
}

void SetBookmarkNumbers(const std::vector<int>& newest) {
  std::lock_guard<std::mutex> lock(g_mutex);
  for (int i = 0; i < 10; ++i) {
    if (i < int(newest.size())) std::snprintf(g_bookmark_labels[i], sizeof(g_bookmark_labels[i]), "%d", newest[size_t(i)]);
    else std::snprintf(g_bookmark_labels[i], sizeof(g_bookmark_labels[i]), "NONE");
  }
  ++g_generation;
}

Perf PerfNow() {
  Perf p;
  const double now = Now();
  {
    std::lock_guard<std::mutex> lock(g_stats_mutex);
    size_t first = 0;
    while (first < g_present_times.size() && now - g_present_times[first] > 1.0) ++first;
    const size_t n = g_present_times.size() - first;
    if (n >= 2) {
      const double span = g_present_times.back() - g_present_times[first];
      p.fps = span > 0 ? double(n - 1) / span : 0;
      p.frame_ms = p.fps > 0 ? 1000.0 / p.fps : 0;
      for (size_t i = first + 1; i < g_present_times.size(); ++i)
        p.worst_ms = std::max(p.worst_ms, (g_present_times[i] - g_present_times[i - 1]) * 1000.0);
    }
    p.xr_hz = g_xr_hz;
    p.xr_new = g_xr_new_rate;
  }
  p.gpu_busy = ReadInt("/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage");
  p.gpu_mhz = ReadInt("/sys/class/kgsl/kgsl-3d0/clock_mhz");
  const int cpu_khz = ReadInt("/sys/devices/system/cpu/cpu4/cpufreq/scaling_cur_freq");
  p.cpu_mhz = cpu_khz > 0 ? cpu_khz / 1000 : -1;
  p.battery = ReadInt("/sys/class/power_supply/battery/capacity");
  return p;
}

std::string SettingsSnapshot() {
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string s;
  for (const auto& d : Defs()) {
    if (d.action) continue;
    if (!s.empty()) s += ",";
    s += std::string(d.key) + ":" + std::to_string(ValueLocked(d));
  }
  return s;
}

std::atomic<float> g_visible[4] = {0.0f, 0.0f, 0.0f, 0.0f};
void SetVisibleRect(float x0, float y0, float x1, float y1) {
  g_visible[0].store(x0, std::memory_order_relaxed);
  g_visible[1].store(y0, std::memory_order_relaxed);
  g_visible[2].store(x1, std::memory_order_relaxed);
  g_visible[3].store(y1, std::memory_order_relaxed);
}
std::atomic<float> g_render_tan[2] = {0.0f, 0.0f};
std::atomic<bool> g_hud_legacy{false};
bool HudRectLegacy() { return g_hud_legacy.load(std::memory_order_relaxed); }
void SetRenderTan(float tan_w, float tan_h) {
  g_render_tan[0].store(tan_w, std::memory_order_relaxed);
  g_render_tan[1].store(tan_h, std::memory_order_relaxed);
}
// VR-FIXW P.5 (quest_hud_inset.h): the inset = RDR1's HEAD HUD box (degrees) inside what both eyes see. Called by the
// game's HUD component draws (gta4_aspect_hooks.cpp DrawHud); debug.gta4.vr_hud_inset is read at most once a second.
void HudRect(float out[4]) {
  namespace I = quest_hud_inset;
  const float vis[4] = {g_visible[0].load(std::memory_order_relaxed), g_visible[1].load(std::memory_order_relaxed),
                        g_visible[2].load(std::memory_order_relaxed), g_visible[3].load(std::memory_order_relaxed)};
  const float tw = g_render_tan[0].load(std::memory_order_relaxed), th = g_render_tan[1].load(std::memory_order_relaxed);
  static std::atomic<int64_t> next_read{0};
  static std::atomic<int> lever_src{I::kSrcMenu};
  static std::mutex lever_mu;
  static I::Params lever_params;
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
  if (now >= next_read.load(std::memory_order_relaxed)) {
    next_read.store(now + 1000, std::memory_order_relaxed);
    char text[96] = {};
#if defined(__ANDROID__)
    if (__system_property_get("debug.gta4.vr_hud_inset", text) <= 0) text[0] = 0;
#endif
    I::Params p;
    const int src = I::ParseLever(text, &p);
    std::lock_guard<std::mutex> lock(lever_mu);
    lever_params = p;
    lever_src.store(src, std::memory_order_relaxed);
  }
  const int src = lever_src.load(std::memory_order_relaxed);
  g_hud_legacy.store(src == I::kSrcOld, std::memory_order_relaxed);
  I::Params p{g_hud_width_deg.load(std::memory_order_relaxed), g_hud_down_deg.load(std::memory_order_relaxed),
              g_hud_right_deg.load(std::memory_order_relaxed)};
  if (src == I::kSrcProp) {
    std::lock_guard<std::mutex> lock(lever_mu);
    p = lever_params;
  }
  float fit = 0.0f;
  const I::Rect r = src == I::kSrcOld ? I::Legacy(vis, 0.75f, 0.0f, -0.08f) : I::Inset(tw, th, vis, p, &fit);
  out[0] = r.x0;
  out[1] = r.y0;
  out[2] = r.x1;
  out[3] = r.y1;
  // one line per change (GTA4Menu)
  static std::mutex log_mu;
  static I::Rect logged;
  static int logged_src = -1;
  std::lock_guard<std::mutex> lock(log_mu);
  if (src != logged_src || std::fabs(r.x0 - logged.x0) > 1e-4f || std::fabs(r.y0 - logged.y0) > 1e-4f ||
      std::fabs(r.x1 - logged.x1) > 1e-4f || std::fabs(r.y1 - logged.y1) > 1e-4f) {
    logged = r;
    logged_src = src;
    char line[400];
    I::FormatLine(line, sizeof line, src, src == I::kSrcOld ? I::Params{0.0f, 0.0f, 0.0f} : p, r, fit, tw, th);
    MLOG("%s", line);
  }
}

// The saved index of a row straight from $HOME/vr_settings.txt (HOME = the app's files dir, as xr_off.txt): for
// launch-only rows that InitializeXr needs before Init ran. No state, no lock; a missing file / key: fallback.
int SavedAtLaunch(const char* key, int fallback) {
  if (key) fallback = q3s_profile::DeviceDefaultNow(key, fallback);  // unify-1220: the device's build default (kDevice)
  if (key) fallback = q3s_profile::RowDefaultNow(key, fallback);  // Q3S PROFILE: the row's default under the profile
  const char* home = std::getenv("HOME");
  if (!home || !key) return fallback;
  std::ifstream in(std::string(home) + "/vr_settings.txt");
  const std::string want = std::string(key) + "=";
  const std::string marker = std::string(kRdr1DefaultsMarker) + "=";
  std::string line;
  int found = fallback;
  bool marked = false, have = false;
  while (std::getline(in, line)) {
    if (line.compare(0, marker.size(), marker) == 0) marked = true;
    if (!have && line.compare(0, want.size(), want) == 0) found = std::atoi(line.c_str() + want.size()), have = true;
  }
  return (!marked && IsRdr1DefaultKey(key)) ? fallback : found;
}

int LampFastRow() {
  if (Quest3sProfile()) return 0;  // Q3S-PROF: LAMP FAST acts as OFF (the profile's debug.gta4.cxmark / cxvs alone decide)
  const int v = g_lamp_fast_row.load(std::memory_order_relaxed);
  if (v >= 0) return v;
  // Before Init applied the rows (a frame recorded before the XR session): the saved row, read once.
  static const int saved = SavedAtLaunch(quest_lamp_fast::kRowKey, quest_lamp_fast::kRowDefault);
  return saved;
}

int Tree1Row() {
  const int v = g_tree1_row.load(std::memory_order_relaxed);
  if (v >= 0) return v;
  static const int saved = SavedAtLaunch(quest_tree1::kRowKey, quest_tree1::kRowDefault);
  return saved;
}

int TaaDirectRow() {
  if (Quest3sProfile()) return 0;  // Q3S-PROF: TAA DIRECT acts as OFF (the profile's debug.gta4.taa_eye / cxwin / taa_full_img decide)
  const int v = g_taa_direct_row.load(std::memory_order_relaxed);
  if (v >= 0) return v;
  static const int saved = SavedAtLaunch(quest_taa_direct::kRowKey, quest_taa_direct::kRowDefault);
  return saved;
}

// Q3S-PROF (quest_menu.h): -1 = not read yet. The profile's launch props (set before the launch) or its live keys.
// One line at the first read that finds it on.
std::atomic<int> g_quest3s_profile{-1};
std::atomic<unsigned> g_quest3s_keep{0};  // Q3S-KEEP: debug.gta4.q3s_keep bits (quest_menu.h kQuest3sKeep*)
bool Quest3sProfile() {
  const int v = g_quest3s_profile.load(std::memory_order_relaxed);
  if (v >= 0) return v != 0;
  bool on = false;
#if defined(__ANDROID__)
  static const char* const kArms[] = {"cx558arm", "cx546arm", "cx536arm", "cx537arm", "cx477arm",
                                      "cx252arm", "cx305arm", "cx89arm",  "cx83arm"};
  char name[64], text[PROP_VALUE_MAX];
  const char* why = "";
  for (const char* arm : kArms) {
    std::snprintf(name, sizeof name, "debug.gta4.%s", arm);
    text[0] = 0;
    if (__system_property_get(name, text) == 1 && text[0] == '1') { on = true; why = arm; break; }
  }
  if (!on) {
    text[0] = 0;
    if (__system_property_get("debug.gta4.cxfull", text) == 1 && text[0] == '1') on = true, why = "cxfull";
  }
  if (!on) {
    text[0] = 0;
    if (__system_property_get("debug.gta4.cxf2", text) == 1 && text[0] >= '1' && text[0] <= '3') on = true, why = "cxf2";
  }
#endif
  // Q3S-KEEP: debug.gta4.q3s_keep, read once with the latch (only when the profile is on).
  unsigned keep = 0;
  std::string note;
#if defined(__ANDROID__)
  if (on) {
    text[0] = 0;
    if (__system_property_get("debug.gta4.q3s_keep", text) > 0) keep = Quest3sKeepParse(text, &note);
  }
#endif
  int expected = -1;
  if (g_quest3s_profile.compare_exchange_strong(expected, on ? 1 : 0, std::memory_order_relaxed) && on) {
    g_quest3s_keep.store(keep, std::memory_order_relaxed);
    MLOG("Q3SPROF on=1 off: %s t4gate=quest3s (by debug.gta4.%s)%s", Quest3sOffList(keep).c_str(), why, note.c_str());
  }
  return g_quest3s_profile.load(std::memory_order_relaxed) != 0;
}
void SetQuest3sProfileForTest(int on) { g_quest3s_profile.store(on < 0 ? -1 : (on ? 1 : 0), std::memory_order_relaxed); }

namespace {
struct Quest3sLever { const char* name; unsigned keep; const char* refused; };
// The seven levers off under the 3S profile, in the Q3SPROF line's order. keep != 0 = returnable; else the refusal.
constexpr Quest3sLever kQuest3sLevers[] = {
    {"f2c", 0, "CXF2 accept needs n1 3 and f2_key/edge/lite/band 0"},
    {"n1_f2_taa", 0, "no effect: her T4 gate is cx_n1, area_ok needs !hgate"},
    {"wx0", kQuest3sKeepWx0, nullptr},
    {"m1auto", kQuest3sKeepM1Auto, nullptr},
    {"a2hold", kQuest3sKeepA2Hold, nullptr},
    {"taa_direct", 0, "covered: her debug.gta4.taa_eye wins, the row would set cxwin 1"},
    {"lamp_fast", 0, "covered: same keys debug.gta4.cxmark/cxvs, her props win"},
};
}  // namespace

unsigned Quest3sKeepParse(const char* list, std::string* note) {
  unsigned keep = 0;
  std::string kept, refused, unknown;
  const char* p = list ? list : "";
  while (*p) {
    const char* e = p;
    while (*e && *e != ',') ++e;
    std::string name(p, e);
    while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) name.pop_back();
    size_t b = 0;
    while (b < name.size() && std::isspace(static_cast<unsigned char>(name[b]))) ++b;
    name.erase(0, b);
    p = *e ? e + 1 : e;
    if (name.empty()) continue;
    const Quest3sLever* hit = nullptr;
    for (const Quest3sLever& l : kQuest3sLevers)
      if (name == l.name) hit = &l;
    auto add = [](std::string& s, const std::string& x) { s += (s.empty() ? "" : ","), s += x; };
    if (!hit) add(unknown, name);
    else if (!hit->keep) add(refused, name + " (" + hit->refused + ")");
    else if (!(keep & hit->keep)) keep |= hit->keep, add(kept, name);
  }
  if (note) {
    note->clear();
    if (!kept.empty()) *note += " keep: " + kept;
    if (!refused.empty()) *note += " refused: " + refused;
    if (!unknown.empty()) *note += " unknown: " + unknown;
  }
  return keep;
}

std::string Quest3sOffList(unsigned keep) {
  std::string s;
  for (const Quest3sLever& l : kQuest3sLevers)
    if (!(l.keep & keep)) s += (s.empty() ? "" : ","), s += l.name;
  return s;
}

unsigned Quest3sKeep() { return Quest3sProfile() ? g_quest3s_keep.load(std::memory_order_relaxed) : 0u; }
bool Quest3sOff(unsigned keep_bit) { return Quest3sProfile() && !(g_quest3s_keep.load(std::memory_order_relaxed) & keep_bit); }
std::string SetQuest3sKeepForTest(const char* list) {
  std::string note;
  g_quest3s_keep.store(Quest3sKeepParse(list, &note), std::memory_order_relaxed);
  return note;
}

bool SetForTest(const char* key, int value) {
  std::lock_guard<std::mutex> lock(g_mutex);
  for (const Def& d : Defs()) {
    if (std::strcmp(d.key, key) != 0) continue;
    if (value < 0 || value >= int(d.options.size())) return false;
    SetValueLocked(d, value);
    d.apply(value, false);
    HeldOverrideLocked(d, value);
    ++g_generation;  // the open menu redraws the row
    MLOG("%s = %s (unattended test prop; not saved)", d.key, d.options[value]);
    return true;
  }
  return false;
}

bool SetAndSave(const char* key, int value, const char* why) {
  std::lock_guard<std::mutex> lock(g_mutex);
  for (const Def& d : Defs()) {
    if (std::strcmp(d.key, key) != 0) continue;
    if (value < 0 || value >= int(d.options.size())) return false;
    SetValueLocked(d, value);
    d.apply(value, false);
    HeldOverrideLocked(d, value);
    ++g_generation;  // the open menu redraws the row
    SaveLocked();
    MLOG("%s = %s (%s; saved)", d.key, d.options[value], why ? why : "game");
    return true;
  }
  return false;
}

int Setting(const char* key, int fallback) {
  std::lock_guard<std::mutex> lock(g_mutex);
  auto it = g_published.find(key);
  return it == g_published.end() ? fallback : it->second;
}

Pixels Rasterize(const std::vector<std::string>& lines, uint32_t max_width, uint32_t max_height) {
  if (Pixels own; welcome::Rasterize(lines, max_width, max_height, &own)) return own;
  // VR MENU 2: Lines() of the menu carry the view (quest_menu_logic.h Encode); VR FONT: the HUD's ammo text carries its
  // colour (EncodeAmmo); everything else (the FPS counter) is the plain panel.
  ml::Image img = ml::IsMenuLines(lines)   ? ml::RasterizeView(ml::Decode(lines), max_width, max_height)
                  : cc::IsCardLines(lines) ? cc::Rasterize(cc::Decode(lines), max_width, max_height)
                  : ml::IsAmmoLines(lines) ? ml::RasterizeAmmoLines(lines, max_width, max_height)
                                           : ml::RasterizePlain(lines, max_width, max_height);
  Pixels out;
  out.width = img.width;
  out.height = img.height;
  out.rgba = std::move(img.rgba);
  return out;
}

}  // namespace menu
}  // namespace quest_xr
