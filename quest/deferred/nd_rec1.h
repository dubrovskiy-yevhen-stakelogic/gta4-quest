// The std-only parts of the dense draw record line NdDrawRec1 (gta4_quest_m46 bit 1, nd_rec1.inc).
// Host test: tests/nd_rec1_tests.cpp (bash quest/deferred/tests/run_rec1_tests.sh).
//
// F1 delivers NO recorder saving by itself: the render worker writes one 64 B line per command of the
// assembled frame, parallel to NdCmdLite's records (NdLiteFrame::recs1), and a check mode proves every
// field against the command on the recorder; the consumers (look-ahead / feed F2, head proof / accept F3)
// come later. This header: the record, its bits and field table, the field compare and the negative
// control's flips, the interns (session: the template; per frame: the shared key's command part and the
// texture signature), the look-ahead's placement rule (NdAfPlacedOf, extracted from nd_af_runs.inc and
// called there unchanged) with the worker's one-draw-late slot-0 back-patch, the worker's hand-off from
// NdAfWorkerWrite to retain_assembled, and the recorder's cmd_touch counters (ND_CMD_TOUCH).
//
// A5 F2 (gta4_quest_m46 bit 2): step 1, the template / core interns get epochs (NdRec1EpochIntern: bounded in a
// multi-hour session, no id of a readable frame ever invalidated); the facts line NdRec1Facts (NdLiteFrame::facts1)
// and the recorder's pure parts of the record-made A-full facts: NdF2Rt (the recorder-time words), NdF2Result /
// NdF2FactsTo (the facts the look-ahead and the feed keep), the oracle's field compare and flips, the per-frame
// shared-rest memo NdF2RestMemo and its key, the context ids, the state g_nd_f2 (nd_rec1.inc NdF2Fact).
//
// Included at global scope (tests) and inside namespace rex::graphics::gta4_native (graphics_system.cpp,
// through nd_af_block.inc's headers and nd_cmd_lite.h); #pragma once. Every function is inline.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <type_traits>
#include <vector>

// gta4_quest_m46 bits (nd_rec1.inc).
inline constexpr uint32_t kNdM46Rec1 = 1u;  // F1: the worker writes the record line; cmd_touch counters
inline constexpr uint32_t kNdM46F2 = 2u;    // F2 (needs bit 1): the facts line; the look-ahead / feed read records
inline constexpr uint32_t kNdM46F2NoPf = 4u;  // F2 A/B (with 2): the look-ahead drops the R11 prefetch on F2 frames

// ---- the record ------------------------------------------------------------------------------------------
// Light fields (every draw, at retain_assembled): bits Valid / Dip / IsoW / Consts / DrawOk / Placed / Slot0 /
// Seen / Afx / M0 / WLink / Moved, start / count / base_vertex (Dip), win / q (Placed). Heavy fields (Dip && Afx &&
// Placed; a slot-0 draw gets them one draw late, when its successor's stamp names it): mkey, tmpl_id,
// sh_cmd_id, texsig, sh_off / sh_span, stride, stream, id_binding, stencil and the bits Stream1 / VbOk /
// VcIndep / VcCvar / ShCompact / StencilRep / Fit / TmplOk / ShCmdOk / TexOk / Heavy. A non-draw command
// gets a zeroed line (the array stays parallel to NdCmdLite's records and to current_frame_).
// Ids: 0 = none (never compares equal); an id is valid only with its Ok bit.
struct alignas(64) NdDrawRec1 {
  uint64_t mkey[2];     //  0 NdAfMemberKeyOf with vc 0 / vc 1 (VbOk)
  uint32_t start;       // 16 DrawIndexedPrimitiveCommand start_index (Dip)
  uint32_t count;       // 20 index_count
  int32_t base_vertex;  // 24
  uint32_t win;         // 28 the window's ring offset (Placed), else UINT32_MAX
  uint32_t tmpl_id;     // 32 session intern of (core key id, quest_pipeline_identity, pipeline_memo_signature)
  uint32_t sh_cmd_id;   // 36 per-frame intern of BuildSharedConstantKey's command-only inputs
                        //    (since F2: equal ids = equal shared keys outside the descriptor indices, NOT equal
                        //    textures -- a consumer that needs the textures uses texsig)
  uint32_t texsig;      // 40 per-frame intern of used_texture_mask and the used stages' generations
  uint16_t sh_off;      // 44 NdShSpanOf of the member stream (ShCompact)
  uint16_t sh_span;     // 46
  uint16_t q;           // 48 slot in the window (Placed)
  uint16_t stride;      // 50 vertex_streams[stream].stride (Stream1)
  uint8_t stream;       // 52 the single required stream (Stream1), else 0xFF
  uint8_t id_binding;   // 53 NdAfIdBindingOf (0xFF none)
  uint8_t stencil[6];   // 54 front ref / compare / write, back ref / compare / write (SelectNativeStencilMaskRef)
  uint32_t bits;        // 60 kNdRec1*
};
static_assert(sizeof(NdDrawRec1) == 64 && alignof(NdDrawRec1) == 64);
static_assert(std::is_trivially_copyable_v<NdDrawRec1>);
static_assert(offsetof(NdDrawRec1, start) == 16 && offsetof(NdDrawRec1, win) == 28 &&
              offsetof(NdDrawRec1, tmpl_id) == 32 && offsetof(NdDrawRec1, sh_cmd_id) == 36 &&
              offsetof(NdDrawRec1, texsig) == 40 && offsetof(NdDrawRec1, sh_off) == 44 &&
              offsetof(NdDrawRec1, q) == 48 && offsetof(NdDrawRec1, stride) == 50 &&
              offsetof(NdDrawRec1, stream) == 52 && offsetof(NdDrawRec1, id_binding) == 53 &&
              offsetof(NdDrawRec1, stencil) == 54 && offsetof(NdDrawRec1, bits) == 60);

// The line of a command before any field is known (a non-draw keeps it): zeros, no window, no stream / ID binding.
inline NdDrawRec1 NdRec1Blank() {
  NdDrawRec1 r;
  std::memset(&r, 0, sizeof(r));
  r.win = UINT32_MAX;
  r.stream = 0xFFu;
  r.id_binding = 0xFFu;
  return r;
}

#define ND_REC1_BITS(X)                                                                                      \
  X(Valid)      /* a draw (DIP / DP / DPUp) */                                                               \
  X(Dip)        /* DIP with pipeline_state, shader_state, index buffer and its bytes */                      \
  X(IsoW)       /* worker-time isolation: temporal instance, fire / bulb / phone / tv / light trace, light   \
                   role, water PS (temporal_scene_binding is recorder-time: never here, R3) */               \
  X(Consts)     /* both constant banks present with their full sizes */                                       \
  X(DrawOk)     /* uint16 triangle list, no restart, count > 0, inside its index buffer */                   \
  X(Stream1)    /* exactly one required vertex stream */                                                      \
  X(VbOk)       /* stride != 0, a stream resource, offset inside it */                                       \
  X(VcIndep)    /* NdAfVcOrderIndependent with the latched gta4_native_vertex_cache_order */                 \
  X(VcCvar)     /* that latched cvar */                                                                       \
  X(ShCompact)  /* NdShSpanOf compact: sh_off / sh_span hold the span */                                      \
  X(StencilRep) /* the head proof's stencil test passes: !stencil_enable || SelectNativeStencilMaskRef                            representable (F3 needs no command read for it) */                           \
  X(Fit)        /* stencil values <= 255, stride / sh_off / sh_span <= 65535 */                               \
  X(Placed)     /* the look-ahead's placement (NdAfPlacedOf): win / q valid */                               \
  X(Slot0)      /* placed as slot 0 of the window its successor opened by a link (q = 0, not stamped) */     \
  X(Afx)        /* NdFactsOf family bit 2 (A-full X), from the worker's hand-off */                           \
  X(WLink)      /* the worker's items 1-5 link to the previous draw it saw (NdAfWorkerWrite) */               \
  X(M0)         /* the g_nd_afx_dyn_m0 latch NdFactsOf read (Afx depends on it) */                            \
  X(ShCmdOk)    /* sh_cmd_id valid */                                                                         \
  X(TexOk)      /* texsig valid */                                                                            \
  X(TmplOk)     /* tmpl_id valid */                                                                           \
  X(Seen)       /* the hand-off of NdAfWorkerWrite named this command (Afx / M0 / WLink are real) */          \
  X(Heavy)      /* the heavy fields are filled */                                                             \
  X(Edited)     /* the recorder edited a command input after the fill (nd_fog own_bindings): ShCmdOk off */     X(Moved)      /* NdAfWorkerWrite ran for this command but dyn_m0 moved during it: no facts (no Seen) */ \
  X(Brk)        /* F2: a non-draw the look-ahead stops at (nd_af_runs.inc NdAfIsBreak; never with Valid) */

