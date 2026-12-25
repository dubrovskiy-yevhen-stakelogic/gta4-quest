// Track C: the render worker's side of the native draw path, behind gta4_quest_c (default 33796) -- MEASUREMENT
// SCAFFOLDING (C-0 shadow / census), not C-1: every admitted record is still expanded, filtered, stamped, retained and
// recorded as today; the shadow only adds worker work while on. Included by graphics_system.cpp inside
// rex::graphics::gta4_native after the lane glue (quest/lane/*.inc). The std-only types are quest/ndp/ndp_types.h.
//
// WHAT RUNS (bits of gta4_quest_c, uint32, hot reload, latched by the render worker at each Present for the next
// assembly frame, together with the six constant / hint cvars the build reads; any non-zero value turns it on):
//   per lean record, BEFORE QuestLeanExpandRecord (where the native path builds instead of expanding):
//     NdpAdmit: the C-1 class gates in order (quest_ndp::Adm; the first failure is counted adm_fail[...]);
//     NdpBuild: the NdpDraw of an admitted record from the record and its interns only (the material memo resolves
//       the shader objects through the worker's registry, as the M1 lane does). 1 of 64 records (outside check frames)
//       is timed: admitted -> adm_ns (gates + build), build_ns, lite_ns (the record-made NdLiteFacts the live path
//       also needs); refused -> ref_ns (the gates up to the refusal); clk_ns = an empty clock pair; and 1 of 64
//       pending-state applies (the title's coalesced Set* stream, which stays per record on a native path) -> pend_ns;
//   NdAfWorkerWrite's placement decision (NdpAfTap, ndp_af_tap_): heads placed one draw late (the writer makes the
//     PREVIOUS draw slot 0 of the new window and never stamps it), with the head / member mix (head_x, mem_x);
//   after the expansion and the real A-full writer: the writer's stamp copied into the shadow draw; members / chunk
//     heads counted per class;
//   W facet (bit 256, check frames every gta4_quest_c_n frames): NdpBuild + the check-side facts (memo signature,
//     required streams, pipeline identity, stream hashes, each under the expansion's own cvar) against the same facts
//     read off the expansion (quest_ndp::Diff -> field_bad[...]), and the record-made NdLiteFacts against the
//     command-made ones (lite_bad[...]); a check-frame draw is skipped (reload_skip) when one of the latched cvars
//     changed since the latch; nothing is served from the shadow, so a check frame's picture is today's;
//   controls (bit 512, check frames, gta4_quest_c_nc = a mask of quest_ndp::NcKind, rotated): 1 of 64 draws per
//     stratum (G single, A-full member, A-full head, atlas single) that compared equal gets one perturbed input;
//     app / reach / trip are counted per kind (ndp_types.h explains what each proves).
// LIVE (bit 1024; quest_ndp rules in ndp_live.h, recorder in ndp_live.inc): an admitted atlas caster that passes the
//   live gates either opens a group (expanded and recorded the old way: it opens the atlas scope and carries the
//   binding-walk results) or joins the open group: NOT expanded -- its NdpDraw goes to the frame's native list behind
//   the group's carrier command and the recorder records it from the record (NdpLiveDecide / NdpLiveAppend below).
//   Frames whose preconditions fail are assembled the old way (LiveFrame reasons). Bit 2048 (O-CL): on every N-th live
//   frame with a group, up to two groups are mirrored (joined records also expanded behind their carrier) and the
//   recorder compares the two atlases; bit 4096 drops one native draw of path B (must FAIL).
// S2 (bit 16384 with 1024 | 8192; as built): an admitted G-buffer record that the REAL A-full writer would link and
//   place (the record-made decision, quest/lane/lane_writer.inc LaneRecordDecision, on the writer's own cursor / list
//   map / previous draw) joins the open G group behind its carrier: not expanded; the real writer writes its window
//   record from the record (quest/deferred/nd_af_runs.inc NdAfRecordWrite) and stamps the native. Every other G record
//   is expanded as before (an opener: run heads, refused ones), so the writer's chain and the old path's merges stay.
//   Stage S2a (gta4_quest_c_g 1): the recorder draws each G native as a kSlowG single (the old body with its record
//   view); stage S2 (bits 1 | 2, S2, quest/ndp/ndp_g_walk.inc):
//   the head walk across carriers draws proven natives in an old-path head's merged segment. A G refusal of a frame
//   (GFrame) drops only G.
// Bits 2 / 4 select the classes the shadow admits (neither = both; bit 1024 alone = atlas; 16384 with 1024 | 8192 adds G).

// Logcat GTA4C every ~5 s while on (one line, < 2 KB; quest_ndp::Line documents the keys); with bit 1024 also the
// c1live-w line (worker, quest_ndp::LiveWLine) and the c1live-r line (recorder, quest_ndp::LiveRLine).

REXCVAR_DEFINE_UINT32(gta4_quest_c, 33796, "GTA IV/Graphics/Native Renderer",
                      "Track C native draw path (bits): any bit = admission + NdpDraw build + census (worker "
                      "shadow), 2 / 4 select the G / atlas classes, 256 the worker-input (W) facet on check frames, 512 "
                      "controls (gta4_quest_c_nc); 1024 LIVE: shadow-atlas casters are not expanded and the recorder "
                      "records them from their records; 2048 O-CL atlas twin oracle every gta4_quest_c_n-th live frame "
                      "with a group; 4096 its negative control (drop one native draw in path B); 8192 (with 1024) also the "
                      "textured / PS shadow casters, through per-texset binding holders; 32768 (with 1024) S1: the native "
                      "atlas casters that link are drawn as A-full SH3 segments; 16384 (with 1024 | 8192) S2: the G-buffer "
                      "A-full members are native records behind an old-path head (gta4_quest_c_g). GTA4C lines every 5 s. "
                      "Default 33796 = 4 | "
                      "1024 | 32768 (C-1 LIVE atlas + S1; live only with gta4_quest_lane 2); 0 = track C off")
    .range(0, quest_ndp::kBitsKnown)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_c_g, 7, "GTA IV/Graphics/Native Renderer",
                      "S2 (gta4_quest_c bit 16384 with 1024 | 8192 only): 1 the G "
                      "natives + the real writer's record windows (1 alone = S2a: the recorder draws them as single "
                      "draws, never an fps arm); 2 (needs 1) the recorder's head walk across G carriers: proven natives "
                      "drawn in an old-path head's merged segment (S2; the c1g-walk line), 4 its pipeline memo, "
                      "8 the bulk skip of the head's expanded command members. c_ab.sh lock arms need bits 1 | 2 (the "
                      "default 7, or 3 / 11). Without 16384 it means nothing")
    .range(0, 15)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// RC (std-only part quest/ndp/ndp_rc.h): the recorder cuts after S2. 0 (the default) is the code before RC bit for
// bit: every RC branch tests a latched bit (the recorder's ndp_live.inc g_ndp_rc_r per recorded frame, the worker's
// g_ndp_c_rc at the G latch); RC-0's accounting buckets (c_ndp, c_ndp_af, rip_ndp) run with gta4_quest_cpu_buckets
// alone. gta4_quest_c_g is unchanged (0..15).
REXCVAR_DEFINE_UINT32(gta4_quest_sdc_ocl, 0, "GTA IV/Graphics/Native Renderer",
                      "SDC diagnostics (oracle laps only): what the SDC item layer may do inside a MIRRORED "
                      "(O-CL-G sampled) G group, where it is switched off today so the pixel oracle never sees it. "
                      "Bits: 1 = a native run head (gta4_quest_sdc 524288) is allowed there, 2 = a role split "
                      "(262144) is allowed there (a new mirrored carrier), 4 = the short solo (2097152) also runs on "
                      "frames with an O-CL-G sample and a sampled one is noted for the oracle. 0 = as before")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_c_p1_stable, false, "GTA IV/Graphics/Native Renderer",
                    "SDC slice 2c step 0 (with gta4_quest_c_rc bit 1): the in-frame holder alias also on a stable "
                    "(non-paged, --gta4_native_descriptor_paging=false) texture walk, where it is refused today "
                    "(c1rc p1_why[stable]). The twins of the check frames compare as on a paged walk")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_c_rc, 0, "GTA IV/Graphics/Native Renderer",
                      "RC recorder cuts (bits): 1 P1 in-frame holder "
                      "alias, 2 P2 lean holder fill, 4 L1 atlas micro-cuts, 8 L2 atlas state-delta, 16 L3 G proven loop "
                      "O(1), 32 GFAST G fast single, 64 SOLO_LIST, 128 SOLO_LONE, 256 PROBE (solo_dry census, peek "
                      "check, stamps; never an fps arm), 512 O-0. Built: 1, 32, 64, 128, 256 (RC-0 / P1 / GO1); any other "
                      "bit is latched and ignored (rc_ign on the c1rc / c1g-rc lines, every 5 s)")
    .range(0, quest_ndp::kRcKnown)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_c_n, 31, "GTA IV/Graphics/Native Renderer",
                      "Track C W-facet check period N (odd; even values are made odd; 0 never): every N-th worker "
                      "frame compares each admitted record's NdpDraw / facts / NdLiteFacts with the expansion")
    .range(0, 1023)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_c_ocl_nc, 0, "GTA IV/Graphics/Native Renderer",
                      "Track C O-CL negative control (gta4_quest_c bit 4096) victim: 0 the draw with the most "
                      "indices (blind where it is hidden), 1 every native draw of the sample; with the S1 bit "
                      "32768: 2 = B's S1 segments with k shifted one slot, 3 = without their largest member (no "
                      "draw dropped; a sample without a changed segment is nc_na, never a pass); with the S2 bit 16384 "
                      "4 = kNcAfRec, a G sample's natives write their VS records from the ring bank shifted by "
                      "16 B (the bytes twin must trip on every one); with 32768: 5 = B's S1 segments "
                      "with their largest L1 / L4 member fetched through its block binding shifted by one dword (the "
                      "L-fetch control; a sample without an L member is nc_na); with 32768 and gta4_quest_c_sh_cost "
                      "bit 16384 (5 on its branch, 6 now): 6 = kNcShGather, B's S1 records "
                      "gathered from their ring bank shifted by 16 B (O-CL S1 and the gather byte check must trip)"  // [rc~] "gathered from their ring bank shifted by 16 B (O-CL S1 and the gather byte check must trip)")
                      // RC-P1: 7 = kNcGNew
                      "; with 16384 and gta4_quest_c_rc bit 1 or 32, 7 = kNcGNew, B leaves out one new-path "
                      "native of each G control sample (solo / fast / alias round robin; an atlas sample keeps its last 0 / 1)"
                      )
    .range(0, 7)  // [rc~] .range(0, 6)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// The target-set classifier runs only under LiveGOn (16384 with 1024 | 8192), or -- for the D0' census, the two G
// classes side by side on the c1g lines -- on a value without 16384 that admits the G class when this is set; every
// value without 16384 is otherwise exactly the code before S2b (no classifier, no expansion mark, no recorder class
// check).
REXCVAR_DEFINE_BOOL(gta4_quest_c_gt_census, false, "GTA IV/Graphics/Native Renderer",
                    "S2b census (gta4_quest_c values without 16384 that admit the G class, e.g. 2; never in fps "
                    "runs): run the worker's target-set G classifier beside the phase class and the recorder's check "
                    "of its marks (c1g ph_pf / tg_pf / ... / gb_draws_pf, xcls_*). Under 16384 the classifier always runs")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// Read only with gta4_quest_c bit 16384 latched with 1024 | 8192 (LiveGOn); without it none of them is read
// (gta4_quest_c_ocl_cls restricts the atlas budget only under LiveGOn).
REXCVAR_DEFINE_UINT32(gta4_quest_c_ocl_cls, 0, "GTA IV/Graphics/Native Renderer",
                      "S2 O-CL sample class (16384 only): 0 both the atlas and the G budget, 1 atlas samples only, "
                      "2 G samples only")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_c_oclg_alt, 1, "GTA IV/Graphics/Native Renderer",
                      "S2 O-CL-G arm (16384 with the O-CL bit 2048): 1 production (a sampled G group's natives are "
                      "drawn, its mirrored expansions skipped), 0 identity (the mirrors drawn on the old path, the "
                      "natives skipped)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_c_oclg_run, 0, "GTA IV/Graphics/Native Renderer",
                      "S2 O-CL-G sample shape (16384 with 2048): 0 single G groups (up to 2 per armed frame), 1 a "
                      "run sample (every G group from the sampled opener to the first non-G record, up to 8)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_c_oclg_nct, 1, "GTA IV/Graphics/Native Renderer",
                      "S2 pixels (16384 with 2048 | 4096, gta4_quest_c_ocl_nc 0 / 1): 1 NC-T for G takes a "
                      "control sample with an eligible textured native (the visible path gives it the opener's binding "
                      "fields), else the drop control; 0 the drop control only (B leaves the natives' mirrors out)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_c_oclg_walk, 1, "GTA IV/Graphics/Native Renderer",
                      "(16384 with 2048 on a frame that walks across G carriers, gta4_quest_c_g bits 1 | 2): "
                      "1 O-CL-G walk samples -- a sample's span opens at the head of the walk that reaches its opener "
                      "(the stretch of draws on the opener's targets before it), no run crosses a span's edge, and on the "
                      "production arm the walk may take the sampled opener and pass the skipped mirrors (multi-carrier "
                      "walks); the worker then keeps the writer's link of a sample's first opener (a run "
                      "headed inside the span may take it: walks headed before the opener) and every 2nd armed frame "
                      "samples a reachable opener at once (serial / join / merge after an expanded draw on its "
                      "targets); 0 stage C's samples (the span opens at the opener, the "
                      "opener is a writer run head; 7a keeps the opener out of runs)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_c_g_check, 0, "GTA IV/Graphics/Native Renderer",
                      "S2 G check frames (16384 only): every N-th G-live frame compares 1 of 16 native record "
                      "windows' bytes with LaneExpectedBytes (bytes_bad); 0 never. Never in fps runs")
    .range(0, 1023)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_c_g_check_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "S2 controls of the G checks on mirror natives (16384 only; never in fps runs): 1 the "
                      "comparator flips one facts field (must trip on every check), 2 the previous native's facts go "
                      "into the dry decision (must differ; an unchanged input is vacuous)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_c_sh_head, true, "GTA IV/Graphics/Native Renderer",
                    "S1 (gta4_quest_c bit 32768 only, quest/ndp/ndp_sh.inc): a native chain's head whose own "
                    "member key is cached is drawn inside its segment (its binds stay, its vkCmdDrawIndexed is the "
                    "segment's). false = the head is a single, as in S1")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// S1 follow-up: only read on S1 frames (gta4_quest_c bit 32768 with 1024); without 32768 none of them is read.
REXCVAR_DEFINE_UINT32(gta4_quest_c_sh_diag, 0, "GTA IV/Graphics/Native Renderer",
                      "S1 DIFF diagnostics (gta4_quest_c bit 32768 with the O-CL bit 2048; never in fps runs): 1 = "
                      "the c1live-ocl line of every S1 sample carries D1-D5 / D8 (compare-shader depth ULPs and "
                      "quadrants, F1's bank actions, block source hashes, vertex-cache readiness flips, window / ring "
                      "re-reads after the fence, every 4th sample B without S1) and a DIFF sample dumps its segments "
                      "(c1sh-seg, D6). 2 (bit, D-core; any lap): the part of link item 2 a `core` refusal "
                      "differs in, rejoin and core_m on the c1sh2 line. 0 = the S1 path as without it")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_c_sh_cost, 24575, "GTA IV/Graphics/Native Renderer",
                      "S1 recorder-cost items (bits, quest_ndp::ShCostBit): 1 A refused facts reused, 2 B "
                      "lazy shared rest, 4 C shared-rest memo, 8 D member pipeline memo, 16 E feed run end only when "
                      "open, 32 F flush scratch / stencil seed / partial invalidation, 64 G S1 key from the feed "
                      "(none changes what is drawn; 0 = the code path). 128 L lone peek (+ A2 facts), "
                      "256 K dynamic trackers kept after a flush, 512 W window fills / headers as one staging copy, "
                      "1024 V link item 4 as a fresh window (A/B knobs), 2048 M chain block pointer (on). "
                      "(A/B knobs; L1, L4 off): 4096 L1 a native whose core differs only in the vertex "
                      "declaration / strides (or whose stock pipeline is not the head's) is drawn with the head's member "
                      "pipeline when proven equivalent (stock keys equal outside the vertex fields, member vertex input "
                      "equal), 8192 L4 ... with its own member pipeline, bound where it changes (the chain resumes over "
                      "a foreign single). 16384 GATHER, the record-window copies as one compute dispatch and "
                      "the fills / headers by the host (same bytes; gathers whatever L1 / L4 placed). Default "
                      "24575 = 4095 | L1 | GATHER; 2175 = A..G + M, the default before")
    .range(0, quest_ndp::kShCostAll)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_c_sh_fix, 0, "GTA IV/Graphics/Native Renderer",
                      "S1 candidate fixes for the next lap (bits, default off): 1 F2 the S1 frame's shadow "
                      "feed refuses upload-ring vertex sources (blocks only from persistent ranges), 2 F3 a member whose "
                      "vertex-cache range exists but is not ready is refused (noblock), 4 F5 the record windows are "
                      "written by the CPU at the submit instead of GPU copies (identical bytes)")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_c_nc, 0, "GTA IV/Graphics/Native Renderer",
                      "Track C control kinds with gta4_quest_c bit 512 (mask, rotated; never in fps runs): 1 ring "
                      "(VS ring offset + 256 B), 2 start (start index + 3), 4 tex (a texset fetch word), 8 decl (the "
                      "declaration's streams), 16 ident (the declaration hash in the pipeline identity), 32 lite (RT0 "
                      "colour write mask); 63 = all")
    .range(0, quest_ndp::kNcMaskAll)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint64_t kNdpWindowNs = 5000000000ull;

// The material facts the native draw needs (memo value; identities only).
struct NdpMat {
  const void* vs = nullptr;
  const void* ps = nullptr;
  const void* decl = nullptr;  // the material's declaration object: the PRODUCER MIRROR's copy (xcheck proves its content
                               // equal to the worker's; never the worker's address: the W facet / C-1 view use the worker's)
  uint64_t decl_hash = 0;
  uint64_t vs_hash = 0, ps_hash = 0;
  uint64_t in_sig = 0;      // the VS input_signature_hash
  uint64_t ident = 0;       // the pipeline identity of (VS, PS, declaration, material strides)
  uint32_t req = 0;         // GetRequiredVertexStreams as the T5 hint word
  uint32_t flags = 0;       // quest_lane::kMat* (the lane's material flags)
  uint32_t color_out = 0;   // the PS color_output_mask (0: no PS)
  uint32_t vs_prefix = 0, ps_prefix = 0;  // NativeConstantUploadPrefix of the two shaders
  uint32_t gt = 0;  // kNdpGtPs41 (the PS is NdIsPs41's: hash or file) | kNdpGtLighting (VS or PS lighting)
};
constexpr uint32_t kNdpGtPs41 = 1, kNdpGtLighting = 2;
static_assert(std::is_trivially_copyable_v<NdpMat>);
using NdpMatMemo = quest_lane::LaneMemo<quest_lane::LaneMatKey, NdpMat, 4096>;
NdpMatMemo g_ndp_mat_memo;  // render worker only (static storage, touched on use)
uint32_t g_ndp_registry_seen = 0;

// The cvars the build and the expansion both read, latched once per assembly frame (a hot reload between the two
// reads gave spurious field_bad; the live path must take the expansion's values from the same latch).
struct NdpCv {
  bool hash = false, ring = false, partial = false;  // worker constant hash / ring / partial upload
  bool hints = false, ptable = false, stable = false;  // recorder hints / pipeline table / stream table
  bool operator==(const NdpCv&) const = default;
};
inline NdpCv NdpCvNow() {
  NdpCv v;
  v.hash = REXCVAR_GET(gta4_native_worker_constant_hash);
  v.ring = REXCVAR_GET(gta4_native_worker_constant_ring);
  v.partial = REXCVAR_GET(gta4_native_partial_constant_upload);
  v.hints = REXCVAR_GET(gta4_quest_recorder_hints) != 0;
  v.ptable = REXCVAR_GET(gta4_quest_pipeline_table) != 0;
  v.stable = REXCVAR_GET(gta4_quest_stream_table) != 0;
  return v;
}

// ---- render worker (single thread: plain fields) ----
uint32_t g_ndp_w = 0;         // latched bits (0: every hook returns at once)
uint32_t g_ndp_cls_bits = 0;  // quest_ndp::ClassBitsOf(g_ndp_w)
uint32_t g_ndp_period = 0;
bool g_ndp_check = false;     // this assembly frame compares (oracle or control bit, check period)
uint32_t g_ndp_nc = 0;        // the latched control mask (bit 512), 0 = none
uint32_t g_ndp_nc_rr = 0;     // the next control kind (rotation)
bool g_ndp_frame_ok = false;  // the worker-visible frame modes the native path implements
bool g_ndp_lane2 = false;     // gta4_quest_lane bit 2 latched (the live path's lifetime protocol; reported)
NdpCv g_ndp_cv;
uint64_t g_ndp_frame = 0;
uint64_t g_ndp_window_t0 = 0;
uint64_t g_ndp_tick = 0, g_ndp_pend_tick = 0;
quest_ndp::Counts g_ndp_c;
std::array<uint64_t, quest_ndp::kNcClsCount> g_ndp_nc_seen{};
uint32_t g_ndp_bad_logs = 0;
volatile uint32_t g_ndp_sink = 0;  // keeps the timed lite build alive

// The record between NdpWorkerPre and NdpWorkerPost / Failed / Dropped.
struct NdpCur {
  bool admitted = false;
  const void* lean = nullptr;  // QuestLeanDraw
  quest_ndp::NdpDraw draw{};
  NdpMat mat{};
  // S2 (quest/ndp/ndp_g.h GCensusW): the first gate that refused it (kAdmOk: none), whether it is a record of the
  // SceneToGBuffer phase, and the assembly frame's length at NdpWorkerPre (where its expansion will be retained).
  uint8_t fail = 0;
  bool g_phase = false;
  size_t asm_size = 0;
  // The worker's target-set class of this record (quest_ndp::GTgtCls; kGtClsCount: not classified -- the G class is
  // not admitted this frame, or a record the classifier cannot read)
  uint8_t gt = quest_ndp::kGtClsCount;
};
NdpCur g_ndp_cur;
// ---- S2b (render worker): the target-set G class ----
// g_ndp_gt_on: the classifier runs this assembly frame -- LiveGOn, or (gta4_quest_c_gt_census) a value without 16384
// that admits the G class (before, every census value): every retained draw feeds it in assembly order, and under
// LiveGOn its verdict replaces gate 5's phase test for the G class. g_ndp_refl_reg: the worker's own COPY of the
// reflection registry (the recorder's reflection_resources_ is erased on the recorder by the release effects, so it is
// not read here), kept with the registry's own functions (native_reflection_registry.h: alias retirement on
// registration, erase of both aliases on a release) in the worker's command order: registered at its
// RegisterReflectionTarget sync, erased at its kReleaseResource (the recorder applies a release before the frame it is
// in is recorded: the worker's view differs only for draws of that frame before the release), cleared at a device
// reset.
bool g_ndp_gt_on = false;
quest_ndp::GTgtSets g_ndp_gt;
quest_ndp::GTgtMemo g_ndp_gt_memo;
quest_ndp::GTgtMatMemo g_ndp_gt_mat;  // the classifier's material facts (never the admission's memo)
uint32_t g_ndp_gt_mark_tick = 0, g_ndp_gt_tick = 0;
NativeReflectionRegistry g_ndp_refl_reg;
// S2 (counters only, the G class admitted): the worker's G census (the c1g side=w line), the previous admitted G
// record, and the 1-of-64 G expansion timer's state (NdpGExpBegin / NdpGExpEnd, the span loop).
quest_ndp::GCensusW g_ndp_gw0;
quest_ndp::GPrev g_ndp_gprev;
bool g_ndp_g_exp_member = false;
uint64_t g_ndp_g_exp_tick = 0;

