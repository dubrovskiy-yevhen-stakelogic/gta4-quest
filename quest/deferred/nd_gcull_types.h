// The data the GPU pre-binning cull passes share with the renderer, and the fp32 arithmetic the shaders and their
// C++ mirrors (nd_slice_tape.h NdTapeRunFloat, nd_gcull_rules.h) run bit for bit.
//
// Passes (quest/deferred/geom/nd_gc_{tape,tri,scan,write}.comp, one NdGcPush layout for all):
//   T thread per (entry, eye) (persistent, kNdGcTThreads): the module's tape paths on the draw's bank bytes and eye
//      block -> NdGcXform (c, W) and status (path + 1, 0 = no path: the eye keeps every triangle);
//   A  workgroup of 64 per chunk (64 triangles of one entry): R1-R6 per eye -> NdGcChunk keep
//      masks and counts (off[] holds the count until S);
//   S  workgroup per entry: exclusive prefix of the chunk counts (off[] becomes the offset in
//      triangles inside the eye's region) and NdGcArgs (two VkDrawIndexedIndirectCommand);
//   W  workgroup per chunk: the kept triangles' indices into the eye's region of the arena,
//      same index type; 16-bit regions are written in whole 32-bit words (no 16-bit storage).
//
// Everything is reached through buffer device addresses in the push constants (no descriptor
// sets). Entry words are read by byte offset (kNdGcE*): the GLSL side has no struct copy.
//
// fp32 ARITHMETIC (namespace nd_gcf). The shaders use only fp32 add / sub / mul (correctly
// rounded in Vulkan; every float operation is NoContraction, quest/tools/nd/spv_nocontract.py),
// comparisons, abs / min / max / floor / ceil / trunc and bit casts. Division and square roots
// are Newton iterations from a bit-trick seed (NdGcRcp / NdGcRsqrt), so the C++ mirror computes
// the same bits; their error (measured by nd_gcull_tests.cpp: <= 2^-22 relative on the domain
// [2^-100, 2^100]) is charged as 2^-18 relative wherever they enter a bound. Non-finite values
// are detected on the bits (a driver need not keep NaN semantics).
// DENORMALS: Vulkan may flush any denormal input or result to 0, per instruction.
// Inputs are decided on the bits (a denormal bank / eye float is the form 0 +- 2^-120, a denormal
// position component keeps the triangle); every flushed result is charged 2^-120 absolute: on
// every non-zero component of a T form (k < 4 too: a flushed p-coefficient later scaled up), in
// the vertex error E and in the plane bound. So the bounds hold with and without flushing; the
// bits match the mirror only when both flush alike (PC reference: FTZ | DAZ).
// Header only, no Vulkan types, no includes beyond <cstddef> / <cstdint> / <cstring>.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace quest_nd {

// ---- limits ----
constexpr uint32_t kNdGcChunkTris = 64;     // triangles per chunk (A / W workgroup size)
constexpr uint32_t kNdGcTapeRegs = 32;      // tape registers (T keeps them in pc.tregs, not private)
// Pass T register file (nd_gc_tape.comp): global memory, one slot per T thread, 64 bytes per
// register (c[5] m[5] e[5] + pad as 32-bit words). T runs as persistent threads: at most
// kNdGcTThreads (workgroups of 64) loop over the 2 * entry_count work items, so the buffer is
// kNdGcTRegsBytes whatever the entry count. (the earlier version had a private NdAff[32] array:
// 1.9 KB of dynamically indexed private memory per thread, 315 s Adreno compile, write faults, no
// output.)
constexpr uint32_t kNdGcTThreads = 2048;  // 4 MB of registers; the scene had 1906 work items
constexpr uint32_t kNdGcTRegBytes = 64;
constexpr uint64_t kNdGcTRegsBytes = uint64_t(kNdGcTThreads) * kNdGcTapeRegs * kNdGcTRegBytes;
constexpr uint32_t kNdGcTapeMaxPaths = 4;   // paths per module (tape set)
constexpr uint32_t kNdGcEyeFloats = 28;     // stereo eye block (push 64..176)

