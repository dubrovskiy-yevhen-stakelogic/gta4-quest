// S8 = E9: the pure planner of the bloom copy renames - gta4_quest_nd_post2 bit 1. Part of quest/deferred.
// Standalone (std only + nd_cmd_lite.h): included by nd_bcr.inc inside rex::graphics::gta4_native and by the host
// test tests/nd_bcr_tests.cpp.
//
// WHAT IS RENAMED. A colour resolve X that the recorder executes as a whole-image 1:1 vkCmdCopyImage (kCopy:
// surface S -> texture T, same format and size, exponent 0, no format parameters, no clear flags; the native
// shape is checked by nd_bcr.inc NdBcrShape) is not recorded; the draws prepared after X sample S's own view in
// T's sampled slot (prepared_texture_views_, the mechanism of PlanResolveSwap / D4) until the window end E =
// the first later command that may change S or T (NdBcrScanWindow below). Before E the skipped copy is recorded
// (copy-on-write); a window that reaches the frame end carries the debt "T = copy of S" into the next frame,
// which pays it before its first command unless its first touch of T is a resolve that rewrites T (NdBcrDebtPlan).
//
// EXACTNESS. Readers in (X, E) read S's texels where the old path read T's. T's old texels = S's texels at X
// (whole image, both eyes: the stereo layer repeats the copy on the twins). Nothing writes S in (X, E): S's image
// is written only through its own surface handle (a draw / clear attaching it, a resolve clear into it, a handoff
// into it, a materialization of the surface being attached) or moved by a resolve swap of a resolve reading S -
// every one ends the window (a conservative superset: the guest address word also matches). A non-draw reader of T
// (a handoff whose source texture is T) also ends it: only draws are served by S's view. So every texel a
// reader samples equals T's old texel, at any coordinate, inside and outside the eye window, at any VRS rate (no
// window / foveation condition, unlike D4: the renamed image is not written at all in the window). The view is S's
// own (identity swizzle and the same format as T are required), the sampler is T's (unchanged). Readers from E on
// read T after the copy recorded right before E = the old copy (S unchanged in (X, E)).
//
// WHICH COPIES (design 4 E9): 851 -> 852 (window to the frame end, reader: the blur writing 850) and the final 850
// -> 869 (window to the frame end, reader: the composite T4) are renamed. The first 850 -> 869 is the feedback
// copy: its first later command (the blur writing 850) attaches S and samples T - zero readers inside the window,
// never renamed (design (c)). "850 -> 851" before the c851 scope is not a resolve kCopy into a sampled texture;
// design (a) (skip it when the next draw "fully overwrites") is NOT done: under the eye window the draw writes only
// the window, so the copied texels outside it stay live (section 11 of the design).
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

#include "nd_cmd_lite.h"

// ---- gta4_quest_nd_post2 bits / gta4_quest_nd_post2_neg values ---------------------------------------------
inline constexpr uint32_t kNdPost2E9 = 1u;     // bit 1: bloom copy renames (E9)
inline constexpr uint32_t kNdPost2Known = 1u;  // (other bits reserved for later G2c items)
inline constexpr uint32_t kNdBcrNegWriter = 1u;  // neg 1: the oracle watches a feedback copy past its writer
inline constexpr uint32_t kNdBcrNegCarry = 2u;   // neg 2: the carry oracle's second readback one frame late
inline constexpr size_t kNdBcrMaxItems = 8;      // renames planned per frame (bloom 2 + the luminance chain's copies)

// ---- window end kinds (logged as e_<name>) -------------------------------------------------------------------
enum NdBcrEnd : uint32_t {
  kNdBcrEndNone = 0,   // the frame end
  kNdBcrEndWriter,     // a draw / clear binding S (any slot, depth included; without a pipeline state: unknown)
  kNdBcrEndRClear,     // a resolve whose colour / depth clear may write S
  kNdBcrEndRead,       // a resolve reading S (a planned resolve swap may move S's image) or unknown bytes
  kNdBcrEndReResolve,  // a resolve into T again
  kNdBcrEndHandoff,    // a handoff into S (or unknown bytes)
  kNdBcrEndOther,      // a command type that may touch images (texture lock, unlock, present, temporal, ...)
  kNdBcrEndCount
};
inline constexpr const char* kNdBcrEndNames[kNdBcrEndCount] = {"frame", "writer", "rclear", "read",
                                                               "reresolve", "handoff", "other"};

