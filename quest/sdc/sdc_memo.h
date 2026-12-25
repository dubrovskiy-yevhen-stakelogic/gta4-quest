// SDC SR1 step 2a: the MEMBER PROOF MEMO, std-only (host test quest/sdc/tests/sdc_memo_tests.cpp). Behind
// gta4_quest_sdc bits 2048 / 4096 / 8192; needs the G walk (gta4_quest_c with 1024 | 8192 | 16384 and gta4_quest_c_g
// bit 2): it serves the walk's native items.
//
// WHY. A G native that is a member of a run is proven at its head every frame (quest/ndp/ndp_g_walk.inc
// NdAfHeadProveNative): a whole record view is filled (NdpFillView) and NdAfHeadProve's checks run on it (pipeline
// lookup, required streams, member key, block position, stencil selection, an observe-mode shared key for the rest and
// the LOD bias bits), 4-6 us per native. For a static object none of that moves between frames.
//
// WHAT. The worker gives every tagged static G native a FINGERPRINT of the static inputs of that proof (its interns'
// content hashes, the stream / index buffer identities and generations, the shader and declaration objects, the DIP
// range, the booleans, the record list facts). The recorder keeps, per item id, the proof's OUTPUTS with the
// fingerprint and the CONTEXT they were proven in (the head's pipeline, record family, stream, ID binding, the target
// signature, the frame globals the proof reads, the opener's static part of the shared block). A native whose item,
// fingerprint and context equal the entry's needs only the per-frame checks (binding results of its source against the
// head's and the opener's, the due list at its carrier's index, the block still holding its key, the window slot) and
// is appended to the run from the entry: no view, no proof.
//
// MODES. 2048 SHADOW: the memo decides, the full proof still runs and is compared with the decision field by field
// (nothing drawn differently). 4096 LIVE: a hit skips the view and the proof; every kRecheck-th frame of an item (and
// every twin check frame) the full proof runs and is compared. 8192 CONTROL (with 2048): one stored field of 1 hit in
// kNcEvery is flipped before the comparison, which must catch it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

