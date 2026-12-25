// The std-only part of the template-stability counter -- LOG ONLY, it changes nothing that is recorded. Renderer glue:
// quest/cpu/e4_templates.inc (cvar gta4_quest_e4, the hooks, the 5 s lines). Host test:
// quest/cpu/tests/e4_templates_tests.cpp (bash quest/cpu/tests/run_e4_templates_tests.sh).
//
// QUESTION. How many of the recorder's translated indexed draws (RecordIndexedPrimitive) are, frame after frame,
// the SAME draw in what a bind-block template (S3-T1) or a table fast path would cache, and is what T1 caches a
// FUNCTION of the T1 key (the precondition of any exact cache)? And how many A-full run heads issue the same
// member sequence as last time (the "run templates" of stage 3)?
//
// A draw RECORD (Rec) is what the recorder computed for one translated draw, every field a 64-bit identity /
// hash:
//   key    the lean QuestDrawKey ids (targets, fixed, material, texture set, stream set) + primitive type +
//          restart; 0 = no lean key. NEVER EQUAL ACROSS FRAMES while a draw has a stream set: the stream-set id
//          is FRAME-SCOPED by construction (mode 1: producer.frame is the first word of its intern key,
//          lean_builder.inc ~2122; mode 2: the per-frame stream_clock is stream_key[0], ~3696 / ~3793; both
//          tables are per arena slot and cleared when the slot reopens, ~1497; every first use in a frame stamps
//          a fresh g_quest_lean_next_id). So `key` matches only inside a frame (the headset's first run: key1 /
//          key2 / d1 / d2 / tb all 0, tb_h = dup). Smaller instability on top: transient texture sets (cleared
//          per slot, ~1500) and evicted objects re-interned under new ids;
//   keyx   (the cross-frame key kind, not a compared field) the same WITHOUT the stream set: targets, fixed,
//          material, texture set + primitive type + restart. The stream identity is still compared through
//          `lay` / `vb`. t1x (the T1 table key candidate) = keyx + the target values of t1key + `lay` (the stream
//          layout, which the recorder knows without the stream-set object). Runs (below) are keyed by keyx;
//   id[5]  (diagnostic, not a field) the five raw lean ids (tg fx mt ts ss): compared per component at every
//          matched pair, and tested for PRESENCE (is this draw's id anywhere in the earlier frame), line e4k;
//   pipe   the VkPipeline handle;  sets  the set 0 / 1 HANDLES (page handles: their descriptor CONTENTS are
//          rewritten every frame -- a handle identity, not a content identity);
//   dyn    viewport, scissor, depth bias, stencil front / back, blend constants as the Update* gates saw them;
//   lay    the stream LAYOUT: which streams are required (the mask, by the sequence of bound streams) and per
//          stream the guest stride / offset (what T1 bit 4 caches; NOT the upload allocation);
//   vb     per stream the bound (buffer, offset) of the upload allocation + stride;
//   ib     buffer, offset, index type;  draw  index count, first index, base vertex;
//   push   the three bank DEVICE ADDRESSES (set-2 dynamic offsets come from the same allocations);
//   const  the CONTENT of the three constant banks as uploaded (vertex / pixel prefix the shader reads, the
//          shared bank whole -- it carries the texture / sampler descriptor indices): XXH3 of the bytes, never
//          a pointer. A bank whose content cannot be identified gets a fresh nonce (never equal; `cunk`).
// t1key (not compared, used by the functional-dependence counters) = key + the target's dims, logical dims,
// samples, color write mask and formats: the S3-T1 table key minus the cvar / lifetime epochs (constant within
// a window unless a cvar changes).
//
// Matching against an earlier frame, two ways:
//   ord  the draw at the same ordinal of that frame ("the same slot"; breaks on any inserted / dropped draw);
//   key  the draw with the same key AND occurrence (occurrence = draws with that key earlier in the frame).
// And two distances: d1 = the previous recorded frame; d2 = the most recent earlier recorded frame of the SAME
// frame-context slot (NativeFrameContextRing::kSlotCount = 2: descriptor pages, constant arenas, upload rings
// alternate per slot, so ring-dependent identities can only repeat there). The slot and the submitted frame
// are recorded per frame; `slot_mm` counts frames whose two-back frame was not of their slot, `gap` frames
// whose submitted frame is not the previous one + 1, `slot_split` draws recorded under another slot than the
// frame's first draw. Frames without a slot (host tests) use two back.
// Per matched pair, equality per field and four aggregates:
//   bind   = pipe & sets & dyn                  (the vkstate block with the set handles)
//   t1     = pipe & dyn & lay                   (what S3-T1 caches; sets are optional there)
//   tmpl   = bind & lay & vb & ib & draw        (the whole draw packet without constants: a table hit)
//   frozen = tmpl & push & const                (the recorded command stream AND the constant bank bytes --
//                                                descriptor indices included -- are identical; NOT the images
//                                                behind the descriptors, NOT the vertex / index data)
// FUNCTIONAL DEPENDENCE (what an exact T1 needs: (pipe, dyn, lay) a function of the T1 key, whatever the
// occurrence), per key kind (lean key / t1key), over keyed draws:
//   in   against the FIRST draw with the key earlier in the same frame: hit (equal T1 value) / conflict;
//   d1 / d2  against the first draw with the key in that frame: hit / conflict / miss (key absent there);
//   tb   a simulated persistent table key -> last T1 value (since the window's history start): hit / conflict
//        (then replaced) / miss (inserted). tb hit = the T1 hit rate; a conflict = a key that misses an input.
// Runs (A-full head issue, nd_af_head.inc): EVERY head entering NdAfHeadIssue leaves a record -- class
// (G-buffer / shadow / reflection), head key, the hash of the PREDICTED member key sequence -- and an issued
// (proven) head adds the hash of the issued members' key sequence + index counts. All these keys are keyx
// (without the frame-scoped stream set; with it no head could ever match an earlier frame). Matched by (class, head key,
// occurrence) against the last two frames that had heads of that class (shadow runs only on redraw frames).
// A head hit = issued now AND issued there AND the same issued sequence; heads that were gated / fell back
// count in the denominator as misses (`heads` = all, `issued` = the issued ones).
// E4 v3 (after: fixed ids present in d1 36 %, d2 0 %; kx2 = 0): every record also carries CONTENT identities per
// component (cid, see CComp) and content keys kc / kcr, run through the same machinery (line
// e4c: matching, presence, functional dependence, runs keyed by content), and its decoded fixed state in 14
// groups (FxGroup) for the fixed-state diff (line e4f + e4fs samples): which group differs on draw pairs of
// the same (pipe, draw args, occurrence) whose fixed ids differ, and the in-frame clip plane changes.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace quest_e4 {

enum Field : uint8_t { kKey, kPipe, kSets, kDyn, kLay, kVb, kIb, kDraw, kPush, kConst, kFieldCount };
inline constexpr const char* kFieldNames[kFieldCount] = {"key", "pipe", "sets", "dyn", "lay", "vb", "ib", "draw", "push", "const"};
inline constexpr uint32_t kNoSlot = UINT32_MAX;

// 64-bit mixing (splitmix64 finaliser over a running state): order-sensitive, cheap, no table.
inline uint64_t Mix(uint64_t h, uint64_t v) {
  uint64_t z = h ^ (v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2));
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
  return z ^ (z >> 31);
}
inline constexpr uint64_t kSeed = 0x45345F54504C3031ull;  // "E4_TPL01"
inline uint64_t NonZero(uint64_t h) { return h ? h : 1; }

// The five QuestDrawKey components (raw lean ids).
enum Comp : uint8_t { kTg, kFx, kMt, kTs, kSs, kCompCount };
inline constexpr const char* kCompNames[kCompCount] = {"tg", "fx", "mt", "ts", "ss"};
using Ids = std::array<uint64_t, kCompCount>;
// A draw key over the lean ids + primitive type + restart; 0 when all ids are 0 (no lean key). with_streamset
// false: the cross-frame key kind keyx (the stream-set id is frame-scoped, see above).
inline uint64_t KeyOfIds(const Ids& id, uint32_t primitive_type, bool restart, bool with_streamset) {
  if (!(id[kTg] | id[kFx] | id[kMt] | id[kTs] | id[kSs])) return 0;
  uint64_t h = kSeed;
  for (uint32_t c = 0; c < kCompCount; ++c)
    if (c != kSs || with_streamset) h = Mix(h, id[c]);
  return NonZero(Mix(h, uint64_t(primitive_type) | (uint64_t(restart) << 32)));
}