// Raw CommandType values (include/rex/graphics/gta4_native/title_commands.h; nd_bcr.inc static_asserts them).
// A command of kind kOther whose type is in this set never touches an image (state / registration / queries).
// kReleaseResource does not end a window (the recorder only queues the surface release, QueueSurfaceImageRelease):
// it forbids carrying the debt into the next frame instead (NdBcrScan::release).
inline constexpr uint32_t kNdBcrTypeRelease = 24;
inline bool NdBcrBenignType(uint32_t type) {
  switch (type) {
    case 2:   // kRegisterShader
    case 3:   // kRegisterVertexDeclaration
    case 4:   // kSetRenderState
    case 5:   // kSetPixelShader
    case 6:   // kSetVertexShader
    case 7:   // kSetVertexDeclaration
    case 8:   // kSetTexture
    case 10:  // kSetDepthStencil
    case 11:  // kSetRenderTarget
    case 12:  // kSetVertexStream
    case 13:  // kSetIndexBuffer
    case 20:  // kRenderPhaseMarker (kind kMarker anyway)
    case 22:  // kQueryDeviceCapabilities
    case 29:  // kQueryTemporalUpscaler
      return true;
    default:
      return false;
  }
}

// Guest memory identity of two surface keys (as NdR3PlanKey::Same): same handle, or same non-zero address word.
// A superset of "the same host image" (GetOrCreateSurfaceImage buckets by handle).
inline bool NdBcrSame(const NdLiteKey& a, const NdLiteKey& b) {
  return a.handle && b.handle && (a.handle == b.handle || (a.address && a.address == b.address));
}

// The record is a candidate (cheap filter before the native shape check): a colour resolve with its bytes, no
// format parameters / exponent, no clear flags, a destination texture and a source key.
inline bool NdBcrCandidate(const NdCmdLite& r) {
  if (NdGmKind(r.kind) != NdGmKind::kResolve) return false;
  if (!(r.bits & kNdLiteBytesOk) || !(r.bits & kNdLiteExp0)) return false;
  if ((r.b0 & 7u) == 4u) return false;  // depth (normalized flags)
  if (r.w & (kNdR3ResolveClearColor | kNdR3ResolveClearDepth)) return false;
  return r.a != 0 && r.key[0] != 0;
}

// Does draw record r sample texture generation `gen` (any used stage)?
inline bool NdBcrSamples(const NdLiteView& v, const NdCmdLite& r, uint64_t gen) {
  if (NdGmKind(r.kind) != NdGmKind::kDraw || !gen) return false;
  const uint32_t n = uint32_t(std::popcount(r.tex_mask));
  for (uint32_t k = 0; k < n; ++k)
    if (v.Gen(size_t(r.tex_off) + k) == gen) return true;
  return false;
}

// One command's effect on a window of (S, T). 0: none; else an NdBcrEnd kind.
inline uint32_t NdBcrStop(const NdLiteView& v, const NdCmdLite& r, const NdLiteKey& s, uint64_t t) {
  switch (NdGmKind(r.kind)) {
    case NdGmKind::kDraw:
    case NdGmKind::kClear:
      if (!(r.bits & kNdLiteHasPs)) return kNdBcrEndWriter;  // targets unknown: conservative
      for (uint32_t k = 0; k < 5; ++k)
        if (r.key[k] && NdBcrSame(v.Key(r.key[k]), s)) return kNdBcrEndWriter;
      return 0;
    case NdGmKind::kResolve:
      if (r.a == t) return kNdBcrEndReResolve;
      if (!(r.bits & kNdLiteBytesOk)) return kNdBcrEndRead;
      if (r.key[0] && NdBcrSame(v.Key(r.key[0]), s)) return kNdBcrEndRead;
      if ((r.w & kNdR3ResolveClearColor) && (!r.key[2] || NdBcrSame(v.Key(r.key[2]), s))) return kNdBcrEndRClear;
      if ((r.w & kNdR3ResolveClearDepth) && (!r.key[1] || NdBcrSame(v.Key(r.key[1]), s))) return kNdBcrEndRClear;
      return 0;
    case NdGmKind::kHandoff:
      // A handoff READS its source texture (NdCmdLite.a = its generation, set with or without the bytes): one
      // reading T would see T's stale image - the window ends there (paid before it).
      if (r.a == t) return kNdBcrEndHandoff;
      if (!(r.bits & kNdLiteBytesOk) || (r.key[0] && NdBcrSame(v.Key(r.key[0]), s))) return kNdBcrEndHandoff;
      return 0;
    case NdGmKind::kMarker:
      return 0;
    default:
      if (r.type == kNdBcrTypeRelease || NdBcrBenignType(r.type)) return 0;
      return kNdBcrEndOther;
  }
}

