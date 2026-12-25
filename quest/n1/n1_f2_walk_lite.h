// The three command scans of N1F2WalkPlan (quest/n1/n1_f2.inc) over the worker's NdCmdLite records
// (quest/deferred/nd_cmd_lite.h) instead of the ~3 KB NativeCommands - same answers, the records are 64 B and the
// generations one contiguous array.
//
// Pure header: std + nd_cmd_lite.h only (host test quest/n1/tests/n1_f2_lite_tests.cpp, the old loops transcribed as
// the reference and the records built by the SAME NdLitePack). Included at global scope (the test) and inside namespace
// rex::graphics::gta4_native (graphics_system.cpp through n1_f2.inc, after nd_cmd_lite.h): no namespace of its own,
// every name starts with N1F2Lite, every function is inline.
//
// THE SCANS (the old loops of N1F2WalkPlan, gta4_quest_n1_f2_lite 0):
//   T1   per used stage of T4 with a texture of generation g: backward from T4, the first command that is a resolve with
//        a destination of generation g and the ResolveCommand bytes (others skipped) - its index, or none;
//   P    prev823: forward over [0, T1): a resolve with destination generation g823 ends the scan; every other command
//        that samples g823 at a used stage with a texture counts once;
//   A    after T4 (the part of the old (T1, n) loop past T4 - the (T1, T4) part stays on the commands: it needs the
//        render targets and the resolve bytes): a resolve into g823 counts r823; any other command sampling g823 counts
//        s823 (the first stage in stage order is the offender log's stage).
// THE RECORDS (nd_cmd_lite_fill.inc NdLiteFactsOf): a resolve's `a` = its destination's generation or 0 without one,
// kNdLiteBytesOk = the ResolveCommand bytes; a draw's (kDrawPrimitive / Up / Indexed) tex_mask = used stage with a
// texture, all stages, gens in stage order. Clears, hand-offs, markers, G carriers (type 63: the record is a copy of
// the opener's) and every other type carry no textures in the record: those commands are read themselves (the caller's
// `cmd` callback = the old loop body), counted as cmd_reads. Texture generations start at 1 (graphics_system.h
// next_texture_generation_), so a == g with g != 0 is "has a destination of generation g"; the caller keeps the old
// loops for g == 0.
#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "../deferred/nd_cmd_lite.h"

// The raw CommandType values the scans test (the renderer's enum / the test's constants).
struct N1F2LiteTypes {
  uint8_t draw = 0, draw_up = 0, draw_idx = 0, resolve = 0;
};

// How a record stands for its command in the scans.
enum : uint8_t { kN1F2LiteResolve = 0, kN1F2LiteDraw = 1, kN1F2LiteCmd = 2 };
inline uint8_t N1F2LiteClass(const NdCmdLite& r, const N1F2LiteTypes& t) {
  if (r.type == t.resolve && r.kind == uint8_t(NdGmKind::kResolve)) return kN1F2LiteResolve;
  if (r.kind == uint8_t(NdGmKind::kDraw) && (r.type == t.draw || r.type == t.draw_up || r.type == t.draw_idx))
    return kN1F2LiteDraw;
  return kN1F2LiteCmd;
}

// What the old loop body sees on one command (the `cmd` callback of a kN1F2LiteCmd record, the reference of the test).
struct N1F2LiteHit {
  uint8_t what = 0;    // 0 nothing, 1 a resolve into g, 2 samples g
  int32_t stage = -1;  // what 2: the first stage (ascending)
};
inline constexpr uint8_t kN1F2LiteHitNone = 0, kN1F2LiteHitResolve = 1, kN1F2LiteHitSample = 2;

// The first stage (ascending) at which draw record r samples generation g, or -1.
inline int32_t N1F2LiteStageOf(const NdLiteView& v, const NdCmdLite& r, uint64_t g) {
  uint32_t k = r.tex_off;
  for (uint32_t m = r.tex_mask; m; m &= m - 1u, ++k)
    if (v.Gen(k) == g) return int32_t(std::countr_zero(m));
  return -1;
}

