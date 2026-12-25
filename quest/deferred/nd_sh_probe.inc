// ============================================================================
// SH0: in-game probes of the sun-shadow pass.
// Included at the end of nd_sh_tail.inc (inside namespace rex::graphics::gta4_native); state in
// Gta4NativeGraphicsSystem::NdShtState. Logging / measurement only, behind gta4_quest_nd_sh_probe
// (and gta4_quest_nd_sh_cap); nothing here changes the image except the measurement modes P-S2 /
// P-S3, which say so. The device runs: quest/tools/nd/sh_run.sh.
//
//   bit 1 P-S0 (sh-chain): the chain of the frame as the recorder sees it -- the window (first
//         command, draws), d0 (handle / address / EDRAM base / size / format, image format and
//         aspect), the clear that opens the window (full depth + stencil or not), R0 (flags, its d0
//         clear: resolve flag 0x200 / a separate kClear / none; texture 13's format, aspect,
//         usage), SB (VS / PS hashes, ps9 match, primitive, count, write mask, the full-overwrite
//         verdict NdShtFullOverwrite), R1 (texture 15's format and usage, PlanResolveSwap's verdict:
//         planned or the reject reason r<N> of g_resolve_swap_rejects), c14 (descriptor and image
//         format), foreign touches of 13 / c14 / 15 and the T5(b) reason. Logged when the chain's
//         signature changes (at most 16 per window) and every 300 frames. Answers P-S0 items 3
//         (state, not the rect's vertices: O-SB mode 2 proves coverage), 4 (writers / readers of
//         13 / 14 / 15 / d0 seen by the recorder), 5 (R0's aspect: a depth resolve, (flags & 7) ==
//         4, into 13's depth / colour format), 6 (the 14 -> 15 reject reason). Items 1, 2, 7 are
//         offline (sh_run.sh p-s0-offline).
//   bit 2 P-S1 (sh-census): every redrawn window: draws, indices, stencil-writing draws ("quads":
//         stencil test with a non-KEEP op and a write mask, either face) and the groups between
//         them, occluders by family (VS, PS), the share s_title = 1 - segments / occluders where a
//         segment is a run of equal NdFactsCoreHash (the A-full run key's core) inside a group,
//         PS draws, shadowzdir vs0 / vs1, depth / slope bias, depth clamp, user clip planes,
//         alpha test, alpha-to-mask, cull mode and depth function histograms. The first frame
//         logs each quad's state (front / back function, ops, ref, masks, primitive, count,
//         viewport) and the group sizes. Window: 300 redrawn frames.
//   bit 4 P-S5 (sh-redraw): every 300 frames: frames, redrawn frames, r, night, frames without
//         a decision, the redraw reasons (adaptive off, no map, moved, turned, sun, age), draws per redraw (mean
//         / min / max), the d0 handles seen (shadow contexts).
//   bit 8 P-S2 / P-S3 scope: the R7 probes E2 (gta4_quest_nd_geom_probe k: instanceCount k), E3
//         (gta4_quest_nd_tinycap: cap 3 + 1x1 scissor) and E4 (gta4_quest_nd_split_probe m:
//         each draw split in two) choose shadow-window draws INSTEAD of G-buffer draws
//         (nd_probe.inc NdR7BeforeDraw); E2 also accepts a stencil face whose ops are all KEEP.
//   gta4_quest_nd_sh_cap N: P-S2's shadow-only index cap (nd_sh_tail.inc NdShtAtCommand).
//   gta4_quest_cull_sh 1 (P-C1, at the end of this file): census of the shadow casters outside the game / eye
//         frusta per redraw (sh-cull), with gta4_quest_cull_sh_sweep_m / _margin_deg / _margin_m; and (C1 step
//         Sh1 = P-C1b, every gta4_quest_cull_sh_c1b-th frame) the exact clip-volume census of the vs0 occluders
//         against the atlas (sh-c1b / sh-c1g, quest/deferred/nd_c1_clip.h).

namespace {
// A stencil face that never writes: all three ops KEEP (Xenos op 0) or a zero write mask.
inline bool NdShtStencilFaceKeeps(uint32_t write_mask, uint32_t fail, uint32_t depth_fail, uint32_t pass) {
  return !(write_mask & 0xFFu) || (fail == 0 && depth_fail == 0 && pass == 0);
}
template <typename Fixed>
bool NdShtStencilKeepOnly(const Fixed& x) {
  return !x.stencil_enable ||
         (NdShtStencilFaceKeeps(x.stencil_write_mask, x.stencil_fail, x.stencil_depth_fail, x.stencil_pass) &&
          (!x.two_sided_stencil || NdShtStencilFaceKeeps(x.back_stencil_write_mask, x.ccw_stencil_fail,
                                                        x.ccw_stencil_depth_fail, x.ccw_stencil_pass)));
}
inline std::string NdShtHist(const std::array<uint64_t, 8>& h, double per) {
  std::string out;
  for (size_t i = 0; i < h.size(); ++i)
    if (h[i]) out += fmt::format("{}{}:{:.1f}", out.empty() ? "" : ",", i, double(h[i]) * per);
  return out;
}
}  // namespace

// nd_probe.inc NdR7BeforeDraw: with gta4_quest_nd_sh_probe bit 8 the E2 / E3 / E4 probes take the
// shadow-window draws (the sun shadow map's targets) instead of the G-buffer's.
bool Gta4NativeGraphicsSystem::NdShtProbeScopeDraw(const NativeCommand& command) const {
  const NativePipelineState* state = command.pipeline_state.get();
  return nd_sht_probe_scope_ && state && NdShtShadowTargets(state->render_targets[0], state->depth_stencil);
}
// E2 (instanceCount k) on a shadow draw: a stencil test whose ops all KEEP leaves the stencil as
// one copy does (nd_probe.inc NdR7StencilFaceStable does not know KEEP-only faces).
bool Gta4NativeGraphicsSystem::NdShtProbeStencilStable(const NativeCommand& command) const {
  return NdShtStencilKeepOnly(command.fixed_function_state);
}

// P-S1: one draw of a redrawn shadow window (title order).
void Gta4NativeGraphicsSystem::NdShtCensusDraw(const NativeCommand& command) {
  NdShtState& s = *nd_sht_;
  NdShtState::Census& c = s.census;
  NdShtState::CensusFrame& cf = s.cf;
  const NativePipelineState* st = command.pipeline_state.get();
  if (!st) return;
  const NativeFixedFunctionState& x = command.fixed_function_state;
  uint32_t prim = 0, count = 0;
  NdShtDrawArgs(command.bytes, command.type, prim, count);
  ++cf.draws;
  ++c.draws;
  c.indices += count;
  if (command.type == CommandType::kDrawIndexedPrimitive) ++c.indexed;
  else if (command.type == CommandType::kDrawPrimitiveUp) ++c.up;
  else ++c.nonindexed;
  const bool front_write = x.stencil_enable && (x.stencil_write_mask & 0xFFu) &&
                           (x.stencil_fail || x.stencil_depth_fail || x.stencil_pass);
  const bool back_write = x.stencil_enable && x.two_sided_stencil && (x.back_stencil_write_mask & 0xFFu) &&
                          (x.ccw_stencil_fail || x.ccw_stencil_depth_fail || x.ccw_stencil_pass);
  if (front_write || back_write) {
    ++c.quads;
    if (!cf.in_quads) {
      if (cf.group_draws) {
        cf.groups.push_back(cf.group_draws);
        c.segments += cf.group_segments;
      }
      cf.group_draws = cf.group_segments = 0;
      cf.prev_core = 0;
      cf.in_quads = true;
    }
    if (!s.census_detail_logged && cf.quad_lines.size() < 16) {
      cf.quad_lines.push_back(fmt::format(
          "q{} cmd={} prim={} n={} front f={} ops={},{},{} ref={:02X} m={:02X} wm={:02X} two={} back "
          "f={} ops={},{},{} ref={:02X} m={:02X} wm={:02X} cull={} depth={}/{}/{} wmask={:X} "
          "vp={}x{}@{},{} sc={}:{},{},{},{} vs={:016X}",
          cf.quad_lines.size(), cf.draws - 1, prim, count, x.stencil_function, x.stencil_fail,
          x.stencil_depth_fail, x.stencil_pass, x.stencil_reference & 0xFFu, x.stencil_mask & 0xFFu,
          x.stencil_write_mask & 0xFFu, x.two_sided_stencil, x.ccw_stencil_function, x.ccw_stencil_fail,
          x.ccw_stencil_depth_fail, x.ccw_stencil_pass, x.back_stencil_reference & 0xFFu,
          x.back_stencil_mask & 0xFFu, x.back_stencil_write_mask & 0xFFu, x.cull_mode, x.depth_enable,
          x.depth_function, x.depth_write_enable, x.color_write_mask, std::bit_cast<float>(x.viewport_bits[2]),
          std::bit_cast<float>(x.viewport_bits[3]), std::bit_cast<float>(x.viewport_bits[0]),
          std::bit_cast<float>(x.viewport_bits[1]), x.scissor_enable, x.scissor[0], x.scissor[1],
          x.scissor[2], x.scissor[3],
          st->vertex_shader_resource ? st->vertex_shader_resource->hash : 0));
    }
    return;
  }
  cf.in_quads = false;
  ++c.occluders;
  ++cf.group_draws;
  const uint64_t vs = st->vertex_shader_resource ? st->vertex_shader_resource->hash : 0;
  const uint64_t ps = st->pixel_shader_resource ? st->pixel_shader_resource->hash : 0;
  if (ps) ++c.ps_draws;
  if (vs == kNdShtZdirVs0) ++c.vs0;
  else if (vs == kNdShtZdirVs1) ++c.vs1;
  const uint64_t family = NdShtMix(vs, ps);
  if (c.families.size() < 256 || c.families.count(family)) {
    ++c.families[family];
    c.family_names.emplace(family, std::make_pair(vs, ps));
  }
  const uint64_t core = NdFactsCoreHash(*st, x, vs, ps, prim);
  if (core != cf.prev_core) {
    ++cf.group_segments;
    cf.prev_core = core;
  }
  if (x.depth_bias_enable || x.depth_bias_bits || x.slope_scaled_depth_bias_bits) ++c.bias;
  if (x.depth_clamp_enable) ++c.clamp;
  if (x.user_clip_plane_enable_mask) ++c.clip;
  if (x.alpha_test_enable) ++c.alpha;
  if (x.alpha_to_mask_enable) ++c.a2c;
  if (x.stencil_enable) ++c.stencil_test;
  ++c.cull[std::min<uint32_t>(x.cull_mode, 7)];
  ++c.depth_func[std::min<uint32_t>(x.depth_function, 7)];
}

