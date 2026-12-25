// R7 v2 A-full, step S10: member pipelines at run time, the live run path (gta4_quest_nd_runs 2), the
// O-VS oracle and the O-G alternative 3 (merged runs into the scratch twins). Part of quest/deferred
// (included by graphics_system.cpp inside rex::graphics::gta4_native after nd_af_runs.inc); the
// std-only decisions are in nd_af_member_plan.h, the SPIR-V in nd_af_member_spv.h (host test
// nd_af_member_tests.cpp). Everything is off by default: gta4_quest_nd_runs 0 = today's stream (the
// hooks test one bool or one null pointer).
//
// FINAL WORDS (registration, NdAfKeepShader): with gta4_quest_nd_af_layout=1 at launch the final
// SPIR-V of every stock module (early / late; after the UBO rewrite, the stereo patch and C1a) is
// kept by shader hash, as the device got it.
//
// FAMILIES (NdAfFamState, background thread): a (VS, PS) pair of an A-full draw (NdFactsOf family
// bit 2) gets one job: NdAfBuildFamily with the worker's record list L (NdAfRecordList of the
// shaders' register masks, exactly what nd_af_runs.inc NdAfWorkerWrite writes), the NativeShader
// read masks, V_ps of the facts and the NonUniform state (quest_xr::NonUniformSampledEnabled).
// The thread creates the member VS module and the member PS modules at the module_code_hashes
// indices the stock shader has (0 early, 1 late, 4 / 5 EarlyFragmentTests, 8 / 9 colourless,
// derived exactly as registration derives the stock ones). Refusals are counted by reason
// (nd_af_member_spv.h NdAfFamilyWhy, prover bits) and logged per family (first 48).
// Requires gta4_quest_nd_bda_fix 1 (the default since earlier: the stock modules ARE C1a): with 0 or 2
// the stock modules still have their BDA holes and the prover refuses them (`bda_fix`).
//
// MEMBER PIPELINES (NdAfMemberPipelineNote from GetOrCreateDrawPipeline, recorder thread, every
// draw while gta4_quest_nd_runs >= 1 -- in shadow too, so they compile before the live switch):
// per stock pipeline one entry; once its family is ready, GetOrCreatePipeline with the same inputs
// and nd_geom_override_ 6 (bits 1 member + 2 ID stream) builds the member pipeline in the
// background (no wait, like the C1a variants): NdAfMemberPipelineInfo swaps each stage's module
// for the family's module of the same index, sets nd_pipeline_layout_ and adds the ID stream
// (binding NdAfIdBinding above the stock streams, R16_UINT, location L_id). Variant keys are never
// stored as recipes; the hash of a key with variant 0 is today's. A failed vkCreateGraphicsPipelines
// (the entry's job sink), a reject or a recipe that cannot be captured fail the entry for the
// session (logged); a full compile queue retries.
//
// LIVE (gta4_quest_nd_runs 2, per frame; families in gta4_quest_nd_runs_family): DRAW-SKIP. Every
// member is still recorded by the old path (binds, descriptor indices, textures, accounting,
// queries, the stereo tape's taints) up to its vkCmdDrawIndexed (RecordIndexedPrimitive hook,
// NdAfLiveDraw); an ACCEPTED member skips only that draw, and the run's accepted members are drawn
// at once at the run's end -- after the last member's binds, so every member's textures,
// descriptor indices and uploads exist before the merged draw (issue moved from the head to the end:
// the head-time issue would draw members whose binds come later). A run opens at a head the S9
// prediction (nd_af_runs.inc) saw with n >= 2 and window slots; each predicted member in order is
// accepted when: its member pipeline is ready (the same stock pipeline as the head), its feed key
// (nd_af_block.inc NdAfBlockNoteSources: blockable, uncapped) is in the block cache (continuing the
// previous member's block when it can, else the newest index entry), its window slot continues the
// previous one (same window next slot, or slot 0 of a chunk), its PS bank lies in the worker ring (the
// nd set's binding 1) and its NativeSharedConstants bytes could be built (FillNativeSharedConstants
// after its own BindCommonDrawState: the L_sh slots are written into its record NOW, so the descriptor
// indices are the ones its bind assigned). The run is issued:
//   * at the last predicted member's hook (the usual case);
//   * at the hook of a member that is not accepted, before its own draw: the merged draw, then
//     that member's stock state is bound again (pipeline, set 2, its stream, index buffer,
//     stencil) and it draws itself;
//   * at the loop top of any command that is not the next predicted member (an expected member
//     was skipped or failed, a non-draw command in between), and after the frame's last command;
//   * before a scope ends in the O-G replay (alt 3).
// Issue: member pipeline, nd set (window, the last member's PS ring offset, its shared offset:
// registers outside the record are equal for every member), block VB at the stream binding, ID stream,
// block IB, per segment the stencil state of its members and DrawIndexed(sum icount, 1, ibase, 0, q -
// j + 65536) (nd_af_member_plan.h NdAfLiveSegments). Afterwards the recorder's state cache is reset
// (pipeline, sets, vertex buffers, dynamic state) so the next draw binds everything again. The blocks
// used are touched (LRU, freed only after this submission). The stereo tape replays the issue for the
// right eye like any draw (the nd layout is its third draw layout; windows and blocks do not depend on
// the eye).
// LEAN (gta4_quest_nd_runs_lean, nd_af_lean.h / nd_af_lean.inc; default 0 = the above exactly): bit 4
// L_sh at accept without the full shared fill; bit 16 the predicted non-head members DEFER their binds
// (NdAfLeanBegin / NdAfLeanEnd / NdAfLeanReemit below: recorded into the state cache, neither emitted
// nor taped for the right eye; the issue emits the last member's push constants; a cut member gets its
// whole state emitted before its own draw); bit 32 the issue's stencil only where it changes. CPU
// timers: nd_af_cpu.inc (af-cpu line).
// HEAD ISSUE (bit 64, nd_af_head.h / nd_af_head.inc): at the head's hook the predicted members are
// proven from their commands, the window records and the block cache, drawn there with the head (one
// issue, `issue=head`) and skipped entirely at the record loop's top (NdAfLiveLoopTop ->
// NdAfHeadSkip); the first unproven member ends the prefix (old path from there); nothing proven: the
// earlier path above takes the run.
// Not live (old path for the whole frame): O-G sample frames, the E9 / E8 / R7 probes, the R3
// micro-oracle, a debug index cap, gta4_native_debug_gpu_attribution not in {0, 1}, bda_fix != 1;
// and (tested where a run would open, fresh) every frame NdR3PlanFrame records on the old path
// (g_nd_r3.old_path: diagnostic / probe / fire / phone captures, O-V, L-a, O-G, R3 oracle frames).
// Occlusion queries: a counted draw never links (fire traces are `isolated`); a member whose PS
// is a water surface ends the run before it (loop top: its water query begins after that) and
// is never accepted, a head included.
// Scopes: the record loop's end_rendering issues an open run first (graphics_system.cpp), so a run
// never outlives the scope its members were bound in, and nothing after the scope (copies, probes, the
// next scope's begin) runs before the skipped draws.
// Member pipelines with an instance-rate binding (the default-vertex binding 15) are refused: the
// merged draw's firstInstance would move its fetch 65536+ records into the buffer.
//
// O-G ALT 3 (nd_og_oracle.inc, gta4_quest_nd_og_oracle_alt 3; nd_runs >= 1): the replay of the eye
// G-buffer into the scratch twins runs this same machinery with block positions from the feed's
// plan (`placed`, all runs planned at V) instead of cache lookups: merged runs drawn with the
// member pipelines; RT0..RT2, depth and stencil compared bit for bit with the old path, both eyes.
// Covers nd-VS / nd-PS, NonUniform, the window records (worker VS / PS slots, recorder L_sh slots),
// firstInstance / k, segments and the blocks.
//
// O-VS (gta4_quest_nd_af_ovs N, every N-th frame that issues a run): the first issued run of the frame
// (of the family the rotation picks) also draws, before its merged draw, the vertex-store variants (no
// fragment stage, PARKED Position or rasterizer discard: see O-VS PARK below; nd_af_member_spv.h
// NdAfStoreVs): every sampled member of its first segment ALONE from the block with the STOCK VS and
// its own set 2 (its own constants), and the same members MERGED with the MEMBER VS (nd set, segment
// firstInstance). Both buffers record Position, every varying and (member VS) nd_k per VS invocation,
// both eyes (the tape replays the right eye). After the submission completed: NdAfOvsCompare (sets of
// tuples per vertex, nd_k = the member's slot; a family without a PS record has no nd_k and skips that
// check). A family with a difference is off for the session (logged).
//
// O-VS PARK (gta4_quest_nd_af_ovs_mode 0, the default): the headset read EMPTY on all 169 samples
// (vertices=180940 compared=0: every counter of BOTH store buffers zero). Not the compare or the
// readback: a readback before the GPU ran would leave the counters of the previous sample for the next
// one (only the counters are zeroed after a compare, the GPU writes after that), so some later sample
// would have compared > 0; nor the k checks (they run only on compared vertices). The store draws
// themselves wrote nothing: they were rasterizer-discard draws inside the binned G-buffer scope -- a
// discarded primitive is visible in no bin, so the tiler runs the full (storing) VS in no bin pass and
// its binning-pass VS is position-only. Mode 0 parks the store VS's Position at an index-only grid
// point after the stores (nd_af_member_spv.h PARK) and the store pipelines rasterize without writing
// anything (no fragment stage, colour write mask 0, depth / stencil test and writes off, cull none);
// mode 1 = the rasterizer discard (kept for the A/B of the diagnosis). Read when a family's store
// modules are built (once per family per session: set it at launch or before the first O-VS frame).
// Each sample also logs the census of both buffers over all counters (written / outside / sink,
// nd_af_member_plan.h NdAfOvsCensusOf) and the verdict NOWRITE (nothing written at all) apart from
// EMPTY.
// A second cause fits as well: the game recorded NO VS-write -> HOST memory dependency for the store
// buffers (a fence covers device access only; the PC test had one). The next frame's NdAfMemberLatch
// records it now, before that frame's first command (the store draws sit inside a rendering scope,
// where a HOST barrier is not allowed), and the sample is read once that submission completed.
// gta4_quest_nd_af_ovs_mode 1 (discard) on the next build tells the two causes apart: PASS there = the
// barrier was it, NOWRITE = the binned discard.
// O-VS samples rotate over the families (FAMILY=7): an armed frame samples the first run whose family
// has the fewest samples among the families that issued live runs in the last 300 frames and have
// store modules; after 8 armed frames without one, any run.
// LIVE ORACLE (nd_og_oracle.inc alt 4 "live"): on an O-G sample frame with gta4_quest_nd_og_oracle_alt
// 4 and gta4_quest_nd_runs 2 the VISIBLE path is the live path (A = merged runs into the real images,
// g_nd_af_og_live opens the latch and the old-path gate below for that frame only), and the replay B
// into the scratch twins records the same G-buffer block the old way (nd_dual_record.inc suspends
// nd_af_live_frame_): the acceptance oracle of the live path (window records written at record time,
// cache-looked-up blocks, live acceptance, both eyes through the tape). draws_variant of an alt 4
// sample = live members merged inside the block.
//
// NEGATIVE CONTROLS (gta4_quest_nd_af_neg 1 / 2, nd_af_member_plan.h NdAfNegControl): the O-G alt 3
// replay's merged draws and the O-VS member store draw only (never a visible draw) shift k by one slot
// or drop each segment's last member; the oracles must then report DIFF / FAIL (af_run.sh step neg). A
// negative-control O-VS sample never turns a family off.
//
// Logcat GTA4ND:
//   af-member family vs=<hash>:<name> ps=<hash>:<name> <ok R= L_id= L_k= nonuniform= mask=
//     slim=<0|1|fallback:why> (VS-SLIM, gta4_quest_nd_af_vs_slim) | refused
//     why=<reason> detail=..>                                              (first 48, then counts)
//   af-member frames=<n> families: ready= refused=<why:n,..> pending= | pipelines: ready= pending=
//     failed= | live: runs_pf= members_pf= segments_pf= draws_saved_pf= cut=<why:n,..> issue=<at:n,..>
//     | replay3: runs= members= | ovs: samples= vertices= compared= fails= nowrite= empty= |
//     classes vs4ps2/default/other: ready= refused= members_pf= head_family=       every 300 frames
//   af-member pipeline failed vs=.. ps=.. reason=.. vk_result=..             (first 32)
//   af-ovs sample f=<frame> family=<vs>/<ps> members= vertices= compared= unused= overflow=
//     missing_stock= missing_nd= diff= k_diff= first=<vertex>:<word> neg= mode=<park|discard>
//     written_stock= written_nd= outside_stock= outside_nd= sink_stock= sink_nd= inv_stock= inv_nd=
//     <PASS|FAIL|NOWRITE|EMPTY>
REXCVAR_DEFINE_UINT32(gta4_quest_nd_runs_family, 7, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 A-full S10: families the live run path (gta4_quest_nd_runs 2) may "
                      "merge: bit 0 gta_default_vs4 / gta_default_ps2, bit 1 every gta_default "
                      "family, bit 2 every other admitted family (TransformD and the rest)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_af_ovs, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 A-full S10 O-VS: every N-th frame that issues a merged run, the "
                      "stock VS and the member VS of its first segment also write their outputs to "
                      "store buffers, compared bit for bit after the frame (both eyes). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_af_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 A-full: NEGATIVE CONTROLS of the oracles (must FAIL; "
                      "never a visible draw: only the O-G alt 3 replay into the twins and the O-VS "
                      "member store draw). 1 = k shifted (firstInstance - 1 for a segment whose "
                      "first slot is > 0: every member reads its predecessor's record), 2 = the last "
                      "member of every segment of 2+ members not drawn. 0 = off")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_af_ovs_mode, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 A-full O-VS store draws: 0 = PARK (the store VS parks "
                      "Position at an index-only grid point; the pipeline rasterizes but writes "
                      "nothing: no fragment stage, colour mask 0, depth / stencil off), 1 = "
                      "rasterizer discard (nothing written on Adreno inside the binned "
                      "G-buffer scope). Read when a family's store modules are built (once per "
                      "family per session)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_af_vs_slim, 1, "GTA IV/Graphics/Native Renderer",
                      "VS-SLIM (nd_spirv_member.h): 1 = the member VS of an A-full family reads its "
                      "record as nd_rec[k][slot] (one dynamic index, k = umin(d, umin(hx, cap - 1)), no "
                      "per-register address adds), kept only when NdAfProveVsSlim proves it (else the "
                      "flat member VS). 0 = the flat member VS. Read when a family is built (once per "
                      "family per session: set it at launch)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

#include "deferred/nd_af_member_plan.h"

namespace {
// Live oracle (nd_og_oracle.inc alt 4): set by NdOgLatch on an alt 4 sample frame (A = the live
// path), read by NdAfMemberLatch and the old-path gate of NdAfLiveDraw; cleared by NdOgLatch /
// NdOgEndFrame and by NdOgCheck at a diagnostic draw. Members / segments drawn by live merged runs
// (session totals; NdOgS / NdOgV take the block's difference).
bool g_nd_af_og_live = false;
uint64_t g_nd_af_live_members = 0, g_nd_af_live_segments = 0;
}  // namespace

namespace {
constexpr uint32_t kNdAfMpLogFrames = 300;
constexpr uint32_t kNdAfMpRetryFrames = 4;
constexpr uint32_t kNdAfMpGiveUpFrames = 3600;
constexpr int32_t kNdAfMpJobUnset = INT32_MIN;
constexpr uint32_t kNdAfOvsVertices = 2048, kNdAfOvsSlots = 8, kNdAfOvsMaxWords = 128;  // 8.4 MiB per buffer
enum : uint8_t { kNdAfMpPending, kNdAfMpReady, kNdAfMpNone, kNdAfMpFailed };
// Why a live run stopped before its prediction (cut) or did not open.
enum : uint8_t {
  kNdAfCutNone,
  kNdAfCutPipeline,  // the member pipeline is not ready (or another stock pipeline)
  kNdAfCutFamily,    // family refused / not in gta4_quest_nd_runs_family / off for the session
  kNdAfCutKey,       // the member was not blockable (feed reason) or its key is not in the cache
  kNdAfCutWindow,    // no window slot / not continuing the window
  kNdAfCutRing,      // the PS bank is not in the worker ring, or no shared bytes
  kNdAfCutStencil,   // no stencil state seen
  kNdAfCutCount,     // drawn count != the block's (cap) / index type / members > limits
  kNdAfCutSkipped,   // a predicted member did not reach its draw (loop top)
  kNdAfCutOther,     // a non-member command came first (loop top)
  kNdAfCutWater,     // a water-surface PS (its occlusion query)
  kNdAfCutOldPath,   // the frame takes the old path (g_nd_r3.old_path: diagnostics, probes, O-V /
                     // L-a / O-G / R3 oracle frames; decided at record time, fresh)
  kNdAfCutCount_
};
constexpr const char* kNdAfCutNames[kNdAfCutCount_] = {"none",  "pipeline", "family", "key",
                                                       "window", "ring",    "stencil", "count",
                                                       "skipped", "other",  "water",  "old_path"};
enum : uint8_t { kNdAfIssueLast, kNdAfIssueCut, kNdAfIssueLoop, kNdAfIssueEnd, kNdAfIssueScope, kNdAfIssueHead,
                 kNdAfIssueCount };
constexpr const char* kNdAfIssueNames[kNdAfIssueCount] = {"last", "cut", "loop", "end", "scope", "head"};

struct NdAfKeptWords {
  std::shared_ptr<const std::vector<uint32_t>> early, late;
};
std::mutex g_nd_af_words_mutex;
std::unordered_map<uint64_t, NdAfKeptWords> g_nd_af_words;  // shader hash -> final words

inline bool NdAfNameHas(const std::string& name, const char* part) { return name.find(part) != std::string::npos; }
// (negative control 1) Slot last_q + 1 of R registers still lies in the record window.
inline bool NdAfNegUpOk(uint32_t last_q, size_t registers) {
  return kNdAfWinRecords + (uint64_t(last_q) + 2) * registers * 16 <= kNdAfRingWindowBytes;
}
}  // namespace

// ------------------------------------------------------------------------------ families --
struct Gta4NativeGraphicsSystem::NdAfFam {
  std::atomic<uint8_t> status{kNdAfMpPending};  // pending / ready / failed (refused)
  // Inputs (recorder, before the job).
  uint64_t vs_hash = 0, ps_hash = 0;
  std::string vs_name, ps_name;
  NdAfFamilyInput input;
  std::shared_ptr<const std::vector<uint32_t>> vs_words, ps_words[2];
  std::array<bool, 12> ps_has{};  // the stock PS has module index i
  // Outputs (job, published by `status`).
  uint8_t why = kNdAfFamOk;
  uint32_t refuse = 0;
  std::string detail;
  std::string slim_detail;  // VS-SLIM: why the slim VS was not kept (gta4_quest_nd_af_vs_slim 1)
  NdAfFamily family;
  std::vector<NdAfSlotSrc> list;  // L as NdAfWriteSlots takes it
  VkShaderModule vs = VK_NULL_HANDLE;
  std::array<VkShaderModule, 12> ps{};
  std::vector<uint32_t> member_vs;  // O-VS store derivation
  uint32_t nonuniform = 0;
  uint32_t mask_bits = 0;  // gta4_quest_nd_runs_family bits the family belongs to
  // Recorder only.
  bool counted = false;  // its verdict was counted / logged
  bool session_off = false;
  VkShaderModule store_stock = VK_NULL_HANDLE, store_member = VK_NULL_HANDLE;
  uint32_t store_words = 0;
  bool store_has_k = false;  // the member store VS writes nd_k (ps_record families)
  bool store_tried = false;
  bool store_park = true;    // The store modules park Position (gta4_quest_nd_af_ovs_mode 0)
  const char* store_why = nullptr;
  uint64_t ovs_samples = 0;             // O-VS samples of this family (rotation)
  uint32_t last_issue = UINT32_MAX;     // NdAfMemberState::frame of its last live run
};

namespace {
// (FAMILY=7 readiness): the class of a family for the per-class log -- 0 gta_default_vs4 /
// gta_default_ps2 (mask bit 0), 1 other gta_default (bit 1), 2 the rest (bit 2).
inline uint32_t NdAfFamClass(uint32_t mask_bits) { return (mask_bits & 1u) ? 0u : (mask_bits & 2u) ? 1u : 2u; }
}  // namespace

struct Gta4NativeGraphicsSystem::NdAfFamState {
  std::mutex mutex;
  std::condition_variable cv;
  std::deque<std::shared_ptr<NdAfFam>> queue;
  bool stop = false;
  std::thread thread;
  const ui::vulkan::VulkanDevice* device = nullptr;
  std::unordered_map<uint64_t, std::shared_ptr<NdAfFam>> families;  // recorder thread
  std::array<uint64_t, kNdAfFamCount> why{};
  uint32_t logged = 0;
};

// Registration (graphics_system.cpp, after NdCullKeepShader): the final words of a stock shader.
void Gta4NativeGraphicsSystem::NdAfKeepShader(const NativeShader& shader,
                                              const std::vector<uint32_t>& final_early,
                                              const std::vector<uint32_t>& final_late) {
  if (!NdAfLayoutWanted() || final_early.empty()) [[likely]] return;
  NdAfKeptWords words;
  words.early = std::make_shared<const std::vector<uint32_t>>(final_early);
  if (!final_late.empty()) words.late = std::make_shared<const std::vector<uint32_t>>(final_late);
  std::lock_guard<std::mutex> lock(g_nd_af_words_mutex);
  g_nd_af_words[shader.hash] = std::move(words);
}

void Gta4NativeGraphicsSystem::NdAfFamilyThread() {
  NdAfFamState& st = *nd_af_fam_;
  for (;;) {
    std::shared_ptr<NdAfFam> job;
    {
      std::unique_lock<std::mutex> lock(st.mutex);
      st.cv.wait(lock, [&] { return st.stop || !st.queue.empty(); });
      if (st.stop) return;
      job = std::move(st.queue.front());
      st.queue.pop_front();
    }
    NdAfFam& f = *job;
    uint8_t status = kNdAfMpFailed;
    NdAfFamilyOutput out = NdAfBuildFamily(f.input);
    f.why = out.why;
    f.refuse = out.refuse;
    f.detail = out.detail;
    f.slim_detail = out.slim_detail;
    if (out.why == kNdAfFamOk) {
      f.family = out.family;
      f.nonuniform = out.nonuniform_decorations;
      for (const NdAfSlot& s : f.family.slots) f.list.push_back({s.bank, s.reg});
      const auto create = [&](const std::vector<uint32_t>& words) {
        return words.empty() ? VkShaderModule(VK_NULL_HANDLE)
                             : ui::vulkan::util::CreateShaderModule(st.device, words.data(),
                                                                    words.size() * sizeof(uint32_t));
      };
      bool ok = (f.vs = create(out.vs)) != VK_NULL_HANDLE;
      if (ok && out.ps_rewritten) {
        for (uint32_t i = 0; i < 2 && ok; ++i) {
          if (!f.ps_has[i]) continue;
          if (out.ps[i].empty()) {
            ok = false;
            break;
          }
          ok = (f.ps[i] = create(out.ps[i])) != VK_NULL_HANDLE;
          if (ok && f.ps_has[4 + i]) {
            auto early = AddSpirvEarlyFragmentTests(out.ps[i]);
            ok = early && (f.ps[4 + i] = create(*early)) != VK_NULL_HANDLE;
          }
          if (ok && f.ps_has[8 + i]) {
            auto colorless = StripSpirvColorOutputs(out.ps[i]);
            ok = colorless && (f.ps[8 + i] = create(*colorless)) != VK_NULL_HANDLE;
          }
        }
      }
      if (ok) {
        f.member_vs = std::move(out.vs);
        status = kNdAfMpReady;
      } else {
        f.why = kNdAfFamModule;
      }
    }
    f.input.vs = nullptr;  // the words stay owned by the family (shared_ptr), the job is done
    f.status.store(status, std::memory_order_release);
  }
}

// The family of a draw's (VS, PS) pair (created and queued on first sight; null: not a candidate).
std::shared_ptr<Gta4NativeGraphicsSystem::NdAfFam> Gta4NativeGraphicsSystem::NdAfFamilyOf(
    const NativeCommand& command) {
  const NativePipelineState* state = command.pipeline_state.get();
  if (!state || !state->vertex_shader_resource) return nullptr;
  const NativeShader* vs = state->vertex_shader_resource;
  const NativeShader* ps = state->pixel_shader_resource;
  if (!nd_af_fam_) {
    nd_af_fam_ = std::make_shared<NdAfFamState>();
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    nd_af_fam_->device = vulkan_provider->vulkan_device();
    nd_af_fam_->thread = std::thread([this] { NdAfFamilyThread(); });
  }
  NdAfFamState& st = *nd_af_fam_;
  const uint64_t key = NdMix(NdMix(0xFA3, vs->hash), ps ? ps->hash : 0);
  if (const auto found = st.families.find(key); found != st.families.end()) return found->second;
  auto family = std::make_shared<NdAfFam>();
  NdAfFam& f = *family;
  f.vs_hash = vs->hash;
  f.ps_hash = ps ? ps->hash : 0;
  f.vs_name = vs->filename;
  f.ps_name = ps ? ps->filename : std::string("-");
  const bool vs_default = NdAfNameHas(f.vs_name, "gta_default");
  const bool ps_default = NdAfNameHas(f.ps_name, "gta_default");
  f.mask_bits = 4u;
  if (vs_default && ps_default) f.mask_bits = 2u;
  if (NdAfNameHas(f.vs_name, "gta_default_vs4") && NdAfNameHas(f.ps_name, "gta_default_ps2")) f.mask_bits = 1u | 2u;
  // SH3 (nd_af_shadow.inc): the sun-atlas occluder families without PS (shadowzdir_vs0 / vs1) are
  // gta4_quest_nd_runs_family bit 3, implied for shadow runs by gta4_quest_nd_sh bit 8 (never a G-buffer
  // run's under the default family mask 7); only they run in the shadow scope.
  if (!ps && NdAfNameHas(f.vs_name, "shadow")) f.mask_bits = kNdAfFamilyShadow;
  st.families.emplace(key, family);
  const auto refuse = [&](uint8_t why) {
    f.why = why;
    f.status.store(kNdAfMpFailed, std::memory_order_release);
    return family;
  };
  // REFL override fix (nd_masks.inc NdOverrideStockable): a modern-only override (the forward-fog PS
  // replacements of the reflection captures) leaves the stock modules in every pipeline while
  // gta4_modern_shaders is off; the family is built from the stock words as always, and a pipeline that
  // selected the override gets no member pipeline (NdAfMemberPipelineInfo: vs-module / ps-module).
  if (!NdOverrideStockable(vs) || !NdOverrideStockable(ps)) return refuse(kNdAfFamOverride);
  if (NdBdaFixMode() != 1) {
    f.detail = "launch with gta4_quest_nd_bda_fix=1";
    return refuse(kNdAfFamWords);
  }
  {
    std::lock_guard<std::mutex> lock(g_nd_af_words_mutex);
    if (const auto w = g_nd_af_words.find(vs->hash); w != g_nd_af_words.end()) f.vs_words = w->second.early;
    if (ps)
      if (const auto w = g_nd_af_words.find(ps->hash); w != g_nd_af_words.end()) {
        f.ps_words[0] = w->second.early;
        f.ps_words[1] = w->second.late;
      }
  }
  if (!f.vs_words || (ps && !f.ps_words[0])) return refuse(kNdAfFamWords);
  const NdDrawFacts facts = NdFactsOf(command);
  NdAfFamilyInput& in = f.input;
  in.vs = f.vs_words.get();
  in.ps[0] = f.ps_words[0].get();
  in.ps[1] = f.ps_words[1].get();
  in.vs_masks.valid[0] = true;
  in.vs_masks.read[0] = vs->nd_read_groups;
  in.vs_masks.dynamic[0] = vs->nd_dynamic_groups;
  if (ps) {
    in.ps_masks.valid[1] = true;
    in.ps_masks.read[1] = ps->nd_read_groups;
    in.ps_masks.dynamic[1] = ps->nd_dynamic_groups;
  }
  // The worker's list (nd_af_runs.inc NdAfWorkerWrite).
  const uint64_t shared = (vs->nd_shared_regs[0] | (ps ? ps->nd_shared_regs[0] : 0)) & kNdLshMask;
  for (const NdAfSlotSrc& s : NdAfRecordList(ps ? ps->nd_read_regs : std::array<uint64_t, 4>{}, facts.v_ps, shared))
    in.list.push_back({s.bank, s.reg});
  in.v_ps = facts.v_ps;
  in.nonuniform = ::quest_xr::NonUniformSampledEnabled();
  in.max_registers = kNdAfMaxRegs;
  // SH3 (nd_spirv_member.h): a VS-only family whose dynamic vertex reads can reach c0..c11 (shadowzdir_vs0
  // / vs1: the cascade / bone matrices c[C + min(a0, T - 1)]) gets them redirected to the record for x < 12
  // (exact for every index). Such a draw is A-full X only through NdFactsOf's SH3 gate (g_nd_afx_dyn_m0:
  // gta4_quest_nd_sh bit 8, no PS). Only the shadow families (mask bit 3, never a G-buffer run under the
  // default family mask 7) get the redirect: the gate is per draw, not per scope, so a VS-only dyn_m0 draw
  // of any other family (G-buffer class, mask bit 2, which O-SH never samples) stays refused by the prover
  // (no member pipeline: its predicted runs do not open).
  in.redirect_dynamic_m0 = !ps && (f.mask_bits & kNdAfFamilyShadow) != 0;
  in.vs_slim = REXCVAR_GET(gta4_quest_nd_af_vs_slim) != 0;  // VS-SLIM (proven, else the flat VS)
  if (ps) {
    const VkShaderModule stock[12] = {
        ps->early_module,          ps->late_module,          VK_NULL_HANDLE, VK_NULL_HANDLE,
        ps->early_test_modules[0], ps->early_test_modules[1], VK_NULL_HANDLE, VK_NULL_HANDLE,
        ps->colorless_modules[0],  ps->colorless_modules[1],  VK_NULL_HANDLE, VK_NULL_HANDLE};
    for (uint32_t i = 0; i < 12; ++i) f.ps_has[i] = stock[i] != VK_NULL_HANDLE;
    if (f.ps_has[1] && !f.ps_words[1]) return refuse(kNdAfFamWords);
  }
  {
    std::lock_guard<std::mutex> lock(st.mutex);
    st.queue.push_back(family);
  }
  st.cv.notify_one();
  return family;
}

// ------------------------------------------------------------------------ recorder state --
struct Gta4NativeGraphicsSystem::NdAfMemberState {
  struct Entry {
    std::shared_ptr<NdAfFam> family;
    VkPipeline member = VK_NULL_HANDLE, store_stock = VK_NULL_HANDLE, store_member = VK_NULL_HANDLE;
    uint8_t status = kNdAfMpPending;
    bool store_tried = false;
    bool none_dyn = false;  // kNdAfMpNone only for dyn_m0 of a VS-only draw (gate g_nd_afx_dyn_m0 off)
    uint32_t first_frame = 0, next_try = 0, attempts = 0;
    const char* reason = nullptr;
    std::shared_ptr<std::atomic<int32_t>> job;
  };
  std::unordered_map<VkPipeline, Entry> entries;
  uint32_t frame = 0;
  std::array<uint32_t, 4> status_count{};
  uint32_t failed_logs = 0;
  // The last GetOrCreateDrawPipeline of this frame.
  struct Note {
    const NativeCommand* command = nullptr;
    VkPipeline base = VK_NULL_HANDLE;
    Entry* entry = nullptr;
  } note;

  // The open run (live or replay).
  struct Member {
    const NativeCommand* command = nullptr;
    NdAfLiveMember m{};
    uint32_t vbase = 0, vcount = 0;
    VkPipelineLayout ubo_layout = VK_NULL_HANDLE;  // its stock set 2 (O-VS stock draws)
    VkDescriptorSet ubo_set = VK_NULL_HANDLE;
    std::array<uint32_t, 3> ubo_offsets{};
    uint32_t native = UINT32_MAX;  // A G native proven at the head (Run::native_copies index)
  };
  // What the head issue's side-effect loop reads of a proven G native, copied at its proof (its view is one of two
  // alternating objects: nd_af_head.inc step 1 must never read it later).
  struct NativeCopy {
    std::array<VkImageView, kTextureStageCount> views{};
    const NativeShader* ps = nullptr;
    uint32_t icount = 0;
  };
  struct Run {
    bool open = false, replay = false;
    std::vector<const NativeCommand*> predicted;
    std::vector<std::pair<uint32_t, uint32_t>> slots;  // predicted window / slot
    size_t next = 0;
    Entry* entry = nullptr;
    VkPipeline base = VK_NULL_HANDLE;
    uint32_t stream = 0, id_binding = 0, stride = 0;
    std::vector<Member> members;
    uint32_t pixel_offset = 0, shared_offset = 0;
    VkBuffer shared_buffer = VK_NULL_HANDLE;
    // Lean bit 16: accepted members whose binds were deferred; the push constants of the last
    // accepted member when it deferred them (the issue emits them: the earlier merged draw saw
    // them).
    uint32_t deferred = 0;
    bool push_valid = false;
    uint64_t push_layout = 0;
    std::array<uint64_t, 3> push{};
    bool head = false;  // Issued at its head with its proven members (nd_af_head.inc; no O-VS)
    bool shadow = false;  // A run of the sun shadow scope (nd_af_shadow.inc; no O-VS)
    bool refl = false;    // REFL: a run of a reflection capture (nd_af_refl.inc; no O-VS)
    // The prediction's native items (PredRun::nat; empty: command members only) and the copies of the natives proven
    // at the head (Member::native).
    std::vector<NdAfPredNative> predicted_nat;
    std::vector<NativeCopy> native_copies;
  } run;

  // Head issue (nd_af_head.inc): the proven members the record loop's top skips, counters.
  struct Head {
    NdAfHeadSkipper skip;
    // Log window: run heads seen, gated, nothing proven (fallback), head runs, proven members,
    // skipped members, markers between members, O-G entries added, walk stops by reason.
    uint64_t heads = 0, gated = 0, fallback = 0, runs = 0, members = 0, skipped = 0, markers = 0, og_entries = 0;
    // The same of the G-buffer runs (neither a shadow nor a reflection run).
    uint64_t runs_g = 0, members_g = 0, skipped_g = 0;
    std::array<uint64_t, kNdAfHeadWhyCount> why{};
    uint64_t lost = 0;  // session: a command the walk did not allow came first / pending at frame end
    // a8f (gta4_quest_af_consolidate, nd_af_head.h): the last record per run id, the heads declined in
    // consol_frame, window counters (records written, heads declined); nothing is touched while the cvar is 0.
    std::unordered_map<uint64_t, NdAfConsolEntry> consol;
    uint64_t consol_frame = UINT64_MAX;
    uint32_t consol_now = 0;
    uint64_t consol_rec = 0, consol_declined = 0;
    bool shadow = false;  // The pending skipped members belong to a shadow run
    bool refl = false;    // REFL: ... to a reflection run
  } head;

  // Lean bit 16 (NdAfLeanBegin / NdAfLeanEnd): the deferring command, the emitted state at its begin
  // (cache + set 2 tracking), the issue count then.
  struct Lean {
    const NativeCommand* command = nullptr;  // non-null while a command defers
    uint64_t issue_serial = 0;
    decltype(Gta4NativeGraphicsSystem::native_draw_state_cache_) cache;
    VkPipelineLayout ubo_layout = VK_NULL_HANDLE;
    VkDescriptorSet ubo_set = VK_NULL_HANDLE;
    VkCommandBuffer ubo_command_buffer = VK_NULL_HANDLE;
    std::array<uint32_t, 3> ubo_offsets{};
    // the set 2 arenas at the begin (BindUboConstantBanks rewrites a set and drops
    // ubo_bound_layout_ when its arena changed: then the tracking is not restored, only dropped).
    std::array<VkBuffer, 2> ubo_arenas{}, ring_arenas{};
  } lean;
  uint64_t issue_serial = 0;  // NdAfLiveIssue calls (session)

  // O-VS.
  struct Ovs {
    bool objects_tried = false, ok = false;
    NdAfBlockState::Page stock{}, nd{};
    bool unified = false;
    uint32_t counter = 0;
    bool armed = false;      // this frame samples its first issued run
    bool built_this_frame = false;  // store pipelines of one entry were created this frame
    bool pending = false;    // a sample waits for its submission
    // the VS-write -> HOST memory dependency of the pending sample was recorded (at the start of
    // the next frame's command buffer, outside any scope: NdAfMemberLatch); `stamp` is then that
    // submission's.
    bool host_barrier = false;
    uint32_t wait = 0;       // Armed frames without a sample (rotation fallback)
    uint64_t stamp = 0, frame = 0;
    uint32_t words = 0, members = 0;
    uint32_t neg = 0;        // the sample carries negative control `neg` (must FAIL)
    std::vector<NdAfOvsRange> ranges;
    std::shared_ptr<NdAfFam> family;
    bool park = true;        // The sampled family's store modules park Position
    uint64_t samples = 0, vertices = 0, compared = 0, fails = 0, nowrite = 0, empty = 0;
  } ovs;

  // Log window.
  uint64_t frames = 0, live_frames = 0, runs = 0, members = 0, segments = 0, replay_runs = 0,
           replay_members = 0, replay_segments = 0;
  std::array<uint64_t, kNdAfCutCount_> cut{}, no_open{};
  std::array<uint64_t, kNdAfIssueCount> issue{};
  uint64_t lost = 0;  // runs open at the frame end (session)
  uint64_t neg_segments = 0;  // alt 3 segments drawn with a negative control (log window)
  // (FAMILY=7 readiness), per family class (NdAfFamClass; log window): live members drawn, run
  // heads refused by the family gate (not in gta4_quest_nd_runs_family / off for the session).
  std::array<uint64_t, 3> class_members{}, class_head_family{};
};

// DestroyShaderResources (nd_probe.inc NdBdaDestroyModules, after the pipeline compiler stopped).
void Gta4NativeGraphicsSystem::NdAfMemberDestroyModules() {
  if (!nd_af_fam_) return;
  NdAfFamState& st = *nd_af_fam_;
  {
    std::lock_guard<std::mutex> lock(st.mutex);
    st.stop = true;
    st.queue.clear();
  }
  st.cv.notify_all();
  if (st.thread.joinable()) st.thread.join();
  if (st.device) {
    const auto& dfn = st.device->functions();
    for (auto& [key, family] : st.families) {
      NdAfFam& f = *family;
      for (VkShaderModule m : {f.vs, f.store_stock, f.store_member})
        if (m) dfn.vkDestroyShaderModule(st.device->device(), m, nullptr);
      for (VkShaderModule m : f.ps)
        if (m) dfn.vkDestroyShaderModule(st.device->device(), m, nullptr);
    }
  }
  nd_af_fam_.reset();
  if (nd_af_mp_) nd_af_mp_->entries.clear();
  std::lock_guard<std::mutex> lock(g_nd_af_words_mutex);
  g_nd_af_words.clear();
}

void Gta4NativeGraphicsSystem::NdGeomNoteReason(const char* reason) {
  if ((nd_geom_override_ & 1u) && nd_geom_) nd_geom_->reason = reason;
  if (nd_geom_override_ & 14u) nd_af_mp_reason_ = reason;
}

// From NdAfRunsLatch (nd_af_runs.inc): `af_block` = this frame plans runs (gta4_quest_nd_runs >= 1).
void Gta4NativeGraphicsSystem::NdAfMemberLatch(bool af_block) {
  nd_af_mp_frame_ = false;
  nd_af_live_frame_ = false;
  nd_af_live_open_ = false;
  nd_af_replay3_ = false;
  native_draw_state_cache_.SetDeferring(false);  // Never across frames (NdAfLeanEnd clears it)
  if (!af_block) [[likely]] {
    if (nd_af_mp_) {
      nd_af_mp_->run = {};
      nd_af_mp_->lean.command = nullptr;
      nd_af_mp_->head.skip.Clear();
    }
    return;
  }
  if (!nd_af_mp_) nd_af_mp_ = std::make_shared<NdAfMemberState>();
  NdAfMemberState& s = *nd_af_mp_;
  ++s.frame;
  s.run = {};
  s.note = {};
  s.lean.command = nullptr;
  s.head.skip.Clear();  // (never pending across frames: NdAfMemberEndFrame)
  NdAfOvsCollect();
  // a fence wait covers device access only -- the store VS's writes reach the host through a
  // memory dependency with dstStage HOST / HOST_READ (spec, "Host access"; every other ND
  // readback records one; the PC test nd_af_ovs_gpu.cpp did, the game did not: it read all-zero
  // buffers, which this alone could explain). The store draws are recorded inside a rendering
  // scope, where no HOST barrier is allowed, so the frame after the sample records it first
  // thing (NdLatch runs before the first command, outside any scope, into the frame command
  // buffer command_buffer_ = RecordNativeFrame's) and the sample is read once THIS submission
  // completed (barriers order every earlier submission's writes on the queue).
  if (s.ovs.pending && !s.ovs.host_barrier && command_buffer_ && nd_af_block_) {
    VkMemoryBarrier host{};
    host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    static_cast<ui::vulkan::VulkanProvider*>(provider_.get())->vulkan_device()->functions().vkCmdPipelineBarrier(
        command_buffer_, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr,
        0, nullptr);
    s.ovs.host_barrier = true;
    s.ovs.stamp = nd_af_block_->cache.stamp;  // this frame's submission (NdAfBlockLatch ran first)
  }
  const bool window = nd_af_window_ready_ && nd_window_ring_.mapping && nd_pipeline_layout_ &&
                      nd_af_runs_ && nd_af_runs_->window_on;
  nd_af_mp_frame_ = window;
  if (!window) return;
  const uint32_t attribution = REXCVAR_GET(gta4_native_debug_gpu_attribution);
  // An O-G alt 4 sample frame (g_nd_af_og_live, NdOgLatch ran before this latch) keeps the live
  // path: it is A, the reference the old-path replay B is compared with.
  const bool live = REXCVAR_GET(gta4_quest_nd_runs) >= 2 && NdBdaFixMode() == 1 &&
                    REXCVAR_GET(gta4_quest_nd_runs_family) != 0 && (!nd_og_frame_ || g_nd_af_og_live) &&
                    !nd_r3_oracle_frame_ && !nd_cull_frame_ && !nd_e9_frame_ && !nd_r7_frame_ &&
                    !g_quest_debug_draw.index_cap && (attribution == 0 || attribution == 1) &&
                    !occ_split_unmerge_;  // STEP 0 bit 8 (quest/occ/occ_split_rec.inc): one draw per DIP
  nd_af_live_frame_ = live;
  if (live) ++s.live_frames;
  const uint32_t period = REXCVAR_GET(gta4_quest_nd_af_ovs);
  // Armed every `period` frames and until a run was sampled (its family needs store pipelines).
  s.ovs.built_this_frame = false;
  if (!period) {
    s.ovs.armed = false;
    s.ovs.wait = 0;
  } else if (s.ovs.armed) {
    ++s.ovs.wait;  // Armed since an earlier frame (no run of the preferred families yet)
  } else if (!s.ovs.pending && ++s.ovs.counter >= period) {
    s.ovs.counter = 0;
    s.ovs.wait = 0;
    s.ovs.armed = NdAfOvsObjects();
  }
}

// GetOrCreateDrawPipeline (nd_af_mp_frame_, not prewarm): the member pipeline of this draw's
// pipeline, compiled in the background once its family is ready.
void Gta4NativeGraphicsSystem::NdAfMemberPipelineNote(const NativeCommand& command, VkPipeline base,
                                                      uint32_t primitive_type,
                                                      const NativeRenderingTarget& target,
                                                      uint32_t user_pointer_stride,
                                                      bool primitive_restart_enable) {
  NdAfMemberState& s = *nd_af_mp_;
  s.note = {};
  if (command.type != CommandType::kDrawIndexedPrimitive || nd_geom_override_) return;
  NdAfCpuScope timer(kAfcPnote);  // (nd_af_cpu.inc)
  auto [it, inserted] = s.entries.try_emplace(base);
  NdAfMemberState::Entry& e = it->second;
  // SH3 (nd_masks.inc g_nd_afx_dyn_m0): an entry refused only for dyn_m0 of a VS-only draw while the
  // gate was off (e.g. the shadow pipelines seen before gta4_quest_nd_sh bit 8 was set) is decided again
  // once it is on -- else the shadow families would stay "none" for the session.
  if (!inserted && e.none_dyn && e.status == kNdAfMpNone && g_nd_afx_dyn_m0.load(std::memory_order_relaxed))
      [[unlikely]] {
    --s.status_count[kNdAfMpNone];
    e = NdAfMemberState::Entry{};
    inserted = true;
  }
  if (inserted) {
    e.first_frame = e.next_try = s.frame;
    const NdDrawFacts facts = NdFactsOf(command);
    if (!(facts.family & 4u) || primitive_type != uint32_t(xenos::PrimitiveType::kTriangleList) ||
        primitive_restart_enable || target.temporal_shader) {
      e.status = kNdAfMpNone;
      // Only while the gate is OFF: a VS-only dyn_m0 draw refused with the gate on (e.g. afx_maxregs)
      // would otherwise be reset and re-decided (NdFactsOf) on every note of the session.
      e.none_dyn = !(facts.family & 4u) && facts.refuse == kNdRefuseDynM0 &&
                   !command.pipeline_state->pixel_shader_resource &&
                   !g_nd_afx_dyn_m0.load(std::memory_order_relaxed);
      ++s.status_count[kNdAfMpNone];
    } else {
      e.family = NdAfFamilyOf(command);
      if (!e.family) {
        e.status = kNdAfMpNone;
        ++s.status_count[kNdAfMpNone];
      } else {
        ++s.status_count[kNdAfMpPending];
      }
    }
  }
  if (e.status == kNdAfMpNone) return;
  s.note.command = &command;
  s.note.base = base;
  s.note.entry = &e;
  // O-VS: the store variants, synchronously (an oracle frame), once per entry.
  // (One entry per armed frame: the store pipelines are created synchronously.)
  if (e.status == kNdAfMpReady && s.ovs.armed && !e.store_tried && !s.ovs.built_this_frame &&
      !e.family->session_off && (e.family->mask_bits & REXCVAR_GET(gta4_quest_nd_runs_family))) {
    e.store_tried = true;
    s.ovs.built_this_frame = true;
    if (NdAfOvsModules(*e.family)) {
      nd_af_mp_family_ = e.family.get();
      nd_geom_override_ = 8;
      e.store_stock = GetOrCreatePipeline(*command.pipeline_state, command.fixed_function_state,
                                          primitive_type, target, user_pointer_stride,
                                          primitive_restart_enable, false);
      nd_geom_override_ = 14;
      e.store_member = GetOrCreatePipeline(*command.pipeline_state, command.fixed_function_state,
                                           primitive_type, target, user_pointer_stride,
                                           primitive_restart_enable, false);
      nd_geom_override_ = 0;
      nd_af_mp_family_ = nullptr;
    }
  }
  if (e.status != kNdAfMpPending || int32_t(s.frame - e.next_try) < 0) return;
  NdAfFam& f = *e.family;
  const uint8_t fs = f.status.load(std::memory_order_acquire);
  if (fs == kNdAfMpPending) return;
  uint8_t status = kNdAfMpPending;
  int32_t vk_result = kNdAfMpJobUnset;
  if (fs == kNdAfMpFailed) {
    status = kNdAfMpFailed;
    e.reason = "family";
  } else {
    e.next_try = s.frame + kNdAfMpRetryFrames;
    ++e.attempts;
    if (!e.job) e.job = std::make_shared<std::atomic<int32_t>>(kNdAfMpJobUnset);
    vk_result = e.job->load(std::memory_order_acquire);
    if (vk_result != kNdAfMpJobUnset && vk_result != VK_SUCCESS) {
      status = kNdAfMpFailed;
      e.reason = "vkCreateGraphicsPipelines";
    } else {
      nd_af_mp_reason_ = nullptr;
      nd_af_mp_job_ = e.job;
      nd_af_mp_family_ = e.family.get();
      nd_geom_override_ = 6;
      const VkPipeline member = GetOrCreatePipeline(*command.pipeline_state, command.fixed_function_state,
                                                    primitive_type, target, user_pointer_stride,
                                                    primitive_restart_enable, false);
      nd_geom_override_ = 0;
      nd_af_mp_family_ = nullptr;
      nd_af_mp_job_.reset();
      if (member) {
        e.member = member;
        status = kNdAfMpReady;
      } else if (nd_af_mp_reason_ && std::strcmp(nd_af_mp_reason_, "queue-full") != 0) {
        status = kNdAfMpFailed;
        e.reason = nd_af_mp_reason_;
      } else if (s.frame - e.first_frame >= kNdAfMpGiveUpFrames) {
        status = kNdAfMpFailed;
        e.reason = "never-compiled";
      }
      vk_result = e.job->load(std::memory_order_acquire);
    }
  }
  if (status == kNdAfMpFailed && fs != kNdAfMpFailed && s.failed_logs < 32) {
    ++s.failed_logs;
    NdLog(fmt::format("af-member pipeline failed vs={:016X} ps={:016X} reason={} vk_result={} attempts={}",
                      f.vs_hash, f.ps_hash, e.reason ? e.reason : "?",
                      vk_result == kNdAfMpJobUnset ? std::string("none") : std::to_string(vk_result),
                      e.attempts));
  }
  if (status != kNdAfMpPending) {
    --s.status_count[kNdAfMpPending];
    ++s.status_count[status];
    e.status = status;
  }
}

// GetOrCreatePipeline (key.nd_geom_variant & 14), after the create info is complete: the member
// modules, the nd layout and the ID stream (6); the store variants (8 stock VS, 14 member VS) with
// no fragment stage and either PARK (rasterized, nothing written) or rasterizer discard.
// False: no pipeline (reason noted).
bool Gta4NativeGraphicsSystem::NdAfMemberPipelineInfo(
    uint8_t variant, const NativePipelineState& state, VkGraphicsPipelineCreateInfo& info,
    std::array<VkPipelineShaderStageCreateInfo, 2>& stages,
    std::vector<VkVertexInputBindingDescription>& bindings,
    std::vector<VkVertexInputAttributeDescription>& attributes) {
  NdAfFam* f = nd_af_mp_family_;
  const auto fail = [this](const char* reason) {
    nd_af_mp_reason_ = reason;
    return false;
  };
  if (!f || f->status.load(std::memory_order_acquire) != kNdAfMpReady) return fail("family-pending");
  const NativeShader* vs = state.vertex_shader_resource;
  const NativeShader* ps = state.pixel_shader_resource;
  if (!vs || vs->hash != f->vs_hash || (ps ? ps->hash : 0) != f->ps_hash) return fail("family-shaders");
  const bool member = (variant & 6u) != 0;
  const bool store = (variant & 8u) != 0;
  if (info.stageCount < 1 || stages[0].module != vs->early_module) return fail("vs-module");
  if (store) {
    const VkShaderModule module = member ? f->store_member : f->store_stock;
    if (!module) return fail("store-module");
    stages[0].module = module;
    info.stageCount = 1;  // no fragment stage
    // (The create-info structs are GetOrCreatePipeline's locals, built for this one pipeline.)
    auto* rasterization = const_cast<VkPipelineRasterizationStateCreateInfo*>(info.pRasterizationState);
    if (!f->store_park) {
      rasterization->rasterizerDiscardEnable = VK_TRUE;  // mode 1 (nothing stored on Adreno)
    } else {
      // PARK: the parked primitives are rasterized (visible in a bin: the storing VS runs there)
      // and write nothing: no fragment stage, colour write mask 0, blending off, depth / stencil
      // / depth-bounds test and writes off, no culling (a parked triangle may face away).
      rasterization->rasterizerDiscardEnable = VK_FALSE;
      rasterization->cullMode = VK_CULL_MODE_NONE;
      rasterization->depthBiasEnable = VK_FALSE;
      rasterization->depthClampEnable = VK_FALSE;
      rasterization->polygonMode = VK_POLYGON_MODE_FILL;
      auto* depth = const_cast<VkPipelineDepthStencilStateCreateInfo*>(info.pDepthStencilState);
      if (!depth) return fail("park-depth");
      depth->depthTestEnable = depth->depthWriteEnable = VK_FALSE;
      depth->stencilTestEnable = depth->depthBoundsTestEnable = VK_FALSE;
      if (auto* blend = const_cast<VkPipelineColorBlendStateCreateInfo*>(info.pColorBlendState)) {
        auto* attachments = const_cast<VkPipelineColorBlendAttachmentState*>(blend->pAttachments);
        for (uint32_t i = 0; attachments && i < blend->attachmentCount; ++i) {
          attachments[i].blendEnable = VK_FALSE;
          attachments[i].colorWriteMask = 0;
        }
      }
    }
  } else {
    stages[0].module = f->vs;
  }
  // REFL override fix: the fragment stage must be one of the PS's STOCK modules for every member pipeline,
  // with a PS record or without (then it stays as is): the family's masks / record list / link read sets
  // describe the stock modules only, and a pipeline that selected a native override (a modern-only one
  // passes NdAfFamilyOf, nd_masks.inc NdOverrideStockable) runs other code.
  if (!store && info.stageCount >= 2 && ps) {
    const VkShaderModule stock[12] = {
        ps ? ps->early_module : VK_NULL_HANDLE,          ps ? ps->late_module : VK_NULL_HANDLE,
        VK_NULL_HANDLE,                                  VK_NULL_HANDLE,
        ps ? ps->early_test_modules[0] : VK_NULL_HANDLE, ps ? ps->early_test_modules[1] : VK_NULL_HANDLE,
        VK_NULL_HANDLE,                                  VK_NULL_HANDLE,
        ps ? ps->colorless_modules[0] : VK_NULL_HANDLE,  ps ? ps->colorless_modules[1] : VK_NULL_HANDLE,
        VK_NULL_HANDLE,                                  VK_NULL_HANDLE};
    uint32_t index = UINT32_MAX;
    for (uint32_t i = 0; i < 12 && index == UINT32_MAX; ++i)
      if (stock[i] && stock[i] == stages[1].module) index = i;
    if (index == UINT32_MAX) return fail("ps-module");
    if (f->family.ps_record) {
      if (!f->ps[index]) return fail("ps-module");
      stages[1].module = f->ps[index];
    }
  }
  // SH3 (nd_af_shadow.inc NdAfShPipelineSpan): a shadow family's pipelines (member and O-VS store
  // variants: all read blocks) read compact (position-only) blocks: the member stream's binding stride
  // becomes the span and its attribute offsets move by -off (nd_af_shadow_plan.h NdShSpanOf), checked
  // against the feed's span of the same state (no pipeline on a mismatch).
  if ((f->mask_bits & kNdAfFamilyShadow) && !NdAfShPipelineSpan(state, bindings, attributes)) return fail("sh-span");
  if (member) {
    // The merged draw's firstInstance is q - j + 65536: an instance-rate binding (the
    // default-vertex binding 15 for VS inputs the declaration lacks: upload_buffer_ at offset 0)
    // would be fetched 65536+ records into its buffer instead of record 0. Refused.
    for (const auto& b : bindings)
      if (b.inputRate != VK_VERTEX_INPUT_RATE_VERTEX) return fail("instance-binding");
    uint32_t used = 0;
    for (const auto& b : bindings) used |= b.binding < 32 ? 1u << b.binding : 0u;
    const uint32_t id_binding = NdAfIdBinding(used);
    if (id_binding == UINT32_MAX) return fail("id-binding");
    for (const auto& a : attributes)
      if (a.location == f->family.location_id) return fail("id-location");
    bindings.push_back({id_binding, 2, VK_VERTEX_INPUT_RATE_VERTEX});
    attributes.push_back({f->family.location_id, id_binding, VK_FORMAT_R16_UINT, 0});
    auto* vertex = const_cast<VkPipelineVertexInputStateCreateInfo*>(info.pVertexInputState);
    vertex->vertexBindingDescriptionCount = uint32_t(bindings.size());
    vertex->pVertexBindingDescriptions = bindings.data();
    vertex->vertexAttributeDescriptionCount = uint32_t(attributes.size());
    vertex->pVertexAttributeDescriptions = attributes.data();
    if (!nd_pipeline_layout_) return fail("nd-layout");
    info.layout = nd_pipeline_layout_;
  }
  return true;
}

// The ID binding of a member pipeline made from `state` (as NdAfMemberPipelineInfo chose it).
uint32_t Gta4NativeGraphicsSystem::NdAfIdBindingOf(const NativePipelineState& state) const {
  std::array<bool, kVertexStreamCount> required{};
  if (!GetRequiredVertexStreams(state, required)) return UINT32_MAX;
  uint32_t used = 0;
  for (uint32_t i = 0; i < kVertexStreamCount && i < 32; ++i)
    if (required[i]) used |= 1u << i;
  return NdAfIdBinding(used);
}

// ------------------------------------------------------------------------------ live run --
namespace {
inline VkBuffer NdAfBufferOfIdentity(uint64_t identity) {
  return reinterpret_cast<VkBuffer>(static_cast<uintptr_t>(identity));
}
}  // namespace

// Binds nd_window_sets_[slot] at set 2 (window, PS ring offset, shared offset).
bool Gta4NativeGraphicsSystem::NdAfBindWindowSet(VkCommandBuffer command_buffer, uint32_t window,
                                                 uint32_t pixel_offset, uint32_t shared_offset) {
  const uint32_t slot = active_frame_slot_;
  if (slot >= nd_window_sets_.size() || !nd_window_sets_[slot]) return false;
  return NdAfBindWindowSetOn(command_buffer, nd_window_sets_[slot], nd_window_set_shared_buffers_[slot], window,
                             pixel_offset, shared_offset);
}

// The body of NdAfBindWindowSet for any set on nd_ubo_set_layout_ (S1's own window sets, quest/ndp/ndp_sh.inc):
// binding 2 (the slot's arena, the shared constants) is rewritten when the arena's buffer is not the one
// `shared_cache` says the set holds, then the set is bound at set 2 with {window, PS offset, shared offset}.
// NdAfBindWindowSet calls it with nd_window_sets_[slot] and its cache: the same calls as before.
bool Gta4NativeGraphicsSystem::NdAfBindWindowSetOn(VkCommandBuffer command_buffer, VkDescriptorSet set,
                                                   VkBuffer& shared_cache, uint32_t window, uint32_t pixel_offset,
                                                   uint32_t shared_offset) {
  const uint32_t slot = active_frame_slot_;
  if (!set) return false;
  const NativeFrameConstantArena& arena = frame_constant_arenas_[slot];
  if (!arena.storage.buffer) return false;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  if (shared_cache != arena.storage.buffer) {
    // Same rule as worker_ring_ubo_sets_ (nd_af_window.inc NdAfSelfTestBind).
    VkDescriptorBufferInfo shared_info{arena.storage.buffer, 0, sizeof(NativeSharedConstants)};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set;
    write.dstBinding = 2;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    write.pBufferInfo = &shared_info;
    dfn.vkUpdateDescriptorSets(vulkan_device->device(), 1, &write, 0, nullptr);
    shared_cache = arena.storage.buffer;
  }
  const std::array<uint32_t, 3> offsets = {window, pixel_offset, shared_offset};
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, nd_pipeline_layout_,
                              kDescriptorSetCount, 1, &set, uint32_t(offsets.size()), offsets.data());
  return true;
}

