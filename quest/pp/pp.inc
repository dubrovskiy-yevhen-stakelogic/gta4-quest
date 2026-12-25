// PP-1: the pre-fence holder pass and the visit's take. Included at the end of quest/ndp/ndp_bind.inc
// (graphics_system.cpp's TU, inside the renderer's namespace); the pure logic is quest/pp/pp_plan.h (host tests
// quest/pp/tests).
//
// WHERE. The pass runs in quest_xr::M61Fence(0) (quest/xr/xr_m61.inc): the recorder's last call before its slot fence
// wait inside the RefreshGuestOutput callback (CompleteActiveNativeFrameSlot after ActivateNativeFrameSlot), through
// the hook NdpP1::PpHook that the first lazy fill registers (quest_xr::M61SetPrePass). graphics_system.cpp / .h are NOT
// edited: a call added in a hot renderer function changes its PGO CFG hash (the first recpre hook did); the only
// renderer-side change is NdpP1Visit's lazy-fill call, which now names NdpP1::PpFill (same arguments, no new branch
// in NdpP1Visit; c0_pgo_check gen / use).
//
// WHAT. The pass reads current_frame_, g_ndp_frame_draws / g_ndp_frame_decl, the lean records, ndp_rec_mats_ (find only:
// no new state object, no MRU write: H4) and shader_registry_generation_; it writes ndp_hold_pool_[k] /
// ndp_hold_states_[k] of the predicted slots (the pool grown as NdpP1Reserve grows it), its tags and its counters.
// No Vulkan command recording and no Vulkan object created or destroyed, no write to a frame command, the P4a table, a
// page, an image or a stamp (O4: pp_off_check.py greps this file). ONE exception, IFWAIT (bit 4) only: its "is the slot
// already free" test is the tracker's non-blocking IsSubmissionComplete = UpdateAndGetCompletedSubmission
// (vulkan_submission_tracker.cpp:103): vkGetFenceStatus on the pending fences, and it CHANGES the tracker's state
// (completed fences popped into fences_reclaimed_, submission_completed_on_gpu_ advanced) -- what the slot fence wait
// right after would do anyway, earlier; recorder thread, the tracker's own thread. Without bit 4 the pass touches no
// fence. The holder is built by the very statements of NdpFillHolder (pinned: pp_off_check.py "build pin").
//
// GtaVkPlay (M1 async, default on: the recorder no longer drains it at the frame's end, m1_async_submit.inc:8-17) may
// still play frame N-1 while this pass runs. It reads nothing the pass writes: the deferred vkCmd* calls carry COPIED
// arguments (stereo_tape.cpp:175-186 FCmd + blob; the closures of PutCall capture copies, stereo_tape.cpp:716-880; the
// right-eye job owns its own tape, stereo_tape.cpp:4143-4160), the M1 tail only ends / submits / publishes
// (m1_async_submit.inc:244-340); the holder pool and its state objects are touched by the recorder only (ndp_bind.inc
// NdpFillHolder / NdpP1Reserve / NdpP1Visit, graphics_system.cpp:23445 in PFT, ndp_live.inc:1419 at teardown); a
// state object's vertex_declaration_resource is CPU data (graphics_system.h:317-323, no Vulkan object), and N-1's own
// commands keep their references until the next clear (m1_async_submit.inc:343-353). Today's PFT already rebuilds the
// same slots inside the same window (after the slot fence, before N-1's tail is joined at N's reservation): the pass
// only moves that rewrite earlier.
//
// gta4_quest_pp 0 (the default): PpFill is one test and today's NdpFillHolder call (with gta4_quest_m61 bit 32 the
// call is timed: fill_ns[walk]); the pass counts the frame and returns. GTA4C pp lines (every 300 passes, cut at a bits
// switch) appear while any bit or bit 32 is on.
REXCVAR_DEFINE_UINT32(gta4_quest_pp, 0, "GTA IV/Graphics/Native Renderer",
                      "PP-1 pre-fence holder pass (works with "
                      "gta4_quest_c_rc bit 1 = P1): 1 PREFILL (build predicted G holders before the slot fence, take "
                      "them by tag), 2 WARM (read only), 4 IFWAIT (skip when the slot is already free), 8 TWIN (O1: "
                      "every take compared with today's build), 16 TWIN_FIX (a differing take uses today's), 32 POISON "
                      "(H7), 64 NEG (O1-neg: 1 of 64 prepared holders corrupted). 0 = today's path")
    .range(0, quest_pp::kKnown)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
