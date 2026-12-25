// R9 game-side probes (9.1, 9.3): the pure part of quest/deferred/nd_gmem_probe.inc - the roles of
// a frame (G-buffer, P11, sun, lights, H1, X2, S2, the fog S3, H3), the two GMEM zones P-G / P-H,
// and the dry-run censuses over the frame's commands: X-CMD (commands between a zone's begin and
// end, samples of zone attachments, writers of the external inputs 814 / 15 / 388 / 815 inside the
// zones, H3 taps of 822 / 823 / d810) and X-FOG (the fog's draws, state, its 822 / 823 stages, the
// readers of the first 823 in this frame and of the previous frame's 823 before this frame's S2).
//
// Pure header: std only, no Vulkan or renderer types (host test tests/nd_gmem_probe_tests.cpp).
// Included at global scope (tests) and inside namespace rex::graphics::gta4_native (via
// nd_gmem_probe.inc); every function is inline.
//
// Commands are abstract (NdGmCmd, built by nd_gmem_probe.inc from the walk's NativeCommand*): the
// guest surface identity (handle, else EDRAM address, as NdR4Key / PlanResolveSwap), texture
// generations per sampled stage, the recorder's attachment rule (bound AND used), resolves
// (source, flags, destination generation, exponent 0), handoffs.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// ---- shader hashes (NativeShader::hash; nd_light_families.h, nd_r4_plan_logic.h) ------------------
inline constexpr uint64_t kNdGmPs0 = 0x7B14CAC2A31D4199ull;   // sun / moon global
inline constexpr uint64_t kNdGmPs1 = 0xFF4B1BA4B364BCD3ull;   // sun (day, partial)
inline constexpr uint64_t kNdGmPs2 = 0x97AC30BA76D5515Full;   // moon / sky light
inline constexpr uint64_t kNdGmPs3 = 0x0A009DBC8BFE9EA9ull;   // moon (night)
inline constexpr uint64_t kNdGmPs4 = 0x0326CCB91A35F9C9ull;
inline constexpr uint64_t kNdGmPs5 = 0xAEB7F20FE3E5BEA9ull;
inline constexpr uint64_t kNdGmPs6 = 0xE500863CDDB98A9Full;
inline constexpr uint64_t kNdGmPs9 = 0x23C88DA6F953E36Bull;
inline constexpr uint64_t kNdGmPs14 = 0x30F24B010E355EC8ull;  // cookie at stage 0
inline constexpr uint64_t kNdGmPs27 = 0x0ABF381FD2A17F49ull;
inline constexpr uint64_t kNdGmPs28 = 0xB70C05C6FDD9E377ull;
inline constexpr uint64_t kNdGmPs41 = 0xA11692B372C58D98ull;
inline constexpr uint64_t kNdGmVs0 = 0xD6F569E53F3F319Cull;   // the globals' VS (A3: uv from v0.xy)
inline constexpr uint64_t kNdGmVs20 = 0x2299F2D447D96CC6ull;  // the tie VS (p. 13, A3)

// ---- gta4_quest_nd_gmem_probe bits ----------------------------------------------------
inline constexpr uint32_t kNdGmCensus = 0x1u;   // (2) sampler census + fragScale / c208 / c212
inline constexpr uint32_t kNdGmXs0a = 0x2u;     // (3) DEBUG: sun G taps on fast-cleared full-size images
inline constexpr uint32_t kNdGmXs0b = 0x4u;     // (3) DEBUG: sun G taps on 64x64 images
inline constexpr uint32_t kNdGmXs0c = 0x8u;     // (3) DEBUG: sun G taps on the 1x1 null image
inline constexpr uint32_t kNdGmU3 = 0x10u;      // (4) dummy RGBA16F in the G-buffer scope (stereo layer)
inline constexpr uint32_t kNdGmXfog = 0x20u;    // (5) X-FOG census
inline constexpr uint32_t kNdGmXcmd = 0x40u;    // (14b) X-CMD dry-run
inline constexpr uint32_t kNdGmXu = 0x80u;      // (18) X-U1/U2 allocation sizes
inline constexpr uint32_t kNdGmXs0Any = kNdGmXs0a | kNdGmXs0b | kNdGmXs0c;
inline constexpr uint32_t kNdGmKnown = 0xFFu;
// The variant a frame runs (the lowest set X-S0 bit wins): 0 none, 1 a, 2 b, 3 c.
inline uint32_t NdGmXs0Variant(uint32_t bits) {
  if (bits & kNdGmXs0a) return 1;
  if (bits & kNdGmXs0b) return 2;
  if (bits & kNdGmXs0c) return 3;
  return 0;
}
// The sun's G stages (p. 13: 0 = 807, 1 = 809, 2 = 812, 4 = 805 depth, 5 = 806 .z) and the lights'
// (1 / 2 / 4 / 5; ps14's stage 0 is the cookie).
inline constexpr uint32_t kNdGmSunGStages = 0x37u;
inline constexpr uint32_t kNdGmLightGStages = 0x36u;

