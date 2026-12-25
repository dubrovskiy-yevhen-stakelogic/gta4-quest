// Track C, C-0/C-1 worker shadow: the std-only types of the native draw path ("ndp") -- the cvar bits, the draw
// classes, the admission gates, the item word, the native draw record NdpDraw and its check-side facts NdpFacts, their
// comparison (the WORKER-INPUT facet "W" of O-NDP), the controls, the window counters, the GTA4C line and its verdict.
// No renderer type, no include outside std: included at global scope by graphics_system.cpp (next to the lane headers)
// and by the host test quest/ndp/tests/ndp_tests.cpp (bash quest/ndp/tests/run_ndp_tests.sh). The renderer glue is
// quest/ndp/ndp.inc.
//
// C-1 LIVE: bit 1024 records the admitted atlas casters natively (quest/ndp/ndp_live.h / ndp_live.inc); the rest of
// this header is the shadow below, which the live path's admission reuses.
// AS BUILT: SCAFFOLDING, not C-1. The worker side only -- admission of every lean record of the C-1 classes (G-buffer
// families incl. the A-full members and heads, shadow-atlas casters), the NdpDraw build from the record and its interns
// BEFORE the expansion (where the native path would build it; timed 1 of 64), and on check frames the comparison of
// that build with the expansion the old path still makes (the W facet: field_bad[...] and the record-made NdLiteFacts
// against the command-made ones, lite_bad[...]). The recorder still records the expansion: NO native draw is recorded,
// no NativeCommand / expansion is skipped (the C-1 CPU gain is 0 here; recorder half 0 %).
//
// WHAT THE W FACET CAN AND CANNOT SHOW: most compared fields are COPIES of the same record / worker values on both
// sides, or are made equal by the admission gates; only a few are DERIVED independently (kFieldSrc). A W PASS says the
// build reads the same inputs as the expansion and the derived fields agree; it says nothing about the vkCmd stream,
// the journal or the pixels (those facets need the recorder half). Never report it as "O-NDP PASS" or as evidence that
// C-1 is exact.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <type_traits>