enum NdRec1BitIndex : uint32_t {
#define ND_REC1_X(name) kNdRec1Bit##name,
  ND_REC1_BITS(ND_REC1_X)
#undef ND_REC1_X
  kNdRec1BitCount
};
enum : uint32_t {
#define ND_REC1_X(name) kNdRec1##name = 1u << kNdRec1Bit##name,
  ND_REC1_BITS(ND_REC1_X)
#undef ND_REC1_X
};
static_assert(kNdRec1BitCount <= 32);
inline constexpr const char* kNdRec1BitNames[kNdRec1BitCount] = {
#define ND_REC1_X(name) #name,
    ND_REC1_BITS(ND_REC1_X)
#undef ND_REC1_X
};

// ---- the field table (compare, per-field bad counts, negative-control flips) -----------------------------
// Value fields first, then one field per bit.
enum NdRec1Field : uint32_t {
  kNdRec1FMkey0, kNdRec1FMkey1, kNdRec1FStart, kNdRec1FCount, kNdRec1FBaseVertex, kNdRec1FWin, kNdRec1FTmpl,
  kNdRec1FShCmd, kNdRec1FTexsig, kNdRec1FShOff, kNdRec1FShSpan, kNdRec1FQ, kNdRec1FStride, kNdRec1FStream,
  kNdRec1FIdBinding, kNdRec1FStencil,
  kNdRec1FBits,  // first bit field: kNdRec1FBits + bit index
  kNdRec1FieldCount = kNdRec1FBits + kNdRec1BitCount
};
static_assert(kNdRec1FieldCount <= 64, "NdRec1: field masks are 64 bits");
inline constexpr const char* kNdRec1ValueNames[kNdRec1FBits] = {
    "mkey0", "mkey1", "start", "count", "base_vertex", "win", "tmpl", "sh_cmd", "texsig", "sh_off", "sh_span",
    "q", "stride", "stream", "id_binding", "stencil"};
inline const char* NdRec1FieldName(uint32_t f) {
  if (f < kNdRec1FBits) return kNdRec1ValueNames[f];
  if (f < kNdRec1FieldCount) return kNdRec1BitNames[f - kNdRec1FBits];
  return "?";
}
inline constexpr uint32_t NdRec1FB(uint32_t bit_index) { return uint32_t(kNdRec1FBits) + bit_index; }  // a bit's field
inline constexpr uint64_t NdRec1FieldBit(uint32_t f) { return 1ull << f; }
inline constexpr uint64_t NdRec1BitField(uint32_t bit_index) { return 1ull << NdRec1FB(bit_index); }

// The fields of `a` and `b` that differ (a mask over NdRec1Field), `ignore` masked out.
inline uint64_t NdRec1Diff(const NdDrawRec1& a, const NdDrawRec1& b, uint64_t ignore = 0) {
  uint64_t d = 0;
  const auto mark = [&](uint32_t f, bool differ) {
    if (differ) d |= NdRec1FieldBit(f);
  };
  mark(kNdRec1FMkey0, a.mkey[0] != b.mkey[0]);
  mark(kNdRec1FMkey1, a.mkey[1] != b.mkey[1]);
  mark(kNdRec1FStart, a.start != b.start);
  mark(kNdRec1FCount, a.count != b.count);
  mark(kNdRec1FBaseVertex, a.base_vertex != b.base_vertex);
  mark(kNdRec1FWin, a.win != b.win);
  mark(kNdRec1FTmpl, a.tmpl_id != b.tmpl_id);
  mark(kNdRec1FShCmd, a.sh_cmd_id != b.sh_cmd_id);
  mark(kNdRec1FTexsig, a.texsig != b.texsig);
  mark(kNdRec1FShOff, a.sh_off != b.sh_off);
  mark(kNdRec1FShSpan, a.sh_span != b.sh_span);
  mark(kNdRec1FQ, a.q != b.q);
  mark(kNdRec1FStride, a.stride != b.stride);
  mark(kNdRec1FStream, a.stream != b.stream);
  mark(kNdRec1FIdBinding, a.id_binding != b.id_binding);
  mark(kNdRec1FStencil, std::memcmp(a.stencil, b.stencil, sizeof(a.stencil)) != 0);
  const uint32_t bits = a.bits ^ b.bits;
  for (uint32_t m = bits; m; m &= m - 1u) d |= NdRec1BitField(uint32_t(std::countr_zero(m)));
  return d & ~ignore;
}
// Adds one to bad[f] for every differing field (bad has kNdRec1FieldCount entries); returns the mask.
inline uint64_t NdRec1Compare(const NdDrawRec1& a, const NdDrawRec1& b, uint64_t ignore, uint64_t* bad) {
  const uint64_t d = NdRec1Diff(a, b, ignore);
  if (bad)
    for (uint64_t m = d; m; m &= m - 1u) ++bad[std::countr_zero(m)];
  return d;
}

// Negative control: flips field `f` of a COPY (every flip changes the field's value).
inline void NdRec1NegFlip(NdDrawRec1& r, uint32_t f) {
  switch (f) {
    case kNdRec1FMkey0: r.mkey[0] ^= 0x8000000000000001ull; break;
    case kNdRec1FMkey1: r.mkey[1] ^= 0x8000000000000001ull; break;
    case kNdRec1FStart: r.start ^= 1u; break;
    case kNdRec1FCount: r.count ^= 1u; break;
    case kNdRec1FBaseVertex: r.base_vertex ^= 1; break;
    case kNdRec1FWin: r.win ^= 0x40u; break;
    case kNdRec1FTmpl: r.tmpl_id ^= 1u; break;
    case kNdRec1FShCmd: r.sh_cmd_id ^= 1u; break;
    case kNdRec1FTexsig: r.texsig ^= 1u; break;
    case kNdRec1FShOff: r.sh_off ^= 4u; break;
    case kNdRec1FShSpan: r.sh_span ^= 4u; break;
    case kNdRec1FQ: r.q ^= 1u; break;
    case kNdRec1FStride: r.stride ^= 4u; break;
    case kNdRec1FStream: r.stream ^= 1u; break;
    case kNdRec1FIdBinding: r.id_binding ^= 1u; break;
    case kNdRec1FStencil: r.stencil[0] ^= 1u; break;
    default:
      if (f >= kNdRec1FBits && f < kNdRec1FieldCount) r.bits ^= 1u << (f - kNdRec1FBits);
      break;
  }
}
// The fields the check recomputes from the command (the others are copied through: M0, WLink -- an implication
// only --, VcCvar, Edited and Moved are metadata). Seen is expected exactly for a draw with its own stamp that
// is not Moved (the stamp is written only at NdAfWorkerWrite's last exit, which publishes), else not checkable
// (na). The negative control rotates over these.
inline constexpr uint32_t kNdRec1NegFields[] = {
    kNdRec1FMkey0, kNdRec1FMkey1, kNdRec1FStart, kNdRec1FCount, kNdRec1FBaseVertex, kNdRec1FWin, kNdRec1FTmpl,
    kNdRec1FShCmd, kNdRec1FTexsig, kNdRec1FShOff, kNdRec1FShSpan, kNdRec1FQ, kNdRec1FStride, kNdRec1FStream,
    kNdRec1FIdBinding, kNdRec1FStencil,
    NdRec1FB(kNdRec1BitValid), NdRec1FB(kNdRec1BitDip), NdRec1FB(kNdRec1BitIsoW),
    NdRec1FB(kNdRec1BitConsts), NdRec1FB(kNdRec1BitDrawOk), NdRec1FB(kNdRec1BitStream1),
    NdRec1FB(kNdRec1BitVbOk), NdRec1FB(kNdRec1BitVcIndep), NdRec1FB(kNdRec1BitShCompact),
    NdRec1FB(kNdRec1BitStencilRep), NdRec1FB(kNdRec1BitFit), NdRec1FB(kNdRec1BitPlaced),
    NdRec1FB(kNdRec1BitSlot0), NdRec1FB(kNdRec1BitAfx), NdRec1FB(kNdRec1BitShCmdOk),
    NdRec1FB(kNdRec1BitTexOk), NdRec1FB(kNdRec1BitTmplOk), NdRec1FB(kNdRec1BitHeavy), NdRec1FB(kNdRec1BitSeen),
    NdRec1FB(kNdRec1BitBrk)};
