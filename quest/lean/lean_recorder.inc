// Recorder fast paths keyed by the QuestDrawKey LeanIds the producer attaches to
// commands (P2/P3: expanded lean draws always, old-path draws while gta4_quest_lean
// is on).
//
// Included by graphics_system.cpp inside namespace rex::graphics::gta4_native,
// after lean_builder.inc (member definitions of Gta4NativeGraphicsSystem).
// Recorder side only: every table here is owned by the recorder thread (the
// worker's prewarm lookups never reach P4b: prewarm gates it off). Nothing in
// it is shared with the producer.
//
// P4a-0 gta4_quest_reuse_sampled_views (0/1): in the paged descriptor mode the
//   in-frame binding reuse of PrepareFrameTextures copies the source draw's
//   quest_sampled_views (it never did: reuse hits noted null views to
//   quest_stereo NoteSampledViews -- dead-skip / flow / read taint). A
//   behaviour change of the stereo bookkeeping, so its own A/B. O8 'views'
//   (lean_stats.inc) now hashes the canonical binding (the page slot's lifetime
//   and views, its VkSampler) instead of page-local indices. P4a modes 1 and 2
//   imply it (every draw of such a walk notes its real views, and O4 compares
//   them strictly), so the CPU baseline of a P4a A/B is mode 0 with
//   gta4_quest_reuse_sampled_views=1.
//
// P4a gta4_quest_lean_bindings (0 off, 1 compare, 2 use): prepared texture
//   bindings once per (texset id, resolve-swap interval) inside a walk, and
//   across frames for static sets (immutable colour textures). Mode 2: an
//   in-frame hit copies the source draw's bindings (only from the planner's
//   current page in paged mode, so VkPlay does not alternate pages); a
//   cross-frame hit runs the per-image protocol (prepared_image) for each
//   stage, verifies image identity, descriptor lifetime, view and sampler (and
//   the live stable slots), then assigns working-set slots for the used stages
//   only. Anything else falls back to the old path, which is then observed and
//   inserted. Mode 1: the old path decides for every keyed draw; afterwards the
//   prediction mode 2 would have made is compared with it (O4: realization,
//   masks, canonical slots, views) -- find-only lookups, no side effects.
//   Mode 2 with gta4_validate_native_hot_caches: every hit's applied result is
//   compared with the same predictors (self-check, into the same O4 counts),
//   which closes the loop (mode 1: predictor == old path; self-check: applied
//   result == predictor), plus the binding-id contract on in-frame hits.
//   Dynamic sets (GPU-produced / packed / reflection / swapped / > 8 stages)
//   never get a cross-frame part and stay in the per-frame pages (the Adreno
//   sticky-slot rule: the descriptors written and the slots written are those
//   of the old path).
//
// P4a-1 gta4_quest_sparse_assign (0 off, 1 compare, 2 sparse): the paged
//   working-set assignment over the stages with a non-null key (old memo and
//   full paths too). Mode 2 needs NativeDescriptorWorkingSet::AssignSparse
//   (native_working_set.h, outside this change: see the P4a-1 patch); without
//   it the full assignment runs and the p4a line says "full". Mode 1 checks the
//   full assignment against read-only lookups of the planner's current page.
//
// P4b gta4_quest_lean_pipeline (0 off, 1 compare, 2 use): VkPipeline by
//   (material id, fixed id, context id, draw word) across frames, around the
//   old lookup (GetOrCreateDrawPipelineCore). Mode 1 compares a hit with the
//   old result (O4), mode 2 returns a hit directly. The cold-tail key is read
//   only while the mode is on (P4b-0 stays perf-neutral at 0).
//
// Logcat GTA4Lean every ~5 s while a mode is on: "p4a:" and "p4b:" lines,
// verdict FAIL after any O4 mismatch of the session.

REXCVAR_DEFINE_BOOL(gta4_quest_reuse_sampled_views, false, "GTA IV/Graphics/Native Renderer",
                    "P4a-0: in the paged descriptor mode an in-frame binding reuse also "
                    "copies the source draw's sampled image views (stereo NoteSampledViews: "
                    "dead-skip / flow / read taint); off = old behaviour (null views on reuse "
                    "hits). Read per PrepareFrameTextures")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_lean_bindings, 0, "GTA IV/Graphics/Native Renderer",
                      "P4a: prepared texture bindings per texture-set LeanId (in a frame per "
                      "resolve-swap interval, across frames for static sets): 0 off, 1 compare "
                      "(O4, the old path decides; logcat GTA4Lean p4a), 2 use. Indexed backend, "
                      "keyed draws; latched per PrepareFrameTextures")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_sparse_assign, 0, "GTA IV/Graphics/Native Renderer",
                      "P4a-1: paged working-set assignment over the stages with a non-null "
                      "key: 0 off (all 26 stages), 1 compare (full assignment checked against "
                      "read-only lookups), 2 sparse (needs NativeDescriptorWorkingSet::"
                      "AssignSparse, else the full assignment). Latched per PrepareFrameTextures")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_lean_pipeline, 0, "GTA IV/Graphics/Native Renderer",
                      "P4b: VkPipeline by (material, fixed, rendering context, primitive/"
                      "restart/stride/type) across frames: 0 off, 1 compare (O4, the old lookup "
                      "decides; logcat GTA4Lean p4b), 2 use. Latched per recorded frame")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {

// Recorder counts of P4a (quest_lean_bind_counts_), flushed by the report.
enum QuestLeanBindCount : size_t {
  kQuestLeanBindWalks,       // walks with the mode on
  kQuestLeanBindKeyed,       // keyed draws through the gates
  kQuestLeanBindInFrame,     // in-frame hits (mode 1: would-hit)
  kQuestLeanBindCrossFrame,  // cross-frame hits (mode 1: would-hit)
  kQuestLeanBindFallbacks,   // keyed draws the old path prepared (mode 1: would-miss)
  kQuestLeanBindDemoted,     // in-frame candidate on another page (mode 2: tried cross-frame)
  kQuestLeanBindMissFirst,
  kQuestLeanBindMissAbsent = kQuestLeanBindMissFirst,
  kQuestLeanBindMissMask,
  kQuestLeanBindMissGuard,
  kQuestLeanBindMissInterval,
  kQuestLeanBindMissNoXf,
  kQuestLeanBindMissMode,
  kQuestLeanBindMissPolicy,
  kQuestLeanBindMissImage,
  kQuestLeanBindMissLifetime,
  kQuestLeanBindMissSlot,
  kQuestLeanBindMissLast = kQuestLeanBindMissSlot,
  kQuestLeanBindObserved,        // old-path results observed
  kQuestLeanBindObservedFailed,  // ... failed / not indexed (nothing recorded)
  kQuestLeanBindXfInserts,       // cross-frame parts written
  kQuestLeanBindXfDynamic,       // sets classified dynamic
  kQuestLeanBindXfWide,          // static sets over 8 stages
  kQuestLeanBindXfRejects,       // inconsistent with what the old path bound
  kQuestLeanBindO4Checks,
  kQuestLeanBindO4Mismatches,
  kQuestLeanBindO4Realization,
  kQuestLeanBindO4Masks,
  kQuestLeanBindO4Slots,
  kQuestLeanBindO4Views,
  kQuestLeanBindO4BindingId,    // self-check: in-frame hit without the source's binding id
  kQuestLeanBindSelfChecks,     // mode-2 self-checks run (also counted in O4 checks)
  kQuestLeanBindO4SameSlot,     // in-frame checks with the very same page and indices
  kQuestLeanBindViewsDiverge,   // views differ with the views fix off (informational)
  kQuestLeanBindAssigns,        // QuestLeanAssignStages calls
  kQuestLeanBindSparseAssigns,  // ... that ran the planner's sparse assignment
  kQuestLeanBindSparseChecks,
  kQuestLeanBindSparseMismatches,
  kQuestLeanBindCountCount
};
constexpr const char* kQuestLeanBindMissNames[] = {"absent", "mask",  "guard", "interval",
                                                   "no-xf",  "mode",  "policy", "image",
                                                   "lifetime", "slot"};
static_assert(std::size(kQuestLeanBindMissNames) ==
              size_t(kQuestLeanBindMissLast - kQuestLeanBindMissFirst + 1));

// Recorder counts of P4b (quest_lean_pipe_counts_). The names must not equal
// a Gta4NativeGraphicsSystem member: inside member functions class scope is
// searched before this namespace (a same-named class constant would silently
// win and index out of bounds).
enum QuestLeanPipeCount : size_t {
  kQuestLeanPipeLookups,
  kQuestLeanPipeHits,
  kQuestLeanPipeMruHits,
  kQuestLeanPipeMisses,
  kQuestLeanPipeInserts,
  kQuestLeanPipeGated,  // draws with the mode on that the key does not cover
  kQuestLeanPipeO4Checks,
  kQuestLeanPipeO4Mismatches,
  kQuestLeanPipeContextsInterned,  // contexts interned
  kQuestLeanPipeContextResets,     // intern table cleared (ids stay unique)
  kQuestLeanPipeNoIdentity,        // lookups without the T5 (b) identity (full compare)
  kQuestLeanPipeCountCount
};

// P4a-1: the planner's sparse assignment when it has one (native_working_set.h
// with the P4a-1 patch), else the full one over the same keys (equivalent: a
// key-0 stage is found in every page and assigned slot 0 without a change).
template <typename Planner, typename Keys>
constexpr bool QuestLeanPlannerHasSparse() {
  return requires(Planner& planner, const Keys& keys, uint32_t mask) {
    planner.AssignSparse(keys, keys, mask);
  };
}
template <typename Planner, typename Keys>
auto QuestLeanPlannerAssign(Planner& planner, const Keys& images, const Keys& samplers,
                            uint32_t stage_mask, bool sparse) {
  if constexpr (QuestLeanPlannerHasSparse<Planner, Keys>()) {
    if (sparse) return planner.AssignSparse(images, samplers, stage_mask);
  }
  (void)stage_mask;
  (void)sparse;
  return planner.Assign(images, samplers);
}

// The full path's view switch (0 2D, 1 2D array, 2 3D, 3 cube).
template <typename Image>
uint8_t QuestLeanImageDimension(const Image& image) {
  switch (image.source->info.dimension) {
    case xenos::DataDimension::k3D: return 2;
    case xenos::DataDimension::kCube: return 3;
    case xenos::DataDimension::k2DOrStacked: return image.source->info.is_stacked ? 1 : 0;
    default: return 0;
  }
}

// P4a table: kQuestLeanBindEntries / 2 sets x 2 ways by the texset id (the
// set index is the top bits of a multiplicative hash, derived from the size).
template <size_t kEntries>
size_t QuestLeanBindBase(uint64_t id) {
  static_assert(std::has_single_bit(kEntries) && kEntries >= 4);
  constexpr unsigned kSetBits = unsigned(std::countr_zero(kEntries / 2));
  return size_t((id * 0x9E3779B97F4A7C15ull) >> (64 - kSetBits)) * 2;
}
template <size_t kEntries, typename Entry>
Entry* QuestLeanBindLookup(std::vector<Entry>& table, uint64_t id) {
  if (table.size() != kEntries || !id) return nullptr;
  const size_t base = QuestLeanBindBase<kEntries>(id);
  if (table[base].texset == id) return &table[base];
  if (table[base + 1].texset == id) return &table[base + 1];
  return nullptr;
}
// LRU by walk; on a tie (both ways used in this walk) a way without a
// cross-frame part (transient / dynamic / wide) goes first, so a one-off set
// does not evict a static set's cross-frame part of the same frame.
template <size_t kEntries, typename Entry>
Entry& QuestLeanBindVictim(std::vector<Entry>& table, uint64_t id) {
  const size_t base = QuestLeanBindBase<kEntries>(id);
  for (size_t way = 0; way < 2; ++way)
    if (table[base + way].texset == id) return table[base + way];
  for (size_t way = 0; way < 2; ++way)
    if (!table[base + way].texset) return table[base + way];
  Entry& a = table[base];
  Entry& b = table[base + 1];
  if (a.last_walk != b.last_walk) return a.last_walk < b.last_walk ? a : b;
  if (!a.xf_mode != !b.xf_mode) return a.xf_mode ? b : a;
  return a;
}

// The rendering context, field by field (as the T5 (b) context hash).
template <typename Context>
uint64_t QuestLeanContextHash(const Context& context) {
  uint64_t h = 0x9E3779B97F4A7C15ull;
  const auto mix = [&h](uint64_t value) {
    h = (h ^ value) * 0xBF58476D1CE4E5B9ull;
    h ^= h >> 31;
  };
  mix(context.lifetime);
  mix(context.pipeline_layout);
  for (uint32_t format : context.color_formats) mix(format);
  mix(uint64_t(context.depth_format) | uint64_t(context.color_attachment_mask) << 32);
  mix(uint64_t(context.color_write_mask) | uint64_t(context.samples) << 32);
  mix(uint64_t(context.guest_samples) | uint64_t(context.width) << 32);
  mix(uint64_t(context.height) | uint64_t(context.primitive_type) << 32);
  mix(uint64_t(context.user_pointer_stride) | uint64_t(context.descriptor_backend) << 32);
  mix(uint64_t(context.shader_override_mode) | uint64_t(context.modern_shader_settings) << 32);
  mix(uint64_t(context.depth_stencil_attachment_active) | uint64_t(context.uses_presenter) << 1 |
      uint64_t(context.primitive_restart_enable) << 2 | uint64_t(context.host_fog) << 3 |
      uint64_t(context.early_fragment_tests) << 4 | uint64_t(context.colorless_fragment) << 5 |
      uint64_t(context.empty_fragment) << 6);
  return h;
}

std::atomic<uint32_t> g_quest_lean_p4_logs{0};  // first O4 / sparse mismatches logged

}  // namespace

