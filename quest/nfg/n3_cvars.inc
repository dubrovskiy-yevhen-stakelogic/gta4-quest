// N3 "Shared + post chain": cvars, the latch, the state, the B0 caster census, the C0 bloom probes, the GTA4NFG n3
// line. Included by graphics_system.cpp inside rex::graphics::gta4_native after quest/nfg/nfg_census.inc (it reads
// NfgState's trip, SH1's NdShtState and the bloom-off state); the SH1 side (A2's night seed / hold, the O-SB kNight
// oracle, the A0 identity probe, the A1 counters) is quest/nfg/n3_sh.inc, included right after this file. The pure
// part: quest/nfg/n3.h (host test quest/nfg/tests/n3_test.cpp).
//
// DEFAULT 2 (A1) (O-SB 663 / 663 exact) . A1 latches with the shipped args (gta4_quest_thold 1, gta4_quest_nd_sh 11:
// SH1 on, frame timestamps, no ceiling). A2 / C2 / the probes stay off. gta4_quest_n3 = 0 leaves every frame as before
// N3: the latch is one cvar read per present, every hook one relaxed load of n3_bits_ (0) or a null test of n3_.
//   gta4_quest_n3         (uint, hot reload, default 2 = A1; latched once per present into the
//                          relaxed atomic n3_bits_)
//     1    A0 + B0 + C0 probes (count only, never in fps runs): A0 O-SB identity (13 vs 15 + the ps9 CPU reference on
//          64 texels, one redraw frame per 300), A0 the night chain's shape, A0 hold / redraw / night shares, B0 the
//          PS-caster census, B0 the module scan (EFT / FragDepth / side effects / kill, NativeShader:: n3_fs_scan), C0
//          the s850 offender (index + nofact / addrword / realkey), C0 lite_n / part, C0 the 868 / 867 / reader probes.
//     2    A1: T-hold hold frames plan no R1 swap (OR-ed with gta4_quest_thold_sbr in TholdBeforePrepare); SH1 T5(b)
//          then drops SB and R1. New cost counted: R1 recorded as a COPY on a hold frame T5(b) refused (r1_copy_hold).
//     4    A2: the night constant-tail hold (quest/nfg/n3_sh.inc; R0 not recorded once the night chain is provably
//          constant; SB / R1 through T5(b)); kNight frames plan no R1 swap (thold_night_hold_ in TholdBeforePrepare).
//     16 / 32 / 128   B1 / C1 / C3: not built (gated on device data: B0, a trace, C0) - refused "not_built".
//     64   C2: gta4_quest_bloom_off 1 runs as mode 2 (the bloom-only blur passes are not recorded on windowed frames;
//          every s850 refusal stays: C0's proof is owed before any sub-reason is relaxed - except with
//          gta4_quest_n3_c2_addrword 1 below).
//   gta4_quest_n3_c2_addrword (uint 0 / 1, hot reload, default 0; N3.C2-A): with C2 latched, the bloom role search's
//          step-5 `addrword` touches of S850 after X2 (S850's guest address word, another handle: the device offender
//          of C0) are not refusals (nd_bloom_off_logic.h NdBloomFindRolesC2); realkey / nofact still refuse. NOT the
//          reader proof: it exists for the lock A/B first (win first, then the check); the bloom-off oracle + its
//          control follow only if the gain passes. Counted on the GTA4ND bloom-off line (addrword_relaxed= /
//          addrword_recs= / addrword_skip=); the step-5 offenders are dumped as "bloom-off s850-offender" (every mode
//          >= 1; a budget per class refused / relaxed / refused_relax_on, NdBloomDumpTake).
//   gta4_quest_n3_oracle N (uint, default 0): every N-th eligible event of an enabled part runs its oracle. A2: O-SB
//          kNight (R0 runs; 13 captured before / after it, bit for bit). A1 uses gta4_quest_sh_tail_oracle (mode 1),
//          C2 gta4_quest_bloom_off_oracle: the n3 line shows their tallies too. fps runs use 0.
//   gta4_quest_n3_neg     (bitmask, default 0, never in fps runs): bit 0 = A2's stored clear value flipped (every hold
//          must refuse: refuse[clear] > 0, hold 0). Bits 1..5 belong to B1 / C3 / C1 (not built). The poison controls
//          of A1 / A2 are gta4_quest_sh_tail_oracle_neg 1 (13 cleared to 0.5 before SB / before the kNight capture:
//          every sample must DIFF); C2's are gta4_quest_bloom_off_neg 1..3.
// Refusals (the bit is dropped; "n3 refused" line on a change): debug.gta4.nfg_ceiling != 0, no frame timestamps,
// gta4_quest_thold 0 (A1 / A2), gta4_quest_nd_sh bit 1 off (A1 / A2), gta4_quest_bloom_off 0 (C2), not built, the
// trip, an oracle FAIL (A2).
// GPU SAFETY: while a GPU-changing bit is latched the frame is bracketed by N0's timestamps (NfgFrameStart) and fed to
// N0's NfgTrip (60 ms floor, 2x median for 3 frames, 200 ms absolute): a trip drops every n3 bit until the cvar
// changes ("n3 trip"). New GPU work exists only on oracle / probe sample frames (whole-image readbacks of 13 / 15,
// outside any scope). The trip catches slow frames, not a fence that never signals. NOT "only removes work": A1 and A2
// turn R1 from a free swap into a COPY (~0.1-0.22 ms Blit) on every frame where the swap was refused and T5(b) then
// refuses too (a1 r1_copy_hold, a2 r1_copy_new - gated by run_validate); C2 (bloom-off mode 2) runs the bloom role
// search on every frame instead of every 64th (recorder CPU, bloom-off plan_us).
// LINE (logcat GTA4NFG, every ~5 s while a bit is set, once more after it goes to 0):
//   n3 bits=<latched> (names) cvar= f= refused[...] a1[hold,hold_m12,skip,refuse[why..],r1_copy_hold,r1_copy_redraw,
//   r1_swap_redraw,seeded,seed_miss,redraw,night] a2[night,seeded,hold,sb_dropped,r1_copy,swap,noswap,r1_copy_new,osb,
//   why[..]]
//   b[ps,nops,eligible,alpha,a2c,noeft] c2[skip,frames,why=s850:k:<sub>,win_moved,stale869,s850[nofact,addrword,
//   realkey]] c0[lite_n,part,t868,c866,in866,r852,r868,r869] c3[disp=0] c1[disp=0] oracle[osb:..;a2:..;c2:..] neg=
//   trip= gpu_ms=avg/max n= rb_regrow_busy= (osb = SH1's O-SB mode 1 tally: A1's oracle and A2's SB + R1 on held
//   night frames; a2 = O-SB kNight; c2 = the bloom-off oracle)
//   + "n3 b0 casters ..." (bit 1), "n3 caster-mod ..." (once per PS caster hash), "n3 sb-ident ..." (A0 sample), "n3
//   night-shape ..." (A0, first 3 night frames per window), "n3 osb-night ..." (A2 oracle sample).

