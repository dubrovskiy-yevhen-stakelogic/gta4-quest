// R7 v2 A-full earlier: the std-only parts of the HEAD ISSUE (gta4_quest_nd_runs_lean bit 64,
// nd_af_head.inc): the walk that proves members at the run head, the record loop's skip machine, the
// feed's member key and the vertex-cache-order predicate shared by the feed (nd_af_block.inc
// NdAfBlockNoteSources) and the head proof.
// Host test: tests/nd_af_head_tests.cpp (bash quest/deferred/tests/run_af_head_tests.sh).
//
// Head issue ( "issue at the head with merged_up_until"): at the hook of a run head (the head's own
// binds done), every predicted member is PROVEN from what exists before it is recorded -- its
// command (draw words, descriptor indices assigned by PrepareFrameTextures, fixed state), the
// worker's window record, the block cache -- in title order; the proven prefix is drawn at once
// (head + members, one merged issue) and the record loop then SKIPS each proven member at its top
// (no NdBeforeDraw, no bind, no upload, no tape op). The first member that cannot be proven, and any
// command between two members other than a render phase marker, cut the run
// there: that member and everything after it is recorded by the old path (exact fallback: only
// proven members are merged). Fewer than one proven member: no head issue (the earlier path runs).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

constexpr uint32_t kNdAfLeanHead = 64;  // gta4_quest_nd_runs_lean bit 64

// Why the head proof stopped (the af-head line's cut=).
enum NdAfHeadWhy : uint8_t {
  kNdAfHeadOk,
  kNdAfHeadBetween,   // a command other than a render phase marker between two members
  kNdAfHeadEnd,       // the frame ended before the predicted member
  kNdAfHeadFlags,     // isolated / traced / light-role / water member
  kNdAfHeadBinding,   // bindings not prepared, a failed texture, descriptor page / copy / epoch, banks
  kNdAfHeadDraw,      // not an uncapped uint16 triangle list without restart inside its index buffer
  kNdAfHeadPipeline,  // another stock pipeline than the head's (or none yet)
  kNdAfHeadStream,    // not exactly the head's vertex stream / ID binding, or no stream resource
  kNdAfHeadKey,       // its feed key is not in the block cache
  kNdAfHeadCount,     // the block's count / stride / allocation / limits (NdAfLiveAcceptable)
  kNdAfHeadWindow,    // no window slot or not continuing the previous one
  kNdAfHeadStencil,   // stencil state not representable (the old path would reject the draw)
  kNdAfHeadShared,    // no observe-mode shared key (L_sh)
  // only a G native's proof, NdAfHeadProveNative, returns these -- the af-head line prints non-zero entries only, so
  // gta4_quest_c without 16384 prints exactly as before:
  kNdAfHeadDue,       // a planned due at the carrier's index (the pure due predicates, NdpDuePure)
  kNdAfHeadTrip,      // the head-validity tripwire (set 2 / its offsets moved since the walk began)
  kNdAfHeadList,      // the native's record list (key / size) is not the head family's (kGWhyList)
  kNdAfHeadLink68,    // link items 6-8 on the view (isolated, descriptor page / copy, shared_rest), deferred from the
                      // look-ahead (fb[link68])
  kNdAfHeadNative,    // no view / no ring copy / no window stamp / no binding source for the native
  kNdAfHeadWhyCount
};
constexpr const char* kNdAfHeadWhyNames[kNdAfHeadWhyCount] = {
    "ok", "between", "end", "flags", "binding", "draw", "pipeline", "stream", "key", "count", "window",
    "stencil", "shared", "due", "trip", "list", "link68", "native"};

