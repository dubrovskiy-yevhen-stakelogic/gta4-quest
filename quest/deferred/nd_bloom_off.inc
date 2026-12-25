// Bloom off: the composite's bloom term removed, and in mode 2 the bloom-only blur passes not recorded. Part of
// quest/deferred, included by graphics_system.cpp inside rex::graphics::gta4_native after nd_bcr.inc (it uses NdLog /
// NdNowNs, NdLaBarrier, ImageLayoutSynchronization, NdBcrTexelBytes, the NdCmdLite view, quest_stereo). Pure decisions
// and the exactness
// argument: nd_bloom_off_logic.h; host test quest/deferred/tests/run_bloom_off_tests.sh; headset step
// quest/tools/m30/bloom_step.sh.
//
// gta4_quest_bloom_off (hot reload, default 0 = today's path, byte-identical: every hook is one cvar / byte test and
// bloom_off_ stays null until the cvar is first set):
//   1  the composite's bloom term B = 0 (shared key split_postfx_applied |= 8, decoded by the overrides of 7756 /
//      5D2A: an assignment before the sum). Tone map, exposure (868), colour grading, DoF switches, fog, sun shafts
//      unchanged. Every pass still runs: the reference of mode 2. The role search runs only every 64th frame in this
//      mode (statistics, plan line).
//   2  1 + on windowed frames B1 blurX, X1 850 -> 869, B2 blurY, X2 850 -> 869 are not recorded; B1's scope begin is
//      kept as a host step (S850 materialized from its placement owner and claimed, as the B1 scope would). The
//      chain is found by resource roles each frame (NdBloomFindRoles; the blur PS hashes are a gate unless
//      gta4_quest_bloom_off_ps_any); refused with E9 on (gta4_quest_nd_post2: renames of the same copies; also while
//      E9 still has a planned frame or an open debt after it went off: e9_debt), with
//      gta4_quest_composite_filter >= 2 (no override: the key bit would not apply), on whole-eye frames, and on every
//      32nd frame of a run (kNdBloomMaxRun).
// gta4_quest_bloom_off_oracle N (mode 2): every N-th eligible frame is a REFERENCE frame with readbacks (both eyes,
//   whole image): P = S850 right after the materialization (= what mode 2 leaves in S850), R = S850 after X2 (what
//   the reference leaves), then in the next frame A = S851 right after c851. Verdict EXACT iff P == A outside the next
//   frame's eye window of S851 (GetScopeTreatment of S851): mode 2's S851 there would be P, the reference's is A, and
//   inside the window c851 overwrote both (opaque, census). Everything after S851 (853, luminance, 868, composite with
//   B = 0) is a function of S851 and the title's inputs, so the final picture is equal too. model= counts texels
//   outside the window where A != R (0 = S851 was really materialized from S850, the model's premise). cmp_px= is
//   the compared texel count: 0 (the next frame was a whole-eye frame) = verdict VACUOUS, counted apart (vacuous=),
//   never EXACT. masked= counts texels INSIDE the window with A == R and P != R (the window wider than c851's real
//   write would hide a difference there): expected 0.
// gta4_quest_bloom_off_neg (with the oracle): 1 = P vs R over the whole image (the blur writes must be seen:
//   CONTROL_OK); 2 = the verdict region shrunk by 8 texels (c851's writes at the window edge must be seen:
//   CONTROL_OK); 3 = the certificate taken on WHOLE-EYE frames (mode 2 never skips them) with A on the next,
//   windowed, frame: a skip there would be wrong and the certificate must say so (CONTROL_OK; a whole-eye next frame
//   is VACUOUS). CONTROL_MISSED = the oracle is blind there.
// Always on with mode 2: the frame after a skipped one is scanned for reads of the skipped T869 before its rewrite
//   when its own roles are refused (stale869=, "bloom-off STALE869" lines; expected 0).
// Always on with mode >= 1: the classifier's negative control on oracle frames (NdBloomOnly: B1 / B2 bloom-only, c866
//   (-> 868, exposure) refused; c851 refused when its EDRAM base aliases 853's), counted cls_ok / cls_miss.
// Log (logcat GTA4ND): "bloom-off plan ..." (roles, first 4 and on a change), "bloom-off uncovered ps=..." (once per
//   hash), "bloom-off-oracle ... verdict=..." per compare, and every 5 s "bloom-off mode=.. frames=.. skip=.. cmds=..
//   oracle[...] ref[...] rej[...] keys=.. plan_us=..". The counters are per 5 s window on that line; they roll into
//   BloomOffState::cum (NdBloomRoll) so N3 (quest/nfg/n3_cvars.inc) reads cumulative values (N3.C2-A: before, N3's
//   c2[...] and c2: oracle tallies read the window counters as cumulative -> 0 / 1 / 2^64 - k).
// N3.C2-A: gta4_quest_n3_c2_addrword 1 with C2 latched (gta4_quest_n3 bit 64): step 5's `addrword` touches of S850
//   after X2 are not refusals (NdBloomFindRolesC2; realkey / nofact still refuse). Counted on the 5 s line:
//   addrword_relaxed= (planned frames whose step 5 relaxed >= 1 record), addrword_recs= (the relaxed records),
//   addrword_skip= (skipped frames among them). And always (every mode >= 1): the step-5 offenders as "bloom-off
//   s850-offender #k class=refused|relaxed|refused_relax_on f=.. rec=i/n .. at=.. kind=.. a=.. keys[..] .." (the
//   record's facts + the NativeCommand's type / phase / PS / VS: what the C2 reader proof needs from the device), a
//   budget per class (NdBloomDumpTake: the first 4 each, then new offender signatures; relaxed: 4 frames, every relaxed
//   record of such a frame up to 8).
//
// HOOKS (graphics_system.cpp; each one line, behind bloom_off_ / bloom_off_frame_ / the cvar):
//   * PrepareFrameTextures, after NdBcrPlanFrame (the records): BloomOffPlanFrame;
//   * RecordNativeFrame: BloomOffFrameStart after NdBcrFrameStart (window bits, the decision, the action list); the
//     record loop, after NdBcrBeforeCommand: command_index >= bloom_off_due_ -> end the scope, BloomOffAtCommand
//     (true: the command is not recorded; the GPU profile's attribution index advances as for an A-full skip;
//     P5SkipNote is NOT called: it asserts an A-full mark and would count af_miss);
//   * quest/cpu/r113_a.inc R113R8Gather: the cvar joins the composite_filter word of the R8 memo key;
//   * BuildSharedConstantKey, after the composite mode: split_postfx_applied |= BloomOffKeyBit (mode >= 1);
//   * CompleteNativeFrameSlot: BloomOffOnSlotCompleted; teardown: BloomOffRelease.
//
// LIMITS: other bloom composites (2EAE, 5390, ..., shader_overrides/depth_of_field) are not zeroed: a frame drawing
// one is logged "uncovered" and never skipped. gta4_quest_composite_filter >= 2 (no override): mode 1 / 2 do nothing
// for that composite (counted ref_cover). A window rectangle change right after a skipped frame (eye_window_margin,
// runtime FOV; not predictable) leaves unblurred texels in S851 outside the new window until the next whole-eye frame
// (luminance input only; counted win_moved). EDRAM-alias readers of S850 other than the next frame's c851 are not
// modelled (flow_a shows none: 850 -> 851 is the only materialization from 850); the oracle's model= sees a change.

