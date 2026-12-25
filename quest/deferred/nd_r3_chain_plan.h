// The pure planner of the chain items D2 (805 -> views of G), D3 (handoff -> first draw of P11)
// and D4 (807 -> RT0). Part of quest/deferred. Standalone (std only): included by
// nd_r3_chain.inc inside rex::graphics::gta4_native and by the host test
// tests/nd_r3_plan_tests.cpp.
//
// The scans run over an ACCESSOR (no copy of the frame), a type with
//   size_t size() const;
//   NdR3PlanCmd at(size_t i) const;      // the abstract view of command i
// graphics_system.cpp's accessor reads NativeCommand (nd_r3_chain.inc), the test a vector.
//
// Guest memory identity (as PlanResolveSwap's dead-surface scan, graphics_system.cpp): two
// surface descriptors are the same memory when their handles are equal or their EDRAM addresses
// are (non-zero). Textures are identified by their resource generation.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

struct NdR3PlanKey {
  uint32_t handle = 0, address = 0;
  // r3d: the guest placement of the descriptor (GS surface_view.h DecodeGuestSurfaceView /
  // GetGuestPlacementKey): `base` = SurfaceDescriptor.base (pitch bits 0-13, sample type bits
  // 16-17), the guest width / height. `placement` = these were filled (NdR3ChainAccess::Key);
  // keys built from handle / address only (older tests) keep the address rule in SamePlacement.
  uint32_t base = 0, width = 0, height = 0;
  bool placement = false;
  bool Valid() const { return handle != 0; }
  // Guest-memory aliasing (EDRAM address word): same handle or same non-zero address word. NOT a
  // host identity: the address word is RB_COLOR_INFO / RB_DEPTH_INFO (EDRAM base + format), and
  // every surface at EDRAM base 0 with the same format bits shares it (r3d: G, d810, the shadow
  // map, RT0 - resolve 20's source descriptor - are all 0x00010000).
  bool Same(const NdR3PlanKey& other) const {
    return handle && other.handle &&
           (other.handle == handle || (address && other.address == address));
  }
  // r3d host identity of the surface IMAGE a draw / clear attachment or a handoff writes:
  // GetOrCreateSurfaceImage buckets images by handle (SurfaceDescriptorsEqual starts with the
  // handle), so a different handle is never the same image. A same-handle key of another shape is
  // a different image too - treating it as the same is conservative.
  bool SameHandle(const NdR3PlanKey& other) const { return handle && other.handle == handle; }
  // Same guest placement (GuestPlacementKey without its depth flag): FindPlacementOwner of both
  // descriptors names the same owner. An undecodable placement has no owner (never an alias).
  bool SamePlacement(const NdR3PlanKey& other) const {
    if (!handle || !other.handle) return false;
    if (!placement || !other.placement) return address && other.address == address;
    uint32_t a[4], b[4];
    return PlacementKey(a) && other.PlacementKey(b) && a[0] == b[0] && a[1] == b[1] &&
           a[2] == b[2] && a[3] == b[3];
  }
  // The image a resolve reads (its content source) or a resolve clear writes: the placement
  // owner of the descriptor if any (FindPlacementOwner), else the descriptor's own image
  // (RecordResolveClears clear_surface; the resolve's content source). It may be `g`'s image only
  // when the handle or the placement is g's (g's image always holds g's own placement).
  bool MayBeImageOf(const NdR3PlanKey& g) const { return SameHandle(g) || SamePlacement(g); }
  // {base tiles, sample pitch, sample width, sample height}; false: undecodable (no owner).
  bool PlacementKey(uint32_t out[4]) const {
    const uint32_t samples = (base >> 16) & 3u;
    if (!handle || !width || !height || samples > 2u) return false;
    const uint32_t sx = samples >= 2u ? 2u : 1u, sy = samples >= 1u ? 2u : 1u;
    out[0] = address & 0x7FFu;
    out[1] = (base & 0x3FFFu) * sx;
    out[2] = width * sx;
    out[3] = height * sy;
    return out[1] != 0;
  }
};

enum class NdR3PlanKind : uint8_t { kOther, kDraw, kClear, kResolve, kHandoff };

inline constexpr uint32_t kNdR3PlanMaxSampled = 32;
inline constexpr uint32_t kNdR3ResolveClearColor = 1u << 8;  // ResolveCommand.flags
inline constexpr uint32_t kNdR3ResolveClearDepth = 1u << 9;

