#pragma once
// IK4 hook B: the re-assert of our arm pose after the game's own IK, and the census that names the game function that
// re-poses the right
// arm. Pure (no Android headers): sites, the write decision, the chain snapshot, the three re-assert methods, the chain
// drift, the census counters and the GTA4Ik line texts; host-tested (quest/vr/tests/vr_arm_hookb_tests.cpp). The guest
// glue is gta4_vr_arm_hookb.inc (+ the strong overrides in gta4_vr_ik.cpp, site C in gta4_vr_head_hide.cpp).
//
// Props (read with the other vr_arm_* props every 500 ms; act only with vr_arm_rdr on; all 0 = today's behaviour, every
// hook is one relaxed atomic load and the game's function):
//   debug.gta4.vr_arm_hookb       0 off; 1 MEASURE (census at every site + the drift a re-assert WOULD remove; nothing is
//                                 written); 2 write at T; 3 write at M; 4 write at P; 5 write at L and M; 6 write at C.
//                                 In a write mode the other sites stay measured.
//   debug.gta4.vr_arm_hookb_how   0 re-solve (the same solve with the saved job under the CURRENT clavicle parent);
//                                 1 rigid (RDR1 VrBody.h:1868-1893: the saved parent-relative chain under the current
//                                 parent); 2 absolute (the saved globals verbatim; diagnostic).
//   debug.gta4.vr_arm_hookb_when  0 only while task 6 (aim); 1 always; 2 whenever the chain at the site differs from our
//                                 last write (any aim state: also the aim ramp-in / ramp-out frames that task 6, published
//                                 at 20 Hz, misses).
// Census: every event (bracket entry / exit, sequence point) compares the chain with the chain at the previous event; a
// change is owned by the innermost open bracket of the same thread ("own") or, with no bracket open, is a gap
// "<previous event>><this event>". A bracket's "writer" = its exit differs from its entry (nested brackets included),
// whatever the chain was at the entry.
// Sites (facts read from the generated code G<n> = gta4_recomp.<n>.cpp, not run on the device):
//   A  sub_828D5060 crSkeleton full update (our hook A; G71:31382); the census' sequence restarts at its entry.
//   L  sub_8235BFB8(mgr) leg IK under the ped's IK manager mgr = ped+2784 (G16:52617-52621, return 0x822FFA3C).
//   M  sub_8235C088(mgr) the manager (no direct caller; GUESS: mgr->vtbl[+8] at G16:52624-52632, return 0x822FFA50).
//   T  sub_82355890(mgr) torso "point gun" IK (G20:7192; from sub_8235A7B0 G20:19572-19574, return 0x8235A84C), ends
//      with sub_828D5D90(skel, boneData[slot 5]) (G20:8924-8938, return 0x82356390).
//   X  sub_82354A08(mgr) (G20:4845; only if *(mgr+240) & 1, G20:23607-23617, return 0x8235C268); partial updates at
//      returns 0x82354D04 / 0x82354EEC.
//   R  sub_82354588(mgr) roll bones (G20:4141; return 0x8235C31C from sub_8235C088, 0x8235A5C0 from sub_8235A510).
//   P  sub_828D5D90(skel, boneData) partial update (G71:33436): start bone u16(boneData+20), no parent
//      (*(boneData+16) == 0) -> the full update (G71:33471-33475); recomputes the subtree's globals inline.
//   W  sub_823270D0 the player's weapon placement (entry only: a sequence point).
//   C  sub_828CB038 grmMatrixSet::Update for the player skeleton (entry; site C writes BEFORE the game's call).
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "gta4_vr_arm_body.h"