struct NdBcrScan {
  size_t end = SIZE_MAX;   // the window end (SIZE_MAX: the frame end)
  uint32_t end_kind = kNdBcrEndNone;
  uint32_t readers = 0;    // draws in (x, end) sampling T: served by S's view
  bool end_reads = false;  // the end command itself samples T (feedback: the writer reads the copy)
  bool release = false;    // a kReleaseResource lies in (x, end): the debt is not carried past the frame end
  size_t visited = 0;      // records visited (recorder CPU)
};
// The window of resolve record x (a candidate). `skip_writers`: writer stops (kNdBcrEndWriter) ignored - only the
// negative control's observation uses it (never a rename).
inline NdBcrScan NdBcrScanWindow(const NdLiteView& v, size_t x, uint32_t skip_writers = 0) {
  NdBcrScan out;
  if (x >= v.size()) return out;
  const NdCmdLite& rx = v.Rec(x);
  const NdLiteKey s = v.Key(rx.key[0]);
  const uint64_t t = rx.a;
  for (size_t i = x + 1; i < v.size(); ++i) {
    ++out.visited;
    const NdCmdLite& r = v.Rec(i);
    const uint32_t stop = NdBcrStop(v, r, s, t);
    if (stop == kNdBcrEndWriter && skip_writers) {
      --skip_writers;
    } else if (stop) {
      out.end = i;
      out.end_kind = stop;
      out.end_reads = NdBcrSamples(v, r, t);
      return out;
    }
    if (r.type == kNdBcrTypeRelease && NdGmKind(r.kind) == NdGmKind::kOther) out.release = true;
    if (NdBcrSamples(v, r, t)) ++out.readers;
  }
  return out;
}

// ---- cross-frame debts ------------------------------------------------------------------------------------
// Debt "T(gen) = copy of S" open at a frame start. Pay before the first command, unless the frame's first touch
// of T is a resolve into T (its index in `supersede_at`; nd_bcr.inc then checks that resolve's native shape - a
// whole-image rewrite - and pays at start otherwise). A draw sampling T first, a command type that may touch
// images (NdBcrStop kind other), or no resolve into T at all: pay at start. One pass for every open debt.
struct NdBcrDebtDecision {
  bool pay = true;
  size_t supersede_at = SIZE_MAX;
};
inline uint64_t NdBcrGenBit(uint64_t gen) { return 1ull << ((gen * 0x9E3779B97F4A7C15ull) >> 58); }
inline size_t NdBcrDebtPlan(const NdLiteView& v, const uint64_t* gens, size_t n, NdBcrDebtDecision* out) {
  size_t undecided = 0;
  uint64_t filter = 0;  // one bit per open generation: most sampled generations are rejected by one test
  std::array<bool, kNdBcrMaxItems> open{};
  for (size_t k = 0; k < n && k < kNdBcrMaxItems; ++k) {
    out[k] = NdBcrDebtDecision{};
    open[k] = gens[k] != 0;
    if (open[k]) {
      ++undecided;
      filter |= NdBcrGenBit(gens[k]);
    }
  }
  const auto decide = [&](size_t k, bool pay, size_t at) {
    out[k].pay = pay;
    out[k].supersede_at = at;
    open[k] = false;
    --undecided;
  };
  size_t visited = 0;
  for (size_t i = 0; i < v.size() && undecided; ++i) {
    ++visited;
    const NdCmdLite& r = v.Rec(i);
    const NdGmKind kind = NdGmKind(r.kind);
    if (kind == NdGmKind::kOther && r.type != kNdBcrTypeRelease && !NdBcrBenignType(r.type)) {
      // conservative: whatever it is, it is ordered before every later resolve - pay all undecided at start
      for (size_t k = 0; k < n && k < kNdBcrMaxItems; ++k)
        if (open[k]) decide(k, true, SIZE_MAX);
      break;
    }
    if (kind == NdGmKind::kResolve) {
      if (!(filter & NdBcrGenBit(r.a))) continue;
      for (size_t k = 0; k < n && k < kNdBcrMaxItems; ++k)
        if (open[k] && r.a == gens[k]) decide(k, false, i);
    } else if (kind == NdGmKind::kHandoff) {
      // a handoff reading T before any resolve into it: a reader - pay at start.
      if (!(filter & NdBcrGenBit(r.a))) continue;
      for (size_t k = 0; k < n && k < kNdBcrMaxItems; ++k)
        if (open[k] && r.a == gens[k]) decide(k, true, SIZE_MAX);
    } else if (kind == NdGmKind::kDraw && r.tex_mask) {
      const uint32_t m = uint32_t(std::popcount(r.tex_mask));
      for (uint32_t j = 0; j < m; ++j) {
        const uint64_t g = v.Gen(size_t(r.tex_off) + j);
        if (!(filter & NdBcrGenBit(g))) continue;
        for (size_t k = 0; k < n && k < kNdBcrMaxItems; ++k)
          if (open[k] && g == gens[k]) decide(k, true, SIZE_MAX);
      }
    }
  }
  return visited;
}

