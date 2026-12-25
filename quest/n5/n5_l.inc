// N5 L (gta4_quest_n5 bit 4): the tiled lamp pass and its oracle. Included by graphics_system.cpp inside
// rex::graphics::gta4_native right after quest/n5/n5.inc. Pure part: quest/n5/n5_list.h (the list, binning, eye union,
// caps, the O-N5 verdicts);
// shaders quest/n5/shaders/n5_lamps.frag / n5_cmp.comp (quest/n5/shaders/n5_shaders_spv.h).
//
// FRAME (L latched; every step one byte / pointer test while off):
//   * N5WalkEnd (after the prepare walk, the record-time admission of n5.inc) -> N5LBuildChunks: the live plan
//     segments split at every pair refused at record time and wherever the contributions' window scissor changes into
//     CHUNKS (runs >= gta4_quest_n5_min, <= max_lamps per draw; each chunk is drawn at its own first mark, so title
//     order holds whatever a neighbour does); the carrier =
//     the frame's one sun-family vs0 draw before the first pair (n5_plan.h N5Scan); every N-th L frame one chunk is
//     O-N5's sample (gta4_quest_n5_oracle N, bit 128; the index rotates over the frame's chunks);
//     at most kN5MaxChunks chunks (the rest title, chunk_cap: the frame arena reserves kN5MaxChunks + 1 lists).
//   * the record loop at the carrier's draw: N5NoteCarrier (its resolved target: the M1 HDR scope's attachments).
//   * the record loop at a chunk head (its first mark, beside nd_la's mark hook): N5AtHead. Live: every command of the
//     chunk is the plan's (pointer check over [head, tail] BEFORE anything is recorded); the open scope must be the
//     carrier's (targets_equal) and the mark must join it (n5_list.h N5HeadInScope: its target already equals the
//     open one after the M1 reuse, or a probe of its colourless own target joins); no temporal target (chunks
//     drawn while the eye depth scopes may be foveated are counted
//     `vrs=`: the N5 draw and the title lamps share the scope's rate map and the REPLACE combiner - neither is a
//     coverage pipeline - but O-N5 cannot sample there); the list is packed (n5_list.h N5BuildList: the head
//     contribution's PS c12 / c15 / c208 / c209, per lamp the contribution's VS c208..c219 and the mark's c8..c11,
//     tiles over this frame's right-eye block, quest_stereo::N5EyeRightBlock), allocated in the slot's frame arena
//     (32 KiB reserved, never the worker ring), the carrier RE-RECORDED the nd_dr way (NdDrSuspendHooks ->
//     RecordPrimitive* with n5_l_rec_ / n5_bind_ -> NdDrRestoreHooks): GetOrCreateDrawPipeline hands the carrier to
//     N5Pipeline (its fixed state with no depth test and no depth write - n5_plan.h kN5LDepthTest: the
//     module's depth == 0 exit culls the sky; no depth bias - stencil off, ONE / ONE ADD, colour mask RGB = alpha policy
//     (a), cull none; key.nd_light_variant = kN5LampVariant -> the N5 module), BindCommonDrawState the CHUNK's window
//     scissor (n5_l_rec_scissor_) and BindUboConstantBanks to N5BindUbo
//     (the N5 set-2 descriptor of this slot: binding 0 the carrier's VS bank, 1 the list (32 KiB), 2 the carrier's
//     shared block); the chunk's bookkeeping stamped (N5StampSkipped: 813 claimed as one draw, d810 as a stencil
//     write) and its marks / contributions skipped (the loop top, N5AtCommand: `continue`, the GPU profile's index
//     advanced as for the N0 skip). Any refusal leaves the chunk to the title (counted in hwhy[]: nothing skipped).
//     The first chunk after the latch compiles the N5 pipeline synchronously inside its re-record (GetOrCreatePipeline:
//     one hitch per process and pipeline key - one depth variant; there is no separate warm frame) and draws natively;
//     a failed compile leaves that chunk to the title and turns L off (l-pipeline FAILED).
//   * O-N5: at the sample chunk's head the scope ends and the HDR is seeded into H' (alt) and B0 (before), the
//     depth-stencil into a twin (the stencil before the chunk); the TITLE chunk is drawn into the real HDR (the shown
//     picture is today's); at the first non-marker command after its tail (N5OracleV, outside any scope) the N5 draw
//     goes into H' with the depth-stencil twin attached (with the control's damage, gta4_quest_n5_neg 1..9), then
//     n5_cmp.comp compares REF (real 813) / ALT (H') / BEFORE (B0) and the real d810 stencil against its twin, both eyes
//     (quest_stereo::NdTwinView), into a host buffer read after the slot fence (N5LOnSlotCompleted: n5_list.h
//     N5Judge -> PASS / FAIL / CONTROL_OK / CONTROL_BLIND / INVALID / VACUOUS / INFO per eye - THE
//     TOLERANCE: FAIL = more than 0.05 % of the eye's px off by more than 4 codes, or a chunk lamp lost whole (the
//     lamp words: per lamp px rect, n5_plan.h N5WholeLampRects); a V-zero sample (N5VZeroOf: a sentinel miss, or
//     the V-zero shape without sent=ok) is INVALID; a FAIL latches L off; the coverage counters - light on one side
//     only / one-sided by > 16 ULP in the window - are notes in run_validate). The V scope carries no rate attachment:
//     no sample is armed (or_vrs=) while the eye depth scopes may be foveated (the shipped vrs_mode 1: O-N5 runs set
//     debug.gta4.vrs_mode 0, n5_ab.sh).
// (S1 / C0) D's live arm (gta4_quest_n5 512 + gta4_quest_n5d_ceiling 1 / 3 / 4; L refused meanwhile): N5LBuildChunks
//   builds ONE chunk per frame from D's plan (n5_plan.h N5DSkipOf: the role skip, a per-command bitset of the NEAR
//   pairs' roles - nearx both, nearc the contributions, nearm the marks - not L's (head, tail]); N5AtCommand arms it (the
//   role commands' pointers checked first) and skips exactly those commands; nothing is drawn in their place (picture
//   wrong: a ceiling). Counted on the n5d-plan line (nearx=built:,armed:,near:,set:,skip:,head_ref:,ptr:,missed:,
//   skip_mis: skip_cmds_pf= trip=).
// (S2) LIVE B (gta4_quest_n5 512 + gta4_quest_n5_d 2): the same one chunk per frame, its role skip of the FAR pairs
//   (both roles), armed at its head's HEAD HOOK (N5AtHead -> n5_plan.h N5DRunAtHead: head_ok, every role
//   command's pointer, then the B draw - the carrier re-recorded with the D module (n5_lamps_d.frag), the 64 KiB
//   list (N5WalkEnd's pack after the record-time demotion), N5Pipeline's sun stencil test (EQUAL ref 1, compare mask 1,
//   write mask 0, KEEP), the scissor = the bbox of the union of the B tiles within the B contributions' window scissor -
//   then the bits; a FAR head mark skipped by the hook). NEAR and LEFT pairs (and the demoted FAR pairs) are recorded by
//   the title in place after the B draw. Any head refusal leaves the whole frame to the title (counted b refused[]).
//   Counted on the n5d-plan line (nearx=... with the FAR role; b=frames:,drawn:,empty:,lamps: refused[..]= demote[..]=
//   rec_us= sc=).
// O-N5 ON LIVE B (gta4_quest_n5 bit 128 with live B latched; gta4_quest_n5_oracle N, gta4_quest_n5_neg 1..10):
//   every N-th live B frame (one pending readback at a time; not under foveation or a diagnostic arm) the D chunk is the
//   sample (N5LBuildChunks: LChunk::oracle). At its head (N5AtHead) the frame is left to the TITLE - no B draw, no role
//   bit armed (counted b oracle:, out of the live gates) - after live B's own head checks and the twins' premises; the
//   block's title commands (n5_plan.h N5DOracleTitleCmds: what live B records in place after its B draw) are noted, the
//   caller ends the scope and seeds the twins (N5OracleSeed, as L), and each title command must then reach the head hook
//   as the plan's command, not under a diagnostic (lo.dt, n5_plan.h N5DTitleTrack). At V (N5OracleV, the first non-marker
//   command after the tail) one twin scope: B through N5AtHead's own draw() (vcall: the twin target, the sun stencil on
//   the D/S twin, the control's damage on the list - n5_list.h N5DOracleDamage), then the title commands re-recorded the
//   nd_dr way (the B scope's target with each command's own RT0 write mask), then L's compare (REF = the title block,
//   ALT = BEFORE + V, both eyes) and L's tolerance verdict (N5LOnSlotCompleted; a D control with no damage VACUOUS,
//   N5DOracleVacuous; a FAIL latches D off). No sentinel (the D modules carry none: sent=off). Lines: the l-sample line
//   adds d=b:,t:,q:,dmg:; the n5d-plan line b=..,oracle: dor=armed:,v:,title: dskip[..]=; "n5 l-skip reason=d-..".
//   T: a D sample's BEFORE twin becomes T = B0 + the title commands only (re-recorded at V over a second
//   D/S twin, dtwin_t, seeded at the head), so REF / ALT are compared against T - B against the FAR pairs alone, as L
//   (the title pairs' light no longer hides a FAR lamp lost whole; a V that drew no B shows the V-zero shape again:
//   INVALID); the whole-lamp term covers up to 255 lamps (n5_cmp.comp); a title command must also reach its hook in
//   the sampled scope (scope_ok, the head's colour / depth surfaces and their own views, no reflection / temporal);
//   c2 drops the biggest lamp away from the title pairs' rects (N5DTitleAvoid); a BLIND D control whose damage the
//   compare saw (d4 > 0) is VACUOUS; d= adds wl_out: (lamps past the term), tt: (commands into T), av:, c2fb:.
//   N1: a D sample's V-zero shape is judged as with sent=ok (n5_list.h N5DSentJudged: V's B is live B's own draw(); a
//   whole-block light loss is chunk_lost - FAIL / CONTROL_OK -, no longer INVALID; the line keeps the true
//   sent=off). N2: V brackets its B draw and both title re-records (ALT, T) with an occlusion query per eye
//   (quest_stereo::NdQueryEyesBegin: the right eye's query taped into the replay; lo.dq_pool, kN5DqQueries); an eye
//   whose two title counts disagree (or are unknown) is INVALID, a FAIL stays FAIL (N5DTitleDemote): the line adds
//   dq=b:,a:,t:,m:<modes>,ok:. N3: c2 drops the biggest lamp with >= kN5DC2MinExcl px exclusive against the other
//   B lamps' rects (n5_plan.h N5DExclusivePx; the avoid rule is gone: av:0), d= adds ex: (its exclusive px).
//   a title command whose hook sees a scope other than the carrier's (only the open-scope conditions fail) is judged by
//   the scope it is recorded into, at the next hook call (n5_plan.h N5DTitleTrack /
//   N5DTitlePostMask); the l-skip d-title line names the first failure (why=, cmd= hm= nbad= any=, capped), the
//   n5d-plan line adds dor= post: and dtw[pass,diag,ptr,scope,rt0,csurf,dsurf,cview,dview,refl,temp,size,post,unobs]=.
//   a block draw the record loop's drop rule never records (gta4_native_skip_pixel_shaders /
//   skip_invisible_draws before the N5 head hook; n5_plan.h N5DLiveDrop, the loop's text pinned by run_n5_tests.sh) is
//   no title command: V does not re-record it (lo.d_drop), the head hook proves no call reached it (else dtw drop,
//   hard); dor= adds ldrop: (such draws on the samples V took) and ldsam: (those samples); "n5 l-drop" names them.
//   THE UNDAMAGED TWIN on a control sample (n5_list.h N5DR8Armed; oracle laps unchanged): a third colour twin ALT0 and
//   its D/S twin seeded at the head; at V, before the damaged B, a scope of its own with B UNDAMAGED
//   (d_vclean: draw() skips N5DOracleDamage) and the title commands re-recorded (ALT0 = an oracle sample's ALT); two
//   more compares per eye with the same module (kN5CmpR8Base: dm = ALT0 vs ALT, o0 = REF vs ALT0, both against T) and
//   the eye's verdict by n5_list.h N5DOracleR8 (none / sub VACUOUS, ok, blind CONTROL_BLIND, o0fail INVALID). The
//   l-sample line adds r8= r8w= dm= o0=; kd= adds :<l> (the probe's own words).
//   blind needs REF's proof (n5_list.h N5DR8BlindProven: dm d8 - o0 d4 over the budget, a lamp dm lost that REF lights,
//   dm class mismatches with none in main) or a damage count 0 (a twin break); else resid (VACUOUS, reported); an
//   R8-armed eye without the twin keeps a no-reach BLIND; ALT0's title re-record has its own occlusion pair (kN5DqAlt0:
//   r8w title without its proof) and the right eye needs dtwin0's twin view too; the twin self-check
//   (gta4_quest_n5d_twin) draws ALT0 on oracle samples: dm must be 0 there (run_validate --n5d-twin).
// GPU SAFETY: L is a work bit (the frame bracket feeds N5's own NfgTrip); the shader's loops are bounded (4 x 32; the
// CPU caps 32 lamps per tile, 128 per draw); smoke runs use gta4_quest_n5_max_lamps 8.
// LINE (the n5 line, n5.inc N5Log): live[seft,em,l]=,0,<frames with an N5 draw> l[frames=,chunks_pf=,lamps_pf=,
//   title_pf=,share=,missed=,rec_failed=,bind_failed=,arena_failed=,pipes=,pipe_failed=,skip_mismatch=,stamped_pf=,
//   skipped_pf=,rec_pf=,rec_us=,rec_us_max=,bins_used=,bins_off=,bins_range=,bins_neg=,chunk_cap=,range_mismatch=,
//   vrs=,or_vrs=,temporal=,depth_range=,or_adjacent=,mask_rgb=,mask_other=,unbound=] tiles_pf= union_infl= list_us=avg/max
//   (avg over every packing attempt) oracle[...;l:P/F/OK/BLIND/INVALID/VACUOUS/INFO,L,R,pass=L:R,ok=L:R,strict=;...]
//   a_policy=a (x: an N5 key with another colour mask)
//   + "n5 l-sample f= eye= chunk=i/n lamps= ctl= neg= px= lit= lit_win= p50= p99= p999= p99_per= max_win= max_per=
//   cov_miss= cov_extra= cov_miss_win= cov_extra_win= lost_win= gain_win= cov= a_diff= stencil= st_x= st_y= st_ref=
//   st_before= st_cls=a:b:c st_bits= st_win= st_box= rgb_x= rgb_y= class= exact= strict= ext= mat= p99f= hw=
//   verdict=" per compared eye (p99f = the window p99 over max(lit_win, kN5P99Floor) px, the one the verdict reads; hw
//   = the 12 window ULP histogram bins dot-joined, n5_list.h kN5HistUpper; rgb_x / rgb_y = the first px whose RGB
//   differs REF vs ALT, compare word 13;
//   mat=live|dual|off|nos5, the sample frame's N2-MAT state; nos5 = MAT latched, the sampled list reads no 806;
//   st_* the stencil term's first differing px / bytes / classes / box, diagnostics only), "n5 l-skip f= reason=";
//   a FAIL sample with stencil differences adds "n5 l-stencil f= eye= ... hits= maybe=" and its
//   "n5 l-stencil pair f= eye= k= pair= ..." lines (N5LOnSlotCompleted's stencil_log: the admitted pairs whose
//   footprint holds the first differing px).
//   A FAIL sample with cov_miss adds "n5 l-cover f= eye= ... x= y= depth= tile= tmask= bin= ... support=" and its "n5
//   l-cover lamp f= eye= k= pair= ..." lines (N5LOnSlotCompleted's cover_log: the first missed px, the D/S
//   twin's depth there, and per chunk lamp its bound, packed tiles / bins and the tile / z-bin bit the shader reads).
//   Both carry kind=miss|extra after eye=; kind=extra (the first cov_extra px in the window, compare words
//   60..63) on a FAIL sample with cov_extra_win (own slots, at most 8 eye-samples) and on any PASS sample with
//   cov_extra_win > n5_list.h kN5LExtraMax = the validator's n5_l_extra count (a note; at most
//   32 eye-samples per process, 8 lamp lines each); every lamp line ends with n5_plan.h N5G7LampText's "mtype= regeq= g7r= sm= sc= hm= hc=
//   g7w= q= hr= qc= hrc=" (an extra px of the G7 shell: rho < 1, q > hr or qc > hrc).
//   The n5 line ends with mat=live:<chunks>,dual:<chunks>,nos5:<chunks> (L's native chunks by the frame's N2-MAT state;
//   live / dual count only chunks whose list reads carrier stage 5).
//   O-N5 V zero: the n5 line's vz=drop:,zsc:,fresh:,sent_ok:,sent_miss:,sent_off:,sent_unseen:,list:,vs:,sh:,
//   slot: (n5.inc; drop / list / vs / sh / slot must-zero - sent_miss is not in the set: such a sample is INVALID),
//   "sent=" on every l-sample line (V's 1-px
//   sentinel: n5_list.h N5SentinelArm), and "n5 l-vzero f= eye= kind=fail|ref ..." (N5LOnSlotCompleted's vzero_log: V's
//   bind / stage facts next to the chunk-time and the last live chunk's, the fence-time byte / slot checks).
//   The tolerance verdict: every l-sample line adds hp= (the periphery's 12 bins),
//   d4= (eye px above 4 ULP: window + periphery), d4_win=, d4max= (n5_list.h N5TolMax(px)), wl=lost:,alive:,undec:,of:
//   (the whole-lamp term), wl_k= (the lost lamps' chunk positions | -), wl_t4= (the first lost lamp's exclusive px above
//   the tolerance), vz=0|1 (V zero: INVALID) and old= (the earlier exact rule's verdict, N5JudgeExact) before
//   verdict=; an l-vzero kind=fail line is written for every V-zero sample and every V-zero shape (capped;
//   with sent=ok the shape is judged - V ran, N5 lit nothing: FAIL / CONTROL_OK - the line's sent= tells them apart).

static_assert(quest_n5::kN5LampVariant != kM28ConstVariant && quest_n5::kN5LampVariant < kNdR4VariantBase &&
                  quest_n5::kN5LampVariant > 7u &&
                  !(quest_n5::kN5LampVariant >= kNdFogVariant && quest_n5::kN5LampVariant <= kNdFogVariant + 2u) &&
                  !(quest_n5::kN5LampVariant >= kNdD5VariantBase && quest_n5::kN5LampVariant <= kNdD5VariantBase + 3u) &&
                  quest_n5::kN5SunVariant != kM28ConstVariant && quest_n5::kN5SunVariant < kNdR4VariantBase,
              "N5: the lamp / sun variants must not collide with nd_la 1..7, 0x60, fog 0x90..0x92, D5 0xA0..0xA3, "
              "R4 >= 0x80");
// (S2) D's B pipeline: kN5LampVariant with its own key (the sun stencil on; n5_list.h, N5Pipeline below)

namespace {
// (BAKE pilot) a bake-only frame's list: the header's first 64 words (the head's PS constants; nothing shades it)
constexpr uint32_t kBakeOnlyWords = 64;
constexpr uint64_t kN5ListIdentityTag = 0xA55A000000000000ull;  // (the arena identities of the lists: never a bank's)
// per eye: 64 result words + 4 words per lamp (n5_list.h kN5CmpEyeWords = 1088; a multiple of
// 256: the storage buffer offset alignment) + the 64-word counter block: 1152 words
constexpr VkDeviceSize kN5CmpStride = VkDeviceSize(quest_n5::kN5CmpEyeWords) * 4u;
// (the fourth consume texel, dtwin_t's, at 2 x kN5CmpStride + 48; alt0's at + 64, dtwin0's at
// + 80) then the undamaged twin's compares at kN5CmpR8Base: dm L, dm R, o0 L, o0 R (n5_list.h N5DR8In)
constexpr VkDeviceSize kN5CmpR8Base = 2u * kN5CmpStride + 256u;                     // 9472
constexpr VkDeviceSize kN5CmpResultBytes = kN5CmpR8Base + 4u * kN5CmpStride;        // 27904 (9216 before R8)
static_assert(kN5CmpStride % 256u == 0 && kN5CmpR8Base % 256u == 0 && 2u * kN5CmpStride + 96u <= kN5CmpR8Base,
              "The result layout");
// the offset of compare `k` (0 main, 1 dm, 2 o0) for eye `eye`
constexpr VkDeviceSize N5CmpRegion(uint32_t k, uint32_t eye) {
  return k == 0u ? VkDeviceSize(eye) * kN5CmpStride : kN5CmpR8Base + VkDeviceSize(2u * (k - 1u) + eye) * kN5CmpStride;
}
static_assert(quest_n5::kN5ShBytesRead <= sizeof(NativeSharedConstants), "N5 reads the shared block's head");

// (O-N5 V zero; diagnostics only) the carrier's stage 4 / 5 bindings (n5_cvars.inc N5State::StageFacts): its
// descriptor page and slot indices, the slots' generation / view now, the views its prepared bindings sample, the real
// D/S surface's attachment / sampled views. Templates: the renderer's nested types are not named here.
template <typename Facts, typename Pages, typename Cmd, typename Surf>
void N5StageFactsOf(Facts& f, const Pages& pages, const Cmd* c, size_t ix, const Surf* depth) {
  f = Facts{};
  f.carrier = c;
  f.carrier_ix = ix;
  if (depth) {
    f.depth_view = NativeVulkanHandleIdentity(depth->resource.view);
    f.depth_sampled = NativeVulkanHandleIdentity(depth->sampled_view);
  }
  if (!c) return;
  f.valid = true;
  f.type = uint32_t(c->type);
  f.page = c->descriptor_page;
  f.failed_mask = c->failed_texture_mask;
  f.binding_id = c->quest_binding_id;
  f.epoch = c->image_descriptor_epoch;
  for (uint32_t k = 0; k < 2; ++k) {
    const uint32_t stage = 4u + k;
    if (stage < c->quest_sampled_views.size()) f.sampled[k] = NativeVulkanHandleIdentity(c->quest_sampled_views[stage]);
    f.idx[k] = stage < c->texture_descriptor_indices.size() ? c->texture_descriptor_indices[stage] : UINT32_MAX;
    if (f.page < pages.size() && f.idx[k] < pages[f.page].image_slots.size()) {
      f.read[k] = true;
      f.gen[k] = pages[f.page].image_slots[f.idx[k]].generation;
      f.slot_view[k] = NativeVulkanHandleIdentity(pages[f.page].image_slots[f.idx[k]].views[0]);
    }
  }
}
// The page slots of `f` read again (the fence: the carrier command may be retired; only the page table is read).
// -1 not checkable (no page at V - the cached descriptor fallback - or neither stage had a slot at V), 1 the same, 0
// a slot V read changed (a stage with no slot at V is not compared - never a must-zero by itself).
template <typename Facts, typename Pages>
int8_t N5StageSlotsSame(const Facts& f, const Pages& pages) {
  if (!f.valid || f.page >= pages.size()) return -1;
  const size_t n = pages[f.page].image_slots.size();
  bool any = false;
  for (uint32_t k = 0; k < 2; ++k) {
    if (f.idx[k] == UINT32_MAX || !f.read[k]) continue;
    any = true;
    if (f.idx[k] >= n || pages[f.page].image_slots[f.idx[k]].generation != f.gen[k] ||
        NativeVulkanHandleIdentity(pages[f.page].image_slots[f.idx[k]].views[0]) != f.slot_view[k])
      return 0;
  }
  return any ? 1 : -1;
}
template <typename Facts>
std::string N5StageText(const Facts& f) {
  if (!f.valid) return "-";
  return fmt::format("cmd={} type={} bid={} page={} epoch={} fmask={:#x} i4={} g4={} v4={:x} s4={:x} i5={} g5={} v5={:x} "
                     "s5={:x} dview={:x} dsamp={:x} s4_is_d={}",
                     f.carrier_ix, f.type, f.binding_id, f.page, f.epoch, f.failed_mask, f.idx[0], f.gen[0],
                     f.slot_view[0], f.sampled[0], f.idx[1], f.gen[1], f.slot_view[1], f.sampled[1], f.depth_view,
                     f.depth_sampled,
                     f.sampled[0] && (f.sampled[0] == f.depth_view || f.sampled[0] == f.depth_sampled) ? 1 : 0);
}
template <typename Bind>
std::string N5BindText(const Bind& b) {
  if (!b.valid) return "-";
  return fmt::format("set={:x} arena={:x} wr={} off={}/{}/{} tex4={} smp4={} tex5={} smp5={} tex0={} fs={:#x},{:#x} "
                     "co={:#x},{:#x},{:#x},{:#x} pipe={:x} fresh={} sc={},{},{},{}",
                     NativeVulkanHandleIdentity(b.set), NativeVulkanHandleIdentity(b.arena), b.written ? 1 : 0,
                     b.vs_off, b.list_off, b.sh_off, b.tex[4], b.smp[4], b.tex[5], b.smp[5], b.tex[0], b.frag_scale[0],
                     b.frag_scale[1], b.color_out[0], b.color_out[1], b.color_out[2], b.color_out[3],
                     NativeVulkanHandleIdentity(b.pipe), b.fresh ? 1 : 0, b.sc.x0, b.sc.y0, b.sc.x1, b.sc.y1);
}
}  // namespace

// --------------------------------------------------------------------------------------------- limits / module ----
// N5Latch (L in the cvar), once: the set-2 UBO layout, maxUniformBufferRange >= 32 KiB, subgroup basic + arithmetic
// in the fragment stage (n5_lamps.frag's subgroupOr), the SPIR-V header.
void Gta4NativeGraphicsSystem::N5LLimits() {
  N5State& s = *n5_;
  N5State::LState& L = s.l;
  if (L.limits_checked) return;
  auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vd = vp ? vp->vulkan_device() : nullptr;
  if (!vd) return;  // (checked again at the next latch - not latched as "refused" for good)
  L.limits_checked = true;
  const auto& ifn = vd->vulkan_instance()->functions();
  VkPhysicalDeviceSubgroupProperties sub{};
  sub.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES;
  VkPhysicalDeviceProperties2 props2{};
  props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
  props2.pNext = &sub;
  if (ifn.vkGetPhysicalDeviceProperties2) {
    ifn.vkGetPhysicalDeviceProperties2(vd->physical_device(), &props2);
  } else {
    ifn.vkGetPhysicalDeviceProperties(vd->physical_device(), &props2.properties);
  }
  L.max_ubo_range = props2.properties.limits.maxUniformBufferRange;
  L.min_ubo_align = props2.properties.limits.minUniformBufferOffsetAlignment;
  constexpr VkSubgroupFeatureFlags kNeed = VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_ARITHMETIC_BIT;
  L.subgroup_ok = (sub.supportedStages & VK_SHADER_STAGE_FRAGMENT_BIT) && (sub.supportedOperations & kNeed) == kNeed;
  // (S2) D's B module also votes (subgroupAllEqual: the uniform-tile fast path) and binds 64 KiB
  L.vote_ok = L.subgroup_ok && (sub.supportedOperations & VK_SUBGROUP_FEATURE_VOTE_BIT);
  // every slot's main set-2 set (the N5 set is allocated from the same layout per slot), and the indexed descriptor
  // backend: the module declares the title's bindless set-0 arrays (the cached backend's set 0 is another layout -
  // nd_d5 / nd_fog refuse it alike)
  bool ubo_layout = ubo_constants_set_layout_ && ubo_constants_sets_.size() >= L.sets.size();
  for (const VkDescriptorSet set : ubo_constants_sets_) ubo_layout = ubo_layout && set;
  const bool indexed = native_descriptor_backend_ == NativeDescriptorBackend::kIndexed;
  L.ubo_ok = ubo_layout && indexed && L.max_ubo_range >= quest_n5::kN5ListBytes && L.min_ubo_align &&
             (NativeConstantArenaAlignment() % L.min_ubo_align) == 0;
  L.d_ubo_ok = L.ubo_ok && L.max_ubo_range >= quest_n5::kN5DListBytes;
  NfgLog(fmt::format("n5 l-limits: maxUniformBufferRange={} minUniformBufferOffsetAlignment={} arena_align={} "
                     "ubo_layout={} indexed={} subgroup stages={:#x} ops={:#x} -> ubo_ok={} subgroup_ok={} vote_ok={} spv={}",
                     L.max_ubo_range, uint64_t(L.min_ubo_align), uint64_t(NativeConstantArenaAlignment()),
                     ubo_layout ? 1 : 0, indexed ? 1 : 0, uint32_t(sub.supportedStages),
                     uint32_t(sub.supportedOperations), L.ubo_ok ? 1 : 0, L.subgroup_ok ? 1 : 0, L.vote_ok ? 1 : 0,
                     ::quest_nd::kN5ShadersSpvValid ? 1 : 0));
}

