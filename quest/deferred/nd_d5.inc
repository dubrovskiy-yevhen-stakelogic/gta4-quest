// The packed-depth alias pass P1 (RecordPackedDepthAlias: 805 -> 806 RGBA8, one full-eye Direct pass per eye, 0.60 ms
// scope) is not recorded; the deferred-light pixel shaders that sample 806 read the stencil aspect of the image P1
// reads instead (G's stencil view under D2's rename, else 805's own packed_stencil_view). Part of quest/deferred,
// included by graphics_system.cpp after nd_fog.inc (member definitions of Gta4NativeGraphicsSystem inside
// rex::graphics::gta4_native; nd_r3_chain.inc's D2 views, debts and NdLaBarrier, nd_dual_record.inc's nd_dr:: images /
// Seed / NdDrSuspendHooks are reused). The pure part (families, SPIR-V prover / rewrite, decode kinds, X6 judge, the
// gate, stencil lifetimes, the binding audit, the output compare) is nd_d5_logic.h (host test tests/run_d5_tests.sh).
//
// gta4_quest_nd_chain bit 16 (kNdR3ChainD5; default 0 - the cvar's default stays 3).
//   gta4_quest_nd_d5_oracle N      O-D5, the OUTPUT oracle: every N-th live frame one swapped reader (rotating over
//                                  the frame's readers) is drawn twice - A: the real D5 draw into the real target;
//                                  B: the same draw replayed on the OLD path (806 written by P1 right after A, the
//                                  reader's old descriptors from a second working-set assignment, the stock module)
//                                  into twins of its colour / depth-stencil targets seeded from the real ones just
//                                  before A - and the colour targets are compared byte for byte, both eyes (logcat
//                                  GTA4ND `nd-d5-oracle`, verdict PASS / FAIL). 0 = off. The frame is a real live
//                                  frame up to and including A (P1 is skipped as on every live frame).
//   gta4_quest_nd_d5_oracle_neg    negative controls; every one MUST be caught (verdict CONTROL_OK, CONTROL_BLIND =
//                                  the check is blind):
//                                  1: O-D5's B replays the rewrite's NEGATIVE variant (decoded stencil in .x, .z = 0;
//                                     the "read .x -> FAIL" on the output);
//                                  2: the live readers take the negative variant (the frame is wrong on purpose): O-D5
//                                     (B = old path) must differ;
//                                  3: the live readers' swapped stage binds a DECOY stencil view (a scratch D32S8 image
//                                     cleared to stencil 0xA5, its own lifetime) instead of the planned one: the
//                                     binding audit (nd-d5-audit) and O-D5 must both differ. 0 = off.
//
// PLAN (NdD5PlanFrame, top of PrepareFrameTextures right after NdR3ChainPlanFrame; nd_d5_logic.h NdD5Decide).
// Readers = every draw of the frame sampling a packed alias (a texture whose resource has packed_depth_source).
// Live only when: the bit is on, not latched off, the paged indexed backend (the per-draw view swap), not a
// diagnostic frame, no other light variant may claim the draws (gta4_quest_nd_marks / _nd_light_earlyout /
// m28 light const off), exactly one alias, its source 805 a D32S8 2D one-mip one-sample image of the alias' size
// whose packed_stencil_view exists (a P1 ran before: D2's copy then copies the stencil, so P1's stencil input is
// the D2 view's), the alias' guest swizzle puts raw[0] (the stencil byte) in .z, every reader after the frame's
// first resolve into 805 with no resolve into 805 / the alias between that resolve and the last reader, every
// reader a D5 family (nd_d5_logic.h kNdD5Families) whose module sources are proven at its CTAB stencil stage with
// the alias bound exactly at that stage, its sampler NEAREST (min, mag, mipmap; no anisotropy, compare or border
// address), X6 PASS, and the D5 variant pipeline built for EVERY reader's pipeline proxy key (NdD5DrawKey: the
// pipeline-key inputs of the command - shaders, vertex declaration / strides, render-target formats, the static
// fixed-function fields of NativePipelineKey, the primitive type, the variant byte; readiness per draw key, not per
// shader). Not live but everything else holds: WARM - today's path; the readers' variant pipelines are built at their
// draws (stock returned) and their keys become ready; X6 is dispatched once.
// WALK (the binding loop, graphics_system.cpp): a planned reader skips the lean and cross-frame memo reuse; the
// in-frame reuse is allowed only from another SWAPPED reader (equal inputs, the same rename state: the walk clears
// its caches at every rename). At the alias' stage it binds the stencil view instead of 806's view (NdD5BindStage: G's
// stencil view when 805's slot is D2's G view at this draw, 805's own packed_stencil_view when 805 is not renamed; any
// other rename: that reader is not swapped and P1 records).
// STENCIL LIFETIMES: the paged working set keys slots by lifetime alone, so the stencil view carries a lifetime of its
// own (NdD5LifetimeCache, allocated from next_native_image_lifetime_ once per (owner lifetime, view)); never 805's
// descriptor_lifetime / D2's gviews.lifetime, which the depth view of the same image uses in the same draws. Before the
// assignment NdD5CheckKey refuses a key in which one lifetime carries two views (the swap is reverted: 806's view, the
// stock pipeline, P1 records; D5 latched off).
// BINDING AUDIT (every live frame, NdD5WalkEnd after the walk, before the publication): for every full-path reader,
// every bound stage's page slot (descriptor_page / texture_descriptor_indices) must hold the lifetime and views of its
// key - the planned stencil view at the swapped stage, 805's / G's depth view at the depth stage; on oracle frames and
// every 30th live frame also a page scan (every live slot of a watched lifetime holds the watched view). A failure
// latches D5 off (nd-d5-audit ... verdict=FAIL).
// PIPELINE (NdD5Pipeline, GetOrCreateDrawPipeline): swapped readers take key.nd_light_variant = 0xA0 | kind << 1 |
// neg -> GetOrCreatePipeline -> NdD5Module. A variant that fails on a live frame is NOT replaced by the stock module
// (it would sample the integer stencil view through a float image type): the draw is not recorded (the renderer's
// failed-draw path), pipe_failed counts it, D5 latches off.
// RECORD: P1 (both RecordPackedDepthAlias call sites) is skipped for the planned alias when every reader was swapped
// and the frame is not an R3 old-path frame; debt (c) "806 = alias(805)" opens (nd_r3_common.h). O-D5 frames are
// no exception (the checked frame is a real live frame).
// DEBT (c): paid (RecordPackedDepthAlias with today's source views, outside any scope, inside the stereo frame)
// at the start of a frame that is not D5-live (NdR3ChainFrameStart; while it is open the prepare-time refresh,
// which runs before the stereo frame and would write the left eye only, is skipped too); superseded when today's
// P1 records again; dropped (LOST) when 806 is gone. A live frame carries it (806 stays stale; no reader).
// EXACTNESS: nd_d5_logic.h header. The binding audit proves the views the readers were given; O-D5 compares a
// reader's light output against the old path on the device (O-D5 samples one reader per oracle frame). X6 (once per
// session, the first frame with the bit on): a 256 x 1 RGBA8 image with bytes (s, s, s, s) is sampled by nd_d5_x6.comp
// (NEAREST textureLod and texelFetch); after the slot fence NdD5X6Judge picks the decode kind (0: RN(s / 255) from
// integers, 1: float(s) * RN(1/255)) or FAILs (D5 latched off); its control (s ^ 1)
// must fail (logged CONTROL_OK).
// Logs (logcat GTA4ND): nd-d5 x6 ... (once), nd-d5 prove / module (once each), nd-d5/frame every 150 frames:
// live / warm / why counts, readers, swapped, reused, holders, unswapped, p1_skipped, pipe_failed, audit, debt (c),
// X6, oracle samples / skips, plan / walk CPU; nd-d5-audit f= ...; nd-d5-oracle f= k= ps= holder= eye= px= diff=
// first= bbox= neg= verdict=; nd-d5-oracle-skip f= reason=.
//
// HOOKS (graphics_system.cpp; every one a bool / pointer test while the bit is 0):
//   * RegisterShader: NdD5RegisterShader (the four final module sources of the D5 families);
//   * GetOrCreatePipeline (key.nd_light_variant 0xA0..0xA3): NdD5Module;
//   * PrepareFrameTextures: NdD5PlanFrame after NdR3ChainPlanFrame; the binding loop: NdD5WalkReader, NdD5Reuse
//     (in-frame reuse), NdD5BindStage, NdD5CheckKey (before the paged assignment), NdD5WalkKey (after it: O-D5's
//     alt key); NdD5WalkEnd before PublishIndexedWorkingSet;
//   * GetOrCreateDrawPipeline: NdD5Pipeline for swapped readers (live) / readers (warm) / the O-D5 replay;
//   * RecordPackedDepthAlias: NdD5SkipAlias; NdR3ChainFrameStart's place: NdD5FrameStart (debt (c), X6, decoy);
//   * the record loop: the sample's draw -> NdD5AtDraw / NdD5Seed (scope ended); nd_d5_v_ -> NdD5V at the next
//     command (scope ended); the indexed merge never merges the sample (nd_d5_sample_);
//   * after the loop: NdD5EndFrame; CompleteNativeFrameSlot: NdD5OnSlotCompleted; teardown: NdD5Release;
//     DestroyShaderResources: NdD5DestroyModules.

#include "deferred/nd_d5_logic.h"
#include "nfg/nfg_d5_rc.inc"  // The D5 FAIL root-cause instrumentation (O-D5 frames only)

REXCVAR_DEFINE_UINT32(gta4_quest_nd_d5_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "D5 output oracle O-D5 (gta4_quest_nd_chain bit 16): every N-th live frame one reader is "
                      "drawn again on the old path (P1 + 806 + stock module) into twins of its targets and the "
                      "colour outputs are compared byte for byte, both eyes (logcat GTA4ND nd-d5-oracle). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_d5_oracle_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "D5 negative controls (each must report CONTROL_OK): 1 = O-D5's replay takes the rewrite's "
                      "negative variant (stencil in .x); 2 = the live readers take the negative variant (the picture "
                      "is wrong on purpose; O-D5 must differ); 3 = the live readers bind a decoy stencil view "
                      "(the binding audit and O-D5 must differ). 0 = off")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint8_t kNdD5VariantBase = 0xA0u;  // 0xA0 | kind << 1 | neg (before R4's >= 0x80 dispatch)
constexpr bool NdD5IsVariant(uint8_t v) { return (v & 0xFCu) == kNdD5VariantBase; }
constexpr uint32_t kNdD5LogFrames = 150, kNdD5ScanFrames = 30;
constexpr uint32_t kNdD5X6Pending = 1, kNdD5X6Pass = 2, kNdD5X6Fail = 3;
constexpr uint8_t kNdD5DecoyStencil = 0xA5u;
constexpr size_t kNdD5MaxReadyKeys = 4096;
constexpr uint32_t kNdD5ReplayStock = 1, kNdD5ReplayNeg = 2;

