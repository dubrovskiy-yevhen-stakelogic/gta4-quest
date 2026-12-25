// Track C C-0 step 3 slice R4: the ENVIRONMENT of the C2-1 view cores (quest/ndp/ndp_r4.h) -- the renderer state,
// cvars, helpers, counters and hooks the old functions (BuildSharedConstantKey, GetRenderingTargetUsage,
// QuestRequiredVertexStreams) read besides the draw itself.
//
// ONE TEXT, TWO USERS: `G` is the renderer (Gta4NativeGraphicsSystem: quest/ndp/ndp_r4_cmd.inc includes this file inside
// namespace rex::graphics::gta4_native, where every name below is the renderer's own) or the host oracle's OldHost
// (quest/ndp/tests/ndp_r4_tests.cpp: mocks under the same names, in the same namespace, around the old functions'
// TRANSPLANTED text). So the host runs the very environment the renderer would run. NdpR4EnvT is a friend of the
// renderer (ndp_view.h NDP_VIEW_ACCESSORS) so it reads its private state through gs->.
//
// Every member between `// [r4 env]` and `// [r4 end env]` is pinned by quest/ndp/tests/r4_core_check.py C3: each is
// the old function's expression (members through gs->), ToneLutCreate is the old tone-LUT creation block (derived).
// The view-dependent hooks branch on the view's kind: a CmdView reads the command exactly as the old text did (the old
// hook / function itself); an NdpView (a native item) answers from its record, runs the CORE of the old hook over
// itself (R4 0x20: K4 NdpR4CompositeKey, bloom off: K7 NdpR4BloomOffKeyBit -- body-equal to NdR4CompositeKey /
// BloomOffKeyBit, so a native counts, logs and keys exactly as its expansion), or counts a command-only path asked at a
// native (NoCommand, a MUST-ZERO: ps41' keyed while a native is -- nd_r4_cmd_ set --, a clear's flags).

