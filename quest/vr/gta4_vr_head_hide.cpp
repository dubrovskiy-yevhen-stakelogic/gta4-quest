// HEAD-HIDE FULL: the player's head collapsed at the consumer of the skeleton, grmMatrixSet::Update sub_828CB038 (r3
// set, r4 crSkeleton, r5 build skin matrices, r6 store bone 0's position at set + 16) - the GTA IV site of RDR1's hook
// C (VrBody.h matrixSetHook). Logic and the output layout: gta4_vr_head_hide_logic.h.
//
// Switch: VR menu WORLD > HEAD HIDE PATH (key "head_hide_path": 0 OLD = only the HideHead after the skeleton update, 1
// MATRIX SET = HideHead AND this hook on top). Default 0 (quest_menu.cpp, the one place). Unattended override: setprop
// debug.gta4.head_hide_path 0 / 1 (polled once a second; unset = the menu). HIDE HEAD OFF disables both.
// The effective path, HIDE HEAD and the player's crSkeletonData are cached by Gta4VrHeadHideNotePlayerUpdate (game thread,
// every player skeleton update, called from HideHead): with path 0 the hook is one relaxed load + the original call.
// gta4_vr::ExternalView() (gta4_vr_view_mode.h, written by the camera / ejection track) leaves the head drawn.
//
// Log (tag GTA4Head): "head hide path: ..." once at the first player update and on every change (menu value, the
// property, the effective path); "head matset: ..." every 5 s while path 1 is effective (see MaybeLog), also when the
// player's set never arrived (player 0).
//
// C3:
//  - HEAD SHADOW (VR menu WORLD > HEAD SHADOW, key head_shadow, default OFF; debug.gta4.head_shadow 0 / 1 wins): on the
//    MATRIX SET path the player's set is built WHOLE (the bones HideHead collapsed re-expanded for that one build) and
//    the collapsed head rows go to a slot ring; the eye draws' skin uploads (sub_828E57B0 -> sub_828BFE48) and
//    bone-attached models (sub_828CAF58) take them, the sun shadow / reflections / mirror keep the head (RDR1 VrBody.h
//    HEAD SHADOW). Logic + citations: gta4_vr_head_shadow_logic.h. debug.gta4.head_shadow_phases "17 19 20 21 36"
//    (default) = the retail phases that keep the head whole. Log "head shadow: ..." every 5 s while it renders.
//  - HEAD SHOW (VR menu WORLD > HEAD SHOW, key head_show: KNOCK-DOWN ONLY = today, RDR1 = the distance rule always;
//    debug.gta4.vr_head_show 0 / 1 wins): Gta4VrHeadShowStep below, logic gta4_vr_head_show_logic.h; the verdict
//    gta4_vr::HeadShown() makes the head hiding treat the frame like the external view. Log "head show 5 s: ...".
#include <android/log.h>
#include <sys/system_properties.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "gta4_gpu_pass_context.h"  // C3 HEAD SHADOW: gta4::gpu_pass::quest_phase / quest_observe_extra
#include "gta4_init.h"
#include "gta4_vr_arm_hookb.h"  // IK4 hook B: g_mode (site C)
#include "gta4_vr_head_hide_logic.h"
#include "gta4_vr_head_shadow_logic.h"
#include "gta4_vr_head_show.h"
#include "gta4_vr_head_show_logic.h"
#include "gta4_vr_car_phone.h"
#include "gta4_vr_player.h"
#include "gta4_vr_view_mode.h"
#include "quest_menu.h"
#include "xr_cutscene_logic.h"  // CUTSCENE FP: quest_cutscene::g_cs_skeleton (the cutscene Niko)

void Gta4VrHookBMatrixSet(uint8_t* base, uint32_t skeleton, uint32_t lr);  // gta4_vr_ik.cpp (IK4 hook B site C)
void Gta4VrCsNikoCollapse(uint8_t* base, uint32_t skeleton, uint32_t bones, bool update_site);  // gta4_vr_ik.cpp (CUTSCENE FP)