// Record i as the old loop body would see its command (records that carry the facts only).
inline N1F2LiteHit N1F2LiteHitOf(const NdLiteView& v, const NdCmdLite& r, uint8_t cls, uint64_t g) {
  N1F2LiteHit h;
  if (cls == kN1F2LiteResolve) {
    if (r.a == g) h.what = kN1F2LiteHitResolve;
  } else if (const int32_t s = N1F2LiteStageOf(v, r, g); s >= 0) {
    h.what = kN1F2LiteHitSample;
    h.stage = s;
  }
  return h;
}

// T1 search of one stage (g != 0): the last resolve before `end` into g with the ResolveCommand bytes -> its index, or
// SIZE_MAX. Over the frame's resolve list (ascending; nd_cmd_lite.h NdLitePack), not over the commands.
inline size_t N1F2LiteLastResolve(const NdLiteView& v, size_t end, uint64_t g) {
  const std::vector<uint32_t>& res = v.f->resolves;
  auto it = std::lower_bound(res.begin(), res.end(), end, [](uint32_t a, size_t b) { return size_t(a) < b; });
  while (it != res.begin()) {
    --it;
    const NdCmdLite& r = v.Rec(*it);
    if (r.a == g && (r.bits & kNdLiteBytesOk)) return *it;
  }
  return SIZE_MAX;
}

// P: prev823 over [0, end) (g != 0). `cmd(i)` -> N1F2LiteHit, the old body on command i (kN1F2LiteCmd records).
template <class Cmd>
inline uint32_t N1F2LitePrev(const NdLiteView& v, size_t end, uint64_t g, const N1F2LiteTypes& t, Cmd&& cmd,
                             uint32_t& cmd_reads) {
  uint32_t n = 0;
  for (size_t i = 0; i < end; ++i) {
    const NdCmdLite& r = v.Rec(i);
    const uint8_t cls = N1F2LiteClass(r, t);
    N1F2LiteHit h;
    if (cls == kN1F2LiteCmd) {
      ++cmd_reads;
      h = cmd(i);
    } else {
      h = N1F2LiteHitOf(v, r, cls, g);
    }
    if (h.what == kN1F2LiteHitResolve) break;
    if (h.what == kN1F2LiteHitSample) ++n;
  }
  return n;
}

// A: (from, end) past T4 (g != 0): resolves into g and samplers of g, the first of each (index, stage) for the log.
struct N1F2LiteAfter {
  uint32_t r823 = 0, s823 = 0;
  size_t r_first = SIZE_MAX, s_first = SIZE_MAX;
  int32_t s_stage = -1;
};
template <class Cmd>
inline N1F2LiteAfter N1F2LiteAfterScan(const NdLiteView& v, size_t from, size_t end, uint64_t g,
                                       const N1F2LiteTypes& t, Cmd&& cmd, uint32_t& cmd_reads) {
  N1F2LiteAfter a;
  for (size_t i = from; i < end; ++i) {
    const NdCmdLite& r = v.Rec(i);
    const uint8_t cls = N1F2LiteClass(r, t);
    N1F2LiteHit h;
    if (cls == kN1F2LiteCmd) {
      ++cmd_reads;
      h = cmd(i);
    } else {
      h = N1F2LiteHitOf(v, r, cls, g);
    }
    if (h.what == kN1F2LiteHitResolve) {
      if (!a.r823++) a.r_first = i;
    } else if (h.what == kN1F2LiteHitSample) {
      if (!a.s823++) {
        a.s_first = i;
        a.s_stage = h.stage;
      }
    }
  }
  return a;
}

// gta4_quest_n1_f2_lite (quest/n1/n1_cvars.inc): 0 the old loops (today), 1 the scans above on a frame whose records
// the plans accepted (nd_lite_view_, the same pointer array as current_frame_; else the old loops, counted fb), 2 both
// on such a frame: the decision from the old loops, the two compared (bad = a frame where any answer differs), each
// side timed.
inline constexpr uint32_t kN1F2LiteOff = 0, kN1F2LiteOn = 1, kN1F2LiteCmp = 2;
