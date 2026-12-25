// ============================================================================
// R7 v2 S4: C1a live + pixel oracle O-C1a. Part of quest/deferred, included by
// graphics_system.cpp after nd_cull_probe.inc (inside namespace rex::graphics::gta4_native).
//
// WHAT. With gta4_quest_nd_bda_fix=2 at launch (nd_probe.inc) every shader keeps its stock
// modules exactly as at 0 and, where the BDA-hole post-pass changed a module, the fixed one
// as a variant (NativeShader::nd_c1a_modules). Here the variants are selected live, per
// pipeline, through the pipeline-key byte nd_geom_variant (bit 0 = C1a):
//   gta4_quest_nd_bda_live 0  off: every draw as today (the lookup tests one bool);
//                          1  every draw whose VS or PS has a variant draws the variant
//                             pipeline (same key + nd_geom_variant 1: the same pipeline
//                             with each stage's module replaced by its C1a variant);
//                          2  as 1 on odd latched frames, stock on even ones (A/B in one
//                             session, e.g. O-T with ovrgpuprofiler).
//   gta4_quest_nd_bda_live_eyes 1 left, 2 right, 3 both (default): the eyes that draw the
//                             variant. 1 / 2 is the pixel oracle O-C1a: with
//                             debug.gta4.stereo 3 (both eyes from the same camera) and
//                             debug.gta4.eye_window_refresh 1 (whole eyes every frame) the two
//                             eye images of a frame are the same bytes, so stock in one eye
//                             and C1a in the other must give diff_px = 0 in every
//                             xr_capture (quest/tools/nd/c1a_oracle.sh, ppm_eye_diff.py), the
//                             method of the E8 cull oracle.
// Both cvars hot-reload and are latched per recorded frame (NdGeomLatch from NdLatch).
//
// HOW (recorder thread).
//  * GetOrCreateDrawPipeline -> NdGeomDrawPipeline(base): per base VkPipeline one entry.
//    The variant is looked up with nd_geom_override_ = 1 through GetOrCreatePipeline with
//    the very inputs the base came from (fans as lists, as GetOrCreateDrawPipelineCore).
//    A miss compiles in the background (no_wait in GetOrCreatePipeline): until the
//    compiler publishes it the draw keeps the base pipeline (exact either way). At most one
//    lookup per entry every kNdGeomRetryFrames. An entry is "failed" (stock for the session,
//    logged with its reason) at once when GetOrCreatePipeline rejected the inputs (its reject
//    reason), could not capture a recipe ("recipe-capture") or the entry's background
//    vkCreateGraphicsPipelines returned an error ("vkCreateGraphicsPipelines" + VkResult, via
//    the entry's job sink); a full compile queue ("queue-full") or a job without a result
//    retries until kNdGeomGiveUpFrames ("never-compiled"). An entry whose stages have no
//    variant of the module they use (NdGeomSelectModules) is "none" (stock).
//    (Fixed: the 10 entries that stayed pending on the headset were EarlyFragment- Tests /
//    colourless pipelines: their recipe identity variant 4..11 fails
//    NativePipelineRecipe::Valid() (0..3) inside Create, so the no-wait job always returned
//    VK_ERROR_INITIALIZATION_FAILED, the drained null result was dropped and every retry enqueued
//    it again. GetOrCreatePipeline now keeps a variant key's identity in 0..3.)
//  * GetOrCreatePipeline (key.nd_geom_variant != 0): NdGeomSelectModules replaces the module
//    of each stage by its variant at the same index (early / late, EarlyFragmentTests,
//    colourless). Override, R2 early-out and empty-fragment modules never match a stock
//    module, so they stay. Variant keys are never stored as recipes; the hash of a key
//    with nd_geom_variant 0 is today's.
//  * Eyes 1 / 2: the left eye's pipeline is returned (the renderer binds it now); the
//    stereo tape learns the right eye's (quest_stereo::NdSetEyePipeline) and records it in
//    place of the left one for every taped bind and scope start of that pipeline
//    (stereo_tape.cpp NdRightPipeline). Shared / mixed scopes (drawn once) and untaped
//    passes use the left eye's pipeline in both eyes.
//
// WHY THE ORACLE IS EVIDENCE. The variant pipeline differs from the stock one only in the
// module words (nd_spirv_clean.h: the same bytes through the same buffer, same ids and
// types). Any difference in RT0..RT2, depth or stencil of a draw that uses it reaches the
// eye image of the eye that drew it; the other eye drew stock in the same frame from the
// same camera. A pass needs the eyes to have drawn different pipelines: variant draws AND
// taped swaps (right-eye binds that played the other eye's pipeline) > 0 for eyes 1 and 2
// alike, else the script says INCONCLUSIVE. Blind spots: shared / mixed scopes and untaped
// passes (one pipeline for both eyes) and differences below the 8-bit eye image (RT0-2,
// depth, stencil that the tonemap quantizes away): a necessary pre-check, not the acceptance
// (O-C1a bit for bit on RT0-2 / depth / stencil, O-G mechanism).
//
// Log (GTA4ND):
//   bda-live armed mode=<m> eyes=<e> variant_shaders=<shaders with a variant module>  (on change)
//   bda-live off
//   bda-live avg mode= eyes= over <n> frames (per frame): lookups= candidates= variant=
//     stock_frame= pending= none= failed= | pipelines ready= pending= none= failed=
//     taped_swaps=<per frame>                                   (every 300 frames, on change)
//   bda-live failed vs=<hash> ps=<hash> reason=<r> vk_result=<VkResult|none>
//     modules=vs:<i>/ps:<i> attempts=<n> after <n> frames       (first 32; i: module index
//     0 early, 1 late, 4/5 EarlyFragmentTests, 8/9 colourless, -1 none)