// GetOrCreatePipeline (key.nd_light_variant == kN5LampVariant): the N5 fragment module (entry shaderMain). (S2: D's B
// module stands in L's slot while N5AtHead re-records the carrier for B - this function and its caller unchanged)
VkShaderModule Gta4NativeGraphicsSystem::N5LampModule() {
  if (!n5_) return VK_NULL_HANDLE;
  N5State::LState& L = n5_->l;
  if (L.module_tried) return L.module;
  L.module_tried = true;
  auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vd = vp ? vp->vulkan_device() : nullptr;
  if (vd && ::quest_nd::kN5ShadersSpvValid)
    L.module = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kN5LampsFsSpv, sizeof(::quest_nd::kN5LampsFsSpv));
  NfgLog(fmt::format("n5 l-module: {} ({} words)", L.module ? "created" : "FAILED",
                     sizeof(::quest_nd::kN5LampsFsSpv) / 4));
  return L.module;
}

// ------------------------------------------------------------------------------------------------ the chunks ----
// N5WalkEnd (L latched; the record-time admission done): this frame's chunks, the carrier, O-N5's sample.
void Gta4NativeGraphicsSystem::N5LBuildChunks(uint32_t submitted_frame) {
  N5State& s = *n5_;
  N5State::LState& L = s.l;
  L.chunks.clear();
  L.next = 0;
  L.carrier = nullptr;
  L.carrier_seen = false;
  L.skip.assign(s.cmd_ptrs.size(), 0);
  L.skip_until = 0;
  L.v_at = SIZE_MAX;
  L.frame = UINT32_MAX;
  n5_l_frame_ = false;
  n5_l_or_frame_ = false;
  n5_l_head_ = n5_l_due_ = SIZE_MAX;
  n5_l_carrier_ = nullptr;
  // (S1) D's live arm (L is refused while it is latched, N5Latch): ONE chunk per frame - the block of a plan
  // N5DClassify accepted (refuse ok) - with its role skip (n5_plan.h N5DSkipOf: the NEAR pairs' roles of the arm, C0's
  // N5DCeilRoles, nothing else), armed at the head's loop top (N5AtCommand). No carrier, no list, no N5 draw (the arm
  // draws nothing in their place); the head hook (N5AtHead) is not used (n5_l_head_ stays SIZE_MAX). The record loop's
  // side is n5_plan.h N5DRun (the host test runs the same code): the previous frame's chunk is retired here - still
  // waiting: missed; armed and not done: abort - not in the frame-end hooks (N5FrameExit / N5LEndFrame stay as on main
  // - PGO, S1 as built).
  if (s.d_live) {
    N5State::DState& D = s.d;
    D.lt_variant = IsNativeLightTraceVariantEnabled();
    // (S2) live B: the FAR class, both roles, armed at the head hook (N5DRun::b)
    if (!quest_n5::N5DRunBuild(D.run, D.acc, D.plan, s.plan.pairs, quest_n5::N5DLiveClasses(s.d_ceiling, s.d_b),
                               quest_n5::N5DLiveRoles(s.d_ceiling, s.d_b), s.cmd_ptrs.size(), submitted_frame, 0u,
                               s.d_b))
      return;
    N5State::LChunk c;
    c.first = 0;
    c.count = uint32_t(s.plan.pairs.size());
    c.head = D.run.skip.head;
    c.tail = D.run.skip.tail;
    if (s.d_b) {
      // (S2) the B draw: its scissor (N5WalkEnd: the union of the B tiles within their window scissor); the
      // bookkeeping stamps the first FAR pair (N5StampSkipped: its contribution's colour claim, its mark's stencil)
      c.scissor = D.b_sc;
      // (BAKE pilot) a bake-only frame (no listed lamp, baked pairs): the carrier's re-record (state only, its draw
      // suppressed) needs a non-empty scissor - the baked pairs' own (n5.inc D.bk_sc; the field draw sets its own)
      if (!D.b_bytes && D.bk_sc_ok) c.scissor = D.bk_sc;
      c.count = D.plan.n[quest_n5::kN5DFar];
      for (size_t k = 0; k < D.plan.pair.size(); ++k)
        if (D.plan.pair[k].cls == quest_n5::kN5DFar) {
          c.first = uint32_t(k);
          break;
        }
      const quest_n5::N5Plan& p = s.plan;
      L.carrier = p.carrier_ok && p.carrier < s.cmd_ptrs.size() ? s.cmd_ptrs[p.carrier] : nullptr;
      n5_l_carrier_ = L.carrier;
      n5_l_head_ = c.head;
      // O-N5 on the D chunk: every N-th live B frame (one pending readback at a time) the chunk is the sample - at its
      // head the whole block is left to the title (no B draw, no skip; N5AtHead), V draws B and the block's title
      // pairs into the twins. Not while the eye depth scopes may be foveated (the twin scope has no rate attachment)
      // nor under a diagnostic arm (B's picture is wrong by design)
      if ((s.bits & quest_n5::kN5Oracle) && s.oracle && !L.lo.pending && !L.lo.armed_v &&
          (++L.oracle_counter % s.oracle) == 0) {
        if (quest_stereo::NdDepthScopesMayFoveate()) {
          ++s.c.l_or_vrs;
          ++D.acc.or_skip[quest_n5::kDoFov];
        } else if (D.b_diag) {
          ++D.acc.or_skip[quest_n5::kDoBdiag];
        } else {
          c.oracle = true;
        }
      }
    }
    L.chunks.push_back(c);
    L.frame = submitted_frame;
    n5_l_frame_ = true;
    n5_l_or_frame_ = c.oracle;  // (the quiet reason counts the sample frame as an oracle frame)
    n5_l_due_ = c.head;
    return;
  }
  const quest_n5::N5Plan& p = s.plan;
  if (!p.carrier_ok || p.carrier >= s.cmd_ptrs.size() || !s.cmd_ptrs[p.carrier]) return;
  // N5WalkEnd's record-time split (runs of admitted pairs with one scissor, >= min, <= max per draw)
  for (const N5State::Split& sp : s.split) {
    if (L.chunks.size() >= quest_n5::kN5MaxChunks) {
      // (the frame arena reserves kN5MaxChunks + 1 lists; the rest stays title - counted in hwhy[segcap], the lamps
      // were counted native by the plan + record time)
      ++s.c.l_chunk_cap;
      s.c.hwhy[quest_n5::kWhySegcap] += sp.count;
      s.c.l_title += sp.count;
      continue;
    }
    N5State::LChunk c;
    c.first = sp.first;
    c.count = sp.count;
    c.head = p.pairs[c.first].mark;
    c.tail = p.pairs[c.first + c.count - 1].contrib;
    c.scissor = sp.scissor;
    L.chunks.push_back(c);
  }
  if (L.chunks.empty()) return;
  // diagnostic only: does the carrier's viewport map vs0's z = 0 to depth 0 (the N5 pipeline has no depth test,
  // n5_plan.h kN5LDepthTest)
  {
    const NativeFixedFunctionState& cf = s.cmd_ptrs[p.carrier]->fixed_function_state;
    L.zero_depth = quest_n5::N5CarrierZeroDepth(cf.viewport_bits[4], cf.viewport_bits[5],
                                                cf.negative_one_to_one_clip_space != 0);
  }
  // O-N5: every N-th L frame one chunk (one pending readback at a time); the sampled index rotates over the frame's
  // chunks (chunks after a split / a refused pair / later in Light were never compared)
  if ((s.bits & quest_n5::kN5Oracle) && s.oracle && !L.lo.pending && (++L.oracle_counter % s.oracle) == 0) {
    // (A6) not while the eye depth scopes may be foveated: REF would be coarse, the twin scope's ALT not
    if (quest_stereo::NdDepthScopesMayFoveate()) ++s.c.l_or_vrs;
    else L.chunks[(L.oracle_counter / s.oracle) % L.chunks.size()].oracle = true;
  }
  L.frame = submitted_frame;
  L.carrier = s.cmd_ptrs[p.carrier];
  n5_l_frame_ = true;
  // (S0, the quiet-path bias fix) RecordNativeFrame's quiet reason counts L as an oracle frame only when O-N5
  // samples a chunk of it (an L frame without a sample is no oracle frame: its per-command hooks are the due tests)
  for (const N5State::LChunk& c : L.chunks) n5_l_or_frame_ = n5_l_or_frame_ || c.oracle;
  n5_l_head_ = L.chunks[0].head;
  n5_l_carrier_ = L.carrier;
}

// The record loop at the carrier's draw: its resolved target (the M1 HDR scope's attachments).
void Gta4NativeGraphicsSystem::N5NoteCarrier(const NativeRenderingTarget& target) {
  if (!n5_) return;
  n5_->l.carrier_target = target;
  n5_->l.carrier_seen = true;
}
const Gta4NativeGraphicsSystem::NativeRenderingTarget* Gta4NativeGraphicsSystem::N5CarrierTarget() const {
  return n5_ && n5_->l.carrier_seen ? &n5_->l.carrier_target : nullptr;
}

// The list of chunk `index` for a draw into `t` (the open HDR scope): packed into `words` (kN5ListVec4 x 4).
// kWhyCount = ok, else the why[] reason.
uint8_t Gta4NativeGraphicsSystem::N5LPack(size_t index, const NativeRenderingTarget& t, uint32_t control,
                                          std::vector<uint32_t>& words) {
  N5State& s = *n5_;
  N5State::LState& L = s.l;
  const N5State::LChunk& ch = L.chunks[index];
  const quest_n5::N5Plan& p = s.plan;
  std::vector<quest_n5::N5LampSrc>& src = L.src;  // (kept: no allocation per chunk)
  src.resize(ch.count);
  for (uint32_t k = 0; k < ch.count; ++k) {
    const quest_n5::N5Pair& pr = p.pairs[ch.first + k];
    const NativeCommand* mark = s.cmd_ptrs[pr.mark];
    const NativeCommand* con = s.cmd_ptrs[pr.contrib];
    if (!mark || !con || !N5Registers(*con, false, 208, 12, &src[k].vs[0][0]) ||
        !N5Registers(*mark, false, 8, 4, src[k].mark_vp))
      return quest_n5::kWhyBankshort;
    src[k].family = pr.family;
  }
  const NativeCommand* head_con = s.cmd_ptrs[p.pairs[ch.first].contrib];
  const NativeCommand* head_mark = s.cmd_ptrs[p.pairs[ch.first].mark];
  quest_n5::N5ListIn in;
  float c208[8];
  if (!N5Registers(*head_con, true, 12, 1, in.ps_c12) || !N5Registers(*head_con, true, 15, 1, in.ps_c15) ||
      !N5Registers(*head_con, true, 208, 2, c208))
    return quest_n5::kWhyBankshort;
  std::memcpy(in.ps_c208, c208, 16);
  std::memcpy(in.ps_c209, c208 + 4, 16);
  in.control = control;
  // the mark's effective viewport (SelectNativeViewport's scale; physical px) and the VS half-pixel offsets
  const NativeFixedFunctionState& f = head_mark->fixed_function_state;
  const float lw = float(std::max(1u, t.logical_width)), lh = float(std::max(1u, t.logical_height));
  const float sx = float(t.width) / lw, sy = float(t.height) / lh;
  in.view.vx = std::bit_cast<float>(f.viewport_bits[0]) * sx;
  in.view.vy = std::bit_cast<float>(f.viewport_bits[1]) * sy;
  in.view.vw = std::bit_cast<float>(f.viewport_bits[2]) * sx;
  in.view.vh = std::bit_cast<float>(f.viewport_bits[3]) * sy;
  in.view.hx = 1.0f / lw;
  in.view.hy = -1.0f / lh;
  in.view.width = t.width;
  in.view.height = t.height;
  // the depth mapping the z-bin sign check rebuilds (the mark's viewport depth range and clip convention: the G-buffer
  // geometry and the lamp volumes share them)
  in.view.zmin = std::bit_cast<float>(f.viewport_bits[4]);
  in.view.zmax = std::bit_cast<float>(f.viewport_bits[5]);
  in.view.neg11 = f.negative_one_to_one_clip_space != 0;
  if (!(in.view.vw > 0.0f) || !(in.view.vh > 0.0f)) return quest_n5::kWhyScope;
  float blk[12];
  if (quest_stereo::N5EyeRightBlock(blk) && (blk[0] != 0.0f || blk[1] != 0.0f)) {
    in.view.right = true;
    in.view.o[0] = blk[0];
    in.view.o[1] = blk[1];
  }
  L.pack_view = in.view;  // (O-N5's stencil diagnostics read the sample chunk's view, the eye shift)
  const quest_n5::N5List list = quest_n5::N5BuildList(src, in);
  switch (list.bins_state) {
    case quest_n5::kBinsUsed:
      ++s.c.l_bins_used;
      if (list.bin_s < 0.0f) ++s.c.l_bins_neg;
      break;
    case quest_n5::kBinsOffCheck: ++s.c.l_bins_off; break;
    default: ++s.c.l_bins_range; break;
  }
  switch (list.why) {
    case quest_n5::kLwOk: break;
    case quest_n5::kLwTile32: return quest_n5::kWhyTile32;
    case quest_n5::kLwTooMany: return quest_n5::kWhyGt128;
    case quest_n5::kLwRadius: return quest_n5::kWhyG7;
    default: return quest_n5::kWhyScope;
  }
  words.resize(size_t(quest_n5::kN5UsedVec4) * 4);  // (N5PackList zeroes the used part; nothing else is read)
  quest_n5::N5PackList(list, words.data());
  s.c.l_tiles_set += list.tiles_set;
  s.c.l_tiles_eye += list.tiles_eye_max;
  s.c.l_tiles_lists += 1;
  return quest_n5::kWhyCount;
}

// The list into the slot's frame arena: the used kN5UploadBytes written, the descriptor's 32 KiB reserved (offset +
// range <= the arena, the UBO offset alignment). The arena's capacity counts (kN5MaxChunks + 1) lists while L is
// latched (EnsureFrameConstantArenaCapacity: a title draw must never lose its room to a list).
bool Gta4NativeGraphicsSystem::N5LAlloc(const std::vector<uint32_t>& words, NativeUploadAllocation& alloc) {
  N5State::LState& L = n5_->l;
  if (active_frame_slot_ >= frame_constant_arenas_.size() || words.size() * 4 != quest_n5::kN5UploadBytes)
    return false;
  const uint64_t id = kN5ListIdentityTag | (++L.identity & 0x0000FFFFFFFFFFFFull);
  const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(words.data()), quest_n5::kN5UploadBytes);
  if (!GetOrCreateFrameConstantBuffer(NativeConstantBufferKind::kPixel, id, bytes, false, alloc, quest_n5::kN5ListBytes,
                                      false))
    return false;
  const NativeFrameConstantArena& arena = frame_constant_arenas_[active_frame_slot_];
  return alloc.buffer == arena.storage.buffer && alloc.offset + quest_n5::kN5ListBytes <= arena.storage.capacity &&
         (!L.min_ubo_align || alloc.offset % L.min_ubo_align == 0);
}

// ------------------------------------------------------------------------------------- the carrier's re-record ----
// The carrier recorded again inside the caller's open scope (or the O-N5 twin scope) with the N5 pipeline and list.
bool Gta4NativeGraphicsSystem::N5RecordCarrier(VkCommandBuffer command_buffer, const NativeRenderingTarget& target,
                                               const NativeUploadAllocation& list, size_t chunk) {
  N5State::LState& L = n5_->l;
  if (!L.carrier || chunk >= L.chunks.size()) return false;
  // the chunk's raster state for the re-record: its own window scissor (BindCommonDrawState)
  n5_l_rec_scissor_ = L.chunks[chunk].scissor;
  NativeCommand& carrier = const_cast<NativeCommand&>(*L.carrier);
  // a re-record that would rasterise nothing is refused before anything is recorded (live: the chunk stays title; V:
  // replay-failed): BindCommonDrawState's effective scissor of zero area (n5_list.h N5EffectiveScissor, the same
  // clamp and scale), its empty-viewport rule (scissor {}), gta4_native_debug_gpu_attribution (1: scissor {}; 2: no
  // draw call). Counted l_zsc (the n5 line's vz=zsc).
  const quest_n5::N5PxRect eff_sc = quest_n5::N5EffectiveScissor(L.chunks[chunk].scissor, target.logical_width,
                                                                target.logical_height, target.width, target.height);
  bool vp_empty = true;
  if (auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get()); vp && vp->vulkan_device()) {
    const NativeFixedFunctionState& cf = carrier.fixed_function_state;
    const std::array<float, 6> rv = {
        std::bit_cast<float>(cf.viewport_bits[0]), std::bit_cast<float>(cf.viewport_bits[1]),
        std::bit_cast<float>(cf.viewport_bits[2]), std::bit_cast<float>(cf.viewport_bits[3]),
        std::bit_cast<float>(cf.viewport_bits[4]), std::bit_cast<float>(cf.viewport_bits[5])};
    const float vsx = target.logical_width ? float(target.width) / float(target.logical_width) : 1.0f;
    const float vsy = target.logical_height ? float(target.height) / float(target.logical_height) : 1.0f;
    vp_empty = SelectNativeViewport(rv, vsx, vsy, target.width, target.height, vp->vulkan_device()->properties()).empty;
  }
  if (eff_sc.Empty() || vp_empty || REXCVAR_GET(gta4_native_debug_gpu_attribution) != 0) [[unlikely]] {
    ++n5_->c.l_zsc;
    return false;
  }
  // the bind facts are oracle diagnostics: collected only while O-N5 can sample (gta4_quest_n5 bit 128 with
  // gta4_quest_n5_oracle N); with the oracle off the live re-record reads nothing more than before (the refusal above
  // is the one live change)
  L.rec_facts = (n5_->bits & quest_n5::kN5Oracle) && n5_->oracle;
  if (L.rec_facts) {
    L.bind = N5State::BindFacts{};
    L.bind.sc = eff_sc;
  }
  NdDrHooks hooks;
  NdDrSuspendHooks(hooks);
  const uint32_t wv = carrier.worker_vertex_constants_offset, wp = carrier.worker_pixel_constants_offset;
  const uint64_t binding_id = carrier.quest_binding_id;
  carrier.worker_vertex_constants_offset = carrier.worker_pixel_constants_offset = 0;  // (the arena path, never the ring)
  carrier.quest_binding_id = ++quest_next_binding_id_;
  n5_l_rec_ = &carrier;
  n5_bind_ = true;
  n5_bind_buffer_ = list.buffer;
  n5_bind_offset_ = list.offset;
  bool recorded = false;
  if (carrier.type == CommandType::kDrawPrimitive)
    recorded = RecordPrimitive(command_buffer, carrier, target.width, target.height, target, recording_resources_);
  else if (carrier.type == CommandType::kDrawPrimitiveUp)
    recorded = RecordPrimitiveUp(command_buffer, carrier, target.width, target.height, target, recording_resources_);
  else if (carrier.type == CommandType::kDrawIndexedPrimitive)
    recorded = RecordIndexedPrimitive(command_buffer, carrier, target.width, target.height, target, recording_resources_);
  const bool bound = n5_bind_used_;
  L.rec_facts = false;
  n5_l_rec_ = nullptr;
  n5_bind_ = false;
  n5_bind_used_ = false;
  carrier.worker_vertex_constants_offset = wv;
  carrier.worker_pixel_constants_offset = wp;
  carrier.quest_binding_id = binding_id;
  NdDrRestoreHooks(hooks);  // (the draw-state cache forgotten, ubo_bound_layout_ cleared: the next draw rebinds all)
  if (recorded && !bound) [[unlikely]] {
    // a draw recorded WITHOUT the N5 set (a path that bypassed BindUboConstantBanks): the N5 module read the carrier's
    // set 2 - and the chunk will be drawn by the title as well. Made impossible by construction (n5_bind_ first in
    // BindUboConstantBanks, temporal targets refused at the head); if it ever happens, L is latched off for good and
    // the line says so.
    ++n5_->c.l_unbound;
    // (S2: live B's re-record latches D off)
    const uint32_t off_bit = n5_->d_b ? quest_n5::kN5D : quest_n5::kN5L;
    if (!(n5_->failed & off_bit))
      NfgLog(fmt::format("n5 l-unbound: a re-record drew without the N5 set: {} latched off", n5_->d_b ? "D" : "L"));
    n5_->failed |= off_bit;
  }
  return recorded && bound;
}

// GetOrCreateDrawPipeline (n5_l_rec_ == &command): the carrier's pipeline with the N5 fixed state and module.
VkPipeline Gta4NativeGraphicsSystem::N5Pipeline(const NativeCommand& command, uint32_t primitive_type,
                                               const NativeRenderingTarget& target, uint32_t user_pointer_stride,
                                               bool primitive_restart_enable) {
  if (!command.pipeline_state || !command.pipeline_state->pixel_shader_resource) return VK_NULL_HANDLE;
  NativeFixedFunctionState f = command.fixed_function_state;
  // no depth test (n5_plan.h kN5LDepthTest): n5_lamps.frag's own depth == 0 exit culls the sky; a LESS test would be
  // exact only if vs0's z = 0 lands on depth 0, a model never checked on the device. One pipeline variant. No depth
  // bias.
  f.depth_enable = quest_n5::kN5LDepthTest ? 1 : 0;
  f.depth_function = quest_n5::kCmpLess;
  f.depth_write_enable = 0;
  f.depth_bias_enable = 0;
  f.depth_bias_bits = f.slope_scaled_depth_bias_bits = 0;
  f.stencil_enable = 0;
  f.two_sided_stencil = 0;
  f.stencil_fail = f.stencil_depth_fail = f.stencil_pass = 0;
  f.ccw_stencil_fail = f.ccw_stencil_depth_fail = f.ccw_stencil_pass = 0;
  f.cull_mode = 0;
  f.blend_enable = 1;
  f.blend_controls = {};
  f.blend_controls[0] = 0x01010101u;  // ONE / ADD / ONE for colour and alpha (Xenos blend control)
  f.alpha_test_enable = 0;
  f.alpha_to_mask_enable = 0;
  f.color_write_mask = 0x7u;  // alpha policy (a): RGB only
  if (primitive_type == uint32_t(xenos::PrimitiveType::kTriangleFan)) {
    primitive_type = uint32_t(xenos::PrimitiveType::kTriangleList);
    primitive_restart_enable = false;  // (as GetOrCreateDrawPipelineCore: restart segments expanded on the CPU)
  }
  // (S2) live B: the sun's stencil test restored - the sky cull (d810 0xFF on geometry, 0x80 on sky; the carrier was
  // checked to test exactly this: n5_plan.h N5DSunStencil; the dynamic reference / compare mask are the carrier's,
  // BindCommonDrawState) - one-sided EQUAL, reference 1, compare mask 1, write mask 0, every op KEEP; the D module (its
  // early_fragment_tests run the test before the fragment)
  const bool d_b = n5_ && n5_->d_b;
  if (d_b) {
    f.stencil_enable = 1;
    f.two_sided_stencil = 0;
    f.stencil_function = f.ccw_stencil_function = quest_n5::kCmpEqual;
    f.stencil_reference = f.back_stencil_reference = 1;
    f.stencil_mask = f.back_stencil_mask = 1;
    f.stencil_write_mask = f.back_stencil_write_mask = 0;
  }
  nd_variant_override_ = quest_n5::kN5LampVariant;
  const size_t pipes_before = native_pipelines_.size();
  const VkPipeline pipeline = GetOrCreatePipeline(*command.pipeline_state, f, primitive_type, target,
                                                  user_pointer_stride, primitive_restart_enable, false);
  nd_variant_override_ = 0;
  if (n5_ && n5_->l.rec_facts) {  // the re-record's pipeline; fresh = created by this very lookup
    n5_->l.bind.pipe = pipeline;
    n5_->l.bind.fresh = native_pipelines_.size() > pipes_before;
  }
  if (n5_ && pipeline) {
    ++n5_->c.l_pipes;
    // policy (a) as the key has it: the pipeline key's colour mask is the target's
    if (target.color_write_mask == 0x7u) ++n5_->c.l_mask_rgb;
    else ++n5_->c.l_mask_other;
  } else if (n5_) {
    // (the D5 precedent: a variant that fails on a live frame turns the path off; this chunk stays title - the
    // re-record returns false before anything is skipped)
    ++n5_->c.l_pipe_failed;
    // (S2: live B's pipeline latches D off)
    const uint32_t off_bit = d_b ? quest_n5::kN5D : quest_n5::kN5L;
    if (!(n5_->failed & off_bit))
      NfgLog(fmt::format("n5 l-pipeline FAILED (ps={:016X}): {} off until gta4_quest_n5 changes",
                         command.pipeline_state->pixel_shader_resource->hash, d_b ? "D" : "L"));
    n5_->failed |= off_bit;
  }
  return pipeline;
}

// BindUboConstantBanks (n5_bind_): the N5 set of this slot (binding 0 the carrier's VS bank, 1 the list, 2 the shared
// block), written when the slot's arena buffer changes (the slot has no work in flight then, as the main set).
bool Gta4NativeGraphicsSystem::N5BindUbo(VkCommandBuffer command_buffer, VkPipelineLayout layout,
                                         const NativeUploadAllocation& vertex, const NativeUploadAllocation& shared) {
  N5State& s = *n5_;
  N5State::LState& L = s.l;
  const uint32_t slot = active_frame_slot_;
  const auto fail = [&]() {
    ++s.c.l_bind_failed;
    return false;
  };
  if (slot >= frame_constant_arenas_.size() || slot >= L.sets.size()) return fail();
  const NativeFrameConstantArena& arena = frame_constant_arenas_[slot];
  if (!arena.storage.buffer || vertex.buffer != arena.storage.buffer || shared.buffer != arena.storage.buffer ||
      n5_bind_buffer_ != arena.storage.buffer || native_draw_state_cache_.deferring())
    return fail();
  auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vd = vp ? vp->vulkan_device() : nullptr;
  if (!vd) return fail();
  const auto& dfn = vd->functions();
  if (!L.pool) {
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 3 * uint32_t(L.sets.size())};
    VkDescriptorPoolCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    info.maxSets = uint32_t(L.sets.size());
    info.poolSizeCount = 1;
    info.pPoolSizes = &size;
    if (dfn.vkCreateDescriptorPool(vd->device(), &info, nullptr, &L.pool) != VK_SUCCESS) {
      L.pool = VK_NULL_HANDLE;
      return fail();
    }
    std::array<VkDescriptorSetLayout, NativeFrameContextRing::kSlotCount> layouts;
    layouts.fill(ubo_constants_set_layout_);
    VkDescriptorSetAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    alloc.descriptorPool = L.pool;
    alloc.descriptorSetCount = uint32_t(layouts.size());
    alloc.pSetLayouts = layouts.data();
    if (dfn.vkAllocateDescriptorSets(vd->device(), &alloc, L.sets.data()) != VK_SUCCESS) {
      L.sets.fill(VK_NULL_HANDLE);
      return fail();
    }
    L.set_buffers.fill(VK_NULL_HANDLE);
  }
  const VkDescriptorSet set = L.sets[slot];
  if (!set) return fail();
  bool wrote = false;
  // (S2) binding 1's range follows the latched mode: live B's 64 KiB list, else L's 32 KiB (constant within a frame -
  // one latch per present - so the set is rewritten before its first bind of the frame, while the slot has no work in
  // flight, as on an arena change)
  const VkDeviceSize list_range = s.d_b ? quest_n5::kN5DListBytes : quest_n5::kN5ListBytes;
  if (L.set_buffers[slot] != arena.storage.buffer || L.set_ranges[slot] != list_range) {
    wrote = true;
    std::array<VkDescriptorBufferInfo, 3> buffers{};
    buffers[0] = {arena.storage.buffer, 0, kVertexConstantsSize};
    buffers[1] = {arena.storage.buffer, 0, list_range};
    buffers[2] = {arena.storage.buffer, 0, sizeof(NativeSharedConstants)};
    std::array<VkWriteDescriptorSet, 3> writes{};
    for (uint32_t i = 0; i < 3; ++i) {
      writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      writes[i].dstSet = set;
      writes[i].dstBinding = i;
      writes[i].descriptorCount = 1;
      writes[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
      writes[i].pBufferInfo = &buffers[i];
    }
    dfn.vkUpdateDescriptorSets(vd->device(), uint32_t(writes.size()), writes.data(), 0, nullptr);
    L.set_buffers[slot] = arena.storage.buffer;
    L.set_ranges[slot] = list_range;
  }
  const std::array<uint32_t, 3> offsets = {uint32_t(vertex.offset), uint32_t(n5_bind_offset_), uint32_t(shared.offset)};
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, kDescriptorSetCount, 1, &set,
                              uint32_t(offsets.size()), offsets.data());
  ubo_bound_layout_ = VK_NULL_HANDLE;  // (the next title draw rebinds the main set)
  n5_bind_used_ = true;
  if (L.q_capture) {
    // (S3) the tile quads' re-record (state only): the carrier's shared block for the quads' own set 2
    L.q_shared_ok = shared.buffer == arena.storage.buffer;
    L.q_shared_off = shared.offset;
  }
  if (L.rec_facts) {
    // (diagnostics only) what this draw reads: the set and the arena it was written for, the offsets, the mappings
    // (V: the fence compares the bytes there - rec_hash), the shared block's stage indices and colour output
    N5State::BindFacts& b = L.bind;
    b.valid = true;
    b.written = wrote;
    b.set = set;
    b.arena = arena.storage.buffer;
    b.vs_off = vertex.offset;
    b.list_off = n5_bind_offset_;
    b.sh_off = shared.offset;
    b.vs_map = vertex.mapping;
    b.list_map = arena.storage.mapping && n5_bind_offset_ + quest_n5::kN5UploadBytes <= arena.storage.capacity
                     ? arena.storage.mapping + n5_bind_offset_
                     : nullptr;
    b.sh_map = shared.mapping;
    if (shared.mapping) {
      for (uint32_t k = 0; k < 6; ++k) {
        b.tex[k] = quest_n5::N5ShWord(shared.mapping, quest_n5::kN5ShTex + 4u * k);
        b.smp[k] = quest_n5::N5ShWord(shared.mapping, quest_n5::kN5ShSmp + 4u * k);
      }
      for (uint32_t k = 0; k < 2; ++k)
        b.frag_scale[k] = quest_n5::N5ShWord(shared.mapping, quest_n5::kN5ShFragScale + 4u * k);
      for (uint32_t k = 0; k < 4; ++k)
        b.color_out[k] = quest_n5::N5ShWord(shared.mapping, quest_n5::kN5ShColorOut + 4u * k);
    }
    if (L.rec_hash && vertex.mapping && shared.mapping) {
      b.hashed = true;
      b.vs_hash = quest_n5::N5Fnv64(vertex.mapping, kVertexConstantsSize);
      b.sh_hash = quest_n5::N5Fnv64(shared.mapping, sizeof(NativeSharedConstants));
    }
  }
  return true;
}