// ---- NdGcEntry: one draw (128 bytes, std430, host-visible ring of the frame slot) ----
// flags bits:
constexpr uint32_t kNdGcFlagIndex32 = 1u << 0;
constexpr uint32_t kNdGcFlagEyeL = 1u << 1;        // cull in the left eye (gta4_quest_nd_gcull_eyes bit 0)
constexpr uint32_t kNdGcFlagEyeR = 1u << 2;        // cull in the right eye
constexpr uint32_t kNdGcFlagZShift = 3;            // 2 bits: 0 depth clamp, 1 0<=z<=w, 2 -w<=z<=w
constexpr uint32_t kNdGcFlagCullShift = 5;         // 2 bits: 0 none, 1 back, 2 front
constexpr uint32_t kNdGcFlagFrontCcw = 1u << 7;
constexpr uint32_t kNdGcFlagSingleSample = 1u << 8;
constexpr uint32_t kNdGcFlagCompShift = 9;         // 3 bits: position components 1..4 (float32)
constexpr uint32_t kNdGcFlagKeepAll = 1u << 12;    // A keeps everything (gcull 2: indirect, nothing culled)

struct NdGcEntry {
  uint64_t ib;              // 0   BDA of the draw's first index (bound IB + offset + first * size)
  uint64_t vb;              // 8   BDA of vertex 0's position (stream base + offset + attribute offset)
  uint64_t bank[3];         // 16  BDA of the VS bank, PS bank (0: none), shared bank
  uint32_t tri_count;       // 40
  uint32_t flags;           // 44  kNdGcFlag*
  int32_t base_vertex;      // 48
  uint32_t vtx_limit;       // 52  index + base_vertex must be < vtx_limit (and >= 0)
  uint32_t stride;          // 56  bytes, multiple of 4
  uint32_t out_base;        // 60  left region start in index units of the arena (even)
  uint32_t chunk_base;      // 64  first chunk (chunks of an entry are consecutive, entries in order)
  uint32_t args_index;      // 68  NdGcArgs slot
  uint32_t eye_pair;        // 72  eye table slot: 2 x 28 floats (left, right)
  uint32_t tape_offset;     // 76  byte offset of the module's tape set in the tape arena
  uint32_t bank_size01;     // 80  VS bank bytes | PS bank bytes << 16
  uint32_t bank_size2;      // 84  shared bank bytes (low 16 bits)
  uint32_t first_instance;  // 88
  float hx, ox, hy, oy;     // 92  x_f = ox + hx x / w (NdGcViewExact: every derived bound exact)
  uint32_t rect[2][2];      // 108 per eye: x0 | x1 << 16, y0 | y1 << 16 (scissor clamped to the eye window)
  uint32_t key;             // 124 the renderer's oracle key (not read by the shaders)
};
static_assert(sizeof(NdGcEntry) == 128, "NdGcEntry is 128 bytes");
static_assert(offsetof(NdGcEntry, bank) == 16 && offsetof(NdGcEntry, tri_count) == 40 &&
                  offsetof(NdGcEntry, first_instance) == 88 && offsetof(NdGcEntry, hx) == 92 &&
                  offsetof(NdGcEntry, rect) == 108 && offsetof(NdGcEntry, key) == 124,
              "NdGcEntry layout (geom/nd_gc_common.glsl kNdGcE*)");
// Byte offsets the shaders read (keep in sync with geom/nd_gc_common.glsl).
constexpr uint32_t kNdGcEIb = 0, kNdGcEVb = 8, kNdGcEBank = 16, kNdGcETris = 40, kNdGcEFlags = 44,
                   kNdGcEBaseVertex = 48, kNdGcEVtxLimit = 52, kNdGcEStride = 56, kNdGcEOutBase = 60,
                   kNdGcEChunkBase = 64, kNdGcEArgs = 68, kNdGcEEyePair = 72, kNdGcETape = 76,
                   kNdGcEBankSize01 = 80, kNdGcEBankSize2 = 84, kNdGcEFirstInstance = 88,
                   kNdGcEView = 92, kNdGcERect = 108;

