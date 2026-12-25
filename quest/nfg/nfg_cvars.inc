// N0 "Ceilings and gates": cvars, the latch, the state. Included by graphics_system.cpp inside
// rex::graphics::gta4_native at the end of the quest include list (after the lane .inc files), before
// quest/nfg/nfg_ceiling.inc and quest/nfg/nfg_census.inc. The pure parts: nfg_phase.h (bits, phases, contracts,
// reasons, the arm judge, the trip), nfg_phase_logic.h (the classifier over the NdCmdLite records), nfg_spirv_pure.h
// (bit 1024's module test), nfg_d5_rc.h / nfg_d5_rc.inc (D5 root cause, included by nd_d5.inc), nfg_g2_ref.h (the G2
// layout selftest's reference; the probe is gmem_bench_r9.inc `g2`).
//
// N0 ONLY MEASURES. Shipped frames do not change: every switch below is default 0 / off, and with all of them off the
// renderer pays one relaxed property-serial load per frame, one byte test per Record* hook and one size_t compare in
// the record loop.
//   gta4_quest_nfg          (uint, default 0, hot reload; latched once per present) the NFG feature bits of N1+;
//                           no bit does anything in N0 (logged when set, so a run with it set is visibly marked).
//   gta4_quest_nfg_census   (bool, default false, hot reload) the census: the frame classifier on every frame over
//                           the NdCmdLite records (gta4_quest_nd_lite 3, the default), a GTA4NFG census line every ~5 s
//                           (nfg_census.inc). Off: the classifier runs only for a ceiling arm.
//   setprop debug.gta4.nfg_ceiling <bits>   (decimal or 0x hex; read once per present, its serial watched) the
//                           ceiling arms of nfg_phase.h kCeil*: the picture is WRONG on purpose while it is set (nobody
//                           wears the headset); every line of an engaged arm says picture=wrong(ceiling).
//   setprop debug.gta4.pd_ceiling <bits>    the planned property, folded into the same number set (pd 1|2 -> nfg 1,
//                           pd 4 -> nfg 2; logged "pd_ceiling alias"): one property, one number set.
// The per-frame GPU time trip (spec Safety): while a ceiling bit is set, two timestamps bracket the recorded frame
// (frame start, after T7); a frame over 2x the median of the recent ones, 3 frames in a row (or one >= 200 ms), drops
// the bits until the property changes ("GTA4NFG nfg trip ..."). Without timestamps on the queue the arms refuse to
// run ("nfg refused: no timestamps").
//
// HOOKS (graphics_system.cpp / .h; quest_xr.cpp; stereo_tape.cpp): see nfg_ceiling.inc's header.

#include "nfg/nfg_log.inc"
#include "nfg/nfg_phase.h"
#include "nfg/nfg_phase_logic.h"
#include "nfg/nfg_spirv_pure.h"
#include "nfg/n2.h"  // its bits are tested by NfgFrameStart's timestamp bracket
#include "n5/n5_plan.h"  // the census' step-0 fields, its work bits in NfgFrameStart's bracket

REXCVAR_DEFINE_UINT32(gta4_quest_nfg, 0, "GTA IV/Graphics/Native Renderer",
                      "Native Frame Graph feature bits (N1 and later). N0 defines the switch only: no bit does "
                      "anything yet (latched once per present and logged). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_nfg_census, false, "GTA IV/Graphics/Native Renderer",
                    "N0 census: the NFG frame classifier over every frame's NdCmdLite records (phases, roles, "
                    "verdict reasons, lazy readers, depth / stencil use of H3-H4-S4, RT0.a / RT2.a writers); logcat "
                    "GTA4NFG census line every ~5 s. Log only")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

