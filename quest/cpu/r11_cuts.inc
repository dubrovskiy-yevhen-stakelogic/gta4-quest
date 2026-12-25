// Renderer glue of the first recorder CPU cuts. Included by graphics_system.cpp inside
// rex::graphics::gta4_native right after cpu/cpu_buckets.inc (it uses QcpuLogLines / the tap latch
// there). Std-only parts: quest/cpu/r11_cuts.h, quest/stereo/r11_view_dedup.h; host test
// quest/cpu/tests/r11_cuts_tests.cpp.
//
// gta4_quest_r11 (hot reload, latched per recorded frame; 0 = every path as before):
//   1  (a) dynamic state persists across pipeline binds: NativeDrawStateCache::UpdatePipeline keeps the
//      viewport / scissor / depth-bias / stencil / blend trackers when the previous cache-bound pipeline
//      and the new one both declare the 7 dynamic states (every GetOrCreateDrawPipeline pipeline), so an
//      equal value is not emitted again after a pipeline change (counters: dyn_after_pipe = dyn_calls).
//   2  (b1) shared constants: identity -> arena reservation through a direct array per arena slot
//      (quest_r11::SharedSlotMap, generation-tagged) instead of FrameConstantArenaIndex::Find; a
//      fresh identity (inserted by this very ResolveSharedIdentity) skips the probe that must miss.
//   4  (b3) a new shared block is written by plain copy (no compare-upload reads of the old bytes).
//   8  (3) NoteSampledViews: the dead-image consumption de-duplicated in the stereo layer (same views
//      as the last consuming call of the frame; a 4096-slot (view, frame) table) -- stereo_tape.cpp.
// gta4_quest_r11_check (hot reload; the same bits; costs CPU: never with fps):
//   1  every BindCommonDrawState draw that is not deferring: the cache's dynamic values against the
//      stereo layer's live state of the command buffer (quest_stereo::GetLiveDynamic: what really went
//      in, every path) -> dyn_bad (must be 0); the live pipeline before the bind against the cache's
//      -> dyn_extbind (a bind behind the cache); every 64th checked draw a perturbed expectation must
//      be detected -> dyn_ctl / dyn_ctl_seen (equal, > 0).
//   2  every bit-2 lookup is also probed (FindFrameConstantBuffer) and compared -> sh_bad (must be 0;
//      the probe's answer is used); a fresh identity's probe must miss.
//   8  every de-duplicated view is looked up under the lock: its image must carry this frame's stamp
//      -> nv_bad (must be 0; stamped if not).
// The O5 stream oracle of bit 1: gta4_quest_r11_tap >= 2 with bit 1: after a draw whose pipeline
// changed, the dry side of the dual-run re-emits all dynamic state from the cache (the old path) and
// the pair is expected kL1Dyn (L1 differs only in kind "dynamic", L2 / L2s equal); the tap's
// vkCmdBindPipeline invalidates the dynamic values a bound pipeline declares static (cmd_tap.cpp), so
// an elision across such a bind changes L2. Bits 2 / 4 / 8 change no Vulkan call: the plain pairs
// (kEqual) cover them.
// Line "GTA4CPU r11 frames=300 bits= check= <counters> nv_* check_verdict=" every 300 recorded frames
// while either cvar is non-zero (quest_r11::FormatLine).
REXCVAR_DEFINE_UINT32(gta4_quest_r11, 15, "GTA IV/Graphics/Native Renderer",
                      "R11 recorder CPU cuts (bits): 1 = dynamic state persists across all-dynamic "
                      "pipeline binds, 2 = shared-constant identity map (no arena probe), 4 = new shared "
                      "blocks written without compare, 8 = NoteSampledViews de-duplicated (stereo layer). Default 15 (recorder -2.2, worker -1.7, title -2.4 ms/frame)")
    .range(0, 15)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_r11_check, 0, "GTA IV/Graphics/Native Renderer",
                      "R11 self-checks of the gta4_quest_r11 bits (same bits; costs CPU): 1 = cache vs "
                      "the stereo layer's live dynamic state + controls, 2 = identity map vs the arena probe, "
                      "8 = de-duplicated views re-verified under the lock")
    .range(0, 15)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
uint32_t g_r11 = 0;        // recorder latch (R11Latch, every recorded frame)
uint32_t g_r11_check = 0;  // recorder latch
uint32_t g_r11_sent = UINT32_MAX;  // the (bits, check) last given to the stereo layer
quest_r11::Window g_r11_window;
uint32_t g_r11_dyn_ctl_phase = 0;
uint32_t g_r11_dumps = 0;
bool g_r11_dyn_reemit = false;  // this draw's pipeline changed with the dynamic trackers kept (bit 1)
std::vector<quest_r11::SharedSlotMap> g_r11_shared;  // per frame-constant arena slot (recorder thread)

