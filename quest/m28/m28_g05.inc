// The G0 census - the gate measurements of G2b-a (one present pass) and G1a (HDR bloom diet). MEASUREMENT ONLY: it
// reads, counts and logs; nothing it computes reaches a command, a pipeline or an image.
//
// Included by graphics_system.cpp inside rex::graphics::gta4_native after m28_k1.inc (it uses NdLog / NdNowNs,
// the NdCmdLite view of nd_cmd_lite.inc, IsNativeSmaaEnabled / IsNativeSsaaEnabled, FindStockShaderCacheEntry,
// SupportsSplitPostFx, ConvertSurfaceSamples, ResolvePipelineShaderOverrides). Pure parts: quest/m28/g05_logic.h
// (frame / window / lines, G1a scan, the walk check), quest/deferred/nd_g2b_logic.h (T4, gate, window, verdict -
// shared with the G2b plan of step S5), quest/deferred/nd_spv_alpha_use.h (NdSpvSampledAlphaUseAll); host test
// quest/m28/tests/g05_run_tests.sh.
//
// gta4_quest_g05_census N (hot reload; 0 = off): every N-th frame, in PrepareFrameTextures BETWEEN NdFogPlanPrepare
// and NdLitePlanEnd (design 9.1 item 1: M28FrameLatch runs after NdLitePlanEnd, where nd_lite_view_ is null) -
//   * only over the worker's NdCmdLite records of the frame (nd_lite_view_); a frame without an accepted view is
//     logged as verdict=lite_off and NOT scanned (never the 3 KB NativeCommand list: lesson F1, +2.1 ms);
//   * G2b-a: NdG2bDecide (final resolve, T4, composite gate, the window (T4, final resolve): HUD draws and their
//     blend classes, depth / stencil, readers of 813, clears / MRT / writes / alias / rewritten inputs, the present
//     prediction) - the plan's own predicates. T4's split postfx / sun shafts are PREDICTED here (the walk decides
//     them later, GS:38617 / 38766): possible = modern shaders on && SupportsSplitPostFx(PS) (&& the pixel
//     override selected, for split) - the gate fails on "possible";
//   * G1a: quest_g05::ScanHdrAlpha - RGBA16F surfaces (the format of the surface image of each key: one lookup per
//     key and frame in surface_images_by_handle_, reflection images and images pending release skipped), draws
//     into them with destination-alpha blend, the resolves out of them (destination format and logical size of
//     the texture image when it exists) and the alpha use of every (PS, VS, stage) sampling such a resolve.
//   Commands read besides the records: T4's own (temporal_composite_mode, bulb_trace, its shaders for the split
//   prediction) and, on a cache miss of (PS, VS, stage), the sampling draw's pipeline state for its shaders.
//
// THE ALPHA ANSWER of (PS, VS, stage) = NdSpvAlphaMerge over every module the draw may run: the PS's override
// modules (early / late) when it has an override entry AND ALWAYS its stock modules (ResolvePipelineShaderOverrides
// may pick stock at run time: cvar, samples), and the same for the VS (a vertex fetch of the stage). Every module
// is analysed once for all 26 stages (NdSpvSampledAlphaUseAll) and cached per module (class A); at most
// kModuleMissesPerFrame analyses per census frame - the rest of that frame's answers are "pending" (a_pend=,
// not logged as an answer; later census frames answer them). A stage the draw uses (used_texture_mask) that no
// module samples is kMaybe ("unseen").
//
// Off: graphics_system.cpp tests the cvar once per frame; m28_g05_ stays null (and the walk's present counter
// below is not touched). While on, every frame runs the walk check (WalkCheck::Step) and the cadence; the census
// itself costs recorder CPU on its frames only (us= in the line): never with fps A/B.
//
// THE WALK CHECK. Two monotonic counters the walk advances: M28G05State::presents (GS, next to
// g_present_from_surface's increment: the walk presented from the surface; touched only while m28_g05_ exists)
// and postfx_direct_writes_ (the split postfx pass recorded, GS:38769; a sun-shaft pass only follows one). The
// change of both between the census call and the next call of a later frame is exactly the census frame's walk:
// pfs=<checked>/<predicted surface>, pfs_mis (first 8 logged), pfs_skip; split=<checked>/<predicted>/<walk ran>,
// split_mis (ran although not predicted; first 8 logged). A frame that fails between PrepareFrameTextures and its
// walk reads as "resolved / no split".
//
// Logcat GTA4ND: g05-census + g05-g1a + g05-alpha (part i/n) per census frame, a g05-sum line every ~5 s
// (format: g05_logic.h; report: quest/tools/nd/g05_report.py).