// ---- T output: per (entry, eye), 160 bytes. Vertex p (missing components 0, 0, 0, 1):
//   v_j = c_j . (p, 1),  |gpu clip_j - v_j| <= (W_j0 + W_j1 + W_j2 + W_j3) P + W_j4,  P = max_k |p_k|
struct NdGcXform {
  float c[4][5];
  float w[4][5];
};
static_assert(sizeof(NdGcXform) == 160, "NdGcXform is 160 bytes");

// ---- A / S / W chunk record (24 bytes) ----
struct NdGcChunk {
  uint32_t keep[2][2];  // per eye: kept triangles 0..31 (bit t), 32..63
  uint32_t off[2];      // per eye: A writes the count, S turns it into the offset in the region
};
static_assert(sizeof(NdGcChunk) == 24, "NdGcChunk is 24 bytes");

// ---- S output: VkDrawIndexedIndirectCommand per eye (40 bytes) ----
struct NdGcDrawArgs {
  uint32_t index_count;
  uint32_t instance_count;
  uint32_t first_index;
  int32_t vertex_offset;
  uint32_t first_instance;
};
struct NdGcArgs {
  NdGcDrawArgs eye[2];
};
static_assert(sizeof(NdGcArgs) == 40, "NdGcArgs is 40 bytes");

// ---- push constants (all four passes) ----
struct NdGcPush {
  uint64_t entries;   // NdGcEntry[entry_count]
  uint64_t tapes;     // tape arena (NdTapeSetEncode words)
  uint64_t eyes;      // eye table: float[2][28] per slot
  uint64_t xforms;    // NdGcXform[2 * entry_count] (entry * 2 + eye)
  uint64_t status;    // uint[2 * entry_count]: T path + 1, 0 = no path
  uint64_t chunks;    // NdGcChunk[chunk_count]
  uint64_t args;      // NdGcArgs[]
  uint64_t arena;     // output index arena
  uint64_t dbg;       // optional (0: none): uint per chunk triangle = reason L | reason R << 8 | 0x10000 known
  uint32_t entry_count;
  uint32_t chunk_count;
  uint64_t tregs;     // Pass T register file (kNdGcTRegsBytes, GPU-only; other passes ignore it)
};
static_assert(sizeof(NdGcPush) == 88 && offsetof(NdGcPush, tregs) == 80, "NdGcPush is 88 bytes");

// Index units from the left region start to the right one: 3 tri_count, rounded up to even for
// 16-bit indices (both regions start on a 32-bit word; W writes whole words).
inline uint32_t NdGcRightRegion(uint32_t tri_count, bool index32) {
  const uint32_t n = 3 * tri_count;
  return index32 ? n : (n + 1u) & ~1u;
}
inline uint32_t NdGcChunks(uint32_t tri_count) { return (tri_count + kNdGcChunkTris - 1) / kNdGcChunkTris; }

// O-K negative control (gta4_quest_nd_gcull_negative bit 0; shadow only): the entry flags pass A
// gets for an oracle entry -- a deliberately wrong rule: the front face flipped and, where the draw
// culls nothing, back-face culling. Every visible triangle that is front-facing in truth is then
// culled by A while the CPU rules keep it, so O-K must report violations (nd_gcull_tests.cpp Rules
// checks that the comparison sees it).
inline uint32_t NdGcNegativeFlags(uint32_t flags) {
  const uint32_t cull = (flags >> kNdGcFlagCullShift) & 3u;
  flags = (flags & ~(3u << kNdGcFlagCullShift)) | (cull ? cull : 1u) << kNdGcFlagCullShift;
  return flags ^ kNdGcFlagFrontCcw;
}

