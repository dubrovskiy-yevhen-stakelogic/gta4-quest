// The std-only planner of "atlas casters as SH3 segments at the C-1 carrier" (gta4_quest_c bit 32768 with 1024,
// quest_ndp::LiveShOn). No renderer type, no include outside std and ndp_live.h: included at global scope by
// graphics_system.cpp (after ndp_live.h) and by the host test quest/ndp/tests/ndp_sh_tests.cpp (bash
// quest/ndp/tests/run_ndp_sh_tests.sh). The recorder glue is quest/ndp/ndp_sh.inc.
//
// WHAT S1 DOES (recorder, the C-1 carrier walk of graphics_system.cpp, only on a quiet S1 frame):
//   * a fast native SINGLE (the old fast path: RecordIndexedPrimitive) is fed to the A-full title-order block feed (so
//     the blocks of its key exist from the next frame on) and, at its draw, becomes the HEAD of a chain: its stock
//     pipeline, its family's member pipeline, its vertex stream / ID binding, its set-2 PS / shared offsets and its
//     run facts are captured while its binds are in the command buffer;
//   * a later native that continues the chain (the very next native of the carrier, the next record, linked by
//     NdRunLinkFail afull_x, the head's stock pipeline, stream and ID binding, its member key in a cached compact block
//     with the draw's index count, a representable stencil, room in the slot's window buffer) is DEFERRED: nothing is
//     recorded for it now; its record slot q of a recorder-owned window is filled by GPU copies (ShWindows below) from
//     the worker constant ring in A-full's pre-command buffer of the same submission;
//   * before anything else is emitted (the next single, an SH1 outside action, a pending clear, a slow break, the
//     carrier's end) the chain is FLUSHED: the member pipeline, the S1 window set at set 2 (window, head PS offset,
//     head shared offset), and per segment (NdAfLiveSegments) the block VB / ID / IB, the stencil and one
//     vkCmdDrawIndexed(sum icount, 1, ibase(first), 0, q(first) + 65536 - j(first)) -- arm a's SH3 shape;
//   * S1: when the head's own key is cached, its draw is skipped (its binds stay) and it is member q0 of the chain.
//
// This header holds the parts the host test can run: the window packer and its copy regions (ShWindows: the bytes a
// window holds equal arm a's NdAfWritePrefixFrom + NdAfWriteRecordFrom(R = 12) + NdAfWriteHeader, proven in the test on
// synthetic ring banks), the chain state machine (ShChain: who may join, what a flush hands to NdAfLiveSegments), and
// the record continuity rule of the R7 masks (ShRecFollows).
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <type_traits>
#include <vector>

#include "ndp_live.h"

