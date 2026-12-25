// T4 samples the HDR scene in 813 through HdrTap and T1 (813 -> 823) is lazy. Included by graphics_system.cpp inside
// rex::graphics::gta4_native right after quest/n1/n1_cvars.inc (N1State, the TAIL state). The pure part is
// quest/n1/n1_logic.h (N1F2WalkReason, N1F2AtArm / N1F2OnDisarm, N1F2Compare / N1F2Judge / N1F2JudgeControl,
// N1F2SampleKind; host test quest/n1/tests/n1_tests.cpp); the module rewrite is quest/deferred/nd_fog_logic.h
// NdFogFoldConvert with the PSB locator (host test on the real modules: quest/n1/tests/run_n1_f2_spirv.sh).
//
// DEFAULT OFF: gta4_quest_n1 bit 4 (needs 2, which needs 1). With bit 4 clear every hook below is one pointer / byte /
// index compare (n1_f2_walk_, n1_f2_cmd_, n1_f2_t4_, n1_frame_.f2 / f2_t1); RegisterShader keeps the three composite
// pixel shaders' final SPIR-V (one hash compare per registered shader, ~100 KB once).
//
// HOW (one frame):
//   * PrepareFrameTextures, before the walk (N1F2WalkPlan): T4 = the frame's final composite; T1 = the resolve of
//     T4's colour 0 (813) whose destination T4 samples at the HDR stage (the producer of that stage's texture); the
//     plan facts (N1F2WalkIn): T1's shape, no clears; 823's image 2D / 1 mip / identity swizzle / RGBA16F / 813's
//     extent; 813 a single-sample RGBA16F colour surface; nothing after T1 but T4 reads or writes 823; nothing in
//     (T1, T4) writes 813 or its EDRAM; HdrTap proven for every source of T4's pixel shader at the stage
//     (N1F2Patchable); the paged indexed descriptor backend.
//   * The walk, at T4 (n1_f2_walk_: lean, memo and in-frame reuse skipped for it): after T4's own assignment a SECOND
//     assignment of the same key with the HDR stage's 2D view = 813's view at T4 (prepared_surface_views_ after the
//     swaps planned before T4 - F1's S2 swap moves 813's image every frame - else its own view under its
//     swap_descriptor_lifetime) - N1F2WalkKey; T4's own fields are restored (the legacy binding stays the default).
//   * RecordNativeFrame, the TAIL plan (N1TailPlan): F2's decision (N1DecideF2 with the walk's facts); taken = planned.
//   * The record loop at T1: not recorded (deferred). At T4's arm (after N1TailArm): live when TAIL armed - T1 is
//     dropped (t1_elided), T4's descriptor fields become the second assignment's, n1_f2_cmd_ = T4 (GetOrCreateDrawPipeline
//     -> N1F2Pipeline: key.nd_light_variant kN1F2Variant -> N1F2Module, the eye windows pushed at byte 48) and
//     N1TailAttach moves 813 to SHADER_READ_ONLY after T4's target transition (the attachment is E: no feedback);
//     not armed - T1 is recorded right there (outside any scope; exact: the walk proved 813 / 823 untouched in
//     between) and T4 is legacy (t1_late). TAIL disarmed at T4's own target after F2 went live (arm[t4_target]): T1
//     recorded there, T4's legacy fields back (f2 lost: a validator defect). T4 is never merged into an earlier
//     DrawPrimitiveUp / indexed run while F2 is planned (n1_f2_t4_ breaks the merge loops), so its arm is reached.
//   * O-F2 (bit 16, every gta4_quest_n1_n-th live frame): T1 is recorded at the arm as well (823 valid), and at the
//     first command after T4 (before TAA, outside any scope) T4 is replayed twice into scratch RGBA8 eye images
//     (nd_dual_record.inc images: the tape gives them twins; both cleared first): A = F2 (HdrTap, 813), B = legacy
//     (T4's own module, 823); read back both eyes; at the slot's completion N1F2Compare per eye inside the window:
//     interior exact, band <= 1 code. Bit 32: A is replaced by c1 (the exponent-0 module: T4 at x1) or c2 (A compared
//     one column shifted), in turn; each must be seen.
// LINE: the n1 line's take[s0,tail,f2] third value, t1_elided=, and the block
//   f2[frames= frefuse[<reason>:n,..] live= t1_late= deferred= lost= unreached= pipe_failed= t1_failed= edge_open=
//   edge_untaped= walk[<reason>:n,..] of2[<PASS|FAIL|VACUOUS|INVALID> n= pass= fail= vacuous= invalid= imax= bmax=
//   band_d1= skips=] f2ctl[c1:ok/blind/vacuous,c2:..] f2samples[oracle,c1,c2]=a,b,c s0= no_after= src_late=
//   prev823= cpu823= filter=]
//   (s0 = F2 frames TAIL did not show, no_after = those that missed N1AfterPresent (a defect), src_late =
//   arm refusals for T1's content source, prev823 / cpu823 / filter = the walk's new refusals)
//   (frames = TAIL plans with bit 4; live = frames that showed E with T4 on HdrTap and were published; the names differ
//   from S0's oracle[os0:..] / controls[..] / samples[..] so the parsers never confuse the two)
//   and one GTA4NFG `n1-of2 eye= kind= win= interior[n= d1= dgt1= max=] band[..] ref_max= shift_max= idist= verdict=` line per
//   eye and O-F2 sample.

#include "../deferred/nd_fog_logic.h"
#include "n1_f2_walk_lite.h"  // GPU4 F2: the walk plan's scans over the NdCmdLite records (gta4_quest_n1_f2_lite)

namespace {
// The three composite pixel shaders' final SPIR-V (stock early / late, override early / late: the module index of
// GetOrCreatePipeline & 3) and their HdrTap modules (index: (early tests ? 4 : 0) + pixel_module_variant).
struct N1F2ShaderStore {
  std::mutex mutex;
  struct Entry {
    uint64_t hash = 0;
    std::array<std::vector<uint32_t>, 4> spirv;
    int32_t stage = -1;
    bool proven = false;   // (unused since the per-source mask; kept false / true with `patched`)
    uint8_t patched = 0;   // bit i: source i (stock early / late, override early / late) patched both ways at `stage`
    std::array<std::array<VkShaderModule, 8>, 2> modules{};  // [0] kN1F2Variant, [1] kN1F2VariantCtl
    std::array<std::array<uint8_t, 8>, 2> tried{};
    std::vector<VkShaderModule> retired;  // modules of an earlier stage (a pipeline compile may still hold them)
    // the HdrTap pipeline built once ahead per family (bit 0 stock, bit 1 override) on a warm frame, or failed there
    // (the family refused at plan time from then on); reset with the stage
    uint8_t warmed = 0, warm_failed = 0;
    uint8_t Present() const {
      uint8_t m = 0;
      for (uint32_t i = 0; i < 4; ++i)
        if (!spirv[i].empty()) m |= uint8_t(1u << i);
      return m;
    }
  };
  std::unordered_map<const void*, Entry> entries;
};
N1F2ShaderStore& N1F2Store() {
  static N1F2ShaderStore store;
  return store;
}
// The locator of a source (nd_fog_logic.h N1F2FoldLocator): the stock modules (0 / 1) through the Uniform shared
// block (XenosRecomp); the overrides (2 / 3) as registered - the shared block after apply_ubo_constants' rewrite, or
// the SharedConstants pointer (DXC) where a load kept it - strict (an image load in neither form refuses). Both allow
// the stage image's extent / level queries (tfetch2D's getTexture2DDimensions: 813 and 823 have one shape).
inline bool N1F2Fold(std::vector<uint32_t>& words, uint32_t index, uint32_t stage, int32_t exponent,
                     NdFogFoldInfo* info) {
  const NdFogFoldEdge edge;
  const NdFogFoldLocator loc = N1F2FoldLocator(index, stage);
  return NdFogFoldConvert(words, stage, exponent, info, &edge, &loc) == NdFogFoldStatus::kPatched;
}
}  // namespace

// RegisterShader (any thread): keep the final SPIR-V of the three composite pixel shaders.
void Gta4NativeGraphicsSystem::N1F2RegisterShader(const NativeShader* shader, uint64_t hash,
                                                  const std::vector<uint32_t>& stock_early,
                                                  const std::vector<uint32_t>& stock_late,
                                                  const std::vector<uint32_t>& override_early,
                                                  const std::vector<uint32_t>& override_late) {
  if (!shader || !NdTaaCompositePs(hash)) return;
  N1F2ShaderStore& store = N1F2Store();
  std::lock_guard lock(store.mutex);
  N1F2ShaderStore::Entry& e = store.entries[shader];
  if (e.hash == hash && !e.spirv[0].empty()) return;
  for (auto& set : e.modules)
    for (VkShaderModule m : set)
      if (m) e.retired.push_back(m);
  std::vector<VkShaderModule> retired = std::move(e.retired);
  e = {};
  e.retired = std::move(retired);
  e.hash = hash;
  e.spirv = {stock_early, stock_late, override_early, override_late};
}

// Plan time: does HdrTap (exponent 1 and the exponent-0 control, both with the window clamp) patch every source of
// the family T4's pipeline selects (override_selected: the override early / late, else the stock ones) at `stage`?
// The per-source verdict is cached per stage; a new stage retires the old modules.
bool Gta4NativeGraphicsSystem::N1F2Patchable(const NativeShader* shader, uint32_t stage, bool override_selected) {
  if (!shader) return false;
  N1F2ShaderStore& store = N1F2Store();
  std::lock_guard lock(store.mutex);
  const auto it = store.entries.find(shader);
  if (it == store.entries.end() || it->second.hash != shader->hash) return false;
  N1F2ShaderStore::Entry& e = it->second;
  // (quest_f2fam::FamilyOk - the same family GetOrCreatePipeline selects, and a family whose warm build failed is
  // refused here, at plan time)
  const auto family_ok = [&] {
    if (e.warm_failed >> (override_selected ? 1 : 0) & 1u) return false;
    return quest_f2fam::FamilyOk(e.Present(), e.patched, override_selected);
  };
  if (e.stage == int32_t(stage)) return family_ok();
  for (auto& set : e.modules)
    for (VkShaderModule& m : set) {
      if (m) e.retired.push_back(m);
      m = VK_NULL_HANDLE;
    }
  e.tried = {};
  e.stage = int32_t(stage);
  e.patched = 0;
  e.warmed = e.warm_failed = 0;
  std::string note;
  for (uint32_t i = 0; i < 4; ++i) {
    if (e.spirv[i].empty()) continue;
    bool both = true;
    for (const int32_t exponent : {1, 0}) {
      std::vector<uint32_t> words = e.spirv[i];
      NdFogFoldInfo info;
      const bool ok = N1F2Fold(words, i, stage, exponent, &info);
      both = both && ok;
      if (exponent == 1)
        note += fmt::format("{}{}:{}{}{}/{}", note.empty() ? "" : ",", i, ok ? "patched" : "refused",
                            *info.why ? ":" : "", info.why, info.samples);
    }
    if (both) e.patched |= uint8_t(1u << i);
  }
  e.proven = e.patched != 0;
  NfgLog(fmt::format("n1 f2 hdrtap hash={:016X} stage={} patched={:#x} sources=[{}]", e.hash, stage, e.patched, note));
  // (a new stage with patched sources = HdrTap modules can be built now - stored 0x6A recipes waiting for one
  // get their next replay scan.)
  if (e.patched && native_pipeline_compiler_)
    native_pipeline_compiler_->shader_generation.fetch_add(1, std::memory_order_relaxed);
  return family_ok();
}

// GetOrCreatePipeline (quest_n1::N1F2IsVariant(key.nd_light_variant)): the HdrTap module of the module index, built
// as the registration built that module (AddSpirvEarlyFragmentTests for index >= 4), then folded.
VkShaderModule Gta4NativeGraphicsSystem::N1F2Module(const NativeShader* shader, uint8_t variant, uint32_t index) {
  if (!shader || !quest_n1::N1F2IsVariant(variant) || index >= 8) return VK_NULL_HANDLE;
  N1F2ShaderStore& store = N1F2Store();
  std::lock_guard lock(store.mutex);
  const auto it = store.entries.find(shader);
  if (it == store.entries.end() || it->second.hash != shader->hash || it->second.stage < 0 ||
      !quest_f2fam::ModuleOk(it->second.patched, index))
    return VK_NULL_HANDLE;
  N1F2ShaderStore::Entry& e = it->second;
  const uint32_t vi = variant == quest_n1::kN1F2VariantCtl ? 1u : 0u;
  VkShaderModule& slot = e.modules[vi][index];
  uint8_t& tried = e.tried[vi][index];
  if (tried) return slot;
  tried = 1;
  const std::vector<uint32_t>& source = e.spirv[index & 3u];
  std::vector<uint32_t> words;
  bool ok = false, early = false;
  NdFogFoldInfo info;
  if (!source.empty()) {
    std::optional<std::vector<uint32_t>> eft;
    if (index >= 4) eft = AddSpirvEarlyFragmentTests(source);
    early = eft.has_value();
    words = eft ? *eft : source;
    ok = N1F2Fold(words, index, uint32_t(e.stage), vi ? 0 : 1, &info);
  }
  if (ok) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
    if (vulkan_device)
      slot = ui::vulkan::util::CreateShaderModule(vulkan_device, words.data(), words.size() * sizeof(uint32_t));
  }
  NfgLog(fmt::format("n1 f2 module hash={:016X} variant=0x{:02X} index={} early={} ok={} why={} samples={} words={} "
                     "module={}",
                     e.hash, variant, index, early ? 1 : 0, ok ? 1 : 0, *info.why ? info.why : "-", info.samples,
                     words.size(), slot ? 1 : 0));
  return slot;
}

