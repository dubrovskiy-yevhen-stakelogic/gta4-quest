// SMALL OBJECTS, the title side of the RDR1 small-object cull port. Included by
// glue/rexglue-sdk-main/gta4-recomp/src/gta4_native_hooks.cpp after the includes (it uses LoadU8 / LoadU16 / LoadU32,
// QuestRenderPhaseId, QuestRestoreContext); the decisions are in quest/smc/smc_logic.h (host tests quest/smc/tests).
//
// Hooks (no new hook; both functions were hooked already):
//   sub_821D6DD0 (the per-entity visibility test, G5:43592) ARMS for three callers:
//     lr 0x821D7E58 = sub_821D7DE0, the per-phase test loop of the EXTERIOR world scan (sub_821DC3C0 jobs ->
//       sub_821DA748 / sub_821DA9C8 -> sub_821D7DE0 per entity -> sub_821D6DD0 per phase of the entity's mask; a cull
//       sets the phase's bit in e+12, the entity's exclude mask). Almost every outdoor entity comes this way: With only
//       the two below armed there are 2-60 tests per frame.
//     lr 0x821D8A08 / 0x821D8B44 = the two calls of the generic per-entity LOD path sub_821D8848, reached only through
//       sub_821D8CD8 <- sub_8251D960, the INTERIOR (room / portal) scans sub_82372xxx / sub_8251Fxxx.
//     Vehicles / peds come through sub_821D8CD8 at 0x821D8DD4 and are never armed (outdoors they are exempt by type in
//     the act). The arm only stores entity + phase (no phase id there; the ortho / sun-shadow branch never reaches the
//     act's call site); the act takes the phase's group from a per-thread table and acts only for a group in
//     gta4_quest_small_cull_groups (default eye p31 + water reflection p17). Scope guard: disarmed on every exit (the
//     arm / split paths included).
//   sub_828BD310 (IsSphereVisible, the leaf of sub_823B20B0) ACTS: only when armed, called from lr 0x823B2118 (the
//     call in sub_823B20B0, r8 = 0: no output) with r3 = phase+176 (the armed phase's viewport). The leaf runs first;
//     only a VISIBLE result is tested (B2: only on-screen entities count); a culled entity gets r3 = 0, exactly the
//     title's own frustum reject (sub_823B20B0 -> 0 -> sub_821D6DD0 returns 1 -> sub_821D7DE0 sets the phase's exclude
//     bit in e+12 (and, for a phase with byte +26, e+36 |= 0x2000 and e+99 = 255); sub_821D8848 skips the occlusion
//     test sub_822A2AA8 and the draw-list add sub_821D7900 -- like any frustum cull).
//   Sphere = f1..f3 / f4 of the leaf's call (sub_823B20B0's vcalls +76 centre / +84 radius); camera = viewport+0x70;
//   focal = |P11| (viewport+0x1C0+20) * height (viewport+692) / 2 of the eye phase (p31), used for every group (the
//   RDR1 eye-pixel metric: a reflection keeps a prop exactly when the eyes would).
//
// Settings (all hot):
//   gta4_quest_small_cull_px      0 off (default; the VR menu row SMALL OBJECTS sets it, menu default 16 like RDR1),
//                                 2/4/8/16/24/32 = RDR1's values (any 1..64 accepted)
//   gta4_quest_small_cull_census  1 = count what px would cull (px, or 16 when px is 0), never cull
//   gta4_quest_small_cull_hyst    band factor (1.25), _hold presents (8), _groups mask (3), _rmax m (3), _near m (40)
//   debug.gta4.small_cull_px      property override of the px (read every 64 presents; unset/empty = the cvar)
//   debug.gta4.small_cull_census  property override of the census (1/0; unset = the cvar)
//   gta4_quest_small_cull_relax / debug.gta4.small_cull_relax  exemptions to drop for measurement (bit 0 lodc,
//                                 bit 1 big, bit 2 fx36; 0 default)
//   gta4_quest_small_cull_lrc / debug.gta4.small_cull_lrc      the call census (line small-cull-lr)
// Line "small-cull:" (logcat GTA4SMC, W) every ~5 s while px > 0 or census: per frame (presents of the window)
// accepted / candidates / culled per group, exempt by class, hysteresis held + pops/s, px / distance buckets of the
// culled, exempt "big" by radius, the relax bits, and the per-thread CPU of the test itself (our own code -- arm + act,
// not the title's sphere test -- 1 arm and 1 act in 64 clocked, each mean scaled to all arms / acts; the clock pair is in
// each sample), plus the mean ns per arm and per act.