// What a control needs: the record (a pointer while it is current, a copy for a late head), its material facts, and
// both sides of its compare (the draw compared equal).
struct NdpCtlSrc {
  const void* lean = nullptr;
  NdpMat mat{};
  std::shared_ptr<const void> decl_keep;  // mat.decl when it is the worker's object (a head control runs later)
  quest_ndp::NdpCheck native{}, exp{};
  NdLiteFacts lr{}, lc{};
};
// A-full: the placement decisions and the last admitted, unplaced draw -- the head a later draw's window can open with
// (quest_ndp::AfHeads), plus what its compare left for a late head's stratum / control.
quest_ndp::AfHeads g_ndp_heads;
struct NdpPrev {
  bool chk = false;       // compared on a check frame (counted in chk_cls[g / atlas] until it turns out a head)
  bool ctl = false;       // compared equal with controls on: src holds a copy of its record (NdpWorkerPost)
  NdpCtlSrc src;
};
NdpPrev g_ndp_prev;

// ---- C-1 LIVE (bit 1024; render worker unless noted) ----
// NdpLiveDecide's answer for the record between NdpWorkerPre and its expansion / append.
enum : uint32_t {
  kNdpLiveNone = 0,         // not live: the old path (the open group ends at its retain)
  kNdpLiveOpener = 1,       // opens a group: expanded; NdpLiveAfterRetain opens the group at its position
  kNdpLiveFirst = 2,        // joins: the carrier is made and retained first (then kNdpLiveNative)
  kNdpLiveFirstMirror = 3,  // joins a mirror group: the carrier first (then kNdpLiveMirror)
  kNdpLiveNative = 4,       // joins: NOT expanded (NdpLiveAppend)
  kNdpLiveMirror = 5,       // joins a mirror group (O-CL): appended AND expanded behind the carrier
};
constexpr uint8_t kNdpCarrierMirror = 1;  // NativeCommand::quest_ndp_flags: an O-CL sample (records also expanded)
constexpr uint8_t kNdpCarrierNc = 2;      // ... and its path B drops one native draw (bit 4096: must FAIL)
// C-1 T1 (bit 8192, quest/ndp/ndp_bind.inc): the carrier's frame was assembled with bit 8192 (its native draws get
// binding sources: holders or the opener), the O-CL sample's parity (odd: its holders take the full path), and on an
// EXPANSION (not a carrier) the mark of a mirrored record of such a frame (PFT isolates it: path A's own full path).
constexpr uint8_t kNdpCarrierTex = 4;
constexpr uint8_t kNdpCarrierOdd = 8;
constexpr uint8_t kNdpCmdMirror = 16;
// S2 (bit 16384): a carrier of G natives (always with kNdpCarrierTex: PFT's draw_count counts its natives). 32: the
// carrier bits {1, 2, 4, 8, 32} and the expansion mark 16 never overlap (quest_ndp::kCarrierG, ndp_types.h).
constexpr uint8_t kNdpCarrierG = quest_ndp::kCarrierG;
static_assert(kNdpCarrierG != kNdpCarrierMirror && kNdpCarrierG != kNdpCarrierNc && kNdpCarrierG != kNdpCarrierTex &&
                  kNdpCarrierG != kNdpCarrierOdd && kNdpCarrierG != kNdpCmdMirror &&
                  !((kNdpCarrierMirror | kNdpCarrierNc | kNdpCarrierTex | kNdpCarrierOdd | kNdpCarrierG) & kNdpCmdMirror),
              "S2: kNdpCarrierG is a free bit, distinct from the carrier bits and the expansion mark");
static_assert(uint32_t(xenos::PrimitiveType::k2DTriStrip) < 256 && uint32_t(xenos::PrimitiveType::kQuadPatch) < 256,
              "S2: NdpDraw::prim is a u8 (the largest xenos::PrimitiveType is 0x16)");
uint32_t g_ndp_live = 0;              // the bits of this assembly frame when it is live, else 0
uint8_t g_ndp_live_reason = quest_ndp::kLfCount;  // this assembly frame's latch result (kLfCount: bit 1024 off)
quest_ndp::LiveW g_ndp_lw;
quest_ndp::Group g_ndp_group;
quest_ndp::GroupKey g_ndp_pend_key;   // an opener's key (NdpLiveDecide -> NdpLiveAfterRetain)
quest_ndp::NdpDraw g_ndp_pend_draw{};  // a mirrored record's draw (NdpLiveDecide -> NdpLiveAfterRetain)
bool g_ndp_mirror_armed = false;      // O-CL: the next live frame with a group mirrors (period gta4_quest_c_n)
uint32_t g_ndp_mirror_left = 0;       // ... groups of this frame still to mirror
uint64_t g_ndp_live_n = 0;            // live frames (the O-CL period)
uint64_t g_ndp_live_tick = 0, g_ndp_live_t0 = 0, g_ndp_exp_tick = 0;
// C-1 T1 (bit 8192): this assembly frame gives textured records a binding source (latched at the Present with the
// live bits; off under gta4_validate_native_hot_caches, whose protection check rebuilds the set from the commands
// only), the O-CL sample counter (its parity: odd samples force their holders onto the full path), and the worker's
// protection memo (the last texset protected in this assembly epoch). The sample parity is one per assembly frame
// (quest_ndp::OclParity: the recorder samples only a frame's first mirror carrier).
bool g_ndp_live_tex = false;
quest_ndp::OclParity g_ndp_ocl_parity;
uint64_t g_ndp_prot_texset = 0;
uint32_t g_ndp_prot_epoch = 0;
// the G natives' own early-out memo (their texsets count on c1g prot; the atlas memo above and the c1tex-w prot move
// exactly as without G natives)
uint64_t g_ndp_prot_texset_g = 0;
uint32_t g_ndp_prot_epoch_g = 0;
// The frame's native list: the assembly frame's (worker) and the recorded frame's (recorder; swapped at
// SwapAssemblyFrame while the recorder is idle, cleared with the frame's commands).
std::vector<quest_ndp::NdpDraw> g_ndp_asm_draws, g_ndp_frame_draws;
// the WORKER's declaration object of each native draw, parallel to the list above (idx[i] for draw i, into
// keep: deduped against the last four, kept alive until the frame's native list is cleared). The producer's mirror
// builds its own NativeVertexDeclaration per registration (QuestLeanViewRegisterDeclaration), so the material's
// object is never the worker's; the pipeline caches (draw_pipeline_cache_, T5(b) identity, the hint memo) key the
// object, and the old path's expansion snapshots the worker's. The view therefore carries the worker's object (the
// content equality with the material's is the admission's xcheck gate) and the draw hits the old path's pipeline.
struct NdpDeclSide {
  std::vector<uint32_t> idx;
  std::vector<std::shared_ptr<const void>> keep;  // (NativeVertexDeclaration: a private nested type of the class)
  template <class T>
  void Push(const std::shared_ptr<T>& p) {  // (no refcount traffic on a dedupe hit)
    const size_t n = keep.size();
    for (size_t k = n; k > 0 && n - k < 4; --k)
      if (keep[k - 1].get() == static_cast<const void*>(p.get())) {
        idx.push_back(uint32_t(k - 1));
        return;
      }
    idx.push_back(uint32_t(n));
    keep.push_back(p);
  }
  void Swap(NdpDeclSide& o) {
    idx.swap(o.idx);
    keep.swap(o.keep);
  }
  void Clear() {
    idx.clear();
    keep.clear();
  }
};
NdpDeclSide g_ndp_asm_decl, g_ndp_frame_decl;
// S2 (bit 16384): the record-made A-full facts of each G native (the facts the writer's decision computed: the
// recorder's look-ahead reads items 1-5 and the run class from them, S2), indexed by the native's NdpDraw::aux
// (UINT32_MAX for every atlas native: they pay nothing). Swapped with the frame and cleared with its native list, as
// the declaration side list. S2: declared, swapped and cleared; filled from S2.
std::vector<NdDrawFacts> g_ndp_asm_facts, g_ndp_frame_facts;
bool g_ndp_gdec_fresh = false;  // SDC SR1 step 2b: NdpLiveDecideG ran the record-made decision for this record
// SDC SR1 step 2b, the role split (gta4_quest_sdc 262144; quest/sdc/sdc_memo.h kModeRoleSplit): the solo being
// admitted has another role than its group -- it gets a new carrier, whose NdCmdLite record is `lf` (its own
// record-made facts) instead of a copy of the opener's.
bool g_sdc_split_pend = false;
NdLiteFacts g_sdc_split_lf;
// SDC SR1 step 2b step 4 (gta4_quest_sdc 524288, kModeHead): the solo being admitted is a run head (the peek says
// the next record links to it): NdpRcSoloWrite writes it through SdcHeadWrite.
bool g_sdc_head_pend = false;
std::atomic<uint64_t> g_sdc_head_n{0};
std::atomic<uint64_t> g_sdc_split_n{0};
// SDC census (with any memo / solo bit; the sdc-cls line of SdcMemoFrameLatch): the lean indexed records the class
// gate refuses -- neither G-buffer nor sun atlas -- by render phase, target-set class (quest_ndp::GTgtCls; 7 = not
// classified), target kind (0 depth-only square, 1 depth-only other, 2 no target, 3 colour >= 1024 wide, 4 colour
// 256..1023, 5 colour < 256) and VS-only. What the next admission class would be made of.
std::atomic<uint32_t> g_sdc_cls_n[8][8][6][2]{};
// SDC SR2 census (with any memo / solo bit; the sdc-fw line of SdcMemoFrameLatch): a record the class gate
// refuses, judged DRY by the gates behind it -- what a further admission class would meet. g_sdc_fw_n[main] [why]:
// main = a colour target >= 1024 wide (the forward pass into the scene), why = 0 the phase stack differs, 1 a
// lighting role / light trace (iso), 2 a dynamic texture (GPU-produced, packed depth, no guest snapshot), 3 clean.
// The pixel shaders of the main-target records by clean / dynamic (one writer: the worker; the recorder reads the
// slots at its window's end -- a torn count is a census error, nothing else).
std::atomic<uint32_t> g_sdc_fw_n[2][4]{};
struct SdcFwSlot {
  std::atomic<const void*> ps{nullptr};
  std::atomic<uint32_t> clean{0}, dyn{0};
};
constexpr uint32_t kSdcFwSlots = 128;
SdcFwSlot g_sdc_fw_ps[kSdcFwSlots];
template <class Lean>
inline void SdcFwNote(const Lean& lean, const void* ps, uint32_t stack_phase, uint32_t stack_object, uint32_t phase) {
  const bool main = lean.targets->descriptors[0].width >= 1024;
  uint32_t why = 3;
  if ((stack_phase & 0xFu) != phase || stack_object != lean.render_phase_object) {
    why = 0;
  } else if (lean.lighting->lighting.role != LightPassRole::kNone || lean.lighting->light_trace_id) {
    why = 1;
  } else {
    for (const auto& stage : lean.texset->stages) {
      if (stage.stage >= kTextureStageCount || !stage.resource) continue;
      const auto* const t = stage.resource;  // (the renderer's texture resource: gate 8's test)
      using Origin = std::remove_cvref_t<decltype(t->origin)>;
      if (t->origin != Origin::kGuestSnapshot || t->gpu_produced || t->packed_depth_source) why = 2;
    }
  }
  g_sdc_fw_n[main ? 1 : 0][why].fetch_add(1, std::memory_order_relaxed);
  if (!main || !ps || why < 2) return;
  uint32_t at = uint32_t((reinterpret_cast<uintptr_t>(ps) >> 6) * 0x9E3779B1u) % kSdcFwSlots;
  for (uint32_t probe = 0; probe < 8; ++probe, at = (at + 1) % kSdcFwSlots) {
    SdcFwSlot& s = g_sdc_fw_ps[at];
    const void* have = s.ps.load(std::memory_order_relaxed);
    if (!have) {
      s.ps.store(ps, std::memory_order_relaxed);
      have = ps;
    }
    if (have == ps) {
      (why == 3 ? s.clean : s.dyn).fetch_add(1, std::memory_order_relaxed);
      return;
    }
  }
}
template <class Targets>
inline void SdcClsNote(const Targets& t, uint32_t phase, uint32_t gt, bool vs_only) {
  const auto& c0 = t.descriptors[0];
  const auto& dz = t.descriptors[kRenderTargetCount];
  const uint32_t kind = c0.width == 0 ? (dz.handle ? (dz.width == dz.height ? 0u : 1u) : 2u)
                        : c0.width >= 1024 ? 3u : c0.width >= 256 ? 4u : 5u;
  g_sdc_cls_n[phase & 7u][gt < 7u ? gt : 7u][kind][vs_only ? 1 : 0].fetch_add(1, std::memory_order_relaxed);
}
std::shared_ptr<const void> g_ndp_pend_decl;  // a mirrored record's (with g_ndp_pend_draw)
std::vector<uint8_t> g_ndp_nct_elig;  // D3: per native draw of the O-CL B sample, NctEligible (whole-group NC-T)
inline bool NdpNctElig(uint32_t sub) { return sub < g_ndp_nct_elig.size() && g_ndp_nct_elig[sub] != 0; }
// C-1 T1 (bit 8192): the assembly frame has a carrier of a textured live frame (swapped with the native list, as it);
// the swap serial names the recorded frame's list (the recorder's binding sources are built for one serial).
bool g_ndp_asm_tex = false, g_ndp_frame_tex = false;
uint64_t g_ndp_swap_serial = 1;
// ---- S2 (bit 16384 with 1024 | 8192; render worker unless noted) ----
bool g_ndp_live_g = false;                         // this assembly frame's G latch (LiveGOn, kGfLive, c_g bit 1)
uint8_t g_ndp_live_g_reason = quest_ndp::kGfCount;  // its GFrame result (kGfCount: 16384 not latched / not live)
uint32_t g_ndp_c_g = 0;                            // gta4_quest_c_g latched with it
quest_ndp::LiveGW g_ndp_gw;                        // the c1g side=w window (live part)
bool g_ndp_group_g = false;                        // the open group is a G group (its carrier: kNdpCarrierG)
bool g_ndp_pend_g = false;                         // the opener decided now is a G record's (NdpLiveAfterRetain)
size_t g_ndp_group_lite = SIZE_MAX;                // the G carrier's NdCmdLite record (its count patched per native)
// The last G record of the open group (the opener or the last native): kLgGMerge's predecessor.
struct NdpGLast {
  bool valid = false;
  quest_ndp::NdpDraw d{};
  const void* lighting = nullptr;
};
NdpGLast g_ndp_glast, g_ndp_glast_pend;
// The record-made decision of the record between NdpLiveDecideG and NdpLiveAppend (its lane facts and the writer's
// decision on the real cursor; valid only for a record that will be a native).
struct NdpGDec {
  bool valid = false;
  LaneCur cur;
  LaneRecIn in;
};
NdpGDec g_ndp_gdec;
uint64_t g_ndp_g_tick = 0, g_ndp_g_rec_tick = 0;
// ---- RC-0 (render worker): the worker latch of gta4_quest_c_rc
// (its bits, ignored ones removed; 0 without LiveGOn), the c1g-rc side=w window, and the PROBE census state: M1 at the
// worker's view (kGsMode), the current record's span end (the peek's bound), the pending peek of the last head opener
// (checked at the next record's real decision: W2 peek check), the role key of the opener decided now / of the open G
// group's opener (W4), the G openers' assembly positions (the recorder's op_ns / op_pft_ns, A0) ----
uint32_t g_ndp_c_rc = 0;
quest_ndp::RcW g_ndp_rcw;
bool g_ndp_rc_m1_w = false;
uint32_t g_ndp_rc_span_end = 0;
uint32_t g_ndp_rc_peek_tick = 0;
struct NdpRcPeekPend {
  bool valid = false, links = false;
  uint8_t slot = 0;
  uint32_t frame = 0, record = 0;
};
NdpRcPeekPend g_ndp_rc_peek;
quest_ndp::GRoleKey g_ndp_rc_role_pend, g_ndp_rc_group_role;
bool g_ndp_rc_role_pend_ok = false, g_ndp_rc_group_role_ok = false;
std::vector<uint32_t> g_ndp_asm_gop, g_ndp_frame_gop;  // (swapped / cleared with the native list)
// RC-GO1 (W1 / W2 / W6; bits 64 / 128): the check-frame refusal's tick (kGsCheckEvery), the solo decided now (head /
// list, for NdpRcSoloWrite's counts), the slow-shape guard the recorder publishes at its window end
// (NdpRcPublishShape) and the worker latches per G frame
uint32_t g_ndp_rc_chk_tick = 0;
bool g_ndp_rc_solo_head = false;
std::atomic<uint8_t> g_ndp_rc_shape{quest_ndp::kShpNone};
uint8_t g_ndp_rc_shape_w = quest_ndp::kShpNone;
// The peek's view of record N + 1 (NdpRcPeekNext): its NdpDraw (built: gates 2-4 passed) and lighting for the DIP-merge
// test, and for a head opener the link the real writer would decide for it with prev = N (known: decided).
struct NdpRcNext {
  bool built = false, known = false, links = false;
  uint8_t unk = quest_ndp::kPkCount;
  quest_ndp::NdpDraw d{};
  const void* lighting = nullptr;
};
// ---- S2 (render worker): the O-CL-G samples, the G check frames and their controls ----
quest_ndp::GOclW g_ndp_gocl;                 // the c1g-ocl side=w window
uint32_t g_ndp_mirror_left_g = 0;            // G groups of this frame still to mirror (kOclGBudget per armed frame)
bool g_ndp_pend_mirror_g = false;            // the G opener decided now opens a mirrored group
bool g_ndp_oclg_run_on = false;              // a run sample is open (gta4_quest_c_oclg_run 1)
uint32_t g_ndp_oclg_run_left = 0;            // ... its G groups still to mirror
uint32_t g_ndp_ocl_cls = 0, g_ndp_oclg_alt = 1, g_ndp_oclg_run = 0, g_ndp_g_check = 0, g_ndp_g_check_neg = 0;
uint32_t g_ndp_ocl_nc_w = 0;                 // gta4_quest_c_ocl_nc as the G control reads it (OclNcEffective)
// S2 pixels: the O-CL-G sample book (quest_ndp::GSample: each sample's span [first opener, last mirror + 1) in assembly
// positions; a run sample's extent is known only here). It follows its frame like the native list; empty without a G
// sample (16384 with 2048 / 4096 only).
std::vector<quest_ndp::GSample> g_ndp_asm_gs, g_ndp_frame_gs;
bool g_ndp_gchk = false;                     // this assembly frame is a G check frame
uint64_t g_ndp_g_live_n = 0;                 // G-live frames (the check period)
uint32_t g_ndp_gbytes_tick = 0, g_ndp_wd_rot = 0;
// the sample spread (quest_ndp::GOclSkip): G openers this armed frame still passes over before its budget opens, the G
// openers of the assembly frame being built / of the previous one, the armed G frames so far; a sample that has not
// reached a mirrored carrier yet (samples_nat)
uint32_t g_ndp_oclg_skip_left = 0, g_ndp_g_openers_frame = 0, g_ndp_g_openers_prev = 0;
uint64_t g_ndp_oclg_armed_n = 0;
bool g_ndp_oclg_nat_pend = false;
// this armed frame keeps the writer's link of its samples' first openers (quest_ndp::GOclKeepLink) / samples a
// reachable opener at once (GOclJoinBias, GOclReach); a join / reachable sample that has not reached a mirrored carrier
// yet (join_nat / reach_nat)
bool g_ndp_oclg_keep = false, g_ndp_oclg_join_bias = false, g_ndp_oclg_join_pend = false, g_ndp_oclg_reach_pend = false;
// the budget sample decided now (NdpLiveDecideG -> NdpLiveAfterRetain, where `samples` is counted): its first opener's
// refusal (kLgG*), its writer predecessor's kind (GPredOf), whether it kept the writer's link, whether the join bias
// took it while the spread still ran
struct NdpOclGPend {
  uint8_t why = quest_ndp::kLgGCount, pred = quest_ndp::kGpCount;
  bool kept = false, early = false;
};
NdpOclGPend g_ndp_pend_oclg;
// The recorder's last NFG ceiling latch (published per recorded frame by NdpLiveRecorderFrame, read at the worker's
// Present: kGfNfg follows the previous frame's latch, the rule).
std::atomic<bool> g_ndp_r_nfg{false};

inline void NdpLog(const std::string& line) {
#if REX_PLATFORM_ANDROID
  __android_log_write(ANDROID_LOG_WARN, "GTA4C", line.c_str());
#else
  REXLOG_INFO("GTA4C {}", line);
#endif
}

// The pending-state apply of a lean record (graphics_system.cpp span loop; 1 of 64 timed while the shadow is on).
inline uint64_t NdpPendingBegin() {
  ++g_ndp_c.pend_n;
  return (g_ndp_pend_tick++ & 63u) == 0 ? QcpuNowNs() : 0;
}
inline void NdpPendingEnd(uint64_t t0) {
  g_ndp_c.pend_ns += QcpuNowNs() - t0;
  ++g_ndp_c.pend_timed;
}

// GetRequiredVertexStreams on a (VS, declaration) pair, as the T5 hint word (QuestWriteRecorderHints). `rotate` (the
// decl control) moves every declaration element to stream (s + 1) % 16: the mask of a non-empty, non-full stream set
// always changes. (Templates: the shader / declaration types are Gta4NativeGraphicsSystem's nested types.)
template <class Shader, class Decl>
uint32_t NdpRequiredHint(const Shader* vs, const Decl* decl, uint32_t rotate = 0) {
  if (!vs || !decl) return 0x80000000u | 0x40000000u;
  uint32_t mask = 0;
  for (const auto& input : vs->vertex_inputs) {
    const VertexElement* match = nullptr;
    for (const VertexElement& element : decl->elements) {
      if (ConvertVertexUsageToLocation(element.usage, element.usage_index) == input.location) {
        match = &element;
        break;
      }
    }
    if (!match) continue;
    if (match->stream >= kVertexStreamCount) return 0x80000000u | 0x40000000u;
    mask |= 1u << ((match->stream + rotate) % kVertexStreamCount);
  }
  return 0x80000000u | mask;
}