struct NdD5ShaderStore {
  std::mutex mutex;
  struct Entry {
    uint64_t hash = 0;
    uint32_t stage = 0;
    std::array<std::vector<uint32_t>, 4> spirv;
    int8_t proven = -1;  // -1 not tried, 0 refused, 1 every source proven at `stage`
    // [kind * 2 + neg][module index (EFT ? 4 : 0) + pixel module variant]
    std::array<std::array<VkShaderModule, 8>, 4> modules{};
    std::array<std::array<uint8_t, 8>, 4> tried{};
  };
  std::unordered_map<const void*, Entry> entries;
};
NdD5ShaderStore& NdD5Store() {
  static NdD5ShaderStore store;
  return store;
}
// Bytes per texel of the colour formats O-D5 reads back (0: not compared).
uint32_t NdD5Bpp(VkFormat f) {
  switch (f) {
    case VK_FORMAT_R16G16B16A16_SFLOAT: case VK_FORMAT_R16G16B16A16_UNORM: return 8;
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32: case VK_FORMAT_R16G16_SFLOAT: case VK_FORMAT_R32_SFLOAT: return 4;
    case VK_FORMAT_R16_SFLOAT: return 2;
    case VK_FORMAT_R8_UNORM: return 1;
    default: return 0;
  }
}
bool NdD5HasStencil(VkFormat f) {
  return f == VK_FORMAT_D32_SFLOAT_S8_UINT || f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D16_UNORM_S8_UINT;
}
bool NdD5IsDepth(VkFormat f) {
  return NdD5HasStencil(f) || f == VK_FORMAT_D32_SFLOAT || f == VK_FORMAT_D16_UNORM ||
         f == VK_FORMAT_X8_D24_UNORM_PACK32;
}
}  // namespace

// ---------------------------------------------------------------- state --
struct Gta4NativeGraphicsSystem::NdD5State {
  const ui::vulkan::VulkanDevice* device = nullptr;
  // ---- latched / plan (render worker, PrepareFrameTextures) ----
  bool bit = false, failed = false;
  uint32_t plan_frame = UINT32_MAX;
  quest_nd_d5::NdD5Why why = quest_nd_d5::NdD5Why::kOff;
  bool live = false, warm = false;
  uint32_t neg = 0;
  uint64_t alias_generation = 0, source_generation = 0;
  NativeTextureImage* t805 = nullptr;
  uint32_t stage_bits = 0;  // the readers' stencil stages (the walk's prefilter)
  struct Reader {
    const NativeCommand* cmd = nullptr;
    uint32_t stage = 0;
    bool swapped = false, reused = false;
    uint8_t holder = 0;                                // 1: 805's own stencil view, 2: D2's G stencil view
    VkImageView view = VK_NULL_HANDLE;                 // the planned stencil view
    uint64_t lifetime = 0;                             // its own lifetime (NdD5LifetimeCache)
    VkImageView bound = VK_NULL_HANDLE;                // what the walk bound (the planned view; the decoy at neg 3)
    VkImageView orig_view = VK_NULL_HANDLE;            // 806's view / lifetime (O-D5's alt key)
    uint64_t orig_lifetime = 0;
  };
  std::vector<Reader> rd;
  quest_nd_d5::NdD5PtrIndex index;
  int64_t cur = -1;  // the walk's current reader (NdD5WalkReader)
  uint32_t swapped_count = 0;
  bool walk_broken = false;  // a reader was not swapped: P1 records this frame
  struct Expect {
    const NativeCommand* cmd = nullptr;
    uint32_t stage = 0;
    uint64_t lifetime = 0;
    std::array<uint64_t, 4> views{};
  };
  std::vector<Expect> expect;               // binding audit: every bound stage of every full-path reader
  std::vector<quest_nd_d5::NdD5Watch> watch;  // page scan: (lifetime, view) pairs of the frame
  quest_nd_d5::NdD5LifetimeCache lifetimes;
  std::unordered_set<uint64_t> ready_keys;  // pipeline proxy keys (NdD5DrawKey) whose variant was built
  struct ShaderMemo {
    const NativeShader* ps = nullptr;
    uint64_t hash = 0;
    uint32_t stage = 0;
    bool proven = false;
  };
  std::vector<ShaderMemo> shader_memo;  // lockless plan-time copy of NdD5Proven
  struct SamplerMemo {
    uint64_t lifetime = 0;
    xenos::xe_gpu_texture_fetch_t fetch{};
    bool nearest = false;
  };
  std::array<SamplerMemo, 8> sampler_memo{};
  uint32_t sampler_next = 0;
  std::vector<std::pair<size_t, uint64_t>> resolves;  // plan scratch: (index, destination generation)
  std::vector<quest_nd_d5::NdD5Reader> plan_readers;  // plan scratch
  std::vector<size_t> plan_index;                     // plan scratch
  uint64_t oracle_counter = 0, oracle_seq = 0, audit_seq = 0;
  // ---- record ----
  bool record_skip = false;  // this frame skips P1 for alias_generation (NdD5FrameStart)
  bool paying = false;       // NdD5Pay / O-D5 is recording today's P1
  uint64_t latch = 0;
  // ---- neg 3 decoy ----
  nd_dr::Image decoy{};
  uint64_t decoy_lifetime = 0;
  bool decoy_ready = false;
  // ---- X6 ----
  uint32_t x6 = 0;  // 0 not run, kNdD5X6Pending, kNdD5X6Pass, kNdD5X6Fail
  uint32_t kind = 0;
  uint32_t x6_slot = 0;
  uint64_t x6_latch = 0;
  nd_dr::Image lut{};
  NativeUploadBuffer x6_buffer{};  // [0, 1024): the LUT bytes; [1024, 1024 + 2048): the results
  bool x6_coherent = false;
  VkSampler sampler = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet set = VK_NULL_HANDLE;
  VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;
  // ---- O-D5 ----
  struct Oracle {
    bool frame = false;                  // this live frame samples one reader
    uint32_t sample_k = UINT32_MAX;      // its index in rd
    const NativeCommand* cmd = nullptr;  // set by the walk (full path, swapped)
    bool alt_ok = false;                 // the old-path key's second assignment
    uint32_t alt_page = 0;
    std::array<uint32_t, kTextureStageCount> alt_tex{}, alt_smp{};
    uint32_t replay = 0;  // kNdD5ReplayStock / kNdD5ReplayNeg while B records
    enum class Phase : uint8_t { kIdle, kSeeded, kDone } phase = Phase::kIdle;
    NativeRenderingTarget target{};
    NativeSurfaceImage* color = nullptr;
    NativeSurfaceImage* depth = nullptr;
    uint32_t bpp = 0, w = 0, h = 0;
    nd_dr::Image twin{}, dtwin{};
    NativeUploadBuffer buffer{};
    bool coherent = true;
    VkDeviceSize part = 0;
    // pending readback
    bool pending = false;
    uint32_t slot = 0, rb_frame = 0, eyes = 0, k = 0, neg = 0;
    uint64_t latch = 0, ps_hash = 0;
    uint8_t holder = 0;
    bool late = false, rb_late = false;  // B at the frame end (commands recorded between A and B)
    quest_nfg::NfgD5Ctx nfg{};  // Window / stencil serials of the sample (nfg_d5_rc.inc)
  } o;
  // ---- counters (since the last line) ----
  uint32_t report_frames = 0;
  std::array<uint64_t, size_t(quest_nd_d5::NdD5Why::kCount)> why_count{};
  uint64_t readers_n = 0, swapped_n = 0, reused_n = 0, held_805 = 0, held_g = 0, p1_skipped = 0, pipe_failed = 0,
           unswapped = 0, debt_paid = 0, debt_lost = 0, oracle_samples = 0, oracle_skips = 0, audit_checked = 0,
           audit_bad = 0, scan_bad = 0, key_conflicts = 0, plan_ns = 0, walk_ns = 0;
};

// ---------------------------------------------------------------- shaders --
void Gta4NativeGraphicsSystem::NdD5RegisterShader(const NativeShader* shader, uint64_t hash,
                                                  const std::vector<uint32_t>& stock_early,
                                                  const std::vector<uint32_t>& stock_late,
                                                  const std::vector<uint32_t>& override_early,
                                                  const std::vector<uint32_t>& override_late) {
  const quest_nd_d5::NdD5Family* family = quest_nd_d5::NdD5FamilyOf(hash);
  if (!shader || !family) return;
  NdD5ShaderStore& store = NdD5Store();
  std::lock_guard lock(store.mutex);
  NdD5ShaderStore::Entry& e = store.entries[shader];
  if (e.hash == hash && !e.spirv[0].empty()) return;
  e = {};
  e.hash = hash;
  e.stage = family->stage;
  e.spirv = {stock_early, stock_late, override_early, override_late};
}

// Every module source of `shader` proven at its family's stencil stage (cached in the store, logged once).
// *known: the store has the shader (the answer is final for this shader object).
bool Gta4NativeGraphicsSystem::NdD5Proven(const NativeShader* shader, uint32_t* stage, bool* known) {
  if (known) *known = false;
  if (!shader) return false;
  NdD5ShaderStore& store = NdD5Store();
  std::lock_guard lock(store.mutex);
  const auto it = store.entries.find(shader);
  if (it == store.entries.end() || it->second.hash != shader->hash || it->second.spirv[0].empty()) return false;
  NdD5ShaderStore::Entry& e = it->second;
  if (known) *known = true;
  if (stage) *stage = e.stage;
  if (e.proven >= 0) return e.proven == 1;
  e.proven = 1;
  std::string note;
  for (uint32_t i = 0; i < 4; ++i) {
    if (e.spirv[i].empty()) continue;
    quest_nd_d5::NdD5Info info;
    const quest_nd_d5::NdD5Status status = quest_nd_d5::NdD5Audit(e.spirv[i], e.stage, &info);
    note += fmt::format("{}{}:{}{}{}/s{}c{:X}o{:X}", note.empty() ? "" : ",", i, quest_nd_d5::NdD5StatusName(status),
                        *info.why ? ":" : "", info.why, info.samples, info.components, info.operand_mask);
    if (status != quest_nd_d5::NdD5Status::kOk) e.proven = 0;
  }
  NdLog(fmt::format("nd-d5 prove hash={:016X} stage={} proven={} sources=[{}]", e.hash, e.stage, e.proven, note));
  return e.proven == 1;
}

// Plan time, lockless after the first answer per shader object.
bool Gta4NativeGraphicsSystem::NdD5ProvenCached(const NativeShader* shader, uint32_t* stage) {
  NdD5State& s = *nd_d5_;
  for (const NdD5State::ShaderMemo& m : s.shader_memo)
    if (m.ps == shader && m.hash == shader->hash) {
      *stage = m.stage;
      return m.proven;
    }
  bool known = false;
  uint32_t st = 0;
  const bool proven = NdD5Proven(shader, &st, &known);
  *stage = st;
  if (known) {
    if (s.shader_memo.size() >= 64) s.shader_memo.clear();
    s.shader_memo.push_back({shader, shader->hash, st, proven});
  }
  return proven;
}