struct NdR3PlanCmd {
  NdR3PlanKind kind = NdR3PlanKind::kOther;
  // kDraw / kClear: attachments (depth-stencil, colours) by guest memory, as BOUND by the guest.
  NdR3PlanKey depth;
  std::array<NdR3PlanKey, 4> color{};
  // r3c: which bound attachments the recorder really ATTACHES (ResolveRenderingTarget attaches
  // exactly GetRenderingTargetUsage's depth_stencil_aspects / color_attachment_mask): a draw with
  // d810 bound but depth and stencil off (ps32, ps31 after the handoff) has no depth attachment.
  // Defaults: everything bound is attached (the conservative view of older tests).
  bool depth_used = true;
  uint8_t color_used = 0xF;
  // r3d (D3 horizon): the draw / clear may write its depth-stencil attachment (depth writes with
  // the test on, or stencil writes on a face it uses). Default false (older tests).
  bool ds_write = false;
  // kDraw: resource generations of the used texture stages.
  std::array<uint64_t, kNdR3PlanMaxSampled> sampled{};
  uint32_t sampled_count = 0;
  // kResolve: source surface, flags ((flags & 7) == 4: depth), destination texture generation,
  // and the surfaces its clears write (RecordResolveClears): a depth clear (flags bit 9) writes
  // the command's bound depth-stencil (pipeline_state->depth_stencil), NOT the resolve source; a
  // colour clear (bit 8) writes render_targets[flags & 7] (the source for indices >= 4).
  NdR3PlanKey source;
  uint32_t resolve_flags = 0;
  uint64_t destination = 0;
  NdR3PlanKey clear_depth, clear_color;
  // kHandoff: destination surface, source texture generation, kRebuildSceneCoverage.
  NdR3PlanKey handoff_destination;
  uint64_t handoff_source = 0;
  bool rebuild = false;

  bool Samples(uint64_t generation) const {
    if (!generation) return false;
    for (uint32_t i = 0; i < sampled_count && i < kNdR3PlanMaxSampled; ++i)
      if (sampled[i] == generation) return true;
    return kind == NdR3PlanKind::kHandoff && handoff_source == generation;
  }
  bool AttachesColor(const NdR3PlanKey& key) const {
    if (kind != NdR3PlanKind::kDraw && kind != NdR3PlanKind::kClear) return false;
    for (const NdR3PlanKey& c : color)
      if (c.Same(key)) return true;
    return false;
  }
  bool AttachesDepth(const NdR3PlanKey& key) const {
    return (kind == NdR3PlanKind::kDraw || kind == NdR3PlanKind::kClear) && depth.Same(key);
  }
  // The recorder's view (r3c): bound AND used (attached to the scope).
  bool AttachesDepthUsed(const NdR3PlanKey& key) const { return depth_used && AttachesDepth(key); }
  bool AttachesColorUsed(const NdR3PlanKey& key) const {
    if (kind != NdR3PlanKind::kDraw && kind != NdR3PlanKind::kClear) return false;
    for (uint32_t i = 0; i < 4; ++i)
      if (((color_used >> i) & 1u) && color[i].Same(key)) return true;
    return false;
  }
  // A resolve whose depth / colour clear writes `key`.
  bool ResolveClearsDepth(const NdR3PlanKey& key) const {
    return kind == NdR3PlanKind::kResolve && (resolve_flags & kNdR3ResolveClearDepth) &&
           clear_depth.Same(key);
  }
  bool ResolveClearsColor(const NdR3PlanKey& key) const {
    return kind == NdR3PlanKind::kResolve && (resolve_flags & kNdR3ResolveClearColor) &&
           clear_color.Same(key);
  }
};

