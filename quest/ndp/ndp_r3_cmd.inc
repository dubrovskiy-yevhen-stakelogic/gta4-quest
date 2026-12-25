// Track C C-0 step 3 slice R3 (as built): the production CmdFrame of the Lite planner cores (quest/ndp/ndp_r3.h).
// Included by quest/ndp/ndp_items_shadow.inc (inside namespace rex::graphics::gta4_native; graphics_system.cpp gets no
// new line), right before NdpItemsShadowCheck, the one caller of SeqDump (at the file's end).
//
// NdpR3CmdFrame is declared in the class by NDP_VIEW_ACCESSORS (quest/ndp/ndp_view.h): a nested class, so it reads the
// renderer's private accessors (View), current_frame_ and nd_lite_view_ without a new member function. Every accessor
// body is the very expression the old loops read off the command (`c`), pinned by quest/ndp/tests/r3_core_check.py: so
// core<NdpR3CmdFrame> is the old loop after the check's substitutions (body-equal), and NdpLiteFrame<NdpR3CmdFrame>
// asks it the facts NdCmdLite does not hold (Cmd on the match).
//
// PART B: no core is called. Instantiate() (an inline member, never odr-used: no code) instantiates every core with
// both accesses so the NDK compile checks them; the old bodies stay untouched until R9 swaps them for the cores and
// folds the copies at the post-C-0 PGO re-take (c0_pgo_check.py obj: no old function changes for this file but
// NdpItemsShadowCheck's one added call of SeqDump). SeqDump (the command-sequence dump, asked by the request file
// ndp_r3_seq_request) is the one function here the renderer calls; it reads the accessors, not a core.

static_assert(kRenderTargetCount == quest_r3::kNdpRtCount, "R3: NdCmdLite keys hold 4 render targets");
// K24's switch names NdpType: CommandType's own codes
static_assert(uint32_t(quest_r3::NdpType::kDrawPrimitive) == uint32_t(CommandType::kDrawPrimitive) &&
                  uint32_t(quest_r3::NdpType::kDrawPrimitiveUp) == uint32_t(CommandType::kDrawPrimitiveUp) &&
                  uint32_t(quest_r3::NdpType::kDrawIndexedPrimitive) == uint32_t(CommandType::kDrawIndexedPrimitive) &&
                  uint32_t(quest_r3::NdpType::kResolve) == uint32_t(CommandType::kResolve) &&
                  uint32_t(quest_r3::NdpType::kClear) == uint32_t(CommandType::kClear) &&
                  uint32_t(quest_r3::NdpType::kRenderPhaseMarker) == uint32_t(CommandType::kRenderPhaseMarker) &&
                  uint32_t(quest_r3::NdpType::kDepthSurfaceHandoff) == uint32_t(CommandType::kDepthSurfaceHandoff),
              "R3: NdpType = CommandType's codes");
// K12's reason codes are NdR3PlanPrepare's
static_assert(uint32_t(quest_r3::kNdpR3PlanOk) == uint32_t(kNdR3PlanOk) &&
                  uint32_t(quest_r3::kNdpR3PlanNoPs41) == uint32_t(kNdR3PlanNoPs41) &&
                  uint32_t(quest_r3::kNdpR3PlanNoDs) == uint32_t(kNdR3PlanNoDs) &&
                  uint32_t(quest_r3::kNdpR3PlanState) == uint32_t(kNdR3PlanState) &&
                  uint32_t(quest_r3::kNdpR3PlanNoP4) == uint32_t(kNdR3PlanNoP4) &&
                  uint32_t(quest_r3::kNdpR3PlanBetween) == uint32_t(kNdR3PlanBetween),
              "R3: K12's reason codes");

struct Gta4NativeGraphicsSystem::NdpR3CmdFrame {
  const Gta4NativeGraphicsSystem* gs = nullptr;
  const std::vector<NativeCommand*>* list = nullptr;  // a planner's passed list; nullptr: current_frame_