// ---- E4 v3 (line e4c): CONTENT identities of the five components, beside the lean ids. The renderer
// (E4ContentIds, e4_templates.inc) computes them from the recorded command, never from a producer id or a
// pointer, so equal content under fresh ids is equal and different content under one id is not:
//   tg  the captured RT0-3 + DS surface descriptors (handle, flags, base, address, dims, format, samples);
//   fx  the PIPELINE-relevant fixed state: HashNativeFixedFunctionState(FxContentState(NativePipelineMemoState(
//       state))) (viewport, scissor, alpha reference, depth bias, stencil reference values zeroed as in the memo,
//       AND the 4 clip plane words: they never select a VkPipeline -- only the memo lookup key, the shared key and
//       the shared constants read them -- so keeping them, as the memo does, would make kc miss whenever a plane
//       word moves (the suspect) although the pipeline is the same; the UCP enable mask stays);
//   mt  VS / PS content hashes (NativeShader::hash; the handle when no resource), the declaration's content
//       hash, all stream strides / stride words;
//   ts  the used texture mask + per used stage its 24-byte fetch constant (address, format, dims, ...);
//   ss  per stream the draw reads (the worker's required-stream hint; all streams with a guest handle when the
//       hint is not valid: `ssall`) the Set* binding (guest handle, offset, stride, stride words) + the IB
//       handle and the IB resource's guest address / size. NO stream clock, epochs, generations or data
//       hashes (the data is uploaded every frame anyway; a table keys the binding, not the bytes);
//   fr  (variant of fx, not a key component of kc) the WHOLE decoded fixed state as recorded
//       (recorded_fixed_function_state_hash; viewport / scissor / references / bias included).
// kc = tg fx mt ts ss + primitive type + restart; kcr = the same with fr in place of fx. Every draw has a
// content key (draws without a lean key too). t1c = kc + the target values of t1key + lay (as t1x).
// fx content state: the memo state without the clip plane words (see fx above). `State`: NativeFixedFunctionState
// or a host-test copy.
template <typename State>
inline State FxContentState(State s) {
  s.clip_plane_bits = {};
  return s;
}
enum CComp : uint8_t { kCTg, kCFx, kCMt, kCTs, kCSs, kCFr, kCCompCount };
inline constexpr const char* kCCompNames[kCCompCount] = {"tg", "fx", "mt", "ts", "ss", "fr"};
using CIds = std::array<uint64_t, kCCompCount>;
// A content key; 0 when no content was set (all zero). recorded: fr in place of fx.
inline uint64_t KeyOfContent(const CIds& c, uint32_t primitive_type, bool restart, bool recorded) {
  if (!(c[kCTg] | c[kCFx] | c[kCMt] | c[kCTs] | c[kCSs] | c[kCFr])) return 0;
  uint64_t h = kSeed + 0x10;
  h = Mix(h, c[kCTg]);
  h = Mix(h, recorded ? c[kCFr] : c[kCFx]);
  h = Mix(h, c[kCMt]);
  h = Mix(h, c[kCTs]);
  h = Mix(h, c[kCSs]);
  return NonZero(Mix(h, uint64_t(primitive_type) | (uint64_t(restart) << 32)));
}

// ---- E4 v3 (line e4f): the DECODED fixed state of a draw in 14 groups (the lean fixed key's raw guest words
// are not reachable from the recorder: device_snapshot is empty on the lean expansion path). Which group
// differs between two draws of the same (pipe, draw args, occurrence) whose fixed ids differ names the word
// that makes the fixed id per frame.
enum FxGroup : uint8_t {
  kGDs,      // depth enable / function / write, stencil enable, two-sided, stencil ops (front / ccw)
  kGClip,    // clip_control, user clip plane enable mask, negative-one-to-one
  kGUcp,     // the 4 user clip plane words (copied whether the plane is enabled or not)
  kGCull,    // cull, polygon mode
  kGBlend,   // blend enable, RT0-3 blend controls, decoded RT0 factors / ops
  kGBconst,  // blend constants
  kGAtest,   // alpha test enable / function, alpha-to-mask enable / packed
  kGAref,    // alpha reference
  kGSref,    // stencil reference / mask / write mask, front and back
  kGDbias,   // slope / constant depth bias bits, enable, representable
  kGWmask,   // color write mask, sample mask
  kGVp,      // viewport words
  kGSc,      // scissor enable + rectangle
  kGDclamp,  // depth clamp enable
  kFxGroupCount
};
inline constexpr const char* kFxGroupNames[kFxGroupCount] = {"ds", "clip", "ucp", "cull", "blend", "bconst", "atest",
                                                             "aref", "sref", "dbias", "wmask", "vp", "sc", "dclamp"};
// Exact words (floats by bit pattern; no <bit> / <type_traits>: this header is also syntax-checked inside a
// namespace, where only the stub's pre-included headers may be pulled in).
inline uint64_t FxBits(float v) {
  uint32_t bits;
  std::memcpy(&bits, &v, sizeof(bits));
  return bits;
}
inline uint64_t FxBits(uint32_t v) { return v; }
inline uint64_t FxBits(int32_t v) { return uint32_t(v); }
inline uint64_t FxBits(bool v) { return v ? 1u : 0u; }
template <typename T, size_t N>
inline uint64_t FxMix(uint64_t h, const std::array<T, N>& a) {
  for (const T& v : a) h = Mix(h, FxBits(v));
  return h;
}
template <typename T>
inline uint64_t FxMix(uint64_t h, const T& v) { return Mix(h, FxBits(v)); }
template <typename... T>
inline uint64_t FxGroupHash(uint32_t group, const T&... v) {
  uint64_t h = Mix(kSeed + 0x20, group);
  ((h = FxMix(h, v)), ...);
  return h;
}
// `State`: NativeFixedFunctionState (or a host-test copy with the same field names).
template <typename State>
inline void FixedGroups(const State& s, std::array<uint64_t, kFxGroupCount>& g) {
  g[kGDs] = FxGroupHash(kGDs, s.depth_enable, s.depth_function, s.depth_write_enable, s.stencil_enable, s.two_sided_stencil,
                        s.stencil_fail, s.stencil_depth_fail, s.stencil_pass, s.stencil_function, s.ccw_stencil_fail,
                        s.ccw_stencil_depth_fail, s.ccw_stencil_pass, s.ccw_stencil_function);
  g[kGClip] = FxGroupHash(kGClip, s.clip_control, s.user_clip_plane_enable_mask, s.negative_one_to_one_clip_space);
  g[kGUcp] = FxGroupHash(kGUcp, s.clip_plane_bits);
  g[kGCull] = FxGroupHash(kGCull, s.cull_mode, s.polygon_mode);
  g[kGBlend] = FxGroupHash(kGBlend, s.blend_enable, s.blend_controls, s.source_blend, s.destination_blend, s.blend_operation,
                           s.source_blend_alpha, s.destination_blend_alpha, s.blend_operation_alpha);
  g[kGBconst] = FxGroupHash(kGBconst, s.blend_constants);
  g[kGAtest] = FxGroupHash(kGAtest, s.alpha_test_enable, s.alpha_function, s.alpha_to_mask_enable, s.alpha_to_mask);
  g[kGAref] = FxGroupHash(kGAref, s.alpha_reference);
  g[kGSref] = FxGroupHash(kGSref, s.stencil_reference, s.stencil_mask, s.stencil_write_mask, s.back_stencil_reference,
                          s.back_stencil_mask, s.back_stencil_write_mask);
  g[kGDbias] = FxGroupHash(kGDbias, s.slope_scaled_depth_bias_bits, s.depth_bias_bits, s.depth_bias_enable,
                           s.depth_bias_representable);
  g[kGWmask] = FxGroupHash(kGWmask, s.color_write_mask, s.sample_mask);
  g[kGVp] = FxGroupHash(kGVp, s.viewport_bits);
  g[kGSc] = FxGroupHash(kGSc, s.scissor_enable, s.scissor);
  g[kGDclamp] = FxGroupHash(kGDclamp, s.depth_clamp_enable);
}