#include "deferred/nd_bloom_off_logic.h"

static_assert(kNdBloomWinOn == kNdR3WinOn && kNdBloomWinChanged == kNdR3WinChanged, "nd_bloom_off_logic.h: window bits");

// 1 = no bloom; 3, the default = also the cheaper form.
REXCVAR_DEFINE_UINT32(gta4_quest_bloom_off, 3, "GTA IV/Graphics/Native Renderer",
                      "Bloom off. 1 = the composite's bloom term is zero (all passes still run). 2 = "
                      "1 + the blur passes are not recorded on eye-window frames. 3 = the game's own no-bloom branch "
                      "(BloomIntensity 0 in its post-fx: no blur pass issued; host: 1). 0 = bloom as the game draws it")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_bloom_off_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "Bloom off mode 2 oracle: every N-th eligible frame runs the reference with readbacks of the bloom "
                      "surface (after its materialization / after the blurs) and of the next frame's c851 target; "
                      "logcat GTA4ND bloom-off-oracle verdict=EXACT|DIFF. 0 = off")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_bloom_off_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "Bloom off oracle negative controls: 1 = compare over the whole image (the blur must be seen), "
                      "2 = the verdict region shrunk by 8 texels (c851's edge must be seen), 3 = the certificate on a "
                      "whole-eye frame followed by a windowed one (a skip there would be wrong: must be seen). All: "
                      "CONTROL_OK. 0 = off")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_bloom_off_ps_any, false, "GTA IV/Graphics/Native Renderer",
                    "Bloom off mode 2: accept blur passes whose pixel shader hash is not one of the two known blurs "
                    "(the chain is found by resource roles anyway)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
std::atomic<uint64_t> g_bloom_off_keys{0};  // composites whose shared key got the bloom-off bit (BloomOffKeyBit)
// Counters of a report window.
enum : uint32_t {
  kBoCFrames = 0, kBoCRoles, kBoCSkip, kBoCCmds, kBoCPrep, kBoCPrepFail, kBoCMissed, kBoCNoLite, kBoCNoSurf,
  kBoCWinMoved, kBoCOracle, kBoCExact, kBoCDiff, kBoCNegOk, kBoCNegMissed, kBoCModel, kBoCOSkip, kBoCClsOk,
  kBoCClsMiss, kBoCAlias, kBoCVacuous, kBoCMasked, kBoCStale, kBoCE9Debt, kBoCAwRelaxed, kBoCAwRecs, kBoCAwSkip,
  kBoCSlots
};
constexpr const char* kBoCNames[kBoCSlots] = {
    "frames", "roles", "skip", "cmds", "prep", "prep_fail", "missed", "nolite", "nosurf", "win_moved", "oracle",
    "exact", "diff", "neg_ok", "neg_missed", "model", "oskip", "cls_ok", "cls_miss", "alias_after", "vacuous",
    "masked", "stale869", "e9_debt", "addrword_relaxed", "addrword_recs", "addrword_skip"};
enum : uint8_t { kBoActPrep = 0, kBoActSkip, kBoActP, kBoActR, kBoActA };
constexpr uint64_t kBoReportNs = 5000000000ull;
}  // namespace

// The composites' shared key bit (BuildSharedConstantKey; mode >= 1). observe: no counting.
template <typename Command>  // (NativeCommand: the renderer's nested type)
inline uint8_t BloomOffKeyBit(const Command& command, bool observe) {
  if (command.temporal_composite_mode || !command.pipeline_state || !command.pipeline_state->pixel_shader_resource ||
      !NdBloomCovered(command.pipeline_state->pixel_shader_resource->hash) ||
      REXCVAR_GET(gta4_quest_composite_filter) >= 2)
    return 0;
  if (!observe) g_bloom_off_keys.fetch_add(1, std::memory_order_relaxed);
  return kNdBloomKeyBit;
}

struct Gta4NativeGraphicsSystem::BloomOffState {
  const ui::vulkan::VulkanDevice* device = nullptr;
  uint32_t mode = 0, oracle = 0, neg = 0;
  bool ps_any = false;
  // plan of the frame (prepare)
  uint32_t plan_frame = UINT32_MAX;
  size_t plan_size = 0;
  NdBloomRoles roles;
  bool roles_ok = false, covered = false, e9 = false, want_a = false;
  NativeSurfaceImage* s850 = nullptr;
  NativeSurfaceImage* s851 = nullptr;
  VkImage s850_image = VK_NULL_HANDLE, s851_image = VK_NULL_HANDLE;
  // actions of the recorded frame
  struct Act {
    size_t at = SIZE_MAX;
    uint8_t kind = 0;
  };
  std::array<Act, 8> acts{};
  uint32_t n_acts = 0, next_act = 0;
  bool aborted = false;
  // history
  bool prev_skipped = false;
  uint64_t skipped_t869 = 0;  // T869 of the last skipped frame (prev_skipped): the stale-reader check
  uint32_t run = 0;
  uint64_t eligible = 0, plan_tick = 0;
  uint32_t stale_logs = 0;
  // the oracle's readback (one compare at a time): stage 0 idle, 1 P recorded, 2 R recorded (waits for the next
  // frame's A), 3 A recorded (waits for its slot)
  struct Cmp {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* mapping = nullptr;
    VkDeviceSize capacity = 0, part = 0;
    bool coherent = false, failed = false;
    uint32_t stage = 0, frame = 0, width = 0, height = 0, texel = 0, slot = 0, neg = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint64_t latch = 0;
    NdBloomRect inside[2]{};
  } cmp;
  uint32_t slot = 0;
  uint64_t latch = 0;
  // log (c: the 5 s window; cum: the closed windows - N3 reads cum + c, NdBloomCumAt)
  std::array<uint64_t, kBoCSlots> c{};
  std::array<uint64_t, kBoCSlots> cum{};
  uint8_t aw_relaxed = 0;  // This frame's plan relaxed >= 1 addrword record (counted addrword_skip if skipped)
  NdBloomDumpBudget dump;  // The 'bloom-off s850-offender' lines (per class; NdBloomDumpTake)
  std::array<uint64_t, kNdBloomRejCount> rej{};
  std::array<uint64_t, kNdBloomRefCount> ref{};
  uint64_t t_report = 0, plan_ns = 0, plan_max_ns = 0, plan_n = 0, keys0 = 0;
  uint32_t last_why = UINT32_MAX, plan_logs = 0, since_plan_log = 0;
  std::vector<uint64_t> uncovered_logged;
};

