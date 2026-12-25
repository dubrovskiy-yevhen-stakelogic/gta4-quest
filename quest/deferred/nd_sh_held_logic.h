// ============================================================================
// S0 / S1 / S2-A: the std-only logic of the sun-shadow census, the held shadow matrices and the staggered atlas build.
// Included by quest/deferred/nd_sh_held.inc (inside namespace rex::graphics::gta4_native), by the title hooks
// (gta4_native_hooks.cpp, the setter census) and by the host test tests/nd_sh_held_tests.cpp. No Vulkan, no rex.
//
// The facts this rests on:
//   * the sun atlas is ONE light projection with a perspective warp, split into 4 facets selected inside the
//     receiver PS from max(|L.x|, |L.y|); one matrix for the whole atlas: gShadowMatrix c60..c63 plus
//     gShadowParam0123 c57 (VS of the casters and PS of every receiver read the same registers);
//   * L = P.x * c60 + P.y * c61 + P.z * c62 + c63 (registers are rows; the world direction of light axis k is
//     (c60[k], c61[k], c62[k]); axis 2 = -sun; c63 = -B * camera: the map is centred on the camera);
//   * the 4 caster groups are separated by stencil quads (shadowsmartblit_vs0 C195A0A68D7BA860, ALWAYS REPLACE)
//     followed by casters (EQUAL KEEP): a group starts at a quad that follows a non-quad draw.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <climits>
#include <cstdint>
#include <cstring>
#include <vector>

namespace quest_shh {

// ---- registers ------------------------------------------------------------------------------------------------
inline constexpr uint32_t kRegParam = 57;       // gShadowParam0123
inline constexpr uint32_t kRegMatrix = 60;      // gShadowMatrix c60..c63
inline constexpr uint32_t kMinBankBytes = 64u * 16u;  // a bank prefix must reach the end of c63
inline constexpr uint32_t kTextureSlot = 15;    // the receivers' shadow texture (SharedConstants+60)
inline constexpr uint64_t kQuadVs = 0xC195A0A68D7BA860ull;  // shadowsmartblit_vs0 (= kNdShtSmartblitVs0)
// The casters' cascade table c[208 + a0] (c[208 + a0].xy and c57.z scale the cascade; a0 = c56.y per group): held
// with the matrix in the later parts of a staggered build, per stencil group (GroupTables below).
inline constexpr uint32_t kRegTable = 208, kTableRegs = 48;
inline constexpr uint32_t kTableBankBytes = (kRegTable + kTableRegs) * 16u;  // a prefix must reach the end of c255

// gta4_quest_shadow_census bits (measurement only).
inline constexpr uint32_t kCensusCasters = 1u;    // caster banks, matrix decomposition
inline constexpr uint32_t kCensusReceivers = 2u;  // receiver draws and their banks
inline constexpr uint32_t kCensusSlide = 4u;      // today's mismatch on held frames + policy simulator
inline constexpr uint32_t kCensusTitle = 8u;      // title setters touching c56..c63 (gta4_native_hooks.cpp)
inline constexpr uint32_t kCensusD0 = 16u;        // d0 placement kept between windows (CPU check)
inline constexpr uint32_t kCensusKnown = 31u;

// gta4_quest_shadow_held_neg.
inline constexpr uint32_t kNegShift = 1;     // substitute the map matrix moved +0.5 m along light x
inline constexpr uint32_t kNegHalf = 2;      // substitute only every second receiver
inline constexpr uint32_t kNegBuild = 3;     // S2-A: later parts' casters keep their own frame's matrix
inline constexpr float kNegShiftM = 0.5f;

// The 5 registers as host-order words: w[0..3] = c57, w[4 + 4 r + c] = c(60 + r)[c].
struct Mat {
  std::array<uint32_t, 20> w{};
  bool valid = false;
  float F(uint32_t i) const {
    float f;
    std::memcpy(&f, &w[i], 4);
    return f;
  }
  // c60..c63 component (row r 0..3, column c 0..3)
  float M(uint32_t r, uint32_t c) const { return F(4 + 4 * r + c); }
};

inline uint32_t Bswap32(uint32_t v) {
  return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
}
inline uint32_t RegWordOffset(uint32_t i) {  // Mat word i -> byte offset in the bank
  return i < 4 ? kRegParam * 16u + i * 4u : kRegMatrix * 16u + (i - 4u) * 4u;
}
// From a host-order bank (an arena / ring mapping) or a guest-order bank (the materialized words).
inline bool MatFromBank(const uint8_t* bank, size_t bytes, bool guest, Mat& out) {
  out.valid = false;
  if (!bank || bytes < kMinBankBytes) return false;
  for (uint32_t i = 0; i < 20; ++i) {
    uint32_t v;
    std::memcpy(&v, bank + RegWordOffset(i), 4);
    out.w[i] = guest ? Bswap32(v) : v;
  }
  out.valid = true;
  return true;
}
// Writes the 5 registers into a bank prefix of `bytes`; returns the registers written (0: the prefix does not reach
// c63, the bank is left alone -- such a shader cannot read the matrix).
inline uint32_t PatchBank(uint8_t* bank, size_t bytes, bool guest, const Mat& m) {
  if (!bank || !m.valid || bytes < kMinBankBytes) return 0;
  for (uint32_t i = 0; i < 20; ++i) {
    const uint32_t v = guest ? Bswap32(m.w[i]) : m.w[i];
    std::memcpy(bank + RegWordOffset(i), &v, 4);
  }
  return 5;
}
// The cascade table c208..c255 as host-order words and a hash of them (std-only; equal tables, equal hashes).
struct Table {
  std::array<uint32_t, kTableRegs * 4> w{};
  uint64_t hash = 0;
  bool valid = false;
};
inline uint64_t TableHash(const uint32_t* w, size_t n) {
  uint64_t h = 0x9E3779B97F4A7C15ull ^ uint64_t(n);
  for (size_t i = 0; i < n; ++i) {
    uint64_t x = h ^ (uint64_t(w[i]) + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2));
    x ^= x >> 31;
    x *= 0xBF58476D1CE4E5B9ull;
    h = x ^ (x >> 29);
  }
  return h;
}
// hash false: the words only (hash 0; the S2-A per-caster compares need no hash, GroupTableCapture hashes).
inline bool TableFromBank(const uint8_t* bank, size_t bytes, bool guest, Table& out, bool hash = true) {
  out.valid = false;
  if (!bank || bytes < kTableBankBytes) return false;
  for (uint32_t i = 0; i < kTableRegs * 4; ++i) {
    uint32_t v;
    std::memcpy(&v, bank + kRegTable * 16u + i * 4u, 4);
    out.w[i] = guest ? Bswap32(v) : v;
  }
  out.hash = hash ? TableHash(out.w.data(), out.w.size()) : 0;
  out.valid = true;
  return true;
}
// Writes c208..c255; false (bank left alone) when the prefix does not reach c255 or the table is not valid.
inline bool PatchTable(uint8_t* bank, size_t bytes, bool guest, const Table& t) {
  if (!bank || !t.valid || bytes < kTableBankBytes) return false;
  for (uint32_t i = 0; i < kTableRegs * 4; ++i) {
    const uint32_t v = guest ? Bswap32(t.w[i]) : t.w[i];
    std::memcpy(bank + kRegTable * 16u + i * 4u, &v, 4);
  }
  return true;
}
inline bool MatSame(const Mat& a, const Mat& b) { return a.valid && b.valid && a.w == b.w; }
inline bool MatSameMatrix(const Mat& a, const Mat& b) {
  return a.valid && b.valid && std::equal(a.w.begin() + 4, a.w.end(), b.w.begin() + 4);
}
inline bool MatSameParam(const Mat& a, const Mat& b) {
  return a.valid && b.valid && std::equal(a.w.begin(), a.w.begin() + 4, b.w.begin());
}
// The negative control: the translation moved along light x.
inline Mat Shifted(const Mat& m, float dx) {
  Mat s = m;
  float x = s.M(3, 0) + dx;
  std::memcpy(&s.w[4 + 12], &x, 4);
  return s;
}

