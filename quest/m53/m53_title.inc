// the title side. Included by glue/rexglue-sdk-main/gta4-recomp/src/gta4_native_hooks.cpp right after
// gta4_sun_stagger.inc (it uses g_thold_title, kSstSlotBase / kSstConsumerIndex / kSstProducerIndex, SstgHoldOwned,
// g_scs_level, gta4_vr_carshadow::g_own_vehicle).
//
//   gta4_quest_m53_census 1   S1 diagnostic: draw-command executions per class (static model sub_821BB6D8, fragment /
//                             vehicle sub_821BFCA8, ped sub_821BBC70, player sub_821BBB70) inside the sun cascade
//                             windows, per wedge, split by T-hold's frame kind (drawn / held / undecided), plus frag
//                             commands of the player's vehicle model (own_model_frag) and of any vehicle model
//                             (frag_vehicle: model info of the player's vehicle model info class). Line "m53-census" every 300 Presents.
//   gta4_quest_m53_arm 1|2    measurement arms: 1 static-only (vehicles / peds left out of the sun atlas by the
//                             visibility scan sub_821D6DD0), 2 dynamic-only (everything else left out). Every frame,
//                             held or drawn, owned or not (cost arms, the picture changes). Line "m53-arm".
//   gta4_quest_m53_dump N     a new non-zero value: the next 2 held and 2 drawn frames write m53_title_<N>_<k>.txt
//                             (T-hold state / verdict, producer / consumer index, both slots, the basis the last
//                             drawn atlas was drawn with, the first differing basis byte, level, own vehicle) to the
//                             app files dir. The renderer writes the matching texture-15 dumps (quest/m53/m53_rec.inc).
// All default 0; off = one relaxed load per hook.

REXCVAR_DEFINE_UINT32(gta4_quest_m53_census, 0, "GTA IV/Graphics/Shadows",
                      "S1 diagnostic: 1 = count draw-command executions per class (static / fragment-vehicle / "
                      "ped / player) inside the sun cascade windows per wedge and T-hold frame kind; line m53-census "
                      "every 300 presents. 0 = off.");
REXCVAR_DEFINE_UINT32(gta4_quest_m53_arm, 0, "GTA IV/Graphics/Shadows",
                      "Measurement arm: 1 = static-only sun atlas (vehicles and peds left out), 2 = dynamic-only "
                      "(only vehicles and peds). Changes the picture; for cost measurement only. 0 = off.");
REXCVAR_DEFINE_UINT32(gta4_quest_m53_dump, 0, "GTA IV/Graphics/Shadows",
                      "S1 diagnostic: a new non-zero value dumps the light basis of the next 2 held and 2 drawn "
                      "frames to m53_title_<N>_<k>.txt (title) and texture 15 to m53_atlas_<N>_<k>.* (renderer) in "
                      "the app files dir.");

#if defined(__ANDROID__)
#include <sys/stat.h>

#include <mutex>

#include "m53/m53_logic.h"
#include "m53/m53_split.h"  // (quest_m53::SetAcc: the split's set signature in M53ScanFilter)