// GetOrCreatePipeline (NdD5IsVariant(key.nd_light_variant)): the D5 module of the module index
// ((early_fragment_tests ? 4 : 0) + pixel module variant), built as the registration built that module
// (AddSpirvEarlyFragmentTests for index >= 4), then rewritten. Kind / neg from the variant byte.
VkShaderModule Gta4NativeGraphicsSystem::NdD5Module(const NativeShader* shader, uint8_t variant, uint32_t index) {
  if (!shader || !NdD5IsVariant(variant) || index >= 8) return VK_NULL_HANDLE;
  NdD5ShaderStore& store = NdD5Store();
  std::lock_guard lock(store.mutex);
  const auto it = store.entries.find(shader);
  if (it == store.entries.end() || it->second.hash != shader->hash || it->second.proven != 1) return VK_NULL_HANDLE;
  NdD5ShaderStore::Entry& e = it->second;
  const uint32_t vi = uint32_t(variant & 3u);  // kind << 1 | neg
  if (e.tried[vi][index]) return e.modules[vi][index];
  e.tried[vi][index] = 1;
  const std::vector<uint32_t>& source = e.spirv[index & 3u];
  quest_nd_d5::NdD5Info info;
  quest_nd_d5::NdD5Status status = quest_nd_d5::NdD5Status::kInvalid;
  std::vector<uint32_t> words;
  bool early = false;
  if (!source.empty()) {
    std::optional<std::vector<uint32_t>> eft;
    if (index >= 4) eft = AddSpirvEarlyFragmentTests(source);
    early = eft.has_value();
    status = quest_nd_d5::NdD5Rewrite(eft ? *eft : source, e.stage, words, vi >> 1, (vi & 1u) != 0, &info);
  }
  if (status == quest_nd_d5::NdD5Status::kOk) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
    if (vulkan_device)
      e.modules[vi][index] =
          ui::vulkan::util::CreateShaderModule(vulkan_device, words.data(), words.size() * sizeof(uint32_t));
  }
  NdLog(fmt::format("nd-d5 module hash={:016X} stage={} index={} early={} kind={} neg={} status={} why={} samples={} "
                    "+{} words module={}",
                    e.hash, e.stage, index, early ? 1 : 0, vi >> 1, vi & 1u, quest_nd_d5::NdD5StatusName(status),
                    *info.why ? info.why : "-", info.samples, info.added_words, e.modules[vi][index] ? 1 : 0));
  return e.modules[vi][index];
}

void Gta4NativeGraphicsSystem::NdD5DestroyModules() {
  NdD5ShaderStore& store = NdD5Store();
  std::lock_guard lock(store.mutex);
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  for (auto& [shader, e] : store.entries) {
    (void)shader;
    for (auto& set : e.modules)
      for (VkShaderModule& module : set) {
        if (module && vulkan_device) vulkan_device->functions().vkDestroyShaderModule(vulkan_device->device(), module, nullptr);
        module = VK_NULL_HANDLE;
      }
    e.tried = {};
  }
  // (the pipelines built from them are gone too: no proxy key is ready any more)
  if (nd_d5_) nd_d5_->ready_keys.clear();
}

// The pipeline proxy key of a reader: the NativePipelineKey inputs a command determines - the shaders and vertex
// declaration, the vertex strides, the render-target / depth formats and sample types, the primitive type, the
// fixed-function fields NativePipelineKey copies (no dynamic state: viewport, scissor, stencil references, blend
// constants), the variant byte. A key the target alone decides (samples, borrowed attachments, EFT) is not in
// it: such a miss compiles at the live draw (a hitch, never a stock fallback).
uint64_t Gta4NativeGraphicsSystem::NdD5DrawKey(const NativeCommand& c, uint8_t variant) const {
  using quest_nd_d5::NdD5Hash;
  const NativePipelineState& p = *c.pipeline_state;
  uint64_t h = NdD5Hash(quest_nd_d5::kNdD5HashSeed, &variant, 1);
  const void* ptrs[3] = {p.pixel_shader_resource, p.vertex_shader_resource, p.vertex_declaration_resource.get()};
  h = NdD5Hash(h, ptrs, sizeof(ptrs));
  for (const auto& vs : p.vertex_streams) h = NdD5Hash(h, &vs.stride, sizeof(vs.stride));
  for (const auto& rt : p.render_targets) {
    h = NdD5Hash(h, &rt.format, sizeof(rt.format));
    h = NdD5Hash(h, &rt.sample_type, sizeof(rt.sample_type));
  }
  h = NdD5Hash(h, &p.depth_stencil.format, sizeof(p.depth_stencil.format));
  h = NdD5Hash(h, &p.depth_stencil.sample_type, sizeof(p.depth_stencil.sample_type));
  uint32_t prim = 0;
  if (c.type == CommandType::kDrawIndexedPrimitive && c.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
    DrawIndexedPrimitiveCommand d{};
    std::memcpy(&d, c.bytes.data(), sizeof(d));
    prim = d.primitive_type;
  } else if (c.type == CommandType::kDrawPrimitive && c.bytes.size() >= sizeof(DrawPrimitiveCommand)) {
    DrawPrimitiveCommand d{};
    std::memcpy(&d, c.bytes.data(), sizeof(d));
    prim = d.primitive_type;
  } else if (c.type == CommandType::kDrawPrimitiveUp && c.bytes.size() >= sizeof(DrawPrimitiveUpCommand)) {
    DrawPrimitiveUpCommand d{};
    std::memcpy(&d, c.bytes.data(), sizeof(d));
    prim = d.primitive_type;
  }
  const uint32_t type = uint32_t(c.type);
  h = NdD5Hash(h, &type, sizeof(type));
  h = NdD5Hash(h, &prim, sizeof(prim));
  const NativeFixedFunctionState& f = c.fixed_function_state;
  const uint32_t fields[] = {f.depth_enable, f.depth_function, f.depth_write_enable, f.depth_clamp_enable,
                             f.negative_one_to_one_clip_space, f.cull_mode, f.polygon_mode, f.blend_enable,
                             f.source_blend, f.destination_blend, f.blend_operation, f.source_blend_alpha,
                             f.destination_blend_alpha, f.blend_operation_alpha, f.alpha_test_enable,
                             f.alpha_function, f.alpha_to_mask_enable, f.stencil_enable, f.two_sided_stencil,
                             f.stencil_fail, f.stencil_depth_fail, f.stencil_pass, f.stencil_function,
                             f.stencil_mask, f.stencil_write_mask, f.ccw_stencil_fail, f.ccw_stencil_depth_fail,
                             f.ccw_stencil_pass, f.ccw_stencil_function, f.color_write_mask, f.sample_mask,
                             f.depth_bias_enable ? 1u : 0u};
  h = NdD5Hash(h, fields, sizeof(fields));
  h = NdD5Hash(h, f.blend_controls.data(), sizeof(f.blend_controls));
  return h;
}