// ---- geometry (census) ----------------------------------------------------------------------------------------
using V3 = std::array<float, 3>;
inline V3 Axis(const Mat& m, int k) { return {m.M(0, k), m.M(1, k), m.M(2, k)}; }
inline V3 LightAt(const Mat& m, const float* p) {
  V3 l;
  for (int k = 0; k < 3; ++k) l[k] = p[0] * m.M(0, k) + p[1] * m.M(1, k) + p[2] * m.M(2, k) + m.M(3, k);
  return l;
}
inline float Len(const V3& a) { return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); }
inline float AngleDeg(const V3& a, const V3& b) {
  const float la = Len(a), lb = Len(b);
  if (la < 1e-6f || lb < 1e-6f) return 180.0f;
  const float c = std::clamp((a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) / (la * lb), -1.0f, 1.0f);
  return std::acos(c) * 57.29578f;
}
// Angle between light axis 2 and the direction TO the sun (EnvironmentalDataV2::sun_direction, z > 0 by day;
// = -gDirectionalLight c17): 0 when the map looks along the sun's rays.
inline float SunAngleDeg(const Mat& m, const float* sun_to) {
  return AngleDeg(Axis(m, 2), V3{sun_to[0], sun_to[1], sun_to[2]});
}
// Largest rotation of a light axis between two matrices.
inline float BasisDeltaDeg(const Mat& a, const Mat& b) {
  float d = 0.0f;
  for (int k = 0; k < 3; ++k) d = std::max(d, AngleDeg(Axis(a, k), Axis(b, k)));
  return d;
}
// Where the camera falls in light space (0, 0 = the map is centred on the camera; the z is the light depth).
inline V3 Residual(const Mat& m, const float* cam) { return LightAt(m, cam); }
// The mismatch a receiver at the camera sees when it samples the map built with `map` through `frame`:
// the same world point lands (frame - map)(cam) apart in light space.
struct Slide {
  float xy = 0.0f, z = 0.0f;
};
inline Slide SlideAt(const Mat& frame, const Mat& map, const float* cam) {
  const V3 a = LightAt(frame, cam), b = LightAt(map, cam);
  Slide s;
  s.xy = std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]));
  s.z = std::fabs(a[2] - b[2]);
  return s;
}
// Yaw of a view axis about world z (degrees), and the wrapped difference.
inline float YawDeg(const float* fwd) { return std::atan2(fwd[1], fwd[0]) * 57.29578f; }
inline float YawDeltaDeg(float a, float b) {
  float d = std::fmod(a - b, 360.0f);
  if (d > 180.0f) d -= 360.0f;
  if (d < -180.0f) d += 360.0f;
  return std::fabs(d);
}

