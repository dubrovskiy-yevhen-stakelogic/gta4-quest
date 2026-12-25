// CanonicalDrawDigest, the per-draw digest of the plan's oracle O1:
//   CanonicalDrawDigest(ExpandLeanDraw(lean)) ==
//   CanonicalDrawDigest(old command after the worker's switch, before retain_assembled).
//
// Included by graphics_system.cpp inside namespace rex::graphics::gta4_native,
// after the class definition (the digest is a static member: it reads the
// private nested types). Pointers never enter it: resources enter by guest
// handle + generation (+ content hash for buffers), shaders and declarations by
// content hash, constants by content. Only explicit fields are serialized, so
// no struct padding is ever hashed.
//
// P2: the digest is a function of CanonicalDrawInputs, the explicit values it
// serializes. The old command fills them (FillCanonicalDrawInputs, below);
// the P2 lean expansion (quest/lean/lean_builder.inc, ExpandLeanDraw) fills
// the same struct from a LeanDraw and its interned objects, so both sides go
// through ONE serialization, and O1 can name the differing field. Constants
// are compared by content in host order (the old side's canonical banks are
// guest-endian and are swapped while hashing; the lean shadow is host-endian).
// The worker's per-draw constant upload hash/bytes (SnapshotDrawConstants)
// are left out: they are a cache of the constant bytes the constants part
// already compares, and whether they are set depends on the worker's version
// history (eager / lazy content hash), not on the draw.
//
// The parts are kept apart so a mismatch can be reported per group (O1 logs
// which part differs); CanonicalDrawDigest() folds them.
//
// Out of O1's scope (P4 must add its own check, e.g. an O1b over "same as the
// previous draw" relations, or key the recorder memos on lean ids): the
// pointer identities the recorder keys on -- pipeline_state / shader_state
// snapshot sharing (merge scans compare the pointers), quest_pipeline_identity
// (a hash of the VS/PS/declaration pointers), prepared-binding reuse and the
// declaration object's identity. The lean expansion uses the mirror's own
// NativeVertexDeclaration object, so O1 == 0 says nothing about them.

namespace {

// Appends explicit fields to a stack buffer that is hashed in 4 KiB chunks
// (a draw needs ~2.7 KiB at most: 26 stages and 17 streams).
class QuestDigestWriter {
 public:
  explicit QuestDigestWriter(uint64_t seed) : hash_(seed) {}
  template <typename T>
  void Add(const T& value) {
    static_assert(std::is_trivially_copyable_v<T>);
    if (used_ + sizeof(T) > buffer_.size()) Flush();
    std::memcpy(buffer_.data() + used_, &value, sizeof(T));
    used_ += sizeof(T);
  }
  void AddBytes(const void* data, size_t size) {
    Add(uint64_t(size));
    Add(uint64_t(size ? XXH3_64bits(data, size) : 0));
  }
  uint64_t Finish() {
    Flush();
    return hash_ ? hash_ : 1;
  }

 private:
  void Flush() {
    hash_ = XXH3_64bits_withSeed(buffer_.data(), used_, hash_);
    used_ = 0;
  }
  std::array<uint8_t, 4096> buffer_;
  size_t used_ = 0;
  uint64_t hash_;
};

}  // namespace

// The digest serializes these structs field by field. A field added to one of
// them changes its size and stops the build here until the digest covers it
// (or the field is deliberately left out: dirty_state is a capture marker,
// dirty_components enters instead; light_trace_* enter via the command).
static_assert(sizeof(LightingContext) == 72,
              "LightingContext changed: update the lighting part of CanonicalDrawDigest");
static_assert(sizeof(DrawIndexedPrimitiveCommand) == 184,
              "DrawIndexedPrimitiveCommand changed: update the args part of CanonicalDrawDigest");
static_assert(sizeof(DrawPrimitiveCommand) == 168,
              "DrawPrimitiveCommand changed: update the args part of CanonicalDrawDigest");