// QuestWriteRecorderHints' pipeline identity from the material: the VS / PS objects (registry), the material's
// declaration object and its strides (the expansion reads the worker state's declaration object and stream strides:
// strides are gated equal, the declaration OBJECT is not -- a derived field). `decl_xor` = the ident control.
template <class Shader, class Decl, class Strides>
uint64_t NdpIdentity(const Shader* vs, const Shader* ps, const Decl* decl, const Strides& strides,
                     uint64_t decl_xor = 0) {
  struct Identity {
    uint64_t vertex_shader;
    uint64_t pixel_shader;
    uint64_t declaration;
    uint64_t vertex_shader_hash;
    uint64_t pixel_shader_hash;
    uint64_t declaration_hash;
    std::array<uint32_t, kVertexStreamCount> strides;
  } identity;
  std::memset(&identity, 0, sizeof(identity));
  identity.vertex_shader = uint64_t(reinterpret_cast<uintptr_t>(vs));
  identity.pixel_shader = uint64_t(reinterpret_cast<uintptr_t>(ps));
  identity.declaration = uint64_t(reinterpret_cast<uintptr_t>(decl));
  identity.vertex_shader_hash = vs->hash;
  identity.pixel_shader_hash = ps ? ps->hash : 0;
  identity.declaration_hash = decl->content_hash ^ decl_xor;
  for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) identity.strides[stream] = strides[stream];
  const uint64_t hash = XXH3_64bits(&identity, sizeof(identity));
  return hash ? hash : 1;
}

// The texture_inputs_signature of QuestLeanExpandRecord (SnapshotDrawConstants' inputs) from the record alone: the
// pipeline texture handle is the texset stage's Set* handle (the expansion reads the snapshot's, equal under the
// xcheck gate), the resource its captured identity, the fetch its six words. `fetch_xor` (the tex control) perturbs the
// first used stage's first fetch word.
template <class TexSet>
uint64_t NdpTexSig(uint32_t used_mask, const TexSet& texset, uint32_t fetch_xor = 0) {
  if (!used_mask) return 0;
  struct StageInputs {
    uint32_t stage;
    uint32_t pipeline_texture;
    uint64_t resource;
    xenos::xe_gpu_texture_fetch_t fetch;
  };
  std::array<StageInputs, kTextureStageCount> stages;
  size_t count = 0;
  for (uint32_t mask = used_mask; mask; mask &= mask - 1) {
    const uint32_t stage = uint32_t(std::countr_zero(mask));
    if (stage >= kTextureStageCount) break;
    StageInputs& inputs = stages[count++];
    std::memset(&inputs, 0, sizeof(inputs));
    inputs.stage = stage;
    for (const auto& s : texset.stages) {
      if (s.stage != stage) continue;
      inputs.pipeline_texture = s.state_handle;
      inputs.resource = uint64_t(reinterpret_cast<uintptr_t>(s.resource));
      inputs.fetch.dword_0 = s.fetch[0];
      inputs.fetch.dword_1 = s.fetch[1];
      inputs.fetch.dword_2 = s.fetch[2];
      inputs.fetch.dword_3 = s.fetch[3];
      inputs.fetch.dword_4 = s.fetch[4];
      inputs.fetch.dword_5 = s.fetch[5];
      break;
    }
  }
  if (fetch_xor && count) stages[0].fetch.dword_0 ^= fetch_xor;
  const uint64_t hash = XXH3_64bits_withSeed(stages.data(), count * sizeof(StageInputs), used_mask);
  return hash ? hash : 1;
}
}  // namespace

// ---------------------------------------------------------------- S2b helpers --
namespace {
// NdIsLightingShader / NdIsPs41's file test (quest/deferred/nd_common.inc, nd_probe.inc) from the name class byte, the
// string test when it was never computed. (Not the recorder's functions: their check mode counts on recorder state.)
template <class Shader>
bool NdpGtLighting(const Shader* s) {
  if (!s) return false;
  if (s->quest_nd_name_class & quest_r112::kNcKnown) return (s->quest_nd_name_class & quest_r112::kNcLighting) != 0;
  return NdShortName(s->filename).starts_with("deferred_lighting");
}
template <class Shader>
bool NdpGtPs41(const Shader* ps) {
  if (!ps) return false;
  if (ps->hash == kNdPs41Hash) return true;
  if (ps->quest_nd_name_class & quest_r112::kNcKnown) return (ps->quest_nd_name_class & quest_r112::kNcPs41File) != 0;
  return ps->filename.find("deferred_lighting_ps41.bin") != std::string::npos;
}
// NdClassifyDraw's light class of a role (kGtClsCount: no light role).
inline uint8_t NdpGtRoleClass(LightPassRole role) {
  switch (role) {
    case LightPassRole::kLocalStencilSetup: return quest_ndp::kGtMark;
    case LightPassRole::kLocalContribution: return quest_ndp::kGtLight;
    case LightPassRole::kGlobalContribution: return quest_ndp::kGtSun;
    case LightPassRole::kAmbientVolume: return quest_ndp::kGtAmb;
    default: return quest_ndp::kGtClsCount;
  }
}
// The target part of quest_ndp::GTgtIn from a draw's colour / depth descriptors and its attachment usage: what
// ResolveRenderingTarget makes of them for NdClassifyDraw (quest_ndp::GTgtTargetOf, host-tested against a transcription
// of ResolveRenderingTarget's rules), the reflection registration looked up with FindNativeReflectionSurface -- the
// recorder's lookup -- on the worker's copy of the registry.
template <class Desc>
quest_ndp::GTgtIn NdpGTgtTarget(const Desc* colors, const Desc& depth, const NativeAttachmentUsage& usage) {
  static_assert(kRenderTargetCount == 4);
  return quest_ndp::GTgtTargetOf(
      colors, depth, usage.color_attachment_mask, usage.depth_stencil_aspects != 0,
      [](const Desc& d) { return NdIsGbufColorFormat(ConvertSurfaceFormat(d.format, false)); },
      [](const Desc& d, bool is_depth) -> uint32_t {
        const NativeReflectionTarget* r = FindNativeReflectionSurface(g_ndp_refl_reg, d, is_depth);
        return r ? 1u + uint32_t(r->family) : 0u;
      });
}
}  // namespace

// ---------------------------------------------------------------- material memo --
// (material id, registry generation) -> NdpMat; a miss resolves the handles through FindRegisteredShader, the
// worker's registry (what ApplyPendingStateCommands resolves the Set* stream with). The flags are the lane's
// (lane_facts.inc LaneMaterialFacts), computed by the same predicates. (Not shared with the lane's memo: its value type
// lacks the identities / prefixes, and the lane runs only in its own measurement modes)
template <class Draw, class FindShader>
const NdpMat& NdpMaterial(const Draw& lean, uint32_t gen, FindShader&& find) {
  const quest_lane::LaneMatKey key{lean.material->id, gen, 0};
  if (const NdpMat* hit = g_ndp_mat_memo.Find(key)) [[likely]] {
    ++g_ndp_c.mat_hit;
    return *hit;
  }
  ++g_ndp_c.mat_miss;
  const auto& material = *lean.material;
  const auto* vs = find(material.vertex_shader, ShaderStage::kVertex);
  const auto* ps = find(material.pixel_shader, ShaderStage::kPixel);
  const auto* decl = material.declaration_resource.get();
  NdpMat m;
  m.vs = vs;
  m.ps = ps;
  m.decl = decl;
  m.decl_hash = decl ? decl->content_hash : 0;
  m.vs_hash = vs ? vs->hash : 0;
  m.ps_hash = ps ? ps->hash : 0;
  m.in_sig = vs ? vs->input_signature_hash : 0;
  m.ident = (vs && decl) ? NdpIdentity(vs, ps, decl, material.strides) : 0;
  m.req = NdpRequiredHint(vs, decl);
  m.color_out = ps ? ps->color_output_mask : 0;
  m.vs_prefix = NativeConstantUploadPrefix(vs, kVertexConstantsSize);
  m.ps_prefix = NativeConstantUploadPrefix(ps, kPixelConstantsSize);
  uint32_t flags = 0;
  if (ps && ps->water_surface) flags |= quest_lane::kMatWater;
  if (ps && ps->hash == kNdPs41Hash) flags |= quest_lane::kMatPs41 | quest_lane::kMatR4;
  if (ps && ps->hash == kNdGmPs9) flags |= quest_lane::kMatPs9;
  if (ps && NdFogCandidatePs(ps->hash)) flags |= quest_lane::kMatFogSet;
  if (ps && NdIsLightingShader(ps)) flags |= quest_lane::kMatLaContrib;
  if (vs && vs->used_texture_mask) flags |= quest_lane::kMatVsTex;
  if (!ps) flags |= quest_lane::kMatVsOnly;
  // S2b (the target-set class): NdClassifyDraw's shader tests, from the shader's name class (the string tests when it
  // was never computed) -- the same answers NdIsPs41 / NdIsLightingShader give, without their recorder-side check
  // counters
  m.gt = (NdpGtPs41(ps) ? kNdpGtPs41 : 0u) | (NdpGtLighting(vs) || NdpGtLighting(ps) ? kNdpGtLighting : 0u);
  if (flags & (quest_lane::kMatPs41 | quest_lane::kMatR4 | quest_lane::kMatPs9 | quest_lane::kMatFogSet |
               quest_lane::kMatLaContrib))
    flags |= quest_lane::kMatPlanRole;
  m.flags = flags;
  return g_ndp_mat_memo.Insert(key, m);
}

// The check-side facts of a record (what QuestWriteRecorderHints / SnapshotDrawConstants write on the expansion), each
// under the latched cvar the expansion writes it under. `perturb` = kNcDecl + 1 / kNcIdent + 1 for those controls.
template <class Draw, class Shader, class Decl>
quest_ndp::NdpFacts NdpFactsBuild(const Draw& lean, const NdpMat& m, uint32_t perturb) {
  quest_ndp::NdpFacts f;
  if (g_ndp_cv.hash) f.memo_sig = lean.fixed->memo_signature;
  const Shader* vs = static_cast<const Shader*>(m.vs);
  const Decl* decl = static_cast<const Decl*>(m.decl);
  // QuestWriteRecorderHints returns before writing any hint without a VS or declaration object.
  if (!vs || !decl) return f;
  if (g_ndp_cv.ptable)
    f.ident = perturb == quest_ndp::kNcIdent + 1u
                  ? NdpIdentity(vs, static_cast<const Shader*>(m.ps), decl, lean.material->strides, 1)
                  : m.ident;
  if (g_ndp_cv.stable) {
    f.decl_hash = m.decl_hash;
    f.in_sig = m.in_sig;
    f.valid = 1;
  }
  if (g_ndp_cv.hints) f.req = perturb == quest_ndp::kNcDecl + 1u ? NdpRequiredHint(vs, decl, 1) : m.req;
  return f;
}

// ---------------------------------------------------------------- the build --
// NdpBuild: the native draw of an admitted record, from the record, its interns and the material facts only -- the
// expansion's sources for each field (QuestLeanExpandRecord): constants "SnapshotDrawConstants' worker-side fields"
// under the latched cvars, texture signature the same inputs. `perturb` = kNcStart + 1 / kNcTex + 1 for those controls
// (the build rerun with that input changed).
quest_ndp::NdpDraw Gta4NativeGraphicsSystem::NdpBuild(const void* lean_draw, const void* mat_facts, uint32_t frame,
                                                      uint32_t record, uint32_t slot, uint8_t cls, uint32_t perturb) {
  const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(lean_draw);
  const NdpMat& m = *static_cast<const NdpMat*>(mat_facts);
  quest_ndp::NdpDraw d;
  std::memset(&d, 0, sizeof(d));
  d.vs = m.vs;
  d.ps = m.ps;
  d.targets = lean.targets;
  d.fixed = lean.fixed;
  d.texset = lean.texset;
  d.streams = lean.streams;
  if (g_ndp_cv.hash) {
    d.flags |= quest_ndp::kFlagHashOn;
    if (g_ndp_cv.ring && g_ndp_cv.partial && worker_ring_valid_.load(std::memory_order_acquire)) {
      d.vs_off = lean.vertex_constants;
      d.ps_off = lean.pixel_constants;
      d.ring_serial = worker_ring_serial_;
      d.flags |= quest_ndp::kFlagRing;
    }
    d.tex_sig = NdpTexSig(lean.material->used_texture_mask, *lean.texset,
                          perturb == quest_ndp::kNcTex + 1u ? 1u : 0u);
  }
  if (perturb == quest_ndp::kNcStart + 1u) {
    QuestLeanDraw copy;
    std::memcpy(&copy, &lean, sizeof(copy));
    copy.args[2] += 3;
    quest_ndp::FillFromRecord(d, copy);
  } else {
    quest_ndp::FillFromRecord(d, lean);
  }
  d.lean_frame = frame;
  d.record = record;
  d.af_window = UINT32_MAX;
  d.aux = UINT32_MAX;
  d.cls = cls;
  d.slot = uint8_t(slot);
  if (m.flags & quest_lane::kMatVsOnly) d.flags |= quest_ndp::kFlagVsOnly;
  if (m.flags & quest_lane::kMatVsTex) d.flags |= quest_ndp::kFlagVsTex;
  if (m.vs_prefix > lean.vertex_constant_bytes || m.ps_prefix > lean.pixel_constant_bytes)
    d.flags |= quest_ndp::kFlagPrefixShort;
  return d;
}

// The same facts read off the expansion (the old path's command, the fields the recorder reads): what quest_ndp::Diff
// compares the build with. The hint fields are the expansion's own (QuestWriteRecorderHints' memo), not recomputed.
quest_ndp::NdpCheck Gta4NativeGraphicsSystem::NdpFromExpansion(const NativeCommand& e) const {
  quest_ndp::NdpCheck x;
  std::memset(&x, 0, sizeof(x));
  quest_ndp::NdpDraw& d = x.d;
  const NativePipelineState* state = e.pipeline_state.get();
  d.vs = state ? state->vertex_shader_resource : nullptr;
  d.ps = state ? state->pixel_shader_resource : nullptr;
  d.tex_sig = e.texture_inputs_signature;
  d.vs_off = e.worker_vertex_constants_offset;
  d.ps_off = e.worker_pixel_constants_offset;
  d.ring_serial = e.worker_ring_serial;
  if (e.worker_ring_serial) d.flags |= quest_ndp::kFlagRing;
  if (const NativeShaderState* s = e.shader_state.get()) {
    d.vs_bytes = uint16_t(s->vertex_constants ? s->vertex_constants->quest_lean_host_bytes : 0u);
    d.ps_bytes = uint16_t(s->pixel_constants ? s->pixel_constants->quest_lean_host_bytes : 0u);
    d.vs_bool = s->vertex_booleans;
    d.ps_bool = s->pixel_booleans;
  }
  if (e.type == CommandType::kDrawIndexedPrimitive && e.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
    DrawIndexedPrimitiveCommand draw;
    std::memcpy(&draw, e.bytes.data(), sizeof(draw));
    quest_ndp::FillFromDip(d, draw);
  }
  d.phase = uint8_t(uint32_t(e.render_phase) & 0xFu);
  d.phase_object = e.render_phase_object;
  if (e.quest_lean_record) {
    d.lean_frame = uint32_t(e.quest_lean_record >> 32);
    d.record = uint32_t(e.quest_lean_record) - 1u;
  }
  d.af_window = e.nd_cmd.window_offset;
  d.af_q = e.nd_cmd.record_k;  // (S2: u16, no clamp)
  x.f.memo_sig = e.pipeline_memo_signature;
  x.f.ident = e.quest_pipeline_identity;
  x.f.decl_hash = e.quest_stream_declaration_hash;
  x.f.in_sig = e.quest_stream_shader_hash;
  x.f.valid = e.quest_stream_hashes_valid ? 1u : 0u;
  x.f.req = e.quest_required_streams;
  return x;
}

// The record-made NdLiteFacts of an admitted DIP (the draw case of NdLiteFactsOf, from the record's interns and the
// material facts instead of the command and its snapshot). `perturb` = kNcLite + 1: RT0's colour write mask ^ 0xF (an
// input of SelectNativeDrawAttachmentUsage).
void Gta4NativeGraphicsSystem::NdpLiteFactsOfRecord(const void* lean_draw, const void* mat_facts, NdLiteFacts& x,
                                                    uint32_t perturb) const {
  const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(lean_draw);
  const NdpMat& m = *static_cast<const NdpMat*>(mat_facts);
  x = NdLiteFacts{};
  x.type = uint32_t(CommandType::kDrawIndexedPrimitive);
  x.kind = NdGmKind::kDraw;
  x.bits |= kNdLiteHasPs;  // (an expansion always has a pipeline snapshot)
  x.ps = m.ps_hash;
  x.vs = m.vs_hash;
  const auto key = [](const SurfaceDescriptor& d) {
    NdLiteKey k;
    k.handle = d.handle;
    k.address = d.address;
    k.base = d.base;
    k.width = d.width;
    k.height = d.height;
    return k;
  };
  const auto& desc = lean.targets->descriptors;
  x.keys[0] = key(desc[kRenderTargetCount]);
  for (uint32_t k = 0; k < 4; ++k) x.keys[1 + k] = key(desc[k]);
  x.key_set = 0x1Fu;
  const NativeFixedFunctionState& f = lean.fixed->state;
  {
    uint32_t packed = 0;
    for (uint32_t index = 0; index < kRenderTargetCount; ++index) {
      const VkFormat format = ConvertSurfaceFormat(desc[index].format, false);
      const uint32_t components = format == VK_FORMAT_UNDEFINED ? 0xFu : GetNativeColorFormatComponentMask(format);
      packed |= components << (index * 4u);
    }
    const uint32_t write_mask = f.color_write_mask ^ (perturb == quest_ndp::kNcLite + 1u ? 0xFu : 0u);
    const NativeAttachmentUsage usage = SelectNativeDrawAttachmentUsage(
        write_mask, m.color_out, packed, f.depth_enable != 0, f.stencil_enable != 0);
    x.bits |= kNdLiteUsage;
    x.color_used = uint8_t(usage.color_attachment_mask & 0xFu);
    x.depth_used = usage.depth_stencil_aspects != 0;
    x.write_mask = usage.color_write_mask;
  }
  const uint32_t used = lean.material->used_texture_mask;
  for (const auto& stage : lean.texset->stages) {
    if (stage.stage >= kTextureStageCount || !(used & (1u << stage.stage)) || !stage.resource) continue;
    x.tex_mask |= 1u << stage.stage;
    x.tex_gen[stage.stage] = static_cast<const NativeTextureResource*>(stage.resource)->generation;
  }
  if (NdR3D3WritesDs(f)) x.bits |= kNdLiteDsWriteFfs;
  x.blend0 = f.blend_controls[0];
  for (uint32_t t = 0; t < 4; ++t) {
    if (!(x.color_used & (1u << t))) continue;
    const NativeBlendControlState b = DecodeNativeBlendControl(f.blend_controls[t]);
    if (b != kNativeBlendControlIdentity) x.bits |= kNdLiteBlend;
    for (const uint32_t factor : {b.source_color, b.destination_color, b.source_alpha, b.destination_alpha})
      if (factor == 10u || factor == 11u || factor == 16u) x.bits |= kNdLiteDstAlpha;
  }
  if (f.depth_enable) x.bits |= kNdLiteDepthTest;
  if (f.depth_write_enable) x.bits |= kNdLiteDepthWrite;
  if (f.stencil_enable) x.bits |= kNdLiteStencil;
  if (f.alpha_test_enable) x.bits |= kNdLiteAlphaTest;
  if (f.alpha_to_mask_enable) x.bits |= kNdLiteA2c;
  if (f.user_clip_plane_enable_mask) x.bits |= kNdLiteClip;
  if (!NdR3D1aNoDepthStencilEffect(NdR3StateOf(f))) x.bits |= kNdLiteDsEffect;
  x.prim_type = lean.args[0];
  x.prim_count = lean.args[3];
  if (x.ps == kNdR4Ps41 && x.vs == kNdR4Vs20) x.bits |= kNdLitePs41Vs20;
}

// One control on a draw that compared equal (stratum `stratum`): the next enabled kind that applies to it.
void Gta4NativeGraphicsSystem::NdpControl(uint32_t stratum, const void* control_source) {
  using namespace quest_ndp;
  const NdpCtlSrc& s = *static_cast<const NdpCtlSrc*>(control_source);
  Counts& c = g_ndp_c;
  const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(s.lean);
  const auto applies = [&](uint32_t k) {
    switch (k) {
      case kNcRing:
      case kNcStart: return true;
      case kNcTex: return (s.native.d.flags & kFlagHashOn) && lean.material->used_texture_mask != 0;
      case kNcDecl: {
        const uint32_t m = s.native.f.req & 0xFFFFu;
        return g_ndp_cv.hints && !(s.native.f.req & 0x40000000u) && m != 0 && m != 0xFFFFu;
      }
      case kNcIdent: return g_ndp_cv.ptable && s.native.f.ident != 0;
      case kNcLite: return (s.lr.color_used & 1u) != 0;
      default: return false;
    }
  };
  uint32_t kind = kNcKindCount;
  for (uint32_t i = 0; i < kNcKindCount; ++i) {
    const uint32_t k = NcNextKind(g_ndp_nc, (g_ndp_nc_rr + i) % kNcKindCount);
    if (k < kNcKindCount && applies(k)) {
      kind = k;
      break;
    }
  }
  if (kind == kNcKindCount) return;
  g_ndp_nc_rr = (kind + 1) % kNcKindCount;
  ++c.nck_app[kind];
  NdpCheck ctl = s.native;
  NdLiteFacts lctl;
  bool reached = false, trip = false;
  if (kind == kNcLite) {
    NdpLiteFactsOfRecord(s.lean, &s.mat, lctl, kNcLite + 1u);
    reached = LiteDiff(lctl, s.lr) != 0;
    trip = reached && LiteDiff(lctl, s.lc) != 0;
  } else {
    if (kind == kNcRing) {
      ctl.d.vs_off += 256;  // NC-1 (an output field: reaches by construction; wiring only)
    } else if (kind == kNcStart || kind == kNcTex) {
      ctl.d = NdpBuild(s.lean, &s.mat, s.native.d.lean_frame, s.native.d.record, s.native.d.slot, s.native.d.cls,
                       kind + 1u);
      ctl.d.af_window = s.native.d.af_window;
      ctl.d.af_q = s.native.d.af_q;
      ctl.d.flags = s.native.d.flags;
    } else {
      ctl.f = NdpFactsBuild<QuestLeanDraw, NativeShader, NativeVertexDeclaration>(lean, s.mat, kind + 1u);
    }
    reached = Diff(ctl, s.native) != 0;
    trip = reached && Diff(ctl, s.exp) != 0;
  }
  if (!reached) return;
  ++c.nck_reach[kind];
  ++c.nc_inj[stratum];
  if (trip) {
    ++c.nck_trip[kind];
    ++c.nc_trip[stratum];
  }
}