// ---------------------------------------------------------------- renames (D2, D4) ----------
// A rename serves the sampled slot of texture `generation` (805 / 807) from the resolve's source
// image (G / RT0) instead of a copy, from the resolve `start` on. It ends at the first later
// command that writes the source image (copy-on-write point: the skipped copy is recorded right
// before it) or overwrites the texture (another resolve into it). SIZE_MAX: the frame end.
// "Attaching" is the recorder's rule (r3c: bound and used, AttachesDepthUsed / AttachesColorUsed:
// an unattached binding is never written).
//   depth = true:  writers of a depth source = a draw / clear attaching it as depth-stencil, a
//                  resolve whose depth clear writes it (the resolve's BOUND depth-stencil, not its
//                  source: RecordResolveClears), a depth handoff into it; and, once a write of it
//                  was dropped (D1's open debt (a)), a resolve READING it: D1 pays (a) there
//                  (NdR3DebtTouch: an explicit clear of the source) - kind 6.
//                  r3d: `source` is G's OWN descriptor (the depth-stencil the G-buffer / ps41
//                  attach, whose image the rename shows), NOT resolve 20's source descriptor (the
//                  title passes RT0's surface, 402266C0, with depth flags; the recorder reads G
//                  through the placement owner). Identity is the recorder's: attachments and
//                  handoffs write the image of their own handle (SameHandle); a resolve clear
//                  writes / a resolve reads the placement owner of its descriptor, else its own
//                  image (MayBeImageOf). The guest address word (Same) aliases unrelated surfaces.
//   depth = false: writers of a colour source = a draw / clear attaching it as a colour, a
//                  resolve whose colour clear writes it (resolve-swap rotations of a colour source
//                  are checked by the caller during the walk: they are planned there).
// `dropped(i)` = true: command i's write is not recorded by another item (D1's list).
struct NdR3RenameScan {
  size_t end = SIZE_MAX;       // first writer / re-resolve after start (SIZE_MAX: none)
  uint32_t end_kind = 0;       // 0 none, 1 draw, 2 clear, 3 resolve clear, 4 handoff, 5 re-resolve,
                               // 6 resolve reading the source after a dropped write (D1 pays (a))
  uint32_t readers = 0;        // commands in (start, end) sampling the texture
  uint32_t readers_after = 0;  // commands after end sampling the texture (served by the copy)
  // The window passed a write of the source that `dropped` named (D1's P4 / ps41). The record side
  // then owns those writes for D2 (nd_r3_plan.inc: P4 deferred as debt
  // (a) and ps41 kept "transparent" whatever D1 / R4 decide at record) - only under R4 0x10.
  bool through_dropped = false;
};
template <typename Access, typename Dropped>
NdR3RenameScan NdR3ScanRename(const Access& a, size_t start, uint64_t generation,
                              const NdR3PlanKey& source, bool depth, const Dropped& dropped) {
  NdR3RenameScan out;
  bool dropped_seen = false;  // a write of the source was dropped (D1: debt (a) open from there)
  for (size_t i = start + 1; i < a.size(); ++i) {
    // Draws that cannot end the alias window need only a read edge.
    // Keep every possible writer on the original path (including dropped()).
    if constexpr (requires { a.draw_read(i, generation, &source, depth); }) {
      const int read = a.draw_read(i, generation, out.end == SIZE_MAX ? &source : nullptr, depth);
      if (read >= 0) {
        if (read) ++(out.end == SIZE_MAX ? out.readers : out.readers_after);
        continue;
      }
    }
    const NdR3PlanCmd c = a.at(i);
    if (out.end != SIZE_MAX) {
      if (c.Samples(generation)) ++out.readers_after;
      continue;
    }
    uint32_t kind = 0;
    if (c.kind == NdR3PlanKind::kResolve && c.destination == generation) {
      kind = 5;
    } else if (depth) {
      // r3d: HOST identity of G's image (`source` = G's own descriptor, see above), not the
      // guest address word: that would end every window at P8 (kind 4), because d810's
      // RB_DEPTH_INFO equals G's (EDRAM base 0, D24FS8) although the handoff writes d810's image.
      const bool attach = c.kind == NdR3PlanKind::kDraw || c.kind == NdR3PlanKind::kClear;
      if (attach && c.depth_used && c.depth.SameHandle(source))
        kind = c.kind == NdR3PlanKind::kDraw ? 1u : 2u;
      else if (c.kind == NdR3PlanKind::kResolve && (c.resolve_flags & kNdR3ResolveClearDepth) &&
               c.clear_depth.MayBeImageOf(source))
        kind = 3;
      else if (c.kind == NdR3PlanKind::kHandoff && c.handoff_destination.SameHandle(source))
        kind = 4;
      else if (dropped_seen && c.kind == NdR3PlanKind::kResolve && c.source.MayBeImageOf(source))
        kind = 6;
    } else {
      if (c.AttachesColorUsed(source)) kind = c.kind == NdR3PlanKind::kDraw ? 1u : 2u;
      else if (c.ResolveClearsColor(source))
        kind = 3;
    }
    if (kind && kind != 5 && kind != 6 && dropped(i)) {
      dropped_seen = true;
      out.through_dropped = true;
      kind = 0;
    }
    if (kind) {
      out.end = i;
      out.end_kind = kind;
      if (c.Samples(generation)) ++out.readers_after;  // the writer itself reads the copy
      continue;
    }
    if (c.Samples(generation)) ++out.readers;
  }
  return out;
}

// Frame start with debt (b) / (d) open ("texture `generation` = copy of a source image"): must it
// be paid before the frame's first command? The frame's first resolve into the texture rewrites
// it (the old path's own copy / conversion, or the frame's own rename, which re-opens the debt)
// and so SUPERSEDES the debt, when no command reads the texture before it: then nobody observes
// the texture's stale content, and writes of the source before it do not matter (the debt is
// closed there, its source content is no longer needed). A reader before it, or no resolve into
// the texture in the frame (the source is about to be overwritten with nothing superseding the
// debt): pay now.
template <typename Access>
bool NdR3DebtNeedsPayAtStart(const Access& a, uint64_t generation) {
  for (size_t i = 0; i < a.size(); ++i) {
    if constexpr (requires { a.draw_read(i, generation, nullptr, false); }) {
      const int read = a.draw_read(i, generation, nullptr, false);
      if (read > 0) return true;
      if (!read) continue;
    }
    const NdR3PlanCmd c = a.at(i);
    if (c.Samples(generation)) return true;
    if (c.kind == NdR3PlanKind::kResolve && c.destination == generation) return false;
  }
  return true;
}

