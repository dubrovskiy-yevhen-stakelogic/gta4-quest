// ============================================================================
// R7 v2 E8, the in-game ceiling of triangle culling: gta4_quest_nd_cull_probe m (0 off,
// default). Part of quest/deferred (nd_common.inc latches it). Hot-reloadable, latched per
// recorded frame; needs the final vertex-shader SPIR-V kept at registration
// (gta4_quest_nd_cull_probe_keep=true at launch, or the probe non-zero at launch).
//
// For every G-buffer draw (NdClassifyDraw) that is an indexed host triangle list (list,
// quad list, fan) recorded by RecordIndexedPrimitive in a taped eye scope, not temporal /
// trace / merged, whose final VS has an affine gl_Position slice (nd_vs_slice.h), the
// probe computes per eye and per triangle whether it can draw anything (nd_tri_cull.h:
// behind, outside the scissor, outside the eye window, depth near/far, culled face, no
// sample covered) and issues per eye only:
//   m = 1  the whole draw or nothing (D1-like: nothing only when every triangle is outside
//          one of the planes; no new index buffer);
//   m = 3  exactly the surviving triangles (the ceiling of per-triangle culling, D3);
//   m = 6  the surviving clusters of 64 consecutive triangles (a cluster goes only when
//          all its triangles go).
// Survivors keep their order and their index values: one upload-ring index buffer per
// draw holds [left survivors][right survivors] in the draw's own index type; the left
// eye draws its part now, the stereo tape gets the right eye's (quest_stereo::
// NdDrawIndexedEyes, stereo_tape.cpp). Bound once in place of the draw's own index buffer
// (RecordIndexedPrimitive hook), so the command count is unchanged; m = 1 keeps the
// draw's own buffer. A draw whose eyes keep everything is drawn as today.
// gta4_quest_nd_cull_probe_dry 1: everything computed and logged, every draw drawn as
// today (the CPU cost without the GPU effect: the reference for timing m = 3 / 6).
//
// WHY THE IMAGE IS BYTE-IDENTICAL (each eye, every target, depth and stencil):
//  * a culled triangle provably produces no fragment in that eye (nd_tri_cull.h: plane,
//    facing and sample arguments for every clip position within the bound of
//    nd_vs_slice.h on the GPU's fp32 evaluation of the very module the pipeline runs,
//    with the bank bytes and eye block that draw reads), so no attachment, no stencil
//    and no occlusion-query count (fire / water / translucency) changes;
//  * the survivors are the same primitives (same index values, same vertexOffset, same
//    pipeline, descriptors and dynamic state), in the same relative order, so blending,
//    depth / stencil read-modify-write and every tie between equal depths resolve as
//    before; a pixel shader that decorates PrimitiveID (or an override PS) is refused (the
//    survivors would be renumbered), the VS reads neither VertexIndex nor InstanceIndex;
//  * uncertain cases are kept: unknown vertices (outside the buffer, non-finite),
//    triangles with w across 0 (no facing / sample test), anything the slice cannot
//    evaluate (the draw is then drawn whole).
// Dry runs are trivially exact. The CPU work (slice per draw and eye, a transform per
// vertex, the test per triangle) is NOT a design: judge m = 3 / 6 by the GPU stages
// against the dry run, not by fps.
//
// Log (GTA4ND): "cull armed ..." on every change, "cull slice ..." once per vertex shader
// (refusal reason or slice size), "cull frame ..." for the first probed frame with
// G-buffer draws, "cull avg ..." every 300 frames and on a change. Counts per frame:
//   gbuf=<G-buffer draws> tried=<eligible> probed=<computed> eyes_split=<drawn per eye>
//   draw_out=<L>/<R> (draws with nothing left in that eye) tris=<triangles in, per eye>
//   kept=<L>/<R> culled L: behind outside window depth back small  R: ... unknown_vtx
//   refused: <reason>=<n>... upload_kb cpu_us (slice / vertices / triangles total)

REXCVAR_DEFINE_UINT32(gta4_quest_nd_cull_probe, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 E8: G-buffer draws issued per eye with only the triangles that "
                      "provably draw something: 1 whole draw or nothing (D1-like), 3 exact per "
                      "triangle, 6 clusters of 64; image exact; logcat GTA4ND cull. 0 = off")
    .range(0, 6)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_cull_probe_eyes, 3, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 E8: eyes the cull applies to (1 left, 2 right, 3 both); with debug.gta4.stereo 3 (same camera) and debug.gta4.eye_window_refresh 1 the other eye is the "
                      "in-frame reference of the byte-exact check (r7_cull_probe.sh ORACLE=1)")
    .range(1, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_nd_cull_probe_dry, false, "GTA IV/Graphics/Native Renderer",
                    "R7 v2 E8: compute and log the cull, draw every draw as today")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_nd_cull_probe_keep, false, "GTA IV/Graphics/Native Renderer",
                    "R7 v2 E8: keep every vertex shader's final SPIR-V at registration (the "
                    "cull probe needs it; set at launch)");