// ---- record-time checks ---------------------------------------------------------
// A debt remembers S's colour writer serial at the skip and T's after the skip's content commit (every draw / clear /
// resolve clear into a surface goes through ClaimSurfaceContent, every resolve into a texture through
// mark_completed_resolve: both bump the serial). At a payment (copy-on-write, frame start, frame end, late):
//   T's serial changed -> something rewrote T after the skip: the debt is OVERTAKEN, dropped without a copy;
//   S's serial changed -> S was written while the debt was open: the copy would not be the old one - BROKEN
//                         (counted, logged; still paid: the closest content available);
//   else exact (the copy is the skipped one).
enum NdBcrDebtCheckResult : uint32_t { kNdBcrDebtOk = 0, kNdBcrDebtOvertaken, kNdBcrDebtSMoved };
inline uint32_t NdBcrDebtCheck(uint64_t s_now, uint64_t s_at_skip, uint64_t t_now, uint64_t t_at_skip) {
  if (t_now != t_at_skip) return kNdBcrDebtOvertaken;
  if (s_now != s_at_skip) return kNdBcrDebtSMoved;
  return kNdBcrDebtOk;
}
// A carried debt reaching the resolve the plan chose to supersede it: closed only when that resolve is recorded as
// a whole-image kCopy into T (`full`, from RecordResolve's extents); a partial one is preceded by the payment when S
// is still the skipped content (exact), else the debt is LOST.
enum NdBcrSupersedeResult : uint32_t { kNdBcrSupersedeClose = 0, kNdBcrSupersedePayFirst, kNdBcrSupersedeLost };
inline uint32_t NdBcrSupersede(bool full, bool s_unchanged) {
  if (full) return kNdBcrSupersedeClose;
  return s_unchanged ? kNdBcrSupersedePayFirst : kNdBcrSupersedeLost;
}

// ---- walk gating --------------------------------------------------------------------------
// The next walk index at which an item needs NdBcrWalk: its install (x + 1) while not installed, its end while
// installed and active; SIZE_MAX when nothing is left (ended, or a window to the frame end). The walk hook tests
// `command_index >= min over items` - one compare per command, nothing for the rest of the frame after the last
// install of frame-end windows.
inline size_t NdBcrWalkNext(bool installed, bool ended, size_t x, size_t end) {
  if (ended) return SIZE_MAX;
  if (!installed) return x == SIZE_MAX ? SIZE_MAX : x + 1;
  return end;
}

// ---- oracle kinds ----------------------------------------------------------------------
// Oracle frames alternate between the in-frame compare (kind rename: S against T at the window end) and the
// cross-frame one (kind carry: a frame-end window's S read back at the frame end and again at the next frame's
// start, before its payment / supersede). A frame without a carriable item takes the in-frame kind.
enum NdBcrOracleKind : uint32_t { kNdBcrOracleRename = 0, kNdBcrOracleCarry };
inline uint32_t NdBcrOraclePick(uint64_t oracle_frames, bool carriable) {
  return carriable && (oracle_frames & 1u) ? kNdBcrOracleCarry : kNdBcrOracleRename;
}

// The oracle's choice on a sampled frame: which planned item (round robin over the frame's items).
inline uint32_t NdBcrSamplePick(uint64_t sample_counter, uint32_t items) {
  return items ? uint32_t(sample_counter % items) : 0u;
}

// The micro-oracle's verdict over the readback of S and T (whole image, one eye): the number of texels whose
// bytes differ. `texel` bytes per texel.
inline uint64_t NdBcrDiff(const uint8_t* a, const uint8_t* b, uint64_t texels, uint32_t texel, uint64_t* first) {
  uint64_t diff = 0;
  if (first) *first = UINT64_MAX;
  for (uint64_t t = 0; t < texels; ++t) {
    bool same = true;
    for (uint32_t k = 0; k < texel; ++k) same &= a[t * texel + k] == b[t * texel + k];
    if (same) continue;
    if (first && !diff) *first = t;
    ++diff;
  }
  return diff;
}
