// The std-only part of the recorder's side records. Renderer glue: quest/cpu/p5_side.inc (included by
// graphics_system.cpp); host test: quest/cpu/tests/p5_side_tests.cpp.
//
// QuestRecDraw: one 128-byte record per assembled command, written by the render worker right before the command
// is retained in the assembly frame (retain_assembled), swapped with the frame (SwapAssemblyFrame) and cleared
// with it (ClearNativeFrameCommands). Record i stands for current_frame_[i]; `cmd` is that command's address
// (the alignment guard: compared with the owner array's pointer, never dereferenced).
//   line 0 (worker, P5-0): guard, merge precheck inputs, type, draw arguments, flags;
//   line 1 (worker, P5-0): lean ids (targets / fixed / material / texset: NEVER the stream-set id, which is
//                          frame-scoped by design), constant ring, A-full window, masks, layout_id (P5-3);
//   line 2 (P5-4): buffers; not allocated until then (the record grows to 192 B with P5-4), kRdBufs clear.
// Template key of P5-3 (design section 8): {targets, fixed, material, texset, layout_id, draw word, restart
// index, device, phase|object, used texture mask}; valid only with gta4_quest_ucp_canon=1 (else fixed ids are
// frame-scoped because of sticky clip-plane words).
//
// Exactness:
//   * the loop's type (bit 2) is the record's copy of command.type (C-rd and check 2 compare it);
//   * the af_skip marks only steer the R5 prefetch (a hint); the skip decision itself is unchanged;
//   * the merge precheck (bit 4) only SKIPS the merge scan when one of the first iteration's break conditions
//     holds for the next command by the record (MergeMayContinue false). It never decides a merge. Invalid or
//     foreign records answer "may" (the scan runs). The terms are the producer's (traces, temporal_instance),
//     the worker's (pipeline / shader / index pointers) and the draw words; the recorder's temporal fields
//     (temporal_scene_binding, temporal_composite_mode) are not used: they stay "may".
//   * the one known recorder-side edit of a record field after the retain (nd_fog.inc sets the fog draw's lean
//     texset to 0 in PrepareFrameTextures) is mirrored into the record (PatchTexset): texset feeds no decision,
//     but C-rd and the P5-3 keys must see the command as it is.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace quest_p5 {

// gta4_quest_p5 / gta4_quest_p5_check bits.
enum P5Bit : uint32_t {
  kBitRec = 1,    // P5-0: the worker writes records (latched per assembly frame); check 1: census + C-rd
  kBitLoop = 2,   // P5-1: the loop's type from the record, af_skip marks steer the R5 prefetch; check 2: skip / type
  kBitMerge = 4,  // P5-1: merge precheck; check 4: the scan still runs every period-th "no" (merge_fn)
  kAllBits = 7,
};

// QuestRecDraw::flags.
enum P5RdFlag : uint32_t {
  kRdValid = 1u << 0,      // the record is filled
  kRdLean = 1u << 1,       // quest_lean_record != 0 (a lean expansion)
  kRdIndexed = 1u << 2,    // CommandType::kDrawIndexedPrimitive
  kRdArgs = 1u << 3,       // bytes hold a whole DrawIndexedPrimitiveCommand (else the argument fields are 0)
  kRdRestart = 1u << 4,    // draw.primitive_restart_enabled
  kRdMergeStop = 1u << 5,  // fire / bulb / phone / tv trace or temporal_instance (producer fields)
  kRdIsoW = 1u << 6,       // MergeStop, a light role, resolve_destination or depth_handoff_source
  kRdRunCand = 1u << 7,    // nd_cmd.window_offset != UINT32_MAX (0 is a valid offset)
  kRdUgly = 1u << 8,       // triangle fan / quad list, or restart in a strip
  kRdVolatile = 1u << 9,   // worker only: the expansion's stream set is volatile
  kRdTransient = 1u << 10, // worker only: the expansion's texture set is transient (texset written as 0)
  kRdBufs = 1u << 11,      // line 2 is filled (P5-4)
  // 12+: reserved for P5-3 (Ps41, Ps9, IsoShader, NoC1a, VcIndep, Index32, DefaultVb15).
};
// Flags only the worker can know (the expansion note): C-rd takes them from the record.
inline constexpr uint32_t kRdWorkerOnly = kRdVolatile | kRdTransient;

// Mirrors of renderer constants (static_assert in p5_side.inc).
inline constexpr uint32_t kTypeIndexed = 16;  // CommandType::kDrawIndexedPrimitive
inline constexpr uint32_t kTypeMarker = 20;   // CommandType::kRenderPhaseMarker
inline constexpr uint32_t kPrimLineStrip = 0x03, kPrimTriangleList = 0x04, kPrimTriangleFan = 0x05,
                          kPrimTriangleStrip = 0x06, kPrimQuadList = 0x0D;  // xenos::PrimitiveType
