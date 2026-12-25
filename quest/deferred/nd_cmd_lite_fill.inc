// B: renderer glue of NdCmdLite, part 2 - the worker's record fill (retain_assembled), the swap
// (SwapAssemblyFrame) and the recorder's self-check (NdLitePlanEnd). Included by graphics_system.cpp inside
// rex::graphics::gta4_native right after nd_fog.inc: the fill uses D1 / D3's fixed-state predicates (NdR3StateOf,
// NdR3D3WritesDs), the check every full builder (NdGmBuildOne, NdR3ChainAccess::Of, NdR4BuildOne) and the plans'
// states. Part 1, cvars and threads: nd_cmd_lite.inc.

// SwapAssemblyFrame (worker, recorder idle), right after current_frame_.swap(assembly_frame_): the records
// follow their frame (quest_p5::SwapRecs semantics; nd_cmd_lite.h NdLiteSwapFrames). A new, empty assembly
// latches when gta4_quest_nd_lite is on and one of its consumers is.
void Gta4NativeGraphicsSystem::NdLiteSwap(bool assembly_empty) {
  NdLiteWorkerState& wk = g_nd_lite_wk;
  bool latch = false, fog_w = false, rec1 = false, rec2 = false;
  if (assembly_empty) {
    const uint32_t cv = REXCVAR_GET(gta4_quest_nd_lite);
    if (cv & kNdLiteRead) [[unlikely]] {  // (2 alone: no reader, no fill)
      const bool fog = REXCVAR_GET(gta4_quest_nd_fog) != 0 ||
                       (REXCVAR_GET(gta4_quest_nd_gmem_probe) & (kNdGmXfog2 | kNdGmXfogReaders)) != 0;
      latch = fog || REXCVAR_GET(gta4_quest_nd_chain) != 0 || REXCVAR_GET(gta4_quest_nd_ps41) != 0;
      fog_w = fog && (cv & kNdLiteRolesW);
      // nd_rec1.inc: gta4_quest_m46 bit 1 needs the lite frame (its read bit: the records ride on its
      // pointer array and acceptance) and latches it on its own.
      const uint32_t m46 = REXCVAR_GET(gta4_quest_m46);
      rec1 = (m46 & kNdM46Rec1) != 0;
      rec2 = rec1 && (m46 & kNdM46F2);  // The facts line (bit 2 needs bit 1)
      latch |= rec1;
    }
  }
  // Both sides off and no latch: nothing to carry (every reader gates on `on`; a frame turns on only through
  // the latch, which clears it first), so the swap and the packer reset are skipped - also on the
  // recorder_sync restore swaps (assembly not empty).
  if (latch || wk.asm_frame.on || g_nd_lite_frm.on) [[unlikely]] {
    NdLiteSwapFrames(wk.asm_frame, g_nd_lite_frm, assembly_empty, latch, fog_w, rec1, rec2);
    wk.packer.Reset();  // (its indices name the other frame now)
    if (latch && wk.asm_frame.recs.capacity() < 4096) [[unlikely]] {
      wk.asm_frame.recs.reserve(4096);
      wk.asm_frame.ptrs.reserve(4096);
      wk.asm_frame.gens.reserve(8192);
      wk.asm_frame.keys.reserve(256);
    }
    if (wk.asm_frame.rec1 && assembly_empty) [[unlikely]] NdRec1Latch(wk.asm_frame);
  }
  // (A5 F1: NdAfWorkerWrite's hand-off follows the assembly frame, restore swaps included.)
  g_nd_rec1_wk_on = wk.asm_frame.on && wk.asm_frame.rec1;
  g_nd_rec2_wk_on = g_nd_rec1_wk_on && wk.asm_frame.rec2;  // (A5 F2: the hand-off carries the facts line)
  NdpItemSwap(assembly_empty);  // [c0] C-0 slice 1 (quest/ndp/ndp_items.inc): the items follow too
}