// ---- gta4_quest_nd_gmem_flags bits (launch; quest/deferred/nd_gmem_device.cpp) -------------------
inline constexpr uint32_t kNdGmFlagImageless = 0x1u;
inline constexpr uint32_t kNdGmFlagPushDescriptor = 0x2u;
inline constexpr uint32_t kNdGmFlagDepthBounds = 0x4u;
inline constexpr uint32_t kNdGmFlagInputAttachment = 0x8u;
inline constexpr uint32_t kNdGmFlagU3Variants = 0x10u;

// ---- families ---------------------------------------------------------------------------------------
enum NdGmFam : uint8_t {
  kNdGmFamOther = 0,
  kNdGmFamSun,    // ps0..ps3
  kNdGmFamLight,  // ps4 ps5 ps6 ps9 ps14
  kNdGmFamP11,    // ps27 ps28
  kNdGmFamPs41,
  kNdGmFamMark,   // no pixel shader (stencil marks)
};
inline NdGmFam NdGmFamilyOf(uint64_t ps) {
  switch (ps) {
    case 0: return kNdGmFamMark;
    case kNdGmPs0: case kNdGmPs1: case kNdGmPs2: case kNdGmPs3: return kNdGmFamSun;
    case kNdGmPs4: case kNdGmPs5: case kNdGmPs6: case kNdGmPs9: case kNdGmPs14: return kNdGmFamLight;
    case kNdGmPs27: case kNdGmPs28: return kNdGmFamP11;
    case kNdGmPs41: return kNdGmFamPs41;
    default: return kNdGmFamOther;
  }
}
// The stage at which a sun / light family PS samples the albedo (807; Track G step 4 G4-A, N2-P2's reader gate):
// nd_light_families.h / nd_light.glsl - ps0..ps3 (sun / moon) and ps4 / ps5 / ps6 / ps9 stage 0; ps14 stage 1 (its
// stage 0 is the cookie). -1 for every other PS (no albedo stage known).
inline int NdGmAlbedoStage(uint64_t ps) {
  switch (ps) {
    case kNdGmPs0: case kNdGmPs1: case kNdGmPs2: case kNdGmPs3:
    case kNdGmPs4: case kNdGmPs5: case kNdGmPs6: case kNdGmPs9: return 0;
    case kNdGmPs14: return 1;
    default: return -1;
  }
}
// Short names of the census families (nullptr: not one of them).
inline const char* NdGmPsName(uint64_t ps) {
  switch (ps) {
    case kNdGmPs0: return "ps0";
    case kNdGmPs1: return "ps1";
    case kNdGmPs2: return "ps2";
    case kNdGmPs3: return "ps3";
    case kNdGmPs4: return "ps4";
    case kNdGmPs5: return "ps5";
    case kNdGmPs6: return "ps6";
    case kNdGmPs9: return "ps9";
    case kNdGmPs14: return "ps14";
    case kNdGmPs27: return "ps27";
    case kNdGmPs28: return "ps28";
    case kNdGmPs41: return "ps41";
    default: return nullptr;
  }
}
// The stages the sampler census reads per family (spec 8 row 2): sun 0/1/2/4/5, lights 1/2/4/5,
// ps27 / ps28 every sampled stage (0 = all used stages).
inline uint32_t NdGmCensusStages(uint64_t ps) {
  switch (NdGmFamilyOf(ps)) {
    case kNdGmFamSun: return kNdGmSunGStages;
    case kNdGmFamLight: return kNdGmLightGStages;
    case kNdGmFamP11: return 0xFFFFFFFFu;
    default: return 0;
  }
}

// ---- abstract commands --------------------------------------------------------------------------
struct NdGmKey {
  uint32_t handle = 0;
  uint32_t address = 0;
  bool Valid() const { return handle != 0; }
  bool Same(const NdGmKey& o) const {
    return handle && o.handle && (handle == o.handle || (address && address == o.address));
  }
  // The census sets of P-H: by handle only (S12 / 812 shares 813's EDRAM: the address would make
  // resolve 812 -> T a "resolve of the HDR", but T is RT2' of P-G, stored and legal to sample).
  bool SameHandle(const NdGmKey& o) const { return handle && handle == o.handle; }
};