// The walk over the frame after the head (index `head`), `frame_size` commands: `member(i, k)` is
// true when command i is the k-th predicted member after the head (k = 0 .. predicted - 1),
// `marker(i)` when command i is a render phase marker, `prove(i, k)` returns kNdAfHeadOk when that
// member is proven (and accepts it), else the reason. Members are proven in order; the walk stops
// at the first unproven member, at a command between members that is not a marker, at the frame
// end, or after the last predicted member.
struct NdAfHeadWalkResult {
  uint32_t proven = 0;             // members proven (the head not counted)
  uint8_t why = kNdAfHeadOk;       // kNdAfHeadOk: every predicted member proven
  uint32_t markers = 0;            // markers between the head and the last proven member
  std::vector<size_t> indices;     // frame indices of the proven members, in order
};
template <typename IsMember, typename IsMarker, typename Prove>
NdAfHeadWalkResult NdAfHeadWalk(size_t head, size_t frame_size, uint32_t predicted, IsMember&& member,
                                IsMarker&& marker, Prove&& prove) {
  NdAfHeadWalkResult r;
  uint32_t k = 0, markers = 0;
  for (size_t i = head + 1; k < predicted; ++i) {
    if (i >= frame_size) {
      r.why = kNdAfHeadEnd;
      break;
    }
    if (member(i, k)) {
      const uint8_t why = prove(i, k);
      if (why != kNdAfHeadOk) {
        r.why = why;
        break;
      }
      r.indices.push_back(i);
      r.markers = markers;  // markers up to the last PROVEN member
      ++k;
      continue;
    }
    if (marker(i)) {
      ++markers;
      continue;
    }
    r.why = kNdAfHeadBetween;
    break;
  }
  r.proven = k;
  return r;
}

// The walk ACROSS G carriers. A predicted item is either a command member (frame index i, as NdAfHeadWalk's) or a
// NATIVE: the sub-th native draw of the G carrier at frame index i (gta4_quest_c bit 16384; the natives of a carrier
// are consecutive items, sub 0, 1, ...). `kind(i, k)`: kNdAfItemCommand when command i is item k, kNdAfItemCarrier
// when item k is the first native (sub 0) of carrier i, else kNdAfItemOther; `natives(i, k)`: the number of
// consecutive items from k that are natives of carrier i (>= 1; a partial carrier when fewer than its count);
// `marker(i)`; `prove(i, k)` (a command member), `prove_native(i, k, sub)` (a native). The walk proves in title order
// and stops at the first unproven item (a native included: the rest of its carrier and everything after it are
// recorded the old way / as kSlowG singles), at a command between items that is not a marker, at the frame end or
// after the last item. With no carrier item it is NdAfHeadWalk (host-tested equal on command-only frames).
enum NdAfItemKind : uint8_t { kNdAfItemOther = 0, kNdAfItemCommand = 1, kNdAfItemCarrier = 2 };
// One predicted item of the look-ahead (nd_af_runs.inc PredRun::nat, parallel to its members): a native (`sub` of
// the carrier at that member's frame index) with the link items 6-8 the look-ahead deferred to its proof -- the
// previous member's descriptor page / copy and shared_rest, which the view's own must equal -- or a command (sub
// UINT32_MAX).
struct NdAfPredNative {
  uint32_t sub = UINT32_MAX;
  uint64_t page = 0, rest = 0;
};
struct NdAfHeadWalkItemsResult {
  uint32_t proven = 0;              // items proven (command members + natives; the head not counted)
  uint32_t natives = 0;             // ... of which natives
  uint8_t why = kNdAfHeadOk;
  uint32_t markers = 0;             // markers up to the last proven item
  std::vector<size_t> indices;      // frame indices of the proven items, a carrier ONCE
  std::vector<uint32_t> n_native;   // per index: 0 = a command member, n = the carrier's first n natives proven
  size_t stop_index = SIZE_MAX;     // the frame index of the item the walk stopped at (SIZE_MAX: none)
  uint32_t stop_sub = UINT32_MAX;   // ... its native sub (UINT32_MAX: a command / no stop)
};
template <typename Kind, typename NativeCount, typename IsMarker, typename Prove, typename ProveNative>
NdAfHeadWalkItemsResult NdAfHeadWalkItems(size_t head, size_t frame_size, uint32_t predicted, Kind&& kind,
                                          NativeCount&& native_count, IsMarker&& marker, Prove&& prove,
                                          ProveNative&& prove_native) {
  NdAfHeadWalkItemsResult r;
  uint32_t k = 0, markers = 0;
  for (size_t i = head + 1; k < predicted; ++i) {
    if (i >= frame_size) {
      r.why = kNdAfHeadEnd;
      break;
    }
    const uint8_t kd = kind(i, k);
    if (kd == kNdAfItemCommand) {
      const uint8_t why = prove(i, k);
      if (why != kNdAfHeadOk) {
        r.why = why;
        r.stop_index = i;
        break;
      }
      r.indices.push_back(i);
      r.n_native.push_back(0);
      r.markers = markers;
      ++k;
      continue;
    }
    if (kd == kNdAfItemCarrier) {
      const uint32_t n = native_count(i, k);
      uint32_t done = 0;
      uint8_t why = kNdAfHeadOk;
      for (uint32_t sub = 0; sub < n && k < predicted; ++sub) {
        why = prove_native(i, k, sub);
        if (why != kNdAfHeadOk) {
          r.stop_index = i;
          r.stop_sub = sub;
          break;
        }
        ++done;
        ++k;
      }
      if (done) {
        r.indices.push_back(i);
        r.n_native.push_back(done);
        r.natives += done;
        r.markers = markers;
      }
      if (why != kNdAfHeadOk) {
        r.why = why;
        break;
      }
      continue;
    }
    if (marker(i)) {
      ++markers;
      continue;
    }
    r.why = kNdAfHeadBetween;
    r.stop_index = i;
    break;
  }
  r.proven = k;
  return r;
}