#include "nfg/n3.h"

REXCVAR_DEFINE_UINT32(gta4_quest_n3, 2, "GTA IV/Graphics/Native Renderer",
                      "N3 shared + post chain bits: 1 probes A0/B0/C0 "
                      "(count only), 2 A1 hold-frame smartblit + 14->15 skip (T-hold T2), 4 A2 night constant-tail "
                      "hold, 64 C2 bloom blur skip (bloom_off 1 as mode 2); 16/32/128 not built. 0 = off; "
                      "default 2")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n3_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "N3 oracle: every N-th eligible event of an enabled part runs its oracle (A2: O-SB kNight, "
                      "13 before / after R0 bit for bit). 0 = off (fps runs)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n3_c2_addrword, 0, "GTA IV/Graphics/Native Renderer",
                      "N3.C2-A: with gta4_quest_n3 bit 64 (C2) latched, 1 = the bloom role search does not refuse a "
                      "touch of the bloom surface after the last blur copy that matches only its guest address word "
                      "(another handle); same-handle and fact-less touches still refuse. For the lock A/B before the "
                      "reader proof (win first, then the check). 0 = off")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_n3_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "N3 negative controls (never in fps runs): bit 0 = A2's stored clear value flipped (every "
                      "night hold must refuse). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

static_assert(quest_n3::N3A1Counts::kWhy == size_t(NdShtTailWhy::kCount), "n3.h N3A1Counts::kWhy");