enum class NdGmKind : uint8_t { kOther = 0, kDraw, kClear, kResolve, kHandoff, kMarker };

inline constexpr uint32_t kNdGmMaxTex = 16;
inline constexpr uint32_t kNdGmTypeSlots = 32;  // raw CommandType histogram width

struct NdGmCmd {
  NdGmKind kind = NdGmKind::kOther;
  uint32_t type = 0;  // raw CommandType (histogram of kOther)
  // Draws / clears (attachments by the recorder's rule: bound AND used).
  uint64_t ps = 0, vs = 0;
  std::array<NdGmKey, 4> color{};
  uint8_t color_used = 0;
  NdGmKey depth{};
  bool depth_used = false;
  uint32_t used_texture_mask = 0;
  std::array<uint64_t, kNdGmMaxTex> tex{};  // texture generation per stage (0: none)
  uint32_t write_mask = 0;  // packed R|G|B|A nibble per slot
  uint32_t blend0 = 0;      // the slot-0 blend control (raw guest word)
  bool blend = false;       // an attached slot blends (not identity)
  bool depth_test = false, depth_write = false, stencil = false;
  uint32_t prim_type = 0, prim_count = 0;  // primitive type and vertex / index count
  // Resolves.
  NdGmKey source{};
  uint32_t flags = 0;        // ResolveCommand::flags after NormalizeResolveSampleFlags
  uint64_t destination = 0;  // texture generation
  bool exp0 = true;          // exponent 0, no format parameters
  // Handoffs.
  NdGmKey handoff_destination{};
  uint64_t handoff_source = 0;

  bool IsDraw() const { return kind == NdGmKind::kDraw; }
  // The stages sampling `generation` (0: none).
  uint32_t SampleMask(uint64_t generation) const {
    if (!generation || kind != NdGmKind::kDraw) return 0;
    uint32_t mask = 0;
    for (uint32_t s = 0; s < kNdGmMaxTex; ++s)
      if ((used_texture_mask >> s & 1u) && tex[s] == generation) mask |= 1u << s;
    return mask;
  }
  bool AttachesColour(const NdGmKey& k) const {
    if (kind != NdGmKind::kDraw && kind != NdGmKind::kClear) return false;
    for (uint32_t s = 0; s < 4; ++s)
      if ((color_used >> s & 1u) && color[s].Same(k)) return true;
    return false;
  }
  bool AttachesDepth(const NdGmKey& k) const {
    return (kind == NdGmKind::kDraw || kind == NdGmKind::kClear) && depth_used && depth.Same(k);
  }
  bool Attaches(const NdGmKey& k) const { return AttachesColour(k) || AttachesDepth(k); }
  bool DepthResolve() const { return kind == NdGmKind::kResolve && (flags & 7u) == 4u; }
  bool ColourResolve() const { return kind == NdGmKind::kResolve && (flags & 7u) != 4u; }
  bool ResolveClears() const { return kind == NdGmKind::kResolve && (flags & (3u << 8)) != 0; }
};

inline constexpr size_t kNdGmNone = SIZE_MAX;

// ---- roles and zones ----------------------------------------------------------------------------
struct NdGmRoles {
  size_t gbuf_first = kNdGmNone, gbuf_last = kNdGmNone;
  size_t ps41 = kNdGmNone;
  size_t p11_first = kNdGmNone, p11_last = kNdGmNone;
  size_t sun_first = kNdGmNone, light_first = kNdGmNone;
  size_t h_start = kNdGmNone;  // the first H1 draw (mark / sun / light on d810, or one writing HDR)
  size_t x2 = kNdGmNone;       // depth resolve of d810 (-> 822)
  size_t s2a = kNdGmNone;      // the first HDR resolve with exponent (-> 823, the fog's input)
  size_t s2b = kNdGmNone;      // the next one (the composite's 823)
  size_t fog = kNdGmNone;      // the first draw after S2 sampling 823 (S3)
  size_t h3_first = kNdGmNone, h3_last = kNdGmNone;
  uint32_t gbuf_draws = 0, p11_draws = 0, sun_draws = 0, light_draws = 0, h3_draws = 0;
  std::array<NdGmKey, 3> rt{};
  NdGmKey g{}, s12{}, d810{}, hdr{};
  uint64_t g822 = 0, g823 = 0;
  // Zones (inclusive command ranges; kNdGmNone when the frame has no such zone).
  size_t pg_first = kNdGmNone, pg_last = kNdGmNone;  // G-buffer .. end of P11
  size_t ph_first = kNdGmNone, ph_last = kNdGmNone;  // H1 start .. end of H3
  bool HasPg() const { return pg_first != kNdGmNone; }
  bool HasPh() const { return ph_first != kNdGmNone; }
  bool InPg(size_t i) const { return HasPg() && i >= pg_first && i <= pg_last; }
  bool InPh(size_t i) const { return HasPh() && i >= ph_first && i <= ph_last; }
};

