// Track C C-0 step 3: R4 remainder (as built) -- the RECORDING cores of the C2-1 set, templated on the VIEW of a draw,
// built beside the untouched old functions:
//   B1 NdpR4Bcds        = BindCommonDrawState (constants, shared block, descriptor sets, the dynamic state, push constants)
//   B2 NdpR4Rip         = RecordIndexedPrimitive (pipeline, binds, vertex streams, the index paths, vkCmdDrawIndexed)
//   B3 NdpR4Godp        = GetOrCreateDrawPipeline (the wrapper: the probes' pipelines and the QuestDrawPipelineView it
//                         fills; GetOrCreateDrawPipelineCore, already view-based, is called unchanged by both)
//   B4 NdpR4Rsi         = ResolveSharedIdentity (the shared block's identity; reads only R6 fields)
//   B5 NdpR4FillShared  = FillNativeSharedConstants (the shared block's bytes; a free template like the old one)
//   B6 NdpR4Quvs        = QuestUploadVertexStream (T5 (d): the stream table in front of UploadBufferResource)
// Each region between `// [r4 core B]` and `// [r4 end B]` is the old function's text after quest/ndp/tests/
// r4_core_check.py's substitution list (C2: body-equal); the old functions stay byte-identical (C1).
//
// MEMBERS OF THE RENDERER: B1..B4 and B6 are member templates of NDP_R4_HOST (declared by NDP_VIEW_ACCESSORS in
// quest/ndp/ndp_view.h; NDP_R4_HOST is Gta4NativeGraphicsSystem in production -- quest/ndp/ndp_r4_cmd.inc -- and the
// host oracle's OldHost in quest/ndp/tests/ndp_r4_tests.cpp), so the renderer's own state and helpers keep their names:
// only the DRAW changes. A read of the command is a view accessor (quest_r4::CmdView: the old expression, r4_core_check
// C3; quest_r4::NdpView: the native's record, its interns through Src, its R6 slot). A call of another C2-1 function is
// the call of its core over the same view (K1 NdpR4SharedKey, K3 NdpR4RequiredStreams, B1..B6). A call that hands the
// COMMAND to any other helper (probes, censuses, traces, the A-full / N5 / ND hooks) is a HOOK, quest_r4::NdpR4Cmd: for
// a CmdView the very old call over the command; at a native a counted NoCommand(code) -- a MUST-ZERO -- whenever the
// hook's gate holds (the callee's own early-out, or `true` where the old text tested the flag before the call; C6 pins
// each gate to its callee's text) and the callee's default answer (false / 0 / null). The three diagnostic includes of
// BindCommonDrawState are hooks too: their text is included, unchanged, inside the hook's lambda. The gate is a lambda
// `[&] { return <gate>; }` called only at a native (a CmdView evaluates no gate expression: core<CmdView> is the old
// function); NdpR4CmdOr where the callee's default is not R{} (C1a: the base pipeline; O-SEFT: the lookup without the
// capture); one NoCommand code per site.
//
// PART B: no core is called. quest/ndp/ndp_r4_cmd.inc's NdpR4Check::Instantiate instantiates each over the production
// CmdView (the NDK compile checks them; no code is emitted). R9 swaps the old bodies for the cores at the post-C-0 PGO
// re-take; C-1 adds the production NdpView source and the NdpR4Cmd answers natives need (Remaining).
//
// Not std-only: included inside namespace rex::graphics::gta4_native after the renderer's class (production) or after
// the host oracle's OldHost (tests), with NDP_R4_HOST defined.
#ifndef NDP_R4_HOST
#error "ndp_r4_rec.inc: define NDP_R4_HOST (the renderer class whose members the cores are)"
#endif

// [r4 core B5]
template <typename SharedKey, typename NdpV> void NdpR4FillShared(const SharedKey& shared_key, const NdpV& v, uint32_t width, uint32_t height, uint32_t logical_width, uint32_t logical_height, VkSampleCountFlagBits samples, NativeSharedConstants& shared_constants) {
  const auto& fixed = v.Fixed();
  const float requested_viewport_x = std::bit_cast<float>(fixed.viewport_bits[0]);
  const float requested_viewport_y = std::bit_cast<float>(fixed.viewport_bits[1]);
  const float requested_viewport_width = std::bit_cast<float>(fixed.viewport_bits[2]);
  const float requested_viewport_height = std::bit_cast<float>(fixed.viewport_bits[3]);
  const float requested_min_depth = std::bit_cast<float>(fixed.viewport_bits[4]);
  const float requested_max_depth = std::bit_cast<float>(fixed.viewport_bits[5]);
  shared_constants.modern_effects = BuildModernEffectConstants(
      shared_key.modern_effects_enabled, shared_key.tone_lut_address, v.EnvData());
  shared_constants.modern_effects.reserved = shared_key.water_reflection;
  shared_constants.modern_effects.viewport[0] = requested_viewport_x * float(width) / float(logical_width);
  shared_constants.modern_effects.viewport[1] = requested_viewport_y * float(height) / float(logical_height);
  shared_constants.modern_effects.viewport[2] = requested_viewport_width * float(width) / float(logical_width);
  shared_constants.modern_effects.viewport[3] = requested_viewport_height * float(height) / float(logical_height);
  shared_constants.modern_effects.depth_range[0] = std::clamp(requested_min_depth, 0.0f, 1.0f);
  shared_constants.modern_effects.depth_range[1] = std::clamp(requested_max_depth, 0.0f, 1.0f);
  shared_constants.modern_effects.cloud_mask_address = shared_key.cloud_mask_address;
  shared_constants.modern_effects.cloud_mask_width = shared_key.cloud_mask_width;
  shared_constants.modern_effects.cloud_mask_height = shared_key.cloud_mask_height;
  shared_constants.split_postfx_applied = float(shared_key.split_postfx_applied);
  for (uint32_t i = 0; i < kNativeColorOutputTargetCount; ++i) {
    shared_constants.color_output[i] = NativeColorOutput(
        shared_key.color_output_info[i], (shared_key.color_output_mask & (1u << i)) != 0);
  }
  for (uint32_t stage = 0; stage < kShaderTextureCount; ++stage) {
    shared_constants.texture_2d_indices[stage] = v.Prep().texture_descriptor_indices[stage];
    shared_constants.texture_2d_array_indices[stage] = v.Prep().texture_descriptor_indices[stage];
    shared_constants.texture_3d_indices[stage] = v.Prep().texture_descriptor_indices[stage];
    shared_constants.texture_cube_indices[stage] = v.Prep().texture_descriptor_indices[stage];
    shared_constants.sampler_indices[stage] = v.Prep().sampler_descriptor_indices[stage];
    shared_constants.sampler_lod_bias[stage] =
        std::bit_cast<float>(shared_key.sampler_lod_bias_bits[stage]);
  }
  for (uint32_t component = 0; component < std::size(shared_constants.clip_plane);
       ++component) {
    shared_constants.clip_plane[component] =
        std::bit_cast<float>(v.Fixed().clip_plane_bits[component]);
  }
  shared_constants.clip_plane_enabled =
      (v.Fixed().user_clip_plane_enable_mask & 1u) != 0;
  shared_constants.alpha_threshold = v.Fixed().alpha_reference;
  shared_constants.alpha_to_mask = v.Fixed().alpha_to_mask;
  shared_constants.alpha_to_mask_sample_count = uint32_t(samples);
  shared_constants.booleans =
      PackNativeShaderBooleans(shared_key.vertex_booleans, shared_key.pixel_booleans);
  shared_constants.half_pixel_offset_x = 1.0f / static_cast<float>(logical_width);
  shared_constants.half_pixel_offset_y = -1.0f / static_cast<float>(logical_height);
  const FragmentCoordinateScale fragment_coordinate_scale =
      CalculateFragmentCoordinateScale(logical_width, logical_height, width, height);
  shared_constants.fragment_coordinate_scale_x = fragment_coordinate_scale.x;
  shared_constants.fragment_coordinate_scale_y = fragment_coordinate_scale.y;
  shared_constants.motion_blur_time_scale = MotionBlurTimeScale(v.EnvData());
#if REX_PLATFORM_ANDROID
  // No motion blur in VR (quest_stereo::MotionBlurAllowed).
  if (!quest_stereo::MotionBlurAllowed()) shared_constants.motion_blur_time_scale = 0.0f;
#endif
  if (v.EnvPresent()) {
    const EnvironmentalDataV2& environment = *v.EnvPresent();
    shared_constants.environmental_valid_fields = environment.valid_fields;
    shared_constants.fog_parameters[0] = environment.fog_density;
    shared_constants.fog_parameters[1] = environment.fog_height_falloff;
    shared_constants.fog_parameters[2] = environment.fog_altitude_tweak;
    shared_constants.fog_parameters[3] = environment.fog_power;
    std::copy(environment.camera_position.begin(), environment.camera_position.end(),
              shared_constants.camera_position);
    std::copy(environment.view_inverse_matrix.begin(), environment.view_inverse_matrix.end(),
              shared_constants.view_inverse_matrix);
    shared_constants.projection_scale[0] = environment.projection_matrix[0];
    shared_constants.projection_scale[1] = environment.projection_matrix[5];
  }
}
// [r4 end B5]

// [r4 core B4]
template <class NdpV, class NdpK>
bool NDP_R4_HOST::NdpR4Rsi(const NdpV& v, NdpK& shared_key, bool compact_key, uint32_t compact_mode,
                           uint64_t& identity) {
  if (active_frame_slot_ >= frame_constant_arenas_.size()) return false;
  NativeFrameConstantArena& constant_arena = frame_constant_arenas_[active_frame_slot_];
  uint64_t remembered_identity = 0;
  uint64_t* shared_identity = nullptr;
  // An equal compact key in this arena generation was resolved by the full path
  // below to its identity (equal ids carry equal index arrays, every other
  // field is compared). =2 uses it, =1 compares.
  QuestCompactSharedEntry* compact_entry = nullptr;
  uint64_t compact_identity = 0;
  bool quest_compact_hit = false;
  if (compact_key) {
    // The previous compact resolution's entry first (L1-hot; consecutive draws
    // usually share it, as last_shared_key); hash into the table on a miss.
    QuestCompactSharedEntry* const last_entry = constant_arena.quest_last_compact_entry;
    if (last_entry && REXCVAR_GET(gta4_native_shared_key_memo) &&
        last_entry->generation == constant_arena.quest_compact_generation &&
        last_entry->binding_id == v.Prep().quest_binding_id && last_entry->key == shared_key) {
      compact_entry = last_entry;
      compact_identity = last_entry->identity;
    } else {
      auto& entries = constant_arena.quest_compact_entries;
      if (entries.size() != kQuestCompactSharedEntries)
        entries.assign(kQuestCompactSharedEntries, QuestCompactSharedEntry{});
      uint64_t hash = NativeMixHash(v.Prep().quest_binding_id);
      hash = NativeMixHash(hash ^ uint64_t(shared_key.boolean_version.revision) ^
                           (uint64_t(shared_key.boolean_version.epoch) << 32));
      hash = NativeMixHash(hash ^ shared_key.environmental_sequence ^ shared_key.environmental_data_hash);
      hash = NativeMixHash(hash ^ ((uint64_t(shared_key.viewport_bits[2]) << 32) | shared_key.viewport_bits[3]));
      hash = NativeMixHash(hash ^ ((uint64_t(shared_key.width) << 32) | shared_key.color_output_mask));
      compact_entry = &entries[size_t(hash) & (kQuestCompactSharedEntries - 1)];
      if (compact_entry->generation == constant_arena.quest_compact_generation &&
          compact_entry->binding_id == v.Prep().quest_binding_id && compact_entry->key == shared_key) {
        compact_identity = compact_entry->identity;
      }
    }
    if (compact_identity) ++quest_compact_counts_[2];
    if (compact_identity && compact_mode == 2) {
      quest_compact_hit = true;
      remembered_identity = compact_identity;
      shared_identity = &remembered_identity;
      constant_arena.quest_last_compact_entry = compact_entry;
    } else {
      // The full path: remember the compact form, then complete the key.
      compact_entry->generation = 0;
      compact_entry->binding_id = v.Prep().quest_binding_id;
      compact_entry->key = shared_key;
      shared_key.texture_descriptor_indices = v.Prep().texture_descriptor_indices;
      shared_key.sampler_descriptor_indices = v.Prep().sampler_descriptor_indices;
    }
  }
  if (quest_compact_hit) {
    // Identity from the compact key (above).
  } else if (constant_arena.last_shared_identity && REXCVAR_GET(gta4_native_shared_key_memo) &&
      shared_key == constant_arena.last_shared_key) {
    remembered_identity = constant_arena.last_shared_identity;
    shared_identity = &remembered_identity;
  } else {
    shared_identity = constant_arena.shared_versions.Find(shared_key);
  }
  if (!shared_identity) {
    if (!constant_arena.next_shared_identity ||
        constant_arena.next_shared_identity == std::numeric_limits<uint64_t>::max()) {
      return false;
    }
    const uint64_t next_identity = constant_arena.next_shared_identity++;
    const auto insertion = constant_arena.shared_versions.Insert(shared_key, next_identity);
    if (!insertion || !insertion.inserted) {
      return false;
    }
    shared_identity = insertion.value;
  }
  if (shared_identity != &remembered_identity) {
    constant_arena.last_shared_key = shared_key;
    constant_arena.last_shared_identity = *shared_identity;
  }
  if (compact_entry && !quest_compact_hit) {
    if (compact_identity && compact_identity != *shared_identity) {
      g_quest_binding_memo_stats[9].fetch_add(1, std::memory_order_relaxed);
      static std::atomic<uint32_t> compact_mismatch_logs{0};
      if (compact_mismatch_logs.fetch_add(1, std::memory_order_relaxed) < 16) {
        REXLOG_WARN("gta4-quest-compact-shared-key: mismatch frame={} cmd={} binding-id={} "
                    "compact-identity={} full-identity={}",
                    diagnostic_submitted_frame_, diagnostic_command_index_,
                    v.Prep().quest_binding_id, compact_identity, *shared_identity);
      }
    }
    compact_entry->identity = *shared_identity;
    compact_entry->generation = constant_arena.quest_compact_generation;
    constant_arena.quest_last_compact_entry = compact_entry;
  }
  identity = *shared_identity;
  return true;
}
// [r4 end B4]