namespace {

float LoadF(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  v = __builtin_bswap32(v);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
void StoreF(uint8_t* p, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  v = __builtin_bswap32(v);
  std::memcpy(p, &v, 4);
}
uint32_t Load32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}
uint16_t Load16(const uint8_t* p) {
  uint16_t v;
  std::memcpy(&v, p, 2);
  return __builtin_bswap16(v);
}

// Cached by the game thread (NotePlayerUpdate).
std::atomic<int> g_path{0};             // effective path (menu or debug.gta4.head_hide_path)
std::atomic<bool> g_hide_on{true};      // menu HIDE HEAD (refreshed every player update while path 1)
std::atomic<uint32_t> g_last_skel_data{0};  // the player's crSkeletonData (path 1 only, else 0)

// Counters (exchanged by the 5 s line).
std::atomic<uint32_t> g_verdict[gta4_vr_head_hide::kVerdicts];        // the published player skeleton
std::atomic<uint32_t> g_stale_verdict[gta4_vr_head_hide::kVerdicts];  // another pointer with the player's data
std::atomic<uint32_t> g_bones_collapsed{0}, g_stale_bones{0};
std::atomic<uint32_t> g_calls{0}, g_player_calls{0}, g_stale_calls{0}, g_updates{0};
std::atomic<uint32_t> g_src_entry{0}, g_src_buffer{0};  // applied player sets by pivot source
std::atomic<int32_t> g_last_first{-1}, g_last_end{-1};
std::atomic<bool> g_last_subtree{false};
std::atomic<int64_t> g_next_log{0};

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// ---- C3 HEAD SHADOW state ----
namespace hs = gta4_vr_head_shadow;
std::atomic<bool> g_shadow_live{false};      // game thread: hook C builds whole sets + publishes slots
std::atomic<bool> g_shadow_render{false};    // render hooks patch (stays on 1 s after the last publish)
std::atomic<bool> g_shadow_fallen{false};    // RDR1 fallback tripped (misses); cleared on a menu / property change
std::atomic<uint64_t> g_whole_mask{hs::kDefaultWholeMask};
std::atomic<int64_t> g_last_publish_ms{0};
hs::Ring g_ring;
std::mutex g_saved_mutex;  // HideHead (After) vs hook C (re-expand)
hs::Saved g_saved;         // under g_saved_mutex
int64_t g_saved_ms = 0;    // under g_saved_mutex
// counters (5 s line)
std::atomic<uint32_t> g_sh_captured{0}, g_sh_restored_bones{0}, g_sh_rerun{0}, g_sh_noexpand{0};
std::atomic<uint32_t> g_sh_late_bones{0};  // Of the re-expanded bones, rebuilt by detection (late writer)
std::atomic<uint32_t> g_sh_up_eye{0}, g_sh_up_whole{0}, g_sh_up_rows{0}, g_sh_up_bad{0};
std::atomic<uint32_t> g_sh_at_eye{0}, g_sh_at_whole{0}, g_sh_at_other{0}, g_sh_at_lr{0};
std::atomic<uint64_t> g_sh_hits{0}, g_sh_misses{0};  // since the last live switch (fallback rule)
std::atomic<uint32_t> g_sh_miss5{0};
std::array<std::atomic<uint32_t>, 48> g_sh_phase{};  // player skin uploads per retail phase (47 = unknown)
// census: EVERY skinned geometry upload (sub_828E57B0, any set) per retail phase while HEAD SHADOW renders - proves the
// phase decode sees the sun shadow p21 at all (NPC peds) when the player's p21 count is 0 (in a vehicle, at night).
std::array<std::atomic<uint32_t>, 48> g_sh_skin_phase{};
std::atomic<uint32_t> g_sh_forget_self{0}, g_sh_forget_npc{0};  // ring slots dropped by Ring::Forget
// The head of each captured build as the game left the set (= what the whole phases upload): whole / still
// collapsed / odd (gta4_vr_head_shadow_logic.h ClassifyBuiltHead), the small-axis bones summed and OR'ed as a mask
// relative to the range's first bone.
std::array<std::atomic<uint32_t>, 3> g_sh_built{};
std::atomic<uint32_t> g_sh_small{0};
std::atomic<uint64_t> g_sh_small_mask{0};
std::atomic<int64_t> g_sh_next_log{0};
// "<prefix>N:M" for every non-zero slot of `counts` (exchanged to 0); returns the length written.
size_t PhaseList(std::array<std::atomic<uint32_t>, 48>& counts, char prefix, char* out, size_t size) {
  size_t at = 0;
  out[0] = 0;
  for (uint32_t p = 0; p < counts.size(); ++p) {
    const uint32_t n = counts[p].exchange(0, std::memory_order_relaxed);
    if (n && at + 16 < size) at += size_t(std::snprintf(out + at, size - at, " %c%u:%u", prefix, p, n));
  }
  return at;
}

void ShadowMaybeLog() {
  const int64_t now = NowMs();
  int64_t next = g_sh_next_log.load(std::memory_order_relaxed);
  if (now < next || !g_sh_next_log.compare_exchange_strong(next, now + 5000, std::memory_order_relaxed)) return;
  char phases[48 * 14], skins[48 * 14];
  const size_t at = PhaseList(g_sh_phase, 'p', phases, sizeof(phases));
  const size_t at_skin = PhaseList(g_sh_skin_phase, 's', skins, sizeof(skins));
  // "forget" and "skin all" appended at the end (the parsers read the fields before them unchanged)
  __android_log_print(ANDROID_LOG_INFO, "GTA4Head",
                      "head shadow: live %d render %d fallback %d whole mask %llx | build captured %u re-expanded "
                      "bones %u no re-expand %u refused re-run %u | uploads eye %u (rows %u) whole %u miss %u bad %u | "
                      "phases%s | attach eye %u whole %u other bone %u (last lr %08X) | hits %llu misses %llu | "
                      "forget self %u npc %u | skin all%s | built head whole %u collapsed %u odd %u small bones %u "
                      "(mask %llx) | re-expanded by detection %u",
                      int(g_shadow_live.load(std::memory_order_relaxed)),
                      int(g_shadow_render.load(std::memory_order_relaxed)),
                      int(g_shadow_fallen.load(std::memory_order_relaxed)),
                      (unsigned long long)g_whole_mask.load(std::memory_order_relaxed),
                      g_sh_captured.exchange(0, std::memory_order_relaxed),
                      g_sh_restored_bones.exchange(0, std::memory_order_relaxed),
                      g_sh_noexpand.exchange(0, std::memory_order_relaxed),
                      g_sh_rerun.exchange(0, std::memory_order_relaxed), g_sh_up_eye.exchange(0, std::memory_order_relaxed),
                      g_sh_up_rows.exchange(0, std::memory_order_relaxed),
                      g_sh_up_whole.exchange(0, std::memory_order_relaxed),
                      g_sh_miss5.exchange(0, std::memory_order_relaxed), g_sh_up_bad.exchange(0, std::memory_order_relaxed),
                      at ? phases : " none", g_sh_at_eye.exchange(0, std::memory_order_relaxed),
                      g_sh_at_whole.exchange(0, std::memory_order_relaxed),
                      g_sh_at_other.exchange(0, std::memory_order_relaxed), g_sh_at_lr.load(std::memory_order_relaxed),
                      (unsigned long long)g_sh_hits.load(std::memory_order_relaxed),
                      (unsigned long long)g_sh_misses.load(std::memory_order_relaxed),
                      g_sh_forget_self.exchange(0, std::memory_order_relaxed),
                      g_sh_forget_npc.exchange(0, std::memory_order_relaxed), at_skin ? skins : " none",
                      g_sh_built[hs::kBuiltWhole].exchange(0, std::memory_order_relaxed),
                      g_sh_built[hs::kBuiltCollapsed].exchange(0, std::memory_order_relaxed),
                      g_sh_built[hs::kBuiltOdd].exchange(0, std::memory_order_relaxed),
                      g_sh_small.exchange(0, std::memory_order_relaxed),
                      (unsigned long long)g_sh_small_mask.exchange(0, std::memory_order_relaxed),
                      g_sh_late_bones.exchange(0, std::memory_order_relaxed));
}
// A slot whose rows changed since the capture (RDR1 headFill miss): count; > 30 and > 10 % of the hits -> fallback.
void ShadowMiss() {
  g_sh_miss5.fetch_add(1, std::memory_order_relaxed);
  const uint64_t m = g_sh_misses.fetch_add(1, std::memory_order_relaxed) + 1;
  if (hs::FallBack(g_sh_hits.load(std::memory_order_relaxed), m) &&
      !g_shadow_fallen.exchange(true, std::memory_order_relaxed))
    __android_log_print(ANDROID_LOG_WARN, "GTA4Head",
                        "head shadow FALLBACK: %llu misses vs %llu hits (rows changed after the capture): the set is "
                        "collapsed in place again (MATRIX SET) until HEAD SHADOW is switched",
                        (unsigned long long)m, (unsigned long long)g_sh_hits.load(std::memory_order_relaxed));
}
// The rows of `set` as an eye draw should see them: false = not the player's captured set / a whole phase / a miss.
// count_upload: a skin upload (per-phase census) or an attachment read.
bool ShadowEyeRows(const uint8_t* base, uint32_t set, hs::View& v, bool upload, bool& whole) {
  whole = false;
  if (!g_ring.Find(set, v)) return false;
  const uint32_t phase = gta4::gpu_pass::quest_phase;
  if (upload) g_sh_phase[phase < 47 ? phase : 47].fetch_add(1, std::memory_order_relaxed);
  if (!hs::EyePhase(phase, g_whole_mask.load(std::memory_order_relaxed))) {
    whole = true;
    return false;
  }
  uint32_t set_bones;
  std::memcpy(&set_bones, base + set, 4);
  set_bones = __builtin_bswap32(set_bones);
  if (set_bones < v.end || set_bones > 1024) {
    ShadowMiss();
    return false;
  }
  if (hs::RowsHash(base + set + 16, base + set + 32 + hs::kRowBytes * v.first, v.end - v.first) != v.whole_hash) {
    ShadowMiss();
    return false;
  }
  g_sh_hits.fetch_add(1, std::memory_order_relaxed);
  return true;
}
thread_local uint32_t t_skin_set = 0, t_skin_geom = 0;  // inside sub_828E57B0 (render thread)

void MaybeLog() {
  const int64_t now = NowMs();
  int64_t next = g_next_log.load(std::memory_order_relaxed);
  if (now < next || !g_next_log.compare_exchange_strong(next, now + 5000, std::memory_order_relaxed)) return;
  using namespace gta4_vr_head_hide;
  uint32_t v[kVerdicts], s[kVerdicts];
  uint32_t stale_refuse = 0;
  for (int i = 0; i < kVerdicts; ++i) {
    v[i] = g_verdict[i].exchange(0, std::memory_order_relaxed);
    s[i] = g_stale_verdict[i].exchange(0, std::memory_order_relaxed);
    if (i != kApply) stale_refuse += s[i];
  }
  __android_log_print(ANDROID_LOG_INFO, "GTA4Head",
                      "head matset: player updates %u calls %u player %u stale %u | apply %u (bones %u, q from entry "
                      "%u buffer %u) | refuse off %u third %u external %u norange %u badset %u nooffset %u badpivot %u "
                      "moved %u | stale apply %u (bones %u) refuse %u (stalefar %u third %u external %u) | range "
                      "[%d,%d) %s",
                      g_updates.exchange(0, std::memory_order_relaxed), g_calls.exchange(0, std::memory_order_relaxed),
                      g_player_calls.exchange(0, std::memory_order_relaxed),
                      g_stale_calls.exchange(0, std::memory_order_relaxed), v[kApply],
                      g_bones_collapsed.exchange(0, std::memory_order_relaxed),
                      g_src_entry.exchange(0, std::memory_order_relaxed),
                      g_src_buffer.exchange(0, std::memory_order_relaxed), v[kOff], v[kNotFirstPerson], v[kExternal],
                      v[kNoRange], v[kBadSet], v[kNoOffset], v[kBadPivot], v[kPivotMoved], s[kApply],
                      g_stale_bones.exchange(0, std::memory_order_relaxed), stale_refuse, s[kStaleFar],
                      s[kNotFirstPerson], s[kExternal], g_last_first.load(std::memory_order_relaxed),
                      g_last_end.load(std::memory_order_relaxed),
                      g_last_subtree.load(std::memory_order_relaxed) ? "subtree" : "fallback");
}

// The bone buffer sub_828CB038 (loc_828CB0E8) / sub_828D55C0 / sub_828D5A58 read: *(*(skel + 24) + 8 * u16(skel + 34)).
uint32_t BoneBuffer(const uint8_t* base, uint32_t skeleton) {
  const uint32_t buffers = Load32(base + skeleton + 24);
  return buffers ? Load32(base + buffers + 8u * Load16(base + skeleton + 34)) : 0;
}
void BonePos(const uint8_t* base, uint32_t bones, int i, float p[3]) {
  for (int k = 0; k < 3; ++k) p[k] = LoadF(base + bones + 64u * uint32_t(i) + 48 + 4 * k);
}

struct Pre {  // skin source only: the neck / head the build is about to read
  uint32_t bones = 0;
  float neck[3] = {0, 0, 0}, head[3] = {0, 0, 0};
  bool neck_ok = false, head_ok = false;
};

}  // namespace

