// Native Deferred, phase R0: gates and instrumentation on the CURRENT path. Nothing
// here changes what is recorded while every cvar below is at its default (0 / off);
// the per-draw hooks in RecordNativeFrame / BindCommonDrawState are one bool
// test then (nd_frame_active_, nd_census_frame_), and nd_ is never allocated.
//
// Included by graphics_system.cpp inside namespace rex::graphics::gta4_native,
// after the class definition (member definitions of Gta4NativeGraphicsSystem),
// next to quest/lean/*.inc. Order: nd_common.inc (cvars, state, frame latch,
// slot completion), nd_stats.inc, nd_census.inc, nd_probe.inc (R0 ps41 readback, R0
// shader dumps).
//
// Logcat tag GTA4ND (one line per record; see each file for the formats).
// Cvars change live (live_cvar.sh / <files>/live_cvars.txt):
//  * gta4_quest_nd_stats N        R0: pipeline statistics of every title render
//                                 scope of every N-th recorded frame (0 = off);
//  * gta4_quest_nd_census N       R0: collect N frames, print once (also to
//                                 <user folder>/nd_census_<n>.txt). Edge
//                                 triggered: writing a new non-zero value arms a
//                                 new census (1 -> 30 -> 31 ...; a running one
//                                 reports first); writing 0 does not stop it;
//  * gta4_quest_nd_probe_ps41 K   R0: read back ps41's target before/after the
//                                 next ps41 draw. Edge triggered like the census
//                                 (write 1, 2, 3, 4 for four scenes);
//  * gta4_quest_nd_dump_shaders   R0: one-shot SPIR-V dumps of the deferred
//                                 lighting shaders as they register (also
//                                 setprop debug.gta4.nd_dump_shaders 1; needs a
//                                 relaunch: shaders register at load);
//  * gta4_quest_right_fsr_from_left R0 (quest/stereo/stereo_tape.cpp; also setprop
//                                 debug.gta4.right_fsr_from_left 0/1).
// R1: gta4_quest_nd_light (nd_capture.inc, light capture; it also makes
// nd_frame_active_ true) and gta4_quest_nd_validate_* (nd_validate.inc, the O-V
// validator), latched from NdLatch below.
// R7: gta4_quest_nd_geom_probe, gta4_quest_nd_tinycap, gta4_quest_nd_split_probe
// (nd_probe.inc, NdR7*; they need nd_ for NdClassifyDraw and make nd_frame_active_
// true).
// R7 v2 V0: nd_masks.inc (constant-group masks of shaders and commands, run keys;
// included below), the census E6-V2 riding on gta4_quest_nd_census (nd_census.inc
// NdCensusV2*, nd_v2_) and the E9 run probe gta4_quest_nd_run_probe / _key
// (nd_probe.inc NdE9*, nd_e9_; makes nd_frame_active_ true).
// gta4_quest_nd_tile_properties (vulkan_device.cpp, relaunch) is the G0 query;
// gta4_quest_nd_stats_feature (vulkan_device.cpp, relaunch, default off) enables the
// device feature pipelineStatisticsQuery that R0 needs.

#include "deferred/nd_types.h"

REXCVAR_DEFINE_UINT32(gta4_quest_nd_stats, 0, "GTA IV/Graphics/Native Renderer",
                      "R0: pipeline statistics (FS/VS invocations, clipping in/out) of every "
                      "title render scope, split by draw class, every N-th recorded frame; logcat "
                      "GTA4ND 'stats'. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_census, 0, "GTA IV/Graphics/Native Renderer",
                      "R0: G-buffer census over N recorded frames, printed once (logcat "
                      "GTA4ND 'census'). Edge triggered: a new non-zero value arms a new census. "
                      "0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_probe_ps41, 0, "GTA IV/Graphics/Native Renderer",
                      "R0: read back the ps41 target (left eye window, RGBA) before and "
                      "after the next ps41 draw; logcat GTA4ND 'ps41'. Edge triggered: each new "
                      "non-zero value takes one capture. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_nd_dump_shaders, false, "GTA IV/Graphics/Native Renderer",
                    "R0 / R1: write the SPIR-V (stock and final) of every deferred_lighting_* "
                    "shader to <user folder>/nd_shaders as they register (or setprop "
                    "debug.gta4.nd_dump_shaders 1)");