namespace {
// The block position of a member key: continuing the previous member's block when it can, else the
// newest index entry whose block exists (the live branch of NdAfLivePosition; the head proof,
// nd_af_head.inc). `b`: NdAfBlockState (deduced).
template <typename Blocks>
bool NdAfPositionOfKey(const Blocks& b, uint64_t key, bool has_prev, uint64_t prev_block, uint32_t prev_j,
                       uint64_t& block, uint32_t& j) {
  if (has_prev) {
    const auto pb = b.cache.blocks.find(prev_block);
    if (pb != b.cache.blocks.end() && prev_j + 1 < pb->second.keys.size() && pb->second.keys[prev_j + 1] == key) {
      block = prev_block;
      j = prev_j + 1;
      return true;
    }
  }
  const auto found = b.cache.index.find(key);
  if (found == b.cache.index.end() || found->second.empty()) return false;
  for (auto it = found->second.rbegin(); it != found->second.rend(); ++it) {
    if (!b.cache.blocks.count(it->first)) continue;
    block = it->first;
    j = it->second;
    return true;
  }
  return false;
}
// SDC (quest/sdc/sdc_bfast.h, gta4_quest_sdc 8388608): NdAfPositionOfKey with the block map asked through the side
// table, and the found block's address with the answer (`blk` = &b.cache.blocks.at(block)).
// Off: the same map lookups as above.
template <typename Blocks>
bool NdAfPositionOfKeyFast(Blocks& b, uint64_t key, bool has_prev, uint64_t prev_block, uint32_t prev_j,
                           uint64_t& block, uint32_t& j, NdAfBlock*& blk) {
  if (has_prev) {
    NdAfBlock* const pb = quest_sdc_bfast::Find(b.fast, b.cache.blocks, b.cache.evict_epoch, prev_block);
    if (pb && prev_j + 1 < pb->keys.size() && pb->keys[prev_j + 1] == key) {
      block = prev_block;
      j = prev_j + 1;
      blk = pb;
      return true;
    }
  }
  const auto found = b.cache.index.find(key);
  if (found == b.cache.index.end() || found->second.empty()) return false;
  for (auto it = found->second.rbegin(); it != found->second.rend(); ++it) {
    NdAfBlock* const p = quest_sdc_bfast::Find(b.fast, b.cache.blocks, b.cache.evict_epoch, it->first);
    if (!p) continue;
    block = it->first;
    j = it->second;
    blk = p;
    return true;
  }
  return false;
}
}  // namespace