struct Rec {
  std::array<uint64_t, kFieldCount> f{};  // f[kKey] = 0: no lean key (never matched by key)
  uint64_t t1key = 0;                     // 0 with f[kKey] = 0
  uint64_t keyx = 0;                      // key without the stream set (0 with f[kKey] = 0)
  uint64_t t1xb = 0;                      // keyx + the target values of t1key (t1x = this + lay: T1xKeyOf)
  Ids id{};                               // the raw lean ids (diagnostic)
  bool const_unknown = false;             // a bank had no content identity (f[kConst] is a nonce)
  bool const_mapped = false;              // a vertex / pixel bank was hashed from the upload mapping
  // E4 v3 content (SetContent; all 0 when not set: no content key).
  CIds cid{};                             // content identities (CComp order)
  uint64_t kc = 0;                        // content key (fx = pipeline-relevant fixed content)
  uint64_t kcr = 0;                       // content key with fr (the whole recorded fixed state)
  uint64_t t1cb = 0;                      // kc + the target values of t1key (t1c = this + lay: T1cKeyOf)
  // E4 v3 decoded fixed state (SetFixed; fx_valid false when not set).
  std::array<uint64_t, kFxGroupCount> fxg{};
  std::array<uint32_t, 4> plane{};        // clip_plane_bits (raw float words)
  uint32_t ucp = 0;                       // user_clip_plane_enable_mask
  uint32_t phase = 0;                     // the command's render phase (samples only)
  bool fx_valid = false;
  // What S3-T1 caches.
  uint64_t T1() const { return Mix(Mix(Mix(kSeed, f[kPipe]), f[kDyn]), f[kLay]); }
};
// The content keys of a record (E4BeginDraw; host tests). `target` as SetKeys.
inline void SetContent(Rec& r, const CIds& c, uint32_t primitive_type, bool restart, uint64_t target) {
  r.cid = c;
  r.kc = KeyOfContent(c, primitive_type, restart, false);
  r.kcr = KeyOfContent(c, primitive_type, restart, true);
  r.t1cb = r.kc ? NonZero(Mix(r.kc, target)) : 0;
}
// The decoded fixed state of a record (E4BeginDraw; host tests).
template <typename State>
inline void SetFixed(Rec& r, const State& s, uint32_t phase) {
  FixedGroups(s, r.fxg);
  for (uint32_t i = 0; i < 4; ++i) r.plane[i] = uint32_t(s.clip_plane_bits[i]);
  r.ucp = uint32_t(s.user_clip_plane_enable_mask);
  r.phase = phase;
  r.fx_valid = true;
}
// t1c: kc + target + the stream layout.
inline uint64_t T1cKeyOf(const Rec& r) { return r.t1cb ? NonZero(Mix(r.t1cb, r.f[kLay])) : 0; }
// The key fields of a record from the lean ids (E4BeginDraw; host tests). `target` = the hash of the target
// values t1key adds (physical / logical dims, samples, color write mask, formats).
inline void SetKeys(Rec& r, const Ids& id, uint32_t primitive_type, bool restart, uint64_t target) {
  r.id = id;
  r.f[kKey] = KeyOfIds(id, primitive_type, restart, true);
  r.keyx = KeyOfIds(id, primitive_type, restart, false);
  r.t1key = r.f[kKey] ? NonZero(Mix(r.f[kKey], target)) : 0;
  r.t1xb = r.keyx ? NonZero(Mix(r.keyx, target)) : 0;
}
// t1x: keyx + target + the stream layout (lay is final once the record is committed).
inline uint64_t T1xKeyOf(const Rec& r) { return r.t1xb ? NonZero(Mix(r.t1xb, r.f[kLay])) : 0; }

// The content identity of one constant bank as uploaded (`bytes` = the prefix the shader reads), by the first source
// that has it: the guest-order source bytes (`source`, `source_size`); the lean producer's hash of its ring copy
// (`lean_hash` over `lean_bytes`); the upload mapping (`mapped` set: possibly uncached memory); else a fresh nonce
// (`unknown` set: never equal to anything). A pointer is never part of the identity: equal content at different
// addresses is equal, different content at the same address is not. Sources are tagged, so equal content from
// two sources compares unequal (byte order, coverage): conservative only. `hash` = XXH3 in the renderer.
template <typename Hash>
uint64_t BankId(const uint8_t* source, size_t source_size, uint64_t lean_hash, uint32_t lean_bytes, const uint8_t* mapping,
                size_t bytes, Hash&& hash, uint64_t& nonce, bool& unknown, bool& mapped) {
  if (source && source_size >= bytes) return Mix(Mix(kSeed + 1, hash(source, bytes)), bytes);
  if (lean_hash) return Mix(Mix(kSeed + 2, lean_hash), lean_bytes);
  if (mapping) { mapped = true; return Mix(Mix(kSeed + 3, hash(mapping, bytes)), bytes); }
  unknown = true;
  return Mix(kSeed + 4, ++nonce);
}

// Per-class run record (A-full head issue).
enum RunClass : uint8_t { kRunGbuf, kRunShadow, kRunRefl, kRunClassCount };
inline constexpr const char* kRunClassNames[kRunClassCount] = {"g", "s", "r"};
struct RunRec {
  uint64_t key = 0;        // head key
  uint64_t pseq = 0;       // the predicted members' key sequence (every head)
  uint64_t seq = 0;        // the issued members' key sequence + index counts (issued heads)
  uint32_t predicted = 0;  // predicted members (head included)
  uint32_t members = 0;    // issued members (head included; 0 when not issued)
  bool issued = false;
  // E4 v3: the same three keyed by CONTENT (kc of the head / members, primitive type 0, no restart); 0 = none.
  uint64_t ckey = 0, cpseq = 0, cseq = 0;
};

// One recorded frame's records and its key indices.
struct Frame {
  std::vector<Rec> draws;
  std::unordered_map<uint64_t, uint32_t> by_key;      // Mix(key, occurrence) -> index into draws
  std::unordered_map<uint64_t, uint32_t> occ;         // key -> occurrences so far (Finish)
  std::unordered_map<uint64_t, uint32_t> first_lean;  // key -> index of its first draw
  std::unordered_map<uint64_t, uint32_t> first_t1k;   // t1key -> index of its first draw
  std::unordered_map<uint64_t, uint32_t> by_keyx;     // Mix(keyx, occurrence of the keyx) -> index
  std::unordered_map<uint64_t, uint32_t> occx;        // keyx -> occurrences
  std::unordered_map<uint64_t, uint32_t> first_xs;    // keyx -> index of its first draw
  std::unordered_map<uint64_t, uint32_t> first_t1x;   // t1x -> index of its first draw
  std::array<std::unordered_set<uint64_t>, kCompCount> ids;  // the frame's non-zero raw ids per component
  // E4 v3: content keys (kc / kcr), t1c, content ids per component, and (pipe, draw args) pairing for e4f.
  std::unordered_map<uint64_t, uint32_t> by_kc, occc, first_kc;     // Mix(kc, occurrence) / kc -> occurrences / first
  std::unordered_map<uint64_t, uint32_t> by_kcr, occcr, first_kcr;  // the same for kcr
  std::unordered_map<uint64_t, uint32_t> first_t1c;                 // t1c -> index of its first draw
  std::unordered_map<uint64_t, uint32_t> by_pd, occpd;              // Mix(Mix(pipe, draw), occurrence) -> index
  std::array<std::unordered_set<uint64_t>, kCCompCount> cids;       // the frame's non-zero content ids
  uint32_t slot = kNoSlot;
  uint64_t submitted = 0;
  void ClearIndices() {
    by_key.clear(); occ.clear(); first_lean.clear(); first_t1k.clear();
    by_keyx.clear(); occx.clear(); first_xs.clear(); first_t1x.clear();
    for (auto& s : ids) s.clear();
    by_kc.clear(); occc.clear(); first_kc.clear(); by_kcr.clear(); occcr.clear(); first_kcr.clear();
    first_t1c.clear(); by_pd.clear(); occpd.clear();
    for (auto& s : cids) s.clear();
  }
  void Clear() { draws.clear(); ClearIndices(); slot = kNoSlot; submitted = 0; }
  // Builds the indices (after the frame's last draw).
  void Finish() {
    ClearIndices();
    by_key.reserve(draws.size() * 2);
    by_keyx.reserve(draws.size() * 2);
    for (uint32_t i = 0; i < draws.size(); ++i) {
      const Rec& r = draws[i];
      for (uint32_t c = 0; c < kCompCount; ++c)
        if (r.id[c]) ids[c].insert(r.id[c]);
      if (r.keyx) {
        by_keyx.emplace(Mix(r.keyx, occx[r.keyx]++), i);
        first_xs.emplace(r.keyx, i);
        if (const uint64_t t = T1xKeyOf(r)) first_t1x.emplace(t, i);
      }
      for (uint32_t c = 0; c < kCCompCount; ++c)
        if (r.cid[c]) cids[c].insert(r.cid[c]);
      if (r.kc) {
        by_kc.emplace(Mix(r.kc, occc[r.kc]++), i);
        first_kc.emplace(r.kc, i);
        if (const uint64_t t = T1cKeyOf(r)) first_t1c.emplace(t, i);
      }
      if (r.kcr) {
        by_kcr.emplace(Mix(r.kcr, occcr[r.kcr]++), i);
        first_kcr.emplace(r.kcr, i);
      }
      if (r.fx_valid) {
        const uint64_t pd = Mix(Mix(kSeed + 0x30, r.f[kPipe]), r.f[kDraw]);
        by_pd.emplace(Mix(pd, occpd[pd]++), i);
      }
      const uint64_t k = r.f[kKey];
      if (!k) continue;
      const uint32_t o = occ[k]++;
      by_key.emplace(Mix(k, o), i);
      first_lean.emplace(k, i);
      if (r.t1key) first_t1k.emplace(r.t1key, i);
    }
  }
};
struct RunFrame {
  std::vector<RunRec> runs;
  std::unordered_map<uint64_t, uint32_t> by_key;   // Mix(head key, occurrence) -> index
  std::unordered_map<uint64_t, uint32_t> by_ckey;  // Mix(head content key, occurrence) -> index (ckey != 0)
  void Finish() {
    std::unordered_map<uint64_t, uint32_t> occ, cocc;
    by_key.clear();
    by_ckey.clear();
    for (uint32_t i = 0; i < runs.size(); ++i) {
      by_key.emplace(Mix(runs[i].key, occ[runs[i].key]++), i);
      if (runs[i].ckey) by_ckey.emplace(Mix(runs[i].ckey, cocc[runs[i].ckey]++), i);
    }
  }
};