// Roles consume only shader, attachments and resolve fields. Texture
// dependencies are queried separately, only at the fog search.
template <typename Access>
decltype(auto) NdGmRole(const Access& a, size_t i) {
  if constexpr (requires { a.role(i); }) return a.role(i);
  else return a.at(i);
}
template <typename Access>
bool NdGmReads(const Access& a, size_t i, uint64_t generation) {
  if constexpr (requires { a.reads(i, generation); }) return a.reads(i, generation);
  else return a.at(i).SampleMask(generation) != 0;
}

// Access: size() and at(i) -> NdGmCmd (by value or reference).
template <typename Access>
NdGmRoles NdGmFindRoles(const Access& a) {
  NdGmRoles r;
  const size_t n = a.size();
  // ---- G-buffer: the first draw with RT0..RT2 and a depth-stencil; its run ends at the first
  // resolve of one of its surfaces (resolve 20 / 16 / 768).
  for (size_t i = 0; i < n; ++i) {
    const NdGmCmd& c = NdGmRole(a, i);
    if (c.IsDraw() && (c.color_used & 7u) == 7u && c.depth_used) {
      r.gbuf_first = i;
      for (uint32_t k = 0; k < 3; ++k) r.rt[k] = c.color[k];
      r.g = c.depth;
      break;
    }
  }
  if (r.gbuf_first == kNdGmNone) return r;
  for (size_t i = r.gbuf_first; i < n; ++i) {
    const NdGmCmd& c = NdGmRole(a, i);
    if (c.kind == NdGmKind::kResolve &&
        (c.source.Same(r.g) || c.source.Same(r.rt[0]) || c.source.Same(r.rt[1]) || c.source.Same(r.rt[2])))
      break;
    if (c.IsDraw() && c.AttachesColour(r.rt[0]) && c.AttachesDepth(r.g)) {
      r.gbuf_last = i;
      ++r.gbuf_draws;
    }
  }
  size_t anchor = r.gbuf_last;
  // ---- ps41 and P11 (the first run of ps27 / ps28 after the G-buffer).
  for (size_t i = anchor + 1; i < n; ++i) {
    const NdGmCmd& c = NdGmRole(a, i);
    if (r.ps41 == kNdGmNone && c.IsDraw() && c.ps == kNdGmPs41) r.ps41 = i;
    if (c.IsDraw() && NdGmFamilyOf(c.ps) == kNdGmFamP11) {
      r.p11_first = i;
      r.s12 = (c.color_used & 1u) ? c.color[0] : NdGmKey{};
      r.d810 = c.depth_used ? c.depth : NdGmKey{};
      break;
    }
    if (c.IsDraw() && (NdGmFamilyOf(c.ps) == kNdGmFamSun || NdGmFamilyOf(c.ps) == kNdGmFamLight)) break;
  }
  if (r.p11_first != kNdGmNone) {
    for (size_t i = r.p11_first; i < n; ++i) {
      const NdGmCmd& c = NdGmRole(a, i);
      if (c.kind == NdGmKind::kOther || c.kind == NdGmKind::kMarker) continue;
      if (!c.IsDraw() || NdGmFamilyOf(c.ps) != kNdGmFamP11) break;
      r.p11_last = i;
      ++r.p11_draws;
    }
    anchor = r.p11_last;
  }
  r.pg_first = r.gbuf_first;
  r.pg_last = anchor;
  // ---- sun / lights after it: the HDR target and d810.
  for (size_t i = anchor + 1; i < n; ++i) {
    const NdGmCmd& c = NdGmRole(a, i);
    if (!c.IsDraw()) continue;
    const NdGmFam f = NdGmFamilyOf(c.ps);
    if (f == kNdGmFamSun && r.sun_first == kNdGmNone) {
      r.sun_first = i;
      if (c.color_used & 1u) r.hdr = c.color[0];
      if (c.depth_used && !r.d810.Valid()) r.d810 = c.depth;
    }
    if (f == kNdGmFamLight && r.light_first == kNdGmNone) {
      r.light_first = i;
      if (!r.hdr.Valid() && (c.color_used & 1u)) r.hdr = c.color[0];
      if (c.depth_used && !r.d810.Valid()) r.d810 = c.depth;
    }
    if (r.sun_first != kNdGmNone && r.light_first != kNdGmNone) break;
  }
  if (!r.hdr.Valid()) return r;
  // ---- H1 start: the first draw after the anchor writing HDR, or a mark / sun / light on d810.
  for (size_t i = anchor + 1; i < n; ++i) {
    const NdGmCmd& c = NdGmRole(a, i);
    if (!c.IsDraw()) continue;
    const NdGmFam f = NdGmFamilyOf(c.ps);
    if (c.AttachesColour(r.hdr) ||
        (r.d810.Valid() && c.AttachesDepth(r.d810) &&
         (f == kNdGmFamSun || f == kNdGmFamLight || f == kNdGmFamMark))) {
      r.h_start = i;
      break;
    }
  }
  if (r.h_start == kNdGmNone) return r;
  // ---- S2 (first / second HDR resolve with an exponent), X2 (depth resolve of d810).
  for (size_t i = r.h_start + 1; i < n; ++i) {
    const NdGmCmd& c = NdGmRole(a, i);
    if (c.ColourResolve() && c.source.Same(r.hdr) && !c.exp0) {
      if (r.s2a == kNdGmNone) {
        r.s2a = i;
        r.g823 = c.destination;
      } else {
        r.s2b = i;
        break;
      }
    }
  }
  const size_t end = r.s2b != kNdGmNone ? r.s2b : n;
  for (size_t i = r.h_start + 1; i < end; ++i) {
    const NdGmCmd& c = NdGmRole(a, i);
    if (c.DepthResolve() && r.d810.Valid() && c.source.Same(r.d810)) {
      r.x2 = i;
      r.g822 = c.destination;
      if (r.s2a != kNdGmNone && i > r.s2a) break;  // the first after S2, else the last before it
    }
  }
  // ---- draws of H1 (sun / lights) up to S2.
  const size_t h_end = r.s2a != kNdGmNone ? r.s2a : n;
  for (size_t i = r.h_start; i < h_end; ++i) {
    const NdGmCmd& c = NdGmRole(a, i);
    if (!c.IsDraw()) continue;
    const NdGmFam f = NdGmFamilyOf(c.ps);
    if (f == kNdGmFamSun) ++r.sun_draws;
    if (f == kNdGmFamLight) ++r.light_draws;
  }
  // ---- fog (S3) and H3.
  if (r.s2a != kNdGmNone) {
    for (size_t i = r.s2a + 1; i < end; ++i) {
      if (NdGmReads(a, i, r.g823)) {
        r.fog = i;
        break;
      }
    }
  }
  if (r.fog != kNdGmNone) {
    for (size_t i = r.fog + 1; i < end; ++i) {
      const NdGmCmd& c = NdGmRole(a, i);
      if (c.kind == NdGmKind::kResolve && c.source.Same(r.hdr)) break;
      if (c.IsDraw() && c.AttachesColour(r.hdr)) {
        if (r.h3_first == kNdGmNone) r.h3_first = i;
        r.h3_last = i;
        ++r.h3_draws;
      }
    }
  }
  // ---- P-H zone (P-G is set above).
  r.ph_first = r.h_start;
  r.ph_last = r.h3_last != kNdGmNone ? r.h3_last
              : r.fog != kNdGmNone   ? r.fog
              : r.s2a != kNdGmNone   ? r.s2a - 1
                                     : r.h_start;
  return r;
}