inline constexpr uint32_t kNdRec1NegFieldCount = uint32_t(std::size(kNdRec1NegFields));
// Fields copied through by the check (never recomputed): not in kNdRec1NegFields.
inline constexpr uint64_t kNdRec1CopiedFields =
    NdRec1BitField(kNdRec1BitM0) | NdRec1BitField(kNdRec1BitWLink) | NdRec1BitField(kNdRec1BitVcCvar) |
    NdRec1BitField(kNdRec1BitEdited) | NdRec1BitField(kNdRec1BitMoved);

// Fit: every value the record narrows fits its field.
inline bool NdRec1Fits(const uint32_t stencil[6], uint32_t stride, uint32_t sh_off, uint32_t sh_span) {
  for (int k = 0; k < 6; ++k)
    if (stencil[k] > 255u) return false;
  return stride <= 65535u && sh_off <= 65535u && sh_span <= 65535u;
}
// id_binding as a byte: NdAfIdBinding's values (< 8) or 0xFF (UINT32_MAX: none / failed).
inline uint8_t NdRec1IdBindingByte(uint32_t id_binding) { return id_binding < 0xFFu ? uint8_t(id_binding) : 0xFFu; }

// ---- hashing -------------------------------------------------------------------------------------------
inline uint64_t NdRec1MixWord(uint64_t h, uint64_t v) {
  uint64_t x = h ^ (v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2));
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  x ^= x >> 31;
  return x;
}
inline uint64_t NdRec1HashWords(const uint64_t* w, uint32_t n) {
  uint64_t h = 0x52EC1D1Aull ^ n;
  for (uint32_t i = 0; i < n; ++i) h = NdRec1MixWord(h, w[i]);
  return h;
}
inline uint64_t NdRec1HashBytes(const void* p, size_t n) {
  const unsigned char* b = static_cast<const unsigned char*>(p);
  uint64_t h = 0x52EC1B7Eull ^ n;
  size_t i = 0;
  for (; i + 8 <= n; i += 8) {
    uint64_t v;
    std::memcpy(&v, b + i, 8);
    h = NdRec1MixWord(h, v);
  }
  if (i < n) {
    uint64_t v = 0;
    std::memcpy(&v, b + i, n - i);
    h = NdRec1MixWord(h, v);
  }
  return h;
}

// ---- per-frame intern of variable-length word keys (sh_cmd, texsig) -----------------------------------------
// Owned by one NdLiteFrame: the worker interns while it assembles the frame, the recorder reads the frame it
// records (the frames swap only while the recorder is idle). Ids 1..n in insertion order; 0 = none: the table
// is full (load 3/4), the key never compares equal. Clear() zeroes only the slots it used.
struct NdRec1WordIntern {
  static constexpr uint32_t kSlots = 16384;  // power of two
  static constexpr uint32_t kMaxEntries = kSlots / 4 * 3;
  struct Entry {
    uint32_t off = 0, len = 0, slot = 0;
    uint64_t hash = 0;
  };
  std::vector<uint64_t> words;
  std::vector<Entry> entries;
  std::vector<uint32_t> slots;  // 1 + entry index, 0 empty (allocated at the first Intern)
  uint64_t overflow = 0;
  uint32_t Intern(const uint64_t* w, uint32_t n) {
    if (slots.empty()) slots.assign(kSlots, 0u);
    const uint64_t h = NdRec1HashWords(w, n);
    uint32_t s = uint32_t(h) & (kSlots - 1u);
    for (uint32_t probe = 0; probe < kSlots; ++probe, s = (s + 1u) & (kSlots - 1u)) {
      const uint32_t at = slots[s];
      if (!at) {
        if (entries.size() >= kMaxEntries) {
          ++overflow;
          return 0;
        }
        Entry e;
        e.off = uint32_t(words.size());
        e.len = n;
        e.slot = s;
        e.hash = h;
        words.insert(words.end(), w, w + n);
        entries.push_back(e);
        slots[s] = uint32_t(entries.size());
        return slots[s];
      }
      const Entry& e = entries[at - 1u];
      if (e.hash == h && e.len == n && std::memcmp(words.data() + e.off, w, size_t(n) * 8u) == 0) return at;
    }
    ++overflow;
    return 0;
  }
  // The key of id (false: no such id).
  bool Get(uint32_t id, const uint64_t*& w, uint32_t& n) const {
    if (!id || id > entries.size()) return false;
    const Entry& e = entries[id - 1u];
    w = words.data() + e.off;
    n = e.len;
    return true;
  }
  // Does id hold exactly this key?
  bool Holds(uint32_t id, const uint64_t* w, uint32_t n) const {
    const uint64_t* k = nullptr;
    uint32_t len = 0;
    return Get(id, k, len) && len == n && (!n || std::memcmp(k, w, size_t(n) * 8u) == 0);
  }
  uint32_t size() const { return uint32_t(entries.size()); }
  void Clear() {
    for (const Entry& e : entries) slots[e.slot] = 0;
    entries.clear();
    words.clear();
    overflow = 0;
  }
  void Reserve(size_t n_entries, size_t n_words) {
    entries.reserve(n_entries);
    words.reserve(n_words);
  }
};

// ---- epoch intern of fixed-size byte keys (the core key, the template) --------------------------------------
// The worker interns (single writer); the recorder's check reads entries 1..published() (acquire): entries
// live in chunks of kChunk that never move; a chunk pointer is stored before the count that covers it is
// published. Ids 1..kMax; past kMax: 0 (none) and overflow counts (atomic: the recorder logs it). The index
// keeps each id's full hash (growing it never re-hashes the keys' bytes).
// A5 F2 step 1 (the tmpl growth fix): one such table serves one EPOCH (NdRec1EpochIntern below); Reset starts
// it over for a new epoch -- only while no frame of its old epoch can still be read (NdRec1EpochDue).
template <size_t N>
struct NdRec1SessionIntern {
  static constexpr uint32_t kChunk = 4096, kChunks = 16, kMax = kChunk * kChunks;
  struct Key {
    unsigned char b[N];
  };
  std::array<std::unique_ptr<Key[]>, kChunks> chunks;
  std::atomic<uint32_t> count{0};
  // worker-only index: open addressing (1 + id - 1 in the low 32 bits, the hash's high 32 bits above), and the
  // full hash of id at hashes[id - 1]
  std::vector<uint64_t> slots, hashes;
  std::atomic<uint64_t> overflow{0};  // worker writes (single writer), recorder reads (relaxed); never reset
  std::atomic<uint32_t> epoch_tag{0};  // the epoch the entries belong to (published by Reset, release)
  void NoteOverflow() { overflow.store(overflow.load(std::memory_order_relaxed) + 1u, std::memory_order_relaxed); }
  uint64_t overflows() const { return overflow.load(std::memory_order_relaxed); }
  const Key& At(uint32_t id) const { return chunks[(id - 1u) / kChunk][(id - 1u) % kChunk]; }
  uint32_t published() const { return count.load(std::memory_order_acquire); }
  uint32_t Epoch() const { return epoch_tag.load(std::memory_order_acquire); }
  // Worker, while no reader uses this table (nd_rec1.inc NdRec1Latch at a swap, the recorder idle): every id
  // is gone, ids restart at 1 for `epoch`. The chunks stay allocated (reused), the index keeps its size.
  void Reset(uint32_t epoch) {
    count.store(0, std::memory_order_relaxed);
    if (!slots.empty()) std::fill(slots.begin(), slots.end(), 0ull);
    hashes.clear();
    epoch_tag.store(epoch, std::memory_order_release);
  }
  // Worker.
  uint32_t Intern(const void* key) {
    const uint64_t h = NdRec1HashBytes(key, N);
    const uint32_t n = count.load(std::memory_order_relaxed);
    if (slots.empty()) slots.assign(8192, 0ull);
    if ((uint64_t(n) + 1u) * 2u > slots.size()) Grow(n);
    const uint64_t mask = slots.size() - 1u;
    for (uint64_t s = h & mask, probe = 0; probe < slots.size(); ++probe, s = (s + 1u) & mask) {
      const uint64_t v = slots[s];
      if (!v) {
        if (n >= kMax) {
          NoteOverflow();
          return 0;
        }
        const uint32_t id = n + 1u;
        if (!chunks[n / kChunk]) chunks[n / kChunk] = std::make_unique<Key[]>(kChunk);
        std::memcpy(chunks[n / kChunk][n % kChunk].b, key, N);
        slots[s] = (h & 0xFFFFFFFF00000000ull) | id;
        hashes.push_back(h);
        count.store(id, std::memory_order_release);
        return id;
      }
      const uint32_t id = uint32_t(v);
      if ((v >> 32) == (h >> 32) && std::memcmp(At(id).b, key, N) == 0) return id;
    }
    NoteOverflow();
    return 0;
  }
  // Recorder (or worker): does id hold exactly this key?
  bool Holds(uint32_t id, const void* key) const {
    return id && id <= published() && std::memcmp(At(id).b, key, N) == 0;
  }