inline void R11Count(quest_r11::Counter c, uint64_t n = 1) { g_r11_window.c[c] += n; }
inline void R11ViewNow(uint64_t* out) {
#if REX_PLATFORM_ANDROID
  quest_stereo::R11ViewTotals(out);
#else
  for (uint32_t i = 0; i < quest_r11::kVCount; ++i) out[i] = 0;
#endif
}
// FrameRecorderMain, every frame (QcpuRecFrameBegin): the bits of this frame.
void R11Latch() {
  const uint32_t bits = REXCVAR_GET(gta4_quest_r11) & quest_r11::kAllBits;
  const uint32_t check = REXCVAR_GET(gta4_quest_r11_check) & quest_r11::kAllBits;
  if (bits != g_r11 || check != g_r11_check) [[unlikely]] {
    g_r11_window = {};  // a new window on any change (counts of another setting must not mix)
    R11ViewNow(g_r11_window.v0);
  }
  g_r11 = bits;
  g_r11_check = check;
  const uint32_t sent = bits | (check << 8);
  if (sent != g_r11_sent) [[unlikely]] {
#if REX_PLATFORM_ANDROID
    quest_stereo::SetR11Flags(bits, check);
#endif
    g_r11_sent = sent;
  }
}
// FrameRecorderMain, end of the iteration (QcpuRecFrameEnd): the line every 300 frames.
void R11EndFrame() {
  if (!(g_r11 | g_r11_check)) [[likely]] return;
  if (++g_r11_window.frames < kQcpuLogFrames) return;
  uint64_t now[quest_r11::kVCount];
  R11ViewNow(now);
  QcpuLogLines({quest_r11::FormatLine(g_r11_window, g_r11, g_r11_check, now)});
  g_r11_window = {};
  std::memcpy(g_r11_window.v0, now, sizeof(now));
}
// Arenas destroyed (DestroyNativeFrameConstantArenas): their generations restart at 1.
void R11SharedForgetAll() { g_r11_shared.clear(); }

// (b1) A hit of the identity map: the allocation as FindFrameConstantBuffer builds it (same checks).
template <class Arena, class Allocation>
bool R11SharedFind(const Arena& arena, uint32_t slot, uint64_t identity, Allocation& allocation) {
  if (slot >= g_r11_shared.size()) return false;
  uint64_t offset = 0, size = 0;
  if (!g_r11_shared[slot].Find(arena.quest_compact_generation, identity, offset, size)) return false;
  if (!arena.storage.buffer || !arena.storage.mapping || !arena.storage.device_address ||
      offset > arena.storage.capacity || size > arena.storage.capacity - offset ||
      offset > std::numeric_limits<VkDeviceAddress>::max() - arena.storage.device_address)
    return false;
  allocation.buffer = arena.storage.buffer;
  allocation.offset = VkDeviceSize(offset);
  allocation.device_address = arena.storage.device_address + offset;
  allocation.mapping = arena.storage.mapping + offset;
  allocation.host_data = allocation.mapping;
  return true;
}
template <class Arena>
void R11SharedNote(const Arena& arena, uint32_t slot, uint64_t identity, uint64_t offset, uint64_t size) {
  if (slot >= g_r11_shared.size()) g_r11_shared.resize(size_t(slot) + 1);
  g_r11_shared[slot].Note(arena.quest_compact_generation, identity, offset, size);
}