// ---- X-CMD (spec 8 row 14b, 6.2): the commands of a zone ---------------------------------------
struct NdGmZoneCensus {
  uint32_t commands = 0;        // every command in the range (markers excluded)
  uint32_t markers = 0;         // render-phase markers (no GPU work)
  uint32_t draws_in = 0;        // draws / clears attaching only zone surfaces
  uint32_t draws_out = 0;       // draws / clears attaching another surface (a scope break)
  uint32_t clears = 0;          // clear commands (load-op or explicit)
  uint32_t resolves_colour = 0, resolves_depth = 0, resolves_clear = 0;
  uint32_t handoffs = 0;
  uint32_t others = 0;          // other command types (texture locks, environment, ...)
  std::array<uint32_t, kNdGmTypeSlots> other_types{};
  uint32_t sample_zone = 0;     // draws sampling a texture resolved in-frame from a zone surface
  uint32_t ext_writes = 0;      // resolves into the zone's external inputs (814 / 15 / 388 / 815)
};
// External inputs (814 of ps27 / ps28; 15, 388, 815 of the sun): the generations P11's draws
// sample that are not resolved in the frame from a G-buffer / P11 surface, and the sun's non-G
// stages.
struct NdGmExternal {
  std::vector<uint64_t> pg, ph;
  bool Has(const std::vector<uint64_t>& v, uint64_t g) const {
    for (uint64_t x : v)
      if (x == g) return true;
    return false;
  }
};
struct NdGmXcmd {
  NdGmZoneCensus pg, ph;
  NdGmExternal ext;
  uint32_t ext_writes_frame = 0;  // resolves into an external input anywhere in the frame
  // H3's taps: draws of H3 sampling 822 / 823 / a resolve of d810 / of HDR.
  uint32_t h3_822 = 0, h3_823 = 0, h3_d810 = 0, h3_hdr = 0;
};