// Game thread, every player skeleton update (HideHead in gta4_vr_ik.cpp, also on the OLD path).
void Gta4VrHeadHideNotePlayerUpdate(uint8_t* base, uint32_t skeleton) {
  static int64_t next_poll = 0;
  static int last_menu = -1, last_path = -1;
  static char last_prop[PROP_VALUE_MAX] = "?";
  const int64_t now = NowMs();
  if (now >= next_poll) {
    next_poll = now + 1000;
    const int menu = quest_xr::menu::Setting("head_hide_path", 0);
    char prop[PROP_VALUE_MAX] = {0};
    if (__system_property_get("debug.gta4.head_hide_path", prop) <= 0) prop[0] = 0;
    const int path = gta4_vr_head_hide::EffectivePath(menu, prop);
    if (menu != last_menu || path != last_path || std::strcmp(prop, last_prop) != 0) {
      __android_log_print(ANDROID_LOG_WARN, "GTA4Head",
                          "head hide path: menu head_hide_path %d (vr_settings.txt / VR menu WORLD > HEAD HIDE PATH), "
                          "debug.gta4.head_hide_path '%s' -> effective %d %s",
                          menu, prop, path, path == 1 ? "MATRIX SET (+ old skeleton collapse)" : "OLD");
      last_menu = menu;
      last_path = path;
      std::strncpy(last_prop, prop, sizeof(last_prop) - 1);
    }
    g_path.store(path, std::memory_order_relaxed);
    // C3 HEAD SHADOW: the menu key / property, the whole-phase list; live only on the MATRIX SET path, not after a
    // fallback (cleared by any change of the menu value or the property).
    static int last_sh_menu = -1, last_sh = -1;
    static char last_sh_prop[PROP_VALUE_MAX] = "?";
    const int sh_menu = quest_xr::menu::Setting("head_shadow", 0);
    char sh_prop[PROP_VALUE_MAX] = {0};
    if (__system_property_get("debug.gta4.head_shadow", sh_prop) <= 0) sh_prop[0] = 0;
    const int sh = gta4_vr_head_shadow::EffectiveShadow(sh_menu, sh_prop);
    char ph_prop[PROP_VALUE_MAX] = {0};
    if (__system_property_get("debug.gta4.head_shadow_phases", ph_prop) <= 0) ph_prop[0] = 0;
    g_whole_mask.store(gta4_vr_head_shadow::ParsePhases(ph_prop, gta4_vr_head_shadow::kDefaultWholeMask),
                       std::memory_order_relaxed);
    if (sh_menu != last_sh_menu || std::strcmp(sh_prop, last_sh_prop) != 0) {
      g_shadow_fallen.store(false, std::memory_order_relaxed);
      g_sh_hits.store(0, std::memory_order_relaxed);
      g_sh_misses.store(0, std::memory_order_relaxed);
    }
    const bool live = gta4_vr_head_shadow::ShadowLive(path, sh, g_shadow_fallen.load(std::memory_order_relaxed));
    if (sh_menu != last_sh_menu || sh != last_sh || std::strcmp(sh_prop, last_sh_prop) != 0 ||
        live != g_shadow_live.load(std::memory_order_relaxed)) {
      __android_log_print(ANDROID_LOG_WARN, "GTA4Head",
                          "head shadow: menu head_shadow %d (VR menu WORLD > HEAD SHADOW), debug.gta4.head_shadow '%s' "
                          "-> %d, path %d, fallback %d -> live %d | whole phases '%s' mask %llx",
                          sh_menu, sh_prop, sh, path, int(g_shadow_fallen.load(std::memory_order_relaxed)), int(live),
                          ph_prop, (unsigned long long)g_whole_mask.load(std::memory_order_relaxed));
      last_sh_menu = sh_menu;
      last_sh = sh;
      std::strncpy(last_sh_prop, sh_prop, sizeof(last_sh_prop) - 1);
    }
    g_shadow_live.store(live, std::memory_order_relaxed);
    // the render side stays on 1 s after the last publish (sets built whole are still in flight)
    const bool render = live || now - g_last_publish_ms.load(std::memory_order_relaxed) < 1000;
    g_shadow_render.store(render, std::memory_order_relaxed);
    gta4::gpu_pass::quest_observe_extra.store(render, std::memory_order_relaxed);
  }
  if (g_shadow_render.load(std::memory_order_relaxed)) ShadowMaybeLog();
  if (g_path.load(std::memory_order_relaxed) != 1) {
    if (g_last_skel_data.load(std::memory_order_relaxed)) g_last_skel_data.store(0, std::memory_order_relaxed);
    return;
  }
  g_hide_on.store(quest_xr::menu::Setting("hide_head", 1) != 0, std::memory_order_relaxed);
  g_last_skel_data.store(skeleton ? Load32(base + skeleton + 4) : 0u, std::memory_order_relaxed);
  g_updates.fetch_add(1, std::memory_order_relaxed);
  MaybeLog();  // here too: the line appears even when the player's set never reaches the hook (player 0)
}

