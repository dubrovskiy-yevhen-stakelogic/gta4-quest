// R7 v2 A-full, step S10: the std-only decisions of the live run path and of the O-VS oracle.
// Host test: quest/deferred/tests/nd_af_member_tests.cpp (run_af_member_tests.sh). Header-only,
// no namespace of its own; it includes what it uses (nd_af_member.inc includes it inside
// rex::graphics::gta4_native, where graphics_system.cpp already included the std headers).
//
// ID BINDING. The member pipeline adds one vertex binding for the member-number stream
// (VK_FORMAT_R16_UINT, stride 2, per vertex) at the binding right above the highest binding the
// stock pipeline uses below 8 (the stereo tape tracks and re-emits bindings 0..7 with one
// vkCmdBindVertexBuffers(0, count): no hole is added below it). None free: refused.
//
// LIVE SEGMENTS. The accepted members of a live run, in run order, each with its block position
// (block, j), its record window (ring offset) and slot q, its index range in the block and its
// dynamic stencil state (front ref / compare / write, back ref / compare / write as the recorder
// last set them). A segment is a maximal stretch of members with the same block and consecutive
// j, the same window and consecutive q, and the same stencil state:
//   DrawIndexed(sum of icount, 1, ibase(first), 0, firstInstance = q(first) - j(first) + 65536)
// so that in the VS k = id + gl_InstanceIndex - 65536 = j + q(first) - j(first) = q of the
// member. q < 2^12 and j < 2^16 keep firstInstance > 0.
//
// O-VS COMPARE. Two store buffers (nd_af_member_spv.h NdAfStoreVs): `stock` written by the stock
// VS drawing every sampled member alone from the block with its own constants, `nd` by the member
// VS drawing the same members merged (the run's segments). For every vertex of the sampled block
// range: counters (VS invocations: both eyes, repeated shading) and up to `slots` records of W
// words. The records without the k word are compared as SETS of distinct tuples (left and right
// eye give two tuples; the order of invocations is not defined). Exact when neither counter
// exceeds `slots`; with an overflow the last slot holds one of several writers, so then the
// smaller set must be a subset of the larger. A vertex no invocation wrote in either buffer is
// unused (not in any index of its member); written in one buffer only = missing. The k word of
// every nd record must be the member's window slot q (when the member store VS has one: see
// kNdAfOvsNoK). NdAfOvsCensusOf counts every counter of a buffer (written / outside the ranges /
// clamp sink) and NdAfOvsVerdictOf tells NOWRITE (nothing written in either buffer: the samples)
// from EMPTY.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

constexpr uint32_t kNdAfMaxIdBinding = 8;

// `used`: bit b = vertex binding b used by the stock pipeline (streams; bindings >= 8 ignored).
inline uint32_t NdAfIdBinding(uint32_t used) {
  used &= (1u << kNdAfMaxIdBinding) - 1;
  uint32_t b = 0;
  for (uint32_t i = 0; i < kNdAfMaxIdBinding; ++i)
    if (used & (1u << i)) b = i + 1;
  return b < kNdAfMaxIdBinding ? b : UINT32_MAX;
}

struct NdAfLiveMember {
  uint64_t block = 0;
  uint32_t j = 0;
  uint32_t window = 0, q = 0;          // record window (ring offset) and slot
  uint32_t ibase = 0, icount = 0;      // index range in the block
  std::array<uint32_t, 6> stencil{};   // front ref / compare / write, back ref / compare / write
};

struct NdAfLiveSegment {
  uint32_t begin = 0, end = 0;  // members [begin, end)
  uint64_t block = 0;
  uint32_t first_index = 0, index_count = 0, first_instance = 0;
  uint32_t window = 0;
  std::array<uint32_t, 6> stencil{};
};

constexpr uint32_t kNdAfLiveBias = 65536;  // = kNdAfInstanceBias (nd_spirv_member.h)