// ---------------------------------------------------------------------------------- plan ----
void Gta4NativeGraphicsSystem::BloomOffPlanFrame(const std::vector<NativeCommand*>& commands,
                                                 uint32_t submitted_frame) {
  // (N3 C2, gta4_quest_n3 bit 64: mode 1 runs as mode 2 - N3BloomMode; 3 runs as 1 - NdBloomHostMode)
  const uint32_t cv = REXCVAR_GET(gta4_quest_bloom_off), mode = NdBloomHostMode(cv, N3BloomMode(cv));
  if (!mode && !bloom_off_) return;
  if (!bloom_off_) bloom_off_ = std::make_shared<BloomOffState>();
  BloomOffState& s = *bloom_off_;
  const uint64_t t0 = NdNowNs();
  s.device = static_cast<ui::vulkan::VulkanProvider*>(provider_.get())->vulkan_device();
  s.mode = mode;
  s.oracle = REXCVAR_GET(gta4_quest_bloom_off_oracle);
  s.neg = REXCVAR_GET(gta4_quest_bloom_off_neg);
  s.ps_any = REXCVAR_GET(gta4_quest_bloom_off_ps_any);
  s.plan_frame = submitted_frame;
  s.plan_size = commands.size();
  s.roles = NdBloomRoles{};
  s.roles_ok = s.covered = s.want_a = false;
  s.s850 = s.s851 = nullptr;
  s.s850_image = s.s851_image = VK_NULL_HANDLE;
  s.e9 = REXCVAR_GET(gta4_quest_nd_post2) != 0;
  const NdLiteView* const lite = nd_lite_view_;
  // the frame after a skipped one must not read the skipped frame's T869 before rewriting it (whatever the mode is
  // now). With roles found this frame (same T869), its readers are already proven to follow X1: no scan.
  const auto stale_check = [&](const char* why) {
    if (!s.prev_skipped || !lite) return;
    if (s.roles.ok() && s.roles.t869 == s.skipped_t869) return;
    size_t first = SIZE_MAX;
    const uint32_t stale = NdBloomStaleReads(*lite, s.skipped_t869, &first);
    if (!stale) return;
    s.c[kBoCStale] += stale;
    if (s.stale_logs >= 8) return;
    ++s.stale_logs;
    NdLog(fmt::format("bloom-off STALE869 f={} t869={} readers={} first={} why={} (a reader of the skipped frame's "
                      "bloom texture before its rewrite: it saw an older bloom)",
                      submitted_frame, s.skipped_t869, stale, first, why));
  };
  if (!mode) {
    stale_check("mode0");
    if (s.cmp.stage) { ++s.c[kBoCOSkip]; s.cmp.stage = 0; NdLog("bloom-off-oracle-skip reason=mode_off"); }
    return;
  }
  ++s.c[kBoCFrames];
  // E9's renames of the same copies, also while its debts across the frame end are still open after
  // gta4_quest_nd_post2 went off (they are paid by NdBcr at this frame's start / its superseding resolve).
  if (!s.e9 && nd_bcr_ && (nd_bcr_frame_ || std::any_of(nd_bcr_->debts.begin(), nd_bcr_->debts.end(),
                                                         [](const NdBcrState::Debt& d) { return d.open; }))) {
    s.e9 = true;
    ++s.c[kBoCE9Debt];
  }
  // mode 1 needs no plan (the key bit is per draw); the role search only every 64th frame (the plan line, rej[]
  // statistics). (plan_us averages over every call, the skipped ones included.)
  if (!NdBloomPlanNeeded(mode, s.plan_tick++)) {
    stale_check("mode1");
    if (s.cmp.stage) { ++s.c[kBoCOSkip]; s.cmp.stage = 0; NdLog("bloom-off-oracle-skip reason=mode1"); }
    const uint64_t ns = NdNowNs() - t0;
    s.plan_ns += ns;
    s.plan_max_ns = std::max(s.plan_max_ns, ns);
    ++s.plan_n;
    return;
  }
  if (!lite) {
    ++s.c[kBoCNoLite];
  } else {
    s.roles = BloomOffFindRoles(*lite, commands, submitted_frame);  // (NdBloomFindRoles; N3.C2-A: the switch, the dump)
    ++s.rej[s.roles.why < kNdBloomRejCount ? s.roles.why : 0];
    s.c[kBoCAlias] += s.roles.alias_after;
    if (s.roles.uncovered_ps &&
        std::find(s.uncovered_logged.begin(), s.uncovered_logged.end(), s.roles.uncovered_ps) == s.uncovered_logged.end()) {
      s.uncovered_logged.push_back(s.roles.uncovered_ps);
      NdLog(fmt::format("bloom-off uncovered ps={:016X} f={} (a bloom composite without the override switch: its "
                        "bloom stays, the frame is not skipped)", s.roles.uncovered_ps, submitted_frame));
    }
    stale_check(kNdBloomRejNames[s.roles.why < kNdBloomRejCount ? s.roles.why : 0]);
  }
  // gta4_quest_n3 bit 1, count only: the s850 offender, coverage, 868 / 867 / readers.
  if (n3_bits_.load(std::memory_order_relaxed) & 1u) [[unlikely]] N3BloomProbe(lite, s.roles, commands.size());
  if (s.roles.ok() && s.roles.comp < commands.size() && s.roles.b1 < commands.size() &&
      s.roles.d851 < commands.size()) {
    const NativeCommand& comp = *Cmd(commands, s.roles.comp);
    s.covered = !comp.temporal_composite_mode && comp.pipeline_state && comp.pipeline_state->pixel_shader_resource &&
                NdBloomCovered(comp.pipeline_state->pixel_shader_resource->hash) &&
                REXCVAR_GET(gta4_quest_composite_filter) < 2;
    const NativeCommand& b1 = *Cmd(commands, s.roles.b1);
    const NativeCommand& d851 = *Cmd(commands, s.roles.d851);
    if (b1.pipeline_state && d851.pipeline_state) {
      s.s850 = GetOrCreateSurfaceImage(b1.pipeline_state->render_targets[0], false,
                                       VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
      s.s851 = GetOrCreateSurfaceImage(d851.pipeline_state->render_targets[0], false,
                                       VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
    }
    const auto usable = [](const NativeSurfaceImage* x) {
      return x && !x->is_reflection && x->aspect == VK_IMAGE_ASPECT_COLOR_BIT && x->samples == VK_SAMPLE_COUNT_1_BIT &&
             x->resource.image && x->resource.view;
    };
    if (usable(s.s850) && usable(s.s851)) {
      s.roles_ok = true;
      s.s850_image = s.s850->resource.image;
      s.s851_image = s.s851->resource.image;
      ++s.c[kBoCRoles];
    } else {
      ++s.c[kBoCNoSurf];
    }
  }
  // The classifier's negative control (NdBloomOnly, with the oracle on, every 64th planned frame): B1 / B2 accepted,
  // c866 (the writer of the composite's stage 4 = 868, exposure) refused; c851 refused when its EDRAM base aliases
  // 853's (information: the lite records see the EDRAM only through the base word).
  // (mode 1 plans every 64th frame only: each of those plans runs it)
  if (s.oracle && lite && s.roles.ok() && (mode < kNdBloomSkip || (s.c[kBoCFrames] & 63u) == 1u)) {
    const NdBloomRoles& r = s.roles;
    const NdCmdLite& rc = lite->Rec(r.comp);
    const uint64_t t868 = NdBloomStageGen(*lite, rc, kNdBloomStage + 1);
    size_t c866 = SIZE_MAX;
    for (size_t i = r.comp; t868 && i-- > 0;) {
      const NdCmdLite& q = lite->Rec(i);
      if (NdGmKind(q.kind) != NdGmKind::kResolve || q.a != t868 || !(q.bits & kNdLiteBytesOk) || !q.key[0]) continue;
      const NdLiteKey src = lite->Key(q.key[0]);
      for (size_t j = i; j-- > 0;)
        if (NdBloomWrites(*lite, lite->Rec(j), src)) { c866 = j; break; }
      break;
    }
    const bool b1 = NdBloomOnly(*lite, r.b1, r.comp, r.t869, &r.s850);
    const bool b2 = NdBloomOnly(*lite, r.b2, r.comp, r.t869, &r.s850);
    const bool c866_only = c866 != SIZE_MAX && NdBloomOnly(*lite, c866, r.comp, r.t869, &r.s850);
    const bool d851_only = NdBloomOnly(*lite, r.d851, r.comp, r.t869, &r.s850);
    const bool ok = b1 && b2 && c866 != SIZE_MAX && !c866_only;
    ++s.c[ok ? kBoCClsOk : kBoCClsMiss];
    if (!ok || s.c[kBoCClsOk] <= 1)
      NdLog(fmt::format("bloom-off cls f={} b1={} b2={} c866={}:{} d851={} -> {}", submitted_frame, b1 ? "only" : "shared",
                        b2 ? "only" : "shared", c866 == SIZE_MAX ? std::string("-") : std::to_string(c866),
                        c866_only ? "only" : "refused", d851_only ? "only(no EDRAM alias seen)" : "refused",
                        ok ? "CONTROL_OK" : "CONTROL_MISSED"));
  }
  // The oracle's A half: S851 after this frame's c851, when the previous frame recorded P and R.
  if (s.cmp.stage == 2) {
    if (s.roles_ok && s.cmp.frame + 1 == submitted_frame) {
      s.want_a = true;
    } else {
      ++s.c[kBoCOSkip];
      NdLog(fmt::format("bloom-off-oracle-skip f={} reason={}", s.cmp.frame, s.roles_ok ? "not_consecutive" : "next_roles"));
      s.cmp.stage = 0;
    }
  } else if (s.cmp.stage == 1) {  // an aborted frame after P
    ++s.c[kBoCOSkip];
    NdLog(fmt::format("bloom-off-oracle-skip f={} reason=aborted", s.cmp.frame));
    s.cmp.stage = 0;
  }
  // The plan line: the first 4, then on a change of the refusal reason (at most every 150 plans).
  ++s.since_plan_log;
  if (s.plan_logs < 4 || (s.roles.why != s.last_why && s.since_plan_log >= 150)) {
    ++s.plan_logs;
    s.since_plan_log = 0;
    const NdBloomRoles& r = s.roles;
    const auto idx = [](size_t i) { return i == SIZE_MAX ? std::string("-") : std::to_string(i); };
    NdLog(fmt::format("bloom-off plan f={} mode={} n={} why={} comp={} ps={:016X} b1={} x1={} b2={} x2={} d851={} x852={} "
                      "b1_ps={:016X} b2_ps={:016X} ps_set={}{} t869={} t852={} t852_only={} alias_after={} "
                      "s850={:08X}/{:08X}/{:X} s851={:08X}/{:08X}/{:X} covered={} e9={} surf={} "
                      "lite_n={} s850_at={} kind={} key={:016X} sub={} a={:016X}",
                      submitted_frame, mode, commands.size(), kNdBloomRejNames[r.why < kNdBloomRejCount ? r.why : 0],
                      idx(r.comp), r.comp_ps, idx(r.b1), idx(r.x1), idx(r.b2), idx(r.x2), idx(r.d851), idx(r.x852),
                      r.b1_ps, r.b2_ps, NdBloomBlurSet(r.b1_ps), NdBloomBlurSet(r.b2_ps), r.t869, r.t852,
                      r.t852_only ? 1 : 0, r.alias_after, r.s850.handle,
                      r.s850.address, r.s850.base, r.s851.handle, r.s851.address, r.s851.base, s.covered ? 1 : 0,
                      s.e9 ? 1 : 0, s.roles_ok ? 1 : 0, lite ? lite->size() : 0, idx(r.s850_at), r.s850_kind,
                      r.s850_key, kNdBloomS850Names[r.s850_sub & 3u], r.s850_a));
  }
  s.last_why = s.roles.why;
  const uint64_t ns = NdNowNs() - t0;
  s.plan_ns += ns;
  s.plan_max_ns = std::max(s.plan_max_ns, ns);
  ++s.plan_n;
}

// The role search of BloomOffPlanFrame. Switch off (every default): NdBloomFindRoles as before.
// gta4_quest_n3_c2_addrword 1 with C2 latched (N3C2AddrwordRelax, quest/nfg/n3_cvars.inc) and mode 2:
// NdBloomFindRolesC2 (addrword touches after X2 relaxed, realkey / nofact still refuse). Then the offender dump, with a
// budget per class (NdBloomDumpTake; one shared budget was spent by the default mode-1 plans before an A/B's arm b
// switched the relax on): `refused` (the switch off), `relaxed` (every relaxed record of the frame, up to
// kNdBloomRelaxKeep lines), `refused_relax_on` (a realkey / nofact refusal with the switch on); each class its first
// kNdBloomOffenderDumps, then new offender signatures only. Out of line and noexcept (BloomOffPlanFrame keeps one plain
// call here, as it had one to NdBloomFindRoles: its control flow and PGO profile unchanged; the pattern of
// quest/ndp/ndp_items.inc).
[[gnu::noinline]] NdBloomRoles Gta4NativeGraphicsSystem::BloomOffFindRoles(
    const NdLiteView& lite, const std::vector<NativeCommand*>& commands, uint32_t submitted_frame) noexcept {
  BloomOffState& s = *bloom_off_;
  NdBloomRelax rx;
  const bool relax = s.mode >= kNdBloomSkip && N3C2AddrwordRelax();
  NdBloomRoles r = relax ? NdBloomFindRolesC2(lite, s.ps_any, true, &rx) : NdBloomFindRoles(lite, s.ps_any);
  s.aw_relaxed = rx.n ? 1 : 0;
  if (rx.n) {
    ++s.c[kBoCAwRelaxed];
    s.c[kBoCAwRecs] += rx.n;
  }
  const auto line = [&](size_t at, uint8_t cls, uint32_t rec, uint32_t recs) {
    if (at >= lite.size()) return;
    std::string cmd = "-";
    if (at < commands.size() && Cmd(commands, at)) {
      const NativeCommand& c = *Cmd(commands, at);
      const NativePipelineState* st = c.pipeline_state.get();
      cmd = fmt::format("type={} phase={} ps={:016X} vs={:016X}", uint32_t(c.type), uint32_t(c.render_phase),
                        st && st->pixel_shader_resource ? st->pixel_shader_resource->hash : 0ull,
                        st && st->vertex_shader_resource ? st->vertex_shader_resource->hash : 0ull);
    }
    NdLog(fmt::format("bloom-off s850-offender #{} class={} f={} mode={} relax={} relaxed_n={} rec={}/{} b1={} x2={} "
                      "comp={} cmd[{}] {}", ++s.dump.lines, kNdBloomDumpNames[cls], submitted_frame, s.mode,
                      relax ? 1 : 0, rx.n, rec, recs, r.b1, r.x2, r.comp, cmd,
                      NdBloomOffenderText(lite, at, r.s850, cls == kNdBloomDumpRelaxed ? "relaxed" : "refused")));
  };
  NdBloomDumpLines lines;
  const uint32_t n = NdBloomDumpPlan(s.dump, lite, r, rx, relax, lines);  // (the budget per class; host-tested)
  for (uint32_t k = 0; k < n; ++k) line(lines[k].at, lines[k].cls, lines[k].rec, lines[k].recs);
  return r;
}

// ------------------------------------------------------------------------------ record ----
// RecordNativeFrame, after NdBcrFrameStart (inside the stereo frame, before the first command).
void Gta4NativeGraphicsSystem::BloomOffFrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame) {
  bloom_off_frame_ = false;
  bloom_off_due_ = SIZE_MAX;
  if (!bloom_off_) return;
  BloomOffState& s = *bloom_off_;
  s.slot = active_frame_slot_ & 1u;
  ++s.latch;
  s.n_acts = s.next_act = 0;
  s.aborted = false;
  const uint64_t now = NdNowNs();
  // The 5 s summary.
  if (!s.t_report) {
    s.t_report = now;
    s.keys0 = g_bloom_off_keys.load(std::memory_order_relaxed);
  } else if (now - s.t_report >= kBoReportNs) {
    const uint64_t keys = g_bloom_off_keys.load(std::memory_order_relaxed);
    std::string line = fmt::format("bloom-off mode={} oracle={} neg={}", s.mode, s.oracle, s.neg);
    for (uint32_t k = 0; k < kBoCSlots; ++k) line += fmt::format(" {}={}", kBoCNames[k], s.c[k]);
    line += " ref[";
    for (uint32_t k = 1; k < kNdBloomRefCount; ++k)
      if (s.ref[k]) line += fmt::format("{}{}:{}", line.back() == '[' ? "" : ",", kNdBloomRefNames[k], s.ref[k]);
    line += "] rej[";
    for (uint32_t k = 1; k < kNdBloomRejCount; ++k)
      if (s.rej[k]) line += fmt::format("{}{}:{}", line.back() == '[' ? "" : ",", kNdBloomRejNames[k], s.rej[k]);
    line += fmt::format("] keys={} plan_us={:.1f}/{:.1f} secs={:.1f}", keys - s.keys0,
                        s.plan_n ? double(s.plan_ns) / double(s.plan_n) / 1000.0 : 0.0, double(s.plan_max_ns) / 1000.0,
                        double(now - s.t_report) / 1e9);
    if (s.plan_n) NdLog(line);  // (mode 0 since the last line: nothing planned, no line)
    NdBloomRoll(s.c, s.cum);  // (N3.C2-A: c = {} after adding it to cum - N3 reads cumulative values)
    s.rej = {};
    s.ref = {};
    s.plan_ns = s.plan_max_ns = s.plan_n = 0;
    s.keys0 = keys;
    s.t_report = now;
  }
  const bool planned = s.plan_frame == submitted_frame && s.plan_size == current_frame_.size() && s.mode;
  // (mode 1 decides nothing per frame: no window query)
  const uint32_t bits =
      planned && s.mode >= kNdBloomSkip ? quest_stereo::NdEyeWindowFrame(command_buffer, nullptr) : 0u;
  if (NdBloomWinMoved(s.prev_skipped, bits)) ++s.c[kBoCWinMoved];
  const auto add = [&](size_t at, uint8_t kind) {
    if (s.n_acts < s.acts.size()) s.acts[s.n_acts++] = BloomOffState::Act{at, kind};
  };
  if (planned && s.want_a && s.cmp.stage == 2) add(s.roles.d851 + 1, kBoActA);
  if (!planned) {
    if (s.cmp.stage == 2) {  // the A half needs this frame's plan
      ++s.c[kBoCOSkip];
      NdLog(fmt::format("bloom-off-oracle-skip f={} reason=unplanned", s.cmp.frame));
      s.cmp.stage = 0;
    }
    s.prev_skipped = false;
    s.run = 0;
    return;
  }
  NdBloomFrameIn in;
  in.mode = s.mode;
  in.roles_ok = s.roles_ok;
  in.e9 = s.e9;
  in.covered = s.covered;
  in.win_bits = bits;
  in.run = s.run;
  uint32_t decision = NdBloomDecide(in);
  const bool oracle_free = s.oracle && s.cmp.stage == 0 && !s.cmp.failed && s.device;
  bool neg3 = false;
  if (decision == kNdBloomRefSkip) {
    ++s.eligible;
    // (neg 3 takes its readbacks on whole-eye frames only: no certificate on windowed frames meanwhile)
    if (oracle_free && s.neg != kNdBloomNegWholeFrame && NdBloomOraclePick(s.eligible, s.oracle)) {
      decision = kNdBloomRefOracle;
    }
  } else if (decision == kNdBloomRefWhole && bits && oracle_free && s.neg == kNdBloomNegWholeFrame) {
    neg3 = true;  // the certificate where a skip would be WRONG (whole-eye frame N, windowed N + 1)
  }
  if (decision == kNdBloomRefSkip) {
    add(s.roles.b1, kBoActPrep);
    add(s.roles.x1, kBoActSkip);
    add(s.roles.b2, kBoActSkip);
    add(s.roles.x2, kBoActSkip);
    ++s.c[kBoCSkip];
    s.c[kBoCAwSkip] += s.aw_relaxed;  // (N3.C2-A: a skip that only the addrword relax allowed)
    ++s.run;
    s.prev_skipped = true;
    s.skipped_t869 = s.roles.t869;
  } else {
    ++s.ref[decision < kNdBloomRefCount ? decision : 0];
    s.run = 0;
    s.prev_skipped = false;
    if (decision == kNdBloomRefOracle || neg3) {
      add(s.roles.b1, kBoActP);
      add(s.roles.x2 + 1, kBoActR);
      ++s.c[kBoCOracle];
      s.cmp.neg = s.neg;
    }
  }
  std::sort(s.acts.begin(), s.acts.begin() + s.n_acts, [](const BloomOffState::Act& a, const BloomOffState::Act& b) {
    return a.at < b.at;
  });
  if (s.n_acts) {
    bloom_off_frame_ = true;
    bloom_off_due_ = s.acts[0].at;
  }
}

// Records the readback of an eye image (whole, mip 0) and its right-eye twin into slot `which` (0 P, 1 R, 2 A) of
// the readback buffer; the image returns to its tracked layout. Outside any scope. False: not recorded.
bool Gta4NativeGraphicsSystem::BloomOffRead(VkCommandBuffer command_buffer, NativeSurfaceImage& surface,
                                            uint32_t which) {
  BloomOffState& s = *bloom_off_;
  BloomOffState::Cmp& c = s.cmp;
  const auto& dfn = s.device->functions();
  const VkDevice device = s.device->device();
  uint32_t layer = 0;
  const VkImage right = quest_stereo::RightEye(surface.resource.image, &layer);
  const uint32_t texel = NdBcrTexelBytes(surface.format);
  if (!right || !texel) return false;
  if (which == 0) {
    c.width = surface.width;
    c.height = surface.height;
    c.texel = texel;
    c.format = surface.format;
  } else if (surface.width != c.width || surface.height != c.height || surface.format != c.format) {
    return false;
  }
  c.part = (VkDeviceSize(c.width) * c.height * c.texel + 255) & ~VkDeviceSize(255);
  const VkDeviceSize total = c.part * 6;
  if (!c.buffer || c.capacity < total) {
    if (which != 0) return false;  // (P allocates; R / A use the same extents)
    if (c.mapping) dfn.vkUnmapMemory(device, c.memory);
    if (c.buffer) dfn.vkDestroyBuffer(device, c.buffer, nullptr);
    if (c.memory) dfn.vkFreeMemory(device, c.memory, nullptr);
    c.buffer = VK_NULL_HANDLE;
    c.memory = VK_NULL_HANDLE;
    c.mapping = nullptr;
    c.capacity = 0;
    const VkDeviceSize capacity = (total + (VkDeviceSize(1) << 20) - 1) & ~((VkDeviceSize(1) << 20) - 1);
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = capacity;
    info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    bool ok = dfn.vkCreateBuffer(device, &info, nullptr, &c.buffer) == VK_SUCCESS;
    VkMemoryRequirements requirements{};
    uint32_t type = UINT32_MAX;
    if (ok) {
      dfn.vkGetBufferMemoryRequirements(device, c.buffer, &requirements);
      type = ui::vulkan::util::ChooseHostMemoryType(s.device->memory_types(), requirements.memoryTypeBits, true);
      ok = type != UINT32_MAX;
    }
    if (ok) {
      VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
      allocate.allocationSize = requirements.size;
      allocate.memoryTypeIndex = type;
      ok = dfn.vkAllocateMemory(device, &allocate, nullptr, &c.memory) == VK_SUCCESS &&
           dfn.vkBindBufferMemory(device, c.buffer, c.memory, 0) == VK_SUCCESS;
    }
    void* mapping = nullptr;
    if (ok) ok = dfn.vkMapMemory(device, c.memory, 0, VK_WHOLE_SIZE, 0, &mapping) == VK_SUCCESS;
    if (!ok) {
      if (c.buffer) dfn.vkDestroyBuffer(device, c.buffer, nullptr);
      if (c.memory) dfn.vkFreeMemory(device, c.memory, nullptr);
      c.buffer = VK_NULL_HANDLE;
      c.memory = VK_NULL_HANDLE;
      c.failed = true;
      NdLog("bloom-off-oracle: readback buffer creation failed (oracle off)");
      return false;
    }
    c.mapping = static_cast<uint8_t*>(mapping);
    c.capacity = capacity;
    c.coherent = (s.device->memory_types().host_coherent & (1u << type)) != 0;
  }
  const VkImageLayout layout = surface.layout;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(layout, VK_IMAGE_ASPECT_COLOR_BIT);
  NdLaBarrier(dfn, command_buffer, surface.resource.image, VK_IMAGE_ASPECT_COLOR_BIT, layout,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sync.stages | VK_PIPELINE_STAGE_TRANSFER_BIT, sync.access,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  for (uint32_t eye = 0; eye < 2; ++eye) {
    VkBufferImageCopy r{};
    r.bufferOffset = c.part * (which * 2 + eye);
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, eye ? layer : 0u, 1};
    r.imageExtent = {c.width, c.height, 1};
    dfn.vkCmdCopyImageToBuffer(command_buffer, eye ? right : surface.resource.image,
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, c.buffer, 1, &r);
  }
  NdLaBarrier(dfn, command_buffer, surface.resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_READ_BIT, sync.stages | VK_PIPELINE_STAGE_TRANSFER_BIT,
              sync.access | VK_ACCESS_SHADER_READ_BIT);
  if (which != 0) {  // R closes this frame's half, A the compare: the host reads after the slot's fence
    VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    host.buffer = c.buffer;
    host.size = VK_WHOLE_SIZE;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr,
                             1, &host, 0, nullptr);
  }
#if REX_PLATFORM_ANDROID
  if (quest_stereo::FlowActive()) quest_stereo::NoteHostPass(command_buffer, "bloom-off-oracle-read");
#endif
  return true;
}

