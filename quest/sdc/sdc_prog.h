// SDC stage 1: the "program" of one geometry of a static model - what the guest's material + geometry routine
// sub_828C6620 leaves in the D3D device block at each draw it issues - and its replay. Pure logic over a device block
// as bytes, std only: included by gta4-recomp/src/gta4_native_hooks.cpp (the hooks on sub_828C4338 / sub_828C6620 /
// the DrawIndexedPrimitive hook) and by quest/sdc/tests/sdc_prog_tests.cpp.
//
// DESIGN W. The capture (SubmitTitleCommand -> QuestLeanCaptureLive) reads the guest device block and the hooks'
// state slots; it does not care who wrote them. So instead of running the guest's Apply + geometry bind every frame:
//   RECORD (the guest runs): at the model's entry (sub_828C4338) a BASELINE of the device regions the capture reads;
//     at every DrawIndexedPrimitive inside the geometry, the regions the model's code changed since the baseline
//     (absolute raw bytes) + the dirty words that go with them + the draw's arguments.
//   REPLAY (the guest's sub_828C6620 is NOT called): per recorded draw - save the regions' current bytes, write the
//     recorded ones, OR the dirty words, call the very same host draw hook, put the saved bytes back and OR the same
//     dirty words again (so the capture's delta shadow re-reads what the next real draw inherits).
// The guest never sees a difference: the device block is back to its pre-values before any guest code runs, and the
// guest's own redundancy caches (VS / PS at 0x831C5DD8 / 0x82B0D8BC) still describe exactly those pre-values.
//
// What is recorded "changed since the baseline":
//   VS / PS float groups (64 B): a group whose dirty bit is set at the draw AND (its bit was clear at the baseline OR
//     its bytes differ from the baseline). Groups 0..3 (c0..c15: gWorld / gWorldView / gWorldViewProj / gViewInverse,
//     uploaded by sub_828BD250 before the model) are LIVE: never recorded; a model that changes them is refused.
//   fixed state: the word ranges that hold the 38 words the capture's fixed-state key reads + the restart index.
//   texture stages: fetch constants (24 B) + the handle word, for a stage the hooks noted since the baseline or
//     whose bytes differ from it; stream handle row / index buffer word the same way; the two boolean words.
// Everything else the capture reads is inherited from the pass and stays live (targets, viewport, pass constants).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace quest_sdc_prog {

// ---- the device block (offsets from the device; graphics_system.cpp / gta4_native_hooks.cpp names in comments) ------
inline constexpr uint32_t kDeviceBytes = 0x5780;      // kGuestDeviceSize
inline constexpr uint32_t kDirtyWords = 5;            // u64 big-endian at device + 0 .. 39
inline constexpr uint32_t kVsBase = 0x780, kVsGroups = 64;   // kVertexConstantsOffset, 0x1000 bytes
inline constexpr uint32_t kPsBase = 0x1780, kPsGroups = 56;  // kPixelConstantsOffset, 0xE00 bytes
inline constexpr uint32_t kGroupBytes = 64;           // kNativeConstantGroupBytes (4 registers)
inline constexpr uint32_t kLiveGroups = 4;            // c0..c15: the transform block, live
inline constexpr uint32_t kFetchBase = 0x480, kFetchBytes = 24, kStages = 26;  // kTextureFetchBase / Size
inline constexpr uint32_t kTexHandleBase = 0x30F8;    // kTextureHandleBase (+ 4 * stage)
inline constexpr uint32_t kStreamRow = 12452, kStreams = 17;  // kStreamBufferBase (+ 4 * stream)
inline constexpr uint32_t kIndexBuffer = 12428;       // kIndexBufferOffset
inline constexpr uint32_t kBoolVs = 0x2780, kBoolPs = 0x2790;
inline constexpr uint64_t kBoolDirtyBit = uint64_t{1} << 56;  // dirty word 4
inline constexpr uint64_t kFixedDirtyBit = 0x80000;           // dirty word 2 (what SetVS / SetPS / vdecl set)