// PrepareFrameTextures, before the walk (bit 4): the frame's F2 facts and, when they hold, T4 for the walk's second
// assignment (n1_f2_walk_). Commands are current_frame_'s (T4 / T1 by index there; the walk's pointers are the same).
void Gta4NativeGraphicsSystem::N1F2WalkPlan(uint32_t submitted_frame) {
  n1_f2_walk_ = nullptr;
  if (!(n1_bits_ & quest_n1::kN1F2) || !n1_) {
    // (GPU7 F2N) F2 went off after an elided T1: this frame's early readers are not checked (counted, then forgotten:
    // the T1 at its place refreshes 823 from here on)
    if (n1_ && n1_->f2_stale_gen) {
      ++n1_->c.f2_stale_unchecked;
      n1_->f2_stale_gen = 0;
    }
    return;
  }
  N1State& s = *n1_;
  N1State::F2Walk& w = s.f2w;
  w = N1State::F2Walk{};
  w.frame = submitted_frame;
  quest_n1::N1F2WalkIn in;
  in.paged = native_descriptor_backend_ == NativeDescriptorBackend::kIndexed && native_descriptor_paging_;
  const size_t n = current_frame_.size();
  // (GPU4 F2, gta4_quest_n1_f2_lite; quest/n1/n1_f2_walk_lite.h) the scans below over this frame's NdCmdLite records
  // (accepted by NdLitePlanBegin: their pointer array is current_frame_'s) - lv; 2 = both, decided by the old loops
  // (cmp). 0: lv null, the old loops exactly. The walk plan is timed while the cvar is set.
  const uint32_t lite_mode = (s.cxMode ? 1u : REXCVAR_GET(gta4_quest_n1_f2_lite));
  const uint64_t lite_t0 = lite_mode ? QcpuNowNs() : 0;
  const NdLiteView* const lv = lite_mode && nd_lite_view_ && nd_lite_view_->size() == n && n &&
                                       nd_lite_view_->f->ptrs.back() == &current_frame_.back()
                                   ? nd_lite_view_
                                   : nullptr;
  const bool cmp = lv && lite_mode == kN1F2LiteCmp;
  static_assert(uint32_t(CommandType::kResolve) < 256 && uint32_t(CommandType::kDrawPrimitive) < 256 &&
                    uint32_t(CommandType::kDrawPrimitiveUp) < 256 && uint32_t(CommandType::kDrawIndexedPrimitive) < 256,
                "N1F2LiteTypes: types are bytes");
  const N1F2LiteTypes lt{uint8_t(CommandType::kDrawPrimitive), uint8_t(CommandType::kDrawPrimitiveUp),
                         uint8_t(CommandType::kDrawIndexedPrimitive), uint8_t(CommandType::kResolve)};
  uint32_t lite_reads = 0;
  bool lite_bad_t1 = false, lite_bad_prev = false, lite_bad_after = false;
  uint64_t lite_old_ns = 0, lite_new_ns = 0;
  const size_t comp = NdFinalCompositeIndex();
  // the lazy rule's parts (frames with any: resolve into 823 / draw sampling 823 after T1, 813 written in (T1,
  // T4) by a draw target matching by handle / by EDRAM address only, a clearing resolve of 813), the first
  // offenders logged
  std::array<uint32_t, N1State::kF2LazyParts> lazy{};
  bool family_refused = false;
  // ("no foreign read of 823 before the last read") after a frame whose T1 was elided, this
  // frame's prev823 scan (draws sampling 823's generation before the first resolve into it) is exactly the count of
  // reads of the stale window: each such frame is a defect the predictive prev823 rule did not prevent (f2stale frames).
  // A walk plan that leaves before that scan ends the tracking (unchecked: its early readers are not judged, and its T1
  // at its own place may refresh 823); a T1 of another generation ends it too (genchg). After the scan the generation is fresh again unless this frame's arm elides T1 anew.
  bool prev_scanned = false;
  const uint64_t stale_gen = s.f2_stale_gen;
  const auto done = [&] {
    w.reason = quest_n1::N1F2WalkReason(in);
    ++s.c.f2_walk[w.reason];
    if (stale_gen) {
      if (!prev_scanned) {
        ++s.c.f2_stale_unchecked;
        s.f2_stale_gen = 0;  // (not carried: this frame's T1 at its place may have refreshed 823 - no false defects)
      } else if (w.t1_gen != stale_gen) {
        ++s.c.f2_stale_genchg;
        s.f2_stale_gen = 0;
      } else {
        ++s.c.f2_stale_checked;
        if (in.prev823) {
          ++s.c.f2_stale_frames;
          s.c.f2_stale_reads += in.prev823;
        }
        s.f2_stale_gen = 0;
      }
    }
    if (in.prev823) ++s.c.f2_prev823;
    if (in.cpu823) ++s.c.f2_cpu823;
    if (in.composite && in.t1.found && !in.filter_ok) ++s.c.f2_filter;
    for (uint32_t k = 0; k < N1State::kF2LazyParts; ++k)
      if (lazy[k]) ++s.c.f2_lazy_part[k];
    if (family_refused) ++s.c.f2_fam_refused[w.override_family ? 1 : 0];
    if (w.reason == quest_n1::kRsOk) n1_f2_walk_ = Id(w.t4_index);
    if (lite_mode) {  // (GPU4 F2, f2lite[...])
      if (lv) {
        ++s.c.f2lite_frames;
        s.c.f2lite_reads += lite_reads;
      } else {
        ++s.c.f2lite_fb;
      }
      if (cmp) {
        ++s.c.f2lite_cmp;
        s.c.f2lite_old_ns += lite_old_ns;
        s.c.f2lite_new_ns += lite_new_ns;
        if (lite_bad_t1 || lite_bad_prev || lite_bad_after) {
          ++s.c.f2lite_bad;
          s.c.f2lite_bad_t1 += lite_bad_t1;
          s.c.f2lite_bad_prev += lite_bad_prev;
          s.c.f2lite_bad_after += lite_bad_after;
        }
      }
      const uint64_t ns = QcpuNowNs() - lite_t0;
      ++s.c.f2lite_n;
      s.c.f2lite_ns += ns;
      s.f2lite_max_ns = std::max(s.f2lite_max_ns, ns);
    }
  };
  // (GPU4 F2, mode 2) a differing answer: the first 8 per process logged
  const auto lite_mismatch = [&](const char* scan, uint64_t old_v, uint64_t new_v, uint64_t extra) {
    if (s.f2lite_logged >= 8) return;
    ++s.f2lite_logged;
    NfgLog(fmt::format("n1 f2lite MISMATCH f={} scan={} old={} new={} extra={} n={} (the records disagree with the "
                       "commands: the decision came from the commands)",
                       submitted_frame, scan, old_v, new_v, extra, n));
  };
  const auto offender = [&](uint32_t part, size_t i, size_t t1, const NativeCommand& o, uint64_t key) {
    ++lazy[part];
    if (lazy[part] == 1 && s.c.f2_lazy_logged < 16) {
      ++s.c.f2_lazy_logged;
      const NativeShader* ps = o.pipeline_state ? o.pipeline_state->pixel_shader_resource : nullptr;
      NfgLog(fmt::format("n1 f2 lazy part={} index={} t1={} t4={} type={} ps={:016X} key={:#x}",
                         N1State::kF2LazyPartNames[part], i, t1, comp, uint32_t(o.type), ps ? ps->hash : 0,
                         key));
    }
  };
  if (comp == SIZE_MAX || comp >= n || !Cmd(comp).pipeline_state ||
      !Cmd(comp).pipeline_state->pixel_shader_resource)
    return done();
  in.composite = true;
  const NativeCommand& t4 = Cmd(comp);
  const SurfaceDescriptor rt0 = t4.pipeline_state->render_targets[0];
  // T1 = the producer (the last resolve before T4 into its generation) of the texture T4 samples at some stage, when
  // that producer resolves 813; exactly one such stage.
  size_t t1i = SIZE_MAX;
  uint32_t stage = 0, candidates = 0;
  for (uint32_t st = 0; st < uint32_t(t4.textures.size()); ++st) {
    if (!(t4.used_texture_mask >> st & 1u) || !t4.textures[st]) continue;
    const uint64_t gen = t4.textures[st]->generation;
    // (GPU4 F2) the producer: the last resolve into the generation before T4 (with its ResolveCommand bytes) - over the
    // commands (today) or the records' resolve list (lv; a generation 0 stays on the commands); mode 2 compares
    size_t hit = SIZE_MAX;
    const bool lite_here = lv && gen;
    if (!lite_here || cmp) {
      const uint64_t t0 = cmp ? QcpuNowNs() : 0;
      for (size_t i = comp; i-- > 0;) {
        const NativeCommand& c = View(i);
        if (c.type != CommandType::kResolve || !c.resolve_destination || c.resolve_destination->generation != gen ||
            c.bytes.size() < sizeof(ResolveCommand))
          continue;
        hit = i;
        break;
      }
      if (cmp) lite_old_ns += QcpuNowNs() - t0;
    }
    if (lite_here) {
      const uint64_t t0 = cmp ? QcpuNowNs() : 0;
      const size_t lite_hit = N1F2LiteLastResolve(*lv, comp, gen);
      if (cmp) {
        lite_new_ns += QcpuNowNs() - t0;
        if (lite_hit != hit) {
          lite_bad_t1 = true;
          lite_mismatch("t1", hit, lite_hit, st);
        }
      } else {
        hit = lite_hit;
      }
    }
    if (hit == SIZE_MAX) continue;
    const NativeCommand& c = View(hit);
    if (c.bytes.size() < sizeof(ResolveCommand)) continue;  // (always holds for a hit: a guard for the records' bit)
    ResolveCommand r;
    std::memcpy(&r, c.bytes.data(), sizeof(r));
    if (rt0.handle && r.source.handle == rt0.handle) {
      ++candidates;
      t1i = hit;
      stage = st;
    }
  }
  if (candidates == 1 && t1i < comp) {
    const NativeCommand& c = Cmd(t1i);
    ResolveCommand r;
    std::memcpy(&r, c.bytes.data(), sizeof(r));
    const uint32_t flags = NormalizeResolveSampleFlags(r.flags, r.source.sample_type);
    const auto& info = c.resolve_destination->info;
    in.t1.found = true;
    in.t1.exponent = NativeResolveExponent(flags);
    in.t1.full_rect = !r.source_rectangle_valid ||
                      (r.source_rectangle.left <= 0 && r.source_rectangle.top <= 0 &&
                       r.source_rectangle.right >= int32_t(info.width + 1) &&
                       r.source_rectangle.bottom >= int32_t(info.height + 1));
    in.t1.point0 = !r.destination_point_valid || (!r.destination_point.x && !r.destination_point.y);
    in.t1.level0 = !r.destination_level && !r.destination_slice_or_face;
    in.t1.same_extent = info.width + 1 == r.source.width && info.height + 1 == r.source.height;
    in.t1.swap = c.resolve_swap != UINT32_MAX;
    in.t1_clears = (flags & 0x300u) != 0 || r.parameters_valid || (flags & 7u) == 4u;
    const auto host = native_texture_images_.find(c.resolve_destination->generation);
    const NativeTextureImage* t823 = host != native_texture_images_.end() ? host->second.get() : nullptr;
    in.t1.f16_dest = t823 ? t823->format == VK_FORMAT_R16G16B16A16_SFLOAT
                          : info.format == xenos::TextureFormat::k_16_16_16_16_FLOAT;
    NativeSurfaceImage* s813 = GetOrCreateSurfaceImage(rt0, false, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
    // T1 resolves by ITS descriptor (r.source), not by T4's rt0: both must name the same surface object. The
    // placement owner / ever_written / an open R3 debt are record-time facts: N1F2SourceOk at the arm.
    NativeSurfaceImage* s1 = GetOrCreateSurfaceImage(r.source, false, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
    in.surface_ok = s813 && s1 == s813 && !s813->is_reflection && s813->aspect == VK_IMAGE_ASPECT_COLOR_BIT &&
                    s813->samples == VK_SAMPLE_COUNT_1_BIT && s813->format == VK_FORMAT_R16G16B16A16_SFLOAT &&
                    s813->resource.view;
    const auto identity = [](VkComponentSwizzle v, VkComponentSwizzle self) {
      return v == VK_COMPONENT_SWIZZLE_IDENTITY || v == self;
    };
    in.view_ok = t823 && s813 && t823->aspect == VK_IMAGE_ASPECT_COLOR_BIT && t823->mip_levels == 1 &&
                 t823->samples == VK_SAMPLE_COUNT_1_BIT && t823->view_type == VK_IMAGE_VIEW_TYPE_2D &&
                 t823->format == VK_FORMAT_R16G16B16A16_SFLOAT && t823->width == s813->width &&
                 t823->height == s813->height && identity(t823->view_components.r, VK_COMPONENT_SWIZZLE_R) &&
                 identity(t823->view_components.g, VK_COMPONENT_SWIZZLE_G) &&
                 identity(t823->view_components.b, VK_COMPONENT_SWIZZLE_B) &&
                 identity(t823->view_components.a, VK_COMPONENT_SWIZZLE_A);
    // T4's sampler at the HDR stage (as T4's own binding builds it, from 823's image): the window clamp shrinks the
    // quad's derivatives at the edge texel - with min != mag (or an anisotropic footprint) that can switch the filter
    // of pixels inside the window too; a border-clamped tap would be doubled by HdrTap where T4 reads the border as is
    // (an untaped / open-bounds frame is not clamped to the window).
    {
      NativeSamplerKey key{};
      in.filter_ok = t823 && stage < t4.texture_fetches.size() &&
                     GetOrCreateSampler(t4.texture_fetches[stage], t823, &key) && key.min_filter == key.mag_filter &&
                     key.aniso_filter == xenos::AnisoFilter::kDisabled && !xenos::ClampModeUsesBorder(key.clamp_u) &&
                     !xenos::ClampModeUsesBorder(key.clamp_v) && !xenos::ClampModeUsesBorder(key.clamp_w);
    }
    // lazy: after T1 nothing but T4 samples 823 or resolves into it; in (T1, T4) nothing writes 813 / its EDRAM
    const uint64_t gen = c.resolve_destination->generation;
    w.t1_gen = gen;  // (GPU7 F2N) the generation an elided T1 leaves stale (s.f2_stale_gen at the arm)
    // the previous frame's readers: a draw sampling 823 before the first resolve into it this frame
    // (S2) reads what the last frame left there - under F2 the raw window X (T1 elided). This frame's order stands in
    // for the next one's. A CPU readback of 823 (a locked texture) sees it as well.
    // (GPU4 F2) over the commands (today) or the records (lite_scan: lv and a non-zero generation), mode 2 both
    const bool lite_scan = lv && gen;
    // (the old loop body on command i, for the records that do not carry its facts: quest/n1/n1_f2_walk_lite.h)
    const auto cmd_hit = [&](size_t i) {
      const NativeCommand& o = View(i);
      N1F2LiteHit h;
      if (o.type == CommandType::kResolve) {
        if (o.resolve_destination && o.resolve_destination->generation == gen) h.what = kN1F2LiteHitResolve;
        return h;
      }
      for (uint32_t st = 0; st < uint32_t(o.textures.size()); ++st)
        if ((o.used_texture_mask >> st & 1u) && o.textures[st] && o.textures[st]->generation == gen) {
          h.what = kN1F2LiteHitSample;
          h.stage = int32_t(st);
          break;
        }
      return h;
    };
    prev_scanned = true;  // (GPU7 F2N) in.prev823 below counts this frame's readers of `gen` before its first resolve
    if (!lite_scan || cmp) {
      const uint64_t t0 = cmp ? QcpuNowNs() : 0;
      for (size_t i = 0; i < t1i; ++i) {
        const NativeCommand& o = View(i);
        if (o.type == CommandType::kResolve) {
          if (o.resolve_destination && o.resolve_destination->generation == gen) break;
          continue;
        }
        for (uint32_t st = 0; st < uint32_t(o.textures.size()); ++st)
          if ((o.used_texture_mask >> st & 1u) && o.textures[st] && o.textures[st]->generation == gen) {
            ++in.prev823;
            break;
          }
      }
      if (cmp) lite_old_ns += QcpuNowNs() - t0;
    }
    if (lite_scan) {
      const uint64_t t0 = cmp ? QcpuNowNs() : 0;
      const uint32_t prev = N1F2LitePrev(*lv, t1i, gen, lt, cmd_hit, lite_reads);
      if (cmp) {
        lite_new_ns += QcpuNowNs() - t0;
        if (prev != in.prev823) {
          lite_bad_prev = true;
          lite_mismatch("prev823", in.prev823, prev, t1i);
        }
      } else {
        in.prev823 = prev;
      }
    }
    {
      std::lock_guard lock(cpu_read_textures_mutex_);
      in.cpu823 = cpu_read_textures_.contains(r.destination_texture);
    }
    // (0 no, 1 by handle, 2 by EDRAM address only - the parts are counted apart, the rule is unchanged)
    // (F2-K: quest_n1::N1F2Write813Kind - with gta4_quest_n1_f2_key 1 an address match whose guest placement key
    // decodes and differs from 813's is foreign (3: not a write of 813, counted w813k); an equal key is refused at any
    // address. With the cvar 0 the kind is exactly the value above.)
    // (a guard mismatch latched the rule off for the process - quest_n1::N1F2KeyLatch)
    w.key_rule = quest_n1::N1F2KeyRuleOn((s.cxMode ? 1u : REXCVAR_GET(gta4_quest_n1_f2_key)), s.f2k_latched);
    w.key_foreign = false;
    if (w.key_rule) ++s.c.f2k_frames;
    const auto key_of = [](const SurfaceDescriptor& d, bool depth) {
      quest_n1::N1F2SurfKey k;
      GuestSurfaceView v{};
      if (!DecodeGuestSurfaceView(d, depth, v)) return k;
      const GuestPlacementKey p = GetGuestPlacementKey(v);
      k.ok = true;
      k.base = p.placement_base_tiles;
      k.pitch = p.sample_pitch;
      k.width = p.sample_width;
      k.height = p.sample_height;
      k.depth = p.depth;
      return k;
    };
    const quest_n1::N1F2SurfKey k813 = w.key_rule ? key_of(rt0, false) : quest_n1::N1F2SurfKey{};
    uint32_t foreign = 0;
    const auto same813 = [&](const SurfaceDescriptor& d, bool depth, size_t i) -> uint32_t {
      if (!d.handle) return 0;
      // (decoded as a COLOUR view whatever the slot: a depth target with 813's base / pitch / extent then has 813's
      // key and is refused - fail closed; the colour key's other fields equal the depth key's)
      const quest_n1::N1F2SurfKey k =
          w.key_rule && d.handle != rt0.handle ? key_of(d, false) : quest_n1::N1F2SurfKey{};
      const uint8_t kind = quest_n1::N1F2Write813Kind(d.handle, d.address, k, rt0.handle, rt0.address, k813,
                                                      w.key_rule);
      if (w.key_rule && (kind == quest_n1::kW813Foreign || (kind == quest_n1::kW813Address && d.address != rt0.address))) {
        if (kind == quest_n1::kW813Foreign) ++foreign;
        if (s.f2k_logged < 16) {
          ++s.f2k_logged;
          NfgLog(fmt::format("n1 f2k write index={} t1={} t4={} step={} handle={:08X} addr={:#x} wh={}x{} depth={} "
                             "key={}:{}/{}/{}x{}/{} key813={}:{}/{}/{}x{} verdict={}",
                             i, t1i, comp, i - t1i, d.handle, d.address, d.width, d.height, depth ? 1 : 0,
                             k.ok ? 1 : 0, k.base, k.pitch, k.width, k.height, k.depth ? 1 : 0, k813.ok ? 1 : 0,
                             k813.base, k813.pitch, k813.width, k813.height,
                             quest_n1::kN1F2W813KindNames[kind]));
        }
      }
      if (kind == quest_n1::kW813Handle) return 1;
      if (kind == quest_n1::kW813Address) return 2;
      return 0;  // (none / foreign)
    };
    // (GPU4 F2) the part past T4 over the records (lite_scan): the commands only up to T4 (render targets, resolve
    // bytes); mode 2 runs today's loop to the end and compares the part past T4 (its counts at T4 noted, timed apart)
    const size_t old_end = lite_scan && !cmp ? comp : n;
    uint64_t at_comp_ns = 0;
    std::array<uint32_t, N1State::kF2LazyParts> at_comp_lazy{};
    for (size_t i = t1i + 1; i < old_end; ++i) {
      if (i == comp) {
        if (cmp) {
          at_comp_lazy = lazy;
          at_comp_ns = QcpuNowNs();
        }
        continue;
      }
      const NativeCommand& o = View(i);
      if (o.type == CommandType::kResolve) {
        if (o.resolve_destination && o.resolve_destination->generation == gen) {
          ++in.lazy823;
          offender(N1State::kF2LazyResolve823, i, t1i, o, gen);
        }
        if (i < comp && o.bytes.size() >= sizeof(ResolveCommand)) {
          ResolveCommand ro;
          std::memcpy(&ro, o.bytes.data(), sizeof(ro));
          const uint32_t fo = NormalizeResolveSampleFlags(ro.flags, ro.source.sample_type);
          if ((fo & 0x300u) && same813(ro.source, false, i)) {
            ++in.write813;
            offender(N1State::kF2LazyClear813, i, t1i, o, ro.source.address);
          }
        }
        continue;
      }
      for (uint32_t st = 0; st < uint32_t(o.textures.size()); ++st)
        if ((o.used_texture_mask >> st & 1u) && o.textures[st] && o.textures[st]->generation == gen) {
          ++in.lazy823;
          offender(N1State::kF2LazySample823, i, t1i, o, st);
          break;
        }
      if (i < comp && o.pipeline_state) {
        uint32_t w813 = same813(o.pipeline_state->depth_stencil, true, i);
        for (const SurfaceDescriptor& d : o.pipeline_state->render_targets)
          if (const uint32_t m = same813(d, false, i); m && (!w813 || m < w813)) w813 = m;
        if (w813) {
          ++in.write813;
          offender(w813 == 1 ? N1State::kF2LazyWrite813Handle : N1State::kF2LazyWrite813Address, i, t1i, o,
                   rt0.address);
        }
      }
    }
    if (cmp) lite_old_ns += QcpuNowNs() - at_comp_ns;
    if (lite_scan) {
      const uint64_t t0 = cmp ? QcpuNowNs() : 0;
      const N1F2LiteAfter a = N1F2LiteAfterScan(*lv, comp + 1, n, gen, lt, cmd_hit, lite_reads);
      if (cmp) {
        lite_new_ns += QcpuNowNs() - t0;
        const uint32_t old_r = lazy[N1State::kF2LazyResolve823] - at_comp_lazy[N1State::kF2LazyResolve823];
        const uint32_t old_s = lazy[N1State::kF2LazySample823] - at_comp_lazy[N1State::kF2LazySample823];
        if (a.r823 != old_r || a.s823 != old_s) {
          lite_bad_after = true;
          lite_mismatch("after", uint64_t(old_r) << 32 | old_s, uint64_t(a.r823) << 32 | a.s823, comp);
        }
      } else {
        // today's counts and offender logs, in command order (offender logs a part's first hit only)
        in.lazy823 += a.r823 + a.s823;
        const auto apply = [&](uint32_t part, uint32_t count, size_t first, uint64_t key) {
          if (!count) return;
          offender(part, first, t1i, View(first), key);
          lazy[part] += count - 1u;
        };
        const auto apply_r = [&] { apply(N1State::kF2LazyResolve823, a.r823, a.r_first, gen); };
        const auto apply_s = [&] { apply(N1State::kF2LazySample823, a.s823, a.s_first, uint64_t(a.s_stage)); };
        if (a.r_first < a.s_first) {
          apply_r();
          apply_s();
        } else {
          apply_s();
          apply_r();
        }
      }
    }
    if (foreign) ++s.c.f2k_w813k;  // (F2-K: frames with a foreign-key write in (T1, T4) forgiven)
    w.key_foreign = foreign != 0;
    // the family T4's pipeline selects: exactly GetOrCreatePipeline's decision (quest_f2fam:: PixelOverrideSelected -
    // ResolvePipelineShaderOverrides plus the composite_filter / temporal forcing) with the filter latched here;
    // N1F2Arm goes late when the cvar moved by then, and pins it for the live frame (quest_composite_filter_pin_) so
    // the pipeline's lookup and split-mode key read this value. T4 is never temporal here (NdFinalCompositeIndex
    // refuses a temporal final composite).
    w.filter = REXCVAR_GET(gta4_quest_composite_filter);
    w.ps = t4.pipeline_state->pixel_shader_resource;
    w.override_family = quest_f2fam::PixelOverrideSelected(
        ResolvePipelineShaderOverrides(t4.pipeline_state->vertex_shader_resource,
                                       t4.pipeline_state->pixel_shader_resource, VK_SAMPLE_COUNT_1_BIT)
            .pixel_override,
        w.ps->hash, false, w.filter);
    in.module_ok = N1F2Patchable(w.ps, stage, w.override_family);
    family_refused = !in.module_ok;
#if !REX_PLATFORM_ANDROID
    // the draw layouts' push range is 48 bytes off Android: HdrTap's member at byte 48 and the edge push at 48..64
    // would be outside it (as the fog's want_edge).
    in.module_ok = false;
#endif
    w.t1_index = t1i;
    w.stage = stage;
    w.s813 = s813;
  } else if (candidates > 1) {
    in.t1.found = true;  // (two stages sampling resolves of 813: not the shape F2 hard-codes)
    in.t1.exponent = 1;
  }
  w.t4_index = comp;
  return done();
}

// The walk, after T4's own descriptor assignment (paged): the second assignment with the HDR stage's 2D view = 813's
// view at this point of the walk (after the swaps planned before T4). T4's fields are restored.
template <typename Key>
void Gta4NativeGraphicsSystem::N1F2WalkKey(NativeCommand& command, const Key& key) {
  if (n1_f2_walk_ != &command || !n1_) return;
  N1State::F2Walk& w = n1_->f2w;
  const uint32_t st = w.stage;
  NativeSurfaceImage* s = w.s813;
  if (!s || st >= key.images_2d.size() || !key.images_2d[st]) return;
  PreparedImageView cur;
  if (const auto it = prepared_surface_views_.find(s); it != prepared_surface_views_.end()) {
    cur = it->second;
  } else {
    if (!s->swap_descriptor_lifetime) {
      if (next_native_image_lifetime_ == std::numeric_limits<uint64_t>::max()) return;
      s->swap_descriptor_lifetime = ++next_native_image_lifetime_;
    }
    cur = PreparedImageView{s->resource.view, s->swap_descriptor_lifetime};
  }
  if (!cur.view || !cur.lifetime) return;
  Key alt = key;
  alt.images_2d[st] = cur.view;
  alt.image_lifetimes[st] = cur.lifetime;
  const uint32_t page = command.descriptor_page, copy = command.descriptor_copy;
  const auto tex = command.texture_descriptor_indices;
  const auto smp = command.sampler_descriptor_indices;
  const uint64_t image_epoch = command.image_descriptor_epoch, sampler_epoch = command.sampler_descriptor_epoch;
  const bool prepared = command.bindings_prepared;
  // (A failure switches the renderer to the cached backend, as for any draw: the walk restarts and plans again.)
  if (!QuestAssignIndexedWorkingSet(command, alt)) return;
  w.alt_page = command.descriptor_page;
  w.alt_copy = command.descriptor_copy;
  w.alt_tex = command.texture_descriptor_indices;
  w.alt_smp = command.sampler_descriptor_indices;
  w.alt_image_epoch = command.image_descriptor_epoch;
  w.alt_sampler_epoch = command.sampler_descriptor_epoch;
  w.view813 = cur.view;
  w.alt_ok = true;
  command.descriptor_page = page;
  command.descriptor_copy = copy;
  command.texture_descriptor_indices = tex;
  command.sampler_descriptor_indices = smp;
  command.image_descriptor_epoch = image_epoch;
  command.sampler_descriptor_epoch = sampler_epoch;
  command.bindings_prepared = prepared;
}

// N1TailPlan (bit 4, after TAIL's decision): F2's facts from the walk plan of this frame and its decision.
template <typename Facts>
void Gta4NativeGraphicsSystem::N1F2Plan(Facts& f, uint32_t submitted_frame, bool tail_planned) {
  N1State& s = *n1_;
  const N1State::F2Walk& w = s.f2w;
  const bool walk = w.frame == submitted_frame;
  f.t1_exp = walk && w.reason == quest_n1::kRsT1Exp;
  f.t1_shape = !walk || w.reason == quest_n1::kRsT1Shape || w.reason == quest_n1::kRsNoComposite;
  f.f2_lazy = walk && w.reason == quest_n1::kRsF2Lazy;
  f.f2_module = walk && (w.reason == quest_n1::kRsF2Module || (w.reason == quest_n1::kRsOk && !w.alt_ok));
  ++s.c.f2_frames;
  const quest_n1::NdN1Reason why = quest_n1::N1DecideF2(f, false);
  if (why != quest_n1::kRsOk || !tail_planned) {
    ++s.c.f2_refuse[why != quest_n1::kRsOk ? why : quest_n1::kRsF2Module];  // (T4 not the walk's: f2_module)
    return;
  }
  // (fail closed - the fog's warm frame, nd_fog.inc) the first frame of a (shader, stage, family) builds the
  // HdrTap pipeline(s) at T4's lookup while T1 and T4 record the legacy way; a failure there refuses the family at
  // plan time (N1F2Patchable) - never a live frame whose T1 was already dropped.
  if (w.t4_index >= current_frame_.size()) {
    ++s.c.f2_refuse[quest_n1::kRsF2Module];
    return;
  }
  if (!N1F2Warmed(w.ps, w.override_family)) {
    ++s.c.f2_warm;
    n1_f2_t4_ = Id(w.t4_index);  // (T4 not merged into an earlier run: its own lookup is reached)
    n1_f2_cmd_ = &Cmd(w.t4_index);
    n1_f2_warm_ = true;
    return;
  }
  n1_frame_.f2 = quest_n1::kF2Planned;
  n1_frame_.f2_t1 = w.t1_index;
  n1_frame_.f2_t4 = w.t4_index;
  n1_f2_t4_ = Id(w.t4_index);
}

// The warm state of a family of T4's shader at the current stage (N1F2ShaderStore::Entry::warmed).
bool Gta4NativeGraphicsSystem::N1F2Warmed(const NativeShader* shader, bool override_family) {
  if (!shader) return false;
  N1F2ShaderStore& store = N1F2Store();
  std::lock_guard lock(store.mutex);
  const auto it = store.entries.find(shader);
  return it != store.entries.end() && it->second.hash == shader->hash &&
         (it->second.warmed >> (override_family ? 1 : 0) & 1u);
}
void Gta4NativeGraphicsSystem::N1F2WarmDone(const NativeShader* shader, bool override_family, bool ok) {
  if (!shader) return;
  N1F2ShaderStore& store = N1F2Store();
  std::lock_guard lock(store.mutex);
  const auto it = store.entries.find(shader);
  if (it == store.entries.end() || it->second.hash != shader->hash) return;
  const uint8_t bit = uint8_t(1u << (override_family ? 1 : 0));
  if (ok) it->second.warmed |= bit;
  else it->second.warm_failed |= bit;
}

// The record loop's resolve at T1 while F2 is planned: not recorded here (deferred to T4's arm). True: skip it.
bool Gta4NativeGraphicsSystem::N1F2DeferT1() {
  if (n1_frame_.f2 != quest_n1::kF2Planned) return false;
  n1_frame_.f2 = quest_n1::kF2Deferred;
  N1State& s = *n1_;
  N1State::F2Walk& w = s.f2w;
  // a key-rule frame O-F2 will sample: T1 recorded HERE, at its own place (the loop records it: false), so O-F2's B
  // reads the no-F2 823 and the oracle sees any change of 813 between T1 and T4. The frame is still deferred-state
  // for the arm (T4 goes live, its late T1 is already done; not live: T4 legacy on the in-place 823 - the exact
  // picture). No guard on such a frame: its picture is proved by the oracle itself. (F2-E) the edge bit latched for
  // the frame here; under it the sample slots alternate in place / band-checked (quest_n1::N1F2EdgeInPlace)
  // the value N1Latch took with the bits, not a mid-frame read
  n1_frame_.f2_edge_on = ((s.cxMode ? 1u : s.f2_edge_cvar) & quest_n1::kN1F2EdgeOn) != 0;
  // (F2-E form A) the band's scope form latched with it: the frame's band T1 / band T4 (live, O-F2's in-place band T1
  // and replay A) take one form (0 = today's scope per rect)
  n1_frame_.f2_band = n1_frame_.f2_edge_on
                          ? uint8_t(s.f2_band_cvar & quest_n1::kN1F2BandMergeMask)
                          : uint8_t(0);
  const bool oracle = ((s.bits & quest_n1::kN1Oracle) != 0 || s.cxMode==2 || s.cxMode==3);
  if (n1_frame_.f2_edge_on
          ? quest_n1::N1F2EdgeInPlace(w.key_rule, oracle, s.n, s.f2_live_count + 1, w.key_foreign)
          : quest_n1::N1F2KeyInPlace(w.key_rule, oracle, s.n, s.f2_live_count + 1, w.key_foreign)) {
    n1_frame_.f2_inplace = true;
    n1_frame_.f2_t1_done = true;  // (N1F2RecordT1 at the arm records nothing more)
    ++s.c.f2k_inplace;
    if (w.key_foreign) ++s.c.f2k_inplace_foreign;
    return false;
  }
  ++s.c.t1_deferred;
  // (F2-K) 813's writer serial / image / view where T1 stood: N1F2Arm compares them (quest_n1::N1F2KeyGuard)
  if (w.key_rule && w.s813) {
    w.key_noted = true;
    w.key_serial = w.s813->aspect_content.color.writer_serial;
    w.key_image = w.s813->resource.image;
    w.key_view = w.s813->resource.view;
  }
  return true;
}

// The deferred T1 recorded now (the caller ended the open scope): exactly the command the loop skipped.
void Gta4NativeGraphicsSystem::N1F2RecordT1(VkCommandBuffer command_buffer, uint32_t submitted_frame) {
  if (n1_frame_.f2_neg813) {  // (F2-K c3: the write between T1 and T4 the in-place oracle must see; scope ended)
    n1_frame_.f2_neg813 = false;
    N1F2Neg813(command_buffer);
  }
  if (n1_frame_.f2_t1_done || n1_frame_.f2_t1 >= current_frame_.size()) return;
  n1_frame_.f2_t1_done = true;
  const bool ok = RecordResolve(command_buffer, Cmd(n1_frame_.f2_t1), submitted_frame);
  if (!ok && n1_->c.t1_failed++ < 8) NfgLog("n1 f2: the deferred T1 failed to record (823 keeps an older picture)");
}

// T4's arm point (after N1TailArm, the scope may still be open). True: the caller ends the scope and calls
// N1F2RecordT1. Live: T4's fields become the second assignment's and the pipeline lookup takes HdrTap.
bool Gta4NativeGraphicsSystem::N1F2Arm(VkCommandBuffer command_buffer, size_t command_index) {
  N1State& s = *n1_;
  if (n1_frame_.f2 == quest_n1::kF2Off || command_index != n1_frame_.f2_t4) return false;
  bool armed = n1_frame_.tail == quest_n1::kTsArmed && s.f2w.alt_ok && !s.f2_failed;
  // HdrTap must read the VkImage T1 would have read here: RecordResolve's content source (the placement owner's image
  // when the source has one), with content, and no open R3 debt on it (T1 would pay it first; the arm may sit inside
  // T4's scope, so the debt is not paid here: such a frame goes late - T1 recorded, T4 legacy).
  if (armed && n1_frame_.f2 == quest_n1::kF2Deferred && !N1F2SourceOk()) {
    armed = false;
    ++s.c.f2_src_late;
  }
  // the composite filter moved since the plan (a menu change): the family the plan proved may not be the one the
  // pipeline would take - late (T1 recorded here, T4 legacy)
  if (armed && n1_frame_.f2 == quest_n1::kF2Deferred && REXCVAR_GET(gta4_quest_composite_filter) != s.f2w.filter) {
    armed = false;
    ++s.c.f2_fam_late;
  }
  // (F2-K) the key rule's record-time guard: 813 unchanged since T1's place (serial / image / view) and the view the
  // walk bound for HdrTap is 813's view now. A mismatch is a defect of the walk's proof: the frame goes late (T1
  // recorded here, T4 legacy) and is counted; the oracle (O-F2) must show 0 of them.
  // A mismatch latches the key rule off for the process (N1F2KeyLatch: one log line); an in-place frame has no guard
  // (T1 stood at its own place).
  if (s.f2w.key_rule && n1_frame_.f2 == quest_n1::kF2Deferred && !n1_frame_.f2_inplace) {
    const N1State::F2Walk& w = s.f2w;
    const uint32_t m =
        !w.key_noted || !w.s813
            ? 1u
            : quest_n1::N1F2KeyGuard(w.key_serial, w.s813->aspect_content.color.writer_serial,
                                     NativeVulkanHandleIdentity(w.key_image),
                                     NativeVulkanHandleIdentity(w.s813->resource.image),
                                     NativeVulkanHandleIdentity(w.key_view),
                                     NativeVulkanHandleIdentity(w.s813->resource.view),
                                     NativeVulkanHandleIdentity(w.view813));
    for (uint32_t k = 0; k < 4; ++k)
      if (m >> k & 1u) ++s.c.f2k_guard[k];
    if (m && armed) {
      armed = false;
      ++s.c.f2k_late;
    }
    if (m && !s.f2k_latched) {
      s.f2k_latched = quest_n1::N1F2KeyLatch(s.f2k_latched, m);
      NfgLog(fmt::format("n1 f2k LATCHED OFF: the arm guard saw 813 change between T1 (index {}) and T4 (index {}) - "
                         "mismatch {:#x} (1 serial, 2 image, 4 view, 8 the walk's view); this frame T1 late (not "
                         "exact), the key rule stays off until a restart (address rule)",
                         n1_frame_.f2_t1, command_index, m));
    }
  }
  // (F2-E) the edge path's arm refusal (late: T1 recorded here, T4 legacy - exact): T4 blends colour 0 (a second draw
  // of the band over HdrTap's would not reproduce one draw).
  // (F2-E under T4 foveation) gta4_quest_vrs_post's T4 bit no longer refuses here: T4's scope rate is captured after
  // its draw (N1F2NoteT4Rate) and the band passes / O-F2's replays take the same map with rects snapped to whole rate
  // texels (N1F2EdgeV); what cannot be proven falls back at V (f2efov[fb...]). f2_fov_maybe: T4's scope is hinted this
  // frame (O-F2's controls add c5).
  const bool edge = armed && n1_frame_.f2 == quest_n1::kF2Deferred && n1_frame_.f2_edge_on;
  if (edge) {
    ++s.c.f2e_frames;
    const NativeCommand& t4c = Cmd(command_index);
    n1_frame_.f2_fov_maybe = (vrs_post_bits_ & quest_vrspost::kBitT4) && vrs_post_t4_ == command_index;
    const uint8_t why = (NativeBlendEnableMask(t4c.fixed_function_state.blend_controls, 1u) & 1u)
                            ? quest_n1::kEdBlend
                            : quest_n1::kEdOk;
    if (why != quest_n1::kEdOk) {
      ++s.c.f2e_fb[why];
      armed = false;
    } else if (quest_n1::N1F2WinRefuse(s.f2e_win)) {
      // the eye windows moved since the last whole-eye
      // frame: refused here like blend (T1 recorded here, T4 legacy - today's path) until a whole-eye frame
      // (quest_n1::N1F2WinFrame); f2ewin[ref]
      ++s.c.f2e_wref;
      armed = false;
#if REX_PLATFORM_ANDROID
      // (Q3S PHASE A, quest/stereo/q3s_phase_logic.h) only a real whole-eye frame clears the history: ask for one (a
      // no-op unless debug.gta4.q3s_whole routes the scheduled refreshes)
      quest_stereo::Q3sWholeAsk(quest_stereo::kQ3sAskF2Win);
#endif
    }
  }
  const bool edge_live = edge && armed;
  uint8_t sample = 0;
  if (armed && n1_frame_.f2 == quest_n1::kF2Deferred)
    sample = n1_frame_.f2_inplace
                 ? quest_n1::N1F2InPlaceSampleKind((s.bits & quest_n1::kN1Neg) != 0, s.f2_ctl_next)
             : edge_live
                 ? quest_n1::N1F2EdgeSampleKind(s.f2_live_count + 1, s.n, ((s.bits & quest_n1::kN1Oracle) != 0 || s.cxMode==2 || s.cxMode==3),
                                                (s.bits & quest_n1::kN1Neg) != 0, s.f2_ctl_next,
                                                n1_frame_.f2_fov_maybe, n1_frame_.f2_band)
                 : quest_n1::N1F2SampleKind(s.f2_live_count + 1, s.n, ((s.bits & quest_n1::kN1Oracle) != 0 || s.cxMode==2 || s.cxMode==3),
                                            (s.bits & quest_n1::kN1Neg) != 0, s.f2_ctl_next);
  // This control only changes replay A. Never clear a live image for a negative control.
  if (s.cxMode==3 && sample==1) sample=2;
  // (F2-K c3) the in-place control: 813 cleared at the arm (N1F2RecordT1 -> N1F2Neg813, scope ended)
  if (sample == 4) n1_frame_.f2_neg813 = true;
  // (F2-E form A, c6 = kind 7) the merged scope whose last draw this frame drops: the band T1's or the band T4's in turn
  if (sample == 7) n1_frame_.f2_c6 = quest_n1::N1F2C6Side(n1_frame_.f2_band, s.f2_c6_next);
  // (F2-E) a band-checked sample records no T1 here: the band T1 at V, the full T1 between O-F2's A and B
  const bool checked = edge_live && sample != 0 && !n1_frame_.f2_inplace;
  const quest_n1::N1F2Act act = quest_n1::N1F2AtArm(n1_frame_.f2, armed, sample != 0 && !checked);
  n1_frame_.f2 = act.state;
  if (act.state == quest_n1::kF2Live) {
    ++s.f2_live_count;
    NativeCommand& t4 = Cmd(command_index);
    N1State::F2Walk& w = s.f2w;
    w.leg_page = t4.descriptor_page;
    w.leg_copy = t4.descriptor_copy;
    w.leg_tex = t4.texture_descriptor_indices;
    w.leg_smp = t4.sampler_descriptor_indices;
    w.leg_image_epoch = t4.image_descriptor_epoch;
    w.leg_sampler_epoch = t4.sampler_descriptor_epoch;
    w.leg_view = w.stage < t4.quest_sampled_views.size() ? t4.quest_sampled_views[w.stage] : VK_NULL_HANDLE;
    // (the compact shared key dedupes by quest_binding_id - equal ids carry equal index arrays: the alt arrays get an
    // id of their own; no id is introduced where the walk issued none)
    w.leg_binding_id = t4.quest_binding_id;
    w.alt_binding_id = w.leg_binding_id ? ++quest_next_binding_id_ : 0;
    N1F2UseAlt(t4, true);
    quest_composite_filter_pin_ = w.filter;  // (until N1F2Presented)
    ++s.c.f2_fam[w.override_family ? 1 : 0];
    s.f2_target_ok = false;  // (N1TailRedirect saves T4's redirected target of this frame)
    n1_f2_cmd_ = &t4;
    n1_f2_variant_ = quest_n1::kN1F2Variant;
    n1_f2_cb_ = command_buffer;
    n1_frame_.f2_sample = sample;
    if (sample) n1_f2_v_ = command_index;
    if (edge_live) {  // (F2-E) the band work at V (N1F2V -> N1F2EdgeV)
      n1_frame_.f2_edge = true;
      n1_frame_.f2_edge_checked = checked;
      n1_f2_v_ = command_index;
      if (n1_frame_.f2_inplace) ++s.c.f2e_inplace;
      if (checked) ++s.c.f2e_checked;
    }
    if (!act.record_t1) {
      ++s.c.t1_elided;
      s.f2_stale_gen = s.f2w.t1_gen;  // (GPU7 F2N) the next walk plans check this generation's early readers
    }
  } else if (act.state == quest_n1::kF2Late) {
    ++s.c.t1_late;
  }
  return act.record_t1;
}

// At T4's arm (record time): T1's content source is 813 itself (no placement owner, or its image is 813's), 813 holds
// colour content, and no R3 debt is open on it (D1's surface, or D4's debt (e) by surface / image / key).
bool Gta4NativeGraphicsSystem::N1F2SourceOk() {
  const N1State::F2Walk& w = n1_->f2w;
  NativeSurfaceImage* s813 = w.s813;
  if (!s813 || !s813->ever_written || !s813->aspect_content.Has(VK_IMAGE_ASPECT_COLOR_BIT)) return false;
  if (n1_frame_.f2_t1 >= current_frame_.size()) return false;
  const NativeCommand& t1 = Cmd(n1_frame_.f2_t1);
  if (t1.bytes.size() < sizeof(ResolveCommand)) return false;
  ResolveCommand r;
  std::memcpy(&r, t1.bytes.data(), sizeof(r));
  const NativePlacementOwner* owner = FindPlacementOwner(r.source, false);
  if (owner && owner->image != s813) return false;
  if (g_nd_r3_debts.open) {
    if (NdR3DebtOpen(kNdR3DebtA) && nd_r3_plan_ && nd_r3_plan_->d1.surface == s813) return false;
    if (NdR3DebtOpen(kNdR3DebtE) && nd_r3_chain_) {
      const auto& e = nd_r3_chain_->debt_e;
      if (e.surface == s813 || s813->resource.image == e.image ||
          NdR3ChainAccess::Key(s813->descriptor).Same(e.key))
        return false;
    }
  }
  return true;
}

// T4's descriptor fields: the second assignment (alt) or its own (legacy).
void Gta4NativeGraphicsSystem::N1F2UseAlt(NativeCommand& t4, bool alt) {
  const N1State::F2Walk& w = n1_->f2w;
  t4.descriptor_page = alt ? w.alt_page : w.leg_page;
  t4.descriptor_copy = alt ? w.alt_copy : w.leg_copy;
  t4.texture_descriptor_indices = alt ? w.alt_tex : w.leg_tex;
  t4.sampler_descriptor_indices = alt ? w.alt_smp : w.leg_smp;
  t4.image_descriptor_epoch = alt ? w.alt_image_epoch : w.leg_image_epoch;
  t4.sampler_descriptor_epoch = alt ? w.alt_sampler_epoch : w.leg_sampler_epoch;
  if (w.stage < t4.quest_sampled_views.size()) t4.quest_sampled_views[w.stage] = alt ? w.view813 : w.leg_view;
  t4.quest_binding_id = alt ? w.alt_binding_id : w.leg_binding_id;
}

// N1TailRedirect disarmed TAIL at T4's own target after the arm. True: the caller ends the open scope and calls
// N1F2RecordT1 (T4 then records the legacy way).
bool Gta4NativeGraphicsSystem::N1F2OnDisarm() {
  if (n1_frame_.f2 != quest_n1::kF2Live) return false;
  const quest_n1::N1F2Act act = quest_n1::N1F2OnDisarm(n1_frame_.f2, n1_frame_.f2_t1_done);
  n1_frame_.f2 = act.state;
  if (n1_f2_cmd_) N1F2UseAlt(*const_cast<NativeCommand*>(n1_f2_cmd_), false);
  n1_f2_cmd_ = nullptr;
  n1_f2_v_ = SIZE_MAX;
  n1_frame_.f2_edge = n1_frame_.f2_edge_checked = false;  // (nothing of the band recorded yet; the full T1 now)
  ++n1_->c.f2_lost;
  if (n1_->c.f2_lost <= 8) NfgLog("n1 f2 lost: TAIL disarmed at T4's own target (T1 recorded there, T4 legacy)");
  return act.record_t1;
}

// N1TailAttach, T4's target (the first redirected attach) on a live F2 frame: 813 -> SHADER_READ_ONLY after the
// target transition moved it to COLOR_ATTACHMENT (its attachment is E's view: T4 samples it, nothing renders into it).
void Gta4NativeGraphicsSystem::N1F2Read813(VkCommandBuffer command_buffer) {
  n1_frame_.f2_813_read = true;
  NativeSurfaceImage* s = n1_frame_.src813;
  if (!s || s->layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) return;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(s->layout, VK_IMAGE_ASPECT_COLOR_BIT);
  VkImageMemoryBarrier b{};
  b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  b.srcAccessMask = sync.access;
  b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  b.oldLayout = s->layout;
  b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = s->resource.image;
  b.subresourceRange = ui::vulkan::util::InitializeSubresourceRange();
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  vulkan_provider->vulkan_device()->functions().vkCmdPipelineBarrier(
      command_buffer, sync.stages, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
  s->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

// F2-K c3 (bit 32 on an in-place key frame): the negative control of the in-place O-F2 - 813's colour cleared to
// magenta at T4's arm, i.e. a write of 813 between T1 (recorded at its own place: 823 holds the true
// 813) and T4. A (HdrTap on 813) must then differ from B (legacy on 823): c3 seen. Outside any scope (the caller ended
// it); the stereo tape twins the clear to the right eye (WClearColorImage outside a scope). The picture of this frame
// is wrong on purpose (negative controls never run in fps laps). 813 goes back to its layout.
void Gta4NativeGraphicsSystem::N1F2Neg813(VkCommandBuffer command_buffer) {
  NativeSurfaceImage* s = n1_frame_.src813 ? n1_frame_.src813 : (n1_ ? n1_->f2w.s813 : nullptr);
  if (!s || !s->resource.image || !command_buffer) return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  const VkImageLayout old = s->layout;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(old, VK_IMAGE_ASPECT_COLOR_BIT);
  VkImageMemoryBarrier b{};
  b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  b.srcAccessMask = sync.access;
  b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  b.oldLayout = old;
  b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = s->resource.image;
  b.subresourceRange = ui::vulkan::util::InitializeSubresourceRange();
  dfn.vkCmdPipelineBarrier(command_buffer, sync.stages, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                           &b);
  VkClearColorValue magenta{};
  magenta.float32[0] = 1.0f;
  magenta.float32[2] = 1.0f;
  magenta.float32[3] = 1.0f;
  dfn.vkCmdClearColorImage(command_buffer, s->resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &magenta, 1,
                           &b.subresourceRange);
#if REX_PLATFORM_ANDROID
  // (c3 fix) the tape's clear hook does not twin an out-of-scope clear (TransferTwins needs a source): the right
  // eye's 813 kept its picture and c3 was blind there. The twin clear is queued here, between the twinned barriers.
  if (quest_stereo::NdTwinClearColor(command_buffer, s->resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, magenta,
                                     b.subresourceRange))
    ++n1_->c.f2k_neg813_r;
#endif
  if (old == VK_IMAGE_LAYOUT_UNDEFINED) {
    s->layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  } else {
    const NativeImageLayoutSynchronization back = ImageLayoutSynchronization(old, VK_IMAGE_ASPECT_COLOR_BIT);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = back.access;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.newLayout = old;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, back.stages, 0, 0, nullptr, 0, nullptr, 1,
                             &b);
  }
  ++n1_->c.f2k_neg813;
}

// ---- F2-E (gta4_quest_n1_f2_edge bit 1; quest_n1::N1F2EdgePlanOf) ----
// V of an F2-E frame (the first command after T4, the scope ended, before any HUD draw into E): the plan's T1 rects
// written (the band T1), then T4's own module on 823 drawn into E per legacy rect over HdrTap's picture. A refused
// plan (no window / open bounds, too many rects, a rect missing a window) falls back to the full T1 + T4 legacy over
// the whole image (each eye clamped to its window by the tape): today's legacy picture. No usable target for the
// redraw (unknown / with depth, E not in COLOR_ATTACHMENT, T4 not drawn) leaves HdrTap's band (today's F2(-K)) and
// counts broken, as does a failed record (expected 0). Returns true on the exact band path.
// (F2-E under T4 foveation) right after T4's live draw on an F2-E frame, its scope still open: the rate identity of
// that scope (quest_stereo::NdVrsPostScopeRate: 0 = 1x1, > 0 = the post map, -1 = unknown) and the hint word it was
// begun with (VrsPostHint's rule for T4's index: a post map is taken only by a hinted, non-presenter, non-reflection
// scope - quest_vrspost::Decide - so the flags are clear).
void Gta4NativeGraphicsSystem::N1F2NoteT4Rate(VkCommandBuffer command_buffer) {
  int32_t level = 0;
  uint64_t view = 0;
  uint32_t texel = 0;
  bool keep = false;
#if REX_PLATFORM_ANDROID
  level = quest_stereo::NdVrsPostScopeRate(command_buffer, &view, &texel);
  keep = level > 0 && quest_stereo::NdScopePipelineKeep(command_buffer);  // (T4's draw just bound it)
#else
  (void)command_buffer;
#endif
  // the captured rate is kept as it is - also a map T4's own hint rule would not ask for (hint 0): N1F2EdgeV then
  // falls back (quest_n1::N1F2FovWhy: unknown) and checks that pass against this rate (quest_n1::N1F2BandExpect) -
  // begun without a word it shades 1x1, a mismatch: counted broken, never unproven
  const uint32_t hint = level > 0 ? quest_vrspost::HintFor(vrs_post_bits_, n1_frame_.t4_index, vrs_post_t4_, SIZE_MAX,
                                                           false, false)
                                  : 0u;
  n1_frame_.f2_t4_level = level;
  n1_frame_.f2_t4_view = view;
  n1_frame_.f2_t4_texel = texel;
  // (kHintN1: the band passes / O-F2's replays are decided as T4 but kept out of the vrs-post line)
  n1_frame_.f2_t4_hint = hint ? hint | quest_vrspost::kHintN1 : 0u;
  n1_frame_.f2_t4_keep = keep;
  // (f2e-fov-fix) TAA still due after T4: V must come before its hook (quest_n1::N1F2VDue; counted at V, vtaa[...])
  n1_frame_.f2_taa_t4 = taa_due_ != SIZE_MAX;
}

// TaaAtCommand's end (quest/deferred/nd_taa.inc finish): `wrote` = TAA's output reached the composite target this frame
// (SHARPEN AUTO's own rule). Counts the eyes of this frame's O-F2 sample whose E window was copied before that write
// (f2efov vtaa[..,e_taa]; quest_n1::N1F2NoteTaaAfterE). A counter only: nothing recorded.
void Gta4NativeGraphicsSystem::N1F2NoteTaaWrite(bool wrote) {
  if (!n1_) [[likely]] return;
  N1State& s = *n1_;
  const N1State::F2Oracle& o = s.f2o;
  quest_n1::N1F2NoteTaaAfterE(s.c.f2e_fov, wrote, o.pending, o.frame == s.c.frames, o.e_eyes);
  if (wrote && s.cxExact && taa_ && taa_->eye_fuse.cxf2_hit) {
    ++s.c.cxDirect;
    if (o.pending && o.frame==s.c.frames && o.cxP) s.f2o.cxLive=true;
  }
}

// (F2C; quest_n1::N1F2BandTargetOf) V of an F2 frame, before its band work / O-F2: where T4's output is. TAA DIRECT
// staged T4 into its private P (the T4 hook set N1Frame::f2_taa_p): T4 wrote P and TAA's FULL 259 reads P, so the
// band passes must go there and O-F2's live image is P. P must still be staged for this frame's E, the size of T4's
// target, with its view + twin, RGBA8 (T4's target format, P's); else fail closed (quest_n1::N1F2FallbackOf): T4's
// output into THIS frame's E only where that is exact (P -> E by TaaEyeRecover when P is staged for E; P -> E
// directly when P is staged for another dest; nothing when an earlier recovery already put it into E), else F2
// latched off at once (N1State::f2_failed) - and the band into E as before, never a blind draw into P, never a copy
// into another image. Decided once per frame (N1Frame::f2_bt).
uint8_t Gta4NativeGraphicsSystem::N1F2CBandTarget(VkCommandBuffer command_buffer) {
  quest_n1::N1F2PFacts f;
  f.staged_t4 = n1_frame_.f2_taa_p;
  TaaEyeGpu* ef = taa_ ? &taa_->eye_fuse : nullptr;
  if (f.staged_t4 && ef) {
    const N1State& s = *n1_;
    f.staged_now = ef->staged;
    f.dest_e = ef->dest && ef->dest == n1_frame_.eye;
    f.p_view = ef->scene && ef->view[0] && ef->view[1];
    f.size_ok = s.f2_target_ok && ef->width == s.f2_target.width && ef->height == s.f2_target.height;
    f.format_ok = s.f2_target.color_formats[0] == VK_FORMAT_R8G8B8A8_UNORM;
  }
  const uint8_t bt = quest_n1::N1F2BandTargetOf(f);
  if (bt == quest_n1::kN1BtFallback) [[unlikely]] {
    N1State& s = *n1_;
    uint8_t fb = quest_n1::N1F2FallbackOf(f);
    // (retarget) TaaEyeRecover's barriers take its target from COLOR_ATTACHMENT, as E is while the shell holds it; any
    // other E layout = no exact copy (lost: F2 latched off)
    if (fb == quest_n1::kN1FbRetargetE && s.shell.layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) [[unlikely]]
      fb = quest_n1::kN1FbLost;
    static constexpr const char* kFbNames[] = {"P -> E recovered", "P -> this E (dest was another image)",
                                               "E already holds T4 (unstaged earlier)", "LOST (no exact copy)"};
    if (ef && n1_frame_.t4_drawn) {
      if (fb == quest_n1::kN1FbRecoverE) TaaEyeRecover(taa_->device, *ef, command_buffer);
      else if (fb == quest_n1::kN1FbRetargetE) TaaEyeRecover(taa_->device, *ef, command_buffer, n1_frame_.eye);
    }
    if (quest_n1::N1F2FallbackLatchesOff(fb)) {
      s.f2_failed = true;  // (F2 off until gta4_quest_n1 changes, as a failed HdrTap pipeline)
      ++s.c.f2c_fb_off;
    }
    n1_frame_.f2_taa_p = false;
    ++s.c.f2c_fb;
    if (s.c.f2c_fb <= 8 || quest_n1::N1F2FallbackLatchesOff(fb))
      NfgLog(fmt::format("n1 f2c fallback: T4 in P but V saw staged={} dest_e={} p_view={} size_ok={} format_ok={} - "
                         "{}, the band into E (stock TAA this frame){}",
                         f.staged_now ? 1 : 0, f.dest_e ? 1 : 0, f.p_view ? 1 : 0, f.size_ok ? 1 : 0,
                         f.format_ok ? 1 : 0, kFbNames[fb],
                         quest_n1::N1F2FallbackLatchesOff(fb) ? "; F2 latched OFF until gta4_quest_n1 changes" : ""));
  }
  n1_frame_.f2_bt = bt;
  return bt;
}

bool Gta4NativeGraphicsSystem::N1F2EdgeV(VkCommandBuffer command_buffer, NativeCommand& t4, uint32_t submitted_frame) {
  N1State& s = *n1_;
  s.f2e_n = 0;
  const uint32_t w = s.f2_target.width, h = s.f2_target.height;
  // (F2C) the band's target: P (TAA DIRECT's T4 output, checked by N1F2CBandTarget) or E (as before: the shell's layout)
  const bool band_p = n1_frame_.f2_bt == quest_n1::kN1BtP;
  const VkImageView band_view = band_p ? taa_->eye_fuse.view[0] : s.f2_target.color_views[0];
  const bool band_layout_ok = band_p || n1_->shell.layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  uint8_t why = quest_n1::kEdOk;
  quest_n1::N1F2EdgePlan plan;
  // (F2-E under T4 foveation) the rate of T4's own scope in E: fov = a map (or unknown). The band passes begin with
  // T4's hint word and must take T4's map (checked per pass); the legacy rects are snapped outward to whole rate
  // texels (quest_n1::N1F2EdgePlanOf grid, proof quest_n1::N1F2EdgeCoversFov); a texel that is not a whole number of
  // coarse quads / an unknown rate falls back (the full T1 + T4 legacy over the whole window, under T4's map)
  const quest_n1::N1F2Rate rate{n1_frame_.f2_t4_level, n1_frame_.f2_t4_view, n1_frame_.f2_t4_texel};
  const bool fov = rate.level != 0;
  // (unknown, rate not captured: the whole-window fallback pass takes the hint T4's index gets from VrsPostHint's rule,
  // unchecked - NdVrsPostScopeRate -1 right after T4's own draw in its open depth-less scope with the square post texel
  // is not expected; counted fov unknown, the validator FAILs. A captured map without T4's hint word: hint 0, the
  // fallback pass checked against the captured rate)
  const uint32_t hint_rule =
      rate.level < 0 ? quest_vrspost::HintFor(vrs_post_bits_, n1_frame_.t4_index, vrs_post_t4_, SIZE_MAX, false, false)
                     : 0u;
  const uint32_t hint = rate.level > 0   ? n1_frame_.f2_t4_hint
                        : hint_rule != 0 ? hint_rule | quest_vrspost::kHintN1
                                         : 0u;
  uint64_t px_band0 = 0;
  if (!s.f2_target_ok || !w || !h || s.f2_target.depth_view || !n1_frame_.t4_drawn || !band_layout_ok || !band_view) {
    why = quest_n1::kEdTarget;
  } else {
    // (open bounds - N1F2PushEdge saw no windowed scope - is not proven windowless: fall back)
    const quest_n1::N1F2Rect whole{0, 0, w, h};
    const auto same = [](const quest_n1::N1F2Rect& a, const quest_n1::N1F2Rect& b) {
      return a.x0 == b.x0 && a.y0 == b.y0 && a.x1 == b.x1 && a.y1 == b.y1;
    };
    const bool both=same(s.f2_win[0], whole) && same(s.f2_win[1], whole);
    const bool direct=s.cxScene && s.cxView && s.cxCb==command_buffer && s.cxTaped &&
        taa_ && taa_->eye_fuse.staged && taa_->eye_fuse.scene==s.cxScene &&
        taa_->eye_fuse.dest==n1_frame_.eye && taa_->eye_fuse.view[0]==s.cxView &&
        s.f2_target.color_views[0]==s.cxView && n1_frame_.f2_813_read && n1_frame_.src813 &&
        n1_frame_.src813->width==w && n1_frame_.src813->height==h && w==1440 && h==1488 &&
        n1_frame_.f2_taa_t4 && taa_due_!=SIZE_MAX && !s.f2e_win.dirty && n1_frame_.tail_redirects==1;
    // kEdNoWindow is still mandatory for every old or ambiguous sentinel.
    if ((both || s.cxScene) && !(both && direct)) {
      why = quest_n1::kEdNoWindow;
    } else if ((why = quest_n1::N1F2FovWhy(rate, hint)) == quest_n1::kEdOk) {
      plan = quest_n1::N1F2EdgePlanOf(s.f2_win, w, h, quest_n1::kN1F2EdgeBand, quest_n1::kN1F2EdgeReach,
                                      quest_n1::N1F2FovGrid(rate));
      why = plan.why;
      if (s.cxScene && (why!=quest_n1::kEdOk || plan.n)) why=quest_n1::kEdNoWindow;
      if (fov && why == quest_n1::kEdOk) {  // (the cost of the snapping: the unsnapped plan's legacy area)
        const quest_n1::N1F2EdgePlan p0 = quest_n1::N1F2EdgePlanOf(s.f2_win, w, h);
        if (p0.why == quest_n1::kEdOk) px_band0 = quest_n1::N1F2RectsArea(p0.legacy.data(), p0.n);
      }
    }
  }
  const auto vk = [](const quest_n1::N1F2Rect& r) {
    return VkRect2D{{int32_t(r.x0), int32_t(r.y0)}, {r.x1 - r.x0, r.y1 - r.y0}};
  };
  s.f2e_t1n = 0;  // (the plan's T1 rects: O-F2's in-place slot writes them at V before its A replay)
  ++s.c.f2e_fb[why];  // (kEdOk counts nothing printed: fb[] starts at no_window)
  if (why == quest_n1::kEdOk) {
    for (uint32_t i = 0; i < plan.n; ++i) {
      s.f2e_rects[i] = vk(plan.legacy[i]);
      s.f2e_t1[i] = vk(plan.t1[i]);
    }
    s.f2e_n = s.f2e_t1n = plan.n;
  } else if (why != quest_n1::kEdTarget) {
    s.f2e_rects[0] = VkRect2D{{0, 0}, {w, h}};
    s.f2e_n = 1;
  }
  // (the windows moved since the last whole-eye frame - quest_n1::N1F2WinDirty; counted. The arm refuses such a
  // frame (N1F2WinRefuse): expected 0 here)
  if (why != quest_n1::kEdTarget && s.f2e_win.dirty) ++s.c.f2e_wdirty;
  bool ok = why != quest_n1::kEdTarget;
  // T1: the band rects (an exact plan; c4 = kind 5 writes them magenta instead), or the full T1 (fallback); none when T1
  // already stood at its own place (an in-place frame: 823 is whole)
  if (ok && !n1_frame_.f2_t1_done) {
    if (why == quest_n1::kEdOk) {
      if (s.f2e_t1n)
        ok = N1F2EdgeT1(command_buffer, submitted_frame, s.f2e_t1.data(), s.f2e_t1n, n1_frame_.f2_sample == 5);
    } else {
      ok = N1F2FullT1(command_buffer, submitted_frame);
      if (n1_frame_.f2_sample == 5) ++s.c.f2e_c4_full;  // (c4 on a fallback frame: no band to clear, blind)
    }
  }
  if (ok && s.f2e_n) {
    NdDrHooks hooks;
    NdDrSuspendHooks(hooks);
    // (F2-E under T4 foveation) every pass begins with T4's hint word and must take T4's rate. Checked whenever T4's
    // rate was captured (quest_n1::N1F2BandExpect): a map, and also 1x1 (no hint: a depth-less scope cannot take a map
    // today - FoveationFor needs depth, PostFoveationFor a hint - so a pass that takes one anyway is a counted
    // fov_rate fallback, not a silent difference); not checked only when the rate is unknown (the fallback, counted
    // fov unknown)
    const int32_t expect = quest_n1::N1F2BandExpect(rate);
    bool rate_ok = true;
    ok = N1F2EdgeBand(command_buffer, t4, band_view, s.f2_target.color_formats[0], s.f2e_rects.data(), s.f2e_n, hint,
                      expect, rate.view, rate.texel, &rate_ok);
    if (ok && !rate_ok && why == quest_n1::kEdOk) {
      // a band pass scope took another rate than T4's (ended without its draw): the whole-window legacy redraw under
      // T4's map over the full T1 instead - today's picture when that pass takes T4's map (checked: else broken)
      why = quest_n1::kEdFovRate;
      ++s.c.f2e_fb[why];
      if (!n1_frame_.f2_t1_done) ok = N1F2FullT1(command_buffer, submitted_frame);
      s.f2e_rects[0] = VkRect2D{{0, 0}, {w, h}};
      s.f2e_n = 1;
      s.f2e_t1n = 0;
      if (ok) {
        rate_ok = true;
        ok = N1F2EdgeBand(command_buffer, t4, band_view, s.f2_target.color_formats[0], s.f2e_rects.data(), 1, hint,
                          expect, rate.view, rate.texel, &rate_ok);
      }
    }
    if (ok && !rate_ok) ok = false;  // (the fallback's own pass took another rate: not today's picture - broken)
    NdDrRestoreHooks(hooks);
  }
  if (!ok) {
    s.f2e_n = 0;
    ++s.c.f2e_broken;
    if (s.c.f2e_broken <= 8)
      NfgLog(fmt::format("n1 f2e broken: the band work did not record (why={}, frame {}, t4 rate level {})",
                         quest_n1::kN1F2EdgeWhyNames[why], s.c.frames, rate.level));
  }
  if (ok && why == quest_n1::kEdOk) ++s.c.f2e_exact;
  if (ok && band_p && s.f2e_n) ++s.c.f2c_band_p;  // (F2C: the band work drawn into P)
  // (F2-E under T4 foveation) the f2efov[...] tallies: frames whose T4 scope took a map (or an unknown rate)
  quest_n1::N1F2FovNoteFrame(s.c.f2e_fov, fov, why, ok && why == quest_n1::kEdOk);
  if (rate.level > 0 && n1_frame_.f2_t4_keep) ++s.c.f2e_fov.t4_keep;  // (T4's pipeline KEEP)
  if (fov && ok && why == quest_n1::kEdOk) {
    quest_n1::N1F2FovTally& t = s.c.f2e_fov;
    t.px_band0 += px_band0;
    t.px_band += quest_n1::N1F2RectsArea(plan.legacy.data(), plan.n);
    t.px_t1 += quest_n1::N1F2RectsArea(plan.t1.data(), plan.n);
  }
  return ok && why == quest_n1::kEdOk;
}

// 823 consumed for this frame before F2-E records T1 into it after T4 (the dead skip drops a scope into an image no
// reader consumed lately: F2 elides T1 on every live frame). Every T1 F2-E records - the band T1, the fallback's full
// T1, O-F2's full T1 between A and B - not only the band T1.
void Gta4NativeGraphicsSystem::N1F2Note823Read() {
#if REX_PLATFORM_ANDROID
  if (n1_frame_.f2_t1 >= current_frame_.size()) return;
  const NativeCommand& t1 = Cmd(n1_frame_.f2_t1);
  if (t1.resolve_destination) {
    const auto it = native_texture_images_.find(t1.resolve_destination->generation);
    if (it != native_texture_images_.end() && it->second && it->second->resource.image)
      quest_stereo::FrameRead(it->second->resource.image, true);
  }
#endif
}

// The full T1 recorded by F2-E after T4 (the fallback at V; O-F2's T1 between A and B): 823 whole for this frame.
// Returns the record's result; n1_f2_t1_reused_ tells whether the lossless reuse skipped the GPU write (an honest
// record: 823 already holds this conversion - never right after a band T1, which leaves no record: RecordResolve).
bool Gta4NativeGraphicsSystem::N1F2FullT1(VkCommandBuffer command_buffer, uint32_t submitted_frame) {
  if (n1_frame_.f2_t1 >= current_frame_.size()) return false;
  N1F2Note823Read();
  n1_frame_.f2_t1_done = true;
  n1_f2_t1_reused_ = false;
  n1_f2_quiet_x813_ = true;
  const bool ok = RecordResolve(command_buffer, Cmd(n1_frame_.f2_t1), submitted_frame);
  n1_f2_quiet_x813_ = false;
  return ok;
}

// The band T1: T1's resolve recorded with its conversion restricted to `rects` (RecordResolveConversion, a plain shape
// only; otherwise the full conversion ran: band[full] and fb[shape], exact). The band T1 never takes the lossless
// reuse and leaves no reuse record (RecordResolve). `neg` (c4, kind 5): the rects are cleared to magenta instead of
// converted (a full conversion instead: c4_full - the control is blind on that sample).
bool Gta4NativeGraphicsSystem::N1F2EdgeT1(VkCommandBuffer command_buffer, uint32_t submitted_frame,
                                          const VkRect2D* rects, uint32_t n, bool neg) {
  N1State& s = *n1_;
  if (n1_frame_.f2_t1 >= current_frame_.size()) return false;
  NativeCommand& t1 = Cmd(n1_frame_.f2_t1);
  N1F2Note823Read();
  n1_f2_band_n_ = std::min<uint32_t>(n, uint32_t(n1_f2_band_rects_.size()));
  for (uint32_t i = 0; i < n1_f2_band_n_; ++i) n1_f2_band_rects_[i] = rects[i];
  n1_f2_band_taken_ = false;
  n1_f2_band_neg_ = neg;
  // (c6 on the band T1 side, merged form only) the merged scope's last rect magenta instead of drawn (N1F2BandT1Merged)
  n1_f2_band_c6_ = (n1_frame_.f2_band & n1_frame_.f2_c6 & quest_n1::kN1F2BandMergeT1) != 0;
  n1_f2_band_c6_done_ = false;
  n1_f2_band_deps_ = 0;
  n1_f2_band_clip_ = 0;
  // (F2-E form A, gta4_quest_n1_f2_band bit 1) the band T1 as one scope (RecordResolveConversion); its scopes / draws /
  // render-area pixels go to f2eband[t1...] (no barrier between its draws: t1deps stays 0 on such a frame)
  n1_f2_band_t1_merge_ = (n1_frame_.f2_band & quest_n1::kN1F2BandMergeT1) != 0;
  n1_f2_band_mscopes_ = n1_f2_band_mdraws_ = 0;
  n1_f2_band_marea_ = 0;
  n1_f2_quiet_x813_ = true;
  const bool ok = RecordResolve(command_buffer, t1, submitted_frame);
  n1_f2_quiet_x813_ = false;
  n1_f2_band_neg_ = false;
  n1_f2_band_n_ = 0;
  n1_f2_band_t1_merge_ = false;
  n1_f2_band_c6_ = false;
  // (F2E) the barriers between the band scopes (f2ewin[t1deps]) and the rects the clip left empty (f2ewin[t1clip]: the
  // validator's identity t1deps = t1rects - band frames - t1clip)
  s.c.f2e_t1deps += n1_f2_band_deps_;
  s.c.f2e_t1clip += n1_f2_band_clip_;
  n1_f2_band_deps_ = 0;
  n1_f2_band_clip_ = 0;
  if (n1_f2_band_taken_) {
    // 823 written only in the band rects of the window: from here to the next whole-eye frame a window move leaves a
    // history not proven equal (quest_n1::N1F2WinFrame)
    quest_n1::N1F2WinNoteBand(s.f2e_win);
    ++s.c.f2e_band_taken;
    s.c.f2e_t1rects += n;
    if (neg) ++s.c.f2e_c4_neg;
  } else {
    // (the full conversion, or a path without a conversion: 823 whole)
    ++s.c.f2e_band_full;
    ++s.c.f2e_fb[quest_n1::kEdShape];
    if (neg) ++s.c.f2e_c4_full;
    n1_frame_.f2_t1_done = ok;
  }
  // (F2-E form A) the merged band T1 scopes of this record (f2eband[t1...]; 0 without bit 1)
  s.c.f2eb_t1_scopes += n1_f2_band_mscopes_;
  s.c.f2eb_t1_draws += n1_f2_band_mdraws_;
  s.c.f2eb_t1_area += n1_f2_band_marea_;
  n1_f2_band_mscopes_ = n1_f2_band_mdraws_ = 0;
  n1_f2_band_marea_ = 0;
  if (n1_f2_band_c6_done_) {
    n1_frame_.f2_c6_done |= quest_n1::kN1F2BandMergeT1;
    ++s.c.f2eb_c6_t1;
  }
  n1_f2_band_c6_done_ = false;
  return ok;
}

// (F2-E form A, gta4_quest_n1_f2_band bit 1) the head of RecordResolveConversion's band branch, out of line so that
// function's CFG (and its IR PGO profile) is today's: without the merged form nothing is recorded and today's loop
// count n1_f2_band_n_ is returned. With it the band T1 is ONE scope instead of one per rect: render area = the bounding
// rectangle of today's per-rect render areas (quest_n1::N1F2BandMergeOf: the same clip, the same order), the state set
// once inside it, then per rect its scissor (= today's render area) and the conversion draw; 0 is returned (the
// caller's loop runs no rect). No barrier between the draws: one scope (rasterization order; on an overlap both draws
// write the same value anyway - resolve_convert_ps fetches the pixel's own texel). The scope LOADs: the bounding area's
// pixels outside every scissor keep their values (today's scopes never touched them). c4 (n1_f2_band_neg_): each rect
// cleared to magenta by vkCmdClearAttachments inside the scope (a CLEAR load op would clear the whole bounding area;
// the tape clamps the clear rects into each eye's window and replays them). c6 (n1_f2_band_c6_, O-F2 kind 7): the last
// rect cleared to magenta first and not drawn.
uint32_t Gta4NativeGraphicsSystem::N1F2BandT1Merged(VkCommandBuffer command_buffer, VkRenderingInfo& rendering_info,
                                                    VkRenderingAttachmentInfo& color_attachment,
                                                    const VkViewport& viewport, VkPipeline pipeline,
                                                    VkDescriptorSet descriptor_set,
                                                    const NativeResolveConversionConstants& constants,
                                                    int32_t destination_x, int32_t destination_y,
                                                    uint32_t destination_width, uint32_t destination_height) noexcept {
  if (!n1_f2_band_t1_merge_) return quest_n1::N1F2BandT1LegacyCount(false, n1_f2_band_n_);
  static_assert(quest_n1::kN1F2BandMergeMax >= std::tuple_size<decltype(n1_f2_band_rects_)>::value);
  std::array<int64_t, quest_n1::kN1F2BandMergeMax> mx{}, my{};
  std::array<uint64_t, quest_n1::kN1F2BandMergeMax> mw{}, mh{};
  for (uint32_t k = 0; k < n1_f2_band_n_; ++k) {
    mx[k] = n1_f2_band_rects_[k].offset.x;
    my[k] = n1_f2_band_rects_[k].offset.y;
    mw[k] = n1_f2_band_rects_[k].extent.width;
    mh[k] = n1_f2_band_rects_[k].extent.height;
  }
  const quest_n1::N1F2BandMerge mp =
      quest_n1::N1F2BandMergeOf(mx.data(), my.data(), mw.data(), mh.data(), n1_f2_band_n_, true, destination_x,
                                destination_y, destination_width, destination_height);
  const auto vk_rect = [](const quest_n1::N1F2Rect& q) {
    return VkRect2D{{int32_t(q.x0), int32_t(q.y0)}, {q.x1 - q.x0, q.y1 - q.y0}};
  };
  n1_f2_band_clip_ += mp.clipped;
  if (!mp.n) return quest_n1::N1F2BandT1LegacyCount(true, n1_f2_band_n_);
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  color_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  rendering_info.renderArea = vk_rect(mp.area);
  dfn.vkCmdBeginRendering(command_buffer, &rendering_info);
  VkClearAttachment magenta{};
  magenta.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  magenta.colorAttachment = 0;
  magenta.clearValue.color.float32[0] = 1.0f;
  magenta.clearValue.color.float32[1] = 0.0f;
  magenta.clearValue.color.float32[2] = 1.0f;
  magenta.clearValue.color.float32[3] = 1.0f;
  // (c6) the last rect: magenta, its draw dropped below
  const uint32_t draws = n1_f2_band_c6_ ? mp.n - 1 : mp.n;
  if (n1_f2_band_c6_) {
    const VkClearRect clear_rect{vk_rect(mp.scissor[mp.n - 1]), 0, 1};
    dfn.vkCmdClearAttachments(command_buffer, 1, &magenta, 1, &clear_rect);
    n1_f2_band_c6_done_ = true;
  }
  if (n1_f2_band_neg_) {
    for (uint32_t k = 0; k < draws; ++k) {
      const VkClearRect clear_rect{vk_rect(mp.scissor[k]), 0, 1};
      dfn.vkCmdClearAttachments(command_buffer, 1, &magenta, 1, &clear_rect);
    }
  } else if (draws) {
    dfn.vkCmdSetViewport(command_buffer, 0, 1, &viewport);
    dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, resolve_conversion_pipeline_layout_, 0,
                                1, &descriptor_set, 0, nullptr);
    dfn.vkCmdPushConstants(command_buffer, resolve_conversion_pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(constants), &constants);
    for (uint32_t k = 0; k < draws; ++k) {
      const VkRect2D merged_scissor = vk_rect(mp.scissor[k]);
      dfn.vkCmdSetScissor(command_buffer, 0, 1, &merged_scissor);
      dfn.vkCmdDraw(command_buffer, 3, 1, 0, 0);
    }
  }
  dfn.vkCmdEndRendering(command_buffer);
  ++n1_f2_band_mscopes_;
  n1_f2_band_mdraws_ += draws;
  n1_f2_band_marea_ += uint64_t(mp.area.x1 - mp.area.x0) * (mp.area.y1 - mp.area.y0);
  return quest_n1::N1F2BandT1LegacyCount(true, n1_f2_band_n_);
}

// T4 the legacy way (its own fields and module, 823) into `view` once per rect: render area = the rect, LOAD / STORE,
// the draw's scissor cut to the rect (N1F2BandScissor). Each eye's scope is clamped to its window by the tape (every
// rect meets both windows: quest_n1::N1F2EdgePlanOf). T4 does not blend colour 0 (the arm refused it): the band pixels
// take the legacy value whatever was there. Outside any scope; the caller suspends the draw hooks.
// (F2-E under T4 foveation) `hint` != 0: each pass is begun with T4's post-hint word (quest_stereo::HintPostFov, taken by
// the stereo layer's begin: the same quest_vrspost::Decide as T4's scope, the same stored attachment for the right
// eye's replay); expect_level >= 0: each pass scope's rate identity (NdVrsPostScopeRate) must equal the expected one -
// else that pass ends without its draw, *rate_ok = false and the remaining rects are not drawn (the caller falls back).
bool Gta4NativeGraphicsSystem::N1F2EdgeBand(VkCommandBuffer command_buffer, NativeCommand& t4, VkImageView view,
                                            VkFormat format, const VkRect2D* rects, uint32_t n, uint32_t hint,
                                            int32_t expect_level, uint64_t expect_view, uint32_t expect_texel,
                                            bool* rate_ok) {
  // (F2-E form A, gta4_quest_n1_f2_band bit 2) one scope for all rects (N1F2EdgeBandMerged); a rect it cannot
  // represent records nothing there and today's loop below runs instead (f2eband t4 draws then fall short of lrects)
  if (n1_frame_.f2_band & quest_n1::kN1F2BandMergeT4) [[unlikely]] {
    bool merged = false;
    const bool merged_ok = N1F2EdgeBandMerged(command_buffer, t4, view, format, rects, n, hint, expect_level,
                                              expect_view, expect_texel, rate_ok, &merged);
    if (merged) return merged_ok;
  }
  N1State& s = *n1_;
  if (rate_ok) *rate_ok = true;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  NativeRenderingTarget t = s.f2_target;
  t.color_views[0] = view;
  t.color_formats[0] = format;
  N1F2UseAlt(t4, false);
  n1_f2_cmd_ = nullptr;
  bool ok = true;
  for (uint32_t i = 0; i < n && ok; ++i) {
    // (the earlier colour writes into `view` - HdrTap's T4, the previous band pass - before this pass's load)
    VkMemoryBarrier mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    mb.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    VkRenderingAttachmentInfo colour{};
    colour.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    colour.imageView = view;
    colour.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colour.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    colour.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.renderArea = rects[i];
    info.layerCount = 1;
    info.colorAttachmentCount = 1;
    info.pColorAttachments = &colour;
#if REX_PLATFORM_ANDROID
    if (hint) quest_stereo::HintPostFov(hint);
#endif
    dfn.vkCmdBeginRendering(command_buffer, &info);
    native_draw_state_cache_.Reset();
    ubo_bound_layout_ = VK_NULL_HANDLE;
    if (expect_level >= 0) {
      quest_n1::N1F2Rate got{0, 0, 0};
#if REX_PLATFORM_ANDROID
      got.level = quest_stereo::NdVrsPostScopeRate(command_buffer, &got.view, &got.texel);
#endif
      if (!quest_n1::N1F2RateSame(got, quest_n1::N1F2Rate{expect_level, expect_view, expect_texel})) {
        dfn.vkCmdEndRendering(command_buffer);
        native_draw_state_cache_.Reset();
        ubo_bound_layout_ = VK_NULL_HANDLE;
        if (rate_ok) *rate_ok = false;
        ++s.c.f2e_passes;
        break;
      }
    }
    n1_f2_band_draw_ = &t4;
    n1_f2_band_rect_ = rects[i];
    const uint64_t binding_id = t4.quest_binding_id;
    t4.quest_binding_id = ++quest_next_binding_id_;
    bool recorded = false;
    if (t4.type == CommandType::kDrawPrimitive)
      recorded = RecordPrimitive(command_buffer, t4, t.width, t.height, t, recording_resources_);
    else if (t4.type == CommandType::kDrawPrimitiveUp)
      recorded = RecordPrimitiveUp(command_buffer, t4, t.width, t.height, t, recording_resources_);
    else if (t4.type == CommandType::kDrawIndexedPrimitive)
      recorded = RecordIndexedPrimitive(command_buffer, t4, t.width, t.height, t, recording_resources_);
    t4.quest_binding_id = binding_id;
    n1_f2_band_draw_ = nullptr;
    dfn.vkCmdEndRendering(command_buffer);
    native_draw_state_cache_.Reset();
    ubo_bound_layout_ = VK_NULL_HANDLE;
    ok = recorded;
    ++s.c.f2e_passes;
    ++s.c.f2e_lrects;
  }
  return ok;
}

// (F2-E form A, gta4_quest_n1_f2_band bit 2) the band T4 as ONE scope: the memory barrier of today's first pass
// (HdrTap's T4 writes into `view` before the load), T4's hint word once, one begin with render area = the bounding
// rectangle of the rects (quest_n1::N1F2BandMergeOf, no clip: today each pass's render area is the rect itself), one
// rate check before any draw, then per rect in today's order T4's own draw through the same Record* path with its
// scissor cut to the rect (N1F2BandScissor; the hook stands before the scissor cache test, so every draw sets its own
// scissor). No barrier between the draws: one scope. T4 writes E without blending colour 0 and reads 823 / its own
// inputs, never E, so the pixels a later draw writes do not depend on the scope boundary today's passes had; pixels of
// the area outside every scissor are LOADed and stored unchanged. A rate mismatch ends the scope without a draw
// (*rate_ok false: the caller's whole-window fallback, as today on its first pass). Counters: f2e[passes] +1 per scope
// (today: per pass), f2e[lrects] +1 per draw (as today), f2eband[t4...]. *merged false (nothing recorded): a rect the
// merge cannot represent - the caller runs today's loop.
bool Gta4NativeGraphicsSystem::N1F2EdgeBandMerged(VkCommandBuffer command_buffer, NativeCommand& t4, VkImageView view,
                                                  VkFormat format, const VkRect2D* rects, uint32_t n, uint32_t hint,
                                                  int32_t expect_level, uint64_t expect_view, uint32_t expect_texel,
                                                  bool* rate_ok, bool* merged) {
  *merged = false;
  if (!n || n > quest_n1::kN1F2BandMergeMax) return false;
  std::array<int64_t, quest_n1::kN1F2BandMergeMax> mx{}, my{};
  std::array<uint64_t, quest_n1::kN1F2BandMergeMax> mw{}, mh{};
  for (uint32_t i = 0; i < n; ++i) {
    mx[i] = rects[i].offset.x;
    my[i] = rects[i].offset.y;
    mw[i] = rects[i].extent.width;
    mh[i] = rects[i].extent.height;
  }
  const quest_n1::N1F2BandMerge mp = quest_n1::N1F2BandMergeOf(mx.data(), my.data(), mw.data(), mh.data(), n, false);
  if (!mp.ok || !mp.n) return false;
  *merged = true;
  const auto vk_rect = [](const quest_n1::N1F2Rect& q) {
    return VkRect2D{{int32_t(q.x0), int32_t(q.y0)}, {q.x1 - q.x0, q.y1 - q.y0}};
  };
  N1State& s = *n1_;
  if (rate_ok) *rate_ok = true;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  NativeRenderingTarget t = s.f2_target;
  t.color_views[0] = view;
  t.color_formats[0] = format;
  N1F2UseAlt(t4, false);
  n1_f2_cmd_ = nullptr;
  // (the earlier colour writes into `view` - HdrTap's T4 - before this scope's load)
  VkMemoryBarrier mb{};
  mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  mb.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  mb.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
  VkRenderingAttachmentInfo colour{};
  colour.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  colour.imageView = view;
  colour.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  colour.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  colour.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea = vk_rect(mp.area);
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &colour;
#if REX_PLATFORM_ANDROID
  if (hint) quest_stereo::HintPostFov(hint);
#endif
  dfn.vkCmdBeginRendering(command_buffer, &info);
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  ++s.c.f2e_passes;
  ++s.c.f2eb_t4_scopes;
  s.c.f2eb_t4_area += uint64_t(mp.area.x1 - mp.area.x0) * (mp.area.y1 - mp.area.y0);
  if (expect_level >= 0) {
    quest_n1::N1F2Rate got{0, 0, 0};
#if REX_PLATFORM_ANDROID
    got.level = quest_stereo::NdVrsPostScopeRate(command_buffer, &got.view, &got.texel);
#endif
    if (!quest_n1::N1F2RateSame(got, quest_n1::N1F2Rate{expect_level, expect_view, expect_texel})) {
      dfn.vkCmdEndRendering(command_buffer);
      native_draw_state_cache_.Reset();
      ubo_bound_layout_ = VK_NULL_HANDLE;
      if (rate_ok) *rate_ok = false;
      return true;
    }
  }
  // (c6 on the band T4 side, O-F2 kind 7: E's band and replay A's) the last rect magenta, its draw dropped
  const bool c6 = (n1_frame_.f2_c6 & quest_n1::kN1F2BandMergeT4) != 0;
  const uint32_t draws = c6 ? mp.n - 1 : mp.n;
  if (c6) {
    VkClearAttachment magenta{};
    magenta.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    magenta.colorAttachment = 0;
    magenta.clearValue.color.float32[0] = 1.0f;
    magenta.clearValue.color.float32[2] = 1.0f;
    magenta.clearValue.color.float32[3] = 1.0f;
    const VkClearRect clear_rect{vk_rect(mp.scissor[mp.n - 1]), 0, 1};
    dfn.vkCmdClearAttachments(command_buffer, 1, &magenta, 1, &clear_rect);
    if (!(n1_frame_.f2_c6_done & quest_n1::kN1F2BandMergeT4)) ++s.c.f2eb_c6_t4;
    n1_frame_.f2_c6_done |= quest_n1::kN1F2BandMergeT4;
  }
  bool ok = true;
  for (uint32_t k = 0; k < draws && ok; ++k) {
    n1_f2_band_draw_ = &t4;
    n1_f2_band_rect_ = vk_rect(mp.scissor[k]);
    const uint64_t binding_id = t4.quest_binding_id;
    t4.quest_binding_id = ++quest_next_binding_id_;
    bool recorded = false;
    if (t4.type == CommandType::kDrawPrimitive)
      recorded = RecordPrimitive(command_buffer, t4, t.width, t.height, t, recording_resources_);
    else if (t4.type == CommandType::kDrawPrimitiveUp)
      recorded = RecordPrimitiveUp(command_buffer, t4, t.width, t.height, t, recording_resources_);
    else if (t4.type == CommandType::kDrawIndexedPrimitive)
      recorded = RecordIndexedPrimitive(command_buffer, t4, t.width, t.height, t, recording_resources_);
    t4.quest_binding_id = binding_id;
    n1_f2_band_draw_ = nullptr;
    ok = recorded;
    ++s.c.f2e_lrects;
    ++s.c.f2eb_t4_draws;
  }
  dfn.vkCmdEndRendering(command_buffer);
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  return ok;
}

// The draw path's scissor of T4's band pass, cut to the band rect (an empty intersection: a zero extent).
void Gta4NativeGraphicsSystem::N1F2BandScissor(VkRect2D& scissor) const {
  const VkRect2D& r = n1_f2_band_rect_;
  const int64_t x0 = std::max<int64_t>(scissor.offset.x, r.offset.x);
  const int64_t y0 = std::max<int64_t>(scissor.offset.y, r.offset.y);
  const int64_t x1 =
      std::min<int64_t>(int64_t(scissor.offset.x) + scissor.extent.width, int64_t(r.offset.x) + r.extent.width);
  const int64_t y1 =
      std::min<int64_t>(int64_t(scissor.offset.y) + scissor.extent.height, int64_t(r.offset.y) + r.extent.height);
  scissor.offset = {int32_t(x0), int32_t(y0)};
  scissor.extent = {uint32_t(std::max<int64_t>(0, x1 - x0)), uint32_t(std::max<int64_t>(0, y1 - y0))};
}

// GetOrCreateDrawPipeline for T4 while F2 is live (and its O-F2 replay A): the HdrTap variant and the eye windows at
// push byte 48 (the scope is open). A failure latches F2 off: T4's draw is then not recorded (the TAIL present site
// refuses the publication, E damaged: arm[t4_skipped]).
VkPipeline Gta4NativeGraphicsSystem::N1F2Pipeline(const NativeCommand& command, uint32_t primitive_type,
                                                  const NativeRenderingTarget& target, uint32_t user_pointer_stride,
                                                  bool primitive_restart_enable) {
  if (n1_f2_warm_) {
    // the warm frame: the HdrTap pipeline (and O-F2's control with bit 16) built and dropped, T4 legacy
    n1_f2_warm_ = false;
    n1_f2_cmd_ = nullptr;
    N1State& s = *n1_;
    bool ok = true;
    for (const uint8_t v : {quest_n1::kN1F2Variant, quest_n1::kN1F2VariantCtl}) {
      if (v == quest_n1::kN1F2VariantCtl && !(s.bits & quest_n1::kN1Oracle) && s.cxMode!=3) continue;
      nd_variant_override_ = v;
      ok = ok && GetOrCreatePipeline(*command.pipeline_state, command.fixed_function_state, primitive_type, target,
                                     user_pointer_stride, primitive_restart_enable, false) != VK_NULL_HANDLE;
      nd_variant_override_ = 0;
    }
    N1F2WarmDone(s.f2w.ps, s.f2w.override_family, ok);
    if (!ok) {
      ++s.c.f2_warm_failed;
      NfgLog(fmt::format("n1 f2: the HdrTap pipeline failed on the warm frame (family {}) - refused at plan time",
                         s.f2w.override_family ? "override" : "stock"));
    }
    return GetOrCreatePipeline(*command.pipeline_state, command.fixed_function_state, primitive_type, target,
                               user_pointer_stride, primitive_restart_enable, false);
  }
  nd_variant_override_ = n1_f2_variant_;
  const VkPipeline p = GetOrCreatePipeline(*command.pipeline_state, command.fixed_function_state, primitive_type,
                                           target, user_pointer_stride, primitive_restart_enable, false);
  nd_variant_override_ = 0;
  if (!p) {
    N1State& s = *n1_;
    ++s.c.f2_pipe_failed;
    s.f2_failed = true;
    NfgLog(fmt::format("n1 f2: the HdrTap pipeline (variant 0x{:02X}) failed - F2 off until gta4_quest_n1 changes",
                       n1_f2_variant_));
    return VK_NULL_HANDLE;
  }
  N1F2PushEdge(n1_f2_cb_);
  return p;
}

// The eye windows of the open scope as UV bounds of 813 (quest/deferred/nd_fog_logic.h NdFogEdgeBounds) at push byte
// 48: the left eye's through the hooked call, the right eye's on the tape only (as NdFogPushEdge). A whole-eye /
// untaped scope: open bounds (the clamp is the identity).
void Gta4NativeGraphicsSystem::N1F2PushEdge(VkCommandBuffer command_buffer) {
  if (!command_buffer || !pipeline_layout_) return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  constexpr VkShaderStageFlags kStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  float left[4], right[4];
  NdFogEdgeBounds(false, NdFogEdgeRect{}, 0, 0, left);
  NdFogEdgeBounds(false, NdFogEdgeRect{}, 0, 0, right);
  bool windowed = false;
#if REX_PLATFORM_ANDROID
  {
    VkRect2D l{}, r{};
    float lb[28], rb[28];
    const uint32_t eye = quest_stereo::NdEyeDrawInfo(command_buffer, &l, &r, lb, rb);
    if (n1_->cxScene && n1_->cxCb==command_buffer && n1_frame_.f2_edge) {
      // Separate a taped scope without any clamp from the old (also full) sentinel for untaped.
      const auto exact=[](VkRect2D v){return !v.offset.x && !v.offset.y &&
          v.extent.width==1440 && v.extent.height==1488;};
      n1_->cxNoWin=eye==1;
      n1_->cxTaped=eye==1 || (eye==3 && exact(l) && exact(r));
    }
    const NativeSurfaceImage* s = n1_frame_.src813;
    if ((eye & 1u) && (eye & 2u) && s && s->width && s->height) {
      const auto rect = [](const VkRect2D& v) {
        return NdFogEdgeRectFromVk(v.offset.x, v.offset.y, v.extent.width, v.extent.height);
      };
      // (N1F2EdgeBounds - the hi side mirrors the lo side; the fog's 1/256 put a weight on x1 - 2)
      N1F2EdgeBounds(true, rect(l), s->width, s->height, left);
      N1F2EdgeBounds(true, rect(r), s->width, s->height, right);
      windowed = true;
      n1_->f2_win[0] = {uint32_t(std::max(0, l.offset.x)), uint32_t(std::max(0, l.offset.y)),
                        uint32_t(std::max<int64_t>(0, int64_t(l.offset.x) + l.extent.width)),
                        uint32_t(std::max<int64_t>(0, int64_t(l.offset.y) + l.extent.height))};
      n1_->f2_win[1] = {uint32_t(std::max(0, r.offset.x)), uint32_t(std::max(0, r.offset.y)),
                        uint32_t(std::max<int64_t>(0, int64_t(r.offset.x) + r.extent.width)),
                        uint32_t(std::max<int64_t>(0, int64_t(r.offset.y) + r.extent.height))};
    }
  }
#endif
  dfn.vkCmdPushConstants(command_buffer, pipeline_layout_, kStages, kNdFogEdgePushOffset, sizeof(left), left);
#if REX_PLATFORM_ANDROID
  if (windowed && !quest_stereo::NdTapeRightPush(command_buffer, pipeline_layout_, kStages, kNdFogEdgePushOffset,
                                                 sizeof(right), right)) {
    ++n1_->c.f2_edge_untaped;
    n1_->cxTaped=false;
    NdFogEdgeBounds(false, NdFogEdgeRect{}, 0, 0, left);
    dfn.vkCmdPushConstants(command_buffer, pipeline_layout_, kStages, kNdFogEdgePushOffset, sizeof(left), left);
    windowed = false;
  }
#endif
  if (!windowed) {
    ++n1_->c.f2_edge_open;
    if (n1_frame_.src813) {
      n1_->f2_win[0] = n1_->f2_win[1] = {0, 0, n1_frame_.src813->width, n1_frame_.src813->height};
    }
  }
}

// O-F2's V: at the first command after T4 (before TAA; the caller ended the scope). T4 replayed into the scratch
// pair: A (F2, or the control), then B (legacy: T4's own fields and module; 823 holds T1's output - recorded late
// at the arm), both cleared first; the readback of both eyes for N1F2OnSlotCompleted.
void Gta4NativeGraphicsSystem::N1F2V(VkCommandBuffer command_buffer, uint32_t submitted_frame) {
  const size_t t4_index = n1_f2_v_;
  n1_f2_v_ = SIZE_MAX;
  if (!n1_ || t4_index >= current_frame_.size()) return;
  N1State& s = *n1_;
  N1State::F2Oracle& o = s.f2o;
  const uint8_t kind = n1_frame_.f2_sample;
  // (F2C) where T4's output is (E, or TAA DIRECT's P; a mismatch recovers P -> E here) - before any band work / replay
  N1F2CBandTarget(command_buffer);
  // (F2-E) the picture first: the band T1 and T4's legacy band passes into E (or P, F2C; or the fallback)
  const bool edge = n1_frame_.f2_edge;
  bool edge_exact = false;
  if (edge) {
    // (f2e-fov-fix) V's place against TAA's blit into E: after = a defect (f2efov vtaa[before,after])
    quest_n1::N1F2NoteVOrder(s.c.f2e_fov, n1_frame_.f2_taa_t4, taa_due_ != SIZE_MAX);
    n1_frame_.f2_edge = false;
    edge_exact = N1F2EdgeV(command_buffer, Cmd(t4_index), submitted_frame);
    if (s.cxMode == 1 && n1_frame_.f2_taa_p && n1_frame_.f2_bt == quest_n1::kN1BtP &&
        taa_ && taa_->eye_fuse.cx_prof && taa_->eye_fuse.crop.recorded &&
        taa_->eye_fuse.cxf2_cb == command_buffer && taa_->eye_fuse.staged) {
      // Certify only a completed F2C edge pass on the staged image. A
      // refusal recovers P to E and uses the existing LITE2 fallback.
      taa_->eye_fuse.cxf2_verified = edge_exact;
    }
    if (s.cxScene) {
      s.cxExact=edge_exact && !s.f2e_n && !s.f2e_t1n;
      if (s.cxExact) {
        ++s.c.cxFull;
        s.c.cxNoWin+=s.cxNoWin;
      } else ++s.c.cxFb;
      if (taa_) taa_->eye_fuse.cxf2_verified=s.cxExact;
    }
  }
  if (!kind) return;  // (an F2-E frame without an O-F2 sample)
  const auto skip = [&](const char* reason) {
    ++s.c.f2_skips;
    if (s.c.f2_skips <= 8) NfgLog(fmt::format("n1 f2 oracle skip: {}", reason));
  };
  if (o.pending) return skip("pending");
  // (a band-checked F2-E sample records the full T1 between A and B below)
  if (n1_frame_.f2 != quest_n1::kF2Live || (!n1_frame_.f2_t1_done && !(edge && n1_frame_.f2_edge_checked)) ||
      !n1_frame_.t4_drawn || !n1_frame_.src813)
    return skip("state");
  if (!s.f2_target_ok) return skip("target");
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!device) return skip("device");
  const auto& dfn = device->functions();
  const uint32_t w = s.f2_target.width, h = s.f2_target.height;
  constexpr VkFormat kFormat = ui::vulkan::VulkanPresenter::kEyeCompanionFormat;
  for (nd_dr::Image* img : {&o.a, &o.b}) {
    if (img->image && (img->width != w || img->height != h)) nd_dr::DestroyImage(device, *img);
    if (!img->image && !nd_dr::CreateImage(device, kFormat, VK_IMAGE_ASPECT_COLOR_BIT, w, h, *img))
      return skip("scratch");
  }
  o.part = NdLaAlign(VkDeviceSize(w) * h * 4, 256);
  // the live picture too: E's window right after its band work, compared with B (parts 4 /
  // 5: E's left / right eye) - quest_n1::N1F2EDue: the plain oracle on an exact F2-E frame, E in the scratch format
  // (F2C) on a frame whose T4 output TAA DIRECT holds in P (band passes drawn there), the live image is P - what TAA reads
  const bool live_p = quest_n1::N1F2LiveImageIsP(n1_frame_.f2_bt);
  const VkImage e_image = s.cxScene ? s.cxScene : (live_p ? taa_->eye_fuse.scene : n1_frame_.eye);  // (merge: CXF2 scene first)
  const bool e_want = edge && e_image && quest_n1::N1F2EDue(kind, edge_exact, s.f2_target.color_formats[0] == kFormat);
  // (CXWIN-TRIM) a trimmed TAA DIRECT plan leaves P undefined outside its keep box: the live compare of P runs only
  // when both eye windows (+ the record's 1-texel print) lie inside it - always on a windowed frame; an open-bounds
  // frame's whole-image window is skipped and counted (CXTRIM of2skip=). Without a trimmed plan cxwin::Covers is
  // true: today's rule.
  const bool e_cover = !e_want || !live_p ||
                       (cxwin::Covers(taa_->eye_fuse.crop, s.f2_win[0].x0, s.f2_win[0].y0, s.f2_win[0].x1,
                                      s.f2_win[0].y1) &&
                        cxwin::Covers(taa_->eye_fuse.crop, s.f2_win[1].x0, s.f2_win[1].y0, s.f2_win[1].x1,
                                      s.f2_win[1].y1));
  if (!e_cover) [[unlikely]] ++taa_->eye_fuse.trim_of2skip;
  const bool e_due = e_want && e_cover;
  const VkDeviceSize parts = e_due ? 6 : 4;
  // (GPU7 F2N FAIL record) both eyes' 813 raw (RGBA16F) after the RGBA8 parts, when gta4_quest_n1_f2_rec is set
  NativeSurfaceImage* s813 = n1_frame_.src813;
  o.rec = REXCVAR_GET(gta4_quest_n1_f2_rec);
  const bool rec_copy = o.rec && s813 && s813->resource.image && s813->format == VK_FORMAT_R16G16B16A16_SFLOAT &&
                        s813->samples == VK_SAMPLE_COUNT_1_BIT && s813->width && s813->height;
  o.w813 = rec_copy ? s813->width : 0;
  o.h813 = rec_copy ? s813->height : 0;
  o.part813 = rec_copy ? NdLaAlign(VkDeviceSize(o.w813) * o.h813 * 8, 256) : 0;
  const VkDeviceSize rec_base = parts * o.part, tail = rec_base + 2 * o.part813;
  o.rec_base = rec_base;
  const VkDeviceSize need = tail + 64;
  if (o.buffer.buffer && o.buffer.capacity < need) {
    DestroyNativeUploadBuffer(o.buffer);
    o.buffer = NativeUploadBuffer{};
  }
  if (!o.buffer.buffer) {
    if (!CreateNativeUploadBuffer(need, o.buffer, true)) {
      o.buffer = NativeUploadBuffer{};
      return skip("buffer");
    }
    o.coherent = (device->memory_types().host_coherent & (1u << o.buffer.memory_type)) != 0;
  }
  // Dead skip: consume the scratch images before drawing into them
  nd_dr::ConsumeTexel(dfn, command_buffer, o.a, o.buffer.buffer, tail);
  nd_dr::ConsumeTexel(dfn, command_buffer, o.b, o.buffer.buffer, tail + 16);
  NativeCommand& t4 = Cmd(t4_index);
  // the replay order and the T1 recorded between the replays (quest_n1::N1F2EdgeOracleSteps): an in-place slot
  // compares T1 at its own place (B, first) against the band T1 at V (A); a band-checked slot the band T1 at V (A)
  // against the full T1 at V (B)
  const quest_n1::N1F2EdgeSteps steps =
      quest_n1::N1F2EdgeOracleSteps(edge, n1_frame_.f2_inplace, edge_exact && s.f2e_t1n > 0, n1_frame_.f2_t1_done);
  // (F2-E under T4 foveation) on an F2-E frame both replays begin with T4's hint word, so they take the map E's T4 scope
  // took (A's band passes too); c5 (kind 6, --n1-neg) begins A and its band passes without it. The rate identity of
  // each replay scope is captured right after its begin and judged with E's (quest_n1::N1F2RateJudge): a sample whose
  // replays did not run under E's map is not judged (rid bad, skip "rate"). Not an F2-E frame: no hint (today's O-F2).
  const quest_n1::N1F2Rate rate_e{n1_frame_.f2_t4_level, n1_frame_.f2_t4_view, n1_frame_.f2_t4_texel};
  const uint32_t hint_b = edge && rate_e.level > 0 ? n1_frame_.f2_t4_hint : 0u;
  const uint32_t hint_a = kind == 6 ? 0u : hint_b;
  quest_n1::N1F2Rate rate_side[2] = {};
  bool a_bands = true;
  NdDrHooks hooks;
  NdDrSuspendHooks(hooks);
  bool recorded[2] = {false, false};
  const auto abort_t1 = [&](const char* reason) {
    n1_f2_cmd_ = nullptr;
    n1_f2_variant_ = quest_n1::kN1F2Variant;
    NdDrRestoreHooks(hooks);
    skip(reason);
  };
  for (uint32_t step = 0; step < 2; ++step) {
    const uint32_t side = steps.b_first ? 1u - step : step;
    nd_dr::Image& img = side ? o.b : o.a;
    if (side == 1 && steps.full_t1_for_b) {
      // (F2-E band-checked) A read the band-only 823 (its band passes); B reads the full T1's. A reuse here would
      // leave B on the band-only 823 (no record survives a band T1: expected 0, fail closed)
      if (!N1F2FullT1(command_buffer, submitted_frame)) return abort_t1("t1");
      if (n1_f2_t1_reused_) {
        ++s.c.f2e_t1reuse;
        return abort_t1("t1-reuse");
      }
    }
    if (side == 0 && steps.band_t1_for_a) {
      // (F2-E in place) B read 823 as T1 wrote it at its own place; A reads the band T1 written now, at V
      if (!N1F2EdgeT1(command_buffer, submitted_frame, s.f2e_t1.data(), s.f2e_t1n, false))
        return abort_t1("band-t1");
      ++s.c.f2e_inplace_band;
    }
    NdLaBarrier(dfn, command_buffer, img.image, VK_IMAGE_ASPECT_COLOR_BIT, img.layout,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    img.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    NativeRenderingTarget t = s.f2_target;
    t.color_views[0] = img.view;
    t.color_formats[0] = kFormat;
    VkRenderingAttachmentInfo colour{};
    colour.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    colour.imageView = img.view;
    colour.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colour.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colour.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.renderArea = {{0, 0}, {w, h}};
    info.layerCount = 1;
    info.colorAttachmentCount = 1;
    info.pColorAttachments = &colour;
    const bool a_side = side == 0;
#if REX_PLATFORM_ANDROID
    if (edge && (a_side ? hint_a : hint_b)) quest_stereo::HintPostFov(a_side ? hint_a : hint_b);
#endif
    dfn.vkCmdBeginRendering(command_buffer, &info);
    rate_side[side] = quest_n1::N1F2Rate{0, 0, 0};
#if REX_PLATFORM_ANDROID
    if (edge)
      rate_side[side].level =
          quest_stereo::NdVrsPostScopeRate(command_buffer, &rate_side[side].view, &rate_side[side].texel);
#endif
    N1F2UseAlt(t4, a_side);
    n1_f2_cmd_ = a_side ? &t4 : nullptr;
    n1_f2_variant_ = a_side && kind == 2 ? quest_n1::kN1F2VariantCtl : quest_n1::kN1F2Variant;
    n1_f2_cb_ = command_buffer;
    const uint64_t binding_id = t4.quest_binding_id;
    t4.quest_binding_id = ++quest_next_binding_id_;
    if (t4.type == CommandType::kDrawPrimitive)
      recorded[side] = RecordPrimitive(command_buffer, t4, w, h, t, recording_resources_);
    else if (t4.type == CommandType::kDrawPrimitiveUp)
      recorded[side] = RecordPrimitiveUp(command_buffer, t4, w, h, t, recording_resources_);
    else if (t4.type == CommandType::kDrawIndexedPrimitive)
      recorded[side] = RecordIndexedPrimitive(command_buffer, t4, w, h, t, recording_resources_);
    t4.quest_binding_id = binding_id;
    dfn.vkCmdEndRendering(command_buffer);
    // (F2-E) A gets the band passes E got (same rects; c4 = kind 5: E's and A's band read the magenta band T1)
    // (F2-E under T4 foveation: with A's hint word, each band pass checked against A's own scope rate)
    if (a_side && edge && recorded[0] && s.f2e_n)
      recorded[0] = N1F2EdgeBand(command_buffer, t4, img.view, kFormat, s.f2e_rects.data(), s.f2e_n, hint_a,
                                 rate_side[0].level, rate_side[0].view, rate_side[0].texel, &a_bands);
  }
  n1_f2_cmd_ = nullptr;
  n1_f2_variant_ = quest_n1::kN1F2Variant;
  NdDrRestoreHooks(hooks);
  if (!recorded[0] || !recorded[1]) return skip(recorded[0] ? "replay-b" : "replay-a");
  // (F2-E under T4 foveation) the sample's rate identity: counted on every F2-E sample (f2efov rid[...])
  uint8_t rid = quest_n1::kRidCount;
  if (edge) {
    rid = quest_n1::N1F2RateJudge(rate_e, rate_side[0], a_bands, rate_side[1], kind == 6);
    quest_n1::N1F2FovNoteSample(s.c.f2e_fov, rid, rate_e);
    if (rid == quest_n1::kRidBad) {
      if (s.c.f2e_fov.rid[quest_n1::kRidBad] <= 8)
        NfgLog(fmt::format("n1 f2e rate identity: kind {} e={}/{:#x}/{} a={}/{:#x}/{} bands={} b={}/{:#x}/{}", kind,
                           rate_e.level, rate_e.view, rate_e.texel, rate_side[0].level, rate_side[0].view,
                           rate_side[0].texel, a_bands ? 1 : 0, rate_side[1].level, rate_side[1].view,
                           rate_side[1].texel));
      return skip("rate");
    }
  }
  for (nd_dr::Image* img : {&o.a, &o.b}) {
    NdLaBarrier(dfn, command_buffer, img->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    img->layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  }
  o.eyes = 0;
  for (uint32_t eye = 0; eye < 2; ++eye) {
    bool ok = true;
    for (uint32_t side = 0; side < 2 && ok; ++side) {
      VkImage image = side ? o.b.image : o.a.image;
      uint32_t layer = 0;
#if REX_PLATFORM_ANDROID
      if (eye == 1) image = quest_stereo::RightEye(image, &layer);
#else
      if (eye == 1) image = VK_NULL_HANDLE;
#endif
      if (!image) {
        ok = false;
        break;
      }
      VkBufferImageCopy copy{};
      copy.bufferOffset = (eye * 2 + side) * o.part;
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
      copy.imageExtent = {w, h, 1};
      dfn.vkCmdCopyImageToBuffer(command_buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, o.buffer.buffer, 1,
                                 &copy);
    }
    if (ok) o.eyes |= 1u << eye;
  }
  // E itself: COLOR_ATTACHMENT (N1F2EdgeV's exact path checked the shell's layout) -> TRANSFER_SRC for the copy of both
  // eyes (the stereo layer twins the barrier to the right eye's image / layer; the copy flushes the queued right-eye
  // work first: E's right-eye band passes) -> back to COLOR_ATTACHMENT (the shell's layout is unchanged for the next
  // user of E: TAA / the resolves). Oracle samples only (gta4_quest_n1 bit 16).
  o.e_eyes = 0;
  o.e_wmask =
      uint32_t(ConvertColorWriteMask(NativeColorWriteMaskForTarget(t4.fixed_function_state.color_write_mask, 0)));
  if (e_due) {
    NdLaBarrier(dfn, command_buffer, e_image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    for (uint32_t eye = 0; eye < 2; ++eye) {
      if (!(o.eyes & (1u << eye))) continue;  // (B of that eye not copied: nothing to compare E with)
      VkImage image = e_image;
      uint32_t layer = 0;
#if REX_PLATFORM_ANDROID
      if (eye == 1) image = quest_stereo::RightEye(image, &layer);
#else
      if (eye == 1) image = VK_NULL_HANDLE;
#endif
      if (!image) continue;
      VkBufferImageCopy copy{};
      copy.bufferOffset = (4 + eye) * o.part;
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
      copy.imageExtent = {w, h, 1};
      dfn.vkCmdCopyImageToBuffer(command_buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, o.buffer.buffer, 1,
                                 &copy);
      o.e_eyes |= 1u << eye;
    }
    if (live_p && o.e_eyes) ++s.c.f2c_oracle_p;
    NdLaBarrier(dfn, command_buffer, e_image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                    VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                    VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
  }
  // (GPU7 F2N FAIL record) 813 as T4 read it (nothing writes it between T4 and V: the walk's write813 rule): its
  // layout -> TRANSFER_SRC, both eyes copied raw (the stereo layer twins the barrier and the right eye's copy, as for E
  // above), back to its layout; the surface's tracked layout is unchanged
  o.rec_eyes = 0;
  if (rec_copy) {
    const VkImageLayout l813 = s813->layout;
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(l813, VK_IMAGE_ASPECT_COLOR_BIT);
    NdLaBarrier(dfn, command_buffer, s813->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, l813,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sync.stages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    for (uint32_t eye = 0; eye < 2; ++eye) {
      if (!(o.eyes & (1u << eye))) continue;
      VkImage image = s813->resource.image;
      uint32_t layer = 0;
#if REX_PLATFORM_ANDROID
      if (eye == 1) image = quest_stereo::RightEye(image, &layer);
#else
      if (eye == 1) image = VK_NULL_HANDLE;
#endif
      if (!image) continue;
      VkBufferImageCopy copy{};
      copy.bufferOffset = rec_base + eye * o.part813;
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
      copy.imageExtent = {o.w813, o.h813, 1};
      dfn.vkCmdCopyImageToBuffer(command_buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, o.buffer.buffer, 1,
                                 &copy);
      o.rec_eyes |= 1u << eye;
    }
    NdLaBarrier(dfn, command_buffer, s813->resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, l813, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                sync.stages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                sync.access | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT);
  }
  VkMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0,
                           nullptr, 0, nullptr);
  if (!o.eyes) return skip("no-eyes");
  o.pending = true;
  o.slot = active_frame_slot_;
  o.w = w;
  o.h = h;
  o.kind = kind;
  o.override_family = s.f2w.override_family;
  o.win[0] = s.f2_win[0];
  o.win[1] = s.f2_win[1];
  o.frame = s.c.frames;
  o.cxMode=s.cxMode; o.cxP=s.cxExact && s.cxScene; o.cxIn=n1_frame_.f2_inplace; o.cxLive=false;
  if (o.cxP && o.e_eyes==3) ++s.c.cxPo;
  o.strict = edge || quest_n1::N1F2EdgeStrictJudge((s.cxMode ? 1u : s.f2_edge_cvar));
  o.rid = rid;
  o.rate_e = rate_e;
  o.rate_a = rate_side[0];
  o.rate_b = rate_side[1];
  o.c6 = kind == 7 ? n1_frame_.f2_c6_done : uint8_t(0);  // (F2-E form A c6: the merged scope(s) that dropped a draw)
  ++s.c.f2_samples[kind < 8 ? kind : 0];
}

// CompleteNativeFrameSlot: O-F2's compare (per eye) once its slot's fence signalled.
void Gta4NativeGraphicsSystem::N1F2OnSlotCompleted(uint32_t slot) {
  if (!n1_) return;
  N1State& s = *n1_;
  N1State::F2Oracle& o = s.f2o;
  if (!o.pending || slot != o.slot || !o.buffer.mapping || s.c.frames == o.frame) return;
  o.pending = false;
  if (o.cxMode) NfgLog(fmt::format("CXF2O id={} mode={} kind={} p={} inplace={} direct={} eyes={} read={} mask={:#x}",
      o.frame,o.cxMode,o.kind,int(o.cxP),int(o.cxIn),int(o.cxLive),o.eyes,o.e_eyes,o.e_wmask));
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!o.coherent && device) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = o.buffer.memory;
    range.size = VK_WHOLE_SIZE;
    device->functions().vkInvalidateMappedMemoryRanges(device->device(), 1, &range);
  }
  const uint8_t ctl = quest_n1::N1F2ControlOfKind(o.kind);  // (kind 4 = c3, 813 written between T1 and T4)
  for (uint32_t e = 0; e < 2; ++e) {
    if (!(o.eyes & (1u << e))) continue;
    const uint8_t* a = o.buffer.mapping + (e * 2 + 0) * o.part;
    const uint8_t* b = o.buffer.mapping + (e * 2 + 1) * o.part;
    const quest_n1::N1F2Rect win{o.win[e].x0, o.win[e].y0, o.win[e].x1, o.win[e].y1};
    const quest_n1::N1F2Cmp cmp = quest_n1::N1F2Compare(a, b, o.w, o.h, win, ctl == quest_n1::kF2CtlShift ? 1u : 0u);
    std::string verdict;
    if (ctl == quest_n1::kF2CtlNone) {
      // (strict - band max 0 - under gta4_quest_n1_f2_edge; today's 1-code band tolerance otherwise)
      const quest_n1::N1Verdict v = o.strict ? quest_n1::N1F2JudgeStrict(cmp) : quest_n1::N1F2Judge(cmp);
      ++s.c.f2_v[v];
      s.c.f2_band_d1 += cmp.band.d1;
      s.f2_imax = std::max(s.f2_imax, cmp.interior.max_d);
      s.f2_bmax = std::max(s.f2_bmax, cmp.band.max_d);
      verdict = quest_n1::kN1VerdictNames[v];
    } else {
      quest_n1::N1ControlVerdict cv = quest_n1::N1F2JudgeControl(ctl, cmp);
      // (c5) T4 shaded 1x1 on this frame (no map to drop): nothing to see - vacuous, never ok / blind
      if (ctl == quest_n1::kF2CtlRate && o.rid != quest_n1::kRidCtl) cv = quest_n1::kCvVacuous;
      // (c6) no merged scope dropped its draw on this sample (the form fell back / no rect): nothing to see - vacuous
      if (ctl == quest_n1::kF2CtlMerge && !o.c6) cv = quest_n1::kCvVacuous;
      ++s.c.f2_ctl[ctl][cv];
      // the c3 samples the earlier judge called seen on the band alone (now blind: 813's clear must show inside)
      if (ctl == quest_n1::kF2Ctl813 && cv == quest_n1::kCvBlind && cmp.band.max_d > 0) ++s.c.f2_c3_bandonly;
      verdict = fmt::format("{}:{}", quest_n1::kN1F2ControlNames[ctl], quest_n1::kN1ControlVerdictNames[cv]);
    }
    // (side[...] = the band's channels > 1 code / max by clamped side, quest_n1::kN1F2SideNames; fam = the family
    // HdrTap patched on this frame)
    NfgLog(fmt::format("n1-of2 eye={} kind={} win={},{},{},{} interior[n={} d1={} dgt1={} max={}] band[n={} d1={} "
                       "dgt1={} max={}] ref_max={} shift_max={} idist={} verdict={} side[lo_x={}/{},hi_x={}/{},"
                       "lo_y={}/{},hi_y={}/{}] fam={}{}",
                       e ? "R" : "L", o.kind, win.x0, win.y0, win.x1, win.y1, cmp.interior.n, cmp.interior.d1,
                       cmp.interior.dgt1, cmp.interior.max_d, cmp.band.n, cmp.band.d1, cmp.band.dgt1, cmp.band.max_d,
                       cmp.ref_max, cmp.shift_max,
                       cmp.idist == UINT32_MAX ? std::string("-") : std::to_string(cmp.idist), verdict,
                       cmp.side_dgt1[0], cmp.side_max[0], cmp.side_dgt1[1], cmp.side_max[1], cmp.side_dgt1[2],
                       cmp.side_max[2], cmp.side_dgt1[3], cmp.side_max[3], o.override_family ? "override" : "stock",
                       // (F2-E under T4 foveation: the sample's rate identity - level/view of E's T4 scope, A, B)
                       o.rid == quest_n1::kRidCount
                           ? std::string()
                           : fmt::format(" rate[e={}/{:#x},a={}/{:#x},b={}/{:#x},texel={}]={}", o.rate_e.level,
                                         o.rate_e.view, o.rate_a.level, o.rate_a.view, o.rate_b.level, o.rate_b.view,
                                         o.rate_e.texel, quest_n1::kN1F2RidNames[o.rid])));
    // the live picture: E's window (after its band work at V, under E's own T4 scope shape and render areas) against
    // replay B, strict - counted f2efov e[...]; a FAIL here with A == B is a difference that only shows with E's own
    // scopes (render area / scissor / the live pipeline state)
    if (o.e_eyes & (1u << e)) {
      uint8_t* ep = o.buffer.mapping + (4 + e) * o.part;
      // (the channels T4 does not write keep E's older content: B's bytes there - quest_n1::N1F2MaskUnwritten)
      quest_n1::N1F2MaskUnwritten(ep, b, size_t(o.w) * o.h, o.e_wmask);
      const quest_n1::N1F2Cmp ecmp = quest_n1::N1F2Compare(ep, b, o.w, o.h, win, 0);
      const quest_n1::N1Verdict ev = quest_n1::N1F2FovNoteE(s.c.f2e_fov, ecmp);
      NfgLog(fmt::format("n1-of2e eye={} win={},{},{},{} interior[n={} d1={} dgt1={} max={}] band[n={} d1={} dgt1={} "
                         "max={}] idist={} verdict={} side[lo_x={}/{},hi_x={}/{},lo_y={}/{},hi_y={}/{}] e_vs_a={} "
                         "wmask={:#x}",
                         e ? "R" : "L", win.x0, win.y0, win.x1, win.y1, ecmp.interior.n, ecmp.interior.d1,
                         ecmp.interior.dgt1, ecmp.interior.max_d, ecmp.band.n, ecmp.band.d1, ecmp.band.dgt1,
                         ecmp.band.max_d, ecmp.idist == UINT32_MAX ? std::string("-") : std::to_string(ecmp.idist),
                         quest_n1::kN1VerdictNames[ev], ecmp.side_dgt1[0], ecmp.side_max[0], ecmp.side_dgt1[1],
                         ecmp.side_max[1], ecmp.side_dgt1[2], ecmp.side_max[2], ecmp.side_dgt1[3], ecmp.side_max[3],
                         quest_n1::kN1VerdictNames[quest_n1::N1F2JudgeStrict(
                             quest_n1::N1F2Compare(ep, a, o.w, o.h, win, 0))],
                         o.e_wmask));
    }
    if (o.rec_eyes & (1u << e)) {
      const uint32_t wv[4] = {win.x0, win.y0, win.x1, win.y1};
      N1F2Record(e, a, b, wv, ctl != quest_n1::kF2CtlNone);
    }
  }
}

// (GPU7 F2N FAIL record, gta4_quest_n1_f2_rec) one eye of a completed O-F2 sample: the 813 census line (bit 1) and the
// record of its interior differences (bit 0; controls with bit 2): A vs B first, the live E vs B when A == B.
void Gta4NativeGraphicsSystem::N1F2Record(uint32_t e, const uint8_t* a, const uint8_t* b, const uint32_t* wv,
                                          bool control) {
  N1State::F2Oracle& o = n1_->f2o;
  const quest_n1::N1F2Rect win{wv[0], wv[1], wv[2], wv[3]};
  const uint16_t* t813 = reinterpret_cast<const uint16_t*>(o.buffer.mapping + o.rec_base + e * o.part813);
  quest_n1::N1F2Rect w8 = win;
  quest_n1::N1F2To813(win.x0, win.y0, o.w, o.h, o.w813, o.h813, &w8.x0, &w8.y0);
  if (o.w813 != o.w || o.h813 != o.h) {  // (the window's far corner by the last pixel inside it)
    quest_n1::N1F2To813(win.x1 ? win.x1 - 1 : 0, win.y1 ? win.y1 - 1 : 0, o.w, o.h, o.w813, o.h813, &w8.x1, &w8.y1);
    ++w8.x1;
    ++w8.y1;
  }
  const char* eye = e ? "R" : "L";
  if (o.rec & 2u) {
    const quest_n1::N1F2TexCensus cs = quest_n1::N1F2Census813(t813, o.w813, o.h813, w8);
    NfgLog(fmt::format("n1-of2tex eye={} frame={} kind={} w813={}x{} win813={},{},{},{} n={} zero={} sub={} dark={} "
                       "normal={} big={} nonfinite={} texels_low={}",
                       eye, o.frame, o.kind, o.w813, o.h813, w8.x0, w8.y0, w8.x1, w8.y1, cs.n,
                       cs.cls[quest_n1::kTcZero], cs.cls[quest_n1::kTcSub], cs.cls[quest_n1::kTcDark],
                       cs.cls[quest_n1::kTcNormal], cs.cls[quest_n1::kTcBig], cs.cls[quest_n1::kTcNonFinite],
                       cs.texels_low));
  }
  quest_n1::N1F2Diff d[quest_n1::kN1F2RecDiffs];
  const char* pair = "a_vs_b";
  uint64_t n = quest_n1::N1F2LocateInterior(a, b, o.w, o.h, win, d, quest_n1::kN1F2RecDiffs);
  const uint8_t* ep = (o.e_eyes & (1u << e)) ? o.buffer.mapping + (4 + e) * o.part : nullptr;
  if (!n && ep) {
    n = quest_n1::N1F2LocateInterior(ep, b, o.w, o.h, win, d, quest_n1::kN1F2RecDiffs);
    pair = "e_vs_b";
  }
  if (!quest_n1::N1F2RecDue(o.rec, control, n, o.rec_logged)) return;
  ++o.rec_logged;
  std::string diffs;
  for (uint32_t i = 0; i < std::min<uint64_t>(n, quest_n1::kN1F2RecDiffs); ++i) {
    const size_t at = (size_t(d[i].y) * o.w + d[i].x) * 4 + d[i].ch;
    diffs += fmt::format("{}{},{},{}:a={},b={},e={}", i ? " " : "", d[i].x, d[i].y, d[i].ch, a[at], b[at],
                         ep ? std::to_string(ep[at]) : std::string("-"));
  }
  uint32_t x8 = 0, y8 = 0;
  quest_n1::N1F2To813(d[0].x, d[0].y, o.w, o.h, o.w813, o.h813, &x8, &y8);
  uint16_t patch[quest_n1::kN1F2RecPatch * quest_n1::kN1F2RecPatch * 4];
  quest_n1::N1F2Patch813(t813, o.w813, o.h813, x8, y8, quest_n1::kN1F2RecPatch, patch);
  // the 3 x 3 output codes of A / B (and E) around the first difference, channel d[0].ch, rows by '/'
  std::string around;
  for (int dy = -1; dy <= 1; ++dy)
    for (int dx = -1; dx <= 1; ++dx) {
      const uint32_t px = uint32_t(std::clamp<int64_t>(int64_t(d[0].x) + dx, 0, int64_t(o.w) - 1));
      const uint32_t py = uint32_t(std::clamp<int64_t>(int64_t(d[0].y) + dy, 0, int64_t(o.h) - 1));
      const size_t at = (size_t(py) * o.w + px) * 4 + d[0].ch;
      around += fmt::format("{}{}/{}/{}", dx == -1 ? (dy == -1 ? "" : " | ") : " ", a[at], b[at],
                            ep ? std::to_string(ep[at]) : std::string("-"));
    }
  NfgLog(fmt::format("n1-of2rec eye={} frame={} kind={} ctl={} pair={} n={} win={},{},{},{} w={}x{} w813={}x{} "
                     "rate[e={}/{:#x}/{},a={}/{:#x}/{},b={}/{:#x}/{}] diffs[{}] at813={},{} patch813[{}] "
                     "abe3x3_ch{}[{}]",
                     eye, o.frame, o.kind, control ? 1 : 0, pair, n, win.x0, win.y0, win.x1, win.y1, o.w, o.h, o.w813,
                     o.h813, o.rate_e.level, o.rate_e.view, o.rate_e.texel, o.rate_a.level, o.rate_a.view,
                     o.rate_a.texel, o.rate_b.level, o.rate_b.view, o.rate_b.texel, diffs, x8, y8,
                     quest_n1::N1F2PatchText(patch, quest_n1::kN1F2RecPatch), d[0].ch, around));
}

// The present site of a frame with F2 planned: the frame's F2 counters; T4's own fields back.
void Gta4NativeGraphicsSystem::N1F2Presented(bool published) {
  N1State& s = *n1_;
  if (n1_frame_.f2 == quest_n1::kF2Live && published) ++s.c.take_f2;
  // an F2 frame TAIL did not show (late / lost / merged / unreached) is S0's: the present site must have run
  // N1AfterPresent for it (E released, out_written, take_s0 / refuse counted). no_after > 0 = a defect.
  if (!quest_n1::N1TailShowsE(n1_frame_.tail)) {
    ++s.c.f2_s0;
    if (!n1_frame_.after_present) ++s.c.f2_no_after;
  }
  if (n1_frame_.f2 == quest_n1::kF2Deferred || n1_frame_.f2 == quest_n1::kF2Planned) {
    // (T4's arm never reached: T1 was skipped and never recorded - 823 stale for this frame's T4, a defect)
    // (an in-place key frame recorded T1 at its own place - no defect)
    if (n1_frame_.f2 == quest_n1::kF2Deferred && !n1_frame_.f2_inplace) ++s.c.f2_unreached;
  }
  if (n1_f2_cmd_ && !n1_f2_warm_) N1F2UseAlt(*const_cast<NativeCommand*>(n1_f2_cmd_), false);
  // (F2-E) the band work owed at V never ran: the frame showed today's F2(-K) band (a defect, expected 0)
  if (n1_frame_.f2_edge) {
    n1_frame_.f2_edge = false;
    ++s.c.f2e_unreached;
  }
  n1_f2_band_n_ = 0;
  n1_f2_band_draw_ = nullptr;
  n1_f2_quiet_x813_ = false;
  n1_f2_cmd_ = nullptr;
  n1_f2_t4_ = nullptr;
  n1_f2_v_ = SIZE_MAX;
  n1_f2_warm_ = false;
  quest_composite_filter_pin_ = UINT32_MAX;
}

// N1Release: the HdrTap modules and the O-F2 scratch.
void Gta4NativeGraphicsSystem::N1F2Release() {
  n1_f2_walk_ = nullptr;
  n1_f2_warm_ = false;
  quest_composite_filter_pin_ = UINT32_MAX;
  n1_f2_cmd_ = nullptr;
  n1_f2_t4_ = nullptr;
  n1_f2_v_ = SIZE_MAX;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (n1_ && device) {
    N1State::F2Oracle& o = n1_->f2o;
    nd_dr::DestroyImage(device, o.a);
    nd_dr::DestroyImage(device, o.b);
    if (o.buffer.buffer) DestroyNativeUploadBuffer(o.buffer);
    o = N1State::F2Oracle{};
  }
  if (!device) return;
  N1F2ShaderStore& store = N1F2Store();
  std::lock_guard lock(store.mutex);
  for (auto& [key, e] : store.entries) {
    for (auto& set : e.modules)
      for (VkShaderModule& m : set) {
        if (m) device->functions().vkDestroyShaderModule(device->device(), m, nullptr);
        m = VK_NULL_HANDLE;
      }
    for (VkShaderModule m : e.retired)
      if (m) device->functions().vkDestroyShaderModule(device->device(), m, nullptr);
    e.retired.clear();
    e.tried = {};
    e.stage = -1;
    e.proven = false;
    e.patched = 0;
    e.warmed = e.warm_failed = 0;
  }
}