struct Gta4NativeGraphicsSystem::N3State {
  // ---- latch ----
  uint32_t latched_frame = UINT32_MAX;
  uint32_t cvar = 0, oracle = 0, neg = 0, bits = 0;
  uint32_t tripped = 0, oracle_off = 0;
  std::array<uint32_t, quest_n3::kRfCount> refused{};
  uint32_t last_logged = 0;
  // ---- counters (cumulative; the 5 s line prints window deltas) ----
  struct Counters {
    uint64_t frames = 0;
    quest_n3::N3A1Counts a1;
    uint64_t a2_night = 0, a2_seeded = 0, a2_hold = 0, a2_sb_dropped = 0, a2_r1_copy = 0, a2_swap = 0;
    // frames whose R1 swap A2 refused (noswap), the R1 copies that caused (r1_copy_new: the new cost), held night
    // frames O-SB mode 1 sampled (osb: SB / R1 recorded on purpose)
    uint64_t a2_noswap = 0, a2_r1_copy_new = 0, a2_osb = 0;
    std::array<uint64_t, size_t(quest_n3::N3NightWhy::kCount)> a2_why{};
    uint64_t b_ps = 0, b_nops = 0, b_eligible = 0, b_alpha = 0, b_a2c = 0, b_noeft = 0;
    uint64_t c0_plans = 0, c0_nofact = 0, c0_addrword = 0, c0_realkey = 0;
    uint64_t c0_r852 = 0, c0_r868 = 0, c0_r869 = 0, c0_in866_868 = 0;
    uint64_t gpu_n = 0, trips = 0;
    double gpu_sum = 0.0;
    quest_n3::N3Oracle or_a2;
    uint64_t ident = 0;
  } c, w0;
  double gpu_max = 0.0;
  // C0 / C2 last-seen values (the line prints them as they are)
  size_t c0_s850_at = SIZE_MAX;
  uint8_t c0_s850_sub = 0;
  uint64_t c0_s850_key = 0;
  size_t c0_lite_n = 0, c0_part = 0;
  uint64_t c0_t868 = 0, c0_c866_ps = 0, c0_in866[4] = {};
  // snapshots of other states' cumulative counters at the window start
  uint64_t osb0[6] = {};     // SH1 O-SB cum: pass, diff, seen, same, neg_ok, blind
  uint64_t bloom0[8] = {};   // bloom-off (cumulative, NdBloomCumAt): skip, frames, win_moved, stale869, exact, diff,
                             // neg_ok, neg_missed
  // ---- B0 caster census (recorder thread: GetOrCreateDrawPipeline, non-prewarm) ----
  std::vector<quest_n3::N3Caster> casters;   // <= 16 hashes per window
  uint64_t casters_other = 0;
  std::vector<uint64_t> caster_mod_logged;   // B0: PS hashes whose module scan was logged (<= 256)
  // ---- readbacks (A0 identity, A2 O-SB kNight): one pending at a time, two regions ----
  NativeUploadBuffer rb{};
  bool rb_coherent = true, rb_failed = false;
  uint8_t rb_pending = 0;   // 0 idle, 1 identity (13 | 15), 2 night (13 before | 13 after R0)
  uint32_t rb_slot = 0, rb_w = 0, rb_h = 0;
  uint64_t rb_latch = 0, rb_frame = 0;
  VkDeviceSize rb_part = 0;
  bool rb_d24 = false, rb_neg = false;
  VkFormat rb_fmt13 = VK_FORMAT_UNDEFINED;
  uint64_t ident_counter = 0, night_counter = 0;
  // the slots whose command buffers hold a recorded copy into rb (bit per slot) and the frame of that copy
  uint32_t rb_inflight = 0;
  uint64_t rb_inflight_frame[2] = {};
  uint64_t rb_regrow_busy = 0;
  uint32_t night_shape_logged = 0;
};