// NdpPatchStateFrom (ndp_live.inc) verbatim under the pass's own name (pinned: pp_off_check.py). A second call of the
// local NdpPatchStateFrom made the PGO pre-inliner keep it out of line, which changed NdpFillHolder's IR CFG hash
// (c0_pgo_check gen, first PP-1 build): NdpFillHolder stays its only caller.
template <class State, class Streams, class Targets, class TexSet>
void PpPatchStateFrom(State& st, const Streams& streams, const Targets& targets, const TexSet& texset) {
  NdpPatchStreams(st, streams);
  NdpPatchTargets(st, targets);
  NdpPatchTextures(st, texset);
}
// The material layout's state object the visit's NdpRecMatOf would return, found without creating one or moving the
// MRU (H4): the pass's own MRU, then a scan from the back (NdpRecMatOf's order). Null: none (the slot is not prepared).
template <class Mats, class Material, class Decl>
auto* PpFindMat(const Mats& mats, const quest_ndp::NdpDraw& d, const Material& material, const Decl* decl,
                uint32_t registry, uint32_t& idx, uint32_t& mru) {
  if (mru < mats.size() && NdpRecMatMatches(*mats[mru], d, material, decl, registry)) {
    idx = mru;
    return mats[mru].get();
  }
  for (size_t i = mats.size(); i-- > 0;)
    if (NdpRecMatMatches(*mats[i], d, material, decl, registry)) {
      idx = mru = uint32_t(i);
      return mats[i].get();
    }
  return static_cast<decltype(mats[0].get())>(nullptr);
}
// H9: the owning references a holder still holds before the pass destroys it (raw ResourceRefs and null fields count 0).
template <class C>
uint32_t PpOwning(const C& h) {
  uint32_t n = 0;
  const auto ref = [&n](const auto& r) { n += (r.get() && r.owning()) ? 1u : 0u; };
  const auto sp = [&n](const auto& p) { n += p ? 1u : 0u; };
  ref(h.shader_state);
  ref(h.pipeline_state);
  ref(h.index_buffer);
  for (const auto& r : h.vertex_buffers) ref(r);
  for (const auto& r : h.textures) ref(r);
  sp(h.environmental_data);
  sp(h.fire_trace);
  sp(h.bulb_trace);
  sp(h.phone_trace);
  sp(h.tv_trace);
  sp(h.resolve_destination);
  sp(h.depth_handoff_source);
  sp(h.present_source);
  sp(h.postfx_half_scene);
  sp(h.temporal_instance);
  sp(h.temporal_prefilter);
  sp(h.synchronous);
  sp(h.quest_pins);
  sp(h.room_light_input_bindings);
  sp(h.quest_nd_light);
  return n;
}
// O1: a prepared holder (a, its state sa) against today's build into the same slot (b, sb) -- every field NdpFillHolder
// writes, the binding results a fresh command carries (P1FieldDiff: both must still be the constructor's) and the state
// object's contents (the memo and the recorder memos excluded: written only on snapshots). A bit per group.
template <class C, class S>
uint32_t PpDiff(const C& a, const S& sa, const C& b, const S& sb) {
  uint32_t bad = 0;
  const auto f = [&bad](bool differ, uint32_t bit) { bad |= differ ? bit : 0u; };
  f(a.type != b.type || a.bytes.size() != b.bytes.size() ||
        (a.bytes.size() && std::memcmp(a.bytes.data(), b.bytes.data(), a.bytes.size()) != 0),
    1u);
  f(!(a.lighting == b.lighting) || a.light_trace_id != b.light_trace_id ||
        a.light_trace_technique != b.light_trace_technique || a.light_trace_mode != b.light_trace_mode,
    2u);
  bool tex = a.used_texture_mask != b.used_texture_mask ||
             std::memcmp(a.texture_fetches.data(), b.texture_fetches.data(), sizeof(a.texture_fetches)) != 0;
  for (size_t s = 0; s < a.textures.size(); ++s) tex = tex || a.textures[s].get() != b.textures[s].get();
  f(tex, 4u);
  bool buf = a.index_buffer.get() != b.index_buffer.get();
  for (size_t s = 0; s < a.vertex_buffers.size(); ++s) buf = buf || a.vertex_buffers[s].get() != b.vertex_buffers[s].get();
  f(buf, 8u);
  f(!(a.fixed_function_state == b.fixed_function_state) ||
        a.captured_fixed_function_state_hash != b.captured_fixed_function_state_hash ||
        a.recorded_fixed_function_state_hash != b.recorded_fixed_function_state_hash,
    16u);
  f(std::memcmp(a.snapshot_render_targets.data(), b.snapshot_render_targets.data(), sizeof(a.snapshot_render_targets)) !=
            0 ||
        std::memcmp(&a.snapshot_depth_stencil, &b.snapshot_depth_stencil, sizeof(a.snapshot_depth_stencil)) != 0,
    32u);
  f(a.render_phase != b.render_phase || a.render_phase_object != b.render_phase_object ||
        a.dirty_components != b.dirty_components ||
        uint64_t(a.quest_draw_key.targets) != uint64_t(b.quest_draw_key.targets) ||
        uint64_t(a.quest_draw_key.fixed) != uint64_t(b.quest_draw_key.fixed) ||
        uint64_t(a.quest_draw_key.material) != uint64_t(b.quest_draw_key.material) ||
        uint64_t(a.quest_draw_key.texset) != uint64_t(b.quest_draw_key.texset) ||
        uint64_t(a.quest_draw_key.streamset) != uint64_t(b.quest_draw_key.streamset),
    64u);
  f(a.pipeline_state.get() != b.pipeline_state.get() || a.pipeline_memo_signature != b.pipeline_memo_signature ||
        a.texture_inputs_signature != b.texture_inputs_signature || a.quest_lean_record != b.quest_lean_record,
    128u);
  f(quest_ndp::P1FieldDiff(a, b) != 0, 256u);
  f(sa.textures != sb.textures ||
        std::memcmp(sa.render_targets.data(), sb.render_targets.data(), sizeof(sa.render_targets)) != 0 ||
        std::memcmp(sa.vertex_streams.data(), sb.vertex_streams.data(), sizeof(sa.vertex_streams)) != 0 ||
        sa.pixel_shader != sb.pixel_shader || sa.vertex_shader != sb.vertex_shader ||
        sa.pixel_shader_resource != sb.pixel_shader_resource ||
        sa.vertex_shader_resource != sb.vertex_shader_resource || sa.vertex_declaration != sb.vertex_declaration ||
        sa.vertex_declaration_resource.get() != sb.vertex_declaration_resource.get() ||
        std::memcmp(&sa.depth_stencil, &sb.depth_stencil, sizeof(sa.depth_stencil)) != 0 ||
        sa.depth_stencil_trace_wrapper != sb.depth_stencil_trace_wrapper ||
        sa.depth_stencil_trace_caller != sb.depth_stencil_trace_caller || sa.index_buffer != sb.index_buffer ||
        sa.version != sb.version,
    512u);
  return bad;
}
}  // namespace