// ---------------------------------------------------------------- the target-set G class --
// One lean record (NdpWorkerPre, before its gates): its class under NdClassifyDraw's rules, the frame's sets advanced
// in assembly order. kGtClsCount when the record cannot be read (no targets / fixed / material / lighting intern): it
// moves nothing (counted gt_unk).
uint8_t Gta4NativeGraphicsSystem::NdpGTgtRecord(const void* lean_draw) {
  using namespace quest_ndp;
  const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(lean_draw);
  GCensusW& c = g_ndp_gw0;
  ++c.gt_draws;
  if (!lean.targets || !lean.fixed || !lean.material || !lean.lighting || !lean.material->id) [[unlikely]] {
    ++c.gt_unk;
    return kGtClsCount;
  }
  // the material's PS colour outputs and shader tests from the classifier's own memo (never the admission's
  // g_ndp_mat_memo: gate 4's mat_hit / mat_miss and its evictions stay what they were)
  const uint32_t gen = shader_registry_generation_.load(std::memory_order_relaxed);
  const GTgtMatMemo::E* mh = g_ndp_gt_mat.Find(lean.material->id, gen);
  if (!mh) [[unlikely]] {
    const auto* vs = FindRegisteredShader(lean.material->vertex_shader, ShaderStage::kVertex);
    const auto* ps = FindRegisteredShader(lean.material->pixel_shader, ShaderStage::kPixel);
    mh = &g_ndp_gt_mat.Insert(lean.material->id, gen, ps ? ps->color_output_mask : 0u,
                              (NdpGtPs41(ps) ? kNdpGtPs41 : 0u) |
                                  (NdpGtLighting(vs) || NdpGtLighting(ps) ? kNdpGtLighting : 0u));
  }
  const GTgtMatMemo::E& m = *mh;
  GTgtIn t;
  if (const GTgtIn* hit = g_ndp_gt_memo.Find(lean.targets, lean.fixed, m.color_out)) [[likely]] {
    t = *hit;
  } else {
    const auto& desc = lean.targets->descriptors;
    const NativeFixedFunctionState& f = lean.fixed->state;
    uint32_t packed = 0;
    for (uint32_t index = 0; index < kRenderTargetCount; ++index) {
      const VkFormat format = ConvertSurfaceFormat(desc[index].format, false);
      packed |= (format == VK_FORMAT_UNDEFINED ? 0xFu : GetNativeColorFormatComponentMask(format)) << (index * 4u);
    }
    const NativeAttachmentUsage usage = SelectNativeDrawAttachmentUsage(
        f.color_write_mask, m.color_out, packed, f.depth_enable != 0, f.stencil_enable != 0);
    t = NdpGTgtTarget(&desc[0], desc[kRenderTargetCount], usage);
    g_ndp_gt_memo.Insert(lean.targets, lean.fixed, m.color_out, t);
  }
  if (t.reject) [[unlikely]] {  // (the recorder never classifies a rejected target)
    ++c.gt_rej;
    return kGtClsCount;
  }
  t.ps41 = (m.gt & kNdpGtPs41) != 0;
  t.lighting = (m.gt & kNdpGtLighting) != 0;
  const uint8_t role = NdpGtRoleClass(lean.lighting->lighting.role);
  t.light = role != kGtClsCount;
  const bool closed = g_ndp_gt.closed;
  const uint32_t sets = g_ndp_gt.count;
  uint8_t why = kGtWhyNo;
  const uint8_t cls = GTgtClassify(g_ndp_gt, t, t.light ? role : uint8_t(kGtLight), &why);
  if (!closed && g_ndp_gt.closed) ++c.gt_closed;
  c.gt_sets += g_ndp_gt.count - sets;
  if (why < kGtWhyCount && why != kGtWhyNo) ++c.gt_why[why];
  if (lean.type == uint8_t(CommandType::kDrawIndexedPrimitive)) {
    const bool ph = (lean.phase_flags & 0xFu) == uint32_t(RenderPhase::kSceneToGBuffer);
    const bool tg = cls == kGtG;
    c.ph += ph ? 1u : 0u;
    c.tg += tg ? 1u : 0u;
    c.both += (ph && tg) ? 1u : 0u;
  }
  return cls;
}

// An old-path draw (NdpWorkerOldDraw): the classifier's state in assembly order (its class is never used: an old-path
// draw is no record).
void Gta4NativeGraphicsSystem::NdpGTgtCommand(const NativeCommand& command) {
  using namespace quest_ndp;
  GCensusW& c = g_ndp_gw0;
  ++c.gt_draws;
  const NativePipelineState* state = command.pipeline_state.get();
  if (!state) [[unlikely]] {
    ++c.gt_unk;
    return;
  }
  const NativeAttachmentUsage usage = GetRenderingTargetUsage(command);
  GTgtIn t = NdpGTgtTarget(&state->render_targets[0], state->depth_stencil, usage);
  if (t.reject) [[unlikely]] {
    ++c.gt_rej;
    return;
  }
  const NativeShader* vs = state->vertex_shader_resource;
  const NativeShader* ps = state->pixel_shader_resource;
  t.ps41 = NdpGtPs41(ps);
  t.lighting = NdpGtLighting(vs) || NdpGtLighting(ps);
  const uint8_t role = NdpGtRoleClass(command.lighting.role);
  t.light = role != kGtClsCount;
  const bool closed = g_ndp_gt.closed;
  const uint32_t sets = g_ndp_gt.count;
  GTgtClassify(g_ndp_gt, t, t.light ? role : uint8_t(kGtLight));
  if (!closed && g_ndp_gt.closed) ++c.gt_closed;
  c.gt_sets += g_ndp_gt.count - sets;
}

// A TextureLock that records the partial assembly frame (the recorder's next recording starts its G-buffer state anew
// at NdLatch): the worker's sets start anew with it.
void Gta4NativeGraphicsSystem::NdpGTgtReset() {
  g_ndp_gt.Reset();
  g_ndp_gt_memo.NextGen();
}

// The worker's copy of the reflection registry (the target-set class): its RegisterReflectionTarget sync, its
// kReleaseResource and a device reset, with the registry's own functions -- kept at any gta4_quest_c value (a
// reflection registered while the class is off must be known when it turns on). A change moves the target memo's
// generation (the reflection bit is part of its value).
void Gta4NativeGraphicsSystem::NdpGReflNote(const NativeReflectionTarget& target) {
  RegisterNativeReflectionTarget(g_ndp_refl_reg, target);
  g_ndp_gt_memo.NextGen();
}
void Gta4NativeGraphicsSystem::NdpGReflErase(uint32_t resource) {
  if (g_ndp_refl_reg.empty()) [[likely]] return;
  if (EraseNativeReflectionRegistration(g_ndp_refl_reg, resource)) g_ndp_gt_memo.NextGen();
}
void Gta4NativeGraphicsSystem::NdpGReflClear() {
  g_ndp_refl_reg.clear();
  g_ndp_gt_memo.NextGen();
}

// ---------------------------------------------------------------- render worker hooks --
// The span loop, before QuestLeanExpandRecord of record `index` of `carrier`'s span (g_ndp_w): admission and build.
void Gta4NativeGraphicsSystem::NdpWorkerPre(const NativeCommand& carrier, uint32_t index,
                                            const std::vector<std::pair<RenderPhase, uint32_t>>& phases) {
  using namespace quest_ndp;
  NdpCur& cur = g_ndp_cur;
  cur.admitted = false;
  cur.fail = kAdmOk;
  Counts& c = g_ndp_c;
  ++c.recs;
  const QuestLeanSpan& span = carrier.quest_lean_span;
  QuestLeanArena& arena = QuestLeanArenas()[span.slot];
  const uint32_t record = span.first + index;
  g_ndp_rc_span_end = span.first + span.count;  // (RC-0 A0: the PROBE peek's bound; a store, read under PROBE)
  const QuestLeanDraw& lean = arena.draws[record];
  // The target-set class, every record of a frame the classifier runs on, before any gate (a refused record still
  // opens / closes the frame's G-buffer as the recorder's NdClassifyDraw sees it). Before the admission's timed window
  // (its adm_ns / ref_ns stay the gates'), timed on its own tick (c1g gt_ns).
  cur.gt = uint8_t(kGtClsCount);
  if (g_ndp_gt_on) [[unlikely]] {
    if ((g_ndp_gt_tick++ & 63u) == 0) [[unlikely]] {
      const uint64_t g0 = QcpuNowNs();
      cur.gt = NdpGTgtRecord(&lean);
      g_ndp_gw0.gt_ns += QcpuNowNs() - g0;
      ++g_ndp_gw0.gt_timed;
    } else {
      cur.gt = NdpGTgtRecord(&lean);
    }
  }
  const bool timed = !g_ndp_check && (g_ndp_tick++ & 63u) == 0;
  const uint64_t t0 = timed ? QcpuNowNs() : 0;
  cur.lean = &lean;
  cur.g_phase = (lean.phase_flags & 0xFu) == uint32_t(RenderPhase::kSceneToGBuffer);  // (S2 census)
  cur.asm_size = assembly_frame_.size();
  const auto refuse = [timed, t0](Adm why) {
    g_ndp_cur.fail = uint8_t(why);
    ++g_ndp_c.fail[why];
    if (timed) [[unlikely]] {
      g_ndp_c.ref_ns += QcpuNowNs() - t0;
      ++g_ndp_c.ref_timed;
    }
  };
  // 1 frame
  if (!g_ndp_frame_ok || !pipelined_recording_) return refuse(kAdmFrame);
  // 2 record
  if (lean.type != uint8_t(CommandType::kDrawIndexedPrimitive) ||
      (lean.info & (kQuestLeanInfoAudited | kQuestLeanInfoCompareRefs | kQuestLeanInfoTransient)) || !lean.streams ||
      lean.streams->volatile_set || arena.topt_on)
    return refuse(kAdmRec);
  // 3 the expansion's preconditions
  if (!(lean.info & kQuestLeanInfoRingConstants) || !worker_constant_ring_.mapping || !lean.targets || !lean.fixed ||
      !lean.material || !lean.texset || !lean.lighting || !lean.material->id)
    return refuse(kAdmPre);
  // 3b atlas-only class selection (bit 4 / bit 1024 alone): a record whose targets are not shadow targets can only be
  // refused (gate 5 admits an atlas caster only into them), so it is refused here, before the material memo -- the
  // frame-wide price of the admission on the ~1 800-3 700 non-atlas records of a live frame. (Its refusal is counted
  // under cls, not vs_nosh / mat: the material is never looked at.)
  if (!(g_ndp_cls_bits & kBitG) &&
      !NdShtShadowTargets(lean.targets->descriptors[0], lean.targets->descriptors[kRenderTargetCount]))
    return refuse(kAdmCls);
  // 4 material
  const uint32_t gen = shader_registry_generation_.load(std::memory_order_relaxed);
  if (gen != g_ndp_registry_seen) [[unlikely]] {
    g_ndp_mat_memo.Clear();
    g_ndp_registry_seen = gen;
  }
  const auto find = [this](uint32_t handle, ShaderStage stage) { return FindRegisteredShader(handle, stage); };
  const NdpMat& m = NdpMaterial(lean, gen, find);
  constexpr uint32_t kMatOut = quest_lane::kMatPlanRole | quest_lane::kMatWater | quest_lane::kMatTemporal |
                               quest_lane::kMatLightRole | quest_lane::kMatPs41 | quest_lane::kMatLaContrib;
  if (m.flags & kMatOut) return refuse(kAdmMat);
  // 5 class: atlas = VS-only into shadow-map targets (the C1w / SH tail identity: no RT0, a square depth >= 512),
  // G = SceneToGBuffer with a PS
  const uint32_t phase = lean.phase_flags & 0xFu;
  uint8_t cls;
  if (m.flags & quest_lane::kMatVsOnly) {
    const auto& desc = lean.targets->descriptors;
    if (!NdShtShadowTargets(desc[0], desc[kRenderTargetCount])) {
      ++c.vs_nosh;
      if (quest_xr::SdcItemBits() & quest_sdc_memo::kModeWork) [[unlikely]] SdcClsNote(*lean.targets, phase, cur.gt, true);
      return refuse(kAdmCls);
    }
    if (!(g_ndp_cls_bits & kBitAtlas)) return refuse(kAdmCls);
    cls = kClsAtlas;
  } else if (LiveTexOn(g_ndp_w) && (g_ndp_cls_bits & kBitAtlas) &&
             NdShtShadowTargets(lean.targets->descriptors[0], lean.targets->descriptors[kRenderTargetCount])) {
    // C-1 T1 (bit 8192 with 1024): a VS+PS material drawn into shadow-map targets (the alpha cut-outs: gta_default /
    // vehicle / billboard casters) is an atlas caster too; kMatOut above still refuses the plan roles, PS41,
    // temporal and L-a materials, gate 8 the dynamic texsets.
    cls = kClsAtlas;
    ++g_ndp_lw.adm_ps;
  } else if (LiveGOn(g_ndp_w) ? cur.gt == kGtG : phase == uint32_t(RenderPhase::kSceneToGBuffer)) {
    // (S2b: under LiveGOn the G class is the target-set class -- NdClassifyDraw's on the worker, D0 addendum;
    // without 16384 the phase class as before)
    if (!(g_ndp_cls_bits & kBitG)) return refuse(kAdmCls);
    cls = kClsG;
  } else {
    // C-1 T1 step 0: the textured / PS shadow casters the next slice targets
    if (NdShtShadowTargets(lean.targets->descriptors[0], lean.targets->descriptors[kRenderTargetCount])) {
      ++c.cls_ps;
      if (lean.material->used_texture_mask | lean.material->vertex_texture_mask) ++c.cls_ps_tex;
    }
    if (quest_xr::SdcItemBits() & quest_sdc_memo::kModeWork) [[unlikely]] {
      SdcClsNote(*lean.targets, phase, cur.gt, false);
      SdcFwNote(lean, m.ps, phases.empty() ? uint32_t(RenderPhase::kUnknown) : uint32_t(phases.back().first),
                phases.empty() ? 0u : phases.back().second, phase);
    }
    return refuse(kAdmCls);
  }
  // 6 phase: the record's against the worker's stack top (the expansion takes the stack's)
  const uint32_t stack_phase = phases.empty() ? uint32_t(RenderPhase::kUnknown) : uint32_t(phases.back().first);
  const uint32_t stack_object = phases.empty() ? 0u : phases.back().second;
  if ((stack_phase & 0xFu) != phase || stack_object != lean.render_phase_object) return refuse(kAdmPhase);
  // 7 iso
  if (lean.lighting->lighting.role != LightPassRole::kNone || lean.lighting->light_trace_id) return refuse(kAdmIso);
  // 8 dyntex (a deviation 's C-1, which admits dynamic texsets through PftPrepareOne<NdpView>)
  for (const QuestLeanTextureSet::Stage& stage : lean.texset->stages) {
    if (stage.stage >= kTextureStageCount || !stage.resource) continue;
    const NativeTextureResource* t = stage.resource;
    if (t->origin != NativeTextureOrigin::kGuestSnapshot || t->gpu_produced || t->packed_depth_source)
      return refuse(kAdmDyntex);
  }
  // 9 xcheck: the worker's Set* state is the record's (the expansion's XCHECK set) and resolves the material's objects
  {
    const NativePipelineState& real = pipeline_state_;
    const QuestLeanMaterial& material = *lean.material;
    const QuestLeanStreamSet& streams = *lean.streams;
    const QuestLeanTargets& targets = *lean.targets;
    bool ok = real.vertex_shader == material.vertex_shader && real.pixel_shader == material.pixel_shader &&
              real.vertex_declaration == material.declaration && real.vertex_shader_resource == m.vs &&
              real.pixel_shader_resource == m.ps;
    const NativeVertexDeclaration* resolved = real.vertex_declaration_resource.get();
    const NativeVertexDeclaration* mirrored = material.declaration_resource.get();
    ok = ok && bool(resolved) == bool(mirrored) &&
         (!resolved || (resolved->content_hash == mirrored->content_hash &&
                        resolved->maximum_stream == mirrored->maximum_stream));
    for (const QuestLeanTextureSet::Stage& stage : lean.texset->stages)
      if (stage.stage < kTextureStageCount && real.textures[stage.stage] != stage.state_handle) ok = false;
    for (uint32_t stream = 0; ok && stream < kVertexStreamCount; ++stream) {
      const auto& binding = real.vertex_streams[stream];
      const quest_r112::StreamValues v = QuestLeanStreamAt(streams, stream);
      ok = binding.buffer == v.state_handle && binding.offset == v.offset && binding.stride == v.stride &&
           binding.stride_words == v.stride_words && binding.stride == material.strides[stream];
    }
    ok = ok && real.index_buffer == streams.index_state_handle &&
         real.depth_stencil_trace_wrapper == targets.depth_stencil_trace_wrapper &&
         real.depth_stencil_trace_caller == targets.depth_stencil_trace_caller;
    if (!ok) return refuse(kAdmXcheck);
  }
  const uint64_t t1 = timed ? QcpuNowNs() : 0;
  cur.draw = NdpBuild(&lean, &m, span.frame, record, span.slot, cls, 0);
  cur.mat = m;
  cur.admitted = true;
  ++c.adm[cls];
  if (cls == kClsG && LiveGOn(g_ndp_w)) [[unlikely]] ++g_ndp_gw0.tg_adm;
  if (cls == kClsAtlas) ++c.atlas_ph[phase & 15u];
  if (timed) [[unlikely]] {
    const uint64_t t2 = QcpuNowNs();
    NdLiteFacts scratch;
    NdpLiteFactsOfRecord(&lean, &m, scratch, 0);
    g_ndp_sink = g_ndp_sink ^ scratch.bits;
    const uint64_t t3 = QcpuNowNs();
    const uint64_t k0 = QcpuNowNs();
    const uint64_t k1 = QcpuNowNs();
    c.adm_ns += t2 - t0;
    c.build_ns += t2 - t1;
    c.lite_ns += t3 - t2;
    c.clk_ns += k1 - k0;
    ++c.timed;
  }
}

// The expansion of the record NdpWorkerPre saw failed (a DEAD resource / STALE record): an admitted one is `lost`.
void Gta4NativeGraphicsSystem::NdpWorkerFailed() {
  if (g_ndp_cur.admitted) ++g_ndp_c.lost;
  // An admitted G record of a G-live frame (an opener) whose expansion failed (the c1g must-zero)
  if (g_ndp_cur.admitted && g_ndp_live_g && g_ndp_cur.draw.cls == quest_ndp::kClsG) [[unlikely]] ++g_ndp_gw.lost;
  g_ndp_cur.admitted = false;
  g_ndp_pend_decl.reset();  // (a mirrored record whose expansion failed is never appended)
  g_ndp_pend_g = false;     // (S2: nor is an opener's group opened)
}

// C1wFilter dropped the expansion (the native path runs C1w on the record: counted, never compared).
void Gta4NativeGraphicsSystem::NdpWorkerDropped() {
  if (g_ndp_cur.admitted) ++g_ndp_c.c1w_drop;
  g_ndp_cur.admitted = false;
  g_ndp_pend_g = false;
}

// NdAfWorkerWrite's placement decision (every draw that reached it, lean or old path). `head`: the writer opened a
// window at this draw with the PREVIOUS decided draw as slot 0 -- the head the shadow cannot see at its own Post.
void Gta4NativeGraphicsSystem::NdpAfTap(const NativeCommand& command, bool head) {
  using namespace quest_ndp;
  const AfHeads::Tap tap = g_ndp_heads.OnDecision(&command, head);
  if (tap == AfHeads::kTapNone) [[likely]] return;
  Counts& c = g_ndp_c;
  // Between NdpWorkerPre and NdpWorkerPost of an admitted record the only write is that record's expansion.
  const bool member_native = g_ndp_cur.admitted;
  if (tap == AfHeads::kTapHeadOther) {
    if (member_native) ++c.head_x;
    return;
  }
  NdpPrev& p = g_ndp_prev;
  const uint8_t cls = g_ndp_heads.prev_cls < kClsCount ? g_ndp_heads.prev_cls : 0;
  ++c.heads[cls];
  if (!member_native) ++c.mem_x;
  if (p.chk) {
    const uint32_t from = cls == kClsAtlas ? kNcAtlas : kNcG;
    if (c.chk_cls[from]) --c.chk_cls[from];
    ++c.chk_cls[kNcHead];
  }
  if (p.ctl && g_ndp_nc && NcPick(g_ndp_nc_seen[kNcHead]++)) [[unlikely]] {
    p.src.native.d.flags |= kFlagHead | kFlagPlaced;
    p.src.native.d.af_window = command.nd_cmd.window_offset;
    p.src.native.d.af_q = 0;
    NdpControl(kNcHead, &p.src);
  }
}