struct Gta4NativeGraphicsSystem::NfgState {
  // ---- latch (once per present) ----
#if REX_PLATFORM_ANDROID
  const prop_info* pi_nfg = nullptr;
  const prop_info* pi_pd = nullptr;
#else
  const void* pi_nfg = nullptr;
  const void* pi_pd = nullptr;
#endif
  uint32_t serial_nfg = UINT32_MAX, serial_pd = UINT32_MAX;
  uint32_t find_tick = 0;
  uint32_t prop_bits = 0, pd_bits = 0;  // the properties as read
  uint32_t want = 0;                    // MergePdCeiling(prop, pd)
  uint32_t tripped = 0;                 // bits a trip dropped (until the property changes)
  uint32_t refused = 0;                 // bits refused (no timestamps)
  uint32_t cvar = 0;
  bool census = false;
  uint32_t latched_frame = UINT32_MAX;
  // ---- the frame plan (PrepareFrameTextures) ----
  quest_nfg::NfgFramePlan plan;
  bool plan_ok = false;
  uint32_t plan_frame = UINT32_MAX;
  std::vector<quest_nfg::NfgAction> acts;
  std::vector<uint64_t> alias_gens;  // The frame's packed-alias generations (the plan's input)
  size_t cursor = 0;
  uint32_t frame_present = 0;     // the frame's plan presence (PrepareFrameTextures), counted at NfgFrameExit
  uint32_t frame_guard_bits = 0;  // the guards the recorded frame ran (present[] of the guard-only sites)
  // the window's skipped pixel shaders per draw-skip bit index (top 6 by first seen; the rest counted as other)
  std::array<std::vector<std::pair<uint64_t, uint32_t>>, quest_nfg::kCeilBitCount> skip_ps;
  std::array<uint64_t, quest_nfg::kCeilBitCount> skip_ps_other{};
  // bit 1024: the null-FS variant pipelines created (GetOrCreatePipeline may run on a worker: own mutex)
  std::mutex nullfs_mutex;
  std::unordered_set<VkPipeline> nullfs_pipes;
  std::unordered_set<VkPipeline> eligible_pipes;  // Pipelines NfgNullFsVariant judged eligible (minus purity)
  // ---- counters (cumulative; the 5 s line prints window deltas) ----
  struct Counters {
    uint64_t frames = 0, armed_frames = 0, plan_frames = 0, noplan_frames = 0, missed_acts = 0;
    uint64_t draws[quest_nfg::kCeilBitCount] = {};   // draws not recorded (kActSkipDraw)
    uint64_t arms[quest_nfg::kCeilBitCount] = {};    // commands armed whole (kActArmCmd)
    uint64_t roles[quest_nfg::kCeilBitCount] = {};   // commands carrying a role bit (kActRole)
    uint64_t guards[quest_nfg::kCeilBitCount] = {};  // NfgGuard sections armed
    uint64_t idle[quest_nfg::kCeilBitCount] = {};    // ... that dropped nothing
    uint64_t present[quest_nfg::kCeilBitCount] = {};  // frames whose plan saw the bit's pass / ran its guard
    uint64_t nullfs_keys = 0, nullfs_refused = 0;    // bit 1024: lookups keyed to the null-FS variant / refused
    uint64_t nullfs_draws = 0, caster_draws = 0;     // bit 1024: draws with a null-FS pipeline / into the atlas
    uint64_t nullfs_eligible = 0;                    // Opaque colourless casters N0's rule could key (NfgNullFsVariant minus purity)
    uint64_t blur_roles[4] = {};                     // N3 ceiling 4096: plan frames by role verdict (ok, s850, other, none)
    uint64_t sunx2_dups = 0;                         // N5 step 0 ceiling 524288: sun draws issued a second time
    // N5 step 0 ceiling 131072: the plans' paired contributions / their marks / the qualifying contributions without
    // an adjacent mark (kept) - the GTA4NFG ceiling line's lampsx=c:m:u, checked by run_validate
    uint64_t lampsx_c = 0, lampsx_m = 0, lampsx_u = 0;
    uint64_t plan_ns = 0, plan_ns_max = 0;
    uint64_t gpu_frames = 0, gpu_lost = 0, trips = 0;
    double gpu_ms_sum = 0.0, gpu_ms_max = 0.0;
    uint64_t verdict[quest_nfg::kRsCount] = {};
  } c, w0;  // w0: the snapshot at the window start
  uint64_t tape_scopes0[quest_nfg::kCeilBitCount] = {}, tape_xfers0[quest_nfg::kCeilBitCount] = {},
           tape_norec0[quest_nfg::kCeilBitCount] = {};
  uint64_t tape_eye0 = 0, tape_frames0 = 0, xr1_0 = 0, xr1_only0 = 0;
  uint64_t win_ns = 0;
  uint32_t last_logged_bits = 0;
  // ---- the GPU time trip ----
  quest_nfg::NfgTrip trip;
  VkQueryPool pool = VK_NULL_HANDLE;
  uint8_t ts_init = 0;  // 0 untried, 1 ready, 2 no timestamps
  double tick_ns = 1.0;
  uint64_t tick_mask = ~0ull;
  std::array<uint8_t, 2> ready{};  // per frame slot: both timestamps recorded
  bool ts_open = false;            // the start timestamp of the current frame is recorded
  const ui::vulkan::VulkanDevice* device = nullptr;
  // ---- census window (nfg_census.inc) ----
  struct Census {
    uint64_t frames = 0, ok = 0;
    uint64_t fail[quest_nfg::kRsCount] = {};
    uint64_t lazy[quest_nfg::kLzCount] = {};
    uint64_t phase_draws[quest_nfg::kPhCount] = {};
    uint64_t passes = 0, contract_miss = 0, h_depth_writes = 0, h_stencil = 0, rt0a = 0, rt2a = 0;
    uint64_t fam[6] = {};
    uint64_t unknown_resolves = 0, extra_813 = 0, mirror = 0;
    uint64_t debt_paid = 0;  // A11 debts paid at a frame start (NfgNoteDebtPaid)
    quest_n5::N5CensusAcc n5;  // Lamp pairs / segments / a813 / emissives (quest/n5/n5.inc N5CensusPlan)
    // X2 frames / those without a d810 depth write after X2, 805 sampled after the first d810 depth write,
    // P2-by-address-only resolves, frames whose ps41 was recorded (R4 0x20 not skipping it), frames whose R4 plan
    // committed but R4 went non-live at record time (NdR4FrameStart)
    uint64_t x2_frames = 0, x2_clean = 0, gdepth_after_fwd = 0, gdepth_frames = 0, p2_tag_other = 0, d810_nondraw = 0;
    uint64_t ps41_planned = 0, ps41_rec = 0, r4_planned = 0, r4_nonlive = 0;
    uint32_t present_or = 0;
    std::vector<std::pair<uint64_t, uint32_t>> hashes;               // phase hash -> frames (<= 16 kept)
    std::vector<std::pair<uint64_t, uint32_t>> stencil;              // (func|mask|wmask|ref) -> draws (<= 8)
    std::vector<std::pair<uint64_t, uint32_t>> rt0a_ps, rt2a_ps;      // PS hash -> draws (<= 6)
  } census_w;
};

// RecordNativeFrame / PrepareFrameTextures: the properties (serial-watched; re-found every 64 frames while absent) and
// the cvars, once per present. Gives the bits the frame runs with (after a trip's / refusal's drops).
inline uint32_t NfgReadProp(const char* name, uint32_t& serial, uint32_t cur, uint32_t& tick,
#if REX_PLATFORM_ANDROID
                            const prop_info*& pi
#else
                            const void*& pi
#endif
) {
#if REX_PLATFORM_ANDROID
  if (!pi) {
    if ((tick & 63u) != 0) return cur;
    pi = __system_property_find(name);
    if (!pi) return 0;
  }
  const uint32_t s = __system_property_serial(pi);
  if (s == serial) return cur;
  serial = s;
  uint32_t bits = 0;
  __system_property_read_callback(
      pi, [](void* cookie, const char*, const char* value, uint32_t) {
        *static_cast<uint32_t*>(cookie) = quest_nfg::ParseCeiling(value);
      },
      &bits);
  return bits;
#else
  (void)name;
  (void)serial;
  (void)tick;
  (void)pi;
  return cur;
#endif
}