REXCVAR_DEFINE_UINT32(gta4_quest_nd_bda_live, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 S4: draw with the C1a module variants kept by "
                      "gta4_quest_nd_bda_fix=2: 1 every draw that has one, 2 alternate frames "
                      "(odd = variant). Pipelines compile in the background (stock until ready); "
                      "logcat GTA4ND bda-live. 0 = off")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_bda_live_eyes, 3, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 S4: eyes that draw the C1a variants (1 left, 2 right, 3 both); "
                      "with debug.gta4.stereo 3 and debug.gta4.eye_window_refresh 1 the other eye "
                      "is the in-frame reference of the pixel oracle O-C1a (c1a_oracle.sh)")
    .range(1, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint32_t kNdGeomLogFrames = 300;
constexpr uint32_t kNdGeomRetryFrames = 4;      // one variant lookup per pending entry per 4 frames
constexpr uint32_t kNdGeomGiveUpFrames = 3600;  // ~50 s at 72 Hz: never compiled (no reason seen)
constexpr int32_t kNdGeomJobUnset = INT32_MIN;  // Entry::job before the compiler finished it
enum NdGeomStatus : uint8_t { kNdGeomPending, kNdGeomReady, kNdGeomNone, kNdGeomFailed };
}  // namespace

struct Gta4NativeGraphicsSystem::NdGeomState {
  uint32_t mode = 0, eyes = 3;
  uint32_t armed = 0;           // mode | eyes << 4 of the last latch (0: off)
  uint32_t frame = 0;           // latched frames while armed (alternation, retries)
  bool variant_frame = false;   // this frame draws the variants (in `eyes`)
  bool eye_map_on = false;      // the stereo tape's right-eye map is enabled
  uint32_t eye_epoch = 1;       // entries registered with the tape in this epoch
  bool none = false;            // NdGeomSelectModules found no stage variant (out flag)
  // One variant lookup (NdGeomDrawPipeline -> GetOrCreatePipeline), in / out:
  const char* reason = nullptr;  // out: why no pipeline (reject reason, recipe-capture, queue-full)
  int8_t module_index[2] = {-1, -1};  // out: module index (VS, PS) whose variant was taken
  std::shared_ptr<std::atomic<int32_t>> job;  // in: the entry's background-compile VkResult sink
  struct Entry {
    VkPipeline variant = VK_NULL_HANDLE;
    uint32_t first_frame = 0, next_try = 0, eye_epoch = 0, attempts = 0;
    uint8_t status = kNdGeomPending;
    int8_t module_index[2] = {-1, -1};
    const char* reason = nullptr;  // last reason a lookup gave no pipeline
    // VkResult of this entry's background vkCreateGraphicsPipelines (kNdGeomJobUnset until
    // the compiler thread finished it); written by the job, read here.
    std::shared_ptr<std::atomic<int32_t>> job;
  };
  std::unordered_map<VkPipeline, Entry> entries;
  uint32_t status_count[4] = {};
  uint32_t failed_logs = 0;
  struct Counters {
    uint64_t lookups = 0, candidates = 0, variant = 0, stock_frame = 0, pending = 0, none = 0,
             failed = 0;
    void Add(const Counters& o) {
      lookups += o.lookups; candidates += o.candidates; variant += o.variant;
      stock_frame += o.stock_frame; pending += o.pending; none += o.none; failed += o.failed;
    }
  };
  Counters cur{}, window{};
  uint32_t window_frames = 0;
  // The "bda-live avg" line of the window (then reset); the tape's swap count is taken too.
  std::string TakeWindow() {
    const double n = double(std::max<uint32_t>(window_frames, 1));
    const Counters& w = window;
    std::string text = fmt::format(
        "bda-live avg mode={} eyes={} over {} frames (per frame): lookups={:.1f} candidates={:.1f} "
        "variant={:.1f} stock_frame={:.1f} pending={:.1f} none={:.1f} failed={:.1f} | pipelines "
        "ready={} pending={} none={} failed={} taped_swaps={:.1f}",
        mode, eyes, window_frames, w.lookups / n, w.candidates / n, w.variant / n,
        w.stock_frame / n, w.pending / n, w.none / n, w.failed / n, status_count[kNdGeomReady],
        status_count[kNdGeomPending], status_count[kNdGeomNone], status_count[kNdGeomFailed],
        double(quest_stereo::NdTakeEyePipelineSwaps()) / n);
    window = {};
    window_frames = 0;
    return text;
  }
};