// After NdAfWorkerWriteLean (and the lane hooks) for the expansion of the record NdpWorkerPre saw: the A-full stamp,
// then on check frames the W facet and the controls.
void Gta4NativeGraphicsSystem::NdpWorkerPost(const NativeCommand& e) {
  using namespace quest_ndp;
  NdpCur& cur = g_ndp_cur;
  // The target-set class side by side (its records the real writer made members), and the expansion's mark for the
  // recorder's check against NdClassifyDraw: every admitted G record's (an opener) and 1 of 8 others'. (The expansion
  // is the worker's own command until its retain.)
  if (g_ndp_oclg_run_on && cur.gt != kGtG) [[unlikely]] g_ndp_oclg_run_on = false;  // (S2: a run sample ends)
  if (cur.gt < kGtClsCount) [[unlikely]] {
    if (cur.gt == kGtG && e.nd_cmd.window_offset != UINT32_MAX && e.nd_cmd.record_k >= 1) ++g_ndp_gw0.tg_mem;
    if ((cur.admitted && cur.draw.cls == kClsG) || (++g_ndp_gt_mark_tick % kGtMarkEvery) == 0)
      const_cast<NativeCommand&>(e).quest_ndp_flags |= uint8_t(kCmdGChk | (cur.gt == kGtG ? kCmdGCls : 0u));
  }
  if (!cur.admitted) {
    // S2 (ndp_g.h GCensusW memfail): a refused record of the G phase that the real writer made a member
    if (cur.fail != kAdmOk && cur.g_phase && (g_ndp_cls_bits & kBitG) && e.nd_cmd.window_offset != UINT32_MAX &&
        e.nd_cmd.record_k >= 1) [[unlikely]]
      ++g_ndp_gw0.memfail[cur.fail < kAdmCount ? cur.fail : 0];
    return;
  }
  cur.admitted = false;
  Counts& c = g_ndp_c;
  NdpDraw& d = cur.draw;
  const bool placed = e.nd_cmd.window_offset != UINT32_MAX;
  const uint8_t cls = d.cls < kClsCount ? d.cls : 0;
  uint32_t stratum = cls == kClsAtlas ? kNcAtlas : kNcG;
  if (placed) {
    d.af_window = e.nd_cmd.window_offset;
    d.af_q = e.nd_cmd.record_k;  // (S2: u16, no clamp)
    d.flags |= kFlagPlaced;
    if (e.nd_cmd.record_k >= 1) {
      d.flags |= kFlagMember;
      ++c.members[cls];
      stratum = kNcMember;
    } else {
      d.flags |= kFlagHead;  // a chunk start: slot 0 of its own window
      ++c.heads[cls];
      stratum = kNcHead;
    }
  }
  g_ndp_heads.OnAdmitted(&e, placed, cls);
  if (cls == kClsG) [[unlikely]] {  // S2 (ndp_g.h GCensusAdmitted; counters only)
    const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(cur.lean);
    const NativeFixedFunctionState& fx = lean.fixed->state;
    const GroupKey key{lean.targets,
                       UsageKey(fx.color_write_mask, fx.depth_enable != 0, fx.stencil_enable != 0, cur.mat.color_out),
                       d.phase, d.phase_object};
    const uint32_t used = lean.material->used_texture_mask;
    const BindKey bind = BindKeyOf(used | ((d.flags & kFlagVsTex) ? 1u : 0u), uint64_t(lean.texset->id), used, d.tex_sig);
    const bool member = placed && e.nd_cmd.record_k >= 1;
    GCensusAdmitted(g_ndp_gw0, g_ndp_gprev, d, key, bind, lean.lighting, cur.asm_size, placed, member,
                    (d.flags & kFlagRing) && d.ring_serial == worker_ring_serial_,
                    uint32_t(xenos::PrimitiveType::kTriangleList));
    g_ndp_g_exp_member = member;
  }
  NdpPrev& p = g_ndp_prev;
  p.chk = false;
  p.ctl = false;
  if (!g_ndp_check) return;
  if (NdpCvNow() != g_ndp_cv) [[unlikely]] {
    ++c.reload_skip;  // a constant / hint cvar changed since the latch: the two sides read different values
    return;
  }
  // W facet: the native build against the expansion's facts.
  NdpCtlSrc& s = p.src;
  s.lean = cur.lean;
  s.mat = cur.mat;
  // the expansion's identity hashes the WORKER's declaration object (its pipeline snapshot); the material memo
  // holds the producer mirror's copy (equal content, gate 9), whose address never matches. The check side takes
  // the worker's object, as the C-1 view does (NdpDeclSide); the controls below read s.mat.
  s.decl_keep.reset();
  if (const NativeVertexDeclaration* wd = pipeline_state_.vertex_declaration_resource.get(); wd && s.mat.vs) {
    s.decl_keep = pipeline_state_.vertex_declaration_resource;
    s.mat.decl = wd;
    s.mat.ident = NdpIdentity(static_cast<const NativeShader*>(s.mat.vs), static_cast<const NativeShader*>(s.mat.ps),
                              wd, static_cast<const QuestLeanDraw*>(cur.lean)->material->strides);
  }
  s.native.d = d;
  s.native.f = NdpFactsBuild<QuestLeanDraw, NativeShader, NativeVertexDeclaration>(
      *static_cast<const QuestLeanDraw*>(cur.lean), s.mat, 0);
  s.exp = NdpFromExpansion(e);
  const uint32_t diff = Diff(s.native, s.exp);
  NdpLiteFactsOfRecord(cur.lean, &cur.mat, s.lr, 0);
  NdLiteFactsOf(e, s.lc);
  const uint32_t ldiff = LiteDiff(s.lr, s.lc);
  ++c.chk;
  ++c.chk_cls[stratum];
  ++c.lite_chk;
  p.chk = g_ndp_heads.prev_valid;
  for (uint32_t f = 0; f < kFCount; ++f)
    if (diff >> f & 1u) ++c.field_bad[f];
  for (uint32_t f = 0; f < kLCount; ++f)
    if (ldiff >> f & 1u) ++c.lite_bad[f];
  if (diff || ldiff) {
    ++c.bad;
    if (g_ndp_bad_logs < 16) {
      ++g_ndp_bad_logs;
      const NdpDraw& x = s.exp.d;
      NdpLog(fmt::format(
          "GTA4C c1-bad frame={} record={} cls={} fields={:#x} lite={:#x} vs_off={}/{} ps_off={}/{} serial={}/{} "
          "args={}/{}+{}/{} {}/{} rst={}/{} tex={:016X}/{:016X} req={:08X}/{:08X} ident={:016X}/{:016X} "
          "phase={}:{:08X}/{}:{:08X} (native/expansion)",
          d.lean_frame, d.record, kClsNames[cls], diff, ldiff, d.vs_off, x.vs_off, d.ps_off, x.ps_off, d.ring_serial,
          x.ring_serial, d.start, x.start, d.count, x.count, d.base_vertex, x.base_vertex, d.restart_index,
          x.restart_index, d.tex_sig, x.tex_sig, s.native.f.req, s.exp.f.req, s.native.f.ident, s.exp.f.ident,
          d.phase, d.phase_object, x.phase, x.phase_object));
    }
  }
  if (!g_ndp_nc || diff || ldiff) return;
  // Controls: 1 of 64 draws per stratum, only on a draw that compared equal. An unplaced draw may still become a head
  // (counted then, from a copy of its record: the arena record is only valid while it is current).
  if (g_ndp_heads.prev_valid) [[unlikely]] {
    static QuestLeanDraw g_ndp_prev_lean;  // render worker only
    std::memcpy(&g_ndp_prev_lean, cur.lean, sizeof(g_ndp_prev_lean));
    s.lean = &g_ndp_prev_lean;
    p.ctl = true;
  }
  if (NcPick(g_ndp_nc_seen[stratum]++)) NdpControl(stratum, &s);
}

// S2 pixels: a retained clear / resolve / depth handoff ends a run sample (the recorder's V would refuse a span holding
// one: `span`). Only while a run sample is open (16384 with 2048 / 4096 and gta4_quest_c_oclg_run 1).
void Gta4NativeGraphicsSystem::NdpGOclRunBreak() { g_ndp_oclg_run_on = false; }

// An old-path draw (the native share's denominator).
void Gta4NativeGraphicsSystem::NdpWorkerOldDraw(const NativeCommand& command) {
  if (g_ndp_gt_on) [[unlikely]] NdpGTgtCommand(command);  // S2b (the classifier's state in assembly order)
  g_ndp_oclg_run_on = false;  // (S2: an old-path draw ends a run sample)
  if (command.type == CommandType::kDrawIndexedPrimitive) ++g_ndp_c.old[0];
  else if (command.type == CommandType::kDrawPrimitive) ++g_ndp_c.old[1];
  else if (command.type == CommandType::kDrawPrimitiveUp) ++g_ndp_c.old[2];
}

// A worker Present (after the records it carries): the frame's tally, the GTA4C line every ~5 s, the latch for the
// next assembly frame. While off, one cvar read.
void Gta4NativeGraphicsSystem::NdpWorkerPresent() {
  using namespace quest_ndp;
  const uint32_t cv = REXCVAR_GET(gta4_quest_c) & kBitsKnown;
  const uint32_t next = cv ? (cv | kBitShadow) : 0u;
  if (!g_ndp_w && !next) [[likely]] return;
  const uint64_t now = QcpuNowNs();
  const uint32_t next_nc = (next & kBitNc) ? (REXCVAR_GET(gta4_quest_c_nc) & kNcMaskAll) : 0u;
  if (g_ndp_w) {
    ++g_ndp_c.frames;
    if (g_ndp_check) ++g_ndp_c.chk_frames;
    if (g_ndp_cls_bits & kBitG) ++g_ndp_gw0.frames;  // S2 (the G census)
    // C-1 LIVE: the frame this Present closes, by its latch result (a TextureLock may have ended it early).
    if (g_ndp_live_reason < kLfCount) {
      ++g_ndp_lw.frames;
      ++g_ndp_lw.fb[g_ndp_live_reason];
      if (g_ndp_live_reason == kLfLive && g_ndp_live_tex) ++g_ndp_lw.tex_frames;  // C-1 T1
    }
    if (g_ndp_live_g_reason < kGfCount) [[unlikely]] {  // The G latch of the frame this Present closes
      ++g_ndp_gw.frames;
      ++g_ndp_gw.fb[g_ndp_live_g_reason];
      if (g_ndp_live_g_reason == kGfLive && !(g_ndp_c_g & 1u)) ++g_ndp_gw.cg_off;
    }
    const bool flush = !next || next != g_ndp_w || g_ndp_nc != next_nc;
    if (flush || now - g_ndp_window_t0 >= kNdpWindowNs) {
      g_ndp_c.nc_mask = g_ndp_nc;
      NdpLog(Line(g_ndp_c, g_ndp_w, g_ndp_period, g_ndp_lane2));
      if (g_ndp_w & kBitLive) NdpLog(LiveWLine(g_ndp_lw, g_ndp_w));
      if (LiveTexOn(g_ndp_w)) NdpLog(LiveTexWLine(g_ndp_lw, g_ndp_w));  // C-1 T1 (a separate line: c1live-w is golden)
      // (a separate line: the c1 line's golden format is parsed by run_validate / c_summary)
      if (g_ndp_c.frames)
        NdpLog(fmt::format("c1-cls frames={} ps_pf={:.1f} ps_tex_pf={:.1f}", g_ndp_c.frames,
                           double(g_ndp_c.cls_ps) / double(g_ndp_c.frames),
                           double(g_ndp_c.cls_ps_tex) / double(g_ndp_c.frames)));
      // The G census and the live G window (their own c1g line: the c1 / c1live-w formats are golden)
      g_ndp_gw0.memo_hit = g_ndp_gt_memo.hit;  // (S2b: the classifier's memo over the window)
      g_ndp_gw0.memo_miss = g_ndp_gt_memo.miss;
      g_ndp_gt_memo.hit = g_ndp_gt_memo.miss = 0;
      if (g_ndp_gw0.frames || g_ndp_gw.frames) NdpLog(GLineW(g_ndp_gw0, g_ndp_gw, g_ndp_w, g_ndp_c_g));
      // RC-0: the worker's rc latch, the solo census and the head openers' link items  //
      if (LiveGOn(g_ndp_w) && g_ndp_rcw.latch.frames) NdpLog(RcGLineW(g_ndp_rcw, g_ndp_w, g_ndp_c_g));
      g_ndp_rcw = RcW{};
      // The O-CL-G samples and G checks (their own line), while 16384 is latched with an oracle / check / neg
      if (LiveGOn(g_ndp_w) && g_ndp_gocl.frames && ((g_ndp_w & (kBitLiveOracle | kBitLiveNeg)) || g_ndp_g_check))
          [[unlikely]]
        NdpLog(GOclLineW(g_ndp_gocl, g_ndp_w, g_ndp_ocl_nc_w, g_ndp_oclg_alt, g_ndp_oclg_run, g_ndp_ocl_cls,
                         g_ndp_g_check, g_ndp_g_check_neg));
      g_ndp_gocl = GOclW{};
      g_ndp_gw0 = GCensusW{};
      g_ndp_gw = LiveGW{};
      g_ndp_c = Counts{};
      g_ndp_lw = LiveW{};
      g_ndp_window_t0 = now;
    }
  } else {
    g_ndp_window_t0 = now;
    g_ndp_c = Counts{};
    g_ndp_rcw = RcW{};
    g_ndp_gw0 = GCensusW{};
    g_ndp_gw = LiveGW{};
    g_ndp_lw = LiveW{};
    g_ndp_frame = 0;
    g_ndp_nc_seen.fill(0);
  }
  g_ndp_cur.admitted = false;
  g_ndp_gprev = GPrev{};  // A run never spans a Present
  g_ndp_heads.Reset();  // a head never spans a Present (the writer's ring serial moves)
  g_ndp_group = Group{};  // a group never spans a Present (the frame's native list is handed off with it)
  // Nor does a G group, its opener's pending state or a decision
  g_ndp_group_g = g_ndp_pend_g = false;
  g_ndp_group_lite = SIZE_MAX;
  g_ndp_glast.valid = false;
  g_ndp_gdec.valid = false;
  g_ndp_live_g = false;
  g_ndp_live_g_reason = kGfCount;
  // (RC-0: no rc bit or pending peek spans a Present: the next G latch sets the bits again)
  g_ndp_c_rc = 0;
  if (std::exchange(g_ndp_rc_peek.valid, false)) [[unlikely]] ++g_ndp_rcw.peek_nochk;
  g_ndp_w = next;
  ndp_af_tap_ = next != 0;
  g_ndp_live = 0;
  g_ndp_live_tex = false;
  g_ndp_live_reason = kLfCount;
  g_ndp_mirror_left = 0;
  // No G sample, run or check spans a Present
  g_ndp_mirror_left_g = 0;
  g_ndp_pend_mirror_g = g_ndp_oclg_run_on = false;
  g_ndp_oclg_run_left = 0;
  g_ndp_gchk = false;
  g_ndp_oclg_skip_left = 0;
  g_ndp_oclg_nat_pend = false;
  g_ndp_oclg_keep = g_ndp_oclg_join_bias = g_ndp_oclg_join_pend = g_ndp_oclg_reach_pend = false;
  g_ndp_pend_oclg = {};
  g_ndp_g_openers_prev = std::exchange(g_ndp_g_openers_frame, 0u);
  if (!next) {
    g_ndp_check = false;
    g_ndp_nc = 0;
    g_ndp_gt_on = false;
    return;
  }
  g_ndp_cls_bits = ClassBitsOf(next);
  // The target-set classifier runs on frames that admit the G class under LiveGOn, or on a census value without 16384
  // only with gta4_quest_c_gt_census; its sets start anew per assembly frame, as NdLatch resets the recorder's per
  // recorded frame
  g_ndp_gt_on = (g_ndp_cls_bits & kBitG) != 0 && (LiveGOn(next) || REXCVAR_GET(gta4_quest_c_gt_census));
  g_ndp_gt.Reset();
  g_ndp_gt_memo.NextGen();
  g_ndp_period = CheckPeriod(REXCVAR_GET(gta4_quest_c_n));
  ++g_ndp_frame;
  g_ndp_check = (next & (kBitOracle | kBitNc)) && CheckFrame(g_ndp_frame, g_ndp_period);
  g_ndp_nc = next_nc;
  g_ndp_cv = NdpCvNow();
  // The worker-visible frame modes (item 9: refused at the latch): lean stats mode, E4, P5, F1.
  g_ndp_frame_ok = pipelined_recording_ && !quest_lean_worker_mode_ && REXCVAR_GET(gta4_quest_e4) == 0 &&
                   REXCVAR_GET(gta4_quest_p5) == 0 && REXCVAR_GET(gta4_quest_m46) == 0;
  g_ndp_lane2 = (g_lane_w & quest_lane::kBitLifetime) != 0;
  // C-1 LIVE: the next assembly frame's latch (every precondition the worker can see; LiveFrame).
  if (next & kBitLive) {
    g_ndp_live_reason = NdpLiveFrameReason();
    if (g_ndp_live_reason == kLfLive) {
      g_ndp_live = next;
      // C-1 T1: textured casters get binding sources (bit 8192); not under the hot-cache validation, whose protection
      // check rebuilds the expected set from the frame's commands only (a native's texset would look unprotected)
      g_ndp_live_tex = LiveTexOn(next) && !REXCVAR_GET(gta4_validate_native_hot_caches);
      if (g_ndp_live_tex) [[unlikely]] g_ndp_ocl_parity.FrameBegin();
      const uint32_t period = g_ndp_period ? g_ndp_period : 1u;
      if ((next & kBitLiveOracle) && (++g_ndp_live_n % period) == 0) g_ndp_mirror_armed = true;
      if (!(next & kBitLiveOracle)) g_ndp_mirror_armed = false;
      // (S2: under LiveGOn gta4_quest_c_ocl_cls may give the armed frame's sample to the G budget only; every value
      // without 16384 takes the atlas budget exactly as before)
      g_ndp_ocl_cls = LiveGOn(next) ? REXCVAR_GET(gta4_quest_c_ocl_cls) : 0u;
      g_ndp_mirror_left = g_ndp_mirror_armed && OclClsAtlas(g_ndp_ocl_cls, next) ? 2u : 0u;
      // S2 (bit 16384 with 1024 | 8192): the G latch -- a separate GFrame result (a G refusal leaves the atlas
      // live), and gta4_quest_c_g bit 1 (the G natives at all).
      if (LiveGOn(next)) [[unlikely]] {
        g_ndp_c_g = REXCVAR_GET(gta4_quest_c_g);
        g_ndp_live_g_reason = NdpLiveGFrameReason();
        g_ndp_live_g = g_ndp_live_g_reason == kGfLive && (g_ndp_c_g & 1u);
        // RC: the worker latch of gta4_quest_c_rc, next to the G latch -- its bits (32 / 64 / 128 / 256) minus the
        // ignored ones (RcIgnoredW: unbuilt, or 64 / 128 without 32); M1 at the worker's view for the PROBE census'
        // kGsMode (the recorder's nd_r3_m1_ latches from the same cvars: a superset, never fewer refusals)
        {
          const uint32_t rc = REXCVAR_GET(gta4_quest_c_rc) & kRcWrkBits;
          const uint32_t rc_ign = RcIgnoredW(rc);
          g_ndp_c_rc = rc & ~rc_ign;
          g_ndp_rcw.latch.Note(rc, rc_ign);
          if (g_ndp_live_g) ++g_ndp_rcw.g_live;
          if (g_ndp_c_rc & (kRcProbe | kRcSoloList | kRcSoloLone)) [[unlikely]]
            g_ndp_rc_m1_w = (REXCVAR_GET(gta4_quest_nd_loads) & kNdR3LoadM1) || REXCVAR_GET(gta4_quest_nd_r3_dryrun);
          // RC-GO1 W6: the slow-shape guard of the recorder's last window (solos only; kShpNone otherwise)
          g_ndp_rc_shape_w = (g_ndp_c_rc & (kRcSoloList | kRcSoloLone))
                                 ? g_ndp_rc_shape.load(std::memory_order_relaxed)
                                 : uint8_t(kShpNone);
          g_ndp_rcw.shape = g_ndp_rc_shape_w;
        }
        // S2: the G sample budget (its own: an atlas group earlier in the frame never uses it up), the arm, the run
        // sample, the G check frame and the controls
        g_ndp_oclg_alt = REXCVAR_GET(gta4_quest_c_oclg_alt);
        g_ndp_oclg_run = REXCVAR_GET(gta4_quest_c_oclg_run);
        g_ndp_g_check = REXCVAR_GET(gta4_quest_c_g_check);
        g_ndp_g_check_neg = REXCVAR_GET(gta4_quest_c_g_check_neg);
        g_ndp_ocl_nc_w = OclNcEffectiveRc(REXCVAR_GET(gta4_quest_c_ocl_nc), next, 0u, REXCVAR_GET(gta4_quest_c_rc));  // [rc~] g_ndp_ocl_nc_w = OclNcEffective(REXCVAR_GET(gta4_quest_c_ocl_nc), next, 0u);
        if (g_ndp_live_g) {
          ++g_ndp_gocl.frames;
          g_ndp_gchk = GCheckFrame(++g_ndp_g_live_n, g_ndp_g_check);
          if (g_ndp_gchk) ++g_ndp_gocl.chk_frames;
          g_ndp_mirror_left_g = g_ndp_mirror_armed && OclClsG(g_ndp_ocl_cls, next) ? kOclGBudget : 0u;
          if (g_ndp_mirror_left_g) {
            ++g_ndp_gocl.armed;
            // the sample spread: pass over a rotating share of the previous frame's G openers first
            g_ndp_oclg_skip_left = GOclSkip(g_ndp_oclg_armed_n++, g_ndp_g_openers_prev);
            // a walk-sample config keeps the samples' links; every 2nd such armed frame the join bias
            g_ndp_oclg_keep = GOclKeepLink(REXCVAR_GET(gta4_quest_c_oclg_walk), next, g_ndp_c_g);
            g_ndp_oclg_join_bias = GOclJoinBias(g_ndp_oclg_keep, g_ndp_oclg_armed_n - 1);
          }
        }
      }
    }
  }
}

// Why a live frame's G records are assembled the old way (GFrame; the atlas stays live). Each reason is a mode whose
// per-command hooks or planners the G natives would miss (scanner table section 3): T1 off (no binding holders), the
// O-G oracle, the E9 probe, R4's dry run, an NFG ceiling arm (the previous recorded frame's latch), O-R bytes frames,
// the lane M2-0 census, the NdCmdLite self-check / no lite read bit, and anything but the A-full live family.
uint8_t Gta4NativeGraphicsSystem::NdpLiveGFrameReason() const {
  using namespace quest_ndp;
  if (!g_ndp_live_tex) return kGfTex;
  if (REXCVAR_GET(gta4_quest_nd_og_oracle)) return kGfOg;
  if (REXCVAR_GET(gta4_quest_nd_run_probe)) return kGfE9;
  if (REXCVAR_GET(gta4_quest_nd_ps41) & kNdR4Dry) return kGfR4dry;
  if (g_ndp_r_nfg.load(std::memory_order_relaxed)) return kGfNfg;
  if (REXCVAR_GET(gta4_quest_nd_runs_or) || !(g_nd_af_lean_w.load(std::memory_order_relaxed) & kNdAfLeanOr))
    return kGfOr;
  if (g_lane_w & quest_lane::kBitCensus) return kGfM20;
  // (the NdCmdLite self-check and its builders are not carrier-aware before S2 -- every G carrier record would be
  // bad=rec and distrust lite for 150 frames --, and without the read bit the plans run the old builders, which do not
  // see the natives: G stays the old way; the recorder's other fallbacks are counted c1g lite_fb)
  if (REXCVAR_GET(gta4_quest_nd_lite_check) || !(REXCVAR_GET(gta4_quest_nd_lite) & kNdLiteRead)) return kGfLite;
  if (REXCVAR_GET(gta4_quest_nd_runs) < 2) return kGfRuns;
  return kGfLive;
}