// ------------------------------------------------------------------------------ D3 ---------
// The handoff `h` (kRebuildSceneCoverage, d810 <- 805) folds into the first scope that attaches
// d810 after it (P11) when nothing in between touches d810 or changes what the handoff samples:
//   * every command in (h, p11) is kOther, or a draw / clear attaching neither d810 nor G as
//     depth, or a resolve that neither reads d810, nor clears d810 (its bound depth-stencil),
//     nor writes the sampled texture, nor clears G;
//   * p11 is a draw (not a clear: its own load ops would be CLEAR already).
// "Attaching" is the recorder's rule (r3c, AttachesDepthUsed): d810 BOUND with depth and stencil
// off (ps32 on c811, ps31 on c812 right after the handoff: full-screen passes that keep the
// primary depth surface bound) is not attached - their scopes have no depth-stencil, and picking
// them as P11 made every fold fail at the scope begin (d3 fallback 1.00, applied 0).
// `check` = the first command after P11's run of d810 draws (other commands inside the run are
// kOther): P11's scope has ended there (r3d: diagnostics only, see `horizon`).
//
// r3d: the record side
// folded only into the scope begun by the planned P11 POINTER and flushed today's P8 at `check`. A planned P11 the
// recorder never begins a scope for (dropped before the scope begin: target rejected, culled, merged, ... - invisible
// in the flow dump) ends its run before the real opener (ps27): the late P8 is flushed at `check`, ps27's scope then
// begins with nothing pending and LOADs d810
// (NdR3D3AtScopeBegin `if (!h.pending) return false`). The fold now happens in the FIRST scope
// that attaches the handoff's destination as depth, whichever command begins it, before
// `horizon`:
// `horizon` = the first command after P11 at which a still-pending handoff must be recorded as
// today (late P8): another handoff; a resolve reading d810, clearing d810 (its bound
// depth-stencil), writing the handoff's source texture or clearing G; a clear attaching d810
// (its own load ops); a draw / clear attaching G. Attachments by HOST identity (the handle: G,
// d810 and the shadow map share the EDRAM address word 0x00010000), resolves by the conservative
// address rule united with the placement identity (may_be). Exactness of a fold at any first
// d810 scope S before the horizon: d810 is written only by scopes attaching it (S is the first
// recorded one; d810 draws before S were not recorded: no write), by resolve clears / handoffs (horizon) - a depth surface is never
// materialized; the handoff's inputs (its source texture, G under D2) are written only by
// resolves (horizon) or scopes attaching G (horizon; the recorder also flushes before a scope
// attaching the G image the handoff sampled, NdR3D3AtScopeBegin). So S's CLEAR + handoff draw
// writes what today's P8 wrote and S's draws see the same d810; SameScopeTreatment / FSR status
// are re-checked at S. SIZE_MAX: the frame end (the frame-end flush).
// `ds_writer` = the first d810 draw from P11 on that may write depth-stencil (the D3
// micro-oracle compares d810 before it: d810 after the fold = after today's P8 only until then).
struct NdR3HandoffPlan {
  size_t p11 = SIZE_MAX, check = SIZE_MAX;
  size_t horizon = SIZE_MAX, ds_writer = SIZE_MAX;  // r3d
  uint32_t reason = 0;  // 0 ok; 1 none found; 2 clear; 3 handoff; 4 d810 resolved; 5 source
                        // written; 6 G attached; 7 not rebuild; 8 d810 cleared by a resolve
};
// r3d: an ATTACHMENT is the image of its own handle (GetOrCreateSurfaceImage buckets images by
// handle; the recorder's hook tests the image): the guest address word (Same) is shared by every
// depth surface at EDRAM base 0 with d810's format bits (G, the shadow map, the 128x128 depth
// copy: 0x00010000), so with Same a draw attaching ANOTHER depth image could be taken as P11 / as
// a run member. Resolves keep the conservative address rule plus the placement (NdR3HandoffMayBe:
// their content source is the placement owner, which may alias): a false alias only refuses /
// shortens the window.
inline bool NdR3HandoffAttaches(const NdR3PlanCmd& c, const NdR3PlanKey& k) {
  return (c.kind == NdR3PlanKind::kDraw || c.kind == NdR3PlanKind::kClear) && c.depth_used &&
         k.handle && c.depth.handle == k.handle;
}
// r3d: a resolve reads / its depth clear writes the placement OWNER of its descriptor
// (FindPlacementOwner), so "may be d810 / G" is the union of the address rule and the recorder's
// identity (MayBeImageOf: same handle or same placement - the placement ignores the format bits of
// the address word, Same does not). A superset: a false alias only refuses / shortens the window.
inline bool NdR3HandoffMayBe(const NdR3PlanKey& x, const NdR3PlanKey& k) {
  return x.Same(k) || x.MayBeImageOf(k);
}
inline bool NdR3HandoffClearsDepth(const NdR3PlanCmd& c, const NdR3PlanKey& k) {
  return c.kind == NdR3PlanKind::kResolve && (c.resolve_flags & kNdR3ResolveClearDepth) &&
         NdR3HandoffMayBe(c.clear_depth, k);
}
// the horizon rule for ONE command (`horizon` below = the first command after P11 for which this
// holds). Shared with the record side (NdR3ChainDue): a horizon command the record loop never
// reaches (culled / lazily skipped / shadow-window skip before NdR3ChainDue) must not let a pending
// handoff run past the NEXT one - every command satisfying the rule is a flush point. (Before P11
// the planner refuses at any such command, so on a planned frame none lies in (H, P11).)
struct NdR3HandoffStopKeys {
  NdR3PlanKey d810, g;  // g: G's own descriptor under D2 (invalid without D2)
  uint64_t source = 0;  // the handoff's source texture generation
};
inline bool NdR3HandoffStop(const NdR3PlanCmd& n, const NdR3HandoffStopKeys& k) {
  switch (n.kind) {
    case NdR3PlanKind::kHandoff:
      return true;
    case NdR3PlanKind::kResolve:
      return NdR3HandoffMayBe(n.source, k.d810) || NdR3HandoffClearsDepth(n, k.d810) ||
             n.destination == k.source || (k.g.Valid() && NdR3HandoffClearsDepth(n, k.g));
    case NdR3PlanKind::kDraw:
    case NdR3PlanKind::kClear:
      if (NdR3HandoffAttaches(n, k.d810)) return n.kind == NdR3PlanKind::kClear;
      return k.g.Valid() && NdR3HandoffAttaches(n, k.g);
    default:
      return false;
  }
}
inline constexpr const char* kNdR3HandoffReasons[] = {"ok",    "none",   "clear", "handoff",
                                                      "d810r", "source", "g",     "policy",
                                                      "d810c"};