// ---- receivers (classifier) -----------------------------------------------------------------------------------
// kRecvNoRead: samples slot 15 but its PS does not read all of c57 / c60..c63 (never substituted; counted: such a
// draw would take its shadow coordinates elsewhere, e.g. from the VS).
inline constexpr uint8_t kRecvNo = 1, kRecvYes = 2, kRecvUnknown = 3, kRecvNoRead = 4;
inline bool RegBit(const std::array<uint64_t, 4>& regs, uint32_t r) { return (regs[r >> 6] >> (r & 63)) & 1u; }
inline bool AllOnes(const std::array<uint64_t, 4>& regs) {
  return regs[0] == ~0ull && regs[1] == ~0ull && regs[2] == ~0ull && regs[3] == ~0ull;
}
inline bool ReadsMatrix(const std::array<uint64_t, 4>& regs) {
  if (AllOnes(regs)) return false;
  for (uint32_t r : {kRegParam, 60u, 61u, 62u, 63u})
    if (!RegBit(regs, r)) return false;
  return true;
}
// A shadow-window VS whose bank the stagger substitutes: one that reads c57 and c60..c63, or one whose read mask is
// all bits (the casters shadowzdir_vs0 / vs1 index c[208 + a0] with a possibly negative low bound, so the range
// analysis gives up). Writing the 5 registers into a register the VS does not read is harmless; the stencil quad
// (shadowsmartblit_vs0) reads nothing and is left alone.
inline bool CasterReadsMatrix(const std::array<uint64_t, 4>& regs) { return AllOnes(regs) || ReadsMatrix(regs); }
inline bool ReadsAny(const std::array<uint64_t, 4>& regs, uint32_t first, uint32_t count) {
  for (uint32_t r = first; r < first + count && r < 256; ++r)
    if (RegBit(regs, r)) return true;
  return false;
}
// A caster VS reads c56 (a0 = c56.y selects the table entry c[208 + a0]) / the cascade table c208..c255: all bits
// (the casters index c[208 + a0] dynamically) or the registers in its mask.
inline bool CasterReadsA0(const std::array<uint64_t, 4>& regs) { return AllOnes(regs) || RegBit(regs, 56); }
inline bool CasterReadsTable(const std::array<uint64_t, 4>& regs) {
  return AllOnes(regs) || ReadsAny(regs, kRegTable, kTableRegs);
}
// A receiver: a pixel shader that samples texture slot 15 and reads c57 and c60..c63 of its own bank (the read
// masks of the stock modules; all bits = the analysis gave up: unknown, never substituted).
inline uint8_t ReceiverClass(bool pixel_stage, const std::array<uint64_t, 4>& regs, uint32_t texture_mask) {
  if (!pixel_stage || !(texture_mask & (1u << kTextureSlot))) return kRecvNo;
  if (AllOnes(regs)) return kRecvUnknown;
  return ReadsMatrix(regs) ? kRecvYes : kRecvNoRead;
}
// S1: a receiver is substituted only when its own registers are the frame's reference (the first receiver after the
// shadow window ended: the main sun context of this frame); another matrix / c57 (a second shadow context, a pass
// with another c57) keeps the title's registers.
inline bool RecvEligible(const Mat& orig, const Mat& ref) { return MatSame(orig, ref); }

// ---- distributions --------------------------------------------------------------------------------------------
struct Dist {
  std::vector<float> v;
  uint64_t n = 0;
  float max = 0.0f;
  size_t cap = 8192;
  void Add(float x) {
    ++n;
    max = n == 1 ? x : std::max(max, x);
    if (v.size() < cap) v.push_back(x);
    else v[size_t(n % cap)] = x;  // (a ring: the last `cap` samples)
  }
  float Pct(double p) const {
    if (v.empty()) return 0.0f;
    std::vector<float> s = v;
    const size_t i = std::min(s.size() - 1, size_t(p * double(s.size() - 1) + 0.5));
    std::nth_element(s.begin(), s.begin() + ptrdiff_t(i), s.end());
    return s[i];
  }
  void Reset() {
    v.clear();
    n = 0;
    max = 0.0f;
  }
};