// One cvar read while off; once per present otherwise (NfgLatch, before PrepareFrameTextures' planners).
void Gta4NativeGraphicsSystem::N3Latch(uint32_t submitted_frame) {
  const uint32_t cvar = REXCVAR_GET(gta4_quest_n3);
  if (!n3_) [[likely]] {
    if (!cvar) {
      n3_bits_.store(0, std::memory_order_relaxed);
      return;
    }
    n3_ = std::make_shared<N3State>();
  }
  N3State& s = *n3_;
  if (s.latched_frame == submitted_frame) return;
  s.latched_frame = submitted_frame;
  ++s.c.frames;
  if (cvar != s.cvar) {
    NfgLog(fmt::format("n3 gta4_quest_n3 {:#x} ({}) -> {:#x} ({})", s.cvar, quest_n3::N3BitsText(s.cvar), cvar,
                       quest_n3::N3BitsText(cvar)));
    if (!s.cvar) N3WindowReset();
    s.cvar = cvar;
    s.tripped = s.oracle_off = 0;
    if (nfg_) nfg_->trip.Reset();
  }
  s.oracle = REXCVAR_GET(gta4_quest_n3_oracle);
  s.neg = REXCVAR_GET(gta4_quest_n3_neg);
  quest_n3::N3LatchIn in;
  in.cvar = cvar;
  in.ceiling = nfg_ ? quest_nfg::CeilDirty(nfg_->want) : 0u;  // (a clean ceiling keeps N3)
  in.timestamps = !cvar || (nfg_ && NfgTripInit());
  in.thold = REXCVAR_GET(gta4_quest_thold);
  in.nd_sh = REXCVAR_GET(gta4_quest_nd_sh);
  // (bloom off 3 = the title's own no-bloom branch, no blur command to skip -> C2 refused as for 0)
  const uint32_t bloom_cv = REXCVAR_GET(gta4_quest_bloom_off);
  in.bloom_off = bloom_cv == kNdBloomGuest ? 0u : bloom_cv;
  in.tripped = s.tripped;
  in.oracle_off = s.oracle_off;
  const quest_n3::N3LatchOut out = quest_n3::N3Latch(in);
  if (out.refused != s.refused) {
    std::string why;
    for (uint32_t r = 0; r < quest_n3::kRfCount; ++r)
      if (out.refused[r])
        why += fmt::format("{}{}:{}", why.empty() ? "" : ",", quest_n3::kRefuseNames[r],
                           quest_n3::N3BitsText(out.refused[r]));
    NfgLog(fmt::format("n3 refused: [{}] -> bits {:#x} ({})", why.empty() ? "-" : why, out.bits,
                       quest_n3::N3BitsText(out.bits)));
    s.refused = out.refused;
  }
  s.bits = out.bits;
  n3_bits_.store(out.bits, std::memory_order_relaxed);
}

// C2 (bit 64): bloom-off mode 1 runs as mode 2 (BloomOffPlanFrame). bloom_off 0 is refused by the latch.
uint32_t Gta4NativeGraphicsSystem::N3BloomMode(uint32_t mode) const {
  if (mode == kNdBloomZero && (n3_bits_.load(std::memory_order_relaxed) & quest_n3::kN3C2)) [[unlikely]]
    return kNdBloomSkip;
  return mode;
}

// N3.C2-A (BloomOffFindRoles, nd_bloom_off.inc): the addrword relax switch is on (C2 latched + the cvar 1).
bool Gta4NativeGraphicsSystem::N3C2AddrwordRelax() const {
  return quest_n3::N3C2AddrwordOn(n3_bits_.load(std::memory_order_relaxed), REXCVAR_GET(gta4_quest_n3_c2_addrword));
}

// NfgOnSlotCompleted: the frame's GPU time (N0's bracket) and N0's trip verdict.
void Gta4NativeGraphicsSystem::N3OnFrameGpu(double ms, bool trip) {
  N3State& s = *n3_;
  ++s.c.gpu_n;
  s.c.gpu_sum += ms;
  s.gpu_max = std::max(s.gpu_max, ms);
  if (!trip || !s.bits) return;
  ++s.c.trips;
  s.tripped = s.cvar;
  NfgLog(fmt::format("n3 trip: frame GPU {:.2f} ms (median {:.2f} ms, floor {:.0f} ms, abs {:.0f} ms) -> bits {:#x} "
                     "({}) dropped until gta4_quest_n3 changes",
                     ms, nfg_->trip.last_median, nfg_->trip.floor_ms, nfg_->trip.abs_ms, s.bits,
                     quest_n3::N3BitsText(s.bits)));
  s.bits = 0;
  n3_bits_.store(0, std::memory_order_relaxed);
}

