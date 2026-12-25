// Census of the G-buffer and its consumers, gta4_quest_nd_census N (collect N recorded frames, print
// once; edge triggered). Part of quest/deferred (nd_common.inc).
//
// What is counted (recorder thread, title draws in order; diagnostic variants
// are counted as recorded):
//  * G-buffer draws = NdClassifyDraw (nd_common.inc): draws into this frame's
//    G-buffer target (RT0..RT2 4-byte colour + depth-stencil, >= 512 px, not a
//    reflection; draws with a subset of its RTs or depth-only on its depth
//    count) before the first light pass / depth handoff, deferred_lighting_*
//    shaders excluded. NOT the title's kSceneToGBuffer marker: it wraps ~60
//    draws per frame (water, emissive and deferred_lighting draws among them),
//    most G-buffer geometry has render_phase kUnknown. The marker count stays
//    as evidence (gbuf_phase_draws, phase_overlap);
//  * pipeline rows (quest_nd::NdGbufPipelineRow) of every G-buffer draw:
//    shaders, blend, write masks, depth, cull, stencil, alpha test / A2C, late
//    (coverage) module, sample mask; distinct stencil references per row;
//  * runs (quest_nd::NdRunStats): consecutive G-buffer draws with one pipeline
//    in title order, three modes (exact / stencil ref dynamic / ref + cull
//    dynamic); a clear, resolve, handoff, texture lock, temporal update, a
//    non-G-buffer draw or a target change breaks every run;
//  * eye cull (quest_nd::NdEyeCullStats): the object-space AABB of what the draw
//    reads (float3/float4 POSITION of its vertex range, through its indices;
//    computed once per VB generation / IB range and cached; skinned
//    declarations, an incomplete scan (index / vertex out of its buffer, past
//    the scan cap: partial) and vertex shaders reading gl_VertexIndex /
//    gl_InstanceIndex (vidx) -> unknown; a bank whose c8..c11 fails
//    clip.w == -view.z at the AABB centre -> unknown (inconsistent); windows
//    widened by 2 pixels per edge for renderArea rounding and the guest
//    half-pixel offset) projected with the draw's WVP, VS c8..c11 read
//    row-vector (clip = (p,1) * WVP: clip_j = p.x c8.j + p.y c9.j + p.z c10.j
//    + c11.j; the bank the draw bound, nd_vs_bank_), for the right eye plus its
//    clip offset, against both eye windows of the frame (stereo layer) with
//    clip-space plane tests (a box is outside when all 8 corners are beyond
//    one window edge or behind the camera). Frames that render whole eyes
//    (eye_window_refresh) are not tested. The first 3 distinct G-buffer vertex
//    shaders of each census get a dump (c0..c15, the AABB centre in clip / NDC,
//    view z through c4..c7); the self-check counts clip.w == -view.z (WVP and
//    WorldView agree) and AABB centres in the viewport / eye windows;
//    wvp_rows_on / wvp_cols_on: centres on screen under the old column reading
//    (dot(c[8+j], p)) / the row-vector reading;
//  * d810 consumers: every draw whose depth attachment is the depth handoff's
//    destination surface of this frame, until a clear of it, with its stencil
//    and depth state, phase, role and whether the lights ran before it;
//  * depth writes while sampling a depth copy (805 / 822: a GPU-produced
//    k_24_8 / k_24_8_FLOAT texture) or the packed alias (806);
//  * the G-buffer pipelines whose stencil function is not ALWAYS.
//
// Log (GTA4ND), at the end:
//   census frames=<n> requested=<N> windowed=<n> full=<n> gbuf_draws=<n> per_frame=<x> rows=<n>
//          gbuf_min=<n> gbuf_median=<n> gbuf_max=<n> gbuf_phase_draws=<n> phase_overlap=<n>
//          classify=target
//          (frames < requested: a partial report, the census was re-armed early;
//          gbuf_phase_draws: draws under the kSceneToGBuffer marker, phase_overlap:
//          of them G-buffer by target)
//   census gbuf-target found_frames=<n> multi_set_frames=<n> rt=<h8>,<h8>,<h8> depth=<h8>
//          fmt=<vk>,<vk>,<vk>:<vk> size=<W>x<H> depth_only=<n> subset_rt=<n>
//          lighting_excluded=<n> after_close=<n> foreign_color=<n>
//   census row #<i> draws=<n> frames=<n> refs=<distinct front stencil refs>
//          ref_changes=<changes between the row's draws> prim=<xenos primitive type> key=<16 hex>
//          id=<quest_pipeline_identity> memo=<pipeline_memo_signature> vs=<name> ps=<name>
//          blend=<b0>/<b1>/<b2> wm=<rt0>,<rt1>,<rt2> depth=<en>/<func>/<write> cull=<c>
//          st=<en>,<func>,<pass>,<fail>,<zfail>,<wmask>,<cmask>,<2sided> at=<0/1> a2c=<0/1>
//          late=<0/1> sm=<sample mask>
//   census runs mode=<exact|ref_dyn|ref_cull_dyn> draws=<n> runs=<n> mean=<x>
//          hist=1:<n>,2-3:<n>,4-7:<n>,8-15:<n>,16-31:<n>,32+:<n>
//   census eyecull draws=<tested> inside_both=<n> out_left=<n> out_right=<n> out_both=<n>
//          unknown=<n> (skinned=<n> nonfloat=<n> nobuffer=<n> up=<n> nobank=<n> partial=<n>
//          vidx=<n> inconsistent=<n>) behind=<n>
//          wvp_rows_on=<n> wvp_cols_on=<n> of=<n> per_frame_out_left=<x> per_frame_out_right=<x>
//          per_frame_out_both=<x>   (behind: a corner with w <= 0, informational)
//   census eyecull-selfcheck tested=<n> wvp_consistent=<n> wvp_consistent_ratio=<x>
//          centre_front=<n> centre_frustum=<n> centre_frustum_ratio=<x> centre_in_left=<n>
//          centre_in_right=<n> centre_in_either=<n> centre_in_window_ratio=<x>
//          centre_in_either_yflip=<n> out_frustum=<n> behind_all=<n> winL=<x0,y0,x1,y1>
//          winR=<..> win_area_l=<x> win_area_r=<x> right_off=<x>,<y> verdict=<ok|BAD>
//   census wvp-dump n=<1..3> vs=<name> hash=<h16> ps=<name> aabb=(..)-(..) clip=(x,y,z,w)
//          ndc=(x,y,z) view_z=<z> w_check=<ok|bad> in_left=<0/1> in_right=<0/1>
//          old_rows_clip=(..) viewport=.. logical=.. winL=.. winR=.. right_off=.. c0=(..) .. c15=(..)
//          (logged when taken, repeated after the selfcheck line)
//   census d810 handle=<hex> consumers=<rows>
//   census d810 #<i> draws=<n> phase=<p> role=<r> after_lights=<0/1> vs=<name> ps=<name>
//          st=<en>,<func>,<ref>,<cmask>,<wmask>,<pass>,<fail>,<zfail>,<2sided>,<ccw func>,<ccw pass>
//          depth=<en>/<func>/<write> wm=<colour write mask hex>
//   census depthwrite-sampling #<i> draws=<n> phase=<p> ps=<name> tex=<handle> fmt=<xenos fmt>
//          packed_alias=<0/1> depth=<handle>
//   census stencil-nonalways rows=<n> draws=<n> list=<row#>,...
//   census done
// The report is also written to <user folder>/nd_census_<n>.txt (logd may drop
// lines of a burst this size). Pin the draw distance for a census
// (--gta4_dynamic_draw_distance=false): the census costs CPU and the dynamic
// distance would shorten it.

namespace {
uint32_t NdRunBucket(uint32_t length) {
  return length <= 1 ? 0 : length <= 3 ? 1 : length <= 7 ? 2 : length <= 15 ? 3 : length <= 31 ? 4 : 5;
}
// Primitive type, primitive restart and index size of a draw (run / row keys).
struct NdTopology {
  uint32_t prim = 0xFFFFFFFFu;
  uint32_t restart = 0;  // indexed: restart enabled
  uint32_t index32 = 0;  // indexed: 32-bit indices
};
float NdLoadGuestFloat(const uint8_t* bytes) {
  uint32_t word;
  std::memcpy(&word, bytes, sizeof(word));
  return std::bit_cast<float>(__builtin_bswap32(word));
}
}  // namespace

void Gta4NativeGraphicsSystem::NdCensusBeginFrame() {
  NdState& s = *nd_;
  s.run_break = true;
  s.run_target = 0;
  s.d810_handle = 0;
  s.d810_active = false;
  s.seen_lights = false;
  s.windows = false;
#if REX_PLATFORM_ANDROID
  s.windows = quest_stereo::NdEyeClipInfo(s.right_offset, s.left_window, s.right_window);
#endif
  ++(s.windows ? s.census_windowed_frames : s.census_full_frames);
  NdCensusV2Begin();  // R7 v2 census E6-V2 (below)
}

// Every command of the frame (after the diagnostic variant selection), before
// it is recorded: run breaks, the d810 surface and its clears.
void Gta4NativeGraphicsSystem::NdObserveCommand(const NativeCommand& command,
                                                size_t command_index) {
  nd_e9_index_ = command_index;  // R7 v2 E9 (nd_probe.inc): which command NdBeforeDraw sees
  if (nd_light_frame_) NdLightObserveCommand(command, command_index);  // R1 (nd_capture.inc)
  if (nd_af_block_frame_) NdAfBlockObserveCommand(command);  // R7 v2 A-full S8: run breaks
  if (!nd_) return;
  NdState& s = *nd_;
  // The depth handoff (d810) follows the G-buffer: it ends it (NdClassifyDraw).
  if (command.type == CommandType::kDepthSurfaceHandoff && s.gbuf_set_count) s.gbuf_closed = true;
  if (!nd_census_frame_) return;
  switch (command.type) {
    case CommandType::kDepthSurfaceHandoff: {
      s.run_break = true;
      DepthSurfaceHandoffCommand handoff{};
      if (command.bytes.size() < sizeof(handoff)) break;
      std::memcpy(&handoff, command.bytes.data(), sizeof(handoff));
      s.d810_handle = handoff.destination.handle;
      s.d810_last_handle = handoff.destination.handle;
      s.d810_active = s.d810_handle != 0;
      break;
    }
    case CommandType::kClear: {
      s.run_break = true;
      ClearCommand clear{};
      if (command.bytes.size() < sizeof(clear)) break;
      std::memcpy(&clear, command.bytes.data(), sizeof(clear));
      if ((clear.flags & 0x30u) && s.d810_active && command.pipeline_state &&
          command.pipeline_state->depth_stencil.handle == s.d810_handle) {
        s.d810_active = false;
      }
      break;
    }
    case CommandType::kResolve:
    case CommandType::kTextureLock:
    case CommandType::kTemporalUpdate:
      s.run_break = true;
      break;
    default:
      break;
  }
  if (s.run_break) NdCensusV2Break();  // The same breaks (idempotent flush)
  else NdCensusV2Command(command);     // census V3: other commands inside A-full X runs
}

// After a draw command (and the draws merged into it) was recorded.
void Gta4NativeGraphicsSystem::NdObserveDraws(const NativeCommand& command,
                                              const NativeRenderingTarget& target,
                                              size_t command_index, size_t count,
                                              bool recorded) {
  // R1 (nd_capture.inc): commit the light-role draw captured at its bind.
  if (nd_light_frame_) NdLightAfterDraws(command, target, command_index, count, recorded);
  // R7 v2 A-full S8 (nd_af_block.inc): a merged / unrecorded member ends its run.
  if (nd_af_block_frame_) NdAfBlockAfterDraws(command, count, recorded);
  if (!nd_census_frame_ || !nd_) return;
  // Census V3 item 8: the occlusion query open around `command` counts the draws merged into it
  // too (NdCensusV2Draw compares and clears nd_v2_query_ per draw).
  const bool query = nd_v2_query_ == &command;
  for (size_t i = 0; i < count; ++i) {
    const size_t index = command_index + i;
    if (i && index >= current_frame_.size()) break;
    const NativeCommand& draw = i ? Cmd(index) : command;
    if (query) nd_v2_query_ = &draw;
    NdCensusDraw(draw, target, index);
  }
  nd_v2_query_ = nullptr;
}

// BindCommonDrawState, after the draw's constant banks are bound: VS c0..c15
// as the GPU reads them (host floats). Census frames only.
void Gta4NativeGraphicsSystem::NdNoteVsConstants(const NativeCommand& command,
                                                 const uint8_t* bank) {
  nd_vs_bank_valid_ = false;
  if (!bank || !command.pipeline_state) return;
  const NativeShader* vs = command.pipeline_state->vertex_shader_resource;
  // The partial upload writes at least the shader's read range rounded up to
  // 256 bytes: c0..c15 are real when the shader reads c11 (WVP) or more.
  if (!vs || (vs->upload_constant_bytes != UINT32_MAX && vs->upload_constant_bytes < 12 * 16))
    return;
  std::memcpy(nd_vs_bank_.data(), bank, sizeof(float) * nd_vs_bank_.size());
  nd_vs_bank_valid_ = true;
}