inline constexpr uint32_t kHintComputed = 0x80000000u, kHintFailed = 0x40000000u;  // quest_required_streams
inline constexpr uint32_t kStreamCount = 17;  // kVertexStreamCount
inline constexpr uint32_t kStreamMask = (1u << kStreamCount) - 1;

// The census reasons (first failing predicate). 1-8: the worker's (in the record), 9-18: the recorder's.
enum P5Why : uint8_t {
  kWhyNone = 0,
  kWhyNotIndexed,  // not in the denominator of s
  kWhyNoArgs,
  kWhyNoLean,      // a lean id (targets / fixed / material / texset) is 0
  kWhyIsoW,
  kWhyRunCand,
  kWhyVolatile,
  kWhyTransient,
  kWhyUgly,
  kWhyQuiet,       // 9: the frame is not quiet (simplified latch)
  kWhyTemporal,    // temporal_scene_binding / temporal_composite_mode / target.temporal_shader
  kWhyPs41,
  kWhyIsoShader,   // water surface PS (the full list is P5-3's)
  kWhyClass,       // NdAfRunClass != None
  kWhyClassUnk,    // no class note for this command (no af-block feed)
  kWhyMerged,      // a merge head (indexed_merge_count_override_)
  kWhyDeferring,   // an A-full lean scope defers its binds
  kWhyOraclePtr,   // nd_la_contrib_ / nd_r4_cmd_ / nd_fog_* / nd_r7_draw_ / nd_cull_draw_ / nd_gc_ind_ / nd_e9_skip_
  kWhyRing,        // constants not from the worker ring
  kWhyCount,
};
inline constexpr const char* kWhyNames[kWhyCount] = {
    "adm",     "not_indexed", "no_args",  "no_lean",    "iso_w", "run_cand",  "volatile",
    "transient", "ugly",      "quiet",    "temporal_live", "ps41", "iso_shader", "class",
    "class_unk", "merged",    "deferring", "oracle_ptr", "ring"};

struct alignas(64) QuestRecDraw {
  // Line 0 (worker, P5-0): guard, merge precheck, type.
  const void* cmd = nullptr;             //   0 &command (== &current_frame_[i]); never dereferenced
  const void* pipeline_state = nullptr;  //   8 command.pipeline_state.get()
  const void* shader_state = nullptr;    //  16 command.shader_state.get()
  const void* ib = nullptr;              //  24 command.index_buffer.get()
  uint8_t type = 0;                      //  32 uint8_t(command.type)
  uint8_t why = 0;                       //  33 P5Why of the worker (WhyOf)
  uint8_t render_phase = 0;              //  34
  uint8_t stream_count = 0;              //  35 popcount of the required streams (0: hint not valid)
  uint32_t flags = 0;                    //  36 P5RdFlag
  uint32_t prim = 0;                     //  40 draw.primitive_type (the whole word)
  int32_t base_vertex = 0;               //  44
  uint32_t start_index = 0;              //  48
  uint32_t index_count = 0;              //  52
  uint32_t restart_index = 0;            //  56
  uint32_t device = 0;                   //  60 draw.device
  // Line 1 (worker, P5-0): lean ids, ring, window.
  uint64_t targets = 0;                  //  64 QuestDrawKey (NOT the stream set)
  uint64_t fixed = 0;                    //  72
  uint64_t material = 0;                 //  80
  uint64_t texset = 0;                   //  88 0 when transient
  uint32_t vs_off = 0;                   //  96 worker_vertex_constants_offset
  uint32_t ps_off = 0;                   // 100 worker_pixel_constants_offset
  uint32_t ring_serial = 0;              // 104 worker_ring_serial
  uint32_t window_offset = 0;            // 108 nd_cmd.window_offset (UINT32_MAX = none)
  uint32_t used_texture_mask = 0;        // 112
  uint32_t render_phase_object = 0;      // 116
  uint64_t layout_id = 0;                // 120 P5-3: exact intern of the stream layout content; 0 until then
  // Line 2 (P5-4: tmpl_id, ib_gen, env, env_hash, vb[2]) is not allocated until P5-4 writes it (a third of
  // every record would be zero writes, ~3430 x 64 B per frame); kRdBufs stays clear.
};
static_assert(sizeof(void*) == 8, "64-bit only");
static_assert(sizeof(QuestRecDraw) == 128 && alignof(QuestRecDraw) == 64);
static_assert(offsetof(QuestRecDraw, type) == 32 && offsetof(QuestRecDraw, flags) == 36 &&
              offsetof(QuestRecDraw, device) == 60 && offsetof(QuestRecDraw, targets) == 64 &&
              offsetof(QuestRecDraw, vs_off) == 96 && offsetof(QuestRecDraw, layout_id) == 120);

