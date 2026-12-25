// Track C C-0 step 3 slice R4 (as built): the C2-1 KEY BUILDERS as cores templated on the VIEW of a draw, built beside
// the untouched old functions:
//   K1 NdpR4SharedKey        = BuildSharedConstantKey (graphics_system.cpp; BindCommonDrawState's shared-constant key)
//   K2 NdpR4TargetUsage      = GetRenderingTargetUsage (the attachment usage of a draw / clear)
//   K3 NdpR4RequiredStreams  = QuestRequiredVertexStreams (the T5 (e) required-stream hint)
// and K1's two frame-wide hooks, so a native runs them exactly as its expansion does (no premise left):
//   K4 NdpR4CompositeKey     = NdR4CompositeKey (quest/deferred/nd_r4.inc; R4 0x20: mode 4 / comp_other / comp_miss)
//   K5 NdpR4SamplesT         = NdR4SamplesT (nd_r4.inc; K4's "samples T at a used stage")
//   K6 NdpR4PsHash           = NdR4PsHash (nd_r4.inc; K4's PS hash)
//   K7 NdpR4BloomOffKeyBit   = BloomOffKeyBit (quest/deferred/nd_bloom_off.inc; the bloom-off key bit)
// K4..K7 name renderer-namespace free functions / constants (NdR4IsLightPs, NdR4NpClassify, NdR4ForcedCompositeMode,
// kNdR4NpWatchPrefix, NdLog, fmt::format, NdBloomCovered, g_bloom_off_keys, kNdBloomKeyBit) as the old text does: the
// header is included inside the renderer's namespace after them (production) or after the host's (tests).
// Each region between `// [r4 core K]` and `// [r4 end K]` is the old function's text after quest/ndp/tests/
// r4_core_check.py's substitution list (C2: body-equal); the old functions stay byte-identical (C1).
//
// TWO VIEWS, ONE CORE:
//   CmdView<C>       the old path: a NativeCommand. Every accessor is the very expression the old function read off
//                    `command` (r4_core_check C3 derives each body from its substitution). Prep() is the command
//                    itself: its prepared-binding fields carry the R6 field names.
//   NdpView<Src, P>  a native (kDraw) item: the worker-made record (quest_ndp::NdpDraw) and its interns through `Src`
//                    (C-1's adapter over the lane interns; the host tests' model), and its RECORDER-TIME prepared
//                    bindings from the R6 side block (quest/ndp/ndp_r6.h NdpPrepBlock<P>, by the kDraw index).
// The renderer state the old functions read (cvars, the tone LUT, the R4 / bloom-off hooks, counters) comes through the
// environment NdpR4EnvT (quest/ndp/ndp_r4_env.inc), one text shared by the production glue and the host oracle.
//
// PART B: no core is called. quest/ndp/ndp_r4_cmd.inc instantiates every core over the production CmdView in an inline
// function nothing calls (the NDK compile checks it; no code is emitted). R9 swaps the old bodies for the cores at the
// post-C-0 PGO re-take.
//
// std-only. Included at global scope by the host tests and, with NDP_R3_IN_NAMESPACE, inside the renderer's
// namespace by quest/ndp/ndp_r4_cmd.inc (then it includes nothing).
#pragma once

#ifndef NDP_R3_IN_NAMESPACE
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "ndp_r6.h"
#include "ndp_types.h"
#include "ndp_view.h"
#endif