// ---------------------------------------------------------------- plan --
void Gta4NativeGraphicsSystem::NdD5PlanFrame(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame) {
  using namespace quest_nd_d5;
  nd_d5_walk_ = false;
  nd_d5_draws_ = false;
  nd_d5_sample_ = nullptr;
  const bool bit = (REXCVAR_GET(gta4_quest_nd_chain) & kNdR3ChainD5) != 0;
  if (!bit && !nd_d5_) return;
  const auto t0 = std::chrono::steady_clock::now();
  if (!nd_d5_) nd_d5_ = std::make_shared<NdD5State>();
  NdD5State& s = *nd_d5_;
  s.device = static_cast<ui::vulkan::VulkanProvider*>(provider_.get())->vulkan_device();
  if (bit != s.bit && bit) s.failed = false;  // (turning the bit on again retries after a latch)
  s.bit = bit;
  s.plan_frame = submitted_frame;
  s.live = s.warm = false;
  s.rd.clear();
  s.index.Clear();
  s.cur = -1;
  s.swapped_count = 0;
  s.walk_broken = false;
  s.expect.clear();
  s.watch.clear();
  s.stage_bits = 0;
  s.o.frame = false;
  s.o.sample_k = UINT32_MAX;
  s.o.cmd = nullptr;
  s.o.alt_ok = false;
  s.alias_generation = s.source_generation = 0;
  s.t805 = nullptr;
  s.neg = REXCVAR_GET(gta4_quest_nd_d5_oracle_neg);
  nd_d5_alias_ = s.bit || NdR3DebtOpen(kNdR3DebtC);
  NdD5Frame f;
  f.bit = bit;
  f.failed = s.failed || s.x6 == kNdD5X6Fail;
  f.paged = native_descriptor_backend_ == NativeDescriptorBackend::kIndexed && native_descriptor_paging_;
  f.old_path = ShouldLogDiagnosticFrame(submitted_frame) ||
               CachedDiagnosticsEnabled(rex::diagnostics::Category::kNativeProbes);
  f.x6_pass = s.x6 == kNdD5X6Pass;
  const bool variants_free = !REXCVAR_GET(gta4_quest_nd_marks) && !REXCVAR_GET(gta4_quest_nd_light_earlyout) &&
                             !m28_light_const_;
  // The variant byte live frames will take (the proxy keys are keyed by it).
  const uint8_t variant = uint8_t(kNdD5VariantBase | ((s.kind & 1u) << 1) | (s.neg == 2 ? 1u : 0u));
  std::vector<NdD5Reader>& readers = s.plan_readers;
  std::vector<size_t>& reader_index = s.plan_index;
  readers.clear();
  reader_index.clear();
  if (bit) {
    uint64_t first_alias = 0;
    uint32_t alias_count = 0;  // distinct packed aliases (0, 1 or "more": 2)
    size_t first_source_resolve = SIZE_MAX, last_reader = 0;
    bool write_between = false;
    s.resolves.clear();
    // One pass: the readers (used stages only) and the frame's resolves.
    for (size_t i = 0; i < commands.size(); ++i) {
      const NativeCommand& c = *View(commands, i);
      if (c.type == CommandType::kResolve) {
        if (c.resolve_destination) s.resolves.emplace_back(i, c.resolve_destination->generation);
        continue;
      }
      const bool draw = c.type == CommandType::kDrawPrimitive || c.type == CommandType::kDrawPrimitiveUp ||
                        c.type == CommandType::kDrawIndexedPrimitive;
      if (!draw || !c.pipeline_state) continue;
      uint32_t mask = 0;
      uint64_t alias = 0;
      for (uint32_t m = c.used_texture_mask; m; m &= m - 1) {
        const uint32_t st = uint32_t(std::countr_zero(m));
        if (st >= c.textures.size()) break;
        if (!c.textures[st] || !c.textures[st]->packed_depth_source) continue;
        mask |= 1u << st;
        alias = c.textures[st]->generation;
        if (!alias_count) {
          first_alias = alias;
          alias_count = 1;
        } else if (alias != first_alias) {
          alias_count = 2;
        }
      }
      if (!mask) continue;
      NdD5Reader r;
      r.alias = alias;
      const NativeShader* ps = c.pipeline_state->pixel_shader_resource;
      r.ps_hash = ps ? ps->hash : 0;
      r.stage_mask = mask;
      uint32_t stage = 0;
      r.module_ok = ps && NdD5ProvenCached(ps, &stage);
      r.variant_free = variants_free;
      r.pipelines_ready = r.module_ok && s.ready_keys.contains(NdD5DrawKey(c, variant));
      // The sampler the walk will bind at the stencil stage (GetOrCreateSampler is the walk's own call; memoized
      // per (alias lifetime, fetch constant)).
      if (r.module_ok && (mask & (1u << stage))) {
        const auto entry = native_texture_images_.find(alias);
        NativeTextureImage* image = entry != native_texture_images_.end() ? entry->second.get() : nullptr;
        if (image) {
          const xenos::xe_gpu_texture_fetch_t& fetch = c.texture_fetches[stage];
          bool found = false;
          for (const NdD5State::SamplerMemo& m : s.sampler_memo)
            if (m.lifetime == image->descriptor_lifetime && std::memcmp(&m.fetch, &fetch, sizeof(fetch)) == 0) {
              r.sampler_nearest = m.nearest;
              found = true;
              break;
            }
          if (!found) {
            NativeSampler* sampler = GetOrCreateSampler(fetch, image, nullptr);
            if (sampler && sampler->sampler) {
              const VkSamplerCreateInfo& si = sampler->creation_info;
              r.sampler_nearest = si.magFilter == VK_FILTER_NEAREST && si.minFilter == VK_FILTER_NEAREST &&
                                  si.mipmapMode == VK_SAMPLER_MIPMAP_MODE_NEAREST && !si.anisotropyEnable &&
                                  !si.compareEnable && !si.unnormalizedCoordinates &&
                                  si.addressModeU != VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER &&
                                  si.addressModeV != VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
              NdD5State::SamplerMemo& m = s.sampler_memo[s.sampler_next++ % s.sampler_memo.size()];
              m.lifetime = image->descriptor_lifetime;
              m.fetch = fetch;
              m.nearest = r.sampler_nearest;
            }
          }
        }
      }
      readers.push_back(r);
      reader_index.push_back(i);
      last_reader = i;
    }
    f.aliases = alias_count;
    if (alias_count == 1) {
      s.alias_generation = first_alias;
      const auto entry = native_texture_images_.find(s.alias_generation);
      NativeTextureImage* alias = entry != native_texture_images_.end() ? entry->second.get() : nullptr;
      NativeTextureImage* source = nullptr;
      if (alias && alias->source && alias->source->packed_depth_source) {
        s.source_generation = alias->source->packed_depth_source->generation;
        const auto se = native_texture_images_.find(s.source_generation);
        source = se != native_texture_images_.end() ? se->second.get() : nullptr;
      }
      constexpr VkImageAspectFlags kDs = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
      f.source_ok = alias && source && source->aspect == kDs && source->view_type == VK_IMAGE_VIEW_TYPE_2D &&
                    source->mip_levels == 1 && source->samples == VK_SAMPLE_COUNT_1_BIT &&
                    source->packed_stencil_view && source->resource.image && alias->mip_levels == 1 &&
                    alias->format == VK_FORMAT_R8G8B8A8_UNORM && alias->width == source->width &&
                    alias->height == source->height && alias->resource.image &&
                    ((uint32_t(alias->source->fetch.swizzle) >> 6) & 7u) == 0u;
      if (f.source_ok) s.t805 = source;
      // The order: every reader after the frame's first resolve into 805; no resolve into 805 / the alias after
      // it before the last reader.
      for (const auto& [i, g] : s.resolves) {
        if (readers.empty()) break;
        if (g != s.source_generation && g != s.alias_generation) continue;
        if (g == s.source_generation && first_source_resolve == SIZE_MAX) {
          first_source_resolve = i;
          continue;
        }
        if (first_source_resolve == SIZE_MAX || i < last_reader) write_between = true;
      }
      if (first_source_resolve == SIZE_MAX || (!reader_index.empty() && reader_index.front() < first_source_resolve))
        write_between = true;
    }
    f.write_between = write_between;
  }
  const NdD5Decision d = NdD5Decide(f, readers);
  s.why = d.why;
  ++s.why_count[size_t(d.why)];
  s.readers_n += readers.size();
  if (d.why == NdD5Why::kLive || d.why == NdD5Why::kWarm) {
    s.rd.reserve(readers.size());
    for (size_t k = 0; k < readers.size(); ++k) {
      NdD5State::Reader r;
      r.cmd = View(commands, reader_index[k]);
      const NdD5Family* fam = NdD5FamilyOf(readers[k].ps_hash);
      r.stage = fam ? fam->stage : 0u;
      s.stage_bits |= 1u << r.stage;
      s.index.Add(r.cmd, uint32_t(k));
      s.rd.push_back(r);
    }
    s.index.Seal();
  }
  s.live = d.live;
  s.warm = d.why == NdD5Why::kWarm;
  if (s.live && !s.rd.empty()) {
    const uint32_t n = REXCVAR_GET(gta4_quest_nd_d5_oracle);
    s.o.frame = n && ++s.oracle_counter % n == 0;
    // (rotating over the readers' positions: every family / holder is sampled over a run)
    if (s.o.frame) s.o.sample_k = uint32_t((s.oracle_seq++ * 7919u) % s.rd.size());
  }
  nd_d5_walk_ = s.live;
  nd_d5_draws_ = s.live || s.warm;
  if (d.first_bad != UINT32_MAX && d.first_bad < readers.size() && (s.report_frames % kNdD5LogFrames) == 0) {
    const NdD5Reader& r = readers[d.first_bad];
    NdLog(fmt::format("nd-d5 refuse f={} why={} reader={} ps={:016X} stages=0x{:X} module={} nearest={} free={}",
                      submitted_frame, kNdD5WhyNames[size_t(d.why)], d.first_bad, r.ps_hash, r.stage_mask,
                      r.module_ok ? 1 : 0, r.sampler_nearest ? 1 : 0, r.variant_free ? 1 : 0));
  }
  s.plan_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0)
                            .count());
}

// The reader index of `c` (-1: not a reader of this frame). A prefilter (the alias at one of the readers' stencil
// stages) keeps the lookup off every other draw.
int64_t Gta4NativeGraphicsSystem::NdD5Lookup(const NativeCommand& c) const {
  const NdD5State& s = *nd_d5_;
  for (uint32_t m = c.used_texture_mask & s.stage_bits; m; m &= m - 1) {
    const uint32_t st = uint32_t(std::countr_zero(m));
    if (st < c.textures.size() && c.textures[st] && c.textures[st]->generation == s.alias_generation)
      return s.index.Find(&c);
  }
  return -1;
}

bool Gta4NativeGraphicsSystem::NdD5WalkReader(const NativeCommand& command) {
  NdD5State& s = *nd_d5_;
  s.cur = NdD5Lookup(command);
  return s.cur >= 0;
}

// The in-frame reuse hit of a reader (`source` found with equal inputs). Allowed only from a SWAPPED reader with the
// same stencil stage (the reuse caches are cleared at every rename, so the source's swap is this draw's swap); never
// for the O-D5 sample (its alt key needs the full path). True: the reuse stands, the reader is swapped as its source.
bool Gta4NativeGraphicsSystem::NdD5Reuse(const NativeCommand& command, const NativeCommand& source) {
  NdD5State& s = *nd_d5_;
  if (s.cur < 0 || s.rd[size_t(s.cur)].cmd != &command) return false;
  if (s.o.frame && uint32_t(s.cur) == s.o.sample_k) return false;
  const int64_t k = NdD5Lookup(source);
  if (k < 0 || !s.rd[size_t(k)].swapped || s.rd[size_t(k)].stage != s.rd[size_t(s.cur)].stage) return false;
  NdD5State::Reader& r = s.rd[size_t(s.cur)];
  const NdD5State::Reader& src = s.rd[size_t(k)];
  r.holder = src.holder;
  r.view = src.view;
  r.lifetime = src.lifetime;
  r.bound = src.bound;
  r.orig_view = src.orig_view;
  r.orig_lifetime = src.orig_lifetime;
  r.reused = true;
  if (!r.swapped) {
    r.swapped = true;
    ++s.swapped_count;
  }
  ++s.reused_n;
  return true;
}

// The binding loop, one stage of a planned reader (live frame): the alias' view becomes the stencil view of the
// image P1 reads, under the stencil view's OWN lifetime. True: swapped.
bool Gta4NativeGraphicsSystem::NdD5BindStage(const NativeCommand& command, uint32_t stage,
                                            const NativeTextureImage* image, VkImageView& view, uint64_t& lifetime) {
  NdD5State& s = *nd_d5_;
  if (s.cur < 0) return false;
  NdD5State::Reader& r = s.rd[size_t(s.cur)];
  if (r.cmd != &command || r.stage != stage || !image || !image->source ||
      image->source->generation != s.alias_generation)
    return false;
  const auto refuse = [&] {
    if (r.swapped) {
      r.swapped = false;
      --s.swapped_count;
    }
    s.walk_broken = true;
    ++s.unswapped;
    return false;
  };
  // (the cached-backend fallback of the walk: no per-draw view swap there)
  if (!(native_descriptor_backend_ == NativeDescriptorBackend::kIndexed && native_descriptor_paging_)) return refuse();
  // (806 itself renamed by a planned swap: not the image P1 writes - not swapped)
  if (!prepared_texture_views_.empty() && prepared_texture_views_.contains(image)) return refuse();
  NativeTextureImage* t = s.t805;
  if (!t || !t->packed_stencil_view) return refuse();
  VkImageView v = t->packed_stencil_view, owner_view = t->resource.view;
  uint64_t owner = t->descriptor_lifetime;
  uint8_t holder = 1;
  if (!prepared_texture_views_.empty()) {
    if (const auto renamed = prepared_texture_views_.find(t); renamed != prepared_texture_views_.end()) {
      // D2's rename of 805 (G's depth view in 805's slot): G's stencil view with 805's view parameters.
      if (!nd_r3_chain_ || renamed->second.view != nd_r3_chain_->gviews.depth || !nd_r3_chain_->gviews.stencil)
        return refuse();
      v = nd_r3_chain_->gviews.stencil;
      owner_view = nd_r3_chain_->gviews.depth;
      owner = nd_r3_chain_->gviews.lifetime;
      holder = 2;
    }
  }
  const uint64_t l = s.lifetimes.Get(owner, NativeVulkanHandleIdentity(v), [this]() -> uint64_t {
    return next_native_image_lifetime_ == std::numeric_limits<uint64_t>::max() ? 0 : ++next_native_image_lifetime_;
  });
  if (!l) return refuse();
  r.orig_view = view;
  r.orig_lifetime = lifetime;
  r.view = v;
  r.lifetime = l;
  r.holder = holder;
  if (!r.swapped) {
    r.swapped = true;
    ++s.swapped_count;
  }
  const auto watch = [&](uint64_t wl, VkImageView wv) {
    const uint64_t id = NativeVulkanHandleIdentity(wv);
    for (const quest_nd_d5::NdD5Watch& w : s.watch)
      if (w.lifetime == wl && w.view == id) return;
    s.watch.push_back({wl, id});
  };
  watch(l, v);
  watch(owner, owner_view);
  // neg 3: a decoy stencil view (its own lifetime) instead of the planned one - the audit / O-D5 must see it.
  if (s.neg == 3 && s.decoy_ready && s.decoy.stencil_view) {
    view = s.decoy.stencil_view;
    lifetime = s.decoy_lifetime;
  } else {
    view = v;
    lifetime = l;
  }
  r.bound = view;
  return true;
}

