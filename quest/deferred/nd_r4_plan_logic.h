// The pure decisions of R4 - the frame planner (the ps41 / ps31 / P11 sequence and its interval
// scans), the commit gates after the prepare walk, and the ledger of the deferred P7 clear. Part
// of quest/deferred. Standalone (std only): included by quest/deferred/nd_r4.inc inside
// rex::graphics::gta4_native (graphics_system.cpp) and by the host test
// quest/deferred/tests/nd_r4_plan_tests.cpp; #pragma once makes a second include a no-op.
//
// NAMES (the 4-cycle of one dump frame): S0 = the RT0 surface (S40226690), S2 = RT2 (S402267F0),
// S12 = S40226760 (the target of ps31 / P11), T = the texture T402267A0 every one of the three
// swaps resolves into, A = 807 (resolve 16 destination, sampled by ps41 slot 0), G = the G-buffer
// depth-stencil (d529), d810 = the depth of P11. "Resolve 768 / 274 / 812" are recognised by
// shape, not by number: 768 = the colour resolve of S0 into T with a colour AND a depth clear
// right before ps41; 274 = the colour resolve of S2 (ps41's RT2) into T with a colour clear; 812 =
// the first resolve of S12 into T with a colour clear after ps31.
//
// THE SEQUENCE: [resolve 20 of G] -> resolve 16 (A, exponent 0, no clear) -> 768 -> ps41
// (A11692B372C58D98 / vs20 2299F2D447D96CC6) -> [273] -> 274 -> [handoff] -> [ps32 ...] -> ps31
// (AA4B4CAEF92222CC) -> [P11: ps27 / ps28 draws on S12 + d810] -> 812. Predicates (any miss
// refuses the whole frame, reason counted):
//   * ps41: only RT2 attached, RT2 write mask without RGB, no blending, no alpha test / A2C, no
//     clip planes, single-sampled, depth-stencil without effect, textures = stages {0, 1} with
//     stage 0 = A and stage 1 = T (= I526 after the planned swap of 768);
//   * ps31: only RT0 = S12 attached, write mask F, no blending / alpha test / A2C, no depth,
//     texture = stage {0} = T (= C = I528 after the swap of 274); sampler point and c208.zw =
//     1/W, 1/H are commit gates (the GS side computes them, NdR4CommitGates);
//   * P11 draws (the run of draws on S12 after ps31 until another target): ps27 / ps28 only, RT0
//     write mask without A, no blend factor reading destination alpha;
//   * intervals: (ps41, 812) no writer of A (resolve into A) or of T other than 274 / 812 (resolve
//     into T); no draw / clear attaching S2 (C before 274, I526 after it) and no resolve of S2
//     other than 274; T sampled after 274 only by ps31; S12 attached only by ps31 and P11 before
//     812 and resolved only by 812; no handoff into S2 / S12 or from T after 274.
// COMMIT (after the walk, NdR4CommitGates): all three swaps (768, 274, 812) planned, ps31's
// sampler point / one mip, c208.zw exact, D4 does not rename 807 (R3 chain bit 8 planned).
//
// P7 LEDGER: the colour clear of I526 at resolve 274 is deferred to the start of resolve 812
// (P12); NdR4P7Ledger keeps at most one deferred clear: Defer opens it (a second Defer while open
// pays the first one first - never stacks), PayAt says what the caller records: nothing when the
// deferred treatment was a dead skip (the old path recorded no clear), the clear when the
// treatment is unchanged, LOST when the stereo treatment changed (the clear would land elsewhere;
// counted, never silent). A clear still open at the frame end is paid there ("late"); a frame
// aborted before that carries it to the next frame start, paid before the first command
// ("carried").
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

// ---- shader identities (census / flow dumps) -------------------------------------------------
inline constexpr uint64_t kNdR4Ps41 = 0xA11692B372C58D98ull;
inline constexpr uint64_t kNdR4Vs20 = 0x2299F2D447D96CC6ull;
inline constexpr uint64_t kNdR4Ps31 = 0xAA4B4CAEF92222CCull;
inline constexpr uint64_t kNdR4Ps32 = 0xB3D105989610E354ull;
inline constexpr uint64_t kNdR4Ps27 = 0x0ABF381FD2A17F49ull;
inline constexpr uint64_t kNdR4Ps28 = 0xB70C05C6FDD9E377ull;
inline constexpr uint64_t kNdR4Composite0 = 0x7756A65D296806FFull;  // X1: composite stage 0
inline constexpr uint64_t kNdR4Composite1 = 0x5D2A71133DA823F7ull;

// ---- gta4_quest_nd_ps41 bits --------------------------------------------------------
inline constexpr uint32_t kNdR4Core = 0x1u;     // R4: P9 removed, P7 deferred, ps41 in F1
inline constexpr uint32_t kNdR4Fold = 0x2u;     // R4: ps41' (relocation variant) first in P11, F1 fallback
inline constexpr uint32_t kNdR4Rename = 0x4u;   // R4: C <-> S image rename, ps31 (P10) removed
inline constexpr uint32_t kNdR4Early = 0x8u;    // R4 (not in this build)
inline constexpr uint32_t kNdR4P4 = 0x10u;      // P4 -> R3 debt (a), needs gta4_quest_nd_chain & 1
inline constexpr uint32_t kNdR4NoPs41 = 0x20u;  // with 1: ps41 not recorded at all, composite mode 4
inline constexpr uint32_t kNdR4Last = 0x40u;    // option (not in this build)
inline constexpr uint32_t kNdR4Dry = 0x100u;    // dry-run: planner, probes X1-X11, counters
inline constexpr uint32_t kNdR4Known = 0x17Fu;
inline constexpr uint32_t kNdR4Unimplemented = kNdR4Early | kNdR4Last;

// ---- abstract commands -------------------------------------------------------------------------
// A guest surface identity (as NdR3SameSurface / PlanResolveSwap's scan: handle, else address).
struct NdR4Key {
  uint32_t handle = 0;
  uint32_t address = 0;
  // (R4 fix) The rest of the guest placement key's inputs (SurfaceDescriptor base / width /
  // height; GuestPlacementKey = address & 0x7FF, pitch from base, sample size): the renderer's
  // access decides "same placement key" from them (same_place); Same() does not use them.
  uint32_t base = 0, width = 0, height = 0;
  bool Valid() const { return handle != 0; }
  bool Same(const NdR4Key& o) const {
    return handle && o.handle && (handle == o.handle || (address && address == o.address));
  }
};

enum class NdR4Kind : uint8_t { kOther = 0, kDraw, kClear, kResolve, kHandoff };

inline constexpr uint32_t kNdR4MaxTex = 16;
// Resolve flags (ResolveCommand::flags after NormalizeResolveSampleFlags).
inline constexpr uint32_t kNdR4ResolveClearColor = 1u << 8;
inline constexpr uint32_t kNdR4ResolveClearDepth = 1u << 9;

struct NdR4Cmd {
  NdR4Kind kind = NdR4Kind::kOther;
  // Draws / clears. Attachments by the recorder's rule (bound AND used).
  uint64_t ps = 0, vs = 0;
  std::array<NdR4Key, 4> color{};
  uint8_t color_used = 0;
  NdR4Key depth{};
  bool depth_used = false;
  uint32_t write_mask = 0;        // packed R|G|B|A nibble per slot (slot i at bits 4i..4i+3)
  uint32_t used_texture_mask = 0;
  std::array<uint64_t, kNdR4MaxTex> tex{};  // texture generation per stage (0: none)
  bool blend = false;             // an attached slot blends (not identity)
  bool dst_alpha = false;         // a blend factor of an attached slot reads destination alpha
  bool alpha_test = false;
  bool a2c = false;
  bool clip_planes = false;
  bool ds_effect = false;         // the depth-stencil state can change d / s (NOT D1a's predicate)
  bool msaa = false;
  // Resolves.
  NdR4Key source{};               // the resolved surface
  NdR4Key clear_color{};          // the surface its colour clear writes (render_targets[flags & 7])
  NdR4Key clear_depth{};          // the bound depth-stencil its depth clear writes
  uint32_t flags = 0;
  uint64_t destination = 0;       // texture generation
  bool exp0 = true;               // exponent 0, no format parameters
  // Handoffs.
  NdR4Key handoff_destination{};
  uint64_t handoff_source = 0;    // texture generation

  bool IsDraw() const { return kind == NdR4Kind::kDraw; }
  bool Samples(uint64_t generation) const {
    if (!generation) return false;
    for (uint32_t s = 0; s < kNdR4MaxTex; ++s)
      if ((used_texture_mask >> s & 1u) && tex[s] == generation) return true;
    return false;
  }
  bool Attaches(const NdR4Key& k) const {
    if (kind != NdR4Kind::kDraw && kind != NdR4Kind::kClear) return false;
    for (uint32_t s = 0; s < 4; ++s)
      if ((color_used >> s & 1u) && color[s].Same(k)) return true;
    return depth_used && depth.Same(k);
  }
  // The same surface object (handle) as a target of a draw / clear.
  bool AttachesHandle(const NdR4Key& k) const {
    if ((kind != NdR4Kind::kDraw && kind != NdR4Kind::kClear) || !k.handle) return false;
    for (uint32_t s = 0; s < 4; ++s)
      if ((color_used >> s & 1u) && color[s].handle == k.handle) return true;
    return depth_used && depth.handle == k.handle;
  }
  bool ColourResolve() const { return kind == NdR4Kind::kResolve && (flags & 7u) != 4u; }
  // The surfaces a resolve reads or writes besides its destination texture.
  bool ResolveTouches(const NdR4Key& k) const {
    if (kind != NdR4Kind::kResolve) return false;
    return source.Same(k) || ((flags & kNdR4ResolveClearColor) && clear_color.Same(k)) ||
           ((flags & kNdR4ResolveClearDepth) && clear_depth.Same(k));
  }
};