namespace {
std::atomic<bool> g_m53_census_on{false};
std::atomic<uint32_t> g_m53_arm{0};
std::atomic<bool> g_m53_dump_on{false};  // a dump request is pending (the cascade-end hook keeps the drawn basis)
uint32_t g_m53_countdown = 0;            // Present thread
uint32_t g_m53_log_countdown = 300;

thread_local quest_m53::WindowTracker t_m53_window;

std::mutex g_m53_mutex;  // the census and the drawn basis (render thread adds, Present thread logs / dumps)
quest_m53::CensusWindow g_m53_census;
std::array<uint8_t, 256> g_m53_drawn_slot{};  // the consumer slot at the last drawn window's end
bool g_m53_drawn_valid = false;
uint64_t g_m53_drawn_at = 0;  // the Present count of that window
// This frame at its last cascade end (T-hold resets its state at Present before M53OnPresent runs).
struct M53FrameSnap {
  bool valid = false;
  quest_m53::Kind kind = quest_m53::kKindUndecided;
  uint8_t state = 0, verdict = 0;
  uint32_t prod = 0, cons = 0;
  std::array<uint8_t, 256> ps{}, cs{};
} g_m53_snap;

// arm counters (scan thread(s))
std::atomic<uint64_t> g_m53_arm_tests{0}, g_m53_arm_drops{0}, g_m53_arm_drop_dyn{0}, g_m53_arm_drop_static{0};

void M53SplitOnPresent();  // (quest/m53/m53_split_title.inc: gta4_quest_m53_split latch, flags, the m53-split line)
void M53xOnPresent();  // (quest/m53/m53_exact_title.inc: gta4_quest_m53x latch, the Present count)

quest_m53::DumpRequest g_m53_dump;  // Present thread
uint32_t g_m53_dump_k = 0;
uint64_t g_m53_presents = 0;

std::string M53FilesDir() {
  if (const char* home = std::getenv("HOME"); home && *home) return home;
  return "/sdcard/Android/data/io.github.gta4.quest/files";
}

quest_m53::Kind M53Kind() { return quest_m53::KindOf(uint8_t(g_thold_title.state)); }

void M53Count(quest_m53::Cls c, uint8_t* base, uint32_t command) {
  if (!t_m53_window.open) {
    std::lock_guard lock(g_m53_mutex);
    ++g_m53_census.outside;
    return;
  }
  const quest_m53::Kind k = M53Kind();
  bool own = false, vehicle = false;
  if (c == quest_m53::kClsFrag && command) {
    // CDrawFragDC: the u16 at +70 is a MODEL INDEX (the only creator sub_8244BDE0 passes its entity's u16 +46, G29:
    // 18304-18313 / 18521) into the model-info pointer table 0x82B3A1A0 (the executor's own load, G4:45076-45079).
    // own = a frag command of the player's vehicle MODEL (another car of the same model also matches); vehicle = its
    // model info has the same class (vtable) as the player's vehicle model info.
    if (const uint32_t own_e = gta4_vr_carshadow::g_own_vehicle.Get()) {
      uint16_t raw, own_raw;
      std::memcpy(&raw, base + command + quest_m53::kFragIndexOff, 2);
      std::memcpy(&own_raw, base + own_e + quest_m53::kEntityModelIndexOff, 2);
      const uint32_t model = __builtin_bswap16(raw);  // (guest memory is big-endian, as LoadU32 reads it)
      const uint32_t own_model = __builtin_bswap16(own_raw);
      own = model == own_model;
      const uint32_t mi = LoadU32(base, quest_m53::kModelInfoTable + (model << 2));
      const uint32_t omi = LoadU32(base, quest_m53::kModelInfoTable + (own_model << 2));
      vehicle = mi && omi && LoadU32(base, mi) == LoadU32(base, omi);
    }
  }
  std::lock_guard lock(g_m53_mutex);
  g_m53_census.Add(k, t_m53_window.wedge, c);
  if (own) ++g_m53_census.own_model_frag[k];
  if (vehicle) ++g_m53_census.frag_vehicle[k];
}

void M53LogCensus() {
  quest_m53::CensusWindow c;
  {
    std::lock_guard lock(g_m53_mutex);
    c = g_m53_census;
    g_m53_census = {};
  }
  using quest_m53::kClsCount;
  static const char* kKind[] = {"drawn", "held", "undecided"};
  std::string line = fmt::format("m53-census: level={} hold_owned={} own_vehicle={:08X} arm={} per 300 presents:",
                                 g_scs_level.load(std::memory_order_relaxed), int(SstgHoldOwned()),
                                 gta4_vr_carshadow::g_own_vehicle.Get(), g_m53_arm.load(std::memory_order_relaxed));
  for (uint32_t k = 0; k < quest_m53::kKindCount; ++k) {
    line += fmt::format(" | {} windows={} static={} frag={} ped={} player={} own_model_frag={} frag_vehicle={} wedges(s/f/p)=",
                        kKind[k], c.windows[k], c.Total(quest_m53::Kind(k), quest_m53::kClsStatic),
                        c.Total(quest_m53::Kind(k), quest_m53::kClsFrag), c.Total(quest_m53::Kind(k), quest_m53::kClsPed),
                        c.Total(quest_m53::Kind(k), quest_m53::kClsPlayer), c.own_model_frag[k], c.frag_vehicle[k]);
    for (uint32_t w = 0; w <= quest_m53::kWedges; ++w)
      line += fmt::format("{}{}/{}/{}", w ? "," : "", c.n[k][w][quest_m53::kClsStatic], c.n[k][w][quest_m53::kClsFrag],
                          c.n[k][w][quest_m53::kClsPed] + c.n[k][w][quest_m53::kClsPlayer]);
  }
  line += fmt::format(" | outside={}", c.outside);
  (void)kClsCount;
  __android_log_write(ANDROID_LOG_WARN, "gta4-quest", line.c_str());
}

std::string M53Hex(const uint8_t* p, size_t n) {
  std::string s;
  for (size_t i = 0; i < n; ++i) {
    if (i % 16 == 0) s += fmt::format("{}+{:03}:", i ? "\n" : "", i);
    s += fmt::format(" {:02X}", p[i]);
  }
  return s;
}

// One title dump file (Present thread): the frame T-hold just finished.
void M53WriteTitleDump(const M53FrameSnap& snap) {
  const bool held = snap.kind == quest_m53::kKindHeld;
  const uint32_t prod = snap.prod, cons = snap.cons;
  const std::array<uint8_t, 256>&ps = snap.ps, &cs = snap.cs;
  std::array<uint8_t, 256> drawn{};
  bool drawn_valid;
  uint64_t drawn_at;
  {
    std::lock_guard lock(g_m53_mutex);
    drawn = g_m53_drawn_slot;
    drawn_valid = g_m53_drawn_valid;
    drawn_at = g_m53_drawn_at;
  }
  const int32_t diff = drawn_valid ? quest_m53::BasisDiff(cs.data(), drawn.data()) : -2;
  const std::string path = fmt::format("{}/m53_title_{}_{}.txt", M53FilesDir(), g_m53_dump.serial, g_m53_dump_k++);
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) {
    __android_log_print(ANDROID_LOG_WARN, "gta4-quest", "m53-dump: title open failed %s", path.c_str());
    return;
  }
  const std::string text = fmt::format(
      "m53 title dump serial={} k={} present={} kind={} thold_state={} verdict={} hold_owned={} level={} "
      "own_vehicle={:08X} producer={} consumer={} drawn_valid={} drawn_at_present={} basis_first_diff={} "
      "(guest bytes, big-endian; basis = +16..+191, receiver matrix +128..+191)\n"
      "[consumer slot]\n{}\n[producer slot]\n{}\n[drawn atlas basis: consumer slot at the last drawn window]\n{}\n",
      g_m53_dump.serial, g_m53_dump_k - 1, g_m53_presents, held ? "held" : "drawn", int(snap.state),
      int(snap.verdict), int(SstgHoldOwned()), g_scs_level.load(std::memory_order_relaxed),
      gta4_vr_carshadow::g_own_vehicle.Get(), prod, cons, int(drawn_valid), drawn_at, diff, M53Hex(cs.data(), 256),
      M53Hex(ps.data(), 256), M53Hex(drawn.data(), 256));
  std::fwrite(text.data(), 1, text.size(), f);
  std::fclose(f);
  ::chmod(path.c_str(), 0666);
  __android_log_print(ANDROID_LOG_WARN, "gta4-quest", "m53-dump: title %s kind=%s basis_first_diff=%d",
                      path.c_str(), held ? "held" : "drawn", diff);
}
}  // namespace