// The compared fields, in order (CompareRec returns the first differing one).
#define QUEST_P5_FIELDS(X)                                                                                         \
  X(kFCmd, "cmd", cmd) X(kFPipe, "pipe", pipeline_state) X(kFShader, "shader", shader_state) X(kFIb, "ib", ib)    \
  X(kFType, "type", type) X(kFWhy, "why", why) X(kFPhase, "phase", render_phase)                                 \
  X(kFStreams, "streams", stream_count) X(kFFlags, "flags", flags) X(kFPrim, "prim", prim)                       \
  X(kFBase, "base", base_vertex) X(kFStart, "start", start_index) X(kFCount, "count", index_count)               \
  X(kFRestartIdx, "restart_idx", restart_index) X(kFDevice, "device", device) X(kFTargets, "targets", targets)   \
  X(kFFixed, "fixed", fixed) X(kFMaterial, "material", material) X(kFTexset, "texset", texset)                   \
  X(kFVsOff, "vs_off", vs_off) X(kFPsOff, "ps_off", ps_off) X(kFRing, "ring", ring_serial)                       \
  X(kFWindow, "window", window_offset) X(kFUsed, "used_mask", used_texture_mask)                                 \
  X(kFPhaseObj, "phase_obj", render_phase_object) X(kFLayout, "layout", layout_id)

#define QUEST_P5_ENUM(e, n, m) e,
enum P5Field : uint32_t { QUEST_P5_FIELDS(QUEST_P5_ENUM) kFieldCount };
#undef QUEST_P5_ENUM
#define QUEST_P5_NAME(e, n, m) n,
inline constexpr const char* kFieldNames[kFieldCount] = {QUEST_P5_FIELDS(QUEST_P5_NAME)};
#undef QUEST_P5_NAME

inline uint32_t PopCount(uint32_t v) {  // (no <bit>: the header must also parse nested in a namespace)
  uint32_t n = 0;
  for (; v; v &= v - 1) ++n;
  return n;
}

// The worker's first failing admission predicate (P5Why 1-8; 0 = admitted by the worker).
inline uint8_t WhyOf(const QuestRecDraw& r) {
  const uint32_t f = r.flags;
  if (!(f & kRdIndexed)) return kWhyNotIndexed;
  if (!(f & kRdArgs)) return kWhyNoArgs;
  if (!r.targets || !r.fixed || !r.material || (!r.texset && !(f & kRdTransient))) return kWhyNoLean;
  if (f & kRdIsoW) return kWhyIsoW;
  if (f & kRdRunCand) return kWhyRunCand;
  if (f & kRdVolatile) return kWhyVolatile;
  if (f & kRdTransient) return kWhyTransient;
  if (f & kRdUgly) return kWhyUgly;
  return kWhyNone;
}

// The lean expansion's facts only the worker sees (QuestLeanExpandRecord), for the command at `cmd`.
struct ExpandNote {
  const void* cmd = nullptr;
  bool transient = false;
  bool vol = false;
};