// [r4 core B6]
template <class NdpV, class NdpCb, class NdpR, class NdpA>
bool NDP_R4_HOST::NdpR4Quvs(NdpCb command_buffer, const NdpV& v, uint32_t stream, NdpR& resources,
                            NdpA& allocation) {
  const auto& resource = v.VertexBuffer(stream);
  const NativePipelineState* state = v.PipeGet();
  const uint32_t mode = quest_stream_table_mode_;
  if (!mode || !command_buffer || !quest_stream_memo_first_ || !state || !resource ||
      !v.StreamHashesValid() || v.HintState() != state ||
      resource->payload.empty()) {
    return UploadBufferResource(resource, command_buffer, false, false, state, stream, resources,
                                allocation);
  }
  const NativePipelineState::VertexStream& stream_state = state->vertex_streams[stream];
  NativePersistentBufferKey key{};
  key.generation = resource->generation;
  key.declaration_hash = v.StreamDeclHash();
  key.shader_hash = v.StreamShaderHash();
  key.stream = stream;
  key.stream_offset = stream_state.offset;
  key.stride = stream_state.stride;
  key.kind = NativePersistentBufferKind::kVertex;
  if (quest_stream_table_.empty()) quest_stream_table_.resize(kQuestStreamSlots);
  uint64_t h = uint64_t(reinterpret_cast<uintptr_t>(resource.get())) * 0x9E3779B97F4A7C15ull;
  h ^= (key.generation + (uint64_t(stream) << 56) + key.stream_offset) * 0xBF58476D1CE4E5B9ull;
  // A buffer drawn with two input signatures gets two slots, not one it evicts itself from.
  h ^= (key.declaration_hash ^ key.shader_hash) * 0x94D049BB133111EBull;
  h ^= h >> 31;
  QuestStreamSlot& slot = quest_stream_table_[size_t(h) & (kQuestStreamSlots - 1)];
  ++quest_t5_counts_[kQuestT5StreamLookups];
  const bool hit = slot.resource == resource.get() && slot.entry &&
                   slot.epoch == persistent_buffer_epoch_ && slot.key == key;
  const uint64_t submission =
      submission_tracker_ ? submission_tracker_->GetCurrentSubmission() : 0;
  if (hit) {
    ++quest_t5_counts_[kQuestT5StreamHits];
    if (mode == 2) {
      if (!slot.stamped || slot.stamp_submission != submission ||
          slot.stamp_frame != active_texture_frame_ || IsNativeFlightRecorderEnabled()) {
        TouchPersistentEntry(*slot.entry);
        slot.stamped = true;
        slot.stamp_submission = submission;
        slot.stamp_frame = active_texture_frame_;
        ++quest_t5_counts_[kQuestT5StreamTouches];
      } else {
        ++persistent_buffer_hits_;
      }
      allocation = {};
      allocation.buffer = slot.buffer;
      allocation.offset = slot.offset;
      return true;
    }
  }
  // gta4_quest_t5_insert_why, count only: did this call create a persistent entry (data copied), and is the miss
  // only the slot's stale persistent epoch? (off: no extra reads)
  const uint64_t why_misses_before = quest_insert_why_mode_ ? persistent_buffer_misses_ : 0;
  const bool hit_but_epoch = quest_insert_why_mode_ && !hit && slot.resource == resource.get() && slot.entry &&
                             slot.epoch != persistent_buffer_epoch_ && slot.key == key;
  const bool uploaded = UploadBufferResource(resource, command_buffer, false, false, state, stream,
                                             resources, allocation);
  const bool uploaded_new = quest_insert_why_mode_ && persistent_buffer_misses_ != why_misses_before;
  if (quest_insert_why_mode_ && uploaded_new) [[unlikely]] ++quest_t5_counts_[kQuestT5WhyUploaded];
  if (hit && (!uploaded || allocation.buffer != slot.buffer || allocation.offset != slot.offset))
    ++quest_t5_counts_[kQuestT5StreamMismatches];
  if (!uploaded) return false;
  // Fill the slot only when the owner's memo now names this key's entry and
  // the upload bound exactly that entry (not a frame-arena fallback copy).
  NativePersistentBufferEntry* entry = resource->persistent_memo_entry;
  if (entry && resource->persistent_memo_epoch == persistent_buffer_epoch_ &&
      entry->buffer == allocation.buffer && entry->offset == allocation.offset) {
    NativePersistentBufferKey memo_key;
    std::memcpy(&memo_key, resource->persistent_memo_key.data(), sizeof(memo_key));
    if (memo_key == key) {
      if (slot.resource != resource.get() || slot.entry != entry || !(slot.key == key)) {
        ++quest_t5_counts_[kQuestT5StreamInserts];
        // The reason, from the slot before it is overwritten (off: one load)
        if (quest_insert_why_mode_) [[unlikely]] QuestInsertWhyNote(slot, resource.get(), key, h, uploaded_new);
      } else if (quest_insert_why_mode_ && hit_but_epoch) [[unlikely]] {
        ++quest_t5_counts_[kQuestT5WhyRefresh];
      }
      slot.resource = resource.get();
      slot.entry = entry;
      slot.key = key;
      slot.buffer = entry->buffer;
      slot.offset = entry->offset;
      slot.epoch = persistent_buffer_epoch_;
      // Stamped only if the entry already carries this submission's and frame's
      // marks (the frame upload map path binds without marking it).
      slot.stamped = entry->last_used_frame == active_texture_frame_ &&
                     entry->last_used_submission >= submission;
      slot.stamp_submission = submission;
      slot.stamp_frame = active_texture_frame_;
    }
  }
  return uploaded;
}
// [r4 end B6]

// [r4 core B3]
template <class NdpV, class NdpT>
auto NDP_R4_HOST::NdpR4Godp(
    const NdpV& v, uint32_t primitive_type, const NdpT& target,
    uint32_t user_pointer_stride, bool primitive_restart_enable, bool prewarm) {
  // N5 L (quest/n5/n5_l.inc): the carrier re-recorded for a lamp chunk takes the N5 pipeline.
  // quest/n1/n1_f2.inc: T4 on a live F2 frame (and O-F2's replay A) takes HdrTap.
  if (!prewarm && n1_f2_cmd_ == v.Addr()) [[unlikely]]
    return quest_r4::NdpR4Cmd<VkPipeline>(v, quest_r4::kNcN1F2, [&] { return true; }, [&](const auto& command) { return N1F2Pipeline(command, primitive_type, target, user_pointer_stride, primitive_restart_enable); });
  if (!prewarm && n5_l_rec_ == v.Addr()) [[unlikely]]
    return quest_r4::NdpR4Cmd<VkPipeline>(v, quest_r4::kNcN5L, [&] { return true; }, [&](const auto& command) { return N5Pipeline(command, primitive_type, target, user_pointer_stride, primitive_restart_enable); });
  // N5 O-SEFT (quest/n5/n5.inc): the sampled sun draw's A / B lookup records its pipeline facts.
  if (n5_seft_capture_ && !prewarm) [[unlikely]]
    return quest_r4::NdpR4CmdOr<VkPipeline>(v, quest_r4::kNcN5Seft, [&] { return true; }, [&](const auto& command) { return N5CapturePipeline(command, primitive_type, target, user_pointer_stride, primitive_restart_enable); }, [&] { const auto side = n5_seft_capture_; n5_seft_capture_ = 0; const VkPipeline captured = NdpR4Godp(v, primitive_type, target, user_pointer_stride, primitive_restart_enable, false); n5_seft_capture_ = side; return captured; });
  // quest/deferred/nd_la.inc: the contribution whose mark was dropped (no stencil
  // test) and / or that takes the early-out variant.
  if (!prewarm && nd_la_contrib_ == v.Addr()) [[unlikely]]
    return quest_r4::NdpR4Cmd<VkPipeline>(v, quest_r4::kNcLa, [&] { return true; }, [&](const auto& command) { return NdLaContributionPipeline(command, primitive_type, target, user_pointer_stride, primitive_restart_enable); });
  // quest/deferred/nd_r4.inc: ps41' in P11 (the relocation variant).
  if (!prewarm && nd_r4_cmd_ == v.Addr()) [[unlikely]]
    return quest_r4::NdpR4Cmd<VkPipeline>(v, quest_r4::kNcPs41Pipe, [&] { return true; }, [&](const auto& command) { return NdR4Ps41Pipeline(command, primitive_type, target, user_pointer_stride, primitive_restart_enable); });
  // quest/deferred/nd_fog.inc: the fog's fold variant (or its warm build).
  if (!prewarm && (nd_fog_cmd_ == v.Addr() || nd_fog_warm_ == v.Addr())) [[unlikely]]
    return quest_r4::NdpR4Cmd<VkPipeline>(v, quest_r4::kNcFog, [&] { return true; }, [&](const auto& command) { return NdFogPipeline(command, primitive_type, target, user_pointer_stride, primitive_restart_enable); });
  // quest/deferred/nd_d5.inc: a reader of the packed alias whose stencil stage was swapped (live) takes the D5
  // variant; on a warm frame the variant is built and today's pipeline returned.
  if (!prewarm && nd_d5_draws_ && quest_r4::NdpR4Cmd<bool>(v, quest_r4::kNcD5Has, [&] { return true; }, [&](const auto& command) { return NdD5HasDraw(&command); })) [[unlikely]]
    return quest_r4::NdpR4Cmd<VkPipeline>(v, quest_r4::kNcD5Pipe, [&] { return true; }, [&](const auto& command) { return NdD5Pipeline(command, primitive_type, target, user_pointer_stride, primitive_restart_enable); });
  // quest/m28/m28_gpu.inc, gta4_quest_m28_light_const; measurement only: a light-family draw takes the
  // constant-colour variant of its pipeline.
  if (!prewarm && m28_light_const_) [[unlikely]] {
    if (const VkPipeline constant = quest_r4::NdpR4Cmd<VkPipeline>(v, quest_r4::kNcM28Light, [&] { return true; }, [&](const auto& command) { return M28ConstLightPipeline(command, primitive_type, target, user_pointer_stride, primitive_restart_enable); }))
      return constant;
  }
  QuestDrawPipelineView view;
  view.state = v.PipeGet();
  view.fixed = &v.Fixed();
  view.memo_signature = v.MemoSig();
  view.quest_identity = v.PipeIdentity();
  view.hint_state = v.HintState();
  view.type = v.Type();
  // The key sits in the command's cold tail: read only while P4b is on (the
  // worker's prewarm never reads the recorder-owned mode), so P4b-0 stays
  // perf-neutral at gta4_quest_lean_pipeline=0.
  if (!prewarm && quest_lean_pipeline_mode_) {
    view.key = v.DrawKey();
    view.lean_eligible = !v.TemporalInstance() && v.TemporalComposite() == 0;
  }
  const VkPipeline pipeline = GetOrCreateDrawPipelineCore(view, primitive_type, target,
                                                          user_pointer_stride,
                                                          primitive_restart_enable, prewarm);
  // R7 v2 A-full S10 (quest/deferred/nd_af_member.inc): this draw's member pipeline.
  if (!prewarm && nd_af_mp_frame_ && pipeline) [[unlikely]] quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcAfMemberPipe, [&] { return true; }, [&](const auto& command) { return NdAfMemberPipelineNote(command, pipeline, primitive_type, target, user_pointer_stride, primitive_restart_enable); });
  // N0 ceiling bit 1024 (quest/nfg/nfg_ceiling.inc): this draw's engagement (null-FS draws / casters).
  if (!prewarm && (nfg_ceiling_bits_ & quest_nfg::kCeilAtlasNullFs)) [[unlikely]] quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcNfg, [&] { return true; }, [&](const auto& command) { return NfgNoteDraw(pipeline, target, command); });
  // quest/nfg/n3_cvars.inc, gta4_quest_n3 bit 1: the atlas caster census.
  if (!prewarm && (n3_bits_.load(std::memory_order_relaxed) & 1u)) [[unlikely]] quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcN3, [&] { return true; }, [&](const auto& command) { return N3NoteCaster(command, target); });
  // quest/deferred/nd_af_oracle.inc, gta4_quest_nd_bda_live: the C1a variant of this
  // pipeline (per eye for the O-C1a oracle) once it is compiled.
  if (!prewarm && nd_geom_live_ && pipeline) [[unlikely]]
    return quest_r4::NdpR4CmdOr<VkPipeline>(v, quest_r4::kNcGeom, [&] { return true; }, [&](const auto& command) { return NdGeomDrawPipeline(command, pipeline, primitive_type, target, user_pointer_stride, primitive_restart_enable); }, [&] { return pipeline; });
  return pipeline;
}
// [r4 end B3]

// [r4 core B1]
template <class NdpV, class NdpE, class NdpCb, class NdpP, class NdpS, class NdpR, class NdpT>
bool NDP_R4_HOST::NdpR4Bcds(
    NdpCb command_buffer, const NdpV& v, NdpE& env, NdpP pipeline,
    uint32_t width, uint32_t height, uint32_t logical_width, uint32_t logical_height,
    NdpS samples, NdpR& resources,
    const NdpT& target) {
  const profile::CpuScope profile_scope(profile::CpuOp::kCommonBindings);
  // quest/cpu/cpu_buckets.inc, level 2: bind > views, constants, shared, vk state.
  QCPU_REC(quest_cpu::kRBind);
  QCPU_REC_SEQ(qcpu_bind, quest_cpu::kRBViews, 2);
  bool qcpu_pipe_changed = false;  // (level >= 1 counters: dyn_after_pipe)

  (void)resources;
  if (!v.Prep().bindings_prepared || v.Prep().failed_texture_mask) {
    TraceNativeRendererEvent("draw-rejected", "reason=required-binding-realization");
    return false;
  }
  // gta4_quest_lean_stats O8: pipeline and views per key.
  if (quest_lean_recorder_mode_) quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcLeanStats, [&] { return true; }, [&](const auto& command) { return QuestLeanStatsOnRecorderBind(command, pipeline, target); });
#if REX_PLATFORM_ANDROID
  quest_stereo::NoteSampledViews(command_buffer, v.Prep().quest_sampled_views.data(),
                                 uint32_t(v.Prep().quest_sampled_views.size()));
  if (v.Pipe() && v.Pipe()->pixel_shader_resource) {
    quest_stereo::NoteDrawShader(command_buffer,
                                 v.Pipe()->pixel_shader_resource->filename.c_str());
  }
