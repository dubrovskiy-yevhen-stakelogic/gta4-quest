// R1 light capture. Part of quest/deferred (see nd_common.inc); included by graphics_system.cpp right
// before nd_validate.inc.
//
// gta4_quest_nd_light (hot reload, default 0): every recorded frame captures each
// light-role draw (LightPassRole kGlobalContribution = sun, kLocalStencilSetup =
// mark, kLocalContribution = local light, kAmbientVolume = ambient volume) into a
// per-frame ::quest_nd::NdFrameSlot (two, by active_frame_slot_ & 1) that the O-V
// validator (nd_validate.inc) reads through NdLightFrameSlot(). Nothing drawn or
// recorded changes. Values 2..4 are reserved for R2 / R5 and act as 1.
//
// Capture points (spec D5):
//  * producer (title thread, ValidateAndCopyCommand, light roles, cvar on):
//    NdLightCaptureProducer copies the 128-byte guest record at
//    lighting.record_address (contributions, ambient volumes) and, once per
//    producer frame (diagnostic_producer_epoch_), the guest light list
//    (0x82A99784 pointer / 0x82CF2604 count, stride 128; secondary 0x82A9978C /
//    0x82CF2618, counts only) into NativeCommand::quest_nd_light;
//  * recorder: NdLightObserveCommand (every command, loop top: counts, title
//    order seq, orphans, block breaks), NdLightCaptureBind (BindCommonDrawState
//    right after the push constants are known: bank addresses and register
//    copies, textures as sampled with the title's own VkSampler, fixed state,
//    target, viewport; a pending record), NdLightAfterDraws (nd_after_draw:
//    commit the pending record when the draw was recorded).
// Light draws never take the lean path (lean_builder.inc rejects them by role):
// draws with a supported light pixel shader but a role outside the four light
// roles are counted as orphans (must be 0).
//
// Light blocks (NdBlock): a run of sun / mark / light draws into one HDR target.
// A block starts at the frame's first such draw, at a sun / light draw whose HDR
// (colour attachment 0) differs from the block's, at a mark whose DEPTH differs
// from the block's (marks are depth / stencil draws: their colour attachment
// is a reuse borrow or absent; spec amendment A3), and after any other draw that
// is not a deferred_lighting_* draw into the block's HDR / depth (those are
// counted as role_mismatch and keep the block; amendment B4). Ambient volumes
// belong to no block.
//
// Logs (logcat GTA4ND), every 5 s while the cvar is on and once when it goes to 0:
//   nd-light capture frames=<n> f=<last frame> blocks=<avg> eye_blocks=<avg>
//     sun=<cmds>/<rec> mark=<cmds>/<rec> light=<cmds>/<bound>/<rec> amb=<cmds>/<rec>
//     rejected=<n> uncommitted=<n> merged=<n> orphans=<n> overflow=<n>
//     fam=ps0:<n>,ps4:<n>,ps5:<n>,ps6:<n>,ps9:<n>,ps14:<n>,unk:<n> vs=vs3:<n>,vs6:<n>,unk:<n>
//     unsupported=<n> view_mismatch=<n> sampler_mismatch=<n> no_producer=<n> seq_gaps=<n>
//     cpu_us=<avg>/<max>  [appended: bind_rejected=<cmds - binds> rebinds=<n>
//     role_mismatch=<n> unobserved=<n> producer_us=<avg>/<max> producer_calls=<n>]
//   nd-light guest frames=<frames with a list> list=<avg count> deferred=<avg> filler=<avg>
//     ambient=<avg> other=<avg> light=<n> in_list=<n> not_in_list=<n> stale=<n>
//     unique_records=<avg> per_record=1:<n>,2:<n>,3+:<n> paired=<n> unpaired=<n>
//     pos=<exact>/<close>/<bad> rad=<exact>/<close>/<bad>
//     [appended: unreadable=<frames whose list was not readable> secondary=<avg count>]
//   nd-light blend fam=<f> vs=<kind> enable=<0/1> color=<src>,<dst>,<op> alpha=<src>,<dst>,<op>
//     mask=<RGBA hex> cmode=<R><G><B><A> stencil=<en>,<func>,<ref>,<mask> depth=<en>,<func>
//     cull=<c> alpha_test=<0/1> a2c=<0/1>  [appended: kind=<sun|light|mark|amb>
//     ccw=<two_sided>,<func>,<ref>,<mask> write=<depth write> alpha_func=<f>]
//     (once per distinct combination)
//   nd-light unknown kind=<ps|vs> hash=<16 hex> file=<short name> role=<r> selector=<s> count=<n>
//     (once per unknown hash, in the first 5 s log after it was seen)
// R1 (D11..D16), appended fields:
//   capture line: fam= gains ,ps1:<n>,ps2:<n>,ps3:<n> after unk (D5: the global families are
//     no longer unk); desc=<indexed-paged|indexed-stable|cached> view_null=<n> page_view_mismatch=<n>
//     sampler_checked=<n> sampler_unchecked=<n> tex_cache=<hits>/<misses>
//     cpu_split_us=<observe>/<bind>/<after>/<frame> (per frame; sum = cpu_us avg)
//     view_mismatch now counts only a non-null prepared view != the bind-time view (D13);
//     view_null: command.quest_sampled_views[s] null (paged reuse without the view copy,
//     GS:22044-22048); page_view_mismatch (paged mode): the page's image slot holds none of the
//     bind-time view. sampler_mismatch: stable mode compares the stable slot index, paged mode
//     the page's sampler slot (D12); sampler_unchecked: cached backend / slot out of range.
//   guest line: g2_frames=<n> g2_lights=<recorded lights in them> g2_excluded=<frames>/<no_producer>
//     enable=<frames>:<no_producer>/<cmds> (D14). in_list / not_in_list / stale / pos / rad /
//     light / unique_records / per_record count only frames whose every light-role command
//     had a producer (no_producer == 0): G2 is in_list + not_in_list == g2_lights. The first
//     frame after an off -> on edge is reported in enable= (whatever it had).
//   nd-light scope frames=<n> draws=<n> hashes=<role>:<ps 16 hex>/<vs 16 hex>:<count>,...
//     (D16, every 5 s): draws of the light scope (lighting.role != kNone) whose role is
//     not sun / mark / light / ambient (shaft, corona, depth copy, ...), plus every global
//     role (2 kGlobalContribution, 1 kGlobalParameterUpload, 10 kGlobalStencil), per
//     window, by (role, PS, VS); most frequent first, at most 24 (then +<n more>).
//   nd-light scope-new role=<r> stage=<s> ps=<16 hex> vs=<16 hex> file=<ps short name>
//     vsfile=<vs short name> count=<n>  (once per new (role, PS, VS), at most 256)
// cvar counts: "cmds" are commands seen by NdLightObserveCommand, "bound" the
// first bind of a command, "rec" commits (recorded draws). bind_rejected are
// light-role draws that never reached the capture point (binding / lineage
// rejects); rejected were bound but not recorded.
// cpu_us: recorder time inside the NdLight* hooks per frame; producer_us: title
// thread time per producer call. Measurements with gta4_quest_nd_light != 0 are
// not performance numbers.

REXCVAR_DEFINE_UINT32(gta4_quest_nd_light, 0, "GTA IV/Graphics/Native Renderer",
                      "R1: capture every light-role draw (sun, marks, local lights, ambient "
                      "volumes) of every recorded frame for the O-V validator; logcat GTA4ND "
                      "'nd-light'. 0 = off, 1 = on (2..4 reserved for R2 / R5, act as 1)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {

// Guest light lists (LightsToScreen inputs; point 4).
constexpr uint32_t kNdGuestListPointer = 0x82A99784u;
constexpr uint32_t kNdGuestListCount = 0x82CF2604u;
constexpr uint32_t kNdGuestSecondaryPointer = 0x82A9978Cu;
constexpr uint32_t kNdGuestSecondaryCount = 0x82CF2618u;
constexpr uint32_t kNdGuestRecordBytes = 128;
constexpr uint32_t kNdMaxBlocks = 64;
constexpr uint64_t kNdLightLogPeriodNs = 5'000'000'000ull;

// Producer timing (title thread writes, recorder reads for the 5 s log).
std::atomic<uint64_t> g_nd_producer_ns{0};
std::atomic<uint64_t> g_nd_producer_calls{0};
std::atomic<uint64_t> g_nd_producer_max_ns{0};

// R1b D11: the hooks read the clock twice per call (~12 reads per light: observe / bind /
// after of the light and of its mark). On arm64 the generic timer is read directly (the
// counter CLOCK_MONOTONIC's vDSO reads too, 19.2 MHz on the XR2: the same resolution)
// without the vDSO call, its sequence lock and its conversion per read; ns =
// ticks * (2^32 * 1e9 / CNTFRQ) >> 32 (128-bit product). Elsewhere, or with a zero CNTFRQ,
// steady_clock as before.
#if defined(__aarch64__)
uint64_t NdTickMulInit() {
  uint64_t frequency = 0;
  asm volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
  return frequency ? uint64_t(((unsigned __int128)1000000000u << 32) / frequency) : 0;
}
const uint64_t g_nd_tick_mul = NdTickMulInit();
#endif
uint64_t NdNowNs() {
#if defined(__aarch64__)
  if (g_nd_tick_mul) [[likely]] {
    uint64_t ticks;
    asm volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(ticks) : : "memory");
    return uint64_t(((unsigned __int128)ticks * g_nd_tick_mul) >> 32);
  }
#endif
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}

uint32_t NdLoadBe32(const uint8_t* bytes) {
  uint32_t word;
  std::memcpy(&word, bytes, sizeof(word));
  return __builtin_bswap32(word);
}
float NdLoadBeF32(const uint8_t* bytes) { return std::bit_cast<float>(NdLoadBe32(bytes)); }

// The whole range [address, address + size) lies in one guest heap whose pages
// are readable (the title may release / protect pages; never fault on them).
bool NdGuestReadable(rex::memory::Memory* memory, uint32_t address, uint32_t size) {
  if (!memory || !size || uint64_t(address) + size > 0x100000000ull) return false;
  rex::memory::BaseHeap* heap = memory->LookupHeap(address);
  if (!heap || memory->LookupHeap(address + (size - 1)) != heap) return false;
  return (uint32_t(heap->QueryRangeAccess(address, address + (size - 1))) &
          uint32_t(rex::memory::PageAccess::kReadOnly)) != 0;
}

// A 128-byte primary record (big-endian guest bytes) -> host order.
void NdDecodeGuestRecord(const uint8_t* raw, uint32_t address, ::quest_nd::NdGuestLightRecord& r) {
  r.address = address;
  std::memcpy(r.raw, raw, kNdGuestRecordBytes);
  for (uint32_t i = 0; i < 3; ++i) {
    r.direction[i] = NdLoadBeF32(raw + 0 + 4 * i);
    r.tangent[i] = NdLoadBeF32(raw + 16 + 4 * i);
    r.position[i] = NdLoadBeF32(raw + 32 + 4 * i);
    r.colour[i] = NdLoadBeF32(raw + 48 + 4 * i);
  }
  r.type = NdLoadBe32(raw + 68);
  r.flags = NdLoadBe32(raw + 72);
  r.index = NdLoadBe32(raw + 76);
  r.object = NdLoadBe32(raw + 80);
  r.radius = NdLoadBeF32(raw + 84);
  r.params[0] = NdLoadBeF32(raw + 88);
  r.params[1] = NdLoadBeF32(raw + 92);
  r.texture = NdLoadBe32(raw + 96);
  r.shadow_index = NdLoadBe32(raw + 100);
  r.extents[0] = NdLoadBeF32(raw + 112);
  r.extents[1] = NdLoadBeF32(raw + 116);
}