// The M61Fence hook (quest_xr, recorder thread only): phase 0 = right before the slot fence wait (the pass), 1 = the
// wait passed (fence_left of a pass that ran).
void Gta4NativeGraphicsSystem::NdpP1::PpHook(void* ctx, uint32_t phase, uint32_t slot) noexcept {
  Gta4NativeGraphicsSystem& gs = *static_cast<Gta4NativeGraphicsSystem*>(ctx);
  if (!gs.ndp_p1_) return;  // (released with the device objects: registered again by the next P1 fill)
  NdpP1& p1 = *gs.ndp_p1_;
  if (phase == 0) {
    p1.PpPass(gs, slot);
    return;
  }
  quest_pp::State& s = p1.pp;
  if (s.pass_end_ns) {
    s.win.Fence(int64_t(QcpuNowNs()) - s.pass_end_ns);
    s.pass_end_ns = 0;
  }
}

// The previous pass's frame is over (its PFT and record ran): waste, and the poison hits -- a slot its PFT call used
// as a pool source (P1UseOf == slot) that still carries the poison mark was read without a build.
void Gta4NativeGraphicsSystem::NdpP1::PpSettle(Gta4NativeGraphicsSystem& gs) {
  quest_pp::State& s = pp;
  if (s.pass_ran && s.prepared > s.taken) s.win.waste += s.prepared - s.taken;
  if (s.poisoned) {
    if (gs.ndp_bind_serial_ == s.pass_serial && gs.ndp_p1_pft_) {
      const uint32_t n = std::min<uint32_t>(gs.ndp_hold_used_, uint32_t(gs.ndp_hold_pool_.size()));
      for (uint32_t k = 0; k < n; ++k)
        if (quest_ndp::P1UseOf(slots.StateOf(k)) == quest_ndp::kPuSlot &&
            gs.ndp_hold_pool_[k].quest_lean_record == quest_pp::kPoisonMark)
          ++s.win.poison_hits;
    }
    s.poisoned = false;
  }
  s.pass_ran = false;
  s.prepared = s.taken = 0;
}

