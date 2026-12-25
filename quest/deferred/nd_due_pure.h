// The PURE forms of the two index-keyed due predicates of the record loop's fast-path due list (graphics_system.cpp
// kSlowDue), std-only and host-tested (tests/nd_af_head_tests.cpp TestDuePure).
//
// WHY. A G native's proof (quest/ndp/ndp_g_walk.inc NdAfHeadProveNative) runs at its run HEAD, earlier than the record
// loop reaches the native's carrier, and must refuse a native whose carrier index carries a planned due (the record
// loop's slow path would have handed it to the due's hook). The stateful predicates write recorder state: NdR4Due
// writes `s.cur` / `s.cur_index` (read by the R4 hooks), NdR3ChainDue writes `e_cur`, `d3.p11_seen`,
// `d3.run_end_pending`, the D3 window flags and `d3.stop_at`. Calling them at head time would leave a dangling view
// pointer in that state and mark D3 points as reached early. The terms below are the predicates' return values
// alone: NdR4Due / NdR3ChainDue now compute their verdict through them (the same expressions, factored), so pure ==
// stateful by construction; the host test pins the factored terms against a transcription of the pre-S2 bodies.
#pragma once

#include <cstddef>
#include <cstdint>

// NdR4Due's verdict (nd_r4.inc) on R4 state `s` for `command` at `index` (no state written). `item_o1` =
// kNdR4ItemO1; S = NdR4State (S::kSkipped) or the host test's mock.
template <typename S, typename C>
bool NdR4DueTerms(const S& s, const C* command, size_t index, uint32_t item_o1) {
  if (s.rn && !s.rn_e1 && command == s.s2_first) return true;
  if (s.rn_e1 && !s.rn_e2 && command == s.ps31) return true;
  if (s.g0_alt_due && index > s.ps41_index) return true;
  if (s.x10_due && command == s.s2_first) return true;
  if (s.x6_due && index > s.ps41_index) return true;
  if (s.ps31_index != SIZE_MAX && index > s.ps31_index &&
      (s.o2_due || (s.live && s.stage == S::kSkipped && !s.fold_wait && !s.f1_late && !s.nops41) ||
       (s.path == 2 && s.o.building && uint32_t(s.o.item) == item_o1)))
    return true;
  return false;
}

// NdR3ChainDue's return expression (nd_r3_chain.inc) on chain state `s` for `command`, with the two D3 terms the
// function computes from the command (`d3_compare_before`, `d3_stop`) and the frame bits (`frame_bits`,
// nd_r3_chain_frame_). S = NdR3ChainState or the host test's mock.
template <typename S, typename C>
bool NdR3ChainDueTerms(const S& s, const C* command, uint32_t frame_bits, bool d3_compare_before, bool d3_stop) {
  return (s.d2.in_window && s.d2.end == command) || (s.d4.in_window && s.d4.end == command) ||
         (s.d3.pending && s.d3.check == command) || (s.d3.compare_due && s.d3.check == command) ||
         d3_compare_before || d3_stop ||
         (s.e_next == command && command && ((frame_bits & 8u) || (s.e_discharged && s.e_sample)));
}