// kNdKind* of a light role; 0 for every other role.
uint8_t NdRecordKindOfRole(LightPassRole role) {
  switch (role) {
    case LightPassRole::kGlobalContribution: return ::quest_nd::kNdKindSun;
    case LightPassRole::kLocalStencilSetup: return ::quest_nd::kNdKindMark;
    case LightPassRole::kLocalContribution: return ::quest_nd::kNdKindLight;
    case LightPassRole::kAmbientVolume: return ::quest_nd::kNdKindAmb;
    default: return 0;
  }
}
const char* NdRecordKindName(uint8_t kind) {
  switch (kind) {
    case ::quest_nd::kNdKindSun: return "sun";
    case ::quest_nd::kNdKindLight: return "light";
    case ::quest_nd::kNdKindMark: return "mark";
    case ::quest_nd::kNdKindAmb: return "amb";
    default: return "-";
  }
}

// D12: the descriptor mode the capture's texture checks ran under.
const char* NdDescriptorModeName(NativeDescriptorBackend backend, bool paging) {
  if (backend != NativeDescriptorBackend::kIndexed) return "cached";
  return paging ? "indexed-paged" : "indexed-stable";
}

// D16: roles whose draws the scope log lists even though they are light roles
// (globals) or captured ones (kGlobalContribution = the sun).
bool NdIsGlobalRole(LightPassRole role) {
  return role == LightPassRole::kGlobalParameterUpload ||
         role == LightPassRole::kGlobalContribution || role == LightPassRole::kGlobalStencil;
}

// Guest value against the constant the draw read: 0 equal bits, 1 relative
// difference <= 1e-5, 2 otherwise.
uint32_t NdCompareGuest(float bound, float guest) {
  if (std::bit_cast<uint32_t>(bound) == std::bit_cast<uint32_t>(guest)) return 0;
  if (!std::isfinite(bound) || !std::isfinite(guest)) return 2;
  const float scale = std::max(std::fabs(bound), std::fabs(guest));
  return std::fabs(bound - guest) <= 1e-5f * scale ? 1 : 2;
}

void NdAddCounters(::quest_nd::NdCaptureCounters& sum, const ::quest_nd::NdCaptureCounters& c) {
  sum.cmd_sun += c.cmd_sun;
  sum.cmd_mark += c.cmd_mark;
  sum.cmd_light += c.cmd_light;
  sum.cmd_amb += c.cmd_amb;
  sum.bound += c.bound;
  sum.recorded += c.recorded;
  sum.rejected += c.rejected;
  sum.uncommitted += c.uncommitted;
  sum.orphans += c.orphans;
  sum.merged += c.merged;
  sum.overflow += c.overflow;
  sum.no_producer += c.no_producer;
  sum.seq_gaps += c.seq_gaps;
  sum.paired += c.paired;
  sum.unpaired += c.unpaired;
  sum.in_list += c.in_list;
  sum.not_in_list += c.not_in_list;
  sum.stale += c.stale;
  sum.pos_exact += c.pos_exact;
  sum.pos_close += c.pos_close;
  sum.pos_bad += c.pos_bad;
  sum.rad_exact += c.rad_exact;
  sum.rad_close += c.rad_close;
  sum.rad_bad += c.rad_bad;
  sum.view_mismatch += c.view_mismatch;
  sum.sampler_mismatch += c.sampler_mismatch;
  sum.cpu_ns += c.cpu_ns;
  for (uint32_t i = 0; i < 4; ++i) {
    sum.bound_kind[i] += c.bound_kind[i];
    sum.rec_kind[i] += c.rec_kind[i];
  }
  sum.rebinds += c.rebinds;
  sum.role_mismatch += c.role_mismatch;
  sum.unobserved += c.unobserved;
}

}  // namespace

// ---------------------------------------------------------------- state --
struct Gta4NativeGraphicsSystem::NdLightState {
  uint32_t frame = 0;  // capture frames since nd_light_ was created
  std::array<::quest_nd::NdFrameSlot, 2> slots{};
  ::quest_nd::NdFrameSlot* cur = nullptr;  // the slot of the frame being recorded

  // --- per frame (NdLightLatch resets) ---
  uint32_t seq_next = 0;                 // title-order index of the next light-role draw
  size_t observed_command = SIZE_MAX;    // last light-role command NdLightObserveCommand saw
  uint32_t observed_seq = 0;             // its seq
  bool have_producer = false;            // last_producer_* hold the previous light-role command's
  uint32_t last_producer_frame = 0, last_producer_seq = 0;
  int32_t open_block = -1;               // index into cur->blocks, -1 none
  bool block_break = true;               // the next sun / mark / light draw starts a new block
  uint64_t block_mark_occurrence = 0;    // the open block's last recorded mark (pairing)
  uint64_t la_mark_occurrence = 0;       // The last mark nd_la.inc dropped (pairing)

  // --- the pending record (bind -> after draw) ---
  bool pending = false;
  uint8_t pending_kind = 0;
  size_t pending_command = SIZE_MAX;
  ::quest_nd::NdDrawCapture pd{};
  ::quest_nd::NdGuestLightRecord pguest{};
  std::array<float, 256> sun_vs{}, sun_ps{};  // suns: VS / PS c0..c63
  // R1b D11: a local light's pending record is built in place, at the back of cur->lights
  // (capacity kNdMaxLights is reserved: no reallocation), instead of pd / pguest: that saved
  // zeroing pd, value-initializing the vector element and copying ~2.6 KB into it at the
  // commit. Popped when the record is dropped (uncommitted) or the draw was not recorded.
  bool pending_inplace = false;

  // --- D14: enable edges ---
  bool enabled = false;      // the cvar was on at the previous latch
  uint32_t enable_frame = 0;  // capture frame # of the latest off -> on edge

  // --- D11: per-frame texture cache (NdLightCaptureTextures). GetOrCreateSampler
  // (~0.3-0.4 us: format / sampler hash maps, XXH3, policy strings) was called for
  // every used stage of every light (~8 x 76 per frame); a frame samples a handful
  // of (image, fetch) pairs. Cleared by NdLightLatch: the VkSampler / slot are
  // taken at the fill, the image is still looked up by generation per stage (an
  // image may be evicted / recreated between frames).
  struct TexCacheEntry {
    const NativeTextureImage* image = nullptr;
    const void* source = nullptr;      // image->source (an image recreated at the same address)
    uint32_t fetch[6] = {};
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t mip_levels = 0;
    uint64_t sampler = 0;              // VkSampler identity, 0 = GetOrCreateSampler failed
    uint32_t stable_slot = UINT32_MAX;  // sampler->descriptor_slot.index
    NativeSamplerKey effective{};
  };
  static constexpr uint32_t kTexCacheSize = 48;
  std::array<TexCacheEntry, kTexCacheSize> tex_cache{};
  uint32_t tex_cache_size = 0;
  // R1b D11: the entry stage s matched last (lights bind the same G-buffer image / fetch per
  // stage, light after light): checked before the linear scan. Any index < tex_cache_size
  // is valid (the match test is the same), so the latch need not reset it.
  std::array<uint8_t, 16> tex_hint{};
  // --- D11: the last blend-log key words (marks and lights alternate) ---
  static constexpr uint32_t kBlendRecent = 4;
  std::array<std::array<uint64_t, 4>, kBlendRecent> blend_recent{};
  uint32_t blend_recent_count = 0, blend_recent_next = 0;

  // --- D16: the light scope's non-light-role draws and globals, by (role, PS, VS) ---
  struct ScopeHash {
    uint32_t role = 0, stage = 0;
    uint64_t ps = 0, vs = 0;
    uint64_t total = 0, window = 0;
    std::string ps_file, vs_file;
    bool logged = false;
  };
  static constexpr size_t kScopeCap = 256;
  std::unordered_map<uint64_t, ScopeHash> scope;

  // --- classification memo (role mismatch): shader -> filename is deferred_lighting_* ---
  std::unordered_map<const NativeShader*, bool> lighting_shader;
  // VS kind by file name for hashes NdVsKindOf does not know (vs0 only).
  std::unordered_map<const NativeShader*, uint8_t> vs_name_kind;

  // --- logs ---
  std::unordered_set<uint64_t> blend_logged;
  struct Unknown {
    bool vertex = false;
    uint64_t hash = 0;
    std::string file;
    uint32_t role = 0, selector = 0;
    uint64_t count = 0;
    bool logged = false;
  };
  std::unordered_map<uint64_t, Unknown> unknown;
  std::vector<uint32_t> record_scratch;  // per-frame record addresses (unique_records)
  struct Aggregate {
    uint32_t frames = 0, last_frame = 0;
    uint64_t blocks = 0, eye_blocks = 0;
    ::quest_nd::NdCaptureCounters sum{};
    uint64_t cpu_max_ns = 0;
    std::array<uint64_t, 16> fam{};      // committed suns + lights by family
    uint64_t vs3 = 0, vs6 = 0, vs_other = 0;
    uint64_t unsupported = 0;
    uint64_t guest_frames = 0, guest_unreadable = 0;
    uint64_t list = 0, deferred = 0, filler = 0, ambient = 0, other = 0, secondary = 0;
    uint64_t guest_light = 0, unique_records = 0;
    std::array<uint64_t, 3> per_record{};
    // D12 / D13 (texture checks, every frame), D11 split and cache.
    uint64_t view_null = 0, page_view_mismatch = 0, sampler_checked = 0, sampler_unchecked = 0;
    uint64_t tex_hits = 0, tex_misses = 0;
    uint64_t ns_observe = 0, ns_bind = 0, ns_after = 0, ns_frame = 0;
    // D14: G2 frames (every light-role command had a producer) and the enable frame.
    uint64_t g2_frames = 0, g2_lights = 0, g2_excluded = 0, g2_excluded_no_producer = 0;
    uint64_t enable_frames = 0, enable_no_producer = 0, enable_cmds = 0;
    // D16: draws noted in the light scope.
    uint64_t scope_draws = 0;
    // R2 (nd_la.inc): marks not recorded (L-a) and contributions drawn without them.
    uint64_t mark_dropped = 0, la_lights = 0;
  };
  Aggregate agg{};
  uint64_t last_log_ns = 0;
  uint64_t producer_ns_seen = 0, producer_calls_seen = 0;
};