namespace nd_gm_detail {
inline void AddUnique(std::vector<uint64_t>& v, uint64_t g) {
  if (!g) return;
  for (uint64_t x : v)
    if (x == g) return;
  v.push_back(g);
}
}  // namespace nd_gm_detail

template <typename Access>
NdGmXcmd NdGmCensusXcmd(const Access& a, const NdGmRoles& r) {
  using nd_gm_detail::AddUnique;
  NdGmXcmd x;
  const size_t n = a.size();
  // Generations resolved in-frame from G-buffer / P11 surfaces (before P11) and from HDR / d810.
  std::vector<uint64_t> from_g, from_h, from_d810, from_hdr;
  const auto g_surface = [&](const NdGmKey& k) {
    return k.Same(r.g) || k.Same(r.rt[0]) || k.Same(r.rt[1]) || k.Same(r.rt[2]) ||
           (r.s12.Valid() && k.Same(r.s12)) || (r.d810.Valid() && k.Same(r.d810));
  };
  const auto h_surface = [&](const NdGmKey& k) {
    return k.SameHandle(r.hdr) || k.SameHandle(r.d810);
  };
  // External inputs.
  if (r.p11_first != kNdGmNone) {
    std::vector<uint64_t> resolved;
    for (size_t i = 0; i < r.p11_first && i < n; ++i) {
      const NdGmCmd& c = a.at(i);
      if (c.kind == NdGmKind::kResolve && g_surface(c.source)) AddUnique(resolved, c.destination);
    }
    for (size_t i = r.p11_first; i <= r.p11_last && i < n; ++i) {
      const NdGmCmd& c = a.at(i);
      if (!c.IsDraw()) continue;
      for (uint32_t s = 0; s < kNdGmMaxTex; ++s) {
        if (!(c.used_texture_mask >> s & 1u) || !c.tex[s]) continue;
        bool own = false;
        for (uint64_t g : resolved) own |= g == c.tex[s];
        if (!own) AddUnique(x.ext.pg, c.tex[s]);
      }
    }
  }
  if (r.HasPh()) {
    for (size_t i = r.ph_first; i <= r.ph_last && i < n; ++i) {
      const NdGmCmd& c = a.at(i);
      if (!c.IsDraw() || NdGmFamilyOf(c.ps) != kNdGmFamSun) continue;
      for (uint32_t s = 0; s < kNdGmMaxTex; ++s)
        if ((c.used_texture_mask >> s & 1u) && !(kNdGmSunGStages >> s & 1u)) AddUnique(x.ext.ph, c.tex[s]);
    }
  }
  const auto zone = [&](size_t first, size_t last, bool ph, NdGmZoneCensus& z) {
    if (first == kNdGmNone) return;
    const auto in_set = [&](const NdGmKey& k) { return ph ? h_surface(k) : g_surface(k); };
    const std::vector<uint64_t>& ext = ph ? x.ext.ph : x.ext.pg;
    for (size_t i = first; i <= last && i < n; ++i) {
      const NdGmCmd& c = a.at(i);
      if (c.kind == NdGmKind::kMarker) {
        ++z.markers;
        continue;
      }
      ++z.commands;
      switch (c.kind) {
        case NdGmKind::kDraw:
        case NdGmKind::kClear: {
          bool inside = true, any = false;
          for (uint32_t s = 0; s < 4; ++s) {
            if (!(c.color_used >> s & 1u)) continue;
            any = true;
            inside &= in_set(c.color[s]);
          }
          if (c.depth_used) {
            any = true;
            inside &= in_set(c.depth);
          }
          ((inside && any) ? z.draws_in : z.draws_out) += 1;
          if (c.kind == NdGmKind::kClear) ++z.clears;
          if (c.IsDraw()) {
            const std::vector<uint64_t>& own = ph ? from_h : from_g;
            bool hit = false;
            for (uint64_t g : own) hit |= c.SampleMask(g) != 0;
            if (hit) ++z.sample_zone;
          }
          break;
        }
        case NdGmKind::kResolve:
          (c.DepthResolve() ? z.resolves_depth : z.resolves_colour) += 1;
          if (c.ResolveClears()) ++z.resolves_clear;
          if (x.ext.Has(ext, c.destination)) ++z.ext_writes;
          break;
        case NdGmKind::kHandoff:
          ++z.handoffs;
          break;
        default:
          ++z.others;
          if (c.type < kNdGmTypeSlots) ++z.other_types[c.type];
          break;
      }
      // (the sets grow in command order: a draw samples only what was resolved before it)
      if (c.kind == NdGmKind::kResolve) {
        if (g_surface(c.source)) AddUnique(from_g, c.destination);
        if (h_surface(c.source)) AddUnique(from_h, c.destination);
      }
    }
  };
  // from_g / from_h are frame-wide prefixes: fill the part before each zone first.
  for (size_t i = 0; r.HasPg() && i < r.pg_first && i < n; ++i) {
    const NdGmCmd& c = a.at(i);
    if (c.kind == NdGmKind::kResolve && g_surface(c.source)) AddUnique(from_g, c.destination);
  }
  zone(r.pg_first, r.pg_last, false, x.pg);
  for (size_t i = 0; r.HasPh() && i < r.ph_first && i < n; ++i) {
    const NdGmCmd& c = a.at(i);
    if (c.kind == NdGmKind::kResolve && h_surface(c.source)) AddUnique(from_h, c.destination);
  }
  zone(r.ph_first, r.ph_last, true, x.ph);
  for (size_t i = 0; i < n; ++i) {
    const NdGmCmd& c = a.at(i);
    if (c.kind != NdGmKind::kResolve) continue;
    if (x.ext.Has(x.ext.pg, c.destination) || x.ext.Has(x.ext.ph, c.destination)) ++x.ext_writes_frame;
    if (c.source.SameHandle(r.d810)) AddUnique(from_d810, c.destination);
    if (c.source.SameHandle(r.hdr)) AddUnique(from_hdr, c.destination);
  }
  if (r.h3_first != kNdGmNone) {
    for (size_t i = r.h3_first; i <= r.h3_last && i < n; ++i) {
      const NdGmCmd& c = a.at(i);
      if (!c.IsDraw() || !c.AttachesColour(r.hdr)) continue;
      if (c.SampleMask(r.g822)) ++x.h3_822;
      if (c.SampleMask(r.g823)) ++x.h3_823;
      bool d = false, h = false;
      for (uint64_t g : from_d810) d |= c.SampleMask(g) != 0;
      for (uint64_t g : from_hdr) h |= c.SampleMask(g) != 0;
      if (d) ++x.h3_d810;
      if (h) ++x.h3_hdr;
    }
  }
  return x;
}