REXCVAR_DEFINE_BOOL(gta4_quest_right_fsr_from_left, true, "GTA IV/Graphics/Native Renderer",
                    "R0: the right eye's replay of a foveated scope takes the left scope's "
                    "own rate attachment (fixes the right eye of ps41 running unfoveated); "
                    "setprop debug.gta4.right_fsr_from_left 0/1 overrides. Default on: L == R foveation (the stale pDepthAttachment gave the right eye an arbitrary rate map), -0.79 ms/frame paired at VRS 4")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {

constexpr const char* kNdLogTag = "GTA4ND";
// Pipeline statistics: queries per frame slot (2 indices per segment: a
// multiview scope uses 2 consecutive queries).
constexpr uint32_t kNdStatsQueries = 4096;
constexpr uint32_t kNdStatsValues = 4;  // VS invocations, clipping in, clipping out, FS invocations
constexpr VkQueryPipelineStatisticFlags kNdStatsFlags =
    VK_QUERY_PIPELINE_STATISTIC_VERTEX_SHADER_INVOCATIONS_BIT |
    VK_QUERY_PIPELINE_STATISTIC_CLIPPING_INVOCATIONS_BIT |
    VK_QUERY_PIPELINE_STATISTIC_CLIPPING_PRIMITIVES_BIT |
    VK_QUERY_PIPELINE_STATISTIC_FRAGMENT_SHADER_INVOCATIONS_BIT;
constexpr uint64_t kNdPs41Hash = 0xA11692B372C58D98ull;
// quest_stereo::NdScopeInfo (stereo_tape.cpp) bits of the scope just begun;
// bits 8..15 carry the debug.gta4.vrs level.
constexpr uint32_t kNdScopeFoveated = 1u;   // left scope began with the VRS rate map
constexpr uint32_t kNdScopeMultiview = 2u;  // one multiview pass (both eyes)
constexpr uint32_t kNdScopeDead = 4u;       // Dead skip: never begun
constexpr uint32_t kNdScopeWindowed = 8u;   // Eye window

void NdLog(const std::string& line) {
#if REX_PLATFORM_ANDROID
  __android_log_write(ANDROID_LOG_WARN, kNdLogTag, line.c_str());
#else
  REXLOG_INFO("{}: {}", kNdLogTag, line);
#endif
}

// "deferred_lighting/deferred_lighting_ps41.bin" -> "deferred_lighting_ps41".
std::string_view NdShortName(std::string_view filename) {
  if (filename.empty()) return "-";
  const size_t slash = filename.find_last_of("/\\");
  if (slash != std::string_view::npos) filename.remove_prefix(slash + 1);
  if (filename.size() > 4 && filename.substr(filename.size() - 4) == ".bin")
    filename.remove_suffix(4);
  return filename;
}

// gta4_quest_r112 bit 1, quest/cpu/r112_cuts.inc: the recorder's per-draw file-name tests from
// NativeShader::quest_nd_name_class (set once at RegisterShader from the immutable file name,
// quest_r112::NameClassOf); bit off, or a class never computed: the string tests as before. Check bit
// 1: the string answer is computed as well, compared (nc_bad) and used.
template <typename Shader>
bool NdIsLightingShader(const Shader* shader) {
  if (!shader) return false;
  if ((g_r112 & quest_r112::kNameClass) && (shader->quest_nd_name_class & quest_r112::kNcKnown)) [[likely]] {
    const bool fast = (shader->quest_nd_name_class & quest_r112::kNcLighting) != 0;
    if (g_r112_check & quest_r112::kNameClass) [[unlikely]]
      return R112CheckName(fast, NdShortName(shader->filename).starts_with("deferred_lighting"));
    return fast;
  }
  return NdShortName(shader->filename).starts_with("deferred_lighting");
}
template <typename Shader>
bool NdIsPs41File(const Shader* shader) {
  if ((g_r112 & quest_r112::kNameClass) && (shader->quest_nd_name_class & quest_r112::kNcKnown)) [[likely]] {
    const bool fast = (shader->quest_nd_name_class & quest_r112::kNcPs41File) != 0;
    if (g_r112_check & quest_r112::kNameClass) [[unlikely]]
      return R112CheckName(fast, shader->filename.find("deferred_lighting_ps41.bin") != std::string::npos);
    return fast;
  }
  return shader->filename.find("deferred_lighting_ps41.bin") != std::string::npos;
}

constexpr uint64_t NdMix(uint64_t hash, uint64_t value) {
  uint64_t x = hash ^ (value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2));
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  x ^= x >> 31;
  return x ? x : 1;
}

// R0 draw classes (one query segment per run of equal classes in a scope).
// NdClassifyDraw assigns them (stats and census agree).
enum NdDrawClass : uint8_t {
  kNdClassOther,
  kNdClassGbuf,    // into this frame's G-buffer target before the first light pass
  kNdClassMark,    // LightPassRole::kLocalStencilSetup (stencil marks of local lights)
  kNdClassLight,   // kLocalContribution
  kNdClassSun,     // kGlobalContribution (ps0)
  kNdClassAmb,     // kAmbientVolume (ps27/ps28)
  kNdClassPs41,
  kNdClassCount,
};
constexpr const char* kNdClassNames[kNdClassCount] = {"other", "gbuf", "mark", "light",
                                                      "sun",   "amb",  "ps41"};