// The block position of a member: replay = the feed's plan of this frame; live = the cache.
bool Gta4NativeGraphicsSystem::NdAfLivePosition(const NativeCommand& command, bool replay, bool has_prev,
                                                uint64_t prev_block, uint32_t prev_j, uint64_t& block,
                                                uint32_t& j, uint32_t& stream, uint8_t& cut) {
  NdAfBlockState& b = *nd_af_block_;
  cut = kNdAfCutKey;
  if (replay) {
    const auto found = b.placed.find(&command);
    if (found == b.placed.end()) return false;
    block = found->second.block;
    j = found->second.j;
    stream = found->second.stream;
    return b.cache.blocks.count(block) != 0;
  }
  // Live: the feed noted this member right before (NdAfBlockNoteSources).
  if (b.run.empty() || b.run.back().command != &command || b.run.back().why != kNdAfWhyOk) return false;
  const NdAfBlockState::Member& m = b.run.back();
  stream = m.stream;
  return NdAfPositionOfKey(b, m.key, has_prev, prev_block, prev_j, block, j);
}

// Is `command` (at the hook, its stock state bound) an acceptable member of the open run? On
// success the member is appended and its L_sh slots are written.
uint8_t Gta4NativeGraphicsSystem::NdAfLiveAccept(const NativeCommand& command,
                                                 const NativeRenderingTarget& target,
                                                 uint32_t drawn_count, VkPipeline pipeline) {
  NdAfCpuScope timer(kAfcAccept);  // (nd_af_cpu.inc)
  ND_CMD_TOUCH(kNdTouchAccept);  // A5 (nd_rec1.h)
  NdAfMemberState& s = *nd_af_mp_;
  NdAfMemberState::Run& run = s.run;
  NdAfMemberState::Entry* e = s.note.command == &command ? s.note.entry : nullptr;
  if (!e || s.note.base != pipeline || e->status != kNdAfMpReady || !e->member) return kNdAfCutPipeline;
  if (!run.members.empty() && pipeline != run.base) return kNdAfCutPipeline;
  NdAfFam& f = *e->family;
  // A shadow run takes only the shadow families (bit 3, implied by gta4_quest_nd_sh bit 8).... and a
  // G-buffer-class run never takes them, whatever gta4_quest_nd_runs_family says: their member pipelines
  // read COMPACT blocks (NdAfShPipelineSpan) and only a shadow-class feed builds compact blocks
  // (nd_af_block.inc NoteSources), so a shadow family in a G-buffer run (family mask with bit 3, a "shadow"
  // VS without PS classified G-buffer) would fetch whole-vertex blocks at the span stride. REFL
  // (nd_af_refl.inc): a reflection run takes gta4_quest_refl_family (never the shadow families).
  const uint32_t family_mask =
      run.shadow  ? kNdAfFamilyShadow
      : run.refl ? NdAfRfFamilyMask()
                 : (REXCVAR_GET(gta4_quest_nd_runs_family) & ~kNdAfFamilyShadow);
  if (f.session_off || !(f.mask_bits & family_mask)) {
    // Per class (live heads only: an O-G alt 3 replay's refusals are not the live path's).
    if (run.members.empty() && !run.replay && !run.shadow && !run.refl) ++s.class_head_family[NdAfFamClass(f.mask_bits)];
    return kNdAfCutFamily;
  }
  // A water-surface PS has its water query begun before its draw and ended after it: as a member
  // (a head included: the loop top only sees non-head members) its skipped draw would leave the
  // query empty (water "hidden" -> the reflection pass dropped).
  if (const NativeShader* ps = command.pipeline_state->pixel_shader_resource; ps && ps->water_surface)
    return kNdAfCutWater;
  // Window slot (the prediction's).
  const size_t at = run.next;
  if (at >= run.slots.size()) return kNdAfCutWindow;
  const auto [window, q] = run.slots[at];
  if (!run.members.empty() &&
      !NdAfLiveWindowContinues(false, run.members.back().m.window, run.members.back().m.q, window, q))
    return kNdAfCutWindow;
  if (uint64_t(window) + kNdAfRingWindowBytes > nd_window_ring_.capacity ||
      kNdAfWinRecords + (uint64_t(q) + 1) * f.list.size() * 16 > kNdAfRingWindowBytes)
    return kNdAfCutWindow;
  // The bound set 2: the worker ring's set (PS bank in the ring) with the draw layout.
  const uint32_t slot = active_frame_slot_;
  if (ubo_bound_layout_ != pipeline_layout_ || slot >= worker_ring_ubo_sets_.size() ||
      !worker_ring_ubo_sets_[slot] || ubo_bound_set_ != worker_ring_ubo_sets_[slot] ||
      slot >= nd_window_sets_.size() || !nd_window_sets_[slot] ||
      !frame_constant_arenas_[slot].storage.buffer)
    return kNdAfCutRing;
  const auto& stencil = native_draw_state_cache_.last_stencil();
  if (!stencil) return kNdAfCutStencil;
  uint64_t block = 0;
  uint32_t j = 0, stream = 0;
  uint8_t cut = kNdAfCutNone;
  const bool has_prev = !run.members.empty();
  {
    NdAfCpuScope pos_timer(kAfcAccPos);
    if (!NdAfLivePosition(command, run.replay, has_prev, has_prev ? run.members.back().m.block : 0,
                          has_prev ? run.members.back().m.j : 0, block, j, stream, cut))
      return cut;
  }
  NdAfBlockState& b = *nd_af_block_;
  NdAfBlock& blk = b.cache.blocks.at(block);
  if (j >= blk.icount.size() || drawn_count != blk.icount[j] || blk.layout.stride == 0) return kNdAfCutCount;
  // The block's vertex stride is the one the member pipeline reads (the compact span of
  // nd_af_shadow_plan.h NdShSpanOf, or the whole vertex): checked at the head, equal for every member.
  if (run.shadow && (run.members.empty() ? !NdAfShStrideOk(*command.pipeline_state, stream, blk.layout.stride)
                                         : blk.layout.stride != run.stride)) [[unlikely]]
    return kNdAfCutCount;
  if (!b.allocs.count(blk.alloc)) return kNdAfCutKey;
  NdAfCpuScope idb_timer(kAfcAccIdb);
  const uint32_t id_binding = NdAfIdBindingOf(*command.pipeline_state);
  idb_timer.Stop();
  if (id_binding == UINT32_MAX || stream >= kNdAfMaxIdBinding) return kNdAfCutCount;
  if (!run.members.empty() && (stream != run.stream || id_binding != run.id_binding)) return kNdAfCutCount;
  NdAfMemberState::Member m;
  m.command = &command;
  m.m.block = block;
  m.m.j = j;
  m.m.window = window;
  m.m.q = q;
  m.m.ibase = blk.ibase[j];
  m.m.icount = blk.icount[j];
  m.m.stencil = *stencil;
  m.vbase = blk.vbase[j];
  m.vcount = blk.vcount[j];
  if (!NdAfLiveAcceptable(m.m)) return kNdAfCutCount;
  // The recorder's part of the record: L_sh after this member's own bind.
  std::array<uint8_t, sizeof(NativeSharedConstants)> sh{};
  {
    NdAfCpuScope sh_timer(kAfcAccSh);
    if (g_nd_af_lean & kNdAfLeanSh) {
      // Lean bit 4 (nd_af_lean.inc NdAfLshBytes): the L_sh registers from the observe-mode key (its
      // LOD biases) and the command's index arrays, without the full fill; the same failure
      // conditions as NdAfRunsShared.
      if (!command.pipeline_state || !command.shader_state || !provider_) return kNdAfCutRing;
      NativeSharedConstantSemanticKey key{};
      bool compact = false;
      if (!BuildSharedConstantKey(command, target, target.width, target.height, target.logical_width,
                                  target.logical_height, target.samples,
                                  REXCVAR_GET(gta4_quest_compact_shared_key), true, key, compact))
        return kNdAfCutRing;
      NdAfLshBytes(key, command, sh.data());
    } else if (!NdAfRunsShared(command, target, sh.data())) {
      return kNdAfCutRing;
    }
    NdAfWriteSlots(nd_window_ring_.mapping + window, q, f.list, 2, sh.data(), uint32_t(sh.size()));
  }
  m.ubo_layout = ubo_bound_layout_;
  m.ubo_set = ubo_bound_set_;
  m.ubo_offsets = ubo_bound_offsets_;
  if (run.members.empty()) {
    run.entry = e;
    run.base = pipeline;
    run.stream = stream;
    run.id_binding = id_binding;
    run.stride = blk.layout.stride;
  }
  run.pixel_offset = ubo_bound_offsets_[1];
  run.shared_offset = ubo_bound_offsets_[2];
  // Lean bit 16: a deferring member's push constants were not emitted (NdAfLeanBegin); the issue
  // emits the last accepted member's, as the earlier merged draw had them bound.
  run.push_valid = false;
  if (s.lean.command == &command) {
    ++run.deferred;
    ++g_nd_af_lean_counts.deferred;
    run.push_valid = native_draw_state_cache_.last_push(run.push_layout, run.push);
  }
  // The blocks this frame draws from stay (LRU) and live until this submission completed.
  blk.last_use = b.cache.frame;
  blk.gpu_last_use = std::max(blk.gpu_last_use, b.cache.stamp);
  run.members.push_back(m);
  ++run.next;
  return kNdAfCutNone;
}