// ---- R4: how a command touches a surface ------------------------------
// The renderer keys surface OBJECTS (and their images) by handle; EDRAM aliasing goes through the
// placement owners (GuestPlacementKey = base tiles, pitch, sample size, depth): a draw / clear
// target materializes from its key's current owner, a resolve reads its key's owner, a resolve
// clear writes its key's owner (else the object of its own handle). So another handle reaches a
// surface's image only through the same placement key AND only while that surface owns the key.
//   kSame   the same handle: the same object / image.
//   kAlias  another handle with the same placement key (the access's same_place; without one - host
//           tests - the same address word stands in, conservatively).
//   kAddr   another handle with the same address word only: another image, another key - no data path.
enum class NdR4Rel : uint8_t { kNone = 0, kAddr, kAlias, kSame };
inline constexpr const char* kNdR4RelNames[4] = {"none", "addr", "alias", "handle"};
enum NdR4TouchRole : uint8_t {
  kNdR4TrNone = 0, kNdR4TrC0, kNdR4TrC1, kNdR4TrC2, kNdR4TrC3, kNdR4TrDepth, kNdR4TrSource,
  kNdR4TrClearColor, kNdR4TrClearDepth, kNdR4TrHandoff, kNdR4TrCount
};
inline constexpr const char* kNdR4TouchRoleNames[kNdR4TrCount] = {
    "-", "rt0", "rt1", "rt2", "rt3", "ds", "resolve_src", "resolve_clear_c", "resolve_clear_d", "handoff"};
struct NdR4Touch {
  NdR4Rel rel = NdR4Rel::kNone;
  uint8_t role = kNdR4TrNone;
  NdR4Key key{};   // the command's descriptor that touches
  uint8_t rels = 0;  // every relation seen over the command's descriptors (bit = NdR4Rel)
  bool Any() const { return rel != NdR4Rel::kNone; }
  bool Handle() const { return rel == NdR4Rel::kSame; }
  bool Has(NdR4Rel r) const { return (rels >> uint32_t(r) & 1u) != 0; }
};
template <typename Access>
NdR4Rel NdR4Relate(const Access& a, const NdR4Key& d, const NdR4Key& s, bool depth) {
  if (!d.handle || !s.handle) return NdR4Rel::kNone;
  if (d.handle == s.handle) return NdR4Rel::kSame;
  const bool same_address = d.address && d.address == s.address;
  bool alias = same_address;
  if constexpr (requires { a.same_place(d, s, depth); }) alias = a.same_place(d, s, depth);
  if (alias) return NdR4Rel::kAlias;
  return same_address ? NdR4Rel::kAddr : NdR4Rel::kNone;
}
// The strongest relation of any descriptor of the command to s (s a colour surface when
// s_depth = false: a depth descriptor can be the same handle or share the address word, never
// the colour placement key), the first role of that strength.
template <typename Access>
NdR4Touch NdR4TouchOf(const Access& a, const NdR4Cmd& c, const NdR4Key& s, bool s_depth = false) {
  NdR4Touch t;
  const auto take = [&](const NdR4Key& d, bool depth, uint8_t role) {
    NdR4Rel r = NdR4Relate(a, d, s, depth);
    if (r == NdR4Rel::kAlias && depth != s_depth)
      r = d.address && d.address == s.address ? NdR4Rel::kAddr : NdR4Rel::kNone;
    if (r != NdR4Rel::kNone) t.rels |= uint8_t(1u << uint32_t(r));
    if (uint8_t(r) > uint8_t(t.rel)) {
      t.rel = r;
      t.role = role;
      t.key = d;
    }
  };
  switch (c.kind) {
    case NdR4Kind::kDraw:
    case NdR4Kind::kClear:
      for (uint32_t slot = 0; slot < 4; ++slot)
        if (c.color_used >> slot & 1u) take(c.color[slot], false, uint8_t(kNdR4TrC0 + slot));
      if (c.depth_used) take(c.depth, true, kNdR4TrDepth);
      break;
    case NdR4Kind::kResolve:
      take(c.source, !c.ColourResolve(), kNdR4TrSource);
      if (c.flags & kNdR4ResolveClearColor) take(c.clear_color, false, kNdR4TrClearColor);
      if (c.flags & kNdR4ResolveClearDepth) take(c.clear_depth, true, kNdR4TrClearDepth);
      break;
    case NdR4Kind::kHandoff:
      take(c.handoff_destination, true, kNdR4TrHandoff);
      break;
    default:
      break;
  }
  return t;
}

// ---- planner -----------------------------------------------------------------------------------
enum NdR4Reason : uint32_t {
  kNdR4Ok = 0,
  kNdR4RNoPs41,      // no ps41 / vs20 draw
  kNdR4RPs41State,   // ps41 predicate
  kNdR4RNo768,       // no colour+depth-clear resolve of RT0 right before ps41
  kNdR4RNo16,        // no resolve 16 into ps41's slot 0 texture
  kNdR4RPs41Tex,     // ps41 slot 1 is not 768's destination
  kNdR4RBefore,      // between 768 and ps41: something else
  kNdR4RNo274,       // no colour-clear resolve of S2 into T after ps41
  kNdR4RNoPs31,      // no ps31 after 274
  kNdR4RPs31State,   // ps31 predicate
  kNdR4RP11State,    // a P11 draw is not ps27 / ps28 without alpha writes / DST_ALPHA
  kNdR4RNo812,       // no colour-clear resolve of S12 into T after ps31 / P11
  kNdR4RAWriter,     // a write of A in (ps41, 812)
  kNdR4RTWriter,     // a resolve into T other than 274 / 812 in (ps41, 812)
  kNdR4RTReader,     // T sampled after 274 by something other than ps31
  kNdR4RS2Touch,     // S2 attached / resolved in (ps41, 812) other than by 274
  kNdR4RS12Touch,    // S12 attached / resolved before 812 other than by ps31 / P11 / 812
  kNdR4RHandoff,     // a handoff into S2 / S12 or from T after 274
  kNdR4RSwaps,       // commit: a swap of 768 / 274 / 812 not planned
  kNdR4RSampler,     // commit: ps31 sampler not point / one mip
  kNdR4RC208,        // commit: ps31 c208.zw not 1/W, 1/H
  kNdR4RD4,          // commit / latch: R3 D4 renames 807 this frame or its debts are open
  kNdR4ROldPath,     // latch: diagnostic / probe / oracle / census / stats frame
  kNdR4RNoD1,        // latch: bit 0x10 without gta4_quest_nd_chain & 1 (or D1 planned elsewhere)
  kNdR4RRecord,      // record: a record-time check failed before ps41 was skipped
  kNdR4RForced,      // latch: fault injection (gta4_quest_nd_r4_force_miss, mode 1)
  kNdR4ReasonCount
};
inline constexpr const char* kNdR4ReasonNames[kNdR4ReasonCount] = {
    "ok",       "nops41", "ps41_state", "no768",  "no16",     "ps41_tex", "before",
    "no274",    "nops31", "ps31_state", "p11",    "no812",    "a_writer", "t_writer",
    "t_reader", "s2",     "s12",        "handoff", "swaps",   "sampler",  "c208",
    "d4",       "old_path", "no_d1",    "record",  "forced"};

inline constexpr size_t kNdR4None = SIZE_MAX;

struct NdR4Plan {
  uint32_t reason = kNdR4RNoPs41;
  size_t r20 = kNdR4None, r16 = kNdR4None, r768 = kNdR4None, ps41 = kNdR4None,
         r273 = kNdR4None, r274 = kNdR4None, handoff = kNdR4None, ps31 = kNdR4None,
         p11_first = kNdR4None, p11_last = kNdR4None, r812 = kNdR4None;
  size_t s2_first = kNdR4None;  // the first command of the frame attaching S2 (P-2: X10)
  NdR4Key s0{}, s2{}, s12{}, g{}, d810{};
  uint64_t a = 0, t = 0;
  // X5 census (counted whatever the outcome, up to where the scan got).
  uint32_t ps32 = 0;            // ps32 draws between 274 and ps31
  uint32_t p11_draws = 0;
  uint32_t readers_t = 0;       // draws sampling T in (274, 812) (ps31 included)
  uint32_t readers_s12 = 0;     // commands attaching / resolving S12 in (274, ps31)
  uint32_t readers_s2 = 0;      // commands attaching S2 in (r20, 274) other than ps41
  uint32_t resolves_g = 0;      // depth resolves of G in the frame (a second resolve 20)
  // R4 (computed when the planner is asked for it, NdR4PlanFrame(.., rename = true), and the
  // frame plan is ok): kNdR4RnOk or why the rename cannot run this frame (R4 still runs).
  uint32_t rename_reason = 1;   // kNdR4RnOff (see below) until computed
  // R4's history condition on THIS frame's tail: a command after 812 attaching S2 / S12 (by
  // handle: the recorder's surface objects are keyed by it), resolving / clearing them or handing
  // off into them writes C / S after P7 / P12 cleared them - the next frame's C-start / S-start
  // would not be V7 / V12. Computed with rename_reason (rename = true, plan ok).
  bool rename_tail_dirty = false;
  // (R4 fix) Diagnostics of the scans: the command that refused the rename (s2_early / s12_early) and
  // how it touched; the first command in [0, ps31) touching S12 through another handle (alias / address
  // word only: no refusal - the latch's owner gate covers the alias path) and how many such commands
  // the frame has.
  size_t rename_first = kNdR4None;
  NdR4Touch rename_touch{};
  size_t s12_other_first = kNdR4None;
  NdR4Touch s12_other_touch{};
  uint32_t s12_other_n = 0;
  bool has_p11() const { return p11_first != kNdR4None; }
};