namespace {
// R1b D11: drops the pending record (the caller counts it): an in-place light record is
// popped from the back of slot.lights, where NdLightCaptureBind built it.
template <typename State>
void NdLightDropPending(State& s, ::quest_nd::NdFrameSlot& slot) {
  if (s.pending_inplace && !slot.lights.empty()) slot.lights.pop_back();
  s.pending_inplace = false;
  s.pending = false;
}
// R1b D11: a mark resets only the fields before tex[] (NdMarkRecord and the blend log read
// no texture / register copy of a mark; marks copy no registers): ~0.6 of the 2.3 KB.
const ::quest_nd::NdDrawCapture kNdEmptyCapture{};
// R2 (nd_la.inc): NdDrawCapture::flags bit of a contribution drawn without its mark
// (nd_types.h is not changed; bit 16 is free there).
constexpr uint32_t kNdRecLa = 1u << 16;
}  // namespace

const ::quest_nd::NdFrameSlot* Gta4NativeGraphicsSystem::NdLightFrameSlot() const {
  return nd_light_frame_ && nd_light_ ? nd_light_->cur : nullptr;
}

// R2 (nd_la.inc NdLaDropMark): a mark that is not recorded. It is not a bind (not in
// bind_rejected); its occurrence pairs the contribution (G2) as a recorded mark's would.
void Gta4NativeGraphicsSystem::NdLightMarkDropped(const NativeCommand& mark, size_t command_index) {
  (void)command_index;
  if (!nd_light_frame_ || !nd_light_) return;
  NdLightState& s = *nd_light_;
  ++s.agg.mark_dropped;
  s.la_mark_occurrence = mark.lighting.occurrence_id;
}

// ---------------------------------------------------------------- frame --
// NdLatch (RecordNativeFrame, before any scope), before NdOvLatch.
void Gta4NativeGraphicsSystem::NdLightLatch() {
  nd_light_frame_ = false;
  const uint32_t value = REXCVAR_GET(gta4_quest_nd_light);
  if (!value) {
    // Turned off: the last partial period's logs.
    if (nd_light_ && nd_light_->agg.frames) NdLightLog(true);
    if (nd_light_) nd_light_->enabled = false;
    return;
  }
  const uint64_t start = NdNowNs();
  if (!nd_light_) {
    nd_light_ = std::make_shared<NdLightState>();
    for (::quest_nd::NdFrameSlot& slot : nd_light_->slots) {
      slot.suns.reserve(::quest_nd::kNdMaxSuns);
      slot.lights.reserve(::quest_nd::kNdMaxLights);
      slot.ambient.reserve(::quest_nd::kNdMaxAmb);
      slot.marks.reserve(::quest_nd::kNdMaxMarks);
      slot.blocks.reserve(kNdMaxBlocks);
    }
    nd_light_->record_scratch.reserve(::quest_nd::kNdMaxLights);
    nd_light_->last_log_ns = start;
    nd_light_->producer_ns_seen = g_nd_producer_ns.load(std::memory_order_relaxed);
    nd_light_->producer_calls_seen = g_nd_producer_calls.load(std::memory_order_relaxed);
    NdLog(fmt::format("nd-light capture on (value {})", value));
  }
  NdLightState& s = *nd_light_;
  ++s.frame;
  if (!s.enabled) {
    // Off -> on edge (D14): commands produced before the title thread saw the
    // cvar carry no NdProducerLight; this frame is reported apart from G2.
    s.enabled = true;
    s.enable_frame = s.frame;
    if (s.frame > 1) NdLog(fmt::format("nd-light capture on (value {}) f={}", value, s.frame));
  }
  s.tex_cache_size = 0;  // D11: per-frame texture cache
  s.blend_recent_count = 0;  // D11: blend-log recent combinations
  const uint32_t slot_index = active_frame_slot_ & 1u;
  ::quest_nd::NdFrameSlot& slot = s.slots[slot_index];
  slot.frame = s.frame;
  slot.submitted = diagnostic_submitted_frame_;
  slot.slot = slot_index;
  slot.suns.clear();  // capacity kept: no allocation in the steady state
  slot.lights.clear();
  slot.ambient.clear();
  slot.marks.clear();
  slot.blocks.clear();
  slot.counters = {};
  slot.guest_list.reset();
  s.cur = &slot;
  s.seq_next = 0;
  s.observed_command = SIZE_MAX;
  s.observed_seq = 0;
  s.have_producer = false;
  s.open_block = -1;
  s.block_break = true;
  s.block_mark_occurrence = 0;
  s.la_mark_occurrence = 0;
  s.pending = false;
  s.pending_inplace = false;  // slot.lights was cleared above
  s.pending_command = SIZE_MAX;
  nd_light_frame_ = true;
  const uint64_t elapsed = NdNowNs() - start;
  slot.counters.cpu_ns += elapsed;
  s.agg.ns_frame += elapsed;
}

// NdEndFrame (RecordNativeFrame exit), before NdOvEndFrame.
void Gta4NativeGraphicsSystem::NdLightEndFrame() {
  if (!nd_light_frame_ || !nd_light_ || !nd_light_->cur) return;
  const uint64_t start = NdNowNs();
  NdLightState& s = *nd_light_;
  ::quest_nd::NdFrameSlot& slot = *s.cur;
  ::quest_nd::NdCaptureCounters& c = slot.counters;
  if (s.pending) {
    ++c.uncommitted;
    NdLightDropPending(s, slot);
  }
  NdLightState::Aggregate& a = s.agg;
  ++a.frames;
  a.last_frame = slot.frame;
  a.blocks += slot.blocks.size();
  for (const ::quest_nd::NdBlock& block : slot.blocks)
    a.eye_blocks += block.eye_size && block.hdr_format_ok && !block.is_reflection;
  constexpr uint32_t kUnsupported = ::quest_nd::kNdRecUnsupportedPs | ::quest_nd::kNdRecUnsupportedVs |
                                    ::quest_nd::kNdRecUnsupportedBlend |
                                    ::quest_nd::kNdRecUnsupportedTex | ::quest_nd::kNdRecA2C;
  for (const ::quest_nd::NdSunRecord& sun : slot.suns) {
    ++a.fam[sun.d.family & 15u];
    a.unsupported += (sun.d.flags & kUnsupported) != 0;
  }
  // D14: G2 (guest records against the bound constants) only on frames whose
  // every light-role command had a producer; the enable frame is reported apart.
  const uint32_t cmds = c.cmd_sun + c.cmd_mark + c.cmd_light + c.cmd_amb;
  const bool g2_frame = c.no_producer == 0;
  if (slot.frame == s.enable_frame) {
    ++a.enable_frames;
    a.enable_no_producer += c.no_producer;
    a.enable_cmds += cmds;
  }
  if (g2_frame) {
    ++a.g2_frames;
    a.g2_lights += c.rec_kind[::quest_nd::kNdKindLight - 1];
  } else {
    ++a.g2_excluded;
    a.g2_excluded_no_producer += c.no_producer;
  }
  s.record_scratch.clear();
  for (const ::quest_nd::NdLightRecord& light : slot.lights) {
    ++a.fam[light.d.family & 15u];
    a.unsupported += (light.d.flags & kUnsupported) != 0;
    if (light.d.vs_kind == ::quest_nd::kNdVs3) ++a.vs3;
    else if (light.d.vs_kind == ::quest_nd::kNdVs6) ++a.vs6;
    else ++a.vs_other;
    if (g2_frame && light.guest.valid) {
      ++a.guest_light;
      s.record_scratch.push_back(light.guest.address);
    }
  }
  // How often each guest record is drawn per frame (1, 2, 3+).
  std::sort(s.record_scratch.begin(), s.record_scratch.end());
  for (size_t i = 0; i < s.record_scratch.size();) {
    size_t j = i + 1;
    while (j < s.record_scratch.size() && s.record_scratch[j] == s.record_scratch[i]) ++j;
    ++a.unique_records;
    ++a.per_record[std::min<size_t>(j - i, 3) - 1];
    i = j;
  }
  if (slot.guest_list) {
    const ::quest_nd::NdGuestListSnapshot& list = *slot.guest_list;
    ++a.guest_frames;
    a.guest_unreadable += !list.readable;
    a.list += list.count;
    a.deferred += list.deferred;
    a.filler += list.filler;
    a.ambient += list.ambient;
    a.other += list.other;
    a.secondary += list.secondary_count;
  }
  const uint64_t elapsed = NdNowNs() - start;
  c.cpu_ns += elapsed;
  a.ns_frame += elapsed;
  a.cpu_max_ns = std::max<uint64_t>(a.cpu_max_ns, c.cpu_ns);
  if (g2_frame) {
    NdAddCounters(a.sum, c);
  } else {
    // D14: the slot's counters stay as recorded; only the G2 sums skip them.
    ::quest_nd::NdCaptureCounters g = c;
    g.in_list = g.not_in_list = g.stale = 0;
    g.pos_exact = g.pos_close = g.pos_bad = 0;
    g.rad_exact = g.rad_close = g.rad_bad = 0;
    NdAddCounters(a.sum, g);
  }
  if (NdNowNs() - s.last_log_ns >= kNdLightLogPeriodNs) NdLightLog(false);
}