// NdShtEndFrame (probe bits on).
void Gta4NativeGraphicsSystem::NdShtProbeEndFrame() {
  NdShtState& s = *nd_sht_;
  NdShtState::Frame& f = s.f;
  // ---- P-S0 ----
  if (s.probe & kNdShtProbeChain) {
    uint64_t sig = NdShtMix(0x5C0, uint64_t(f.r0 != SIZE_MAX) | uint64_t(f.sb != SIZE_MAX) << 1 |
                                      uint64_t(f.r1 != SIZE_MAX) << 2 | uint64_t(f.sb_why) << 8 |
                                      uint64_t(f.r0_flags) << 16);
    sig = NdShtMix(sig, f.sb_vs ^ (f.sb_ps << 1));
    sig = NdShtMix(sig, uint64_t(f.d0.handle) << 32 | f.c14.handle);
    sig = NdShtMix(sig, f.t13_gen ^ (f.t15_gen << 7));
    sig = NdShtMix(sig, s.r1_reject);
    const bool changed = sig != s.chain_signature;
    s.chain_signature = sig;
    if ((changed && s.chain_logged_frames < 16) || s.win.frames >= kNdShtLogFrames) {
      ++s.chain_logged_frames;
      const auto texture = [&](uint64_t generation) -> std::string {
        const auto it = native_texture_images_.find(generation);
        if (!generation || it == native_texture_images_.end() || !it->second) return "-";
        const NativeTextureImage& t = *it->second;
        return fmt::format("fmt={}:aspect=0x{:X}:usage=0x{:X}:{}x{}:layout={}", uint32_t(t.format), t.aspect,
                           t.usage, t.width, t.height, uint32_t(t.layout));
      };
      const auto surface = [&](const NdShtSurf& d, bool depth) -> std::string {
        if (!d.valid()) return "-";
        // (the full descriptor is the command's: the window's first draw / SB)
        const NativeCommand* source = nullptr;
        if (depth && f.window_first != SIZE_MAX && f.window_first < current_frame_.size())
          source = &View(f.window_first);
        else if (!depth && f.sb != SIZE_MAX && f.sb < current_frame_.size())
          source = &Cmd(f.sb);
        if (!source || !source->pipeline_state) return "-";
        const SurfaceDescriptor& full =
            depth ? source->pipeline_state->depth_stencil : source->pipeline_state->render_targets[0];
        NativeSurfaceImage* image =
            GetOrCreateSurfaceImage(full, depth, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
        if (!image) return "no-image";
        return fmt::format("vk={}:aspect=0x{:X}:{}x{}:layout={}", uint32_t(image->format), image->aspect,
                           image->width, image->height, uint32_t(image->layout));
      };
      std::string rejects, other_rejects;
      for (size_t i = 0; i < s.r1_rejects.size(); ++i)
        if (s.r1_rejects[i]) rejects += fmt::format("{}r{}:{}", rejects.empty() ? "" : ",", i, s.r1_rejects[i]);
      for (size_t i = 0; i < s.other_rejects.size(); ++i)
        if (s.other_rejects[i])
          other_rejects += fmt::format("{}r{}:{}", other_rejects.empty() ? "" : ",", i, s.other_rejects[i]);
      const char* clear_form = f.r0_clear_flag ? "flag" : f.clear_cmd_after_r0 ? "cmd" : "none";
      const std::string idx = [&] {
        const auto i = [](size_t v) { return v == SIZE_MAX ? std::string("-") : std::to_string(v); };
        return fmt::format("window_first={} r0={} sb={} r1={}", i(f.window_first), i(f.r0), i(f.sb), i(f.r1));
      }();
      NdLog(fmt::format(
          "sh-chain f={} skip={} off={} diag={} {} draws={} d0={:08X}/{:08X} base={:X} {}x{} gfmt={:X} "
          "d0_img={} leading_clear={} r0_flags=0x{:X} r0_clear={} r0_clear_dropped={} t13={} [{}] "
          "sb_vs={:016X} sb_ps={:016X} ps9={} prim={} count={} wm={:X} sb_why={} c14={:08X}/{:08X} "
          "base={:X} gfmt={:X} c14_img={} t15={} [{}] r1_swap_planned={} r1_reject={} rejects=[{}] "
          "other_rejects=[{}] foreign={} writes_foreign={} tail={} pending_clear={} held={}",
          s.frames, s.skip_frame ? 1 : 0, s.shadows_off ? 1 : 0, s.diagnostic ? 1 : 0, idx, f.draws,
          f.d0.handle, f.d0.address, f.d0.base, f.d0.width, f.d0.height, f.d0.format, surface(f.d0, true),
          !f.leading_clear_seen ? "none" : f.leading_clear_full ? "full" : "partial", f.r0_flags, clear_form,
          f.r0_clear_dropped ? 1 : 0, f.t13_gen, texture(f.t13_gen), f.sb_vs, f.sb_ps,
          f.sb_ps == kNdShtSmartblitPs9 ? 1 : 0, f.sb_prim, f.sb_count, f.sb_wm, NdShtSbWhyName(f.sb_why),
          f.c14.handle, f.c14.address, f.c14.base, f.c14.format, surface(f.c14, false), f.t15_gen,
          texture(f.t15_gen), f.r1_swap_planned ? 1 : 0,
          s.r1_reject == UINT32_MAX ? std::string("-") : fmt::format("r{}", s.r1_reject), rejects, other_rejects,
          f.foreign, f.writes_foreign, NdShtTailWhyName(f.tail), s.pc.pending ? (s.pc_cmd ? "cmd" : "flag") : "0",
          s.c14.stale ? 1 : 0));
      if (s.win.frames >= kNdShtLogFrames) {
        s.chain_logged_frames = 0;
        s.r1_rejects = {};
        s.other_rejects = {};
      }
    }
  }
  // ---- P-S1 ----
  if ((s.probe & kNdShtProbeCensus) && !s.skip_frame && s.cf.draws) {
    NdShtState::Census& c = s.census;
    NdShtState::CensusFrame& cf = s.cf;
    if (cf.group_draws) {
      cf.groups.push_back(cf.group_draws);
      c.segments += cf.group_segments;
    }
    ++c.frames;
    c.groups += cf.groups.size();
    c.draws_min = std::min(c.draws_min, cf.draws);
    c.draws_max = std::max(c.draws_max, cf.draws);
    if (!s.census_detail_logged) {
      s.census_detail_logged = true;
      std::string groups;
      for (uint32_t g : cf.groups) groups += fmt::format("{}{}", groups.empty() ? "" : ",", g);
      NdLog(fmt::format("sh-census-frame f={} draws={} quads={} groups=[{}]", s.frames, cf.draws,
                        cf.quad_lines.size(), groups));
      for (const std::string& line : cf.quad_lines) NdLog("sh-census-quad " + line);
    }
    if (c.frames >= kNdShtLogFrames) {
      const double per = 1.0 / double(c.frames);
      std::vector<std::pair<uint64_t, uint64_t>> top(c.families.begin(), c.families.end());
      std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
      std::string families;
      for (size_t i = 0; i < top.size() && i < 8; ++i) {
        const auto names = c.family_names[top[i].first];
        families += fmt::format("{}{:016X}:{:016X}={:.1f}", families.empty() ? "" : " ", names.first,
                                names.second, double(top[i].second) * per);
      }
      NdLog(fmt::format(
          "sh-census frames={} draws/f={:.1f} (min {} max {}) indices/f={:.0f} indexed={:.1f} up={:.1f} "
          "nonindexed={:.1f} quads/f={:.2f} groups/f={:.2f} occluders/f={:.1f} s_title={:.3f} "
          "ps_draws/f={:.1f} vs0/f={:.1f} vs1/f={:.1f} bias/f={:.1f} clamp/f={:.1f} clip/f={:.1f} "
          "alpha/f={:.1f} a2c/f={:.1f} stencil_test/f={:.1f} cull=[{}] depth_func=[{}] families={} top: {}",
          c.frames, double(c.draws) * per, c.draws_min, c.draws_max, double(c.indices) * per,
          double(c.indexed) * per, double(c.up) * per, double(c.nonindexed) * per, double(c.quads) * per,
          double(c.groups) * per, double(c.occluders) * per,
          c.occluders ? 1.0 - double(c.segments) / double(c.occluders) : 0.0, double(c.ps_draws) * per,
          double(c.vs0) * per, double(c.vs1) * per, double(c.bias) * per, double(c.clamp) * per,
          double(c.clip) * per, double(c.alpha) * per, double(c.a2c) * per, double(c.stencil_test) * per,
          NdShtHist(c.cull, per), NdShtHist(c.depth_func, per), c.families.size(), families));
      c = NdShtState::Census{};
    }
  }
  // ---- P-S5 ----
  if (s.probe & kNdShtProbeRedraw) {
    NdShtState::Redraw& r = s.redraw;
    ++r.frames;
    if (s.shadows_off) ++r.night;
    else if (s.m12_why == kNdShtM12Unset) ++r.unset;
    if (!s.skip_frame && !s.shadows_off && f.window) {
      ++r.redraws;
      r.n_sum += f.draws;
      r.n_min = std::min(r.n_min, f.draws);
      r.n_max = std::max(r.n_max, f.draws);
      if (s.m12_why != kNdShtM12Unset)
        for (uint32_t i = 0; i < r.why.size(); ++i)
          if (s.m12_why & (1u << i)) ++r.why[i];
      for (uint32_t& ctx : r.contexts) {
        if (ctx == f.d0.handle) break;
        if (!ctx) {
          ctx = f.d0.handle;
          break;
        }
      }
    }
    if (r.frames >= kNdShtLogFrames) {
      std::string ctx;
      for (uint32_t h : r.contexts)
        if (h) ctx += fmt::format("{}{:08X}", ctx.empty() ? "" : ",", h);
      NdLog(fmt::format("sh-redraw frames={} redraws={} r={:.3f} night={} no_decision={} why: adaptive_off={} "
                        "no_map={} move={} turn={} sun={} age={} n_avg={:.1f} n_min={} n_max={} ctx=[{}]",
                        r.frames, r.redraws, double(r.redraws) / double(r.frames), r.night, r.unset, r.why[0],
                        r.why[1], r.why[2], r.why[3], r.why[4], r.why[5],
                        r.redraws ? double(r.n_sum) / double(r.redraws) : 0.0,
                        r.redraws ? r.n_min : 0u, r.n_max, ctx));
      r = NdShtState::Redraw{};
    }
  }
}

// ============================================================================
// P-C1: the shadow-caster census. LOG ONLY:
// nothing is culled, nothing recorded differently. gta4_quest_cull_sh 1 (hot reload): on every frame that
// redraws the sun shadow map (not a skip, not night, not a diagnostic frame) the frame's command list is walked once
// before recording (NdShtFrameBegin -> NdCshFrame; the A-full head issue skips members in the record loop, this walk
// does not), and every occluder of the shadow window (a draw into the shadow map's targets that writes no stencil --
// NdShtCensusDraw's "quads" split the stencil groups) is tested:
//   * object box: NdCensusBounds (the indexed vertices' POSITION, cached per buffer generation / range;
//     unknown: skinned, non-float, no buffer, DrawPrimitiveUp, partial, gl_VertexIndex);
//   * world matrix: VS c0..c3 (RAGE row-vector gWorld; shadowzdir_vs0 reads world = x c0 + y c1 + z c2 + c3,
//     offsets 0 / 16 / 32 / 48 of its bank, then c60..c63 = light view and c[208 + a0] / c57 = the cascade
//     scale), from the draw's constant version (materialized or the lean ring copy, nd_af_runs_plan.h
//     NdAfBankFrom; unknown: no source). c0..c3 = world is verified for shadowzdir_vs0 ONLY: every other
//     shadow VS (instanced / packed / other layouts) is "unknown family" in the headline figures (never
//     counted outside: a lower bound), and its own c0..c3 reading is reported apart ("oth", untrusted);
//   * camera: the block's view inverse (rows right, up, -front, position) and sun direction (NdCshNoteCamera, the
//     frame's own); the hull of the 8 world corners swept along -sun by gta4_quest_cull_sh_sweep_m (and by infinity)
//     against
//       G: the game camera frustum (quest_xr::ReadHeadPose render_tan_w / _h, the symmetric mono frustum the
//          game renders; the atlas is shared and every 32nd frame draws whole eyes),
//       E: the union of the two eye frusta (eye_fov of each eye; the right apex moved by the IPD along right),
//     widened by gta4_quest_cull_sh_margin_deg and moved out by gta4_quest_cull_sh_margin_m (nd_csh_geom.h).
// f_c = share of occluders (and of their triangles) outside; per stencil group (the first 8), per SH3 segment
// (a run of equal NdFactsCoreHash inside a group, as P-S1 counts them: "seg" = segments whose every occluder is
// outside), for shadowzdir_vs0 alone; front = tested occluders (not unknown) whose world centre is in front of the
// camera (a sanity check of the camera reading: expect well over half). Roll: frames that did NOT redraw while the camera's right
// vector had turned more than gta4_quest_shadow_turn_deg since the last redraw (the rule compares only the forward
// vector, so a roll alone never redraws) and the largest such angle.
// Cost while on: the walk, a bounds lookup (a vertex scan on a cache miss) and 64 bytes of constants per
// occluder, on the recorder thread at the frame start: a census, never with fps. Off: one cvar read per frame
// (NdCshFrame), the hook tests a null pointer.
// No silent census: the camera exists only with gta4_quest_shadow_update 1, gta4_native_shadow_interval 1, the
// environment block and daylight, and a census frame needs nd_ and a redraw (on the desk skips most frames); every
// frame seen that is not a census frame is counted by its reason ("idle"), and the line is also written every 8 x 300
// frames seen, so census frames = 0 shows why.
// Logcat GTA4ND, every 300 census frames and when switched off:
//   sh-cull frames=<census frames> of=<frames seen> occl/f= tri/f= quads/f= groups/f= unknown=<%> (skin= nonfloat=
//     nobuf= up= partial= vidx= nobank= nonfinite=) front=<%> | G L=<m>: occl=<%> tri=<%> seg=<%> inf: occl=<%>
//     tri=<%> | E L: occl= tri= seg= inf: occl= tri= | vs0 occl/f= G=<%> E=<%> | oth occl/f= G=<%> E=<%> (the
//     non-vs0 occluders read as c0..c3 = world, untrusted, NOT in the headline) | f_G/frame min= max= | segs/f= |
//     groups [k:occl/f,G%,E% ...] | roll noredraw=<frames> roll=<frames> max_deg= | idle skip=<skip> night=
//     diag= nocam=<no camera> nond=<no nd_> | margin_deg= margin_m= sweep_m= tan_w= tan_h=
//     eyes=<pose|fallback> ipd=
//   unknown: skin..nonfinite as above, family = a non-vs0 occluder (world registers unverified).
REXCVAR_DEFINE_UINT32(gta4_quest_cull_sh, 0, "GTA IV/Graphics/Native Renderer",
                      "P-C1: 1 = census of the sun-shadow casters outside the game / eye frusta per redraw "
                      "(log line sh-cull, nothing culled; costs recorder CPU at the frame start) + P-C1b; C1 "
                      "(quest/deferred/nd_c1_live.inc): 2 = the title marks the vs0 occluders proved outside the "
                      "atlas clip volume (nothing dropped), 3 = the title drops them. 0 = off")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_cull_sh_sweep_m, 500.0, "GTA IV/Graphics/Native Renderer",
                      "P-C1: how far (metres) a caster's box is swept along the light (the census also "
                      "reports an infinite sweep)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_cull_sh_margin_deg, 5.0, "GTA IV/Graphics/Native Renderer",
                      "P-C1: angle (degrees) every frustum side is widened by (eye window 4 + turn 1)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_cull_sh_margin_m, 1.0, "GTA IV/Graphics/Native Renderer",
                      "P-C1: distance (metres) every frustum plane is moved out by (move 0.25 + PCF)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

struct Gta4NativeGraphicsSystem::NdCshState {
  // This frame's camera (the block, NdCshNoteCamera), consumed by NdCshFrame.
  bool cam = false;
  float vi[16] = {};
  float sun[3] = {};
  // Roll (forward-only rule).
  bool have_right = false;
  float redraw_right[3] = {};
  static constexpr uint32_t kGroups = 8;
  static constexpr uint32_t kTests = 4;  // G sweep, G infinite, E sweep, E infinite
  struct Win {
    uint64_t seen = 0, frames = 0, occluders = 0, tris = 0, quads = 0, groups = 0, front = 0, vs0 = 0;
    std::array<uint64_t, 10> unknown{};  // NdCensusBounds status 1..6, 7 no bank, 8 non-finite corners, 9 family
    uint64_t oth = 0;                    // non-vs0 occluders with a c0..c3 reading (untrusted, not in the headline)
    std::array<uint64_t, 2> oth_out{};   // G sweep, E sweep
    uint64_t idle_skip = 0, idle_night = 0, idle_diag = 0, idle_nocam = 0, idle_nond = 0;  // seen, no census
    uint64_t unknown_total = 0;
    std::array<uint64_t, kTests> out{}, out_tris{};
    std::array<uint64_t, 2> vs0_out{};  // G sweep, E sweep
    uint64_t segments = 0;
    std::array<uint64_t, 2> seg_out{};  // G sweep, E sweep
    std::array<uint64_t, kGroups> g_occl{}, g_out_g{}, g_out_e{};
    double f_min = 1.0, f_max = 0.0;  // per-frame f_c (G sweep, occluders)
    uint64_t noredraw = 0, roll = 0;
    float roll_max = 0;
    bool fallback_fov = false;
    float tan_w = 0, tan_h = 0, ipd = 0;
  } w;
};

// The block (RecordNativeFrame, before NdShtFrameBegin), while nd_csh_ exists: this frame's camera and sun, and
// the roll a frame without a redraw has accumulated since the last redraw.
void Gta4NativeGraphicsSystem::NdCshNoteCamera(const float* view_inverse, const float* sun, bool redraw) {
  NdCshState& s = *nd_csh_;
  std::memcpy(s.vi, view_inverse, sizeof(s.vi));
  std::memcpy(s.sun, sun, sizeof(s.sun));
  s.cam = true;
  const float right[3] = {view_inverse[0], view_inverse[1], view_inverse[2]};
  if (redraw || !s.have_right) {
    std::memcpy(s.redraw_right, right, sizeof(right));
    s.have_right = true;
    return;
  }
  ++s.w.noredraw;
  const float la = std::sqrt(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]);
  const float lb = std::sqrt(s.redraw_right[0] * s.redraw_right[0] + s.redraw_right[1] * s.redraw_right[1] +
                             s.redraw_right[2] * s.redraw_right[2]);
  if (la < 1e-6f || lb < 1e-6f) return;
  const float c = std::clamp((right[0] * s.redraw_right[0] + right[1] * s.redraw_right[1] +
                              right[2] * s.redraw_right[2]) / (la * lb), -1.0f, 1.0f);
  const float deg = std::acos(c) * 57.29578f;
  if (deg > float(REXCVAR_GET(gta4_quest_shadow_turn_deg))) {
    ++s.w.roll;
    s.w.roll_max = std::max(s.w.roll_max, deg);
  }
}