// The record of a command (the worker at retain; the recorder's C-rd refill with note == nullptr). `Draw` is
// DrawIndexedPrimitiveCommand (the host test passes a struct with the same field names); `C` the command type.
// Reads only fields the producer / the worker wrote before the retain (C-rd proves they do not change after it).
// Built in a local and stored once by the caller (no second zeroing of the vector slot).
template <typename Draw, typename C>
QuestRecDraw MakeRec(const C& c, const ExpandNote* note) {
  QuestRecDraw r;
  r.cmd = &c;
  const uint32_t type = uint32_t(c.type);
  r.type = uint8_t(type);
  uint32_t flags = kRdValid;
  if (c.quest_lean_record) flags |= kRdLean;
  if (c.fire_trace || c.bulb_trace || c.phone_trace || c.tv_trace || c.temporal_instance) flags |= kRdMergeStop;
  if (type == kTypeIndexed) {
    flags |= kRdIndexed;
    r.pipeline_state = c.pipeline_state.get();
    r.shader_state = c.shader_state.get();
    r.ib = c.index_buffer.get();
    r.render_phase = uint8_t(c.render_phase);
    const uint32_t hint = c.quest_required_streams;
    if ((hint & kHintComputed) && !(hint & kHintFailed) && c.quest_hint_state == c.pipeline_state.get())
      r.stream_count = uint8_t(PopCount(hint & kStreamMask));
    if (c.bytes.size() >= sizeof(Draw)) {
      Draw d;
      std::memcpy(static_cast<void*>(&d), c.bytes.data(), sizeof(d));
      flags |= kRdArgs;
      r.prim = d.primitive_type;
      r.base_vertex = d.base_vertex;
      r.start_index = d.start_index;
      r.index_count = d.index_count;
      r.restart_index = d.primitive_restart_index;
      r.device = d.device;
      if (d.primitive_restart_enabled) flags |= kRdRestart;
      const bool strip = r.prim == kPrimLineStrip || r.prim == kPrimTriangleStrip || r.prim == kPrimTriangleFan;
      if (r.prim == kPrimTriangleFan || r.prim == kPrimQuadList || ((flags & kRdRestart) && strip)) flags |= kRdUgly;
    }
    if ((flags & kRdMergeStop) || uint32_t(c.lighting.role) != 0 || c.resolve_destination || c.depth_handoff_source)
      flags |= kRdIsoW;
    r.window_offset = c.nd_cmd.window_offset;
    if (r.window_offset != UINT32_MAX) flags |= kRdRunCand;
    r.targets = c.quest_draw_key.targets;
    r.fixed = c.quest_draw_key.fixed;
    r.material = c.quest_draw_key.material;
    r.texset = c.quest_draw_key.texset;
    r.vs_off = c.worker_vertex_constants_offset;
    r.ps_off = c.worker_pixel_constants_offset;
    r.ring_serial = c.worker_ring_serial;
    r.used_texture_mask = c.used_texture_mask;
    r.render_phase_object = c.render_phase_object;
  }
  if (note && note->cmd == &c) {
    if (note->vol) flags |= kRdVolatile;
    if (note->transient) {
      flags |= kRdTransient;
      r.texset = 0;
    }
  }
  r.flags = flags;
  r.why = WhyOf(r);
  return r;
}
template <typename Draw, typename C>
void FillRec(const C& c, const ExpandNote* note, QuestRecDraw& r) {
  r = MakeRec<Draw>(c, note);
}

// C-rd: the first field where the record `rd` differs from the refill `ref` (-1 = equal). The worker-only flags
// come from `rd` (ref gets them, its texset masked when transient and its why recomputed); everything else must
// be equal byte for byte.
inline int CompareRec(const QuestRecDraw& rd, QuestRecDraw ref) {
  ref.flags = (ref.flags & ~kRdWorkerOnly) | (rd.flags & kRdWorkerOnly);
  if (ref.flags & kRdTransient) ref.texset = 0;
  ref.why = WhyOf(ref);
#define QUEST_P5_CMP(e, n, m) \
  if (std::memcmp(&rd.m, &ref.m, sizeof(rd.m)) != 0) return int(e);
  QUEST_P5_FIELDS(QUEST_P5_CMP)
#undef QUEST_P5_CMP
  return -1;
}

// Negative control of C-rd: change field k only (its first byte xor 0x5A; for flags bits 1/3/4/6, none of them
// worker-only), so CompareRec(mutated, original) must return k.
inline void Mutate(QuestRecDraw& r, uint32_t k) {
#define QUEST_P5_MUT(e, n, m) \
  if (k == uint32_t(e)) reinterpret_cast<uint8_t*>(&r.m)[0] ^= 0x5Au;
  QUEST_P5_FIELDS(QUEST_P5_MUT)
#undef QUEST_P5_MUT
}