void Gta4NativeGraphicsSystem::NdLightLog(bool final_flush) {
  if (!nd_light_) return;
  NdLightState& s = *nd_light_;
  NdLightState::Aggregate& a = s.agg;
  s.last_log_ns = NdNowNs();
  const uint64_t producer_ns = g_nd_producer_ns.load(std::memory_order_relaxed);
  const uint64_t producer_calls = g_nd_producer_calls.load(std::memory_order_relaxed);
  const uint64_t producer_max = g_nd_producer_max_ns.exchange(0, std::memory_order_relaxed);
  const uint64_t period_ns = producer_ns - s.producer_ns_seen;
  const uint64_t period_calls = producer_calls - s.producer_calls_seen;
  s.producer_ns_seen = producer_ns;
  s.producer_calls_seen = producer_calls;
  if (a.frames) {
    const ::quest_nd::NdCaptureCounters& c = a.sum;
    const double frames = double(a.frames);
    const uint64_t cmds = uint64_t(c.cmd_sun) + c.cmd_mark + c.cmd_light + c.cmd_amb;
    NdLog(fmt::format(
        "nd-light capture frames={} f={} blocks={:.2f} eye_blocks={:.2f} sun={}/{} mark={}/{} "
        "light={}/{}/{} amb={}/{} rejected={} uncommitted={} merged={} orphans={} overflow={} "
        "fam=ps0:{},ps4:{},ps5:{},ps6:{},ps9:{},ps14:{},unk:{},ps1:{},ps2:{},ps3:{} "
        "vs=vs3:{},vs6:{},unk:{} "
        "unsupported={} view_mismatch={} sampler_mismatch={} no_producer={} seq_gaps={} "
        "cpu_us={:.1f}/{:.1f} bind_rejected={} rebinds={} role_mismatch={} unobserved={} "
        "producer_us={:.1f}/{:.1f} producer_calls={} desc={} view_null={} page_view_mismatch={} "
        "sampler_checked={} sampler_unchecked={} tex_cache={}/{} "
        "cpu_split_us={:.1f}/{:.1f}/{:.1f}/{:.1f} mark_dropped={} la_lights={}{}",
        a.frames, a.last_frame, double(a.blocks) / frames, double(a.eye_blocks) / frames,
        c.cmd_sun, c.rec_kind[::quest_nd::kNdKindSun - 1], c.cmd_mark,
        c.rec_kind[::quest_nd::kNdKindMark - 1], c.cmd_light, c.bound_kind[::quest_nd::kNdKindLight - 1],
        c.rec_kind[::quest_nd::kNdKindLight - 1], c.cmd_amb, c.rec_kind[::quest_nd::kNdKindAmb - 1],
        c.rejected, c.uncommitted, c.merged, c.orphans, c.overflow, a.fam[::quest_nd::kNdFamPs0],
        a.fam[::quest_nd::kNdFamPs4], a.fam[::quest_nd::kNdFamPs5], a.fam[::quest_nd::kNdFamPs6],
        a.fam[::quest_nd::kNdFamPs9], a.fam[::quest_nd::kNdFamPs14], a.fam[::quest_nd::kNdFamUnknown],
        a.fam[::quest_nd::kNdFamPs1], a.fam[::quest_nd::kNdFamPs2], a.fam[::quest_nd::kNdFamPs3],
        a.vs3, a.vs6, a.vs_other, a.unsupported, c.view_mismatch, c.sampler_mismatch,
        c.no_producer, c.seq_gaps, double(c.cpu_ns) / frames / 1000.0, double(a.cpu_max_ns) / 1000.0,
        cmds > c.bound + a.mark_dropped ? cmds - c.bound - a.mark_dropped : 0, c.rebinds,
        c.role_mismatch, c.unobserved,
        period_calls ? double(period_ns) / double(period_calls) / 1000.0 : 0.0,
        double(producer_max) / 1000.0, period_calls,
        NdDescriptorModeName(native_descriptor_backend_, native_descriptor_paging_), a.view_null,
        a.page_view_mismatch, a.sampler_checked, a.sampler_unchecked, a.tex_hits, a.tex_misses,
        double(a.ns_observe) / frames / 1000.0, double(a.ns_bind) / frames / 1000.0,
        double(a.ns_after) / frames / 1000.0, double(a.ns_frame) / frames / 1000.0,
        a.mark_dropped, a.la_lights, final_flush ? " final=1" : ""));
    const double guest_frames = a.guest_frames ? double(a.guest_frames) : 1.0;
    const double g2_frames = a.g2_frames ? double(a.g2_frames) : 1.0;
    NdLog(fmt::format(
        "nd-light guest frames={} list={:.1f} deferred={:.1f} filler={:.1f} ambient={:.1f} "
        "other={:.1f} light={} in_list={} not_in_list={} stale={} unique_records={:.1f} "
        "per_record=1:{},2:{},3+:{} paired={} unpaired={} pos={}/{}/{} rad={}/{}/{} "
        "unreadable={} secondary={:.1f} g2_frames={} g2_lights={} g2_excluded={}/{} "
        "enable={}:{}/{}",
        a.guest_frames, double(a.list) / guest_frames, double(a.deferred) / guest_frames,
        double(a.filler) / guest_frames, double(a.ambient) / guest_frames,
        double(a.other) / guest_frames, a.guest_light, c.in_list, c.not_in_list, c.stale,
        double(a.unique_records) / g2_frames, a.per_record[0], a.per_record[1], a.per_record[2],
        c.paired, c.unpaired, c.pos_exact, c.pos_close, c.pos_bad, c.rad_exact, c.rad_close,
        c.rad_bad, a.guest_unreadable, double(a.secondary) / guest_frames, a.g2_frames,
        a.g2_lights, a.g2_excluded, a.g2_excluded_no_producer, a.enable_frames,
        a.enable_no_producer, a.enable_cmds));
    // D16: the light scope's non-light-role draws and globals this window.
    std::vector<const NdLightState::ScopeHash*> seen;
    seen.reserve(s.scope.size());
    for (const auto& [key, entry] : s.scope) {
      (void)key;
      if (entry.window) seen.push_back(&entry);
    }
    std::sort(seen.begin(), seen.end(), [](const auto* x, const auto* y) {
      return x->window != y->window ? x->window > y->window
             : x->role != y->role   ? x->role < y->role
                                    : x->ps < y->ps;
    });
    std::string hashes;
    constexpr size_t kScopeListed = 24;
    for (size_t i = 0; i < seen.size() && i < kScopeListed; ++i) {
      hashes += fmt::format("{}{}:{:016X}/{:016X}:{}", i ? "," : "", seen[i]->role, seen[i]->ps,
                            seen[i]->vs, seen[i]->window);
    }
    if (seen.size() > kScopeListed) hashes += fmt::format(",+{} more", seen.size() - kScopeListed);
    NdLog(fmt::format("nd-light scope frames={} draws={} hashes={}", a.frames, a.scope_draws,
                      hashes.empty() ? "-" : hashes));
  }
  for (auto& [key, entry] : s.scope) {
    (void)key;
    entry.window = 0;
    if (entry.logged) continue;
    entry.logged = true;
    NdLog(fmt::format("nd-light scope-new role={} stage={} ps={:016X} vs={:016X} file={} vsfile={} "
                      "count={}",
                      entry.role, entry.stage, entry.ps, entry.vs,
                      entry.ps_file.empty() ? "-" : entry.ps_file,
                      entry.vs_file.empty() ? "-" : entry.vs_file, entry.total));
  }
  for (auto& [key, unknown] : s.unknown) {
    (void)key;
    if (unknown.logged) continue;
    unknown.logged = true;
    NdLog(fmt::format("nd-light unknown kind={} hash={:016X} file={} role={} selector={} count={}",
                      unknown.vertex ? "vs" : "ps", unknown.hash, unknown.file, unknown.role,
                      unknown.selector == kUnknownLightSelection ? -1 : int64_t(unknown.selector),
                      unknown.count));
  }
  a = {};
}

// ---------------------------------------------------------------- producer --
// Title thread, ValidateAndCopyCommand, light-role draws only, cvar on
// (under command_capture_mutex_). The only place that reads guest memory.
void Gta4NativeGraphicsSystem::NdLightCaptureProducer(NativeCommand& command) {
  // Only the four kinds the recorder tracks (sun, mark, light, ambient volume):
  // other deferred roles (shaft, corona, depth copy, ...) take no seq, no
  // snapshot and no allocation, so they cannot open false seq gaps.
  if (!NdRecordKindOfRole(command.lighting.role)) return;
  const uint64_t start = NdNowNs();
  const uint32_t epoch = diagnostic_producer_epoch_;
  if (!nd_producer_list_ || epoch != nd_producer_frame_) {
    // The first light-role draw of a producer frame: snapshot the guest lists.
    nd_producer_frame_ = epoch;
    nd_producer_seq_ = 0;
    auto snapshot = std::make_shared<::quest_nd::NdGuestListSnapshot>();
    snapshot->producer_frame = epoch;
    const auto read_word = [&](uint32_t address, uint32_t& out) {
      if (!NdGuestReadable(memory_, address, 4)) return false;
      out = NdLoadBe32(memory_->TranslateVirtual<const uint8_t*>(address));
      return true;
    };
    uint32_t list = 0, count = 0;
    if (read_word(kNdGuestListPointer, list) && read_word(kNdGuestListCount, count)) {
      snapshot->list_address = list;
      snapshot->count_raw = count;
      snapshot->count = std::min<uint32_t>(count, ::quest_nd::kNdGuestListCap);
    }
    uint32_t secondary = 0, secondary_count = 0;
    if (read_word(kNdGuestSecondaryPointer, secondary) &&
        read_word(kNdGuestSecondaryCount, secondary_count)) {
      snapshot->secondary_address = secondary;
      snapshot->secondary_count = secondary_count;
    }
    if (snapshot->list_address && snapshot->count &&
        NdGuestReadable(memory_, snapshot->list_address, snapshot->count * kNdGuestRecordBytes)) {
      snapshot->readable = 1;
      const uint8_t* base = memory_->TranslateVirtual<const uint8_t*>(snapshot->list_address);
      snapshot->records.resize(snapshot->count);
      for (uint32_t i = 0; i < snapshot->count; ++i) {
        ::quest_nd::NdGuestLightRecord& record = snapshot->records[i];
        NdDecodeGuestRecord(base + size_t(i) * kNdGuestRecordBytes,
                            snapshot->list_address + i * kNdGuestRecordBytes, record);
        record.valid = 1;
        record.in_list = 1;
        record.list_index = uint16_t(i);
        if ((record.type == 0 || record.type == 2) && (record.flags & 0x8u)) ++snapshot->deferred;
        else if (record.flags & 0x10u) ++snapshot->filler;
        else if (record.type == 3) ++snapshot->ambient;
        else ++snapshot->other;
      }
    } else {
      snapshot->count = 0;  // nothing copied
    }
    nd_producer_list_ = std::move(snapshot);
  }
  auto light = std::make_shared<::quest_nd::NdProducerLight>();
  light->producer_frame = epoch;
  light->producer_seq = nd_producer_seq_++;
  light->list = nd_producer_list_;
  const LightPassRole role = command.lighting.role;
  const uint32_t address = command.lighting.record_address;
  if ((role == LightPassRole::kLocalContribution || role == LightPassRole::kAmbientVolume) &&
      address) {
    const ::quest_nd::NdGuestListSnapshot& list = *nd_producer_list_;
    uint32_t list_index = UINT32_MAX;
    if (list.readable && address >= list.list_address &&
        (address - list.list_address) % kNdGuestRecordBytes == 0 &&
        (address - list.list_address) / kNdGuestRecordBytes < list.count) {
      list_index = (address - list.list_address) / kNdGuestRecordBytes;
    }
    // A list entry was readable at the snapshot (same producer frame); any
    // other address is checked.
    if (list_index != UINT32_MAX || NdGuestReadable(memory_, address, kNdGuestRecordBytes)) {
      ::quest_nd::NdGuestLightRecord& record = light->record;
      NdDecodeGuestRecord(memory_->TranslateVirtual<const uint8_t*>(address), address, record);
      record.valid = 1;
      if (list_index != UINT32_MAX) {
        record.in_list = 1;
        record.list_index = uint16_t(list_index);
        record.stale =
            std::memcmp(record.raw, list.records[list_index].raw, kNdGuestRecordBytes) != 0;
      }
    }
  }
  command.quest_nd_light = std::move(light);
  const uint64_t elapsed = NdNowNs() - start;
  g_nd_producer_ns.fetch_add(elapsed, std::memory_order_relaxed);
  g_nd_producer_calls.fetch_add(1, std::memory_order_relaxed);
  if (elapsed > g_nd_producer_max_ns.load(std::memory_order_relaxed))
    g_nd_producer_max_ns.store(elapsed, std::memory_order_relaxed);
}