// B0 (bit 1): a draw into an atlas-shaped colourless target (GetOrCreateDrawPipeline, non-prewarm).
void Gta4NativeGraphicsSystem::N3NoteCaster(const NativeCommand& command, const NativeRenderingTarget& target) {
  bool any_color = false;
  for (VkFormat format : target.color_formats) any_color |= format != VK_FORMAT_UNDEFINED;
  if (any_color || target.width < 1024 || target.width != target.height ||
      (target.depth_format != VK_FORMAT_D32_SFLOAT_S8_UINT && target.depth_format != VK_FORMAT_D32_SFLOAT))
    return;
  N3State& s = *n3_;
  const NativePipelineState* st = command.pipeline_state.get();
  const NativeShader* ps = st ? st->pixel_shader_resource : nullptr;
  if (!ps) {
    ++s.c.b_nops;
    return;
  }
  ++s.c.b_ps;
  const NativeFixedFunctionState& x = command.fixed_function_state;
  const bool alpha = IsAlphaTestRequested(x.alpha_test_enable, x.alpha_function);
  const bool a2c = x.alpha_to_mask_enable != 0;
  // (the variant index: stock early (0); an override module (2) is used when the shader has one - the census logs the
  // whole mask, so a variant mismatch is visible in the line)
  const uint32_t variant = ps->colorless_modules[2] ? 2u : 0u;
  const bool eligible = quest_n3::N3CasterEligible(true, alpha, a2c, ps->nfg_fs_eft, variant);
  if (eligible) ++s.c.b_eligible;
  if (alpha) ++s.c.b_alpha;
  if (a2c) ++s.c.b_a2c;
  if (!alpha && !a2c && !eligible) ++s.c.b_noeft;
  uint32_t indices = 0;
  if (command.type == CommandType::kDrawIndexedPrimitive && command.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
    DrawIndexedPrimitiveCommand d{};
    std::memcpy(&d, command.bytes.data(), sizeof(d));
    indices = d.index_count;
  }
  quest_n3::N3Caster* e = nullptr;
  for (auto& k : s.casters)
    if (k.ps == ps->hash) e = &k;
  if (!e && s.casters.size() < 16) {
    s.casters.push_back({});
    e = &s.casters.back();
    e->ps = ps->hash;
    e->eft_mask = ps->nfg_fs_eft;
    e->scan = ps->n3_fs_scan;
  }
  if (e) {
    ++e->draws;
    e->indices += indices;
    if (alpha) ++e->alpha;
    if (a2c) ++e->a2c;
    if (eligible) ++e->eligible;
  } else {
    ++s.casters_other;
  }
  // B0: the module scan of this PS, once per hash (4 bits per module index: eft, depth write, side, kill)
  if (s.caster_mod_logged.size() < 256 &&
      std::find(s.caster_mod_logged.begin(), s.caster_mod_logged.end(), ps->hash) == s.caster_mod_logged.end()) {
    s.caster_mod_logged.push_back(ps->hash);
    std::string mods;
    for (uint32_t v = 0; v < 4; ++v) {
      if (!ps->colorless_modules[v]) continue;
      const uint32_t nib = (ps->n3_fs_scan >> (4 * v)) & 0xFu;
      mods += fmt::format(" v{}[eft={} fragdepth={} side={} kill={} eft_only={}]", v, nib & 1u, nib >> 1 & 1u,
                          nib >> 2 & 1u, nib >> 3 & 1u, ps->nfg_fs_eft >> v & 1u);
    }
    NfgLog(fmt::format("n3 caster-mod ps={:016X} late={} spec_mask={:#x} alpha_req={} a2c={}{}", ps->hash,
                       ps->late_module ? 1 : 0, ps->specialization_constants_mask, alpha ? 1 : 0, a2c ? 1 : 0,
                       mods.empty() ? std::string(" (no colourless module)") : mods));
  }
}