template <typename Access>
NdR3HandoffPlan NdR3PlanHandoff(const Access& a, size_t h, const NdR3PlanKey& g_key) {
  NdR3HandoffPlan out;
  const NdR3PlanCmd handoff = a.at(h);
  if (handoff.kind != NdR3PlanKind::kHandoff || !handoff.rebuild) {
    out.reason = 7;
    return out;
  }
  const NdR3PlanKey& d810 = handoff.handoff_destination;
  const auto attaches = NdR3HandoffAttaches;
  const auto may_be = NdR3HandoffMayBe;
  const auto clears_depth = NdR3HandoffClearsDepth;
  NdR3HandoffStopKeys keys;
  keys.d810 = d810;
  keys.g = g_key;
  keys.source = handoff.handoff_source;
  for (size_t i = h + 1; i < a.size(); ++i) {
    const NdR3PlanCmd c = a.at(i);
    if (c.kind == NdR3PlanKind::kOther) continue;
    if (c.kind == NdR3PlanKind::kHandoff) { out.reason = 3; return out; }
    if (c.kind == NdR3PlanKind::kResolve) {
      if (may_be(c.source, d810)) { out.reason = 4; return out; }
      if (clears_depth(c, d810)) { out.reason = 8; return out; }
      if (c.destination == handoff.handoff_source) { out.reason = 5; return out; }
      if (g_key.Valid() && clears_depth(c, g_key)) {
        out.reason = 5;
        return out;
      }
      continue;
    }
    if (attaches(c, d810)) {
      if (c.kind == NdR3PlanKind::kClear) { out.reason = 2; return out; }
      out.p11 = i;
      size_t j = i + 1;
      while (j < a.size()) {
        const NdR3PlanCmd n = a.at(j);
        if (n.kind == NdR3PlanKind::kOther || (n.kind == NdR3PlanKind::kDraw && attaches(n, d810)))
          ++j;
        else
          break;
      }
      out.check = j < a.size() ? j : SIZE_MAX;
      // r3d: the horizon (see above) and the first d810 draw that may write depth-stencil.
      for (size_t k = i; k < a.size(); ++k) {
        const NdR3PlanCmd n = a.at(k);
        if (k > i && NdR3HandoffStop(n, keys)) {
          out.horizon = k;
          break;
        }
        if (n.kind == NdR3PlanKind::kDraw && attaches(n, d810) && out.ds_writer == SIZE_MAX &&
            n.ds_write)
          out.ds_writer = k;
      }
      return out;
    }
    if (g_key.Valid() && attaches(c, g_key)) { out.reason = 6; return out; }
  }
  out.reason = 1;
  return out;
}