// The record loop, command_index >= bloom_off_due_, outside any scope (the caller ended it). True: the command is not
// recorded.
bool Gta4NativeGraphicsSystem::BloomOffAtCommand(VkCommandBuffer command_buffer, size_t command_index,
                                                 uint32_t submitted_frame) {
  BloomOffState& s = *bloom_off_;
  bool skip = false;
  const auto oskip = [&](const char* reason) {
    ++s.c[kBoCOSkip];
    NdLog(fmt::format("bloom-off-oracle-skip f={} cmd={} reason={}", submitted_frame, command_index, reason));
    s.cmp.stage = 0;
  };
  // The planned S850 / S851, still the same images (a surface recreated since the plan: no action).
  const auto surface = [&](size_t index, NativeSurfaceImage* planned, VkImage image) -> NativeSurfaceImage* {
    if (index >= current_frame_.size()) return nullptr;
    const NativeCommand& cmd = Cmd(index);
    if (!cmd.pipeline_state) return nullptr;
    NativeSurfaceImage* x =
        GetOrCreateSurfaceImage(cmd.pipeline_state->render_targets[0], false, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
    return x && x == planned && x->resource.image == image ? x : nullptr;
  };
  while (s.next_act < s.n_acts && s.acts[s.next_act].at <= command_index) {
    const BloomOffState::Act act = s.acts[s.next_act++];
    const bool here = act.at == command_index;
    switch (act.kind) {
      case kBoActPrep: {  // B1: the scope begin's materialization of S850 + its claim, then B1 is not recorded
        if (!here) { s.aborted = true; s.prev_skipped = false; s.run = 0; ++s.c[kBoCMissed]; break; }
        const NativeCommand& cmd = Cmd(command_index);
        NativeSurfaceImage* x = surface(command_index, s.s850, s.s850_image);
        // the claim below records the owner's command index from diagnostic_command_index_ (set by the record loop
        // only after this hook): B1's index, as B1's own scope begin would have it.
        diagnostic_submitted_frame_ = submitted_frame;
        diagnostic_command_index_ = command_index;
        if (!x || !PrepareSurfaceContent(command_buffer, *x, cmd.pipeline_state->render_targets[0], false,
                                         submitted_frame, cmd.render_phase)) {
          s.aborted = true;  // B1 and the rest are recorded as today (B1's own scope begin retries)
          s.prev_skipped = false;
          s.run = 0;
          ++s.c[kBoCPrepFail];
          break;
        }
        ClaimSurfaceContent(*x, cmd.pipeline_state->render_targets[0], false, submitted_frame, cmd.render_phase,
                            NativePlacementOwner::WriteKind::kDrawColor);
        MarkNativeSurfaceImageUsed(*x);
        ++s.c[kBoCPrep];
        ++s.c[kBoCCmds];
        skip = true;
        break;
      }
      case kBoActSkip:
        if (!here) { s.aborted = true; ++s.c[kBoCMissed]; break; }
        if (s.aborted) break;
        ++s.c[kBoCCmds];
        skip = true;
        break;
      case kBoActP: {  // oracle frame, B1: materialize first (B1's own begin then finds S850 current), read P
        if (!here || s.cmp.stage != 0) { oskip("p_missed"); break; }
        const NativeCommand& cmd = Cmd(command_index);
        NativeSurfaceImage* x = surface(command_index, s.s850, s.s850_image);
        if (!x) { oskip("p_surface"); break; }
        diagnostic_submitted_frame_ = submitted_frame;  // (as kBoActPrep)
        diagnostic_command_index_ = command_index;
        if (!PrepareSurfaceContent(command_buffer, *x, cmd.pipeline_state->render_targets[0], false, submitted_frame,
                                   cmd.render_phase)) {
          oskip("p_prepare");
          break;
        }
        if (!BloomOffRead(command_buffer, *x, 0)) { oskip("p_read"); break; }
        s.cmp.stage = 1;
        s.cmp.frame = submitted_frame;
        break;
      }
      case kBoActR: {  // oracle frame, the first command after X2: read R
        if (s.cmp.stage != 1) break;
        NativeSurfaceImage* x = nullptr;
        for (const auto& candidate : native_surface_images_)
          if (candidate.get() == s.s850) { x = s.s850->resource.image == s.s850_image ? s.s850 : nullptr; break; }
        if (!x || !BloomOffRead(command_buffer, *x, 1)) { oskip("r_read"); break; }
        s.cmp.stage = 2;
        break;
      }
      case kBoActA: {  // the next frame, the first command after c851: read A and S851's eye windows
        if (s.cmp.stage != 2) break;
        NativeSurfaceImage* x = surface(s.roles.d851, s.s851, s.s851_image);
        if (!x) { oskip("a_surface"); break; }
        VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        attachment.imageView = x->resource.view;
        attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
        info.renderArea = {{0, 0}, {x->width, x->height}};
        info.layerCount = 1;
        info.colorAttachmentCount = 1;
        info.pColorAttachments = &attachment;
        const quest_stereo::ScopeTreatment t = quest_stereo::GetScopeTreatment(command_buffer, info);
        if (t.kind != 1) { oskip(t.kind == 0 ? "a_not_recorded" : t.kind == 2 ? "a_mixed" : "a_shared"); break; }
        const VkRect2D* areas[2] = {&t.left_area, &t.right_area};
        for (uint32_t eye = 0; eye < 2; ++eye)
          s.cmp.inside[eye] = NdBloomRect{areas[eye]->offset.x, areas[eye]->offset.y,
                                          areas[eye]->offset.x + int32_t(areas[eye]->extent.width),
                                          areas[eye]->offset.y + int32_t(areas[eye]->extent.height)};
        if (!BloomOffRead(command_buffer, *x, 2)) { oskip("a_read"); break; }
        s.cmp.stage = 3;
        s.cmp.slot = s.slot;
        s.cmp.latch = s.latch;
        break;
      }
      default:
        break;
    }
  }
  bloom_off_due_ = s.next_act < s.n_acts ? s.acts[s.next_act].at : SIZE_MAX;
  bloom_off_frame_ = s.next_act < s.n_acts;
  return skip;
}

void Gta4NativeGraphicsSystem::BloomOffOnSlotCompleted(uint32_t slot) {
  if (!bloom_off_) return;
  BloomOffState& s = *bloom_off_;
  BloomOffState::Cmp& c = s.cmp;
  if (c.stage != 3 || slot != c.slot || s.latch == c.latch || !c.mapping || !s.device) return;
  c.stage = 0;
  if (!c.coherent) {
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = c.memory;
    range.size = VK_WHOLE_SIZE;
    s.device->functions().vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
  }
  const uint32_t neg = c.neg;
  uint64_t total = 0, model = 0, cmp_px = 0, masked = 0;
  std::string eyes;
  for (uint32_t eye = 0; eye < 2; ++eye) {
    const uint8_t* p = c.mapping + c.part * (0 * 2 + eye);
    const uint8_t* r = c.mapping + c.part * (1 * 2 + eye);
    const uint8_t* a = c.mapping + c.part * (2 * 2 + eye);
    const NdBloomRect& in = c.inside[eye];
    // The verdict region (outside it the texels are compared): W' (cert / neg 3), W' shrunk (neg 2), nothing (neg 1).
    const NdBloomRect region = neg == kNdBloomNegWhole    ? NdBloomRect{}
                               : neg == kNdBloomNegShrink ? NdBloomShrink(in, int32_t(kNdBloomNegShrinkPx))
                                                          : in;
    uint64_t first = UINT64_MAX;
    const uint64_t diff = NdBloomDiffOutside(p, neg == kNdBloomNegWhole ? r : a, c.width, c.height, c.texel, region,
                                             &first);
    const uint64_t px = NdBloomCountOutside(c.width, c.height, region);
    const uint64_t m = NdBloomDiffOutside(r, a, c.width, c.height, c.texel, in, nullptr);
    const uint64_t mk = NdBloomMasked(p, r, a, c.width, c.height, c.texel, in);
    total += diff;
    model += m;
    cmp_px += px;
    masked += mk;
    std::string where = "-";
    if (first != UINT64_MAX) {
      uint64_t va = 0, vb = 0;
      const uint8_t* b = neg == kNdBloomNegWhole ? r : a;
      std::memcpy(&va, p + first * c.texel, std::min<uint32_t>(c.texel, 8));
      std::memcpy(&vb, b + first * c.texel, std::min<uint32_t>(c.texel, 8));
      where = fmt::format("{},{}:{:X}/{:X}", first % c.width, first / c.width, va, vb);
    }
    eyes += fmt::format(" {}:diff={} cmp_px={} model={} masked={} win={},{}-{},{} first={}", eye ? "R" : "L", diff, px,
                        m, mk, in.x0, in.y0, in.x1, in.y1, where);
  }
  const bool is_neg = neg != 0;
  if (!cmp_px) ++s.c[kBoCVacuous];  // (neither EXACT nor a control result)
  else if (is_neg) ++s.c[total ? kBoCNegOk : kBoCNegMissed];
  else ++s.c[total ? kBoCDiff : kBoCExact];
  s.c[kBoCModel] += model;
  s.c[kBoCMasked] += masked;
  NdLog(fmt::format("bloom-off-oracle kind={} f={} px={}x{}x2 texel={} cmp_px={} masked={}{} verdict={}",
                    neg == kNdBloomNegWhole       ? "neg1"
                    : neg == kNdBloomNegShrink    ? "neg2"
                    : neg == kNdBloomNegWholeFrame ? "neg3"
                                                   : "cert",
                    c.frame, c.width, c.height, c.texel, cmp_px, masked, eyes, NdBloomVerdict(total, is_neg, cmp_px)));
}

void Gta4NativeGraphicsSystem::BloomOffRelease() {
  if (!bloom_off_) return;
  BloomOffState& s = *bloom_off_;
  BloomOffState::Cmp& c = s.cmp;
  if (s.device) {
    const auto& dfn = s.device->functions();
    const VkDevice device = s.device->device();
    if (c.mapping) dfn.vkUnmapMemory(device, c.memory);
    if (c.buffer) dfn.vkDestroyBuffer(device, c.buffer, nullptr);
    if (c.memory) dfn.vkFreeMemory(device, c.memory, nullptr);
  }
  c = BloomOffState::Cmp{};
  bloom_off_.reset();
  bloom_off_frame_ = false;
  bloom_off_due_ = SIZE_MAX;
}