// Before the paged assignment of a full-path reader: one lifetime must carry one set of views in the key (the slot
// holds one); a conflict reverts the swap (806's view and lifetime, the stock pipeline; P1 records this frame) and
// latches D5 off. Then the binding audit's expectations: every bound stage, the planned stencil view at the swapped
// stage (also under neg 3, whose decoy must then fail the audit).
template <typename Key>
void Gta4NativeGraphicsSystem::NdD5CheckKey(NativeCommand& command, Key& key) {
  NdD5State& s = *nd_d5_;
  if (s.cur < 0) return;
  NdD5State::Reader& r = s.rd[size_t(s.cur)];
  if (r.cmd != &command || !r.swapped) return;
  constexpr size_t n = std::tuple_size_v<std::remove_cvref_t<decltype(key.image_lifetimes)>>;
  std::array<std::array<uint64_t, 4>, n> views{};
  for (size_t i = 0; i < n; ++i)
    views[i] = {NativeVulkanHandleIdentity(key.images_2d[i]), NativeVulkanHandleIdentity(key.images_2d_array[i]),
                NativeVulkanHandleIdentity(key.images_3d[i]), NativeVulkanHandleIdentity(key.images_cube[i])};
  const int conflict = quest_nd_d5::NdD5KeyConflict(key.image_lifetimes.data(), views.data(), n);
  if (conflict >= 0) {
    ++s.key_conflicts;
    if (!s.failed)
      NdLog(fmt::format("nd-d5: descriptor key of a reader carries lifetime {} with two views (stage {}): the swap "
                        "is reverted, D5 off until the bit changes",
                        key.image_lifetimes[size_t(conflict)], conflict));
    s.failed = true;
    for (auto* dim : {&key.images_2d, &key.images_2d_array, &key.images_3d, &key.images_cube})
      if ((*dim)[r.stage] == r.bound) (*dim)[r.stage] = r.orig_view;
    key.image_lifetimes[r.stage] = r.orig_lifetime;
    r.swapped = false;
    --s.swapped_count;
    s.walk_broken = true;
    return;
  }
  const uint64_t bound_id = NativeVulkanHandleIdentity(r.bound), planned_id = NativeVulkanHandleIdentity(r.view);
  for (size_t i = 0; i < n; ++i) {
    if (!key.image_lifetimes[i]) continue;
    NdD5State::Expect e{&command, uint32_t(i), key.image_lifetimes[i], views[i]};
    if (i == r.stage) {
      e.lifetime = r.lifetime;
      for (uint64_t& v : e.views)
        if (v == bound_id) v = planned_id;
    }
    s.expect.push_back(e);
  }
}

// After the paged assignment of the O-D5 sample: the OLD path's key (806's view and lifetime at the stencil stage)
// gets a second assignment for the replay B (restored afterwards; the fog's X-FOG2 method). Neg 1 replays on the
// real key (no second assignment).
template <typename Key>
void Gta4NativeGraphicsSystem::NdD5WalkKey(NativeCommand& command, const Key& key) {
  NdD5State& s = *nd_d5_;
  if (!s.o.frame || s.cur < 0 || uint32_t(s.cur) != s.o.sample_k) return;
  const NdD5State::Reader& r = s.rd[size_t(s.cur)];
  if (r.cmd != &command || !r.swapped || r.reused) return;
  s.o.cmd = &command;
  if (s.neg == 1) return;
  Key alt = key;
  for (auto* dim : {&alt.images_2d, &alt.images_2d_array, &alt.images_3d, &alt.images_cube})
    if ((*dim)[r.stage] == r.bound) (*dim)[r.stage] = r.orig_view;
  alt.image_lifetimes[r.stage] = r.orig_lifetime;
  const uint32_t page = command.descriptor_page, copy = command.descriptor_copy;
  const auto tex = command.texture_descriptor_indices;
  const auto smp = command.sampler_descriptor_indices;
  const uint64_t image_epoch = command.image_descriptor_epoch, sampler_epoch = command.sampler_descriptor_epoch;
  const bool prepared = command.bindings_prepared;
  // (A failure switches the renderer to the cached backend, as for any draw: the walk restarts.)
  if (!QuestAssignIndexedWorkingSet(command, alt)) return;
  s.o.alt_page = command.descriptor_page;
  s.o.alt_tex = command.texture_descriptor_indices;
  s.o.alt_smp = command.sampler_descriptor_indices;
  s.o.alt_ok = true;
  command.descriptor_page = page;
  command.descriptor_copy = copy;
  command.texture_descriptor_indices = tex;
  command.sampler_descriptor_indices = smp;
  command.image_descriptor_epoch = image_epoch;
  command.sampler_descriptor_epoch = sampler_epoch;
  command.bindings_prepared = prepared;
}

// After the walk (paged backend, before PublishIndexedWorkingSet): the binding audit. Every expectation's page
// slot must hold its lifetime and views; on O-D5 frames and every kNdD5ScanFrames-th live frame also the page scan
// of the readers' pages. A failure (outside neg 3) latches D5 off.
void Gta4NativeGraphicsSystem::NdD5WalkEnd(uint32_t submitted_frame) {
  NdD5State& s = *nd_d5_;
  const auto t0 = std::chrono::steady_clock::now();
  uint32_t bad = 0;
  std::string first;
  for (const NdD5State::Expect& e : s.expect) {
    const NativeCommand& c = *e.cmd;
    const NativeDescriptorPage* page =
        c.descriptor_page < native_descriptor_pages_.size() ? &native_descriptor_pages_[c.descriptor_page] : nullptr;
    const uint32_t index = e.stage < c.texture_descriptor_indices.size() ? c.texture_descriptor_indices[e.stage]
                                                                          : UINT32_MAX;
    quest_nd_d5::NdD5Slot slot;
    if (page && index < page->image_slots.size()) {
      const NativeDescriptorImageSlot& p = page->image_slots[index];
      slot.generation = p.generation;
      for (size_t d = 0; d < 4; ++d) slot.views[d] = NativeVulkanHandleIdentity(p.views[d]);
    }
    if (quest_nd_d5::NdD5SlotHolds(slot, e.lifetime, e.views)) continue;
    if (!bad)
      first = fmt::format("page{}/slot{}/stage{}:want={}:{:X},got={}:{:X}", c.descriptor_page, index, e.stage,
                          e.lifetime, e.views[0], slot.generation, slot.views[0]);
    ++bad;
  }
  uint32_t scan = 0, pages = 0;
  const bool scan_frame = s.o.frame || (s.audit_seq++ % kNdD5ScanFrames) == 0;
  if (scan_frame && active_frame_slot_ < native_descriptor_working_sets_.size()) {
    const auto& planner = native_descriptor_working_sets_[active_frame_slot_];
    std::vector<uint32_t> seen;
    for (const NdD5State::Reader& r : s.rd) {
      if (!r.swapped || std::find(seen.begin(), seen.end(), r.cmd->descriptor_page) != seen.end()) continue;
      seen.push_back(r.cmd->descriptor_page);
      const size_t local = r.cmd->descriptor_page / NativeFrameContextRing::kSlotCount;
      if (local >= planner.page_count() || r.cmd->descriptor_page >= native_descriptor_pages_.size()) continue;
      const NativeDescriptorPage& page = native_descriptor_pages_[r.cmd->descriptor_page];
      int64_t at = -1;
      const uint32_t b = quest_nd_d5::NdD5ScanPage(
          planner.page(local).images, s.watch,
          [&](size_t i) { return i < page.image_slots.size() ? NativeVulkanHandleIdentity(page.image_slots[i].views[0])
                                                             : uint64_t(0); },
          &at);
      if (b && first.empty()) first = fmt::format("scan page{}/slot{}", r.cmd->descriptor_page, at);
      scan += b;
      ++pages;
    }
  }
  s.audit_checked += s.expect.size();
  s.audit_bad += bad;
  s.scan_bad += scan;
  const bool control = s.neg == 3;
  const char* verdict = quest_nd_d5::NdD5Verdict(bad + scan, control);
  if ((bad || scan) && !control) {
    if (!s.failed)
      NdLog(fmt::format("nd-d5-audit f={} checked={} bad={} scan_pages={} scan_bad={} first={} neg={} verdict={} "
                        "(D5 off until the bit changes)",
                        submitted_frame, s.expect.size(), bad, pages, scan, first, s.neg, verdict));
    s.failed = true;
  } else if (s.o.frame) {
    NdLog(fmt::format("nd-d5-audit f={} checked={} bad={} scan_pages={} scan_bad={} first={} neg={} verdict={}",
                      submitted_frame, s.expect.size(), bad, pages, scan, first.empty() ? "-" : first, s.neg,
                      verdict));
  }
  for (const NdD5State::Reader& r : s.rd)
    if (r.swapped) ++(r.holder == 2 ? s.held_g : s.held_805);
  // O-D5: the sample's draw is recorded twice only with its old-path key (or neg 1, on the real key).
  nd_d5_sample_ = s.o.frame && s.o.cmd && (s.neg == 1 || s.o.alt_ok) ? s.o.cmd : nullptr;
  if (s.o.frame && !nd_d5_sample_) {
    ++s.oracle_skips;
    NdLog(fmt::format("nd-d5-oracle-skip f={} reason={}", submitted_frame,
                      !s.o.cmd ? "sample-not-swapped" : "alt-key"));
  }
  s.walk_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0)
                            .count());
}

bool Gta4NativeGraphicsSystem::NdD5HasDraw(const NativeCommand* command) const {
  const NdD5State& s = *nd_d5_;
  if (s.o.replay == kNdD5ReplayStock) return false;            // O-D5 B, old path: the stock module
  if (s.o.replay == kNdD5ReplayNeg) return command == s.o.cmd;  // O-D5 B, neg 1: the negative variant
  const int64_t k = NdD5Lookup(*command);
  if (k < 0) return false;
  return s.live ? s.rd[size_t(k)].swapped : s.warm;
}