// Why NdClassifyDraw did (not) take a draw as G-buffer (census counters).
enum NdGbufWhy : uint8_t {
  kNdGbufWhyYes,       // G-buffer draw
  kNdGbufWhyLighting,  // deferred_lighting_* shader on the G-buffer target (not geometry)
  kNdGbufWhyClosed,    // G-buffer target after the first light pass / depth handoff
  kNdGbufWhyForeign,   // G-buffer depth with a colour attachment outside the G-buffer set
  kNdGbufWhyNo,        // another target, or a light / ps41 draw
};

// 4-byte UNORM colour formats of the G-buffer MRT (RT0..RT2 are k_8_8_8_8 on the
// guest; VkFormat 37 in the gpu_scopes keys).
constexpr bool NdIsGbufColorFormat(VkFormat format) {
  switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_A8B8G8R8_UNORM_PACK32:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
      return true;
    default:
      return false;
  }
}
// The smallest G-buffer (eye) target: excludes the 256x256 / 128x128 / 1280 shadow
// and reflection scopes the title renders before the eye G-buffer.
constexpr uint32_t kNdGbufMinSize = 512;

}  // namespace

// Constant-group masks and run keys (RegisterShader, census E6-V2, E9 probe).
#include "deferred/nd_masks.inc"

// ---------------------------------------------------------------- state --
struct Gta4NativeGraphicsSystem::NdState {
  uint32_t frame = 0;  // recorded frames since nd_ was created

  // --- G-buffer classification (NdClassifyDraw; R0 stats and R0 census) ---
  // The title's RenderPhase markers do not say which draws are G-buffer: the
  // kSceneToGBuffer marker (sub_8267D528) wraps ~60 draws per frame and also
  // water / emissive / deferred_lighting draws, while most G-buffer geometry is
  // drawn outside it (render_phase kUnknown). The G-buffer is identified by its
  // target instead: per frame, the first targets (at most 4 sets) with RT0..RT2
  // active in 4-byte colour formats + an active depth-stencil, at least
  // kNdGbufMinSize, not a reflection target. A draw is G-buffer when its depth is
  // a set's depth and every active colour attachment is one of that set's RTs
  // (depth-only draws included), before the frame's first light pass (light /
  // mark / sun / ambient role, once a set exists; not the kLightsToScreen
  // marker), ps41 or depth handoff, and its shaders are not deferred_lighting_*.
  struct GbufSet {
    uint32_t rt[3] = {};  // guest surface handles of RT0..RT2
    uint32_t depth = 0;   // guest handle of the depth-stencil
    VkFormat formats[3] = {VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED};
    VkFormat depth_format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0;  // logical
  };
  std::array<GbufSet, 4> gbuf_sets{};
  uint32_t gbuf_set_count = 0;  // this frame
  bool gbuf_closed = false;     // this frame's G-buffer ended (first light pass / depth handoff)

  // --- R0 pipeline statistics (nd_stats.inc) ---
  struct StatsSegment {
    uint32_t query = 0;
    uint8_t cls = kNdClassOther;
    bool mv = false;  // multiview scope: the query spans 2 indices (one per view)
  };
  struct StatsScope {
    uint32_t command_index = 0;
    uint8_t kind = 0;  // 0 not recorded by stereo, 1 eye, 2 mixed, 3 shared
    bool mv = false;   // begun as one multiview pass (both eyes: values cover both)
    bool fov = false;  // the left scope began with the VRS rate map (coarse FS invocations)
    uint32_t vrs = 0;  // debug.gta4.vrs level at the begin
    uint32_t width = 0, height = 0;
    // Left-eye render area actually begun (window); both eye areas for mv.
    uint64_t px_window = 0;
    uint64_t target_id = 0;  // attachment views + render area (gbuf_px dedupe)
    std::string attachments;
    uint32_t color_count = 0;
    bool depth = false;
    uint32_t draws = 0;
    std::array<uint32_t, kNdClassCount> class_draws{};
    // The first two distinct pixel shaders (pointer for the comparison, name kept).
    std::array<const NativeShader*, 2> ps{};
    std::array<std::string, 2> ps_name{};
    uint32_t first_segment = 0, segments = 0;
  };
  struct StatsSlot {
    VkQueryPool pool = VK_NULL_HANDLE;
    bool pending = false;     // recorded, results not read yet
    uint32_t frame = 0;       // NdState::frame of the recording
    uint32_t submitted = 0;   // the renderer's submitted_frame (diagnostic_submitted_frame_)
    uint32_t used = 0;        // query indices used
    uint32_t overflow = 0;    // segments dropped (pool full)
    uint32_t dead_scopes = 0; // dead-skipped scopes (never begun: no queries)
    std::vector<StatsScope> scopes;
    std::vector<StatsSegment> segments;
  };
  std::array<StatsSlot, 2> stats_slots{};
  uint32_t stats_counter = 0;
  int stats_supported = -1;  // -1 unknown, 0 no, 1 yes (gta4_quest_nd_stats_feature)
  uint32_t stats_slot = 0;   // slot of the frame being recorded
  bool scope_open = false, segment_open = false;
  uint8_t segment_class = kNdClassOther;
  uint32_t stats_skipped_pending = 0, stats_not_ready = 0;