void Gta4NativeGraphicsSystem::NdCensusDraw(const NativeCommand& command,
                                            const NativeRenderingTarget& target,
                                            size_t command_index) {
  (void)command_index;
  NdState& s = *nd_;
  const NativePipelineState* state = command.pipeline_state.get();
  if (!state) return;
  const NativeFixedFunctionState& f = command.fixed_function_state;
  const NativeShader* vs = state->vertex_shader_resource;
  const NativeShader* ps = state->pixel_shader_resource;
  const LightPassRole role = command.lighting.role;
  // G-buffer by target (NdClassifyDraw, nd_common.inc). The title's
  // kSceneToGBuffer marker is kept only as evidence (gbuf_phase_draws).
  uint8_t why = kNdGbufWhyNo;
  const bool gbuf = NdClassifyDraw(command, target, &why) == kNdClassGbuf;
  const bool phase_gbuf = command.render_phase == RenderPhase::kSceneToGBuffer;
  s.gbuf_phase_draws += phase_gbuf;
  s.gbuf_phase_overlap += phase_gbuf && gbuf;
  s.gbuf_lighting += why == kNdGbufWhyLighting;
  s.gbuf_after_close += why == kNdGbufWhyClosed;
  s.gbuf_foreign += why == kNdGbufWhyForeign;
  if (command.render_phase == RenderPhase::kLightsToScreen ||
      role == LightPassRole::kGlobalContribution || role == LightPassRole::kLocalContribution ||
      role == LightPassRole::kLocalStencilSetup) {
    s.seen_lights = true;
  }
  const auto name = [](const NativeShader* shader) {
    return shader ? std::string(NdShortName(shader->filename)) : std::string("-");
  };

  // d810 consumers.
  if (s.d810_active && target.depth_stencil_attachment_active && target.depth_surface &&
      target.depth_surface->descriptor.handle == s.d810_handle) {
    uint64_t key = NdMix(0xD810, vs ? vs->hash : 0);
    key = NdMix(key, ps ? ps->hash : 0);
    key = NdMix(key, uint64_t(command.render_phase) << 32 | uint32_t(role));
    key = NdMix(key, s.seen_lights);
    for (uint32_t v : {f.stencil_enable, f.stencil_function, f.stencil_reference, f.stencil_mask,
                       f.stencil_write_mask, f.stencil_pass, f.stencil_fail, f.stencil_depth_fail,
                       f.two_sided_stencil, f.ccw_stencil_function, f.ccw_stencil_pass,
                       f.depth_enable, f.depth_function, f.depth_write_enable, f.color_write_mask})
      key = NdMix(key, v);
    auto [it, inserted] = s.d810_index.try_emplace(key, uint32_t(s.d810_rows.size()));
    if (inserted && s.d810_rows.size() < 512) {
      NdState::ConsumerRow row;
      row.key = key;
      row.phase = uint32_t(command.render_phase);
      row.role = uint32_t(role);
      row.after_lights = s.seen_lights;
      row.vs = name(vs);
      row.ps = name(ps);
      row.st_enable = f.stencil_enable;
      row.st_func = f.stencil_function;
      row.st_ref = f.stencil_reference;
      row.st_mask = f.stencil_mask;
      row.st_wmask = f.stencil_write_mask;
      row.st_pass = f.stencil_pass;
      row.st_fail = f.stencil_fail;
      row.st_zfail = f.stencil_depth_fail;
      row.st_two_sided = f.two_sided_stencil;
      row.ccw_func = f.ccw_stencil_function;
      row.ccw_pass = f.ccw_stencil_pass;
      row.depth_enable = f.depth_enable;
      row.depth_func = f.depth_function;
      row.depth_write = f.depth_write_enable;
      row.color_write_mask = f.color_write_mask;
      s.d810_rows.push_back(std::move(row));
    }
    if (it->second < s.d810_rows.size()) ++s.d810_rows[it->second].draws;
  }

  // Depth writes while sampling a depth copy (805 / 822) or the packed alias (806).
  if (f.depth_enable && f.depth_write_enable && target.depth_stencil_attachment_active &&
      target.depth_surface) {
    for (uint32_t stage = 0; stage < kTextureStageCount; ++stage) {
      if (!(command.used_texture_mask & (1u << stage))) continue;
      const auto& texture = command.textures[stage];
      if (!texture) continue;
      const bool packed = texture->packed_depth_source != nullptr ||
                          texture->origin == NativeTextureOrigin::kPackedDepthAlias;
      const bool depth_copy = texture->gpu_produced &&
                              (texture->info.format == xenos::TextureFormat::k_24_8 ||
                               texture->info.format == xenos::TextureFormat::k_24_8_FLOAT);
      if (!packed && !depth_copy) continue;
      uint64_t key = NdMix(0x805, ps ? ps->hash : 0);
      key = NdMix(key, uint64_t(command.render_phase));
      key = NdMix(key, uint64_t(texture->handle) << 32 | target.depth_surface->descriptor.handle);
      auto [it, inserted] = s.sample_index.try_emplace(key, uint32_t(s.sample_rows.size()));
      if (inserted && s.sample_rows.size() < 256) {
        NdState::SampleRow row;
        row.key = key;
        row.phase = uint32_t(command.render_phase);
        row.texture = texture->handle;
        row.texture_format = uint32_t(texture->info.format);
        row.depth = target.depth_surface->descriptor.handle;
        row.packed_alias = packed;
        row.ps = name(ps);
        s.sample_rows.push_back(std::move(row));
      }
      if (it->second < s.sample_rows.size()) ++s.sample_rows[it->second].draws;
    }
  }

  if (!gbuf) {
    s.run_break = true;
    NdCensusV2Break();
    return;
  }
  ++s.gbuf_draws;
  ++s.frame_gbuf_draws;
  // By the draw's own (normalized) writes: a draw borrowing the open G-buffer
  // scope (BorrowNativeSupersetAttachments) carries the scope's full attachment
  // mask, so the attachment mask would hide its partial writes.
  {
    uint32_t written = 0;
    for (uint32_t index = 0; index < 3; ++index)
      written += ((target.color_write_mask >> (index * 4u)) & 0xFu) != 0;
    s.gbuf_depth_only += written == 0;
    s.gbuf_subset += written != 0 && written != 3;
  }

  // Pipeline row.
  uint64_t base = NdMix(0x4E44, vs ? vs->hash : 0);
  base = NdMix(base, ps ? ps->hash : 0);
  if (state->vertex_declaration_resource) base = NdMix(base, state->vertex_declaration_resource->content_hash);
  for (const auto& stream : state->vertex_streams) base = NdMix(base, stream.stride);
  for (uint32_t index = 0; index < kRenderTargetCount; ++index)
    base = NdMix(base, (target.color_attachment_mask & (1u << index)) ? uint64_t(target.color_formats[index]) : 0);
  base = NdMix(base, target.depth_stencil_attachment_active ? uint64_t(target.depth_format) : 0);
  for (uint32_t v : {f.blend_enable, f.blend_controls[0], f.blend_controls[1], f.blend_controls[2],
                     f.blend_controls[3], f.source_blend, f.destination_blend, f.blend_operation,
                     f.source_blend_alpha, f.destination_blend_alpha, f.blend_operation_alpha,
                     f.color_write_mask, f.depth_enable, f.depth_function, f.depth_write_enable,
                     f.depth_clamp_enable, uint32_t(f.depth_bias_enable), f.polygon_mode,
                     f.stencil_enable, f.two_sided_stencil, f.stencil_fail, f.stencil_depth_fail,
                     f.stencil_pass, f.stencil_function, f.stencil_mask, f.stencil_write_mask,
                     f.ccw_stencil_fail, f.ccw_stencil_depth_fail, f.ccw_stencil_pass,
                     f.ccw_stencil_function, f.back_stencil_mask, f.back_stencil_write_mask,
                     f.alpha_test_enable, f.alpha_function, f.alpha_to_mask_enable, f.alpha_to_mask,
                     f.sample_mask})
    base = NdMix(base, v);
  // Primitive type, primitive restart and index size of this draw.
  const NdTopology topology = [&command] {
    NdTopology t;
    switch (command.type) {
      case CommandType::kDrawIndexedPrimitive: {
        DrawIndexedPrimitiveCommand draw{};
        if (command.bytes.size() < sizeof(draw)) break;
        std::memcpy(&draw, command.bytes.data(), sizeof(draw));
        t.prim = draw.primitive_type;
        t.restart = draw.primitive_restart_enabled ? 1u : 0u;
        t.index32 = command.index_buffer && (command.index_buffer->flags & kIndex32Flag) ? 1u : 0u;
        break;
      }
      case CommandType::kDrawPrimitive: {
        DrawPrimitiveCommand draw{};
        if (command.bytes.size() < sizeof(draw)) break;
        std::memcpy(&draw, command.bytes.data(), sizeof(draw));
        t.prim = draw.primitive_type;
        break;
      }
      case CommandType::kDrawPrimitiveUp: {
        DrawPrimitiveUpCommand draw{};
        if (command.bytes.size() < sizeof(draw)) break;
        std::memcpy(&draw, command.bytes.data(), sizeof(draw));
        t.prim = draw.primitive_type;
        break;
      }
      default:
        break;
    }
    return t;
  }();
  base = NdMix(base, topology.prim);
  const uint64_t key_nocull = base;
  const uint64_t key = NdMix(base, f.cull_mode);
  auto [row_it, row_inserted] = s.row_index.try_emplace(key, uint32_t(s.rows.size()));
  if (row_inserted) {
    quest_nd::NdGbufPipelineRow row;
    row.key = key;
    row.identity = command.quest_pipeline_identity;
    row.memo_sig = command.pipeline_memo_signature;
    row.vs_hash = vs ? vs->hash : 0;
    row.ps_hash = ps ? ps->hash : 0;
    row.blend[0] = (NativeBlendEnableMask(f.blend_controls, 0xFu) & 0xFFu) |
                   (f.source_blend & 0xFFu) << 8 | (f.destination_blend & 0xFFu) << 16 |
                   (f.blend_operation & 0xFFu) << 24;
    row.blend[1] = (f.source_blend_alpha & 0xFFu) | (f.destination_blend_alpha & 0xFFu) << 8 |
                   (f.blend_operation_alpha & 0xFFu) << 16;
    row.blend[2] = f.blend_controls[0];
    for (uint32_t index = 0; index < 3; ++index)
      row.write_mask[index] = uint8_t(NativeColorWriteMaskForTarget(f.color_write_mask, index));
    row.depth_enable = uint8_t(f.depth_enable);
    row.depth_func = uint8_t(f.depth_function);
    row.depth_write = uint8_t(f.depth_write_enable);
    row.cull = uint8_t(f.cull_mode);
    row.st_enable = uint8_t(f.stencil_enable);
    row.st_func = uint8_t(f.stencil_function);
    row.st_pass = uint8_t(f.stencil_pass);
    row.st_fail = uint8_t(f.stencil_fail);
    row.st_zfail = uint8_t(f.stencil_depth_fail);
    row.st_write_mask = uint8_t(f.stencil_write_mask);
    row.st_cmp_mask = uint8_t(f.stencil_mask);
    row.st_two_sided = uint8_t(f.two_sided_stencil);
    const bool alpha_test = IsAlphaTestRequested(f.alpha_test_enable, f.alpha_function);
    row.alpha_test = alpha_test;
    row.a2c = uint8_t(f.alpha_to_mask_enable != 0);
    // The pipeline takes the late (coverage) module when coverage is requested
    // and the shader has one (GetOrCreateDrawPipeline); it writes SampleMask.
    const bool late = IsNativeFragmentCoverageRequested(alpha_test, f.alpha_to_mask) && ps &&
                      ps->late_module != VK_NULL_HANDLE;
    row.late_module = late;
    row.writes_sample_mask = late;
    row.sample_mask = f.sample_mask;
    row.prim = topology.prim;
    s.rows.push_back(row);
    s.row_names.emplace_back(name(vs), name(ps));
  }
  quest_nd::NdGbufPipelineRow& row = s.rows[row_it->second];
  ++row.draws;
  if (row.last_frame != s.census_frames) {
    row.last_frame = s.census_frames;
    ++row.frames;
  }
  const uint32_t ref = (f.stencil_reference & 0xFFu) | (f.back_stencil_reference & 0xFFu) << 8;
  if (row.last_ref != ref) {
    if (row.last_ref != UINT32_MAX && row.ref_changes < 0xFFFFFFFFu) ++row.ref_changes;
    row.last_ref = ref;
  }
  if (const uint32_t r8 = f.stencil_reference & 0xFFu; !((row.ref_seen[r8 >> 6] >> (r8 & 63)) & 1u)) {
    row.ref_seen[r8 >> 6] |= 1ull << (r8 & 63);
    ++row.ref_values;
  }

  // Runs.
  uint64_t target_id = NdMix(0x7A, NativeVulkanHandleIdentity(target.depth_view));
  for (uint32_t index = 0; index < kRenderTargetCount; ++index)
    target_id = NdMix(target_id, (target.color_attachment_mask & (1u << index))
                                     ? NativeVulkanHandleIdentity(target.color_views[index])
                                     : 0);
  const auto flush = [&s](uint32_t mode) {
    NdState::RunTracker& run = s.run[mode];
    if (!run.active) return;
    (mode == 0 ? s.runs.runs_exact : mode == 1 ? s.runs.runs_ref_dyn : s.runs.runs_ref_cull_dyn) += 1;
    ++s.runs.len_hist[mode][NdRunBucket(run.length)];
    run.active = false;
  };
  if (s.run_break || target_id != s.run_target) {
    for (uint32_t mode = 0; mode < 3; ++mode) flush(mode);
    s.run_break = false;
    s.run_target = target_id;
  }
  // key already carries the primitive type; restart and index size join here.
  const uint64_t merge = uint64_t(topology.restart) | uint64_t(topology.index32) << 1;
  const uint64_t keys[3] = {NdMix(NdMix(key, ref), merge), NdMix(key, merge),
                            NdMix(key_nocull, merge)};
  for (uint32_t mode = 0; mode < 3; ++mode) {
    NdState::RunTracker& run = s.run[mode];
    if (run.active && run.key == keys[mode]) {
      ++run.length;
    } else {
      flush(mode);
      run.active = true;
      run.key = keys[mode];
      run.length = 1;
    }
  }
  ++s.runs.draws;

  // NdCensusEyeCull leaves the draw's eye_vis and 384^2 bins for the V2 census.
  nd_v2_eye_vis_ = 3;
  nd_v2_bins_valid_ = false;
  NdCensusEyeCull(command, target);
  NdCensusV2Draw(command, target);
}