// ---------------------------------------------------------------------------
// P4a
// ---------------------------------------------------------------------------

// PrepareFrameTextures entry, after the binding-memo setup. eligible: the
// binding memo's gates (reuse allowed, no phone lineage, no kNativeTrace).
// Every walk gets a new serial (stales the in-frame parts of the previous
// one, including a walk abandoned for the cached-descriptor fallback, whose
// recursion walks again with the cached backend, i.e. with P4a off).
void Gta4NativeGraphicsSystem::QuestLeanBindBeginWalk(QuestLeanBindWalk& walk, bool eligible,
                                                      bool issue_binding_ids,
                                                      bool reuse_sampled_views) {
  static_assert(kQuestLeanBindCountCount <= std::tuple_size_v<decltype(quest_lean_bind_counts_)>);
  // The in-frame part and the probe guards share the entry's first cache line.
  static_assert(offsetof(QuestLeanBindEntry, stage_count) < 64);
  const bool indexed = native_descriptor_backend_ == NativeDescriptorBackend::kIndexed;
  quest_lean_sparse_assign_mode_ =
      indexed && native_descriptor_paging_ ? REXCVAR_GET(gta4_quest_sparse_assign) : 0u;
  // quest/cpu/r113_cuts.inc, gta4_quest_r113 bit 4: cvar 0 reads as 2 (the planner's AssignSparse,
  // native_working_set.h) for the walk; an explicit 1 / 2 keeps its meaning.
  if (!quest_lean_sparse_assign_mode_ && indexed && native_descriptor_paging_ &&
      (g_r113 & quest_r113::kR7Walk)) {
    quest_lean_sparse_assign_mode_ = 2;
  }
  walk = QuestLeanBindWalk{};
  walk.stable = !native_descriptor_paging_;
  walk.issue_binding_ids = issue_binding_ids;
  // The cvar is read once per walk by the caller: the old paged reuse follows
  // walk.copy_views, so P4a and the old reuse always agree on views.
  walk.copy_views = walk.stable || reuse_sampled_views;
  walk.serial = ++quest_lean_bind_walk_;
  if (!eligible || !indexed) return;
  walk.mode = REXCVAR_GET(gta4_quest_lean_bindings);
  if (!walk.mode) return;
  // P4a implies the views fix (P4a-0): an in-frame hit, which serves far more
  // draws than the old 16-slot reuse (and serves static sets across resolve-
  // swap intervals), must note the real views to quest_stereo NoteSampledViews
  // (dead-skip / flow / eye-image detection / read taint), and mode 1 compares
  // views strictly. The A/B baseline is mode 0 with the views fix on.
  walk.copy_views = true;
  walk.self_check = walk.mode == 2 && REXCVAR_GET(gta4_validate_native_hot_caches);
  if (quest_lean_bind_table_.size() != kQuestLeanBindEntries)
    quest_lean_bind_table_.assign(kQuestLeanBindEntries, QuestLeanBindEntry{});
  if (walk.stable && quest_lean_bind_stable_slots_.size() != kQuestLeanBindEntries)
    quest_lean_bind_stable_slots_.assign(kQuestLeanBindEntries, QuestLeanBindStableSlots{});
  ++quest_lean_bind_counts_[kQuestLeanBindWalks];
}