// GetOrCreateDrawPipeline of a reader: live - the D5 variant; a miss is NOT replaced by the stock module (that would
// sample the integer stencil view through a float image type): VK_NULL_HANDLE, the draw is not recorded, D5 latches
// off. Warm - the variant is built (its proxy key becomes ready) and today's pipeline returned. O-D5's replay (neg
// 1) - the negative variant.
VkPipeline Gta4NativeGraphicsSystem::NdD5Pipeline(const NativeCommand& command, uint32_t primitive_type,
                                                  const NativeRenderingTarget& target, uint32_t user_pointer_stride,
                                                  bool primitive_restart_enable) {
  NdD5State& s = *nd_d5_;
  if (!command.pipeline_state) return VK_NULL_HANDLE;
  const bool replay = s.o.replay != 0;
  const bool neg = replay || s.neg == 2;
  const uint8_t variant = uint8_t(kNdD5VariantBase | ((s.kind & 1u) << 1) | (neg ? 1u : 0u));
  nd_variant_override_ = variant;
  const VkPipeline pipeline = GetOrCreatePipeline(*command.pipeline_state, command.fixed_function_state,
                                                  primitive_type, target, user_pointer_stride,
                                                  primitive_restart_enable, false);
  nd_variant_override_ = 0;
  if (replay) return pipeline;
  // (ready once the variant of the judged decode kind exists: a warm build before X6 is kind 0)
  if (pipeline && s.x6 == kNdD5X6Pass) {
    if (s.ready_keys.size() >= kNdD5MaxReadyKeys) s.ready_keys.clear();
    s.ready_keys.insert(NdD5DrawKey(command, variant));
  }
  if (s.live) {
    if (pipeline) return pipeline;
    ++s.pipe_failed;
    if (!s.failed)
      NdLog(fmt::format("nd-d5: variant pipeline failed on a live frame (ps={:016X}): the draw is not recorded, D5 "
                        "off until the bit changes",
                        command.pipeline_state->pixel_shader_resource
                            ? command.pipeline_state->pixel_shader_resource->hash : 0));
    s.failed = true;
    return VK_NULL_HANDLE;
  }
  return GetOrCreatePipeline(*command.pipeline_state, command.fixed_function_state, primitive_type, target,
                             user_pointer_stride, primitive_restart_enable, false);
}

// ---------------------------------------------------------------- record --
// RecordPackedDepthAlias (both call sites). True: P1 is not recorded (the caller returns success).
bool Gta4NativeGraphicsSystem::NdD5SkipAlias(VkCommandBuffer command_buffer, NativeTextureImage& destination) {
  (void)command_buffer;
  if (!nd_d5_) return false;
  NdD5State& s = *nd_d5_;
  if (s.paying || !destination.source) return false;
  const bool ours = destination.source->generation == s.alias_generation && s.alias_generation;
  if (ours && s.record_skip) {
    NdR3DebtSet(kNdR3DebtC, &Gta4NativeGraphicsSystem::NdD5PayThunk, this, s.plan_frame);
    ++s.p1_skipped;
    return true;
  }
  if (NdR3DebtOpen(kNdR3DebtC)) {
    // Outside the stereo frame (the prepare-time refresh) a payment would write the left eye only: it waits for
    // NdD5FrameStart. Inside it, today's P1 is about to record: it supersedes the debt.
    if (!nd_r3_chain_recording_) return true;
    if (ours) NdR3DebtSupersede(kNdR3DebtC);
  }
  return false;
}

bool Gta4NativeGraphicsSystem::NdD5PayThunk(void* context, void* command_buffer, uint32_t debt, uint32_t reason) {
  (void)debt;
  return static_cast<Gta4NativeGraphicsSystem*>(context)->NdD5Pay(static_cast<VkCommandBuffer>(command_buffer),
                                                                  reason);
}
bool Gta4NativeGraphicsSystem::NdD5Pay(VkCommandBuffer command_buffer, uint32_t reason) {
  (void)reason;
  if (!nd_d5_) return false;
  NdD5State& s = *nd_d5_;
  const auto entry = native_texture_images_.find(s.alias_generation);
  NativeTextureImage* alias = entry != native_texture_images_.end() ? entry->second.get() : nullptr;
  if (!alias) {
    ++s.debt_lost;
    return false;
  }
  s.paying = true;
  const bool ok = RecordPackedDepthAlias(command_buffer, *alias);
  s.paying = false;
  if (ok) ++s.debt_paid;
  else ++s.debt_lost;
  return ok;
}

