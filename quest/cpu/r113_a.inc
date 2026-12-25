// Renderer glue of R6 and
// R8. Included by graphics_system.cpp inside rex::graphics::gta4_native right after cpu/r113_cuts.inc (the
// cvars, the latch, the counters and the line are there). Std-only parts: quest/cpu/r113_a.h.
//
// gta4_quest_r113 (latched once per recorded frame by R113Latch):
//    1  R6  NativeCommand hot / cold layout (graphics_system.h: NativeCommandHot | NativeCommandRaw |
//           NativeCommandCold, a compile-time change: every field keeps its name and value) and the pool's
//           prefetch v2 (native_owned_commands.h SetQuestPrefetch, set here per recorded frame): the next free
//           slot's header line (`constructed`, read first by Make) is fetched first, and the lean expansion
//           pool fetches the lines of [0, kQuestPoolHotBytes) only (the expansion writes no cold field except
//           quest_compare_raw_mask in compare mode, gta4_quest_raw_refs 2; a fresh slot's construction writes
//           all of it -- both only cost misses); the
//           title pool keeps every line. Prefetch only.
//    2  R8  shared-constant memo (BindCommonDrawState): R113R8Gather takes every input of
//           BuildSharedConstantKey / ResolveSharedIdentity as words; equal words within the recorded frame (the
//           memo's epoch) give the shared block the old path would resolve (same key -> same identity in the
//           same arena generation -> same reservation), so the key, the identity resolution and the reservation
//           lookup are skipped. Only the compact-key path of gta4_quest_compact_shared_key 2 is memoized.
// gta4_quest_r113_check (the same bits):
//    1  once per window: the layout (the hot part at 0, the R1 box right after it, the cold part after
//       kQuestPoolHotBytes; every per-draw field inside the hot range) and a field round trip through copy
//       construction, copy assignment, move construction and RecycleInPlace on a scratch command (fields of
//       all three parts), with a negative control -> r6_chk / r6_bad
//    2  every hit also runs the old path; buffer / offset / address / mapping compared (the old answer is used)
//       -> r8_chk / r8_bad; every 64th check a one-word mutation of the inputs must miss -> else r8_bad
// The bucket line (gta4_quest_cpu_buckets >= 1) carries the retirer's CPU (ret_cpu_ms) for the R6 A/B.

// Bloom off (quest/deferred/nd_bloom_off.inc, defined there; included later): BuildSharedConstantKey's key bit 8.
REXCVAR_DECLARE(uint32_t, gta4_quest_bloom_off);