void Gta4NativeGraphicsSystem::QuestLeanBindNoteO4(const QuestLeanBindWalk& walk,
                                                   const NativeCommand& command, const char* kind,
                                                   size_t field, uint32_t stage) {
  auto& counts = quest_lean_bind_counts_;
  ++counts[kQuestLeanBindO4Mismatches];
  ++counts[field];
  ++quest_lean_bind_o4_total_;
  if (g_quest_lean_p4_logs.fetch_add(1, std::memory_order_relaxed) >= 16) return;
  const auto& texture = stage < kTextureStageCount ? command.textures[stage] : command.textures[0];
  const char* field_name = field == kQuestLeanBindO4Realization ? "realization"
                           : field == kQuestLeanBindO4Masks     ? "masks"
                           : field == kQuestLeanBindO4Slots     ? "slots"
                           : field == kQuestLeanBindO4BindingId ? "binding-id"
                                                                : "views";
  QuestLeanLog(fmt::format(
      "p4a O4 MISMATCH kind={} field={} texset={} stage={} walk={} interval={} "
      "generation={} page={} index={}/{} used={:08X}",
      kind, field_name, command.quest_draw_key.texset, stage == UINT32_MAX ? -1 : int(stage),
      walk.serial, walk.interval, texture ? texture->generation : 0, command.descriptor_page,
      stage < kTextureStageCount ? command.texture_descriptor_indices[stage] : 0,
      stage < kTextureStageCount ? command.sampler_descriptor_indices[stage] : 0,
      command.used_texture_mask));
}

// The per-draw gates (as the binding memo's, plus the recorder-side temporal
// edits of a command: a temporal instance or composite prefilter samples
// images its key does not name).
bool Gta4NativeGraphicsSystem::QuestLeanBindGate(const QuestLeanBindWalk& walk,
                                                 const NativeCommand& command) const {
  return command.quest_draw_key.texset && command.pipeline_state &&
         !command.temporal_scene_binding && !command.temporal_instance &&
         command.temporal_composite_mode == 0 &&
         native_descriptor_backend_ == NativeDescriptorBackend::kIndexed &&
         walk.stable == !native_descriptor_paging_ && !TvCommandRole(command);
}

// Paged mode: the source's page is the planner's current page of this frame
// slot (an in-frame hit never makes VkPlay rebind an older page).
bool Gta4NativeGraphicsSystem::QuestLeanBindOnCurrentPage(const NativeCommand& source) const {
  if (source.descriptor_page == UINT32_MAX || active_frame_slot_ >= native_descriptor_working_sets_.size())
    return false;
  constexpr uint32_t kSlots = uint32_t(NativeFrameContextRing::kSlotCount);
  const auto& planner = native_descriptor_working_sets_[active_frame_slot_];
  return source.descriptor_page % kSlots == active_frame_slot_ && planner.page_count() &&
         source.descriptor_page / kSlots == planner.page_count() - 1;
}

template <typename Lookup>
size_t Gta4NativeGraphicsSystem::QuestLeanBindXfAdmit(const QuestLeanBindEntry& entry,
                                                      const NativeCommand& command, bool stable,
                                                      const Lookup& lookup) {
  if (!entry.xf_mode) return kQuestLeanBindMissNoXf;
  if (entry.xf_mode != (stable ? 2u : 1u)) return kQuestLeanBindMissMode;
  if (entry.policy_epoch != quest_texture_policy_epoch_ ||
      entry.renderer_epoch != quest_lean_renderer_epoch_) {
    return kQuestLeanBindMissPolicy;
  }
  if (stable && (!native_stable_image_descriptor_table_ || !native_stable_sampler_descriptor_table_ ||
                 !native_stable_image_descriptor_table_->IsLive(native_null_image_descriptor_) ||
                 !native_stable_sampler_descriptor_table_->IsLive(native_null_sampler_descriptor_))) {
    return kQuestLeanBindMissSlot;
  }
  const QuestLeanBindStableSlots* slots =
      stable && quest_lean_bind_stable_slots_.size() == quest_lean_bind_table_.size()
          ? &quest_lean_bind_stable_slots_[QuestLeanBindIndex(entry)]
          : nullptr;
  if (stable && !slots) return kQuestLeanBindMissSlot;
  // The texset id stands for the inputs memo_admit compares (resource and
  // generation, pipeline texture handle, fetch words: oracle O1 in P2/P3);
  // the image of each stage is still looked up exactly as the full path does.
  for (uint32_t i = 0; i < entry.stage_count; ++i) {
    const QuestLeanBindStage& s = entry.stages[i];
    const auto& texture = command.textures[s.stage];
    const NativeTextureImage* image = lookup(texture);
    if (image != s.image) return kQuestLeanBindMissImage;
    if (!image) continue;
    if (image->source.get() != texture.get()) return kQuestLeanBindMissImage;
    if (image->descriptor_lifetime != s.image_lifetime || image->resource.view != s.view)
      return kQuestLeanBindMissLifetime;
    if (s.sampler_index >= native_samplers_.size()) return kQuestLeanBindMissSlot;
    const NativeSampler& sampler = native_samplers_[s.sampler_index];
    if (sampler.sampler != s.sampler) return kQuestLeanBindMissSlot;
    // Stable mode: the image's current slot (PlanResolveSwap exchanges slots
    // of swap participants only, which are never static).
    if (stable) {
      const auto& [image_slot, sampler_slot] = (*slots)[i];
      if (!(image->descriptor_slot == image_slot && sampler.descriptor_slot == sampler_slot &&
            native_stable_image_descriptor_table_->IsLive(image_slot) &&
            native_stable_sampler_descriptor_table_->IsLive(sampler_slot))) {
        return kQuestLeanBindMissSlot;
      }
    }
  }
  return 0;
}