// Word ranges [first, end) covering the capture's 38 fixed-state words (lean_stats.inc kWords) and the restart index
// (10444, the draw hook). A few neighbours ride along: harmless, they are restored like the rest.
struct Range {
  uint32_t first, end;
};
inline constexpr std::array<Range, 11> kFixedRanges = {{
    {10272, 10288},  // clip plane 0
    {10432, 10448},  // window, scissor rectangle, restart index
    {10460, 10480},  // colour write mask, blend constants
    {10492, 10504},  // back / front stencil masks + refs, alpha reference
    {10548, 10572},  // depth-stencil, blend 0, alpha test, clip control, cull mode
    {10584, 10596},  // blend 1..3
    {10752, 10756},  // sample mask
    {10832, 10848},  // depth bias x4
    {11844, 11852},  // blend control, scissor enable
    {11868, 11876},  // depth enable, stencil enable
    {12640, 12664},  // viewport
}};
inline constexpr uint32_t FixedWordCount() {
  uint32_t n = 0;
  for (const Range& r : kFixedRanges) n += (r.end - r.first) / 4;
  return n;
}
inline constexpr uint32_t kFixedWords = FixedWordCount();

inline constexpr uint64_t GroupBit(uint32_t group) { return uint64_t{1} << (63 - group); }  // MSB first

inline uint64_t LoadBe64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v = (v << 8) | p[i];
  return v;
}
inline void StoreBe64(uint8_t* p, uint64_t v) {
  for (int i = 7; i >= 0; --i) p[i] = uint8_t(v), v >>= 8;
}

// ---- the baseline: the regions at the model's entry -----------------------------------------------------------------
struct Baseline {
  std::array<uint64_t, kDirtyWords> dirty{};
  std::array<uint8_t, kVsGroups * kGroupBytes> vs{};
  std::array<uint8_t, kPsGroups * kGroupBytes> ps{};
  std::array<uint8_t, kStages * kFetchBytes> fetch{};
  std::array<uint8_t, kStages * 4> tex{};
  std::array<uint8_t, kStreams * 4> streams{};
  std::array<uint8_t, kFixedWords * 4> fixed{};
  std::array<uint8_t, 4> index{}, bool_vs{}, bool_ps{};
};

inline void CopyFixed(const uint8_t* device, uint8_t* out) {
  for (const Range& r : kFixedRanges) {
    std::memcpy(out, device + r.first, r.end - r.first);
    out += r.end - r.first;
  }
}

inline void TakeBaseline(const uint8_t* device, Baseline& b) {
  for (uint32_t i = 0; i < kDirtyWords; ++i) b.dirty[i] = LoadBe64(device + i * 8);
  std::memcpy(b.vs.data(), device + kVsBase, b.vs.size());
  std::memcpy(b.ps.data(), device + kPsBase, b.ps.size());
  std::memcpy(b.fetch.data(), device + kFetchBase, b.fetch.size());
  std::memcpy(b.tex.data(), device + kTexHandleBase, b.tex.size());
  std::memcpy(b.streams.data(), device + kStreamRow, b.streams.size());
  std::memcpy(b.index.data(), device + kIndexBuffer, 4);
  std::memcpy(b.bool_vs.data(), device + kBoolVs, 4);
  std::memcpy(b.bool_ps.data(), device + kBoolPs, 4);
  CopyFixed(device, b.fixed.data());
}

// ---- what accumulates over the draws of one model call ---------------------------------------------------------------
struct Accum {
  uint64_t vs = 0, ps = 0;        // groups the model's code wrote (GroupBit)
  uint64_t w2 = 0, w3 = 0, w4 = 0;  // dirty words 2..4 seen at the model's draws
  uint32_t stages = 0;            // texture stages written (bit = stage)
  uint32_t streams = 0;           // stream handle row words written
  bool index = false, booleans = false;
  uint32_t draws = 0;             // draws recorded so far in this model call (the baseline's pending dirty bits are
                                  // consumed by the first one)
  std::array<uint8_t, (kFixedWords + 7) / 8> fixed{};  // fixed words written
  // set by the hooks' note tap: the slots noted since the baseline
  uint32_t noted_stages = 0, noted_streams = 0;
  bool noted_index = false;
};