#ifndef OCC_BOUNDS_MUTANT
#define OCC_BOUNDS_MUTANT 0  // host tests only (quest/occ/tests/occ_bounds_tests.cpp): 1..3 break the restart rule
#endif
uint32_t Gta4NativeGraphicsSystem::NdCensusBounds(const NativeCommand& command, float mn[3],
                                                  float mx[3], bool* nonfinite) {
  // (*nonfinite, when asked, says a non-finite POSITION was skipped; the other callers pass nothing and see exactly
  // the old result)
  if (nonfinite) *nonfinite = false;
  if (command.type == CommandType::kDrawPrimitiveUp) return 4;
  const NativePipelineState* state = command.pipeline_state.get();
  // A vertex shader that reads gl_VertexIndex / gl_InstanceIndex may not fetch
  // its position through the draw's indices (instancing by index math): the
  // AABB of the indexed vertices is not what it draws.
  if (state && state->vertex_shader_resource && state->vertex_shader_resource->uses_vertex_index)
    return 6;
  const NativeVertexDeclaration* declaration =
      state ? state->vertex_declaration_resource.get() : nullptr;
  if (!declaration) return 3;
  const VertexElement* position = nullptr;
  for (const VertexElement& element : declaration->elements) {
    if (element.usage == 1 || element.usage == 2) return 1;  // BLENDWEIGHT / BLENDINDICES
    if (element.usage == 0 && element.usage_index == 0 && !position) position = &element;
  }
  if (!position) return 3;
  if (position->type != 0x2A23B9 && position->type != 0x1A23A6) return 2;  // FLOAT3 / FLOAT4 only
  const uint32_t stream = position->stream;
  if (stream >= kVertexStreamCount) return 3;
  const auto& stream_state = state->vertex_streams[stream];
  const auto& buffer = command.vertex_buffers[stream];
  if (!buffer || !stream_state.stride) return 3;
  const bool indexed = command.type == CommandType::kDrawIndexedPrimitive;
  DrawIndexedPrimitiveCommand indexed_draw{};
  DrawPrimitiveCommand draw{};
  if (indexed) {
    if (!command.index_buffer || command.bytes.size() < sizeof(indexed_draw)) return 3;
    std::memcpy(&indexed_draw, command.bytes.data(), sizeof(indexed_draw));
  } else {
    if (command.bytes.size() < sizeof(draw)) return 3;
    std::memcpy(&draw, command.bytes.data(), sizeof(draw));
  }
  // Primitive restart as the host applies it (graphics_system.cpp RecordIndexedPrimitive guest_restart_enabled ==
  // quest_nd::C1RestartEffective): only strips / fans restart (a 16-bit draw only with a restart index <= 0xFFFF), and a
  // 32-bit index is compared after the 24-bit mask (CopyGuestIndicesToHost / the strip restart rewrite). The old scanner
  // skipped the restart value on every primitive type and compared the unmasked 32-bit word, so a list's real vertex
  // could leave the box (repro_occ_restart.py; host test quest/occ/tests/occ_bounds_tests.cpp).
  const bool restart_eff =
      indexed && ::quest_nd::C1RestartEffective(indexed_draw.primitive_restart_enabled != 0, indexed_draw.primitive_type,
                                                (command.index_buffer->flags & kIndex32Flag) != 0,
                                                indexed_draw.primitive_restart_index);
  uint64_t key = NdMix(0xB0, uint64_t(buffer->handle) << 32 | stream);
  key = NdMix(key, buffer->generation);
  key = NdMix(key, uint64_t(stream_state.offset) << 32 | stream_state.stride);
  key = NdMix(key, uint64_t(position->offset) << 32 | position->type);
  if (indexed) {
    key = NdMix(key, uint64_t(command.index_buffer->handle) << 1 |
                         ((command.index_buffer->flags & kIndex32Flag) ? 1u : 0u));
    key = NdMix(key, command.index_buffer->generation);
    key = NdMix(key, uint64_t(indexed_draw.start_index) << 32 | indexed_draw.index_count);
    // (the restart the host really applies is the key's restart word; a triangle list with the guest flag set draws
    // its restart-valued index as a vertex, so its box is not the strip's)
#if OCC_BOUNDS_MUTANT == 3
    key = NdMix(key, uint64_t(uint32_t(indexed_draw.base_vertex)) << 32 |  // MUTANT 3: the key keeps the guest flag
                         (indexed_draw.primitive_restart_enabled ? indexed_draw.primitive_restart_index : 0xFFFFFFFFu));
#else
    key = NdMix(key, uint64_t(uint32_t(indexed_draw.base_vertex)) << 32 |
                         (restart_eff ? indexed_draw.primitive_restart_index : 0xFFFFFFFFu));
#endif
  } else {
    key = NdMix(key, uint64_t(draw.start_vertex) << 32 | draw.vertex_count);
  }
  NdState& s = *nd_;
  if (auto cached = s.bounds.find(key); cached != s.bounds.end()) {
    if (cached->second.unknown) return cached->second.partial ? 5 : 3;
    std::memcpy(mn, cached->second.mn, sizeof(cached->second.mn));
    std::memcpy(mx, cached->second.mx, sizeof(cached->second.mx));
    if (nonfinite) *nonfinite = cached->second.nonfinite;
    return 0;
  }
  if (s.bounds.size() > 200000) s.bounds.clear();
  quest_nd::NdDrawBounds bounds;
  for (int a = 0; a < 3; ++a) {
    bounds.mn[a] = std::numeric_limits<float>::max();
    bounds.mx[a] = -std::numeric_limits<float>::max();
  }
  const std::vector<uint8_t>& payload = buffer->payload;
  uint64_t vertices = 0;
  // A vertex or index the scan cannot read (out of the buffer, past the scan
  // cap) makes the AABB partial: a partial box can lie outside a window the
  // draw reaches, so the draw is unknown, never "outside". Non-finite positions
  // are skipped (the GPU drops their primitives).
  bool partial = false;
  const auto add = [&](int64_t vertex) {
    if (vertex < 0) {
      partial = true;
      return;
    }
    const uint64_t offset =
        uint64_t(stream_state.offset) + uint64_t(vertex) * stream_state.stride + position->offset;
    if (offset + 12 > payload.size()) {
      partial = true;
      return;
    }
    float p[3];
    for (int a = 0; a < 3; ++a) {
      p[a] = NdLoadGuestFloat(payload.data() + offset + a * 4);
      if (!std::isfinite(p[a])) {
        bounds.nonfinite = true;  // (reported to a caller that asks; the box stays the old one)
        return;
      }
    }
    for (int a = 0; a < 3; ++a) {
      bounds.mn[a] = std::min(bounds.mn[a], p[a]);
      bounds.mx[a] = std::max(bounds.mx[a], p[a]);
    }
    ++vertices;
  };
  constexpr uint64_t kMaximumScan = 1u << 20;
  if (indexed) {
    const auto& indices = command.index_buffer->payload;
    const bool index32 = (command.index_buffer->flags & kIndex32Flag) != 0;
    const uint64_t element = index32 ? 4 : 2;
    const uint64_t first = indexed_draw.start_index;
    const uint64_t count = std::min<uint64_t>(indexed_draw.index_count, kMaximumScan);
    partial |= count < indexed_draw.index_count;
    for (uint64_t i = first; i < first + count; ++i) {
      if ((i + 1) * element > indices.size()) {
        partial = true;
        break;
      }
      uint32_t index;
      if (index32) {
        uint32_t word;
        std::memcpy(&word, indices.data() + i * 4, sizeof(word));
#if OCC_BOUNDS_MUTANT == 2
        index = __builtin_bswap32(word);  // MUTANT 2: the restart compare on the unmasked 32-bit word
        if (restart_eff && index == indexed_draw.primitive_restart_index) continue;
        index &= xenos::kVertexIndexMask;
#else
        index = __builtin_bswap32(word) & xenos::kVertexIndexMask;
        if (restart_eff && index == indexed_draw.primitive_restart_index) continue;
#endif
      } else {
        uint16_t half;
        std::memcpy(&half, indices.data() + i * 2, sizeof(half));
        index = __builtin_bswap16(half);
#if OCC_BOUNDS_MUTANT == 1
        if (indexed_draw.primitive_restart_enabled && index == indexed_draw.primitive_restart_index)
          continue;  // MUTANT 1: the guest flag on every primitive type (the old rule)
#else
        if (restart_eff && index == indexed_draw.primitive_restart_index) continue;
#endif
      }
      add(int64_t(indexed_draw.base_vertex) + int64_t(index));
    }
  } else {
    const uint64_t count = std::min<uint64_t>(draw.vertex_count, kMaximumScan);
    partial |= count < draw.vertex_count;
    for (uint64_t v = 0; v < count; ++v) add(int64_t(draw.start_vertex) + int64_t(v));
  }
  bounds.partial = partial && vertices != 0;
  bounds.unknown = vertices == 0 || partial;
  s.bounds.emplace(key, bounds);
  if (bounds.unknown) return bounds.partial ? 5 : 3;
  std::memcpy(mn, bounds.mn, sizeof(bounds.mn));
  std::memcpy(mx, bounds.mx, sizeof(bounds.mx));
  if (nonfinite) *nonfinite = bounds.nonfinite;
  return 0;
}

void Gta4NativeGraphicsSystem::NdCensusEyeCull(const NativeCommand& command,
                                               const NativeRenderingTarget& target) {
  NdState& s = *nd_;
  if (!s.windows) return;  // whole-eye frame (or stereo off): nothing to cull
  float mn[3], mx[3];
  const uint32_t status = NdCensusBounds(command, mn, mx);
  if (status) {
    ++s.eye.unknown;
    switch (status) {
      case 1: ++s.eye_skinned; break;
      case 2: ++s.eye_nonfloat; break;
      case 4: ++s.eye_up; break;
      case 5: ++s.eye_partial; break;
      case 6: ++s.eye_vidx; break;
      default: ++s.eye_no_buffer; break;
    }
    return;
  }
  if (!nd_vs_bank_valid_) {
    ++s.eye.unknown;
    ++s.eye_no_bank;
    return;
  }
  const float* c = nd_vs_bank_.data();  // c[register * 4 + component]
  // RAGE is row-vector (rage_common: gWorld c0..c3, gWorldView c4..c7,
  // gWorldViewProj c8..c11, gViewInverse c12..c15, one matrix ROW per
  // register; quest/stereo: "RAGE is row-vector (clip = view * P)", camera
  // position c15, right vector c12). clip = (p, 1) * WVP:
  //   clip_j = p.x c8.j + p.y c9.j + p.z c10.j + c11.j.
  // Not clip_j = dot(c[8 + j], (p, 1)) (the column reading): that makes x / y
  // WVP's 4th column and w garbage.
  const auto clip = [c](const float p[3], float out[4]) {
    for (int j = 0; j < 4; ++j)
      out[j] = c[8 * 4 + j] * p[0] + c[9 * 4 + j] * p[1] + c[10 * 4 + j] * p[2] + c[11 * 4 + j];
  };
  // The old (wrong) reading, kept for wvp_rows_on.
  const auto clip_rows = [c](const float p[3], float out[4]) {
    for (int j = 0; j < 4; ++j) {
      const float* r = c + (8 + j) * 4;
      out[j] = r[0] * p[0] + r[1] * p[1] + r[2] * p[2] + r[3];
    }
  };
  // View-space z through WorldView (c4..c7): the view looks down -z, so a
  // perspective WVP has clip.w == -view.z (checks the register layout and the
  // row-vector reading at once).
  const auto view_z = [c](const float p[3]) {
    return c[4 * 4 + 2] * p[0] + c[5 * 4 + 2] * p[1] + c[6 * 4 + 2] * p[2] + c[7 * 4 + 2];
  };
  const auto on_screen = [](const float q[4]) {
    if (!(q[3] > 1e-5f)) return false;
    const float x = q[0] / q[3], y = q[1] / q[3], z = q[2] / q[3];
    return std::fabs(x) <= 1.5f && std::fabs(y) <= 1.5f && z >= -0.1f && z <= 1.1f;
  };

  const NativeFixedFunctionState& f = command.fixed_function_state;
  const float logical_w = float(target.logical_width ? target.logical_width : target.width);
  const float logical_h = float(target.logical_height ? target.logical_height : target.height);
  float vx = std::bit_cast<float>(f.viewport_bits[0]);
  float vy = std::bit_cast<float>(f.viewport_bits[1]);
  float vw = std::bit_cast<float>(f.viewport_bits[2]);
  float vh = std::bit_cast<float>(f.viewport_bits[3]);
  if (!(vw > 0.0f) || !(vh > 0.0f) || !(logical_w > 0.0f) || !(logical_h > 0.0f)) {
    vx = vy = 0.0f;
    vw = logical_w;
    vh = logical_h;
  }
  // A window (normalized x0, y0, x1, y1 of the eye image, top-left origin) as
  // NDC bounds of this viewport: x = 2 (u W - vx) / vw - 1, y = 1 - 2 (v H - vy) / vh.
  struct NdcRect {
    float x0, x1, y0, y1;
  };
  const auto ndc_rect = [&](const float* window) {
    NdcRect r;
    r.x0 = 2.0f * (window[0] * logical_w - vx) / vw - 1.0f;
    r.x1 = 2.0f * (window[2] * logical_w - vx) / vw - 1.0f;
    r.y0 = 1.0f - 2.0f * (window[3] * logical_h - vy) / vh;  // bottom edge
    r.y1 = 1.0f - 2.0f * (window[1] * logical_h - vy) / vh;  // top edge
    return r;
  };
  static constexpr float kFull[4] = {0.0f, 0.0f, 1.0f, 1.0f};
  // The eye scope's renderArea / scissor is the window rounded outward to whole
  // target pixels (quest_stereo EyeWindowRect), and the guest VS adds the
  // half-pixel offset (XenosRecomp: oPos.xy += g_HalfPixelOffset * w): widen
  // each window by 2 pixels (of the larger of logical / physical pixel) per
  // edge so a draw touching the window edge is never counted outside.
  const NdcRect win[2] = {ndc_rect(s.left_window), ndc_rect(s.right_window)};
  NdcRect padded[2] = {win[0], win[1]};
  {
    const float px_x = std::max(1.0f, target.width ? logical_w / float(target.width) : 1.0f);
    const float px_y = std::max(1.0f, target.height ? logical_h / float(target.height) : 1.0f);
    const float pad_x = 2.0f * 2.0f * px_x / vw, pad_y = 2.0f * 2.0f * px_y / vh;
    for (NdcRect& r : padded) {
      r.x0 -= pad_x;
      r.x1 += pad_x;
      r.y0 -= pad_y;
      r.y1 += pad_y;
    }
  }
  const NdcRect full = ndc_rect(kFull);
  // Right eye: gl_Position.xy += right_offset.xy after the guest transform, on
  // the HOST position: XenosRecomp compiles vertex shaders with -fvk-invert-y
  // (host y = -guest y) and the stereo patch rewrites the stores to
  // gl_Position after that negation. In guest clip space (y up, as here) the
  // right eye is therefore (x + o.x, y - o.y). o.y = -ipd * P[0][1] is 0 for
  // RAGE's projection; the sign only matters if that ever changes.
  const float off[2][2] = {{0.0f, 0.0f}, {s.right_offset[0], -s.right_offset[1]}};

  // Centre self-check.
  const float centre[3] = {(mn[0] + mx[0]) * 0.5f, (mn[1] + mx[1]) * 0.5f, (mn[2] + mx[2]) * 0.5f};
  float cc[4], cr[4];
  clip(centre, cc);
  clip_rows(centre, cr);
  const float vz = view_z(centre);
  ++s.wvp_checked;
  s.wvp_rows_on += on_screen(cr);
  s.wvp_cols_on += on_screen(cc);
  const bool consistent = std::fabs(cc[3] + vz) <= 1e-3f * std::max(1.0f, std::fabs(cc[3]));
  s.wvp_consistent += consistent;
  const auto centre_in = [&cc, &off](const NdcRect& r, int eye, bool yflip) {
    if (!(cc[3] > 1e-5f)) return false;
    const float x = (cc[0] + off[eye][0]) / cc[3];
    float y = (cc[1] + off[eye][1]) / cc[3];
    if (yflip) y = -y;
    return x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1;
  };
  if (cc[3] > 1e-5f) ++s.centre_front;
  s.centre_frustum += centre_in(full, 0, false);
  const bool in_l = centre_in(win[0], 0, false), in_r = centre_in(win[1], 1, false);
  s.centre_in_left += in_l;
  s.centre_in_right += in_r;
  s.centre_in_either += in_l || in_r;
  s.centre_in_either_yflip += centre_in(win[0], 0, true) || centre_in(win[1], 1, true);

  // One dump per G-buffer vertex shader (the first 3 distinct of each census):
  // the bank and the AABB centre through the reading used; logged now and
  // repeated in the report (and its file).
  const NativeShader* vs =
      command.pipeline_state ? command.pipeline_state->vertex_shader_resource : nullptr;
  const auto dumped_end = s.wvp_dumped_vs.begin() + s.wvp_dumps;
  if (vs && s.wvp_dumps < s.wvp_dumped_vs.size() &&
      std::find(s.wvp_dumped_vs.begin(), dumped_end, vs->hash) == dumped_end) {
    s.wvp_dumped_vs[s.wvp_dumps++] = vs->hash;
    std::string bank;
    for (int r = 0; r < 16; ++r)
      bank += fmt::format(" c{}=({:.4g},{:.4g},{:.4g},{:.4g})", r, c[r * 4], c[r * 4 + 1],
                          c[r * 4 + 2], c[r * 4 + 3]);
    const float w = std::fabs(cc[3]) > 1e-12f ? cc[3] : 1e-12f;
    std::string line = fmt::format(
        "census wvp-dump n={} vs={} hash={:016X} ps={} "
        "aabb=({:.4g},{:.4g},{:.4g})-({:.4g},{:.4g},{:.4g}) clip=({:.4g},{:.4g},{:.4g},{:.4g}) "
        "ndc=({:.4g},{:.4g},{:.4g}) view_z={:.4g} w_check={} in_left={} in_right={} "
        "old_rows_clip=({:.4g},{:.4g},{:.4g},{:.4g}) viewport={:.1f},{:.1f},{:.1f}x{:.1f} "
        "logical={}x{} winL={:.3f},{:.3f},{:.3f},{:.3f} winR={:.3f},{:.3f},{:.3f},{:.3f} "
        "right_off={:.4g},{:.4g}{}",
        s.wvp_dumps, NdShortName(vs->filename), vs->hash,
        command.pipeline_state->pixel_shader_resource
            ? NdShortName(command.pipeline_state->pixel_shader_resource->filename)
            : std::string_view("-"),
        mn[0], mn[1], mn[2], mx[0], mx[1], mx[2], cc[0], cc[1], cc[2], cc[3], cc[0] / w,
        cc[1] / w, cc[2] / w, vz, consistent ? "ok" : "bad", int(in_l), int(in_r), cr[0], cr[1],
        cr[2], cr[3], vx, vy, vw, vh, logical_w, logical_h, s.left_window[0], s.left_window[1],
        s.left_window[2], s.left_window[3], s.right_window[0], s.right_window[1],
        s.right_window[2], s.right_window[3], s.right_offset[0], s.right_offset[1], bank);
    NdLog(line);
    s.wvp_lines.push_back(std::move(line));
  }
  // Only a bank whose c8..c11 is the perspective WVP of its c4..c7 (clip.w ==
  // -view.z) is trusted to place the draw: anything else is unknown, never
  // "outside".
  if (!consistent) {
    ++s.eye.unknown;
    ++s.eye_inconsistent;
    return;
  }

  // The AABB against each eye's window in homogeneous clip space: outside when
  // all 8 corners are on the outer side of one window edge (x < x0 w, x > x1 w,
  // y < y0 w, y > y1 w, with the eye's clip offset added to x / y) or all are
  // behind the camera (w <= 0). Each edge is a plane in object space, so the
  // test is conservative for corners on either side of the camera plane: a box
  // crossing it is tested like any other (no "behind -> inside" shortcut).
  float corners[8][4];
  bool any_behind = false, all_behind = true;
  for (int i = 0; i < 8; ++i) {
    const float p[3] = {(i & 1) ? mx[0] : mn[0], (i & 2) ? mx[1] : mn[1], (i & 4) ? mx[2] : mn[2]};
    clip(p, corners[i]);
    const bool behind = !(corners[i][3] > 0.0f);
    any_behind |= behind;
    all_behind &= behind;
  }
  const auto outside = [&corners, &off, all_behind](const NdcRect& r, int eye) {
    if (all_behind) return true;
    bool left = true, right = true, bottom = true, top = true;
    for (int i = 0; i < 8; ++i) {
      const float x = corners[i][0] + off[eye][0], y = corners[i][1] + off[eye][1];
      const float w = corners[i][3];
      left &= x < r.x0 * w;
      right &= x > r.x1 * w;
      bottom &= y < r.y0 * w;
      top &= y > r.y1 * w;
    }
    return left || right || bottom || top;
  };
  const bool out_l = outside(padded[0], 0), out_r = outside(padded[1], 1);
  // R7 v2 census E6-V2 (NdCensusV2Draw): the eye visibility in the NdCmd encoding and the
  // 384x384 bins of each eye's render area (the eye window rounded outward to target
  // pixels, stereo_tape EyeWindowRect; the bin grid starts at its corner, as the GPU bins
  // the window-sized render area) the draw's AABB covers. A box with a corner behind the
  // camera covers the whole window; an eye that culls it covers none.
  nd_v2_eye_vis_ = uint8_t((out_l ? 0u : 1u) | (out_r ? 0u : 2u));
  if (target.width >= 32 && target.height >= 32) {
    const float* eye_windows[2] = {s.left_window, s.right_window};
    for (int eye = 0; eye < 2; ++eye) {
      const float* w = eye_windows[eye];
      const int32_t wx0 = std::max(int32_t(std::floor(w[0] * float(target.width))), 0);
      const int32_t wy0 = std::max(int32_t(std::floor(w[1] * float(target.height))), 0);
      const int32_t wx1 = std::min(int32_t(std::ceil(w[2] * float(target.width))), int32_t(target.width));
      const int32_t wy1 = std::min(int32_t(std::ceil(w[3] * float(target.height))), int32_t(target.height));
      uint64_t bins = 0;
      if (wx1 > wx0 && wy1 > wy0 && !(eye ? out_r : out_l)) {
        int32_t px0 = wx0, py0 = wy0, px1 = wx1, py1 = wy1;
        if (!any_behind) {
          float nx0 = 1e30f, nx1 = -1e30f, ny0 = 1e30f, ny1 = -1e30f;
          for (int i = 0; i < 8; ++i) {
            const float x = (corners[i][0] + off[eye][0]) / corners[i][3];
            const float y = (corners[i][1] + off[eye][1]) / corners[i][3];
            nx0 = std::min(nx0, x);
            nx1 = std::max(nx1, x);
            ny0 = std::min(ny0, y);
            ny1 = std::max(ny1, y);
          }
          // NDC -> normalized (top-left origin) through the viewport, as ndc_rect inverts it.
          const auto to_px = [&](float ndc, bool horizontal) {
            const float u = horizontal ? (vx + (ndc + 1.0f) * vw * 0.5f) / logical_w
                                       : (vy + (1.0f - ndc) * vh * 0.5f) / logical_h;
            const float v = u * float(horizontal ? target.width : target.height);
            return std::isfinite(v) ? std::clamp(v, -1.0e6f, 1.0e6f) : 0.0f;
          };
          px0 = std::max(px0, int32_t(std::floor(to_px(nx0, true))));
          px1 = std::min(px1, int32_t(std::ceil(to_px(nx1, true))));
          py0 = std::max(py0, int32_t(std::floor(to_px(ny1, false))));  // top edge: largest y
          py1 = std::min(py1, int32_t(std::ceil(to_px(ny0, false))));
        }
        if (px1 > px0 && py1 > py0) {
          const int32_t bx0 = (px0 - wx0) / 384, bx1 = std::min((px1 - 1 - wx0) / 384, 7);
          const int32_t by0 = (py0 - wy0) / 384, by1 = std::min((py1 - 1 - wy0) / 384, 7);
          for (int32_t by = by0; by <= by1; ++by)
            for (int32_t bx = bx0; bx <= bx1; ++bx) bins |= 1ull << (by * 8 + bx);
        }
      }
      nd_v2_bins_[eye] = bins;
    }
    nd_v2_bins_valid_ = true;
  }
  s.eye.behind += any_behind;
  if (out_l && out_r) {
    ++s.eye.out_both;
    s.eye_behind_all += all_behind;
    s.eye_out_frustum += outside(full, 0) && outside(full, 1);
  } else if (out_l) {
    ++s.eye.out_left;
  } else if (out_r) {
    ++s.eye.out_right;
  } else {
    ++s.eye.inside_both;
  }
}