 private:
  void Grow(uint32_t n) {
    std::vector<uint64_t> next(slots.size() * 2u, 0ull);
    const uint64_t mask = next.size() - 1u;
    for (uint32_t id = 1; id <= n; ++id) {
      const uint64_t h = hashes[id - 1u];
      uint64_t s = h & mask;
      while (next[s]) s = (s + 1u) & mask;
      next[s] = (h & 0xFFFFFFFF00000000ull) | id;
    }
    slots.swap(next);
  }
};
// The template key: the core key's session id and the two pipeline words draw_pipeline_cache_ verifies
// (quest_pipeline_identity, pipeline_memo_signature).
struct NdRec1TmplKey {
  uint32_t core_id = 0;
  uint32_t pad = 0;
  uint64_t identity = 0;
  uint64_t memo_signature = 0;
};
static_assert(sizeof(NdRec1TmplKey) == 24 && std::has_unique_object_representations_v<NdRec1TmplKey>);

// ---- epochs (A5 F2: the template / core interns never overflow in a multi-hour session) -----------
// F1 on the headset: both interns grew by ~290 ids per 10 s (the core key holds the fixed state byte for byte:
// viewport, scissor, clip planes, depth bias move with the camera), so the 65536 cap would overflow after ~35 min.
// A key without those bytes would no longer mean "equal NdFactsOf target + core", so the ids get epochs instead:
// two tables per key kind (epoch & 1); every id is valid only together with its frame's epoch
// (NdLiteFrame::rec1_epoch); consumers compare ids within one frame, a cross-frame memo keys on (epoch, id).
// At a swap (the recorder idle) the worker starts epoch e + 1 -- Reset of the other table -- once epoch e holds
// kNdRec1EpochFlipAt keys, but only when the recorder's frame (the only other frame object) is of epoch e or has no
// records: the reset table never belongs to a frame the recorder may still read. Memory: two tables of at most
// flip_at + a frame's new keys each (chunks reused), instead of one growing to kMax.
inline constexpr uint32_t kNdRec1EpochFlipAt = 8192;
template <size_t N>
struct NdRec1EpochIntern {
  NdRec1SessionIntern<N> buf[2];
  NdRec1EpochIntern() {
    buf[0].epoch_tag.store(0, std::memory_order_relaxed);
    buf[1].epoch_tag.store(1, std::memory_order_relaxed);  // (epochs start at 1: buf[1])
  }
  NdRec1SessionIntern<N>& Of(uint32_t epoch) { return buf[epoch & 1u]; }
  const NdRec1SessionIntern<N>& Of(uint32_t epoch) const { return buf[epoch & 1u]; }
  uint64_t overflows() const { return buf[0].overflows() + buf[1].overflows(); }
};
// The worker's epoch (single writer; the recorder reads it for the log only).
struct NdRec1EpochCtl {
  std::atomic<uint32_t> epoch{1};
  std::atomic<uint64_t> flips{0}, deferred{0};
};
// Due at a new assembly's latch: epoch `epoch` holds `size` keys (the larger of its tables); the recorder's frame
// carries records (`other_rec`) of epoch `other_epoch`. Deferred (false although size >= flip_at) only right after
// a restore swap kept an older frame; the next latch flips.
inline bool NdRec1EpochDue(uint32_t epoch, uint32_t size, uint32_t flip_at, bool other_rec, uint32_t other_epoch) {
  return size >= flip_at && (!other_rec || other_epoch == epoch);
}
// A new assembly's epoch (worker, nd_rec1.inc NdRec1Latch; the recorder idle): flips to epoch + 1 -- Reset of both
// kinds' other tables -- when NdRec1EpochDue says so; counts flips / deferrals (single writer).
template <typename CoreIntern, typename TmplIntern>
uint32_t NdRec1EpochLatch(NdRec1EpochCtl& ep, CoreIntern& core, TmplIntern& tmpl, uint32_t flip_at, bool other_rec,
                          uint32_t other_epoch) {
  const auto bump = [](std::atomic<uint64_t>& c) {
    c.store(c.load(std::memory_order_relaxed) + 1u, std::memory_order_relaxed);
  };
  uint32_t epoch = ep.epoch.load(std::memory_order_relaxed);
  const uint32_t size = std::max(core.Of(epoch).published(), tmpl.Of(epoch).published());
  if (size < flip_at) [[likely]] return epoch;
  if (!NdRec1EpochDue(epoch, size, flip_at, other_rec, other_epoch)) {
    bump(ep.deferred);
    return epoch;
  }
  ++epoch;
  core.Of(epoch).Reset(epoch);
  tmpl.Of(epoch).Reset(epoch);
  ep.epoch.store(epoch, std::memory_order_relaxed);
  bump(ep.flips);
  return epoch;
}
// The worker's role-1 memo id (NdAfLiteMemo::id) belongs to the epoch it was interned in: a frame of another epoch
// (a flip, or a restore swap back to an older frame) starts it over.
template <typename Memo>
void NdRec1MemoEpoch(Memo& memo, uint32_t& memo_epoch, uint32_t epoch) {
  if (memo_epoch != epoch) {
    memo.id = 0;
    memo_epoch = epoch;
  }
}

// ---- placement (the look-ahead's rule, nd_af_runs.inc NdAfRunsBeforeDraw) ------------------------------------
// The stamp fields of one command: nd_cmd.window_offset / record_k / eye_serial and worker_vertex_constants_offset
// / worker_ring_serial. The worker writes all of them (NdAfWorkerWrite, WriteWorkerRingConstants, the lean
// expansion) before retain_assembled; the recorder never does.
struct NdRec1Stamp {
  uint32_t window_offset = UINT32_MAX;
  uint32_t record_k = 0;
  uint32_t eye_serial = 0;
  uint32_t wvco = 0;  // worker_vertex_constants_offset
  uint32_t ring_serial = 0;
};
template <typename Command>
NdRec1Stamp NdRec1StampOf(const Command& c) {
  NdRec1Stamp s;
  s.window_offset = c.nd_cmd.window_offset;
  s.record_k = c.nd_cmd.record_k;
  s.eye_serial = c.nd_cmd.eye_serial;
  s.wvco = c.worker_vertex_constants_offset;
  s.ring_serial = c.worker_ring_serial;
  return s;
}
// plan S2b': a G native's window stamp as NdAfPlacedOf reads it (quest/ndp/ndp_g.h
// NdpStamped: the writer refuses a native whose ring serial is not the worker's at the write, so its ring serial is its
// eye serial; vs_off is its worker ring offset). Unstamped (af_window UINT32_MAX) reads as not stamped.
inline NdRec1Stamp NdRec1StampOfNative(uint32_t af_window, uint32_t af_q, uint32_t vs_off, uint32_t ring_serial) {
  NdRec1Stamp s;
  s.window_offset = af_window;
  s.record_k = af_q;
  s.eye_serial = ring_serial;
  s.wvco = vs_off;
  s.ring_serial = ring_serial;
  return s;
}
inline bool NdRec1Stamped(const NdRec1Stamp& x) {
  return x.window_offset != UINT32_MAX && x.wvco && x.eye_serial == x.ring_serial && x.eye_serial;
}
// The first draw after an unstamped draw `p` is `n`: p is slot 0 of n's window exactly when this holds.
inline bool NdRec1Slot0By(const NdRec1Stamp& p, const NdRec1Stamp& n) {
  return !NdRec1Stamped(p) && NdRec1Stamped(n) && n.record_k == 1 && p.wvco && p.ring_serial == n.ring_serial;
}
enum NdAfPlaced : int { kNdAfPlacedNone = 0, kNdAfPlacedStamped = 1, kNdAfPlacedSlot0 = 2 };
// The placement of draw i of a frame of `size` commands: stamp(k) gives command k's stamp, is_draw(k) whether
// command k is a draw (NdAfIsDraw). Stamped: its own window / slot; else slot 0 of the window the first draw
// after it opened by a link (record_k 1, same ring frame, i holds worker constants); else none.
template <typename StampAt, typename IsDrawAt>
int NdAfPlacedOf(size_t size, size_t i, StampAt&& stamp, IsDrawAt&& is_draw, uint32_t& window, uint32_t& q) {
  const NdRec1Stamp c = stamp(i);
  if (NdRec1Stamped(c)) {
    window = c.window_offset;
    q = c.record_k;
    return kNdAfPlacedStamped;
  }
  for (size_t k = i + 1; k < size; ++k) {
    if (!is_draw(k)) continue;
    const NdRec1Stamp n = stamp(k);
    if (!NdRec1Stamped(n) || n.record_k != 1 || !c.wvco || c.ring_serial != n.ring_serial) return kNdAfPlacedNone;
    window = n.window_offset;
    q = 0;
    return kNdAfPlacedSlot0;
  }
  return kNdAfPlacedNone;
}