// ------------------------------------------------------------------------- D2 (r3c) --------
// D2 renames resolve 20 (the G-buffer depth d529 -> 805), not "the first depth kCopy of the
// frame": that was the sun shadow map resolve (402157E0 -> D91338E0, 1280x1280, mono, dropped at
// record on most frames by the adaptive shadow update) - D2 then renamed the wrong texture
// (oracle px=1638400, right eye never sampled, copy-on-write every applied frame). The candidate
// is a depth resolve (flags & 7 == 4) of G = the depth-stencil D1 plans ps41 on.
// r3d: "of G" by the recorder's identity (MayBeImageOf: same handle, or same placement - resolve
// 20's source is RT0's descriptor, G's image is its placement owner), not by the address word:
// the shadow map (1280x1280) and the 128x128 depth copy are both at EDRAM base 0 like G.
inline bool NdR3D2Candidate(const NdR3PlanCmd& c, const NdR3PlanKey& g_key) {
  return c.kind == NdR3PlanKind::kResolve && (c.resolve_flags & 7u) == 4u && g_key.Valid() &&
         c.source.MayBeImageOf(g_key);
}
template <typename Access>
size_t NdR3FindD2Resolve(const Access& a, const NdR3PlanKey& g_key) {
  for (size_t i = 0; i < a.size(); ++i)
    if (NdR3D2Candidate(a.at(i), g_key)) return i;
  return SIZE_MAX;
}

// ------------------------------------------------- D4 candidate ---
// m26 r3d: D4 planned 1.00, applied 0, broken 1.00 ("the resolve took another path"), plan r=374 / 935 while
// D2's resolve 20 sat at x=2230 / 2924 and resolve 16 is x+1. The planner took the FIRST colour resolve of the
// frame with an RGBA8 destination, exponent 0, 1:1 shape - a water-texture COPY (flow 530 / 535 / 693 / 698:
// `C copy 327 328`, ...) runs before the G-buffer. A same-format, single-sample resolve without guest MSAA and
// with its content in its own surface image is a vkCmdCopyImage in RecordResolve (operation kCopy), never the
// kConvert branch where NdR3D4AtResolve hooks: the rename began (readers prepared against the copy's SOURCE
// view - the next copy 328 -> 327 rewrites it: not even exact) and the hook never saw the resolve.
// The candidate is now what the recorder will CONVERT, mirroring GS RecordResolve's operation choice for an
// exponent-0, same-format, 1:1 colour resolve: programmable (kConvert) iff the content is another image than
// the resolve's own surface (placement owner), or that image is host-multisampled, or the requested guest view
// is multisampled (resolve 16: `gs=1/1`, flow 1080). Also an eye image with a right-eye twin (the readers'
// right-eye replay samples the twin of I0's view; the oracle compares both eyes; the mono 320x180 conversion
// of flow 528 is not D4's). Non-candidates are not refusals (counted c_copy / c_mono). Not modelled: GS's other
// kConvert triggers `scale_conversion` / `high_precision_conversion_requested` - the error goes toward
// kNdR3D4NotConvert only (a missed D4, never a rename of a copied resolve). The plan considers only the first
// candidate of a frame (nd_r3_chain.inc d4_seen: a refused one does not pass D4 to a later conversion).
struct NdR3D4Resolve {
  bool shape = false;          // colour, RGBA8 texture (not reflection, has a source), exponent 0, no params
  bool content_other = false;  // the content image is a placement owner's, not the resolve's own surface
  bool content_msaa = false;   // the content image has host samples
  bool guest_msaa = false;     // the requested guest view is multisampled
  bool right_eye = false;      // the content image has a right-eye twin
};
enum : uint32_t { kNdR3D4Cand = 0, kNdR3D4NotShape, kNdR3D4NotConvert, kNdR3D4NotEye };
inline uint32_t NdR3D4Classify(const NdR3D4Resolve& r) {
  if (!r.shape) return kNdR3D4NotShape;
  if (!r.content_other && !r.content_msaa && !r.guest_msaa) return kNdR3D4NotConvert;
  if (!r.right_eye) return kNdR3D4NotEye;
  return kNdR3D4Cand;
}
// The first candidate of a frame's resolves (SIZE_MAX: none).
inline size_t NdR3D4Pick(const NdR3D4Resolve* v, size_t n, bool r3d_rule = false) {
  for (size_t i = 0; i < n; ++i)
    if (r3d_rule ? v[i].shape : NdR3D4Classify(v[i]) == kNdR3D4Cand) return i;
  return SIZE_MAX;
}