// ---- the rule and its policy simulator --------------------------------------------------------------------
struct Policy {
  const char* name = "base";
  bool adaptive = true;
  float move_m = 0.25f, turn_deg = 1.0f, sun_deg = 0.25f;
  uint32_t max_ms = 100;
  uint32_t parts = 1;  // S2-A: a redraw spread over `parts` frames (1 = the whole map in one frame)
};
struct SimInput {
  bool valid = false, night = false;
  V3 pos{}, fwd{}, sun{};
  int64_t now_ns = 0;
};
struct PolicyState {
  V3 pos{}, fwd{}, sun{}, pos0{}, sun0{};
  int64_t last_ns = 0;
  bool have = false, building = false;
  uint32_t k = 0;
  uint64_t day = 0, starts = 0, aborts = 0;
  double work = 0.0;  // atlas-equivalents drawn (a full redraw 1, a part 1 / parts)
  void ResetCounts() {
    day = starts = aborts = 0;
    work = 0.0;
  }
};
inline float Dist3(const V3& a, const V3& b) {
  return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}
// The recorder's verdict (graphics_system.cpp, gta4_quest_shadow_update 1) for a policy.
inline bool M12Wants(const PolicyState& s, const Policy& p, const SimInput& in) {
  return !p.adaptive || !s.have || Dist3(in.pos, s.pos) > p.move_m || AngleDeg(in.fwd, s.fwd) > p.turn_deg ||
         AngleDeg(in.sun, s.sun) > p.sun_deg || in.now_ns - s.last_ns >= int64_t(p.max_ms) * 1000000;
}
inline void PolicyStep(PolicyState& s, const Policy& p, const SimInput& in) {
  if (!in.valid || in.night) {
    s.have = s.building = false;
    return;
  }
  ++s.day;
  const double part = 1.0 / double(std::max<uint32_t>(p.parts, 1));
  if (s.building) {
    if (Dist3(in.pos, s.pos0) > p.move_m || AngleDeg(in.sun, s.sun0) > p.sun_deg) {
      s.building = false;  // abort: a full redraw now
      ++s.aborts;
      ++s.starts;
      s.work += 1.0;
      s.pos = in.pos;
      s.fwd = in.fwd;
      s.sun = in.sun;
      s.last_ns = in.now_ns;
      s.have = true;
      return;
    }
    s.work += part;
    if (++s.k + 1 >= p.parts) s.building = false;
    return;
  }
  if (!M12Wants(s, p, in)) return;
  s.pos = in.pos;
  s.fwd = in.fwd;
  s.sun = in.sun;
  s.last_ns = in.now_ns;
  s.have = true;
  ++s.starts;
  s.work += part;
  if (p.parts >= 2) {
    s.building = true;
    s.k = 0;
    s.pos0 = in.pos;
    s.sun0 = in.sun;
  }
}
// The policy set of the census (bit 4): today's rule (`base`, from the cvars) and the arms around it.
inline std::vector<Policy> CensusPolicies(const Policy& base) {
  std::vector<Policy> v;
  v.push_back(base);
  Policy p = base;
  p.name = "t180"; p.turn_deg = 180.0f; v.push_back(p);
  Policy q = p;
  q.name = "t180m05"; q.move_m = 0.5f; v.push_back(q);
  q.name = "t180m1"; q.move_m = 1.0f; v.push_back(q);
  q = p; q.name = "t180a130"; q.max_ms = 130; v.push_back(q);
  q = p; q.name = "t180a200"; q.max_ms = 200; v.push_back(q);
  q = p; q.name = "t180a130s1"; q.max_ms = 130; q.sun_deg = 1.0f; v.push_back(q);
  q = p; q.name = "t180n2"; q.parts = 2; v.push_back(q);
  q = p; q.name = "t180n4"; q.parts = 4; v.push_back(q);
  q = base; q.name = "noadapt"; q.adaptive = false; v.push_back(q);
  q = base; q.name = "noadapt_n4"; q.adaptive = false; q.parts = 4; v.push_back(q);
  return v;
}

// ---- S2-A: the part plan ---------------------------------------------------------------------------------------
inline constexpr uint32_t kMaxGroups = 16;
struct Plan {
  std::array<uint8_t, kMaxGroups> part{};  // part of group g (monotone: the title's group order is kept)
  uint32_t parts = 0, groups = 0;
};
// Contiguous parts with the smallest largest part (draws of the last full window per group). groups == 0 (no census
// yet): 4 groups assumed, an even split by index.
inline Plan PlanParts(const uint32_t* draws, uint32_t groups, uint32_t parts) {
  Plan plan;
  uint32_t local[kMaxGroups] = {1, 1, 1, 1};
  if (!groups || !draws) {
    groups = 4;
    draws = local;
  }
  groups = std::min(groups, kMaxGroups);
  parts = std::max<uint32_t>(1, std::min(parts, groups));
  plan.parts = parts;
  plan.groups = groups;
  // best[i][k]: smallest max over the first i groups in k parts; cut[i][k]: start of the last part.
  constexpr uint64_t kInf = ~0ull;
  uint64_t best[kMaxGroups + 1][kMaxGroups + 1];
  uint32_t cut[kMaxGroups + 1][kMaxGroups + 1] = {};
  for (auto& row : best) std::fill(std::begin(row), std::end(row), kInf);
  best[0][0] = 0;
  for (uint32_t i = 1; i <= groups; ++i)
    for (uint32_t k = 1; k <= std::min(i, parts); ++k) {
      uint64_t sum = 0;
      for (uint32_t j = i; j-- > k - 1;) {  // last part = groups [j, i)
        sum += draws[j];
        if (best[j][k - 1] == kInf) continue;
        const uint64_t m = std::max(best[j][k - 1], sum);
        if (m < best[i][k]) {
          best[i][k] = m;
          cut[i][k] = j;
        }
      }
    }
  uint32_t i = groups;
  for (uint32_t k = parts; k >= 1; --k) {
    const uint32_t j = cut[i][k];
    for (uint32_t g = j; g < i; ++g) plan.part[g] = uint8_t(k - 1);
    i = j;
  }
  return plan;
}
// Groups past the plan (more groups than the census saw) belong to the last part.
inline uint32_t PartOf(const Plan& plan, int32_t group) {
  if (group < 0) return 0;
  if (uint32_t(group) >= plan.groups) return plan.parts ? plan.parts - 1 : 0;
  return plan.part[uint32_t(group)];
}

