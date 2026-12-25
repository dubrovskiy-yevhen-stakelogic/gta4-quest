// The pure decisions of gta4_quest_nd_post, the presentation tail after the frame (the window paint
// and the guest -> XR ring copy), and of its same-frame oracle (gta4_quest_nd_post_oracle*).
// Standalone (std only): included at global scope by quest/xr/quest_xr.cpp,
// glue/rexglue-sdk-main/src/ui/vulkan/vulkan_presenter.cpp and the host test
// quest/deferred/tests/nd_post_plan_tests.cpp; #pragma once makes a second include a no-op.
//
// THE TAIL TODAY: T7 RecordPresent (813 -> 885, the presenter's RGBA16F guest output image of the
// mailbox) is the last pass of the frame; 885 then has two readers on the presenter thread, per
// PaintAndPresentImpl call (~1.93 per game frame):
//   (a) the XR guest copy: BeginGuestCopy blits 885 + its right-eye twin into a free RGBA8 ring slot,
//       the XR thread copies the newest finished slot into the XR swapchain;
//   (b) the window paint: acquire an Android swapchain image (1440x1488, --android_surface), draw
//       885 into it, queue-present. The window is never composited while the immersive XR session
//       runs: 0.47 ms GPU per paint, ~0.99 ms per game frame, nothing visible.
// A repaint consumes the SAME mailbox image (ConsumeGuestOutput returns the current ready image when
// nothing new was published) and copies it again into a new slot: identical bytes, a new ring serial.
//
// BITS (gta4_quest_nd_post, live; default 7, 0 = the tail above unchanged):
//   1  P1 XR-only paint: while XR is active a paint that does not execute UI drawers does
//      Consume -> AcquireAccess -> guest copy -> paced-publication accept and returns kPresented;
//      no swapchain acquire, no window draw, no queue-present. (b) is gone, (a) is unchanged.
//   2  P2 copy once per publication: a guest copy whose key (guest image, right-eye image + layer,
//      extent, publication serial, ring generation) equals the last submitted copy, while the slot
//      of that copy still holds it, is skipped. The ring then still offers that slot (the XR thread
//      already showed it or will), so the XR swapchain receives the same bytes.
//   4  P1-ui (needs bit 1): also UI-drawer paints are XR-only while XR is active, except one full
//      window paint per gta4_quest_nd_post_ui_ms (UI tick; NdPostPlanPaint).
// Both are exact by construction: P1 removes a pass whose output nobody reads; P2 removes a copy
// whose output equals bytes already in the ring (the mailbox image of one publication is not
// written while the consumer holds it: presenter.cpp RefreshGuestOutput writes only the writable
// image, never the acquired or the ready one).
// P1 synchronization without the window paint: the producer's next write into a mailbox image starts
// with its acquire barrier (graphics_system.cpp, srcStage kGuestOutputInternalStageMask = FS | CS,
// oldLayout SHADER_READ_ONLY); the guest copy ends with RecordGuestCopy's `after` barrier (TRANSFER
// -> FS | CS | TRANSFER, back to SHADER_READ_ONLY). Same queue, so the two barriers form an execution
// dependency chain: the copy's TRANSFER read and its layout transition still happen before the
// producer's write, exactly as when the window paint's FS read followed the copy. The window paint
// itself only SAMPLES 885 (fragment shader); it never touches the ring or the XR swapchain, and it
// leaves 885 in SHADER_READ_ONLY (no layout change of its own).
#pragma once

#include <cstddef>
#include <cstdint>

constexpr uint32_t kNdPostNoWindowPaint = 1;  // P1
constexpr uint32_t kNdPostCopyOnce = 2;       // P2
constexpr uint32_t kNdPostUiTick = 4;         // P1-ui (with bit 1): UI drawers tick at a low rate
constexpr uint32_t kNdPostKnownBits = kNdPostNoWindowPaint | kNdPostCopyOnce | kNdPostUiTick;

// ---- P1: the window paint ------------------------------------------------------------------
enum NdPostPaintReason : uint32_t {
  kNdPostPaintXrOnly = 0,     // P1 taken: XR copy only
  kNdPostPaintOff,            // bit 1 clear: today's paint
  kNdPostPaintXrInactive,     // no XR session (the window is the only output)
  kNdPostPaintUiDrawers,      // a UI-thread paint that executes UI drawers (ImGui dialogs)
  kNdPostPaintGenerated,      // a generated-frame pair selected or pending (after the consume)
  kNdPostPaintReasonCount
};

inline const char* NdPostPaintReasonName(NdPostPaintReason reason) {
  switch (reason) {
    case kNdPostPaintXrOnly: return "xr_only";
    case kNdPostPaintOff: return "off";
    case kNdPostPaintXrInactive: return "xr_inactive";
    case kNdPostPaintUiDrawers: return "ui";
    case kNdPostPaintGenerated: return "generated";
    default: return "?";
  }
}