REXCVAR_DEFINE_INT32(gta4_quest_small_cull_px, 0, "GTA IV/Graphics",
                     "SMALL OBJECTS (RDR1 port): cull static props / objects whose bound sphere is under this many "
                     "eye pixels in the title's visibility scan (eyes + water reflection). 0 = off; RDR1 values "
                     "2/4/8/16/24/32. The VR menu row SMALL OBJECTS sets it (default 16).")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_small_cull_census, false, "GTA IV/Graphics",
                    "SMALL OBJECTS census: count what the threshold (px, 16 when px is 0) would cull, never cull")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_small_cull_hyst, 1.25, "GTA IV/Graphics",
                      "SMALL OBJECTS hysteresis band: an entity culled recently stays culled below px * this")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_small_cull_hold, 8, "GTA IV/Graphics",
                      "SMALL OBJECTS hysteresis: 'recently' = culled in the same phase group within this many presents")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_small_cull_groups, 3, "GTA IV/Graphics",
                      "SMALL OBJECTS phase groups: bit 0 eyes (p31), 1 water reflection (p17), 2 environment "
                      "reflection (p19), 3 other perspective phases")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_small_cull_rmax, 3.0, "GTA IV/Graphics",
                      "SMALL OBJECTS: never cull a bound sphere larger than this radius (m; LOD / skyline)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_small_cull_near, 40.0, "GTA IV/Graphics",
                      "SMALL OBJECTS: never cull a dynamic object (type 4 / 5) nearer than this (m; pickups)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_UINT32(gta4_quest_small_cull_relax, 0, "GTA IV/Graphics",
                      "SMALL OBJECTS exemptions to drop (measurement): bit 0 LOD children (e+76), bit 1 the radius "
                      "cap (big), bit 2 e+36 0x100 without the 2dfx bit (fx36). 0 = all exemptions (default)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_small_cull_lrc, false, "GTA IV/Diagnostics",
                    "SMALL OBJECTS call census: count every sub_821D6DD0 call by caller lr / phase group / entity type "
                    "and every sub_828BD310 call by lr, and the armed -> act hand-over (line small-cull-lr:, GTA4SMC, "
                    "~5 s); independent of px; measurement only (its own atomics on every visibility test)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

#if defined(__ANDROID__)
#include <sys/system_properties.h>
#include <unistd.h>

#include "smc/smc_logic.h"

namespace {
namespace qs = quest_smc;

// ---- latched once per present (SmcOnPresent) -----------------------------------------------------------------------
std::atomic<uint32_t> g_smc_active{0};      // groups mask while px > 0 or census; 0 = the arm is one relaxed load
std::atomic<uint32_t> g_smc_px{0};          // threshold in force (census: what it would be)
std::atomic<bool> g_smc_census{false};
std::atomic<uint32_t> g_smc_hyst_bits{0};   // float bits
std::atomic<uint32_t> g_smc_hold{8};
std::atomic<uint32_t> g_smc_rmax_bits{0}, g_smc_near_bits{0};
std::atomic<uint32_t> g_smc_present{0};     // hysteresis clock
std::atomic<uint32_t> g_smc_eye_focal_bits{0};
std::atomic<uint32_t> g_smc_eye_height{0};

qs::Hyst g_smc_hyst;
// model info type cache by model index (s16 e+46): 0 = not read yet, else type + 2 (1 = unknown / failed)
std::array<std::atomic<int8_t>, 32768> g_smc_model_type{};
constexpr uint32_t kSmcModelInfos = 0x82B3A1A0;  // sub_821D6DD0 G5:43725 (lis -32076, addi -24160): model info table
constexpr uint32_t kSmcArmLrExterior = 0x821D7E58;  // sub_821D7DE0 (G5:46152): the exterior scan's per-phase test
constexpr uint32_t kSmcArmLr0 = 0x821D8A08, kSmcArmLr1 = 0x821D8B44;  // sub_821D8848 (interior scans)
constexpr uint32_t kSmcActLr = 0x823B2118;  // sub_823B20B0's call of the leaf sub_828BD310

// ---- counters (scan job threads; summed and reset by the log) ---------------------------------------------------------
struct SmcCounters {
  std::array<std::atomic<uint32_t>, qs::kGroups> armed{}, accepted{}, small{}, cand{}, culled{};
  std::array<std::atomic<uint32_t>, qs::kExCount> exempt{};
  std::array<std::atomic<uint32_t>, qs::kPxBuckets> px{};
  std::array<std::atomic<uint32_t>, qs::kDistBuckets> dist{};
  std::atomic<uint32_t> held{0}, pops{0}, bad{0}, model_calls{0}, model_decoded{0}, model_failed{0}, nofocal{0};
};
SmcCounters g_smc_n;

// ---- per-thread state and CPU of the test itself ------------------------------------------------------------------------
// Before: 400-700 us per frame for ~2000 armed tests = ~240 ns each: several thread_local lookups per test (dynamic TLS
// in a shared library), an atomic RMW per counter, the eye focal recomputed and STORED to a shared atomic on every eye
// test (three scan threads writing one line), the phase id looked up in the arm.
// Now: ONE thread_local block per hook call (SmcTls), the arm only stores entity + phase (no phase id, no counter RMW),
// the act looks up the phase's group and focal in the block's table (focal refreshed every 64 presents), counters are
// owner-written plain stores into the thread's slot (the logger diffs snapshots), the clock samples 1 in 64.
constexpr uint32_t kSmcThreads = 16, kSmcArmStride = 64, kSmcActStride = 64;
struct SmcThread {
  std::atomic<int> tid{0};
  // monotonic, written by the owner only (load + store, no RMW); the logger keeps the previous snapshot
  std::atomic<uint64_t> armed{0}, acts{0}, arm_timed{0}, arm_ns{0}, act_timed{0}, act_ns{0};
  std::array<std::atomic<uint64_t>, qs::kGroups> accepted{};
  char name[20] = {};
};
std::array<SmcThread, kSmcThreads> g_smc_threads{};
std::atomic<uint32_t> g_smc_thread_count{0};
inline void SmcBump(std::atomic<uint64_t>& a, uint64_t v = 1) {
  a.store(a.load(std::memory_order_relaxed) + v, std::memory_order_relaxed);
}
uint64_t SmcNowNs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}
SmcThread* SmcNewThreadSlot() {
  const uint32_t i = g_smc_thread_count.fetch_add(1, std::memory_order_relaxed);
  if (i >= kSmcThreads) return nullptr;
  SmcThread* slot = &g_smc_threads[i];
  const int tid = int(gettid());
  char path[64];
  std::snprintf(path, sizeof(path), "/proc/self/task/%d/comm", tid);
  if (FILE* f = std::fopen(path, "r")) {
    if (!std::fgets(slot->name, sizeof(slot->name), f)) slot->name[0] = 0;
    std::fclose(f);
    for (char& c : slot->name)
      if (c == '\n' || c == ' ') c = c == ' ' ? '_' : 0;
  }
  slot->tid.store(tid, std::memory_order_release);
  return slot;
}