// ---- one recorded draw -----------------------------------------------------------------------------------------------
struct Write {
  uint16_t offset = 0, size = 0;  // device bytes
  uint32_t at = 0;                // into Draw::bytes
};
struct Draw {
  std::array<uint32_t, 5> args{};  // primitive type, base vertex, start index, index count, caller lr
  std::array<uint64_t, kDirtyWords> dirty{};  // OR-ed into the device's dirty words before the draw and after the restore
  std::vector<Write> writes;
  std::vector<uint8_t> bytes;
  bool refused = false;  // the model changed a live group (c0..c15): never replayed
  void MergeDirty(const Draw& o) {
    for (uint32_t i = 0; i < kDirtyWords; ++i) dirty[i] |= o.dirty[i];
  }

  void Add(const uint8_t* device, uint32_t offset, uint32_t size) {
    if (!writes.empty() && uint32_t(writes.back().offset) + writes.back().size == offset) {
      writes.back().size = uint16_t(writes.back().size + size);  // contiguous: one span
    } else {
      writes.push_back({uint16_t(offset), uint16_t(size), uint32_t(bytes.size())});
    }
    bytes.insert(bytes.end(), device + offset, device + offset + size);
  }
  // The same draw: arguments, regions and their bytes. The dirty masks are NOT compared: words 2..4 carry whatever
  // was pending at the model's entry, which differs from frame to frame without changing a byte (MergeDirty keeps
  // the union: more flagged = more re-read, never less).
  bool Equals(const Draw& o) const {
    if (args != o.args || refused != o.refused || writes.size() != o.writes.size() || bytes != o.bytes)
      return false;
    for (size_t i = 0; i < writes.size(); ++i)
      if (writes[i].offset != o.writes[i].offset || writes[i].size != o.writes[i].size) return false;
    return true;
  }
};

// The device at a DrawIndexedPrimitive (its dirty words not yet consumed) against the model's baseline.
inline void RecordDraw(const uint8_t* device, const Baseline& b, Accum& a, const std::array<uint32_t, 5>& args,
                       Draw& out) {
  out = Draw{};
  out.args = args;
  std::array<uint64_t, kDirtyWords> now{};
  for (uint32_t i = 0; i < kDirtyWords; ++i) now[i] = LoadBe64(device + i * 8);
  const auto groups = [&](uint32_t base, uint32_t count, const uint8_t* base_bytes, uint64_t dirty_now,
                          uint64_t dirty_base, uint64_t& written) {
    for (uint32_t g = 0; g < count; ++g) {
      const bool differs = std::memcmp(device + base + g * kGroupBytes, base_bytes + g * kGroupBytes, kGroupBytes) != 0;
      if (g < kLiveGroups) {
        if (differs) out.refused = true;
        continue;
      }
      const uint64_t bit = GroupBit(g);
      if ((dirty_now & bit) && (!(dirty_base & bit) || differs)) written |= bit;
      else if (differs) written |= bit;  // changed without a dirty bit (never seen): still the model's
    }
  };
  groups(kVsBase, kVsGroups, b.vs.data(), now[0], a.draws ? 0 : b.dirty[0], a.vs);
  groups(kPsBase, kPsGroups, b.ps.data(), now[1], a.draws ? 0 : b.dirty[1], a.ps);
  ++a.draws;
  a.w2 |= now[2], a.w3 |= now[3], a.w4 |= now[4];

  // Device order of the regions: fetch 0x480, VS 0x780, PS 0x1780, booleans 0x2780 / 0x2790, fixed 10272.., index
  // 12428, streams 12452, texture handles 0x30F8 (12536), viewport 12640 (the last fixed range) - writes are emitted
  // in ascending offsets so contiguous ones merge.
  bool any_fetch = false, any_fixed = false;
  for (uint32_t s = 0; s < kStages; ++s) {
    const bool differs =
        std::memcmp(device + kFetchBase + s * kFetchBytes, b.fetch.data() + s * kFetchBytes, kFetchBytes) != 0 ||
        std::memcmp(device + kTexHandleBase + s * 4, b.tex.data() + s * 4, 4) != 0;
    if (differs || ((a.noted_stages >> s) & 1u)) a.stages |= 1u << s;
    if ((a.stages >> s) & 1u) out.Add(device, kFetchBase + s * kFetchBytes, kFetchBytes), any_fetch = true;
  }
  for (uint32_t g = kLiveGroups; g < kVsGroups; ++g)
    if (a.vs & GroupBit(g)) out.Add(device, kVsBase + g * kGroupBytes, kGroupBytes);
  for (uint32_t g = kLiveGroups; g < kPsGroups; ++g)
    if (a.ps & GroupBit(g)) out.Add(device, kPsBase + g * kGroupBytes, kGroupBytes);
  if ((now[4] & kBoolDirtyBit) || std::memcmp(device + kBoolVs, b.bool_vs.data(), 4) != 0 ||
      std::memcmp(device + kBoolPs, b.bool_ps.data(), 4) != 0)
    a.booleans = true;
  if (a.booleans) {
    out.Add(device, kBoolVs, 4);
    out.Add(device, kBoolPs, 4);
  }
  const auto fixed_range = [&](size_t range_index, uint32_t& word) {
    const Range& r = kFixedRanges[range_index];
    for (uint32_t offset = r.first; offset < r.end; offset += 4, ++word) {
      if (std::memcmp(device + offset, b.fixed.data() + word * 4, 4) != 0) a.fixed[word / 8] |= uint8_t(1u << (word % 8));
      if (a.fixed[word / 8] & (1u << (word % 8))) out.Add(device, offset, 4), any_fixed = true;
    }
  };
  uint32_t word = 0;
  for (size_t i = 0; i + 1 < kFixedRanges.size(); ++i) fixed_range(i, word);
  if (a.noted_index || std::memcmp(device + kIndexBuffer, b.index.data(), 4) != 0) a.index = true;
  if (a.index) out.Add(device, kIndexBuffer, 4), any_fetch = true;
  for (uint32_t s = 0; s < kStreams; ++s) {
    if (((a.noted_streams >> s) & 1u) || std::memcmp(device + kStreamRow + s * 4, b.streams.data() + s * 4, 4) != 0)
      a.streams |= 1u << s;
    if ((a.streams >> s) & 1u) out.Add(device, kStreamRow + s * 4, 4), any_fetch = true;
  }
  for (uint32_t s = 0; s < kStages; ++s)
    if ((a.stages >> s) & 1u) out.Add(device, kTexHandleBase + s * 4, 4);
  fixed_range(kFixedRanges.size() - 1, word);  // the viewport range lies after the handle rows

  out.dirty[0] = a.vs;
  out.dirty[1] = a.ps;
  out.dirty[2] = a.w2 | (any_fixed ? kFixedDirtyBit : 0);
  out.dirty[3] = a.w3 ? a.w3 : (any_fetch ? ~uint64_t{0} : 0);  // (the lean capture reads "any bit"; all = every stage)
  out.dirty[4] = (a.w4 & ~kBoolDirtyBit) | (a.booleans ? kBoolDirtyBit : 0);
}