template <typename PreparedImage>
Gta4NativeGraphicsSystem::QuestLeanBindOutcome Gta4NativeGraphicsSystem::QuestLeanTryBindings(
    QuestLeanBindWalk& walk, NativeCommand& command, const PreparedImage& prepared_image) {
  auto& counts = quest_lean_bind_counts_;
  ++counts[kQuestLeanBindKeyed];
  const auto fallback = [&counts](size_t reason) {
    ++counts[reason];
    ++counts[kQuestLeanBindFallbacks];
    return QuestLeanBindOutcome::kFallback;
  };
  QuestLeanBindEntry* entry = QuestLeanBindLookup<kQuestLeanBindEntries>(
      quest_lean_bind_table_, command.quest_draw_key.texset);
  if (!entry) return fallback(kQuestLeanBindMissAbsent);
  if (entry->used_texture_mask != command.used_texture_mask) return fallback(kQuestLeanBindMissMask);
  if (entry->inputs_signature && command.texture_inputs_signature &&
      entry->inputs_signature != command.texture_inputs_signature) {
    return fallback(kQuestLeanBindMissGuard);
  }

  // (a) In-frame: the bindings of the walk's earlier draw with this set.
  size_t in_frame_miss = 0;
  if (entry->frame_walk == walk.serial && entry->frame_source) {
    const NativeCommand& source = *entry->frame_source;
    if (entry->dynamic && entry->frame_interval != walk.interval) {
      in_frame_miss = kQuestLeanBindMissInterval;
    } else if (source.failed_texture_mask || source.used_texture_mask != command.used_texture_mask) {
      in_frame_miss = kQuestLeanBindMissMask;
    } else if (!walk.stable && !QuestLeanBindOnCurrentPage(source)) {
      ++counts[kQuestLeanBindDemoted];
    } else {
      CopyNativePreparedTextureBindings(source, command);
      // The old reuse rule with the views fix, which P4a implies (copy_views
      // is set for every walk with the mode on; the source -- an old full /
      // memo path, an old reuse hit, which copies under the same flag, or a
      // P4a hit -- holds real views).
      if (walk.copy_views) command.quest_sampled_views = source.quest_sampled_views;
      // The arrays were copied, so is their id (equal ids mean equal arrays).
      if (walk.issue_binding_ids) command.quest_binding_id = source.quest_binding_id;
      // Stable: published with the walk's other stable draws (the caller
      // pushes it to indexed_draw_commands).
      if (walk.stable) command.bindings_prepared = false;
      AddNativeGpuProfileCounter(performance::Counter::kTextureBindingReuses);
      entry->last_walk = walk.serial;
      ++counts[kQuestLeanBindInFrame];
      if (walk.self_check) {
        // The applied result against the predictor mode 1 validates, plus the
        // binding-id contract (equal ids imply equal arrays and page).
        ++counts[kQuestLeanBindSelfChecks];
        ++counts[kQuestLeanBindO4Checks];
        uint32_t stage = UINT32_MAX;
        size_t field = QuestLeanBindCompareInFrame(source, command, walk, stage);
        if (!field && walk.issue_binding_ids &&
            (command.quest_binding_id != source.quest_binding_id ||
             command.descriptor_page != source.descriptor_page ||
             command.texture_descriptor_indices != source.texture_descriptor_indices ||
             command.sampler_descriptor_indices != source.sampler_descriptor_indices)) {
          field = kQuestLeanBindO4BindingId;
        }
        if (field) QuestLeanBindNoteO4(walk, command, "self-in-frame", field, stage);
      }
      return QuestLeanBindOutcome::kInFrame;
    }
  }

  // (b) Cross-frame (static sets).
  const size_t xf_miss = QuestLeanBindXfAdmit(*entry, command, walk.stable, prepared_image);
  if (xf_miss) {
    return fallback(in_frame_miss && xf_miss == kQuestLeanBindMissNoXf ? in_frame_miss : xf_miss);
  }
  const bool stable = walk.stable;
  // As the binding memo's memo_apply: everything the full path writes before
  // the indexed publication (stable: also the slot indices).
  command.descriptor_page = UINT32_MAX;
  command.image_descriptor_epoch = 0;
  command.sampler_descriptor_epoch = 0;
  command.cached_descriptor_epoch = 0;
  command.descriptor_copy = active_descriptor_copy_;
  command.texture_descriptor_indices.fill(stable ? native_null_image_descriptor_.index : 0u);
  command.sampler_descriptor_indices.fill(stable ? native_null_sampler_descriptor_.index : 0u);
  if (walk.issue_binding_ids) command.quest_binding_id = 0;
  command.draw_descriptor_sets.fill(VK_NULL_HANDLE);
  command.binding_realization.fill(NativeBindingRealization::kUnused);
  command.room_light_input_bindings.reset();
  command.realized_image_mask = entry->realized_image_mask;
  command.realized_sampler_mask = entry->realized_sampler_mask;
  command.guest_null_texture_mask = entry->guest_null_texture_mask;
  command.failed_texture_mask = 0;
  command.bindings_prepared = false;
  command.quest_sampled_views.fill(VK_NULL_HANDLE);
  std::array<uint64_t, kTextureStageCount> image_keys{};
  std::array<uint64_t, kTextureStageCount> sampler_keys{};
  std::array<const QuestLeanBindStage*, kTextureStageCount> by_stage{};
  uint32_t stage_mask = 0;
  // Admitted in the stable mode: the parallel slot table exists.
  const QuestLeanBindStableSlots* slots =
      stable ? &quest_lean_bind_stable_slots_[QuestLeanBindIndex(*entry)] : nullptr;
  for (uint32_t i = 0; i < entry->stage_count; ++i) {
    const QuestLeanBindStage& s = entry->stages[i];
    command.binding_realization[s.stage] = s.realization;
    if (!s.image) continue;  // the full path's key: lifetime 0, null sampler -> slot 0
    command.quest_sampled_views[s.stage] = s.view;
    if (stable) {
      command.texture_descriptor_indices[s.stage] = (*slots)[i].first.index;
      command.sampler_descriptor_indices[s.stage] = (*slots)[i].second.index;
      continue;
    }
    image_keys[s.stage] = s.image_lifetime;
    sampler_keys[s.stage] =
        s.sampler == null_sampler_ ? 0 : NativeVulkanHandleIdentity(s.sampler);
    by_stage[s.stage] = &s;
    stage_mask |= 1u << s.stage;
  }
  if (!stable) {
    const std::array<VkImageView, 4> null_views = {null_texture_2d_.view, null_texture_2d_array_.view,
                                                   null_texture_3d_.view, null_texture_cube_.view};
    const auto stage_slots = [&](uint32_t stage, NativeDescriptorImageSlot& image_slot,
                                 NativeDescriptorSamplerSlot& sampler_slot) {
      const QuestLeanBindStage& s = *by_stage[stage];
      image_slot.generation = s.image_lifetime;
      image_slot.views = null_views;
      image_slot.views[s.dimension & 3u] = s.view;
      sampler_slot = {sampler_keys[stage], s.sampler};
    };
    if (!QuestLeanAssignStages(command, image_keys, sampler_keys, stage_mask, stage_slots))
      return QuestLeanBindOutcome::kFailed;
    if (walk.issue_binding_ids && native_descriptor_backend_ == NativeDescriptorBackend::kIndexed)
      command.quest_binding_id = ++quest_next_binding_id_;
  } else if (walk.issue_binding_ids) {
    command.quest_binding_id = ++quest_next_binding_id_;
  }
  entry->last_walk = walk.serial;
  // This draw is the set's in-frame source from now on.
  entry->frame_walk = walk.serial;
  entry->frame_interval = walk.interval;
  entry->frame_source = &command;
  entry->dynamic = false;
  entry->inputs_signature = command.texture_inputs_signature;
  ++counts[kQuestLeanBindCrossFrame];
  // Self-check (not after a capacity fallback that switched the backend: the
  // walk is abandoned and replayed with the cached backend).
  if (walk.self_check && native_descriptor_backend_ == NativeDescriptorBackend::kIndexed) {
    ++counts[kQuestLeanBindSelfChecks];
    ++counts[kQuestLeanBindO4Checks];
    uint32_t stage = UINT32_MAX;
    if (const size_t field = QuestLeanBindCompareXf(*entry, command, walk, stage))
      QuestLeanBindNoteO4(walk, command, "self-xf", field, stage);
  }
  return QuestLeanBindOutcome::kCrossFrame;
}

// The cross-frame part from the old path's result for this draw: static sets
// only, every value read from what was actually bound (the page slot or the
// stable slot) and rejected when it disagrees.
void Gta4NativeGraphicsSystem::QuestLeanBindFillXf(QuestLeanBindEntry& entry,
                                                   const NativeCommand& command,
                                                   const QuestLeanBindWalk& walk) {
  auto& counts = quest_lean_bind_counts_;
  entry.xf_mode = 0;
  entry.stage_count = 0;
  entry.dynamic = true;
  const auto participant = [this](const NativeTextureImage* image) {
    if (!prepared_texture_views_.empty() && prepared_texture_views_.contains(image)) return true;
    for (const PlannedResolveSwap& planned : planned_resolve_swaps_)
      if (planned.texture == image) return true;
    return false;
  };
  const bool wide = std::popcount(command.used_texture_mask) > int(kQuestLeanBindStages);
  std::array<NativeTextureImage*, kQuestLeanBindStages> images{};
  uint8_t count = 0;
  for (uint32_t mask = command.used_texture_mask; mask; mask &= mask - 1) {
    const uint32_t stage = uint32_t(std::countr_zero(mask));
    if (stage >= kTextureStageCount) {
      ++counts[kQuestLeanBindXfRejects];
      return;
    }
    const NativeTextureResource* texture = command.textures[stage].get();
    if (texture && (texture->gpu_produced || texture->packed_depth_source)) {
      ++counts[kQuestLeanBindXfDynamic];
      return;
    }
    NativeTextureImage* image = nullptr;
    if (texture) {
      NativeTextureImage** found = prepared_texture_images_.Find(texture->generation);
      if (!found || !*found) {
        ++counts[kQuestLeanBindXfRejects];
        return;
      }
      image = *found;
      if (!image->source || image->source.get() != texture || image->is_reflection ||
          image->aspect != VK_IMAGE_ASPECT_COLOR_BIT || image->packed_stencil_view ||
          participant(image)) {
        ++counts[kQuestLeanBindXfDynamic];
        return;
      }
    }
    if (wide) continue;  // classified only
    QuestLeanBindStage& s = entry.stages[count];
    s = QuestLeanBindStage{};
    s.stage = uint8_t(stage);
    images[count++] = image;
  }
  entry.dynamic = false;
  if (wide) {
    ++counts[kQuestLeanBindXfWide];
    return;
  }
  const NativeDescriptorPage* page =
      !walk.stable && command.descriptor_page < native_descriptor_pages_.size()
          ? &native_descriptor_pages_[command.descriptor_page]
          : nullptr;
  if (!walk.stable && !page) {
    ++counts[kQuestLeanBindXfRejects];
    return;
  }
  QuestLeanBindStableSlots* slots =
      walk.stable && quest_lean_bind_stable_slots_.size() == quest_lean_bind_table_.size()
          ? &quest_lean_bind_stable_slots_[QuestLeanBindIndex(entry)]
          : nullptr;
  if (walk.stable && !slots) {
    ++counts[kQuestLeanBindXfRejects];
    return;
  }
  for (uint8_t i = 0; i < count; ++i) {
    QuestLeanBindStage& s = entry.stages[i];
    const uint32_t stage = s.stage;
    s.realization = command.binding_realization[stage];
    NativeTextureImage* image = images[i];
    if (!image) continue;
    NativeSampler* sampler = GetOrCreateSampler(command.texture_fetches[stage], image);
    if (!sampler || !image->resource.view) {
      ++counts[kQuestLeanBindXfRejects];
      return;
    }
    s.image = image;
    s.image_lifetime = image->descriptor_lifetime;
    s.view = image->resource.view;
    s.dimension = QuestLeanImageDimension(*image);
    s.sampler = sampler->sampler;
    s.sampler_index = uint32_t(sampler - native_samplers_.data());
    if (slots) (*slots)[i] = {image->descriptor_slot, sampler->descriptor_slot};
    bool consistent;
    if (page) {
      const uint32_t image_index = command.texture_descriptor_indices[stage];
      const uint32_t sampler_index = command.sampler_descriptor_indices[stage];
      consistent = image_index < page->image_slots.size() &&
                   sampler_index < page->sampler_slots.size() &&
                   page->image_slots[image_index].generation == s.image_lifetime &&
                   page->image_slots[image_index].views[s.dimension & 3u] == s.view &&
                   page->sampler_slots[sampler_index].sampler == s.sampler;
    } else {
      consistent = command.texture_descriptor_indices[stage] == (*slots)[i].first.index &&
                   command.sampler_descriptor_indices[stage] == (*slots)[i].second.index;
    }
    if (!consistent) {
      ++counts[kQuestLeanBindXfRejects];
      return;
    }
  }
  entry.stage_count = count;
  entry.realized_image_mask = command.realized_image_mask;
  entry.realized_sampler_mask = command.realized_sampler_mask;
  entry.guest_null_texture_mask = command.guest_null_texture_mask;
  entry.policy_epoch = quest_texture_policy_epoch_;
  entry.renderer_epoch = quest_lean_renderer_epoch_;
  entry.xf_mode = walk.stable ? 2 : 1;
  ++counts[kQuestLeanBindXfInserts];
}