// The bookkeeping of a chunk drawn natively ("Draw" 3): its marks / contributions are not recorded, so the 813
// content is claimed as one colour draw (the contributions' target) and d810 as one stencil write (the marks' INCR /
// DECR, restored to the same bytes by the admitted pairs: C3). The consumed inputs of the contributions' stages are
// the carrier's views (equal by admission), noted by the re-record's BindCommonDrawState.
void Gta4NativeGraphicsSystem::N5StampSkipped(size_t index, const NativeRenderingTarget& active,
                                              uint32_t submitted_frame) {
  N5State& s = *n5_;
  const N5State::LChunk& ch = s.l.chunks[index];
  const quest_n5::N5Pair& pr = s.plan.pairs[ch.first];
  const NativeCommand* con = s.cmd_ptrs[pr.contrib];
  const NativeCommand* mark = s.cmd_ptrs[pr.mark];
  if (con && con->pipeline_state && active.color_surfaces[0])
    ClaimSurfaceContent(*active.color_surfaces[0], con->pipeline_state->render_targets[0], false, submitted_frame,
                        con->render_phase, NativePlacementOwner::WriteKind::kDrawColor);
  if (mark && mark->pipeline_state && active.depth_stencil_attachment_active && active.depth_surface)
    ClaimSurfaceContent(*active.depth_surface, mark->pipeline_state->depth_stencil, true, submitted_frame,
                        mark->render_phase, NativePlacementOwner::WriteKind::kDrawStencil, VK_IMAGE_ASPECT_STENCIL_BIT);
  s.c.l_stamped += 2ull * ch.count;
}