// retain_assembled, pipelined branch (worker, asm_frame.on latched), right after the swap-scan / bound block:
// the command's lines are hot (swap_scan read the pipeline state's descriptors, has_water the pixel shader, the
// protection pass every texture). The facts mirror NdGmBuildCmds / NdR3ChainAccess::Of / NdR4BuildOne field for
// field (nd_cmd_lite.h; the host test mirrors this function).
void Gta4NativeGraphicsSystem::NdLiteWorkerWrite(const NativeCommand& c) {
  NdLiteWorkerState& wk = g_nd_lite_wk;
  // gta4_quest_c bit 16384: a carrier of G natives stands for G draws -- its record is a kDraw one with its opener's
  // facts (off: one type test).
  if (c.type == kQuestNdpCarrierCommand && (c.quest_ndp_flags & quest_ndp::kCarrierG)) [[unlikely]] {
    NdLiteCarrierG(c);
    return;
  }
  const bool timed = (++wk.n & 63u) == 0;
  const uint64_t t0 = timed ? QcpuNowNs() : 0;
  NdLiteFacts x;
  NdLiteFactsOf(c, x);
  NdLitePack(wk.asm_frame, wk.packer, x);
  if (timed) {
    wk.asm_frame.wk_ns += QcpuNowNs() - t0;
    ++wk.asm_frame.wk_timed;
  }
}

// A G carrier's NdCmdLite record = its opener's (the record retained right before it: the worker's Decide keeps the
// group the assembly tail), with the carrier as its command and type 63 (the marker of a carrier
// record: NdCmdLite::bits has no free bit) and `spare` = its native count, patched by the worker per appended native
// (quest/ndp/ndp.inc NdpLiveAppend), so the count is complete at every close (next retain, span end, Present,
// TextureLock). The consumers that read kind == kDraw see the carrier where the G draws are (gbuf_last lands on it);
// the old builders and NdLiteCheck learn it in S2. Without an opener record (never) the default kOther record.
void Gta4NativeGraphicsSystem::NdLiteCarrierG(const NativeCommand& c) {
  NdLiteWorkerState& wk = g_nd_lite_wk;
  NdLiteFrame& f = wk.asm_frame;
  if (f.recs.empty() || f.ptrs.empty() || assembly_frame_.empty() || f.ptrs.back() != &assembly_frame_.back() ||
      f.recs.back().kind != uint8_t(NdGmKind::kDraw)) [[unlikely]] {
    NdLiteFacts x;
    NdLiteFactsOf(c, x);
    NdLitePack(f, wk.packer, x);
    return;
  }
  NdCmdLite r = f.recs.back();
  r.cmd = &c;
  r.type = uint8_t(c.type);
  r.spare = 0;
  f.recs.push_back(r);
  f.ptrs.push_back(&c);
}