size_t Gta4NativeGraphicsSystem::QuestLeanBindCompareInFrame(const NativeCommand& source,
                                                             const NativeCommand& command,
                                                             const QuestLeanBindWalk& walk,
                                                             uint32_t& bad_stage) {
  bad_stage = UINT32_MAX;
  if (source.binding_realization != command.binding_realization) return kQuestLeanBindO4Realization;
  if (source.realized_image_mask != command.realized_image_mask ||
      source.realized_sampler_mask != command.realized_sampler_mask ||
      source.guest_null_texture_mask != command.guest_null_texture_mask) {
    return kQuestLeanBindO4Masks;
  }
  if (walk.stable) {
    if (source.texture_descriptor_indices != command.texture_descriptor_indices ||
        source.sampler_descriptor_indices != command.sampler_descriptor_indices) {
      return kQuestLeanBindO4Slots;
    }
  } else {
    // Canonically: a page boundary between the two legitimately changes the
    // page and the indices, never what the slots hold.
    bool same_slot = source.descriptor_page == command.descriptor_page;
    for (uint32_t stage = 0; stage < kTextureStageCount; ++stage) {
      if (!(command.used_texture_mask & (1u << stage))) {
        if (command.texture_descriptor_indices[stage] || command.sampler_descriptor_indices[stage] ||
            source.texture_descriptor_indices[stage] || source.sampler_descriptor_indices[stage]) {
          bad_stage = stage;
          return kQuestLeanBindO4Slots;
        }
        continue;
      }
      if (QuestLeanCanonicalStageBinding(source, stage) !=
          QuestLeanCanonicalStageBinding(command, stage)) {
        bad_stage = stage;
        return kQuestLeanBindO4Slots;
      }
      same_slot = same_slot &&
                  source.texture_descriptor_indices[stage] == command.texture_descriptor_indices[stage] &&
                  source.sampler_descriptor_indices[stage] == command.sampler_descriptor_indices[stage];
    }
    if (same_slot) ++quest_lean_bind_counts_[kQuestLeanBindO4SameSlot];
  }
  if (source.quest_sampled_views != command.quest_sampled_views) {
    if (walk.copy_views) return kQuestLeanBindO4Views;
    ++quest_lean_bind_counts_[kQuestLeanBindViewsDiverge];
  }
  return 0;
}

size_t Gta4NativeGraphicsSystem::QuestLeanBindCompareXf(const QuestLeanBindEntry& entry,
                                                        const NativeCommand& command,
                                                        const QuestLeanBindWalk& walk,
                                                        uint32_t& bad_stage) {
  bad_stage = UINT32_MAX;
  if (command.realized_image_mask != entry.realized_image_mask ||
      command.realized_sampler_mask != entry.realized_sampler_mask ||
      command.guest_null_texture_mask != entry.guest_null_texture_mask) {
    return kQuestLeanBindO4Masks;
  }
  std::array<NativeBindingRealization, kTextureStageCount> realization;
  realization.fill(NativeBindingRealization::kUnused);
  std::array<VkImageView, kTextureStageCount> views{};
  for (uint32_t i = 0; i < entry.stage_count; ++i) {
    const QuestLeanBindStage& s = entry.stages[i];
    realization[s.stage] = s.realization;
    if (s.image) views[s.stage] = s.view;
  }
  if (realization != command.binding_realization) return kQuestLeanBindO4Realization;
  if (walk.stable) {
    if (quest_lean_bind_stable_slots_.size() != quest_lean_bind_table_.size())
      return kQuestLeanBindO4Slots;
    const QuestLeanBindStableSlots& slots = quest_lean_bind_stable_slots_[QuestLeanBindIndex(entry)];
    std::array<uint32_t, kTextureStageCount> images, samplers;
    images.fill(native_null_image_descriptor_.index);
    samplers.fill(native_null_sampler_descriptor_.index);
    for (uint32_t i = 0; i < entry.stage_count; ++i) {
      const QuestLeanBindStage& s = entry.stages[i];
      if (!s.image) continue;
      images[s.stage] = slots[i].first.index;
      samplers[s.stage] = slots[i].second.index;
    }
    for (uint32_t stage = 0; stage < kTextureStageCount; ++stage) {
      if (images[stage] != command.texture_descriptor_indices[stage] ||
          samplers[stage] != command.sampler_descriptor_indices[stage]) {
        bad_stage = stage;
        return kQuestLeanBindO4Slots;
      }
    }
  } else {
    if (command.descriptor_page >= native_descriptor_pages_.size()) return kQuestLeanBindO4Slots;
    const NativeDescriptorPage& page = native_descriptor_pages_[command.descriptor_page];
    std::array<const QuestLeanBindStage*, kTextureStageCount> by_stage{};
    for (uint32_t i = 0; i < entry.stage_count; ++i) by_stage[entry.stages[i].stage] = &entry.stages[i];
    const std::array<VkImageView, 4> null_views = {null_texture_2d_.view, null_texture_2d_array_.view,
                                                   null_texture_3d_.view, null_texture_cube_.view};
    for (uint32_t stage = 0; stage < kTextureStageCount; ++stage) {
      const uint32_t image_index = command.texture_descriptor_indices[stage];
      const uint32_t sampler_index = command.sampler_descriptor_indices[stage];
      const QuestLeanBindStage* s = by_stage[stage];
      bad_stage = stage;
      if (!s || !s->image) {
        if (image_index || sampler_index) return kQuestLeanBindO4Slots;
        continue;
      }
      if (image_index >= page.image_slots.size() || sampler_index >= page.sampler_slots.size())
        return kQuestLeanBindO4Slots;
      NativeDescriptorImageSlot expected{s->image_lifetime, null_views};
      expected.views[s->dimension & 3u] = s->view;
      if (!(page.image_slots[image_index] == expected) ||
          page.sampler_slots[sampler_index].sampler != s->sampler) {
        return kQuestLeanBindO4Slots;
      }
    }
    bad_stage = UINT32_MAX;
  }
  if (views != command.quest_sampled_views) {
    if (walk.copy_views) return kQuestLeanBindO4Views;
    ++quest_lean_bind_counts_[kQuestLeanBindViewsDiverge];
  }
  return 0;
}