static_assert(sizeof(DrawPrimitiveUpCommand) == 160,
              "DrawPrimitiveUpCommand changed: update the args part of CanonicalDrawDigest");
static_assert(sizeof(ClearCommand) == 104,
              "ClearCommand changed: update the args part of CanonicalDrawDigest");
// (NativePipelineState::VertexStream is private: asserted in the member below.)

uint64_t Gta4NativeGraphicsSystem::CanonicalDrawDigestParts::Fold() const {
  const std::array<uint64_t, 9> parts{args,     fixed,   phase,     targets, textures,
                                      streams,  constants, lighting, hints};
  const uint64_t hash = XXH3_64bits(parts.data(), sizeof(parts));
  return hash ? hash : 1;
}

// The draw arguments of a DrawIndexedPrimitive / DrawPrimitive in the order the
// args part serializes them (shared by the old command and the lean record).
uint32_t Gta4NativeGraphicsSystem::CanonicalDrawArgs(
    CommandType type, const uint8_t* bytes, size_t size,
    std::array<uint64_t, CanonicalDrawInputs::kMaxArgs>& args) {
  uint32_t count = 0;
  const auto add = [&args, &count](uint64_t value) {
    if (count < args.size()) args[count++] = value;
  };
  switch (type) {
    case CommandType::kDrawIndexedPrimitive:
      if (size >= sizeof(DrawIndexedPrimitiveCommand)) {
        DrawIndexedPrimitiveCommand draw;
        std::memcpy(&draw, bytes, sizeof(draw));
        add(draw.device);
        add(draw.primitive_type);
        add(uint32_t(draw.base_vertex));
        add(draw.start_index);
        add(draw.index_count);
        add(draw.primitive_restart_enabled);
        add(draw.primitive_restart_index);
        add(draw.caller);
        add(draw.origin_flags);
        add(draw.command_list);
        add(draw.draw_id);
      }
      break;
    case CommandType::kDrawPrimitive:
      if (size >= sizeof(DrawPrimitiveCommand)) {
        DrawPrimitiveCommand draw;
        std::memcpy(&draw, bytes, sizeof(draw));
        add(draw.device);
        add(draw.flags);
        add(draw.primitive_type);
        add(draw.start_vertex);
        add(draw.vertex_count);
        add(draw.instance_flags);
        add(draw.depth_bias_bits);
      }
      break;
    default:
      break;
  }
  return count;
}