// Inside the stereo frame, before the first command: this frame's P1 decision, debt (c) paid unless this frame
// carries it, X6 dispatched once, the neg 3 decoy created (cleared here: both eyes).
void Gta4NativeGraphicsSystem::NdD5FrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame) {
  nd_d5_v_ = SIZE_MAX;
  if (!nd_d5_) {
    nd_d5_sample_ = nullptr;
    if (NdR3DebtOpen(kNdR3DebtC)) NdR3PayDebts(command_buffer, 1u << kNdR3DebtC, kNdR3PayFrameStart);
    return;
  }
  NdD5State& s = *nd_d5_;
  ++s.latch;
  const bool planned = s.plan_frame == submitted_frame;
  s.record_skip = planned && s.live && !s.walk_broken && !g_nd_r3.old_path && !s.rd.empty() &&
                  s.swapped_count == s.rd.size();
  s.o.phase = NdD5State::Oracle::Phase::kIdle;
  if (!planned) nd_d5_sample_ = nullptr;
  if (NdR3DebtOpen(kNdR3DebtC) && !s.record_skip) NdR3PayDebts(command_buffer, 1u << kNdR3DebtC, kNdR3PayFrameStart);
  if (planned) {
    s.swapped_n += s.swapped_count;
    ++s.report_frames;
  }
  if (s.bit && !s.x6) NdD5X6Record(command_buffer);
  if (s.bit && s.neg == 3 && !s.decoy.image && s.t805 && s.device &&
      next_native_image_lifetime_ != std::numeric_limits<uint64_t>::max()) {
    const auto& dfn = s.device->functions();
    constexpr VkImageAspectFlags kDs = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    if (nd_dr::CreateImage(s.device, s.t805->format, kDs, s.t805->width, s.t805->height, s.decoy) &&
        s.decoy.stencil_view) {
      NdLaBarrier(dfn, command_buffer, s.decoy.image, kDs, VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
      const VkClearDepthStencilValue value{1.0f, kNdD5DecoyStencil};
      const VkImageSubresourceRange range{kDs, 0, 1, 0, 1};
      dfn.vkCmdClearDepthStencilImage(command_buffer, s.decoy.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1,
                                      &range);
      NdLaBarrier(dfn, command_buffer, s.decoy.image, kDs, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                  VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
      s.decoy.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      s.decoy_lifetime = ++next_native_image_lifetime_;
      s.decoy_ready = true;  // (bound from the next walk on: this clear is submitted before it)
      NdLog(fmt::format("nd-d5 neg 3 decoy {}x{} stencil=0x{:02X} lifetime={}", s.decoy.width, s.decoy.height,
                        kNdD5DecoyStencil, s.decoy_lifetime));
    } else {
      nd_dr::DestroyImage(s.device, s.decoy);
      NdLog("nd-d5 neg 3 decoy: creation failed (control not run)");
    }
  }
  if (s.report_frames >= kNdD5LogFrames) {
    std::string why;
    for (size_t i = 0; i < s.why_count.size(); ++i)
      if (s.why_count[i])
        why += fmt::format("{}{}:{}", why.empty() ? "" : ",", quest_nd_d5::kNdD5WhyNames[i], s.why_count[i]);
    const auto& d = g_nd_r3_debts;
    const double n = double(s.report_frames);
    NdLog(fmt::format("nd-d5/frame n={} why={} readers={:.2f} swapped={:.2f} reused={:.2f} holders=805:{:.2f},G:{:.2f} "
                      "unswapped={} p1_skipped={:.2f} pipe_failed={} audit=checked:{:.1f},bad:{},scan_bad:{} "
                      "key_conflicts={} debt_c=open:{},opened:{},paid:{},superseded:{},lost:{} x6={} kind={} "
                      "oracle_samples={} oracle_skips={} plan_us={:.1f} walk_us={:.1f} neg={} failed={}",
                      s.report_frames, why.empty() ? "-" : why, double(s.readers_n) / n, double(s.swapped_n) / n,
                      double(s.reused_n) / n, double(s.held_805) / n, double(s.held_g) / n, s.unswapped,
                      double(s.p1_skipped) / n, s.pipe_failed, double(s.audit_checked) / n, s.audit_bad, s.scan_bad,
                      s.key_conflicts, NdR3DebtOpen(kNdR3DebtC) ? 1 : 0, d.opened[kNdR3DebtC], s.debt_paid,
                      d.superseded[kNdR3DebtC], s.debt_lost,
                      s.x6 == kNdD5X6Pass ? "pass" : s.x6 == kNdD5X6Fail ? "FAIL" : s.x6 ? "pending" : "-", s.kind,
                      s.oracle_samples, s.oracle_skips, double(s.plan_ns) / n / 1e3, double(s.walk_ns) / n / 1e3,
                      s.neg, s.failed ? 1 : 0));
    s.report_frames = 0;
    s.why_count = {};
    s.readers_n = s.swapped_n = s.reused_n = s.held_805 = s.held_g = s.p1_skipped = s.pipe_failed = s.unswapped = 0;
    s.debt_paid = s.debt_lost = s.oracle_samples = s.oracle_skips = s.audit_checked = s.audit_bad = s.scan_bad = 0;
    s.key_conflicts = s.plan_ns = s.walk_ns = 0;
  }
}

// ---------------------------------------------------------------- O-D5 --
// The record loop, the sample's draw (before it is recorded). True: the caller ends the scope and calls NdD5Seed.
bool Gta4NativeGraphicsSystem::NdD5AtDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                                          const NativeRenderingTarget& target, size_t command_index, bool diag) {
  (void)command_buffer;
  NdD5State& s = *nd_d5_;
  if (&command != nd_d5_sample_ || &command != s.o.cmd || s.o.phase != NdD5State::Oracle::Phase::kIdle) return false;
  const auto skip = [&](const char* reason) {
    ++s.oracle_skips;
    s.o.phase = NdD5State::Oracle::Phase::kDone;
    NdLog(fmt::format("nd-d5-oracle-skip f={} reason={}", s.plan_frame, reason));
    return false;
  };
  if (diag) return skip("diag");
  if (s.o.pending) return skip("busy");
  if (!s.live || s.o.sample_k >= s.rd.size() || !s.rd[s.o.sample_k].swapped) return skip("not-swapped");
  NativeSurfaceImage* color = target.color_surfaces[0];
  if (target.color_attachment_mask != 1u || target.is_reflection || target.samples != VK_SAMPLE_COUNT_1_BIT ||
      !color || !color->resource.image || color->format != target.color_formats[0])
    return skip("target");
  const uint32_t bpp = NdD5Bpp(color->format);
  if (!bpp) return skip("format");
  NativeSurfaceImage* depth = target.depth_stencil_attachment_active ? target.depth_surface : nullptr;
  if (depth && (!depth->resource.image || !NdD5IsDepth(depth->format) || depth->width != color->width ||
                depth->height != color->height))
    return skip("depth-target");
  // P1 is recorded after the draw (B's 806): the draw must not write the stencil / depth it samples.
  const NdD5State::Reader& r = s.rd[s.o.sample_k];
  const VkImage holder = r.holder == 2 && nd_r3_chain_ ? nd_r3_chain_->gviews.image
                                                       : s.t805 ? s.t805->resource.image : VK_NULL_HANDLE;
  const NativeFixedFunctionState& f = command.fixed_function_state;
  if (depth && depth->resource.image == holder &&
      (f.depth_write_enable || (f.stencil_enable && (f.stencil_write_mask & 0xFFu))))
    return skip("self-write");
  s.o.target = target;
  s.o.color = color;
  s.o.depth = depth;
  s.o.bpp = bpp;
  s.o.w = color->width;
  s.o.h = color->height;
  s.o.k = s.o.sample_k;
  s.o.holder = r.holder;
  s.o.ps_hash = command.pipeline_state && command.pipeline_state->pixel_shader_resource
                    ? command.pipeline_state->pixel_shader_resource->hash : 0;
  s.o.phase = NdD5State::Oracle::Phase::kSeeded;
  s.o.late = false;
  // nfg_d5_rc.inc: the sample's window and the holder's stencil writer serial at A (N2
  // G's serial when the reader samples D2's G view - holder 2 - not 805's).
  NfgD5RcCapture(command_buffer, s.o.nfg, s.plan_frame,
                 r.holder == 2 && nd_r3_chain_ && nd_r3_chain_->d2.surface
                     ? nd_r3_chain_->d2.surface->aspect_content.stencil.writer_serial
                     : s.t805 ? s.t805->aspect_content.stencil.writer_serial : 0);
  nd_d5_v_ = command_index;
  return true;
}

// Outside any scope, before the sample's real draw (A): the twins seeded from the real colour / depth-stencil
// targets.
void Gta4NativeGraphicsSystem::NdD5Seed(VkCommandBuffer command_buffer) {
  NdD5State& s = *nd_d5_;
  NdD5State::Oracle& o = s.o;
  if (o.phase != NdD5State::Oracle::Phase::kSeeded) return;
  const auto skip = [&](const char* reason) {
    ++s.oracle_skips;
    o.phase = NdD5State::Oracle::Phase::kDone;
    nd_d5_v_ = SIZE_MAX;
    NdLog(fmt::format("nd-d5-oracle-skip f={} reason={}", s.plan_frame, reason));
  };
  const auto& dfn = s.device->functions();
  if (!o.twin.image || o.twin.width != o.w || o.twin.height != o.h || o.twin.format != o.color->format) {
    nd_dr::DestroyImage(s.device, o.twin);
    if (!nd_dr::CreateImage(s.device, o.color->format, VK_IMAGE_ASPECT_COLOR_BIT, o.w, o.h, o.twin))
      return skip("scratch");
  }
  if (o.depth) {
    const VkImageAspectFlags aspect =
        VK_IMAGE_ASPECT_DEPTH_BIT | (NdD5HasStencil(o.depth->format) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0u);
    if (!o.dtwin.image || o.dtwin.width != o.w || o.dtwin.height != o.h || o.dtwin.format != o.depth->format) {
      nd_dr::DestroyImage(s.device, o.dtwin);
      if (!nd_dr::CreateImage(s.device, o.depth->format, aspect, o.w, o.h, o.dtwin)) return skip("depth-scratch");
    }
  }
  o.part = NdLaAlign(VkDeviceSize(o.w) * o.h * o.bpp, 256);
  const VkDeviceSize consume = 4 * o.part;
  const VkDeviceSize need = consume + 64;
  if (o.buffer.buffer && o.buffer.capacity < need) {
    DestroyNativeUploadBuffer(o.buffer);
    o.buffer = NativeUploadBuffer{};
  }
  if (!o.buffer.buffer) {
    if (!CreateNativeUploadBuffer(need, o.buffer, true)) {
      o.buffer = NativeUploadBuffer{};
      return skip("buffer");
    }
    o.coherent = (s.device->memory_types().host_coherent & (1u << o.buffer.memory_type)) != 0;
  }
  // Dead skip: consume the twins before their seed copies.
  nd_dr::ConsumeTexel(dfn, command_buffer, o.twin, o.buffer.buffer, consume);
  if (o.depth) nd_dr::ConsumeTexel(dfn, command_buffer, o.dtwin, o.buffer.buffer, consume + 16);
  const NativeImageLayoutSynchronization cs = ImageLayoutSynchronization(o.color->layout, VK_IMAGE_ASPECT_COLOR_BIT);
  nd_dr::Seed(dfn, command_buffer, o.color->resource.image, o.color->layout, cs.stages, cs.access,
              VK_IMAGE_ASPECT_COLOR_BIT, o.twin);
  if (o.depth) {
    const VkImageAspectFlags aspect = o.dtwin.aspect;
    const NativeImageLayoutSynchronization ds = ImageLayoutSynchronization(o.depth->layout, aspect);
    nd_dr::Seed(dfn, command_buffer, o.depth->resource.image, o.depth->layout, ds.stages, ds.access, aspect, o.dtwin);
  }
}

// Outside any scope, at the first command after the sample's real draw (or at the frame end): B and the readback.
// B (old path): P1 recorded NOW (806 = alias of the stencil the reader sampled: nothing writes 805 / G between, the
// draw itself does not - NdD5AtDraw), then the draw replayed with its old-path descriptors and the stock module into
// the twins. Neg 1: the replay takes the negative variant on the real descriptors.
void Gta4NativeGraphicsSystem::NdD5V(VkCommandBuffer command_buffer) {
  nd_d5_v_ = SIZE_MAX;
  nd_d5_sample_ = nullptr;
  if (!nd_d5_) return;
  NdD5State& s = *nd_d5_;
  NdD5State::Oracle& o = s.o;
  if (o.phase != NdD5State::Oracle::Phase::kSeeded || !o.cmd) return;
  o.phase = NdD5State::Oracle::Phase::kDone;
  // The holder's stencil serial at B (G's for holder 2: D2's rename of 805)
  NfgD5RcAtB(o.nfg, o.holder == 2 && nd_r3_chain_ && nd_r3_chain_->d2.surface
                        ? nd_r3_chain_->d2.surface->aspect_content.stencil.writer_serial
                        : s.t805 ? s.t805->aspect_content.stencil.writer_serial : 0);
  const auto skip = [&](const char* reason) {
    ++s.oracle_skips;
    NdLog(fmt::format("nd-d5-oracle-skip f={} reason={}", s.plan_frame, reason));
  };
  if (o.twin.layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) return skip("no-seed");
  const auto& dfn = s.device->functions();
  NativeCommand& command = const_cast<NativeCommand&>(*o.cmd);
  const bool old_b = s.neg != 1;
  if (old_b) {
    if (!o.alt_ok) return skip("alt-key");
    const auto entry = native_texture_images_.find(s.alias_generation);
    NativeTextureImage* alias = entry != native_texture_images_.end() ? entry->second.get() : nullptr;
    if (!alias) return skip("alias");
    s.paying = true;
    const bool p1 = RecordPackedDepthAlias(command_buffer, *alias);
    s.paying = false;
    if (!p1) return skip("p1");
  }
  NdDrHooks hooks;
  NdDrSuspendHooks(hooks);
  NativeRenderingTarget t = o.target;
  t.color_views[0] = o.twin.view;
  if (o.depth) t.depth_view = o.dtwin.view;
  VkRenderingAttachmentInfo colour{};
  colour.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  colour.imageView = o.twin.view;
  colour.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  colour.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  colour.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingAttachmentInfo depth = colour;
  depth.imageView = o.dtwin.view;
  depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea = {{0, 0}, {t.width, t.height}};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &colour;
  if (o.depth) {
    info.pDepthAttachment = &depth;
    if (o.dtwin.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) info.pStencilAttachment = &depth;
  }
  dfn.vkCmdBeginRendering(command_buffer, &info);
  const uint32_t page = command.descriptor_page;
  const auto tex = command.texture_descriptor_indices;
  const auto smp = command.sampler_descriptor_indices;
  const uint64_t binding_id = command.quest_binding_id;
  if (old_b) {
    command.descriptor_page = o.alt_page;
    command.texture_descriptor_indices = o.alt_tex;
    command.sampler_descriptor_indices = o.alt_smp;
  }
  command.quest_binding_id = ++quest_next_binding_id_;
  o.replay = old_b ? kNdD5ReplayStock : kNdD5ReplayNeg;
  bool recorded = false;
  if (command.type == CommandType::kDrawPrimitive)
    recorded = RecordPrimitive(command_buffer, command, t.width, t.height, t, recording_resources_);
  else if (command.type == CommandType::kDrawPrimitiveUp)
    recorded = RecordPrimitiveUp(command_buffer, command, t.width, t.height, t, recording_resources_);
  else if (command.type == CommandType::kDrawIndexedPrimitive)
    recorded = RecordIndexedPrimitive(command_buffer, command, t.width, t.height, t, recording_resources_);
  o.replay = 0;
  command.descriptor_page = page;
  command.texture_descriptor_indices = tex;
  command.sampler_descriptor_indices = smp;
  command.quest_binding_id = binding_id;
  dfn.vkCmdEndRendering(command_buffer);
  NdDrRestoreHooks(hooks);
  if (!recorded) return skip("replay-failed");
  // Readback: A (the real target after the real draw) and B (the twin), left then right.
  NativeSurfaceImage& real = *o.color;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(real.layout, VK_IMAGE_ASPECT_COLOR_BIT);
  NdLaBarrier(dfn, command_buffer, real.resource.image, VK_IMAGE_ASPECT_COLOR_BIT, real.layout,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sync.stages, sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_READ_BIT);
  NdLaBarrier(dfn, command_buffer, o.twin.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  o.eyes = 0;
  for (uint32_t eye = 0; eye < 2; ++eye) {
    const VkImage images[2] = {real.resource.image, o.twin.image};
    bool ok = true;
    for (uint32_t side = 0; side < 2 && ok; ++side) {
      VkImage image = images[side];
      uint32_t layer = 0;
#if REX_PLATFORM_ANDROID
      if (eye == 1) image = quest_stereo::RightEye(images[side], &layer);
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
      copy.imageExtent = {o.w, o.h, 1};
      dfn.vkCmdCopyImageToBuffer(command_buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, o.buffer.buffer, 1,
                                 &copy);
    }
    if (ok) o.eyes |= 1u << eye;
  }
  NdLaBarrier(dfn, command_buffer, real.resource.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              real.layout, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, sync.stages, sync.access);
  o.twin.layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  VkMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0,
                           nullptr, 0, nullptr);
  if (!o.eyes) return skip("no-eyes");
  o.pending = true;
  o.slot = active_frame_slot_;
  o.latch = s.latch;
  o.rb_frame = s.plan_frame;
  o.rb_late = o.late;
  o.neg = s.neg;
  ++s.oracle_samples;
}

void Gta4NativeGraphicsSystem::NdD5EndFrame(VkCommandBuffer command_buffer) {
  if (!nd_d5_) return;
  NdD5State& s = *nd_d5_;
  if (s.o.phase == NdD5State::Oracle::Phase::kSeeded) {  // (V not reached: logged late=1)
    s.o.late = true;
    NdD5V(command_buffer);
  }
  nd_d5_v_ = SIZE_MAX;
  nd_d5_sample_ = nullptr;
  s.o.phase = NdD5State::Oracle::Phase::kIdle;
  s.record_skip = false;
}

// ---------------------------------------------------------------- X6 --
bool Gta4NativeGraphicsSystem::NdD5X6Record(VkCommandBuffer command_buffer) {
  NdD5State& s = *nd_d5_;
  const auto refuse = [&](const char* why) {
    NdLog(fmt::format("nd-d5 x6 refused: {} (D5 stays warm)", why));
    s.x6 = kNdD5X6Fail;
    return false;
  };
#if !ND_D5_HAVE_X6
  return refuse("nd_d5_x6_comp_spv.h missing (run quest/tools/nd/build_d5_shader.sh)");
#else
  if (!::quest_nd::kNdD5X6SpvValid) return refuse("nd_d5_x6_comp_spv.h placeholder");
  if (!s.device) return refuse("device");
  const auto& dfn = s.device->functions();
  const VkDevice device = s.device->device();
  if (!s.pipeline) {
    std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
    bindings[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    bindings[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo set_info{};
    set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    set_info.bindingCount = uint32_t(bindings.size());
    set_info.pBindings = bindings.data();
    if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &s.set_layout) != VK_SUCCESS)
      return refuse("set layout");
    const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1},
                                           {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
    VkDescriptorPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.maxSets = 1;
    pool_info.poolSizeCount = 2;
    pool_info.pPoolSizes = sizes;
    if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &s.pool) != VK_SUCCESS) return refuse("pool");
    VkDescriptorSetAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocate.descriptorPool = s.pool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &s.set_layout;
    if (dfn.vkAllocateDescriptorSets(device, &allocate, &s.set) != VK_SUCCESS) return refuse("set");
    VkPipelineLayoutCreateInfo layout_info{};
    layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layout_info.setLayoutCount = 1;
    layout_info.pSetLayouts = &s.set_layout;
    if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &s.pipeline_layout) != VK_SUCCESS)
      return refuse("pipeline layout");
    VkSamplerCreateInfo sampler_info{};
    sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_NEAREST;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW =
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.maxLod = 0.0f;
    if (dfn.vkCreateSampler(device, &sampler_info, nullptr, &s.sampler) != VK_SUCCESS) return refuse("sampler");
    if (!nd_dr::CreateImage(s.device, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, 256, 1, s.lut))
      return refuse("lut image");
    if (!CreateNativeUploadBuffer(1u << 16, s.x6_buffer, true)) {
      s.x6_buffer = NativeUploadBuffer{};
      return refuse("buffer");
    }
    s.x6_coherent = (s.device->memory_types().host_coherent & (1u << s.x6_buffer.memory_type)) != 0;
    const VkShaderModule module =
        ui::vulkan::util::CreateShaderModule(s.device, ::quest_nd::kNdD5X6Spv, sizeof(::quest_nd::kNdD5X6Spv));
    if (!module) return refuse("module");
    VkComputePipelineCreateInfo pipeline_info{};
    pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pipeline_info.stage.module = module;
    pipeline_info.stage.pName = "main";
    pipeline_info.layout = s.pipeline_layout;
    const VkResult result = QuestNdCreateCompute(dfn.vkCreateComputePipelines, device, &pipeline_info, &s.pipeline);
    dfn.vkDestroyShaderModule(device, module, nullptr);
    if (result != VK_SUCCESS) {
      s.pipeline = VK_NULL_HANDLE;
      return refuse("pipeline");
    }
    VkDescriptorImageInfo image{s.sampler, s.lut.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorBufferInfo buffer{s.x6_buffer.buffer, 1024, 2048};
    std::array<VkWriteDescriptorSet, 2> writes{};
    for (auto& wr : writes) {
      wr.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      wr.dstSet = s.set;
      wr.descriptorCount = 1;
    }
    writes[0].dstBinding = 0;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[0].pImageInfo = &image;
    writes[1].dstBinding = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[1].pBufferInfo = &buffer;
    dfn.vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
  }
  // The LUT bytes (s, s, s, s) through the host buffer, the image to SHADER_READ_ONLY, the dispatch, host read.
  for (uint32_t b = 0; b < 256; ++b) std::memset(s.x6_buffer.mapping + b * 4, int(b), 4);
  std::memset(s.x6_buffer.mapping + 1024, 0xFF, 2048);
  if (!s.x6_coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = s.x6_buffer.memory;
    range.size = VK_WHOLE_SIZE;
    dfn.vkFlushMappedMemoryRanges(device, 1, &range);
  }
  NdLaBarrier(dfn, command_buffer, s.lut.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
              VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {256, 1, 1};
  dfn.vkCmdCopyBufferToImage(command_buffer, s.x6_buffer.buffer, s.lut.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                             &copy);
  NdLaBarrier(dfn, command_buffer, s.lut.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  s.lut.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  VkMemoryBarrier host_write{};
  host_write.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host_write.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
  host_write.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                           &host_write, 0, nullptr, 0, nullptr);
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeline);
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeline_layout, 0, 1, &s.set, 0,
                              nullptr);
  dfn.vkCmdDispatch(command_buffer, 4, 1, 1);
  VkMemoryBarrier host_read{};
  host_read.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host_read.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  host_read.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                           &host_read, 0, nullptr, 0, nullptr);
  // (the renderer's draw state is untouched: a compute bind point)
  s.x6 = kNdD5X6Pending;
  s.x6_slot = active_frame_slot_;
  s.x6_latch = s.latch;
  NdLog("nd-d5 x6 dispatched (256 bytes, NEAREST textureLod + texelFetch)");
  return true;