// ---- the check's rules (nd_rec1.inc NdRec1Expect; pure parts, host-tested) ---------------------------------------
// Seen: the own stamp is written only at NdAfWorkerWrite's last exit, which publishes the hand-off; so a draw placed
// by its own stamp has Seen unless the hand-off was suppressed (Moved). Any other draw: not checkable (na, Seen
// copied from the record).
inline void NdRec1ExpectSeen(int placed, uint32_t rec_bits, uint32_t& e_bits, uint64_t& na) {
  if (placed == kNdAfPlacedStamped && !(rec_bits & kNdRec1Moved)) {
    e_bits |= kNdRec1Seen;
  } else {
    na |= NdRec1BitField(kNdRec1BitSeen);
    e_bits |= rec_bits & kNdRec1Seen;
  }
}
// An id field and its Ok bit: the record's id must name exactly the key rebuilt from the command (`holds`). Ok
// bit set: expected only when it holds (a 0 -> 1 flip over an id 0 shows on the bit). Ok bit clear with id 0: not
// checkable only when the frame's intern overflowed (`none_ok`); otherwise (a missing id, or an id without its
// bit) both the bit and the id are bad, so the negative control's flip of either field is caught on that field.
// Returns true when not checkable (na gets both fields).
inline bool NdRec1VerifyId(uint32_t rec_bits, uint32_t rec_id, uint32_t ok_bit, bool holds, bool none_ok,
                           uint32_t field, uint32_t& e_bits, uint32_t& out_id, uint64_t& na) {
  if (rec_bits & ok_bit) {
    if (holds) e_bits |= ok_bit;
    out_id = holds ? rec_id : rec_id ^ 0x80000000u;
    return false;
  }
  if (rec_id == 0 && none_ok) {
    na |= NdRec1FieldBit(field) | NdRec1BitField(uint32_t(std::countr_zero(ok_bit)));
    out_id = 0;
    return true;
  }
  e_bits |= ok_bit;
  out_id = rec_id ^ 0x80000000u;
  return false;
}

// ---- F2: the facts line (gta4_quest_m46 bit 2; NdLiteFrame::facts1, parallel to recs1) ------------------------
// The worker-time NdDrawFacts fields the A-full look-ahead and feed read (nd_masks.inc NdRunLinkFail with
// kNdKeyAfullX, nd_af_block.inc's run state), as NdAfWorkerWrite computed them (NdFactsOf(command, false) + the
// run-key hashes: the same values the recorder's lite NdAfRecorderFacts takes), plus rest_id: the per-frame
// intern (NdLiteFrame::rec1_sh, the sh_cmd words) of the shared key's command-only inputs of an A-full X draw.
// Not here (recorder-time, R3): descriptor page / copy / epochs, temporal_scene_binding, temporal_composite_mode,
// split_postfx_applied (NdF2Rt, read where the facts are used) and the shared rest itself (a recorder memo).
// vs_cr / ps_cr: vs_changed & vs_read, ps_changed & ps_read -- the link reads only these products.
// Not carried (no F2 consumer reads them): start, base_vertex, texset (0 in lite), vs/ps hashes, the dirty masks,
// ps_dynamic (afx_refuse carries its effect).
enum : uint16_t {
  kNdF2Line = 1u << 0,      // filled from a hand-off (Seen, not Moved)
  kNdF2Hashed = 1u << 1,    // target / core / ref computed (lite worker: always)
  kNdF2IsoW = 1u << 2,      // worker-time part of NdFactsIsolatedOf: temporal_instance / fire / bulb / phone / tv
  kNdF2RestOk = 1u << 3,    // rest_id valid
  kNdF2Ok = 1u << 4,        // NdDrawFacts::ok
  kNdF2Indexed = 1u << 5,
  kNdF2HostList = 1u << 6,
  kNdF2Restart = 1u << 7,
  kNdF2Index32 = 1u << 8,
  kNdF2ShapeFlags = kNdF2Indexed | kNdF2HostList | kNdF2Restart | kNdF2Index32,
};
struct alignas(64) NdRec1Facts {
  uint64_t target;      //  0
  uint64_t core;        //  8
  uint64_t vs_cr;       // 16 vs_changed & vs_read
  uint64_t ps_cr;       // 24 ps_changed & ps_read
  uint64_t v_ps;        // 32
  uint32_t prim;        // 40
  uint32_t count;       // 44
  uint32_t rest_id;     // 48 (kNdF2RestOk)
  uint16_t ref;         // 52 front | back << 8 stencil references
  uint16_t flags;       // 54 kNdF2*
  uint8_t regs, family, refuse, afx_refuse, mask_flags, l_ps, l_sh, pad;  // 56..63
};
static_assert(sizeof(NdRec1Facts) == 64 && alignof(NdRec1Facts) == 64 && std::is_trivially_copyable_v<NdRec1Facts>);
static_assert(offsetof(NdRec1Facts, rest_id) == 48 && offsetof(NdRec1Facts, flags) == 54 &&
              offsetof(NdRec1Facts, regs) == 56 && offsetof(NdRec1Facts, pad) == 63);
inline NdRec1Facts NdRec1FactsBlank() {
  NdRec1Facts x;
  std::memset(&x, 0, sizeof(x));
  return x;
}
// The worker's facts `f` (an NdDrawFacts) as a line. iso_w: the worker-time isolation; hashed: target / core /
// ref were computed.
template <typename Facts>
NdRec1Facts NdRec1FactsFrom(const Facts& f, bool iso_w, bool hashed) {
  NdRec1Facts x = NdRec1FactsBlank();
  x.target = f.target;
  x.core = f.core;
  x.vs_cr = f.vs_changed & f.vs_read;
  x.ps_cr = f.ps_changed & f.ps_read;
  x.v_ps = f.v_ps;
  x.prim = f.prim;
  x.count = f.count;
  x.ref = uint16_t(f.ref);
  x.regs = f.regs;
  x.family = f.family;
  x.refuse = f.refuse;
  x.afx_refuse = f.afx_refuse;
  x.mask_flags = f.mask_flags;
  x.l_ps = f.l_ps;
  x.l_sh = f.l_sh;
  x.flags = uint16_t(kNdF2Line | (hashed ? kNdF2Hashed : 0u) | (iso_w ? kNdF2IsoW : 0u) | (f.ok ? kNdF2Ok : 0u) |
                     (f.indexed ? kNdF2Indexed : 0u) | (f.host_list ? kNdF2HostList : 0u) |
                     (f.restart ? kNdF2Restart : 0u) | (f.index32 ? kNdF2Index32 : 0u));
  return x;
}

// ---- the worker's hand-off: NdAfWorkerWrite -> retain_assembled of the same command -----------------------------
// Cleared at NdAfWorkerWrite's entry (B2: an early exit never leaves an older command's facts), published at the
// exits that know the facts, consumed (cleared) by retain_assembled. Matched by the command's address, its
// pipeline-state snapshot and the worker ring serial (commands are pooled and recycled in place).
struct NdRec1Handoff {
  const void* cmd = nullptr;
  const void* state = nullptr;
  uint32_t serial = 0;
  bool afx = false, link = false, m0 = false;
  bool moved = false;      // dyn_m0 moved during the call: no facts (the record gets Moved, not Seen)
  bool core_memo = false;  // the worker's role-1 core memo holds this command's NdAfCoreKey (lite hashes ran)
  bool core_hit = false;   // ... and it was a memo hit: the previous role-1 key (the previous draw's) is equal
  uint64_t vs_hash = 0, ps_hash = 0;
  uint32_t prim = 0;
  bool facts_ok = false;  // F2 (g_nd_rec2_wk_on): `facts` holds this command's facts line
  NdRec1Facts facts{};
};
inline NdRec1Handoff g_nd_rec1_af;
inline bool g_nd_rec1_wk_on = false;  // the worker's assembly frame writes records (set at every swap)
inline bool g_nd_rec2_wk_on = false;  // ... and the facts line (gta4_quest_m46 bit 2)

