// The std-only part of the G-buffer slice of the native draw path -- the G census of the worker shadow, and (later
// steps) the G frame reasons, the native stamp predicate and the c1g lines. No renderer type, no include outside std
// and the two ndp headers: included at global scope by graphics_system.cpp (after ndp_live.h) and by the host test
// quest/ndp/tests/ndp_g_tests.cpp. The renderer glue is quest/ndp/ndp.inc (worker) and graphics_system.cpp's record
// loop (recorder).
//
// S2 (counters only; gta4_quest_c with the G class admitted, e.g. 2 = the bit-2 shadow): what the live G path will
// meet, measured on frames that still expand every record. Worker (per lean record of the G region, the shadow's
// admission and the real A-full writer's stamp read after NdAfWorkerWriteLean):
//   memfail[gate]  records refused by an admission gate that the real writer nevertheless stamped as A-full members
//                  (q >= 1) in the SceneToGBuffer phase: the members the native path cannot take (mat / cls / phase /
//                  iso / dyntex / xcheck are printed; the gates before the material are counted too);
//   nontail        admitted G members whose previous admitted G record is not the command right before them in the
//                  assembly frame (a marker or another command was retained in between): Decide's tail rule refuses
//                  them;
//   nolink_run     admitted G records the writer did NOT place (link false) although they follow the previous admitted
//                  G record at the tail with the same GroupKey: run heads inside a group (kLgGHead's forecast);
//   dipm           consecutive admitted G records at the tail with one GroupKey and lighting intern that the old loop's
//                  DIP merge rule would merge (quest_ndp::CanMerge on the records: kLgMerge's forecast);
//   texset_new     admitted G members whose BindKey (texset / used mask / texture signature) differs from the previous
//                  admitted G record's (one binding holder each on the live path: the holder-count forecast);
//   serial_x       admitted G records without ring constants or whose ring serial is not the worker's at their stamp
//                  (kLgGSerial's forecast);
//   g_exp_ns       1 of 64 admitted G records' expansion, from QuestLeanExpandRecord to its retain, counted when the
//                  writer made it a member (what a native G member saves on the worker).
// Recorder (per recorded frame with the G class latched; per SceneToGBuffer DIP command of the frame): the frames that
// are not quiet by reason (the live fast-path's QuietIn: every native would go slow on them) and the G draws on them,
// and the G draws recorded while a frame-wide due of the carrier walk's kSlowDue list holds (the N1-F2 T1 need, the N1
// tail armed: every later carrier would go slow).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "ndp_live.h"
#include "ndp_types.h"