// (a) The cache's dynamic values in quest_r11::DynValues form.
template <class Cache>
quest_r11::DynValues R11CacheDyn(const Cache& c) {
  quest_r11::DynValues v;
  if (const auto& x = c.last_viewport()) {
    v.have |= quest_r11::kDvViewport;
    for (int i = 0; i < 6; ++i) v.viewport[i] = (*x)[i];
  }
  if (const auto& x = c.last_scissor()) {
    v.have |= quest_r11::kDvScissor;
    for (int i = 0; i < 4; ++i) v.scissor[i] = (*x)[i];
  }
  if (const auto& x = c.last_depth_bias()) {
    v.have |= quest_r11::kDvBias;
    for (int i = 0; i < 3; ++i) v.bias[i] = (*x)[i];
  }
  if (const auto& x = c.last_stencil()) {
    v.have |= quest_r11::kDvStencil;
    for (int i = 0; i < 6; ++i) v.stencil[i] = (*x)[i];
  }
  if (const auto& x = c.last_blend_constants()) {
    v.have |= quest_r11::kDvBlend;
    for (int i = 0; i < 4; ++i) v.blend[i] = (*x)[i];
  }
  return v;
}
#if REX_PLATFORM_ANDROID
// The stereo layer's live state in the cache's layout (stencil: a face never set leaves the group out).
inline quest_r11::DynValues R11LiveDyn(const quest_stereo::LiveDynamic& l) {
  quest_r11::DynValues v;
  if (l.valid & 1) {
    v.have |= quest_r11::kDvViewport;
    for (int i = 0; i < 6; ++i) v.viewport[i] = std::bit_cast<uint32_t>(l.viewport[i]);
  }
  if (l.valid & 2) {
    v.have |= quest_r11::kDvScissor;
    for (int i = 0; i < 4; ++i) v.scissor[i] = l.scissor[i];
  }
  if (l.valid & 4) {
    v.have |= quest_r11::kDvBias;
    for (int i = 0; i < 3; ++i) v.bias[i] = std::bit_cast<uint32_t>(l.bias[i]);
  }
  if (l.valid & 8) {
    v.have |= quest_r11::kDvBlend;
    for (int i = 0; i < 4; ++i) v.blend[i] = std::bit_cast<uint32_t>(l.blend[i]);
  }
  bool stencil = true;
  for (int f = 0; f < 2; ++f)
    stencil = stencil && l.stencil_ref[f] >= 0 && l.stencil_compare[f] >= 0 && l.stencil_write[f] >= 0;
  if (stencil) {
    v.have |= quest_r11::kDvStencil;
    for (int f = 0; f < 2; ++f) {
      v.stencil[f * 3 + 0] = uint32_t(l.stencil_ref[f]);
      v.stencil[f * 3 + 1] = uint32_t(l.stencil_compare[f]);
      v.stencil[f * 3 + 2] = uint32_t(l.stencil_write[f]);
    }
  }
  return v;
}
#endif
// Check bit 1, before the pipeline update: the live pipeline must be the one the cache bound last.
template <class Cache>
void R11CheckDynBefore(VkCommandBuffer command_buffer, const Cache& cache) {
#if REX_PLATFORM_ANDROID
  quest_stereo::LiveDynamic live;
  if (!quest_stereo::GetLiveDynamic(command_buffer, &live)) return;
  const auto& last = cache.last_pipeline();
  if (last && *last != live.pipeline) R11Count(quest_r11::kCDynExtBind);
#else
  (void)command_buffer;
  (void)cache;
#endif
}
// Check bit 1, after the dynamic-state emission of a draw: the cache's values = the live state.
template <class Cache>
void R11CheckDynAfter(VkCommandBuffer command_buffer, const Cache& cache, uint32_t frame, uint64_t command_index) {
#if REX_PLATFORM_ANDROID
  quest_stereo::LiveDynamic live;
  if (!quest_stereo::GetLiveDynamic(command_buffer, &live)) {
    R11Count(quest_r11::kCDynUnverified);
    return;
  }
  const quest_r11::DynValues expect = R11CacheDyn(cache);
  const quest_r11::DynValues have = R11LiveDyn(live);
  R11Count(quest_r11::kCDynChecked);
  const uint32_t bad = quest_r11::DynMismatch(expect, have);
  if (bad) {
    R11Count(quest_r11::kCDynBad);
    if (g_r11_dumps < 16) {
      ++g_r11_dumps;
      QcpuLogLines({fmt::format("GTA4CPU r11 DYN-MISMATCH frame={} cmd={} groups={:#x} bits={} have={:#x}/{:#x}", frame,
                                command_index, bad, g_r11, expect.have, have.have)});
    }
  }
  // Negative control: a perturbed expectation (viewport x, else scissor x) must be detected.
  if (++g_r11_dyn_ctl_phase >= 64 && (expect.have & (quest_r11::kDvViewport | quest_r11::kDvScissor))) {
    g_r11_dyn_ctl_phase = 0;
    quest_r11::DynValues wrong = expect;
    if (wrong.have & quest_r11::kDvViewport) wrong.viewport[0] ^= 1u;
    else wrong.scissor[0] += 1;
    R11Count(quest_r11::kCDynCtl);
    if (quest_r11::DynMismatch(wrong, have)) R11Count(quest_r11::kCDynCtlSeen);
  }
#else
  (void)command_buffer;
  (void)cache;
  (void)frame;
  (void)command_index;
#endif
}
}  // namespace