// ------------------------------------------------------------------------------------------- the record loop ----
// At a chunk head (its first mark; command_index >= n5_l_head_): kN5At* bits for the caller.
uint32_t Gta4NativeGraphicsSystem::N5AtHead(VkCommandBuffer command_buffer, const NativeCommand& command,
                                            const NativeRenderingTarget& active, size_t command_index, bool scope_ok,
                                            bool diag, uint32_t submitted_frame) {
  N5State& s = *n5_;
  N5State::LState& L = s.l;
  if (s.d_b) [[unlikely]] {
    // (S2) live B: the frame's one chunk at its head (n5_plan.h N5DRunAtHead, the host test's code): head_ok - the
    // record loop's frame-wide diagnostic / probe / oracle conditions as N5AtCommand's D arm, and this head hook's own
    // (diag) - then every role command's pointer, then the B draw (draw() below; any refusal records nothing: the frame
    // stays title), then the bits. The head mark itself is skipped here when it is a FAR pair's (its bit set).
    N5State::DState& D = s.d;
    N5State::LOracle& lo = L.lo;
    // O-N5 on live B: vcall - N5OracleV calls this hook to record V's B draw (draw() below) into the twins: `active`
    // is the twin target, scope_ok true, nothing of the frame's live state (the run, the stamps, the n5d-plan
    // counters) is touched; the result goes to lo.d_vwhy
    const bool vcall = lo.d_vcall;
    if (!vcall) {
      n5_l_head_ = SIZE_MAX;  // (one head per frame)
      if (lo.d && lo.armed_v) {
        // the sample frame after its head: each title command V will re-record (lo.d_title, ascending) must reach
        // this hook as the very command the plan indexed, not under a diagnostic draw (the real block then recorded
        // it as live B records it in place); one passed by or failing marks the sample (V skips it: title)
        quest_n5::N5DTitleTrack& dt = lo.dt;
        const NativeRenderingTarget& tt = lo.d_tt;
        if (quest_n5::N5DTitlePending(dt)) {
          // the pending title command's recorded scope: this is the hook call of the next draw after it (the head
          // hook moved to its index + 1), and the open scope is the one the record loop recorded it into
          const NativeCommand* pc = dt.pend < s.cmd_ptrs.size() ? s.cmd_ptrs[dt.pend] : nullptr;
          quest_n5::N5DTitlePost p;
          if (pc) {
            const auto usage = GetRenderingTargetUsage(*pc);
            p.uses_rt0 = (usage.color_attachment_mask & 1u) != 0;
            p.uses_ds = usage.depth_stencil_aspects != 0;
          }
          p.rt0 = (active.color_attachment_mask & 1u) != 0;
          p.csurf = active.color_surfaces[0] && active.color_surfaces[0] == tt.color_surfaces[0];
          p.cview = active.color_surfaces[0] && active.color_views[0] == active.color_surfaces[0]->resource.view;
          p.ds = active.depth_stencil_attachment_active;
          p.dsurf = active.depth_surface && active.depth_surface == tt.depth_surface;
          p.dview = active.depth_surface && active.depth_view == active.depth_surface->resource.view;
          p.refl = active.is_reflection == tt.is_reflection;
          p.temp = active.temporal_shader == tt.temporal_shader && active.temporal_motion == tt.temporal_motion &&
                   active.temporal_reactive == tt.temporal_reactive && active.temporal_jitter == tt.temporal_jitter;
          p.size = active.width == tt.width && active.height == tt.height &&
                   active.logical_width == tt.logical_width && active.logical_height == tt.logical_height &&
                   active.samples == tt.samples;
          quest_n5::N5DTitleResolve(dt, pc ? quest_n5::N5DTitlePostMask(p) : quest_n5::N5TwBit(quest_n5::kTwPtr));
        }
        // the block's draws the record loop drops (lo.d_drop): proven when this later call comes first, refuted
        // (drop, hard) when this call is one of them - live recorded it
        quest_n5::N5DTitleDropAt(dt, lo.d_drop, command_index);
        quest_n5::N5DTitlePassBy(dt, lo.d_title, command_index);  // (never reached its hook: an earlier `continue`)
        if (quest_n5::N5DTitleIsNext(dt, lo.d_title, command_index)) {
          // and recorded into the sampled scope: the scope's rule (scope_ok: the open scope is the carrier's and the
          // command joins it), the head's colour / depth surfaces (lo.d_tt), their own views (the twins copy the
          // surface images: as kDoRenamed), no reflection / temporal target - what V re-records it into; a command
          // failing only these open-scope conditions is pending (judged at the next hook call)
          quest_n5::N5DTitleHook h;
          h.diag = diag;
          h.ptr = command_index < s.cmd_ptrs.size() && s.cmd_ptrs[command_index] == &command;
          h.scope = scope_ok;
          h.rt0 = (active.color_attachment_mask & 1u) != 0;
          h.csurf = active.color_surfaces[0] && active.color_surfaces[0] == tt.color_surfaces[0];
          h.dsurf = active.depth_surface && active.depth_surface == tt.depth_surface;
          h.cview = active.color_surfaces[0] && active.color_views[0] == active.color_surfaces[0]->resource.view;
          h.dview = active.depth_surface && active.depth_view == active.depth_surface->resource.view;
          h.refl = active.is_reflection;
          h.temp = active.temporal_shader;
          quest_n5::N5DTitleAt(dt, lo.d_title, command_index, quest_n5::N5DTitleHookMask(h));
        }
        n5_l_head_ = quest_n5::N5DTitleNextHookD(dt, lo.d_title, lo.d_drop);
        return 0;
      }
      if (!D.run.wait) return 0;
    }
    const auto head_ok = [&] {
      return !diag && !(nd_stats_frame_ || nd_light_frame_ || nd_census_frame_ || g_nd_r3.old_path || bulb_trace_frame_ ||
                        D.lt_variant) &&
             command_index < s.cmd_ptrs.size() && s.cmd_ptrs[command_index] == &command;
    };
    const auto planned = [&](uint32_t i) {
      return i < current_frame_.size() && i < s.cmd_ptrs.size() && Id(i) == s.cmd_ptrs[i];
    };
    if (!vcall && command_index != D.run.skip.head) {
      // (the head was passed by: missed - nothing armed, nothing skipped)
      quest_n5::N5DRunAtTop(D.run, D.acc, command_index, head_ok, planned, L.skip, L.skip_until);
      return 0;
    }
    const auto draw = [&]() -> uint8_t {
      if (!L.carrier || !L.carrier_seen || L.chunks.empty()) return quest_n5::kDbCarrier;
      if (!scope_ok || active.color_attachment_mask != 1u || !active.color_surfaces[0] ||
          active.color_formats[0] != VK_FORMAT_R16G16B16A16_SFLOAT || !active.depth_stencil_attachment_active ||
          !active.depth_surface || active.samples != VK_SAMPLE_COUNT_1_BIT || active.is_reflection ||
          active.temporal_shader)
        return quest_n5::kDbScope;
      if (D.b_adm != quest_n5::kDaLod0) return quest_n5::kDbAdm;  // (the module's explicit LOD 0: S0's admission)
      if (!D.b_stencil) return quest_n5::kDbStencil;
      // the eye the plan packed for: the image, the logical size the scissor is in, the right eye's shift
      float blk[12];
      bool right = false;
      float o[2] = {0.0f, 0.0f};
      if (quest_stereo::N5EyeRightBlock(blk) && (blk[0] != 0.0f || blk[1] != 0.0f)) {
        right = true;
        o[0] = blk[0];
        o[1] = blk[1];
      }
      if (active.width != D.b_w || active.height != D.b_h || active.logical_width != D.rt_lw ||
          active.logical_height != D.rt_lh)
        return quest_n5::kDbView;
      const uint64_t r0 = NdNowNs();
      const auto rec_cost = [&]() {  // (+ the walk end's; V's B draw is no live cost)
        if (!vcall) D.acc.AddRec(NdNowNs() - r0 + D.b_walk_ns);
      };
      const quest_n5::N5DPlan* bp = &D.plan;
      if (right != D.b_right || o[0] != D.b_o[0] || o[1] != D.b_o[1]) {
        // the walk end planned with the previous BeginFrame's right-eye block: the plan again with this frame's
        // (n5_plan.h N5DBReplanEye: used only when it keeps every class and demotion - the role bits are built), its
        // list packed and its scissor taken here; else refused `view`
        quest_n5::N5DIn in = D.b_din;
        in.view.right = right;
        in.view.o[0] = o[0];
        in.view.o[1] = o[1];
        if (quest_n5::N5DBReplanEye(D.plan, s.plan.pairs, D.lamps, in, D.b_keys, D.b_demote, D.b_rp, D.b_dem2,
                                    D.b_ll, D.b_pair) != quest_n5::kDbOk) {
          rec_cost();
          return quest_n5::kDbView;
        }
        bp = &D.b_rp;
        D.b_bytes = 0;
        D.b_sc_ok = D.b_sc_empty = false;
        if (!D.b_rp.list.lamp.empty()) {
          // the scissor reference: the first listed pair (the rule kept every listed pair's key equal)
          const uint32_t k0 = D.b_rp.ll_pair[D.b_rp.list.lamp[0]];
          const NativeCommand* ref_con =
              k0 < s.plan.pairs.size() && s.plan.pairs[k0].contrib < s.cmd_ptrs.size()
                  ? s.cmd_ptrs[s.plan.pairs[k0].contrib]
                  : nullptr;
          const uint8_t sc_why = ref_con ? quest_n5::N5DBScissorWhy(D.b_rp.list, D.b_w, D.b_h, D.rt_lw, D.rt_lh,
                                                                    ref_con->fixed_function_state.scissor, D.b_sc)
                                         : quest_n5::kDbsBad;
          if (sc_why == quest_n5::kDbsEmpty) {
            D.b_sc_empty = true;
          } else {
            D.words.resize(quest_n5::kN5DListWords);
            quest_n5::N5PackListV2(D.b_rp.list, in.list, D.b_rp.ll, D.words.data());
            if (REXCVAR_GET(gta4_quest_n5d_discard)) D.words[23] |= quest_n5::kN5DFlagDiscard;
            D.b_bytes = D.b_rp.list.bytes;
            D.b_sc_ok = sc_why == quest_n5::kDbsOk;
          }
        }
        if (!vcall) ++D.acc.b_replan;
      }
      const N5State::LChunk& ch = L.chunks[0];
      if (vcall) {
        // V: the sample's B lamps for the whole-lamp term (the listed lamps in list order, their RGB support -
        // N5StPairRects' support rect; no mesh facts: the support holds the title's light too, the PS gate) and the
        // view the list was packed for (the eye shift); the readback's lamp count is the list's (wl of = min(n, 128))
        lo.st_pairs.clear();
        lo.lamps = D.b_bytes ? uint32_t(bp->list.lamp.size()) : 0u;
        for (uint32_t pos = 0; pos < lo.lamps; ++pos) {
          const uint32_t k = bp->ll_pair[bp->list.lamp[pos]];
          quest_n5::N5StPair d;
          d.pos = pos;
          d.pair = k;
          if (k < s.plan.pairs.size()) {
            d.mark = s.plan.pairs[k].mark;
            d.contrib = s.plan.pairs[k].contrib;
            d.family = s.plan.pairs[k].family;
          }
          if (k < D.lamps.size() && D.lamps[k].regs) {
            d.src = D.lamps[k].src;
            d.src_ok = true;
          }
          lo.st_pairs.push_back(d);
        }
        lo.st_view = D.b_din.view;
        lo.st_view.right = right;
        lo.st_view.o[0] = o[0];
        lo.st_view.o[1] = o[1];
        lo.reads_s5 = D.b_bytes && (D.words[23] & quest_n5::kN5FlagNeedS5) != 0;
        // the list's class and coverage as packed (the damage below edits it; on an R8 sample this runs for ALT0's
        // clean draw and again for ALT's, before its damage: the same words both times). counted over the px B can draw
        // (n5_list.h N5DXlReach): the draw's own effective scissor (ch.scissor on `active`, as the full-screen draw
        // below sets it) cut to both eye windows; no scissor (b_sc_ok false): none
        lo.d_reach = quest_n5::N5PxRect{};
        if (D.b_bytes && D.b_sc_ok) {
          float xl_ro[4] = {}, xl_win[2][4] = {{0, 0, 1, 1}, {0, 0, 1, 1}};
          const bool xl_windows = quest_stereo::NdEyeClipInfo(xl_ro, xl_win[0], xl_win[1]);
          lo.d_reach = quest_n5::N5DXlReach(
              quest_n5::N5EffectiveScissor(ch.scissor, active.logical_width, active.logical_height, active.width,
                                           active.height),
              xl_windows ? xl_win[0] : nullptr, xl_windows ? xl_win[1] : nullptr, D.b_w, D.b_h);
        }
        lo.d_xl = D.b_bytes && D.words.size() >= quest_n5::kN5DListWords
                      ? quest_n5::N5DXlCoverOf(D.words.data(), D.b_w, D.b_h, uint32_t(bp->list.victims.size()),
                                               lo.d_reach)
                      : quest_n5::N5DXlCov{};
        lo.dmg = 0;
        lo.d_quads = 0;
        lo.d_ex = 0;
        lo.d_c2fb = false;
        lo.d_c2pos = UINT32_MAX;
        lo.d_c2iso = false;
        lo.d_c2nb = 0;
        lo.d_c2clear = 0;
      }
      // (BAKE pilot, quest/bake/bake_draw.inc) baked pairs in the plan (FAR-baked: off the list, the field draw lights
      // them after B). Not on V (the oracle compares B alone: the bake is outside its term). Without a listed lamp
      // (b_bytes 0: every non-baked FAR lamp off the image, or none) the frame is BAKE-ONLY: a header-only list (the
      // head's PS c12 / c15 / c208 / c209 - the field draw's block reads them), the carrier re-recorded for its state
      // only (its draw suppressed, as under the tile quads), then the field draw
      const bool bake = !vcall && bp->n_baked > 0;
      if (bake) ++D.acc.bk_gate_frames;
      bool bake_only = false;
      if (!D.b_bytes && bake) {
        bake_only = true;
        if (D.words.size() < quest_n5::kN5DListWords) D.words.resize(quest_n5::kN5DListWords);
        std::fill_n(D.words.begin(), kBakeOnlyWords, 0u);
        std::memcpy(D.words.data() + 0, D.b_din.list.ps_c12, 16);
        std::memcpy(D.words.data() + 4, D.b_din.list.ps_c15, 16);
        std::memcpy(D.words.data() + 8, D.b_din.list.ps_c208, 16);
        std::memcpy(D.words.data() + 12, D.b_din.list.ps_c209, 16);
        ++D.acc.bk_only;
      }
      if (!D.b_bytes && !bake_only) {
        // no listed lamp (every FAR lamp off the image, or none), or the listed tiles outside the window
        // scissor: nothing drawn, the FAR pairs skipped (exact). V: nothing drawn into the twins either
        if (vcall) return quest_n5::kDbOk;
        if (ch.count) N5StampSkipped(0, active, submitted_frame);
        ++D.acc.b_empty;
        if (D.b_sc_empty) ++D.acc.b_sc_empty;
        rec_cost();
        return quest_n5::kDbOk;
      }
      if (!bake_only && !D.b_sc_ok) {
        rec_cost();
        return quest_n5::kDbSc;
      }
      if (!bake_only && (D.words.size() * 4u < D.b_bytes || D.b_bytes > quest_n5::kN5DListBytes)) {
        rec_cost();
        return quest_n5::kDbList;
      }
      // (n5res) the list's layout class consistent (version, grid within its class, pool within its capacity)
      if (!bake_only && quest_n5::N5DModuleGate(L.d_module_xl, D.words.data()) == 1) {
        rec_cost();
        return quest_n5::kDbList;
      }
      const bool list_xl = !bake_only && quest_n5::N5DWordsXl(D.words.data());
      // V: the control's damage of the list (n5_list.h N5DOracleDamage: c1 / c2 / c3 / c8 / c10 edit the list,
      // c4..c7 / c9 the header's control word), after the eye re-plan, before the tile quads are taken. not on V's
      // undamaged draw into ALT0 (d_vclean: it runs first, so the list is still as packed - its header's control
      // word too; the damaged draw into ALT then edits it as before)
      if (vcall && !lo.d_vclean) {
        // c2: the biggest lamp with >= kN5DC2MinExcl px exclusive against the other B lamps' rects - the px the
        // whole-lamp term counts as that lamp's alone (n5_plan.h N5DExclusivePx on the term's own rects, the smaller
        // eye) - so the term can decide its whole loss on each eye; no title-avoid rule is needed (T holds the title
        // pairs' light on both sides of the compare). The GPU pre-screen calls N5DOracleDamage with the same scores
        // (n5d_gpu_equiv.cpp)
        // and first the biggest lamp ISOLATED in every eye (n5_plan.h N5DIsolatedLamps: its rect all its own - the
        // compare's lamp words at its position then measure its whole light: kd=, n5_list.h N5DNoReachOf)
        std::vector<uint64_t> excl;
        std::vector<uint8_t> iso;
        if (lo.control == quest_n5::kCtlDropBig) {
          const quest_n5::N5DExclusiveEyes ee = quest_n5::N5DExclusivePxEyes(lo.st_pairs, lo.st_view, lo.w, lo.h);
          excl = quest_n5::N5DExclusiveMin(ee);
          iso = quest_n5::N5DIsolatedLamps(ee, quest_n5::kN5DC2MinExcl);
        }
        const bool ex_ok = !excl.empty() && excl.size() >= std::min(D.words[18], quest_n5::kN5DMaxLamps) &&
                           iso.size() == excl.size();
        // and with it every lamp that could light its rect (n5_plan.h N5DC2Neighbours): the compare's probe on
        // that rect then measures exactly the light c2 took (kd=)
        std::vector<uint8_t> also;
        if (lo.control == quest_n5::kCtlDropBig && ex_ok) {
          const uint32_t pick = quest_n5::N5DC2Pick(D.words.data(), excl.data(), iso.data());
          if (pick != UINT32_MAX) also = quest_n5::N5DC2Neighbours(lo.st_pairs, lo.st_view, lo.w, lo.h, pick);
        }
        uint32_t c2_pos = UINT32_MAX;
        // ONE condition: the neighbours go with the lamp (the damage's c2_also) exactly when the probe is armed on its
        // rect (d_c2pos) - before, the probe tested also.empty() alone
        const uint8_t* also_p = also.size() == excl.size() && !also.empty() ? also.data() : nullptr;
        if (lo.control == quest_n5::kCtlTileHole && lo.neg_xl) {
          // c3's XL variant (gta4_quest_n5_neg_xl): the reached tiles >= 2116 / of the last column and row emptied
          // instead of the 3 x 3 holes (n5_list.h N5DXlHoleDamage; a v2 list: 0, VACUOUS). The header's control
          // word as N5DOracleDamage sets it for c3 (a packer control: 0)
          D.words[22] = quest_n5::N5ShaderControl(lo.control);
          lo.dmg = quest_n5::N5DXlHoleDamage(D.words.data(), lo.neg_xl, D.b_w, D.b_h, lo.d_reach);
          lo.d_xl.hole = lo.neg_xl;
        } else {
          lo.dmg = quest_n5::N5DOracleDamage(D.words.data(), lo.control, ex_ok ? excl.data() : nullptr, &lo.d_c2fb,
                                             &c2_pos, ex_ok ? iso.data() : nullptr, &lo.d_c2iso, also_p, &lo.d_c2nb);
        }
        lo.d_ex = ex_ok && c2_pos < excl.size() ? excl[c2_pos] : 0u;
        lo.d_c2pos = also_p ? c2_pos : UINT32_MAX;  // (the probe only where the neighbours went too)
        // the eyes whose rect of that lamp is known (an image-wide / unknown one is the term's empty rect: the probe
        // there counts nothing - no proof; an off-image rect is a proof: the lamp lights nothing on that eye)
        lo.d_c2clear = 0;
        if (lo.d_c2pos < lo.st_pairs.size())
          for (uint32_t eye = 0; eye < (lo.st_view.right ? 2u : 1u); ++eye) {
            uint32_t rlo = 0, rhi = 0;
            quest_n5::N5StPairPxRect(lo.st_pairs[lo.d_c2pos], lo.st_view, eye, lo.w, lo.h, rlo, rhi);
            if (!quest_n5::N5LampRectIsImage(rlo, rhi, lo.w, lo.h)) lo.d_c2clear |= uint8_t(1u << eye);
          }
      }
      // (BAKE pilot) bake-only: no B shading at all (no quads either; the carrier's draw suppressed below)
      const bool quads = D.b_quads != 0 && !bake_only;
      const bool state_only = quads || bake_only;
      if (!L.d_module_tried) {
        L.d_module_tried = true;
        auto* vp = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
        const ui::vulkan::VulkanDevice* vd = vp ? vp->vulkan_device() : nullptr;
        // the bdiag 2 build (kN5LampsDDiagFsSpv: its discard-after-shading test) only in a process whose first B draw
        // runs bdiag 2; the shipped module (kN5LampsDFsSpv) is main's S2 module, byte for byte
        L.d_module_diag = D.b_diag == 2;
        const uint32_t* code = L.d_module_diag ? ::quest_nd::kN5LampsDDiagFsSpv : ::quest_nd::kN5LampsDFsSpv;
        size_t bytes =
            L.d_module_diag ? sizeof(::quest_nd::kN5LampsDDiagFsSpv) : sizeof(::quest_nd::kN5LampsDFsSpv);
        // (n5res) the XL build when the process's first B list is XL (gta4_quest_n5d_xl 1 at a large eye)
        L.d_module_xl = list_xl;
        if (list_xl) code = N5DXlSpv(L.d_module_diag ? 1u : 0u, &bytes);
        if (vd && code && ::quest_nd::kN5ShadersSpvValid)
          L.d_module = ui::vulkan::util::CreateShaderModule(vd, code, bytes);
        NfgLog(fmt::format("n5 d-module{}{}: {} ({} words)", L.d_module_diag ? " (bdiag 2 build)" : "",
                           L.d_module_xl ? " (xl build)" : "", L.d_module ? "created" : "FAILED", bytes / 4));
      }
      // the full-screen B draw shades with d_module: its build must be the frame's arm (the module and its pipeline are
      // made once per process; the tile quads carry their own fragment builds - their carrier only binds)
      if (!L.d_module || (!state_only && L.d_module_diag != (D.b_diag == 2))) {
        rec_cost();
        return quest_n5::kDbModule;
      }
      // (n5res) the full-screen draw shades with d_module: its layout class must be the list's
      if (!state_only && L.d_module_xl != list_xl) {
        if (list_xl) ++D.acc.xl_mod_refuse;
        rec_cost();
        return quest_n5::kDbModule;
      }
      // (n5res, step 1) the tile quads' fragment builds read the v2 layout only: an XL list refuses them (the frame
      // stays title; the full-screen form, gta4_quest_n5d_quads 0, draws it)
      if (quads && list_xl) {
        ++D.acc.xl_quad_refuse;
        rec_cost();
        return quest_n5::kDbQuad;
      }
      NativeRenderingTarget t = active;
      t.color_write_mask = 0x7u;  // (alpha policy (a): RGB only - the pipeline key's colour mask)
      const quest_n5::N5PxRect eff_sc =
          quest_n5::N5EffectiveScissor(ch.scissor, t.logical_width, t.logical_height, t.width, t.height);
      // (S3) the tile quads (D.b_quads, gta4_quest_n5d_quads 1): everything that can refuse them is checked here,
      // before anything is recorded (a refusal records nothing: the frame stays title) - the nd layout, the carrier's
      // vs0 (the analytic ray is vs0's map: its VS c12..c14 / c208..c209 and its effective viewport, nd_raymap.h
      // NdSunMapsVs0), the quads of the list's non-empty tiles within the B scissor (taken BEFORE a bdiag 1 empties the
      // list), the quad block in the arena, the pipeline and this slot's set
      // the quads bind set 2 through nd_pipeline_layout_, whose set 0 is the INDEXED backend's
      // layout: the backend is checked every draw (ActivateCachedDescriptorFallback can switch to the cached one at run
      // time without destroying the nd layout; the carrier would then bind sets 0..1 through cached_pipeline_layout_);
      // the quads' scissor = the B scissor cut to the px the carrier covers (N5DCarrierCoverOf)
      const auto* vpq = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
      const ui::vulkan::VulkanDevice* vdq = vpq ? vpq->vulkan_device() : nullptr;
      uint32_t nq = 0;
      quest_n5::N5DQuadRay qray;
      quest_n5::N5PxRect qsc_rect = eff_sc;
      bool qcut = false, qtie = false;
      if (quads) {
        const NativeCommand& car = *L.carrier;
        const NativeShader* cvs = car.pipeline_state ? car.pipeline_state->vertex_shader_resource : nullptr;
        float c12_14[12], c208_209[8];
        bool ok = vdq && nd_pipeline_layout_ && nd_ubo_set_layout_ &&
                  native_descriptor_backend_ == NativeDescriptorBackend::kIndexed && ::quest_nd::kN5ShadersSpvValid &&
                  cvs && ::quest_nd::NdSunVsSupported(cvs->hash) && N5Registers(car, false, 12, 3, c12_14) &&
                  N5Registers(car, false, 208, 2, c208_209);
        if (ok) {
          const NativeFixedFunctionState& cf = car.fixed_function_state;
          const std::array<float, 6> rv = {
              std::bit_cast<float>(cf.viewport_bits[0]), std::bit_cast<float>(cf.viewport_bits[1]),
              std::bit_cast<float>(cf.viewport_bits[2]), std::bit_cast<float>(cf.viewport_bits[3]),
              std::bit_cast<float>(cf.viewport_bits[4]), std::bit_cast<float>(cf.viewport_bits[5])};
          const float vsx = t.logical_width ? float(t.width) / float(t.logical_width) : 1.0f;
          const float vsy = t.logical_height ? float(t.height) / float(t.logical_height) : 1.0f;
          const NativeViewportSelection sel = SelectNativeViewport(rv, vsx, vsy, t.width, t.height, vdq->properties());
          const float vk[4] = {sel.viewport.x, sel.viewport.y, sel.viewport.width, sel.viewport.height};
          const ::quest_nd::NdScreenXform x =
              ::quest_nd::NdMakeScreenXform(vk, t.logical_width, t.logical_height, ::quest_nd::kNdConvDefault);
          float uv_map[4];
          ::quest_nd::NdRayMap rm{};
          ok = !sel.empty && ::quest_nd::NdSunMapsVs0(c12_14, c208_209, x, uv_map, &rm);
          if (ok) {
            std::memcpy(qray.ray0, rm.ray0, 16);
            std::memcpy(qray.ray_x, rm.ray_x, 16);
            std::memcpy(qray.ray_y, rm.ray_y, 16);
            std::memcpy(qray.ndc_map, rm.ndc_map, 16);
            // the px vs0's primitive covers under this viewport (premises [A]: a in [0, 1]^2, the top-left tie rule;
            // an ambiguous edge refuses); the quads' scissor is the B scissor within it, so the quads shade exactly
            // the listed tiles' px that S2 shades (the other px S2 adds nothing)
            if (!L.q_subpx_bits) {
              VkPhysicalDeviceProperties pp{};
              vdq->vulkan_instance()->functions().vkGetPhysicalDeviceProperties(vdq->physical_device(), &pp);
              L.q_subpx_bits = std::clamp<uint32_t>(pp.limits.subPixelPrecisionBits, 1u, 16u);
            }
            const quest_n5::N5DCarrierCover cv =
                quest_n5::N5DCarrierCoverOf(vk, x.hx, x.hy, t.width, t.height, L.q_subpx_bits);
            ok = cv.ok;
            if (ok) {
              qsc_rect = quest_n5::N5PxIntersect(eff_sc, cv.rect);
              qcut = qsc_rect.x0 != eff_sc.x0 || qsc_rect.y0 != eff_sc.y0 || qsc_rect.x1 != eff_sc.x1 ||
                     qsc_rect.y1 != eff_sc.y1;
              qtie = quest_n5::N5DCoverTieIn(cv, eff_sc);
            }
          }
        }
        if (!ok) {
          rec_cost();
          return quest_n5::kDbQuad;
        }
        nq = qsc_rect.Empty() ? 0u : quest_n5::N5DQuadTiles(D.words.data(), t.width, t.height, qsc_rect, L.q_tiles);
        if (!nq) {
          // no non-empty tile inside the quads' scissor: the S2 draw would write nothing there either - an empty chunk
          // (the FAR pairs skipped, nothing drawn; exact). V: nothing drawn into the twins either
          if (bake) {  // (BAKE pilot: no quad to carry the field draw)
            ++D.acc.bk_refuse[1];
            rec_cost();
            return quest_n5::kDbBake;
          }
          if (vcall) return quest_n5::kDbOk;
          if (ch.count) N5StampSkipped(0, active, submitted_frame);
          ++D.acc.b_empty;
          rec_cost();
          return quest_n5::kDbOk;
        }
      }
      // (S3) the diagnostic arm (D.b_diag, gta4_quest_n5d_bdiag): 1 the list emptied, 2 the output discarded after
      // shading (n5_list.h N5DBDiagApply; the picture is wrong - a cost measurement against live B)
      if (D.b_diag && !bake_only) quest_n5::N5DBDiagApply(D.words.data(), D.b_diag);
      // the list into the slot's frame arena (the used part written, the 64 KiB range reserved: the room is L's - 17 x
      // (32 KiB + a shared block), EnsureFrameConstantArenaCapacity - the member n5_bits_ carries kN5L under live B,
      // n5_cvars.inc N5Latch)
      NativeUploadAllocation alloc;
      if (active_frame_slot_ >= frame_constant_arenas_.size()) {
        rec_cost();
        return quest_n5::kDbAlloc;
      }
      const uint64_t id = kN5ListIdentityTag | (++L.identity & 0x0000FFFFFFFFFFFFull);
      const uint32_t* cxupload=D.words.data();
      const bool cxtrial=(!vcall && s.cxw.mode==2 && !s.cxstop) ||
                         (vcall && lo.cxmode==1 && !lo.d_vclean && lo.control==quest_n5::kCtlNone);
      cxcone::Stats cxcounts{};
      if(cxtrial) {
        // Right-eye replan and fixed state have already been checked. No change to either set of role bits.
        auto cv=D.b_din.view;
        cv.right=right;cv.o[0]=o[0];cv.o[1]=o[1];
        const uint64_t startcx=NdNowNs();
        if(!bake_only && !bake && !quads && !list_xl && !D.b_diag && !state_only && !bp->n_baked &&
           L.carrier->pipeline_state && L.carrier->temporal_composite_mode!=1 &&
           cxcone::ZeroOutput(NativeColorOutput(L.carrier->pipeline_state->render_targets[0].address)) &&
           right && blk[4]==blk[8] && cxcone::Safe(blk[4],.25f) && blk[4]!=0.f &&
           cxcone::Filter(*bp,cv,D.words.data(),D.b_bytes,s.cxpacked,cxcounts)) {
          cxupload=s.cxpacked.data();
        } else if(!cxcounts.refs && !cxcounts.bad) {
          ++s.cxw.skipped;
        }
        s.cxw.Count(cxcounts,NdNowNs()-startcx);
      }
      const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(cxupload),
                                           bake_only ? kBakeOnlyWords * 4u : D.b_bytes);
      if (!GetOrCreateFrameConstantBuffer(NativeConstantBufferKind::kPixel, id, bytes, false, alloc,
                                          quest_n5::kN5DListBytes, false)) {
        rec_cost();
        return quest_n5::kDbAlloc;
      }
      {
        const NativeFrameConstantArena& arena = frame_constant_arenas_[active_frame_slot_];
        if (alloc.buffer != arena.storage.buffer || alloc.offset + quest_n5::kN5DListBytes > arena.storage.capacity ||
            (L.min_ubo_align && alloc.offset % L.min_ubo_align != 0)) {
          rec_cost();
          return quest_n5::kDbAlloc;
        }
      }
      // (S3) the quads' own objects (nothing recorded yet): the quad block in the arena (the ray map, the tiles), the
      // pipeline on nd_pipeline_layout_ for this scope's formats, this slot's set on nd_ubo_set_layout_
      NativeUploadAllocation qalloc;
      VkDescriptorSet qset = VK_NULL_HANDLE;
      VkPipeline q_pipe = VK_NULL_HANDLE;
      if (quads) {
        const auto refuse_q = [&]() {
          rec_cost();
          return quest_n5::kDbQuad;
        };
        L.q_words.resize(quest_n5::kN5DQuadWords);
        quest_n5::N5DPackQuads(qray, t.width, t.height, D.words[19], L.q_tiles, L.q_words.data());
        const uint64_t qid = kN5ListIdentityTag | (++L.identity & 0x0000FFFFFFFFFFFFull);
        const std::span<const uint8_t> qbytes(reinterpret_cast<const uint8_t*>(L.q_words.data()),
                                              quest_n5::kN5DQuadBytes);
        if (!GetOrCreateFrameConstantBuffer(NativeConstantBufferKind::kPixel, qid, qbytes, false, qalloc,
                                            quest_n5::kN5DQuadBytes, false))
          return refuse_q();
        const NativeFrameConstantArena& arena = frame_constant_arenas_[active_frame_slot_];
        if (qalloc.buffer != arena.storage.buffer ||
            qalloc.offset + quest_n5::kN5DQuadBytes > arena.storage.capacity ||
            (L.min_ubo_align && qalloc.offset % L.min_ubo_align != 0))
          return refuse_q();
        const auto& dfn = vdq->functions();
        const VkDevice device = vdq->device();
        // the modules and the pipeline (synchronous on the recorder thread: the first quads frame - and the first bdiag 2
        // quads frame - hitches once; one pipeline per depth / stencil format x fragment build in a small cache, a
        // failed one stays failed - that pair refuses `quad`; a full cache refuses `quad` without compiling)
        if (!L.q_modules_tried) {
          L.q_modules_tried = true;
          L.q_vs = ui::vulkan::util::CreateShaderModule(vdq, ::quest_nd::kN5LampsDQVsSpv,
                                                        sizeof(::quest_nd::kN5LampsDQVsSpv));
          L.q_fs = ui::vulkan::util::CreateShaderModule(vdq, ::quest_nd::kN5LampsDQFsSpv,
                                                        sizeof(::quest_nd::kN5LampsDQFsSpv));
          NfgLog(fmt::format("n5 d-quads modules: vs {} ({} words), fs {} ({} words)", L.q_vs ? "created" : "FAILED",
                             sizeof(::quest_nd::kN5LampsDQVsSpv) / 4, L.q_fs ? "created" : "FAILED",
                             sizeof(::quest_nd::kN5LampsDQFsSpv) / 4));
        }
        // bdiag 2: the fragment build with the discard-after-shading test (the shipped quad FS has none)
        const bool qdiag = D.b_diag == 2;
        if (qdiag && !L.q_diag_tried) {
          L.q_diag_tried = true;
          L.q_fs_diag = ui::vulkan::util::CreateShaderModule(vdq, ::quest_nd::kN5LampsDQDiagFsSpv,
                                                             sizeof(::quest_nd::kN5LampsDQDiagFsSpv));
          NfgLog(fmt::format("n5 d-quads bdiag 2 fs: {} ({} words)", L.q_fs_diag ? "created" : "FAILED",
                             sizeof(::quest_nd::kN5LampsDQDiagFsSpv) / 4));
        }
        const VkShaderModule qfs = qdiag ? L.q_fs_diag : L.q_fs;
        if (!L.q_vs || !qfs) return refuse_q();
        N5State::LState::QPipe* qp = nullptr;
        for (N5State::LState::QPipe& e : L.q_pipes)
          if (e.used && e.ds == t.depth_format && e.diag == qdiag) qp = &e;
        if (!qp) {
          for (N5State::LState::QPipe& e : L.q_pipes)
            if (!e.used && !qp) qp = &e;
          if (!qp) return refuse_q();  // (the cache is full: no compile on a live frame)
          *qp = N5State::LState::QPipe{};
          qp->used = true;
          qp->ds = t.depth_format;
          qp->diag = qdiag;
        }
        if (!qp->pipe && !qp->failed) {
          // B's state as N5Pipeline gives the carrier (no depth test / write, the sun's stencil EQUAL 1 / mask 1 / write
          // 0 / KEEP, ONE / ONE ADD, RGB, cull none), the draw layouts' 7 dynamic states, dynamic rendering with the HDR
          // scope's formats (one RGBA16F colour, the depth / stencil format, 1 sample)
          VkPipelineShaderStageCreateInfo st[2]{};
          for (int i = 0; i < 2; ++i) {
            st[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            st[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
            st[i].module = i ? qfs : L.q_vs;
            st[i].pName = "main";
          }
          VkPipelineVertexInputStateCreateInfo vi{};
          vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
          VkPipelineInputAssemblyStateCreateInfo ia{};
          ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
          ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
          VkPipelineViewportStateCreateInfo vps{};
          vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
          vps.viewportCount = vps.scissorCount = 1;
          VkPipelineRasterizationStateCreateInfo rs{};
          rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
          rs.polygonMode = VK_POLYGON_MODE_FILL;
          rs.cullMode = VK_CULL_MODE_NONE;
          rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
          rs.lineWidth = 1.0f;
          VkPipelineMultisampleStateCreateInfo ms{};
          ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
          ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
          VkPipelineDepthStencilStateCreateInfo ds{};
          ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
          ds.stencilTestEnable = VK_TRUE;
          ds.front = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_EQUAL, 1u, 0u, 1u};
          ds.back = ds.front;
          VkPipelineColorBlendAttachmentState cba{};
          cba.blendEnable = VK_TRUE;
          cba.srcColorBlendFactor = cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
          cba.srcAlphaBlendFactor = cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
          cba.colorBlendOp = cba.alphaBlendOp = VK_BLEND_OP_ADD;
          cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
          VkPipelineColorBlendStateCreateInfo cb{};
          cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
          cb.attachmentCount = 1;
          cb.pAttachments = &cba;
          const std::array<VkDynamicState, 7> dyn = {
              VK_DYNAMIC_STATE_VIEWPORT,           VK_DYNAMIC_STATE_SCISSOR,           VK_DYNAMIC_STATE_DEPTH_BIAS,
              VK_DYNAMIC_STATE_STENCIL_REFERENCE,  VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
              VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_BLEND_CONSTANTS};
          VkPipelineDynamicStateCreateInfo dy{};
          dy.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
          dy.dynamicStateCount = uint32_t(dyn.size());
          dy.pDynamicStates = dyn.data();
          const VkFormat color = VK_FORMAT_R16G16B16A16_SFLOAT;
          VkPipelineRenderingCreateInfo ri{};
          ri.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
          ri.colorAttachmentCount = 1;
          ri.pColorAttachmentFormats = &color;
          ri.depthAttachmentFormat = ri.stencilAttachmentFormat = t.depth_format;
          VkGraphicsPipelineCreateInfo gi{};
          gi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
          gi.pNext = &ri;
          gi.stageCount = 2;
          gi.pStages = st;
          gi.pVertexInputState = &vi;
          gi.pInputAssemblyState = &ia;
          gi.pViewportState = &vps;
          gi.pRasterizationState = &rs;
          gi.pMultisampleState = &ms;
          gi.pDepthStencilState = &ds;
          gi.pColorBlendState = &cb;
          gi.pDynamicState = &dy;
          gi.layout = nd_pipeline_layout_;
          VkPipeline pipe = VK_NULL_HANDLE;
          const VkResult r = dfn.vkCreateGraphicsPipelines(device, native_pipeline_cache_, 1, &gi, nullptr, &pipe);
          if (r == VK_SUCCESS && pipe) {
            qp->pipe = pipe;
          } else {
            qp->failed = true;
            if (pipe) dfn.vkDestroyPipeline(device, pipe, nullptr);
          }
          NfgLog(fmt::format("n5 d-quads pipeline{}: {} (vk {}, depth/stencil format {})", qdiag ? " (bdiag 2)" : "",
                             qp->pipe ? "created" : "FAILED", int(r), int(t.depth_format)));
        }
        if (!qp->pipe) return refuse_q();
        q_pipe = qp->pipe;
        // this slot's set: binding 0 the quad block, 1 the list (64 KiB), 2 the shared block - all in the slot's arena
        // (dynamic offsets), rewritten when the arena's buffer changes (the slot has no work in flight then: N5BindUbo)
        const uint32_t slot = active_frame_slot_;
        if (slot >= L.q_sets.size()) return refuse_q();
        if (!L.q_pool) {
          VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 3 * uint32_t(L.q_sets.size())};
          VkDescriptorPoolCreateInfo pi{};
          pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
          pi.maxSets = uint32_t(L.q_sets.size());
          pi.poolSizeCount = 1;
          pi.pPoolSizes = &size;
          if (dfn.vkCreateDescriptorPool(device, &pi, nullptr, &L.q_pool) != VK_SUCCESS) {
            L.q_pool = VK_NULL_HANDLE;
            return refuse_q();
          }
          std::array<VkDescriptorSetLayout, NativeFrameContextRing::kSlotCount> layouts;
          layouts.fill(nd_ubo_set_layout_);
          VkDescriptorSetAllocateInfo ai{};
          ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
          ai.descriptorPool = L.q_pool;
          ai.descriptorSetCount = uint32_t(layouts.size());
          ai.pSetLayouts = layouts.data();
          if (dfn.vkAllocateDescriptorSets(device, &ai, L.q_sets.data()) != VK_SUCCESS) {
            L.q_sets.fill(VK_NULL_HANDLE);
            return refuse_q();
          }
          L.q_set_buffers.fill(VK_NULL_HANDLE);
        }
        qset = L.q_sets[slot];
        if (!qset) return refuse_q();
        if (L.q_set_buffers[slot] != arena.storage.buffer) {
          std::array<VkDescriptorBufferInfo, 3> bi{};
          bi[0] = {arena.storage.buffer, 0, quest_n5::kN5DQuadBytes};
          bi[1] = {arena.storage.buffer, 0, quest_n5::kN5DListBytes};
          bi[2] = {arena.storage.buffer, 0, sizeof(NativeSharedConstants)};
          std::array<VkWriteDescriptorSet, 3> wr{};
          for (uint32_t i = 0; i < 3; ++i) {
            wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr[i].dstSet = qset;
            wr[i].dstBinding = i;
            wr[i].descriptorCount = 1;
            wr[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
            wr[i].pBufferInfo = &bi[i];
          }
          dfn.vkUpdateDescriptorSets(device, uint32_t(wr.size()), wr.data(), 0, nullptr);
          L.q_set_buffers[slot] = arena.storage.buffer;
        }
      }
      // (BAKE pilot) the field draw's checks and objects, before anything is recorded (a refusal: `bake`, title)
#include "bake/bake_draw.inc"
      if (bake) {
        const uint32_t bwhy = bake_prepare();
        if (bwhy) {
          ++D.acc.bk_refuse[std::min<uint32_t>(bwhy - 1u, 7u)];
          rec_cost();
          return quest_n5::kDbBake;
        }
      }
      // the D module in L's module slot for this re-record only (GetOrCreatePipeline -> N5LampModule on a miss of the B
      // key: kN5LampVariant + the sun stencil, a key no L pipeline has)
      const VkShaderModule l_module = L.module;
      const bool l_tried = L.module_tried;
      L.module = L.d_module;
      L.module_tried = true;
      // (S3) with the quads the carrier is re-recorded for its STATE only - the title's set 0 / 1, the N5 set 2 (its
      // shared block's offset captured: L.q_capture), the push constants and the eye block, the B scissor, the
      // stencil - with its draw call suppressed (the debug index cap below one primitive: RecordPrimitive* issue no
      // vkCmdDraw*, as nd_c1_live.inc's O-C1); the quads are drawn right after on that state g_quest_debug_draw is
      // read by the worker too (NdpLiveFrameReason: a Present that lands inside this window loses C-1 LIVE for one
      // frame, kLfDebug); the window is the re-record alone - the validator reports the c1live-w `debug` frames of
      // the quads arms (run_validate check_n5_d_quads_debug)
      const uint32_t cap_saved = g_quest_debug_draw.index_cap;
      if (state_only) g_quest_debug_draw.index_cap = 1;
      if (quads || bake) {  // (BAKE pilot: the field draw binds the same shared block)
        L.q_capture = true;
        L.q_shared_ok = false;
      }
      const bool recorded = N5RecordCarrier(command_buffer, t, alloc, 0);
      if (state_only) g_quest_debug_draw.index_cap = cap_saved;
      if (quads || bake) L.q_capture = false;
      L.module = l_module;
      L.module_tried = l_tried;
      if (!recorded) {
        rec_cost();
        ++s.c.l_rec_failed;
        return quest_n5::kDbRec;
      }
      if (quads) {
        // the shared block the re-record bound (N5BindUbo's capture); without it nothing is drawn - the re-record's
        // binds and dynamic state stay recorded then (no draw; the draw-state cache was reset by the re-record, the
        // next title draw binds everything)
        const NativeFrameConstantArena& arena = frame_constant_arenas_[active_frame_slot_];
        if (!L.q_shared_ok || L.q_shared_off + sizeof(NativeSharedConstants) > arena.storage.capacity) {
          rec_cost();
          return quest_n5::kDbQuad;
        }
        const auto& dfn = vdq->functions();
        dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, q_pipe);
        // set 2 on the nd layout (sets 0..1 stay bound: layout-compatible, nd_af_window.inc)
        const std::array<uint32_t, 3> offsets = {uint32_t(qalloc.offset), uint32_t(alloc.offset),
                                                 uint32_t(L.q_shared_off)};
        dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, nd_pipeline_layout_,
                                    kDescriptorSetCount, 1, &qset, uint32_t(offsets.size()), offsets.data());
        // a push below 64 on this draw layout: the stereo tape's EnsureEye pushes the eye block (64..176) for this
        // layout - the left eye's now, the right eye's at its replay. Bytes 24..39 (zeros): the push range's owners are
        // 0..23 the draws' constant addresses (NativePushConstants), 24..47 the TEMPORAL draws' (TemporalPushConstants'
        // previous_* / draw_parameters - BindTemporalDraw pushes all 48 bytes before each temporal draw), 48..63
        // nd_fog's F1-edge window (re-pushed before the fog's draw; NOT touched now), 64..176 the eye block; no shader
        // reads 24..47 without its own push first. The tape keeps this nd-layout range (TrackPush) and replays it at
        // each right-eye scope start (Emit) - zeros where only a re-pushing reader looks
        const uint32_t zero[4] = {0u, 0u, 0u, 0u};
        dfn.vkCmdPushConstants(command_buffer, nd_pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                               24, sizeof(zero), zero);
        const VkViewport qvp{0.0f, 0.0f, float(t.width), float(t.height), 0.0f, 1.0f};
        dfn.vkCmdSetViewport(command_buffer, 0, 1, &qvp);
        const VkRect2D qsc{{qsc_rect.x0, qsc_rect.y0},
                           {uint32_t(qsc_rect.x1 - qsc_rect.x0), uint32_t(qsc_rect.y1 - qsc_rect.y0)}};
        dfn.vkCmdSetScissor(command_buffer, 0, 1, &qsc);
        dfn.vkCmdSetStencilCompareMask(command_buffer, VK_STENCIL_FACE_FRONT_AND_BACK, 1u);
        dfn.vkCmdSetStencilWriteMask(command_buffer, VK_STENCIL_FACE_FRONT_AND_BACK, 0u);
        dfn.vkCmdSetStencilReference(command_buffer, VK_STENCIL_FACE_FRONT_AND_BACK, 1u);
        dfn.vkCmdDraw(command_buffer, 6, nq, 0, 0);
        // the next title draw binds everything again (as after any re-record: NdDrRestoreHooks)
        native_draw_state_cache_.Reset();
        ubo_bound_layout_ = VK_NULL_HANDLE;
        if (vcall) {
          lo.d_quads = 1;  // (V drew B as tile quads; no live counter)
          return quest_n5::kDbOk;
        }
        ++D.acc.b_quads;
        D.acc.b_qinst += nq;
        D.acc.b_qtiles += uint64_t(D.words[19]) * D.words[20];
        if (qcut) ++D.acc.b_qcut;
        if (qtie) ++D.acc.b_qtie;
      }
      // (BAKE pilot) the field draw on the re-record's state, after B (B is drawn: a lost shared block loses the baked
      // lamps for this frame - counted `lost` - the frame cannot go back to the title)
      if (bake) bake_draw();
      if (!vcall) ++s.cxw.draws;
      else if(lo.cxmode) {
        if(lo.d_vclean) ++lo.cxbase;
        else {
          ++lo.cxtrial;
          lo.cxremoved=lo.cxmode==3?lo.dmg:cxcounts.drop;
          if(lo.cxmode==3 && lo.dmg) ++s.cxw.neg;
        }
      }
      if (vcall) return quest_n5::kDbOk;  // (V's full-screen B draw - no stamps, no live counters)
      if (bake_only) {
        // (BAKE pilot) no B shading: the FAR (and baked) pairs skipped, the field drawn - counted b_empty as before
        if (ch.count) N5StampSkipped(0, active, submitted_frame);
        ++D.acc.b_empty;
        if (D.b_sc_empty) ++D.acc.b_sc_empty;
        rec_cost();
        return quest_n5::kDbOk;
      }
      if (D.b_diag) {
        ++D.acc.b_diag;
        D.acc.b_dmode = std::max(D.acc.b_dmode, D.b_diag);
      }
      if (ch.count) N5StampSkipped(0, active, submitted_frame);
      rec_cost();
      ++D.acc.b_drawn;
      if (L.d_module_xl && !quads) ++D.acc.xl_drawn;
      D.acc.b_lamps += bp->list.lamp.size();
      {
        const double eye = double(t.width) * double(t.height);
        D.acc.b_sc_share += eye > 0.0 ? double(std::max(0, eff_sc.x1 - eff_sc.x0)) *
                                            double(std::max(0, eff_sc.y1 - eff_sc.y0)) / eye
                                      : 0.0;
      }
      return quest_n5::kDbOk;
    };
    if (vcall) {
      lo.d_vwhy = draw();  // (V's B draw into the twins)
      return 0;
    }
    if (!L.chunks.empty() && L.chunks[0].oracle && D.run.wait && D.run.b) [[unlikely]] {
      // O-N5's sample: the head is decided here, once - the frame is the TITLE's whatever follows (no B draw, no role
      // bit armed; counted b oracle:, out of the live gates). The checks live B's draw would make at this head
      // (head_ok, every role command's pointer, the scope, the admission, the sun stencil, the eye image), the twins'
      // premise (the open scope's colour / depth views are the surfaces' own: the seed copies the surface images), no
      // diagnostic arm, and the block's title commands (n5_plan.h N5DOracleTitleCmds: every non-role command of the
      // block a draw V can re-record). Then the twins are seeded (the caller ends the scope), the title draws the whole
      // block into the real images (REF), and V - at the first non-marker command after the tail - draws B and the
      // title commands into the twins (ALT = BEFORE + V, live B's order).
      D.run.wait = false;
      ++D.acc.b_oracle;
      const auto skip = [&](uint8_t why) -> uint32_t {
        ++D.acc.or_skip[why];
        return 0u;
      };
      if (command_index != D.run.skip.head || !head_ok()) return skip(quest_n5::kDoDiag);
      for (uint32_t i : D.run.skip.cmds)
        if (!planned(i)) return skip(quest_n5::kDoPtr);
      if (!scope_ok || active.color_attachment_mask != 1u || !active.color_surfaces[0] ||
          active.color_formats[0] != VK_FORMAT_R16G16B16A16_SFLOAT || !active.depth_stencil_attachment_active ||
          !active.depth_surface || active.samples != VK_SAMPLE_COUNT_1_BIT || active.is_reflection ||
          active.temporal_shader || !L.carrier || !L.carrier_seen)
        return skip(quest_n5::kDoScope);
      if (active.color_views[0] != active.color_surfaces[0]->resource.view ||
          active.depth_view != active.depth_surface->resource.view)
        return skip(quest_n5::kDoRenamed);
      if (D.b_adm != quest_n5::kDaLod0 || !D.b_stencil) return skip(quest_n5::kDoAdm);
      if (active.width != D.b_w || active.height != D.b_h || active.logical_width != D.rt_lw ||
          active.logical_height != D.rt_lh)
        return skip(quest_n5::kDoView);
      if (D.b_diag) return skip(quest_n5::kDoBdiag);
      uint32_t bad_i = UINT32_MAX;
      const char* bad_type = "-";
      // the record loop's draw-drop rule (n5_plan.h N5DLiveDrop; graphics_system.cpp RecordNativeFrame, `if (skip)
      // continue;` before the N5 head hook - its text pinned by run_n5_tests.sh): a draw with a pixel shader that
      // writes nothing (gta4_native_skip_invisible_draws) or whose PS matches gta4_native_skip_pixel_shaders is never
      // recorded by live - on this title frame and on live B's frames alike -, so V does not re-record it either (the
      // d-title burst: why=pass for every skip, a LEFT other-PS contribution of PS 2673E2AF61956ECD). 0 recorded, 1
      // dropped, 2 unknown: a ps9 stencil probe would substitute the draw's stencil state before the rule
      const bool d_invis_on = REXCVAR_GET(gta4_native_skip_invisible_draws);
      const bool d_ps9_probe = REXCVAR_GET(gta4_native_light_ps9_stencil_bypass) ||
                               REXCVAR_GET(gta4_native_light_ps9_stencil_probe) != "original";
      {
        const std::string& setting = REXCVAR_GET(gta4_native_skip_pixel_shaders);
        if (!lo.d_ps_parsed || setting != lo.d_ps_setting) {
          lo.d_ps_setting = setting;
          quest_n5::N5DPsSkipParse(setting, lo.d_ps_skip);
          lo.d_ps_parsed = true;
        }
      }
      const auto live_drop = [&](const NativeCommand& c) -> int {
        if (!c.pipeline_state || !c.pipeline_state->pixel_shader_resource) return 0;
        const NativeFixedFunctionState& f = c.fixed_function_state;
        const bool depth_writes = f.depth_enable && f.depth_write_enable;
        const bool stencil_writes =
            f.stencil_enable && (f.stencil_write_mask & 0xFFu) &&
            (f.stencil_fail || f.stencil_depth_fail || f.stencil_pass ||
             (f.two_sided_stencil &&
              (f.ccw_stencil_fail || f.ccw_stencil_depth_fail || f.ccw_stencil_pass)));
        bool color_writes = false;
        for (uint32_t target = 0; target < kRenderTargetCount && !color_writes; ++target) {
          if (!NativeColorWriteMaskForTarget(f.color_write_mask, target)) continue;
          const NativeBlendControlState blend = DecodeNativeBlendControl(f.blend_controls[target]);
          const bool keeps_destination = blend.source_color == 0 && blend.destination_color == 1 &&
                                         blend.color_operation == 0 && blend.source_alpha == 0 &&
                                         blend.destination_alpha == 1 && blend.alpha_operation == 0;
          color_writes = !keeps_destination;
        }
        const uint64_t ps = c.pipeline_state->pixel_shader_resource->hash;
        if (d_ps9_probe && ps == 0x23C88DA6F953E36Bull) return 2;
        return quest_n5::N5DLiveDrop(true, d_invis_on, depth_writes, stencil_writes, color_writes,
                                     quest_n5::N5DPsSkipHit(ps, lo.d_ps_skip))
                   ? 1
                   : 0;
      };
      const auto kind = [&](uint32_t i) -> int {
        if (!planned(i)) {
          bad_i = i;
          bad_type = "unplanned";
          return 2;
        }
        const NativeCommand* c = s.cmd_ptrs[i];
        // what live records in the block with no picture change: a marker (nothing drawn) and a resource release (the
        // record loop ends the scope and queues the surface release for after the frame - no px of the block changes;
        // the next draw reopens the scope as the title's)
        if (c->type == CommandType::kRenderPhaseMarker || c->type == CommandType::kReleaseResource) return 0;
        if (c->type == CommandType::kDrawPrimitive || c->type == CommandType::kDrawPrimitiveUp ||
            c->type == CommandType::kDrawIndexedPrimitive) {
          const int drop = live_drop(*c);
          if (drop == 2) {
            bad_i = i;
            bad_type = "drop-probe";
            return 2;
          }
          return drop == 1 ? 3 : 1;
        }
        bad_i = i;
        bad_type = CommandTypeName(c->type);
        return 2;
      };
      if (!quest_n5::N5DOracleTitleCmds(D.run.skip, s.cmd_ptrs.size(), kind, lo.d_title, &lo.d_drop)) {
        // the block's first command V cannot re-record as live records it: its type (capped; the census dumps hold no
        // type - 80 of 81 dumped blocks are exactly their pairs' commands)
        if (lo.d_kind_logged < 16) {
          ++lo.d_kind_logged;
          NfgLog(fmt::format("n5 l-skip f={} reason=d-title-kind cmd={} type={} block={}..{}", submitted_frame,
                             bad_i == UINT32_MAX ? -1 : int64_t(bad_i), bad_type, D.run.skip.head, D.run.skip.tail));
        }
        return skip(quest_n5::kDoTitle);
      }
      lo.d = true;
      lo.d_vcall = false;
      // the head itself, when it is a title command (a NEAR / LEFT / demoted pair's mark): checked here (head_ok above)
      quest_n5::N5DTitleBegin(lo.dt, lo.d_title, command_index);
      quest_n5::N5DTitleDropBegin(lo.dt, lo.d_drop, command_index);
      if (!lo.d_drop.empty() && lo.d_drop_logged < 8) {
        // the block's draws live never records, named (capped): command, PS hash, the rule that drops it
        ++lo.d_drop_logged;
        std::string ix;
        for (size_t k = 0; k < lo.d_drop.size() && k < 8; ++k) {
          const NativeCommand* c = s.cmd_ptrs[lo.d_drop[k]];
          const uint64_t ps = c->pipeline_state->pixel_shader_resource->hash;
          ix += fmt::format("{}{}:{:016X}:{}", k ? "," : "", lo.d_drop[k], ps,
                            quest_n5::N5DPsSkipHit(ps, lo.d_ps_skip) ? "ps" : "invis");
        }
        NfgLog(fmt::format("n5 l-drop f={} n={} block={}..{} cmds={}{}", submitted_frame, lo.d_drop.size(),
                           D.run.skip.head, D.run.skip.tail, ix, lo.d_drop.size() > 8 ? ",..." : ""));
      }
      lo.d_tt = active;
      lo.chunk = 0;
      lo.control = (s.bits & quest_n5::kN5Neg) ? s.neg : 0u;
      // the twin self-check on an oracle sample (n5_list.h N5DR8TwinArmed)
      lo.twin = lo.control == quest_n5::kCtlNone && (s.cxw.mode==1 || REXCVAR_GET(gta4_quest_n5d_twin) != 0);
      lo.cxmode=(s.cxw.mode==1||s.cxw.mode==3)?s.cxw.mode:0;
      lo.cxremoved=lo.cxbase=lo.cxtrial=0;
      lo.d_xl = quest_n5::N5DXlCov{};  // (set by V's draw())
      lo.d_reach = quest_n5::N5PxRect{};
      // c3's XL variant: read once per sample, only for c3 (any other control / none: 0, nothing changes)
      lo.neg_xl = lo.control == quest_n5::kCtlTileHole ? (REXCVAR_GET(gta4_quest_n5_neg_xl) & 3u) : 0u;
      lo.dmg = 0;
      lo.d_quads = 0;
      lo.d_ttrec = 0;
      lo.d_ex = 0;
      lo.d_c2fb = false;
      lo.d_c2pos = UINT32_MAX;
      lo.d_c2iso = false;
      lo.d_c2nb = 0;
      lo.d_c2clear = 0;
      lo.lamps = 0;
      lo.st_pairs.clear();
      lo.mat = !n2_ || !(n2_bits_ & quest_n2::kN2Mat) ? uint8_t(0)
               : n2_->mat_d.rename && n2_->installed && !n2_->audit_fallback ? uint8_t(1)
                                                                             : uint8_t(2);
      lo.reads_s5 = true;
      lo.list.clear();  // (v1's packed words: none - V draws D's list v2; the l-cover / l-stencil lines are L's)
      lo.target = active;
      lo.target.color_write_mask = 0x7u;  // (alpha policy (a): RGB only - B's pipeline key)
      lo.color = active.color_surfaces[0];
      lo.depth = active.depth_surface;
      lo.w = lo.color->width;
      lo.h = lo.color->height;
      lo.v_after = D.run.skip.tail;
      N5StageFactsOf(lo.ct_stage, native_descriptor_pages_, L.carrier, s.plan.carrier, active.depth_surface);
      lo.ct_scissor = L.chunks[0].scissor;
      lo.st_scissor = L.chunks[0].scissor;
      lo.st_range = {D.run.skip.head, D.run.skip.tail};
      lo.st_other = 0;
      lo.seeded = false;
      lo.armed_v = true;
      ++D.acc.or_armed;
      n5_l_due_ = command_index + 1;
      n5_l_head_ = quest_n5::N5DTitleNextHookD(lo.dt, lo.d_title, lo.d_drop);
      return quest_n5::kN5AtEndScope | quest_n5::kN5AtSeed;
    }
    if (quest_n5::N5DRunAtHead(D.run, D.acc, command_index, head_ok, planned, draw, L.skip, L.skip_until) !=
        quest_n5::kDtArmed)
      return 0;
    // the head mark itself (a FAR pair's: its bit set), then the loop top from the next command on
    const int sk = quest_n5::N5SkipAt(command_index, L.skip_until, L.skip, [&] {
      return command_index < s.cmd_ptrs.size() && s.cmd_ptrs[command_index] == &command;
    });
    quest_n5::N5DRunAfter(D.run, D.acc, command_index, sk);
    if (command_index < L.skip_until) n5_l_due_ = command_index + 1;
    return sk == 1 ? quest_n5::kN5AtSkip : 0u;
  }
  while (L.next < L.chunks.size() && L.chunks[L.next].head < command_index) {
    ++s.c.l_missed;  // (a head the loop never handed over: its chunk stays title)
    // its lamps were counted native by the plan + record time: a head refusal like the others
    s.c.hwhy[quest_n5::kWhyFrame] += L.chunks[L.next].count;
    s.c.l_title += L.chunks[L.next].count;
    ++L.next;
  }
  if (L.next >= L.chunks.size() || L.chunks[L.next].head != command_index) {
    n5_l_head_ = L.next < L.chunks.size() ? L.chunks[L.next].head : SIZE_MAX;
    return 0;
  }
  const size_t index = L.next++;
  n5_l_head_ = L.next < L.chunks.size() ? L.chunks[L.next].head : SIZE_MAX;
  const N5State::LChunk& ch = L.chunks[index];
  const auto refuse = [&](uint8_t why) -> uint32_t {
    // head refusals in hwhy[]: these lamps were counted native by the plan + record time (why[] untouched)
    if (why < quest_n5::kWhyCount) s.c.hwhy[why] += ch.count;
    s.c.l_title += ch.count;
    return 0;
  };
  if (diag || &command != s.cmd_ptrs[ch.head] || nd_stats_frame_ || nd_light_frame_ || nd_census_frame_)
    return refuse(quest_n5::kWhyFrame);
  // every command the chunk will skip is the very command the plan indexed - checked BEFORE the N5 draw is recorded
  // (a later mismatch at the loop top would draw that lamp twice)
  for (size_t i = ch.head; i <= ch.tail; ++i)
    if (i >= current_frame_.size() || i >= s.cmd_ptrs.size() || Id(i) != s.cmd_ptrs[i]) {
      ++s.c.l_range_mismatch;
      return refuse(quest_n5::kWhyFrame);
    }
  if (!L.carrier || !L.carrier_seen) return refuse(quest_n5::kWhyCarrier);
  if (L.v_at == command_index) {
    // O-N5's V ended the scope at this very command (the chunk right after the sample): title, counted apart from
    // why[scope]
    ++s.c.l_or_adjacent;
    s.c.l_title += ch.count;
    return 0;
  }
  if (!scope_ok || active.color_attachment_mask != 1u || !active.color_surfaces[0] ||
      active.color_formats[0] != VK_FORMAT_R16G16B16A16_SFLOAT || !active.depth_stencil_attachment_active ||
      !active.depth_surface || active.samples != VK_SAMPLE_COUNT_1_BIT || active.is_reflection)
    return refuse(quest_n5::kWhyScope);
  if (active.temporal_shader) {
    // (BindCommonDrawState's temporal path never calls BindUboConstantBanks - no N5 set)
    ++s.c.l_temporal;
    return refuse(quest_n5::kWhyScope);
  }
  // the HDR scope may take the rate map (VRS 4 / vrs_mode != 0, the shipped vrs_mode 1): the N5 draw is coarse-shaded
  // through the same map and combiner as the title lamps (REPLACE: neither pipeline is a coverage one), equal per
  // coarse fragment but at the lamp volumes' silhouettes (D-VRS); counted, not refused. O-N5 does not sample there
  // (N5LBuildChunks / N5OracleV): its twin scope carries no rate attachment.
  const bool foveated = quest_stereo::NdDepthScopesMayFoveate();
  // the carrier's viewport depth mapping is no refusal any more (the rule refused every chunk on the
  // device: depth_range == chunks, why[raster] == rec_checked); the N5 draw has no depth test at all (the module's
  // depth == 0 exit culls the sky). One-shot: the carrier, with the diagnostic zero_depth.
  if (!s.logged_carrier) {
    s.logged_carrier = true;
    const NativeFixedFunctionState& cf = L.carrier->fixed_function_state;
    NfgLog(fmt::format("n5 l-carrier f={} vp={:.9g},{:.9g},{:.9g},{:.9g} z={:.9g}/{:.9g} ({:08X}/{:08X}) neg11={} "
                       "clamp={} bias={} sc_en={} sc={},{},{},{} ucp={:#x} zero_depth={} ztest=off",
                       submitted_frame, std::bit_cast<float>(cf.viewport_bits[0]),
                       std::bit_cast<float>(cf.viewport_bits[1]), std::bit_cast<float>(cf.viewport_bits[2]),
                       std::bit_cast<float>(cf.viewport_bits[3]), std::bit_cast<float>(cf.viewport_bits[4]),
                       std::bit_cast<float>(cf.viewport_bits[5]), cf.viewport_bits[4], cf.viewport_bits[5],
                       cf.negative_one_to_one_clip_space, cf.depth_clamp_enable, cf.depth_bias_enable,
                       cf.scissor_enable, cf.scissor[0], cf.scissor[1], cf.scissor[2], cf.scissor[3],
                       cf.user_clip_plane_enable_mask, L.zero_depth ? "yes" : "no"));
  }
  const bool sc_override = ch.scissor != L.carrier->fixed_function_state.scissor;
  if (!N5LampModule()) {
    s.failed |= quest_n5::kN5L;  // (the next latch refuses L: failed)
    return refuse(quest_n5::kWhyDecode);
  }
  NativeRenderingTarget t = active;
  t.color_write_mask = 0x7u;  // (alpha policy (a): RGB only - the pipeline key's colour mask)
  // (kRfMat retired) this frame's N2-MAT state, as N2's own record hooks judge it: 1 live = 806's readers (the
  // carrier at stage 5 included, so this N5 draw) sample MAT's {R,R,R,R} view; 2 dual = MAT latched, the frame not
  // renamed (806 as today); 0 off. 3 nos5: MAT latched but the chunk's list reads no carrier stage 5 (ps4 lamps only:
  // N5WordsNeedS5 after the pack) - the chunk never samples 806 / MAT and is no evidence either way. Counted per
  // native chunk and tagged on O-N5's samples - evidence, never a refusal.
  const uint8_t mat_frame = !n2_ || !(n2_bits_ & quest_n2::kN2Mat) ? uint8_t(0)
                            : n2_->mat_d.rename && n2_->installed && !n2_->audit_fallback ? uint8_t(1)
                                                                                           : uint8_t(2);
  const uint64_t t0 = NdNowNs();
  const uint32_t control = ch.oracle && (s.bits & quest_n5::kN5Neg) ? s.neg : 0u;
  std::vector<uint32_t>& words = L.words;
  const uint8_t why = N5LPack(index, t, control, words);
  const uint64_t ns = NdNowNs() - t0;
  s.c.l_list_ns += ns;  // (every attempt; l_list_n counts them)
  ++s.c.l_list_n;
  s.l_list_max_ns = std::max(s.l_list_max_ns, ns);
  if (why != quest_n5::kWhyCount) return refuse(why);
  const bool reads_s5 = quest_n5::N5WordsNeedS5(words.data());
  const uint8_t mat_state = mat_frame && !reads_s5 ? uint8_t(3) : mat_frame;
  if (ch.oracle) {
    // O-N5: the title chunk is drawn; the twins are seeded first (the caller ends the scope), V after the tail
    N5State::LOracle& o = L.lo;
    if (o.pending) return refuse(quest_n5::kWhyFrame);
    if (active.color_views[0] != active.color_surfaces[0]->resource.view ||
        active.depth_view != active.depth_surface->resource.view) {
      ++s.c.l_or_skips;
      NfgLog(fmt::format("n5 l-skip f={} reason=renamed", submitted_frame));
      return refuse(quest_n5::kWhyScope);
    }
    o.chunk = index;
    o.d = false;  // (an L sample)
    o.control = control;
    o.mat = mat_state;
    o.reads_s5 = reads_s5;
    o.list = words;
    o.target = t;
    o.color = active.color_surfaces[0];
    o.depth = active.depth_surface;
    o.w = o.color->width;
    o.h = o.color->height;
    o.v_after = ch.tail;
    o.lamps = ch.count;
    // the chunk-time copies V's own are logged next to (n5 l-vzero)
    N5StageFactsOf(o.ct_stage, native_descriptor_pages_, L.carrier, s.plan.carrier, active.depth_surface);
    o.ct_scissor = ch.scissor;
    // (diagnostics only) O-N5's stencil term, after the chunk's N5LPack: per admitted pair the plan's verdicts, the
    // facts the plan's spatial latch reads (n5.inc N5FactsOf with src_seen forced: the mark's and the contribution's
    // mesh balls, the clip class), both draws' stencil / depth state and the list's lamp (L.src: this chunk's, in
    // chunk order). Sample frames only; the n5 line's bank-read counters are restored (diagnostic reads). A lambda,
    // not a member: graphics_system.h stays the RC base text outside its marks (quest/ndp/tests/rc_off_check.py).
    [this, index]() {
      N5State& s = *n5_;
      N5State::LState& L = s.l;
      N5State::LOracle& o = L.lo;
      const N5State::LChunk& ch = L.chunks[index];
      const quest_n5::N5Plan& p = s.plan;
      const uint64_t bank_ring = s.c.bank_ring;
      const auto bank = s.c.bank;
      o.st_pairs.resize(ch.count);
      o.st_view = L.pack_view;
      o.st_scissor = ch.scissor;
      const auto read = [this](const NativeCommand& d, bool pixel, uint32_t first, uint32_t count, float* out) {
        return N5Registers(d, pixel, first, count, out) ? 1 : 0;
      };
      for (uint32_t k = 0; k < ch.count; ++k) {
        quest_n5::N5StPair& d = o.st_pairs[k];
        d = quest_n5::N5StPair{};
        d.pos = k;
        d.pair = ch.first + k;
        if (ch.first + k >= p.pairs.size()) continue;
        const quest_n5::N5Pair& pr = p.pairs[ch.first + k];
        d.mark = pr.mark;
        d.contrib = pr.contrib;
        d.family = pr.family;
        d.mark_vs = pr.mark_vs;
        d.contrib_vs = pr.contrib_vs;
        d.state = pr.state;
        d.clip = pr.clip;
        if (k < L.src.size()) {
          d.src = L.src[k];
          d.src_ok = true;
        }
        const NativeCommand* mc = pr.mark < s.cmd_ptrs.size() ? s.cmd_ptrs[pr.mark] : nullptr;
        const NativeCommand* cc = pr.contrib < s.cmd_ptrs.size() ? s.cmd_ptrs[pr.contrib] : nullptr;
        if (!mc || !cc) continue;
        d.mk = N5FixedOf(mc->fixed_function_state);
        d.co = N5FixedOf(cc->fixed_function_state);
        const quest_n5::N5Cmd mk = N5CmdOf(mc), co = N5CmdOf(cc);
        // (the plan's point-lamp k snapshot, as the plan judged the pair)
        const quest_n5::N5PairFacts f = N5FactsOf(*mc, *cc, mk, co, true, true, s.clip_k, read);
        // (diagnostics) G7's facts for the l-cover lamp line: the mark's VS c208..c215 and both unit hulls
        d.mark_ok = N5Registers(*mc, false, 208, 8, &d.mark_regs[0][0]);
        {
          const N5HullRef hm = N5HullOf(*mc), hc = N5HullOf(*cc);
          d.hull_mark = hm.insphere;
          d.hull_con = hc.insphere;
          d.hull = hm.hull;
          d.hull_c = hc.hull;
        }
        d.facts = true;
        d.fp = f.redo ? uint8_t(quest_n5::kN5FpUnread) : f.fp;
        d.fclip = f.clip;
        d.cone = f.cone;
        std::memcpy(d.m, f.m, sizeof(d.m));
        std::memcpy(d.c, f.c, sizeof(d.c));
      }
      // the stencil term covers every title draw of [head, tail]: those that are no pair's mark /
      // contribution
      o.st_range = {ch.head, ch.tail};
      o.st_other = 0;
      o.st_other_ix.fill(0);
      for (size_t i = ch.head; i <= ch.tail && i < s.cmd_ptrs.size(); ++i) {
        const NativeCommand* c = s.cmd_ptrs[i];
        if (!c || c->type == CommandType::kRenderPhaseMarker) continue;
        bool in_pair = false;
        for (const quest_n5::N5StPair& d : o.st_pairs)
          if (d.mark == i || d.contrib == i) {
            in_pair = true;
            break;
          }
        if (in_pair) continue;
        if (o.st_other < o.st_other_ix.size()) o.st_other_ix[o.st_other] = uint32_t(i);
        ++o.st_other;
      }
      s.c.bank_ring = bank_ring;
      s.c.bank = bank;
    }();
    o.seeded = false;
    o.armed_v = true;
    n5_l_due_ = command_index + 1;
    s.c.l_title += ch.count;
    return quest_n5::kN5AtEndScope | quest_n5::kN5AtSeed;
  }
  NativeUploadAllocation alloc;
  const uint64_t r0 = NdNowNs();
  const auto rec_cost = [&]() {
    const uint64_t rn = NdNowNs() - r0;
    s.c.l_rec_ns += rn;
    ++s.c.l_rec_n;
    s.l_rec_max_ns = std::max(s.l_rec_max_ns, rn);
  };
  if (!N5LAlloc(words, alloc)) {
    rec_cost();
    ++s.c.l_arena_failed;
    return refuse(quest_n5::kWhyScope);
  }
  const bool recorded = N5RecordCarrier(command_buffer, t, alloc, index);
  rec_cost();
  if (!recorded) {
    ++s.c.l_rec_failed;
    return refuse(quest_n5::kWhyCarrier);
  }
  N5StampSkipped(index, active, submitted_frame);
  // the last live chunk's bind facts (printed next to V's on an l-vzero line: does the live path share them?); oracle
  // runs only (no cost with the oracle off)
  if ((s.bits & quest_n5::kN5Oracle) && s.oracle) [[unlikely]] {
    L.live_bind = L.bind;
    N5StageFactsOf(L.live_stage, native_descriptor_pages_, L.carrier, s.plan.carrier, active.depth_surface);
    L.live_frame = submitted_frame;
  }
  if (mat_state == 1) ++s.c.l_mat_live;
  else if (mat_state == 2) ++s.c.l_mat_dual;
  else if (mat_state == 3) ++s.c.l_mat_nos5;
  for (size_t i = ch.head + 1; i <= ch.tail && i < L.skip.size(); ++i) {
    const NativeCommand* c = s.cmd_ptrs[i];
    if (c && c->type != CommandType::kRenderPhaseMarker) L.skip[i] = 1;
  }
  L.skip_until = std::max(L.skip_until, ch.tail);
  n5_l_due_ = std::min(n5_l_due_, command_index + 1);
  ++s.c.l_chunks;
  ++s.c.l_rec;
  if (foveated) ++s.c.l_vrs;
  if (!L.zero_depth) ++s.c.l_depth_range;  // (diagnostic - a LESS test would have been wrong here)
  if (sc_override) {
    ++s.c.l_sc_override;
    if (!s.logged_scissor) {
      s.logged_scissor = true;
      const auto& cs = L.carrier->fixed_function_state.scissor;
      NfgLog(fmt::format("n5 l-scissor f={} chunk={} lamps={} sc={},{},{},{} carrier_sc={},{},{},{}", submitted_frame,
                         index, ch.count, ch.scissor[0], ch.scissor[1], ch.scissor[2], ch.scissor[3], cs[0], cs[1],
                         cs[2], cs[3]));
    }
  }
  s.c.l_lamps += ch.count;
  s.c.l_skipped += 2ull * ch.count;
  if (L.frame_live != submitted_frame) {
    L.frame_live = submitted_frame;
    ++s.c.l_frames;
  }
  return quest_n5::kN5AtSkip;
}