#endif
  qcpu_bind.Next(quest_cpu::kRBConstants);
  const VkPipelineLayout draw_pipeline_layout =
      native_descriptor_backend_ == NativeDescriptorBackend::kCached && cached_pipeline_layout_
          ? cached_pipeline_layout_
          : pipeline_layout_;
  if (!pipeline || !draw_pipeline_layout || !v.ShaderState() ||
      !v.ShaderState()->vertex_constants || !v.ShaderState()->pixel_constants ||
      v.ShaderState()->vertex_constants->byte_size != kVertexConstantsSize ||
      v.ShaderState()->pixel_constants->byte_size != kPixelConstantsSize) {
    return false;
  }

  const auto& fixed = v.Fixed();
  const float requested_viewport_x = std::bit_cast<float>(fixed.viewport_bits[0]);
  const float requested_viewport_y = std::bit_cast<float>(fixed.viewport_bits[1]);
  const float requested_viewport_width = std::bit_cast<float>(fixed.viewport_bits[2]);
  const float requested_viewport_height = std::bit_cast<float>(fixed.viewport_bits[3]);
  const float requested_min_depth = std::bit_cast<float>(fixed.viewport_bits[4]);
  const float requested_max_depth = std::bit_cast<float>(fixed.viewport_bits[5]);
  NativeUploadAllocation vertex_constants_allocation;
  NativeUploadAllocation pixel_constants_allocation;
  NativeUploadAllocation shared_constants_allocation;
  const std::vector<uint8_t>* vertex_constants = nullptr;
  const std::vector<uint8_t>* pixel_constants = nullptr;
  if (active_frame_slot_ >= frame_constant_arenas_.size()) return false;
  const auto bind_guest_constants = [&](NativeConstantBufferKind kind, const auto& version,
                                         NativeUploadAllocation& allocation,
                                         const std::vector<uint8_t>*& bytes) {
    const size_t required_size = kind == NativeConstantBufferKind::kVertex ? kVertexConstantsSize : kPixelConstantsSize;
    if (!version || version->byte_size != required_size) return false;
    auto& bindings = frame_constant_arenas_[active_frame_slot_].immutable_bindings;
    uint32_t write_bytes = UINT32_MAX;
    if (REXCVAR_GET(gta4_native_partial_constant_upload) && v.Pipe()) {
      const NativeShader* shader = kind == NativeConstantBufferKind::kVertex
                                       ? v.Pipe()->vertex_shader_resource
                                       : v.Pipe()->pixel_shader_resource;
      // 256-byte steps bound the number of distinct uploads per version.
      write_bytes = NativeConstantUploadPrefix(shader, required_size);
    }
    const auto result = bindings.Bind(kind, version, allocation, bytes,
        [](const auto& v) {
          return profile::CpuCall(profile::CpuOp::kConstantMaterialize,
              [&] { return AuthoritativeConstantState::MaterializeView(v); });
        },
        [&](auto constant_kind, uint64_t identity, std::span<const uint8_t> data,
            size_t reserve_bytes, auto& out) {
          return GetOrCreateFrameConstantBuffer(constant_kind, identity, data, true, out,
                                                reserve_bytes);
        },
        write_bytes,
        kind == NativeConstantBufferKind::kVertex ? v.VsUploadHash()
                                                  : v.PsUploadHash(),
        kind == NativeConstantBufferKind::kVertex ? v.VsUploadBytes()
                                                  : v.PsUploadBytes());
    using Binding = NativeImmutableBindings<NativeUploadAllocation>;
    if (result == Binding::Result::kVersionHit)
      AddNativeGpuProfileCounter(performance::Counter::kConstantVersionHits);
    else if (result == Binding::Result::kContentHit)
      AddNativeGpuProfileCounter(performance::Counter::kConstantContentHits);
    else if (result == Binding::Result::kUploaded)
      AddNativeGpuProfileCounter(performance::Counter::kConstantBindingUploads);
    if (result != Binding::Result::kFailure && REXCVAR_GET(gta4_validate_native_hot_caches)) {
      const auto* original = AuthoritativeConstantState::MaterializeView(version);
      std::vector<uint8_t> expected(original ? original->size() : 0);
      if (original) CopyGuestWordsToHost(expected.data(), original->data(), original->size());
      if (!original || !allocation.mapping || std::memcmp(expected.data(), allocation.mapping, expected.size())) {
        REXLOG_ERROR("gta4-native-hotpath: constant-mismatch kind={} version={}", uint32_t(kind), version->token.revision);
        return false;
      }
    }
    return result != Binding::Result::kFailure;
  };
  // Constants the worker already placed in its ring for this frame: bind their
  // addresses. Temporal draws keep the arena (BindTemporalDraw).
  const bool ring_constants =
      v.RingVsOff() && v.RingPsOff() &&
      v.RingSerial() == recording_ring_serial_ && !target.temporal_shader &&
      worker_ring_valid_.load(std::memory_order_acquire) && worker_constant_ring_.buffer;
  (ring_constants ? g_worker_ring_draws : g_worker_ring_fallbacks)
      .fetch_add(1, std::memory_order_relaxed);
  if (ring_constants) {
    const auto ring_allocation = [&](uint32_t offset, NativeUploadAllocation& allocation) {
      allocation.buffer = worker_constant_ring_.buffer;
      allocation.offset = offset;
      allocation.device_address = worker_constant_ring_.device_address + offset;
      allocation.mapping = worker_constant_ring_.mapping + offset;
      allocation.host_data = allocation.mapping;
    };
    ring_allocation(v.RingVsOff(), vertex_constants_allocation);
    ring_allocation(v.RingPsOff(), pixel_constants_allocation);
    vertex_constants = v.ShaderState()->vertex_constants->materialized.get();
    pixel_constants = v.ShaderState()->pixel_constants->materialized.get();
    // gta4_quest_r11_tap >= 1: the ring banks' exact sizes for the O5 tap (the worker's prefix:
    // WriteWorkerRingConstants).
    if (QcpuTapOn()) [[unlikely]] {
      const bool partial = REXCVAR_GET(gta4_native_partial_constant_upload) && v.Pipe();
      const NativeShader* vs = v.Pipe() ? v.Pipe()->vertex_shader_resource : nullptr;
      const NativeShader* ps = v.Pipe() ? v.Pipe()->pixel_shader_resource : nullptr;
      QcpuTapNoteBank(vertex_constants_allocation.device_address,
                      partial ? NativeConstantUploadPrefix(vs, kVertexConstantsSize) : kVertexConstantsSize);
      QcpuTapNoteBank(pixel_constants_allocation.device_address,
                      partial ? NativeConstantUploadPrefix(ps, kPixelConstantsSize) : kPixelConstantsSize);
    }
    if (REXCVAR_GET(gta4_native_worker_constant_ring_validate)) {
      const bool partial =
          REXCVAR_GET(gta4_native_partial_constant_upload) && v.Pipe();
      const auto check = [&](const std::vector<uint8_t>* source, const NativeShader* shader,
                             size_t bank_size, const uint8_t* ring) {
        const size_t bytes = partial ? NativeConstantUploadPrefix(shader, bank_size) : bank_size;
        if (!source || source->size() < bytes) return false;
        for (size_t offset = 0; offset < bytes; offset += sizeof(uint32_t)) {
          uint32_t guest, host;
          std::memcpy(&guest, source->data() + offset, sizeof(guest));
          std::memcpy(&host, ring + offset, sizeof(host));
          if (__builtin_bswap32(guest) != host) return false;
        }
        return true;
      };
      // gta4_quest_lean 2: a lean expansion's version has no materialized
      // bytes; its ring copy must still be what the producer wrote (XXH3 taken
      // at the copy) and cover the shader's prefix.
      const auto check_version = [&](const ConstantStateVersion& version,
                                     const std::vector<uint8_t>* source,
                                     const NativeShader* shader, size_t bank_size,
                                     const uint8_t* ring) {
        if (!version.quest_lean_host) return check(source, shader, bank_size, ring);
        g_quest_lean3_ring_checked.fetch_add(1, std::memory_order_relaxed);
        const size_t bytes = partial ? NativeConstantUploadPrefix(shader, bank_size) : bank_size;
        const bool ok = version.quest_lean_host == ring && version.quest_lean_host_bytes >= bytes &&
                        (!version.quest_lean_host_hash ||
                         XXH3_64bits(ring, version.quest_lean_host_bytes) ==
                             version.quest_lean_host_hash);
        if (!ok) {
          g_quest_lean3_ring_mismatches.fetch_add(1, std::memory_order_relaxed);
          TitleOptNoteRingValidateMismatch();  // The topt line's v_ring (quest/cpu/title_opt.inc)
        } else {
          QuestLeanNoteRingInflight(version);  // re-hashed after the slot's GPU wait
        }
        return ok;
      };
      const auto* ps = v.PipeGet();
      const bool equal =
          check_version(*v.ShaderState()->vertex_constants, vertex_constants,
                        ps ? ps->vertex_shader_resource : nullptr, kVertexConstantsSize,
                        vertex_constants_allocation.mapping) &&
          check_version(*v.ShaderState()->pixel_constants, pixel_constants,
                        ps ? ps->pixel_shader_resource : nullptr, kPixelConstantsSize,
                        pixel_constants_allocation.mapping);
      g_worker_ring_checked.fetch_add(1, std::memory_order_relaxed);
      if (!equal) g_worker_ring_mismatches.fetch_add(1, std::memory_order_relaxed);
    }
  } else if (!bind_guest_constants(NativeConstantBufferKind::kVertex,
                                   v.ShaderState()->vertex_constants,
                                   vertex_constants_allocation, vertex_constants) ||
             !bind_guest_constants(NativeConstantBufferKind::kPixel,
                                   v.ShaderState()->pixel_constants,
                                   pixel_constants_allocation, pixel_constants)) {
    return false;
  }
  // quest/deferred/nd_sh_held.inc: the census of shadow casters / receivers; a receiver on a frame that keeps the
  // map and a staggered part's caster get a bank copy with the map's / build's c57 / c60..c63, before anything
  // reads the banks (off: one bool).
  if (sh_held_on_) [[unlikely]]
    quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcShHeld, [&] { return true; }, [&](const auto& command) { return ShHeldBind(command, vertex_constants_allocation, pixel_constants_allocation, vertex_constants, pixel_constants, ring_constants, target.temporal_shader); });
  // R0 census: VS c0..c15 of this draw as bound (host floats).
  if (nd_census_frame_)
    quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcVsCensus, [&] { return true; }, [&](const auto& command) { return NdNoteVsConstants(command, vertex_constants_allocation.mapping ? vertex_constants_allocation.mapping : vertex_constants_allocation.host_data); });
  const uint64_t bound_vertex_shader_hash =
      v.Pipe() && v.Pipe()->vertex_shader_resource
          ? v.Pipe()->vertex_shader_resource->hash
          : 0;
  if (native_flight_enabled_.load(std::memory_order_relaxed)) {
    const uint64_t submission = submission_tracker_ ? submission_tracker_->GetCurrentSubmission() : 0;
    gpu_flight::Record("native.draw-pipeline", NativeVulkanHandleIdentity(pipeline), submission,
                       diagnostic_submitted_frame_, diagnostic_command_index_,
                       uint64_t(v.Phase()));
    gpu_flight::Record("native.draw-shaders", NativeVulkanHandleIdentity(pipeline), submission,
                       diagnostic_submitted_frame_, bound_vertex_shader_hash,
                       v.Pipe() && v.Pipe()->pixel_shader_resource
                           ? v.Pipe()->pixel_shader_resource->hash
                           : 0);
  }
  quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcEmission, [&] { return EmissionTraceActive(diagnostic_submitted_frame_); }, [&](const auto& command) {
#include "src/graphics/gta4_native/emission_trace_bind.inc"
  });

  const bool capture_gbuffer_constant_upload =
      ShouldLogDiagnosticFrame(diagnostic_submitted_frame_) &&
      (bound_vertex_shader_hash == 0x4D629CC41AD0FE18ull ||
       bound_vertex_shader_hash == 0x43005295B40E2DB6ull);
  if (capture_gbuffer_constant_upload) {
    static std::mutex gbuffer_constant_artifact_mutex;
    static std::unordered_set<uint64_t> captured_gbuffer_constant_shaders;
    std::lock_guard artifact_lock(gbuffer_constant_artifact_mutex);
    if (!captured_gbuffer_constant_shaders.contains(bound_vertex_shader_hash)) {
      const std::string upload_path = fmt::format(
          "/tmp/gta4-gbuffer-frame{}-cmd{}-vs{:016X}-vertex-constants-host.bin",
          diagnostic_submitted_frame_, diagnostic_command_index_, bound_vertex_shader_hash);
      std::ofstream upload_stream(upload_path, std::ios::binary | std::ios::trunc);
      if (upload_stream) {
        if (vertex_constants_allocation.mapping) {
          upload_stream.write(reinterpret_cast<const char*>(vertex_constants_allocation.mapping),
                              std::streamsize(kVertexConstantsSize));
        } else {
          std::vector<uint8_t> host_constants(kVertexConstantsSize);
          CopyGuestWordsToHost(host_constants.data(), vertex_constants->data(),
                               host_constants.size());
          upload_stream.write(reinterpret_cast<const char*>(host_constants.data()),
                              std::streamsize(host_constants.size()));
        }
      }
      const bool upload_written = upload_stream.good();
      if (upload_written) {
        captured_gbuffer_constant_shaders.insert(bound_vertex_shader_hash);
      }
      REXLOG_WARN(
          "gta4-native-cause: point=gbuffer-constant-upload frame={} cmd={} "
          "draw={:016X} vs={:016X} result={} buffer={} offset={} "
          "device-address={:016X} size={} path={}",
          diagnostic_submitted_frame_, diagnostic_command_index_, diagnostic_draw_id_,
          bound_vertex_shader_hash, upload_written ? "written" : "failed",
          fmt::ptr(vertex_constants_allocation.buffer), vertex_constants_allocation.offset,
          vertex_constants_allocation.device_address, kVertexConstantsSize, upload_path);
    }
  }
  const uint32_t vertex_booleans = v.VsBool();
  const uint32_t pixel_booleans = v.PsBool();
  static const bool trace_cutout_booleans = [] {
    const char* value = std::getenv("REX_GTA4_CUTOUT_BOOLEAN_TRACE");
    return value && value[0] == '1';
  }();
  if (trace_cutout_booleans && bound_vertex_shader_hash == 0x270A32470520C33Dull &&
      v.Pipe()->pixel_shader_resource) {
    static uint32_t cutout_records = 0;  // Renderer-worker-owned, bounded diagnostic.
    const auto& texture = v.Tex(0);
    if (cutout_records < 256 && texture && texture->info.width + 1 == 256 &&
        texture->info.height + 1 == 128 && !texture->mip_levels.empty()) {
      const auto& mip = texture->mip_levels.front();
      if (mip.level == 0 && mip.payload_offset <= texture->payload.size() &&
          mip.payload_size <= texture->payload.size() - mip.payload_offset) {
        const uint64_t base_hash = XXH3_64bits(texture->payload.data() + mip.payload_offset,
                                             mip.payload_size);
        // Selection only: never alter a material or state based on this hash.
        // It is the installed CI_boardwalk2 base-level asset payload.
        if (base_hash == 0xA45D8ED7D4C7AFAFull) {
          ++cutout_records;
          const auto& fixed = v.Fixed();
          REXLOG_INFO("gta4-native-cutout: point=deck-shared-bind record={} frame={} cmd={} "
                      "vs={:016X} ps={:016X} texture={:08X}@{} base-hash={:016X} "
                      "vertex-booleans={:08X} pixel-booleans={:08X} shared={:08X} "
                      "vs-angle-block-enabled={} ps-deferred-alpha-enabled={} "
                      "alpha-test={}:{}:{} alpha-to-mask={:03X} z={}:{}:{} "
                      "blend={}:{}:{} target={:08X}",
                      cutout_records, diagnostic_submitted_frame_, diagnostic_command_index_,
                      bound_vertex_shader_hash, v.Pipe()->pixel_shader_resource->hash,
                      texture->handle, texture->generation, base_hash, vertex_booleans,
                      pixel_booleans, PackNativeShaderBooleans(vertex_booleans, pixel_booleans),
                      (vertex_booleans & 2u) == 0, (pixel_booleans & 2u) != 0,
                      fixed.alpha_test_enable, fixed.alpha_function, fixed.alpha_reference,
                      fixed.alpha_to_mask, fixed.depth_enable, fixed.depth_function,
                      fixed.depth_write_enable, fixed.blend_enable, fixed.source_blend,
                      fixed.destination_blend, v.Pipe()->render_targets[0].handle);
        }
      }
    }
  }
  qcpu_bind.Next(quest_cpu::kRBShared);
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  NativeSharedConstantSemanticKey shared_key{};
  // gta4_quest_compact_shared_key: the compact key is this key with zero index arrays
  // plus the draw's quest_binding_id (equal ids carry equal arrays). The arrays are
  // filled only for the full path.
  // R7 v2 A-full: key, identity and bytes in BuildSharedConstantKey,
  // ResolveSharedIdentity and FillNativeSharedConstants (unchanged).
  const uint32_t compact_mode = REXCVAR_GET(gta4_quest_compact_shared_key);
  bool compact_key = false;
  // gta4_quest_r113 bit 2, quest/cpu/r113_a.inc: the shared block of a draw whose every key input
  // (R113R8Gather: values, or objects the frame's pins keep immutable) equals a draw memoized earlier in this
  // recorded frame and arena generation is that draw's: no key, no identity resolution, no reservation lookup.
  // Check 2 runs the old path for every hit as well and compares (the old answer is used).
  quest_r113a::R8Inputs& r8_in = g_r113a_inputs;  // (recorder scratch: no 384-byte init per bind with the bit off)
  NativeUploadAllocation r8_memo{};
  const int r8_state = (g_r113 & quest_r113::kR8SharedMemo)
      ? quest_r4::NdpR4Cmd<int>(v, quest_r4::kNcR8Memo, [&] { return true; }, [&](const auto& command) { return R113R8Lookup(command, target, width, height, logical_width, logical_height, samples, compact_mode, r8_in, r8_memo); })
      : 0;
  if (r8_state == 2 && !(g_r113_check & quest_r113::kR8SharedMemo)) {
    shared_constants_allocation = r8_memo;
  } else {
    if (!quest_r4::NdpR4SharedKey(v, env, target, width, height, logical_width, logical_height, samples, compact_mode, false, shared_key, compact_key)) {
      return false;
    }


    if (active_frame_slot_ >= frame_constant_arenas_.size()) {
      return false;
    }
    uint64_t shared_identity = 0;
    // The arena's next identity before the resolution -- it moves only when ResolveSharedIdentity
    // inserts a fresh identity (which then has no reservation yet). (the slot was bounds-checked
    // just above)
    const uint64_t r11_next_identity = frame_constant_arenas_[active_frame_slot_].next_shared_identity;
    if (!NdpR4Rsi(v, shared_key, compact_key, compact_mode, shared_identity)) {
      return false;
    }
    // quest/cpu/r11_cuts.inc: bit 2 resolves the identity's reservation through the direct array (a
    // fresh identity: no probe at all); check bit 2 probes as well and compares (the probe's answer
    // wins). Bit 4: a new block is written without compare.
    bool shared_found = false;
    if (g_r11 & quest_r11::kSharedMap) [[unlikely]] {
      const NativeFrameConstantArena& r11_arena = frame_constant_arenas_[active_frame_slot_];
      const bool r11_check_shared = (g_r11_check & quest_r11::kSharedMap) != 0;
      if (r11_arena.next_shared_identity != r11_next_identity) {
        R11Count(quest_r11::kCShFresh);
        if (r11_check_shared) {
          R11Count(quest_r11::kCShChecked);
          if (FindFrameConstantBuffer(NativeConstantBufferKind::kShared, shared_identity, shared_constants_allocation)) {
            R11Count(quest_r11::kCShBad);  // a fresh identity with a reservation: the premise is wrong
            shared_found = true;
          }
        }
      } else if (R11SharedFind(r11_arena, active_frame_slot_, shared_identity, shared_constants_allocation)) {
        R11Count(quest_r11::kCShHits);
        shared_found = true;
        if (r11_check_shared) {
          R11Count(quest_r11::kCShChecked);
          NativeUploadAllocation probe{};
          if (!FindFrameConstantBuffer(NativeConstantBufferKind::kShared, shared_identity, probe)) {
            R11Count(quest_r11::kCShBad);
            shared_found = false;
          } else if (probe.buffer != shared_constants_allocation.buffer ||
                     probe.offset != shared_constants_allocation.offset ||
                     probe.device_address != shared_constants_allocation.device_address ||
                     probe.mapping != shared_constants_allocation.mapping) {
            R11Count(quest_r11::kCShBad);
            shared_constants_allocation = probe;
          }
        }
      } else {
        R11Count(quest_r11::kCShFallback);
        shared_found = FindFrameConstantBuffer(NativeConstantBufferKind::kShared, shared_identity,
                                               shared_constants_allocation);
        if (shared_found)
          R11SharedNote(r11_arena, active_frame_slot_, shared_identity, shared_constants_allocation.offset,
                        sizeof(NativeSharedConstants));
      }
    } else {
      shared_found = FindFrameConstantBuffer(NativeConstantBufferKind::kShared, shared_identity,
                                             shared_constants_allocation);
    }
    if (!shared_found) {
      QCPU_REC_COUNT(quest_cpu::kRcSharedNew, 1);
      NativeSharedConstants shared_constants{};
      NdpR4FillShared(shared_key, v, width, height, logical_width, logical_height, samples, shared_constants);
      // quest/cpu/ucp_canon.inc, gta4_quest_ucp_canon 2: the uploaded plane bytes.
      if (g_ucp_rec_check.load(std::memory_order_relaxed)) [[unlikely]]
        UcpRecNoteShared(shared_constants, v.Fixed());
      const std::span<const uint8_t> shared_bytes(reinterpret_cast<const uint8_t*>(&shared_constants),
                                                  sizeof(shared_constants));
      const bool r11_raw = (g_r11 & quest_r11::kSharedNoCompare) != 0;
      if (r11_raw) R11Count(quest_r11::kCShRaw);
      if (!GetOrCreateFrameConstantBuffer(NativeConstantBufferKind::kShared, shared_identity,
                                          shared_bytes, false, shared_constants_allocation, 0, !r11_raw)) {
        return false;
      }
      if (g_r11 & quest_r11::kSharedMap)
        R11SharedNote(frame_constant_arenas_[active_frame_slot_], active_frame_slot_, shared_identity,
                      shared_constants_allocation.offset, sizeof(NativeSharedConstants));
    }
    if (r8_state == 2) R113R8Verify(r8_in, r8_memo, shared_constants_allocation);  // check 2
    else if (r8_state == 1) R113R8Store(r8_in, shared_constants_allocation);
  }

  static const bool trace_glass_output = [] {
    const char* value = std::getenv("REX_GTA4_GLASS_OUTPUT_TRACE");
    return value && value[0] == '1';
  }();
  if (trace_glass_output && v.Pipe()->pixel_shader_resource &&
      v.Pipe()->pixel_shader_resource->filename.find("glass") != std::string::npos) {
    static std::atomic<uint32_t> glass_output_records{0};
    const uint32_t record = glass_output_records.fetch_add(1, std::memory_order_relaxed);
    if (record < 128) {
      const auto output = NativeColorOutput(shared_key.color_output_info[0]);
      REXLOG_INFO("gta4-native-glass-output: frame={} cmd={} record={} ps={:016X} "
                  "target={:08X} color-info={:08X} exponent={} scale={} alpha-bounds={},{} "
                  "alpha-test={},{},{} blend={},{},{} output-contract=post-coverage-v1 "
                  "shared-buffer={} shared-offset={}",
                  diagnostic_submitted_frame_, diagnostic_command_index_, record,
                  v.Pipe()->pixel_shader_resource->hash,
                  v.Pipe()->render_targets[0].handle,
                  shared_key.color_output_info[0], NativeColorExponent(shared_key.color_output_info[0]),
                  output.scale[0], output.minimum[3], output.maximum[3], fixed.alpha_test_enable,
                  fixed.alpha_function, fixed.alpha_reference, fixed.source_blend,
                  fixed.destination_blend, fixed.blend_operation,
                  fmt::ptr(shared_constants_allocation.buffer), shared_constants_allocation.offset);
    }
  }
  qcpu_bind.Next(quest_cpu::kRBVkState);
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  std::array<VkDescriptorSet, kDescriptorSetCount> draw_descriptor_sets{};
  if (native_descriptor_backend_ == NativeDescriptorBackend::kIndexed) {
    if (v.Prep().descriptor_page >= native_descriptor_pages_.size() ||
        v.Prep().descriptor_copy != active_descriptor_copy_) {
      return false;
    }
    const NativeDescriptorPage& page = native_descriptor_pages_[v.Prep().descriptor_page];
    if (native_descriptor_paging_ && (page.frame_epoch != v.Prep().image_descriptor_epoch ||
        v.Prep().descriptor_page % NativeFrameContextRing::kSlotCount != active_frame_slot_))
      return false;
    StageNativeFlightResource(NativeFlightResourceKind::kDescriptorPool,
                              NativeVulkanHandleIdentity(page.pool));
    draw_descriptor_sets = {page.descriptor_sets[0],
                            descriptor_sets_[active_descriptor_copy_][kNativeMergedStorageSet]};
  } else {
    draw_descriptor_sets = {
        v.Prep().draw_descriptor_sets[0],
        descriptor_sets_[active_descriptor_copy_][kNativeMergedStorageSet]};
  }
  for (VkDescriptorSet descriptor_set : draw_descriptor_sets) {
    if (!descriptor_set) {
      return false;
    }
  }