// The split's static set signature (gta4_quest_m53_split_set): one sun scan of a static-class entity, before the class
// filter. cand for every one; the terms for one the title accepted (its size cull / far cull / S1 verdicts are inside
// __imp__): model index s16 +46 (HD and LOD are separate entities linked by +76; a streamed model swap shows here
// too), wedge mask byte +98 (written on the accepted path, G5:43715-43719), for non-buildings the position as the
// title reads it (*(entity+32)+48 if that pointer is set, else entity+16, G5:48437-48453), quantised to 1/8 m.
void M53SetNote(uint8_t* base, quest_m53::SetAcc& acc, uint32_t entity, uint32_t type, bool accepted) {
  acc.AddCand();
  if (!accepted) return;
  const uint16_t model = LoadU16(base, entity + quest_m53::kEntityModelIndexOff);
  const uint8_t mask = base[entity + 98];
  const bool has_pos = type != quest_m53::kTypeBuilding;
  int32_t q[3] = {0, 0, 0};
  if (has_pos) {
    const uint32_t mat = LoadU32(base, entity + 32);
    const uint32_t at = mat ? mat + 48 : entity + 16;
    for (uint32_t k = 0; k < 3; ++k) q[k] = quest_m53::SetQuant(LoadF32(base, at + 4 * k));
  }
  acc.Add(quest_m53::SetTermsOf(entity, model, mask, has_pos, q[0], q[1], q[2]));
}