// Window sums (divided by frames in the line).
struct Cmp {  // one (mode, distance) comparison
  uint64_t matched = 0;
  std::array<uint64_t, kFieldCount> eq{};
  uint64_t bind = 0, t1 = 0, tmpl = 0, frozen = 0;
  std::array<uint64_t, kCompCount> ceq{};  // pairs whose raw lean id of the component is equal (0 == 0 counts)
};
struct Fd { uint64_t hit = 0, conf = 0, miss = 0; };
struct FdSet { Fd in, d1, d2, tb; };  // per key kind
// e4f: pairs of draws with the same (pipe, draw args, occurrence) in the d1 / d2 frame (both with a decoded
// fixed state): all of them, those with an equal fixed id, and those whose fixed ids DIFFER (`pairs`) with,
// per group, how many of these differ; fxc / rec = the fx / fr content differs (fx has no clip planes); none = no decoded group
// differs (the raw-only words: window offset, the stencil byte words, the key's active color mask / local
// stencil / depth-clamp cvar); ucp_off = the clip plane words differ while both UCP enable masks are 0.
struct FxDiff {
  uint64_t all = 0, fxeq = 0, pairs = 0, fxc = 0, rec = 0, none = 0, ucp_off = 0;
  std::array<uint64_t, kFxGroupCount> g{};
};
// A sampled draw pair (kind 1 / 2: a d1 / d2 pair with different fixed ids; kind 0: the first in-frame change
// of the clip plane words, a = the draw before, b = the draw at the change).
struct FxSample {
  uint32_t kind = 0, ia = 0, ib = 0, pa = 0, pb = 0, ua = 0, ub = 0, groups = 0, draws = 0;
  std::array<uint32_t, 4> plane_a{}, plane_b{};
  uint64_t fxa = 0, fxb = 0;
};
inline constexpr uint32_t kFxSamplesPerWindow = 4;
struct Window {
  uint64_t frames = 0, draws = 0, nokey = 0, dup = 0, cost_ns = 0, hash_ns = 0;
  uint64_t cunk = 0, cmap = 0;    // draws with a const nonce / a bank hashed from the upload mapping
  uint64_t empty = 0;             // recorder iterations without a translated draw (not counted as frames)
  uint64_t no_d1 = 0, no_d2 = 0;  // frames whose d1 / d2 frame was missing (start, gap, slot)
  uint64_t slot_mm = 0, gap = 0, slot_split = 0;
  uint64_t tb_reset = 0;          // simulated tables cleared at their bound
  Cmp key[2], ord[2];             // [0] = d1, [1] = d2
  FdSet fd_lean, fd_t1k;
  // The cross-frame key kind (keyx / t1x: without the frame-scoped stream set) and the component diagnostics.
  uint64_t dupx = 0;              // keyed draws beyond the first of their keyx
  Cmp keyx[2];                    // matching by (keyx, occurrence), d1 / d2
  FdSet fd_xs, fd_t1x;            // functional dependence on keyx / t1x
  std::array<uint64_t, kCompCount> nz{};  // draws whose component id is non-zero
  // presence: draws whose non-zero component id appears ANYWHERE in the d1 / d2 frame (pres), out of the
  // non-zero ones of frames that had that frame (pden)
  std::array<uint64_t, kCompCount> pres[2]{}, pden[2]{};
  uint64_t aborted = 0;           // records opened, then closed without a commit (fail(), empty fan: E4Scope)
  // runs per class: all heads, issued heads, issued members, issued + equal at d1 / d2 (heads, members),
  // predicted sequence equal at d1 / d2 (any issue), frames with heads of the class
  std::array<uint64_t, kRunClassCount> heads{}, issued{}, members{}, hit1{}, hit2{}, mhit1{}, mhit2{}, phit1{}, phit2{}, rframes{};
  // E4 v3 content (line e4c).
  uint64_t dupc = 0, dupcr = 0;     // draws beyond the first of their kc / kcr
  uint64_t memo_mm = 0, rec_mm = 0; // draws whose command signature / recorded hash disagrees with E4's (renderer)
  uint64_t ssall = 0;               // draws whose ss content took all streams (no valid required-stream hint)
  Cmp kc[2], kcr[2];                // matching by (kc, occurrence) / (kcr, occurrence), d1 / d2
  FdSet fd_kc, fd_kcr, fd_t1c;      // functional dependence of (pipe, dyn, lay) on kc / kcr / t1c
  std::array<uint64_t, kCCompCount> cnz{}, cpres[2]{}, cpden[2]{};  // content presence (as nz / pres / pden)
  // runs keyed by content (heads with a content key): head hits, member hits, predicted-sequence hits
  std::array<uint64_t, kRunClassCount> cheads{}, chit1{}, chit2{}, cmhit1{}, cmhit2{}, cphit1{}, cphit2{};
  // E4 v3 fixed diff (line e4f).
  FxDiff fxd[2];
  uint64_t fx_distinct = 0;         // distinct non-zero fixed ids per frame (sum)
  uint64_t fx_new = 0, fx_new_frames = 0;  // ... of them absent from the d1 frame (frames that had a d1)
  uint64_t fx_draws_new = 0;        // draws whose fixed id is absent from the d1 frame
  uint64_t plane_changes = 0;       // in-frame changes of the clip plane words between consecutive draws
  uint64_t plane_frames = 0;        // frames with at least one change
  uint64_t plane_first = 0;         // sum over those frames: ordinal of the first draw whose planes differ from draw 0's
  uint64_t plane_first_permille = 0;  // ... as a fraction of the frame's draws (per mille)
  uint64_t plane_carry = 0, plane_carry_n = 0;  // frames whose first draw has the d1 frame's LAST planes / frames with d1
  uint64_t plane_distinct = 0;      // distinct plane values per frame (sum)
  std::vector<FxSample> fsamples;   // at most kFxSamplesPerWindow
};