namespace {
constexpr uint32_t kNdCullLogFrames = 300;
constexpr uint32_t kNdCullMaxSpan = 1u << 20;   // vertex index span of one draw
// Final VS modules by module code hash (registration may run off the recorder thread).
std::mutex g_nd_cull_spirv_mutex;
std::unordered_map<uint64_t, std::shared_ptr<const std::vector<uint32_t>>> g_nd_cull_spirv;

enum NdCullRefuse : uint8_t {
  kNdCrNotIndexed, kNdCrNotList, kNdCrTemporal, kNdCrMerged, kNdCrConflict, kNdCrVs,
  kNdCrPolygon, kNdCrCull, kNdCrPs, kNdCrNoSpirv, kNdCrSlice, kNdCrEval, kNdCrPosition, kNdCrBank,
  kNdCrNotTaped, kNdCrState, kNdCrSpan, kNdCrUpload, kNdCrCount, kNdCrCountSize
};
constexpr const char* kNdCullRefuseNames[] = {
    "not_indexed", "not_list", "temporal", "merged", "conflict", "vs", "polygon", "cull_state", "ps_primid",
    "no_spirv", "slice", "eval", "position", "bank", "not_taped", "state", "span", "upload",
    "count"};
static_assert(std::size(kNdCullRefuseNames) == kNdCrCountSize, "refusal names");
inline float NdCullGuestFloat(const uint8_t* bytes) {
  uint32_t word;
  std::memcpy(&word, bytes, sizeof(word));
  return std::bit_cast<float>(__builtin_bswap32(word));
}
// The per-eye views of a draw (E8 NdCullBindIndex; D3 nd_gcull.inc NdGcRecord / O-K): viewport
// transform (bits x, y, w, h of the last viewport), the last scissor clamped to the target, the
// eye windows (NdEyeDrawInfo bit 2), depth / cull / sample state.
// (Fixed / Target: Gta4NativeGraphicsSystem::NativeFixedFunctionState / NativeRenderingTarget.)
template <typename Fixed, typename Target>
inline void NdCullViews(const std::array<uint32_t, 6>& vb, const std::array<int64_t, 4>& s, uint32_t info,
                        const VkRect2D windows[2], const Fixed& fixed, const Target& target,
                        ::quest_nd::NdCullView view[2]) {
  const double vpx = std::bit_cast<float>(vb[0]), vpy = std::bit_cast<float>(vb[1]);
  const double vpw = std::bit_cast<float>(vb[2]), vph = std::bit_cast<float>(vb[3]);
  const NativeCullRasterState raster = DecodeNativeCullRasterState(fixed.cull_mode);
  const int64_t tw = target.width, th = target.height;
  const int32_t sx0 = int32_t(std::clamp<int64_t>(s[0], 0, tw)), sy0 = int32_t(std::clamp<int64_t>(s[1], 0, th));
  const int32_t sx1 = int32_t(std::clamp<int64_t>(s[0] + s[2], sx0, tw));
  const int32_t sy1 = int32_t(std::clamp<int64_t>(s[1] + s[3], sy0, th));
  for (int eye = 0; eye < 2; ++eye) {
    ::quest_nd::NdCullView& v = view[eye];
    v.hx = vpw * 0.5;
    v.ox = vpx + vpw * 0.5;
    v.hy = vph * 0.5;
    v.oy = vpy + vph * 0.5;
    v.vx0 = vpx;
    v.vx1 = vpx + vpw;
    v.vy0 = std::min(vpy, vpy + vph);
    v.vy1 = std::max(vpy, vpy + vph);
    v.sx0 = sx0; v.sx1 = sx1; v.sy0 = sy0; v.sy1 = sy1;
    if (info & 2) {
      const VkRect2D& w = windows[eye];
      v.ex0 = std::max(sx0, w.offset.x);
      v.ey0 = std::max(sy0, w.offset.y);
      v.ex1 = std::max(v.ex0, std::min<int32_t>(sx1, w.offset.x + int32_t(w.extent.width)));
      v.ey1 = std::max(v.ey0, std::min<int32_t>(sy1, w.offset.y + int32_t(w.extent.height)));
    } else {
      v.ex0 = sx0; v.ex1 = sx1; v.ey0 = sy0; v.ey1 = sy1;
    }
    v.z_mode = fixed.depth_clamp_enable ? 0 : fixed.negative_one_to_one_clip_space ? 2 : 1;
    v.cull = raster.cull_face == NativeCullFace::kBack ? 1 : raster.cull_face == NativeCullFace::kFront ? 2 : 0;
    v.front_ccw = !raster.front_face_clockwise;
    v.single_sample = target.samples == VK_SAMPLE_COUNT_1_BIT;
  }
}
// One clip-space vertex with the E8 interval (x4 on the slice's forward bound plus 2^-18 of the
// magnitude: margin over the model). p: position with missing components 0, 0, 0, 1.
inline void NdCullClipVertex(const ::quest_nd::NdAff aff[4], const double p[4], bool ok,
                             ::quest_nd::NdClipVertex& out) {
  out.ok = ok;
  if (!ok) return;
  const double ap[4] = {std::fabs(p[0]), std::fabs(p[1]), std::fabs(p[2]), std::fabs(p[3])};
  for (int j = 0; j < 4; ++j) {
    const ::quest_nd::NdAff& a = aff[j];
    out.v[j] = a.c[0] * p[0] + a.c[1] * p[1] + a.c[2] * p[2] + a.c[3] * p[3] + a.c[4];
    const double e = a.e[0] * ap[0] + a.e[1] * ap[1] + a.e[2] * ap[2] + a.e[3] * ap[3] + a.e[4];
    const double m = a.m[0] * ap[0] + a.m[1] * ap[1] + a.m[2] * ap[2] + a.m[3] * ap[3] + a.m[4];
    out.e[j] = 4.0 * e + m * (1.0 / 262144.0) + 1e-30;
    out.ok &= std::isfinite(out.v[j]) && std::isfinite(out.e[j]);
  }
}
}  // namespace