// The visibility scan sub_821D6DD0 with an arm on (called by its hook instead of __imp__; the stats of that hook do not
// run while an arm is on). The title's verdict is kept unless the arm's filter leaves the caster out.
// The scan with a class filter (the arms; the split's capture / dynamic frames, quest/m53/m53_split_title.inc). True:
// the filter rejected a caster the title had kept. acc (the split's set signature, null: not counted) sees the
// title's own verdict of every static sun candidate, before the filter.
bool M53ScanFilter(PPCContext& ctx, uint8_t* base, quest_m53::Filter filter, quest_m53::SetAcc* acc = nullptr) {
  const uint32_t entity = ctx.r3.u32, phase = ctx.r4.u32;
  __imp__sub_821D6DD0(ctx, base);
  const bool accepted = (ctx.r3.u32 & 0xFFu) == 0;
  if ((!accepted && !acc) || !entity || !phase) return false;  // already rejected
  const bool sun = LoadU32(base, phase) == quest_m53::kSunPhaseVtable;
  if (!sun) return false;
  const uint32_t type = quest_m53::EntityType(LoadU32(base, entity + 40));
  if (acc && !quest_m53::IsDynamicType(type)) M53SetNote(base, *acc, entity, type, accepted);
  if (!accepted) return false;
  if (!quest_m53::Drops(filter, sun, type)) return false;
  ctx.r3.u64 = 1;  // rejected (the four callers treat non-zero as culled)
  return true;
}
void M53Scan(PPCContext& ctx, uint8_t* base, uint32_t arm) {
  const uint32_t entity = ctx.r3.u32, phase = ctx.r4.u32;
  const bool sun = entity && phase && LoadU32(base, phase) == quest_m53::kSunPhaseVtable;
  const bool dropped = M53ScanFilter(ctx, base, quest_m53::ArmFilter(arm));
  if (!sun) return;
  // (the arm's counters as before: tests = sun scans the title kept, drops = of those, the filter's)
  if ((ctx.r3.u32 & 0xFFu) == 0 || dropped) g_m53_arm_tests.fetch_add(1, std::memory_order_relaxed);
  if (!dropped) return;
  g_m53_arm_drops.fetch_add(1, std::memory_order_relaxed);
  const uint32_t type = quest_m53::EntityType(LoadU32(base, entity + 40));
  (quest_m53::IsDynamicType(type) ? g_m53_arm_drop_dyn : g_m53_arm_drop_static).fetch_add(1, std::memory_order_relaxed);
}
// The static model command executor's hook (sub_821BB6D8, declared ahead of it inside the file's anonymous namespace
// in gta4_native_hooks.cpp: defined in the same, reopened, anonymous namespace).
namespace {
void M53StaticNote(uint8_t* base) {
  if (g_m53_census_on.load(std::memory_order_relaxed)) [[unlikely]] M53Count(quest_m53::kClsStatic, base, 0);
}
}  // namespace
bool M53ArmOn() { return g_m53_arm.load(std::memory_order_relaxed) != 0; }
uint32_t M53Arm() { return g_m53_arm.load(std::memory_order_relaxed); }