// After the old path prepared a keyed draw (the next loop iteration, or the
// end of the walk): mode 1 compares what mode 2 would have done (O4); both
// modes then record the draw as the set's in-frame source and, for a static
// set whose cross-frame part did not just prove itself, refresh that part.
void Gta4NativeGraphicsSystem::QuestLeanObserveBindings(QuestLeanBindWalk& walk) {
  NativeCommand& command = *walk.pending;
  walk.pending = nullptr;
  auto& counts = quest_lean_bind_counts_;
  // A capacity fallback switched the backend mid-walk: the walk is abandoned.
  if (native_descriptor_backend_ != NativeDescriptorBackend::kIndexed ||
      walk.stable == native_descriptor_paging_) {
    return;
  }
  if (command.failed_texture_mask ||
      (!walk.stable && (!command.bindings_prepared ||
                        command.descriptor_page >= native_descriptor_pages_.size()))) {
    ++counts[kQuestLeanBindObservedFailed];
    return;
  }
  ++counts[kQuestLeanBindObserved];
  const QuestLeanId id = command.quest_draw_key.texset;
  QuestLeanBindEntry* entry = QuestLeanBindLookup<kQuestLeanBindEntries>(quest_lean_bind_table_, id);
  bool xf_proved = false;
  if (walk.mode == 1) {
    const auto find_image = [this](const auto& texture) -> NativeTextureImage* {
      if (!texture) return nullptr;
      NativeTextureImage** found = prepared_texture_images_.Find(texture->generation);
      return found ? *found : nullptr;
    };
    const auto note = [&](const char* kind, size_t field, uint32_t stage) {
      QuestLeanBindNoteO4(walk, command, kind, field, stage);
    };
    size_t miss = 0;
    if (!entry) {
      miss = kQuestLeanBindMissAbsent;
    } else if (entry->used_texture_mask != command.used_texture_mask) {
      miss = kQuestLeanBindMissMask;
    } else if (entry->inputs_signature && command.texture_inputs_signature &&
               entry->inputs_signature != command.texture_inputs_signature) {
      miss = kQuestLeanBindMissGuard;
    }
    if (miss) {
      ++counts[miss];
      ++counts[kQuestLeanBindFallbacks];
    } else {
      bool in_frame = false;
      if (entry->frame_walk == walk.serial && entry->frame_source &&
          (!entry->dynamic || entry->frame_interval == walk.interval) &&
          !entry->frame_source->failed_texture_mask &&
          entry->frame_source->used_texture_mask == command.used_texture_mask) {
        const NativeCommand& source = *entry->frame_source;
        // Mode 2 takes an in-frame hit only from the current page; here the
        // command's own page stands for it (the planner may have moved on).
        in_frame = walk.stable || source.descriptor_page == command.descriptor_page;
        ++counts[in_frame ? kQuestLeanBindInFrame : kQuestLeanBindDemoted];
        ++counts[kQuestLeanBindO4Checks];
        uint32_t stage = UINT32_MAX;
        if (const size_t field = QuestLeanBindCompareInFrame(source, command, walk, stage))
          note("in-frame", field, stage);
      }
      const size_t xf_miss = QuestLeanBindXfAdmit(*entry, command, walk.stable, find_image);
      if (!xf_miss) {
        if (!in_frame) ++counts[kQuestLeanBindCrossFrame];
        ++counts[kQuestLeanBindO4Checks];
        uint32_t stage = UINT32_MAX;
        if (const size_t field = QuestLeanBindCompareXf(*entry, command, walk, stage)) {
          note("xf", field, stage);
        } else {
          xf_proved = true;
        }
      } else if (!in_frame) {
        ++counts[xf_miss];
        ++counts[kQuestLeanBindFallbacks];
      }
    }
  }
  // Insert / update.
  if (!entry) {
    entry = &QuestLeanBindVictim<kQuestLeanBindEntries>(quest_lean_bind_table_, id);
    *entry = QuestLeanBindEntry{};
    entry->texset = id;
  }
  entry->last_walk = walk.serial;
  entry->used_texture_mask = command.used_texture_mask;
  entry->inputs_signature = command.texture_inputs_signature;
  if (xf_proved) {
    entry->dynamic = false;  // only static sets have a cross-frame part
  } else {
    QuestLeanBindFillXf(*entry, command, walk);
  }
  entry->frame_walk = walk.serial;
  entry->frame_interval = walk.interval;
  entry->frame_source = &command;
}

template <typename StageSlots>
bool Gta4NativeGraphicsSystem::QuestLeanAssignStages(
    NativeCommand& command, const std::array<uint64_t, kTextureStageCount>& image_keys,
    const std::array<uint64_t, kTextureStageCount>& sampler_keys, uint32_t stage_mask,
    const StageSlots& stage_slots) {
  auto& planner = native_descriptor_working_sets_[active_frame_slot_];
  auto& counts = quest_lean_bind_counts_;
  const uint32_t sparse_mode = quest_lean_sparse_assign_mode_;
  constexpr bool kSparse = QuestLeanPlannerHasSparse<
      std::remove_reference_t<decltype(planner)>, std::array<uint64_t, kTextureStageCount>>();
  ++counts[kQuestLeanBindAssigns];
  if (kSparse && sparse_mode == 2) ++counts[kQuestLeanBindSparseAssigns];
  // R11 R7 check 4, before the call (pure): the sparse fits() inputs against the full ones.
  if constexpr (kSparse) {
    if (sparse_mode == 2 && (g_r113_check & quest_r113::kR7Walk)) [[unlikely]]
      R113CheckSparseFits(planner, image_keys, sampler_keys, stage_mask);
  }
  auto assignment =
      QuestLeanPlannerAssign(planner, image_keys, sampler_keys, stage_mask, sparse_mode == 2);
  // R11 R7 check 4 (gta4_quest_r113_check): every sparse assignment against the full one over the same
  // keys (r113_cuts.inc R113CheckSparse); on a difference the full answer is used.
  if (kSparse && sparse_mode == 2 && assignment) {
    R113Count(quest_r113::kSaSparse);
    if (g_r113_check & quest_r113::kR7Walk) [[unlikely]]
      R113CheckSparse(planner, image_keys, sampler_keys, stage_mask, assignment);
  }
  if (!assignment) {
    // As AssignIndexedWorkingSet: a real per-frame budget overflow; the walk
    // replays with exact cached tuples.
    return ActivateCachedDescriptorFallback(NativeDescriptorStatus::kCapacityExhausted,
                                            "per-frame-working-set-overflow");
  }
  if (sparse_mode == 1) {
    // The full assignment of every masked stage is its key's slot in the page
    // (read-only lookups), every other stage slot 0: exactly what the sparse
    // assignment returns.
    ++counts[kQuestLeanBindSparseChecks];
    const auto& lookup_page = planner.page(assignment->page);
    uint32_t bad = UINT32_MAX;
    for (uint32_t stage = 0; stage < kTextureStageCount && bad == UINT32_MAX; ++stage) {
      if (stage_mask & (1u << stage)) {
        const uint32_t* image = lookup_page.image_lookup.Find(image_keys[stage]);
        const uint32_t* sampler = lookup_page.sampler_lookup.Find(sampler_keys[stage]);
        if (!image || *image != assignment->images[stage] || !sampler ||
            *sampler != assignment->samplers[stage]) {
          bad = stage;
        }
      } else if (assignment->images[stage] || assignment->samplers[stage]) {
        bad = stage;
      }
    }
    if (bad != UINT32_MAX) {
      ++counts[kQuestLeanBindSparseMismatches];
      ++quest_lean_bind_o4_total_;
      if (g_quest_lean_p4_logs.fetch_add(1, std::memory_order_relaxed) < 16) {
        QuestLeanLog(fmt::format("p4a sparse MISMATCH stage={} mask={:08X} page={} index={}/{}",
                                 bad, stage_mask, assignment->page, assignment->images[bad],
                                 assignment->samplers[bad]));
      }
    }
  }
  const uint32_t page_index =
      assignment->page * NativeFrameContextRing::kSlotCount + active_frame_slot_;
  if (!EnsureIndexedDescriptorPages(page_index + 1))
    return ActivateCachedDescriptorFallback(NativeDescriptorStatus::kCapacityExhausted,
                                            "working-set-page-allocation");
  auto& page = native_descriptor_pages_[page_index];
  const NativeDescriptorImageSlot null_image{1,
                                             {null_texture_2d_.view, null_texture_2d_array_.view,
                                              null_texture_3d_.view, null_texture_cube_.view}};
  if (!(page.image_slots[0] == null_image)) {
    page.image_slots[0] = null_image;
    page.images_dirty = true;
  }
  const NativeDescriptorSamplerSlot null_sampler{1, null_sampler_};
  if (!(page.sampler_slots[0] == null_sampler)) {
    page.sampler_slots[0] = null_sampler;
    page.samplers_dirty = true;
  }
  // Unmasked stages have key 0 -> slot 0 (written above); the old loop skips
  // slot 0 the same way.
  for (uint32_t mask = stage_mask; mask; mask &= mask - 1) {
    const uint32_t stage = uint32_t(std::countr_zero(mask));
    const uint32_t image_index = assignment->images[stage];
    const uint32_t sampler_index = assignment->samplers[stage];
    if (!image_index && !sampler_index) continue;
    NativeDescriptorImageSlot wanted_image{};
    NativeDescriptorSamplerSlot wanted_sampler{};
    stage_slots(stage, wanted_image, wanted_sampler);
    if (image_index && !(page.image_slots[image_index] == wanted_image)) {
      page.image_slots[image_index] = wanted_image;
      page.images_dirty = true;
    }
    if (sampler_index && !(page.sampler_slots[sampler_index] == wanted_sampler)) {
      page.sampler_slots[sampler_index] = wanted_sampler;
      page.samplers_dirty = true;
    }
  }
  page.frame_epoch = planner.epoch();
  command.descriptor_page = page_index;
  command.descriptor_copy = active_descriptor_copy_;
  command.texture_descriptor_indices = assignment->images;
  command.sampler_descriptor_indices = assignment->samplers;
  command.image_descriptor_epoch = planner.epoch();
  command.sampler_descriptor_epoch = planner.epoch();
  command.bindings_prepared = true;
  return true;
}