// D4 micro-oracle: the verdict of a compare of I0 against 807 inside the conversion's areas, and the Chebyshev
// distance of a texel outside an eye area [x0, x1) x [y0, y1) from it (0 inside). The oracle logs the
// differences within distance 1 / 4 (ring1 / ring4): texels a reader at the window's edge can tap (a +-1
// neighbour at VRS 0, a coarse 2x2 / 4x4 fragment's sample at VRS 4) - the R4 objection that the inside-only
// compare cannot see.
inline const char* NdR3D4Verdict(uint64_t win_diff, bool neg) {
  return neg ? (win_diff ? "CONTROL_OK" : "CONTROL_MISSED") : (win_diff ? "DIFF" : "EXACT");
}
inline uint32_t NdR3RingDistance(int32_t x, int32_t y, int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
  const int64_t dx = x < x0 ? int64_t(x0) - x : x >= x1 ? int64_t(x) - x1 + 1 : 0;
  const int64_t dy = y < y0 ? int64_t(y0) - y : y >= y1 ? int64_t(y) - y1 + 1 : 0;
  const int64_t d = dx > dy ? dx : dy;
  return d > 0xFFFFFFFF ? 0xFFFFFFFFu : uint32_t(d);
}

// ------------------------------------------------------------------- D4 + debt (e) (r3c) ---
// I0 = RT0's image at R (resolve 16) moves with the planned resolve swaps (ExecuteResolveSwap
// exchanges a surface's and a texture's images): P3 (resolve 768) swaps RT0 <-> T402267A0 (ps41
// reads I0 through T402267A0), P7 (resolve 274) swaps RT2 <-> T402267A0 and its colour clear writes
// RT2 = I0 - the first write of I0 after R. The window of the 807 -> I0 rename follows the HOLDER
// of I0 (surface or texture, opaque identities + guest keys) instead of RT0's surface (that ended
// it at P3's swap; the VkImage guard of the old "outside" rule never held because the images rotate
// every frame). With debt (e) allowed (`e_ok`) P7's clear of I0 is deferred (the readers of 807
// after P7 still see I0) and settled next frame (P-2's LOAD of I0 becomes CLEAR V, or a payment =
// P7's clear scope replayed). Window ends (copy-on-write point, debt (d) and an open (e) paid
// before the command):
//   1 / 2  a draw / clear ATTACHING (recorder's rule) the holder surface's memory as colour;
//   3      a resolve whose colour clear writes the holder surface (not the deferrable swap);
//   4      the swap that brings I0 into a surface whose clear writes it, (e) not allowed;
//   5      a resolve into 807 again;
//   6      after (e): a resolve READING the holder surface (it would read the uncleared I0);
//   7      after (e): a swap moving I0 out of the surface (the texture's readers would see it);
//   8      after (e): a second clear of I0;
//   9      a resolve (no swap) into the texture holding I0 (writes I0).
struct NdR3ImageTrack {
  const void* held_s = nullptr;  // surface holding I0 (nullptr: a texture holds it)
  NdR3PlanKey key_s{};           // its guest memory
  const void* held_t = nullptr;  // texture holding I0
  uint64_t gen_t = 0;            // its generation
  uint64_t renamed = 0;          // 807's generation
  size_t e = SIZE_MAX;           // the swap resolve whose colour clear of I0 is deferred (debt (e))
  size_t end = SIZE_MAX;         // window end (SIZE_MAX: frame end)
  uint32_t end_kind = 0;
  bool Ended() const { return end != SIZE_MAX; }
};
//   10     the frame's LAST command is a resolve that may touch I0 (its swap is planned
//          during its own walk step, after the walk hook, so it is never finalized): ended at it
//          conservatively (NdR3TrackTailResolve). The frames end with the frontbuffer resolve (A11),
//          so refusing such frames would refuse D4 always.
inline constexpr const char* kNdR3TrackEndNames[] = {"none", "draw", "clear", "rclear", "swapclear",
                                                     "reresolve", "read_e", "swapout_e",
                                                     "clear_e", "texwrite", "tail"};