// ---- replay of one draw: Apply, <the host draw hook>, Restore --------------------------------------------------------
// `saved` receives the regions' pre-values (same layout as Draw::bytes).
inline void Apply(uint8_t* device, const Draw& draw, std::vector<uint8_t>& saved) {
  saved.resize(draw.bytes.size());
  for (const Write& w : draw.writes) {
    std::memcpy(saved.data() + w.at, device + w.offset, w.size);
    std::memcpy(device + w.offset, draw.bytes.data() + w.at, w.size);
  }
  for (uint32_t i = 0; i < kDirtyWords; ++i)
    if (draw.dirty[i]) StoreBe64(device + i * 8, LoadBe64(device + i * 8) | draw.dirty[i]);
}
inline void Restore(uint8_t* device, const Draw& draw, const std::vector<uint8_t>& saved) {
  for (const Write& w : draw.writes) std::memcpy(device + w.offset, saved.data() + w.at, w.size);
  for (uint32_t i = 0; i < kDirtyWords; ++i)
    if (draw.dirty[i]) StoreBe64(device + i * 8, LoadBe64(device + i * 8) | draw.dirty[i]);
}

// ---- the oracle of a record call ----------------------------------------------------------------------------------
// The guest has just prepared a draw (device = now). Would a replay of the STORED program over this call's model-entry
// baseline have given the same capture read set? expected = baseline + the program's writes, compared with now over
// every region a program can own (the live groups c0..c15 excluded). Returns the number of differing 32-bit words
// (0 = the replay would have been exact for this draw). It also catches what recording cannot see by itself: a region
// the old recording left out because it equalled that frame's baseline.
inline uint32_t OracleDiff(const uint8_t* device, const Baseline& b, const Draw& program,
                           std::vector<uint8_t>& scratch) {
  uint32_t bad = 0;
  const auto region = [&](uint32_t offset, const uint8_t* base_bytes, uint32_t size) {
    scratch.assign(base_bytes, base_bytes + size);
    for (const Write& w : program.writes) {
      const uint32_t lo = std::max<uint32_t>(w.offset, offset), hi = std::min<uint32_t>(w.offset + w.size, offset + size);
      if (lo < hi) std::memcpy(scratch.data() + (lo - offset), program.bytes.data() + w.at + (lo - w.offset), hi - lo);
    }
    if (std::memcmp(scratch.data(), device + offset, size) == 0) return;
    for (uint32_t at = 0; at + 4 <= size; at += 4)
      if (std::memcmp(scratch.data() + at, device + offset + at, 4) != 0) ++bad;
  };
  region(kFetchBase, b.fetch.data(), uint32_t(b.fetch.size()));
  region(kVsBase + kLiveGroups * kGroupBytes, b.vs.data() + kLiveGroups * kGroupBytes,
         (kVsGroups - kLiveGroups) * kGroupBytes);
  region(kPsBase + kLiveGroups * kGroupBytes, b.ps.data() + kLiveGroups * kGroupBytes,
         (kPsGroups - kLiveGroups) * kGroupBytes);
  region(kBoolVs, b.bool_vs.data(), 4);
  region(kBoolPs, b.bool_ps.data(), 4);
  uint32_t word = 0;
  for (const Range& r : kFixedRanges) {
    region(r.first, b.fixed.data() + word * 4, r.end - r.first);
    word += (r.end - r.first) / 4;
  }
  region(kIndexBuffer, b.index.data(), 4);
  region(kStreamRow, b.streams.data(), uint32_t(b.streams.size()));
  region(kTexHandleBase, b.tex.data(), uint32_t(b.tex.size()));
  return bad;
}