namespace quest_ndp {

// ---- gta4_quest_c bits ----
enum : uint32_t {
  kBitShadow = 1,     // the worker shadow: admission + NdpDraw build + census (log only)
  kBitG = 2,          // C-1 G-buffer families + A-full members / heads (live NOT built: shadow class select)
  kBitAtlas = 4,      // C-1 atlas casters (shadow class select; recorded LIVE with bit 1024, ndp_live.h)
  kBitRefl = 8,       // C-2 (not built)
  kBitUp = 16,        // C-3 (not built)
  kBitLight = 32,     // C-4 (not built)
  kBitTitle = 64,     // C-5 (not built)
  kBitFixed = 128,    // C-6 (not built)
  kBitOracle = 256,   // W facet check frames
  kBitNc = 512,       // controls (gta4_quest_c_nc mask; never in fps runs)
  // C-1 LIVE (quest/ndp/ndp_live.h): admitted shadow-atlas casters are NOT expanded into NativeCommands; the
  // recorder records them from their records (bit 1024). 2048 = O-CL (the atlas twin oracle on every N-th live frame
  // with a carrier), 4096 = its negative control (path B drops one native draw: must FAIL).
  kBitLive = 1024,
  kBitLiveOracle = 2048,
  kBitLiveNeg = 4096,
  // C-1 T1: with 1024, the textured / PS shadow casters (alpha cut-outs, VsTex) are live too; their binding-walk
  // results come from per-texset binding HOLDERS the recorder's texture walk prepares at the carrier
  // (quest/ndp/ndp_bind.inc). Meaningful only together with 1024 (LiveTexOn, ndp_live.h); 16384 is reserved for the
  // later G bit (not built).
  kBitLiveTex = 8192,
  // With 1024, the native atlas casters that link are drawn as A-full SH3 SEGMENTS at the carrier (members deferred,
  // one vkCmdDrawIndexed per segment over cached compact blocks, record windows filled by GPU copies from the worker
  // ring) instead of one by one (LiveShOn, ndp_live.h; the recorder glue quest/ndp/ndp_sh.inc, the std-only planner
  // quest/ndp/ndp_sh.h). Meaningful only together with 1024.
  // S2: 16384 (kBitLiveG), with 1024 | 8192 (LiveGOn), the G-buffer A-full members as native records behind an old-path
  // head (quest/ndp/ndp_g.h). S2 kept it outside kBitsKnown (masked off wherever the cvar was read); S2, where the code
  // that reads it lands, makes it known and built. (S2: the worker G path reads it now -- 16384 is known and built:
  // 65535 is the cvar range.)
  kBitLiveG = 16384,
  kBitLiveSh = 32768,
  kBitsKnown = 16383 | kBitLiveG | kBitLiveSh,
  kBitsBuilt = kBitShadow | kBitG | kBitAtlas | kBitOracle | kBitNc | kBitLive | kBitLiveOracle | kBitLiveNeg |
               kBitLiveTex | kBitLiveG | kBitLiveSh,
  kBitsNotBuilt = kBitRefl | kBitUp | kBitLight | kBitTitle | kBitFixed,
};

// The G slice is on with 16384 latched together with 1024 | 8192 (every G draw is textured: T1's binding holders are
// mandatory). The worker's latch also needs T1 itself latched (g_ndp_live_tex: off under the hot-cache validation),
// else the frame's G reason is kGfTex (ndp_g.h).
constexpr bool LiveGOn(uint32_t bits) {
  return (bits & (kBitLive | kBitLiveTex | kBitLiveG)) == (kBitLive | kBitLiveTex | kBitLiveG);
}
// The classes the shadow admits under latched bits (bits 2 / 4 select; neither = both C-1 classes; the live bit alone
// selects the atlas: it is the only class recorded live). S2: under LiveGOn the G class is added AFTER the selection
// (the live aliases carry bit 4, so the early return would drop G); every value without 16384 is unchanged.
constexpr uint32_t ClassBitsOf(uint32_t bits) {
  const uint32_t g = LiveGOn(bits) ? uint32_t(kBitG) : 0u;
  const uint32_t sel = bits & (kBitG | kBitAtlas);
  if (sel) return sel | g;
  return (bits & kBitLive) ? uint32_t(kBitAtlas | g) : uint32_t(kBitG | kBitAtlas);
}

// ---- draw classes (flags) ----
// G = RenderPhase::kSceneToGBuffer with a PS; atlas = a VS-only material drawn into shadow-map targets
// (NdShtShadowTargets: no RT0, a square depth surface >= 512; before, any VS-only material in any phase was admitted).
enum Cls : uint8_t { kClsG, kClsAtlas, kClsCount };
inline constexpr std::array<const char*, kClsCount> kClsNames{"g", "atlas"};
// Strata (NC-1 "per class": G single, A-full member, A-full head, atlas single). Members and heads of either class
// are their own strata; a head found one draw late (the writer places it as slot 0 of the NEXT draw's window) is
// counted when that draw is written.
enum NcCls : uint8_t { kNcG, kNcMember, kNcHead, kNcAtlas, kNcClsCount };
inline constexpr std::array<const char*, kNcClsCount> kNcClsNames{"g", "mem", "head", "atlas"};

// ---- admission gates, in order (C-1 "Worker: NdpAdmit with class gates"); the first failure is counted ----
enum Adm : uint8_t {
  kAdmOk,
  kAdmFrame,   // frame latch: not pipelined, or a frame mode the native path refuses (stats / e4 / p5 / m46)
  kAdmRec,     // not a lean DIP, audited, compare refs, transient texset, volatile / missing stream set, TitleOpt
  kAdmPre,     // the expansion's preconditions: ring constants info, ring mapping, interns, material id
  kAdmMat,     // material: plan role / water / temporal / light role / ps41 / L-a contribution (VsOnly, VsTex in)
  kAdmCls,     // not a C-1 class (G = SceneToGBuffer with a PS; atlas = VS-only into shadow targets) or not selected
  kAdmPhase,   // the record's phase / object differ from the worker's phase stack top (a DIVERGENCE, reported)
  kAdmIso,     // a lighting role or a light trace
  kAdmDyntex,  // a texset stage resource is not a guest snapshot, is GPU-produced or a packed depth alias (deviation)
  kAdmXcheck,  // the worker's Set* state differs from the record (M2 gate 5) or the M1 guard (a DIVERGENCE, reported)
  kAdmCount
};
inline constexpr std::array<const char*, kAdmCount> kAdmNames{"ok",  "frame", "rec",    "pre",   "mat",
                                                              "cls", "phase", "iso", "dyntex", "xcheck"};

// ---- the item word (NdpItem: kind:4 | index:28). Built for the host model and the census; the frame item
// array of C-0 is not built. ----
enum ItemKind : uint8_t { kItemCmd = 0, kItemDraw = 1, kItemRunHead = 2 };
struct NdpItem {
  uint32_t word = 0;
  static constexpr uint32_t kIndexMask = (1u << 28) - 1;
  static constexpr NdpItem Make(ItemKind kind, uint32_t index) {
    return NdpItem{uint32_t(kind) << 28 | (index & kIndexMask)};
  }
  constexpr ItemKind kind() const { return ItemKind(word >> 28); }
  constexpr uint32_t index() const { return word & kIndexMask; }
};
static_assert(sizeof(NdpItem) == 4 && std::is_trivially_copyable_v<NdpItem>);
// Id(i): a native item's identity never equals a command address (bit 63 set; user-space addresses never carry it
// on the supported targets).
constexpr uint64_t ItemId(uint32_t item_index) { return uint64_t(1) << 63 | item_index; }

// ---- NdpDraw: exactly 128 B (one cache line pair on arm64's 64-B lines), trivially copyable, no owning
// pointer. The per-material / per-fixed-intern identities (pipeline memo signature, required streams, pipeline
// identity, stream hashes) are NOT per-draw data -- the live recorder reads them through the material memo / fixed
// intern (one dereference) -- so they moved to the check-side NdpFacts; that freed the room for the DIP fields the
// recorder reads (primitive restart index: pipeline key + index conversion; origin flags) and a 32-bit side
// index for C-2..C-4 (DP flags / instance flags / depth bias, UP arena slice, light intern; UINT32_MAX = none). ----
enum : uint16_t {
  kFlagIndexed = 1u << 0,
  kFlagRestart = 1u << 1,
  kFlagRing = 1u << 2,        // ring constants: vs_off / ps_off / ring_serial valid (else 0, the frame-arena path)
  kFlagHashOn = 1u << 3,      // gta4_native_worker_constant_hash: tex_sig written (else 0)
  kFlagPlaced = 1u << 4,      // A-full: placed by the writer (af_window valid)
  kFlagMember = 1u << 5,      // A-full: q >= 1
  kFlagVsOnly = 1u << 6,
  kFlagVsTex = 1u << 7,
  kFlagPrefixShort = 1u << 8, // an upload prefix longer than the record's bank copy (the expansion only counts it)
  kFlagHead = 1u << 9,        // A-full: slot 0 of a window (a chunk start placed by itself, or a head placed late)
  kFlagTexBind = 1u << 10,    // C-1 T1 (bit 8192): a live native draw that samples a texture (VS or PS stage): its
                              // binding-walk results come from its binding source (a holder or the opener), never blindly
                              // from the opener
  kFlagNcShift = 1u << 11,    // (kNcAfRec, gta4_quest_c_ocl_nc 4 on a G sample only): the writer wrote this native's
                              // record window from the shifted VS bank and its bytes differ from the expected ones --
                              // a walk that draws it reads a wrong record (the pixel rule's live base)
};
static_assert(kFlagNcShift > kFlagTexBind && kFlagNcShift <= 0x8000u, "kFlagNcShift is a free bit");
// RC-GO1 (gta4_quest_c_rc bits 64 / 128): an in-group solo -- a G opener the worker drew as a native of the open G
// group instead of expanding it. Never written by the real writer (no window record, aux UINT32_MAX, unstamped: a walk
// stops at it); the recorder draws it by GFAST or kSlowG. Set only with a solo bit latched (gta4_quest_c_rc 0: never
// set).
inline constexpr uint16_t kFlagGSolo = 1u << 12;
static_assert(kFlagGSolo > kFlagNcShift && kFlagGSolo <= 0x8000u, "RC-GO1: kFlagGSolo is a free bit");
static_assert((kFlagIndexed | kFlagRestart | kFlagRing | kFlagHashOn | kFlagPlaced | kFlagMember | kFlagVsOnly |
               kFlagVsTex | kFlagPrefixShort | kFlagHead) < kFlagTexBind && kFlagTexBind <= 0x8000u,
              "C-1 T1: kFlagTexBind is a free bit of the u16 NdpDraw::flags");
struct NdpDraw {
  const void* vs;            //   0 NativeShader (resolved in the registry generation of the build)
  const void* ps;            //   8 (null: VS-only)
  const void* targets;       //  16 interns (raw: held by their owners)
  const void* fixed;         //  24 (memo signature: fixed->memo_signature)
  const void* texset;        //  32
  const void* streams;       //  40
  uint64_t tex_sig;          //  48 texture_inputs_signature (0: none / hash off)
  uint32_t vs_off, ps_off;   //  56 ring offsets
  uint16_t vs_bytes;         //  64
  uint16_t ps_bytes;         //  66
  uint32_t ring_serial;      //  68
  uint32_t vs_bool, ps_bool; //  72
  uint32_t start, count;     //  80
  int32_t base_vertex;       //  88
  uint32_t lean_frame;       //  92
  uint32_t record;           //  96
  uint32_t restart_index;    // 100 lean args[5] (DrawIndexedPrimitiveCommand::primitive_restart_index)
  uint32_t origin_flags;     // 104 lean args[7]
  uint32_t phase_object;     // 108
  uint32_t af_window;        // 112 A-full window offset (UINT32_MAX: none)
  // S2 repack: the A-full slot is a u16 (record_k is u16, a window holds up to NdAfWindowCap(R) = 319 records at R =
  // 12, so q > 255 is real); the primitive type is a u8 (every xenos::PrimitiveType < 256: graphics_system.cpp
  // static_assert next to the include of ndp.inc).
  uint8_t prim;              // 116
  uint8_t phase;             // 117 RenderPhase
  uint8_t cls;               // 118 Cls
  uint8_t slot;              // 119 lean arena slot
  uint16_t af_q;             // 120 A-full slot q
  uint16_t flags;            // 122
  uint32_t aux;              // 124 side-array index (UINT32_MAX: none; C-1 never sets it; S2: a G native's facts
                             //     index into the frame's facts side array, quest/ndp/ndp.inc g_ndp_frame_facts)
};
static_assert(sizeof(NdpDraw) == 128, "NdpDraw is 128 B");
static_assert(offsetof(NdpDraw, tex_sig) == 48 && offsetof(NdpDraw, restart_index) == 100 &&
              offsetof(NdpDraw, flags) == 122 && offsetof(NdpDraw, aux) == 124);
static_assert(offsetof(NdpDraw, prim) == 116 && offsetof(NdpDraw, phase) == 117 && offsetof(NdpDraw, cls) == 118 &&
                  offsetof(NdpDraw, slot) == 119 && offsetof(NdpDraw, af_q) == 120 && sizeof(NdpDraw::af_q) == 2,
              "S2: prim u8 @116, phase @117, cls @118, slot @119, af_q u16 @120");
// A carrier of G natives (NativeCommand::quest_ndp_flags, next to quest/ndp/ ndp.inc's kNdpCarrier* = 1 / 2 / 4 / 8
// and the expansion mark kNdpCmdMirror = 16): 32, so the carrier bits {1, 2, 4, 8, 32} and the expansion bit 16
// never overlap. Every carrier-aware branch tests it, never type 63 alone.
inline constexpr uint8_t kCarrierG = 32;
// On an EXPANSION (never a carrier, never a native's view in the frame's list) the worker's target-set G class
// verdict, for the recorder's mismatch check against NdClassifyDraw (quest/deferred/nd_af_shadow.inc NdAfRunClass,
// the feed): 64 = checked, 128 = the worker said G. Set only while the G class is admitted (gta4_quest_c with bit 2
// or LiveGOn); 0 otherwise (c = 0: never set). The expansion mark kNdpCmdMirror = 16 and these never overlap; GS's
// PFT reads only 16 on an expansion.
inline constexpr uint8_t kCmdGChk = 64;
inline constexpr uint8_t kCmdGCls = 128;
static_assert(!((kCmdGChk | kCmdGCls) & (1u | 2u | 4u | 8u | 16u | kCarrierG)),
              "S2b: the class marks are free bits of quest_ndp_flags");
static_assert(std::is_trivially_copyable_v<NdpDraw> && std::is_standard_layout_v<NdpDraw>);

// The check-side facts: what the recorder reads off the expansion besides NdpDraw (QuestWriteRecorderHints and
// SnapshotDrawConstants' fields), each under the same cvar as the expansion writes it (0 when that cvar is off).
struct NdpFacts {
  uint64_t memo_sig = 0;   // pipeline_memo_signature (gta4_native_worker_constant_hash)
  uint64_t ident = 0;      // quest_pipeline_identity (gta4_quest_pipeline_table)
  uint64_t decl_hash = 0;  // quest_stream_declaration_hash (gta4_quest_stream_table)
  uint64_t in_sig = 0;     // quest_stream_shader_hash (gta4_quest_stream_table)
  uint32_t req = 0;        // quest_required_streams, the T5 hint word (gta4_quest_recorder_hints)
  uint32_t valid = 0;      // quest_stream_hashes_valid
};
struct NdpCheck {
  NdpDraw d;
  NdpFacts f;
};
static_assert(std::is_trivially_copyable_v<NdpCheck>);

// The record-derived fields of a native DIP (QuestLeanExpandRecord's mapping of a lean record: args 0 primitive,
// 1 base vertex, 2 start index, 3 index count, 4 restart enabled, 5 restart index, 7 origin flags; the bank bytes,
// booleans, phase). `Rec` is a QuestLeanDraw (the host test passes a mock with the same members).
template <class Rec>
void FillFromRecord(NdpDraw& d, const Rec& lean) {
  d.vs_bytes = lean.vertex_constant_bytes;
  d.ps_bytes = lean.pixel_constant_bytes;
  d.vs_bool = lean.vertex_booleans;
  d.ps_bool = lean.pixel_booleans;
  d.prim = uint8_t(lean.args[0]);
  d.base_vertex = int32_t(lean.args[1]);
  d.start = lean.args[2];
  d.count = lean.args[3];
  d.flags = uint16_t(d.flags | kFlagIndexed | (lean.args[4] ? kFlagRestart : 0));
  d.restart_index = lean.args[5];
  d.origin_flags = lean.args[7];
  d.phase = uint8_t(lean.phase_flags & 0xFu);
  d.phase_object = lean.render_phase_object;
}
// The same fields as the expansion's DrawIndexedPrimitiveCommand holds them (`Dip` = DrawIndexedPrimitiveCommand).
template <class Dip>
void FillFromDip(NdpDraw& d, const Dip& draw) {
  d.prim = uint8_t(draw.primitive_type);
  d.base_vertex = draw.base_vertex;
  d.start = draw.start_index;
  d.count = draw.index_count;
  d.flags = uint16_t(d.flags | kFlagIndexed | (draw.primitive_restart_enabled ? kFlagRestart : 0));
  d.restart_index = draw.primitive_restart_index;
  d.origin_flags = draw.origin_flags;
}

// ---- the W facet: NdpCheck (built from the record) vs the expansion's facts ----
enum Field : uint8_t {
  kFVs,       // VS object
  kFPs,       // PS object
  kFVsOff,    // VS ring offset
  kFPsOff,    // PS ring offset
  kFBytes,    // VS / PS bank bytes
  kFSerial,   // ring serial + ring flag
  kFBools,    // VS / PS booleans
  kFArgs,     // start / count / base vertex / primitive / restart / indexed
  kFDipX,     // primitive restart index + origin flags
  kFPhase,    // render phase + phase object
  kFMemo,     // pipeline_memo_signature
  kFTex,      // texture_inputs_signature
  kFStreams,  // required vertex streams (the T5 hint word the recorder reads)
  kFIdent,    // quest_pipeline_identity
  kFSHash,    // quest_stream_declaration_hash / quest_stream_shader_hash / valid
  kFRecord,   // record identity (lean frame, record) = the expansion's quest_lean_record
  kFCount
};
inline constexpr std::array<const char*, kFCount> kFieldNames{
    "vs", "ps", "vs_off", "ps_off", "bytes", "serial", "bools", "args", "dipx", "phase", "memo", "tex", "streams",
    "ident", "shash", "rec"};
// Where each compared field's two sides come from (table):
//   copy    both sides copy the same record / worker value (a difference = a wrong source or mapping in the build);
//   gated   an admission gate refuses every record where the two could differ (cannot fail on an admitted record);
//   derived the two sides are computed independently (the record's interns / material memo vs the expansion's
//           snapshot / recorder-hint memo) -- the fields that can catch a real divergence.
enum Src : uint8_t { kSrcCopy, kSrcGated, kSrcDerived };
inline constexpr std::array<Src, kFCount> kFieldSrc{
    kSrcGated,   kSrcGated, kSrcCopy, kSrcCopy, kSrcCopy,    kSrcCopy,    kSrcCopy,  kSrcCopy,
    kSrcCopy,    kSrcGated, kSrcCopy, kSrcGated, kSrcDerived, kSrcDerived, kSrcGated, kSrcCopy};

// The fields of `a` and `b` that differ (bit k = Field k). The A-full fields are not compared (the shadow copies the
// real writer's stamp), nor the intern pointers (the expansion keeps ids only; kFRecord names the record they come
// from), nor the side index.
inline uint32_t Diff(const NdpCheck& x, const NdpCheck& y) {
  const NdpDraw& a = x.d;
  const NdpDraw& b = y.d;
  uint32_t d = 0;
  const auto set = [&d](bool differ, Field f) {
    if (differ) d |= 1u << f;
  };
  set(a.vs != b.vs, kFVs);
  set(a.ps != b.ps, kFPs);
  set(a.vs_off != b.vs_off, kFVsOff);
  set(a.ps_off != b.ps_off, kFPsOff);
  set(a.vs_bytes != b.vs_bytes || a.ps_bytes != b.ps_bytes, kFBytes);
  set(a.ring_serial != b.ring_serial || ((a.flags ^ b.flags) & kFlagRing), kFSerial);
  set(a.vs_bool != b.vs_bool || a.ps_bool != b.ps_bool, kFBools);
  set(a.start != b.start || a.count != b.count || a.base_vertex != b.base_vertex || a.prim != b.prim ||
          ((a.flags ^ b.flags) & (kFlagIndexed | kFlagRestart)),
      kFArgs);
  set(a.restart_index != b.restart_index || a.origin_flags != b.origin_flags, kFDipX);
  set(a.phase != b.phase || a.phase_object != b.phase_object, kFPhase);
  set(x.f.memo_sig != y.f.memo_sig, kFMemo);
  set(a.tex_sig != b.tex_sig, kFTex);
  set(x.f.req != y.f.req, kFStreams);
  set(x.f.ident != y.f.ident, kFIdent);
  set(x.f.decl_hash != y.f.decl_hash || x.f.in_sig != y.f.in_sig || x.f.valid != y.f.valid, kFSHash);
  set(a.lean_frame != b.lean_frame || a.record != b.record, kFRecord);
  return d;
}

// The record-made NdLiteFacts against the command-made ones (nd_cmd_lite.h NdLiteFacts; a template so this header
// needs no deferred include). Bit 0 kind / type, 1 hashes, 2 keys, 3 usage, 4 textures, 5 fixed bits / blend0, 6 prim.
// `cmd` and `ps_identity` are identities, never compared. Keys, usage and texture generations are DERIVED (targets
// intern vs the snapshot's render targets; formats / PS colour outputs / fixed state vs the snapshot's; texset
// resources vs the command's texture bindings).
enum LiteField : uint8_t { kLKind, kLHash, kLKeys, kLUsage, kLTex, kLBits, kLPrim, kLCount };
inline constexpr std::array<const char*, kLCount> kLiteNames{"kind", "hash", "keys", "usage", "tex", "bits", "prim"};
template <class L>
uint32_t LiteDiff(const L& a, const L& b) {
  uint32_t d = 0;
  if (a.kind != b.kind || a.type != b.type) d |= 1u << kLKind;
  if (a.ps != b.ps || a.vs != b.vs) d |= 1u << kLHash;
  if (a.key_set != b.key_set) {
    d |= 1u << kLKeys;
  } else {
    for (size_t k = 0; k < a.keys.size(); ++k)
      if ((a.key_set >> k & 1u) && !(a.keys[k] == b.keys[k])) d |= 1u << kLKeys;
  }
  if (a.color_used != b.color_used || a.depth_used != b.depth_used || a.write_mask != b.write_mask)
    d |= 1u << kLUsage;
  if (a.tex_mask != b.tex_mask) {
    d |= 1u << kLTex;
  } else {
    for (uint32_t m = a.tex_mask, s = 0; m; m >>= 1, ++s)
      if ((m & 1u) && a.tex_gen[s] != b.tex_gen[s]) d |= 1u << kLTex;
  }
  if (a.bits != b.bits || a.blend0 != b.blend0) d |= 1u << kLBits;
  if (a.prim_type != b.prim_type || a.prim_count != b.prim_count) d |= 1u << kLPrim;
  return d;
}

// ---- controls (bit 512; gta4_quest_c_nc = a MASK of kinds, rotated over the picked draws) ----
// Each control perturbs ONE input of the record-side build and is run on a draw that compared equal:
//   app    the kind applies to the draw (its input exists under the latched cvars);
//   reach  the perturbation changed the build's compared output -- the derivation READS that input (the information
//          of an input control; a perturbation applied to an output field reaches by construction);
//   trip   the compare against the expansion then fails. On a draw that compared equal, trip follows from reach, so
//          trip / reach only proves the comparator is wired.
// ring and start are the commit's NC-1 / input control (copy paths: they reach by construction); tex, decl, ident
// and lite go through the derivations (NdpTexSig's fetch words, NdpRequiredHint's declaration streams, the pipeline
// identity's declaration hash, SelectNativeDrawAttachmentUsage's colour write mask).
enum NcKind : uint8_t { kNcRing, kNcStart, kNcTex, kNcDecl, kNcIdent, kNcLite, kNcKindCount };
inline constexpr std::array<const char*, kNcKindCount> kNcKindNames{"ring", "start", "tex", "decl", "ident", "lite"};
enum : uint32_t { kNcMaskAll = (1u << kNcKindCount) - 1 };
// 1 of 64 admitted draws per stratum on check frames (`n` = that stratum's picks before this draw).
constexpr bool NcPick(uint64_t n) { return (n & 63u) == 0; }
// The next enabled kind at or after `from` (rotating; kNcKindCount when the mask is empty).
constexpr uint32_t NcNextKind(uint32_t mask, uint32_t from) {
  for (uint32_t i = 0; i < kNcKindCount; ++i) {
    const uint32_t k = (from + i) % kNcKindCount;
    if (mask >> k & 1u) return k;
  }
  return kNcKindCount;
}

// ---- A-full heads (NdpAfTap / NdpWorkerPost; host-tested against the real NdAfWorkerStep) ----
// The worker's A-full writer places a head ONE DRAW LATE: when draw i links to draw i-1 and no window is open, it
// opens a window with i-1 as slot 0 (p.head) and i as q = 1, and stamps only i. A chunk start (the previous window
// full) is placed by itself at q = 0. So the shadow learns that an admitted draw is a head at the NEXT decision, and
// only if no other decision happened in between (a decision = an NdAfWorkerWrite that reached NdAfWorkerStep's main
// call; its early returns clear prev_ok, so the draw after them cannot open with a head).
struct AfHeads {
  enum Tap : uint8_t { kTapNone, kTapHeadNative, kTapHeadOther };
  uint64_t seq = 0;              // decisions seen
  const void* cmd = nullptr;     // the command of the last decision (identity only)
  bool prev_valid = false;       // the last admitted draw was decided and left unplaced: it can become a head
  uint64_t prev_seq = 0;
  uint8_t prev_cls = 0;
  // A decision of `command`; `head` = the writer made the previous decided draw slot 0 of this draw's window.
  Tap OnDecision(const void* command, bool head) {
    ++seq;
    cmd = command;
    if (!head) return kTapNone;
    if (prev_valid && prev_seq + 1 == seq) {
      prev_valid = false;
      return kTapHeadNative;
    }
    return kTapHeadOther;
  }
  // After an admitted draw's decision (or its absence): `placed` = the writer stamped it.
  void OnAdmitted(const void* command, bool placed, uint8_t cls) {
    prev_valid = cmd == command && !placed;
    prev_seq = seq;
    prev_cls = cls;
  }
  void Reset() { prev_valid = false; }
};

// A check frame of period N (odd, >= 1; 0 = never). An even N is made odd.
constexpr uint32_t CheckPeriod(uint32_t n) { return n ? (n | 1u) : 0u; }
constexpr bool CheckFrame(uint64_t frame, uint32_t period) { return period && frame % period == 0; }

// ---- window counters (render worker; reset after each line) ----
struct Counts {
  uint64_t frames = 0, chk_frames = 0;
  uint64_t recs = 0;                 // lean records the spans carried (each lands in adm[] or fail[] once)
  std::array<uint64_t, 3> old{};     // old-path draws: DIP, DP, UP
  std::array<uint64_t, kClsCount> adm{};
  std::array<uint64_t, kClsCount> members{};  // admitted records the real A-full writer placed at q >= 1
  std::array<uint64_t, kClsCount> heads{};    // admitted records that are slot 0 of a window (chunk start or late)
  uint64_t head_x = 0;               // a native member whose head is not native (old path / refused): a mixed run
  uint64_t mem_x = 0;                // a native head whose first member is not native: a mixed run
  std::array<uint64_t, 16> atlas_ph{};  // admitted atlas records by render phase
  uint64_t vs_nosh = 0;              // VS-only records refused (cls) because their targets are not shadow targets
  uint64_t cls_ps = 0;               // C-1 T1 step 0: VS+PS records into shadow-map targets (refused cls; c1-cls line)
  uint64_t cls_ps_tex = 0;           // ... of them with a sampled texture (VS or PS stage)
  std::array<uint64_t, kAdmCount> fail{};
  uint64_t c1w_drop = 0;             // admitted, then dropped by C1wFilter (the native path runs C1w on records)
  uint64_t lost = 0;                 // admitted, then the expansion failed (DEAD resource): must-zero
  uint64_t mat_hit = 0, mat_miss = 0;
  // 1 of 64 records timed outside check frames: admitted (gates + build, build alone, the record-made lite facts),
  // refused (the gates up to the refusal), and an empty clock pair; 1 of 64 pending-state applies.
  uint64_t timed = 0, adm_ns = 0, build_ns = 0, lite_ns = 0, clk_ns = 0;
  uint64_t ref_timed = 0, ref_ns = 0;
  uint64_t pend_n = 0, pend_timed = 0, pend_ns = 0;
  uint64_t reload_skip = 0;          // check-frame draws not compared: a constant / hint cvar changed since the latch
  uint64_t chk = 0;                  // admitted draws compared on check frames
  std::array<uint64_t, kNcClsCount> chk_cls{};  // ... by stratum (head: heads found late are moved from g / atlas)
  std::array<uint64_t, kFCount> field_bad{};
  uint64_t bad = 0;                  // compared draws with any field / lite difference
  uint64_t lite_chk = 0;
  std::array<uint64_t, kLCount> lite_bad{};
  std::array<uint64_t, kNcClsCount> nc_inj{}, nc_trip{};      // by stratum: reached controls / tripped
  std::array<uint64_t, kNcKindCount> nck_app{}, nck_reach{}, nck_trip{};  // by kind
  uint32_t nc_mask = 0;
};

template <size_t N>
uint64_t Sum(const std::array<uint64_t, N>& a) {
  uint64_t n = 0;
  for (uint64_t v : a) n += v;
  return n;
}

// Every lean record landed in exactly one of admitted / refused (a lost record breaks it).
inline bool SumOk(const Counts& c) { return Sum(c.adm) + Sum(c.fail) == c.recs; }

// The divergence rate of the gates that hide a build / expansion difference: phase and xcheck refusals over the
// records that reached gate 6 (class-eligible), in %.
inline double DivPct(const Counts& c) {
  const uint64_t div = c.fail[kAdmPhase] + c.fail[kAdmXcheck];
  const uint64_t reached = Sum(c.adm) + c.fail[kAdmPhase] + c.fail[kAdmIso] + c.fail[kAdmDyntex] + c.fail[kAdmXcheck];
  return reached ? 100.0 * double(div) / double(reached) : 0.0;
}

inline bool AtLeast99(uint64_t part, uint64_t whole) { return part * 100 >= whole * 99; }

// The window verdict of the W facet: OFF (no oracle bit), W_FAIL (a field / lite difference, a lost record or a
// broken sum), W_INVALID (controls latched and none reached, or a kind whose input did not reach the output on >= 99
// % of the draws it applies to, or a reached control not tripped on >= 99 %), W_CONTROL_OK, W_VACUOUS (no compared
// draw), W_PASS. Per-stratum / per-kind COVERAGE is checked over the run by run_validate (a window can legitimately
// miss a stratum).
inline const char* Verdict(const Counts& c, uint32_t bits) {
  if (!(bits & kBitOracle)) return "OFF";
  if (c.lost || !SumOk(c) || Sum(c.field_bad) || Sum(c.lite_bad)) return "W_FAIL";
  if (bits & kBitNc) {
    if (!Sum(c.nc_inj)) return "W_INVALID";
    for (size_t k = 0; k < kNcKindCount; ++k) {
      if (!AtLeast99(c.nck_reach[k], c.nck_app[k])) return "W_INVALID";
      if (!AtLeast99(c.nck_trip[k], c.nck_reach[k])) return "W_INVALID";
    }
    for (size_t s = 0; s < kNcClsCount; ++s)
      if (!AtLeast99(c.nc_trip[s], c.nc_inj[s])) return "W_INVALID";
    return "W_CONTROL_OK";
  }
  if (!c.chk) return "W_VACUOUS";
  return "W_PASS";
}

// The GTA4C line (one per ~5 s window, < 2 KB). `pf` = per frame. Keys are parsed by quest/tools/m49/run_validate.py
// (check_c) and quest/tools/m49/c_summary.py.
inline std::string Line(const Counts& c, uint32_t bits, uint32_t period, bool lane2) {
  const double f = c.frames ? double(c.frames) : 1.0;
  char buf[2400];
  size_t n = 0;
  const auto put = [&](const char* fmt, auto... args) {
    if (n >= sizeof(buf)) return;
    const int k = std::snprintf(buf + n, sizeof(buf) - n, fmt, args...);
    if (k > 0) n = std::min(sizeof(buf) - 1, n + size_t(k));
  };
  const auto arr = [&](const char* key, const auto& a, bool per_frame) {
    put("%s", key);
    for (size_t i = 0; i < a.size(); ++i) {
      if (per_frame) put("%s%.1f", i ? "," : "", double(a[i]) / f);
      else put("%s%llu", i ? "," : "", (unsigned long long)a[i]);
    }
  };
  const uint64_t draws = c.recs + Sum(c.old);
  put("GTA4C c1 facet=W b=%u n=%u nc=%u live=%d lane2=%d frames=%llu chk_frames=%llu rec_pf=%.1f", bits, period,
      c.nc_mask, (bits & kBitLive) ? 1 : 0, lane2 ? 1 : 0, (unsigned long long)c.frames, (unsigned long long)c.chk_frames, double(c.recs) / f);
  arr(" old_pf[dip,dp,up]=", c.old, true);
  arr(" adm_pf[g,atlas]=", c.adm, true);
  put(" share=%.1f", draws ? 100.0 * double(Sum(c.adm)) / double(draws) : 0.0);
  arr(" members_pf[g,atlas]=", c.members, true);
  arr(" heads_pf[g,atlas]=", c.heads, true);
  put(" head_x_pf=%.1f mem_x_pf=%.1f atlas_ph=", double(c.head_x) / f, double(c.mem_x) / f);
  bool any = false;
  for (size_t p = 0; p < c.atlas_ph.size(); ++p)
    if (c.atlas_ph[p]) {
      put("%s%zu:%.1f", any ? "," : "", p, double(c.atlas_ph[p]) / f);
      any = true;
    }
  if (!any) put("%s", "-");
  put(" vs_nosh_pf=%.1f div_pct=%.2f adm_fail[", double(c.vs_nosh) / f, DivPct(c));
  for (size_t i = 1; i < kAdmCount; ++i) put("%s%s", i > 1 ? "," : "", kAdmNames[i]);
  put("%s", "]=");
  for (size_t i = 1; i < kAdmCount; ++i) put("%s%.1f", i > 1 ? "," : "", double(c.fail[i]) / f);
  const auto avg = [](uint64_t ns, uint64_t k) { return k ? double(ns) / double(k) : 0.0; };
  put(" c1w_pf=%.2f lost=%llu sum_ok=%d mat=%llu/%llu adm_ns=%.0f build_ns=%.0f lite_ns=%.0f clk_ns=%.0f timed=%llu "
      "ref_ns=%.0f ref_timed=%llu pend_ns=%.0f pend_timed=%llu pend_pf=%.1f reload_skip=%llu chk=%llu",
      double(c.c1w_drop) / f, (unsigned long long)c.lost, SumOk(c) ? 1 : 0, (unsigned long long)c.mat_hit,
      (unsigned long long)c.mat_miss, avg(c.adm_ns, c.timed), avg(c.build_ns, c.timed), avg(c.lite_ns, c.timed),
      avg(c.clk_ns, c.timed), (unsigned long long)c.timed, avg(c.ref_ns, c.ref_timed),
      (unsigned long long)c.ref_timed, avg(c.pend_ns, c.pend_timed), (unsigned long long)c.pend_timed,
      double(c.pend_n) / f, (unsigned long long)c.reload_skip, (unsigned long long)c.chk);
  arr(" chk[g,mem,head,atlas]=", c.chk_cls, false);
  put(" bad=%llu", (unsigned long long)c.bad);
  arr(" field_bad[", c.field_bad, false);
  put("] lite_chk=%llu", (unsigned long long)c.lite_chk);
  arr(" lite_bad[", c.lite_bad, false);
  put("%s", "]");
  arr(" nc_inj[g,mem,head,atlas]=", c.nc_inj, false);
  arr(" nc_trip=", c.nc_trip, false);
  arr(" nck_app[ring,start,tex,decl,ident,lite]=", c.nck_app, false);
  arr(" nck_reach=", c.nck_reach, false);
  arr(" nck_trip=", c.nck_trip, false);
  put(" verdict=%s", Verdict(c, bits));
  return std::string(buf, n);
}

}  // namespace quest_ndp