struct Gta4NativeGraphicsSystem::NdCullState {
  uint32_t mode = 0;
  bool dry = false;
  uint32_t eyes = 3;  // gta4_quest_nd_cull_probe_eyes
  uint32_t armed = 0;  // mode | dry << 8 of the last latch (0: off)
  std::unordered_map<uint64_t, std::unique_ptr<::quest_nd::NdVsSlice>> slices;
  uint32_t slice_logs = 0;
  // Per draw (bind hook -> draw hook).
  bool ready = false;
  uint32_t count[2] = {}, first[2] = {};
  int32_t base_vertex = 0;
  uint32_t expect = 0;  // the index count the draw hook must see
  bool rebound = false;  // the survivors' buffer is bound in place of the draw's own:
  VkBuffer own_buffer = VK_NULL_HANDLE;  // ... which the draw hook rebinds if it falls back
  VkDeviceSize own_offset = 0;
  VkIndexType own_type = VK_INDEX_TYPE_UINT16;
  // Scratch.
  std::vector<::quest_nd::NdClipVertex> vtx[2];
  std::vector<uint32_t> stamp;
  uint32_t stamp_serial = 0;
  std::vector<uint8_t> reasons[2], keep[2];
  struct Counters {
    uint64_t gbuf = 0, tried = 0, probed = 0, split = 0, draw_out[2] = {}, tris = 0, kept[2] = {};
    uint64_t reasons[2][::quest_nd::kNdCullReasons] = {};
    uint64_t unknown_vtx = 0, upload = 0, cpu_ns = 0, slice_ns = 0;
    uint64_t refused[kNdCrCountSize] = {};
    void Add(const Counters& o) {
      gbuf += o.gbuf; tried += o.tried; probed += o.probed; split += o.split; tris += o.tris;
      unknown_vtx += o.unknown_vtx; upload += o.upload; cpu_ns += o.cpu_ns; slice_ns += o.slice_ns;
      for (int e = 0; e < 2; ++e) {
        draw_out[e] += o.draw_out[e];
        kept[e] += o.kept[e];
        for (int r = 0; r < ::quest_nd::kNdCullReasons; ++r) reasons[e][r] += o.reasons[e][r];
      }
      for (int r = 0; r < kNdCrCountSize; ++r) refused[r] += o.refused[r];
    }
    std::string Text(uint32_t frames) const {
      const double n = double(std::max<uint32_t>(frames, 1));
      std::string text = fmt::format(
          "gbuf={:.1f} tried={:.1f} probed={:.1f} eyes_split={:.1f} draw_out={:.1f}/{:.1f} "
          "tris={:.0f} kept={:.0f}/{:.0f} ({:.1f}%/{:.1f}%)",
          gbuf / n, tried / n, probed / n, split / n, draw_out[0] / n, draw_out[1] / n, tris / n,
          kept[0] / n, kept[1] / n, tris ? 100.0 * kept[0] / tris : 0.0,
          tris ? 100.0 * kept[1] / tris : 0.0);
      for (int e = 0; e < 2; ++e) {
        text += e ? " R:" : " culled L:";
        for (int r = 1; r < ::quest_nd::kNdCullReasons; ++r)
          text += fmt::format(" {}={:.0f}", ::quest_nd::NdCullReasonName(uint8_t(r)), reasons[e][r] / n);
      }
      text += fmt::format(" unknown_vtx={:.1f} upload_kb={:.1f} cpu_us={:.0f} slice_us={:.0f} refused:",
                          unknown_vtx / n, upload / n / 1024.0, cpu_ns / n / 1000.0,
                          slice_ns / n / 1000.0);
      bool any = false;
      for (int r = 0; r < kNdCrCountSize; ++r) {
        if (!refused[r]) continue;
        text += fmt::format(" {}={:.1f}", kNdCullRefuseNames[r], refused[r] / n);
        any = true;
      }
      if (!any) text += " -";
      return text;
    }
  };
  Counters frame{}, window{};
  uint32_t window_frames = 0;
  bool first_frame_logged = false;
};