// The segments of the accepted members (empty input: none). Members must satisfy q < 4096 and
// j < 65536 (NdAfLiveAcceptable).
// S1 cost F: into a caller's vector (cleared first; NdAfLiveSegments is this into a new one).
inline void NdAfLiveSegmentsInto(const std::vector<NdAfLiveMember>& m, std::vector<NdAfLiveSegment>& out) {
  out.clear();
  for (uint32_t i = 0; i < m.size(); ++i) {
    const NdAfLiveMember& c = m[i];
    if (i && !out.empty()) {
      const NdAfLiveMember& p = m[i - 1];
      NdAfLiveSegment& s = out.back();
      if (p.block == c.block && p.j + 1 == c.j && p.window == c.window && p.q + 1 == c.q &&
          p.stencil == c.stencil && p.ibase + p.icount == c.ibase) {
        s.index_count += c.icount;
        s.end = i + 1;
        continue;
      }
    }
    NdAfLiveSegment s;
    s.begin = i;
    s.end = i + 1;
    s.block = c.block;
    s.first_index = c.ibase;
    s.index_count = c.icount;
    s.first_instance = c.q + kNdAfLiveBias - c.j;
    s.window = c.window;
    s.stencil = c.stencil;
    out.push_back(s);
  }
}
inline std::vector<NdAfLiveSegment> NdAfLiveSegments(const std::vector<NdAfLiveMember>& m) {
  std::vector<NdAfLiveSegment> out;
  NdAfLiveSegmentsInto(m, out);
  return out;
}

inline bool NdAfLiveAcceptable(const NdAfLiveMember& m) { return m.q < 4096 && m.j < 65536 && m.icount; }

// the negative controls of O-G alt 3 / O-VS (gta4_quest_nd_af_neg; never a visible draw). One
// merged draw of `members` members whose first slot is `first_q` and whose last member has
// `last_icount` indices: 1 = k shifted by one slot inside the same window (firstInstance - 1 when
// first_q > 0: every member reads its predecessor's record; else firstInstance + 1 when `up_ok`,
// i.e. slot last_q + 1 still lies in the window: every member reads its successor's, the last one
// a slot nobody wrote this frame), 2 = the last member not drawn (only with 2+ members). True:
// the draw was changed (the control is active).
inline bool NdAfNegControl(uint32_t neg, uint32_t first_q, uint32_t members, uint32_t last_icount,
                           bool up_ok, uint32_t& index_count, uint32_t& first_instance) {
  if (neg == 1 && first_q > 0 && first_instance > 0) {
    --first_instance;
    return true;
  }
  if (neg == 1 && first_q == 0 && up_ok && first_instance < UINT32_MAX) {
    ++first_instance;
    return true;
  }
  if (neg == 2 && members >= 2 && last_icount && last_icount < index_count) {
    index_count -= last_icount;
    return true;
  }
  return false;
}

