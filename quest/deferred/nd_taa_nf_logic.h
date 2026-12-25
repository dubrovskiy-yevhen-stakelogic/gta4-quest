#pragma once
// TAA non-finite diagnostics: the pure part of quest/deferred/nd_taa_nf.inc - the switch bits, the capture's
// word layout (shaders/nd_taa_nf_cap.comp), the composite's gamma register per pixel shader, the lines. No
// Vulkan, no renderer state: host-tested by quest/deferred/tests/nd_taa_nf_gpu.cpp (with the capture module
// on GPU images).

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include <fmt/format.h>

namespace quest_nd {

// ---- gta4_quest_taa_nf (debug.gta4.taa_nf overrides) --------------------------------------------------------------
// bit 1: one "taa-nf: attr" line per attributed frame (an O-FULL oracle frame of the FULL path), printed when its frame
//        slot completes, BEFORE that slot's O-FULL / taa-fp16 sample lines (one thread: the line binds the samples).
// bit 2: + the GPU scan / dump of both eyes on those frames ("taa-nf: scan" per eye, "taa-nf: dump" rate-limited).
// bit 4: also attribute (and with bit 2 scan) every whole-eye refresh frame, oracle or not.
inline constexpr uint32_t kNdTaaNfAttr = 1u, kNdTaaNfScan = 2u, kNdTaaNfWhole = 4u, kNdTaaNfMax = 7u;

// Is this FULL frame attributed?
inline bool NdTaaNfWanted(uint32_t bits, bool oracle, bool windowed) {
  if (!(bits & (kNdTaaNfAttr | kNdTaaNfScan))) return false;
  return oracle || ((bits & kNdTaaNfWhole) && !windowed);
}

// Why the GPU scan did not run on an attributed frame (counted, the 5 s line).
enum : uint32_t {
  kNdTaaNfROff = 0,   // bit 2 not set (attribution only)
  kNdTaaNfRPath,      // not the plain compute FULL path (V6 fragment / S8 / diag module / LITE)
  kNdTaaNfRGpu,       // the capture's objects failed (latched for the launch)
  kNdTaaNfRSpv,       // kNdTaaNfSpvValid false / push block too large for the device
  kNdTaaNfRBusy,      // this slot's words of an earlier frame were never read (dropped, counted stale)
  kNdTaaNfRCount
};
inline constexpr const char* kNdTaaNfRNames[kNdTaaNfRCount] = {"off", "path", "gpu", "spv", "busy"};

// ---- the capture's words per (slot, eye) (nd_taa_nf_cap.comp) -----------------------------------------------------
inline constexpr uint32_t kNdTaaNfWMagic = 0, kNdTaaNfWTarget = 1, kNdTaaNfWClass = 2, kNdTaaNfWBits = 3;
inline constexpr uint32_t kNdTaaNfWFirst = 4;    // [class]: first texel (y << 16 | x, atomicMin; ~0 = none)
inline constexpr uint32_t kNdTaaNfWPlanes = 16;  // [(plane * 3 + kind - 1) * 2 + region]
inline constexpr uint32_t kNdTaaNfWClassN = 88;  // [class * 2 + region]: output non-finite texels of that class
inline constexpr uint32_t kNdTaaNfWDump = 128;   // the dump (NdTaaNfDump)
inline constexpr uint32_t kNdTaaNfWords = 384;   // a block (1536 bytes, rounded up to the storage alignment)
inline constexpr uint32_t kNdTaaNfMagicScan = 0x7A4E0001u, kNdTaaNfMagicDump = 0x7A4E0D01u;
inline constexpr uint32_t kNdTaaNfNone = 0xFFFFFFFFu;

inline constexpr uint32_t kNdTaaNfPlanes = 12;
// inputs at the texel (0..6), the resolve's outputs (7..11)
inline constexpr const char* kNdTaaNfPlaneNames[kNdTaaNfPlanes] = {
    "scene_rgb", "scene_a", "depth", "inv_depth", "hist_in_rgb", "hist_in_a", "hdepth_in",
    "disp_rgb",  "disp_a",  "hist_rgb", "hist_a", "hdepth"};
inline constexpr uint32_t kNdTaaNfFirstOut = 7;
inline constexpr uint32_t kNdTaaNfClasses = 4;
inline constexpr const char* kNdTaaNfClassNames[kNdTaaNfClasses] = {"scene", "depth", "hist", "made"};
// the dump's target bits (word kNdTaaNfWBits)
inline constexpr uint32_t kNdTaaNfBSceneCentre = 1, kNdTaaNfBScene3 = 2, kNdTaaNfBDepth = 4, kNdTaaNfBHist = 8,
                          kNdTaaNfBHdepth = 16, kNdTaaNfBReset = 32, kNdTaaNfBTapped = 64, kNdTaaNfBOwn = 128;

// the dump's offsets (words from kNdTaaNfWDump)
inline constexpr uint32_t kNdTaaNfDDepthAt = 0, kNdTaaNfDWc = 1, kNdTaaNfDPz = 2, kNdTaaNfDHpX = 3, kNdTaaNfDHpY = 4,
                          kNdTaaNfDFoot = 5, kNdTaaNfDScene = 8, kNdTaaNfDDepth = 108, kNdTaaNfDHist = 117,
                          kNdTaaNfDHdepth = 181, kNdTaaNfDDisp = 185, kNdTaaNfDHistOut = 189,
                          kNdTaaNfDHdepthOut = 193, kNdTaaNfDEnd = 194;
static_assert(kNdTaaNfWDump + kNdTaaNfDEnd <= kNdTaaNfWords, "the dump fits the block");
static_assert(kNdTaaNfWClassN + kNdTaaNfClasses * 2 <= kNdTaaNfWDump, "the counters fit before the dump");
static_assert(kNdTaaNfWPlanes + kNdTaaNfPlanes * 3 * 2 <= kNdTaaNfWClassN, "the plane counters fit");

inline uint32_t NdTaaNfPlaneWord(uint32_t plane, uint32_t kind /*1 NaN, 2 +Inf, 3 -Inf*/, uint32_t region) {
  return kNdTaaNfWPlanes + (plane * 3u + kind - 1u) * 2u + region;
}
inline uint32_t NdTaaNfStride(uint64_t min_align) {
  const uint64_t a = min_align ? min_align : 1;
  return uint32_t((uint64_t(kNdTaaNfWords) * 4u + a - 1) / a * a);
}
// The host's reset of a block after reading it: counters 0, first-texel words ~0 (atomicMin).
inline void NdTaaNfReset(uint32_t* w) {
  std::memset(w, 0, size_t(kNdTaaNfWords) * 4);
  for (uint32_t c = 0; c < kNdTaaNfClasses; ++c) w[kNdTaaNfWFirst + c] = kNdTaaNfNone;
}

// ---- the composite's gamma (deSatContrastGamma) -------------------------------------------------------------------
// Byte offset of deSatContrastGamma in the pixel constants (the overrides' PixelShaderConstants + N; register N / 16)
// for the three composites TAA follows (nd_taa_logic.h NdTaaCompositePs); 0 = not known.
inline uint32_t NdTaaNfGammaOffset(uint64_t ps_hash) {
  switch (ps_hash) {
    case 0x7756A65D296806FFull:  // depth_of_field/composite_7756a65d296806ff.hlsl:36
    case 0x5D2A71133DA823F7ull:  // depth_of_field/composite_5d2a71133da823f7.hlsl:36
      return 3408;
    case 0xF6AEB9A606561C54ull:  // postfx/composite_f6aeb9a606561c54.hlsl:880 (guarded since the split)
      return 3360;
    default:
      return 0;
  }
}
// The 4 floats of a register from the materialized constants (guest byte order = big endian); false = not there.
inline bool NdTaaNfReadReg(const uint8_t* bytes, size_t size, uint32_t offset, float out[4]) {
  if (!bytes || !offset || size < size_t(offset) + 16) return false;
  for (uint32_t i = 0; i < 4; ++i) {
    uint32_t u = 0;
    std::memcpy(&u, bytes + offset + 4 * i, 4);
    u = (u >> 24) | ((u >> 8) & 0xFF00u) | ((u << 8) & 0xFF0000u) | (u << 24);
    std::memcpy(&out[i], &u, 4);
  }
  return true;
}
// The guard's case for this gamma: 0 < gamma < 1 is where a black pixel of 7756 / 5D2A becomes NaN without it.
inline bool NdTaaNfGammaSingular(float gamma) { return gamma > 0.0f && gamma < 1.0f; }

// ---- parsing a block ------------------------------------------------------------------------------------------------
struct NdTaaNfScan {
  bool scanned = false, dumped = false;
  uint32_t n[kNdTaaNfPlanes][3][2] = {};  // [plane][kind - 1][region]
  uint32_t cls[kNdTaaNfClasses][2] = {};  // [class][region]
  uint32_t first[kNdTaaNfClasses] = {};
  uint32_t target = kNdTaaNfNone, target_class = kNdTaaNfNone, bits = 0;
  uint64_t PlaneAny(uint32_t p) const {
    uint64_t t = 0;
    for (uint32_t k = 0; k < 3; ++k) t += uint64_t(n[p][k][0]) + n[p][k][1];
    return t;
  }
  uint64_t OutAny() const {  // output non-finite texels (classified once each)
    uint64_t t = 0;
    for (uint32_t c = 0; c < kNdTaaNfClasses; ++c) t += uint64_t(cls[c][0]) + cls[c][1];
    return t;
  }
};
inline NdTaaNfScan NdTaaNfParse(const uint32_t* w) {
  NdTaaNfScan s;
  s.scanned = w[kNdTaaNfWMagic] == kNdTaaNfMagicScan || w[kNdTaaNfWMagic] == kNdTaaNfMagicDump;
  s.dumped = w[kNdTaaNfWMagic] == kNdTaaNfMagicDump;
  for (uint32_t p = 0; p < kNdTaaNfPlanes; ++p)
    for (uint32_t k = 0; k < 3; ++k)
      for (uint32_t r = 0; r < 2; ++r) s.n[p][k][r] = w[NdTaaNfPlaneWord(p, k + 1, r)];
  for (uint32_t c = 0; c < kNdTaaNfClasses; ++c) {
    s.cls[c][0] = w[kNdTaaNfWClassN + c * 2];
    s.cls[c][1] = w[kNdTaaNfWClassN + c * 2 + 1];
    s.first[c] = w[kNdTaaNfWFirst + c];
  }
  if (s.dumped) {
    s.target = w[kNdTaaNfWTarget];
    s.target_class = w[kNdTaaNfWClass];
    s.bits = w[kNdTaaNfWBits];
  }
  return s;
}

// "plane=N.P.M/N.P.M" (own / strip; NaN.+Inf.-Inf) for the planes with any count; "-" when none.
inline std::string NdTaaNfPlanesText(const NdTaaNfScan& s, uint32_t from, uint32_t to) {
  std::string t;
  for (uint32_t p = from; p < to; ++p) {
    if (!s.PlaneAny(p)) continue;
    t += fmt::format("{}{}={}.{}.{}/{}.{}.{}", t.empty() ? "" : " ", kNdTaaNfPlaneNames[p], s.n[p][0][0],
                     s.n[p][1][0], s.n[p][2][0], s.n[p][0][1], s.n[p][1][1], s.n[p][2][1]);
  }
  return t.empty() ? std::string("-") : t;
}
inline std::string NdTaaNfXy(uint32_t packed) {
  return packed == kNdTaaNfNone ? std::string("-") : fmt::format("{},{}", packed & 0xFFFFu, packed >> 16);
}
// The verdict of one eye of one frame :
//   clean   no non-finite output texel
//   scene   every non-finite output texel's inputs already held a non-finite scene texel (composite / upstream)
//   input   all of them had a non-finite input (scene, depth or history) - none made by TAA
//   MADE    at least one non-finite output texel had only finite inputs: TAA made it
inline const char* NdTaaNfVerdict(const NdTaaNfScan& s) {
  const uint64_t all = s.OutAny();
  if (!all) return "clean";
  const uint64_t made = uint64_t(s.cls[3][0]) + s.cls[3][1];
  if (made) return "MADE";
  const uint64_t scene = uint64_t(s.cls[0][0]) + s.cls[0][1];
  return scene == all ? "scene" : "input";
}
inline std::string NdTaaNfScanLine(uint64_t seq, uint32_t eye, const NdTaaNfScan& s, uint32_t ox, uint32_t oy,
                                   uint32_t ew, uint32_t eh, uint32_t win_min, uint32_t win_max) {
  std::string cls;
  for (uint32_t c = 0; c < kNdTaaNfClasses; ++c)
    cls += fmt::format("{}{}={}/{}", c ? " " : "", kNdTaaNfClassNames[c], s.cls[c][0], s.cls[c][1]);
  std::string first;
  for (uint32_t c = 0; c < kNdTaaNfClasses; ++c)
    if (s.first[c] != kNdTaaNfNone) first += fmt::format(" first_{}={}", kNdTaaNfClassNames[c], NdTaaNfXy(s.first[c]));
  return fmt::format("taa-nf: scan seq={} eye={} ok={} verdict={} ext={},{}+{}x{} win={},{}-{},{} in[{}] out[{}] "
                     "cls[{}]{}",
                     seq, eye ? "R" : "L", s.scanned ? 1 : 0, s.scanned ? NdTaaNfVerdict(s) : "lost", ox, oy, ew, eh,
                     win_min & 0xFFFFu, win_min >> 16, win_max & 0xFFFFu, win_max >> 16,
                     NdTaaNfPlanesText(s, 0, kNdTaaNfFirstOut), NdTaaNfPlanesText(s, kNdTaaNfFirstOut, kNdTaaNfPlanes),
                     cls, first);
}

// ---- the attribution of a frame (CPU facts at the resolve) --------------------------------------------------------
struct NdTaaNfAttr {
  uint64_t seq = 0, taa_frame = 0, present = 0;
  uint32_t submitted = 0, slot = 0, eyes = 0;
  bool oracle = false, whole = false;
  uint32_t reset_bits = 0;     // bit e: the eye's push has kReset
  uint32_t reasons[2] = {};    // nd_taa_logic.h kNdTaaReset*
  uint32_t vrun = 0, okey = 0, vflags = 0;
  uint32_t scene_format = 0;   // VkFormat of the image TAA read (37 RGBA8 = N1 TAIL's E; 97 RGBA16F = the legacy target)
  uint32_t tail_state = 0;     // quest_n1::N1TailState of the frame (0 off, 1 planned, 2 armed, 3 a11, 4 late)
  const char* tail_why = "";   // the TAIL refusal / late refusal counters that moved since the last call ("" none)
  uint64_t ps = 0;             // the composite's pixel shader hash (the TAA point)
  bool ps_override = false;    // that shader has an override entry (the split composites)
  bool ps_guard = false;       // ... and it is the gamma-guard variant (gta4_quest_gamma_guard)
  bool gamma_ok = false;
  float dsg[4] = {};           // deSatContrastGamma (x desaturation, y contrast?, z gamma) as materialized
  uint32_t split = 0, tcm = 0;  // the command's split_postfx_applied / temporal_composite_mode
  uint32_t bloom_off = 0, modern = 0;
  const char* ovmode = "";
  uint32_t scan = 0;           // 1 the GPU scan was recorded; else kNdTaaNfR* + 100
};
inline std::string NdTaaNfFloat(float v) {
  if (std::isnan(v)) return "nan";
  if (std::isinf(v)) return v > 0 ? "+inf" : "-inf";
  return fmt::format("{:.6g}", v);
}
inline std::string NdTaaNfAttrLine(const NdTaaNfAttr& a) {
  static constexpr const char* kTs[] = {"off", "planned", "armed", "a11", "late"};
  const std::string gamma = a.gamma_ok ? NdTaaNfFloat(a.dsg[2]) : std::string("na");
  const std::string dsg = a.gamma_ok ? fmt::format("{},{},{},{}", NdTaaNfFloat(a.dsg[0]), NdTaaNfFloat(a.dsg[1]),
                                                   NdTaaNfFloat(a.dsg[2]), NdTaaNfFloat(a.dsg[3]))
                                     : std::string("na");
  return fmt::format("taa-nf: attr seq={} f={} present={} sub={} slot={} oracle={} whole={} eyes={} reset={}{} "
                     "reasons={}/{} vrun={} okey={} vflags=0x{:x} fmt={} tail={}({}) ps={:016X} ovr={} gg={} "
                     "gamma={} singular={} dsg={} split={} tcm={} bloom_off={} modern={} ovmode={} scan={}",
                     a.seq, a.taa_frame, a.present, a.submitted, a.slot, a.oracle ? 1 : 0, a.whole ? 1 : 0, a.eyes,
                     (a.reset_bits & 1u) ? 1 : 0, a.eyes > 1 ? ((a.reset_bits & 2u) ? "/1" : "/0") : "",
                     a.reasons[0], a.reasons[1], a.vrun, a.okey, a.vflags, a.scene_format,
                     a.tail_state < 5 ? kTs[a.tail_state] : "?", a.tail_why && a.tail_why[0] ? a.tail_why : "-", a.ps,
                     a.ps_override ? 1 : 0, a.ps_guard ? 1 : 0, gamma,
                     a.gamma_ok && NdTaaNfGammaSingular(a.dsg[2]) ? 1 : 0, dsg, a.split, a.tcm, a.bloom_off, a.modern,
                     a.ovmode, a.scan == 1 ? std::string("1") : fmt::format("0({})", a.scan >= 100 && a.scan - 100 <
                                                                                              kNdTaaNfRCount
                                                                                          ? kNdTaaNfRNames[a.scan - 100]
                                                                                          : "?"));
}

// The dump lines of one eye (raw float32 bits, hex): meta (+ the eye's push block), scene 5x5, history 4x4 + depths.
inline std::string NdTaaNfHex(const uint32_t* w, uint32_t n) {
  std::string t;
  for (uint32_t i = 0; i < n; ++i) t += fmt::format("{}{:08x}", i ? (i % 4 ? "," : "|") : "", w[i]);
  return t;
}
inline std::string NdTaaNfDumpMeta(uint64_t seq, uint32_t eye, const NdTaaNfScan& s, const uint32_t* w,
                                   const uint32_t* push, uint32_t push_words) {
  const uint32_t* d = w + kNdTaaNfWDump;
  float wc, pz, hx, hy;
  std::memcpy(&wc, &d[kNdTaaNfDWc], 4);
  std::memcpy(&pz, &d[kNdTaaNfDPz], 4);
  std::memcpy(&hx, &d[kNdTaaNfDHpX], 4);
  std::memcpy(&hy, &d[kNdTaaNfDHpY], 4);
  const uint32_t foot = d[kNdTaaNfDFoot];
  return fmt::format("taa-nf: dump seq={} eye={} at={} class={} bits=0x{:x}(centre={} s3={} depth={} hist={} hdepth={} "
                     "reset={} tapped={} own={}) depth_at={} w_c={} pz={} hp={},{} foot={},{} push=[{}]",
                     seq, eye ? "R" : "L", NdTaaNfXy(s.target),
                     s.target_class < kNdTaaNfClasses ? kNdTaaNfClassNames[s.target_class] : "-", s.bits,
                     (s.bits & kNdTaaNfBSceneCentre) ? 1 : 0, (s.bits & kNdTaaNfBScene3) ? 1 : 0,
                     (s.bits & kNdTaaNfBDepth) ? 1 : 0, (s.bits & kNdTaaNfBHist) ? 1 : 0,
                     (s.bits & kNdTaaNfBHdepth) ? 1 : 0, (s.bits & kNdTaaNfBReset) ? 1 : 0,
                     (s.bits & kNdTaaNfBTapped) ? 1 : 0, (s.bits & kNdTaaNfBOwn) ? 1 : 0,
                     NdTaaNfXy(d[kNdTaaNfDDepthAt]), NdTaaNfFloat(wc), NdTaaNfFloat(pz), NdTaaNfFloat(hx),
                     NdTaaNfFloat(hy), int32_t(foot & 0xFFFFu) - 0x8000, int32_t(foot >> 16) - 0x8000,
                     NdTaaNfHex(push, push_words));
}
inline std::string NdTaaNfDumpScene(uint64_t seq, uint32_t eye, const uint32_t* w) {
  return fmt::format("taa-nf: dump.scene seq={} eye={} 5x5rgba=[{}]", seq, eye ? "R" : "L",
                     NdTaaNfHex(w + kNdTaaNfWDump + kNdTaaNfDScene, 100));
}
inline std::string NdTaaNfDumpHist(uint64_t seq, uint32_t eye, const uint32_t* w) {
  const uint32_t* d = w + kNdTaaNfWDump;
  return fmt::format("taa-nf: dump.hist seq={} eye={} depth3x3=[{}] hist4x4rgba=[{}] hdepth2x2=[{}] out disp=[{}] "
                     "hist=[{}] hdepth={:08x}",
                     seq, eye ? "R" : "L", NdTaaNfHex(d + kNdTaaNfDDepth, 9), NdTaaNfHex(d + kNdTaaNfDHist, 64),
                     NdTaaNfHex(d + kNdTaaNfDHdepth, 4), NdTaaNfHex(d + kNdTaaNfDDisp, 4),
                     NdTaaNfHex(d + kNdTaaNfDHistOut, 4), d[kNdTaaNfDHdepthOut]);
}

}  // namespace quest_nd