namespace {
// (a template: the state is a private member type of the renderer, deduced here, never named)
template <typename State>
std::string NdCshLine(const State& s, double sweep, double margin_deg, double margin_m) {
  const auto& w = s.w;
  const double per = w.frames ? 1.0 / double(w.frames) : 0.0;
  const auto pct = [](uint64_t a, uint64_t b) { return b ? 100.0 * double(a) / double(b) : 0.0; };
  std::string groups;
  for (uint32_t g = 0; g < State::kGroups; ++g)
    if (w.g_occl[g])
      groups += fmt::format("{}{}:{:.1f},{:.1f},{:.1f}", groups.empty() ? "" : " ", g, double(w.g_occl[g]) * per,
                            pct(w.g_out_g[g], w.g_occl[g]), pct(w.g_out_e[g], w.g_occl[g]));
  return fmt::format(
      "sh-cull frames={} of={} occl/f={:.1f} tri/f={:.0f} quads/f={:.2f} groups/f={:.2f} unknown={:.1f}% (skin={} "
      "nonfloat={} nobuf={} up={} partial={} vidx={} nobank={} nonfinite={} family={}) front={:.1f}% | G L={:.0f}: "
      "occl={:.1f}% "
      "tri={:.1f}% seg={:.1f}% inf: occl={:.1f}% tri={:.1f}% | E L: occl={:.1f}% tri={:.1f}% seg={:.1f}% inf: "
      "occl={:.1f}% tri={:.1f}% | vs0 occl/f={:.1f} G={:.1f}% E={:.1f}% | oth occl/f={:.1f} G={:.1f}% E={:.1f}% | "
      "f_G/frame min={:.1f}% max={:.1f}% | segs/f={:.1f} | groups [{}] | roll noredraw={} roll={} max_deg={:.2f} | "
      "idle skip={} night={} diag={} nocam={} nond={} | margin_deg={:.1f} margin_m={:.2f} "
      "sweep_m={:.0f} tan_w={:.3f} tan_h={:.3f} eyes={} ipd={:.3f}",
      w.frames, w.seen, double(w.occluders) * per, double(w.tris) * per, double(w.quads) * per,
      double(w.groups) * per, pct(w.unknown_total, w.occluders), w.unknown[1], w.unknown[2], w.unknown[3],
      w.unknown[4], w.unknown[5], w.unknown[6], w.unknown[7], w.unknown[8], w.unknown[9], pct(w.front, w.occluders - w.unknown_total),
      sweep,
      pct(w.out[0], w.occluders), pct(w.out_tris[0], w.tris), pct(w.seg_out[0], w.segments),
      pct(w.out[1], w.occluders), pct(w.out_tris[1], w.tris), pct(w.out[2], w.occluders), pct(w.out_tris[2], w.tris),
      pct(w.seg_out[1], w.segments), pct(w.out[3], w.occluders), pct(w.out_tris[3], w.tris), double(w.vs0) * per,
      pct(w.vs0_out[0], w.vs0), pct(w.vs0_out[1], w.vs0), double(w.oth) * per, pct(w.oth_out[0], w.oth),
      pct(w.oth_out[1], w.oth), w.frames ? 100.0 * w.f_min : 0.0, 100.0 * w.f_max, double(w.segments) * per, groups,
      w.noredraw, w.roll, w.roll_max, w.idle_skip, w.idle_night, w.idle_diag, w.idle_nocam, w.idle_nond, margin_deg,
      margin_m, sweep, w.tan_w, w.tan_h,
      w.fallback_fov ? "fallback" : "pose", w.ipd);
}
}  // namespace