// The loop top (command_index >= n5_l_due_): skip a live chunk's draw; O-N5's V after the sample chunk's tail.
uint32_t Gta4NativeGraphicsSystem::N5AtCommand(size_t command_index, const NativeCommand* command, bool marker) {
  if (!n5_) {
    n5_l_due_ = SIZE_MAX;
    return 0;
  }
  N5State& s = *n5_;
  N5State::LState& L = s.l;
  uint32_t act = 0;
  if (s.d.run.wait) [[unlikely]] {
    // (S1) D's chunk, at its head's loop top (n5_plan.h N5DRunAtTop, the host test's code): every role command must be
    // the very command the plan indexed - checked BEFORE anything is skipped. A head the loop passed by (missed), a
    // diagnostic / probe frame (the record loop's frame-wide diagnostic, probe and oracle conditions - NdR3PlanFrame's
    // old_path, which RecordNativeFrame decides before the first command for every frame - the light-trace variants,
    // the bulb trace and the nd stats / light / census frames) or a pointer mismatch leaves the whole frame to the
    // title (nothing skipped: counted missed / head_ref / ptr).
    const auto head_ok = [&] {
      return !(nd_stats_frame_ || nd_light_frame_ || nd_census_frame_ || g_nd_r3.old_path || bulb_trace_frame_ ||
               s.d.lt_variant) &&
             command_index < s.cmd_ptrs.size() && s.cmd_ptrs[command_index] == command;
    };
    // Track C R9: once a kDraw Id carries tagged storage this compare never matches - nearx would then never arm (ptr=
    // on every frame; run_validate: never engaged); rewrite it with N5AtHead's identity site (TSV rows)
    const auto planned = [&](uint32_t i) {
      return i < current_frame_.size() && i < s.cmd_ptrs.size() && Id(i) == s.cmd_ptrs[i];
    };
    quest_n5::N5DRunAtTop(s.d.run, s.d.acc, command_index, head_ok, planned, L.skip, L.skip_until);
  }
  if (L.lo.armed_v && command_index > L.lo.v_after && !marker) {
    act |= quest_n5::kN5AtEndScope | quest_n5::kN5AtV;
    L.v_at = command_index;  // (a chunk head at this index finds its scope ended: or_adjacent)
  }
  // (the skip only for the very command the plan indexed: the record loop and the prepare walk share the order;
  // n5_plan.h N5SkipAt, the host test's code)
  const int sk = quest_n5::N5SkipAt(command_index, L.skip_until, L.skip, [&] {
    return command_index < s.cmd_ptrs.size() && s.cmd_ptrs[command_index] == command;
  });
  if (sk == 1) act |= quest_n5::kN5AtSkip;
  else if (sk == 2) ++s.c.l_skip_mismatch;
  // (S1: D's role skip counts its own - the frame's skips, skip_mis; the chunk done at its last role command)
  if (s.d.run.pend) [[unlikely]] quest_n5::N5DRunAfter(s.d.run, s.d.acc, command_index, sk);
  size_t due = SIZE_MAX;
  if (command_index < L.skip_until) due = command_index + 1;
  if (L.lo.armed_v && !(act & quest_n5::kN5AtV)) due = std::min(due, command_index + 1);
  n5_l_due_ = due;
  return act;
}