inline constexpr uint32_t kNdR3TrackEndKinds = 11;
inline NdR3ImageTrack NdR3TrackBegin(const void* surface, const NdR3PlanKey& key, uint64_t renamed) {
  NdR3ImageTrack t;
  t.held_s = surface;
  t.key_s = key;
  t.renamed = renamed;
  return t;
}
// A resolve at index i, once the walk knows whether it swapped (swap_surface / swap_texture: the
// planned swap's objects, swap_key the surface's guest memory, swap_gen the texture's generation).
inline void NdR3TrackResolve(NdR3ImageTrack& t, size_t i, const NdR3PlanCmd& c,
                             const void* swap_surface, const NdR3PlanKey& swap_key,
                             const void* swap_texture, uint64_t swap_gen, bool e_ok) {
  if (t.Ended() || c.kind != NdR3PlanKind::kResolve) return;
  const auto end = [&](uint32_t kind) {
    t.end = i;
    t.end_kind = kind;
  };
  if (t.renamed && c.destination == t.renamed) return end(5);
  if (swap_surface && swap_texture) {
    if (swap_surface == t.held_s) {
      // I0 leaves the surface; the swap's clear writes the surface's NEW image, not I0.
      if (t.e != SIZE_MAX) return end(7);
      t.held_t = swap_texture;
      t.gen_t = swap_gen;
      t.held_s = nullptr;
      t.key_s = NdR3PlanKey{};
      return;
    }
    if (t.held_t && swap_texture == t.held_t) {
      t.held_s = swap_surface;
      t.key_s = swap_key;
      t.held_t = nullptr;
      t.gen_t = 0;
      if (c.ResolveClearsColor(t.key_s)) {
        if (e_ok && t.e == SIZE_MAX) {
          t.e = i;  // P7: the clear of I0 is deferred (debt (e))
          return;
        }
        return end(t.e == SIZE_MAX ? 4u : 8u);
      }
      return;
    }
    // Another pair's swap: only its clear may touch the holder (render_targets[flags & 7]).
  } else {
    if (t.held_t && c.destination == t.gen_t) return end(9);
    if (t.e != SIZE_MAX && t.held_s && c.source.Same(t.key_s)) return end(6);
  }
  if (t.held_s && c.ResolveClearsColor(t.key_s)) return end(t.e == SIZE_MAX ? 3u : 8u);
}
// The frame's last command, a resolve at index i, whose swap (if any) is not known to the walk:
// a swap exchanges only the resolve's SOURCE surface and its DESTINATION texture, and its clears
// write render_targets[flags & 7] / the bound depth-stencil. So it cannot touch I0 unless its
// source is the holder surface (read / swap out), its destination is the holder texture or 807,
// or its colour clear writes the holder surface: then the window ends AT it (kind 10; the
// payment before it is exact - nothing is prepared after the last command). Otherwise the window
// reaches the frame end.
inline void NdR3TrackTailResolve(NdR3ImageTrack& t, size_t i, const NdR3PlanCmd& c) {
  if (t.Ended() || c.kind != NdR3PlanKind::kResolve) return;
  const bool touches = (t.renamed && c.destination == t.renamed) ||
                       (t.held_t && c.destination == t.gen_t) ||
                       (t.held_s && (c.source.Same(t.key_s) || c.ResolveClearsColor(t.key_s)));
  if (touches) {
    t.end = i;
    t.end_kind = 10;
  }
}
// A draw / clear at index i.
inline void NdR3TrackCommand(NdR3ImageTrack& t, size_t i, const NdR3PlanCmd& c) {
  if (t.Ended() || !t.held_s) return;
  if (c.AttachesColorUsed(t.key_s)) {
    t.end = i;
    t.end_kind = c.kind == NdR3PlanKind::kDraw ? 1u : 2u;
  }
}

// Frame start with debt (e) open ("the surface of guest memory `key` holds I0, owed the colour
// clear V"): may it wait for the frame's first scope attaching that surface (its LOAD becomes
// CLEAR V, or that scope pays it)? Only when the FIRST command touching that memory is a draw /
// clear attaching it as a colour (recorder's rule); anything else first - a resolve reading or
// clearing it, a depth use, a handoff, an unused colour binding - or no toucher at all: pay at
// the frame start. Returns the index of the expected discharge command (SIZE_MAX: pay at start).
// The discharging command must attach the SAME guest surface (equal handle) and no alias of its
// memory (another handle at the same EDRAM address, in any slot or as depth): an alias is
// materialized from the placement owner - the surface holding the uncleared I0 - in
// ResolveRenderingTarget, BEFORE the scope-begin hook could pay (e). Such a frame pays at start.
template <typename Access>
size_t NdR3DebtEDischargeAt(const Access& a, const NdR3PlanKey& key) {
  if (!key.Valid()) return SIZE_MAX;
  for (size_t i = 0; i < a.size(); ++i) {
    const NdR3PlanCmd c = a.at(i);
    switch (c.kind) {
      case NdR3PlanKind::kDraw:
      case NdR3PlanKind::kClear:
        if (c.AttachesColorUsed(key)) {
          bool exact = false, alias = c.AttachesDepthUsed(key);
          for (uint32_t s = 0; s < 4; ++s) {
            if (!((c.color_used >> s) & 1u) || !c.color[s].Same(key)) continue;  // (not attached)
            if (c.color[s].handle == key.handle) {
              if (exact) alias = true;  // (the same surface twice)
              exact = true;
            } else {
              alias = true;  // another handle at its address
            }
          }
          return exact && !alias ? i : SIZE_MAX;
        }
        if (c.AttachesColor(key) || c.AttachesDepth(key)) return SIZE_MAX;
        break;
      case NdR3PlanKind::kResolve:
        if (c.source.Same(key) || c.ResolveClearsColor(key) || c.ResolveClearsDepth(key))
          return SIZE_MAX;
        break;
      case NdR3PlanKind::kHandoff:
        if (c.handoff_destination.Same(key)) return SIZE_MAX;
        break;
      default:
        break;
    }
  }
  return SIZE_MAX;
}