void Gta4NativeGraphicsSystem::NdGeomLatch() {
  nd_geom_live_ = false;
  const uint32_t mode = REXCVAR_GET(gta4_quest_nd_bda_live);
  if (!mode && !nd_geom_) [[likely]] return;
  if (!nd_geom_) nd_geom_ = std::make_shared<NdGeomState>();
  NdGeomState& g = *nd_geom_;
  const uint32_t eyes = std::clamp<uint32_t>(REXCVAR_GET(gta4_quest_nd_bda_live_eyes), 1, 3);
  const uint32_t armed = mode ? (std::min<uint32_t>(mode, 2) | eyes << 4) : 0u;
  if (armed != g.armed) {
    if (g.armed && g.window_frames) NdLog(g.TakeWindow());
    g.window = {};
    g.window_frames = 0;
    (void)quest_stereo::NdTakeEyePipelineSwaps();
    // The tape's right-eye map belongs to one (mode, eyes): forget it, re-register lazily.
    quest_stereo::NdClearEyePipelines();
    g.eye_map_on = false;
    ++g.eye_epoch;
    g.armed = armed;
    if (armed) {
      uint32_t variant_shaders = 0;
      for (const auto& shader : shader_resources_)
        variant_shaders += shader && shader->nd_c1a_mask ? 1u : 0u;
      NdLog(fmt::format(
          "bda-live armed mode={} eyes={}: draws whose VS / PS has a C1a variant use the variant "
          "pipeline{} in the {} (stock until compiled); variant_shaders={}{}",
          std::min<uint32_t>(mode, 2), eyes, mode == 2 ? " on odd frames" : "",
          eyes == 3 ? "both eyes" : eyes == 1 ? "left eye (right: stock)" : "right eye (left: stock)",
          variant_shaders,
          variant_shaders ? ""
                          : " (none: launch with gta4_quest_nd_bda_fix=2, or gta4_quest_k1_eye_affine / "
                            "_shadow_i32 = 2 for the K1 variants)"));
    } else {
      NdLog("bda-live off");
    }
  }
  g.mode = armed ? std::min<uint32_t>(mode, 2) : 0;
  g.eyes = eyes;
  g.cur = {};
  if (!g.mode) return;
  ++g.frame;
  g.variant_frame = g.mode == 1 || (g.frame & 1u);
  const bool map_on = g.eyes != 3 && g.variant_frame;
  if (map_on != g.eye_map_on) {
    quest_stereo::NdEnableEyePipelines(map_on);
    g.eye_map_on = map_on;
  }
  nd_geom_live_ = true;
}