// Shader registration (graphics_system.cpp, after the final modules' code hashes): keep a
// vertex shader's final early module while the probe or its keep flag is on.
void Gta4NativeGraphicsSystem::NdCullKeepShader(const NativeShader& shader,
                                               const std::vector<uint32_t>& final_early) {
  if (shader.stage != ShaderStage::kVertex || final_early.empty()) return;
  if (!REXCVAR_GET(gta4_quest_nd_cull_probe_keep) && !REXCVAR_GET(gta4_quest_nd_cull_probe)) return;
  auto words = std::make_shared<const std::vector<uint32_t>>(final_early);
  std::lock_guard<std::mutex> lock(g_nd_cull_spirv_mutex);
  g_nd_cull_spirv[shader.module_code_hashes[0]] = std::move(words);
}

bool Gta4NativeGraphicsSystem::NdCullLatch() {
  nd_cull_frame_ = false;
  nd_cull_draw_ = nullptr;
  uint32_t mode = REXCVAR_GET(gta4_quest_nd_cull_probe);
  if (!mode && !nd_cull_) return false;
  if (mode != 1 && mode != 3 && mode != 6) mode = 0;
  const bool dry = mode && REXCVAR_GET(gta4_quest_nd_cull_probe_dry);
  if (!nd_cull_) nd_cull_ = std::make_shared<NdCullState>();
  NdCullState& c = *nd_cull_;
  const uint32_t eyes = std::clamp<uint32_t>(REXCVAR_GET(gta4_quest_nd_cull_probe_eyes), 1, 3);
  const uint32_t armed = mode ? (mode | (dry ? 0x100u : 0u) | eyes << 12) : 0u;
  if (armed != c.armed) {
    if (c.armed && c.window_frames)
      NdLog(fmt::format("cull avg m={}{} eyes={} over {} frames (per frame): {}", c.mode, c.dry ? " dry" : "", c.eyes,
                        c.window_frames, c.window.Text(c.window_frames)));
    c.window = {};
    c.window_frames = 0;
    c.first_frame_logged = false;
    c.armed = armed;
    if (armed) {
      size_t kept = 0;
      {
        std::lock_guard<std::mutex> lock(g_nd_cull_spirv_mutex);
        kept = g_nd_cull_spirv.size();
      }
      NdLog(fmt::format(
          "cull armed: gta4_quest_nd_cull_probe m={}{} eyes={}: G-buffer indexed triangle-list draws of "
          "taped eye scopes whose final VS has an affine gl_Position slice are issued per eye {}; "
          "survivors keep order and index values; image exact{}; kept VS modules={}{}",
          mode, dry ? " (dry: computed, drawn as today)" : "", eyes == 3 ? "both" : eyes == 1 ? "left" : "right",
          mode == 1   ? "whole or not at all (every triangle outside a plane)"
          : mode == 3 ? "with exactly the triangles that can draw a sample"
                      : "with the clusters of 64 triangles that have one that can",
          dry ? " (trivially)" : "", kept,
          kept ? "" : " (none: relaunch with --gta4_quest_nd_cull_probe_keep=true)"));
    } else {
      NdLog("cull off");
    }
  }
  c.mode = mode;
  c.dry = dry;
  c.eyes = eyes;
  c.frame = {};
  c.ready = false;
  if (!mode) return false;
  if (REXCVAR_GET(gta4_quest_debug_index_cap)) {
    ++c.frame.refused[kNdCrCount];  // the cap changes the counts: the probe waits
    return false;
  }
  nd_cull_frame_ = true;
  return true;
}