// C0 (bit 1) at BloomOffPlanFrame's role search: the s850 offender (step 5), the record view's coverage, the 868 / 867
// / reader probes. The whole-frame scans run only on plan frames (mode 1: every 64th; C2 / mode 2: all).
void Gta4NativeGraphicsSystem::N3BloomProbe(const NdLiteView* lite, const NdBloomRoles& r, size_t commands) {
  N3State& s = *n3_;
  ++s.c.c0_plans;
  s.c0_lite_n = lite ? lite->size() : 0;
  s.c0_part = commands;
  if (r.why == kNdBloomRejS850) {
    s.c0_s850_at = r.s850_at;
    s.c0_s850_sub = r.s850_sub;
    s.c0_s850_key = r.s850_key;
    if (r.s850_sub == kNdBloomS850NoFact) ++s.c.c0_nofact;
    else if (r.s850_sub == kNdBloomS850AddrWord) ++s.c.c0_addrword;
    else if (r.s850_sub == kNdBloomS850RealKey) ++s.c.c0_realkey;
  }
  if (!lite || r.comp == SIZE_MAX) return;
  const NdLiteView& v = *lite;
  const NdCmdLite& rc = v.Rec(r.comp);
  const uint64_t t868 = NdBloomStageGen(v, rc, kNdBloomStage + 1);
  s.c0_t868 = t868;
  // c866: the last writer of the 868 resolve's source (as the oracle's classifier finds it)
  size_t c866 = SIZE_MAX;
  for (size_t i = r.comp; t868 && i-- > 0;) {
    const NdCmdLite& q = v.Rec(i);
    if (NdGmKind(q.kind) != NdGmKind::kResolve || q.a != t868 || !(q.bits & kNdLiteBytesOk) || !q.key[0]) continue;
    const NdLiteKey src = v.Key(q.key[0]);
    for (size_t j = i; j-- > 0;)
      if (NdBloomWrites(v, v.Rec(j), src)) {
        c866 = j;
        break;
      }
    break;
  }
  std::fill(std::begin(s.c0_in866), std::end(s.c0_in866), 0ull);
  s.c0_c866_ps = 0;
  if (c866 != SIZE_MAX) {
    const NdCmdLite& q = v.Rec(c866);
    s.c0_c866_ps = q.a;
    uint32_t k = 0;
    for (uint32_t m = q.tex_mask; m && k < 4; m &= m - 1u, ++k) {
      s.c0_in866[k] = v.Gen(size_t(q.tex_off) + k);
      if (s.c0_in866[k] == t868) ++s.c.c0_in866_868;  // "867 = last frame's 868" (the same texture identity)
    }
  }
  for (size_t i = 0; i < v.size(); ++i) {
    const NdCmdLite& q = v.Rec(i);
    if (r.t852 && NdBloomSampledStages(v, q, r.t852)) ++s.c.c0_r852;
    if (t868 && NdBloomSampledStages(v, q, t868)) ++s.c.c0_r868;
    if (r.t869 && NdBloomSampledStages(v, q, r.t869)) ++s.c.c0_r869;
  }
}

// Teardown.
void Gta4NativeGraphicsSystem::N3Release() {
  n3_bits_.store(0, std::memory_order_relaxed);
  if (!n3_) return;
  if (n3_->rb.buffer) DestroyNativeUploadBuffer(n3_->rb);
  n3_.reset();
}

// A new log window: the cumulative counters and the other states' oracle tallies snapshot, the window lists cleared.
void Gta4NativeGraphicsSystem::N3WindowReset() {
  N3State& s = *n3_;
  if (nd_sht_) {
    const NdShtState& t = *nd_sht_;
    const uint64_t now[6] = {t.cum_pass, t.cum_diff, t.cum_seen, t.cum_same, t.cum_neg_ok, t.cum_blind};
    for (int i = 0; i < 6; ++i) s.osb0[i] = now[i];
  }
  if (bloom_off_) {
    const BloomOffState& b = *bloom_off_;
    // (N3.C2-A: cumulative - the closed 5 s windows + the open one; b.c alone is reset every ~5 s by the bloom-off
    // report and read here as cumulative it gave 0 / 1 / 2^64 - k on the device)
    // (= NdBloomCumAt; written out: plain loads and adds, no call - the default path's PGO profile)
    const uint64_t now[8] = {b.cum[kBoCSkip] + b.c[kBoCSkip],   b.cum[kBoCFrames] + b.c[kBoCFrames],
                             b.cum[kBoCWinMoved] + b.c[kBoCWinMoved], b.cum[kBoCStale] + b.c[kBoCStale],
                             b.cum[kBoCExact] + b.c[kBoCExact],  b.cum[kBoCDiff] + b.c[kBoCDiff],
                             b.cum[kBoCNegOk] + b.c[kBoCNegOk],  b.cum[kBoCNegMissed] + b.c[kBoCNegMissed]};
    for (int i = 0; i < 8; ++i) s.bloom0[i] = now[i];
  }
  s.casters.clear();
  s.casters_other = 0;
  s.night_shape_logged = 0;
  s.w0 = s.c;
  s.gpu_max = 0.0;
}