// The facts of one command (the body of NdLiteWorkerWrite; Track C C-1: also the command side of the O-NDP lite
// compare, quest/ndp/ndp.inc). `x` is a fresh NdLiteFacts (tex_gen[s] is written for the stages in tex_mask only).
void Gta4NativeGraphicsSystem::NdLiteFactsOf(const NativeCommand& c, NdLiteFacts& x) const {
  x.cmd = &c;
  x.type = uint32_t(c.type);
  const auto key = [](const SurfaceDescriptor& d) {
    NdLiteKey k;
    k.handle = d.handle;
    k.address = d.address;
    k.base = d.base;
    k.width = d.width;
    k.height = d.height;
    return k;
  };
  switch (c.type) {
    case CommandType::kDrawPrimitive:
    case CommandType::kDrawPrimitiveUp:
    case CommandType::kDrawIndexedPrimitive:
    case CommandType::kClear: {
      const bool draw = c.type != CommandType::kClear;
      x.kind = draw ? NdGmKind::kDraw : NdGmKind::kClear;
      const NativePipelineState* ps = c.pipeline_state.get();
      if (ps) {
        x.bits |= kNdLiteHasPs;
        x.ps_identity = ps;
        x.ps = ps->pixel_shader_resource ? ps->pixel_shader_resource->hash : 0;
        x.vs = ps->vertex_shader_resource ? ps->vertex_shader_resource->hash : 0;
        x.keys[0] = key(ps->depth_stencil);
        for (uint32_t k = 0; k < 4; ++k) x.keys[1 + k] = key(ps->render_targets[k]);
        x.key_set = 0x1Fu;
        if (draw || c.bytes.size() >= sizeof(ClearCommand)) {
          const NativeAttachmentUsage usage = GetRenderingTargetUsage(c);
          x.bits |= kNdLiteUsage;
          x.color_used = uint8_t(usage.color_attachment_mask & 0xFu);
          x.depth_used = usage.depth_stencil_aspects != 0;
          x.write_mask = usage.color_write_mask;
        }
      }
      if (!draw) break;
      for (uint32_t s = 0; s < c.textures.size(); ++s) {
        if (!(c.used_texture_mask & (1u << s)) || !c.textures[s]) continue;
        x.tex_mask |= 1u << s;
        x.tex_gen[s] = c.textures[s]->generation;
      }
      const NativeFixedFunctionState& f = c.fixed_function_state;
      if (NdR3D3WritesDs(f)) x.bits |= kNdLiteDsWriteFfs;
      if (!ps) break;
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
      if (c.type == CommandType::kDrawPrimitive && c.bytes.size() >= sizeof(DrawPrimitiveCommand)) {
        DrawPrimitiveCommand d;
        std::memcpy(&d, c.bytes.data(), sizeof(d));
        x.prim_type = d.primitive_type;
        x.prim_count = d.vertex_count;
      } else if (c.type == CommandType::kDrawPrimitiveUp && c.bytes.size() >= sizeof(DrawPrimitiveUpCommand)) {
        DrawPrimitiveUpCommand d;
        std::memcpy(&d, c.bytes.data(), sizeof(d));
        x.prim_type = d.primitive_type;
        x.prim_count = d.vertex_count;
      } else if (c.type == CommandType::kDrawIndexedPrimitive &&
                 c.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
        DrawIndexedPrimitiveCommand d;
        std::memcpy(&d, c.bytes.data(), sizeof(d));
        x.prim_type = d.primitive_type;
        x.prim_count = d.index_count;
      }
      if (x.ps == kNdR4Ps41 && x.vs == kNdR4Vs20) x.bits |= kNdLitePs41Vs20;
      break;
    }
    case CommandType::kResolve: {
      x.kind = NdGmKind::kResolve;
      x.a = c.resolve_destination ? c.resolve_destination->generation : 0;
      if (c.bytes.size() < sizeof(ResolveCommand)) break;
      ResolveCommand r;
      std::memcpy(&r, c.bytes.data(), sizeof(r));
      x.bits |= kNdLiteBytesOk;
      x.raw_flags = r.flags;
      x.norm_flags = NormalizeResolveSampleFlags(r.flags, r.source.sample_type);
      if (!r.parameters_valid && NativeResolveExponent(x.norm_flags) == 0) x.bits |= kNdLiteExp0;
      x.keys[0] = key(r.source);
      x.keys[2] = x.keys[0];  // clear_color without a bound target: the source
      x.key_set = 1u | 4u;
      if (const NativePipelineState* ps = c.pipeline_state.get()) {
        x.bits |= kNdLiteHasPs;
        x.keys[1] = key(ps->depth_stencil);
        x.key_set |= 2u;
        const uint32_t index = r.flags & 7u;  // (raw = normalized: normalization sets bits 4-6 only)
        if (index < kRenderTargetCount) x.keys[2] = key(ps->render_targets[index]);
      }
      break;
    }
    case CommandType::kDepthSurfaceHandoff: {
      x.kind = NdGmKind::kHandoff;
      x.a = c.depth_handoff_source ? c.depth_handoff_source->generation : 0;
      if (c.bytes.size() < sizeof(DepthSurfaceHandoffCommand)) break;
      DepthSurfaceHandoffCommand h;
      std::memcpy(&h, c.bytes.data(), sizeof(h));
      x.bits |= kNdLiteBytesOk;
      x.keys[0] = key(h.destination);
      x.key_set = 1u;
      if (h.stencil_policy == ForwardStencilHandoffPolicy::kRebuildSceneCoverage) x.bits |= kNdLiteRebuild;
      break;
    }
    case CommandType::kRenderPhaseMarker:
      x.kind = NdGmKind::kMarker;
      break;
    default:
      break;
  }
}