// SDC SR1 step 1 (quest/sdc/sdc_item_capture.inc; gta4_quest_sdc bit 1024, count only): the recorded frame the
// shadow item table counts by, and one tagged draw as the A-full code decided it.
uint64_t Gta4NativeGraphicsSystem::SdcItemFrame() const {
  return nd_af_block_ ? uint64_t(nd_af_block_->cache.frame) : uint64_t(diagnostic_submitted_frame_);
}
void Gta4NativeGraphicsSystem::SdcItemTap(const NativeCommand& c, uint8_t cls, VkPipeline pipeline, const void* entry,
                                          uint64_t key, bool vc, const void* live_member, uint32_t vbase,
                                          uint32_t vcount, const uint32_t* lod) {
  const NativeShader* vs = c.pipeline_state ? c.pipeline_state->vertex_shader_resource : nullptr;
  const NativeShader* ps = c.pipeline_state ? c.pipeline_state->pixel_shader_resource : nullptr;
  const uint8_t* ring = c.worker_ring_serial == recording_ring_serial_ &&
                                worker_ring_valid_.load(std::memory_order_acquire) && worker_constant_ring_.buffer
                            ? worker_constant_ring_.mapping
                            : nullptr;
  QuestSdcItemNote(c, cls, SdcItemFrame(), uint64_t(pipeline), entry, key, vc,
                   static_cast<const NdAfLiveMember*>(live_member), vbase, vcount, lod, size_t(kShaderTextureCount),
                   ring, vs, ps, vs ? size_t(NativeConstantUploadPrefix(vs, kVertexConstantsSize)) : size_t(0),
                   ps ? size_t(NativeConstantUploadPrefix(ps, kPixelConstantsSize)) : size_t(0));
}