void Gta4NativeGraphicsSystem::NdCensusEndFrame() {
  NdState& s = *nd_;
  s.gbuf_per_frame.push_back(s.frame_gbuf_draws);
  s.frame_gbuf_draws = 0;
  if (s.gbuf_set_count) {
    ++s.gbuf_found_frames;
    s.gbuf_multi_set_frames += s.gbuf_set_count > 1;
    s.gbuf_last_set = s.gbuf_sets[0];
  }
  for (uint32_t mode = 0; mode < 3; ++mode) {
    NdState::RunTracker& run = s.run[mode];
    if (!run.active) continue;
    (mode == 0 ? s.runs.runs_exact : mode == 1 ? s.runs.runs_ref_dyn : s.runs.runs_ref_cull_dyn) += 1;
    ++s.runs.len_hist[mode][NdRunBucket(run.length)];
    run.active = false;
  }
  s.run_break = true;
  NdCensusV2EndFrame();
  ++s.census_frames;
  if (s.census_left) --s.census_left;
  if (!s.census_left) NdCensusReport();
}

void Gta4NativeGraphicsSystem::NdCensusReport() {
  NdState& s = *nd_;
  // Every line goes to logcat and to <user folder>/nd_census_<n>.txt.
  std::vector<std::string> lines;
  const auto emit = [&lines](std::string line) {
    NdLog(line);
    lines.push_back(std::move(line));
  };
  const double frames = double(std::max<uint32_t>(s.census_frames, 1));
  // G-buffer draws per frame: min / median / max over the census frames.
  std::vector<uint32_t> per_frame = s.gbuf_per_frame;
  std::sort(per_frame.begin(), per_frame.end());
  const uint32_t gmin = per_frame.empty() ? 0 : per_frame.front();
  const uint32_t gmax = per_frame.empty() ? 0 : per_frame.back();
  const uint32_t gmed = per_frame.empty() ? 0 : per_frame[per_frame.size() / 2];
  emit(fmt::format(
      "census frames={} requested={} windowed={} full={} gbuf_draws={} per_frame={:.1f} rows={} "
      "gbuf_min={} gbuf_median={} gbuf_max={} gbuf_phase_draws={} phase_overlap={} "
      "classify=target",
      s.census_frames, s.census_total, s.census_windowed_frames, s.census_full_frames,
      s.gbuf_draws, s.gbuf_draws / frames, s.rows.size(), gmin, gmed, gmax, s.gbuf_phase_draws,
      s.gbuf_phase_overlap));
  {
    const NdState::GbufSet& g = s.gbuf_last_set;
    emit(fmt::format(
        "census gbuf-target found_frames={} multi_set_frames={} rt={:08X},{:08X},{:08X} "
        "depth={:08X} fmt={},{},{}:{} size={}x{} depth_only={} subset_rt={} lighting_excluded={} "
        "after_close={} foreign_color={}",
        s.gbuf_found_frames, s.gbuf_multi_set_frames, g.rt[0], g.rt[1], g.rt[2], g.depth,
        int(g.formats[0]), int(g.formats[1]), int(g.formats[2]), int(g.depth_format), g.width,
        g.height, s.gbuf_depth_only, s.gbuf_subset, s.gbuf_lighting, s.gbuf_after_close,
        s.gbuf_foreign));
  }
  std::vector<uint32_t> order(s.rows.size());
  for (uint32_t i = 0; i < order.size(); ++i) order[i] = i;
  std::stable_sort(order.begin(), order.end(),
                   [&s](uint32_t a, uint32_t b) { return s.rows[a].draws > s.rows[b].draws; });
  std::string nonalways;
  uint32_t nonalways_rows = 0, nonalways_draws = 0;
  for (uint32_t rank = 0; rank < order.size(); ++rank) {
    const quest_nd::NdGbufPipelineRow& r = s.rows[order[rank]];
    const auto& names = s.row_names[order[rank]];
    if (r.st_enable && r.st_func != 7) {
      ++nonalways_rows;
      nonalways_draws += r.draws;
      nonalways += (nonalways.empty() ? "" : ",") + std::to_string(rank);
    }
    if (rank >= 400) continue;
    emit(fmt::format(
        "census row #{} draws={} frames={} refs={} ref_changes={} prim={} key={:016X} id={:016X} "
        "memo={:016X} vs={} ps={} "
        "blend={:08X}/{:06X}/{:08X} wm={:X},{:X},{:X} depth={}/{}/{} cull={} "
        "st={},{},{},{},{},{:02X},{:02X},{} at={} a2c={} late={} sm={:X}",
        rank, r.draws, r.frames, r.ref_values, r.ref_changes, int32_t(r.prim), r.key, r.identity,
        r.memo_sig, names.first,
        names.second, r.blend[0], r.blend[1], r.blend[2], r.write_mask[0], r.write_mask[1],
        r.write_mask[2], r.depth_enable, r.depth_func, r.depth_write, r.cull, r.st_enable,
        r.st_func, r.st_pass, r.st_fail, r.st_zfail, r.st_write_mask, r.st_cmp_mask,
        r.st_two_sided, r.alpha_test, r.a2c, r.late_module, r.sample_mask));
  }
  static constexpr const char* kModes[3] = {"exact", "ref_dyn", "ref_cull_dyn"};
  const uint32_t run_counts[3] = {s.runs.runs_exact, s.runs.runs_ref_dyn, s.runs.runs_ref_cull_dyn};
  for (uint32_t mode = 0; mode < 3; ++mode) {
    const auto& h = s.runs.len_hist[mode];
    emit(fmt::format(
        "census runs mode={} draws={} runs={} mean={:.2f} hist=1:{},2-3:{},4-7:{},8-15:{},16-31:{},32+:{}",
        kModes[mode], s.runs.draws, run_counts[mode],
        run_counts[mode] ? double(s.runs.draws) / run_counts[mode] : 0.0, h[0], h[1], h[2], h[3],
        h[4], h[5]));
  }
  const auto& e = s.eye;
  const uint32_t tested = e.inside_both + e.out_left + e.out_right + e.out_both + e.unknown;
  const double windowed = double(std::max<uint32_t>(s.census_windowed_frames, 1));
  emit(fmt::format(
      "census eyecull draws={} inside_both={} out_left={} out_right={} out_both={} unknown={} "
      "(skinned={} nonfloat={} nobuffer={} up={} nobank={} partial={} vidx={} inconsistent={}) "
      "behind={} wvp_rows_on={} "
      "wvp_cols_on={} of={} per_frame_out_left={:.1f} per_frame_out_right={:.1f} "
      "per_frame_out_both={:.1f}",
      tested, e.inside_both, e.out_left, e.out_right, e.out_both, e.unknown, s.eye_skinned,
      s.eye_nonfloat, s.eye_no_buffer, s.eye_up, s.eye_no_bank, s.eye_partial, s.eye_vidx,
      s.eye_inconsistent, e.behind, s.wvp_rows_on,
      s.wvp_cols_on, s.wvp_checked, (e.out_left + e.out_both) / windowed,
      (e.out_right + e.out_both) / windowed, e.out_both / windowed));
  {
    // Self-check: the transform must be WVP read row-vector (clip.w == -view.z
    // on >= 95 % of draws) and the AABB centres of the drawn (game-culled)
    // geometry must mostly land in the viewport (>= 50 %); centre_in_* is the
    // share inside the eye windows (small windows, e.g. a negative
    // debug.gta4.eye_window_margin, lower it legitimately).
    const double n = double(std::max<uint32_t>(s.wvp_checked, 1));
    const double consistent = s.wvp_consistent / n, in_frustum = s.centre_frustum / n;
    const auto area = [](const float* w) {
      return std::max(0.0f, w[2] - w[0]) * std::max(0.0f, w[3] - w[1]);
    };
    // centre_in_either_yflip (v mirrored) is reported, not judged: the windows
    // are not symmetric in y, so it only hints at a flipped Y convention when
    // it is far above centre_in_either.
    const bool ok = s.wvp_checked && consistent >= 0.95 && in_frustum >= 0.5;
    emit(fmt::format(
        "census eyecull-selfcheck tested={} wvp_consistent={} wvp_consistent_ratio={:.3f} "
        "centre_front={} centre_frustum={} centre_frustum_ratio={:.3f} centre_in_left={} "
        "centre_in_right={} centre_in_either={} centre_in_window_ratio={:.3f} "
        "centre_in_either_yflip={} out_frustum={} behind_all={} "
        "winL={:.3f},{:.3f},{:.3f},{:.3f} winR={:.3f},{:.3f},{:.3f},{:.3f} win_area_l={:.3f} "
        "win_area_r={:.3f} right_off={:.4g},{:.4g} verdict={}",
        s.wvp_checked, s.wvp_consistent, consistent, s.centre_front, s.centre_frustum, in_frustum,
        s.centre_in_left, s.centre_in_right, s.centre_in_either, s.centre_in_either / n,
        s.centre_in_either_yflip, s.eye_out_frustum, s.eye_behind_all, s.left_window[0],
        s.left_window[1], s.left_window[2], s.left_window[3], s.right_window[0],
        s.right_window[1], s.right_window[2], s.right_window[3], area(s.left_window),
        area(s.right_window), s.right_offset[0], s.right_offset[1], ok ? "ok" : "BAD"));
  }
  for (const std::string& line : s.wvp_lines) lines.push_back(line);  // logged when taken
  emit(fmt::format("census d810 handle={:08X} consumers={}", s.d810_last_handle, s.d810_rows.size()));
  for (size_t i = 0; i < s.d810_rows.size(); ++i) {
    const NdState::ConsumerRow& r = s.d810_rows[i];
    emit(fmt::format(
        "census d810 #{} draws={} phase={} role={} after_lights={} vs={} ps={} "
        "st={},{},{},{:02X},{:02X},{},{},{},{},{},{} depth={}/{}/{} wm={:X}",
        i, r.draws, r.phase, r.role, int(r.after_lights), r.vs, r.ps, r.st_enable, r.st_func,
        r.st_ref, r.st_mask, r.st_wmask, r.st_pass, r.st_fail, r.st_zfail, r.st_two_sided,
        r.ccw_func, r.ccw_pass, r.depth_enable, r.depth_func, r.depth_write, r.color_write_mask));
  }
  for (size_t i = 0; i < s.sample_rows.size(); ++i) {
    const NdState::SampleRow& r = s.sample_rows[i];
    emit(fmt::format(
        "census depthwrite-sampling #{} draws={} phase={} ps={} tex={:08X} fmt={} packed_alias={} "
        "depth={:08X}",
        i, r.draws, r.phase, r.ps, r.texture, r.texture_format, int(r.packed_alias), r.depth));
  }
  emit(fmt::format("census stencil-nonalways rows={} draws={} list={}", nonalways_rows,
                    nonalways_draws, nonalways.empty() ? std::string("-") : nonalways));
  NdCensusV2Report(emit);  // R7 v2 census E6-V2 lines ("census v2 ...")
  emit("census done");
  const auto path = rex::filesystem::GetUserFolder() /
                    fmt::format("nd_census_{}.txt", ++s.census_count);
  if (FILE* file = std::fopen(path.string().c_str(), "wb")) {
    for (const std::string& line : lines) std::fprintf(file, "%s\n", line.c_str());
    std::fclose(file);
    NdLog(fmt::format("census file {}", path.string()));
  }
}