// ---- R4: the C <-> S rename (as implemented) ------------------
// C = the image S2 holds at the frame start (528 of the dump frame: cleared by the previous frame's
// P7 = V7 in its eye areas), S = the image S12 holds (812: cleared by the previous P12 = V12). Old
// path: the G-buffer writes RT2 into C, 274 swaps C into T, ps31 (P10) copies T = C into S12 = S in
// the eye window (point, write mask F: an exact copy, O2), 812 swaps S into T and C into S12, P12
// clears C. R4: at the first command attaching S2 (E1) the two surface objects S2 and S12 exchange
// their images (resource, layout, mip views, descriptor lifetime - the fields ExecuteResolveSwap
// moves with an image; NOT the descriptor slots, which the plan already moved for the old path), so
// the G-buffer writes RT2 into S; 274 swaps S into T; at ps31 (E2) S12 and T exchange their images
// (S12 = S, T = C) and ps31 is not recorded (its bookkeeping is: P9's materialization goes through
// NdR4Mat812, ps31's kDrawColor claim, its sampled views); F1 / P11 write S as before; 812 swaps S
// into T and C into S12 (E2 and the 812 swap are the same transposition): from ps31 on, every
// surface / texture object holds exactly the image the old path gives it, and the descriptor slots
// (prepared at plan time for the old path) agree again.
// Content: S after the G-buffer = RT2 over S's start content, old C after the G-buffer = RT2 over
// C's start content; ps31 copies C into S over the eye areas. Equal iff S-start == C-start over the
// G-buffer's areas: both were cleared by the previous frame (V7 / V12) over that frame's eye areas
// - the gate below (same bits, this frame's areas inside both previous clear areas, the images not
// moved since; checked again by the oracle G0 on the real images). Outside the areas nothing writes
// either image in either path; C ends cleared by P12 over the same areas in both.
// Plan scans (any miss: no rename this frame): S2 first attached at s2_first < ps41; in [0, ps41) no
// resolve / handoff touches S2 (handle, address word or placement key); in [s2_first, ps41) and
// (ps41, 274) no draw / clear attaches another handle with S2's placement key (it would materialize
// from S2's object, which holds S there); in [0, ps41) nothing touches S12's HANDLE (attach,
// resolve, resolve clear, handoff) - nor 274, which R4's scan skips; (ps41, 812) is the R4 scan (S2
// only by 274, S12 only by ps31 / P11 / 812, T read only by ps31).
// (fix: every frame was refused "s12_early" - the scan matched S12 by Same(), i.e. by the address
// word too, and other surfaces of S12's EDRAM base are attached / resolved before ps41.) Another
// handle reaches S12's image only through S12's placement key while S12's object owns it (NdR4Touch
// above). S12's object claims a key only by a command on its own handle or as the key's current
// owner; so if it owns nothing at the frame start (latch: kNdR4RnOwner) and no command before ps31
// uses its handle (this scan to ps41, R4's to 812), it owns nothing until ps31 and no alias reads or
// writes its image in [E1, E2). Model: TestRenameOwnerModel.
enum NdR4RenameReason : uint32_t {
  kNdR4RnOk = 0,
  kNdR4RnOff,        // bit 4 clear / not computed
  kNdR4RnPlan,       // the R4 plan refused (no R4 frame)
  kNdR4RnNoS2,       // no command attaching S2 before ps41
  kNdR4RnS2Early,    // a resolve / handoff touches S2 before ps41
  kNdR4RnS12Early,   // S12 (its handle) attached / resolved / handed off before ps41
  kNdR4RnLive,       // latch: not a live R4 frame
  kNdR4RnHist,       // latch: no history (the previous frame was not a live R4 frame with P7 paid
                     //        and P12 seen) or the history is of another frame
  kNdR4RnImages,     // latch: S2 / S12 do not hold the images the previous P7 / P12 cleared
  kNdR4RnShape,      // latch: S2 / S12 differ in format / extent / samples, or not RGBA8 / 1x
  kNdR4RnValue,      // latch: the previous P7 and P12 clear values differ (V7 != V12)
  kNdR4RnPrevClear,  // latch: a previous clear was a dead skip / not an eye scope / not whole-surface
  kNdR4RnKind,       // E1: this frame's treatment is not an eye scope / dead / multiview
  kNdR4RnArea,       // E1: this frame's eye area is not inside both previous clear areas
  kNdR4RnEarly,      // E1: S2 / S12 objects not found or another check at the exchange
  kNdR4RnTail,       // latch: the previous frame touched S2 / S12 after 812 (NdR4Plan::rename_tail_dirty)
  kNdR4RnOwner,      // latch / E1: S12's object is the current owner of its placement key: an alias of
                     //        S12 (another handle, S12's key) would read / write S12's image
  kNdR4RenameReasonCount
};
inline constexpr const char* kNdR4RenameReasonNames[kNdR4RenameReasonCount] = {
    "ok", "off", "plan", "nos2", "s2_early", "s12_early", "live", "hist", "images", "shape",
    "value", "prev_clear", "kind", "area", "e1", "tail", "s12_owner"};

// A half-open pixel rectangle [x0, x1) x [y0, y1) (std-only twin of VkRect2D).
struct NdR4Rect {
  int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool Empty() const { return x1 <= x0 || y1 <= y0; }
  bool Inside(const NdR4Rect& o) const {  // this within o (an empty rect is inside anything)
    return Empty() || (x0 >= o.x0 && y0 >= o.y0 && x1 <= o.x1 && y1 <= o.y1);
  }
};
// One colour clear of the previous frame (P7 of I526 / P12 of C), as recorded.
struct NdR4ClearFact {
  bool seen = false;
  bool eye = false;           // an eye scope (kind 1), not multiview
  bool dead = false;          // Dead skip (nothing was written)
  bool whole = false;         // a load-op CLEAR of the whole surface (not explicit, full)
  bool recorded = false;      // the clear was actually recorded (P7: paid, not lost)
  std::array<uint32_t, 4> bits{};
  NdR4Rect left{}, right{};
  uint64_t image = 0;         // VkImage identity cleared
};
struct NdR4RenameHistory {
  bool valid = false;
  bool tail_dirty = false;    // that frame wrote S2 / S12 after 812 (its plan's rename_tail_dirty)
  uint32_t frame = 0;         // the frame the facts are of
  NdR4ClearFact p7, p12;
};
// The latch gate (frame start): images and shapes of S2 / S12 now.
struct NdR4RenameLatch {
  bool live = false;
  uint32_t frame = 0;          // this frame
  uint64_t s2_image = 0, s12_image = 0;
  bool shape_ok = false;       // same format / extent / samples, RGBA8, 1x, colour aspect
  bool s12_owner = false;      // S12's object is the current owner of a placement key
};
inline uint32_t NdR4RenameLatchGate(uint32_t plan_rename_reason, const NdR4RenameHistory& h,
                                    const NdR4RenameLatch& now) {
  if (plan_rename_reason != kNdR4RnOk) return plan_rename_reason;
  if (!now.live) return kNdR4RnLive;
  if (!h.valid || !h.p7.seen || !h.p12.seen || h.frame + 1 != now.frame) return kNdR4RnHist;
  if (h.tail_dirty) return kNdR4RnTail;
  if (now.s12_owner) return kNdR4RnOwner;
  if (!h.p7.image || h.p7.image != now.s2_image || !h.p12.image || h.p12.image != now.s12_image ||
      now.s2_image == now.s12_image)
    return kNdR4RnImages;
  if (!now.shape_ok) return kNdR4RnShape;
  if (!h.p7.eye || !h.p12.eye || h.p7.dead || h.p12.dead || !h.p7.whole || !h.p12.whole ||
      !h.p7.recorded || !h.p12.recorded)
    return kNdR4RnPrevClear;
  if (h.p7.bits != h.p12.bits) return kNdR4RnValue;
  return kNdR4RnOk;
}
// E1 (the first command attaching S2): this frame's eye areas inside both previous clear areas.
// (Window unchanged or shrunk: ok; a whole-eye frame after windowed frames or a moved / grown
// window: refused - outside the previous clear areas C and S hold different leftovers of the
// 4-cycle; a whole-eye frame after a whole-eye frame: ok.)
inline uint32_t NdR4RenameAreaGate(const NdR4RenameHistory& h, bool eye, bool dead, bool multiview,
                                   const NdR4Rect& left, const NdR4Rect& right) {
  if (!eye || dead || multiview) return kNdR4RnKind;
  if (left.Empty() && right.Empty()) return kNdR4RnKind;
  if (!left.Inside(h.p7.left) || !left.Inside(h.p12.left) || !right.Inside(h.p7.right) ||
      !right.Inside(h.p12.right))
    return kNdR4RnArea;
  return kNdR4RnOk;
}
// The order of the frame's image exchanges (E1 = S2 <-> S12 at the first S2 command, E2 = S12 <-> T
// at ps31) against the planned swaps 768 (S0 <-> T), 274 (S2 <-> T), 812 (S12 <-> T): what a frame
// that stops without E2 (aborted before ps31, or E2 impossible at ps31 - 274 not executed) must do
// at its exit so that, after the remaining planned swaps run (FinalizePlannedResolveSwaps, later, in
// plan order), every object holds the image the old path gives it (the descriptor slots were moved
// at plan time for the old path). The fix-up is E1 conjugated by the swaps executed after it (E1
// precedes 768: s2_first < 768 < ps41). With the transpositions E1 = (S2 S12), 768 = (S0 T), 274 =
// (S2 T), 812 = (S12 T) - 768 leaves (S2 S12) unchanged, so only 274 / 812 decide:
//   274 no,  812 no: undo E1 (S2 S12)                    -> then 274, 812 as planned
//   274 yes, 812 no: (S12 T) = E2 (274 E1 274)           -> then 812
//   274 yes, 812 yes: (S12 T) (812 274 E1 274 812)        (nothing left)
//   274 no,  812 yes: (S2 T)  (812 E1 812)                -> then 274
// (the first version undid E1 whenever 274 had not executed - wrong once 812 executed, leaving the
// objects off their slots for every later frame.) Host test TestRenameExitPermutation.
enum NdR4RenameExit : uint32_t {
  kNdR4RnExitNothing = 0,
  kNdR4RnExitE2,      // S12 <-> T
  kNdR4RnExitUndoE1,  // S2 <-> S12
  kNdR4RnExitS2T,     // S2 <-> T
};
inline uint32_t NdR4RenameExitAction(bool e1_done, bool e2_done, bool swap274_executed,
                                     bool swap812_executed) {
  if (!e1_done || e2_done) return kNdR4RnExitNothing;
  if (swap274_executed) return kNdR4RnExitE2;
  return swap812_executed ? kNdR4RnExitS2T : kNdR4RnExitUndoE1;
}