// NdShtFrameBegin (RecordNativeFrame, after the decision, before the record loop): one census frame.
void Gta4NativeGraphicsSystem::NdCshFrame(bool skip_shadows, bool shadows_off, bool diagnostic) {
  const uint32_t mode = REXCVAR_GET(gta4_quest_cull_sh);
  if (mode != 1) [[likely]] {  // (2 / 3: C1 Sh2-Sh4, quest/deferred/nd_c1_live.inc; the census is value 1 only)
    if (nd_csh_) {
      if (nd_csh_->w.seen)
        NdLog(NdCshLine(*nd_csh_, REXCVAR_GET(gta4_quest_cull_sh_sweep_m), REXCVAR_GET(gta4_quest_cull_sh_margin_deg),
                        REXCVAR_GET(gta4_quest_cull_sh_margin_m)) +
              " (off)");
      nd_csh_.reset();  // the hook stops with it
    }
    if (nd_c1b_) [[unlikely]] NdC1bOff();  // P-C1b (below)
    return;
  }
  // C1 step Sh1 = P-C1b (below): its own sampling and window, no camera needed (every N-th frame seen).
  NdC1bFrame(!skip_shadows && !shadows_off, diagnostic);
  const double sweep = REXCVAR_GET(gta4_quest_cull_sh_sweep_m);
  const double margin_deg = REXCVAR_GET(gta4_quest_cull_sh_margin_deg);
  const double margin_m = REXCVAR_GET(gta4_quest_cull_sh_margin_m);
  if (!nd_csh_) {
    nd_csh_ = std::make_shared<NdCshState>();
    NdLog("sh-cull on: shadow-caster census (log only); the first frame waits for the camera");
    return;
  }
  NdCshState& s = *nd_csh_;
  NdCshState::Win& w = s.w;
  ++w.seen;
  const bool cam = s.cam;
  s.cam = false;
  if (skip_shadows || shadows_off || diagnostic || !cam || !nd_) {  // no census this frame: count why
    // (shadows_off covers the night state and gta4_native_shadow_interval 0; skip_shadows the skip and an
    // interval > 1)
    if (diagnostic) ++w.idle_diag;
    else if (shadows_off) ++w.idle_night;
    else if (skip_shadows) ++w.idle_skip;
    else if (!cam) ++w.idle_nocam;
    else ++w.idle_nond;
    if (w.seen >= 8ull * kNdShtLogFrames) {
      NdLog(NdCshLine(s, sweep, margin_deg, margin_m));
      s.w = NdCshState::Win{};
    }
    return;
  }
  // Camera basis (view inverse rows: right, up, -front, position) and the light's travel direction.
  float R[3] = {s.vi[0], s.vi[1], s.vi[2]}, U[3] = {s.vi[4], s.vi[5], s.vi[6]};
  float F[3] = {-s.vi[8], -s.vi[9], -s.vi[10]};
  const float C[3] = {s.vi[12], s.vi[13], s.vi[14]};
  ::quest_nd::NdCshNormalize(R);
  ::quest_nd::NdCshNormalize(U);
  ::quest_nd::NdCshNormalize(F);
  float D[3] = {-s.sun[0], -s.sun[1], -s.sun[2]};
  ::quest_nd::NdCshNormalize(D);
  // Frusta: the game's symmetric one, the two eyes (left = the game camera, right = + ipd along right).
  float tan_w = 0, tan_h = 0, ipd = 0, fov[2][4] = {};
#if REX_PLATFORM_ANDROID
  const quest_xr::HeadPose pose = quest_xr::ReadHeadPose();
  tan_w = pose.render_tan_w;
  tan_h = pose.render_tan_h;
  ipd = pose.ipd;
  std::memcpy(fov, pose.eye_fov, sizeof(fov));
#endif
  bool fallback = false;
  if (!(tan_w > 0.1f && tan_h > 0.1f)) {  // Quest 3: +-54 x +-55 degrees
    tan_w = 1.3764f;
    tan_h = 1.4281f;
    fallback = true;
  }
  if (!(ipd > 0.045f && ipd < 0.085f)) ipd = 0.064f;
  for (auto& e : fov) {  // [left, right, up, down] tangents
    if (!(e[0] < 0 && e[1] > 0 && e[2] > 0 && e[3] < 0)) {
      e[0] = -tan_w, e[1] = tan_w, e[2] = tan_h, e[3] = -tan_h;
      fallback = true;
    }
  }
  w.fallback_fov = fallback;
  w.tan_w = tan_w;
  w.tan_h = tan_h;
  w.ipd = ipd;
  const float mdeg = float(margin_deg), mm = float(margin_m), L = float(std::max(0.0, sweep));
  const ::quest_nd::NdCshFrustum game =
      ::quest_nd::NdCshMakeFrustum(C, R, U, F, -tan_w, tan_w, -tan_h, tan_h, mdeg);
  const float C_right[3] = {C[0] + ipd * R[0], C[1] + ipd * R[1], C[2] + ipd * R[2]};
  const ::quest_nd::NdCshFrustum eye[2] = {
      ::quest_nd::NdCshMakeFrustum(C, R, U, F, fov[0][0], fov[0][1], fov[0][3], fov[0][2], mdeg),
      ::quest_nd::NdCshMakeFrustum(C_right, R, U, F, fov[1][0], fov[1][1], fov[1][3], fov[1][2], mdeg)};

  ++w.frames;
  uint64_t frame_occl = 0, frame_out = 0;
  uint32_t group = 0;
  bool in_quads = false, any_occluder = false;
  uint64_t prev_core = 0;
  bool seg_open = false, seg_all_g = true, seg_all_e = true;
  const auto close_segment = [&] {
    if (!seg_open) return;
    ++w.segments;
    w.seg_out[0] += seg_all_g;
    w.seg_out[1] += seg_all_e;
    seg_open = false;
  };
  for (const NativeCommand& command : current_frame_) {
    if (!NdShtIsDraw(command.type)) continue;
    const NativePipelineState* st = command.pipeline_state.get();
    if (!st || !NdShtShadowTargets(st->render_targets[0], st->depth_stencil)) continue;
    const NativeFixedFunctionState& x = command.fixed_function_state;
    uint32_t prim = 0, count = 0;
    NdShtDrawArgs(command.bytes, command.type, prim, count);
    const bool front_write = x.stencil_enable && (x.stencil_write_mask & 0xFFu) &&
                             (x.stencil_fail || x.stencil_depth_fail || x.stencil_pass);
    const bool back_write = x.stencil_enable && x.two_sided_stencil && (x.back_stencil_write_mask & 0xFFu) &&
                            (x.ccw_stencil_fail || x.ccw_stencil_depth_fail || x.ccw_stencil_pass);
    if (front_write || back_write) {  // a stencil "quad": ends the group of occluders before it
      ++w.quads;
      if (!in_quads && any_occluder) {
        close_segment();
        ++group;
        any_occluder = false;
      }
      in_quads = true;
      continue;
    }
    in_quads = false;
    if (!any_occluder) ++w.groups;
    any_occluder = true;
    ++w.occluders;
    ++frame_occl;
    const uint32_t tris = ::quest_nd::NdCshTriangles(prim, count);
    w.tris += tris;
    const uint64_t vs_hash = st->vertex_shader_resource ? st->vertex_shader_resource->hash : 0;
    const uint64_t ps_hash = st->pixel_shader_resource ? st->pixel_shader_resource->hash : 0;
    const bool vs0 = vs_hash == kNdShtZdirVs0;
    w.vs0 += vs0;
    const uint64_t core = NdFactsCoreHash(*st, x, vs_hash, ps_hash, prim);
    if (!seg_open || core != prev_core) {
      close_segment();
      seg_open = true;
      seg_all_g = seg_all_e = true;
      prev_core = core;
    }
    const uint32_t gi = std::min(group, NdCshState::kGroups - 1);
    ++w.g_occl[gi];
    // Box, world matrix, corners.
    bool out[NdCshState::kTests] = {};
    float mn[3], mx[3], c[16] = {};
    uint32_t unknown = NdCensusBounds(command, mn, mx);
    if (!unknown) {
      NdAfBankSrc bank;
      if (command.shader_state && command.shader_state->vertex_constants)
        bank = NdAfBankFrom(command.shader_state->vertex_constants.get(), 64);
      if (!bank) {
        unknown = 7;
      } else {
        uint8_t host[64] = {};
        NdAfBankCopyHost(bank, host, 64);
        std::memcpy(c, host, sizeof(c));
      }
    }
    float corners[8][3];
    if (!unknown && !::quest_nd::NdCshWorldCorners(mn, mx, c, corners)) unknown = 8;
    if (!unknown && !vs0) {  // c0..c3 = world unverified for this family: reported apart, never "outside"
      ++w.oth;
      w.oth_out[0] += ::quest_nd::NdCshOutside(game, corners, D, L, mm);
      w.oth_out[1] += ::quest_nd::NdCshOutside(eye[0], corners, D, L, mm) &&
                      ::quest_nd::NdCshOutside(eye[1], corners, D, L, mm);
      unknown = 9;
    }
    if (unknown) {
      ++w.unknown[std::min<uint32_t>(unknown, 9)];
      ++w.unknown_total;
    } else {
      float centre[3] = {0, 0, 0};
      for (const auto& k : corners)
        for (int j = 0; j < 3; ++j) centre[j] += k[j] * 0.125f;
      if ((centre[0] - C[0]) * F[0] + (centre[1] - C[1]) * F[1] + (centre[2] - C[2]) * F[2] > 0) ++w.front;
      out[0] = ::quest_nd::NdCshOutside(game, corners, D, L, mm);
      out[1] = ::quest_nd::NdCshOutside(game, corners, D, -1.0f, mm);
      out[2] = ::quest_nd::NdCshOutside(eye[0], corners, D, L, mm) &&
               ::quest_nd::NdCshOutside(eye[1], corners, D, L, mm);
      out[3] = ::quest_nd::NdCshOutside(eye[0], corners, D, -1.0f, mm) &&
               ::quest_nd::NdCshOutside(eye[1], corners, D, -1.0f, mm);
    }
    for (uint32_t t = 0; t < NdCshState::kTests; ++t) {
      w.out[t] += out[t];
      if (out[t]) w.out_tris[t] += tris;
    }
    if (vs0) {
      w.vs0_out[0] += out[0];
      w.vs0_out[1] += out[2];
    }
    w.g_out_g[gi] += out[0];
    w.g_out_e[gi] += out[2];
    frame_out += out[0];
    seg_all_g = seg_all_g && out[0];
    seg_all_e = seg_all_e && out[2];
  }
  close_segment();
  if (frame_occl) {
    const double f = double(frame_out) / double(frame_occl);
    w.f_min = std::min(w.f_min, f);
    w.f_max = std::max(w.f_max, f);
  }
  if (w.frames >= kNdShtLogFrames || w.seen >= 8ull * kNdShtLogFrames) {
    NdLog(NdCshLine(s, sweep, margin_deg, margin_m));
    s.w = NdCshState::Win{};  // (the roll reference -- have_right / redraw_right -- lives outside the window)
  }
}