// ============================================================================
// R7 v2 census E6-V2: one census for every design, on the G-buffer draws the R0 census takes
// (NdClassifyDraw), riding on gta4_quest_nd_census N (same frames, same report and file). CPU only.
// The lean producer's NdCmd masks (nd_masks.inc) are produced while the census cvar is
// non-zero; the producer runs 1-3 frames ahead, so the V2 census starts with the first
// census frame after one whose G-buffer draws carried masks (at most 8 frames later: lean
// mode 2 off -> no masks, every A key breaks; nomask counts them). Those frames are counted
// as wait_frames and not collected. Take it with camera motion (quest/tools/nd/census_v2.sh:
// debug.gta4.pad_inject right stick): a still headset overstates the signature repeat.
//
// Per G-buffer draw (NdFactsOf, nd_masks.inc) and for each run key (exact, avs_m0, avs_m1,
// afull_m0, afull_m1) the draw continues or starts a run; the R0 census's breaks (clear,
// resolve, handoff, texture lock, temporal update, a non-G-buffer draw) end every run.
// A run ends -> its length histogram, draw-weighted mean (sum n^2 / sum n), share of draws
// in runs >= 4, and for runs of >= 2 members:
//  * signature = hash of the member keys (VB streams + generation + stream layout, IB +
//    generation + size, first index, count, base vertex, IB source) and the core: repeat =
//    the same signature among the previous frame's runs of that key; LCS = the longest
//    common subsequence of member keys with the best previous-frame run sharing one of the
//    first 8 members (exact repeat = n), summed over members;
//  * mixed: members of different eye_vis (windowed frames, NdCensusEyeCull);
//  * same mesh: members after the head with the head's VB key / IB key;
//  * bins: sum over members of the 384^2 bins each touches vs the bins of their union,
//    per eye (runs whose members all have bins: windowed frames, known AABB);
//  * source facts of the members (avs_m0 / afull_m0; all G-buffer draws separately):
//    streams in the declaration, POSITION stride and offset, index32, max - min of the
//    indices of the draw's range (span; restart indices skipped), IB source (vc: the
//    vertex-cache copy is ready for that range, pending, guest).
// Per G-buffer draw also: family refusals (the first proxy reason), dirty-but-unchanged
// groups (VS / PS, all dirty groups and the ones the shader reads), booleans; and per VS / PS
// the BDA leftovers of its final modules (NativeShader::nd_bda_loads; gta_* VS separately).
// Lines (logcat GTA4ND and the census file, before "census done"):
//   census v2 frames=<n> windowed=<n> pairs=<frame pairs for repeat> wait_frames=<n> gbuf=<n>
//          masked=<n> nomask=<n> indexed=<n> m0=<hex> m1=<hex>
//   census v2 runs key=<k> draws=<n> runs=<n> per_frame_packets=<x> mean=<x> wmean=<x>
//          in4=<x> hist=1:<n>,2-3:<n>,4-7:<n>,8-15:<n>,16-31:<n>,32+:<n> multi_runs=<n>
//          multi_members=<n> repeat_runs=<x> repeat_members=<x> lcs_members=<x>
//          mixed_runs=<x> mixed_members=<x> same_vb=<x> same_ib=<x>
//          bins_l=<draw bins>/<run bins> bins_r=<..>/<..> bins_runs=<runs counted>
//          (bins per frame; x = share; repeat/lcs over runs n >= 2 whose previous frame was censused)
//   census v2 src scope=<all|avs_m0|afull_m0> draws=<n> streams=1:<n>,2:<n>,3:<n>,4+:<n>
//          single=<x> index32=<x> span_p50=<n> span_p95=<n> span_max=<n> span_lt512=<x>
//          span_unknown=<n> ib=vc:<n>,pending:<n>,guest:<n> stride=<v:n,..> posoff=<v:n,..>
//   census v2 family draws=<n> ok_m0=<n> ok_m1=<n> <reason>=<n> ...
//   census v2 dirty draws=<n> vs_dirty=<groups> vs_unchanged=<n> vs_read_dirty=<n>
//          vs_read_unchanged=<n> ps_dirty=<n> ps_unchanged=<n> ps_read_dirty=<n>
//          ps_read_unchanged=<n> draws_unchanged=<n> bool_dirty=<n> bool_unchanged=<n>
//   census v2 bda vs=<n> vs_left=<n> vs_left_draws=<n> gta_vs=<n> gta_vs_left=<n>
//          gta_vs_left_draws=<n> ps=<n> ps_left=<n> ps_left_draws=<n>
//   census v2 bda-shader stage=<vs|ps> name=<n> hash=<h16> loads=<n> draws=<n>   (top 16)
//   census v2 gates g_a_census=<pass|fail> avs_wmean=<x> avs_in4=<x> afull_wmean=<x>
//          afull_in4=<x> g_rep=<v1|segments|arena> repeat_members=<x> g_src=<pass|fail>
//          span_lt512=<x> single=<x>
//   (G-A also needs E9 m=2 A-vs >= 0.5 ms/eye R: quest/tools/nd/census_v2_report.py)
//   census v2 ib-dump file=<path> written=<0|1> records=<draws> frames=<n> ranges=<bodies> bytes=<n>
//          full=<0|1>   (only with gta4_quest_nd_ib_dump N; quest/tools/nd/ib_reuse.py reads the file)
//
// Census V3 (same cvar and frames): the A-full keys afull_x / afull_xb (nd_masks.inc header:; item 6
// by nd_af_shared.inc, item 8 adds draws an occlusion query counts, GS record-loop hook nd_v2_query_,
// and target.temporal_shader). Both keys get the usual 'census v2 runs' lines (packets, wmean, in4,
// repeat/LCS, mixed eyes, bins) and 'census v2 src scope=afull_x' (IB source: guest share). Further
// lines:
//   census v3 links key=<k> <reason>=<n> ...   why a draw did not continue the previous
//          member's run (NdLinkFail; break = a breaking command / non-G-buffer draw / frame end)
//   census v3 afx draws=<G-buffer draws> admitted=<n> refuse=base:<n>,ps_dyn_vps:<n>,maxregs:<n>
//          isolated=<n> query=<n> vps_empty=<x> shared_unknown=<n>
//          l_ps=<p50>/<p95>/<max> l_sh=.. r=.. r_le16=<x> r_le19=<x> r_le24=<x>
//          hist_l_ps=<v:n,..> hist_l_sh=<v:n,..> hist_r=<v:n,..>
//          (distributions weighted by draw over the M0-family draws, maxregs refusals included)
//   census v3 window key=afull_x runs=<n >= 2> chunked=<runs> chunk_extra_pf=<x> cap=<cap:runs,..>
//          (window of 64 KiB: cap = (65536 - 4112) / (16 R) members per chunk)
//   census v3 blocks sim=<vc|title> runs_pf=<x> members_pf=<x> segments_pf=<x> extra_segments_pf=<x>
//          ref_segments_pf=<x> fresh_pf=<x> old_path_pf=<x> unblockable_pf=<x> built_mb_pf=<x>
//          built_mb_max=<x> budget_frames=<n> consolidations=<n> cache_mb=<x> evicted_mb=<x>
//          packets_pf=<x>
//          (coverage simulation of the afull_x runs n >= 2: immutable blocks, LRU cache 64 MiB, member
//          index, greedy cover, the fresh members of a run = one new block within the 4 MB/frame build
//          budget (else old path), consolidation after 2 fragmented frames;
//          a segment = consecutive block positions with one stencil ref; vc: member key with the
//          IB source, title: without (all members from the title IB, the simplification); packets_pf =
//          singles + segments + old-path members + window chunk extras)
//   census v3 between key=afull_x types=<command type:n,..>   non-draw commands inside runs
//   census v3 vps ps=<name> hash=<h16> draws=<n> read=<groups hex> nread=<n> vps=<hex> regs=<L_ps>
//          dyn=<hex> links_m0=<n> lost_ps=<n> changed=<group:n,..>   (top 24 PS by draws: which
//          read PS groups change between linked afull_m0 members -> V_ps of the earlier version)
//   census v3 gates g_af=<pass|fail> afx_packets_pf=<x> afx_in4=<x> afx_wmean=<x>
//          sim_packets_vc=<x> sim_packets_title=<x> afull_m0_packets_pf=<x>
//          (G-AF: <= 330 packets per frame and >= 60 % of draws in runs >= 4, afull_x)

#include "deferred/nd_af_shared.inc"  // R7 v2 A-full: NdSharedRest (census V3, E9b)
#include "deferred/nd_af_sim.h"       // R7 v2 A-full: window chunks, block coverage simulation

namespace {
// Indices of a draw's range: max - min (restart indices skipped), UINT32_MAX unknown.
template <typename Command>
uint32_t NdV2IndexSpan(const Command& command, const NdDrawFacts& f) {
  if (!f.indexed || !command.index_buffer || !f.count) return UINT32_MAX;
  DrawIndexedPrimitiveCommand draw{};
  std::memcpy(&draw, command.bytes.data(), sizeof(draw));
  const auto& indices = command.index_buffer->payload;
  const uint64_t element = f.index32 ? 4 : 2;
  if ((uint64_t(f.start) + f.count) * element > indices.size() || f.count > (1u << 22))
    return UINT32_MAX;
  uint32_t lo = UINT32_MAX, hi = 0;
  for (uint64_t i = f.start; i < uint64_t(f.start) + f.count; ++i) {
    uint32_t index;
    if (f.index32) {
      uint32_t word;
      std::memcpy(&word, indices.data() + i * 4, sizeof(word));
      index = __builtin_bswap32(word);
    } else {
      uint16_t half;
      std::memcpy(&half, indices.data() + i * 2, sizeof(half));
      index = __builtin_bswap16(half);
    }
    if (f.restart && index == draw.primitive_restart_index) continue;
    if (f.index32) index &= xenos::kVertexIndexMask;
    lo = std::min(lo, index);
    hi = std::max(hi, index);
  }
  return lo <= hi ? hi - lo : UINT32_MAX;
}

std::string NdV2Top(const std::map<uint32_t, uint64_t>& values, size_t count) {
  std::vector<std::pair<uint64_t, uint32_t>> sorted;
  for (const auto& [value, n] : values) sorted.emplace_back(n, value);
  std::sort(sorted.rbegin(), sorted.rend());
  std::string text;
  for (size_t i = 0; i < sorted.size() && i < count; ++i)
    text += fmt::format("{}{}:{}", i ? "," : "", sorted[i].second, sorted[i].first);
  return text.empty() ? std::string("-") : text;
}

uint32_t NdV2Lcs(const std::vector<uint64_t>& a, const std::vector<uint64_t>& b) {
  if (a.empty() || b.empty() || a.size() > 1024 || b.size() > 1024) return 0;
  std::vector<uint32_t> row(b.size() + 1, 0), next(b.size() + 1, 0);
  for (size_t i = 0; i < a.size(); ++i) {
    for (size_t j = 0; j < b.size(); ++j)
      next[j + 1] = a[i] == b[j] ? row[j] + 1 : std::max(row[j + 1], next[j]);
    std::swap(row, next);
  }
  return row[b.size()];
}
}  // namespace

// R7 v2 vertex reuse (quest/tools/nd/ib_reuse.py): gta4_quest_nd_ib_dump N, default 0 = off.
// While a census (gta4_quest_nd_census) collects E6-V2 frames, the G-buffer draws of whole frames
// are written until at least N draws are in: <user folder>/nd_ib/ib_<census>.bin (the census
// file's number), at the census report. Off = one cvar read per G-buffer draw of a census frame.
// Little-endian: "NDIB", u32 version 1, u32 header bytes 16, u32 0; then per draw a record of u32
// x18 {'REC1', census frame, G-buffer draw ordinal, flags, xenos prim, start, count, base_vertex,
// depth_function, cull_mode, color_write_mask, ib_source (0 vc copy ready, 1 pending, 2 guest),
// POSITION stride, n_title, n_vc, pos_first, n_pos, 0}, u64 vs_hash, u64 range key (IB +
// generation + start/count), u32 title[n_title] (the guest order, host endian, 32-bit masked),
// u32 vc[n_vc] (the vertex-cache copy the recorder binds, when ready), f32 xyz[n_pos] (POSITION
// of vertices base_vertex + pos_first .., FLOAT3/FLOAT4 only, NaN where unreadable). Bodies only
// for triangle lists, once per range key (later draws: header only, flag 9). Flags: 0 index32, 1
// restart, 2 order-independent (the test of RecordIndexedPrimitive's vertex-cache block, GS
// gta4_native_vertex_cache_order), 3 vc-eligible (list, no restart, count >= 96, count % 3 == 0),
// 4 positions, 5 depth test, 6 depth write, 7 blend, 8 stencil order-safe, 9 body omitted, 10 VS
// reads gl_VertexIndex, 11 positions partial.
REXCVAR_DEFINE_UINT32(gta4_quest_nd_ib_dump, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2: with a census, write the index buffers of whole G-buffer frames until "
                      "this many draws are in (<user folder>/nd_ib); 0 = off");