// ---------------------------------------------------------------- self-check --
namespace {
std::string NdLiteGmText(const NdGmCmd& c) {
  std::string tex;
  for (uint32_t s = 0; s < kNdGmMaxTex; ++s)
    if (c.used_texture_mask >> s & 1u) tex += fmt::format("{}{}:{}", tex.empty() ? "" : ",", s, c.tex[s]);
  return fmt::format("{{k={} t={} ps={:016X} vs={:016X} c0={:08X}/{:08X} cu={:X} d={:08X}/{:08X} du={} wm={:X} "
                     "b={} b0={:08X} dt={} dw={} st={} prim={}/{} src={:08X}/{:08X} fl={:X} dst={} e0={} "
                     "ho={:08X}/{} tex=[{}]}}",
                     uint32_t(c.kind), c.type, c.ps, c.vs, c.color[0].handle, c.color[0].address, c.color_used,
                     c.depth.handle, c.depth.address, c.depth_used ? 1 : 0, c.write_mask, c.blend ? 1 : 0, c.blend0,
                     c.depth_test ? 1 : 0, c.depth_write ? 1 : 0, c.stencil ? 1 : 0, c.prim_type, c.prim_count,
                     c.source.handle, c.source.address, c.flags, c.destination, c.exp0 ? 1 : 0,
                     c.handoff_destination.handle, c.handoff_source, tex);
}
std::string NdLiteR3KeyText(const NdR3PlanKey& k) {
  return fmt::format("{:08X}/{:08X}/{:X}/{}x{}{}", k.handle, k.address, k.base, k.width, k.height,
                     k.placement ? "p" : "");
}
std::string NdLiteR3Text(const NdR3PlanCmd& c) {
  std::string smp;
  for (uint32_t i = 0; i < c.sampled_count && i < kNdR3PlanMaxSampled; ++i)
    smp += fmt::format("{}{}", i ? "," : "", c.sampled[i]);
  return fmt::format("{{k={} d={} c0={} du={} cu={:X} dsw={} smp=[{}] src={} fl={:X} dst={} cd={} cc={} ho={} hs={} "
                     "rb={}}}",
                     uint32_t(c.kind), NdLiteR3KeyText(c.depth), NdLiteR3KeyText(c.color[0]), c.depth_used ? 1 : 0,
                     c.color_used, c.ds_write ? 1 : 0, smp, NdLiteR3KeyText(c.source), c.resolve_flags,
                     c.destination, NdLiteR3KeyText(c.clear_depth), NdLiteR3KeyText(c.clear_color),
                     NdLiteR3KeyText(c.handoff_destination), c.handoff_source, c.rebuild ? 1 : 0);
}
std::string NdLiteR4Text(const NdR4Cmd& c) {
  std::string tex;
  for (uint32_t s = 0; s < kNdR4MaxTex; ++s)
    if (c.used_texture_mask >> s & 1u) tex += fmt::format("{}{}:{}", tex.empty() ? "" : ",", s, c.tex[s]);
  return fmt::format("{{k={} ps={:016X} vs={:016X} c0={:08X} cu={:X} d={:08X} du={} wm={:X} b={} da={} at={} a2c={} "
                     "clip={} dse={} src={:08X} cc={:08X} cd={:08X} fl={:X} dst={} e0={} ho={:08X} hs={} tex=[{}]}}",
                     uint32_t(c.kind), c.ps, c.vs, c.color[0].handle, c.color_used, c.depth.handle,
                     c.depth_used ? 1 : 0, c.write_mask, c.blend ? 1 : 0, c.dst_alpha ? 1 : 0, c.alpha_test ? 1 : 0,
                     c.a2c ? 1 : 0, c.clip_planes ? 1 : 0, c.ds_effect ? 1 : 0, c.source.handle, c.clear_color.handle,
                     c.clear_depth.handle, c.flags, c.destination, c.exp0 ? 1 : 0, c.handoff_destination.handle,
                     c.handoff_source, tex);
}
std::string NdLiteIdx(size_t i) { return i == SIZE_MAX ? std::string("-") : std::to_string(i); }
// R4's is_ps41 over the command (NdR4Access's fallback predicate).
template <typename Command>
bool NdLiteCmdIsPs41(const Command& c) {
  if (c.type != CommandType::kDrawPrimitive && c.type != CommandType::kDrawPrimitiveUp &&
      c.type != CommandType::kDrawIndexedPrimitive)
    return false;
  return c.pipeline_state && c.pipeline_state->pixel_shader_resource && c.pipeline_state->vertex_shader_resource &&
         c.pipeline_state->pixel_shader_resource->hash == kNdR4Ps41 &&
         c.pipeline_state->vertex_shader_resource->hash == kNdR4Vs20;
}
// D1's ps41 search predicate (nd_r3_plan.inc NdR3PlanPrepare).
template <typename Command>
bool NdLiteCmdIsD1Ps41(const Command& c) {
  return (c.type == CommandType::kDrawPrimitive || c.type == CommandType::kDrawPrimitiveUp ||
          c.type == CommandType::kDrawIndexedPrimitive) &&
         c.pipeline_state && c.pipeline_state->pixel_shader_resource &&
         c.pipeline_state->pixel_shader_resource->hash == kNdPs41Hash;
}
}  // namespace