inline void Accumulate(Cmp& c, const Rec& a, const Rec& b) {
  ++c.matched;
  bool e[kFieldCount];
  for (uint32_t i = 0; i < kFieldCount; ++i) { e[i] = a.f[i] == b.f[i]; c.eq[i] += e[i]; }
  const bool bind = e[kPipe] && e[kSets] && e[kDyn];
  const bool tmpl = bind && e[kLay] && e[kVb] && e[kIb] && e[kDraw];
  c.bind += bind; c.t1 += e[kPipe] && e[kDyn] && e[kLay]; c.tmpl += tmpl; c.frozen += tmpl && e[kPush] && e[kConst];
  for (uint32_t i = 0; i < kCompCount; ++i) c.ceq[i] += a.id[i] == b.id[i];
}
// Matching by (key kind, occurrence) through one of Frame's index maps (both built by Frame::Finish).
inline void CompareBy(const Frame& cur, const Frame& prev, std::unordered_map<uint64_t, uint32_t> Frame::*index, Cmp& c) {
  const auto& pm = prev.*index;
  for (const auto& [k, i] : cur.*index) {
    const auto it = pm.find(k);
    if (it != pm.end()) Accumulate(c, cur.draws[i], prev.draws[it->second]);
  }
}
// cur against an earlier frame `prev` (null: none) into key / ord / keyx.
inline void Compare(const Frame& cur, const Frame* prev, Cmp& key, Cmp& ord, Cmp& keyx) {
  if (!prev) return;
  const size_t n = std::min(cur.draws.size(), prev->draws.size());
  for (size_t i = 0; i < n; ++i) Accumulate(ord, cur.draws[i], prev->draws[i]);
  CompareBy(cur, *prev, &Frame::by_key, key);
  CompareBy(cur, *prev, &Frame::by_keyx, keyx);
}
// Presence of each non-zero component id of cur's draws anywhere in `prev` (null: none, nothing counted).
inline void Presence(const Frame& cur, const Frame* prev, std::array<uint64_t, kCompCount>& pres,
                     std::array<uint64_t, kCompCount>& pden) {
  if (!prev) return;
  for (const Rec& r : cur.draws)
    for (uint32_t c = 0; c < kCompCount; ++c) {
      if (!r.id[c]) continue;
      ++pden[c];
      pres[c] += prev->ids[c].count(r.id[c]) != 0;
    }
}
// Presence of each non-zero CONTENT id of cur's draws anywhere in `prev` (null: none).
inline void CPresence(const Frame& cur, const Frame* prev, std::array<uint64_t, kCCompCount>& pres,
                      std::array<uint64_t, kCCompCount>& pden) {
  if (!prev) return;
  for (const Rec& r : cur.draws)
    for (uint32_t c = 0; c < kCCompCount; ++c) {
      if (!r.cid[c]) continue;
      ++pden[c];
      pres[c] += prev->cids[c].count(r.cid[c]) != 0;
    }
}
inline uint64_t LeanKeyOf(const Rec& r) { return r.f[kKey]; }
inline uint64_t T1KeyOf(const Rec& r) { return r.t1key; }
inline uint64_t XsKeyOf(const Rec& r) { return r.keyx; }
inline uint64_t KcKeyOf(const Rec& r) { return r.kc; }
inline uint64_t KcrKeyOf(const Rec& r) { return r.kcr; }
inline void AddSample(Window& w, const FxSample& s) {
  // at most kFxSamplesPerWindow pair samples (kind 1 / 2) and 2 in-frame change samples (kind 0)
  uint32_t n = 0;
  for (const FxSample& x : w.fsamples) n += (x.kind == 0) == (s.kind == 0);
  if (n < (s.kind == 0 ? 2u : kFxSamplesPerWindow)) w.fsamples.push_back(s);
}
inline uint32_t FxGroupMask(const Rec& a, const Rec& b) {
  uint32_t m = 0;
  for (uint32_t g = 0; g < kFxGroupCount; ++g) m |= uint32_t(a.fxg[g] != b.fxg[g]) << g;
  return m;
}
// e4f pairs: cur against `prev` (null: none) by (pipe, draw args, occurrence); `dist` 1 / 2.
inline void FxCompare(const Frame& cur, const Frame* prev, uint32_t dist, Window& w) {
  if (!prev) return;
  FxDiff& d = w.fxd[dist - 1];
  for (const auto& [k, i] : cur.by_pd) {
    const auto it = prev->by_pd.find(k);
    if (it == prev->by_pd.end()) continue;
    const Rec& a = cur.draws[i];
    const Rec& b = prev->draws[it->second];
    ++d.all;
    if (a.id[kFx] == b.id[kFx]) { ++d.fxeq; continue; }
    ++d.pairs;
    const uint32_t m = FxGroupMask(a, b);
    for (uint32_t g = 0; g < kFxGroupCount; ++g) d.g[g] += (m >> g) & 1;
    d.fxc += a.cid[kCFx] != b.cid[kCFx];
    d.rec += a.cid[kCFr] != b.cid[kCFr];
    d.none += m == 0;
    d.ucp_off += ((m >> kGUcp) & 1) && a.ucp == 0 && b.ucp == 0;
    FxSample s;
    s.kind = dist; s.ia = i; s.ib = it->second; s.pa = a.phase; s.pb = b.phase; s.ua = a.ucp; s.ub = b.ucp;
    s.groups = m; s.draws = uint32_t(cur.draws.size()); s.plane_a = a.plane; s.plane_b = b.plane;
    s.fxa = a.id[kFx]; s.fxb = b.id[kFx];
    AddSample(w, s);
  }
}
// e4f per frame: distinct / new fixed ids, the in-frame clip plane changes, and whether the frame starts with
// the d1 frame's last planes (a plane value latched across Present).
inline void FxFrame(const Frame& cur, const Frame* d1, Window& w) {
  w.fx_distinct += cur.ids[kFx].size();
  if (d1) {
    ++w.fx_new_frames;
    for (const uint64_t id : cur.ids[kFx]) w.fx_new += d1->ids[kFx].count(id) == 0;
    for (const Rec& r : cur.draws) w.fx_draws_new += r.id[kFx] && d1->ids[kFx].count(r.id[kFx]) == 0;
  }
  const Rec* first = nullptr;
  const Rec* last = nullptr;
  uint32_t first_index = 0;
  bool changed = false;
  std::unordered_set<uint64_t> planes;
  for (uint32_t i = 0; i < cur.draws.size(); ++i) {
    const Rec& r = cur.draws[i];
    if (!r.fx_valid) continue;
    planes.insert(Mix(Mix(kSeed, uint64_t(r.plane[0]) | (uint64_t(r.plane[1]) << 32)),
                      uint64_t(r.plane[2]) | (uint64_t(r.plane[3]) << 32)));
    if (!first) { first = &r; first_index = i; }
    if (last && last->plane != r.plane) {
      ++w.plane_changes;
      if (!changed && r.plane != first->plane) {
        changed = true;
        ++w.plane_frames;
        w.plane_first += i - first_index;
        w.plane_first_permille += uint64_t(i) * 1000 / cur.draws.size();
        FxSample s;
        s.kind = 0; s.ia = uint32_t(last - cur.draws.data()); s.ib = i; s.pa = last->phase; s.pb = r.phase;
        s.ua = last->ucp; s.ub = r.ucp; s.groups = FxGroupMask(*last, r); s.draws = uint32_t(cur.draws.size());
        s.plane_a = last->plane; s.plane_b = r.plane; s.fxa = last->id[kFx]; s.fxb = r.id[kFx];
        AddSample(w, s);
      }
    }
    last = &r;
  }
  w.plane_distinct += planes.size();
  if (d1 && first) {
    const Rec* prev_last = nullptr;
    for (auto it = d1->draws.rbegin(); it != d1->draws.rend(); ++it)
      if (it->fx_valid) { prev_last = &*it; break; }
    if (prev_last) {
      ++w.plane_carry_n;
      w.plane_carry += prev_last->plane == first->plane;
    }
  }
}
// Functional dependence inside the frame: every keyed draw after the first of its key.
template <uint64_t (*KeyOf)(const Rec&)>
inline void FdInFrame(const Frame& cur, const std::unordered_map<uint64_t, uint32_t>& first, Fd& fd) {
  for (uint32_t i = 0; i < cur.draws.size(); ++i) {
    const uint64_t k = KeyOf(cur.draws[i]);
    if (!k) continue;
    const auto it = first.find(k);
    if (it == first.end() || it->second == i) continue;
    (cur.draws[it->second].T1() == cur.draws[i].T1() ? fd.hit : fd.conf) += 1;
  }
}
// Against the first draw with the key in an earlier frame.
template <uint64_t (*KeyOf)(const Rec&)>
inline void FdCross(const Frame& cur, const Frame* prev, const std::unordered_map<uint64_t, uint32_t> Frame::*first, Fd& fd) {
  if (!prev) return;
  const auto& m = prev->*first;
  for (const Rec& r : cur.draws) {
    const uint64_t k = KeyOf(r);
    if (!k) continue;
    const auto it = m.find(k);
    if (it == m.end()) { ++fd.miss; continue; }
    (prev->draws[it->second].T1() == r.T1() ? fd.hit : fd.conf) += 1;
  }
}
// The simulated persistent table key -> last T1 value.
inline constexpr size_t kTableBound = size_t(1) << 17;
template <uint64_t (*KeyOf)(const Rec&)>
inline void FdTable(const Frame& cur, std::unordered_map<uint64_t, uint64_t>& table, Fd& fd, uint64_t& resets) {
  for (const Rec& r : cur.draws) {
    const uint64_t k = KeyOf(r);
    if (!k) continue;
    const uint64_t v = r.T1();
    auto [it, inserted] = table.try_emplace(k, v);
    if (inserted) { ++fd.miss; continue; }
    if (it->second == v) { ++fd.hit; } else { ++fd.conf; it->second = v; }
  }
  if (table.size() > kTableBound) { table.clear(); ++resets; }
}
// The frame's own counts (draws, no key, duplicate keys, const identities) into w; cur.Finish() must have run.
inline void CountFrame(const Frame& cur, Window& w) {
  ++w.frames;
  w.draws += cur.draws.size();
  uint64_t keyed = 0;
  uint64_t keyedx = 0, keyedc = 0, keyedcr = 0;
  for (const Rec& r : cur.draws) {
    keyed += r.f[kKey] != 0; keyedx += r.keyx != 0; w.cunk += r.const_unknown; w.cmap += r.const_mapped;
    keyedc += r.kc != 0; keyedcr += r.kcr != 0;
    for (uint32_t c = 0; c < kCompCount; ++c) w.nz[c] += r.id[c] != 0;
    for (uint32_t c = 0; c < kCCompCount; ++c) w.cnz[c] += r.cid[c] != 0;
  }
  w.nokey += cur.draws.size() - keyed;
  w.dup += keyed - cur.occ.size();  // keyed draws beyond the first of their key
  w.dupx += keyedx - cur.occx.size();
  w.dupc += keyedc - cur.occc.size();
  w.dupcr += keyedcr - cur.occcr.size();
}
// Runs of one class: cur against the last two frames that had heads of the class.
inline void CompareRuns(const RunFrame& cur, const RunFrame* p1, const RunFrame* p2, RunClass c, Window& w) {
  if (cur.runs.empty()) return;
  ++w.rframes[c];
  std::unordered_map<uint64_t, uint32_t> occ;
  for (const RunRec& r : cur.runs) {
    ++w.heads[c];
    if (r.issued) { ++w.issued[c]; w.members[c] += r.members; }
    const uint64_t k = Mix(r.key, occ[r.key]++);
    const RunFrame* prev[2] = {p1, p2};
    for (int d = 0; d < 2; ++d) {
      if (!prev[d]) continue;
      const auto it = prev[d]->by_key.find(k);
      if (it == prev[d]->by_key.end()) continue;
      const RunRec& p = prev[d]->runs[it->second];
      if (p.pseq == r.pseq) ++(d ? w.phit2 : w.phit1)[c];
      if (r.issued && p.issued && p.seq == r.seq) { ++(d ? w.hit2 : w.hit1)[c]; (d ? w.mhit2 : w.mhit1)[c] += r.members; }
    }
  }
  // The same keyed by content (heads with a content key).
  std::unordered_map<uint64_t, uint32_t> cocc;
  for (const RunRec& r : cur.runs) {
    if (!r.ckey) continue;
    ++w.cheads[c];
    const uint64_t k = Mix(r.ckey, cocc[r.ckey]++);
    const RunFrame* prev[2] = {p1, p2};
    for (int d = 0; d < 2; ++d) {
      if (!prev[d]) continue;
      const auto it = prev[d]->by_ckey.find(k);
      if (it == prev[d]->by_ckey.end()) continue;
      const RunRec& p = prev[d]->runs[it->second];
      if (p.cpseq == r.cpseq) ++(d ? w.cphit2 : w.cphit1)[c];
      if (r.issued && p.issued && p.cseq == r.cseq) { ++(d ? w.chit2 : w.chit1)[c]; (d ? w.cmhit2 : w.cmhit1)[c] += r.members; }
    }
  }
}