template <class G>
struct NdpR4EnvT {
  // [r4 env]
  G* gs;
  static constexpr uint32_t kStages = kShaderTextureCount;
  static constexpr uint32_t kColorOutputs = kNativeColorOutputTargetCount;
  static constexpr uint32_t kRts = kRenderTargetCount;
  static constexpr uint32_t kStreams = kVertexStreamCount;
  static constexpr auto k2DOrStacked = xenos::DataDimension::k2DOrStacked;
  static constexpr auto kFormatUndefined = VK_FORMAT_UNDEFINED;
  using Usage = NativeAttachmentUsage;
  // ---- K1 BuildSharedConstantKey
  bool IndexedBackend() const { return gs->native_descriptor_backend_ == NativeDescriptorBackend::kIndexed; }
  uint64_t BindingIdFloor() const { return gs->quest_binding_id_floor_; }
  void CompactCount(uint32_t i) const { ++gs->quest_compact_counts_[i]; }
  template <class V>
  auto BoolVersion(const V& v) const {
    if constexpr (V::kCmdView) {
      return v.c.shader_state->versions.Get(DirtyStateComponent::kBooleanConstants);
    } else {
      return v.BoolStamp();
    }
  }
  bool SampledStageBiases() const { return REXCVAR_GET(gta4_native_sampled_stage_biases); }
  float MaxLodBias() const {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(gs->provider_.get());
    const auto* vulkan_device = vulkan_provider->vulkan_device();
    return vulkan_device->properties().maxSamplerLodBias;
  }
  float QuestLodBias() const { return float(REXCVAR_GET(gta4_quest_texture_lod_bias)); }
  float MipBias(bool material) const { return temporal::ReconstructionMipBias(gs->temporal_configuration_, material); }
  static float SamplerLodBias(int32_t fetch_bias, float device_limit) {
    return NativeSamplerLodBias(fetch_bias, device_limit);
  }
  void BiasMismatches(uint64_t n) const { g_quest_binding_memo_stats[10].fetch_add(n, std::memory_order_relaxed); }
  bool ModernEnabled() const { return gs->modern_shader_frame_.settings().enabled; }
  auto ToneLutBuffer() const { return gs->fusion_tone_lut_.buffer; }
  // The tone-LUT creation block of BuildSharedConstantKey (false where it failed), its members through gs->.
  bool ToneLutCreate() const {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(gs->provider_.get());
    const auto* vulkan_device = vulkan_provider->vulkan_device();
    if (!gs->CreateNativeUploadBuffer(sizeof(kFusionToneLut), gs->fusion_tone_lut_, true)) return false;
    std::memcpy(gs->fusion_tone_lut_.mapping, kFusionToneLut.data(), sizeof(kFusionToneLut));
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = gs->fusion_tone_lut_.memory;
    range.size = VK_WHOLE_SIZE;
    if (vulkan_device->functions().vkFlushMappedMemoryRanges(vulkan_device->device(), 1, &range) != VK_SUCCESS) {
      for (auto& buffer : gs->fusion_cloud_buffers_) gs->DestroyNativeUploadBuffer(buffer);
      gs->fusion_cloud_buffers_.clear(); gs->fusion_cloud_ready_ = false;
      gs->fusion_cloud_buffer_index_ = UINT32_MAX;
      gs->DestroyNativeUploadBuffer(gs->fusion_tone_lut_);
      return false;
    }
    return true;
  }
  bool CloudReady() const { return gs->fusion_cloud_ready_; }
  static bool FusionSky(uint64_t hash) { return IsFusionSkyShader(hash); }
  uint64_t CloudAddress() const { return gs->fusion_cloud_buffers_[gs->fusion_cloud_buffer_index_].device_address; }
  uint32_t CloudWidth() const { return gs->fusion_cloud_extent_.width; }
  uint32_t CloudHeight() const { return gs->fusion_cloud_extent_.height; }
  uint64_t ToneLutAddress() const { return gs->fusion_tone_lut_.device_address; }
  template <class T>
  static bool WaterFamily(const T& target) { return target.reflection.family == ReflectionFamily::kWater; }
  template <class V>
  uint32_t Device(const V& v) const {
    if constexpr (V::kCmdView) {
      return CommandDevice(v.c.type, v.c.bytes.data());
    } else {
      return v.RecordDevice();
    }
  }
  template <class V>
  bool R4Cmd(const V& v) const {
    if constexpr (V::kCmdView) {
      return gs->nd_r4_cmd_ == &v.c;
    } else {
      return gs->nd_r4_cmd_ != nullptr;
    }
  }
  template <class V, class K>
  void R4SharedKey(const V& v, K& shared_key) const {
    if constexpr (V::kCmdView) {
      gs->NdR4SharedKey(v.c, shared_key);
    } else {
      v.NoCommand(0);
    }
  }
  uint8_t BackendCode() const { return uint8_t(gs->native_descriptor_backend_); }
  static bool EdgeBlurComposite(uint64_t hash) { return QuestEdgeBlurComposite(hash); }
  uint32_t CompositeFilter() const { return REXCVAR_GET(gta4_quest_composite_filter); }
  void F6Mode3(bool observe) const {
    static std::atomic<uint32_t> f6_mode3{0};
    const uint32_t n = observe ? 1u : f6_mode3.fetch_add(1, std::memory_order_relaxed);
    if (!observe && (n & 4095) == 0) REXLOG_WARN("gta4-quest: composite without edge blur, draws {}", n + 1);
  }
  bool R4Comp4() const { return gs->nd_r4_comp4_; }
  template <class V, class K>
  void R4CompositeKey(const V& v, K& shared_key, bool observe) const {
    if constexpr (V::kCmdView) {
      gs->NdR4CompositeKey(v.c, shared_key, observe);
    } else {
      quest_r4::NdpR4CompositeKey(v, *this, shared_key, observe);
    }
  }
  const auto& R4State() const { return gs->nd_r4_; }
  uint32_t BloomOff() const { return REXCVAR_GET(gta4_quest_bloom_off); }
  template <class V>
  uint8_t BloomOffKeyBit(const V& v, bool observe) const {
    if constexpr (V::kCmdView) {
      return ::rex::graphics::gta4_native::BloomOffKeyBit(v.c, observe);
    } else {
      return quest_r4::NdpR4BloomOffKeyBit(v, *this, observe);
    }
  }
  // ---- K2 GetRenderingTargetUsage
  static auto SurfaceFormat(uint32_t raw_format, bool depth) { return ConvertSurfaceFormat(raw_format, depth); }
  template <class F>
  static uint32_t ColorFormatComponentMask(F format) { return GetNativeColorFormatComponentMask(format); }
  static Usage DrawAttachmentUsage(uint32_t color_write_mask, uint32_t shader_output_mask,
                                   uint32_t format_component_masks, bool depth_enable, bool stencil_enable) {
    return SelectNativeDrawAttachmentUsage(color_write_mask, shader_output_mask, format_component_masks, depth_enable,
                                           stencil_enable);
  }
  static Usage ClearAttachmentUsage(uint32_t flags) { return SelectNativeClearAttachmentUsage(flags); }
  template <class V>
  uint32_t ClearFlags(const V& v) const {
    if constexpr (V::kCmdView) {
      ClearCommand clear{};
      std::memcpy(&clear, v.c.bytes.data(), sizeof(clear));
      return clear.flags;
    } else {
      return v.NoCommand(3);
    }
  }
  // ---- K3 QuestRequiredVertexStreams
  uint32_t HintsMode() const { return gs->quest_recorder_hints_mode_; }
  template <class S, class R>
  bool FullRequiredStreams(const S& state, R& required_streams) const {
    return gs->GetRequiredVertexStreams(state, required_streams);
  }
  void T5HintMissing() const { ++gs->quest_t5_counts_[kQuestT5HintMissing]; }
  void T5HintMismatch() const { ++gs->quest_t5_counts_[kQuestT5HintMismatches]; }
  void T5HintUse() const { ++gs->quest_t5_counts_[kQuestT5HintUses]; }
  // [r4 end env]
};