namespace quest_sdc_memo {

inline constexpr uint32_t kModeShadow = 2048, kModeLive = 4096, kModeNc = 8192;
inline constexpr uint32_t kModeAny = kModeShadow | kModeLive | kModeNc;
// 16384 (with a memo bit): the title tags no record for the memo -- every native is keyed by its fingerprint (below).
inline constexpr uint32_t kModeNoTag = 16384;
// A native without an item id (a dynamic object, a static command the census has not settled, or kModeNoTag) is keyed
// by its fingerprint: the proof's outputs are a function of the fingerprint and the context, the key only finds the
// entry. Low 6 bits kUntagged (never a phase slot), so the two kinds of key never meet.
inline constexpr uint32_t kUntagged = 62;
constexpr uint64_t KeyOfFp(uint64_t fp) {
  uint64_t k = (fp ^ (fp >> 31)) * 0x9E3779B97F4A7C15ull;
  k ^= k >> 29;
  return (k & ~uint64_t{63}) | kUntagged | (uint64_t{1} << 63);
}
constexpr bool Untagged(uint64_t item) { return (item & 63u) == kUntagged; }
// SR1 step 2b, the SOLO ISSUE: a lone G draw that track C keeps as a "solo native" (gta4_quest_c_rc bits 64 / 128;
// its fast single path GFAST, bit 32) is drawn from its item instead of the old body's RecordIndexedPrimitive.
// 32768 SHADOW: the worker places every solo in a record window of its own (quest/sdc/sdc_place.h), the block feed
// builds blocks for runs of one, the recorder learns the solo's head facts where the old body draws it and compares
// its decision with them every frame; nothing is drawn differently. 65536
// LIVE: a decision draws the solo by its member pipeline from its block and its window record. 131072: GFAST is not
// refused on S1 frames (the shadow redraw frames), where a solo would otherwise take the whole old body.
inline constexpr uint32_t kModeSolo = 32768, kModeSoloLive = 65536, kModeGfastS1 = 131072;
inline constexpr uint32_t kModeSoloAny = kModeSolo | kModeSoloLive;
// 262144, the ROLE SPLIT (worker, with gta4_quest_c_rc 64 | 128): a lone G draw whose role key differs from its
// group's -- another shader pair, write mask, blend ... than the carrier's NdCmdLite record stands for; track C expands
// it as an opener for that reason alone -- stays a solo native behind a NEW carrier of the same group, whose NdCmdLite
// record is made from the solo's own record (the frame scanners see a draw of its role at its place). Never in a
// mirrored (O-CL-G sampled) group.
inline constexpr uint32_t kModeRoleSplit = 262144;
// 524288, the NATIVE HEAD (with 65536): a run head -- the next record links to it; track C expands it so that the
// recorder's walk has a command to start from -- stays a native as well. The worker writes it as slot 0 of its window
// through the writer's own protocol (its previous draw becomes the head), so its members follow in the same window as
// natives; the recorder issues the whole run inside the carrier: the head from its item, the members through the
// proof memo of step 2a (context: the head's fingerprint), one NdAfLiveIssue. Never in a mirrored group.
inline constexpr uint32_t kModeHead = 524288;
// Src::regs bit: the solo is such a head (its window may hold more records).
inline constexpr uint32_t kSrcHead = 0x80000000u;
// The bits the worker's side list serves, and every bit of this header (the title strips them with kModeNoTag).
inline constexpr uint32_t kModeWork = kModeAny | kModeSoloAny;
// 1048576, the ITEM FIRST (with 65536; step 5a): a solo is tried from its item before the A-full feed sees its view;
// drawn from the item it is not fed at all (its block exists; the feed's run ends at it, as at a draw that does not
// link). The old body's draw of a solo is fed right before it, as always.
inline constexpr uint32_t kModeItemFirst = 1048576;
// 2097152, the LEAN SOLO (with 65536; step 5b): a solo is drawn from its item BEFORE its record view is filled, when
// a solo with the same key -- target intern, fixed-state intern, pixel shader, render phase -- went through the whole
// fast single path earlier in the SAME render scope with no command but draws in between. What that path does per
// draw besides the draw (the target resolve and its equality with the scope's, the shadow-window and shadow-tail
// hooks, the skip / off ranges, the content claims of the scope's surfaces) reads only those four of a draw, and the
// earlier draw left their results standing: the same rule by which a run's members are drawn without them. The
// binding results come from the binding source the view would copy. A head solo, a recheck, any miss: the full path.
inline constexpr uint32_t kModeLean = 2097152;
// 4194304, the RUN ITEM (with 524288; step 6): a native head's run proven member by member is remembered whole --
// each member's item, fingerprint, block position, index range, stencil, LOD bits. The next time the same head offers
// the same members in the same order under the same context, with no block evicted since and no member due for its
// recheck, the members are appended from the entry: per member only the frame's conditions of the proof memo (its
// binding source, its ring copy, its window slot) are tested and its L_sh slots written -- no table lookups, no block
// position search. A frame with a member due goes member by member as before and is compared with the entry.
inline constexpr uint32_t kModeRun = 4194304;
// 8388608, the FAST BLOCK LOOKUP (quest/sdc/sdc_bfast.h): the recorder's lookups of a geometry block by its id (and
// of the block's allocation) go through a direct-mapped side table in front of the node hash maps -- for run members
// from the memo, solos from items and the shadow members' positions. The answers are the maps' (1 hit in 64 is
// rechecked: GTA4ND 'sdc-bfast' bad must be 0); with the memo / solo bits.
inline constexpr uint32_t kModeBfast = 8388608;
inline constexpr uint32_t kModeAll = kModeAny | kModeNoTag | kModeSoloAny | kModeGfastS1 | kModeRoleSplit | kModeHead |
                                     kModeItemFirst | kModeLean | kModeRun | kModeBfast;
// Why a run was not served from its entry: no entry of this signature, a member due for its recheck, a block evicted
// since, a frame condition of a member (binding source / ring copy / window slot / index count), a due at the
// carrier or the head tripwire, no walk context.
// (epoch: a block of the run left the cache or no longer holds a member's geometry at its place; memo: an entry left
// the proof memo's table since the run was learned)
enum RunNo : uint8_t { kRnNew, kRnDue, kRnEpoch, kRnBind, kRnRing, kRnWindow, kRnCmd, kRnOff, kRnMemo, kRnCount };
inline constexpr const char* kRunNoNames[kRnCount] = {"new", "due", "epoch", "bind", "ring",
                                                      "window", "cmd", "off", "memo"};
// Why a lean try went to the full path: no key in this scope, the record / its declaration / a view object missing,
// a due at the carrier (the walk proof's pure list), an open run, the item (new, changed, recheck, a frame condition).
enum LeanNo : uint8_t { kLqKey, kLqGate, kLqDue, kLqOpen, kLqItem, kLqCount };
inline constexpr const char* kLeanNoNames[kLqCount] = {"key", "gate", "due", "open", "item"};
inline constexpr size_t kLod = 32;          // >= kShaderTextureCount (static_assert at the glue)
inline constexpr uint32_t kBuckets = 4096;  // x kWays entries
inline constexpr uint32_t kWays = 4;
inline constexpr uint32_t kRecheck = 32;    // live: an item's full proof every kRecheck-th frame
inline constexpr uint32_t kNcEvery = 16;

inline uint64_t Mix(uint64_t h, uint64_t v) {
  h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
  h *= 0xD6E8FEB86659FD93ull;
  return h ^ (h >> 32);
}

// What the worker hands over per native (parallel to the frame's native list). item 0: not a tagged static record.
struct Src {
  uint64_t item = 0;
  uint64_t fp = 0;
  uint32_t window = UINT32_MAX;  // step 2b: a solo's own record window (ring offset; UINT32_MAX: not placed)
  uint32_t regs = 0;             // ... the registers of its record (the worker's list size)
  uint64_t v_ps = 0;             // ... the PS groups its record carries (the record list's input)
};

// The proof's outputs that do not depend on the frame.
struct Out {
  uint64_t key = 0;                    // the member key (its vertex-cache flag as proven: `vc`)
  uint64_t block = 0;                  // the block position as proven (diagnostics: the position is looked up again)
  uint32_t j = 0;
  uint32_t icount = 0;
  std::array<uint32_t, 6> stencil{};
  std::array<uint32_t, kLod> lod{};    // the LOD bias bits of its L_sh slots
  const void* ps = nullptr;            // its pixel shader (the stereo tape's note)
  uint8_t vc = 0;
  uint8_t depth_rw = 0;                // depth test and depth write on (a due term reads it)
};

template <class O>
struct EntryT {
  uint64_t item = 0, fp = 0, ctx = 0;
  uint32_t frame = 0;    // last learned / used
  uint32_t learned = 0;  // frame of the last full proof
  O out;
};
using Entry = EntryT<Out>;

// Why a native was not served from the memo.
enum Miss : uint8_t {
  kHit,
  kMissNoItem,   // not a tagged static record (or the side list is missing)
  kMissOff,      // the walk / the carrier has no context (a check frame, an opener with environment data, D3 active)
  kMissNew,      // no entry of this item
  kMissFp,       // another fingerprint (the object changed: a relearn event)
  kMissCtx,      // another context (another head pipeline / family / target / opener)
  kMissRecheck,  // live: this frame's periodic full proof of the item
  // per-frame conditions (the entry stands; the full proof decides this frame)
  kSoftBind,     // the source's page / copy / paging epoch against the head's and the active ones
  kSoftPage,     // the source's page / copy is not the previous member's (link item 7)
  kSoftEpoch,    // the source's descriptor epochs are not the opener's (link item 6: the rest)
  kSoftRest0,    // the opener has no shared rest
  kSoftDue,      // a planned due at the carrier's index
  kSoftBlock,    // the key has no block / another index count / no allocation
  kSoftWindow,   // the window slot
  kSoftTrip,     // the head-validity tripwire
  kMissCount
};
inline constexpr std::array<const char*, kMissCount> kMissNames{
    "hit", "noitem", "off", "new", "fp", "ctx", "recheck", "bind", "page", "epoch", "rest0", "due", "block", "window",
    "trip"};

// The fields compared between a memo decision and the full proof of the same native.
enum Field : uint8_t {
  kFWhy,      // the full proof refused a native the memo would have accepted
  kFKey,      // another member key that is not this draw's other vertex-cache key (MemberVcOnly)
  kFVc,       // another key only by the vertex-cache flag (the range became ready: benign, the entry is relearned)
  kFPos,      // another block position for the same key
  kFCount,    // index count
  kFStencil,
  kFLod,
  kFPs,
  kFDepth,
  kFieldCount
};
inline constexpr std::array<const char*, kFieldCount> kFieldNames{"why",     "key", "vc", "pos",  "count",
                                                                  "stencil", "lod", "ps", "depth"};
// kFVc is a relearn event, not an error.
inline constexpr uint32_t kBadMask = ((1u << kFieldCount) - 1) & ~(1u << kFVc);

// The full proof's result, as the comparison reads it.
struct Full {
  bool ok = false;  // why == kNdAfHeadOk
  Out out;          // valid when ok
  // The draw's two canonical member keys (the proof's own key function on its view with the vertex-cache flag forced
  // off / on), filled when a key moved; 0 = not computed (then no key difference is a vc relearn).
  uint64_t k0 = 0, k1 = 0;
};
// The position the memo's hit path found this frame (the same lookup as the proof's, from the entry's key).
struct Pos {
  uint64_t block = 0;
  uint32_t j = 0;
};

// A key difference is the vertex-cache flag alone when the two keys are the draw's two possible keys (`k0` without the
// flag, `k1` with it; nd_af_head.h NdAfMemberKeyOf mixes the flag last).
constexpr bool HeadVcOnly(uint64_t was, uint64_t now, uint64_t k0, uint64_t k1) {
  return was != now && (was == k0 || was == k1) && (now == k0 || now == k1);
}
// The member's form of HeadVcOnly. A changed flag alone is no proof -- an unrelated key (another geometry) that moved
// together with the flag is a key error; each flag must also be the one its key carries.
constexpr bool MemberVcOnly(uint64_t was, bool was_vc, uint64_t now, bool now_vc, uint64_t k0, uint64_t k1) {
  return was_vc != now_vc && HeadVcOnly(was, now, k0, k1) && (was == k1) == was_vc && (now == k1) == now_vc;
}

inline uint32_t Diff(const Out& memo, const Pos& memo_pos, const Full& full, const Pos& full_pos, size_t lod_n) {
  if (!full.ok) return 1u << kFWhy;
  uint32_t d = 0;
  if (memo.key != full.out.key) {
    d |= MemberVcOnly(memo.key, memo.vc != 0, full.out.key, full.out.vc != 0, full.k0, full.k1) ? 1u << kFVc
                                                                                                   : 1u << kFKey;
  } else if (memo_pos.block != full_pos.block || memo_pos.j != full_pos.j) {
    d |= 1u << kFPos;
  }
  if (memo.icount != full.out.icount) d |= 1u << kFCount;
  if (memo.stencil != full.out.stencil) d |= 1u << kFStencil;
  if (std::memcmp(memo.lod.data(), full.out.lod.data(), sizeof(uint32_t) * (lod_n < kLod ? lod_n : kLod)) != 0)
    d |= 1u << kFLod;
  if (memo.ps != full.out.ps) d |= 1u << kFPs;
  if (memo.depth_rw != full.out.depth_rw) d |= 1u << kFDepth;
  return d;
}

// A full proof that REFUSED a native the memo would accept, at the block lookup of a key that differs from the entry's
// only by the vertex-cache flag: the range became ready and the block of the reordered key is not built yet. The same
// relearn event as kFVc with a block (the old path draws the native alone this frame and its feed builds the block; the
// memo keeps the unordered block of the same triangles until its recheck). `full_key` / `full_vc`: the key the proof
// computed before the lookup failed; `k0` / `k1`: the draw's canonical pair (Full) -- a refusal under a foreign key is
// not this event.
inline bool VcRefusal(const Out& memo, bool refused_at_key, uint64_t full_key, bool full_vc, uint64_t k0,
                      uint64_t k1) {
  return refused_at_key && full_key != memo.key && MemberVcOnly(memo.key, memo.vc != 0, full_key, full_vc, k0, k1);
}

// The control (bit 8192): one stored field of the decision flipped (rotating over the fields a comparison can see
// without changing the position lookup): returns the Field it must trip.
inline uint8_t NcFlip(Out& out, uint32_t rot) {
  switch (rot % 4u) {
    case 0: out.stencil[0] ^= 1u; return kFStencil;
    case 1: out.lod[0] ^= 0x00800000u; return kFLod;
    case 2: out.icount += 3; return kFCount;
    default: out.depth_rw ^= 1u; return kFDepth;
  }
}

struct Counts {
  uint64_t frames = 0, walks = 0;
  uint64_t natives = 0;                       // native proofs asked (each lands in why[] once)
  uint64_t untagged = 0, untagged_hit = 0;    // ... of them keyed by their fingerprint, and those with a decision
  std::array<uint64_t, kMissCount> why{};     // kHit = a memo decision existed (shadow: compared; live: served)
  uint64_t served = 0;                        // live: natives appended from the memo (no view, no proof)
  uint64_t cmp = 0, cmp_ok = 0;               // decisions compared with the full proof (shadow / recheck / twin)
  std::array<uint64_t, kFieldCount> bad{};    // ... by field (vc is a relearn event)
  uint64_t soft_full_ok = 0;                  // a soft miss the full proof then accepted (a lost hit, not an error)
  uint64_t soft_full_no = 0;                  // a soft miss the full proof refused too
  uint64_t learn = 0, relearn = 0, evict = 0; // entries written: new item / an item's entry replaced / another id out
  uint64_t full_ok = 0, full_no = 0;          // full proofs run on memo-eligible natives
  uint64_t nc_inj = 0, nc_trip = 0;
  uint64_t memo_ns = 0, memo_timed = 0;       // 1 of 64 served natives
  uint64_t full_ns = 0, full_timed = 0;       // 1 of 64 full proofs (view + proof)
};

template <class O, uint32_t kN>  // kN buckets of kWays entries
class TableT {
 public:
  using Entry = EntryT<O>;
  TableT() : slots_(new Entry[size_t(kN) * kWays]()) {}