// ---- R4 0x10 as the enabler of R3 D2 at VRS >= 2x2 ----------------------
// D2's prepare-time plan (nd_r3_chain.inc) trusts D1's list of dropped writes of G (P4, ps41's
// attachment) only when D1 can drop them at record. At VRS 4 R3's D1a refuses (ps41's own scope is
// foveated, the detached one would not be), but under R4 + 0x10 ps41 never attaches G (F1:
// Zr) and P4 is debt (a) (nd_r4_owns_p4_). The prepare of frame N cannot see frame N's latch, so the
// trust is a prediction: the cvar bits ask for it and the last kNdR4P4TrustFrames recorded frames
// all owned P4 with ps41 skipped and written by R4. A miss (R4 refuses at record) is D2's existing
// "broken" path (debt (b) paid inside the rename, counted, 150 plans of distrust) - the same risk
// D2 takes at VRS 0 with D1a's record-time refusals.
// the prediction is no longer a safety condition - D2's window owns D1's drops at record
// (nd_r3_plan_logic.h NdR3D1P4FsrGate / NdR3Ps41Transparent), so a miss stays exact. D2 trusts the
// drops on the cvars alone (NdR4P4Wanted); the streak is kept for the log.
inline bool NdR4P4Wanted(uint32_t ps41_bits, uint32_t nd_chain) {
  return (ps41_bits & (kNdR4Core | kNdR4P4)) == (kNdR4Core | kNdR4P4) && (nd_chain & 1u) != 0;
}
// Fault injection (gta4_quest_nd_r4_force_miss = period N, _mode bits): every N-th frame with
// 0x10 asked for (counter = 1, 2, ...) R4 misses on purpose: mode 1 at the latch (R4 not live), 2 at
// ps41 (rec=forced), 4 the record side ignores D2's ownership on that frame (negative control:
// the D2 oracle must then see the miss), 8 no forced D2 probe on that frame (the production path:
// copy skipped, debt (b) open). Returns this frame's mode bits (0: not forced).
inline constexpr uint32_t kNdR4ForceLatch = 1u, kNdR4ForcePs41 = 2u, kNdR4ForceNoFailsafe = 4u,
                          kNdR4ForceNoProbe = 8u;
inline uint32_t NdR4ForceMissBits(uint32_t period, uint32_t mode, uint64_t counter) {
  if (!period || !(mode & (kNdR4ForceLatch | kNdR4ForcePs41)) || !counter) return 0;
  return counter % period == 0 ? (mode & 15u) : 0u;
}
inline constexpr uint32_t kNdR4P4TrustFrames = 4;
struct NdR4P4Trust {
  uint32_t streak = 0;
  // A recorded frame ended: R4 owned P4 (nd_r4_owns_p4_) and ps41 was skipped and written (F1/F0).
  void Frame(bool owned_and_written) { streak = owned_and_written ? std::min(streak + 1, 1000000u) : 0u; }
  bool Trusted() const { return streak >= kNdR4P4TrustFrames; }
};

namespace nd_r4_detail {
inline bool IsResolveInto(const NdR4Cmd& c, uint64_t generation) {
  return c.kind == NdR4Kind::kResolve && generation && c.destination == generation;
}
inline uint32_t WriteMask(const NdR4Cmd& c, uint32_t slot) { return (c.write_mask >> (slot * 4u)) & 0xFu; }
}  // namespace nd_r4_detail