namespace quest_r4 {

// ---- the old path's view: a command. The accessors are pinned (r4_core_check C3: each body is the old expression
// over `command`, written over `c`). ----
template <class C>
struct CmdView {
  // [r4 view]
  static constexpr bool kCmdView = true;
  const C& c;
  const C& Prep() const { return c; }
  const auto& Fixed() const { return c.fixed_function_state; }
  auto VsBool() const { return c.shader_state->vertex_booleans; }
  auto PsBool() const { return c.shader_state->pixel_booleans; }
  const auto& Pipe() const { return c.pipeline_state; }
  auto UsedMask() const { return c.used_texture_mask; }
  const auto& Tex(uint32_t stage) const { return c.textures[stage]; }
  auto FetchLodBias(uint32_t stage) const { return c.texture_fetches[stage].lod_bias; }
  auto EnvHash() const { return c.environmental_data_hash; }
  auto EnvSeq() const { return c.environmental_data ? c.environmental_data->source_sequence : 0; }
  const auto& EnvPresent() const { return c.environmental_data; }
  auto TemporalComposite() const { return c.temporal_composite_mode; }
  auto SplitPostfx() const { return c.split_postfx_applied; }
  bool IsDraw() const {
    return c.type == CommandType::kDrawPrimitive || c.type == CommandType::kDrawPrimitiveUp ||
           c.type == CommandType::kDrawIndexedPrimitive;
  }
  bool IsClear() const { return c.type == CommandType::kClear; }
  auto HintWord() const { return c.quest_required_streams; }
  bool HintStale() const { return c.quest_hint_state != c.pipeline_state.get(); }
  // the recording cores B1..B6 (quest/ndp/ndp_r4_rec.inc)
  auto Addr() const { return &c; }
  const auto& ShaderState() const { return c.shader_state; }
  auto PipeGet() const { return c.pipeline_state.get(); }
  auto VsUploadHash() const { return c.vertex_constants_upload_hash; }
  auto PsUploadHash() const { return c.pixel_constants_upload_hash; }
  auto VsUploadBytes() const { return c.vertex_constants_upload_bytes; }
  auto PsUploadBytes() const { return c.pixel_constants_upload_bytes; }
  auto RingVsOff() const { return c.worker_vertex_constants_offset; }
  auto RingPsOff() const { return c.worker_pixel_constants_offset; }
  auto RingSerial() const { return c.worker_ring_serial; }
  auto Phase() const { return c.render_phase; }
  auto PhaseObject() const { return c.render_phase_object; }
  auto VsConstHash() const { return c.vertex_constants_hash; }
  auto PsConstHash() const { return c.pixel_constants_hash; }
  const auto& PhoneTrace() const { return c.phone_trace; }
  const auto& TvTrace() const { return c.tv_trace; }
  auto LightRole() const { return c.lighting.role; }
  const auto& Snapshot() const { return c.device_snapshot; }
  const auto& IndexBuffer() const { return c.index_buffer; }
  const auto& VertexBuffer(uint32_t stream) const { return c.vertex_buffers[stream]; }
  auto VertexBufferCount() const { return c.vertex_buffers.size(); }
  auto DrawArgs(auto& draw) const { return std::memcpy(&draw, c.bytes.data(), sizeof(draw)); }
  auto MemoSig() const { return c.pipeline_memo_signature; }
  auto PipeIdentity() const { return c.quest_pipeline_identity; }
  auto HintState() const { return c.quest_hint_state; }
  auto Type() const { return c.type; }
  const auto& DrawKey() const { return c.quest_draw_key; }
  const auto& TemporalInstance() const { return c.temporal_instance; }
  auto StreamHashesValid() const { return c.quest_stream_hashes_valid; }
  auto StreamDeclHash() const { return c.quest_stream_declaration_hash; }
  auto StreamShaderHash() const { return c.quest_stream_shader_hash; }
  auto EnvData() const { return c.environmental_data.get(); }
  // [r4 end view]
};

// ---- a native item's view. Src supplies the record's worker-made facts (C-1: the lane interns; the host tests: their
// model); the recorder-time facts (prepared bindings, the two temporal fields) come from the R6 side block, read ONCE
// when the view is made (one read per item: the block's must-zero counters count items). The fixed answers below are
// the premises of a C-1 native (a G / atlas DIP recorded from a lean record): no environmental data (lean: none) and a
// draw (never a clear: K2's clear branch is unreachable, its ClearFlags counts NoCommand(3)).
// The host oracle compares every answer against the expansion. ----
//   Src::Draw(k)                 the frame's NdpDraw of kDraw index k
//   Src::FixedOf(d)              the fixed intern's NativeFixedFunctionState
//   Src::PipeOf(d)               the material's pipeline state (VS / PS objects, the targets intern's render targets)
//   Src::UsedMaskOf(d)           the material's used_texture_mask (QuestLeanExpandRecord: e.used_texture_mask =
//                                material.used_texture_mask -- not the texset's stages, which may differ)
//   Src::TexOf(d, stage)         the texset's resource at a stage (null outside the texset)
//   Src::FetchLodBiasOf(d, st)   the texset's fetch words' LOD bias at a stage (0 outside the texset: the expansion
//                                is a fresh command, zero outside its texset's stages)
//   Src::HintOf(d) / HintStaleOf(d)  the material memo's T5 hint word / "no hint for this state"
//   Src::BoolStampOf(k)          the boolean-constants stamp the worker gave the native (worker-time, not R6)
//   Src::DeviceOf(d)             the lean record's device
//   Src::NoCommand(code)         a command-only path asked at a native, a MUST-ZERO: 0 = ps41' (R4: nd_r4_cmd_ set
//                                while a native is keyed -- a native is never that command), 3 = a clear's flags
template <class Src, class P>
struct NdpView {
  static constexpr bool kCmdView = false;
  const Src& s;
  const quest_r6::NdpPrepBlock<P>& block;
  uint32_t k;     // the kDraw index
  const P* slot;  // block.Read(k) at construction (nullptr: refused, counted by the block)
  NdpView(const Src& src, const quest_r6::NdpPrepBlock<P>& b, uint32_t kdraw)
      : s(src), block(b), k(kdraw), slot(b.Read(kdraw)) {}
  const ::quest_ndp::NdpDraw& d() const { return s.Draw(k); }
  const P& Prep() const {
    static const P kNone{};  // (a slot the block refused: its must-zero counter says why)
    return slot ? *slot : kNone;
  }
  const auto& Fixed() const { return s.FixedOf(d()); }
  uint32_t VsBool() const { return d().vs_bool; }
  uint32_t PsBool() const { return d().ps_bool; }
  auto Pipe() const { return s.PipeOf(d()); }
  uint32_t UsedMask() const { return s.UsedMaskOf(d()); }
  auto Tex(uint32_t stage) const { return s.TexOf(d(), stage); }
  int32_t FetchLodBias(uint32_t stage) const { return s.FetchLodBiasOf(d(), stage); }
  // The environment: a lean record carries none. All four answers say so from ONE place (EnvNone: the
  // environment pointer type, null) -- an EnvPresent from Src with EnvHash / EnvSeq pinned 0 would key a present
  // environment as hash 0 / sequence 0 (RSI would reuse a block across environments). C-1's environment intern
  // replaces EnvHash, EnvSeq, EnvPresent and EnvData together (Remaining).
  auto EnvNone() const { return static_cast<decltype(s.EnvOf(d()))>(nullptr); }
  uint64_t EnvHash() const { return 0; }
  uint64_t EnvSeq() const { return 0; }
  auto EnvPresent() const { return EnvNone(); }
  uint8_t TemporalComposite() const { return Prep().temporal_composite_mode; }
  bool SplitPostfx() const { return Prep().split_postfx_applied; }
  bool IsDraw() const { return true; }
  bool IsClear() const { return false; }
  uint32_t HintWord() const { return s.HintOf(d()); }
  bool HintStale() const { return s.HintStaleOf(d()); }
  auto BoolStamp() const { return s.BoolStampOf(k); }
  uint32_t RecordDevice() const { return s.DeviceOf(d()); }
  uint32_t NoCommand(uint32_t code) const { return s.NoCommand(code), 0u; }
  // ---- the recording cores B1..B6 (quest/ndp/ndp_r4_rec.inc). From the NdpDraw: the identity (an Id, never a
  // command address: every `hook == &command` is false at a native while the hooks hold commands, R1), the ring
  // constants (kFlagRing; else 0 = the frame-arena path), the DIP's arguments, the phase object. Through Src (C-1's
  // adapter): the constant versions, the buffers, the material memo's pipeline facts, the typed phase / traces / role.
  // Fixed: never a temporal instance (a lean record is no TemporalCommand). ----
  //   Src::ShaderStateOf(d)          the lean expansion's NativeShaderState (VS / PS constant versions, booleans)
  //   Src::UploadHashOf(d, ps) / UploadBytesOf(d, ps)   the worker's upload-prefix hash / bytes of the VS (0) / PS (1)
  //   Src::ConstHashOf(d, ps)        the bank's content hash (vertex_constants_hash / pixel_constants_hash)
  //   Src::PhaseOf(d)                d.phase as the renderer's RenderPhase
  //   Src::PhoneTraceOf / TvTraceOf / LightRoleOf(d)   none for a native (admission kAdmIso), typed
  //   Src::SnapshotOf(d)             the device snapshot the expansion carries
  //   Src::IndexBufferOf(d) / VertexBufferOf(d, stream) / VertexBufferCount()   the streams intern's resources
  //   Src::DipExtraOf(d, draw)       the DIP words the NdpDraw does not keep (device, caller, ...)
  //   Src::MemoSigOf / PipeIdentityOf / HintStateOf / TypeOf / DrawKeyOf(d)   the material memo's pipeline facts
  //   Src::StreamHashesValidOf / StreamDeclHashOf / StreamShaderHashOf(d)      the T5 stream-table facts
  //   Src::EnvOf(d)                  (its TYPE only: the environment pointer; no environment at a native)
  ::quest_ndp::NdpId Addr() const { return ::quest_ndp::NdpDrawId(k); }
  auto ShaderState() const { return s.ShaderStateOf(d()); }
  auto PipeGet() const { return s.PipeOf(d()); }
  uint64_t VsUploadHash() const { return s.UploadHashOf(d(), 0); }
  uint64_t PsUploadHash() const { return s.UploadHashOf(d(), 1); }
  uint32_t VsUploadBytes() const { return s.UploadBytesOf(d(), 0); }
  uint32_t PsUploadBytes() const { return s.UploadBytesOf(d(), 1); }
  uint32_t RingVsOff() const { return (d().flags & ::quest_ndp::kFlagRing) ? d().vs_off : 0u; }
  uint32_t RingPsOff() const { return (d().flags & ::quest_ndp::kFlagRing) ? d().ps_off : 0u; }
  uint32_t RingSerial() const { return (d().flags & ::quest_ndp::kFlagRing) ? d().ring_serial : 0u; }
  auto Phase() const { return s.PhaseOf(d()); }
  uint32_t PhaseObject() const { return d().phase_object; }
  uint64_t VsConstHash() const { return s.ConstHashOf(d(), 0); }
  uint64_t PsConstHash() const { return s.ConstHashOf(d(), 1); }
  auto PhoneTrace() const { return s.PhoneTraceOf(d()); }
  auto TvTrace() const { return s.TvTraceOf(d()); }
  auto LightRole() const { return s.LightRoleOf(d()); }
  const auto& Snapshot() const { return s.SnapshotOf(d()); }
  const auto& IndexBuffer() const { return s.IndexBufferOf(d()); }
  const auto& VertexBuffer(uint32_t stream) const { return s.VertexBufferOf(d(), stream); }
  auto VertexBufferCount() const { return s.VertexBufferCount(); }
  template <class Dip>
  void DrawArgs(Dip& draw) const {  // the DIP of the record (FillFromRecord's fields, back into the DIP words)
    draw = Dip{};
    draw.primitive_type = d().prim;
    draw.base_vertex = d().base_vertex;
    draw.start_index = d().start;
    draw.index_count = d().count;
    draw.primitive_restart_enabled = (d().flags & ::quest_ndp::kFlagRestart) ? 1u : 0u;
    draw.primitive_restart_index = d().restart_index;
    draw.origin_flags = d().origin_flags;
    s.DipExtraOf(d(), draw);
  }
  uint64_t MemoSig() const { return s.MemoSigOf(d()); }
  uint64_t PipeIdentity() const { return s.PipeIdentityOf(d()); }
  auto HintState() const { return s.HintStateOf(d()); }
  auto Type() const { return s.TypeOf(d()); }
  const auto& DrawKey() const { return s.DrawKeyOf(d()); }
  bool TemporalInstance() const { return false; }
  bool StreamHashesValid() const { return s.StreamHashesValidOf(d()); }
  uint64_t StreamDeclHash() const { return s.StreamDeclHashOf(d()); }
  uint64_t StreamShaderHash() const { return s.StreamShaderHashOf(d()); }
  auto EnvData() const { return EnvNone(); }
};

// ---- the hook of a call that hands the COMMAND to an old helper (quest/ndp/ndp_r4_rec.inc). For a CmdView the
// very old call over the command (the hook's lambda keeps it verbatim); at a native the callee's default answer and,
// whenever `gate` holds, a counted NoCommand(code): a MUST-ZERO (C-1 refuses natives on frames that turn a hook on, or
// gives the hook its item overload: Remaining). Pinned (r4_core_check C3). The gate is a CALLABLE, called only at a
// native -- for a CmdView no gate expression runs (EmissionTraceActive's stat, a REXCVAR_GET call), so core<CmdView> is
// the very old function; NdpR4CmdOr: the callee's default is not R{} (C1a's NdGeomDrawPipeline returns
// its base pipeline, N5CapturePipeline the pipeline of the lookup without the capture); one code per site (C6). ----
enum NdpR4Nc : uint32_t {
  kNcPs41 = 0, kNcClear = 3,  // (ps41' keyed at a native, a clear's flags)
  // B1 BindCommonDrawState
  kNcLeanStats = 16, kNcShHeld, kNcVsCensus, kNcEmission, kNcR8Memo, kNcK1Stats, kNcFire, kNcTv, kNcE4Consts,
  kNcLightCapture, kNcTemporal, kNcBulb,
  // B2 RecordIndexedPrimitive
  kNcDebugDrop, kNcE4Begin, kNcAfLean, kNcP5, kNcCull, kNcGc, kNcHove, kNcGpuProfile, kNcAfBlock, kNcAfReplay,
  kNcModernReplay, kNcS1Single, kNcModernS1, kNcAfLive, kNcModernLive, kNcR7, kNcModern,
  // B3 GetOrCreateDrawPipeline
  kNcN1F2, kNcN5L, kNcN5Seft, kNcLa, kNcPs41Pipe, kNcFog, kNcD5Has, kNcD5Pipe, kNcM28Light, kNcAfMemberPipe, kNcNfg,
  kNcN3, kNcGeom,
  // B2 RecordIndexedPrimitive, the split census' note (OccSplitDraw)
  kNcOccSplit,
  kNcCount
};
static_assert(kNcCount <= 64, "the host oracle counts NoCommand by code in 64 buckets");
// [r4 cmd]
template <class R, class V, class G, class F>
R NdpR4Cmd(const V& v, uint32_t code, G&& gate, F&& f) {
  if constexpr (V::kCmdView) {
    (void)code;
    (void)gate;
    return f(v.c);
  } else {
    (void)f;
    if (gate()) v.NoCommand(code);
    if constexpr (!std::is_void_v<R>) return R{};
  }
}
template <class R, class V, class G, class F, class D>
R NdpR4CmdOr(const V& v, uint32_t code, G&& gate, F&& f, D&& dflt) {
  if constexpr (V::kCmdView) {
    (void)code;
    (void)gate;
    (void)dflt;
    return f(v.c);
  } else {
    (void)f;
    if (gate()) v.NoCommand(code);
    return dflt();
  }
}
// [r4 end cmd]

// [r4 core K1]
template <class View, class Env, class Target, class Samples, class Key>
bool NdpR4SharedKey(const View& v, Env& env, const Target& target, uint32_t width, uint32_t height,
                    uint32_t logical_width, uint32_t logical_height, Samples samples, uint32_t compact_mode,
                    bool observe, Key& shared_key, bool& compact_key) {
  const auto& fixed = v.Fixed();
  const uint32_t vertex_booleans = v.VsBool();
  const uint32_t pixel_booleans = v.PsBool();
  // gta4_quest_compact_shared_key: the compact key is this key with zero index
  // arrays plus the draw's quest_binding_id (equal ids carry equal arrays). The
  // arrays are filled only for the full path.
  compact_key = !observe && compact_mode &&
      env.IndexedBackend() &&
      v.Prep().quest_binding_id > env.BindingIdFloor();
  if (compact_mode && !observe) env.CompactCount(compact_key ? 0 : 1);  // flushed per walk
  if (!compact_key) {
    shared_key.texture_descriptor_indices = v.Prep().texture_descriptor_indices;
    shared_key.sampler_descriptor_indices = v.Prep().sampler_descriptor_indices;
  }
  shared_key.boolean_version =
      env.BoolVersion(v);
  shared_key.image_descriptor_epoch = v.Prep().image_descriptor_epoch;
  shared_key.sampler_descriptor_epoch = v.Prep().sampler_descriptor_epoch;
  // Only stages a shader of this draw samples: the others' biases are never
  // read (they stay zero in the key), and walking all 26 touched every
  // texture slot and fetch constant of the draw.
  const auto* vertex_shader = v.Pipe() ? v.Pipe()->vertex_shader_resource : nullptr;
  const auto* pixel_shader = v.Pipe() ? v.Pipe()->pixel_shader_resource : nullptr;
  const uint32_t vertex_textures = vertex_shader
      ? vertex_shader->used_texture_mask | vertex_shader->override_used_texture_mask : 0;
  const uint32_t pixel_textures = pixel_shader
      ? pixel_shader->used_texture_mask | pixel_shader->override_used_texture_mask : 0;
  uint32_t bias_stages = v.UsedMask() | vertex_textures | pixel_textures;
  if (!env.SampledStageBiases()) bias_stages = (1u << Env::kStages) - 1;
  // With the compact key, the loop's per-call constants are read once
  // (ReconstructionMipBias is 0 for non-materials); =1 still uses the per-stage
  // expression and counts differing bits.
  const float quest_max_lod_bias = compact_mode ? env.MaxLodBias() : 0.0f;
  const float quest_lod_bias = compact_mode ? env.QuestLodBias() : 0.0f;
  const float quest_material_bias =
      compact_mode ? env.MipBias(true) : 0.0f;
  uint64_t quest_bias_mismatches = 0;
  for (uint32_t mask = bias_stages; mask; mask &= mask - 1) {
    const uint32_t stage = uint32_t(std::countr_zero(mask));
    if (stage >= Env::kStages) break;
    const auto& texture = v.Tex(stage);
    const bool material = target.temporal_jitter && texture && texture->mip_levels.size() > 1 &&
        texture->info.dimension == Env::k2DOrStacked && !texture->gpu_produced &&
        !texture->virtual_lifetime && !texture->vector_font_replacement &&
        (v.UsedMask() & (1u << stage)) && !(vertex_textures & (1u << stage));
    const float bias = compact_mode == 2
        ? env.SamplerLodBias(v.FetchLodBias(stage), quest_max_lod_bias) +
              (material ? quest_material_bias : 0.0f) + quest_lod_bias
        : env.SamplerLodBias(v.FetchLodBias(stage),
              env.MaxLodBias()) +
              env.MipBias(material) +
              env.QuestLodBias();
    if (compact_mode == 1) {
      const float hoisted = env.SamplerLodBias(v.FetchLodBias(stage),
                                               quest_max_lod_bias) +
                            (material ? quest_material_bias : 0.0f) + quest_lod_bias;
      if (std::bit_cast<uint32_t>(hoisted) != std::bit_cast<uint32_t>(bias)) ++quest_bias_mismatches;
    }
    // Bias is applied in translated SampleBias instructions, so its effective
    // value belongs to this shared-constant key, not the zero-bias VkSampler.
    shared_key.sampler_lod_bias_bits[stage] = std::bit_cast<uint32_t>(std::clamp(bias,
        -env.MaxLodBias(), env.MaxLodBias()));
  }
  if (quest_bias_mismatches && !observe)
    env.BiasMismatches(quest_bias_mismatches);
  shared_key.cached_descriptor_epoch = v.Prep().cached_descriptor_epoch;
  if (!observe && env.ModernEnabled() && !env.ToneLutBuffer()) {
    if (!env.ToneLutCreate()) return false;
  }
  if (env.CloudReady() && !target.is_reflection && v.Pipe() &&
      v.Pipe()->pixel_shader_resource &&
      env.FusionSky(v.Pipe()->pixel_shader_resource->hash)) {
    shared_key.cloud_mask_address = env.CloudAddress();
    shared_key.cloud_mask_width = env.CloudWidth();
    shared_key.cloud_mask_height = env.CloudHeight();
  }
  shared_key.tone_lut_address = env.ToneLutAddress();
  shared_key.modern_effects_enabled = env.ModernEnabled();
  shared_key.viewport_bits = fixed.viewport_bits;
  shared_key.water_reflection = target.is_reflection && env.WaterFamily(target);
  shared_key.environmental_data_hash = v.EnvHash();
  shared_key.environmental_sequence =
      v.EnvSeq();
  shared_key.device = env.Device(v);
  shared_key.descriptor_copy = v.Prep().descriptor_copy;
  shared_key.descriptor_page = v.Prep().descriptor_page;
  shared_key.width = width;
  shared_key.height = height;
  shared_key.logical_width = logical_width;
  shared_key.logical_height = logical_height;
  shared_key.sample_count = uint32_t(samples);
  shared_key.alpha_reference_bits =
      std::bit_cast<uint32_t>(v.Fixed().alpha_reference);
  shared_key.alpha_to_mask = v.Fixed().alpha_to_mask;
  // F6 mode 1 is an authored scene-linear HDR intermediate. Applying the
  // final guest UNORM target's clamp here would destroy highlight information
  // before temporal reconstruction and the unchanged tone-map tail.
  shared_key.color_output_mask = v.TemporalComposite() == 1 ? 0 : target.color_attachment_mask;
  for (uint32_t i = 0; i < Env::kColorOutputs; ++i) {
    // +28 is the packed color-output word, not just an EDRAM address.
    // Use this draw's immutable binding, not the image owner's later descriptor.
    if ((shared_key.color_output_mask & (1u << i)) != 0)
      shared_key.color_output_info[i] = v.Pipe()->render_targets[i].address;
  }
  // quest/deferred/nd_r4.inc: ps41' in P11 keeps P5's colour outputs.
  if (env.R4Cmd(v)) [[unlikely]] env.R4SharedKey(v, shared_key);
  shared_key.clip_plane_bits = v.Fixed().clip_plane_bits;
  shared_key.clip_plane_enable_mask =
      v.Fixed().user_clip_plane_enable_mask;
  shared_key.vertex_booleans = vertex_booleans;
  shared_key.pixel_booleans = pixel_booleans;
  shared_key.descriptor_backend = env.BackendCode();
  shared_key.environment_present = v.EnvPresent() ? 1 : 0;
  shared_key.split_postfx_applied = v.TemporalComposite() ? v.TemporalComposite() : v.SplitPostfx();
  // Mode 3 = the stock F6 composite without its edge blur.
  if (!v.TemporalComposite() && v.Pipe() &&
      v.Pipe()->pixel_shader_resource &&
      env.EdgeBlurComposite(v.Pipe()->pixel_shader_resource->hash) &&
      env.CompositeFilter() < 2)
  {
    // Mode 4 = no stipple filter either (centre pixel only).
    shared_key.split_postfx_applied = env.CompositeFilter() == 0 ? 4 : 3;
    env.F6Mode3(observe);
  }
  // R4 0x20 (quest/deferred/nd_r4.inc): ps41 not recorded - the composites reading that frame's 812
  // (after it, and in the next frame's prefix) get mode 4 (their .w, ps41's output, unread).
  if (env.R4Comp4()) [[unlikely]] env.R4CompositeKey(v, shared_key, observe);
  // Bloom off (quest/deferred/nd_bloom_off.inc): +8 = the composite's bloom term is zero.
  if (env.BloomOff()) [[unlikely]] shared_key.split_postfx_applied |= env.BloomOffKeyBit(v, observe);
  return true;
}
// [r4 end K1]

// [r4 core K2]
template <class View, class Env>
typename Env::Usage NdpR4TargetUsage(const View& v, const Env& env) {
  const bool draw_command = v.IsDraw();
  if (draw_command) {
    uint32_t packed_format_component_masks = 0;
    for (uint32_t index = 0; index < Env::kRts; ++index) {
      const auto format =
          env.SurfaceFormat(v.Pipe()->render_targets[index].format, false);
      // Unsupported active formats must reach image validation. Inactive
      // formats need no allocation, query, or extent/sample compatibility.
      const uint32_t components =
          format == Env::kFormatUndefined ? 0xFu : env.ColorFormatComponentMask(format);
      packed_format_component_masks |=
          components << (index * 4u);
    }
    const auto* pixel_shader =
        v.Pipe() ? v.Pipe()->pixel_shader_resource : nullptr;
    return env.DrawAttachmentUsage(
        v.Fixed().color_write_mask,
        pixel_shader ? pixel_shader->color_output_mask : 0, packed_format_component_masks,
        v.Fixed().depth_enable != 0,
        v.Fixed().stencil_enable != 0);
  }

  if (v.IsClear()) {
    return env.ClearAttachmentUsage(env.ClearFlags(v));
  }
  return {};
}
// [r4 end K2]

// [r4 core K3]
template <class View, class Env, class Streams>
bool NdpR4RequiredStreams(const View& v, Env& env, Streams& required_streams) {
  const uint32_t mode = env.HintsMode();
  const uint32_t hint = v.HintWord();
  if (!mode || !v.Pipe()) {
    return v.Pipe() &&
           env.FullRequiredStreams(*v.Pipe(), required_streams);
  }
  if (!(hint & 0x80000000u) || v.HintStale()) {
    env.T5HintMissing();
    return env.FullRequiredStreams(*v.Pipe(), required_streams);
  }
  const bool hinted_ok = !(hint & 0x40000000u);
  if (mode == 1) {
    std::array<bool, Env::kStreams> hinted{};
    for (uint32_t stream = 0; stream < Env::kStreams; ++stream)
      hinted[stream] = hinted_ok && (hint & (1u << stream)) != 0;
    const bool ok = env.FullRequiredStreams(*v.Pipe(), required_streams);
    if (ok != hinted_ok || (ok && hinted != required_streams))
      env.T5HintMismatch();
    return ok;
  }
  env.T5HintUse();
  for (uint32_t stream = 0; stream < Env::kStreams; ++stream)
    required_streams[stream] = hinted_ok && (hint & (1u << stream)) != 0;
  return hinted_ok;
}
// [r4 end K3]

// [r4 core K5]
template <class View, class Env>
bool NdpR4SamplesT(const View& v, const Env& env) {
  const uint64_t t = env.R4State() && env.R4State()->npw.Active() ? env.R4State()->npw.t : 0;
  if (!t) return false;
  const uint32_t stages = uint32_t(std::min<size_t>(Env::kStages, 32));
  for (uint32_t stage = 0; stage < stages; ++stage)
    if ((v.UsedMask() >> stage & 1u) && v.Tex(stage) &&
        v.Tex(stage)->generation == t)
      return true;
  return false;
}
// [r4 end K5]

// [r4 core K6]
template <class View>
uint64_t NdpR4PsHash(const View& v) {
  return v.Pipe() && v.Pipe()->pixel_shader_resource
             ? v.Pipe()->pixel_shader_resource->hash
             : 0;
}
// [r4 end K6]

// [r4 core K4]
template <class View, class Env, class Key>
void NdpR4CompositeKey(const View& v, const Env& env, Key& shared_key, bool observe) {
  if (!env.R4State()) return;
  auto& s = *env.R4State();
  const uint64_t ps = NdpR4PsHash(v);
  if (NdR4IsLightPs(ps)) return;  // (RT2' .rgb only)
#ifdef CX12_R4_EXPERIMENT
  if(ps==cx12::kPs && cx12::Observed(s,ps,v.Pipe(),v.UsedMask(),uint32_t(Env::kStages),
      [&](uint32_t j)->decltype(auto){return v.Tex(j);},observe))return;
#endif
  const bool prefix = s.npw.phase == kNdR4NpWatchPrefix;
  const bool m19 = !v.TemporalComposite() && env.EdgeBlurComposite(ps) &&
                   env.CompositeFilter() < 2;
  const uint32_t verdict = NdR4NpClassify(s.npw, ps, NdpR4SamplesT(v, env), m19);
  if (verdict == kNdR4NpDrawNone) return;
  if (verdict == kNdR4NpDrawOther) {
    if (!observe) ++s.np_comp_other;
    return;
  }
  if (verdict == kNdR4NpDrawForce) {
    shared_key.split_postfx_applied = uint8_t(NdR4ForcedCompositeMode(m19, ps));
    if (!observe) ++s.np_comp4;
    return;
  }
  if (observe) return;
  ++s.np_comp_miss;
  if (prefix) ++s.np_prefix_miss;
  if (s.np_comp_miss <= 4)
    NdLog(fmt::format("nd-r4: 0x20 {} f={}: a draw reads 812 without mode 4 ps={:016X} temporal={} m19={}",
                      prefix ? "prefix (the previous frame's 812)" : "frame", s.frame, ps,
                      uint32_t(v.TemporalComposite()), m19 ? 1 : 0));
  if (s.np_first.empty())
    s.np_first = fmt::format("comp_miss{} f{} ps={:016X}", prefix ? " prefix" : "", s.frame, ps);
}
// [r4 end K4]

// [r4 core K7]
template <class View, class Env>
inline uint8_t NdpR4BloomOffKeyBit(const View& v, const Env& env, bool observe) {
  if (v.TemporalComposite() || !v.Pipe() || !v.Pipe()->pixel_shader_resource ||
      !NdBloomCovered(v.Pipe()->pixel_shader_resource->hash) ||
      env.CompositeFilter() >= 2)
    return 0;
  if (!observe) g_bloom_off_keys.fetch_add(1, std::memory_order_relaxed);
  return kNdBloomKeyBit;
}
// [r4 end K7]

}  // namespace quest_r4