void Gta4NativeGraphicsSystem::FillCanonicalDrawInputs(const NativeCommand& command, bool kept,
                                                       CanonicalDrawInputs& in) {
  static_assert(sizeof(NativePipelineState::VertexStream) == 4 * sizeof(uint32_t),
                "VertexStream changed: update the streams part of CanonicalDrawDigest");
  const NativePipelineState* state = command.pipeline_state.get();
  const NativeShader* vertex_shader = state ? state->vertex_shader_resource : nullptr;
  const NativeShader* pixel_shader = state ? state->pixel_shader_resource : nullptr;

  // Args.
  in.type = uint32_t(command.type);
  in.kept = kept ? 1 : 0;
  in.arg_count = CanonicalDrawArgs(command.type, command.bytes.data(), command.bytes.size(), in.args);
  in.args_extra = 0;
  switch (command.type) {
    case CommandType::kDrawIndexedPrimitive:
    case CommandType::kDrawPrimitive:
      break;
    case CommandType::kDrawPrimitiveUp:
      if (command.bytes.size() >= sizeof(DrawPrimitiveUpCommand)) {
        DrawPrimitiveUpCommand draw;
        std::memcpy(&draw, command.bytes.data(), sizeof(draw));
        const std::array<uint32_t, 6> words{draw.device,      draw.primitive_type,
                                            draw.vertex_count, draw.stride,
                                            draw.vertex_data, draw.vertex_data_size};
        const std::array<uint64_t, 2> hashes{
            XXH3_64bits(words.data(), sizeof(words)),
            command.payload.empty() ? uint64_t(0)
                                    : XXH3_64bits(command.payload.data(), command.payload.size())};
        in.args_extra = XXH3_64bits(hashes.data(), sizeof(hashes));
      }
      break;
    case CommandType::kClear:
      if (command.bytes.size() >= sizeof(ClearCommand)) {
        ClearCommand clear;
        std::memcpy(&clear, command.bytes.data(), sizeof(clear));
        const std::array<uint32_t, 13> words{
            clear.device,           clear.flags,
            uint32_t(clear.left),   uint32_t(clear.top),
            uint32_t(clear.right),  uint32_t(clear.bottom),
            clear.color_bits[0],    clear.color_bits[1],
            clear.color_bits[2],    clear.color_bits[3],
            uint32_t(clear.depth_bits), uint32_t(clear.depth_bits >> 32),
            clear.stencil};
        in.args_extra = XXH3_64bits(words.data(), sizeof(words));
      }
      break;
    default:
      // Not a draw: the title bytes as captured (no dirty words to exclude).
      in.args_extra = command.bytes.empty()
                          ? 0
                          : XXH3_64bits(command.bytes.data(), command.bytes.size());
      break;
  }

  // Fixed state after the worker's depth-clamp edit, both hashes, memo signature.
  in.fixed_state_hash = HashNativeFixedFunctionState(command.fixed_function_state);
  in.captured_fixed_hash = command.captured_fixed_function_state_hash;
  in.recorded_fixed_hash = command.recorded_fixed_function_state_hash;
  in.memo_signature = command.pipeline_memo_signature;

  // Phase and the remaining per-draw inputs.
  in.render_phase = uint32_t(command.render_phase);
  in.render_phase_object = command.render_phase_object;
  in.dirty_components = uint64_t(command.dirty_components);
  in.has_water = pixel_shader && pixel_shader->water_surface ? 1 : 0;
  in.temporal_composite_mode = command.temporal_composite_mode;
  in.temporal_instance = command.temporal_instance != nullptr ? 1 : 0;
  in.light_trace_id = command.light_trace_id;
  in.light_trace_technique = command.light_trace_technique;
  in.light_trace_mode = command.light_trace_mode;
  in.half_scene_handle = command.postfx_half_scene ? command.postfx_half_scene->handle : 0u;
  in.half_scene_generation =
      command.postfx_half_scene ? command.postfx_half_scene->generation : uint64_t(0);
  in.environmental_hash = command.environmental_data_hash;
  in.environmental = command.environmental_data != nullptr ? 1 : 0;

  // 4 RT + DS as captured at the draw.
  for (uint32_t target = 0; target < kRenderTargetCount; ++target)
    in.targets[target] = command.snapshot_render_targets[target];
  in.targets[kRenderTargetCount] = command.snapshot_depth_stencil;
  // ... and as the draw's pipeline_state carries them (the worker's resolve-swap
  // planning, reflection checks and the recorder read these), with the
  // Set*-stream DS trace words.
  for (uint32_t target = 0; target < kRenderTargetCount; ++target)
    in.state_targets[target] = state ? state->render_targets[target] : SurfaceDescriptor{};
  in.state_targets[kRenderTargetCount] = state ? state->depth_stencil : SurfaceDescriptor{};
  in.depth_stencil_trace_wrapper = state ? state->depth_stencil_trace_wrapper : 0u;
  in.depth_stencil_trace_caller = state ? state->depth_stencil_trace_caller : 0u;

  // Masks; per used stage.
  in.used_texture_mask = command.used_texture_mask;
  in.vertex_texture_mask = vertex_shader ? vertex_shader->used_texture_mask : 0u;
  in.stage_count = 0;
  for (uint32_t mask = command.used_texture_mask; mask; mask &= mask - 1) {
    const uint32_t stage = uint32_t(std::countr_zero(mask));
    if (stage >= command.textures.size()) break;
    const NativeTextureResource* texture = command.textures[stage].get();
    const xenos::xe_gpu_texture_fetch_t& fetch = command.texture_fetches[stage];
    CanonicalDrawInputs::Stage& out = in.stages[in.stage_count++];
    out.stage = stage;
    out.state_handle = state ? state->textures[stage] : 0u;
    out.handle = texture ? texture->handle : 0u;
    out.generation = texture ? texture->generation : uint64_t(0);
    out.packed_generation = texture && texture->packed_depth_source
                                ? texture->packed_depth_source->generation
                                : uint64_t(0);
    out.fetch_key = NativeTextureImageFetchKey(fetch);
    out.fetch = {fetch.dword_0, fetch.dword_1, fetch.dword_2,
                 fetch.dword_3, fetch.dword_4, fetch.dword_5};
  }

  // All 17 streams, bound or not (the pipeline reads every stride), and the IB.
  for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
    const NativeBufferResource* buffer = command.vertex_buffers[stream].get();
    CanonicalDrawInputs::Stream& out = in.streams[stream];
    out.state_handle = state ? state->vertex_streams[stream].buffer : 0u;
    out.offset = state ? state->vertex_streams[stream].offset : 0u;
    out.stride = state ? state->vertex_streams[stream].stride : 0u;
    out.stride_words = state ? state->vertex_streams[stream].stride_words : 0u;
    out.handle = buffer ? buffer->handle : 0u;
    out.generation = buffer ? buffer->generation : uint64_t(0);
    out.content_hash = buffer ? buffer->content_hash : uint64_t(0);
  }
  const NativeBufferResource* index = command.index_buffer.get();
  in.index_state_handle = state ? state->index_buffer : 0u;
  in.index_handle = index ? index->handle : 0u;
  in.index_generation = index ? index->generation : uint64_t(0);
  in.index_content_hash = index ? index->content_hash : uint64_t(0);

  // Booleans; VS/PS canonical bank bytes [0, upload prefix) (guest-endian here).
  const NativeShaderState* shader_state = command.shader_state.get();
  in.has_shader_state = shader_state != nullptr ? 1 : 0;
  in.vertex_booleans = shader_state ? shader_state->vertex_booleans : 0u;
  in.pixel_booleans = shader_state ? shader_state->pixel_booleans : 0u;
  const auto bank = [](CanonicalDrawInputs::Bank& out,
                       const std::shared_ptr<const ConstantStateVersion>* version,
                       const NativeShader* shader, size_t bank_size) {
    out = {};
    if (!version) return;
    out.prefix = NativeConstantUploadPrefix(shader, bank_size);
    const std::vector<uint8_t>* materialized =
        *version && (*version)->materialized ? (*version)->materialized.get() : nullptr;
    const bool available =
        materialized && materialized->size() >= out.prefix &&
        (!(*version)->materialized_bytes || (*version)->materialized_bytes >= out.prefix);
    out.available = available ? 1 : 0;
    out.bytes = available ? materialized->data() : nullptr;
    out.guest_endian = true;
  };
  bank(in.vertex_bank, shader_state ? &shader_state->vertex_constants : nullptr, vertex_shader,
       kVertexConstantsSize);
  bank(in.pixel_bank, shader_state ? &shader_state->pixel_constants : nullptr, pixel_shader,
       kPixelConstantsSize);

  in.lighting = command.lighting;

  // Hints: identities (content hashes), never the pointers they were derived from.
  const NativeVertexDeclaration* declaration =
      state ? state->vertex_declaration_resource.get() : nullptr;
  in.vertex_shader = state ? state->vertex_shader : 0u;
  in.pixel_shader = state ? state->pixel_shader : 0u;
  in.declaration = state ? state->vertex_declaration : 0u;
  in.vertex_shader_hash = vertex_shader ? vertex_shader->hash : uint64_t(0);
  in.vertex_input_hash = vertex_shader ? vertex_shader->input_signature_hash : uint64_t(0);
  in.pixel_shader_hash = pixel_shader ? pixel_shader->hash : uint64_t(0);
  in.declaration_hash = declaration ? declaration->content_hash : uint64_t(0);
  in.declaration_maximum_stream = declaration ? declaration->maximum_stream : 0u;
  in.required_streams = command.quest_required_streams;
  in.stream_hashes_valid = command.quest_stream_hashes_valid ? 1 : 0;
  in.stream_declaration_hash = command.quest_stream_declaration_hash;
  in.stream_shader_hash = command.quest_stream_shader_hash;
}