// ---------------------------------------------------------------- C-1 LIVE: worker --
// Why a frame with bit 1024 is assembled the old way (quest_ndp::LiveFrame), from what the worker can see at its
// Present: the shadow's frame modes, the lifetime protocol, and every mode with a per-draw hook on the atlas casters'
// expansions or commands that the native draws would miss.
uint8_t Gta4NativeGraphicsSystem::NdpLiveFrameReason() const {
  using namespace quest_ndp;
  if (!pipelined_recording_) return kLfPipe;
  if (!g_ndp_frame_ok) return kLfMode;
  // Exactly bit 2 latched by the worker, and bit 2 in the cvar the producer latches next: the producer keeps the
  // arena slot and the interns until the recorder has read the frame (lane_lifetime.inc LaneLeanDone).
  if (g_lane_w != quest_lane::kBitLifetime || g_lane_w_rec ||
      (REXCVAR_GET(gta4_quest_lane) & quest_lane::kBitLifetime) == 0)
    return kLfLane;
  if (REXCVAR_GET(gta4_quest_lean_audit)) return kLfAudit;
  if (c1w_on_ || c1w_carry_.pending || c1_worker_on_ || REXCVAR_GET(gta4_quest_cull_sh) >= 2 ||
      REXCVAR_GET(gta4_quest_cull_sh_lite))
    return kLfC1;
  if (REXCVAR_GET(gta4_native_shadow_min_indices) || REXCVAR_GET(gta4_quest_shadow_held) ||
      REXCVAR_GET(gta4_quest_shadow_census) || REXCVAR_GET(gta4_quest_sh_oracle) ||
      REXCVAR_GET(gta4_quest_m28_title_shskip) || REXCVAR_GET(gta4_quest_sh_sort) ||
      REXCVAR_GET(gta4_quest_sh_scissor_probe) || REXCVAR_GET(gta4_quest_sh_rec_time))
    return kLfShadow;
  if (g_quest_debug_draw.drop_active || g_quest_debug_draw.index_cap ||
      REXCVAR_GET(gta4_native_debug_gpu_attribution) ||
      (REXCVAR_GET(gta4_quest_r113) & quest_r113::kR8SharedMemo) || REXCVAR_GET(gta4_quest_nd_bda_live))
    return kLfDebug;
  if (!g_ndp_cv.hash || !g_ndp_cv.ring || !g_ndp_cv.partial) return kLfRing;
  return kLfLive;
}

// The span loop, after NdpWorkerPre admitted the record (live frame): the live gates, then the group decision.
uint32_t Gta4NativeGraphicsSystem::NdpLiveDecide(const NativeCommand& span_carrier, uint32_t index) {
  using namespace quest_ndp;
  (void)span_carrier;
  (void)index;
  NdpCur& cur = g_ndp_cur;
  // A G record of a G-live frame takes the G decision (else, as before, the old path)
  if (cur.draw.cls == kClsG && g_ndp_live_g) [[unlikely]] return NdpLiveDecideG();
  if (cur.draw.cls != kClsAtlas) return kNdpLiveNone;
  g_ndp_live_t0 = (g_ndp_live_tick++ & 63u) == 0 ? QcpuNowNs() : 0;
  const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(cur.lean);
  LiveRecFacts f;
  f.flags = cur.draw.flags;
  f.used_texture_mask = lean.material->used_texture_mask | lean.material->vertex_texture_mask;
  f.vs_tex = (cur.mat.flags & quest_lane::kMatVsTex) != 0;
  // the worker's object (what the view will carry) exists and has the material's content. Gate 9 (xcheck) already
  // proved the content equal; an object-identity test here refused every record on the device (the producer's mirror
  // owns separate objects), so C-1 never drew.
  {
    const NativeVertexDeclaration* w = pipeline_state_.vertex_declaration_resource.get();
    const NativeVertexDeclaration* p = lean.material->declaration_resource.get();
    f.decl_same = w && p && w->content_hash == p->content_hash && w->maximum_stream == p->maximum_stream &&
                  w->handle == p->handle;
  }
  f.point_list = ConvertPrimitiveTopology(lean.args[0]) == VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
  f.tex_ok = g_ndp_live_tex;  // C-1 T1: bit 8192 latched with 1024
  const LiveGate gate = LiveGateOf(f);
  if (gate != kLgOk) {
    ++g_ndp_lw.gate[gate];
    g_ndp_live_t0 = 0;
    return kNdpLiveNone;
  }
  // C-1 T1: a textured caster's view takes its binding source's results (quest/ndp/ndp_bind.inc), never the opener's
  // blindly; its texset's resources go through the retain protection (NdpLiveRetainLite).
  if (f.used_texture_mask || f.vs_tex || (f.flags & kFlagVsTex)) cur.draw.flags |= kFlagTexBind;
  const NativeFixedFunctionState& fx = lean.fixed->state;
  // (the PS colour outputs: 0 for a VS-only material, whose key is unchanged; C-1 T1 open question 6)
  const GroupKey key{lean.targets,
                     UsageKey(fx.color_write_mask, fx.depth_enable != 0, fx.stencil_enable != 0, cur.mat.color_out),
                     cur.draw.phase, cur.draw.phase_object};
  // (S2: an atlas record never joins a G group -- their keys differ anyway: shadow vs G-buffer targets)
  switch (g_ndp_group_g ? kJoinOpen : Decide(g_ndp_group, key, assembly_frame_.size())) {
    case kJoinOpen:
      g_ndp_pend_key = key;
      g_ndp_pend_g = false;
      g_ndp_live_t0 = 0;  // (the opener's cost is the expansion's: exp_ns)
      return kNdpLiveOpener;
    case kJoinFirst:
      if (g_ndp_group.mirror) {
        g_ndp_pend_draw = cur.draw;
        g_ndp_pend_decl = pipeline_state_.vertex_declaration_resource;
      }
      return g_ndp_group.mirror ? kNdpLiveFirstMirror : kNdpLiveFirst;
    default:
      if (g_ndp_group.mirror) {
        g_ndp_pend_draw = cur.draw;
        g_ndp_pend_decl = pipeline_state_.vertex_declaration_resource;
      }
      return g_ndp_group.mirror ? kNdpLiveMirror : kNdpLiveNative;
  }
}

// ---------------------------------------------------------------- RC-0: the worker's PROBE census --
// (gta4_quest_c_rc bit 256 at the worker latch.) Counted on c1g-rc side=w; nothing here moves the writer, the group or
// the record chain: the peek runs on copies (the cursor, the masks' chain, find-only list / material / class lookups
// whose hit counters are restored). Its only side effects are cache warm-ups the next record's own admission would make
// (LaneRecordFill's core-facts memo).
static_assert(quest_ndp::kRcLinkTarget == kNdLinkTarget && quest_ndp::kRcLinkCore == kNdLinkCore &&
                  quest_ndp::kRcLinkFamily == kNdLinkFamily && quest_ndp::kRcLinkMask == kNdLinkMask &&
                  quest_ndp::kRcLinkVs == kNdLinkVs && quest_ndp::kRcLinkPs == kNdLinkPs,
              "ndp_rc.h HFailOf maps nd_masks.inc's NdLinkFail values");
// W4: the role key of a record from its record-made NdCmdLite facts (quest_ndp::GRoleKey lists the fields and readers).
inline quest_ndp::GRoleKey NdpRcRoleOf(const NdLiteFacts& f) {
  quest_ndp::GRoleKey k;
  k.ps = f.ps;
  k.vs = f.vs;
  k.write_mask = f.write_mask;
  k.tex_mask = f.tex_mask;
  k.blend0 = f.blend0;
  k.prim_type = f.prim_type;
  k.type = f.type;
  k.bits = f.bits;
  k.kind = uint8_t(f.kind);
  k.color_used = f.color_used;
  k.depth_used = f.depth_used;
  return k;
}
// W2 peek check: at the real decision of the record after a head opener whose peek decided, with prev = that opener
// valid: a real link the peek denied is solo_peek_bad (must-zero: a solo admitted on that peek would lose a merge); a
// peeked link that did not happen is peek_over (a refused solo: performance only). Another record, or prev not valid
// (the writer dropped the opener as its previous draw), is peek_nochk.
inline void NdpRcPeekCheck(bool prev_valid, bool link) {
  using namespace quest_ndp;
  NdpRcPeekPend& p = g_ndp_rc_peek;
  p.valid = false;
  const NdpDraw& d = g_ndp_cur.draw;
  RcW& w = g_ndp_rcw;
  const uint8_t c =
      PeekCheckOf(d.slot == p.slot && d.lean_frame == p.frame && d.record == p.record, prev_valid, link, p.links);
  if (c == kPcNoChk) {
    ++w.peek_nochk;
    return;
  }
  ++w.peek_chk;
  if (c == kPcBad) ++w.solo_peek_bad;
  else if (c == kPcOver) ++w.peek_over;
}

// W2: record N + 1 of the opener's span (NdpWorkerPre's gates 2-4 and the build; for a head also gate 5's class and the
// real writer's decision on copies with prev = N, prev_valid true; lists looked up without insert). Out: NdpRcNext.
void Gta4NativeGraphicsSystem::NdpRcPeekNext(bool head, void* out) {
  using namespace quest_ndp;
  NdpRcNext& o = *static_cast<NdpRcNext*>(out);
  o = NdpRcNext{};
  const NdpCur& cur = g_ndp_cur;
  const uint32_t r1 = cur.draw.record + 1;
  if (r1 >= g_ndp_rc_span_end || r1 >= kQuestLeanArenaDraws || cur.draw.slot >= kQuestLeanArenaSlots) {
    o.unk = kPkSpan;
    return;
  }
  QuestLeanArena& arena = QuestLeanArenas()[cur.draw.slot];
  if (!arena.draws || arena.frame != cur.draw.lean_frame) {
    o.unk = kPkSpan;
    return;
  }
  const QuestLeanDraw& x = arena.draws[r1];
  if (x.type != uint8_t(CommandType::kDrawIndexedPrimitive)) {
    o.unk = kPkDip;
    return;
  }
  // gates 2 / 3 (NdpWorkerPre)
  if ((x.info & (kQuestLeanInfoAudited | kQuestLeanInfoCompareRefs | kQuestLeanInfoTransient)) || !x.streams ||
      x.streams->volatile_set || arena.topt_on || !(x.info & kQuestLeanInfoRingConstants) ||
      !worker_constant_ring_.mapping || !x.targets || !x.fixed || !x.material || !x.texset || !x.lighting ||
      !x.material->id) {
    o.unk = kPkRec;
    return;
  }
  // gate 4: the material from the admission's memo, find-only (its hit / miss counters are the c1 line's: restored)
  const uint32_t gen = shader_registry_generation_.load(std::memory_order_relaxed);
  const uint64_t mat_hits = g_ndp_mat_memo.hits, mat_misses = g_ndp_mat_memo.misses;
  const NdpMat* const m = g_ndp_mat_memo.Find(quest_lane::LaneMatKey{x.material->id, gen, 0});
  g_ndp_mat_memo.hits = mat_hits;
  g_ndp_mat_memo.misses = mat_misses;
  constexpr uint32_t kMatOut = quest_lane::kMatPlanRole | quest_lane::kMatWater | quest_lane::kMatTemporal |
                               quest_lane::kMatLightRole | quest_lane::kMatPs41 | quest_lane::kMatLaContrib;
  if (!m || (m->flags & (kMatOut | quest_lane::kMatVsOnly))) {
    o.unk = kPkMat;
    return;
  }
  o.d = NdpBuild(&x, m, cur.draw.lean_frame, r1, cur.draw.slot, kClsG, 0);
  o.lighting = x.lighting;
  o.built = true;
  if (!head) return;
  // gate 5: the target-set class on a COPY of the frame's sets (they hold N already), find-only memos
  uint8_t cls = kGtClsCount;
  {
    const GTgtMatMemo::E& me = g_ndp_gt_mat.e[GTgtMatMemo::Slot(x.material->id)];
    if (g_ndp_gt_on && me.valid && me.id == x.material->id && me.gen == gen) {
      const GTgtMemo::E& te = g_ndp_gt_memo.e[GTgtMemo::Slot(x.targets, x.fixed, me.color_out)];
      if (te.gen == g_ndp_gt_memo.gen && te.targets == x.targets && te.fixed == x.fixed &&
          te.color_out == me.color_out && !te.v.reject) {
        GTgtIn t = te.v;
        t.ps41 = (me.gt & kNdpGtPs41) != 0;
        t.lighting = (me.gt & kNdpGtLighting) != 0;
        const uint8_t role = NdpGtRoleClass(x.lighting->lighting.role);
        t.light = role != kGtClsCount;
        GTgtSets sets = g_ndp_gt;
        cls = GTgtClassify(sets, t, t.light ? role : uint8_t(kGtLight));
      }
    }
  }
  if (cls != kGtG) {
    o.unk = kPkCls;
    return;
  }
  if (!nd_af_worker_) {
    o.unk = kPkWriter;
    return;
  }
  // the record-made facts of N + 1 with the masks' chain as it will be after N's expansion (record + 1 follows)
  LaneCur c1;
  uint64_t masks_next = 0;
  if (quest_lean_worker_) {
    masks_next = quest_lean_worker_->nd_masks_next;
    quest_lean_worker_->nd_masks_next = uint64_t(cur.draw.lean_frame) << 32 | r1;
  }
  const bool filled = LaneRecordFill(&x, cur.draw.lean_frame, r1, cur.draw.slot, m->vs, m->ps, m->decl_hash, &c1);
  if (quest_lean_worker_) quest_lean_worker_->nd_masks_next = masks_next;
  if (!filled) {
    o.unk = kPkFill;
    return;
  }
  // the decision with prev = N (the writer-prev N's expansion's write sets: its facts and list), on a copy of the cursor
  const NdpGDec& gd = g_ndp_gdec;
  NdAfWorkerState& w = *nd_af_worker_;
  LaneRecIn in;
  in.cur = &c1;
  in.lists = &w.lists;
  in.memo = gd.in.out.list;
  in.memo_key = gd.in.out.list_key;
  in.cursor = &w.win;
  in.serial = worker_ring_serial_;
  in.prev = &gd.in.out.facts;
  in.prev_valid = true;
  in.prev_list = gd.in.out.list;
  in.find_only = true;
  LaneRecordDecision(&in);
  if (in.list_absent) {
    o.unk = kPkList;
    return;
  }
  o.known = true;
  o.links = in.out.link;
}

// A0 + W1: one G opener (NdpLiveDecideG's refusal branch, before anything of the opener moves) -- its role key (the
// group's, if it opens one), and under PROBE the census: hfail, the peek (head) / the next record (list), GSoloOf dry.
// RC-GO1 (W1 / W2; bits 64 / 128): the real decision on the same inputs (GSoloDecide: its bit, the check-frame
// refusal, the slow-shape guard); true = admitted, the record becomes a native of the open G group (NdpRcSoloAdmit).
// The peek is taken once for both. Its check is armed only where N stays an expanded
// opener: every dry-census head under PROBE that was not admitted, and the deliberate check-frame refusals.
bool Gta4NativeGraphicsSystem::NdpRcOpener(bool cur_ok, uint8_t join, bool serial_ok, bool merge_prev, uint8_t why,
                                           const void* lean_draw) {
  using namespace quest_ndp;
  RcW& w = g_ndp_rcw;
  const NdpCur& cur = g_ndp_cur;
  const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(lean_draw);
  const bool probe = (g_ndp_c_rc & kRcProbe) != 0;
  const bool solo_on = (g_ndp_c_rc & (kRcSoloList | kRcSoloLone)) != 0;
  NdLiteFacts lf;
  NdpLiteFactsOfRecord(&lean, &cur.mat, lf, 0);
  const GRoleKey role = NdpRcRoleOf(lf);
  const bool role_eq = g_ndp_group_g && g_ndp_rc_group_role_ok && role == g_ndp_rc_group_role;
  g_ndp_rc_role_pend = role;
  g_ndp_rc_role_pend_ok = true;
  if (g_ndp_rc_peek.valid) [[unlikely]] {  // (a head opener's peek no real decision consumed: N + 1 never got there)
    g_ndp_rc_peek.valid = false;
    ++w.peek_nochk;
  }
  if (probe) ++w.dry_n;
  if (why != kLgGHead && why != kLgGList) {
    if (probe) ++w.solo_dry[kGsWhy];
    if (solo_on) ++w.solo_why[kGsWhy];
    return false;
  }
  const NdpGDec& gd = g_ndp_gdec;
  if (probe) {
    // A0 hfail: LaneRecordLinkList's order, then NdRunLinkFail on the neutralised facts (its first failing item)
    const bool list_same = gd.in.prev_list == gd.in.out.list;
    uint8_t link_fail = 0;
    if (cur_ok && gd.in.prev_valid && list_same && gd.in.prev) {
      NdDrawFacts a = *gd.in.prev, b = gd.in.out.facts;
      a.isolated = b.isolated = false;
      a.page = b.page = 0;
      a.shared_rest = b.shared_rest = 1;
      link_fail = NdRunLinkFail(a, b, kNdKeyAfullX);
    }
    ++w.hfail[HFailOf(cur_ok, gd.in.prev_valid, list_same, link_fail)];
  }
  const bool head = why == kLgGHead;
  const bool bit = (g_ndp_c_rc & (head ? kRcSoloLone : kRcSoloList)) != 0;
  if (!probe && !bit) {  // (solos on, but not this kind's bit: no peek needed)
    ++w.solo_why[kGsBit];
    return false;
  }
  // W2: the next record (1 of 64 timed: peek_ns)
  const uint64_t t0 = head && (g_ndp_rc_peek_tick++ & 63u) == 0 ? QcpuNowNs() : 0;
  NdpRcNext nx;
  NdpRcPeekNext(head, &nx);
  if (t0) [[unlikely]] {
    w.peek_ns += QcpuNowNs() - t0;
    ++w.peek_timed;
  }
  if (head) {
    ++w.peek_n;
    if (nx.known) {
      ++w.peek_known;
      if (nx.links) ++w.peek_links;
    } else if (nx.unk < kPkCount) {
      ++w.peek_unk[nx.unk];
    }
  }
  // W1: the dry census passes the bits (it asks what 64 / 128 would admit); kGsCheck / kGsShape are the real decision's
  GSoloIn si;
  si.why = why;
  si.bits_ok = true;
  si.join = Join(join);
  si.serial_ok = serial_ok;
  si.merge_prev = merge_prev;
  si.m1 = g_ndp_rc_m1_w;
  si.depth_write = lean.fixed->state.depth_enable && lean.fixed->state.depth_write_enable;
  si.peek_known = nx.known;
  si.peek_links = nx.links;
  // SDC SR1 step 2b step 4 (the native head): a head the next record links to is no refusal -- it is written as
  // slot 0 of its own window with the writer's protocol, so its members follow as natives (SdcHeadWrite)
  const bool sdc_head = head && nx.known && nx.links && cur_ok && g_ndp_gdec_fresh &&
                        (quest_xr::SdcItemBits() & quest_sdc_memo::kModeHead) &&
                        (!g_ndp_group.mirror || (REXCVAR_GET(gta4_quest_sdc_ocl) & 1u));
  if (sdc_head) [[unlikely]] si.peek_links = false;
  // (N + 1 unknown: refused as a possible merge -- conservative; a list opener's N + 1 needs only its build)
  si.merge_next = !nx.built || (nx.lighting == lean.lighting &&
                                CanMerge(cur.draw, cur.draw.start + cur.draw.count, cur.draw.count, 1, nx.d,
                                         uint32_t(xenos::PrimitiveType::kTriangleList)));
  si.role_eq = role_eq;
  // SDC SR1 step 2b (role split): another role inside an open, unsampled G group is no refusal -- the solo opens a
  // new carrier of the group (NdpRcSoloAdmit), with its own facts as the carrier's NdCmdLite record
  const bool sdc_split = !role_eq && g_ndp_group_g && g_ndp_rc_group_role_ok &&
                         Join(join) != kJoinOpen && (quest_xr::SdcItemBits() & quest_sdc_memo::kModeRoleSplit) &&
                         (!g_ndp_group.mirror || (REXCVAR_GET(gta4_quest_sdc_ocl) & 2u));
  if (sdc_split) [[unlikely]] si.role_eq = true;
  si.mirror_walk = g_ndp_oclg_keep && g_ndp_group_g && g_ndp_group.mirror;
  if (probe) ++w.solo_dry[GSoloOf(si)];
  GSoloReal real;
  if (solo_on) {
    si.bits_ok = bit;
    real = GSoloDecide(si, g_ndp_gchk && (g_ndp_c_rc & kRcSoloLone), g_ndp_rc_chk_tick, g_ndp_rc_shape_w,
                       (cur.draw.flags & kFlagTexBind) != 0);
    ++w.solo_why[real.why];
  }
  if (real.why == kGsOk) {
    g_ndp_rc_solo_head = head;
    g_ndp_rc_role_pend_ok = false;  // (no opener is retained: the group keeps its opener's role)
    g_sdc_head_pend = sdc_head;
    g_sdc_split_pend = sdc_split;
    if (sdc_split) [[unlikely]] {  // (the group's role is this solo's from here on: its new carrier stands for it)
      g_sdc_split_lf = lf;
      g_ndp_rc_group_role = role;
      g_sdc_split_n.fetch_add(1, std::memory_order_relaxed);
    }
    return true;
  }
  g_sdc_split_pend = false;
  g_sdc_head_pend = false;
  // W2 peek check: N stays an expanded opener -- armed for a decided head peek under PROBE, or for a deliberate
  // check-frame refusal
  if (PeekArmOf(false, head, nx.known, probe, real.peek_pending))
    g_ndp_rc_peek = {true, nx.links, cur.draw.slot, cur.draw.lean_frame, nx.d.record};
  return false;
}

// RC-GO1 W3: the admitted solo returns as a native of the open G group (kJoinFirst: the carrier is made right behind
// the group's tail, at N's old assembly index; a mirrored group's natives are also expanded behind the carrier).
uint32_t Gta4NativeGraphicsSystem::NdpRcSoloAdmit(uint8_t join) {
  using namespace quest_ndp;
  g_ndp_gdec.valid = true;
  g_ndp_cur.draw.flags = uint16_t(g_ndp_cur.draw.flags | kFlagGSolo);
  if (g_ndp_group.mirror) [[unlikely]] {
    g_ndp_pend_decl = pipeline_state_.vertex_declaration_resource;
    // (gta4_quest_sdc_ocl 2: a role split inside a mirrored group opens a new mirrored carrier)
    return join == kJoinFirst || g_sdc_split_pend ? kNdpLiveFirstMirror : kNdpLiveMirror;
  }
  // (SDC SR1 step 2b, the role split: a new carrier is made and retained before this solo, as before a group's first)
  if (g_sdc_split_pend) [[unlikely]] return kNdpLiveFirst;
  return join == kJoinFirst ? kNdpLiveFirst : kNdpLiveNative;
}