// ---------------------------------------------------------------------------------------------------- O-N5 ----
// The caller ended the scope (the sample chunk's head): H' (alt), B0 (before) and the depth-stencil twin seeded.
void Gta4NativeGraphicsSystem::N5OracleSeed(VkCommandBuffer command_buffer) {
  N5State& s = *n5_;
  N5State::LOracle& o = s.l.lo;
  const auto skip = [&](const char* reason) {
    ++s.c.l_or_skips;
    if (o.armed_v) ++s.c.l_v_drop;  // (an armed V that will not run - the same must-zero as V's own skips)
    if (o.armed_v && o.d) ++s.d.acc.or_skip[quest_n5::kDoSeed];
    o.armed_v = false;
    NfgLog(fmt::format("n5 l-skip f={} reason={}", diagnostic_submitted_frame_, reason));
  };
  if (!s.device || !o.color || !o.depth) return skip("device");
  // a D sample: the second D/S twin (T's: the title commands re-recorded over it at V)
  const bool t_twin = o.d && !o.d_title.empty();
  const auto& dfn = s.device->functions();
  const auto ensure = [&](nd_dr::Image& img, VkFormat format, VkImageAspectFlags aspect) {
    if (img.image && img.width == o.w && img.height == o.h && img.format == format) return true;
    nd_dr::DestroyImage(s.device, img);
    return nd_dr::CreateImage(s.device, format, aspect, o.w, o.h, img);
  };
  const VkImageAspectFlags ds_aspect = o.depth->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
  if (!(ds_aspect & VK_IMAGE_ASPECT_STENCIL_BIT) || o.depth->width != o.w || o.depth->height != o.h)
    return skip("depth-target");
  if (!ensure(o.alt, o.color->format, VK_IMAGE_ASPECT_COLOR_BIT) ||
      !ensure(o.before, o.color->format, VK_IMAGE_ASPECT_COLOR_BIT) || !ensure(o.dtwin, o.depth->format, ds_aspect) ||
      (t_twin && !ensure(o.dtwin_t, o.depth->format, ds_aspect)))
    return skip("scratch");
  // a D control sample: the undamaged twin ALT0 and its D/S twin (made on the first control sample of the
  // process: one more eye-size RGBA16F image and D/S image, each with the stereo layer's right-eye twin); a failed one
  // leaves the sample without R8 (r8_why seed: the rules before R8 decide it), never skipped
  // or the twin self-check's oracle sample (gta4_quest_n5d_twin: N5DR8TwinArmed)
  o.r8 = quest_n5::N5DR8Armed(o.d, o.control) || quest_n5::N5DR8TwinArmed(o.d, o.control, o.twin);
  o.r8_armed = o.r8;
  o.r8_why = o.r8 ? quest_n5::kN5R8WhyOk : quest_n5::kN5R8WhyOff;
  if (o.r8 && (!ensure(o.alt0, o.color->format, VK_IMAGE_ASPECT_COLOR_BIT) ||
               !ensure(o.dtwin0, o.depth->format, ds_aspect))) {
    o.r8 = false;
    o.r8_why = quest_n5::kN5R8WhySeed;
  }
  if (!o.result.buffer) {
    if (!CreateNativeUploadBuffer(kN5CmpResultBytes, o.result, true)) {
      o.result = NativeUploadBuffer{};
      return skip("buffer");
    }
    o.coherent = (s.device->memory_types().host_coherent & (1u << o.result.memory_type)) != 0;
  }
  // Dead skip: consume the twins before their seed copies (nd_dual_record.inc)
  nd_dr::ConsumeTexel(dfn, command_buffer, o.alt, o.result.buffer, 2 * kN5CmpStride);
  nd_dr::ConsumeTexel(dfn, command_buffer, o.before, o.result.buffer, 2 * kN5CmpStride + 16);
  nd_dr::ConsumeTexel(dfn, command_buffer, o.dtwin, o.result.buffer, 2 * kN5CmpStride + 32);
  if (t_twin) nd_dr::ConsumeTexel(dfn, command_buffer, o.dtwin_t, o.result.buffer, 2 * kN5CmpStride + 48);
  if (o.r8) {
    nd_dr::ConsumeTexel(dfn, command_buffer, o.alt0, o.result.buffer, 2 * kN5CmpStride + 64);
    nd_dr::ConsumeTexel(dfn, command_buffer, o.dtwin0, o.result.buffer, 2 * kN5CmpStride + 80);
  }
  const NativeImageLayoutSynchronization cs = ImageLayoutSynchronization(o.color->layout, VK_IMAGE_ASPECT_COLOR_BIT);
  nd_dr::Seed(dfn, command_buffer, o.color->resource.image, o.color->layout, cs.stages, cs.access,
              VK_IMAGE_ASPECT_COLOR_BIT, o.alt);
  nd_dr::Seed(dfn, command_buffer, o.color->resource.image, o.color->layout, cs.stages, cs.access,
              VK_IMAGE_ASPECT_COLOR_BIT, o.before);
  const NativeImageLayoutSynchronization ds = ImageLayoutSynchronization(o.depth->layout, ds_aspect);
  nd_dr::Seed(dfn, command_buffer, o.depth->resource.image, o.depth->layout, ds.stages, ds.access, ds_aspect, o.dtwin);
  if (t_twin)
    nd_dr::Seed(dfn, command_buffer, o.depth->resource.image, o.depth->layout, ds.stages, ds.access, ds_aspect,
                o.dtwin_t);
  if (o.r8) {  // ALT0 = the HDR at the head, its D/S twin = d810 / depth at the head (as alt / dtwin)
    nd_dr::Seed(dfn, command_buffer, o.color->resource.image, o.color->layout, cs.stages, cs.access,
                VK_IMAGE_ASPECT_COLOR_BIT, o.alt0);
    nd_dr::Seed(dfn, command_buffer, o.depth->resource.image, o.depth->layout, ds.stages, ds.access, ds_aspect,
                o.dtwin0);
  }
  o.seeded = true;
}

// The compare objects (n5_cmp.comp): set layout (5 samplers + the result buffer + the depth sampler), 2 sets (one per
// eye), the pipeline.
bool Gta4NativeGraphicsSystem::N5OracleEnsureCompare() {
  N5State& s = *n5_;
  N5State::LOracle& o = s.l.lo;
  if (o.cmp_tried) return o.cmp_ok;
  o.cmp_tried = true;
  const auto refuse = [&](const char* why) {
    NfgLog(fmt::format("n5 l-oracle: compare objects refused: {} (O-N5 off)", why));
    return false;
  };
  if (!::quest_nd::kN5ShadersSpvValid) return refuse("n5_shaders_spv.h placeholder");
  if (!s.device) return refuse("device");
  const auto& dfn = s.device->functions();
  const VkDevice device = s.device->device();
  std::array<VkDescriptorSetLayoutBinding, 7> bindings{};  // (binding 6 = the D/S twin's depth)
  for (uint32_t b = 0; b < 7; ++b) {
    bindings[b].binding = b;
    bindings[b].descriptorType = b == 5 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[b].descriptorCount = 1;
    bindings[b].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  }
  VkDescriptorSetLayoutCreateInfo set_info{};
  set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  set_info.bindingCount = uint32_t(bindings.size());
  set_info.pBindings = bindings.data();
  if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &o.set_layout) != VK_SUCCESS)
    return refuse("descriptor set layout");
  // six sets: the two eyes' main compare and (control samples) the dm / o0 compares of each eye
  const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 36},
                                         {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 6}};
  VkDescriptorPoolCreateInfo pool_info{};
  pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool_info.maxSets = 6;
  pool_info.poolSizeCount = 2;
  pool_info.pPoolSizes = sizes;
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &o.pool) != VK_SUCCESS) return refuse("descriptor pool");
  std::array<VkDescriptorSetLayout, 6> layouts;
  layouts.fill(o.set_layout);
  std::array<VkDescriptorSet, 6> sets{};
  VkDescriptorSetAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocate.descriptorPool = o.pool;
  allocate.descriptorSetCount = 6;
  allocate.pSetLayouts = layouts.data();
  if (dfn.vkAllocateDescriptorSets(device, &allocate, sets.data()) != VK_SUCCESS) return refuse("descriptor sets");
  o.sets = {sets[0], sets[1]};
  o.r8_sets = {sets[2], sets[3], sets[4], sets[5]};
  VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
  VkPipelineLayoutCreateInfo layout_info{};
  layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layout_info.setLayoutCount = 1;
  layout_info.pSetLayouts = &o.set_layout;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push;
  if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &o.pipeline_layout) != VK_SUCCESS)
    return refuse("pipeline layout");
  VkSamplerCreateInfo sampler_info{};
  sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_NEAREST;
  sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW =
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.maxLod = 0.0f;
  if (dfn.vkCreateSampler(device, &sampler_info, nullptr, &o.sampler) != VK_SUCCESS) return refuse("sampler");
  const VkShaderModule module =
      ui::vulkan::util::CreateShaderModule(s.device, ::quest_nd::kN5CmpCsSpv, sizeof(::quest_nd::kN5CmpCsSpv));
  if (!module) return refuse("shader module");
  VkComputePipelineCreateInfo pipeline_info{};
  pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
  pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline_info.stage.module = module;
  pipeline_info.stage.pName = "main";
  pipeline_info.layout = o.pipeline_layout;
  const VkResult result = QuestNdCreateCompute(dfn.vkCreateComputePipelines, device, &pipeline_info, &o.pipeline);
  dfn.vkDestroyShaderModule(device, module, nullptr);
  if (result != VK_SUCCESS) {
    o.pipeline = VK_NULL_HANDLE;
    return refuse("compute pipeline");
  }
  o.cmp_ok = true;
  NfgLog(fmt::format("n5 l-oracle: compare objects ready ({} words)", sizeof(::quest_nd::kN5CmpCsSpv) / 4));
  return true;
}

// V (outside any scope, the first non-marker command after the sample chunk's tail, or the frame end): the N5 draw
// into H' (with the control's damage), then the compare of both eyes into the host buffer.
void Gta4NativeGraphicsSystem::N5OracleV(VkCommandBuffer command_buffer) {
  N5State& s = *n5_;
  N5State::LOracle& o = s.l.lo;
  o.armed_v = false;
  const auto skip = [&](const char* reason) {
    ++s.c.l_or_skips;
    ++s.c.l_v_drop;  // (a V that did not run, for any reason - must-zero; the reason is the l-skip line's)
    if (o.d) ++s.d.acc.or_skip[quest_n5::kDoSeed];
    NfgLog(fmt::format("n5 l-skip f={} reason={}", diagnostic_submitted_frame_, reason));
  };
  // a D sample with title commands: T's D/S twin too
  const bool t_twin = o.d && !o.d_title.empty();
  if (!o.seeded || o.alt.layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ||
      o.before.layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ||
      o.dtwin.layout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL ||
      (t_twin && o.dtwin_t.layout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL))
    return skip("no-seed");
  o.seeded = false;
  // the V scope carries no rate attachment: under foveation of the eye depth scopes REF would be coarse-shaded and
  // ALT not (N5LBuildChunks does not arm a sample then; this guards a change before V)
  if (quest_stereo::NdDepthScopesMayFoveate()) return skip("vrs");
  if (!N5OracleEnsureCompare()) return skip("compare-objects");
  const auto& dfn = s.device->functions();
  // O-N5 on live B: a sample refused at V for a reason of its own (no V failure: not vz=drop) - the title command
  // check of the sample frame (every title command reached its hook as the plan's command, no diagnostic), V's B
  // draw refused (draw()'s reason, as live would refuse it), a title re-record failed
  N5State::DState& D = s.d;
  const auto d_skip = [&](uint8_t why, const std::string& reason) {
    ++s.c.l_or_skips;
    ++D.acc.or_skip[why];
    NfgLog(fmt::format("n5 l-skip f={} reason=d-{}", diagnostic_submitted_frame_, reason));
  };
  // a pending title command never observed (unobs), the commands never reached (pass); the first failure named on the
  // line (why=; cmd= hm= nbad= any= on the first 64 such lines of the process and every 64th after)
  const size_t d_seen = o.dt.next;
  if (o.d) quest_n5::N5DTitleDropDone(o.dt, o.d_drop);  // (V is after the block's tail)
  const bool d_title_ok = !o.d || quest_n5::N5DTitleDone(o.dt, o.d_title);
  if (o.d && (!d_title_ok || !s.l.carrier || !s.d_b)) {
    const uint8_t w = o.dt.bad ? o.dt.why : uint8_t(quest_n5::kTwOk);
    ++D.acc.or_dtw[w];
    std::string why = fmt::format(" why={}", o.dt.bad ? quest_n5::kN5DTitleWhyNames[w] : "-");
    if (o.dt.bad && (o.d_why_logged < 64 || o.d_why_logged % 64 == 0))
      why += fmt::format(" cmd={} hm={:#x} nbad={} any={:#x}", o.dt.why_cmd, o.dt.why_mask, o.dt.nbad, o.dt.any);
    if (o.dt.bad) ++o.d_why_logged;
    return d_skip(quest_n5::kDoTitle, fmt::format("title seen={}/{} bad={}{}", d_seen, o.d_title.size(),
                                                  o.dt.bad ? 1 : 0, why));
  }
  if (o.d) {
    D.acc.or_tpost += o.dt.post_ok;
    D.acc.or_ldrop += o.dt.drop_ok;  // (every drop of a sample V takes is proven - a refuted one skipped it)
    D.acc.or_ldsam += o.dt.drop_ok ? 1u : 0u;
  }
  // (O-N5 V zero) V draws its own copy of the list (vlist): o.list plus the 1-px sentinel (n5_list.h N5SentinelArm,
  // header vec4 7 - a live list's is 0) at the centre of the effective scissor inside both eye windows, so the compare
  // proves whether V's fragments reached H' (sent=ok / miss). No px qualifies: sent=off.
  float right_offset[4] = {}, win[2][4] = {{0, 0, 1, 1}, {0, 0, 1, 1}};
  const bool windows = quest_stereo::NdEyeClipInfo(right_offset, win[0], win[1]);
  // D: no sentinel (the D modules carry none - their bytes are the measured ones; sent=off on every D
  // sample: the V-zero shape is INVALID, never judged), no v1 list (o.list is empty: V draws D's list v2)
  o.vlist = o.list;
  o.sent_armed = false;
  o.sent_x = o.sent_y = -1;
  if (!o.d && o.chunk < s.l.chunks.size() && o.vlist.size() >= size_t(quest_n5::kN5SentinelWord) + 4u) {
    const quest_n5::N5PxRect vsc =
        quest_n5::N5EffectiveScissor(s.l.chunks[o.chunk].scissor, o.target.logical_width, o.target.logical_height,
                                     o.target.width, o.target.height);
    o.sent_armed = quest_n5::N5SentinelPx(vsc, windows ? win[0] : nullptr, windows ? win[1] : nullptr, o.w, o.h,
                                          o.sent_x, o.sent_y);
    if (o.sent_armed) quest_n5::N5SentinelArm(o.vlist.data(), o.sent_x, o.sent_y);
  }
  NativeUploadAllocation alloc;
  if (!o.d && !N5LAlloc(o.vlist, alloc)) return skip("arena");
  // --- the N5 draw into H' (the depth-stencil twin: the stencil before the chunk, depth unchanged by it) ---
  VkRenderingAttachmentInfo colour{};
  colour.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  colour.imageView = o.alt.view;
  colour.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  colour.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  colour.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingAttachmentInfo depth = colour;
  depth.imageView = o.dtwin.view;
  depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea = {{0, 0}, {o.w, o.h}};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &colour;
  if (o.dtwin.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) info.pDepthAttachment = &depth;
  if (o.dtwin.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) info.pStencilAttachment = &depth;
  NativeRenderingTarget t = o.target;
  t.color_views[0] = o.alt.view;
  t.depth_view = o.dtwin.view;
  // the D sample's occlusion queries (n5_list.h kN5DqQueries: B, ALT's title commands, T's; left / right per pair):
  // the pool once per process, reset here outside any scope (the previous sample's readback is
  // done: no sample is armed while one is pending); a pair never begun stays unavailable (unknown on the line)
  o.dq_mode = {};
  if (o.d && !o.dq_tried) {
    o.dq_tried = true;
    VkQueryPoolCreateInfo qi{};
    qi.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    qi.queryType = VK_QUERY_TYPE_OCCLUSION;
    qi.queryCount = quest_n5::kN5DqQueries;
    if (dfn.vkCreateQueryPool(s.device->device(), &qi, nullptr, &o.dq_pool) != VK_SUCCESS) o.dq_pool = VK_NULL_HANDLE;
    NfgLog(fmt::format("n5 d-oracle: occlusion queries {} (B / ALT title / T title per eye; without them every "
                       "sample with title commands is INVALID: dq ok:0)",
                       o.dq_pool ? "ready" : "FAILED"));
  }
  if (o.d && o.dq_pool) dfn.vkCmdResetQueryPool(command_buffer, o.dq_pool, 0, quest_n5::kN5DqQueries);
  // one pair's query around the next recorded commands of the open scope (k: kN5DqB / kN5DqAlt / kN5DqT): the stereo
  // layer's per-eye query (the left now, the right taped into the replay; one over both views in a multiview scope),
  // or - no recorded stereo frame - the renderer's own left query (kN5DqOwn)
  const auto dq_begin = [&](uint32_t k) {
    if (!o.d || !o.dq_pool) return;
    uint8_t m = quest_n5::kN5DqNone;
#if REX_PLATFORM_ANDROID
    m = uint8_t(quest_stereo::NdQueryEyesBegin(command_buffer, o.dq_pool, 2 * k, 2 * k + 1));
#endif
    if (m == quest_n5::kN5DqNone) {
      dfn.vkCmdBeginQuery(command_buffer, o.dq_pool, 2 * k, 0);
      m = quest_n5::kN5DqOwn;
    }
    o.dq_mode[k] = m;
  };
  const auto dq_end = [&](uint32_t k) {
    if (!o.d || !o.dq_pool) return;
    if (o.dq_mode[k] == quest_n5::kN5DqOwn) {
      dfn.vkCmdEndQuery(command_buffer, o.dq_pool, 2 * k);
      return;
    }
#if REX_PLATFORM_ANDROID
    quest_stereo::NdQueryEyesEnd(command_buffer, o.dq_pool, 2 * k, 2 * k + 1, o.dq_mode[k]);
#endif
  };
  // the block's title commands re-recorded into one twin scope (colour `cv`, depth-stencil `dv`), each through the
  // renderer's own Record* with the per-draw hooks suspended, the B scope's target with this command's own RT0 write
  // mask; false at the first one that cannot (`n`: the commands recorded)
  const auto rerec = [&](VkImageView cv, VkImageView dv, uint32_t& n) {
    NdDrHooks hooks;
    NdDrSuspendHooks(hooks);
    bool ok = true;
    for (const uint32_t i : o.d_title) {
      const NativeCommand* c = i < s.cmd_ptrs.size() ? s.cmd_ptrs[i] : nullptr;
      if (!c || i >= current_frame_.size() || Id(i) != c) {
        ok = false;
        break;
      }
      const auto usage = GetRenderingTargetUsage(*c);
      if (usage.color_attachment_mask & ~1u) {
        ok = false;
        break;
      }
      NativeRenderingTarget tt = o.d_tt;
      tt.color_views[0] = cv;
      tt.depth_view = dv;
      tt.color_write_mask =
          (usage.color_attachment_mask & 1u) ? NativeColorWriteMaskForTarget(usage.color_write_mask, 0) : 0u;
      NativeCommand& cc = const_cast<NativeCommand&>(*c);
      bool r = false;
      if (cc.type == CommandType::kDrawPrimitive)
        r = RecordPrimitive(command_buffer, cc, tt.width, tt.height, tt, recording_resources_);
      else if (cc.type == CommandType::kDrawPrimitiveUp)
        r = RecordPrimitiveUp(command_buffer, cc, tt.width, tt.height, tt, recording_resources_);
      else if (cc.type == CommandType::kDrawIndexedPrimitive)
        r = RecordIndexedPrimitive(command_buffer, cc, tt.width, tt.height, tt, recording_resources_);
      if (!r) {
        ok = false;
        break;
      }
      ++n;
    }
    NdDrRestoreHooks(hooks);
    return ok;
  };
  // the undamaged twin first (the damaged draw below edits the list in place): a scope of its own - colour ALT0, its
  // D/S twin (both seeded at the head) - with B through N5AtHead's own draw() WITHOUT the damage (d_vclean), then the
  // block's title commands re-recorded as into ALT (r8_rerec, checked against ALT's below): ALT0 = B0 + undamaged B +
  // title, an oracle sample's ALT. V's bind facts are reset after it (the damaged draw's are vk='s). A refused draw or
  // re-record leaves the sample without R8 (r8_why), never skipped: the rules before R8 judge it.
  o.r8_rerec = 0;
  o.r8_eyes = 0;
  if (o.d && o.r8) [[unlikely]] {
    VkRenderingAttachmentInfo c0 = colour, d0 = depth;
    c0.imageView = o.alt0.view;
    d0.imageView = o.dtwin0.view;
    VkRenderingInfo i0 = info;
    i0.pColorAttachments = &c0;
    i0.pDepthAttachment = (o.dtwin0.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? &d0 : nullptr;
    i0.pStencilAttachment = (o.dtwin0.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? &d0 : nullptr;
    NativeRenderingTarget t0 = o.target;
    t0.color_views[0] = o.alt0.view;
    t0.depth_view = o.dtwin0.view;
    dfn.vkCmdBeginRendering(command_buffer, &i0);
    s.l.rec_hash = true;
    s.l.bind = N5State::BindFacts{};
    o.d_vcall = true;
    o.d_vclean = true;
    o.d_vwhy = quest_n5::kDbCarrier;
    N5AtHead(command_buffer, *s.l.carrier, t0, SIZE_MAX, true, false, uint32_t(diagnostic_submitted_frame_));
    o.d_vclean = false;
    o.d_vcall = false;
    const uint8_t why0 = o.d_vwhy;
    // ALT0's title re-record under its own occlusion pair (kN5DqAlt0): its per-eye proof against T's at the
    // readback (r8w title without it)
    bool ok0 = why0 == quest_n5::kDbOk;
    if (ok0 && !o.d_title.empty()) {
      dq_begin(quest_n5::kN5DqAlt0);
      ok0 = rerec(o.alt0.view, o.dtwin0.view, o.r8_rerec);
      dq_end(quest_n5::kN5DqAlt0);
    }
    s.l.rec_hash = false;
    dfn.vkCmdEndRendering(command_buffer);
    if (!ok0) {
      o.r8 = false;
      o.r8_why = why0 != quest_n5::kDbOk ? quest_n5::kN5R8WhyDraw : quest_n5::kN5R8WhyRerec;
    }
  }
  dfn.vkCmdBeginRendering(command_buffer, &info);
  s.l.rec_hash = true;  // (the bind hashes V's VS bank / shared block for the fence-time compare)
  const uint64_t zsc_before = s.c.l_zsc;
  bool recorded = false;
  uint8_t d_why = quest_n5::kDbOk;
  uint32_t d_rerec = 0, d_trerec = 0;
  bool d_rerec_ok = true;
  if (o.d) [[unlikely]] {
    // V of the D chunk, in live B's order: (1) B - N5AtHead's draw() itself (vcall: the twin target, the sun stencil
    // test on the D/S twin = d810 at the head, the control's damage on the list), (2) the block's title commands
    // (n5_plan.h N5DOracleTitleCmds: the NEAR / LEFT / demoted pairs, unpaired draws - what live B records in place
    // after its B draw), each through the renderer's own Record* with the per-draw hooks suspended (the nd_dr replay
    // method), into the same twin scope: the B scope's target with this command's own RT0 write mask
    // (GetRenderingTargetUsage: a mark 0 - it borrows the scope's colour as the M1 reuse does -, a contribution its
    // own), the twins' views
    // V's bind facts are V's own or none: a B with nothing to draw (no listed lamp, no tile in the quads' scissor)
    // returns before N5RecordCarrier, so without this the fence checks (vz= vs: / sh: / list:, l-sample vk=) would
    // compare a previous re-record's arena offsets with this frame's bytes there (every vs / sh count a b:0 sample);
    // with it they are -1 (not checked)
    s.l.bind = N5State::BindFacts{};
    o.d_vcall = true;
    o.d_vwhy = quest_n5::kDbCarrier;
    dq_begin(quest_n5::kN5DqB);  // (B's samples - a diagnostic only, n5_list.h N5DSentJudged)
    N5AtHead(command_buffer, *s.l.carrier, t, SIZE_MAX, true, false, uint32_t(diagnostic_submitted_frame_));
    dq_end(quest_n5::kN5DqB);
    o.d_vcall = false;
    d_why = o.d_vwhy;
    if (d_why == quest_n5::kDbOk && !o.d_title.empty()) {
      dq_begin(quest_n5::kN5DqAlt);  // (N2: ALT's title commands per eye)
      d_rerec_ok = rerec(o.alt.view, o.dtwin.view, d_rerec);
      dq_end(quest_n5::kN5DqAlt);
    }
    recorded = d_why == quest_n5::kDbOk && d_rerec_ok;
  } else {
    recorded = N5RecordCarrier(command_buffer, t, alloc, o.chunk);
  }
  s.l.rec_hash = false;
  dfn.vkCmdEndRendering(command_buffer);
  if (o.d && recorded && t_twin) [[unlikely]] {
    // T: the same title commands, in the same order and targets, re-recorded into BEFORE over the second D/S twin (both
    // seeded at the head) - BEFORE becomes T = B0 + the title pairs only, so the compare (REF = the real block, ALT =
    // B0 + B + the title pairs, against T) measures B's light alone: a FAR lamp lost whole is lost on its exclusive px
    // whatever the title pairs light there, and a V whose B drew nothing has ALT == T (the V-zero shape: INVALID,
    // sent=off). Its own scope (the right eye: the tape's replay, as V's)
    VkRenderingAttachmentInfo tc = colour, td = depth;
    tc.imageView = o.before.view;
    td.imageView = o.dtwin_t.view;
    VkRenderingInfo ti = info;
    ti.pColorAttachments = &tc;
    if (o.dtwin_t.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ti.pDepthAttachment = &td;
    if (o.dtwin_t.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ti.pStencilAttachment = &td;
    dfn.vkCmdBeginRendering(command_buffer, &ti);
    dq_begin(quest_n5::kN5DqT);  // (N2: T's title commands per eye - the right eye's is the tape's replay)
    const bool t_ok = rerec(o.before.view, o.dtwin_t.view, d_trerec);
    dq_end(quest_n5::kN5DqT);
    dfn.vkCmdEndRendering(command_buffer);
    if (!t_ok || d_trerec != d_rerec) {
      d_rerec_ok = false;
      recorded = false;
    }
  }
  if (o.r8 && o.r8_rerec != d_rerec) {  // ALT0 got another title count than ALT: no R8 on this sample
    o.r8 = false;
    o.r8_why = quest_n5::kN5R8WhyRerec;
  }
  if (o.d && !recorded) {
    if (d_why != quest_n5::kDbOk)
      return d_skip(quest_n5::kDoDraw, fmt::format("draw:{}", quest_n5::kN5DBWhyNames[d_why < quest_n5::kDbCount
                                                                                          ? d_why
                                                                                          : 0]));
    return d_skip(quest_n5::kDoRerec, fmt::format("rerec:{}/{} t:{}", d_rerec, o.d_title.size(), d_trerec));
  }
  if (!recorded && s.c.l_zsc != zsc_before) {
    // a chunk that rasterises nothing (zero-area effective scissor / empty viewport / the attribution cvar): refused
    // before anything was recorded - no sample (the title drew it; live refuses it the same way), never a V that
    // dropped (vz=zsc counts it, not drop)
    ++s.c.l_or_skips;
    NfgLog(fmt::format("n5 l-skip f={} reason=zero-scissor", diagnostic_submitted_frame_));
    return;
  }
  if (!recorded) return skip("replay-failed");
  // V's own facts (the chunk-time copies were taken at the head)
  o.v_bind = s.l.bind;
  N5StageFactsOf(o.v_stage, native_descriptor_pages_, s.l.carrier, s.plan.carrier, o.depth);
  o.v_cmd = s.l.v_at;
  if (o.v_bind.fresh) ++s.c.l_v_fresh;
  // --- the compare: real 813 (REF), H' (ALT), B0 (BEFORE), real d810 stencil, the stencil twin ---
  const VkDevice device = s.device->device();
  for (VkImageView& v : o.real_views) {
    if (v) dfn.vkDestroyImageView(device, v, nullptr);
    v = VK_NULL_HANDLE;
  }
  o.real_views[0] = nd_dr::CreateView(s.device, o.color->resource.image, o.color->format, VK_IMAGE_ASPECT_COLOR_BIT);
  o.real_views[1] = nd_dr::CreateView(s.device, o.depth->resource.image, o.depth->format, VK_IMAGE_ASPECT_STENCIL_BIT);
  if (!o.real_views[0] || !o.real_views[1] || !o.dtwin.stencil_view) return skip("views");
  std::array<std::array<VkImageView, 5>, 2> views{};
  views[0] = {o.real_views[0], o.alt.view, o.before.view, o.real_views[1], o.dtwin.stencil_view};
  // (diagnostics only) the D/S twin's depth per eye (binding 6, push flags bit 1): the scene depth at the first
  // cov_miss px. Missing (no depth aspect / no twin view): BEFORE's view stands in with the flag clear (the eye stays
  // available - the verdict never reads it).
  std::array<VkImageView, 2> dviews{o.dtwin.depth_view, VK_NULL_HANDLE};
  o.cov_depth = {false, false};
  uint32_t eyes = 1;
  o.right_note.clear();
#if REX_PLATFORM_ANDROID
  {
    uint32_t missing = 0;
    for (uint32_t i = 0; i < 5; ++i) {
      views[1][i] = quest_stereo::NdTwinView(views[0][i]);
      if (!views[1][i]) missing |= 1u << i;
    }
    if (!missing) eyes |= 2u;
    else o.right_note = fmt::format("twins {:#x}", missing);
    if (dviews[0]) dviews[1] = quest_stereo::NdTwinView(dviews[0]);
  }
#else
  o.right_note = "no stereo";
#endif
  // one compare's set: REF / ALT / BEFORE / the two stencil views (v), the D/S twin's depth of the eye, the result words
  // at `offset` ( N5CmpRegion: the main compare's, dm's or o0's)
  const auto write_set = [&](VkDescriptorSet set, const std::array<VkImageView, 5>& v, uint32_t eye,
                             VkDeviceSize offset) {
    std::array<VkDescriptorImageInfo, 6> images{};
    for (uint32_t i = 0; i < 5; ++i) {
      images[i].sampler = o.sampler;
      images[i].imageView = v[i];
      images[i].imageLayout = i < 3 ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                    : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    }
    images[5].sampler = o.sampler;
    images[5].imageView = o.cov_depth[eye] ? dviews[eye] : v[2];
    images[5].imageLayout = o.cov_depth[eye] ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                             : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkDescriptorBufferInfo buffer{o.result.buffer, offset, kN5CmpStride};
    std::array<VkWriteDescriptorSet, 7> writes{};
    for (uint32_t b = 0; b < 7; ++b) {
      VkWriteDescriptorSet& w = writes[b];
      w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      w.dstSet = set;
      w.dstBinding = b;
      w.descriptorCount = 1;
      if (b == 5) {
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &buffer;
      } else {
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &images[b == 6 ? 5 : b];
      }
    }
    dfn.vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
  };
  for (uint32_t eye = 0; eye < 2; ++eye) {
    if (!(eyes & (1u << eye))) continue;
    o.cov_depth[eye] = dviews[eye] != VK_NULL_HANDLE;
    write_set(o.sets[eye], views[eye], eye, N5CmpRegion(0, eye));
  }
  // the undamaged twin's compares on the eyes ALT0 has (the right eye: its twin view): dm = ALT0 (as REF) vs ALT, o0 =
  // REF vs ALT0 (as ALT), both against T (BEFORE); the stencil bindings as the main compare's (the stencil term off for
  // them: push flags bit 0 clear)
  if (o.r8) {
    std::array<VkImageView, 2> a0{o.alt0.view, VK_NULL_HANDLE};
    // the right eye's ALT0 is the tape's replay of the ALT0 scope: its D/S twin's twin view must exist too (the
    // replay's depth-stencil attachment), else that eye has no R8 (views)
    std::array<VkImageView, 2> d0{o.dtwin0.view, VK_NULL_HANDLE};
#if REX_PLATFORM_ANDROID
    a0[1] = quest_stereo::NdTwinView(a0[0]);
    d0[1] = quest_stereo::NdTwinView(d0[0]);
#endif
    for (uint32_t eye = 0; eye < 2; ++eye) {
      if (!(eyes & (1u << eye))) continue;
      if (!a0[eye] || !d0[eye]) {
        o.r8_why = quest_n5::kN5R8WhyViews;
        continue;
      }
      o.r8_eyes |= uint8_t(1u << eye);
      const std::array<VkImageView, 5>& v = views[eye];
      write_set(o.r8_sets[eye], {a0[eye], v[1], v[2], v[3], v[4]}, eye, N5CmpRegion(1, eye));
      write_set(o.r8_sets[2 + eye], {v[0], a0[eye], v[2], v[3], v[4]}, eye, N5CmpRegion(2, eye));
    }
  }
  // layouts: the real images from their tracked layouts, the twins from their attachment layouts, to sampled
  const VkImageAspectFlags ds_aspect = o.dtwin.aspect;
  const NativeImageLayoutSynchronization cs = ImageLayoutSynchronization(o.color->layout, VK_IMAGE_ASPECT_COLOR_BIT);
  const NativeImageLayoutSynchronization ds = ImageLayoutSynchronization(o.depth->layout, ds_aspect);
  NdLaBarrier(dfn, command_buffer, o.color->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, o.color->layout,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, cs.stages, cs.access, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
              VK_ACCESS_SHADER_READ_BIT);
  NdLaBarrier(dfn, command_buffer, o.depth->resource.image, ds_aspect, o.depth->layout,
              VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, ds.stages, ds.access,
              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  for (nd_dr::Image* im : {&o.alt, &o.before, &o.dtwin, o.r8 ? &o.alt0 : nullptr}) {  // (ALT0)
    if (!im) continue;
    NdLaBarrier(dfn, command_buffer, im->image, im->aspect, im->layout, nd_dr::SampledLayout(im->aspect),
                nd_dr::AttachmentStages(*im), nd_dr::AttachmentAccess(*im), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT);
    im->layout = nd_dr::SampledLayout(im->aspect);
  }
  // result words: n5_list.h N5CmpInitWord (~0 for the atomicMin words 13, 42, 43, 49, 50, 53..56, else 0) ; disjoint
  // fills, one per run of equal start values
  static_assert(quest_n5::kN5CmpEyeWords * 4 == kN5CmpStride, "one eye's result words fill its stride");
  // the regions in use: the main compare of both eyes, dm / o0 of the eyes ALT0 has (N5CmpRegion)
  std::array<VkDeviceSize, 6> regions{};
  std::array<uint32_t, 6> region_eye{};
  uint32_t nregions = 0;
  for (uint32_t k = 0; k < 3; ++k)
    for (uint32_t eye = 0; eye < 2; ++eye)
      if (k == 0 || ((o.r8_eyes >> eye) & 1u)) {
        regions[nregions] = N5CmpRegion(k, eye);
        region_eye[nregions++] = eye;
      }
  for (uint32_t ri = 0; ri < nregions; ++ri) {
    const VkDeviceSize base = regions[ri];
    for (uint32_t w0 = 0; w0 < quest_n5::kN5CmpWords;) {
      const uint32_t value = quest_n5::N5CmpInitWord(w0);
      uint32_t w1 = w0 + 1;
      while (w1 < quest_n5::kN5CmpWords && quest_n5::N5CmpInitWord(w1) == value) ++w1;
      dfn.vkCmdFillBuffer(command_buffer, o.result.buffer, base + VkDeviceSize(w0) * 4, VkDeviceSize(w1 - w0) * 4,
                          value);
      w0 = w1;
    }
  }
  // the whole-lamp term: per eye the chunk lamps' px rects (n5_plan.h N5WholeLampRects: the contribution's mesh ball
  // and the RGB support, the eye's shift) with zeroed counters, after the 64 statistics words; the lamp count rides in
  // the push flags (bits 8..15). Written through the host mapping: no sample is pending (a sample is armed only when
  // the last readback completed after its slot fence), so the GPU holds no use of the buffer; host writes before the
  // submit are visible to the device (flushed when the memory is not coherent).
  o.wl_n = 0;
  o.va_ok = false;
  if (o.result.mapping) {
    // va: lamp 255's two counter words (n5_list.h kCwVaT4 / kCwVaN4) start at 0 on both eyes - no lamp has a rect there
    // (kN5CmpMaxLamps 255), the shader adds the eye's visible-light counts into them; and the probe's words right after
    // them (kCwProbeT4..Lit: one run of kN5CmpZeroRun words), in every region in use
    for (uint32_t ri = 0; ri < nregions; ++ri) {
      const uint32_t zero[quest_n5::kN5CmpZeroRun] = {};
      std::memcpy(o.result.mapping + regions[ri] + VkDeviceSize(quest_n5::kCwVaT4) * 4, zero, sizeof(zero));
    }
    o.va_ok = true;
    for (uint32_t eye = 0; eye < 2; ++eye) {
      if (!(eyes & (1u << eye))) continue;
      std::array<uint32_t, quest_n5::kN5CmpEyeWords> lw{};
      const uint32_t n = quest_n5::N5WholeLampRects(o.st_pairs, o.st_view, eye, o.w, o.h, lw.data());
      o.wl_n = n;
      for (uint32_t ri = 0; ri < nregions && n; ++ri)
        if (region_eye[ri] == eye)  // (the same rects for dm / o0)
          std::memcpy(o.result.mapping + regions[ri] + VkDeviceSize(quest_n5::kCwLampBase) * 4,
                      lw.data() + quest_n5::kCwLampBase, size_t(n) * quest_n5::kN5CmpLampStride * 4);
    }
    if (!o.coherent) {  // (the va words are written on every sample)
      VkMappedMemoryRange range{};
      range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
      range.memory = o.result.memory;
      range.size = VK_WHOLE_SIZE;
      dfn.vkFlushMappedMemoryRanges(device, 1, &range);
    }
  }
  VkMemoryBarrier fill{};
  fill.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  fill.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  fill.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                           &fill, 0, nullptr, 0, nullptr);
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, o.pipeline);
  // push word 3: the sentinel px (n5_list.h N5SentinelPush; 0 = none)
  const int32_t sent_push = std::bit_cast<int32_t>(o.sent_armed ? quest_n5::N5SentinelPush(o.sent_x, o.sent_y) : 0u);
  // the probe: c2's dropped lamp (+ 1) when its rect neighbours went with it - its lamp words then count every lit px
  // of its rect (n5_cmp.comp; kd=)
  o.d_probe = o.d && o.control == quest_n5::kCtlDropBig && o.d_c2pos < o.wl_n;
  const uint32_t probe = o.d_probe ? (o.d_c2pos + 1u) << quest_n5::kN5CmpProbeShift : 0u;
  for (uint32_t eye = 0; eye < 2; ++eye) {
    if (!(eyes & (1u << eye))) continue;
    const float* f = windows ? win[eye] : win[0];
    const int32_t push[8] = {int32_t(o.w), int32_t(o.h),
                             ((ds_aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? 1 : 0) | (o.cov_depth[eye] ? 2 : 0) |
                                 int32_t(o.wl_n << 8) | int32_t(probe),
                             sent_push,
                             int32_t(std::floor(f[0] * float(o.w))), int32_t(std::floor(f[1] * float(o.h))),
                             int32_t(std::ceil(f[2] * float(o.w))), int32_t(std::ceil(f[3] * float(o.h)))};
    dfn.vkCmdPushConstants(command_buffer, o.pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push);
    dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, o.pipeline_layout, 0, 1, &o.sets[eye],
                                0, nullptr);
    dfn.vkCmdDispatch(command_buffer, (o.w + 7) / 8, (o.h + 7) / 8, 1);
    if ((o.r8_eyes >> eye) & 1u) {
      // dm and o0 of this eye: the same push without the stencil term (bit 0) and the sentinel
      int32_t push8[8];
      std::memcpy(push8, push, sizeof(push8));
      push8[2] &= ~1;
      push8[3] = 0;
      dfn.vkCmdPushConstants(command_buffer, o.pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push8), push8);
      for (uint32_t k = 0; k < 2; ++k) {
        dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, o.pipeline_layout, 0, 1,
                                    &o.r8_sets[2 * k + eye], 0, nullptr);
        dfn.vkCmdDispatch(command_buffer, (o.w + 7) / 8, (o.h + 7) / 8, 1);
      }
    }
  }
  VkMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host,
                           0, nullptr, 0, nullptr);
  // back: the real images to their tracked layouts (the renderer's bookkeeping stays true); the twins stay sampled
  NdLaBarrier(dfn, command_buffer, o.color->resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, o.color->layout, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
              VK_ACCESS_SHADER_READ_BIT, cs.stages, cs.access);
  NdLaBarrier(dfn, command_buffer, o.depth->resource.image, ds_aspect, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
              o.depth->layout, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT, ds.stages, ds.access);
  o.pending = true;
  o.eyes = eyes;
  o.slot = active_frame_slot_;
  o.latch = s.latch_count;
  o.rb_frame = uint32_t(diagnostic_submitted_frame_);
  o.rb_lamps = o.lamps;
  o.rb_control = o.control;
  o.rb_mat = o.mat;
  o.rb_s5 = o.reads_s5;
  o.rb_chunk = o.chunk;
  o.rb_chunks = s.l.chunks.size();
  o.rb_st_pairs.swap(o.st_pairs);  // (no new sample is armed while this one is pending)
  o.st_pairs.clear();
  o.rb_st_view = o.st_view;
  o.rb_cov_depth = o.cov_depth;
  o.rb_wl_n = o.wl_n;
  o.rb_st_scissor = o.st_scissor;
  o.rb_st_range = o.st_range;
  o.rb_st_other = o.st_other;
  o.rb_st_other_ix = o.st_other_ix;
  // V zero: V's facts, its list copy, the sentinel, the chunk-time copies
  o.rb_v_bind = o.v_bind;
  o.rb_v_stage = o.v_stage;
  o.rb_ct_stage = o.ct_stage;
  o.rb_vlist.swap(o.vlist);
  o.vlist.clear();
  o.rb_sent_armed = o.sent_armed;
  o.rb_sent_x = o.sent_x;
  o.rb_sent_y = o.sent_y;
  o.rb_v_cmd = o.v_cmd;
  o.rb_ct_scissor = o.ct_scissor;
  // the D sample's facts for its l-sample line (d=) and the readback's verdict rules
  o.rb_d = o.d;
  o.rb_dmg = o.dmg;
  o.rb_title = d_rerec;
  o.rb_quads = o.d_quads;
  o.rb_ttrec = d_trerec;  // (the title commands re-recorded into T)
  o.rb_ex = o.d_ex;
  o.rb_c2fb = o.d_c2fb;
  o.rb_c2pos = o.d_c2pos;
  o.rb_c2iso = o.d_c2iso;
  o.rb_c2nb = o.d_c2nb;
  o.rb_probe = o.d_probe;
  o.rb_c2clear = o.d_c2clear;
  o.rb_va_ok = o.va_ok;
  o.rb_r8 = o.r8 && o.r8_eyes;
  o.rb_r8_eyes = o.r8_eyes;
  o.rb_r8_why = o.r8_why;
  o.rb_r8_rerec = o.r8_rerec;
  o.rb_r8_armed = o.r8_armed;
  o.rb_twin = o.twin;
  o.rb_cxmode=o.d?o.cxmode:0; o.rb_cxremoved=o.cxremoved;
  o.rb_cxbase=o.cxbase; o.rb_cxtrial=o.cxtrial;
  o.rb_dq_mode = o.dq_mode;
  if (o.d) o.rb_d_title = o.d_title;
  else o.rb_d_title.clear();
  o.rb_xl = o.d ? o.d_xl : quest_n5::N5DXlCov{};
  if (o.d) {
    ++D.acc.or_v;
    D.acc.or_title += d_rerec;
    D.acc.AddOrXl(o.d_xl);
  }
  ++s.c.l_or_samples;
}