namespace {
// The memo's value: a NativeUploadAllocation (a private type of the renderer) as plain fields.
struct R113R8Alloc {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceSize offset = 0;
  VkDeviceAddress device_address = 0;
  uint8_t* mapping = nullptr;
  const uint8_t* host_data = nullptr;
};
quest_r113a::R8Table<R113R8Alloc> g_r113a_memo;  // recorder only
// BindCommonDrawState's inputs of the bind in progress (recorder only; R113R8Gather resets it): a scratch
// instead of a local, so a bind with bit 2 off does not zero 384 bytes.
quest_r113a::R8Inputs g_r113a_inputs;
uint32_t g_r113a_controls = 0;                  // check 2: every 64th check runs the negative control
bool g_r113a_r6_check_due = false;               // check 1: once per window (R113ALatch)
bool g_r113a_pool_on = false;                    // the prefetch mode last given to the pools
bool g_r113a_ret_clock_set = false;

// R113Latch (r113_cuts.inc), every recorded frame after the bits are latched.
void R113ALatch() {
  if ((g_r113 | g_r113_check) & quest_r113::kR8SharedMemo) g_r113a_memo.NewEpoch();  // pointers: this frame only
  if ((g_r113_check & quest_r113::kR6HotCold) && g_r113_frames == 0) g_r113a_r6_check_due = true;
}

bool R113GlassTrace() {  // BindCommonDrawState's REX_GTA4_GLASS_OUTPUT_TRACE (it reads the shared key)
  static const bool on = [] {
    const char* value = std::getenv("REX_GTA4_GLASS_OUTPUT_TRACE");
    return value && value[0] == '1';
  }();
  return on;
}

template <typename Alloc>
void R113R8Store(const quest_r113a::R8Inputs& in, const Alloc& a) {
  // The memo keeps (and a hit restores) exactly these five fields: a new field of NativeUploadAllocation would
  // be left default on a hit -- extend R113R8Alloc, this store, R113R8Lookup and R113R8Verify with it.
  static_assert(sizeof(Alloc) == sizeof(R113R8Alloc) && std::is_trivially_copyable_v<Alloc>,
                "NativeUploadAllocation changed: the R8 memo value must carry every field");
  g_r113a_memo.Store(in, R113R8Alloc{a.buffer, a.offset, a.device_address, a.mapping, a.host_data});
}
// Check 2: a hit (memo) against the old path's answer (old, used by the caller).
template <typename Alloc>
void R113R8Verify(const quest_r113a::R8Inputs& in, const Alloc& memo, const Alloc& old) {
  R113Count(quest_r113::kR8Checked);
  if (memo.buffer != old.buffer || memo.offset != old.offset || memo.device_address != old.device_address ||
      memo.mapping != old.mapping || memo.host_data != old.host_data)
    R113Count(quest_r113::kR8Bad);
  if ((++g_r113a_controls & 63) == 0) {
    // Negative control: a one-word change of the inputs must not find this entry.
    const quest_r113a::R8Inputs mutated = quest_r113a::R8Mutated(in, g_r113a_controls >> 6);
    if (g_r113a_memo.Find(mutated) || quest_r113a::R8Equal(mutated, in)) R113Count(quest_r113::kR8Bad);
  }
}

// ---- R6 ------------------------------------------------------------------------------------------------
// Check 1: the layout of the three parts and a field round trip. Command: the renderer's NativeCommand.
template <typename Command>
bool R113R6Check() {
  bool ok = true;
  auto c = std::make_unique<Command>();
  const auto* base = reinterpret_cast<const uint8_t*>(c.get());
  const auto off = [&](const void* p) { return size_t(reinterpret_cast<const uint8_t*>(p) - base); };
  const size_t hot = Command::kQuestPoolHotBytes;
  // The parts: hot at 0, the R1 box right after the hot part (the end of the prefetched range), the
  // protected generations and the cold part after it.
  ok &= off(&c->type) == 0;
  ok &= off(c->nd_facts_box) + Command::kNdFactsBoxBytes == hot;
  ok &= off(&c->protected_generations) >= hot && off(&c->synchronous) >= hot && off(&c->payload) >= hot &&
        off(&c->pending_state) >= hot && off(&c->quest_lean_span) >= hot && off(&c->quest_lean_old_check) >= hot;
  // Every field a lean expansion writes or the recorder reads per draw ends inside the hot range.
  const auto in_hot = [&](const auto& field) { return off(&field) + sizeof(field) <= hot; };
  ok &= in_hot(c->quest_sampled_views) && in_hot(c->bytes) && in_hot(c->texture_fetches) &&
        in_hot(c->pixel_constants_hash) && in_hot(c->diagnostic_submit_sequence) &&
        in_hot(c->diagnostic_producer_epoch) && in_hot(c->snapshot_render_targets) &&
        in_hot(c->snapshot_depth_stencil) && in_hot(c->quest_draw_key) && in_hot(c->nd_cmd) &&
        in_hot(c->nd_facts_owner) && in_hot(c->nd_facts_stamp) && in_hot(c->quest_lean_record) &&
        in_hot(c->quest_pin_serial);
  // Field round trip: values in fields of all three parts survive copy construction, copy assignment and
  // move construction; RecycleInPlace returns every written field to its default.
  std::memset(c->nd_facts_box, 0x5D, sizeof(c->nd_facts_box));          // raw storage: fully written
  for (auto& g : c->protected_generations) g = 0x0123456789ABCDEFull;   // (no indeterminate copies)
  c->type = CommandType(7);
  c->used_texture_mask = 0x5A5Au;
  c->quest_binding_id = 0x1122334455667788ull;
  c->texture_descriptor_indices.back() = 77;
  c->pixel_constants_hash = 0xFEEDull;
  c->diagnostic_submit_sequence = 0xD1A6ull;
  c->snapshot_depth_stencil.address = 0xABCu;
  c->quest_draw_key.streamset = 99;
  c->nd_cmd.window_offset = 5;
  c->nd_facts_stamp = 3;
  c->quest_lean_record = 42;
  c->quest_pin_serial = 43;
  c->protected_generation_count = 3;
  c->quest_compare_raw_mask = 0xF0;
  c->gpu_pass_origin.ordinal = 8;
  c->payload = {1, 2, 3};
  c->pending_state = {9};
  c->quest_lean_span.count = 6;
  c->quest_lean_old_check = true;
  const auto same = [](const Command& a, const Command& b) {
    return a.type == b.type && a.used_texture_mask == b.used_texture_mask &&
           a.quest_binding_id == b.quest_binding_id && a.texture_descriptor_indices == b.texture_descriptor_indices &&
           a.pixel_constants_hash == b.pixel_constants_hash &&
           a.diagnostic_submit_sequence == b.diagnostic_submit_sequence &&
           a.snapshot_depth_stencil.address == b.snapshot_depth_stencil.address &&
           a.quest_draw_key.streamset == b.quest_draw_key.streamset &&
           a.nd_cmd.window_offset == b.nd_cmd.window_offset && a.nd_facts_stamp == b.nd_facts_stamp &&
           a.quest_lean_record == b.quest_lean_record && a.quest_pin_serial == b.quest_pin_serial &&
           std::memcmp(a.nd_facts_box, b.nd_facts_box, sizeof(a.nd_facts_box)) == 0 &&
           a.protected_generations == b.protected_generations &&
           a.protected_generation_count == b.protected_generation_count &&
           a.quest_compare_raw_mask == b.quest_compare_raw_mask &&
           a.gpu_pass_origin.ordinal == b.gpu_pass_origin.ordinal && a.payload == b.payload &&
           a.pending_state == b.pending_state && a.quest_lean_span.count == b.quest_lean_span.count &&
           a.quest_lean_old_check == b.quest_lean_old_check;
  };
  auto copy = std::make_unique<Command>(*c);
  ok &= same(*copy, *c);
  auto assigned = std::make_unique<Command>();
  *assigned = *c;
  ok &= same(*assigned, *c);
  auto moved = std::make_unique<Command>(std::move(*copy));
  ok &= same(*moved, *c);
  // Negative control: the comparison sees a one-field change in the cold part.
  assigned->quest_lean_span.count ^= 1;
  ok &= !same(*assigned, *c);
  c->RecycleInPlace();
  ok &= c->type == CommandType::kPresent && c->used_texture_mask == 0 && c->quest_binding_id == 0 &&
        c->texture_descriptor_indices.back() == 0 && c->pixel_constants_hash == 0 &&
        c->diagnostic_submit_sequence == 0 && c->snapshot_depth_stencil.address == 0 &&
        c->quest_draw_key.streamset == 0 && c->nd_cmd.window_offset == UINT32_MAX && c->nd_facts_stamp == 0 &&
        c->quest_lean_record == 0 && c->quest_pin_serial == 0 && c->protected_generation_count == 0 &&
        c->quest_compare_raw_mask == 0 && c->gpu_pass_origin.ordinal == 0 && c->payload.empty() &&
        c->payload.capacity() == 0 && c->pending_state.empty() && c->quest_lean_span.count == 0 &&
        !c->quest_lean_old_check;
  return ok;
}

// ClearNativeFrameCommands (recorder, every recorded frame): the pools' prefetch mode, the retirer's clock,
// check 1. Templates: the pool / retirer / command types are private to the renderer.
template <typename Command, typename Pool, typename Retirer>
void R113AFrame(Pool& title_pool, Pool& expansion_pool, Retirer& retirer) {
  const bool r6 = (g_r113 & quest_r113::kR6HotCold) != 0;
  if (r6 != g_r113a_pool_on) [[unlikely]] {
    title_pool.SetQuestPrefetch(r6 ? 1 : 0);      // the title writes cold fields: every line, header first
    expansion_pool.SetQuestPrefetch(r6 ? 2 : 0);  // the lean expansion writes the hot part only
    g_r113a_pool_on = r6;
  }
  if (!g_r113a_ret_clock_set) [[unlikely]] {
    g_r113a_ret_clock_set = true;
    g_qcpu_ret_clock.store(QcpuClockOf(uint64_t(retirer.NativeHandle())), std::memory_order_relaxed);
  }
  if (g_r113a_r6_check_due) [[unlikely]] {
    g_r113a_r6_check_due = false;
    R113Count(quest_r113::kR6Checked);
    if (!R113R6Check<Command>()) R113Count(quest_r113::kR6Bad);
  }
}
}  // namespace