void Gta4NativeGraphicsSystem::NdGeomEndFrame() {
  if (!nd_geom_) [[likely]] return;
  NdGeomState& g = *nd_geom_;
  const bool live = nd_geom_live_;
  nd_geom_live_ = false;
  nd_geom_override_ = 0;
  if (!live) return;
  g.window.Add(g.cur);
  g.cur = {};
  if (++g.window_frames >= kNdGeomLogFrames) NdLog(g.TakeWindow());
}

void Gta4NativeGraphicsSystem::NdGeomDestroy() {
  nd_geom_live_ = false;
  nd_geom_override_ = 0;
  if (!nd_geom_) return;
  quest_stereo::NdClearEyePipelines();  // the pipelines are destroyed with the renderer objects
  nd_geom_.reset();
}

// GetOrCreateDrawPipeline (nd_geom_live_, not prewarm): the pipeline this draw binds now.
VkPipeline Gta4NativeGraphicsSystem::NdGeomDrawPipeline(const NativeCommand& command,
                                                        VkPipeline base, uint32_t primitive_type,
                                                        const NativeRenderingTarget& target,
                                                        uint32_t user_pointer_stride,
                                                        bool primitive_restart_enable) {
  NdGeomState& g = *nd_geom_;
  NdGeomState::Counters& f = g.cur;
  ++f.lookups;
  const NativePipelineState* state = command.pipeline_state.get();
  if (!state || !state->vertex_shader_resource) return base;
  const NativeShader* vs = state->vertex_shader_resource;
  const NativeShader* ps = state->pixel_shader_resource;
  if (!vs->nd_c1a_mask && !(ps && ps->nd_c1a_mask)) return base;
  ++f.candidates;
  if (!g.variant_frame) {
    ++f.stock_frame;
    return base;
  }
  auto [it, inserted] = g.entries.try_emplace(base);
  NdGeomState::Entry& e = it->second;
  if (inserted) {
    e.first_frame = e.next_try = g.frame;
    ++g.status_count[kNdGeomPending];
  }
  if (e.status == kNdGeomPending && int32_t(g.frame - e.next_try) >= 0) {
    e.next_try = g.frame + kNdGeomRetryFrames;
    ++e.attempts;
    if (!e.job) e.job = std::make_shared<std::atomic<int32_t>>(kNdGeomJobUnset);
    uint8_t status = kNdGeomPending;
    int32_t vk_result = e.job->load(std::memory_order_acquire);
    if (vk_result != kNdGeomJobUnset && vk_result != VK_SUCCESS) {
      // The background vkCreateGraphicsPipelines of this variant failed (the drained result
      // is dropped, a new lookup would only enqueue it again): fail with its VkResult.
      status = kNdGeomFailed;
      e.reason = "vkCreateGraphicsPipelines";
    } else {
      if (primitive_type == uint32_t(xenos::PrimitiveType::kTriangleFan)) {
        primitive_type = uint32_t(xenos::PrimitiveType::kTriangleList);
        primitive_restart_enable = false;  // as GetOrCreateDrawPipelineCore
      }
      g.none = false;
      g.reason = nullptr;
      g.module_index[0] = g.module_index[1] = -1;
      g.job = e.job;
      nd_geom_override_ = 1;
      const VkPipeline variant =
          GetOrCreatePipeline(*state, command.fixed_function_state, primitive_type, target,
                              user_pointer_stride, primitive_restart_enable, false);
      nd_geom_override_ = 0;
      g.job.reset();
      if (g.module_index[0] >= 0 || g.module_index[1] >= 0) {
        e.module_index[0] = g.module_index[0];
        e.module_index[1] = g.module_index[1];
      }
      if (variant) {
        e.variant = variant;
        status = kNdGeomReady;
      } else if (g.none) {
        status = kNdGeomNone;
      } else if (g.reason) {
        // A reject or an uncapturable recipe is deterministic for these inputs: fail now.
        // A full compile queue is transient: retry until the give-up.
        e.reason = g.reason;
        if (std::strcmp(g.reason, "queue-full") != 0) status = kNdGeomFailed;
      }
      if (status == kNdGeomPending && g.frame - e.first_frame >= kNdGeomGiveUpFrames) {
        status = kNdGeomFailed;
        if (!e.reason) e.reason = "never-compiled";  // queued, no result within the give-up
      }
      vk_result = e.job->load(std::memory_order_acquire);
    }
    if (status == kNdGeomFailed && g.failed_logs < 32) {
      ++g.failed_logs;
      // module index: 0 early, 1 late, 4/5 EarlyFragmentTests, 8/9 colourless (-1: none).
      NdLog(fmt::format("bda-live failed vs={:016X} ps={:016X} reason={} vk_result={} "
                        "modules=vs:{}/ps:{} attempts={} after {} frames (stock for the session)",
                        vs->hash, ps ? ps->hash : 0, e.reason ? e.reason : "?",
                        vk_result == kNdGeomJobUnset ? std::string("none")
                                                     : std::to_string(vk_result),
                        e.module_index[0], e.module_index[1], e.attempts,
                        g.frame - e.first_frame));
    }
    if (status != kNdGeomPending) {
      --g.status_count[kNdGeomPending];
      ++g.status_count[status];
      e.status = status;
    }
  }
  switch (e.status) {
    case kNdGeomReady:
      break;
    case kNdGeomPending:
      ++f.pending;
      return base;
    case kNdGeomNone:
      ++f.none;
      return base;
    default:
      ++f.failed;
      return base;
  }
  ++f.variant;
  if (g.eyes == 3) return e.variant;
  // O-C1a: the left eye's pipeline now, the right eye's on the stereo tape.
  const VkPipeline left = (g.eyes & 1u) ? e.variant : base;
  const VkPipeline right = (g.eyes & 2u) ? e.variant : base;
  if (e.eye_epoch != g.eye_epoch) {
    quest_stereo::NdSetEyePipeline(left, right);
    e.eye_epoch = g.eye_epoch;
  }
  return left;
}