// Access: size() and at(i) -> NdR4Cmd (by value or reference); optionally is_ps41(i) (a cheap
// test of the ps41 / vs20 draw, so the search does not build every command before ps41).
// The scans bind at(i) by const reference (a by-value access's temporary lives as long as the
// reference), so the renderer's access (nd_r4.inc
// NdR4Access: each command unpacked once per frame into a dense memo) is read in place instead of
// copying the ~370-byte command on every visit of every scan. A reference returned by at(i) must
// stay valid for the whole plan (the memo is never resized inside it). The values read are the
// same; nd_r4.inc gta4_quest_nd_r4_plan_ref 0 restores the per-visit copy (a by-value wrapper).
// census = false (frames without the dry-run): the X5 census and s2_first (X10) are not computed -
// the full-frame scan is skipped; the decision (reason, indices, keys) is the same.
template <typename Access>
NdR4Plan NdR4PlanFrame(const Access& a, bool census = true, bool rename = false) {
  using namespace nd_r4_detail;
  NdR4Plan p;
  p.rename_reason = rename ? kNdR4RnPlan : kNdR4RnOff;
  const size_t n = a.size();
  // ---- ps41.
  for (size_t i = 0; i < n; ++i) {
    bool hit = false;
    if constexpr (requires { a.is_ps41(i); }) {
      hit = a.is_ps41(i);
    } else {
      const NdR4Cmd& c = a.at(i);
      hit = c.IsDraw() && c.ps == kNdR4Ps41 && c.vs == kNdR4Vs20;
    }
    if (hit) {
      p.ps41 = i;
      break;
    }
  }
  if (p.ps41 == kNdR4None) return p;
  const NdR4Cmd& ps41 = a.at(p.ps41);
  p.s2 = ps41.color[2];
  p.g = ps41.depth;
  p.a = ps41.tex[0];
  // (R4 needs s2_first too; it lies before ps41, so its search stops there.) (fix, S2's HANDLE -
  // the first command on S2's object; another handle sharing its address word is another object,
  // harmless before E1 where both paths are the same.)
  for (size_t i = 0; census && i < n; ++i) {
    const NdR4Cmd& c = a.at(i);
    if (c.kind == NdR4Kind::kResolve && (c.flags & 7u) == 4u && p.g.Valid() && c.source.Same(p.g))
      ++p.resolves_g;
    if (p.s2_first == kNdR4None && p.s2.Valid() && c.AttachesHandle(p.s2)) p.s2_first = i;
  }
  for (size_t i = 0; !census && rename && p.s2.Valid() && i < p.ps41; ++i) {
    if (a.at(i).AttachesHandle(p.s2)) {
      p.s2_first = i;
      break;
    }
  }
  const auto refuse = [&](uint32_t r) {
    p.reason = r;
    return p;
  };
  if (ps41.color_used != 0x4u || !p.s2.Valid() || WriteMask(ps41, 2) != 0x8u || ps41.blend ||
      ps41.alpha_test || ps41.a2c || ps41.clip_planes || ps41.ds_effect || ps41.msaa ||
      ps41.used_texture_mask != 0x3u || !ps41.tex[0] || !ps41.tex[1])
    return refuse(kNdR4RPs41State);
  // ---- back: 768 right before ps41 (nothing between but render-phase noise), 16 before it.
  bool before_other = false;
  for (size_t k = p.ps41; k-- > 0;) {
    const NdR4Cmd& c = a.at(k);
    if (c.kind == NdR4Kind::kOther) continue;
    if (c.ColourResolve() && (c.flags & kNdR4ResolveClearColor) && (c.flags & kNdR4ResolveClearDepth))
      p.r768 = k;
    else
      before_other = c.kind != NdR4Kind::kResolve;
    break;
  }
  if (p.r768 == kNdR4None) return refuse(before_other ? kNdR4RBefore : kNdR4RNo768);
  const NdR4Cmd& r768 = a.at(p.r768);
  p.s0 = r768.source;
  p.t = r768.destination;
  if (!p.t || ps41.tex[1] != p.t) return refuse(kNdR4RPs41Tex);
  for (size_t k = p.r768; k-- > 0;) {
    const NdR4Cmd& c = a.at(k);
    if (c.kind == NdR4Kind::kResolve && c.ColourResolve() && c.destination == p.a) {
      if (c.exp0 && !(c.flags & (kNdR4ResolveClearColor | kNdR4ResolveClearDepth))) p.r16 = k;
      break;
    }
    if (c.kind == NdR4Kind::kDraw || c.kind == NdR4Kind::kClear) {
      // Anything between 16 and 768 writing A / T or attaching RT0 / S2 makes the chain unknown.
      if (c.Attaches(p.s0) || c.Attaches(p.s2)) break;
    }
  }
  if (p.r16 == kNdR4None) return refuse(kNdR4RNo16);
  for (size_t k = p.r16; k-- > 0;) {
    const NdR4Cmd& c = a.at(k);
    if (c.kind == NdR4Kind::kResolve && (c.flags & 7u) == 4u && p.g.Valid() && c.source.Same(p.g)) {
      p.r20 = k;
      break;
    }
  }
  // ---- forward: [273] -> 274.
  for (size_t i = p.ps41 + 1; i < n; ++i) {
    const NdR4Cmd& c = a.at(i);
    if (c.kind == NdR4Kind::kResolve && c.ColourResolve() && (c.flags & kNdR4ResolveClearColor) &&
        c.source.Same(p.s2) && c.destination == p.t && (c.flags & 7u) == 2u) {
      p.r274 = i;
      break;
    }
    if (c.kind == NdR4Kind::kResolve && c.ColourResolve() && (c.flags & 7u) == 1u &&
        p.r273 == kNdR4None)
      p.r273 = i;
  }
  if (p.r274 == kNdR4None) return refuse(kNdR4RNo274);
  // ---- ps31 after 274 (handoff and ps32 draws may sit between).
  for (size_t i = p.r274 + 1; i < n; ++i) {
    const NdR4Cmd& c = a.at(i);
    if (c.IsDraw() && c.ps == kNdR4Ps31) {
      p.ps31 = i;
      break;
    }
    if (c.kind == NdR4Kind::kHandoff && p.handoff == kNdR4None) p.handoff = i;
    if (c.IsDraw() && c.ps == kNdR4Ps32) ++p.ps32;
  }
  if (p.ps31 == kNdR4None) return refuse(kNdR4RNoPs31);
  const NdR4Cmd& ps31 = a.at(p.ps31);
  p.s12 = ps31.color[0];
  if (ps31.color_used != 0x1u || !p.s12.Valid() || WriteMask(ps31, 0) != 0xFu || ps31.blend ||
      ps31.alpha_test || ps31.a2c || ps31.depth_used || ps31.msaa ||
      ps31.used_texture_mask != 0x1u || ps31.tex[0] != p.t)
    return refuse(kNdR4RPs31State);
  // ---- P11: the run of draws on S12 right after ps31 (render-phase noise allowed).
  size_t next = p.ps31 + 1;
  for (size_t i = p.ps31 + 1; i < n; ++i) {
    const NdR4Cmd& c = a.at(i);
    if (c.kind == NdR4Kind::kOther) continue;
    if (!c.IsDraw() || !(c.color_used & 1u) || !c.color[0].Same(p.s12)) break;
    if (c.ps == kNdR4Ps31) break;
    if (p.p11_first == kNdR4None) {
      p.p11_first = i;
      p.d810 = c.depth;
    }
    if ((c.ps != kNdR4Ps27 && c.ps != kNdR4Ps28) || c.color_used != 0x1u ||
        (WriteMask(c, 0) & 0x8u) || c.dst_alpha || !c.depth.Same(p.d810))
      return refuse(kNdR4RP11State);
    p.p11_last = i;
    ++p.p11_draws;
    next = i + 1;
  }
  // ---- 812: the first resolve of S12 after ps31 / P11.
  for (size_t i = next; i < n; ++i) {
    const NdR4Cmd& c = a.at(i);
    if (c.kind == NdR4Kind::kResolve && c.source.Same(p.s12)) {
      if (c.ColourResolve() && (c.flags & kNdR4ResolveClearColor) && c.destination == p.t &&
          c.clear_color.Same(p.s12))
        p.r812 = i;
      break;
    }
  }
  if (p.r812 == kNdR4None) return refuse(kNdR4RNo812);
  // ---- interval scans over (ps41, 812).
  for (size_t i = p.ps41 + 1; i < p.r812; ++i) {
    const NdR4Cmd& c = a.at(i);
    const bool after274 = i > p.r274;
    if (i == p.r274 || i == p.ps31) continue;
    const bool in_p11 = p.has_p11() && i >= p.p11_first && i <= p.p11_last;
    if (c.kind == NdR4Kind::kResolve) {
      if (IsResolveInto(c, p.a)) return refuse(kNdR4RAWriter);
      if (IsResolveInto(c, p.t)) return refuse(kNdR4RTWriter);
      if (c.ResolveTouches(p.s2)) return refuse(kNdR4RS2Touch);
      if (c.ResolveTouches(p.s12)) return refuse(kNdR4RS12Touch);
      continue;
    }
    if (c.kind == NdR4Kind::kHandoff) {
      if (c.handoff_destination.Same(p.s2) || c.handoff_destination.Same(p.s12) ||
          (after274 && c.handoff_source == p.t))
        return refuse(kNdR4RHandoff);
      continue;
    }
    if (c.kind != NdR4Kind::kDraw && c.kind != NdR4Kind::kClear) continue;
    if (c.Attaches(p.s2)) return refuse(kNdR4RS2Touch);
    if (c.Attaches(p.s12) && !in_p11) return refuse(kNdR4RS12Touch);
    if (after274 && c.IsDraw() && c.Samples(p.t)) return refuse(kNdR4RTReader);
  }
  // ---- R4 scans: [0, ps41) for S2, [0, ps31) for S12 ((ps41, 812) above).
  if (rename) {
    p.rename_reason = kNdR4RnOk;
    if (p.s2_first == kNdR4None || p.s2_first >= p.ps41) p.rename_reason = kNdR4RnNoS2;
    const auto refuse_rn = [&](uint32_t why, size_t i, const NdR4Touch& t) {
      p.rename_reason = why;
      p.rename_first = i;
      p.rename_touch = t;
    };
    for (size_t i = 0; p.rename_reason == kNdR4RnOk && i < p.ps41; ++i) {
      const NdR4Cmd& c = a.at(i);
      if (c.kind == NdR4Kind::kOther) continue;
      // S2: a resolve / handoff by any relation (as before: handle or address word; now also the
      // placement key); from E1 on a draw / clear of another handle with S2's placement key.
      const NdR4Touch t2 = NdR4TouchOf(a, c, p.s2);
      if (t2.Any() && (c.kind == NdR4Kind::kResolve || c.kind == NdR4Kind::kHandoff)) {
        refuse_rn(kNdR4RnS2Early, i, t2);
        break;
      }
      if (t2.Has(NdR4Rel::kAlias) && i >= p.s2_first) {
        refuse_rn(kNdR4RnS2Early, i, t2);
        break;
      }
      // S12: its handle only (the alias path is the latch's owner gate).
      const NdR4Touch t12 = NdR4TouchOf(a, c, p.s12);
      if (t12.Handle()) {
        refuse_rn(kNdR4RnS12Early, i, t12);
        break;
      }
      if (t12.Any()) {
        if (p.s12_other_first == kNdR4None) {
          p.s12_other_first = i;
          p.s12_other_touch = t12;
        }
        ++p.s12_other_n;
      }
    }
    // (ps41 itself: S12 not attached - ps41's predicate admits RT2 only.) (ps41, 274): R4's scan
    // refuses S2 by Same(); another handle with S2's placement key but another address word too.
    for (size_t i = p.ps41 + 1; p.rename_reason == kNdR4RnOk && i < p.r274; ++i) {
      const NdR4Cmd& c = a.at(i);
      if (c.kind == NdR4Kind::kOther) continue;
      const NdR4Touch t2 = NdR4TouchOf(a, c, p.s2);
      if (t2.Has(NdR4Rel::kAlias)) refuse_rn(kNdR4RnS2Early, i, t2);
    }
    // S12 in (ps41, ps31): R4's scan refused its handle / address word there already, except at
    // 274, which it skips - 274's resolve clear on S12's handle would write S12's object (C in
    // [E1, E2)): refused. Placement-key aliases with another address word: counted.
    for (size_t i = p.ps41 + 1; p.rename_reason == kNdR4RnOk && i < p.ps31; ++i) {
      const NdR4Cmd& c = a.at(i);
      if (c.kind == NdR4Kind::kOther) continue;
      const NdR4Touch t12 = NdR4TouchOf(a, c, p.s12);
      if (t12.Handle()) {
        refuse_rn(kNdR4RnS12Early, i, t12);
        break;
      }
      if (t12.Any()) {
        if (p.s12_other_first == kNdR4None) {
          p.s12_other_first = i;
          p.s12_other_touch = t12;
        }
        ++p.s12_other_n;
      }
    }
    // The tail (812, n): the next frame's history. By handle, not Same(): only the same surface
    // object writes C / S (an EDRAM alias such as 813 writes its own image), and reads after
    // 812 do not matter (the rename is over).
    const auto ours = [&](const NdR4Key& k) {
      return k.handle && (k.handle == p.s2.handle || k.handle == p.s12.handle);
    };
    for (size_t i = p.r812 + 1; i < n && !p.rename_tail_dirty; ++i) {
      const NdR4Cmd& c = a.at(i);
      if (c.kind == NdR4Kind::kDraw || c.kind == NdR4Kind::kClear) {
        for (uint32_t slot = 0; slot < 4; ++slot)
          if ((c.color_used >> slot & 1u) && ours(c.color[slot])) p.rename_tail_dirty = true;
        if (c.depth_used && ours(c.depth)) p.rename_tail_dirty = true;
      } else if (c.kind == NdR4Kind::kResolve) {
        if (((c.flags & kNdR4ResolveClearColor) && ours(c.clear_color)) ||
            ((c.flags & kNdR4ResolveClearDepth) && ours(c.clear_depth)))
          p.rename_tail_dirty = true;
      } else if (c.kind == NdR4Kind::kHandoff && ours(c.handoff_destination)) {
        p.rename_tail_dirty = true;
      }
    }
  }
  // ---- census (X5).
  if (!census) {
    p.reason = kNdR4Ok;
    return p;
  }
  for (size_t i = p.r274 + 1; i < p.r812; ++i) {
    const NdR4Cmd& c = a.at(i);
    if (c.IsDraw() && c.Samples(p.t)) ++p.readers_t;
    if (i < p.ps31 && (c.Attaches(p.s12) || c.ResolveTouches(p.s12))) ++p.readers_s12;
  }
  for (size_t i = p.r20 != kNdR4None ? p.r20 + 1 : 0; i < p.r274; ++i) {
    const NdR4Cmd& c = a.at(i);
    if (i != p.ps41 && c.Attaches(p.s2)) ++p.readers_s2;
  }
  p.reason = kNdR4Ok;
  return p;
}