namespace quest_ndp {

// ---- the record windows (arm a's layout, nd_af_layout.h / nd_af_runs_plan.h) ----
inline constexpr uint32_t kShRegs = 12;                      // R: c0..c11 of bank 0 (VS) only (refused otherwise)
inline constexpr uint32_t kShRecBytes = kShRegs * 16;        // 192
inline constexpr uint32_t kShWinPrefix = 4096;               // [0, 4096) the window's first member's VS bank
inline constexpr uint32_t kShWinHeader = 4096;               // [4096, 4112) uvec4 {nwin - 1, 0, 0, 0}
inline constexpr uint32_t kShWinRecords = 4112;              // record q at 4112 + q * 192
inline constexpr uint32_t kShWinRange = 65536;               // binding 0's descriptor range (kNdAfRingWindowBytes)
inline constexpr uint32_t kShWinCap = (kShWinRange - kShWinRecords) / kShRecBytes;  // 319 = NdAfWindowCap(12)
inline constexpr uint64_t kShBufStarts = 2ull << 20;         // window starts lie in [0, 2 MiB] of a slot's buffer
inline constexpr uint64_t kShBufBytes = kShBufStarts + kShWinRange;  // + 64 KiB: every window's whole range fits
inline constexpr uint32_t kShWinAlign = 256;                 // window starts (>= minUniformBufferOffsetAlignment)
static_assert(kShWinCap == 319 && kShWinRecords + kShWinCap * kShRecBytes <= kShWinRange, "S1 window cap");

struct ShCopy {   // ring bytes -> window buffer (one vkCmdCopyBuffer region)
  uint64_t src = 0, dst = 0, size = 0;
};
struct ShFill {   // zeros (vkCmdFillBuffer; offsets and sizes are multiples of 4)
  uint64_t dst = 0, size = 0;
};
struct ShHeader {  // {value, 0, 0, 0} (vkCmdUpdateBuffer, 16 B)
  uint64_t dst = 0;
  uint32_t value = 0;
};

// One frame slot's window buffer for one recorded frame: placements and the GPU writes that fill them.
struct ShWindows {
  uint64_t cursor = 0;          // first free byte
  bool open = false;            // the last placed record's window can take more
  uint32_t start = 0, nwin = 0; // the open window
  std::vector<ShCopy> copies;
  std::vector<ShFill> fills;
  std::vector<ShHeader> headers;
  uint64_t bytes = 0, windows = 0, records = 0;  // this frame: bytes written (copies + fills + headers), windows, records
  // F1: the open window's first member's VS bank (its prefix [0, first_copied) is that bank, zeros after)
  uint32_t first_off = 0, first_bytes = 0, first_copied = 0;
  bool opened = false;  // the last Place opened a window (fresh, chunk or the first of the frame)
  void FrameBegin() {
    cursor = 0;
    open = false;
    opened = false;
    first_off = first_bytes = first_copied = 0;
    start = nwin = 0;
    copies.clear();
    fills.clear();
    headers.clear();
    bytes = windows = records = 0;
  }
  bool HasWork() const { return !copies.empty() || !fills.empty() || !headers.empty(); }
  // The open window's header (its final record count). Every chain closes its window at its flush, so no later chain
  // ever reuses a prefix that is not its own bank.
  void Close() {
    if (!open) return;
    headers.push_back({uint64_t(start) + kShWinHeader, nwin - 1});
    bytes += 16;
    open = false;
  }
  // Places one record: `fresh` = the first member of a chain (a new window whose prefix is THIS member's VS bank). At
  // the cap a new window starts with this member as slot 0 (a chunk; NdAfLiveWindowContinues: slot 0 of another window).
  // `vs_off` / `vs_bytes`: the member's VS bank in the worker ring (host order, vs_bytes uploaded). false = the buffer
  // is full (nothing placed, nothing changed).
  bool Place(bool fresh, uint32_t vs_off, uint32_t vs_bytes, uint32_t& window, uint32_t& q) {
    opened = false;
    if (fresh || !open || nwin >= kShWinCap) {
      const uint64_t s = (cursor + (kShWinAlign - 1)) & ~uint64_t(kShWinAlign - 1);
      if (s > kShBufStarts) return false;
      Close();
      start = uint32_t(s);
      nwin = 0;
      open = true;
      opened = true;
      ++windows;
      // NdAfWritePrefixFrom(window, vs bank, kVertexConstantsSize): the first min(bytes, 4096) & ~3 bytes, zeros after
      const uint32_t n = std::min<uint32_t>(vs_bytes, kShWinPrefix) & ~3u;
      if (n) copies.push_back({vs_off, start, n});
      if (n < kShWinPrefix) fills.push_back({uint64_t(start) + n, kShWinPrefix - n});
      bytes += kShWinPrefix;
      first_off = vs_off;
      first_bytes = vs_bytes;
      first_copied = n;
    }
    q = nwin++;
    window = start;
    // NdAfWriteRecordFrom's VS slots c0..c11 (NdAfRegFrom limit 192): a register lies in min(bytes, 192) or is zeros
    const uint32_t r = std::min<uint32_t>(vs_bytes, kShRecBytes) / 16 * 16;
    const uint64_t at = uint64_t(start) + kShWinRecords + uint64_t(q) * kShRecBytes;
    if (r) copies.push_back({vs_off, at, r});
    if (r < kShRecBytes) fills.push_back({at + r, kShRecBytes - r});
    bytes += kShRecBytes;
    ++records;
    cursor = uint64_t(start) + kShWinRecords + uint64_t(nwin) * kShRecBytes;
    return true;
  }
};

// ---- F1: byte-enforce the banks a segment shares ----
// A member reads c0..c11 from its record, c12+ from its window's prefix (the window's first member's VS bank), the PS
// bank and the shared block at the head's offsets. The R7 masks only INFER those equal (link items 4-6); F1 compares the
// bytes the shaders can read. Register groups are nd_masks.inc's: group g = c4g..c4g+3 = bytes [64 g, 64 g + 64) of a
// bank, `read` = the shader's read-group mask (NativeShader::nd_read_groups, a superset; ~0 = unknown: every group).
inline constexpr uint64_t kShGroupsM0 = 0x7ull;  // c0..c11: the record's registers (nd_masks.inc kNdGroupsM[0])
// The groups of `read` that intersect [begin, end) are byte-equal in banks a and b (runs of read groups: one memcmp).
inline bool ShGroupsEqual(const uint8_t* a, const uint8_t* b, uint32_t begin, uint32_t end, uint64_t read) {
  if (a == b || begin >= end) return true;
  uint32_t g = begin / 64;
  while (g < 64 && g * 64 < end) {
    if (!((read >> g) & 1u)) {
      ++g;
      continue;
    }
    uint32_t h = g + 1;
    while (h < 64 && h * 64 < end && ((read >> h) & 1u)) ++h;
    const uint32_t lo = std::max(begin, g * 64), hi = std::min(end, h * 64);
    if (lo < hi && std::memcmp(a + lo, b + lo, hi - lo) != 0) return false;
    g = h;
  }
  return true;
}
// Some group of `read` intersects [begin, end).
constexpr bool ShGroupsTouch(uint32_t begin, uint32_t end, uint64_t read) {
  if (begin >= end) return false;
  for (uint32_t g = begin / 64; g < 64 && g * 64 < end; ++g)
    if ((read >> g) & 1u) return true;
  return false;
}
enum ShPfx : uint8_t { kShPfxOk, kShPfxBank, kShPfxPast };
// May a member with VS bank `m` (m_bytes uploaded) read c12+ from the open window, whose prefix holds [0, f_copied) of
// bank `f` and zeros after? kShPfxBank: a group the VS reads above c11 differs in [192, min(m_bytes, f_copied)) (the
// masks missed a write); kShPfxPast: the VS reads a group of its own upload past the prefix copy (the window has zeros
// there, the single its bytes). Either way the member takes a fresh window whose prefix is its own bank.
inline uint8_t ShVsPrefixJoin(const uint8_t* m, uint32_t m_bytes, const uint8_t* f, uint32_t f_copied,
                              uint64_t vs_read) {
  const uint64_t read = vs_read & ~kShGroupsM0;
  const uint32_t n = std::min<uint32_t>(std::min<uint32_t>(m_bytes, f_copied), kShWinPrefix);
  if (!ShGroupsEqual(m, f, kShRecBytes, n, read)) return kShPfxBank;
  if (m_bytes > f_copied &&
      ShGroupsTouch(std::max<uint32_t>(f_copied, kShRecBytes), std::min<uint32_t>(m_bytes, kShWinPrefix), read))
    return kShPfxPast;
  return kShPfxOk;
}
// May a member whose PS bank is `m` (m_bytes) draw with the head's PS bank `h` (h_bytes)? Every group the PS reads below
// min(max(m_bytes, h_bytes), limit) must be byte-equal (past one upload the ring's next bytes are compared too: never a
// wrong grant, at worst a refusal).
inline bool ShPsJoin(const uint8_t* m, uint32_t m_bytes, const uint8_t* h, uint32_t h_bytes, uint64_t ps_read,
                     uint32_t limit) {
  return ShGroupsEqual(m, h, 0, std::min<uint32_t>(std::max<uint32_t>(m_bytes, h_bytes), limit), ps_read);
}

// ---- cost item C: an exact memo (direct-mapped; a hit compares the whole key, so equal keys only) ----
// `Key` has no padding (memcmp); `Index` maps a key to a table index (any function: the comparison decides). One epoch
// per recorded frame (pointers inside a key name objects the frame pins).
template <class Key, class Val, uint32_t kEntries, class Index>
struct ShMemo {
  static_assert((kEntries & (kEntries - 1)) == 0 && std::has_unique_object_representations_v<Key>, "ShMemo key");
  struct Entry {
    Key key{};
    Val val{};
    uint64_t epoch = 0;
  };
  std::vector<Entry> entries = std::vector<Entry>(kEntries);
  uint64_t epoch = 1;
  void NewEpoch() { ++epoch; }
  const Val* Find(const Key& k) const {
    const Entry& e = entries[Index{}(k) & (kEntries - 1)];
    return e.epoch == epoch && std::memcmp(&e.key, &k, sizeof(Key)) == 0 ? &e.val : nullptr;
  }
  void Store(const Key& k, const Val& v) {
    Entry& e = entries[Index{}(k) & (kEntries - 1)];
    e.key = k;
    e.val = v;
    e.epoch = epoch;
  }
};
struct ShRestVal {  // NdSharedRest's two answers (nd_af_shared.inc): the key rest and the bytes rest
  uint64_t rest = 0, bytes_rest = 0;
};

// ---- (S1 cost round 2) ----
// W (gta4_quest_c_sh_cost bit 512): the zero fills and the window headers of a frame as ONE vkCmdCopyBuffer inside the
// slot's own buffer, past the window area: [kShStageZero, +4 KiB) stays zero (written once at creation), header i is
// staged at kShStageHdr + 16 i as {value, 0, 0, 0} by the host at the submit. The destination bytes equal the fills'
// and headers' (TestStage); the source regions never overlap a destination (they lie past kShBufBytes).
inline constexpr uint64_t kShStageZero = kShBufBytes;
inline constexpr uint64_t kShStageHdr = kShStageZero + kShWinPrefix;
inline constexpr uint32_t kShStageHeaders = 512;
inline constexpr uint64_t kShBufAlloc = kShStageHdr + uint64_t(kShStageHeaders) * 16;  // the slot buffer's size
// every window opens at an aligned start <= kShBufStarts and holds >= 1 record: at most this many windows (headers)
inline constexpr uint64_t kShMaxWindows =
    kShBufStarts / ((kShWinRecords + kShRecBytes + kShWinAlign - 1) / kShWinAlign * kShWinAlign) + 1;
static_assert(kShMaxWindows <= kShStageHeaders, "W: a staging slot per header");
// `regions` (src / dst inside the slot buffer) and the header words to stage (4 per header, at kShStageHdr + 16 i).
// false: a fill longer than the zero area or more headers than staging slots (the caller keeps the fills).
inline bool ShStageRegions(const ShWindows& w, std::vector<ShCopy>& regions, std::vector<uint32_t>& words) {
  regions.clear();
  words.clear();
  if (w.headers.size() > kShStageHeaders) return false;
  for (const ShFill& f : w.fills)
    if (f.size > kShWinPrefix) return false;
  regions.reserve(w.fills.size() + w.headers.size());
  for (const ShFill& f : w.fills) regions.push_back({kShStageZero, f.dst, f.size});
  for (size_t i = 0; i < w.headers.size(); ++i) {
    regions.push_back({kShStageHdr + 16 * uint64_t(i), w.headers[i].dst, 16});
    words.insert(words.end(), {w.headers[i].value, 0u, 0u, 0u});
  }
  return true;
}

// ---- GATHER (gta4_quest_c_sh_cost bit 16384) ----
// The frame's copy regions (ring -> window: one per record, one per window prefix) become ONE dispatch of
// quest/ndp/ndp_sh_gather.comp over an op table (one 16-B op per region, in the regions' order); the zero fills and the
// headers are written by the host straight into the slot's mapped window buffer at the submit (ShGatherHostWrites). The
// destinations of all three are pairwise disjoint (ShWindows: prefix [s, s + 4096), header [s + 4096, s + 4112), records
// from s + 4112; a fill is the tail of its region), so the host writes race no GPU write, and every byte equals the copy
// path's: the shader moves uint words (no float), and the host refuses an op that breaks the shader's preconditions
// (ShGatherOps; that frame takes the copies, counted). Host proof: ndp_sh_tests TestGather (model == copies byte for
// byte, the control caught); PC GPU: quest/ndp/tests/run_ndp_sh_gather_gpu.sh.
inline constexpr uint32_t kShGaLanes = 64;                          // ndp_sh_gather.comp local_size_x
inline constexpr uint32_t kShGaIters = 16;                          // its fixed loop (no bound from GPU data)
inline constexpr uint32_t kShGaMaxWords = kShGaLanes * kShGaIters;  // 1024 words: an op is at most a prefix
static_assert(kShGaMaxWords * 4 == kShWinPrefix && kShRecBytes <= kShWinPrefix, "GATHER: an op covers a prefix");
// at most one region per record and one per window prefix (records: kShRecBytes apart inside kShBufBytes)
inline constexpr uint64_t kShGaMaxOps = 12288;
static_assert(kShBufBytes / kShRecBytes + kShMaxWindows <= kShGaMaxOps && kShGaMaxOps <= 65535,
              "GATHER: the table holds every frame's regions; one workgroup per op fits a dispatch's x count");
struct ShGaOp {  // ndp_sh_gather.comp GaOp (std430, 16 B)
  uint32_t src = 0, dst = 0, words = 0, pad = 0;  // ring byte offset, window-buffer byte offset, 32-bit words
};
static_assert(sizeof(ShGaOp) == 16, "ndp_sh_gather.comp GaOp");
inline constexpr uint64_t kShGaTableBytes = kShGaMaxOps * sizeof(ShGaOp);  // one per frame slot
inline constexpr uint32_t kShGaShift = 16;            // the gather control (gta4_quest_c_ocl_nc 6): src + one register
// a gather dispatch over 8 ms of GPU (gcull's kNdGcTripNs, the same pre-command buffer; expected ~20-50 us): copies for
// the session
inline constexpr uint64_t kShGaTripNs = 8000000;
inline constexpr uint32_t kShGaCheckEvery = 16;       // every 16th gather frame checks 1 op in 16 (rotating)
inline constexpr uint32_t kShGaCheckEveryDiag = 4;    // with gta4_quest_c_sh_diag 1: every 4th frame, every op
// The op table of `copies` (ring_bytes: the worker ring's capacity). kShGaFbCount = every region is gatherable; else the
// frame's reason (size before alignment before range, then the table's capacity) and `bad` += the regions that break
// the shader's preconditions (size / alignment: the plan's must-zero g_unal).
inline uint8_t ShGatherOps(const std::vector<ShCopy>& copies, uint64_t ring_bytes, std::vector<ShGaOp>& ops,
                           uint64_t& bad) {
  ops.clear();
  uint8_t why = kShGaFbCount;
  for (const ShCopy& c : copies) {
    uint8_t w = kShGaFbCount;
    if (!c.size || c.size > kShWinPrefix) w = kShGaFbSize;
    else if (((c.src | c.dst | c.size) & 3u) != 0) w = kShGaFbUnal;
    else if (c.src + c.size > ring_bytes || c.src + c.size > (1ull << 32) || c.dst + c.size > kShBufBytes)
      w = kShGaFbRange;
    if (w == kShGaFbSize || w == kShGaFbUnal) ++bad;
    if (why == kShGaFbCount) why = w;
  }
  if (why == kShGaFbCount && copies.size() > kShGaMaxOps) why = kShGaFbOps;
  if (why != kShGaFbCount) return why;
  ops.reserve(copies.size());
  for (const ShCopy& c : copies) ops.push_back({uint32_t(c.src), uint32_t(c.dst), uint32_t(c.size / 4), 0u});
  return kShGaFbCount;
}
// ndp_sh_gather.comp on the host, word for word: workgroup i = op i; lane l of iteration k moves word k * 64 + l while it
// is below min(words, 1024). (Workgroups run in any order on the GPU: the destinations are disjoint, TestGather.)
inline void ShGatherModel(const ShGaOp* ops, uint32_t op_count, const uint8_t* src, uint8_t* dst) {
  for (uint32_t i = 0; i < op_count; ++i) {
    const ShGaOp op = ops[i];
    const uint32_t n = std::min<uint32_t>(op.words, kShGaMaxWords);
    for (uint32_t k = 0; k < kShGaIters; ++k)
      for (uint32_t l = 0; l < kShGaLanes; ++l) {
        const uint32_t w = k * kShGaLanes + l;
        if (w >= n) continue;
        uint32_t v;
        std::memcpy(&v, src + op.src + uint64_t(w) * 4, 4);
        std::memcpy(dst + op.dst + uint64_t(w) * 4, &v, 4);
      }
  }
}
// The host's part with GATHER (plan #2 folded in): the zero fills and the headers {nwin - 1, 0, 0, 0} straight into the
// slot's mapped window buffer (`window` = its first byte). Returns the bytes written.
inline uint64_t ShGatherHostWrites(const ShWindows& w, uint8_t* window) {
  uint64_t bytes = 0;
  for (const ShFill& f : w.fills) {
    std::memset(window + f.dst, 0, size_t(f.size));
    bytes += f.size;
  }
  for (const ShHeader& h : w.headers) {
    const uint32_t header[4] = {h.value, 0u, 0u, 0u};
    std::memcpy(window + h.dst, header, sizeof(header));
    bytes += sizeof(header);
  }
  return bytes;
}
// The gather control: a record region whose source shifted by one register stays inside the ring and reads other
// bytes (else it would write the same bytes: vacuous, not shifted).
inline bool ShGatherShiftable(const ShCopy& c, const uint8_t* ring, uint64_t ring_bytes) {
  return c.size && c.src + kShGaShift + c.size <= ring_bytes &&
         std::memcmp(ring + c.src, ring + c.src + kShGaShift, size_t(c.size)) != 0;
}
// The byte check: gather frame number `n` (counted per gather frame) is a check frame every kShGaCheckEvery-th (every
// kShGaCheckEveryDiag-th with the diag); on it op i is checked when i is the frame's rotation class (every op with the
// diag). The fills and headers of a check frame and every shifted op of the control are always checked.
constexpr bool ShGaCheckFrame(uint64_t n, bool diag) {
  return n % (diag ? kShGaCheckEveryDiag : kShGaCheckEvery) == 0;
}
constexpr bool ShGaChecked(uint32_t i, uint64_t rot, bool diag) {
  return diag || i % kShGaCheckEvery == rot % kShGaCheckEvery;
}
// the same on a frame of `ops` ops -- a frame too small for its rotation class (ops <= rot % 16: no index has that
// class) checks op rot % ops instead, so every check frame with ops re-reads >= 1 gathered op (ga_chk_ops counts
// those apart from the host-written fills / headers).
constexpr bool ShGaChecked(uint32_t i, uint64_t rot, bool diag, uint32_t ops) {
  return ShGaChecked(i, rot, diag) || (ops && ops <= rot % kShGaCheckEvery && i == rot % ops);
}
// a frame slot's last gather buffer is read back (its timestamps, its byte check) only once it reached vkQueueSubmit. A
// buffer that ended (Commit, NdpShRecordCommitted) but whose frame returned before its submit (GS: Attach / fence /
// ring prepare / vkQueueSubmit failed) never ran: its queries hold an older frame's results and its gathered ranges an
// older frame's bytes. Submitted(a, b) (after a successful vkQueueSubmit of the command buffers a, b) marks the
// committed slot only when its buffer (`token`, the pre-command buffer's handle) is one of them; the next frame's latch
// reports a committed slot that never submitted (FrameLatch: its readback is dropped, counted ga_unsub); Take (the
// slot's next record) answers whether its last committed buffer was submitted.
enum ShGaPhase : uint8_t { kShGaIdle, kShGaCommitted, kShGaSubmitted };
struct ShGaTrack {
  std::array<uint8_t, 2> phase{};  // per frame slot
  uint32_t commit_slot = UINT32_MAX;  // the slot this frame committed (until its submit or the next latch)
  uint64_t commit_token = 0;          // ... its command buffer
  void Commit(uint32_t slot, uint64_t token) {
    if (slot >= 2 || !token) return;
    phase[slot] = kShGaCommitted;
    commit_slot = slot;
    commit_token = token;
  }
  void Submitted(uint64_t a, uint64_t b) {
    if (commit_slot >= 2 || (commit_token != a && commit_token != b)) return;  // (not this submission's buffer)
    if (phase[commit_slot] == kShGaCommitted) phase[commit_slot] = kShGaSubmitted;
    commit_slot = UINT32_MAX;
    commit_token = 0;
  }
  // The next frame's latch: the slot committed by the last frame that never submitted (UINT32_MAX: none).
  uint32_t FrameLatch() {
    const uint32_t slot = commit_slot;
    commit_slot = UINT32_MAX;
    commit_token = 0;
    if (slot >= 2 || phase[slot] != kShGaCommitted) return UINT32_MAX;
    phase[slot] = kShGaIdle;
    return slot;
  }
  // The slot's next record: true = its last committed buffer was submitted (read it back); the slot is idle after.
  bool Take(uint32_t slot) {
    if (slot >= 2) return false;
    const bool submitted = phase[slot] == kShGaSubmitted;
    phase[slot] = kShGaIdle;
    if (commit_slot == slot) {
      commit_slot = UINT32_MAX;
      commit_token = 0;
    }
    return submitted;
  }
};

// M (bit 2048): NdAfPositionOfKey's first branch (nd_af_member.inc: the previous member's block, position prev_j + 1)
// on the block the chain already holds -- the same element of the cache's map (blocks are erased only at a frame's
// begin / end: NdAfDropPending, NdAfEndFrame, NdAfRetireAll; an insertion never moves an element), so the same answer.
inline bool ShNextInBlock(const std::vector<uint64_t>& keys, uint32_t prev_j, uint64_t key) {
  return prev_j + 1 < keys.size() && keys[prev_j + 1] == key;
}

// L (bit 128): the peek. May the native `n` (the next of the carrier visit; null: none) continue a chain whose head is
// the single `s`? kShPkCount = maybe (the head is captured as before). Any other value is a reason NdpShTryDefer would
// refuse `n` for sure: absent (the carrier visit ends: its flush ends the chain), gap (Continues: not the next record),
// ring (`n` has no ring constants of this recording: ring_ok fails), tex (kFlagTexBind / kFlagVsTex), and link item 2
// (core: NdFactsCoreHashOf mixes the VS / PS hashes, the declaration content hash and the primitive): another VS / PS
// object (one object per shader hash and registry generation; equal hashes in two objects only cost the merge: the
// 1-of-16 probe counts it as peek_bad), another primitive, another declaration content hash (0 = unknown: no verdict).
// `ring_serial`: the recording's ring serial.
inline uint8_t ShPeekOf(const NdpDraw& s, const NdpDraw* n, uint64_t s_decl, uint64_t n_decl, uint32_t ring_serial) {
  if (!n) return kShPkAbsent;
  if (n->slot != s.slot || n->lean_frame != s.lean_frame || n->record != s.record + 1) return kShPkGap;
  if (!(n->flags & kFlagRing) || !n->vs_off || !n->ps_off || n->ring_serial != ring_serial) return kShPkRing;
  if (n->flags & (kFlagTexBind | kFlagVsTex)) return kShPkTex;
  if (n->vs != s.vs) return kShPkVs;
  if (n->ps != s.ps) return kShPkPs;
  if (n->prim != s.prim) return kShPkPrim;
  if (s_decl && n_decl && s_decl != n_decl) return kShPkDecl;
  return kShPkCount;
}
// The why NdpShTryDefer reports for the native after a peeked single (its refusal names the peek's reason; the parts of
// link item 2 are `lone`, a non-list primitive `cls` as the class test would). `list` = the next native is a list.
constexpr uint8_t ShPeekWhy(uint8_t peek, bool next_is_list) {
  return peek == kShPkGap    ? uint8_t(kShWhyRecGap)
         : peek == kShPkRing ? uint8_t(kShWhyRing)
         : peek == kShPkTex  ? uint8_t(kShWhyTex)
         : peek == kShPkAbsent ? uint8_t(kShWhyHead)
         : peek == kShPkPrim && !next_is_list ? uint8_t(kShWhyCls)
                                              : uint8_t(kShWhyLone);
}
// the refusal of the native N after a single the peek kept from heading for a core part (`lone`). NdpShTryDefer
// replays its own tests that come before link item 2, in its order: ring constants, textures, the run class and the
// draw checks (cls), the target (link item 1, counted in link[target]); only a native that passes them is `lone` --
// the very native the reference arm (the single heads) refuses at link item 2 (core).
constexpr uint8_t ShPeekedNextWhy(bool ring_ok, bool tex, bool cls_shadow, bool draw_ok, bool target_same) {
  return !ring_ok              ? uint8_t(kShWhyRing)
         : tex                 ? uint8_t(kShWhyTex)
         : !cls_shadow || !draw_ok ? uint8_t(kShWhyCls)
         : !target_same        ? uint8_t(kShWhyLink)
                               : uint8_t(kShWhyLone);
}
// the gates of NdpShBeforeSingle with L on. The peek (and its 1-of-16 probe, its feed skip) only for a single that may
// head a chain (ring, untextured, the shadow class); A2 only for a single the feed computes facts for (its run class is
// not None: NdAfBlockBeforeDraw ends the run before any facts otherwise).
constexpr bool ShPeekGate(uint32_t cost, bool single_ok) { return (cost & kShCostL) && single_ok; }
constexpr bool ShA2Gate(uint32_t cost, bool pre_facts, bool cls_none) {
  return (cost & kShCostL) && !pre_facts && !cls_none;
}
// NdpShRecordInto's counters, staged until its pre-command buffer ended (NdpShRecordCommitted: CommitTo) and dropped
// when it never did (NdpShCopiesLost: Lose) -- copy_bytes / windows, and the W frames / regions, the frames with
// window work (rec_frames), W's wanted frames and the call's time. GATHER's frame counters too (wanted, done with its
// ops / words / host bytes / shifted ops, the fallback reason, the regions that broke a precondition, a voided
// control, the call's time on a gather frame).
struct ShRecStage {
  uint64_t bytes = 0, windows = 0, w_regions = 0, ns = 0;
  bool recorded = false, w_want = false, w_done = false, timed = false;
  bool ga_want = false, ga_done = false, ga_nc_void = false;
  uint8_t ga_fb = kShGaFbCount;  // a wanted frame's fallback (kShGaFbCount: none)
  uint64_t ga_ops = 0, ga_words = 0, ga_host_bytes = 0, ga_unal = 0, ga_nc_ops = 0;
  void CommitTo(LiveS& ls) {
    ls.copy_bytes += bytes;
    ls.windows += windows;
    if (recorded) ++ls.r2.rec_frames;
    if (w_want) ++ls.r2.w_want;
    if (w_done) {
      ++ls.r2.w_frames;
      ls.r2.w_regions += w_regions;
    }
    if (timed) {
      ls.r2.rec_ns += ns;
      ++ls.r2.rec_timed;
    }
    if (ga_want) ++ls.r2.ga_want;
    if (ga_fb < kShGaFbCount) ++ls.r2.ga_fb[ga_fb];
    ls.r2.ga_unal += ga_unal;
    if (ga_nc_void) ++ls.r2.ga_nc_void;
    if (ga_done) {
      ++ls.r2.ga_frames;
      ls.r2.ga_ops += ga_ops;
      ls.r2.ga_words += ga_words;
      ls.r2.ga_host_bytes += ga_host_bytes;
      ls.r2.ga_nc_ops += ga_nc_ops;
      if (timed) {
        ls.r2.ga_rec_ns += ns;
        ++ls.r2.ga_rec_timed;
      }
    }
    *this = ShRecStage{};
  }
  void Lose() { *this = ShRecStage{}; }
};

// D-core (gta4_quest_c_sh_diag bit 2): NdFactsCoreHashOf's inputs (nd_masks.inc) split into the parts a refusal names.
// Every field NdFixedHashWithoutRefs mixes is in exactly one part (run_ndp_tests.sh compares the two field lists), so
// equal parts give equal cores and a differing core has a differing part (`none` otherwise: must 0).
struct ShCoreParts {
  std::array<uint64_t, kShCpNone> part{};
  bool valid = false;
};
constexpr uint64_t ShPartMix(uint64_t h, uint64_t v) {
  h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
  return h * 0xBF58476D1CE4E5B9ull;
}
template <class Streams, class StrideOf, class Fixed>
ShCoreParts ShCorePartsOf(uint64_t declaration_hash, const Streams& streams, StrideOf stride_of, const Fixed& f,
                          uint64_t vs_hash, uint64_t ps_hash, uint32_t prim) {
  ShCoreParts p;
  p.valid = true;
  p.part[kShCpVs] = vs_hash;
  p.part[kShCpPs] = ps_hash;
  p.part[kShCpDecl] = declaration_hash;
  uint64_t h = 0x57;
  for (const auto& stream : streams) h = ShPartMix(h, stride_of(stream));
  p.part[kShCpStride] = h;
  p.part[kShCpPrim] = prim;
  const auto mix = [](std::initializer_list<uint32_t> values) {
    uint64_t x = 0x1F;
    for (const uint32_t v : values) x = ShPartMix(x, v);
    return x;
  };
  p.part[kShCpCull] = mix({f.cull_mode});
  p.part[kShCpVpSc] = mix({f.viewport_bits[0], f.viewport_bits[1], f.viewport_bits[2], f.viewport_bits[3],
                           f.viewport_bits[4], f.viewport_bits[5], uint32_t(f.scissor[0]), uint32_t(f.scissor[1]),
                           uint32_t(f.scissor[2]), uint32_t(f.scissor[3]), f.scissor_enable});
  p.part[kShCpBias] = mix({f.slope_scaled_depth_bias_bits, f.depth_bias_bits,
                           uint32_t(f.depth_bias_enable) | uint32_t(f.depth_bias_representable) << 1,
                           f.depth_clamp_enable});
  p.part[kShCpDepth] = mix({f.depth_enable, f.depth_function, f.depth_write_enable});
  p.part[kShCpStencil] = mix({f.stencil_enable, f.two_sided_stencil, f.stencil_fail, f.stencil_depth_fail,
                              f.stencil_pass, f.stencil_function, f.stencil_mask, f.stencil_write_mask,
                              f.back_stencil_mask, f.back_stencil_write_mask, f.ccw_stencil_fail,
                              f.ccw_stencil_depth_fail, f.ccw_stencil_pass, f.ccw_stencil_function});
  p.part[kShCpBlend] = mix({f.blend_enable, f.blend_controls[0], f.blend_controls[1], f.blend_controls[2],
                            f.blend_controls[3], f.source_blend, f.destination_blend, f.blend_operation,
                            f.source_blend_alpha, f.destination_blend_alpha, f.blend_operation_alpha,
                            std::bit_cast<uint32_t>(f.blend_constants[0]), std::bit_cast<uint32_t>(f.blend_constants[1]),
                            std::bit_cast<uint32_t>(f.blend_constants[2]), std::bit_cast<uint32_t>(f.blend_constants[3]),
                            f.color_write_mask});
  p.part[kShCpOther] = mix({f.clip_control, f.user_clip_plane_enable_mask, f.clip_plane_bits[0], f.clip_plane_bits[1],
                            f.clip_plane_bits[2], f.clip_plane_bits[3], f.negative_one_to_one_clip_space,
                            f.polygon_mode, f.alpha_test_enable, f.alpha_function,
                            std::bit_cast<uint32_t>(f.alpha_reference), f.alpha_to_mask_enable, f.alpha_to_mask,
                            f.sample_mask});
  return p;
}
// The first differing part (kShCpNone: all equal or either side unknown).
inline uint8_t ShCoreWhyOf(const ShCoreParts& a, const ShCoreParts& b) {
  if (!a.valid || !b.valid) return kShCpNone;
  for (uint8_t i = 0; i < kShCpNone; ++i)
    if (a.part[i] != b.part[i]) return i;
  return kShCpNone;
}
// L1's candidate (analysis): the cores differ only in the declaration and / or the strides.
inline bool ShCoreDeclOnly(const ShCoreParts& a, const ShCoreParts& b) {
  if (!a.valid || !b.valid) return false;
  bool differs = false;
  for (uint8_t i = 0; i < kShCpNone; ++i) {
    if (a.part[i] == b.part[i]) continue;
    if (i != kShCpDecl && i != kShCpStride) return false;
    differs = true;
  }
  return differs;
}

// ---- the R7 masks' continuity (lean_builder.inc QuestLeanExpandRecord's nd_follows, the worker's NdpLiveAppend) ----
// A record's NdCmd masks are relative to the device's previous record; the expansion withholds them after a gap. The
// recorder sees every native of a carrier (stale and skipped ones included) and the opener before them.
struct ShRec {
  bool valid = false;
  uint8_t slot = 0;
  uint32_t frame = 0, record = 0;
};
constexpr bool ShRecFollows(const ShRec& prev, uint8_t slot, uint32_t frame, uint32_t record) {
  return record == 0 || (prev.valid && prev.slot == slot && prev.frame == frame && prev.record + 1 == record);
}

// ---- one chain: a head (single) and its deferred members ----
struct ShMember {
  uint32_t ndp = 0;               // native list index (UINT32_MAX: none)
  uint64_t block = 0;
  uint32_t j = 0, window = 0, q = 0, ibase = 0, icount = 0;
  std::array<uint32_t, 6> stencil{};
  uint8_t dflags = 0;             // D6 (gta4_quest_c_sh_diag, O-CL B only): ShDiagFlag bits of this member
  // the member pipeline it is drawn with (a VkPipeline's identity; 0 = the head's, s.member) and its stock pipeline
  // (0 = the head's), and how it joined (ShLFlag)
  uint64_t pipe = 0, stock = 0;
  uint8_t lflags = 0;
  bool ga_shift = false;          // the gather control writes this (B) member's record shifted (kShNegGather)
};
// how a member joined through L1 / L4 (ShMember::lflags)
enum ShLFlag : uint8_t {
  kShLfLink = 1,  // link item 2 converted (its core differs from the chain last's only in the declaration / strides)
  kShLfL1 = 2,    // its stock pipeline is not the head's; drawn with the head's member pipeline, proven equivalent
  kShLfL4 = 4,    // ... drawn with its own member pipeline
};
struct ShChain {
  bool head = false;              // a captured head whose binds are the command buffer's
  bool head_used = false;         // ... that got >= 1 member (or went into its own segment)
  bool head_in_seg = false;       // S1: the head is member 0
  uint32_t last_ndp = UINT32_MAX; // the chain's last element (head or member)
  ShRec last{};                   // ... its record
  std::vector<ShMember> members;
  bool Pending() const { return !members.empty(); }
  // A new head (a single drew with its binds captured): nothing may be pending (the caller flushed before its draw).
  void StartHead(uint32_t ndp, const ShRec& rec) {
    head = true;
    head_used = false;
    head_in_seg = false;
    last_ndp = ndp;
    last = rec;
    members.clear();
  }
  // The chain cannot continue (a flush reset the state cache, a non-member emitted, the carrier ended).
  void End() {
    head = false;
    head_in_seg = false;
    last_ndp = UINT32_MAX;
    last = ShRec{};
  }
  // Why the native `ndp` with record `rec` cannot be the chain's next member before any of its own facts are read
  // (kShWhyCount: it may): no head, not the very next native (anything between broke the chain: a skipped, dropped,
  // stale or target-less native emitted nothing, but the masks of this one are relative to that one), or not the next
  // record of the same arena slot and lean frame (the masks would be relative to another record).
  uint8_t Continues(uint32_t ndp, const ShRec& rec) const {
    if (!head || last_ndp == UINT32_MAX || ndp != last_ndp + 1) return kShWhyHead;
    if (!last.valid || !rec.valid || rec.slot != last.slot || rec.frame != last.frame || rec.record != last.record + 1)
      return kShWhyRecGap;
    return kShWhyCount;
  }
  void Append(const ShMember& m, const ShRec& rec) {
    members.push_back(m);
    head_used = true;
    last_ndp = m.ndp;
    last = rec;
  }
};

// The negative control of an S1 O-CL sample (gta4_quest_c_ocl_nc): 2 = k shifted one slot (NdAfNegControl neg 1),
// 3 = the LARGEST member (most indices; ties the last) of each segment of 2+ not drawn (NdAfEmitSegments neg 3; was the
// last member, neg 2, whose small casters can hide below the others' depth);
// 5 = the S1 L-fetch control (the largest L1 / L4 member of each segment holding one drawn through its block's vertex
// binding shifted by one dword -- a wrong vertex input as L1 / L4 could produce; NdAfEmitSegmentRange neg 5 =
// kNdAfNegFetch); 6 (kNcShGather; was 5 on its branch, renumbered) = kShNegGather -- NOT an NdAfNegControl /
// NdAfEmitSegmentRange value (1, 2, 3, 5): NdpShFlush draws B's segments unchanged (neg 0) and counts the segments with
// a member whose record the gather writes shifted (ShMember::ga_shift); anything else: none.
inline constexpr uint32_t kShNegGather = 6;
constexpr uint32_t ShNegOf(uint32_t ocl_nc) {
  return ocl_nc == 2 ? 1u : ocl_nc == 3 ? 3u : ocl_nc == 5 ? 5u : ocl_nc == kNcShGather ? kShNegGather : 0u;
}

// a flush's chain counts on c1sh `heads` only when it drew >= 1 DEFERRED member -- with S1 the head is member 0
// (head_in_seg), so a head-only segment (1 member, the head itself) merged nothing: it counts in runs / head_seg,
// never in heads.
constexpr bool ShHeadMerged(uint64_t members, bool head_in_seg) { return members > (head_in_seg ? 1u : 0u); }

// ---- (S1 cost round 3: L1 / L4) ---- Every `core`
// refusal differs from the chain's last element only in the vertex declaration / strides (core_m == decl refusals, 112
// per S1 trough frame). Both conversions treat link item 2 as passed when the core WITHOUT the vertex fields
// (NdFactsCoreHashOf with declaration 0 and no stream: the VS, PS, fixed state without refs, primitive) equals the
// chain's -- constant over a chain (a member joins only with it equal). What such a member's single would draw with is
// its own stock pipeline, so the pipeline item decides how it is drawn:
//   L1 (cost bit 4096): with the HEAD's member pipeline, when that is the member's own member pipeline up to object
//      identity: the two stock pipeline keys (GetOrCreatePipeline's NativePipelineKey) are equal outside
//      vertex_declaration_hash / vertex_strides, and the member vertex input states -- GetOrCreatePipeline's own build
//      (BuildNativeVertexInput) through the compact transform the member pipelines get (NdAfShPipelineSpan) plus the ID
//      binding -- are equal word for word (ShViWords). Then both member pipelines have the same create info, and the
//      head's fetches from the member's block exactly the bytes the member's own fetches (host model: TestL).
//   L4 (cost bit 8192): with its OWN member pipeline (its stock pipeline's ready R = 12 shadow-family entry, as a head's
//      capture requires), bound at the flush where the members' pipeline changes. Every member pipeline is created on
//      nd_pipeline_layout_ with the same seven dynamic states, so sets 0..2, push constants and the dynamic state stay
//      valid across the bind (Vulkan pipeline-layout compatibility; dynamic state persists across pipelines that
//      declare it dynamic). A foreign single (X X Y X: Y's declaration differs) no longer ends the chain: the chain
//      resumes over it (D-core's rejoin candidates).
// The member vertex input state in canonical words: per binding (binding, stride, input rate), then per attribute
// (location, binding, format, offset), in the create info's order. Equal words = the same Vulkan vertex input state.
template <class Binding, class Attribute>
std::vector<uint32_t> ShViWords(const std::vector<Binding>& bindings, const std::vector<Attribute>& attributes) {
  std::vector<uint32_t> w;
  w.reserve(2 + 3 * bindings.size() + 4 * attributes.size());
  w.push_back(uint32_t(bindings.size()));
  for (const Binding& b : bindings) w.insert(w.end(), {uint32_t(b.binding), uint32_t(b.stride), uint32_t(b.inputRate)});
  w.push_back(uint32_t(attributes.size()));
  for (const Attribute& a : attributes)
    w.insert(w.end(), {uint32_t(a.location), uint32_t(a.binding), uint32_t(a.format), uint32_t(a.offset)});
  return w;
}
// Interned vertex input states: equal ids <=> equal words (exact; 0 = none, never equal to anything by the callers).
struct ShViIntern {
  std::vector<std::vector<uint32_t>> words;  // id - 1 -> words
  std::vector<std::pair<uint64_t, uint32_t>> index;  // (hash, id), sorted by hash
  static uint64_t Hash(const std::vector<uint32_t>& w) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (const uint32_t v : w) h = (h ^ v) * 0x100000001B3ull;
    return h;
  }
  uint32_t Of(const std::vector<uint32_t>& w) {
    const uint64_t h = Hash(w);
    auto it = std::lower_bound(index.begin(), index.end(), std::make_pair(h, 0u));
    for (auto j = it; j != index.end() && j->first == h; ++j)
      if (words[j->second - 1] == w) return j->second;
    words.push_back(w);
    const uint32_t id = uint32_t(words.size());
    index.insert(it, {h, id});
    return id;
  }
};
// The pipeline item of an L conversion (a member whose stock pipeline is not the head's). `l1_equiv`: L1's two proofs
// held (keys equal outside the vertex fields, equal member vertex input); `l1_why`: which failed (kShLwKey / kShLwVi);
// `entry_ok`: its own stock pipeline's member entry is a ready R = 12 shadow family. kind = kShLfL1 / kShLfL4 / 0 (then
// `why`: L4's reason when L4 is on, else L1's; plain first).
struct ShLPick {
  uint8_t kind = 0;
  uint8_t why = kShLwCount;
};
constexpr ShLPick ShLPickOf(uint32_t cost, bool plain, bool l1_equiv, uint8_t l1_why, bool entry_ok) {
  if (!(cost & (kShCostL1 | kShCostL4))) return {0, kShLwCount};
  if (!plain) return {0, kShLwPlain};
  if ((cost & kShCostL1) && l1_equiv) return {kShLfL1, kShLwCount};
  if ((cost & kShCostL4) && entry_ok) return {kShLfL4, kShLwCount};
  return {0, (cost & kShCostL4) ? uint8_t(kShLwEntry) : l1_why};
}
// The peek (bit 128) names another declaration content hash as a reason the next native cannot continue -- not with L1
// / L4 on, where it can: the caller passes no declaration hashes then (ShPeekOf's 0 = unknown: no verdict).
constexpr bool ShPeekDecl(uint32_t cost) { return !(cost & (kShCostL1 | kShCostL4)); }
// The flush (L4): no segment spans two member pipelines -- a segment of NdAfLiveSegments whose members' `pipe` changes
// is split there (each part: its members' index range, the same first instance: k = j + firstInstance - 65536 holds for
// every member of the original). `Seg` / `Mem`: nd_af_member_plan.h's NdAfLiveSegment / NdAfLiveMember.
// (`out` is the caller's scratch -- NdpSh::f_split -- so a multi flush allocates nothing once warm; it is cleared here
// and swapped with `segs`.)
template <class Seg, class Mem>
void ShSplitByPipe(std::vector<Seg>& segs, const std::vector<Mem>& members, const std::vector<uint64_t>& pipe,
                   std::vector<Seg>& out) {
  out.clear();
  out.reserve(segs.size() + 4);
  for (const Seg& s : segs) {
    uint32_t b = s.begin;
    for (uint32_t i = s.begin + 1; i <= s.end; ++i) {
      if (i < s.end && pipe[i] == pipe[i - 1]) continue;
      Seg p = s;
      p.begin = b;
      p.end = i;
      p.first_index = members[b].ibase;
      p.index_count = 0;
      for (uint32_t k = b; k < i; ++k) p.index_count += members[k].icount;
      out.push_back(p);
      b = i;
    }
  }
  segs.swap(out);
}
template <class Seg, class Mem>
void ShSplitByPipe(std::vector<Seg>& segs, const std::vector<Mem>& members, const std::vector<uint64_t>& pipe) {
  std::vector<Seg> out;
  ShSplitByPipe(segs, members, pipe, out);
}
// each member's segment BEFORE the L4 split (the drop control's small-sample bound counts changed pre-split segments,
// so the judged population does not depend on the L bits): pre[i] = the index of the segment of `segs`
// (NdAfLiveSegments' list) holding member i.
template <class Seg>
void ShPreSegOf(const std::vector<Seg>& segs, std::vector<uint32_t>& pre) {
  pre.clear();
  for (uint32_t k = 0; k < segs.size(); ++k)
    for (uint32_t i = segs[k].begin; i < segs[k].end; ++i) pre.push_back(k);
}
// the S1 L-fetch control's victim (gta4_quest_c_ocl_nc 5, NdAfEmitSegmentRange neg 5): of the segment's L1 / L4
// members (lflags & (kShLfL1 | kShLfL4)) the one with the most indices (ties: the last of them, as NdAfNegVictim);
// UINT32_MAX = the segment holds none (not injected).
template <class Seg, class Mem>
uint32_t ShNegFetchVictim(const std::vector<Mem>& members, const std::vector<uint8_t>& lflags, const Seg& seg) {
  uint32_t v = UINT32_MAX;
  for (uint32_t i = seg.begin; i < seg.end && i < lflags.size() && i < members.size(); ++i)
    if ((lflags[i] & (kShLfL1 | kShLfL4)) && (v == UINT32_MAX || members[i].icount >= members[v].icount)) v = i;
  return v;
}
// the L kinds a control changed in one segment -- the k shift (victim UINT32_MAX) every member's, a drop / a shifted
// fetch only the victim's. Bit kShLfL1 / kShLfL4 set = an L1 / L4 member changed.
template <class Seg>
uint8_t ShNegLKinds(const std::vector<uint8_t>& lflags, const Seg& seg, uint32_t victim) {
  uint8_t k = 0;
  if (victim != UINT32_MAX) return victim < lflags.size() ? uint8_t(lflags[victim] & (kShLfL1 | kShLfL4)) : uint8_t(0);
  for (uint32_t i = seg.begin; i < seg.end && i < lflags.size(); ++i) k |= lflags[i] & (kShLfL1 | kShLfL4);
  return k;
}
// the L kinds the gather control (kShNegGather, gta4_quest_c_ocl_nc 6) changed in one segment -- only the members whose
// record the gather shifted (`marks[i]` != 0: NdpSh::f_ga, ShMember::ga_shift; NdpShGaMark skips a vacuous record),
// never every member of the segment as the k shift (an unshifted L1 member sharing pipe 0 with a shifted plain member
// is not changed: the changed members only).
template <class Seg>
uint8_t ShNegGaLKinds(const std::vector<uint8_t>& lflags, const std::vector<uint8_t>& marks, const Seg& seg) {
  uint8_t k = 0;
  for (uint32_t i = seg.begin; i < seg.end && i < lflags.size() && i < marks.size(); ++i)
    if (marks[i]) k |= lflags[i] & (kShLfL1 | kShLfL4);
  return k;
}
// what B's control changed in one flush (NdpShFlush's Emit::NegAppliedSeg) -- changed segments, of them distinct
// pre-split segments (F1: `pre` = ShPreSegOf; null = no split, each segment its own), and the changed L
// members: any kind / L1 / L4 (F2 / F6: ShNegLKinds; `lflags` null = no L member in the flush). `ga` (the gather
// control only): the members whose record the gather shifted -- the L kinds of those only (ShNegGaLKinds; `victim` is
// then ignored).
struct ShNegTally {
  uint64_t segs = 0, psegs = 0, l = 0, l1 = 0, l4 = 0;
  uint32_t last_pre = UINT32_MAX;
  template <class Seg>
  void Note(const Seg& seg, uint32_t victim, const std::vector<uint8_t>* lflags, const std::vector<uint32_t>* pre,
            const std::vector<uint8_t>* ga = nullptr) {
    ++segs;
    if (!pre || seg.begin >= pre->size()) {
      ++psegs;
      last_pre = UINT32_MAX;
    } else if ((*pre)[seg.begin] != last_pre) {
      ++psegs;
      last_pre = (*pre)[seg.begin];
    }
    if (!lflags) return;
    const uint8_t k = ga ? ShNegGaLKinds(*lflags, *ga, seg) : ShNegLKinds(*lflags, seg, victim);
    l += k != 0;
    l1 += (k & kShLfL1) != 0;
    l4 += (k & kShLfL4) != 0;
  }
};