// ============================================================================
// C1 step Sh1 = P-C1b: the EXACT share of the shadowzdir_vs0 occluders whose object AABB is entirely outside the
// atlas clip volume (quest/deferred/nd_c1_clip.h: the vs0 position as four linear forms, planes +-x, +-y, far z only
// with clip_disable = 0, the exact w < 0 plane, epsilon from the host offset o (1 / min atlas side), the SH5 margin
// and fp32 bounds). LOG ONLY: nothing is culled, marked or recorded differently. With gta4_quest_cull_sh 1 the
// recorder walks the frame's command list once at the frame start (NdShtFrameBegin -> NdCshFrame -> NdC1bFrame) on
// every gta4_quest_cull_sh_c1b-th frame seen (default 4; 0 = P-C1b off) that is not a diagnostic frame -- hold frames
// too: the title and the worker carry every shadow draw on every frame, decides on the recorder --, and tests every
// vs0 occluder (an atlas draw, NdShtShadowTargets, that writes no stencil; the stencil-writing quads split the groups
// as in P-C1):
//   * box: nd_c1_clip.h C1Scan of the POSITION stream (usage 0, FLOAT3 / FLOAT4; skinned, gl_VertexIndex, non-float:
//     kept), cached in a table keyed by the C1 key (C1BoundsKey: POSITION stream / VB handle, address, size, offset,
//     stride; position offset / type; declaration handle + generation; IB handle, address, size, 16 / 32; start,
//     count, base vertex, restart, primitive) and refilled when a VB / IB generation changes; a non-finite position
//     keeps the draw (a flag, not a skip); primitive restart as the host applies it (strip / fan only, masked 32-bit
//     compare: C1RestartEffective); scans within gta4_quest_cull_sh_c1b_fill indices per census frame (else kept
//     as "budget" and retried on a later census frame);
//   * constants: the draw's VS bank (materialized or the lean ring copy, NdAfBankFrom): only the registers the
//     position reads, c0..c3, c56, c57, c60..c63 and c[208 + a0];
//   * clip control: the command's fixed state clip_control (PA_CL_CLIP_CNTL, device + 10564), C1ZTest.
// Counted per population: DrawIndexedPrimitive not from a cached-list replay (what the title hook of Sh2-Sh4 sees:
// f_x), replays and DrawPrimitive (tested the same way, reported apart: Sh5 / the DP ABI), DrawPrimitiveUp (never).
// f_x = outside f_x-population draws / ALL vs0 occluders (the upper bound). f_x_sh2 = the outside f_x draws Sh2
// could also cut / ALL vs0 occluders (the gate of 7.7: >= 10 %): no pixel shader (7.1 step 3), the POSITION VB and
// the IB watched (quest_watch_serial != 0) and clean now (QuestBufferWatchCleanAt), the watch trusted (active, not
// validate; g_qws_distrust, defined after this file, is not read: see the GTA4WATCH s4 line's distrust=). Those
// reads of producer fields are racy census reads (relaxed __atomic loads; a stale value only miscounts one draw).
// m: on census frames that redraw the map with the SH3 scope admitted, the share of the f_x draws NOT skipped by the
// A-full head issue (NdAfHeadSkip -> NdC1bNoteSkipped): those pay the record-loop iteration (a run's head is one of
// them: m is an upper bound). Keys: distinct C1 keys of the f_x population per window (150 frames) and over the last
// two windows (~300 frames: the table size), misses (new key) and generation refills, and their indices per census
// frame (fill_idx = both, an upper bound of Sh2's fill: under a trusted watch Sh2 does not refill on a generation).
// Cost while on: P-C1 (above) still walks every redraw frame; P-C1b adds, on census frames only, a walk plus per
// vs0 occluder a key, a hash lookup (a scan on a miss, at most gta4_quest_cull_sh_c1b_fill indices per census frame)
// and 10-11 registers of constants (recorder, frame start); other frames one counter. Off: NdCshFrame's one cvar
// read; NdAfHeadSkip tests nd_c1b_frame_.
// Logcat GTA4ND, every 150 frames seen and when switched off:
//   sh-c1b frames=<census frames> of=<frames seen> every=<N> redraw=<census frames that redrew> atlas=<w>x<h> |
//     occl/f= vs0/f= dip= dp= up= replay=<% of vs0 DIP> | f_x=<%> (<out>/<vs0>) f_x_dip=<% of tested DIP>
//     (<out>/<tested>) f_xy=<% without far z> tri=<% of vs0 DIP triangles> f/frame min= max= (over the census
//     frames with vs0 occluders; "-" when none) | f_x_sh2=<%> (<out>/<vs0>) sh2keep=[trust:..,ps:..,unwatched:..,
//     dirty:..] (the first reason per outside f_x draw) | planes first=[+x:..] any=[..] | m=<%> (out=<f_x draws on
//     admitted redraws> members=<head-skipped> frames=) | replay tested= out=<%> | dp tested= out=<%> |
//     keep=[up:..,prim:..,skin:..,vidx:..,decl:..,posfmt:..,nobuf:..,partial:..,empty:..,nonfinite:..,nobank:..,
//     a0neg:..,constnf:..,range:..,budget:..] | prim=[tri:..,rect:..,quad:..,other:..] restart=[on:..,list:..,
//     ri_hi:..] (vs0 DIP with the guest restart flag; of them on a list, where the host ignores it; with a restart
//     index the host never matches, 16-bit > 0xFFFF / 32-bit > 0xFFFFFF) pos_not0=<%> nonfinite=<%> clamp=<%>
//     (decode_mismatch=) z01=<%> a0=[neg:..,0-47:..,ge48:..] | groups=<seen> overflow=<occluders in groups >= 8> |
//     keys win= 300f= table= miss/f= regen/f= fill_idx/f= (miss= regen=) max=
//   sh-c1g g<k> occl= vs0= out=<%> a0=<first>[*: mixed] s=<x>,<y> c57=<x>,<y>,<z>,<w> |c60..63|=<n>,<n>,<n>,<n> |
//     quads=<n> qvs=<hash> qprim= qcount= qref= qbox=<mn>..<mx>|<why>        every 300 frames seen, last census frame
REXCVAR_DEFINE_UINT32(gta4_quest_cull_sh_c1b, 4, "GTA IV/Graphics/Native Renderer",
                      "C1 Sh1 (P-C1b): with gta4_quest_cull_sh 1, the exact clip-volume census of the vs0 shadow "
                      "occluders runs on every N-th frame (log lines sh-c1b / sh-c1g; nothing culled). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_cull_sh_c1b_fill, 262144, "GTA IV/Graphics/Native Renderer",
                      "C1 Sh1 (P-C1b): bounds-scan budget of the census, indices per census frame (a draw over "
                      "it is kept as 'budget' and scanned on a later census frame). 0 = unlimited")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint64_t kC1bLogFrames = 150;       // sh-c1b