// ---- merge precheck (P5-1, bit 4) -----------------------------------------------------------------------------
// The head of the scan (the loop's command i, read from the command on the recorder): its pipeline / shader /
// index pointers and draw words; next_start = start + count (uint32 wrap as the scan's), count = its index count.
struct MergeHead {
  const void* ps = nullptr;
  const void* ss = nullptr;
  const void* ib = nullptr;
  uint32_t prim = 0;
  int32_t base = 0;
  uint32_t next_start = 0;
  uint32_t count = 0;
};
// The ten break conditions of the scan's first iteration this precheck mirrors (graphics_system.cpp, block
// "Consecutive triangle-list draws"): 0 type, 1 traces / temporal_instance, 2 pipeline_state, 3 shader_state,
// 4 index_buffer, 5 primitive_type, 6 base_vertex, 7 start_index, 8 index_count 0, 9 index count overflow.
inline constexpr uint32_t kMergeConds = 10;
// false = the scan breaks at the next command for sure (it cannot merge); true = it may continue (the scan runs).
inline bool MergeMayContinue(const QuestRecDraw& n, const MergeHead& h) {
  if (!(n.flags & kRdValid)) return true;
  if (n.type != kTypeIndexed) return false;
  if (n.flags & kRdMergeStop) return false;
  if (n.pipeline_state != h.ps || n.shader_state != h.ss || n.ib != h.ib) return false;
  if (!(n.flags & kRdArgs)) return true;  // the scan reads the bytes as they are: never conclude from them
  if (n.prim != h.prim || n.base_vertex != h.base || n.start_index != h.next_start || !n.index_count ||
      h.count > UINT32_MAX - n.index_count)
    return false;
  return true;
}
// Negative controls: Repair makes every condition hold ("may"); false when the head cannot be continued at all
// (count 0 or UINT32_MAX: no control). Break repairs and then violates condition j ("no").
inline bool MergeRepair(QuestRecDraw& n, const MergeHead& h) {
  if (!h.count || h.count == UINT32_MAX) return false;
  n.flags = (n.flags | kRdValid | kRdIndexed | kRdArgs) & ~kRdMergeStop;
  n.type = uint8_t(kTypeIndexed);
  n.pipeline_state = h.ps;
  n.shader_state = h.ss;
  n.ib = h.ib;
  n.prim = h.prim;
  n.base_vertex = h.base;
  n.start_index = h.next_start;
  n.index_count = 1;
  return true;
}
inline const void* FlipPtr(const void* p) {
  return reinterpret_cast<const void*>(reinterpret_cast<uintptr_t>(p) ^ 0x40u);
}
inline bool MergeBreak(QuestRecDraw& n, const MergeHead& h, uint32_t j) {
  if (!MergeRepair(n, h)) return false;
  switch (j % kMergeConds) {
    case 0: n.type = uint8_t(kTypeIndexed + 1); break;
    case 1: n.flags |= kRdMergeStop; break;
    case 2: n.pipeline_state = FlipPtr(n.pipeline_state); break;
    case 3: n.shader_state = FlipPtr(n.shader_state); break;
    case 4: n.ib = FlipPtr(n.ib); break;
    case 5: n.prim ^= 1u; break;
    case 6: n.base_vertex ^= 1; break;
    case 7: n.start_index ^= 1u; break;
    case 8: n.index_count = 0; break;
    default: n.index_count = UINT32_MAX - h.count + 1u; break;  // h.count + it overflows
  }
  return true;
}

// ---- census key (log only) ------------------------------------------------------------------------------------
inline uint64_t Mix(uint64_t h, uint64_t v) {  // as quest_e4::Mix
  uint64_t z = h ^ (v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2));
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
  return z ^ (z >> 31);
}
inline constexpr uint64_t kSeed = 0x50355F5349444530ull;  // "P5_SIDE0"
// K = {targets, fixed, material, texset, layout content hash, prim, restart, restart index, device, phase|object,
// used mask}: the P5-3 template key with the layout's CONTENT hash in place of layout_id (never the stream set).
inline uint64_t KeyOf(const QuestRecDraw& r, uint64_t layout_hash) {
  uint64_t h = Mix(kSeed, r.targets);
  h = Mix(h, r.fixed);
  h = Mix(h, r.material);
  h = Mix(h, r.texset);
  h = Mix(h, layout_hash);
  h = Mix(h, uint64_t(r.prim) | (uint64_t((r.flags & kRdRestart) != 0) << 32));
  h = Mix(h, uint64_t(r.restart_index) | (uint64_t(r.device) << 32));
  h = Mix(h, uint64_t(r.render_phase) | (uint64_t(r.render_phase_object) << 8));
  h = Mix(h, r.used_texture_mask);
  return h ? h : 1;
}