// The record loop's skip machine (one per frame; the commands it skips are the proven members, in
// title order). Step: kNdAfHeadSkip = this command is the next proven member (not recorded);
// kNdAfHeadPass = record it (no skip pending, or a marker between members); kNdAfHeadLost = a
// command the walk did not allow came first (never, by construction: logged, the rest passes).
// S2: an entry may be a G CARRIER with its first `natives[k]` natives proven (natives empty: no carrier entry, every
// value without 16384). A carrier entry is consumed only by StepCarrier (NdAfHeadSkipCarrier, before the carrier
// block's loop-top hook); Step meeting it is a lost walk (never, by construction).
enum NdAfHeadAt : uint8_t { kNdAfHeadPass, kNdAfHeadSkip, kNdAfHeadLost };
struct NdAfHeadSkipper {
  std::vector<const void*> commands;
  std::vector<size_t> indices;
  std::vector<uint32_t> natives;  // Per entry, the carrier's proven natives (0: a command); empty: none
  size_t next = 0;
  bool pending = false;
  void Start(std::vector<const void*> c, std::vector<size_t> i) {
    commands = std::move(c);
    indices = std::move(i);
    natives.clear();
    next = 0;
    pending = !commands.empty();
  }
  void Start(std::vector<const void*> c, std::vector<size_t> i, std::vector<uint32_t> n) {
    Start(std::move(c), std::move(i));
    natives = std::move(n);
  }
  void Clear() {
    commands.clear();
    indices.clear();
    natives.clear();
    next = 0;
    pending = false;
  }
  bool CarrierNext() const { return pending && !natives.empty() && natives[next] != 0; }
  // `index` (out, on a skip): the skipped member's frame index.
  NdAfHeadAt Step(const void* command, bool is_marker, size_t* index = nullptr) {
    if (!pending) return kNdAfHeadPass;
    if (command == commands[next] && !CarrierNext()) {
      if (index) *index = indices[next];
      if (++next == commands.size()) pending = false;
      return kNdAfHeadSkip;
    }
    if (is_marker) return kNdAfHeadPass;
    pending = false;
    return kNdAfHeadLost;
  }
  // The G carrier `carrier` reached the record loop: kNdAfHeadSkip = it is the next entry, `*n_proven` (> 0) of its
  // natives were drawn by the head (the carrier block starts at that native); kNdAfHeadPass = no skip pending;
  // kNdAfHeadLost = a skip is pending and the carrier is not its next entry (never, by construction: the walk passes
  // only markers between items).
  NdAfHeadAt StepCarrier(const void* carrier, uint32_t* n_proven, size_t* index = nullptr) {
    *n_proven = 0;
    if (!pending) return kNdAfHeadPass;
    if (carrier == commands[next] && CarrierNext()) {
      *n_proven = natives[next];
      if (index) *index = indices[next];
      if (++next == commands.size()) pending = false;
      return kNdAfHeadSkip;
    }
    pending = false;
    return kNdAfHeadLost;
  }
  // S2 (gta4_quest_c_g bit 8, the bulk skip): how many entries from `next` are command members at the
  // consecutive frame indices index, index + 1, ... (0 when the next entry is not at `index`). The caller still
  // steps each (Step proves the address).
  size_t BulkRun(size_t index) const {
    size_t n = 0;
    for (size_t e = next; pending && e < commands.size(); ++e, ++n) {
      if (indices[e] != index + n) break;
      if (!natives.empty() && natives[e]) break;
    }
    return n;
  }
};