#include "m28/g05_logic.h"

REXCVAR_DEFINE_UINT32(gta4_quest_g05_census, 0, "GTA IV/Graphics/Native Renderer",
                      "M2 G0 census (log only, costs recorder CPU on its frames; never with fps): every N-th "
                      "frame over the NdCmdLite records - G2b-a verdict (T4, HUD blend, readers of 813, present), "
                      "G1a alpha readers of RGBA16F resolves; logcat GTA4ND g05-census / g05-g1a / g05-alpha / "
                      "g05-sum. 0 = off")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

struct Gta4NativeGraphicsSystem::M28G05State {
  static constexpr uint32_t kModuleMissesPerFrame = 8;
  quest_g05::Cadence cadence;
  quest_g05::Window window;
  uint64_t window_ns = 0;
  // The walk check (see the header): `presents` is advanced by the walk (GS).
  uint64_t presents = 0;
  quest_g05::WalkCheck check;
  uint32_t mismatches_logged = 0;
  // Module cache: (identity, kind) -> the alpha use of all 26 stages. Identity: the stock hash (kinds 0 / 1:
  // stock early / late) or the override entry's address (kinds 2 / 3: override early / late).
  std::map<std::pair<uint64_t, uint32_t>, std::array<NdSpvAlphaUse, 26>> modules;
  // (PS, VS, stage) -> the merged answer (only complete answers: no module pending).
  std::map<std::tuple<uint64_t, uint64_t, uint32_t>, NdSpvAlphaUse> alpha;
  std::vector<uint32_t> key_fmt, words;
};