namespace {
constexpr uint32_t kNdIbDumpMaxBytes = 96u << 20;
static_assert(uint32_t(xenos::PrimitiveType::kTriangleList) == 4, "ib_reuse.py PRIM_TRIANGLE_LIST");

template <typename T>
void NdIbPut(std::vector<uint8_t>& out, const T& value) {
  const size_t at = out.size();
  out.resize(at + sizeof(T));
  std::memcpy(out.data() + at, &value, sizeof(T));
}

// RecordIndexedPrimitive's vertex-cache block draws the copy only for order-independent draws
// (monotonic depth, order-safe stencil, depth write or no colour, no blend): mirrored for
// NdCensusV2Draw's ib_source (a ready range drawn by a draw that fails the test uses the title IB).
template <typename Fixed>
bool NdVcOrderIndependent(const Fixed& fixed) {
  const bool monotonic_depth = fixed.depth_enable &&
      (fixed.depth_function == 1 || fixed.depth_function == 3 || fixed.depth_function == 4 ||
       fixed.depth_function == 6);
  const auto constant_write = [](uint32_t fail, uint32_t depth_fail, uint32_t pass) {
    return fail == 0 && depth_fail == 0 && pass <= 2;
  };
  const bool stencil_ok =
      !fixed.stencil_enable || !(fixed.stencil_write_mask & 0xFFu) ||
      (fixed.stencil_function == 7 &&
       constant_write(fixed.stencil_fail, fixed.stencil_depth_fail, fixed.stencil_pass) &&
       (!fixed.two_sided_stencil ||
        (fixed.ccw_stencil_function == 7 &&
         constant_write(fixed.ccw_stencil_fail, fixed.ccw_stencil_depth_fail,
                        fixed.ccw_stencil_pass))));
  return monotonic_depth && stencil_ok && (fixed.depth_write_enable || !fixed.color_write_mask) &&
         !NativeBlendEnableMask(fixed.blend_controls, 0xFu);
}

// One record of the gta4_quest_nd_ib_dump file (format above). Returns false when the body would
// pass the byte cap (nothing written).
template <typename Command>
bool NdIbDumpRecord(std::vector<uint8_t>& out, std::unordered_set<uint64_t>& ranges,
                    const Command& command, const NdDrawFacts& f, uint32_t frame, uint32_t ordinal,
                    uint8_t ib_source, uint64_t range_key) {
  if (out.empty()) {
    out.insert(out.end(), {'N', 'D', 'I', 'B'});
    for (uint32_t word : {1u, 16u, 0u}) NdIbPut(out, word);
  }
  const auto& fixed = command.fixed_function_state;
  // RecordIndexedPrimitive's order-independence test (vertex-cache block), mirrored.
  const bool monotonic_depth = fixed.depth_enable &&
      (fixed.depth_function == 1 || fixed.depth_function == 3 || fixed.depth_function == 4 ||
       fixed.depth_function == 6);
  const auto constant_write = [](uint32_t fail, uint32_t depth_fail, uint32_t pass) {
    return fail == 0 && depth_fail == 0 && pass <= 2;
  };
  const bool stencil_ok =
      !fixed.stencil_enable || !(fixed.stencil_write_mask & 0xFFu) ||
      (fixed.stencil_function == 7 &&
       constant_write(fixed.stencil_fail, fixed.stencil_depth_fail, fixed.stencil_pass) &&
       (!fixed.two_sided_stencil ||
        (fixed.ccw_stencil_function == 7 &&
         constant_write(fixed.ccw_stencil_fail, fixed.ccw_stencil_depth_fail,
                        fixed.ccw_stencil_pass))));
  const bool blend = NativeBlendEnableMask(fixed.blend_controls, 0xFu) != 0;
  const bool order_independent = monotonic_depth && stencil_ok &&
                                 (fixed.depth_write_enable || !fixed.color_write_mask) && !blend;
  const bool list = f.prim == uint32_t(xenos::PrimitiveType::kTriangleList);
  const bool vc_eligible = list && !f.restart && f.count >= 96 && f.count % 3 == 0;
  const auto* state = command.pipeline_state.get();
  const bool vertex_index = state && state->vertex_shader_resource &&
                            state->vertex_shader_resource->uses_vertex_index;
  uint32_t flags = (f.index32 ? 1u : 0u) | (f.restart ? 2u : 0u) | (order_independent ? 4u : 0u) |
                   (vc_eligible ? 8u : 0u) | (fixed.depth_enable ? 32u : 0u) |
                   (fixed.depth_write_enable ? 64u : 0u) | (blend ? 128u : 0u) |
                   (stencil_ok ? 256u : 0u) | (vertex_index ? 1024u : 0u);
  // Title indices (guest big-endian) and the vertex-cache copy.
  std::vector<uint32_t> title, vc;
  const bool body = list && f.indexed && command.index_buffer && !ranges.count(range_key);
  if (body) {
    const auto& payload = command.index_buffer->payload;
    const uint64_t element = f.index32 ? 4 : 2;
    if ((uint64_t(f.start) + f.count) * element <= payload.size() && f.count <= (1u << 22)) {
      title.resize(f.count);
      for (uint32_t i = 0; i < f.count; ++i) {
        const uint64_t at = (uint64_t(f.start) + i) * element;
        if (f.index32) {
          uint32_t word;
          std::memcpy(&word, payload.data() + at, sizeof(word));
          title[i] = __builtin_bswap32(word) & xenos::kVertexIndexMask;
        } else {
          uint16_t half;
          std::memcpy(&half, payload.data() + at, sizeof(half));
          title[i] = __builtin_bswap16(half);
        }
      }
    }
    if (ib_source == 0 && vc_eligible) {
      const auto& vc_ranges = command.index_buffer->vertex_cache_ranges;
      const auto found = vc_ranges.find(uint64_t(f.start) << 32 | f.count);
      if (found != vc_ranges.end() && found->second &&
          found->second->state.load(std::memory_order_acquire) == NativeVertexCacheRange::kReady) {
        const std::vector<uint8_t>& bytes = found->second->indices;
        if (bytes.size() == size_t(f.count) * (f.index32 ? 4 : 2)) {
          vc.resize(f.count);
          for (uint32_t i = 0; i < f.count; ++i) {
            if (f.index32) {
              std::memcpy(&vc[i], bytes.data() + size_t(i) * 4, 4);
            } else {
              uint16_t half;
              std::memcpy(&half, bytes.data() + size_t(i) * 2, 2);
              vc[i] = half;
            }
          }
        }
      }
    }
  }
  // POSITION of the range's vertices (FLOAT3 / FLOAT4, like NdCensusBounds).
  uint32_t stride = 0, pos_first = 0;
  std::vector<float> positions;
  const auto* position = decltype(&state->vertex_declaration_resource->elements[0])(nullptr);
  if (state && state->vertex_declaration_resource) {
    for (const auto& element : state->vertex_declaration_resource->elements) {
      if (element.usage == 0 && element.usage_index == 0) {
        position = &element;
        break;
      }
    }
  }
  if (position && position->stream < kVertexStreamCount)
    stride = state->vertex_streams[position->stream].stride;
  if (!title.empty() && position && position->stream < kVertexStreamCount && stride &&
      (position->type == 0x2A23B9 || position->type == 0x1A23A6) && !vertex_index) {
    const auto& buffer = command.vertex_buffers[position->stream];
    uint32_t lo = UINT32_MAX, hi = 0;
    DrawIndexedPrimitiveCommand draw{};
    std::memcpy(&draw, command.bytes.data(), sizeof(draw));
    for (uint32_t index : title) {
      if (f.restart && index == draw.primitive_restart_index) continue;
      lo = std::min(lo, index);
      hi = std::max(hi, index);
    }
    if (buffer && lo <= hi && hi - lo < 65536) {
      pos_first = lo;
      positions.assign(size_t(hi - lo + 1) * 3, std::numeric_limits<float>::quiet_NaN());
      const auto& payload = buffer->payload;
      const uint64_t base = state->vertex_streams[position->stream].offset;
      for (uint32_t v = lo; v <= hi; ++v) {
        const int64_t vertex = int64_t(f.base_vertex) + int64_t(v);
        const uint64_t at = base + uint64_t(vertex) * stride + position->offset;
        if (vertex < 0 || at + 12 > payload.size()) {
          flags |= 2048u;
          continue;
        }
        for (int a = 0; a < 3; ++a)
          positions[size_t(v - lo) * 3 + a] = NdLoadGuestFloat(payload.data() + at + a * 4);
      }
      flags |= 16u;
    }
  }
  const size_t bytes = 88 + 4 * (title.size() + vc.size()) + 4 * positions.size();
  if (out.size() + bytes > kNdIbDumpMaxBytes) return false;
  if (body && !title.empty()) {
    ranges.insert(range_key);
  } else if (list) {
    flags |= 512u;  // header only: a repeat of a dumped range (or an unreadable range)
  }
  const uint32_t header[18] = {0x31434552u, frame, ordinal, flags, f.prim, f.start, f.count,
                               uint32_t(f.base_vertex), fixed.depth_function, fixed.cull_mode,
                               fixed.color_write_mask, ib_source, stride, uint32_t(title.size()),
                               uint32_t(vc.size()), pos_first, uint32_t(positions.size() / 3), 0};
  for (uint32_t word : header) NdIbPut(out, word);
  NdIbPut(out, uint64_t(f.vs_hash));
  NdIbPut(out, range_key);
  for (uint32_t index : title) NdIbPut(out, index);
  for (uint32_t index : vc) NdIbPut(out, index);
  for (float value : positions) NdIbPut(out, value);
  return true;
}
}  // namespace

struct Gta4NativeGraphicsSystem::NdV2State {
  uint32_t census_count = UINT32_MAX;  // NdState::census_count of the census being collected
  uint32_t frames = 0, windowed = 0, pairs = 0;
  bool windows = false;  // this frame has eye windows
  // Collection starts after a frame with masked G-buffer draws (header comment).
  bool started = false, saw_mask = false;
  uint32_t wait_frames = 0;
  uint64_t gbuf = 0, masked = 0, nomask = 0, indexed = 0;
  struct Member {
    uint64_t key = 0, vb = 0, ib = 0;
    uint64_t key_title = 0;  // census V3: the member key without the IB source
    uint64_t bins[2] = {};
    uint32_t span = UINT32_MAX;
    uint32_t count = 0;      // census V3: index count
    uint16_t stride = 0, position_offset = 0;
    uint16_t ref = 0;        // census V3: stencil references (segment boundary)
    uint8_t streams = 0, index32 = 0, ib_source = 2, eye_vis = 3;
    uint8_t regs = 0;        // census V3: A-full record registers R
    bool bins_valid = false;
  };
  struct Src {
    uint64_t draws = 0, single = 0, index32 = 0, span_lt512 = 0, span_unknown = 0;
    uint64_t streams[4] = {}, ib[3] = {};
    std::vector<uint32_t> spans;
    std::map<uint32_t, uint64_t> strides, position_offsets;
    void Add(const Member& m) {
      ++draws;
      ++streams[std::min<uint32_t>(m.streams ? m.streams - 1 : 0, 3)];
      single += m.streams <= 1;
      index32 += m.index32;
      ++ib[std::min<uint32_t>(m.ib_source, 2)];
      if (m.span == UINT32_MAX) {
        ++span_unknown;
      } else {
        span_lt512 += m.span < 512;
        if (spans.size() < (1u << 20)) spans.push_back(m.span);
      }
      ++strides[m.stride];
      ++position_offsets[m.position_offset];
    }
  };
  struct KeyStats {
    uint64_t draws = 0, runs = 0, sum_sq = 0, in4 = 0, hist[6] = {};
    uint64_t multi_runs = 0, multi_members = 0;
    uint64_t repeat_checked_runs = 0, repeat_runs = 0, repeat_checked_members = 0,
             repeat_members = 0, lcs_members = 0;
    uint64_t mixed_checked_runs = 0, mixed_runs = 0, mixed_members = 0, mixed_checked_members = 0;
    uint64_t later_members = 0, same_vb = 0, same_ib = 0;
    uint64_t bins_draws[2] = {}, bins_union[2] = {}, bins_runs = 0;
    uint64_t fail[kNdLinkCount] = {};  // census V3
  };
  struct FrameRuns {
    std::unordered_set<uint64_t> signatures;
    std::vector<std::vector<uint64_t>> sequences;
    std::unordered_map<uint64_t, uint32_t> by_member;  // member key -> first run holding it
    void Clear() {
      signatures.clear();
      sequences.clear();
      by_member.clear();
    }
  };
  struct Run {
    bool active = false;
    NdDrawFacts last{};
    std::vector<Member> members;
  };
  std::array<Run, kNdKeyCount> run{};
  std::array<KeyStats, kNdKeyCount> stats{};
  std::array<FrameRuns, kNdKeyCount> previous{}, current{};
  bool previous_valid = false;
  Src src_all{}, src_avs{}, src_afull{};
  std::array<uint64_t, kNdRefuseCount> refuse{};
  uint64_t family_draws = 0, ok_m0 = 0, ok_m1 = 0;
  uint64_t dirty_draws = 0, vs_dirty = 0, vs_unchanged = 0, vs_read_dirty = 0, vs_read_unchanged = 0;
  uint64_t ps_dirty = 0, ps_unchanged = 0, ps_read_dirty = 0, ps_read_unchanged = 0;
  uint64_t draws_unchanged = 0, bool_dirty = 0, bool_unchanged = 0;
  struct BdaRow {
    std::string name;
    uint32_t loads = 0;
    uint64_t draws = 0;
  };
  std::unordered_map<uint64_t, BdaRow> bda_vs, bda_ps;
  // Index span per (IB, generation, range): the scan runs once per range per census.
  std::unordered_map<uint64_t, uint32_t> spans;
  // gta4_quest_nd_ib_dump (NdIbDumpRecord): the file being built, ranges with a body, draws in it;
  // ib_closed after the frame that reached the cvar's count (whole frames only).
  std::vector<uint8_t> ib_dump;
  std::unordered_set<uint64_t> ib_ranges;
  uint32_t ib_records = 0, ib_frames = 0;
  bool ib_closed = false, ib_full = false;

  // ---- Census V3 (A-full X, S1) ----
  Src src_afx{};
  uint64_t afx_draws = 0, afx_isolated = 0, afx_query = 0, afx_vps_empty = 0, afx_shared_unknown = 0;
  std::array<uint64_t, kNdAfxCount> afx_refuse{};
  std::array<uint64_t, 64> hist_lps{}, hist_lsh{}, hist_r{};  // M0-family draws, values clamped
  std::map<uint32_t, uint64_t> between;                       // command type -> count
  uint64_t win_runs = 0, win_chunked = 0, win_extra = 0;
  std::map<uint32_t, uint64_t> win_cap;                       // chunk capacity -> runs
  struct VpsRow {
    std::string name;
    uint64_t draws = 0, links_m0 = 0, lost_ps = 0, read = 0, dyn = 0, vps = 0;
    uint32_t regs = 0;
    std::array<uint64_t, 64> changed{};
  };
  std::unordered_map<uint64_t, VpsRow> vps;
  // Block coverage simulation (nd_af_sim.h), [0] member key with the IB source, [1] without.
  std::array<NdAfSim, 2> sim{};
};