// ---- window counters and the line ------------------------------------------------------------------------------
enum Counter : uint32_t {
  kFramesRec, kNoRec, kSizeMm, kMisalign, kForeign,
  kTrans, kCenOther, kAdm, kKdSum, kKdFrames, kKpN, kKp1, kKp2, kAkpN, kAkp2,
  kMark, kSkipRd, kPf4, kPf2, kPf1,
  kMgPre, kMgNo, kMgSkip, kMgInval, kMgScanChk, kMgMerged,
  kRdN, kSkipN, kSkipBad, kAfmMiss, kMergeFn, kNcPlanted, kNcCaught, kNcMiss, kMncPlanted, kMncCaught, kMncMiss,
  kRdBadAny,
  kTncPlanted, kTncCaught, kTncMiss,  // check 2's controls (TypeControlCaught, SkipperTypeControl)
  kKeyEdit,                           // recorder edits of a retained command's lean key mirrored (PatchTexset)
  kCount,
};
struct Window {
  std::array<uint64_t, kCount> c{};
  std::array<uint64_t, kWhyCount> why{};
  std::array<uint64_t, kFieldCount> rd_bad{};
};
// The must-be-zero counters (bad=1 when any is not 0).
inline uint64_t BadCount(const Window& w) {
  return w.c[kRdBadAny] + w.c[kMisalign] + w.c[kSkipBad] + w.c[kAfmMiss] + w.c[kMergeFn] + w.c[kNcMiss] +
         w.c[kMncMiss] + w.c[kTncMiss];
}
// The first nonzero must-be-zero counter, for the AUTO-OFF line ("" when none).
inline std::string FirstBad(const Window& w) {
  for (uint32_t f = 0; f < kFieldCount; ++f)
    if (w.rd_bad[f]) return std::string("rd_bad:") + kFieldNames[f];
  if (w.c[kMisalign]) return "misalign";
  if (w.c[kSkipBad]) return "skip_bad";
  if (w.c[kAfmMiss]) return "afm_miss";
  if (w.c[kMergeFn]) return "merge_fn";
  if (w.c[kNcMiss]) return "nc_miss";
  if (w.c[kMncMiss]) return "mnc_miss";
  if (w.c[kTncMiss]) return "tnc_miss";
  return "";
}
struct LineHead {
  uint64_t serial = 0;
  double seconds = 0;
  uint64_t frames = 0;  // recorder frames of the window (P5RecEndFrame with p5 or check on)
  uint32_t bits = 0;    // gta4_quest_p5 as latched (after AUTO-OFF)
  uint32_t chk = 0;     // gta4_quest_p5_check
  uint32_t ucp = 0;     // gta4_quest_ucp_canon (recorder latch)
  bool auto_off = false;
  uint64_t wrk_writes = 0;  // worker records written in the window
  uint64_t wrk_ns = 0;      // sampled write time (wall ns, every 64th write)
  uint64_t wrk_ns_n = 0;
};
inline std::string Fmt(const char* f, double v) {
  char b[64];
  std::snprintf(b, sizeof(b), f, v);
  return b;
}
inline std::string Ratio(uint64_t a, uint64_t b) { return b ? Fmt("%.3f", double(a) / double(b)) : "na"; }
// GTA4CPU p5 w= s= frames= bits= chk= ucp= auto_off= | rec ... | wrk ... | cen ... | af ... | mg ... | chk ...
inline std::string FormatLine(const LineHead& h, const Window& w) {
  const auto& c = w.c;
  const auto u = [](uint64_t v) { return std::to_string(v); };
  std::string s = "GTA4CPU p5 w=" + u(h.serial) + " s=" + Fmt("%.1f", h.seconds) + " frames=" + u(h.frames) +
                  " bits=" + u(h.bits) + " chk=" + u(h.chk) + " ucp=" + u(h.ucp) + " auto_off=" + u(h.auto_off);
  s += " | rec frames_rec=" + u(c[kFramesRec]) + " norec=" + u(c[kNoRec]) + " size_mm=" + u(c[kSizeMm]) +
       " misalign=" + u(c[kMisalign]) + " foreign=" + u(c[kForeign]) + " key_edit=" + u(c[kKeyEdit]);
  s += " | wrk writes=" + u(h.wrk_writes) + " ns_per=" + (h.wrk_ns_n ? Fmt("%.1f", double(h.wrk_ns) / double(h.wrk_ns_n)) : std::string("na"));
  std::string why;
  for (uint32_t r = 1; r < kWhyCount; ++r) {
    if (!w.why[r]) continue;
    if (!why.empty()) why += ',';
    why += std::string(kWhyNames[r]) + ':' + u(w.why[r]);
  }
  s += " | cen trans=" + u(c[kTrans]) + " cen_other=" + u(c[kCenOther]) + " adm=" + u(c[kAdm]) +
       " s%=" + (c[kTrans] ? Fmt("%.1f", 100.0 * double(c[kAdm]) / double(c[kTrans])) : std::string("na")) +
       " why=" + (why.empty() ? std::string("-") : why) +
       " kd=" + (c[kKdFrames] ? Fmt("%.1f", double(c[kKdSum]) / double(c[kKdFrames])) : std::string("na")) +
       " kp1=" + Ratio(c[kKp1], c[kKpN]) + " kp2=" + Ratio(c[kKp2], c[kKpN]) + " akp2=" + Ratio(c[kAkp2], c[kAkpN]) +
       " kpn=" + u(c[kKpN]) + " akpn=" + u(c[kAkpN]);
  const uint64_t used = c[kSkipRd] > c[kAfmMiss] ? c[kSkipRd] - c[kAfmMiss] : 0;
  s += " | af mark=" + u(c[kMark]) + " skip_rd=" + u(c[kSkipRd]) + " stale=" + u(c[kMark] > used ? c[kMark] - used : 0) +
       " pf_skip=" + u(c[kPf4]) + "/" + u(c[kPf2]) + "/" + u(c[kPf1]);
  s += " | mg pre=" + u(c[kMgPre]) + " no=" + u(c[kMgNo]) + " skip=" + u(c[kMgSkip]) + " inval=" + u(c[kMgInval]) +
       " scan_chk=" + u(c[kMgScanChk]) + " merged=" + u(c[kMgMerged]);
  std::string bad;
  for (uint32_t f = 0; f < kFieldCount; ++f) {
    if (!w.rd_bad[f]) continue;
    if (!bad.empty()) bad += ',';
    bad += std::string(kFieldNames[f]) + ':' + u(w.rd_bad[f]);
  }
  s += " | chk rd_n=" + u(c[kRdN]) + " rd_bad=" + (bad.empty() ? std::string("0") : bad) + " skip_n=" + u(c[kSkipN]) +
       " skip_bad=" + u(c[kSkipBad]) + " afm_miss=" + u(c[kAfmMiss]) + " merge_fn=" + u(c[kMergeFn]) +
       " nc=" + u(c[kNcCaught]) + "/" + u(c[kNcPlanted]) + " nc_miss=" + u(c[kNcMiss]) + " mnc=" + u(c[kMncCaught]) +
       "/" + u(c[kMncPlanted]) + " mnc_miss=" + u(c[kMncMiss]) + " tnc=" + u(c[kTncCaught]) + "/" +
       u(c[kTncPlanted]) + " tnc_miss=" + u(c[kTncMiss]) + " bad=" + u(BadCount(w) != 0);
  return s;
}