// CompleteNativeFrameSlot (beside O-SEFT's): O-N5's verdicts after the slot fence.
void Gta4NativeGraphicsSystem::N5LOnSlotCompleted(uint32_t slot) {
  N5State& s = *n5_;
  N5State::LOracle& o = s.l.lo;
  if (!o.pending || slot != o.slot || s.latch_count == o.latch || !o.result.mapping) return;
  o.pending = false;
  if (!o.coherent && s.device) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = o.result.memory;
    range.size = VK_WHOLE_SIZE;
    s.device->functions().vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
  }
  bool fail = false;
  // (O-N5 V zero; diagnostics only) the fence-time checks: V's list / VS bank / shared block bytes in the slot's arena
  // against what V bound (the list: memcmp with vlist; the banks: FNV-1a 64 against their hash at the bind) - -1 not
  // checked (arena re-based: rebased=1, or nothing recorded), 1 the same, 0 differs (must-zero: l_v_*_bad); the
  // carrier's stage 4 / 5 page slots against V's reading (the page table only: the command may be retired). This slot's
  // arena is not reset before this call (CompleteNativeFrameSlot resets it after N5OnSlotCompleted).
  int8_t vz_list = -1, vz_vs = -1, vz_sh = -1, vz_slot = -1;
  bool vz_rebased = false;
  {
    const N5State::BindFacts& b = o.rb_v_bind;
    const bool arena_ok = b.valid && slot < frame_constant_arenas_.size() &&
                          frame_constant_arenas_[slot].storage.buffer == b.arena &&
                          frame_constant_arenas_[slot].storage.mapping;
    vz_rebased = b.valid && !arena_ok;
    if (arena_ok && b.list_map && o.rb_vlist.size() * 4 == quest_n5::kN5UploadBytes)
      vz_list = std::memcmp(b.list_map, o.rb_vlist.data(), quest_n5::kN5UploadBytes) == 0 ? 1 : 0;
    if (arena_ok && b.hashed && b.vs_map) vz_vs = quest_n5::N5Fnv64(b.vs_map, kVertexConstantsSize) == b.vs_hash;
    if (arena_ok && b.hashed && b.sh_map)
      vz_sh = quest_n5::N5Fnv64(b.sh_map, sizeof(NativeSharedConstants)) == b.sh_hash;
    vz_slot = N5StageSlotsSame(o.rb_v_stage, native_descriptor_pages_);
    s.c.l_v_list_bad += vz_list == 0;
    s.c.l_v_vs_bad += vz_vs == 0;
    s.c.l_v_sh_bad += vz_sh == 0;
    s.c.l_v_slot_bad += vz_slot == 0;
  }
  // the l-sample vk= list / vs / sh: r for a check the re-based arena left undone (V bound, the slot's arena buffer
  // is no longer the bind's), so an unchecked V that bound nothing hashed ('-') is told apart from it
  const auto vk_tri = [vz_rebased](int8_t v) { return v < 0 && vz_rebased ? "r" : quest_n5::N5Tri(v); };
  // vzero_log: an l-sample of the V-zero shape (n5_list.h N5VZeroShape: every lit px a cov_miss, no extra light -
  // INVALID without sent=ok, judged with it) or a sentinel miss writes "n5 l-vzero f= eye= kind=fail chunk= lamps= lit=
  // cov_miss= sent= sent_px= sent_bits= list_same= vs_same= sh_same= slot_same= rebased= v_n= v_cmd= sc_ct= v[<bind>]
  // v_stage[<stage>] ct_stage[<stage>]
  // live_f= live[<bind>] live_stage[<stage>]"; the first lit PASS sample of the process writes the same line with
  // kind=ref (the good process's values to set them against). At most kN5VzLogMax fail lines per process.
  const auto vzero_log = [&, this](uint32_t eye, const quest_n5::N5CmpStats& st, quest_n5::N5SentState ss,
                                   const char* kind) {
    N5State::LOracle& lo = n5_->l.lo;
    const N5State::LState& L = n5_->l;
    const auto& c = lo.rb_ct_scissor;
    NfgLog(fmt::format(
        "n5 l-vzero f={} eye={} kind={} chunk={}/{} lamps={} lit={} cov_miss={} cov_extra={} sent={} sent_px={},{} "
        "sent_bits={}/{}/{} list_same={} vs_same={} sh_same={} slot_same={} rebased={} v_n={} v_cmd={} "
        "sc_ct={},{},{},{} v[{}] v_stage[{}] ct_stage[{}] live_f={} live[{}] live_stage[{}]",
        lo.rb_frame, eye ? "R" : "L", kind, lo.rb_chunk, lo.rb_chunks, lo.rb_lamps, st.lit, st.cov_miss, st.cov_extra,
        quest_n5::kSentNames[ss], lo.rb_sent_x, lo.rb_sent_y, st.sent_alt, st.sent_before, st.sent_ref,
        quest_n5::N5Tri(vz_list), quest_n5::N5Tri(vz_vs), quest_n5::N5Tri(vz_sh), quest_n5::N5Tri(vz_slot),
        vz_rebased ? 1 : 0, n5_->c.l_or_samples,
        lo.rb_v_cmd == SIZE_MAX ? std::string("-") : std::to_string(lo.rb_v_cmd), c[0], c[1], c[2], c[3],
        N5BindText(lo.rb_v_bind), N5StageText(lo.rb_v_stage), N5StageText(lo.rb_ct_stage),
        L.live_frame == UINT32_MAX ? std::string("-") : std::to_string(L.live_frame), N5BindText(L.live_bind),
        N5StageText(L.live_stage)));
  };
  // stencil_log: a FAIL sample with stencil differences (`words` = that eye's result words) writes "n5 l-stencil f=
  // eye= chunk= lamps= pairs= cmds=<head>-<tail> other=<n>[:<cmd>,..] x= y= ref= before= cls= counts= bits= box=
  // shift=o0,o1 vp=vx,vy,vw,vh right= sc= hits=<k,..> maybe=<k,..> box_hits=<n> box_maybe=<n>" - the chunk's command
  // range and its draws that are no pair's (other: suspects the lookup cannot see), the chunk's admitted pairs whose
  // footprint (n5_plan.h N5StLookup: the mark's / the contribution's mesh ball, the RGB support; the eye's shift)
  // holds the first differing px (hits), whose mesh footprint is unknown (maybe), and how many may hold some px of the
  // box; then one "n5 l-stencil pair f= eye= <N5StPairText>" line per hit / maybe (at most
  // kN5StPairLines: the logcat line limit). At most kN5StLogMax samples per process (a FAIL latches L off: one per
  // latch). A lambda, not a member: graphics_system.h stays the RC base text (quest/ndp/tests/ rc_off_check.py).
  const auto stencil_log = [this](uint32_t eye, const uint32_t* words) {
    N5State::LOracle& o = n5_->l.lo;
    constexpr uint32_t kN5StLogMax = 4, kN5StPairLines = 24;
    if (o.st_logged >= kN5StLogMax) return;
    ++o.st_logged;
    const quest_n5::N5CmpStats st = quest_n5::N5ParseCmp(words);
    const quest_n5::N5StFirst& sf = st.st_first;
    const quest_n5::N5View& v = o.rb_st_view;
    std::vector<uint32_t> hits, maybe, box_hits, box_maybe;
    if (sf.valid) quest_n5::N5StLookup(o.rb_st_pairs, v, eye, sf.x, sf.y, sf.x, sf.y, hits, maybe);
    if (st.st_box_ok)
      quest_n5::N5StLookup(o.rb_st_pairs, v, eye, int32_t(st.st_box[0]), int32_t(st.st_box[1]), int32_t(st.st_box[2]),
                           int32_t(st.st_box[3]), box_hits, box_maybe);
    const auto list = [&](const std::vector<uint32_t>& ks) {
      if (ks.empty()) return std::string("-");
      std::string t;
      for (uint32_t k : ks) t += (t.empty() ? "" : ",") + std::to_string(o.rb_st_pairs[k].pos);
      return t;
    };
    const auto& sc = o.rb_st_scissor;
    // other=<n>[:<cmd>,..]: the chunk's draws that are no pair's mark / contribution (invisible to hits)
    std::string other = std::to_string(o.rb_st_other);
    for (uint32_t i = 0; i < o.rb_st_other && i < o.rb_st_other_ix.size(); ++i)
      other += (i ? "," : ":") + std::to_string(o.rb_st_other_ix[i]);
    NfgLog(fmt::format("n5 l-stencil f={} eye={} chunk={}/{} lamps={} pairs={} cmds={}-{} other={} x={} y={} ref={} "
                       "before={} cls={} counts={}:{}:{} bits={:#04x} box={} shift={},{} vp={},{},{},{} right={} "
                       "sc={},{},{},{} hits={} maybe={} box_hits={} box_maybe={}",
                       o.rb_frame, eye ? "R" : "L", o.rb_chunk, o.rb_chunks, o.rb_lamps, o.rb_st_pairs.size(),
                       o.rb_st_range[0], o.rb_st_range[1], other,
                       sf.valid ? sf.x : -1, sf.valid ? sf.y : -1, sf.valid ? sf.ref : -1, sf.valid ? sf.before : -1,
                       sf.valid && sf.cls < quest_n5::kStClsCount ? quest_n5::kStClsNames[sf.cls] : "-",
                       st.st_cls[quest_n5::kStClsFF], st.st_cls[quest_n5::kStClsToFF], st.st_cls[quest_n5::kStClsOther],
                       st.st_bits,
                       st.st_box_ok ? fmt::format("{},{},{},{}", st.st_box[0], st.st_box[1], st.st_box[2], st.st_box[3])
                                    : std::string("-"),
                       v.o[0], v.o[1], v.vx, v.vy, v.vw, v.vh, v.right ? 1 : 0, sc[0], sc[1], sc[2], sc[3], list(hits),
                       list(maybe), box_hits.size(), box_maybe.size()));
    uint32_t n = 0;
    for (const std::vector<uint32_t>* ks : {&hits, &maybe})
      for (uint32_t k : *ks) {
        if (n++ >= kN5StPairLines) continue;
        NfgLog(fmt::format("n5 l-stencil pair f={} eye={} {}", o.rb_frame, eye ? "R" : "L",
                           quest_n5::N5StPairText(o.rb_st_pairs[k], v, eye, sf.x, sf.y)));
      }
    if (n > kN5StPairLines)
      NfgLog(fmt::format("n5 l-stencil pair f={} eye={} more={}", o.rb_frame, eye ? "R" : "L", n - kN5StPairLines));
  };
  // cover_log: a FAIL sample with cov_miss (the title lit px that N5 left at BEFORE) writes (kind=miss; kind=extra -
  // the first cov_extra px in the window, words 60..63, N5 lit it and the title did not - on a FAIL with cov_extra_win
  // or a judged sample with cov_extra_win >= kN5ExtLogMin, its own cap kN5ExtLogMax; the lamp lines then carry
  // N5G7LampText: the lamp whose support holds the px and whether it lies outside the mark's hull)
  // "n5 l-cover f= eye= kind= chunk= lamps= x= y= depth= dbits= rgb_x= rgb_y= tile=tx,ty tmask= bin= w_sh= bmask=
  // hdr=<lamps>,
  // <tiles_x>x<tiles_y>,<flags>,<fam_mask> bins=<bin_k>,<bin_b>,<bin_s> c209=<z>,<w> vp=vx,vy,vw,vh hxy=hx,hy z=zmin,zmax
  // neg11= right= o=o0,o1 sc= support=<k,..>|-" - the first missed px (n5_cmp.comp words 53..56; else the first RGB
  // difference, word 13, with no depth), the D/S twin's depth there (-: not bound), the tile mask and the z-bin
  // (shader math on the packed list, n5_list.h N5ShaderBin; -1 = the all-ones mask), the list header and the view the
  // pack used, and the chunk lamps whose RGB support holds the scene point (rho < 1) - then one "n5 l-cover lamp f=
  // eye= <n5_list.h N5CoverLampText>" line per chunk lamp (support holders first, by rho; at most kN5CovLampLines,
  // then more=). So one device FAIL names the gate: tile=0 (the tile mask), bin=0 (the z-bin), depth 0 (the sky exit),
  // both 1 on a holder (the family's own early-out / gate, or the inputs: the depth N5 fetched is not this one), no
  // holder at all (the light is not this chunk's support: projection / centre / radius inputs). At most kN5CovLogMax
  // samples per process (a FAIL latches L off anyway). Reads o.list (the sample's packed words: no new sample is armed
  // while one is pending) and o.rb_st_pairs (each lamp's N5LampSrc). A lambda (graphics_system.h stays the RC base
  // text).
  // kind=extra: FAIL samples have their own slots (kN5ExtFailLogMax; a FAIL latches L off, so it is the process's last
  // sample and must never find the cap spent), PASS samples above the validator's per-sample gate (n5_list.h
  // kN5LExtraMax) up to kN5ExtLogMax eye-samples per process, with at most kN5ExtLampLines lamp lines (the support
  // holders come first).
  const auto cover_log = [this](uint32_t eye, const quest_n5::N5CmpStats& st, bool extra, bool is_fail) {
    N5State::LOracle& o = n5_->l.lo;
    constexpr uint32_t kN5CovLogMax = 4, kN5ExtLogMax = 32, kN5ExtFailLogMax = 8, kN5CovLampLines = 24,
                       kN5ExtLampLines = 8;
    uint32_t& logged = !extra ? o.cov_logged : is_fail ? o.ext_fail_logged : o.ext_logged;
    const uint32_t cap = !extra ? kN5CovLogMax : is_fail ? kN5ExtFailLogMax : kN5ExtLogMax;
    const uint32_t lamp_lines = extra && !is_fail ? kN5ExtLampLines : kN5CovLampLines;
    if (logged >= cap || o.list.size() < size_t(quest_n5::kN5UsedVec4) * 4 || eye > 1) return;
    ++logged;
    const char* kind = extra ? "extra" : "miss";
    const uint32_t* words = o.list.data();
    const quest_n5::N5CovFirst& cf = extra ? st.extra_first : st.cov_first;
    const quest_n5::N5View& v = o.rb_st_view;
    const int32_t x = cf.valid ? cf.x : st.rgb_x, y = cf.valid ? cf.y : st.rgb_y;
    const bool have_depth = cf.valid && o.rb_cov_depth[eye];
    float depth = std::numeric_limits<float>::quiet_NaN();
    if (have_depth) std::memcpy(&depth, &cf.depth_bits, 4);
    float w_sh = 0.0f;
    const int32_t bin = have_depth ? quest_n5::N5ShaderBin(words, depth, false, &w_sh) : -2;
    const std::array<uint32_t, 4> tm = quest_n5::N5WordsTileMask(words, x, y);
    const std::array<uint32_t, 4> bm = quest_n5::N5WordsBinMask(words, bin);
    // the chunk's lamps by rho (the scene point under the px against each support; unknown rho last)
    struct Row {
      double rho;
      size_t i;
    };
    std::vector<Row> rows;
    std::string support;
    for (size_t i = 0; i < o.rb_st_pairs.size(); ++i) {
      const quest_n5::N5StPair& d = o.rb_st_pairs[i];
      if (!d.src_ok) continue;
      double rho = -1.0, P[3], wp = 0.0;
      if (have_depth && x >= 0 && quest_n5::N5UnprojectPx(d.src.mark_vp, v, eye, x, y, double(depth), P, &wp))
        rho = quest_n5::N5SupportRho(d.src, P);
      rows.push_back({rho, i});
      if (rho >= 0.0 && rho < 1.0) support += (support.empty() ? "" : ",") + std::to_string(d.pos);
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
      const double ka = a.rho < 0.0 ? 1e300 : a.rho, kb = b.rho < 0.0 ? 1e300 : b.rho;
      return ka < kb;
    });
    const auto& sc = o.rb_st_scissor;
    NfgLog(fmt::format(
        "n5 l-cover f={} eye={} kind={} chunk={}/{} lamps={} x={} y={} depth={} dbits={:#010x} rgb_x={} rgb_y={} "
        "tile={},{} tmask={:08x}.{:08x}.{:08x}.{:08x} bin={} w_sh={} bmask={:08x}.{:08x}.{:08x}.{:08x} "
        "hdr={},{}x{},{:#x},{:#x} bins={},{},{} c209={},{} vp={},{},{},{} hxy={},{} z={},{} neg11={} right={} o={},{} "
        "sc={},{},{},{} support={}",
        o.rb_frame, eye ? "R" : "L", kind, o.rb_chunk, o.rb_chunks, o.rb_lamps, x, y,
        have_depth ? fmt::format("{:.9g}", depth) : std::string("-"), cf.valid ? cf.depth_bits : 0xFFFFFFFFu,
        st.rgb_x, st.rgb_y, x >= 0 ? (x >> quest_n5::kN5TileShift) : -1,
        y >= 0 ? (y >> quest_n5::kN5TileShift) : -1, tm[0], tm[1], tm[2], tm[3], bin, w_sh, bm[0], bm[1], bm[2],
        bm[3], words[4 * 4 + 2], words[4 * 4 + 3], words[5 * 4 + 0], words[5 * 4 + 3], words[6 * 4 + 1],
        quest_n5::N5WordF(words, 4 * 4 + 0), quest_n5::N5WordF(words, 4 * 4 + 1), quest_n5::N5WordF(words, 6 * 4 + 0),
        quest_n5::N5WordF(words, 3 * 4 + 2), quest_n5::N5WordF(words, 3 * 4 + 3), v.vx, v.vy, v.vw, v.vh, v.hx, v.hy,
        v.zmin, v.zmax, v.neg11 ? 1 : 0, v.right ? 1 : 0, v.o[0], v.o[1], sc[0], sc[1], sc[2], sc[3],
        support.empty() ? std::string("-") : support));
    uint32_t n = 0;
    for (const Row& r : rows) {
      if (n++ >= lamp_lines) continue;
      const quest_n5::N5StPair& d = o.rb_st_pairs[r.i];
      NfgLog(fmt::format("n5 l-cover lamp f={} eye={} kind={} {} {}", o.rb_frame, eye ? "R" : "L", kind,
                         quest_n5::N5CoverLampText(d.src, d.pos, d.pair, v, words, eye, x, y, double(depth)),
                         quest_n5::N5G7LampText(d, v, eye, x, y, double(depth))));
    }
    if (n > lamp_lines)
      NfgLog(fmt::format("n5 l-cover lamp f={} eye={} kind={} more={}", o.rb_frame, eye ? "R" : "L", kind,
                         n - lamp_lines));
  };
  // a D sample's occlusion counts (value, availability per query; no wait: a query not yet available - impossible
  // after the slot fence - or never begun is unknown, -1)
  uint64_t dq[quest_n5::kN5DqQueries][2] = {};
  bool dq_read = false;
  if (o.rb_d && o.dq_pool && s.device) {
    const VkResult qr = s.device->functions().vkGetQueryPoolResults(
        s.device->device(), o.dq_pool, 0, quest_n5::kN5DqQueries, sizeof(dq), dq, sizeof(dq[0]),
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    dq_read = qr == VK_SUCCESS || qr == VK_NOT_READY;
  }
  for (uint32_t e = 0; e < 2; ++e) {
    const bool available = (o.eyes >> e) & 1u;
    quest_n5::N5CmpStats st;
    // the 64 statistics words and the lamp words (o.rb_wl_n lamps with a rect)
    std::array<uint32_t, quest_n5::kN5CmpEyeWords> wa{};
    uint32_t* w = wa.data();
    if (available) {
      std::memcpy(w, o.result.mapping + N5CmpRegion(0, e), sizeof(uint32_t) * wa.size());
      st = quest_n5::N5ParseCmp(w, o.rb_wl_n);
    }
    // the sentinel of this eye (off / unseen / ok / miss)
    const quest_n5::N5SentState ss = available ? quest_n5::N5SentinelState(o.rb_sent_armed, st) : quest_n5::kSentOff;
    // the tolerance verdict; V zero (n5_list.h N5VZeroOf: a sentinel miss, or the V-zero shape the sentinel cannot
    // clear - off / unseen) is an oracle failure: INVALID (j.vzero). The shape with sent=ok is judged (V ran, N5 lit
    // nothing: every lamp lost whole - j.chunk_lost, a FAIL)
    const bool vz_shape = available && quest_n5::N5VZeroShape(st);
    // a D sample is judged as with sent=ok (n5_list.h N5DSentJudged: V's B is live B's own draw(); the V-zero shape
    // there is a whole-block light loss - chunk_lost, FAIL / CONTROL_OK - not INVALID); the line and the sentinel
    // counters keep the true state (off)
    quest_n5::N5LJudge j =
        quest_n5::N5Judge(st, o.rb_control, !available, e, o.rb_s5, quest_n5::N5DSentJudged(o.rb_d, ss));
    // a D control whose damage could not apply (n5_list.h N5DOracleDamage returned 0: no listed lamp, no tile, c10
    // without bins) damaged nothing: VACUOUS (counted, never a proof, never BLIND); run_validate mirrors it (dmg:0)
    if (o.rb_d) quest_n5::N5DOracleVacuous(j, o.rb_control, o.rb_dmg, st);
    // no reach: a BLIND D control sample whose own compare proves no damage of it could FAIL it is VACUOUS (n5_list.h
    // N5DNoReachOf: lit < 4, c1 within its budget, faint va, c2's isolated dropped lamp dark); kd = c2's dropped lamp's
    // probe over its whole rect on this eye (its rect neighbours dropped with it: no B lamp left to light that rect -
    // clear): t4 / n5 / l from the probe's own words (n5_list.h kCwProbeT4..Lit; the lamp keeps its exclusive-px words,
    // the whole-lamp term's)
    quest_n5::N5DKd kd;
    if (available && o.rb_d && o.rb_control == quest_n5::kCtlDropBig && o.rb_c2pos < o.rb_wl_n) {
      kd.on = true;
      kd.clear = o.rb_probe && ((o.rb_c2clear >> e) & 1u) != 0;
      kd.t4 = uint32_t(st.probe_t4);
      kd.n5 = uint32_t(st.probe_n5);
      kd.l = uint32_t(st.probe_lit);
    }
    st.va_ok = st.va_ok && o.rb_va_ok;
    if (o.rb_d) quest_n5::N5DOracleNoReach(j, o.rb_control, st, kd);
    // the eye's title proof: ALT's and T's title commands per eye by their occlusion counts (n5_list.h N5DqEyeCount /
    // N5DTitleProof); without it the eye's T may lack the title light ALT has (the right eye is the tape's replay of
    // both scopes): INVALID, an oracle failure (run_validate n5_d_title_proof mirrors it) and ALT0's (pair kN5DqAlt0)
    // against T's: without it this eye has no R8 (r8w title)
    int64_t dqc[quest_n5::kN5DqPairs] = {-1, -1, -1, -1};
    for (uint32_t k = 0; k < quest_n5::kN5DqPairs; ++k)
      if (dq_read)
        dqc[k] = quest_n5::N5DqEyeCount(o.rb_dq_mode[k], e, dq[2 * k][1] != 0, dq[2 * k][0], dq[2 * k + 1][1] != 0,
                                        dq[2 * k + 1][0]);
    const bool t_proof = quest_n5::N5DTitleProof(o.rb_title, dqc[quest_n5::kN5DqAlt], dqc[quest_n5::kN5DqT]);
    const bool t0_proof = quest_n5::N5DTitleProof(o.rb_title, dqc[quest_n5::kN5DqAlt0], dqc[quest_n5::kN5DqT]);
    const double dq_ratio = quest_n5::N5DqRatio(dqc[quest_n5::kN5DqAlt], dqc[quest_n5::kN5DqT]);  // (D3)
    // the undamaged twin on a control sample: the eye's dm (ALT0 vs ALT) and o0 (REF vs ALT0) words, both against T,
    // decide the eye (n5_list.h N5DOracleR8; the no-reach reason above stays on the line as a note). with the damage
    // count (C5), the main compare's class mismatches and the lamps dm lost whole that REF lights (C1: N5DR8LampsProven
    // over both compares' lamp words), armed (C3); ALT0's title proof (C2) gates it
    quest_n5::N5DR8In r8in;
    r8in.armed = available && quest_n5::N5DR8Armed(o.rb_d, o.rb_control);
    r8in.dmg = o.rb_dmg;
    r8in.main_cls = st.cls;
    const bool r8_drawn = available && o.rb_d && o.rb_r8 && ((o.rb_r8_eyes >> e) & 1u);
    if (r8_drawn && t0_proof) {
      std::array<uint32_t, quest_n5::kN5CmpEyeWords> wdm{}, wo0{};
      std::memcpy(wdm.data(), o.result.mapping + N5CmpRegion(1, e), sizeof(uint32_t) * wdm.size());
      r8in.dm = quest_n5::N5ParseCmp(wdm.data(), o.rb_wl_n);
      std::memcpy(wo0.data(), o.result.mapping + N5CmpRegion(2, e), sizeof(uint32_t) * wo0.size());
      r8in.o0 = quest_n5::N5ParseCmp(wo0.data(), o.rb_wl_n);
      r8in.lp = quest_n5::N5DR8LampsProven(wdm.data(), wo0.data(), o.rb_wl_n);
      r8in.on = true;
    }
    if (o.rb_d) quest_n5::N5DOracleR8(j, o.rb_control, r8in);
    // r8w=: why this eye has no R8 (0 ok: measured; n5_list.h kN5R8WhyNames)
    // (not armed - neither a proving control nor the twin self-check -: off; the sample's own reason - seed / draw /
    // rerec -; ALT0 drawn on this eye without its title proof: title; else this eye had no ALT0 / dtwin0 view: views)
    uint8_t r8w = quest_n5::kN5R8WhyViews;
    if (!o.rb_d || !o.rb_r8_armed) r8w = quest_n5::kN5R8WhyOff;
    else if (r8in.on) r8w = quest_n5::kN5R8WhyOk;
    else if (o.rb_r8_why != quest_n5::kN5R8WhyOk) r8w = o.rb_r8_why;
    else if (r8_drawn) r8w = quest_n5::kN5R8WhyTitle;
    // dm= adds :<d8>:<lp>:<cls> - the lit px > 8 ULP apart (n5_list.h N5CmpStats d8), the lamps lost whole that REF
    // lights (lp; dm only, 0 on o0) and the class mismatches
    const auto r8_text = [&](const quest_n5::N5CmpStats& c, uint32_t lp) {
      return r8in.on ? fmt::format("{}:{}:{}:{}:{}:{}:{}:{}", c.diff, c.lit, c.d4, c.wl.lost,
                                   quest_n5::N5VZeroShape(c) ? 1 : 0, c.d8, lp, c.cls)
                     : std::string("-");
    };
    // (check D1) only a non-FAIL verdict is demoted (n5_list.h N5DTitleDemote): a real FAIL on an eye without the
    // proof stays FAIL - counted, and it latches D off below
    j.v = quest_n5::N5DTitleDemote(o.rb_d, available, t_proof, j.v);
    if(o.rb_cxmode && o.rb_d) {
      const auto& dm=r8in.dm;
      const bool ok=o.rb_cxbase==1 && o.rb_cxtrial==1 && r8in.on && t_proof && t0_proof &&
                    o.rb_r8_eyes==3 && dm.px==uint64_t(1440)*1488 && dm.lit>0;
      const bool changed=dm.diff || dm.a_diff || dm.cls || dm.exact_lit!=dm.lit;
      if(o.rb_cxmode==1 && ok && changed) s.cxstop=true;
      NfgLog(fmt::format("CXCON oracle mode={} f={} e={} ok={} base={} trial={} rm={} px={} lit={} exact={} "
                         "diff={} alpha={} cls={} stop={} verdict={}",
                         o.rb_cxmode,o.rb_frame,e,ok?1:0,o.rb_cxbase,o.rb_cxtrial,o.rb_cxremoved,dm.px,dm.lit,
                         dm.exact_lit,dm.diff,dm.a_diff,dm.cls,s.cxstop?1:0,int(j.v)));
    }
    s.c.l_tally.Add(j, e);
    fail |= j.v == quest_n5::kLvFail;
    if (available) {
      if (ss == quest_n5::kSentOk) ++s.c.l_sent_ok;
      else if (ss == quest_n5::kSentMiss) ++s.c.l_sent_miss;
      else if (ss == quest_n5::kSentUnseen) ++s.c.l_sent_unseen;
      else ++s.c.l_sent_off;
    }
    // the stencil term's diagnostics: st_x / st_y / st_ref / st_before = the first differing px and its bytes (-1:
    // none), st_cls = differing px by n5_list.h N5StCls (ff_to_x:x_to_ff:other), st_bits = the OR of the byte XORs,
    // st_win = those in the window, st_box = their bounding box (-: none)
    const quest_n5::N5StFirst& sf = st.st_first;
    const std::string st_box = st.st_box_ok ? fmt::format("{},{},{},{}", st.st_box[0], st.st_box[1], st.st_box[2],
                                                          st.st_box[3])
                                            : std::string("-");
    // the window ULP histogram, so the floor (kN5P99Floor) can be re-derived from device lines exactly
    std::string hist_text, hist_per_text;
    for (uint32_t b = 0; b < quest_n5::kN5HistBins; ++b) {
      hist_text += (b ? "." : "") + std::to_string(st.hist_win[b]);
      hist_per_text += (b ? "." : "") + std::to_string(st.hist_per[b]);  // (hp=, the periphery's bins)
    }
    // the whole-lamp term: wl=lost:,alive:,undec:,of: and wl_k=<the first lost lamps' chunk positions>|-
    std::string wl_k;
    for (uint32_t i = 0; i < st.wl.lost && i < st.wl.lost_pos.size(); ++i)
      wl_k += (i ? "," : "") + std::to_string(st.wl.lost_pos[i]);
    if (wl_k.empty()) wl_k = "-";
    NfgLog(fmt::format(
        "n5 l-sample f={} eye={} chunk={}/{} lamps={} ctl={} neg={} px={} lit={} lit_win={} p50={} p99={} p999={} "
        "p99_per={} max_win={} max_per={} cov_miss={} cov_extra={} cov_miss_win={} cov_extra_win={} lost_win={} "
        "gain_win={} cov={} a_diff={} stencil={} st_x={} st_y={} st_ref={} st_before={} st_cls={}:{}:{} st_bits={:#04x} "
        "st_win={} st_box={} rgb_x={} rgb_y={} class={} exact={} strict={} ext={} mat={} p99f={} hw={} sent={} "
        "hp={} d4={} d4_win={} d4max={} wl=lost:{},alive:{},undec:{},of:{} wl_k={} wl_t4={} vz={} vk={}{}{}{} old={}{} "
        "verdict={}{}",
        o.rb_frame, e ? "R" : "L", o.rb_chunk, o.rb_chunks, o.rb_lamps,
        quest_n5::kControlNames[o.rb_control < quest_n5::kCtlCount ? o.rb_control : 0], o.rb_control, st.px, st.lit,
        st.lit_win, j.p50, j.p99, j.p999, j.p99_per, st.max_win, st.max_per, st.cov_miss, st.cov_extra,
        st.cov_miss_win, st.cov_extra_win, st.lost_win, st.gain_win, j.cov_pass ? 1 : 0, st.a_diff, st.stencil,
        sf.valid ? sf.x : -1, sf.valid ? sf.y : -1, sf.valid ? sf.ref : -1, sf.valid ? sf.before : -1,
        st.st_cls[quest_n5::kStClsFF], st.st_cls[quest_n5::kStClsToFF], st.st_cls[quest_n5::kStClsOther], st.st_bits,
        st.st_win, st_box, st.rgb_x, st.rgb_y, st.cls, st.exact_lit, j.strict_pass ? 1 : 0, j.ext_pass ? 1 : 0,
        o.rb_mat == 1 ? "live" : o.rb_mat == 2 ? "dual" : o.rb_mat == 3 ? "nos5" : "off", j.p99f, hist_text,
        quest_n5::kSentNames[ss], hist_per_text, st.d4, st.d4_win, quest_n5::N5TolMax(st.px), st.wl.lost,
        st.wl.alive, st.wl.undec, st.wl.n, wl_k, st.wl.first_t4, j.vzero ? 1 : 0,
        // vk=<list><vs><sh><slot>: this sample's fence checks (the vz= counters per sample; - not checked: nothing
        // bound hashed - a D V whose B drew nothing -; r not checked: the arena re-based (list / vs / sh only); 1 the
        // same; 0 changed). On D list is always - or r (o.vlist = o.list is empty: V draws list v2)
        vk_tri(vz_list), vk_tri(vz_vs), vk_tri(vz_sh), quest_n5::N5Tri(vz_slot),
        quest_n5::kLVerdictNames[j.v_exact],
        // a D sample: d=b:<B lamps>,t:<title commands V re-recorded>,q:<1: B as tile quads>,dmg:<the control's damage
        // count>
        // wl_out:<B lamps past the whole-lamp term's 255 rects>, tt:<title commands re-recorded into T>, av:<B lamps c2
        // avoided: their rect meets a title pair's>, c2fb:<1: c2 fell back to the biggest of all> av: is 0 (the avoid
        // rule is gone), ex:<the px of c2's dropped lamp exclusive against the other B lamps' rects, the smaller eye; 0
        // for any other control / the fallback>; dq=b:<B's samples>,a:<ALT's title commands' samples>,t:<T's>,m:<the
        // three pairs' begin modes, n5_list.h N5DqMode>,ok:<the eye's title proof> (-1: unknown); (check D3) appended
        // ,r:<ALT / T title count ratio, n5_list.h N5DqRatio; -: unknown or T 0>
        // ,iso:<1: c2 dropped a lamp isolated in every eye>,nb:<the lamps c2 dropped with it: its rect neighbours>
        // after ex:; then va=<va_t4>:<va_n4> (the eye's lit px more than 4 ULP from BEFORE on REF / on ALT;
        // - unread), kd=<clear>:<t4>:<n5> (c2's dropped lamp's probe words on this eye - clear 1: the probe ran with
        // its rect neighbours gone; - no dropped lamp with a rect) and nr=<n5_list.h N5DNoReach: 0, or why the BLIND
        // became VACUOUS>
        // kd= adds :<l> (the rect's px REF lit at all: the probe's own words now); then r8=<n5_list.h
        // N5DR8: 0 off, 1 ok, 2 none, 3 sub, 4 blind, 5 o0fail> r8w=<why no R8 on this eye: 0 measured, 1 off, 2 seed,
        // 3 draw, 4 rerec, 5 views> dm=<diff>:<lit>:<d4>:<lost>:<V-zero shape> (ALT0 vs ALT against T: diff = dmg_any,
        // d4 = dmg_px) o0=<the same of REF vs ALT0> (- each without R8)
        // r8= 6 resid, r8w= 6 title; dm= / o0= add :<d8>:<lp>:<cls>; dq= adds ,a0:<ALT0's title samples>,m0:<its begin
        // mode>,ok0:<its proof against T's; - not wanted> after r:
        o.rb_d ? fmt::format(" d=b:{},t:{},q:{},dmg:{},wl_out:{},tt:{},av:0,c2fb:{},ex:{},iso:{},nb:{} "
                             "dq=b:{},a:{},t:{},m:{}{}{},ok:{},r:{},a0:{},m0:{},ok0:{} va={} kd={} nr={} r8={} r8w={} dm={} o0={}",
                             o.rb_lamps, o.rb_title, o.rb_quads, o.rb_dmg,
                             o.rb_lamps > quest_n5::kN5CmpMaxLamps ? o.rb_lamps - quest_n5::kN5CmpMaxLamps : 0u,
                             o.rb_ttrec, o.rb_c2fb ? 1 : 0, o.rb_ex, o.rb_c2iso ? 1 : 0, o.rb_c2nb,
                             dqc[quest_n5::kN5DqB],
                             dqc[quest_n5::kN5DqAlt], dqc[quest_n5::kN5DqT], o.rb_dq_mode[0], o.rb_dq_mode[1],
                             o.rb_dq_mode[2], t_proof ? 1 : 0,
                             dq_ratio < 0.0 ? std::string("-") : fmt::format("{:.4f}", dq_ratio),
                             // ALT0's title pair: a0 = its count, m0 = its begin mode, ok0 = its proof against T's (-
                             // when the sample's ALT0 was not wanted)
                             dqc[quest_n5::kN5DqAlt0], o.rb_dq_mode[quest_n5::kN5DqAlt0],
                             o.rb_r8_armed ? (t0_proof ? "1" : "0") : "-",
                             st.va_ok ? fmt::format("{}:{}", st.va_t4, st.va_n4) : std::string("-"),
                             kd.on ? fmt::format("{}:{}:{}:{}", kd.clear ? 1 : 0, kd.t4, kd.n5, kd.l)
                                   : std::string("-"),
                             unsigned(j.noreach), unsigned(j.r8), unsigned(r8w), r8_text(r8in.dm, r8in.lp),
                             r8_text(r8in.o0, 0u)) +
                             // xl=t:<tx>x<ty>,ne:,hi:,er:,eb:,part:,last:,vic: - only on a sample whose list is XL
                             // (n5_list.h N5DXlCovText; a v2 line is unchanged)
                             quest_n5::N5DXlCovText(o.rb_xl)
               : std::string(),
        quest_n5::kLVerdictNames[j.v],
        available ? std::string() : " reason=unavailable(" + o.right_note + ")"));
    // (the l-stencil / l-cover diagnostics read L's v1 list and pair facts - not a D sample's)
    if (!o.rb_d && j.v == quest_n5::kLvFail && st.stencil) stencil_log(e, w);
    if (!o.rb_d && j.v == quest_n5::kLvFail && st.cov_miss) cover_log(e, st, false, true);
    // the extra light's lamp: a FAIL with extra px in the window, or a judged sample the validator's per-sample gate
    // n5_l_extra fails (> kN5LExtraMax, the same constant - was >= 16, so 9..15 px went unnamed)
    if (available && !o.rb_d && st.cov_extra_win &&
        ((j.v == quest_n5::kLvFail) || (j.v == quest_n5::kLvPass && st.cov_extra_win > quest_n5::kN5LExtraMax)))
      cover_log(e, st, true, j.v == quest_n5::kLvFail);
    // V zero: a FAIL of its shape or a sentinel miss (capped), and one reference line per process
    constexpr uint32_t kN5VzLogMax = 4;
    // (a V-zero sample is INVALID; the shape with sent=ok - judged - is logged as well)
    if (available && (j.vzero || vz_shape) && o.vz_logged < kN5VzLogMax) {
      ++o.vz_logged;
      vzero_log(e, st, ss, "fail");
    } else if (available && j.v == quest_n5::kLvPass && st.lit && !o.vz_ref_logged) {
      o.vz_ref_logged = true;
      vzero_log(e, st, ss, "ref");
    }
  }
  if (fail) {
    // a D sample's FAIL latches D (live B) off, as L's latches L
    s.failed |= (o.rb_d ? quest_n5::kN5D : quest_n5::kN5L) | quest_n5::kN5Oracle | quest_n5::kN5Neg;
    NfgLog(fmt::format("n5 O-N5 FAIL: {} latched off until gta4_quest_n5 changes (outside the tolerance: more "
                       "than 0.05 % of the eye's px off by more than 4 codes, or a lamp lost whole - report it)",
                       o.rb_d ? "D (live B)" : "L"));
    if (o.rb_d && o.d_fail_logged < 8) {
      // the FAILed D sample's title commands (V re-recorded them into ALT and T): a FAIL from a title command V
      // re-records differently from live shows here, not as B's
      ++o.d_fail_logged;
      std::string ix;
      for (size_t k = 0; k < o.rb_d_title.size() && k < 64; ++k) ix += (k ? "," : "") + std::to_string(o.rb_d_title[k]);
      NfgLog(fmt::format("n5 l-title f={} n={} cmds={}{}", o.rb_frame, o.rb_d_title.size(), ix.empty() ? "-" : ix,
                         o.rb_d_title.size() > 64 ? ",..." : ""));
    }
  }
}