constexpr uint64_t kC1bGroupLogFrames = 300;  // sh-c1g
constexpr size_t kC1bTableMax = 65536;        // bounds table entries (cleared when full)
enum C1bKeep : uint8_t {
  kC1bKeepUp = 0, kC1bKeepPrim, kC1bKeepSkin, kC1bKeepVidx, kC1bKeepDecl, kC1bKeepPosFmt, kC1bKeepNoBuf,
  kC1bKeepPartial, kC1bKeepEmpty, kC1bKeepNonFinite, kC1bKeepNoBank, kC1bKeepA0Neg, kC1bKeepConstNf, kC1bKeepRange,
  kC1bKeepBudget, kC1bKeepCount
};
constexpr const char* kC1bKeepNames[kC1bKeepCount] = {"up",      "prim",  "skin",      "vidx",   "decl",
                                                       "posfmt",  "nobuf", "partial",   "empty",  "nonfinite",
                                                       "nobank",  "a0neg", "constnf",   "range",  "budget"};
// Why an outside f_x draw would still not be cut by Sh2 (the first that applies).
enum C1bSh2Keep : uint8_t { kC1bSh2Trust = 0, kC1bSh2Ps, kC1bSh2Unwatched, kC1bSh2Dirty, kC1bSh2Count };
constexpr const char* kC1bSh2Names[kC1bSh2Count] = {"trust", "ps", "unwatched", "dirty"};
}  // namespace

struct Gta4NativeGraphicsSystem::NdC1bState {
  struct Entry {
    quest_nd::C1Bounds b;
    uint64_t vb_gen = 0, ib_gen = 0;
  };
  std::unordered_map<quest_nd::C1BoundsKey, Entry, quest_nd::C1BoundsKeyHasher> table;
  std::unordered_set<quest_nd::C1BoundsKey, quest_nd::C1BoundsKeyHasher> keys, keys_prev;
  uint64_t counter = 0;
  // m: this census frame's f_x draws by command index, waiting for the head issue.
  std::vector<uint8_t> marks;
  uint64_t marked = 0;
  static constexpr uint32_t kGroups = 8;
  struct Group {
    uint32_t occl = 0, vs0 = 0, out = 0, quads = 0;
    bool have = false, mixed = false;
    int a0 = 0;
    float s[2] = {0, 0}, c57[4] = {0, 0, 0, 0}, norm[4] = {0, 0, 0, 0};
    uint64_t qvs = 0;
    uint32_t qprim = 0, qcount = 0, qref = 0;
    std::string qbox = "-";
  };
  std::array<Group, kGroups> groups{};  // the last census frame
  uint32_t group_count = 0;
  uint64_t group_seen = 0;
  struct Win {
    uint64_t seen = 0, frames = 0, redraw = 0, m_frames = 0;
    uint64_t occl = 0, vs0 = 0, dip = 0, dp = 0, up = 0, replay = 0;
    uint64_t tested = 0, out = 0, out_xy = 0, tris = 0, out_tris = 0;
    std::array<uint64_t, quest_nd::kC1PlaneCount> first{}, any{};
    uint64_t rp_tested = 0, rp_out = 0, dp_tested = 0, dp_out = 0;
    std::array<uint64_t, kC1bKeepCount> keep{};
    std::array<uint64_t, 4> prim{};  // tri (list / strip / fan), rect 8, quad 13, other
    uint64_t pos_not0 = 0, nonfinite = 0, clamp = 0, clamp_mismatch = 0, z01 = 0;
    std::array<uint64_t, 3> a0{};    // < 0, 0..47, >= 48
    uint64_t restart_on = 0, restart_list = 0, restart_ri_hi = 0;
    uint64_t out_sh2 = 0;
    std::array<uint64_t, kC1bSh2Count> sh2keep{};
    uint64_t groups = 0, group_overflow = 0;
    uint64_t m_out = 0, m_members = 0;
    uint64_t miss = 0, regen = 0, fill_idx = 0, fill_miss = 0, fill_regen = 0, fill_max = 0;
    uint64_t f_frames = 0;  // census frames with vs0 occluders (f_min / f_max)
    double f_min = 1.0, f_max = 0.0;
    uint32_t atlas_w = 0, atlas_h = 0;
  } w;
};

namespace {
template <typename State>
std::string NdC1bLine(const State& s, uint32_t every) {
  const auto& w = s.w;
  const double per = w.frames ? 1.0 / double(w.frames) : 0.0;
  const auto pct = [](uint64_t a, uint64_t b) { return b ? 100.0 * double(a) / double(b) : 0.0; };
  std::string first, any, keep, sh2;
  for (uint32_t k = 0; k < kC1bSh2Count; ++k) sh2 += fmt::format("{}{}:{}", k ? "," : "", kC1bSh2Names[k], w.sh2keep[k]);
  const std::string fmin = w.f_frames ? fmt::format("{:.1f}%", 100.0 * w.f_min) : std::string("-");
  const std::string fmax = w.f_frames ? fmt::format("{:.1f}%", 100.0 * w.f_max) : std::string("-");
  for (uint8_t p = 0; p < quest_nd::kC1PlaneCount; ++p) {
    first += fmt::format("{}{}:{}", p ? "," : "", quest_nd::C1PlaneName(p), w.first[p]);
    any += fmt::format("{}{}:{}", p ? "," : "", quest_nd::C1PlaneName(p), w.any[p]);
  }
  for (uint32_t k = 0; k < kC1bKeepCount; ++k)
    keep += fmt::format("{}{}:{}", k ? "," : "", kC1bKeepNames[k], w.keep[k]);
  size_t both = s.keys.size();
  for (const auto& k : s.keys_prev) both += s.keys.count(k) ? 0 : 1;
  return fmt::format(
      "sh-c1b frames={} of={} every={} redraw={} atlas={}x{} | occl/f={:.1f} vs0/f={:.1f} dip={:.1f}% dp={:.1f}% "
      "up={:.1f}% replay={:.1f}% | f_x={:.2f}% ({}/{}) f_x_dip={:.2f}% ({}/{}) f_xy={:.2f}% tri={:.2f}% f/frame "
      "min={} max={} | f_x_sh2={:.2f}% ({}/{}) sh2keep=[{}] | planes first=[{}] any=[{}] | m={:.1f}% (out={} "
      "members={} frames={}) | replay tested={} out={:.1f}% | dp tested={} out={:.1f}% | keep=[{}] | "
      "prim=[tri:{},rect:{},quad:{},other:{}] restart=[on:{},list:{},ri_hi:{}] pos_not0={:.1f}% nonfinite={:.2f}% "
      "clamp={:.1f}% (decode_mismatch={}) z01={:.1f}% a0=[neg:{},0-47:{},ge48:{}] | groups={} overflow={} | keys "
      "win={} 300f={} table={} miss/f={:.1f} regen/f={:.1f} fill_idx/f={:.0f} (miss={:.0f} regen={:.0f}) max={}",
      w.frames, w.seen, every, w.redraw, w.atlas_w, w.atlas_h, double(w.occl) * per, double(w.vs0) * per,
      pct(w.dip, w.vs0), pct(w.dp, w.vs0), pct(w.up, w.vs0), pct(w.replay, w.dip), pct(w.out, w.vs0), w.out, w.vs0,
      pct(w.out, w.tested), w.out, w.tested, pct(w.out_xy, w.vs0), pct(w.out_tris, w.tris), fmin, fmax,
      pct(w.out_sh2, w.vs0), w.out_sh2, w.vs0, sh2, first, any,
      w.m_out ? 100.0 - pct(w.m_members, w.m_out) : 0.0, w.m_out, w.m_members, w.m_frames, w.rp_tested,
      pct(w.rp_out, w.rp_tested), w.dp_tested, pct(w.dp_out, w.dp_tested), keep, w.prim[0], w.prim[1], w.prim[2],
      w.prim[3], w.restart_on, w.restart_list, w.restart_ri_hi, pct(w.pos_not0, w.vs0), pct(w.nonfinite, w.vs0),
      pct(w.clamp, w.vs0), w.clamp_mismatch, pct(w.z01, w.vs0), w.a0[0], w.a0[1], w.a0[2], w.groups,
      w.group_overflow, s.keys.size(), both, s.table.size(), double(w.miss) * per, double(w.regen) * per,
      double(w.fill_idx) * per, double(w.fill_miss) * per, double(w.fill_regen) * per, w.fill_max);
}
// c[reg] of a bank source in host order (16 bytes).
inline void NdC1bReg(const NdAfBankSrc& b, uint32_t reg, float out[4]) {
  uint8_t bytes[16];
  if (b.guest) {
    const uint8_t* in = b.guest->data() + size_t(reg) * 16;
    for (uint32_t i = 0; i < 16; i += 4) {
      bytes[i] = in[i + 3];
      bytes[i + 1] = in[i + 2];
      bytes[i + 2] = in[i + 1];
      bytes[i + 3] = in[i];
    }
  } else {
    std::memcpy(bytes, b.host + size_t(reg) * 16, 16);
  }
  std::memcpy(out, bytes, 16);
}
}  // namespace

// The head issue skipped a proven member of this census frame (m).
void Gta4NativeGraphicsSystem::NdC1bNoteSkipped(size_t index) {
  NdC1bState* s = nd_c1b_.get();
  if (!s || index >= s->marks.size() || !s->marks[index]) return;
  s->marks[index] = 0;
  ++s->w.m_members;
}

