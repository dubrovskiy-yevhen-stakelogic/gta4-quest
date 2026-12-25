// Track C C-0 step 3 (as built): THE OUTPUT SLOT of the prepared bindings of a native item -- a RECORDER-OWNED side
// block, one slot per kDraw item, indexed by the kDraw index, holding only RECORDER-TIME fields. Never a NativeCommand
// (lesson 1: the C-1 T1 binding holder pool is a NativeCommand; this replaces it for item space).
//
// WHAT MOVES HERE (the field set, pinned by quest/ndp/tests/r4_core_check.py C4):
//   exactly what PrepareFrameTextures' binding memo writes to a successful draw before its indexed publication
//   (graphics_system.cpp, PrepareFrameTextures' `memo_apply` lambda: "Everything the full path writes ...") plus the
//   binding id the walk issues next to it (quest_binding_id, T2):
//     descriptor_page / descriptor_copy, image / sampler / cached descriptor epochs, the texture / sampler descriptor
//     indices, draw_descriptor_sets, binding_realization, realized_image_mask / realized_sampler_mask,
//     guest_null_texture_mask, failed_texture_mask, bindings_prepared, quest_sampled_views, quest_binding_id;
//   and the two TEMPORAL fields the recorder writes per command at record time (item 5: "descriptor page / copy /
//   indices, temporal fields"): temporal_composite_mode (the temporal plan, temporal/native_renderer.inc: the F6
//   composite's mode 2, its prefilter's 1) and split_postfx_applied (the recorder's per-draw split-DOF result,
//   graphics_system.cpp). Neither is part of the binding reuse (NdpPrepCopy does not copy them, as
//   CopyNativePreparedTextureBindings does not).
//   room_light_input_bindings (a diagnostic heap sidecar of light-role draws) does not move: a native is a G / atlas
//   draw, never a light role; the slot keeps a no-op stand-in (NdpNoSidecar) so the walk's copy rule reads the same.
// WHAT DOES NOT: every worker-time fact (NdpDraw's record fields, the interns, tex_sig, the boolean stamp, the ring
// offsets): the worker writes those, the recorder only reads them (Q9: "recorder-time fields only").
//
// THE FIELD NAMES ARE NativeCommand's, AND SO ARE THEIR TYPES AND DEFAULTS (r4_core_check C4 compares each [r6 fields]
// initializer with NativeCommandHot's; the production static_asserts compare the types): a slot is read exactly as a
// command's prepared fields are -- the R4 cores read `v.Prep().descriptor_page` from a CmdView (the command itself)
// or an NdpView (this slot) alike, and NdpPrepCopy below is CopyNativePreparedTextureBindings' text over two types
// (a command <-> native reuse in the walk, in either direction). The production instantiation (quest/ndp/
// ndp_r4_cmd.inc NdpPrepR) static_asserts each field's type against NativeCommand's.
//
// LIFETIME (one block per recorder; the recorder records one frame at a time):
//   Begin(frame, n)   at the recorder's start of recorded frame `frame` (a serial that grows by 1 per recorded frame,
//                     never 0), before the first recorder-time writer of the frame (the temporal plan, the PFT walk),
//                     with its kDraw count n. Slots keep their capacity; nothing is cleared. A Begin of the frame that
//                     is open (same serial and n) is a RE-ENTRY and keeps every slot: PrepareFrameTextures calls itself
//                     on the indexed -> cached capacity fallback, and that second walk sees the first walk's fields as
//                     a command does (counted `rebegin`, not a must-zero).
//                     Fail-safe: a serial that does not grow (0, or <= the last Begin's: a restarted counter, a reused
//                     block) is counted `order` AND forgets every stamp, so no slot stamped by an earlier frame can
//                     ever pass as opened; a Begin while a frame is still open (End missed) is counted `unended`.
//   Open(k)           the walk's write of item k: the first Open of k in this frame resets the slot to its defaults
//                     (an expansion is a FRESH command: its recorder-time fields start at their initializers), a later
//                     Open of k keeps what the walk wrote (a second walk over one command sees the first's fields).
//   Read(k)           every reader of frame `frame` (the R4 cores via NdpView, the merges of R8, RIP): the slot only
//                     when k < n and it was opened in this frame; else nullptr and a must-zero counter.
//   End()             after RecordNativeFrame of that frame: every later read is refused (stale) until the next Begin.
// Nothing after the recording reads a slot: the descriptor indices are baked into the shared block / descriptor sets
// at record time, and the descriptor PAGE an index names stays owned by its frame slot and fence (unchanged). The
// walk's in-frame reuse (QuestLeanTryBindings' (a), the previous / cached prepared draw) only reads sources of the
// same walk; the cross-frame P4a path reads its table entries, never a command or a slot of an earlier frame.
//
// std-only. Included at global scope by the host tests (quest/ndp/tests/ndp_r4_tests.cpp) and, with
// NDP_R3_IN_NAMESPACE defined, inside the renderer's namespace by quest/ndp/ndp_r4_cmd.inc (then it includes nothing:
// graphics_system.cpp has every std header it needs already).
#pragma once