// Lines (per frame averages; `secs` = the window's wall seconds; `serial` = the window number, on every line):
//   GTA4CPU e4 w= frames= secs= empty= draws= nokey= dup= cunk= cmap= no_d1= no_d2= slot_mm= gap= slot_split=
//       cost_us= hash_us= | key1 m= <fields> bind= t1= tmpl= frozen= | key2 ...
//   GTA4CPU e4o w= frames= | ord1 ... | ord2 ...
//   GTA4CPU e4t w= frames= tb_reset= | lean in_h= in_c= d1_h= d1_c= d1_m= d2_h= d2_c= d2_m= tb_h= tb_c= tb_m= | t1k ...
//   GTA4CPU e4r w= frames= g_frames= g_heads= g_issued= g_members= g_hit1= g_hit2= g_mhit1= g_mhit2= g_phit1=
//       g_phit2= s_... r_...
//   GTA4CPU e4k w= frames= aborted= af_skip= | nz tg= fx= mt= ts= ss= | pres1 ... | pden1 ... | pres2 ... | pden2 ...
//       | ord1 m= tg= ... ss= | ord2 ... | key1 ... | key2 ... | kx1 ... | kx2 ...
//     (per component: nz = draws with a non-zero id; pres / pden = present anywhere in the d1 / d2 frame / non-zero
//      draws of frames that had it; per comparison: matched pairs with an equal raw id; af_skip = A-full members
//      issued inside a head (all classes, head excluded): they never enter RecordIndexedPrimitive, so not in draws)
//   GTA4CPU e4x w= frames= dupx= | kx1 <fields as key1> | kx2 ... | xs <fd as lean> | t1x ...
//     (the cross-frame key kind: keyx / t1x without the stream set)
//   GTA4CPU e4c w= frames= dupc= dupcr= memo_mm= rec_mm= ssall= | cnz tg= fx= mt= ts= ss= fr= | cpres1 ... | cpden1 ...
//       | cpres2 ... | cpden2 ... | kc1 <fields as key1> | kc2 ... | kcr1 ... | kcr2 ... | kc1i m= tg= .. ss= | kc2i ...
//       | fkc <fd as lean> | fkcr ... | t1c ... | cruns g_cheads= g_chit1= g_chit2= g_cmhit1= g_cmhit2= g_cphit1= g_cphit2= s_.. r_..
//     (content keys, E4 v3: presence of content ids; kc / kcr matching; kcNi = pairs equal in content whose RAW
//      lean id of a component is equal; functional dependence on kc / kcr / t1c; runs keyed by content)
//   GTA4CPU e4f w= frames= fx_distinct= fx_new= fx_draws_new= fx_new_frames= pch= pdistinct= pfr= pfirst= pfrac= pcarry=
//       pcarry_n= | d1 all= fxeq= pairs= ds= clip= ucp= cull= blend= bconst= atest= aref= sref= dbias= wmask= vp= sc= dclamp=
//       fxc= rec= none= ucp_off= | d2 ...
//     (the decoded fixed-state diff, FxDiff / FxFrame; fx_new / fx_draws_new per frame WITH a d1 frame; pfirst / pfrac
//      per frame with a plane change; pcarry of pcarry_n frames start with the d1 frame's last planes)
//   GTA4CPU e4fs w= k=sw|d1|d2 i= j= draws= ph=a/b ucp=a/b fx=a/b groups=g,.. plane=x,y,z,w/x,y,z,w   (<= 4 + 2 samples)
inline std::string CompText(const char* name, const std::array<uint64_t, kCompCount>& v, double f, const uint64_t* m = nullptr) {
  std::string s;
  char b[64];
  std::snprintf(b, sizeof(b), " | %s", name); s += b;
  if (m) { std::snprintf(b, sizeof(b), " m=%.1f", double(*m) / f); s += b; }
  for (uint32_t c = 0; c < kCompCount; ++c) { std::snprintf(b, sizeof(b), " %s=%.1f", kCompNames[c], double(v[c]) / f); s += b; }
  return s;
}
inline std::string CCompText(const char* name, const std::array<uint64_t, kCCompCount>& v, double f) {
  std::string s;
  char b[64];
  std::snprintf(b, sizeof(b), " | %s", name); s += b;
  for (uint32_t c = 0; c < kCCompCount; ++c) { std::snprintf(b, sizeof(b), " %s=%.1f", kCCompNames[c], double(v[c]) / f); s += b; }
  return s;
}
inline std::string CmpText(const char* name, const Cmp& c, double f) {
  std::string s;
  char b[64];
  std::snprintf(b, sizeof(b), " | %s m=%.1f", name, double(c.matched) / f); s += b;
  for (uint32_t i = 0; i < kFieldCount; ++i) { std::snprintf(b, sizeof(b), " %s=%.1f", kFieldNames[i], double(c.eq[i]) / f); s += b; }
  std::snprintf(b, sizeof(b), " bind=%.1f t1=%.1f tmpl=%.1f frozen=%.1f", double(c.bind) / f, double(c.t1) / f, double(c.tmpl) / f,
                double(c.frozen) / f);
  s += b;
  return s;
}
inline std::string FdText(const char* name, const FdSet& s, double f) {
  char b[256];
  std::snprintf(b, sizeof(b), " | %s in_h=%.1f in_c=%.1f d1_h=%.1f d1_c=%.1f d1_m=%.1f d2_h=%.1f d2_c=%.1f d2_m=%.1f tb_h=%.1f tb_c=%.1f tb_m=%.1f",
                name, double(s.in.hit) / f, double(s.in.conf) / f, double(s.d1.hit) / f, double(s.d1.conf) / f, double(s.d1.miss) / f,
                double(s.d2.hit) / f, double(s.d2.conf) / f, double(s.d2.miss) / f, double(s.tb.hit) / f, double(s.tb.conf) / f,
                double(s.tb.miss) / f);
  return b;
}
inline std::vector<std::string> FormatLines(const Window& w, double secs, uint64_t serial = 0) {
  const double f = w.frames ? double(w.frames) : 1.0;
  const auto u = [](uint64_t v) { return (unsigned long long)v; };
  std::vector<std::string> out;
  char b[512];
  std::snprintf(b, sizeof(b),
                "GTA4CPU e4 w=%llu frames=%llu secs=%.1f empty=%llu draws=%.1f nokey=%.1f dup=%.1f cunk=%.1f cmap=%.1f no_d1=%llu "
                "no_d2=%llu slot_mm=%llu gap=%llu slot_split=%llu cost_us=%.1f hash_us=%.1f",
                u(serial), u(w.frames), secs, u(w.empty), double(w.draws) / f, double(w.nokey) / f, double(w.dup) / f,
                double(w.cunk) / f, double(w.cmap) / f, u(w.no_d1), u(w.no_d2), u(w.slot_mm), u(w.gap), u(w.slot_split),
                double(w.cost_ns) / f / 1000.0, double(w.hash_ns) / f / 1000.0);
  out.push_back(std::string(b) + CmpText("key1", w.key[0], f) + CmpText("key2", w.key[1], f));
  std::snprintf(b, sizeof(b), "GTA4CPU e4o w=%llu frames=%llu", u(serial), u(w.frames));
  out.push_back(std::string(b) + CmpText("ord1", w.ord[0], f) + CmpText("ord2", w.ord[1], f));
  std::snprintf(b, sizeof(b), "GTA4CPU e4t w=%llu frames=%llu tb_reset=%llu", u(serial), u(w.frames), u(w.tb_reset));
  out.push_back(std::string(b) + FdText("lean", w.fd_lean, f) + FdText("t1k", w.fd_t1k, f));
  std::string r;
  std::snprintf(b, sizeof(b), "GTA4CPU e4r w=%llu frames=%llu", u(serial), u(w.frames)); r = b;
  for (uint32_t c = 0; c < kRunClassCount; ++c) {
    const double rf = w.rframes[c] ? double(w.rframes[c]) : 1.0;  // per frame WITH heads of the class
    const char* n = kRunClassNames[c];
    std::snprintf(b, sizeof(b),
                  " %s_frames=%llu %s_heads=%.1f %s_issued=%.1f %s_members=%.1f %s_hit1=%.1f %s_hit2=%.1f %s_mhit1=%.1f %s_mhit2=%.1f"
                  " %s_phit1=%.1f %s_phit2=%.1f",
                  n, u(w.rframes[c]), n, double(w.heads[c]) / rf, n, double(w.issued[c]) / rf, n, double(w.members[c]) / rf,
                  n, double(w.hit1[c]) / rf, n, double(w.hit2[c]) / rf, n, double(w.mhit1[c]) / rf, n, double(w.mhit2[c]) / rf,
                  n, double(w.phit1[c]) / rf, n, double(w.phit2[c]) / rf);
    r += b;
  }
  out.push_back(r);
  uint64_t skipped = 0;
  for (uint32_t c = 0; c < kRunClassCount; ++c) skipped += w.members[c] - w.issued[c];
  std::snprintf(b, sizeof(b), "GTA4CPU e4k w=%llu frames=%llu aborted=%.1f af_skip=%.1f", u(serial), u(w.frames),
                double(w.aborted) / f, double(skipped) / f);
  std::string k = b;
  k += CompText("nz", w.nz, f);
  k += CompText("pres1", w.pres[0], f) + CompText("pden1", w.pden[0], f);
  k += CompText("pres2", w.pres[1], f) + CompText("pden2", w.pden[1], f);
  const char* cn[6] = {"ord1", "ord2", "key1", "key2", "kx1", "kx2"};
  const Cmp* cc[6] = {&w.ord[0], &w.ord[1], &w.key[0], &w.key[1], &w.keyx[0], &w.keyx[1]};
  for (int i = 0; i < 6; ++i) k += CompText(cn[i], cc[i]->ceq, f, &cc[i]->matched);
  out.push_back(k);
  std::snprintf(b, sizeof(b), "GTA4CPU e4x w=%llu frames=%llu dupx=%.1f", u(serial), u(w.frames), double(w.dupx) / f);
  out.push_back(std::string(b) + CmpText("kx1", w.keyx[0], f) + CmpText("kx2", w.keyx[1], f) + FdText("xs", w.fd_xs, f) +
                FdText("t1x", w.fd_t1x, f));
  // e4c: content keys.
  std::snprintf(b, sizeof(b), "GTA4CPU e4c w=%llu frames=%llu dupc=%.1f dupcr=%.1f memo_mm=%.1f rec_mm=%.1f ssall=%.1f",
                u(serial), u(w.frames), double(w.dupc) / f, double(w.dupcr) / f, double(w.memo_mm) / f, double(w.rec_mm) / f,
                double(w.ssall) / f);
  std::string c = b;
  c += CCompText("cnz", w.cnz, f);
  c += CCompText("cpres1", w.cpres[0], f) + CCompText("cpden1", w.cpden[0], f);
  c += CCompText("cpres2", w.cpres[1], f) + CCompText("cpden2", w.cpden[1], f);
  c += CmpText("kc1", w.kc[0], f) + CmpText("kc2", w.kc[1], f) + CmpText("kcr1", w.kcr[0], f) + CmpText("kcr2", w.kcr[1], f);
  // raw lean id equality on content-matched pairs (equal content under other ids)
  c += CompText("kc1i", w.kc[0].ceq, f, &w.kc[0].matched) + CompText("kc2i", w.kc[1].ceq, f, &w.kc[1].matched);
  c += FdText("fkc", w.fd_kc, f) + FdText("fkcr", w.fd_kcr, f) + FdText("t1c", w.fd_t1c, f);
  c += " | cruns";
  for (uint32_t k = 0; k < kRunClassCount; ++k) {
    const double rf = w.rframes[k] ? double(w.rframes[k]) : 1.0;
    const char* n = kRunClassNames[k];
    std::snprintf(b, sizeof(b), " %s_cheads=%.1f %s_chit1=%.1f %s_chit2=%.1f %s_cmhit1=%.1f %s_cmhit2=%.1f %s_cphit1=%.1f %s_cphit2=%.1f",
                  n, double(w.cheads[k]) / rf, n, double(w.chit1[k]) / rf, n, double(w.chit2[k]) / rf, n, double(w.cmhit1[k]) / rf,
                  n, double(w.cmhit2[k]) / rf, n, double(w.cphit1[k]) / rf, n, double(w.cphit2[k]) / rf);
    c += b;
  }
  out.push_back(c);
  // e4f: the fixed-state diff.
  const double nf = w.fx_new_frames ? double(w.fx_new_frames) : 1.0;
  const double pf = w.plane_frames ? double(w.plane_frames) : 1.0;
  std::snprintf(b, sizeof(b),
                "GTA4CPU e4f w=%llu frames=%llu fx_distinct=%.1f fx_new=%.1f fx_draws_new=%.1f fx_new_frames=%llu pch=%.1f "
                "pdistinct=%.1f pfr=%llu pfirst=%.1f pfrac=%.3f pcarry=%llu pcarry_n=%llu",
                u(serial), u(w.frames), double(w.fx_distinct) / f, double(w.fx_new) / nf, double(w.fx_draws_new) / nf,
                u(w.fx_new_frames), double(w.plane_changes) / f, double(w.plane_distinct) / f, u(w.plane_frames),
                double(w.plane_first) / pf, double(w.plane_first_permille) / pf / 1000.0, u(w.plane_carry), u(w.plane_carry_n));
  std::string x = b;
  for (int d = 0; d < 2; ++d) {
    const FxDiff& e = w.fxd[d];
    std::snprintf(b, sizeof(b), " | d%d all=%.1f fxeq=%.1f pairs=%.1f", d + 1, double(e.all) / f, double(e.fxeq) / f, double(e.pairs) / f);
    x += b;
    for (uint32_t g = 0; g < kFxGroupCount; ++g) { std::snprintf(b, sizeof(b), " %s=%.1f", kFxGroupNames[g], double(e.g[g]) / f); x += b; }
    std::snprintf(b, sizeof(b), " fxc=%.1f rec=%.1f none=%.1f ucp_off=%.1f", double(e.fxc) / f, double(e.rec) / f, double(e.none) / f,
                  double(e.ucp_off) / f);
    x += b;
  }
  out.push_back(x);
  // e4fs: samples (kind sw = the first in-frame plane change, d1 / d2 = a pair with different fixed ids).
  for (const FxSample& s : w.fsamples) {
    std::string groups;
    for (uint32_t g = 0; g < kFxGroupCount; ++g)
      if ((s.groups >> g) & 1) { if (!groups.empty()) groups += ","; groups += kFxGroupNames[g]; }
    if (groups.empty()) groups = "none";
    std::snprintf(b, sizeof(b),
                  "GTA4CPU e4fs w=%llu k=%s i=%u j=%u draws=%u ph=%u/%u ucp=%u/%u fx=%llu/%llu groups=%s "
                  "plane=%08x,%08x,%08x,%08x/%08x,%08x,%08x,%08x",
                  u(serial), s.kind == 0 ? "sw" : s.kind == 1 ? "d1" : "d2", s.ia, s.ib, s.draws, s.pa, s.pb, s.ua, s.ub,
                  u(s.fxa), u(s.fxb), groups.c_str(), s.plane_a[0], s.plane_a[1], s.plane_a[2], s.plane_a[3], s.plane_b[0],
                  s.plane_b[1], s.plane_b[2], s.plane_b[3]);
    out.push_back(b);
  }
  return out;
}