template <typename DescriptorKey>
bool Gta4NativeGraphicsSystem::QuestAssignIndexedWorkingSet(NativeCommand& command,
                                                            const DescriptorKey& key) {
  // Mode 2 without the planner's AssignSparse would only rebuild the keys and
  // run the same full assignment: the old call directly.
  constexpr bool kSparse = QuestLeanPlannerHasSparse<NativeDescriptorWorkingSet<kTextureStageCount>,
                                                     std::array<uint64_t, kTextureStageCount>>();
  if (!quest_lean_sparse_assign_mode_ || (quest_lean_sparse_assign_mode_ == 2 && !kSparse))
    return AssignIndexedWorkingSet(command, key);
  std::array<uint64_t, kTextureStageCount> image_keys{};
  std::array<uint64_t, kTextureStageCount> sampler_keys{};
  uint32_t stage_mask = 0;
  for (uint32_t stage = 0; stage < kTextureStageCount; ++stage) {
    image_keys[stage] = key.image_lifetimes[stage];
    sampler_keys[stage] =
        key.samplers[stage] == null_sampler_ ? 0 : NativeVulkanHandleIdentity(key.samplers[stage]);
    if (image_keys[stage] | sampler_keys[stage]) stage_mask |= 1u << stage;
  }
  const auto stage_slots = [&](uint32_t stage, NativeDescriptorImageSlot& image_slot,
                               NativeDescriptorSamplerSlot& sampler_slot) {
    image_slot.generation = key.image_lifetimes[stage];
    image_slot.views = {key.images_2d[stage], key.images_2d_array[stage], key.images_3d[stage],
                        key.images_cube[stage]};
    sampler_slot = {sampler_keys[stage], key.samplers[stage]};
  };
  return QuestLeanAssignStages(command, image_keys, sampler_keys, stage_mask, stage_slots);
}

std::pair<uint64_t, uint64_t> Gta4NativeGraphicsSystem::QuestLeanCanonicalStageBinding(
    const NativeCommand& command, uint32_t stage) const {
  if (stage >= kTextureStageCount) return {0, 0};
  const uint32_t image_index = command.texture_descriptor_indices[stage];
  const uint32_t sampler_index = command.sampler_descriptor_indices[stage];
  if (native_descriptor_backend_ == NativeDescriptorBackend::kIndexed && native_descriptor_paging_ &&
      command.descriptor_page < native_descriptor_pages_.size()) {
    // Within a frame a page slot is written once (the planner hands out a slot
    // per key and frame), so it still holds what this draw bound.
    const NativeDescriptorPage& page = native_descriptor_pages_[command.descriptor_page];
    uint64_t image = 0x50414745ull;  // "PAGE": index out of range
    if (image_index < page.image_slots.size()) {
      const NativeDescriptorImageSlot& slot = page.image_slots[image_index];
      image = QuestLeanMix(0x534C4F54ull, slot.generation);
      for (VkImageView view : slot.views) image = QuestLeanMix(image, QuestLeanHandleBits(view));
    }
    const uint64_t sampler = sampler_index < page.sampler_slots.size()
                                 ? QuestLeanHandleBits(page.sampler_slots[sampler_index].sampler)
                                 : ~uint64_t(0);
    return {image, sampler};
  }
  // Stable / cached: the indices are lifetime slots (or the stage itself), the
  // views are always set on these paths.
  return {QuestLeanMix(QuestLeanHandleBits(command.quest_sampled_views[stage]), image_index),
          sampler_index};
}

// ---------------------------------------------------------------------------
// P4b
// ---------------------------------------------------------------------------

uint64_t Gta4NativeGraphicsSystem::QuestLeanPipeContextId(
    const NativePipelineLookupContext<kRenderTargetCount>& context) {
  if (quest_lean_pipe_last_context_id_ && context == quest_lean_pipe_last_context_)
    return quest_lean_pipe_last_context_id_;
  if (quest_lean_pipe_contexts_.size() != kQuestLeanPipeContextSlots) {
    quest_lean_pipe_contexts_.assign(kQuestLeanPipeContextSlots, QuestLeanPipeContextSlot{});
    quest_lean_pipe_context_count_ = 0;
  }
  if (quest_lean_pipe_context_count_ >= kQuestLeanPipeContextSlots * 3 / 4) {
    // Ids are never reused, so entries keyed by a forgotten id simply miss.
    std::fill(quest_lean_pipe_contexts_.begin(), quest_lean_pipe_contexts_.end(),
              QuestLeanPipeContextSlot{});
    quest_lean_pipe_context_count_ = 0;
    ++quest_lean_pipe_counts_[kQuestLeanPipeContextResets];
  }
  size_t index = size_t(QuestLeanContextHash(context)) & (kQuestLeanPipeContextSlots - 1);
  for (;;) {
    QuestLeanPipeContextSlot& slot = quest_lean_pipe_contexts_[index];
    if (!slot.id) {
      slot.context = context;
      slot.id = ++quest_lean_pipe_next_context_id_;
      ++quest_lean_pipe_context_count_;
      ++quest_lean_pipe_counts_[kQuestLeanPipeContextsInterned];
    }
    if (slot.context == context) {
      quest_lean_pipe_last_context_ = context;
      quest_lean_pipe_last_context_id_ = slot.id;
      return slot.id;
    }
    index = (index + 1) & (kQuestLeanPipeContextSlots - 1);
  }
}

Gta4NativeGraphicsSystem::QuestLeanPipeEntry* Gta4NativeGraphicsSystem::QuestLeanPipeFind(
    const QuestLeanPipeKey& key, const QuestDrawPipelineView& view, uint64_t identity) {
  const NativePipelineState& state = *view.state;
  const NativeShader* vertex_shader = state.vertex_shader_resource;
  const NativeShader* pixel_shader = state.pixel_shader_resource;
  const NativeVertexDeclaration* declaration = state.vertex_declaration_resource.get();
  // With the T5 (b) identity (a hash of the three pointers, their content
  // hashes and all stream strides, taken on the worker from this immutable
  // snapshot) the probe compares words already in cache, as the
  // pipeline_table=2 hit it replaces. Without it (identity 0) the cold
  // objects' content hashes and the snapshot's strides are compared instead
  // (what draw_pipeline_cache_ verifies; GetOrCreatePipeline builds the vertex
  // input state from the strides), so the memo signature / material id alone
  // never stand for them.
  const auto full_compare = [&](const QuestLeanPipeEntry& entry) {
    if (entry.vertex_shader_hash != vertex_shader->hash ||
        entry.pixel_shader_hash != (pixel_shader ? pixel_shader->hash : 0) ||
        entry.vertex_declaration_hash != declaration->content_hash) {
      return false;
    }
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream)
      if (entry.strides[stream] != state.vertex_streams[stream].stride) return false;
    return true;
  };
  const auto matches = [&](const QuestLeanPipeEntry& entry) {
    return entry.pipeline && entry.key == key && entry.memo_signature == view.memo_signature &&
           entry.identity == identity && entry.vertex_shader == vertex_shader &&
           entry.pixel_shader == pixel_shader && entry.vertex_declaration == declaration &&
           (identity || full_compare(entry));
  };
  // Draws of one batch share their key: the last hit first, without a hash.
  if (quest_lean_pipe_mru_ && matches(*quest_lean_pipe_mru_)) {
    ++quest_lean_pipe_counts_[kQuestLeanPipeMruHits];
    return quest_lean_pipe_mru_;
  }
  if (quest_lean_pipe_table_.size() != kQuestLeanPipeEntries) return nullptr;
  const size_t base = size_t(QuestLeanMix(QuestLeanMix(QuestLeanMix(key.material, key.fixed),
                                                       key.context),
                                          key.draw_word) &
                             (kQuestLeanPipeEntries / 2 - 1)) *
                      2;
  for (size_t way = 0; way < 2; ++way) {
    QuestLeanPipeEntry& entry = quest_lean_pipe_table_[base + way];
    if (matches(entry)) return &entry;
  }
  return nullptr;
}