// The GTA4NFG n3 line (NfgFrameEnd, every ~5 s).
void Gta4NativeGraphicsSystem::N3Log(double seconds) {
  N3State& s = *n3_;
  if (!s.bits && !s.last_logged && !s.cvar) {
    N3WindowReset();  // (off: the window still moves, so the next armed line starts clean)
    return;
  }
  s.last_logged = s.bits;
  const N3State::Counters& c = s.c;
  const N3State::Counters& w = s.w0;
  std::string refused;
  for (uint32_t r = 0; r < quest_n3::kRfCount; ++r)
    if (s.refused[r]) refused += fmt::format("{}{}:{:#x}", refused.empty() ? "" : ",", quest_n3::kRefuseNames[r], s.refused[r]);
  // A1
  std::string a1why;
  for (uint32_t i = 0; i < quest_n3::N3A1Counts::kWhy; ++i)
    if (const uint64_t d = c.a1.refuse[i] - w.a1.refuse[i])
      a1why += fmt::format("{}{}:{}", a1why.empty() ? "" : ",", NdShtTailWhyName(NdShtTailWhy(i)), d);
  std::string a2why;
  for (size_t i = 0; i < c.a2_why.size(); ++i)
    if (const uint64_t d = c.a2_why[i] - w.a2_why[i])
      a2why += fmt::format("{}{}:{}", a2why.empty() ? "" : ",", quest_n3::N3NightWhyName(quest_n3::N3NightWhy(i)), d);
  // other states' oracle tallies (A1 = SH1 O-SB; C2 = bloom-off oracle)
  uint64_t osb[6] = {}, bloom[8] = {};
  if (nd_sht_) {
    const NdShtState& t = *nd_sht_;
    const uint64_t now[6] = {t.cum_pass, t.cum_diff, t.cum_seen, t.cum_same, t.cum_neg_ok, t.cum_blind};
    for (int i = 0; i < 6; ++i) osb[i] = now[i] - s.osb0[i], s.osb0[i] = now[i];
  }
  if (bloom_off_) {
    const BloomOffState& b = *bloom_off_;
    // (N3.C2-A: cumulative - the closed 5 s windows + the open one; b.c alone is reset every ~5 s by the bloom-off
    // report and read here as cumulative it gave 0 / 1 / 2^64 - k on the device)
    // (= NdBloomCumAt; written out: plain loads and adds, no call - the default path's PGO profile)
    const uint64_t now[8] = {b.cum[kBoCSkip] + b.c[kBoCSkip],   b.cum[kBoCFrames] + b.c[kBoCFrames],
                             b.cum[kBoCWinMoved] + b.c[kBoCWinMoved], b.cum[kBoCStale] + b.c[kBoCStale],
                             b.cum[kBoCExact] + b.c[kBoCExact],  b.cum[kBoCDiff] + b.c[kBoCDiff],
                             b.cum[kBoCNegOk] + b.c[kBoCNegOk],  b.cum[kBoCNegMissed] + b.c[kBoCNegMissed]};
    for (int i = 0; i < 8; ++i) bloom[i] = now[i] - s.bloom0[i], s.bloom0[i] = now[i];
  }
  const auto ov = [](uint64_t pass, uint64_t diff, uint64_t neg_ok, uint64_t blind) {
    const uint64_t n = pass + diff + neg_ok + blind;
    const char* v = !n ? "VACUOUS" : (diff || blind) ? "FAIL" : "PASS";
    return fmt::format("{} n={} exact={} diff={} neg_ok={} blind={}", v, n, pass, diff, neg_ok, blind);
  };
  quest_n3::N3Oracle a2o;
  a2o.n = c.or_a2.n - w.or_a2.n;
  a2o.exact = c.or_a2.exact - w.or_a2.exact;
  a2o.diff = c.or_a2.diff - w.or_a2.diff;
  a2o.neg_ok = c.or_a2.neg_ok - w.or_a2.neg_ok;
  a2o.blind = c.or_a2.blind - w.or_a2.blind;
  const uint64_t gpu_n = c.gpu_n - w.gpu_n;
  const quest_n3::N3A1Counts& a = c.a1;
  const quest_n3::N3A1Counts& aw = w.a1;
  static constexpr const char* kSub[4] = {"-", "nofact", "addrword", "realkey"};
  NfgLog(fmt::format(
      "n3 bits={:#x} ({}) cvar={:#x} s={:.1f} f={} refused[{}] "
      "a1[hold={},hold_m12={},skip={},refuse[{}],r1_copy_hold={},r1_copy_redraw={},r1_swap_redraw={},seeded={},"
      "seed_miss={},redraw={},night={}] "
      "a2[night={},seeded={},hold={},sb_dropped={},r1_copy={},swap={},noswap={},r1_copy_new={},osb={},why[{}]] "
      "b[ps={},nops={},eligible={},alpha={},a2c={},noeft={}] "
      "c2[skip={},frames={},why=s850:{}:{}:{:016X},win_moved={},stale869={},s850[nofact={},addrword={},realkey={}]] "
      "c0[plans={},lite_n={},part={},t868={},c866={:016X},in866={}/{}/{}/{},in866_868={},r852={},r868={},r869={}] "
      "c3[disp=0] c1[disp=0] oracle[osb:{};a2:{};c2:{}] neg={:#x} oracle_n={} trip={} gpu_ms={:.2f}/{:.2f} n={} "
      "rb_regrow_busy={}",
      s.bits, quest_n3::N3BitsText(s.bits), s.cvar, seconds, c.frames - w.frames, refused.empty() ? "-" : refused,
      a.hold - aw.hold, a.hold_m12 - aw.hold_m12, a.skip - aw.skip, a1why.empty() ? "-" : a1why, a.r1_copy_hold - aw.r1_copy_hold,
      a.r1_copy_redraw - aw.r1_copy_redraw, a.r1_swap_redraw - aw.r1_swap_redraw, a.seeded - aw.seeded,
      a.seed_miss - aw.seed_miss, a.redraw - aw.redraw, a.night - aw.night, c.a2_night - w.a2_night,
      c.a2_seeded - w.a2_seeded, c.a2_hold - w.a2_hold, c.a2_sb_dropped - w.a2_sb_dropped,
      c.a2_r1_copy - w.a2_r1_copy, c.a2_swap - w.a2_swap, c.a2_noswap - w.a2_noswap,
      c.a2_r1_copy_new - w.a2_r1_copy_new, c.a2_osb - w.a2_osb, a2why.empty() ? "-" : a2why, c.b_ps - w.b_ps,
      c.b_nops - w.b_nops, c.b_eligible - w.b_eligible, c.b_alpha - w.b_alpha, c.b_a2c - w.b_a2c,
      c.b_noeft - w.b_noeft, bloom[0], bloom[1],
      s.c0_s850_at == SIZE_MAX ? std::string("-") : std::to_string(s.c0_s850_at), kSub[s.c0_s850_sub & 3u],
      s.c0_s850_key, bloom[2], bloom[3], c.c0_nofact - w.c0_nofact, c.c0_addrword - w.c0_addrword,
      c.c0_realkey - w.c0_realkey, c.c0_plans - w.c0_plans, s.c0_lite_n, s.c0_part, s.c0_t868, s.c0_c866_ps,
      s.c0_in866[0], s.c0_in866[1], s.c0_in866[2], s.c0_in866[3], c.c0_in866_868 - w.c0_in866_868,
      c.c0_r852 - w.c0_r852, c.c0_r868 - w.c0_r868, c.c0_r869 - w.c0_r869, ov(osb[0], osb[1], osb[4], osb[5]),
      ov(a2o.exact, a2o.diff, a2o.neg_ok, a2o.blind), ov(bloom[4], bloom[5], bloom[6], bloom[7]), s.neg, s.oracle,
      c.trips - w.trips, gpu_n ? (c.gpu_sum - w.gpu_sum) / double(gpu_n) : 0.0, s.gpu_max, gpu_n,
      s.rb_regrow_busy));
  if ((s.bits & quest_n3::kN3Probe) && (!s.casters.empty() || s.casters_other)) {
    std::string list;
    for (const quest_n3::N3Caster& k : s.casters)
      list += fmt::format(" {:016X}*{}[idx={},alpha={},a2c={},eligible={},eft_mask={:#x},scan={:#06x}]", k.ps, k.draws,
                          k.indices, k.alpha, k.a2c, k.eligible, k.eft_mask, k.scan);
    NfgLog(fmt::format("n3 b0 casters ps={} nops={} eligible={} other_hashes_draws={}{}", c.b_ps - w.b_ps,
                       c.b_nops - w.b_nops, c.b_eligible - w.b_eligible, s.casters_other, list));
  }
  N3WindowReset();  // (the osb / bloom snapshots were taken above; the rest moves here)
}