// The recorder-side state: three draw frames (cur, and two back) and per class three run frames, rotated per
// frame; the simulated T1 tables.
struct State {
  Frame frames[3];
  uint32_t cur = 0;          // index of the frame being recorded
  bool have[3] = {};         // frames[i] holds a finished frame
  RunFrame runs[kRunClassCount][3];
  uint32_t rcur[kRunClassCount] = {};
  bool rhave[kRunClassCount][3] = {};
  std::unordered_map<uint64_t, uint64_t> tb_lean, tb_t1k, tb_xs, tb_t1x, tb_kc, tb_kcr, tb_t1c;
  Window w;

  Frame& Cur() { return frames[cur]; }
  const Frame* Back(uint32_t d) const { const uint32_t i = (cur + 3 - d) % 3; return have[i] ? &frames[i] : nullptr; }
  void Reset() {
    for (auto& f : frames) f.Clear();
    for (bool& h : have) h = false;
    for (auto& c : runs) for (auto& f : c) { f.runs.clear(); f.by_key.clear(); f.by_ckey.clear(); }
    for (auto& c : rhave) for (bool& h : c) h = false;
    cur = 0; for (uint32_t& c : rcur) c = 0;
    tb_lean.clear(); tb_t1k.clear(); tb_xs.clear(); tb_t1x.clear(); tb_kc.clear(); tb_kcr.clear(); tb_t1c.clear();
    w = Window{};
  }
  // The frame-context slot / submitted frame of a draw of the current frame (the first draw sets them).
  void NoteFrameId(uint32_t slot, uint64_t submitted) {
    Frame& f = frames[cur];
    if (f.slot == kNoSlot) { f.slot = slot; f.submitted = submitted; }
    else if (f.slot != slot) ++w.slot_split;
  }
  // d2: the most recent earlier frame of the current frame's slot (two back when it is of the slot; else one
  // back when that one is, counted in slot_mm); frames without a slot: two back.
  const Frame* SameSlot(const Frame& f) {
    const Frame* b1 = Back(1);
    const Frame* b2 = Back(2);
    if (f.slot == kNoSlot) return b2;
    if (b2 && b2->slot == f.slot) return b2;
    if (b2 || (b1 && b1->slot == f.slot)) ++w.slot_mm;
    return b1 && b1->slot == f.slot ? b1 : nullptr;
  }
  // End of a recorded frame: finish, compare, count, rotate.
  void EndFrame() {
    Frame& f = frames[cur];
    bool any_runs = false;
    for (uint32_t c = 0; c < kRunClassCount; ++c) any_runs |= !runs[c][rcur[c]].runs.empty();
    if (f.draws.empty() && !any_runs) {  // nothing translated (no frame / a present-only job): history unchanged
      ++w.empty;
      f.Clear();
      return;
    }
    f.Finish();
    CountFrame(f, w);
    const Frame* d1 = Back(1);
    const Frame* d2 = SameSlot(f);
    if (!d1) ++w.no_d1;
    if (!d2) ++w.no_d2;
    if (d1 && f.slot != kNoSlot && d1->slot != kNoSlot && f.submitted != d1->submitted + 1) ++w.gap;
    Compare(f, d1, w.key[0], w.ord[0], w.keyx[0]);
    Compare(f, d2, w.key[1], w.ord[1], w.keyx[1]);
    Presence(f, d1, w.pres[0], w.pden[0]);
    Presence(f, d2, w.pres[1], w.pden[1]);
    FdInFrame<LeanKeyOf>(f, f.first_lean, w.fd_lean.in);
    FdInFrame<T1KeyOf>(f, f.first_t1k, w.fd_t1k.in);
    FdInFrame<XsKeyOf>(f, f.first_xs, w.fd_xs.in);
    FdInFrame<T1xKeyOf>(f, f.first_t1x, w.fd_t1x.in);
    FdCross<LeanKeyOf>(f, d1, &Frame::first_lean, w.fd_lean.d1);
    FdCross<LeanKeyOf>(f, d2, &Frame::first_lean, w.fd_lean.d2);
    FdCross<T1KeyOf>(f, d1, &Frame::first_t1k, w.fd_t1k.d1);
    FdCross<T1KeyOf>(f, d2, &Frame::first_t1k, w.fd_t1k.d2);
    FdCross<XsKeyOf>(f, d1, &Frame::first_xs, w.fd_xs.d1);
    FdCross<XsKeyOf>(f, d2, &Frame::first_xs, w.fd_xs.d2);
    FdCross<T1xKeyOf>(f, d1, &Frame::first_t1x, w.fd_t1x.d1);
    FdCross<T1xKeyOf>(f, d2, &Frame::first_t1x, w.fd_t1x.d2);
    FdTable<LeanKeyOf>(f, tb_lean, w.fd_lean.tb, w.tb_reset);
    FdTable<T1KeyOf>(f, tb_t1k, w.fd_t1k.tb, w.tb_reset);
    FdTable<XsKeyOf>(f, tb_xs, w.fd_xs.tb, w.tb_reset);
    FdTable<T1xKeyOf>(f, tb_t1x, w.fd_t1x.tb, w.tb_reset);
    // E4 v3: content keys (e4c) and the fixed-state diff (e4f).
    if (d1) { CompareBy(f, *d1, &Frame::by_kc, w.kc[0]); CompareBy(f, *d1, &Frame::by_kcr, w.kcr[0]); }
    if (d2) { CompareBy(f, *d2, &Frame::by_kc, w.kc[1]); CompareBy(f, *d2, &Frame::by_kcr, w.kcr[1]); }
    CPresence(f, d1, w.cpres[0], w.cpden[0]);
    CPresence(f, d2, w.cpres[1], w.cpden[1]);
    FdInFrame<KcKeyOf>(f, f.first_kc, w.fd_kc.in);
    FdInFrame<KcrKeyOf>(f, f.first_kcr, w.fd_kcr.in);
    FdInFrame<T1cKeyOf>(f, f.first_t1c, w.fd_t1c.in);
    FdCross<KcKeyOf>(f, d1, &Frame::first_kc, w.fd_kc.d1);
    FdCross<KcKeyOf>(f, d2, &Frame::first_kc, w.fd_kc.d2);
    FdCross<KcrKeyOf>(f, d1, &Frame::first_kcr, w.fd_kcr.d1);
    FdCross<KcrKeyOf>(f, d2, &Frame::first_kcr, w.fd_kcr.d2);
    FdCross<T1cKeyOf>(f, d1, &Frame::first_t1c, w.fd_t1c.d1);
    FdCross<T1cKeyOf>(f, d2, &Frame::first_t1c, w.fd_t1c.d2);
    FdTable<KcKeyOf>(f, tb_kc, w.fd_kc.tb, w.tb_reset);
    FdTable<KcrKeyOf>(f, tb_kcr, w.fd_kcr.tb, w.tb_reset);
    FdTable<T1cKeyOf>(f, tb_t1c, w.fd_t1c.tb, w.tb_reset);
    FxCompare(f, d1, 1, w);
    FxCompare(f, d2, 2, w);
    FxFrame(f, d1, w);
    have[cur] = true;
    cur = (cur + 1) % 3;
    frames[cur].Clear();
    have[cur] = false;
    for (uint32_t c = 0; c < kRunClassCount; ++c) {
      RunFrame& rf = runs[c][rcur[c]];
      if (rf.runs.empty()) continue;  // a frame without heads of the class keeps the class history as it is
      rf.Finish();
      const uint32_t i1 = (rcur[c] + 2) % 3, i2 = (rcur[c] + 1) % 3;
      CompareRuns(rf, rhave[c][i1] ? &runs[c][i1] : nullptr, rhave[c][i2] ? &runs[c][i2] : nullptr, RunClass(c), w);
      rhave[c][rcur[c]] = true;
      rcur[c] = (rcur[c] + 1) % 3;
      runs[c][rcur[c]].runs.clear();
      rhave[c][rcur[c]] = false;
    }
  }
  void AddRun(RunClass c, const RunRec& r) { runs[c][rcur[c]].runs.push_back(r); }
  // The last head added to class c was issued with these members.
  void IssueLast(RunClass c, uint64_t seq, uint32_t members, uint64_t cseq = 0) {
    auto& v = runs[c][rcur[c]].runs;
    if (v.empty()) return;
    v.back().issued = true; v.back().seq = seq; v.back().members = members; v.back().cseq = cseq;
  }
};

}  // namespace quest_e4