// ---------------------------------------------------------------- recorder --
// Every command of the frame (NdObserveCommand, loop top), nd_light_frame_ only.
void Gta4NativeGraphicsSystem::NdLightObserveCommand(const NativeCommand& command,
                                                     size_t command_index) {
  NdLightState& s = *nd_light_;
  ::quest_nd::NdFrameSlot& slot = *s.cur;
  ::quest_nd::NdCaptureCounters& c = slot.counters;
  if (s.pending && s.pending_command != command_index) {
    // Bound, but its draw never reported (nd_after_draw not reached).
    ++c.uncommitted;
    NdLightDropPending(s, slot);
  }
  if (command.type != CommandType::kDrawPrimitive &&
      command.type != CommandType::kDrawPrimitiveUp &&
      command.type != CommandType::kDrawIndexedPrimitive) {
    return;
  }
  const LightPassRole role = command.lighting.role;
  const uint8_t kind = NdRecordKindOfRole(role);
  const NativePipelineState* state = command.pipeline_state.get();
  // D16: the light scope's draws that are not sun / mark / light / ambient, and
  // every global role (the sun included), go to the scope log.
  // (Role kNone draws of stage kDeferredLighting are not listed: their number is
  // unbounded and every one would cost two clock reads and a lookup.)
  const bool scope_draw = NdIsGlobalRole(role) || (!kind && role != LightPassRole::kNone);
  if (!kind) {
    // Orphan: a supported light pixel shader outside the four light roles.
    const NativeShader* ps = state ? state->pixel_shader_resource : nullptr;
    if (ps && ::quest_nd::NdIsLightFamilyPs(ps->hash)) ++c.orphans;
    // Non-light draws outside an open block and outside the light scope (~all
    // of the frame's draws): no clock reads, nothing else to do.
    if (!scope_draw && (s.open_block < 0 || s.block_break)) return;
  }
  const uint64_t start = NdNowNs();
  if (scope_draw) {
    const NativeShader* ps = state ? state->pixel_shader_resource : nullptr;
    const NativeShader* vs = state ? state->vertex_shader_resource : nullptr;
    const uint64_t ps_hash = ps ? ps->hash : 0, vs_hash = vs ? vs->hash : 0;
    const uint64_t key = NdMix(NdMix(NdMix(0x5C0, uint64_t(role)), ps_hash), vs_hash);
    auto it = s.scope.find(key);
    if (it == s.scope.end() && s.scope.size() < NdLightState::kScopeCap) {
      it = s.scope.try_emplace(key).first;
      NdLightState::ScopeHash& entry = it->second;
      entry.role = uint32_t(role);
      entry.stage = uint32_t(command.lighting.stage);
      entry.ps = ps_hash;
      entry.vs = vs_hash;
      if (ps) entry.ps_file = std::string(NdShortName(ps->filename));
      if (vs) entry.vs_file = std::string(NdShortName(vs->filename));
    }
    if (it != s.scope.end()) {
      ++it->second.total;
      ++it->second.window;
    }
    ++s.agg.scope_draws;
  }
  if (kind) {
    switch (kind) {
      case ::quest_nd::kNdKindSun: ++c.cmd_sun; break;
      case ::quest_nd::kNdKindMark: ++c.cmd_mark; break;
      case ::quest_nd::kNdKindLight: ++c.cmd_light; break;
      default: ++c.cmd_amb; break;
    }
    s.observed_command = command_index;
    s.observed_seq = s.seq_next++;
    if (const ::quest_nd::NdProducerLight* producer = command.quest_nd_light.get()) {
      // Producer order: consecutive light-role draws of one producer frame.
      if (s.have_producer && producer->producer_frame == s.last_producer_frame &&
          producer->producer_seq != s.last_producer_seq + 1) {
        ++c.seq_gaps;
      }
      s.have_producer = true;
      s.last_producer_frame = producer->producer_frame;
      s.last_producer_seq = producer->producer_seq;
      // R1b D11: the bind copies this record (contributions / ambient volumes; title-thread
      // memory, cold here): start its lines now, the bind runs after the pipeline work.
      if (kind == ::quest_nd::kNdKindLight || kind == ::quest_nd::kNdKindAmb) {
        const char* record = reinterpret_cast<const char*>(&producer->record);
        for (size_t offset = 0; offset < sizeof(producer->record); offset += 64)
          __builtin_prefetch(record + offset);
      }
    } else {
      ++c.no_producer;
    }
  } else if (s.open_block >= 0 && !s.block_break) {
    // A draw that is not a light draw: ends the open block, unless it is a
    // deferred_lighting_* draw into the block's HDR / depth (role mismatch).
    {
      const auto lighting = [&](const NativeShader* shader) {
        if (!shader) return false;
        auto [it, inserted] = s.lighting_shader.try_emplace(shader, false);
        if (inserted)
          it->second = NdShortName(shader->filename).starts_with("deferred_lighting");
        return it->second;
      };
      ::quest_nd::NdBlock& block = slot.blocks[size_t(s.open_block)];
      const bool into =
          state && ((block.hdr_handle && state->render_targets[0].handle == block.hdr_handle) ||
                    (block.depth_handle && state->depth_stencil.handle == block.depth_handle));
      if (into && state && (lighting(state->pixel_shader_resource) ||
                            lighting(state->vertex_shader_resource))) {
        ++c.role_mismatch;
        ++block.role_mismatch;
      } else {
        s.block_break = true;
      }
    }
  }
  const uint64_t elapsed = NdNowNs() - start;
  c.cpu_ns += elapsed;
  s.agg.ns_observe += elapsed;
}

// One guest stage per used bit (0..15) as the draw samples it: the image found
// by generation (as PrepareFrameTextures realized it; resolve swaps executed
// before this bind), the title's own VkSampler (GetOrCreateSampler: a cache
// hit with PrepareFrameTextures' key), the shader-side LOD bias.
// D11: GetOrCreateSampler runs once per (image, fetch, format, mips) per frame
// (NdLightState::tex_cache); its result depends only on these and on the
// filtering policy, which changes between frames only (BeginModernShaderFrame).
// D12 / D13: the bind-time view / sampler against what the draw's descriptors
// hold: stable mode the stable slot index, paged mode the page's slots.
void Gta4NativeGraphicsSystem::NdLightCaptureTextures(const NativeCommand& command,
                                                      const uint32_t* sampler_lod_bias_bits,
                                                      ::quest_nd::NdDrawCapture& d) {
  NdLightState& s = *nd_light_;
  ::quest_nd::NdCaptureCounters& c = s.cur->counters;
  NdLightState::Aggregate& a = s.agg;
  const bool indexed = native_descriptor_backend_ == NativeDescriptorBackend::kIndexed;
  // Paged mode: the page this draw binds (BindCommonDrawState checked its epoch
  // and slot before the capture point; checked again here, else unchecked).
  const NativeDescriptorPage* page = nullptr;
  if (indexed && native_descriptor_paging_ &&
      command.descriptor_page < native_descriptor_pages_.size()) {
    const NativeDescriptorPage& candidate = native_descriptor_pages_[command.descriptor_page];
    if (candidate.frame_epoch == command.image_descriptor_epoch) page = &candidate;
  }
  for (uint32_t mask = command.used_texture_mask & 0xFFFFu; mask; mask &= mask - 1) {
    const uint32_t stage = uint32_t(std::countr_zero(mask));
    ::quest_nd::NdTexCapture& t = d.tex[stage];
    t.prepared_view = NativeVulkanHandleIdentity(command.quest_sampled_views[stage]);
    t.lod_bias = sampler_lod_bias_bits ? std::bit_cast<float>(sampler_lod_bias_bits[stage]) : 0.0f;
    const auto& texture = command.textures[stage];
    NativeTextureImage* image = nullptr;
    if (texture) {
      t.guest_handle = texture->handle;
      t.generation = texture->generation;
      t.dimension = uint32_t(texture->info.dimension);
      t.stacked = texture->info.is_stacked ? 1 : 0;
      const auto entry = native_texture_images_.find(texture->generation);
      if (entry != native_texture_images_.end()) image = entry->second.get();
    }
    if (!image || !image->resource.view) {
      d.flags |= ::quest_nd::kNdRecUnsupportedTex;
      continue;
    }
    t.image = NativeVulkanHandleIdentity(image->resource.image);
    t.view = NativeVulkanHandleIdentity(image->resource.view);
    t.format = uint32_t(image->format);
    t.layout = uint32_t(image->layout);
    t.aspect = uint32_t(image->aspect);
    t.width = image->width;
    t.height = image->height;
    t.mip_levels = image->mip_levels;
    // --- sampler (cached per frame) ---
    const xenos::xe_gpu_texture_fetch_t& fetch = command.texture_fetches[stage];
    static_assert(sizeof(fetch) == sizeof(NdLightState::TexCacheEntry::fetch));
    const NdLightState::TexCacheEntry* cached = nullptr;
    const auto matches = [&](const NdLightState::TexCacheEntry& entry) {
      return entry.image == image && entry.source == image->source.get() &&
             entry.format == image->format && entry.mip_levels == image->mip_levels &&
             std::memcmp(entry.fetch, &fetch, sizeof(entry.fetch)) == 0;
    };
    // R1b D11: the entry this stage matched last first (same test), then the scan.
    if (const uint32_t hint = s.tex_hint[stage]; hint < s.tex_cache_size && matches(s.tex_cache[hint])) {
      cached = &s.tex_cache[hint];
    } else {
      for (uint32_t i = 0; i < s.tex_cache_size; ++i) {
        if (matches(s.tex_cache[i])) {
          cached = &s.tex_cache[i];
          s.tex_hint[stage] = uint8_t(i);
          break;
        }
      }
    }
    NdLightState::TexCacheEntry fill{};
    if (cached) {
      ++a.tex_hits;
    } else {
      ++a.tex_misses;
      fill.image = image;
      fill.source = image->source.get();
      std::memcpy(fill.fetch, &fetch, sizeof(fill.fetch));
      fill.format = image->format;
      fill.mip_levels = image->mip_levels;
      const NativeSampler* sampler = GetOrCreateSampler(fetch, image, &fill.effective);
      if (sampler && sampler->sampler) {
        fill.sampler = NativeVulkanHandleIdentity(sampler->sampler);
        fill.stable_slot = sampler->descriptor_slot.index;
      }
      if (s.tex_cache_size < NdLightState::kTexCacheSize) {
        s.tex_hint[stage] = uint8_t(s.tex_cache_size);
        s.tex_cache[s.tex_cache_size++] = fill;
      }
      cached = &fill;
    }
    if (!cached->sampler) {
      d.flags |= ::quest_nd::kNdRecUnsupportedTex;
      continue;
    }
    const NativeSamplerKey& effective = cached->effective;
    t.sampler = cached->sampler;
    t.min_filter = uint8_t(effective.min_filter);
    t.mag_filter = uint8_t(effective.mag_filter);
    t.mip_filter = uint8_t(effective.mip_filter);
    t.aniso = uint8_t(effective.aniso_filter);
    t.mip_min = effective.mip_min_level;
    t.mip_max = effective.mip_max_level;
    t.valid = 1;
    if (t.dimension != uint32_t(xenos::DataDimension::k2DOrStacked) || t.stacked)
      d.flags |= ::quest_nd::kNdRecUnsupportedTex;
    // D13: a null prepared view is the paged reuse that does not copy
    // quest_sampled_views (GS:22044-22048), not a different image.
    if (!t.prepared_view) {
      ++a.view_null;
    } else if (t.view != t.prepared_view) {
      d.flags |= ::quest_nd::kNdRecViewMismatch;
      ++c.view_mismatch;
    }
    // D12: the sampler (and, paged, the view) the descriptors hold.
    if (indexed && !native_descriptor_paging_) {
      ++a.sampler_checked;
      if (cached->stable_slot != command.sampler_descriptor_indices[stage]) ++c.sampler_mismatch;
    } else if (page) {
      const uint32_t sampler_index = command.sampler_descriptor_indices[stage];
      const uint32_t image_index = command.texture_descriptor_indices[stage];
      if (sampler_index < page->sampler_slots.size()) {
        ++a.sampler_checked;
        if (NativeVulkanHandleIdentity(page->sampler_slots[sampler_index].sampler) != t.sampler)
          ++c.sampler_mismatch;
      } else {
        ++a.sampler_unchecked;
      }
      if (image_index < page->image_slots.size()) {
        bool held = false;
        for (VkImageView view : page->image_slots[image_index].views)
          held = held || NativeVulkanHandleIdentity(view) == t.view;
        if (!held) {
          d.flags |= ::quest_nd::kNdRecViewMismatch;
          ++a.page_view_mismatch;
        }
      }
    } else {
      ++a.sampler_unchecked;  // cached backend, or a page of another epoch
    }
    if (t.min_filter != t.mag_filter || t.aniso != 0) d.flags |= ::quest_nd::kNdRecFilterMismatch;
  }
}