// RecordIndexedPrimitive, right before the old path's vkCmdDrawIndexed (nd_af_live_frame_ or an
// alt 3 replay): true = this member's draw is taken by the run (skip it).
bool Gta4NativeGraphicsSystem::NdAfLiveDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                                            const NativeRenderingTarget& target, uint32_t drawn_count,
                                            VkPipeline pipeline, VkBuffer index_buffer,
                                            VkDeviceSize index_offset, VkIndexType index_type) {
  if (!nd_af_mp_ || !nd_af_block_ || !nd_af_runs_) return false;
  NdAfCpuScope timer(kAfcLive);  // (nd_af_cpu.inc)
  NdAfMemberState& s = *nd_af_mp_;
  NdAfMemberState::Run& run = s.run;
  // SDC SR1 step 1 (count only; never in an O-G replay, which records a command a second time): this tagged
  // draw's class, with the feed's member key when the feed noted it.
  const bool sdc_item = command.quest_sdc_item != 0 && !nd_af_replay3_;
  const auto sdc_tap = [&](uint8_t cls, const NdAfMemberState::Member* member, const void* entry) {
    const NdAfBlockState& feed = *nd_af_block_;
    const uint64_t key = !feed.run.empty() && feed.run.back().command == &command ? feed.run.back().key : 0;
    SdcItemTap(command, cls, pipeline, entry, key, false, member ? &member->m : nullptr, member ? member->vbase : 0,
               member ? member->vcount : 0, nullptr);
  };
  if (!run.open) {
    if (lane_m20_r_) [[unlikely]] LaneM20LiveHead(command);  // quest/lane/lane_m20.inc
    // A head the S9 prediction saw (n >= 2 with window slots)?
    const auto found = nd_af_runs_->pred_runs.find(&command);
    if (found == nd_af_runs_->pred_runs.end() || found->second.members.size() < 2) {
      // SDC SR1 step 2b (quest/sdc/sdc_memo.inc): the old body is drawing a solo native -- its head facts are learned
      // / compared here, where its stock binds are done and the feed has noted it.
      if (sdc_solo_cur_) [[unlikely]] SdcSoloLearn(command, target, pipeline);
      if (sdc_item) [[unlikely]] {
        // (lone_ready: its member pipeline exists and its family is one the live path takes - only the run is missing)
        const NdAfMemberState::Entry* const entry =
            s.note.command == &command && s.note.base == pipeline ? s.note.entry : nullptr;
        const bool ready = entry && entry->status == kNdAfMpReady && entry->member && entry->family &&
                           !entry->family->session_off &&
                           (entry->family->mask_bits & REXCVAR_GET(gta4_quest_nd_runs_family) & ~kNdAfFamilyShadow);
        sdc_tap(ready ? quest_sdc_item::kLoneReady : quest_sdc_item::kLone, nullptr, nullptr);
        // Where this draw's look-ahead stopped (nd_af_runs.inc: pred_head / pred_stop / pred_link).
        const NdAfRunsState& runs = *nd_af_runs_;
        QuestSdcItemLone(command.quest_sdc_item, SdcItemFrame(),
                         runs.pred_head != &command ? 0u
                         : runs.pred_stop == kNdAfStopLink ? 16u + runs.pred_link
                         : runs.pred_stop == kNdAfStopNone ? 15u
                                                           : uint32_t(runs.pred_stop));
      }
      return false;
    }
    // Per-frame fallback, fresh: g_nd_r3.old_path is decided at record time (NdR3PlanFrame, before
    // the first command) from the diagnostic / probe / fire / phone conditions and the O-V, L-a, O-G
    // and R3-oracle frames -- NdAfMemberLatch runs before NdR3Latch and cannot see this frame's R3
    // oracle, and it knows none of the diagnostic captures that record after a draw. live oracle: an
    // O-G alt 4 sample frame is an old-path frame of R3 (nd_og_frame_) but its visible path IS the
    // live path (A); the gate opens for it alone -- not when another old-path reason holds as well
    // (O-V, L-a, probes, the R3 oracle; a diagnostic draw clears g_nd_af_og_live in NdOgCheck, and
    // that sample is skipped as `diag`).
    // NdR3PlanFrame's `diag` (the record loop's frame-level diagnostic conditions) is folded into
    // g_nd_r3.old_path and not visible here. NdOgCheck's per-draw diag covers diagnostic_frame,
    // legacy_diagnostics, force_content_probe, fire_images_ and phone trace `enabled` at the frame's
    // first draw (before any head); the rest of `diag` is tested here: fire_frame_, GPU breadcrumbs,
    // phone trace readbacks, native-probe diagnostics.
    // Any of them ends the live path for the whole sample frame (the sample is then skipped
    // `live-off` at V: A would hold no merged run).
    if (g_nd_af_og_live &&
        (!nd_og_frame_ || nd_ov_frame_ || nd_la_oracle_frame_ || nd_probe_armed_ || nd_r3_oracle_frame_ ||
         fire_frame_ || fire_images_ || REXCVAR_GET(gta4_native_gpu_breadcrumbs) || PhoneTraceConfig().enabled ||
         PhoneTraceConfig().readbacks || CachedDiagnosticsEnabled(rex::diagnostics::Category::kNativeProbes)))
      g_nd_af_og_live = false;
    const bool og_live = g_nd_af_og_live;
    if (!nd_af_replay3_ && g_nd_r3.old_path && !og_live) {
      ++s.no_open[kNdAfCutOldPath];
      if (sdc_item) [[unlikely]] {
        QuestSdcItemCut(command.quest_sdc_item, SdcItemFrame(), kNdAfCutOldPath);
        sdc_tap(quest_sdc_item::kCut, nullptr, nullptr);
      }
      return false;
    }
    // The old path draws nothing under these attribution modes (RecordIndexedPrimitive); the
    // latch tests them for the live path only: an alt 3 replay would draw what A does not (false
    // DIFF; as for alt 2).
    if (const uint32_t attribution = REXCVAR_GET(gta4_native_debug_gpu_attribution);
        attribution && attribution != 1)
      return false;
    // SH3 (nd_af_shadow.inc): a shadow run opens only with the head issue and the lite bits (the CPU
    // gate: members are proven at the head and never recorded) and never in an O-G replay.
    if (found->second.shadow && (nd_af_replay3_ || !NdAfShOpenOk())) return false;
    // REFL (nd_af_refl.inc): the same gate for a reflection run.
    if (found->second.refl && (nd_af_replay3_ || !NdAfRfOpenOk())) return false;
    // The native vectors keep their capacity from run to run (allocated only on G walk frames; without 16384 their
    // capacity stays 0 and this is one test).
    std::vector<NdAfPredNative> keep_nat;
    std::vector<NdAfMemberState::NativeCopy> keep_nc;
    const bool keep = (run.predicted_nat.capacity() | run.native_copies.capacity()) != 0;
    if (keep) [[unlikely]] {
      keep_nat = std::move(run.predicted_nat);
      keep_nc = std::move(run.native_copies);
    }
    run = {};
    run.replay = nd_af_replay3_;
    run.shadow = found->second.shadow;
    run.refl = found->second.refl;
    run.predicted = found->second.members;
    run.slots = found->second.slots;
    if (keep) [[unlikely]] {
      keep_nat.clear();
      keep_nc.clear();
      run.predicted_nat = std::move(keep_nat);
      run.native_copies = std::move(keep_nc);
    }
    if (!found->second.nat.empty()) [[unlikely]] run.predicted_nat = found->second.nat;
    run.next = 0;
    const uint8_t cut = NdAfLiveAccept(command, target, drawn_count, pipeline);
    if (run.shadow) [[unlikely]] NdAfShNoteDiag(kNdShDiagOpen, cut);  // (SH3 fix) af-sh open=
    if (run.refl) [[unlikely]] NdAfRfNoteDiag(kNdShDiagOpen, cut);    // REFL af-refl open=
    // quest/lane/lane_m20.inc, bit 1, log only: a run opened at a would-be head; a G-buffer head's accept cut is a
    // key-level stop for the simulated coverage table.
    if (lane_m20_r_) [[unlikely]] LaneM20LiveOpen(command, cut != kNdAfCutNone, !run.shadow && !run.refl);
    if (sdc_item) [[unlikely]] {
      if (cut != kNdAfCutNone) {
        QuestSdcItemCut(command.quest_sdc_item, SdcItemFrame(), cut);
        sdc_tap(quest_sdc_item::kCut, nullptr, nullptr);
      } else {
        sdc_tap(quest_sdc_item::kHead, &run.members.back(), run.entry);
      }
    }
    if (cut != kNdAfCutNone) {
      ++s.no_open[cut];
      // quest/ndp/ndp_g_walk.inc: a head whose prediction holds native items, not walked
      if (!found->second.nat.empty()) [[unlikely]]
        NdpWalkNoteNoWalk(cut == kNdAfCutKey ? quest_ndp::kGnKey : quest_ndp::kGnCut);
      run = {};
      return false;
    }
    run.open = true;
    nd_af_live_open_ = true;
    // Lean bit 64 (nd_af_head.inc): prove the predicted members now, draw them with the head and
    // skip them at the loop top; nothing proven: the run stays open (the earlier path).
    if (g_nd_af_lean & kNdAfLeanHead) [[unlikely]] {
      // SH3 (nd_af_shadow.inc, CPU gate): a shadow run never takes the earlier path (its members would be
      // recorded and accepted at their hooks: more recorder CPU than the old path). Nothing proven: the head
      // is drawn alone now (a one-member issue, exact) and the members are recorded by the old path. (REFL:
      // the same CPU gate for a reflection run.)
      if (!NdAfHeadIssue(command_buffer, command, target, pipeline) && (run.shadow || run.refl)) [[unlikely]]
        NdAfLiveIssue(command_buffer, kNdAfIssueCut);
    }
    return true;
  }
  if (run.next >= run.predicted.size() || run.predicted[run.next] != &command) {
    // Not the expected member (the loop top normally catches this first).
    ++s.cut[kNdAfCutOther];
    if (sdc_item) [[unlikely]] {
      QuestSdcItemCut(command.quest_sdc_item, SdcItemFrame(), kNdAfCutOther);
      sdc_tap(quest_sdc_item::kCut, nullptr, nullptr);
    }
    NdAfLiveIssue(command_buffer, kNdAfIssueCut, &command, pipeline, index_buffer, index_offset, index_type);
    return false;
  }
  const uint8_t cut = NdAfLiveAccept(command, target, drawn_count, pipeline);
  if (sdc_item) [[unlikely]] {
    if (cut != kNdAfCutNone) {
      QuestSdcItemCut(command.quest_sdc_item, SdcItemFrame(), cut);
      sdc_tap(quest_sdc_item::kCut, nullptr, nullptr);
    } else {
      sdc_tap(quest_sdc_item::kHookMember, &run.members.back(), run.entry);
    }
  }
  if (cut != kNdAfCutNone) {
    ++s.cut[cut];
    NdAfLiveIssue(command_buffer, kNdAfIssueCut, &command, pipeline, index_buffer, index_offset, index_type);
    return false;
  }
  if (run.next >= run.predicted.size()) NdAfLiveIssue(command_buffer, kNdAfIssueLast);
  return true;
}