#if REX_PLATFORM_ANDROID
  if (pipeline_stats_.ready()) pipeline_stats_.Observe(pipeline);
#endif
  if (k1_) [[unlikely]] quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcK1Stats, [&] { return true; }, [&](const auto& command) { return K1NoteDraw(command, pipeline, target); });  // quest/perf/k1_stats.inc
  // quest/cpu/r11_cuts.inc, gta4_quest_r11 bit 1: every pipeline reaching here comes from
  // GetOrCreateDrawPipeline and declares the 7 dynamic states (all_dynamic = true;
  // native_pipeline_recipe.h enforces exactly those for recipe pipelines, the direct path uses the
  // same dynamic_states array); with the bit the cache keeps the dynamic trackers across the bind.
  // Check bit 1: the live state of the command buffer is compared before and after (r11_cuts.inc).
  const bool r11_dyn_check = (g_r11_check & quest_r11::kDynPersist) && !native_draw_state_cache_.deferring();
  if (r11_dyn_check) [[unlikely]] R11CheckDynBefore(command_buffer, native_draw_state_cache_);
  bool r11_dyn_kept = false;
  uint32_t r11_dyn_emitted = 0;
  if (native_draw_state_cache_.UpdatePipeline(NativeVulkanHandleIdentity(pipeline), true,
                                              (g_r11 & quest_r11::kDynPersist) != 0)) {
    profile::CpuCall(profile::CpuOp::kDriverBind, [&] { return dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline); });
    QCPU_REC_COUNT(quest_cpu::kRcPipe, 1);
    qcpu_pipe_changed = true;
    R11Count(quest_r11::kCPipeChanges);
    // (the trackers were kept: a reset leaves the viewport tracker empty)
    r11_dyn_kept = (g_r11 & quest_r11::kDynPersist) && native_draw_state_cache_.last_viewport().has_value();
    if (r11_dyn_kept) R11Count(quest_r11::kCDynKept);
  }
  g_r11_dyn_reemit = r11_dyn_kept;  // the O5 dual-run's old-path re-emission (RecordIndexedPrimitive)
  std::array<uint64_t, kDescriptorSetCount> descriptor_identities{};
  std::transform(draw_descriptor_sets.begin(), draw_descriptor_sets.end(),
                  descriptor_identities.begin(),
                  [](VkDescriptorSet set) { return NativeVulkanHandleIdentity(set); });
  if (native_draw_state_cache_.UpdateDescriptors(
          NativeVulkanHandleIdentity(draw_pipeline_layout), descriptor_identities)) {
    profile::CpuCall(profile::CpuOp::kDriverBind, [&] { return dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                draw_pipeline_layout, 0, kDescriptorSetCount,
                                draw_descriptor_sets.data(), 0, nullptr); });
    QCPU_REC_COUNT(quest_cpu::kRcSets, 1);
  }
  const float viewport_scale_x = logical_width ? float(width) / float(logical_width) : 1.0f;
  const float viewport_scale_y = logical_height ? float(height) / float(logical_height) : 1.0f;
  const NativeViewportSelection viewport_selection = SelectNativeViewport(
      {requested_viewport_x, requested_viewport_y, requested_viewport_width,
       requested_viewport_height, requested_min_depth, requested_max_depth},
      viewport_scale_x, viewport_scale_y, width, height,
      vulkan_provider->vulkan_device()->properties());
  const VkViewport& viewport = viewport_selection.viewport;
  if (native_draw_state_cache_.UpdateViewport(
          {std::bit_cast<uint32_t>(viewport.x), std::bit_cast<uint32_t>(viewport.y),
           std::bit_cast<uint32_t>(viewport.width), std::bit_cast<uint32_t>(viewport.height),
           std::bit_cast<uint32_t>(viewport.minDepth), std::bit_cast<uint32_t>(viewport.maxDepth)})) {
    profile::CpuCall(profile::CpuOp::kDriverDynamic, [&] { return dfn.vkCmdSetViewport(command_buffer, 0, 1, &viewport); });
    QCPU_REC_DYN(qcpu_pipe_changed, 1);
    r11_dyn_emitted += 1;
#if REX_PLATFORM_ANDROID
    // Viewport changes in the flow dump (shadow atlas regions).
    if (quest_stereo::FlowActive())
      quest_stereo::NoteHostPass(command_buffer, fmt::format("vp {:.0f} {:.0f} {:.0f}x{:.0f}", viewport.x,
                                                              viewport.y, viewport.width, viewport.height).c_str());
#endif
  }
  VkRect2D scissor{};
  // GTA IV's XDK setters already intersect the D3D scissor and viewport and
  // write the final PA_SC_WINDOW_SCISSOR rectangle. Replay that authoritative
  // hardware result instead of rebuilding the intersection from API shadows.
  // N5 L: the re-recorded carrier of a lamp chunk takes the chunk's own rect (off: one pointer compare).
  const std::array<int32_t, 4>& raw_scissor = n5_l_rec_ == v.Addr() ? n5_l_rec_scissor_ : fixed.scissor;
  const int32_t logical_left =
      std::clamp(raw_scissor[0], int32_t(0), int32_t(logical_width));
  const int32_t logical_top =
      std::clamp(raw_scissor[1], int32_t(0), int32_t(logical_height));
  const int32_t logical_right =
      std::clamp(raw_scissor[2], logical_left, int32_t(logical_width));
  const int32_t logical_bottom =
      std::clamp(raw_scissor[3], logical_top, int32_t(logical_height));
  const int32_t left = ScaleCoordinateFloor(logical_left, logical_width, width);
  const int32_t top = ScaleCoordinateFloor(logical_top, logical_height, height);
  const int32_t right = ScaleCoordinateCeil(logical_right, logical_width, width);
  const int32_t bottom = ScaleCoordinateCeil(logical_bottom, logical_height, height);
  scissor.offset = {left, top};
  scissor.extent = {uint32_t(right - left), uint32_t(bottom - top)};
  if (viewport_selection.empty || REXCVAR_GET(gta4_native_debug_gpu_attribution) == 1) {
    scissor = {};
  }
  // gta4_quest_nd_tinycap, nd_probe.inc: 1x1 before the cache test.
  if (nd_r7_draw_ == v.Addr()) [[unlikely]] NdR7Scissor(scissor, width, height);
  // quest/deferred/m30_sh_probe.inc, gta4_quest_sh_scissor_probe: 1x1 on a probed atlas draw (off: a null compare).
  if (g_m30sh_scissor_cmd == v.Addr()) [[unlikely]] M30ShScissor(scissor);
  if (native_draw_state_cache_.UpdateScissor(
          {scissor.offset.x, scissor.offset.y, scissor.extent.width, scissor.extent.height})) {
    profile::CpuCall(profile::CpuOp::kDriverDynamic, [&] { return dfn.vkCmdSetScissor(command_buffer, 0, 1, &scissor); });
    QCPU_REC_DYN(qcpu_pipe_changed, 1);
    r11_dyn_emitted += 1;
#if REX_PLATFORM_ANDROID
    if (quest_stereo::FlowActive())
      quest_stereo::NoteHostPass(command_buffer, fmt::format("sc {} {} {}x{}", scissor.offset.x, scissor.offset.y,
                                                              scissor.extent.width, scissor.extent.height).c_str());
#endif
  }
  if ((deterministic_trace_active_ || fire_event_active_) && v.Pipe()) {
    const SurfaceDescriptor& color_target = v.Pipe()->render_targets[0];
    const NativeReflectionTarget* reflection =
        FindNativeReflectionSurface(reflection_resources_, color_target, false);
    if (reflection) {
      const NativeShader* vertex_shader = v.Pipe()->vertex_shader_resource;
      const NativeShader* pixel_shader = v.Pipe()->pixel_shader_resource;
      if (NativeRendererEventTraceEnabled()) {
      TraceNativeRendererEvent(
          "reflection-draw-state",
          fmt::format("target={:08X}/{:08X} family={} role={} logical={}x{} physical={}x{} "
                      "requested-viewport={:.9g},{:.9g},{:.9g},{:.9g},{:.9g},{:.9g} "
                      "effective-viewport={:.9g},{:.9g},{:.9g},{:.9g},{:.9g},{:.9g} "
                      "requested-scissor={}:{},{},{},{} effective-scissor={},{},{}x{} "
                      "vs={:016X}:{} ps={:016X}:{} constants={:016X}/{:016X}",
                      color_target.handle, color_target.address, uint32_t(reflection->family),
                      uint32_t(reflection->role), logical_width, logical_height, width, height,
                      requested_viewport_x, requested_viewport_y, requested_viewport_width,
                      requested_viewport_height, requested_min_depth, requested_max_depth,
                      viewport.x, viewport.y, viewport.width, viewport.height, viewport.minDepth,
                      viewport.maxDepth, fixed.scissor_enable, fixed.scissor[0], fixed.scissor[1],
                      fixed.scissor[2], fixed.scissor[3], scissor.offset.x, scissor.offset.y,
                      scissor.extent.width, scissor.extent.height,
                      vertex_shader ? vertex_shader->hash : 0,
                      vertex_shader ? vertex_shader->filename : std::string{},
                      pixel_shader ? pixel_shader->hash : 0,
                      pixel_shader ? pixel_shader->filename : std::string{},
                      v.VsConstHash(), v.PsConstHash()));
      }
    }
  }
  const float depth_bias_constant =
      std::bit_cast<float>(fixed.depth_bias_bits) * draw_util::kD3D10PolygonOffsetFactorFloat24 *
      float(REXCVAR_GET(gta4_native_depth_bias_constant_scale));
  const float depth_bias_slope = std::bit_cast<float>(fixed.slope_scaled_depth_bias_bits) *
                                 xenos::kPolygonOffsetScaleSubpixelUnit *
                                 NativeResolutionDepthBiasScale(viewport_scale_x, viewport_scale_y) *
                                 float(REXCVAR_GET(gta4_native_depth_bias_slope_scale));
  if (native_draw_state_cache_.UpdateDepthBias(
          {std::bit_cast<uint32_t>(depth_bias_constant), std::bit_cast<uint32_t>(0.0f),
           std::bit_cast<uint32_t>(depth_bias_slope)})) {
    profile::CpuCall(profile::CpuOp::kDriverDynamic, [&] { return dfn.vkCmdSetDepthBias(command_buffer, depth_bias_constant, 0.0f, depth_bias_slope); });
    QCPU_REC_DYN(qcpu_pipe_changed, 1);
    r11_dyn_emitted += 1;
  }
  const NativeStencilMaskRefState front_stencil_mask_ref = {
      fixed.stencil_reference,
      fixed.stencil_mask,
      fixed.stencil_write_mask,
  };
  const NativeStencilMaskRefState back_stencil_mask_ref = {
      fixed.back_stencil_reference,
      fixed.back_stencil_mask,
      fixed.back_stencil_write_mask,
  };
  const NativeStencilMaskRefSelection stencil_mask_ref = SelectNativeStencilMaskRef(
      fixed.two_sided_stencil != 0,
      vulkan_provider->vulkan_device()->properties().separateStencilMaskRef,
      fixed.cull_mode, front_stencil_mask_ref, back_stencil_mask_ref);
  if (fixed.stencil_enable && !stencil_mask_ref.representable) {
    REXLOG_ERROR(
        "gta4-native: draw rejected because two-sided stencil mask/reference state "
        "cannot be represented cull={} front={:02X}/{:02X}/{:02X} "
        "back={:02X}/{:02X}/{:02X}",
        fixed.cull_mode, fixed.stencil_reference, fixed.stencil_mask,
        fixed.stencil_write_mask, fixed.back_stencil_reference,
        fixed.back_stencil_mask, fixed.back_stencil_write_mask);
    return false;
  }
  const NativeStencilMaskRefState& effective_back_stencil =
      stencil_mask_ref.use_separate_faces ? stencil_mask_ref.back : stencil_mask_ref.front;
  if (native_draw_state_cache_.UpdateStencil(
          {stencil_mask_ref.front.reference, stencil_mask_ref.front.compare_mask,
           stencil_mask_ref.front.write_mask, effective_back_stencil.reference,
           effective_back_stencil.compare_mask, effective_back_stencil.write_mask})) {
    QCPU_REC_DYN(qcpu_pipe_changed, stencil_mask_ref.use_separate_faces ? 6 : 3);
    r11_dyn_emitted += stencil_mask_ref.use_separate_faces ? 6 : 3;
    if (stencil_mask_ref.use_separate_faces) {
      profile::CpuCall(profile::CpuOp::kDriverDynamic, [&] { return dfn.vkCmdSetStencilReference(command_buffer, VK_STENCIL_FACE_FRONT_BIT,
                                   stencil_mask_ref.front.reference); });
      profile::CpuCall(profile::CpuOp::kDriverDynamic, [&] { return dfn.vkCmdSetStencilReference(command_buffer, VK_STENCIL_FACE_BACK_BIT,
                                   stencil_mask_ref.back.reference); });
      profile::CpuCall(profile::CpuOp::kDriverDynamic, [&] { return dfn.vkCmdSetStencilCompareMask(command_buffer, VK_STENCIL_FACE_FRONT_BIT,
                                     stencil_mask_ref.front.compare_mask); });
      profile::CpuCall(profile::CpuOp::kDriverDynamic, [&] { return dfn.vkCmdSetStencilCompareMask(command_buffer, VK_STENCIL_FACE_BACK_BIT,
                                     stencil_mask_ref.back.compare_mask); });
      profile::CpuCall(profile::CpuOp::kDriverDynamic, [&] { return dfn.vkCmdSetStencilWriteMask(command_buffer, VK_STENCIL_FACE_FRONT_BIT,
                                   stencil_mask_ref.front.write_mask); });
      profile::CpuCall(profile::CpuOp::kDriverDynamic, [&] { return dfn.vkCmdSetStencilWriteMask(command_buffer, VK_STENCIL_FACE_BACK_BIT,
                                   stencil_mask_ref.back.write_mask); });
    } else {
      profile::CpuCall(profile::CpuOp::kDriverDynamic, [&] { return dfn.vkCmdSetStencilReference(command_buffer, VK_STENCIL_FACE_FRONT_AND_BACK,
                                   stencil_mask_ref.front.reference); });
      profile::CpuCall(profile::CpuOp::kDriverDynamic, [&] { return dfn.vkCmdSetStencilCompareMask(command_buffer, VK_STENCIL_FACE_FRONT_AND_BACK,
                                     stencil_mask_ref.front.compare_mask); });
      profile::CpuCall(profile::CpuOp::kDriverDynamic, [&] { return dfn.vkCmdSetStencilWriteMask(command_buffer, VK_STENCIL_FACE_FRONT_AND_BACK,
                                   stencil_mask_ref.front.write_mask); });
    }
  }
  const NativeBlendConstantSelection blend_constants = SelectNativeBlendConstants(
      fixed.blend_controls, NativeBlendWriteMask(target.color_write_mask, target.color_formats),
      fixed.blend_constants,
      !vulkan_provider->vulkan_device()->properties().portabilitySubset ||
          vulkan_provider->vulkan_device()->properties().constantAlphaColorBlendFactors);
  if (!blend_constants.representable) {
    return false;
  }
  if (native_draw_state_cache_.UpdateBlendConstants(
          std::bit_cast<std::array<uint32_t, 4>>(blend_constants.constants))) {
    profile::CpuCall(profile::CpuOp::kDriverDynamic, [&] { return dfn.vkCmdSetBlendConstants(command_buffer, blend_constants.constants.data()); });
    QCPU_REC_DYN(qcpu_pipe_changed, 1);
    r11_dyn_emitted += 1;
  }
  // quest/cpu/e4_templates.inc, gta4_quest_e4; log only: the bind block as computed.
  if (g_e4_open) [[unlikely]] {
    const uint32_t e4_stencil[6] = {stencil_mask_ref.front.reference, stencil_mask_ref.front.compare_mask,
                                    stencil_mask_ref.front.write_mask, effective_back_stencil.reference,
                                    effective_back_stencil.compare_mask, effective_back_stencil.write_mask};
    E4NoteBind(NativeVulkanHandleIdentity(pipeline), descriptor_identities.data(), kDescriptorSetCount, viewport,
               scissor, depth_bias_constant, depth_bias_slope, e4_stencil, blend_constants.constants.data());
  }
  // quest/cpu/r11_cuts.inc: the calls the kept trackers saved (the old path emitted 7, or 10 with
  // separate stencil faces, after every pipeline change); check bit 1.
  if (r11_dyn_kept)
    R11Count(quest_r11::kCDynSkipped, (stencil_mask_ref.use_separate_faces ? 10u : 7u) - r11_dyn_emitted);
  if (r11_dyn_check) [[unlikely]]
    R11CheckDynAfter(command_buffer, native_draw_state_cache_, diagnostic_submitted_frame_,
                     uint64_t(diagnostic_command_index_));
  quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcFire, [&] { return fire_event_active_; }, [&](const auto& command) {
#include "src/graphics/gta4_native/fire_escape_trace_bind.inc"
  });
  if (phone_lineage_draw_active_ && v.PhoneTrace()) {
    PhoneTraceLog("effective-draw", fmt::format(
        "run={} event={} frame={} cmd={} pipeline={} layout={} viewport={},{},{},{},{},{} "
        "scissor={},{},{},{} stencil-front={},{},{} stencil-back={},{},{} "
        "depth={},{},{} stencil-test={} compare={}/{} color-mask={} bindings={}/{}/{}",
        v.PhoneTrace()->run, v.PhoneTrace()->event,
        diagnostic_submitted_frame_, diagnostic_command_index_, NativeVulkanHandleIdentity(pipeline),
        NativeVulkanHandleIdentity(draw_pipeline_layout), viewport.x, viewport.y, viewport.width,
        viewport.height, viewport.minDepth, viewport.maxDepth, scissor.offset.x, scissor.offset.y,
        scissor.extent.width, scissor.extent.height, stencil_mask_ref.front.reference,
        stencil_mask_ref.front.compare_mask, stencil_mask_ref.front.write_mask,
        effective_back_stencil.reference, effective_back_stencil.compare_mask, effective_back_stencil.write_mask,
        fixed.depth_enable, fixed.depth_function, fixed.depth_write_enable,
        fixed.stencil_enable, fixed.stencil_function, fixed.ccw_stencil_function, target.color_write_mask,
        v.UsedMask(), v.Prep().realized_image_mask, v.Prep().failed_texture_mask));
  }
  if (quest_r4::NdpR4Cmd<uint32_t>(v, quest_r4::kNcTv, [&] { return bool(v.TvTrace()); }, [&](const auto& command) { return TvCommandRole(command); })) TvTraceLog("effective-draw",fmt::format(
      "run={} event={} frame={} cmd={} viewport={},{},{},{},{},{} scissor={},{},{},{} pipeline={} color-mask={} samples={} "
      "stencil={},{},{}:{} depth={},{},{} alpha={},{},{} coverage={}",
      v.TvTrace()->run,v.TvTrace()->event,diagnostic_submitted_frame_,diagnostic_command_index_,
      viewport.x,viewport.y,viewport.width,viewport.height,viewport.minDepth,viewport.maxDepth,
      scissor.offset.x,scissor.offset.y,scissor.extent.width,scissor.extent.height,NativeVulkanHandleIdentity(pipeline),
      target.color_write_mask,uint32_t(target.samples),stencil_mask_ref.front.reference,stencil_mask_ref.front.compare_mask,
      stencil_mask_ref.front.write_mask,fixed.stencil_enable,fixed.depth_enable,fixed.depth_function,fixed.depth_write_enable,
      fixed.alpha_test_enable,fixed.alpha_function,fixed.alpha_reference,fixed.alpha_to_mask));
  NativePushConstants push_constants{};
  push_constants.vertex_constants = vertex_constants_allocation.device_address;
  push_constants.pixel_constants = pixel_constants_allocation.device_address;
  push_constants.shared_constants = shared_constants_allocation.device_address;
  if (g_e4_open) [[unlikely]]  // quest/cpu/e4_templates.inc; log only: addresses + bank content
    quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcE4Consts, [&] { return true; }, [&](const auto& command) { return E4NoteConsts(command, vertex_constants, pixel_constants, vertex_constants_allocation, pixel_constants_allocation, shared_constants_allocation); });
  // gta4_quest_nd_light, quest/deferred/nd_capture.inc: a light-role draw as
  // bound (bank addresses and copies, textures, fixed state); committed after
  // the draw only when it was recorded.
  if (nd_light_frame_ && v.LightRole() != LightPassRole::kNone) [[unlikely]] {
    const float nd_viewport[4] = {requested_viewport_x, requested_viewport_y,
                                  requested_viewport_width, requested_viewport_height};
    quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcLightCapture, [&] { return true; }, [&](const auto& command) { return NdLightCaptureBind( command, target, vertex_constants_allocation.device_address, pixel_constants_allocation.device_address, shared_constants_allocation.device_address, vertex_constants && vertex_constants->size() >= kVertexConstantsSize ? vertex_constants->data() : nullptr, pixel_constants && pixel_constants->size() >= kPixelConstantsSize ? pixel_constants->data() : nullptr, vertex_constants_allocation.mapping ? vertex_constants_allocation.mapping : vertex_constants_allocation.host_data, pixel_constants_allocation.mapping ? pixel_constants_allocation.mapping : pixel_constants_allocation.host_data, nd_viewport, logical_width, logical_height, width, height, shared_key.color_output_info[0], (shared_key.color_output_mask & 1u) != 0, viewport, viewport_selection.empty, uint32_t(samples), shared_key.sampler_lod_bias_bits.data(), ring_constants); });
  }
  if (target.temporal_shader) {
    if (!quest_r4::NdpR4Cmd<bool>(v, quest_r4::kNcTemporal, [&] { return true; }, [&](const auto& command) { return BindTemporalDraw(command_buffer, command, target, draw_pipeline_layout, vertex_constants_allocation, pixel_constants_allocation, shared_constants_allocation); })) return false;
    native_draw_state_cache_.Reset(); ubo_bound_layout_ = VK_NULL_HANDLE;
  } else if (native_draw_state_cache_.UpdatePushConstants(
          NativeVulkanHandleIdentity(draw_pipeline_layout),
          {push_constants.vertex_constants, push_constants.pixel_constants,
           push_constants.shared_constants})) {
    profile::CpuCall(profile::CpuOp::kDriverDynamic, [&] { return dfn.vkCmdPushConstants(command_buffer, draw_pipeline_layout,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(push_constants), &push_constants); });
    QCPU_REC_COUNT(quest_cpu::kRcPush, 1);
  }