// NdGeomSelectModules and ReplayNativePipelineRecipes (PVAR, a stored C1a recipe): `module`, when it is one of the
// shader's stock modules with a C1a variant at the same index, becomes that variant (the first equal stock entry
// decides; override modules have no C1a variant). The index taken, or -1 (module unchanged).
int Gta4NativeGraphicsSystem::NdGeomC1aSwap(const NativeShader* shader, VkShaderModule& module) const {
  if (!shader || !shader->nd_c1a_mask || !module) return -1;
  const VkShaderModule stock[12] = {
      shader->early_module,          shader->late_module,          VK_NULL_HANDLE, VK_NULL_HANDLE,
      shader->early_test_modules[0], shader->early_test_modules[1], VK_NULL_HANDLE, VK_NULL_HANDLE,
      shader->colorless_modules[0],  shader->colorless_modules[1],  VK_NULL_HANDLE, VK_NULL_HANDLE};
  VkShaderModule c1a[12];
  for (uint32_t i = 0; i < 12; ++i) c1a[i] = shader->nd_c1a_modules[i];
  return quest_pvar::C1aSwap(stock, c1a, module);
}

// GetOrCreatePipeline (key.nd_geom_variant != 0), after the stages' modules were chosen:
// each stage's module, when it is one of its shader's stock modules with a C1a variant at
// the same index, becomes that variant. False (and nd_geom_->none) when no stage changed.
bool Gta4NativeGraphicsSystem::NdGeomSelectModules(
    const NativePipelineState& state, std::array<VkPipelineShaderStageCreateInfo, 2>& stages,
    uint32_t stage_count) {
  bool any = false;
  int8_t taken[2] = {-1, -1};  // module index whose variant each stage took (failure log)
  // (PVAR: the swap moved unchanged into NdGeomC1aSwap, which the recipe replay calls too.)
  const auto swap = [this, &any](const NativeShader* shader, VkPipelineShaderStageCreateInfo& stage,
                                 int8_t& index) {
    const int taken = NdGeomC1aSwap(shader, stage.module);
    if (taken < 0) return;
    index = int8_t(taken);
    any = true;
  };
  if (stage_count >= 1 && stages[0].stage == VK_SHADER_STAGE_VERTEX_BIT)
    swap(state.vertex_shader_resource, stages[0], taken[0]);
  if (stage_count >= 2 && stages[1].stage == VK_SHADER_STAGE_FRAGMENT_BIT)
    swap(state.pixel_shader_resource, stages[1], taken[1]);
  if (nd_geom_) {
    nd_geom_->module_index[0] = taken[0];
    nd_geom_->module_index[1] = taken[1];
    if (!any) nd_geom_->none = true;
  }
  return any;
}