namespace {
std::string NdV3Hist(const std::array<uint64_t, 64>& hist) {
  std::string text;
  for (size_t v = 0; v < hist.size(); ++v)
    if (hist[v]) text += fmt::format("{}{}:{}", text.empty() ? "" : ",", v, hist[v]);
  return text.empty() ? std::string("-") : text;
}

std::string NdV3Pct(const std::array<uint64_t, 64>& hist) {  // p50/p95/max
  uint64_t total = 0;
  for (uint64_t n : hist) total += n;
  if (!total) return "-";
  const auto at = [&](double p) {
    uint64_t seen = 0;
    for (size_t v = 0; v < hist.size(); ++v) {
      seen += hist[v];
      if (double(seen) >= p * double(total)) return v;
    }
    return hist.size() - 1;
  };
  size_t max = 0;
  for (size_t v = 0; v < hist.size(); ++v)
    if (hist[v]) max = v;
  return fmt::format("{}/{}/{}", at(0.5), at(0.95), max);
}

// The 'census v3' lines (header comment of the V2 census), from NdCensusV2Report.
template <typename State>
void NdCensusV3Report(const State& v, double frames, const std::function<void(std::string)>& emit) {
  const auto share = [](uint64_t a, uint64_t b) { return b ? double(a) / double(b) : 0.0; };
  for (uint32_t key = 0; key < kNdKeyCount; ++key) {
    std::string text;
    for (uint32_t r = 1; r < kNdLinkCount; ++r)
      if (v.stats[key].fail[r]) text += fmt::format(" {}={}", kNdLinkFailNames[r], v.stats[key].fail[r]);
    emit(fmt::format("census v3 links key={}{}", kNdRunKeyNames[key], text.empty() ? " -" : text));
  }
  uint64_t m0 = 0, le16 = 0, le19 = 0, le24 = 0;
  for (size_t r = 0; r < v.hist_r.size(); ++r) {
    m0 += v.hist_r[r];
    le16 += r <= 16 ? v.hist_r[r] : 0;
    le19 += r <= 19 ? v.hist_r[r] : 0;
    le24 += r <= kNdAfMaxRegs ? v.hist_r[r] : 0;
  }
  const uint64_t admitted = v.afx_refuse[kNdAfxOk];
  emit(fmt::format(
      "census v3 afx draws={} admitted={} refuse=base:{},ps_dyn_vps:{},maxregs:{} isolated={} query={} "
      "vps_empty={:.3f} shared_unknown={} l_ps={} l_sh={} r={} r_le16={:.3f} r_le19={:.3f} "
      "r_le24={:.3f} hist_l_ps={} hist_l_sh={} hist_r={}",
      v.afx_draws, admitted, v.afx_refuse[kNdAfxBase], v.afx_refuse[kNdAfxPsDynVps],
      v.afx_refuse[kNdAfxMaxRegs], v.afx_isolated, v.afx_query, share(v.afx_vps_empty, admitted),
      v.afx_shared_unknown, NdV3Pct(v.hist_lps), NdV3Pct(v.hist_lsh), NdV3Pct(v.hist_r),
      share(le16, m0), share(le19, m0), share(le24, m0), NdV3Hist(v.hist_lps), NdV3Hist(v.hist_lsh),
      NdV3Hist(v.hist_r)));
  {
    std::string caps;
    for (const auto& [cap, n] : v.win_cap) caps += fmt::format("{}{}:{}", caps.empty() ? "" : ",", cap, n);
    emit(fmt::format("census v3 window key=afull_x runs={} chunked={} chunk_extra_pf={:.2f} cap={}",
                     v.win_runs, v.win_chunked, v.win_extra / frames, caps.empty() ? "-" : caps));
  }
  const auto& kx = v.stats[kNdKeyAfullX];
  double sim_packets[2] = {};
  for (uint32_t s = 0; s < 2; ++s) {
    const auto& sim = v.sim[s];
    constexpr double kMb = 1048576.0;
    sim_packets[s] = (double(kx.hist[0]) + double(sim.packets) + double(v.win_extra)) / frames;
    emit(fmt::format(
        "census v3 blocks sim={} runs_pf={:.1f} members_pf={:.1f} segments_pf={:.1f} "
        "extra_segments_pf={:.1f} ref_segments_pf={:.1f} fresh_pf={:.1f} old_path_pf={:.1f} "
        "unblockable_pf={:.1f} built_mb_pf={:.3f} built_mb_max={:.2f} budget_frames={} "
        "consolidations={} cache_mb={:.1f} evicted_mb={:.1f} packets_pf={:.1f}",
        s ? "title" : "vc", sim.runs / frames, sim.members / frames, sim.segments / frames,
        sim.extra_segments / frames, sim.ref_segments / frames, sim.fresh / frames,
        sim.old_path / frames, sim.unblockable / frames, sim.built_bytes / frames / kMb,
        sim.max_frame_built / kMb, sim.budget_frames, sim.consolidations, sim.cache_bytes / kMb,
        sim.evicted_bytes / kMb, sim_packets[s]));
  }
  {
    std::string types;
    for (const auto& [type, n] : v.between) types += fmt::format("{}{}:{}", types.empty() ? "" : ",", type, n);
    emit(fmt::format("census v3 between key=afull_x types={}", types.empty() ? "-" : types));
  }
  {
    std::vector<std::pair<uint64_t, uint64_t>> rows;  // draws, hash
    for (const auto& [hash, row] : v.vps) rows.emplace_back(row.draws, hash);
    std::sort(rows.rbegin(), rows.rend());
    for (size_t i = 0; i < rows.size() && i < 24; ++i) {
      const auto& row = v.vps.at(rows[i].second);
      std::vector<std::pair<uint64_t, uint32_t>> groups;
      for (uint32_t g = 0; g < 64; ++g)
        if (row.changed[g]) groups.emplace_back(row.changed[g], g);
      std::sort(groups.rbegin(), groups.rend());
      std::string changed;
      for (size_t j = 0; j < groups.size() && j < 8; ++j)
        changed += fmt::format("{}{}:{}", j ? "," : "", groups[j].second, groups[j].first);
      emit(fmt::format("census v3 vps ps={} hash={:016X} draws={} read={:X} nread={} vps={:X} regs={} "
                       "dyn={:X} links_m0={} lost_ps={} changed={}",
                       row.name, rows[i].second, row.draws, row.read, __builtin_popcountll(row.read),
                       row.vps, row.regs, row.dyn, row.links_m0, row.lost_ps,
                       changed.empty() ? "-" : changed));
    }
  }
  const double packets = kx.runs / frames, in4 = share(kx.in4, kx.draws);
  const bool g_af = kx.draws && packets <= 330.0 && in4 >= 0.6;
  emit(fmt::format("census v3 gates g_af={} afx_packets_pf={:.1f} afx_in4={:.3f} afx_wmean={:.2f} "
                   "sim_packets_vc={:.1f} sim_packets_title={:.1f} afull_m0_packets_pf={:.1f}",
                   g_af ? "pass" : "fail", packets, in4, share(kx.sum_sq, kx.draws), sim_packets[0],
                   sim_packets[1], v.stats[kNdKeyAfull0].runs / frames));
}
}  // namespace

// NdCensusBeginFrame: a new census (NdLatch reset census_frames) resets everything.
void Gta4NativeGraphicsSystem::NdCensusV2Begin() {
  static_assert(NdCmd::kMasksValid == kNdMaskValid && NdCmd::kBoolChanged == kNdMaskBoolChanged &&
                NdCmd::kBoolDirty == kNdMaskBoolDirty);
  static_assert(SpirvConstantRange::kBuiltinPrimitiveId == kNdBuiltinPrimitiveId &&
                (SpirvConstantRange::kBuiltinVertexIndex |
                 SpirvConstantRange::kBuiltinInstanceIndex) == kNdBuiltinVertexOrInstance);
  NdState& s = *nd_;
  if (!nd_v2_ || s.census_frames == 0) {
    nd_v2_ = std::make_shared<NdV2State>();
    nd_v2_->census_count = s.census_count;
  }
  nd_v2_query_ = nullptr;
  NdV2State& v = *nd_v2_;
  if (!v.started) {
    if (!v.saw_mask && v.wait_frames < 8) {
      ++v.wait_frames;
      return;
    }
    v.started = true;
  }
  v.windows = s.windows;
  ++v.frames;
  v.windowed += s.windows;
}

// The end of the runs of the keys in `keys` (bit per NdRunKey): every key on a break
// (NdObserveCommand, a non-G-buffer draw, the frame end), one key when a draw does not link.
void Gta4NativeGraphicsSystem::NdCensusV2Break(uint32_t keys) {
  if (!nd_v2_ || !nd_census_frame_ || !nd_v2_->started) return;
  NdV2State& v = *nd_v2_;
  for (uint32_t key = 0; key < kNdKeyCount; ++key) {
    if (!(keys & (1u << key))) continue;
    NdV2State::Run& run = v.run[key];
    if (!run.active) continue;
    run.active = false;
    const std::vector<NdV2State::Member>& m = run.members;
    const uint64_t n = m.size();
    NdV2State::KeyStats& k = v.stats[key];
    if (keys == 0xFFFFFFFFu) ++k.fail[kNdLinkBreak];  // census V3: not a link test
    ++k.runs;
    k.draws += n;
    k.sum_sq += n * n;
    if (n >= 4) k.in4 += n;
    ++k.hist[NdRunBucket(uint32_t(n))];
    // Bins (every run, singles included: the sums compare per-draw against per-run binning).
    bool bins_valid = true;
    for (const auto& member : m) bins_valid &= member.bins_valid;
    if (bins_valid && n) {
      ++k.bins_runs;
      for (int eye = 0; eye < 2; ++eye) {
        uint64_t all = 0;
        for (const auto& member : m) {
          k.bins_draws[eye] += uint64_t(__builtin_popcountll(member.bins[eye]));
          all |= member.bins[eye];
        }
        k.bins_union[eye] += uint64_t(__builtin_popcountll(all));
      }
    }
    if (n < 2) {
      run.members.clear();
      continue;
    }
    ++k.multi_runs;
    k.multi_members += n;
    if (key == kNdKeyAvs0 || key == kNdKeyAfull0 || key == kNdKeyAfullX) {
      NdV2State::Src& src =
          key == kNdKeyAvs0 ? v.src_avs : key == kNdKeyAfull0 ? v.src_afull : v.src_afx;
      for (const auto& member : m) src.Add(member);
    }
    if (key == kNdKeyAfullX) {
      // Census V3: window chunks and the block coverage simulation.
      const uint32_t cap = NdAfWindowCap(m[0].regs);
      ++v.win_runs;
      ++v.win_cap[cap];
      if (cap && n > cap) {
        ++v.win_chunked;
        v.win_extra += (n + cap - 1) / cap - 1;
      }
      const uint64_t run_id = NdMix(run.last.core, m[0].key_title);
      NdSimRun(v.sim[0], m, run_id, false);
      NdSimRun(v.sim[1], m, run_id, true);
    }
    // Same mesh as the head.
    for (size_t i = 1; i < m.size(); ++i) {
      ++k.later_members;
      k.same_vb += m[i].vb == m[0].vb;
      k.same_ib += m[i].ib == m[0].ib;
    }
    // Eye visibility mixed inside the run (windowed frames only).
    if (v.windows) {
      ++k.mixed_checked_runs;
      k.mixed_checked_members += n;
      bool mixed = false;
      for (const auto& member : m) mixed |= member.eye_vis != m[0].eye_vis;
      k.mixed_runs += mixed;
      if (mixed) k.mixed_members += n;
    }
    // Signature repeat and LCS against the previous frame.
    std::vector<uint64_t> sequence;
    sequence.reserve(n);
    uint64_t signature = NdMix(0x5167, run.last.core);
    for (const auto& member : m) {
      sequence.push_back(member.key);
      signature = NdMix(signature, member.key);
    }
    NdV2State::FrameRuns& current = v.current[key];
    if (v.previous_valid) {
      const NdV2State::FrameRuns& previous = v.previous[key];
      ++k.repeat_checked_runs;
      k.repeat_checked_members += n;
      if (previous.signatures.count(signature)) {
        ++k.repeat_runs;
        k.repeat_members += n;
        k.lcs_members += n;
      } else {
        uint32_t best = 0;
        std::array<uint32_t, 8> tried{};
        uint32_t tried_count = 0;
        for (size_t i = 0; i < m.size() && i < 8; ++i) {
          const auto found = previous.by_member.find(m[i].key);
          if (found == previous.by_member.end()) continue;
          if (std::find(tried.begin(), tried.begin() + tried_count, found->second) !=
              tried.begin() + tried_count)
            continue;
          tried[tried_count++] = found->second;
          best = std::max(best, NdV2Lcs(sequence, previous.sequences[found->second]));
        }
        k.lcs_members += best;
      }
    }
    current.signatures.insert(signature);
    const uint32_t index = uint32_t(current.sequences.size());
    for (const uint64_t member : sequence) current.by_member.try_emplace(member, index);
    current.sequences.push_back(std::move(sequence));
    run.members.clear();
  }
}