  // (C, the binding every accessor reads through, is pinned too) [r3 accessors]
  const NativeCommand& C(size_t i) const { return list ? *View(*list, i) : gs->View(i); }
  size_t size() const { return list ? list->size() : gs->current_frame_.size(); }
  bool Present(size_t i) const { return list ? View(*list, i) != nullptr : true; }
  bool IsDraw(size_t i) const {
    const NativeCommand& c = C(i);
    return c.type == CommandType::kDrawPrimitive || c.type == CommandType::kDrawPrimitiveUp ||
           c.type == CommandType::kDrawIndexedPrimitive;
  }
  bool IsClear(size_t i) const {
    const NativeCommand& c = C(i);
    return c.type == CommandType::kClear;
  }
  bool IsResolve(size_t i) const {
    const NativeCommand& c = C(i);
    return c.type == CommandType::kResolve;
  }
  bool IsHandoff(size_t i) const {
    const NativeCommand& c = C(i);
    return c.type == CommandType::kDepthSurfaceHandoff;
  }
  bool HasPs(size_t i) const {
    const NativeCommand& c = C(i);
    return bool(c.pipeline_state);
  }
  bool PsIs(size_t i, uint64_t h) const {
    const NativeCommand& c = C(i);
    return c.pipeline_state && c.pipeline_state->pixel_shader_resource &&
           c.pipeline_state->pixel_shader_resource->hash == h;
  }
  bool IsFinalCompositeDraw(size_t i) const {
    const NativeCommand& c = C(i);
    return NdIsFinalCompositeDraw(c);
  }
  bool IsD1Ps41(size_t i) const {
    const NativeCommand& c = C(i);
    return NdLiteCmdIsD1Ps41(c);
  }
  bool IsPs41Vs20(size_t i) const {
    const NativeCommand& c = C(i);
    return NdLiteCmdIsPs41(c);
  }
  quest_r3::NdpSurf Depth(size_t i) const {
    const NativeCommand& c = C(i);
    const SurfaceDescriptor& d = c.pipeline_state->depth_stencil;
    return {d.handle, d.address};
  }
  quest_r3::NdpSurf Rt(size_t i, uint32_t k) const {
    const NativeCommand& c = C(i);
    const SurfaceDescriptor& d = c.pipeline_state->render_targets[k];
    return {d.handle, d.address};
  }
  uint32_t TexStages(size_t i) const {
    const NativeCommand& c = C(i);
    return uint32_t(c.textures.size());
  }
  uint32_t UsedMask(size_t i) const {
    const NativeCommand& c = C(i);
    return c.used_texture_mask;
  }
  bool TexUsed(size_t i, uint32_t st) const {
    const NativeCommand& c = C(i);
    return (c.used_texture_mask >> st & 1u) && c.textures[st];
  }
  uint64_t TexGen(size_t i, uint32_t st) const {
    const NativeCommand& c = C(i);
    return c.textures[st]->generation;
  }
  template <class IsAlias>
  bool AliasAt(size_t i, uint32_t st, const IsAlias& is_alias) const {
    const NativeCommand& c = C(i);
    const auto& t = c.textures[st];
    return t && t->packed_depth_source && is_alias(t->generation);
  }
  bool ResolveBytesOk(size_t i) const {
    const NativeCommand& c = C(i);
    return c.bytes.size() >= sizeof(ResolveCommand);
  }
  quest_r3::NdpSurf ResolveSrc(size_t i) const {
    const NativeCommand& c = C(i);
    ResolveCommand r;
    std::memcpy(&r, c.bytes.data(), sizeof(r));
    return {r.source.handle, r.source.address};
  }
  uint32_t ResolveNormFlags(size_t i) const {
    const NativeCommand& c = C(i);
    ResolveCommand r;
    std::memcpy(&r, c.bytes.data(), sizeof(r));
    return NormalizeResolveSampleFlags(r.flags, r.source.sample_type);
  }
  bool HasResolveDest(size_t i) const {
    const NativeCommand& c = C(i);
    return bool(c.resolve_destination);
  }
  uint64_t ResolveDestGen(size_t i) const {
    const NativeCommand& c = C(i);
    return c.resolve_destination->generation;
  }
  NdGmCmd Gm(size_t i) const { return NdLiteUnpackGm(*gs->nd_lite_view_, i); }
  bool TemporalComposite(size_t i) const {
    const NativeCommand& c = C(i);
    return bool(c.temporal_composite_mode);
  }
  bool StencilOn(size_t i) const {
    const NativeCommand& c = C(i);
    return bool(c.fixed_function_state.stencil_enable);
  }
  uint64_t StencilKey(size_t i) const {
    const NativeCommand& c = C(i);
    const NativeFixedFunctionState& f = c.fixed_function_state;
    return uint64_t(f.stencil_function & 0xFu) << 32 | uint64_t(f.stencil_mask & 0xFFu) << 24 |
           uint64_t(f.stencil_write_mask & 0xFFu) << 16 | uint64_t(f.stencil_reference & 0xFFu) << 8 |
           (f.stencil_pass & 0xFu) << 4 | (f.two_sided_stencil ? 1u : 0u);
  }
  uint32_t Type(size_t i) const {
    const NativeCommand& c = C(i);
    return uint32_t(c.type);
  }
  quest_r3::NdpType TypeCode(size_t i) const {
    const NativeCommand& c = C(i);
    return quest_r3::NdpType(uint32_t(c.type));
  }
  bool IsMarker(size_t i) const {
    const NativeCommand& c = C(i);
    return c.type == CommandType::kRenderPhaseMarker;
  }
  bool IsCarrier(size_t i) const {
    const NativeCommand& c = C(i);
    return c.type == kQuestNdpCarrierCommand;
  }
  uint64_t PsHash(size_t i) const {
    const NativeCommand& c = C(i);
    const NativeShader* ps = c.pipeline_state ? c.pipeline_state->pixel_shader_resource : nullptr;
    return ps ? ps->hash : 0;
  }
  bool DsUsed(size_t i) const {
    const NativeCommand& c = C(i);
    return gs->GetRenderingTargetUsage(c).depth_stencil_aspects != 0;
  }
  bool NoDsEffect(size_t i) const {
    const NativeCommand& c = C(i);
    return NdR3D1aNoDepthStencilEffect(NdR3StateOf(c.fixed_function_state));
  }
  template <class IsPacked>
  bool PackedAt(size_t i, uint32_t st, const IsPacked&) const {
    const NativeCommand& c = C(i);
    const auto& t = c.textures[st];
    return t && t->packed_depth_source;
  }
  uint32_t ResolveRawFlags(size_t i) const {
    const NativeCommand& c = C(i);
    ResolveCommand r;
    std::memcpy(&r, c.bytes.data(), sizeof(r));
    return r.flags;
  }
  bool HandoffBytesOk(size_t i) const {
    const NativeCommand& c = C(i);
    return c.bytes.size() >= sizeof(DepthSurfaceHandoffCommand);
  }
  quest_r3::NdpSurf HandoffDest(size_t i) const {
    const NativeCommand& c = C(i);
    DepthSurfaceHandoffCommand h;
    std::memcpy(&h, c.bytes.data(), sizeof(h));
    return {h.destination.handle, h.destination.address};
  }
  template <class Out>
  void GmBuild(size_t i, Out& out) const {
    const NativeCommand& c = C(i);
    gs->NdGmBuildOne(c, out);
  }
  bool CarrierG(size_t i) const {
    const NativeCommand& c = C(i);
    return bool(c.quest_ndp_flags & quest_ndp::kCarrierG);
  }
  uint32_t CarrierCount(size_t i) const {
    const NativeCommand& c = C(i);
    return c.quest_ndp_count;
  }
  // (K25)
  bool TexAt(size_t i, uint32_t st) const {
    const NativeCommand& c = C(i);
    return bool(c.textures[st]);
  }
  // [r3 end accessors]