void Gta4NativeGraphicsSystem::NdCullEndFrame() {
  nd_cull_draw_ = nullptr;
  const bool frame = nd_cull_frame_;
  nd_cull_frame_ = false;
  if (!frame || !nd_cull_) return;
  NdCullState& c = *nd_cull_;
  c.ready = c.rebound = false;
  c.window.Add(c.frame);
  ++c.window_frames;
  if (!c.first_frame_logged && c.frame.gbuf) {
    c.first_frame_logged = true;
    NdLog(fmt::format("cull frame m={}{} eyes={} f={} (per frame): {}", c.mode, c.dry ? " dry" : "", c.eyes,
                      nd_ ? nd_->frame : 0u, c.frame.Text(1)));
  }
  if (c.window_frames >= kNdCullLogFrames) {
    NdLog(fmt::format("cull avg m={}{} eyes={} over {} frames (per frame): {}", c.mode, c.dry ? " dry" : "", c.eyes,
                      c.window_frames, c.window.Text(c.window_frames)));
    c.window = {};
    c.window_frames = 0;
  }
}

void Gta4NativeGraphicsSystem::NdCullDestroy() {
  nd_cull_draw_ = nullptr;
  nd_cull_frame_ = false;
  nd_cull_.reset();
}

// NdBeforeDraw (every draw command of a probed frame, after the R7 / E9 probes chose).
void Gta4NativeGraphicsSystem::NdCullBeforeDraw(const NativeCommand& command,
                                                const NativeRenderingTarget& target) {
  if (!nd_cull_ || !nd_) return;
  NdCullState& c = *nd_cull_;
  NdCullState::Counters& f = c.frame;
  c.ready = c.rebound = false;
  if (NdClassifyDraw(command, target) != kNdClassGbuf) return;
  ++f.gbuf;
  const auto refuse = [&](uint8_t why) { ++f.refused[why]; };
  if (command.type != CommandType::kDrawIndexedPrimitive || !command.pipeline_state ||
      !command.index_buffer || !command.shader_state || command.bytes.size() < sizeof(DrawIndexedPrimitiveCommand))
    return refuse(kNdCrNotIndexed);
  if (command.temporal_scene_binding || command.temporal_instance || target.temporal_shader ||
      command.fire_trace || command.bulb_trace || command.phone_trace || command.tv_trace)
    return refuse(kNdCrTemporal);
  if (nd_r7_draw_ == &command || nd_e9_skip_ == &command || nd_e9_head_ == &command)
    return refuse(kNdCrConflict);
  DrawIndexedPrimitiveCommand draw{};
  std::memcpy(&draw, command.bytes.data(), sizeof(draw));
  if (draw.primitive_type != uint32_t(xenos::PrimitiveType::kTriangleList) &&
      draw.primitive_type != uint32_t(xenos::PrimitiveType::kQuadList) &&
      draw.primitive_type != uint32_t(xenos::PrimitiveType::kTriangleFan))
    return refuse(kNdCrNotList);
  // A fan with guest restart gets a restart-enabled pipeline: keep it whole.
  if (draw.primitive_type == uint32_t(xenos::PrimitiveType::kTriangleFan) && draw.primitive_restart_enabled)
    return refuse(kNdCrNotList);
  const NativeShader* vs = command.pipeline_state->vertex_shader_resource;
  if (!vs || vs->override_entry || vs->late_module || vs->uses_vertex_index) return refuse(kNdCrVs);
  // A pixel shader reading PrimitiveID would see the survivors renumbered (an override PS: unknown).
  const NativeShader* ps = command.pipeline_state->pixel_shader_resource;
  if (ps && ((ps->nd_builtins & kNdBuiltinPrimitiveId) || ps->override_entry)) return refuse(kNdCrPs);
  const NativeFixedFunctionState& x = command.fixed_function_state;
  if (x.polygon_mode != uint32_t(NativePolygonMode::kFill)) return refuse(kNdCrPolygon);
  if (!DecodeNativeCullRasterState(x.cull_mode).valid()) return refuse(kNdCrCull);
  ++f.tried;
  nd_cull_draw_ = &command;
}