// BindCommonDrawState, right after the push constants are known, for draws
// with a light role (nd_light_frame_). Builds the pending record.
void Gta4NativeGraphicsSystem::NdLightCaptureBind(
    const NativeCommand& command, const NativeRenderingTarget& target, uint64_t vs_bank,
    uint64_t ps_bank, uint64_t shared, const uint8_t* vs_guest, const uint8_t* ps_guest,
    const uint8_t* vs_host, const uint8_t* ps_host, const float viewport[4],
    uint32_t logical_width, uint32_t logical_height, uint32_t width, uint32_t height,
    uint32_t rt0_color_info, bool rt0_enabled, const VkViewport& vk_viewport, bool viewport_empty,
    uint32_t samples, const uint32_t* sampler_lod_bias_bits, bool ring_constants) {
  const uint8_t kind = NdRecordKindOfRole(command.lighting.role);
  if (!kind) return;  // DepthCopy, Shaft, Corona, ...: not captured
  const uint64_t start = NdNowNs();
  NdLightState& s = *nd_light_;
  ::quest_nd::NdFrameSlot& slot = *s.cur;
  ::quest_nd::NdCaptureCounters& c = slot.counters;
  // RecordNativeFrame sets it for every command before recording it.
  const size_t command_index = diagnostic_command_index_;
  slot.submitted = diagnostic_submitted_frame_;
  const bool rebind = s.pending && s.pending_command == command_index;
  if (rebind) {
    // The indexed-merge fallback binds the same command again: replace.
    ++c.rebinds;
  } else {
    if (s.pending) ++c.uncommitted;
    ++c.bound;
    ++c.bound_kind[kind - 1];
  }
  // R1b D11: a local light is built in place at the back of slot.lights (NdLightState::
  // pending_inplace); a rebind resets that element; anything else drops it first.
  ::quest_nd::NdLightRecord* inplace = nullptr;
  if (rebind && s.pending_inplace && kind == ::quest_nd::kNdKindLight && !slot.lights.empty()) {
    inplace = &slot.lights.back();
    *inplace = ::quest_nd::NdLightRecord{};
  } else {
    if (s.pending_inplace) NdLightDropPending(s, slot);
    if (kind == ::quest_nd::kNdKindLight && slot.lights.size() < ::quest_nd::kNdMaxLights)
      inplace = &slot.lights.emplace_back();  // value-initialized: the d = {} / pguest = {} below
  }
  s.pending = true;
  s.pending_inplace = inplace != nullptr;
  s.pending_kind = kind;
  s.pending_command = command_index;
  // pguest: read at the commit of a light (G2, also when it overflows) or an ambient volume.
  const bool guest_scratch =
      !inplace && (kind == ::quest_nd::kNdKindLight || kind == ::quest_nd::kNdKindAmb);
  if (guest_scratch) s.pguest = {};
  ::quest_nd::NdDrawCapture& d = inplace ? inplace->d : s.pd;
  if (kind == ::quest_nd::kNdKindMark)
    std::memcpy(static_cast<void*>(&d), &kNdEmptyCapture, offsetof(::quest_nd::NdDrawCapture, tex));
  else if (!inplace)
    d = {};

  // --- identity ---
  const NativePipelineState* state = command.pipeline_state.get();
  const NativeShader* vs = state ? state->vertex_shader_resource : nullptr;
  const NativeShader* ps = state ? state->pixel_shader_resource : nullptr;
  d.vs_bank = vs_bank;
  d.ps_bank = ps_bank;
  d.shared = shared;
  d.vs_hash = vs ? vs->hash : 0;
  d.ps_hash = ps ? ps->hash : 0;
  d.occurrence_id = command.lighting.occurrence_id;
  d.command_index = uint32_t(command_index);
  if (s.observed_command == command_index) {
    d.seq = s.observed_seq;
  } else {
    d.seq = s.seq_next++;
    ++c.unobserved;
  }
  d.kind = kind;
  d.role = uint8_t(command.lighting.role);
  // A sun / light / ambient draw without a pixel shader is unknown, not a mark
  // (NdFamilyOfPs(0) is kNdFamMark).
  d.family = kind == ::quest_nd::kNdKindMark ? uint8_t(::quest_nd::kNdFamMark)
             : d.ps_hash                     ? uint8_t(::quest_nd::NdFamilyOfPs(d.ps_hash))
                                             : uint8_t(::quest_nd::kNdFamUnknown);
  d.vs_kind = uint8_t(::quest_nd::NdVsKindOf(d.vs_hash));
  if (d.vs_kind == ::quest_nd::kNdVsUnknown && vs) {
    // vs0 (the sun's VS) has no known hash until it is dumped (E12): by its
    // file name, and only vs0 (vs1..vs6 match by hash only). Memoized per shader.
    auto [it, inserted] = s.vs_name_kind.try_emplace(vs, uint8_t(::quest_nd::kNdVsUnknown));
    if (inserted) {
      const std::string name(NdShortName(vs->filename));
      if (::quest_nd::NdVsKindOfName(name.c_str()) == ::quest_nd::kNdVs0)
        it->second = uint8_t(::quest_nd::kNdVs0);
    }
    d.vs_kind = it->second;
  }
  d.record_address = command.lighting.record_address;
  d.selector = command.lighting.requested_selector;
  d.mode = command.lighting.requested_mode;
  d.stencil_setup_expected = command.lighting.stencil_setup_expected;
  if (ring_constants) d.flags |= ::quest_nd::kNdRecRing;
  if (const ::quest_nd::NdProducerLight* producer = command.quest_nd_light.get()) {
    d.producer_seq = producer->producer_seq;
    d.producer_frame = producer->producer_frame;
    // R1b D11: only where the commit reads it (suns / marks carry an invalid record).
    if (inplace) inplace->guest = producer->record;
    else if (guest_scratch) s.pguest = producer->record;
    if (!slot.guest_list && producer->list) slot.guest_list = producer->list;
  } else {
    d.flags |= ::quest_nd::kNdRecNoProducer;
  }

  // --- target and viewport ---
  const bool rt0 = (target.color_attachment_mask & 1u) != 0;
  d.hdr_handle = rt0 && target.color_surfaces[0] ? target.color_surfaces[0]->descriptor.handle : 0;
  if (!d.hdr_handle) d.flags |= ::quest_nd::kNdRecNoColor;
  d.depth_handle = target.depth_stencil_attachment_active && target.depth_surface
                       ? target.depth_surface->descriptor.handle
                       : 0;
  d.width = width;
  d.height = height;
  d.logical_width = logical_width;
  d.logical_height = logical_height;
  d.is_reflection = target.is_reflection ? 1 : 0;
  const uint32_t eye_w = logical_width ? logical_width : width;
  const uint32_t eye_h = logical_height ? logical_height : height;
  d.eye_size = eye_w >= kNdGbufMinSize && eye_h >= kNdGbufMinSize && !target.is_reflection;
  d.hdr_format_ok = rt0 && target.color_formats[0] == VK_FORMAT_R16G16B16A16_SFLOAT;
  d.samples = uint8_t(std::min<uint32_t>(samples, 255));
  for (uint32_t i = 0; i < 4; ++i) d.viewport[i] = viewport[i];
  d.vk_viewport[0] = vk_viewport.x;
  d.vk_viewport[1] = vk_viewport.y;
  d.vk_viewport[2] = vk_viewport.width;
  d.vk_viewport[3] = vk_viewport.height;
  d.vk_depth[0] = vk_viewport.minDepth;
  d.vk_depth[1] = vk_viewport.maxDepth;
  d.viewport_empty = viewport_empty ? 1 : 0;
  const FragmentCoordinateScale fragment_scale =
      CalculateFragmentCoordinateScale(logical_width, logical_height, width, height);
  d.frag_scale[0] = fragment_scale.x;
  d.frag_scale[1] = fragment_scale.y;
  d.rt0_color_info = rt0_color_info;
  const NativeColorOutputParameters output = NativeColorOutput(rt0_color_info, rt0_enabled);
  for (uint32_t i = 0; i < 4; ++i) {
    d.color_out[i] = output.scale[i];
    d.color_out[4 + i] = output.minimum[i];
    d.color_out[8 + i] = output.maximum[i];
  }

  // --- fixed function ---
  const NativeFixedFunctionState& f = command.fixed_function_state;
  d.blend_control = f.blend_controls[0];
  const NativeBlendControlState blend = DecodeNativeBlendControl(d.blend_control);
  d.blend_factors[0] = uint8_t(blend.source_color);
  d.blend_factors[1] = uint8_t(blend.destination_color);
  d.blend_factors[2] = uint8_t(blend.color_operation);
  d.blend_factors[3] = uint8_t(blend.source_alpha);
  d.blend_factors[4] = uint8_t(blend.destination_alpha);
  d.blend_factors[5] = uint8_t(blend.alpha_operation);
  // As the pipeline key: RT0's blend is on when it is not the identity, its
  // write mask is the target's (key.color_write_mask = target.color_write_mask).
  d.blend_enable = rt0 && IsNativeBlendControlEnabled(d.blend_control);
  d.write_mask = rt0 ? uint8_t(NativeColorWriteMaskForTarget(target.color_write_mask, 0)) : 0;
  for (uint32_t channel = 0; channel < 4; ++channel) {
    uint8_t mode = 0;  // keep
    if (d.write_mask & (1u << channel)) {
      if (!d.blend_enable) {
        mode = 1;  // replace
      } else {
        const uint32_t src = channel < 3 ? blend.source_color : blend.source_alpha;
        const uint32_t dst = channel < 3 ? blend.destination_color : blend.destination_alpha;
        const uint32_t op = channel < 3 ? blend.color_operation : blend.alpha_operation;
        // Xenos BlendFactor 0 zero, 1 one; BlendOp 0 add, 1 subtract.
        if (src == 1u && dst == 1u && op == 0u) mode = 2;  // add (ONE, ONE, ADD)
        else if (src == 1u && dst == 0u && (op == 0u || op == 1u)) mode = 1;  // src*1 +- dst*0
        else mode = 3;
      }
    }
    d.cmode[channel] = mode;
    if (mode == 3) d.flags |= ::quest_nd::kNdRecUnsupportedBlend;
  }
  for (uint32_t rt = 1; rt < kRenderTargetCount; ++rt) {
    if ((target.color_attachment_mask & (1u << rt)) &&
        NativeColorWriteMaskForTarget(target.color_write_mask, rt) != 0) {
      d.flags |= ::quest_nd::kNdRecMrt;
    }
  }
  d.st_enable = uint8_t(f.stencil_enable != 0);
  d.st_func = uint8_t(f.stencil_function);
  d.st_ref = uint8_t(f.stencil_reference);
  d.st_mask = uint8_t(f.stencil_mask);
  d.st_wmask = uint8_t(f.stencil_write_mask);
  d.st_pass = uint8_t(f.stencil_pass);
  d.st_fail = uint8_t(f.stencil_fail);
  d.st_zfail = uint8_t(f.stencil_depth_fail);
  d.st_two_sided = uint8_t(f.two_sided_stencil != 0);
  d.ccw_func = uint8_t(f.ccw_stencil_function);
  d.ccw_ref = uint8_t(f.back_stencil_reference);
  d.ccw_mask = uint8_t(f.back_stencil_mask);
  d.ccw_wmask = uint8_t(f.back_stencil_write_mask);
  d.ccw_pass = uint8_t(f.ccw_stencil_pass);
  d.ccw_fail = uint8_t(f.ccw_stencil_fail);
  d.ccw_zfail = uint8_t(f.ccw_stencil_depth_fail);
  d.depth_enable = uint8_t(f.depth_enable != 0);
  d.depth_func = uint8_t(f.depth_function);
  d.depth_write = uint8_t(f.depth_write_enable != 0);
  d.cull = uint8_t(f.cull_mode);
  if (d.depth_enable && d.depth_func != 7) d.flags |= ::quest_nd::kNdRecDepthTest;  // 7 = ALWAYS
  d.alpha_test = uint8_t(f.alpha_test_enable != 0);
  d.alpha_func = uint8_t(f.alpha_function);
  d.alpha_ref = f.alpha_reference;
  d.a2c = uint8_t(f.alpha_to_mask_enable != 0);
  if (d.alpha_test) d.flags |= ::quest_nd::kNdRecAlphaTest;
  if (d.a2c) d.flags |= ::quest_nd::kNdRecA2C;
  d.used_texture_mask = command.used_texture_mask;

  // --- textures (marks sample nothing) ---
  NdLightCaptureTextures(command, sampler_lod_bias_bits, d);

  // --- constant copies (host floats; the GPU reads the banks through vs_bank /
  // ps_bank, these are for logs, ray maps and the echo check). Guest-order
  // banks (full) first, else the bound host bytes up to the uploaded prefix.
  // D11: only O-V frames (nd_ov_frame_, the only reader of vs_c8_15, ps_c12_15,
  // ps_c208_213 and the sun banks: NdOvLatch ran before any bind) copy all of
  // them; other frames copy c[b+1] / c[b+4] of the lights (G2 pos / rad; R1b) and only
  // check the rest for kNdRecBankShort. Marks copy nothing (NdMarkRecord keeps
  // no registers). Whole-range fast paths, the per-word path only at a bank edge ---
  const bool partial = REXCVAR_GET(gta4_native_partial_constant_upload) && state;
  const size_t vs_host_bytes = partial ? NativeConstantUploadPrefix(vs, kVertexConstantsSize)
                                       : kVertexConstantsSize;
  const size_t ps_host_bytes = partial ? NativeConstantUploadPrefix(ps, kPixelConstantsSize)
                                       : kPixelConstantsSize;
  const auto range_short = [](const uint8_t* guest, const uint8_t* host, size_t host_bytes,
                              size_t bank_bytes, uint32_t first, uint32_t count) {
    const size_t end = size_t(first + count) * 16;
    return end > bank_bytes || (!guest && (!host || end > host_bytes));
  };
  const auto copy_registers = [&](const uint8_t* guest, const uint8_t* host, size_t host_bytes,
                                  size_t bank_bytes, uint32_t first, uint32_t count, float* out) {
    const size_t begin = size_t(first) * 16;
    if (!range_short(guest, host, host_bytes, bank_bytes, first, count)) {
      if (guest) {
        for (uint32_t w = 0; w < count * 4; ++w) {
          uint32_t word;
          std::memcpy(&word, guest + begin + size_t(w) * 4, sizeof(word));
          out[w] = std::bit_cast<float>(__builtin_bswap32(word));
        }
      } else {
        std::memcpy(out, host + begin, size_t(count) * 16);
      }
      return;
    }
    for (uint32_t r = 0; r < count; ++r) {
      for (uint32_t component = 0; component < 4; ++component) {
        const size_t offset = size_t(first + r) * 16 + component * 4;
        uint32_t word = 0;
        if (offset + 4 > bank_bytes) {
          d.flags |= ::quest_nd::kNdRecBankShort;
        } else if (guest) {
          std::memcpy(&word, guest + offset, sizeof(word));
          word = __builtin_bswap32(word);
        } else if (host && offset + 4 <= host_bytes) {
          std::memcpy(&word, host + offset, sizeof(word));
        } else {
          d.flags |= ::quest_nd::kNdRecBankShort;
        }
        out[r * 4 + component] = std::bit_cast<float>(word);
      }
    }
  };
  const bool full_copy = nd_ov_frame_ && kind != ::quest_nd::kNdKindMark;
  if (full_copy) {
    copy_registers(vs_guest, vs_host, vs_host_bytes, kVertexConstantsSize, 8, 8, d.vs_c8_15);
    copy_registers(vs_guest, vs_host, vs_host_bytes, kVertexConstantsSize, 208, 19, d.vs_light);
    copy_registers(ps_guest, ps_host, ps_host_bytes, kPixelConstantsSize, 12, 4, d.ps_c12_15);
    copy_registers(ps_guest, ps_host, ps_host_bytes, kPixelConstantsSize, 208, 6, d.ps_c208_213);
    if (kind == ::quest_nd::kNdKindSun) {
      copy_registers(vs_guest, vs_host, vs_host_bytes, kVertexConstantsSize, 0, 64, s.sun_vs.data());
      copy_registers(ps_guest, ps_host, ps_host_bytes, kPixelConstantsSize, 0, 64, s.sun_ps.data());
    }
  } else {
    d.flags |= ::quest_nd::kNdRecRegsLight;
    if (kind == ::quest_nd::kNdKindLight) {
      // R1b D11: only the registers G2 compares (NdLightAfterDraws: c[b+1].xyz position,
      // c[b+4].x radius; vs3 b = 208, vs6 b = 215), not all of c208..c226; kNdRecBankShort
      // still over the whole range (the same condition the per-word copy flagged).
      if (range_short(vs_guest, vs_host, vs_host_bytes, kVertexConstantsSize, 208, 19))
        d.flags |= ::quest_nd::kNdRecBankShort;
      const uint32_t base = ::quest_nd::NdVsBase(::quest_nd::NdVsKind(d.vs_kind));
      if (base >= 208 && base + 4 <= 226) {
        copy_registers(vs_guest, vs_host, vs_host_bytes, kVertexConstantsSize, base + 1, 1,
                       &d.vs_light[(base + 1 - 208) * 4]);
        copy_registers(vs_guest, vs_host, vs_host_bytes, kVertexConstantsSize, base + 4, 1,
                       &d.vs_light[(base + 4 - 208) * 4]);
      }
    } else if (kind != ::quest_nd::kNdKindMark &&
               range_short(vs_guest, vs_host, vs_host_bytes, kVertexConstantsSize, 208, 19)) {
      d.flags |= ::quest_nd::kNdRecBankShort;
    }
    if (kind != ::quest_nd::kNdKindMark &&
        (range_short(vs_guest, vs_host, vs_host_bytes, kVertexConstantsSize, 8, 8) ||
         range_short(ps_guest, ps_host, ps_host_bytes, kPixelConstantsSize, 12, 4) ||
         range_short(ps_guest, ps_host, ps_host_bytes, kPixelConstantsSize, 208, 6) ||
         (kind == ::quest_nd::kNdKindSun &&
          (range_short(vs_guest, vs_host, vs_host_bytes, kVertexConstantsSize, 0, 64) ||
           range_short(ps_guest, ps_host, ps_host_bytes, kPixelConstantsSize, 0, 64))))) {
      d.flags |= ::quest_nd::kNdRecBankShort;
    }
  }

  // --- support (what the validator can replay) ---
  if (kind == ::quest_nd::kNdKindSun || kind == ::quest_nd::kNdKindLight ||
      kind == ::quest_nd::kNdKindAmb) {
    if (d.family == ::quest_nd::kNdFamUnknown) d.flags |= ::quest_nd::kNdRecUnsupportedPs;
  }
  if (kind == ::quest_nd::kNdKindLight &&
      !::quest_nd::NdVsKindSupported(::quest_nd::NdVsKind(d.vs_kind))) {
    d.flags |= ::quest_nd::kNdRecUnsupportedVs;
  }
  // Unknown shaders: noted here, logged once with the next 5 s log.
  const auto note_unknown = [&](const NativeShader* shader, bool vertex) {
    if (!shader || s.unknown.size() >= 256) return;
    const uint64_t key = shader->hash ^ (vertex ? 0x8000000000000000ull : 0);
    auto [it, inserted] = s.unknown.try_emplace(key);
    NdLightState::Unknown& unknown = it->second;
    if (inserted) {
      unknown.vertex = vertex;
      unknown.hash = shader->hash;
      unknown.file = std::string(NdShortName(shader->filename));
      unknown.role = uint32_t(command.lighting.role);
      unknown.selector = command.lighting.requested_selector;
    }
    ++unknown.count;
  };
  if (kind != ::quest_nd::kNdKindMark && d.family == ::quest_nd::kNdFamUnknown) note_unknown(ps, false);
  // VS hashes the table does not know (vs0 too: its hash is wanted for the table).
  if (d.vs_kind == ::quest_nd::kNdVsUnknown ||
      (d.vs_kind == ::quest_nd::kNdVs0 && ::quest_nd::NdVsKindOf(d.vs_hash) != ::quest_nd::kNdVs0)) {
    note_unknown(vs, true);
  }

  // --- light block (sun / mark / light; with amendment A3) ---
  if (kind != ::quest_nd::kNdKindAmb) {
    ::quest_nd::NdBlock* block =
        s.open_block >= 0 ? &slot.blocks[size_t(s.open_block)] : nullptr;
    bool start = !block || s.block_break;
    if (!start) {
      if (kind == ::quest_nd::kNdKindMark)
        start = block->depth_handle && d.depth_handle && d.depth_handle != block->depth_handle;
      else
        start = block->hdr_handle && d.hdr_handle && d.hdr_handle != block->hdr_handle;
    }
    if (start) {
      if (slot.blocks.size() < kNdMaxBlocks) {
        slot.blocks.emplace_back();
        s.open_block = int32_t(slot.blocks.size() - 1);
        block = &slot.blocks.back();
        block->first_command = block->last_command = uint32_t(command_index);
        block->depth_handle = d.depth_handle;
        block->width = width;
        block->height = height;
        block->is_reflection = d.is_reflection;
        block->eye_size = d.eye_size;
      } else {
        ++c.overflow;  // keeps adding to the last block
      }
      s.block_break = false;
      s.block_mark_occurrence = 0;
    }
    if (block) {
      // Only a sun / light defines the block's HDR (a mark's colour attachment
      // is a reuse borrow, or absent).
      if (kind != ::quest_nd::kNdKindMark && !block->hdr_handle && d.hdr_handle) {
        block->hdr_handle = d.hdr_handle;
        block->width = width;
        block->height = height;
        block->eye_size = d.eye_size;
        block->is_reflection = d.is_reflection;
        block->hdr_format_ok = d.hdr_format_ok;
      }
      if (!block->depth_handle && d.depth_handle) block->depth_handle = d.depth_handle;
      d.block = uint32_t(s.open_block);
    }
  }
  const uint64_t elapsed = NdNowNs() - start;
  c.cpu_ns += elapsed;
  s.agg.ns_bind += elapsed;
}