// C3 HEAD SHADOW: HideHead's bytes around its collapse (game thread). Staging first, published under the mutex by After.
namespace {
hs::Saved g_staging;  // game thread (HideHead) only
bool g_staging_open = false;
}  // namespace
void Gta4VrHeadShadowBefore(const uint8_t* base, uint32_t skeleton, uint32_t globals, int first, int end) {
  g_staging_open = false;
  if (!g_shadow_live.load(std::memory_order_relaxed) || !globals || first < 0 || end <= first ||
      end - first > hs::kMaxRows)
    return;
  g_staging.globals = globals;
  g_staging.skeleton = skeleton;
  g_staging.first = first;
  g_staging.end = end;
  std::memcpy(g_staging.whole, base + globals + hs::kBoneBytes * uint32_t(first), hs::kBoneBytes * uint32_t(end - first));
  g_staging_open = true;
}
void Gta4VrHeadShadowAfter(const uint8_t* base) {
  if (!g_staging_open) return;
  g_staging_open = false;
  std::memcpy(g_staging.collapsed, base + g_staging.globals + hs::kBoneBytes * uint32_t(g_staging.first),
              hs::kBoneBytes * uint32_t(g_staging.end - g_staging.first));
  std::lock_guard<std::mutex> lock(g_saved_mutex);
  g_saved.globals = g_staging.globals;
  g_saved.skeleton = g_staging.skeleton;
  g_saved.first = g_staging.first;
  g_saved.end = g_staging.end;
  const size_t n = hs::kBoneBytes * size_t(g_staging.end - g_staging.first);
  std::memcpy(g_saved.whole, g_staging.whole, n);
  std::memcpy(g_saved.collapsed, g_staging.collapsed, n);
  g_saved_ms = NowMs();
}