// ---- record vectors: the swap / clear state machine (graphics_system.cpp SwapAssemblyFrame /
// ClearNativeFrameCommands; host test part 10) -----------------------------------------------------------------
// Records of one frame vector (assembly_frame_ or current_frame_): recs[i] stands for frame[i] while `on`.
struct RecVec {
  std::vector<QuestRecDraw> recs;
  bool on = false;
};
// SwapAssemblyFrame (worker, recorder idle), right after current_frame_.swap(assembly_frame_): the records and
// their flag follow their frame. A new assembly (empty after the swap) takes `latch` (bit 1 now); the
// recorder_sync swap pair therefore keeps the flag of a partly assembled frame (it swaps back with it).
inline void SwapRecs(RecVec& assembly, RecVec& frame, bool assembly_empty, bool latch) {
  assembly.recs.swap(frame.recs);
  const bool on = assembly.on;
  assembly.on = frame.on;
  frame.on = on;
  if (assembly_empty) {
    assembly.recs.clear();
    assembly.on = latch;
  }
}
// ClearNativeFrameCommands: the frame's records go with it.
inline void ClearRecs(RecVec& frame) {
  frame.recs.clear();
  frame.on = false;
}

// A recorder-side edit of a retained command's lean texset (nd_fog.inc own_bindings and its restart restore set
// fog.quest_draw_key.texset after the worker wrote the record): the record follows the command, so C-rd and the
// P5-3 keys see the command as it is. `hint` = the likely index (SIZE_MAX: none). Returns the record's index,
// SIZE_MAX when `cmd` has none (not a frame command, e.g. a temporal prefilter).
inline size_t PatchTexset(std::vector<QuestRecDraw>& recs, const void* cmd, size_t hint, uint64_t texset) {
  size_t i = hint < recs.size() && recs[hint].cmd == cmd ? hint : SIZE_MAX;
  for (size_t k = 0; i == SIZE_MAX && k < recs.size(); ++k)
    if (recs[k].cmd == cmd) i = k;
  if (i == SIZE_MAX) return i;
  QuestRecDraw& r = recs[i];
  if (r.flags & kRdIndexed) {  // (FillRec reads the lean ids of indexed draws only)
    r.texset = (r.flags & kRdTransient) ? 0 : texset;
    r.why = WhyOf(r);
  }
  return i;
}

// ---- check 2 (the loop type) ------------------------------------------------------------------------------------
// The loop's type is the record's: bad when it differs from the command's full type (the record's byte against
// the whole uint32: no truncation hides a wide type; graphics_system.cpp static_asserts every type < 256).
inline bool TypeBad(uint8_t rd_type, uint32_t cmd_type) { return uint32_t(rd_type) != cmd_type; }
// Control of the predicate: a planted wrong record type (rd ^ 1) must be flagged by TypeBad.
inline bool TypeControlCaught(uint8_t rd_type, uint32_t cmd_type) {
  return TypeBad(uint8_t(rd_type ^ 1u), cmd_type);
}
// Control of the type's use: with a head's members pending and `cmd` not the next one, NdAfHeadSkipper::Step
// decides by is_marker alone, so the flipped marker-ness must change its decision (two copies stepped).
// -1 = not applicable (nothing pending, or `cmd` is the next member: is_marker is not read), 1 caught, 0 missed.
template <typename Skipper>
int SkipperTypeControl(const Skipper& s, const void* cmd, uint8_t rd_type) {
  if (!s.pending || s.next >= s.commands.size() || s.commands[s.next] == cmd) return -1;
  Skipper a = s, b = s;
  const bool marker = rd_type == kTypeMarker;
  return a.Step(cmd, marker) != b.Step(cmd, !marker) ? 1 : 0;
}