// RC-GO1 W3, instead of NdpLiveWriteG for a solo (NdpLiveAppend / NdpLiveAppendGMirror): no window record (the real
// writer never sees N: no NdAfRecordWrite, unstamped, aux none -- a walk stops at it), and the writer's chain breaks at
// N exactly as the writer's own early return breaks it: prev_ok = false and lane_w_resets_ (without the bump the lane
// shadow's LanePrevValid would trust a stale previous expansion). N + 1 then decides with prev_valid false, which W5
// proves equal to its decision with prev = N wherever the peek said no link (a cur_ok-false list opener is never linked
// to).
void Gta4NativeGraphicsSystem::NdpRcSoloWrite() {
  using namespace quest_ndp;
  g_ndp_gdec.valid = false;
  g_ndp_cur.draw.aux = UINT32_MAX;
  // SDC SR1 step 2b step 4 (the native head): written by the writer's protocol -- the chain does NOT break at it
  // (its members link to it); a head the writer could not place falls back to the solo below
  if (std::exchange(g_sdc_head_pend, false) && SdcHeadWrite()) [[unlikely]] {
    ++g_ndp_rcw.solo;
    ++g_ndp_rcw.solo_head;
    g_sdc_head_n.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (nd_af_worker_) [[likely]] nd_af_worker_->prev_ok = false;
  ++lane_w_resets_;
  RcW& w = g_ndp_rcw;
  ++w.solo;
  ++(g_ndp_rc_solo_head ? w.solo_head : w.solo_list);
  // SDC SR1 step 2b (quest/sdc/sdc_memo.inc; gta4_quest_sdc 32768 / 65536): the solo gets a record window of its own
  // (the writer's cursor and ring; nothing links to a solo, so the window closes with this one record)
  if (quest_xr::SdcItemBits() & quest_sdc_memo::kModeSoloAny) [[unlikely]] SdcSoloPlace();
}

// S2: the G decision of an admitted G record of a G-live frame. The live gates (as the atlas'; T1 is latched, so a
// textured record gets a binding source), then the record-made decision of the REAL A-full writer (LaneRecordFill +
// LaneRecordDecision on nd_af_worker_: its cursor, list map / lite memo, previous draw -- valid only when the writer's
// previous draw counts: prev_ok in this ring frame, no O-CL break, the writer on), nothing of it moved. A native only
// when it links, would be placed, carries ring constants of the worker's serial, joins the open G group at the tail
// with an equal key and is no DIP continuation of the previous G record; otherwise it is expanded as an opener (counted
// why[...]): a run head never is a native, and the real writer links / places every opener itself, so no merge and no
// window is lost.
uint32_t Gta4NativeGraphicsSystem::NdpLiveDecideG() {
  using namespace quest_ndp;
  NdpCur& cur = g_ndp_cur;
  NdpGDec& gd = g_ndp_gdec;
  gd.valid = false;
  g_ndp_gdec_fresh = false;
  g_ndp_live_t0 = (g_ndp_g_tick++ & 63u) == 0 ? QcpuNowNs() : 0;
  const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(cur.lean);
  LiveRecFacts f;
  f.flags = cur.draw.flags;
  f.used_texture_mask = lean.material->used_texture_mask | lean.material->vertex_texture_mask;
  f.vs_tex = (cur.mat.flags & quest_lane::kMatVsTex) != 0;
  {
    const NativeVertexDeclaration* w = pipeline_state_.vertex_declaration_resource.get();
    const NativeVertexDeclaration* p = lean.material->declaration_resource.get();
    f.decl_same = w && p && w->content_hash == p->content_hash && w->maximum_stream == p->maximum_stream &&
                  w->handle == p->handle;
  }
  f.point_list = ConvertPrimitiveTopology(lean.args[0]) == VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
  f.tex_ok = g_ndp_live_tex;
  const LiveGate gate = LiveGateOf(f);
  if (gate != kLgOk) {
    ++g_ndp_gw.gate[gate];
    g_ndp_live_t0 = 0;
    return kNdpLiveNone;
  }
  if (f.used_texture_mask || f.vs_tex || (f.flags & kFlagVsTex)) cur.draw.flags |= kFlagTexBind;
  const NativeFixedFunctionState& fx = lean.fixed->state;
  const GroupKey key{lean.targets,
                     UsageKey(fx.color_write_mask, fx.depth_enable != 0, fx.stencil_enable != 0, cur.mat.color_out),
                     cur.draw.phase, cur.draw.phase_object};
  GDecideIn gin;
  if (!nd_af_worker_ || !LaneRecordFill(&lean, cur.draw.lean_frame, cur.draw.record, cur.draw.slot, cur.mat.vs,
                                        cur.mat.ps, cur.mat.decl_hash, &gd.cur)) {
    gin.writer = false;
  } else {
    NdAfWorkerState& w = *nd_af_worker_;
    const uint32_t serial = worker_ring_serial_;
    const bool lite = (g_nd_af_lean_w.load(std::memory_order_relaxed) & kNdAfLeanWLite) != 0;
    LaneRecIn& in = gd.in;
    in.cur = &gd.cur;
    in.lists = &w.lists;
    in.memo = lite ? w.lite_list : nullptr;
    in.memo_key = w.lite_list_key;
    in.cursor = &w.win;
    in.serial = serial;
    in.prev = &w.prev;
    // (the writer's own reasons to drop its previous draw before this one: its first-thing O-CL break, a ring-frame
    // change, its early returns)
    in.prev_valid = w.prev_ok && w.prev_serial == serial && !(ndp_af_break_ && !ndp_af_mirror_) &&
                    REXCVAR_GET(gta4_quest_nd_runs) && worker_ring_valid_.load(std::memory_order_acquire);
    in.prev_list = w.prev_list;
    LaneRecordDecision(&in);
    g_ndp_gdec_fresh = true;  // (SDC SR1 step 2b: gd.in.out is this record's decision)
    // RC-0: the previous head opener's peek against this decision  //
    if (g_ndp_rc_peek.valid) [[unlikely]] NdpRcPeekCheck(in.prev_valid, in.out.link);
    const LaneRecDecision<NdDrawFacts>& d = in.out;
    gin.cur_ok = d.cur_ok;
    gin.link = d.link;
    gin.placed = d.p.placed;
    gin.serial_ok = (cur.draw.flags & kFlagRing) && cur.draw.vs_off && cur.draw.ring_serial == serial;
  }
  gin.join = g_ndp_group_g ? Decide(g_ndp_group, key, assembly_frame_.size()) : kJoinOpen;
  gin.merge = g_ndp_glast.valid && lean.lighting == g_ndp_glast.lighting &&
              CanMerge(g_ndp_glast.d, g_ndp_glast.d.start + g_ndp_glast.d.count, g_ndp_glast.d.count, 1, cur.draw,
                       uint32_t(xenos::PrimitiveType::kTriangleList));
  const uint8_t why = GRefuseOf(gin);
  const Join join = gin.join;
  if (why != kLgGOk) {
    // RC-0 (A0; PROBE): hfail, the dry solo decision and its peek, never acted on; RC-GO1 ( W1-W3; bits 64 / 128):
    // the real decision -- an admitted opener is drawn as a native of the open G group
    if (g_ndp_c_rc & (kRcProbe | kRcSoloList | kRcSoloLone)) [[unlikely]]
      if (NdpRcOpener(gin.cur_ok, uint8_t(gin.join), gin.serial_ok, gin.merge, why, &lean)) return NdpRcSoloAdmit(join);
    ++g_ndp_gw.why[why];
    g_ndp_pend_key = key;
    g_ndp_pend_g = true;
    // S2 (O-CL-G): this opener opens a mirrored group -- a run sample's next group, or a new sample from the G budget,
    // whose opener the writer takes as a run head (prev_ok = false before its expansion is written: no earlier head can
    // absorb the opener into a window the sample's B would not hold);
    // on a walk-sample config (GOclKeepLink) the first opener keeps the writer's link -- the recorder's span opens at
    // the stretch a walk can reach the opener from and no other run crosses its edges, so B holds every run that takes
    // the opener (a walk headed before it: px_wbefore). Of the openers that link (place / serial / join / merge:
    // GOclLinks) a run headed before can take a serial / join / merge one, and only when its writer predecessor is an
    // expanded draw on its targets (GOclReach; a native predecessor stops the span start at its carrier); the join bias
    // samples such a reachable opener while the spread still runs
    g_ndp_pend_mirror_g = false;
    if (g_ndp_oclg_run_on && g_ndp_oclg_run_left) [[unlikely]] {
      g_ndp_pend_mirror_g = true;
    } else if (g_ndp_mirror_left_g) [[unlikely]] {
      // (the predecessor's kind: for the bias only a takeable opener's -- ~0.23 % of the openers --, else at the sample)
      uint8_t pred = kGpCount;
      if (g_ndp_oclg_join_bias && g_ndp_oclg_skip_left && GOclTakeable(why)) pred = NdpOclGPredW();
      if (!GOclTakeNow(g_ndp_oclg_skip_left, g_ndp_oclg_join_bias, why, pred)) {
        // (the spread -- this opener is passed over, not sampled)
        --g_ndp_oclg_skip_left;
        ++g_ndp_gocl.skipped;
      } else {
        g_ndp_pend_mirror_g = true;
        g_ndp_pend_oclg.why = why;
        g_ndp_pend_oclg.pred = pred == kGpCount ? NdpOclGPredW() : pred;
        g_ndp_pend_oclg.early = g_ndp_oclg_skip_left != 0;  // (the join bias took it early)
        g_ndp_pend_oclg.kept = g_ndp_oclg_keep;
        if (!g_ndp_oclg_keep && nd_af_worker_) nd_af_worker_->prev_ok = false;
      }
    }
    g_ndp_glast_pend.valid = true;
    g_ndp_glast_pend.d = cur.draw;
    g_ndp_glast_pend.lighting = lean.lighting;
    g_ndp_live_t0 = 0;  // (the opener's cost is the expansion's)
    return kNdpLiveOpener;
  }
  gd.valid = true;
  // A mirrored G group's natives are also expanded behind the carrier (path B's draws; never written)
  if (g_ndp_group.mirror) [[unlikely]] {
    g_ndp_pend_decl = pipeline_state_.vertex_declaration_resource;
    return join == kJoinFirst ? kNdpLiveFirstMirror : kNdpLiveMirror;
  }
  return join == kJoinFirst ? kNdpLiveFirst : kNdpLiveNative;
}

// The group's carrier (retained by the span loop right after this, before the record it was made for).
void Gta4NativeGraphicsSystem::NdpLiveMakeCarrier(NativeCommand& carrier) {
  carrier.type = kQuestNdpCarrierCommand;
  carrier.render_phase = RenderPhase(g_ndp_cur.draw.phase);
  carrier.render_phase_object = g_ndp_cur.draw.phase_object;
  carrier.quest_ndp_first = uint32_t(g_ndp_asm_draws.size());
  carrier.quest_ndp_count = 0;
  carrier.quest_ndp_flags = g_ndp_group.mirror ? uint8_t(kNdpCarrierMirror | ((g_ndp_live & quest_ndp::kBitLiveNeg)
                                                                                   ? kNdpCarrierNc : 0))
                                              : uint8_t(0);
  // C-1 T1 (bit 8192): the recorder builds binding sources for this carrier's draws; an O-CL sample's parity
  if (g_ndp_live_tex) [[unlikely]] {
    carrier.quest_ndp_flags |= kNdpCarrierTex;
    g_ndp_asm_tex = true;
    if (g_ndp_group.mirror && g_ndp_ocl_parity.Carrier()) carrier.quest_ndp_flags |= kNdpCarrierOdd;
  }
  // A G group's carrier (never a mirror in S2; always with kNdpCarrierTex: the G latch needs T1)
  if (g_ndp_group_g) [[unlikely]] carrier.quest_ndp_flags |= kNdpCarrierG;
}

// The carrier was retained: it is the group's tail. The A-full writer's chain breaks here (no draw after the group
// links to the opener over the native draws, which the writer never sees).
uint32_t Gta4NativeGraphicsSystem::NdpLiveCarrierRetained(uint32_t act) {
  quest_ndp::CarrierRetained(g_ndp_group, assembly_frame_.size() - 1);
  // A G carrier does NOT break the writer's chain -- its natives are the real writer's next draws (written by
  // NdAfRecordWrite as members of the opener's window). Its NdCmdLite record (the opener's facts, kDraw,
  // nd_cmd_lite_fill.inc) gets its native count per append.
  if (g_ndp_group_g) [[unlikely]] {
    ++g_ndp_gw.carriers;
    // a mirrored G carrier (the recorder's sampled carriers must match it); the first one of a sample makes it a
    // sample with natives (the samples floor)
    if (g_ndp_group.mirror) [[unlikely]] {
      ++g_ndp_gocl.carriers;
      if (g_ndp_oclg_nat_pend && std::exchange(g_ndp_oclg_join_pend, false)) ++g_ndp_gocl.join_nat;
      if (g_ndp_oclg_nat_pend && std::exchange(g_ndp_oclg_reach_pend, false)) ++g_ndp_gocl.reach_nat;
      if (std::exchange(g_ndp_oclg_nat_pend, false)) ++g_ndp_gocl.samples_nat;
      GSampleCarrier(g_ndp_asm_gs);
    }
    // SDC SR1 step 2b (role split): this carrier was made for a solo of another role -- its NdCmdLite record
    // (NdLiteCarrierG copied the record before it: the opener's facts) becomes the solo's own record-made facts, a
    // carrier record as before (type 63, count 0).
    if (std::exchange(g_sdc_split_pend, false)) [[unlikely]] {
      NdLiteWorkerState& wk = g_nd_lite_wk;
      NdLiteFrame& f = wk.asm_frame;
      const NativeCommand* const carrier = &assembly_frame_[g_ndp_group.carrier_pos];
      if (f.on && !f.ptrs.empty() && f.ptrs.back() == carrier && !f.recs.empty() &&
          f.recs.back().type == uint8_t(kQuestNdpCarrierCommand)) {
        f.recs.pop_back();
        f.ptrs.pop_back();
        NdLiteFacts x = g_sdc_split_lf;
        x.cmd = carrier;
        NdLitePack(f, wk.packer, x);
        f.recs.back().type = uint8_t(kQuestNdpCarrierCommand);
        f.recs.back().spare = 0;
      }
    }
    const NdLiteFrame& lf = g_nd_lite_wk.asm_frame;
    g_ndp_group_lite = lf.on && !lf.ptrs.empty() && lf.ptrs.back() == &assembly_frame_[g_ndp_group.carrier_pos]
                           ? lf.recs.size() - 1
                           : SIZE_MAX;
    return act == kNdpLiveFirstMirror ? kNdpLiveMirror : kNdpLiveNative;  // (S2: a mirrored G group)
  }
  ++g_ndp_lw.carriers;
  if (g_ndp_group.mirror) {
    ++g_ndp_lw.mirror_carriers;
    g_ndp_mirror_armed = false;  // (this frame's sample is taken)
  }
  if (nd_af_worker_) nd_af_worker_->prev_ok = false;
  return act == kNdpLiveFirstMirror ? kNdpLiveMirror : kNdpLiveNative;
}

// retain_assembled's bound accounting for one native draw (the recorder's constant arena and descriptor pools are sized
// from it): a draw with constants, the old path's conservative bytes (both banks + the shared block, each padded).
// C-1 T1 (bit 8192): a textured draw's texset resources get retain_assembled's texture protection (NdpProtectTexset).
void Gta4NativeGraphicsSystem::NdpLiveRetainLite(const QuestLeanDraw& lean) {
  NativeConstantBound& bound = assembly_constant_bound_;
  ++bound.all_draws;
  ++bound.draws;
  const VkDeviceSize padding = NativeConstantArenaAlignment();
  bound.bytes += kVertexConstantsSize + kPixelConstantsSize + sizeof(NativeSharedConstants) + 3 * padding;
  bound.last_vertex = nullptr;
  bound.last_pixel = nullptr;
  if (g_ndp_cur.draw.flags & quest_ndp::kFlagTexBind) [[unlikely]] NdpProtectTexset(*lean.texset);
}

// C-1 T1: the texture part of retain_assembled's protection for a native draw's texset -- its stages' resources are
// exactly the textures the expansion would reference (QuestLeanExpandRecord), and resolve / handoff / present /
// post-fx are null for a lean draw. Both branches (stamped, unstamped) and the read mark (the frontbuffer-reader
// scan's epoch) run as retain_assembled runs them. Early-out: the same texset again in this assembly epoch (a
// worker-side memo: the intern is producer-owned, open question 9 -- no field is added to it).
void Gta4NativeGraphicsSystem::NdpProtectTexset(const QuestLeanTextureSet& texset) {
  const uint32_t epoch = assembly_protection_epoch_;
  // (a G native's texset -- g_ndp_group_g, only with 16384 -- on its own memo and counted on c1g prot; c1tex-w
  // prot is the atlas'.)
  const bool g = g_ndp_group_g;
  uint64_t& memo = g ? g_ndp_prot_texset_g : g_ndp_prot_texset;
  uint32_t& memo_epoch = g ? g_ndp_prot_epoch_g : g_ndp_prot_epoch;
  if (memo == uint64_t(texset.id) && memo_epoch == epoch && texset.id) return;
  memo = uint64_t(texset.id);
  memo_epoch = epoch;
  if (g) [[unlikely]] ++g_ndp_gw.prot;
  else ++g_ndp_lw.prot;
  std::array<const NativeTextureResource*, kTextureStageCount> refs{};
  size_t n = 0;
  for (const QuestLeanTextureSet::Stage& stage : texset.stages)
    if (stage.resource && n < refs.size()) refs[n++] = stage.resource;
  if (!n) return;
  if (REXCVAR_GET(gta4_native_stamped_protection)) {
    std::array<uint64_t, 2 * kTextureStageCount> fresh;
    size_t fresh_count = 0;
    quest_ndp::ProtectAssemblyTextureRefs(refs.begin(), refs.begin() + n, epoch, fresh.data(), fresh_count);
    if (fresh_count) {
      std::lock_guard lock(worker_protection_mutex_);
      assembly_texture_protection_.insert(fresh.begin(), fresh.begin() + fresh_count);
    }
  } else {
    std::lock_guard lock(worker_protection_mutex_);
    quest_ndp::ProtectAllTextureRefs(refs.begin(), refs.begin() + n, assembly_texture_protection_);
  }
  // (retain_assembled's read mark: the epoch of the latest assembly that reads each resource)
  assembly_constant_bound_.read_epoch = epoch;
  for (size_t i = 0; i < n; ++i) {
    std::atomic_ref(refs[i]->assembly_read_epoch).store(epoch, std::memory_order_relaxed);
    if (refs[i]->packed_depth_source)
      std::atomic_ref(refs[i]->packed_depth_source->assembly_read_epoch).store(epoch, std::memory_order_relaxed);
  }
}

// A joined record: NOT expanded. Its NdpDraw goes to the frame's native list behind the carrier; the worker state the
// expansion would have moved for the NEXT expansion moves as it would (the NdCmd mask chain, the last lean device).
void Gta4NativeGraphicsSystem::NdpLiveAppend() {
  using namespace quest_ndp;
  NdpCur& cur = g_ndp_cur;
  const bool g = g_ndp_group_g;
  // A G native is first written by the real A-full writer (its window record, its stamp into cur.draw)
  if (g) [[unlikely]] (cur.draw.flags & kFlagGSolo) ? NdpRcSoloWrite() : NdpLiveWriteG();  // [rc~] if (g) [[unlikely]] NdpLiveWriteG();
  g_ndp_asm_draws.push_back(cur.draw);
  g_ndp_asm_decl.Push(pipeline_state_.vertex_declaration_resource);  // (gated non-null, NdpLiveDecide)
  // SDC SR1 step 2a (quest/sdc/sdc_memo.inc): a G native's item id and fingerprint for the proof memo
  if (g && (quest_xr::SdcItemBits() & quest_sdc_memo::kModeWork)) [[unlikely]]
    SdcMemoWorkerPush(cur.draw, cur.lean, pipeline_state_.vertex_declaration_resource.get());
  NativeCommand& carrier = assembly_frame_[g_ndp_group.carrier_pos];
  ++carrier.quest_ndp_count;
  NativeJoined(g_ndp_group);
  NdpLiveRetainLite(*static_cast<const QuestLeanDraw*>(cur.lean));
  LiveW& lw = g_ndp_lw;
  if (g) [[unlikely]] {
    // (the G counters on c1g: the c1live-w / c1tex-w windows stay the atlas'); the carrier's lite record's count
    if (cur.draw.flags & kFlagTexBind) ++g_ndp_gw.tex_natives;
    if (cur.draw.ps) ++g_ndp_gw.ps_natives;
    NdLiteFrame& lf = g_nd_lite_wk.asm_frame;
    if (g_ndp_group_lite < lf.recs.size() && lf.ptrs[g_ndp_group_lite] == &carrier)
      lf.recs[g_ndp_group_lite].spare = carrier.quest_ndp_count;
    g_ndp_glast.valid = true;
    g_ndp_glast.d = cur.draw;
    g_ndp_glast.lighting = static_cast<const QuestLeanDraw*>(cur.lean)->lighting;
  } else {
    if (cur.draw.flags & kFlagTexBind) ++lw.tex_natives;  // C-1 T1
    if (cur.draw.ps) ++lw.ps_natives;
  }
  const QuestLeanArena& arena = QuestLeanArenas()[cur.draw.slot];
  if (arena.nd_masks && quest_lean_worker_)
    quest_lean_worker_->nd_masks_next = (uint64_t(cur.draw.lean_frame) << 32 | cur.draw.record) + 1;
  quest_lean_last_was_lean_ = true;
  quest_lean_last_device_ = static_cast<const QuestLeanDraw*>(cur.lean)->device;
  cur.admitted = false;
  if (g) [[unlikely]] {
    // (S2: a G native IS the writer's decision -- NdpLiveWriteG tapped it; the chain is not broken)
    ++g_ndp_gw.natives;
    if (g_ndp_live_t0) [[unlikely]] {
      g_ndp_gw.nat_ns += QcpuNowNs() - g_ndp_live_t0;
      ++g_ndp_gw.nat_timed;
      g_ndp_live_t0 = 0;
    }
    return;
  }
  g_ndp_heads.Reset();  // (no placement decision for a native draw: the writer's chain is broken at the carrier)
  ++lw.natives;
  if (g_ndp_live_t0) [[unlikely]] {
    lw.nat_ns += QcpuNowNs() - g_ndp_live_t0;
    ++lw.nat_timed;
    g_ndp_live_t0 = 0;
  }
}

// The real writer writes the G native's window record from the record (NdAfRecordWrite: the decision NdpLiveDecideG
// made on its cursor, banks of the record's ring copies), stamping cur.draw (af_window / af_q, kFlagPlaced | member, or
// head at a chunk start: NdpStamped's inputs with its ring serial). Then its record-made facts go to the facts side
// array (aux; the recorder's look-ahead reads them from S2 on), and the c1 line's A-full strata get the native's
// decision as NdpAfTap / NdpWorkerPost count an expansion's (heads one draw late; a native is admitted, so a late head
// that is not the previous admitted draw is head_x).
void Gta4NativeGraphicsSystem::NdpLiveWriteG() {
  using namespace quest_ndp;
  NdpCur& cur = g_ndp_cur;
  NdpGDec& gd = g_ndp_gdec;
  LiveGW& gw = g_ndp_gw;
  LaneRecDecision<NdDrawFacts>& d = gd.in.out;
  if (!gd.valid) [[unlikely]] {  // (never: NdpLiveDecideG made this record a native)
    ++gw.step_x;
    return;
  }
  gd.valid = false;
  // the link's premise at the write: the writer's previous list is the one the decision linked through
  if (d.link && (!nd_af_worker_ || nd_af_worker_->prev_list != d.list)) [[unlikely]] ++gw.list_mismatch;
  NdAfRecWrite r;
  r.f = &d.facts;
  r.vs = &d.vsb;
  r.ps = &d.psb;
  r.has_ps = cur.mat.ps != nullptr;
  r.list = d.list;
  r.list_key = d.list_key;
  r.link = d.link;
  r.cur_ok = d.cur_ok;
  r.expect = d.p;
  r.draw = &cur.draw;
  // The bytes check (a G check frame's 1 of 16 placements: the window bytes the writer wrote against LaneExpectedBytes
  // from the banks; it checks assembly, list, limit and bank choice, not the source bytes) and kNcAfRec
  // (gta4_quest_c_ocl_nc 4 on a G sample with 4096: the native's VS record from the ring bank shifted by 16 B, one
  // register; the expected side stays UNSHIFTED, so the twin must trip on every injected placement)
  const bool nc_shift = g_ndp_ocl_nc_w == kNcAfRec && g_ndp_group.mirror && (g_ndp_live & kBitLiveNeg) && d.vsb.host;
  const bool bytes = nc_shift || (g_ndp_gchk && (g_ndp_gbytes_tick++ % kGBytesEvery) == 0);
  NdAfBankSrc prev_vs, prev_ps, vs0, ps0, shifted;
  bool injected = false;
  if (bytes && nd_af_worker_) [[unlikely]] {
    prev_vs = nd_af_worker_->prev_vs;
    prev_ps = nd_af_worker_->prev_ps;
    vs0 = d.vsb;
    ps0 = d.psb;
  }
  if (nc_shift) [[unlikely]] {
    shifted = d.vsb;
    shifted.host = cur.draw.vs_off >= 16 ? d.vsb.host - 16 : d.vsb.host + 16;
    ++g_ndp_gocl.nc_shift;
    injected = std::memcmp(shifted.host, d.vsb.host, d.vsb.bytes) != 0;
    if (!injected) ++g_ndp_gocl.nc_vac;
    r.vs = &shifted;
  }
  const uint64_t t0 = (g_ndp_g_rec_tick++ & 63u) == 0 ? QcpuNowNs() : 0;
  NdAfRecordWrite(&r);
  if (t0) [[unlikely]] {
    gw.w_rec_ns += QcpuNowNs() - t0;
    ++gw.w_rec_timed;
  }
  if (bytes && r.written && d.list && nd_af_worker_) [[unlikely]] {
    std::lock_guard ring_lock(worker_ring_mutex_);
    const uint8_t* const window = nd_window_ring_.mapping ? nd_window_ring_.mapping + cur.draw.af_window : nullptr;
    const uint64_t want = LaneExpectedBytes(r.p, *d.list, prev_vs, prev_ps, vs0, ps0, kVertexConstantsSize,
                                            kPixelConstantsSize);
    const uint64_t got = LaneWindowBytes(window, r.p.open_window, r.p.head, r.p.q, uint32_t(d.list->size()));
    if (nc_shift) {
      if (injected) {
        ++g_ndp_gocl.nc_chk;
        if (want != got) {
          ++g_ndp_gocl.nc_trip;
          // (the record window is wrong -- a walk that draws this native reads it: kNcAfRec's live pixel base)
          cur.draw.flags = uint16_t(cur.draw.flags | kFlagNcShift);
        }
      }
    } else {
      ++g_ndp_gocl.bytes_chk;
      if (want != got) ++g_ndp_gocl.bytes_bad;
    }
  }
  if (r.step_x) [[unlikely]] ++gw.step_x;
  if (!r.written) ++gw.nowin;
  else if (cur.draw.af_q >= 1) ++gw.members;
  else ++gw.heads;
  cur.draw.aux = uint32_t(g_ndp_asm_facts.size());
  g_ndp_asm_facts.push_back(d.facts);
  // the c1 line's strata (the writer's decision for this native: NdpAfTap's logic, no command)
  if (r.committed) {
    Counts& c = g_ndp_c;
    const AfHeads::Tap tap = g_ndp_heads.OnDecision(&cur, r.p.head);
    if (tap == AfHeads::kTapHeadOther) {
      ++c.head_x;
    } else if (tap == AfHeads::kTapHeadNative) {
      ++c.heads[g_ndp_heads.prev_cls < kClsCount ? g_ndp_heads.prev_cls : 0];
    }
    if (r.written) {
      if (cur.draw.af_q >= 1) ++c.members[kClsG];
      else ++c.heads[kClsG];
    }
    g_ndp_heads.OnAdmitted(&cur, r.written, kClsG);
  }
}

// S2 (O-CL-G): a native of a mirrored G group, its expansion retained right behind the carrier (marked kNdpCmdMirror:
// PFT gives it its own full path; it never touched the writer). Before the native's real write: the decision check and
// the facts check against the mirrored expansion; then the native is written and appended as any G native, and its
// protection set is compared with the expansion's (prot_chk / prot_bad on c1g and c1g-ocl must be zero).
void Gta4NativeGraphicsSystem::NdpLiveAppendGMirror() {
  using namespace quest_ndp;
  NdpCur& cur = g_ndp_cur;
  NativeCommand& expansion = assembly_frame_[assembly_frame_.size() - 1];
  expansion.quest_ndp_flags |= kNdpCmdMirror;
  if (g_ndp_gdec.valid) NdpGMirrorChecks(expansion);
  (cur.draw.flags & kFlagGSolo) ? NdpRcSoloWrite() : NdpLiveWriteG();  // [rc~] NdpLiveWriteG();
  g_ndp_asm_draws.push_back(cur.draw);
  g_ndp_asm_decl.Push(g_ndp_pend_decl);
  if (quest_xr::SdcItemBits() & quest_sdc_memo::kModeWork) [[unlikely]]  // SDC SR1 step 2a
    SdcMemoWorkerPush(cur.draw, cur.lean, g_ndp_pend_decl.get());
  g_ndp_pend_decl.reset();
  NativeCommand& carrier = assembly_frame_[g_ndp_group.carrier_pos];
  ++carrier.quest_ndp_count;
  MirrorRetained(g_ndp_group, assembly_frame_.size() - 1);
  GSampleMirror(g_ndp_asm_gs, uint32_t(assembly_frame_.size() - 1));  // (the sample's span ends after it)
  NdLiteFrame& lf = g_nd_lite_wk.asm_frame;
  if (g_ndp_group_lite < lf.recs.size() && lf.ptrs[g_ndp_group_lite] == &carrier)
    lf.recs[g_ndp_group_lite].spare = carrier.quest_ndp_count;
  g_ndp_glast.valid = true;
  g_ndp_glast.d = cur.draw;
  g_ndp_glast.lighting = static_cast<const QuestLeanDraw*>(cur.lean)->lighting;
  ++g_ndp_gw.natives;
  ++g_ndp_gocl.mirror_natives;
  if (cur.draw.flags & kFlagTexBind) ++g_ndp_gw.tex_natives;
  if (cur.draw.ps) ++g_ndp_gw.ps_natives;
  // the protection check (the set NdpProtectTexset would insert for the record vs retain_assembled's for the expansion)
  std::array<uint64_t, 2 * kTextureStageCount> a{}, b{};
  size_t na = 0, nb = 0;
  for (const auto& texture : expansion.textures) {
    if (!texture || na + 2 > a.size()) continue;
    if (texture->generation) a[na++] = texture->generation;
    if (texture->packed_depth_source && texture->packed_depth_source->generation)
      a[na++] = texture->packed_depth_source->generation;
  }
  if (cur.draw.flags & kFlagTexBind) {
    for (const QuestLeanTextureSet::Stage& stage : static_cast<const QuestLeanTextureSet*>(cur.draw.texset)->stages) {
      if (!stage.resource || nb + 2 > b.size()) continue;
      if (stage.resource->generation) b[nb++] = stage.resource->generation;
      if (stage.resource->packed_depth_source && stage.resource->packed_depth_source->generation)
        b[nb++] = stage.resource->packed_depth_source->generation;
    }
  }
  std::sort(a.begin(), a.begin() + na);
  std::sort(b.begin(), b.begin() + nb);
  ++g_ndp_gw.prot_chk;
  ++g_ndp_gocl.prot_chk;
  if (na != nb || !std::equal(a.begin(), a.begin() + na, b.begin())) {
    ++g_ndp_gw.prot_bad;
    ++g_ndp_gocl.prot_bad;
  }
  cur.admitted = false;
}

// The decision check and the facts check of a mirror native (before its real write; nothing between the decision and
// here moved the writer: the mirrored expansion skipped NdAfWorkerWriteLean). rfx: the record-made facts against
// NdFactsOf(mirrored expansion) WITH its hashes (without them target / core / ref were 0 on the expansion side), every
// field but texset / isolated / page (quest_ndp::GFactsDiff: lane_writer.inc's rule). wd: the decision the writer would
// make for the EXPANSION (its facts, the record's banks and list, the writer's previous draw, the step on a copy of the
// real cursor: LaneDecide) against the record's (link / head / offset / q; what NdAfRecordWrite then writes, step_x) --
// it sees the facts only through the link to the writer's previous draw and the registers (LaneDecide's inputs); every
// other facts field is rfx's. Controls: the comparator rotates one decision field (wd_ctl, must trip);
// gta4_quest_c_g_check_neg 1 flips one facts field under rfx's comparison (must trip); 2 is the lane's input control
// (lane_writer.inc): the dry decision rerun from the record's core facts recomputed with stride 0 + 4
// (LaneCoreCompute), which must change the decision -- an unchanged decision is vacuous (neg_vac), never a trip
// (before, the previous native's facts, which link to the writer's previous draw like the record's own: blind by
// construction).
void Gta4NativeGraphicsSystem::NdpGMirrorChecks(const NativeCommand& expansion) {
  using namespace quest_ndp;
  const NdpGDec& gd = g_ndp_gdec;
  const LaneRecDecision<NdDrawFacts>& d = gd.in.out;
  GOclW& o = g_ndp_gocl;
  const NdDrawFacts fe = NdFactsOf(expansion);
  ++o.rfx_chk;
  if (GFactsDiff(d.facts, fe)) ++o.rfx_bad;
  const bool has_ps = g_ndp_cur.mat.ps != nullptr;
  const auto decide = [&](const NdDrawFacts& f) {
    LaneRecDecision<NdDrawFacts> e;
    e.facts = f;
    e.vsb = d.vsb;
    e.psb = d.psb;
    e.list = d.list;
    e.list_key = d.list_key;
    LaneDecide(e, has_ps, *gd.in.cursor, gd.in.serial, *gd.in.prev, gd.in.prev_valid, gd.in.prev_list,
               LaneLinkFailAfx);
    return GDec{e.link, e.p.placed, e.p.head, e.p.start, e.p.q};
  };
  const GDec rec{d.link, d.p.placed, d.p.head, d.p.start, d.p.q};
  const GDec exp = decide(fe);
  ++o.wd_chk;
  if (!(exp == rec)) ++o.wd_bad;
  ++o.wd_ctl;
  if (!(GDecFlip(exp, g_ndp_wd_rot++) == rec)) ++o.wd_ctl_trip;
  if (g_ndp_g_check_neg == 1) {
    NdDrawFacts flipped = fe;
    flipped.core ^= 1u;
    ++o.neg_inj;
    if (GFactsDiff(d.facts, flipped)) ++o.neg_trip;
  } else if (g_ndp_g_check_neg == 2) {
    const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(g_ndp_cur.lean);
    auto strides = lean.material->strides;
    strides[0] += 4;
    const quest_lane::LaneCoreFacts cf =
        LaneCoreCompute(lean, lean.targets->descriptors, g_ndp_cur.mat.decl_hash, strides, lean.fixed->state,
                        static_cast<const NativeShader*>(g_ndp_cur.mat.vs),
                        static_cast<const NativeShader*>(g_ndp_cur.mat.ps));
    NdDrawFacts fc = fe;
    fc.target = cf.target;
    fc.core = cf.core;
    const GDec dc = decide(fc);
    ++o.neg_inj;
    if (dc == exp) ++o.neg_vac;
    else if (!(dc == rec)) ++o.neg_trip;
  }
}

// An opener / mirrored expansion was retained (the span loop, right after retain_assembled).
void Gta4NativeGraphicsSystem::NdpLiveAfterRetain(uint32_t act) {
  using namespace quest_ndp;
  if (act == kNdpLiveOpener) {
    // A G opener opens a G group: never a mirror (no G sample in S2) and never from the atlas budget
    const bool g = std::exchange(g_ndp_pend_g, false);
    const bool gm = std::exchange(g_ndp_pend_mirror_g, false) && g;  // (S2: a mirrored G group)
    const bool mirror = g ? gm : g_ndp_mirror_left != 0;
    if (mirror && !g) --g_ndp_mirror_left;
    if (gm) [[unlikely]] {
      ++g_ndp_gocl.groups;
      if (g_ndp_oclg_run_on && g_ndp_oclg_run_left) {
        --g_ndp_oclg_run_left;
        ++g_ndp_gocl.run_groups;
      } else {
        --g_ndp_mirror_left_g;
        ++g_ndp_gocl.samples;
        g_ndp_oclg_nat_pend = true;  // (counted samples_nat at its first mirrored carrier)
        // the sample's first opener: kept link, join bias, join-type / linking (by its predecessor's kind) / reachable
        // (and join_nat / reach_nat at its first mirrored carrier) -- counted with `samples`
        const NdpOclGPend po = std::exchange(g_ndp_pend_oclg, NdpOclGPend{});
        if (po.kept) ++g_ndp_gocl.kept;
        if (po.early) ++g_ndp_gocl.join_early;
        g_ndp_oclg_join_pend = po.why == kLgGJoin;
        if (g_ndp_oclg_join_pend) ++g_ndp_gocl.join;
        if (GOclLinks(po.why) && po.pred < kGpCount) ++g_ndp_gocl.lpred[po.pred];
        g_ndp_oclg_reach_pend = GOclReach(po.why, po.pred);
        if (g_ndp_oclg_reach_pend) ++g_ndp_gocl.reach;
        // (the recorder's span of this sample starts at this opener)
        GSampleOpen(g_ndp_asm_gs, uint32_t(assembly_frame_.size() - 1),
                    uint8_t((g_ndp_oclg_run ? kGsRun : 0u) | ((g_ndp_live & kBitLiveNeg) ? kGsNc : 0u)), po.why,
                    po.pred);
        g_ndp_mirror_armed = false;  // (this frame's sample is taken)
        if (g_ndp_oclg_run) {
          g_ndp_oclg_run_on = true;
          g_ndp_oclg_run_left = kOclGRunMax - 1;
          ++g_ndp_gocl.run_samples;
          ++g_ndp_gocl.run_groups;
        }
      }
    }
    OpenGroup(g_ndp_group, g_ndp_pend_key, assembly_frame_.size() - 1, mirror);
    g_ndp_group_g = g;
    g_ndp_group_lite = SIZE_MAX;
    if (g) [[unlikely]] {
      ++g_ndp_gw.openers;
      ++g_ndp_g_openers_frame;  // (the next armed frame's spread)
      g_ndp_glast = g_ndp_glast_pend;
      // (RC-0 PROBE: the group's role key -- the opener's, W4 -- and its position for the recorder's op_ns)
      g_ndp_rc_group_role_ok = std::exchange(g_ndp_rc_role_pend_ok, false);
      if (g_ndp_rc_group_role_ok) [[unlikely]] {
        g_ndp_rc_group_role = g_ndp_rc_role_pend;
        if (g_ndp_c_rc & kRcProbe) g_ndp_asm_gop.push_back(uint32_t(assembly_frame_.size() - 1));  // (A0 op_ns)
      }
    } else {
      ++g_ndp_lw.openers;
    }
    return;
  }
  if (act != kNdpLiveMirror) return;
  if (g_ndp_group_g) [[unlikely]] return NdpLiveAppendGMirror();
  // O-CL: the native draw of a record whose expansion was retained right behind the carrier (path A records the
  // expansion, path B the native draw into the twin). The chain may link among the mirrored expansions only.
  g_ndp_asm_draws.push_back(g_ndp_pend_draw);
  g_ndp_asm_decl.Push(g_ndp_pend_decl);
  g_ndp_pend_decl.reset();
  NativeCommand& carrier = assembly_frame_[g_ndp_group.carrier_pos];
  ++carrier.quest_ndp_count;
  MirrorRetained(g_ndp_group, assembly_frame_.size() - 1);
  ++g_ndp_lw.mirrored;
  ndp_af_break_ = true;
  // C-1 T1 (bit 8192, step 7.4 / 8.1): the mirrored expansion is path A -- marked, so the texture walk isolates it (its
  // own full path, never a source of a holder); and the must-zero check of the native's protection: the generation set
  // NdpProtectTexset would insert for this record (epoch dedupe ignored) against the one retain_assembled inserted for
  // the expansion (its textures).
  if (g_ndp_live_tex) [[unlikely]] {
    NativeCommand& expansion = assembly_frame_[assembly_frame_.size() - 1];
    expansion.quest_ndp_flags |= kNdpCmdMirror;
    std::array<uint64_t, 2 * kTextureStageCount> a{}, b{};
    size_t na = 0, nb = 0;
    for (const auto& texture : expansion.textures) {
      if (!texture) continue;
      if (texture->generation) a[na++] = texture->generation;
      if (texture->packed_depth_source && texture->packed_depth_source->generation)
        a[na++] = texture->packed_depth_source->generation;
    }
    if (g_ndp_pend_draw.flags & kFlagTexBind) {
      for (const QuestLeanTextureSet::Stage& stage :
           static_cast<const QuestLeanTextureSet*>(g_ndp_pend_draw.texset)->stages) {
        if (!stage.resource || nb + 2 > b.size()) continue;
        if (stage.resource->generation) b[nb++] = stage.resource->generation;
        if (stage.resource->packed_depth_source && stage.resource->packed_depth_source->generation)
          b[nb++] = stage.resource->packed_depth_source->generation;
      }
    }
    std::sort(a.begin(), a.begin() + na);
    std::sort(b.begin(), b.begin() + nb);
    ++g_ndp_lw.prot_chk;
    if (na != nb || !std::equal(a.begin(), a.begin() + na, b.begin())) ++g_ndp_lw.prot_bad;
  }
}

// NdAfWorkerWrite, first thing while ndp_af_break_ and not inside a mirrored expansion's decision: the first A-full
// decision after an O-CL group starts a new chain (nothing after the group links into it: paths A and B compare the
// group alone).
void Gta4NativeGraphicsSystem::NdpAfLiveBreak() {
  ndp_af_break_ = false;
  if (nd_af_worker_) nd_af_worker_->prev_ok = false;
}

// A TextureLock sync on the worker: the part of the frame assembled so far may be recorded and cleared now; the rest
// of the frame is assembled the old way (counted kLfTlock).
void Gta4NativeGraphicsSystem::NdpLiveTextureLock() {
  g_ndp_live = 0;
  g_ndp_live_tex = false;
  g_ndp_live_reason = quest_ndp::kLfTlock;
  g_ndp_group = quest_ndp::Group{};
  g_ndp_mirror_left = 0;
  // The G group closes here too (its carrier's lite count is patched per native, so the part assembled so far is
  // complete); the rest of the frame is assembled the old way
  g_ndp_live_g = false;
  g_ndp_group_g = g_ndp_pend_g = false;
  g_ndp_group_lite = SIZE_MAX;
  g_ndp_glast.valid = false;
  g_ndp_gdec.valid = false;
}

// SwapAssemblyFrame (worker, recorder idle): the native list follows its frame; a group never spans a swap.
void Gta4NativeGraphicsSystem::NdpLiveSwap() {
  g_ndp_frame_draws.swap(g_ndp_asm_draws);
  g_ndp_frame_decl.Swap(g_ndp_asm_decl);
  g_ndp_frame_facts.swap(g_ndp_asm_facts);  // S2 (the G natives' facts follow their frame)
  SdcMemoSwap();  // SDC SR1 step 2a (the natives' item ids / fingerprints follow their frame)
  g_ndp_frame_gs.swap(g_ndp_asm_gs);  // S2 pixels (the O-CL-G sample book follows its frame)
  g_ndp_asm_gs.clear();
  g_ndp_frame_gop.swap(g_ndp_asm_gop);  // (RC-0: the G openers' positions follow their frame)
  g_ndp_asm_gop.clear();
  g_ndp_frame_tex = std::exchange(g_ndp_asm_tex, false);  // C-1 T1
  ++g_ndp_swap_serial;
  g_ndp_pend_decl.reset();
  g_ndp_group = quest_ndp::Group{};
  g_ndp_group_g = g_ndp_pend_g = false;
  g_ndp_group_lite = SIZE_MAX;
  g_ndp_glast.valid = false;
}

// ClearNativeFrameCommands: the recorded frame's native list (its records were read).
void Gta4NativeGraphicsSystem::NdpLiveClear() {
  g_ndp_frame_draws.clear();
  g_ndp_frame_decl.Clear();
  g_ndp_frame_facts.clear();
  SdcMemoClear();             // SDC SR1 step 2a
  g_ndp_frame_gs.clear();     // S2 pixels
  g_ndp_frame_gop.clear();
}

namespace {
// The span loop: 1 of 64 old-path expansions of live frames, timed from the expansion to its retain (exp_ns).
inline uint64_t NdpLiveExpBegin() { return (g_ndp_exp_tick++ & 63u) == 0 ? QcpuNowNs() : 0; }
inline void NdpLiveExpEnd(uint64_t t0) {
  g_ndp_lw.exp_ns += QcpuNowNs() - t0;
  ++g_ndp_lw.exp_timed;
}
// S2 (the G census): 1 of 64 admitted G records' expansions, timed from the expansion to its retain; counted when the
// real writer made it a member (NdpWorkerPost sets g_ndp_g_exp_member).
inline uint64_t NdpGExpBegin() {
  g_ndp_g_exp_member = false;
  return (g_ndp_g_exp_tick++ & 63u) == 0 ? QcpuNowNs() : 0;
}
inline void NdpGExpEnd(uint64_t t0) {
  if (!g_ndp_g_exp_member) return;
  g_ndp_gw0.exp_ns += QcpuNowNs() - t0;
  ++g_ndp_gw0.exp_timed;
}
}  // namespace