// nd_after_draw (NdObserveDraws): the draw command (and `count` - 1 draws merged
// into it) was recorded or not. Commits the pending record of this command.
void Gta4NativeGraphicsSystem::NdLightAfterDraws(const NativeCommand& command,
                                                 const NativeRenderingTarget& target,
                                                 size_t command_index, size_t count,
                                                 bool recorded) {
  (void)target;
  NdLightState& s = *nd_light_;
  if (!s.pending || s.pending_command != command_index) return;
  const uint64_t start = NdNowNs();
  ::quest_nd::NdFrameSlot& slot = *s.cur;
  ::quest_nd::NdCaptureCounters& c = slot.counters;
  const uint8_t kind = s.pending_kind;
  s.pending = false;
  // R1b D11: an in-place light record (the back of slot.lights) is committed by keeping it.
  ::quest_nd::NdLightRecord* inplace =
      s.pending_inplace && !slot.lights.empty() ? &slot.lights.back() : nullptr;
  s.pending_inplace = false;
  ::quest_nd::NdDrawCapture& d = inplace ? inplace->d : s.pd;
  if (count > 1) ++c.merged;  // only the first draw of a merged run is captured
  if (recorded) d.flags |= ::quest_nd::kNdRecRecorded;
  // R2 (nd_la.inc): a contribution drawn without its mark (no stencil test).
  if (kind == ::quest_nd::kNdKindLight && nd_la_contrib_ == &command && nd_la_nostencil_)
      [[unlikely]] {
    d.flags |= kNdRecLa;
    if (recorded) ++s.agg.la_lights;
  }
  ::quest_nd::NdBlock* block =
      d.block != 0xFFFFu && d.block < slot.blocks.size() ? &slot.blocks[d.block] : nullptr;

  // Blend / fixed state, once per distinct combination (bound draws, recorded or not).
  // D11: the packed words are compared with the last few combinations first
  // (marks and lights alternate; ~all draws hit), the hash set only on a miss.
  const std::array<uint64_t, 4> blend_words = {
      uint64_t(kind) | uint64_t(d.family) << 8 | uint64_t(d.vs_kind) << 16 |
          uint64_t(d.blend_enable) << 24 | uint64_t(d.write_mask) << 32,
      uint64_t(d.blend_control) | uint64_t(d.st_enable) << 32 | uint64_t(d.st_func) << 40 |
          uint64_t(d.st_ref) << 48 | uint64_t(d.st_mask) << 56,
      uint64_t(d.depth_enable) | uint64_t(d.depth_func) << 8 | uint64_t(d.depth_write) << 16 |
          uint64_t(d.cull) << 24 | uint64_t(d.alpha_test) << 32 | uint64_t(d.alpha_func) << 40 |
          uint64_t(d.a2c) << 48 | uint64_t(d.st_two_sided) << 56,
      uint64_t(d.ccw_func) | uint64_t(d.ccw_ref) << 8 | uint64_t(d.ccw_mask) << 16};
  bool blend_recent = false;
  for (uint32_t i = 0; i < s.blend_recent_count && !blend_recent; ++i)
    blend_recent = s.blend_recent[i] == blend_words;
  if (!blend_recent) {
    s.blend_recent[s.blend_recent_next] = blend_words;
    s.blend_recent_next = (s.blend_recent_next + 1) % NdLightState::kBlendRecent;
    s.blend_recent_count = std::min<uint32_t>(s.blend_recent_count + 1, NdLightState::kBlendRecent);
  }
  if (!blend_recent && s.blend_logged.size() < 256) {
    uint64_t key = NdMix(0xB1, blend_words[0]);
    key = NdMix(key, blend_words[1]);
    key = NdMix(key, blend_words[2]);
    key = NdMix(key, blend_words[3]);
    if (s.blend_logged.insert(key).second) {
      NdLog(fmt::format(
          "nd-light blend fam={} vs={} enable={} color={},{},{} alpha={},{},{} mask={:X} "
          "cmode={}{}{}{} stencil={},{},{},{} depth={},{} cull={} alpha_test={} a2c={} kind={} "
          "ccw={},{},{},{} write={} alpha_func={}",
          ::quest_nd::NdFamilyName(d.family), ::quest_nd::NdVsKindName(d.vs_kind), d.blend_enable,
          d.blend_factors[0], d.blend_factors[1], d.blend_factors[2], d.blend_factors[3],
          d.blend_factors[4], d.blend_factors[5], d.write_mask, d.cmode[0], d.cmode[1], d.cmode[2],
          d.cmode[3], d.st_enable, d.st_func, d.st_ref, d.st_mask, d.depth_enable, d.depth_func,
          d.cull, d.alpha_test, d.a2c, NdRecordKindName(kind), d.st_two_sided, d.ccw_func,
          d.ccw_ref, d.ccw_mask, d.depth_write, d.alpha_func));
    }
  }

  if (kind == ::quest_nd::kNdKindMark) {
    if (slot.marks.size() < ::quest_nd::kNdMaxMarks) {
      ::quest_nd::NdMarkRecord& mark = slot.marks.emplace_back();
      mark.command_index = d.command_index;
      mark.seq = d.seq;
      mark.block = d.block;
      mark.occurrence_id = d.occurrence_id;
      mark.record_address = d.record_address;
      mark.recorded = recorded ? 1 : 0;
      mark.vs_kind = d.vs_kind;
      mark.colour_writes = d.write_mask;
      mark.depth_handle = d.depth_handle;
      mark.vs_hash = d.vs_hash;
    } else {
      ++c.overflow;
    }
    if (recorded) {
      ++c.recorded;
      ++c.rec_kind[kind - 1];
      s.block_mark_occurrence = d.occurrence_id;
      if (block) {
        ++block->marks;
        block->last_command = d.command_index;
      }
    } else {
      ++c.rejected;
    }
    const uint64_t elapsed = NdNowNs() - start;
    c.cpu_ns += elapsed;
    s.agg.ns_after += elapsed;
    return;
  }
  if (!recorded) {
    ++c.rejected;
    if (inplace) slot.lights.pop_back();  // R1b D11: not recorded, not kept
    const uint64_t elapsed = NdNowNs() - start;
    c.cpu_ns += elapsed;
    s.agg.ns_after += elapsed;
    return;
  }
  ++c.recorded;
  ++c.rec_kind[kind - 1];
  if (block) block->last_command = d.command_index;
  switch (kind) {
    case ::quest_nd::kNdKindSun: {
      if (slot.suns.size() >= ::quest_nd::kNdMaxSuns) {
        ++c.overflow;
        break;
      }
      ::quest_nd::NdSunRecord& sun = slot.suns.emplace_back();
      sun.d = d;
      if (!(d.flags & ::quest_nd::kNdRecRegsLight)) {  // D11: banks copied on O-V frames only
        std::memcpy(sun.vs_c0_63, s.sun_vs.data(), sizeof(sun.vs_c0_63));
        std::memcpy(sun.ps_c0_63, s.sun_ps.data(), sizeof(sun.ps_c0_63));
      }
      if (block) ++block->suns;
      break;
    }
    case ::quest_nd::kNdKindLight: {
      // Pairing (LS IsSameLocalLightOccurrence): the block's last recorded mark
      // has this contribution's occurrence; stencil-free contributions pair.
      // R2: a mark nd_la.inc dropped pairs its contribution as a recorded one would.
      if (!d.stencil_setup_expected ||
          (d.occurrence_id && (d.occurrence_id == s.block_mark_occurrence ||
                               d.occurrence_id == s.la_mark_occurrence))) {
        ++c.paired;
      } else {
        ++c.unpaired;
      }
      const ::quest_nd::NdGuestLightRecord& guest = inplace ? inplace->guest : s.pguest;
      if (guest.valid) {
        ++(guest.in_list ? c.in_list : c.not_in_list);
        c.stale += guest.stale;
        // VS c[b+1].xyz = position, c[b+4].x = radius (vs3 b = 208, vs6 b = 215).
        const uint32_t base = ::quest_nd::NdVsBase(::quest_nd::NdVsKind(d.vs_kind));
        if (base >= 208 && base + 4 <= 226) {
          const uint32_t p = (base + 1 - 208) * 4;
          uint32_t worst = 0;
          for (uint32_t i = 0; i < 3; ++i)
            worst = std::max(worst, NdCompareGuest(d.vs_light[p + i], guest.position[i]));
          ++(worst == 0 ? c.pos_exact : worst == 1 ? c.pos_close : c.pos_bad);
          const uint32_t radius = NdCompareGuest(d.vs_light[(base + 4 - 208) * 4], guest.radius);
          ++(radius == 0 ? c.rad_exact : radius == 1 ? c.rad_close : c.rad_bad);
        }
      }
      if (inplace) {  // R1b D11: already in slot.lights
        if (block) ++block->lights;
        break;
      }
      if (slot.lights.size() >= ::quest_nd::kNdMaxLights) {
        ++c.overflow;
        break;
      }
      ::quest_nd::NdLightRecord& light = slot.lights.emplace_back();
      light.d = d;
      light.guest = guest;
      if (block) ++block->lights;
      break;
    }
    default: {
      if (slot.ambient.size() >= ::quest_nd::kNdMaxAmb) {
        ++c.overflow;
        break;
      }
      ::quest_nd::NdAmbVolRecord& amb = slot.ambient.emplace_back();
      amb.d = d;
      amb.guest = s.pguest;
      break;
    }
  }
  const uint64_t elapsed = NdNowNs() - start;
  c.cpu_ns += elapsed;
  s.agg.ns_after += elapsed;
}