void Gta4NativeGraphicsSystem::NdpP1::PpLog(bool cut) {
  quest_pp::State& s = pp;
  if (s.win.open && s.win.frames && (s.win.bits || s.win.fill_walk_n || s.win.ran)) NdpLog(s.win.Line(++s.w, cut));
  s.win.Clear();
}

// The pass (recorder, M61Fence(0) of the RefreshGuestOutput callback).
void Gta4NativeGraphicsSystem::NdpP1::PpPass(Gta4NativeGraphicsSystem& gs, uint32_t slot) {
  using namespace quest_ndp;
  quest_pp::State& s = pp;
  s.pass_end_ns = 0;
  // (a second slot wait of the same frame -- CompleteSecondaryNativeFrameSlot on a one-slot frame: nothing new)
  if (s.call_serial == g_ndp_swap_serial) {
    ++s.win.skip[quest_pp::kSkDup];
    return;
  }
  s.call_serial = g_ndp_swap_serial;
  PpSettle(gs);
  uint32_t bits = REXCVAR_GET(gta4_quest_pp) & quest_pp::kKnown;
  if (!(bits & quest_pp::kTwin)) bits &= ~uint32_t(quest_pp::kNeg);  // (NEG never corrupts a holder no twin checks)
  if (s.win.open && (s.win.frames >= quest_pp::kWindow || s.win.bits != bits)) PpLog(s.win.bits != bits);
  if (!s.win.open) {
    s.win.open = true;
    s.win.bits = bits;
  }
  ++s.win.frames;
  s.bits = bits;
  s.tags.NewPass(quest_pp::g_pft_calls);  // every older tag dies; the new ones are for the next PFT call only
  if (!(bits & (quest_pp::kPrefill | quest_pp::kWarm))) {
    ++s.win.skip[quest_pp::kSkOff];
    return;
  }
  if (!g_ndp_frame_tex) {
    ++s.win.skip[quest_pp::kSkNoTex];
    return;
  }
  if (!(g_ndp_rc_r & kRcP1)) {  // (NdpPftBegin reads the same latch: PFT runs before this frame's rc latch)
    ++s.win.skip[quest_pp::kSkNoP1];
    return;
  }
  if (gs.ndp_bind_serial_ == g_ndp_swap_serial) {  // (this frame's PFT already ran: a wait outside the callback)
    ++s.win.skip[quest_pp::kSkDone];
    return;
  }
  if ((bits & quest_pp::kIfWait) && slot == gs.active_frame_slot_ && gs.submission_tracker_ &&
      gs.command_buffer_submission_ && gs.submission_tracker_->IsSubmissionComplete(gs.command_buffer_submission_)) {
    ++s.win.skip[quest_pp::kSkNoWait];
    return;
  }
  const uint64_t t0 = QcpuNowNs(), c0 = QcpuThreadCpuNs();
  PpWalk(gs, bits);  // (its time: pass_ns / pass_cpu_ns of GTA4C pp; no cpu_buckets bucket, PGO: kRecCount stays)
  s.pass_serial = g_ndp_swap_serial;
  s.pass_ran = true;
  ++s.win.ran;
  const uint64_t t1 = QcpuNowNs();
  s.win.pass_ns += t1 - t0;
  s.win.pass_cpu_ns += QcpuThreadCpuNs() - c0;
  s.pass_end_ns = int64_t(t1);
}

