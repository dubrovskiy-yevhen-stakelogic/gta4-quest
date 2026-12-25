// SDC SR1 step 2b, part 1: the worker's placement of a record that links to nothing -- a lone draw, or a run head
// before its first member is known -- as slot 0 of a record window of its own. std-only (host test
// quest/sdc/tests/sdc_place_tests.cpp). NOT wired into the worker yet: this is the rule the retained path's "run
// without an expanded head" needs, pinned against the writer it extends.
//
// TODAY (quest/deferred/nd_af_runs_plan.h NdAfWorkerStep): a draw gets a window slot only through a link. A head is
// placed one draw LATE -- when the next draw links to it, a window opens with the head as slot 0 and that draw as slot
// 1 -- and a lone draw is never placed. So a head or a lone draw can only be drawn by the old body (its constants come
// from its own stock bindings, not from a record).
//
// THE RULE. SdcStepAlone places the draw at once: any open window closes (as for every non-linking draw), a window of
// one record opens (prefix = this draw's VS bank, exactly the form of a chunk start). If the next draw links, the
// unchanged NdAfWorkerStep appends it as slot 1 -- the window then holds the same members in the same slots, with the
// same prefix, as the late form would have written; the cursor ends at the same byte. If nothing links, the window
// closes with one member: 4112 + R * 16 bytes of the ring (rounded up to 64 at the next window start).
#pragma once

#include <cstdint>

#include "../deferred/nd_af_runs_plan.h"

// The step of a draw that does not link (`regs` = the size of its record list; 0 = it has none: unplaced).
inline NdAfWorkerPlace SdcStepAlone(NdAfWorkerWindow& w, uint32_t serial, uint32_t regs) {
  NdAfWorkerPlace p = NdAfWorkerStep(w, serial, false, regs);  // the serial reset and the close of an open window
  if (regs == 0 || NdAfWindowCap(regs) < 1) return p;
  const uint64_t start = NdAfRingWindowStart(w.cursor);
  if (start == UINT64_MAX) {
    ++w.full;
    return p;
  }
  w.open = true;
  w.start = start;
  w.nwin = 1;
  w.regs = regs;
  w.cursor = start + kNdAfWinRecords + uint64_t(regs) * 16;
  ++w.windows;
  ++w.records;
  p.open_window = true;
  p.placed = true;
  p.start = start;
  p.q = 0;
  p.nwin = 1;
  return p;
}

// Ring bytes a window of `members` records of `regs` registers takes up to the next window start.
constexpr uint64_t SdcWindowRingBytes(uint32_t members, uint32_t regs) {
  const uint64_t used = kNdAfWinRecords + uint64_t(members) * regs * 16;
  return (used + kNdAfRingAlign - 1) & ~uint64_t(kNdAfRingAlign - 1);
}