// The core key's session id of a heavy record (nd_rec1.inc NdRec1WorkerWrite; only placed draws ask). `memo` = the
// worker's role-1 NdAfLiteMemo: it holds the key of the last NdAfLiteHashes(role 1) call, whose id is interned at
// most once per entry (Put clears memo.id). from_memo: the memo holds exactly this draw's key; else rebuild()
// builds and interns it. A stamped draw: from_memo = its own lite hashes ran (the call just before its retain). A
// slot-0 draw, one draw late: NdRec1Slot0FromMemo -- its own hashes ran and its successor's (the next role-1 call:
// draws only) was a hit, which leaves the memo's key, so the memo still holds the slot-0 draw's key.
template <typename Memo, typename Intern, typename Rebuild>
uint32_t NdRec1CoreId(Memo& memo, Intern& core, bool from_memo, Rebuild&& rebuild) {
  if (from_memo && memo.valid) {
    if (!memo.id) memo.id = core.Intern(memo.key.data());
    return memo.id;
  }
  return rebuild();
}
inline bool NdRec1Slot0FromMemo(bool prev_hashes, bool cur_hashes, bool cur_hit) {
  return prev_hashes && cur_hashes && cur_hit;
}

// ---- cmd_touch (recorder; gta4_quest_m46 bit 1, latched per frame): every A-full site that reads a
// NativeCommand today. F2 / F3 must bring their sites to 0 (design 0 R1). Count only.
// F2 (bit 2): on an F2 frame the F2 sites -- pred_facts, pred_place, the type half of pred_class, feed_facts --
// count only the old path's reads (an F2 fallback); pred_prefetch counts the 2 prefetches the look-ahead keeps per
// step (none with bit 4); f2_rt counts the recorder-time words every A-full X F2 fact reads from its command (R3:
// descriptor page / copy / epochs, temporal fields; until PFT writes them into a dense array; F2 is NOT
// cmd_touch-free), f2_miss the shared-rest memo's misses (NdSharedRest of the command), f2_bytes the O-R frames'
// bytes rest of a served fact (NdSharedRest with the bytes, as the old path took them with the facts).
enum NdTouchSite : uint32_t {
  kNdTouchPredFacts, kNdTouchPredClass, kNdTouchPredPlace, kNdTouchPredPrefetch, kNdTouchPredLsh,
  kNdTouchWalkType, kNdTouchProve, kNdTouchLsh, kNdTouchIssue, kNdTouchSkipType, kNdTouchAccept, kNdTouchFeed,
  kNdTouchNotes, kNdTouchPft, kNdTouchFeedFacts, kNdTouchF2Rt, kNdTouchF2Miss, kNdTouchF2Bytes, kNdTouchCount
};
inline constexpr const char* kNdTouchNames[kNdTouchCount] = {
    "pred_facts", "pred_class", "pred_place", "pred_prefetch", "pred_lsh", "walk_type", "prove",
    "lsh", "issue", "skip_type", "accept", "feed", "notes", "pft", "feed_facts", "f2_rt", "f2_miss", "f2_bytes"};
inline bool g_nd_cmd_touch_on = false;
inline uint64_t g_nd_cmd_touch[kNdTouchCount] = {};
#define ND_CMD_TOUCH(site)                                \
  do {                                                    \
    if (g_nd_cmd_touch_on) [[unlikely]]                   \
      ++g_nd_cmd_touch[site];                             \
  } while (0)
#define ND_CMD_TOUCH_N(site, n)                           \
  do {                                                    \
    if (g_nd_cmd_touch_on) [[unlikely]]                   \
      g_nd_cmd_touch[site] += (n);                        \
  } while (0)

// ---- F2: the look-ahead / feed facts from the records (recorder; gta4_quest_m46 bit 2, nd_rec1.inc NdF2Fact) ------
// One F2 fact = the facts line (worker) + the recorder-time words of its command (NdF2Rt) + the shared rest and
// the L_sh LOD bias bits from a per-frame memo keyed by the exact inputs (NdF2RestKey: the line's rest_id, the
// recorder-time words, the target / frame context id). Exact by construction: equal key -> equal
// BuildSharedConstantKey(observe) outside the descriptor indices and LOD bits (the rest) and equal LOD bits; the
// oracle (gta4_quest_m46_f2_check) computes every F2 fact of its frames the old way too and compares per field.
inline constexpr uint32_t kNdF2LodStages = 32;  // >= kShaderTextureCount / kTextureStageCount (static_assert, glue)

// The recorder-time inputs of the facts and of the shared key, read from the command where the facts are used (R3:
// never in a record; one counted site, f2_rt).
struct NdF2Rt {
  uint32_t page = UINT32_MAX, copy = 0;
  uint64_t image_epoch = 0, sampler_epoch = 0, cached_epoch = 0;
  uint8_t composite = 0, split = 0, tsb = 0;  // temporal_composite_mode, split_postfx_applied, temporal_scene_binding
};
template <typename Command>
NdF2Rt NdF2RtOf(const Command& c) {
  NdF2Rt rt;
  rt.page = c.descriptor_page;
  rt.copy = c.descriptor_copy;
  rt.image_epoch = c.image_descriptor_epoch;
  rt.sampler_epoch = c.sampler_descriptor_epoch;
  rt.cached_epoch = c.cached_descriptor_epoch;
  rt.composite = uint8_t(c.temporal_composite_mode);
  rt.split = c.split_postfx_applied ? 1u : 0u;
  rt.tsb = c.temporal_scene_binding ? 1u : 0u;
  return rt;
}

// What an F2 fact supplies (header-visible: graphics_system.h forward-declares it): the line, the recorder's items
// (isolated incl. the target's temporal shader, page), the shared rest and the LOD bias bits (the facts cache's
// lod / lod_ok / lod_compact).
struct NdF2Result {
  NdRec1Facts line{};
  bool isolated = false;
  bool lod_ok = false;
  uint32_t lod_compact = 0;
  uint64_t page = 0;
  uint64_t shared_rest = 0;
  std::array<uint32_t, kNdF2LodStages> lod{};
};
// The record path's result before the rest: isolated = the worker's part || temporal_scene_binding || the target's
// temporal shader (nd_masks.inc NdFactsIsolatedOf + NdAfRunsBeforeDraw / the feed), page = descriptor_page << 32 |
// descriptor_copy (NdFactsOf).
inline void NdF2ResultInit(NdF2Result& out, const NdRec1Facts& line, const NdF2Rt& rt, bool temporal_shader) {
  out.line = line;
  out.isolated = (line.flags & kNdF2IsoW) || rt.tsb || temporal_shader;
  out.page = uint64_t(rt.page) << 32 | rt.copy;
  out.shared_rest = 0;
  out.lod_ok = false;
  out.lod_compact = 0;
  out.lod.fill(0u);
}
// The old path's facts (the oracle's reference) as a result: `f` with isolated / page / shared_rest final.
template <typename Facts>
NdF2Result NdF2ResultFrom(const Facts& f, bool lod_ok, uint32_t lod_compact, const uint32_t* lod, uint32_t lod_n) {
  NdF2Result r;
  r.line = NdRec1FactsFrom(f, false, true);
  r.isolated = f.isolated;
  r.page = f.page;
  r.shared_rest = f.shared_rest;
  r.lod_ok = lod_ok;
  r.lod_compact = lod_compact;
  for (uint32_t k = 0; k < lod_n && k < kNdF2LodStages; ++k) r.lod[k] = lod[k];
  return r;
}
// The facts the look-ahead / feed keep (an NdDrawFacts): every field NdRunLinkFail(kNdKeyAfullX) and the feed read
// equals the old path's (vs_read = ps_read = ~0 with vs_changed / ps_changed = the products: the link's
// `changed & read & mask` tests see the same value); the fields not carried stay default (see NdRec1Facts).
template <typename Facts>
void NdF2FactsTo(const NdF2Result& r, Facts& f) {
  f = Facts{};
  const NdRec1Facts& x = r.line;
  f.ok = (x.flags & kNdF2Ok) != 0;
  f.indexed = (x.flags & kNdF2Indexed) != 0;
  f.host_list = (x.flags & kNdF2HostList) != 0;
  f.restart = (x.flags & kNdF2Restart) != 0;
  f.index32 = (x.flags & kNdF2Index32) != 0;
  f.prim = x.prim;
  f.count = x.count;
  f.target = x.target;
  f.core = x.core;
  f.ref = x.ref;
  f.vs_read = ~0ull;
  f.ps_read = ~0ull;
  f.vs_changed = x.vs_cr;
  f.ps_changed = x.ps_cr;
  f.mask_flags = x.mask_flags;
  f.family = x.family;
  f.refuse = x.refuse;
  f.v_ps = x.v_ps;
  f.l_ps = x.l_ps;
  f.l_sh = x.l_sh;
  f.regs = x.regs;
  f.afx_refuse = x.afx_refuse;
  f.isolated = r.isolated;
  f.page = r.page;
  f.shared_rest = r.shared_rest;
}