void Gta4NativeGraphicsSystem::NdpP1::PpWalk(Gta4NativeGraphicsSystem& gs, uint32_t bits) {
  using namespace quest_ndp;
  quest_pp::State& s = pp;
  quest_pp::Window& w = s.win;
  if (bits & quest_pp::kPoison) PpPoison(gs, bits);
  s.seen.Reset();
  const uint32_t registry = gs.shader_registry_generation_.load(std::memory_order_relaxed);
  const size_t nd = g_ndp_frame_draws.size();
  uint32_t used = 0;
  const NativeCommand* prev = nullptr;
  const size_t n = gs.current_frame_.size();
  for (size_t ci = 0; ci < n; ++ci) {
    const NativeCommand& cmd = gs.CmdC(ci);
    const NativeCommand* const opener = prev;
    prev = &cmd;
    if (cmd.type == CommandType::kDrawIndexedPrimitive || cmd.type == CommandType::kDrawPrimitive ||
        cmd.type == CommandType::kDrawPrimitiveUp) {
      // (an expanded draw: its texture set gets an in-frame source in the walk -- a later holder of it aliases)
      if (cmd.quest_draw_key.texset) s.seen.Insert(uint64_t(cmd.quest_draw_key.texset));
      continue;
    }
    if (cmd.type != kQuestNdpCarrierCommand || !(cmd.quest_ndp_flags & kNdpCarrierTex)) continue;
    const bool g = (cmd.quest_ndp_flags & kNdpCarrierG) != 0;
    ++w.carriers;
    w.gcarriers += g;
    const uint32_t first = cmd.quest_ndp_first, count = cmd.quest_ndp_count;
    if (first > nd || count > nd - first) continue;
    quest_pp::Opener o;
    o.split = opener && opener->type == kQuestNdpCarrierCommand && (opener->quest_ndp_flags & kNdpCarrierG) && g;
    o.ok = opener && opener->type == CommandType::kDrawIndexedPrimitive && opener->pipeline_state;
    if (o.ok && !o.split)
      o.key = BindKeyOf(opener->used_texture_mask, uint64_t(opener->quest_draw_key.texset), opener->used_texture_mask,
                        opener->texture_inputs_signature);
    const bool lazy = quest_pp::LazyCarrier(true, g, (cmd.quest_ndp_flags & kNdpCarrierMirror) != 0,
                                            (cmd.quest_ndp_flags & kNdpCarrierOdd) != 0);
    w.natives += count;
    s.scratch.clear();
    const auto facts = [&gs, first](uint32_t j) {
      quest_pp::Native f;
      const NdpDraw& d = g_ndp_frame_draws[first + j];
      const QuestLeanDraw* const lean = gs.NdpRecordOf(d);
      if (!lean) return f;
      f.record = true;
      const uint32_t u = lean->material->used_texture_mask;
      f.key = BindKeyOf(u | ((d.flags & kFlagVsTex) ? 1u : 0u), uint64_t(lean->texset->id), u, d.tex_sig);
      f.texset = uint64_t(lean->texset->id);
      f.keep = NdpDeclKeep(d) != nullptr;
      return f;
    };
    quest_pp::SimCarrier(o, count, facts, used, s.scratch);
    w.reserve += s.scratch.size();
    for (const quest_pp::NewSrc& ns : s.scratch) {
      const uint32_t di = first + ns.j;
      const NdpDraw& d = g_ndp_frame_draws[di];
      const QuestLeanDraw& lean = *gs.NdpRecordOf(d);
      const bool fresh = s.seen.Insert(uint64_t(lean.texset->id));
      if (!lazy) continue;  // (an eager slot: the carrier's visit fills it)
      ++w.lazy;
      if (!fresh) continue;  // (predicted alias: the texture set has an in-frame source by then)
      ++w.pred;
      if (bits & quest_pp::kWarm) PpWarm(gs, d, lean);
      if (bits & quest_pp::kPrefill) PpPrepare(gs, ns.k, di, d, lean, registry, bits);
    }
  }
  w.seen_full += s.seen.full;
  s.used_pred = used;
}

// WARM: the lines the slot's visit reads first (the record and its interns, the P4a pair of its set). Prefetch only.
void Gta4NativeGraphicsSystem::NdpP1::PpWarm(Gta4NativeGraphicsSystem& gs, const quest_ndp::NdpDraw& d,
                                             const QuestLeanDraw& lean) {
  __builtin_prefetch(&lean);
  __builtin_prefetch(lean.material);
  __builtin_prefetch(lean.texset);
  __builtin_prefetch(lean.streams);
  __builtin_prefetch(lean.fixed);
  __builtin_prefetch(lean.targets);
  if (!lean.texset->stages.empty()) __builtin_prefetch(lean.texset->stages.data());
  if (gs.quest_lean_bind_table_.size() == kQuestLeanBindEntries) {
    const size_t base = QuestLeanBindBase<kQuestLeanBindEntries>(uint64_t(lean.texset->id));
    __builtin_prefetch(&gs.quest_lean_bind_table_[base]);
    __builtin_prefetch(&gs.quest_lean_bind_table_[base + 1]);
  }
  (void)d;
  ++pp.win.warm;
}