  // --- R0 census (nd_census.inc) ---
  uint32_t census_value = 0;  // last seen cvar value (edge trigger)
  uint32_t census_left = 0, census_total = 0, census_frames = 0;
  uint32_t census_count = 0;  // reports written (file <user folder>/nd_census_<n>.txt)
  uint32_t census_windowed_frames = 0, census_full_frames = 0;
  // Pipeline rows (G-buffer), first-seen order; index by key.
  std::vector<quest_nd::NdGbufPipelineRow> rows;
  std::vector<std::pair<std::string, std::string>> row_names;  // VS, PS short names
  std::unordered_map<uint64_t, uint32_t> row_index;
  uint32_t gbuf_draws = 0;
  // Classification evidence (NdClassifyDraw): draws the old kSceneToGBuffer
  // marker would have taken, of them also G-buffer by target; G-buffer draws
  // without colour writes (depth-only) / writing 1..2 of RT0..RT2 (own write mask);
  // draws on the G-buffer target refused (deferred_lighting shaders, after the
  // first light pass / handoff) or on its depth with a foreign colour target.
  uint32_t gbuf_phase_draws = 0, gbuf_phase_overlap = 0, gbuf_depth_only = 0, gbuf_subset = 0;
  uint32_t gbuf_lighting = 0, gbuf_after_close = 0, gbuf_foreign = 0;
  uint32_t frame_gbuf_draws = 0;          // this frame
  std::vector<uint32_t> gbuf_per_frame;   // G-buffer draws of each census frame
  uint32_t gbuf_found_frames = 0, gbuf_multi_set_frames = 0;
  GbufSet gbuf_last_set{};       // set 0 of the last frame that had one
  quest_nd::NdRunStats runs{};
  struct RunTracker {
    bool active = false;
    uint64_t key = 0;
    uint32_t length = 0;
  };
  std::array<RunTracker, 3> run{};
  uint64_t run_target = 0;
  bool run_break = true;
  // Bounds per (VB, generation, stream layout, IB range): object space.
  std::unordered_map<uint64_t, quest_nd::NdDrawBounds> bounds;
  quest_nd::NdEyeCullStats eye{};
  uint32_t eye_no_bank = 0, eye_skinned = 0, eye_nonfloat = 0, eye_no_buffer = 0, eye_up = 0;
  // Unknown because: AABB scan incomplete / VS reads the vertex index / the
  // draw's c8..c11 fail clip.w == -view.z (not a perspective WVP for c4..c7).
  uint32_t eye_partial = 0, eye_vidx = 0, eye_inconsistent = 0;
  uint32_t wvp_rows_on = 0, wvp_cols_on = 0, wvp_checked = 0;
  // Self-check (AABB centre, row-vector WVP): clip.w == -view.z through c4..c7
  // (WorldView); centre in front / in the full viewport / in each eye window
  // (and in either window with v mirrored: a Y-convention check).
  uint32_t wvp_consistent = 0, centre_front = 0, centre_frustum = 0;
  uint32_t centre_in_left = 0, centre_in_right = 0, centre_in_either = 0, centre_in_either_yflip = 0;
  uint32_t eye_out_frustum = 0;  // outside the whole viewport for both eyes (in out_both)
  uint32_t eye_behind_all = 0;   // every corner w <= 0 (in out_both)
  uint32_t wvp_dumps = 0;
  std::array<uint64_t, 3> wvp_dumped_vs{};
  std::vector<std::string> wvp_lines;  // the dumps, repeated in the report / file
  // This frame's eye windows (stereo layer) and right-eye clip offset.
  bool windows = false;
  float right_offset[4] = {}, left_window[4] = {}, right_window[4] = {};
  // d810: the depth surface the depth handoff wrote this frame, its consumers
  // until the next clear of it.
  uint32_t d810_handle = 0, d810_last_handle = 0;
  bool d810_active = false;
  bool seen_lights = false;
  struct ConsumerRow {
    uint64_t key = 0;
    uint32_t draws = 0;
    uint32_t phase = 0, role = 0;
    bool after_lights = false;
    std::string vs, ps;
    uint32_t st_enable = 0, st_func = 0, st_ref = 0, st_mask = 0, st_wmask = 0, st_pass = 0,
             st_fail = 0, st_zfail = 0, st_two_sided = 0, ccw_func = 0, ccw_pass = 0;
    uint32_t depth_enable = 0, depth_func = 0, depth_write = 0, color_write_mask = 0;
  };
  std::vector<ConsumerRow> d810_rows;
  std::unordered_map<uint64_t, uint32_t> d810_index;
  struct SampleRow {
    uint64_t key = 0;
    uint32_t draws = 0, phase = 0, texture = 0, texture_format = 0, depth = 0;
    bool packed_alias = false;
    std::string ps;
  };
  std::vector<SampleRow> sample_rows;
  std::unordered_map<uint64_t, uint32_t> sample_index;