#if REX_PLATFORM_ANDROID
  // Flow dump: the pixel constants of deferred-light draws (full bank for the
  // frame's first one, then only registers that differ).
  if (quest_stereo::FlowActive() && v.Pipe() &&
      v.Pipe()->pixel_shader_resource &&
      v.Pipe()->pixel_shader_resource->filename.find("deferred_lighting_ps") !=
          std::string::npos) {
    // Per-light parameters are not in the pixel bank (identical for every
    // light): dump the vertex bank.
    const uint8_t* bank = vertex_constants_allocation.mapping ? vertex_constants_allocation.mapping
                                                              : vertex_constants_allocation.host_data;
    static thread_local std::vector<float> first;
    static thread_local uint64_t first_frame = UINT64_MAX;
    if (bank) {
      const float* f = reinterpret_cast<const float*>(bank);
      const size_t n = kVertexConstantsSize / sizeof(float);
      std::string text = "lightc " + v.Pipe()->pixel_shader_resource->filename;
      {
        const auto& ff = v.Fixed();
        const auto* vs = v.Pipe()->vertex_shader_resource;
        text += fmt::format(" pshash={:016X} vshash={:016X}",
                            v.Pipe()->pixel_shader_resource->hash, vs ? vs->hash : 0);
        text += fmt::format(" vs={} depth={}/{}/w{} cull={} stencil={} f{} ref{} mask{:X} blend={}",
                            vs ? vs->filename : std::string("-"), ff.depth_enable, ff.depth_function,
                            ff.depth_write_enable, ff.cull_mode, ff.stencil_enable,
                            ff.stencil_function, ff.stencil_reference, ff.stencil_mask,
                            ff.blend_enable);
      }
      const bool full = first_frame != diagnostic_submitted_frame_;
      if (full) {
        first.assign(f, f + n);
        first_frame = diagnostic_submitted_frame_;
      }
      for (size_t r = 0; r < n / 4; ++r) {
        if (!full && std::memcmp(&first[r * 4], f + r * 4, 16) == 0) continue;
        text += fmt::format(" c{}=({:.3g},{:.3g},{:.3g},{:.3g})", r, f[r * 4], f[r * 4 + 1],
                            f[r * 4 + 2], f[r * 4 + 3]);
      }
      quest_stereo::NoteHostPass(command_buffer, text.c_str());
    }
  }
#endif
  if (!target.temporal_shader && !BindUboConstantBanks(command_buffer, draw_pipeline_layout,
                                                       vertex_constants_allocation,
                                                       pixel_constants_allocation,
                                                       shared_constants_allocation)) {
    return false;
  }
  quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcBulb, [&] { return bulb_trace_frame_; }, [&](const auto& command) {
#include "src/graphics/gta4_native/bulb_appearance_bind.inc"
  });
  return true;
}
// [r4 end B1]

