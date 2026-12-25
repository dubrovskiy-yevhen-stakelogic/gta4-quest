// VR-FIXW P.4: the game's own aim reticle and its full-screen sniper scope overlay are not drawn while OUR VR aim owns
// the weapon: WEAPON AIM RDR1 with a firearm / throwable in the player's hand (the NO AUTO AIM condition,
// quest/vr/gta4_vr_weapon_aim.h NoAimWant) and ON FOOT (a drive-by keeps the game's reticle: gta4_vr_weapon.cpp
// ThrowFrame sets g_want_until_ms only with g_on_foot). The rest of the HUD (radar, stars, money, ammo, weapon icon,
// help, subtitles, area / street / vehicle names) is untouched.
//
// RDR1:
//  - reticle: native\src\engine\GameXr.cpp:3572-3600 vrNativeReticle sets the mod's prevention bit on sagPlayerStates
//    while a VR-held firearm / throwable is in hand (not in a duel); lever debug.rdrvr.vr.weapon.nativereticle 1 = keep
//    the game's free-aim dot (vr/VrWeapon.h:149).
//  - scope: GameXr.cpp:3976-4011 vrNativeScopeParam switches the stock SniperScopeManager (a full-screen 2D overlay) off
//    in VR (PARAM_nonewsniperscope); the lens is vr/ScopePass instead; lever debug.rdrvr.vr.scope.native 1 = keep it
//    (vr/ScopePass.h:4-5, :44).
//
// GTA IV (TU8 guest image, base 0x82000000):
//  - the HUD widgets are registered by name by sub_82163270 (sub_821C4B90(name) -> widget id, stored in the HUD layout
//    block 0x82B39A98): HUD_WEAPON_CROSSHAIR +1260 (0x82B39F84), HUD_WEAPON_HEALTH_TARGET +1288, HUD_WEAPON_ARMOUR_TARGET
//    +1316, HUD_WEAPON_DOT +1344, HUD_WEAPON_SCOPE +1624 (0x82B3A0F0, also read by context_touch_context.cpp),
//    HUD_WEAPON_SCOPE_BIT_1..3 +1652 / +1680 / +1708 (name strings 0x820BC640..0x820BC734).
//  - the weapon HUD update sub_82160700 (generated .1:20580..) / sub_8215ED38 switch those widgets on and off
//    (sub_821C2F20 / sub_821C2FA8 on table 0x82B39990[id]); the widget pass sub_821C62C0 (.5) draws every widget by id
//    through sub_821C5480 / sub_821C5148 / sub_821C4CD8 / sub_821C58E0 / sub_821C5660 (switch on widget+8) with r3 = id
//    = gta4_aspect_hooks.cpp DrawHud. There the draw of a reticle / scope widget is skipped (the game's own state,
//    timers and the phone's HUD_WEAPON_SCOPE test stay as they are; nothing is written to the guest).
//    (The frontend path sub_821C3470, taken while byte 0x82BFA144 is set by the menu code sub_82255AF0, is not hooked:
//    not gameplay.)
//
// Levers (read by gta4_vr_weapon.cpp Refresh every 500 ms): debug.gta4.vr_native_reticle 1 = keep the game's reticle
// widgets, debug.gta4.vr_native_scope 1 = keep the game's scope overlay (RDR1's two levers). Default (unset / 0): hide.
// Log (tag GTA4Weapon, every 5 s while anything counted): "hudaim want <frames> | hidden reticle <n> scope <n> | kept
// reticle <n> scope <n> (lever) | drawn without want reticle <n> scope <n> | lever reticle <keep|hide> scope <keep|hide>".
//
// Std only; host test quest/xr/tests/quest_hud_tests.cpp (section P.4).
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>