namespace quest_ndp {

// ---- S2: G frame reasons ----
// Why a live frame (g_ndp_live_reason == kLfLive) assembles its G records the old way while bit 16384 is latched with
// 1024 | 8192. A SEPARATE latch (g_ndp_live_g_reason, quest/ndp/ndp.inc): a single LiveFrame value cannot say "G off,
// atlas live", and a kLf entry would change the golden c1live-w line and the validator's C_LF tuple. A G refusal drops
// only G liveness: the atlas stays live. Printed as fb_g[...] on the c1g side=w line only.
enum GFrame : uint8_t {
  kGfLive,     // G live
  kGfTex,      // T1 is not latched for the frame (gta4_validate_native_hot_caches: no binding holders)
  kGfOg,       // the O-G oracle (gta4_quest_nd_og_oracle != 0: its spans index current_frame_ commands)
  kGfE9,       // the E9 probe is armed (gta4_quest_nd_e9: it reads current_frame_[j > index])
  kGfR4dry,    // the R4 dry run (its X5 census counts the readers per command)
  kGfNfg,      // an NFG ceiling arm (its acts key the G region's commands)
  kGfOr,       // O-R bytes frames (gta4_quest_nd_runs_or / lean bit 1 off: the members' versions from commands)
  kGfM20,      // the lane M2-0 census (gta4_quest_lane bit 1: per command)
  kGfLite,     // NdCmdLite cannot be the plans' view: gta4_quest_nd_lite_check != 0 (its builders are not
               // carrier-aware before S2: every G carrier record would be bad=rec and distrust lite for 150 frames)
               // or gta4_quest_nd_lite without the read bit (the plans run the old builders, blind to the natives)
  kGfNoquiet,  // (the previous frame's recorder latch was not quiet: S2 decides whether it is needed; never set yet)
  kGfRuns,     // not the A-full live family (gta4_quest_nd_runs < 2: no window ring / runs for the members' windows)
  kGfCount
};
inline constexpr std::array<const char*, kGfCount> kGfNames{"live", "tex", "og",   "e9",      "r4dry", "nfg",
                                                            "or",   "m20", "lite", "noquiet", "runs"};

// ---- S2: the native A-full stamp (the analogue of nd_rec1.h NdRec1Stamped for a native draw) ----
// A native G member is placed by the real writer (NdAfRecordWrite) into window `af_window` at slot `af_q`. The writer
// refuses (kLgGSerial) any native whose ring_serial is not the worker's ring serial at the write, so the native's
// ring_serial doubles as its eye serial: a stamp is this ring frame's when it equals `serial_at_write`.
constexpr bool NdpStamped(const NdpDraw& d, uint32_t serial_at_write) {
  return d.af_window != UINT32_MAX && d.vs_off != 0 && d.ring_serial != 0 && d.ring_serial == serial_at_write;
}

// The native sink's stamp of the shared commit (quest/deferred/nd_af_runs.inc NdAfWorkerCommit): the window's ring
// offset, the slot, kFlagPlaced and kFlagMember (q >= 1) or kFlagHead (a chunk start at q 0: slot 0 of its own window).
// (The command sink, nd_af_lite.h NdAfStampCmd, writes eye_serial; a native's ring_serial is its eye serial.)
inline void NdpStampNative(NdpDraw& d, uint32_t offset, uint32_t q) {
  d.af_window = offset;
  d.af_q = uint16_t(q);
  d.flags = uint16_t(d.flags | kFlagPlaced | (q >= 1 ? kFlagMember : kFlagHead));
}

// ---- S2b: the worker-side target-set G class ----
// The title's kSceneToGBuffer phase admits only ~30 G members per trough frame (D0a: the phase stack is not reset per
// frame); A-full classifies a G-buffer draw by its TARGET SET (quest/deferred/nd_common.inc NdClassifyDraw +
// NdGbufTargetSet). GTgtClassify is that function's logic on worker-side inputs, in the same order: a PS41 draw closes
// the G-buffer (once a set exists) and is never G; a light-role draw (mark / light / sun / ambient) closes it and is
// never G; else the target's set (an existing one, or a new one while not closed: exactly RT0..RT2 active in 4-byte
// G-buffer colour formats + an active depth, both sides >= 512, not a reflection capture); no set = other (foreign
// when the depth is a set's); closed = other; a lighting shader (VS or PS) = other; else G. The worker feeds it every
// draw it retains, in assembly order (lean records before their expansion / native append, old-path draws at their
// switch), from the record's / command's descriptors and attachment usage -- the inputs the recorder's
// ResolveRenderingTarget turns into the NativeRenderingTarget NdClassifyDraw reads. The recorder checks every admitted
// G native and the marked expansions against NdClassifyDraw (c1g side=r cls_bad / xcls_bad, must-zero).
struct GTgtIn {
  bool ps41 = false;        // NdIsPs41: the PS hash kNdPs41Hash or the deferred_lighting_ps41 file
  bool light = false;       // LightPassRole != kNone (kLocalStencilSetup / kLocalContribution / kGlobal / kAmbient)
  bool lighting = false;    // NdIsLightingShader(VS) || NdIsLightingShader(PS)
  bool reflection = false;  // the FIRST attached surface is a registered reflection capture (target.is_reflection)
  bool depth_on = false;    // target.depth_stencil_attachment_active && target.depth_surface
  uint32_t depth = 0;       // the depth surface's handle
  uint32_t mask = 0;        // target.color_attachment_mask (the usage's colours whose surface exists)
  std::array<uint32_t, 4> rt{};  // the active colours' handles (0xFFFFFFFF: active without a surface, the presenter)
  uint8_t fmt_ok = 0;       // bit i: colour i has a surface in a G-buffer format (NdIsGbufColorFormat)
  uint32_t w = 0, h = 0;    // the target's logical size (the first attached surface's)
  // an attached surface after the first with another logical size or reflection registration: the recorder's
  // ResolveRenderingTarget rejects the target ("color-size-mismatch" / "...-logical-size-or-family-mismatch"), so
  // NdClassifyDraw never sees the draw -- the worker's classifier moves nothing for it (counted gt_rej)
  bool reject = false;
};
// The target part of GTgtIn from a draw's colour descriptors (RT0..RT3) and depth descriptor and its attachment usage,
// by ResolveRenderingTarget's rules (graphics_system.cpp): a colour is requested by the usage's colour mask and
// attached when its descriptor has a surface; the depth is requested by a depth / stencil aspect and attached when its
// descriptor has a surface; the target's size and reflection registration are the FIRST attached surface's (colours in
// order, then the depth), a later attached one that differs rejects the target. `gfmt(desc)` =
// NdIsGbufColorFormat(ConvertSurfaceFormat(desc.format)); `refl(desc, depth)` = 0 for no reflection registration, else
// 1 + the registration's family (FindNativeReflectionSurface on the worker's copy of the registry, ndp.inc). `Desc` has
// handle / width / height (SurfaceDescriptor on the device, a double on the host: ndp_g_tests.cpp). The size is the
// descriptor's: a virtual registration changes a surface's logical size only when it equals the descriptor's
// (GetOrCreateSurfaceImage), a reflection registration matches only at the descriptor's size; physical sizes (which the
// recorder also compares) are not visible to the worker (measured: cls_bad / xcls_*).
template <class Desc, class GFmt, class Refl>
GTgtIn GTgtTargetOf(const Desc* colors, const Desc& depth, uint32_t color_mask, bool depth_req, GFmt&& gfmt,
                    Refl&& refl) {
  GTgtIn t;
  bool first = true;
  uint32_t first_refl = 0;
  const auto attach = [&](const Desc& d, bool is_depth) {
    const uint32_t r = refl(d, is_depth);
    if (first) {
      first = false;
      t.w = d.width;
      t.h = d.height;
      first_refl = r;
      t.reflection = r != 0;
    } else if (d.width != t.w || d.height != t.h || r != first_refl) {
      t.reject = true;
    }
  };
  for (uint32_t i = 0; i < 4; ++i) {
    const Desc& d = colors[i];
    if (!(color_mask & (1u << i)) || !d.handle) continue;
    t.mask |= 1u << i;
    t.rt[i] = d.handle;
    if (gfmt(d)) t.fmt_ok = uint8_t(t.fmt_ok | (1u << i));
    attach(d, false);
  }
  if (depth_req && depth.handle) {
    t.depth_on = true;
    t.depth = depth.handle;
    attach(depth, true);
  }
  return t;
}
// The classifier's own material facts (the PS colour outputs and the shader tests), keyed by (material id,
// shader-registry generation) like the admission's material memo but never sharing it: the classifier runs before
// gate 1 and must not warm the memo gate 4 counts (the c1 line's mat_hit / mat_miss), nor evict its entries.
struct GTgtMatMemo {
  struct E {
    uint32_t id = 0, gen = 0;
    uint32_t color_out = 0;
    uint32_t gt = 0;
    bool valid = false;
  };
  std::array<E, 1024> e{};
  uint64_t hit = 0, miss = 0;
  static size_t Slot(uint32_t id) { return size_t((id * 0x9E3779B1u) >> 22) & 1023u; }
  const E* Find(uint32_t id, uint32_t gen) {
    const E& x = e[Slot(id)];
    if (x.valid && x.id == id && x.gen == gen) {
      ++hit;
      return &x;
    }
    ++miss;
    return nullptr;
  }
  const E& Insert(uint32_t id, uint32_t gen, uint32_t color_out, uint32_t gt) {
    E& x = e[Slot(id)];
    x = {id, gen, color_out, gt, true};
    return x;
  }
};
struct GTgtSets {
  struct Set {
    std::array<uint32_t, 3> rt{};
    uint32_t depth = 0;
  };
  std::array<Set, 4> sets{};
  uint32_t count = 0;
  bool closed = false;
  void Reset() {
    count = 0;
    closed = false;
  }
};
// NdClassifyDraw's classes (kNdClass*) and why codes (kNdGbufWhy*), same order.
enum GTgtCls : uint8_t { kGtOther, kGtG, kGtMark, kGtLight, kGtSun, kGtAmb, kGtPs41, kGtClsCount };
enum GTgtWhy : uint8_t { kGtWhyYes, kGtWhyLighting, kGtWhyClosed, kGtWhyForeign, kGtWhyNo, kGtWhyCount };
inline constexpr uint32_t kGtMinSize = 512;  // kNdGbufMinSize
// NdGbufTargetSet on GTgtIn.
inline int GTgtSetOf(GTgtSets& s, const GTgtIn& t, bool may_add) {
  if (t.reflection || !t.depth_on) return -1;
  for (uint32_t set = 0; set < s.count; ++set) {
    const GTgtSets::Set& g = s.sets[set];
    if (g.depth != t.depth) continue;
    bool subset = true;
    for (uint32_t i = 0; i < 4 && subset; ++i) {
      if (!(t.mask & (1u << i))) continue;
      subset = i < 3 && t.rt[i] == g.rt[i];
    }
    if (subset) return int(set);
  }
  if (!may_add || s.count >= s.sets.size()) return -1;
  if (t.mask != 0x7u) return -1;
  if ((t.fmt_ok & 0x7u) != 0x7u) return -1;
  if (t.w < kGtMinSize || t.h < kGtMinSize) return -1;
  GTgtSets::Set& g = s.sets[s.count];
  g = {};
  for (uint32_t i = 0; i < 3; ++i) g.rt[i] = t.rt[i];
  g.depth = t.depth;
  return int(s.count++);
}
// NdClassifyDraw on GTgtIn (`role` = the light class when t.light: kGtMark / kGtLight / kGtSun / kGtAmb).
inline uint8_t GTgtClassify(GTgtSets& s, const GTgtIn& t, uint8_t role = kGtLight, uint8_t* why = nullptr) {
  if (why) *why = kGtWhyNo;
  if (t.ps41) {
    if (s.count) s.closed = true;
    return kGtPs41;
  }
  if (t.light) {
    if (s.count) s.closed = true;
    return role;
  }
  const int set = GTgtSetOf(s, t, !s.closed);
  if (set < 0) {
    if (why && !s.closed && t.depth_on) {
      for (uint32_t i = 0; i < s.count; ++i)
        if (s.sets[i].depth == t.depth) *why = kGtWhyForeign;
    }
    return kGtOther;
  }
  if (s.closed) {
    if (why) *why = kGtWhyClosed;
    return kGtOther;
  }
  if (t.lighting) {
    if (why) *why = kGtWhyLighting;
    return kGtOther;
  }
  if (why) *why = kGtWhyYes;
  return kGtG;
}
// A per-frame memo of a record's target part (everything but the shader / role bits): keyed by the record's target
// intern, fixed-function intern and the material's PS colour outputs (the attachment usage's inputs); the generation
// moves at every assembly-frame boundary and at a reflection registration (the reflection bit is part of the value).
struct GTgtMemo {
  struct E {
    const void* targets = nullptr;
    const void* fixed = nullptr;
    uint32_t color_out = 0;
    uint32_t gen = 0;
    GTgtIn v{};
  };
  std::array<E, 512> e{};
  uint32_t gen = 1;
  uint64_t hit = 0, miss = 0;
  static size_t Slot(const void* t, const void* f, uint32_t co) {
    uint64_t x = uint64_t(reinterpret_cast<uintptr_t>(t)) * 0x9E3779B97F4A7C15ull ^
                 uint64_t(reinterpret_cast<uintptr_t>(f)) * 0xC2B2AE3D27D4EB4Full ^ co;
    x ^= x >> 29;
    return size_t(x & 511u);
  }
  const GTgtIn* Find(const void* t, const void* f, uint32_t co) {
    const E& x = e[Slot(t, f, co)];
    if (x.gen == gen && x.targets == t && x.fixed == f && x.color_out == co) {
      ++hit;
      return &x.v;
    }
    ++miss;
    return nullptr;
  }
  void Insert(const void* t, const void* f, uint32_t co, const GTgtIn& v) { e[Slot(t, f, co)] = {t, f, co, gen, v}; }
  void NextGen() {
    if (++gen == 0) {
      e = {};
      gen = 1;
    }
  }
};
// The worker's state of the assembly frame: the sets, the 1-of-N expansion mark tick, the census of the two classes.
inline constexpr uint32_t kGtMarkEvery = 8;  // 1 of 8 expansions of the G class's frames is marked (plus every G one)

// ---- S2 worker census (render worker; reset after each line) ----
struct GCensusW {
  uint64_t frames = 0;                    // assembly frames with the G class admitted
  uint64_t adm = 0;                       // admitted G records (the shadow's nine gates)
  uint64_t mem = 0;                       // ... the real writer stamped as A-full members (q >= 1)
  std::array<uint64_t, kAdmCount> memfail{};  // refused records of the G phase the writer stamped as members, by gate
  uint64_t nontail = 0, nolink_run = 0, dipm = 0, texset_new = 0, serial_x = 0;
  uint64_t exp_timed = 0, exp_ns = 0;
  // S2b (side by side, never changing the counters above): the lean records of the SceneToGBuffer phase (`ph`), the
  // records of the target-set class (`tg`), both (`both`), the target-set ones the real writer stamped as members
  // (`tg_mem`; the phase ones: `mem` above for the admitted), the class's admission on frames where it is the gate
  // (`tg_adm`: LiveGOn), the draws the classifier saw (`gt_draws`: lean + old path), could not read (`gt_unk`: a record
  // without targets / fixed / material / lighting), closures (frames whose G-buffer closed) and the memo's hits.
  uint64_t ph = 0, tg = 0, both = 0, tg_mem = 0, tg_adm = 0;
  uint64_t gt_draws = 0, gt_unk = 0, gt_closed = 0, gt_sets = 0;
  std::array<uint64_t, kGtWhyCount> gt_why{};  // per record of the G-buffer depth: why (not) G
  uint64_t memo_hit = 0, memo_miss = 0;
  // draws whose target the recorder's ResolveRenderingTarget rejects (GTgtIn::reject: never classified there, nothing
  // moved here), and the classifier's own cost: 1 of 64 lean records timed on their own tick, outside the admission's
  // timed window (the c1 line's adm_ns / ref_ns stay the gates')
  uint64_t gt_rej = 0, gt_ns = 0, gt_timed = 0;
};
// The previous admitted G record (the run the next one would continue).
struct GPrev {
  bool valid = false;
  size_t end = 0;           // its assembly index + 1 (where the next record must be retained to be the tail)
  GroupKey key{};
  BindKey bind{};
  NdpDraw d{};
  const void* lighting = nullptr;
};
// One admitted G record's census step (after the real writer stamped its expansion). `asm_size` = the assembly frame's
// length before its expansion was retained; `member` = stamped q >= 1; `placed` = stamped at all; `serial_ok` = ring
// constants of the worker's current ring serial.
inline void GCensusAdmitted(GCensusW& c, GPrev& p, const NdpDraw& d, const GroupKey& key, const BindKey& bind,
                            const void* lighting, size_t asm_size, bool placed, bool member, bool serial_ok,
                            uint32_t triangle_list) {
  ++c.adm;
  if (member) ++c.mem;
  if (!serial_ok) ++c.serial_x;
  const bool tail = p.valid && p.end == asm_size;
  if (member && !tail) ++c.nontail;
  if (member && (!p.valid || !(p.bind == bind))) ++c.texset_new;
  if (tail && p.key == key) {
    if (!placed) ++c.nolink_run;
    if (lighting == p.lighting && CanMerge(p.d, p.d.start + p.d.count, p.d.count, 1, d, triangle_list)) ++c.dipm;
  }
  p.valid = true;
  p.end = asm_size + 1;
  p.key = key;
  p.bind = bind;
  p.d = d;
  p.lighting = lighting;
}

// ---- S2 recorder census (recorder; reset after each line) ----
struct GCensusR {
  uint64_t frames = 0;                    // recorded frames with the G class latched
  uint64_t nq_frames = 0;                 // ... not quiet
  std::array<uint64_t, kNqCount> noquiet{};  // ... by first reason (QuietReason)
  uint64_t g_draws = 0;                   // SceneToGBuffer DIP commands recorded
  uint64_t g_draws_nq = 0;                // ... on frames that are not quiet
  uint64_t g_draws_due = 0;               // ... while a frame-wide kSlowDue term held (f2_need_t1, tail armed)
  // S2b: the draws the recorder's NdClassifyDraw took as G-buffer in the feed (the target-set class, next to the
  // phase's g_draws), and the worker's marked expansions it checked (xcls_*: see LiveGR)
  uint64_t gb_draws = 0;
};


// ---- S2: the worker's live G path (bit 16384 latched with 1024 | 8192) ----
// Why an admitted G record that passed the live gates is NOT a native (it is expanded as a group's opener instead, so
// the real writer links / places it as today and no merge is lost). The first that holds is counted.
enum LiveGRefuse : uint8_t {
  kLgGOk,
  kLgGWriter,  // no A-full writer state yet, or the record's lane facts could not be made (LaneRecordFill)
  kLgGList,    // not cur_ok: no (VS, PS) list of the facts' register count, no VS / PS bank, or not A-full X
  kLgGHead,    // link false: a run head is never a native (it opens the group)
  kLgGPlace,   // linked but the writer would not place it (the window ring segment is full)
  kLgGSerial,  // no ring constants of the worker's current ring serial: the native's stamp could not be its eye serial
  kLgGJoin,    // not the open G group's tail, another GroupKey, or the group's list is full (Decide said open)
  kLgGMerge,   // the old loop would DIP-merge it with the previous G record (kept expanded: the old merge stays)
  kLgGCount
};
inline constexpr std::array<const char*, kLgGCount> kLgGNames{"ok",    "writer", "list", "head",
                                                              "place", "serial", "join", "merge"};
// The G decision of one record that passed the live gates (quest/ndp/ndp.inc NdpLiveDecideG): the record-made writer
// decision's results, the record's ring serial test, the group's Decide and the DIP-merge test. kLgGOk = a native
// (behind the open G group's carrier: kJoinFirst makes it); anything else = an opener (expanded).
struct GDecideIn {
  bool writer = true;      // the A-full writer state exists and the record's lane facts were made
  bool cur_ok = false;     // a list of the facts' register count and the banks (A-full X)
  bool link = false;       // it continues the writer's previous draw
  bool placed = false;     // the writer's step would place it
  bool serial_ok = false;  // ring constants of the worker's current ring serial (vs_off != 0)
  Join join = kJoinOpen;   // Decide on the open G group (kJoinOpen when the open group is no G group)
  bool merge = false;      // the old loop would DIP-merge it with the group's previous G record
};
constexpr uint8_t GRefuseOf(const GDecideIn& in) {
  return !in.writer               ? uint8_t(kLgGWriter)
         : !in.cur_ok             ? uint8_t(kLgGList)
         : !in.link               ? uint8_t(kLgGHead)
         : !in.placed             ? uint8_t(kLgGPlace)
         : !in.serial_ok          ? uint8_t(kLgGSerial)
         : in.join == kJoinOpen   ? uint8_t(kLgGJoin)
         : in.merge               ? uint8_t(kLgGMerge)
                                  : uint8_t(kLgGOk);
}

// A native G draw that the recorder sends through the whole old loop body with its record view (S2a: every one; past
// the golden c1live-r slow[] array, as kSlowBind).
inline constexpr uint8_t kSlowG = kSlowCount + 1;
static_assert(kSlowG != kSlowBind && kSlowG > kSlowCount);

// The worker's G window (render worker; reset after each line).
struct LiveGW {
  uint64_t frames = 0;                       // assembly frames with LiveGOn latched whose atlas latch was live
  std::array<uint64_t, kGfCount> fb{};       // ... by G latch result (kGfLive: G live)
  uint64_t cg_off = 0;                       // G-live frames with gta4_quest_c_g bit 1 clear (no native)
  uint64_t natives = 0, openers = 0, carriers = 0;
  uint64_t heads = 0, members = 0;           // natives the writer stamped at q 0 (a chunk start) / q >= 1
  std::array<uint64_t, kLgCount> gate{};     // the live gates (ndp_live.h LiveGateOf) refused an admitted G record
  std::array<uint64_t, kLgGCount> why{};     // decided but not a native (an opener)
  uint64_t tex_natives = 0, ps_natives = 0;  // natives with kFlagTexBind / a pixel shader
  uint64_t prot = 0, prot_chk = 0, prot_bad = 0;  // texsets protected; mirrored records' protection check (must 0)
  uint64_t nowin = 0;                        // natives the writer could not place (its early returns): unstamped
  uint64_t nat_timed = 0, nat_ns = 0;        // 1 of 64: decision + carrier + append + record write
  uint64_t w_rec_timed = 0, w_rec_ns = 0;    // 1 of 64: NdAfRecordWrite alone
  // must-zero
  uint64_t lost = 0;           // admitted G records of G-live frames whose expansion failed (a DEAD resource)
  uint64_t list_mismatch = 0;  // a native's list is not the writer's previous list at its write (the link's premise)
  uint64_t step_x = 0;         // the write's step differs from the decision's (nothing may move the cursor between)
  bool AnyMustZero() const { return lost || list_mismatch || step_x || prot_bad; }
};
// The recorder's G window (reset after each line).
struct LiveGR {
  uint64_t frames = 0;                       // recorded frames with LiveGOn latched
  uint64_t carriers = 0, natives = 0;        // G carriers / their natives reached
  uint64_t slowg = 0;                        // natives sent through the old body with their view (kSlowG)
  uint64_t fed = 0;                          // ... fed to the A-full title-order block feed (NdAfBlockBeforeNative)
  uint64_t ring_fb = 0;                      // natives whose ring copy is not this recording's (fresh versions)
  uint64_t holders = 0;                      // binding holders built at G carriers (PFT)
  std::array<uint64_t, kHpCount> hold_path{};
  uint64_t holder_timed = 0, holder_ns = 0, holder_natives = 0;  // 1 of 4 G carriers: holder build + walk visits
  uint64_t slowg_timed = 0, slowg_ns = 0;    // 1 of 16 kSlowG old-body iterations (not c1live-r rec_ns_slow)
  // must-zero
  uint64_t stale = 0;                        // a native's arena slot was reopened (a lifetime violation)
  uint64_t fail_hold = 0, tex_fail = 0;      // a native without a binding source / whose source failed its walk
  uint64_t fail_opener = 0;                  // a G native dropped: its opener is not a recorded DIP
  uint64_t lite_fb = 0;                      // G carriers of frames recorded without the NdCmdLite view (the plans'
                                             // old builders do not see the natives before S2)
  // S2b (the worker's target-set class against the recorder's NdClassifyDraw, in the feed): every G native's view
  // fed (cls_chk) that NdClassifyDraw did not take as G-buffer (cls_bad); the marked expansions (1 of 8 and every G
  // opener) checked (xcls_chk), the worker said G and the recorder not (xcls_wg) or the reverse (xcls_rg).
  uint64_t cls_chk = 0, cls_bad = 0, xcls_chk = 0, xcls_wg = 0, xcls_rg = 0;
  bool AnyMustZero() const { return stale || fail_hold || tex_fail || fail_opener || lite_fb || cls_bad || xcls_wg || xcls_rg; }
};
// The PFT side of one recorded frame's G carriers (zeroed at each PFT entry, added after the window step: the cached
// backend's replay counts once, as quest_ndp::PftCounts).
struct PftGCounts {
  uint64_t holders = 0;
  std::array<uint64_t, kHpCount> hold_path{};
  uint64_t holder_timed = 0, holder_ns = 0, holder_natives = 0;
  void AddTo(LiveGR& r) const {
    r.holders += holders;
    for (size_t i = 0; i < kHpCount; ++i) r.hold_path[i] += hold_path[i];
    r.holder_timed += holder_timed;
    r.holder_ns += holder_ns;
    r.holder_natives += holder_natives;
  }
};

// Window verdicts: OFF (16384 not latched with 1024 | 8192: census only), G_W_FAIL / G_R_FAIL (a must-zero), G_W_OK /
// G_R_OK (natives appended / reached), G_W_IDLE / G_R_IDLE.
inline const char* LiveGWVerdict(const LiveGW& w, uint32_t bits) {
  if (!LiveGOn(bits)) return "OFF";
  if (w.AnyMustZero()) return "G_W_FAIL";
  return w.natives ? "G_W_OK" : "G_W_IDLE";
}
inline const char* LiveGRVerdict(const LiveGR& r, uint32_t bits) {
  if (!LiveGOn(bits)) return "OFF";
  if (r.AnyMustZero()) return "G_R_FAIL";
  return r.natives ? "G_R_OK" : "G_R_IDLE";
}

// ---- the c1g lines (their own: the c1 / c1live-w / c1live-r / c1tex / c1sh formats are golden). One per ~5 s window
// and thread, logged while the G class is admitted (census) or 16384 is latched with 1024 | 8192 (live). Keys parsed
// by quest/tools/m49/run_validate.py (parse_c_g / check_c_g) and c_summary.py; goldens in ndp_g_tests.cpp. ----
// Worker: the S2 census (per assembly frame with the G class), then the live G part (per G-live frame).
inline std::string GLineW(const GCensusW& c, const LiveGW& w, uint32_t bits, uint32_t c_g) {
  const double f = c.frames ? double(c.frames) : 1.0;
  const double live = w.fb[kGfLive] ? double(w.fb[kGfLive]) : 1.0;
  char buf[3072];
  size_t n = 0;
  const auto put = [&](const char* fmt, auto... args) {
    if (n >= sizeof(buf)) return;
    const int k = std::snprintf(buf + n, sizeof(buf) - n, fmt, args...);
    if (k > 0) n = (n + size_t(k) < sizeof(buf)) ? n + size_t(k) : sizeof(buf) - 1;
  };
  const auto avg = [](uint64_t ns, uint64_t k) { return k ? double(ns) / double(k) : 0.0; };
  put("GTA4C c1g side=w b=%u g=%u frames=%llu adm_pf=%.1f mem_pf=%.1f memfail[", bits, c_g,
      (unsigned long long)c.frames, double(c.adm) / f, double(c.mem) / f);
  for (size_t i = kAdmMat; i < kAdmCount; ++i) put("%s%s", i > kAdmMat ? "," : "", kAdmNames[i]);
  put("%s", "]=");
  for (size_t i = kAdmMat; i < kAdmCount; ++i) put("%s%.2f", i > kAdmMat ? "," : "", double(c.memfail[i]) / f);
  put(" memfail_pre_pf=%.2f nontail_pf=%.2f nolink_run_pf=%.2f dipm_pf=%.2f texset_new_pf=%.2f serial_x_pf=%.2f",
      double(c.memfail[kAdmFrame] + c.memfail[kAdmRec] + c.memfail[kAdmPre]) / f, double(c.nontail) / f,
      double(c.nolink_run) / f, double(c.dipm) / f, double(c.texset_new) / f, double(c.serial_x) / f);
  put(" g_exp_ns=%.0f g_exp_timed=%llu", avg(c.exp_ns, c.exp_timed), (unsigned long long)c.exp_timed);
  // S2b: the phase class and the target-set class side by side
  put(" ph_pf=%.1f tg_pf=%.1f both_pf=%.1f tg_mem_pf=%.1f tg_adm_pf=%.1f gt_draws_pf=%.1f gt_unk_pf=%.2f "
      "gt_closed=%llu gt_sets_pf=%.2f gt_why[",
      double(c.ph) / f, double(c.tg) / f, double(c.both) / f, double(c.tg_mem) / f, double(c.tg_adm) / f,
      double(c.gt_draws) / f, double(c.gt_unk) / f, (unsigned long long)c.gt_closed, double(c.gt_sets) / f);
  static constexpr const char* kGtWhyNames[kGtWhyCount] = {"yes", "lighting", "closed", "foreign", "no"};
  for (size_t i = 0; i < kGtWhyCount; ++i) put("%s%s", i ? "," : "", kGtWhyNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kGtWhyCount; ++i) put("%s%.1f", i ? "," : "", double(c.gt_why[i]) / f);
  put(" gt_memo=%.3f", c.memo_hit + c.memo_miss ? double(c.memo_hit) / double(c.memo_hit + c.memo_miss) : 0.0);
  put(" gt_rej_pf=%.2f gt_ns=%.0f gt_timed=%llu", double(c.gt_rej) / f, avg(c.gt_ns, c.gt_timed),
      (unsigned long long)c.gt_timed);
  put(" live_frames=%llu g_live=%llu fb_g[", (unsigned long long)w.frames, (unsigned long long)w.fb[kGfLive]);
  for (size_t i = 1; i < kGfCount; ++i) put("%s%s", i > 1 ? "," : "", kGfNames[i]);
  put("%s", "]=");
  for (size_t i = 1; i < kGfCount; ++i) put("%s%llu", i > 1 ? "," : "", (unsigned long long)w.fb[i]);
  put(" cg_off=%llu natives_pf=%.1f openers_pf=%.2f carriers_pf=%.2f heads_pf=%.2f members_pf=%.1f gate[",
      (unsigned long long)w.cg_off, double(w.natives) / live, double(w.openers) / live, double(w.carriers) / live,
      double(w.heads) / live, double(w.members) / live);
  for (size_t i = 1; i < kLgCount; ++i) put("%s%s", i > 1 ? "," : "", kLgNames[i]);
  put("%s", "]=");
  for (size_t i = 1; i < kLgCount; ++i) put("%s%.2f", i > 1 ? "," : "", double(w.gate[i]) / live);
  put("%s", " why[");
  for (size_t i = 1; i < kLgGCount; ++i) put("%s%s", i > 1 ? "," : "", kLgGNames[i]);
  put("%s", "]=");
  for (size_t i = 1; i < kLgGCount; ++i) put("%s%.2f", i > 1 ? "," : "", double(w.why[i]) / live);
  put(" tex_natives_pf=%.1f ps_natives_pf=%.1f prot=%llu prot_chk=%llu nowin=%llu nat_ns=%.0f nat_timed=%llu "
      "w_rec_ns=%.0f w_rec_timed=%llu",
      double(w.tex_natives) / live, double(w.ps_natives) / live, (unsigned long long)w.prot,
      (unsigned long long)w.prot_chk, (unsigned long long)w.nowin, avg(w.nat_ns, w.nat_timed),
      (unsigned long long)w.nat_timed, avg(w.w_rec_ns, w.w_rec_timed), (unsigned long long)w.w_rec_timed);
  put(" lost=%llu prot_bad=%llu list_mismatch=%llu step_x=%llu verdict=%s", (unsigned long long)w.lost,
      (unsigned long long)w.prot_bad, (unsigned long long)w.list_mismatch, (unsigned long long)w.step_x,
      LiveGWVerdict(w, bits));
  return std::string(buf, n);
}
// Recorder: the S2 census (per recorded frame with the G class), then the live G part (per frame with LiveGOn).
inline std::string GLineR(const GCensusR& c, const LiveGR& r, uint32_t bits) {
  const double f = c.frames ? double(c.frames) : 1.0;
  const double lf = r.frames ? double(r.frames) : 1.0;
  char buf[1536];
  size_t n = 0;
  const auto put = [&](const char* fmt, auto... args) {
    if (n >= sizeof(buf)) return;
    const int k = std::snprintf(buf + n, sizeof(buf) - n, fmt, args...);
    if (k > 0) n = (n + size_t(k) < sizeof(buf)) ? n + size_t(k) : sizeof(buf) - 1;
  };
  put("GTA4C c1g side=r b=%u frames=%llu nq_frames=%llu noquiet[", bits, (unsigned long long)c.frames,
      (unsigned long long)c.nq_frames);
  for (size_t i = 0; i < kNqCount; ++i) put("%s%s", i ? "," : "", kNqNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kNqCount; ++i) put("%s%llu", i ? "," : "", (unsigned long long)c.noquiet[i]);
  put(" g_draws_pf=%.1f g_draws_nq_pf=%.1f g_draws_due_pf=%.1f gb_draws_pf=%.1f", double(c.g_draws) / f,
      double(c.g_draws_nq) / f, double(c.g_draws_due) / f, double(c.gb_draws) / f);
  put(" live_frames=%llu carriers_pf=%.2f natives_pf=%.1f slowg_pf=%.1f slowg_share=%.3f fed_pf=%.1f ring_fb=%llu",
      (unsigned long long)r.frames, double(r.carriers) / lf, double(r.natives) / lf, double(r.slowg) / lf,
      r.natives ? double(r.slowg) / double(r.natives) : 0.0, double(r.fed) / lf, (unsigned long long)r.ring_fb);
  put(" slowg_ns=%.0f slowg_timed=%llu", r.slowg_timed ? double(r.slowg_ns) / double(r.slowg_timed) : 0.0,
      (unsigned long long)r.slowg_timed);
  put(" holders_pf=%.2f holders_pn=%.3f hold[", double(r.holders) / lf,
      r.natives ? double(r.holders) / double(r.natives) : 0.0);
  for (size_t i = 0; i < kHpCount; ++i) put("%s%s", i ? "," : "", kHpNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kHpCount; ++i) put("%s%llu", i ? "," : "", (unsigned long long)r.hold_path[i]);
  put(" holder_ns_pn=%.0f holder_timed=%llu stale=%llu fail_hold=%llu tex_fail=%llu fail_opener=%llu lite_fb=%llu",
      r.holder_natives ? double(r.holder_ns) / double(r.holder_natives) : 0.0, (unsigned long long)r.holder_timed,
      (unsigned long long)r.stale, (unsigned long long)r.fail_hold, (unsigned long long)r.tex_fail,
      (unsigned long long)r.fail_opener, (unsigned long long)r.lite_fb);
  put(" cls_chk=%llu cls_bad=%llu xcls_chk=%llu xcls_wg=%llu xcls_rg=%llu verdict=%s", (unsigned long long)r.cls_chk,
      (unsigned long long)r.cls_bad, (unsigned long long)r.xcls_chk, (unsigned long long)r.xcls_wg,
      (unsigned long long)r.xcls_rg, LiveGRVerdict(r, bits));
  return std::string(buf, n);
}

// ---- S2: the O-CL-G sampling, the record-window checks and their controls ----
inline constexpr uint32_t kNcAfRec = 4;        // gta4_quest_c_ocl_nc 4: the G record-window control (LiveGOn only)
inline constexpr uint32_t kOclGBudget = 2;     // G groups mirrored per armed live frame (its own budget: ndp.inc)
inline constexpr uint32_t kOclGRunMax = 8;     // a run sample's G groups (gta4_quest_c_oclg_run 1)
inline constexpr uint32_t kGBytesEvery = 16;   // check frames: 1 of 16 G placements has its window bytes compared
// gta4_quest_c_ocl_cls: which class an armed frame's sample budget serves (0 both, 1 atlas only, 2 G only); without
// LiveGOn the atlas budget is never restricted (every value without 16384 samples exactly as before).
constexpr bool OclClsAtlas(uint32_t ocl_cls, uint32_t bits) { return !LiveGOn(bits) || ocl_cls != 2u; }
constexpr bool OclClsG(uint32_t ocl_cls, uint32_t bits) { return LiveGOn(bits) && ocl_cls != 1u; }
// Whether a live frame is a G check frame (gta4_quest_c_g_check N: every N-th G-live frame; 0 never).
constexpr bool GCheckFrame(uint64_t g_live_n, uint32_t n) { return n != 0 && (g_live_n % n) == 0; }
// The record facts (NdpLiveDecideG's) against the mirrored expansion's (NdFactsOf with its hashes, on the worker): every
// NdDrawFacts field but texset / isolated / page -- lane_writer.inc's rfx rule (NdFactsSame on copies with those three
// zeroed; before, the NdCmd mask fields, refuse and shared_rest / shared_bytes_rest were not compared). shared_rest /
// shared_bytes_rest are 0 on both sides here (set only by the caller of a link test, on its copies:
// LaneRecordLinkList). `Facts` = NdDrawFacts or a test double with the same fields. Returns a bit per differing field
// group (0 = equal): 1 kind, 2 range, 4 target / core / ref, 8 shaders, 16 family / registers, 32 the NdCmd masks (R7's
// record-made masks against the expansion's mask chain), 64 refuse / shared rest.
template <class Facts>
uint32_t GFactsDiff(const Facts& a, const Facts& b) {
  uint32_t d = 0;
  if (a.ok != b.ok || a.indexed != b.indexed || a.host_list != b.host_list || a.restart != b.restart ||
      a.index32 != b.index32 || a.prim != b.prim)
    d |= 1u;
  if (a.start != b.start || a.count != b.count || a.base_vertex != b.base_vertex) d |= 2u;
  if (a.target != b.target || a.core != b.core || a.ref != b.ref) d |= 4u;
  if (a.vs_hash != b.vs_hash || a.ps_hash != b.ps_hash || a.vs_read != b.vs_read || a.ps_read != b.ps_read) d |= 8u;
  if (a.family != b.family || a.afx_refuse != b.afx_refuse || a.regs != b.regs || a.l_ps != b.l_ps ||
      a.l_sh != b.l_sh || a.v_ps != b.v_ps || a.ps_dynamic != b.ps_dynamic)
    d |= 16u;
  if (a.vs_changed != b.vs_changed || a.ps_changed != b.ps_changed || a.vs_dirty != b.vs_dirty ||
      a.ps_dirty != b.ps_dirty || a.mask_flags != b.mask_flags)
    d |= 32u;
  if (a.refuse != b.refuse || a.shared_rest != b.shared_rest || a.shared_bytes_rest != b.shared_bytes_rest) d |= 64u;
  return d;
}
// The O-CL-G sample spread: an armed frame passes over this many G openers before its budget opens, so the samples
// rotate over the frame instead of always taking its first G groups: `prev_openers` (the previous assembly frame's G
// openers) times the armed frame's eighth (0..7 of 8). A frame with fewer openers than that takes no sample (armed -
// samples; never a pass).
inline constexpr uint32_t kOclGSpread = 8;
constexpr uint32_t GOclSkip(uint64_t armed_n, uint32_t prev_openers) {
  return uint32_t((uint64_t(prev_openers) * (armed_n % kOclGSpread)) / kOclGSpread);
}
// ----: walk coverage -- heads before the opener ----
// A G opener is a record the worker refused (GRefuseOf, in the order writer, list, head, place, serial, join, merge).
// kLgGWriter / kLgGList / kLgGHead openers do not link to the draw before them (no writer state / not A-full X / link
// false: the recorder's look-ahead, NdRunLinkFail with the same items 1-5, stops there too), so such an opener always
// heads the walk over its carrier. The later kinds all have link == true:
//   kLgGPlace  linked but never stamped: the writer's window ring segment is full (NdAfWorkerStep: the open fails, and no
//              later draw of this ring serial opens a window either), so a look-ahead that reaches it stops (stop=window)
//              -- nothing takes it, and it heads no window;
//   kLgGSerial linked and placed (stamped like any expanded draw; the look-ahead's link items do not read the ring
//              serial), whatever Decide said;
//   kLgGJoin   linked and placed; Decide opened a group because a marker / command was retained in between (the
//              census' nontail, equal to why[join] on the device), or another key / a full list;
//   kLgGMerge  linked and placed; it joins the open group but would DIP-merge with its last G record: with kJoinFirst
//              that record is the group's opener, retained right before it (no carrier yet).
// A run headed before a serial / join / merge opener can take it and walk its natives -- a walk whose head precedes its
// first carrier's opener -- but only when the writer's predecessor P (the first command before the opener that is not a
// marker: GPredOf) is an expanded draw on the opener's targets. When P is a native (a G carrier right before: a join
// after the previous G group's carrier, a merge with kJoinNext) the recorder's span start stops at that carrier
// (NdpOclGKindOf: kGkCarrier, or kGkBreak for an unsampled one), lo == the opener, and GWalkSpanStop cuts every earlier
// head: such a sample can never be 'before' (the 2nd carrier of a multi-carrier walk at most). Stage C cleared the
// writer's prev_ok before a budget sample's first opener, which made that opener a writer head and erased exactly these
// walks from every sample (px_wbefore 0). On a walk-sample config the span (GWalkSpanStart) holds the draws a walk can
// reach the opener from and GWalkSpanStop keeps every other run out of it, so the sample keeps the writer's link
// (GOclKeepLink, after GWalkOn below): a run headed inside the span may take the opener (production arm, S taken:
// GWalkSampleAct), B replays the whole span on the old path. Off it (no walk stage / gta4_quest_c_oclg_walk 0) the
// opener is a writer head as in stage C.
// The writer predecessor's kind (GPredOf, the worker at the opener's decision; logged per sample: c1g-ocl side=w
// lpred[], side=px pred=): `draw` an expanded draw on the opener's targets (reachable), `other` an expanded draw on other
// targets, `mirror` a mirrored expansion (a sampled group's), `native` a G carrier (P is one of its natives), `break` a
// command that ends every run, `none` nothing before it inside the span bounds (frame start, the previous sample's span
// end, kGWalkBack markers).
enum GPred : uint8_t { kGpDraw, kGpOther, kGpMirror, kGpNative, kGpBreak, kGpNone, kGpCount };
inline constexpr std::array<const char*, kGpCount> kGpNames{"draw", "other", "mirror", "native", "break", "none"};
// An opener kind with link == true (place, serial, join, merge), and of those the kinds a run headed before can take.
constexpr bool GOclLinks(uint8_t why) { return why >= kLgGPlace && why < kLgGCount; }
constexpr bool GOclTakeable(uint8_t why) { return why == kLgGSerial || why == kLgGJoin || why == kLgGMerge; }
// A reachable first opener: a takeable kind whose predecessor is an expanded draw on its targets -- the only samples
// that can hold a walk headed before their first opener (px_wbefore; c1g-ocl side=w reach / reach_nat).
constexpr bool GOclReach(uint8_t why, uint8_t pred) { return GOclTakeable(why) && pred == kGpDraw; }
// The join bias: on every kOclGJoinEvery-th armed frame of a keep-link config a reachable opener (GOclReach: in practice
// a join-type one -- why[serial] and why[merge] were 0 on the device) is sampled at once, while the spread (GOclSkip)
// still passes openers over -- join openers are ~0.23 % of the device's G openers (0.1-0.8 % per window), so the spread
// alone samples one about every 440 samples. Other armed frames sample exactly as before.
inline constexpr uint32_t kOclGJoinEvery = 2;
constexpr bool GOclJoinBias(bool keep_link, uint64_t armed_n) {
  return keep_link && armed_n % kOclGJoinEvery == kOclGJoinEvery - 1;
}
// Whether the budget samples this opener now (else the spread passes it over: skip_left counts down). `pred` is the
// opener's GPredOf (kGpCount when not computed: the bias never takes such an opener).
constexpr bool GOclTakeNow(uint32_t skip_left, bool join_bias, uint8_t why, uint8_t pred) {
  return !skip_left || (join_bias && GOclReach(why, pred));
}
// A walk's head position (NdpWalkEnd, c1g-walk wpos[own,pre]): `own` = the head is the opener of the first carrier whose
// natives it drew (the command right before the carrier: a carrier is retained right behind its opener), `pre` = the
// head lies before that opener (the opener was one of its command members). `behind` = natives drawn at carriers whose
// opener is not the head (a pre walk's all, a multi-carrier walk's 2nd and later carriers'), `pre_nat` = a pre walk's.
// `indices` / `n_native`: the walk's proven items (nd_af_head.h NdAfHeadWalkItemsResult); pos kGwpCount = no native.
enum GWalkPos : uint8_t { kGwpOwn, kGwpPre, kGwpCount };
inline constexpr std::array<const char*, kGwpCount> kGwpNames{"own", "pre"};
struct GWalkPosOut {
  uint8_t pos = kGwpCount;
  uint32_t behind = 0, pre_nat = 0;
};
inline GWalkPosOut GWalkHeadPos(size_t head, const size_t* indices, const uint32_t* n_native, size_t count) {
  GWalkPosOut o;
  uint32_t all = 0;
  for (size_t i = 0; i < count; ++i) {
    if (!n_native[i]) continue;
    if (o.pos == kGwpCount) o.pos = head + 1 < indices[i] ? kGwpPre : kGwpOwn;
    all += n_native[i];
    if (indices[i] != head + 1) o.behind += n_native[i];
  }
  if (o.pos == kGwpPre) o.pre_nat = all;
  return o;
}
// The decision fields the decision check compares (LaneCompareDecisions' link / head / offset / q).
struct GDec {
  bool link = false, placed = false, head = false;
  uint64_t start = 0;
  uint32_t q = 0;
  bool operator==(const GDec&) const = default;
};
// The comparator control: one field rotated (link / head / offset / q).
inline GDec GDecFlip(GDec d, uint32_t rot) {
  switch (rot % 4u) {
    case 0: d.link = !d.link; break;
    case 1: d.head = !d.head; break;
    case 2: d.start ^= 64ull; break;
    default: d.q ^= 1u; break;
  }
  return d;
}
// The worker side of the O-CL-G samples and checks (render worker; reset after each line): the c1g-ocl side=w line.
struct GOclW {
  uint64_t frames = 0, armed = 0;            // G-live frames; ... with the O-CL bit armed for a G sample
  uint64_t samples = 0, run_samples = 0;     // sampled openers (a run sample counts once) / run samples
  uint64_t groups = 0, run_groups = 0;       // mirrored G groups / ... inside run samples
  uint64_t mirror_natives = 0;               // natives of mirrored groups (each also expanded behind the carrier)
  // mirrored G carriers retained (groups that got a native: the recorder's sampled carriers must match), samples that
  // reached one (the samples floor's count: a sampled opener whose group got no native is no sample), and the G openers
  // passed over by the spread (GOclSkip) before the budget opened
  uint64_t carriers = 0, samples_nat = 0, skipped = 0;
  // samples whose first opener the worker refused kLgGJoin, ... that reached a mirrored carrier, samples the join bias
  // took while the spread still passed openers over (GOclTakeNow), and samples whose first opener kept the writer's
  // link (GOclKeepLink: walk-sample config; else prev_ok is cleared before its expansion, stage C). All four are
  // counted where `samples` is (NdpLiveAfterRetain; on a walk-sample lap kept == samples exactly).
  uint64_t join = 0, join_nat = 0, join_early = 0, kept = 0;
  // samples whose first opener links (GOclLinks: place / serial / join / merge) by its writer predecessor's kind
  // (GPredOf), samples at a reachable first opener (GOclReach: a walk headed before it is possible), ... that reached
  // a mirrored carrier -- px_wvbefore 0 with wpos[pre] > 0 is the samples missing the population only when reach_nat
  // is 0
  std::array<uint64_t, kGpCount> lpred{};
  uint64_t reach = 0, reach_nat = 0;
  uint64_t chk_frames = 0;                   // G check frames (gta4_quest_c_g_check)
  uint64_t bytes_chk = 0, bytes_bad = 0;     // placements whose window bytes were compared / differed (must 0)
  uint64_t nc_shift = 0, nc_vac = 0;         // kNcAfRec: natives written from the shifted VS bank / bank unchanged
  uint64_t nc_chk = 0, nc_trip = 0;          // ... injected placements bytes-checked / whose bytes differed (all must)
  uint64_t wd_chk = 0, wd_bad = 0;           // the decision check on mirror natives (must 0)
  uint64_t wd_ctl = 0, wd_ctl_trip = 0;      // its comparator control (must trip on every one)
  uint64_t rfx_chk = 0, rfx_bad = 0;         // record facts vs the mirrored expansion's (must 0)
  uint64_t neg_inj = 0, neg_trip = 0, neg_vac = 0;  // gta4_quest_c_g_check_neg 1 / 2 (comparator / input control)
  uint64_t prot_chk = 0, prot_bad = 0;       // the mirrored native's protection set vs its expansion's (must 0)
  bool AnyMustZero() const { return bytes_bad || wd_bad || rfx_bad || prot_bad; }
};
// The recorder side: sampled G carriers in the production arm (gta4_quest_c_oclg_alt 1: the natives drawn, the mirrored
// expansions skipped) or the identity arm (0: the mirrors drawn on the old path, the natives skipped).
// S2 pixels (quest/ndp/ndp_g_oracle.inc): why a G sample took no pixel verdict (counted per sample, never a pass). At S
// (the sample's first opener, its draw hook): mode (not quiet), objects (the latch / twins / compare objects /
// timestamps), pending (the previous sample's result not read yet), tripped (the session's GPU time trip), second (a
// second sample this frame), scope (the opener's scope not open on its own target, a pending clear, an N2-CLR
// re-begin), target (O-G's target rules: RT0..RT2 + depth-stencil of the eye G-buffer, formats), diag (a diagnostic
// draw), probe (an R7 / E9 / cull probe frame), multiview / dead (NdScopeInfo), planned (a due index / pointer hook of
// the frame inside the span), big (entries over the cap), live_in_a (the opener never reached its draw: head-skipped /
// dropped), nonat (the sample has no mirrored native). At V: merged (A drew past the span), live_out (proven A-full
// members left for after the span), span (a non-draw command that is no marker, or an unsampled carrier, inside the
// span), lost (a draw of the span not covered exactly once by A: a native / mirror never recorded), no_v (the frame
// ended first), rename (a real image changed between S and V), replay (B failed to record a draw), no_draws, views (a
// real view failed). In A: member (a draw of the span whose target -- A's or B's -- is not the sample's G-buffer: O-G's
// member predicate, GMember; B maps slot i to twin RT i). At the readback: mono (no right-eye twin views: never a
// both-eye verdict), lost_rb (the slot never completed).
enum GPx : uint8_t {
  kGxMode, kGxObjects, kGxPending, kGxTripped, kGxSecond, kGxScope, kGxTarget, kGxDiag, kGxProbe, kGxMultiview,
  kGxDead, kGxPlanned, kGxBig, kGxLiveInA, kGxNoNat, kGxMerged, kGxLiveOut, kGxSpan, kGxLost, kGxNoV, kGxRename,
  kGxReplay, kGxNoDraws, kGxViews, kGxMember, kGxMono, kGxLostRb, kGxCount
};
inline constexpr std::array<const char*, kGxCount> kGxNames{
    "mode", "objects", "pending", "tripped", "second", "scope", "target", "diag", "probe", "multiview", "dead",
    "planned", "big", "live_in_a", "nonat", "merged", "live_out", "span", "lost", "no_v", "rename", "replay",
    "no_draws", "views", "member", "mono", "lost_rb"};
// The sample's pixel control (one per sample; never measured): none, drop (B leaves the sampled natives' mirrors out --
// all of them with gta4_quest_c_ocl_nc 1, the one with the most indices with 0: B-only, the visible frame untouched),
// NC-T (ocl_nc 1 only: the visible production path gives every eligible textured native the opener's binding fields; a
// sample frame's picture only; with ocl_nc 0 every sample is a drop sample), kNcAfRec (ocl_nc 4: the worker wrote the
// sampled natives' VS records from the shifted bank; a kSlowG native never reads its window, so in S2a every such
// sample is vacuous by construction; a DIFF falsifies that -- run_validate fails the lap).
enum GCtl : uint8_t { kGcNone, kGcDrop, kGcNct, kGcNcAf, kGcNew };  // [rc~] enum GCtl : uint8_t { kGcNone, kGcDrop, kGcNct, kGcNcAf };
// (RC-P1: kGcNew = kNcGNew, gta4_quest_c_ocl_nc 7 -- a B-only drop of one new-path native, quest/ndp/ndp_rc.h
// NewVictimOf; queried in B2 like the drop control's victims)
// One eye's compare words (nd_og_compare.comp): exact = the whole eye compared (px == W * H) and no pixel differs.
enum GEye : uint8_t { kGeExact, kGeDiff, kGeInvalid };
constexpr GEye GEyeVerdict(uint32_t px, uint32_t expected, uint32_t diff_any) {
  return !expected || px != expected ? kGeInvalid : diff_any ? kGeDiff : kGeExact;
}
// A sample's verdict over its compared eyes (bit 0 left, bit 1 right): INVALID if any eye is, DIFF if any differs.
constexpr GEye GSampleVerdict(GEye left, GEye right, uint32_t eyes) {
  const GEye l = (eyes & 1u) ? left : kGeExact, r = (eyes & 2u) ? right : kGeExact;
  return l == kGeInvalid || r == kGeInvalid ? kGeInvalid : l == kGeDiff || r == kGeDiff ? kGeDiff : kGeExact;
}
// The worker's O-CL-G sample book (one entry per sampled opener, in assembly order; it follows its frame like the
// native list): the span [opener, end) the recorder's S / V need -- a run sample's extent is known only to the worker.
inline constexpr uint8_t kGsRun = 1, kGsNc = 2;
struct GSample {
  uint32_t opener = 0;    // assembly position of the sample's first opener
  uint32_t end = 0;       // one past its last mirrored expansion (0: none yet)
  uint32_t carriers = 0;  // mirrored carriers of the sample
  uint32_t natives = 0;   // mirrored natives (each with its expansion behind its carrier)
  uint8_t flags = 0;      // kGsRun, kGsNc (4096 on the carriers)
  // the first opener's refusal (kLgG*) and its writer predecessor's kind (GPredOf on the worker; c1g-ocl side=px
  // okind= / pred=)
  uint8_t why = kLgGCount, pred = kGpCount;
};
inline void GSampleOpen(std::vector<GSample>& v, uint32_t opener_pos, uint8_t flags, uint8_t why = kLgGCount,
                        uint8_t pred = kGpCount) {
  GSample g;
  g.opener = opener_pos;
  g.flags = flags;
  g.why = why;
  g.pred = pred;
  v.push_back(g);
}
inline void GSampleCarrier(std::vector<GSample>& v) {
  if (!v.empty()) ++v.back().carriers;
}
inline void GSampleMirror(std::vector<GSample>& v, uint32_t expansion_pos) {
  if (v.empty()) return;
  ++v.back().natives;
  v.back().end = expansion_pos + 1;
}
// What V finds in the span [lo, hi) of the recorded frame, per command: a draw, a sampled carrier (its natives are A's
// draws of the mirrors behind it), a command without pixels on the span's images (a phase marker, ...), or a break (a
// clear / resolve / depth handoff / present / ..., or a carrier that is not the sample's).
enum GKind : uint8_t { kGkDraw, kGkCarrier, kGkQuiet, kGkBreak };
struct GCov {
  size_t index = 0;
  uint32_t count = 0;  // commands A recorded with this head (merged runs), 0: none
  bool recorded = false;
};
// V's coverage rule: every draw of the span is covered by exactly one recorded entry (a merged head covers its run),
// every entry lies inside the span, no break. kGxCount: covered; else kGxSpan / kGxMerged (an entry past hi) / kGxLost.
template <class KindOf, class Entries>
uint8_t GSpanCover(size_t lo, size_t hi, KindOf&& kind_of, const Entries& entries) {
  if (hi <= lo) return kGxSpan;
  std::vector<uint8_t> cov(hi - lo, 0);
  for (const GCov& e : entries) {
    if (e.index < lo || e.index >= hi) return kGxSpan;
    if (!e.recorded || !e.count) continue;
    if (e.index + e.count > hi) return kGxMerged;
    for (size_t i = e.index; i < e.index + e.count; ++i)
      if (++cov[i - lo] > 1) return kGxLost;
  }
  for (size_t i = lo; i < hi; ++i) {
    const uint8_t k = kind_of(i);
    if (k == kGkBreak) return kGxSpan;
    if (k == kGkDraw && cov[i - lo] != 1) return kGxLost;
    if (k != kGkDraw && cov[i - lo]) return kGxLost;
  }
  return kGxCount;
}
// A due of the frame (an index hook firing at `at`) or a pointer-keyed hook on command `at` inside the span [lo, hi]:
// the sample is refused `planned` (a due must not land between S and V).
constexpr bool GPlannedHit(size_t at, size_t lo, size_t hi) { return at != SIZE_MAX && at >= lo && at <= hi; }
// O-G's member predicate (nd_og_oracle.inc NdOgCheck) for every entry of an O-CL-G span: the draw renders into the
// sample's G-buffer exactly as B will replay it -- the real depth-stencil active, its extent and format, one sample, no
// temporal flag, no reflection / presenter, every active colour slot i < 3 holding real RT i in its format (B binds
// twin RT i for slot i and always the twin depth). `T` is NativeRenderingTarget (a host mock in the tests);
// `P` its surface pointer (width / height / format).
template <class T, class P>
constexpr bool GMember(const T& t, const P (&rt)[3], P ds) {
  if (!ds || !t.depth_stencil_attachment_active || t.depth_surface != ds || t.temporal_motion ||
      t.temporal_reactive || t.temporal_jitter || uint32_t(t.samples) != 1u || t.width != ds->width ||
      t.height != ds->height ||
      t.depth_format != ds->format || t.is_reflection || t.uses_presenter)
    return false;
  for (size_t i = 0; i < t.color_surfaces.size(); ++i) {
    if (!(t.color_attachment_mask & (1u << i))) continue;
    if (i >= 3 || !rt[i] || t.color_surfaces[i] != rt[i] || t.color_formats[i] != rt[i]->format) return false;
  }
  return true;
}
// every field of a target B's replay consumes (the views aside: B puts the twins' in) -- the surfaces and formats, the
// extent, the samples, the attachment and component write masks (the pipeline key's colour write mask, the blend write
// mask, the scope's attachments, the viewport), the depth binding, the composite shader flag. A production native's
// target against its mirror's (the old path's, resolved at the native's draw): unequal = tgt_b, a must-zero (B replays
// the mirror with the MIRROR's target, so a wrong native target shows in the pixels too).
template <class T>
constexpr bool GReplayTargetSame(const T& a, const T& b) {
  return a.color_surfaces == b.color_surfaces && a.color_formats == b.color_formats &&
         a.depth_surface == b.depth_surface && a.depth_format == b.depth_format && a.samples == b.samples &&
         a.guest_samples == b.guest_samples && a.width == b.width && a.height == b.height &&
         a.logical_width == b.logical_width && a.logical_height == b.logical_height &&
         a.color_attachment_mask == b.color_attachment_mask && a.color_write_mask == b.color_write_mask &&
         a.depth_stencil_attachment_active == b.depth_stencil_attachment_active &&
         a.is_reflection == b.is_reflection && a.uses_presenter == b.uses_presenter &&
         a.temporal_shader == b.temporal_shader;
}

// ---- (S2 integration of stages C + D): O-CL-G walk samples -- a sample's span opens at the head of the walk that
// reaches its opener (quest/ndp/ndp_g_oracle.inc) ----
// The span start (the recorder, after the frame's walk latch): from the sample's opener back over the stretch a walk can
// reach the opener from -- draws on the opener's guest targets and commands without pixels -- at most `max_back`
// commands, never into the previous sample's span (`lo_bound`: its end) nor past a carrier, a mirrored expansion, a
// break or a draw on other targets. kind_of(i) is V's classification (kGkDraw / kGkCarrier / kGkQuiet / kGkBreak),
// mirror(i) a mirrored expansion, same(i) draw i renders the opener's guest render targets. Returns the stretch's first
// draw (the opener when there is none): the index the sample arms at; S is taken at the first draw from there that
// reaches its hook (GSDeferrable).
inline constexpr size_t kGWalkBack = 48;
template <class KindOf, class IsMirror, class Same>
size_t GWalkSpanStart(size_t opener, size_t lo_bound, KindOf&& kind_of, IsMirror&& mirror, Same&& same,
                      size_t max_back = kGWalkBack) {
  size_t first = opener;
  for (size_t i = opener; i > lo_bound && opener - (i - 1) <= max_back; --i) {
    const size_t j = i - 1;
    const uint8_t k = kind_of(j);
    if (k == kGkQuiet) continue;
    if (k != kGkDraw || mirror(j) || !same(j)) break;
    first = j;
  }
  return first;
}
// The writer predecessor's kind of an opener at `opener` (GPred): the first command before it that is not a marker,
// judged with GWalkSpanStart's own rules (the same bounds lo_bound / max_back) -- so GPredOf(...) == kGpDraw exactly
// when GWalkSpanStart(...) < opener (ndp_g_tests checks it on every model frame). carrier(j): command j is a G
// carrier (sampled or not; kind_of gives kGkCarrier / kGkBreak for it).
template <class KindOf, class IsMirror, class Same, class IsCarrier>
uint8_t GPredOf(size_t opener, size_t lo_bound, KindOf&& kind_of, IsMirror&& mirror, Same&& same, IsCarrier&& carrier,
                size_t max_back = kGWalkBack) {
  for (size_t i = opener; i > lo_bound && opener - (i - 1) <= max_back; --i) {
    const size_t j = i - 1;
    const uint8_t k = kind_of(j);
    if (k == kGkQuiet) continue;
    if (carrier(j)) return kGpNative;
    if (k != kGkDraw) return kGpBreak;
    if (mirror(j)) return kGpMirror;
    return same(j) ? kGpDraw : kGpOther;
  }
  return kGpNone;
}
// A sample's span on the recorder: [lo, end) -- lo = its span start (GWalkSpanStart), end = the worker's (one past its
// last mirrored expansion).
struct GSpan {
  size_t lo = 0, end = 0;
};
// On a walk-sample frame no run crosses a span's edge: command / carrier `j` is no member of a run headed at `head` when
// the run would enter a span from before its start (head < lo <= j: the span's first draw must reach its hook, S is
// there) or leave it (lo <= head < end <= j: A would draw past V; V refuses such a sample, live_out).
template <class Spans>
bool GWalkSpanStop(size_t head, size_t j, const Spans& spans) {
  for (const GSpan& s : spans) {
    if (s.end <= s.lo) continue;
    if (head < s.lo && j >= s.lo) return true;
    if (head >= s.lo && head < s.end && j >= s.end) return true;
  }
  return false;
}
// An S refusal at a draw BEFORE the sample's opener that says only "not at this draw" (another target, the scope not
// open on it, a diagnostic draw, a due planned between it and V) waits for the next draw that reaches its hook; at the
// opener itself every refusal is stage C's.
constexpr bool GSDeferrable(uint8_t why) {
  return why == kGxTarget || why == kGxScope || why == kGxDiag || why == kGxPlanned;
}
// A walk-covering sample's composition (per sample, the recorder): proven natives noted at their carrier (each drawn in
// a head's merged segment; B replays its mirror), the carriers they lie behind, whether a head before the SAMPLE's first
// opener drew any (natives behind an earlier head: an early S headed a walk), whether ONE head drew natives of two or
// more carriers (a multi-carrier walk), members the bulk skip passed inside the span.
// (`before` used to be "head + 1 < carrier", which every multi-carrier walk of a run sample meets with the first opener
// as its head -- so a run lap's `px_wbefore` floor could be met without any head before the sample's first opener. The
// two coverage claims are now independent: before = head < first opener, multi as before.)
struct GWalkCov {
  uint32_t wnat = 0, wcar = 0, wbulk = 0, ncaf_live = 0, wdrop = 0;
  bool before = false, multi = false;
  size_t head = SIZE_MAX, head_carrier = SIZE_MAX;  // the last walk's head and carrier (multi)
  size_t first_head = SIZE_MAX;  // the head of the sample's first walk-drawn carrier (side=px whead=)
  // a carrier at `carrier` whose first `n` natives a head at `head_index` drew; `opener` = the sample's first opener
  void Carrier(size_t head_index, size_t carrier, uint32_t n, size_t opener) {
    if (!n) return;
    wnat += n;
    ++wcar;
    if (first_head == SIZE_MAX) first_head = head_index;
    if (head_index < opener) before = true;
    if (head_index == head && head_carrier != SIZE_MAX && head_carrier != carrier) multi = true;
    head = head_index;
    head_carrier = carrier;
  }
};
// Sorted, disjoint spans: does one hold `i` (the frame's G mirror ranges [carrier + 1, carrier + 1 + count) of its
// sampled G carriers -- the only mirrored expansions the record loop skips before any hook).
template <class Spans>
bool GSpanHas(const Spans& spans, size_t i) {
  auto it = std::upper_bound(spans.begin(), spans.end(), i, [](size_t v, const GSpan& s) { return v < s.lo; });
  if (it == spans.begin()) return false;
  --it;
  return i >= it->lo && i < it->end;
}
// The drop control's B-only set. Stage C: every sampled native's mirror (ocl_nc 1: `drop` holds them, `all`) or the one
// with the most indices (ocl_nc 0: `best`). A sample holding natives a walk drew (`walked`: their mirrors; `wbest`: the
// walk-drawn one with the most indices) leaves out ONLY those -- every one / the largest -- so its DIFF is theirs and
// the walk drop control is specific (a kSlowG native's pixels cannot trip it). Without walk-drawn natives (every stage
// C / S2a sample) the set is stage C's exactly.
inline void GDropSet(bool all, size_t best, size_t wbest, const std::vector<size_t>& walked, std::vector<size_t>& drop) {
  if (all) {
    if (!walked.empty()) drop = walked;
    return;
  }
  drop.clear();
  const size_t pick = wbest != SIZE_MAX ? wbest : best;
  if (pick != SIZE_MAX) drop.push_back(pick);
}
// A walk drop sample: B left out at least one mirror and every one it left out is a walk-drawn native's.
constexpr bool GWalkDropOnly(uint32_t dropped, uint32_t walked_dropped) {
  return dropped && walked_dropped == dropped;
}

// ----: O-CL-G visibility -- occlusion queries for the controls and
// the floors. A dropped native may draw no fragment (outside the eye window / behind the pre-span depth): without a
// visibility test "natives covered by an exact sample" overstates what the oracle proves and a vacuous control sample
// counts as a PASS. Each queried draw of a sample gets one VK_QUERY_TYPE_OCCLUSION query (not precise: > 0 samples
// passed is enough):
//   B (the span on the old path into the twins, NdOgReplayEntries with its per-entry hook): the native entries -- every
//     native's mirror on a sample without a control (the floors), the injected natives on an NC-T sample, the natives a
//     walk drew from a shifted record on a kNcAfRec sample (the controls' victims: they are B entries);
//   B2 (drop samples only, after the compare, the twins scratch): the dropped mirrors -- left out of B, so each is drawn
//     alone over B's result (tested against every other draw of the span: off-screen, behind the pre-span depth and
//     fully overdrawn victims all count 0).
// Allocation: per frame slot kGVisSlotQueries indices, record r of a sample owns [2r, 2r + 1]: the left eye's query and
// the right eye's (the stereo tape replays the right eye's scope without the renderer's queries; quest_stereo::
// NdQueryEyesBegin tapes a right-eye query at index 2r + 1) -- or, in a multiview scope, the one query of both views,
// which uses N = 2 consecutive indices (the Vulkan rule for queries inside a multiview subpass: N = the view mask's bit
// count; how the counts split over the indices is the implementation's, their SUM is the total). At most kGVisMax records
// per sample: natives / victims past it are not queried (counted over, their visibility unknown). Reset at S (outside
// any scope), read after the slot's fence with the availability word (never a wait).
inline constexpr uint32_t kGVisMax = 64;
inline constexpr uint32_t kGVisPerRec = 2;
inline constexpr uint32_t kGVisSlotQueries = kGVisMax * kGVisPerRec;
inline constexpr uint32_t kGVisPoolQueries = 2u * kGVisSlotQueries;  // two frame slots (the trip pool's rule)
// The query index of record `rec`'s eye / view `eye` (0 left / view 0, 1 right / view 1) in frame slot `slot`.
constexpr uint32_t GVisIndex(uint32_t slot, uint32_t rec, uint32_t eye) {
  return (slot & 1u) * kGVisSlotQueries + rec * kGVisPerRec + (eye & 1u);
}
// How a record's query was begun (= quest_stereo::NdQueryEyesBegin's answer; kGvmNone: the stereo layer did not handle
// cb -- not a recorded stereo frame / a host build -- and the renderer recorded the left query itself: kGvmLeft):
// taped (left now, right taped into the eye scope's replay), multiview (one query over both views: indices 2r, 2r + 1
// summed), left (left only: no right-eye replay of this scope), refused (nothing begun: a dead-skipped scope, an RP2
// instance -- a split would end the render pass instance inside the query --, an async right eye on another submit).
enum GVisMode : uint8_t { kGvmNone, kGvmTaped, kGvmMv, kGvmLeft, kGvmRefused };
static_assert(kGvmNone == 0 && kGvmTaped == 1 && kGvmMv == 2 && kGvmLeft == 3 && kGvmRefused == 4,
              "quest_stereo::NdQueryEyesBegin's answers (quest/stereo/stereo_tape.cpp)");
// A queried draw's role (the sample's natives, quest/ndp/ndp_g_oracle.inc NdpOclG::nat): a native's mirror, drawn by a
// head's walk in A, by a walk whose head lies before the sample's first opener, an NC-T-injected native, a native a walk
// drew from its shifted record (kNcAfRec live), a drop victim (B2), drawn by a walk whose head drew natives of more than
// one carrier (GVisMarkMulti -- px_wvmc counts a visible native of THAT walk, not any walk's).
inline constexpr uint8_t kGvrNative = 1, kGvrWalk = 2, kGvrBefore = 4, kGvrNct = 8, kGvrNcLive = 16, kGvrVictim = 32,
                         kGvrMulti = 64;
// The sample's natives in assembly order (their mirrors' indices, ascending: carriers are visited in index order) and
// their roles; GVisNatFind: the roles of the native whose mirror is at `index` (null: no native of the sample). `head` /
// `carrier`: for a walk-drawn native, the head whose walk drew it and the native's carrier (SIZE_MAX: not walk-drawn).
struct GVisNat {
  size_t index = 0;
  uint8_t flags = 0;
  size_t head = SIZE_MAX, carrier = SIZE_MAX;
  uint8_t kind = 0;  // (RC-P1: the native's new-path kind bits, quest_ndp::NkBit; 0 = the S2 path)
};
inline GVisNat* GVisNatEntry(std::vector<GVisNat>& nat, size_t index) {
  auto it = std::lower_bound(nat.begin(), nat.end(), index, [](const GVisNat& n, size_t i) { return n.index < i; });
  return it != nat.end() && it->index == index ? &*it : nullptr;
}
inline uint8_t* GVisNatFind(std::vector<GVisNat>& nat, size_t index) {
  GVisNat* n = GVisNatEntry(nat, index);
  return n ? &n->flags : nullptr;
}
// kGvrMulti on every walk-drawn native whose head drew natives of two or more carriers (GWalkCov's `multi`, per head
// instead of per sample); cleared on the others. Before B (its records copy the roles).
inline void GVisMarkMulti(std::vector<GVisNat>& nat) {
  std::vector<std::pair<size_t, size_t>> hc;  // (head, carrier) of the walk-drawn natives
  for (const GVisNat& n : nat)
    if (n.head != SIZE_MAX) hc.emplace_back(n.head, n.carrier);
  std::sort(hc.begin(), hc.end());
  std::vector<size_t> multi;  // heads with >= 2 distinct carriers (ascending)
  for (size_t i = 1; i < hc.size(); ++i)
    if (hc[i].first == hc[i - 1].first && hc[i].second != hc[i - 1].second &&
        (multi.empty() || multi.back() != hc[i].first))
      multi.push_back(hc[i].first);
  for (GVisNat& n : nat) {
    const bool m = n.head != SIZE_MAX && std::binary_search(multi.begin(), multi.end(), n.head);
    n.flags = uint8_t(m ? (n.flags | kGvrMulti) : (n.flags & ~kGvrMulti));
  }
}
inline uint32_t GVisNatCount(const std::vector<GVisNat>& nat, uint8_t flags) {
  uint32_t n = 0;
  for (const GVisNat& x : nat) n += (x.flags & flags) == flags ? 1u : 0u;
  return n;
}
// What B queries on a sample with control `ctl` (the natives' roles a queried entry must have; 0: nothing in B -- a
// drop sample's victims are left out of B and queried in B2) and which records are the sample's victims.
constexpr uint8_t GVisWantB(uint8_t ctl) {
  return ctl == kGcNone ? kGvrNative : ctl == kGcNct ? kGvrNct : ctl == kGcNcAf ? kGvrNcLive : 0;
}
constexpr uint8_t GVisVictimFlags(uint8_t ctl) {
  return (ctl == kGcDrop || ctl == kGcNew) ? kGvrVictim : ctl == kGcNct ? kGvrNct : ctl == kGcNcAf ? kGvrNcLive : 0;  // [rc~] return ctl == kGcDrop ? kGvrVictim : ctl == kGcNct ? kGvrNct : ctl == kGcNcAf ? kGvrNcLive : 0;
}
struct GVisRec {
  uint8_t flags = 0;
  uint8_t mode = kGvmNone;
  bool recorded = false;  // the replay recorded the draw (a failed Record* draws nothing: 0 would be a false "hidden")
  uint8_t kind = 0;       // (RC-P1: GVisNat::kind of the queried native)
};
// Per eye / any eye: no fragment passed, some did, or not known (not queried / not available / refused / summed views).
enum GVis : uint8_t { kGvInvisible, kGvVisible, kGvUnknown };
struct GVisOut {
  std::array<uint8_t, 2> eye{kGvUnknown, kGvUnknown};
  uint8_t any = kGvUnknown;  // over both eyes: visible if one is, invisible only if both are known invisible
};
// One record's result: v0 / v1 the values of indices 2r / 2r + 1, a0 / a1 their availability words.
constexpr GVisOut GVisRead(uint8_t mode, bool recorded, uint64_t v0, bool a0, uint64_t v1, bool a1) {
  GVisOut o;
  if (!recorded) return o;
  const auto one = [](uint64_t v, bool a) { return uint8_t(!a ? kGvUnknown : v ? kGvVisible : kGvInvisible); };
  if (mode == kGvmTaped) {
    o.eye = {one(v0, a0), one(v1, a1)};
  } else if (mode == kGvmLeft) {
    o.eye = {one(v0, a0), uint8_t(kGvUnknown)};
  } else if (mode == kGvmMv) {
    if (a0 && a1 && v0 + v1 == 0) o.eye = {uint8_t(kGvInvisible), uint8_t(kGvInvisible)};
    o.any = !(a0 && a1) ? uint8_t(kGvUnknown) : v0 + v1 ? uint8_t(kGvVisible) : uint8_t(kGvInvisible);
    return o;  // (summed views: per eye unknown unless both are 0)
  } else {
    return o;  // none / refused: nothing begun
  }
  o.any = o.eye[0] == kGvVisible || o.eye[1] == kGvVisible     ? uint8_t(kGvVisible)
          : o.eye[0] == kGvInvisible && o.eye[1] == kGvInvisible ? uint8_t(kGvInvisible)
                                                                 : uint8_t(kGvUnknown);
  return o;
}
// One sample's visibility (records with their read results): natives visible / unknown per eye (`natives` covered by
// the sample: those never queried are unknown), walk-drawn natives visible per eye (`wnat` covered), a visible walk-drawn
// native behind an earlier head (any eye), any visible walk-drawn native, a visible native of a multi-carrier walk
// (kGvrMulti, any eye); the victims (records whose flags meet
// `victim_flags`; `victims` of the sample in all, the unqueried unknown) visible / invisible in both eyes.
struct GVisSum {
  std::array<uint32_t, 2> nat_vis{}, nat_unk{}, wnat_vis{};
  bool wbefore = false, wany = false, wmc = false;
  uint32_t vict = 0, vict_vis = 0, vict_invis = 0;
  uint32_t lost = 0, left = 0, mv = 0;  // records: result unknown in both eyes / left only / multiview
};
inline GVisSum GVisSummarise(const std::vector<GVisRec>& recs, const std::vector<GVisOut>& outs, uint32_t natives,
                             uint8_t victim_flags, uint32_t victims) {
  GVisSum s;
  std::array<uint32_t, 2> nat_known{};
  for (size_t i = 0; i < recs.size() && i < outs.size(); ++i) {
    const GVisRec& r = recs[i];
    const GVisOut& o = outs[i];
    if (o.eye[0] == kGvUnknown && o.eye[1] == kGvUnknown && o.any == kGvUnknown) ++s.lost;
    if (r.mode == kGvmLeft) ++s.left;
    if (r.mode == kGvmMv) ++s.mv;
    if (r.flags & kGvrNative) {
      for (uint32_t e = 0; e < 2; ++e) {
        if (o.eye[e] == kGvVisible) ++s.nat_vis[e];
        if (o.eye[e] != kGvUnknown) ++nat_known[e];
        if ((r.flags & kGvrWalk) && o.eye[e] == kGvVisible) ++s.wnat_vis[e];
      }
      if ((r.flags & kGvrWalk) && o.any == kGvVisible) {
        s.wany = true;
        if (r.flags & kGvrBefore) s.wbefore = true;
        if (r.flags & kGvrMulti) s.wmc = true;
      }
    }
    if (victim_flags && (r.flags & victim_flags) == victim_flags) {
      ++s.vict;
      if (o.any == kGvVisible) ++s.vict_vis;
      if (o.any == kGvInvisible) ++s.vict_invis;
    }
  }
  for (uint32_t e = 0; e < 2; ++e) s.nat_unk[e] = natives > nat_known[e] ? natives - nat_known[e] : 0u;
  s.vict = std::max(s.vict, victims);  // (victims never queried: past kGVisMax)
  return s;
}
// A control sample's victims: visible (one of them passed fragments in some eye: the sample is judged), invisible (every
// victim queried and none passed a fragment in either eye: nc_na, vacuous -- never a PASS, never judged), unknown (no
// visible victim, but one was not queried / not read: not judged, counted).
constexpr uint8_t GVisVictims(const GVisSum& s) {
  return s.vict_vis ? uint8_t(kGvVisible) : s.vict && s.vict_invis == s.vict ? uint8_t(kGvInvisible) : uint8_t(kGvUnknown);
}
// One control kind's visibility counters (samples with a both-eye verdict, INVALID excluded): judged (vn: a visible
// victim) with its PASS / DIFF, vacuous (na: every victim hidden) and how many of those still DIFF (na_diff: the proxy
// under-reports -- e.g. a stencil write on depth fail; reported, the sample stays unjudged), unknown (vu) with its PASS /
// DIFF split (unknown = "not proven hidden" -- run_validate counts an unknown PASS against the control as a judged
// PASS, an unknown DIFF never for it).
struct GVisCtl {
  uint64_t vn = 0, vpass = 0, vdiff = 0, na = 0, na_diff = 0, vu = 0, vu_pass = 0, vu_diff = 0;
  void Add(GEye sample, uint8_t victims) {
    if (sample == kGeInvalid) return;
    if (victims == kGvVisible) {
      ++vn;
      ++(sample == kGeExact ? vpass : vdiff);
    } else if (victims == kGvInvisible) {
      ++na;
      if (sample == kGeDiff) ++na_diff;
    } else {
      ++vu;
      ++(sample == kGeExact ? vu_pass : vu_diff);
    }
  }
};

// One control kind's judged set (= run_validate vis_judged): the samples with a visible victim plus the unknown ones
// that PASSED -- unknown is "not proven hidden", so its PASS counts against the control; an unknown DIFF never counts
// for it (neither in n nor in diff). The drop rules: pass <= allowed of n; NC-T / kNcAfRec: diff >= rate * n.
struct GVisJudge {
  uint64_t n = 0, pass = 0, diff = 0;
};
constexpr GVisJudge GVisJudged(const GVisCtl& c) { return {c.vn + c.vu_pass, c.vpass + c.vu_pass, c.vdiff}; }

struct GOclR {
  uint64_t frames = 0, carriers = 0, natives = 0;
  uint64_t mirrors_skipped = 0, mirrors_drawn = 0, natives_skipped = 0;
  uint64_t stray = 0;  // a non-mirror command (or a carrier) INSIDE a sampled carrier's span: the span broken (must 0).
                       // (a mirrored expansion OUTSIDE every span is not counted -- the worker retains every one inside
                       // its carrier's count; an overshooting span would count stray instead)
  // S2 pixels: the pixel verdicts of the window's samples. Samples without a control, per eye (l / r): compared, exact,
  // DIFF, INVALID, natives covered by the exact ones; both-eye verdicts of the control samples by kind; the skips; the
  // GPU time trip.
  std::array<uint64_t, 2> px_n{}, px_exact{}, px_diff{}, px_inv{}, px_nat{}, px_nat_samples{};
  uint64_t px_run = 0, px_tex = 0, px_ps = 0, px_odd = 0, px_live = 0, tgt_x = 0;
  uint64_t tgt_b = 0;  // a production native's target != its mirror's (GReplayTargetSame): must 0
  uint64_t drop_n = 0, drop_pass = 0, drop_diff = 0, drop_inv = 0;
  uint64_t nct_n = 0, nct_pass = 0, nct_diff = 0, nct_inv = 0, nct_even_diff = 0;
  uint64_t nct3_n = 0, nct3_diff = 0, nct_el = 0, nct_inj = 0;  // (>= kGNctMinInj injected natives: the judged ones)
  uint64_t ncaf_n = 0, ncaf_vac = 0, ncaf_pass = 0, ncaf_diff = 0, ncaf_inv = 0;
  std::array<uint64_t, kGxCount> skip{};
  uint64_t timed = 0, gpu_max_us = 0, trip_lost = 0;
  uint64_t timed_b = 0;  // of `timed`: samples V refused after B was recorded (timed, no verdict)
  bool tripped = false;
  // (walk samples): exact samples without a control holding natives a walk proved, per eye, and those natives; samples
  // with natives behind an earlier head / of a multi-carrier walk / with bulk-skipped members; samples whose S was
  // taken before the opener (early) and S attempts that waited for a later draw (s_defer); the walk drop control (drop
  // samples whose B left out ONLY walk-drawn natives' mirrors: GDropSet / GWalkDropOnly) and kNcAfRec's live samples
  // (a proven native read its shifted record window: the pixel rule's base)
  uint64_t walk_frames = 0;  // sample frames whose samples were walk samples (gta4_quest_c_oclg_walk on a walk frame)
  std::array<uint64_t, 2> px_wsamp{}, px_wnat{};
  uint64_t px_wbefore = 0, px_wmc = 0, px_wbulk = 0, px_early = 0, s_defer = 0;
  uint64_t wdrop_n = 0, wdrop_pass = 0, wdrop_diff = 0;
  uint64_t ncaf_live_n = 0, ncaf_live_pass = 0, ncaf_live_diff = 0;
  // (visibility): the queries read (records), natives / victims past kGVisMax (never queried), records whose result is
  // unknown in both eyes (not available / refused / not recorded), left-only and multiview records; on samples without
  // a control, per eye: natives that passed fragments in that eye in exact samples, exact samples with one, natives of
  // exact samples whose visibility in that eye is unknown, the same for walk-drawn natives, both-eye exact samples with
  // a visible walk-drawn native behind an earlier head / of a multi-carrier walk; per control kind the judged / vacuous
  // / unknown split (GVisCtl: drop, NC-T over the >= kGNctMinInj samples, the walk drop, kNcAfRec live)
  uint64_t vis_q = 0, vis_over = 0, vis_lost = 0, vis_left = 0, vis_mv = 0;
  std::array<uint64_t, 2> px_vnat{}, px_vsamp{}, px_vunk{}, px_wvsamp{}, px_wvnat{};
  uint64_t px_wvbefore = 0, px_wvmc = 0;
  GVisCtl drop_v, nct3_v, wdrop_v, ncaf_v;
  // B2's GPU share: drop samples whose B2 was timed (a timestamp before B2, T1 after it), the largest B2 interval, the
  // largest S..T1 of a drop sample (its margin to kGTripNs)
  uint64_t b2_n = 0, b2_max_us = 0, drop_gpu_max_us = 0;
};
inline constexpr uint32_t kGNctMinInj = 3;  // run_validate C_NCT_MIN_INJ (T1's rule)
// The S..V GPU interval (L + R) over this once: O-CL-G off. 16 ms, not nd_gcull's 8: on the device a legit sample
// costs ~6-8 ms of seed copies + replay + compare at ~2.1 MP per eye whatever its span; a runaway (the 2.6 s/frame
// class) is still caught on its first sample.
inline constexpr uint64_t kGTripNs = 16000000;
inline constexpr size_t kGEntriesMax = 4096;   // entries of one sample (A's heads + skipped members): `big` beyond
// Window verdicts. With the comparator / input controls on (neg 1 / 2) a check's mismatch is the control's trip, not bad.
inline const char* GOclVerdict(const GOclW& w, uint32_t ocl_nc) {
  if (w.AnyMustZero()) return "GOCL_FAIL";
  if (ocl_nc == kNcAfRec && w.nc_chk && w.nc_trip != w.nc_chk) return "GNC_BLIND";
  if (w.wd_ctl && w.wd_ctl_trip != w.wd_ctl) return "GCTL_BLIND";
  return w.samples || w.bytes_chk || w.wd_chk ? "GOCL_OK" : "GOCL_IDLE";
}
inline std::string GOclLineW(const GOclW& w, uint32_t bits, uint32_t ocl_nc, uint32_t alt, uint32_t run, uint32_t cls,
                             uint32_t g_check, uint32_t neg) {
  char buf[2048];  // (lpred[] / reach / reach_nat)
  static_assert(kGpCount == 6, "c1g-ocl side=w lpred[] prints six predecessor kinds (kGpNames)");
  const int n = std::snprintf(
      buf, sizeof(buf),
      "GTA4C c1g-ocl side=w b=%u nc=%u alt=%u run=%u cls=%u gchk=%u neg=%u frames=%llu armed=%llu samples=%llu "
      "run_samples=%llu groups=%llu run_groups=%llu mirror_natives=%llu carriers=%llu samples_nat=%llu skipped=%llu "
      "join=%llu join_nat=%llu join_early=%llu kept=%llu lpred[%s,%s,%s,%s,%s,%s]=%llu,%llu,%llu,%llu,%llu,%llu "
      "reach=%llu reach_nat=%llu chk_frames=%llu bytes_chk=%llu bytes_bad=%llu "
      "nc_shift=%llu nc_vac=%llu nc_chk=%llu nc_trip=%llu wd_chk=%llu wd_bad=%llu wd_ctl=%llu wd_ctl_trip=%llu "
      "rfx_chk=%llu rfx_bad=%llu neg_inj=%llu neg_trip=%llu neg_vac=%llu prot_chk=%llu prot_bad=%llu verdict=%s",
      bits, ocl_nc, alt, run, cls, g_check, neg, (unsigned long long)w.frames, (unsigned long long)w.armed,
      (unsigned long long)w.samples, (unsigned long long)w.run_samples, (unsigned long long)w.groups,
      (unsigned long long)w.run_groups, (unsigned long long)w.mirror_natives, (unsigned long long)w.carriers,
      (unsigned long long)w.samples_nat, (unsigned long long)w.skipped, (unsigned long long)w.join,
      (unsigned long long)w.join_nat, (unsigned long long)w.join_early, (unsigned long long)w.kept, kGpNames[0],
      kGpNames[1], kGpNames[2], kGpNames[3], kGpNames[4], kGpNames[5], (unsigned long long)w.lpred[0],
      (unsigned long long)w.lpred[1], (unsigned long long)w.lpred[2], (unsigned long long)w.lpred[3],
      (unsigned long long)w.lpred[4], (unsigned long long)w.lpred[5], (unsigned long long)w.reach,
      (unsigned long long)w.reach_nat, (unsigned long long)w.chk_frames,
      (unsigned long long)w.bytes_chk, (unsigned long long)w.bytes_bad, (unsigned long long)w.nc_shift,
      (unsigned long long)w.nc_vac, (unsigned long long)w.nc_chk, (unsigned long long)w.nc_trip,
      (unsigned long long)w.wd_chk, (unsigned long long)w.wd_bad, (unsigned long long)w.wd_ctl,
      (unsigned long long)w.wd_ctl_trip, (unsigned long long)w.rfx_chk, (unsigned long long)w.rfx_bad,
      (unsigned long long)w.neg_inj, (unsigned long long)w.neg_trip, (unsigned long long)w.neg_vac,
      (unsigned long long)w.prot_chk, (unsigned long long)w.prot_bad, GOclVerdict(w, ocl_nc));
  return std::string(buf, n > 0 ? std::min<size_t>(size_t(n), sizeof(buf) - 1) : 0);
}
// GOCL_R_FAIL: a broken span, a native's target unlike its mirror's (tgt_b), a pixel DIFF / INVALID on a sample
// without a control, or the GPU time trip.
inline const char* GOclVerdictR(const GOclR& r) {
  if (r.stray || r.tgt_b || r.px_diff[0] || r.px_diff[1] || r.px_inv[0] || r.px_inv[1] || r.tripped)
    return "GOCL_R_FAIL";
  return r.carriers ? "GOCL_R_OK" : "GOCL_R_IDLE";
}
inline std::string GOclLineR(const GOclR& r, uint32_t bits, uint32_t alt) {
  char buf[6144];  // (the walk block; the visibility block)
  size_t at = 0;
  const auto put = [&](const char* fmt, auto... a) {
    if (at >= sizeof(buf)) return;
    const int n = std::snprintf(buf + at, sizeof(buf) - at, fmt, a...);
    if (n > 0) at = std::min(sizeof(buf), at + size_t(n));
  };
  const auto u = [](uint64_t v) { return (unsigned long long)v; };
  put("GTA4C c1g-ocl side=r b=%u alt=%u frames=%llu carriers=%llu natives=%llu mirrors_skipped=%llu mirrors_drawn=%llu "
      "natives_skipped=%llu stray=%llu",
      bits, alt, u(r.frames), u(r.carriers), u(r.natives), u(r.mirrors_skipped), u(r.mirrors_drawn),
      u(r.natives_skipped), u(r.stray));
  // S2 pixels
  put(" px_n_l=%llu px_n_r=%llu px_exact_l=%llu px_exact_r=%llu px_diff_l=%llu px_diff_r=%llu px_inv_l=%llu "
      "px_inv_r=%llu px_nat_l=%llu px_nat_r=%llu px_natsamp_l=%llu px_natsamp_r=%llu px_run=%llu px_tex=%llu "
      "px_ps=%llu px_odd=%llu px_live=%llu tgt_x=%llu tgt_b=%llu",
      u(r.px_n[0]), u(r.px_n[1]), u(r.px_exact[0]), u(r.px_exact[1]), u(r.px_diff[0]), u(r.px_diff[1]),
      u(r.px_inv[0]), u(r.px_inv[1]), u(r.px_nat[0]), u(r.px_nat[1]), u(r.px_nat_samples[0]),
      u(r.px_nat_samples[1]), u(r.px_run), u(r.px_tex), u(r.px_ps), u(r.px_odd), u(r.px_live), u(r.tgt_x),
      u(r.tgt_b));
  put(" drop_n=%llu drop_pass=%llu drop_diff=%llu drop_inv=%llu nct_n=%llu nct_pass=%llu nct_diff=%llu nct_inv=%llu "
      "nct_even_diff=%llu nct3_n=%llu nct3_diff=%llu nct_el=%llu nct_inj=%llu ncaf_n=%llu ncaf_vac=%llu ncaf_pass=%llu "
      "ncaf_diff=%llu ncaf_inv=%llu",
      u(r.drop_n), u(r.drop_pass), u(r.drop_diff), u(r.drop_inv), u(r.nct_n), u(r.nct_pass), u(r.nct_diff),
      u(r.nct_inv), u(r.nct_even_diff), u(r.nct3_n), u(r.nct3_diff), u(r.nct_el), u(r.nct_inj), u(r.ncaf_n),
      u(r.ncaf_vac), u(r.ncaf_pass), u(r.ncaf_diff), u(r.ncaf_inv));
  // the walk block
  put(" walk_frames=%llu px_wsamp_l=%llu px_wsamp_r=%llu px_wnat_l=%llu px_wnat_r=%llu px_wbefore=%llu px_wmc=%llu px_wbulk=%llu "
      "px_early=%llu s_defer=%llu wdrop_n=%llu wdrop_pass=%llu wdrop_diff=%llu ncaf_live_n=%llu ncaf_live_pass=%llu "
      "ncaf_live_diff=%llu",
      u(r.walk_frames), u(r.px_wsamp[0]), u(r.px_wsamp[1]), u(r.px_wnat[0]), u(r.px_wnat[1]), u(r.px_wbefore), u(r.px_wmc),
      u(r.px_wbulk), u(r.px_early), u(r.s_defer), u(r.wdrop_n), u(r.wdrop_pass), u(r.wdrop_diff), u(r.ncaf_live_n),
      u(r.ncaf_live_pass), u(r.ncaf_live_diff));
  // the visibility block (occlusion queries; run_validate judges the floors and controls on it)
  put(" vis_q=%llu vis_over=%llu vis_lost=%llu vis_left=%llu vis_mv=%llu px_vnat_l=%llu px_vnat_r=%llu px_vsamp_l=%llu "
      "px_vsamp_r=%llu px_vunk_l=%llu px_vunk_r=%llu px_wvsamp_l=%llu px_wvsamp_r=%llu px_wvnat_l=%llu px_wvnat_r=%llu "
      "px_wvbefore=%llu px_wvmc=%llu",
      u(r.vis_q), u(r.vis_over), u(r.vis_lost), u(r.vis_left), u(r.vis_mv), u(r.px_vnat[0]), u(r.px_vnat[1]),
      u(r.px_vsamp[0]), u(r.px_vsamp[1]), u(r.px_vunk[0]), u(r.px_vunk[1]), u(r.px_wvsamp[0]), u(r.px_wvsamp[1]),
      u(r.px_wvnat[0]), u(r.px_wvnat[1]), u(r.px_wvbefore), u(r.px_wvmc));
  const auto ctl = [&](const char* k, const GVisCtl& c) {
    put(" %s_vn=%llu %s_vpass=%llu %s_vdiff=%llu %s_na=%llu %s_na_diff=%llu %s_vu=%llu %s_vu_pass=%llu %s_vu_diff=%llu",
        k, u(c.vn), k, u(c.vpass), k, u(c.vdiff), k, u(c.na), k, u(c.na_diff), k, u(c.vu), k, u(c.vu_pass), k,
        u(c.vu_diff));
  };
  ctl("drop", r.drop_v);
  ctl("nct3", r.nct3_v);
  ctl("wdrop", r.wdrop_v);
  ctl("ncaf_live", r.ncaf_v);
  put(" b2_n=%llu b2_max_us=%llu drop_gpu_max_us=%llu", u(r.b2_n), u(r.b2_max_us), u(r.drop_gpu_max_us));
  put("%s", " px_skip[");
  for (size_t i = 0; i < kGxCount; ++i) put("%s%s", i ? "," : "", kGxNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kGxCount; ++i) put("%s%llu", i ? "," : "", u(r.skip[i]));
  put(" timed=%llu timed_b=%llu gpu_max_us=%llu trip_lost=%llu tripped=%u verdict=%s", u(r.timed), u(r.timed_b),
      u(r.gpu_max_us), u(r.trip_lost), r.tripped ? 1u : 0u, GOclVerdictR(r));
  return std::string(buf, std::min(at, sizeof(buf) - 1));
}

// ---- S2: the recorder head walk across G carriers (quest/ndp/ndp_g_walk.inc) ----
// gta4_quest_c_g bit 2 = the walk (stage S2), 4 = the pipeline memo in the native proof, 8 = the bulk skip of the
// expanded command members. Bit 1 alone is stage S2a (every native a kSlowG single), unchanged.
inline constexpr uint32_t kCgNatives = 1, kCgWalk = 2, kCgMemo = 4, kCgBulk = 8;
constexpr bool GWalkOn(uint32_t bits, uint32_t c_g) {
  return LiveGOn(bits) && (c_g & kCgNatives) && (c_g & kCgWalk);
}
// A walk-sample config keeps the writer's link of a budget sample's first opener: gta4_quest_c_oclg_walk 1 and the
// frame's walk latch (GWalkOn: 16384 with 1024 | 8192 and c_g bits 1 | 2 -- the same gate as the recorder's
// NdpWalkFrameLatch), so every other frame keeps stage C's prev_ok clear.
constexpr bool GOclKeepLink(uint32_t oclg_walk, uint32_t bits, uint32_t c_g) {
  return oclg_walk != 0 && GWalkOn(bits, c_g);
}
// The sample stop: the look-ahead / walk never takes as a member a mirrored expansion (`cmd_flags` with the expansion
// mark 16, ndp.inc kNdpCmdMirror) nor the command right before a sampled G carrier (the next command is a carrier, type
// 63, with kCarrierG and the mirror act 1, ndp.inc kNdpCarrierMirror): O-CL-G's replay B must hold a sample's opener,
// and the production arm skips the mirrors.
inline constexpr uint8_t kGwCmdMirror = 16, kGwCarrierMirror = 1;
constexpr bool GWalkSampleStop(uint8_t cmd_flags, bool next_is_carrier, uint8_t next_flags) {
  return (cmd_flags & kGwCmdMirror) ||
         (next_is_carrier && (next_flags & kCarrierG) && (next_flags & kGwCarrierMirror));
}
// The look-ahead's act on draw `cmd_flags` (the next command a carrier or not, its flags): 0 a member candidate, 1 stop
// (stage D's 7a, GWalkSampleStop), 2 transparent -- no member and no break: on a walk-sample frame's production arm a
// sampled G carrier's mirrored expansion (`g_mirror`: inside [carrier + 1, carrier + 1 + count) of a G mirror carrier)
// is skipped at the loop top before any hook (it draws nothing in A), so the look-ahead and the walk pass over it, and a
// sampled opener may be a member (the sample's S moved to the walk's head). Any OTHER command with the expansion mark --
// an atlas O-CL mirrored expansion (ndp.inc NdpLiveAppendMirror, path A: the loop DRAWS it, O-CL's V right after it) --
// keeps 7a's stop. The identity arm keeps 7a (its mirrors are the old path's draws; its natives are never walked).
constexpr uint8_t GWalkSampleAct(bool walk_sample, bool prod, uint8_t cmd_flags, bool next_is_carrier,
                                 uint8_t next_flags, bool g_mirror) {
  if (!walk_sample || !prod) return GWalkSampleStop(cmd_flags, next_is_carrier, next_flags) ? 1 : 0;
  if (cmd_flags & kGwCmdMirror) return g_mirror ? 2 : 1;
  return 0;
}
// Why a G native of a walk frame went to kSlowG (fb[...]): none = no walk proved any native of its carrier (the
// look-ahead never reached it, or the walk stopped before it), tail = after the refused native of its carrier,
// noquiet = the frame was not quiet (no walk; counted per native on G-live frames with the walk bit), due / tripwire /
// list / link68 / proof = the walk refused THIS native for that reason (proof: any other NdAfHeadProve reason), lost =
// a lost walk at its carrier.
enum GWalkFb : uint8_t { kGwNone, kGwTail, kGwNoquiet, kGwDue, kGwTrip, kGwList, kGwLink68, kGwLost, kGwProof, kGwCount };
inline constexpr std::array<const char*, kGwCount> kGwNames{"none", "tail",  "noquiet", "due", "tripwire",
                                                           "list", "link68", "lost",   "proof"};
// The bulk skip's refusals (gta4_quest_c_g bit 8): P5 side records, X-CMD, touch counts, an O-CL V point or a G
// mirror span inside the range, an armed NFG ceiling; an O-CL-G point inside the range (the open sample's V, the
// next sample's arm index: the loop top's O-CL-G hook must see them).
enum GBulkRef : uint8_t { kGbP5, kGbXcmd, kGbTouch, kGbOclV, kGbMirror, kGbNfg, kGbOclG, kGbCount };
inline constexpr std::array<const char*, kGbCount> kGbNames{"p5", "xcmd", "touch", "oclv", "mirror", "nfg", "oclg"};
// ---- ----
// The boolean-constants identity of a record view. BuildSharedConstantKey copies the shader state's
// DirtyStateComponent::kBooleanConstants version stamp into the shared key (boolean_version) and NdSharedRest hashes it
// (NativeSharedKeyWords appends its epoch and revision), so the shared rest of link item 6 compares it. A lean expansion
// carries {kLeanBoolEpoch, quest_lean_bool_revision_} (lean_builder.inc: the revision moves exactly when the booleans
// change, so one revision names one pair of booleans); a record view carried the fixed {kNdpViewBoolEpoch, 1}, so a
// view's rest NEVER equalled a command's: every G native the walk reached was refused at sub 0 of its carrier with
// link68 (0 proven of 7.27 M natives), and the A-full feed's run ended between an opener and its first kSlowG view. The
// stamp is identity only: FillNativeSharedConstants reads the boolean VALUES (key words of their own), never the stamp,
// and every consumer of the stamp (the shared identity / compact entry, the r113 / F2 memos) keys the values
// too. GViewBoolStamp: a G native's view whose booleans equal its opener's takes the OPENER's stamp -- that (stamp,
// booleans) pair exists already, so no stamp comes to name another boolean value than before --; any other view (the
// booleans differ, no opener state, every atlas / S1 view) keeps the NDP stamp, set per draw (the view objects are
// shared by both classes). `g`: a G carrier's native.
inline constexpr uint64_t kNdpViewBoolEpoch = 0x4E4450000000B001ull;  // "NDP" (ndp_live.inc, every view before)
inline constexpr uint64_t kLeanBoolEpoch = 0x4C45414E0000B001ull;     // "LEAN" (lean_builder.inc, expansions)
template <class Stamp>
constexpr Stamp GViewBoolStamp(bool g, uint32_t vs_bool, uint32_t ps_bool, bool opener_state, uint32_t opener_vs_bool,
                               uint32_t opener_ps_bool, const Stamp& opener_stamp, const Stamp& ndp_stamp) {
  return g && opener_state && vs_bool == opener_vs_bool && ps_bool == opener_ps_bool ? opener_stamp : ndp_stamp;
}
// Link items 6-8 of a native's proof (ndp_g_walk.inc NdAfHeadProveNative; kNdAfHeadLink68 = any of them), split for
// the c1g-walk line's l68[]: iso = isolated / a temporal target; page = the descriptor page / copy differs from the
// previous member's; rest0 = no rest on either side; rest_b = the shared rest differs and so do the booleans (a real
// difference of the shared block); rest_x = the rest differs with EQUAL booleans (another key word -- the boolean
// stamp before, or an epoch / environment word: rdiff[] names it). kGlOk: the items hold.
enum GLink68 : uint8_t { kGlIso, kGlPage, kGlRest0, kGlRestB, kGlRestX, kGlCount, kGlOk = 255 };
inline constexpr std::array<const char*, kGlCount> kGlNames{"iso", "page", "rest0", "rest_b", "rest_x"};
constexpr uint8_t GLink68Of(bool isolated, bool page_eq, uint64_t exp_rest, uint64_t rest, bool bools_eq) {
  if (isolated) return kGlIso;
  if (!page_eq) return kGlPage;
  if (!exp_rest || !rest) return kGlRest0;
  if (rest != exp_rest) return bools_eq ? kGlRestX : kGlRestB;
  return kGlOk;
}
// A sampled rest_x (1 of kGrSample): which groups of the two observe-mode shared keys' words (NativeSharedKeyWords,
// native_immutable_bindings.h: three stage arrays, then 44 words) differ, the view's against the head's -- bver = the
// boolean stamp (2 words), epoch = image / sampler / cached descriptor epochs (3), env = environmental hash / sequence
// (2), page = descriptor copy / page (2), other = any other word. Returns a bit mask (1 << kGr*).
enum GRestGroup : uint8_t { kGrBver, kGrEpoch, kGrEnv, kGrPage, kGrOther, kGrCount };
inline constexpr std::array<const char*, kGrCount> kGrNames{"bver", "epoch", "env", "page", "other"};
inline constexpr size_t kGrKeyTail = 44;  // NativeSharedKeyWords: Stages * 3 + 44 words
inline constexpr uint32_t kGrSample = 16;
constexpr uint8_t GRestGroupOfWord(size_t w, size_t stage_words) {
  if (w < stage_words) return kGrOther;  // (zeroed by NdSharedRest: never differs there)
  const size_t t = w - stage_words;      // 0-1 boolean_version, 2-4 epochs, 5-6 environment, 20-21 copy / page
  return t < 2 ? kGrBver : t < 5 ? kGrEpoch : t < 7 ? kGrEnv : (t == 20 || t == 21) ? kGrPage : kGrOther;
}
template <size_t N>
uint32_t GRestDiffGroups(const std::array<uint64_t, N>& a, const std::array<uint64_t, N>& b) {
  static_assert(N > kGrKeyTail && (N - kGrKeyTail) % 3 == 0, "NativeSharedKeyWords: Stages * 3 + 44 words");
  uint32_t m = 0;
  for (size_t w = 0; w < N; ++w)
    if (a[w] != b[w]) m |= 1u << GRestGroupOfWord(w, N - kGrKeyTail);
  return m;
}
// Look-ahead predictions with native items whose head did not walk (nowalk[]): key = the head's run did not open, its
// key in no block (NdAfLiveAccept cut key); cut = it did not open for another cut; gated = it opened but
// NdAfHeadIssue's gate refused the walk (a skip pending, members != 1, predicted < 2, R3 chain debt, ...).
enum GNoWalk : uint8_t { kGnKey, kGnCut, kGnGated, kGnCount };
inline constexpr std::array<const char*, kGnCount> kGnNames{"key", "cut", "gated"};
// NdpWalkNoteSlowG's reason for kSlowG native `sub` of a carrier whose walk outcome is `o` (GWalkOutcomeAt; null: no
// walk reached the carrier): kGwNone; the refused native itself (returned as kGwCount: the caller maps o->why);
// kGwTail after it; kGwLost for a native the walk proved (drawn twice: a must-zero). `Out` has proven / stop_sub.
template <typename Out>
constexpr uint8_t GWalkFbAt(const Out* o, uint32_t sub) {
  if (!o) return kGwNone;
  if (o->stop_sub == sub) return kGwCount;
  return sub >= o->proven ? kGwTail : kGwLost;
}
// NdpWalkEnd's per-carrier outcomes of one walk (NdAfHeadWalkItems' result): one entry per carrier with proven natives
// ({index, n, UINT32_MAX, ok}) and the stop -- folded into the last entry when it is the same carrier (a proven prefix),
// else its own entry with 0 proven. Returns the carriers with proven natives. `Out` = {index, proven, stop_sub, why}.
template <typename Out>
uint32_t GWalkEndPush(std::vector<Out>& out, uint8_t ok, uint8_t why, size_t stop_index, uint32_t stop_sub,
                      const size_t* indices, const uint32_t* n_native, size_t count) {
  uint32_t carriers = 0;
  for (size_t i = 0; i < count; ++i)
    if (n_native[i]) {
      out.push_back(Out{indices[i], n_native[i], UINT32_MAX, ok});
      ++carriers;
    }
  if (stop_sub != UINT32_MAX && stop_index != SIZE_MAX) {
    if (!out.empty() && out.back().index == stop_index) {
      out.back().stop_sub = stop_sub;
      out.back().why = why;
    } else {
      out.push_back(Out{stop_index, 0, stop_sub, why});
    }
  }
  return carriers;
}
inline constexpr size_t kGwWhyMax = 24;  // >= kNdAfHeadWhyCount (static_assert in ndp_g_walk.inc)
inline constexpr size_t kGwPfMax = 12;   // == kNdAfPfCount (static_assert in ndp_g_walk.inc)
struct LiveGWalk {
  uint64_t frames = 0;          // recorded walk frames (G live, c_g bits 1 | 2, quiet, an A-full block frame)
  uint64_t nq_frames = 0;       // G-live frames with the walk bit that were not walk frames (not quiet / P5 / ...)
  uint64_t natives = 0;         // G natives reached on walk frames (the proven share's base)
  uint64_t preds = 0, pred_natives = 0;  // look-ahead predictions with native items, their native items
  uint64_t walks = 0, walk_items = 0;    // head walks over native items, the items they proved (commands + natives)
  uint64_t walks_mc = 0;        // walks that proved natives of two or more carriers (multi-carrier walks)
  // walks with natives by head position (GWalkHeadPos: own = the first carrier's opener heads it, pre = a head before
  // it), the natives of pre walks, the natives drawn behind a head that is not their carrier's opener -- counted on
  // oracle latches only (ndp_g_walk.inc g_ndp_walk_pos; 0 on other laps)
  std::array<uint64_t, kGwpCount> wpos{};
  uint64_t pre_nat = 0, behind_nat = 0;
  uint64_t proven = 0;         // natives proven at a head (drawn in its merged segment)
  uint64_t skipped = 0;         // natives the carrier block skipped (== proven unless a walk was lost)
  uint64_t slowg = 0;           // natives of walk frames (and noquiet ones) sent to kSlowG
  std::array<uint64_t, kGwCount> fb{};
  std::array<uint64_t, kGwWhyMax> pwhy{};  // the refused native's proof reason (kNdAfHeadWhyNames)
  uint64_t stop_om = 0;         // the look-ahead stopped before a sampled opener / at a mirrored expansion (7a)
  uint64_t stop_span = 0;       // ... at an O-CL-G walk sample's span edge (GWalkSpanStop)
  uint64_t merge_lost = 0;      // expanded draws recorded singly after a kSlowG native (no look-ahead head until a run start)
  uint64_t merge_stop = 0;      // the old loop's DIP merge scan reached a G carrier (an upper bound: kLgMerge keeps
                                // DIP-mergeable records expanded, so no native is a merge partner by construction)
  uint64_t memo_hit = 0, memo_miss = 0, memo_chk = 0;  // pipeline memo (bit 4); 1 of 16 hits looked up again
  uint64_t bulk_runs = 0, bulk_members = 0;            // bulk skips (bit 8) and the members they skipped
  std::array<uint64_t, kGbCount> bulk_ref{};
  // the CPU twin (check frames, mirror natives): the command proof's front on the mirrored expansion vs the native's
  uint64_t twin_chk = 0, bind_diff = 0, twin_neg = 0, twin_neg_trip = 0;
  std::array<uint64_t, kGwPfMax> twin_field{};
  // link items 6-8 split (GLink68Of; their sum is pwhy[link68]), the key-word groups of sampled rest_x refusals
  // (GRestDiffGroups, rdiff_n samples), the predictions with native items whose head did not walk (GNoWalk)
  std::array<uint64_t, kGlCount> l68{};
  uint64_t rdiff_n = 0;
  std::array<uint64_t, kGrCount> rdiff{};
  std::array<uint64_t, kGnCount> nowalk{};
  // must-zero
  uint64_t lost = 0;            // walks lost on a walk frame, at a G carrier or at a command (the proven rest recorded
                                // again)
  uint64_t lost_nat = 0;        // proven natives sent to kSlowG as well (drawn twice: fb[lost])
  uint64_t fx_bad = 0;          // natives skipped on a frame with a per-member skip hook (cannot happen: quiet)
  uint64_t memo_bad = 0;        // a memo hit whose lookup returned another pipeline
  uint64_t twin_bad = 0;        // twin field differences (controls excluded)
  bool AnyMustZero() const { return lost || lost_nat || fx_bad || memo_bad || twin_bad; }
};
// The walk outcome of the carrier at frame index `index` (quest/ndp/ndp_g_walk.inc NdpWalkNoteSlowG): `out` holds the
// walks' per-carrier outcomes in index order (walks run in title order and a new one starts only after the previous
// skip ended) and the carriers ask in index order, so a forward cursor finds the LAST entry of `index` (what a backward
// scan finds) in amortised O(1). Null: no walk outcome for that carrier. `Out` has a size_t `index`.
template <typename Out>
const Out* GWalkOutcomeAt(const std::vector<Out>& out, size_t& cur, size_t index) {
  while (cur < out.size() && out[cur].index < index) ++cur;
  const Out* o = nullptr;
  for (size_t k = cur; k < out.size() && out[k].index == index; ++k) o = &out[k];
  return o;
}
inline const char* GWalkVerdict(const LiveGWalk& w, bool walk_bit) {
  if (!walk_bit) return "OFF";
  if (w.AnyMustZero()) return "GW_FAIL";
  if (w.twin_neg && w.twin_neg_trip != w.twin_neg) return "GW_CTL_BLIND";
  return w.proven ? "GW_OK" : "GW_IDLE";
}
// `GTA4C c1g-walk side=r` (recorder, one per ~5 s window while 16384 is latched with 1024 | 8192 and c_g has bits
// 1 | 2); `why_names` = kNdAfHeadWhyNames (`why_n` entries, the host test passes its own). Parsed by run_validate.py
// (parse_c_gwalk / check_c_gwalk) and c_summary.py; golden in ndp_g_tests.cpp.
inline std::string GWalkLine(const LiveGWalk& w, uint32_t bits, uint32_t c_g, const char* const* why_names,
                             size_t why_n, const char* const* pf_names, size_t pf_n) {
  const double lf = w.frames ? double(w.frames) : 1.0;
  char buf[3072];
  size_t n = 0;
  const auto put = [&](const char* fmt, auto... args) {
    if (n >= sizeof(buf)) return;
    const int k = std::snprintf(buf + n, sizeof(buf) - n, fmt, args...);
    if (k > 0) n = (n + size_t(k) < sizeof(buf)) ? n + size_t(k) : sizeof(buf) - 1;
  };
  const auto u = [](uint64_t v) { return (unsigned long long)v; };
  put("GTA4C c1g-walk side=r b=%u c_g=%u frames=%llu nq_frames=%llu natives_pf=%.1f proven_pf=%.1f proven_share=%.3f",
      bits, c_g, u(w.frames), u(w.nq_frames), double(w.natives) / lf, double(w.proven) / lf,
      w.natives ? double(w.proven) / double(w.natives) : 0.0);
  put(" preds_pf=%.2f pred_natives_pf=%.1f walks_pf=%.2f walk_items_pf=%.1f skipped_pf=%.1f slowg_pf=%.1f",
      double(w.preds) / lf, double(w.pred_natives) / lf, double(w.walks) / lf, double(w.walk_items) / lf,
      double(w.skipped) / lf, double(w.slowg) / lf);
  put("%s", " fb[");
  for (size_t i = 0; i < kGwCount; ++i) put("%s%s", i ? "," : "", kGwNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kGwCount; ++i) put("%s%llu", i ? "," : "", u(w.fb[i]));
  put("%s", " pwhy[");
  const size_t wn = why_n < kGwWhyMax ? why_n : kGwWhyMax;
  for (size_t i = 0; i < wn; ++i) put("%s%s", i ? "," : "", why_names[i]);
  put("%s", "]=");
  for (size_t i = 0; i < wn; ++i) put("%s%llu", i ? "," : "", u(w.pwhy[i]));
  put(" walks_mc=%llu stop_om=%llu stop_span=%llu merge_lost_pf=%.2f merge_stop=%llu memo_hit=%llu memo_miss=%llu "
      "memo_chk=%llu",
      u(w.walks_mc), u(w.stop_om), u(w.stop_span), double(w.merge_lost) / lf, u(w.merge_stop), u(w.memo_hit),
      u(w.memo_miss), u(w.memo_chk));
  put(" bulk_runs_pf=%.2f bulk_members_pf=%.1f bulk_ref[", double(w.bulk_runs) / lf, double(w.bulk_members) / lf);
  for (size_t i = 0; i < kGbCount; ++i) put("%s%s", i ? "," : "", kGbNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kGbCount; ++i) put("%s%llu", i ? "," : "", u(w.bulk_ref[i]));
  put(" twin_chk=%llu bind_diff=%llu twin_neg=%llu twin_neg_trip=%llu twin_field[", u(w.twin_chk), u(w.bind_diff),
      u(w.twin_neg), u(w.twin_neg_trip));
  const size_t pn = pf_n < kGwPfMax ? pf_n : kGwPfMax;
  for (size_t i = 0; i < pn; ++i) put("%s%s", i ? "," : "", pf_names[i]);
  put("%s", "]=");
  for (size_t i = 0; i < pn; ++i) put("%s%llu", i ? "," : "", u(w.twin_field[i]));
  put("%s", " l68[");
  for (size_t i = 0; i < kGlCount; ++i) put("%s%s", i ? "," : "", kGlNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kGlCount; ++i) put("%s%llu", i ? "," : "", u(w.l68[i]));
  put(" rdiff_n=%llu rdiff[", u(w.rdiff_n));
  for (size_t i = 0; i < kGrCount; ++i) put("%s%s", i ? "," : "", kGrNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kGrCount; ++i) put("%s%llu", i ? "," : "", u(w.rdiff[i]));
  put("%s", " nowalk[");
  for (size_t i = 0; i < kGnCount; ++i) put("%s%s", i ? "," : "", kGnNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kGnCount; ++i) put("%s%llu", i ? "," : "", u(w.nowalk[i]));
  put("%s", " wpos[");
  for (size_t i = 0; i < kGwpCount; ++i) put("%s%s", i ? "," : "", kGwpNames[i]);
  put("%s", "]=");
  for (size_t i = 0; i < kGwpCount; ++i) put("%s%llu", i ? "," : "", u(w.wpos[i]));
  put(" pre_nat=%llu behind_nat=%llu", u(w.pre_nat), u(w.behind_nat));
  put(" lost=%llu lost_nat=%llu fx_bad=%llu memo_bad=%llu twin_bad=%llu verdict=%s", u(w.lost), u(w.lost_nat),
      u(w.fx_bad), u(w.memo_bad), u(w.twin_bad), GWalkVerdict(w, (c_g & kCgNatives) && (c_g & kCgWalk) && LiveGOn(bits)));
  return std::string(buf, n);
}

}  // namespace quest_ndp