// The main record loop's top (nd_af_live_open_): a command that is not the next predicted member
// issues the open run before anything of it is recorded.
// true = `command` is a member the head issue already drew (nd_af_head.inc NdAfHeadSkip): the record loop skips it
// entirely.
// S3 P5-1: `type` is command.type (the record's copy with gta4_quest_p5 bit 2; C-rd / check 2 prove them equal).
bool Gta4NativeGraphicsSystem::NdAfLiveLoopTop(VkCommandBuffer command_buffer, const NativeCommand& command,
                                               CommandType type) {
  if (!nd_af_mp_) return false;
  NdAfMemberState& s = *nd_af_mp_;
  if (s.head.skip.pending) [[unlikely]] return NdAfHeadSkip(command, type);
  NdAfMemberState::Run& run = s.run;
  if (!run.open) {
    nd_af_live_open_ = false;
    return false;
  }
  if (run.next < run.predicted.size() && run.predicted[run.next] == &command) {
    // Its water query would begin before its draw (and count the merged geometry).
    const NativeShader* ps = command.pipeline_state ? command.pipeline_state->pixel_shader_resource : nullptr;
    if (!ps || !ps->water_surface) return false;
    ++s.cut[kNdAfCutWater];
  } else {
    const bool skipped = std::find(run.predicted.begin() + run.next, run.predicted.end(), &command) !=
                         run.predicted.end();
    ++s.cut[skipped ? kNdAfCutSkipped : kNdAfCutOther];
  }
  NdAfLiveIssue(command_buffer, kNdAfIssueLoop);
  return false;
}

// After the frame's last command / before a replay scope ends.
void Gta4NativeGraphicsSystem::NdAfLiveFlush(VkCommandBuffer command_buffer, bool scope) {
  if (!nd_af_mp_ || !nd_af_mp_->run.open) {
    // Proven members still to be skipped keep the loop-top hook on (a scope end between the head
    // and its members changes nothing: they were drawn in the head's scope).
    nd_af_live_open_ = nd_af_mp_ && nd_af_mp_->head.skip.pending;
    return;
  }
  NdAfLiveIssue(command_buffer, scope ? kNdAfIssueScope : kNdAfIssueEnd);
}

// ---------------------------------------------------------------- Bind deferral --
// RecordIndexedPrimitive, after the draw's pipeline exists and before BindCommonDrawState (only
// while a live run is open): true = `command` is the open run's next predicted member and defers
// its binds (gta4_quest_nd_runs_lean bit 16). Its whole bind sequence then runs (uploads,
// constants, the shared key, descriptor tracking, the stereo tape's sampled-view notes, the
// feed's source notes, NdAfLiveAccept's checks: every value lands in the state cache and in
// ubo_bound_*), but nothing reaches the command buffer -- nor the tape the right eye replays:
// NativeDrawStateCache::deferring() turns off the cache-gated binds (pipeline, sets 0..1,
// dynamic state, push constants, BindNativeVertexBuffer), BindUboConstantBanks' set 2 and the
// draw's index-buffer bind. Why that is exact for an ACCEPTED member: it continues the head's
// link (nd_masks.inc items 1-8: the same pipeline, core -- viewport, scissor, depth bias, blend
// constants, every fixed-function field but the stencil references --, descriptor page and copy,
// one vertex stream), so everything it would bind either equals what the head bound (still bound)
// or is replaced by the merged draw's own binds (member pipeline, nd set 2, block VB + ID stream +
// IB, per-segment stencil); the push constants of the last accepted member are emitted by the
// issue (Run::push). A member that is CUT at its hook gets everything it deferred emitted after
// the merged draw (NdAfLeanReemit), before its own draw.
bool Gta4NativeGraphicsSystem::NdAfLeanBegin(const NativeCommand& command) {
  if (!nd_af_mp_) return false;
  NdAfMemberState& s = *nd_af_mp_;
  const NdAfMemberState::Run& run = s.run;
  const bool expected = run.next < run.predicted.size() && run.predicted[run.next] == &command;
  const bool probe = nd_cull_draw_ == &command || nd_r7_draw_ == &command || nd_e9_head_ == &command ||
                     nd_e9_skip_ == &command || nd_gc_draw_ == &command || nd_gc_ind_ == &command;
  if (!NdAfLeanDefers(g_nd_af_lean, nd_af_live_frame_, run.open, run.replay, expected, probe)) return false;
  NdAfMemberState::Lean& l = s.lean;
  l.command = &command;
  l.issue_serial = s.issue_serial;
  l.cache = native_draw_state_cache_;
  l.ubo_layout = ubo_bound_layout_;
  l.ubo_set = ubo_bound_set_;
  l.ubo_command_buffer = ubo_bound_command_buffer_;
  l.ubo_offsets = ubo_bound_offsets_;
  l.ubo_arenas = ubo_constants_set_buffers_;
  l.ring_arenas = worker_ring_set_shared_buffers_;
  native_draw_state_cache_.SetDeferring(true);
  return true;
}

// The deferring command's scope end (every return of RecordIndexedPrimitive after NdAfLeanBegin).
// No issue since its begin (accepted, still open; or it failed before its hook): the cache and the
// set 2 tracking go back to what the command buffer holds. An issue ran: it emitted what was
// needed and reset the cache itself.
void Gta4NativeGraphicsSystem::NdAfLeanEnd() {
  native_draw_state_cache_.SetDeferring(false);
  if (!nd_af_mp_) return;
  NdAfMemberState& s = *nd_af_mp_;
  NdAfMemberState::Lean& l = s.lean;
  if (!l.command) return;
  l.command = nullptr;
  if (!NdAfLeanRestores(true, l.issue_serial, s.issue_serial)) return;
  native_draw_state_cache_ = l.cache;
  if (l.ubo_arenas != ubo_constants_set_buffers_ || l.ring_arenas != worker_ring_set_shared_buffers_) {
    ubo_bound_layout_ = VK_NULL_HANDLE;  // a set was rewritten meanwhile: bind again
  } else {
    ubo_bound_layout_ = l.ubo_layout;
    ubo_bound_set_ = l.ubo_set;
    ubo_bound_command_buffer_ = l.ubo_command_buffer;
    ubo_bound_offsets_ = l.ubo_offsets;
  }
  ++g_nd_af_lean_counts.restored;
}

// NdAfLiveIssue at the hook of a deferring member it cuts: emit that member's full state as its
// deferred bind sequence recorded it (the cache's values; set 2 = `layout` / `set` / `offsets`, the
// ubo_bound_* it tracked), then its index buffer. Returns the number of calls.
uint32_t Gta4NativeGraphicsSystem::NdAfLeanReemit(VkCommandBuffer command_buffer, VkPipeline pipeline,
                                                  VkPipelineLayout layout, VkDescriptorSet set,
                                                  const std::array<uint32_t, 3>& offsets, VkBuffer index_buffer,
                                                  VkDeviceSize index_offset, VkIndexType index_type) {
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  const auto& c = native_draw_state_cache_;
  const auto handle = [](uint64_t identity) { return static_cast<uintptr_t>(identity); };
  uint32_t calls = 0;
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  ++calls;
  uint64_t sets_layout = 0;
  std::array<uint64_t, kDescriptorSetCount> sets{};
  if (c.last_descriptors(sets_layout, sets)) {
    std::array<VkDescriptorSet, kDescriptorSetCount> handles{};
    for (uint32_t i = 0; i < kDescriptorSetCount; ++i) handles[i] = reinterpret_cast<VkDescriptorSet>(handle(sets[i]));
    dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                reinterpret_cast<VkPipelineLayout>(handle(sets_layout)), 0, kDescriptorSetCount,
                                handles.data(), 0, nullptr);
    ++calls;
  }
  if (layout && set) {
    dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, kDescriptorSetCount, 1,
                                &set, uint32_t(offsets.size()), offsets.data());
    ++calls;
  }
  uint64_t push_layout = 0;
  std::array<uint64_t, 3> push{};
  if (c.last_push(push_layout, push)) {
    const NativePushConstants values{push[0], push[1], push[2]};
    dfn.vkCmdPushConstants(command_buffer, reinterpret_cast<VkPipelineLayout>(handle(push_layout)),
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(values), &values);
    ++calls;
  }
  if (const auto& v = c.last_viewport()) {
    VkViewport viewport{std::bit_cast<float>((*v)[0]), std::bit_cast<float>((*v)[1]), std::bit_cast<float>((*v)[2]),
                        std::bit_cast<float>((*v)[3]), std::bit_cast<float>((*v)[4]), std::bit_cast<float>((*v)[5])};
    dfn.vkCmdSetViewport(command_buffer, 0, 1, &viewport);
    ++calls;
  }
  if (const auto& r = c.last_scissor()) {
    const VkRect2D scissor{{int32_t((*r)[0]), int32_t((*r)[1])}, {uint32_t((*r)[2]), uint32_t((*r)[3])}};
    dfn.vkCmdSetScissor(command_buffer, 0, 1, &scissor);
    ++calls;
  }
  if (const auto& b = c.last_depth_bias()) {
    dfn.vkCmdSetDepthBias(command_buffer, std::bit_cast<float>((*b)[0]), std::bit_cast<float>((*b)[1]),
                          std::bit_cast<float>((*b)[2]));
    ++calls;
  }
  if (const auto& st = c.last_stencil()) {
    for (uint32_t face = 0; face < 2; ++face) {
      const VkStencilFaceFlags flag = face ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT;
      dfn.vkCmdSetStencilReference(command_buffer, flag, (*st)[face * 3 + 0]);
      dfn.vkCmdSetStencilCompareMask(command_buffer, flag, (*st)[face * 3 + 1]);
      dfn.vkCmdSetStencilWriteMask(command_buffer, flag, (*st)[face * 3 + 2]);
    }
    calls += 6;
  }
  if (const auto& b = c.last_blend_constants()) {
    const float constants[4] = {std::bit_cast<float>((*b)[0]), std::bit_cast<float>((*b)[1]),
                                std::bit_cast<float>((*b)[2]), std::bit_cast<float>((*b)[3])};
    dfn.vkCmdSetBlendConstants(command_buffer, constants);
    ++calls;
  }
  const uint64_t cb = NativeVulkanHandleIdentity(command_buffer);
  for (uint32_t binding = 0; binding < c.vertex_binding_count(); ++binding) {
    const auto& vb = c.last_vertex_buffer(binding);
    if (!vb || (*vb)[0] != cb || !(*vb)[1]) continue;
    const VkBuffer buffer = NdAfBufferOfIdentity((*vb)[1]);
    const VkDeviceSize offset = (*vb)[2];
    dfn.vkCmdBindVertexBuffers(command_buffer, binding, 1, &buffer, &offset);
    ++calls;
  }
  dfn.vkCmdBindIndexBuffer(command_buffer, index_buffer, index_offset, index_type);
  return calls + 1;
}