// ---- X-FOG (spec 8 row 5, 3.5): the fog S3 and the readers of the first 823 ---------------------
struct NdGmFog {
  bool found = false;
  uint64_t ps = 0, vs = 0;
  uint32_t draws = 0;           // the run of draws from the fog on its target sampling 822 / 823
  uint32_t mask_823 = 0, mask_822 = 0;  // the fog's stages sampling 823 / 822
  bool attaches_hdr = false, depth_used = false, depth_test = false, depth_write = false,
       stencil = false, blend = false;
  uint32_t write_mask = 0, blend0 = 0, prim_type = 0, prim_count = 0;
  uint32_t readers_823 = 0;     // draws in (S2, S2') sampling the first 823 (fog included)
  std::array<uint64_t, 6> reader_ps{};
  uint32_t reader_ps_count = 0;  // distinct pixel shaders among them (up to 6)
  uint32_t prev_readers = 0;    // draws before this frame's S2 sampling the previous frame's 823
};

template <typename Access>
NdGmFog NdGmCensusFog(const Access& a, const NdGmRoles& r, uint64_t previous_g823) {
  NdGmFog f;
  const size_t n = a.size();
  const size_t s2 = r.s2a != kNdGmNone ? r.s2a : n;
  if (previous_g823) {
    for (size_t i = 0; i < s2; ++i)
      if (a.at(i).SampleMask(previous_g823)) ++f.prev_readers;
  }
  if (r.fog == kNdGmNone) return f;
  const NdGmCmd& c = a.at(r.fog);
  f.found = true;
  f.ps = c.ps;
  f.vs = c.vs;
  f.mask_823 = c.SampleMask(r.g823);
  f.mask_822 = c.SampleMask(r.g822);
  f.attaches_hdr = c.AttachesColour(r.hdr);
  f.depth_used = c.depth_used;
  f.depth_test = c.depth_test;
  f.depth_write = c.depth_write;
  f.stencil = c.stencil;
  f.blend = c.blend;
  f.write_mask = c.write_mask;
  f.blend0 = c.blend0;
  f.prim_type = c.prim_type;
  f.prim_count = c.prim_count;
  for (size_t i = r.fog; i < n; ++i) {
    const NdGmCmd& d = a.at(i);
    if (d.kind == NdGmKind::kOther || d.kind == NdGmKind::kMarker) continue;
    if (!d.IsDraw() || !(d.SampleMask(r.g823) || d.SampleMask(r.g822))) break;
    bool same = true;
    for (uint32_t s = 0; s < 4; ++s)
      if ((c.color_used >> s & 1u) && !((d.color_used >> s & 1u) && d.color[s].Same(c.color[s]))) same = false;
    if (!same) break;
    ++f.draws;
  }
  const size_t end = r.s2b != kNdGmNone ? r.s2b : n;
  for (size_t i = r.s2a + 1; i < end; ++i) {
    const NdGmCmd& d = a.at(i);
    if (!d.SampleMask(r.g823)) continue;
    ++f.readers_823;
    bool seen = false;
    for (uint32_t k = 0; k < f.reader_ps_count; ++k) seen |= f.reader_ps[k] == d.ps;
    if (!seen && f.reader_ps_count < f.reader_ps.size()) f.reader_ps[f.reader_ps_count++] = d.ps;
  }
  return f;
}