  // [r3 lite types]  (pinned by r3_core_check C3 -- each code is its CommandType name)
  static quest_r3::NdpLiteTypes LiteTypes() {
    quest_r3::NdpLiteTypes t;
    t.dp = uint32_t(CommandType::kDrawPrimitive);
    t.dpup = uint32_t(CommandType::kDrawPrimitiveUp);
    t.dip = uint32_t(CommandType::kDrawIndexedPrimitive);
    t.clear = uint32_t(CommandType::kClear);
    t.resolve = uint32_t(CommandType::kResolve);
    t.handoff = uint32_t(CommandType::kDepthSurfaceHandoff);
    t.tex_stages = uint32_t(kTextureStageCount);
    t.marker = uint32_t(CommandType::kRenderPhaseMarker);
    t.carrier = uint32_t(kQuestNdpCarrierCommand);
    return t;
  }
  // [r3 end lite types]

  // Every core over both accesses (never called: R9 wires the cores in). `gs` with its frame (list null) or a list.
  static void Instantiate(const Gta4NativeGraphicsSystem* gs, const std::vector<NativeCommand*>* list) {
    const NdpR3CmdFrame cf{gs, list};
    const quest_r3::NdpLiteFrame<NdpR3CmdFrame> lf{gs->nd_lite_view_, LiteTypes(), &cf};
    InstantiateOn(cf);
    InstantiateOn(lf);
  }
  template <class F>
  static void InstantiateOn(const F& fa) {
    struct Frame {
      size_t r1_peek = SIZE_MAX;
      uint32_t aliases = 0;
    } f;
    struct In {
      uint32_t prev823 = 0, lazy823 = 0, write813 = 0;
    } in;
    struct Tail {
      bool resolve_813 = false, mrt_813 = false, presenter = false;
    } tc;
    const quest_r3::NdpSurf s{};
    (void)quest_r3::NdpR3FirstPs41(fa, false, kNdPs41Hash);
    (void)quest_r3::NdpR3FinalComposite(fa);
    (void)quest_r3::NdpR3N1F2CensusComposite(fa, fa.size());
    quest_r3::NdpR3ShtR1Peek(fa, 0, s, f);
    std::vector<uint32_t> res, hof;
    uint32_t p41 = kNdLiteNone32, p41v = kNdLiteNone32;
    quest_r3::NdpR3LiteHints(fa, fa.size(), res, hof, p41, p41v);
    uint64_t first_alias = 0;
    std::vector<quest_r3::NdpR3MatReader> readers;
    quest_r3::NdpR3N2MatReaders(fa, fa.size(), [](uint64_t g) { return g != 0; }, f, first_alias, readers);
    size_t t1i = SIZE_MAX;
    uint32_t stage = 0, candidates = 0;
    quest_r3::NdpR3N1F2Producer(fa, 0, s, t1i, stage, candidates);
    quest_r3::NdpR3N1F2Prev823(fa, t1i, 0, in);
    quest_r3::NdpR3N1F2Lazy(fa, fa.size(), 0, t1i, 0, s, in);
    quest_r3::NdpR3N1TailCmd(fa, 0, 0, tc);
    const std::vector<uint8_t> phase;
    quest_r3::NdpR3NfgCensus(fa, 0, phase, quest_r3::NdpR3NfgPhases{}, false, NdGmKey{}, NdGmKey{},
                             [](uint32_t, uint64_t, uint32_t) {});
    // the second batch (K12-K24)
    uint32_t reason = kNdR3PlanNoPs41;
    size_t p4 = SIZE_MAX;
    bool ps41_ok = false;
    quest_r3::NdpR3PlanP4(fa, 0, reason, p4, ps41_ok, [](size_t) {});
    std::vector<std::pair<size_t, uint64_t>> d5_resolves;
    uint32_t alias_count = 0;
    quest_r3::NdpR3D5Readers(fa, fa.size(), [](uint64_t g) { return g != 0; }, d5_resolves, first_alias, alias_count,
                             readers);
    struct Rebuild {
      bool rebuild = false;
    };
    const auto at = [](size_t) { return Rebuild{}; };
    std::vector<size_t> items;
    quest_r3::NdpR3ChainHandoffs(fa, nullptr, at, items);
    quest_r3::NdpR3ChainDescribe(fa, 0, fa.size(), at, items, [](size_t, uint32_t, uint64_t, const Rebuild&) {});
    std::vector<NdGmCmd> gm;
    quest_r3::NdpR3GmBuildCmds(fa, gm);
    quest_r3::NdpR3GmSamplerCensus(gm, gm.size(), std::vector<uint64_t>{}, [](size_t, uint32_t) {});
    (void)quest_r3::NdpR3MatRNoisy(fa, false, 0, 0);
    (void)quest_r3::NdpR3ClearQuiet(fa, false, 0, 0);
    (void)quest_r3::NdpR3AfHeadMarker(fa, 0);
    (void)quest_r3::NdpR3AfRunsIsDraw(fa, 0);
    (void)quest_r3::NdpR3CarrierHere(fa, false, 0);
    (void)quest_r3::NdpR3FbNextType(fa, 0);
    struct Census {
      uint64_t draw = 0, res = 0, clr = 0, hof = 0, mrk = 0, car = 0, nat = 0, oth = 0;
    } w;
    quest_r3::NdpR3ItemsCensus(fa, fa.size(), w);
    bool has_reader = false;
    (void)quest_r3::NdpR3N2ReaderFirst(fa, 0, 0, &has_reader);
  }