// The frame end (beside N2EndFrame; outside any scope): a sample whose V was not reached runs it now.
void Gta4NativeGraphicsSystem::N5LEndFrame(VkCommandBuffer command_buffer) {
  N5State& s = *n5_;
  if (s.l.lo.armed_v && s.l.lo.seeded) N5OracleV(command_buffer);
  else if (s.l.lo.armed_v) ++s.c.l_v_drop;  // (armed, never seeded - must-zero)
  s.l.lo.armed_v = false;
  n5_l_frame_ = false;
  n5_l_or_frame_ = false;
  n5_l_head_ = n5_l_due_ = SIZE_MAX;
  n5_l_carrier_ = nullptr;
}

void Gta4NativeGraphicsSystem::N5LRelease() {
  if (!n5_) return;
  N5State::LState& L = n5_->l;
  N5State::LOracle& o = L.lo;
  const ui::vulkan::VulkanDevice* vd = n5_->device;
  if (vd) {
    const auto& dfn = vd->functions();
    const VkDevice device = vd->device();
    if (L.pool) dfn.vkDestroyDescriptorPool(device, L.pool, nullptr);
    if (L.module) dfn.vkDestroyShaderModule(device, L.module, nullptr);
    // the B module (it stands in L.module's slot only during B's re-record)
    if (L.d_module && L.d_module != L.module) dfn.vkDestroyShaderModule(device, L.d_module, nullptr);
    // (S3) the tile quads' modules, pipelines (the format x fragment-build cache) and set pool
    if (L.q_vs) dfn.vkDestroyShaderModule(device, L.q_vs, nullptr);
    if (L.q_fs) dfn.vkDestroyShaderModule(device, L.q_fs, nullptr);
    if (L.q_fs_diag) dfn.vkDestroyShaderModule(device, L.q_fs_diag, nullptr);
    for (const N5State::LState::QPipe& q : L.q_pipes)
      if (q.pipe) dfn.vkDestroyPipeline(device, q.pipe, nullptr);
    if (L.q_pool) dfn.vkDestroyDescriptorPool(device, L.q_pool, nullptr);
    // (BAKE pilot) the field draw's objects (bake_draw.inc)
    for (const N5State::LState::QPipe& q : L.bk_pipes)
      if (q.pipe) dfn.vkDestroyPipeline(device, q.pipe, nullptr);
    if (L.bk_pool) dfn.vkDestroyDescriptorPool(device, L.bk_pool, nullptr);
    if (L.bk_vs) dfn.vkDestroyShaderModule(device, L.bk_vs, nullptr);
    if (L.bk_fs) dfn.vkDestroyShaderModule(device, L.bk_fs, nullptr);
    if (L.bk_layout) {
      quest_stereo::SetExtraDrawLayout(VK_NULL_HANDLE);
      dfn.vkDestroyPipelineLayout(device, L.bk_layout, nullptr);
    }
    if (L.bk_set_layout) dfn.vkDestroyDescriptorSetLayout(device, L.bk_set_layout, nullptr);
    for (VkImageView v : o.real_views)
      if (v) dfn.vkDestroyImageView(device, v, nullptr);
    if (o.pipeline) dfn.vkDestroyPipeline(device, o.pipeline, nullptr);
    if (o.pipeline_layout) dfn.vkDestroyPipelineLayout(device, o.pipeline_layout, nullptr);
    if (o.sampler) dfn.vkDestroySampler(device, o.sampler, nullptr);
    if (o.pool) dfn.vkDestroyDescriptorPool(device, o.pool, nullptr);
    if (o.set_layout) dfn.vkDestroyDescriptorSetLayout(device, o.set_layout, nullptr);
    nd_dr::DestroyImage(vd, o.alt);
    nd_dr::DestroyImage(vd, o.before);
    nd_dr::DestroyImage(vd, o.dtwin);
    nd_dr::DestroyImage(vd, o.dtwin_t);
    nd_dr::DestroyImage(vd, o.alt0);
    nd_dr::DestroyImage(vd, o.dtwin0);
    if (o.dq_pool) dfn.vkDestroyQueryPool(device, o.dq_pool, nullptr);
  }
  if (o.result.buffer) DestroyNativeUploadBuffer(o.result);
  // (BAKE city) the image buffers: the streamer first forgets them (its worker idle, its snapshots dropped), then they go
  quest_bake::CityReleaseBuffers();
  n5_->d.bk_snap.reset();
  for (NativeUploadBuffer& b : L.bk_city)
    if (b.buffer) DestroyNativeUploadBuffer(b);
  L = N5State::LState{};
}