// NdCensusDraw, every G-buffer draw after NdCensusEyeCull (nd_v2_eye_vis_, nd_v2_bins_).
void Gta4NativeGraphicsSystem::NdCensusV2Draw(const NativeCommand& command,
                                              const NativeRenderingTarget& target) {
  (void)target;
  if (!nd_v2_) return;
  NdV2State& v = *nd_v2_;
  if (!v.started) {
    v.saw_mask |= (command.nd_cmd.flags & kNdMaskValid) != 0;
    return;
  }
  NdDrawFacts f = NdFactsOf(command);
  // Census V3 (A-full X): item 8 (a draw an occlusion query counts, a temporal target) and,
  // for admitted draws, item 6 (the shared rest, nd_af_shared.inc).
  {
    const bool query = nd_v2_query_ == &command;
    nd_v2_query_ = nullptr;
    f.isolated |= query || target.temporal_shader;
    ++v.afx_draws;
    ++v.afx_refuse[f.afx_refuse];
    v.afx_isolated += f.isolated;
    v.afx_query += query;
    if (f.family & 1u) {
      ++v.hist_lps[std::min<uint32_t>(f.l_ps, 63)];
      ++v.hist_lsh[std::min<uint32_t>(f.l_sh, 63)];
      ++v.hist_r[std::min<uint32_t>(f.regs, 63)];
    }
    if (f.family & 4u) {
      v.afx_vps_empty += !f.v_ps && f.ps_read;
      f.shared_rest = NdSharedRest(command, target, &f.shared_bytes_rest);
      v.afx_shared_unknown += !f.shared_rest;
    }
  }
  ++v.gbuf;
  ((f.mask_flags & kNdMaskValid) ? v.masked : v.nomask) += 1;
  v.indexed += f.indexed;
  const NativePipelineState* state = command.pipeline_state.get();
  const NativeShader* vs = state ? state->vertex_shader_resource : nullptr;
  const NativeShader* ps = state ? state->pixel_shader_resource : nullptr;

  // The member (source facts and key).
  NdV2State::Member member;
  member.eye_vis = nd_v2_eye_vis_;
  member.bins_valid = nd_v2_bins_valid_;
  member.bins[0] = nd_v2_bins_[0];
  member.bins[1] = nd_v2_bins_[1];
  member.index32 = f.index32;
  uint64_t vb = 0x5EB;
  if (state && state->vertex_declaration_resource) {
    uint32_t used = 0;
    for (const VertexElement& element : state->vertex_declaration_resource->elements) {
      if (element.stream >= kVertexStreamCount) continue;
      used |= 1u << element.stream;
      if (element.usage == 0 && element.usage_index == 0 && !member.stride) {
        member.stride = uint16_t(state->vertex_streams[element.stream].stride);
        member.position_offset = element.offset;
      }
    }
    member.streams = uint8_t(__builtin_popcount(used));
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
      if (!(used & (1u << stream))) continue;
      const auto& buffer = command.vertex_buffers[stream];
      vb = NdMix(vb, buffer ? uint64_t(buffer->handle) << 32 ^ buffer->generation : 0);
      vb = NdMix(vb, uint64_t(state->vertex_streams[stream].offset) << 32 |
                         state->vertex_streams[stream].stride);
    }
  }
  member.vb = vb;
  if (f.indexed) {
    member.ib = NdMix(NdMix(0x1B, uint64_t(command.index_buffer->handle) << 1 | f.index32),
                      command.index_buffer->generation);
    // The IB the recorder chose (RecordIndexedPrimitive): the vertex-cache copy of this
    // range when it is ready and this draw is order-independent (the same range drawn with
    // other state uses the title IB).
    member.ib_source = 2;
    if (f.prim == uint32_t(xenos::PrimitiveType::kTriangleList) && !f.restart &&
        f.count >= 96 && f.count % 3 == 0 && REXCVAR_GET(gta4_native_vertex_cache_order) &&
        NdVcOrderIndependent(command.fixed_function_state)) {
      const auto& ranges = command.index_buffer->vertex_cache_ranges;
      const auto found = ranges.find(uint64_t(f.start) << 32 | f.count);
      if (found != ranges.end() && found->second)
        member.ib_source = found->second->state.load(std::memory_order_acquire) ==
                                   NativeVertexCacheRange::kReady ? 0 : 1;
    }
    const uint64_t span_key = NdMix(NdMix(member.ib, uint64_t(f.start) << 32 | f.count),
                                    f.restart);
    if (const auto found = v.spans.find(span_key); found != v.spans.end()) {
      member.span = found->second;
    } else {
      member.span = NdV2IndexSpan(command, f);
      if (v.spans.size() > 400000) v.spans.clear();
      v.spans.emplace(span_key, member.span);
    }
  }
  member.key = NdMix(NdMix(NdMix(member.vb, member.ib), uint64_t(f.start) << 32 | f.count),
                     uint64_t(uint32_t(f.base_vertex)) << 8 | member.ib_source);
  member.key_title = NdMix(NdMix(NdMix(member.vb, member.ib), uint64_t(f.start) << 32 | f.count),
                           uint64_t(uint32_t(f.base_vertex)) << 8 | 0xFFu);
  member.count = f.count;
  member.ref = uint16_t(f.ref);
  member.regs = f.regs;
  v.src_all.Add(member);
  // R7 v2 vertex reuse: the opt-in IB dump (gta4_quest_nd_ib_dump, NdIbDumpRecord).
  if (const uint32_t ib_limit = REXCVAR_GET(gta4_quest_nd_ib_dump);
      ib_limit && f.indexed && !v.ib_closed && !v.ib_full) [[unlikely]] {
    if (NdIbDumpRecord(v.ib_dump, v.ib_ranges, command, f, v.frames, uint32_t(v.gbuf - 1),
                       member.ib_source, NdMix(member.ib, uint64_t(f.start) << 32 | f.count))) {
      ++v.ib_records;
    } else {
      v.ib_full = true;
    }
  }

  // Family proxy refusals.
  ++v.family_draws;
  ++v.refuse[f.refuse];
  v.ok_m0 += (f.family & 1u) != 0;
  v.ok_m1 += (f.family & 2u) != 0;

  // Dirty but unchanged groups.
  if (f.mask_flags & kNdMaskValid) {
    ++v.dirty_draws;
    const uint64_t vs_same = f.vs_dirty & ~f.vs_changed, ps_same = f.ps_dirty & ~f.ps_changed;
    v.vs_dirty += uint64_t(__builtin_popcountll(f.vs_dirty));
    v.vs_unchanged += uint64_t(__builtin_popcountll(vs_same));
    v.vs_read_dirty += uint64_t(__builtin_popcountll(f.vs_dirty & f.vs_read));
    v.vs_read_unchanged += uint64_t(__builtin_popcountll(vs_same & f.vs_read));
    v.ps_dirty += uint64_t(__builtin_popcountll(f.ps_dirty));
    v.ps_unchanged += uint64_t(__builtin_popcountll(ps_same));
    v.ps_read_dirty += uint64_t(__builtin_popcountll(f.ps_dirty & f.ps_read));
    v.ps_read_unchanged += uint64_t(__builtin_popcountll(ps_same & f.ps_read));
    v.draws_unchanged += (vs_same | ps_same) != 0;
    if (f.mask_flags & kNdMaskBoolDirty) {
      ++v.bool_dirty;
      v.bool_unchanged += !(f.mask_flags & kNdMaskBoolChanged);
    }
  }

  // BDA leftovers of the final modules.
  const auto note_bda = [](std::unordered_map<uint64_t, NdV2State::BdaRow>& rows,
                           const NativeShader* shader) {
    if (!shader) return;
    auto [it, inserted] = rows.try_emplace(shader->hash);
    if (inserted) {
      it->second.name = std::string(NdShortName(shader->filename));
      it->second.loads = shader->nd_bda_loads;
    }
    ++it->second.draws;
  };
  note_bda(v.bda_vs, vs);
  note_bda(v.bda_ps, ps);

  // Census V3: the V_ps table row of the PS.
  NdV2State::VpsRow* vps_row = nullptr;
  if (ps) {
    auto [it, inserted] = v.vps.try_emplace(ps->hash);
    vps_row = &it->second;
    if (inserted) {
      vps_row->name = std::string(NdShortName(ps->filename));
      vps_row->read = f.ps_read;
      vps_row->dyn = f.ps_dynamic;
      vps_row->vps = f.v_ps;
      vps_row->regs = f.l_ps;
    }
    ++vps_row->draws;
  }

  // Runs.
  for (uint32_t key = 0; key < kNdKeyCount; ++key) {
    NdV2State::Run& run = v.run[key];
    if (run.active) {
      const uint8_t why = NdRunLinkFail(run.last, f, key);
      if (vps_row && key == kNdKeyAfull0 && why == kNdLinkOk) {
        ++vps_row->links_m0;
        for (uint64_t g = f.ps_changed & f.ps_read; g; g &= g - 1) ++vps_row->changed[__builtin_ctzll(g)];
      }
      if (vps_row && key == kNdKeyAfullX && why == kNdLinkPs) ++vps_row->lost_ps;
      if (why != kNdLinkOk) {
        ++v.stats[key].fail[why];
        NdCensusV2Break(1u << key);
      }
    }
    if (!run.active) {
      run.active = true;
      run.members.clear();
    }
    run.last = f;
    run.members.push_back(member);
  }
}

// NdCensusEndFrame: every run ends; this frame's runs become the previous frame's.
void Gta4NativeGraphicsSystem::NdCensusV2EndFrame() {
  if (!nd_v2_ || !nd_v2_->started) return;
  NdCensusV2Break();
  NdV2State& v = *nd_v2_;
  if (v.ib_records && !v.ib_closed) {  // gta4_quest_nd_ib_dump: whole frames only
    ++v.ib_frames;
    v.ib_closed = v.ib_records >= REXCVAR_GET(gta4_quest_nd_ib_dump);
  }
  v.pairs += v.previous_valid;
  for (auto& sim : v.sim) NdSimEndFrame(sim);  // census V3
  for (uint32_t key = 0; key < kNdKeyCount; ++key) {
    std::swap(v.previous[key], v.current[key]);
    v.current[key].Clear();
  }
  v.previous_valid = true;
}

// NdObserveCommand (census frames, a command that breaks no run): census V3 counts the non-draw
// commands inside an active afull_x run (what the recorder would meet between members).
void Gta4NativeGraphicsSystem::NdCensusV2Command(const NativeCommand& command) {
  if (!nd_v2_ || !nd_v2_->started) return;
  const CommandType type = command.type;
  if (type == CommandType::kDrawIndexedPrimitive || type == CommandType::kDrawPrimitive ||
      type == CommandType::kDrawPrimitiveUp)
    return;
  NdV2State& v = *nd_v2_;
  if (v.run[kNdKeyAfullX].active) ++v.between[uint32_t(type)];
}

void Gta4NativeGraphicsSystem::NdCensusV2Report(const std::function<void(std::string)>& emit) {
  if (!nd_v2_) {
    emit("census v2 none (no V2 frame in this census)");
    return;
  }
  const NdV2State& v = *nd_v2_;
  const double frames = double(std::max<uint32_t>(v.frames, 1));
  const auto share = [](uint64_t a, uint64_t b) { return b ? double(a) / double(b) : 0.0; };
  emit(fmt::format("census v2 frames={} windowed={} pairs={} wait_frames={} gbuf={} masked={} "
                   "nomask={} indexed={} m0={:016X} m1={:016X}",
                   v.frames, v.windowed, v.pairs, v.wait_frames, v.gbuf, v.masked, v.nomask,
                   v.indexed, kNdGroupsM[0], kNdGroupsM[1]));
  for (uint32_t key = 0; key < kNdKeyCount; ++key) {
    const NdV2State::KeyStats& k = v.stats[key];
    emit(fmt::format(
        "census v2 runs key={} draws={} runs={} per_frame_packets={:.1f} mean={:.2f} "
        "wmean={:.2f} in4={:.3f} hist=1:{},2-3:{},4-7:{},8-15:{},16-31:{},32+:{} multi_runs={} "
        "multi_members={} repeat_runs={:.3f} repeat_members={:.3f} lcs_members={:.3f} "
        "mixed_runs={:.3f} mixed_members={:.3f} same_vb={:.3f} same_ib={:.3f} "
        "bins_l={:.1f}/{:.1f} bins_r={:.1f}/{:.1f} bins_runs={}",
        kNdRunKeyNames[key], k.draws, k.runs, k.runs / frames, share(k.draws, k.runs),
        share(k.sum_sq, k.draws), share(k.in4, k.draws), k.hist[0], k.hist[1], k.hist[2],
        k.hist[3], k.hist[4], k.hist[5], k.multi_runs, k.multi_members,
        share(k.repeat_runs, k.repeat_checked_runs), share(k.repeat_members, k.repeat_checked_members),
        share(k.lcs_members, k.repeat_checked_members), share(k.mixed_runs, k.mixed_checked_runs),
        share(k.mixed_members, k.mixed_checked_members), share(k.same_vb, k.later_members),
        share(k.same_ib, k.later_members), k.bins_draws[0] / frames, k.bins_union[0] / frames,
        k.bins_draws[1] / frames, k.bins_union[1] / frames, k.bins_runs));
  }
  const auto src_line = [&](const char* scope, const NdV2State::Src& src) {
    std::vector<uint32_t> spans = src.spans;
    std::sort(spans.begin(), spans.end());
    const auto pct = [&spans](double p) {
      return spans.empty() ? 0u : spans[std::min(spans.size() - 1, size_t(p * double(spans.size())))];
    };
    emit(fmt::format(
        "census v2 src scope={} draws={} streams=1:{},2:{},3:{},4+:{} single={:.3f} index32={:.3f} "
        "span_p50={} span_p95={} span_max={} span_lt512={:.3f} span_unknown={} "
        "ib=vc:{},pending:{},guest:{} stride={} posoff={}",
        scope, src.draws, src.streams[0], src.streams[1], src.streams[2], src.streams[3],
        share(src.single, src.draws), share(src.index32, src.draws), pct(0.5), pct(0.95),
        spans.empty() ? 0u : spans.back(), share(src.span_lt512, src.draws - src.span_unknown),
        src.span_unknown, src.ib[0], src.ib[1], src.ib[2], NdV2Top(src.strides, 6),
        NdV2Top(src.position_offsets, 6)));
  };
  src_line("all", v.src_all);
  src_line("avs_m0", v.src_avs);
  src_line("afull_m0", v.src_afull);
  src_line("afull_x", v.src_afx);  // census V3
  {
    std::string reasons;
    for (uint32_t r = 1; r < kNdRefuseCount; ++r)
      reasons += fmt::format(" {}={}", kNdRefuseNames[r], v.refuse[r]);
    emit(fmt::format("census v2 family draws={} ok_m0={} ok_m1={}{}", v.family_draws, v.ok_m0,
                     v.ok_m1, reasons));
  }
  emit(fmt::format(
      "census v2 dirty draws={} vs_dirty={} vs_unchanged={} vs_read_dirty={} vs_read_unchanged={} "
      "ps_dirty={} ps_unchanged={} ps_read_dirty={} ps_read_unchanged={} draws_unchanged={} "
      "bool_dirty={} bool_unchanged={}",
      v.dirty_draws, v.vs_dirty, v.vs_unchanged, v.vs_read_dirty, v.vs_read_unchanged, v.ps_dirty,
      v.ps_unchanged, v.ps_read_dirty, v.ps_read_unchanged, v.draws_unchanged, v.bool_dirty,
      v.bool_unchanged));
  {
    uint64_t vs_left = 0, vs_left_draws = 0, gta = 0, gta_left = 0, gta_left_draws = 0, ps_left = 0,
             ps_left_draws = 0;
    for (const auto& [hash, row] : v.bda_vs) {
      const bool is_gta = row.name.starts_with("gta_");
      gta += is_gta;
      if (!row.loads) continue;
      ++vs_left;
      vs_left_draws += row.draws;
      gta_left += is_gta;
      if (is_gta) gta_left_draws += row.draws;
    }
    for (const auto& [hash, row] : v.bda_ps) {
      if (!row.loads) continue;
      ++ps_left;
      ps_left_draws += row.draws;
    }
    emit(fmt::format("census v2 bda vs={} vs_left={} vs_left_draws={} gta_vs={} gta_vs_left={} "
                     "gta_vs_left_draws={} ps={} ps_left={} ps_left_draws={}",
                     v.bda_vs.size(), vs_left, vs_left_draws, gta, gta_left, gta_left_draws,
                     v.bda_ps.size(), ps_left, ps_left_draws));
    std::vector<std::tuple<uint64_t, const char*, uint64_t, const NdV2State::BdaRow*>> top;
    for (const auto& [hash, row] : v.bda_vs)
      if (row.loads) top.emplace_back(row.draws, "vs", hash, &row);
    for (const auto& [hash, row] : v.bda_ps)
      if (row.loads) top.emplace_back(row.draws, "ps", hash, &row);
    std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) {
      return std::get<0>(a) > std::get<0>(b);
    });
    for (size_t i = 0; i < top.size() && i < 16; ++i) {
      const auto& [draws, stage, hash, row] = top[i];
      emit(fmt::format("census v2 bda-shader stage={} name={} hash={:016X} loads={} draws={}",
                       stage, row->name, hash, row->loads, draws));
    }
  }
  {
    // Census halves of the design gates: G-A also needs E9 (census_v2_report.py).
    const NdV2State::KeyStats& avs = v.stats[kNdKeyAvs0];
    const NdV2State::KeyStats& afull = v.stats[kNdKeyAfull0];
    const double avs_w = share(avs.sum_sq, avs.draws), avs_in4 = share(avs.in4, avs.draws);
    const double afull_w = share(afull.sum_sq, afull.draws), afull_in4 = share(afull.in4, afull.draws);
    const bool g_a = (avs_w >= 3.0 && avs_in4 >= 0.5) || (afull_w >= 3.0 && afull_in4 >= 0.5);
    const double repeat = share(avs.repeat_members, avs.repeat_checked_members);
    const char* g_rep = repeat >= 0.7 ? "v1" : repeat >= 0.4 ? "segments" : "arena";
    const double lt512 = share(v.src_avs.span_lt512, v.src_avs.draws - v.src_avs.span_unknown);
    const double single = share(v.src_avs.single, v.src_avs.draws);
    const bool g_src = v.src_avs.draws && lt512 >= 0.95 && single >= 0.9;
    emit(fmt::format("census v2 gates g_a_census={} avs_wmean={:.2f} avs_in4={:.3f} "
                     "afull_wmean={:.2f} afull_in4={:.3f} g_rep={} repeat_members={:.3f} "
                     "g_src={} span_lt512={:.3f} single={:.3f}",
                     g_a ? "pass" : "fail", avs_w, avs_in4, afull_w, afull_in4, g_rep, repeat,
                     g_src ? "pass" : "fail", lt512, single));
  }
  NdCensusV3Report(v, frames, emit);
  // gta4_quest_nd_ib_dump (NdIbDumpRecord): the dump file, named like the census file.
  if (!v.ib_dump.empty()) {
    NdV2State& w = *nd_v2_;  // v is const: the buffer is released below
    const auto dir = rex::filesystem::GetUserFolder() / "nd_ib";
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    const auto path = dir / fmt::format("ib_{}.bin", v.census_count + 1);
    bool written = false;
    if (FILE* file = std::fopen(path.string().c_str(), "wb")) {
      written = std::fwrite(v.ib_dump.data(), 1, v.ib_dump.size(), file) == v.ib_dump.size();
      written = std::fclose(file) == 0 && written;
    }
    emit(fmt::format("census v2 ib-dump file={} written={} records={} frames={} ranges={} bytes={} "
                     "full={}",
                     path.string(), written ? 1 : 0, v.ib_records, v.ib_frames, v.ib_ranges.size(),
                     v.ib_dump.size(), v.ib_full ? 1 : 0));
    w.ib_dump = {};
    w.ib_ranges.clear();
  }
}