namespace gta4_vr_hookb {
namespace A = gta4_vr_armik;
namespace R = gta4_vr_armrdr;

enum Site : int { kSiteA = 0, kSiteL, kSiteM, kSiteT, kSiteX, kSiteR, kSiteP, kSiteW, kSiteC, kSites };
inline const char* SiteName(int s) {
  static const char* const k[kSites] = {"A", "L", "M", "T", "X", "R", "P", "W", "C"};
  return s >= 0 && s < kSites ? k[s] : "?";
}
inline const char* SiteFunc(int s) {
  static const char* const k[kSites] = {"sub_828D5060", "sub_8235BFB8", "sub_8235C088", "sub_82355890", "sub_82354A08",
                                        "sub_82354588", "sub_828D5D90", "sub_823270D0", "sub_828CB038"};
  return s >= 0 && s < kSites ? k[s] : "?";
}
// Guest return addresses read in the generated code (for the log / the validator text only; nothing depends on them).
constexpr uint32_t kMgrOffset = 2784;           // ped + 2784 = the IK manager (G16:52617)
constexpr uint32_t kLrLegIk = 0x822FFA3Cu;      // sub_822FF960 -> sub_8235BFB8
constexpr uint32_t kLrMgrVirtual = 0x822FFA50u; // sub_822FF960 -> mgr->vtbl[+8]
constexpr uint32_t kLrTorso = 0x8235A84Cu;      // sub_8235A7B0 -> sub_82355890
constexpr uint32_t kLrTorsoPartial = 0x82356390u;  // sub_82355890 -> sub_828D5D90
constexpr uint32_t kLrXPartial1 = 0x82354D04u, kLrXPartial2 = 0x82354EECu;  // sub_82354A08 -> sub_828D5D90
constexpr uint32_t kLrLookPartial = 0x82355880u;   // sub_823552D0 (look-at) -> sub_828D5D90

// ---- settings and the write decision ----
enum How : int { kReSolve = 0, kRigid = 1, kAbsolute = 2 };
inline const char* HowName(int h) { return h == kRigid ? "rigid" : h == kAbsolute ? "absolute" : "resolve"; }
// The sites a mode writes at (bit = Site). Mode 1 writes nowhere.
inline uint32_t WriteMask(int mode) {
  switch (mode) {
    case 2: return 1u << kSiteT;
    case 3: return 1u << kSiteM;
    case 4: return 1u << kSiteP;
    case 5: return (1u << kSiteL) | (1u << kSiteM);
    case 6: return 1u << kSiteC;
    default: return 0u;
  }
}
inline bool Writes(int mode, int site) { return site >= 0 && site < kSites && ((WriteMask(mode) >> site) & 1u) != 0; }

enum Refuse : int {
  kWriteOk = 0, kNoWrite, kNotAim, kNotPlayer, kNotAncestor, kNoSnap, kStale, kOtherSkel, kRigGen, kNan, kBuf, kUnchanged,
  kRefuses
};
inline const char* RefuseName(int r) {
  static const char* const k[kRefuses] = {"ok",   "site", "aim", "player", "anc", "snap",
                                          "stale", "skel", "rig", "nan",   "buf", "same"};
  return r >= 0 && r < kRefuses ? k[r] : "?";
}
enum When : int { kWhenAim = 0, kWhenAlways = 1, kWhenChanged = 2 };
struct WriteIn {
  int mode = 0, when = 0, site = -1, task6 = -1;
  bool player = false;
  bool ancestor = true;        // site P: the start bone is a chain clavicle or its ancestor (other sites: true)
  bool buf_ok = true;          // site C: the matrix-set build reads skel+20 (buffers[u16(skel+34)] == *(skel+20));
  bool changed = true;         // the chain differs from our last write at this site (when 2)
  bool have_snap = false;
  uint32_t snap_update = 0, updates_now = 0;   // the player skeleton update counter at the solve / now
  uint32_t snap_skeleton = 0, skeleton = 0;
  uint32_t snap_rig_gen = 0, rig_gen = 0;      // the rig the solve used / the rig now
};
inline Refuse DecideWrite(const WriteIn& in) {
  if (!Writes(in.mode, in.site)) return kNoWrite;
  if (!in.player) return kNotPlayer;
  if (in.when == kWhenAim && in.task6 != 1) return kNotAim;
  if (in.when == kWhenChanged && !in.changed) return kUnchanged;
  if (in.site == kSiteP && !in.ancestor) return kNotAncestor;
  if (in.site == kSiteC && !in.buf_ok) return kBuf;
  if (!in.have_snap) return kNoSnap;
  if (in.snap_skeleton != in.skeleton) return kOtherSkel;
  if (in.snap_update != in.updates_now) return kStale;
  if (in.snap_rig_gen != in.rig_gen) return kRigGen;
  return kWriteOk;
}
// Site P: which arms the partial update's start bone rebuilds (bit 0 left, bit 1 right): the start is the clavicle or
// above it (the whole chain) or inside the clavicle's subtree (a part of it). parentAt(i) -> parent index (-1 root).
template <class ParentAt>
inline uint32_t StartCovers(int start, int clav_left, int clav_right, ParentAt&& parentAt) {
  const auto touches = [&](int clav) {
    return start >= 0 && clav >= 0 && (A::IsAncestor(start, clav, parentAt) || A::IsAncestor(clav, start, parentAt));
  };
  uint32_t m = 0;
  if (touches(clav_left)) m |= 1u;
  if (touches(clav_right)) m |= 2u;
  return m;
}
// The arms a write at `site` re-asserts: both (our solve wrote both; the game's IK may move the left one too), at P only
// the ones its start bone rebuilds.
inline uint32_t WriteArms(int site, uint32_t covers) { return site == kSiteP ? (covers & 3u) : 3u; }

// ---- the chain snapshot of one arm (taken right after our solve in hook A) ----
struct ArmSnap {
  bool valid = false, right = false;
  uint32_t skeleton = 0, update = 0, rig_gen = 0;
  int32_t tid = 0;
  int64_t ms = 0;
  int n = 0, wrist_rel = -1;
  int16_t parent_rel[A::kMaxArm] = {};
  A::Mat34 parent{};           // the clavicle parent's global at the solve
  A::Mat34 g[A::kMaxArm];      // the chain globals we wrote (rig.abs order)
  A::Mat34 rel[A::kMaxArm];    // rel[0] = inverse(parent) * g[0], rel[k] = inverse(g[parent_rel[k]]) * g[k]
  R::ArmJob job;               // the final job (target after fake / derived / 2h logic, fingers, weight, share)
  R::ArmMemory mem;            // the solver memory as the solve READ it (lastPerp, hingeLocal): a copy, never written back
  R::Basis basis;
  R::ArmRdrConfig cfg;
  R::GtaArmRig rig;            // a copy of the rig (the skeleton thread may rebuild its own while a site reads this one)
};
inline bool MakeSnap(ArmSnap& s, const R::GtaArmRig& rig, bool right, const A::Mat34& parent, const A::Mat34* written,
                     const R::ArmJob& job, const R::ArmMemory& mem_before, const R::Basis& basis,
                     const R::ArmRdrConfig& cfg, uint32_t skeleton, uint32_t update, uint32_t rig_gen, int32_t tid,
                     int64_t ms) {
  s.valid = false;
  const int n = rig.rig.count;
  if (!rig.valid || n < 4 || n > A::kMaxArm || !A::Finite(parent)) return false;
  s.right = right;
  s.skeleton = skeleton;
  s.update = update;
  s.rig_gen = rig_gen;
  s.tid = tid;
  s.ms = ms;
  s.n = n;
  s.wrist_rel = rig.rig.wristRel;
  s.parent = parent;
  for (int k = 0; k < n; ++k) {
    s.parent_rel[k] = rig.rig.parentRel[k];
    s.g[k] = written[k];
    if (!A::Finite(written[k])) return false;
  }
  s.rel[0] = A::InverseAffine(parent) * s.g[0];
  for (int k = 1; k < n; ++k) {
    const int p = s.parent_rel[k];
    if (p < 0 || p >= k) return false;
    s.rel[k] = A::InverseAffine(s.g[p]) * s.g[k];
  }
  for (int k = 0; k < n; ++k)
    if (!A::Finite(s.rel[k])) return false;
  s.job = job;
  s.mem = mem_before;
  s.basis = basis;
  s.cfg = cfg;
  s.rig = rig;
  s.valid = true;
  return true;
}

// ---- the three re-assert methods (out = the chain globals to write, rig.abs order) ----
// rigid (how 1, RDR1): the saved parent-relative chain under the clavicle parent's current global.
inline bool RigidChain(const ArmSnap& s, const A::Mat34& parent_now, A::Mat34* out) {
  if (!s.valid || !A::Finite(parent_now)) return false;
  out[0] = parent_now * s.rel[0];
  for (int k = 1; k < s.n; ++k) out[k] = out[s.parent_rel[k]] * s.rel[k];
  for (int k = 0; k < s.n; ++k)
    if (!A::Finite(out[k])) return false;
  return true;
}
// absolute (how 2): the saved globals verbatim (the shoulder may come off the moved torso).
inline bool AbsoluteChain(const ArmSnap& s, A::Mat34* out) {
  if (!s.valid) return false;
  for (int k = 0; k < s.n; ++k) out[k] = s.g[k];
  return true;
}
// re-solve (how 0): the animated chain from the (never written) locals under the clavicle parent's CURRENT global, then
// the same pose math with the saved job and the saved memory copy: dt 0, no weight ramp, nothing written back.
inline bool ReSolveChain(const ArmSnap& s, const R::GtaArmRig& rig, const A::Mat34& parent_now, const A::Mat34* loc,
                         A::Mat34* out, R::SolveResult* r = nullptr) {
  if (!s.valid || !rig.valid || rig.rig.count != s.n || !A::Finite(parent_now)) return false;
  A::Mat34 l[A::kMaxArm];
  for (int k = 0; k < s.n; ++k) l[k] = loc[k];
  if (!R::ChainFromLocals(parent_now, l, s.parent_rel, s.n, out)) return false;
  R::SolveResult tmp;
  if (!R::PoseChain(rig, s.right, s.job, s.mem, s.basis, s.cfg, parent_now, out, l, r ? *r : tmp)) return false;
  for (int k = 0; k < s.n; ++k)
    if (!A::Finite(out[k])) return false;
  return true;
}
inline bool Reassert(int how, const ArmSnap& s, const R::GtaArmRig& rig, const A::Mat34& parent_now, const A::Mat34* loc,
                     A::Mat34* out) {
  if (how == kRigid) return RigidChain(s, parent_now, out);
  if (how == kAbsolute) return AbsoluteChain(s, out);
  return ReSolveChain(s, rig, parent_now, loc, out);
}

// ---- the chain drift (gta4_vr_arm_body.h WristDrift per bone: > 0.05 cm or 0.2 deg = moved) ----
struct ChainDrift {
  int moved = 0;
  float max_cm = 0.f, wrist_cm = 0.f, wrist_deg = 0.f;
};
inline ChainDrift MeasureChain(const A::Mat34* now, const A::Mat34* ref, int n, int wrist_rel) {
  ChainDrift c;
  for (int k = 0; k < n; ++k) {
    const R::Drift d = R::WristDrift(now[k], ref[k]);
    if (k == wrist_rel) {
      c.wrist_cm = d.cm;
      c.wrist_deg = d.deg;
    }
    if (!d.moved) continue;
    ++c.moved;
    if (std::isfinite(d.cm)) c.max_cm = std::max(c.max_cm, d.cm);
  }
  return c;
}
// How far the clavicle parent moved since the solve (cm, deg): what "re-solve" adds over "absolute".
inline R::Drift ParentMotion(const A::Mat34& parent_now, const A::Mat34& parent_then) {
  return R::WristDrift(parent_now, parent_then);
}

// ---- the distance of the chain at the weapon placement entry W from OUR LAST WRITE (menu AIM ARM round) ----
// Per W entry with a snapshot: d = the largest bone move (cm) between the chain and our last write (hook A's solve, or
// the re-assert when one ran after it; MeasureChain: 0 when no bone moved by > 0.05 cm / 0.2 deg). Kept as max + a
// histogram for the median: bin 0 = unmoved (d 0), bins 1..40 = (k-1)*0.05 < d <= k*0.05 cm (to 2 cm), bins 41..62 =
// (2 + (k-41)*0.5, 2 + (k-40)*0.5] cm (to 13 cm), bin 63 = above 13 cm. The median printed is the UPPER edge of the bin
// holding the lower median (rank ceil(n/2)); 0 when that bin is "unmoved"; the max itself for the last bin.
constexpr int kRefBins = 64;
inline float RefBinUpper(int k) {
  if (k <= 0) return 0.f;
  if (k <= 40) return 0.05f * float(k);
  if (k < kRefBins - 1) return 2.f + 0.5f * float(k - 40);
  return 1e30f;
}
inline int RefBin(const ChainDrift& d) {
  if (d.moved <= 0) return 0;
  const float cm = std::isfinite(d.max_cm) ? d.max_cm : 1e30f;
  for (int k = 1; k < kRefBins - 1; ++k)
    if (cm <= RefBinUpper(k)) return k;
  return kRefBins - 1;
}

// ---- census (5 s, split by task 6: [0] = not aiming / unknown, [1] = aiming) ----
struct SiteStats {
  uint32_t n = 0, nosnap = 0;
  uint32_t pre = 0, post = 0;      // the chain differs from our last write at the entry / at the exit
  uint32_t writer = 0;             // the chain changed INSIDE the bracket (exit vs entry; nested brackets included)
  uint32_t own = 0;                // changes owned by this bracket (between two events while it was the innermost one)
  uint32_t wrote = 0, would_n = 0;
  float max_cm = 0.f, wr_cm = 0.f, wr_deg = 0.f;  // inside: the largest bone move / the wrist (exit vs entry)
  float own_cm = 0.f, would_cm = 0.f;
  uint32_t lr = 0, lr_chg = 0;
  int32_t tid = 0;
  uint32_t tid_chg = 0;
  uint64_t seq_sum = 0;
  uint32_t refuse[kRefuses] = {};
  int start = -1;              // P: the last start bone
  uint32_t anc = 0, nanc = 0;  // P: start bone above a chain clavicle / not
  uint32_t buf_count = 0, buf_index = 0, buf_eq = 0, buf_ne = 0;  // C: the matrix-set buffer vs skel+20
  uint32_t since[3] = {};      // W / C: hook A updates since the previous W: 0 / 1 / 2+ (which update is drawn)
  // W: the chain against our last write (kRefBins above): entries measured, of them with a re-assert as the last write,
  // the largest distance, the histogram
  uint32_t ref_n = 0, ref_re = 0;
  float ref_cm = 0.f;
  uint32_t ref_hist[kRefBins] = {};
};
inline void NoteSince(SiteStats& s, uint32_t updates_since_w) { ++s.since[updates_since_w >= 2 ? 2 : updates_since_w]; }
// One W entry measured against our last write (reassert: that write was a hook B re-assert, not hook A's solve).
inline void NoteRef(SiteStats& s, const ChainDrift& d, bool reassert) {
  ++s.ref_n;
  if (reassert) ++s.ref_re;
  const int k = RefBin(d);
  ++s.ref_hist[k];
  if (d.moved > 0 && std::isfinite(d.max_cm)) s.ref_cm = std::max(s.ref_cm, d.max_cm);
}
// The median (see kRefBins): the upper edge of the bin with the lower median; the max for the last bin; 0 with no entry.
inline float RefMedian(const SiteStats& s) {
  if (!s.ref_n) return 0.f;
  const uint32_t rank = (s.ref_n + 1) / 2;
  uint32_t acc = 0;
  for (int k = 0; k < kRefBins; ++k) {
    acc += s.ref_hist[k];
    if (acc >= rank) return k == kRefBins - 1 ? s.ref_cm : RefBinUpper(k);
  }
  return s.ref_cm;
}
struct Census {
  int weapon = -1;                          // the weapon at the census' first event (flushed on a change)
  uint32_t updates = 0, seq_max = 0, left_wrote = 0;
  float parent_cm = 0.f, parent_deg = 0.f;  // the clavicle parent's motion since the solve at a write / would-write
  uint32_t a_n = 0, a_moved = 0;            // hook A's exit (after our solve): measured / the chain differs from our write
  float a_cm = 0.f;
  uint32_t id_n = 0;                        // re-solve identity at hook A's exit: ReSolveChain vs our write
  float id_cm = 0.f;
  uint32_t unattr = 0;                      // events whose chain differs from our write with no previous chain to compare
  uint32_t stack = 0;                       // bracket stack misses (full, or an exit without its entry on top)
  SiteStats site[kSites];
  uint32_t gap[kSites][kSites] = {};        // [previous event][this event]: changed with no bracket of the thread open
  float gap_cm[kSites][kSites] = {};
};
inline int StateIndex(int task6) { return task6 == 1 ? 1 : 0; }
inline bool CensusEmpty(const Census& c) {
  if (c.updates) return false;
  for (const SiteStats& s : c.site)
    if (s.n) return false;
  return true;
}

// ---- the event machine (pure: the glue reads the right chain and calls these under g_hb.mu) ----
// A chain read at an event: have = this update's snapshot exists and the chain was read (rig.abs order of that snapshot).
struct Chain {
  bool have = false;
  uint32_t update = 0;  // the snapshot's update (chains of two updates are never compared)
  int n = 0, wrist_rel = -1;
  A::Mat34 m[A::kMaxArm];
};
constexpr int kMaxOpen = 8;
struct OpenBracket {
  int site = -1;
  int32_t tid = 0;
  uint32_t token = 0, lr = 0;
};
// The last change attributed (for the glue's "hookb writer" line): owner site (own) or the gap's two events.
struct Attrib {
  int owner = -1, gap_from = -1, gap_to = -1;
  uint32_t owner_lr = 0;
  ChainDrift d;
};
struct Tracker {
  Chain prev;  // the chain at the previous event
  int prev_site = -1;
  int32_t prev_tid = 0;
  OpenBracket open[kMaxOpen];
  int depth = 0;
  uint32_t next_token = 1;
  uint32_t seq = 0, seq_of = 0;  // the event sequence of this update / of the previous one
};
inline bool Comparable(const Chain& a, const Chain& b) {
  return a.have && b.have && a.update == b.update && a.n == b.n && a.n > 0;
}
// The change since the previous event (on this event's thread): own of the innermost open bracket of the thread when
// the previous event was on the same thread, else a gap. ref = our last write (nullptr: none) for "unattr".
inline Attrib TrackInterval(Tracker& t, Census& c, int site, int32_t tid, const Chain& now, const A::Mat34* ref) {
  Attrib at;
  if (now.have) {
    if (Comparable(now, t.prev)) {
      const ChainDrift d = MeasureChain(now.m, t.prev.m, now.n, now.wrist_rel);
      if (d.moved > 0) {
        at.d = d;
        int owner = -1;
        uint32_t owner_lr = 0;
        if (t.prev_tid == tid)
          for (int i = t.depth - 1; i >= 0; --i)
            if (t.open[i].tid == tid) {
              owner = t.open[i].site;
              owner_lr = t.open[i].lr;
              break;
            }
        if (owner >= 0) {
          SiteStats& o = c.site[owner];
          ++o.own;
          o.own_cm = std::max(o.own_cm, d.max_cm);
          at.owner = owner;
          at.owner_lr = owner_lr;
        } else if (t.prev_site >= 0 && t.prev_site < kSites) {
          ++c.gap[t.prev_site][site];
          c.gap_cm[t.prev_site][site] = std::max(c.gap_cm[t.prev_site][site], d.max_cm);
          at.gap_from = t.prev_site;
          at.gap_to = site;
        }
      }
    } else if (ref && MeasureChain(now.m, ref, now.n, now.wrist_rel).moved > 0) {
      ++c.unattr;
    }
  }
  t.prev = now;
  t.prev_site = site;
  t.prev_tid = tid;
  return at;
}
// The census entry of an event (counts, lr / tid changes, sequence, the drift against our last write).
inline void CountEvent(Tracker& t, Census& c, int site, uint32_t lr, int32_t tid, const Chain& now, const A::Mat34* ref) {
  SiteStats& s = c.site[site];
  if (s.n && s.lr != lr) ++s.lr_chg;
  if (s.n && s.tid != tid) ++s.tid_chg;
  ++s.n;
  s.lr = lr;
  s.tid = tid;
  const uint32_t seq = ++t.seq;
  s.seq_sum += seq;
  c.seq_max = std::max(c.seq_max, seq);
  if (!now.have || !ref) {
    ++s.nosnap;
    return;
  }
  if (MeasureChain(now.m, ref, now.n, now.wrist_rel).moved > 0) ++s.pre;
}
// Hook A entry (a new update of the player skeleton): the sequence restarts, the chain is rebuilt from the animation (no
// previous chain). The open brackets stay (hook A may run inside P's full-update fallback).
inline void TrackUpdate(Tracker& t, Census& c, int32_t tid) {
  ++c.updates;
  t.seq_of = t.seq;
  t.seq = 0;
  SiteStats& s = c.site[kSiteA];
  if (s.n && s.tid != tid) ++s.tid_chg;
  ++s.n;
  s.tid = tid;
  t.prev.have = false;
  t.prev_site = kSiteA;
  t.prev_tid = tid;
}
// Hook A's exit (after our solve and the head collapse): the chain against our write (should be equal: a_moved = 0), then
// the reference chain of the next interval.
inline void TrackAfterUpdate(Tracker& t, Census& c, int32_t tid, const Chain& now, const A::Mat34* ref) {
  if (now.have && ref) {
    ++c.a_n;
    const ChainDrift d = MeasureChain(now.m, ref, now.n, now.wrist_rel);
    if (d.moved > 0) {
      ++c.a_moved;
      c.a_cm = std::max(c.a_cm, d.max_cm);
    }
  }
  t.prev = now;
  t.prev_site = kSiteA;
  t.prev_tid = tid;
}
inline void NoteIdentity(Census& c, const ChainDrift& d) {
  ++c.id_n;
  c.id_cm = std::max(c.id_cm, d.moved > 0 ? d.max_cm : 0.f);
}
// A bracket entry: the event, then the bracket is pushed. Returns its token (0: the stack was full, counted).
inline uint32_t TrackEnter(Tracker& t, Census& c, int site, uint32_t lr, int32_t tid, const Chain& now, const A::Mat34* ref,
                           Attrib* at = nullptr) {
  CountEvent(t, c, site, lr, tid, now, ref);
  const Attrib a = TrackInterval(t, c, site, tid, now, ref);
  if (at) *at = a;
  if (t.depth >= kMaxOpen) {
    ++c.stack;
    return 0;
  }
  OpenBracket& o = t.open[t.depth++];
  o.site = site;
  o.tid = tid;
  o.lr = lr;
  o.token = t.next_token++;
  if (!o.token) o.token = t.next_token++;
  return o.token;
}
// A sequence point (W, C): the event only.
inline void TrackPoint(Tracker& t, Census& c, int site, uint32_t lr, int32_t tid, const Chain& now, const A::Mat34* ref,
                       Attrib* at = nullptr) {
  CountEvent(t, c, site, lr, tid, now, ref);
  const Attrib a = TrackInterval(t, c, site, tid, now, ref);
  if (at) *at = a;
}
// A bracket exit (after the game's function): the change since the previous event is still this bracket's own (it is the
// innermost open one of the thread), then the pop; writer = the chain at the exit differs from the entry. *inside = that
// change (moved 0: none / not comparable). Returns true for a writer.
inline bool TrackExit(Tracker& t, Census& c, int site, uint32_t token, int32_t tid, const Chain& entry, const Chain& now,
                      const A::Mat34* ref, ChainDrift* inside = nullptr, Attrib* at = nullptr) {
  SiteStats& s = c.site[site];
  const Attrib a = TrackInterval(t, c, site, tid, now, ref);
  if (at) *at = a;
  bool popped = false;
  for (int i = t.depth - 1; i >= 0 && token; --i) {
    if (t.open[i].token != token) continue;
    if (i != t.depth - 1) ++c.stack;  // not on top (another thread's bracket above it): removed anyway
    for (int k = i; k + 1 < t.depth; ++k) t.open[k] = t.open[k + 1];
    --t.depth;
    popped = true;
    break;
  }
  if (token && !popped) ++c.stack;
  if (now.have && ref && MeasureChain(now.m, ref, now.n, now.wrist_rel).moved > 0) ++s.post;
  ChainDrift d;
  if (Comparable(now, entry)) d = MeasureChain(now.m, entry.m, now.n, now.wrist_rel);
  if (inside) *inside = d;
  if (d.moved <= 0) return false;
  ++s.writer;
  s.max_cm = std::max(s.max_cm, d.max_cm);
  s.wr_cm = std::max(s.wr_cm, d.wrist_cm);
  s.wr_deg = std::max(s.wr_deg, d.wrist_deg);
  return true;
}
// Our own write (a re-assert): the next interval starts from the chain we wrote (never attributed to the game).
inline void TrackOurWrite(Tracker& t, const Chain& now) { t.prev = now; }
// Measure mode: what a re-assert at this site would change (the largest bone move between now and the re-asserted chain).
inline void NoteWould(Census& c, int site, const ChainDrift& would) {
  if (would.moved <= 0) return;
  SiteStats& s = c.site[site];
  ++s.would_n;
  s.would_cm = std::max(s.would_cm, would.max_cm);
}

// ---- the GTA4Ik lines (parsed by quest/tools/m52/f1_validate.py HOOKB_*_RE: keep in step) ----
// " | gaps A>W 12/0.50 L>W 3/0.10" (count / max cm) or " | gaps none"; " +" ends a list cut by the buffer.
inline void FormatGaps(char* out, size_t n, const Census& c) {
  int len = std::snprintf(out, n, "gaps");
  bool any = false, cut = false;
  for (int a = 0; a < kSites; ++a)
    for (int b = 0; b < kSites; ++b) {
      if (!c.gap[a][b] || len < 0) continue;
      if (size_t(len) + 40 >= n) {
        cut = true;
        continue;
      }
      len += std::snprintf(out + len, n - size_t(len), " %s>%s %u/%.2f", SiteName(a), SiteName(b), c.gap[a][b],
                           c.gap_cm[a][b]);
      any = true;
    }
  if (len < 0 || size_t(len) + 6 >= n) return;
  if (!any) std::snprintf(out + len, n - size_t(len), " none");
  else if (cut) std::snprintf(out + len, n - size_t(len), " +");
}
inline void FormatCensus(char* out, size_t n, const Census& c, int weapon, int state, int mode, int how, int when) {
  char gaps[400];
  FormatGaps(gaps, sizeof gaps, c);
  std::snprintf(out, n,
                "hookb census w %d t6 %d mode %d how %d when %d upd %u seqmax %u | left wrote %u | parent max %.2f cm "
                "%.2f deg | aexit %u moved %u max %.2f cm | resolve id %u max %.2f cm | unattr %u stack %u | %s",
                weapon, state, mode, how, when, c.updates, c.seq_max, c.left_wrote, c.parent_cm, c.parent_deg, c.a_n,
                c.a_moved, c.a_cm, c.id_n, c.id_cm, c.unattr, c.stack, gaps);
}
// One site (only printed when n > 0).
inline void FormatSite(char* out, size_t n, const Census& c, int site, int weapon, int state) {
  const SiteStats& s = c.site[site];
  int len = std::snprintf(
      out, n,
      "hookb site %s w %d t6 %d n %u nosnap %u pre %u post %u writer %u max %.2f cm wr %.2f cm %.2f deg own %u max "
      "%.2f cm would %u max %.2f cm lr 0x%08x chg %u tid %d chg %u seq %.1f wrote %u | rf site %u aim %u player %u anc "
      "%u snap %u stale %u skel %u rig %u nan %u buf %u same %u",
      SiteName(site), weapon, state, s.n, s.nosnap, s.pre, s.post, s.writer, s.max_cm, s.wr_cm, s.wr_deg, s.own,
      s.own_cm, s.would_n, s.would_cm, s.lr, s.lr_chg, s.tid, s.tid_chg,
      s.n ? double(s.seq_sum) / double(s.n) : 0.0, s.wrote, s.refuse[kNoWrite], s.refuse[kNotAim],
      s.refuse[kNotPlayer], s.refuse[kNotAncestor], s.refuse[kNoSnap], s.refuse[kStale], s.refuse[kOtherSkel],
      s.refuse[kRigGen], s.refuse[kNan], s.refuse[kBuf], s.refuse[kUnchanged]);
  if (len < 0 || size_t(len) >= n) return;
  if (site == kSiteP)
    std::snprintf(out + len, n - size_t(len), " | start %d anc %u nanc %u", s.start, s.anc, s.nanc);
  else if (site == kSiteC)
    std::snprintf(out + len, n - size_t(len), " | buf %u/%u eq %u ne %u | since W %u/%u/%u", s.buf_index, s.buf_count,
                  s.buf_eq, s.buf_ne, s.since[0], s.since[1], s.since[2]);
  else if (site == kSiteW)
    std::snprintf(out + len, n - size_t(len), " | since W %u/%u/%u | ref n %u re %u max %.2f med %.2f cm", s.since[0],
                  s.since[1], s.since[2], s.ref_n, s.ref_re, s.ref_cm, RefMedian(s));
}
// One new writer signature (site, lr, aim state, weapon): printed once. A change OWNED by the bracket of `site`.
inline void FormatWriter(char* out, size_t n, int weapon, int state, int site, uint32_t lr, int32_t tid, uint32_t seq,
                         uint32_t seq_of, const ChainDrift& d, int start) {
  int len = std::snprintf(out, n, "hookb writer w %d t6 %d: site %s (%s) lr 0x%08x tid %d seq %u of %u bones %d max %.2f cm",
                          weapon, state, SiteName(site), SiteFunc(site), lr, tid, seq, seq_of, d.moved, d.max_cm);
  if (site == kSiteP && len > 0 && size_t(len) < n) std::snprintf(out + len, n - size_t(len), " start %d", start);
}
constexpr size_t kLineBuf = 800;  // every hookb line (host test: worst case < kLineBuf < the 1023 logcat limit)

// ---- shared state (written by ReadArmRdrSettings on the skeleton thread; read by every hook) ----
inline std::atomic<int> g_mode{0};          // vr_arm_hookb (0..6) while vr_arm_rdr is on, else 0
inline std::atomic<int> g_how{0}, g_when{0};
inline std::atomic<uint32_t> g_updates{0};  // player skeleton updates (hook A entries) while g_mode > 0

// ---- the per-thread innermost bracket (lock-free; read by the ik_test 24 signal handler) ----
constexpr int kTidSlots = 32;
struct BracketSlot {
  std::atomic<int32_t> tid{0};
  std::atomic<int32_t> site{-1};   // innermost active bracket of this thread (-1 none)
  std::atomic<int32_t> depth{0};
  std::atomic<uintptr_t> stack_lo{0}, stack_hi{0};  // the thread's stack (frame chain walk bounds; 0 = unknown)
};

}  // namespace gta4_vr_hookb