  // --- R0 ps41 probe (nd_probe.inc) ---
  uint32_t probe_value = 0;
  bool probe_requested = false;
  bool probe_before = false;  // the before copies of this frame's capture are recorded
  bool probe_pending = false;
  uint32_t probe_misses = 0;        // armed frames whose ps41 draw got no after copy
  bool probe_miss_logged = false;   // the reason of a miss is logged once per arm
  uint32_t probe_slot = 0, probe_frame = 0, probe_submitted = 0;
  VkBuffer probe_buffer = VK_NULL_HANDLE;
  VkDeviceMemory probe_memory = VK_NULL_HANDLE;
  uint8_t* probe_mapping = nullptr;
  VkDeviceSize probe_capacity = 0, probe_allocation = 0;
  uint32_t probe_memory_type = UINT32_MAX;
  // Every bound colour target ps41 may write (non-zero write mask), each copied
  // before (offset) and after (offset + bytes) the draw.
  struct ProbeTarget {
    uint32_t rt = 0, surface = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkRect2D rect{};
    bool windowed = false;
    VkDeviceSize offset = 0, bytes = 0;
    uint32_t write_mask = 0, blend = 0, blend_enable = 0;
  };
  std::vector<ProbeTarget> probe_targets;
  std::array<uint32_t, 4> probe_masks{};  // colour write mask nibble of RT0..RT3
  uint32_t probe_bound = 0;               // colour attachment mask of the scope
  std::string probe_skipped;              // write-masked RTs that could not be copied
  uint32_t probe_count = 0;
};