void Gta4VrCarPhoneSkinned(const uint8_t* base);  // gta4_vr_ik.cpp
extern "C" void sub_828CB038(PPCContext& ctx, uint8_t* base) {
  if (gta4_vr_carphone::InHand() && ctx.r4.u32 &&
      ctx.r4.u32 == gta4_quest_vr::g_player_skeleton.load(std::memory_order_relaxed)) [[unlikely]]
    Gta4VrCarPhoneSkinned(base);  // statistics only
  // CUTSCENE FP: the cutscene Niko's bone buffer collapsed right before this build reads it (FIRST PERSON on his
  // head; off: one relaxed load + compare). Then the set is built as usual below (his skeleton is not the player's; a
  // "stale" verdict refuses outside gameplay first person).
  if (ctx.r4.u32 && ctx.r4.u32 == quest_cutscene::g_cs_skeleton.load(std::memory_order_relaxed))
    Gta4VrCsNikoCollapse(base, ctx.r4.u32, BoneBuffer(base, ctx.r4.u32), false);
  // IK4 hook B site C (debug.gta4.vr_arm_hookb, default 0: one relaxed load): the player's matrix set build is about to
  // read the bone buffer: census sequence point, buffer vs skel+20, mode 6 re-asserts the arms here.
  if (gta4_vr_hookb::g_mode.load(std::memory_order_relaxed) > 0) {
    const uint32_t skel = ctx.r4.u32;
    if (skel && skel == gta4_quest_vr::g_player_skeleton.load(std::memory_order_relaxed))
      Gta4VrHookBMatrixSet(base, skel, uint32_t(ctx.lr));
  }
  if (g_path.load(std::memory_order_relaxed) != 1) {  // OLD path: pass through
    __imp__sub_828CB038(ctx, base);
    return;
  }
  using namespace gta4_quest_vr;
  using namespace gta4_vr_head_hide;
  const uint32_t set = ctx.r3.u32;
  const uint32_t skeleton = ctx.r4.u32;
  const bool skin = (ctx.r5.u32 & 0xFF) != 0;            // clrlwi r10,r5,24 (71.cpp:4450)
  const bool offset_stored = (ctx.r6.u32 & 0xFF) != 0;   // clrlwi r11,r28,24 (71.cpp:4547)
  g_calls.fetch_add(1, std::memory_order_relaxed);
  const uint32_t player_skel = g_player_skeleton.load(std::memory_order_relaxed);
  const bool player = skeleton && player_skel && skeleton == player_skel;
  bool stale = false;
  uint32_t data = 0;
  if (skeleton && player_skel) {
    data = Load32(base + skeleton + 4);  // the original's first read (lwz r11,4(r3))
    if (!player) {
      // The player's crSkeletonData on another skeleton pointer (frag / ragdoll swap, model switch before the cheats
      // tick republishes). Collapsed too, if its neck is near the player's last head.
      const uint32_t mine = g_last_skel_data.load(std::memory_order_relaxed);
      stale = mine && data == mine;
    }
  }
  if (!player && !stale) {
    // Another ped's set on a pool address the player's capture once used: the old slot is void (not a miss).
    if (g_shadow_render.load(std::memory_order_relaxed) && g_ring.Has(set))
      g_sh_forget_npc.fetch_add(uint32_t(g_ring.Forget(set)), std::memory_order_relaxed);
    __imp__sub_828CB038(ctx, base);
    return;
  }
  (stale ? g_stale_calls : g_player_calls).fetch_add(1, std::memory_order_relaxed);

  // C3 HEAD SHADOW (player only): re-expand the bones HideHead collapsed (still holding exactly its bytes) for this one
  // build: the set comes out WHOLE; collapsed back right after (PutBack below). also the bones a late writer rewrote on
  // top of the collapse (on foot: every set was built collapsed) - hs::Reexpand.
  const bool shadow = !stale && g_shadow_live.load(std::memory_order_relaxed);
  std::unique_lock<std::mutex> saved_lock(g_saved_mutex, std::defer_lock);
  static bool restored[hs::kMaxRows];                            // under g_saved_mutex
  static uint8_t backup[hs::kMaxRows * hs::kBoneBytes];          // under g_saved_mutex
  static int parents[hs::kMaxRows];                              // under g_saved_mutex
  int n_restored = 0;
  uint32_t expand_bones = 0;
  // A player build that will not publish (HEAD SHADOW not live, a stale pointer) overwrites the set at `set`: its old
  // slot is void (the set is collapsed in place - no slot, no miss). An apply publishes anew (the newest slot wins); a
  // refused verdict drops the address below.
  if (!shadow && g_shadow_render.load(std::memory_order_relaxed) && g_ring.Has(set))
    g_sh_forget_self.fetch_add(uint32_t(g_ring.Forget(set)), std::memory_order_relaxed);
  if (shadow) {
    saved_lock.lock();
    expand_bones = BoneBuffer(base, skeleton);
    const int64_t age = NowMs() - g_saved_ms;
    if (g_saved.valid() && g_saved.skeleton == skeleton && expand_bones && expand_bones == g_saved.globals &&
        age >= 0 && age < 500) {
      // the parent table (crSkeletonData + 4, u32 per bone: sub_828D5D90 G71:33436 / ReadParentTable)
      // (unreadable -> -2 for all: Reexpand places each bone under the range's first bone, rigid with the neck)
      const auto guest = [](uint32_t a) { return a != 0 && a < 0xF0000000u; };
      const uint32_t sdata = Load32(base + skeleton + 4);
      const uint32_t ptab = guest(sdata) ? Load32(base + sdata + 4) : 0u;
      const uint32_t nbones = guest(sdata) ? Load16(base + sdata + 20) : 0u;
      for (int i = g_saved.first; i < g_saved.end; ++i)
        parents[i - g_saved.first] = guest(ptab) && uint32_t(i) < nbones && nbones <= 256u
                                         ? int(int32_t(Load32(base + ptab + 4u * uint32_t(i))))
                                         : -2;
      int late = 0;
      n_restored = hs::Reexpand(base + expand_bones, g_saved, parents, backup, restored, &late);
      g_sh_restored_bones.fetch_add(uint32_t(n_restored), std::memory_order_relaxed);
      g_sh_late_bones.fetch_add(uint32_t(late), std::memory_order_relaxed);
    } else {
      g_sh_noexpand.fetch_add(1, std::memory_order_relaxed);
    }
    // Held through the build and the publish: `restored`, `rows` and the ring's single writer stay serialised even if
    // two threads ever build the player's set at once (HideHead's After waits for it: microseconds).
  }
  const uint64_t in_r3 = ctx.r3.u64, in_r4 = ctx.r4.u64, in_r5 = ctx.r5.u64, in_r6 = ctx.r6.u64;

  const int neck = g_ik_index[kIkNeck].load(std::memory_order_relaxed);
  const int head = g_ik_index[kIkHead].load(std::memory_order_relaxed);
  const int clavicle = g_ik_index[kIkArm0].load(std::memory_order_relaxed);
  const uint32_t skeleton_bones = data ? Load16(base + data + 20) : 0;  // lhz r29,20(r11)
  const Range range = ChooseRange(g_collapse_first.load(std::memory_order_relaxed),
                                  g_collapse_end.load(std::memory_order_relaxed), neck, head, clavicle,
                                  int(skeleton_bones));
  const int pivot_bone = range.valid() ? range.first : -1;  // the neck (subtree root or fallback first)
  const bool head_in = head > pivot_bone && uint32_t(head) < skeleton_bones;
  const PivotSource source = ChoosePivotSource(skin, offset_stored);

  // Skin source: the neck / head as the build is about to read them.
  Pre pre;
  if (source == kQFromBufferMinusOffset && pivot_bone >= 0 && uint32_t(pivot_bone) < skeleton_bones) {
    pre.bones = BoneBuffer(base, skeleton);
    if (pre.bones) {
      BonePos(base, pre.bones, pivot_bone, pre.neck);
      pre.neck_ok = true;
      if (head_in) {
        BonePos(base, pre.bones, head, pre.head);
        pre.head_ok = true;
      }
    }
  }

  __imp__sub_828CB038(ctx, base);

  Inputs in;
  in.enabled = g_hide_on.load(std::memory_order_relaxed);
  in.first_person = g_first_person.load(std::memory_order_relaxed);
  in.external = gta4_vr::HeadDrawn();  // C3: the external view or HEAD SHOW (= ExternalView with HEAD SHOW off)
  in.range = range;
  in.source = source;
  in.skeleton_bones = skeleton_bones;
  in.set = set;
  in.set_bones = set ? Load32(base + set) : 0;  // the count sub_828CB038 flushes (lwz r11,0(r27))
  const uint32_t bones = BoneBuffer(base, skeleton);
  if (!bones) in.set = 0;  // -> kBadSet
  // Every read below is inside min(set count, skeleton bones) once Decide passes kBadSet; before that only when bounded.
  const bool readable = in.set && range.valid() && uint32_t(range.end) <= in.set_bones &&
                        uint32_t(range.end) <= skeleton_bones;
  auto entry = [&](int i) { return base + set + 32 + 48u * uint32_t(i); };
  float q[3] = {0, 0, 0};
  if (readable) {
    if (source == kQFromNeckEntry) {
      // q = the neck entry's own w (d_neck - s); head sanity from the head entry's w (same offset s).
      for (int r = 0; r < 3; ++r) in.neck[r] = LoadF(entry(pivot_bone) + 16 * r + 12);
      if (head_in && uint32_t(head) < in.set_bones) {
        for (int r = 0; r < 3; ++r) in.head[r] = LoadF(entry(head) + 16 * r + 12);
        in.head_known = true;
      }
      for (int r = 0; r < 3; ++r) q[r] = in.neck[r];
    } else if (source == kQFromBufferMinusOffset) {
      BonePos(base, bones, pivot_bone, in.neck);
      if (head_in) {
        BonePos(base, bones, head, in.head);
        in.head_known = true;
      }
      in.pivot_moved = !pre.neck_ok || pre.bones != bones || std::memcmp(pre.neck, in.neck, sizeof(in.neck)) != 0 ||
                       pre.head_ok != in.head_known ||
                       (in.head_known && std::memcmp(pre.head, in.head, sizeof(in.head)) != 0);
      for (int r = 0; r < 3; ++r) q[r] = in.neck[r] - LoadF(base + set + 16 + 4 * r);
    }
    if (stale) {
      in.stale = true;
      BonePos(base, bones, pivot_bone, in.stale_neck_world);  // world (the skeleton's globals)
      in.player_head_known = g_head_collapsed.load(std::memory_order_relaxed);  // g_head_world from this update chain
      for (int k = 0; k < 3; ++k) in.player_head_world[k] = g_head_world[k].load(std::memory_order_relaxed);
    }
  }
  const Verdict v = Decide(in);
  (stale ? g_stale_verdict : g_verdict)[v].fetch_add(1, std::memory_order_relaxed);
  if (shadow) {
    if (v == kApply) {
      // The set stays whole; the collapsed rows of [first, end) go to the slot ring (RDR1 publishHeadSlot).
      static uint8_t rows[hs::kMaxRows * hs::kRowBytes];  // player builds only (hook C runs on one thread at a time)
      const uint32_t nr = uint32_t(range.end - range.first);
      std::memcpy(rows, entry(range.first), size_t(nr) * hs::kRowBytes);
      {  // diagnostic: the set as built (whole phases upload it untouched) - whole at the neck and the head?
        const bool head_row = head_in && head >= range.first && head < range.end;
        const hs::BuiltHead bh = hs::ClassifyBuiltHead(
            rows, head_row ? rows + hs::kRowBytes * uint32_t(head - range.first) : nullptr);
        g_sh_built[bh].fetch_add(1, std::memory_order_relaxed);
        const uint64_t small = hs::SmallAxisMask(rows, nr);
        g_sh_small.fetch_add(uint32_t(__builtin_popcountll(small)), std::memory_order_relaxed);
        g_sh_small_mask.fetch_or(small, std::memory_order_relaxed);
      }
      const uint64_t whole_hash = hs::RowsHash(base + set + 16, entry(range.first), nr);
      const bool from_entry = source == kQFromNeckEntry;
      const int n = CollapseSetQ(
          range, in.neck, q,
          [&](int i, float r[12]) {
            for (int k = 0; k < 12; ++k) r[k] = LoadF(rows + hs::kRowBytes * uint32_t(i - range.first) + 4 * k);
          },
          [&](int i, const float r[12]) {
            for (int k = 0; k < 12; ++k) StoreF(rows + hs::kRowBytes * uint32_t(i - range.first) + 4 * k, r[k]);
          },
          [&](int i, float p[3]) {  // the fallback 0.4 m filter reads the whole set / bone buffer (as the in-place path)
            if (from_entry) {
              for (int r = 0; r < 3; ++r) p[r] = LoadF(entry(i) + 16 * r + 12);
            } else {
              BonePos(base, bones, i, p);
            }
          });
      g_ring.Publish(set, uint32_t(range.first), uint32_t(range.end), whole_hash, rows);
      g_last_publish_ms.store(NowMs(), std::memory_order_relaxed);
      g_sh_captured.fetch_add(1, std::memory_order_relaxed);
      g_bones_collapsed.fetch_add(uint32_t(n), std::memory_order_relaxed);
      (from_entry ? g_src_entry : g_src_buffer).fetch_add(1, std::memory_order_relaxed);
      g_last_first.store(range.first, std::memory_order_relaxed);
      g_last_end.store(range.end, std::memory_order_relaxed);
      g_last_subtree.store(range.subtree, std::memory_order_relaxed);
      if (n_restored) hs::PutBack(base + expand_bones, g_saved, backup, restored);
    } else {
      // Refused (HEAD SHOW / KNOCK-DOWN view shows the head, ...): the set stays as the game builds it; a slot of this
      // address from an earlier capture would turn every eye upload into a hash miss (~1000 in 5 s).
      if (g_ring.Has(set)) g_sh_forget_self.fetch_add(uint32_t(g_ring.Forget(set)), std::memory_order_relaxed);
    }
    if (v != kApply && n_restored) {
      // Refused: the set as the OLD path leaves it - the skeleton collapsed back, the original once more.
      hs::PutBack(base + expand_bones, g_saved, backup, restored);
      ctx.r3.u64 = in_r3;
      ctx.r4.u64 = in_r4;
      ctx.r5.u64 = in_r5;
      ctx.r6.u64 = in_r6;
      __imp__sub_828CB038(ctx, base);
      g_sh_rerun.fetch_add(1, std::memory_order_relaxed);
    }
    if (saved_lock.owns_lock()) saved_lock.unlock();
    MaybeLog();
    return;
  }
  if (v == kApply) {
    const bool from_entry = source == kQFromNeckEntry;
    const int n = CollapseSetQ(
        range, in.neck, q,
        [&](int i, float rows[12]) {
          for (int k = 0; k < 12; ++k) rows[k] = LoadF(entry(i) + 4 * k);
        },
        [&](int i, const float rows[12]) {
          for (int k = 0; k < 12; ++k) StoreF(entry(i) + 4 * k, rows[k]);
        },
        [&](int i, float p[3]) {  // fallback 0.4 m filter, in the space of in.neck (read before entry i is written)
          if (from_entry) {
            for (int r = 0; r < 3; ++r) p[r] = LoadF(entry(i) + 16 * r + 12);
          } else {
            BonePos(base, bones, i, p);
          }
        });
    if (stale) {
      g_stale_bones.fetch_add(uint32_t(n), std::memory_order_relaxed);
    } else {
      g_bones_collapsed.fetch_add(uint32_t(n), std::memory_order_relaxed);
      (from_entry ? g_src_entry : g_src_buffer).fetch_add(1, std::memory_order_relaxed);
      g_last_first.store(range.first, std::memory_order_relaxed);
      g_last_end.store(range.end, std::memory_order_relaxed);
      g_last_subtree.store(range.subtree, std::memory_order_relaxed);
    }
  }
  MaybeLog();
}