// After the old lookup (mode 1), or after a mode-2 miss built / found the
// pipeline: O4 on a hit, and the entry refreshed with the old result. A null
// pipeline (still compiling) is never stored.
void Gta4NativeGraphicsSystem::QuestLeanPipeObserve(const QuestLeanPipeKey& key,
                                                    const QuestDrawPipelineView& view,
                                                    uint64_t identity, VkPipeline hit,
                                                    VkPipeline pipeline) {
  auto& counts = quest_lean_pipe_counts_;
  if (hit && pipeline) {
    ++counts[kQuestLeanPipeO4Checks];
    if (hit != pipeline) {
      ++counts[kQuestLeanPipeO4Mismatches];
      ++quest_lean_pipe_o4_total_;
      if (g_quest_lean_p4_logs.fetch_add(1, std::memory_order_relaxed) < 16) {
        QuestLeanLog(fmt::format(
            "p4b O4 MISMATCH material={} fixed={} context={} draw={:016X} signature={:016X} "
            "pipeline {:016X} -> {:016X}",
            key.material, key.fixed, key.context, key.draw_word, view.memo_signature,
            QuestLeanHandleBits(hit), QuestLeanHandleBits(pipeline)));
      }
    }
  }
  if (!pipeline || pipeline == hit) return;
  if (quest_lean_pipe_table_.size() != kQuestLeanPipeEntries) {
    quest_lean_pipe_table_.assign(kQuestLeanPipeEntries, QuestLeanPipeEntry{});
    quest_lean_pipe_mru_ = nullptr;
  }
  const size_t base = size_t(QuestLeanMix(QuestLeanMix(QuestLeanMix(key.material, key.fixed),
                                                       key.context),
                                          key.draw_word) &
                             (kQuestLeanPipeEntries / 2 - 1)) *
                      2;
  QuestLeanPipeEntry* target = nullptr;
  // The way of the same key and identity first (draws of one key with and
  // without the hint keep their own ways instead of overwriting each other).
  for (size_t way = 0; way < 2 && !target; ++way) {
    const QuestLeanPipeEntry& entry = quest_lean_pipe_table_[base + way];
    if (entry.key == key && entry.identity == identity) target = &quest_lean_pipe_table_[base + way];
  }
  for (size_t way = 0; way < 2 && !target; ++way)
    if (!quest_lean_pipe_table_[base + way].pipeline) target = &quest_lean_pipe_table_[base + way];
  if (!target) {
    target = quest_lean_pipe_table_[base].last_use <= quest_lean_pipe_table_[base + 1].last_use
                 ? &quest_lean_pipe_table_[base]
                 : &quest_lean_pipe_table_[base + 1];
  }
  const NativePipelineState& state = *view.state;
  const NativeVertexDeclaration* declaration = state.vertex_declaration_resource.get();
  target->key = key;
  target->memo_signature = view.memo_signature;
  target->identity = identity;
  target->vertex_shader = state.vertex_shader_resource;
  target->pixel_shader = state.pixel_shader_resource;
  target->vertex_declaration = declaration;
  if (identity) {
    // Covered by the identity: the cold objects are not touched.
    target->vertex_shader_hash = 0;
    target->pixel_shader_hash = 0;
    target->vertex_declaration_hash = 0;
    target->strides = {};
  } else {
    target->vertex_shader_hash = state.vertex_shader_resource->hash;
    target->pixel_shader_hash = state.pixel_shader_resource ? state.pixel_shader_resource->hash : 0;
    target->vertex_declaration_hash = declaration->content_hash;
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream)
      target->strides[stream] = state.vertex_streams[stream].stride;
  }
  target->pipeline = pipeline;
  target->last_use = ++quest_lean_pipe_use_;
  quest_lean_pipe_mru_ = target;
  ++counts[kQuestLeanPipeInserts];
}

// ---------------------------------------------------------------------------
// Teardown and report
// ---------------------------------------------------------------------------

void Gta4NativeGraphicsSystem::QuestLeanRecorderReset() {
  ++quest_lean_renderer_epoch_;
  quest_lean_bind_table_.clear();
  quest_lean_bind_table_.shrink_to_fit();
  quest_lean_bind_stable_slots_.clear();
  quest_lean_bind_stable_slots_.shrink_to_fit();
  quest_lean_pipe_table_.clear();
  quest_lean_pipe_table_.shrink_to_fit();
  quest_lean_pipe_contexts_.clear();
  quest_lean_pipe_contexts_.shrink_to_fit();
  quest_lean_pipe_context_count_ = 0;
  quest_lean_pipe_last_context_id_ = 0;
  quest_lean_pipe_mru_ = nullptr;
}

void Gta4NativeGraphicsSystem::QuestLeanRecorderReport() {
  static_assert(kQuestLeanPipeCountCount <= std::tuple_size_v<decltype(quest_lean_pipe_counts_)>);
  const uint64_t now = rex::chrono::Clock::QueryHostTickCount();
  const uint64_t frequency = rex::chrono::Clock::QueryHostTickFrequency();
  if (!quest_lean_report_begin_) quest_lean_report_begin_ = now;
  ++quest_lean_report_frames_;
  if (!frequency ||
      double(now - quest_lean_report_begin_) < kQuestLeanReportSeconds * double(frequency)) {
    return;
  }
  const uint32_t frames = quest_lean_report_frames_;
  quest_lean_report_begin_ = now;
  quest_lean_report_frames_ = 0;
  const auto per = [frames](uint64_t value) { return QuestLeanPer(value, frames); };

  auto& b = quest_lean_bind_counts_;
  if (b[kQuestLeanBindWalks] || b[kQuestLeanBindAssigns]) {
    constexpr bool kSparse = QuestLeanPlannerHasSparse<NativeDescriptorWorkingSet<kTextureStageCount>,
                                                       std::array<uint64_t, kTextureStageCount>>();
    const uint64_t keyed = b[kQuestLeanBindKeyed];
    std::string misses;
    for (size_t reason = kQuestLeanBindMissFirst; reason <= kQuestLeanBindMissLast; ++reason) {
      misses += fmt::format("{}{}={}", reason == kQuestLeanBindMissFirst ? "" : " ",
                            kQuestLeanBindMissNames[reason - kQuestLeanBindMissFirst], b[reason]);
    }
    QuestLeanLog(fmt::format(
        "p4a: mode={} sparse={}{} views-fix={} frames={} walks={} keyed/f={:.0f} "
        "in-frame={:.1f}% xf={:.1f}% fallback={:.1f}% demoted={} miss[{}] observed={} "
        "failed={} xf-inserts={} dynamic={} wide={} rejects={} | O4 checks={} mismatches={} "
        "(realization={} masks={} slots={} views={} binding-id={}) self-checks={} same-slot={:.1f}% "
        "views-diverge={} | "
        "assigns/f={:.0f} sparse={} checks={} mismatches={} | verdict={}",
        REXCVAR_GET(gta4_quest_lean_bindings), REXCVAR_GET(gta4_quest_sparse_assign),
        kSparse ? "" : "(full)", REXCVAR_GET(gta4_quest_reuse_sampled_views), frames,
        b[kQuestLeanBindWalks], per(keyed), QuestLeanPercent(b[kQuestLeanBindInFrame], keyed),
        QuestLeanPercent(b[kQuestLeanBindCrossFrame], keyed),
        QuestLeanPercent(b[kQuestLeanBindFallbacks], keyed), b[kQuestLeanBindDemoted], misses,
        b[kQuestLeanBindObserved], b[kQuestLeanBindObservedFailed], b[kQuestLeanBindXfInserts],
        b[kQuestLeanBindXfDynamic], b[kQuestLeanBindXfWide], b[kQuestLeanBindXfRejects],
        b[kQuestLeanBindO4Checks], b[kQuestLeanBindO4Mismatches], b[kQuestLeanBindO4Realization],
        b[kQuestLeanBindO4Masks], b[kQuestLeanBindO4Slots], b[kQuestLeanBindO4Views],
        b[kQuestLeanBindO4BindingId], b[kQuestLeanBindSelfChecks],
        QuestLeanPercent(b[kQuestLeanBindO4SameSlot], b[kQuestLeanBindO4Checks]),
        b[kQuestLeanBindViewsDiverge], per(b[kQuestLeanBindAssigns]),
        b[kQuestLeanBindSparseAssigns], b[kQuestLeanBindSparseChecks],
        b[kQuestLeanBindSparseMismatches], quest_lean_bind_o4_total_ ? "FAIL" : "ok"));
    b.fill(0);
  }

  auto& p = quest_lean_pipe_counts_;
  if (p[kQuestLeanPipeLookups] || p[kQuestLeanPipeGated]) {
    const uint64_t lookups = p[kQuestLeanPipeLookups];
    QuestLeanLog(fmt::format(
        "p4b: mode={} frames={} lookups/f={:.0f} hits={:.1f}% (mru {:.1f}%) misses={} "
        "inserts={} gated/f={:.0f} no-identity={} contexts={} context-resets={} contexts-live={} | "
        "O4 checks={} mismatches={} | verdict={}",
        quest_lean_pipeline_mode_, frames, per(lookups),
        QuestLeanPercent(p[kQuestLeanPipeHits], lookups),
        QuestLeanPercent(p[kQuestLeanPipeMruHits], lookups), p[kQuestLeanPipeMisses],
        p[kQuestLeanPipeInserts], per(p[kQuestLeanPipeGated]), p[kQuestLeanPipeNoIdentity],
        p[kQuestLeanPipeContextsInterned],
        p[kQuestLeanPipeContextResets], quest_lean_pipe_context_count_,
        p[kQuestLeanPipeO4Checks], p[kQuestLeanPipeO4Mismatches],
        quest_lean_pipe_o4_total_ ? "FAIL" : "ok"));
    p.fill(0);
  }
}