// NdLitePlanEnd on a check frame (recorder, after the plans, before the walk): see nd_cmd_lite.inc.
void Gta4NativeGraphicsSystem::NdLiteCheck(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame) {
  NdLiteRecState& rs = g_nd_lite_rec;
  NdLiteWindow& w = rs.w;
  const NdLiteView& v = *nd_lite_view_;
  const NdLiteFrame& f = *v.f;
  const uint64_t t0 = QcpuNowNs();
  ++w.check;
  const size_t n = commands.size();
  uint32_t bad_rec = 0, bad_hint = 0, bad_plan = 0;
  const auto report = [&](const char* what, size_t i, const char* field, const std::string& detail) {
    if (rs.logged >= kNdLiteLogMax) return;
    ++rs.logged;
    NdLog(fmt::format("nd-lite MISMATCH f={} {} i={} field={} {}", submitted_frame, what, NdLiteIdx(i), field,
                      detail));
  };
  const NdR3ChainAccess of{nullptr, this};
  // ---- 1. records: every consumer's view of every command against its full builder.
  for (size_t i = 0; i < n; ++i) {
    const NativeCommand& c = *View(commands, i);
    NdGmCmd gm;
    NdGmBuildOne(c, gm);
    const NdGmCmd lgm = NdLiteUnpackGm(v, i);
    if (const int e = NdLiteEqGm(lgm, gm); e >= 0) {
      ++bad_rec;
      report("rec-gm", i, kNdLiteGmFields[e], "lite=" + NdLiteGmText(lgm) + " cmd=" + NdLiteGmText(gm));
    }
    const NdR3PlanCmd r3 = of.Of(c), lr3 = NdLiteUnpackR3(v, i);
    if (const int e = NdLiteEqR3(lr3, r3); e >= 0) {
      ++bad_rec;
      report("rec-r3", i, kNdLiteR3Fields[e], "lite=" + NdLiteR3Text(lr3) + " cmd=" + NdLiteR3Text(r3));
    }
    NdR4Cmd r4;
    NdR4BuildOne(c, r4);
    const NdR4Cmd lr4 = NdLiteUnpackR4(v, i);
    if (const int e = NdLiteEqR4(lr4, r4); e >= 0) {
      ++bad_rec;
      report("rec-r4", i, kNdLiteR4Fields[e], "lite=" + NdLiteR4Text(lr4) + " cmd=" + NdLiteR4Text(r4));
    }
    if (NdLitePs41Vs20(v, i) != NdLiteCmdIsPs41(c)) {
      ++bad_rec;
      report("rec-r4", i, kNdLiteR4Fields[kNdLiteR4FieldIsPs41], fmt::format("lite={} cmd={}",
             NdLitePs41Vs20(v, i) ? 1 : 0, NdLiteCmdIsPs41(c) ? 1 : 0));
    }
  }
  // ---- 2. hints against full scans.
  {
    std::vector<uint32_t> res, hof;
    uint32_t p41 = kNdLiteNone32, p41v = kNdLiteNone32;
    for (size_t i = 0; i < n; ++i) {
      const NativeCommand& c = *View(commands, i);
      if (c.type == CommandType::kResolve) res.push_back(uint32_t(i));
      if (c.type == CommandType::kDepthSurfaceHandoff) hof.push_back(uint32_t(i));
      if (p41 == kNdLiteNone32 && NdLiteCmdIsD1Ps41(c)) p41 = uint32_t(i);
      if (p41v == kNdLiteNone32 && NdLiteCmdIsPs41(c)) p41v = uint32_t(i);
    }
    if (res != f.resolves) {
      ++bad_hint;
      report("hint", SIZE_MAX, "resolves", fmt::format("lite={} cmd={}", f.resolves.size(), res.size()));
    }
    if (hof != f.handoffs) {
      ++bad_hint;
      report("hint", SIZE_MAX, "handoffs", fmt::format("lite={} cmd={}", f.handoffs.size(), hof.size()));
    }
    if (p41 != f.first_ps41) {
      ++bad_hint;
      report("hint", SIZE_MAX, "first_ps41", fmt::format("lite={} cmd={}", int64_t(int32_t(f.first_ps41)),
                                                         int64_t(int32_t(p41))));
    }
    if (p41v != f.first_ps41_vs20) {
      ++bad_hint;
      report("hint", SIZE_MAX, "first_ps41_vs20",
             fmt::format("lite={} cmd={}", int64_t(int32_t(f.first_ps41_vs20)), int64_t(int32_t(p41v))));
    }
  }
  // ---- 3. plan results: the templates over the old accesses.
  NdGmBuildCmds(commands, rs.gm);
  struct GmAccess {
    const std::vector<NdGmCmd>* v;
    size_t size() const { return v->size(); }
    const NdGmCmd& at(size_t i) const { return (*v)[i]; }
  };
  const GmAccess old_gm{&rs.gm};
  const NdGmRoles old_roles = NdGmFindRoles(old_gm);
  const size_t old_t1 =
      old_roles.fog != kNdGmNone && old_roles.g823 ? NdFogNextWrite(old_gm, old_roles.fog, old_roles.g823) : kNdGmNone;
  const auto plan_bad = [&](const char* what, const char* field, const std::string& detail) {
    ++bad_plan;
    report(what, SIZE_MAX, field, detail);
  };
  if (f.roles_ok) {  // B4-W, whether or not the fog took it this frame
    ++w.pcmp_rw;
    if (const int e = NdLiteEqRoles(f.roles, old_roles); e >= 0) plan_bad("plan-roles_w", kNdLiteRoleFields[e], "");
    if (f.t1 != old_t1) plan_bad("plan-roles_w", "t1", fmt::format("lite={} cmd={}", NdLiteIdx(f.t1), NdLiteIdx(old_t1)));
  }
  if (nd_fog_ && nd_fog_->lite_frame == submitted_frame) {
    const NdFogState& s = *nd_fog_;
    ++w.pcmp_fog;
    if (const int e = NdLiteEqRoles(s.lite_roles, old_roles); e >= 0) plan_bad("plan-fog", kNdLiteRoleFields[e], "roles");
    if (s.lite_t1 != old_t1) plan_bad("plan-fog", "t1", fmt::format("lite={} cmd={}", NdLiteIdx(s.lite_t1), NdLiteIdx(old_t1)));
    const NdFogDecision d = NdFogDecide(old_gm, old_roles, s.lite_s2f, s.lite_t1f);
    const NdFogDecision& l = s.decision;
    if (d.why != l.why || d.s2 != l.s2 || d.fog != l.fog || d.t1 != l.t1 || d.stage != l.stage ||
        d.mask823 != l.mask823 || d.mask822 != l.mask822 || d.g823 != l.g823)
      plan_bad("plan-fog", "decision",
               fmt::format("lite={}/{}/{}/{}/{}/{:X}/{:X}/{} cmd={}/{}/{}/{}/{}/{:X}/{:X}/{}", NdFogWhyName(l.why),
                           NdLiteIdx(l.s2), NdLiteIdx(l.fog), NdLiteIdx(l.t1), l.stage, l.mask823, l.mask822, l.g823,
                           NdFogWhyName(d.why), NdLiteIdx(d.s2), NdLiteIdx(d.fog), NdLiteIdx(d.t1), d.stage,
                           d.mask823, d.mask822, d.g823));
  }
  if (nd_r3_chain_ && nd_r3_chain_->lite_chk.frame == submitted_frame) {
    const NdR3ChainState& s = *nd_r3_chain_;
    const NdR3ChainState::LiteChk& lc = s.lite_chk;
    ++w.pcmp_chain;
    const NdR3ChainAccess old{&commands, this, nullptr};
    const NdR3ChainAccess lite{&commands, this, &v};
    // The debt decisions, as NdR3ChainPlanFrame makes them (the debts are unchanged since).
    bool pb = NdR3DebtOpen(kNdR3DebtB) && NdR3DebtNeedsPayAtStart(old, s.debt_b.t_generation);
    bool pd = NdR3DebtOpen(kNdR3DebtD) && NdR3DebtNeedsPayAtStart(old, s.debt_d.t_generation);
    bool pe = false;
    const NativeCommand* ef = nullptr;
    if (NdR3DebtOpen(kNdR3DebtE)) {
      const size_t at = NdR3DebtEDischargeAt(old, s.debt_e.key);
      if (at == SIZE_MAX) {
        pe = true;
        if (NdR3DebtOpen(kNdR3DebtD)) pd = true;
      } else {
        ef = View(commands, at);
      }
    }
    if (pb != s.pay_b_at_start || pd != s.pay_d_at_start || pe != s.pay_e_at_start || ef != s.e_first)
      plan_bad("plan-chain", "pay", fmt::format("lite={}{}{}/{} cmd={}{}{}/{}", s.pay_b_at_start ? 1 : 0,
                                                s.pay_d_at_start ? 1 : 0, s.pay_e_at_start ? 1 : 0,
                                                s.e_first ? 1 : 0, pb ? 1 : 0, pd ? 1 : 0, pe ? 1 : 0, ef ? 1 : 0));
    // The templates on both accesses, whether or not the debts are open.
    for (const uint64_t g : {s.debt_b.t_generation, s.debt_d.t_generation})
      if (g && NdR3DebtNeedsPayAtStart(lite, g) != NdR3DebtNeedsPayAtStart(old, g))
        plan_bad("plan-chain", "needs_pay", fmt::format("gen={}", g));
    if (s.debt_e.key.Valid() && NdR3DebtEDischargeAt(lite, s.debt_e.key) != NdR3DebtEDischargeAt(old, s.debt_e.key))
      plan_bad("plan-chain", "e_discharge", "");
    if (lc.d2) {
      ++w.pcmp_d2;
      // D2's window with the plan's `dropped` (a pure copy: no passed_drops).
      const auto dropped = [&](size_t index) {
        if (!lc.d1_trusted) return false;
        const int k = NdR3PlanGWriteDroppedIndex(submitted_frame, Id(commands, index));
        if (k < 0) return false;
        if (lc.r4_p4 && k == 0 && !lc.p4_ownable) return false;
        return true;
      };
      const NdR3RenameScan d2 = NdR3ScanRename(old, lc.d2_start, lc.d2_generation, lc.d2_source, true, dropped);
      if (const int e = NdLiteEqScan(lc.d2_scan, d2); e >= 0)
        plan_bad("plan-chain", kNdLiteScanFields[e],
                 fmt::format("d2 x={} lite={}/{}/{}/{} cmd={}/{}/{}/{}", lc.d2_start, NdLiteIdx(lc.d2_scan.end),
                             lc.d2_scan.end_kind, lc.d2_scan.readers, lc.d2_scan.readers_after, NdLiteIdx(d2.end),
                             d2.end_kind, d2.readers, d2.readers_after));
    }
    if (lc.d3) {
      ++w.pcmp_d3;
      const NdR3HandoffPlan h = NdR3PlanHandoff(old, lc.d3_h, lc.d3_g);
      if (const int e = NdLiteEqHandoff(lc.d3_plan, h); e >= 0)
        plan_bad("plan-chain", kNdLiteHandoffFields[e], fmt::format("d3 h={}", lc.d3_h));
    }
  }
  const bool r4_live = nd_r4_ && nd_r4_->lite_frame == submitted_frame && nd_r4_->bits;
  const bool r4_census = r4_live && (nd_r4_->bits & kNdR4Dry) != 0;
  const bool r4_rename = r4_live && (nd_r4_->bits & kNdR4Rename) != 0;
  rs.r4.resize(n);
  rs.r4_have.assign(n, 0);
  const NdR4Plan old_r4 = NdR4PlanFrame(NdR4Access{&commands, this, &rs.r4, &rs.r4_have, nullptr}, r4_census, r4_rename);
  if (r4_live) {
    ++w.pcmp_r4;
    if (const int e = NdLiteEqR4Plan(nd_r4_->plan, old_r4); e >= 0)
      plan_bad("plan-r4", kNdLiteR4PlanFields[e],
               fmt::format("lite={}/{} cmd={}/{}", kNdR4ReasonNames[std::min<uint32_t>(nd_r4_->plan.reason, kNdR4ReasonCount - 1)],
                           NdLiteIdx(nd_r4_->plan.ps41),
                           kNdR4ReasonNames[std::min<uint32_t>(old_r4.reason, kNdR4ReasonCount - 1)],
                           NdLiteIdx(old_r4.ps41)));
  }
  // ---- 4. negative control: one field of a COPY of the view (the live plans never see it).
  if (const uint32_t neg = REXCVAR_GET(gta4_quest_nd_lite_check_neg)) {
    const uint32_t k = neg == 1 ? rs.neg_ctr++ % kNdLiteNegCount : neg - 2;
    NdLiteView nv = v;
    nv.check = false;
    nv.cmd_fb = 0;
    const size_t at = NdLiteNegApply(nv, k, old_roles.fog, old_roles.g823, old_r4.r20);
    if (at == SIZE_MAX) {
      ++w.neg_na;
    } else {
      ++w.neg_runs;
      const NativeCommand& c = *Cmd(commands, at);
      NdGmCmd gm;
      NdGmBuildOne(c, gm);
      NdR4Cmd r4;
      NdR4BuildOne(c, r4);
      const bool caught = NdLiteEqGm(NdLiteUnpackGm(nv, at), gm) >= 0 ||
                          NdLiteEqR3(NdLiteUnpackR3(nv, at), of.Of(c)) >= 0 ||
                          NdLiteEqR4(NdLiteUnpackR4(nv, at), r4) >= 0 || NdLitePs41Vs20(nv, at) != NdLiteCmdIsPs41(c);
      if (caught) ++w.neg_caught;
      else report("neg-missed", at, kNdLiteNegNames[k], "record");
      if (k == kNdLiteNegG823 || k == kNdLiteNegPs41) {
        ++w.neg_plan_runs;
        bool plan_caught = false;
        if (k == kNdLiteNegG823) {
          plan_caught = NdLiteEqRoles(NdGmFindRoles(NdLiteGmPure{&nv}), old_roles) >= 0;
        } else {
          rs.r4_have.assign(n, 0);
          plan_caught = NdLiteEqR4Plan(NdR4PlanFrame(NdR4Access{&commands, this, &rs.r4, &rs.r4_have, &nv},
                                                     r4_census, r4_rename),
                                       old_r4) >= 0;
        }
        if (plan_caught) ++w.neg_plan_caught;
        else report("neg-missed", at, kNdLiteNegNames[k], "plan");
      }
    }
  }
  // ---- 5. outcome.
  w.bad_rec += bad_rec;
  w.bad_hint += bad_hint;
  w.bad_plan += bad_plan;
  if (bad_rec || bad_hint || bad_plan) rs.distrust = kNdLiteDistrustFrames;
  w.chk_ns += QcpuNowNs() - t0;
}
