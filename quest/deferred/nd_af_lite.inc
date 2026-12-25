// R7 v2 A-full earlier: the LITE live path (gta4_quest_nd_runs_lean bits 128 worker / 256
// recorder). Part of quest/deferred (included by nd_af_block.inc after nd_af_lean.inc, inside
// rex::graphics::gta4_native). The std-only parts (exact memo, direct record / prefix writers, the
// L_sh fill, counters) are nd_af_lite.h (host test nd_af_lite_tests.cpp). Users: nd_af_runs.inc
// (worker, look-ahead facts), nd_af_block.inc (feed facts), nd_af_head.inc (head proof L_sh),
// nd_af_cpu.inc (af-cpu "lite:" counters).
// Off (bits clear, the default): every user tests one bit and runs the earlier code.

namespace {
// ---- run-key hashes from an exact memo (bits 128 / 256) ----
// Every input of nd_masks.inc NdFactsTargetHash / NdFactsCoreHash as the very words they hash:
// the VS / PS hashes, the declaration content hash (0 without one), the depth and colour target
// words (handle << 32 | format), every stream stride, the primitive and the fixed state byte for
// byte with stencil_reference / back_stencil_reference zeroed (not hashed: NdFixedHashWithoutRefs).
// Equal bytes => equal hash inputs => equal hashes; a key built for one command is zeroed first
// (padding included), so the comparison is deterministic (a differing padding byte can only
// miss). Templated on the command type (the GS types are nested, private).
template <typename Command>
struct NdAfCoreKey {
  using State = std::remove_cvref_t<decltype(*std::declval<const Command&>().pipeline_state.get())>;
  using Fixed = std::remove_cvref_t<decltype(std::declval<const Command&>().fixed_function_state)>;
  static constexpr size_t kRts = std::tuple_size_v<decltype(State::render_targets)>;
  static constexpr size_t kStreams = std::tuple_size_v<decltype(State::vertex_streams)>;
  uint64_t words[4 + kRts];  // vs hash, ps hash, declaration hash, depth word, colour words
  uint32_t strides[kStreams];
  uint32_t prim;
  uint32_t pad;
  unsigned char fixed[sizeof(Fixed)];
};

template <typename Command>
void NdAfCoreKeyFill(NdAfCoreKey<Command>& k, const Command& command, const NdDrawFacts& f) {
  using Key = NdAfCoreKey<Command>;
  using Fixed = typename Key::Fixed;
  std::memset(&k, 0, sizeof(k));
  const auto& state = *command.pipeline_state.get();
  k.words[0] = f.vs_hash;
  k.words[1] = f.ps_hash;
  k.words[2] = state.vertex_declaration_resource ? state.vertex_declaration_resource->content_hash : 0;
  k.words[3] = uint64_t(state.depth_stencil.handle) << 32 | state.depth_stencil.format;
  for (size_t i = 0; i < Key::kRts; ++i)
    k.words[4 + i] = uint64_t(state.render_targets[i].handle) << 32 | state.render_targets[i].format;
  for (size_t i = 0; i < Key::kStreams; ++i) k.strides[i] = state.vertex_streams[i].stride;
  k.prim = f.prim;
  std::memcpy(k.fixed, &command.fixed_function_state, sizeof(Fixed));
  std::memset(k.fixed + offsetof(Fixed, stencil_reference), 0, sizeof(uint32_t));
  std::memset(k.fixed + offsetof(Fixed, back_stencil_reference), 0, sizeof(uint32_t));
  // the padding after the two bools (the struct's only padding: every other field is 4-byte) is
  // not hashed -- zeroed so a command whose fixed state was built field by field (lean
  // expansions: indeterminate padding) still hits. Exactness unchanged (bytes the hash does not
  // read).
  constexpr size_t kGapBegin = offsetof(Fixed, depth_bias_representable) + sizeof(bool);
  constexpr size_t kGapEnd = offsetof(Fixed, color_write_mask);
  static_assert(offsetof(Fixed, depth_bias_representable) == offsetof(Fixed, depth_bias_enable) + sizeof(bool) &&
                kGapBegin <= kGapEnd && kGapEnd - kGapBegin < 4);
  std::memset(k.fixed + kGapBegin, 0, kGapEnd - kGapBegin);
}

// One memo per thread role: 0 the recorder (feed + look-ahead), 1 the render worker, 2 the render worker's
// draws that are not A-full X (R11 R1 only: kept apart so they never evict the X runs' entry).
template <typename Command>
NdAfLiteMemo<sizeof(NdAfCoreKey<Command>)>& NdAfCoreMemo(uint32_t role) {
  static NdAfLiteMemo<sizeof(NdAfCoreKey<Command>)> memo[3];
  return memo[role < 3 ? role : 0u];
}

// NdFactsOf(command, false) + this = NdFactsOf(command) except texset (0: the A-full X link --
// the only key of the feed, the look-ahead and the worker -- never reads it). `role` picks the
// memo; returns true on a memo hit.
template <typename Command>
bool NdAfLiteHashes(const Command& command, NdDrawFacts& f, uint32_t role) {
  const auto* state = command.pipeline_state.get();
  if (!state) return false;  // NdFactsOf: no state, no hashes (target / core / ref stay 0)
  NdAfCoreKey<Command> k;
  NdAfCoreKeyFill(k, command, f);
  auto& memo = NdAfCoreMemo<Command>(role);
  const bool hit = memo.Find(&k, f.target, f.core);
  if (!hit) {
    f.target = NdFactsTargetHash(*state);
    f.core = NdFactsCoreHash(*state, command.fixed_function_state, f.vs_hash, f.ps_hash, f.prim);
    memo.Put(&k, f.target, f.core);
  }
  const auto& fixed = command.fixed_function_state;
  f.ref = (fixed.stencil_reference & 0xFFu) | (fixed.back_stencil_reference & 0xFFu) << 8;
  return hit;
}

// ---- R11 R1 (gta4_quest_r112 bit 8): the worker's facts in the command ----
static_assert(sizeof(NdDrawFacts) <= 192 && alignof(NdDrawFacts) <= 8 && std::is_trivially_copyable_v<NdDrawFacts>);
// Every field (padding excluded) equal.
inline bool NdFactsSame(const NdDrawFacts& a, const NdDrawFacts& b) {
  return a.ok == b.ok && a.indexed == b.indexed && a.host_list == b.host_list && a.restart == b.restart &&
         a.index32 == b.index32 && a.prim == b.prim && a.start == b.start && a.count == b.count &&
         a.base_vertex == b.base_vertex && a.target == b.target && a.core == b.core && a.ref == b.ref &&
         a.texset == b.texset && a.vs_hash == b.vs_hash && a.ps_hash == b.ps_hash && a.vs_read == b.vs_read &&
         a.ps_read == b.ps_read && a.vs_changed == b.vs_changed && a.ps_changed == b.ps_changed &&
         a.vs_dirty == b.vs_dirty && a.ps_dirty == b.ps_dirty && a.mask_flags == b.mask_flags &&
         a.family == b.family && a.refuse == b.refuse && a.ps_dynamic == b.ps_dynamic && a.v_ps == b.v_ps &&
         a.l_ps == b.l_ps && a.l_sh == b.l_sh && a.regs == b.regs && a.afx_refuse == b.afx_refuse &&
         a.isolated == b.isolated && a.page == b.page && a.shared_rest == b.shared_rest &&
         a.shared_bytes_rest == b.shared_bytes_rest;
}
// Worker (NdAfWorkerWrite, lite): the facts as the recorder's lite NdAfRecorderFacts computes them
// (NdFactsOf(command, false) + the run-key hashes of the same exact memo, role 1), stamped with the
// dyn_m0 latch `m0` NdFactsOf read -- unless the latch moved meanwhile (then no stamp: computed later).
template <typename Command>
void NdR112StoreFacts(Command& command, NdDrawFacts f, bool hashes_done, bool m0) {
  if (!hashes_done) NdAfLiteHashes(command, f, 2);  // (role 2: the X draws' memo entry stays)
  if (g_nd_afx_dyn_m0.load(std::memory_order_relaxed) != m0) {
    command.nd_facts_stamp = 0;
    return;
  }
  std::memcpy(command.nd_facts_box, &f, sizeof(f));
  command.nd_facts_owner = &command;
  command.nd_facts_stamp = uint8_t(1u | (m0 ? 2u : 0u));
  R112Count(quest_r112::kFxStamped);
}

// The facts of the feed / the look-ahead (recorder): full or lite (bit 256).
template <typename Command>
NdDrawFacts NdAfRecorderFacts(const Command& command, bool lite) {
  if (!lite) return NdFactsOf(command);
  // R11 R1 (bit 8): the worker's copy when its stamp matches this thread's dyn_m0 latch; `page` and
  // `isolated` again from the command (descriptor_page / copy: PrepareFrameTextures, and
  // temporal_scene_binding: PrepareTemporalFrame, write them on this thread after the worker). Check 8:
  // recomputed, compared field by field, the recomputation used.
  if (g_r112 & quest_r112::kWorkerFacts) {
    const uint8_t want = uint8_t(1u | (g_nd_afx_dyn_m0.load(std::memory_order_relaxed) ? 2u : 0u));
    if (command.nd_facts_stamp == want && command.nd_facts_owner == &command) [[likely]] {
      NdDrawFacts f;
      std::memcpy(&f, command.nd_facts_box, sizeof(f));
      f.page = uint64_t(command.descriptor_page) << 32 | uint32_t(command.descriptor_copy);
      // `isolated` again too -- temporal_scene_binding is written on this thread
      // (PrepareTemporalFrame) after the worker took its facts.
      f.isolated = NdFactsIsolatedOf(command);
      if (!(g_r112_check & quest_r112::kWorkerFacts)) [[likely]] {
        R112Count(quest_r112::kFxUsed);
        return f;
      }
      NdDrawFacts g = NdFactsOf(command, false);
      NdAfLiteHashes(command, g, 0);
      R112Count(quest_r112::kFxChecked);
      if (!NdFactsSame(f, g)) R112Count(quest_r112::kFxBad);
      // Negative control: a copy that differs in one run-key word must compare different (a comparison
      // that always says "same" fails the verdict instead of passing it).
      NdDrawFacts control = f;
      control.core ^= 1;
      if (NdFactsSame(control, g) == NdFactsSame(f, g)) R112Count(quest_r112::kFxBad);
      return g;
    }
    R112Count(quest_r112::kFxMiss);
  }
  NdDrawFacts f = NdFactsOf(command, false);
  if (NdAfLiteHashes(command, f, 0)) ++g_nd_af_lite_counts.r_core_hit;
  else ++g_nd_af_lite_counts.r_core_miss;
  return f;
}

// ---- head proof L_sh (bit 256) ----
// A NativeSharedConstants zeroed and value-initialised once (recorder thread); NdAfLshFill
// rewrites the same L_sh fields on every use, so its bytes equal NdAfLshBytes' fresh block.
NativeSharedConstants& NdAfLshScratch() {
  alignas(NativeSharedConstants) static unsigned char storage[sizeof(NativeSharedConstants)];
  static NativeSharedConstants* block = [] {
    std::memset(storage, 0, sizeof(storage));
    return new (storage) NativeSharedConstants{};
  }();
  return *block;
}

// The L_sh slots of record q from the command's index arrays and `lod_bits` (= NdAfLshBytes +
// NdAfWriteSlots(bank 2) of the earlier proof, without the per-member zero / init / copy).
template <typename Command>
void NdAfLshSlotsLite(uint8_t* window, uint32_t q, const std::vector<NdAfSlotSrc>& list, const Command& command,
                      const uint32_t* lod_bits) {
  NativeSharedConstants& block = NdAfLshScratch();
  NdAfLshFill(block, command.texture_descriptor_indices, command.sampler_descriptor_indices, lod_bits,
              kShaderTextureCount);
  NdAfWriteSlots(window, q, list, 2, reinterpret_cast<const uint8_t*>(&block), uint32_t(sizeof(block)));
}
}  // namespace