// S2 (plan S2, the CPU twin): the fields of one head proof that the twin compares between the mirror expansion (the
// command proof's front) and the native's view (NdAfHeadProveNative). Window / q are excluded (the bytes and
// decision checks cover them); descriptor page / copy / epoch differ by construction (a mirror takes the isolated
// full path, a native a binding holder) and are reported as bind_diff, never bad.
struct NdAfProveFields {
  uint8_t why = 0;
  uint64_t block = 0;
  uint32_t j = 0, ibase = 0, icount = 0, vbase = 0, vcount = 0;
  std::array<uint32_t, 6> stencil{};
  bool pipe_eq = false;
  bool vc = false;
  uint64_t key = 0;
  uint64_t lsh = 0;  // a hash of the L_sh bytes written for the member (into a scratch record)
  // reported separately
  uint32_t page = 0, copy = 0;
  uint64_t epoch = 0;
};
enum NdAfPfField : uint8_t {
  kNdAfPfWhy, kNdAfPfBlock, kNdAfPfJ, kNdAfPfIbase, kNdAfPfIcount, kNdAfPfVbase, kNdAfPfVcount, kNdAfPfStencil,
  kNdAfPfPipe, kNdAfPfVc, kNdAfPfKey, kNdAfPfLsh, kNdAfPfCount
};
constexpr const char* kNdAfPfNames[kNdAfPfCount] = {"why",    "block", "j",  "ibase", "icount", "vbase",
                                                    "vcount", "stencil", "pipe", "vc",  "key",    "lsh"};
// Bit f set: field f differs. A refused proof compares only `why` (its other fields are where it stopped).
inline uint32_t NdAfProveFieldsDiff(const NdAfProveFields& a, const NdAfProveFields& b) {
  uint32_t d = 0;
  if (a.why != b.why) d |= 1u << kNdAfPfWhy;
  if (a.why != 0 || b.why != 0) return d;
  if (a.block != b.block) d |= 1u << kNdAfPfBlock;
  if (a.j != b.j) d |= 1u << kNdAfPfJ;
  if (a.ibase != b.ibase) d |= 1u << kNdAfPfIbase;
  if (a.icount != b.icount) d |= 1u << kNdAfPfIcount;
  if (a.vbase != b.vbase) d |= 1u << kNdAfPfVbase;
  if (a.vcount != b.vcount) d |= 1u << kNdAfPfVcount;
  if (a.stencil != b.stencil) d |= 1u << kNdAfPfStencil;
  if (a.pipe_eq != b.pipe_eq) d |= 1u << kNdAfPfPipe;
  if (a.vc != b.vc) d |= 1u << kNdAfPfVc;
  if (a.key != b.key) d |= 1u << kNdAfPfKey;
  if (a.lsh != b.lsh) d |= 1u << kNdAfPfLsh;
  return d;
}
inline bool NdAfProveBindDiff(const NdAfProveFields& a, const NdAfProveFields& b) {
  return a.page != b.page || a.copy != b.copy || a.epoch != b.epoch;
}
// The comparator control's field: `rot` (rotated per check by the caller) when both proofs were accepted, else
// `why` -- a refused pair compares only `why`, so flipping any other field could never trip.
inline uint32_t NdAfProveFieldsCtlField(const NdAfProveFields& a, const NdAfProveFields& b, uint32_t rot) {
  return (a.why != 0 || b.why != 0) ? uint32_t(kNdAfPfWhy) : rot % kNdAfPfCount;
}
// The comparator control (gta4_quest_c_g_check_neg 1): flip field `f` of `x` (NdAfProveFieldsCtlField).
inline void NdAfProveFieldsFlip(NdAfProveFields& x, uint32_t f) {
  switch (f % kNdAfPfCount) {
    case kNdAfPfWhy: x.why = uint8_t(x.why ^ 0x40u); break;
    case kNdAfPfBlock: x.block ^= 1; break;
    case kNdAfPfJ: x.j ^= 1; break;
    case kNdAfPfIbase: x.ibase ^= 1; break;
    case kNdAfPfIcount: x.icount ^= 1; break;
    case kNdAfPfVbase: x.vbase ^= 1; break;
    case kNdAfPfVcount: x.vcount ^= 1; break;
    case kNdAfPfStencil: x.stencil[0] ^= 1; break;
    case kNdAfPfPipe: x.pipe_eq = !x.pipe_eq; break;
    case kNdAfPfVc: x.vc = !x.vc; break;
    case kNdAfPfKey: x.key ^= 1; break;
    default: x.lsh ^= 1; break;
  }
}