// Before the consume. UI drawers run only inside the window paint (their draw lists and any state
// they advance per frame): without bit 4 such a paint keeps today's path.
// On Android ImGui dialogs are ALWAYS registered (gta4_app.cpp OnCreateDialogs: ContextTouchOverlay,
// TextChatDialog), so every UI-thread paint executes UI drawers and bit 1 alone was never taken
// (paints xr_only 0, ui ~54/s). Bit 4 (with bit 1): a UI-drawer paint while XR is active is XR-only
// too, except one full window paint (UI drawers executed: ImGui NewFrame with the real DeltaTime,
// dialog Draw side effects such as the touch-settings flush and notification timers) when the last
// one is at least ui_tick_ms old. Exact for the XR output: the window paint never touches the ring
// or the XR swapchain, and nothing the window shows is visible in the immersive session (the window
// is not composited); only the UI tick rate of invisible dialogs changes.
// since_ui_paint_ms: ms since the last full paint that executed UI drawers (UINT64_MAX = none yet).
inline NdPostPaintReason NdPostPlanPaint(uint32_t bits, bool xr_active, bool execute_ui_drawers,
                                         uint64_t since_ui_paint_ms = UINT64_MAX,
                                         uint32_t ui_tick_ms = 250) {
  if (!(bits & kNdPostNoWindowPaint)) return kNdPostPaintOff;
  if (!xr_active) return kNdPostPaintXrInactive;
  if (execute_ui_drawers) {
    if (!(bits & kNdPostUiTick)) return kNdPostPaintUiDrawers;
    if (since_ui_paint_ms >= uint64_t(ui_tick_ms)) return kNdPostPaintUiDrawers;  // the UI tick
  }
  return kNdPostPaintXrOnly;
}

// After the consume: frame generation (GeneratedFrameDelivery) pairs a generated and a real image
// over two window presents; the XR-only paint never takes part in that protocol.
inline NdPostPaintReason NdPostPlanPaintAfterConsume(bool mailbox_has_generated_frame,
                                                     bool generated_frame_pending) {
  if (mailbox_has_generated_frame || generated_frame_pending) return kNdPostPaintGenerated;
  return kNdPostPaintXrOnly;
}

// ---- the ring (quest_xr.cpp Slot states) ---------------------------------------------------
enum NdPostSlotState : int { kNdPostSlotFree = 0, kNdPostSlotWriting, kNdPostSlotReady,
                             kNdPostSlotReading };

struct NdPostSlotView {
  int state = kNdPostSlotFree;
  uint64_t serial = 0;
};

// The slot a new guest copy writes: free, or ready and not the newest ready one; the oldest such
// (lowest serial). Pinned slots (an oracle readback or fence still pending on them; -1 = none) are
// never chosen. With both pins -1 this is exactly BeginGuestCopy's choice before R10-post.
inline int NdPostChooseSlot(const NdPostSlotView* slots, int count, int pin_a = -1,
                            int pin_b = -1) {
  uint64_t newest = 0;
  for (int i = 0; i < count; ++i) {
    if (slots[i].state == kNdPostSlotReady && slots[i].serial > newest) newest = slots[i].serial;
  }
  int chosen = -1;
  for (int i = 0; i < count; ++i) {
    if (i == pin_a || i == pin_b) continue;
    const NdPostSlotView& slot = slots[i];
    if (slot.state == kNdPostSlotFree ||
        (slot.state == kNdPostSlotReady && slot.serial != newest)) {
      if (chosen < 0 || slot.serial < slots[chosen].serial) chosen = i;
    }
  }
  return chosen;
}

// ---- P2: one copy per publication ----------------------------------------------------------
struct NdPostCopyKey {
  uint64_t guest = 0;        // VkImage of the guest output (885)
  uint64_t guest_right = 0;  // its right-eye twin (0 = mono)
  uint32_t right_layer = 0;  // layer of the right eye in guest_right (layered twins)
  uint32_t width = 0, height = 0;
  uint64_t publication = 0;  // Presenter publication serial (0 = unknown: never a repeat)
  uint64_t ring_generation = 0;
};

inline bool NdPostSameKey(const NdPostCopyKey& a, const NdPostCopyKey& b) {
  return a.guest == b.guest && a.guest_right == b.guest_right && a.right_layer == b.right_layer &&
         a.width == b.width && a.height == b.height && a.publication == b.publication &&
         a.ring_generation == b.ring_generation;
}

// The last guest copy that was SUBMITTED (EndGuestCopy with submitted = true).
struct NdPostLastCopy {
  bool valid = false;
  NdPostCopyKey key;
  int slot = -1;
  uint64_t serial = 0;
};

enum NdPostCopyReason : uint32_t {
  kNdPostCopyRepeat = 0,   // P2: skip, the ring already holds this publication
  kNdPostCopyOff,          // bit 2 clear: copy (today)
  kNdPostCopyUnknown,      // publication 0 (caller without a serial): copy
  kNdPostCopyNew,          // no last copy, or a different key: copy
  kNdPostCopySlotLost,     // same key, but the last slot no longer holds that copy: copy
  kNdPostCopyReasonCount
};

