// The std-only parts of the third round of recorder CPU cuts behind gta4_quest_r113 (bits) /
// gta4_quest_r113_check (the same bits: self-checks). Renderer glue: quest/cpu/r113_cuts.inc (cvars, latch,
// counters, line). Host test: quest/cpu/tests/r113_cuts_tests.cpp (bash
// quest/cpu/tests/run_r113_cuts_tests.sh).
//
// Bits 1 / 2 belong to part A (R6 NativeCommand hot / cold split, R8 shared-constant memo), bits 4 / 8 to part
// B (R7 PrepareFrameTextures walk, R4 draw packets). Each part appends its own counters to the enum below (and
// to kCounterNames / the two classifiers).
#pragma once

#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>

namespace quest_r113 {

// gta4_quest_r113 / gta4_quest_r113_check bits (thread that gains in brackets).
enum Bits : uint32_t {
  kR6HotCold = 1,      // R6 [rec]   (part A) NativeCommand hot / cold split
  kR8SharedMemo = 2,   // R8 [rec]   (part A) shared-constant memo
  kR7Walk = 4,         // R7 [rec]   (part B) PrepareFrameTextures walk: sparse working-set assignment, two-stage
                       //            prefetch of the walk's lines, bind-table pair and in-frame source arrays
  kR4DrawPacket = 8,   // R4 [rec, vkplay] (part B) stereo layer: one packet per indexed draw in the defer
                       //            stream (FCmd) and the right-eye tape (Cmd)
  kAllBits = 15,
  kStereoBits = kR4DrawPacket,
};

// ---- R7: sparse working-set assignment (NativeDescriptorWorkingSet::AssignSparse) ---------------------
// The full assignment walks all 26 stages twice (fits: Missing over every key; then Insert per key). A stage
// outside the mask carries key 0 in both arrays: key 0 is inserted at index 0 when a page starts, so Find(0)
// is always a hit, Missing never counts it and Insert returns 0 without a change. The sparse assignment
// visits the masked stages only, in increasing stage order (the full loop's order), so every Insert happens
// in the same order with the same keys: identical indices, identical page state. ModelAssign below is the
// host test's model of both.

// ---- R4: draw packets ----------------------------------------------------------------------------------
// One packet = the calls of one indexed draw that the stereo hooks used to encode one by one: pushes
// (the renderer's bank-address push and the eye block EnsureEye adds after it), the set-2 bind, vertex
// buffer binds, the IB bind and vkCmdDrawIndexed, in call order. Encoded as a list of parts in a byte
// payload; the player (PlayChunk) and the right-eye replay (ReplayJob) decode every part back into the
// FCmd / Cmd the old encoding produced and run the very same per-op code on it.
enum PkKind : uint8_t { kPkPush = 1, kPkSets, kPkVertexBuffers, kPkIndexBuffer, kPkDrawIndexed, kPkKindEnd };
// A part as it is staged and encoded: the scalar arguments plus up to two arrays (bytes).
struct PkPart {
  uint8_t kind = 0;
  uint32_t a = 0, b = 0, c = 0, d = 0;
  int32_t e = 0;
  uint64_t h0 = 0, h1 = 0;
  uint32_t bytes = 0;  // payload bytes following the header (arrays, push values)
};
// Encoded part header: kind (1) + pad (3) + a b c d e (20) + h0 h1 (16) + bytes (4) + pad (4) = 48 bytes,
// then the payload, then padding to 8 bytes (a part starting 8-aligned keeps its arrays 8-aligned). Host
// byte order, read back with memcpy.
inline constexpr uint32_t kPkHeader = 48;
inline uint32_t PkPad(uint32_t n) { return (n + 7u) & ~7u; }
inline void PkWrite(uint8_t* out, const PkPart& p) {
  std::memset(out, 0, 4);
  std::memset(out + 44, 0, 4);
  out[0] = p.kind;
  std::memcpy(out + 4, &p.a, 4);
  std::memcpy(out + 8, &p.b, 4);
  std::memcpy(out + 12, &p.c, 4);
  std::memcpy(out + 16, &p.d, 4);
  std::memcpy(out + 20, &p.e, 4);
  std::memcpy(out + 24, &p.h0, 8);
  std::memcpy(out + 32, &p.h1, 8);
  std::memcpy(out + 40, &p.bytes, 4);
}
// Appends one part (header + payload + padding) to a byte vector-like `out` (resize / data / size).
template <typename Bytes>
uint32_t PkAppend(Bytes& out, const PkPart& p, const void* payload) {
  const uint32_t at = uint32_t(out.size());
  const uint32_t total = kPkHeader + PkPad(p.bytes);
  out.resize(out.size() + total);
  PkWrite(out.data() + at, p);
  if (p.bytes) std::memcpy(out.data() + at + kPkHeader, payload, p.bytes);
  if (PkPad(p.bytes) != p.bytes) std::memset(out.data() + at + kPkHeader + p.bytes, 0, PkPad(p.bytes) - p.bytes);
  return total;
}
// Decodes the part at `in` (`left` bytes available): the header into `p`, `payload` at its bytes. Returns the
// encoded size, 0 on a malformed part (unknown kind, short buffer).
inline uint32_t PkRead(const uint8_t* in, uint32_t left, PkPart& p, const uint8_t*& payload) {
  if (left < kPkHeader) return 0;
  p = PkPart{};
  p.kind = in[0];
  std::memcpy(&p.a, in + 4, 4);
  std::memcpy(&p.b, in + 8, 4);
  std::memcpy(&p.c, in + 12, 4);
  std::memcpy(&p.d, in + 16, 4);
  std::memcpy(&p.e, in + 20, 4);
  std::memcpy(&p.h0, in + 24, 8);
  std::memcpy(&p.h1, in + 32, 8);
  std::memcpy(&p.bytes, in + 40, 4);
  if (p.kind == 0 || p.kind >= kPkKindEnd) return 0;
  const uint32_t total = kPkHeader + PkPad(p.bytes);
  if (total > left || total < kPkHeader) return 0;
  payload = in + kPkHeader;
  return total;
}
// Calls fn(part, payload) for each part of an encoded payload; false on a malformed one (nothing after it).
template <typename Fn>
bool PkForEach(const uint8_t* data, uint32_t size, Fn&& fn) {
  uint32_t at = 0;
  while (at < size) {
    PkPart p;
    const uint8_t* payload = nullptr;
    const uint32_t n = PkRead(data + at, size - at, p, payload);
    if (!n) return false;
    fn(p, payload);
    at += n;
  }
  return true;
}

// ---- counters -----------------------------------------------------------------------------------------
// Running totals since launch, each with ONE writer thread (a relaxed load + store, no RMW) unless noted;
// the line prints the difference over a window of 300 recorded frames. Stereo-layer counters (kPk*) are
// filled by quest_stereo::R113Totals.
enum Counter : uint8_t {
  // part B, R7 (recorder)
  kSaSparse,      // bit 4: sparse working-set assignments
  kSaChecked,     // check 4: sparse assignments re-run fully (pure lookups then) and compared
  kSaBad,         // ... differing (must be 0; the full answer is used) or the negative control not caught
  kWalkPf,        // bit 4: walk commands whose bind-table pair was prefetched (stage 2)
  kWalkSrc,       // bit 4: ... whose in-frame source arrays were prefetched (stage 3)
  // part B, R4 (stereo layer, quest_stereo::R113Totals)
  kPkPackets,     // bit 8: packets encoded (FCmd stream)
  kPkParts,       // bit 8: parts in them (calls that would have been FCmds)
  kPkTaped,       // bit 8: tape packets (right-eye replay)
  kPkFlushes,     // bit 8: packets emitted before the draw (another hook / API came first)
  kPkChecked,     // check 8: packets decoded and compared with the old encoding (FCmd and tape)
  kPkBad,         // ... differing, or a negative control not caught (must be 0)
  kPkLate,        // bit 8: an FCmd encoded while a packet was pending (a flush point missed: must be 0)
  // part A, R6 (recorder: the once-per-window check of the command layout; quest/cpu/r113_a.inc)
  kR6Checked,     // check 1: layout + field round-trip checks run (one per window)
  kR6Bad,         // ... failing (must be 0)
  // part A, R8 (recorder, BindCommonDrawState; quest/cpu/r113_a.inc)
  kR8Hit,         // bit 2: binds whose shared block came from the memo (no key, identity or block lookup)
  kR8Miss,        // bit 2: memoizable binds not found (the old path ran, the result was stored)
  kR8Bypass,      // bit 2: binds not memoizable (compact mode != 2, no compact key, R4 ps41', > 8 bias
                  //        stages, the tone LUT still to create, diagnostics that read the key)
  kR8Checked,     // check 2: hits re-run through the old path and compared
  kR8Bad,         // ... differing (the old answer is used), or a negative control not caught (must be 0)
  kCount
};
inline constexpr const char* kCounterNames[kCount] = {
    "sa_sparse", "sa_chk", "sa_bad", "walk_pf", "walk_src",
    "pk_packets", "pk_parts", "pk_taped", "pk_flush", "pk_chk", "pk_bad", "pk_late",
    "r6_chk", "r6_bad", "r8_hit", "r8_miss", "r8_byp", "r8_chk", "r8_bad"};
inline bool IsFailureCounter(uint32_t c) {
  return c == kSaBad || c == kPkBad || c == kPkLate || c == kR6Bad || c == kR8Bad;
}
inline bool IsCheckCounter(uint32_t c) { return c == kSaChecked || c == kPkChecked || c == kR6Checked || c == kR8Checked; }

struct Total {
  std::atomic<uint64_t> v{0};
  void Add(uint64_t n = 1) { v.store(v.load(std::memory_order_relaxed) + n, std::memory_order_relaxed); }
  void AddShared(uint64_t n = 1) { v.fetch_add(n, std::memory_order_relaxed); }
  uint64_t Get() const { return v.load(std::memory_order_relaxed); }
};

// "GTA4CPU r113 frames= bits= check= <counter>=<per frame | total> check_verdict=" (as quest_r112).
inline std::string FormatLine(uint64_t frames, uint32_t bits, uint32_t check, const uint64_t* now,
                              const uint64_t* start) {
  std::string s;
  char buf[96];
  std::snprintf(buf, sizeof(buf), "GTA4CPU r113 frames=%llu bits=%u check=%u", (unsigned long long)frames, bits, check);
  s += buf;
  const double f = frames ? double(frames) : 1.0;
  bool fail = false, checked = false;
  for (uint32_t i = 0; i < kCount; ++i) {
    const uint64_t d = now[i] - start[i];
    if (IsFailureCounter(i) || IsCheckCounter(i))
      std::snprintf(buf, sizeof(buf), " %s=%llu", kCounterNames[i], (unsigned long long)d);
    else
      std::snprintf(buf, sizeof(buf), " %s=%.1f", kCounterNames[i], double(d) / f);
    s += buf;
    if (IsFailureCounter(i) && d) fail = true;
    if (IsCheckCounter(i) && d) checked = true;
  }
  s += fail ? " check_verdict=FAIL" : !checked ? " check_verdict=NONE" : " check_verdict=PASS";
  return s;
}

}  // namespace quest_r113