// ---- R8 ------------------------------------------------------------------------------------------------
// Every input of BuildSharedConstantKey (observe = false) and of ResolveSharedIdentity's context, read as
// BuildSharedConstantKey reads it. false: this bind is not memoized (the old path runs):
//  - not the compact-key path of mode 2 (the index arrays are then named by quest_binding_id, as
//    ResolveSharedIdentity's compact entries name them);
//  - the R4 ps41' draw (NdR4SharedKey edits the key); the tone LUT still to create (a side effect of the old
//    path); a diagnostic that reads the key after the bind (nd light capture, bulb trace, glass trace);
//  - more than R8Inputs::kMaxStages bias stages.
// Objects compared by address are immutable while the recorded frame's commands pin them: the pipeline-state
// snapshot (render-target addresses, VS / PS objects), the texture resources (const: mip count, dimension,
// GPU-produced, virtual lifetime, vector-font flags). Everything else is read as a value, including the VS /
// PS masks and the PS hash. maxSamplerLodBias is a device constant.
bool Gta4NativeGraphicsSystem::R113R8Gather(const NativeCommand& command, const NativeRenderingTarget& target,
                                            uint32_t width, uint32_t height, uint32_t logical_width,
                                            uint32_t logical_height, VkSampleCountFlagBits samples,
                                            uint32_t compact_mode, quest_r113a::R8Inputs& in) const {
  using quest_r113a::R8Inputs;
  in = R8Inputs{};  // every word defined (unused stages zero): the memo compares all 384 bytes
  if (compact_mode != 2 || native_descriptor_backend_ != NativeDescriptorBackend::kIndexed ||
      command.quest_binding_id <= quest_binding_id_floor_ || nd_r4_cmd_ == &command ||
      active_frame_slot_ >= frame_constant_arenas_.size() || !command.shader_state)
    return false;
  const bool modern = modern_shader_frame_.settings().enabled;
  if (modern && !fusion_tone_lut_.buffer) return false;
  if ((nd_light_frame_ && command.lighting.role != LightPassRole::kNone) || (bulb_trace_frame_ && command.bulb_trace) ||
      R113GlassTrace())
    return false;
  const NativePipelineState* pipeline = command.pipeline_state.get();
  const NativeShader* vs = pipeline ? pipeline->vertex_shader_resource : nullptr;
  const NativeShader* ps = pipeline ? pipeline->pixel_shader_resource : nullptr;
  const uint32_t vs_mask = vs ? vs->used_texture_mask | vs->override_used_texture_mask : 0;
  const uint32_t ps_mask = ps ? ps->used_texture_mask | ps->override_used_texture_mask : 0;
  const bool sampled = REXCVAR_GET(gta4_native_sampled_stage_biases);
  uint32_t bias_stages = command.used_texture_mask | vs_mask | ps_mask;
  if (!sampled) bias_stages = (1u << kShaderTextureCount) - 1;
  uint32_t n = 0;
  for (uint32_t mask = bias_stages; mask; mask &= mask - 1) {
    const uint32_t stage = uint32_t(std::countr_zero(mask));
    if (stage >= kShaderTextureCount) break;
    if (n == R8Inputs::kMaxStages) return false;
    in.textures[n] = uint64_t(reinterpret_cast<uintptr_t>(command.textures[stage].get()));
    in.lod_bias[n] = uint32_t(command.texture_fetches[stage].lod_bias);
    ++n;
  }
  in.stage_count = n;
  const NativeFrameConstantArena& arena = frame_constant_arenas_[active_frame_slot_];
  in.generation = arena.quest_compact_generation;
  in.binding_id = command.quest_binding_id;
  in.image_epoch = command.image_descriptor_epoch;
  in.sampler_epoch = command.sampler_descriptor_epoch;
  in.cached_epoch = command.cached_descriptor_epoch;
  in.env_hash = command.environmental_data_hash;
  in.env_sequence = command.environmental_data ? command.environmental_data->source_sequence : 0;
  in.tone_lut_address = fusion_tone_lut_.device_address;
  if (fusion_cloud_ready_ && !target.is_reflection && ps && IsFusionSkyShader(ps->hash)) {
    in.cloud_address = fusion_cloud_buffers_[fusion_cloud_buffer_index_].device_address;
    in.cloud_width = fusion_cloud_extent_.width;
    in.cloud_height = fusion_cloud_extent_.height;
  }
  in.pipeline_state = uint64_t(reinterpret_cast<uintptr_t>(pipeline));
  const StateVersionStamp& booleans = command.shader_state->versions.Get(DirtyStateComponent::kBooleanConstants);
  in.boolean_epoch = booleans.epoch;
  in.boolean_revision = booleans.revision;
  in.ps_hash = ps ? ps->hash : 0;
  in.binding_floor = quest_binding_id_floor_;
  in.slot = active_frame_slot_;
  in.compact_mode = compact_mode;
  in.backend = uint32_t(native_descriptor_backend_);
  using namespace quest_r113a;
  in.flags = (target.temporal_jitter ? kR8TemporalJitter : 0u) | (target.is_reflection ? kR8Reflection : 0u) |
             (target.is_reflection && target.reflection.family == ReflectionFamily::kWater ? kR8WaterReflection : 0u) |
             (modern ? kR8Modern : 0u) | (command.environmental_data ? kR8EnvPresent : 0u) |
             (fusion_cloud_ready_ ? kR8CloudReady : 0u) | (fusion_tone_lut_.buffer ? kR8ToneLutBuffer : 0u) |
             (sampled ? kR8SampledStageBiases : 0u) | (pipeline ? kR8HasPipeline : 0u) | (vs ? kR8HasVs : 0u) |
             (ps ? kR8HasPs : 0u);
  in.width = width;
  in.height = height;
  in.logical_width = logical_width;
  in.logical_height = logical_height;
  in.samples = uint32_t(samples);
  in.color_attachment_mask = target.color_attachment_mask;
  in.lod_bias_cvar_bits = std::bit_cast<uint32_t>(float(REXCVAR_GET(gta4_quest_texture_lod_bias)));
  in.composite_filter = REXCVAR_GET(gta4_quest_composite_filter);
  if (REXCVAR_GET(gta4_quest_bloom_off)) [[unlikely]] in.composite_filter |= 0x100u;  // (key bit 8: nd_bloom_off.inc)
  // R4 0x20 (nd_r4.inc NdR4CompositeKey): a composite forced to mode 4 this frame.
  if (nd_r4_comp4_) [[unlikely]] in.composite_filter |= NdR4CompositeMemoBit(command);
  // temporal::ReconstructionMipBias reads the two extents only.
  in.render_width = temporal_configuration_.render_extent.width;
  in.render_height = temporal_configuration_.render_extent.height;
  in.output_width = temporal_configuration_.output_extent.width;
  in.output_height = temporal_configuration_.output_extent.height;
  in.vertex_booleans = command.shader_state->vertex_booleans;
  in.pixel_booleans = command.shader_state->pixel_booleans;
  in.vs_mask = vs_mask;
  in.ps_mask = ps_mask;
  in.used_mask = command.used_texture_mask;
  in.bias_stages = bias_stages;
  in.device = CommandDevice(command.type, command.bytes.data());
  in.descriptor_copy = command.descriptor_copy;
  in.descriptor_page = command.descriptor_page;
  const NativeFixedFunctionState& fixed = command.fixed_function_state;
  in.viewport = fixed.viewport_bits;
  in.alpha_reference_bits = std::bit_cast<uint32_t>(fixed.alpha_reference);
  in.alpha_to_mask = fixed.alpha_to_mask;
  in.clip_bits = fixed.clip_plane_bits;
  in.clip_enable = fixed.user_clip_plane_enable_mask;
  in.composite_mode = command.temporal_composite_mode;
  in.split_postfx_applied = command.split_postfx_applied ? 1u : 0u;
  return true;
}

int Gta4NativeGraphicsSystem::R113R8Lookup(const NativeCommand& command, const NativeRenderingTarget& target,
                                           uint32_t width, uint32_t height, uint32_t logical_width,
                                           uint32_t logical_height, VkSampleCountFlagBits samples,
                                           uint32_t compact_mode, quest_r113a::R8Inputs& in,
                                           NativeUploadAllocation& memo) {
  if (!R113R8Gather(command, target, width, height, logical_width, logical_height, samples, compact_mode, in)) {
    R113Count(quest_r113::kR8Bypass);
    return 0;
  }
  const R113R8Alloc* hit = g_r113a_memo.Find(in);
  if (!hit) {
    R113Count(quest_r113::kR8Miss);
    return 1;
  }
  R113Count(quest_r113::kR8Hit);
  memo.buffer = hit->buffer;
  memo.offset = hit->offset;
  memo.device_address = hit->device_address;
  memo.mapping = hit->mapping;
  memo.host_data = hit->host_data;
  return 2;
}