// S2 (gta4_quest_c_g bit 4): the per-walk pipeline memo of NdAfHeadProveNative. A native's stock pipeline is a
// function of its view's pipeline state (the record material's state, patched from its interns), its fixed state,
// its declaration object, its primitive type / restart and the head's target / registry generation (one per walk):
// the key holds every intern id (0 = not interned: never memoised), the declaration object and the primitive word.
// Only keys whose real lookup returned the head's pipeline are kept (4 entries, FIFO), so a hit is a key that
// already proved equal in this walk; a miss runs the lookup.
struct NdAfPipeMemo {
  std::array<uint64_t, 4> keys{};
  uint32_t n = 0, next = 0;
  void Reset() { n = next = 0; }
  bool Hit(uint64_t key) const {
    if (!key) return false;
    for (uint32_t i = 0; i < n; ++i)
      if (keys[i] == key) return true;
    return false;
  }
  void Add(uint64_t key) {
    if (!key || Hit(key)) return;
    keys[next] = key;
    next = (next + 1) % uint32_t(keys.size());
    if (n < keys.size()) ++n;
  }
};

// The member key of the title-order feed (nd_af_block.inc NdAfBlockNoteSources, formula,
// unchanged): `mix` = NdMix. vb_ident = uint64(VB handle) << 32 ^ generation, stream_offset /
// stride of the bound stream, the declaration content hash, the VS hash, the index buffer handle
// and generation, the draw's start / count / base vertex and the vertex-cache-order flag.
template <typename Mix>
uint64_t NdAfMemberKeyOf(Mix&& mix, uint64_t vb_ident, uint64_t stream_offset, uint32_t stride,
                         uint64_t decl_hash, uint64_t vs_hash, uint64_t ib_handle, uint64_t ib_generation,
                         uint32_t start, uint32_t count, int32_t base_vertex, bool vc) {
  uint64_t vb = mix(0xAFB, vb_ident);
  vb = mix(vb, stream_offset << 32 | stride);
  vb = mix(vb, decl_hash);
  vb = mix(vb, vs_hash);
  const uint64_t ib = mix(mix(0x1B, ib_handle << 1), ib_generation);
  return mix(mix(mix(vb, ib), uint64_t(start) << 32 | count),
             uint64_t(uint32_t(base_vertex)) << 8 | (vc ? 1u : 0u));
}
// The member key of a draw COMMAND as the head proof predicts it before the draw is recorded (nd_af_head.inc
// NdAfHeadProve, factored unchanged for S1, whose deferred natives are never recorded either): NdAfMemberKeyOf on the
// stream's resource handle ^ generation, the stream state's offset / stride, the declaration content hash, the VS
// hash, the index buffer's handle / generation and the DIP's start / count / base vertex, with the vertex-cache flag =
// `vc_order` (NdAfVcOrderIndependent of the draw, the caller's) and the range of (start, count) present in the index
// buffer's vertex_cache_ranges and `ready(*range)` (its persistent copy assumed available, design "vc"). `Command`:
// NativeCommand (deduced: the nested types are never named here) or the host test's mock with the same members. The
// caller checks the stream state / resource exist (kNdAfHeadStream).
template <typename Mix, typename Command, typename Ready>
uint64_t NdAfMemberKeyOfCommand(Mix&& mix, const Command& c, uint32_t stream, uint32_t start, uint32_t count,
                                int32_t base_vertex, bool vc_order, Ready&& ready) {
  bool vc = false;
  if (vc_order) {
    const auto& ranges = c.index_buffer->vertex_cache_ranges;
    const auto found = ranges.find(uint64_t(start) << 32 | count);
    vc = found != ranges.end() && found->second && ready(*found->second);
  }
  const auto& state = *c.pipeline_state;
  const auto* vs = state.vertex_shader_resource;
  const auto& stream_state = state.vertex_streams[stream];
  const auto& resource = c.vertex_buffers[stream];
  return NdAfMemberKeyOf(mix, uint64_t(resource->handle) << 32 ^ resource->generation, uint64_t(stream_state.offset),
                         stream_state.stride,
                         state.vertex_declaration_resource ? state.vertex_declaration_resource->content_hash : 0,
                         vs ? vs->hash : 0, uint64_t(c.index_buffer->handle), uint64_t(c.index_buffer->generation),
                         start, count, base_vertex, vc);
}
// nd_rec1.inc: both keys of NdAfMemberKeyOf (out[0] vc false, out[1] vc true) from one prefix -- vc enters
// only the last mix, so the pair costs one mix more than one key.
template <typename Mix>
void NdAfMemberKeyPair(Mix&& mix, uint64_t vb_ident, uint64_t stream_offset, uint32_t stride, uint64_t decl_hash,
                       uint64_t vs_hash, uint64_t ib_handle, uint64_t ib_generation, uint32_t start, uint32_t count,
                       int32_t base_vertex, uint64_t out[2]) {
  uint64_t vb = mix(0xAFB, vb_ident);
  vb = mix(vb, stream_offset << 32 | stride);
  vb = mix(vb, decl_hash);
  vb = mix(vb, vs_hash);
  const uint64_t ib = mix(mix(0x1B, ib_handle << 1), ib_generation);
  const uint64_t prefix = mix(mix(vb, ib), uint64_t(start) << 32 | count);
  const uint64_t bv = uint64_t(uint32_t(base_vertex)) << 8;
  out[0] = mix(prefix, bv);
  out[1] = mix(prefix, bv | 1u);
}