// POISON (H7): every pool slot is a fresh command carrying the mark; the next pass counts the used ones still marked.
void Gta4NativeGraphicsSystem::NdpP1::PpPoison(Gta4NativeGraphicsSystem& gs, uint32_t bits) {
  quest_pp::State& s = pp;
  for (NativeCommand& h : gs.ndp_hold_pool_) {
    if (bits & quest_pp::kTwin) s.win.stale_owning += PpOwning(h);
    std::destroy_at(&h);
    std::construct_at(&h);
    h.quest_lean_record = quest_pp::kPoisonMark;
  }
  s.win.poison += gs.ndp_hold_pool_.size();
  s.poisoned = true;
}

// One predicted slot: NdpFillHolder's build of native `di` into pool slot k (the pass's registry generation and its
// find-only state object), then the tag.
void Gta4NativeGraphicsSystem::NdpP1::PpPrepare(Gta4NativeGraphicsSystem& gs, uint32_t k, uint32_t di,
                                                const quest_ndp::NdpDraw& d, const QuestLeanDraw& lean,
                                                uint32_t registry, uint32_t bits) {
  quest_pp::State& ps = pp;
  const std::shared_ptr<const void>* const keep = NdpDeclKeep(d);
  if (!keep) return;  // (never: SimCarrier gave no slot without one)
  const uint64_t t0 = QcpuNowNs();
  const QuestLeanMaterial& material = *lean.material;
  const QuestLeanStreamSet& streams = *lean.streams;
  const QuestLeanTargets& targets = *lean.targets;
  const QuestLeanFixed& fixed = *lean.fixed;
  const QuestLeanTextureSet& texset = *lean.texset;
  const QuestLeanLighting& lighting = *lean.lighting;
  uint32_t mat_idx = 0;
  NdpRecMat* const m = PpFindMat(gs.ndp_rec_mats_, d, material, static_cast<const NativeVertexDeclaration*>(keep->get()),
                                 registry, mat_idx, ps.mat_mru);
  if (!m) {
    ++ps.win.nomat;
    return;
  }
  while (gs.ndp_hold_pool_.size() <= k) {  // (NdpP1Reserve's growth, earlier: the walk then finds the slot)
    gs.ndp_hold_pool_.emplace_back();
    gs.ndp_hold_states_.emplace_back();
  }
  if ((bits & quest_pp::kTwin) && !(bits & quest_pp::kPoison)) ps.win.stale_owning += PpOwning(gs.ndp_hold_pool_[k]);
  // ---- pp-build-begin (pinned: NdpFillHolder's statements, pp_off_check.py) ----
  NativePipelineState& st = gs.ndp_hold_states_[k];
  st = *m->state;
  PpPatchStateFrom(st, streams, targets, texset);
  // A freshly constructed command (as the expansion pool's RecycleInPlace leaves one): every binding output, temporal,
  // resolve, handoff, present and post-fx field is the constructor's.
  NativeCommand& h = gs.ndp_hold_pool_[k];
  std::destroy_at(&h);
  std::construct_at(&h);
  h.type = CommandType::kDrawIndexedPrimitive;
  {
    DrawIndexedPrimitiveCommand draw{};
    draw.device = lean.device;
    draw.light_trace_id = lighting.light_trace_id;
    draw.light_trace_technique = lighting.light_trace_technique;
    draw.light_trace_mode = lighting.light_trace_mode;
    draw.primitive_type = lean.args[0];
    draw.base_vertex = int32_t(lean.args[1]);
    draw.start_index = lean.args[2];
    draw.index_count = lean.args[3];
    draw.primitive_restart_enabled = lean.args[4];
    draw.primitive_restart_index = lean.args[5];
    draw.caller = lean.args[6];
    draw.origin_flags = lean.args[7];
    draw.command_list = lean.args[8];
    draw.draw_id = lean.wide_arg;
    draw.lighting = lighting.lighting;
    h.bytes.resize(sizeof(draw));
    std::memcpy(h.bytes.data(), &draw, sizeof(draw));
  }
  h.lighting = lighting.lighting;
  h.light_trace_id = lighting.light_trace_id;
  h.light_trace_technique = lighting.light_trace_technique;
  h.light_trace_mode = lighting.light_trace_mode;
  // As QuestLeanExpandRecord (lean_builder.inc: the used mask, then the texset's stages' fetch words and resources).
  h.used_texture_mask = material.used_texture_mask;
  for (const QuestLeanTextureSet::Stage& stage : texset.stages) {
    if (stage.stage >= kTextureStageCount) continue;
    xenos::xe_gpu_texture_fetch_t& fetch = h.texture_fetches[stage.stage];
    fetch.dword_0 = stage.fetch[0];
    fetch.dword_1 = stage.fetch[1];
    fetch.dword_2 = stage.fetch[2];
    fetch.dword_3 = stage.fetch[3];
    fetch.dword_4 = stage.fetch[4];
    fetch.dword_5 = stage.fetch[5];
    if (stage.resource) h.textures[stage.stage] = ResourceRef<NativeTextureResource>::Raw(stage.resource);
  }
  for (uint32_t mask = streams.compact ? streams.compact_present : (uint32_t{1} << kVertexStreamCount) - 1; mask;
       mask &= mask - 1) {
    const uint32_t s = uint32_t(std::countr_zero(mask));
    if (const NativeBufferResource* resource = streams.streams[s].resource)
      h.vertex_buffers[s] = ResourceRef<NativeBufferResource>::Raw(resource);
  }
  if (streams.index_resource) h.index_buffer = ResourceRef<NativeBufferResource>::Raw(streams.index_resource);
  h.fixed_function_state = fixed.state;
  h.captured_fixed_function_state_hash = fixed.captured_hash;
  h.recorded_fixed_function_state_hash = fixed.recorded_hash;
  for (uint32_t t = 0; t < kRenderTargetCount; ++t) h.snapshot_render_targets[t] = targets.descriptors[t];
  h.snapshot_depth_stencil = targets.descriptors[kRenderTargetCount];
  h.render_phase = RenderPhase(d.phase);  // (= the worker's phase stack top: the admission's gate 6)
  h.render_phase_object = d.phase_object;
  h.dirty_components = lean.dirty_components;
  h.quest_draw_key = {targets.id, fixed.id, material.id, texset.id, streams.id};
  h.pipeline_state = ResourceRef<NativePipelineState>::Raw(&st);
  h.pipeline_memo_signature = (d.flags & quest_ndp::kFlagHashOn) ? fixed.memo_signature : 0;
  h.texture_inputs_signature = d.tex_sig;
  // ---- pp-build-end ----
  quest_pp::Tag tag;
  if ((bits & quest_pp::kNeg) && ps.neg_tick++ % quest_pp::kNegEvery == 0) {  // O1-neg: the twin must see this one
    h.pipeline_memo_signature ^= quest_pp::kNegFlip;
    ++ps.win.neg;
    tag.neg = true;
  }
  tag.di = di;
  tag.lean = &lean;
  tag.registry = registry;
  tag.serial = g_ndp_swap_serial;
  tag.mat = m;
  tag.mat_idx = mat_idx;
  tag.mat_life = gs.ndp_rec_mats_[mat_idx];
  ps.tags.Set(k, tag);
  ++ps.prepared;
  ++ps.win.prefill;
  ps.win.fill_pass_ns += QcpuNowNs() - t0;
  ++ps.win.fill_pass_n;
}