void Gta4NativeGraphicsSystem::NdC1bOff() {
  nd_c1b_frame_ = false;
  if (nd_c1b_ && nd_c1b_->w.seen) NdLog(NdC1bLine(*nd_c1b_, REXCVAR_GET(gta4_quest_cull_sh_c1b)) + " (off)");
  nd_c1b_.reset();
}

// NdCshFrame (gta4_quest_cull_sh 1), every frame.
void Gta4NativeGraphicsSystem::NdC1bFrame(bool redraw, bool diagnostic) {
  nd_c1b_frame_ = false;  // (the previous frame's marks are complete: its record loop ran)
  const uint32_t every = REXCVAR_GET(gta4_quest_cull_sh_c1b);
  if (!every) {
    if (nd_c1b_) NdC1bOff();
    return;
  }
  if (!nd_c1b_) {
    nd_c1b_ = std::make_shared<NdC1bState>();
    NdLog(fmt::format("sh-c1b on: exact clip-volume census of the vs0 shadow occluders every {} frames (log only)",
                      every));
  }
  NdC1bState& s = *nd_c1b_;
  NdC1bState::Win& w = s.w;
  if (!s.marks.empty()) {
    s.marks.clear();
    s.marked = 0;
  }
  ++w.seen;
  ++s.group_seen;
  const auto log_window = [&] {
    if (w.seen >= kC1bLogFrames) {
      NdLog(NdC1bLine(s, every));
      s.keys_prev.swap(s.keys);
      s.keys.clear();
      s.w = NdC1bState::Win{};
    }
    if (s.group_seen >= kC1bGroupLogFrames) {
      s.group_seen = 0;
      for (uint32_t g = 0; g < std::min(s.group_count, NdC1bState::kGroups); ++g) {
        const NdC1bState::Group& q = s.groups[g];
        NdLog(fmt::format(
            "sh-c1g g{} occl={} vs0={} out={:.1f}% a0={}{} s={:.5g},{:.5g} c57={:.5g},{:.5g},{:.5g},{:.5g} "
            "|c60..63|={:.4g},{:.4g},{:.4g},{:.4g} | quads={} qvs={:016X} qprim={} qcount={} qref={} qbox={}",
            g, q.occl, q.vs0, q.vs0 ? 100.0 * double(q.out) / double(q.vs0) : 0.0, q.a0, q.mixed ? "*" : "", q.s[0],
            q.s[1], q.c57[0], q.c57[1], q.c57[2], q.c57[3], q.norm[0], q.norm[1], q.norm[2], q.norm[3], q.quads, q.qvs,
            q.qprim, q.qcount, q.qref, q.qbox));
      }
    }
  };
  if (diagnostic || (++s.counter % every) != 0) {
    log_window();
    return;
  }
  ++w.frames;
  w.redraw += redraw;
  const bool m_frame = redraw && nd_af_sh_admit_;  // SH3 runs this frame: the head issue skips proven members
  w.m_frames += m_frame;
  s.groups = {};
  s.group_count = 0;
  uint32_t group = 0;
  bool in_quads = false, any_occluder = false;
  uint64_t frame_vs0 = 0, frame_out = 0, frame_fill = 0, frame_fill_pop = 0;
  const uint64_t fill_budget = REXCVAR_GET(gta4_quest_cull_sh_c1b_fill);
  // Sh2's trust condition and the watch epochs (producer state: racy census reads).
  const bool watch_trusted = __atomic_load_n(&buffer_watch_active_, __ATOMIC_RELAXED) &&
                             !__atomic_load_n(&buffer_watch_validate_, __ATOMIC_RELAXED);
  const bool watch_epochs = buffer_watch_epochs_ready_.load(std::memory_order_acquire);
  const auto watched_clean = [&](const NativeBufferResource& r, bool& watched) {
    const uint64_t serial = __atomic_load_n(&r.quest_watch_serial, __ATOMIC_RELAXED);
    const uint32_t physical = __atomic_load_n(&r.quest_watch_physical, __ATOMIC_RELAXED);
    watched = watch_epochs && serial != 0;
    return watched && QuestBufferWatchCleanAt(serial, physical, r.guest_size);
  };
  NdC1bState::Group overflow_sink{};  // groups >= kGroups: counted apart (w.group_overflow), not merged into g7
  NdC1bState::Group pending{};  // the quads before the next group
  size_t index = 0;
  for (const NativeCommand& command : current_frame_) {
    const size_t at = index++;
    if (!NdShtIsDraw(command.type)) continue;
    const NativePipelineState* st = command.pipeline_state.get();
    if (!st || !NdShtShadowTargets(st->render_targets[0], st->depth_stencil)) continue;
    const NativeFixedFunctionState& x = command.fixed_function_state;
    uint32_t prim = 0, count = 0;
    NdShtDrawArgs(command.bytes, command.type, prim, count);
    const bool front_write = x.stencil_enable && (x.stencil_write_mask & 0xFFu) &&
                             (x.stencil_fail || x.stencil_depth_fail || x.stencil_pass);
    const bool back_write = x.stencil_enable && x.two_sided_stencil && (x.back_stencil_write_mask & 0xFFu) &&
                            (x.ccw_stencil_fail || x.ccw_stencil_depth_fail || x.ccw_stencil_pass);
    const NativeVertexDeclaration* decl = st->vertex_declaration_resource.get();
    const VertexElement* position = nullptr;
    bool skinned = false;
    if (decl)
      for (const VertexElement& e : decl->elements) {
        if (e.usage == 1 || e.usage == 2) skinned = true;  // BLENDWEIGHT / BLENDINDICES
        if (e.usage == 0 && e.usage_index == 0 && !position) position = &e;
      }
    // Box of a draw (DIP / DP) through the C1 key; returns the keep reason, kC1bKeepCount = usable.
    const auto bounds = [&](bool count_fill, quest_nd::C1Bounds& out) -> uint8_t {
      if (command.type == CommandType::kDrawPrimitiveUp) return kC1bKeepUp;
      if (skinned) return kC1bKeepSkin;
      if (st->vertex_shader_resource && st->vertex_shader_resource->uses_vertex_index) return kC1bKeepVidx;
      if (!decl || !position || position->stream >= kVertexStreamCount) return kC1bKeepDecl;
      if (position->type != 0x2A23B9 && position->type != 0x1A23A6) return kC1bKeepPosFmt;
      const auto& ss = st->vertex_streams[position->stream];
      const auto& vb = command.vertex_buffers[position->stream];
      const bool indexed = command.type == CommandType::kDrawIndexedPrimitive;
      if (!vb || !ss.stride || (indexed && !command.index_buffer)) return kC1bKeepNoBuf;
      quest_nd::C1BoundsKey k;
      k.pos_stream = position->stream;
      k.vb_handle = vb->handle;
      k.vb_address = vb->guest_address;
      k.vb_size = vb->guest_size;
      k.stream_offset = ss.offset;
      k.stride = ss.stride;
      k.pos_offset = position->offset;
      k.pos_type = position->type;
      k.decl = decl->handle;
      k.decl_epoch = decl->generation;
      k.prim = prim;
      k.indexed = indexed ? 1u : 0u;
      if (indexed) {
        DrawIndexedPrimitiveCommand d{};
        if (command.bytes.size() < sizeof(d)) return kC1bKeepNoBuf;
        std::memcpy(&d, command.bytes.data(), sizeof(d));
        k.ib_handle = command.index_buffer->handle;
        k.ib_address = command.index_buffer->guest_address;
        k.ib_size = command.index_buffer->guest_size;
        k.ib_32 = (command.index_buffer->flags & kIndex32Flag) ? 1u : 0u;
        k.start = d.start_index;
        k.count = d.index_count;
        k.base_vertex = d.base_vertex;
        k.restart = d.primitive_restart_enabled ? 1u : 0u;
        k.restart_index = d.primitive_restart_enabled ? d.primitive_restart_index : 0u;
      } else {
        DrawPrimitiveCommand d{};
        if (command.bytes.size() < sizeof(d)) return kC1bKeepNoBuf;
        std::memcpy(&d, command.bytes.data(), sizeof(d));
        k.start = d.start_vertex;
        k.count = d.vertex_count;
      }
      const uint64_t vb_gen = vb->generation, ib_gen = indexed ? command.index_buffer->generation : 0;
      if (count_fill) s.keys.insert(k);
      auto it = s.table.find(k);
      const bool miss = it == s.table.end();
      const bool regen = !miss && (it->second.vb_gen != vb_gen || it->second.ib_gen != ib_gen);
      if (miss || regen) {
        // The scan budget (indices per census frame; one scan is at most quest_nd::kC1MaxScan indices).
        const uint64_t scan = std::min<uint64_t>(k.count, quest_nd::kC1MaxScan);
        if (fill_budget && frame_fill + scan > fill_budget) return kC1bKeepBudget;
        if (miss && s.table.size() >= kC1bTableMax) s.table.clear();
        const std::vector<uint8_t>& vp = vb->payload;
        NdC1bState::Entry e;
        if (indexed) {
          const std::vector<uint8_t>& ip = command.index_buffer->payload;
          e.b = quest_nd::C1Scan(vp.data(), vp.size(), ss.offset, ss.stride, position->offset, true, ip.data(),
                                 ip.size(), k.ib_32 != 0, k.start, k.count, k.base_vertex, prim, k.restart != 0,
                                 k.restart_index);
        } else {
          e.b = quest_nd::C1Scan(vp.data(), vp.size(), ss.offset, ss.stride, position->offset, false, nullptr, 0,
                                 false, k.start, k.count, 0, prim, false, 0);
        }
        e.vb_gen = vb_gen;
        e.ib_gen = ib_gen;
        it = s.table.insert_or_assign(k, e).first;
        frame_fill += scan;  // (quads too: the budget bounds the recorder's work, not only f_x's)
        if (count_fill) {
          frame_fill_pop += scan;
          w.miss += miss;
          w.regen += regen;
          w.fill_miss += miss ? scan : 0;
          w.fill_regen += regen ? scan : 0;
        }
      }
      out = it->second.b;
      if (out.nonfinite) return kC1bKeepNonFinite;
      if (out.status == quest_nd::kC1ScanPartial) return kC1bKeepPartial;
      if (out.status != quest_nd::kC1ScanOk) return kC1bKeepEmpty;
      return kC1bKeepCount;
    };
    if (front_write || back_write) {  // a stencil "quad": ends the group of occluders before it
      if (!in_quads && any_occluder) {
        ++group;
        any_occluder = false;
        pending = NdC1bState::Group{};
      }
      in_quads = true;
      if (!pending.quads++) {
        pending.qvs = st->vertex_shader_resource ? st->vertex_shader_resource->hash : 0;
        pending.qprim = prim;
        pending.qcount = count;
        pending.qref = x.stencil_reference;
        quest_nd::C1Bounds qb;
        const uint8_t why = bounds(false, qb);
        pending.qbox = why == kC1bKeepCount ? fmt::format("{:.4g},{:.4g},{:.4g}..{:.4g},{:.4g},{:.4g}", qb.mn[0],
                                                          qb.mn[1], qb.mn[2], qb.mx[0], qb.mx[1], qb.mx[2])
                                            : std::string(kC1bKeepNames[why]);
      }
      continue;
    }
    in_quads = false;
    const bool tracked = group < NdC1bState::kGroups;  // sh-c1g keeps the first kGroups groups
    if (!any_occluder) {
      any_occluder = true;
      ++w.groups;
      if (tracked) {
        s.groups[group] = pending;
        s.group_count = std::max(s.group_count, group + 1);
      }
      pending = NdC1bState::Group{};
    }
    NdC1bState::Group& grp = tracked ? s.groups[group] : overflow_sink;
    ++w.occl;
    ++grp.occl;
    w.group_overflow += !tracked;
    const uint64_t vs_hash = st->vertex_shader_resource ? st->vertex_shader_resource->hash : 0;
    if (vs_hash != kNdShtZdirVs0) continue;
    ++w.vs0;
    ++grp.vs0;
    ++frame_vs0;
    const bool dip = command.type == CommandType::kDrawIndexedPrimitive;
    const bool dp = command.type == CommandType::kDrawPrimitive;
    bool replay = false;
    if (dip && command.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
      DrawIndexedPrimitiveCommand d{};
      std::memcpy(&d, command.bytes.data(), sizeof(d));
      replay = (d.origin_flags & kDrawCommandOriginCachedReplay) != 0;
      if (d.primitive_restart_enabled) {  // the host's restart rule (quest_nd::C1RestartEffective)
        const bool index32 = command.index_buffer && (command.index_buffer->flags & kIndex32Flag) != 0;
        ++w.restart_on;
        w.restart_list += !(prim == 3 || prim == 5 || prim == 6 || prim == 8);
        w.restart_ri_hi += d.primitive_restart_index > (index32 ? quest_nd::kC1VertexIndexMask : 0xFFFFu);
      }
    }
    w.dip += dip;
    w.dp += dp;
    w.up += command.type == CommandType::kDrawPrimitiveUp;
    w.replay += replay;
    const bool population = dip && !replay;  // f_x: what the title DIP hook sees
    const uint32_t tris = ::quest_nd::NdCshTriangles(prim, count);
    if (population) w.tris += tris;
    const uint32_t pc = (prim == 4 || prim == 5 || prim == 6) ? 0u : prim == 8 ? 1u : prim == 13 ? 2u : 3u;
    ++w.prim[pc];
    if (position && position->stream != 0) ++w.pos_not0;
    const quest_nd::C1ClipControl cc = quest_nd::C1DecodeClipControl(x.clip_control);
    w.clamp += cc.clip_disable;
    w.z01 += cc.zero_to_one;
    w.clamp_mismatch += cc.clip_disable != (x.depth_clamp_enable != 0);
    // Constants: only the registers the position reads (c0..c3, c56, c57, c60..c63, c[208 + a0] when a0 is in
    // [0, 47]); the others stay unset (C1Vs0Forms and sh-c1g read none of them).
    float regs[256 * 4];
    uint32_t reg_count = 0;
    const auto* vc = command.shader_state ? command.shader_state->vertex_constants.get() : nullptr;
    if (const NdAfBankSrc b = NdAfBankFrom(vc, 64 * 16)) {
      for (const uint32_t reg : {0u, 1u, 2u, 3u, 56u, 57u, 60u, 61u, 62u, 63u}) NdC1bReg(b, reg, &regs[reg * 4]);
      reg_count = 64;
      const float c56y = regs[56 * 4 + 1];
      const int a0 = std::isfinite(c56y) ? quest_nd::C1Vs0A0(c56y) : -1;
      w.a0[a0 < 0 ? 0 : a0 < 48 ? 1 : 2] += 1;
      const uint32_t need = quest_nd::C1Vs0RegsNeeded(c56y);
      if (need > 64) {
        if (const NdAfBankSrc b2 = NdAfBankFrom(vc, need * 16)) {
          NdC1bReg(b2, need - 1, &regs[(need - 1) * 4]);
          reg_count = need;
        }
      }
    }
    uint8_t keep = pc != 0 ? uint8_t(kC1bKeepPrim) : uint8_t(kC1bKeepCount);
    quest_nd::C1Bounds box;
    if (keep == kC1bKeepCount) keep = bounds(population, box);
    quest_nd::C1Forms forms;
    if (keep == kC1bKeepCount) {
      if (!reg_count) {
        keep = kC1bKeepNoBank;
      } else {
        forms = quest_nd::C1Vs0Forms(regs, reg_count);
        if (forms.why == quest_nd::kC1A0Neg) keep = kC1bKeepA0Neg;
        else if (forms.why == quest_nd::kC1ConstNonFinite) keep = kC1bKeepConstNf;
        else if (forms.why == quest_nd::kC1BankShort) keep = kC1bKeepNoBank;
        else if (forms.why != quest_nd::kC1Ok) keep = kC1bKeepRange;
      }
    }
    if (reg_count) {  // the group's constants (sh-c1g): its first vs0 occluder with a bank
      const float c56y = regs[56 * 4 + 1];
      const int a0 = std::isfinite(c56y) ? quest_nd::C1Vs0A0(c56y) : -1;
      if (!grp.have) {
        grp.have = true;
        grp.a0 = a0;
        if (a0 >= 0 && a0 < 48 && reg_count > uint32_t(208 + a0)) {
          grp.s[0] = regs[(208 + a0) * 4];
          grp.s[1] = regs[(208 + a0) * 4 + 1];
        }
        for (int c = 0; c < 4; ++c) grp.c57[c] = regs[57 * 4 + c];
        for (int r = 0; r < 4; ++r) {
          const float* v = &regs[(60 + r) * 4];
          grp.norm[r] = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        }
      } else if (a0 != grp.a0) {
        grp.mixed = true;
      }
    }
    quest_nd::C1Result r;
    if (keep == kC1bKeepCount) {
      quest_nd::C1Params prm;
      prm.z_test = quest_nd::C1ZTest(x.clip_control, true);
      const uint32_t side = std::min(st->depth_stencil.width, st->depth_stencil.height);
      prm.o_max = side ? 1.0 / double(side) : 1.0;
      w.atlas_w = st->depth_stencil.width;
      w.atlas_h = st->depth_stencil.height;
      r = quest_nd::C1Test(forms, box.mn, box.mx, prm);
      if (r.why != quest_nd::kC1Ok) keep = r.why == quest_nd::kC1Range ? kC1bKeepRange : kC1bKeepNonFinite;
    }
    if (keep != kC1bKeepCount) {
      ++w.keep[keep];
      w.nonfinite += keep == kC1bKeepNonFinite;  // (a scanner flag or a non-finite box)
      continue;
    }
    if (dp) {
      ++w.dp_tested;
      w.dp_out += r.outside;
      continue;
    }
    if (replay) {
      ++w.rp_tested;
      w.rp_out += r.outside;
      continue;
    }
    ++w.tested;
    if (!r.outside) continue;
    ++w.out;
    ++grp.out;
    ++frame_out;
    w.out_tris += tris;
    w.out_xy += (r.planes & ~(1u << quest_nd::kC1Far)) != 0;
    ++w.first[r.first];
    for (uint8_t p = 0; p < quest_nd::kC1PlaneCount; ++p) w.any[p] += (r.planes >> p) & 1u;
    // Would Sh2 cut it too (f_x_sh2)? Trusted watch, no PS, the POSITION VB and the IB watched and clean now.
    {
      uint8_t why = kC1bSh2Count;
      if (!watch_trusted) {
        why = kC1bSh2Trust;
      } else if (st->pixel_shader || st->pixel_shader_resource) {
        why = kC1bSh2Ps;
      } else {
        // (an outside f_x draw is an indexed draw whose box was read: its POSITION VB and IB exist)
        bool vb_watched = false, ib_watched = false;
        const bool vb_clean = watched_clean(*command.vertex_buffers[position->stream], vb_watched);
        const bool ib_clean = watched_clean(*command.index_buffer, ib_watched);
        if (!vb_watched || !ib_watched) why = kC1bSh2Unwatched;
        else if (!vb_clean || !ib_clean) why = kC1bSh2Dirty;
      }
      if (why == kC1bSh2Count) ++w.out_sh2;
      else ++w.sh2keep[why];
    }
    if (m_frame) {
      if (s.marks.size() < current_frame_.size()) s.marks.resize(current_frame_.size(), 0);
      s.marks[at] = 1;
      ++s.marked;
    }
  }
  if (frame_vs0) {
    const double f = double(frame_out) / double(frame_vs0);
    ++w.f_frames;
    w.f_min = std::min(w.f_min, f);
    w.f_max = std::max(w.f_max, f);
  }
  w.fill_idx += frame_fill_pop;
  w.fill_max = std::max(w.fill_max, frame_fill_pop);
  if (m_frame && s.marked) {
    w.m_out += s.marked;
    nd_c1b_frame_ = true;  // NdAfHeadSkip -> NdC1bNoteSkipped during this frame's record loop
  }
  log_window();
}