// ---- S2-A: the cascade table per group ------------------------------------------------
// one matrix per frame, but the table c208..c255 of each group's first caster differs between the stencil groups of
// one frame (every frame), while a group's table is stable between frames. One table per build (the start frame's
// first caster = group 0's) substituted group 0's table into the later parts' groups (table_diff ~100 per window) and
// a part with two groups abandoned every build ("table"). The build holds the start frame's table PER GROUP, taken
// FROM THE STREAM (the start frame drops the later parts' groups before the bind, so the integration reads the draw's
// own constant version, not the bound bank), substituted / verified against the same group in the later parts. That is
// exactly what frame b's own casters of the group read, whether or not the title's table moves later -- provided every
// caster of the group in frame b reads the SAME table and the same a0 (c56.y: which entry c[208 + a0] the draw reads).
// Both are checked on every caster of the start frame, kept or dropped, and on every kept caster of a later part (one
// table per group in that frame too: per-draw data in c208..c255 would be overwritten; its a0 = frame b's of the
// group). Groups past kMaxGroups - 1 share the last slot (then GroupsComplete fails: plan.groups is clamped to
// kMaxGroups).
inline constexpr int32_t kA0Unread = INT32_MIN;    // the VS reads c56 but the source does not reach it
inline constexpr int32_t kA0None = INT32_MIN + 1;  // the VS does not read c56 (no a0 to hold)
// Where a caster's table comes from: kRead (the words are in `own`); kNoRead (the VS does not read c208..c255: its
// read mask, or the bound upload prefix does not reach c255); kUnread (it reads them, the source does not reach c255).
enum class TableSrc : uint8_t { kRead, kNoRead, kUnread };
struct GroupTables {
  std::array<Table, kMaxGroups> t{};
  std::array<int32_t, kMaxGroups> a0{};
  uint32_t mask = 0;     // tables captured
  uint32_t a0_mask = 0;  // a0 captured
};
inline uint32_t GroupSlot(int32_t group) {
  return group < 0 ? 0u : std::min<uint32_t>(uint32_t(group), kMaxGroups - 1);
}
// The slot's table (hashed here: the substitution memo keys on it). false: not taken (already captured, no group, or
// no table).
inline bool GroupTableCapture(GroupTables& h, int32_t group, const Table& t) {
  if (group < 0 || !t.valid) return false;
  const uint32_t g = GroupSlot(group);
  if (h.mask & (1u << g)) return false;
  h.t[g] = t;
  h.t[g].hash = TableHash(t.w.data(), t.w.size());
  h.mask |= 1u << g;
  return true;
}
// The table a later part's caster of `group` is drawn with: its group's from the start frame (null: not captured).
// neg_table0: group 0's for every group (the one-table-per-build behaviour; the host test's negative control).
inline const Table* GroupTableFor(const GroupTables& h, int32_t group, bool neg_table0 = false) {
  if (group < 0) return nullptr;
  const uint32_t g = neg_table0 ? 0u : GroupSlot(group);
  return (h.mask & (1u << g)) ? &h.t[g] : nullptr;
}
// The start frame, EVERY caster of the window in stream order (kept or dropped). The first caster of a group gives
// its a0 and table; every later caster must match them. kVar: another table in the group (`tablevar`); kA0: another
// a0 or an unreadable c56 (`a0`); kUnread: a caster that reads the table but whose table cannot be read (`tableunk`:
// it cannot be shown equal; an unreadable first caster does not leave the slot open for a later one). Each verdict
// but kOk abandons the build: frame b's group cannot be reproduced by one held table.
enum class GtStart : uint8_t { kOk, kVar, kA0, kUnread };
inline GtStart GroupStartCaster(GroupTables& h, int32_t group, TableSrc src, const Table& own, int32_t a0) {
  if (group < 0) return GtStart::kOk;
  const uint32_t g = GroupSlot(group), bit = 1u << g;
  if (a0 == kA0Unread) return GtStart::kA0;
  if (a0 != kA0None) {
    if (!(h.a0_mask & bit)) {
      h.a0[g] = a0;
      h.a0_mask |= bit;
    } else if (h.a0[g] != a0) {
      return GtStart::kA0;
    }
  }
  if (src == TableSrc::kNoRead) return GtStart::kOk;
  if (src == TableSrc::kUnread || !own.valid) return GtStart::kUnread;
  if (!(h.mask & bit)) {
    GroupTableCapture(h, group, own);
    return GtStart::kOk;
  }
  return own.w == h.t[g].w ? GtStart::kOk : GtStart::kVar;
}
// A later part's frame: the first kept caster's own table of each group (one table per group in this frame too).
struct GroupOwn {
  std::array<Table, kMaxGroups> t{};
  uint32_t mask = 0;
};
// A later part, EVERY kept caster (own = the bound bank before the substitution). kSame: the bank already holds frame
// b's table of the group (no rebind for the table); kSubst: the title's table of the group moved: the draw is rebound
// with frame b's (per draw, whatever its matrix); kMissing: frame b gave no table for the group (`notable`); kA0: its
// a0 != frame b's of the group, or unreadable (`a0`); kVar: its table != the group's first kept caster's in this frame
// (`tablevar`); kUnread (`tableunk`). Every verdict but kSame / kSubst abandons the build.
enum class GtLater : uint8_t { kSame, kSubst, kMissing, kA0, kVar, kUnread };
inline GtLater GroupLaterCaster(const GroupTables& h, GroupOwn& fo, int32_t group, TableSrc src, const Table& own,
                                int32_t a0) {
  const Table* held = GroupTableFor(h, group);
  if (!held) return GtLater::kMissing;
  const uint32_t g = GroupSlot(group), bit = 1u << g;
  if (a0 == kA0Unread) return GtLater::kA0;
  if (a0 != kA0None && (!(h.a0_mask & bit) || h.a0[g] != a0)) return GtLater::kA0;
  if (src == TableSrc::kNoRead) return GtLater::kSame;
  if (src == TableSrc::kUnread || !own.valid) return GtLater::kUnread;
  if (!(fo.mask & bit)) {
    fo.t[g] = own;
    fo.mask |= bit;
  } else if (own.w != fo.t[g].w) {
    return GtLater::kVar;
  }
  return own.w == held->w ? GtLater::kSame : GtLater::kSubst;
}
// The abort reason of a verdict (null: none).
inline const char* GtStartReason(GtStart v) {
  return v == GtStart::kVar ? "tablevar" : v == GtStart::kA0 ? "a0" : v == GtStart::kUnread ? "tableunk" : nullptr;
}
inline const char* GtLaterReason(GtLater v) {
  return v == GtLater::kMissing   ? "notable"
         : v == GtLater::kA0      ? "a0"
         : v == GtLater::kVar     ? "tablevar"
         : v == GtLater::kUnread  ? "tableunk"
                                  : nullptr;
}
// held_check of a later part's bound bank: the table of the SAME group of the start frame (the words decide).
inline bool GroupTableBoundOk(const GroupTables& h, int32_t group, const Table& bound) {
  const Table* held = GroupTableFor(h, group);
  return held && bound.valid && bound.w == held->w;
}