// ======================================= C3 HEAD SHADOW: the render side =======================================
// sub_828E57B0(geometry r3, set r4): the skin upload of one skinned geometry (G71:75203-75330). Off (no slot published in
// the last second): one relaxed load + the original.
extern "C" void sub_828E57B0(PPCContext& ctx, uint8_t* base) {
  if (!g_shadow_render.load(std::memory_order_relaxed)) {
    __imp__sub_828E57B0(ctx, base);
    return;
  }
  {  // census: every skinned upload per phase (any set; the player's own count is the "phases" field)
    const uint32_t phase = gta4::gpu_pass::quest_phase;
    g_sh_skin_phase[phase < 47 ? phase : 47].fetch_add(1, std::memory_order_relaxed);
  }
  const uint32_t prev_set = t_skin_set, prev_geom = t_skin_geom;
  t_skin_set = ctx.r4.u32;
  t_skin_geom = ctx.r3.u32;
  __imp__sub_828E57B0(ctx, base);
  t_skin_set = prev_set;
  t_skin_geom = prev_geom;
}
// sub_828BFE48(first register r3, source r4, count r5) = SetVertexShaderConstantF (sub_82A42168). From sub_828E57B0 (lr
// 0x828E5858, c64, 3 rows per bone): an eye phase's upload of the player's captured set gets the collapsed rows in its
// stack buffer (this draw only; the set is not written).
extern "C" void sub_828BFE48(PPCContext& ctx, uint8_t* base) {
  if (t_skin_set && uint32_t(ctx.lr) == hs::kSkinUploadLr && ctx.r3.u32 == hs::kSkinRegister &&
      g_ring.Has(t_skin_set)) {
    static thread_local hs::View v;
    bool whole = false;
    if (ShadowEyeRows(base, t_skin_set, v, true, whole)) {
      const uint32_t geom = t_skin_geom;
      const uint32_t count = Load16(base + geom + 62);
      const uint32_t remap = Load32(base + geom + 56);
      if (remap && count && ctx.r5.u32 == 3u * count && count <= 1024) {
        const int n = hs::PatchSkinUpload(base + ctx.r4.u32, count, base + remap, v);
        g_sh_up_eye.fetch_add(1, std::memory_order_relaxed);
        g_sh_up_rows.fetch_add(uint32_t(n), std::memory_order_relaxed);
      } else {
        g_sh_up_bad.fetch_add(1, std::memory_order_relaxed);
      }
    } else if (whole) {
      g_sh_up_whole.fetch_add(1, std::memory_order_relaxed);
    }
  }
  __imp__sub_828BFE48(ctx, base);
}
// sub_828CAF58(set r3, out r4, bone r5): a bone-attached model's transform from the set (G71:4269). An eye phase (or no
// decoded phase, e.g. the game thread) reading a head bone of the player's captured set gets the collapsed transform.
extern "C" void sub_828CAF58(PPCContext& ctx, uint8_t* base) {
  const uint32_t set = ctx.r3.u32, out = ctx.r4.u32;
  const int32_t bone = int32_t(ctx.r5.u32);
  const uint32_t lr = uint32_t(ctx.lr);
  __imp__sub_828CAF58(ctx, base);
  if (!g_shadow_render.load(std::memory_order_relaxed) || !g_ring.Has(set)) return;
  static thread_local hs::View v;
  bool whole = false;
  if (!ShadowEyeRows(base, set, v, false, whole)) {
    if (whole) g_sh_at_whole.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (bone < int32_t(v.first) || bone >= int32_t(v.end)) {
    g_sh_at_other.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  hs::AttachmentFromEntry(v.rows + hs::kRowBytes * uint32_t(bone - int32_t(v.first)), base + set + 16, base + out);
  g_sh_at_eye.fetch_add(1, std::memory_order_relaxed);
  g_sh_at_lr.store(lr, std::memory_order_relaxed);
}

// ======================================= C3 HEAD SHOW (camera hook thread) =======================================
namespace {
struct ShowGlue {
  gta4_vr_head_show::Machine m;
  gta4_vr_head_show::Config cfg;
  int mode = 0;
  bool prop_set = false;
  int64_t next_poll = 0, next_log = 0;
  uint32_t frames = 0, shown = 0, hat = 0, seat_off = 0;
  uint64_t shows0 = 0, hides0 = 0;
};
ShowGlue g_show;
uint64_t NowNs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}
void ShowPoll(ShowGlue& g, int64_t now) {
  if (now < g.next_poll) return;
  g.next_poll = now + 1000;
  char prop[PROP_VALUE_MAX] = {0};
  if (__system_property_get("debug.gta4.vr_head_show", prop) <= 0) prop[0] = 0;
  const int mode = gta4_vr_head_show::EffectiveMode(quest_xr::menu::Setting("head_show", 0), prop);
  g.prop_set = prop[0] != 0;
  gta4_vr_head_show::Config c{};
  char cm[PROP_VALUE_MAX] = {0}, ms[PROP_VALUE_MAX] = {0};
  if (__system_property_get("debug.gta4.vr_head_show_cm", cm) > 0) c = gta4_vr_head_show::ParseCm(c, cm);
  if (__system_property_get("debug.gta4.vr_head_show_ms", ms) > 0) c = gta4_vr_head_show::ParseMs(c, ms);
  if (mode != g.mode)
    __android_log_print(ANDROID_LOG_WARN, "GTA4Head",
                        "head show: mode %d -> %d (%s; 0 KNOCK-DOWN ONLY, 1 RDR1) cm %.0f %.0f %.0f %.0f ms %.0f %.0f "
                        "%.0f",
                        g.mode, mode, g.prop_set ? "debug.gta4.vr_head_show" : "VR menu WORLD > HEAD SHOW",
                        c.show_m * 100.0f, c.hide_m * 100.0f, c.inside_m * 100.0f, c.hat_m * 100.0f,
                        double(c.show_ns) / 1e6, double(c.hide_ns) / 1e6, double(c.band_ns) / 1e6);
  g.mode = mode;
  g.cfg = c;
}
}  // namespace

void Gta4VrHeadShowStep(const float eye[3], bool eye_ok, const float head[3], bool head_ok, bool in_vehicle) {
  ShowGlue& g = g_show;
  const int64_t now = NowMs();
  ShowPoll(g, now);
  if (g.mode == 0 && !g.m.shown && !g.m.steps) {  // KNOCK-DOWN ONLY and never stepped: nothing to do
    gta4_vr::g_head_show.store(0, std::memory_order_relaxed);
    return;
  }
  gta4_vr_head_show::Input in;
  in.now = NowNs();
  in.eye_ok = eye_ok;
  in.head_ok = head_ok;
  for (int i = 0; i < 3; ++i) {
    in.eye[i] = eye[i];
    in.head[i] = head[i];
  }
  in.head_ns = in.now;  // read this camera frame (the head joint or HideHead's pre-collapse copy)
  const gta4_vr_head_show::Show s = gta4_vr_head_show::Step(g.m, in, g.cfg, g.mode, in_vehicle);
  gta4_vr::g_head_show.store(s.head ? 1 : 0, std::memory_order_relaxed);
  ++g.frames;
  g.shown += s.head;
  g.hat += s.hat;
  g.seat_off += in_vehicle;
  if (now >= g.next_log) {
    g.next_log = now + 5000;
    if (g.mode != 0 || g.shown)
      __android_log_print(ANDROID_LOG_INFO, "GTA4Head",
                          "head show 5 s: mode %d frames %u shown %u (hat %u) seat-off %u | eye-head d %.1f cm max %.1f "
                          "| shows %llu hides %llu guards %llu band %llu stale hides %llu stale holds %llu bad eye %llu",
                          g.mode, g.frames, g.shown, g.hat, g.seat_off, g.m.last_m * 100.0f, g.m.max_m * 100.0f,
                          (unsigned long long)(g.m.shows - g.shows0), (unsigned long long)(g.m.hides - g.hides0),
                          (unsigned long long)g.m.inside_guards, (unsigned long long)g.m.band_hides,
                          (unsigned long long)g.m.stale_hides, (unsigned long long)g.m.stale_holds,
                          (unsigned long long)g.m.bad_eye_holds);
    g.frames = g.shown = g.hat = g.seat_off = 0;
    g.shows0 = g.m.shows;
    g.hides0 = g.m.hides;
    g.m.max_m = 0.0f;
  }
}

void Gta4VrHeadShowOff() {
  ShowGlue& g = g_show;
  if (g.m.shown) g.m.Hide();
  g.m.far_since = g.m.near_since = g.m.band_since = g.m.stale_since = 0;
  gta4_vr::g_head_show.store(0, std::memory_order_relaxed);
}
