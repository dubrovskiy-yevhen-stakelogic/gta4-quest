// STEP 0 SPLIT CENSUS - violation capture and the unknown breakdown (extends the census, which does not describe the
// capture yet). DIAGNOSTIC only, the picture never changes. Std only (host tests quest/occ/tests/occ_cap_tests.cpp,
// host replay quest/occ/tests/occ_vio_replay.cpp; parser quest/tools/occ/occ_truth_report.py).
//
// The aggregate 'occ-split v=3' line cannot name the draw behind a violation (vf / vz / vt). With
// gta4_quest_occ_split_vio_log N (default 0 = off) the renderer keeps, on split frames only and only while some kind
// still has budget, one SplitCap per noted draw (quest/occ/occ_split_rec.inc OccSplitDraw: everything ClassifyEye and
// the tests read, plus the draw's identity), and at the slot's fence logs the first N violating draw-eyes of each kind
// per launch (at most kVioPerFence per fence) as a group of lines with one (L, id): L is a per-launch token (ids restart
// at 0 on every launch; a stream with two launches keeps them apart):
//   occ-split vio       the hit (kind, eye, frame, draw ordinal, scope, query words, the note) + the draw (VS module,
//                       topology, restart, indices, POSITION format, bound status and box, triangle subset)
//   occ-split vio-view  the views (viewport words, scissor, eye windows, NdCullView per eye, depth range), the
//                       fixed-function depth state, the target
//   occ-split vio-clip  per logged eye: the 8 clip-space corners (value and error) ClassifyEye read
//   occ-split vio-forms per logged eye: the 4 affine gl_Position forms (NdAff c / m / e) its corners came from (fe =
//                       whose forms: the eye itself, or 0 under negative control 1) and the eye's 28-float push block
//                       (the stereo eye block the slice read; the VS / shared constant banks are NOT logged: hashing
//                       ~5 KB per noted draw would cost the recorder milliseconds per frame, and replaying Evaluate needs
//                       the module's SPIR-V anyway)
// Every float is the hex of its bits: the host replay (ParseVioLine + ReplayEye) recomputes the 8 corners from the
// logged box and forms (CapClipVertex = nd_cull_probe.inc NdCullClipVertex, pinned by the host test; the Android build
// has -ffp-contract=off, so bit for bit) and re-runs ClassifyEye on the logged corners / view: both must reproduce the
// logged values bit for bit (else the capture is incomplete or the build differs).
// With gta4_quest_occ_split_unk_top N the fence also adds the window's unknown opaque draws by (VS module, reason,
// sub-reason) and OccSplitLog prints the N largest by indices ('occ-split unk' line).
// a hit whose draw reached its constant banks also logs occ-split vio-bank the VS bank's c8..c11 and c64..c69 (the bus'
//   words; '-' past the uploaded prefix), the shared
//                       bank's vec4 33..36 and the banks' identity (CapBanks: ring 0 / frame arena 1 / none 2 and the
//                       byte offset in that buffer, the VS prefix size) - a few words, not the ~5 KB banks
// (an older stream has no such line; the replay and the parser read it when present and never require it).
//
// Mutation hooks (OCC_CAP_MUTANT = 1..9, host tests only): 1 a float logged in decimal (%g) instead of its bits, 2 the
// clip corners of the wrong eye logged, 3 the vz hit drops its eye, 4 the unknown breakdown ignores the reason, 5 the
// replay accepts on the eye bits only, 6 the identity logs flag / effective restart swapped, 7 two fixed-function words
// swapped, 8 the replay never recomputes the corners, 9 the parser drops the launch token from the key;
// 10 c7..c10 logged as c8..c11, 11 c64..c69 read past the uploaded VS prefix.
#pragma once

#include <algorithm>
#include <bit>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../deferred/nd_c1_clip.h"
#include "../deferred/nd_tri_cull.h"
#include "../deferred/nd_vs_slice.h"
#include "occ_split_logic.h"

#ifndef OCC_CAP_MUTANT
#define OCC_CAP_MUTANT 0
#endif