// Draws the open run's accepted members and closes it. `rebind`: the member at whose hook this
// happens draws itself next: its stock state is bound again afterwards.
void Gta4NativeGraphicsSystem::NdAfLiveIssue(VkCommandBuffer command_buffer, uint8_t at,
                                             const NativeCommand* rebind, VkPipeline rebind_pipeline,
                                             VkBuffer index_buffer, VkDeviceSize index_offset,
                                             VkIndexType index_type) {
  NdAfCpuScope timer(kAfcIssue);  // (nd_af_cpu.inc)
  // OCCLUSION TRUTH (quest/occ/occ_truth_rec.inc, sample frames only): the run's draws keep the last member's class
  // even when issued at a later command's loop top (that loop top made the mark stale).
  struct OccIssueScope {
    Gta4NativeGraphicsSystem* owner;
    VkCommandBuffer cb;
    ~OccIssueScope() { if (owner) [[unlikely]] owner->OccIssue(cb, false); }
  } occ_issue{occ_frame_ ? this : nullptr, command_buffer};
  if (occ_frame_) [[unlikely]] OccIssue(command_buffer, true);
  NdAfMemberState& s = *nd_af_mp_;
  NdAfMemberState::Run run = std::move(s.run);
  s.run = {};
  nd_af_live_open_ = false;
  // Lean bit 16: everything below is emitted directly; the cache is reset at the end (the
  // deferring command's scope, NdAfLeanEnd, then restores nothing: issue_serial moved).
  native_draw_state_cache_.SetDeferring(false);
  ++s.issue_serial;
  // The command whose binds were deferred and are still unemitted: `rebind` draws next with them.
  const bool rebind_deferred = rebind && s.lean.command == rebind;
  if (!run.open || run.members.empty() || !nd_af_block_) {
    if (rebind_deferred) {  // (cannot happen: a deferring command implies an open run with a head)
      NdAfLeanReemit(command_buffer, rebind_pipeline, ubo_bound_layout_, ubo_bound_set_, ubo_bound_offsets_,
                     index_buffer, index_offset, index_type);
      native_draw_state_cache_.Reset();
      ubo_bound_layout_ = VK_NULL_HANDLE;
    }
    return;
  }
  const uint32_t lean = run.replay ? 0u : g_nd_af_lean;
  uint64_t vk_calls = 0;
  NdAfBlockState& b = *nd_af_block_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  // The state to restore for `rebind` (read before anything is bound).
  struct Saved {
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    std::array<uint32_t, 3> offsets{};
    std::optional<std::array<uint64_t, 3>> vb, id;  // the run's stream and ID bindings as bound
    std::optional<std::array<uint32_t, 6>> stencil;
  } saved;
  if (rebind) {
    saved.layout = ubo_bound_layout_;
    saved.set = ubo_bound_set_;
    saved.offsets = ubo_bound_offsets_;
    saved.vb = native_draw_state_cache_.last_vertex_buffer(run.stream);
    saved.id = native_draw_state_cache_.last_vertex_buffer(run.id_binding);
    saved.stencil = native_draw_state_cache_.last_stencil();
  }
  // Lean bit 32: the stencil state the command buffer holds before the issue -- the cache
  // describes it unless a command is deferring (then its begin snapshot does); unknown after an
  // O-VS record (its store draws are not tracked here).
  std::optional<std::array<uint32_t, 6>> stencil_state;
  if (lean & kNdAfLeanStencil)
    stencil_state = s.lean.command ? s.lean.cache.last_stencil() : native_draw_state_cache_.last_stencil();
  const auto set_stencil = [&](const std::array<uint32_t, 6>& v) {
    if (lean & kNdAfLeanStencil) {
      const uint32_t n = NdAfEmitStencil(dfn, command_buffer, stencil_state, v, true);
      vk_calls += n;
      g_nd_af_lean_counts.stencil_calls += n;
      g_nd_af_lean_counts.stencil_saved += 6 - n;
      stencil_state = v;
      return;
    }
    for (uint32_t face = 0; face < 2; ++face) {
      const VkStencilFaceFlags flag = face ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT;
      dfn.vkCmdSetStencilReference(command_buffer, flag, v[face * 3 + 0]);
      dfn.vkCmdSetStencilCompareMask(command_buffer, flag, v[face * 3 + 1]);
      dfn.vkCmdSetStencilWriteMask(command_buffer, flag, v[face * 3 + 2]);
    }
    vk_calls += 6;
  };
  std::vector<NdAfLiveMember> members;
  members.reserve(run.members.size());
  for (const auto& m : run.members) members.push_back(m.m);
  const std::vector<NdAfLiveSegment> segments = NdAfLiveSegments(members);
  // Block buffer of a segment.
  const auto block_of = [&](uint64_t id, VkBuffer& buffer, VkDeviceSize& base) -> const NdAfBlock* {
    const auto blk = b.cache.blocks.find(id);
    if (blk == b.cache.blocks.end()) return nullptr;
    const auto alloc = b.allocs.find(blk->second.alloc);
    if (alloc == b.allocs.end()) return nullptr;
    const auto page = b.pages.find(alloc->second.page);
    if (page == b.pages.end()) return nullptr;
    buffer = page->second.buffer;
    base = alloc->second.offset;
    return &blk->second;
  };
  // Lean bit 16: the last accepted member deferred its push constants: emit them where the earlier
  // path had them (bound by that member's own bind, before the member pipeline -- and before the
  // O-VS store draws below: they ran with the last member's push).
  if (run.push_valid) {
    const NativePushConstants push{run.push[0], run.push[1], run.push[2]};
    dfn.vkCmdPushConstants(command_buffer,
                           reinterpret_cast<VkPipelineLayout>(static_cast<uintptr_t>(run.push_layout)),
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
    ++vk_calls;
    ++g_nd_af_lean_counts.push;
  }
  // O-VS (first issued live run of an armed frame whose family the rotation picks; never on an O-G
  // sample frame -- the live oracle's A must hold the live draws only -- nor in a replay).
  if (!run.replay && run.entry && run.entry->family) run.entry->family->last_issue = s.frame;
  // (never a head-issued run -- its members bound no stock set 2 of their own.)
  if (s.ovs.armed && !s.ovs.pending && !run.replay && !run.head && !run.shadow && !run.refl && !nd_og_frame_ && run.entry &&
      run.entry->store_stock && run.entry->store_member) {
    // Rotation (FAMILY=7): this run's family is sampled when no family that issued live runs in
    // the last 300 frames and has store modules has fewer samples, or after 8 armed frames.
    const NdAfFam& f = *run.entry->family;
    uint64_t floor = UINT64_MAX;
    if (s.ovs.wait < 8 && nd_af_fam_) {
      const uint32_t mask = REXCVAR_GET(gta4_quest_nd_runs_family);
      for (const auto& [key, family] : nd_af_fam_->families) {
        const NdAfFam& g = *family;
        if (g.session_off || !(g.mask_bits & mask) || !g.store_stock || !g.store_member ||
            g.last_issue == UINT32_MAX || s.frame - g.last_issue >= kNdAfMpLogFrames)
          continue;
        floor = std::min(floor, g.ovs_samples);
      }
    }
    if (floor == UINT64_MAX || f.ovs_samples <= floor) {
      s.ovs.armed = false;
      s.ovs.wait = 0;
      NdAfOvsRecord(command_buffer, run, segments.front());
      stencil_state.reset();  // Its store draws' state is not tracked here
    }
  }
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, run.entry->member);
  ++vk_calls;
  if (k1_) [[unlikely]]  // K1 (quest/perf/k1_stats.inc): the member pipeline the merged draw runs
    K1NoteMemberIssue(run.entry->member, run.base, uint32_t(run.members.size()), run.shadow, run.refl);
  // On an O-SH sample frame, inside its block, the shadow runs of path A carry
  // gta4_quest_sh_oracle_neg (nd_af_shadow.inc NdAfShNegLive: never outside a sample's block).
  // (REFL: and the reflection runs inside an O-RF sample's block, nd_af_refl.inc NdAfRfNegLive.)
  const uint32_t neg = run.replay ? REXCVAR_GET(gta4_quest_nd_af_neg)
                       : run.shadow ? NdAfShNegLive()
                       : run.refl   ? NdAfRfNegLive()
                                    : 0u;
  // The segment loop (S1b: nd_af_member_plan.h NdAfEmitSegments, the same calls in the same order; host-tested
  // against a transcription of this loop as it was, nd_af_member_tests.cpp TestEmitSegments).
  struct Emit {
    Gta4NativeGraphicsSystem* gs;
    const std::remove_reference_t<decltype(dfn)>* dfn;
    VkCommandBuffer cb;
    const NdAfMemberState::Run* run;
    NdAfMemberState* s;
    const decltype(block_of)* block_of;
    const decltype(set_stencil)* set_stencil;
    uint64_t* vk_calls;
    bool BindWindow(uint32_t window) {
      if (!gs->NdAfBindWindowSet(cb, window, run->pixel_offset, run->shared_offset)) return false;
      ++*vk_calls;
      return true;
    }
    bool BindBlock(uint64_t id) {
      VkBuffer buffer = VK_NULL_HANDLE;
      VkDeviceSize base = 0;
      const NdAfBlock* blk = (*block_of)(id, buffer, base);
      if (!blk) return false;  // cannot happen: blocks leave only at a latch / frame end
      const VkBuffer buffers[1] = {buffer};
      VkDeviceSize vb_offset = base + blk->layout.vb_offset, id_offset = base + blk->layout.id_offset;
      dfn->vkCmdBindVertexBuffers(cb, run->stream, 1, buffers, &vb_offset);
      dfn->vkCmdBindVertexBuffers(cb, run->id_binding, 1, buffers, &id_offset);
      dfn->vkCmdBindIndexBuffer(cb, buffer, base + blk->layout.ib_offset,
                                blk->layout.index32 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
      *vk_calls += 3;
      return true;
    }
    void SetStencil(const std::array<uint32_t, 6>& v) { (*set_stencil)(v); }
    // Negative control of O-G alt 3: the replay into the twins only, never a live draw. (SH3:
    // and the shadow runs inside an O-SH sample's block, whose frame is not measured.)
    void NegApplied() {
      ++s->neg_segments;
      if (run->shadow) gs->NdAfShNoteNegSegment();
      if (run->refl) gs->NdAfRfNoteNegSegment();
    }
    void Draw(uint32_t index_count, uint32_t first_index, uint32_t first_instance) {
      dfn->vkCmdDrawIndexed(cb, index_count, 1, first_index, 0, first_instance);
      ++*vk_calls;
    }
  } emit{this, &dfn, command_buffer, &run, &s, &block_of, &set_stencil, &vk_calls};
  // (the family's register count is read only when the control is on, as before)
  const uint64_t drawn = NdAfEmitSegments(
      segments, members, neg,
      [&run](uint32_t last_q) { return NdAfNegUpOk(last_q, run.entry->family->list.size()); }, emit);
  if (drawn != run.members.size()) NdLog(fmt::format("af-member issue incomplete members={} drawn={}", run.members.size(), drawn));
  // quest/ndp/ndp_sh.inc: an SH3 member inside an O-CL path-A range of an S1 sample (must 0: NdAfRunClass refuses
  // them there). Off: one empty() test per issue.
  if (!ndp_s1_a_.empty() && run.shadow) [[unlikely]] {
    uint64_t in_a = 0;
    for (const auto& m : run.members)
      in_a += std::binary_search(ndp_s1_a_.begin(), ndp_s1_a_.end(), m.command, std::less<>()) ? 1u : 0u;
    if (in_a) NdpShNoteAMembers(in_a);
  }
  if (rebind && rebind_deferred) {
    // Lean bit 16: `rebind` deferred ALL its binds (NdAfLeanBegin): its whole state, as the cache
    // recorded it, is emitted now (the pipeline, sets 0..1, set 2, push constants, dynamic state,
    // every vertex binding of this command buffer, the index buffer).
    vk_calls += NdAfLeanReemit(command_buffer, rebind_pipeline, saved.layout, saved.set, saved.offsets,
                               index_buffer, index_offset, index_type);
    ++g_nd_af_lean_counts.reemit;
  } else if (rebind) {
    dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, rebind_pipeline);
    if (saved.layout && saved.set)
      dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, saved.layout,
                                  kDescriptorSetCount, 1, &saved.set, 3, saved.offsets.data());
    // (The cache holds this command buffer's last binds; an entry of another command buffer is
    // not this member's.)
    const uint64_t cb = NativeVulkanHandleIdentity(command_buffer);
    for (const auto& [binding, value] : {std::pair{run.stream, saved.vb}, std::pair{run.id_binding, saved.id}}) {
      if (!value || (*value)[0] != cb || !(*value)[1]) continue;
      const VkBuffer buffer = NdAfBufferOfIdentity((*value)[1]);
      const VkDeviceSize offset = (*value)[2];
      dfn.vkCmdBindVertexBuffers(command_buffer, binding, 1, &buffer, &offset);
    }
    dfn.vkCmdBindIndexBuffer(command_buffer, index_buffer, index_offset, index_type);
    if (saved.stencil) set_stencil(*saved.stencil);
    // Lean bit 16: the issue emitted the last accepted member's push constants; `rebind`
    // emitted its own before (the cache holds them): bound again for its draw.
    uint64_t push_layout = 0;
    std::array<uint64_t, 3> push{};
    if (run.push_valid && native_draw_state_cache_.last_push(push_layout, push)) {
      const NativePushConstants values{push[0], push[1], push[2]};
      dfn.vkCmdPushConstants(command_buffer, reinterpret_cast<VkPipelineLayout>(static_cast<uintptr_t>(push_layout)),
                             VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(values), &values);
      ++vk_calls;
    }
  }
  // Every cached bind is stale now: the next draw binds again.
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  ++s.issue[at];
  g_nd_af_lean_counts.issue_vk += vk_calls;
  if (run.replay) {
    ++s.replay_runs;
    s.replay_members += run.members.size();
    s.replay_segments += segments.size();
    nd_af_replay3_draws_ += run.members.size();
  } else {
    ++s.runs;
    s.members += run.members.size();
    s.segments += segments.size();
    g_nd_af_live_members += drawn;  // The live oracle's coverage (nd_og_oracle.inc alt 4)
    g_nd_af_live_segments += segments.size();
    if (run.shadow) NdAfShNoteIssue(at, drawn, uint32_t(segments.size()));  // SH3 (af-sh line, O-SH coverage)
    if (run.shadow && g_m30sh_note) [[unlikely]] M30ShNoteRun(run.members, segments.size());  // Part C (m30_sh_probe.inc, gta4_quest_sh_sort 1)
    if (run.refl) NdAfRfNoteIssue(at, drawn, uint32_t(segments.size()));    // REFL (af-refl line, O-RF coverage)
    // (shadow members are not a G-buffer family class -- af-sh counts them; af-refl the reflection ones.)
    if (run.entry && run.entry->family && !run.shadow && !run.refl)
      s.class_members[NdAfFamClass(run.entry->family->mask_bits)] += drawn;
  }
}

// ----------------------------------------------------------------------------- O-G alt 3 --
bool Gta4NativeGraphicsSystem::NdAfMemberOgBegin(const char** why) {
  if (!nd_af_block_frame_ || !nd_af_block_ || !nd_af_runs_ || !nd_af_mp_ || !nd_af_mp_frame_) {
    *why = "afull3-needs-nd_runs-and-af_layout";
    return false;
  }
  NdAfBlockEndRun(kNdAfEndOracle);  // the run open at V is planned (its members get blocks)
  if (nd_af_block_->placed.empty() || nd_af_runs_->pred_runs.empty()) {
    *why = "afull3-no-runs";
    return false;
  }
  nd_af_mp_->run = {};
  nd_af_replay3_draws_ = 0;
  nd_af_replay3_ = true;
  nd_af_live_open_ = false;
  return true;
}

// NdOgAltEnd (after the replay's scopes ended; nd_og_oracle.inc flushed the open run before).
void Gta4NativeGraphicsSystem::NdAfMemberOgEnd() {
  if (nd_af_mp_) nd_af_mp_->run = {};
  nd_af_replay3_ = false;
  nd_af_live_open_ = false;
}

// ------------------------------------------------------------------------------------ O-VS --
bool Gta4NativeGraphicsSystem::NdAfOvsObjects() {
  NdAfMemberState::Ovs& o = nd_af_mp_->ovs;
  if (o.objects_tried) return o.ok;
  o.objects_tried = true;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const uint64_t bytes = NdAfStoreBytes(kNdAfOvsVertices, kNdAfOvsSlots, kNdAfOvsMaxWords);
  bool unified = false;
  o.ok = NdAfCreatePage(vulkan_provider->vulkan_device(), bytes, o.stock, unified) && o.stock.mapping &&
         NdAfCreatePage(vulkan_provider->vulkan_device(), bytes, o.nd, unified) && o.nd.mapping;
  o.unified = unified;
  if (o.ok) {
    std::memset(o.stock.mapping, 0, size_t(bytes));
    std::memset(o.nd.mapping, 0, size_t(bytes));
    // Non-coherent memory: the zeroed counters must reach the GPU before the first sample
    // (NdAfOvsCollect flushes after each later zeroing).
    if (!o.stock.coherent || !o.nd.coherent) {
      const ui::vulkan::VulkanDevice* device = vulkan_provider->vulkan_device();
      std::array<VkMappedMemoryRange, 2> ranges{};
      for (uint32_t i = 0; i < 2; ++i) {
        ranges[i].sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        ranges[i].memory = i ? o.nd.memory : o.stock.memory;
        ranges[i].size = VK_WHOLE_SIZE;
      }
      device->functions().vkFlushMappedMemoryRanges(device->device(), 2, ranges.data());
    }
  }
  NdLog(fmt::format("af-ovs objects {} bytes={} coherent={}", o.ok ? "ready" : "refused (no host-visible "
                    "device-address memory)", bytes, int(o.stock.coherent && o.nd.coherent)));
  return o.ok;
}

// The store variants of a family's VS (recorder, once).
bool Gta4NativeGraphicsSystem::NdAfOvsModules(NdAfFam& f) {
  if (f.store_tried) return f.store_stock && f.store_member;
  f.store_tried = true;
  const NdAfMemberState::Ovs& o = nd_af_mp_->ovs;
  if (!o.ok || !f.vs_words || f.member_vs.empty()) {
    f.store_why = "no-words";
    return false;
  }
  NdAfStoreSpec spec;
  spec.vertices = kNdAfOvsVertices;
  spec.slots = kNdAfOvsSlots;
  spec.address = o.stock.address;
  // PARK (mode 0) or rasterizer discard (mode 1), the same for both variants.
  f.store_park = REXCVAR_GET(gta4_quest_nd_af_ovs_mode) == 0;
  spec.park = f.store_park;
  const NdAfStoreResult a = NdAfStoreVs(*f.vs_words, spec);
  spec.address = o.nd.address;
  spec.k_location = f.family.ps_record ? f.family.location_k : UINT32_MAX;
  spec.record_words = a.record_words;
  const NdAfStoreResult b = a.ok ? NdAfStoreVs(f.member_vs, spec) : NdAfStoreResult{};
  // A ps_record family's member VS must write nd_k (its k word is checked); without a PS
  // record there is no nd_k Output and the k check is skipped (kNdAfOvsNoK).
  if (!a.ok || !b.ok || a.record_words != b.record_words || a.record_words > kNdAfOvsMaxWords ||
      b.has_k != f.family.ps_record || (spec.park && (a.parked != a.returns || b.parked != b.returns))) {
    f.store_why = !a.ok ? "stock-store" : !b.ok ? "member-store" : b.has_k != f.family.ps_record ? "member-k"
                  : a.record_words != b.record_words || a.record_words > kNdAfOvsMaxWords ? "record-words"
                                                                                          : "park";
    NdLog(fmt::format("af-ovs store refused vs={:016X} ps={:016X} why={} stock={} member={}", f.vs_hash,
                      f.ps_hash, f.store_why, a.why, b.why));
    return false;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider->vulkan_device();
  f.store_stock = ui::vulkan::util::CreateShaderModule(device, a.words.data(), a.words.size() * 4);
  f.store_member = ui::vulkan::util::CreateShaderModule(device, b.words.data(), b.words.size() * 4);
  f.store_words = a.record_words;
  f.store_has_k = b.has_k;
  if (!f.store_stock || !f.store_member) f.store_why = "module";
  NdLog(fmt::format("af-ovs store vs={:016X} ps={:016X} {} W={} k={} mode={} clip_declared={}", f.vs_hash,
                    f.ps_hash, f.store_stock && f.store_member ? "ready" : "module-failed", a.record_words,
                    int(b.has_k), f.store_park ? "park" : "discard", int(a.clip_declared || b.clip_declared)));
  return f.store_stock && f.store_member;
}

// Inside NdAfLiveIssue, before the merged draw: the sampled members of the first segment drawn
// with the stock store VS (each alone, its own set 2) and merged with the member store VS.
template <typename Run, typename Segment>
void Gta4NativeGraphicsSystem::NdAfOvsRecord(VkCommandBuffer command_buffer, const Run& run,
                                             const Segment& seg) {
  NdAfMemberState::Ovs& o = nd_af_mp_->ovs;
  NdAfBlockState& b = *nd_af_block_;
  const auto blk = b.cache.blocks.find(seg.block);
  if (blk == b.cache.blocks.end()) return;
  const auto alloc = b.allocs.find(blk->second.alloc);
  if (alloc == b.allocs.end()) return;
  const auto page = b.pages.find(alloc->second.page);
  if (page == b.pages.end()) return;
  const NdAfBlock& block = blk->second;
  const VkBuffer buffer = page->second.buffer;
  const VkDeviceSize base = alloc->second.offset;
  // Members of the segment whose vertices fit [vbias, vbias + V - 1).
  const uint32_t vbias = run.members[seg.begin].vbase;
  uint32_t end = seg.begin, indices = 0;
  o.ranges.clear();
  while (end < seg.end) {
    const auto& m = run.members[end];
    if (m.vbase + m.vcount - vbias > kNdAfOvsVertices - 1) break;
    o.ranges.push_back({m.vbase - vbias, m.vbase - vbias + m.vcount,
                        run.entry->family->store_has_k ? m.m.q : kNdAfOvsNoK});
    indices += m.m.icount;
    ++end;
  }
  if (end == seg.begin) return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  const VkDeviceSize vb = base + block.layout.vb_offset + VkDeviceSize(vbias) * run.stride;
  const VkDeviceSize id = base + block.layout.id_offset + VkDeviceSize(vbias) * 2;
  const VkDeviceSize ib = base + block.layout.ib_offset;
  const VkIndexType type = block.layout.index32 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16;
  // Stock VS, each member with its own constants.
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, run.entry->store_stock);
  dfn.vkCmdBindVertexBuffers(command_buffer, run.stream, 1, &buffer, &vb);
  dfn.vkCmdBindIndexBuffer(command_buffer, buffer, ib, type);
  for (uint32_t i = seg.begin; i < end; ++i) {
    const auto& m = run.members[i];
    if (m.ubo_layout && m.ubo_set)
      dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m.ubo_layout,
                                  kDescriptorSetCount, 1, &m.ubo_set, 3, m.ubo_offsets.data());
    dfn.vkCmdDrawIndexed(command_buffer, m.m.icount, 1, m.m.ibase, -int32_t(vbias), 0);
  }
  // Member VS, merged.
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, run.entry->store_member);
  if (!NdAfBindWindowSet(command_buffer, seg.window, run.pixel_offset, run.shared_offset)) return;
  dfn.vkCmdBindVertexBuffers(command_buffer, run.id_binding, 1, &buffer, &id);
  // Negative control (gta4_quest_nd_af_neg): the member store draw only (rasterizer
  // discard: nothing visible); the sample must FAIL.
  uint32_t first_instance = seg.first_instance;
  const uint32_t neg = REXCVAR_GET(gta4_quest_nd_af_neg);
  o.neg = neg && NdAfNegControl(neg, run.members[seg.begin].m.q, end - seg.begin, run.members[end - 1].m.icount,
                                NdAfNegUpOk(run.members[end - 1].m.q, run.entry->family->list.size()),
                                indices, first_instance)
              ? neg : 0;
  dfn.vkCmdDrawIndexed(command_buffer, indices, 1, seg.first_index, -int32_t(vbias), first_instance);
  o.pending = true;
  o.host_barrier = false;  // recorded by the next frame's NdAfMemberLatch
  o.stamp = nd_af_block_->cache.stamp;
  o.frame = diagnostic_submitted_frame_;
  o.members = end - seg.begin;
  o.words = run.entry->family->store_words;
  o.family = run.entry->family;
  o.park = run.entry->family->store_park;
}