// ---------------------------------------------------------------- frame --
// RecordNativeFrame, before any scope: latch the cvars for this frame, reset
// this slot's query pool when the frame takes statistics.
void Gta4NativeGraphicsSystem::NdLatch(VkCommandBuffer command_buffer) {
  nd_frame_active_ = nd_census_frame_ = nd_stats_frame_ = nd_probe_armed_ = false;
  nd_vs_bank_valid_ = false;
  // Light capture (nd_capture.inc), then the O-V validator (nd_validate.inc),
  // which samples only frames that capture.
  nd_light_frame_ = false;
  NdLightLatch();
  NdOvLatch();
  // R7 in-game probes E2/E3/E4 (nd_probe.inc): they classify draws, so they need nd_.
  const bool r7_probe = NdR7Latch();
  // R7 v2 E9 run probe (nd_probe.inc): classifies draws too.
  const bool e9_probe = NdE9Latch();
  // R7 v2 E8 triangle-cull probe (nd_cull_probe.inc): classifies draws too.
  const bool cull_probe = NdCullLatch();
  NdGeomLatch();  // R7 v2 S4 C1a live (nd_af_oracle.inc): needs no nd_
  // O-G oracle (nd_og_oracle.inc), after NdGeomLatch: a sample frame classifies draws.
  const bool og_frame = NdOgLatch();
  // R7 v2 A-full S8 (nd_af_block.inc, gta4_quest_nd_runs): runs need nd_ and the masks.
  const bool af_block = NdAfBlockLatch();
  NdAfRunsLatch(af_block);  // R7 v2 A-full S9 (nd_af_runs.inc): the run path in shadow
  // R7 v2 D3 GPU cull (nd_gcull.inc): after E8 (they exclude each other) and A-full (live frames).
  const bool gc_frame = NdGcLatch();
  if (nd_) {
    nd_->gbuf_set_count = 0;
    nd_->gbuf_closed = false;
  }
#if REX_PLATFORM_ANDROID
  quest_stereo::SetNdFlags(REXCVAR_GET(gta4_quest_right_fsr_from_left) ? 1u : 0u);
#endif
  const uint32_t stats_period = REXCVAR_GET(gta4_quest_nd_stats);
  const uint32_t census_value = REXCVAR_GET(gta4_quest_nd_census);
  const uint32_t probe_value = REXCVAR_GET(gta4_quest_nd_probe_ps41);
  // R7 v2 (nd_masks.inc): the lean producer's NdCmd masks while the census cvar is
  // non-zero or the E9 probe runs an A key (one relaxed store per frame).
  NdMasksLatch(census_value != 0 || af_block);
  if (!nd_) {
    if (!stats_period && !census_value && !probe_value && !r7_probe && !e9_probe && !cull_probe &&
        !og_frame && !af_block && !gc_frame) {
      nd_frame_active_ = nd_light_frame_;  // The light hooks ride on nd_frame_active_
      return;
    }
    nd_ = std::make_shared<NdState>();
  }
  NdState& s = *nd_;
  ++s.frame;
  if (census_value != s.census_value) {
    s.census_value = census_value;
    // A change to 0 leaves a running census alone (it reports when its N frames
    // are done); a new non-zero value while one runs reports that one first.
    if (census_value && s.census_left > 0) {
      NdLog(fmt::format("census re-armed after {} of {} frames: partial report", s.census_frames,
                        s.census_total));
      NdCensusReport();
      s.census_left = 0;
    }
    if (census_value) {
      // A new census: everything collected before is dropped (the bounds cache
      // is kept; the WVP dumps are taken again).
      const uint32_t frames = std::min<uint32_t>(census_value, 3600);
      s.rows.clear();
      s.row_names.clear();
      s.row_index.clear();
      s.gbuf_draws = 0;
      s.runs = {};
      s.run = {};
      s.eye = {};
      s.eye_no_bank = s.eye_skinned = s.eye_nonfloat = s.eye_no_buffer = s.eye_up = 0;
      s.eye_partial = s.eye_vidx = s.eye_inconsistent = 0;
      s.wvp_rows_on = s.wvp_cols_on = s.wvp_checked = 0;
      s.wvp_consistent = s.centre_front = s.centre_frustum = 0;
      s.centre_in_left = s.centre_in_right = s.centre_in_either = s.centre_in_either_yflip = 0;
      s.eye_out_frustum = s.eye_behind_all = 0;
      s.wvp_dumps = 0;
      s.wvp_dumped_vs = {};
      s.wvp_lines.clear();
      s.gbuf_phase_draws = s.gbuf_phase_overlap = s.gbuf_depth_only = s.gbuf_subset = 0;
      s.gbuf_lighting = s.gbuf_after_close = s.gbuf_foreign = 0;
      s.frame_gbuf_draws = 0;
      s.gbuf_per_frame.clear();
      s.gbuf_found_frames = s.gbuf_multi_set_frames = 0;
      s.gbuf_last_set = {};
      s.d810_rows.clear();
      s.d810_index.clear();
      s.sample_rows.clear();
      s.sample_index.clear();
      s.d810_last_handle = 0;
      s.census_frames = s.census_windowed_frames = s.census_full_frames = 0;
      s.census_left = s.census_total = frames;
      NdLog(fmt::format("census armed: {} frames", frames));
    }
  }
  nd_census_frame_ = s.census_left > 0;
  if (probe_value != s.probe_value) {
    s.probe_value = probe_value;
    if (probe_value) {
      s.probe_requested = true;
      s.probe_misses = 0;
      s.probe_miss_logged = false;
    }
  }
  nd_probe_armed_ = s.probe_requested && !s.probe_pending;
  s.probe_before = false;
  if (stats_period) {
    if (++s.stats_counter >= stats_period) {
      s.stats_counter = 0;
      nd_stats_frame_ = NdStatsBeginFrame(command_buffer);
    }
  } else {
    s.stats_counter = 0;
  }
  if (nd_census_frame_) NdCensusBeginFrame();
  nd_frame_active_ = nd_census_frame_ || nd_stats_frame_ || nd_probe_armed_ || nd_light_frame_ ||
                     nd_r7_frame_ || nd_e9_frame_ || nd_cull_frame_ || nd_af_block_frame_ || nd_gc_frame_;
}

// RecordNativeFrame exit (scope exit after NdLatch).
void Gta4NativeGraphicsSystem::NdEndFrame() {
  // The validator reads the capture slot at its frame end, so the slot stays
  // visible (nd_light_frame_) until both are done.
  NdLightEndFrame();
  NdOvEndFrame();
  NdR7EndFrame();  // R7 probes (nd_probe.inc)
  NdE9EndFrame();  // R7 v2 E9 run probe (nd_probe.inc)
  NdCullEndFrame();  // R7 v2 E8 triangle-cull probe (nd_cull_probe.inc)
  NdGcEndFrame();    // R7 v2 D3 GPU cull (nd_gcull.inc)
  NdGeomEndFrame();  // R7 v2 S4 C1a live (nd_af_oracle.inc)
  NdOgEndFrame();    // O-G oracle (nd_og_oracle.inc)
  NdAfBlockEndFrame();  // R7 v2 A-full S8 (nd_af_block.inc): the last run, the cache's frame end
  NdAfRunsEndFrame();   // R7 v2 A-full S9 (nd_af_runs.inc): after the last run was observed
  NdRec1EndFrame();     // A5 F1 (nd_rec1.inc): the record check (after the plans and the walk), logs
  nd_light_frame_ = false;
  if (!nd_) {
    nd_frame_active_ = false;
    return;
  }
  NdState& s = *nd_;
  if (nd_stats_frame_) {
    NdState::StatsSlot& slot = s.stats_slots[s.stats_slot];
    // A scope still open here belongs to a failed recording (not submitted).
    slot.pending = !s.scope_open && slot.used > 0;
    s.scope_open = s.segment_open = false;
  }
  if (nd_census_frame_) NdCensusEndFrame();
  if (s.probe_before) {
    // The before copy was recorded but no after copy (the draw was not
    // recorded): drop this capture, try again next frame, give up after 30.
    s.probe_before = false;
    if (++s.probe_misses >= 30) {
      NdLog(fmt::format("ps41 capture abandoned: the ps41 draw was not recorded in {} armed frames "
                        "(write a new value to retry)",
                        s.probe_misses));
      s.probe_requested = false;
      s.probe_misses = 0;
    }
  }
  nd_frame_active_ = nd_census_frame_ = nd_stats_frame_ = nd_probe_armed_ = false;
  nd_vs_bank_valid_ = false;
}