namespace quest_occ {

inline constexpr uint32_t kVioLogMax = 64;    // gta4_quest_occ_split_vio_log range (per kind per launch)
inline constexpr uint32_t kVioPerFence = 16;  // hits logged per fence at most (the rest wait: budget is not spent)
inline constexpr uint32_t kVioHitCap = 1024;  // hits AddFrame keeps per frame (reserved once)
inline constexpr uint32_t kUnkTopMax = 32;    // gta4_quest_occ_split_unk_top range
// (kVioF / kVioZ / kVioT, kVioName and VioHit live in occ_split_logic.h: SplitWindow::AddFrame fills them)

// Sub-reasons of an unknown draw (SplitCap::sub): where OccSplitDraw gave up inside reason 'slice' (and 'pos').
enum : uint8_t {
  kSubNone = 0,
  kSubNoBits,     // no geometry / depth / triangle bit
  kSubVsNull,     // no vertex shader resource
  kSubVsOverride, // the VS has an override entry
  kSubVsLate,     // the VS module is late (not the registered one)
  kSubVsVidx,     // the VS reads VertexIndex / InstanceIndex
  kSubNoSpirv,    // no kept SPIR-V for the final VS (gta4_quest_nd_cull_probe_keep, or registered after the census)
  kSubBuild,      // the slice refused the module (SplitCap::why = NdVsSlice::Refuse)
  kSubPush,       // no push-constant addresses recorded
  kSubBank,       // the VS / shared bank is not in the worker ring or the frame arena
  kSubEval,       // the slice refused this draw's evaluation (SplitCap::why = NdVsSlice::Refuse, Evaluate)
  kSubPosAttr,    // 'pos': the location-0 attribute is not the bounds' POSITION 0
  kSubPosComps,   // 'pos': the POSITION is not 3 components (FLOAT4: the slice reads w = 1)
  kSubCount
};
inline constexpr const char* kSubName[kSubCount] = {"-",       "bits",  "vsnull", "vsover", "vslate",
                                                    "vsvidx",  "nospv", "build",  "push",   "bank",
                                                    "eval",    "attr",  "comps"};

struct SplitCap {
  uint32_t unk = 0, sub = 0, why = 0;  // unknown reason (kUnk*), sub-reason (kSub*), slice refusal
  uint64_t vs_hash = 0, code_hash = 0;
  char vs_name[40] = {};
  // the draw (guest command): primitive type, restart flag / effective (C1RestartEffective) / index, 32-bit indices,
  // index count / start / base vertex, the host index count of the Vulkan draw, FNV-1a of the first <= 64 guest indices
  uint32_t prim = 0, rflag = 0, reff = 0, rindex = 0, i32 = 0, count = 0, start = 0, host_count = 0;
  int32_t base = 0;
  uint64_t ih = 0;
  // the bounds' POSITION (usage 0 index 0): type, offset, stream, stride, float components
  uint32_t pos_type = 0, pos_off = 0, pos_stream = 0, stride = 0, comps = 0;
  uint32_t bst = 0, nonfinite = 0;  // NdCensusBounds status, its nonfinite flag
  float mn[3] = {0, 0, 0}, mx[3] = {0, 0, 0};  // the box ClassifyEye read (after negative control 2)
  uint32_t aff_ok = 0;
  ::quest_nd::NdAff aff[2][4] = {};
  uint32_t form_eye[2] = {0, 1};      // the forms each eye's corners used (negative control 1: 0, 0)
  uint32_t corners_ok = 0;
  ::quest_nd::NdClipVertex corners[2][8] = {};
  uint32_t view_ok = 0;
  ::quest_nd::NdCullView view[2] = {};
  uint32_t info = 0, win_on = 0, neg = 0;
  int32_t win_y0[2] = {0, 0};
  double dmin = 0.0, dmax = 1.0;
  uint32_t vp[6] = {};
  int64_t sc[4] = {};
  int32_t win[2][4] = {};  // x, y, w, h (after negative control 4)
  // fixed function: depth enable / function / write, bias enable / bits / slope bits, clamp, -1..1, colour write mask,
  // alpha test, alpha to mask, polygon mode
  uint32_t ff[12] = {};
  uint32_t tw = 0, th = 0, samples = 0;
  uint32_t eye_bits[2] = {0, 0};
  uint32_t tri_ran = 0, tri_lo = 0, tri_hi = 0, tri_n = 0, tri_kept[2] = {0, 0};
  uint32_t blk_ok = 0;
  float blk[2][28] = {};  // the stereo eye blocks (push constants 64..176) the slice read per eye
  // (CapBanks; the 'occ-split vio-bank' line): constant words and the banks' identity
  uint32_t bank_ok = 0, c64_ok = 0;
  float c8[16] = {}, c64[24] = {}, s33[16] = {};  // VS c8..c11, VS c64..c69, shared vec4 33..36
  uint32_t bank_src[2] = {2, 2};                  // VS / shared: 0 worker ring, 1 frame arena, 2 none
  uint64_t bank_off[2] = {0, 0};                  // ... the byte offset in it
  uint32_t vs_bytes = 0;                          // the VS bank's uploaded prefix
};

// The bank words a violating draw read (vs / sh: the banks' bytes, vs_bytes / sh_bytes their sizes; src / off their
// buffers). c64..c69 only when inside the uploaded VS prefix (else c64_ok 0); nothing without both banks.
inline void CapBanks(SplitCap& c, const uint8_t* vs, uint32_t vs_bytes, const uint8_t* sh, uint32_t sh_bytes,
                     const uint32_t src[2], const uint64_t off[2]) {
  c.vs_bytes = vs_bytes;
  for (int b = 0; b < 2; ++b) c.bank_src[b] = src[b], c.bank_off[b] = off[b];
  if (!vs || !sh || vs_bytes < 12 * 16 || sh_bytes < 37 * 16) return;
#if OCC_CAP_MUTANT == 10
  std::memcpy(c.c8, vs + 7 * 16, sizeof(c.c8));  // MUTANT 10: c7..c10 logged as c8..c11
#else
  std::memcpy(c.c8, vs + 8 * 16, sizeof(c.c8));
#endif
  std::memcpy(c.s33, sh + 33 * 16, sizeof(c.s33));
#if OCC_CAP_MUTANT == 11
  c.c64_ok = vs_bytes >= 64 * 16 ? 1u : 0u;  // MUTANT 11: c64..c69 read past the uploaded prefix
#else
  c.c64_ok = vs_bytes >= 70 * 16 ? 1u : 0u;
#endif
  if (c.c64_ok) std::memcpy(c.c64, vs + 64 * 16, sizeof(c.c64));
  c.bank_ok = 1;
}

// FNV-1a over bytes.
inline uint64_t Fnv(const uint8_t* p, size_t n, uint64_t h = 1469598103934665603ull) {
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
  return h;
}

// The draw's identity (the recorder's guest command fields; host-testable so the logged order is pinned): primitive,
// restart flag / index and the effective restart the host applies (C1RestartEffective, graphics_system.cpp
// RecordIndexedPrimitive), index count / start / base vertex, 32-bit indices, FNV-1a of the first <= 64 guest indices
// (ib: the index buffer's bytes; none or out of range: ih stays 0).
inline void CapDrawIdentity(SplitCap& c, uint32_t prim, bool rflag, uint32_t rindex, uint32_t count, uint32_t start,
                            int32_t base, bool i32, const uint8_t* ib, size_t ib_size) {
  c.prim = prim, c.rindex = rindex, c.count = count, c.start = start, c.base = base, c.i32 = i32 ? 1u : 0u;
  const bool eff = ::quest_nd::C1RestartEffective(rflag, prim, i32, rindex);
#if OCC_CAP_MUTANT == 6
  c.rflag = eff ? 1u : 0u, c.reff = rflag ? 1u : 0u;  // MUTANT 6: flag / effective swapped
#else
  c.rflag = rflag ? 1u : 0u, c.reff = eff ? 1u : 0u;
#endif
  c.ih = 0;
  if (ib) {
    const uint64_t el = i32 ? 4 : 2, n = std::min<uint64_t>(count, 64), at = uint64_t(start) * el;
    if (at + n * el <= ib_size) c.ih = Fnv(ib + at, size_t(n * el));
  }
}
// The fixed-function words in the logged order: depth enable / function / write, bias enable / bits / slope bits,
// clamp, -1..1 clip space, colour write mask, alpha test, alpha to mask, polygon mode (NativeFixedFunctionState's
// field names; a template so the host test pins the order with a stand-in struct).
template <class FF>
inline void CapFixedFunction(const FF& ff, uint32_t out[12]) {
  const uint32_t w[12] = {static_cast<uint32_t>(ff.depth_enable),
                          static_cast<uint32_t>(ff.depth_function),
#if OCC_CAP_MUTANT == 7
                          ff.depth_bias_enable ? 1u : 0u,  // MUTANT 7: write / bias enable swapped
                          static_cast<uint32_t>(ff.depth_write_enable),
#else
                          static_cast<uint32_t>(ff.depth_write_enable),
                          ff.depth_bias_enable ? 1u : 0u,
#endif
                          static_cast<uint32_t>(ff.depth_bias_bits),
                          static_cast<uint32_t>(ff.slope_scaled_depth_bias_bits),
                          static_cast<uint32_t>(ff.depth_clamp_enable),
                          static_cast<uint32_t>(ff.negative_one_to_one_clip_space),
                          static_cast<uint32_t>(ff.color_write_mask),
                          static_cast<uint32_t>(ff.alpha_test_enable),
                          static_cast<uint32_t>(ff.alpha_to_mask_enable),
                          static_cast<uint32_t>(ff.polygon_mode)};
  std::memcpy(out, w, sizeof(w));
}
// A copy of nd_cull_probe.inc NdCullClipVertex (that one sits in an anonymous namespace of a renderer .inc): the
// replay recomputes the logged corners with it. occ_cap_tests.cpp compares it bit for bit with the production body
// (extracted from the checkout by extract_clip_vertex.py), so a change there fails the host suite.
inline void CapClipVertex(const ::quest_nd::NdAff aff[4], const double p[4], bool ok, ::quest_nd::NdClipVertex& out) {
  out.ok = ok;
  if (!ok) return;
  const double ap[4] = {std::fabs(p[0]), std::fabs(p[1]), std::fabs(p[2]), std::fabs(p[3])};
  for (int j = 0; j < 4; ++j) {
    const ::quest_nd::NdAff& a = aff[j];
    out.v[j] = a.c[0] * p[0] + a.c[1] * p[1] + a.c[2] * p[2] + a.c[3] * p[3] + a.c[4];
    const double e = a.e[0] * ap[0] + a.e[1] * ap[1] + a.e[2] * ap[2] + a.e[3] * ap[3] + a.e[4];
    const double m = a.m[0] * ap[0] + a.m[1] * ap[1] + a.m[2] * ap[2] + a.m[3] * ap[3] + a.m[4];
    out.e[j] = 4.0 * e + m * (1.0 / 262144.0) + 1e-30;
    out.ok &= std::isfinite(out.v[j]) && std::isfinite(out.e[j]);
  }
}

namespace cap_detail {
inline void Hd(std::string& s, double d) {
  char b[24];
#if OCC_CAP_MUTANT == 1
  std::snprintf(b, sizeof(b), "%.6g", d);  // MUTANT 1: decimal, not the bits
#else
  std::snprintf(b, sizeof(b), "%016llx", (unsigned long long)std::bit_cast<uint64_t>(d));
#endif
  s += b;
}
inline void Hf(std::string& s, float f) {
  char b[16];
  std::snprintf(b, sizeof(b), "%08x", std::bit_cast<uint32_t>(f));
  s += b;
}
inline void Num(std::string& s, long long v) { s += std::to_string(v); }
inline void Hx(std::string& s, unsigned long long v) {
  char b[24];
  std::snprintf(b, sizeof(b), "%llx", v);
  s += b;
}
inline void H16(std::string& s, unsigned long long v) {
  char b[24];
  std::snprintf(b, sizeof(b), "%016llx", v);
  s += b;
}
inline std::string Clean(const char* name) {
  std::string out;
  for (const char* c = name; *c && out.size() < 39; ++c)
    out += (std::isalnum(uint8_t(*c)) || *c == '_' || *c == '.' || *c == '-') ? *c : '_';
  return out.empty() ? "-" : out;
}
}  // namespace cap_detail

// The eyes whose corners / forms a hit logs.
inline int HitEyes(const VioHit& h, int out[2]) {
  if (h.eye >= 2) {
    out[0] = 0, out[1] = 1;
    return 2;
  }
  out[0] = h.eye;
  return 1;
}

// The group of lines of one hit (cap: the draw's SplitCap, null when the draw had none: a run / no note).
// launch: the per-launch token (L=, hex) every line of the group carries.
inline std::vector<std::string> FormatVio(uint64_t launch, uint32_t id, const VioHit& h, uint64_t frame, const Draw& d,
                                          Verdict v, const QueryResult& ql, const QueryResult& qr, const SplitCap* cap) {
  using namespace cap_detail;
  std::vector<std::string> lines;
  const auto head = [&](const char* kind) {
    std::string t = kind;
    t += " v=1 id=", Num(t, id);
    t += " L=", Hx(t, launch);
    return t;
  };
  std::string s = head("occ-split vio");
  s += " kind=";
  s += kVioName[h.kind < kVioKinds ? h.kind : 0];
  s += " eye=", Num(s, h.eye);
  s += " f=", Num(s, (long long)frame);
  s += " k=", Num(s, h.k);
  s += " scope=", Num(s, d.sp.scope);
  s += " mode=", Num(s, d.mode);
  s += " cls=", Hx(s, d.cls);
  s += " verdict=", Num(s, v);
  s += " q=", Num(s, (long long)ql.value), s += ",", Num(s, (long long)ql.avail), s += ",",
      Num(s, (long long)qr.value), s += ",", Num(s, (long long)qr.avail);
  s += " word=", Hx(s, d.sp.word);
  s += " st=", Hx(s, d.sp.st);
  s += " unk=", Num(s, d.sp.Unk());
  s += " rect=";
  for (int e = 0; e < 2; ++e)
    for (int i = 0; i < 4; ++i) s += (e || i) ? "," : "", Num(s, d.sp.rect[e][i]);
  s += " z=";
  for (int e = 0; e < 2; ++e) {
    if (e) s += ",";
    Hf(s, d.sp.zn[e]), s += ",", Hf(s, d.sp.zf[e]), s += ",", Hf(s, d.sp.zp[e]);
  }
  s += " dz=", Hd(s, h.near_max), s += ",", Hd(s, h.margin);
  s += " tsz=", Num(s, d.sp.tw), s += ",", Num(s, d.sp.th);
  s += " ind=", Num(s, d.indices);
  s += " cap=", Num(s, cap ? 1 : 0);
  if (cap) {
    const SplitCap& c = *cap;
    s += " vs=" + Clean(c.vs_name);
    s += " vsh=", H16(s, c.vs_hash);
    s += " code=", H16(s, c.code_hash);
    s += " prim=", Num(s, c.prim);
    s += " rs=", Num(s, c.rflag), s += ",", Num(s, c.reff), s += ",", Hx(s, c.rindex);
    s += " i32=", Num(s, c.i32);
    s += " ic=", Num(s, c.count), s += ",", Num(s, c.start), s += ",", Num(s, c.base), s += ",", Num(s, c.host_count);
    s += " ih=", H16(s, c.ih);
    s += " pos=", Hx(s, c.pos_type), s += ",", Num(s, c.pos_off), s += ",", Num(s, c.pos_stream), s += ",",
        Num(s, c.stride), s += ",", Num(s, c.comps);
    s += " bst=", Num(s, c.bst), s += ",", Num(s, c.nonfinite);
    s += " box=";
    for (int a = 0; a < 3; ++a) Hf(s, c.mn[a]), s += ",";
    for (int a = 0; a < 3; ++a) Hf(s, c.mx[a]), s += a < 2 ? "," : "";
    s += " tri=", Num(s, c.tri_ran), s += ",", Num(s, c.tri_lo), s += ",", Num(s, c.tri_hi), s += ",",
        Num(s, c.tri_n), s += ",", Num(s, c.tri_kept[0]), s += ",", Num(s, c.tri_kept[1]);
    s += " eb=", Hx(s, c.eye_bits[0]), s += ",", Hx(s, c.eye_bits[1]);
    s += " sub=", Num(s, c.sub), s += ",", Num(s, c.why);
  }
  lines.push_back(s);
  if (!cap) return lines;
  const SplitCap& c = *cap;
  s = head("occ-split vio-view");
  s += " neg=", Num(s, c.neg);
  s += " fe=", Num(s, c.form_eye[0]), s += ",", Num(s, c.form_eye[1]);
  s += " info=", Hx(s, c.info);
  s += " won=", Num(s, c.win_on);
  s += " wy=", Num(s, c.win_y0[0]), s += ",", Num(s, c.win_y0[1]);
  s += " dr=", Hd(s, c.dmin), s += ",", Hd(s, c.dmax);
  s += " vp=";
  for (int i = 0; i < 6; ++i) s += i ? "," : "", Hx(s, c.vp[i]);
  s += " sc=";
  for (int i = 0; i < 4; ++i) s += i ? "," : "", Num(s, c.sc[i]);
  s += " win=";
  for (int e = 0; e < 2; ++e)
    for (int i = 0; i < 4; ++i) s += (e || i) ? "," : "", Num(s, c.win[e][i]);
  s += " ff=";
  for (int i = 0; i < 12; ++i) s += i ? "," : "", Hx(s, c.ff[i]);
  s += " tgt=", Num(s, c.tw), s += ",", Num(s, c.th), s += ",", Num(s, c.samples);
  s += " vok=", Num(s, c.view_ok), s += ",", Num(s, c.aff_ok), s += ",", Num(s, c.corners_ok);
  for (int e = 0; e < 2; ++e) {
    const ::quest_nd::NdCullView& w = c.view[e];
    s += e ? " view1=" : " view0=";
    const double dv[8] = {w.hx, w.ox, w.hy, w.oy, w.vx0, w.vx1, w.vy0, w.vy1};
    for (int i = 0; i < 8; ++i) Hd(s, dv[i]), s += ",";
    const int32_t iv[8] = {w.sx0, w.sx1, w.sy0, w.sy1, w.ex0, w.ex1, w.ey0, w.ey1};
    for (int i = 0; i < 8; ++i) Num(s, iv[i]), s += ",";
    Num(s, w.z_mode), s += ",", Num(s, w.cull), s += ",", Num(s, w.front_ccw ? 1 : 0), s += ",",
        Num(s, w.single_sample ? 1 : 0);
  }
  lines.push_back(s);
  int eyes[2];
  const int ne = HitEyes(h, eyes);
  for (int q = 0; q < ne; ++q) {
#if OCC_CAP_MUTANT == 2
    const int e = 1 - eyes[q];  // MUTANT 2: the other eye's corners
#else
    const int e = eyes[q];
#endif
    s = head("occ-split vio-clip");
    s += " eye=", Num(s, eyes[q]);
    s += " c=";
    for (int i = 0; i < 8; ++i) {
      for (int j = 0; j < 4; ++j) Hd(s, c.corners[e][i].v[j]), s += ",";
      for (int j = 0; j < 4; ++j) Hd(s, c.corners[e][i].e[j]), s += (i < 7 || j < 3) ? "," : "";
    }
    lines.push_back(s);
  }
  for (int q = 0; q < ne; ++q) {
    const int e = eyes[q];
    const uint32_t fe = c.form_eye[e] < 2 ? c.form_eye[e] : uint32_t(e);
    s = head("occ-split vio-forms");
    s += " eye=", Num(s, e);
    s += " fe=", Num(s, fe);
    s += " a=";
    for (int j = 0; j < 4; ++j) {
      const ::quest_nd::NdAff& a = c.aff[fe][j];
      for (int i = 0; i < 5; ++i) Hd(s, a.c[i]), s += ",";
      for (int i = 0; i < 5; ++i) Hd(s, a.m[i]), s += ",";
      for (int i = 0; i < 5; ++i) Hd(s, a.e[i]), s += (j < 3 || i < 4) ? "," : "";
    }
    s += " bok=", Num(s, c.blk_ok);
    s += " blk=";
    for (int i = 0; i < 28; ++i) s += i ? "," : "", Hf(s, c.blk[e][i]);
    lines.push_back(s);
  }
  if (c.bank_ok) {
    s = head("occ-split vio-bank");
    s += " bk=", Num(s, c.bank_src[0]), s += ",", Hx(s, uint32_t(c.bank_off[0])), s += ",", Num(s, c.bank_src[1]),
        s += ",", Hx(s, uint32_t(c.bank_off[1])), s += ",", Num(s, c.vs_bytes);
    s += " c8=";
    for (int i = 0; i < 16; ++i) s += i ? "," : "", Hf(s, c.c8[i]);
    s += " c64=";
    if (c.c64_ok)
      for (int i = 0; i < 24; ++i) s += i ? "," : "", Hf(s, c.c64[i]);
    else
      s += "-";
    s += " s33=";
    for (int i = 0; i < 16; ++i) s += i ? "," : "", Hf(s, c.s33[i]);
    lines.push_back(s);
  }
  return lines;
}

// ---- the host side: parse a group of lines back and re-run the classifier ----
struct VioRecord {
  uint64_t launch = 0;  // L= (0: a line without it)
  uint32_t id = 0;
  std::string kind;
  uint32_t eye = 0, k = 0, cap = 0;
  uint64_t frame = 0;
  uint32_t scope = 0, mode = 0, cls = 0, verdict = 0, word = 0, st = 0, unk = 0, ind = 0, tsz[2] = {0, 0};
  uint64_t q[4] = {0, 0, 0, 0};  // left value / avail, right value / avail
  int16_t rect[2][4] = {};
  float zn[2] = {}, zf[2] = {}, zp[2] = {};
  double near_max = 0, margin = 0;
  SplitCap c;
  bool have_line[4] = {false, false, false, false};  // vio, view, clip, forms
  bool have_eye_clip[2] = {false, false};
  bool have_forms[2] = {false, false};  // c.aff[f] read from a forms line (f = its fe)
  bool have_blk[2] = {false, false};
  bool have_bank = false;  // A vio-bank line (optional)
};
using VioKey = std::pair<uint64_t, uint32_t>;  // (launch, id)
using VioRecs = std::map<VioKey, VioRecord>;
namespace cap_detail {
inline std::unordered_map<std::string, std::string> Kv(const std::string& line) {
  std::unordered_map<std::string, std::string> kv;
  size_t i = 0;
  while (i < line.size()) {
    while (i < line.size() && line[i] == ' ') ++i;
    size_t j = line.find(' ', i);
    if (j == std::string::npos) j = line.size();
    const std::string tok = line.substr(i, j - i);
    const size_t eq = tok.find('=');
    if (eq != std::string::npos) kv[tok.substr(0, eq)] = tok.substr(eq + 1);
    i = j;
  }
  return kv;
}
inline std::vector<std::string> Split(const std::string& s) {
  std::vector<std::string> out;
  size_t i = 0;
  while (true) {
    const size_t j = s.find(',', i);
    out.push_back(s.substr(i, j == std::string::npos ? std::string::npos : j - i));
    if (j == std::string::npos) break;
    i = j + 1;
  }
  return out;
}
inline double Pd(const std::string& t) { return std::bit_cast<double>(uint64_t(std::strtoull(t.c_str(), nullptr, 16))); }
inline float Pf(const std::string& t) { return std::bit_cast<float>(uint32_t(std::strtoul(t.c_str(), nullptr, 16))); }
inline long long Pi(const std::string& t) { return std::strtoll(t.c_str(), nullptr, 10); }
inline unsigned long long Px(const std::string& t) { return std::strtoull(t.c_str(), nullptr, 16); }
// a comma list of exactly n fields (else throws: the line is malformed)
inline std::vector<std::string> SplitN(const std::unordered_map<std::string, std::string>& kv, const char* key,
                                       size_t n) {
  std::vector<std::string> v = Split(kv.at(key));
  if (v.size() != n) throw 0;
  return v;
}
}  // namespace cap_detail

// Feeds one log line (anything before "occ-split vio" is ignored); records by (launch, id). False: not a vio line /
// malformed. Every field FormatVio writes is read back (the host test compares the whole record).
inline bool ParseVioLine(const std::string& raw, VioRecs& recs) {
  using namespace cap_detail;
  const size_t at = raw.find("occ-split vio");
  if (at == std::string::npos) return false;
  const std::string line = raw.substr(at);
  const auto kv = Kv(line);
  if (!kv.count("id") || !kv.count("v") || kv.at("v") != "1") return false;
#if OCC_CAP_MUTANT == 9
  const uint64_t launch = 0;  // MUTANT 9: the launch token not in the key
#else
  const uint64_t launch = kv.count("L") ? uint64_t(Px(kv.at("L"))) : 0;
#endif
  const uint32_t id = uint32_t(Pi(kv.at("id")));
  VioRecord& r = recs[VioKey{launch, id}];
  r.launch = launch, r.id = id;
  try {
    if (line.rfind("occ-split vio ", 0) == 0) {
      r.have_line[0] = true;
      r.kind = kv.at("kind");
      r.eye = uint32_t(Pi(kv.at("eye")));
      r.frame = uint64_t(Pi(kv.at("f")));
      r.k = uint32_t(Pi(kv.at("k")));
      r.scope = uint32_t(Pi(kv.at("scope")));
      r.mode = uint32_t(Pi(kv.at("mode")));
      r.cls = uint32_t(Px(kv.at("cls")));
      r.verdict = uint32_t(Pi(kv.at("verdict")));
      const auto q = SplitN(kv, "q", 4);
      for (int i = 0; i < 4; ++i) r.q[i] = uint64_t(Pi(q[i]));
      r.word = uint32_t(Px(kv.at("word")));
      r.st = uint32_t(Px(kv.at("st")));
      r.unk = uint32_t(Pi(kv.at("unk")));
      const auto tsz = SplitN(kv, "tsz", 2);
      r.tsz[0] = uint32_t(Pi(tsz[0])), r.tsz[1] = uint32_t(Pi(tsz[1]));
      r.ind = uint32_t(Pi(kv.at("ind")));
      r.cap = uint32_t(Pi(kv.at("cap")));
      const auto rc = SplitN(kv, "rect", 8);
      const auto z = SplitN(kv, "z", 6);
      const auto dz = SplitN(kv, "dz", 2);
      for (int e = 0; e < 2; ++e) {
        for (int i = 0; i < 4; ++i) r.rect[e][i] = int16_t(Pi(rc[e * 4 + i]));
        r.zn[e] = Pf(z[e * 3]), r.zf[e] = Pf(z[e * 3 + 1]), r.zp[e] = Pf(z[e * 3 + 2]);
      }
      r.near_max = Pd(dz[0]), r.margin = Pd(dz[1]);
      if (r.cap) {
        SplitCap& c = r.c;
        std::snprintf(c.vs_name, sizeof(c.vs_name), "%s", kv.at("vs").c_str());
        c.vs_hash = Px(kv.at("vsh")), c.code_hash = Px(kv.at("code"));
        c.prim = uint32_t(Pi(kv.at("prim")));
        const auto rs = SplitN(kv, "rs", 3);
        c.rflag = uint32_t(Pi(rs[0])), c.reff = uint32_t(Pi(rs[1])), c.rindex = uint32_t(Px(rs[2]));
        c.i32 = uint32_t(Pi(kv.at("i32")));
        const auto ic = SplitN(kv, "ic", 4);
        c.count = uint32_t(Pi(ic[0])), c.start = uint32_t(Pi(ic[1])), c.base = int32_t(Pi(ic[2]));
        c.host_count = uint32_t(Pi(ic[3]));
        c.ih = Px(kv.at("ih"));
        const auto pos = SplitN(kv, "pos", 5);
        c.pos_type = uint32_t(Px(pos[0])), c.pos_off = uint32_t(Pi(pos[1])), c.pos_stream = uint32_t(Pi(pos[2]));
        c.stride = uint32_t(Pi(pos[3])), c.comps = uint32_t(Pi(pos[4]));
        const auto bst = SplitN(kv, "bst", 2);
        c.bst = uint32_t(Pi(bst[0])), c.nonfinite = uint32_t(Pi(bst[1]));
        const auto box = SplitN(kv, "box", 6);
        for (int a = 0; a < 3; ++a) c.mn[a] = Pf(box[a]), c.mx[a] = Pf(box[3 + a]);
        const auto tri = SplitN(kv, "tri", 6);
        c.tri_ran = uint32_t(Pi(tri[0])), c.tri_lo = uint32_t(Pi(tri[1])), c.tri_hi = uint32_t(Pi(tri[2]));
        c.tri_n = uint32_t(Pi(tri[3])), c.tri_kept[0] = uint32_t(Pi(tri[4])), c.tri_kept[1] = uint32_t(Pi(tri[5]));
        const auto eb = SplitN(kv, "eb", 2);
        c.eye_bits[0] = uint32_t(Px(eb[0])), c.eye_bits[1] = uint32_t(Px(eb[1]));
        const auto sub = SplitN(kv, "sub", 2);
        c.sub = uint32_t(Pi(sub[0])), c.why = uint32_t(Pi(sub[1]));
      }
    } else if (line.rfind("occ-split vio-view ", 0) == 0) {
      r.have_line[1] = true;
      SplitCap& c = r.c;
      c.neg = uint32_t(Pi(kv.at("neg")));
      const auto fe = SplitN(kv, "fe", 2);
      c.form_eye[0] = uint32_t(Pi(fe[0])), c.form_eye[1] = uint32_t(Pi(fe[1]));
      c.info = uint32_t(Px(kv.at("info")));
      c.win_on = uint32_t(Pi(kv.at("won")));
      const auto wy = SplitN(kv, "wy", 2);
      c.win_y0[0] = int32_t(Pi(wy[0])), c.win_y0[1] = int32_t(Pi(wy[1]));
      const auto dr = SplitN(kv, "dr", 2);
      c.dmin = Pd(dr[0]), c.dmax = Pd(dr[1]);
      const auto vp = SplitN(kv, "vp", 6);
      for (int i = 0; i < 6; ++i) c.vp[i] = uint32_t(Px(vp[i]));
      const auto sc = SplitN(kv, "sc", 4);
      for (int i = 0; i < 4; ++i) c.sc[i] = int64_t(Pi(sc[i]));
      const auto win = SplitN(kv, "win", 8);
      for (int e = 0; e < 2; ++e)
        for (int i = 0; i < 4; ++i) c.win[e][i] = int32_t(Pi(win[e * 4 + i]));
      const auto ff = SplitN(kv, "ff", 12);
      for (int i = 0; i < 12; ++i) c.ff[i] = uint32_t(Px(ff[i]));
      const auto tgt = SplitN(kv, "tgt", 3);
      c.tw = uint32_t(Pi(tgt[0])), c.th = uint32_t(Pi(tgt[1])), c.samples = uint32_t(Pi(tgt[2]));
      const auto vok = SplitN(kv, "vok", 3);
      c.view_ok = uint32_t(Pi(vok[0])), c.aff_ok = uint32_t(Pi(vok[1])), c.corners_ok = uint32_t(Pi(vok[2]));
      for (int e = 0; e < 2; ++e) {
        const auto w = SplitN(kv, e ? "view1" : "view0", 20);
        ::quest_nd::NdCullView& v = c.view[e];
        double* dv[8] = {&v.hx, &v.ox, &v.hy, &v.oy, &v.vx0, &v.vx1, &v.vy0, &v.vy1};
        for (int i = 0; i < 8; ++i) *dv[i] = Pd(w[i]);
        int32_t* iv[8] = {&v.sx0, &v.sx1, &v.sy0, &v.sy1, &v.ex0, &v.ex1, &v.ey0, &v.ey1};
        for (int i = 0; i < 8; ++i) *iv[i] = int32_t(Pi(w[8 + i]));
        v.z_mode = uint8_t(Pi(w[16])), v.cull = uint8_t(Pi(w[17]));
        v.front_ccw = Pi(w[18]) != 0, v.single_sample = Pi(w[19]) != 0;
      }
    } else if (line.rfind("occ-split vio-clip ", 0) == 0) {
      r.have_line[2] = true;
      const uint32_t e = uint32_t(Pi(kv.at("eye")));
      const auto cv = SplitN(kv, "c", 64);
      if (e > 1) return false;
      r.have_eye_clip[e] = true;
      for (int i = 0; i < 8; ++i) {
        ::quest_nd::NdClipVertex& p = r.c.corners[e][i];
        for (int j = 0; j < 4; ++j) p.v[j] = Pd(cv[i * 8 + j]), p.e[j] = Pd(cv[i * 8 + 4 + j]);
        p.ok = true;
      }
    } else if (line.rfind("occ-split vio-forms ", 0) == 0) {
      r.have_line[3] = true;
      const uint32_t e = uint32_t(Pi(kv.at("eye")));
      const uint32_t f = kv.count("fe") ? uint32_t(Pi(kv.at("fe"))) : e;
      const auto a = SplitN(kv, "a", 60);
      if (e > 1 || f > 1) return false;
      r.have_forms[f] = true;
      for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 5; ++i) {
          r.c.aff[f][j].c[i] = Pd(a[j * 15 + i]);
          r.c.aff[f][j].m[i] = Pd(a[j * 15 + 5 + i]);
          r.c.aff[f][j].e[i] = Pd(a[j * 15 + 10 + i]);
        }
      if (kv.count("blk")) {
        const auto b = SplitN(kv, "blk", 28);
        for (int i = 0; i < 28; ++i) r.c.blk[e][i] = Pf(b[i]);
        r.c.blk_ok = uint32_t(Pi(kv.at("bok")));
        r.have_blk[e] = true;
      }
    } else if (line.rfind("occ-split vio-bank ", 0) == 0) {
      const auto bk = SplitN(kv, "bk", 5);
      r.c.bank_src[0] = uint32_t(Pi(bk[0])), r.c.bank_off[0] = Px(bk[1]);
      r.c.bank_src[1] = uint32_t(Pi(bk[2])), r.c.bank_off[1] = Px(bk[3]);
      r.c.vs_bytes = uint32_t(Pi(bk[4]));
      const auto c8 = SplitN(kv, "c8", 16), s33 = SplitN(kv, "s33", 16);
      for (int i = 0; i < 16; ++i) r.c.c8[i] = Pf(c8[i]), r.c.s33[i] = Pf(s33[i]);
      r.c.c64_ok = kv.at("c64") != "-" ? 1u : 0u;
      if (r.c.c64_ok) {
        const auto c64 = SplitN(kv, "c64", 24);
        for (int i = 0; i < 24; ++i) r.c.c64[i] = Pf(c64[i]);
      }
      r.c.bank_ok = 1;
      r.have_bank = true;
    } else {
      return false;
    }
  } catch (...) {
    return false;
  }
  return true;
}