  // The command-sequence dump (Q8; ndp_r3.h R3Seq*): NdpItemsShadowCheck's first statement (the recorder, before any
  // planner edits a command), on a check frame of the shadow table only. (It runs first, not after the compare: a call
  // after it keeps `this` / n_cmds live across ShadowCheckFrame and re-allocates the function's registers more; it
  // takes `this` only, n_cmds is current_frame_'s size. Its exact code in that function is pinned by hash: c0_pgo_check
  // --obj-pin) The one function of this file the renderer calls (noinline: one `bl` in NdpItemsShadowCheck). Asked by a
  // request file, not a cvar (a new cvar renumbers the TU's cvar lambdas and moves the cvar storage: c0_pgo_check obj
  // saw 509 old functions change): `ndp_r3_seq_request` in the user folder (its
  // content: the frame count, 1-64, default 16) is looked for on every 32nd compared check frame, removed when seen,
  // and the next N such frames with an accepted lite frame go to ndp_r3_seq.bin (a new request starts a new file).
  // Idle: one counter increment and test per check frame, a file test 1 in 32.
  [[gnu::noinline]] static void SeqDump(const Gta4NativeGraphicsSystem* gs) noexcept {
    if (g_ndp_items_lite_store.seq_done >= g_ndp_items_lite_store.seq_want) [[likely]] {
      if (!g_ndp_items_frm.shd.chk || (g_ndp_items_lite_store.seq_poll++ & 31u)) return;
      std::error_code ec;
      const auto req = rex::filesystem::GetUserFolder() / "ndp_r3_seq_request";
      if (!std::filesystem::exists(req, ec)) return;
      uint32_t want = 16;
      if (FILE* r = std::fopen(req.string().c_str(), "rb")) {
        unsigned v = 0;
        if (std::fscanf(r, "%u", &v) == 1 && v >= 1 && v <= 64) want = v;
        std::fclose(r);
      }
      std::filesystem::remove(req, ec);
      g_ndp_items_lite_store.seq_want = want;
      g_ndp_items_lite_store.seq_done = 0;
      NdpItemsLog(fmt::format("c0-r3seq request: the next {} compared check frames -> ndp_r3_seq.bin", want));
      return;
    }
    if (!g_ndp_items_frm.shd.chk || !gs->nd_lite_view_) return;
    const size_t n_cmds = gs->current_frame_.size();
    if (gs->nd_lite_view_->size() != n_cmds) return;
    const NdpR3CmdFrame cf{gs, nullptr};
    quest_r3::R3SeqFrame f;
    f.seq = g_ndp_items_lite_store.seq_done;
    f.types = LiteTypes();
    quest_r3::R3SeqFill(cf, f);
    const NdLiteView& v = *gs->nd_lite_view_;
    f.lite.resize(n_cmds);
    for (size_t i = 0; i < n_cmds; ++i) quest_r3::NdpLiteFactsOfRec(v, i, f.lite[i]);
    const quest_ndp::ShadowFrame& s = g_ndp_items_frm.shd;
    f.items = s.item;
    if (const NdLiteFrame* e = quest_r3::ShadowLiteOf(g_ndp_items_lite_store, s)) {
      const NdLiteView ev{e};
      f.ents.resize(s.facts.size());
      for (size_t j = 0; j < f.ents.size(); ++j) quest_r3::NdpLiteFactsOfRec(ev, j, f.ents[j]);
    }
    f.aliases.assign(gs->packed_alias_generations_.begin(), gs->packed_alias_generations_.end());
    f.packed = gs->frame_constant_bound_.packed_alias_generations;
    std::vector<uint8_t> bytes;
    quest_r3::R3SeqWrite(f, bytes);
    const auto path = rex::filesystem::GetUserFolder() / "ndp_r3_seq.bin";
    FILE* file = std::fopen(path.string().c_str(), f.seq ? "ab" : "wb");
    if (!file) return;
    const bool ok = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    std::fclose(file);
    ++g_ndp_items_lite_store.seq_done;
    NdpItemsLog(fmt::format("c0-r3seq frame={} cmds={} entries={} served={} bytes={} {} -> {}", f.seq, n_cmds,
                            f.items.size(), f.ents.size(), bytes.size(), ok ? "ok" : "WRITE-FAILED", path.string()));
  }
};

#include "ndp_r4_cmd.inc"  // [r4] C-0 R6 output slot + R4 C2-1 cores: their production glue (nothing called)