// Commit gates after the prepare walk ( "NdR4PlanCommit"). The GS side computes the facts;
// the order of the checks is the order of the refusal reasons.
struct NdR4CommitFacts {
  bool swap768 = false, swap274 = false, swap812 = false;
  bool ps31_point = false;     // min = mag = mip = point, no aniso, T one mip
  bool ps31_c208 = false;      // c208.zw == 1/W, 1/H bit for bit
  bool d4_planned = false;     // R3 D4 renames 807 this frame / debts (d) (e) open
};
inline uint32_t NdR4CommitGates(const NdR4Plan& plan, const NdR4CommitFacts& f) {
  if (plan.reason != kNdR4Ok) return plan.reason;
  if (!f.swap768 || !f.swap274 || !f.swap812) return kNdR4RSwaps;
  if (!f.ps31_point) return kNdR4RSampler;
  if (!f.ps31_c208) return kNdR4RC208;
  if (f.d4_planned) return kNdR4RD4;
  return kNdR4Ok;
}

// c208.zw of ps31 = (1/W, 1/H) bit for bit (the copy's uv = (|FragCoord - 0.5| + 0.51) * c208.zw:
// with W = 1440, H = 1488 the texel centre is hit; spec F8).
inline bool NdR4C208Exact(uint32_t z_bits, uint32_t w_bits, uint32_t width, uint32_t height) {
  if (!width || !height) return false;
  const float z = 1.0f / float(width), w = 1.0f / float(height);
  uint32_t zb = 0, wb = 0;
  std::memcpy(&zb, &z, sizeof(zb));
  std::memcpy(&wb, &w, sizeof(wb));
  return zb == z_bits && wb == w_bits;
}

// ---- 0x20: ps41 not recorded at all (not bit-exact) ---
// THE READERS OF ps41's OUTPUT. ps41 writes only RT2.a of C (528, spec F1); 274 swaps C into T; ps31 (P10)
// copies T's texel into S12 with all four channels (F8) - or, R4, the G-buffer wrote RT2 straight into S - so
// 812.a = C.a; P11 (ps27 / ps28) writes .r / .b only and reads no destination alpha (F9, the planner's P11
// predicate); the planner proves T is sampled in (274, 812) by ps31 only (kNdR4RTReader). 812 swaps S12's image
// into T. From there the image is read through T: by the draws sampling T after 812 (T is not resolved into
// again in the frame - the 4-cycle has exactly three resolves into T, 768 / 274 / 812) and, through the
// rotation, by the next frame's draws sampling T before its 768 (T still holds this frame's 812 there; 768 swaps
// it into S0 and P3 clears it in the window). The spec's census of T's readers (13.2, flow_a R=808): ps41 slot
// 1, ps31, H1, the composite - nothing else.
//   * H1, the deferred lights (kNdR4LightPs = quest/deferred/nd_light_families.h, host-test checked): RT2'
//     .rgb only (spec F6, taint of the stock modules: no light reads .a; the native transliterations
//     quest/deferred/shaders/nd_light.glsl read t2.x / .y / .z only).
//   * the composite 7756A65D296806FF / 5D2A71133DA823F7 (assets/shader_overrides/depth_of_field/
//     composite_7756a65d296806ff.hlsl :286-291, 5d2a :289): the GBufferTextureSampler2 fetch's .w feeds the
//     stipple-mask weights (r10 = c255 >= .w -> r8 -> the r3.xyz neighbour mix) and the DoF / edge blur
//     factor (r1.x; 5D2A r0.x). Mode 4 (split_postfx_applied 4, "questSplit == 4.0f: r3.xyz = questCentre")
//     replaces the mix by the centre texel and mode >= 3 zeroes the blur factor: in mode 4 no output lane
//     depends on .w (r0.w at the tone map is ToneMapParams.y / the adapted luminance, not .w). Mode 3 (the
//     default gta4_quest_composite_filter 1) would blend the G-buffer's own stipple byte (255 on ~6.6 % of
//     the pixels, spec F2 / R0 probes) that ps41 used to overwrite with 0 - hence 0x20 forces mode 4 on the
//     composites that sample T in the frames where the skip is live (nd_r4.inc NdR4CompositeKey).
//     Host-proved on the real overrides (quest/deferred/tests/nd_r4_composite_taint.py: DXC + spirv_taint with
//     the mode as a literal): in mode 4 / 12 GBufferTextureSampler2 .w reaches no sink; in mode 3 / 0 (controls)
//     it reaches out0.xyz.
//   Which readers the renderer watches when (nd_r4.inc, record time): from this frame's 812 to its end (the
//   readers above), and in the next frame up to its first resolve into T (the prefix: T still holds this 812).
//   NOT in (ps41, 812): T is I526 up to 274, then C - ps31 (P10) reads it there (kNdR4RTReader), which is 812's
//   producer, not a reader of 812.
// Anything else sampling T after 812 (another composite variant: 2EAE..., F6AE - no mode 4 -, an unknown
// pass), a resolve into T or a handoff from T after 812, or a reader of T before 768 that is not a light
// refuses 0x20 on the frame (counted with the first such command; R4 runs as before).
inline constexpr uint64_t kNdR4LightPs[] = {
    0x7B14CAC2A31D4199ull, 0x0326CCB91A35F9C9ull, 0xAEB7F20FE3E5BEA9ull,  // ps0 ps4 ps5
    0xE500863CDDB98A9Full, 0x23C88DA6F953E36Bull, 0x30F24B010E355EC8ull,  // ps6 ps9 ps14
    0xFF4B1BA4B364BCD3ull, 0x97AC30BA76D5515Full, 0x0A009DBC8BFE9EA9ull,  // ps1 ps2 ps3
};
inline bool NdR4IsLightPs(uint64_t ps) {
  for (const uint64_t h : kNdR4LightPs)
    if (h == ps) return true;
  return false;
}
inline bool NdR4IsMode4Composite(uint64_t ps) { return ps == kNdR4Composite0 || ps == kNdR4Composite1; }
inline constexpr uint32_t kNdR4NpMaxComposites = 4;
// The renderer's record-time watch of T's readers (nd_r4.inc NdR4State::np_watch).
inline constexpr uint8_t kNdR4NpWatchPrefix = 1;    // next frame, up to its first resolve into T / its 768
inline constexpr uint8_t kNdR4NpWatchAfter812 = 2;  // this frame, from its 812 to its end
enum NdR4NpReason : uint32_t {
  kNdR4NpOk = 0,
  kNdR4NpOff,        // bit 0x20 clear / not computed
  kNdR4NpPlan,       // the R4 plan / commit refused (no R4 frame)
  kNdR4NpReader,     // plan: a draw sampling T after 812 that is neither a light nor 7756 / 5D2A
  kNdR4NpTResolve,   // plan: a resolve into T after 812 (812's image moves on)
  kNdR4NpHandoff,    // plan: a handoff from T after 812
  kNdR4NpPrefix,     // plan: a draw sampling T before 768 (the previous 812) that is not a light
  kNdR4NpComposites, // plan: more than kNdR4NpMaxComposites composites sample T
  kNdR4NpFilter,     // record: gta4_quest_composite_filter >= 2 (the stock composite, no mode 4)
  kNdR4NpSplit,      // record: modern shaders on - the split postfx's apply_stipple_filter reads T.a (F6)
  kNdR4NpTemporal,   // record: a planned composite reader carries temporal_composite_mode (set by
                     // PrepareTemporalFrame before recording; split_postfx_applied is NOT known at ps41 -
                     // it is assigned when the composite itself is recorded - the split case is kNdR4NpSplit)
  kNdR4NpLatch,      // record: the frame is not live (latch: old path / D4 / forced / ...)
  kNdR4NpRecord,     // record: R4 refused at ps41 (the frame took today's path)
  kNdR4NpOracle,     // record: the frame's oracle item needs ps41 (o1)
  kNdR4NpNoPs41,     // record: a live frame that never reached ps41 (aborted / no ps41 drawn)
  kNdR4NpReasonCount
};
inline constexpr const char* kNdR4NpReasonNames[kNdR4NpReasonCount] = {
    "ok",     "off",    "plan",     "reader",   "t_resolve", "handoff", "prefix",
    "comps",  "filter", "split",    "temporal", "latch",     "record",  "oracle", "no_ps41"};