// The segment loop of a run issue (nd_af_member.inc NdAfLiveIssue; factored for S1, whose segments go through the very
// same loop). Per segment, in order: the window set when the window changes (ops.BindWindow(window); false stops the
// loop), the block when it changes (ops.BindBlock(block); false stops: cannot happen live), the stencil when it differs
// from the last one set (ops.SetStencil), the negative control `neg` (NdAfNegControl on the segment's first slot, its
// member count, its last member's index count and `up_ok(last q)`; ops.NegApplied() when it changed the draw), then
// ops.Draw(index_count, first_index, first_instance). Returns the members drawn. `members` are the run's (segments
// index them). `seed_stencil` (S1 cost F; null = none, as every caller before it): the stencil already set in the
// command buffer -- a first segment with it sets none.
// Neg 3 = the S1 drop control's victim (S1's gta4_quest_c_ocl_nc 3 only; arm a's controls stop at 2:
// gta4_quest_nd_af_neg / gta4_quest_sh_oracle_neg range 0..2) -- in every segment of 2+ members the member with the
// MOST indices is not drawn (ties: the last of them, so a segment whose last member is the largest loses exactly what
// neg 2 drops). The last member (neg 2) is often a small caster that lies wholly below the others' depth (class K keeps
// the maximum: invisible to any compare); the largest one is the segment's member most likely to own atlas pixels. A
// victim inside the segment leaves two draws (its head and tail index ranges, the same firstInstance: k = j +
// firstInstance - 65536 holds for every member).
inline uint32_t NdAfNegVictim(const std::vector<NdAfLiveMember>& members, const NdAfLiveSegment& seg) {
  uint32_t v = seg.begin;
  for (uint32_t i = seg.begin; i < seg.end; ++i)
    if (members[i].icount >= members[v].icount) v = i;
  return v;
}
// The control's note: an `ops` with NegAppliedSeg(segment, victim) is told which segment changed and which member the
// control changed (UINT32_MAX = every member of the segment, the k shift; else the one member index neg 3 dropped /
// neg 5 fetched shifted -- B counts its L kind); every other caller's NegApplied() as before.
template <typename Ops>
inline void NdAfNegNote(Ops& ops, const NdAfLiveSegment& seg, uint32_t victim = UINT32_MAX) {
  if constexpr (requires { ops.NegAppliedSeg(seg, victim); })
    ops.NegAppliedSeg(seg, victim);
  else
    ops.NegApplied();
}
// S1 the binds a segment loop leaves set -- the window, the block, the stencil -- so a caller that issues one flush as
// several loops (the L4 runs: a vkCmdBindPipeline between them, on one pipeline layout with the same dynamic states,
// disturbs none of them) carries them over instead of rebinding at every run's first segment. `stencil` points into the
// caller's segment list (alive for the whole flush) or to its seed.
struct NdAfEmitBound {
  uint64_t block = 0;
  uint32_t window = UINT32_MAX;
  const std::array<uint32_t, 6>* stencil = nullptr;
};
// S1 neg 5 = the S1 L-fetch control (gta4_quest_c_ocl_nc 5; S1 only, never an arm-a value): in every segment the `ops`
// names a victim for (ops.NegFetchVictim(seg): a member index, UINT32_MAX = none), EVERY L member of the segment
// (ops.NegFetchL(i); in member order, each inside the segment's index range after the previous one) is drawn alone
// through a vertex binding shifted by one dword (ops.DrawFetchShifted: false = the shift is not possible here, the
// member is drawn unchanged); every other index of the segment once, in the gaps between them, as neg 3's head / tail
// draws (the same first instance). The segment is noted (victim UINT32_MAX: its changed L kinds are every L member's)
// when any member was shifted.
// The largest L member alone is blind in some samples (the shifted member covered or outside the atlas) -- the same
// cure as NC-T and the drop control (every eligible draw of the sample changed).
inline constexpr uint32_t kNdAfNegFetch = 5;
// The segment range [first, last) of a flush through the segment loop, from the binds `bound` describes (updated).
template <typename Ops, typename UpOk>
uint64_t NdAfEmitSegmentRange(const NdAfLiveSegment* first, const NdAfLiveSegment* last,
                              const std::vector<NdAfLiveMember>& members, uint32_t neg, UpOk&& up_ok, Ops& ops,
                              NdAfEmitBound& bound) {
  uint64_t drawn = 0;
  for (const NdAfLiveSegment* it = first; it != last; ++it) {
    const NdAfLiveSegment& seg = *it;
    if (seg.window != bound.window) {
      if (!ops.BindWindow(seg.window)) break;
      bound.window = seg.window;
    }
    if (seg.block != bound.block) {
      if (!ops.BindBlock(seg.block)) break;
      bound.block = seg.block;
    }
    if (!bound.stencil || *bound.stencil != seg.stencil) {
      ops.SetStencil(seg.stencil);
      bound.stencil = &seg.stencil;
    }
    uint32_t index_count = seg.index_count, first_instance = seg.first_instance;
    if (neg == 3 && seg.end - seg.begin >= 2) [[unlikely]] {  // (S1 the largest member not drawn)
      const uint32_t vi = NdAfNegVictim(members, seg);
      const NdAfLiveMember& v = members[vi];
      const uint32_t head = v.ibase - seg.first_index;
      const uint32_t tail = seg.first_index + seg.index_count - (v.ibase + v.icount);
      NdAfNegNote(ops, seg, vi);
      if (head) ops.Draw(head, seg.first_index, first_instance);
      if (tail) ops.Draw(tail, v.ibase + v.icount, first_instance);
      drawn += seg.end - seg.begin;
      continue;
    }
    if constexpr (requires { ops.NegFetchVictim(seg); }) {
      if (neg == kNdAfNegFetch) [[unlikely]] {  // (an L member fetched through a shifted binding)
        const uint32_t vi = ops.NegFetchVictim(seg);
        if (vi >= seg.begin && vi < seg.end) {
          const uint32_t seg_end = seg.first_index + seg.index_count;
          uint32_t cursor = seg.first_index;
          bool any_shifted = false;
          for (uint32_t i = seg.begin; i < seg.end; ++i) {
            const NdAfLiveMember& v = members[i];
            if (!ops.NegFetchL(i) || v.ibase < cursor || v.ibase + v.icount > seg_end) continue;
            if (v.ibase > cursor) ops.Draw(v.ibase - cursor, cursor, first_instance);
            const bool shifted = ops.DrawFetchShifted(v.icount, v.ibase, first_instance);
            if (!shifted) ops.Draw(v.icount, v.ibase, first_instance);
            any_shifted = any_shifted || shifted;
            cursor = v.ibase + v.icount;
          }
          if (seg_end > cursor) ops.Draw(seg_end - cursor, cursor, first_instance);
          if (any_shifted) NdAfNegNote(ops, seg, UINT32_MAX);
          drawn += seg.end - seg.begin;
          continue;
        }
      }
    }
    if (neg && NdAfNegControl(neg, members[seg.begin].q, seg.end - seg.begin, members[seg.end - 1].icount,
                              up_ok(members[seg.end - 1].q), index_count, first_instance))
      NdAfNegNote(ops, seg);
    ops.Draw(index_count, seg.first_index, first_instance);
    drawn += seg.end - seg.begin;
  }
  return drawn;
}
template <typename Ops, typename UpOk>
uint64_t NdAfEmitSegments(const std::vector<NdAfLiveSegment>& segments, const std::vector<NdAfLiveMember>& members,
                          uint32_t neg, UpOk&& up_ok, Ops& ops,
                          const std::array<uint32_t, 6>* seed_stencil = nullptr) {
  NdAfEmitBound bound;
  bound.stencil = seed_stencil;
  return NdAfEmitSegmentRange(segments.data(), segments.data() + segments.size(), members, neg,
                              std::forward<UpOk>(up_ok), ops, bound);
}