// The replay of one logged eye.
//   corners: the 8 corners recomputed from the logged box and the forms that eye used (CapClipVertex, bit for bit
//            against the logged ones: a difference means the box / forms on the line are not what produced the
//            corners - the capture or the build is inconsistent); n/a when the record has no box or forms.
//   ok:      ClassifyEye on the logged corners and view reproduces the logged eye bits, rectangle and depth range
//            bit for bit.
// With both, a verdict "out" on an eye that passed samples is the classifier's input (box, forms = pose / bank, view,
// query attribution), not its arithmetic. The pixel extent of the box (unclamped, before the guard) and the distance
// of the nearest edge of scissor x window say how far "out" the verdict was (a few pixels: snapping / rounding; far:
// the box, the forms, the eye or the query attribution).
struct VioReplay {
  bool ran = false, ok = false;
  bool corners_ran = false, corners_ok = false;
  double corners_dev = 0;  // the largest |recomputed - logged| over v and e of the 8 corners, in units of logged e
  EyeOut out;
  double px[2] = {0, 0}, py[2] = {0, 0};  // pixel extent of the box's corners (no guard), when no corner is NEAR
  double gap = 0;                         // pixels between the box's extent and the scissor x window (> 0: outside)
};
inline VioReplay ReplayEye(const VioRecord& r, int e) {
  VioReplay rp;
  if (e < 0 || e > 1 || !r.have_eye_clip[e] || !r.have_line[1]) return rp;
  rp.ran = true;
  const uint32_t f = r.c.form_eye[e];
#if OCC_CAP_MUTANT == 8
  if (false) {  // MUTANT 8: the corners never recomputed
#else
  if (r.cap && r.have_line[0] && f < 2 && r.have_forms[f]) {
#endif
    rp.corners_ran = true;
    rp.corners_ok = true;
    double p[8][4];
    BoxCorners(r.c.mn, r.c.mx, p);
    for (int i = 0; i < 8; ++i) {
      ::quest_nd::NdClipVertex q;
      CapClipVertex(r.c.aff[f], p[i], true, q);
      const ::quest_nd::NdClipVertex& l = r.c.corners[e][i];
      for (int j = 0; j < 4; ++j) {
        rp.corners_ok = rp.corners_ok && q.ok && std::bit_cast<uint64_t>(q.v[j]) == std::bit_cast<uint64_t>(l.v[j]) &&
                        std::bit_cast<uint64_t>(q.e[j]) == std::bit_cast<uint64_t>(l.e[j]);
        const double unit = std::fabs(l.e[j]) > 0 ? std::fabs(l.e[j]) : 1e-300;
        const double dev = std::max(std::fabs(q.v[j] - l.v[j]), std::fabs(q.e[j] - l.e[j])) / unit;
        rp.corners_dev = std::max(rp.corners_dev, std::isfinite(dev) ? dev : 1e300);
      }
    }
  }
  EyeIn in;
  in.view = r.c.view[e];
  in.win_on = r.c.win_on != 0;
  in.win_y0 = r.c.win_y0[e];
  in.dmin = r.c.dmin, in.dmax = r.c.dmax;
  rp.out = ClassifyEye(r.c.corners[e], in);
#if OCC_CAP_MUTANT == 5
  rp.ok = rp.out.bits == r.c.eye_bits[e];  // MUTANT 5: the eye bits only
#else
  rp.ok = rp.out.bits == r.c.eye_bits[e] && std::memcmp(rp.out.rect, r.rect[e], sizeof(rp.out.rect)) == 0 &&
          std::bit_cast<uint32_t>(rp.out.zn) == std::bit_cast<uint32_t>(r.zn[e]) &&
          std::bit_cast<uint32_t>(rp.out.zf) == std::bit_cast<uint32_t>(r.zf[e]) &&
          std::bit_cast<uint32_t>(rp.out.zp) == std::bit_cast<uint32_t>(r.zp[e]);
#endif
  double wlo = 1e300;
  for (int i = 0; i < 8; ++i) wlo = std::min(wlo, r.c.corners[e][i].v[3] - r.c.corners[e][i].e[3]);
  if (wlo > 0) {
    const ::quest_nd::NdCullView& v = in.view;
    double xlo = 1e300, xhi = -1e300, ylo = 1e300, yhi = -1e300;
    for (int i = 0; i < 8; ++i) {
      const ::quest_nd::NdClipVertex& p = r.c.corners[e][i];
      double lo, hi;
      split_detail::Ratio(p.v[0], p.e[0], p.v[3], p.e[3], &lo, &hi);
      xlo = std::min(xlo, lo), xhi = std::max(xhi, hi);
      split_detail::Ratio(p.v[1], p.e[1], p.v[3], p.e[3], &lo, &hi);
      ylo = std::min(ylo, lo), yhi = std::max(yhi, hi);
    }
    rp.px[0] = v.ox + v.hx * (v.hx >= 0 ? xlo : xhi), rp.px[1] = v.ox + v.hx * (v.hx >= 0 ? xhi : xlo);
    rp.py[0] = v.oy + v.hy * (v.hy >= 0 ? ylo : yhi), rp.py[1] = v.oy + v.hy * (v.hy >= 0 ? yhi : ylo);
    rp.gap = std::max({double(v.ex0) - rp.px[1], rp.px[0] - double(v.ex1), double(v.ey0) - rp.py[1],
                       rp.py[0] - double(v.ey1)});
  }
  return rp;
}

// ---- the unknown breakdown ---------------------------------------------------------------------------------------
struct UnkAgg {
  uint64_t vs_hash = 0;
  uint32_t reason = 0, sub = 0, why = 0;
  char name[40] = {};
  DI di;
};
// The window's unknown answered opaque draws (AddFrame's own rule: opq, both-eye answer, unk = run / note / the note's
// reason) by (VS module, reason, sub-reason, refusal). caps: the frame's records (Draw::sp.cap = index + 1; 0 = none).
inline void AddUnknownByModule(const std::vector<Draw>& draws, const std::vector<Verdict>& v, const SplitCap* caps,
                               size_t ncaps, std::unordered_map<uint64_t, UnkAgg>& agg) {
  const size_t nd = std::min(draws.size(), v.size());
  for (size_t k = 0; k < nd; ++k) {
    const Draw& d = draws[k];
    if (!(GroupMask(d.cls) & (1u << kGOpq)) || !BothEyeAnswer(v[k])) continue;
    const uint32_t w = d.sp.word;
    const uint32_t unk = (d.cls & kClsRun) ? kUnkRun : (w & kSpNoted) ? d.sp.Unk() : kUnkNote;
    if (!unk) continue;
    const SplitCap* c = (d.sp.cap && d.sp.cap <= ncaps && caps) ? &caps[d.sp.cap - 1] : nullptr;
    const uint64_t vs = c ? c->vs_hash : 0;
    const uint32_t sub = c ? c->sub : 0, why = c ? c->why : 0;
#if OCC_CAP_MUTANT == 4
    const uint64_t key = Mix(Mix(vs, 0), uint64_t(sub) << 8 | why);  // MUTANT 4: the reason not in the key
#else
    const uint64_t key = Mix(Mix(vs, unk), uint64_t(sub) << 8 | why);
#endif
    UnkAgg& a = agg[key];
    if (!a.di.d) {
      a.vs_hash = vs, a.reason = unk, a.sub = sub, a.why = why;
      std::snprintf(a.name, sizeof(a.name), "%s", c ? c->vs_name : "-");
    }
    a.di.Add(d.indices);
  }
}
// 'occ-split unk v=1 n=<draws>,<indices> mods=<entries> top=name:vshash:reason:sub:why:draws:indices;...' (the top
// entries by indices; reason / sub by name).
inline std::string FormatUnkLine(const std::unordered_map<uint64_t, UnkAgg>& agg, uint32_t top) {
  std::vector<const UnkAgg*> v;
  v.reserve(agg.size());
  DI all;
  for (const auto& kv : agg) v.push_back(&kv.second), all.Add(kv.second.di);
  std::sort(v.begin(), v.end(), [](const UnkAgg* a, const UnkAgg* b) {
    return a->di.i != b->di.i ? a->di.i > b->di.i : a->vs_hash < b->vs_hash;
  });
  std::string s = "occ-split unk v=1 n=" + std::to_string(all.d) + "," + std::to_string(all.i) +
                  " mods=" + std::to_string(v.size()) + " top=";
  for (size_t i = 0; i < v.size() && i < top; ++i) {
    const UnkAgg& a = *v[i];
    char b[160];
    std::snprintf(b, sizeof(b), "%s%s:%016llx:%s:%s:%u:%llu:%llu", i ? ";" : "", cap_detail::Clean(a.name).c_str(),
                  (unsigned long long)a.vs_hash, kUnkName[a.reason < kUnkCount ? a.reason : 0],
                  kSubName[a.sub < kSubCount ? a.sub : 0], a.why, (unsigned long long)a.di.d,
                  (unsigned long long)a.di.i);
    s += b;
  }
  if (v.empty()) s += "-";
  return s;
}

}  // namespace quest_occ