struct NdR4NpScan {
  uint32_t reason = kNdR4NpOff;
  uint32_t composites = 0;  // draws of 7756 / 5D2A sampling T after 812
  uint32_t lights = 0;      // light draws sampling T after 812
  uint32_t prefix_lights = 0;
  bool prefix_scanned = false;
  std::array<size_t, kNdR4NpMaxComposites> composite{};  // their indices (the first kNdR4NpMaxComposites)
  size_t first = kNdR4None;  // the refusing command
  uint64_t first_ps = 0;
};
// Pure: the plan must be ok (reason kNdR4Ok). prefix = scan [0, 768) too (the renderer runs it when the
// R4 scans already built those commands, else on a cadence: NdR4NpPrefixDue).
// The prefix scan is a ONE-FRAME-LATE HEURISTIC: the draws before 768 of THIS frame read the PREVIOUS frame's
// 812; the 812 this frame's skip changes is read by the NEXT frame's prefix. It assumes the prefix's readers of
// T repeat from frame to frame (they do in the dump frames: none but lights). The check is at record time:
// nd_r4.inc carries the watch into the next frame (kNdR4NpWatchPrefix) - a non-light draw sampling T there
// before its first resolve into T is counted comp_miss (prefix_miss), a 7756 / 5D2A one is forced to mode 4.
struct NdR4NoExtra {
  constexpr bool operator()(size_t, const NdR4Cmd&) const {return false;}
};
template <typename Access, typename Extra = NdR4NoExtra>
NdR4NpScan NdR4NoPs41Readers(const Access& a, const NdR4Plan& p, bool prefix, Extra extra = {}) {
  NdR4NpScan s;
  if (p.reason != kNdR4Ok || p.r812 == kNdR4None || p.r768 == kNdR4None || !p.t) {
    s.reason = kNdR4NpPlan;
    return s;
  }
  s.reason = kNdR4NpOk;
  const auto refuse = [&](uint32_t why, size_t i, uint64_t ps) {
    s.reason = why;
    s.first = i;
    s.first_ps = ps;
  };
  const size_t n = a.size();
  for (size_t i = p.r812 + 1; i < n && s.reason == kNdR4NpOk; ++i) {
    const NdR4Cmd& c = a.at(i);
    if (c.kind == NdR4Kind::kResolve) {
      if (c.destination == p.t) refuse(kNdR4NpTResolve, i, 0);
      continue;
    }
    if (c.kind == NdR4Kind::kHandoff) {
      if (c.handoff_source == p.t) refuse(kNdR4NpHandoff, i, 0);
      continue;
    }
    if (!c.IsDraw() || !c.Samples(p.t)) continue;
    // Only extra readers of this frame's T after 812. Prefix policy remains unchanged.
    if (NdR4IsLightPs(c.ps) || extra(i,c)) {
      ++s.lights;
    } else if (NdR4IsMode4Composite(c.ps)) {
      if (s.composites >= kNdR4NpMaxComposites) {
        refuse(kNdR4NpComposites, i, c.ps);
        break;
      }
      s.composite[s.composites++] = i;
    } else {
      refuse(kNdR4NpReader, i, c.ps);
    }
  }
  if (s.reason != kNdR4NpOk || !prefix) return s;
  s.prefix_scanned = true;
  for (size_t i = 0; i < p.r768; ++i) {
    const NdR4Cmd& c = a.at(i);
    if (!c.IsDraw() || !c.Samples(p.t)) continue;
    if (!NdR4IsLightPs(c.ps)) {
      refuse(kNdR4NpPrefix, i, c.ps);
      break;
    }
    ++s.prefix_lights;
  }
  return s;
}
// The prefix scan [0, 768) costs a build of every command before 768 unless the R4 scans built them
// already (memo_ready); otherwise it runs every kNdR4NpPrefixPeriod-th planned frame and its verdict holds
// until the next one (unknown = due).
inline constexpr uint64_t kNdR4NpPrefixPeriod = 16;
inline bool NdR4NpPrefixDue(bool memo_ready, bool known, uint64_t counter) {
  return memo_ready || !known || counter % kNdR4NpPrefixPeriod == 0;
}
// The record-time gate at ps41 (after R4 accepted the skip): the plan's scan, then the facts.
struct NdR4NpFacts {
  uint32_t composite_filter = 1;  // gta4_quest_composite_filter
  bool modern = false;            // modern shaders on this frame (split postfx possible)
  bool composites_plain = true;   // every planned composite reader: no temporal mode (the split postfx is
                                  // covered by `modern`: it needs modern shaders on)
  bool oracle_o1 = false;         // the frame's oracle item is o1
};
inline uint32_t NdR4NoPs41Gate(uint32_t scan_reason, bool prefix_bad, const NdR4NpFacts& f) {
  if (scan_reason != kNdR4NpOk) return scan_reason;
  if (prefix_bad) return kNdR4NpPrefix;
  // Mode 4 drops the stipple mask. Only the explicit NONE selection
  // permits that substitution. STIPPLE ONLY needs ps41 even with TAA.
  if (f.composite_filter != 0) return kNdR4NpFilter;
  if (f.modern) return kNdR4NpSplit;
  if (!f.composites_plain) return kNdR4NpTemporal;
  if (f.oracle_o1) return kNdR4NpOracle;
  return kNdR4NpOk;
}
// BuildSharedConstantKey on a skip-live frame: the composite mode of a draw sampling T. m19 = the
// branch applied (no temporal mode, 7756 / 5D2A / F6AE, composite_filter < 2) and set mode 3 / 4.
// Returns the mode to use (4 forced) or 0 = a miss (counted: the draw reads T but cannot be forced).
inline uint32_t NdR4ForcedCompositeMode(bool m19, uint64_t ps) {
  return m19 && NdR4IsMode4Composite(ps) ? 4u : 0u;
}
// The record-time watch of the readers of a nops41 frame's 812 (nd_r4.inc drives it; nd_r4_comp4_ = Active()).
//   frame start: carry = T's generation when the previous recorded frame was nops41 AND reached its 812 (812's
//     swap is what put C + the stipple .a into T), else 0 -> the prefix watch;
//   every resolve: the prefix ends at the first resolve into T or at the frame's planned 768 (T's image moves on);
//   the nops41 frame's 812: T holds the stipple .a from here to the frame's end (NOT from ps41: in (274, 812) T
//     holds C and ps31 copies it - 812's producer, not its reader; before 274 T holds I526).
struct NdR4NpWatch {
  uint8_t phase = 0;  // 0 off, kNdR4NpWatchPrefix, kNdR4NpWatchAfter812
  uint64_t t = 0;     // T's generation while on
  bool Active() const { return phase != 0; }
  void FrameStart(uint64_t carry) {
    phase = carry ? kNdR4NpWatchPrefix : 0;
    t = carry;
  }
  void AtResolve(uint64_t destination, bool r768) {
    if (phase == kNdR4NpWatchPrefix && ((destination && destination == t) || r768)) {
      phase = 0;
      t = 0;
    }
  }
  void At812(uint64_t frame_t) {
    phase = kNdR4NpWatchAfter812;
    t = frame_t;
  }
};
// A draw under the watch (NdR4CompositeKey): samples_t = it samples w.t at a used stage; m19 = the composite
// branch applies (no temporal mode, 7756 / 5D2A / F6AE, composite_filter < 2).
enum NdR4NpDraw : uint32_t {
  kNdR4NpDrawNone = 0,  // not watched / a light (RT2' .rgb only) / not sampling T in the prefix
  kNdR4NpDrawForce,     // 7756 / 5D2A sampling T: mode 4
  kNdR4NpDrawOther,     // 7756 / 5D2A after 812 not sampling T: mode kept (counted comp_other)
  kNdR4NpDrawMiss,      // a non-light draw sampling T that cannot be forced (counted comp_miss)
};
inline uint32_t NdR4NpClassify(const NdR4NpWatch& w, uint64_t ps, bool samples_t, bool m19) {
  if (!w.Active() || NdR4IsLightPs(ps)) return kNdR4NpDrawNone;
  if (!samples_t)
    return w.phase == kNdR4NpWatchAfter812 && NdR4IsMode4Composite(ps) ? kNdR4NpDrawOther : kNdR4NpDrawNone;
  return NdR4ForcedCompositeMode(m19, ps) ? kNdR4NpDrawForce : kNdR4NpDrawMiss;
}