struct SmcPhaseEntry {
  uint32_t phase = 0, group = 0, stamp = 0;
  float focal = 0.0f;  // eye group: |P11| * height / 2 of this phase; other groups: 0 (the eye focal is used)
};
struct SmcTls {
  uint32_t entity = 0, phase = 0;  // the armed test (0 = not armed)
  uint32_t arm_count = 0, act_count = 0;
  SmcThread* slot = nullptr;
  bool slot_tried = false;
  std::array<SmcPhaseEntry, 16> phases{};  // direct-mapped by the phase object's address
  SmcThread* Slot() {
    if (!slot_tried) [[unlikely]] {
      slot_tried = true;
      slot = SmcNewThreadSlot();
    }
    return slot;
  }
};
thread_local SmcTls t_smc;

// Retail phase id per phase object (one guest vcall per phase object and thread, context restored).
uint32_t SmcPhaseId(PPCContext& ctx, uint8_t* base, uint32_t phase) { return QuestRenderPhaseId(ctx, base, phase); }

// ---- the call census (gta4_quest_small_cull_lrc / debug.gta4.small_cull_lrc; after) -----------------
// Who calls the two hooked functions: sub_821D6DD0 by caller lr x {ortho, eye, water, env, other perspective, no phase}
// x entity type (e+40 bits 22..25: 1 building, 2 vehicle, 3 ped, 4 object, 5 dummy, 6.. other), sub_828BD310 by lr,
// and what an armed test meets at the leaf (act hit / the act lr with another viewport / another lr).
std::atomic<bool> g_smc_lrc{false};
constexpr uint32_t kSmcLrSlots = 12, kSmcLrGroups = 6, kSmcLrTypes = 7;
constexpr const char* kSmcLrGroupNames[kSmcLrGroups] = {"sh", "eye", "wat", "env", "oth", "none"};
struct SmcLrTestSlot {
  std::atomic<uint32_t> lr{0};
  std::array<std::atomic<uint32_t>, kSmcLrGroups> grp{};
  std::array<std::atomic<uint32_t>, kSmcLrTypes> type{};  // perspective calls only; [6] = type 0 or >= 6
};
struct SmcLrLeafSlot {
  std::atomic<uint32_t> lr{0}, n{0};
};
std::array<SmcLrTestSlot, kSmcLrSlots> g_smc_lr_test{};
std::array<SmcLrLeafSlot, kSmcLrSlots> g_smc_lr_leaf{};
std::atomic<uint32_t> g_smc_lr_test_full{0}, g_smc_lr_leaf_full{0};
std::atomic<uint32_t> g_smc_act_hit{0}, g_smc_act_vp_miss{0}, g_smc_armed_leaf_other{0};
template <class Slot>
Slot* SmcLrFind(std::array<Slot, kSmcLrSlots>& table, uint32_t lr) {
  for (Slot& e : table) {
    uint32_t v = e.lr.load(std::memory_order_relaxed);
    if (v == lr) return &e;
    if (v == 0) {
      if (e.lr.compare_exchange_strong(v, lr, std::memory_order_relaxed) || v == lr) return &e;
    }
  }
  return nullptr;
}
void SmcLrcTest(PPCContext& ctx, uint8_t* base) {  // every sub_821D6DD0 call, before the arm
  SmcLrTestSlot* slot = SmcLrFind(g_smc_lr_test, uint32_t(ctx.lr));
  if (!slot) {
    g_smc_lr_test_full.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const uint32_t entity = ctx.r3.u32, phase = ctx.r4.u32;
  uint32_t g = 5;
  if (phase) g = LoadU32(base, phase + 60) == 1 ? 0u : 1u + qs::GroupOfPhase(SmcPhaseId(ctx, base, phase));
  slot->grp[g].fetch_add(1, std::memory_order_relaxed);
  if (entity && g >= 1 && g <= 4) {
    const uint32_t type = (LoadU32(base, entity + 40) >> 22) & 0xF;
    slot->type[type >= 1 && type <= 5 ? type : 6].fetch_add(1, std::memory_order_relaxed);
  }
}
void SmcLrcLeaf(uint32_t caller, uint32_t r3) {  // every sub_828BD310 call, before the act
  if (SmcLrLeafSlot* slot = SmcLrFind(g_smc_lr_leaf, caller)) {
    slot->n.fetch_add(1, std::memory_order_relaxed);
  } else {
    g_smc_lr_leaf_full.fetch_add(1, std::memory_order_relaxed);
  }
  if (!t_smc.entity) return;
  if (caller != kSmcActLr) {
    g_smc_armed_leaf_other.fetch_add(1, std::memory_order_relaxed);
  } else if (r3 == t_smc.phase + 176) {
    g_smc_act_hit.fetch_add(1, std::memory_order_relaxed);
  } else {
    g_smc_act_vp_miss.fetch_add(1, std::memory_order_relaxed);
  }
}
void SmcLrcLog(uint32_t frames, bool print = true) {  // print false: only drop the counts
  const double per = 1.0 / std::max<uint32_t>(frames, 1);
  auto take = [](std::atomic<uint32_t>& a) { return double(a.exchange(0, std::memory_order_relaxed)); };
  std::string s = fmt::format("small-cull-lr: frames {} | test", frames);
  for (SmcLrTestSlot& e : g_smc_lr_test) {
    const uint32_t lr = e.lr.load(std::memory_order_relaxed);
    if (!lr) continue;
    std::array<double, kSmcLrGroups> g{};
    double total = 0;
    for (uint32_t i = 0; i < kSmcLrGroups; ++i) total += g[i] = take(e.grp[i]);
    if (total == 0) {
      for (auto& t : e.type) t.store(0, std::memory_order_relaxed);
      continue;
    }
    s += fmt::format(" {:08X}={:.1f} (", lr, total * per);
    for (uint32_t i = 0; i < kSmcLrGroups; ++i) s += fmt::format("{}{} {:.1f}", i ? " " : "", kSmcLrGroupNames[i], g[i] * per);
    s += "; type";
    for (uint32_t t = 1; t < kSmcLrTypes; ++t) s += fmt::format(" {}:{:.1f}", t < 6 ? std::to_string(t) : "x", take(e.type[t]) * per);
    e.type[0].store(0, std::memory_order_relaxed);
    s += ")";
  }
  s += fmt::format(" full {:.1f} | leaf", take(g_smc_lr_test_full) * per);
  for (SmcLrLeafSlot& e : g_smc_lr_leaf) {
    const uint32_t lr = e.lr.load(std::memory_order_relaxed);
    const double n = take(e.n);
    if (lr && n > 0) s += fmt::format(" {:08X}={:.1f}", lr, n * per);
  }
  s += fmt::format(" full {:.1f} | armed at the leaf: act {:.1f} act-lr other viewport {:.1f} other lr {:.1f} per frame",
                   take(g_smc_lr_leaf_full) * per, take(g_smc_act_hit) * per, take(g_smc_act_vp_miss) * per,
                   take(g_smc_armed_leaf_other) * per);
  if (print) __android_log_write(ANDROID_LOG_WARN, "GTA4SMC", s.c_str());
}

struct SmcArmGuard {  // the arm: one relaxed load when off; on: the lr test, then one TLS access and two stores
  SmcTls* t = nullptr;
  explicit SmcArmGuard(PPCContext& ctx) {
    if (!g_smc_active.load(std::memory_order_relaxed)) [[likely]] return;
    const uint32_t lr = uint32_t(ctx.lr);
    if (lr != kSmcArmLrExterior && lr != kSmcArmLr0 && lr != kSmcArmLr1) return;
    const uint32_t entity = ctx.r3.u32, phase = ctx.r4.u32;
    if (!entity || !phase) return;
    // (the ortho / sun-shadow branch of sub_821D6DD0 never reaches the act's call site: no phase test here)
    SmcTls& s = t_smc;
    t = &s;
    if ((++s.arm_count & (kSmcArmStride - 1)) == 0) [[unlikely]] {
      const uint64_t c0 = SmcNowNs();
      s.entity = entity;
      s.phase = phase;
      if (SmcThread* th = s.Slot()) {
        SmcBump(th->armed);
        SmcBump(th->arm_ns, SmcNowNs() - c0);  // the clock pair itself is in it (one sample in 64)
        SmcBump(th->arm_timed);
      }
      return;
    }
    s.entity = entity;
    s.phase = phase;
    if (s.slot) SmcBump(s.slot->armed);  // (the slot is made by the first sampled arm)
  }
  ~SmcArmGuard() {
    if (t) t->entity = 0;
  }
};

float SmcLoadF(uint8_t* base, uint32_t a) { return std::bit_cast<float>(LoadU32(base, a)); }

// Model info type of a model index (cached): "li r3,N; blr" decoded from the getter at vtable+12, else one guest call.
// A failure is counted by reason, NOT cached (retried on the next sight), and its first sample logged once: 6 models
// once failed before any guest call (the address windows were too narrow), each then exempt for the whole run.
std::atomic<uint32_t> g_smc_model_fail_why[4]{};  // 0 info pointer, 1 vtable, 2 getter, 3 the call returned > 60
std::atomic<bool> g_smc_model_fail_logged{false};
bool SmcGuestCode(uint32_t a) { return a >= 0x82000000u && a < 0x84000000u && (a & 3) == 0; }
int SmcModelType(PPCContext& ctx, uint8_t* base, int32_t index) {
  if (index < 0 || index >= int32_t(g_smc_model_type.size())) return -1;
  auto& slot = g_smc_model_type[size_t(index)];
  if (const int8_t v = slot.load(std::memory_order_relaxed)) return v - 2;
  int type = -1, why = -1;
  const uint32_t mi = LoadU32(base, kSmcModelInfos + uint32_t(index) * 4);
  // any mapped guest address (virtual 0x40000000+, image 0x82000000+, physical 0xA0000000+), word aligned
  const uint32_t vt = mi >= 0x40000000u && mi < 0xFFFF0000u && (mi & 3) == 0 ? LoadU32(base, mi) : 0;
  const uint32_t getter = SmcGuestCode(vt) ? LoadU32(base, vt + 12) : 0;
  uint32_t i0 = 0, i1 = 0;
  if (!vt) {
    why = 0;
  } else if (!getter) {
    why = 1;
  } else if (!SmcGuestCode(getter)) {
    why = 2;
  } else {
    i0 = LoadU32(base, getter);
    i1 = LoadU32(base, getter + 4);
    type = qs::DecodeConstGetter(i0, i1);
    if (type >= 0) {
      g_smc_n.model_decoded.fetch_add(1, std::memory_order_relaxed);
    } else {
      const PPCContext saved = ctx;
      ctx.r3.u64 = mi;
      REX_CALL_INDIRECT_FUNC(getter);
      type = int(ctx.r3.u32 & 0xFF);
      QuestRestoreContext(ctx, saved);
      g_smc_n.model_calls.fetch_add(1, std::memory_order_relaxed);
      if (type > 60) {
        type = -1;
        why = 3;
      }
    }
  }
  if (type < 0) {
    g_smc_n.model_failed.fetch_add(1, std::memory_order_relaxed);
    if (why >= 0) g_smc_model_fail_why[why].fetch_add(1, std::memory_order_relaxed);
    if (!g_smc_model_fail_logged.exchange(true, std::memory_order_relaxed)) {
      __android_log_print(ANDROID_LOG_WARN, "GTA4SMC",
                          "small-cull: model type failed (first sample) index %d why %d info %08x vtable %08x getter "
                          "%08x insn %08x %08x",
                          index, why, mi, vt, getter, i0, i1);
    }
    return -1;  // not cached
  }
  slot.store(int8_t(type + 2), std::memory_order_relaxed);
  return type;
}

// ---- the act (sub_828BD310, after the leaf; only a visible result) ------------------------------------------------------
// The phase's group and focal from the thread's table: the group once per phase object (one guest vcall), the eye focal
// re-read every 64 presents (the global eye focal is stored only when it changed).
std::array<std::atomic<uint32_t>, 4> g_smc_big_r{};  // exempt "big" by radius: <6 / <12 / <25 / >=25 m
std::atomic<uint32_t> g_smc_relax{0};
SmcPhaseEntry& SmcPhaseOf(PPCContext& ctx, uint8_t* base, SmcTls& s, uint32_t phase) {
  SmcPhaseEntry& e = s.phases[(phase >> 4) & 15];
  const uint32_t now = g_smc_present.load(std::memory_order_relaxed);
  if (e.phase == phase && now - e.stamp < 64) [[likely]] return e;
  if (e.phase != phase) {
    e.phase = phase;
    e.group = qs::GroupOfPhase(SmcPhaseId(ctx, base, phase));
  }
  e.stamp = now;
  e.focal = 0.0f;
  if (e.group == qs::kEye) {
    const uint32_t viewport = phase + 176, height = LoadU32(base, viewport + 692);
    const float focal = qs::Focal(SmcLoadF(base, viewport + 0x1C0 + 20), float(height));
    if (focal > 0.0f && std::isfinite(focal)) {
      e.focal = focal;
      const uint32_t bits = std::bit_cast<uint32_t>(focal);
      if (g_smc_eye_focal_bits.load(std::memory_order_relaxed) != bits) {
        g_smc_eye_focal_bits.store(bits, std::memory_order_relaxed);
        g_smc_eye_height.store(height, std::memory_order_relaxed);
      }
    }
  }
  return e;
}

bool SmcActBody(PPCContext& ctx, uint8_t* base, SmcTls& s, uint32_t entity, uint32_t phase, const float centre[3],
                float radius);
// Returns true when the entity is culled (the caller sets r3 = 0).
bool SmcAct(PPCContext& ctx, uint8_t* base, SmcTls& s, const float centre[3], float radius) {
  const uint32_t entity = s.entity, phase = s.phase;
  s.entity = 0;  // one act per arm
  const bool timed = (++s.act_count & (kSmcActStride - 1)) == 0;
  const uint64_t t0 = timed ? SmcNowNs() : 0;
  const bool cull = SmcActBody(ctx, base, s, entity, phase, centre, radius);
  if (SmcThread* th = timed ? s.Slot() : s.slot) {
    SmcBump(th->acts);
    if (timed) {
      SmcBump(th->act_ns, SmcNowNs() - t0);
      SmcBump(th->act_timed);
    }
  }
  return cull;
}
bool SmcActBody(PPCContext& ctx, uint8_t* base, SmcTls& s, uint32_t entity, uint32_t phase, const float centre[3],
                float radius) {
  const SmcPhaseEntry& pe = SmcPhaseOf(ctx, base, s, phase);
  const uint32_t group = pe.group;
  if (!(g_smc_active.load(std::memory_order_relaxed) & (1u << group))) return false;
  if (s.slot) {
    SmcBump(s.slot->accepted[group]);
  } else {
    g_smc_n.accepted[group].fetch_add(1, std::memory_order_relaxed);
  }
  const uint32_t viewport = phase + 176;
  const float cam[3] = {SmcLoadF(base, viewport + 0x70), SmcLoadF(base, viewport + 0x74),
                        SmcLoadF(base, viewport + 0x78)};
  float focal = pe.focal;
  if (!(focal > 0.0f)) {
    focal = std::bit_cast<float>(g_smc_eye_focal_bits.load(std::memory_order_relaxed));
    if (!(focal > 0.0f)) focal = qs::kFallbackFocal;
  }
  if (!qs::SaneSphere(centre, radius) || !std::isfinite(cam[0]) || !std::isfinite(cam[1]) || !std::isfinite(cam[2])) {
    g_smc_n.bad.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  const float threshold = float(g_smc_px.load(std::memory_order_relaxed));
  const float hyst = std::bit_cast<float>(g_smc_hyst_bits.load(std::memory_order_relaxed));
  {  // the common case first, without a square root: 2 r f / d >= T' <=> (2 r f)^2 >= T'^2 d^2 (inside: always big)
    const float dx = centre[0] - cam[0], dy = centre[1] - cam[1], dz = centre[2] - cam[2];
    const float d2 = dx * dx + dy * dy + dz * dz, span = 2.0f * radius * focal, band = threshold * std::max(hyst, 1.0f);
    if (!(span * span < band * band * d2)) return false;
  }
  const float px = qs::ProjectedPx(centre, radius, cam, focal);
  if (!(px < threshold * std::max(hyst, 1.0f))) return false;
  const uint32_t now = g_smc_present.load(std::memory_order_relaxed);
  const uint32_t hold = g_smc_hold.load(std::memory_order_relaxed);
  const bool recent = g_smc_hyst.Recent(entity, group, now, hold);
  const qs::Size size = qs::SizeDecision(px, threshold, hyst, recent);
  if (size == qs::kBig) return false;
  g_smc_n.small[group].fetch_add(1, std::memory_order_relaxed);
  qs::Facts f;
  f.flags40 = LoadU32(base, entity + 40);
  f.type = (f.flags40 >> 22) & 0xF;
  f.flags36 = LoadU32(base, entity + 36);
  f.lod_parent = LoadU32(base, entity + 76);
  f.lod_children = LoadU8(base, entity + 97);
  if (f.type == qs::kTypeObject) f.attach = LoadU16(base, entity + 482) & 0xF;
  const float distance = qs::Distance(centre, cam);
  // the model type last (a cache load; the first sight of a model index may cost one guest call)
  qs::Facts probe = f;
  probe.model_type = 1;
  qs::Params p;
  p.rmax = std::bit_cast<float>(g_smc_rmax_bits.load(std::memory_order_relaxed));
  p.near_m = std::bit_cast<float>(g_smc_near_bits.load(std::memory_order_relaxed));
  p = qs::Relaxed(p, g_smc_relax.load(std::memory_order_relaxed));
  qs::Exempt ex = qs::Classify(probe, radius, distance, p);
  if (ex == qs::kCandidate || ex > qs::kExModel) {  // only the model can still change the class
    f.model_type = SmcModelType(ctx, base, int32_t(int16_t(LoadU16(base, entity + 46))));
    if (f.model_type != 1) ex = qs::kExModel;
  }
  if (ex != qs::kCandidate) {
    g_smc_n.exempt[ex].fetch_add(1, std::memory_order_relaxed);
    if (ex == qs::kExBig) g_smc_big_r[radius < 6.0f ? 0 : radius < 12.0f ? 1 : radius < 25.0f ? 2 : 3].fetch_add(1);
    return false;
  }
  g_smc_n.cand[group].fetch_add(1, std::memory_order_relaxed);
  g_smc_n.exempt[qs::kCandidate].fetch_add(1, std::memory_order_relaxed);
  if (size == qs::kHeld) g_smc_n.held.fetch_add(1, std::memory_order_relaxed);
  if (!recent) g_smc_n.pops.fetch_add(1, std::memory_order_relaxed);  // a fresh cull = one pop out
  g_smc_n.px[qs::PxBucket(px)].fetch_add(1, std::memory_order_relaxed);
  g_smc_n.dist[qs::DistBucket(distance)].fetch_add(1, std::memory_order_relaxed);
  g_smc_hyst.Mark(entity, group, now);
  if (g_smc_census.load(std::memory_order_relaxed)) return false;
  g_smc_n.culled[group].fetch_add(1, std::memory_order_relaxed);
  return true;
}

// ---- once per present ---------------------------------------------------------------------------------------------------
int SmcReadProp(const char* name) {  // -1 = unset / invalid
  char v[PROP_VALUE_MAX] = {};
  if (__system_property_get(name, v) <= 0) return -1;
  char* end = nullptr;
  const long n = std::strtol(v, &end, 10);
  if (end == v || *end || n < 0 || n > 64) return -1;
  return int(n);
}

// Thread slots are owner-written and monotonic: the logger (the present thread) diffs them against its last snapshot.
struct SmcSnap {
  uint64_t armed = 0, acts = 0, arm_timed = 0, arm_ns = 0, act_timed = 0, act_ns = 0;
  std::array<uint64_t, qs::kGroups> accepted{};
};
std::array<SmcSnap, kSmcThreads> g_smc_prev{};
SmcSnap SmcRead(const SmcThread& t) {
  SmcSnap n;
  n.armed = t.armed.load(std::memory_order_relaxed);
  n.acts = t.acts.load(std::memory_order_relaxed);
  n.arm_timed = t.arm_timed.load(std::memory_order_relaxed);
  n.arm_ns = t.arm_ns.load(std::memory_order_relaxed);
  n.act_timed = t.act_timed.load(std::memory_order_relaxed);
  n.act_ns = t.act_ns.load(std::memory_order_relaxed);
  for (uint32_t g = 0; g < qs::kGroups; ++g) n.accepted[g] = t.accepted[g].load(std::memory_order_relaxed);
  return n;
}

void SmcLog(uint32_t frames, double seconds) {
  const double per = 1.0 / std::max<uint32_t>(frames, 1);
  auto take = [](std::atomic<uint32_t>& a) { return double(a.exchange(0, std::memory_order_relaxed)); };
  double acc = 0, cand = 0, cul = 0, armed = 0;
  std::array<double, qs::kGroups> g_acc{}, g_cand{}, g_cul{}, g_small{};
  // per thread: armed / acts / clock samples since the last line
  const uint32_t n_threads = std::min(g_smc_thread_count.load(), kSmcThreads);
  std::array<SmcSnap, kSmcThreads> delta{};
  for (uint32_t i = 0; i < n_threads; ++i) {
    const SmcSnap now = SmcRead(g_smc_threads[i]);
    SmcSnap& prev = g_smc_prev[i];
    SmcSnap& d = delta[i];
    d.armed = now.armed - prev.armed;
    d.acts = now.acts - prev.acts;
    d.arm_timed = now.arm_timed - prev.arm_timed;
    d.arm_ns = now.arm_ns - prev.arm_ns;
    d.act_timed = now.act_timed - prev.act_timed;
    d.act_ns = now.act_ns - prev.act_ns;
    for (uint32_t g = 0; g < qs::kGroups; ++g) d.accepted[g] = now.accepted[g] - prev.accepted[g];
    prev = now;
  }
  for (uint32_t g = 0; g < qs::kGroups; ++g) {
    g_acc[g] = take(g_smc_n.accepted[g]);
    for (uint32_t i = 0; i < n_threads; ++i) g_acc[g] += double(delta[i].accepted[g]);
    g_small[g] = take(g_smc_n.small[g]);
    g_cand[g] = take(g_smc_n.cand[g]);
    g_cul[g] = take(g_smc_n.culled[g]);
    acc += g_acc[g];
    cand += g_cand[g];
    cul += g_cul[g];
  }
  for (uint32_t i = 0; i < n_threads; ++i) armed += double(delta[i].armed);
  const bool census = g_smc_census.load(std::memory_order_relaxed);
  std::string s = fmt::format("small-cull: px {} {} | accepted {:.1f} candidates {:.1f} culled {:.1f} (", g_smc_px.load(),
                              census ? "CENSUS" : "LIVE", acc * per, cand * per, cul * per);
  for (uint32_t g = 0; g < qs::kGroups; ++g)
    s += fmt::format("{}{} {:.1f}/{:.1f}/{:.1f}/{:.1f}", g ? " " : "", qs::kGroupNames[g], g_cul[g] * per,
                     g_cand[g] * per, g_small[g] * per, g_acc[g] * per);
  s += fmt::format(" culled/cand/small/accepted) armed {:.1f} per frame, frames {} | exempt by class", armed * per,
                   frames);
  for (uint32_t e = 0; e < qs::kExCount; ++e) s += fmt::format(" {}={:.1f}", qs::kExemptNames[e], take(g_smc_n.exempt[e]) * per);
  s += fmt::format(" (big r {:.1f}/{:.1f}/{:.1f}/{:.1f} <6/12/25/more m) relax {}", take(g_smc_big_r[0]) * per,
                   take(g_smc_big_r[1]) * per, take(g_smc_big_r[2]) * per, take(g_smc_big_r[3]) * per,
                   g_smc_relax.load(std::memory_order_relaxed));
  const double held = take(g_smc_n.held), pops = take(g_smc_n.pops);
  s += fmt::format(" | hyst held {:.1f}/f pops {:.1f}/s band {:.2f} hold {} | px", held * per,
                   seconds > 0 ? pops / seconds : 0.0, std::bit_cast<float>(g_smc_hyst_bits.load()), g_smc_hold.load());
  for (uint32_t b = 0; b < qs::kPxBuckets; ++b) s += fmt::format("{}{:.1f}", b ? "/" : " ", take(g_smc_n.px[b]) * per);
  s += " (<4/8/12/16/20/24/32) m";
  for (uint32_t b = 0; b < qs::kDistBuckets; ++b) s += fmt::format("{}{:.1f}", b ? "/" : " ", take(g_smc_n.dist[b]) * per);
  s += fmt::format(" (<25/50/100/200/far) | focal {:.0f} h {} | model dec/call/fail {}/{}/{} (info/vt/getter/ret "
                   "{}/{}/{}/{}) bad {} nofocal {} | cpu",
                   std::bit_cast<float>(g_smc_eye_focal_bits.load()), g_smc_eye_height.load(),
                   g_smc_n.model_decoded.load(), g_smc_n.model_calls.load(), g_smc_n.model_failed.load(),
                   g_smc_model_fail_why[0].load(), g_smc_model_fail_why[1].load(), g_smc_model_fail_why[2].load(),
                   g_smc_model_fail_why[3].load(), take(g_smc_n.bad), take(g_smc_n.nofocal));
  // per thread: armed tests / frame and our own time (the arm's and the act's sampled means, 1 in 64 each, scaled to
  // every arm / act; each sample includes its clock pair). Not in it: the hooks' entry tests (lr compare, one load).
  double total_us = 0, arm_ns_sum = 0, arm_n = 0, act_ns_sum = 0, act_n = 0;
  for (uint32_t i = 0; i < n_threads; ++i) {
    const SmcThread& t = g_smc_threads[i];
    const SmcSnap& d = delta[i];
    const int tid = t.tid.load(std::memory_order_acquire);
    if (!tid || (d.armed == 0 && d.acts == 0)) continue;
    const double arm_mean = d.arm_timed ? double(d.arm_ns) / double(d.arm_timed) : 0.0;
    const double act_mean = d.act_timed ? double(d.act_ns) / double(d.act_timed) : 0.0;
    const double us = (arm_mean * double(d.armed) + act_mean * double(d.acts)) / 1000.0;
    arm_ns_sum += double(d.arm_ns);
    arm_n += double(d.arm_timed);
    act_ns_sum += double(d.act_ns);
    act_n += double(d.act_timed);
    total_us += us;
    s += fmt::format(" {}:{}={:.0f}t/{:.1f}us", t.name[0] ? t.name : "?", tid, double(d.armed) * per, us * per);
  }
  s += fmt::format(" total {:.1f} us/f (arm {:.0f} ns act {:.0f} ns per call)", total_us * per,
                   arm_n > 0 ? arm_ns_sum / arm_n : 0.0, act_n > 0 ? act_ns_sum / act_n : 0.0);
  __android_log_write(ANDROID_LOG_WARN, "GTA4SMC", s.c_str());
}

void SmcReset() {
  auto zero = [](auto& arr) {
    for (auto& a : arr) a.store(0, std::memory_order_relaxed);
  };
  zero(g_smc_n.armed);
  zero(g_smc_n.accepted);
  zero(g_smc_n.small);
  zero(g_smc_n.cand);
  zero(g_smc_n.culled);
  zero(g_smc_n.exempt);
  zero(g_smc_n.px);
  zero(g_smc_n.dist);
  for (auto* a : {&g_smc_n.held, &g_smc_n.pops, &g_smc_n.bad, &g_smc_n.nofocal}) a->store(0, std::memory_order_relaxed);
  zero(g_smc_big_r);
  for (uint32_t i = 0; i < kSmcThreads; ++i) g_smc_prev[i] = SmcRead(g_smc_threads[i]);  // owner-written: re-base
}

}  // namespace

namespace {  // (the forward declaration next to M53StaticNote sits in the unnamed namespace)
void SmcOnPresent() {
  static uint32_t presents = 0, frames = 0;
  static int prop_px = -1, prop_census = -1;
  static std::chrono::steady_clock::time_point window{};
  static bool was_on = false;
  static int prop_lrc = -1, prop_relax = -1;
  static uint32_t lrc_frames = 0;
  static std::chrono::steady_clock::time_point lrc_window{};
  if ((presents++ & 63) == 0) {
    prop_px = SmcReadProp("debug.gta4.small_cull_px");
    prop_census = SmcReadProp("debug.gta4.small_cull_census");
    prop_lrc = SmcReadProp("debug.gta4.small_cull_lrc");
    prop_relax = SmcReadProp("debug.gta4.small_cull_relax");
  }
  g_smc_relax.store(uint32_t(prop_relax >= 0 ? prop_relax : int(REXCVAR_GET(gta4_quest_small_cull_relax))) &
                        qs::kRelaxMask,
                    std::memory_order_relaxed);
  {  // the call census: its own switch and window, independent of px
    const bool lrc = prop_lrc >= 0 ? prop_lrc != 0 : bool(REXCVAR_GET(gta4_quest_small_cull_lrc));
    const bool was = g_smc_lrc.exchange(lrc, std::memory_order_relaxed);
    const auto t = std::chrono::steady_clock::now();
    if (lrc && !was) {
      lrc_window = t;
      lrc_frames = 0;
      SmcLrcLog(1, false);  // drop counts of an earlier run
      __android_log_write(ANDROID_LOG_WARN, "GTA4SMC", "small-cull-lr: on");
    } else if (lrc) {
      ++lrc_frames;
      if (std::chrono::duration<double>(t - lrc_window).count() >= 5.0) {
        SmcLrcLog(lrc_frames);
        lrc_window = t;
        lrc_frames = 0;
      }
    }
  }
  int px = prop_px >= 0 ? prop_px : int(REXCVAR_GET(gta4_quest_small_cull_px));
  const bool census = prop_census >= 0 ? prop_census != 0 : bool(REXCVAR_GET(gta4_quest_small_cull_census));
  if (px < 0 || px > 64) px = 0;
  if (census && px == 0) px = int(qs::kDefaultPx);
  const bool on = px > 0;
  g_smc_px.store(uint32_t(px), std::memory_order_relaxed);
  g_smc_census.store(census, std::memory_order_relaxed);
  const double hyst = REXCVAR_GET(gta4_quest_small_cull_hyst);
  g_smc_hyst_bits.store(std::bit_cast<uint32_t>(float(std::isfinite(hyst) ? std::clamp(hyst, 1.0, 4.0) : 1.25)),
                        std::memory_order_relaxed);
  g_smc_hold.store(std::min<uint32_t>(REXCVAR_GET(gta4_quest_small_cull_hold), 1000), std::memory_order_relaxed);
  const double rmax = REXCVAR_GET(gta4_quest_small_cull_rmax), near_m = REXCVAR_GET(gta4_quest_small_cull_near);
  g_smc_rmax_bits.store(std::bit_cast<uint32_t>(float(std::isfinite(rmax) ? rmax : 3.0)), std::memory_order_relaxed);
  g_smc_near_bits.store(std::bit_cast<uint32_t>(float(std::isfinite(near_m) ? near_m : 40.0)),
                        std::memory_order_relaxed);
  g_smc_present.fetch_add(1, std::memory_order_relaxed);
  g_smc_active.store(on ? (REXCVAR_GET(gta4_quest_small_cull_groups) & 0xFu) : 0u, std::memory_order_relaxed);
  const auto now = std::chrono::steady_clock::now();
  if (!on) {
    if (was_on) {
      was_on = false;
      g_smc_hyst.Clear();
      __android_log_write(ANDROID_LOG_WARN, "GTA4SMC", "small-cull: off");
    }
    return;
  }
  if (!was_on) {  // a fresh window: drop counts of an earlier run
    was_on = true;
    window = now;
    frames = 0;
    SmcReset();
    __android_log_print(ANDROID_LOG_WARN, "GTA4SMC", "small-cull: on px %d %s groups %u", px,
                        census ? "CENSUS" : "LIVE", g_smc_active.load(std::memory_order_relaxed));
    return;
  }
  ++frames;
  const double seconds = std::chrono::duration<double>(now - window).count();
  if (seconds < 5.0) return;
  SmcLog(frames, seconds);
  window = now;
  frames = 0;
}

}  // namespace
#else
namespace {
void SmcOnPresent() {}
}  // namespace
#endif
