// The held sun basis + T-hold ("Slice 1 implementation" there). Included once by gta4_native_hooks.cpp right after
// gta4_sun_stagger_log.inc (its addresses and helpers, the basis hook sub_82273280 that calls SstgBasis). No new GPU
// pass, no new command, no partial atlas. Every switch is a hot-reload cvar, all off by default; off: one relaxed load
// in the basis hook, in T-hold's decision (TholdDecide), in the cascade begin callback and in the Present.
//
// (b) gta4_quest_sun_stagger 1 = hold only (main thread, the basis hook): __imp__sub_82273280 runs (K1: skipping it
//     would serve 2-frame-old data), then on a HOLD call exactly these bytes are overwritten with the held copy:
//       the producer slot's +16..+19 and +64..+191 (C5: +20..+63 and +208 are the title's inputs, never written),
//       the apex 8 B at 0x82C58C30 (C4: +8 is live data of sub_82270FB0),
//       0x82C5D550..0x82C5D57F (48 B, C3: the cache key and the mask's diagonal axes A / B; the planes from 0x82C5D580,
//       the camera 0x82C5D470 and the cull ref stay live).
//     On P == C (the slot indices at the call's entry) the consumer IS the producer slot, so the producer write covers
//     it (the other slot p^1 is not read this frame and holds the previous call's output -- the held copy already, or
//     the negative control's lie, which a write there destroyed).
//     RE-CENTRE (no overwrite: the title's own output of this call becomes the held copy) when: no held copy; the
//     camera's light-plane distance from the held apex > gta4_quest_sun_stagger_recentre_m (3.0; the camera offset
//     projected on the HELD axes A / B divided by their lengths -- metres whatever the title's axis scale *0x820BECF4
//     is; the apex is the camera's projection, apex_off = 0); the camera's offset ALONG the light (the held A x B) >
//     gta4_quest_sun_stagger_recentre_light_m (9.0: a climb / fall under a high sun keeps +112's light-z translation
//     otherwise); a camera jump > 5 m since the previous call; a basis row (+64 / +80 / +96) turned more than
//     gta4_quest_sun_stagger_row_deg (0.25 = the sun trigger, so T-hold's sun redraws draw a fresh basis) from the held
//     row; a K10 field (+16 +20 +24 +44 +52, bitwise; +16 is the call's own output, compared before the overwrite)
//     changed; the render side's fault (`moved`, below).
//     PASS-THROUGH (no overwrite; the held copy is dropped, the next call re-takes it): the night cut (+20 < 1, the M9
//     0.5 m range: part A); an invalid guest state (another caller LR than 0x82524610, the all-flag 0x82B85394 == 1,
//     loop first / end != 0 / 4, a non-finite or zero camera / axis / row); T-hold not owning its last decision
//     (without T1 the recorder's own rule would keep a map over a re-centre; the gate reads the PREVIOUS decision: on
//     the first not-owned frame the recorder may keep a map over one re-centre, today-sized drift for a frame); a
//     refusal (gta4_quest_shadow_stagger != 0: S2-A rebuilds the map over frames with its own matrices). A pass call
//     publishes its slot hash (a 4-entry ring): T-hold runs today's rule on that basis, no (c) redraw, no (e).
// (c) T-hold (TholdDecide, the render / Present thread): with the mode on, every owned decision hashes the CONSUMER
//     slot +16..+191 (the basis this frame's casters and receivers read, U4) and drops the map before M12Decide
//     (quest_thold::DecideIn::sst_redraw, the record's kDriveBitSst; gta4_quest_thold_verify replays it) when that hash
//     differs from the hash at the last redraw T-hold decided: a held atlas is only ever sampled with the basis it was
//     drawn with, exact by construction, on the render thread, no ring. Night / no data / not owned forget the drawn
//     hash (the map is gone or the recorder decides). The drawn atlas follows what the title DID (Decision::drop), not
//     the record's verdict (T-hold's N2 / N3 controls: unknown atlas, forget it). A consumer basis that is a published
//     pass-through hash takes today's rule. Refused (gta4_quest_shadow_stagger != 0): T-hold untouched. The cascade
//     begin callbacks (after T3's decision) re-hash the slot: a change after the decision is `moved` (moved_hold: on a
//     hold frame; moved_peqc: producer == consumer index then, the main thread may be writing that slot), a fault for
//     the main thread (re-centre) and the drawn atlas is forgotten (a redraw may have mixed two bases). The mode's off
//     edge forces T-hold's next 3 owned decisions at a shadow command to redraw (the kept atlas used the held basis;
//     the main thread may serve one or two more held slots after the latch).
// (d) Oracle: gta4_quest_shadow_held 1 (count only, no S1) + gta4_quest_shadow_held_check 1 -> sh-held bad=0 (receivers
//     on held frames bound to the matrix their map was drawn with). Negative control gta4_quest_sun_stagger_negctl N
//     (1..64): every N-th hold call skips the overwrite (the producer slot keeps the title's fresh basis) and declares
//     that slot's hash held (g_sstg_neg_hash); T-hold takes it for the drawn basis (neg_lie), holds when the age allows,
//     and the receivers sample the old atlas with the new matrix -> sh-held bad > 0 while moving.
// (e) gta4_quest_sun_stagger_t1 1 (with the mode on): T-hold's move trigger (0.5 m) is replaced by the redraw of
//     (c) (= every re-centre) and the age cap: redraw an atlas older than gta4_quest_sun_stagger_cap_ms (110), or
//     _cap_heavy_ms (140) while the fps EMA over 16 Presents is below gta4_quest_sun_stagger_heavy_fps (27.5; C6's
//     cliff). The view-turn trigger stays T-hold's own unless gta4_quest_sun_stagger_t1_turn_deg > 0 (30 = the view
//     cut): the caster planes 0x82C5D580 are the live view frustum (K2), so after a head turn the casters of the newly
//     visible region are missing from a held atlas until the next redraw. The record carries the parameters (move_m
//     1e9, turn_deg, max_ms = the cap, drive_interval 0), so the verify replays them; the sun / night rules, the camera
//     cut (a jump > 5 m re-centres) and force stay.
//
// Line (logcat tag LibertyRecomp via QuestLogLong, every 150 Presents while the mode is on):
//   sstg w= mode= t1= negctl= refused= | main: calls= hold= recentre first/jump/move/light/rot/k10/fault= pass
//        night/invalid/t1off/refused= p_eq_c= neg_skips= epoch= dist_m mean/max= (light plane, hold calls)
//        lz_m max= (along the light, hold calls) axis_len= (|A| mean: 1 = the title's axes are unit) |
//        T1: frames= dec= v hold/redraw/night/nodata/notowned= hash_redraw= neg_lie= neg_miss= (1: negctl skipped but
//        T-hold never saw the lie -- the control is blind, the window's bad=0 proves nothing) pass_rule= (decisions on
//        a pass-through basis: today's rule) t1neg= (T-hold N2 / N3 decisions: drawn atlas forgotten) live_only=
//        (redraws whose held bytes were equal: the title changed +20..+63) relaxed= heavy= fps_ema= cap_ms= age_ms
//        mean/max= (hold decisions) moved= moved_hold= moved_peqc= late_redraw= (redraws decided at the Present: not
//        counted as drawn) off_redraw= (the off edge's forced redraws)
// Default 1; the shadow lag is 0.1 s, 0.14 s in heavy segments.
REXCVAR_DEFINE_UINT32(gta4_quest_sun_stagger, 1, "GTA IV/Graphics/Shadows",
                      "A4 slice 1: 1 = hold the sun-shadow basis between re-centres; T-hold redraws whenever the "
                      "basis differs from the drawn atlas's. 0 = off")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_sun_stagger_recentre_m, 3.0, "GTA IV/Graphics/Shadows",
                      "A4 slice 1: re-centre the held sun basis after the camera moved this far in the light plane "
                      "(metres)")
    .range(0.25, 50.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_sun_stagger_recentre_light_m, 9.0, "GTA IV/Graphics/Shadows",
                      "A4 slice 1: re-centre the held sun basis after the camera moved this far along the light "
                      "(metres; a climb / fall under a high sun)")
    .range(0.5, 500.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_sun_stagger_row_deg, 0.25, "GTA IV/Graphics/Shadows",
                      "A4 slice 1: re-centre the held sun basis when a basis row turned more than this (degrees; "
                      "0.25 = the sun trigger)")
    .range(0.01, 10.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// Default 1; the shadow lag is 0.1 s, 0.14 s in heavy segments.
REXCVAR_DEFINE_UINT32(gta4_quest_sun_stagger_t1, 1, "GTA IV/Graphics/Shadows",
                      "A4 slice 1 (needs gta4_quest_sun_stagger 1): 1 = T-hold redraws the sun shadows on a "
                      "re-centre or at the age cap instead of after a 0.5 m move (the view turn: _t1_turn_deg)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// Default 30: newly visible shadows may appear 110-140 ms late after a fast head turn (up to ~0.14 s of shadow lag
// is accepted).
REXCVAR_DEFINE_DOUBLE(gta4_quest_sun_stagger_t1_turn_deg, 30.0, "GTA IV/Graphics/Shadows",
                      "A4 slice 1 (gta4_quest_sun_stagger_t1): T-hold's view-turn trigger (degrees) while relaxed; "
                      "0 = T-hold's own (gta4_quest_shadow turn), 30 = the view cut (casters of a newly visible "
                      "region stay missing until the age cap)")
    .range(0.0, 90.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_sun_stagger_cap_ms, 110, "GTA IV/Graphics/Shadows",
                      "A4 slice 1 (gta4_quest_sun_stagger_t1): redraw a held sun-shadow atlas older than this (ms)")
    .range(20, 1000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_sun_stagger_cap_heavy_ms, 140, "GTA IV/Graphics/Shadows",
                      "A4 slice 1 (gta4_quest_sun_stagger_t1): the age cap (ms) while the fps EMA is below "
                      "gta4_quest_sun_stagger_heavy_fps")
    .range(20, 1000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_sun_stagger_heavy_fps, 27.5, "GTA IV/Graphics/Shadows",
                      "A4 slice 1 (gta4_quest_sun_stagger_t1): below this fps (EMA over 16 frames) the heavy age "
                      "cap applies")
    .range(0.0, 120.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_sun_stagger_negctl, 0, "GTA IV/Graphics/Shadows",
                      "A4 slice 1 negative control: every N-th held frame keeps the title's own basis while T-hold "
                      "is told it is held (gta4_quest_shadow_held_check must report bad > 0). Wrong shadows. 0 = off")
    .range(0, 64)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// quest/m28/sst_spread.h: spread an AGE redraw of the sun atlas over two frames (cascades A on the redraw frame, B on
// the next held frame). Only the DRY RUN is built: 1 = the planner runs on the real T-hold decisions and the real
// caster draws per cascade (the draw hooks between a cascade's begin callback exit and its end callback, the Present
// thread) and prints what the spread would carry per frame (line `sstg-spread` every 150 Presents). Nothing in the
// picture or the stream changes. The live spread (2) is not built: it needs a per-wedge depth reset of the atlas (U3
// open) that the recorder executes, and a continuation record the recorder accepts (sst_spread.h). Off: one relaxed
// load per draw / cascade hook / Present.
REXCVAR_DEFINE_UINT32(gta4_quest_sun_stagger_spread, 0, "GTA IV/Graphics/Shadows",
                      "sun-atlas redraw spread: 1 = dry run (count only: per-cascade casters, the "
                      "would-be load of a 2-frame spread of age redraws, line sstg-spread). The live spread is not "
                      "built")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

#if defined(__ANDROID__)
namespace {
constexpr uint32_t kSstgHashOff = 16, kSstgHashLen = 176;  // (c): the slot's +16..+191
constexpr uint32_t kSstgApexLen = 8, kSstgCacheLen = 48;    // C4 / C3
constexpr double kSstgJumpM = 5.0;
constexpr uint32_t kSstgPassRing = 4;    // pass-through hashes the render thread may still decide on (1-2 calls ahead)
constexpr uint32_t kSstgOffRedraws = 3;  // the off edge: forced redraws (owned, at a shadow command)
constexpr double kSstgMoveOff = 1.0e9;                      // (e): the move trigger never fires
constexpr uint32_t kSstgWindow = 150;
enum SstgWhy : uint32_t {
  kSstgHold = 0,
  // re-centre (the title's output becomes the held copy)
  kSstgFirst, kSstgJump, kSstgMove, kSstgLight, kSstgRot, kSstgK10, kSstgFault,
  // pass-through (no hold, the held copy dropped)
  kSstgNight, kSstgInvalid, kSstgT1Off, kSstgRefused,
  kSstgWhys,
};

// latched by the Present thread (SstgLatch / SstgOnPresent), read by the main thread and T-hold's decision
std::atomic<uint32_t> g_sstg_t1{0}, g_sstg_negctl{0};
std::atomic<float> g_sstg_recentre_m{3.0f}, g_sstg_recentre_light_m{9.0f}, g_sstg_row_deg{0.25f};
std::atomic<float> g_sstg_t1_turn_deg{0.0f};
std::atomic<bool> g_sstg_refused{false};
std::atomic<bool> g_sstg_reset{false};      // main thread: drop the held copy (the mode went on / off)
std::atomic<bool> g_sstg_t1_owned{false};   // T-hold owned its last decision (render -> main)
bool SstgHoldOwned() { return g_sstg_t1_owned.load(std::memory_order_relaxed); }
std::atomic<bool> g_sstg_fault{false};      // render -> main: `moved`, re-centre
std::atomic<uint64_t> g_sstg_neg_hash{0};   // (d): the producer slot hash the main thread declared held
// main -> render: the slot hashes of the last pass-through calls (0 = none); cleared at a re-centre
std::array<std::atomic<uint64_t>, kSstgPassRing> g_sstg_pass_hash{};
std::atomic<uint32_t> g_sstg_pass_next{0};
std::atomic<uint8_t*> g_sstg_base{nullptr};

// ---- (b) the main thread ----
struct SstgHeld {
  bool have = false;
  std::array<uint8_t, 4> s16{};
  std::array<uint8_t, 128> s64{};
  std::array<uint8_t, kSstgApexLen> apex{};
  std::array<uint8_t, kSstgCacheLen> cache{};
  std::array<float, 3> cam{}, a{}, b{};
  std::array<std::array<float, 3>, 3> rows{};
  std::array<uint32_t, 5> k10{};
};
struct SstgMain {  // only the basis hook (main thread) touches it
  SstgHeld held;
  std::array<float, 3> cam_prev{};
  bool cam_prev_have = false;
  uint64_t epoch = 0, hold_tick = 0;
  uint64_t nf_prev = 0;  // A4 fix: the non-finite word mask of the previous call (bit 0 +16, 1..32 +64.., 33 / 34 apex)
};
SstgMain g_sstg_m;
struct SstgMainStats {  // g_sstg_mutex (main thread writes, the Present thread prints)
  uint64_t calls = 0, holds = 0, p_eq_c = 0, neg_skips = 0, dist_n = 0, epoch = 0, axis_n = 0;
  // A4 fix: why `finite` failed -- 0 base (camera / axes), 1 rows xyz, 2 a TRANSIENT non-finite word in +16 / +64..+191
  // / apex (it was finite on the previous call), 3 p > 1, 4 c > 1; persistent = calls with a word that was non-finite
  // on the previous call too (passed); nf_first = the word index (0 = +16, 1..32 = +64.., 33 / 34 = apex) of the first
  // non-finite word, histogram of the 3 most frequent in the log
  std::array<uint64_t, 5> fin_fail{};
  uint64_t persistent = 0;
  std::array<uint64_t, 35> nf_first{};
  std::array<uint64_t, kSstgWhys> why{};
  double dist_sum = 0, dist_max = 0, lz_max = 0, axis_sum = 0;
};
std::mutex g_sstg_mutex;
SstgMainStats g_sstg_stats;

std::array<float, 3> SstgCross(const std::array<float, 3>& a, const std::array<float, 3>& b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
void SstgClearPassRing() {
  for (auto& h : g_sstg_pass_hash) h.store(0, std::memory_order_relaxed);
}
bool SstgIsPassHash(uint64_t hash) {
  if (!hash) return false;
  for (const auto& h : g_sstg_pass_hash)
    if (h.load(std::memory_order_relaxed) == hash) return true;
  return false;
}

void SstgPutSlot(uint8_t* base, uint32_t slot, const SstgHeld& h) {
  std::memcpy(GuestPointer(base, slot + 16), h.s16.data(), h.s16.size());
  std::memcpy(GuestPointer(base, slot + 64), h.s64.data(), h.s64.size());
}

void SstgBasis(uint8_t* base, uint32_t lr, uint32_t p, uint32_t c) {
  auto& m = g_sstg_m;
  auto& h = m.held;
  if (g_sstg_reset.exchange(false, std::memory_order_relaxed)) [[unlikely]] {
    h = {};
    m.cam_prev_have = false;
    m.hold_tick = 0;
  }
  const uint32_t slot = SstSlot(p);
  // the title's own output of this call (and its inputs)
  const std::array<float, 3> cam = SstVec3(base, kSstCamera);
  const std::array<float, 3> a = SstVec3(base, kSstAxes), b = SstVec3(base, kSstAxes + 16);
  std::array<std::array<float, 3>, 3> rows{};
  const double alen = SstLen(a), blen = SstLen(b);
  bool finite = SstFinite3(cam) && SstFinite3(a) && SstFinite3(b) && alen > 1e-6 && blen > 1e-6 &&
                std::isfinite(alen) && std::isfinite(blen);
  for (uint32_t r = 0; r < 3; ++r) {
    rows[r] = SstVec3(base, slot + 64 + 16 * r);
    finite = finite && SstFinite3(rows[r]);
  }
  // A4 hardening (crash): every float the hold may keep must be finite (+16..+19, +64..+191, the 8 B apex), so a
  // one-frame title NaN never persists for a whole held epoch; and the double-buffer indices must be 0/1 (the title
  // uses them unmasked, SstSlot masks with &1).
  // A4 fix: that check failed on EVERY call from m46e on (hold 0, pass invalid 150/150 in day windows): some words of
  // +16 / +64..+191 / apex are not finite floats in the title's own output (W pads or non-float words). A word that was
  // non-finite on the previous call too is the title's steady content, and holding it keeps exactly what the title
  // writes; only a word that turned non-finite on THIS call (a transient title NaN) blocks the hold, which is what the
  // hardening was for.
  const uint32_t fin_base = finite ? 0u : 1u;  // (stats: base or rows)
  bool rows_ok = true;
  for (uint32_t r = 0; r < 3; ++r) rows_ok = rows_ok && SstFinite3(rows[r]);
  uint64_t nf = std::isfinite(SstF(base, slot + 16)) ? 0u : 1u;
  for (uint32_t w = 0; w < 32; ++w)
    if (!std::isfinite(SstF(base, slot + 64 + 4 * w))) nf |= uint64_t(1) << (1 + w);
  if (!std::isfinite(SstF(base, kSstApex))) nf |= uint64_t(1) << 33;
  if (!std::isfinite(SstF(base, kSstApex + 4))) nf |= uint64_t(1) << 34;
  const uint64_t nf_transient = nf & ~m.nf_prev;
  m.nf_prev = nf;
  finite = finite && !nf_transient && p <= 1 && c <= 1;
  std::array<uint32_t, 5> k10{};
  for (size_t i = 0; i < k10.size(); ++i) k10[i] = LoadU32(base, slot + kSstK10[i]);
  const float range = SstF(base, slot + 20);
  const bool invalid = lr != kSstBasisLr || LoadU32(base, kSstAllFlag) == 1 || LoadU32(base, kSstLoopFirst) != 0 ||
                       LoadU32(base, kSstLoopEnd) != 4 || !finite;
  const bool render_fault = g_sstg_fault.exchange(false, std::memory_order_relaxed);
  const bool jump = m.cam_prev_have && SstFinite3(cam) && SstLen(SstSub(cam, m.cam_prev)) > kSstgJumpM;
  m.cam_prev = cam;
  m.cam_prev_have = SstFinite3(cam);

  double dist = 0, lz = 0;
  SstgWhy why = kSstgHold;
  if (g_sstg_refused.load(std::memory_order_relaxed)) why = kSstgRefused;
  else if (!g_sstg_t1_owned.load(std::memory_order_relaxed)) why = kSstgT1Off;
  else if (!(range >= 1.0f)) why = kSstgNight;  // (NaN too)
  else if (invalid) why = kSstgInvalid;
  else if (!h.have) why = kSstgFirst;
  else if (render_fault) why = kSstgFault;
  else if (jump) why = kSstgJump;
  else {
    // metres on the held axes (unit-normalised: the title scales A / B by *0x820BECF4), and along the light (the
    // held A x B)
    const std::array<float, 3> d = SstSub(cam, h.cam);
    const double da = SstDot(d, h.a) / SstLen(h.a), db = SstDot(d, h.b) / SstLen(h.b);
    dist = std::sqrt(da * da + db * db);
    const std::array<float, 3> n = SstgCross(h.a, h.b);
    const double nlen = SstLen(n);
    lz = nlen > 0 ? std::fabs(SstDot(d, n) / nlen) : 0.0;
    if (!(dist <= double(g_sstg_recentre_m.load(std::memory_order_relaxed)))) why = kSstgMove;
    else if (!(lz <= double(g_sstg_recentre_light_m.load(std::memory_order_relaxed)))) why = kSstgLight;
    const double row_deg = double(g_sstg_row_deg.load(std::memory_order_relaxed));
    for (uint32_t r = 0; r < 3 && why == kSstgHold; ++r)
      if (SstAngleDeg(rows[r], h.rows[r]) > row_deg) why = kSstgRot;
    if (why == kSstgHold && k10 != h.k10) why = kSstgK10;
  }

  bool neg_skip = false;
  if (why >= kSstgNight) {  // pass-through: the title's output stays, the held copy goes
    h.have = false;
    m.hold_tick = 0;
    // T-hold runs today's rule on this basis (a fresh title basis every frame forced a redraw on every owned day
    // frame -- part A, invalid, not owned)
    const uint32_t i = g_sstg_pass_next.fetch_add(1, std::memory_order_relaxed) % kSstgPassRing;
    g_sstg_pass_hash[i].store(SstHash(base, slot + kSstgHashOff, kSstgHashLen), std::memory_order_relaxed);
  } else if (why != kSstgHold) {  // re-centre: this call's output becomes the held copy
    quest_xr::TdgAdd(quest_tdg::kSstgRecentre, 1);  // TDG
    SstgClearPassRing();  // (an older pass basis with the same bytes would otherwise skip (c))
    std::memcpy(h.s16.data(), GuestPointer(base, slot + 16), h.s16.size());
    std::memcpy(h.s64.data(), GuestPointer(base, slot + 64), h.s64.size());
    std::memcpy(h.apex.data(), GuestPointer(base, kSstApex), h.apex.size());
    std::memcpy(h.cache.data(), GuestPointer(base, kSstSplitCache), h.cache.size());
    h.cam = cam;
    h.a = a;
    h.b = b;
    h.rows = rows;
    h.k10 = k10;
    h.have = true;
    ++m.epoch;
    m.hold_tick = 0;
  } else {  // hold
    const uint32_t neg = g_sstg_negctl.load(std::memory_order_relaxed);
    ++m.hold_tick;
    if (neg && m.hold_tick % neg == 0) [[unlikely]] {  // (d) skip the overwrite, declare the slot held
      neg_skip = true;
      g_sstg_neg_hash.store(SstHash(base, slot + kSstgHashOff, kSstgHashLen), std::memory_order_relaxed);
    } else {
      SstgPutSlot(base, slot, h);  // (P == C: this is the consumer slot too)
      std::memcpy(GuestPointer(base, kSstApex), h.apex.data(), h.apex.size());
      std::memcpy(GuestPointer(base, kSstSplitCache), h.cache.data(), h.cache.size());
    }
  }

  std::lock_guard lock(g_sstg_mutex);
  auto& s = g_sstg_stats;
  ++s.calls;
  ++s.why[why];
  if (why == kSstgHold) {
    ++s.holds;
    ++s.dist_n;
    s.dist_sum += dist;
    s.dist_max = std::max(s.dist_max, dist);
    s.lz_max = std::max(s.lz_max, lz);
  }
  if (finite) {
    ++s.axis_n;
    s.axis_sum += alen;
    if (nf) ++s.persistent;
  } else if (fin_base) {
    ++s.fin_fail[rows_ok ? 0 : 1];
  } else if (nf_transient) {
    ++s.fin_fail[2];
  } else if (p > 1) {
    ++s.fin_fail[3];
  } else {
    ++s.fin_fail[4];
  }
  if (nf) ++s.nf_first[uint32_t(__builtin_ctzll(nf))];
  if (p == c) ++s.p_eq_c;
  if (neg_skip) ++s.neg_skips;
  s.epoch = m.epoch;
}

// ---- (c) / (e) T-hold's decision (the render / Present thread) ----
struct SstgT1State {
  // the atlas T-hold last decided to draw: the consumer slot hash then, its held bytes' hash, the decision time
  uint64_t drawn = 0, drawn_held = 0;
  bool have_drawn = false;
  bool drawn_pass = false;  // the drawn atlas's basis was a pass-through one (the title's own)
  int64_t drawn_ns = 0;
  // this frame's decision (reset at the Present)
  uint64_t decided = 0, decided_held = 0;
  bool decided_valid = false, decided_pass = false;
  // the fps EMA (Present to Present)
  int64_t present_prev = 0;
  double dt_ema_ns = 0;
  bool heavy = false;
  uint32_t cap = 110;
  // window counters
  uint64_t frames = 0, dec = 0, hash_redraw = 0, neg_lie = 0, live_only = 0, relaxed = 0, heavy_dec = 0;
  uint64_t moved = 0, moved_hold = 0, moved_peqc = 0, age_n = 0, late_redraw = 0, pass_rule = 0, t1neg = 0;
  uint64_t off_redraw = 0;
  std::array<uint64_t, 6> v{};
  double age_sum = 0, age_max = 0;
  uint64_t window = 0;
};
SstgT1State g_sstg_t1s;

uint64_t SstgHeldHash(uint8_t* base, uint32_t slot) {  // the held bytes only (+16..+19, +64..+191)
  return SstHash(base, slot + 16, 4) ^ (SstHash(base, slot + 64, 128) * 0x9E3779B97F4A7C15ull);
}

// Called by TholdDecide while the mode is on or the off edge's forced redraws are pending (g_sstg_off_redraws).
void SstgT1Before(quest_thold::DecideIn& in) {
  auto& s = g_sstg_t1s;
  s.decided_valid = false;
  // the off edge: the kept atlas was drawn with a held basis; the next owned decisions at a shadow command redraw
  // (several: the main thread may still serve held slots for a frame or two after the latch)
  if (const uint32_t off = g_sstg_off_redraws.load(std::memory_order_relaxed)) [[unlikely]] {
    if (in.owned && !in.late) {
      in.sst_redraw = true;
      g_sstg_off_redraws.store(off - 1, std::memory_order_relaxed);
      ++s.off_redraw;
    }
    if (!g_sstg_mode.load(std::memory_order_relaxed)) return;
  }
  if (!in.owned) return;
  // refused (gta4_quest_shadow_stagger != 0): the main thread passes through and T-hold is today's
  if (g_sstg_refused.load(std::memory_order_relaxed)) return;
  uint8_t* base = g_sstg_base.load(std::memory_order_relaxed);
  if (!base) return;
  const uint32_t cons = SstSlot(LoadU32(base, kSstConsumerIndex));
  s.decided = SstHash(base, cons + kSstgHashOff, kSstgHashLen);
  s.decided_held = SstgHeldHash(base, cons);
  s.decided_valid = true;
  s.decided_pass = SstgIsPassHash(s.decided);
  ++s.dec;
  if (s.decided_pass) {  // a pass-through basis (night cut, invalid, not owned): today's rule ...
    ++s.pass_rule;
    // ... over an atlas drawn with a title basis too: from a held-basis (or unknown) atlas, redraw once (the 0.5 m
    // bound is from the last redraw's camera, the held apex could be recentre_m further)
    if (!s.have_drawn || !s.drawn_pass) in.sst_redraw = true;
    return;
  }
  bool same = s.have_drawn && s.decided == s.drawn;
  if (!same && s.have_drawn && s.decided == g_sstg_neg_hash.load(std::memory_order_relaxed)) [[unlikely]] {
    same = true;  // (d) the negative control: the main thread declared this basis held
    ++s.neg_lie;
  }
  if (!same) {
    in.sst_redraw = true;
    if (s.have_drawn && s.decided_held == s.drawn_held) ++s.live_only;
  }
  if (g_sstg_t1.load(std::memory_order_relaxed)) {  // (e)
    in.params.move_m = kSstgMoveOff;
    const float turn = g_sstg_t1_turn_deg.load(std::memory_order_relaxed);
    if (turn > 0) in.params.turn_deg = double(turn);  // (0: T-hold's own view-turn trigger)
    in.params.max_ms = s.cap;
    in.params.drive_interval = 0;
    ++s.relaxed;
    if (s.heavy) ++s.heavy_dec;
  }
}

// ---- the atlas redraw spread, DRY RUN (gta4_quest_sun_stagger_spread 1) ----
// The Present thread only: SspBegin / SspEnd (the cascade callbacks), SspDrawNote (the three draw hooks via
// SstDrawNote), SspNoteDecision (every T-hold decision, from SstgT1After), SspOnPresent (after TholdOnPresent).
struct SspState {
  quest_ssp::Planner planner;
  quest_ssp::Stats stats;
  std::array<uint32_t, quest_ssp::kCascades> casters{};
  uint32_t other_casters = 0;   // caster draws of a cascade index outside 0..3 (counted, never planned)
  bool have_dec = false;        // a decision this frame
  quest_thold::Record rec;      // its record
  quest_thold::FrameState drop = quest_thold::FrameState::kOff;
  bool late = false, neg = false;
  bool basis_held = false;      // the stagger's basis held this frame (SstgT1Before's decision)
  quest_ssp::Cause cause = quest_ssp::kCauseOther;
  uint64_t window = 0;
  uint32_t mode = 0;
};
SspState g_ssp;
thread_local int32_t t_ssp_cascade = -1;  // the cascade whose casters run now (-1: outside a cascade)

GTA4_HOOK_COLD void SspBegin(int32_t cascade) {
  if (!t_m28_present_thread) return;
  t_ssp_cascade = cascade;
}
GTA4_HOOK_COLD void SspEnd() { t_ssp_cascade = -1; }
void SspDrawNote() {
  if (t_ssp_cascade < 0 || !t_m28_present_thread) return;
  if (uint32_t(t_ssp_cascade) < quest_ssp::kCascades) ++g_ssp.casters[uint32_t(t_ssp_cascade)];
  else ++g_ssp.other_casters;
}
GTA4_HOOK_COLD void SspNoteDecision(const quest_thold::DecideIn& in, const quest_thold::Decision& d) {
  SspState& s = g_ssp;
  s.have_dec = true;
  s.rec = d.rec;
  s.drop = d.drop;
  s.late = in.late;
  // a T-hold control (N2 no drop / N3 inverted) or the stagger's negative control: the atlas is not the rule's
  s.neg = (d.rec.flags & (quest_thold::kFlagInverted | quest_thold::kFlagNoDrop)) != 0 ||
          g_sstg_negctl.load(std::memory_order_relaxed) != 0;
  // the cascade basis is the held one only with the stagger on, not refused and a valid non-pass-through basis decided
  // by SstgT1Before this frame (otherwise it follows the camera: an age redraw is not basis-exact, never spread)
  const SstgT1State& t1 = g_sstg_t1s;
  s.basis_held = g_sstg_mode.load(std::memory_order_relaxed) && !g_sstg_refused.load(std::memory_order_relaxed) &&
                 t1.decided_valid && !t1.decided_pass;
  s.cause = s.planner.NoteDecision(d.rec);
}
void SspLatch() {
  const uint32_t mode = REXCVAR_GET(gta4_quest_sun_stagger_spread);
  if (mode == g_ssp.mode && mode == g_ssp_mode.load(std::memory_order_relaxed)) [[likely]] return;
  if (g_ssp.mode && g_ssp.stats.frames) {  // (the switch-off's partial window)
    QuestLogLong("sstg-spread ", g_ssp.stats.Line(++g_ssp.window, g_ssp.mode, g_ssp.planner.ref_w));
  }
  g_ssp = {};
  g_ssp.mode = mode;
  t_ssp_cascade = -1;
  g_ssp_mode.store(mode, std::memory_order_relaxed);
}
GTA4_HOOK_COLD void SspOnPresent() {
  SspState& s = g_ssp;
  quest_ssp::FrameIn f;
  if (s.have_dec) {
    f.verdict = s.rec.verdict;
    f.drawn = s.drop == quest_thold::FrameState::kRedraw && !s.late &&
              s.rec.verdict == uint8_t(quest_thold::Verdict::kRedraw);
    f.neg = s.neg;
    f.late = s.late;
    f.basis_held = s.basis_held;
    f.cause = s.cause;
  }
  f.casters = s.casters;
  s.stats.Note(f, s.planner.Step(f));
  s.casters = {};
  s.have_dec = false;
  t_ssp_cascade = -1;
  if (s.stats.frames >= kSstgWindow) {
    QuestLogLong("sstg-spread ", s.stats.Line(++s.window, s.mode, s.planner.ref_w) +
                                     fmt::format(" other_casters={}", s.other_casters));
    s.stats = {};
    s.other_casters = 0;
  }
}

void SstgT1After(const quest_thold::DecideIn& in, const quest_thold::Decision& d) {
  if (g_ssp_mode.load(std::memory_order_relaxed)) [[unlikely]] SspNoteDecision(in, d);
  auto& s = g_sstg_t1s;
  if (!g_sstg_mode.load(std::memory_order_relaxed)) [[likely]] {
    if (s.have_drawn) [[unlikely]] {
      s.have_drawn = false;
      s.decided_valid = false;
      g_sstg_t1_owned.store(false, std::memory_order_relaxed);
    }
    return;
  }
  using quest_thold::FrameState;
  using quest_thold::Verdict;
  const uint8_t v = d.rec.verdict;
  // (refused: SstgT1Before left decided_valid false, so not owned here: the main thread passes through)
  const bool owned = in.owned && v != uint8_t(Verdict::kNotOwned) && s.decided_valid;
  if (g_sstg_t1_owned.load(std::memory_order_relaxed) != owned) g_sstg_t1_owned.store(owned, std::memory_order_relaxed);
  ++s.v[std::min<uint32_t>(v, 5)];
  if (!owned || v == uint8_t(Verdict::kNight) || v == uint8_t(Verdict::kNoData)) {
    s.have_drawn = false;  // (night / no data: the map is cleared; not owned: the recorder decides)
    return;
  }
  // the drawn atlas follows what the title does this frame (d.drop), not the record. T-hold's own negative controls
  // N2 (no drop) / N3 (inverted) leave the recorder's atlas unknown: forget it, the next decision redraws
  if (d.rec.flags & (quest_thold::kFlagInverted | quest_thold::kFlagNoDrop)) {
    s.have_drawn = false;
    ++s.t1neg;
    return;
  }
  if (d.drop == FrameState::kRedraw && in.late) {
    // decided at the Present: no shadow command reached the hooks (a replayed or absent pass), so no atlas is known to
    // have been drawn with this basis -- the next decision redraws
    s.have_drawn = false;
    ++s.late_redraw;
  } else if (d.drop == FrameState::kRedraw) {
    // Split mode 2 (quest/m53/m53_split_title.inc; off: one relaxed load): a capture / abort / unacked dynamic
    // frame leaves the drawn atlas as it was, a corner row forgets it
    if (g_m53_split.load(std::memory_order_relaxed)) [[unlikely]] {
      if (M53SplitT1After(s.have_drawn)) return;
    }
    s.drawn = s.decided;
    s.drawn_held = s.decided_held;
    s.drawn_pass = s.decided_pass;
    s.have_drawn = true;
    s.drawn_ns = in.now_ns;
    if (in.sst_redraw) ++s.hash_redraw;
  } else if (d.drop == FrameState::kHold) {
    const double age = double(in.now_ns - s.drawn_ns) * 1e-6;
    ++s.age_n;
    s.age_sum += age;
    s.age_max = std::max(s.age_max, age);
  } else {
    s.have_drawn = false;
  }
}

// The cascade begin callback (render thread, after __imp__ and after T3's decision): the consumer basis is still the
// decided one.
GTA4_HOOK_COLD void SstgPassCheck(uint8_t* base) {
  auto& s = g_sstg_t1s;
  if (!t_m28_present_thread || !s.decided_valid) return;
  const uint32_t ci = LoadU32(base, kSstConsumerIndex);
  const uint64_t hash = SstHash(base, SstSlot(ci) + kSstgHashOff, kSstgHashLen);
  if (hash == s.decided) return;
  s.decided = hash;  // (once per change)
  // a redraw this frame may have drawn cascades with two bases, and `drawn` names the decision's -- forget the atlas,
  // the next decision redraws
  s.have_drawn = false;
  ++s.moved;
  if (((LoadU32(base, kSstProducerIndex) ^ ci) & 1u) == 0) {
    ++s.moved_peqc;  // P == C: the main thread may be inside the call / the overwrite of this very slot
  } else if (g_thold_title.decided && g_thold_title.verdict == quest_thold::Verdict::kHold) {
    ++s.moved_hold;
  }
  g_sstg_fault.store(true, std::memory_order_relaxed);
}

// ---- the Present thread ----
GTA4_HOOK_COLD void SstgLog() {
  auto& t = g_sstg_t1s;
  SstgMainStats m;
  {
    std::lock_guard lock(g_sstg_mutex);
    m = g_sstg_stats;
    g_sstg_stats = {};
  }
  const double fps = t.dt_ema_ns > 0 ? 1e9 / t.dt_ema_ns : 0.0;
  QuestLogLong("sstg ", fmt::format(
      "w={} mode={} t1={} negctl={} refused={} | main: calls={} hold={} recentre first/jump/move/light/rot/k10/fault="
      "{}/{}/{}/{}/{}/{}/{} pass night/invalid/t1off/refused={}/{}/{}/{} p_eq_c={} neg_skips={} epoch={} dist_m "
      "mean/max={:.3f}/{:.3f} lz_m max={:.3f} axis_len={:.4f} | T1: frames={} dec={} v "
      "hold/redraw/night/nodata/notowned={}/{}/{}/{}/{} hash_redraw={} neg_lie={} neg_miss={} pass_rule={} t1neg={} "
      "live_only={} relaxed={} heavy={} fps_ema={:.1f} cap_ms={} age_ms mean/max={:.1f}/{:.1f} moved={} moved_hold={} "
      "moved_peqc={} late_redraw={} off_redraw={} | fin_fail base/rows/transient/p/c={}/{}/{}/{}/{} persistent={} "
      "nf_first={}",
      ++t.window, g_sstg_mode.load(std::memory_order_relaxed), g_sstg_t1.load(std::memory_order_relaxed),
      g_sstg_negctl.load(std::memory_order_relaxed), g_sstg_refused.load(std::memory_order_relaxed) ? 1 : 0, m.calls,
      m.holds, m.why[kSstgFirst], m.why[kSstgJump], m.why[kSstgMove], m.why[kSstgLight], m.why[kSstgRot],
      m.why[kSstgK10], m.why[kSstgFault], m.why[kSstgNight], m.why[kSstgInvalid], m.why[kSstgT1Off],
      m.why[kSstgRefused], m.p_eq_c, m.neg_skips, m.epoch, m.dist_n ? m.dist_sum / double(m.dist_n) : 0.0, m.dist_max,
      m.lz_max, m.axis_n ? m.axis_sum / double(m.axis_n) : 0.0, t.frames, t.dec,
      t.v[uint32_t(quest_thold::Verdict::kHold)], t.v[uint32_t(quest_thold::Verdict::kRedraw)],
      t.v[uint32_t(quest_thold::Verdict::kNight)], t.v[uint32_t(quest_thold::Verdict::kNoData)],
      t.v[uint32_t(quest_thold::Verdict::kNotOwned)], t.hash_redraw, t.neg_lie,
      (m.neg_skips > 0 && t.neg_lie == 0) ? 1 : 0, t.pass_rule, t.t1neg, t.live_only, t.relaxed, t.heavy_dec, fps,
      t.cap, t.age_n ? t.age_sum / double(t.age_n) : 0.0, t.age_max, t.moved, t.moved_hold, t.moved_peqc,
      t.late_redraw, t.off_redraw, m.fin_fail[0], m.fin_fail[1], m.fin_fail[2], m.fin_fail[3], m.fin_fail[4],
      m.persistent, [&] {
        std::string out;
        for (uint32_t w = 0; w < m.nf_first.size(); ++w)
          if (m.nf_first[w]) out += fmt::format("{}{}:{}", out.empty() ? "" : ",", w, m.nf_first[w]);
        return out.empty() ? std::string("-") : out;
      }()));
  t.frames = t.dec = t.hash_redraw = t.neg_lie = t.live_only = t.relaxed = t.heavy_dec = 0;
  t.moved = t.moved_hold = t.moved_peqc = t.age_n = t.late_redraw = t.pass_rule = t.t1neg = t.off_redraw = 0;
  t.v = {};
  t.age_sum = t.age_max = 0;
}

// Every 8th Present (SstOnPresent): the cvars. The mode's edges reset both sides.
void SstgLatch(uint8_t* base) {
  const uint32_t mode = REXCVAR_GET(gta4_quest_sun_stagger);
  const uint32_t prev = g_sstg_mode.load(std::memory_order_relaxed);
  if (!mode && !prev) [[likely]] return;
  if (mode) {
    g_sstg_base.store(base, std::memory_order_relaxed);
    g_sstg_t1.store(REXCVAR_GET(gta4_quest_sun_stagger_t1), std::memory_order_relaxed);
    const uint32_t neg = REXCVAR_GET(gta4_quest_sun_stagger_negctl);
    g_sstg_negctl.store(neg, std::memory_order_relaxed);
    if (!neg) g_sstg_neg_hash.store(0, std::memory_order_relaxed);
    g_sstg_recentre_m.store(float(REXCVAR_GET(gta4_quest_sun_stagger_recentre_m)), std::memory_order_relaxed);
    g_sstg_recentre_light_m.store(float(REXCVAR_GET(gta4_quest_sun_stagger_recentre_light_m)),
                                  std::memory_order_relaxed);
    g_sstg_row_deg.store(float(REXCVAR_GET(gta4_quest_sun_stagger_row_deg)), std::memory_order_relaxed);
    g_sstg_t1_turn_deg.store(float(REXCVAR_GET(gta4_quest_sun_stagger_t1_turn_deg)), std::memory_order_relaxed);
    const bool refused = rex::cvar::Query<uint32_t>("gta4_quest_shadow_stagger") != 0;
    // a refusal starting while on is an off edge for T-hold (the kept atlas used a held basis)
    if (prev && refused && !g_sstg_refused.load(std::memory_order_relaxed))
      g_sstg_off_redraws.store(kSstgOffRedraws, std::memory_order_relaxed);
    g_sstg_refused.store(refused, std::memory_order_relaxed);
  }
  if (mode != prev) {  // an edge: the held copy, the drawn atlas, the fps EMA and the window start over
    auto& t = g_sstg_t1s;
    if (prev && t.frames) SstgLog();  // (the partial window of the switch-off)
    // (the EMA is not carried over -- present_prev from long before the switch-on fed a capped 500 ms sample, a
    // false heavy cap for ~16 frames)
    t = {};
    // the off edge: T-hold's next owned decisions redraw (the kept atlas was drawn with a held basis); the on edge
    // starts with no drawn atlas, so its first decision redraws anyway
    g_sstg_off_redraws.store(mode ? 0u : kSstgOffRedraws, std::memory_order_relaxed);
    SstgClearPassRing();
    {
      std::lock_guard lock(g_sstg_mutex);
      g_sstg_stats = {};
    }
    g_sstg_reset.store(true, std::memory_order_relaxed);
    g_sstg_t1_owned.store(false, std::memory_order_relaxed);
    g_sstg_fault.store(false, std::memory_order_relaxed);
    g_sstg_neg_hash.store(0, std::memory_order_relaxed);
  }
  g_sstg_mode.store(mode, std::memory_order_relaxed);
}

// Every Present while the mode is on: the fps EMA and the cap (e), the frame, the line.
void SstgOnPresent(uint8_t*) {
  auto& t = g_sstg_t1s;
  const int64_t now = SstNowNs();
  if (t.present_prev && now > t.present_prev) {
    const double dt = double(std::min<int64_t>(now - t.present_prev, 500000000));
    t.dt_ema_ns = t.dt_ema_ns > 0 ? t.dt_ema_ns + (dt - t.dt_ema_ns) / 16.0 : dt;
  }
  t.present_prev = now;
  const double fps = t.dt_ema_ns > 0 ? 1e9 / t.dt_ema_ns : 0.0;
  t.heavy = fps > 0 && fps < REXCVAR_GET(gta4_quest_sun_stagger_heavy_fps);
  t.cap = t.heavy ? REXCVAR_GET(gta4_quest_sun_stagger_cap_heavy_ms) : REXCVAR_GET(gta4_quest_sun_stagger_cap_ms);
  t.decided_valid = false;  // (the next frame's decision)
  if (++t.frames >= kSstgWindow) SstgLog();
}
}  // namespace
#endif