// Cascade begin / end (sub_82272428 / sub_822728D8 hooks, render thread).
void M53CascadeBegin(int32_t cascade) {
  if (g_m53_census_on.load(std::memory_order_relaxed)) t_m53_window.Begin(cascade);
}
void M53CascadeEnd(uint8_t* base) {
  const bool census = g_m53_census_on.load(std::memory_order_relaxed);
  const quest_m53::Kind k = M53Kind();
  if (census) t_m53_window.End();
  const bool dump = g_m53_dump_on.load(std::memory_order_relaxed);
  if (!census && !dump) return;
  std::lock_guard lock(g_m53_mutex);
  if (census) ++g_m53_census.windows[k];
  if (dump) {
    M53FrameSnap& s = g_m53_snap;
    s.prod = LoadU32(base, kSstProducerIndex);
    s.cons = LoadU32(base, kSstConsumerIndex);
    std::memcpy(s.ps.data(), base + kSstSlotBase + (s.prod & 1u) * kSstSlotStride, 256);
    std::memcpy(s.cs.data(), base + kSstSlotBase + (s.cons & 1u) * kSstSlotStride, 256);
    s.kind = k;
    s.state = uint8_t(g_thold_title.state);
    s.verdict = uint8_t(g_thold_title.verdict);
    s.valid = true;
    if (k == quest_m53::kKindDrawn) {
      g_m53_drawn_slot = s.cs;
      g_m53_drawn_valid = true;
      g_m53_drawn_at = g_m53_presents;
    }
  }
}
bool M53HooksOn() {
  return g_m53_census_on.load(std::memory_order_relaxed) || g_m53_dump_on.load(std::memory_order_relaxed);
}

// Present thread (after SstOnPresent): cvar latch every 8th Present, the census line, the title dumps.
void M53OnPresent(uint8_t* base) {
  ++g_m53_presents;
  if (g_m53_countdown == 0) {
    g_m53_countdown = 8;
    g_m53_census_on.store(REXCVAR_GET(gta4_quest_m53_census) != 0, std::memory_order_relaxed);
    const uint32_t arm = REXCVAR_GET(gta4_quest_m53_arm);
    if (arm != g_m53_arm.load(std::memory_order_relaxed))
      __android_log_print(ANDROID_LOG_WARN, "gta4-quest", "m53-arm: arm=%u (1 static-only, 2 dynamic-only)", arm);
    g_m53_arm.store(arm <= 2 ? arm : 0u, std::memory_order_relaxed);
    if (g_m53_dump.Arm(REXCVAR_GET(gta4_quest_m53_dump), 2)) {
      g_m53_dump_k = 0;
      {
        std::lock_guard lock(g_m53_mutex);
        g_m53_drawn_valid = false;  // the drawn basis must come from a window seen after the request
      }
      __android_log_print(ANDROID_LOG_WARN, "gta4-quest", "m53-dump: request %u (2 held + 2 drawn frames)",
                          g_m53_dump.serial);
    }
    g_m53_dump_on.store(g_m53_dump.pending(), std::memory_order_relaxed);
  }
  --g_m53_countdown;
  M53SplitOnPresent();  // Split (quest/m53/m53_split_title.inc; off: a latch every 8th Present)
  M53xOnPresent();  // M53X exact split (quest/m53/m53_exact_title.inc; off: a relaxed fetch_add on every Present + a
                    // latch every 8th)
  if (g_m53_dump_on.load(std::memory_order_relaxed)) {
    M53FrameSnap snap;
    {
      std::lock_guard lock(g_m53_mutex);
      snap = g_m53_snap;
      g_m53_snap.valid = false;
    }
    if (snap.valid && snap.kind != quest_m53::kKindUndecided && g_m53_dump.Take(snap.kind == quest_m53::kKindHeld))
      M53WriteTitleDump(snap);
    if (!g_m53_dump.pending()) g_m53_dump_on.store(false, std::memory_order_relaxed);
  }
  (void)base;
  if (--g_m53_log_countdown == 0) {
    g_m53_log_countdown = 300;
    if (g_m53_census_on.load(std::memory_order_relaxed)) M53LogCensus();
    if (const uint32_t arm = g_m53_arm.load(std::memory_order_relaxed))
      __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                          "m53-arm: arm=%u per 300 presents: sun_tests=%llu drops=%llu drop_dynamic=%llu "
                          "drop_static=%llu",
                          arm, (unsigned long long)g_m53_arm_tests.exchange(0),
                          (unsigned long long)g_m53_arm_drops.exchange(0),
                          (unsigned long long)g_m53_arm_drop_dyn.exchange(0),
                          (unsigned long long)g_m53_arm_drop_static.exchange(0));
  }
}
#else
inline void M53OnPresent(uint8_t*) {}
#endif  // __ANDROID__