// --------------------------------------------------------- G-buffer class --
// The G-buffer set `target` belongs to (index into gbuf_sets), or -1. With
// may_add, a target that has the G-buffer shape (RT0..RT2 4-byte colour + depth,
// >= kNdGbufMinSize, not a reflection) opens a new set when it matches none.
int Gta4NativeGraphicsSystem::NdGbufTargetSet(const NativeRenderingTarget& target, bool may_add) {
  NdState& s = *nd_;
  if (target.is_reflection || !target.depth_stencil_attachment_active || !target.depth_surface)
    return -1;
  const uint32_t depth = target.depth_surface->descriptor.handle;
  uint32_t rt[kRenderTargetCount] = {};
  for (uint32_t index = 0; index < kRenderTargetCount; ++index) {
    if (!(target.color_attachment_mask & (1u << index))) continue;
    rt[index] = target.color_surfaces[index] ? target.color_surfaces[index]->descriptor.handle
                                             : 0xFFFFFFFFu;
  }
  for (uint32_t set = 0; set < s.gbuf_set_count; ++set) {
    const NdState::GbufSet& g = s.gbuf_sets[set];
    if (g.depth != depth) continue;
    bool subset = true;
    for (uint32_t index = 0; index < kRenderTargetCount && subset; ++index) {
      if (!(target.color_attachment_mask & (1u << index))) continue;
      subset = index < 3 && rt[index] == g.rt[index];
    }
    if (subset) return int(set);
  }
  if (!may_add || s.gbuf_set_count >= s.gbuf_sets.size()) return -1;
  // Exactly RT0..RT2: a set never holds RT3, so a 4-target draw would match no
  // set it opened and open a new one per draw.
  if (target.color_attachment_mask != 0x7u) return -1;
  for (uint32_t index = 0; index < 3; ++index) {
    if (!target.color_surfaces[index] || !NdIsGbufColorFormat(target.color_formats[index]))
      return -1;
  }
  const uint32_t w = target.logical_width ? target.logical_width : target.width;
  const uint32_t h = target.logical_height ? target.logical_height : target.height;
  if (w < kNdGbufMinSize || h < kNdGbufMinSize) return -1;
  NdState::GbufSet& g = s.gbuf_sets[s.gbuf_set_count];
  g = {};
  for (uint32_t index = 0; index < 3; ++index) {
    g.rt[index] = rt[index];
    g.formats[index] = target.color_formats[index];
  }
  g.depth = depth;
  g.depth_format = target.depth_format;
  g.width = w;
  g.height = h;
  return int(s.gbuf_set_count++);
}

// One draw (also each draw merged into a recorded command). Idempotent for a
// given draw: R0 calls it before the draw, R0 after; both get one answer.
uint8_t Gta4NativeGraphicsSystem::NdClassifyDraw(const NativeCommand& command,
                                                 const NativeRenderingTarget& target,
                                                 uint8_t* why) {
  NdState& s = *nd_;
  if (why) *why = kNdGbufWhyNo;
  const NativePipelineState* state = command.pipeline_state.get();
  const NativeShader* vs = state ? state->vertex_shader_resource : nullptr;
  const NativeShader* ps = state ? state->pixel_shader_resource : nullptr;
  if (NdIsPs41(command)) {
    if (s.gbuf_set_count) s.gbuf_closed = true;
    return kNdClassPs41;
  }
  uint8_t light = kNdClassOther;
  switch (command.lighting.role) {
    case LightPassRole::kLocalStencilSetup: light = kNdClassMark; break;
    case LightPassRole::kLocalContribution: light = kNdClassLight; break;
    case LightPassRole::kGlobalContribution: light = kNdClassSun; break;
    case LightPassRole::kAmbientVolume: light = kNdClassAmb; break;
    default: break;
  }
  // The first light pass ends the G-buffer, once there is one (light draws of a
  // reflection / shadow pass rendered before the eye G-buffer do not). By the
  // draw's light role only: the title's kLightsToScreen marker is as unreliable
  // as kSceneToGBuffer (the phase stack is not reset per frame; the first day
  // census has phase 2 on forward draws after the lights and phase 1 on the
  // light draws themselves), so it could end a frame's G-buffer early.
  if (light != kNdClassOther && s.gbuf_set_count) s.gbuf_closed = true;
  if (light != kNdClassOther) return light;
  const int set = NdGbufTargetSet(target, !s.gbuf_closed);
  if (set < 0) {
    // G-buffer depth under a colour target outside the set (census evidence).
    if (why && !s.gbuf_closed && target.depth_stencil_attachment_active && target.depth_surface) {
      for (uint32_t i = 0; i < s.gbuf_set_count; ++i)
        if (s.gbuf_sets[i].depth == target.depth_surface->descriptor.handle) *why = kNdGbufWhyForeign;
    }
    return kNdClassOther;
  }
  if (s.gbuf_closed) {
    if (why) *why = kNdGbufWhyClosed;
    return kNdClassOther;
  }
  const auto lighting_shader = [](const NativeShader* shader) {
    return NdIsLightingShader(shader);  // R11 R2 (bit 1); off: the string test as before
  };
  if (lighting_shader(vs) || lighting_shader(ps)) {
    if (why) *why = kNdGbufWhyLighting;
    return kNdClassOther;
  }
  if (why) *why = kNdGbufWhyYes;
  return kNdClassGbuf;
}