// PrepareFrameTextures, between NdFogPlanPrepare and NdLitePlanEnd, while gta4_quest_g05_census != 0.
void Gta4NativeGraphicsSystem::M28G05Census(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame) {
  if (!m28_g05_) {
    m28_g05_ = std::make_shared<M28G05State>();
    m28_g05_->window_ns = NdNowNs();
  }
  M28G05State& s = *m28_g05_;
  const uint32_t n = REXCVAR_GET(gta4_quest_g05_census);
  {
    const quest_g05::WalkCheck::Out o = s.check.Step(submitted_frame, s.presents, postfx_direct_writes_);
    if (o.skipped) ++s.window.pfs_skip;
    if (o.checked) {
      ++s.window.pfs_chk;
      ++s.window.split_chk;
      if (o.split_walk) ++s.window.split_walk;
      const bool pfs_mis = o.taken != s.check.pred_surface;
      const bool split_mis = o.split_walk && !s.check.pred_split;
      if (pfs_mis) ++s.window.pfs_mis;
      if (split_mis) ++s.window.split_mis;
      if ((pfs_mis || split_mis) && s.mismatches_logged < 8) {
        ++s.mismatches_logged;
        NdLog(fmt::format("g05-census: frame {}: present predicted {}, the walk {}; split postfx predicted {}, the "
                          "walk {}",
                          s.check.frame, s.check.pred_surface ? "surface" : "resolve",
                          o.taken ? "presented from the surface" : "resolved", s.check.pred_split ? "possible" : "no",
                          o.split_walk ? "ran it" : "did not run it"));
      }
    }
  }
  if (n != s.cadence.n) NdLog(fmt::format("g05-census: gta4_quest_g05_census {} -> {}", s.cadence.n, n));
  if (s.cadence.Tick(n)) {
    const uint64_t t0 = NdNowNs();
    quest_g05::Frame fr;
    fr.frame = submitted_frame;
    if (const NdLiteView* view = nd_lite_view_) {
      const NdLiteView& v = *view;
      fr.lite = true;
      NdG2bPresentEnv env;
      env.off = !REXCVAR_GET(gta4_native_present_from_surface);
      env.smaa = IsNativeSmaaEnabled();
      env.ssaa = IsNativeSsaaEnabled();
      env.temporal = temporal_active_ || temporal_display_ready_;
      env.diag = fire_frame_;
      // (hdr_output and the diagnostic / content-probe frame are RecordNativeFrame's arguments / locals: not
      // predicted here; the walk check shows what they change.)
      const bool modern = modern_shader_frame_.settings().enabled;
      const auto extra_of = [&](size_t t4) {
        NdG2bT4Extra x;
        if (t4 < commands.size() && Cmd(commands, t4)) {
          const NativeCommand& c = *Cmd(commands, t4);
          x.known = true;
          x.temporal = c.temporal_composite_mode != 0;
          x.bulb = c.bulb_trace != nullptr;
          const NativeShader* ps = c.pipeline_state ? c.pipeline_state->pixel_shader_resource : nullptr;
          if (modern && ps && SupportsSplitPostFx(ps->hash)) {
            x.sun = true;  // (sun_shafts_draw without fusion_cloud_ready_, which the walk sets later)
            const NdLiteKey& k = v.Key(v.Rec(t4).key[1]);
            x.split = ResolvePipelineShaderOverrides(c.pipeline_state->vertex_shader_resource, ps,
                                                     ConvertSurfaceSamples((k.base >> 16) & 3u))
                          .pixel_override;
          }
        }
        fr.split = x.split || x.sun;
        fr.sun = x.sun;
        return x;
      };
      const auto on_hud = [&](size_t, const NdCmdLite& r, NdG2bBlendClass c) {
        ++fr.hud_ps[quest_g05::Hex16(r.a)];
        if (!NdG2bBlendRepresentable(c)) ++fr.bad_b0[quest_g05::Hex8(r.b0) + "/" + quest_g05::Hex16(r.a)];
      };
      const auto on_reader = [&](size_t, const NdCmdLite& r, NdG2bReaderKind k) {
        const bool draw = NdGmKind(r.kind) == NdGmKind::kDraw;
        ++fr.rd_ps[std::string(kNdG2bReaderNames[k]) + "/" + (draw ? quest_g05::Hex16(r.a) : std::string("-"))];
      };
      NdG2bFind f;
      NdG2bWindow w;
      fr.why = NdG2bDecide(v, extra_of, env, f, w, on_hud, on_reader);
      fr.t4 = f.t4;
      fr.t4_ps = f.t4 != SIZE_MAX ? v.Rec(f.t4).a : 0;
      fr.near = f.near;
      if (f.hdr) fr.hdr = quest_g05::Size(v.Key(f.hdr).width, v.Key(f.hdr).height);
      fr.w = w;
      fr.present = quest_g05::PredictPresent(v, f, env);

      // G1a. The format of a key's colour surface: its live image in the surface cache (one lookup per key and
      // frame; reflection images and images pending release skipped; several matches of different formats:
      // fmt_amb, the first is taken).
      const auto fmt_of_key = [&](uint16_t k) -> uint32_t {
        const NdLiteKey& key = v.Key(k);
        const auto bucket = surface_images_by_handle_.find(key.handle);
        if (bucket == surface_images_by_handle_.end()) return 0;
        uint32_t found = 0;
        bool amb = false;
        for (const NativeSurfaceImage* image : bucket->second) {
          if (!image || image->aspect != VK_IMAGE_ASPECT_COLOR_BIT || image->is_reflection) continue;
          if (pending_surface_release_ids_.contains(image->lifetime_id)) continue;
          const SurfaceDescriptor& d = image->descriptor;
          if (d.base != key.base || d.width != key.width || d.height != key.height ||
              ((d.address ^ key.address) & 0x7FFu) != 0)
            continue;
          const uint32_t f32 = uint32_t(image->format);
          if (!found) found = f32;
          else if (f32 != found) amb = true;
        }
        if (amb) ++fr.fmt_amb;
        return found;
      };
      const auto tex_of = [&](uint64_t generation) -> quest_g05::TexInfo {
        quest_g05::TexInfo t;
        const auto it = native_texture_images_.find(generation);
        if (it == native_texture_images_.end() || !it->second) return t;
        const NativeTextureImage& image = *it->second;
        t.format = uint32_t(image.format);
        t.width = image.logical_width ? image.logical_width : image.width;
        t.height = image.logical_height ? image.logical_height : image.height;
        return t;
      };
      // One module's 26 answers (cached); nullptr: pending (the per-frame analysis cap is reached).
      uint32_t misses = 0;
      const auto module_uses = [&](uint64_t id, uint32_t kind, const uint32_t* p, size_t count,
                                   bool smolv_data) -> const std::array<NdSpvAlphaUse, 26>* {
        const auto key = std::make_pair(id, kind);
        if (const auto it = s.modules.find(key); it != s.modules.end()) return &it->second;
        if (misses >= M28G05State::kModuleMissesPerFrame) return nullptr;
        ++misses;
        std::array<NdSpvAlphaUse, 26> uses;
        uses.fill(NdSpvAlphaUse::kMaybe);  // (undecodable: unknown)
        if (smolv_data) {
          const uint8_t* data = reinterpret_cast<const uint8_t*>(p);
          const size_t bytes = smolv::GetDecodedBufferSize(data, count);
          if (bytes && bytes % sizeof(uint32_t) == 0) {
            s.words.assign(bytes / sizeof(uint32_t), 0u);
            if (smolv::Decode(data, count, s.words.data(), bytes)) NdSpvSampledAlphaUseAll(s.words, uses);
          }
        } else {
          s.words.assign(p, p + count);
          NdSpvSampledAlphaUseAll(s.words, uses);
        }
        return &s.modules.emplace(key, uses).first->second;
      };
      // The modules of one shader merged at `stage`; false: pending. `modules` counts the modules found.
      const auto shader_use = [&](uint64_t hash, const NativeShader* shader, uint32_t stage, NdSpvAlphaUse& use,
                                  uint32_t& found) -> bool {
        bool complete = true;
        const auto take = [&](const std::array<NdSpvAlphaUse, 26>* a) {
          if (!a) {
            complete = false;
            return;
          }
          use = NdSpvAlphaMerge(use, (*a)[stage]);
          ++found;
        };
        const ShaderOverrideCacheEntry* ov = shader && shader->hash == hash ? shader->override_entry : nullptr;
        if (ov) {
          const uint64_t id = uint64_t(reinterpret_cast<uintptr_t>(ov));
          if (ov->spirv && ov->spirv_size >= sizeof(uint32_t))
            take(module_uses(id, 2, ov->spirv, ov->spirv_size / sizeof(uint32_t), false));
          if (ov->late_spirv && ov->late_spirv_size >= sizeof(uint32_t))
            take(module_uses(id, 3, ov->late_spirv, ov->late_spirv_size / sizeof(uint32_t), false));
        }
        if (const ShaderCacheEntry* entry = hash ? FindStockShaderCacheEntry(hash) : nullptr) {
          const size_t cache = shader_cache_data_.size();
          const auto stock = [&](uint32_t kind, uint32_t offset, uint32_t size) {
            if (!size || offset > cache || size > cache - offset) return;
            take(module_uses(hash, kind, reinterpret_cast<const uint32_t*>(shader_cache_data_.data() + offset),
                             size, true));
          };
          stock(0, entry->spirvOffset, entry->spirvSize);
          if (entry->lateSpirvSize) stock(1, entry->lateSpirvOffset, entry->lateSpirvSize);
        }
        return complete;
      };
      const auto alpha_of = [&](uint64_t ps, uint64_t vs, uint32_t stage, size_t index, NdSpvAlphaUse& use) -> bool {
        const auto key = std::make_tuple(ps, vs, stage);
        if (const auto it = s.alpha.find(key); it != s.alpha.end()) {
          use = it->second;
          return true;
        }
        const NativeCommand* c = index < commands.size() ? Cmd(commands, index) : nullptr;
        const NativePipelineState* state = c ? c->pipeline_state.get() : nullptr;
        use = NdSpvAlphaUse::kNone;
        uint32_t found_ps = 0, found_vs = 0;
        const bool done_ps =
            shader_use(ps, state ? state->pixel_shader_resource : nullptr, stage, use, found_ps);
        const bool done_vs =
            shader_use(vs, state ? state->vertex_shader_resource : nullptr, stage, use, found_vs);
        if (!done_ps || !done_vs) return false;
        // (no PS module found, or the stage is used but no module samples it: unknown)
        if (!found_ps || use == NdSpvAlphaUse::kNone) use = NdSpvAlphaUse::kMaybe;
        s.alpha.emplace(key, use);
        return true;
      };
      quest_g05::ScanHdrAlpha(v, fr, s.key_fmt, fmt_of_key, alpha_of, tex_of);

      if (f.last != SIZE_MAX) {
        const bool surface = fr.present == quest_g05::kPresentSurface;
        s.check.Arm(submitted_frame, surface, fr.split);
        if (surface) ++s.window.pfs_pred;
        if (fr.split) ++s.window.split_pred;
      }
    } else {
      fr.why = kNdG2bLiteOff;
    }
    fr.cost_ns = NdNowNs() - t0;
    for (const std::string& line : quest_g05::FormatLines(fr)) NdLog(line);
    quest_g05::Add(s.window, fr);
  }
  const uint64_t now = NdNowNs();
  if (now - s.window_ns >= 5000000000ull) {
    if (s.window.frames) NdLog(quest_g05::FormatSummary(n, double(now - s.window_ns) * 1e-9, s.window));
    s.window = quest_g05::Window{};
    s.window_ns = now;
  }
}