// ---- merge gate: the precheck's glue around the scan (P5-1 bit 4 / check 4; host test part 11) ----------------
struct MergeGate {
  bool after = false;  // Before ran and the scan runs: After counts
  bool chk = false;    // ... and it is a check iteration (the precheck said "no", the scan runs anyway)
  uint32_t chk_ctr = 0, mnc_no = 0, mnc_may = 0, mnc_j = 0;
  void FrameReset() { after = chk = false; }
  // Before the indexed merge scan of a head. `next`: the neighbour's record (nullptr: the frame's records are not
  // valid). true = skip the scan (the record proves a break of its first iteration). Never true without `bit`
  // or in a check iteration (the scan then runs and After verifies it did not merge).
  bool Before(const QuestRecDraw* next, const void* next_cmd, const MergeHead& head, bool bit, bool check,
              uint32_t period, Window& w) {
    after = true;
    chk = false;
    if (!next) return false;
    auto& c = w.c;
    ++c[kMgPre];
    if (!(next->flags & kRdValid) || next->cmd != next_cmd) {
      ++c[kMgInval];
      return false;
    }
    const bool may = MergeMayContinue(*next, head);
    if (check) {
      // Negative controls of the predicate: a repaired copy of a "no" must answer "may", a broken copy of a
      // "may" (one condition at a time, in turn) "no".
      QuestRecDraw copy = *next;
      if (!may && (++mnc_no & 63u) == 0 && MergeRepair(copy, head)) {
        ++c[kMncPlanted];
        ++c[MergeMayContinue(copy, head) ? kMncCaught : kMncMiss];
      } else if (may && (++mnc_may & 63u) == 0 && MergeBreak(copy, head, mnc_j++)) {
        ++c[kMncPlanted];
        ++c[!MergeMayContinue(copy, head) ? kMncCaught : kMncMiss];
      }
    }
    if (may) return false;
    ++c[kMgNo];
    if (!bit) {
      if (check) {  // check only: the scan runs anyway, so every "no" is verified
        chk = true;
        ++c[kMgScanChk];
      }
      return false;
    }
    if (check && ++chk_ctr >= period) {
      chk_ctr = 0;
      chk = true;
      ++c[kMgScanChk];
      return false;
    }
    ++c[kMgSkip];
    after = false;  // no scan
    return true;
  }
  // After the scan (Before returned false): merges seen; true = merge_fn (a check iteration's scan merged).
  bool After(size_t merged_count, Window& w) {
    after = false;
    bool fn = false;
    if (merged_count > 1) {
      ++w.c[kMgMerged];
      if (chk) {
        ++w.c[kMergeFn];
        fn = true;
      }
    }
    chk = false;
    return fn;
  }
};

// ---- census entries (log only; host test part 12) ---------------------------------------------------------------
struct CenEntry {
  uint8_t why = 0;  // P5Why (0 = admitted)
  bool keyed = false, kp1 = false, kp2 = false;
};
inline void CenApply(Window& w, const CenEntry& e, uint64_t d) {  // d = 1 adds, ~0 (-1) takes it back
  auto& c = w.c;
  c[kTrans] += d;
  if (e.keyed) {
    c[kKpN] += d;
    if (e.kp1) c[kKp1] += d;
    if (e.kp2) c[kKp2] += d;
    if (!e.why) {
      c[kAkpN] += d;
      if (e.kp2) c[kAkp2] += d;
    }
  }
  if (e.why) w.why[e.why] += d;
  else c[kAdm] += d;
}
// One entry per loop index: a second census of the same command (RecordIndexedPrimitive again after a merge fell
// back) replaces the first (the draw recorded is the second one).
struct CenLast {
  size_t i = SIZE_MAX;
  CenEntry e;
};
inline void CenCount(Window& w, CenLast& last, size_t i, const CenEntry& e) {
  if (last.i == i) CenApply(w, last.e, ~uint64_t(0));
  CenApply(w, e, 1);
  last.i = i;
  last.e = e;
}

}  // namespace quest_p5