// ---- diagnostics (gta4_quest_c_sh_diag 1): one O-CL sample's B
// on an S1 frame, printed on its c1live-ocl line (D1-D5, D8) and, on a DIFF, as c1sh-seg lines (D6) ----
enum ShDiagFlag : uint8_t {
  kShDfPfx = 1,      // D2 / F1: a fresh window because the VS bank differs from the window's first member's
  kShDfPast = 2,     // D2 / F1: a fresh window because the VS reads past that member's upload
  kShDfBlkNe = 4,    // D3: the block's GPU source changed between NoteSources and the build's submit
  kShDfBlkNew = 8,   // D3: the block was built in this submission (the pre-command buffer of this very frame)
  kShDfBlkUpl = 16,  // D3: the block's source was the upload ring (upload_buffer_ / overflow), not a persistent range
  kShDfVc = 32,      // D4: the member key read a vertex-cache range (its readiness is re-read at the submit)
  kShDfHead = 64,    // S1: the head itself (drawn inside its segment)
  kShDfL = 128,      // an L1 / L4 member (ShMember::lflags != 0)
};
struct ShDiagSeg {  // D6: one segment B issued
  uint32_t ndp = 0, members = 0, window = 0, q0 = 0, j0 = 0, index_count = 0, first_index = 0, first_instance = 0;
  uint64_t block = 0, vs_hash = 0;
  uint32_t stencil_ref = 0;  // front reference | back reference << 8
  uint8_t flags = 0;         // OR of its members' ShDiagFlag
};
inline constexpr uint32_t kShDiagSegCap = 160;  // c1sh-seg lines per DIFF sample (D6)
struct ShDiag {
  bool on = false;      // gta4_quest_c_sh_diag latched on this S1 frame (the line carries the fields below)
  bool s1b = true;      // D8: false = this sample's B ran without S1 (the parity control: B = the C-1 walk)
  uint32_t sample = 0;  // the sample's ordinal (D5 placements are matched to it)
  uint32_t members = 0, pfx_ne = 0, vsb_gt = 0, ps_ne = 0, sh_ne = 0;   // D2 (F1's actions in B)
  // D3: blk_chk / blk_ne = positions whose GPU source (the mapped bytes the block dispatch copies) was re-hashed at the
  // build's submit / changed since NoteSources; blk_pay = the guest payload sanity hash differed (must
  // 0: the payload is immutable under the member key)
  uint32_t blk_chk = 0, blk_ne = 0, blk_new = 0, blk_upl = 0, blk_pay = 0;
  uint32_t vc = 0, vc_flip = 0;                                         // D4 (vc_flip: at the submit)
  uint32_t win_chk = 0, win_bad = 0, src_pre = 0, src_gpu = 0;          // D5 (after the slot's fence)
  bool d5 = false;                                                      // D5 ran for this sample
  uint32_t b_key_chk = 0, b_key_bad = 0;                                // D6: B's heads' key check
  std::vector<ShDiagSeg> segs;                                          // D6
  uint32_t segs_over = 0;                                               // segments past kShDiagSegCap
};
// The compare words D1 adds (nd_og_compare.comp with push word 3 bit 0): 17 the largest |bits(A) - bits(B)| of a
// differing depth, 18 / 19 differing depths with bits(B) > bits(A) / < (raw counts: read with the atlas' depth
// convention), 20..23 per quadrant (x >= w / 2) + 2 (y >= h / 2) the first differing pixel as ~((y << 16) | x) (0 none).
inline constexpr uint32_t kShD1Dulp = 17, kShD1BFar = 18, kShD1BNear = 19, kShD1Tiles = 20;
inline std::string ShXy(uint32_t key) {
  char b[32];
  if (key == 0xFFFFFFFFu) return "-";
  std::snprintf(b, sizeof(b), "%u,%u", key & 0xFFFFu, key >> 16);
  return b;
}
// The c1live-ocl fields of a diag sample (appended to the line; `v` = the 32 compare words).
inline std::string ShDiagOclFields(const ShDiag& d, const uint32_t* v) {
  char b[768];
  std::string tiles;
  for (uint32_t t = 0; t < 4; ++t) tiles += (t ? ";" : "") + ShXy(v[kShD1Tiles + t] ? ~v[kShD1Tiles + t] : 0xFFFFFFFFu);
  const bool box = v[5] != 0;
  std::snprintf(b, sizeof(b),
                " s1b=%u pfx_ne=%u vsb_gt=%u ps_ne=%u sh_ne=%u d_members=%u blk_chk=%u blk_ne=%u blk_new=%u blk_upl=%u "
                "blk_pay=%u vc=%u vc_flip=%u win_chk=%u win_bad=%u src_pre=%u src_gpu=%u d5=%u b_key_chk=%u b_key_bad=%u "
                "bbox=%s..%s dulp=%u bfar=%u bnear=%u tiles=%s",
                d.s1b ? 1u : 0u, d.pfx_ne, d.vsb_gt, d.ps_ne, d.sh_ne, d.members, d.blk_chk, d.blk_ne, d.blk_new,
                d.blk_upl, d.blk_pay, d.vc, d.vc_flip, d.win_chk, d.win_bad, d.src_pre, d.src_gpu, d.d5 ? 1u : 0u, d.b_key_chk,
                d.b_key_bad, box ? ShXy(v[14] << 16 | v[13]).c_str() : "-", box ? ShXy(v[16] << 16 | v[15]).c_str() : "-",
                v[kShD1Dulp], v[kShD1BFar], v[kShD1BNear], tiles.c_str());
  return b;
}
// D6: one c1sh-seg line (logged per segment of a DIFF sample, at most kShDiagSegCap).
inline std::string ShSegLine(uint64_t sample, uint32_t i, const ShDiagSeg& s) {
  char b[384];
  std::snprintf(b, sizeof(b),
                "GTA4C c1sh-seg n=%llu i=%u ndp=%u members=%u window=%u q0=%u block=%llx j0=%u icount=%u first_index=%u "
                "first_instance=%u stencil_ref=%u vs=%016llx flags=%s%s%s%s%s%s%s",
                (unsigned long long)sample, i, s.ndp, s.members, s.window, s.q0, (unsigned long long)s.block, s.j0,
                s.index_count, s.first_index, s.first_instance, s.stencil_ref, (unsigned long long)s.vs_hash,
                s.flags ? "" : "-", (s.flags & kShDfHead) ? "H" : "", (s.flags & kShDfPfx) ? "P" : "",
                (s.flags & kShDfPast) ? "V" : "", (s.flags & kShDfBlkNe) ? "B" : "", (s.flags & kShDfBlkNew) ? "N" : "",
                (s.flags & kShDfBlkUpl) ? "U" : "");
  std::string out = b;
  if (s.flags & kShDfVc) out += "C";
  if (s.flags & kShDfL) out += "L";  // (only on a lap with L1 / L4 members)
  return out;
}

}  // namespace quest_ndp