// ---- S2-A: the build across frames -----------------------------------------------------------------------------
struct StaggerParams {
  uint32_t parts = 4;
  float move_m = 0.25f, sun_deg = 0.25f;
};
struct StaggerState {
  bool building = false;
  uint32_t k = 0, n = 0;
  V3 pos0{}, sun0{};
};
enum class StAct : uint8_t { kNone, kStart, kContinue, kFinal, kAbort };
// Called on a day frame with valid inputs (the caller aborts a build on night / no data / a frame without the
// block). m12_redraw: the verdict of this frame. kNone with m12_redraw = today's full redraw.
inline StAct StaggerDecide(StaggerState& s, const StaggerParams& p, bool m12_redraw, const V3& pos, const V3& sun) {
  if (s.building) {
    if (Dist3(pos, s.pos0) > p.move_m || AngleDeg(sun, s.sun0) > p.sun_deg) {
      s.building = false;
      return StAct::kAbort;
    }
    if (++s.k + 1 >= s.n) {
      s.building = false;
      return StAct::kFinal;
    }
    return StAct::kContinue;
  }
  if (!m12_redraw || p.parts < 2) return StAct::kNone;
  s.building = true;
  s.k = 0;
  s.n = p.parts;
  s.pos0 = pos;
  s.sun0 = sun;
  return StAct::kStart;
}
// What the block does with the frame: restart its age / position (as for a redraw), and / or keep the map (the
// frame is a held frame for everything after the window). kNone gives today's two values.
inline constexpr uint8_t kM12Restart = 1u, kM12Hold = 2u;
inline uint8_t M12Flags(StAct act, bool m12_redraw) {
  switch (act) {
    case StAct::kStart: return kM12Restart | kM12Hold;
    case StAct::kContinue: return kM12Hold;
    case StAct::kFinal: return 0;
    case StAct::kAbort: return kM12Restart;
    default: return m12_redraw ? kM12Restart : kM12Hold;
  }
}