// RecordIndexedPrimitive's vertex-cache-order condition for an uint16 / uint32 triangle list
// drawn from its own index range (no restart; host_start_index == start), before the range lookup:
// `order_cvar` = gta4_native_vertex_cache_order, `blend_mask` = NativeBlendEnableMask(
// fixed.blend_controls, 0xF). Fixed: NativeFixedFunctionState (deduced).
template <typename Fixed>
bool NdAfVcOrderIndependent(const Fixed& fixed, uint32_t index_count, bool order_cvar, uint32_t blend_mask) {
  if (index_count < 96 || index_count % 3 != 0 || !order_cvar) return false;
  const bool monotonic_depth =
      fixed.depth_enable && (fixed.depth_function == 1 || fixed.depth_function == 3 ||
                             fixed.depth_function == 4 || fixed.depth_function == 6);
  const auto constant_write = [](uint32_t fail, uint32_t depth_fail, uint32_t pass) {
    return fail == 0 && depth_fail == 0 && pass <= 2;
  };
  const bool stencil_ok =
      !fixed.stencil_enable || !(fixed.stencil_write_mask & 0xFFu) ||
      (fixed.stencil_function == 7 &&
       constant_write(fixed.stencil_fail, fixed.stencil_depth_fail, fixed.stencil_pass) &&
       (!fixed.two_sided_stencil ||
        (fixed.ccw_stencil_function == 7 &&
         constant_write(fixed.ccw_stencil_fail, fixed.ccw_stencil_depth_fail, fixed.ccw_stencil_pass))));
  return monotonic_depth && stencil_ok && (fixed.depth_write_enable || !fixed.color_write_mask) &&
         !blend_mask;
}