#ifndef NDP_R3_IN_NAMESPACE
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>
#endif

namespace quest_r6 {

// room_light_input_bindings on a native: no sidecar ever (CopyNativePreparedTextureBindings resets it on a copy).
struct NdpNoSidecar {
  constexpr void reset() noexcept {}
};

// One native item's prepared bindings. Realization = NativeBindingRealization, View = VkImageView, Set =
// VkDescriptorSet, kStages = kTextureStageCount (26) in production; host mocks in the tests.
template <class Realization, class View, class Set, size_t kStages, size_t kSets = 1>
struct NdpPrep {
  // [r6 fields]
  uint32_t descriptor_page = UINT32_MAX;
  uint32_t descriptor_copy = 0;
  uint64_t image_descriptor_epoch = 0;
  uint64_t sampler_descriptor_epoch = 0;
  uint64_t cached_descriptor_epoch = 0;
  uint64_t quest_binding_id = 0;
  uint32_t realized_image_mask = 0;
  uint32_t realized_sampler_mask = 0;
  uint32_t guest_null_texture_mask = 0;
  uint32_t failed_texture_mask = 0;
  bool bindings_prepared = false;
  uint8_t temporal_composite_mode = 0;
  bool split_postfx_applied = false;
  std::array<uint32_t, kStages> texture_descriptor_indices{};
  std::array<uint32_t, kStages> sampler_descriptor_indices{};
  std::array<Realization, kStages> binding_realization{};
  std::array<View, kStages> quest_sampled_views{};
  std::array<Set, kSets> draw_descriptor_sets{};
  NdpNoSidecar room_light_input_bindings{};
  // [r6 end fields]
};

// The fields of the slot, one bit each (NdpPrepDiff's result; the order of [r6 fields]).
enum NdpPrepField : uint32_t {
  kPfPage, kPfCopy, kPfImageEpoch, kPfSamplerEpoch, kPfCachedEpoch, kPfBindingId, kPfImageMask, kPfSamplerMask,
  kPfGuestNull, kPfFailed, kPfPrepared, kPfTemporal, kPfSplit, kPfTexIdx, kPfSampIdx, kPfRealization, kPfViews, kPfSets, kPfCount
};

// [r6 copy]
// The walk's reuse rule over two types (a command or a slot on either side): CopyNativePreparedTextureBindings
// (native_prepared_bindings.h), textually, after r4_core_check's one substitution (its signature).
template <typename From, typename To>
void NdpPrepCopy(const From& previous, To& next) {
  next.descriptor_page=previous.descriptor_page; next.descriptor_copy=previous.descriptor_copy;
  next.image_descriptor_epoch=previous.image_descriptor_epoch;
  next.sampler_descriptor_epoch=previous.sampler_descriptor_epoch;
  next.cached_descriptor_epoch=previous.cached_descriptor_epoch;
  next.texture_descriptor_indices=previous.texture_descriptor_indices;
  next.sampler_descriptor_indices=previous.sampler_descriptor_indices;
  next.draw_descriptor_sets=previous.draw_descriptor_sets;
  next.binding_realization=previous.binding_realization;
  next.realized_image_mask=previous.realized_image_mask;
  next.realized_sampler_mask=previous.realized_sampler_mask;
  next.guest_null_texture_mask=previous.guest_null_texture_mask;
  next.failed_texture_mask=0; next.bindings_prepared=true;
  // Never copy diagnostic-owned objects from another draw.
  next.room_light_input_bindings.reset();
}
// [r6 end copy]

// [r6 take]
// Every recorder-time field of `c` into the slot (what the walk left on a command: the host oracle's "expansion" side,
// and the transfer of a command's result to a native item when C-1 needs one). Covers every [r6 fields] entry but the
// sidecar (r4_core_check C4).
template <typename C, typename P>
void NdpPrepTake(const C& c, P& p) {
  p.descriptor_page = c.descriptor_page;
  p.descriptor_copy = c.descriptor_copy;
  p.image_descriptor_epoch = c.image_descriptor_epoch;
  p.sampler_descriptor_epoch = c.sampler_descriptor_epoch;
  p.cached_descriptor_epoch = c.cached_descriptor_epoch;
  p.quest_binding_id = c.quest_binding_id;
  p.realized_image_mask = c.realized_image_mask;
  p.realized_sampler_mask = c.realized_sampler_mask;
  p.guest_null_texture_mask = c.guest_null_texture_mask;
  p.failed_texture_mask = c.failed_texture_mask;
  p.bindings_prepared = c.bindings_prepared;
  p.temporal_composite_mode = c.temporal_composite_mode;
  p.split_postfx_applied = c.split_postfx_applied;
  p.texture_descriptor_indices = c.texture_descriptor_indices;
  p.sampler_descriptor_indices = c.sampler_descriptor_indices;
  p.binding_realization = c.binding_realization;
  p.quest_sampled_views = c.quest_sampled_views;
  p.draw_descriptor_sets = c.draw_descriptor_sets;
}
// [r6 end take]

// [r6 diff]
// The fields that differ between two holders of the prepared fields (a command and a slot, or two of either); bit k =
// NdpPrepField k. The host oracle's compare (new-vs-old: a native's slot against its expansion's command).
template <typename A, typename B>
uint32_t NdpPrepDiff(const A& a, const B& b) {
  uint32_t d = 0;
  if (a.descriptor_page != b.descriptor_page) d |= 1u << kPfPage;
  if (a.descriptor_copy != b.descriptor_copy) d |= 1u << kPfCopy;
  if (a.image_descriptor_epoch != b.image_descriptor_epoch) d |= 1u << kPfImageEpoch;
  if (a.sampler_descriptor_epoch != b.sampler_descriptor_epoch) d |= 1u << kPfSamplerEpoch;
  if (a.cached_descriptor_epoch != b.cached_descriptor_epoch) d |= 1u << kPfCachedEpoch;
  if (a.quest_binding_id != b.quest_binding_id) d |= 1u << kPfBindingId;
  if (a.realized_image_mask != b.realized_image_mask) d |= 1u << kPfImageMask;
  if (a.realized_sampler_mask != b.realized_sampler_mask) d |= 1u << kPfSamplerMask;
  if (a.guest_null_texture_mask != b.guest_null_texture_mask) d |= 1u << kPfGuestNull;
  if (a.failed_texture_mask != b.failed_texture_mask) d |= 1u << kPfFailed;
  if (a.bindings_prepared != b.bindings_prepared) d |= 1u << kPfPrepared;
  if (a.temporal_composite_mode != b.temporal_composite_mode) d |= 1u << kPfTemporal;
  if (a.split_postfx_applied != b.split_postfx_applied) d |= 1u << kPfSplit;
  if (a.texture_descriptor_indices != b.texture_descriptor_indices) d |= 1u << kPfTexIdx;
  if (a.sampler_descriptor_indices != b.sampler_descriptor_indices) d |= 1u << kPfSampIdx;
  if (a.binding_realization != b.binding_realization) d |= 1u << kPfRealization;
  if (a.quest_sampled_views != b.quest_sampled_views) d |= 1u << kPfViews;
  if (a.draw_descriptor_sets != b.draw_descriptor_sets) d |= 1u << kPfSets;
  return d;
}
// [r6 end diff]

// The block's counters. opened / reads / rebegin: activity (a read is one native item: NdpView reads its slot once);
// stale (a read with no frame open: before Begin or after End), oob (k >= the frame's kDraw count, or an Open with no
// frame), unopened (a read of a slot the walk did not open in this frame), order (a Begin whose serial does not grow)
// and unended (a Begin while a frame is open: End missed) are MUST-ZEROS once C-1 reads natives through the block.
struct NdpPrepCounts {
  uint64_t frames = 0, opened = 0, reads = 0, rebegin = 0;
  uint64_t stale = 0, oob = 0, unopened = 0, order = 0, unended = 0;
  uint64_t MustZero() const { return stale + oob + unopened + order + unended; }
};

template <class Prep>
struct NdpPrepBlock {
  static_assert(std::is_trivially_copyable_v<Prep>, "R6: a slot is plain data, never an owning object");
  uint64_t frame = 0;  // the recorded frame this block serves (0: none -- before the first Begin, after End)
  uint64_t last = 0;   // the serial of the last Begin
  size_t n = 0;        // the frame's kDraw count
  std::vector<Prep> slots;      // by kDraw index; capacity kept across frames
  std::vector<uint64_t> stamp;  // the frame that last opened slot k (0: never)
  mutable NdpPrepCounts counts;