// ---- lazy restore: the pre-values of everything a replayed model call wrote, put back once ---------------------------
// Between the geometries of one model call the guest runs only sub_828C4338's own loop (culls, table reads): nothing
// reads the device block there, so the regions stay as the last replayed draw left them and are restored when the call
// ends (or before a geometry of the call runs in the guest after all).
struct Pending {
  std::array<uint64_t, (kDeviceBytes / 4 + 63) / 64> saved_words{};  // one bit per device word already saved
  std::vector<std::pair<uint32_t, uint32_t>> words;                  // (device offset, the word's bytes as stored)
  std::array<uint64_t, kDirtyWords> dirty{};
  bool any = false;
};
inline void ApplyLazy(uint8_t* device, const Draw& draw, Pending& p) {
  for (const Write& w : draw.writes) {
    for (uint32_t at = 0; at < w.size; at += 4) {
      const uint32_t offset = w.offset + at, index = offset / 4;
      uint64_t& bits = p.saved_words[index / 64];
      const uint64_t bit = uint64_t{1} << (index % 64);
      if (bits & bit) continue;
      bits |= bit;
      uint32_t value;
      std::memcpy(&value, device + offset, 4);
      p.words.emplace_back(offset, value);
    }
    std::memcpy(device + w.offset, draw.bytes.data() + w.at, w.size);
  }
  for (uint32_t i = 0; i < kDirtyWords; ++i) {
    if (!draw.dirty[i]) continue;
    StoreBe64(device + i * 8, LoadBe64(device + i * 8) | draw.dirty[i]);
    p.dirty[i] |= draw.dirty[i];
  }
  p.any = true;
}
inline void RestoreLazy(uint8_t* device, Pending& p) {
  if (!p.any) return;
  for (const auto& [offset, value] : p.words) {
    std::memcpy(device + offset, &value, 4);
    p.saved_words[(offset / 4) / 64] = 0;  // (every word of that 64-word block was logged: all are being restored)
  }
  for (uint32_t i = 0; i < kDirtyWords; ++i)
    if (p.dirty[i]) StoreBe64(device + i * 8, LoadBe64(device + i * 8) | p.dirty[i]);
  p.words.clear();
  p.dirty = {};
  p.any = false;
}

}  // namespace quest_sdc_prog