  static uint32_t BucketOf(uint64_t item) { return uint32_t((item >> 6) * 0x9E3779B97F4A7C15ull >> 40) % kN; }
  static bool RecheckDue(uint64_t item, uint32_t frame) { return ((item >> 6) + frame) % kRecheck == 0; }

  // The entry of `item` that serves (fp, ctx), or null with the reason. `live`: the periodic recheck applies.
  const Entry* Lookup(uint64_t item, uint64_t fp, uint64_t ctx, uint32_t frame, bool live, Miss& why) {
    Entry* const e = Find(item);
    if (!e) {
      why = kMissNew;
      return nullptr;
    }
    if (e->fp != fp) {
      why = kMissFp;
      return nullptr;
    }
    if (e->ctx != ctx) {
      why = kMissCtx;
      return nullptr;
    }
    if (live && RecheckDue(item, frame)) {
      why = kMissRecheck;
      return e;  // (the caller compares the full proof with it)
    }
    e->frame = frame;
    why = kHit;
    return e;
  }
  // The entry of `item` whatever its fingerprint / context (the comparison after a recheck).
  const Entry* Peek(uint64_t item) { return Find(item); }

  // After a successful full proof: the entry of `item` (new, or replaced). Returns 0 new, 1 replaced, 2 new with an
  // eviction of another id.
  int Learn(uint64_t item, uint64_t fp, uint64_t ctx, uint32_t frame, const O& out) {
    Entry* e = Find(item);
    int r = 1;
    if (!e) {
      Entry* const b = &slots_[size_t(BucketOf(item)) * kWays];
      e = &b[0];
      r = 2;
      for (uint32_t w = 0; w < kWays; ++w) {
        if (!b[w].item) {
          e = &b[w];
          r = 0;
          break;
        }
        if (b[w].frame < e->frame) e = &b[w];  // (the least recently used of a full bucket)
      }
    }
    if (r == 2) ++epoch_;  // (another item's entry left)
    e->item = item;
    e->fp = fp;
    e->ctx = ctx;
    e->frame = e->learned = frame;
    e->out = out;
    return r;
  }
  void Forget(uint64_t item) {
    if (Entry* const e = Find(item)) {
      *e = Entry{};
      ++epoch_;
    }
  }
  void Clear() {
    for (size_t i = 0; i < size_t(kN) * kWays; ++i) slots_[i] = Entry{};
    ++epoch_;
  }
  // Moves whenever an entry leaves the table (forgotten after a refused proof, evicted, cleared): what was derived
  // from several entries under an equal epoch (step 6, the run items) still has every one of them.
  uint64_t Epoch() const { return epoch_; }