  void Begin(uint64_t frame_serial, size_t n_draws) {
    if (frame_serial && frame_serial == frame && n_draws == n) {  // the open frame again (PFT's fallback re-entry)
      ++counts.rebegin;
      return;
    }
    if (frame) ++counts.unended;
    if (!frame_serial || frame_serial <= last) {
      ++counts.order;
      std::fill(stamp.begin(), stamp.end(), uint64_t(0));  // no earlier stamp may match this or a later serial
    }
    frame = frame_serial;
    last = frame_serial;
    n = n_draws;
    if (slots.size() < n) {
      slots.resize(n);
      stamp.resize(n, 0);
    }
    ++counts.frames;
  }
  Prep* Open(size_t k) {
    if (!frame || k >= n) {
      ++counts.oob;
      return nullptr;
    }
    if (stamp[k] != frame) {
      slots[k] = Prep{};
      stamp[k] = frame;
    }
    ++counts.opened;
    return &slots[k];
  }
  const Prep* Read(size_t k) const {
    ++counts.reads;
    if (!frame) {
      ++counts.stale;
      return nullptr;
    }
    if (k >= n) {
      ++counts.oob;
      return nullptr;
    }
    if (stamp[k] != frame) {
      ++counts.unopened;
      return nullptr;
    }
    return &slots[k];
  }
  void End() {
    frame = 0;
    n = 0;
  }
};

}  // namespace quest_r6