// RecordIndexedPrimitive, in place of its vkCmdBindIndexBuffer for the chosen draw: decide
// the per-eye survivors, bind the draw's own index buffer or the survivors' buffer.
void Gta4NativeGraphicsSystem::NdCullBindIndex(VkCommandBuffer command_buffer,
                                               const NativeCommand& command,
                                               const NativeRenderingTarget& target,
                                               const uint8_t* index_bytes, uint32_t index_count,
                                               uint32_t first_index, int32_t base_vertex,
                                               VkBuffer index_buffer, VkDeviceSize index_offset,
                                               VkIndexType index_type) {
  using namespace ::quest_nd;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  const auto bind_own = [&] {
    dfn.vkCmdBindIndexBuffer(command_buffer, index_buffer, index_offset, index_type);
  };
  if (!nd_cull_) return bind_own();
  NdCullState& c = *nd_cull_;
  NdCullState::Counters& f = c.frame;
  c.ready = c.rebound = false;
  const auto refuse = [&](uint8_t why) {
    ++f.refused[why];
    bind_own();
  };
  const auto begin = std::chrono::steady_clock::now();
  const auto elapsed = [&] {
    f.cpu_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now() - begin).count());
  };
  if (indexed_merge_count_override_) return refuse(kNdCrMerged);
  if (!index_bytes || index_count < 3 || index_count % 3) return refuse(kNdCrNotList);
  // Eyes: taped scope, windows and eye blocks.
  VkRect2D windows[2] = {};
  float blocks[2][28] = {};
  const uint32_t info =
      quest_stereo::NdEyeDrawInfo(command_buffer, &windows[0], &windows[1], blocks[0], blocks[1]);
  if (!(info & 1)) return refuse(kNdCrNotTaped);
  const auto& viewport_bits = native_draw_state_cache_.last_viewport();
  const auto& scissor_rect = native_draw_state_cache_.last_scissor();
  if (!viewport_bits || !scissor_rect) return refuse(kNdCrState);
  // The final VS module and its slice.
  const NativePipelineState& state = *command.pipeline_state;
  const NativeShader* vs = state.vertex_shader_resource;
  const uint64_t code_hash = vs->module_code_hashes[0];
  auto slice_it = c.slices.find(code_hash);
  if (slice_it == c.slices.end()) {
    std::shared_ptr<const std::vector<uint32_t>> words;
    {
      std::lock_guard<std::mutex> lock(g_nd_cull_spirv_mutex);
      if (auto found = g_nd_cull_spirv.find(code_hash); found != g_nd_cull_spirv.end())
        words = found->second;
    }
    if (!words) return refuse(kNdCrNoSpirv);
    auto slice = std::make_unique<NdVsSlice>();
    const bool built = slice->Build(words->data(), words->size());
    if (c.slice_logs < 400) {
      ++c.slice_logs;
      NdLog(fmt::format("cull slice {} hash={:016X} {} slice={} main={}", NdShortName(vs->filename),
                        vs->hash, built ? "ok" : NdVsSlice::RefuseName(slice->refuse()),
                        slice->slice_size(), slice->main_size()));
    }
    slice_it = c.slices.emplace(code_hash, std::move(slice)).first;
  }
  NdVsSlice& slice = *slice_it->second;
  if (slice.refuse() != NdVsSlice::kOk) return refuse(kNdCrSlice);
  // The bank bytes this draw reads (the pushed addresses; the UBO dynamic offsets point at
  // the same allocations) and the eye blocks.
  uint64_t layout_identity = 0;
  std::array<uint64_t, 3> addresses{};
  if (!native_draw_state_cache_.last_push(layout_identity, addresses)) return refuse(kNdCrBank);
  const auto source = [&](uint64_t address, uint32_t bytes) -> const uint8_t* {
    const NativeUploadBuffer* buffers[2] = {
        &worker_constant_ring_, active_frame_slot_ < frame_constant_arenas_.size()
                                    ? &frame_constant_arenas_[active_frame_slot_].storage
                                    : nullptr};
    for (const NativeUploadBuffer* b : buffers) {
      if (b && b->buffer && b->mapping && b->device_address && address >= b->device_address &&
          address - b->device_address <= b->capacity &&
          bytes <= b->capacity - (address - b->device_address))
        return b->mapping + (address - b->device_address);
    }
    return nullptr;
  };
  const uint32_t vs_bytes = REXCVAR_GET(gta4_native_partial_constant_upload)
                                ? NativeConstantUploadPrefix(vs, kVertexConstantsSize)
                                : kVertexConstantsSize;
  const uint32_t shared_bytes = uint32_t(sizeof(NativeSharedConstants));
  NdSliceBanks banks;
  banks.bank[0] = source(addresses[0], vs_bytes);
  banks.bank_size[0] = banks.bank[0] ? vs_bytes : 0;
  banks.bank[2] = source(addresses[2], shared_bytes);
  banks.bank_size[2] = banks.bank[2] ? shared_bytes : 0;
  if (!banks.bank[0] || !banks.bank[2]) return refuse(kNdCrBank);
  NdAff aff[2][4];
  for (int eye = 0; eye < 2; ++eye) {
    banks.eye_block = blocks[eye];
    uint8_t why = 0;
    if (!slice.Evaluate(banks, aff[eye], &why)) {
      elapsed();
      return refuse(kNdCrEval);
    }
  }
  const uint64_t slice_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::steady_clock::now() - begin).count());
  f.slice_ns += slice_ns;
  // The position attribute (Location 0): a 32-bit float element of the draw's declaration.
  const NativeVertexDeclaration* declaration = state.vertex_declaration_resource.get();
  const VertexElement* position = nullptr;
  if (declaration)
    for (const VertexElement& element : declaration->elements)
      if (ConvertVertexUsageToLocation(element.usage, element.usage_index) == 0) {
        position = &element;
        break;
      }
  const uint32_t components = position ? GetFloat32VertexElementComponentCount(position->type) : 0;
  if (!components || position->stream >= kVertexStreamCount || !command.vertex_buffers[position->stream] ||
      !state.vertex_streams[position->stream].stride) {
    elapsed();
    return refuse(kNdCrPosition);
  }
  const auto& stream = state.vertex_streams[position->stream];
  const std::vector<uint8_t>& payload = command.vertex_buffers[position->stream]->payload;
  // Per-eye view: viewport transform, scissor, eye window, depth / cull state.
  NdCullView view[2];
  NdCullViews(*viewport_bits, *scissor_rect, info, windows, command.fixed_function_state, target, view);
  // Vertices: the index span of the draw, transformed once per eye.
  const bool index32 = index_type == VK_INDEX_TYPE_UINT32;
  const auto index_at = [&](uint32_t i) -> uint32_t {
    if (index32) {
      uint32_t v;
      std::memcpy(&v, index_bytes + size_t(i) * 4, 4);
      return v;
    }
    uint16_t v;
    std::memcpy(&v, index_bytes + size_t(i) * 2, 2);
    return v;
  };
  uint32_t lo = UINT32_MAX, hi = 0;
  for (uint32_t i = 0; i < index_count; ++i) {
    const uint32_t v = index_at(i);
    lo = std::min(lo, v);
    hi = std::max(hi, v);
  }
  if (hi - lo >= kNdCullMaxSpan) {
    elapsed();
    return refuse(kNdCrSpan);
  }
  const uint32_t span = hi - lo + 1;
  for (int eye = 0; eye < 2; ++eye)
    if (c.vtx[eye].size() < span) c.vtx[eye].resize(span);
  if (c.stamp.size() < span) c.stamp.assign(span, 0);
  if (++c.stamp_serial == 0) {
    std::fill(c.stamp.begin(), c.stamp.end(), 0);
    c.stamp_serial = 1;
  }
  const auto vertex = [&](uint32_t index) {
    const uint32_t slot = index - lo;
    if (c.stamp[slot] == c.stamp_serial) return slot;
    c.stamp[slot] = c.stamp_serial;
    double p[4] = {0.0, 0.0, 0.0, 1.0};
    bool ok = true;
    const int64_t at = int64_t(stream.offset) + (int64_t(index) + int64_t(base_vertex)) * int64_t(stream.stride) +
                       int64_t(position->offset);
    if (at < 0 || uint64_t(at) + uint64_t(components) * 4 > payload.size()) {
      ok = false;
    } else {
      for (uint32_t k = 0; k < components; ++k) {
        const float value = NdCullGuestFloat(payload.data() + at + k * 4);
        ok &= std::isfinite(value);
        p[k] = value;
      }
    }
    if (!ok) ++f.unknown_vtx;
    for (int eye = 0; eye < 2; ++eye) NdCullClipVertex(aff[eye], p, ok, c.vtx[eye][slot]);
    return slot;
  };
  const uint32_t tris = index_count / 3;
  for (int eye = 0; eye < 2; ++eye) {
    if (c.reasons[eye].size() < tris) c.reasons[eye].resize(tris);
    if (c.keep[eye].size() < tris) c.keep[eye].resize(tris);
  }
  for (uint32_t t = 0; t < tris; ++t) {
    const uint32_t s0 = vertex(index_at(t * 3)), s1 = vertex(index_at(t * 3 + 1)),
                   s2 = vertex(index_at(t * 3 + 2));
    for (int eye = 0; eye < 2; ++eye) {
      const NdClipVertex* tri[3] = {&c.vtx[eye][s0], &c.vtx[eye][s1], &c.vtx[eye][s2]};
      const uint8_t r = NdCullTriangle(view[eye], tri);
      c.reasons[eye][t] = r;
      ++f.reasons[eye][r];
    }
  }
  uint32_t kept[2];
  for (int eye = 0; eye < 2; ++eye) {
    kept[eye] = NdCullSelect(c.mode, c.reasons[eye].data(), tris, c.keep[eye].data());
    if (!(c.eyes & (1u << eye))) {  // gta4_quest_nd_cull_probe_eyes: this eye draws everything
      std::fill(c.keep[eye].begin(), c.keep[eye].begin() + tris, uint8_t(1));
      kept[eye] = tris;
    }
    f.kept[eye] += kept[eye];
    f.draw_out[eye] += kept[eye] == 0;
  }
  f.tris += tris;
  ++f.probed;
  if (c.dry || (kept[0] == tris && kept[1] == tris)) {  // drawn as today
    elapsed();
    return bind_own();
  }
  ++f.split;
  c.base_vertex = base_vertex;
  c.expect = index_count;
  if (c.mode == 1) {  // whole draws: the draw's own buffer, a count of 0 for an empty eye
    for (int eye = 0; eye < 2; ++eye) {
      c.count[eye] = kept[eye] ? index_count : 0;
      c.first[eye] = first_index;
    }
    c.ready = true;
    elapsed();
    return bind_own();
  }
  const VkDeviceSize element = index32 ? 4 : 2;
  const VkDeviceSize bytes = VkDeviceSize(kept[0] + kept[1]) * 3 * element;
  NativeUploadAllocation allocation{};
  if (!bytes) {  // nothing in either eye: two empty draws
    c.count[0] = c.count[1] = 0;
    c.first[0] = c.first[1] = first_index;
    c.ready = true;
    elapsed();
    return bind_own();
  }
  if (!AllocateUpload(bytes, std::max<VkDeviceSize>(element, 4), allocation, NativeUploadKind::kIndex) ||
      !allocation.mapping) {
    elapsed();
    return refuse(kNdCrUpload);
  }
  uint8_t* out = allocation.mapping;
  for (int eye = 0; eye < 2; ++eye) {
    for (uint32_t t = 0; t < tris; ++t) {
      if (!c.keep[eye][t]) continue;
      std::memcpy(out, index_bytes + size_t(t) * 3 * element, size_t(3 * element));
      out += 3 * element;
    }
  }
  f.upload += bytes;
  c.count[0] = kept[0] * 3;
  c.first[0] = 0;
  c.count[1] = kept[1] * 3;
  c.first[1] = kept[0] * 3;
  c.ready = true;
  c.rebound = true;
  c.own_buffer = index_buffer;
  c.own_offset = index_offset;
  c.own_type = index_type;
  dfn.vkCmdBindIndexBuffer(command_buffer, allocation.buffer, allocation.offset, index_type);
  elapsed();
}