// The member continues the window of the previous accepted member: the next slot of the same
// window, or slot 0 of another window (a chunk). The first member: any placement.
inline bool NdAfLiveWindowContinues(bool first, uint32_t prev_window, uint32_t prev_q,
                                    uint32_t window, uint32_t q) {
  if (first) return true;
  return (window == prev_window && q == prev_q + 1) || (window != prev_window && q == 0);
}

// ---- O-VS ----
struct NdAfOvsCounts {
  uint64_t vertices = 0, unused = 0, compared = 0, overflow = 0, missing_stock = 0, missing_nd = 0,
           diff = 0, k_diff = 0;
  uint32_t first_vertex = UINT32_MAX, first_word = UINT32_MAX;
  uint64_t Fails() const { return missing_stock + missing_nd + diff + k_diff; }
  void Add(const NdAfOvsCounts& o) {
    vertices += o.vertices; unused += o.unused; compared += o.compared; overflow += o.overflow;
    missing_stock += o.missing_stock; missing_nd += o.missing_nd; diff += o.diff; k_diff += o.k_diff;
    if (first_vertex == UINT32_MAX) {
      first_vertex = o.first_vertex;
      first_word = o.first_word;
    }
  }
};

// a family whose PS takes nothing from the record (ps_record false) has no nd_k Output, so
// its member store VS writes no k word (the word keeps whatever an earlier sample left): its
// ranges carry kNdAfOvsNoK and the k check is skipped (a wrong k still shows as a Position /
// varying difference: the member VS reads c0..c11 at slot k).
constexpr uint32_t kNdAfOvsNoK = UINT32_MAX;

struct NdAfOvsRange {
  uint32_t begin = 0, end = 0;  // vertex indices [begin, end) of one member (draw-relative)
  uint32_t k = 0;               // its window slot (kNdAfOvsNoK: the store has no k word)
};

// The census of one store buffer over ALL its counters (not only the sampled ranges), to tell
// "nothing ran" (written 0: the EMPTY samples, rasterizer discard inside the binned scope) from
// "ran at other vertex indices" (outside > 0: a gl_VertexIndex / vertexOffset mismatch) or
// "clamped" (sink: indices >= vertices - 1 landed in the last counter).
struct NdAfOvsCensus {
  uint64_t written = 0, invocations = 0, outside = 0, sink = 0;
};
inline NdAfOvsCensus NdAfOvsCensusOf(const uint8_t* buffer, uint32_t vertices,
                                     const std::vector<NdAfOvsRange>& ranges) {
  NdAfOvsCensus c;
  if (!buffer || !vertices) return c;
  for (uint32_t v = 0; v < vertices; ++v) {
    uint32_t n = 0;
    std::memcpy(&n, buffer + uint64_t(v) * 4, 4);
    if (!n) continue;
    c.invocations += n;
    if (v + 1 == vertices) {
      c.sink = n;
      continue;
    }
    ++c.written;
    bool inside = false;
    for (const NdAfOvsRange& r : ranges) inside = inside || (v >= r.begin && v < r.end);
    if (!inside) ++c.outside;
  }
  return c;
}