// NdAfMemberLatch: a sample whose submission completed is compared, the buffers zeroed.
void Gta4NativeGraphicsSystem::NdAfOvsCollect() {
  NdAfMemberState::Ovs& o = nd_af_mp_->ovs;
  if (!o.pending || !o.host_barrier || completed_command_buffer_submission_ < o.stamp) return;
  o.pending = false;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider->vulkan_device();
  if (!o.stock.coherent || !o.nd.coherent) {
    std::array<VkMappedMemoryRange, 2> ranges{};
    for (uint32_t i = 0; i < 2; ++i) {
      ranges[i].sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
      ranges[i].memory = i ? o.nd.memory : o.stock.memory;
      ranges[i].size = VK_WHOLE_SIZE;
    }
    device->functions().vkInvalidateMappedMemoryRanges(device->device(), 2, ranges.data());
  }
  const NdAfOvsCounts c = NdAfOvsCompare(o.stock.mapping, o.nd.mapping, NdAfStoreRecordsOffset(kNdAfOvsVertices),
                                         kNdAfOvsVertices, kNdAfOvsSlots, o.words, o.ranges);
  // The census of both buffers over every counter (NOWRITE: the store draws wrote nothing).
  const NdAfOvsCensus cs = NdAfOvsCensusOf(o.stock.mapping, kNdAfOvsVertices, o.ranges);
  const NdAfOvsCensus cn = NdAfOvsCensusOf(o.nd.mapping, kNdAfOvsVertices, o.ranges);
  // (invocations, not written -- a buffer whose only invocations hit the clamp sink did run.)
  const NdAfOvsVerdict verdict = NdAfOvsVerdictOf(c.Fails(), c.compared, cs.invocations, cn.invocations);
  ++o.samples;
  o.vertices += c.vertices;
  o.compared += c.compared;
  o.fails += c.Fails();
  o.nowrite += verdict == kNdAfOvsNoWrite;
  o.empty += verdict == kNdAfOvsEmpty;
  NdAfFam* f = o.family.get();
  if (f) ++f->ovs_samples;
  NdLog(fmt::format(
      "af-ovs sample f={} family={:016X}/{:016X} {}/{} members={} vertices={} compared={} unused={} "
      "overflow={} missing_stock={} missing_nd={} diff={} k_diff={} first={}:{} neg={} mode={} "
      "written_stock={} written_nd={} outside_stock={} outside_nd={} sink_stock={} sink_nd={} "
      "inv_stock={} inv_nd={} {}",
      o.frame, f ? f->vs_hash : 0, f ? f->ps_hash : 0, f ? f->vs_name : "-", f ? f->ps_name : "-", o.members,
      c.vertices, c.compared, c.unused, c.overflow, c.missing_stock, c.missing_nd, c.diff, c.k_diff,
      c.first_vertex == UINT32_MAX ? -1 : int64_t(c.first_vertex),
      c.first_word == UINT32_MAX ? -1 : int64_t(c.first_word), o.neg, o.park ? "park" : "discard",
      cs.written, cn.written, cs.outside, cn.outside, cs.sink, cn.sink, cs.invocations, cn.invocations,
      NdAfOvsVerdictName(verdict)));
  // A negative-control sample is expected to fail: it never turns the family off.
  if (c.Fails() && f && !f->session_off && !o.neg) {
    f->session_off = true;
    NdLog(fmt::format("af-member family off for the session (O-VS) vs={:016X} ps={:016X}", f->vs_hash, f->ps_hash));
  }
  const size_t counters = size_t(kNdAfOvsVertices) * 4;
  std::memset(o.stock.mapping, 0, counters);
  std::memset(o.nd.mapping, 0, counters);
  if (!o.stock.coherent || !o.nd.coherent) {
    std::array<VkMappedMemoryRange, 2> ranges{};
    for (uint32_t i = 0; i < 2; ++i) {
      ranges[i].sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
      ranges[i].memory = i ? o.nd.memory : o.stock.memory;
      ranges[i].size = VK_WHOLE_SIZE;
    }
    device->functions().vkFlushMappedMemoryRanges(device->device(), 2, ranges.data());
  }
  o.family.reset();
}

// ------------------------------------------------------------------------- frame end / log --
// From NdAfRunsEndFrame (nd_af_runs.inc), before its own end of frame.
void Gta4NativeGraphicsSystem::NdAfMemberEndFrame() {
  nd_af_live_open_ = false;
  nd_af_replay3_ = false;
  if (!nd_af_mp_ || !nd_af_mp_frame_) return;
  nd_af_mp_frame_ = false;
  nd_af_live_frame_ = false;
  NdAfMemberState& s = *nd_af_mp_;
  if (s.run.open && !s.run.members.empty()) {
    // Never expected (the loop top / the last member issue every run inside its scope): members
    // whose draws were skipped were not drawn. Counted and logged.
    if (s.lost++ < 8)
      NdLog(fmt::format("af-member run LOST at frame end: members={} (draws skipped, not issued)",
                        s.run.members.size()));
  }
  s.run = {};
  s.note = {};
  if (s.head.skip.pending) {  // Never (the members follow their head in the same frame)
    if (s.head.lost++ < 8)
      NdLog(fmt::format("af-head LOST at frame end: {} proven members not reached",
                        s.head.skip.commands.size() - s.head.skip.next));
  }
  s.head.skip.Clear();
  if (nd_af_fam_) {  // new family verdicts
    NdAfFamState& st = *nd_af_fam_;
    for (auto& [key, family] : st.families) {
      NdAfFam& f = *family;
      const uint8_t status = f.status.load(std::memory_order_acquire);
      if (status == kNdAfMpPending || f.counted) continue;
      f.counted = true;
      ++st.why[f.why];
      if (st.logged < 48) {
        ++st.logged;
        if (status == kNdAfMpReady)
          NdLog(fmt::format("af-member family vs={:016X}:{} ps={:016X}:{} ok R={} L_id={} L_k={} nonuniform={} mask={} "
                            "slim={}",
                            f.vs_hash, f.vs_name, f.ps_hash, f.ps_name, f.family.registers, f.family.location_id,
                            f.family.ps_record ? int32_t(f.family.location_k) : -1, f.nonuniform, f.mask_bits,
                            f.family.vs_slim ? std::string("1")
                                             : f.slim_detail.empty() ? std::string("0") : "fallback:" + f.slim_detail));
        else
          NdLog(fmt::format("af-member family vs={:016X}:{} ps={:016X}:{} refused why={} detail={} mask={}", f.vs_hash,
                            f.vs_name, f.ps_hash, f.ps_name, NdAfFamilyWhyName(f.why),
                            f.detail.empty() ? NdAfRefuseString(f.refuse) : f.detail, f.mask_bits));
      }
    }
  }
  if (++s.frames % kNdAfMpLogFrames) return;
  const double n = kNdAfMpLogFrames;
  std::string cut, no_open, issue, fam;
  for (uint32_t i = 1; i < kNdAfCutCount_; ++i) {
    if (s.cut[i]) cut += fmt::format("{}{}:{}", cut.empty() ? "" : ",", kNdAfCutNames[i], s.cut[i]);
    if (s.no_open[i]) no_open += fmt::format("{}{}:{}", no_open.empty() ? "" : ",", kNdAfCutNames[i], s.no_open[i]);
  }
  for (uint32_t i = 0; i < kNdAfIssueCount; ++i)
    if (s.issue[i]) issue += fmt::format("{}{}:{}", issue.empty() ? "" : ",", kNdAfIssueNames[i], s.issue[i]);
  uint32_t ready = 0, refused = 0, pending = 0;
  std::array<uint32_t, 3> class_ready{}, class_refused{}, class_off{};  // Per family class
  if (nd_af_fam_) {
    for (const auto& [key, family] : nd_af_fam_->families) {
      const uint8_t status = family->status.load(std::memory_order_acquire);
      ready += status == kNdAfMpReady;
      refused += status == kNdAfMpFailed;
      pending += status == kNdAfMpPending;
      const uint32_t c = NdAfFamClass(family->mask_bits);
      class_ready[c] += status == kNdAfMpReady;
      class_refused[c] += status == kNdAfMpFailed;
      class_off[c] += family->session_off;
    }
    for (uint32_t i = 1; i < kNdAfFamCount; ++i)
      if (nd_af_fam_->why[i]) fam += fmt::format("{}{}:{}", fam.empty() ? "" : ",", NdAfFamilyWhyName(i), nd_af_fam_->why[i]);
  }
  NdLog(fmt::format(
      "af-member frames={} live_frames={} families: ready={} refused={} [{}] pending={} | pipelines: "
      "ready={} pending={} failed={} none={} | live: runs_pf={:.1f} members_pf={:.1f} segments_pf={:.1f} "
      "draws_saved_pf={:.1f} cut={} no_open={} issue={} | replay3: runs={} members={} segments={} neg={} | "
      "ovs: samples={} vertices={} compared={} fails={} nowrite={} empty={} | classes vs4ps2/default/other: "
      "ready={}/{}/{} refused={}/{}/{} off={}/{}/{} members_pf={:.1f}/{:.1f}/{:.1f} head_family={}/{}/{} | lost={}",
      s.frames, s.live_frames, ready, refused, fam.empty() ? "-" : fam, pending,
      s.status_count[kNdAfMpReady], s.status_count[kNdAfMpPending], s.status_count[kNdAfMpFailed],
      s.status_count[kNdAfMpNone], double(s.runs) / n, double(s.members) / n, double(s.segments) / n,
      double(s.members - s.segments) / n, cut.empty() ? "-" : cut, no_open.empty() ? "-" : no_open,
      issue.empty() ? "-" : issue, s.replay_runs, s.replay_members, s.replay_segments, s.neg_segments,
      s.ovs.samples, s.ovs.vertices, s.ovs.compared, s.ovs.fails, s.ovs.nowrite, s.ovs.empty,
      class_ready[0], class_ready[1], class_ready[2], class_refused[0], class_refused[1], class_refused[2],
      class_off[0], class_off[1], class_off[2], double(s.class_members[0]) / n, double(s.class_members[1]) / n,
      double(s.class_members[2]) / n, s.class_head_family[0], s.class_head_family[1], s.class_head_family[2],
      s.lost));
  s.live_frames = s.runs = s.members = s.segments = s.replay_runs = s.replay_members = s.replay_segments = 0;
  s.neg_segments = 0;
  s.class_members = {};
  s.class_head_family = {};
  s.cut = {};
  s.no_open = {};
  s.issue = {};
  // Head issue (nd_af_head.inc), the same window (only once bit 64 was on: lean 0 logs as before).
  NdAfMemberState::Head& h = s.head;
  if (!h.heads && !(g_nd_af_lean & kNdAfLeanHead) && !h.lost) return;
  std::string why;
  for (uint32_t i = 0; i < kNdAfHeadWhyCount; ++i)
    if (h.why[i]) why += fmt::format("{}{}:{}", why.empty() ? "" : ",", kNdAfHeadWhyNames[i], h.why[i]);
  std::string line = fmt::format(
      "af-head frames={} lean={} heads={} gated={} fallback={} runs_pf={:.1f} members_pf={:.1f} "
      "skipped_pf={:.1f} markers_pf={:.1f} og_entries={} stop={} lost={} runs_g_pf={:.1f} "
      "members_g_pf={:.1f} skipped_g_pf={:.1f}",
      s.frames, g_nd_af_lean, h.heads, h.gated, h.fallback, double(h.runs) / n, double(h.members) / n,
      double(h.skipped) / n, double(h.markers) / n, h.og_entries, why.empty() ? "-" : why, h.lost,
      double(h.runs_g) / n, double(h.members_g) / n, double(h.skipped_g) / n);
  // a8f (gta4_quest_af_consolidate, nd_af_head.h): the tail only when the cvar or a counter is non-zero (the default
  // line is unchanged). declined = heads declined, rec = segment records, forced_ok / forced_fail = forced plans
  // consolidated / not, forced_lost = marks that met no plan, entries = run ids recorded.
  if (nd_af_block_) {
    NdAfBlockState& fb = *nd_af_block_;
    if (g_nd_af_consol || h.consol_declined || h.consol_rec || fb.forced_ok || fb.forced_fail || fb.forced_lost)
        [[unlikely]] {
      line += fmt::format(" consol={} declined={} rec={} forced_ok={} forced_fail={} forced_lost={} entries={}",
                          g_nd_af_consol, h.consol_declined, h.consol_rec, fb.forced_ok, fb.forced_fail,
                          fb.forced_lost, h.consol.size());
      fb.forced_ok = fb.forced_fail = fb.forced_lost = 0;
    }
  }
  NdLog(line);
  h.consol_rec = h.consol_declined = 0;
  h.heads = h.gated = h.fallback = h.runs = h.members = h.skipped = h.markers = h.og_entries = 0;
  h.runs_g = h.members_g = h.skipped_g = 0;
  h.why = {};
}

// From NdAfRunsDestroy (NdDestroyObjects): the pipelines are gone with the renderer objects.
void Gta4NativeGraphicsSystem::NdAfMemberDestroy() {
  nd_af_mp_frame_ = nd_af_live_frame_ = nd_af_live_open_ = nd_af_replay3_ = false;
  if (!nd_af_mp_) return;
  NdAfMemberState::Ovs& o = nd_af_mp_->ovs;
  auto* vulkan_provider = provider_ ? static_cast<ui::vulkan::VulkanProvider*>(provider_.get()) : nullptr;
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (device) {
    const auto& dfn = device->functions();
    for (NdAfBlockState::Page* page : {&o.stock, &o.nd}) {
      if (page->mapping) dfn.vkUnmapMemory(device->device(), page->memory);
      if (page->buffer) dfn.vkDestroyBuffer(device->device(), page->buffer, nullptr);
      if (page->memory) dfn.vkFreeMemory(device->device(), page->memory, nullptr);
      *page = NdAfBlockState::Page{};
    }
  }
  nd_af_mp_.reset();
}