// ============================================================================
// fp32 primitives (the shaders' nd_gc_common.glsl has the same functions, line for line).
namespace nd_gcf {
inline uint32_t Bits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}
inline float FromBits(uint32_t u) {
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
constexpr uint32_t kBits1e30 = 0x7149F2CAu;      // 1e30f
constexpr uint32_t kBitsDomainLo = 0x0D800000u;  // 2^-100
constexpr uint32_t kBitsDomainHi = 0x71800000u;  // 2^100
constexpr float kU21 = 4.76837158203125e-07f;    // 2^-21 per add / mul (VS rounding and ours)
constexpr float kU19 = 1.9073486328125e-06f;     // 2^-19 per div / sqrt / rsqrt
constexpr float kTiny = 7.52316384526264e-37f;   // 2^-120 absolute per operation (FTZ)
constexpr float kUp = 1.00000095367431640625f;   // 1 + 2^-20: our own rounding of a bound
constexpr float kUp18 = 1.000003814697265625f;   // 1 + 2^-18: a Newton reciprocal / root in a bound
constexpr float kDown22 = 0.99999976158142089844f;  // 1 - 2^-22
constexpr float kPad22 = 2.384185791015625e-07f;    // 2^-22
constexpr float kPad17 = 7.62939453125e-06f;        // 2^-17
constexpr float kClipRel = 1.52587890625e-05f;      // 2^-16 (nd_tri_cull.h kClipRel)
constexpr float kMargin = 0.078125f;                // 1/16 + 1/64 px (nd_tri_cull.h kMargin)
constexpr float kGuard = 16384.0f;
constexpr float kPUnit = 7.888609052210118e-31f;    // 2^-100: per unit of P on every W_jk, k < 4 (underflow)

// Finite and |x| <= 1e30.
inline bool Ok(float x) { return (Bits(x) & 0x7FFFFFFFu) <= kBits1e30; }
inline bool Finite(float x) { return (Bits(x) & 0x7F800000u) != 0x7F800000u; }
// Nonzero with a zero exponent (on the bits: the same answer whether or not the device flushes).
inline bool Denormal(float x) {
  const uint32_t a = Bits(x) & 0x7FFFFFFFu;
  return a != 0u && a < 0x00800000u;
}
// |x| in [2^-100, 2^100]: where NdGcRcp / NdGcRsqrt meet their error bound.
inline bool Domain(float x) {
  const uint32_t a = Bits(x) & 0x7FFFFFFFu;
  return a >= kBitsDomainLo && a <= kBitsDomainHi;
}
inline float Abs(float x) { return FromBits(Bits(x) & 0x7FFFFFFFu); }
inline float Min(float a, float b) { return b < a ? b : a; }
inline float Max(float a, float b) { return a < b ? b : a; }
// 1 / x for Domain(x): seed 0x7EF311C3 - bits, four Newton steps r (2 - |x| r).
inline float Rcp(float x) {
  const float a = Abs(x);
  float r = FromBits(0x7EF311C3u - Bits(a));
  for (int i = 0; i < 4; ++i) {
    const float t = a * r;
    const float u = 2.0f - t;
    r = r * u;
  }
  return x < 0.0f ? -r : r;
}
// 1 / sqrt(x) for x > 0, Domain(x): seed 0x5F375A86 - bits / 2, three Newton steps.
inline float Rsqrt(float x) {
  const float h = 0.5f * x;
  float y = FromBits(0x5F375A86u - (Bits(x) >> 1));
  for (int i = 0; i < 3; ++i) {
    const float t = y * y;
    const float s = h * t;
    const float u = 1.5f - s;
    y = y * u;
  }
  return y;
}
// Conservative interval ends of c -+ e (e >= 0): exact when e == 0.
inline float Lo(float c, float e) {
  if (e == 0.0f) return c;
  const float d = c - e;
  const float pad = Abs(d) * kPad22 + kTiny;
  return d - pad;
}
inline float Hi(float c, float e) {
  if (e == 0.0f) return c;
  const float d = c + e;
  const float pad = Abs(d) * kPad22 + kTiny;
  return d + pad;
}
}  // namespace nd_gcf

}  // namespace quest_nd