// [r4 core B2]
template <class NdpV, class NdpE, class NdpCb, class NdpT, class NdpR>
bool NDP_R4_HOST::NdpR4Rip(NdpCb command_buffer,
                                                      const NdpV& v, NdpE& env, uint32_t width,
                                                      uint32_t height,
                                                      const NdpT& target,
                                                      NdpR& resources) {
  const profile::CpuScope profile_scope(profile::CpuOp::kIndexed);
  // quest/cpu/cpu_buckets.inc, level 2: rip > pipeline, bind, streams, draw.
  // (RC-0 A0: one base for the four sites -- a native recorded inside the carrier block books under rip_ndp,
  // c_ndp's child; every other RIP under rip, c_idx's child)
  const uint8_t qcpu_rb = g_ndp_in_carrier ? quest_cpu::kRRipNdp : quest_cpu::kRRip;
  QCPU_REC(qcpu_rb);  // [rc~] QCPU_REC(quest_cpu::kRRip);
  QCPU_REC_SEQ(qcpu_rip, uint8_t(qcpu_rb + 1), 2);  // [rc~] QCPU_REC_SEQ(qcpu_rip, quest_cpu::kRRipPipeline, 2);
  if (quest_r4::NdpR4Cmd<bool>(v, quest_r4::kNcDebugDrop, [&] { return g_quest_debug_draw.drop_active; }, [&](const auto& command) { return QuestDebugDropsDraw(command); })) return true;
  // nd_probe.inc, gta4_quest_nd_run_probe: a run member is not recorded.
  if (nd_e9_skip_ == v.Addr()) [[unlikely]] return NdE9SkipDraw();

  auto fail = [&v, &target](const char* reason) {
    static std::atomic<uint64_t> failure_count{0};
    const uint64_t count = NextNativeTraceDiagnosticCount(failure_count);
    if (count <= 24 || !(count % 1024)) {
      REXLOG_WARN(
          "gta4-native-diag: draw-indexed failure #{} reason={} snapshot={} index={} "
          "pipeline-state={} target={}x{} presenter={}",
          count, reason, v.Snapshot().size(), v.IndexBuffer() ? "yes" : "no",
          v.Pipe() ? "yes" : "no", target.width, target.height,
          target.uses_presenter);
    }
    return false;
  };

  if (!v.Pipe() || !v.IndexBuffer() || !v.ShaderState()) {
    return fail("command-state-or-index");
  }
  DrawIndexedPrimitiveCommand draw{};
  v.DrawArgs(draw);
  if (indexed_merge_count_override_) draw.index_count = indexed_merge_count_override_;
  if (!draw.index_count) {
    return fail("zero-index-count");
  }

  const bool index32 = (v.IndexBuffer()->flags & kIndex32Flag) != 0;
  const VkPrimitiveTopology topology = ConvertPrimitiveTopology(draw.primitive_type);
  const bool strip = topology == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP ||
                     topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP ||
                     topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
  const bool guest_restart_enabled = draw.primitive_restart_enabled && strip &&
                                     (index32 || draw.primitive_restart_index <= UINT16_MAX);

  VkPipeline pipeline =
      NdpR4Godp(v, draw.primitive_type, target, 0, guest_restart_enabled);
  if (!pipeline) {
    return fail("pipeline");
  }
  // quest/cpu/e4_templates.inc, gta4_quest_e4; log only: this draw's record opens.
  if (g_e4) [[unlikely]] quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcE4Begin, [&] { return true; }, [&](const auto& command) { return E4BeginDraw(command.quest_draw_key, draw.primitive_type, guest_restart_enabled, width, height, target, active_frame_slot_, diagnostic_submitted_frame_, command); });
  const E4Scope e4_scope{g_e4};  // (closes the record on every return)
  // R7 v2 A-full (nd_af_member.inc NdAfLeanBegin, gta4_quest_nd_runs_lean bit 16): an expected live-run member defers its binds until this function returns (off: one bool).
  struct NdAfLeanScope { NDP_R4_HOST* owner; ~NdAfLeanScope() { if (owner) [[unlikely]] owner->NdAfLeanEnd(); } } nd_af_lean_scope{nd_af_live_open_ && !target.temporal_shader && quest_r4::NdpR4Cmd<bool>(v, quest_r4::kNcAfLean, [&] { return true; }, [&](const auto& command) { return NdAfLeanBegin(command); }) ? this : nullptr};  // (BindTemporalDraw binds directly and resets the cache)
  // quest/cpu/p5_side.inc, gta4_quest_p5_check bit 1; log only: the admission census.
  if (g_p5_census) [[unlikely]] {
    const bool ring_ok = v.RingVsOff() && v.RingPsOff() &&
                         v.RingSerial() == recording_ring_serial_ && !target.temporal_shader &&
                         worker_ring_valid_.load(std::memory_order_acquire) && worker_constant_ring_.buffer;
    const bool oracle_ptr = v.Addr() == nd_la_contrib_ || v.Addr() == nd_r4_cmd_ || v.Addr() == nd_fog_cmd_ ||
                            v.Addr() == nd_fog_warm_ || v.Addr() == nd_r7_draw_ || v.Addr() == nd_cull_draw_ ||
                            v.Addr() == nd_gc_ind_ || v.Addr() == nd_e9_skip_;
    quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcP5, [&] { return true; }, [&](const auto& command) { return P5Census(command, target, NdIsPs41(command), nd_af_lean_scope.owner != nullptr, indexed_merge_count_override_ != 0, ring_ok, oracle_ptr); });
  }
  qcpu_rip.Next(uint8_t(qcpu_rb + 2));  // R11  // [rc~] qcpu_rip.Next(quest_cpu::kRRipBind);  // R11
  if (!NdpR4Bcds(command_buffer, v, env, pipeline, width, height, target.logical_width, target.logical_height, target.samples, resources, target)) {
    return fail("common-state");
  }
  qcpu_rip.Next(uint8_t(qcpu_rb + 3));  // R11  // [rc~] qcpu_rip.Next(quest_cpu::kRRipStreams);  // R11

  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  // gta4_quest_nd_geom_probe, nd_probe.inc: binding 15 -> zero buffer.
  const VkBuffer upload_buffer = nd_r7_draw_ == v.Addr() ? NdR7DefaultVertexBuffer(upload_buffer_.buffer)
                                                         : upload_buffer_.buffer;
  const VkDeviceSize default_vertex_offset = 0;
  profile::CpuCall(profile::CpuOp::kDriverBind, [&] { return BindNativeVertexBuffer(command_buffer, kDefaultVertexBinding, upload_buffer, default_vertex_offset); });
  std::array<bool, kVertexStreamCount> required_streams{};
  // GetRequiredVertexStreams, from the worker's hint.
  if (!quest_r4::NdpR4RequiredStreams(v, env, required_streams)) {
    return fail("vertex-input-layout");
  }
  for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
    if (!required_streams[stream]) {
      continue;
    }
    const auto& stream_state = v.Pipe()->vertex_streams[stream];
    const auto& resource = v.VertexBuffer(stream);
    if (!stream_state.stride || !resource || stream_state.offset >= resource->payload.size()) {
      static std::atomic<uint64_t> stream_rejection_count{0};
      const uint64_t count = NextNativeTraceDiagnosticCount(stream_rejection_count);
      if (count <= 64 || !(count % 1024)) {
        REXLOG_WARN(
            "gta4-native-diag: vertex stream reject #{} indexed=true stream={} "
            "state-handle={:08X} snapshot-handle={:08X} stride={} offset={} "
            "resource={} resource-size={}",
            count, stream, stream_state.buffer,
            LoadGuestWord(v.Snapshot(), kStreamBufferBase + stream * sizeof(uint32_t)),
            stream_state.stride, stream_state.offset, resource ? "yes" : "no",
            resource ? resource->payload.size() : 0);
      }
      return fail("vertex-stream-resource");
    }
    NativeUploadAllocation stream_allocation;
    // UploadBufferResource behind the stream table.
    if (!NdpR4Quvs(command_buffer, v, stream, resources, stream_allocation)) {
      return fail("vertex-stream-upload");
    }
    const VkDeviceSize stream_offset = stream_allocation.offset + stream_state.offset;
    profile::CpuCall(profile::CpuOp::kDriverBind, [&] { return BindNativeVertexBuffer(command_buffer, stream, stream_allocation.buffer, stream_offset); });
    if (g_e4_open) [[unlikely]] E4NoteStream(stream, stream_allocation.buffer, stream_offset, stream_state.stride, stream_state.offset);
  }

  const uint64_t element_size = index32 ? sizeof(uint32_t) : sizeof(uint16_t);
  const uint64_t index_end = uint64_t(draw.start_index) + uint64_t(draw.index_count);
  const uint64_t required_size = index_end * element_size;
  if (required_size > v.IndexBuffer()->payload.size()) {
    return fail("index-bounds");
  }
  NativeUploadAllocation index_allocation;
  if (draw.primitive_type == uint32_t(xenos::PrimitiveType::kTriangleFan)) {
    auto& host = index32 ? v.IndexBuffer()->host_index32_payload
                         : v.IndexBuffer()->host_index16_payload;
    if (host.empty()) {
      host.resize(v.IndexBuffer()->payload.size());
      CopyGuestIndicesToHost(host.data(), v.IndexBuffer()->payload.data(), host.size(), index32);
    }
    // The original fan is a CPU input, not a second GPU index buffer.
    index_allocation.host_data = host.data();
  } else if (!UploadBufferResource(v.IndexBuffer(), command_buffer, true, index32, nullptr, 0,
                                   resources, index_allocation)) {
    return fail("index-upload");
  }

  NativeUploadAllocation quad_list_indices;
  NativeUploadAllocation primitive_restart_indices;
  std::shared_ptr<const std::vector<uint8_t>> fan_indices;
  const uint8_t* selected_index_bytes =
      index_allocation.host_data + size_t(draw.start_index) * size_t(element_size);
  uint32_t host_index_count = draw.index_count;
  uint32_t host_start_index = draw.start_index;
  VkBuffer host_index_buffer = index_allocation.buffer;
  VkDeviceSize host_index_offset = index_allocation.offset;
  if (draw.primitive_type == uint32_t(xenos::PrimitiveType::kTriangleFan)) {
    const NativeTriangleFanKey fan_key{draw.start_index, draw.index_count,
        draw.primitive_restart_index, index32, guest_restart_enabled};
    const auto& source = index32 ? v.IndexBuffer()->host_index32_payload
                                : v.IndexBuffer()->host_index16_payload;
    fan_indices = v.IndexBuffer()->triangle_fan_cache.Get(
        source, fan_key, xenos::kVertexIndexMask);
    if (!fan_indices) return fail("triangle-fan-index-range");
    if (fan_indices->empty()) return true; // No complete primitive, not a failed draw.
    NativePersistentBufferKey key{};
    key.generation = v.IndexBuffer()->generation;
    key.kind = index32 ? NativePersistentBufferKind::kTriangleFan32
                       : NativePersistentBufferKind::kTriangleFan16;
    key.stream_offset = draw.start_index;
    key.stride = draw.index_count;
    key.declaration_hash = (uint64_t(guest_restart_enabled) << 32) | draw.primitive_restart_index;
    key.shader_hash = xenos::kVertexIndexMask;
    NativeUploadAllocation fan_allocation{};
    const bool mapped_backend = vulkan_provider->vulkan_device()->properties().driverID == VK_DRIVER_ID_MOLTENVK;
    if (!mapped_backend || !GetOrCreatePersistentBuffer(command_buffer, v.IndexBuffer(),
        key, fan_indices->data(), VkDeviceSize(fan_indices->size()), NativeUploadKind::kIndex,
        fan_allocation)) {
      if (!AllocateUpload(fan_indices->size(), size_t(element_size), fan_allocation,
                          NativeUploadKind::kIndex)) return fail("triangle-fan-upload");
      std::memcpy(fan_allocation.mapping, fan_indices->data(), fan_indices->size());
    }
    host_index_count = uint32_t(fan_indices->size() / element_size);
    selected_index_bytes = fan_indices->data();
    host_start_index = 0;
    host_index_buffer = fan_allocation.buffer;
    host_index_offset = fan_allocation.offset;
  } else if (draw.primitive_type == uint32_t(xenos::PrimitiveType::kQuadList)) {
    if (draw.index_count % 4) {
      return fail("quad-list-count");
    }
    host_index_count = GetQuadListTriangleListIndexCount(draw.index_count);
    const VkDeviceSize expanded_size = VkDeviceSize(host_index_count) * element_size;
    if (!host_index_count || !AllocateUpload(expanded_size, size_t(element_size), quad_list_indices,
                                             NativeUploadKind::kIndex)) {
      return fail("quad-list-upload-allocation");
    }
    if (index32) {
      const uint32_t* source = reinterpret_cast<const uint32_t*>(selected_index_bytes);
      uint32_t* destination = reinterpret_cast<uint32_t*>(quad_list_indices.mapping);
      for (uint32_t quad = 0; quad < draw.index_count / 4; ++quad) {
        const uint32_t* vertices = source + quad * 4;
        *(destination++) = vertices[0];
        *(destination++) = vertices[1];
        *(destination++) = vertices[2];
        *(destination++) = vertices[0];
        *(destination++) = vertices[2];
        *(destination++) = vertices[3];
      }
    } else {
      const uint16_t* source = reinterpret_cast<const uint16_t*>(selected_index_bytes);
      uint16_t* destination = reinterpret_cast<uint16_t*>(quad_list_indices.mapping);
      for (uint32_t quad = 0; quad < draw.index_count / 4; ++quad) {
        const uint16_t* vertices = source + quad * 4;
        *(destination++) = vertices[0];
        *(destination++) = vertices[1];
        *(destination++) = vertices[2];
        *(destination++) = vertices[0];
        *(destination++) = vertices[2];
        *(destination++) = vertices[3];
      }
    }
    selected_index_bytes = quad_list_indices.mapping;
    host_start_index = 0;
    host_index_buffer = quad_list_indices.buffer;
    host_index_offset = quad_list_indices.offset;
  }
  // Opaque, depth-resolved triangle lists render the same image in any
  // triangle order: draw them from a copy ordered for the vertex cache.
  if (draw.primitive_type == uint32_t(xenos::PrimitiveType::kTriangleList) &&
      !guest_restart_enabled && host_start_index == draw.start_index &&
      host_index_count >= 96 && host_index_count % 3 == 0 &&
      REXCVAR_GET(gta4_native_vertex_cache_order)) {
    const auto& fixed = v.Fixed();
    const bool monotonic_depth = fixed.depth_enable &&
        (fixed.depth_function == 1 || fixed.depth_function == 3 || fixed.depth_function == 4 ||
         fixed.depth_function == 6);
    // Stencil is order-independent when this draw cannot read its own
    // writes: no writes at all, or a constant written under an ALWAYS test
    // only where the fragment also passed depth (Xenos ops: 0 keep, 1 zero,
    // 2 replace; function 7 always).
    const auto constant_write = [](uint32_t fail, uint32_t depth_fail, uint32_t pass) {
      return fail == 0 && depth_fail == 0 && pass <= 2;
    };
    const bool stencil_ok =
        !fixed.stencil_enable || !(fixed.stencil_write_mask & 0xFFu) ||
        (fixed.stencil_function == 7 &&
         constant_write(fixed.stencil_fail, fixed.stencil_depth_fail, fixed.stencil_pass) &&
         (!fixed.two_sided_stencil ||
          (fixed.ccw_stencil_function == 7 &&
           constant_write(fixed.ccw_stencil_fail, fixed.ccw_stencil_depth_fail,
                          fixed.ccw_stencil_pass))));
    const bool order_independent =
        monotonic_depth && stencil_ok &&
        (fixed.depth_write_enable || !fixed.color_write_mask) &&
        !NativeBlendEnableMask(fixed.blend_controls, 0xFu);
    ++g_vertex_cache_draws[order_independent ? 1 : 0];
    g_vertex_cache_indices[order_independent ? 1 : 0] += host_index_count;
    if (order_independent) {
      auto& ranges = v.IndexBuffer()->vertex_cache_ranges;
      const uint64_t range_key = uint64_t(draw.start_index) << 32 | draw.index_count;
      auto found = ranges.find(range_key);
      if (found == ranges.end()) {
        auto range = std::make_shared<NativeVertexCacheRange>();
        if (NativeVertexCacheOptimizer::Get().Enqueue(range, selected_index_bytes,
                                                      host_index_count, index32)) {
          found = ranges.emplace(range_key, std::move(range)).first;
        }
      }
      const std::vector<uint8_t>* reordered =
          found != ranges.end() &&
                  found->second->state.load(std::memory_order_acquire) ==
                      NativeVertexCacheRange::kReady
              ? &found->second->indices
              : nullptr;
      if (reordered) {
        NativePersistentBufferKey key{};
        key.generation = v.IndexBuffer()->generation;
        key.kind = index32 ? NativePersistentBufferKind::kVertexCacheIndex32
                           : NativePersistentBufferKind::kVertexCacheIndex16;
        key.stream_offset = draw.start_index;
        key.stride = draw.index_count;
        NativeUploadAllocation reordered_allocation{};
        // The range keeps its own memo: through the index buffer's memo the
        // reordered copy and the plain index buffer evicted each other on
        // every draw, sending both to the persistent map.
        NativeVertexCacheRange& range = *found->second;
        bool reordered_ready = false;
        if (range.persistent_entry && range.persistent_epoch == persistent_buffer_epoch_ &&
            REXCVAR_GET(gta4_native_upload_memo_first)) {
          auto& entry = *static_cast<NativePersistentBufferEntry*>(range.persistent_entry);
          TouchPersistentEntry(entry);
          reordered_allocation.buffer = entry.buffer;
          reordered_allocation.offset = entry.offset;
          reordered_ready = true;
        } else if (GetOrCreatePersistentBuffer(command_buffer, v.IndexBuffer(), key,
                                               reordered->data(), VkDeviceSize(reordered->size()),
                                               NativeUploadKind::kIndex, reordered_allocation)) {
          // Both the hit and the insertion leave the owner's memo on this key.
          range.persistent_entry = v.IndexBuffer()->persistent_memo_entry;
          range.persistent_epoch = v.IndexBuffer()->persistent_memo_epoch;
          reordered_ready = true;
        }
        if (reordered_ready) {
          selected_index_bytes = reordered->data();
          g_vertex_cache_reordered_draws.fetch_add(1, std::memory_order_relaxed);
          host_start_index = 0;
          host_index_buffer = reordered_allocation.buffer;
          host_index_offset = reordered_allocation.offset;
        }
      }
    }
  }
  if (guest_restart_enabled && draw.primitive_type != uint32_t(xenos::PrimitiveType::kTriangleFan)) {
    const VkDeviceSize restart_size = VkDeviceSize(host_index_count) * element_size;
    if (!AllocateUpload(restart_size, size_t(element_size), primitive_restart_indices,
                        NativeUploadKind::kIndex)) {
      return fail("primitive-restart-upload-allocation");
    }
    if (index32) {
      const uint32_t* source = reinterpret_cast<const uint32_t*>(selected_index_bytes);
      uint32_t* destination = reinterpret_cast<uint32_t*>(primitive_restart_indices.mapping);
      for (uint32_t index = 0; index < host_index_count; ++index) {
        const uint32_t value = source[index];
        destination[index] =
            (value & xenos::kVertexIndexMask) == draw.primitive_restart_index ? UINT32_MAX : value;
      }
    } else {
      const uint16_t* source = reinterpret_cast<const uint16_t*>(selected_index_bytes);
      uint16_t* destination = reinterpret_cast<uint16_t*>(primitive_restart_indices.mapping);
      const uint16_t guest_restart_index = uint16_t(draw.primitive_restart_index);
      for (uint32_t index = 0; index < host_index_count; ++index) {
        destination[index] = source[index] == guest_restart_index ? UINT16_MAX : source[index];
      }
    }
    selected_index_bytes = primitive_restart_indices.mapping;
    host_start_index = 0;
    host_index_buffer = primitive_restart_indices.buffer;
    host_index_offset = primitive_restart_indices.offset;
  }
  const bool collect_indexed_diagnostics =
      CachedDiagnosticsEnabled(rex::diagnostics::Category::kNativeTrace) ||
      (CachedDiagnosticsEnabled(rex::diagnostics::Category::kTransition) &&
       transition::IsEnabled() && transition::ActiveTransitionId());
  if (collect_indexed_diagnostics) {
    uint32_t minimum_index = UINT32_MAX;
    uint32_t maximum_index = 0;
    for (uint32_t index = 0; index < host_index_count; ++index) {
      const uint32_t value = index32
                                 ? reinterpret_cast<const uint32_t*>(selected_index_bytes)[index]
                                 : reinterpret_cast<const uint16_t*>(selected_index_bytes)[index];
      if (guest_restart_enabled && value == (index32 ? UINT32_MAX : UINT16_MAX)) {
        continue;
      }
      minimum_index = std::min(minimum_index, value);
      maximum_index = std::max(maximum_index, value);
    }
    if (minimum_index == UINT32_MAX) {
      minimum_index = 0;
      maximum_index = 0;
    }

    bool vertex_range_invalid = false;
    std::string stream_summary;
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
      if (!required_streams[stream]) {
        continue;
      }
      const auto& stream_state = v.Pipe()->vertex_streams[stream];
      const auto& resource = v.VertexBuffer(stream);
      const int64_t first_vertex = int64_t(minimum_index) + int64_t(draw.base_vertex);
      const int64_t last_vertex = int64_t(maximum_index) + int64_t(draw.base_vertex);
      const int64_t byte_begin =
          int64_t(stream_state.offset) + first_vertex * int64_t(stream_state.stride);
      const int64_t byte_end =
          int64_t(stream_state.offset) + (last_vertex + 1) * int64_t(stream_state.stride);
      const bool range_valid = first_vertex >= 0 && last_vertex >= first_vertex &&
                               byte_begin >= 0 && byte_end >= byte_begin && resource &&
                               uint64_t(byte_end) <= uint64_t(resource->payload.size());
      vertex_range_invalid |= !range_valid;
      stream_summary += fmt::format(
          "{}s{}[handle={:08X} flags={:08X} address={:08X} size={} offset={} stride={} "
          "bytes={}..{} valid={}]",
          stream_summary.empty() ? "" : " ", stream, resource ? resource->handle : 0,
          resource ? resource->flags : 0, resource ? resource->guest_address : 0,
          resource ? resource->payload.size() : 0, stream_state.offset, stream_state.stride,
          byte_begin, byte_end, range_valid);
    }
    if (diagnostic_draw_id_ && transition::IsEnabled() && transition::ActiveTransitionId()) {
      transition::Record(transition::EventSource::kRenderer, transition::EventType::kVertexRange,
                         0x82A3E348, draw.caller, diagnostic_submitted_frame_,
                         vertex_range_invalid ? transition::kFlagError : transition::kFlagNone,
                         diagnostic_draw_id_, (uint64_t(minimum_index) << 32) | maximum_index,
                         static_cast<uint64_t>(static_cast<int64_t>(draw.base_vertex)));
    }

    const auto& declaration = v.Pipe()->vertex_declaration_resource;
    const bool skinned_layout =
        declaration && (declaration->maximum_stream != 0 ||
                        std::any_of(declaration->elements.begin(), declaration->elements.end(),
                                    [](const VertexElement& element) {
                                      return element.usage == 1 || element.usage == 2;
                                    }));
    const uint64_t vertex_shader_hash = v.Pipe()->vertex_shader_resource
                                            ? v.Pipe()->vertex_shader_resource->hash
                                            : 0;
    bool log_unique_layout = false;
    if (skinned_layout) {
      const std::array<uint64_t, 2> key_data = {declaration->content_hash, vertex_shader_hash};
      const uint64_t key = XXH3_64bits(key_data.data(), sizeof(key_data));
      static std::mutex indexed_vertex_diagnostic_mutex;
      static std::unordered_set<uint64_t> logged_indexed_vertex_layouts;
      std::lock_guard lock(indexed_vertex_diagnostic_mutex);
      if (logged_indexed_vertex_layouts.size() < 256) {
        log_unique_layout = logged_indexed_vertex_layouts.insert(key).second;
      }
    }

    bool log_invalid_range = false;
    if (vertex_range_invalid) {
      static std::atomic<uint64_t> invalid_vertex_range_count{0};
      log_invalid_range = NextNativeTraceDiagnosticCount(invalid_vertex_range_count) <= 64;
    }
    const bool log_gbuffer_geometry =
        ShouldLogDiagnosticFrame(diagnostic_submitted_frame_) &&
        v.Pipe()->render_targets[0].handle == 0x40226720;
    if (log_unique_layout || log_invalid_range || log_gbuffer_geometry) {
      static std::atomic<uint64_t> indexed_vertex_diagnostic_count{0};
      const uint64_t count = NextNativeTraceDiagnosticCount(indexed_vertex_diagnostic_count);
      std::string shader_inputs_summary;
      if (v.Pipe()->vertex_shader_resource) {
        for (const NativeVertexInput& input :
             v.Pipe()->vertex_shader_resource->vertex_inputs) {
          shader_inputs_summary +=
              fmt::format("{}l{}:{}/{}", shader_inputs_summary.empty() ? "" : ",", input.location,
                          uint32_t(input.numeric_type), input.component_count);
        }
      }
      REXLOG_WARN(
          "gta4-native-indexed-vertices: #{} invalid={} declaration={:08X} vs={:016X} "
          "inputs=[{}] index-handle={:08X} index-flags={:08X} index32={} base={} start={} "
          "count={} range={}..{} {}",
          count, vertex_range_invalid, declaration ? declaration->handle : 0, vertex_shader_hash,
          shader_inputs_summary, v.IndexBuffer()->handle, v.IndexBuffer()->flags, index32,
          draw.base_vertex, draw.start_index, draw.index_count, minimum_index, maximum_index,
          stream_summary);
      if (log_gbuffer_geometry && declaration) {
        std::string declaration_summary;
        for (const VertexElement& element : declaration->elements) {
          declaration_summary += fmt::format(
              "{}s{}:off{}:type{:08X}:usage{}/{}:loc{}:f{}", declaration_summary.empty() ? "" : ";",
              element.stream, element.offset, element.type, element.usage, element.usage_index,
              ConvertVertexUsageToLocation(element.usage, element.usage_index),
              GetFloat32VertexElementComponentCount(element.type));
        }
        std::string indexed_positions;
        const VertexElement* position_element = nullptr;
        for (const VertexElement& element : declaration->elements) {
          if (ConvertVertexUsageToLocation(element.usage, element.usage_index) == 0 &&
              GetFloat32VertexElementComponentCount(element.type) >= 2) {
            position_element = &element;
            break;
          }
        }
        const bool capture_complete_gbuffer_geometry =
            vertex_shader_hash == 0x4D629CC41AD0FE18ull ||
            vertex_shader_hash == 0x43005295B40E2DB6ull;
        if (capture_complete_gbuffer_geometry && position_element &&
            position_element->stream < v.VertexBufferCount() &&
            v.VertexBuffer(position_element->stream)) {
          static std::mutex gbuffer_geometry_artifact_mutex;
          static std::unordered_set<uint64_t> captured_gbuffer_geometry_shaders;
          std::lock_guard artifact_lock(gbuffer_geometry_artifact_mutex);
          if (!captured_gbuffer_geometry_shaders.contains(vertex_shader_hash)) {
            const auto& position_stream =
                v.Pipe()->vertex_streams[position_element->stream];
            const NativeBufferResource& position_resource =
                *v.VertexBuffer(position_element->stream);
            const std::string artifact_prefix = fmt::format(
                "/tmp/gta4-gbuffer-frame{}-cmd{}-vs{:016X}", diagnostic_submitted_frame_,
                diagnostic_command_index_, vertex_shader_hash);
            const std::string vertex_path = artifact_prefix + "-vertex-guest.bin";
            const std::string index_guest_path = artifact_prefix + "-index-guest.bin";
            const std::string index_host_path = artifact_prefix + "-index-host.bin";
            const std::string snapshot_path = artifact_prefix + "-snapshot.bin";
            auto write_artifact = [](const std::string& path, const uint8_t* data, size_t size) {
              std::ofstream stream(path, std::ios::binary | std::ios::trunc);
              if (!stream) {
                return false;
              }
              stream.write(reinterpret_cast<const char*>(data), std::streamsize(size));
              return stream.good();
            };
            const bool vertex_written = write_artifact(
                vertex_path, position_resource.payload.data(), position_resource.payload.size());
            const bool guest_index_written =
                write_artifact(index_guest_path, v.IndexBuffer()->payload.data(),
                               v.IndexBuffer()->payload.size());
            const bool host_index_written =
                write_artifact(index_host_path, selected_index_bytes,
                               size_t(host_index_count) * size_t(element_size));
            const bool snapshot_written = write_artifact(
                snapshot_path, v.Snapshot().data(), v.Snapshot().size());
            const bool artifacts_written =
                vertex_written && guest_index_written && host_index_written && snapshot_written;
            if (artifacts_written) {
              captured_gbuffer_geometry_shaders.insert(vertex_shader_hash);
            }
            REXLOG_WARN(
                "gta4-native-cause: point=gbuffer-geometry-artifact frame={} cmd={} "
                "draw={:016X} vs={:016X} result={} primitive={} topology={} "
                "index32={} guest-restart={} restart-index={} base={} "
                "guest-start={} guest-count={} host-start={} host-count={} "
                "position-stream={} position-offset={} position-type={:08X} "
                "components={} stream-offset={} stride={} vertex-size={} "
                "guest-index-size={} host-index-size={} snapshot-size={} "
                "vertex-path={} guest-index-path={} host-index-path={} "
                "snapshot-path={}",
                diagnostic_submitted_frame_, diagnostic_command_index_, diagnostic_draw_id_,
                vertex_shader_hash, artifacts_written ? "written" : "failed", draw.primitive_type,
                uint32_t(topology), index32, guest_restart_enabled, draw.primitive_restart_index,
                draw.base_vertex, draw.start_index, draw.index_count, host_start_index,
                host_index_count, position_element->stream, position_element->offset,
                position_element->type,
                GetFloat32VertexElementComponentCount(position_element->type),
                position_stream.offset, position_stream.stride, position_resource.payload.size(),
                v.IndexBuffer()->payload.size(),
                size_t(host_index_count) * size_t(element_size), v.Snapshot().size(),
                vertex_path, index_guest_path, index_host_path, snapshot_path);
          }
        }
        const uint32_t prefix_count = std::min(host_index_count, uint32_t(8));
        for (uint32_t prefix_index = 0; prefix_index < prefix_count; ++prefix_index) {
          const uint32_t vertex_index =
              index32 ? reinterpret_cast<const uint32_t*>(selected_index_bytes)[prefix_index]
                      : reinterpret_cast<const uint16_t*>(selected_index_bytes)[prefix_index];
          indexed_positions += fmt::format("{}i{}=v{}[", indexed_positions.empty() ? "" : ";",
                                           prefix_index, vertex_index);
          if (!position_element || position_element->stream >= v.VertexBufferCount() ||
              !v.VertexBuffer(position_element->stream)) {
            indexed_positions += "missing";
          } else {
            const auto& position_stream =
                v.Pipe()->vertex_streams[position_element->stream];
            const NativeBufferResource& position_resource =
                *v.VertexBuffer(position_element->stream);
            const int64_t adjusted_vertex = int64_t(vertex_index) + int64_t(draw.base_vertex);
            const uint32_t component_count =
                GetFloat32VertexElementComponentCount(position_element->type);
            for (uint32_t component = 0; component < component_count; ++component) {
              const int64_t component_offset = int64_t(position_stream.offset) +
                                               adjusted_vertex * int64_t(position_stream.stride) +
                                               int64_t(position_element->offset) +
                                               int64_t(component) * int64_t(sizeof(uint32_t));
              if (component_offset < 0 || uint64_t(component_offset) + sizeof(uint32_t) >
                                              position_resource.payload.size()) {
                indexed_positions += fmt::format("{}oob", component ? "," : "");
                continue;
              }
              uint32_t bits = 0;
              std::memcpy(&bits, position_resource.payload.data() + component_offset, sizeof(bits));
              bits = __builtin_bswap32(bits);
              indexed_positions += fmt::format("{}{:08X}:{:.9g}", component ? "," : "", bits,
                                               std::bit_cast<float>(bits));
            }
          }
          indexed_positions += "]";
        }
        REXLOG_WARN(
            "gta4-native-cause: point=gbuffer-indexed-geometry frame={} cmd={} "
            "draw={:016X} index32={} base={} start={} count={} range={}..{} "
            "declaration=[{}] indexed-positions=[{}]",
            diagnostic_submitted_frame_, diagnostic_command_index_, diagnostic_draw_id_, index32,
            draw.base_vertex, draw.start_index, draw.index_count, minimum_index, maximum_index,
            declaration_summary, indexed_positions);
      }
    }
  }

  VkIndexType bound_index_type = index32 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16;
  const bool moltenvk_strip_restart =
      vulkan_provider->vulkan_device()->properties().driverID == VK_DRIVER_ID_MOLTENVK && strip;
  if (moltenvk_strip_restart && !guest_restart_enabled) {
    const bool disabled_restart_sentinel_used =
        index32 ? primitive_restart::IsDisabledRestartSentinelUsed(
                      reinterpret_cast<const uint32_t*>(selected_index_bytes), host_index_count)
                : primitive_restart::IsDisabledRestartSentinelUsed(
                      reinterpret_cast<const uint16_t*>(selected_index_bytes), host_index_count);
    if (disabled_restart_sentinel_used) {
      NativeUploadAllocation sanitized_indices;
      const VkDeviceSize sanitized_size = VkDeviceSize(host_index_count) * sizeof(uint32_t);
      if (!AllocateUpload(sanitized_size, alignof(uint32_t), sanitized_indices,
                          NativeUploadKind::kIndex)) {
        return fail("primitive-restart-sanitize-upload");
      }
      if (index32) {
        primitive_restart::ConvertDisabledRestartIndices(
            reinterpret_cast<uint32_t*>(sanitized_indices.mapping),
            reinterpret_cast<const uint32_t*>(selected_index_bytes), host_index_count,
            xenos::Endian::kNone);
      } else {
        primitive_restart::ConvertDisabledRestartIndices(
            reinterpret_cast<uint32_t*>(sanitized_indices.mapping),
            reinterpret_cast<const uint16_t*>(selected_index_bytes), host_index_count,
            xenos::Endian::kNone);
      }
      host_index_offset = sanitized_indices.offset;
      host_index_buffer = sanitized_indices.buffer;
      bound_index_type = VK_INDEX_TYPE_UINT32;
      host_start_index = 0;
    }
  }

  qcpu_rip.Next(uint8_t(qcpu_rb + 4));  // R11  // [rc~] qcpu_rip.Next(quest_cpu::kRRipDraw);  // R11
  // (ib_binds / ib_checked / ib_same, K11; the bound IB is unknown after an ND cull / gcull / probe
  // draw, a deferring member and in A-full live / replay frames: their IB binds are not tracked)
  if (g_qcpu_rec_level) [[unlikely]] {
    if (native_draw_state_cache_.deferring())
      QCPU_REC_IB_OTHER();  // no bind now (NdAfLeanReemit binds it only if the run is cut)
    else
      QcpuRecNoteIb(host_index_buffer, host_index_offset, bound_index_type,
                    nd_cull_draw_ != v.Addr() && nd_gc_draw_ != v.Addr() && nd_gc_ind_ != v.Addr() &&
                        nd_r7_draw_ != v.Addr() && !nd_af_live_frame_ && !nd_af_replay_ && !nd_af_replay3_);
  }
  // nd_cull_probe.inc: the chosen draw binds its own buffer or its per-eye survivors.
  // quest/occ/occ_split_rec.inc: the split census' note of this G draw (reads only).
  if (occ_split_cmd_ == v.Addr()) [[unlikely]] quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcOccSplit, [&] { return true; }, [&](const auto& command) { return OccSplitDraw(command_buffer, command, target, selected_index_bytes, host_index_count, bound_index_type, draw.base_vertex, draw.primitive_type, draw.primitive_restart_enabled != 0); });
  if (nd_cull_draw_ == v.Addr()) [[unlikely]] quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcCull, [&] { return true; }, [&](const auto& command) { return NdCullBindIndex(command_buffer, command, target, selected_index_bytes, host_index_count, host_start_index, draw.base_vertex, host_index_buffer, host_index_offset, bound_index_type); });
  else if (!native_draw_state_cache_.deferring()) profile::CpuCall(profile::CpuOp::kDriverBind, [&] { return dfn.vkCmdBindIndexBuffer(command_buffer, host_index_buffer, host_index_offset, bound_index_type); });  // (a deferring draw binds its IB only if cut, NdAfLeanReemit)
  // nd_gcull.inc: the chosen G-buffer draw's GPU-cull entry (mode 2: binds the arena).
  if (nd_gc_draw_ == v.Addr()) [[unlikely]] quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcGc, [&] { return true; }, [&](const auto& command) { return NdGcRecord(command_buffer, command, target, selected_index_bytes, host_index_count, host_start_index, draw.base_vertex, host_index_buffer, host_index_offset, bound_index_type, required_streams.data()); });
  if (quest_r4::NdpR4Cmd<bool>(v, quest_r4::kNcHove, [&] { return REXCVAR_GET(gta4_trace_hove_gantry) && CachedDiagnosticsEnabled(rex::diagnostics::Category::kNativeTrace); }, [&](const auto& command) { return IsHoveGantryGeometryCandidate(command); })) {
    static std::atomic<uint64_t> hove_recorded_draw_count{0};
    const uint64_t hit = ++hove_recorded_draw_count;
    if (hit <= 512) {
      const auto& state = *v.Pipe();
      const NativeShader* vertex_shader = state.vertex_shader_resource;
      const NativeShader* pixel_shader = state.pixel_shader_resource;
      REXLOG_WARN(
          "gta4-native-hove-gantry: point=record-indexed hit={} frame={} cmd={} "
          "draw={:016X} geometry-match={} phase={} object={:08X} "
          "vs={:016X}:{} ps={:016X}:{} primitive={} topology={} "
          "guest-index32={} bound-index-type={} guest-restart={} moltenvk-strip-fix={} "
          "base={} guest-start={} guest-count={} host-start={} host-count={} "
          "target={}x{} logical={}x{} samples={} presenter={} "
          "cull={} depth={}/{}/{} blend={}/{}/{}/{} alpha={}/{}/{:.9g} "
          "alpha-to-mask={} depth-bias={}:{}:{}",
          hit, diagnostic_submitted_frame_, diagnostic_command_index_, diagnostic_draw_id_,
          draw.index_count == 5304 &&
              std::any_of(state.vertex_streams.begin(), state.vertex_streams.end(),
                          [](const NativePipelineState::VertexStream& stream) {
                            return stream.stride == 24;
                          }),
          RenderPhaseName(v.Phase()), v.PhaseObject(),
          vertex_shader ? vertex_shader->hash : 0,
          vertex_shader ? vertex_shader->filename : std::string{},
          pixel_shader ? pixel_shader->hash : 0,
          pixel_shader ? pixel_shader->filename : std::string{}, draw.primitive_type,
          uint32_t(topology), index32, uint32_t(bound_index_type), guest_restart_enabled,
          moltenvk_strip_restart, draw.base_vertex, draw.start_index, draw.index_count,
          host_start_index, host_index_count, target.width, target.height, target.logical_width,
          target.logical_height, uint32_t(target.samples), target.uses_presenter,
          v.Fixed().cull_mode, v.Fixed().depth_enable,
          v.Fixed().depth_function,
          v.Fixed().depth_write_enable,
          v.Fixed().blend_enable, v.Fixed().source_blend,
          v.Fixed().destination_blend,
          v.Fixed().blend_operation,
          v.Fixed().alpha_test_enable,
          v.Fixed().alpha_function, v.Fixed().alpha_reference,
          v.Fixed().alpha_to_mask_enable,
          v.Fixed().depth_bias_enable,
          v.Fixed().slope_scaled_depth_bias_bits,
          v.Fixed().depth_bias_bits);
    }
  }
  // Debug index cap (fans and quads are expanded to triangle lists); the
  // profile sees the capped count. Indexed merges are off while the cap is on,
  // so host_index_count is one game draw.
  uint32_t quest_index_count = host_index_count;
  const VkPrimitiveTopology quest_topology =
      draw.primitive_type == uint32_t(xenos::PrimitiveType::kTriangleFan) ||
              draw.primitive_type == uint32_t(xenos::PrimitiveType::kQuadList)
          ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
          : topology;
  const bool quest_draw = QuestDebugCapDrawCount(quest_index_count, quest_topology);
  // R7 v2 E9 m=2 (nd_probe.inc): a run head draws min(3n, count) indices.
  if (nd_e9_head_ == v.Addr()) [[unlikely]] NdE9HeadCount(host_index_count, quest_index_count);
  if (quest_draw) quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcGpuProfile, [&] { return bool(native_gpu_scope_summary_); }, [&](const auto& command) { return ObserveNativeGpuProfileDraw(command, pipeline, target.samples, 0, quest_index_count); });
  if (REXCVAR_GET(gta4_native_gpu_breadcrumbs) && selected_index_bytes && host_index_count) {
    // Diagnostics: an index past the end of a vertex stream makes the GPU
    // fetch outside the buffer (suspected cause of shadow-pass GPU hangs).
    uint32_t max_index = 0;
    for (uint32_t i = 0; i < host_index_count; ++i) {
      const uint32_t value = index32 ? reinterpret_cast<const uint32_t*>(selected_index_bytes)[i]
                                     : reinterpret_cast<const uint16_t*>(selected_index_bytes)[i];
      if (guest_restart_enabled && value == (index32 ? 0xFFFFFFFFu : 0xFFFFu)) continue;
      max_index = std::max(max_index, value);
    }
    const int64_t last_vertex = int64_t(max_index) + int64_t(draw.base_vertex);
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
      if (!required_streams[stream]) continue;
      const auto& stream_state = v.Pipe()->vertex_streams[stream];
      const auto& resource = v.VertexBuffer(stream);
      if (!stream_state.stride || !resource) continue;
      const int64_t vertices =
          (int64_t(resource->payload.size()) - int64_t(stream_state.offset)) / stream_state.stride;
      if (last_vertex >= vertices || last_vertex < 0) {
        static std::atomic<uint32_t> reported{0};
        if (++reported <= 40) {
          REXLOG_WARN("gta4-native-oob: draw prim {} start {} count {} base {} max-index {} -> vertex "
                      "{} >= {} (stream {} stride {} offset {} vb {:08X}@{} {}b) vs={:016X}",
                      draw.primitive_type, draw.start_index, host_index_count, draw.base_vertex,
                      max_index, last_vertex, vertices, stream, stream_state.stride,
                      stream_state.offset, resource->handle, resource->generation,
                      resource->payload.size(),
                      v.Pipe()->vertex_shader_resource
                          ? v.Pipe()->vertex_shader_resource->hash : 0);
        }
      }
    }
  }
  // quest/cpu/e4_templates.inc; log only: the record closes before the member / live tails.
  if (g_e4_open) [[unlikely]] E4CommitDraw(host_index_buffer, host_index_offset, bound_index_type, quest_draw ? quest_index_count : 0, host_start_index, draw.base_vertex);
  // R7 v2 A-full S8 (nd_af_block.inc): what the old path binds for a run member.
  if (nd_af_member_ == v.Addr()) [[unlikely]] quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcAfBlock, [&] { return true; }, [&](const auto& command) { return NdAfBlockNoteSources(command_buffer, command, selected_index_bytes, host_index_count, quest_draw ? quest_index_count : 0, host_start_index, draw.base_vertex, host_index_buffer, host_index_offset, bound_index_type, required_streams.data()); });
  // R7 v2 A-full S9 (nd_af_runs.inc): an O-G alt 2 replay draws the member from its block.
  if (nd_af_replay_ && quest_draw && quest_r4::NdpR4Cmd<bool>(v, quest_r4::kNcAfReplay, [&] { return true; }, [&](const auto& command) { return NdAfRunsReplayDraw(command_buffer, command, quest_index_count); })) [[unlikely]] { quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcModernReplay, [&] { return modern_diagnostics_.enabled(); }, [&](const auto& command) { return TraceModernShaderDraw(command, target); }); return true; }
  // quest/ndp/ndp_sh.inc, bit 32768: a native single's head capture (its binds are done); S1 takes the head's own
  // draw into its segment. Off: one pointer compare (ndp_s1_single_ is null).
  if (ndp_s1_single_ == v.Addr()) [[unlikely]] {
    if (quest_draw && quest_r4::NdpR4Cmd<bool>(v, quest_r4::kNcS1Single, [&] { return true; }, [&](const auto& command) { return NdpShAtDraw(command_buffer, command, pipeline, quest_index_count, selected_index_bytes, host_index_count, host_start_index, draw.base_vertex, bound_index_type, required_streams.data()); })) {
      quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcModernS1, [&] { return modern_diagnostics_.enabled(); }, [&](const auto& command) { return TraceModernShaderDraw(command, target); });
      return true;
    }
    ndp_s1_single_ = nullptr;
  }
  // R7 v2 A-full S10 (nd_af_member.inc): a member of a live / O-G alt 3 run leaves its draw to the run's merged draw.
  if ((nd_af_live_frame_ || nd_af_replay3_) && quest_draw && quest_r4::NdpR4Cmd<bool>(v, quest_r4::kNcAfLive, [&] { return true; }, [&](const auto& command) { return NdAfLiveDraw(command_buffer, command, target, quest_index_count, pipeline, host_index_buffer, host_index_offset, bound_index_type); })) [[unlikely]] { quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcModernLive, [&] { return modern_diagnostics_.enabled(); }, [&](const auto& command) { return TraceModernShaderDraw(command, target); }); return true; }
  // quest/cpu/cpu_buckets.inc, gta4_quest_r11_tap >= 1: the draw tag, and in mode >= 2 the old-vs-old
  // dual-run of this plain vkCmdDrawIndexed (the probe draws below are excluded).
  const bool qcpu_tap_draw =
      QcpuTapOn() && quest_draw && nd_gc_ind_ != v.Addr() && nd_cull_draw_ != v.Addr() && nd_r7_draw_ != v.Addr() &&
      (!REXCVAR_GET(gta4_native_debug_gpu_attribution) || REXCVAR_GET(gta4_native_debug_gpu_attribution) == 1);
  const bool qcpu_tap_pair =
      qcpu_tap_draw && QcpuTapBeforeDraw(dfn, command_buffer, quest_index_count, host_start_index, draw.base_vertex,
                                         (uint64_t(diagnostic_submitted_frame_) << 32) | uint32_t(diagnostic_command_index_),
                                         // (control B only where the cache describes the command buffer)
                                         native_draw_state_cache_.deferring() ? std::optional<std::array<uint32_t, 6>>{}
                                                                              : native_draw_state_cache_.last_viewport(),
                                         // R11 (gta4_quest_r11 bit 1): the old path's re-emission on the dry side
                                         g_r11_dyn_reemit && !native_draw_state_cache_.deferring()
                                             ? &native_draw_state_cache_
                                             : static_cast<const decltype(native_draw_state_cache_)*>(nullptr));
  // nd_probe.inc: NdR7Draw records the chosen draw itself.
  profile::CpuCall(profile::CpuOp::kDriverDraw, [&] { if (quest_draw && (!REXCVAR_GET(gta4_native_debug_gpu_attribution) || REXCVAR_GET(gta4_native_debug_gpu_attribution) == 1)) { if (nd_gc_ind_ == v.Addr() && NdGcDraw(command_buffer, quest_index_count)) return; if (nd_cull_draw_ == v.Addr() && NdCullDraw(command_buffer, quest_index_count)) return; if (nd_r7_draw_ == v.Addr() && quest_r4::NdpR4Cmd<bool>(v, quest_r4::kNcR7, [&] { return true; }, [&](const auto& command) { return NdR7Draw(command_buffer, command, quest_index_count, host_start_index, draw.base_vertex, host_index_buffer, host_index_offset, bound_index_type, required_streams.data()); })) return; dfn.vkCmdDrawIndexed(command_buffer, quest_index_count, 1, host_start_index, draw.base_vertex, 0); } });
  if (NfgRoleBit(quest_nfg::kCeilSunX2) && quest_draw && nd_gc_ind_ != v.Addr() && nd_cull_draw_ != v.Addr() && nd_r7_draw_ != v.Addr()) [[unlikely]] { dfn.vkCmdDrawIndexed(command_buffer, quest_index_count, 1, host_start_index, draw.base_vertex, 0); NfgNoteSunX2(); }  // N5 step 0 ceiling sunx2: the same draw again (quest/nfg/nfg_ceiling.inc)
  if (qcpu_tap_pair) [[unlikely]] QcpuTapAfterDraw(command_buffer);
  quest_r4::NdpR4Cmd<void>(v, quest_r4::kNcModern, [&] { return modern_diagnostics_.enabled(); }, [&](const auto& command) { return TraceModernShaderDraw(command, target); });
  return true;
}
// [r4 end B2]