// ---- oracle schedule (nd_r4.inc; R4.X fix) ----------------------------------------------------
// One item per oracle frame, rotating over the enabled and applicable ones (o1 o2 o3 o5 x6 x10).
// The eye and O3's sentinel are chosen PER ITEM: the k-th sample of an item (k counted when it
// begins, so a skipped right eye cannot starve the left one) reads eye k & 1 and O3 clears its
// scratch to 0xFFFFFFFF when (k >> 1) & 1. The R4.X build used the global sample count: with 2
// (dry: o2, x6) or 4 (live: o1, o2, o3, o5) rotating items every item kept one eye (o2 only L, x6 only R)
// and O3 one sentinel.
inline constexpr uint32_t kNdR4OracleItems = 7;
struct NdR4OracleSchedule {
  uint32_t next = 0;
  std::array<uint32_t, kNdR4OracleItems> begun{};
  // The next item of `can` (bit i = item i) after the previous pick; kNdR4OracleItems if none.
  uint32_t Pick(uint32_t can) {
    for (uint32_t k = 0; k < kNdR4OracleItems && can; ++k) {
      const uint32_t item = (next + k) % kNdR4OracleItems;
      if (can & (1u << item)) {
        next = item + 1;
        return item;
      }
    }
    return kNdR4OracleItems;
  }
  // A sample of `item` begins: its index k among the item's samples.
  uint32_t Begin(uint32_t item) { return item < kNdR4OracleItems ? begun[item]++ : 0u; }
};
inline uint32_t NdR4OracleEye(uint32_t k) { return k & 1u; }          // 0 L, 1 R
inline bool NdR4O3SentinelOnes(uint32_t k) { return (k & 2u) != 0; }  // else 0x00000000

// ---- R4 fold: the shape of P11 against P5 -----------------------------
// NdR4AtScopeBegin compares the target ps41' would be drawn into (P11: [c812] + d810) with the
// target ps41 was skipped in (P5: [-, -, c528] + d529). Cause: guest_samples. The G-buffer (c528 /
// d529) is a guest-2x MSAA view of a 1x host surface, the forward pair d810 (and with it c812,
// which shares P11's scope) is guest 1x (GS ResolveRenderingTarget: "GTA IV's deferred G-buffer is
// guest-multisampled, while its persistent forward color/depth pair is deliberately
// single-sampled"; flow_a I 528 / 529 / 810 /
// 812: all 1440x1488, s1, f37 / f130). The old predicate required guest_samples equal.
// In the draw path guest_samples reaches exactly one thing a draw renders with: the pipeline's
// sample mask, SelectNativePipelineSampleMask(fixed.sample_mask, guest, host) (GS
// GetOrCreatePipeline). Everything else that reads it is identity (the target build's attachment
// compatibility, the lookup memo hash, memo_target, the light-setup / superset borrowing of
// attachments - not on ps41''s path: its target IS P11's). The shared constant block takes the
// host sample count, logical extent and jitter (memcmp guard on top). So the fold is exact when
// the effective pipeline sample mask is the same under P5's and P11's (guest, host) pairs (ps41:
// sm=FFFF, host 1: guest 2 -> 0x3 -> all guest samples -> host 0x1; guest 1 -> 0x1), with every
// other field below unchanged. guest_ne counts the accepted frames whose guest counts differ.
// The relocated pipeline is built for P11's own target (NdR4Ps41Pipeline: GetOrCreatePipeline
// with P11's target, so its sample mask is computed from P11's pair - equal by this check).
struct NdR4ShapeSide {
  uint32_t width = 0, height = 0, logical_width = 0, logical_height = 0;
  uint32_t samples = 0, guest_samples = 0;  // host / guest sample counts (1, 2, 4)
  uint32_t colour_format = 0;  // P5: slot 2 (ps41's RT2); P11: slot 0 (c812)
  uint32_t depth_format = 0;
  bool reflection = false, presenter = false;
  bool temporal = false;       // temporal_shader | temporal_motion | temporal_reactive
  bool jitter = false;         // temporal_jitter (material bias in the shared block)
  // SelectNativePipelineSampleMask(ps41's fixed sample mask, guest_samples, samples).
  bool mask_ok = false;
  uint32_t host_mask = 0;
};
enum NdR4ShapeWhy : uint32_t {
  kNdR4ShOk = 0,
  kNdR4ShNoP5,        // no P5 snapshot
  kNdR4ShExtent,      // host width / height
  kNdR4ShLogical,     // logical width / height (viewport scaling, shared block)
  kNdR4ShSamples,     // host sample count
  kNdR4ShColour,      // P11 slot 0 format != P5 slot 2 format (epilogue / quantization)
  kNdR4ShDepth,       // depth format
  kNdR4ShFlags,       // reflection / presenter / temporal attachments (either side)
  kNdR4ShJitter,      // temporal_jitter differs
  kNdR4ShSampleMask,  // the effective pipeline sample mask differs / is unrepresentable
  kNdR4ShCount
};
inline constexpr const char* kNdR4ShapeNames[kNdR4ShCount] = {
    "ok", "no_p5", "extent", "logical", "samples", "colour_fmt", "depth_fmt", "flags", "jitter",
    "sample_mask"};
struct NdR4ShapeVerdict {
  uint32_t why = kNdR4ShOk;
  bool guest_ne = false;  // accepted with different guest sample counts (P5 2x, P11 1x)
};
inline NdR4ShapeVerdict NdR4FoldShape(bool have_p5, const NdR4ShapeSide& p5, const NdR4ShapeSide& p11) {
  NdR4ShapeVerdict v;
  const auto no = [&v](uint32_t why) {
    v.why = why;
    return v;
  };
  if (!have_p5) return no(kNdR4ShNoP5);
  if (p11.width != p5.width || p11.height != p5.height) return no(kNdR4ShExtent);
  if (p11.logical_width != p5.logical_width || p11.logical_height != p5.logical_height)
    return no(kNdR4ShLogical);
  if (p11.samples != p5.samples) return no(kNdR4ShSamples);
  if (!p5.colour_format || p11.colour_format != p5.colour_format) return no(kNdR4ShColour);
  if (p11.depth_format != p5.depth_format) return no(kNdR4ShDepth);
  if (p5.reflection || p5.presenter || p5.temporal || p11.reflection || p11.presenter || p11.temporal)
    return no(kNdR4ShFlags);
  if (p11.jitter != p5.jitter) return no(kNdR4ShJitter);
  if (!p5.mask_ok || !p11.mask_ok || p11.host_mask != p5.host_mask) return no(kNdR4ShSampleMask);
  v.guest_ne = p11.guest_samples != p5.guest_samples;
  return v;
}

// ---- the deferred P7 clear -------------------------------------------------------------------
enum NdR4P7Action : uint32_t {
  kNdR4P7Nothing = 0,  // nothing open / the deferred treatment was a dead skip: nothing to record
  kNdR4P7Record,       // record the clear now (same treatment as at the deferral)
  kNdR4P7Lost,         // the stereo treatment changed: the clear cannot be placed exactly
};
enum NdR4P7Point : uint32_t {
  kNdR4P7AtP12 = 0,    // the start of resolve 812 (planned)
  kNdR4P7AtEnd,        // the frame end, outside scopes (P12 not reached: "late")
  kNdR4P7AtStart,      // the next frame's start (the frame was aborted: "carried")
  kNdR4P7AtDefer,      // a second deferral while one is open (never stacks)
  kNdR4P7PointCount
};
inline constexpr const char* kNdR4P7PointNames[kNdR4P7PointCount] = {"p12", "late", "carried", "restack"};

struct NdR4P7Ledger {
  bool open = false;
  bool dead = false;           // the treatment at the deferral was a dead skip
  bool carried = false;        // open across a frame boundary (aborted frame)
  uint32_t frame = 0;
  std::array<uint64_t, kNdR4P7PointCount> paid{};
  uint64_t deferred = 0, dead_skips = 0, lost = 0;

  // A new deferral. Returns the action for the clear still open (paid first: never stacks).
  uint32_t Defer(uint32_t f, bool dead_skip, bool same_now, bool dead_now) {
    uint32_t prior = kNdR4P7Nothing;
    if (open) prior = PayAt(kNdR4P7AtDefer, same_now, dead_now);
    open = true;
    dead = dead_skip;
    carried = false;
    frame = f;
    ++deferred;
    return prior;
  }
  // The caller is at `point` (outside any scope); same_now: the stereo treatment of the clear's
  // rendering info now equals the deferred one (SameScopeTreatment); dead_now: it is a dead skip
  // now. Closes the entry.
  uint32_t PayAt(uint32_t point, bool same_now, bool dead_now) {
    if (!open) return kNdR4P7Nothing;
    open = false;
    carried = false;
    if (dead) {
      ++dead_skips;
      return kNdR4P7Nothing;
    }
    if (!same_now || dead_now) {
      ++lost;
      return kNdR4P7Lost;
    }
    if (point < kNdR4P7PointCount) ++paid[point];
    return kNdR4P7Record;
  }
  // Frame exit (scope exit of the record): an entry still open was not paid by the frame end.
  void Carry() {
    if (open) carried = true;
  }
};