// The oracle's fields (one bad counter each; the negative control flips each).
#define ND_F2_FIELDS(X)                                                                                   \
  X(ok) X(target) X(core) X(vs_cr) X(ps_cr) X(v_ps) X(prim) X(count) X(ref) X(regs) X(family) X(refuse) \
  X(afx_refuse) X(mask_flags) X(l_ps) X(l_sh) X(shape) X(isolated) X(page) X(rest) X(lod_ok)              \
  X(lod_compact) X(lod)
enum NdF2Field : uint32_t {
#define ND_F2_X(name) kNdF2F_##name,
  ND_F2_FIELDS(ND_F2_X)
#undef ND_F2_X
  kNdF2FieldCount
};
inline constexpr const char* kNdF2FieldNames[kNdF2FieldCount] = {
#define ND_F2_X(name) #name,
    ND_F2_FIELDS(ND_F2_X)
#undef ND_F2_X
};
static_assert(kNdF2FieldCount <= 32);
inline uint32_t NdF2Diff(const NdF2Result& a, const NdF2Result& b) {
  const NdRec1Facts& x = a.line;
  const NdRec1Facts& y = b.line;
  uint32_t d = 0;
  const auto mark = [&](uint32_t f, bool differ) {
    if (differ) d |= 1u << f;
  };
  mark(kNdF2F_ok, (x.flags & kNdF2Ok) != (y.flags & kNdF2Ok));
  mark(kNdF2F_target, x.target != y.target);
  mark(kNdF2F_core, x.core != y.core);
  mark(kNdF2F_vs_cr, x.vs_cr != y.vs_cr);
  mark(kNdF2F_ps_cr, x.ps_cr != y.ps_cr);
  mark(kNdF2F_v_ps, x.v_ps != y.v_ps);
  mark(kNdF2F_prim, x.prim != y.prim);
  mark(kNdF2F_count, x.count != y.count);
  mark(kNdF2F_ref, x.ref != y.ref);
  mark(kNdF2F_regs, x.regs != y.regs);
  mark(kNdF2F_family, x.family != y.family);
  mark(kNdF2F_refuse, x.refuse != y.refuse);
  mark(kNdF2F_afx_refuse, x.afx_refuse != y.afx_refuse);
  mark(kNdF2F_mask_flags, x.mask_flags != y.mask_flags);
  mark(kNdF2F_l_ps, x.l_ps != y.l_ps);
  mark(kNdF2F_l_sh, x.l_sh != y.l_sh);
  mark(kNdF2F_shape, (x.flags & kNdF2ShapeFlags) != (y.flags & kNdF2ShapeFlags));
  mark(kNdF2F_isolated, a.isolated != b.isolated);
  mark(kNdF2F_page, a.page != b.page);
  mark(kNdF2F_rest, a.shared_rest != b.shared_rest);
  mark(kNdF2F_lod_ok, a.lod_ok != b.lod_ok);
  mark(kNdF2F_lod_compact, a.lod_compact != b.lod_compact);
  mark(kNdF2F_lod, a.lod != b.lod);
  return d;
}
// The fields the oracle compares against the old path's fact `old`: all, but isolated and page only for an A-full X
// fact. A fact that is not A-full X never has them read (NdRunLinkFail(kNdKeyAfullX) returns kNdLinkFamily before
// isolated / page, the feed reads neither), so NdF2Fact skips its recorder-time read there (page 0, isolated =
// the worker's part || the target's temporal shader).
inline uint32_t NdF2CmpMask(const NdF2Result& old) {
  return (old.line.family & 4u) ? ~0u : ~((1u << kNdF2F_isolated) | (1u << kNdF2F_page));
}
// Adds one to bad[f] for every differing field inside `mask` (bad has kNdF2FieldCount entries); returns the mask
// of the differing fields inside `mask`.
inline uint32_t NdF2Compare(const NdF2Result& a, const NdF2Result& b, uint64_t* bad, uint32_t mask = ~0u) {
  const uint32_t d = NdF2Diff(a, b) & mask;
  if (bad)
    for (uint32_t m = d; m; m &= m - 1u) ++bad[std::countr_zero(m)];
  return d;
}
// Negative control: field f of a COPY changes (every flip changes that field's value and no other).
inline void NdF2NegFlip(NdF2Result& r, uint32_t f) {
  NdRec1Facts& x = r.line;
  switch (f) {
    case kNdF2F_ok: x.flags ^= kNdF2Ok; break;
    case kNdF2F_target: x.target ^= 1u; break;
    case kNdF2F_core: x.core ^= 0x8000000000000000ull; break;
    case kNdF2F_vs_cr: x.vs_cr ^= 2u; break;
    case kNdF2F_ps_cr: x.ps_cr ^= 4u; break;
    case kNdF2F_v_ps: x.v_ps ^= 8u; break;
    case kNdF2F_prim: x.prim ^= 1u; break;
    case kNdF2F_count: x.count ^= 3u; break;
    case kNdF2F_ref: x.ref ^= 0x100u; break;
    case kNdF2F_regs: x.regs ^= 1u; break;
    case kNdF2F_family: x.family ^= 4u; break;
    case kNdF2F_refuse: x.refuse ^= 1u; break;
    case kNdF2F_afx_refuse: x.afx_refuse ^= 1u; break;
    case kNdF2F_mask_flags: x.mask_flags ^= 1u; break;
    case kNdF2F_l_ps: x.l_ps ^= 1u; break;
    case kNdF2F_l_sh: x.l_sh ^= 1u; break;
    case kNdF2F_shape: x.flags ^= kNdF2Restart; break;
    case kNdF2F_isolated: r.isolated = !r.isolated; break;
    case kNdF2F_page: r.page ^= 1ull << 32; break;
    case kNdF2F_rest: r.shared_rest ^= 2u; break;
    case kNdF2F_lod_ok: r.lod_ok = !r.lod_ok; break;
    case kNdF2F_lod_compact: r.lod_compact ^= 1u; break;
    case kNdF2F_lod: r.lod[kNdF2LodStages - 1] ^= 0x3F800000u; break;
    default: break;
  }
}