Gta4NativeGraphicsSystem::CanonicalDrawDigestParts
Gta4NativeGraphicsSystem::CanonicalDrawDigestOfInputs(const CanonicalDrawInputs& in) {
  CanonicalDrawDigestParts parts;
  {  // Type, draw arguments, restart, draw_id/caller, keep/drop.
    QuestDigestWriter w(0x4C45414E41524753ull);  // "LEANARGS"
    w.Add(in.type);
    w.Add(in.kept);
    w.Add(in.arg_count);
    for (uint32_t index = 0; index < in.arg_count && index < in.args.size(); ++index)
      w.Add(in.args[index]);
    w.Add(in.args_extra);
    parts.args = w.Finish();
  }
  {  // Fixed state after the worker's depth-clamp edit, both hashes, memo signature.
    QuestDigestWriter w(0x4C45414E46495844ull);  // "LEANFIXD"
    w.Add(in.fixed_state_hash);
    w.Add(in.captured_fixed_hash);
    w.Add(in.recorded_fixed_hash);
    w.Add(in.memo_signature);
    parts.fixed = w.Finish();
  }
  {  // Render phase, dirty components, has_water, the remaining per-draw inputs.
    QuestDigestWriter w(0x4C45414E50484153ull);  // "LEANPHAS"
    w.Add(in.render_phase);
    w.Add(in.render_phase_object);
    w.Add(in.dirty_components);
    w.Add(in.has_water);
    w.Add(in.temporal_composite_mode);
    w.Add(in.temporal_instance);
    w.Add(in.light_trace_id);
    w.Add(in.light_trace_technique);
    w.Add(in.light_trace_mode);
    w.Add(in.half_scene_handle);
    w.Add(in.half_scene_generation);
    w.Add(in.environmental_hash);
    w.Add(in.environmental);
    parts.phase = w.Finish();
  }
  {  // 4 RT + DS (SurfaceDescriptor: nine uint32, no padding), captured and in
     // pipeline_state, and the DS trace words.
    QuestDigestWriter w(0x4C45414E54475453ull);  // "LEANTGTS"
    static_assert(sizeof(SurfaceDescriptor) == 9 * sizeof(uint32_t));
    for (const SurfaceDescriptor& target : in.targets) w.Add(target);
    for (const SurfaceDescriptor& target : in.state_targets) w.Add(target);
    w.Add(in.depth_stencil_trace_wrapper);
    w.Add(in.depth_stencil_trace_caller);
    parts.targets = w.Finish();
  }
  {  // Masks; per used stage handle, generation, fetch key, full 24-byte fetch.
    QuestDigestWriter w(0x4C45414E54455853ull);  // "LEANTEXS"
    w.Add(in.used_texture_mask);
    w.Add(in.vertex_texture_mask);
    for (uint32_t index = 0; index < in.stage_count; ++index) {
      const CanonicalDrawInputs::Stage& stage = in.stages[index];
      w.Add(stage.stage);
      w.Add(stage.state_handle);
      w.Add(stage.handle);
      w.Add(stage.generation);
      w.Add(stage.packed_generation);
      w.Add(stage.fetch_key);
      w.Add(stage.fetch);
    }
    parts.textures = w.Finish();
  }
  {  // Per stream / IB: handle, generation, offset, stride, stride_words, content hash.
    QuestDigestWriter w(0x4C45414E53545253ull);  // "LEANSTRS"
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
      const CanonicalDrawInputs::Stream& s = in.streams[stream];
      w.Add(stream);
      w.Add(s.state_handle);
      w.Add(s.offset);
      w.Add(s.stride);
      w.Add(s.stride_words);
      w.Add(s.handle);
      w.Add(s.generation);
      w.Add(s.content_hash);
    }
    w.Add(in.index_state_handle);
    w.Add(in.index_handle);
    w.Add(in.index_generation);
    w.Add(in.index_content_hash);
    parts.streams = w.Finish();
  }
  {  // Booleans; VS/PS bank bytes [0, upload prefix) by content, in host order.
    QuestDigestWriter w(0x4C45414E434F4E53ull);  // "LEANCONS"
    w.Add(in.has_shader_state);
    if (in.has_shader_state) {
      w.Add(in.vertex_booleans);
      w.Add(in.pixel_booleans);
      const auto add_bank = [&w](const CanonicalDrawInputs::Bank& bank) {
        w.Add(bank.prefix);
        w.Add(bank.available);
        if (!bank.available || !bank.bytes) return;
        w.Add(CanonicalBankHash(bank));
      };
      add_bank(in.vertex_bank);
      add_bank(in.pixel_bank);
    }
    parts.constants = w.Finish();
  }
  {  // LightingContext, field by field.
    QuestDigestWriter w(0x4C45414E4C495448ull);  // "LEANLITH"
    const LightingContext& lighting = in.lighting;
    w.Add(lighting.occurrence_id);
    w.Add(lighting.view_id);
    w.Add(uint32_t(lighting.stage));
    w.Add(uint32_t(lighting.role));
    w.Add(uint32_t(lighting.source));
    w.Add(lighting.source_function);
    w.Add(lighting.record_address);
    w.Add(lighting.view_address);
    w.Add(lighting.selector_caller);
    w.Add(lighting.requested_selector);
    w.Add(lighting.requested_mode);
    w.Add(lighting.effective_technique);
    w.Add(lighting.effective_mode);
    w.Add(lighting.pass);
    w.Add(lighting.stencil_setup_expected);
    w.Add(lighting.reserved);
    parts.lighting = w.Finish();
  }
  {  // Hints: identities (content hashes), never the pointers they were derived from.
    QuestDigestWriter w(0x4C45414E48494E54ull);  // "LEANHINT"
    w.Add(in.vertex_shader);
    w.Add(in.pixel_shader);
    w.Add(in.declaration);
    w.Add(in.vertex_shader_hash);
    w.Add(in.vertex_input_hash);
    w.Add(in.pixel_shader_hash);
    w.Add(in.declaration_hash);
    w.Add(in.declaration_maximum_stream);
    w.Add(in.required_streams);
    w.Add(in.stream_hashes_valid);
    w.Add(in.stream_declaration_hash);
    w.Add(in.stream_shader_hash);
    parts.hints = w.Finish();
  }
  return parts;
}

// XXH3 of a bank's [0, prefix) in host order (guest-endian banks are swapped
// word by word into a stack copy first; prefixes are whole words, <= 4 KiB).
uint64_t Gta4NativeGraphicsSystem::CanonicalBankHash(const CanonicalDrawInputs::Bank& bank) {
  if (!bank.bytes || !bank.prefix) return 0;
  const size_t size = std::min<size_t>(bank.prefix, kVertexConstantsSize) & ~size_t(3);
  if (!bank.guest_endian) return XXH3_64bits(bank.bytes, size);
  std::array<uint8_t, kVertexConstantsSize> host;
  CopyGuestWordsToHost(host.data(), bank.bytes, size);
  return XXH3_64bits(host.data(), size);
}

Gta4NativeGraphicsSystem::CanonicalDrawDigestParts
Gta4NativeGraphicsSystem::CanonicalDrawDigestDetailed(const NativeCommand& command, bool kept) {
  CanonicalDrawInputs inputs;
  FillCanonicalDrawInputs(command, kept, inputs);
  return CanonicalDrawDigestOfInputs(inputs);
}