// CompleteNativeFrameSlot, after the slot's fence: results of the frame
// recorded into `slot` are final.
void Gta4NativeGraphicsSystem::NdOnSlotCompleted(uint32_t slot) {
  NdOvOnSlotCompleted(slot);  // R1 O-V results (nd_validate.inc)
  NdOgOnSlotCompleted(slot);  // O-G oracle results (nd_og_oracle.inc)
  NdFogOnSlotCompleted(slot);  // R9-N X-FOG2 / O-FOG results (nd_fog.inc)
  NdGcOnSlotCompleted(slot);   // R7 v2 D3 GPU cull read-back, O-K / O-KT (nd_gcull.inc)
  NdShOnSlotCompleted(slot);   // SH3 O-SH results (nd_af_shadow.inc)
  NdpOclOnSlotCompleted(slot);  // Track C C-1 live O-CL results (quest/ndp/ndp_live.inc)
  NdpOclGOnSlotCompleted(slot);  // S2 pixels: O-CL-G results (quest/ndp/ndp_g_oracle.inc)
  NdRfOnSlotCompleted(slot);   // REFL O-RF results (nd_af_refl.inc)
  if (!nd_ || slot >= 2) return;
  NdState& s = *nd_;
  if (s.stats_slots[slot].pending) NdStatsReport(slot);
  if (s.probe_pending && s.probe_slot == slot) NdProbePs41Analyze();
}

void Gta4NativeGraphicsSystem::NdDestroyObjects() {
  // The validator's Vulkan objects, then the capture state.
  NdOvDestroyObjects();
  NdR7Destroy();  // R7 probes (nd_probe.inc): the zero vertex buffer
  NdE9Destroy();  // R7 v2 E9 run probe
  NdCullDestroy();  // R7 v2 E8 triangle-cull probe
  NdGcDestroy();    // R7 v2 D3 GPU cull: tape worker, buffers, pipelines
  NdOgRelease();    // O-G oracle: scratch twins, compare objects (before nd_geom_)
  NdShRelease();    // SH3 O-SH: scratch twins, compare objects (nd_af_shadow.inc)
  NdpLiveRelease();  // Track C C-1 live: O-CL twins, compare objects, view state (quest/ndp/ndp_live.inc)
  NdRfRelease();    // REFL O-RF: scratch twins, compare objects (nd_af_refl.inc)
  NdGeomDestroy();  // R7 v2 S4 C1a live (variant pipelines are gone: forget them)
  NdAfRunsDestroy();   // R7 v2 A-full S9 (nd_af_runs.inc)
  NdAfBlockDestroy();  // R7 v2 A-full S8 (nd_af_block.inc): pages, tables, pipeline
  nd_v2_.reset();  // R7 v2 census E6-V2 (nd_census.inc)
  nd_light_.reset();
  nd_light_frame_ = false;
  if (!nd_) return;
  NdState& s = *nd_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device =
      vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (vulkan_device) {
    const auto& dfn = vulkan_device->functions();
    const VkDevice device = vulkan_device->device();
    for (auto& slot : s.stats_slots) {
      if (slot.pool) dfn.vkDestroyQueryPool(device, slot.pool, nullptr);
      slot = {};
    }
    if (s.probe_mapping) dfn.vkUnmapMemory(device, s.probe_memory);
    if (s.probe_buffer) dfn.vkDestroyBuffer(device, s.probe_buffer, nullptr);
    if (s.probe_memory) dfn.vkFreeMemory(device, s.probe_memory, nullptr);
  }
  nd_.reset();
  nd_frame_active_ = nd_census_frame_ = nd_stats_frame_ = nd_probe_armed_ = false;
}