// ---- S2-A: the record loop over one frame's shadow window (pure) -------------------------------------------------
// d0 = the title's shadow depth target; P = the private copy of the build in progress; P0 = d0 as the title left it
// before the build (the "clean" state: after the last R0's own clear). Ops are executed OUTSIDE any rendering scope
// right BEFORE the command, in this order: RestoreClean, SaveClean, RestoreBuild, SaveBuild.
inline constexpr uint32_t kOpDrop = 1u;          // the command is not recorded
inline constexpr uint32_t kOpKeep = 2u;          // a window draw recorded although the frame keeps the map
inline constexpr uint32_t kOpRestoreClean = 4u;  // d0 <- P0
inline constexpr uint32_t kOpSaveClean = 8u;     // P0 <- d0
inline constexpr uint32_t kOpRestoreBuild = 16u; // d0 <- P
inline constexpr uint32_t kOpSaveBuild = 32u;    // P <- d0
inline constexpr uint32_t kOpPublish = 64u;      // R0 of the final part runs now: 15 will hold the build
inline constexpr uint32_t kOpCopies = kOpRestoreClean | kOpSaveClean | kOpRestoreBuild | kOpSaveBuild;

enum class WinMode : uint8_t { kNone, kPart, kFinal };
struct WinFrame {
  // set at frame begin
  WinMode mode = WinMode::kNone;
  uint32_t k = 0, n = 0;
  Plan plan;
  bool dirty = false;        // d0 holds an unpublished build (P0 holds the clean state)
  bool window_runs = false;  // the window's draws or its resolves run this frame (not a held frame)
  // progress
  bool window_seen = false, prev_quad = false, kept = false, saved = false, published = false, bad = false;
  bool d0_mismatch = false;
  bool lead_cleared = false;  // the title's leading clear of d0 (full depth + stencil) ran this frame before the window
  int32_t group = -1;
  uint32_t parts_mask = 0;   // parts drawn this frame
  uint32_t kept_draws = 0, dropped_draws = 0;
};
// The window had exactly the plan's groups (counted by quad runs; unknown plan size: not checked).
inline bool GroupsComplete(const WinFrame& f) { return !f.plan.groups || uint32_t(f.group + 1) == f.plan.groups; }
inline void WinBegin(WinFrame& f, WinMode mode, uint32_t k, uint32_t n, const Plan& plan, bool dirty,
                     bool window_runs) {
  f = WinFrame{};
  f.mode = mode;
  f.k = k;
  f.n = n;
  f.plan = plan;
  f.dirty = dirty;
  f.window_runs = window_runs;
}
// The title's leading clear of the shadow target (a clear before the window's first draw; P-S0: full depth +
// stencil). A build frame KEEPS it, as a full redraw runs it (dropped on the start frame, a d0 whose placement was
// lost began part 0 with the attachment load-op clear 1,0 / 0, where every GEQUAL caster fails).
// full_ds: it clears depth and stencil of the whole. Returns kOpKeep on a build frame.
inline uint32_t WinLeadClear(WinFrame& f, bool full_ds) {
  if (f.window_seen) return 0;
  const bool keep = f.mode != WinMode::kNone;
  if ((keep || f.window_runs) && full_ds) f.lead_cleared = true;  // (a held frame drops it: window_runs false)
  return keep ? kOpKeep : 0u;
}
// One command of the record loop. draw: a draw; window: the loop's shadow_window after this command (a window draw,
// or a resolve / clear before the next other draw); quad: the draw's VS is the stencil quad; resolve_or_clear;
// d0_same: the window's depth target is the build's d0 (checked at the first window draw).
// complete_before: the parts 0..k-1 of the build were drawn in earlier frames (S2-A coverage).
inline uint32_t WinStep(WinFrame& f, bool draw, bool window, bool quad, bool resolve_or_clear, bool d0_same,
                        bool complete_before) {
  uint32_t ops = 0;
  const bool build = f.mode != WinMode::kNone;
  if (draw && window) {
    if (!f.window_seen) {
      f.window_seen = true;
      if (build && !d0_same) {
        f.d0_mismatch = true;  // another depth target: the build is abandoned (the caller aborts it)
        f.mode = WinMode::kNone;
      }
      if (f.mode == WinMode::kNone && f.dirty && f.window_runs) {
        if (!f.lead_cleared) ops |= kOpRestoreClean;  // (the leading clear already made d0 the title's clean state)
        f.dirty = false;
      }
    }
    if (quad && (!f.prev_quad || f.group < 0)) ++f.group;
    else if (f.group < 0) f.group = 0;  // (a window without a leading quad: group 0)
    f.prev_quad = quad;
    if (f.mode == WinMode::kNone) return ops;
    const uint32_t part = PartOf(f.plan, f.group);
    if (part == f.k) {
      if (!f.kept) {
        f.kept = true;
        if (f.k == 0) {
          if (f.dirty && !f.lead_cleared) {  // a build abandoned earlier left d0 dirty: back to clean first, P0 stays
            ops |= kOpRestoreClean;
          } else {
            ops |= kOpSaveClean;
          }
          f.dirty = false;
        } else {
          ops |= kOpRestoreBuild;
        }
      }
      f.parts_mask |= 1u << part;
      ++f.kept_draws;
      return ops | kOpKeep;
    }
    if (part > f.k && f.kept && !f.saved && f.mode == WinMode::kPart) {
      f.saved = true;
      ops |= kOpSaveBuild;
    }
    ++f.dropped_draws;
    return ops | kOpDrop;
  }
  if (f.mode == WinMode::kPart) {
    if (f.kept && !f.saved && ((window && resolve_or_clear) || draw)) {  // the window ends (R0 / its clear, or
                                                                         // the next other draw)
      f.saved = true;
      ops |= kOpSaveBuild;
    }
    return ops;
  }
  if (f.mode == WinMode::kFinal && f.window_seen && !f.published) {
    if (window && resolve_or_clear) {
      if (!f.bad && f.kept && complete_before && GroupsComplete(f)) {
        f.published = true;
        return ops | kOpPublish;
      }
      f.bad = true;  // the final part missing or an earlier part missing: R0 must not publish a partial atlas
      return ops | kOpDrop;
    }
    if (draw && !window && !f.bad) f.bad = true;  // the window ended without its R0
  } else if (f.mode == WinMode::kFinal && f.bad && window && resolve_or_clear) {
    return ops | kOpDrop;
  }
  return ops;
}
// Frame end: did the frame do its part? (kPart: drawn and saved, and the window had the plan's groups -- a group
// missing from the stream would shift the counting; kFinal: published.)
inline bool WinOk(const WinFrame& f) {
  switch (f.mode) {
    case WinMode::kPart: return f.kept && f.saved && GroupsComplete(f);
    case WinMode::kFinal: return f.published;
    default: return true;
  }
}
// d0 after the frame: dirty when a part was drawn and not published (R0 of the final part clears d0).
inline bool WinDirtyAfter(const WinFrame& f) {
  if (f.mode == WinMode::kPart) return f.dirty || f.kept;
  if (f.mode == WinMode::kFinal) return !f.published && (f.dirty || f.kept);
  return f.dirty;
}