// The target / frame context of BuildSharedConstantKey(observe) (nd_rec1.inc NdF2CtxOf fills the words: the
// target's extents / samples / colour mask / jitter / reflection, the compact-key mode, the sampled-stage,
// LOD-bias, composite-filter and bloom-off cvars, the temporal extents, the modern / tone-LUT / cloud state, the
// descriptor backend). Compared exactly; a frame holds at most kNdF2MaxCtx (ids 1..).
struct NdF2Ctx {
  std::array<uint64_t, 12> w{};
  bool operator==(const NdF2Ctx&) const = default;
};
inline constexpr uint32_t kNdF2MaxCtx = 16;
// The memo key: the exact inputs (no padding bytes; compared byte for byte).
struct NdF2RestKey {
  uint32_t rest_id = 0, ctx_id = 0, page = 0, copy = 0;
  uint64_t image_epoch = 0, sampler_epoch = 0, cached_epoch = 0;
  uint32_t misc = 0, pad = 0;  // composite | split << 8 | tsb << 16
};
static_assert(sizeof(NdF2RestKey) == 48 && std::has_unique_object_representations_v<NdF2RestKey>);
inline NdF2RestKey NdF2RestKeyOf(uint32_t rest_id, uint32_t ctx_id, const NdF2Rt& rt) {
  NdF2RestKey k;
  k.rest_id = rest_id;
  k.ctx_id = ctx_id;
  k.page = rt.page;
  k.copy = rt.copy;
  k.image_epoch = rt.image_epoch;
  k.sampler_epoch = rt.sampler_epoch;
  k.cached_epoch = rt.cached_epoch;
  k.misc = uint32_t(rt.composite) | uint32_t(rt.split) << 8 | uint32_t(rt.tsb) << 16;
  return k;
}
// Per-frame memo (recorder): open addressing over the full key; Clear zeroes only the slots it used. Full (load
// 3/4): Put refuses (the caller uses its value without keeping it).
struct NdF2RestMemo {
  static constexpr uint32_t kSlots = 8192, kMax = kSlots / 4 * 3;
  struct Val {
    uint64_t rest = 0;
    std::array<uint32_t, kNdF2LodStages> lod{};
  };
  std::vector<NdF2RestKey> keys;
  std::vector<Val> vals;
  std::vector<uint32_t> slot_of;  // per entry: its slot
  std::vector<uint32_t> slots;    // 1 + entry, 0 empty (allocated at the first Put)
  static uint32_t SlotOf(const NdF2RestKey& k) { return uint32_t(NdRec1HashBytes(&k, sizeof(k))) & (kSlots - 1u); }
  const Val* Find(const NdF2RestKey& k) const {
    if (slots.empty()) return nullptr;
    for (uint32_t s = SlotOf(k), probe = 0; probe < kSlots; ++probe, s = (s + 1u) & (kSlots - 1u)) {
      const uint32_t at = slots[s];
      if (!at) return nullptr;
      if (std::memcmp(&keys[at - 1u], &k, sizeof(k)) == 0) return &vals[at - 1u];
    }
    return nullptr;
  }
  bool Put(const NdF2RestKey& k, const Val& v) {
    if (slots.empty()) {
      slots.assign(kSlots, 0u);
      keys.reserve(kMax);
      vals.reserve(kMax);
      slot_of.reserve(kMax);
    }
    if (keys.size() >= kMax) return false;
    for (uint32_t s = SlotOf(k), probe = 0; probe < kSlots; ++probe, s = (s + 1u) & (kSlots - 1u)) {
      const uint32_t at = slots[s];
      if (!at) {
        keys.push_back(k);
        vals.push_back(v);
        slot_of.push_back(s);
        slots[s] = uint32_t(keys.size());
        return true;
      }
      if (std::memcmp(&keys[at - 1u], &k, sizeof(k)) == 0) {
        vals[at - 1u] = v;  // (never: a Put follows a missed Find)
        return true;
      }
    }
    return false;
  }
  uint32_t size() const { return uint32_t(keys.size()); }
  void Clear() {
    for (const uint32_t s : slot_of) slots[s] = 0;
    keys.clear();
    vals.clear();
    slot_of.clear();
  }
};

// F2 per-site fallbacks (the old path computes the fact; its F2 touch site counts the read).
enum NdF2Site : uint32_t { kNdF2SitePred, kNdF2SiteFeed, kNdF2SiteCount };
enum NdF2Fb : uint32_t {
  kNdF2FbIndex,   // no record for the index
  kNdF2FbUnseen,  // no hand-off (not Seen: Moved, the worker hook did not run) or no facts line
  kNdF2FbM0,      // the line's dyn_m0 stamp differs from the recorder's latch
  kNdF2FbHash,    // the worker took no run-key hashes (non-lite lean configurations)
  kNdF2FbRest,    // an A-full X draw without a rest id (no shader state, intern full, recorder-edited)
  kNdF2FbSmp,     // gta4_native_sampled_stage_biases moved since the frame's latch (the rest ids' words)
  kNdF2FbR4,      // ps41' under R4 (nd_r4_cmd_: another shared key) / no device
  kNdF2FbCtx,     // the frame's context table is full
  kNdF2FbCount
};
inline constexpr const char* kNdF2FbNames[kNdF2FbCount] = {"index", "unseen", "m0", "hash", "rest", "smp", "r4", "ctx"};
// Why an A-full frame of a session with bit 2 does not take F2 (NdAfRunsLatch). view: no accepted records with facts
// lines (or their index check failed: ptr_bad); lean: lean bits 2 + 256 not both on; window: no window ring; bytes:
// lean bit 1 off or gta4_quest_nd_runs < 2 (every fact wants the O-R bytes). O-R frames themselves take F2.
enum NdF2Off : uint32_t { kNdF2OffView, kNdF2OffLean, kNdF2OffWindow, kNdF2OffBytes, kNdF2OffCount };
inline constexpr const char* kNdF2OffNames[kNdF2OffCount] = {"view", "lean", "window", "bytes"};
struct NdF2Window {
  uint64_t frames = 0, f2_frames = 0, chk_frames = 0;
  std::array<uint64_t, kNdF2OffCount> off{};
  std::array<uint64_t, kNdF2SiteCount> hit{};
  std::array<std::array<uint64_t, kNdF2FbCount>, kNdF2SiteCount> fb{};
  uint64_t memo_hit = 0, memo_miss = 0, memo_full = 0, memo_size = 0, ctx = 0;
  uint64_t chk_facts = 0, chk_bad = 0, place_chk = 0, place_bad = 0, type_chk = 0, type_bad = 0;
  std::array<uint64_t, kNdF2FieldCount> bad{};
  uint64_t neg_runs = 0, neg_caught = 0, neg_na = 0;
  // The oracle's coverage: facts that were memo hits (and of them bad), per head class (kNdAfRunGbuf / Shadow /
  // Refl = 1 / 2 / 3; 0 other) checked and bad; the R11 box (NdAfRecorderFacts, the old path) against the
  // recomputation (box_bad: the old path itself was wrong); accepted frames whose record index check failed.
  uint64_t chk_hit = 0, bad_hit = 0, box_chk = 0, box_bad = 0, ptr_bad = 0;
  std::array<uint64_t, 4> chk_cls{}, bad_cls{};
};
// Recorder state: the accepted frame's arrays (NdRec1Accept), this frame's switches (NdAfRunsLatch), the memo and
// the context table (cleared per accepted frame: the rest ids are per frame), the window counters.
struct NdF2State {
  bool latched = false;  // gta4_quest_m46 bits 1 + 2, this recorded frame (NdRec1RecLatch)
  bool on = false;       // the accepted frame carries facts lines (until NdEndFrame)
  bool frame = false;    // this A-full frame takes F2 (the look-ahead and the feed)
  bool check = false;    // ... and the oracle runs on it
  bool sampled = false;  // the frame's latched gta4_native_sampled_stage_biases (its rest ids' words)
  bool neg_done = false;
  bool no_pf = false;    // gta4_quest_m46 bit 4 (latched with `latched`): the look-ahead drops the R11 prefetch
  uint32_t chk_n = 0;    // gta4_quest_m46_f2_check latched at NdRec1Accept; NdAfRunsLatch counts admitted frames
  const NdDrawRec1* recs1 = nullptr;
  const NdRec1Facts* facts1 = nullptr;
  size_t n = 0;
  NdF2RestMemo memo;
  std::vector<NdF2Ctx> ctx;
  uint32_t ctx_last = 0;  // the last id handed out (0 none)
  uint32_t chk_ctr = 0, neg_ctr = 0, logged = 0, last_cfg = 0;
  // NdF2Fact's context id for one target, cached within one look-ahead / feed call (CtxForget at each call: the
  // target is fixed inside it); ctx_compact = the compact-key mode the context holds (the LOD bits' mode).
  const void* ctx_target = nullptr;
  uint32_t ctx_cached = 0, ctx_compact = 0;
  NdF2Window w;
  void CtxForget() { ctx_target = nullptr; }
  // The context's id (1..kNdF2MaxCtx); 0 = the table is full.
  uint32_t CtxId(const NdF2Ctx& c) {
    if (ctx_last && ctx[ctx_last - 1u] == c) return ctx_last;
    for (uint32_t k = 0; k < ctx.size(); ++k)
      if (ctx[k] == c) return ctx_last = k + 1u;
    if (ctx.size() >= kNdF2MaxCtx) return 0;
    ctx.push_back(c);
    ++w.ctx;
    return ctx_last = uint32_t(ctx.size());
  }
  // A new accepted frame: its rest ids start over.
  void NewFrame() {
    memo.Clear();
    ctx.clear();
    ctx_last = 0;
    ctx_target = nullptr;
    neg_done = false;
  }
};
inline NdF2State g_nd_f2;