// The verdict of one O-VS sample. PASS: compared > 0 and no failure; FAIL: a failure;
// NOWRITE: neither store buffer has a single written counter (the store draws did not run);
// EMPTY: something was written but no vertex of the sampled ranges in both buffers.
enum NdAfOvsVerdict : uint8_t { kNdAfOvsPass, kNdAfOvsFail, kNdAfOvsNoWrite, kNdAfOvsEmpty };
inline NdAfOvsVerdict NdAfOvsVerdictOf(uint64_t fails, uint64_t compared, uint64_t written_stock,
                                       uint64_t written_nd) {
  if (fails) return kNdAfOvsFail;
  if (compared) return kNdAfOvsPass;
  return written_stock || written_nd ? kNdAfOvsEmpty : kNdAfOvsNoWrite;
}
inline const char* NdAfOvsVerdictName(NdAfOvsVerdict v) {
  return v == kNdAfOvsPass ? "PASS" : v == kNdAfOvsFail ? "FAIL" : v == kNdAfOvsNoWrite ? "NOWRITE" : "EMPTY";
}

// `stock` / `nd`: the store buffers (counters at 0, records at `records_offset`), `W` words per
// record including the trailing k word.
inline NdAfOvsCounts NdAfOvsCompare(const uint8_t* stock, const uint8_t* nd, uint64_t records_offset,
                                    uint32_t vertices, uint32_t slots, uint32_t W,
                                    const std::vector<NdAfOvsRange>& ranges) {
  NdAfOvsCounts c;
  if (!W || !slots) return c;
  const auto counter = [&](const uint8_t* buffer, uint32_t v) {
    uint32_t n = 0;
    std::memcpy(&n, buffer + uint64_t(v) * 4, 4);
    return n;
  };
  const auto record = [&](const uint8_t* buffer, uint32_t v, uint32_t s) {
    return reinterpret_cast<const uint32_t*>(buffer + records_offset + (uint64_t(v) * slots + s) * W * 4);
  };
  // Distinct tuples (W - 1 words) of a vertex.
  const auto tuples = [&](const uint8_t* buffer, uint32_t v, uint32_t n) {
    std::vector<std::vector<uint32_t>> t;
    for (uint32_t s = 0; s < std::min(n, slots); ++s) {
      const uint32_t* r = record(buffer, v, s);
      std::vector<uint32_t> x(r, r + (W - 1));
      if (std::find(t.begin(), t.end(), x) == t.end()) t.push_back(std::move(x));
    }
    std::sort(t.begin(), t.end());
    return t;
  };
  const auto note = [&](uint32_t v, uint32_t word) {
    if (c.first_vertex == UINT32_MAX) {
      c.first_vertex = v;
      c.first_word = word;
    }
  };
  for (const NdAfOvsRange& range : ranges) {
    for (uint32_t v = range.begin; v < range.end && v + 1 < vertices; ++v) {  // the last vertex is the clamp sink
      ++c.vertices;
      const uint32_t ns = counter(stock, v), nn = counter(nd, v);
      if (!ns && !nn) {
        ++c.unused;
        continue;
      }
      if (!ns || !nn) {
        ++(ns ? c.missing_nd : c.missing_stock);
        note(v, UINT32_MAX);
        continue;
      }
      ++c.compared;
      const auto a = tuples(stock, v, ns), b = tuples(nd, v, nn);
      bool same;
      if (ns <= slots && nn <= slots) {
        same = a == b;
      } else {
        ++c.overflow;
        const auto& small = a.size() <= b.size() ? a : b;
        const auto& large = a.size() <= b.size() ? b : a;
        same = std::includes(large.begin(), large.end(), small.begin(), small.end());
      }
      if (!same) {
        ++c.diff;
        uint32_t word = UINT32_MAX;
        if (!a.empty() && !b.empty())
          for (uint32_t w = 0; w + 1 < W && word == UINT32_MAX; ++w)
            if (a[0][w] != b[0][w]) word = w;
        note(v, word);
      }
      for (uint32_t s = 0; s < std::min(nn, slots) && range.k != kNdAfOvsNoK; ++s) {
        if (record(nd, v, s)[W - 1] != range.k) {
          ++c.k_diff;
          note(v, W - 1);
          break;
        }
      }
    }
  }
  return c;
}