// ---- G taps of P11 (row 2) -----------------------------------------------
// The generations resolved in the frame from the G-buffer's surfaces (G, RT0..RT2) before P11 (805,
// 807, 809, T): a ps27 / ps28 stage sampling one of them is a G tap (subpassLoad of RT1 / G depth in
// R9) and falls under A4; the other stages (814 and any external input) stay textures and are not
// A4's business - a linear 814 must not cancel the family. Empty without a G-buffer / P11.
template <typename Access>
std::vector<uint64_t> NdGmGGenerations(const Access& a, const NdGmRoles& r) {
  std::vector<uint64_t> out;
  if (r.gbuf_first == kNdGmNone || r.p11_first == kNdGmNone) return out;
  for (size_t i = r.gbuf_first; i < r.p11_first && i < a.size(); ++i) {
    const NdGmCmd& c = a.at(i);
    if (c.kind == NdGmKind::kResolve && (c.source.Same(r.g) || c.source.Same(r.rt[0]) ||
                                         c.source.Same(r.rt[1]) || c.source.Same(r.rt[2])))
      nd_gm_detail::AddUnique(out, c.destination);
  }
  return out;
}
// The stages of `c` sampling one of `generations`.
inline uint32_t NdGmStagesSampling(const NdGmCmd& c, const std::vector<uint64_t>& generations) {
  uint32_t mask = 0;
  for (uint64_t g : generations) mask |= c.SampleMask(g);
  return mask;
}

// ---- sampler census (spec 8 row 2, 4.1 A2 / A4) ----------------------------------------------------
// A4: a G tap may become a subpassLoad only with one mip, min = mag = NEAREST, no anisotropy
// (filter values of xenos::TextureFilter: 0 point, 1 linear; AnisoFilter 0 disabled).
inline bool NdGmPointSampler(uint32_t min_filter, uint32_t mag_filter, uint32_t mip_filter,
                             uint32_t aniso, uint32_t mips) {
  (void)mip_filter;  // (one mip: the mip filter selects nothing)
  return mips == 1 && min_filter == 0 && mag_filter == 0 && aniso == 0;
}
// A2: c208.zw (ps14: c212.zw) equal to 1/width, 1/height bit for bit.
inline bool NdGmReciprocalExact(uint32_t z_bits, uint32_t w_bits, uint32_t width, uint32_t height) {
  if (!width || !height) return false;
  const float z = 1.0f / float(width), w = 1.0f / float(height);
  uint32_t zb = 0, wb = 0;
  static_assert(sizeof(float) == sizeof(uint32_t));
  std::memcpy(&zb, &z, sizeof(zb));
  std::memcpy(&wb, &w, sizeof(wb));
  return zb == z_bits && wb == w_bits;
}