#endif
}

// ---------------------------------------------------------------- slot completion --
void Gta4NativeGraphicsSystem::NdD5OnSlotCompleted(uint32_t slot) {
  if (!nd_d5_) return;
  NdD5State& s = *nd_d5_;
  const auto invalidate = [&](NativeUploadBuffer& b, bool coherent) {
    if (coherent || !s.device) return;
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = b.memory;
    range.size = VK_WHOLE_SIZE;
    s.device->functions().vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
  };
  if (s.x6 == kNdD5X6Pending && slot == s.x6_slot && s.latch != s.x6_latch && s.x6_buffer.mapping) {
    invalidate(s.x6_buffer, s.x6_coherent);
    const uint32_t* v = reinterpret_cast<const uint32_t*>(s.x6_buffer.mapping + 1024);
    const quest_nd_d5::NdD5X6Result r = quest_nd_d5::NdD5X6Judge(v, v + 256);
    const quest_nd_d5::NdD5X6Result control = quest_nd_d5::NdD5X6Judge(v, v + 256, true);
    s.x6 = r.pass ? kNdD5X6Pass : kNdD5X6Fail;
    s.kind = r.pass ? r.kind : 0;
    NdLog(fmt::format("nd-d5 x6 verdict={} kind={} mism_exact={} mism_mul={} fetch_vs_sample={} first={}:{:08X} "
                      "hw[1]={:08X} hw[128]={:08X} hw[255]={:08X} control={}",
                      r.pass ? "PASS" : "FAIL", r.pass ? int32_t(r.kind) : -1, r.mismatches[0], r.mismatches[1],
                      r.fetch_vs_sample, r.first_byte, r.first_hw, v[1], v[128], v[255],
                      control.pass ? "CONTROL_BLIND" : "CONTROL_OK"));
  }
  NdD5State::Oracle& o = s.o;
  if (o.pending && slot == o.slot && s.latch != o.latch && o.buffer.mapping) {
    o.pending = false;
    invalidate(o.buffer, o.coherent);
    const bool control = o.neg != 0;
    for (uint32_t e = 0; e < 2; ++e) {
      if (!(o.eyes & (1u << e))) continue;
      const uint8_t* a = o.buffer.mapping + (e * 2 + 0) * o.part;
      const uint8_t* b = o.buffer.mapping + (e * 2 + 1) * o.part;
      const quest_nd_d5::NdD5OutDiff d = quest_nd_d5::NdD5CompareOutput(a, b, o.w, o.h, o.bpp);
      NdLog(fmt::format("nd-d5-oracle f={} k={} ps={:016X} holder={} eye={} px={} diff={} first={} bbox={} late={} "
                        "neg={} verdict={}",
                        o.rb_frame, o.k, o.ps_hash, o.holder == 2 ? "G" : "805", e ? "R" : "L", d.px, d.diff,
                        d.first < 0 ? std::string("-") : fmt::format("{},{}", d.first % o.w, d.first / o.w),
                        d.diff ? fmt::format("{},{},{},{}", d.x0, d.y0, d.x1 + 1, d.y1 + 1) : std::string("-"),
                        o.rb_late ? 1 : 0, o.neg,
                        quest_nd_d5::NdD5Verdict(d.diff, control)));
      // nfg_d5_rc.inc: the root-cause line, the FAIL dump, the control accounting.
      NfgD5RcNote(o.nfg, e, d.px, d.diff, d.first, d.x0, d.y0, d.x1 + 1, d.y1 + 1, o.neg, o.rb_late, o.ps_hash, a, b,
                  o.w, o.h, o.bpp);
    }
  }
}

void Gta4NativeGraphicsSystem::NdD5Release() {
  if (NdR3DebtOpen(kNdR3DebtC)) g_nd_r3_debts.open &= ~(1u << kNdR3DebtC);
  nd_d5_sample_ = nullptr;
  nd_d5_v_ = SIZE_MAX;
  if (!nd_d5_) return;
  NdD5State& s = *nd_d5_;
  if (s.device) {
    const auto& dfn = s.device->functions();
    const VkDevice d = s.device->device();
    if (s.pipeline) dfn.vkDestroyPipeline(d, s.pipeline, nullptr);
    if (s.pipeline_layout) dfn.vkDestroyPipelineLayout(d, s.pipeline_layout, nullptr);
    if (s.pool) dfn.vkDestroyDescriptorPool(d, s.pool, nullptr);
    if (s.set_layout) dfn.vkDestroyDescriptorSetLayout(d, s.set_layout, nullptr);
    if (s.sampler) dfn.vkDestroySampler(d, s.sampler, nullptr);
    nd_dr::DestroyImage(s.device, s.lut);
    nd_dr::DestroyImage(s.device, s.decoy);
    nd_dr::DestroyImage(s.device, s.o.twin);
    nd_dr::DestroyImage(s.device, s.o.dtwin);
  }
  if (s.x6_buffer.buffer) DestroyNativeUploadBuffer(s.x6_buffer);
  if (s.o.buffer.buffer) DestroyNativeUploadBuffer(s.o.buffer);
  nd_d5_.reset();
  nd_d5_walk_ = nd_d5_draws_ = nd_d5_alias_ = false;
}