// The visit's lazy fill (NdpP1Visit, PFT): the prepared holder when its tag holds, else today's NdpFillHolder. The
// first call registers the pass hook.
int32_t Gta4NativeGraphicsSystem::NdpP1::PpFill(Gta4NativeGraphicsSystem& gs, const quest_ndp::NdpDraw& d,
                                                const QuestLeanDraw& lean, int32_t at, uint32_t registry_at) {
  NdpP1& p1 = *gs.ndp_p1_;
  quest_pp::State& s = p1.pp;
  if (!s.hooked) [[unlikely]] {
    s.hooked = true;
    quest_xr::M61SetPrePass(&NdpP1::PpHook, &gs);
  }
  const uint32_t bits = s.bits;
  if (!bits && !(g_m61_bits_r & m61r::kBitWalk)) [[likely]] return gs.NdpFillHolder(d, lean, at, registry_at);
  if ((bits & quest_pp::kPrefill) && at >= 0) {
    const uint32_t k = uint32_t(at);
    quest_pp::Want want;
    want.di = uint32_t(&d - g_ndp_frame_draws.data());
    want.lean = &lean;
    want.registry = registry_at;
    want.serial = g_ndp_swap_serial;
    want.pft = quest_pp::g_pft_calls;
    uint8_t why = s.tags.Take(k, want);
    if (why == quest_pp::kOk) {
      const quest_pp::Tag& t = *s.tags.At(k);
      if (!quest_pp::MatHolds(t, t.mat_idx < gs.ndp_rec_mats_.size() ? gs.ndp_rec_mats_[t.mat_idx].get() : nullptr))
        why = quest_pp::kStaleMat;
      // pp-take-recheck: the copied state object still matches this draw (NdpRecMatOf's own test, at the visit's
      // registry generation) -- on top of the weak reference and the index
      else if (const std::shared_ptr<const void>* const keep = NdpDeclKeep(d);
               !keep || !NdpRecMatMatches(*gs.ndp_rec_mats_[t.mat_idx], d, *lean.material,
                                          static_cast<const NativeVertexDeclaration*>(keep->get()), registry_at))
        why = quest_pp::kStaleMat;
    }
    if (why == quest_pp::kOk) {
      ++s.taken;
      ++s.win.take;
      if (bits & quest_pp::kTwin) p1.PpTwin(gs, d, lean, k, registry_at, bits, s.tags.At(k)->neg);
      return at;
    }
    ++s.win.stale[why];
    ++s.win.miss;
    if (why == quest_pp::kStaleTag) {  // (a shifted chain: every later slot of the frame misses -- see where it began)
      ++s.win.tag_pos[quest_pp::PosBin(k, s.used_pred)];
      if (s.tag_serial != g_ndp_swap_serial) {
        s.tag_serial = g_ndp_swap_serial;
        ++s.win.tag_frames;
      }
    }
  }
  const uint64_t t0 = QcpuNowNs();
  const int32_t r = gs.NdpFillHolder(d, lean, at, registry_at);
  s.win.fill_walk_ns += QcpuNowNs() - t0;
  ++s.win.fill_walk_n;
  return r;
}