// ---- T-hold slice 1: S1 on the title's decision records (nd_sh_held.inc ShHeldThold / ShHeldAtCommand / ShHeldEndFrame; host test quest/m28/tests/m28_thold_tests.cpp)
// ----
// On a hold record the title did not capture the window, so the window never "ends" by a seen window: TholdMark.mark is
// the record's position (the index of the next assembled command), `passed` = the record loop reached it; a non-window
// draw after that ends the window for S1 (win_ended) exactly where base ends it. NOT window_seen (the window automaton,
// d0, the lead clear, the groups and full_redraw read it). TholdMapSerial: the redraw serial of the record whose window
// drew S1's map; a hold record keeping another map must not get S1's matrix.
struct TholdMark {
  size_t mark = SIZE_MAX;  // hold: the record's position in this part (0: an earlier part's record); else SIZE_MAX
  bool passed = false;     // held_mark: the loop reached the position
  bool redraw = false;     // a redraw record: this part's window draws the map of `serial`
  uint32_t serial = 0;
};
struct TholdMapSerial {
  uint32_t serial = 0;
  bool valid = false;
};
enum class TholdS1 : uint8_t {
  kOk = 0,     // nothing to check (not a hold, nothing held, no map) or the map is the record's
  kSkip = 1,   // S1 does not know its map's record (drawn by the own rule / before the record): S1 off this frame
  kBad = 2,    // S1's map is another record's: S1 off this frame (the recorder raises force once)
};
// After ShHeldFrameBegin on a part that executes a record. held: S1's f.held (a hold frame, not night); have_map: S1
// keeps map matrices. S1 substitutes only on kOk.
inline TholdS1 TholdS1Begin(TholdMark& f, const TholdMapSerial& m, bool hold, bool redraw, uint32_t serial,
                            size_t mark, bool held, bool have_map) {
  f = TholdMark{};
  f.mark = hold ? mark : SIZE_MAX;
  f.redraw = redraw;
  f.serial = serial;
  if (!hold || !held || !have_map) return TholdS1::kOk;
  if (!m.valid) return TholdS1::kSkip;
  return m.serial == serial ? TholdS1::kOk : TholdS1::kBad;
}
// Every command of the record loop (before the window test).
inline void TholdS1At(TholdMark& f, size_t index) {
  if (index >= f.mark) f.passed = true;
}
// S1's window end: a non-window draw after a seen window, or after a hold record's position.
inline bool TholdWinEnded(bool draw, bool shadow_window, bool window_seen, bool held_mark) {
  return draw && !shadow_window && (window_seen || held_mark);
}
// Frame end: the serial of the map after this part. off: night (the map is cleared); full_redraw: S1 took this
// frame's window as its map; skip / build: the frame kept or partly built the map. A redraw record whose window S1 did
// not see (a late redraw with no pass at all: base marks it redrawn, the map is untouched) names the kept map's serial
// from now on (else the next hold is a false serial mismatch).
inline void TholdS1End(TholdMapSerial& m, const TholdMark& f, bool off, bool full_redraw, bool skip, bool build,
                       bool window_seen) {
  if (off) {
    m.valid = false;
  } else if (full_redraw) {
    m.serial = f.serial;
    m.valid = f.redraw;
  } else if (f.redraw && !skip && !build && !window_seen && m.valid) {
    m.serial = f.serial;
  }
}

}  // namespace quest_shh