// The three draw-command executors the census counts (the static one, sub_821BB6D8, counts from its existing hook).
extern "C" void sub_821BFCA8(PPCContext& ctx, uint8_t* base) {  // CDrawFragDC (vehicles / fragments)
#if defined(__ANDROID__)
  if (g_m53_census_on.load(std::memory_order_relaxed)) [[unlikely]] M53Count(quest_m53::kClsFrag, base, ctx.r3.u32);
  if (quest_q3s_cabin::t_g_scope) [[unlikely]] {  // Q3S CABIN census (count only; quest/cabin)
    bool q3s_model = false;
    const quest_q3s_cabin::Cls q3s_cls = Q3sCabinFragCls(base, ctx.r3.u32, &q3s_model);
    const Q3sCabinCmd q3s_cmd(q3s_cls, q3s_model);
    // Mode 3 (diagnostic, wrong picture): the own vehicle's G-buffer command is dropped.
    if (q3s_cls == quest_q3s_cabin::kOwn &&
        quest_q3s_cabin::g_mode.load(std::memory_order_relaxed) == quest_q3s_cabin::kModeSkipOwn) [[unlikely]]
      return;
    // Modes 4 / 5 (own-vehicle depth pre-pass): the title built the vehicle's commands twice (Q3sCabinWalk); each
    // executes at most ONCE here, the first copy of a verified pair depth / stencil only, the second as recorded
    // (Q3sCabinPass sets the role, Q3sCabinPassGuard in the DIP hook applies it per draw). A first copy whose pair
    // could not be verified is a duplicate of what the title draws anyway: not executed, as in mode 3.
    if (q3s_cls == quest_q3s_cabin::kOwn && Q3sCabinPassWanted()) [[unlikely]] {
      const Q3sCabinPass q3s_pass(base, ctx.r3.u32);
      if (q3s_pass.skip()) return;
      __imp__sub_821BFCA8(ctx, base);
      return;
    }
    __imp__sub_821BFCA8(ctx, base);
    return;
  }
#endif
  __imp__sub_821BFCA8(ctx, base);
}
extern "C" void sub_821BBC70(PPCContext& ctx, uint8_t* base) {  // CDrawPedDC
#if defined(__ANDROID__)
  if (g_m53_census_on.load(std::memory_order_relaxed)) [[unlikely]] M53Count(quest_m53::kClsPed, base, 0);
  if (quest_q3s_cabin::t_g_scope) [[unlikely]] {  // Q3S CABIN census (count only)
    const Q3sCabinCmd q3s_cmd(quest_q3s_cabin::kPed, false);
    __imp__sub_821BBC70(ctx, base);
    return;
  }
#endif
  __imp__sub_821BBC70(ctx, base);
}
extern "C" void sub_821BBB70(PPCContext& ctx, uint8_t* base) {  // CDrawPlayerDC
#if defined(__ANDROID__)
  if (g_m53_census_on.load(std::memory_order_relaxed)) [[unlikely]] M53Count(quest_m53::kClsPlayer, base, 0);
  if (quest_q3s_cabin::t_g_scope) [[unlikely]] {  // Q3S CABIN census (count only)
    const Q3sCabinCmd q3s_cmd(quest_q3s_cabin::kPed, false);
    __imp__sub_821BBB70(ctx, base);
    return;
  }
#endif
  __imp__sub_821BBB70(ctx, base);
}