// RecordIndexedPrimitive, in place of its vkCmdDrawIndexed (after the debug cap): the
// per-eye draws prepared by NdCullBindIndex. False: draw as usual (the draw's own buffer is bound).
bool Gta4NativeGraphicsSystem::NdCullDraw(VkCommandBuffer command_buffer, uint32_t index_count) {
  // One decision per NdBeforeDraw: a second recording of the same command (a diagnostic or
  // oracle re-record) binds and draws as today.
  nd_cull_draw_ = nullptr;
  if (!nd_cull_ || !nd_cull_->ready) return false;
  NdCullState& c = *nd_cull_;
  c.ready = false;
  const bool rebound = c.rebound;
  c.rebound = false;
  if (index_count == c.expect &&
      quest_stereo::NdDrawIndexedEyes(command_buffer, c.count[0], c.first[0], c.count[1],
                                      c.first[1], c.base_vertex))
    return true;
  // Cannot happen (the cap is refused at the latch, the scope was taped at the bind):
  // the draw goes as today, on its own index buffer.
  ++c.frame.refused[kNdCrCount];
  if (rebound) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    vulkan_provider->vulkan_device()->functions().vkCmdBindIndexBuffer(command_buffer, c.own_buffer,
                                                                      c.own_offset, c.own_type);
  }
  return false;
}