inline const char* NdPostCopyReasonName(NdPostCopyReason reason) {
  switch (reason) {
    case kNdPostCopyRepeat: return "repeat";
    case kNdPostCopyOff: return "off";
    case kNdPostCopyUnknown: return "unknown";
    case kNdPostCopyNew: return "new";
    case kNdPostCopySlotLost: return "slot_lost";
    default: return "?";
  }
}

// `last_slot` = the current view of last.slot (ignored when last is not valid). The slot still
// holds the copy while its serial is the copy's serial and it is not free (writing = the copy is
// in flight on the same queue; ready / reading = finished).
inline NdPostCopyReason NdPostPlanCopy(uint32_t bits, const NdPostCopyKey& key,
                                       const NdPostLastCopy& last,
                                       const NdPostSlotView& last_slot) {
  if (!(bits & kNdPostCopyOnce)) return kNdPostCopyOff;
  if (!key.publication) return kNdPostCopyUnknown;
  if (!last.valid || last.slot < 0 || !NdPostSameKey(key, last.key)) return kNdPostCopyNew;
  if (last_slot.state == kNdPostSlotFree || last_slot.serial != last.serial) {
    return kNdPostCopySlotLost;
  }
  return kNdPostCopyRepeat;
}

// ---- the oracle (gta4_quest_nd_post_oracle N, _items, _neg) --------------------------------
// o1 (item bit 1): an actual guest copy; in the SAME submit, after it, a reference blit of the same
//    guest image(s) recorded fresh by RecordGuestCopy (the old path's commands) into two scratch
//    images, then a readback of the ring slot just written and of the references: ring == ref byte
//    for byte in both eyes. Proves that the XR content of P1 paints is today's copy.
// o2 (item bit 2): a P2 repeat (no copy): in a submit of its own, a fresh reference blit of the
//    repeat's guest image(s) and a readback of the slot that holds the publication: equal in both
//    eyes. Proves the skip left exactly the bytes the dropped copy would have written.
// Negative controls (gta4_quest_nd_post_oracle_neg; differences REQUIRED):
//    1 = the reference blit reads the guest shifted by one texel in x (both items);
//    2 = stale: on an o1 event the readback reads the PREVIOUS publication's slot instead of the
//        new one (what a P2 that wrongly skipped a new publication would show), item o3.
enum NdPostOracleItem : uint32_t { kNdPostO1Copy = 1, kNdPostO2Repeat = 2 };

// Every n-th event of `item` (counted per item) is sampled when the item is enabled (items 0 = all).
inline bool NdPostOracleDue(uint32_t n, uint32_t items, uint32_t item, uint32_t& counter) {
  if (!n) return false;
  if (items && !(items & item)) return false;
  return (++counter % n) == 0;
}

struct NdPostBlitRegion {
  int32_t src_x0 = 0, src_x1 = 0;
  int32_t dst_x0 = 0, dst_x1 = 0;
};

// The x range of the reference blit: the same as the copy (neg != 1), or shifted by one texel
// (neg 1): source texels 1..w-1 into destination 0..ring_w-2 (the last column stays undefined:
// it differs too, which only strengthens a control that requires differences).
inline NdPostBlitRegion NdPostReferenceRegion(uint32_t width, uint32_t ring_width, uint32_t neg) {
  NdPostBlitRegion r;
  r.src_x1 = int32_t(width);
  r.dst_x1 = int32_t(ring_width);
  if (neg == 1 && width > 1 && ring_width > 1) {
    r.src_x0 = 1;
    r.dst_x1 = int32_t(ring_width) - 1;
  }
  return r;
}

inline size_t NdPostCountDiff(const uint8_t* a, const uint8_t* b, size_t bytes) {
  size_t diff = 0;
  for (size_t i = 0; i < bytes; ++i) diff += a[i] != b[i];
  return diff;
}

// One sample's verdict: an exact sample needs 0 differing bytes in every eye that was read; a
// negative control needs differences in every eye that was read (a control that found nothing
// did not prove the comparison can fail). eyes_read: 1 = left only (mono frame), 2 = both.
enum NdPostVerdict : uint32_t { kNdPostPass = 0, kNdPostFail, kNdPostControlOk, kNdPostControlFailed };

inline NdPostVerdict NdPostJudge(uint32_t neg, size_t diff_left, size_t diff_right,
                                 uint32_t eyes_read) {
  const bool right = eyes_read >= 2;
  if (neg) {
    return (diff_left && (!right || diff_right)) ? kNdPostControlOk : kNdPostControlFailed;
  }
  return (diff_left || (right && diff_right)) ? kNdPostFail : kNdPostPass;
}

inline const char* NdPostVerdictName(NdPostVerdict verdict) {
  switch (verdict) {
    case kNdPostPass: return "PASS";
    case kNdPostFail: return "FAIL";
    case kNdPostControlOk: return "CONTROL_OK";
    case kNdPostControlFailed: return "CONTROL_FAILED";
    default: return "?";
  }
}