// O1 (TWIN): today's NdpFillHolder into the same slot, compared with the prepared holder; equal = today's kept (the
// same bytes), different = twin_bad, and the prepared one is restored unless TWIN_FIX -- or unless NEG corrupted it
// (`neg`: the corrupted holder is never recorded, pp=73 included).
void Gta4NativeGraphicsSystem::NdpP1::PpTwin(Gta4NativeGraphicsSystem& gs, const quest_ndp::NdpDraw& d,
                                             const QuestLeanDraw& lean, uint32_t k, uint32_t registry_at,
                                             uint32_t bits, bool neg) {
  quest_pp::State& s = pp;
  NativeCommand& h = gs.ndp_hold_pool_[k];
  NativePipelineState& st = gs.ndp_hold_states_[k];
  const NativeCommand prepared(h);
  const NativePipelineState prepared_st(st);
  if (gs.NdpFillHolder(d, lean, int32_t(k), registry_at) < 0) {  // (never: the tag says the keep exists)
    if (!neg) {
      h = prepared;
      st = prepared_st;
    }
    ++s.win.twin_bad;
    return;
  }
  ++s.win.twin;
  const uint32_t bad = PpDiff(prepared, prepared_st, h, st);
  if (!bad) return;
  ++s.win.twin_bad;
  if (s.twin_logs < 16) {
    ++s.twin_logs;
    NdpLog(fmt::format("GTA4C pp-twin slot={} bad={:#x} di={} texset={} memo={:x}/{:x} used={:08X}/{:08X}", k, bad,
                       uint32_t(&d - g_ndp_frame_draws.data()), uint64_t(h.quest_draw_key.texset),
                       prepared.pipeline_memo_signature, h.pipeline_memo_signature, prepared.used_texture_mask,
                       h.used_texture_mask));
  }
  if (!(bits & quest_pp::kTwinFix) && !neg) {
    h = prepared;
    st = prepared_st;
  }
}