 private:
  Entry* Find(uint64_t item) {
    if (!item) return nullptr;
    Entry* const b = &slots_[size_t(BucketOf(item)) * kWays];
    for (uint32_t w = 0; w < kWays; ++w)
      if (b[w].item == item) return &b[w];
    return nullptr;
  }
  std::unique_ptr<Entry[]> slots_;
  uint64_t epoch_ = 1;
};
using Table = TableT<Out, kBuckets>;

// ---- step 2b: the solo issue ----
// What a lone draw's issue needs besides its window record, learned where the old body draws it (all of it is a
// function of the fingerprint and the context: the target, the frame globals).
struct HeadOut {
  uint64_t base = 0, member = 0;        // its stock pipeline and the member pipeline of it (handle identities)
  const void* family = nullptr;         // the record family of the member pipeline
  uint32_t stream = 0, id_binding = 0;  // the block's vertex stream and ID bindings
  uint32_t list_n = 0;                  // registers of the family's record list (= the worker's `regs`)
  uint64_t key = 0;                     // the member key of its geometry (the block feed's)
  uint64_t shared = 0;                  // id of its shared block outside the L_sh registers
  std::array<uint32_t, 6> stencil{}, viewport{};
  std::array<int64_t, 4> scissor{};
  std::array<uint32_t, 3> depth_bias{};
  std::array<uint32_t, 4> blend{};
  std::array<uint32_t, kLod> lod{};     // the LOD bias bits of its L_sh slots
  const void* ps = nullptr;
};
enum HeadField : uint8_t {
  kHPipe, kHFamily, kHStream, kHKey, kHShared, kHStencil, kHViewport, kHScissor, kHDepthBias, kHBlend, kHLod, kHPs,
  kHVc,  // the key moved only by its vertex-cache flag (HeadVcOnly): a relearn event, as the proof memo's kFVc
  kHFieldCount
};
inline constexpr std::array<const char*, kHFieldCount> kHeadFieldNames{
    "pipe", "family", "stream", "key", "shared", "stencil", "viewport", "scissor", "dbias", "blend", "lod", "ps", "vc"};
inline constexpr uint32_t kHeadBadMask = ((1u << kHFieldCount) - 1) & ~(1u << kHVc);
// (HeadVcOnly: defined with the proof memo's Diff above, which uses it too)
inline uint32_t HeadDiff(const HeadOut& a, const HeadOut& b, size_t lod_n) {
  uint32_t d = 0;
  if (a.base != b.base || a.member != b.member) d |= 1u << kHPipe;
  if (a.family != b.family || a.list_n != b.list_n) d |= 1u << kHFamily;
  if (a.stream != b.stream || a.id_binding != b.id_binding) d |= 1u << kHStream;
  if (a.key != b.key) d |= 1u << kHKey;
  if (a.shared != b.shared) d |= 1u << kHShared;
  if (a.stencil != b.stencil) d |= 1u << kHStencil;
  if (a.viewport != b.viewport) d |= 1u << kHViewport;
  if (a.scissor != b.scissor) d |= 1u << kHScissor;
  if (a.depth_bias != b.depth_bias) d |= 1u << kHDepthBias;
  if (a.blend != b.blend) d |= 1u << kHBlend;
  if (std::memcmp(a.lod.data(), b.lod.data(), sizeof(uint32_t) * (lod_n < kLod ? lod_n : kLod)) != 0) d |= 1u << kHLod;
  if (a.ps != b.ps) d |= 1u << kHPs;
  return d;
}
using HeadTable = TableT<HeadOut, 2048>;
using HeadEntry = EntryT<HeadOut>;

// Where a solo went at the recorder (each solo that reached the fast single path lands in one).
enum SoloWhy : uint8_t {
  kSwDecided,   // a decision from its entry (shadow: compared; live: drawn from it)
  kSwOff,       // no side entry / no context this frame
  kSwNoWin,     // the worker did not place it (no record list, the ring full, the bit came later)
  kSwNew, kSwFp, kSwCtx, kSwRecheck,
  kSwRing,      // its constants are not this frame's ring copies
  kSwOpen,      // an A-full run is open
  kSwPipe,      // the member pipeline of its stock pipeline is gone / not ready / another one
  kSwBlock,     // its key has no block / another index count / no allocation
  kSwWindow,    // the window record does not fit the family's list
  kSwShared,    // its shared block is unknown or could not be uploaded
  kSwSets,      // the descriptor sets / the window set of this frame slot
  kSwCount
};
inline constexpr std::array<const char*, kSwCount> kSoloWhyNames{
    "decided", "off", "nowin", "new", "fp", "ctx", "recheck", "ring", "open", "pipe", "block", "window", "shared",
    "sets"};
// Why the old body's draw of a solo taught nothing.
enum SoloLearnNo : uint8_t {
  kLnEntry,   // no ready member pipeline for its stock pipeline, or a family the live path does not take
  kLnFeed,    // the block feed did not note it (no member key)
  kLnRing,    // set 2 was not the ring set with its PS ring copy
  kLnPush,    // non-zero push constants (constant buffer addresses the issue does not reproduce)
  kLnState,   // a dynamic state / stencil the cache does not hold
  kLnList,    // its record list is not the family's
  kLnShared,  // no shared block / no room in the store
  kLnCount
};
inline constexpr std::array<const char*, kLnCount> kSoloLearnNoNames{"entry", "feed",  "ring",  "push",
                                                                     "state", "list",  "shared"};
struct SoloCounts {
  uint64_t frames = 0;
  uint64_t solos = 0;                          // solos at the fast single path (each lands in why[] once)
  std::array<uint64_t, kSwCount> why{};
  uint64_t served = 0;                         // live: drawn from the item (no RecordIndexedPrimitive)
  uint64_t cmp = 0, cmp_ok = 0;
  std::array<uint64_t, kHFieldCount> bad{};
  uint64_t learn = 0, relearn = 0, evict = 0;
  std::array<uint64_t, kLnCount> learn_no{};
  uint64_t issue_ns = 0, issue_timed = 0;      // 1 of 16 served
  uint64_t rip_ns = 0, rip_timed = 0;          // 1 of 16 old-body draws of a solo
  uint64_t shared_up = 0;                      // shared blocks uploaded (once a frame per block)
  // step 4 (kModeHead): head solos seen with followers in their window, runs issued, followers offered / proven
  uint64_t heads = 0, runs = 0, run_offered = 0, run_members = 0;
  // (gta4_quest_sdc_ocl 1): runs issued on a MIRRORED carrier (inside an O-CL-G sample) and their members
  uint64_t run_mirror = 0, run_mirror_members = 0;
  uint64_t lean_mirror = 0;  // (gta4_quest_sdc_ocl 4) short solos drawn on a mirrored carrier
  // step 5a: solos drawn from their item and not fed; the fast single path of a solo by part, 1 of 16 ([0] drawn
  // from the item, [1] by the old body): view fill, eligibility + target, hooks, draw (+ feed), bookkeeping
  uint64_t feed_skip = 0;
  uint64_t part_ns[2][5] = {}, part_n[2] = {};
  // step 5b (kModeLean): tries, solos drawn lean (also counted in solos / served), why not
  uint64_t lean_try = 0, lean = 0, lean_no[kLqCount] = {};
  // step 6 (kModeRun): head runs looked up, served whole (and their members), learned, compared with the member-by-
  // member result of a recheck frame (bad: a member's index count / stencil / LOD bits / geometry key differs)
  uint64_t run_try = 0, run_hit = 0, run_hit_members = 0, run_learn = 0, run_cmp = 0, run_bad = 0, run_moved = 0;
  uint64_t run_no[kRnCount] = {};
  uint64_t run_forget = 0;  // entries dropped because the member-by-member proof no longer proved every member
  uint64_t run_reval = 0;   // entries whose block positions were checked again after an eviction and still hold
};
inline std::string SoloLine(const SoloCounts& c, uint32_t bits, uint64_t w_placed, uint64_t w_nolist, uint64_t w_full,
                            uint64_t w_split = 0) {
  char buf[1400];
  size_t n = 0;
  const auto put = [&](const char* fmt, auto... args) {
    if (n >= sizeof(buf)) return;
    const int k = std::snprintf(buf + n, sizeof(buf) - n, fmt, args...);
    if (k > 0) n = (n + size_t(k) < sizeof(buf)) ? n + size_t(k) : sizeof(buf) - 1;
  };
  put("sdc-solo b=%u frames=%llu w[placed:%llu nolist:%llu full:%llu split:%llu] solos=%llu served=%llu why[", bits,
      (unsigned long long)c.frames, (unsigned long long)w_placed, (unsigned long long)w_nolist,
      (unsigned long long)w_full, (unsigned long long)w_split, (unsigned long long)c.solos,
      (unsigned long long)c.served);
  for (size_t i = 0; i < kSwCount; ++i)
    if (c.why[i]) put(" %s:%llu", kSoloWhyNames[i], (unsigned long long)c.why[i]);
  put(" ] cmp=%llu ok=%llu bad[", (unsigned long long)c.cmp, (unsigned long long)c.cmp_ok);
  for (size_t i = 0; i < kHFieldCount; ++i)
    if (c.bad[i]) put(" %s:%llu", kHeadFieldNames[i], (unsigned long long)c.bad[i]);
  put(" ] learn=%llu relearn=%llu evict=%llu learn_no[", (unsigned long long)c.learn, (unsigned long long)c.relearn,
      (unsigned long long)c.evict);
  for (size_t i = 0; i < kLnCount; ++i)
    if (c.learn_no[i]) put(" %s:%llu", kSoloLearnNoNames[i], (unsigned long long)c.learn_no[i]);
  put(" ] shared_up=%llu issue_ns=%.0f/%llu rip_ns=%.0f/%llu heads=%llu runs=%llu run_members=%llu/%llu",
      (unsigned long long)c.shared_up, c.issue_timed ? double(c.issue_ns) / double(c.issue_timed) : 0.0,
      (unsigned long long)c.issue_timed, c.rip_timed ? double(c.rip_ns) / double(c.rip_timed) : 0.0,
      (unsigned long long)c.rip_timed, (unsigned long long)c.heads, (unsigned long long)c.runs,
      (unsigned long long)c.run_members, (unsigned long long)c.run_offered);
  return std::string(buf, n);
}

// One native's passage through the memo (the glue's scratch between its decision and the full proof's result).
struct Try {
  bool on = false;        // an item with a context: the full proof's result is compared / learned
  bool decided = false;   // every hit condition held: `out` / `pos` are the memo's decision
  bool nc = false;        // the control flipped a field of `out`
  uint8_t nc_field = 0;
  Miss why = kMissNoItem;
  uint64_t item = 0, fp = 0, ctx = 0;
  Out out;
  Pos pos;
  uint64_t t0 = 0;        // 1 of 64: the clock at the start of the full path
};

// `sdc-memo` (one per ~5 s window; parsed by quest/tools/sdc/sr1_memo.py).
inline std::string Line(const Counts& c, uint32_t bits) {
  char buf[1400];
  size_t n = 0;
  const auto put = [&](const char* fmt, auto... args) {
    if (n >= sizeof(buf)) return;
    const int k = std::snprintf(buf + n, sizeof(buf) - n, fmt, args...);
    if (k > 0) n = (n + size_t(k) < sizeof(buf)) ? n + size_t(k) : sizeof(buf) - 1;
  };
  put("sdc-memo b=%u frames=%llu walks=%llu natives=%llu untag=%llu/%llu served=%llu why[", bits,
      (unsigned long long)c.frames, (unsigned long long)c.walks, (unsigned long long)c.natives,
      (unsigned long long)c.untagged_hit, (unsigned long long)c.untagged, (unsigned long long)c.served);
  for (size_t i = 0; i < kMissCount; ++i)
    if (c.why[i]) put(" %s:%llu", kMissNames[i], (unsigned long long)c.why[i]);
  put(" ] cmp=%llu ok=%llu bad[", (unsigned long long)c.cmp, (unsigned long long)c.cmp_ok);
  for (size_t i = 0; i < kFieldCount; ++i)
    if (c.bad[i]) put(" %s:%llu", kFieldNames[i], (unsigned long long)c.bad[i]);
  put(" ] soft_ok=%llu soft_no=%llu full_ok=%llu full_no=%llu learn=%llu relearn=%llu evict=%llu nc=%llu/%llu "
      "memo_ns=%.0f/%llu full_ns=%.0f/%llu",
      (unsigned long long)c.soft_full_ok, (unsigned long long)c.soft_full_no, (unsigned long long)c.full_ok,
      (unsigned long long)c.full_no, (unsigned long long)c.learn, (unsigned long long)c.relearn,
      (unsigned long long)c.evict, (unsigned long long)c.nc_trip, (unsigned long long)c.nc_inj,
      c.memo_timed ? double(c.memo_ns) / double(c.memo_timed) : 0.0, (unsigned long long)c.memo_timed,
      c.full_timed ? double(c.full_ns) / double(c.full_timed) : 0.0, (unsigned long long)c.full_timed);
  return std::string(buf, n);
}

// The window's verdict: BAD when a comparison found a field outside kFVc, or a control was not caught.
inline bool WindowBad(const Counts& c) {
  for (size_t i = 0; i < kFieldCount; ++i)
    if ((kBadMask >> i & 1u) && c.bad[i]) return true;
  return false;
}

}  // namespace quest_sdc_memo