namespace quest_hud_aim {

// ---- guest facts ----
constexpr uint32_t kLayout = 0x82B39A98u;  // HUD layout block (sub_82163270: r31 = 0x82B40000 - 25960)
constexpr uint32_t kWidgetTable = 0x82B39990u;
enum Kind : int { kNone = 0, kReticle = 1, kScope = 2 };
struct Slot {
  uint32_t offset;  // in the layout block: the widget id slot
  const char* name;
  int kind;
};
constexpr int kSlots = 8;
constexpr Slot kSlotTable[kSlots] = {
    {1260, "HUD_WEAPON_CROSSHAIR", kReticle},  {1288, "HUD_WEAPON_HEALTH_TARGET", kReticle},
    {1316, "HUD_WEAPON_ARMOUR_TARGET", kReticle}, {1344, "HUD_WEAPON_DOT", kReticle},
    {1624, "HUD_WEAPON_SCOPE", kScope},        {1652, "HUD_WEAPON_SCOPE_BIT_1", kScope},
    {1680, "HUD_WEAPON_SCOPE_BIT_2", kScope},  {1708, "HUD_WEAPON_SCOPE_BIT_3", kScope},
};
constexpr uint32_t SlotAddr(int i) { return kLayout + kSlotTable[i].offset; }
// The span the glue reads (first slot .. last slot + 4).
constexpr uint32_t kSpanFirst = kLayout + 1260;
constexpr uint32_t kSpanBytes = 1708 - 1260 + 4;
constexpr uint32_t kMaxWidgets = 64;  // the widget table holds 64 pointers (context_touch_context.cpp)

// The slots are usable once sub_82163270 filled them: every id a widget table index and all 8 different (before the
// registration they are 0 = the id of whichever widget was registered first).
inline bool SlotsValid(const uint32_t ids[kSlots]) {
  for (int i = 0; i < kSlots; ++i) {
    if (ids[i] >= kMaxWidgets) return false;
    for (int j = 0; j < i; ++j)
      if (ids[j] == ids[i]) return false;
  }
  return true;
}
// The kind of the widget `id` given the ids read from the 8 slots (kNone for anything else or unusable slots).
inline int Classify(uint32_t id, const uint32_t ids[kSlots]) {
  if (id >= kMaxWidgets || !SlotsValid(ids)) return kNone;
  for (int i = 0; i < kSlots; ++i)
    if (ids[i] == id) return kSlotTable[i].kind;
  return kNone;
}

// The want is published by the camera hook every frame it holds (until = now + kFreshMs); stale = the game's own HUD.
constexpr int64_t kFreshMs = 250;
inline bool Fresh(int64_t until_ms, int64_t now_ms) { return until_ms > 0 && now_ms < until_ms; }

enum Verdict : int { kDraw = 0, kHide = 1, kKeptLever = 2, kDrawnNoWant = 3 };
// What to do with one draw of a widget of `kind`.
inline int Decide(int kind, bool want, bool keep_reticle, bool keep_scope) {
  if (kind == kNone) return kDraw;
  if (!want) return kDrawnNoWant;
  const bool keep = kind == kReticle ? keep_reticle : keep_scope;
  return keep ? kKeptLever : kHide;
}
// A lever value: "1" keeps the game's own widget, anything else (unset, "0") hides.
inline bool LeverKeep(const char* text) { return text && text[0] == '1'; }

// ---- shared state ----
inline std::atomic<int64_t> g_want_until_ms{0};          // camera hook (main thread)
inline std::atomic<bool> g_keep_reticle{false}, g_keep_scope{false};  // Refresh (levers)
inline std::atomic<uint32_t> g_want_frames{0};           // camera hook: frames with the want
// DrawHud (render thread): [kind][verdict] counts, kind 1..2, verdict 1..3.
inline std::atomic<uint32_t> g_count[3][4] = {};
inline void Count(int kind, int verdict) {
  if (kind > 0 && kind < 3 && verdict > 0 && verdict < 4) g_count[kind][verdict].fetch_add(1, std::memory_order_relaxed);
}

struct Snapshot {
  uint32_t want = 0;
  uint32_t n[3][4] = {};
  bool keep_reticle = false, keep_scope = false;
  bool Any() const {
    if (want) return true;
    for (int k = 1; k < 3; ++k)
      for (int v = 1; v < 4; ++v)
        if (n[k][v]) return true;
    return false;
  }
};
inline Snapshot TakeSnapshot() {  // the 5 s line: read and reset
  Snapshot s;
  s.want = g_want_frames.exchange(0, std::memory_order_relaxed);
  for (int k = 1; k < 3; ++k)
    for (int v = 1; v < 4; ++v) s.n[k][v] = g_count[k][v].exchange(0, std::memory_order_relaxed);
  s.keep_reticle = g_keep_reticle.load(std::memory_order_relaxed);
  s.keep_scope = g_keep_scope.load(std::memory_order_relaxed);
  return s;
}
inline int FormatLine(char* out, size_t n, const Snapshot& s) {
  return std::snprintf(out, n,
                       "hudaim want %u | hidden reticle %u scope %u | kept reticle %u scope %u (lever) | drawn without "
                       "want reticle %u scope %u | lever reticle %s scope %s",
                       s.want, s.n[kReticle][kHide], s.n[kScope][kHide], s.n[kReticle][kKeptLever],
                       s.n[kScope][kKeptLever], s.n[kReticle][kDrawnNoWant], s.n[kScope][kDrawnNoWant],
                       s.keep_reticle ? "keep" : "hide", s.keep_scope ? "keep" : "hide");
}

}  // namespace quest_hud_aim