// ---- a8f: head-issue consolidation, gta4_quest_af_consolidate ("decline-and-force") ----
// Why: a run issued at its head (bit 64) never reaches the feed's planner -- nd_af_head.inc ends the feed's run at its
// head (kNdAfEndHead, the feed holds only the head: NdAfBlockFlush returns at size < 2) -- so NdAfPlanRun's
// consolidation (nd_af_block_plan.h: one block of the whole run after two fragmented frames) never runs for a fully
// cached run; it stays drawn in as many segments as the blocks it was built from (4.3-5.3 segments per run against 1.6
// consolidated).
// Fix (N = the cvar > 0; 0 = off, today exactly): after every G-class head issue (no shadow / reflection run, no native
// items) the issued members' block segments are recorded under the run id (the feed's NdMix(core, head key), the key
// of NdAfBlockCache::frag). At a later head of the same run, before the walk (nothing proven yet, no state to undo),
// when NdAfConsolDue holds -- the record is at most kNdAfConsolRecent frames old and fragmented by the planner's own rule
// (NdAfFragmented), the run was not declined in the last N frames, fewer than kNdAfConsolCap heads were declined this
// frame -- the head DECLINES (NdAfHeadIssue returns false: the existing "nothing proven" fallback, the earlier path
// draws the run and its members are fed) and marks the run id; NdAfBlockFlush then raises that run's fragmented-frames
// count to 2 (nd_af_sim.h NdAfForceConsolidate, on the simulation's map too) and the plan consolidates it. Later heads
// find the consolidated block as the head key's newest index entry and continue in it; the old fragments go cold (LRU).
// Exact: the merged draws read the same members' bytes from another block of equal keys.
constexpr uint32_t kNdAfConsolCap = 4;             // declined heads per frame (each costs ~8 us per member)
constexpr uint64_t kNdAfConsolRecent = 2;          // frames a segment record stays usable
constexpr size_t kNdAfConsolMaxEntries = 100000;   // the record map is cleared past this (as NdAfBlockCache::frag)

// The block segments of `n` issued members in run order: `at(i)` gives member i's (block, j); a new segment wherever
// the next member does not continue the previous one's block at j + 1 (NdAfLiveSegmentsInto's block rule; a stencil
// or window change inside one block is not counted: consolidation cannot remove it).
template <typename At>
uint32_t NdAfHeadSegments(size_t n, At&& at) {
  uint32_t segments = 0;
  uint64_t prev_block = 0;
  uint32_t prev_j = 0;
  for (size_t i = 0; i < n; ++i) {
    const std::pair<uint64_t, uint32_t> p = at(i);
    if (!i || p.first != prev_block || p.second != prev_j + 1) ++segments;
    prev_block = p.first;
    prev_j = p.second;
  }
  return segments;
}
// The planner's fragmentation rule (NdAfPlanRun / NdSimRun: `segments > 1 + n / 8`).
inline bool NdAfFragmented(uint64_t segments, uint64_t n) { return segments > 1 + n / 8; }

// One run id's last record (NdAfMemberState::Head::consol).
struct NdAfConsolEntry {
  uint64_t frame = 0;               // NdAfBlockCache::frame of the head issue that recorded it
  uint32_t segments = 0, n = 0;     // its block segments, its members (head included)
  uint64_t declined = UINT64_MAX;   // the frame of the last decline (UINT64_MAX: never)
};
// Should the head of this run decline now (`frame` = NdAfBlockCache::frame, `every` = N, `declined_now` = heads
// declined this frame)? A frame counter that went back (cache reconfigured: frame restarts at 0) never makes an old
// decline block a new one.
inline bool NdAfConsolDue(const NdAfConsolEntry& e, uint64_t frame, uint32_t every, uint32_t declined_now,
                          uint32_t cap = kNdAfConsolCap) {
  if (!every || declined_now >= cap) return false;
  if (frame < e.frame || frame - e.frame > kNdAfConsolRecent) return false;
  if (!NdAfFragmented(e.segments, e.n)) return false;
  return e.declined == UINT64_MAX || frame < e.declined || frame - e.declined >= every;
}
// The decline of a due run: the record is consumed (segments 0), so a later decline needs a new fragmented head
// record after it (the forced plan's result shows at the next head issue) -- never two declines on one record.
inline void NdAfConsolDecline(NdAfConsolEntry& e, uint64_t frame) {
  e.declined = frame;
  e.segments = 0;
}

// Frame-level gate of the head issue (live frames only; the gates of NdAfMemberLatch hold). Off
// where a member's per-draw hooks matter: the census (counts every draw), the D3 gcull shadow
// (entries per draw), a debug draw drop, an O-G alt 3 replay. (An O-G frame stays on: a skipped
// member inside the block gets its entry at the loop top; before S nothing is checked and S then
// seeds from images that already hold the merged draw -- consistent, nd_af_head.inc.)
inline bool NdAfHeadGate(uint32_t lean, bool replay, bool census, bool gcull, bool debug_drop) {
  return (lean & kNdAfLeanHead) && !replay && !census && !gcull && !debug_drop;
}
