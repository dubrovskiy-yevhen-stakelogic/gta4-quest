// T-hold T3: on a frame the title has decided to HOLD, the casters of the four sun cascades are not executed on the
// render (Present) thread. Pure logic, standard library only (host test quest/m28/tests/m28_thold_t3_tests.cpp, built
// by run_m28_thold_tests.sh). Included at global scope by gta4_native_hooks.cpp (H, the title side),
// gta4_transition_hooks.cpp (TH: the arena allocator and executor hooks, same .so as H) and the host test. Every
// function is inline.
//
// The mechanism (section 13.1):
//   main thread   sub_821DC630 (the cascade's render-list walk, called by sub_821FC538 for the sun phase only) is
//                 recorded: every arena allocation of sub_821BB3D8 inside it (TH hook -> QuestT3NoteAlloc) with the
//                 producer cursor, the DLC id counter and a class. FRAMING = sub_821DC630's own allocations (LR in
//                 [0x821DC630, 0x821DD278)), the ones under a direct `bl` callee of sub_821DC630 (scope hooks
//                 sub_821D7B58 / sub_821D9948 / sub_821D9B18 / sub_821DBA28) and everything before its direct call of
//                 sub_821BCCB0 (the phase vfunc window); ENTITY = everything else, i.e. under the entity virtual
//                 calls (bctrl). A Record goes to a ring (Ring) for the render thread.
//   render thread at a cascade begin callback (sub_82272428, run by the executor sub_821BB2D0 through the call-DLC
//                 vtable 0x82001348) on a hold frame: the record of this cascade is matched (page, cursor, DLC id
//                 distance to the begin DLC), the entity spans are planned into hops (PlanHops) and the head DLC of
//                 each hop is rewritten into a call-DLC to the pure-blr stub sub_821BCF78 whose size covers the hop
//                 (BuildPatches re-reads every head and landing header: vtable, id, size). The unchanged executor then
//                 jumps over the casters; everything else runs in its order. The stub accepts a token only for the
//                 patch executing now, with the expected landing header (CheckStub).
//   oracles       O-T3a (W across each audited span), O-T3b (PostStats by frame kind: skip vs audit in one window;
//                 LeakTracker: caster-written bytes still present at the first post-pass draw), the vtable Census.
//   off           nothing is recorded or written; the hooks cost one relaxed load (g_build_on / g_armed in H).
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace quest_t3 {

// ---- guest facts (generated code; section 13.2) -----------------------------------------------------------------
inline constexpr uint32_t kArena = 0x82B38B58u;          // the draw-list arena (TH kCommandArenaStateGlobal)
inline constexpr uint32_t kConsSel = 16, kConsCur = 24;  // consumer (executor sub_821BB2D0): page selector, cursor
inline constexpr uint32_t kProdSel = 20, kProdCur = 28;  // producer (allocator sub_821BB3D8)
inline constexpr uint32_t kArenaCap = 0xFA000u;           // page size (the allocator's wrap limit)
inline constexpr uint32_t kIdCounter = 0x82A925F0u;       // DLC id counter (every DLC constructor: id = it, then ++)
inline constexpr uint32_t kCallDlcVt = 0x82001348u;       // call-DLC (sub_82524458): vt[1] tail-calls +8 with r3 = +12
inline constexpr uint32_t kBeginFn = 0x82272428u, kEndFn = 0x822728D8u;  // cascade begin / end callbacks
inline constexpr uint32_t kNopFn = 0x821BCF78u;           // a recompiled pure `blr` (gta4_recomp.4.cpp:37764)
inline constexpr uint32_t kListFn = 0x821DC630u, kListFnEnd = 0x821DD278u;  // sub_821DC630's code range
inline constexpr uint32_t kCascadeEndGlobal = 0x82AAA15Cu;  // the fill's cascade loop bound (G37:9483)
inline constexpr uint32_t kPreGlobal = 0x831C2F54u;       // written by the 'pre' DLC fn sub_821D5FF8
inline constexpr uint32_t kMaxHop = 0x7FF0u;              // the executor's size field: (w4 >> 3) & 0x7FF0
inline constexpr uint32_t kIdMask = 0x3FFFu;              // 14-bit DLC id: w4 >> 18
inline constexpr uint32_t kMaxAllocs = 4096;              // per record (overflow: the record is unusable)
inline constexpr uint32_t kMaxGap = 256;                  // DLC ids between the begin DLC and the record's first
inline constexpr uint32_t kMaxLead = 0x1000;              // bytes between the begin call-DLC's end and the record
inline constexpr int32_t kMaxCascade = 15;
inline constexpr uint32_t kRingSize = 16;
inline constexpr uint64_t kMaxAge = 12;  // records kept: the newest 12 (3 frames of 4 cascades; deeper lag = sync miss)

inline uint32_t DlcSize(uint32_t w4) { return (w4 >> 3) & 0x7FF0u; }
inline uint32_t DlcId(uint32_t w4) { return w4 >> 18; }
// sub_82146790's encoding: ceil(size / 16) in bits 7..17, the id bits kept.
inline uint32_t WithSize(uint32_t w4, uint32_t bytes) { return (w4 & ~0x3FF80u) | (((bytes >> 4) << 7) & 0x3FF80u); }
inline uint32_t Round16(uint32_t n) { return n + ((0u - n) & 0xFu); }
inline bool InList(uint32_t lr) { return lr >= kListFn && lr < kListFnEnd; }

// The stub's r3 (the call-DLC's +12): kind 0 a skip hop, 1 an audit span begin, 2 an audit span end; index < 2^16.
inline constexpr uint32_t kTokenMagic = 0x5A300000u;
enum TokenKind : uint32_t { kTokHop = 0, kTokSpanBegin = 1, kTokSpanEnd = 2 };
inline uint32_t Token(TokenKind k, uint32_t index) { return kTokenMagic | (uint32_t(k) << 16) | (index & 0xFFFFu); }
inline bool IsToken(uint32_t r3) { return (r3 & 0xFFFC0000u) == kTokenMagic && ((r3 >> 16) & 3u) != 3u; }
inline TokenKind TokKind(uint32_t r3) { return TokenKind((r3 >> 16) & 3u); }
inline uint32_t TokIndex(uint32_t r3) { return r3 & 0xFFFFu; }

// ---- switches (gta4_quest_thold_t3 / _t3_audit / _t3_post, title side in H) -------------------------------------
enum Armed : uint32_t { kArmSkip = 1, kArmAudit = 2, kArmPost = 4 };
// gta4_quest_thold_neg values T3 reads (quest_thold::Neg 7 / 8 / 9; the recorder ignores them).
inline constexpr uint32_t kNegAudit = 7, kNegLeak = 8, kNegInject = 9, kNegLeakEvery = 8;
inline constexpr uint32_t kNegLeakMax = 32;  // N8 frames per arm latch (each leaves the shadow pass's states set)
// The neg value the T1 record carries (the recorder suppresses its faults on a record with neg != 0): T1's own
// controls 1..6 as they are; N7 / N9 act on T3's bookkeeping only (0: the recorder's fuse stays live); N8 only on the
// frame T3 will run it on (the end callback's reset skipped = what the recorder may then see), else 0.
inline uint32_t RecordNeg(uint32_t neg, bool n8_frame) {
  if (neg == kNegAudit || neg == kNegInject) return 0;
  if (neg == kNegLeak) return n8_frame ? neg : 0;
  return neg;
}

// ---- classification (section 13.2: the guest back chain is NOT usable) -------------------------------------------
enum Cls : uint8_t { kFramingDirect = 0, kFramingScoped = 1, kFramingHead = 2, kEntity = 3, kClasses = 4 };
// lr: the allocator's caller (ctx.lr at sub_821BB3D8); direct_depth: open direct callees of sub_821DC630;
// in_head: before sub_821DC630's direct call of sub_821BCCB0 (the phase vfunc +40 runs there).
inline Cls Classify(uint32_t lr, uint32_t direct_depth, bool in_head) {
  if (InList(lr)) return kFramingDirect;
  if (direct_depth) return kFramingScoped;
  if (in_head) return kFramingHead;
  return kEntity;
}

// ---- the record (main thread) -------------------------------------------------------------------------------------
struct Alloc {
  uint32_t addr = 0, off = 0, size = 0, counter = 0;  // guest address, page offset, rounded size, id counter at entry
  uint32_t id = 0;                                    // the DLC id (dlc)
  uint32_t w0 = 0;                                    // the DLC's vtable at Finish (dlc; re-checked)
  uint8_t cls = kEntity, dlc = 0, odd = 0, pad = 0;   // odd: the counter moved but the header is not this DLC's
};
enum RecFlag : uint32_t { kRecOverflow = 1, kRecPage = 2, kRecUnaccounted = 4, kRecEmpty = 8, kRecCascade = 16 };
struct Record {
  uint64_t seq = 0;
  int32_t cascade = -1;
  uint32_t page = 0, sel = 0, cur_in = 0, cur_out = 0, c_in = 0, c_out = 0, flags = 0;
  uint32_t casc_end = 0;  // the fill's cascade loop bound when this list was built (the last cascade = casc_end - 1)
  uint32_t n_dlc = 0, n_odd = 0;
  std::array<uint32_t, kClasses> n_cls{};
  uint32_t ent_bytes = 0;
  std::vector<Alloc> allocs;
  void Reset() {
    const size_t cap = allocs.capacity();
    std::vector<Alloc> keep = std::move(allocs);
    *this = Record{};
    keep.clear();
    allocs = std::move(keep);
    allocs.reserve(cap);
  }
};

// The collector of one sub_821DC630 call (a thread_local in H). Begin at the hook's entry (the producer state),
// Note per allocation (TH), Finish at the exit with a guest reader (headers are final: sub_82146790 ran).
struct Collector {
  bool on = false, in_head = false;
  uint32_t depth = 0;
  Record rec;
  uint32_t expect_cur = 0;
  void Begin(int32_t cascade, uint32_t page, uint32_t sel, uint32_t cur, uint32_t counter) {
    rec.Reset();
    rec.cascade = cascade;
    rec.page = page;
    rec.sel = sel;
    rec.cur_in = cur;
    rec.c_in = counter;
    if (cascade < 0 || cascade > kMaxCascade) rec.flags |= kRecCascade;
    if (sel >= 2 || (cur & 15u)) rec.flags |= kRecUnaccounted;
    expect_cur = cur;
    depth = 0;
    in_head = true;
    on = true;
  }
  // One sub_821BB3D8 call: requested size, returned pointer, producer selector / cursor before and after, the id
  // counter at its entry, the class.
  void Note(Cls cls, uint32_t req, uint32_t addr, uint32_t sel0, uint32_t cur0, uint32_t sel1, uint32_t cur1,
            uint32_t counter0) {
    if (!on) return;
    if (sel0 != rec.sel || sel1 != rec.sel || cur1 < cur0) {
      rec.flags |= kRecPage;  // the allocator wrapped (cursor reset, page flag): the stream is not contiguous
      return;
    }
    if (cur0 != expect_cur || addr != rec.page + cur0 || cur1 != cur0 + Round16(req)) rec.flags |= kRecUnaccounted;
    expect_cur = cur1;
    if (rec.allocs.size() >= kMaxAllocs) {
      rec.flags |= kRecOverflow;
      return;
    }
    Alloc a;
    a.addr = addr;
    a.off = cur0;
    a.size = cur1 - cur0;
    a.counter = counter0;
    a.cls = cls;
    rec.allocs.push_back(a);
  }
  // read(address) -> the guest big-endian word. Classifies each allocation as DLC / data by the id counter delta
  // and the DLC's own header (id, size), counts the classes.
  template <typename Read>
  void Finish(uint32_t sel, uint32_t cur, uint32_t counter, Read&& read) {
    on = false;
    rec.cur_out = cur;
    rec.c_out = counter;
    if (sel != rec.sel || cur != expect_cur) rec.flags |= kRecUnaccounted;
    if (rec.allocs.empty()) rec.flags |= kRecEmpty;
    const size_t n = rec.allocs.size();
    for (size_t k = 0; k < n; ++k) {
      Alloc& a = rec.allocs[k];
      ++rec.n_cls[a.cls];
      if (a.cls == kEntity) rec.ent_bytes += a.size;
      const uint32_t next = k + 1 < n ? rec.allocs[k + 1].counter : counter;
      const uint32_t delta = next - a.counter;
      if (delta == 0) continue;  // data (an inline block a reader consumes, or a DLC payload)
      const uint32_t w0 = read(a.addr), w4 = read(a.addr + 4);
      if (delta == 1 && w0 != 0 && DlcId(w4) == (a.counter & kIdMask) && DlcSize(w4) == a.size) {
        a.dlc = 1;
        a.id = a.counter & kIdMask;
        a.w0 = w0;
        ++rec.n_dlc;
      } else {
        a.odd = 1;
        ++rec.n_odd;
      }
    }
  }
};

inline bool RecordUsable(const Record& r) { return r.flags == 0; }

// ---- hops ------------------------------------------------------------------------------------------------------
enum Abort : uint8_t { kAbortNone = 0, kAbortHeadData, kAbortOdd, kAbortTail, kAbortGap, kAborts };
struct Span {
  uint32_t first = 0, end = 0;  // alloc indices [first, end)
  uint32_t bytes = 0;
  uint8_t abort = kAbortNone;
};
struct Hop {
  uint32_t head = 0, end = 0;  // alloc indices: the head DLC, one past the last skipped allocation
  uint32_t len = 0;            // bytes from the head to allocs[end] (or the span end)
  uint32_t span = 0;
};
struct Plan {
  std::vector<Span> spans;
  std::vector<Hop> hops;
  uint32_t spans_ok = 0, ent_allocs = 0, ent_bytes = 0;
  std::array<uint32_t, kAborts> aborts{};
};
// Spans = maximal runs of entity allocations. A span is skipped only when: its first allocation is a DLC (a header
// to rewrite), no allocation in it is odd, the allocation right after it is a DLC of the record (what the executor
// parses after the last hop; a span at the record's end is not skipped), and it splits greedily into hops of at
// most kMaxHop bytes that each start at a DLC. Everything else is executed as today.
inline Plan PlanHops(const Record& r) {
  Plan p;
  const uint32_t n = uint32_t(r.allocs.size());
  uint32_t i = 0;
  while (i < n) {
    if (r.allocs[i].cls != kEntity) {
      ++i;
      continue;
    }
    Span s;
    s.first = i;
    while (i < n && r.allocs[i].cls == kEntity) {
      s.bytes += r.allocs[i].size;
      ++i;
    }
    s.end = i;
    const uint32_t span_index = uint32_t(p.spans.size());
    std::vector<Hop> hops;
    if (!r.allocs[s.first].dlc) s.abort = kAbortHeadData;
    for (uint32_t k = s.first; !s.abort && k < s.end; ++k)
      if (r.allocs[k].odd) s.abort = kAbortOdd;
    if (!s.abort && (s.end >= n || !r.allocs[s.end].dlc)) s.abort = kAbortTail;
    if (!s.abort) {
      uint32_t h = s.first;
      while (h < s.end) {
        uint32_t best = 0;
        for (uint32_t k = h + 1; k <= s.end; ++k) {
          if (r.allocs[k].off - r.allocs[h].off > kMaxHop) break;
          if (k == s.end || r.allocs[k].dlc) best = k;
        }
        if (!best) {
          s.abort = kAbortGap;
          break;
        }
        Hop hop;
        hop.head = h;
        hop.end = best;
        hop.len = r.allocs[best].off - r.allocs[h].off;
        hop.span = span_index;
        hops.push_back(hop);
        h = best;
      }
    }
    if (s.abort) {
      ++p.aborts[s.abort];
    } else {
      ++p.spans_ok;
      p.ent_allocs += s.end - s.first;
      p.ent_bytes += s.bytes;
      p.hops.insert(p.hops.end(), hops.begin(), hops.end());
    }
    p.spans.push_back(s);
  }
  return p;
}

// ---- render-side matching and the segment ------------------------------------------------------------------------
// What the begin callback sees: the cascade (its r3), the consumer page and cursor (past the begin call-DLC) and the
// begin DLC's id (the 16-byte call-DLC at page + cursor - 16).
struct BeginView {
  int32_t cascade = -1;
  uint32_t page = 0, cursor = 0, begin_id = 0;
};
inline uint32_t IdGap(uint32_t from, uint32_t to) { return (to - from) & kIdMask; }
// The record must start at most kMaxLead bytes past the begin call-DLC (the 'pre' DLCs; a later frame's record of
// the same cascade cannot alias into the id window that close to the cursor).
inline bool Matches(const Record& r, const BeginView& v) {
  const uint32_t gap = IdGap(v.begin_id, r.c_in & kIdMask);
  return r.cascade == v.cascade && r.page == v.page && r.cur_in >= v.cursor && r.cur_in - v.cursor <= kMaxLead &&
         gap >= 1 && gap <= kMaxGap;
}
// The executor stops after the DLC whose id == its stop id. The ids from the begin DLC to the record's last DLC are
// [begin_id, c_out - 1] (production order == stream order). A stop in that range ends the segment before or inside
// the body: no skip (seg_split). Unknown stop (the executor hook was not armed at the segment's entry): no skip. The
// executor compares the full 32-bit r5 with the 14-bit id (`cmplw`, G4:33438): a stop above 0x3FFF (e.g. -1) never
// matches, the segment never ends inside the body (not masked).
enum Seg : uint8_t { kSegOk = 0, kSegSplit = 1, kSegUnknown = 2 };
inline Seg SegmentCheck(bool stop_known, uint32_t stop, uint32_t begin_id, uint32_t c_out) {
  if (!stop_known) return kSegUnknown;
  if (stop > kIdMask) return kSegOk;
  const uint32_t d = IdGap(begin_id, stop), last = IdGap(begin_id, (c_out - 1) & kIdMask);
  return d <= last ? kSegSplit : kSegOk;
}

// The record ring (H guards it with a mutex): the main thread pushes, the render thread takes the record that
// matches a cascade begin. Stale records (a list built but never executed) must not survive until the 14-bit ids
// lap: a push evicts records older than kMaxAge pushes, a take evicts the older records of its cascade (frames are
// executed in build order); a full ring overwrites the oldest. All of these count as over.
struct Ring {
  std::array<std::unique_ptr<Record>, kRingSize> slot;
  std::vector<std::unique_ptr<Record>> pool;  // reused records (no allocation per list once warm)
  uint64_t next_seq = 0, over = 0, pushed = 0, taken = 0;
  std::unique_ptr<Record> Fresh() {
    if (!pool.empty()) {
      std::unique_ptr<Record> r = std::move(pool.back());
      pool.pop_back();
      return r;
    }
    return std::make_unique<Record>();
  }
  void Recycle(std::unique_ptr<Record> r) {
    if (r && pool.size() < kRingSize) pool.push_back(std::move(r));
  }
  void Push(std::unique_ptr<Record> r) {
    r->seq = ++next_seq;
    ++pushed;
    for (auto& s : slot) {
      if (s && s->seq + kMaxAge <= r->seq) {
        ++over;
        Recycle(std::move(s));
      }
    }
    size_t victim = 0;
    for (size_t i = 0; i < slot.size(); ++i) {
      if (!slot[i]) {
        slot[i] = std::move(r);
        return;
      }
      if (slot[i]->seq < slot[victim]->seq) victim = i;
    }
    ++over;
    Recycle(std::move(slot[victim]));
    slot[victim] = std::move(r);
  }
  // The matching record with the lowest cur_in (the nearest ahead of the cursor); nullptr when none.
  std::unique_ptr<Record> Take(const BeginView& v) {
    size_t best = slot.size();
    for (size_t i = 0; i < slot.size(); ++i)
      if (slot[i] && Matches(*slot[i], v) && (best == slot.size() || slot[i]->cur_in < slot[best]->cur_in)) best = i;
    if (best == slot.size()) return nullptr;
    ++taken;
    for (auto& s : slot) {
      if (s && s.get() != slot[best].get() && s->cascade == v.cascade && s->seq < slot[best]->seq) {
        ++over;
        Recycle(std::move(s));
      }
    }
    return std::move(slot[best]);
  }
  // On a sync miss: the smallest lead (bytes past the cursor) of a record that would match but for kMaxLead
  // (UINT32_MAX: none; lead_over in the line says kMaxLead is too tight).
  uint32_t LeadOver(const BeginView& v) const {
    uint32_t best = UINT32_MAX;
    for (const auto& s : slot) {
      if (!s || s->cascade != v.cascade || s->page != v.page || s->cur_in < v.cursor) continue;
      const uint32_t gap = IdGap(v.begin_id, s->c_in & kIdMask);
      if (gap >= 1 && gap <= kMaxGap && s->cur_in - v.cursor > kMaxLead) best = std::min(best, s->cur_in - v.cursor);
    }
    return best;
  }
  void Drain() {
    for (auto& s : slot) Recycle(std::move(s));
  }
  size_t Pending() const {
    size_t n = 0;
    for (const auto& s : slot) n += s ? 1 : 0;
    return n;
  }
};

// ---- patches -----------------------------------------------------------------------------------------------------
struct Patch {
  uint32_t addr = 0;
  std::array<uint32_t, 4> orig{}, now{};
  // A hop's landing: the header the executor parses after the hop, as it must read at the hop's execution (the
  // record's DLC, or the next hop's patched head). land 0: no landing check (audit markers keep size).
  uint32_t land = 0;
  std::array<uint32_t, 2> land_w{};
};
// A skip hop: the head becomes a call-DLC to the stub covering the hop (id bits kept).
inline Patch HopPatch(uint32_t addr, const std::array<uint32_t, 4>& orig, uint32_t len, uint32_t token) {
  Patch p;
  p.addr = addr;
  p.orig = orig;
  p.now = {kCallDlcVt, WithSize(orig[1], len), kNopFn, token};
  return p;
}
// An audit marker: the DLC becomes a call-DLC to the stub with its own size; the stub restores and runs it.
inline Patch MarkPatch(uint32_t addr, const std::array<uint32_t, 4>& orig, uint32_t token) {
  Patch p;
  p.addr = addr;
  p.orig = orig;
  p.now = {kCallDlcVt, orig[1], kNopFn, token};
  return p;
}
// The record's DLC still at its place: vtable as recorded (w0), id, size.
inline bool SameDlc(const Alloc& a, const std::array<uint32_t, 4>& w) {
  return a.dlc && w[0] != 0 && w[0] == a.w0 && DlcId(w[1]) == a.id && DlcSize(w[1]) == a.size;
}

// The cascade's patches (two-pass, all or nothing): every rewritten header is re-read (read4(address) -> its four
// guest words) and must still be the record's DLC (SameDlc). Skip: one HopPatch per hop (token index = the hop); the
// header the hop lands on (allocs[hop.end]: the next hop's head or the DLC after the span) is re-read too and becomes
// the hop's expected landing. Audit: per planned span a MarkPatch on its head (index 2i) and on the DLC after it
// (2i + 1). Returns false (out empty) on a header mismatch (hdr_bad); *spans = the audited spans.
template <typename Read4>
bool BuildPatches(const Record& r, const Plan& plan, bool audit, Read4&& read4, std::vector<Patch>& out,
                  uint32_t* spans = nullptr) {
  out.clear();
  uint32_t n = 0;
  if (!audit) {
    for (size_t i = 0; i < plan.hops.size(); ++i) {
      const Hop& h = plan.hops[i];
      if (h.end >= r.allocs.size()) {
        out.clear();
        return false;
      }
      const Alloc &a = r.allocs[h.head], &e = r.allocs[h.end];
      const std::array<uint32_t, 4> w = read4(a.addr), we = read4(e.addr);
      if (!SameDlc(a, w) || !SameDlc(e, we) || e.addr != a.addr + h.len) {
        out.clear();
        return false;
      }
      Patch p = HopPatch(a.addr, w, h.len, Token(kTokHop, uint32_t(i)));
      p.land = e.addr;
      p.land_w = {we[0], we[1]};
      out.push_back(p);
    }
    // a hop landing on the next hop's head sees that head patched
    for (size_t i = 0; i + 1 < out.size(); ++i)
      if (out[i].land == out[i + 1].addr) out[i].land_w = {out[i + 1].now[0], out[i + 1].now[1]};
  } else {
    for (const Span& sp : plan.spans) {
      if (sp.abort) continue;
      const Alloc &h = r.allocs[sp.first], &e = r.allocs[sp.end];
      const std::array<uint32_t, 4> wh = read4(h.addr), we = read4(e.addr);
      if (!SameDlc(h, wh) || !SameDlc(e, we)) {
        out.clear();
        return false;
      }
      out.push_back(MarkPatch(h.addr, wh, Token(kTokSpanBegin, n)));
      out.push_back(MarkPatch(e.addr, we, Token(kTokSpanEnd, n)));
      ++n;
    }
  }
  if (spans) *spans = n;
  return true;
}
// The stub sees a token: is it OUR patch executing now ? The executor advanced the consumer cursor past the DLC before
// calling it, so the executing DLC = page + cursor - its size; it must be this patch's address and still carry our
// words. A hop then also checks its landing header. Foreign: a natural call of the blr (r3 = some object that happens
// to look like a token) -> run it as it is.
enum StubSeen : uint8_t { kStubOurs = 0, kStubForeign = 1, kStubLandBad = 2 };
template <typename Read4>
StubSeen CheckStub(const Patch& p, uint32_t page, uint32_t cursor, Read4&& read4) {
  if (!page || page + cursor - DlcSize(p.now[1]) != p.addr || read4(p.addr) != p.now) return kStubForeign;
  if (p.land) {
    const std::array<uint32_t, 4> w = read4(p.land);
    if (page + cursor != p.land || w[0] != p.land_w[0] || w[1] != p.land_w[1]) return kStubLandBad;
  }
  return kStubOurs;
}
// The render-side verdict for one cascade begin (H T3BeginApply, in this order): T3 acts only on a T1 hold frame
// with a usable matched record whose segment is safe; the rest is the patch build.
enum Apply : uint8_t { kApNotHold = 0, kApSyncMiss, kApUnusable, kApSeg, kApNoHops, kApGo };
inline Apply ApplyVerdict(bool hold, const Record* r, Seg seg, const Plan& plan) {
  if (!hold) return kApNotHold;
  if (!r) return kApSyncMiss;
  if (!RecordUsable(*r)) return kApUnusable;
  if (seg != kSegOk) return kApSeg;
  if (plan.hops.empty()) return kApNoHops;
  return kApGo;
}

// ---- O-T3a: the watched state W (render-thread state casters must not change) ------------------------------------
enum WClass : uint8_t { kWVs = 0, kWPs = 1, kWTargets = 2, kWPre = 3, kWInfo = 4, kWClasses = 5 };
inline constexpr bool kWHard[kWClasses] = {true, true, true, true, false};
inline const char* WName(uint32_t c) {
  static const char* const k[kWClasses] = {"vs", "ps", "rt", "pre", "info"};
  return c < kWClasses ? k[c] : "?";
}
struct WSnap {
  std::array<std::vector<uint8_t>, kWClasses> bytes;
};
// The classes whose bytes differ (bit c).
inline uint32_t AuditDiff(const WSnap& a, const WSnap& b) {
  uint32_t m = 0;
  for (uint32_t c = 0; c < kWClasses; ++c)
    if (a.bytes[c] != b.bytes[c]) m |= 1u << c;
  return m;
}
inline bool AuditHard(uint32_t diff) {
  for (uint32_t c = 0; c < kWClasses; ++c)
    if ((diff >> c & 1u) && kWHard[c]) return true;
  return false;
}

// ---- O-T3b: post-pass draw-state equivalence ---------------------------------------------------------------------
inline uint64_t Fnv(const uint8_t* p, size_t n, uint64_t h = 1469598103934665603ull) {
  for (size_t i = 0; i < n; ++i) {
    h ^= p[i];
    h *= 1099511628211ull;
  }
  return h;
}
enum PClass : uint8_t { kPR = 0, kPS = 1, kPP = 2, kPC = 3, kPClasses = 4 };
struct PostHash {
  uint32_t key = 0;  // RT0 of the first non-shadow draw after the pass
  std::array<uint64_t, kPClasses> h{};
};
// The frame's kind at the post-pass draw: a T3 hold frame whose casters were skipped (skip; n8 when N8 ran on it), a
// hold frame whose casters ran (audit: an O-T3a frame, a sync miss, or any hold frame without T3), redraw.
enum PostKind : uint8_t { kPkSkip = 0, kPkN8 = 1, kPkAudit = 2, kPkRedraw = 3, kPostKinds = 4 };
// Each kind is compared with the latest reference of the same key: sa = skip vs the latest audit-hold frame (the
// O-T3b verdict: the same motion and T1 drops, the only difference is the skip), ss = skip vs the previous skip, ns =
// an N8 frame vs the latest skip frame (N8: R must drop against ss), aa = audit vs the previous audit (the noise
// floor), rr = redraw vs the previous redraw. Only skip / audit / redraw frames become references (never an N8 frame).
enum PostRef : uint8_t { kRefAudit = 0, kRefSkip = 1, kRefRedraw = 2, kPostRefs = 3 };
enum PostCmp : uint8_t { kCmpSA = 0, kCmpSS = 1, kCmpNS = 2, kCmpAA = 3, kCmpRR = 4, kPostCmps = 5 };
inline const char* PostCmpName(uint32_t c) {
  static const char* const n[kPostCmps] = {"sa", "ss", "ns", "aa", "rr"};
  return c < kPostCmps ? n[c] : "?";
}
struct PostStats {
  struct Slot {
    uint32_t key = 0;
    bool used = false;
    std::array<bool, kPostRefs> have{};
    std::array<PostHash, kPostRefs> last{};
  };
  std::array<Slot, 8> slot{};
  uint64_t n_nokey = 0;
  std::array<uint64_t, kPostKinds> n_kind{};
  std::array<uint64_t, kPostCmps> n{};
  std::array<std::array<uint64_t, kPClasses>, kPostCmps> m{};
  void Cmp(PostCmp c, const Slot& s, PostRef r, const PostHash& p) {
    if (!s.have[r]) return;
    ++n[c];
    for (uint32_t k = 0; k < kPClasses; ++k)
      if (s.last[r].h[k] == p.h[k]) ++m[c][k];
  }
  static void Set(Slot& s, PostRef r, const PostHash& p) {
    s.have[r] = true;
    s.last[r] = p;
  }
  void Note(PostKind kind, const PostHash& p) {
    size_t i = 0;
    while (i < slot.size() && slot[i].used && slot[i].key != p.key) ++i;
    if (i == slot.size()) {
      ++n_nokey;
      return;
    }
    Slot& s = slot[i];
    s.used = true;
    s.key = p.key;
    ++n_kind[kind];
    switch (kind) {
      case kPkSkip:
        Cmp(kCmpSA, s, kRefAudit, p);
        Cmp(kCmpSS, s, kRefSkip, p);
        Set(s, kRefSkip, p);
        break;
      case kPkN8: Cmp(kCmpNS, s, kRefSkip, p); break;
      case kPkAudit:
        Cmp(kCmpAA, s, kRefAudit, p);
        Set(s, kRefAudit, p);
        break;
      default:
        Cmp(kCmpRR, s, kRefRedraw, p);
        Set(s, kRefRedraw, p);
        break;
    }
  }
  double Rate(PostCmp c, uint32_t k) const { return n[c] ? double(m[c][k]) / double(n[c]) : -1.0; }
};

// O-T3b inside one audited frame: the post-pass draw state (R | S | P | C, concatenated by H) is snapped at every
// span's begin and end marker. A byte a span changed is "caster-owned" with the value it left; framing that later
// writes another value takes it back (seen at the next span begin or at the post-pass draw). At the first post-pass
// draw, a byte still owned and still at the caster's value is state the skip would change: leaked. An upper
// bound: framing (or the post-pass draw itself) re-writing the caster's very value also counts.
struct LeakTracker {
  bool on = false;
  std::vector<uint8_t> own, val, begin;
  uint64_t spans = 0;
  void Start(size_t n) {
    on = true;
    own.assign(n, 0);
    val.assign(n, 0);
    begin.clear();
    spans = 0;
  }
  void Stop() { on = false; }
  void SpanBegin(const std::vector<uint8_t>& s) {
    if (!on || s.size() != own.size()) return;
    for (size_t i = 0; i < s.size(); ++i)
      if (own[i] && s[i] != val[i]) own[i] = 0;
    begin = s;
  }
  void SpanEnd(const std::vector<uint8_t>& s) {
    if (!on || s.size() != own.size() || begin.size() != s.size()) return;
    for (size_t i = 0; i < s.size(); ++i) {
      if (s[i] != begin[i]) {
        own[i] = 1;
        val[i] = s[i];
      }
    }
    begin.clear();
    ++spans;
  }
  // Bytes of [from, to) of the post-pass state s still at a caster's value; *first = the first one's offset - from.
  uint32_t Leaked(const std::vector<uint8_t>& s, size_t from, size_t to, int64_t* first = nullptr) const {
    uint32_t n = 0;
    if (first) *first = -1;
    if (!on || s.size() != own.size()) return 0;
    for (size_t i = from; i < to && i < s.size(); ++i) {
      if (own[i] && s[i] == val[i]) {
        if (!n && first) *first = int64_t(i - from);
        ++n;
      }
    }
    return n;
  }
};

// The DLC vtables of audited records: inside the planned spans (what T3 skips), of the hop heads (the static audit
// list for the reference pairs, risk 1) and of framing; overlap = distinct vtables in both span and framing (expected
// for shared state DLC types: printed, not gated).
struct VtCensus {
  static constexpr size_t kMax = 48;
  std::vector<std::pair<uint32_t, uint64_t>> e;
  uint64_t over = 0;
  void Add(uint32_t vt) {
    for (auto& x : e) {
      if (x.first == vt) {
        ++x.second;
        return;
      }
    }
    if (e.size() < kMax) e.push_back({vt, 1});
    else ++over;
  }
  bool Has(uint32_t vt) const {
    for (const auto& x : e)
      if (x.first == vt) return true;
    return false;
  }
  std::string Top(size_t k) const {
    std::vector<std::pair<uint32_t, uint64_t>> v = e;
    std::sort(v.begin(), v.end(), [](const std::pair<uint32_t, uint64_t>& a, const std::pair<uint32_t, uint64_t>& b) {
      return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    std::string out;
    char cell[40];
    for (size_t i = 0; i < v.size() && i < k; ++i) {
      std::snprintf(cell, sizeof(cell), "%s%08X:%llu", out.empty() ? "" : ",", v[i].first,
                    (unsigned long long)v[i].second);
      out += cell;
    }
    return out.empty() ? "-" : out;
  }
  void Clear() {
    e.clear();
    over = 0;
  }
};
inline uint32_t Overlap(const VtCensus& a, const VtCensus& b) {
  uint32_t n = 0;
  for (const auto& x : a.e) n += b.Has(x.first) ? 1u : 0u;
  return n;
}
struct Census {
  VtCensus span, heads, framing;
  uint64_t records = 0;
  void Note(const Record& r, const Plan& p) {
    ++records;
    for (const Span& s : p.spans) {
      if (s.abort) continue;
      for (uint32_t k = s.first; k < s.end && k < r.allocs.size(); ++k)
        if (r.allocs[k].dlc) span.Add(r.allocs[k].w0);
    }
    for (const Hop& h : p.hops) heads.Add(r.allocs[h.head].w0);
    for (const Alloc& a : r.allocs)
      if (a.dlc && a.cls != kEntity) framing.Add(a.w0);
  }
  void Clear() {
    span.Clear();
    heads.Clear();
    framing.Clear();
    records = 0;
  }
};
inline std::string CensusLine(uint64_t window, const Census& c) {
  return "m28-thold-t3-vt w=" + std::to_string(window) + " records=" + std::to_string(c.records) +
         " span=" + c.span.Top(8) + " heads=" + c.heads.Top(8) + " framing=" + c.framing.Top(8) +
         " overlap=" + std::to_string(Overlap(c.span, c.framing)) +
         " over=" + std::to_string(c.span.over + c.heads.over + c.framing.over);
}

// ---- the session fuse (as quest_thold::RecMachine: kFuseLimit faults in kFuseFrames frames) ----------------------
struct Fuse {
  static constexpr uint32_t kLimit = 3, kFrames = 600;
  std::array<uint64_t, kLimit> at{};
  uint32_t next = 0;
  bool killed = false;
  uint64_t faults = 0, suppressed = 0;
  // A fault in frame `frame`; a negative control suppresses the kill (counted).
  void Fault(uint64_t frame, bool neg) {
    ++faults;
    if (neg) {
      ++suppressed;
      return;
    }
    at[next++ % kLimit] = frame;
    if (next >= kLimit && frame - at[next % kLimit] < kFrames) killed = true;
  }
  void Immediate(bool neg) {
    ++faults;
    if (neg) {
      ++suppressed;
      return;
    }
    killed = true;
  }
};

// ---- statistics and the line (GTA4CPU every 150 frames while T3 is armed) ----------------------------------------
struct Stats {
  uint64_t frames = 0, armed = 0, hold = 0, hold_t3 = 0, hold_full = 0, cascades = 0, casc_skip = 0;
  uint64_t decided_t3 = 0, decided_before = 0;
  uint64_t rec_push = 0, rec_take = 0, rec_over = 0, rec_unaccounted = 0, rec_page = 0, rec_overflow = 0;
  uint64_t rec_other = 0, sync_miss = 0, begin_bad = 0, seg_split = 0, seg_unknown = 0, hdr_bad = 0;
  std::array<uint64_t, kAborts> aborts{};
  uint64_t odd = 0, spans = 0, hops = 0, ent_allocs = 0, ent_bytes = 0;
  std::array<uint64_t, kClasses> alloc_cls{};
  uint64_t lists = 0, list_ns = 0, apply_ns = 0, lead_max = 0, lead_over = 0;
  uint64_t nop_calls = 0, nop_missed = 0, nop_natural = 0, tok_foreign = 0, hop_twice = 0, land_bad = 0;
  uint64_t not_present = 0, capture_active = 0, capture_in_hop = 0, skip_not_hold = 0, end_missing = 0;
  uint64_t win_open = 0, killed_skip = 0;
  uint64_t audit_frames = 0, audit_spans = 0, audit_info = 0, audit_miss = 0, neg_hit = 0, neg_vacuous = 0;
  std::array<uint64_t, kWClasses> audit_bad{};
  uint64_t neg8_frames = 0, restore_stale = 0;
  uint64_t n9_hdr = 0, n9_hdr_hit = 0, n9_land = 0, n9_land_hit = 0;
  uint64_t leak_frames = 0;
  std::array<uint64_t, kPClasses> leak{};
  int64_t leak_first_r = -1;
  PostStats post;
  uint64_t faults = 0, suppressed = 0;
  bool killed = false;
  uint32_t vt1 = 0;  // the call-DLC's vt[1] (logged; the begin callback proves its behaviour)
};
inline std::string T3Line(uint64_t window, uint32_t t3, uint32_t audit, uint32_t post, uint32_t neg, const Stats& s) {
  const double f = s.frames ? double(s.frames) : 1.0, h = s.hold ? double(s.hold) : 1.0;
  const double lf = s.leak_frames ? double(s.leak_frames) : 1.0;
  uint64_t bad = 0;
  for (uint64_t b : s.audit_bad) bad += b;
  char line[1800];
  std::snprintf(
      line, sizeof(line),
      "m28-thold-t3 w=%llu t3=%u audit=%u post=%u neg=%u frames=%llu armed=%llu hold=%llu hold_t3=%llu "
      "hold_full=%llu cascades=%llu casc_skip=%llu decided_t3=%llu decided_before=%llu rec_push=%llu "
      "rec_take=%llu rec_over=%llu rec_unaccounted=%llu rec_page=%llu rec_overflow=%llu rec_other=%llu sync_miss=%llu "
      "begin_bad=%llu lead_max=%llu lead_over=%llu seg_split=%llu seg_unknown=%llu hdr_bad=%llu hop_abort=%llu "
      "abort=head:%llu,odd:%llu,tail:%llu,gap:%llu odd=%llu spans/hold_f=%.1f hops/hold_f=%.1f "
      "ent_allocs/hold_f=%.1f ent_bytes/hold_f=%.0f alloc_fd/f=%.1f alloc_fs/f=%.1f alloc_fh/f=%.1f alloc_ent/f=%.1f "
      "lists/f=%.2f list_us/f=%.1f apply_us/hold_f=%.1f nop_calls=%llu nop_missed=%llu nop_natural=%llu "
      "tok_foreign=%llu hop_twice=%llu land_bad=%llu not_present=%llu capture_active=%llu capture_in_hop=%llu "
      "skip_not_hold=%llu end_missing=%llu win_open=%llu killed_skip=%llu audit_frames=%llu audit_spans=%llu "
      "audit_bad=%llu audit_bad_cls=vs:%llu,ps:%llu,rt:%llu,pre:%llu audit_info=%llu audit_miss=%llu neg_hit=%llu "
      "neg_vacuous=%llu neg8_frames=%llu n9=hdr:%llu/%llu,land:%llu/%llu leak_frames=%llu "
      "leak/f=R:%.1f,S:%.1f,P:%.1f,C:%.1f leak_first_R=%lld ",
      (unsigned long long)window, t3, audit, post, neg, (unsigned long long)s.frames, (unsigned long long)s.armed,
      (unsigned long long)s.hold, (unsigned long long)s.hold_t3, (unsigned long long)s.hold_full,
      (unsigned long long)s.cascades, (unsigned long long)s.casc_skip, (unsigned long long)s.decided_t3,
      (unsigned long long)s.decided_before, (unsigned long long)s.rec_push, (unsigned long long)s.rec_take,
      (unsigned long long)s.rec_over, (unsigned long long)s.rec_unaccounted, (unsigned long long)s.rec_page,
      (unsigned long long)s.rec_overflow, (unsigned long long)s.rec_other, (unsigned long long)s.sync_miss,
      (unsigned long long)s.begin_bad, (unsigned long long)s.lead_max, (unsigned long long)s.lead_over,
      (unsigned long long)s.seg_split,
      (unsigned long long)s.seg_unknown, (unsigned long long)s.hdr_bad,
      (unsigned long long)(s.aborts[kAbortHeadData] + s.aborts[kAbortOdd] + s.aborts[kAbortTail] +
                           s.aborts[kAbortGap]),
      (unsigned long long)s.aborts[kAbortHeadData], (unsigned long long)s.aborts[kAbortOdd],
      (unsigned long long)s.aborts[kAbortTail], (unsigned long long)s.aborts[kAbortGap], (unsigned long long)s.odd,
      double(s.spans) / h, double(s.hops) / h, double(s.ent_allocs) / h, double(s.ent_bytes) / h,
      double(s.alloc_cls[kFramingDirect]) / f, double(s.alloc_cls[kFramingScoped]) / f,
      double(s.alloc_cls[kFramingHead]) / f, double(s.alloc_cls[kEntity]) / f, double(s.lists) / f,
      double(s.list_ns) / 1000.0 / f, double(s.apply_ns) / 1000.0 / h, (unsigned long long)s.nop_calls,
      (unsigned long long)s.nop_missed, (unsigned long long)s.nop_natural, (unsigned long long)s.tok_foreign,
      (unsigned long long)s.hop_twice, (unsigned long long)s.land_bad, (unsigned long long)s.not_present,
      (unsigned long long)s.capture_active, (unsigned long long)s.capture_in_hop,
      (unsigned long long)s.skip_not_hold, (unsigned long long)s.end_missing, (unsigned long long)s.win_open,
      (unsigned long long)s.killed_skip, (unsigned long long)s.audit_frames, (unsigned long long)s.audit_spans,
      (unsigned long long)bad, (unsigned long long)s.audit_bad[kWVs], (unsigned long long)s.audit_bad[kWPs],
      (unsigned long long)s.audit_bad[kWTargets], (unsigned long long)s.audit_bad[kWPre],
      (unsigned long long)s.audit_info, (unsigned long long)s.audit_miss, (unsigned long long)s.neg_hit,
      (unsigned long long)s.neg_vacuous, (unsigned long long)s.neg8_frames, (unsigned long long)s.n9_hdr_hit,
      (unsigned long long)s.n9_hdr, (unsigned long long)s.n9_land_hit, (unsigned long long)s.n9_land,
      (unsigned long long)s.leak_frames, double(s.leak[kPR]) / lf, double(s.leak[kPS]) / lf,
      double(s.leak[kPP]) / lf, double(s.leak[kPC]) / lf, (long long)s.leak_first_r);
  std::string out = line;
  // post_n=sa:,ss:,ns:,aa:,rr: (frames compared); post_X=sa:,ss:,ns:,aa:,rr: (match rates; -1 = none compared)
  char cell[96];
  out += "post_n=";
  for (uint32_t c = 0; c < kPostCmps; ++c) {
    std::snprintf(cell, sizeof(cell), "%s%s:%llu", c ? "," : "", PostCmpName(c), (unsigned long long)s.post.n[c]);
    out += cell;
  }
  std::snprintf(cell, sizeof(cell), " post_kinds=%llu/%llu/%llu/%llu post_nokey=%llu",
                (unsigned long long)s.post.n_kind[kPkSkip], (unsigned long long)s.post.n_kind[kPkN8],
                (unsigned long long)s.post.n_kind[kPkAudit], (unsigned long long)s.post.n_kind[kPkRedraw],
                (unsigned long long)s.post.n_nokey);
  out += cell;
  static const char* const kName[kPClasses] = {"R", "S", "P", "C"};
  for (uint32_t k = 0; k < kPClasses; ++k) {
    out += " post_";
    out += kName[k];
    out += "=";
    for (uint32_t c = 0; c < kPostCmps; ++c) {
      std::snprintf(cell, sizeof(cell), "%s%s:%.3f", c ? "," : "", PostCmpName(c), s.post.Rate(PostCmp(c), k));
      out += cell;
    }
  }
  std::snprintf(cell, sizeof(cell), " restore_stale=%llu faults=%llu fault_suppressed=%llu t3_killed=%d vt1=%08X",
                (unsigned long long)s.restore_stale, (unsigned long long)s.faults, (unsigned long long)s.suppressed,
                s.killed ? 1 : 0, s.vt1);
  out += cell;
  return out;
}

// ---- glue shared by H and TH (same .so) -------------------------------------------------------------------------
// The main thread records while this is on (H stores it at the Present; TH reads it per allocation: one relaxed load).
inline std::atomic<bool> g_build_on{false};
// The executor's stop id for the begin callback's segment check (TH sub_821BB2D0 hook, only while g_build_on).
struct ExecTls {
  uint32_t stop = 0;
  bool valid = false;
};
inline thread_local ExecTls t_exec;
class ExecScope {
 public:
  ExecScope(bool on, uint32_t stop) : on_(on) {
    if (!on_) return;
    saved_ = t_exec;
    t_exec.stop = stop;
    t_exec.valid = true;
  }
  ~ExecScope() {
    if (on_) t_exec = saved_;
  }
  ExecScope(const ExecScope&) = delete;
  ExecScope& operator=(const ExecScope&) = delete;

 private:
  ExecTls saved_{};
  bool on_ = false;
};

}  // namespace quest_t3

// Defined in gta4_native_hooks.cpp (H): one sub_821BB3D8 call while g_build_on (TH's hook, after __imp__).
void QuestT3NoteAlloc(uint32_t lr, uint32_t req, uint32_t addr, uint32_t sel0, uint32_t cur0, uint32_t sel1,
                      uint32_t cur1, uint32_t counter0);
