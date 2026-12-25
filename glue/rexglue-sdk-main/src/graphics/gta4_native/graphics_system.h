#pragma once

#include "native_triangle_fan.h"
#include "native_vertex_cache.h"
#include "native_persistent_buffer_map.h"
#include "native_deferred_release.h"
#include "native_flat_set.h"
#include "native_gpu_counters.h"
#include "native_pipeline_stats.h"
#include "native_command_bytes.h"
#include "native_owned_commands.h"
#include "native_resource_ref.h"
#include "native_snapshot_resource.h"
#include "ndp/ndp_view.h"  // [r0] C-0 step 3 slice R0: the frame accessors
#include "vr/gta4_vr_carblob_logic.h"  // The blob shadow lists (quest/vr/gta4_vr_carblob.inc)

#include <array>
#include <chrono>
#include <atomic>
#include <condition_variable>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <rex/graphics/gta4_native/title_commands.h>
#include <rex/graphics/gta4_native/native_black_anomaly.h>
#include <rex/graphics/gta4_native/surface_view.h>
#include <rex/graphics/pipeline/texture/info.h>
#include <rex/system/interfaces/graphics.h>
#include <rex/ui/vulkan/device.h>

#include "postfx_resource_pool.h"
#include "dirty_state_delta.h"
#include "frame_constant_arena.h"
#include "native_constant_upload.h"
#include "native_working_set.h"
#include "native_immutable_bindings.h"
#include "native_texture_protection.h"
#include "native_prepared_bindings.h"
#include "native_image_reuse.h"
#include "native_texture_prep.h"
#include "native_snapshot_storage.h"
#include "native_texture_blocks.h"
#include "native_resource_reclaimer.h"
#include "native_texture_eviction_index.h"
#include <memory_resource>
#include "stateful_constant_state.h"
#include "native_buffer_arena.h"
#include "native_bulb_appearance.h"
#include "native_aspect_content.h"
#include <rex/graphics/gta4_native/phone_trace.h>
#include <rex/graphics/gta4_native/tv_trace.h>
#include <rex/graphics/gta4_native/fire_escape_trace.h>
#include "native_attachment_policy.h"
#include "native_binding_policy.h"
#include "native_descriptor_backend.h"
#include "native_draw_state_cache.h"
#include "native_frame_context.h"
#include "native_frame_scheduling.h"
#include "native_gpu_attribution.h"
#include <rex/graphics/gta4_native/gpu_pass_origin.h>
#include "native_host_enhancement_policy.h"
#include "native_lighting_lineage.h"
#include "native_memory_samples.h"
#include "native_owner_retirement.h"
#include "native_performance_samples.h"
#include "native_profile_detail.h"
#include "native_pipeline_lookup_memo.h"
#include "native_reflection_registry.h"
#include "native_resolve_policy.h"
#include "native_resolve_reuse.h"
#include "native_resolve_descriptor_cache.h"
#include "native_room_light_probe.h"
#include "native_sampler_cache_key.h"
#include "native_sampler_lod_bias.h"
#include "shader_override_policy.h"
#include "modern_shader_policy.h"
#include "modern_shader_diagnostics.h"
#include "native_virtual_resource_registry.h"
#include "smaa_pipeline.h"
#include "split_postfx_pass.h"
#include "sun_shafts_pass.h"
#include "temporal/command_capture.h"
#include "temporal/fsr_vulkan.h"
#include "temporal/dlss_upscaler.h"
#include "temporal/geometry_history.h"
#include "temporal/shader_archive.h"
#include "temporal/shader_contract.h"
#include "temporal/vulkan_scene.h"
#include "temporal/vulkan_frame_generation.h"

struct ShaderOverrideCacheEntry;

// quest/deferred/nd_types.h, at global scope: the light capture records
// NativeCommand and the renderer point to.
namespace quest_nd {
struct NdGuestListSnapshot;
struct NdProducerLight;
struct NdFrameSlot;
struct NdDrawCapture;
}  // namespace quest_nd
// quest/cpu/r113_a.h: the shared-constant memo's inputs.
namespace quest_sdc_memo {
struct Try;  // SDC SR1 step 2a (quest/sdc/sdc_memo.h): one native's passage through the proof memo
}  // namespace quest_sdc_memo
namespace quest_ndp {
struct NdpDraw;  // Track C C-1 (quest/ndp/ndp_types.h)
struct NdpCheck;
struct ShDiag;   // quest/ndp/ndp_sh.h
struct ShRestVal;
struct ShadowAdm;  // [c0] C-0 slice 2 (quest/ndp/ndp_items.h): the shadow admission's result
}  // namespace quest_ndp

namespace quest_r113a {
struct R8Inputs;
}  // namespace quest_r113a

namespace rex::memory {
class Memory;
}
namespace rex::runtime {
class FunctionDispatcher;
}
namespace rex::ui {
class GraphicsProvider;
class Presenter;
class WindowedAppContext;
namespace vulkan {
class VulkanSubmissionTracker;
}
}  // namespace rex::ui

namespace rex::graphics::gta4_native {

class NativeTextureUploadBatch;
class NativeGpuScopeSummary;
struct NdLiteView;  // B (quest/deferred/nd_cmd_lite.h)
struct NdBloomRoles;  // Bloom off (quest/deferred/nd_bloom_off_logic.h; N3 C0 probe)
struct NdLiteFrame;  // quest/deferred/nd_cmd_lite.h, nd_rec1.inc
struct NdDrawRec1;   // quest/deferred/nd_rec1.h
struct NdRec1Facts;  // quest/deferred/nd_rec1.h: the facts line
struct NdF2Result;   // ... an F2 fact (nd_rec1.inc NdF2Fact)
struct NdLiteFacts;  // B (quest/deferred/nd_cmd_lite.h): one command's lite facts (C-1 compare)
struct NdF2Ctx;      // ... the shared key's target / frame context
struct NdAfProveCtx;  // quest/deferred/nd_af_head.inc: how a head proof runs
// quest/n5/n5_plan.h, included inside this namespace by quest/nfg/nfg_cvars.inc: one command of the lamp role scan.
namespace quest_n5 {
struct N5Cmd;
struct N5IncFrame;  // the command list built one command at a time (the worker's retain_assembled / the walk)
}  // namespace quest_n5

// quest/cpu/t4_cuts.inc, gta4_quest_t4 bit 64: the latched bits for threads other than the producer (relaxed; 0 =
// off): the housekeeping and Forget*Capture epoch-bump counters.
inline constexpr uint32_t kQuestT4SharedT0 = 64;
inline std::atomic<uint32_t> g_quest_t4_shared{0};

class Gta4NativeGraphicsSystem final : public system::IGraphicsSystem {
 public:
  Gta4NativeGraphicsSystem();
  ~Gta4NativeGraphicsSystem() override;

  X_STATUS SetupPresentation(ui::WindowedAppContext* app_context) override;
  X_STATUS SetupGuestGpu(runtime::FunctionDispatcher* function_dispatcher,
                         system::KernelState* kernel_state) override;
  bool has_presentation() const override { return presenter_ != nullptr; }
  ui::GraphicsProvider* provider() const override { return provider_.get(); }
  ui::Presenter* presenter() const override { return presenter_.get(); }

  uint32_t GetTitleCommandAbi(uint32_t title_id) const override;
  bool SubmitTitleCommand(uint32_t title_id, uint32_t abi_version, const void* command,
                          size_t command_size) override;
  bool ExecuteTitleCommand(uint32_t title_id, uint32_t abi_version, const void* command,
                           size_t command_size, void* result, size_t result_size) override;
  void InitializeShaderStorage(const std::filesystem::path& cache_root, uint32_t title_id,
                               bool blocking) override;

  void Shutdown() override;

 private:
  enum class NativeVertexNumericType : uint8_t {
    kFloat,
    kSignedInteger,
    kUnsignedInteger,
  };

  struct NativeVertexInput {
    uint32_t location = 0;
    NativeVertexNumericType numeric_type = NativeVertexNumericType::kFloat;
    uint32_t component_count = 0;

    bool operator==(const NativeVertexInput&) const = default;
  };

  struct NativeShader {
    ShaderStage stage = ShaderStage::kPixel;
    // Memo of ClassifyTranslucentDiagnosticShader(filename) (index into its
    // categories, -1 = not yet), read per draw by frame scans.
    mutable int8_t quest_translucent_category = -1;
    // gta4_quest_recorder_lean: set once at RegisterShader from the file name:
    // performance::ProfileShaderFeatures bits, and
    // PerformanceRangeForTranslucentCategory of the translucent category.
    uint8_t quest_profile_features = 0;
    // gta4_quest_r112 bit 1: set once at RegisterShader from the file name, quest_r112::NameClassOf
    // (bit 0x80: computed; 1: "deferred_lighting*" short name; 2: the file name holds
    // "deferred_lighting_ps41.bin"). 0: not computed (the string tests decide).
    uint8_t quest_nd_name_class = 0;
    uint16_t quest_translucent_range = uint16_t(performance::GpuRange::kCount);
    uint64_t hash = 0;
    uint32_t specialization_constants_mask = 0;
    uint32_t used_texture_mask = 0;
    uint32_t color_output_mask = 0;
    VkShaderModule early_module = VK_NULL_HANDLE;
    VkShaderModule late_module = VK_NULL_HANDLE;
    // 0-3: early, late, override early, override late; 4-7: the same with
    // EarlyFragmentTests (pixel shaders without depth writes only).
    std::array<uint64_t, 12> module_code_hashes{};
    std::array<VkShaderModule, 4> early_test_modules{};
    // Color outputs demoted to private variables, for colorless pipelines.
    std::array<VkShaderModule, 4> colorless_modules{};
    // N0 bit 1024 (quest/nfg/nfg_spirv_pure.h): bit i = colorless module i has no kill, depth / sample-mask /
    // stencil-ref write or side effect (the pipeline may drop its fragment stage on a ceiling arm).
    uint8_t nfg_fs_pure = 0;
    // quest/nfg/nfg_spirv_pure.h SpirvFsScan: bit i = colorless module i declares EarlyFragmentTests, writes no
    // FragDepth / FragStencilRef and has no side effect (kill / SampleMask allowed);
    // n3_fs_scan: 4 bits per module index (eft, depth write, side effect, kill; 0xF = did not parse). Census only.
    uint8_t nfg_fs_eft = 0;
    uint16_t n3_fs_scan = 0;
    // N5 S-EFT (quest/n5/n5_plan.h N5SeftPureVariant): bit i = early_test_modules[i] of a sun-family pixel shader
    // (ps0..ps3 only; 0 for every other shader) parsed, has no side effect (image writes, atomics, storage / PSB stores
    // - nfg_spirv_pure.h SpirvFsScan) and writes no FragDepth / FragStencilRef. S-EFT gives early tests only to a
    // pipeline whose early AND late module of its variant are pure.
    uint8_t n5_seft_pure = 0;
    std::string filename;
    std::vector<NativeVertexInput> vertex_inputs;
    // Reads gl_VertexIndex/gl_InstanceIndex: its draws cannot be concatenated.
    bool uses_vertex_index = false;
    // Bytes of this stage's guest constant bank any of its modules can read
    // (SpirvConstantRange::kUnbounded: the whole bank).
    uint32_t constant_bytes = 0xFFFFFFFFu;
    // Bytes of its own guest constant bank the shader can read, measured before
    // the UBO rewrite (whose loads the range pass does not follow). Draws upload
    // only this prefix of the bank; 0xFFFFFFFF means the whole bank.
    uint32_t upload_constant_bytes = 0xFFFFFFFFu;
    // NdModuleInfo; quest/deferred/nd_masks.inc: 64-byte groups of this stage's own
    // bank (VS bank 0, PS bank 1) the stock modules read / read through a
    // non-constant offset (all bits: unknown), the built-ins they decorate
    // (SpirvConstantRange::kBuiltin*), and loads still through a bank address in the
    // final modules (BDA leftovers). Set at RegisterShader; read by the census and
    // the R7 run key only.
    uint64_t nd_read_groups = ~0ull;
    uint64_t nd_dynamic_groups = ~0ull;
    uint32_t nd_bda_loads = 0;
    uint8_t nd_builtins = 0;
    // R7 v2 A-full census V3 (nd_masks.inc): the same reads per 16-byte register of its
    // own bank (256 bits) and of the shared bank (registers 0..127), all bits = unknown.
    // Census / run keys only.
    std::array<uint64_t, 4> nd_read_regs{~0ull, ~0ull, ~0ull, ~0ull};
    std::array<uint64_t, 2> nd_shared_regs{~0ull, ~0ull};
    // Loops bounded by the loop watchdog in the stock modules (diagnostics).
    uint32_t watchdog_loops = 0;
    bool water_surface = false;  // scene water, the consumer of the water reflection
    // quest/deferred/nd_sh_held.inc: sun-shadow receiver class, set on first use by ShHeldBind (0 = not yet;
    // quest_shh::kRecvNo / kRecvYes / kRecvUnknown / kRecvNoRead), and the texture mask it was classified with
    // (re-classified when override_used_texture_mask changes).
    mutable uint8_t quest_sh_class = 0;
    mutable uint32_t quest_sh_mask = 0;
    // Vertex conversion depends only on the input interface, so converted and
    // persistent vertex data are shared by every shader with the same inputs.
    uint64_t input_signature_hash = 0;

    const ShaderOverrideCacheEntry* override_entry = nullptr;
    uint32_t override_specialization_constants_mask = 0;
    uint32_t override_used_texture_mask = 0;
    uint32_t override_color_output_mask = 0;
    VkShaderModule override_early_module = VK_NULL_HANDLE;
    VkShaderModule override_late_module = VK_NULL_HANDLE;
    // quest/deferred/nd_probe.inc NdBdaKeepVariants, gta4_quest_nd_bda_fix=2: the
    // C1a-fixed modules at the module_code_hashes indices (null: none), bit i of the mask
    // = module i present. Selected by key.nd_geom_variant.
    std::array<VkShaderModule, 12> nd_c1a_modules{};
    uint16_t nd_c1a_mask = 0;
    // quest/cxvs/cxvs_q3.inc, debug.gta4.cxvs_keep 1; null without it: the lamp VS2 / VS5 / VS6 oracle modules next
    // to the visible early module - [0] ALT (the other of stock / CXVS2's node 2), [1] NEG (ALT with the position
    // tail), [2] NC (CXVS2-NC, or node 2 when NC is the visible one). Selected by key.nd_geom_variant bits 4..6 in
    // the O-M1 replay only.
    std::array<VkShaderModule, 3> cxvs_modules{};
  };

  struct ProducerShaderMetadata {
    ShaderStage stage = ShaderStage::kPixel;
    uint64_t hash = 0;
    uint32_t used_texture_mask = 0;
  };

  struct ProducerDeviceShaderState {
    uint32_t pixel_shader = 0;
    uint32_t vertex_shader = 0;
    // T3 B, gta4_quest_shader_mask_cache: the texture masks the draw path last
    // derived for this exact shader pair, valid while mask_metadata_generation
    // equals producer_shader_metadata_generation_ (0 = never). Keyed by the
    // handles themselves, so no setter must clear it.
    uint32_t mask_pixel_shader = 0;
    uint32_t mask_vertex_shader = 0;
    uint32_t used_texture_mask = 0;
    uint32_t vertex_texture_mask = 0;
    uint64_t mask_metadata_generation = 0;
  };

  struct NativeVertexDeclaration {
    uint32_t handle = 0;
    uint64_t generation = 0;
    uint64_t content_hash = 0;
    uint32_t maximum_stream = 0;
    std::vector<VertexElement> elements;
  };

  struct NativeFixedFunctionState {
    uint32_t depth_enable = 0;
    uint32_t depth_function = 0;
    uint32_t depth_write_enable = 0;
    uint32_t depth_clamp_enable = 0;
    uint32_t clip_control = 0;
    uint32_t user_clip_plane_enable_mask = 0;
    std::array<uint32_t, 4> clip_plane_bits{};
    uint32_t negative_one_to_one_clip_space = 0;
    uint32_t cull_mode = 0;
    uint32_t polygon_mode = 0;
    uint32_t blend_enable = 0;
    std::array<uint32_t, kRenderTargetCount> blend_controls{};
    uint32_t source_blend = 0;
    uint32_t destination_blend = 0;
    uint32_t blend_operation = 0;
    uint32_t source_blend_alpha = 0;
    uint32_t destination_blend_alpha = 0;
    uint32_t blend_operation_alpha = 0;
    std::array<float, 4> blend_constants{};
    uint32_t alpha_test_enable = 0;
    uint32_t alpha_function = 0;
    float alpha_reference = 0.0f;
    // Xenos RB_COLORCONTROL bit 4. This is deliberately captured separately
    // from alpha test: foliage may request alpha-to-mask while alpha test is
    // disabled.
    uint32_t alpha_to_mask_enable = 0;
    // Native shader layout: four RB_COLORCONTROL offsets in bits 0-7 and the
    // enable in bit 8. This remains dynamic and is not a pipeline-key field.
    uint32_t alpha_to_mask = 0;
    uint32_t stencil_enable = 0;
    uint32_t two_sided_stencil = 0;
    uint32_t stencil_fail = 0;
    uint32_t stencil_depth_fail = 0;
    uint32_t stencil_pass = 0;
    uint32_t stencil_function = 0;
    uint32_t stencil_reference = 0;
    uint32_t stencil_mask = 0;
    uint32_t stencil_write_mask = 0;
    uint32_t back_stencil_reference = 0;
    uint32_t back_stencil_mask = 0;
    uint32_t back_stencil_write_mask = 0;
    uint32_t ccw_stencil_fail = 0;
    uint32_t ccw_stencil_depth_fail = 0;
    uint32_t ccw_stencil_pass = 0;
    uint32_t ccw_stencil_function = 0;
    uint32_t scissor_enable = 0;
    uint32_t slope_scaled_depth_bias_bits = 0;
    uint32_t depth_bias_bits = 0;
    bool depth_bias_enable = false;
    bool depth_bias_representable = true;
    uint32_t color_write_mask = 0;
    uint32_t sample_mask = 0xFFFFu;
    std::array<uint32_t, 6> viewport_bits{};
    std::array<int32_t, 4> scissor{};

    bool operator==(const NativeFixedFunctionState&) const = default;
  };

  // gta4_quest_raw_refs: enable_shared_from_this, as on the resources, for
  // ResourceRef::share (snapshots come from allocate_shared; pipeline_state_
  // itself is never shared and its copies start unshared).
  struct NativePipelineState : std::enable_shared_from_this<NativePipelineState> {
    // Not an aggregate (the base's constructor is protected): `= {}` stays a
    // value-initialization, exactly as before.
    NativePipelineState() = default;
    struct VertexStream {
      uint32_t buffer = 0;
      uint32_t offset = 0;
      uint32_t stride = 0;
      uint32_t stride_words = 0;
    };

    std::array<uint32_t, kTextureStageCount> textures{};
    std::array<SurfaceDescriptor, kRenderTargetCount> render_targets{};
    std::array<VertexStream, kVertexStreamCount> vertex_streams{};
    uint32_t pixel_shader = 0;
    uint32_t vertex_shader = 0;
    const NativeShader* pixel_shader_resource = nullptr;
    const NativeShader* vertex_shader_resource = nullptr;
    uint32_t vertex_declaration = 0;
    std::shared_ptr<const NativeVertexDeclaration> vertex_declaration_resource;
    SurfaceDescriptor depth_stencil{};
    uint32_t depth_stencil_trace_wrapper = 0;
    uint32_t depth_stencil_trace_caller = 0;
    uint32_t index_buffer = 0;
    uint64_t version = 0;
    // Store runs only on snapshots (recorder GetOrCreateDrawPipeline, and the
    // worker prewarm when not pipelined); pipeline_state_ itself is never
    // stored into, so its copies carry count_ == 0.
    mutable NativePipelineLookupMemo<NativeFixedFunctionState, kRenderTargetCount, VkPipeline>
        pipeline_lookup_memo;
    // Recorder-only memos of the shader-name classifications behind GPU range
    // attribution (string searches over both filenames); 0xFFFF: not computed.
    mutable uint16_t translucent_range_memo = 0xFFFF;
    mutable uint16_t shader_category_memo = 0xFFFF;
  };

  struct NativePersistentBufferEntry;

  // gta4_quest_raw_refs: enable_shared_from_this lets a holder that outlives
  // the frame own a buffer a command references raw (ResourceRef::share).
  // Buffers are only created by std::make_shared.
  struct NativeBufferResource : std::enable_shared_from_this<NativeBufferResource> {
    struct ConvertedVertexPayload {
      uint64_t declaration_hash = 0;
      uint64_t shader_hash = 0;
      uint32_t stream = 0;
      uint32_t stream_offset = 0;
      uint32_t stride = 0;
      std::vector<uint8_t> payload;
      uint32_t created_frame = 0;
      uint32_t last_used_frame = 0;
    };

    uint32_t handle = 0;
    uint32_t flags = 0;
    uint32_t guest_address = 0;
    uint32_t guest_size = 0;
    uint64_t content_hash = 0;
    uint64_t generation = 0;
    uint32_t created_frame = 0;
    mutable std::atomic<uint32_t> last_used_frame{0};
    mutable std::atomic<size_t> shadow_validation_offset{0};
    // gta4_quest_buffer_watch: producer only (command_capture_mutex_).
    // Non-zero: the write-watch serial read before the guest range was
    // write-protected, after which the guest bytes were proved equal to
    // `payload` in full; quest_watch_physical is the range's guest physical
    // address. Zero: not proved (today's sampled sweep).
    mutable uint64_t quest_watch_serial = 0;
    mutable uint32_t quest_watch_physical = 0;
    // Producer only: arming was refused for good (not physical memory, pages
    // not read-write or not committed in this alias, handle arm limit); the
    // buffer keeps today's sweep without retrying every frame.
    mutable bool quest_watch_refused = false;
    // S4 X1 (gta4_quest_xf, quest/cpu/xf_cuts.inc), both in the padding before `payload` (no layout change: offsets
    // 77 and 78, payload at 80):
    // - lifetime canary: kQuestXfCanaryAlive from construction, kQuestXfCanaryDead from the destructor. Read only by
    //   the gta4_quest_xf self-check (the frame clear and the worker, on the stream resources of every command /
    //   expanded record, while a weak quarantine keeps the storage of evicted owners); nc 16 poisons and restores it;
    // - quest_xf_holds: the owning references X holds (node owners and owner bundles; counted after the reference
    //   is taken, uncounted before it goes), so buffer reclamation knows today's use_count (reclaim_blocked).
    static constexpr uint8_t kQuestXfCanaryAlive = 0xA1u;
    static constexpr uint8_t kQuestXfCanaryDead = 0xDEu;
    mutable std::atomic<uint8_t> quest_xf_canary{kQuestXfCanaryAlive};
    mutable std::atomic<uint16_t> quest_xf_holds{0};
    ~NativeBufferResource() { quest_xf_canary.store(kQuestXfCanaryDead, std::memory_order_relaxed); }
    std::vector<uint8_t> payload;
    // Built only by the single render worker. Keeping conversions with the
    // immutable source generation makes their lifetime follow the guest
    // resource and avoids repeating format/endian conversion every frame.
    mutable std::vector<ConvertedVertexPayload> converted_vertex_payloads;
    mutable std::vector<uint8_t> host_index16_payload;
    mutable std::vector<uint8_t> host_index32_payload;
    mutable NativeTriangleFanCache triangle_fan_cache;
    // Recorder-only: host-endian index ranges reordered for the vertex cache
    // (NativeVertexCacheOptimizer), keyed by start << 32 | count.
    mutable std::unordered_map<uint64_t, std::shared_ptr<NativeVertexCacheRange>>
        vertex_cache_ranges;
    mutable NativeOwnerRetirementWatch<NativePersistentBufferEntry> persistent_retirement;
    // Recorder-only: the persistent buffer entry this resource resolved to
    // last (GetOrCreatePersistentBuffer), with its key's bytes and the map's
    // clear epoch. Entries are erased only after their owner expired, so the
    // pointer stays valid while this resource exists.
    mutable std::array<uint64_t, 6> persistent_memo_key{};
    mutable NativePersistentBufferEntry* persistent_memo_entry = nullptr;
    mutable uint64_t persistent_memo_epoch = 0;
  };

  enum class NativeTextureOrigin : uint8_t {
    kGuestSnapshot,
    kResolveOutput,
    kHostReplacement,
    kPackedDepthAlias,
  };

  struct NativeTextureImage;  // (moved up for NativeTextureResource::m45_image_hint, batch A)

  // gta4_quest_capture_pins: enable_shared_from_this lets a long-lived holder
  // (NativeTextureImage::source, ...) take a reference to the resource itself
  // instead of to a command's capture-pin frame. Resources are only created by
  // std::make_shared.
  struct NativeTextureResource : std::enable_shared_from_this<NativeTextureResource> {
    struct MipLevel {
      uint32_t level = 0;
      uint32_t width = 0;
      uint32_t height = 0;
      uint32_t depth = 1;
      uint32_t base_array_layer = 0;
      uint32_t layer_count = 1;
      uint32_t buffer_row_length = 0;
      uint32_t buffer_image_height = 0;
      size_t payload_offset = 0;
      size_t payload_size = 0;
    };

    // One subresource converted on the GPU (texture_detile_cs.glsl): its raw
    // guest bytes at raw_offset in payload become the converted bytes at
    // destination_offset (the offsets mip_levels describe).
    struct DetileJob {
      size_t raw_offset = 0;
      size_t destination_offset = 0;
      uint32_t block_width = 0;
      uint32_t block_height = 0;
      uint32_t depth = 1;
      uint32_t pitch_h = 0;
      uint32_t pitch_v = 0;
      uint32_t flags = 0;  // bit 0 tiled, bit 1 3D, bits 4-5 endian, bits 8-12 log2(block bytes)
      uint32_t packed_x = 0;
      uint32_t packed_y = 0;
      uint32_t destination_pitch = 0;
      uint32_t destination_slice = 0;
    };

    uint32_t handle = 0;
    uint64_t content_hash = 0;
    uint64_t generation = 0;
    xenos::xe_gpu_texture_fetch_t fetch{};
    TextureInfo info{};
    // With detile_jobs, payload holds raw guest bytes (gta4_native_gpu_detile)
    // and the converted texels (converted_payload_size bytes) are produced on
    // the GPU before the image copies.
    std::vector<uint8_t> payload;
    std::vector<DetileJob> detile_jobs;
    size_t converted_payload_size = 0;
    // gta4_native_gpu_detile_validate: the CPU conversion, compared with the
    // GPU's output once its frame has completed.
    std::shared_ptr<const std::vector<uint8_t>> detile_reference;
    std::vector<MipLevel> mip_levels;
    NativeTextureOrigin origin = NativeTextureOrigin::kGuestSnapshot;
    uint64_t virtual_lifetime = 0;
    bool gpu_produced = false;
    std::shared_ptr<const NativeTextureResource> packed_depth_source;
    bool vector_font_replacement = false;
    uint32_t vector_font_id = 0;
    // Render worker only: the assembly epoch in which this resource's
    // generations were last added to assembly_texture_protection_.
    mutable uint32_t assembly_protection_epoch = 0;
    // The latest assembly epoch whose commands read this resource, written by
    // the render worker (atomic_ref) and read by the recorder; never decreases.
    mutable uint32_t assembly_read_epoch = 0;
    // gta4_quest_producer_stamped_protection: the producer epoch in which this
    // resource's generations were last published to the queue protection sets;
    // producer only, under command_capture_mutex_.
    mutable uint32_t quest_producer_protection_epoch = 0;
    // gta4_quest_m45_texture_image_hint: render worker only (GetOrCreateTextureImage). The image
    // native_texture_images_.find(generation) returned while native_texture_images_epoch_ was
    // m45_image_hint_epoch (0: none); never dereferenced once the epoch has moved on.
    mutable NativeTextureImage* m45_image_hint = nullptr;
    mutable uint64_t m45_image_hint_epoch = 0;
  };

#if defined(__ANDROID__)
  // Created with make_shared<SnapshotTexture>, so the concrete destructor
  // runs on the last strong release even through a base shared_ptr.
  struct SnapshotTexture final : NativeTextureResource {
    explicit SnapshotTexture(const std::shared_ptr<SnapshotStorage>& owner) : storage(owner) {}
    ~SnapshotTexture() { storage->Return(payload); }
    std::shared_ptr<SnapshotStorage> storage;
  };
  const std::shared_ptr<SnapshotStorage> snapshot_storage_ = std::make_shared<SnapshotStorage>();
#endif

  struct SynchronousCommand {
    std::mutex mutex;
    std::condition_variable condition;
    TextureLockResult result{};
    bool complete = false;
    bool succeeded = false;
  };

  struct NativeDeviceSnapshot {
    std::shared_ptr<const std::vector<uint8_t>> storage;

    size_t size() const { return storage ? storage->size() : 0; }
    const uint8_t* data() const { return storage ? storage->data() : nullptr; }
    const uint8_t& operator[](size_t index) const { return (*storage)[index]; }
    operator const std::vector<uint8_t>&() const {
      static const std::vector<uint8_t> kEmpty;
      return storage ? *storage : kEmpty;
    }
  };

  struct NativeShaderState : std::enable_shared_from_this<NativeShaderState> {
    std::shared_ptr<const ConstantStateVersion> vertex_constants;
    std::shared_ptr<const ConstantStateVersion> pixel_constants;
    uint32_t vertex_booleans = 0;
    uint32_t pixel_booleans = 0;
    StateVersionVector versions{};
  };

  struct NativeShaderConstantDelta {
    ConstantPayloadDelta vertex_constants;
    ConstantPayloadDelta pixel_constants;
    std::array<uint32_t, 2> booleans{};
    bool booleans_present = false;
    bool compare_snapshot = false;
  };

  struct NativeDeviceConstantState {
    NativeDeviceConstantState(size_t vertex_size, size_t pixel_size)
        : vertex_constants(vertex_size), pixel_constants(pixel_size) {}

    AuthoritativeConstantState vertex_constants;
    AuthoritativeConstantState pixel_constants;
    AuthoritativeScalarState<std::array<uint32_t, 2>> booleans;
    StateVersionVector versions{};
  };

  struct NativeRoomLightInputBinding {
    uint32_t texture_stage = UINT32_MAX;
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    uint64_t image_lifetime = 0;
    VkSamplerCreateInfo sampler_info{};
  };

  // (struct NativeTextureImage is declared before NativeTextureResource: batch A)
  struct CapturePinFrame;
  // gta4_quest_lean, quest/lean/lean_builder.inc: the lean record built in the
  // shadow of the old capture (a 128-byte POD in the producer's frame arena)
  // and the interned objects it points to.
  using QuestLeanId = uint64_t;  // monotonic, never reused (the recorder memo key of P4)
  struct QuestLeanDraw;
  struct QuestLeanInterned;
  struct QuestLeanTargets;
  struct QuestLeanFixed;
  struct QuestLeanMaterial;
  struct QuestLeanTextureSet;
  struct QuestLeanStreamSet;
  struct QuestLeanLighting;
  // The interned ids of a draw's lean keys (0 = none), attached to the old
  // command while gta4_quest_lean is on; P4's recorder fast paths consume it.
  struct QuestDrawKey {
    QuestLeanId targets = 0;
    QuestLeanId fixed = 0;
    QuestLeanId material = 0;
    QuestLeanId texset = 0;
    QuestLeanId streamset = 0;
  };
  // quest/deferred/ nd_masks.inc: per command, beside QuestDrawKey. V0 fills the masks
  // only: the lean producer (mode 2, while gta4_quest_nd_census or an A-key run probe
  // wants them, g_quest_nd_masks_wanted) records the 64-byte groups of the VS / PS bank
  // its constant apply found dirty and the groups whose bytes really changed against
  // the previous draw of the device (QuestLeanSwapCopyChangedGroups); the worker copies
  // them into the expansion. link / eye / window fields are for V1/V2.
  struct NdCmd {
    static constexpr uint8_t kMasksValid = 1, kBoolChanged = 2, kBoolDirty = 4;
    uint64_t vs_changed = 0;
    uint64_t ps_changed = 0;
    uint64_t vs_dirty = 0;
    uint64_t ps_dirty = 0;
    uint8_t flags = 0;         // kMasksValid: the four masks and kBool* are real
    uint8_t link = 0;          // V2: continues the run of the previous command
    uint8_t eye_vis = 3;       // V1 D1: bit 0 visible L, bit 1 visible R; 3 = not tested
    uint8_t pad = 0;
    uint16_t record_k = 0;     // V2: member record of the run window
    uint32_t eye_serial = 0;   // V1: frame / window eye_vis was computed for
    uint32_t window_offset = UINT32_MAX;  // V2: run window (head), UINT32_MAX none
  };
  // gta4_quest_lean 2, quest/lean/lean_builder.inc: the lean records a queued
  // command carries (a span of its arena slot's records, captured after the
  // previous queued command and before this one). The worker expands them into
  // pooled commands at this command's intake, before its pending_state
  // remainder and its own switch. count 0: none.
  struct QuestLeanSpan {
    uint32_t first = 0;
    uint32_t count = 0;
    uint32_t frame = 0;  // the lean frame of the records (arena slot = frame % 4)
    uint8_t slot = 0;    // its arena slot
    uint8_t flags = 0;   // kQuestLeanSpanFlag*
    uint16_t pad = 0;
  };
  // The span carrier the producer queues after gta4_quest_lean_flush records
  // without an old command: no switch case, so the worker never retains it
  // (its pins / pending state / span go through the normal intake).
  static constexpr CommandType kQuestLeanFlushCommand = CommandType(62);
  // Track C C-1 live (quest/ndp/ndp.inc, ndp_live.inc; gta4_quest_c bit 1024): the render worker's carrier of a run
  // of native atlas draws -- [quest_ndp_first, + quest_ndp_count) of the frame's native list, which the recorder
  // records from their records at this frame position. Never queued (the worker makes and retains it).
  static constexpr CommandType kQuestNdpCarrierCommand = CommandType(63);
  // Worker (P3): where an expanded span landed in the assembled frame (O7/P5).
  struct QuestLeanSpanEntry {
    uint32_t insert_index = 0;  // assembly_frame_.size() before the expansion
    uint32_t first = 0;
    uint32_t count = 0;
    uint32_t frame = 0;
  };
  // gta4_quest_lean_stats, quest/lean/lean_stats.inc: the keys a lean capture
  // would intern for this draw, written only while the stats are latched on
  // (all zero otherwise, and then nothing reads them). Producer fields are
  // sampled at capture, worker fields at assembly.
  // key fix: the per-stage keys (stage-xf) live out of line, allocated by the
  // producer only while the stats are on (null otherwise).
  struct QuestLeanStageKeys;
  struct QuestLeanStatsKeys {
    uint64_t fixed_raw = 0;      // producer: XXH3 of the ~38 raw fixed-state words
    // producer: capture epochs sampled before the first capture of this
    // command; 0 (no O8 on that key) when an epoch moved during the capture.
    uint64_t texture_epoch = 0;
    uint64_t buffer_epoch = 0;
    uint64_t surface_epoch = 0;  // producer: quest_surface_epoch_ (before the capture)
    // producer (key fix): folds of the PER-HANDLE capture epochs of the handles
    // this command captured (read right before each capture, checked again at
    // its end; 0 = an epoch moved meanwhile, no O8 on that key): every used
    // texture stage (packed aliases with their depth source), the static stages
    // only (not GPU-produced / packed), streams + IB.
    uint64_t texture_handle_epoch = 0;
    uint64_t texture_static_epoch = 0;
    uint64_t buffer_handle_epoch = 0;
    // producer (key fix, O8 stage-xf): per used stage, (stage, handle, 24-byte
    // fetch, that handle's epoch, session, texture resets) -- never anything
    // the capture returned -- and, for a packed alias, the same plus its depth
    // source's handle and epoch. Null while the stats are off.
    std::shared_ptr<const QuestLeanStageKeys> stages;
    uint64_t material = 0;       // worker: VS/PS/declaration/strides (+ shader epoch)
    uint64_t targets_full = 0;   // worker: the 5 captured surface descriptors
    uint64_t texset_gen = 0;     // worker: used stages' handle, generation, 24-byte fetch
    uint32_t frame = 0;          // worker: stats frame serial
    uint32_t resolve_interval = 0;  // worker: resolves/handoffs before it in its frame
    bool dynamic_textures = false;  // worker: a used stage samples a GPU-produced image
    bool candidate = false;         // worker: lean candidate (O8 runs on these only)
    bool producer_stamped = false;  // producer: captured with the stats latched on
    // producer (key fix): false for draws of the first producer frame after an
    // off->on switch (other threads may still miss per-handle events then):
    // repeats are counted, the worker's O8 tables skip them.
    bool o8_ready = false;
  };
  struct NativeCommand;  // The three parts below
  // quest/cpu/r113_a.inc: a command is three base parts, laid out in this order; every field keeps its
  // name (accessed as before through the derived NativeCommand), only its offset changed:
  //   NativeCommandHot  -- what the producers (the title capture, the worker's lean expansion) write and
  //                        the recorder / worker read for every draw, contiguous from offset 0;
  //   NativeCommandRaw  -- storage without initializers (never touched by construction): the R1 facts box
  //                        (hot: it directly follows the hot part) and the protected generations;
  //   NativeCommandCold -- fields a lean expansion never writes and the recorder does not read per draw.
  // The pool's prefetch v2 (gta4_quest_r113 bit 1) fetches the slot header's line first and, for the
  // expansion pool, the lines of [0, kQuestPoolHotBytes) only. Keep new per-draw fields in the hot part.
  struct NativeCommandHot {
    // User-provided so pool construction does not zero the whole command before running the member
    // initializers below.
    NativeCommandHot() {}
    // Layout: a command is ~4 KB and the recorder walks the frame's commands
    // several times, so it is bound by first touches. The small fields every
    // walk reads for every command come first and share a few cache lines;
    // dynamic state, descriptor indices and resource pointers follow; the large
    // per-stage arrays the recorder rarely reads come last.
    CommandType type = CommandType::kPresent;
    bool bindings_prepared = false;
    uint8_t temporal_composite_mode = 0;
    // Render-worker-only result; captured guest state stays immutable.
    mutable bool split_postfx_applied = false;
    RenderPhase render_phase = RenderPhase::kUnknown;
    uint32_t render_phase_object = 0;
    uint32_t used_texture_mask = 0;
    uint32_t failed_texture_mask = 0;
    uint32_t realized_image_mask = 0;
    uint32_t realized_sampler_mask = 0;
    uint32_t guest_null_texture_mask = 0;
    // The image views this draw samples (quest_stereo read
    // taint: a pass that samples an eye image renders per eye).
    std::array<VkImageView, kTextureStageCount> quest_sampled_views{};
    // quest/gbar/m1vs_logic.h, proof point 1: stages whose descriptor the full binding path of walk
    // quest_m58_vs_walk (PrepareFrameTextures, m58_bind_walk_) wrote with the prepared image's OWN view (no planned
    // swap, no D5 alias, no temporal scene binding). Written only while item C's cvars are armed; any other path /
    // walk leaves a stale stamp = unproven (the gate refuses). Log / gate input only.
    uint32_t quest_m58_vs_direct = 0;
    uint64_t quest_m58_vs_walk = 0;
    // Index into planned_resolve_swaps_ when PrepareFrameTextures planned this
    // resolve as an image swap (A2); UINT32_MAX otherwise.
    uint32_t resolve_swap = UINT32_MAX;
    uint32_t temporal_scene_stage = UINT32_MAX;
    NativeCommandBytes bytes;
    // gta4_quest_raw_refs: owning while the cvar is off; on, raw references
    // held alive by the frame's pins (see ResourceRef).
    ResourceRef<NativeShaderState> shader_state;
    ResourceRef<NativePipelineState> pipeline_state;
    ResourceRef<NativeBufferResource> index_buffer;
    NativeTextureImage* temporal_scene_binding = nullptr;
    // Hash of the texture inputs PrepareFrameTextures compares between draws
    // (used mask; per used stage the pipeline's texture handle, the texture
    // resource and its fetch words), taken on the render worker. 0 = none.
    uint64_t texture_inputs_signature = 0;
    // gta4_quest_compact_shared_key: set by PrepareFrameTextures wherever it
    // writes the descriptor index arrays (a new id) or copies them from another
    // draw (that draw's id), so equal ids mean equal arrays. 0 = none (off,
    // cached backend, failed draw).
    uint64_t quest_binding_id = 0;
    // Hash of NativePipelineMemoState(fixed_function_state), taken on the
    // render worker, so the recorder's pipeline memo compares one word instead
    // of the whole fixed state. 0 = none (anything that edits a command's
    // fixed state afterwards must clear it).
    uint64_t pipeline_memo_signature = 0;
    // T5 (b)/(d)/(e): render-worker hints for the recorder
    // (QuestWriteRecorderHints), each written only while its cvar is on and
    // valid only while quest_hint_state equals pipeline_state.get() (the
    // snapshot they were derived from; snapshots are immutable). 0 = none.
    const NativePipelineState* quest_hint_state = nullptr;
    // (b) hash of VS/PS/declaration pointers and content hashes plus all
    // stream strides (what draw_pipeline_cache_ verifies besides fixed state
    // and context).
    uint64_t quest_pipeline_identity = 0;
    // (d) the declaration content hash and VS input signature hash of the
    // persistent vertex buffer key (valid when quest_stream_hashes_valid).
    uint64_t quest_stream_declaration_hash = 0;
    uint64_t quest_stream_shader_hash = 0;
    // (e) GetRequiredVertexStreams(*pipeline_state): bit 31 computed, bit 30
    // it returned false, bits 0..16 the required-stream mask.
    uint32_t quest_required_streams = 0;
    bool quest_stream_hashes_valid = false;
    // Hash of the constant prefix this draw uploads, taken on the render
    // worker so the recorder (the slowest stage) need not; 0 bytes: none.
    uint64_t vertex_constants_upload_hash = 0;
    uint64_t pixel_constants_upload_hash = 0;
    uint32_t vertex_constants_upload_bytes = 0;
    uint32_t pixel_constants_upload_bytes = 0;
    // Constants the render worker already wrote into its constant ring
    // (WriteWorkerRingConstants): byte offsets into the ring, valid only for
    // ring frame worker_ring_serial; 0 = the recorder's frame arena path.
    uint32_t worker_vertex_constants_offset = 0;
    uint32_t worker_pixel_constants_offset = 0;
    uint32_t worker_ring_serial = 0;
    uint32_t descriptor_page = UINT32_MAX;
    uint32_t descriptor_copy = 0;
    uint64_t image_descriptor_epoch = 0;
    uint64_t sampler_descriptor_epoch = 0;
    uint64_t cached_descriptor_epoch = 0;
    uint64_t environmental_data_hash = 0;
    std::shared_ptr<const EnvironmentalDataV2> environmental_data;
    std::array<VkDescriptorSet, 1> draw_descriptor_sets{};
    // Checked for every command by the recorder's merge scans.
    std::shared_ptr<const FireTraceContext> fire_trace;
    std::shared_ptr<const BulbSourceSnapshot> bulb_trace;
    std::shared_ptr<PhoneTraceContext> phone_trace;
    std::shared_ptr<TvTraceContext> tv_trace;
    std::shared_ptr<const NativeTextureResource> resolve_destination;
    std::shared_ptr<const NativeTextureResource> depth_handoff_source;
    std::shared_ptr<const NativeTextureResource> present_source;
    std::shared_ptr<const NativeTextureResource> postfx_half_scene;
    std::shared_ptr<const TemporalCommand> temporal_instance;
    std::shared_ptr<NativeCommand> temporal_prefilter;
    LightingContext lighting{};
    uint32_t light_trace_id = 0;
    uint32_t light_trace_technique = 0xFFFFFFFFu;
    uint32_t light_trace_mode = 0;
    DirtyStateComponentMask dirty_components = 0;
    // Dynamic state and the pipeline's fixed state.
    NativeFixedFunctionState fixed_function_state{};
    // Copied into the shared-constant key for every draw.
    std::array<uint32_t, kTextureStageCount> texture_descriptor_indices{};
    std::array<uint32_t, kTextureStageCount> sampler_descriptor_indices{};
    // Read per used stream / stage only.
    std::array<ResourceRef<NativeBufferResource>, kVertexStreamCount> vertex_buffers{};
    std::array<ResourceRef<NativeTextureResource>, kTextureStageCount> textures{};
    std::array<NativeBindingRealization, kTextureStageCount> binding_realization{};
    std::array<xenos::xe_gpu_texture_fetch_t, kTextureStageCount> texture_fetches{};
    uint64_t captured_fixed_function_state_hash = 0;
    uint64_t recorded_fixed_function_state_hash = 0;
    uint64_t captured_vertex_constants_hash = 0;
    uint64_t captured_pixel_constants_hash = 0;
    uint64_t vertex_constants_hash = 0;
    uint64_t pixel_constants_hash = 0;
    uint64_t released_texture_generation = 0;
    // Diagnostic-only producer identity. These fields are native sidecars,
    // not part of the title command ABI, and let traces prove whether a title
    // frame was split before its Present command reaches the render worker.
    // (R11 R6: hot -- the lean expansion copies them from its carrier.)
    uint64_t diagnostic_submit_sequence = 0;
    uint32_t diagnostic_producer_epoch = 0;
    // (R11 R6: hot -- written by every lean expansion.)
    std::array<SurfaceDescriptor, kRenderTargetCount> snapshot_render_targets{};
    SurfaceDescriptor snapshot_depth_stencil{};
    // The interned key ids of this draw (see QuestDrawKey).
    QuestDrawKey quest_draw_key{};
    NdCmd nd_cmd{};  // masks valid only while wanted, see NdCmd
    // The owner and stamp of nd_facts_box (NativeCommandRaw, right after this part); see there.
    const void* nd_facts_owner = nullptr;
    uint8_t nd_facts_stamp = 0;
    // An expansion's record identity (lean frame << 32 | record + 1), checked
    // by O7 at the frame clear; 0 for every other command.
    uint64_t quest_lean_record = 0;
    // SDC SR1 (gta4_quest_sdc bit 1024): the item id of a static model command's record
    // (quest_xr::SdcTagNext), written by every lean expansion; 0 = not a static record / the mode is off.
    uint64_t quest_sdc_item = 0;
    // Compare mode (gta4_quest_raw_refs 2) only: the producer pin frame serial
    // open when this command was captured, checked against the pin frames
    // already released (QuestPinLifetimeViolated); 0 otherwise. (Read by the
    // worker for every queued command.)
    uint64_t quest_pin_serial = 0;
  };
  struct NativeCommandRaw {
    // No initializers: construction leaves this storage as it is (the pool's
    // recycling never writes it).
    // gta4_quest_r112 bit 8, quest/deferred/nd_af_lite.inc: the A-full run facts (an NdDrawFacts, opaque
    // here) the render worker took for this command, valid only while nd_facts_stamp is non-zero (1 |
    // the worker's dyn_m0 latch << 1) and nd_facts_owner is this very command (a copy -- the recorder's
    // probe / diagnostic variants edit theirs -- never uses them); the recorder takes `page` and
    // `isolated` from the command again (it writes their inputs itself). The stamp and the owner start
    // at 0 / null for every (re)constructed command.
    static constexpr size_t kNdFactsBoxBytes = 192;
    alignas(8) unsigned char nd_facts_box[kNdFactsBoxBytes];
    // Texture generations retained for this command when it was queued, so
    // the worker's release walks a dense array instead of chasing every
    // texture slot's resource again (under the queue lock). Valid up to
    // protected_generation_count (NativeCommandCold).
    static constexpr uint32_t kProtectedGenerationCapacity = 16;
    mutable std::array<uint64_t, kProtectedGenerationCapacity> protected_generations;
  };
  struct NativeCommandCold {
    std::shared_ptr<SynchronousCommand> synchronous;
    mutable uint8_t protected_generation_count = 0;
    mutable bool protected_generations_overflow = false;
    // Filled before the queue lock is taken (CollectTextureProtection).
    mutable bool protected_generations_collected = false;
    // gta4_quest_producer_stamped_protection: the producer epoch this command
    // was captured in; 0 before the cvar was ever on. Read by the worker when
    // it takes the command from the queue.
    uint32_t quest_protection_epoch = 0;
    // gta4_quest_raw_refs: producer pin frames closed before this command was
    // queued. The worker moves them into the frame it assembles
    // (QuestTakeCarriedPins), so commands in a frame hold none.
    std::shared_ptr<CapturePinFrame> quest_pins;
    // Compare mode only: the fields that would hold raw references with
    // gta4_quest_raw_refs 1 (bits: NativeCommand::kQuestCompare*), checked against their resources'
    // other holders when the frame is cleared (QuestReleaseFramePins); 0 otherwise.
    uint64_t quest_compare_raw_mask = 0;
    // Fields the recorder does not read for every draw, kept after the ones it
    // does: a command is ~4 KB and recording is bound by its first touches.
    GpuPassOrigin gpu_pass_origin{};
    profile::CommandTransport profile_transport;
    std::vector<uint8_t> payload;
    NativeDeviceSnapshot device_snapshot;
    NativeShaderConstantDelta shader_constant_delta;
    // Diagnostic-only heap sidecar captured by normal descriptor realization.
    std::shared_ptr<std::vector<NativeRoomLightInputBinding>> room_light_input_bindings;
    // quest/deferred/nd_capture.inc: the producer's copy of a light-role draw's
    // guest record and light list; null while gta4_quest_nd_light is 0.
    std::shared_ptr<const ::quest_nd::NdProducerLight> quest_nd_light;
    // Raw title state commands (Set* bytes, each with its header) submitted
    // since the previous queued command. The worker applies them, in order,
    // before this command, exactly as if each had been queued on its own.
    std::vector<uint8_t> pending_state;
    // gta4_quest_lean_stats: stats-only, zero while off.
    QuestLeanStatsKeys quest_lean_keys{};
    // gta4_quest_lean_state 1, quest/lean/lean_state.inc: the synthesized Set*
    // stream for the worker's shadow pipeline state (in the format of
    // pending_state), its reset epoch and flags; the stream is empty in modes 0
    // and 2, the flags 0 in mode 0 (mode 2: at most the declaration-check
    // flag).
    std::vector<uint8_t> quest_lean_state_shadow;
    uint32_t quest_lean_state_epoch = 0;
    uint8_t quest_lean_state_flags = 0;
    // quest/present/present_stale.inc: a Present's source selection by the producer (present_stale_logic.h
    // kPsSel*: direct / fetch-fallback); 0 otherwise.
    uint8_t quest_present_selection = 0;
    uint8_t quest_present_dirty = 0;  // the selected resource was dirty (fetch-fallback only)
    // Modes 1/2: the SetVertexDeclaration handle a sync emitted for an
    // interned declaration and that content's hash (XXH3 as
    // RegisterVertexDeclaration's content_hash); the worker checks what it
    // resolved (valid with the declaration-check flag only).
    uint32_t quest_lean_state_declaration_handle = 0;
    uint64_t quest_lean_state_declaration_hash = 0;
    // gta4_quest_lean 1, quest/lean/lean_builder.inc: the lean record built
    // beside this draw's old capture (sidecar into the producer's frame arena;
    // the worker checks oracle O1 on it once and clears it), and on a Present
    // the lean frame it closes (the worker's arena release). All zero/null
    // while off. (The interned key ids: quest_draw_key, NativeCommandHot.)
    const QuestLeanDraw* quest_lean_shadow = nullptr;
    uint32_t quest_lean_frame = 0;
    uint32_t quest_lean_frame_records = 0;  // Present: records of the frame it closes (O1 lost)
    // gta4_quest_lean 2: the lean records this command carries (see
    // QuestLeanSpan); zero while off.
    QuestLeanSpan quest_lean_span{};
    // P3 audit: an old draw/clear whose worker bank is compared with a full
    // device snapshot (ApplyShaderConstantDelta); false otherwise.
    bool quest_lean_old_check = false;
    // Track C C-1 live (kQuestNdpCarrierCommand only): the run of the frame's native list this carrier stands for, and
    // its flags (quest/ndp/ndp.inc kNdpCarrier*: mirror = an O-CL sample, the joined records are ALSO expanded behind
    // it and quest_ndp_count of them follow it).
    uint32_t quest_ndp_first = 0;
    uint32_t quest_ndp_count = 0;
    uint8_t quest_ndp_flags = 0;
  };
  struct NativeCommand : NativeCommandHot, NativeCommandRaw, NativeCommandCold {
    // User-provided so pool construction does not zero the whole ~4 KB
    // command before running the member initializers of its parts.
    NativeCommand() {}
    // Retirement re-initializes pooled commands in place: everything is
    // destroyed and default-constructed again, except that the constant delta
    // buffers keep a bounded capacity, so the next draw captured into this
    // slot does not allocate them.
    void RecycleInPlace() {
      constexpr size_t kKeptBytes = 1024;
      const auto keep = [](auto& buffer) {
        auto kept = std::move(buffer);
        kept.clear();
        if (kept.capacity() * sizeof(kept[0]) > kKeptBytes) kept = {};
        return kept;
      };
      auto vertex_ranges = keep(shader_constant_delta.vertex_constants.ranges);
      auto vertex_payload = keep(shader_constant_delta.vertex_constants.payload);
      auto pixel_ranges = keep(shader_constant_delta.pixel_constants.ranges);
      auto pixel_payload = keep(shader_constant_delta.pixel_constants.payload);
      auto kept_pending_state = keep(pending_state);
      std::destroy_at(this);
      std::construct_at(this);
      pending_state = std::move(kept_pending_state);
      shader_constant_delta.vertex_constants.ranges = std::move(vertex_ranges);
      shader_constant_delta.vertex_constants.payload = std::move(vertex_payload);
      shader_constant_delta.pixel_constants.ranges = std::move(pixel_ranges);
      shader_constant_delta.pixel_constants.payload = std::move(pixel_payload);
    }
    // The bytes of the hot part plus the R1 box (NativeCommandRaw starts with it): what the
    // expansion pool's prefetch v2 fetches (native_owned_commands.h). The layout itself (Hot at 0,
    // Raw at sizeof(Hot), Cold after) is checked once per check-1 window (R113R6CheckLayout in
    // quest/cpu/r113_a.inc).
    static constexpr size_t kQuestPoolHotBytes = sizeof(NativeCommandHot) + NativeCommandRaw::kNdFactsBoxBytes;
    // Compare mode only (quest_compare_raw_mask): the bits of the fields that would hold raw references.
    static constexpr uint32_t kQuestCompareIndexBit = kVertexStreamCount;  // Vertex streams: 0..16.
    static constexpr uint32_t kQuestCompareShaderBit = kVertexStreamCount + 1;
    static constexpr uint32_t kQuestComparePipelineBit = kVertexStreamCount + 2;
    static constexpr uint32_t kQuestCompareTextureBit = 32;  // Texture stages: 32..57.
    static_assert(kQuestComparePipelineBit < kQuestCompareTextureBit &&
                  kQuestCompareTextureBit + kTextureStageCount <= 64);
    // A copy that outlives the frame (deferred frontbuffer resolve) owns what
    // its raw references name. No-op for owning ones. Returns the references
    // that could not be owned (must be 0).
    uint32_t QuestMakeRefsOwning() {
      uint32_t failures = !shader_state.MakeOwning();
      failures += !pipeline_state.MakeOwning();
      failures += !index_buffer.MakeOwning();
      for (auto& buffer : vertex_buffers) failures += !buffer.MakeOwning();
      for (auto& texture : textures) failures += !texture.MakeOwning();
      return failures;
    }
  };

  struct NativeUploadBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* mapping = nullptr;
    VkDeviceAddress device_address = 0;
    VkDeviceSize capacity = 0;
    VkDeviceSize allocation_size = 0;
    VkDeviceSize write_offset = 0;
    uint32_t memory_type = UINT32_MAX;
  };

  struct NativeRoomLightInputTexture {
    NativeRoomLightInputBinding binding;
    uint32_t probe_stage = UINT32_MAX;
    uint32_t descriptor_index = 0;
    uint32_t sampler_index = 0;
    uint32_t handle = 0;
    uint32_t address = 0;
    uint64_t generation = 0;
    uint64_t content_hash = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageAspectFlags aspect = 0;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkSampleCountFlagBits image_samples = VK_SAMPLE_COUNT_1_BIT;
    VkComponentMapping view_components{};
    VkImageSubresourceRange view_range{};
    VkImageViewType view_type = VK_IMAGE_VIEW_TYPE_2D;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t logical_width = 0;
    uint32_t logical_height = 0;
    uint32_t bytes_per_sample = 0;
    uint32_t block_extent = 1;
    uint32_t swizzle = 0;
    std::array<uint32_t, 6> fetch{};
    std::string status = "not-recorded";
    uint32_t packed_source_handle = 0;
    uint64_t packed_source_generation = 0;
    uint64_t packed_source_lifetime = 0;
    uint64_t packed_depth_serial = 0;
    uint64_t packed_stencil_serial = 0;
    uint32_t packed_resolve_frame = 0;
    bool packed_source_resolved = false;
  };

  struct NativeRoomLightInputs {
    std::shared_ptr<NativeRoomLightProbeReceipt> receipt;
    uint32_t frame = 0;
    uint32_t command_index = UINT32_MAX;
    uint32_t context = 0;
    uint32_t required_mask = 0;
    uint32_t captured_mask = 0;
    uint32_t recorded_required_mask = 0;
    uint32_t vertex_texture_mask = 0;
    uint32_t pixel_texture_mask = 0;
    uint32_t descriptor_backend = 0;
    uint32_t descriptor_page = UINT32_MAX;
    uint32_t descriptor_copy = 0;
    uint64_t image_descriptor_epoch = 0;
    uint64_t sampler_descriptor_epoch = 0;
    uint64_t cached_descriptor_epoch = 0;
    uint64_t draw_id = 0;
    uint64_t export_id = 0;
    uint64_t vertex_constants_hash = 0;
    uint64_t pixel_constants_hash = 0;
    uint32_t vertex_booleans = 0;
    uint32_t pixel_booleans = 0;
    std::shared_ptr<const std::vector<uint8_t>> vertex_constants;
    std::shared_ptr<const std::vector<uint8_t>> pixel_constants;
    std::vector<NativeRoomLightInputTexture> textures;
    bool scheduled_complete = false;
    std::string failure;
  };

  struct NativeContentProbeStage {
    std::shared_ptr<BulbProbeIdentity> bulb;
    std::shared_ptr<PhoneProbeIdentity> phone;
    std::shared_ptr<TvProbeIdentity> tv;
    bool valid = false;
    bool reserved = false;
    uint8_t kind = 0;
    uint8_t command_type = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageAspectFlags aspect = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mip_level = 0;
    uint32_t handle = 0;
    uint32_t address = 0;
    uint32_t command_index = UINT32_MAX;
    uint32_t texture_stage = UINT32_MAX;
    uint32_t checkpoint_ordinal = UINT32_MAX;
    uint32_t checkpoint_count = 0;
    uint32_t render_phase = 0;
    uint64_t draw_id = 0;
    uint64_t vertex_shader_hash = 0;
    uint64_t pixel_shader_hash = 0;
    uint32_t trace_wrapper = 0;
    uint32_t sample_count = 0;
    uint8_t vertical_band = 0;
    uint8_t vertical_band_count = 1;
    uint64_t resource_generation = 0;
    uint32_t provenance_handle = 0;
    uint32_t provenance_frame = 0;
    uint32_t provenance_command = UINT32_MAX;
    uint64_t provenance_serial = 0;
    uint32_t provenance_phase = 0;
    uint32_t provenance_kind = 0;
    NativeBlackAnomalyPolicy black_anomaly_policy = NativeBlackAnomalyPolicy::kIgnore;
    uint8_t reflection_family = 0;
    uint8_t reflection_role = 0;
    std::array<uint32_t, 4> texture_handles{};
    std::string_view diagnostic_category;
    std::string_view diagnostic_role;
  };

  // An array of probe stages held through a pointer: the frame-slot switch
  // swaps four pairs of probe buffers every frame, and swapping the inline
  // array moved 256 stages of three shared_ptrs each (~2% of the recorder).
  // A null pointer stands for all-default stages; access allocates.
  template <typename Stage, size_t Count>
  class NativeProbeStageArray {
   public:
    using Array = std::array<Stage, Count>;
    NativeProbeStageArray() = default;
    NativeProbeStageArray(const NativeProbeStageArray& other)
        : data_(other.data_ ? std::make_unique<Array>(*other.data_) : nullptr) {}
    NativeProbeStageArray(NativeProbeStageArray&& other) noexcept = default;
    NativeProbeStageArray& operator=(const NativeProbeStageArray& other) {
      if (this != &other) data_ = other.data_ ? std::make_unique<Array>(*other.data_) : nullptr;
      return *this;
    }
    NativeProbeStageArray& operator=(NativeProbeStageArray&& other) noexcept {
      data_.swap(other.data_);
      return *this;
    }
    friend void swap(NativeProbeStageArray& a, NativeProbeStageArray& b) noexcept {
      a.data_.swap(b.data_);
    }
    static constexpr size_t size() { return Count; }
    Stage& operator[](size_t index) { return Mutable()[index]; }
    const Stage& operator[](size_t index) const { return View()[index]; }
    auto begin() { return Mutable().begin(); }
    auto end() { return Mutable().end(); }
    auto begin() const { return View().begin(); }
    auto end() const { return View().end(); }

   private:
    Array& Mutable() {
      if (!data_) data_ = std::make_unique<Array>();
      return *data_;
    }
    const Array& View() const {
      static const Array kDefault{};
      return data_ ? *data_ : kDefault;
    }
    std::unique_ptr<Array> data_;
  };

  struct NativeContentProbeBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* mapping = nullptr;
    VkDeviceSize allocation_size = 0;
    uint32_t memory_type = UINT32_MAX;
    uint32_t pending_frame = 0;
    NativeProbeStageArray<NativeContentProbeStage, 256> stages{};
    std::shared_ptr<NativeRoomLightInputs> room_light_inputs;
  };

  struct NativeLightStencilHistogramStage {
    bool valid = false;
    bool before_setup = false;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t command_index = UINT32_MAX;
    uint32_t light_trace_id = 0;
    uint32_t light_trace_technique = 0xFFFFFFFFu;
    uint32_t light_trace_mode = 0;
    uint32_t depth_handle = 0;
    uint32_t depth_address = 0;
    uint64_t actual_image = 0;
    uint64_t surface_lifetime = 0;
    std::shared_ptr<NativeRoomLightProbeReceipt> room_receipt;
    uint64_t bulb_instance_id = 0;
    uint64_t draw_id = 0;
    uint64_t light_trace_record = 0;
    uint64_t vertex_shader_hash = 0;
    NativeFixedFunctionState fixed_function{};
  };

  struct NativeLightStencilHistogramBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* mapping = nullptr;
    VkDeviceSize capacity = 0;
    VkDeviceSize copy_stride = 0;
    VkDeviceSize allocation_size = 0;
    uint32_t memory_type = UINT32_MAX;
    uint32_t pending_frame = 0;
    std::array<NativeLightStencilHistogramStage, 2> stages{};
  };

  struct NativeLightColorDeltaStage {
    bool before_valid = false;
    bool after_valid = false;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t command_index = UINT32_MAX;
    uint32_t context = 0;
    uint32_t target_handle = 0;
    uint32_t target_address = 0;
    uint32_t recorded_target_handle = 0;
    uint32_t recorded_target_address = 0;
    uint32_t effective_mode = UINT32_MAX;
    uint64_t actual_image = 0;
    uint64_t surface_lifetime = 0;
    std::shared_ptr<NativeRoomLightProbeReceipt> room_receipt;
    uint32_t light_trace_technique = 0xFFFFFFFFu;
    uint32_t light_trace_mode = 0;
    uint64_t instance_id = 0;
    uint64_t draw_id = 0;
    uint64_t vertex_shader_hash = 0;
    uint64_t pixel_shader_hash = 0;
  };

  struct NativeLightColorDeltaBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* mapping = nullptr;
    VkDeviceSize capacity = 0;
    VkDeviceSize copy_stride = 0;
    VkDeviceSize allocation_size = 0;
    uint32_t memory_type = UINT32_MAX;
    uint32_t pending_frame = 0;
    NativeLightColorDeltaStage stage{};
  };

  static constexpr uint32_t kTranslucentQueryCapacity = 1024;

  struct NativeTranslucentQuery {
    bool valid = false;
    bool draw_recorded = false;
    std::shared_ptr<NativeRoomLightProbeReceipt> room_receipt;
    NativeRoomLightProbeKey room_key;
    uint32_t effective_mode = UINT32_MAX;
    uint32_t frame = 0;
    uint32_t command_index = UINT32_MAX;
    uint32_t render_phase = 0;
    uint64_t draw_id = 0;
    uint32_t light_trace_id = 0;
    uint32_t light_trace_technique = 0xFFFFFFFFu;
    uint32_t light_trace_mode = 0;
    uint64_t light_instance_id = 0;
    uint64_t light_trace_record = 0;
    uint32_t shader_override_pair_id = 0;
    uint64_t shader_variant_key = 0;
    uint64_t vertex_shader_hash = 0;
    uint64_t pixel_shader_hash = 0;
    uint32_t pixel_shader_specialization_constants_mask = 0;
    uint32_t pixel_shader_specialization_value = 0;
    bool pixel_shader_uses_late_module = false;
    uint32_t target_handle = 0;
    uint32_t target_address = 0;
    uint32_t depth_handle = 0;
    uint32_t depth_address = 0;
    NativeFixedFunctionState fixed_function{};
    std::string category;
    std::string variant;
    std::string shader_filename;
  };

  struct NativeTranslucentQueryState {
    VkQueryPool pool = VK_NULL_HANDLE;
    uint32_t pending_frame = 0;
    uint32_t pending_count = 0;
    // Frame-slot swaps must not materialize the full census on the render
    // worker's stack. Keep fixed-capacity indexed storage on the heap; moving
    // or swapping the state transfers only vector ownership.
    std::vector<NativeTranslucentQuery> queries =
        std::vector<NativeTranslucentQuery>(kTranslucentQueryCapacity);
  };
  static_assert(sizeof(NativeTranslucentQueryState) <= 64,
                "Query state must remain small enough for safe frame-slot swaps");

  static constexpr uint32_t kNativeGpuProfileQueryCapacity =
      uint32_t(performance::kMaximumGpuQueriesPerFrame);

  struct NativeGpuProfileSlice {
    performance::GpuRange range = performance::GpuRange::kUnattributed;
    uint32_t begin_query = UINT32_MAX;
    uint32_t end_query = UINT32_MAX;
    uint32_t attribution_region = UINT32_MAX;
  };

  struct NativeGpuProfileQueryResult {
    uint64_t timestamp = 0;
    uint64_t available = 0;
  };

  struct NativeGpuProfileFramePayload {
    VkQueryPool pool = VK_NULL_HANDLE;
    bool active = false;
    bool pending = false;
    bool detailed_gpu = false;
    uint32_t query_budget = 0;
    profile::FrameDetail detail;
    uint32_t frame = 0;
    uint32_t query_count = 0;
    uint32_t dropped_spans = 0;
    uint32_t frame_begin_query = UINT32_MAX;
    uint32_t current_range_begin_query = UINT32_MAX;
    performance::GpuRange current_range = performance::GpuRange::kUnattributed;
    uint32_t current_attribution_region = UINT32_MAX;
    uint32_t detail_boundary_budget = 0;
    uint32_t detail_boundary_count = 0;
    uint32_t dropped_attribution_regions = 0;
    std::array<NativeGpuProfileSlice, performance::kMaximumGpuQueriesPerFrame> slices{};
    size_t slice_count = 0;
    std::array<NativeGpuProfileQueryResult, performance::kMaximumGpuQueriesPerFrame>
        query_results{};
    performance::FrameBuilder sample_builder;
    uint64_t capture_sequence = 0;
    uint64_t cpu_frame_interval_ticks = 0;
    uint64_t cpu_housekeeping_ticks = 0;
    uint64_t cpu_slot_cleanup_ticks = 0;
    uint64_t cpu_profile_readback_ticks = 0;
    uint64_t cpu_upload_capacity_ticks = 0;
    uint64_t cpu_command_setup_ticks = 0;
    uint64_t cpu_texture_prepare_ticks = 0;
    uint64_t cpu_record_ticks = 0;
    uint64_t cpu_finalize_ticks = 0;
    uint64_t cpu_submit_ticks = 0;
    uint64_t cpu_callback_ticks = 0;
    uint64_t cpu_publish_ticks = 0;
    VkDeviceSize upload_bytes = 0;
    attribution::NativeAttributionPlan attribution_plan;
    std::optional<attribution::NativeDrilldownReservation> attribution_reservation;
  };

  struct NativeGpuProfileState {
    float timestamp_period_ns = 0.0f;
    uint32_t timestamp_valid_bits = 0;
    bool support_checked = false;
    bool supported = false;
    bool capture_complete = false;
    bool capture_armed = false;
    bool export_started = false;
    uint32_t last_sampled_frame = 0;
    std::array<NativeGpuProfileFramePayload, NativeFrameContextRing::kSlotCount> frames{};
    performance::FrameSampleCompletionQueue completed_samples;
    attribution::NativeAttributionCompletionQueue completed_attribution;
    attribution::NativeDrilldownScheduler drilldown_scheduler;
    uint64_t next_capture_sequence = 1;
    uint64_t next_publish_sequence = 1;
    performance::FrameSampleRing sample_ring;
    std::array<performance::FrameSample, performance::kFrameSampleCapacity> export_samples{};
    size_t export_sample_count = 0;
    std::thread export_thread;
    profile::CaptureMetadata detail_metadata;
    std::vector<profile::FrameDetail> detail_frames;
    std::array<std::optional<profile::FrameDetail>, NativeFrameContextRing::kSlotCount> completed_details;
    uint64_t last_publish_host_tick = 0;
  };

  struct NativeImageResource {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDeviceSize allocation_size = 0;
    uint32_t memory_type = UINT32_MAX;
  };

  struct NativeTextureImage {
    std::shared_ptr<const NativeTextureResource> source;
    uint64_t descriptor_lifetime = 0;
    NativeImageResource resource;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageUsageFlags usage = 0;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkComponentMapping view_components{};
    VkImageSubresourceRange view_range{};
    VkImageViewType view_type = VK_IMAGE_VIEW_TYPE_2D;
    uint32_t guest_mip_levels = 1;
    uint32_t mip_levels = 1;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t logical_width = 0;
    uint32_t logical_height = 0;
    VkDeviceSize allocation_size = 0;
    uint32_t memory_type = UINT32_MAX;
    uint32_t memory_heap = UINT32_MAX;
    bool memory_accounted = false;
    bool allocation_pool_compatible = false;
    NativeImageAllocationKey allocation_key{};
    NativeReflectionTarget reflection{};
    bool is_reflection = false;
    // Resolve destinations persist independently of their transient capture
    // attachments. Content validity applies to every GPU-produced texture;
    // reflections are only one consumer of this general contract.
    NativeResolvedTextureContentState content;
    std::unique_ptr<NativeResolveReuseRecord> identical_resolve;
    NativeSurfaceAspectContent aspect_content{};
    // Last submitted frame that referenced this image; eviction waits out
    // kNativeTextureEvictionGraceFrames beyond this.
    uint32_t last_used_frame = 0;
    uint64_t last_use_serial = 0;
    uint64_t last_used_submission = 0;
    uint32_t created_frame = 0;
    // route profile, gta4_quest_m45_texture_protect_stamp: texture_protection_epoch_ of the last cache hit that
    // protected this generation in place of a protected_texture_generations_ insert (0: never).
    uint64_t m45_protect_epoch = 0;
    // quest/present/present_stale.inc: every writer's stamps - the frame of the last write of content (0: only the
    // initialization clear), the frame whose rendering the image holds (0: never / unknown) and the writer
    // (present_stale_logic.h kPsWrite*). They travel with the image through resolve swaps.
    uint32_t last_write_frame = 0;
    uint32_t content_frame = 0;
    uint8_t last_write_kind = 0;
    // quest/present/present_flash.inc: the VkImage the last stamped write put content in (a resolve swap: the image
    // the texture received), that write's content source surface (lifetime, VkImage, colour writer serial at the
    // write; compared by pointer only after it is found in the surface list), the frame of the last resolve swap
    // that traded this texture's image, and whether it was ever a present generation.
    bool quest_presented = false;
    uint32_t quest_swap_frame = 0;
    uint64_t quest_written_image = 0;
    const void* quest_write_source = nullptr;
    uint64_t quest_write_source_lifetime = 0;
    uint64_t quest_write_source_image = 0;
    uint64_t quest_write_source_serial = 0;
    NativeDescriptorSlotHandle descriptor_slot{};
    bool descriptor_retirement_queued = false;
    bool descriptor_reclaimed = true;
    std::vector<VkImageView> mip_views;
    VkImageView packed_stencil_view = VK_NULL_HANDLE;
    NativeSurfaceAspectContent packed_source_content{};
    uint64_t packed_source_image_lifetime = 0;
  };

  struct NativeTextureHeapBudgets {
    bool available = false;
    uint32_t heap_count = 0;
    std::array<VkDeviceSize, VK_MAX_MEMORY_HEAPS> usage{};
    std::array<VkDeviceSize, VK_MAX_MEMORY_HEAPS> budget{};
  };

  struct NativeSamplerKey {
    xenos::TextureFilter min_filter = xenos::TextureFilter::kPoint;
    xenos::TextureFilter mag_filter = xenos::TextureFilter::kPoint;
    xenos::TextureFilter mip_filter = xenos::TextureFilter::kPoint;
    xenos::ClampMode clamp_u = xenos::ClampMode::kRepeat;
    xenos::ClampMode clamp_v = xenos::ClampMode::kRepeat;
    xenos::ClampMode clamp_w = xenos::ClampMode::kRepeat;
    xenos::AnisoFilter aniso_filter = xenos::AnisoFilter::kDisabled;
    xenos::BorderColor border_color = xenos::BorderColor::k_ABGR_Black;
    int32_t lod_bias = 0;
    uint32_t mip_min_level = 0;
    uint32_t mip_max_level = 0;

    bool operator==(const NativeSamplerKey&) const = default;
  };

  struct NativeSampler {
    NativeSamplerKey key{};
    VkSampler sampler = VK_NULL_HANDLE;
    NativeDescriptorSlotHandle descriptor_slot{};
    VkSamplerCreateInfo creation_info{};
  };

  struct NativeDescriptorImageSlot {
    uint64_t generation = 0;
    std::array<VkImageView, 4> views{};
    bool operator==(const NativeDescriptorImageSlot&) const = default;
  };

  struct NativeDescriptorSamplerSlot {
    uint64_t generation = 0;
    VkSampler sampler = VK_NULL_HANDLE;
    bool operator==(const NativeDescriptorSamplerSlot&) const = default;
  };

  struct NativeDescriptorPage {
    VkDescriptorPool pool = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, 1> descriptor_sets{};
    std::vector<NativeDescriptorImageSlot> image_slots;
    std::vector<NativeDescriptorSamplerSlot> sampler_slots;
    uint64_t frame_epoch = 0;
    uint32_t published_image_count = 0, published_sampler_count = 0;
    bool images_dirty = false, samplers_dirty = false;
    std::vector<VkDescriptorImageInfo> update_scratch;
    std::vector<NativeDescriptorImageSlot> published_images;
    std::vector<NativeDescriptorSamplerSlot> published_samplers;
    std::vector<VkWriteDescriptorSet> update_writes;
  };

  struct NativeDescriptorRetirement {
    NativeTextureImage* image = nullptr;
    NativeDescriptorSlotHandle handle{};
    uint64_t last_submission = 0;
  };

  enum class NativeFlightResourceKind : uint8_t {
    kCommandPool,
    kCommandBuffer,
    kDescriptorPool,
    kUploadBuffer,
    kTextureImage,
    kTextureView,
    kTextureMipView,
    kTextureDescriptorSlot,
    kSurfaceImage,
    kSurfaceView,
    kSurfaceSampledView,
    kSurfaceScratchBuffer,
    kPersistentBuffer,
  };

  struct NativeFlightResourceKey {
    NativeFlightResourceKind kind = NativeFlightResourceKind::kTextureImage;
    uint64_t object = 0;
    uint32_t page = 0;
    uint32_t index = 0;
    uint32_t generation = 0;

    auto operator<=>(const NativeFlightResourceKey&) const = default;
  };

  struct NativeFlightResourceReference {
    NativeFlightResourceKey key{};
    uint32_t guest_handle = 0;
    uint64_t guest_generation = 0;
  };

  struct NativeFlightSubmission {
    uint64_t submission = 0;
    uint32_t frame = 0;
    uint32_t slot = 0;
    std::map<NativeFlightResourceKey, NativeFlightResourceReference> resources;
  };

  struct NativeCachedDescriptorState;
  struct NativePipelineCompilerState;

  struct NativeSurfaceImage {
    uint64_t lifetime_id = 0;
    SurfaceDescriptor descriptor{};
    NativeImageResource resource;
    VkImageView sampled_view = VK_NULL_HANDLE;
    VkImageUsageFlags quest_usage = 0;  // EXACT-R0-RENAME: the image's create usage (quest/rr/rr.inc)
    VkBuffer depth_handoff_stencil_scratch_buffer = VK_NULL_HANDLE;
    VkDeviceMemory depth_handoff_stencil_scratch_memory = VK_NULL_HANDLE;
    VkDeviceSize depth_handoff_stencil_scratch_size = 0;
    VkDeviceSize depth_handoff_stencil_scratch_allocation_size = 0;
    uint32_t depth_handoff_stencil_scratch_memory_type = UINT32_MAX;
    VkDeviceSize allocation_size = 0;
    bool depth_handoff_stencil_scratch_initialized = false;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageAspectFlags aspect = 0;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t logical_width = 0;
    uint32_t logical_height = 0;
    NativeReflectionTarget reflection{};
    NativeReflectionCaptureState reflection_capture{};
    bool is_reflection = false;
    bool ever_written = false;
    NativeSurfaceAspectContent aspect_content{};
    GuestPlacementKey materialized_placement{};
    uint64_t materialized_serial = 0;
    uint32_t created_frame = 0;
    uint32_t last_used_frame = 0;
    uint64_t last_used_submission = 0;
    // Resolve swaps (A2) trade this image with a texture's. The texture-side
    // state that belongs to the image travels with it: its mip views and the
    // stable descriptor slot that samples it.
    std::vector<VkImageView> swap_mip_views;
    NativeDescriptorSlotHandle swap_descriptor_slot{};
    uint64_t swap_descriptor_lifetime = 0;
    // quest/present/present_stale.inc: the last resolve swap traded a texture's image into this surface at
    // quest_swap_in_frame, when its colour writer serial was quest_swap_in_serial; until the surface is written again
    // its content is that image's (quest_swap_in_content_frame).
    uint32_t quest_swap_in_frame = 0;
    uint32_t quest_swap_in_content_frame = 0;
    uint64_t quest_swap_in_serial = 0;
  };

  struct NativePlacementOwner {
    enum class WriteKind : uint8_t {
      kUnknown,
      kDrawColor,
      kDrawDepth,
      kImplicitAttachmentClear,
      kExplicitClear,
      kResolveClear,
      kExplicitDepthHandoff,
      kDrawStencil,
    };
    NativeSurfaceImage* image = nullptr;
    GuestSurfaceView view{};
    uint64_t serial = 0;
    uint32_t frame = 0;
    size_t command_index = SIZE_MAX;
    RenderPhase render_phase = RenderPhase::kUnknown;
    WriteKind write_kind = WriteKind::kUnknown;
  };

  struct NativeProducerDepthResolve {
    NativeSurfaceImage* source = nullptr;
    NativeTextureImage* destination = nullptr;
    NativeProducerDepthResolveStamp stamp{};
    bool attached = false;
    bool complete = false;
  };

  struct NativeResolveConversionPipeline {
    VkFormat destination_format = VK_FORMAT_UNDEFINED;
    enum class Kind : uint8_t {
      kResolve,
      kResolveMultisampled,
      kResolveHDRMirror,
      kResolveHDRMirrorMultisampled,
      kDepthResolveMultisampled,
      kDepthHandoff,
      kSceneDepthHandoff,
      kPackedDepthAlias,
      kMatSnapshot,  // quest/nfg/shaders/n2_mat_ps.glsl: R8 stencil byte snapshot
      // Q3SCOPY (quest/q3scopy/q3s_copy_p8_ps.glsl): kSceneDepthHandoff with no load-op clear - every fragment
      // written, the stencil byte exported by the shader (debug.gta4.q3s_copy; never created when it is off)
      kSceneDepthHandoffOneTouch,
    } kind = Kind::kResolve;
    VkSampleCountFlagBits destination_samples = VK_SAMPLE_COUNT_1_BIT;
    VkPipeline pipeline = VK_NULL_HANDLE;
  };

  struct NativeResolveConversionConstants {
    int32_t source_x = 0;
    int32_t source_y = 0;
    int32_t destination_x = 0;
    int32_t destination_y = 0;
    // Guest sample-space topology and physical Vulkan sample count are
    // intentionally distinct. Native quality overrides can back a guest 2x
    // placement view with a host 4x image.
    uint32_t source_guest_sample_type = 0;
    uint32_t requested_guest_sample_type = 0;
    uint32_t destination_guest_sample_type = 0;
    uint32_t sample_select = 0;
    uint32_t mode = 0;
    uint32_t physical_source_sample_type = 0;
    uint32_t physical_destination_sample_type = 0;
    uint32_t flags = 0;
    uint32_t source_width = 0;
    uint32_t source_height = 0;
    uint32_t destination_width = 0;
    uint32_t destination_height = 0;
  };
  static_assert(sizeof(NativeResolveConversionConstants) == 64);

  struct NativeHDRPresentConstants {
    int32_t source_width = 0;
    int32_t source_height = 0;
    int32_t destination_width = 0;
    int32_t destination_height = 0;
    float hdr_headroom = 1.0f;
    uint32_t output_mode = 0;
    uint32_t hdr_mode = 0;
    float paper_white_nits = 203.0f;
    float peak_nits = 400.0f;
    float shoulder_start = 0.0f;
    float shoulder_power = 2.5f;
  };

  struct NativeRenderingTarget {
    bool temporal_shader = false, temporal_motion = false, temporal_reactive = false,
         temporal_jitter = false;
    std::array<NativeSurfaceImage*, kRenderTargetCount> color_surfaces{};
    std::array<VkImageView, kRenderTargetCount> color_views{};
    std::array<VkFormat, kRenderTargetCount> color_formats{};
    NativeSurfaceImage* depth_surface = nullptr;
    VkImageView depth_view = VK_NULL_HANDLE;
    VkFormat depth_format = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkSampleCountFlagBits guest_samples = VK_SAMPLE_COUNT_1_BIT;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t logical_width = 0;
    uint32_t logical_height = 0;
    // Realized attachments normally follow the command's access mask. A
    // stencil-only light setup may borrow already-active color attachments to
    // keep the pass open, while its zero write mask prevents ownership claims.
    // Inactive guest MRT aliases are never materialized for this optimization.
    uint32_t color_attachment_mask = 0;
    uint32_t color_write_mask = 0;
    bool depth_stencil_attachment_active = false;
    NativeReflectionTarget reflection{};
    bool is_reflection = false;
    bool uses_presenter = false;
  };

  struct NativePipelineKey {
    bool temporal_shader = false, temporal_motion = false, temporal_reactive = false;
    bool temporal_auxiliary = false;
    uint64_t vertex_shader_hash = 0;
    uint64_t pixel_shader_hash = 0;
    uint64_t shader_variant_key = 0;
    uint64_t vertex_declaration_hash = 0;
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_MAX_ENUM;
    std::array<uint32_t, kVertexStreamCount> vertex_strides{};
    std::array<VkFormat, kRenderTargetCount> color_formats{};
    VkFormat depth_format = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    bool user_pointer = false;
    bool indexed_descriptors = false;
    uint32_t depth_enable = 0;
    uint32_t depth_function = 0;
    uint32_t depth_write_enable = 0;
    uint32_t depth_clamp_enable = 0;
    uint32_t negative_one_to_one_clip_space = 0;
    uint32_t cull_mode = 0;
    uint32_t polygon_mode = 0;
    uint32_t blend_enable_mask = 0;
    std::array<uint32_t, kRenderTargetCount> blend_controls{};
    uint32_t source_blend = 0;
    uint32_t destination_blend = 0;
    uint32_t blend_operation = 0;
    uint32_t source_blend_alpha = 0;
    uint32_t destination_blend_alpha = 0;
    uint32_t blend_operation_alpha = 0;
    uint32_t alpha_test_enable = 0;
    uint32_t alpha_function = 0;
    uint32_t alpha_to_mask_enable = 0;
    uint32_t stencil_enable = 0;
    uint32_t two_sided_stencil = 0;
    uint32_t stencil_fail = 0;
    uint32_t stencil_depth_fail = 0;
    uint32_t stencil_pass = 0;
    uint32_t stencil_function = 0;
    uint32_t stencil_mask = 0;
    uint32_t stencil_write_mask = 0;
    uint32_t ccw_stencil_fail = 0;
    uint32_t ccw_stencil_depth_fail = 0;
    uint32_t ccw_stencil_pass = 0;
    uint32_t ccw_stencil_function = 0;
    uint32_t color_write_mask = 0;
    uint32_t sample_mask = 0;
    bool depth_bias_enable = false;
    bool primitive_restart_enable = false;
    bool early_fragment_tests = false;
    bool colorless_fragment = false;
    bool empty_fragment = false;
    // quest/deferred/nd_la.inc: light early-out variant of the pixel module (mode 1 kill /
    // 2 write -0, | 4 cone term); 0 = none. Never stored as a recipe.
    uint8_t nd_light_variant = 0;
    // quest/deferred/nd_af_oracle.inc, geometry module variant, bit 0 C1a (bit 1 member,
    // bit 2 id stream: A-full, later); 0 = today's key and hash. Tail padding like
    // nd_light_variant; never stored as a recipe.
    uint8_t nd_geom_variant = 0;
    // N0 ceiling bit 1024 (quest/nfg/nfg_ceiling.inc): 1 = no fragment stage (an opaque atlas caster); 0 = today's key
    // and hash. Tail padding like the two above; never stored as a recipe.
    uint8_t nfg_variant = 0;

    bool operator==(const NativePipelineKey&) const = default;
  };

  struct NativePipelineKeyHash {
    size_t operator()(const NativePipelineKey& key) const noexcept;
  };

  struct NativePipeline {
    NativePipelineKey key{};
    VkPipeline pipeline = VK_NULL_HANDLE;
  };

  struct NativeUploadAllocation {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    VkDeviceAddress device_address = 0;
    uint8_t* mapping = nullptr;
    const uint8_t* host_data = nullptr;
  };

  enum class NativePersistentBufferKind : uint8_t {
    kVertex,
    kIndex16,
    kIndex32,
    kTriangleFan16,
    kTriangleFan32,
    kVertexCacheIndex16,  // One draw range reordered for the vertex cache.
    kVertexCacheIndex32,
  };

  struct NativePersistentBufferKey {
    uint64_t generation = 0;
    uint64_t declaration_hash = 0;
    uint64_t shader_hash = 0;
    uint32_t stream = 0;
    uint32_t stream_offset = 0;
    uint32_t stride = 0;
    NativePersistentBufferKind kind = NativePersistentBufferKind::kVertex;

    bool operator==(const NativePersistentBufferKey&) const = default;
  };

  struct NativePersistentBufferKeyHash {
    size_t operator()(const NativePersistentBufferKey& key) const noexcept;
  };

  struct NativePersistentBufferBlock {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* mapping = nullptr;
    VkDeviceAddress device_address = 0;
    VkDeviceSize capacity = 0;
    VkDeviceSize allocation_size = 0;
    uint32_t memory_type = UINT32_MAX;
  };

  struct NativePersistentBufferEntry {
    NativePersistentBufferKey key{};
    uint64_t allocation_id = 0;
    uint64_t block_id = 0;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    VkDeviceSize size = 0;
    uint64_t last_used_submission = 0;
    uint32_t last_used_frame = 0;
  };

  using NativeConstantBufferKind = FrameConstantKind;

  using NativeSharedConstantSemanticKey = SharedConstantSemanticKey<kTextureStageCount>;

  struct NativeSharedConstantSemanticKeyHash {
    size_t operator()(const NativeSharedConstantSemanticKey& key) const noexcept;
  };

  // gta4_quest_compact_shared_key: the shared key with zero index arrays plus
  // the draw's quest_binding_id, mapped to the arena's shared identity of the
  // current arena generation.
  struct QuestCompactSharedEntry {
    uint64_t generation = 0;
    uint64_t binding_id = 0;
    uint64_t identity = 0;
    NativeSharedConstantSemanticKey key{};
  };
  static constexpr size_t kQuestCompactSharedEntries = 1024;

  struct NativeFrameConstantArena {
    NativeUploadBuffer storage;
    FrameConstantArenaIndex index;
    NativeConstantUploadTracker uploads;
    bool compare_upload_bytes = false;
    FrameGenerationMap<NativeSharedConstantSemanticKey, uint64_t,
                       NativeSharedConstantSemanticKeyHash>
        shared_versions;
    NativeImmutableBindings<NativeUploadAllocation> immutable_bindings;
    uint64_t next_shared_identity = 1;
    // The previous draw's shared key and its identity: consecutive draws
    // usually share them. Valid until the arena resets (identities restart).
    NativeSharedConstantSemanticKey last_shared_key{};
    uint64_t last_shared_identity = 0;
    // Bumped on every reset (identities restart); the table is allocated on
    // first use.
    uint64_t quest_compact_generation = 1;
    std::vector<QuestCompactSharedEntry> quest_compact_entries;
    // The entry of the last compact resolution: checked (generation, id, key)
    // before hashing into the table, as last_shared_key. Points into
    // quest_compact_entries (allocated once); cleared on every reset.
    QuestCompactSharedEntry* quest_last_compact_entry = nullptr;
  };

  enum class NativeUploadKind : uint8_t {
    kOther,
    kTexture,
    kVertex,
    kIndex,
    kVertexConstants,
    kPixelConstants,
    kSharedConstants,
    kDrawUp,
  };

  struct NativePushConstants {
    VkDeviceAddress vertex_constants = 0;
    VkDeviceAddress pixel_constants = 0;
    VkDeviceAddress shared_constants = 0;
  };

  struct NativeVertexUpload {
    uint64_t declaration_hash = 0;
    uint64_t shader_hash = 0;
    uint32_t stream = 0;
    uint32_t stream_offset = 0;
    uint32_t stride = 0;
    NativeUploadAllocation allocation{};
  };

  struct NativeFrameResources {
    FrameGenerationMap<NativePersistentBufferKey, NativeUploadAllocation, NativePersistentBufferKeyHash> vertex_uploads;
    FrameGenerationMap<uint64_t, NativeUploadAllocation> index16_uploads, index32_uploads;
    bool Reset() {
      if (!vertex_uploads.CanResetGeneration() || !index16_uploads.CanResetGeneration() ||
          !index32_uploads.CanResetGeneration()) return false;
      return vertex_uploads.ResetGeneration() && index16_uploads.ResetGeneration() &&
             index32_uploads.ResetGeneration();
    }
  };

  bool ValidateAndCopyCommand(const void* command, size_t command_size,
                              NativeCommand& native_command);
  void TraceNativeRendererEvent(std::string_view point, std::string_view details = {});
  void ObserveNativeGpuProfileDraw(const NativeCommand& command, VkPipeline pipeline,
                                   VkSampleCountFlagBits samples, uint32_t vertices, uint32_t indices);
  NativeGpuScopeSummary* native_gpu_scope_summary_ = nullptr;
  // gpu_flight::IsEnabled() as of the frame being published (a call into the
  // runtime library otherwise, several times per draw).
  std::atomic<bool> native_flight_enabled_{false};

  bool NativeRendererEventTraceEnabled() const {
    return deterministic_trace_active_ || fire_event_active_ || bool(phone_frame_trace_) || bool(tv_frame_trace_);
  }
  NativeFixedFunctionState DecodeFixedFunctionState(std::span<const uint8_t> device_state) const;
  static uint64_t HashFixedFunctionState(const NativeFixedFunctionState& state);
  std::shared_ptr<const NativeTextureResource> CreateResolvedTextureResource(
      const ResolveCommand& command);
  ResourceRef<NativeBufferResource> CaptureBufferResource(uint32_t handle);
  SurfaceDescriptor CaptureSurfaceDescriptor(uint32_t handle) const;
  ResourceRef<NativeTextureResource> CaptureTextureResource(
      uint32_t handle, const xenos::xe_gpu_texture_fetch_t& fetch, uint32_t stage);
  std::shared_ptr<const NativeTextureResource> CaptureTextureResourceUncached(
      uint32_t handle, const xenos::xe_gpu_texture_fetch_t& fetch, uint32_t stage,
      bool& cacheable);
  // gta4_quest_capture_pins: per-frame capture pins.
  //
  // Today every captured command takes its own reference to each vertex/index
  // buffer and texture resource it uses (a weak_ptr::lock per draw and stream
  // or stage on the game render thread, released again on the retirer). With
  // pins the producer locks each resource once per captured frame and keeps
  // that owning reference in the frame's CapturePinFrame. The command field
  // then holds an aliasing shared_ptr: it points at the resource but shares
  // ownership of the pin frame (one uncontended increment on a hot control
  // block instead of a CAS on a cold one per resource).
  //
  // Lifetime: the pin frame owns a reference to every resource pinned into it,
  // and every field that points at such a resource owns the pin frame. So a
  // resource lives at least as long as any command (or copy of a field) that
  // references it, exactly as with today's per-command references; it can only
  // live longer (until the last command captured in the same frame retires).
  // A resource the game releases mid-frame therefore stays alive while the
  // frame's commands reference it. Reclamation that needs use_count() == 1
  // waits for the frame's retirement, as it does for the commands today.
  // Holders that outlive a command must take the resource's own reference
  // (OwnCapturedTexture) so they do not keep a whole frame's pins alive.
  //
  // gta4_quest_raw_refs: with raw references (raw_mode
  // 1) the fields hold no reference at all. The pin frame instead travels, once
  // closed, with the next queued command (NativeCommand::quest_pins) to the
  // worker, which adds it to the frame it assembles once that command is done
  // (QuestFlushWorkerPins; that per-frame bundle, a CapturePinFrame too, also
  // keeps replaced worker snapshots). The bundle is released in
  // ClearNativeFrameCommands of that frame, never on the retirer (retired
  // commands do not read their raw references). Every command captured into a
  // pin frame precedes its carrier in the FIFO queue, so it sits in the
  // carrier's frame or an earlier one, and frames are cleared in order: no
  // command outlives its pins. Holders that outlive a frame use
  // ResourceRef::share(), OwnCapturedTexture or NativeCommand::QuestMakeRefsOwning.
  // raw_mode 2 (compare) runs the same pins and snapshot pinning with owning
  // fields and checks the pins, their lifetime and, at the frame's clear, that
  // something besides the would-be-raw fields still holds each resource.
  struct CapturePinFrame {
    uint64_t serial = 0;
    std::vector<std::shared_ptr<const void>> resources;
    uint32_t hits = 0;   // Captures answered from a pin (no weak_ptr::lock).
    uint32_t locks = 0;  // Cached captures that took a weak_ptr::lock.
    uint8_t raw_mode = 0;         // gta4_quest_raw_refs at creation.
    uint64_t carried_serial = 0;  // Bundles: the highest producer pin frame serial held.
    // gta4_quest_ret bit 8, quest/cpu/ret_cuts.h ReleasePins: on the retirer, while it processes an entry with the
    // bit, `resources` is released in ~vector's own order with a lookahead prefetch of the control blocks;
    // everywhere else (t_pins null) the vector's destructor does it, as before. Only ever created by make_shared
    // and never copied or moved (a declared destructor drops the implicit move).
    ~CapturePinFrame() {
      if (quest_ret::State* state = quest_ret::t_pins) [[unlikely]] quest_ret::ReleasePins(*state, resources);
    }
  };
  // A capture-cache slot's pin: valid while serial equals the active frame's.
  struct CapturePinSlot {
    uint64_t serial = 0;
    uint32_t handle = 0;
    const void* resource = nullptr;
  };
  CapturePinFrame* ActiveCapturePins();
  void EndCapturePinFrame();
  template <typename T>
  ResourceRef<T> PinCapturedResource(CapturePinFrame& pins, CapturePinSlot* slot,
                                     uint32_t handle, std::shared_ptr<const T>&& owner);
  template <typename T>
  ResourceRef<T> AliasPinnedResource(const T* resource) const {
    // gta4_quest_raw_refs: raw, or (compare) the resource's own reference
    // instead of the pin frame's.
    if (capture_pins_->raw_mode == 1) return ResourceRef<T>::Raw(resource);
    if (capture_pins_->raw_mode == 2) {
      quest_compare_aliased_ = true;  // Raw in mode 1; see QuestNoteCompareRaw.
      return std::shared_ptr<const T>(resource->weak_from_this().lock());
    }
    return std::shared_ptr<const T>(capture_pins_, resource);
  }
  // gta4_quest_raw_refs compare: producer, right after a capture is stored in
  // `command`: marks the field if it would be raw in mode 1.
  void QuestNoteCompareRaw(NativeCommand& command, uint32_t bit) {
    if (!quest_compare_aliased_) return;
    quest_compare_aliased_ = false;
    command.quest_compare_raw_mask |= uint64_t(1) << bit;
  }
  // The same for a worker snapshot reference (QuestSnapshotRef).
  void QuestNoteCompareSnapshot(NativeCommand& command, uint32_t bit) const {
    if (quest_worker_raw_mode_ == 2) command.quest_compare_raw_mask |= uint64_t(1) << bit;
  }
  // T1 (gta4_quest_raw_refs), render worker unless noted.
  void QuestTakeCarriedPins(NativeCommand& command);
  void QuestWorkerPin(std::shared_ptr<const void>&& owner) {
    quest_worker_pins_.push_back(std::move(owner));
  }
  void QuestFlushWorkerPins();
  std::shared_ptr<void> QuestReleaseFramePins(bool compare);  // ClearNativeFrameCommands (owner of current_frame_).
  bool QuestPinLifetimeViolated(const NativeCommand& command) const {
    return command.quest_pin_serial &&
           command.quest_pin_serial <= quest_released_pin_serial_.load(std::memory_order_relaxed);
  }
  template <typename T>
  ResourceRef<T> QuestSnapshotRef(const std::shared_ptr<const T>& snapshot, bool& raw_handed_out) {
    if (!quest_worker_raw_mode_ || !snapshot) return snapshot;
    raw_handed_out = true;
    // Compare mode: owning, but the replaced snapshot is pinned as in mode 1.
    if (quest_worker_raw_mode_ == 2) return snapshot;
    return ResourceRef<T>::Raw(snapshot.get());
  }
  template <typename T>
  void QuestRetireSnapshot(std::shared_ptr<const T>& snapshot, bool& raw_handed_out) {
    if (raw_handed_out && snapshot) QuestWorkerPin(std::move(snapshot));
    snapshot.reset();
    raw_handed_out = false;
  }
  static std::shared_ptr<const NativeTextureResource> OwnCapturedTexture(
      const std::shared_ptr<const NativeTextureResource>& texture);
  // gta4_quest_raw_refs: the same for a command's field; a raw reference is
  // owned through the texture's enable_shared_from_this (a failure is counted
  // as a raw-refs share-failure).
  static std::shared_ptr<const NativeTextureResource> OwnCapturedTexture(
      const ResourceRef<NativeTextureResource>& texture);
  static void QuestCountShareFailures(uint32_t failures);
  void StartRenderWorker();
  void RenderWorkerMain();
  void BeginModernShaderFrame();
  void TraceModernShaderDraw(const NativeCommand& command, const NativeRenderingTarget& target);
  void TraceModernShaderFailure(const NativeCommand& command, std::string_view point, std::string_view reason);
  void ApplyStateCommand(const NativeCommand& command);
  void ApplyStateCommandBytes(CommandType type, const uint8_t* bytes);
  void ApplyPendingStateCommands(const std::vector<uint8_t>& pending) {
    (void)ApplyPendingStateCommands(pending, 0, pending.size());
  }
  bool CoalesceStateCommand(const void* command, size_t command_size);
  void RegisterVectorFontTexture(uint32_t texture, uint32_t vector_font_id);
  bool ApplyShaderConstantDelta(NativeCommand& command, uint32_t device);
  bool SnapshotDrawConstants(NativeCommand& command, uint32_t device);
  // Why the next PrepareSurfaceContent may materialize (statistics only):
  // 0 draw scope, 1 clear scope, 2 resolve clear, 3 other.
  uint32_t materialize_trigger_ = 3;
  // Index count RecordIndexedPrimitive uses instead of the command's own when
  // consecutive equivalent draws are recorded as one (0: none).
  uint32_t indexed_merge_count_override_ = 0;
  void BindNativeVertexBuffer(VkCommandBuffer command_buffer, uint32_t binding, VkBuffer buffer,
                              VkDeviceSize offset);
  bool InitializeShaderCache();
  static bool ReflectVertexInputs(const std::vector<uint32_t>& spirv,
                                  std::vector<NativeVertexInput>& inputs);
  ShaderOverrideSelection ResolvePipelineShaderOverrides(
      const NativeShader* vertex_shader, const NativeShader* pixel_shader,
      VkSampleCountFlagBits rasterization_samples) const;
  static VkFormat GetCompatibleVertexFormat(uint32_t element_type,
                                            NativeVertexNumericType numeric_type);
  static VkFormat GetDefaultVertexFormat(NativeVertexNumericType numeric_type,
                                         uint32_t component_count);
  void RegisterShader(const RegisterShaderCommand& command);
  void RegisterVertexDeclaration(const RegisterVertexDeclarationCommand& command);
  const NativeShader* FindRegisteredShader(uint32_t handle, ShaderStage stage) const;
  void DestroyShaderResources();
  bool PublishFrame(const PresentCommand& present,
                    const std::shared_ptr<const NativeTextureResource>& present_source = nullptr,
                    const std::shared_ptr<const EnvironmentalDataV2>& environmental_data = nullptr);
  bool ClearGuestOutput(uint32_t width, uint32_t height, uint32_t display_width,
                        uint32_t display_height, const PresentCommand& present,
                        const std::shared_ptr<const NativeTextureResource>& present_source,
                        const std::shared_ptr<const EnvironmentalDataV2>& environmental_data);
  bool InitializeNativeRendererObjects();
  bool InitializeNativePipelineCache();
  void SaveNativePipelineCache();
  void ScheduleNativePipelineCheckpoint();
  void DrainNativePipelineCompiles();
  void StopNativePipelineCompiler();
  void ReplayNativePipelineRecipes();
  void LoadNativePipelineRecipes();
  // PRECOMP: the blocking precompile at start (S4) and the boot marker's per-frame clear (S1).
  void PrecompileAtStart();
  void PrecompBootTick();
  void ForcedCheckpointTick();  // The forced checkpoint, a save of its own
  VkPipeline PublishNativePipeline(const NativePipelineKey& key, VkPipeline pipeline,
                                    uint64_t compile_ticks);
  void RecordNativePipelineTiming(uint64_t compile_ticks, uint64_t wait_ticks = 0);
  bool CreateNativeUploadBuffer(VkDeviceSize capacity, NativeUploadBuffer& upload_buffer,
                                bool prefer_cached = false);
  void DestroyNativeUploadBuffer(NativeUploadBuffer& upload_buffer);
  bool EnsureFrameUploadCapacityFast(
      const std::shared_ptr<const NativeTextureResource>& present_source);
  struct CapacityVertexKey {
    const NativeBufferResource* resource = nullptr;
    uint64_t declaration_hash = 0;
    uint64_t shader_hash = 0;
    uint32_t stream = 0;
    uint32_t offset = 0;
    uint32_t stride = 0;
    bool operator==(const CapacityVertexKey&) const = default;
  };
  struct CapacityVertexKeyHash {
    size_t operator()(const CapacityVertexKey& k) const {
      return size_t(NativeMixHash(reinterpret_cast<uintptr_t>(k.resource) ^ k.declaration_hash * 3 ^
                                  k.shader_hash * 5 ^ (uint64_t(k.stream) << 56) ^
                                  (uint64_t(k.offset) << 24) ^ k.stride));
    }
  };
  struct CapacityIndexKey {
    const NativeBufferResource* resource = nullptr;
    bool index32 = false;
    bool operator==(const CapacityIndexKey&) const = default;
  };
  struct CapacityIndexKeyHash {
    size_t operator()(const CapacityIndexKey& k) const {
      return size_t(NativeMixHash(reinterpret_cast<uintptr_t>(k.resource) * 2 + k.index32));
    }
  };
  struct CapacityGenerationHash {
    size_t operator()(uint64_t generation) const { return size_t(NativeMixHash(generation)); }
  };
  NativeFlatSet<uint64_t, CapacityGenerationHash> capacity_texture_set_;
  NativeFlatSet<CapacityVertexKey, CapacityVertexKeyHash> capacity_vertex_set_;
  NativeFlatSet<CapacityIndexKey, CapacityIndexKeyHash> capacity_index_set_;
  bool EnsureFrameUploadCapacity(
      const std::shared_ptr<const NativeTextureResource>& present_source);
  bool InitializeContentProbeBuffer(NativeContentProbeBuffer* buffer = nullptr);
  void DestroyContentProbeBuffer();
  void AnalyzePendingContentProbe(uint32_t slot);
  bool InitializeLightStencilHistogramBuffer(uint32_t width, uint32_t height);
  void DestroyLightStencilHistogramBuffers();
  void AnalyzePendingLightStencilHistogram(uint32_t slot);
  uint64_t SelectedLightColorDeltaInstance() const;
  void PrepareRoomLightProbes(uint32_t submitted_frame);
  bool RecordLightStencilHistogramProbe(VkCommandBuffer command_buffer, NativeSurfaceImage& image,
                                        const NativeCommand& command, uint32_t submitted_frame,
                                        uint32_t command_index, uint64_t draw_id,
                                        uint64_t light_trace_record, uint64_t bulb_instance_id,
                                        bool after_setup);
  bool InitializeLightColorDeltaBuffer(uint32_t width, uint32_t height, VkFormat format);
  void DestroyLightColorDeltaBuffers();
  void AnalyzePendingLightColorDelta(uint32_t slot);
  bool RecordLightColorDeltaProbe(VkCommandBuffer command_buffer,
                                  NativeSurfaceImage& image,
                                  const NativeCommand& command,
                                  uint32_t submitted_frame,
                                  uint32_t command_index,
                                  uint64_t draw_id,
                                  uint64_t instance_id,
                                  bool after_draw);
  bool InitializeTranslucentQueryPool();
  void DestroyTranslucentQueryPool();
  void AnalyzePendingTranslucentQueries(uint32_t slot);
  bool EnqueueDeferredDiagnosticTask(std::function<void()> task);
  void DeferredDiagnosticWorkerMain();
  void ShutdownDeferredDiagnosticWorker();
  void PublishDeferredNativeTrace();
  bool IsNativeFlightRecorderEnabled() const;
  void StageNativeFlightResource(NativeFlightResourceKind kind, uint64_t object,
                                 uint32_t guest_handle = 0, uint64_t guest_generation = 0);
  void StageNativeFlightDescriptorSlot(NativeDescriptorSlotHandle handle, uint32_t guest_handle,
                                       uint64_t guest_generation);
  void StageNativeTextureFlightResources(const NativeTextureImage& image);
  void StageNativeSurfaceFlightResources(const NativeSurfaceImage& image);
  void MarkNativeSurfaceImageUsed(NativeSurfaceImage& image);
  void CommitNativeFlightSubmission(uint32_t slot, uint64_t submission, uint32_t frame);
  bool CompleteNativeFlightSubmission(uint32_t slot, uint64_t submission);
  void DiscardStagedNativeFlightResources();
  void TraceNativeFlightMutation(std::string_view action, NativeFlightResourceKind kind,
                                 uint64_t object, uint32_t page = 0, uint32_t index = 0,
                                 uint32_t generation = 0);
  void NameNativeFlightObject(VkObjectType type, uint64_t object, std::string_view name);
  bool InitializeNativeGpuProfiler();
  void DestroyNativeGpuProfiler();
  void ExportNativeGpuProfile();
  void AnalyzeCompletedNativeGpuProfile(uint32_t slot,
                                        NativeFrameContextRing::QueryReadbackResources resources);
  void PublishCompletedNativeGpuProfileSamples();
  bool BeginNativeGpuProfileFrame(VkCommandBuffer command_buffer, uint32_t submitted_frame,
                                  uint64_t cpu_wait_ticks);
  void SwitchNativeGpuProfileRange(VkCommandBuffer command_buffer, performance::GpuRange range);
  bool SwitchNativeGpuProfileRegion(VkCommandBuffer command_buffer, performance::GpuRange range,
                                    uint32_t attribution_region);
  void EndNativeGpuProfileFrame(VkCommandBuffer command_buffer);
  void CancelNativeGpuProfileFrame();
  void CancelNativeGpuProfileFrame(uint32_t slot);
  bool IsNativeGpuProfileFrameActive() const;
  void AddNativeGpuProfileCounter(performance::Counter counter, uint64_t value = 1);
  void UpdateNativeMemoryProfile(uint32_t submitted_frame, bool force_sample = false);
  memory::Snapshot CollectNativeMemorySnapshot(uint32_t submitted_frame, uint32_t marker);
  void RecordNativeMemoryLifecycle(memory::ResourceKind kind, memory::LifecycleAction action,
                                   memory::LifecycleReason reason, uint64_t identity,
                                   uint64_t generation, uint64_t parent_identity,
                                   uint64_t logical_bytes, uint64_t retained_bytes,
                                   uint64_t allocation_bytes, uint32_t last_used_frame = 0,
                                   uint32_t auxiliary = 0);
  void CaptureNativeRetainedResources(uint32_t submitted_frame, uint32_t marker);
  void RequestNativeProcessVmScan();
  void JoinNativeProcessVmScan();
  void ExportNativeMemoryProfile(std::vector<memory::Snapshot> samples,
                                 std::vector<memory::LifecycleEvent> events,
                                 std::vector<memory::RetainedResource> retained,
                                 uint64_t overwritten_samples, uint64_t overwritten_events,
                                 uint64_t dropped_retained);
  void FinalizeNativeMemoryProfile(uint32_t submitted_frame);
  bool RecordContentProbe(VkCommandBuffer command_buffer, uint32_t submitted_frame,
                          NativeSurfaceImage* final_surface,
                          NativeTextureImage* final_composite_input,
                          const std::shared_ptr<const NativeTextureResource>& present_source,
                          VkImage presenter_image, VkImageLayout presenter_layout,
                          uint32_t presenter_width, uint32_t presenter_height, bool force = false);
  bool RecordContentProbeImage(VkCommandBuffer command_buffer, uint32_t stage_index, VkImage image,
                               VkFormat format, VkImageLayout layout, uint32_t width,
                               uint32_t height, uint32_t handle, uint32_t address, uint8_t kind,
                               uint32_t mip_level = 0, VkImageAspectFlags aspect_override = 0,
                               uint32_t vertical_band = 0, uint32_t vertical_band_count = 1,
                               NativeContentProbeBuffer* probe_buffer = nullptr,
                               const VkRect2D* sample_region = nullptr);
  bool RecordRoomLightInputs(VkCommandBuffer command_buffer, const NativeCommand& command,
                             uint32_t submitted_frame, uint32_t command_index, uint64_t draw_id);
  static void PublishRoomLightInputs(const std::shared_ptr<NativeRoomLightInputs>& inputs,
                              const std::vector<uint8_t>& payload, bool memory_visible);
  bool RecordDepthStencilDiagnosticProbe(VkCommandBuffer command_buffer, NativeSurfaceImage& image,
                                         uint8_t depth_kind, uint8_t stencil_kind,
                                         std::string_view role = {}, uint32_t trace_wrapper = 0,
                                         uint64_t resource_generation = 0,
                                         const NativePlacementOwner* owner = nullptr);
  bool RecordDepthStencilDiagnosticProbe(VkCommandBuffer command_buffer, NativeTextureImage& image,
                                         uint8_t depth_kind, uint8_t stencil_kind,
                                         std::string_view role = {}, uint32_t trace_wrapper = 0,
                                         uint64_t resource_generation = 0,
                                         const NativePlacementOwner* owner = nullptr);
  bool RecordStencilDiagnosticProbe(VkCommandBuffer command_buffer, NativeSurfaceImage& image,
                                    uint8_t kind);
  bool CreateNativeDescriptors();
  bool EnsureIndexedDescriptorPages(uint32_t page_count);
  bool ActivateCachedDescriptorFallback(NativeDescriptorStatus status, const char* reason);
  bool UpdateIndexedImageDescriptor(NativeDescriptorSlotHandle handle,
                                    const std::array<VkImageView, 4>& views);
  bool UpdateIndexedSamplerDescriptor(NativeDescriptorSlotHandle handle, VkSampler sampler);
  bool ClearIndexedTextureDescriptor(NativeDescriptorSlotHandle handle);
  bool ReclaimCompletedNativeTextureDescriptors(uint64_t completed_submission);
  bool AllocateNativeTextureDescriptor(NativeTextureImage& image);
  bool AllocateNativeSamplerDescriptor(NativeSampler& sampler);
  void RetireNativeTextureDescriptor(NativeTextureImage& image);
  // A2: a resolve that copies a whole surface into a same-format texture and
  // then clears the surface exchanges the two images instead of copying.
  struct PlannedResolveSwap {
    NativeSurfaceImage* surface = nullptr;
    NativeTextureImage* texture = nullptr;
    NativeCommand* command = nullptr;
    bool executed = false;
    bool slots_swapped = false;  // stable-slot mode exchanged descriptor slots
    // EXACT-R0-RENAME (quest/rr/rr.inc, gta4_quest_rr bit 1): a depth rename (R0 d0 -> 13); rr_view = the DEPTH
    // sampled view 13's later draws were prepared with
    bool depth_rename = false;
    VkImageView rr_view = VK_NULL_HANDLE;
    VkImage rr_image = VK_NULL_HANDLE;  // the image rr_view views (O-RR)
  };
  // PlanResolveSwap's scan points this frame (see PrepareFrameTextures) and the
  // command count they index.
  std::vector<uint32_t> resolve_swap_scan_;
  size_t resolve_swap_scan_size_ = 0;
  bool PlanResolveSwap(NativeCommand& command, NativeTextureImage& texture,
                       const std::vector<NativeCommand*>& commands, size_t command_index);
  void ExecuteResolveSwap(PlannedResolveSwap& swap);
  void FinalizePlannedResolveSwaps();
  void UndoPlannedResolveSwaps();
  std::vector<PlannedResolveSwap> planned_resolve_swaps_;
  // Fragment stage for pipelines without a pixel shader but with color
  // attachments: writes nothing, instead of leaving the color undefined.
  VkShaderModule empty_fragment_module_ = VK_NULL_HANDLE;
  // Paged descriptors are built from views during preparation: after a planned
  // swap, the image (view and descriptor lifetime) each object will hold then.
  struct PreparedImageView {
    VkImageView view = VK_NULL_HANDLE;
    uint64_t lifetime = 0;
  };
  std::unordered_map<const NativeTextureImage*, PreparedImageView> prepared_texture_views_;
  std::unordered_map<const NativeSurfaceImage*, PreparedImageView> prepared_surface_views_;
  // gta4_quest_binding_memo: one draw's prepared texture bindings, kept across
  // frames by the recorder. Pointers are only compared with the current lookup,
  // never dereferenced; the arrays are copied into the command on a hit (no
  // command points into the table).
  struct QuestBindingMemoStage {
    const NativeTextureResource* resource = nullptr;
    uint64_t resource_generation = 0;
    const NativeTextureImage* image = nullptr;
    const NativeTextureResource* image_source = nullptr;
    uint64_t image_lifetime = 0;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    uint32_t sampler_index = UINT32_MAX;
    uint32_t pipeline_texture = 0;
    xenos::xe_gpu_texture_fetch_t fetch{};
    NativeDescriptorSlotHandle image_slot{};
    NativeDescriptorSlotHandle sampler_slot{};
    uint8_t stage = 0;
    uint8_t dimension = 0;  // 0 2D, 1 2D array, 2 3D, 3 cube (the full path's switch)
    NativeBindingRealization realization = NativeBindingRealization::kUnused;
  };
  static constexpr size_t kQuestBindingMemoStages = 8;
  static constexpr size_t kQuestBindingMemoEntries = 4096;  // 2-way, by signature
  struct QuestBindingMemoEntry {
    uint64_t signature = 0;  // 0 = empty
    uint64_t policy_epoch = 0;
    uint64_t last_walk = 0;
    uint32_t used_texture_mask = 0;
    uint32_t realized_image_mask = 0;
    uint32_t realized_sampler_mask = 0;
    uint32_t guest_null_texture_mask = 0;
    bool stable = false;
    uint8_t stage_count = 0;
    std::array<QuestBindingMemoStage, kQuestBindingMemoStages> stages{};
  };
  std::vector<QuestBindingMemoEntry> quest_binding_memo_;  // allocated on first use
  uint64_t quest_binding_memo_walk_ = 0;
  // Bumped when the texture-filtering / anisotropy policy GetOrCreateSampler
  // reads changes (BeginModernShaderFrame).
  uint64_t quest_texture_policy_epoch_ = 1;
  // The last issued NativeCommand::quest_binding_id and its value when the
  // latest PrepareFrameTextures began (older ids are
  // stale: their commands were not prepared by it).
  uint64_t quest_next_binding_id_ = 0;
  uint64_t quest_binding_id_floor_ = 0;
  // gta4_quest_lean_bindings, quest/lean/lean_recorder.inc: prepared texture
  // bindings per texture-set LeanId (QuestDrawKey::texset), recorder-owned, never
  // shared with the producer. The in-frame part names a command of the current
  // PrepareFrameTextures walk (valid while frame_walk is that walk's serial; a
  // dynamic set only within its resolve-swap interval). The cross-frame part
  // exists for static sets only (immutable colour textures: no GPU-produced /
  // packed / reflection / swapped image, at most 8 stages) and holds views,
  // samplers, realization and, in the stable mode, the lifetime slots -- never a
  // page or page-local indices. Pointers are compared with the current lookup,
  // never dereferenced.
  struct QuestLeanBindStage {
    const NativeTextureImage* image = nullptr;
    uint64_t image_lifetime = 0;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    uint32_t sampler_index = UINT32_MAX;
    uint8_t stage = 0;
    uint8_t dimension = 0;  // 0 2D, 1 2D array, 2 3D, 3 cube (the full path's switch)
    NativeBindingRealization realization = NativeBindingRealization::kUnused;
  };
  static constexpr size_t kQuestLeanBindStages = 8;
  // 4096 sets x 2 ways, by texset id (a power of two: the set index is the top
  // bits of a multiplicative hash).
  static constexpr size_t kQuestLeanBindEntries = 8192;
  struct QuestLeanBindEntry {
    // In-frame part and the guards every probe reads: the first cache line.
    QuestLeanId texset = 0;  // 0 = empty
    const NativeCommand* frame_source = nullptr;
    uint64_t frame_walk = 0;
    uint64_t inputs_signature = 0;  // texture_inputs_signature of the last source (guard)
    uint64_t last_walk = 0;         // LRU between the two ways
    uint32_t frame_interval = 0;
    uint32_t used_texture_mask = 0;
    bool dynamic = true;
    uint8_t xf_mode = 0;  // 0 none (dynamic / > 8 stages / not recorded), 1 paged, 2 stable
    uint8_t stage_count = 0;
    // Cross-frame part (xf_mode != 0).
    uint32_t realized_image_mask = 0;
    uint32_t realized_sampler_mask = 0;
    uint32_t guest_null_texture_mask = 0;
    uint64_t policy_epoch = 0;    // quest_texture_policy_epoch_
    uint64_t renderer_epoch = 0;  // quest_lean_renderer_epoch_
    std::array<QuestLeanBindStage, kQuestLeanBindStages> stages{};
  };
  // Stable mode only: the lifetime slots of an entry's stages (image, sampler),
  // parallel to quest_lean_bind_table_ (same index), allocated on the first
  // stable walk with the mode on (never touched in the paged mode).
  using QuestLeanBindStableSlots =
      std::array<std::pair<NativeDescriptorSlotHandle, NativeDescriptorSlotHandle>,
                 kQuestLeanBindStages>;
  // One PrepareFrameTextures walk's P4a state (a local of that call).
  struct QuestLeanBindWalk {
    uint32_t mode = 0;  // effective gta4_quest_lean_bindings (0: off for this walk)
    bool stable = false;            // stable (non-paged) indexed mode, else paged
    bool issue_binding_ids = false;  // gta4_quest_compact_shared_key
    // In-frame hits and the old paged reuse copy quest_sampled_views: stable
    // always, paged with gta4_quest_reuse_sampled_views or while P4a is on.
    bool copy_views = false;
    bool self_check = false;  // mode 2 + gta4_validate_native_hot_caches: O4 on hits
    uint64_t serial = 0;             // quest_lean_bind_walk_
    uint32_t interval = 0;           // resolve-swap interval (planned swaps so far)
    NativeCommand* pending = nullptr;  // keyed draw the old path prepares (observed next)
  };
  std::vector<QuestLeanBindEntry> quest_lean_bind_table_;  // allocated on first use
  std::vector<QuestLeanBindStableSlots> quest_lean_bind_stable_slots_;  // stable mode only
  uint64_t quest_lean_bind_walk_ = 0;
  // Bumped by DestroyNativeRendererObjects: image lifetimes, VkSampler and
  // VkPipeline handles are reused after a teardown.
  uint64_t quest_lean_renderer_epoch_ = 1;
  uint32_t quest_lean_sparse_assign_mode_ = 0;  // latched per PrepareFrameTextures
  std::array<uint64_t, 48> quest_lean_bind_counts_{};
  uint64_t quest_lean_bind_o4_total_ = 0;
  // Recorder-owned compact-key counts (draws with/without the compact key,
  // compact hits), flushed into the global stats once per PrepareFrameTextures.
  std::array<uint64_t, 3> quest_compact_counts_{};
  // A11: the frame's last resolve into the frontbuffer is skipped and the
  // present samples this surface, repeating the RGBA8 conversion in its shader.
  NativeSurfaceImage* present_surface_override_ = nullptr;
  bool present_source_unorm8_ = false;
  std::optional<NativeCommand> deferred_frontbuffer_resolve_;
  bool CreateResolveConversionObjects();
  bool CreateTextureDetileObjects();
  // Converts a detile-job texture's raw bytes (raw) into converted, ahead of
  // the image copies that read converted.
  bool RecordTextureDetile(VkCommandBuffer command_buffer,
                           const ResourceRef<NativeTextureResource>& texture,
                           const NativeUploadAllocation& raw,
                           const NativeUploadAllocation& converted, bool batch_barrier);
  void CheckTextureDetileValidations(VkBuffer reused_buffer);
  bool CreateNullImage(VkImageType image_type, VkImageViewType view_type, uint32_t array_layers,
                       VkImageCreateFlags flags, NativeImageResource& resource);
  bool RecordNullImageInitialization(VkCommandBuffer command_buffer);
  bool PrepareFrameDescriptorPool(uint32_t draw_count, uint32_t combined_descriptor_count,
                                  uint32_t combined_set_count);
  bool SynchronizeCachedDescriptorSlot(uint32_t frame_copy);
  bool EnsureCachedDescriptorCapacity(uint32_t frame_copy, uint32_t additional_entries);
  void InvalidateCachedDescriptors(uint64_t image_lifetime);
  VkFormatProperties GetNativeFormatProperties(VkFormat format);
  bool PrepareFrameTextures(VkCommandBuffer command_buffer, bool prepare_present,
                            uint32_t submitted_frame, bool trace_reflections);
  NativeSampler* GetOrCreateSampler(const xenos::xe_gpu_texture_fetch_t& fetch,
                                    const NativeTextureImage* image = nullptr,
                                    NativeSamplerKey* effective_key = nullptr);
  void ReleaseUnusedTextureImages(
      uint32_t submitted_frame, const std::shared_ptr<const NativeTextureResource>& present_source);
  void ReleaseUnusedBufferResources(uint32_t submitted_frame);
  template <typename Visitor>
  static void VisitProtectedTextureGenerations(const NativeCommand& command, Visitor&& visit) {
    VisitNativeCommandTextureGenerations(command, visit);
  }
  void QueueTextureProtection(const NativeCommand& command, bool retain);
  void QueueTextureProtectionLocked(const NativeCommand& command, bool retain);
  static void CollectTextureProtection(const NativeCommand& command);
  // T1 (gta4_quest_producer_stamped_protection).
  bool StampQuestProducerProtection(NativeCommand& command);
  void ReleaseQuestProducerProtection();
  template <typename Set>
  void AppendQueuedTextureProtection(Set& generations) const;
  void ClearNativeFrameCommands();
  template <typename Set>
  static void AddProtectedTextureGenerations(const NativeCommand& command,
                                             Set& generations);
  void CollectProtectedTextureGenerations(
      const std::shared_ptr<const NativeTextureResource>& present_source,
      std::unordered_set<uint64_t>& generations);
  NativeTextureHeapBudgets QueryNativeTextureHeapBudgets() const;
  bool AllocateNativeTextureImage(const VkImageCreateInfo& image_info, NativeTextureImage& image);
  void EvictNativeTextureImages(uint32_t submitted_frame, bool allocation_recovery);
  void RetireNativeTextureImage(std::unique_ptr<NativeTextureImage> image);
  bool ReleaseRetiredTextureImages(bool drain_all = false);
  void DestroyNativeTextureImage(NativeTextureImage& image);
  void DestroyNativeTextureViews(NativeTextureImage& image);
  void DestroyNativeSurfaceImage(NativeSurfaceImage& image);
  void ReleasePendingSurfaceImages();
  void QueueSurfaceImageRelease(uint32_t handle);
  NativeTextureImage* GetOrCreateTextureImage(
      VkCommandBuffer command_buffer, const ResourceRef<NativeTextureResource>& texture,
      NativeTextureUploadBatch* upload_batch = nullptr);
  // A resource the caller owns for the call; the image still takes its own
  // reference (OwnCapturedTexture), as before.
  NativeTextureImage* GetOrCreateTextureImage(
      VkCommandBuffer command_buffer, const std::shared_ptr<const NativeTextureResource>& texture,
      NativeTextureUploadBatch* upload_batch = nullptr) {
    return GetOrCreateTextureImage(command_buffer,
                                   ResourceRef<NativeTextureResource>::Raw(texture.get()),
                                   upload_batch);
  }
  void FlushTextureUploads(VkCommandBuffer command_buffer, NativeTextureUploadBatch& batch);
  NativeSurfaceImage* GetOrCreateSurfaceImage(
      const SurfaceDescriptor& descriptor, bool depth,
      VkSampleCountFlagBits host_sample_override = VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM,
      bool allow_allocation = true);
  VkImageView GetOrCreateTextureMipView(NativeTextureImage& image, uint32_t mip_level);
  VkPipeline GetOrCreateFullscreenPipeline(
      VkFormat destination_format, NativeResolveConversionPipeline::Kind kind,
      VkSampleCountFlagBits destination_samples = VK_SAMPLE_COUNT_1_BIT);
  VkPipeline GetOrCreateResolveConversionPipeline(
      VkFormat destination_format, bool multisampled_source,
      VkSampleCountFlagBits destination_samples = VK_SAMPLE_COUNT_1_BIT);
  VkPipeline GetOrCreateDepthResolvePipeline(VkFormat destination_format);
  VkPipeline GetOrCreateDepthHandoffPipeline(
      VkFormat destination_format,
      VkSampleCountFlagBits destination_samples = VK_SAMPLE_COUNT_1_BIT);
  VkPipeline GetOrCreateHDRPresentPipeline();
  bool RecordResolveConversion(VkCommandBuffer command_buffer, NativeSurfaceImage& source,
                               NativeTextureImage& destination, uint32_t destination_level,
                               int32_t source_left, int32_t source_top, uint32_t source_width,
                               uint32_t source_height, int32_t destination_x, int32_t destination_y,
                               uint32_t destination_width, uint32_t destination_height,
                               const GuestSurfaceView& source_view,
                               const GuestSurfaceView& requested_view,
                               xenos::CopySampleSelect sample_select,
                               int32_t color_exponent,
                               NativeTextureImage* hdr_mirror = nullptr);
  bool RecordDepthResolveConversion(VkCommandBuffer command_buffer, NativeSurfaceImage& source,
                                    NativeTextureImage& destination, uint32_t destination_level,
                                    int32_t source_left, int32_t source_top, int32_t destination_x,
                                    int32_t destination_y, uint32_t copy_width,
                                    uint32_t copy_height, const GuestSurfaceView& source_view,
                                    const GuestSurfaceView& requested_view,
                                    xenos::CopySampleSelect sample_select);
  NativeProducerDepthResolve PrepareProducerDepthResolve(
      VkCommandBuffer command_buffer, size_t command_index, const NativeRenderingTarget& target,
      VkRenderingAttachmentInfo& depth_attachment, VkRenderingAttachmentInfo& stencil_attachment,
      NativeProducerDepthResolveScan& scan);
  NativeProducerDepthResolveStamp CaptureProducerDepthResolveStamp(
      size_t command_index, const NativeSurfaceImage& source,
      const NativeTextureImage& destination) const;
  void CompleteProducerDepthResolve(VkCommandBuffer command_buffer,
                                    NativeProducerDepthResolve& producer);
  bool ConsumeProducerDepthResolve(const NativeProducerDepthResolve& producer,
                                  NativeSurfaceImage& source, NativeTextureImage& destination);
  bool RecordSurfaceMaterialization(VkCommandBuffer command_buffer,
                                    const NativePlacementOwner& owner,
                                    NativeSurfaceImage& destination,
                                    const GuestSurfaceView& destination_view);
  bool EnsureDepthHandoffStencilScratch(NativeSurfaceImage& destination);
  bool RecordDepthSurfaceHandoff(VkCommandBuffer command_buffer,
                                 const NativeCommand& native_command, uint32_t submitted_frame);
  bool RecordPackedDepthAlias(VkCommandBuffer command_buffer, NativeTextureImage& destination);
  bool RefreshPackedDepthAliases(VkCommandBuffer command_buffer, uint64_t source_generation);
  bool PrepareSurfaceContent(VkCommandBuffer command_buffer, NativeSurfaceImage& surface,
                             const SurfaceDescriptor& descriptor, bool depth,
                             uint32_t submitted_frame, RenderPhase render_phase);
  void ClaimSurfaceContent(NativeSurfaceImage& surface, const SurfaceDescriptor& descriptor,
                           bool depth, uint32_t submitted_frame, RenderPhase render_phase,
                           NativePlacementOwner::WriteKind write_kind,
                           VkImageAspectFlags written_aspects = 0,
                           uint64_t source_serial = 0);
  const NativePlacementOwner* FindPlacementOwner(const SurfaceDescriptor& descriptor,
                                                 bool depth) const;
  bool HasCurrentPlacementContent(const NativeSurfaceImage& surface,
                                  const SurfaceDescriptor& descriptor, bool depth,
                                  uint32_t submitted_frame) const;
  bool RecordResolveClears(VkCommandBuffer command_buffer, const NativeCommand& command,
                           const ResolveCommand& resolve, uint32_t submitted_frame);
  bool ResolveRenderingTarget(const NativeCommand& command, VkImageView presenter_view,
                              uint32_t presenter_width, uint32_t presenter_height,
                              NativeRenderingTarget& target, bool allow_allocation = true);
  NativeAttachmentUsage GetRenderingTargetUsage(const NativeCommand& command) const;
  bool TransitionRenderingTarget(VkCommandBuffer command_buffer, NativeRenderingTarget& target);
  bool AllocateUpload(VkDeviceSize size, VkDeviceSize alignment, NativeUploadAllocation& allocation,
                      NativeUploadKind kind = NativeUploadKind::kOther);
  VkPipeline GetOrCreatePipeline(const NativePipelineState& state,
                                 const NativeFixedFunctionState& fixed_function_state,
                                 uint32_t primitive_type, const NativeRenderingTarget& target,
                                 uint32_t user_pointer_stride = 0,
                                 bool primitive_restart_enable = false, bool prewarm = false);
  // S1 GetOrCreatePipeline's vertex input build, factored unchanged (S1's L1 compares the member vertex input state
  // of two pipelines on it). nullptr = built, else GetOrCreatePipeline's reject reason.
  const char* BuildNativeVertexInput(const NativePipelineState& state,
                                     const std::array<uint32_t, kVertexStreamCount>& strides, bool user_pointer,
                                     const ui::vulkan::VulkanDevice* vulkan_device,
                                     std::vector<VkVertexInputAttributeDescription>& attributes,
                                     std::vector<VkVertexInputBindingDescription>& bindings);
  VkPipeline GetOrCreateDrawPipeline(const NativeCommand& command, uint32_t primitive_type,
                                     const NativeRenderingTarget& target,
                                     uint32_t user_pointer_stride = 0,
                                     bool primitive_restart_enable = false, bool prewarm = false);
  // P4b-0: what GetOrCreateDrawPipeline reads from a draw, so the lookup does
  // not need a NativeCommand (P5 records are not commands).
  // GetOrCreateDrawPipeline(command, ...) is a wrapper that fills it.
  struct QuestDrawPipelineView {
    const NativePipelineState* state = nullptr;
    const NativeFixedFunctionState* fixed = nullptr;
    uint64_t memo_signature = 0;
    uint64_t quest_identity = 0;
    const NativePipelineState* hint_state = nullptr;
    // P4b only: filled while gta4_quest_lean_pipeline is on (the command's
    // cold tail is not read otherwise; empty key = not eligible).
    QuestDrawKey key{};
    CommandType type = CommandType::kPresent;
    // P4b: the key may be used (no recorder-side edit of the draw: not a
    // temporal instance / composite prefilter).
    bool lean_eligible = false;
  };
  VkPipeline GetOrCreateDrawPipelineCore(const QuestDrawPipelineView& view, uint32_t primitive_type,
                                         const NativeRenderingTarget& target,
                                         uint32_t user_pointer_stride, bool primitive_restart_enable,
                                         bool prewarm);
  void TryPrewarmDrawPipeline(const NativeCommand& command);
  bool GetRequiredVertexStreams(const NativePipelineState& state,
                                std::array<bool, kVertexStreamCount>& required_streams) const;
  // see the QuestT5 members: worker hints, the recorder's per-frame latch, and
  // the hinted forms of the recorder's per-draw lookups (each falls back to the
  // plain call when its mode is off or no hint fits).
  void QuestWriteRecorderHints(NativeCommand& command);
  void LatchQuestT5Modes();
  // quest/lean/lean_recorder.inc: recorder fast paths keyed by the command's
  // QuestDrawKey (see the QuestLeanBind* and QuestLeanPipe* members). All
  // recorder-thread only.
  enum class QuestLeanBindOutcome : uint8_t { kFallback, kInFrame, kCrossFrame, kFailed };
  // reuse_sampled_views: gta4_quest_reuse_sampled_views, read once per walk by
  // the caller (the old paged reuse then follows walk.copy_views).
  void QuestLeanBindBeginWalk(QuestLeanBindWalk& walk, bool eligible, bool issue_binding_ids,
                              bool reuse_sampled_views);
  bool QuestLeanBindGate(const QuestLeanBindWalk& walk, const NativeCommand& command) const;
  template <typename PreparedImage>
  QuestLeanBindOutcome QuestLeanTryBindings(QuestLeanBindWalk& walk, NativeCommand& command,
                                            const PreparedImage& prepared_image);
  void QuestLeanObserveBindings(QuestLeanBindWalk& walk);
  // 0 when the entry's cross-frame part applies to this draw (lookup: the
  // walk's prepared_image, or a find-only lookup), else the miss count index.
  template <typename Lookup>
  size_t QuestLeanBindXfAdmit(const QuestLeanBindEntry& entry, const NativeCommand& command,
                              bool stable, const Lookup& lookup);
  void QuestLeanBindFillXf(QuestLeanBindEntry& entry, const NativeCommand& command,
                           const QuestLeanBindWalk& walk);
  // O4 (mode 1, and the mode-2 self-check): 0 when equal, else the
  // mismatching field's count index.
  size_t QuestLeanBindCompareInFrame(const NativeCommand& source, const NativeCommand& command,
                                     const QuestLeanBindWalk& walk, uint32_t& bad_stage);
  size_t QuestLeanBindCompareXf(const QuestLeanBindEntry& entry, const NativeCommand& command,
                                const QuestLeanBindWalk& walk, uint32_t& bad_stage);
  // Counts an O4 mismatch (session-sticky FAIL) and logs the first ones.
  void QuestLeanBindNoteO4(const QuestLeanBindWalk& walk, const NativeCommand& command,
                           const char* kind, size_t field, uint32_t stage);
  bool QuestLeanBindOnCurrentPage(const NativeCommand& source) const;
  // Index of an entry of quest_lean_bind_table_ (for the stable slots).
  size_t QuestLeanBindIndex(const QuestLeanBindEntry& entry) const {
    return size_t(&entry - quest_lean_bind_table_.data());
  }
  // Sparse working-set assignment (gta4_quest_sparse_assign): the keys of the
  // stages in stage_mask, every other stage's key 0 (dropping a key-0 stage
  // changes neither the planner nor the result). stage_slots(stage, image
  // slot, sampler slot) fills the wanted page slots of a masked stage.
  template <typename StageSlots>
  bool QuestLeanAssignStages(NativeCommand& command,
                             const std::array<uint64_t, kTextureStageCount>& image_keys,
                             const std::array<uint64_t, kTextureStageCount>& sampler_keys,
                             uint32_t stage_mask, const StageSlots& stage_slots);
  // AssignIndexedWorkingSet, through QuestLeanAssignStages while
  // gta4_quest_sparse_assign is on (old memo and full paths).
  template <typename DescriptorKey>
  bool QuestAssignIndexedWorkingSet(NativeCommand& command, const DescriptorKey& key);
  // The binding a draw's stage resolves to, independent of page-local indices
  // (paged: the page slot's lifetime and views, its VkSampler); for O8 / O4.
  std::pair<uint64_t, uint64_t> QuestLeanCanonicalStageBinding(const NativeCommand& command,
                                                               uint32_t stage) const;
  void QuestLeanRecorderReset();   // DestroyNativeRendererObjects
  void QuestLeanRecorderReport();  // LatchQuestT5Modes, once per recorded frame
  bool QuestRequiredVertexStreams(const NativeCommand& command,
                                  std::array<bool, kVertexStreamCount>& required_streams);
  bool QuestResolveRenderingTarget(const NativeCommand& command, VkImageView presenter_view,
                                   uint32_t presenter_width, uint32_t presenter_height,
                                   NativeRenderingTarget& target);
  bool QuestUploadVertexStream(VkCommandBuffer command_buffer, const NativeCommand& command,
                               uint32_t stream, NativeFrameResources& resources,
                               NativeUploadAllocation& allocation);
  void BumpQuestSurfaceEpoch() { quest_surface_epoch_.fetch_add(1, std::memory_order_release); }
  bool UploadBufferResource(const ResourceRef<NativeBufferResource>& resource,
                            VkCommandBuffer command_buffer, bool index_buffer, bool index32,
                            const NativePipelineState* vertex_state, uint32_t vertex_stream,
                            NativeFrameResources& resources, NativeUploadAllocation& allocation);
  bool CreateNativePersistentBufferBlock(uint64_t block_id, VkDeviceSize capacity);
  void DestroyNativePersistentBufferBlock(uint64_t block_id);
  void DestroyNativePersistentBuffers();
  // The persistent entry the owner's memo holds for key, marked as used by the
  // frame being recorded; null if the memo is empty, stale or for another key.
  NativePersistentBufferEntry* UsePersistentMemo(const NativeBufferResource& owner,
                                                 const NativePersistentBufferKey& key);
  void TouchPersistentEntry(NativePersistentBufferEntry& entry);
  bool GetOrCreatePersistentBuffer(VkCommandBuffer command_buffer,
                                   const ResourceRef<NativeBufferResource>& owner,
                                   const NativePersistentBufferKey& key, const uint8_t* source,
                                   VkDeviceSize size, NativeUploadKind upload_kind,
                                   NativeUploadAllocation& allocation);
  bool EnsureFrameConstantArenaCapacity();
  bool FindFrameConstantBuffer(NativeConstantBufferKind kind, uint64_t immutable_identity,
                               NativeUploadAllocation& allocation) const;
  bool GetOrCreateFrameConstantBuffer(NativeConstantBufferKind kind, uint64_t immutable_identity,
                                      std::span<const uint8_t> source_bytes, bool guest_word_order,
                                      NativeUploadAllocation& allocation,
                                      size_t reserve_bytes = 0,
                                      bool compare_upload = true);  // R11 bit 4: false = plain copy
  bool ResetFrameConstantArena(uint32_t slot, uint64_t completed_submission, bool unsubmitted);
  void DestroyNativeFrameConstantArenas();
  void ReleaseUnusedPersistentBuffers(uint64_t completed_submission);
  bool ActivateNativeFrameSlot(uint32_t slot);
  bool CompleteNativeFrameSlot(uint32_t slot, uint64_t submission,
                               uint64_t* profile_processing_ticks = nullptr,
                               uint64_t* actual_wait_ticks = nullptr);
  bool CompleteActiveNativeFrameSlot(uint64_t* profile_processing_ticks = nullptr,
                                     uint64_t* actual_wait_ticks = nullptr);
  bool CompleteSecondaryNativeFrameSlot(uint64_t* profile_processing_ticks = nullptr,
                                        uint64_t* actual_wait_ticks = nullptr);
  void RollbackActiveNativeFrameSlot();
  bool RecoverFailedNativeFrameRecording();
  bool BindCommonDrawState(VkCommandBuffer command_buffer, const NativeCommand& command,
                           VkPipeline pipeline, uint32_t width, uint32_t height,
                           uint32_t logical_width, uint32_t logical_height,
                           VkSampleCountFlagBits samples, NativeFrameResources& resources,
                           const NativeRenderingTarget& target);
  // R7 v2 A-full: the shared-constant key and its identity, out of BindCommonDrawState
  // with no behaviour change (the bytes: FillNativeSharedConstants in
  // graphics_system.cpp). `observe` (the census / a look-ahead, no recording): no
  // counters, no logs, no tone-LUT creation, the index arrays always filled (compact_key
  // false).
  bool BuildSharedConstantKey(const NativeCommand& command, const NativeRenderingTarget& target,
                              uint32_t width, uint32_t height, uint32_t logical_width,
                              uint32_t logical_height, VkSampleCountFlagBits samples,
                              uint32_t compact_mode, bool observe,
                              NativeSharedConstantSemanticKey& shared_key, bool& compact_key);
  bool ResolveSharedIdentity(const NativeCommand& command,
                             NativeSharedConstantSemanticKey& shared_key, bool compact_key,
                             uint32_t compact_mode, uint64_t& identity);
  // gta4_quest_r113 bit 2, quest/cpu/r113_a.inc: every input of BuildSharedConstantKey /
  // ResolveSharedIdentity as words (R113R8Gather; false: not memoizable), and the memo lookup
  // BindCommonDrawState makes before it (0 off / bypass, 1 miss, 2 hit: `memo`).
  bool R113R8Gather(const NativeCommand& command, const NativeRenderingTarget& target, uint32_t width,
                    uint32_t height, uint32_t logical_width, uint32_t logical_height,
                    VkSampleCountFlagBits samples, uint32_t compact_mode, quest_r113a::R8Inputs& in) const;
  int R113R8Lookup(const NativeCommand& command, const NativeRenderingTarget& target, uint32_t width,
                   uint32_t height, uint32_t logical_width, uint32_t logical_height,
                   VkSampleCountFlagBits samples, uint32_t compact_mode, quest_r113a::R8Inputs& in,
                   NativeUploadAllocation& memo);
  void LogVectorFontDraw(const NativeCommand& command, uint32_t submitted_frame,
                         size_t command_index) const;
  bool IsHoveGantryGeometryCandidate(const NativeCommand& command) const;
  bool RecordNativeFrame(VkCommandBuffer command_buffer, uint32_t width, uint32_t height,
                         VkImage presenter_image, VkImageView presenter_view,
                         uint32_t submitted_frame,
                         const std::shared_ptr<const NativeTextureResource>& present_source,
                         const std::shared_ptr<const EnvironmentalDataV2>& environmental_data,
                         bool hdr_output, float hdr_headroom, bool& presenter_transfer_written,
                         bool& presenter_written, bool trace_stages, uint32_t trace_sequence,
                         bool force_content_probe);
  bool RecordPrimitive(VkCommandBuffer command_buffer, const NativeCommand& command, uint32_t width,
                       uint32_t height, const NativeRenderingTarget& target,
                       NativeFrameResources& resources);
  bool RecordPrimitiveUp(VkCommandBuffer command_buffer, const NativeCommand& command,
                         uint32_t width, uint32_t height, const NativeRenderingTarget& target,
                         NativeFrameResources& resources);
  // Consecutive DrawPrimitiveUp commands with identical state drawn as one
  // indexed triangle list over their concatenated vertices.
  bool RecordPrimitiveUpBatch(VkCommandBuffer command_buffer,
                              const std::vector<const NativeCommand*>& run, uint32_t width,
                              uint32_t height, const NativeRenderingTarget& target,
                              NativeFrameResources& resources);
  bool RecordIndexedPrimitive(VkCommandBuffer command_buffer, const NativeCommand& command,
                              uint32_t width, uint32_t height, const NativeRenderingTarget& target,
                              NativeFrameResources& resources);
  bool RecordClear(VkCommandBuffer command_buffer, const NativeCommand& command,
                   const NativeRenderingTarget& target,
                   bool skip_depth_stencil = false);
  bool RecordResolve(VkCommandBuffer command_buffer, const NativeCommand& command,
                     uint32_t submitted_frame,
                     NativeTextureImage* high_precision_destination = nullptr,
                     bool* high_precision_written = nullptr,
                     const NativeProducerDepthResolve* producer_depth_resolve = nullptr);
  NativeTextureImage* EnsureHDRPresentMirror(uint32_t width, uint32_t height);
  void DestroyHDRPresentMirrors();
  struct N1PresentTarget;  // quest/n1/n1_cvars.inc: RecordPresent's E target
  bool RecordPresent(VkCommandBuffer command_buffer, VkImage presenter_image,
                     VkImageView presenter_view, uint32_t presenter_width,
                     uint32_t presenter_height,
                     const std::shared_ptr<const NativeTextureResource>& present_source,
                     NativeTextureImage* high_precision_source, bool hdr_output, float hdr_headroom,
                     bool& transfer_written, NativeTextureImage* authoritative_source = nullptr,
                     N1PresentTarget* n1 = nullptr);  // quest/n1/n1_cvars.inc
  bool ReadbackTextureToGuest(const TextureLockCommand& command, TextureLockResult& result);
  void DestroyTextureReadbackObjects();
  void DestroyNativeRendererObjects();
  void DestroyVulkanWorkerObjects();

  rex::memory::Memory* memory_ = nullptr;
  ui::WindowedAppContext* app_context_ = nullptr;
  std::unique_ptr<ui::GraphicsProvider> provider_;
  std::unique_ptr<ui::Presenter> presenter_;

  std::mutex render_mutex_;
  std::condition_variable render_condition_;
  NativeSnapshotResource snapshot_pool_;
  NativeCommandPool<NativeCommand> native_command_pool_;
  // gta4_quest_lean 2: the render worker's lean expansions. A pool allocates on
  // one thread only (native_command_pool_ is the producer's); retirement
  // recycles them into this pool (RetireBatch).
  NativeCommandPool<NativeCommand> quest_lean_expand_pool_;
  NativeOwnedCommands<NativeCommand, true> render_queue_;
  // Draws captured but not yet published to render_queue_ (guarded by
  // command_capture_mutex_); flushed in batches and before any other command.
  std::vector<NativeCommandPool<NativeCommand>::Owner> staged_draw_commands_;
  // Worker-owned bulk handoff. Pending commands remain resource-protected
  // across presents, allocation recovery and synchronous readback boundaries.
  NativeOwnedCommands<NativeCommand> worker_command_batch_;
  size_t worker_command_cursor_ = 0;
  template <typename Set>
  void AppendWorkerTextureProtection(Set& generations) const;
  // Its own lock, not render_mutex_: the title thread retains a command's
  // generations before queueing it and the worker releases them after taking
  // it, so neither holds the queue lock for this. In between, the command is
  // counted twice (queue index and staging or worker batch), which only
  // widens the protected set. Lock order: render_mutex_, then this.
  NativeTextureProtectionIndex queued_texture_protection_;
  mutable std::mutex queued_protection_mutex_;
  // gta4_quest_producer_stamped_protection, see StampQuestProducerProtection:
  // Sets in increasing epoch order, guarded by queued_protection_mutex_; the
  // producer appends to the newest, the worker drops the oldest. A set may list
  // a generation more than once.
  struct QuestProducerProtectionSet {
    uint32_t epoch = 0;
    std::vector<uint64_t> generations;
  };
  static constexpr uint32_t kQuestProducerProtectionEpochCommands = 4096;
  std::vector<QuestProducerProtectionSet> quest_producer_protection_sets_;
  std::vector<std::vector<uint64_t>> quest_producer_protection_spare_;
  // Producer state, guarded by command_capture_mutex_.
  uint32_t quest_producer_protection_epoch_ = 1;
  uint32_t quest_producer_protection_commands_ = 0;
  bool quest_producer_protection_on_ = false;  // latched at each epoch start
  // Commands stamped, fresh generations, lock takes; flushed once per epoch.
  std::array<uint64_t, 3> quest_producer_protection_counts_{};
  // Set once the cvar was first latched on; never cleared. While false the
  // producer and worker run the per-command scheme exactly as before.
  std::atomic<bool> quest_producer_protection_used_{false};
  // Worker only: sets with an older epoch than this were released.
  uint32_t quest_worker_protection_released_below_ = 0;
  uint32_t queued_title_presents_ = 0;
  TextureBurst texture_burst_;
#if defined(__ANDROID__)
  struct PrepRequest { VkFormat format; uint32_t width, height, levels; };
  struct PrepImage {
    NativeImageAllocationKey key{};
    VkImageView view = VK_NULL_HANDLE;
    VkImageSubresourceRange range{};
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint32_t type = UINT32_MAX;
    VkDeviceSize bytes = 0;
  };
  std::atomic<uint32_t> prep_views_taken_{0}, prep_views_failed_{0};
  TexturePrep<PrepRequest, PrepImage> texture_prep_;
  bool texture_prep_started_ = false;
  using BlockHint = std::weak_ptr<const NativeTextureResource>;
  TexturePrep<BlockHint, PreparedBlocks> texture_blocks_;
  std::atomic<uint32_t> batch_detiles_{0}, detile_batches_{0};
  std::atomic<uint32_t> scene_blocks_offered_{0}, scene_blocks_taken_{0}, scene_dispatches_saved_{0};
  bool texture_blocks_started_ = false;
#endif
  bool producer_waiting_ = false;
  // gta4_quest_r112 bit 64: the render worker is blocked in its wait on render_condition_ (written
  // in that wait's predicate, read by the producers; render_mutex_).
  bool render_worker_sleeping_ = false;
  uint64_t diagnostic_submit_sequence_ = 0;
  uint32_t diagnostic_producer_epoch_ = 1;
  std::atomic<bool> render_worker_running_{false};
  std::thread render_worker_;
  // Authoritative render-worker state. State commands mutate this object in
  // place; immutable snapshots are created only for commands that are retained
  // for later frame recording.
  NativePipelineState pipeline_state_{};
  uint64_t pipeline_snapshot_reuses_=0,shader_snapshot_reuses_=0;
  uint64_t zero_dof_skips_=0,postfx_direct_writes_=0;
  std::shared_ptr<const NativePipelineState> last_pipeline_snapshot_;
  std::shared_ptr<const NativeShaderState> last_shader_snapshot_;
  // T1 (gta4_quest_raw_refs), render worker: raw references to the snapshots
  // above were handed out, so each is pinned when replaced.
  bool quest_pipeline_snapshot_raw_ = false;
  bool quest_shader_snapshot_raw_ = false;
  uint32_t quest_worker_raw_mode_ = 0;  // Latched at each Present the worker takes.
  // Pins (carried producer pin frames, replaced snapshots) waiting for the end
  // of the worker's current command, and the highest producer serial among them.
  std::vector<std::shared_ptr<const void>> quest_worker_pins_;
  uint64_t quest_worker_pin_serial_ = 0;
  // The pin bundles of the frame being recorded (current_frame_) and of the one
  // being assembled (assembly_frame_), swapped with them (SwapAssemblyFrame).
  std::shared_ptr<CapturePinFrame> quest_frame_pins_;
  std::shared_ptr<CapturePinFrame> quest_assembly_pins_;
  // Highest producer pin frame serial released so far (compare mode checks).
  std::atomic<uint64_t> quest_released_pin_serial_{0};
  // Render worker: the last prefix hashed per bank (vertex, pixel), reused
  // while consecutive draws upload the same version.
  struct ConstantUploadHashMemo {
    std::shared_ptr<const ConstantStateVersion> version;
    uint32_t bytes = 0;
    uint64_t hash = 0;
  };
  std::array<ConstantUploadHashMemo, 2> constant_upload_hash_memo_{};
  ResourceRef<NativePipelineState> SnapshotPipeline(const NativeCommand&, bool);
  NativeOwnedCommands<NativeCommand> current_frame_;
  NDP_VIEW_ACCESSORS(current_frame_, NativeCommand)  // [r0] Lite / Cmd / CmdC / View / Id / Scr (quest/ndp/ndp_view.h)
  DirtyStateDelta producer_dirty_delta_;     // command_capture_mutex_
  struct CapacityPointerHash {
    size_t operator()(uintptr_t value) const noexcept { return size_t(NativeMixHash(value)); }
  };
  NativeFlatSet<uintptr_t, CapacityPointerHash> capacity_vertex_versions_;
  NativeFlatSet<uintptr_t, CapacityPointerHash> capacity_pixel_versions_;
  std::vector<NativeCommand*> capacity_constant_commands_;
  // Upper bound of the frame's constant arena use, accumulated by the render
  // worker as it assembles draws (pipelined recording), so the recorder need
  // not walk every command before recording. A version change between
  // consecutive draws counts a new bank: versions never recur once replaced
  // on one device, and interleaved devices only overcount.
  struct NativeConstantBound {
    VkDeviceSize bytes = 0;
    size_t draws = 0;
    const void* last_vertex = nullptr;
    const void* last_pixel = nullptr;
    // PrepareFrameTextures' descriptor pool sizing inputs.
    uint32_t all_draws = 0;  // Including draws without constant state.
    uint32_t resolves = 0;
    uint32_t depth_handoffs = 0;
    std::vector<uint64_t> packed_alias_generations;  // Distinct.
    // PlanResolveSwap's scan points, built while assembling.
    uint32_t scan_commands = 0;
    std::vector<uint32_t> swap_scan;
    std::array<uint64_t, kRenderTargetCount + 1> scan_previous{};
    bool scan_force = true;
    // RecordNativeFrame's scans: a draw with a water-surface shader, and the
    // epoch stamped on every texture the frame reads (assembly_read_epoch).
    bool has_water = false;
    uint32_t read_epoch = 0;
    bool valid = false;
  };
  NativeConstantBound assembly_constant_bound_;  // Render worker.
  NativeConstantBound frame_constant_bound_;     // current_frame_'s, set at swap.
  uint64_t upload_on_demand_growths_ = 0;
  uint64_t upload_growths_at_last_plan_ = 0;
  uint32_t upload_frames_since_plan_ = 0;
  struct BufferCaptureCacheSlot {
    uint32_t handle = 0;
    uint32_t flags = 0;
    uint32_t address = 0;
    uint32_t size = 0;
    uint64_t epoch = 0;
    std::weak_ptr<const NativeBufferResource> resource;
    bool recent = false;
  };
  // Two-way sets under a multiplicative hash: far views draw a few thousand
  // distinct buffers a frame, and a direct-mapped table indexed by handle bits
  // sent colliding ones to the locked map on every draw.
  template <typename Slots>
  static auto& CaptureCacheWay(Slots& slots, uint32_t handle) {
    constexpr size_t kSets = std::tuple_size_v<Slots> / 2;
    static_assert(kSets && !(kSets & (kSets - 1)));
    const size_t set = size_t((handle * 0x9E3779B1u) >> (32 - std::countr_zero(kSets)));
    auto& first = slots[set * 2];
    auto& second = slots[set * 2 + 1];
    auto* way = first.handle == handle ? &first
                : second.handle == handle ? &second
                : !first.handle ? &first
                : !second.handle ? &second
                : first.recent ? &second : &first;
    first.recent = way == &first;
    second.recent = way == &second;
    return *way;
  }
  template <typename Slots>
  static void ForgetCaptureCache(Slots& slots, uint32_t handle) {
    constexpr size_t kSets = std::tuple_size_v<Slots> / 2;
    const size_t set = size_t((handle * 0x9E3779B1u) >> (32 - std::countr_zero(kSets)));
    for (size_t way = 0; way < 2; ++way)
      if (slots[set * 2 + way].handle == handle) slots[set * 2 + way].handle = 0;
  }
  std::array<BufferCaptureCacheSlot, 8192> buffer_capture_cache_{};  // command_capture_mutex_
  std::atomic<uint64_t> buffer_resources_epoch_{1};
  BufferCaptureCacheSlot& BufferCaptureSlot(uint32_t handle) {
    return CaptureCacheWay(buffer_capture_cache_, handle);
  }
  void ForgetBufferCapture(uint32_t handle) {
    // The lean buffer capture epoch (gta4_quest_lean_stats O8), global (P0) and per
    // handle (key fix).
    if (quest_lean_count_forgets_.load(std::memory_order_relaxed)) {
      quest_lean_buffer_forgets_.fetch_add(1, std::memory_order_relaxed);
      QuestLeanNoteBufferEvent(handle);
      // gta4_quest_t4 bit 64: ep_bp_b / ep_nolock.
      if (g_quest_t4_shared.load(std::memory_order_relaxed) & kQuestT4SharedT0) [[unlikely]]
        QuestT4NoteForget(handle, true);
    }
    ForgetCaptureCache(buffer_capture_cache_, handle);
    // The 32-byte table forgets the same handles (null until
    // gta4_quest_buffer_slot32 was first turned on).
    if (buffer_capture_cache32_) ForgetCaptureCache(buffer_capture_cache32_->slots, handle);
  }
  // T3 A, gta4_quest_buffer_slot32: the same two-way capture cache with 32-byte
  // slots, so one 64-byte line holds a whole set (the 48-byte slots above put a
  // set across two lines: two DRAM misses per stream per draw). The slot drops
  // the flags/address/size copies: a slot only ever names a resource captured
  // with exactly those words (remember() is called with matching resources
  // only, and a resource's words are immutable), so comparing them on the
  // resource itself is the same test. Latched at each captured Present; when
  // the latch changes, the table taking over is emptied so neither table can
  // keep a slot the other one replaced.
  struct BufferCaptureSlot32 {
    uint32_t handle = 0;
    bool recent = false;
    uint64_t epoch = 0;
    std::weak_ptr<const NativeBufferResource> resource;
  };
  static_assert(sizeof(void*) != 8 || sizeof(BufferCaptureSlot32) == 32);
  struct alignas(64) BufferCaptureCache32 {
    std::array<BufferCaptureSlot32, std::tuple_size_v<decltype(buffer_capture_cache_)>> slots{};
  };
  std::unique_ptr<BufferCaptureCache32> buffer_capture_cache32_;  // command_capture_mutex_
  bool buffer_slot32_active_ = false;                             // command_capture_mutex_
  // Read by buffer reclamation: while set, a reclaimed handle is queued for
  // the producer to forget at its next Present instead of bumping
  // buffer_resources_epoch_ (which sent every slot of every buffer to the
  // locked map once). A reclaimed resource had no owner but the map, so its
  // weak_ptr has expired and its slot already misses until then.
  std::atomic<bool> buffer_slot32_reclaim_by_handle_{false};
  std::vector<uint32_t> buffer_slot32_reclaimed_;  // buffer_resource_mutex_
  // Producer-local statistics (no shared atomics per stream per draw); added
  // to the buffer_* atomics and g_quest_buffer_slot32_stats at each Present.
  struct BufferSlot32Counts {
    uint64_t requests = 0, validations = 0, reuses = 0;  // As the buffer_* atomics.
    uint64_t captures = 0, fast = 0, slow = 0, forgets = 0;
  };
  BufferSlot32Counts buffer_slot32_counts_;  // command_capture_mutex_
  // gta4_quest_shader_mask_cache: producer-local cached / derived /
  // compare-mismatch counts, flushed into g_quest_shader_mask_stats by
  // QuestBufferSlot32OnPresent (no shared atomic RMW per draw).
  std::array<uint64_t, 3> shader_mask_counts_{};  // command_capture_mutex_
  void QuestBufferSlot32OnPresent();
  void PrefetchBufferCapture(uint32_t handle) const;
  // S4 X (gta4_quest_xf, quest/cpu/xf_cuts.inc): CaptureBufferResource in four always-inlined parts, so the
  // cross-frame stream-set touch runs exactly today's code for each member (the effects match by construction).
  // CaptureBufferResource = Decode, Begin, Fast, Slow.
  //   Decode: the guest header (translation, metadata; a reject is logged and the capture answers null);
  //   Begin:  the capture-cache way (CaptureCacheWay: recency), cache epoch, pin frame and slot, ++captures;
  //   Fast:   the slot fast path (today's block: pin / lock, header words, validate-once frame, sampled range or
  //           the watch). `hint`: an owning reference to the resource the slot is known to name (the X touch
  //           checked the way's handle, epoch and control block: the pin / weak-lock lookup would return it),
  //           replacing the weak_ptr::lock only: where today's lookup locks (no pin of this pin frame on the
  //           slot), a copy of `hint` is pinned as today's lock result would be (pins, pin slot and pin statistics
  //           as today); `guest_hint` the payload's host address (TranslateVirtual of the guest address, cached per
  //           member) and `clean_hint` the X2d gate / proof copy (QuestBufferWatchRangeMatches). Null: the slot
  //           path did not answer (a mismatch clears the way, as today); then Slow, as today. An answer is never
  //           null.
  //   Slow:   the locked map, recapture compare, copy and replace.
  struct BufferCaptureState {
    uint32_t handle = 0, flags = 0, data_address = 0, data_size = 0;
    bool guest_locked = false;
    BufferCaptureSlot32* slot32 = nullptr;
    BufferCaptureCacheSlot* cache_slot = nullptr;
    uint64_t cache_epoch = 0;
    CapturePinFrame* pins = nullptr;
    CapturePinSlot* pin_slot = nullptr;
    BufferSlot32Counts* local = nullptr;
  };
  // gta4_quest_xf: QuestBufferWatchRangeMatches' clean as the touch knows it: known_clean when the X2d done gate
  // held or the member's proof copy is clean (which implies the resource's own proof); else the resource is asked,
  // as today.
  struct QuestBufferCleanHint {
    bool known_clean = false;
  };
  static void CaptureBufferReject(uint32_t handle, const char* reason, uint32_t flags, uint32_t data_address,
                                  uint32_t data_size);
  bool CaptureBufferDecode(uint32_t handle, BufferCaptureState& c);
  void CaptureBufferBegin(BufferCaptureState& c);
  ResourceRef<NativeBufferResource> CaptureBufferFast(BufferCaptureState& c,
                                                      const std::shared_ptr<const NativeBufferResource>* hint,
                                                      const uint8_t* guest_hint,
                                                      const QuestBufferCleanHint* clean_hint);
  ResourceRef<NativeBufferResource> CaptureBufferSlow(BufferCaptureState& c);
  // gta4_quest_buffer_watch, T3 A / reference P5: the guest pages of captured
  // vertex/index buffers are write-watched with the SDK's physical memory
  // access callbacks (xmemory.h). The invalidation callback (any writing
  // thread, inside the SIGSEGV handler, under the global critical region) only
  // stamps per-page write epochs with a new serial; it takes no lock of this
  // class and allocates nothing. A buffer whose bytes were proved equal to its
  // capture after its pages were protected
  // (NativeBufferResource::quest_watch_serial) and whose pages carry no newer
  // epoch cannot have changed, so the per-frame sampled shadow sweep would
  // match: the producer skips it. Everything else runs today's code.
  struct BufferWatchCounts {
    uint64_t arms = 0, skipped = 0, validated = 0, missed = 0, dirty = 0, reverified = 0,
             refused = 0, full_checked = 0, missed_full = 0;
  };
  BufferWatchCounts buffer_watch_counts_;                         // command_capture_mutex_
  bool buffer_watch_active_ = false;                              // command_capture_mutex_
  bool buffer_watch_validate_ = false;                            // command_capture_mutex_
  bool buffer_watch_vma_guard_ = false;                           // command_capture_mutex_
  uint32_t buffer_watch_frame_arms_ = 0;                          // command_capture_mutex_
  uint64_t buffer_watch_frame_reverify_bytes_ = 0;                // command_capture_mutex_
  uint64_t buffer_watch_frame_full_bytes_ = 0;                    // command_capture_mutex_
  uint32_t buffer_watch_active_frames_ = 0;                       // command_capture_mutex_
  std::unordered_map<uint32_t, uint8_t> buffer_watch_handle_arms_;  // command_capture_mutex_
  uint64_t buffer_watch_blacklisted_ = 0;                         // command_capture_mutex_
  // Registered once, on the first latch on; unregistered in Shutdown. The
  // epoch arrays are allocated before and freed after it (never in between).
  void* buffer_watch_callback_ = nullptr;                         // command_capture_mutex_
  std::unique_ptr<std::atomic<uint64_t>[]> buffer_watch_page_epochs_;   // 4 KiB pages
  std::unique_ptr<std::atomic<uint64_t>[]> buffer_watch_block_epochs_;  // 256 KiB blocks
  // Set (release) once the epoch arrays exist, before the callback is
  // registered; read (acquire) by the render worker's texture readback, which
  // writes guest memory through the physical view without a fault.
  std::atomic<bool> buffer_watch_epochs_ready_{false};
  // Bumped only by the callback (under the global critical region); read by
  // arming under the same region.
  std::atomic<uint64_t> buffer_watch_serial_{1};
  static std::pair<uint32_t, uint32_t> QuestBufferWatchInvalidated(void* context,
                                                                   uint32_t physical_start,
                                                                   uint32_t length, bool exact);
  uint64_t QuestBufferWatchArm(uint32_t handle, uint32_t guest_address, uint32_t size,
                               uint32_t& physical_out, bool& refused_for_good);
  bool QuestBufferWatchClean(const NativeBufferResource& resource) const;
  // S4 X: QuestBufferWatchClean of a proof {serial, physical} over `size` bytes (the resource's own fields in
  // QuestBufferWatchClean; a gta4_quest_xf member copy otherwise).
  bool QuestBufferWatchCleanAt(uint64_t serial, uint32_t physical, uint32_t size) const;
  // `clean_hint` (gta4_quest_xf touch only; null everywhere else): see QuestBufferCleanHint.
  bool QuestBufferWatchRangeMatches(const NativeBufferResource& resource, const uint8_t* guest,
                                    uint32_t size,
                                    const NativeBufferShadowValidationRange& range,
                                    const QuestBufferCleanHint* clean_hint = nullptr);
  // gta4_quest_xf bit 8: the serial of the last finished invalidation callback, stored (release) as its
  // last instruction. A gta4_quest_xf node checked clean after reading done == d is still clean while done
  // == d.
  std::atomic<uint64_t> buffer_watch_done_{0};
  // S4 X (quest/cpu/xf_cuts.inc): the gta4_quest_xf latch at the captured Present (after
  // T4ProducerPresent), the member touch of a cross-frame stream set (quest_xf::Touch / Predict over this
  // renderer's CaptureBuffer* parts) and the housekeeping hooks.
  struct QuestXfTouchDraw;
  void QuestXfProducerPresent();
  uint32_t QuestXfTouch(QuestXfTouchDraw& draw);
  void QuestXfPredict(QuestXfTouchDraw& draw, uint32_t member);
  void QuestXfCheckMembers(QuestXfTouchDraw& draw);
  void QuestXfOwnersToPins(std::vector<std::shared_ptr<const NativeBufferResource>>&& owners);
  void QuestXfFrameCanaries() const;  // ClearNativeFrameCommands (check windows): every command's stream resources
  // ReleaseUnusedBufferResources: entries with only X holds beside the map's reference (today: candidates).
  bool QuestXfTodayAlone(const std::shared_ptr<const NativeBufferResource>& entry) const;
  void QuestBufferWatchOnPresent();
  void QuestBufferWatchForgetHandle(uint32_t handle);  // command_capture_mutex_
  void QuestBufferWatchNoteHostWrite(uint32_t physical, uint64_t length);  // any thread
  // Producer-only memo of clean texture captures: same handle and identical
  // image fetch words with no texture-map change since give the same resource, so
  // Prepare, both texture_resource_mutex_ acquisitions and three hash lookups
  // are skipped. Producer-side mutations forget the handle; any other thread
  // that changes the maps bumps the epoch.
  struct TextureCaptureCacheSlot {
    uint32_t handle = 0;
    std::array<uint32_t, 6> fetch{};
    uint64_t epoch = 0;
    std::weak_ptr<const NativeTextureResource> resource;
    bool recent = false;
  };
  std::array<TextureCaptureCacheSlot, 4096> texture_capture_cache_{};  // command_capture_mutex_
  std::atomic<uint64_t> texture_resources_epoch_{1};
  TextureCaptureCacheSlot& TextureCaptureSlot(uint32_t handle) {
    return CaptureCacheWay(texture_capture_cache_, handle);
  }
  void ForgetTextureCapture(uint32_t handle) {
    // The lean texture capture epoch (gta4_quest_lean_stats O8), global (P0) and per
    // handle (key fix).
    if (quest_lean_count_forgets_.load(std::memory_order_relaxed)) {
      quest_lean_texture_forgets_.fetch_add(1, std::memory_order_relaxed);
      QuestLeanNoteTextureEvent(handle);
      // gta4_quest_t4 bit 64: ep_bp_t / ep_nolock.
      if (g_quest_t4_shared.load(std::memory_order_relaxed) & kQuestT4SharedT0) [[unlikely]]
        QuestT4NoteForget(handle, false);
    }
    ForgetCaptureCache(texture_capture_cache_, handle);
  }
  // gta4_quest_capture_pins: pins parallel to the capture caches (same index),
  // kept apart so the default path's slots are unchanged. Producer only
  // (command_capture_mutex_).
  std::array<CapturePinSlot, std::tuple_size_v<decltype(buffer_capture_cache_)>>
      buffer_capture_pins_{};
  std::array<CapturePinSlot, std::tuple_size_v<decltype(texture_capture_cache_)>>
      texture_capture_pins_{};
  std::shared_ptr<CapturePinFrame> capture_pins_;  // command_capture_mutex_
  uint64_t capture_pin_serial_ = 0;                // command_capture_mutex_
  bool capture_pins_enabled_ = false;  // Latched at each captured Present.
  size_t capture_pins_reserve_ = 0;    // Previous frame's pin count.
  // gta4_quest_raw_refs latched with capture_pins_enabled_, and the closed
  // raw/compare pin frames waiting for the next queued command
  // (command_capture_mutex_).
  uint8_t capture_pins_raw_mode_ = 0;
  std::shared_ptr<CapturePinFrame> quest_closed_pins_;
  // Compare mode: the last capture returned a would-be-raw reference
  // (AliasPinnedResource, consumed by QuestNoteCompareRaw).
  mutable bool quest_compare_aliased_ = false;
  DirtyDeltaScratch producer_dirty_scratch_;  // command_capture_mutex_
  // Vertex-shader textures: the frame each was last re-read and the generation
  // it produced. command_capture_mutex_
  struct VertexTextureRecheck {
    uint32_t frame = 0;
    uint64_t generation = 0;
  };
  std::unordered_map<uint32_t, VertexTextureRecheck> vertex_texture_rechecks_;
  // Pipelined recording: the worker assembles frame N+1 while the recorder
  // thread records and submits frame N from current_frame_. Commands that
  // touch recorder-owned state wait for the recorder to go idle, swap the
  // assembled frame into current_frame_, and run their original worker path.
  struct NativeReleaseEffect {
    ReleaseResourceCommand release{};
    uint64_t released_texture_generation = 0;
    bool frame_was_empty = false;
  };
  struct NativeRecorderJob {
    NativeCommandPool<NativeCommand>::Owner present_command;
    PresentCommand present{};
    uint32_t ring_serial = 0;  // worker constant ring frame of this job's commands
  };
  void FrameRecorderMain();
  void WaitForFrameRecorderIdle();
  void StopFrameRecorder();
  void SwapAssemblyFrame();
  void RunReleaseEffects(std::vector<NativeReleaseEffect>& effects);
  void ApplyReleaseResourceEffects(const NativeReleaseEffect& effect);
  void FinishPresent(NativeCommand& command, const PresentCommand& present);
  void SignalGuestFrameComplete(uint32_t device, uint32_t frame);
  void UpdateDynamicDrawDistance();
  NativeGpuCounters gpu_counters_;
  NativePipelineStats pipeline_stats_;
  bool pipeline_stats_attempted_ = false;
  uint32_t pipeline_stats_reports_ = 0;
  bool gpu_counters_attempted_ = false;
  double dynamic_draw_distance_factor_ = 1.0;
  double dynamic_draw_distance_published_ = 1.0;
  double dynamic_draw_distance_interval_ms_ = 33.3;
  uint64_t dynamic_draw_distance_last_tick_ = 0;
  // One-second windows of presented frames; the controller steps once per window.
  uint32_t dynamic_draw_distance_window_frames_ = 0;
  double dynamic_draw_distance_window_ms_ = 0.0;
  std::array<double, 3> dynamic_draw_distance_window_fps_{30.0, 30.0, 30.0};
  uint32_t dynamic_draw_distance_windows_since_drop_ = 1000;
  // B1 30 FPS guard: a ladder of content reductions above the draw distance.
  void UpdateFpsGuard(double interval_ms, uint64_t now, uint64_t frequency);
  void ApplyFpsGuardLevel(uint32_t level);
  uint32_t fps_guard_level_ = 0;
  uint32_t fps_guard_applied_level_ = UINT32_MAX;
  uint64_t fps_guard_changed_tick_ = 0;
  uint64_t fps_guard_slow_since_tick_ = 0;
  uint64_t fps_guard_fast_since_tick_ = 0;
  NativeOwnedCommands<NativeCommand> assembly_frame_;
  // Worker-side protection visible to the recorder's eviction passes. Guarded
  // by worker_protection_mutex_ together with the worker batch and cursor.
  std::unordered_set<uint64_t> assembly_texture_protection_;
  // Bumped whenever assembly_texture_protection_ is replaced, so a resource
  // stamped with the current epoch is known to be in the set already.
  uint32_t assembly_protection_epoch_ = 1;
  std::vector<NativeReleaseEffect> assembly_release_effects_;
  std::vector<NativeReleaseEffect> recording_release_effects_;
  mutable std::mutex worker_protection_mutex_;
  std::thread frame_recorder_;
  std::mutex frame_recorder_mutex_;
  std::condition_variable frame_recorder_condition_;
  std::optional<NativeRecorderJob> frame_recorder_job_;
  bool frame_recorder_busy_ = false;
  bool frame_recorder_stop_ = false;
  bool pipelined_recording_ = false;
  bool assembly_modern_frame_pending_ = false;
  uint64_t pipelined_sync_waits_ = 0;
  uint64_t pipeline_sync_wait_ticks_ = 0;
  uint64_t pipeline_present_wait_ticks_ = 0;
  uint32_t pipeline_report_frames_ = 0;
  std::array<uint32_t, 64> pipeline_sync_type_counts_{};
  std::unordered_map<uint32_t, EnvironmentalDataV2> recording_environmental_data_by_device_;
  NativeCommandRetirer<NativeCommand> command_retirer_{native_command_pool_};
  NativeDeferredReleaser<ConstantStateVersion> constant_releaser_;
  bool ResetImmutableBindings(NativeFrameConstantArena& arena);
  // Moves staged draws into render_queue_. Requires command_capture_mutex_ and
  // render_mutex_.
  void PublishStagedDrawCommandsLocked();
  NativeFrameResources recording_resources_;
  std::unordered_set<uint64_t> frame_texture_protection_;
  const NativeCommand* active_worker_command_ = nullptr;
  NativeLightingLineageLedger semantic_light_setup_lineage_;
  std::unordered_map<uint32_t, EnvironmentalDataV2> environmental_data_by_device_;
  // The newest environmental data of any device. Presents look the data up by
  // their own device, which never matches on this port, so the frame's copy
  // stays empty; the sun-shadow policy reads this one instead.
  std::mutex quest_environment_mutex_;
  std::shared_ptr<const EnvironmentalDataV2> quest_environment_latest_;
  // PresentCommand::quest_source_skip of the frame being recorded (recorder
  // thread only; set just before RecordNativeFrame).
  uint32_t quest_frame_source_skip_ = 0;
  // CPU ceiling arm 1 (quest/m28/m28_ceiling.inc): the frame being recorded ends at a title Present (device != 0),
  // not at the flush present of a texture lock (recorder thread only; set with the above).
  bool quest_frame_title_present_ = true;
  std::unordered_map<uint32_t, uint64_t> environmental_data_hash_by_device_;
  std::unordered_map<uint32_t, NativeDeviceConstantState> device_constant_states_;
  std::vector<uint8_t> shader_cache_data_;
  std::vector<std::unique_ptr<NativeShader>> shader_resources_;
  std::unordered_map<uint64_t, NativeShader*> pixel_shaders_by_hash_;
  std::unordered_map<uint64_t, NativeShader*> vertex_shaders_by_hash_;
  std::unordered_map<uint32_t, NativeShader*> shader_handles_;
  std::unordered_map<uint32_t, ProducerShaderMetadata> producer_shader_metadata_;
  // gta4_quest_shader_mask_cache: bumped on every change of
  // producer_shader_metadata_ (register, release, clear). command_capture_mutex_
  uint64_t producer_shader_metadata_generation_ = 1;
  std::unordered_map<uint32_t, ProducerDeviceShaderState> producer_device_shader_states_;
  std::unordered_map<uint32_t, std::shared_ptr<NativeVertexDeclaration>> vertex_declarations_;
  std::mutex buffer_resource_mutex_;
  std::unordered_map<uint32_t, std::shared_ptr<const NativeBufferResource>> buffer_resources_;
  std::unordered_set<uint32_t> dirty_buffer_handles_;
  uint64_t next_buffer_generation_ = 1;
  std::mutex texture_resource_mutex_;
  std::unordered_map<uint32_t, std::shared_ptr<const NativeTextureResource>> texture_resources_;
  std::unordered_set<uint32_t> dirty_texture_handles_;
  std::unordered_map<uint32_t, uint32_t> vector_font_ids_;
  NativeVirtualResourceRegistry virtual_resource_registry_;
  uint64_t next_texture_generation_ = 1;
  std::mutex command_capture_mutex_;
  // State commands absorbed since the last queued command (command_capture_mutex_).
  std::vector<uint8_t> producer_pending_state_;
  std::mutex device_snapshot_mutex_;
  std::unordered_map<uint32_t, std::shared_ptr<const std::vector<uint8_t>>> last_device_snapshots_;
  std::unordered_set<uint32_t> initialized_constant_capture_devices_;
  // Last device known to be in the set above, so the per-draw check and
  // insert skip device_snapshot_mutex_. Zero after any erase or clear.
  std::atomic<uint32_t> producer_initialized_constant_device_{0};
  uint64_t next_vertex_declaration_generation_ = 1;
  bool shader_cache_load_attempted_ = false;
  bool shader_cache_initialized_ = false;
  ShaderOverrideMode shader_override_mode_ = ShaderOverrideMode::kPair;
  ModernShaderFramePolicy modern_shader_frame_;
  uint32_t producer_postfx_half_scene_ = 0;
  PostFxScheduler postfx_scheduler_;
  std::shared_ptr<const NativeTextureResource> postfx_filtered_scene_;
  ModernShaderDiagnostics modern_diagnostics_;
  uint32_t shader_registration_count_ = 0;

  VkCommandPool command_pool_ = VK_NULL_HANDLE;
  VkCommandBuffer command_buffer_ = VK_NULL_HANDLE;
  VkCommandPool secondary_command_pool_ = VK_NULL_HANDLE;
  VkCommandBuffer secondary_command_buffer_ = VK_NULL_HANDLE;
  VkRenderPass clear_render_pass_ = VK_NULL_HANDLE;
  VkFramebuffer clear_framebuffer_ = VK_NULL_HANDLE;
  uint64_t clear_framebuffer_image_version_ = 0;
  std::shared_ptr<ui::vulkan::VulkanSubmissionTracker> submission_tracker_;
  uint64_t command_buffer_submission_ = 0;
  uint64_t secondary_command_buffer_submission_ = 0;
  uint64_t completed_command_buffer_submission_ = 0;
  bool native_renderer_recovery_failed_ = false;
  uint32_t active_frame_slot_ = 0;
  // Occlusion of the scene water draws, per frame slot (A13 reflection on demand).
  static constexpr uint32_t kWaterQueriesPerSlot = 64;
  VkQueryPool water_query_pool_ = VK_NULL_HANDLE;
  std::array<uint32_t, 2> water_query_counts_{};
  uint32_t water_hidden_frames_ = 0;
  // Last frame each texture generation was an input (A3 lazy resolves), and the
  // guest textures the title ever read back on the CPU (never skipped).
  std::unordered_map<uint64_t, uint32_t> texture_input_frames_;
  std::mutex cpu_read_textures_mutex_;
  std::unordered_set<uint32_t> cpu_read_textures_;
  NativeFrameContextRing frame_context_ring_;
  std::array<std::optional<NativeFrameContextRing::FrameToken>, NativeFrameContextRing::kSlotCount>
      frame_context_tokens_{};
  std::array<uint64_t, NativeFrameContextRing::kSlotCount> frame_context_serials_{};
  NativeUploadBuffer fusion_tone_lut_;
  std::vector<NativeUploadBuffer> fusion_cloud_buffers_;
  uint32_t fusion_cloud_buffer_index_ = UINT32_MAX;
  PostFxExtent fusion_cloud_extent_{};
  bool fusion_cloud_ready_ = false;
  NativeUploadBuffer upload_buffer_;
  NativeUploadBuffer secondary_upload_buffer_;
  std::vector<NativeUploadBuffer> overflow_upload_buffers_;
  std::vector<NativeUploadBuffer> secondary_overflow_upload_buffers_;
  std::unique_ptr<NativeBufferArena> persistent_buffer_arena_;
  std::shared_ptr<NativeOwnerRetirementQueue<NativePersistentBufferEntry>>
      persistent_buffer_retirements_;
  std::unordered_map<uint64_t, NativePersistentBufferBlock> persistent_buffer_blocks_;
  uint64_t persistent_arena_reclamation_epoch_ = 0;
  NativePersistentBufferMap<NativePersistentBufferKey, NativePersistentBufferEntry,
                            NativePersistentBufferKeyHash>
      persistent_buffers_;
  // Bumped when persistent_buffers_ is cleared; owners' memos of older epochs
  // are ignored (NativeBufferResource::persistent_memo_entry).
  uint64_t persistent_buffer_epoch_ = 1;
  std::array<NativeFrameConstantArena, NativeFrameContextRing::kSlotCount> frame_constant_arenas_{};
  uint64_t persistent_buffer_hits_ = 0;
  uint64_t persistent_buffer_misses_ = 0;
  uint64_t persistent_buffer_upload_bytes_ = 0;
  uint32_t upload_underutilized_frame_count_ = 0;
  uint32_t secondary_upload_underutilized_frame_count_ = 0;
  NativeContentProbeBuffer content_probe_buffer_;
  NativeContentProbeBuffer secondary_content_probe_buffer_;
  NativeContentProbeBuffer tv_content_probe_buffer_, secondary_tv_content_probe_buffer_;
  std::shared_ptr<TvTraceContext> tv_frame_trace_;
  // Worker-only diagnostic provenance; never participates in image ownership.
  std::shared_ptr<TvTraceContext> tv_lifecycle_trace_;
  std::set<uint32_t> tv_lifecycle_plane_handles_;
  uint64_t tv_lifecycle_id_ = 0, tv_lifecycle_command_sequence_ = 0;
  uint32_t tv_lifecycle_batch_frame_ = 0;
  bool IsTvLifecycleImage(const NativeTextureImage& image) const;
  void TraceTvImageLifecycle(std::string_view point, const NativeTextureImage& image,
                            std::string_view reason, std::string_view details = {});
  std::set<std::pair<uint64_t,uint64_t>> tv_exported_cpu_generations_;
  uint32_t TvCommandRole(const NativeCommand& command) const;
  void TraceTvNativeCommand(const NativeCommand& command);
  void RecordTvImage(VkCommandBuffer cb,const NativeCommand& command,uint32_t checkpoint,
      uint32_t attachment,NativeSurfaceImage* surface,NativeTextureImage* texture,std::string_view role);
  void RecordTvTarget(VkCommandBuffer cb,const NativeCommand& command,
      const NativeRenderingTarget& target,uint32_t checkpoint);
  void RecordTvInputs(VkCommandBuffer cb,const NativeCommand& command);
  void RecordTvResolve(VkCommandBuffer cb,const NativeCommand& command,uint32_t checkpoint);
  static void PublishTvProbe(const NativeContentProbeStage& stage,const uint8_t* bytes,bool visible);
  void AnalyzePendingTvProbe(uint32_t slot,uint64_t submission);
  struct NativeBulbFullProbe {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* mapping = nullptr;
    VkDeviceSize allocation_size = 0;
    uint32_t memory_type = UINT32_MAX;
    uint32_t frame = 0, command_index = 0, fixture = 0, width = 0, height = 0;
    uint32_t format = 0, aspect = 0, block_extent = 1, bytes_per_block = 0, layout = 0, handle = 0;
    uint64_t run = 0, source_sequence = 0, sequence = 0, submission = 0, bytes = 0;
    uint64_t image = 0, view = 0, lifetime = 0, generation = 0, pixel_shader = 0, vertex_shader = 0;
    std::array<uint32_t, 4> components{};
    std::string role;
  };
  struct FireFullProbe {
    NativeBulbFullProbe data;
    VkImage scratch = VK_NULL_HANDLE;
    VkDeviceMemory scratch_memory = VK_NULL_HANDLE;
    uint64_t occurrence = 0, event = 0;
    uint32_t mip = 0, samples = 1;
    uint32_t crop_x = 0, crop_y = 0, original_width = 0, original_height = 0;
  };
  struct FireQueryRow {
    uint32_t frame = 0, command = 0;
    uint64_t sequence = 0, occurrence = 0, event = 0;
  };
  struct FireQueryBatch {
    VkQueryPool pool = VK_NULL_HANDLE;
    uint64_t submission = 0;
    bool ready = false;
    std::vector<FireQueryRow> rows;
  };
  std::array<std::vector<FireFullProbe>, 2> fire_probes_;
  std::array<FireQueryBatch, 2> fire_queries_;
  bool fire_frame_ = false, fire_images_ = false, fire_event_active_ = false;
  uint32_t fire_last_logged_frame_ = 0;
  size_t fire_first_draw_index_ = SIZE_MAX, fire_last_ui_index_ = SIZE_MAX;
  uint64_t fire_frame_bytes_ = 0, fire_cpu_bytes_ = 0, fire_capture_request_ = 0;
  std::unordered_map<std::string, uint32_t> fire_checkpoints_;
  std::unordered_set<uint64_t> fire_input_images_, fire_cpu_resources_;
  std::chrono::steady_clock::time_point fire_last_seen_, fire_last_images_;
  void BeginFireFrame(VkCommandBuffer cb, uint32_t frame);
  void TraceFireCommand(std::string_view point, const NativeCommand& command, std::string_view result);
  bool SelectFireCheckpoint(const NativeCommand& command, const NativeRenderingTarget& target);
  void FireImage(VkCommandBuffer cb, std::string_view role, const NativeCommand* command = nullptr,
      NativeSurfaceImage* surface = nullptr, NativeTextureImage* texture = nullptr,
      VkImage direct = VK_NULL_HANDLE, VkFormat format = VK_FORMAT_UNDEFINED,
      VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED, uint32_t width = 0, uint32_t height = 0,
      VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT, uint32_t mip = 0);
  void FireTarget(VkCommandBuffer cb, const NativeCommand& command, const NativeRenderingTarget& target, bool after);
  void FireInputs(VkCommandBuffer cb, const NativeCommand& command);
  uint32_t BeginFireQuery(VkCommandBuffer cb, const NativeCommand& command, uint32_t existing);
  void EndFireQuery(VkCommandBuffer cb, uint32_t index);
  void PublishFireProbes(uint32_t slot, uint64_t submission);
  void DestroyFireProbes();

  // Indexed by physical frame slot; never swapped with the hot-member aliases.
  std::array<std::vector<NativeBulbFullProbe>, 2> bulb_full_probes_;
  uint32_t bulb_full_frame_ = 0;
  uint64_t bulb_full_bytes_ = 0;
  bool NeedsBulbInterference(const NativeCommand& command, const NativeRenderingTarget& target) const;
  void RecordBulbFullImage(VkCommandBuffer cb, std::string_view role, const NativeCommand* command = nullptr,
      NativeSurfaceImage* surface = nullptr, NativeTextureImage* texture = nullptr,
      VkImage direct = VK_NULL_HANDLE, VkFormat format = VK_FORMAT_UNDEFINED,
      VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED, uint32_t width = 0, uint32_t height = 0,
      VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT);
  void RecordBulbInterferenceBefore(VkCommandBuffer cb, const NativeCommand& command, const NativeRenderingTarget& target);
  void PublishBulbFullProbe(uint32_t slot, uint64_t submission);
  void DestroyBulbFullProbes();
  struct BulbRoute {
    std::shared_ptr<const BulbSourceSnapshot> source;
    uint64_t sequence = 0;
    uint32_t command_index = 0, writers = 0;
    bool recorded = false, budget_reported = false;
    BulbScreenRegion region;
    std::set<std::pair<uint64_t, uint64_t>> images;
    std::set<uint64_t> generations;
  };
  std::vector<BulbRoute> bulb_routes_;
  std::optional<BulbRoute> bulb_prospective_route_;
  bool bulb_trace_frame_ = false;
  std::atomic<bool> bulb_source_capture_done_{false};
  uint32_t bulb_capture_count_ = 0, bulb_last_frame_ = 0;
  uint64_t bulb_run_ = 0;
  uint32_t bulb_selected_fixture_ = UINT32_MAX;
  std::array<uint32_t,kBulbFixtures.size()> bulb_fixture_visits_{};
  const NativeCommand* bulb_current_command_ = nullptr;
  NativeContentProbeBuffer bulb_content_probe_buffer_, secondary_bulb_content_probe_buffer_;
  void CaptureBulbSource(NativeCommand& command, std::span<const uint8_t> device_state);
  void BeginBulbFrame(uint32_t frame);
  void TraceBulbCommand(std::string_view point, const NativeCommand& command, std::string_view reason);
  bool PrepareBulbDraw(const NativeCommand& command, const NativeRenderingTarget& target);
  bool BulbRouteTouches(const BulbRoute& route, const NativeCommand& command, const NativeRenderingTarget& target) const;
  bool NeedsBulbCheckpoint(const NativeCommand& command, const NativeRenderingTarget& target) const;
  void RecordBulbImage(VkCommandBuffer cb, BulbRoute& route, std::string_view role,
      NativeSurfaceImage* surface = nullptr, NativeTextureImage* texture = nullptr,
      VkImage direct_image = VK_NULL_HANDLE, VkFormat direct_format = VK_FORMAT_UNDEFINED,
      VkImageLayout direct_layout = VK_IMAGE_LAYOUT_UNDEFINED, uint32_t direct_width = 0, uint32_t direct_height = 0,
      VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT, bool full_texture = false);
  void RecordBulbPostFx(VkCommandBuffer cb, const NativeCommand& command, NativeTextureImage* image, std::string_view role, bool recorded);
  void RecordBulbBefore(VkCommandBuffer cb, const NativeCommand& command, const NativeRenderingTarget& target);
  void RecordBulbAfter(VkCommandBuffer cb, const NativeCommand& command, const NativeRenderingTarget& target, bool recorded);
  void TraceBulbResolve(VkCommandBuffer cb, const NativeCommand& command, NativeSurfaceImage* source,
      NativeTextureImage* destination, std::string_view result, std::string_view reason);
  void RecordBulbPresentation(VkCommandBuffer cb, NativeSurfaceImage* final_surface, NativeTextureImage* composite_input,
      const std::shared_ptr<const NativeTextureResource>& present_source, VkImage image, VkImageLayout layout,
      uint32_t width, uint32_t height);
  static void PublishBulbProbe(const NativeContentProbeStage& stage, const uint8_t* bytes, bool visible);
  void AnalyzePendingBulbProbe(uint32_t slot, uint64_t submission);
  NativeContentProbeBuffer phone_content_probe_buffer_;
  NativeContentProbeBuffer secondary_phone_content_probe_buffer_;
  std::shared_ptr<PhoneTraceContext> phone_frame_trace_;
  uint64_t phone_record_event_ = 0;
  void TracePhoneNativeCommand(std::string_view point, const NativeCommand& command);
  void RecordPhoneProbe(VkCommandBuffer command_buffer, const NativeCommand& command,
                        const NativeRenderingTarget& target, uint32_t frame,
                        uint32_t command_index, uint32_t point);
  static void PublishPhoneProbe(const NativeContentProbeStage& stage,
                                const uint8_t* bytes, bool visible);
  void AnalyzePendingPhoneProbe(uint32_t slot, uint64_t submission);
  void RecordPhoneLineageImage(VkCommandBuffer command_buffer, const NativeCommand& command,
      uint32_t frame, uint32_t command_index, uint32_t point, uint32_t attachment,
      NativeSurfaceImage* surface, NativeTextureImage* texture, std::string_view role);
  void RecordPhoneLineageInputs(VkCommandBuffer command_buffer, const NativeCommand& command,
      uint32_t frame, uint32_t command_index);
  void RecordPhoneHandoffProbe(VkCommandBuffer command_buffer, const NativeCommand& command,
      uint32_t frame, uint32_t command_index, uint32_t point);
  bool phone_lineage_draw_active_ = false;
  NativeLightStencilHistogramBuffer light_stencil_histogram_buffer_;
  NativeLightStencilHistogramBuffer secondary_light_stencil_histogram_buffer_;
  uint32_t light_stencil_histogram_capture_frame_ = 0;
  bool light_stencil_histogram_capture_complete_ = false;
  uint32_t light_stencil_histogram_readback_frame_ = 0;
  NativeLightColorDeltaBuffer light_color_delta_buffer_;
  NativeLightColorDeltaBuffer secondary_light_color_delta_buffer_;
  uint32_t light_color_delta_capture_frame_ = 0;
  bool light_color_delta_capture_complete_ = false;
  uint32_t light_color_delta_readback_frame_ = 0;
  NativeRoomLightProbeQueue room_light_probe_queue_;
  std::set<NativeRoomLightProbeKey> room_light_probe_unmapped_;
  std::optional<NativeRoomLightProbeKey> room_light_probe_selection_;
  std::shared_ptr<NativeRoomLightProbeReceipt> room_light_probe_receipt_;
  std::vector<std::shared_ptr<NativeRoomLightProbeReceipt>> room_light_probe_receipts_;
  std::set<NativeRoomLightProbeKey> room_light_probe_previous_visible_;
  std::map<size_t, NativeRoomLightProbeKey> room_light_probe_visible_commands_;
  bool room_light_probe_stop_requested_ = false;
  bool room_light_probe_drained_ = false;
  uint32_t room_light_probe_frame_ = 0;
  size_t room_light_probe_command_index_ = SIZE_MAX;
  size_t room_light_probe_setup_index_ = SIZE_MAX;
  bool room_light_probe_stencil_expected_ = false;
  uint32_t light_depth_matrix_capture_frame_ = 0;
  uint8_t light_depth_matrix_capture_mask_ = 0;
  bool light_depth_matrix_capture_complete_ = false;
  NativeTranslucentQueryState translucent_query_state_;
  NativeTranslucentQueryState secondary_translucent_query_state_;
  NativeGpuProfileState native_gpu_profile_state_;
  profile::CpuRecorder native_cpu_recorder_;
  profile::TransportSummary native_profile_transport_;
  uint64_t native_profile_clock_probe_ticks_ = UINT64_MAX;
  struct NativeMemoryProfileState {
    bool active = false;
    bool autostart_consumed = false;
    uint32_t marker = 0;
    uint32_t observed_marker_request = 0;
    uint64_t start_host_tick = 0;
    uint64_t last_sample_host_tick = 0;
    uint64_t last_vm_scan_request_host_tick = 0;
    uint64_t next_retained_capture_index = 0;
    memory::SnapshotSeries samples;
    memory::LifecycleEventSeries events;
    std::vector<memory::RetainedResource> retained;
    uint64_t dropped_retained = 0;
    std::mutex event_mutex;
    std::mutex vm_scan_mutex;
    memory::Snapshot latest_vm_scan;
    std::atomic<bool> vm_scan_running{false};
    std::thread vm_scan_thread;
    std::thread export_thread;
  } native_memory_profile_state_;
  PostFxResourcePool postfx_resource_pool_;
  temporal::CommandCapture temporal_command_capture_;
  std::mutex temporal_provider_mutex_;
  temporal::FsrUpscalerVulkan fsr_upscaler_;
  temporal::DlssUpscaler dlss_upscaler_;
  temporal::GeometryHistory temporal_geometry_history_;
  temporal::ShaderArchive temporal_shader_archive_;
  std::map<std::tuple<uint64_t, uint32_t, bool, bool>, VkShaderModule> temporal_shader_modules_;
  temporal::VulkanScene temporal_scene_;
  std::unique_ptr<NativeTextureImage> temporal_output_binding_;
  temporal::VulkanFrameGeneration temporal_frame_generator_;
  temporal::FrameGenerationOutput temporal_generated_frame_;
  std::array<std::vector<std::shared_ptr<void>>, 2> temporal_frame_leases_;
  NativeSurfaceImage* temporal_composite_source_ = nullptr;
  NativeTextureImage temporal_display_texture_;
  bool temporal_display_ready_ = false, temporal_ui_exact_ = true;
  VkImageMemoryBarrier temporal_presenter_acquire_{};
  VkPipelineStageFlags temporal_presenter_acquire_stages_ = 0;
  bool temporal_presenter_acquired_ = false, temporal_provider_recreate_ = false;
  VkFence temporal_partial_fence_ = VK_NULL_HANDLE;
  bool temporal_partial_pending_ = false;
  uint64_t temporal_display_present_generation_ = 0;
  TemporalCommand temporal_metadata_{};
  TemporalUpscalerProvider temporal_provider_ = TemporalUpscalerProvider::kFsr3;
  temporal::Quality temporal_quality_ = temporal::Quality::kQuality;
  temporal::Configuration temporal_configuration_{};
  temporal::FrameInput temporal_encoded_frame_{};
  NativeSurfaceImage* temporal_depth_source_ = nullptr;
  uint64_t temporal_composite_scope_ = 0, temporal_last_sequence_ = 0,
           temporal_last_time_ns_ = 0, temporal_last_epoch_ = 0;
  std::array<float, 16> temporal_previous_projection_{}, temporal_previous_inverse_{};
  std::array<float, 2> temporal_half_pixel_{};
  bool temporal_assets_checked_ = false, temporal_assets_ready_ = false,
       temporal_frame_prepared_ = false, temporal_active_ = false, temporal_resolved_ = false,
       temporal_encoded_ = false, temporal_motion_complete_ = false,
       temporal_camera_adopted_ = false, temporal_history_valid_ = false;
  bool temporal_capabilities_checked_ = false;
  uint32_t temporal_capabilities_ = 0;
  struct TemporalQuerySelection {
    TemporalUpscalerProvider provider;
    temporal::Quality quality;
    temporal::Extent render, output;
  };
  std::map<uint64_t, TemporalQuerySelection> temporal_query_selections_;
  uint64_t temporal_world_draws_ = 0, temporal_history_draws_ = 0;
  bool EnsureTemporalAssets();
  uint32_t QueryTemporalCapabilities();
  bool PrepareTemporalFrame();
  void ObserveTemporalCommand(VkCommandBuffer, const TemporalCommand&);
  void ClassifyTemporalDraw(const NativeCommand&, NativeRenderingTarget&);
  bool ResolveTemporalScene(VkCommandBuffer, const NativeCommand&, const NativeRenderingTarget&,
                            NativeFrameResources&);
  bool BindTemporalDraw(VkCommandBuffer, const NativeCommand&, const NativeRenderingTarget&,
                       VkPipelineLayout, const NativeUploadAllocation&,
                       const NativeUploadAllocation&, const NativeUploadAllocation&);
  VkShaderModule GetTemporalShaderModule(const NativeShader*, bool overridden, bool late);
  // PVAR: the light early-out family module of a key (GetOrCreatePipeline + recipe replay).
  VkShaderModule NdLightVariantModule(const NativeShader* pixel_shader, const NativePipelineKey& key,
                                      uint32_t pixel_module_variant);
  void SubmitTemporalFrame();
  void DiscardTemporalFrame();
  void DestroyTemporalResources();
  bool ReplayTemporalDisplayDraw(VkCommandBuffer, const NativeCommand&,
                                const NativeRenderingTarget&, NativeFrameResources&);
  bool ReplayTemporalDraw(VkCommandBuffer, const NativeCommand&,
                          const NativeRenderingTarget&, NativeFrameResources&,
                          temporal::Image&, bool clear);
  bool EncodeTemporalGeneration(VkCommandBuffer);
  void AcquireNativePresenterImage(VkCommandBuffer);
  bool CompleteTemporalCoverage(VkCommandBuffer, bool& valid);
  SmaaPipeline smaa_pipeline_;
  SplitPostFxPass split_postfx_pass_;
  SunShaftsPass sun_shafts_pass_;
  NativeImageResource null_texture_2d_;
  NativeImageResource null_texture_2d_array_;
  NativeImageResource null_texture_3d_;
  NativeImageResource null_texture_cube_;
  VkSampler null_sampler_ = VK_NULL_HANDLE;
  std::array<VkDescriptorSetLayout, 2> descriptor_set_layouts_{};
  std::array<VkDescriptorSetLayout, 1> cached_descriptor_set_layouts_{};
  VkDescriptorPool descriptor_pool_ = VK_NULL_HANDLE;
  std::array<std::array<VkDescriptorSet, 2>, 2> descriptor_sets_{};
  NativeDescriptorBackend native_descriptor_backend_ = NativeDescriptorBackend::kCached;
  std::unique_ptr<NativeStableDescriptorSlotTable> native_stable_image_descriptor_table_;
  std::unique_ptr<NativeStableDescriptorSlotTable> native_stable_sampler_descriptor_table_;
  std::vector<NativeDescriptorPage> native_descriptor_pages_;
  bool native_descriptor_paging_ = false;
  std::array<NativeDescriptorWorkingSet<kTextureStageCount>, NativeFrameContextRing::kSlotCount>
      native_descriptor_working_sets_;
  bool BeginIndexedWorkingSet();
  template <typename DescriptorKey>
  bool AssignIndexedWorkingSet(NativeCommand& command, const DescriptorKey& key);
  bool PublishIndexedWorkingSet();
  std::unique_ptr<NativeCachedDescriptorState> native_cached_descriptor_state_;
  std::map<uint64_t, std::vector<NativeDescriptorRetirement>> native_descriptor_retirement_journal_;
  bool native_descriptor_layouts_update_after_bind_ = false;
  uint32_t native_descriptor_maximum_page_count_ = 0;
  NativeDrawStateCache<2> native_draw_state_cache_;
  NativeDescriptorSlotHandle native_null_image_descriptor_{};
  NativeDescriptorSlotHandle native_null_sampler_descriptor_{};
  uint32_t active_descriptor_copy_ = 0;
  NativeResolveDescriptorCache<VkDescriptorSet> resolve_descriptor_cache_;
  uint64_t resolve_recording_epoch_ = 0;
  uint64_t resolve_reuse_candidates_ = 0, resolve_reuse_hits_ = 0;
  uint64_t resolve_reuse_pixels_ = 0, resolve_shared_hdr_mirrors_ = 0;
  VkDescriptorPool frame_descriptor_pool_ = VK_NULL_HANDLE;
  VkDescriptorPool secondary_frame_descriptor_pool_ = VK_NULL_HANDLE;
  uint32_t frame_descriptor_draw_capacity_ = 0;
  uint32_t frame_descriptor_resolve_capacity_ = 0;
  uint32_t frame_descriptor_combined_set_capacity_ = 0;
  uint32_t secondary_frame_descriptor_draw_capacity_ = 0;
  uint32_t frame_descriptor_overflow_idle_frames_ = 0;
  uint32_t secondary_frame_descriptor_overflow_idle_frames_ = 0;
  uint32_t secondary_frame_descriptor_resolve_capacity_ = 0;
  uint32_t secondary_frame_descriptor_combined_set_capacity_ = 0;
  uint32_t frame_descriptor_draws_requested_ = 0;
  uint32_t frame_descriptor_unique_draws_ = 0;
  uint32_t frame_descriptor_sets_allocated_ = 0;
  uint32_t frame_descriptor_entries_written_ = 0;
  uint64_t frame_descriptor_pool_reset_count_ = 0;
  uint64_t frame_descriptor_pool_create_count_ = 0;
  uint64_t next_cached_descriptor_epoch_ = 1;
  uint64_t next_native_image_lifetime_ = 0;
  struct ReusableNativeImage {
    NativeImageResource resource{};
    VkComponentMapping view_components{};
    VkImageSubresourceRange view_range{};
    VkImageViewType view_type = VK_IMAGE_VIEW_TYPE_2D;
    std::vector<VkImageView> mip_views;
    VkImageView packed_stencil_view = VK_NULL_HANDLE;
    VkDeviceSize bytes=0;
    uint32_t memory_type=UINT32_MAX, memory_heap=UINT32_MAX;
  };
  NativeImageReusePool<ReusableNativeImage> texture_allocation_pool_{33554432, 64};
  std::unique_ptr<NativeResourceReclaimer<ReusableNativeImage>> texture_reclaimer_;
  bool image_allocation_pool_enabled_=true;
  uint64_t texture_allocation_reuses_=0;
  void TrimTextureAllocationPool(bool all);
  // TEXB (gta4_quest_texb_format_cache): image-format answers per tuple and the memory type -> heap table of the
  // physical device (both invariant for it); the texture worker owns them like the pool.
  NativeImageFormatQueryCache<VkImageFormatProperties> texb_format_cache_;
  VkPhysicalDevice texb_heap_device_ = VK_NULL_HANDLE;
  std::array<uint32_t, VK_MAX_MEMORY_TYPES> texb_type_heap_{};
  uint32_t texb_type_count_ = 0;
  uint64_t texb_pool_pressure_releases_ = 0;
  uint64_t command_pool_reset_count_ = 0;
  VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
  // Guest constant banks as dynamic uniform buffers (descriptor set 6).
  VkDescriptorSetLayout ubo_constants_set_layout_ = VK_NULL_HANDLE;
  VkDescriptorPool ubo_constants_pool_ = VK_NULL_HANDLE;
  std::array<VkDescriptorSet, 2> ubo_constants_sets_{};
  std::array<VkBuffer, 2> ubo_constants_set_buffers_{};
  // Render-worker constant ring: the worker byte-swaps each draw's guest
  // constants into a per-frame segment while it assembles the frame, so the
  // recorder (the frame's slowest stage) only binds their addresses. Six
  // segments: a segment is rewritten six frames later, when the recorder has
  // waited for the GPU to finish frames well past it (two frame slots).
  NativeUploadBuffer worker_constant_ring_{};
  // Per frame slot: the worker ring's banks (bindings 0/1) with that slot's
  // arena for the shared constants (binding 2).
  std::array<VkDescriptorSet, 2> worker_ring_ubo_sets_{};
  std::array<VkBuffer, 2> worker_ring_set_shared_buffers_{};
  std::mutex worker_ring_mutex_;  // worker writes vs. ring teardown
  std::atomic<bool> worker_ring_valid_{false};
  struct WorkerRingKey {
    uint64_t hash = 0;
    uint32_t bytes = 0;
    uint32_t kind = 0;
    bool operator==(const WorkerRingKey&) const = default;
  };
  struct WorkerRingKeyHash {
    size_t operator()(const WorkerRingKey& key) const noexcept {
      return size_t((key.hash ^ (uint64_t(key.bytes) << 40) ^ key.kind) * 0x9E3779B97F4A7C15ull);
    }
  };
  struct WorkerRingLast {
    const void* version = nullptr;
    uint64_t hash = 0;
    uint32_t bytes = 0;
    uint32_t offset = 0;
  };
  // Worker-thread state.
  uint32_t worker_ring_serial_ = 1;
  uint32_t worker_ring_segment_ = 0;
  VkDeviceSize worker_ring_cursor_ = 0;
  FrameGenerationMap<WorkerRingKey, uint32_t, WorkerRingKeyHash> worker_ring_dedupe_;
  std::array<WorkerRingLast, 2> worker_ring_last_{};
  // Recorder-thread: the ring frame of the frame being recorded.
  uint32_t recording_ring_serial_ = 0;
  // Whether a frame holds kTemporalUpdate commands (the worker marks the
  // frame it assembles), and whether PrepareTemporalFrame set any command's
  // temporal fields: without either it need not walk the frame's commands.
  bool assembly_has_temporal_updates_ = false;
  bool frame_has_temporal_updates_ = true;
  bool temporal_fields_set_ = true;
  void InitializeWorkerConstantRing();
  void DestroyWorkerConstantRing();
  void AdvanceWorkerConstantRing();
  void WriteWorkerRingConstants(NativeCommand& command, const NativeShader* vertex_shader,
                                const NativeShader* pixel_shader);
  VkPipelineLayout ubo_bound_layout_ = VK_NULL_HANDLE;
  VkDescriptorSet ubo_bound_set_ = VK_NULL_HANDLE;
  VkCommandBuffer ubo_bound_command_buffer_ = VK_NULL_HANDLE;
  std::array<uint32_t, 3> ubo_bound_offsets_{};
  uint32_t ubo_rewritten_shaders_ = 0;
  uint64_t ubo_rewritten_loads_ = 0;
  bool BindUboConstantBanks(VkCommandBuffer command_buffer, VkPipelineLayout layout,
                            const NativeUploadAllocation& vertex,
                            const NativeUploadAllocation& pixel,
                            const NativeUploadAllocation& shared);
  VkPipelineCache native_pipeline_cache_ = VK_NULL_HANDLE;
  std::filesystem::path native_pipeline_cache_root_;
  std::filesystem::path native_pipeline_cache_path_;
  uint32_t native_pipeline_cache_title_id_ = 0;
  std::atomic<uint64_t> native_pipeline_cache_generation_{0};
  uint64_t native_pipeline_cache_saved_generation_ = 0;
  std::unique_ptr<NativePipelineCompilerState> native_pipeline_compiler_;
  uint64_t native_pipeline_unreported_compile_ticks_ = 0;
  uint64_t native_pipeline_unreported_wait_ticks_ = 0;
  uint64_t native_pipeline_unreported_creates_ = 0;
  uint32_t diagnostic_submitted_frame_ = 0;
  // SDC SR1 step 1 (quest/sdc/sdc_item_capture.inc; recorder, count only): one tagged draw as the A-full code
  // decided it (`live_member`: its NdAfLiveMember or null), and the recorded frame the table counts by.
  void SdcItemTap(const NativeCommand& c, uint8_t cls, VkPipeline pipeline, const void* entry, uint64_t key, bool vc,
                  const void* live_member, uint32_t vbase, uint32_t vcount, const uint32_t* lod);
  uint64_t SdcItemFrame() const;
  // SDC SR1 step 2a (quest/sdc/sdc_memo.inc; gta4_quest_sdc bits 2048 / 4096 / 8192): the member proof memo of the G
  // walk's natives. Worker: the side list {item, fingerprint}; recorder: the latch, the walk's context, the decision
  // before the record view would be filled and the comparison / learn after the full proof.
  uint32_t sdc_memo_bits_ = 0;  // recorder: this frame's latch (0: NdAfHeadProveNative runs as before)
  void SdcMemoWorkerPush(const quest_ndp::NdpDraw& draw, const void* lean_record, const void* declaration);
  void SdcMemoSwap();
  void SdcMemoClear();
  void SdcMemoFrameLatch();
  void SdcMemoWalkBegin(const NativeCommand& head, const NativeRenderingTarget& target, VkPipeline pipeline);
  bool SdcMemoNative(size_t carrier_index, uint32_t draw_index, const quest_ndp::NdpDraw& draw,
                     const NativeCommand& carrier, const NativeCommand& opener, const NativeCommand* source,
                     uint64_t exp_page, uint64_t exp_rest, const NativeCommand& head, VkPipeline pipeline,
                     quest_sdc_memo::Try& t);
  void SdcMemoAfter(quest_sdc_memo::Try& t, uint8_t why, const NdAfProveCtx* x, const NativeCommand* view);
  // (quest/ndp/ndp_g_walk.inc, factored for the memo: the due list at a carrier's index for a native -- `view` is its
  // record view or, D3 idle, any view object -- and the head-validity tripwire)
  // SDC SR1 step 2b (quest/sdc/sdc_memo.inc; gta4_quest_sdc 32768 / 65536 / 131072): the solo issue.
  uint32_t sdc_solo_bits_ = 0;       // recorder: this frame's latch
  void* sdc_solo_cur_ = nullptr;     // recorder: the solo the old body is about to draw (SdcSoloBefore .. SdcSoloAfter)
  void SdcSoloPlace();               // worker: a solo's own record window (NdpRcSoloWrite)
  bool SdcSoloBefore(VkCommandBuffer command_buffer, uint32_t draw_index, const quest_ndp::NdpDraw& draw,
                     const NativeCommand& view, const NativeRenderingTarget& target, bool ring_ok,
                     size_t carrier_index, uint32_t sub, const NativeCommand& carrier, const NativeCommand& source,
                     uint32_t* followers, const NativeCommand* lean_bind = nullptr, uint64_t lean_ctx = 0);
  // step 5b (kModeLean): the keys of the solos the fast single path drew in the open render scope (the scope's
  // serial moves at every scope begin / end and at every command that is no draw), and the lean try
  struct SdcLeanKey {
    const void* targets = nullptr;
    const void* fixed = nullptr;
    const void* ps = nullptr;
    uint64_t phase = 0, scope = 0, ctx = 0;
  };
  std::array<SdcLeanKey, 64> sdc_lean_keys_{};
  uint32_t sdc_lean_next_ = 0, sdc_lean_mru_ = 0;
  uint64_t sdc_scope_serial_ = 1;
  void SdcLeanNote(const quest_ndp::NdpDraw& draw, const NativeRenderingTarget& target);
  // step 6 (kModeRun): a native head's run from its entry (quest/sdc/sdc_memo.inc)
  bool SdcRunLook(uint64_t head_item, uint64_t head_fp, uint32_t first_follower, uint32_t offered, void* look);
  bool SdcRunServe(const void* entry, size_t carrier_index, uint32_t first_follower, uint32_t offered,
                   const NativeCommand& carrier, const NativeCommand& head, const NativeCommand& head_source,
                   uint64_t exp_page, VkPipeline base);
  void SdcRunLearn(const void* look, uint32_t first_follower, uint32_t offered);
  bool SdcLeanTry(VkCommandBuffer command_buffer, uint32_t draw_index, const quest_ndp::NdpDraw& draw,
                  const NativeCommand& bind, bool ring_ok, size_t carrier_index, const NativeRenderingTarget& active);
  // step 4 (kModeHead): the worker's write of a native head; the recorder's run of a head solo (members proven by
  // NdAfHeadProveNative against a stable stand-in of the head; 0 = no run, the head is drawn alone)
  bool SdcHeadWrite();
  // step 5a (kModeItemFirst): the feed's run ends at a solo drawn from its item; a timed solo's parts
  void SdcSoloFeedEnd();
  void SdcSoloParts(uint64_t t0, const uint64_t* pt, bool served);
  std::unique_ptr<NativeCommand> sdc_head_cmd_;
  std::shared_ptr<NativeShaderState> sdc_head_shader_;
  uint64_t sdc_run_head_sig_ = 0;                 // the memo context of the open head run (0: none)
  const NativeCommand* sdc_run_ref_ = nullptr;    // ... the head's binding source (its descriptor epochs)
  void SdcSoloLearn(const NativeCommand& view, const NativeRenderingTarget& target, VkPipeline pipeline);
  void SdcSoloAfter(bool drawn);
  bool NdpWalkDue(size_t carrier_index, const NativeCommand* view, bool depth_rw) const;
  bool NdpWalkHeadIntact(VkPipeline pipeline) const;
  uint64_t diagnostic_draw_id_ = 0;
  size_t diagnostic_command_index_ = SIZE_MAX;
  RenderPhase diagnostic_render_phase_ = RenderPhase::kUnknown;
  uint32_t diagnostic_render_phase_object_ = 0;
  uint32_t diagnostic_light_trace_id_ = 0;
  uint64_t deterministic_trace_event_ = 0;
  bool deterministic_trace_active_ = false;
  std::vector<std::string> deferred_native_trace_lines_;
  static constexpr size_t kDeferredDiagnosticTaskCapacity = 8;
  std::mutex deferred_diagnostic_mutex_;
  std::condition_variable deferred_diagnostic_condition_;
  std::deque<std::function<void()>> deferred_diagnostic_tasks_;
  std::thread deferred_diagnostic_worker_;
  bool deferred_diagnostic_shutdown_ = false;
  bool deferred_diagnostic_task_running_ = false;
  std::atomic<uint64_t> deferred_diagnostic_drop_count_{0};
  VkDescriptorSetLayout resolve_conversion_descriptor_set_layout_ = VK_NULL_HANDLE;
  VkSampler packed_depth_stencil_sampler_ = VK_NULL_HANDLE;
  VkPipelineLayout resolve_conversion_pipeline_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout texture_detile_pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline texture_detile_pipeline_ = VK_NULL_HANDLE;
  // Set once the detile pipeline exists; read by texture capture threads.
  std::atomic<bool> texture_detile_available_{false};
  struct PendingDetileValidation {
    VkBuffer buffer = VK_NULL_HANDLE;
    const uint8_t* mapping = nullptr;
    std::shared_ptr<const NativeTextureResource> texture;
  };
  std::vector<PendingDetileValidation> pending_detile_validations_;
  // GPU breadcrumbs (gta4_native_gpu_breadcrumbs): the GPU writes the index of
  // each completed rendering scope into breadcrumb_buffer_ (one word per frame
  // slot); a frame the driver cut short (hang) leaves an index below its last.
  NativeUploadBuffer breadcrumb_buffer_;
  struct BreadcrumbFrame {
    uint32_t frame = 0;
    uint32_t final_value = 0;
    std::vector<std::string> labels;  // label i: the work after breadcrumb i
  };
  std::array<BreadcrumbFrame, 2> breadcrumb_frames_;
  void WriteBreadcrumb(VkCommandBuffer command_buffer, std::string label);
  void CheckBreadcrumbs();
  VkPipelineLayout cached_pipeline_layout_ = VK_NULL_HANDLE;
  std::unordered_map<NativePipelineKey, NativePipeline, NativePipelineKeyHash> native_pipelines_;
  // quest/ndp/ndp_sh.inc NdpSh::StockInfoOf, L1: the reverse index of native_pipelines_ -- a published handle ->
  // its key inside the map (node references are stable; null = a handle published under two keys: ambiguous, never
  // L1). Filled by PublishNativePipeline, cleared with the map.
  std::unordered_map<VkPipeline, const NativePipelineKey*> native_pipeline_key_of_;
  NativePipelineLookupLifetime native_pipeline_lookup_lifetime_;
  // Recorder-owned memo across pipeline-state snapshots. A snapshot forks on
  // every texture or stream change, so its inline memo rarely sees a second
  // draw. This one is keyed by what GetOrCreatePipeline actually reads; shader
  // and declaration hashes guard against a freed object's address reuse.
  struct DrawPipelineCacheEntry {
    const NativeShader* vertex_shader = nullptr;
    const NativeShader* pixel_shader = nullptr;
    const NativeVertexDeclaration* vertex_declaration = nullptr;
    uint64_t vertex_shader_hash = 0;
    uint64_t pixel_shader_hash = 0;
    uint64_t vertex_declaration_hash = 0;
    std::array<uint32_t, kVertexStreamCount> strides{};
    NativeFixedFunctionState fixed{};
    NativePipelineLookupContext<kRenderTargetCount> context{};
    VkPipeline pipeline = VK_NULL_HANDLE;
    // The worker identity and memo signature this entry was filled from (0 =
    // filled without them; never a 2-way hit), and the set's next victim way
    // (kept in way 0 only).
    uint64_t quest_identity = 0;
    uint64_t memo_signature = 0;
    uint8_t quest_victim = 0;
  };
  std::vector<DrawPipelineCacheEntry> draw_pipeline_cache_;
  // Modes latched by LatchQuestT5Modes at the start of every recorded frame (0
  // off, 1 compare: the hinted lookup runs, the plain one decides and
  // mismatches are counted, 2 on). All tables are recorder owned and allocated
  // on first use.
  uint32_t quest_pipeline_table_mode_ = 0;
  uint32_t quest_target_memo_mode_ = 0;
  uint32_t quest_stream_table_mode_ = 0;
  uint32_t quest_recorder_hints_mode_ = 0;
  bool quest_stream_memo_first_ = false;  // the UploadBufferResource memo-first cvars
  // (b) gta4_quest_pipeline_table: draw_pipeline_cache_ itself indexed as 2048
  // sets x 2 ways by the worker's quest_pipeline_identity, the memo signature
  // and the context hash (no new table). A 2-way hit verifies identity,
  // signature, the three pointers and the whole context exactly. The context
  // hash is recomputed only when the context differs from the previous draw's.
  NativePipelineLookupContext<kRenderTargetCount> quest_pipeline_last_context_{};
  uint64_t quest_pipeline_last_context_hash_ = 0;  // 0 = not computed
  // gta4_quest_lean_pipeline, quest/lean/lean_recorder.inc: VkPipeline by
  // (material id, fixed id, context id, draw word), across frames. The context id
  // interns the whole NativePipelineLookupContext (its lookup lifetime, layout,
  // backend, override mode, modern key and creation cvars included, so it is the
  // plan's host_epoch); ids are never reused.
  // A hit also verifies the memo signature, the worker identity (the T5 (b)
  // hint: pointers, content hashes and strides) and the three shader /
  // declaration pointers; without the hint (identity 0) the content hashes
  // and all vertex-stream strides instead. Latched per recorded frame.
  struct QuestLeanPipeKey {
    uint64_t material = 0;  // 0 = empty
    uint64_t fixed = 0;
    uint64_t context = 0;
    uint64_t draw_word = 0;  // primitive | restart << 8 | type << 16 | stride << 32
    bool operator==(const QuestLeanPipeKey&) const = default;
  };
  struct QuestLeanPipeEntry {
    QuestLeanPipeKey key{};
    uint64_t memo_signature = 0;
    uint64_t identity = 0;
    const NativeShader* vertex_shader = nullptr;
    const NativeShader* pixel_shader = nullptr;
    const NativeVertexDeclaration* vertex_declaration = nullptr;
    VkPipeline pipeline = VK_NULL_HANDLE;
    uint64_t last_use = 0;
    // identity == 0 only (else covered by the identity).
    uint64_t vertex_shader_hash = 0;
    uint64_t pixel_shader_hash = 0;
    uint64_t vertex_declaration_hash = 0;
    std::array<uint32_t, kVertexStreamCount> strides{};
  };
  static constexpr size_t kQuestLeanPipeEntries = 4096;  // 2048 sets x 2 ways
  struct QuestLeanPipeContextSlot {
    NativePipelineLookupContext<kRenderTargetCount> context{};
    uint64_t id = 0;  // 0 = empty
  };
  static constexpr size_t kQuestLeanPipeContextSlots = 1024;  // open addressing, cleared at 3/4
  std::vector<QuestLeanPipeEntry> quest_lean_pipe_table_;
  std::vector<QuestLeanPipeContextSlot> quest_lean_pipe_contexts_;
  size_t quest_lean_pipe_context_count_ = 0;
  NativePipelineLookupContext<kRenderTargetCount> quest_lean_pipe_last_context_{};
  uint64_t quest_lean_pipe_last_context_id_ = 0;  // 0 = none
  uint64_t quest_lean_pipe_next_context_id_ = 0;
  QuestLeanPipeEntry* quest_lean_pipe_mru_ = nullptr;
  uint64_t quest_lean_pipe_use_ = 0;
  uint32_t quest_lean_pipeline_mode_ = 0;
  std::array<uint64_t, 16> quest_lean_pipe_counts_{};
  uint64_t quest_lean_pipe_o4_total_ = 0;
  uint64_t quest_lean_report_begin_ = 0;  // host ticks of the P4 report window
  uint32_t quest_lean_report_frames_ = 0;
  // P4b: the probe and the observation around the old lookup.
  uint64_t QuestLeanPipeContextId(const NativePipelineLookupContext<kRenderTargetCount>& context);
  QuestLeanPipeEntry* QuestLeanPipeFind(const QuestLeanPipeKey& key,
                                        const QuestDrawPipelineView& view, uint64_t identity);
  void QuestLeanPipeObserve(const QuestLeanPipeKey& key, const QuestDrawPipelineView& view,
                            uint64_t identity, VkPipeline hit, VkPipeline pipeline);
  // (c) gta4_quest_target_memo: descriptor-dependent ResolveRenderingTarget
  // results. quest_surface_epoch_ is bumped (always, whatever the mode) on
  // every surface create/destroy/release request, virtual registry change and
  // reflection registration change, from whichever thread makes it; an entry
  // is valid only for the epoch read before its full resolve ran.
  struct QuestTargetMemoEntry {
    std::array<SurfaceDescriptor, kRenderTargetCount + 1> surfaces{};  // RT0..3, depth
    NativeAttachmentUsage usage{};
    VkImageView presenter_view = VK_NULL_HANDLE;
    uint32_t presenter_width = 0;
    uint32_t presenter_height = 0;
    uint32_t scene_sample_override = 0;
    uint64_t epoch = 0;  // 0 = empty
    NativeRenderingTarget target{};
  };
  static constexpr size_t kQuestTargetMemoEntries = 8;
  std::array<QuestTargetMemoEntry, kQuestTargetMemoEntries> quest_target_memo_{};
  uint32_t quest_target_memo_last_ = 0;
  uint32_t quest_target_memo_next_ = 0;
  std::atomic<uint64_t> quest_surface_epoch_{1};
  // (d) gta4_quest_stream_table: a vertex stream's persistent buffer copy, keyed
  // by the owner resource pointer and the full persistent key. A hit binds
  // buffer/offset without reading the owner's memo or the entry; the entry is
  // touched (TouchPersistentEntry) only when the stamp is not the current
  // submission and frame, after which a touch would change nothing. The slot
  // keeps the whole 40-byte key (~96 bytes, two lines) on purpose: a 64-byte
  // slot would have to compare the declaration/shader hashes through one mixed
  // 64-bit word or truncate the epoch/submission stamps, and a hit binds
  // without any further check.
  struct QuestStreamSlot {
    const NativeBufferResource* resource = nullptr;  // null = empty
    NativePersistentBufferEntry* entry = nullptr;
    NativePersistentBufferKey key{};
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    uint64_t epoch = 0;  // persistent_buffer_epoch_
    uint64_t stamp_submission = 0;
    uint32_t stamp_frame = 0;
    bool stamped = false;
  };
  static constexpr size_t kQuestStreamSlots = 2048;
  std::vector<QuestStreamSlot> quest_stream_table_;
  // quest/m32/m32_diag.inc, gta4_quest_t5_insert_why, count only: why (d) inserts. Recorder only; the tracker
  // is allocated while the cvar is on (latched by LatchQuestT5Modes).
  struct QuestInsertWhy;
  std::shared_ptr<QuestInsertWhy> quest_insert_why_;
  uint32_t quest_insert_why_mode_ = 0;
  void QuestInsertWhyNote(const QuestStreamSlot& slot, const NativeBufferResource* resource,
                          const NativePersistentBufferKey& key, uint64_t slot_hash, bool uploaded_new);
  void QuestInsertWhyLatch();
  // (e) worker-only memo of the required-stream hint per (VS, declaration).
  struct QuestStreamHintMemo {
    const NativeShader* vertex_shader = nullptr;
    uint64_t vertex_shader_hash = 0;
    const NativeVertexDeclaration* vertex_declaration = nullptr;
    uint64_t declaration_generation = 0;
    // The generation counter restarts after a device teardown, so the
    // declaration's content is compared too.
    uint64_t declaration_hash = 0;
    uint32_t hint = 0;  // 0 = empty
  };
  std::array<QuestStreamHintMemo, 64> quest_stream_hint_memo_{};
  // Recorder-owned counts (indices: kQuestT5* in graphics_system.cpp), flushed
  // into g_quest_t5_stats by LatchQuestT5Modes.
  std::array<uint64_t, 28> quest_t5_counts_{};
  std::vector<NativeResolveConversionPipeline> resolve_conversion_pipelines_;
  VkPipeline hdr_present_pipeline_ = VK_NULL_HANDLE;
  uint64_t legacy_mul_rewrites_ = 0;  // Shader registration thread only.
  std::array<NativeTextureImage, NativeFrameContextRing::kSlotCount> hdr_present_mirrors_{};
  std::vector<NativeSampler> native_samplers_;
  std::unordered_map<VkFormat, VkFormatProperties> native_format_properties_;
  FrameGenerationMap<uint64_t, NativeTextureImage*> prepared_texture_images_;
  std::unordered_map<NativeSamplerCacheKey, size_t, NativeSamplerCacheKeyHash>
      native_sampler_indices_;
  std::string active_texture_filtering_;
  bool texture_filtering_trace_pending_ = true;
  std::string active_anisotropic_filtering_;
  bool anisotropic_filtering_trace_pending_ = true;
  std::unordered_map<uint64_t, std::unique_ptr<NativeTextureImage>> native_texture_images_;
  // gta4_quest_m45_texture_image_hint: bumped at EVERY native_texture_images_ mutation (emplace, erase, clear); a
  // NativeTextureResource::m45_image_hint is valid only while its epoch equals this.
  uint64_t native_texture_images_epoch_ = 1;
  std::map<uint64_t, std::vector<std::unique_ptr<NativeTextureImage>>> retired_texture_images_;
  size_t retired_texture_image_count_ = 0;
  NativeTextureProtectionBatch::Storage protection_scratch_;  // recorder only
  std::unordered_set<uint64_t> protected_texture_generations_;
  // Bumped whenever protected_texture_generations_ is rebuilt (its inserts dropped); a cached image whose
  // m45_protect_epoch equals it counts as a member of the set (GetOrCreateTextureImage hit).
  uint64_t texture_protection_epoch_ = 1;
  bool QuestTextureProtected(uint64_t generation, const NativeTextureImage* image) const {
    return (image && image->m45_protect_epoch == texture_protection_epoch_) ||
           protected_texture_generations_.contains(generation);
  }
  std::unordered_set<uint64_t> packed_alias_generations_; // Live aliases, not scene history.
  std::map<NativeFlightResourceKey, NativeFlightResourceReference> staged_native_flight_resources_;
  std::array<std::optional<NativeFlightSubmission>, NativeFrameContextRing::kSlotCount>
      submitted_native_flight_resources_{};
  uint32_t active_texture_frame_ = 0;
  uint64_t next_texture_use_serial_ = 1;
  std::array<VkDeviceSize, VK_MAX_MEMORY_HEAPS> accounted_texture_bytes_{};
  NativeTextureEvictionIndex texture_eviction_scan_;
  size_t texture_eviction_remaining_ = 0;
  NativeTextureHeapBudgets texture_budget_snapshot_;
  uint64_t texture_heap_usage_ = 0;
  uint64_t texture_heap_budget_ = 0;
  NativePeriodicWorkSchedule texture_budget_poll_schedule_{kNativeTextureBudgetPollPhaseFrames};
  bool texture_budget_pressure_active_ = false;
  // Written by the title/producer thread while replacing the handle cache,
  // then drained by the render worker before image retirement. Keeping this
  // separate from pending_texture_release_generations_ avoids cross-thread
  // mutation of render-worker lifecycle state.
  std::unordered_set<uint64_t> superseded_texture_release_generations_;
  std::unordered_set<uint64_t> release_transfer_;  // recorder only, empty after drain
  std::unordered_set<uint64_t> pending_texture_release_generations_;
  std::atomic<uint64_t> buffer_capture_reuse_count_{0};
  std::atomic<uint64_t> buffer_shadow_validation_count_{0};
  std::atomic<uint64_t> buffer_shadow_mismatch_count_{0};
  std::atomic<uint64_t> buffer_fast_path_disable_count_{0};
  std::atomic<uint64_t> buffer_fast_path_request_count_{0};
  std::atomic<bool> buffer_fast_path_disabled_{false};
  // gta4_quest_buffer_quarantine 1, default: a clean-capture mismatch quarantines only that handle (lock-free
  // open-addressing table, probed only while quest_quarantine_count_ > 0) instead of the session latch above,
  // which made every later capture compare its bytes (title +12-19 ms per frame).
  static constexpr uint32_t kQuestQuarantineSlots = 1024;
  std::array<std::atomic<uint32_t>, kQuestQuarantineSlots> quest_quarantine_{};
  std::atomic<uint32_t> quest_quarantine_count_{0};
  // (the home slot takes the HIGH bits of a Fibonacci hash; guest handles are aligned addresses)
  static uint32_t QuestQuarantineHome(uint32_t handle) { return (handle * 0x9E3779B1u) >> (32 - 10); }
  bool QuestBufferQuarantined(uint32_t handle) const {
    if (quest_quarantine_count_.load(std::memory_order_relaxed) == 0) [[likely]] return false;
    for (uint32_t i = 0, h = QuestQuarantineHome(handle); i < 32; ++i, h = (h + 1) & (kQuestQuarantineSlots - 1)) {
      const uint32_t v = quest_quarantine_[h].load(std::memory_order_relaxed);
      if (v == handle + 1) return true;
      if (v == 0) return false;
    }
    return false;  // not in a full chain (a full chain sets the session latch, see QuestBufferQuarantine)
  }
  enum class QuestQuarantineResult { kAdded, kPresent, kFull };
  QuestQuarantineResult QuestBufferQuarantine(uint32_t handle) {
    if (handle == ~0u) return QuestQuarantineResult::kFull;  // handle + 1 would be the empty marker
    for (uint32_t i = 0, h = QuestQuarantineHome(handle); i < 32; ++i, h = (h + 1) & (kQuestQuarantineSlots - 1)) {
      uint32_t expected = 0;
      if (quest_quarantine_[h].compare_exchange_strong(expected, handle + 1, std::memory_order_relaxed)) {
        quest_quarantine_count_.fetch_add(1, std::memory_order_relaxed);
        return QuestQuarantineResult::kAdded;
      }
      if (expected == handle + 1) return QuestQuarantineResult::kPresent;
    }
    return QuestQuarantineResult::kFull;
  }
  NativePeriodicWorkSchedule buffer_cache_poll_schedule_{kNativeBufferCachePollPhaseFrames};
  bool buffer_cache_reclamation_pending_ = false;
  uint64_t texture_image_eviction_count_ = 0;
  uint64_t texture_image_evicted_bytes_ = 0;
  uint64_t texture_allocation_retry_count_ = 0;
  uint64_t texture_allocation_failure_count_ = 0;
  std::vector<std::unique_ptr<NativeSurfaceImage>> native_surface_images_;
  std::unordered_map<uint32_t, std::vector<NativeSurfaceImage*>> surface_images_by_handle_;
  struct NativeTextureReadback {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint32_t memory_type = UINT32_MAX;
    VkDeviceSize memory_size = 0;
    VkDeviceSize capacity = 0;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool pending = false;
  } texture_readback_;
  std::unordered_set<uint64_t> pending_surface_release_ids_;
  uint64_t next_surface_lifetime_id_ = 1;
  std::unordered_map<GuestPlacementKey, NativePlacementOwner, GuestPlacementKeyHash>
      native_placement_owners_;
  uint64_t next_surface_write_serial_ = 1;
  uint64_t next_reflection_capture_epoch_ = 1;
  NativeReflectionRegistry reflection_resources_;
  uint32_t native_descriptor_capacity_ = 0;
  uint32_t native_sampler_descriptor_capacity_ = 0;
  bool null_images_initialized_ = false;

  // gta4_quest_lean_state, quest/lean/lean_state.inc: Set* state without
  // per-Set submission. Producer fields under command_capture_mutex_;
  // quest_lean_state_mode_ is the producer's latched mode (0: none of this
  // runs, the members stay null/0).
  struct QuestLeanStateProducer;
  struct QuestLeanStateWorker;
  std::shared_ptr<QuestLeanStateProducer> quest_lean_state_producer_;  // command_capture_mutex_
  std::shared_ptr<QuestLeanStateWorker> quest_lean_state_worker_;      // render worker
  uint32_t quest_lean_state_mode_ = 0;      // command_capture_mutex_
  uint8_t quest_lean_state_cmd_flags_ = 0;  // command_capture_mutex_: the command being captured
  bool quest_lean_state_envelope_seen_ = false;  // command_capture_mutex_, since the last Present
  void QuestLeanStateOnSubmit(const void* command, size_t size);
  void QuestLeanStateSync();
  void QuestLeanStateTransition(uint32_t mode);
  void QuestLeanStateAttach(NativeCommand& command);
  void QuestLeanStateOnProducerPresent();
  void QuestLeanStateBeforePending(const NativeCommand& command);
  void QuestLeanStateAfterPending(const NativeCommand& command);
  void QuestLeanStateOnWorkerPresent();

  // gta4_quest_lean_stats, quest/lean/lean_stats.inc: telemetry and oracles on
  // the current path, no behaviour change. Each thread latches the mode at its
  // frame boundary (producer: captured Present,
  // worker: Present, recorder: start of a recorded frame); the state below
  // exists only while latched on (shared_ptr: the structs are defined in the
  // .inc, after the destructor).
  struct QuestLeanWorkerStats;
  struct QuestLeanRecorderStats;
  std::shared_ptr<QuestLeanWorkerStats> quest_lean_worker_stats_;      // render worker
  std::shared_ptr<QuestLeanRecorderStats> quest_lean_recorder_stats_;  // recorder
  uint32_t quest_lean_producer_mode_ = 0;  // command_capture_mutex_
  uint32_t quest_lean_worker_mode_ = 0;    // render worker
  uint32_t quest_lean_recorder_mode_ = 0;  // recorder
  // Producer (command_capture_mutex_): generation counters at the last
  // captured Present, for the O7 per-frame growth.
  uint64_t quest_lean_texture_generation_mark_ = 0;
  uint64_t quest_lean_buffer_generation_mark_ = 0;
  // Bumped by every ForgetTextureCapture / ForgetBufferCapture (any thread)
  // while the producer has the stats latched on (quest_lean_count_forgets_):
  // with texture_resources_epoch_ / buffer_resources_epoch_ they model the
  // global capture epochs a lean capture would key on. Keys are compared only
  // within one stats frame, so forgets missed while off never alias.
  std::atomic<bool> quest_lean_count_forgets_{false};
  std::atomic<uint64_t> quest_lean_texture_forgets_{0};
  std::atomic<uint64_t> quest_lean_buffer_forgets_{0};
  // Key fix (lean_stats.inc, "Per-handle capture epochs"): the events that may
  // change what a capture of THIS handle returns bump its own epoch (forgets,
  // CPU-texture eviction, buffer reclamation), device teardown bumps all of
  // them; only while quest_lean_count_forgets_. The producer notes each
  // handle's epoch right before its capture (scratch under
  // command_capture_mutex_) and the recorder the surface epoch it resolves a
  // command's targets under.
  struct QuestLeanEpochScratch;
  std::shared_ptr<QuestLeanEpochScratch> quest_lean_epoch_scratch_;  // command_capture_mutex_
  void QuestLeanNoteTextureEvent(uint32_t handle);
  void QuestLeanNoteBufferEvent(uint32_t handle);
  // quest/cpu/t4_cuts.inc: a Forget*Capture epoch bump while gta4_quest_t4 bit 64 is on.
  void QuestT4NoteForget(uint32_t handle, bool buffer);
  void QuestLeanNoteEpochReset(bool textures, bool buffers);
  void QuestLeanStatsNoteCapture(bool buffer, uint32_t slot, uint32_t handle);
  void QuestLeanStatsOnRecorderTarget(const NativeCommand& command, VkImageView presenter_view,
                                      uint32_t presenter_width, uint32_t presenter_height);
  uint64_t QuestLeanFixedRawHash(std::span<const uint8_t> device_state) const;
  void QuestLeanStatsOnProducerDecode(NativeCommand& command, uint32_t device,
                                      std::span<const uint8_t> device_state);
  void QuestLeanStatsOnProducerCaptureBegin(NativeCommand& command);
  void QuestLeanStatsOnProducerCapture(NativeCommand& command);
  void QuestLeanStatsOnProducerPresent();
  void QuestLeanNoteQueuedPresents(uint32_t queued);
  void QuestLeanStatsOnWorkerIntake(const NativeCommand& command);
  void QuestLeanStatsOnWorkerDraw(NativeCommand& command);
  void QuestLeanStatsOnWorkerDrop(const NativeCommand& command);
  void QuestLeanStatsOnWorkerPresent(const PresentCommand& present);
  void QuestLeanStatsOnTextureLock(bool flushed_pending_frame, bool succeeded,
                                   const TextureLockResult& result);
  void QuestLeanStatsLatchRecorder();
  void QuestLeanStatsOnRecorderBind(const NativeCommand& command, VkPipeline pipeline,
                                    const NativeRenderingTarget& target);
  void QuestLeanStatsReport(QuestLeanWorkerStats& stats, double seconds);

  // code in quest/deferred/nd_*.inc: instrumentation only, every cvar off by
  // default (gta4_quest_nd_stats, gta4_quest_nd_census,
  // gta4_quest_nd_probe_ps41, gta4_quest_nd_dump_shaders,
  // gta4_quest_right_fsr_from_left). Recorder thread (RecordNativeFrame,
  // BindCommonDrawState, CompleteNativeFrameSlot); nd_ stays null until one of
  // them is first on. The per-draw hooks are one bool test.
  struct NdState;
  std::shared_ptr<NdState> nd_;
  bool nd_frame_active_ = false;   // this recorded frame runs any ND hook below
  bool nd_census_frame_ = false;   // R0 census collects this frame
  bool nd_stats_frame_ = false;    // R0 pipeline statistics this frame
  bool nd_probe_armed_ = false;    // R0 the next ps41 draw is read back
  bool nd_vs_bank_valid_ = false;  // nd_vs_bank_ holds the last bound draw's VS c0..c15
  std::array<float, 64> nd_vs_bank_{};
  void NdLatch(VkCommandBuffer command_buffer);
  void NdEndFrame();
  void NdOnSlotCompleted(uint32_t slot);
  void NdDestroyObjects();
  void NdScopeBegin(VkCommandBuffer command_buffer, const VkRenderingInfo& info,
                    const NativeRenderingTarget& target, size_t command_index);
  void NdScopeEnd(VkCommandBuffer command_buffer);
  void NdBeforeDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                    const NativeRenderingTarget& target);
  // Draw class (kNdClass*, nd_common.inc) of a draw into `target`: G-buffer by its
  // target (this frame's MRT RT0..RT2 + depth, before the first light pass), not
  // by the title's phase markers. `why` (optional) gets kNdGbufWhy*.
  uint8_t NdClassifyDraw(const NativeCommand& command, const NativeRenderingTarget& target,
                         uint8_t* why = nullptr);
  int NdGbufTargetSet(const NativeRenderingTarget& target, bool may_add);
  void NdObserveCommand(const NativeCommand& command, size_t command_index);
  void NdObserveDraws(const NativeCommand& command, const NativeRenderingTarget& target,
                      size_t command_index, size_t count, bool recorded);
  void NdNoteVsConstants(const NativeCommand& command, const uint8_t* bank);
  bool NdIsPs41(const NativeCommand& command) const;
  bool NdProbePs41Capture(VkCommandBuffer command_buffer, const NativeCommand& command,
                          const NativeRenderingTarget& target, bool after);
  void NdProbePs41Missed(const char* reason);
  bool NdStatsBeginFrame(VkCommandBuffer command_buffer);
  void NdStatsReport(uint32_t slot);
  void NdCensusBeginFrame();
  void NdCensusEndFrame();
  void NdCensusDraw(const NativeCommand& command, const NativeRenderingTarget& target,
                    size_t command_index);
  void NdCensusEyeCull(const NativeCommand& command, const NativeRenderingTarget& target);
  // 0 bounds in mn/mx, 1 skinned, 2 non-float position, 3 no vertex buffer / range, 4 UP draw.
  uint32_t NdCensusBounds(const NativeCommand& command, float mn[3], float mx[3], bool* nonfinite = nullptr);
  void NdCensusReport();
  void NdProbePs41Analyze();
  // R7 in-game probes E2 / E3 / E4: gta4_quest_nd_geom_probe, gta4_quest_nd_tinycap,
  // gta4_quest_nd_split_probe, all off by default. nd_r7_draw_ is the command
  // NdR7BeforeDraw chose (an eligible G-buffer draw of this frame), else null: the hooks
  // in RecordIndexedPrimitive / BindCommonDrawState test only that pointer.
  struct NdR7State;
  std::shared_ptr<NdR7State> nd_r7_;
  bool nd_r7_frame_ = false;               // a probe is latched for this recorded frame
  quest_ndp::NdpId nd_r7_draw_ = nullptr;
  uint32_t nd_r7_arena_draws_ = 0;         // E4 m=2: draws' worth of bank copies reserved in the arena
  bool NdR7Latch();                        // from NdLatch; true when a probe is on this frame
  void NdR7EndFrame();
  void NdR7Destroy();
  void NdR7BeforeDraw(const NativeCommand& command, const NativeRenderingTarget& target);
  void NdR7QueryActive();                  // an occlusion query counts the chosen draw
  VkBuffer NdR7DefaultVertexBuffer(VkBuffer upload_buffer);
  void NdR7Scissor(VkRect2D& scissor, uint32_t width, uint32_t height);
  bool NdR7Draw(VkCommandBuffer command_buffer, const NativeCommand& command, uint32_t index_count,
                uint32_t first_index, int32_t base_vertex, VkBuffer index_buffer,
                VkDeviceSize index_offset, VkIndexType index_type, const bool* required_streams);
  // EnsureFrameConstantArenaCapacity: draws' worth of E4 m=2 copies to reserve (room = bytes left).
  uint32_t NdR7SplitArenaDraws(size_t draw_count, VkDeviceSize room);
  // code in quest/deferred/nd_masks.inc, nd_census.inc, nd_probe.inc: Census E6-V2
  // (rides on gta4_quest_nd_census; nd_v2_ null until the first census) and the E9 run
  // probe gta4_quest_nd_run_probe (default 0; nd_e9_ null until first set). Recorder
  // thread. While both are off the record hooks test only the two command pointers
  // (null).
  struct NdV2State;
  std::shared_ptr<NdV2State> nd_v2_;
  uint8_t nd_v2_eye_vis_ = 3;            // NdCensusEyeCull: eye_vis of the draw (NdCmd encoding)
  std::array<uint64_t, 2> nd_v2_bins_{}; // NdCensusEyeCull: 384^2 bins of the eye windows touched (L, R)
  bool nd_v2_bins_valid_ = false;
  void NdCensusV2Begin();
  void NdCensusV2Break(uint32_t keys = 0xFFFFFFFFu);  // bit per run key (nd_masks.inc NdRunKey)
  void NdCensusV2Draw(const NativeCommand& command, const NativeRenderingTarget& target);
  void NdCensusV2EndFrame();
  void NdCensusV2Report(const std::function<void(std::string)>& emit);
  // A-full census V3: non-draw commands inside A-full runs; the draw an occlusion query
  // counts (record loop hook, census frames only); the shared rest
  // (quest/deferred/nd_af_shared.inc: hash of the shared key without the index / sampler /
  // LOD-bias arrays; *bytes_rest the same over the shared bytes; 0 = unknown).
  void NdCensusV2Command(const NativeCommand& command);
  quest_ndp::NdpId nd_v2_query_ = nullptr;
  // (lean bit 256: *lod_bias_bits receives the key's kTextureStageCount sampler LOD bias bits.)
  uint64_t NdSharedRest(const NativeCommand& command, const NativeRenderingTarget& target,
                        uint64_t* bytes_rest, uint32_t* lod_bias_bits = nullptr);
  struct NdE9State;
  std::shared_ptr<NdE9State> nd_e9_;
  bool nd_e9_frame_ = false;                  // the run probe is latched for this recorded frame
  size_t nd_e9_index_ = SIZE_MAX;             // NdObserveCommand: index of the command being recorded
  quest_ndp::NdpId nd_e9_skip_ = nullptr; // a run member the probe leaves unrecorded
  quest_ndp::NdpId nd_e9_head_ = nullptr; // m = 2: a run head drawn with min(3n, count) indices
  uint32_t nd_e9_head_count_ = 0;             // m = 2: 3n of that head
  bool NdE9Latch();                           // from NdLatch; true when the probe runs this frame
  void NdE9EndFrame();
  void NdE9Destroy();
  void NdE9BeforeDraw(const NativeCommand& command, const NativeRenderingTarget& target);
  void NdE9QueryActive(const NativeCommand& command);  // an occlusion query counts it: drawn as is
  bool NdE9SkipDraw();                        // RecordIndexedPrimitive of the skipped member
  void NdE9HeadCount(uint32_t host_index_count, uint32_t& quest_index_count);
  // R7 v2 E8, triangle-cull ceiling probe gta4_quest_nd_cull_probe
  // (quest/deferred/nd_cull_probe.inc; default 0, nd_cull_ null until first set). Recorder
  // thread, except NdCullKeepShader (shader registration). Off: the record hooks test one
  // command pointer (null).
  struct NdCullState;
  std::shared_ptr<NdCullState> nd_cull_;
  bool nd_cull_frame_ = false;                 // the probe is latched for this recorded frame
  quest_ndp::NdpId nd_cull_draw_ = nullptr; // the draw NdCullBeforeDraw chose
  void NdCullKeepShader(const NativeShader& shader, const std::vector<uint32_t>& final_early);
  bool NdCullLatch();
  void NdCullEndFrame();
  void NdCullDestroy();
  void NdCullBeforeDraw(const NativeCommand& command, const NativeRenderingTarget& target);
  void NdCullBindIndex(VkCommandBuffer command_buffer, const NativeCommand& command,
                       const NativeRenderingTarget& target, const uint8_t* index_bytes,
                       uint32_t index_count, uint32_t first_index, int32_t base_vertex,
                       VkBuffer index_buffer, VkDeviceSize index_offset, VkIndexType index_type);
  bool NdCullDraw(VkCommandBuffer command_buffer, uint32_t index_count);
  // R7 v2 D3, GPU pre-binning triangle cull gta4_quest_nd_gcull ( quest/deferred/nd_gcull.inc;
  // default 0: nd_gc_ null until first on, the hooks test one pointer / bool). Recorder thread,
  // except NdGcKeepShader (shader registration) and the tape worker (its own thread, behind its
  // mutex). 1 = shadow (passes read back, draws as today); 2 = D3 indirect keep-all draws
  // (nd_gc_ind_).
  struct NdGcState;
  std::shared_ptr<NdGcState> nd_gc_;
  bool nd_gc_frame_ = false;                   // gcull is latched for this recorded frame
  quest_ndp::NdpId nd_gc_draw_ = nullptr;  // the draw NdGcBeforeDraw admitted (entry at the bind)
  quest_ndp::NdpId nd_gc_ind_ = nullptr;   // mode 2: the draw NdGcRecord prepared for NdGcDraw
  void NdGcKeepShader(const NativeShader& shader, const std::vector<uint32_t>& final_early);
  bool NdGcLatch();                            // from NdLatch, after NdCullLatch and NdAfRunsLatch
  void NdGcEndFrame();
  void NdGcDestroy();
  bool NdGcObjects();
  void NdGcCollect();
  void NdGcBeforeDraw(const NativeCommand& command, const NativeRenderingTarget& target);
  void NdGcRecord(VkCommandBuffer command_buffer, const NativeCommand& command,
                  const NativeRenderingTarget& target, const uint8_t* index_bytes, uint32_t index_count,
                  uint32_t first_index, int32_t base_vertex, VkBuffer index_buffer,
                  VkDeviceSize index_offset, VkIndexType index_type, const bool* required_streams);
  bool NdGcDraw(VkCommandBuffer command_buffer, uint32_t index_count);
  bool NdGcRecordPasses(VkCommandBuffer command_buffer);
  void NdGcRecordInto(VkCommandBuffer pre_command_buffer);  // NdAfBlockSubmitList, before its End
  std::array<VkCommandBuffer, 2> NdGcSubmitList(std::array<VkCommandBuffer, 2> list);
  void NdGcOnSlotCompleted(uint32_t slot);     // from NdOnSlotCompleted
  // R7 v2 A-full S7 (code in quest/deferred/nd_af_window.inc): the nd layout (set 2 =
  // nd_ubo_set_layout_, binding 0 seen by VS and FS), its per-slot window sets and the record
  // window ring. Created only with gta4_quest_nd_af_layout at launch (default 0: nothing
  // exists; BindUboConstantBanks tests nd_af_window_ready_). Recorder thread, except creation /
  // teardown (CreateNativeDescriptors, InitializeWorkerConstantRing,
  // DestroyNativeRendererObjects).
  VkDescriptorSetLayout nd_ubo_set_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout nd_pipeline_layout_ = VK_NULL_HANDLE;
  VkDescriptorPool nd_window_pool_ = VK_NULL_HANDLE;
  std::array<VkDescriptorSet, 2> nd_window_sets_{};               // per frame slot
  std::array<VkBuffer, 2> nd_window_set_shared_buffers_{};        // binding 2 written for this arena
  NativeUploadBuffer nd_window_ring_{};
  bool nd_af_window_ready_ = false;
  uint64_t nd_af_selftest_frame_ = UINT64_MAX;
  uint64_t nd_af_selftest_binds_ = 0;
  void NdAfCreateSetLayout(bool indexed);
  void NdAfInitWindowRing(uint32_t segments);
  VkPipelineLayout NdAfCreatePipelineLayout(const VkDescriptorSetLayout* draw_set_layouts,
                                            const VkPushConstantRange& push_range, bool eligible);
  void NdAfWindowDestroy(bool ring_locked = false);  // ring_locked: caller holds worker_ring_mutex_
  void NdAfSelfTestBind(VkCommandBuffer command_buffer, VkPipelineLayout layout,
                        const NativeUploadAllocation& pixel, const NativeUploadAllocation& shared);
  // R7 v2 S4, C1a live (quest/deferred/nd_af_oracle.inc,
  // variants: nd_probe.inc). gta4_quest_nd_bda_live / _eyes; nd_geom_ null until first on.
  // Recorder thread, except NdBdaKeepVariants (shader registration). Off: the pipeline
  // lookup tests one bool (nd_geom_live_).
  struct NdGeomState;
  std::shared_ptr<NdGeomState> nd_geom_;
  bool nd_geom_live_ = false;        // this recorded frame selects variants (GetOrCreateDrawPipeline)
  uint8_t nd_geom_override_ = 0;     // GetOrCreatePipeline: key.nd_geom_variant (NdGeomDrawPipeline only)
  // CXVS device oracle (quest/cxvs/cxvs_q3.inc; gta4_quest_cxvs_oracle, default 0 = none of this runs).
  // cxvs_ora_variant_ is non-zero only around the O-M1 replay's record of a lamp VS2 / VS5 / VS6 draw
  // (NdR3OracleV): GetOrCreateDrawPipeline then returns that draw's variant pipeline (key.nd_geom_variant =
  // variant << 4; 1 ALT, 2 NEG, 3 NC, 4 SAME = the visible module in a variant pipeline), created synchronously.
  uint8_t cxvs_ora_variant_ = 0;
  uint32_t cxvs_ora_bound_ = 0, cxvs_ora_miss_ = 0;  // variant pipelines returned / refused since the replay began
  void CxvsKeepVariants(NativeShader& shader, const std::array<std::vector<uint32_t>, 3>& keep,
                        const std::array<const char*, 3>& names, const char* visible);
  void CxvsDestroyModules();
  bool CxvsOracleSelectModule(uint8_t variant, const NativePipelineState& state,
                              std::array<VkPipelineShaderStageCreateInfo, 2>& stages, uint32_t stage_count);
  VkPipeline CxvsOraclePipeline(const NativeCommand& command, uint32_t primitive_type,
                                const NativeRenderingTarget& target, uint32_t user_pointer_stride,
                                bool primitive_restart_enable);
  void NdBdaKeepVariants(NativeShader& shader, const std::array<std::vector<uint32_t>, 2>& fixed);
  void NdBdaDestroyModules();
  void NdGeomLatch();                // from NdLatch
  void NdGeomEndFrame();             // from NdEndFrame
  void NdGeomDestroy();              // from NdDestroyObjects
  VkPipeline NdGeomDrawPipeline(const NativeCommand& command, VkPipeline base,
                                uint32_t primitive_type, const NativeRenderingTarget& target,
                                uint32_t user_pointer_stride, bool primitive_restart_enable);
  // PVAR: the C1a swap of one stage module (shared with the recipe replay); index or -1.
  int NdGeomC1aSwap(const NativeShader* shader, VkShaderModule& module) const;
  bool NdGeomSelectModules(const NativePipelineState& state,
                           std::array<VkPipelineShaderStageCreateInfo, 2>& stages,
                           uint32_t stage_count);
  // O-G oracle (O-G; quest/deferred/nd_og_oracle.inc, shared dual-record pieces
  // quest/deferred/nd_dual_record.inc): gta4_quest_nd_og_oracle N. Every N-th recorded frame
  // the eye G-buffer block (NdClassifyDraw) is recorded twice: A, today's path, into the real
  // RT0..RT2 / depth-stencil; B, the alternative (C1a variants), into eye-size scratch twins
  // seeded with the same content; a compute pass compares both bit for bit per eye. Recorder
  // thread; nd_og_ stays null until the cvar is first on; the hooks test nd_og_frame_.
  // NdOgCheck returns 1 at S / 2 at V (the caller ends the scope first).
  struct NdOgState;
  struct NdDrHooks;
  // S2 (O-CL-G, quest/ndp/ndp_g_oracle.inc): the O-G pieces factored behaviour-identically so a second oracle shares
  // them -- the twins + compare objects (NdOgTwins; NdOgState derives from it), an entry, the seed, the replay, the
  // compare dispatch and its layout restore (quest/deferred/nd_og_oracle.inc).
  struct NdOgTwins;
  struct NdOgEntry;
  struct NdOgImg;
  struct NdOgReplay;
  struct NdOgLogTo {
    const char* tag;                       // "nd-og oracle" (O-G) / "GTA4C c1g-ocl" (O-CL-G)
    void (*fn)(const std::string& line);   // NdLog (O-G) / NdpLog (O-CL-G)
  };
  std::shared_ptr<NdOgState> nd_og_;
  bool nd_og_frame_ = false;
  bool NdOgLatch();     // from NdLatch after NdGeomLatch; true: this frame needs nd_
  void NdOgEndFrame();  // from NdEndFrame
  uint32_t NdOgCheck(VkCommandBuffer command_buffer, const NativeCommand& command,
                     const NativeRenderingTarget* target, size_t command_index, bool in_scope,
                     bool diag);
  void NdOgAfterDraw(size_t command_index, size_t count, bool recorded);
  void NdOgS(VkCommandBuffer command_buffer);
  void NdOgV(VkCommandBuffer command_buffer);
  bool NdOgEnsure(NdOgTwins& o, NativeSurfaceImage* const real_rt[3], NativeSurfaceImage* real_ds,
                  const NdOgLogTo& to);
  bool NdOgEnsureCompare(NdOgTwins& o, const NdOgLogTo& to);
  const char* NdOgSeedTwins(VkCommandBuffer command_buffer, NdOgTwins& o, NativeSurfaceImage* const real_rt[3],
                            NativeSurfaceImage* real_ds, const NdOgLogTo& to);  // null: seeded; else the skip reason
  // (`vis` -- O-CL-G's per-entry occlusion queries, NdpOclGVisBegin / End inside the scope around each entry's
  // Record*; O-G passes false: og_factor_check.py proves the block with vis == false unchanged)
  NdOgReplay NdOgReplayEntries(VkCommandBuffer command_buffer, NdOgTwins& o, const std::vector<NdOgEntry>& entries,
                               uint32_t alt, bool vis = false);
  bool NdOgCompareDispatch(VkCommandBuffer command_buffer, NdOgTwins& o, NativeSurfaceImage* const real_rt[3],
                           NativeSurfaceImage* real_ds, bool left_only, uint32_t& eyes, std::string& right_note,
                           std::array<NdOgImg, 8>& imgs);  // false: a real view failed (dropped)
  void NdOgCompareRestore(VkCommandBuffer command_buffer, NdOgTwins& o, const std::array<NdOgImg, 8>& imgs,
                          bool dumping);
  void NdOgDropViews(NdOgTwins& o);
  bool NdOgAltBegin(uint32_t alt, const char** why);
  void NdOgAltEnd(uint32_t alt);
  uint64_t NdOgAltDrawn(uint32_t alt) const;
  void NdOgDropSampleViews();
  void NdOgOnSlotCompleted(uint32_t slot);  // from NdOnSlotCompleted
  void NdOgRelease();                       // from NdDestroyObjects
  void NdDrSuspendHooks(NdDrHooks& saved);  // nd_dual_record.inc: per-draw ND hooks off for a replay
  void NdDrRestoreHooks(const NdDrHooks& saved);
  // R7 v2 A-full S8 (quest/deferred/nd_af_block.inc, planning nd_af_block_plan.h): member
  // blocks on the GPU, their cache, the pre-command buffer of the frame's submission.
  // gta4_quest_nd_runs >= 1 (default 0: nd_af_block_ stays null, the hooks test one pointer /
  // bool). Recorder thread.
  struct NdAfBlockState;
  std::shared_ptr<NdAfBlockState> nd_af_block_;
  bool nd_af_block_frame_ = false;               // this recorded frame plans runs
  quest_ndp::NdpId nd_af_member_ = nullptr;  // the member RecordIndexedPrimitive notes
  bool NdAfBlockLatch();                         // from NdLatch; true: this frame needs nd_
  void NdAfBlockEndFrame();                      // from NdEndFrame
  void NdAfBlockDestroy();                       // from NdDestroyObjects
  void NdAfBlockBeforeDraw(const NativeCommand& command, const NativeRenderingTarget& target);
  void NdAfBlockQueryActive();
  void NdAfBlockNoteSources(VkCommandBuffer command_buffer, const NativeCommand& command,
                            const uint8_t* index_bytes, uint32_t index_count, uint32_t drawn_count,
                            uint32_t first_index, int32_t base_vertex, VkBuffer index_buffer,
                            VkDeviceSize index_offset, VkIndexType index_type,
                            const bool* required_streams);
  void NdAfBlockAfterDraws(const NativeCommand& command, size_t count, bool recorded);
  void NdAfBlockObserveCommand(const NativeCommand& command);
  void NdAfBlockFlush();
  bool NdAfBlockAllocate(uint64_t bytes, uint64_t& allocation);  // an arena range of a page
  bool NdAfBlockObjects();
  void NdAfBlockDestroyPage(uint64_t page_id);
  void NdAfBlockRetire(uint64_t completed, bool on);
  std::array<VkCommandBuffer, 2> NdAfBlockSubmitList(VkCommandBuffer frame_command_buffer);
  void NdAfBlockEndRun(uint8_t why);  // NdAfBlockFlush with the reason (S9 compares it)
  // quest/ndp/ndp_sh.inc; only on an S1 frame: a native draw's record view in the title-order feed (no facts-cache
  // entry, no command pointer kept), and its end; the slot's pre-command buffer made ahead.
  void NdAfBlockBeforeNative(const NativeCommand& view, const NativeRenderingTarget& target);
  void NdAfBlockAfterNative(const NativeCommand& view, bool recorded);
  const char* NdAfBlockPreCb(uint32_t slot);  // null = this slot's pool and pre-command buffer exist
  void NdAfBlockRecordDispatch(VkCommandBuffer cb, VkDeviceAddress tables_address, uint64_t jobs_offset);
  // R7 v2 A-full S9 (quest/deferred/nd_af_runs.inc, std-only nd_af_runs_plan.h): the run path in
  // shadow -- worker record windows, the recorder's run prediction, O-R, O-G alt 2 (blocks).
  // gta4_quest_nd_runs >= 1; off: one cvar test on the worker, one bool on the recorder.
  struct NdAfWorkerState;
  std::shared_ptr<NdAfWorkerState> nd_af_worker_;  // render worker thread only (owner)
  std::atomic<NdAfWorkerState*> nd_af_worker_view_{nullptr};  // published once; the recorder reads
  struct NdAfRunsState;
  std::shared_ptr<NdAfRunsState> nd_af_runs_;      // recorder thread
  bool nd_af_runs_frame_ = false;
  bool nd_af_replay_ = false;          // an O-G alt 2 replay: members draw from their blocks
  uint64_t nd_af_replay_draws_ = 0;
  void NdAfWorkerWrite(NativeCommand& command, const NativeShader* vertex_shader,
                       const NativeShader* pixel_shader);  // WriteWorkerRingConstants
  void NdAfWorkerWriteLean(NativeCommand& command);  // RenderWorkerMain, each lean expansion
  // nd_af_runs.inc NdAfCommit / NdAfRecWrite: the real writer's placement / write / stamp / commit tail shared by
  // the command writer and the native G record writer (the caller holds worker_ring_mutex_).
  void NdAfWorkerCommit(void* commit);
  void NdAfRecordWrite(void* record_write);  // the real writer's write of a native G record (quest/ndp/ndp.inc)
  void NdAfRunsLatch(bool af_block);                        // NdLatch, after NdAfBlockLatch
  void NdAfRunsBeforeDraw(const NativeCommand& command, const NativeRenderingTarget& target);
  void NdAfRunsObserved(const NativeCommand* head, uint32_t members, uint8_t why);
  bool NdAfRunsShared(const NativeCommand& command, const NativeRenderingTarget& target,
                      uint8_t* out);  // sizeof(NativeSharedConstants) bytes
  void NdAfRunsEndFrame();                                  // NdEndFrame, after NdAfBlockEndFrame
  void NdAfRunsDestroy();                                   // NdDestroyObjects
  bool NdAfRunsOgBegin(const char** why);                   // nd_og_oracle.inc alt 2
  void NdAfRunsOgEnd();
  bool NdAfRunsReplayDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                          uint32_t drawn_count);            // RecordIndexedPrimitive
  // R7 v2 A-full S10 (quest/deferred/nd_af_member.inc, std-only nd_af_member_plan.h, SPIR-V
  // nd_af_member_spv.h): member pipelines, the live run path (gta4_quest_nd_runs 2), O-VS, O-G
  // alt 3. Off: nd_af_mp_ / nd_af_fam_ stay null, the hooks test one bool. Recorder thread,
  // except NdAfKeepShader (registration) and NdAfFamilyThread.
  struct NdAfFam;
  struct NdAfFamState;
  struct NdAfMemberState;
  std::shared_ptr<NdAfFamState> nd_af_fam_;      // families + their build thread
  std::shared_ptr<NdAfMemberState> nd_af_mp_;    // pipelines, the open run, O-VS
  bool nd_af_mp_frame_ = false;    // GetOrCreateDrawPipeline notes member pipelines this frame
  bool nd_af_live_frame_ = false;  // gta4_quest_nd_runs 2 draws merged runs this frame
  bool nd_af_live_open_ = false;   // a merged run is open (the record loop top checks it)
  bool nd_af_replay3_ = false;     // an O-G alt 3 replay
  uint64_t nd_af_replay3_draws_ = 0;
  const char* nd_af_mp_reason_ = nullptr;            // GetOrCreatePipeline: why no member pipeline
  std::shared_ptr<std::atomic<int32_t>> nd_af_mp_job_;  // its background VkResult sink
  NdAfFam* nd_af_mp_family_ = nullptr;               // the family GetOrCreatePipeline builds for
  // quest/perf/k1_stats.inc: driver statistics (VK_KHR_pipeline_executable_properties) of the
  // most-drawn pipelines per pass class, gta4_quest_k1_stats N at launch. Off: k1_ stays null, the
  // hooks test one pointer.
  struct K1State;
  std::shared_ptr<K1State> k1_;
  void K1Init(const ui::vulkan::VulkanDevice* vulkan_device);  // InitializeNativeRendererObjects
  bool K1ColdCache() const;                                     // InitializeNativePipelineCache
  void K1BeginFrame();                                          // frame command buffer begun
  void K1NoteDraw(const NativeCommand& command, VkPipeline pipeline,
                  const NativeRenderingTarget& target);         // BindCommonDrawState
  void K1NoteMemberIssue(VkPipeline member, VkPipeline stock, uint32_t members,
                         bool shadow, bool refl = false);       // nd_af_member.inc merged run issue (REFL: refl)
  void K1Report();
  void NdAfKeepShader(const NativeShader& shader, const std::vector<uint32_t>& final_early,
                      const std::vector<uint32_t>& final_late);  // RegisterShader
  void NdAfFamilyThread();
  std::shared_ptr<NdAfFam> NdAfFamilyOf(const NativeCommand& command);
  void NdAfMemberDestroyModules();  // NdBdaDestroyModules
  void NdGeomNoteReason(const char* reason);  // GetOrCreatePipeline, nd_geom_override_ != 0
  void NdAfMemberLatch(bool af_block);         // NdAfRunsLatch
  void NdAfMemberPipelineNote(const NativeCommand& command, VkPipeline base, uint32_t primitive_type,
                              const NativeRenderingTarget& target, uint32_t user_pointer_stride,
                              bool primitive_restart_enable);  // GetOrCreateDrawPipeline
  bool NdAfMemberPipelineInfo(uint8_t variant, const NativePipelineState& state,
                              VkGraphicsPipelineCreateInfo& info,
                              std::array<VkPipelineShaderStageCreateInfo, 2>& stages,
                              std::vector<VkVertexInputBindingDescription>& bindings,
                              std::vector<VkVertexInputAttributeDescription>& attributes);
  uint32_t NdAfIdBindingOf(const NativePipelineState& state) const;
  bool NdAfBindWindowSet(VkCommandBuffer command_buffer, uint32_t window, uint32_t pixel_offset,
                         uint32_t shared_offset);
  // The same for any set on nd_ubo_set_layout_ (`shared_cache`: the arena buffer its binding 2 holds)
  bool NdAfBindWindowSetOn(VkCommandBuffer command_buffer, VkDescriptorSet set, VkBuffer& shared_cache,
                           uint32_t window, uint32_t pixel_offset, uint32_t shared_offset);
  bool NdAfLivePosition(const NativeCommand& command, bool replay, bool has_prev, uint64_t prev_block,
                        uint32_t prev_j, uint64_t& block, uint32_t& j, uint32_t& stream, uint8_t& cut);
  uint8_t NdAfLiveAccept(const NativeCommand& command, const NativeRenderingTarget& target,
                         uint32_t drawn_count, VkPipeline pipeline);
  bool NdAfLiveDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                    const NativeRenderingTarget& target, uint32_t drawn_count, VkPipeline pipeline,
                    VkBuffer index_buffer, VkDeviceSize index_offset,
                    VkIndexType index_type);  // RecordIndexedPrimitive
  // (true = a member the head issue already drew; the record loop skips it.)
  // (S3 P5-1: `type` = the command's type, from its side record with gta4_quest_p5 bit 2.)
  bool NdAfLiveLoopTop(VkCommandBuffer command_buffer, const NativeCommand& command, CommandType type);
  void NdAfLiveFlush(VkCommandBuffer command_buffer, bool scope = false);
  void NdAfLiveIssue(VkCommandBuffer command_buffer, uint8_t at, const NativeCommand* rebind = nullptr,
                     VkPipeline rebind_pipeline = VK_NULL_HANDLE, VkBuffer index_buffer = VK_NULL_HANDLE,
                     VkDeviceSize index_offset = 0, VkIndexType index_type = VK_INDEX_TYPE_UINT16);
  bool NdAfMemberOgBegin(const char** why);  // nd_og_oracle.inc alt 3
  void NdAfMemberOgEnd();
  bool NdAfOvsObjects();
  bool NdAfOvsModules(NdAfFam& family);
  template <typename Run, typename Segment>
  void NdAfOvsRecord(VkCommandBuffer command_buffer, const Run& run, const Segment& segment);
  void NdAfOvsCollect();
  void NdAfMemberEndFrame();  // NdAfRunsEndFrame
  void NdAfMemberDestroy();   // NdAfRunsDestroy
  // R7 v2 A-full (quest/deferred/nd_af_member.inc, nd_af_lean.inc;
  // gta4_quest_nd_runs_lean bit 16): an expected live-run member defers its binds
  // (RecordIndexedPrimitive scope), a cut one gets them emitted (NdAfLiveIssue).
  bool NdAfLeanBegin(const NativeCommand& command);
  void NdAfLeanEnd();
  uint32_t NdAfLeanReemit(VkCommandBuffer command_buffer, VkPipeline pipeline, VkPipelineLayout layout,
                          VkDescriptorSet set, const std::array<uint32_t, 3>& offsets, VkBuffer index_buffer,
                          VkDeviceSize index_offset, VkIndexType index_type);
  // R7 v2 A-full (quest/deferred/nd_af_head.inc, std-only nd_af_head.h; gta4_quest_nd_runs_lean
  // bit 64): the head issue -- members proven and drawn at the run head, skipped at the record
  // loop's top (NdAfLiveLoopTop).
  bool NdAfHeadIssue(VkCommandBuffer command_buffer, const NativeCommand& head,
                     const NativeRenderingTarget& target, VkPipeline pipeline);  // NdAfLiveDraw
  uint8_t NdAfHeadProve(const NativeCommand& command, const NativeCommand& head,
                        const NativeRenderingTarget& target, VkPipeline pipeline);
  // NdAfHeadProve's checks, also for a G native's view and the CPU twin's dry mirror side.
  uint8_t NdAfHeadProveImpl(const NativeCommand& command, const NativeCommand& head,
                            const NativeRenderingTarget& target, VkPipeline pipeline, NdAfProveCtx* ctx);
  bool NdAfHeadSkip(const NativeCommand& command, CommandType type);  // NdAfLiveLoopTop
  // quest/deferred/nd_af_shadow.inc, std-only nd_af_shadow_plan.h; gta4_quest_nd_sh bit 8, default 0:
  // the mono shared sun-shadow scope admitted to the A-full live runs (shadowzdir families without PS,
  // compact blocks, head issue) and the O-SH oracle (gta4_quest_sh_oracle: the atlas window recorded
  // twice, depth + stencil compared).
  // Off: NdAfRunClass = NdClassifyDraw + one bool, the hooks test nd_sh_frame_.
  struct NdAfShState;
  std::shared_ptr<NdAfShState> nd_af_sh_;
  bool nd_af_sh_admit_ = false;  // this frame admits the shadow scope (NdAfShFrame)
  bool nd_sh_frame_ = false;     // this frame is an O-SH sample frame (NdAfShFrame)
  void NdAfShLatch();            // NdAfRunsLatch, every frame
  void NdAfShFrame(bool skip_shadows, bool shadows_off, uint32_t shadow_min_indices, bool diagnostic_frame);  // RecordNativeFrame
  void NdAfShEndFrame();         // NdAfRunsEndFrame
  uint8_t NdAfRunClass(const NativeCommand& command, const NativeRenderingTarget& target, bool count = false);  // feed (count) / look-ahead
  bool NdAfShSpan(const NativePipelineState& state, uint32_t stream, uint32_t& off, uint32_t& span);  // true: compact
  // NdAfShSpan's computation, uncached (no nd_af_sh_ side effect).
  static bool NdAfShSpanCompute(const NativePipelineState& state, uint32_t stream, uint32_t& off, uint32_t& span);
  bool NdAfShStrideOk(const NativePipelineState& state, uint32_t stream, uint32_t block_stride);
  bool NdAfShPipelineSpan(const NativePipelineState& state, std::vector<VkVertexInputBindingDescription>& bindings,
                          std::vector<VkVertexInputAttributeDescription>& attributes);  // NdAfMemberPipelineInfo
  uint64_t NdAfShBudgetLeft(uint64_t global_left);  // NdAfBlockFlush
  void NdAfShNoteBuilt(uint64_t bytes, uint32_t members, uint32_t old_members);
  bool NdAfShOpenOk();          // NdAfLiveDraw (a shadow run's open)
  uint32_t NdAfShNegLive();     // NdAfLiveIssue (O-SH negative control of path A)
  void NdAfShNoteNegSegment();
  void NdAfShNoteIssue(uint8_t at, uint64_t members, uint32_t segments);
  void NdAfShNoteDiag(uint8_t kind, uint8_t why);  // af-sh fam= / link= / stop= / open= (nd_af_shadow.inc)
  uint32_t NdShCheck(const NativeCommand& command, const NativeRenderingTarget* target, size_t command_index,
                     bool diag);  // record loop: 1 S, 2 V (the caller ends the scope first)
  void NdShAfterDraw(size_t command_index, size_t count, bool recorded);
  void NdShNoteSkipped(size_t index);  // NdAfHeadSkip
  void NdShS(VkCommandBuffer command_buffer);
  void NdShV(VkCommandBuffer command_buffer);
  bool NdShEnsure();
  bool NdShEnsureCompare();
  void NdShOnSlotCompleted(uint32_t slot);  // NdOnSlotCompleted
  void NdShRelease();                       // NdDestroyObjects
  // REFL (quest/deferred/nd_af_refl.inc, std-only nd_af_refl_plan.h;
  // gta4_quest_nd_refl bits 1 water / 2 environment, default 0): the mono shared reflection captures admitted
  // to the A-full live runs (head issue, whole-vertex blocks) and the O-RF oracle (gta4_quest_refl_oracle:
  // one capture recorded twice, colour + depth + stencil compared). Off: NdAfRunClass tests one more bool,
  // the hooks test nd_rf_frame_.
  struct NdAfRfState;
  std::shared_ptr<NdAfRfState> nd_af_rf_;
  bool nd_af_rf_admit_ = false;     // this frame admits a reflection scope (NdAfRfFrame)
  uint32_t nd_af_rf_families_ = 0;  // its admitted families (nd_af_refl_plan.h kNdRfBit*)
  bool nd_rf_frame_ = false;        // this frame is an O-RF sample frame (NdAfRfFrame)
  void NdAfRfLatch();               // NdAfRunsLatch, every frame
  void NdAfRfFrame(bool skip_water, bool water_off, uint32_t water_min_indices, bool skip_env, bool env_off,
                   bool diagnostic_frame);  // RecordNativeFrame (after NdAfShFrame)
  void NdAfRfEndFrame();            // NdAfRunsEndFrame
  uint8_t NdAfRfRunClass(const NativeCommand& command, const NativeRenderingTarget& target, bool count);  // NdAfRunClass
  uint32_t NdAfRfFamilyMask();      // NdAfLiveAccept
  uint64_t NdAfRfBudgetLeft(uint64_t global_left);  // NdAfBlockFlush
  void NdAfRfNoteBuilt(uint64_t bytes, uint32_t members, uint32_t old_members, uint64_t new_block);
  bool NdAfRfOpenOk();              // NdAfLiveDraw (a reflection run's open)
  uint32_t NdAfRfNegLive();         // NdAfLiveIssue (O-RF negative control of path A)
  void NdAfRfNoteNegSegment();
  void NdAfRfNoteIssue(uint8_t at, uint64_t members, uint32_t segments);
  void NdAfRfNoteDiag(uint8_t kind, uint8_t why);  // af-refl fam= / link= / stop= / open=
  uint32_t NdRfCheck(const NativeCommand& command, const NativeRenderingTarget* target, size_t command_index,
                     bool diag);  // record loop: 1 S, 2 V (the caller ends the scope first)
  void NdRfAfterDraw(size_t command_index, size_t count, bool recorded);
  void NdRfNoteSkipped(size_t index);  // NdAfHeadSkip
  void NdRfS(VkCommandBuffer command_buffer);
  void NdRfV(VkCommandBuffer command_buffer);
  bool NdRfEnsure();
  bool NdRfEnsureCompare();
  void NdRfOnSlotCompleted(uint32_t slot);  // NdOnSlotCompleted
  void NdRfRelease();                       // NdDestroyObjects

  // R1 capture (quest/deferred/nd_capture.inc): gta4_quest_nd_light. Recorder thread
  // (NdLight* except the producer); nd_light_ stays null until the cvar is first on.
  // The per-draw hooks are one bool test while it is off.
  struct NdLightState;
  std::shared_ptr<NdLightState> nd_light_;
  bool nd_light_frame_ = false;      // this recorded frame captures light-role draws
  // Title thread only (producer, under command_capture_mutex_): the list
  // snapshot of the current producer frame.
  std::shared_ptr<const ::quest_nd::NdGuestListSnapshot> nd_producer_list_;
  uint32_t nd_producer_frame_ = 0, nd_producer_seq_ = 0;
  void NdLightLatch();
  void NdLightEndFrame();
  void NdLightCaptureProducer(NativeCommand& command);
  void NdLightObserveCommand(const NativeCommand& command, size_t command_index);
  void NdLightCaptureBind(const NativeCommand& command, const NativeRenderingTarget& target,
                          uint64_t vs_bank, uint64_t ps_bank, uint64_t shared,
                          const uint8_t* vs_guest, const uint8_t* ps_guest,   // guest order, or null
                          const uint8_t* vs_host, const uint8_t* ps_host,     // host order fallback, or null
                          const float viewport[4], uint32_t logical_width, uint32_t logical_height,
                          uint32_t width, uint32_t height, uint32_t rt0_color_info, bool rt0_enabled,
                          const VkViewport& vk_viewport, bool viewport_empty, uint32_t samples,
                          const uint32_t* sampler_lod_bias_bits, bool ring_constants);
  void NdLightAfterDraws(const NativeCommand& command, const NativeRenderingTarget& target,
                         size_t command_index, size_t count, bool recorded);
  void NdLightCaptureTextures(const NativeCommand& command, const uint32_t* sampler_lod_bias_bits,
                              ::quest_nd::NdDrawCapture& capture);
  void NdLightLog(bool final_flush);
  // For C: the frame being recorded (null unless nd_light_frame_). Valid until this
  // slot's next NdLightLatch; C copies what it keeps past NdOvRecord.
  const ::quest_nd::NdFrameSlot* NdLightFrameSlot() const;

  // R1 O-V validator (quest/deferred/nd_validate.inc): gta4_quest_nd_validate_*. Recorder thread
  // only. nd_ov_ stays null until the first validated frame.
  struct NdOvState;
  std::shared_ptr<NdOvState> nd_ov_;
  bool nd_ov_frame_ = false;   // this recorded frame takes an O-V sample
  void NdOvLatch();            // from NdLatch after NdLightLatch
  void NdOvEndFrame();         // from NdEndFrame
  void NdOvOnSlotCompleted(uint32_t slot);  // from NdOnSlotCompleted (after the slot fence)
  void NdOvDestroyObjects();   // from NdDestroyObjects
  // Decide what is due before `command` (S0, S1, B_k, A_k copies, V); 0 = nothing.
  // May read quest_stereo::NdScopeInfo(command_buffer) while the light scope is open.
  uint32_t NdOvCheck(VkCommandBuffer command_buffer, const NativeCommand& command,
                     const NativeRenderingTarget& target, size_t command_index, bool draw);
  // Record what NdOvCheck returned (the caller has ended the scope).
  void NdOvRecord(VkCommandBuffer command_buffer, const NativeCommand& command,
                  const NativeRenderingTarget& target, size_t command_index, uint32_t due);
  // nd_validate.inc internals.
  bool NdOvEnsureObjects();
  bool NdOvEnsureBuffer(uint64_t bytes);
  bool NdOvSurfaceAlive(const NativeSurfaceImage* surface) const;
  bool NdOvCopyWindow(VkCommandBuffer command_buffer, uint32_t region, bool stencil);
  void NdOvFinishSample(VkCommandBuffer command_buffer, size_t command_index);
  void NdOvSkip(const char* reason, const char* part);
  void NdOvReadback(bool summary_only = false);

  // R2 "L-a" (code in quest/deferred/nd_la.inc): gta4_quest_nd_marks /
  // gta4_quest_nd_light_earlyout*, all off by default. Recorder thread (NdLaRegisterShader /
  // the module store: any thread, own mutex). nd_la_ stays null until a cvar is first on; the
  // hooks test nd_la_frame_ / nd_eo_frame_ (marks) and the nd_la_contrib_ pointer (the
  // admitted contribution's pipeline and after-draw).
  struct NdLaState;
  std::shared_ptr<NdLaState> nd_la_;
  bool nd_la_frame_ = false;       // marks of admitted families are dropped this frame
  bool nd_eo_frame_ = false;       // the contribution early-out is on this frame
  bool nd_la_nostencil_ = false;   // nd_la_contrib_ is drawn without the stencil test
  const NativeCommand* nd_la_contrib_ = nullptr;  // the admitted contribution (until its draw)
  VkPipeline nd_la_pipeline_ = VK_NULL_HANDLE;    // its pipeline, built at the mark
  uint8_t nd_variant_override_ = 0;  // GetOrCreatePipeline: key.nd_light_variant (NdLaPipeline only)
  void NdLaLatch();                // from RecordNativeFrame after NdLatch
  void NdLaEndFrame();             // RecordNativeFrame exit
  void NdLaLog(bool final_flush);
  // A mark about to be recorded (IsLocalStencilSetup), inside the borrowed HDR scope when
  // in_scope; true = do not record it (its contribution is drawn without the stencil test).
  bool NdLaDropMark(const NativeCommand& mark, size_t command_index,
                    const NativeRenderingTarget& target, bool in_scope, bool diag);
  bool NdLaSamplersOk(const NativeCommand& command, uint8_t family);
  VkPipeline NdLaPipeline(const NativeCommand& command, uint32_t primitive_type,
                          const NativeRenderingTarget& target, uint32_t user_pointer_stride,
                          bool primitive_restart_enable);
  VkPipeline NdLaContributionPipeline(const NativeCommand& command, uint32_t primitive_type,
                                      const NativeRenderingTarget& target,
                                      uint32_t user_pointer_stride, bool primitive_restart_enable);
  void NdLaAfterDraw(const NativeCommand& command, bool recorded);
  void NdLaRegisterShader(const NativeShader* shader, uint64_t hash,
                          const std::vector<uint32_t>& stock_early,
                          const std::vector<uint32_t>& stock_late,
                          const std::vector<uint32_t>& override_early,
                          const std::vector<uint32_t>& override_late);
  VkShaderModule NdLaEarlyOutModule(const NativeShader* shader, uint8_t variant, uint32_t index,
                                    bool stencil_writes);
  void NdLaDestroyModules();
  // nd_capture.inc: a dropped mark (counted; its occurrence pairs the contribution).
  void NdLightMarkDropped(const NativeCommand& mark, size_t command_index);
  // O0(c)/(d) oracle (gta4_quest_nd_la_oracle): on an oracle frame the visible block is
  // the reference; NdLaOracleCheck returns 1 at S1 / 2 at V (the caller ends the scope and
  // calls NdLaOracleS1 / NdLaOracleV), the comparison runs after the slot fence.
  bool nd_la_oracle_frame_ = false;
  uint32_t NdLaOracleCheck(const NativeCommand& command, const NativeRenderingTarget* target,
                           size_t command_index, bool in_scope, bool diag);
  bool NdLaOracleEnsure();
  void NdLaOracleS1(VkCommandBuffer command_buffer);
  void NdLaOracleV(VkCommandBuffer command_buffer);
  void NdLaOracleOnSlotCompleted(uint32_t slot);
  void NdLaOracleDestroy();
  void NdLaOracleRelease();

  // code in quest/deferred/nd_r3.inc: gta4_quest_nd_loads (& 4 = M1), gta4_quest_nd_r3_dryrun,
  // gta4_quest_nd_r3_oracle; all off by default. Recorder thread. nd_r3_ stays null until a cvar
  // is first on; the hooks test nd_r3_m1_ (bit 0 M1 live, bit 1 dry-run counting), nd_r3_dry_
  // and nd_r3_oracle_frame_.
  struct NdR3State;
  std::shared_ptr<NdR3State> nd_r3_;
  uint8_t nd_r3_m1_ = 0;
  bool nd_r3_dry_ = false;
  bool nd_r3_oracle_frame_ = false;
  void NdR3Latch(uint32_t submitted_frame);  // from RecordNativeFrame after NdLaLatch
  void NdR3EndFrame();                       // RecordNativeFrame exit
  void NdR3Log(bool final_flush);
  // M1 predicate ( "NdColorlessStencil"); dry-run: S1-like draws are classified.
  bool NdR3S1(const NativeCommand& command, const NativeRenderingTarget& target, bool rendering);
  void NdR3CountS1(uint32_t fail);
  void NdR3M1Applied(size_t command_index);
  void NdR3LogPs41(const NativeCommand& command, const NativeRenderingTarget& target);
  // R3 X2 / X3 (C3) dry-run.
  void NdR3NoteResolveClear(const NativeSurfaceImage& surface, const uint32_t bits[4], bool full,
                            size_t command_index);
  void NdR3NoteExplicitClear(const NativeSurfaceImage& surface, const ClearCommand& clear,
                             const NativeRenderingTarget& target, uint32_t index,
                             size_t command_index);
  void NdR3NoteClear(const NativeSurfaceImage& surface, uint8_t kind, const uint32_t bits[4],
                     bool full, size_t command_index);
  void NdR3C3Slot(const NativeRenderingTarget& target, uint32_t index,
                  const NativeSurfaceImage* surface, VkAttachmentLoadOp load);
  void NdR3MaterializeReject(const NativePlacementOwner* owner, const NativeSurfaceImage& destination,
                             const SurfaceDescriptor& descriptor, const NativeRenderingTarget& target,
                             uint32_t submitted_frame, size_t command_index, bool record_found,
                             uint64_t record_serial, bool quiet);
  // O-M1 macro-oracle: NdR3OracleCheck returns 1 at S / 2 at V (the caller ends the scope and calls NdR3OracleS /
  // NdR3OracleV); the comparison runs after the slot fence.
  // (cx = gta4_quest_cxmark_oracle control of a cxmark mark - 1 own scope, 2 merged target, 3 skipped; 0 = M1)
  void NdR3OracleNoteS1(size_t command_index, const NativeRenderingTarget& target, uint32_t cx = 0);
  uint32_t NdR3OracleCheck(VkCommandBuffer command_buffer, const NativeCommand& command,
                           const NativeRenderingTarget* target, size_t command_index,
                           bool in_scope, bool diag);
  void NdR3OracleAfterDraw(size_t command_index, size_t count, bool recorded);
  bool NdR3OracleEnsure(uint32_t eyes);
  uint32_t NdR3OracleEyes() const;
  void NdR3OracleS(VkCommandBuffer command_buffer);
  void NdR3OracleV(VkCommandBuffer command_buffer);
  void NdR3OracleOnSlotCompleted(uint32_t slot);
  void NdR3OracleDestroy();
  void NdR3Release();

  // R3 W1 + R3 D1a + the chain planner / debt (a) (code and proofs in
  // quest/deferred/nd_r3_plan.inc, nd_r3_plan_logic.h). gta4_quest_nd_loads & 8 (W1),
  // gta4_quest_nd_chain & 1 (D1); off by default. Recorder thread. nd_r3_plan_ stays null until a
  // cvar is first on; the hooks test nd_r3_w1_ (W1 live this frame), nd_r3_plan_hot_ (D1 planned
  // this frame or debt (a) open), nd_r3_plan_v_ (the D1 micro-oracle's V is due after this
  // command index) and g_nd_r3_debts.open.
  struct NdR3PlanState;
  std::shared_ptr<NdR3PlanState> nd_r3_plan_;
  bool nd_r3_w1_ = false;
  bool nd_r3_plan_hot_ = false;
  size_t nd_r3_plan_v_ = SIZE_MAX;
  void NdR3PlanPrepare(uint32_t submitted_frame);  // top of PrepareFrameTextures
  void NdR3PlanFrame(VkCommandBuffer command_buffer, uint32_t submitted_frame, bool diag);
  void NdR3PlanEndFrame();
  void NdR3PlanLog(bool final_flush);
  // Debt (a): payer (NdR3DebtSet / NdR3PayDebts) and the observer hooks.
  static bool NdR3D1Payer(void* context, void* command_buffer, uint32_t debt, uint32_t reason);
  bool NdR3PayD529(VkCommandBuffer command_buffer, uint32_t reason);
  bool NdR3PayD1Debt(VkCommandBuffer command_buffer, uint32_t reason);
  void NdR3DebtTouch(VkCommandBuffer command_buffer, const void* object, uint32_t reason);
  void NdR3DebtForget(const void* object);
  bool NdR3DebtSettleAt(VkCommandBuffer command_buffer, const NativeSurfaceImage& surface,
                        const VkRenderingInfo& info);
  void NdR3DebtScope(VkCommandBuffer command_buffer, NativeRenderingTarget& target,
                     const VkRenderingInfo& info);
  void NdR3DebtClearScope(VkCommandBuffer command_buffer, NativeSurfaceImage& surface,
                          const VkRenderingInfo& info);
  // D1a: P4 left out (RecordResolveClears), ps41 without depth-stencil (main loop).
  bool NdR3D1Defer(VkCommandBuffer command_buffer, const NativeCommand& command,
                   NativeSurfaceImage& surface, const VkRenderingInfo& info, bool explicit_clear,
                   const VkClearDepthStencilValue& value, size_t command_index,
                   uint32_t submitted_frame);
  // Substituted = the recorded draw is not ps41's own (variant / per-draw probe); joins_open =
  // ps41 joins the open scope (no scope of its own) - D2's ownership facts.
  uint32_t NdR3D1Ps41(VkCommandBuffer command_buffer, const NativeCommand& command,
                      NativeRenderingTarget& target, size_t command_index, bool rendering,
                      bool diag, bool substituted, bool joins_open, uint32_t submitted_frame);
  // W1: arm the stereo layer's eye-window clamp of a depth kCopy, read its outcome, history.
  bool NdR3W1Arm(VkCommandBuffer command_buffer, const NativeSurfaceImage& source,
                 const NativeTextureImage& destination, bool full);
  uint32_t NdR3W1Copied(VkCommandBuffer command_buffer);
  void NdR3W1After(VkCommandBuffer command_buffer, NativeSurfaceImage& source,
                   NativeTextureImage& destination, uint32_t outcome,
                   VkImageAspectFlags copied_aspects);
  // Micro-oracles (gta4_quest_nd_r3_micro_oracle).
  bool NdR3PlanOracleBuffer(VkDeviceSize bytes);
  void NdR3PlanReadback(VkCommandBuffer command_buffer, VkImage a, VkImageLayout a_layout,
                        VkImageAspectFlags a_all, VkImage b, VkImageLayout b_layout,
                        VkImageAspectFlags b_all, uint32_t item, uint32_t width, uint32_t height,
                        const VkImageAspectFlags* aspects, const uint32_t* texels, uint32_t count);
  void NdR3W1OracleSample(VkCommandBuffer command_buffer, NativeSurfaceImage& source,
                          NativeTextureImage& destination, VkImageAspectFlags copied_aspects);
  void NdR3D1OracleS(VkCommandBuffer command_buffer);
  void NdR3D1OracleV(VkCommandBuffer command_buffer);
  void NdR3PlanOnSlotCompleted(uint32_t slot);
  void NdR3PlanRelease();

  // quest/deferred/nd_r3_chain.inc: D2 (805 = views of G), D3 (depth handoff = first draw of
  // P11), D4 (807 = RT0); gta4_quest_nd_chain bits 2 / 4 / 8, default 0. nd_r3_chain_ stays
  // null until the cvar is first on; the record hooks test nd_r3_chain_frame_ (bit 1 D2, 2
  // D3, 4 D4 planned this frame, 8 debt (e) awaits its discharge scope), the prepare walk
  // nd_r3_chain_walk_; cross-frame debts live in g_nd_r3_debts (nd_r3_common.h).
  struct NdR3ChainState;
  struct NdR3ChainAccess;
  struct NdR3RcArgs;
  std::shared_ptr<NdR3ChainState> nd_r3_chain_;
  uint8_t nd_r3_chain_frame_ = 0;
  bool nd_r3_chain_walk_ = false;
  bool nd_r3_chain_recording_ = false;  // between NdR3ChainFrameStart and NdR3ChainEndFrame
  void NdR3ChainPlanFrame(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame);
  bool NdR3ChainWalk(const NativeCommand& command);
  bool NdR3ChainUnrename(const NativeTextureImage* texture, VkImageView view, bool observe);
  void NdR3ChainFrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame);
  bool NdR3ChainDue(const NativeCommand* command) const;
  bool NdR3ChainDuePure(const NativeCommand* command) const;  // S2 (nd_due_pure.h): no state written
  inline bool NdR3ChainDueFast(const NativeCommand* command) const;  // B1 D2-2b (gta4_quest_nd_hooks 4)
  void NdR3ChainBeforeCommand(VkCommandBuffer command_buffer, const NativeCommand* command);
  void NdR3ChainAfterResolve(VkCommandBuffer command_buffer, const NativeCommand& command,
                             bool recorded, uint32_t submitted_frame);
  void NdR3ChainEndFrame(VkCommandBuffer command_buffer);
  bool NdR3ChainPay(VkCommandBuffer command_buffer, uint32_t debt, uint32_t reason);
  static bool NdR3ChainPayThunk(void* context, void* command_buffer, uint32_t debt, uint32_t reason);
  void NdR3ChainCompare(VkCommandBuffer command_buffer, uint32_t item, VkImage a,
                        VkImageLayout layout_a, VkImage b, VkImageLayout layout_b,
                        VkImageAspectFlags aspects, uint32_t width, uint32_t height,
                        const VkRect2D* win, const uint8_t* constant = nullptr);
  void NdR3ChainOnSlotCompleted(uint32_t slot);
  void NdR3ChainRelease();
  bool NdR3D2AtResolve(VkCommandBuffer command_buffer, const NativeCommand& command,
                       NativeSurfaceImage& source, NativeTextureImage& destination, bool full);
  VkImageView NdR3D2SampledView(VkCommandBuffer command_buffer, NativeTextureImage& texture,
                                VkImageView view, bool stencil, NativeSurfaceImage** g);
  // G back to SHADER_READ_ONLY inside D2's window after ps41's transparent scope (nd_r3_plan.inc
  // NdR3DebtScope). True: a barrier was recorded.
  bool NdR3D2RestoreG(VkCommandBuffer command_buffer);
  // D2 is live this frame and its window is open (between its resolve X and its end E).
  bool NdR3D2InWindow() const;
  bool NdR3D4AtResolve(VkCommandBuffer command_buffer, const NativeCommand& command,
                       NativeSurfaceImage& source, NativeTextureImage& destination,
                       const NdR3RcArgs& args, bool plain);
  VkPipeline NdR3D3Pipeline(VkFormat color, VkFormat depth, VkSampleCountFlagBits samples);
  bool NdR3D3Defer(VkCommandBuffer command_buffer, const NativeCommand& command,
                   NativeSurfaceImage& destination, VkDescriptorSet set, uint32_t float24);
  void NdR3D3AfterOldHandoff(VkCommandBuffer command_buffer, NativeSurfaceImage& destination);
  bool NdR3D3AtScopeBegin(VkCommandBuffer command_buffer, const NativeCommand* command,
                          const NativeRenderingTarget& target, VkRenderingAttachmentInfo& depth,
                          VkRenderingAttachmentInfo& stencil, const VkRenderingInfo& info,
                          bool plain);
  void NdR3D3Draw(VkCommandBuffer command_buffer);
  void NdR3D3Flush(VkCommandBuffer command_buffer);
  // R3c (nd_r3_chain.inc): D4 follows I0 through the resolve swaps; P7's clear of I0 is
  // deferred (debt (e): RecordResolveClears NdR3D4DeferClear, scope begin NdR3DebtEScope).
  bool NdR3D4Holder(VkImage image, NativeSurfaceImage** surface, NativeTextureImage** texture);
  void NdR3D4Compare(VkCommandBuffer command_buffer, bool neg = false);  // (S9: neg = control)
  bool NdR3D4DeferClear(VkCommandBuffer command_buffer, const NativeCommand& command,
                        NativeSurfaceImage& surface, const uint32_t clear_color_bits[4],
                        bool full_rectangle, bool explicit_clear);
  uint32_t NdR3DebtEScope(VkCommandBuffer command_buffer, NativeRenderingTarget& target,
                          const VkRenderingInfo& info, VkRenderingAttachmentInfo* colors);
  void NdR3DebtETouch(VkCommandBuffer command_buffer, const void* object);
  void NdR3DebtEForget(const void* object);

  // R4.X probes (quest/deferred/nd_r4.inc, std-only decisions nd_r4_plan_logic.h):
  // gta4_quest_nd_ps41 (1 R4, 0x10 P4 as R3 debt (a), 0x100 dry-run / probes),
  // gta4_quest_nd_r4_oracle / _items / _oracle_alt; all off by default. Recorder thread (the plan
  // in PrepareFrameTextures). nd_r4_ stays null until the cvar is first on; the record hooks test
  // nd_r4_frame_ (1 R4 live this frame, 2 dry-run / probes); nd_r4_owns_p4_ lifts R3 D1's
  // foveation refusal of P4 (nd_r3_plan.inc NdR3D1Defer).
  struct NdR4State;
  std::shared_ptr<NdR4State> nd_r4_;
  uint8_t nd_r4_frame_ = 0;
  bool nd_r4_owns_p4_ = false;
  // R4: the ps41 command while ps41' is re-recorded into P11 (or its shared block compared);
  // GetOrCreateDrawPipeline / BuildSharedConstantKey test it against &command. Null otherwise.
  const NativeCommand* nd_r4_cmd_ = nullptr;
  // 0x20 (ps41 not recorded, composite mode 4): true while the watch of 812's readers runs - from a
  // nops41 frame's 812 to its end, and in the next frame up to its first resolve into T (nd_r4.inc);
  // BuildSharedConstantKey -> NdR4CompositeKey, R113R8Gather -> NdR4CompositeMemoBit, RecordResolve ->
  // NdR4AtResolve test it.
  bool nd_r4_comp4_ = false;
  bool NdR4SamplesT(const NativeCommand& command) const;
  void NdR4CompositeKey(const NativeCommand& command, NativeSharedConstantSemanticKey& shared_key,
                        bool observe);
  uint32_t NdR4CompositeMemoBit(const NativeCommand& command) const;
  void NdR4PlanPrepare(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame);
  // The planner's access and its per-command builder (nd_r4.inc; B: also over NdCmdLite records).
  struct NdR4Access;
  template <typename Out>
  void NdR4BuildOne(const NativeCommand& c, Out& out) const;
  void NdR4PlanCommit(uint32_t submitted_frame);
  void NdR4FrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame);
  void NdR4FrameExit();
  void NdR4EndFrame(VkCommandBuffer command_buffer);
  void NdR4Log(bool final_flush);
  bool NdR4Due(const NativeCommand* command, size_t command_index);
  bool NdR4DuePure(const NativeCommand* command, size_t command_index) const;  // No state written
  void NdR4BeforeCommand(VkCommandBuffer command_buffer, const NativeCommand* command,
                         size_t command_index);
  bool NdR4AtDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                  const NativeRenderingTarget& target, size_t command_index, bool rendering,
                  bool diag, uint32_t submitted_frame);
  bool NdR4RecordPs41(VkCommandBuffer command_buffer, VkImageView colour, VkFormat format,
                      bool* treat_same);
  void NdR4F1(VkCommandBuffer command_buffer, NativeSurfaceImage* s12);
  bool NdR4F0(VkCommandBuffer command_buffer);
  bool NdR4AtResolveClear(VkCommandBuffer command_buffer, const NativeCommand& command,
                          NativeSurfaceImage& surface, const ResolveCommand& resolve,
                          bool explicit_clear, VkAttachmentLoadOp load, bool full,
                          uint32_t submitted_frame);
  void NdR4AtResolve(VkCommandBuffer command_buffer, const NativeCommand& command);
  bool NdR4PayP7(VkCommandBuffer command_buffer, uint32_t point);
  void NdR4NoteSwap(const NativeCommand& command, bool content_ready,
                    const NativeSurfaceImage* owner, const NativeSurfaceImage* surface);
  bool NdR4Mat812(VkCommandBuffer command_buffer, const NativePlacementOwner& owner,
                  NativeSurfaceImage& destination, const GuestSurfaceView& destination_view);
  bool NdR4OracleBuffer(VkDeviceSize bytes);
  bool NdR4OracleBegin(uint32_t item, uint32_t width, uint32_t height, const VkRect2D* areas,
                       bool foveated);
  void NdR4OracleCopy(VkCommandBuffer command_buffer, VkImage image, VkImageLayout layout);
  void NdR4OracleCommit(VkCommandBuffer command_buffer);
  void NdR4O1Reference(VkCommandBuffer command_buffer, const NativeCommand& command,
                       const NativeRenderingTarget& target);
  void NdR4O3(VkCommandBuffer command_buffer, NativeSurfaceImage& s12);
  void NdR4X10Seed(VkCommandBuffer command_buffer, const NativeCommand& command);
  void NdR4OnSlotCompleted(uint32_t slot);
  void NdR4Release();
  void NdR4RegisterShader(const NativeShader* shader, uint64_t hash,
                          const std::vector<uint32_t>& stock_early,
                          const std::vector<uint32_t>& stock_late,
                          const std::vector<uint32_t>& override_early,
                          const std::vector<uint32_t>& override_late);
  VkShaderModule NdR4RelocModule(const NativeShader* shader, uint8_t variant, uint32_t index);
  void NdR4DestroyModules();
  VkPipeline NdR4Ps41Pipeline(const NativeCommand& command, uint32_t primitive_type,
                              const NativeRenderingTarget& target, uint32_t user_pointer_stride,
                              bool primitive_restart_enable);
  void NdR4SharedKey(const NativeCommand& command, NativeSharedConstantSemanticKey& shared_key);
  bool NdR4SharedBytes(const NativeCommand& command, const NativeRenderingTarget& target,
                       bool relocated, uint8_t* out);
  bool NdR4AtScopeBegin(VkCommandBuffer command_buffer, const NativeCommand* command,
                        const NativeRenderingTarget& target, const VkRenderingInfo& info,
                        bool plain);
  void NdR4Ps41Draw(VkCommandBuffer command_buffer);
  // R4 (gta4_quest_nd_ps41 & 4): the C <-> S rename (E1 at the first S2 command, E2 at ps31).
  void NdR4RenameE1(VkCommandBuffer command_buffer);
  void NdR4RenameE2(VkCommandBuffer command_buffer, const NativeCommand& command);
  // R3 D2 at VRS >= 2x2 (nd_r3_chain.inc d1_trusted): R4 + 0x10 predicted to own P4 this frame.
  bool NdR4PredictsP4() const;
  // R4 + 0x10 with D1 asked for (cvars only): D2 owns D1's drops.
  bool NdR4WantsP4() const;

  // R9 game-side probes (quest/deferred/nd_gmem_probe.inc, std-only logic nd_gmem_probe_logic.h):
  // gta4_quest_nd_gmem_probe (bit mask, hot reload, default 0 = nothing runs). nd_gm_ stays null
  // until the cvar is first on; the record hooks test nd_gm_frame_ (this frame's bits, 0 when the
  // frame was not planned).
  // NdGmImageUsage: INPUT_ATTACHMENT_BIT of gta4_quest_nd_gmem_flags 0x8 (launch) for role images.
  struct NdGmState;
  std::shared_ptr<NdGmState> nd_gm_;
  uint32_t nd_gm_frame_ = 0;
  void NdGmPlan(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame);
  void NdGmFrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame);
  void NdGmAtCommand(const NativeCommand* command);
  void NdGmAtDraw(const NativeCommand& command, const NativeRenderingTarget& target);
  void NdGmEndFrame();
  void NdGmLog();
  void NdGmSamplerCensus(const NativeCommand& command, uint32_t g_mask);
  void NdGmXs0(const std::vector<NativeCommand*>& commands);
  bool NdGmXs0Scratch(uint32_t variant, uint32_t stage, const NativeTextureImage& texture,
                      uint32_t* index);
  void NdGmXuNote(const char* role, VkImage image, VkFormat format, VkImageUsageFlags usage,
                  uint32_t width, uint32_t height, VkDeviceSize allocation_size);
  VkImageUsageFlags NdGmImageUsage(const VkImageCreateInfo& info, bool candidate) const;
  void NdGmRelease();
  // quest/deferred/nd_gmem_plan.inc: cvars gta4_quest_nd_gmem (P-H scopes as RP2 in the stereo layer)
  // and the O-GM oracle; nd_g91_ stays null until one of them is first on; nd_g91_book_: the
  // bookkeeping hash hooks are live this frame.
  struct NdG91State;
  std::shared_ptr<NdG91State> nd_g91_;
  bool nd_g91_book_ = false;
  void NdG91FrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame);
  void NdG91EndFrame();
  void NdG91Log();
  void NdG91Book(uint32_t kind, uint64_t key, uint32_t arg, uint32_t aspects, uint64_t serial);
  // R9-N: the abstract commands of a frame (nd_gmem_probe.inc; also the fog plan's input). (A template:
  // NdGmCmd is declared by nd_gmem_probe_logic.h, included by the .cpp after this header.)
  template <typename Cmd>
  void NdGmBuildCmds(const std::vector<NativeCommand*>& commands, std::vector<Cmd>& cmds);
  template <typename Cmd>
  void NdGmBuildOne(const NativeCommand& c, Cmd& out) const;  // one command of NdGmBuildCmds
  // quest/deferred/nd_fog.inc, std-only logic nd_fog_logic.h: gta4_quest_nd_fog (S2 813 -> 823 as an image swap,
  // the fog's 823 tap POINT and its x2 + sanitize folded into the fog module), the O-FOG oracle, probes 0x200
  // X-FOG2 and 0x400 (readers) of gta4_quest_nd_gmem_probe. nd_fog_ stays null until one of them is first on;
  // the hooks test the raw pointers below (null / SIZE_MAX on every other frame).
  // quest/deferred/nd_d5.inc, std-only logic nd_d5_logic.h: gta4_quest_nd_chain bit 16 - P1
  // (RecordPackedDepthAlias, 805 -> 806) not recorded, the deferred lights that sample 806 read the stencil of the
  // image P1 reads (D2's G / 805) through a rewritten module, under the stencil view's own descriptor lifetime;
  // debt (c), X6, the binding audit, the output oracle O-D5. nd_d5_ stays null until the bit is first on; the
  // hooks test the flags below.
  struct NdD5State;
  std::shared_ptr<NdD5State> nd_d5_;
  bool nd_d5_walk_ = false;   // the binding walk swaps the planned readers' alias stage
  bool nd_d5_draws_ = false;  // GetOrCreateDrawPipeline: readers take / warm the D5 variant
  bool nd_d5_alias_ = false;  // RecordPackedDepthAlias consults NdD5SkipAlias
  const NativeCommand* nd_d5_sample_ = nullptr;  // O-D5: the sampled reader (record loop; never merged)
  size_t nd_d5_v_ = SIZE_MAX;                    // O-D5: B / readback at the first command after this index
  void NdD5RegisterShader(const NativeShader* shader, uint64_t hash, const std::vector<uint32_t>& stock_early,
                          const std::vector<uint32_t>& stock_late, const std::vector<uint32_t>& override_early,
                          const std::vector<uint32_t>& override_late);
  bool NdD5Proven(const NativeShader* shader, uint32_t* stage, bool* known = nullptr);
  bool NdD5ProvenCached(const NativeShader* shader, uint32_t* stage);
  VkShaderModule NdD5Module(const NativeShader* shader, uint8_t variant, uint32_t index);
  void NdD5DestroyModules();
  uint64_t NdD5DrawKey(const NativeCommand& command, uint8_t variant) const;
  void NdD5PlanFrame(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame);
  int64_t NdD5Lookup(const NativeCommand& command) const;
  bool NdD5WalkReader(const NativeCommand& command);
  bool NdD5Reuse(const NativeCommand& command, const NativeCommand& source);
  bool NdD5BindStage(const NativeCommand& command, uint32_t stage, const NativeTextureImage* image,
                     VkImageView& view, uint64_t& lifetime);
  template <typename Key>
  void NdD5CheckKey(NativeCommand& command, Key& key);
  template <typename Key>
  void NdD5WalkKey(NativeCommand& command, const Key& key);
  void NdD5WalkEnd(uint32_t submitted_frame);
  bool NdD5HasDraw(const NativeCommand* command) const;
  VkPipeline NdD5Pipeline(const NativeCommand& command, uint32_t primitive_type, const NativeRenderingTarget& target,
                          uint32_t user_pointer_stride, bool primitive_restart_enable);
  bool NdD5SkipAlias(VkCommandBuffer command_buffer, NativeTextureImage& destination);
  bool NdD5Pay(VkCommandBuffer command_buffer, uint32_t reason);
  static bool NdD5PayThunk(void* context, void* command_buffer, uint32_t debt, uint32_t reason);
  void NdD5FrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame);
  bool NdD5AtDraw(VkCommandBuffer command_buffer, const NativeCommand& command, const NativeRenderingTarget& target,
                  size_t command_index, bool diag);
  void NdD5Seed(VkCommandBuffer command_buffer);
  void NdD5V(VkCommandBuffer command_buffer);
  void NdD5EndFrame(VkCommandBuffer command_buffer);
  bool NdD5X6Record(VkCommandBuffer command_buffer);
  void NdD5OnSlotCompleted(uint32_t slot);
  void NdD5Release();
  struct NdFogState;
  std::shared_ptr<NdFogState> nd_fog_;
  quest_ndp::NdpId nd_fog_s2_ = nullptr;    // PlanResolveSwap / RecordResolve: S2 of an R9-N frame
  const NativeCommand* nd_fog_walk_ = nullptr;  // the walk: the fog of an X-FOG2 sample (second key)
  const NativeCommand* nd_fog_cmd_ = nullptr;   // GetOrCreateDrawPipeline: the fog takes the fold variant
  const NativeCommand* nd_fog_warm_ = nullptr;  // GetOrCreateDrawPipeline: build the variant, draw stock
  size_t nd_fog_v_ = SIZE_MAX;                  // record loop: the fog's command index (V after it)
  const NativeCommand* nd_fog_at_ = nullptr;    // The planned fog of the frame being recorded
  struct NdLiteGmAccess;                        // B: the fog plan over NdCmdLite records (nd_fog.inc)
  bool nd_fog_trip_open_ = false;               // end_rendering: T1 of the F1 trip is due (NdFogTripEnd)
  void NdFogRegisterShader(const NativeShader* shader, uint64_t hash,
                           const std::vector<uint32_t>& stock_early, const std::vector<uint32_t>& stock_late,
                           const std::vector<uint32_t>& override_early,
                           const std::vector<uint32_t>& override_late);
  bool NdFogPatchable(const NativeShader* shader, uint32_t stage, bool want_edge = false,
                      bool* edge_ok = nullptr);
  void NdFogPushEdge(VkCommandBuffer command_buffer);  // The eye windows at push byte 48
  VkShaderModule NdFogModule(const NativeShader* shader, uint8_t variant, uint32_t index);
  void NdFogPlanPrepare(std::vector<NativeCommand*>& commands, uint32_t submitted_frame);
  template <typename Key>
  void NdFogWalkKey(NativeCommand& command, const Key& key);
  void NdFogPlanCommit(uint32_t submitted_frame);
  void NdFogFrameStart(uint32_t submitted_frame);
  // The fog's scope began with the post rate map (the O-FOG disc).
  void NdFogNotePostFov(int level, float inner, uint32_t texel, uint32_t width, uint32_t height);
  void NdFogSwapped(const NativeSurfaceImage* surface);
  VkPipeline NdFogPipeline(const NativeCommand& command, uint32_t primitive_type,
                           const NativeRenderingTarget& target, uint32_t user_pointer_stride,
                           bool primitive_restart_enable);
  bool NdFogAtDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                   const NativeRenderingTarget& target, size_t command_index, bool diag);
  void NdFogBefore(VkCommandBuffer command_buffer);
  void NdFogV(VkCommandBuffer command_buffer);
  bool NdFogConvertInPlace(VkCommandBuffer command_buffer, NativeTextureImage& image);
  bool NdFogTripInit();                                  // F1 safety trip (nd_fog.inc)
  void NdFogTripBegin(VkCommandBuffer command_buffer);
  void NdFogTripEnd(VkCommandBuffer command_buffer);
  void NdFogEndFrame();
  void NdFogOnSlotCompleted(uint32_t slot);
  void NdFogLog();
  void NdFogRelease();
  // B (quest/deferred/nd_cmd_lite.h, nd_cmd_lite.inc, nd_cmd_lite_fill.inc): NdCmdLite, a 64-byte record per
  // command written by the render worker at assembly (gta4_quest_nd_lite) and read by the plans before the
  // walk. nd_lite_view_ = this frame's accepted records while the plans run (PrepareFrameTextures between
  // NdLitePlanBegin and NdLitePlanEnd), null otherwise; nd_hooks_ = gta4_quest_nd_hooks (B1), latched at
  // NdLitePlanBegin for the frame.
  const NdLiteView* nd_lite_view_ = nullptr;
  uint32_t nd_hooks_ = 0;
  void NdLiteWorkerWrite(const NativeCommand& command);
  void NdLiteFactsOf(const NativeCommand& command, NdLiteFacts& facts) const;  // NdLiteWorkerWrite's facts (no pack)
  void NdLiteWorkerClose();
  void NdLiteSwap(bool assembly_empty);
  void NdLiteClear();
  void NdLitePlanBegin(const std::vector<NativeCommand*>& commands, bool use_assembled_counts,
                       uint32_t submitted_frame);
  void NdLitePlanEnd(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame);
  void NdLiteCheck(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame);
  void NdLiteLog();
  // quest/deferred/nd_rec1.inc, gta4_quest_m46 bit 1: the dense record line (NdLiteFrame::recs1) the
  // worker writes at retain_assembled, its check (NdEndFrame) and the cmd_touch counters. nd_rec1_view_ =
  // this frame's accepted records from NdLitePlanBegin until NdEndFrame (null otherwise);
  // nd_rec1_check_frame_ = the check runs this frame (the run hook NdRec1CheckRunShared too).
  const NdLiteFrame* nd_rec1_view_ = nullptr;
  bool nd_rec1_check_frame_ = false;
  uint32_t nd_rec1_view_frame_ = 0;
  void NdRec1Latch(NdLiteFrame& assembly);
  void NdRec1WorkerWrite(const NativeCommand& command);
  void NdRec1Heavy(NdLiteFrame& frame, const NativeCommand& command, NdDrawRec1& rec, uint32_t core_id,
                   const NdRec1Facts* line);
  bool NdRec1ShSpanW(const NativePipelineState& state, uint32_t stream, uint32_t& off, uint32_t& span);
  void NdRec1Expect(const NativeCommand& command, size_t index, const NdDrawRec1& rec, NdDrawRec1& expect,
                    uint64_t& na);
  void NdRec1RecLatch();
  void NdRec1Accept(const NdLiteFrame& frame, uint32_t why, uint32_t submitted_frame);
  void NdRec1NoteEdit(const NativeCommand* command, size_t hint);
  void NdRec1CheckRunShared(const std::vector<size_t>& members, const NativeRenderingTarget& target);
  void NdRec1Check();
  void NdRec1EndFrame();
  void NdRec1Log();
  // quest/deferred/nd_rec1.inc, gta4_quest_m46 bit 2: the A-full look-ahead / feed facts from the records (the
  // facts line, the recorder-time words, the per-frame shared-rest memo) and their oracle.
  bool NdF2Fact(size_t index, const NativeRenderingTarget& target, uint32_t site, uint8_t cls, NdF2Result& out);
  void NdF2Oracle(size_t index, const NativeRenderingTarget& target, uint32_t site, uint8_t cls, uint8_t memo,
                  NdF2Result& out);
  void NdF2CtxOf(const NativeRenderingTarget& target, NdF2Ctx& ctx);
  void NdF2Log();
  // quest/deferred/nd_sh_tail.inc, nd_sh_probe.inc, std-only rules nd_sh_tail_rules.h: the sun-shadow
  // chain's tail (gta4_quest_nd_sh bits 1 T5(b) / 2 14 -> 15 swap / 4 pending d0 clear), O-SB, the SH0
  // probes (gta4_quest_nd_sh_probe, _cap). nd_sht_ stays null until one of them is first on.
  struct NdShtState;
  std::shared_ptr<NdShtState> nd_sht_;
  bool nd_sht_frame_ = false;         // record loop: NdShtAtCommand runs this frame
  bool nd_sht_probe_on_ = false;      // the block: P-S5 redraw reasons wanted
  bool nd_sht_probe_scope_ = false;   // nd_probe.inc: E2 / E3 / E4 on shadow draws only (P-S2 / P-S3)
  uint32_t nd_sht_m12_why_ = 0x100u;  // the block: this frame's redraw reasons (P-S5)
  const NativeCommand* nd_sht_drop_clear_ = nullptr;  // RecordResolveClears: R0 whose d0 clear is pending
  void NdShtFrameBegin(uint32_t submitted_frame, bool skip_shadows, bool shadows_off, bool diagnostic);
  // Ceiling arm 1 (gta4_quest_m28_title_shskip): a held frame whose window and R0 the title did not capture sees
  // them as seen and dropped right before its SB (quest/deferred/nd_sh_tail.inc).
  void NdShtArmHeldSeed();
  uint32_t NdShtAtCommand(const NativeCommand& command, size_t index, bool draw, bool shadow_window,
                         bool skip_shadows);
  uint32_t NdShtAtSb(const NativeCommand& command, size_t index, bool skip_shadows);
  uint32_t NdShtTouchD0(uint8_t touch);
  // SH1C: how a surface relates to SH1(c)'s pending d0 (NdShtD0Rel).
  uint8_t NdShtD0Relation(const SurfaceDescriptor& d, bool depth_view) const;
  // the image witness. d0's image while a kClear-form clear is pending with gta4_quest_sh1c != 0, else null (the
  // players' path: one compare in MarkNativeSurfaceImageUsed / FindPlacementOwner); a hit counts a blind use.
  mutable const NativeSurfaceImage* nd_sh1c_watch_ = nullptr;
  void NdSh1cWitnessHit(const NativeSurfaceImage& image, uint8_t site) const;
  void NdSh1cPoison(VkCommandBuffer command_buffer);
  void NdShtForeign(uint8_t kind, size_t index, const NativeCommand& command, const SurfaceDescriptor* d);
  uint8_t NdShtC14Relation(const SurfaceDescriptor& d, const SurfaceDescriptor& c14, bool colour) const;
  bool NdShtScanIgnores(const NativeCommand& command, const ResolveCommand& resolve, const SurfaceDescriptor& other);
  void NdShtAfterR1();
  void NdShtOutside(VkCommandBuffer command_buffer, const NativeCommand& command, size_t index);
  void NdShtRepairClear(VkCommandBuffer command_buffer);
  bool NdShtCapture15(VkCommandBuffer command_buffer, uint32_t region);
  bool NdShtPoisonC14(VkCommandBuffer command_buffer);
  bool NdShtClear13(VkCommandBuffer command_buffer);
  bool NdShtSwapRule(const NativeCommand& command, const ResolveCommand& resolve);
  void NdShtNoteReject(const NativeCommand& command, uint32_t reason);
  void NdShtEndFrame();
  void NdShtOnSlotCompleted(uint32_t slot);
  void NdShtRelease();
  bool NdShtProbeScopeDraw(const NativeCommand& command) const;
  bool NdShtProbeStencilStable(const NativeCommand& command) const;
  void NdShtCensusDraw(const NativeCommand& command);
  void NdShtProbeEndFrame();
  // quest/m53/m53_rec.inc, logic quest/m53/m53_logic.h: texture-15 dumps (gta4_quest_m53_rdump) and the restore-cost
  // probe (gta4_quest_m53_merge_probe). m53_ stays null until one is first on; m53_frame_: the frame's first command
  // does outside work.
  struct M53RecState;
  std::shared_ptr<M53RecState> m53_;
  bool m53_frame_ = false;
  void M53FrameBegin(uint32_t submitted_frame, bool held);
  void M53Outside(VkCommandBuffer command_buffer);
  void M53OnSlotCompleted(uint32_t slot);
  void M53Release();
  // Split, recorder side (quest/m53/m53_split_rec.inc, logic quest/m53/m53_split.h): m53s_ stays null until the
  // title's gta4_quest_m53_split mode (arriving with T-hold's feedback query) is first non-zero; m53s_on_ gates
  // the tail hooks for this part; m53s_fb_ is the byte for T-hold's Feedback::drive_pad.
  struct M53SplitRecState;
  std::shared_ptr<M53SplitRecState> m53s_;
  bool m53s_on_ = false;
  std::atomic<uint8_t> m53s_fb_{0};
  std::atomic<uint8_t> m53s_title_mode_{0};
  uint8_t M53SplitFeedback(const QuestShadowDecisionCommand& query);
  bool M53SplitTsInit();
  void M53SplitPublishFb();
  void M53SplitEndTitleFrame();
  void M53SplitFrameBegin(bool skip_shadows, bool shadows_off, bool diagnostic);
  bool M53SplitAtWindow(const NativeCommand& command, bool lead_full);
  uint32_t M53SplitAtR0(const NativeCommand& command);
  void M53SplitOutside(VkCommandBuffer command_buffer, const NativeCommand& command, uint8_t op);
  void M53SplitOracleOutside(VkCommandBuffer command_buffer);
  void M53SplitOnSlotCompleted(uint32_t slot);
  void M53SplitRelease();
  // quest/deferred/nd_sh_held.inc, logic nd_sh_held_logic.h: the sun-shadow census (gta4_quest_shadow_census), the held
  // shadow matrices (gta4_quest_shadow_held) and the staggered atlas build (gta4_quest_shadow_stagger). sh_held_ stays
  // null until a cvar is first on; sh_held_on_ (latched per frame by ShHeldLatch) gates every hook; sh_held_win_draw_:
  // the record loop's current command is a shadow-window draw (read by ShHeldBind).
  struct ShHeldState;
  std::shared_ptr<ShHeldState> sh_held_;
  bool sh_held_on_ = false;
  bool sh_held_win_draw_ = false;
  const NativeCommand* sh_held_cmd_ = nullptr;  // that window draw (ShHeldBind takes only it for a caster)
  void ShHeldLatch(bool diagnostic_frame, bool m28_shskip, uint32_t shadow_interval, uint32_t shadow_min_indices);
  uint8_t ShHeldM12(const float* position, const float* forward, const float* sun, bool m12_redraw, int64_t now_ns);
  uint32_t ShHeldFrameBegin(uint32_t submitted_frame, bool skip_shadows, bool shadows_off, bool diagnostic_frame);
  uint32_t ShHeldAtCommand(const NativeCommand& command, size_t index, bool draw, bool shadow_window);
  void ShHeldOutside(VkCommandBuffer command_buffer, uint32_t ops);
  bool ShHeldCopy(VkCommandBuffer command_buffer, const SurfaceDescriptor& d0_desc, bool to_private, bool clean_image,
                  VkImageAspectFlags copy_aspects, VkImageAspectFlags clear_aspects);
  bool ShHeldSubstitute(bool vertex, const NativeShader* shader, uintptr_t version_key,
                        const std::vector<uint8_t>* guest, const NativeUploadAllocation& in, const void* target,
                        uint64_t target_id, const void* table, NativeUploadAllocation& out,
                        const std::vector<uint8_t>*& out_guest);
  void ShHeldBind(const NativeCommand& command, NativeUploadAllocation& vertex_allocation,
                  NativeUploadAllocation& pixel_allocation, const std::vector<uint8_t>*& vertex_constants,
                  const std::vector<uint8_t>*& pixel_constants, bool ring, bool temporal);
  std::pair<uint32_t, uint32_t> ShHeldArenaBanks(size_t draw_count, VkDeviceSize room);
  void ShHeldEndFrame();
  void ShHeldNoteAfSkip(const NativeCommand& command);
  void ShHeldRetire(bool all);
  void ShHeldRelease();
  // T-hold slice 1: S1's view of this frame's title decision (held_mark at the record's position, the map's redraw
  // serial). quest_shh::TholdS1: kOk, kSkip / kBad (S1's map is not known to be the record's: S1 substitutes nothing
  // this frame).
  uint8_t ShHeldThold(bool hold, bool redraw, uint32_t serial, size_t mark);
  // T-hold slice 1 (quest/m28/m28_thold.inc, logic quest/m28/m28_thold.h): the title's decision records
  // (kQuestShadowDecision) in the frame metadata and the recorder's bookkeeping. thold_meta_ stays null until the
  // title's first feedback query (any thold switch on);
  // thold_frame_: this part runs the T-hold bookkeeping (the loop notes shadow-window draws); thold_sbr_hold_: T2, the
  // part's verdict is hold, known before PrepareFrameTextures (NdShtSwapRule plans no R1 swap); thold_probe_rec_:
  // P-T0 bit 1 in the block.
  struct TholdMeta;
  std::shared_ptr<TholdMeta> thold_meta_owner_;
  std::atomic<TholdMeta*> thold_meta_{nullptr};
  bool thold_frame_ = false;
  bool thold_sbr_hold_ = false;
  bool thold_night_hold_ = false;  // The part's record is kNight (gta4_quest_n3 bit 4)
  // all false while gta4_quest_n3 is 0: thold_night_noswap_ = a kNight frame predicted to hold (NdShtSwapRule
  // refuses R1's swap only then); n3_night_swap_refused_ = NdShtSwapRule refused a swap it would have planned (the
  // A2 R1-copy cost); n3_thold_hold_ = the part's record is kHold (A1's gate denominator).
  bool thold_night_noswap_ = false;
  bool n3_night_swap_refused_ = false;
  bool n3_thold_hold_ = false;
  bool thold_probe_rec_ = false;
  bool TholdExecuteFeedback(const void* command, size_t command_size, void* result, size_t result_size);
  void TholdWorkerRecord(const NativeCommand& command);
  void TholdBeforeHandoff(bool title_present);
  void TholdSwapMeta();
  void TholdDeviceReset();
  void TholdBeforePrepare();
  void TholdAfterRecord(bool frame_recorded, bool title_present);
  uint8_t TholdFrameBegin(bool title_present, uint32_t source_skip);
  bool TholdHoldVerdict() const;
  void TholdExecute(bool& quest_skip_shadows, bool& quest_shadows_off, bool diagnostic_frame);
  void TholdShHeld();
  void TholdNoteShadowCmd(const NativeCommand& command, size_t index, bool draw);
  void TholdNoteTail(bool sb_recorded, bool r1_recorded, bool r1_copy, uint32_t seed);
  void TholdPt0Note(const EnvironmentalDataV2* frame_env);
  void TholdFrameEnd(bool title_present, const EnvironmentalDataV2* frame_env, uint32_t tag);
  // P-C1 (quest/deferred/nd_sh_probe.inc, gta4_quest_cull_sh): census of the sun-shadow casters outside the game /
  // eye frusta per redraw (log only). nd_csh_ stays null until it is first on (the block's camera hook tests it);
  // NdCshFrame reads one cvar per frame.
  struct NdCshState;
  std::shared_ptr<NdCshState> nd_csh_;
  void NdCshFrame(bool skip_shadows, bool shadows_off, bool diagnostic);
  void NdCshNoteCamera(const float* view_inverse, const float* sun, bool redraw);
  // C1 step Sh1 = P-C1b (same file, gta4_quest_cull_sh 1 + gta4_quest_cull_sh_c1b): the exact clip-volume census of
  // the vs0 shadow occluders (log only). nd_c1b_frame_: this census frame's out-of-clip draws wait for the A-full
  // head issue (NdAfHeadSkip -> NdC1bNoteSkipped, the share m).
  struct NdC1bState;
  std::shared_ptr<NdC1bState> nd_c1b_;
  bool nd_c1b_frame_ = false;
  void NdC1bFrame(bool redraw, bool diagnostic);
  void NdC1bOff();
  void NdC1bNoteSkipped(size_t index);
  // C1 steps Sh2-Sh4 (quest/deferred/nd_c1_live.inc, std-only nd_c1_live.h; gta4_quest_cull_sh 2 marks / 3 cull): the
  // shared block for the title (C1ExecuteQuery), the producer's trust latch, the worker's bounds-table fill and checks
  // (c1_live_ / c1_worker_on_, worker thread), O-C1 on the recorder (nd_c1_osh_frame_: an alt-3 O-SH sample frame;
  // NdC1OshBeforeDraw / NdC1OshMarked in the record loop).
  struct C1Live;
  std::shared_ptr<C1Live> c1_live_;
  bool c1_worker_on_ = false;
  bool nd_c1_osh_frame_ = false;
  bool C1ExecuteQuery(const void* command, size_t command_size, void* result, size_t result_size);
  void C1ProducerPresent();
  // defect 10 (Shutdown / destructor: untrust, unpublish, leak the published epoch arrays), defect 3 (S2-A stagger
  // handshake: nd_sh_held.inc ShHeldLatch refuses a stagger while the title may drop, and publishes its build frames
  // for the title's veto).
  bool c1_epochs_published_ = false;
  void C1OnShutdown(bool destroying);
  bool C1StaggerBlocked() const;
  void C1NoteStagger();
  void C1WorkerPresent();
  void C1WorkerNote(const NativeCommand& command);
  uint32_t NdC1OshBeforeDraw(const NativeCommand& command, size_t command_index);
  bool NdC1OshMarked(const NativeCommand& command) const;
  // C1 W (gta4_quest_cull_sh_lite; quest/deferred/nd_c1_live.inc C1wFilter, std-only nd_c1_live.h C1wDecide): the
  // worker tests the expanded lean vs0 atlas draws itself (c1w_on_, worker thread; true = the record is dropped,
  // never retained). A dropped record's NdCmd masks are carried into the next expanded record (c1w_carry_: consumed
  // once even after W went off). The S2-A handshake in worker frames (c1w_clock_, nd_c1_live.h C1wClock*): frame
  // (worker Presents, every Present from 1 on), stagger (recorder, C1NoteStagger), drop (worker, value 3) -- read by
  // C1StaggerBlocked (drop 0: never).
  struct C1wCarry {
    bool pending = false;
    uint32_t frame = 0;
    uint8_t flags = 0;
    uint64_t vs_changed = 0, ps_changed = 0, vs_dirty = 0, ps_dirty = 0;
  };
  bool c1w_on_ = false;
  C1wCarry c1w_carry_;
  struct C1wClockState {
    std::atomic<uint32_t> frame{1};
    std::atomic<uint32_t> stagger{0};
    std::atomic<uint32_t> drop{0};
  };
  C1wClockState c1w_clock_;
  bool C1wFilter(NativeCommand& command);
  // quest/xr/xr_appsw_rec.inc: eye depth -> slot depth.
  struct AppswRecState;
  std::shared_ptr<AppswRecState> appsw_rec_;
  bool appsw_rec_on_ = false;  // this frame records the downsample (debug.gta4.xr_appsw 2 live)
  void AppswRecLatch(uint32_t width, uint32_t height);
  void AppswRecInit();
  void AppswRecNoteScope(const NativeRenderingTarget& target);
  void AppswRecRecord(VkCommandBuffer command_buffer, VkImage presenter_image);
  void AppswRecOnSlotCompleted(uint32_t slot);
  void AppswRecRelease();  // device teardown (next to M28Release)
  // OCCL 1224 (quest/occl/occl_rec.inc; gta4_quest_occl, default 0): occluder tiles from P2's target.
  struct OcclRecState;
  std::shared_ptr<OcclRecState> occl_rec_;
  uint32_t occl_on_ = 0;   // the live mode, latched per frame
  uint32_t occl_tag_ = 0;  // this frame's submitted frame
  bool occl_seen_ = false;
  bool OcclInit();
  void OcclLatch(uint32_t submitted_frame);
  void OcclRecord(VkCommandBuffer command_buffer, VkImage target, VkImageView target_view, uint32_t w, uint32_t h,
                  uint32_t flags, const int32_t* win_rect);
  void OcclFrameEnd();
  void OcclOnSlotCompleted(uint32_t slot);
  void OcclRelease();
  // HIZ CENSUS (quest/hiz/hiz_rec.inc; gta4_quest_hiz_census, default 0; measurement only).
  struct HizRecState;
  std::shared_ptr<HizRecState> hiz_rec_;
  bool hiz_on_ = false;  // this frame notes its depth scopes / resolves (the census period is non-zero)
  bool hiz_occ_ = false;  // This frame's pass is the split census' own (never published)
  bool HizInit();
  void HizLatch(uint32_t width, uint32_t height, bool occ_depth = false);
  void HizNoteScope(const NativeRenderingTarget& target);
  void HizNoteResolve(bool depth, bool ok, const void* source, const void* content_source,
                      const NativeTextureImage* destination, uint64_t generation);
  void HizRecord(VkCommandBuffer command_buffer, uint32_t submitted_frame);
  void HizOnSlotCompleted(uint32_t slot);
  void HizRelease();
  // quest/hiz/hiz_rec.inc; gta4_quest_occ_split_zsrc, default 0: the split census' reference = the image the depth
  // handoff P8 samples (0: 822 as before, 1: that image, 2: both)
  uint8_t hiz_zsrc_ = 0;
  bool HizZsrcInit();
  void HizZsrcP8(VkCommandBuffer command_buffer, NativeTextureImage* texture, NativeSurfaceImage* g, VkImageView view,
                 uint32_t submitted_frame);  // (texture null: a buffer-transport P8)
  uint32_t HizZsrcFold(VkCommandBuffer command_buffer, NativeTextureImage& texture, NativeSurfaceImage* g,
                       VkImageView view, uint32_t submitted_frame);
  void HizZsrcClose(uint32_t submitted_frame);
  void HizZsrcOnSlotCompleted(uint32_t slot);
  // OCCLUSION TRUTH (quest/occ/occ_truth_rec.inc; gta4_quest_occ_truth, default 0; diagnostic census).
  struct OccTruthState;
  std::shared_ptr<OccTruthState> occ_;
  bool occ_on_ = false;     // this frame takes the census' timestamps (the cvar is non-zero)
  bool occ_frame_ = false;  // this frame is a census sample: the stereo layer's draw slots are armed
  bool OccInit();
  void OccLatch(VkCommandBuffer command_buffer, uint32_t submitted_frame);
  void OccMarkDraw(VkCommandBuffer command_buffer, const NativeCommand& command, const NativeRenderingTarget& target,
                   bool draw_command);
  void OccMarkCarrier(VkCommandBuffer command_buffer, const NativeCommand& carrier);
  void OccLoopTop(VkCommandBuffer command_buffer);
  void OccIssue(VkCommandBuffer command_buffer, bool begin);
  void OccFrameEnd(VkCommandBuffer command_buffer);
  void OccAbort(VkCommandBuffer command_buffer);
  void OccOnSlotCompleted(uint32_t slot);
  void OccRelease();
  // gta4_quest_occ_truth_ctl / _precise, default 0; quest/occ/occ_ctl_logic.h: the truth instrument's control
  // pools, their fence, the frame dump (quest/occ/occ_split_rec.inc).
  bool OccCtlInit();
  void OccCtlFence(uint32_t slot);
  bool OccCtlDump(uint32_t slot, uint32_t hot);
  // Plan 4 (quest/occ/occ_ps_rec.inc; gta4_quest_occ_truth_ps, default 0): the second truth instrument (the census on
  // PIPELINE_STATISTICS queries). Called unconditionally from occ_truth_rec.inc's functions: noinline AND noexcept, so
  // no caller's PGO CFG hash changes (c0_pgo_check.py); the state lives in occ_ps_rec.inc.
  [[gnu::noinline]] void OccPsLatch(VkCommandBuffer command_buffer, uint32_t slot) noexcept;
  [[gnu::noinline]] void OccPsFrameEnd(uint32_t slot) noexcept;
  [[gnu::noinline]] void OccPsFence(uint32_t slot) noexcept;
  [[gnu::noinline]] void OccPsCtlFence(uint32_t slot) noexcept;
  [[gnu::noinline]] void OccPsLog() noexcept;
  [[gnu::noinline]] void OccPsRelease() noexcept;
  // STEP 0 SPLIT CENSUS (quest/occ/occ_split_rec.inc; gta4_quest_occ_split, default 0; diagnostic, on sample frames
  // only): which culler could have proven each hidden G draw invisible.
  struct OccSplitRecState;
  std::shared_ptr<OccSplitRecState> occ_split_;
  bool occ_split_frame_ = false;    // this sample frame also runs the split census
  bool occ_split_unmerge_ = false;  // ... with A-full live runs off (gta4_quest_occ_split bit 8; nd_af_member.inc)
  const NativeCommand* occ_split_cmd_ = nullptr;  // the G command OccMarkDraw marked (RecordIndexedPrimitive notes it)
  uint16_t occ_split_st_ = 0;                     // ... its state bits (quest_occ::StateBits)
  bool OccSplitDepthWanted(uint32_t submitted_frame);
  uint32_t OccSplitZsrcWanted();  // gta4_quest_occ_split_zsrc of a split-depth frame (HizLatch)
  void OccSplitLatch(bool sample, uint32_t slot);  // (slot: the slot that keeps this frame's bits / neg, m6)
  void OccSplitDraw(VkCommandBuffer command_buffer, const NativeCommand& command, const NativeRenderingTarget& target,
                    const uint8_t* index_bytes, uint32_t index_count, VkIndexType index_type, int32_t base_vertex,
                    uint32_t primitive_type, bool restart);
  uint64_t OccSplitTripExtraNs();                 // OccLatch: the trip floor's extra while the cvar is set
  uint64_t OccSplitTakeCpuNs();                   // OccFrameEnd: this frame's split hooks' CPU time
  void OccSplitFence(uint32_t slot, bool whole);  // OccOnSlotCompleted: the frame's split statistics
  void OccSplitLog();                             // after each 'occ-truth' line
  // P2 diagnostics D2 (quest/xr/xr_appsw_rec.inc, debug.gta4.xr_appsw_depth2 1): the X2 copy (822) next to d810 at
  // Present while a capture is requested. appsw_d2_on_: this frame notes depth resolves.
  bool appsw_d2_on_ = false;
  void AppswRecNoteResolve(bool depth, bool ok, const void* source, const void* content_source,
                           const NativeTextureImage* destination, uint64_t generation);
  void AppswRecDepth2(VkCommandBuffer command_buffer, uint64_t guest, NativeSurfaceImage* d, const VkImageView d_views[2],
                      uint32_t d_flags, uint32_t src_w, uint32_t src_h, uint32_t slot);
  // P2 diagnostics D1 (quest/xr/xr_census_rec.inc, debug.gta4.xr_appsw_census 1): the recorder-order camera census of
  // one recorded frame (current_frame_), right after TagGuestImage.
  void CamCensusRecord(const PresentCommand& present, const NativeTextureResource* present_source);
  // quest/m28/m28_gpu.inc, std-only logic quest/m28/m28_logic.h: the measurement arms of the experiments
  // (gta4_quest_m28_gpu_mb / _gpu_trip_ms / _light_const / _census). m28_gpu_ stays null until one of them is
  // first on; the hooks test the two plain members below.
  struct M28GpuState;
  std::shared_ptr<M28GpuState> m28_gpu_;
  uint32_t m28_light_const_ = 0;  // GetOrCreateDrawPipeline: the latched gta4_quest_m28_light_const bits
  bool m28_gpu_on_ = false;       // RecordNativeFrame end: the GPU copy arm records this frame
  void M28FrameLatch(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame);
  void M28GpuRetire();
  bool M28GpuTripInit();
  void M28GpuArmRecord(VkCommandBuffer command_buffer, uint32_t submitted_frame);
  void M28OnSlotCompleted(uint32_t slot);
  VkShaderModule M28ConstLightModule();
  VkPipeline M28ConstLightPipeline(const NativeCommand& command, uint32_t primitive_type,
                                   const NativeRenderingTarget& target, uint32_t user_pointer_stride,
                                   bool primitive_restart_enable);
  void M28Census(const std::vector<NativeCommand*>& commands);
  void M28Log(uint64_t now);
  void M28Release();
  // CPU ceiling arm 2 (quest/m28/m28_ceiling.inc, gta4_quest_m28_nodrain bit 1; measurement only): the title's
  // present slot went back when the recorder entered the GtaVkPlay drain (FinishPresent skips its decrement).
  // Written / read by the thread that runs FinishPresent, under render_mutex_.
  bool m28_nodrain_released_ = false;
  uint64_t m28_nodrain_release_ns_ = 0;
  void M28NodrainEarlyRelease();
  bool M28NodrainConsumeRelease();
  // = M1 async End + Submit on GtaVkPlay (quest/cpu/m1_async_submit.inc, pure logic
  // quest/stereo/m1_async_submit.h; gta4_quest_m1_async_submit, default 0 = today). m1_ stays null until the
  // cvar is first non-zero (every hook below is then one null test).
  struct QuestM1State;
  struct QuestM1Tail;
  std::shared_ptr<QuestM1State> m1_;
  // Recorder thread: this frame's title release (present slot + guest frame-complete word) went to its tail
  // (FinishPresent skips it); the frame's commands are held until that tail ran (ClearNativeFrameCommands).
  bool m1_frame_async_ = false;
  uint64_t m1_hold_retire_id_ = 0;
  uint32_t QuestM1PlanFrame(const PresentCommand& present, uint32_t effective_frame_slots, bool diagnostics);
  // Any thread, no renderer lock held: every handed-off tail has run (submitted, published, released). `site`:
  // quest_m1 counter of the wait (kBarrierWaits / kDepthWaits / kGateWaits) for the line.
  void QuestM1Barrier(uint32_t site);
  void QuestM1RunTail(QuestM1Tail& tail, VkCommandBuffer command_buffer);
  void QuestM1TitleRelease(uint32_t device, uint32_t frame);
  void QuestM1HoldRetire(std::vector<NativeCommandPool<NativeCommand>::Owner>&& batch,
                         std::shared_ptr<void> pins, const quest_ret::Latch& latch);
  void QuestM1ReleaseHeldRetire();
  void QuestM1FrameStats(uint64_t rec_end_ns, uint64_t drain_ns, uint64_t cb_end_ns, uint64_t submit_ns,
                         bool async, bool join);
  // quest/m28/m28_g05.inc; pure parts quest/m28/g05_logic.h, quest/deferred/nd_g2b_logic.h, nd_spv_alpha_use.h: the
  // G0 census (gta4_quest_g05_census, log only), called from PrepareFrameTextures between NdFogPlanPrepare and
  // NdLitePlanEnd while the cvar is not 0.
  struct M28G05State;
  std::shared_ptr<M28G05State> m28_g05_;
  void M28G05Census(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame);
  // S8 = E9 (quest/deferred/nd_bcr.inc, pure planner nd_bcr_plan.h): the bloom copy renames (gta4_quest_nd_post2
  // bit 1, _oracle, _neg). nd_bcr_ stays null until the cvar is first on; the record hooks test nd_bcr_frame_ (bit
  // 1 renames / a watched copy planned this frame, 2 a carried debt waits for its superseding resolve), the walk
  // nd_bcr_walk_next_ (the next install / window end, SIZE_MAX: none) and nd_bcr_audit_ (the binding audit is
  // counting), the record loop nd_bcr_due_ (command index).
  struct NdBcrState;
  std::shared_ptr<NdBcrState> nd_bcr_;
  uint8_t nd_bcr_frame_ = 0;
  bool nd_bcr_audit_ = false;
  size_t nd_bcr_walk_next_ = SIZE_MAX;
  size_t nd_bcr_due_ = SIZE_MAX;
  uint32_t NdBcrShape(const NativeCommand& command, NativeSurfaceImage** out_s, NativeTextureImage** out_t);
  void NdBcrPlanFrame(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame);
  bool NdBcrWalk(size_t index);
  void NdBcrNoteBound(const NativeCommand& command, VkImageView view);
  void NdBcrNoteReuse(const NativeCommand& command, const NativeCommand& source);
  bool NdBcrDebtAlive(int debt);
  bool NdBcrPay(VkCommandBuffer command_buffer, int debt, uint32_t counter);
  void NdBcrRestore(VkCommandBuffer command_buffer, NativeSurfaceImage& surface);
  void NdBcrUpdateDue();
  void NdBcrFrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame, uint64_t present_generation);
  bool NdBcrAtResolve(VkCommandBuffer command_buffer, const NativeCommand& command, NativeSurfaceImage& source,
                      NativeTextureImage& destination, bool full);
  void NdBcrAfterResolve(VkCommandBuffer command_buffer, const NativeCommand& command, bool recorded,
                         uint32_t submitted_frame);
  void NdBcrScopeBegin(VkCommandBuffer command_buffer);
  void NdBcrBeforeCommand(VkCommandBuffer command_buffer, size_t command_index);
  void NdBcrEndFrame(VkCommandBuffer command_buffer);
  void NdBcrCompare(VkCommandBuffer command_buffer, size_t item, bool neg);
  bool NdBcrReadbackBuffer(VkDeviceSize total);
  void NdBcrReadImage(VkCommandBuffer command_buffer, VkImage image, VkImageLayout layout, uint32_t width,
                      uint32_t height, VkDeviceSize offset_left, VkDeviceSize offset_right);
  void NdBcrHostBarrier(VkCommandBuffer command_buffer);
  void NdBcrCarryFirst(VkCommandBuffer command_buffer, size_t item);
  void NdBcrCarrySecond(VkCommandBuffer command_buffer);
  void NdBcrOnSlotCompleted(uint32_t slot);
  void NdBcrRelease();
  // Bloom off (quest/deferred/nd_bloom_off.inc, pure logic nd_bloom_off_logic.h; gta4_quest_bloom_off, _oracle, _neg,
  // _ps_any). bloom_off_ stays null until the cvar is first set; the record loop tests bloom_off_frame_ (actions
  // planned this frame) and command_index >= bloom_off_due_ (the next action).
  struct BloomOffState;
  std::shared_ptr<BloomOffState> bloom_off_;
  bool bloom_off_frame_ = false;
  size_t bloom_off_due_ = SIZE_MAX;
  void BloomOffPlanFrame(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame);
  // The plan's role search (gta4_quest_n3_c2_addrword relax switch, the s850 offender dump)
  NdBloomRoles BloomOffFindRoles(const NdLiteView& lite, const std::vector<NativeCommand*>& commands,
                                 uint32_t submitted_frame) noexcept;
  void BloomOffFrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame);
  bool BloomOffAtCommand(VkCommandBuffer command_buffer, size_t command_index, uint32_t submitted_frame);
  bool BloomOffRead(VkCommandBuffer command_buffer, NativeSurfaceImage& surface, uint32_t which);
  void BloomOffOnSlotCompleted(uint32_t slot);
  void BloomOffRelease();
  // N0 "Ceilings and gates" (quest/nfg/nfg_cvars.inc, nfg_ceiling.inc, nfg_census.inc). Measurement only:
  // debug.gta4.nfg_ceiling bits skip / replace emulation passes on purpose (the picture is wrong on those arms),
  // gta4_quest_nfg_census logs the frame classifier. All default off.
  // nfg_ceiling_bits_: latched once per present; nfg_frame_ / nfg_due_: the record loop's planned commands;
  // nfg_cmd_bits_ / nfg_cmd_index_: the role bit of the command being recorded (NfgRoleBit, the Record* guards);
  // nfg_tape_bits_: what the stereo tape is armed with now (quest_stereo::NfgSkip).
  struct NfgState;
  class NfgGuard;
  std::shared_ptr<NfgState> nfg_;
  uint32_t nfg_ceiling_bits_ = 0;
  uint32_t nfg_cmd_bits_ = 0;
  size_t nfg_cmd_index_ = SIZE_MAX;
  bool nfg_frame_ = false;
  size_t nfg_due_ = SIZE_MAX;
  uint32_t nfg_tape_bits_ = 0;
  uint32_t nfg_tape_attr_ = 0;   // the innermost armed section's bit (the drop counters' attribution)
  bool nfg_recording_ = false;   // inside RecordNativeFrame with a ceiling bit latched (guard presence)
  // the whole-command arm of the record loop (quest_nfg::NfgCmdArm over these two; the loop top tests the first)
  uint32_t nfg_arm_armed_ = 0, nfg_arm_pending_ = 0;
  uint32_t nfg_eye_w_ = 0, nfg_eye_h_ = 0;
  void NfgLatch(uint32_t submitted_frame);
  void NfgPlanFrame(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame);
  bool NfgTripInit();
  void NfgFrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame, uint32_t width, uint32_t height);
  uint32_t NfgAtCommand(size_t command_index);
  void NfgArmCmd(VkCommandBuffer command_buffer);
  void NfgCmdDisarm(VkCommandBuffer command_buffer);
  void NfgWriteEndTimestamp(VkCommandBuffer command_buffer);
  void NfgNoteSkipPs(uint32_t index, uint64_t ps);
  void NfgNoteDraw(VkPipeline pipeline, const NativeRenderingTarget& target, const NativeCommand& command);
  void NfgNoteNullFsPipeline(VkPipeline pipeline);
  void NfgKeyEligibleReset();
  void NfgNoteEligiblePipeline(VkPipeline pipeline);
  void NfgNoteDebtPaid();  // N1 step 0 (quest/nfg/nfg_census.inc): an A11 debt paid at the frame start
  // N3 "Shared + post chain" (quest/nfg/n3_cvars.inc, n3_sh.inc, n3.h). gta4_quest_n3 latched once per present
  // (NfgLatch -> N3Latch) into n3_bits_ (relaxed: read by TholdBeforePrepare, BloomOffPlanFrame,
  // GetOrCreateDrawPipeline, SH1's frame begin). All default 0.
  struct N3State;
  std::shared_ptr<N3State> n3_;
  // EXACT-R0-RENAME (quest/rr/rr.inc): gta4_quest_rr; rr_ null while the cvar was never set (every hook one pointer
  // test). rr_bits_: the latched bits of this present.
  struct RrState;
  std::shared_ptr<RrState> rr_;
  uint32_t rr_bits_ = 0;
  uint32_t rr_frame_ = 0;
  bool rr_t4_frame_ = false;
  bool rr_t4_neg_ = false;  // rr_t4_frame_ and rr_neg 8 / 16 (the record loop ends the scope before RrT4Hold)
  void RrLatch(uint32_t submitted_frame);
  void RrLog();
  bool RrRenamePlanned(const NativeCommand& command) const;
  VkImage RrRenameImage(const NativeCommand& command) const;
  bool RrPlanDepth(NativeCommand& command, NativeTextureImage& texture, const std::vector<NativeCommand*>& commands,
                   size_t command_index, const ResolveCommand& resolve, uint32_t flags, bool paged,
                   bool stable_slots);
  void RrRotateViews(PlannedResolveSwap& swap);
  int RrRecord(VkCommandBuffer command_buffer, const NativeCommand& command, const ResolveCommand& resolve,
               NativeSurfaceImage* source, NativeTextureImage& destination, uint32_t submitted_frame);
  void RrFinalizeUnexecuted(PlannedResolveSwap& swap);
  void RrObserve(const NativeCommand& command);
  void RrRecordFrameBegin(bool diagnostic_frame);
  bool RrT4Hold(VkCommandBuffer command_buffer, const NativeCommand& command, bool pending_scope);
  void RrT4Poison(VkCommandBuffer command_buffer, NativeSurfaceImage& d);
  uint64_t RrOwnerSerial(const NativeSurfaceImage& d, const SurfaceDescriptor& desc) const;
  // O-RR (gta4_quest_rr_oracle)
  bool rr_orr_due_ = false;  // capture 1 recorded: the record loop tests RrOrrTrigger after RrObserve
  bool RrOrrCopy(VkCommandBuffer command_buffer, VkImage image, VkImageAspectFlags aspect, VkFormat format,
                 VkImageLayout layout, uint32_t width, uint32_t height, uint32_t region);
  bool RrOrrTrigger(const NativeCommand& command) const;
  void RrOrrCapture2(VkCommandBuffer command_buffer, bool pending_scope);
  void RrOnSlotCompleted(uint64_t submission);
  std::string RrOrrLine() const;
  void RrT4Tag(const ClearCommand& clear, const NativeSurfaceImage* depth, const SurfaceDescriptor& desc);
  void RrSurfaceDestroyed(const NativeSurfaceImage& image);
  void RrRelease();
  std::atomic<uint32_t> n3_bits_{0};
  void N3Latch(uint32_t submitted_frame);
  // N1 "the tail" (quest/n1/n1_cvars.inc, n1_logic.h). gta4_quest_n1 latched once per present (NfgLatch -> N1Latch)
  // into n1_bits_ (recorder thread only); n1_frame_ = this frame's eye companion E and what S0 did with it (the frame
  // callback and the present site; 0 / null while off).
  struct N1State;
  struct N1Frame {
    VkImage eye = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    bool xr = false, layout_valid = false, periphery_valid = false, whole = false;
    bool taken = false, e_written = false, out_written = false;
    uint8_t sample = 0;  // the O-S0 sample byte handed to the presenter (kind | 8 = S0x)
    // TAIL (bit 2): quest_n1::N1TailState; T4's index (the arm point; SIZE_MAX = not planned); 813 (T4's colour
    // 0) once armed; E's layout while armed (the shell's); whether the present showed E / the publication was refused;
    // the oracle frame forced to S0 (an O-S0 sample under TAIL).
    uint8_t tail = 0;
    size_t tail_comp = SIZE_MAX;
    NativeSurfaceImage* src813 = nullptr;
    bool tail_presented = false, tail_published = false, force_sample = false;
    bool plan_valid = false;  // N1TailPlan ran this frame (N1State::plan_facts are this frame's)
    uint32_t tail_redirects = 0;  // targets redirected into E since the arm (the first one is T4's)
    // T4's command index once armed; T4's draw recorded (set after the draw, t4_skipped otherwise); a pipeline
    // drawing into E was built synchronously this frame (warm_built at the source)
    size_t t4_index = SIZE_MAX;
    bool t4_drawn = false, tail_built = false;
    // F2 (bit 4; quest/n1/n1_f2.inc): quest_n1::N1F2State, T1's / T4's command index of the plan, T1 recorded (late /
    // the O-F2 sample), 813 moved to SHADER_READ_ONLY for T4, the O-F2 sample kind, the deferred T1 owed after a TAIL
    // disarm at T4's own target
    uint8_t f2 = 0, f2_sample = 0;
    size_t f2_t1 = SIZE_MAX, f2_t4 = SIZE_MAX;
    bool f2_t1_done = false, f2_813_read = false, f2_need_t1 = false;
    // T1 recorded at its OWN place on a key-rule frame O-F2 samples (B = the true no-F2 823); the c3 control
    // writes 813 between T1 and T4 (at the arm) on such a frame
    bool f2_inplace = false, f2_neg813 = false;
    // (F2-E, gta4_quest_n1_f2_edge bit 1; n1_f2.inc N1F2EdgeV) the edge-exact path owes its band work at V (the
    // band T1 and the legacy band passes into E); the O-F2 sample of this frame is band-checked (T1 not at the arm)
    bool f2_edge = false, f2_edge_checked = false, f2_edge_on = false;  // (f2_edge_on: the cvar's bit 1 at T1)
    // (F2-E form A) gta4_quest_n1_f2_band latched with f2_edge_on (quest_n1::kN1F2BandMerge* bits; 0 without F2-E)
    uint8_t f2_band = 0;
    // (F2-E form A, O-F2 c6 = sample kind 7) the merged scope whose last draw this frame drops (quest_n1::N1F2C6Side:
    // kN1F2BandMergeT1 / kN1F2BandMergeT4, 0 none) and the sides where it really ran (the same bits)
    uint8_t f2_c6 = 0, f2_c6_done = 0;
    // (F2-E under T4 foveation) the rate identity of the scope T4's live draw recorded into (N1F2NoteT4Rate, right
    // after the draw; level -1 = not captured) and the post-hint word that scope was begun with (0: none) - the band
    // passes and O-F2's replays begin with the same word and must take the same map (quest_n1::N1F2RateSame; the
    // fields of a quest_n1::N1F2Rate - this header does not include n1_logic.h)
    int32_t f2_t4_level = -1;
    uint64_t f2_t4_view = 0;
    uint32_t f2_t4_texel = 0;
    uint32_t f2_t4_hint = 0;
    bool f2_t4_keep = false;  // T4's live pipeline is a KEEP (coverage) pipeline
    // (f2e-fov-fix) TAA's hook was armed and still due right after T4's live draw (N1F2NoteT4Rate; f2efov vtaa[...])
    bool f2_taa_t4 = false;
    bool f2_fov_maybe = false;  // (the arm: gta4_quest_vrs_post hints T4's scope this frame - c5 joins the controls)
    bool after_present = false;  // N1AfterPresent ran this frame (F2's present-site check)
    // (WX0, gta4_quest_n1_whole bit 1; quest_n1::N1DualWrite) the mailbox image's P885 state at the frame start
    // (N1SetOut), the plan's quest_n1::N1DualWhy on a whole-eye frame with WX0 latched (0xFF: not decided), what the
    // present did with 885 on a whole-eye frame (a whole write / the WX0 skip; handed to the presenter by N1EndRefresh)
    bool out_valid = false, out_stale = false;
    uint32_t out_age = 0, out_wholes = 0;  // (N1OutState::age / wholes at the frame start: the age / every-N rules)
    uint8_t wx_why = 0xFFu;
    bool out_whole = false, out_skipped = false;
    // (F2C) TAA DIRECT staged this live F2 frame's T4 into its private P (the T4 hook); V's decision (quest_n1::kN1BtE
    // / kN1BtP / kN1BtFallback; N1F2CBandTarget) for the band passes and O-F2's live image
    bool f2_taa_p = false;
    uint8_t f2_bt = 0;
  };
  // N1 TAIL: RecordResolve's content source substituted (the late frontbuffer resolve from E, the A11 debt from a
  // past frame's E); null = today (one pointer test per resolve).
  NativeSurfaceImage* n1_resolve_src_ = nullptr;
  std::shared_ptr<N1State> n1_;
  uint32_t n1_bits_ = 0;
  // (F2C) gta4_quest_n1_f2_taa latched with n1_bits_ (N1Latch): TAA DIRECT may take F2 frames (quest_n1::N1TaaDirectBits)
  bool n1_f2_taa_ = true;
  // quest_n1::N1TaaDirectBits(n1_bits_, n1_f2_taa_) (quest/n1/n1_cvars.inc; nd_taa.inc is included before n1_logic.h)
  bool N1TaaDirectOk() const;
  N1Frame n1_frame_;
  void N1Latch(uint32_t submitted_frame);
  // (the frame callback calls the refresh context: N1WantEye -> EnsureEyeCompanion -> N1SetEye; N1EndRefresh's
  // outputs go to VulkanGuestOutputRefreshContext::SetEyeRefresh - this header does not include the presenter)
  bool N1WantEye();
  bool N1WantRelease() const;  // bit 1 clear for a mailbox cycle while N1 exists: release E
  void N1NoteReleased();
  void N1SetEye(VkImage eye, VkImageView view, bool layout_valid, bool periphery_valid, bool created, uint32_t width,
                uint32_t height);
  void N1SetOut(bool out_periphery_valid, bool out_periphery_stale, uint32_t out_age,
                uint32_t out_wholes);  // (WX0: the mailbox image's P885 state)
  void N1CountStaleShown(bool presenter_written, bool show_eye) const;  // (WX0 stale_shown, N1EndRefresh)
  N1PresentTarget* N1PlanPresent(VkCommandBuffer command_buffer, bool temporal, bool hdr_output, bool uses_presenter,
                                 bool diag, uint32_t width, uint32_t height, N1PresentTarget& target);
  void N1AfterPresent(bool recorded, const N1PresentTarget* target);
  bool N1ReleaseBarrier(VkImageMemoryBarrier& barrier, VkPipelineStageFlags& src_stages) const;
  // TAIL (bit 2; quest/n1/n1_cvars.inc)
  void N1TailPlan(VkCommandBuffer command_buffer, uint32_t submitted_frame, uint32_t width, uint32_t height,
                  const std::shared_ptr<const NativeTextureResource>& present_source, bool hdr_output, bool diag);
  void N1TailArm(VkCommandBuffer command_buffer, size_t command_index, bool merged, uint32_t width, uint32_t height,
                 const std::array<NativeSurfaceImage*, kRenderTargetCount>* pending_colors);
  void N1TailRedirect(NativeRenderingTarget& target, bool resolved);
  void N1TailAttach(VkCommandBuffer command_buffer, const NativeRenderingTarget& target);
  NativeSurfaceImage* N1TailTaaTarget(NativeSurfaceImage* x);
  NativeSurfaceImage* N1TailA11(NativeSurfaceImage* surface);
  bool N1TailLateBegin(size_t command_index, bool matches_present);
  void N1TailLateEnd(bool recorded);
  uint8_t N1DebtBegin();  // quest_n1::N1DebtAct
  void N1DebtPaid(bool recorded);
  void N1DebtEnd();
  void N1TailPresented(bool judge_refused, bool skipped, bool presenter_draws);
  // a record-time read / write of 813 after T4's draw that the plan cannot see (x813=)
  void N1NoteX813(const char* what);
  void N1F2CensusPlan(const std::vector<NativeCommand*>& commands);
  // F2 (bit 4; quest/n1/n1_f2.inc). n1_f2_walk_: T4 for the walk's second descriptor assignment
  // (PrepareFrameTextures); n1_f2_t4_: T4 while F2 is planned (never merged into an earlier run); n1_f2_cmd_: the
  // command GetOrCreateDrawPipeline gives the HdrTap variant (n1_f2_variant_) and the edge push (n1_f2_cb_);
  // n1_f2_v_: O-F2's V due after this command index. All null / SIZE_MAX by default.
  quest_ndp::NdpId n1_f2_walk_ = nullptr;
  quest_ndp::NdpId n1_f2_t4_ = nullptr;
  const NativeCommand* n1_f2_cmd_ = nullptr;
  uint8_t n1_f2_variant_ = 0;
  VkCommandBuffer n1_f2_cb_ = VK_NULL_HANDLE;
  size_t n1_f2_v_ = SIZE_MAX;
  // F2-E (n1_f2.inc N1F2EdgeV): the band T1 (RecordResolveConversion draws only these rects of T1's destination
  // when T1's shape is plain; n1_f2_band_n_ 0 = today), the T4 legacy band pass whose scissor is cut to the rect
  // (n1_f2_band_draw_ / n1_f2_band_rect_), N1NoteX813 quiet while F2-E records T1 after T4. All off by default.
  std::array<VkRect2D, 8> n1_f2_band_rects_{};
  uint32_t n1_f2_band_n_ = 0;
  bool n1_f2_band_taken_ = false, n1_f2_quiet_x813_ = false;
  // O-F2's c4: the band T1 clears its rects to magenta; a full T1 F2-E recorded after T4 hit the lossless reuse (no
  // GPU write)
  bool n1_f2_band_neg_ = false, n1_f2_t1_reused_ = false;
  // (F2E) the barriers recorded between band T1 scopes (N1F2EdgeT1 adds them to f2ewin[t1deps];
  // quest_n1::N1F2BandT1Dep) and the rects the clip left empty (f2ewin[t1clip])
  uint32_t n1_f2_band_deps_ = 0, n1_f2_band_clip_ = 0;
  // (F2-E form A, gta4_quest_n1_f2_band bit 1; N1F2EdgeT1 sets it from N1Frame::f2_band around RecordResolve) the band
  // T1 as one scope (quest_n1::N1F2BandMergeOf); the merged scopes / draws / render-area pixels it recorded
  // (f2eband[t1...]). false / 0 = today's scope per rect.
  bool n1_f2_band_t1_merge_ = false;
  uint32_t n1_f2_band_mscopes_ = 0, n1_f2_band_mdraws_ = 0;
  uint64_t n1_f2_band_marea_ = 0;
  // (F2-E form A, O-F2 c6 on the band T1 side; N1F2EdgeT1 sets it from N1Frame::f2_c6) the merged scope clears its last
  // rect to magenta instead of drawing it; n1_f2_band_c6_done_: it ran (a merged scope with a rect)
  bool n1_f2_band_c6_ = false, n1_f2_band_c6_done_ = false;
  // (F2-E form A, PGO) the head of RecordResolveConversion's band branch, out of line (its CFG unchanged): with
  // n1_f2_band_t1_merge_ records the merged band T1 scope and returns 0, else records nothing and returns
  // n1_f2_band_n_ (the scope-per-rect loop's count; quest_n1::N1F2BandT1LegacyCount)
  [[gnu::noinline]] uint32_t N1F2BandT1Merged(VkCommandBuffer command_buffer, VkRenderingInfo& rendering_info,
                                              VkRenderingAttachmentInfo& color_attachment, const VkViewport& viewport,
                                              VkPipeline pipeline, VkDescriptorSet descriptor_set,
                                              const NativeResolveConversionConstants& constants, int32_t destination_x,
                                              int32_t destination_y, uint32_t destination_width,
                                              uint32_t destination_height) noexcept;
  const NativeCommand* n1_f2_band_draw_ = nullptr;
  VkRect2D n1_f2_band_rect_{};
  void N1F2BandScissor(VkRect2D& scissor) const;
  // quest/n1/n1_f2_family_logic.h: gta4_quest_composite_filter as F2's plan latched it, pinned from a live F2
  // frame's arm to its present (GetOrCreatePipeline's family forcing and the split-mode key read it instead of the
  // cvar); UINT32_MAX = not pinned (always, with gta4_quest_n1 bit 4 clear). n1_f2_warm_: T4's pipeline lookup
  // builds the HdrTap pipeline once ahead (a warm frame: T1 and T4 the legacy way).
  uint32_t QuestCompositeFilterPinned() const;
  std::atomic<uint32_t> quest_composite_filter_pin_{UINT32_MAX};  // relaxed: read by *_mt recording paths
  bool n1_f2_warm_ = false;
  void N1F2RegisterShader(const NativeShader* shader, uint64_t hash, const std::vector<uint32_t>& stock_early,
                          const std::vector<uint32_t>& stock_late, const std::vector<uint32_t>& override_early,
                          const std::vector<uint32_t>& override_late);
  bool N1F2Patchable(const NativeShader* shader, uint32_t stage, bool override_selected);
  bool N1F2Warmed(const NativeShader* shader, bool override_family);  // the warm frame
  void N1F2WarmDone(const NativeShader* shader, bool override_family, bool ok);
  VkShaderModule N1F2Module(const NativeShader* shader, uint8_t variant, uint32_t index);
  void N1F2WalkPlan(uint32_t submitted_frame);
  template <typename Key>
  void N1F2WalkKey(NativeCommand& command, const Key& key);
  template <typename Facts>
  void N1F2Plan(Facts& f, uint32_t submitted_frame, bool tail_planned);
  bool N1F2DeferT1();
  void N1F2RecordT1(VkCommandBuffer command_buffer, uint32_t submitted_frame);
  bool N1F2Arm(VkCommandBuffer command_buffer, size_t command_index);
  bool N1F2SourceOk();  // T1's record-time content source is 813 with no open R3 debt
  void N1F2UseAlt(NativeCommand& t4, bool alt);
  bool N1F2OnDisarm();
  void N1F2Read813(VkCommandBuffer command_buffer);
  void N1F2Neg813(VkCommandBuffer command_buffer);  // (F2-K c3: 813's colour cleared at T4's arm, outside scopes)
  VkPipeline N1F2Pipeline(const NativeCommand& command, uint32_t primitive_type, const NativeRenderingTarget& target,
                          uint32_t user_pointer_stride, bool primitive_restart_enable);
  void N1F2PushEdge(VkCommandBuffer command_buffer);
  void N1F2V(VkCommandBuffer command_buffer, uint32_t submitted_frame);
  // (F2C) at V of an F2 frame: where the band passes / the oracle's live image go (quest_n1::N1F2BandTargetOf: E, P
  // = TAA DIRECT's private T4 output, or the fallback - P -> E recovered here, E)
  uint8_t N1F2CBandTarget(VkCommandBuffer command_buffer);
  // (F2-E) the band work at V; the legacy band passes of T4 into a colour view (E or O-F2's scratch A)
  bool N1F2EdgeV(VkCommandBuffer command_buffer, NativeCommand& t4, uint32_t submitted_frame);
  // (F2-E under T4 foveation) `hint`: the post-hint word each band pass begins with (0: none = 1x1); `expect`: the
  // rate identity every band pass scope must take (level / view / texel, as N1Frame::f2_t4_*; level < 0: not
  // checked); *rate_ok false = a pass scope took another rate - that pass ended without its draw, the rest not drawn
  bool N1F2EdgeBand(VkCommandBuffer command_buffer, NativeCommand& t4, VkImageView view, VkFormat format,
                    const VkRect2D* rects, uint32_t n, uint32_t hint = 0, int32_t expect_level = -1,
                    uint64_t expect_view = 0, uint32_t expect_texel = 0, bool* rate_ok = nullptr);
  // (F2-E form A, gta4_quest_n1_f2_band bit 2) N1F2EdgeBand's body as ONE scope over the rects' bounding area, one T4
  // draw per rect (scissor cut to it). *merged false: a rect the merge cannot represent, nothing recorded - the caller
  // runs today's loop.
  bool N1F2EdgeBandMerged(VkCommandBuffer command_buffer, NativeCommand& t4, VkImageView view, VkFormat format,
                          const VkRect2D* rects, uint32_t n, uint32_t hint, int32_t expect_level, uint64_t expect_view,
                          uint32_t expect_texel, bool* rate_ok, bool* merged);
  void N1F2NoteT4Rate(VkCommandBuffer command_buffer);  // (F2-E under foveation: right after T4's live draw)
  // TaaAtCommand's end: TAA wrote into the composite target after this frame's E copy
  void N1F2NoteTaaWrite(bool wrote);
  bool N1F2EdgeT1(VkCommandBuffer command_buffer, uint32_t submitted_frame, const VkRect2D* rects, uint32_t n,
                  bool neg);
  bool N1F2FullT1(VkCommandBuffer command_buffer, uint32_t submitted_frame);
  void N1F2Note823Read();
  void N1F2OnSlotCompleted(uint32_t slot);
  // (GPU7 F2N FAIL record; win = the eye's compare window x0, y0, x1, y1 - this header does not include n1_logic.h)
  void N1F2Record(uint32_t eye, const uint8_t* a, const uint8_t* b, const uint32_t* win, bool control);
  void N1F2Presented(bool published);
  void N1F2Release();
  bool N1EndRefresh(bool presenter_written, bool& e_written, bool& out_only, bool& whole, bool& show_eye,
                    bool& e_damaged, uint8_t& sample, uint8_t& tag, bool& out_whole, bool& out_skipped) const;
  VkPipeline N1PresentPipeline(uint32_t module);
  void N1Census(VkCommandBuffer command_buffer, bool temporal, bool hdr_output, bool uses_presenter, bool diag,
                bool a11_took, uint32_t width, uint32_t height);
  void N1OnFrameGpu(double ms, bool trip);
  bool N1NeedsTimestamps() const;  // a GPU-changing n1 bit is latched (NfgFrameStart brackets the frame for the trip)
  void N1WindowReset();
  void N1Log(double seconds);
  void N1Release();
  uint32_t N3BloomMode(uint32_t mode) const;
  bool N3C2AddrwordRelax() const;  // gta4_quest_n3_c2_addrword 1 with C2 latched
  void N3OnFrameGpu(double ms, bool trip);
  void N3NoteCaster(const NativeCommand& command, const NativeRenderingTarget& target);
  void N3BloomProbe(const NdLiteView* lite, const NdBloomRoles& roles, size_t commands);
  void N3Log(double seconds);
  void N3Release();
  void N3ShFrameBegin();
  void N3ShAtResolve(const NativeCommand& command, uint64_t dest);
  void N3ShAtClear(const NativeCommand& command, const ClearCommand& clear, bool dropped);
  void N3ShAtDraw(const NativeCommand& command);
  void N3ShAtRelease(const NativeCommand& command, uint32_t resource);
  bool N3NightSwapPredicted() const;
  void N3WindowReset();
  uint32_t N3ShAtR0(const NativeCommand& command);
  void N3ShR0Recorded(const NativeCommand& command);
  void N3ShAtR1();
  bool N3Capture(VkCommandBuffer command_buffer, uint64_t gen, uint32_t region);
  void N3CaptureFinish(VkCommandBuffer command_buffer, uint8_t kind, bool neg);
  void N3ShOutside(VkCommandBuffer command_buffer, size_t index);
  void N3ShEndFrame();
  void N3OnSlotCompleted(uint32_t slot);
  // N2 "Depth / stencil ownership" (quest/nfg/n2_cvars.inc, n2.h). gta4_quest_n2 latched once per present (NfgLatch
  // -> N2Latch) into n2_bits_; n2_mat_frame_: P1' runs on this frame's RecordPackedDepthAlias calls; n2_mat_walk_ /
  // n2_mat_audit_: the prepare walk's MAT readers / bind audit; n2_clr_feed_ / n2_clr_frame_: the known-clear table
  // is fed / CLR applies in this recorded frame; n2_alias_hook_: RecordPackedDepthAlias enters N2MatAtAlias (P1', a
  // restored 806's stale window, the oracle's shadow S806). All 0.
  struct N2State;
  std::shared_ptr<N2State> n2_;
  uint32_t n2_bits_ = 0;
  bool n2_mat_frame_ = false, n2_mat_walk_ = false, n2_mat_audit_ = false;
  bool n2_clr_feed_ = false, n2_clr_frame_ = false, n2_alias_hook_ = false;
  // (gta4_quest_n2_p2_track): the walk feeds the P2 census / its end hook counts the frame. Both false unless the
  // cvar is on and the frame's plan (skip_touched) said would.
  bool n2_p2_track_walk_ = false, n2_p2_track_end_ = false;
  void N2Latch(uint32_t submitted_frame);
  void N2PlanFrame(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame);
  bool N2MatEnsure(NativeTextureImage& alias);
  void N2MatPlan(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame);
  bool N2MatRestore806();
  bool N2ReaderFirst(const std::vector<NativeCommand*>& commands, uint64_t alias_gen, bool* has_reader) const;
  uint32_t N2TwinKind(VkImage image) const;
  void N2WalkEnd(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame);
  bool N2SourceViews(VkCommandBuffer command_buffer, NativeTextureImage& source, VkImageView& depth_view,
                     VkImageView& stencil_view);
  bool N2ShadowWrite(VkCommandBuffer command_buffer, NativeTextureImage& destination, const NativeTextureImage& source,
                     VkImageView depth_view, VkImageView stencil_view, uint32_t format_mode);
  void N2LegOracle(VkCommandBuffer command_buffer);
  bool N2X6Objects();
  void N2X6Record(VkCommandBuffer command_buffer);
  void N2X6Judge(uint32_t slot);
  void N2P2DryPlan(uint32_t submitted_frame);
  void N2P2TrackWalk(const NativeCommand& command, size_t command_index);
  void N2P2TrackEnd();
  bool N2MatWalkReader(const NativeCommand& command) const;
  void N2NoteBound(const NativeCommand& command, VkImageView view);
  void N2NoteReuse(const NativeCommand& command, const NativeCommand& source);
  bool N2AliasPass(VkCommandBuffer command_buffer, VkImage image, VkImageView view, VkImageLayout& layout,
                   uint32_t width, uint32_t height, VkFormat format, NativeResolveConversionPipeline::Kind kind,
                   VkImageView depth_view, VkImageView stencil_view,
                   const NativeResolveConversionConstants& constants, const char* label);
  bool N2MatAtAlias(VkCommandBuffer command_buffer, NativeTextureImage& destination, NativeTextureImage& source);
  void N2FrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame);
  void N2ClrApply(VkCommandBuffer command_buffer, const NativeRenderingTarget& target,
                  VkRenderingAttachmentInfo* attachments, uint32_t& no_claim_colors);
  void N2EndFrame(VkCommandBuffer command_buffer, uint32_t submitted_frame);
  void N2FrameExit();
  bool N2OracleObjects();
  bool N2S806Ensure(const NativeTextureImage& alias);
  void N2Compare(VkCommandBuffer command_buffer, uint32_t r0, VkImageView a, VkImageView b, const VkRect2D rect[2],
                 uint32_t mode, uint32_t vcode, uint32_t width, uint32_t height, VkImage twin_clear, bool need_right);
  bool N2EyeRects(VkCommandBuffer command_buffer, uint32_t width, uint32_t height, VkRect2D rect[2],
                  bool* windowed = nullptr) const;
  void N2MatOracle(VkCommandBuffer command_buffer, bool control);
  void N2ClrOracle(VkCommandBuffer command_buffer, const NativeSurfaceImage& surface, VkImageView view,
                   const std::array<float, 4>& value);
  void N2OracleSubmit(VkCommandBuffer command_buffer);
  void N2OnSlotCompleted(uint32_t slot);
  void N2OnFrameGpu(double ms);
  void N2WindowReset();
  void N2Log(double seconds);
  void N2Release();
  // N2 step 0e (quest/nfg/nfg_census.inc): R4's record-time liveness / ps41's recording on census frames.
  void NfgCensusAfterR4Start(uint32_t submitted_frame);
  void NfgCensusFrameEnd(uint32_t submitted_frame);
  void NfgLoopEnd(VkCommandBuffer command_buffer);
  void NfgFrameExit(VkCommandBuffer command_buffer);
  void NfgFrameEnd(VkCommandBuffer command_buffer);
  void NfgCeilingLog(double seconds);
  void NfgOnSlotCompleted(uint32_t slot);
  void NfgRelease();
  void NfgTapeArm(VkCommandBuffer command_buffer, uint32_t bits, uint32_t attr);
  void NfgCensusPlan(const std::vector<NativeCommand*>& commands);
  void NfgCensusFrame();
  void NfgCensusLog(double seconds);
  uint8_t NfgNullFsVariant(const NativeShader* pixel_shader, uint32_t pixel_variant, bool colorless, bool alpha_test,
                           bool alpha_to_mask, bool depth_write, VkFormat depth_format, uint32_t width,
                           uint32_t height, bool prewarm);
  // The role bits of the command being recorded among `candidates` (0 outside it / with no plan).
  uint32_t NfgRoleBit(uint32_t candidates) const {
    return nfg_cmd_bits_ && nfg_cmd_index_ == diagnostic_command_index_ ? nfg_cmd_bits_ & candidates : 0u;
  }
  // `bit` when it is latched and (width, height) is the frame's eye extent.
  uint32_t NfgEyeBit(uint32_t bit, uint32_t width, uint32_t height) const {
    return (nfg_ceiling_bits_ & bit) && width == nfg_eye_w_ && height == nfg_eye_h_ ? bit : 0u;
  }
  // An eye-size materialization of the command being recorded - after the plan's G-buffer -> 16 (P13, 528 -> 813),
  // at / before it -> 32768 (pregclr); 0 without a plan of this frame (nfg_gbuf_last_ SIZE_MAX).
  size_t nfg_gbuf_last_ = SIZE_MAX;
  uint32_t NfgMatBit(uint32_t width, uint32_t height) const;  // (quest/nfg/nfg_ceiling.inc)
  // N5 step 0 ceiling 524288 sunx2 (quest/nfg/nfg_ceiling.inc): a duplicated sun draw was issued.
  void NfgNoteSunX2();
  // N5 "native light" (quest/n5/n5_cvars.inc, n5.inc, n5_plan.h). gta4_quest_n5 latched once per present (NfgLatch ->
  // N5Latch) into n5_bits_; n5_seft_: S-EFT for this frame's pipeline lookups (GetOrCreatePipeline's EFT rule and the
  // lookup context, sun-family draws only); n5_seft_sample_ /
  // n5_seft_v_: O-SEFT's sampled sun draw and its B at the next command. All default 0 / null.
  struct N5State;
  std::shared_ptr<N5State> n5_;
  uint32_t n5_bits_ = 0;
  bool n5_seft_ = false;
  bool n5_dry_frame_ = false;  // the value-16 dry run planned this frame (N5WalkEnd runs after the walk)
  const NativeCommand* n5_seft_sample_ = nullptr;
  size_t n5_seft_v_ = SIZE_MAX;
  void N5Latch(uint32_t submitted_frame);
  void N5CeilIn(uint32_t* families, const uint64_t** list, uint32_t* count);
  uint32_t N5EmisCount();
  uint32_t N5CeilFam() const;
  void N5BuildCmds(const std::vector<NativeCommand*>& commands, std::vector<quest_n5::N5Cmd>& out, bool with_clip);
  bool N5Registers(const NativeCommand& command, bool pixel, uint32_t first, uint32_t count, float* out) const;
  // (quest/n5/n5.inc) the plan's command list built where the commands are produced: n5_wk_on_ = the assembly frame
  // builds it (latched at SwapAssemblyFrame from n5_wk_want_ and gta4_quest_n5_wk; worker thread); retain_assembled
  // -> N5WorkerNote, the worker's Present -> N5WorkerClose, SwapAssemblyFrame -> N5WorkerSwap,
  // ClearNativeFrameCommands -> N5WorkerClear; N5WalkCmds: the recorder's own walk (fallback / census / self-check)
  bool n5_wk_on_ = false;
  // set by N5Latch (recorder) = the plan reads a list this frame (s.bits has the dry run or L); read by
  // N5WorkerSwap (worker) instead of the raw cvar
  std::atomic<bool> n5_wk_want_{false};
  void N5WorkerNote(const NativeCommand& command);
  void N5WorkerClose();
  void N5WorkerSwap(bool assembly_empty);
  void N5WorkerClear();
  int N5WkRegisters(const NativeCommand& command, bool pixel, uint32_t first, uint32_t count, float* out) const;
  void N5WalkCmds(const std::vector<NativeCommand*>& commands, quest_n5::N5IncFrame& out, bool with_clip);
  void N5PlanFrame(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame, bool use_assembled);
  void N5WalkEnd(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame);
  void N5CensusPlan(const std::vector<NativeCommand*>& commands);  // (from NfgCensusPlan: the step-0 census fields)
  std::string N5CensusText(double frames);
  void N5FrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame);
  bool N5SeftAtDraw(VkCommandBuffer command_buffer, const NativeCommand& command, const NativeRenderingTarget& target,
                    size_t command_index, bool diag);
  void N5SeftSeed(VkCommandBuffer command_buffer);
  void N5SeftV(VkCommandBuffer command_buffer);
  // N5 L (quest/n5/n5_l.inc): the live lamp chunks of this frame and the record loop's cursors (n5_l_head_: the
  // next chunk head the mark hook hands to N5AtHead; n5_l_due_: the loop top's next index - a skipped draw of a
  // chunk drawn natively, O-N5's V); n5_l_rec_: the carrier being re-recorded (GetOrCreateDrawPipeline ->
  // N5Pipeline); n5_bind_: BindUboConstantBanks binds the N5 set-2 descriptor with the list at n5_bind_buffer_ /
  // n5_bind_offset_ (n5_bind_used_: it did). All false / SIZE_MAX / null by default.
  bool n5_l_frame_ = false;
  // quest/gbar/gbar.inc, quest/gbar/m1vs_logic.h: the night M1 gate's VS-texture hazard rule for a light mark
  // whose only refusal today is its VS texture; false unless gta4_quest_m1_vs_hazard admits.
  bool M58M1VsGate(const NativeCommand& command, uint32_t vs_mask, const NativeRenderingTarget& scope,
                   const NativeProducerDepthResolve& resolve);
  uint64_t m58_bind_walk_ = 0;  // PrepareFrameTextures binding-walk serial (stamps quest_m58_vs_walk)
  bool n5_l_or_frame_ = false;  // an L frame whose chunk O-N5 samples (the quiet reason)
  size_t n5_l_head_ = SIZE_MAX;
  size_t n5_l_due_ = SIZE_MAX;
  const NativeCommand* n5_l_carrier_ = nullptr;
  const NativeCommand* n5_l_rec_ = nullptr;
  // the re-recorded carrier's raster state, per chunk: the chunk's own window scissor rect (raw, logical px:
  // BindCommonDrawState applies it instead of the carrier's while n5_l_rec_ == &command)
  std::array<int32_t, 4> n5_l_rec_scissor_{};
  bool n5_bind_ = false, n5_bind_used_ = false;
  VkBuffer n5_bind_buffer_ = VK_NULL_HANDLE;
  VkDeviceSize n5_bind_offset_ = 0;
  void N5LLimits();
  VkShaderModule N5LampModule();
  void N5LBuildChunks(uint32_t submitted_frame);
  void N5NoteCarrier(const NativeRenderingTarget& target);
  const NativeRenderingTarget* N5CarrierTarget() const;
  uint8_t N5LPack(size_t index, const NativeRenderingTarget& target, uint32_t control, std::vector<uint32_t>& words);
  bool N5LAlloc(const std::vector<uint32_t>& words, NativeUploadAllocation& allocation);
  bool N5RecordCarrier(VkCommandBuffer command_buffer, const NativeRenderingTarget& target,
                       const NativeUploadAllocation& list, size_t chunk);
  VkPipeline N5Pipeline(const NativeCommand& command, uint32_t primitive_type, const NativeRenderingTarget& target,
                        uint32_t user_pointer_stride, bool primitive_restart_enable);
  bool N5BindUbo(VkCommandBuffer command_buffer, VkPipelineLayout layout, const NativeUploadAllocation& vertex,
                 const NativeUploadAllocation& shared);
  void N5StampSkipped(size_t index, const NativeRenderingTarget& active, uint32_t submitted_frame);
  uint32_t N5AtHead(VkCommandBuffer command_buffer, const NativeCommand& command, const NativeRenderingTarget& active,
                    size_t command_index, bool scope_ok, bool diag, uint32_t submitted_frame);
  uint32_t N5AtCommand(size_t command_index, const NativeCommand* command, bool marker);
  void N5OracleSeed(VkCommandBuffer command_buffer);
  bool N5OracleEnsureCompare();
  void N5OracleV(VkCommandBuffer command_buffer);
  void N5LOnSlotCompleted(uint32_t slot);
  void N5LEndFrame(VkCommandBuffer command_buffer);
  void N5LRelease();
  void N5NoteSeftKey();
  void N5NoteSeftImpure();  // (a sun-family lookup S-EFT refused: its module is not pure)
  // O-SEFT's pipeline facts: 1 while the sample's real draw A is recorded, 2 while its replay B is;
  // GetOrCreateDrawPipeline then hands the sample's lookup to N5CapturePipeline (one byte test; 0 by default).
  uint8_t n5_seft_capture_ = 0;
  VkPipeline N5CapturePipeline(const NativeCommand& command, uint32_t primitive_type,
                               const NativeRenderingTarget& target, uint32_t user_pointer_stride,
                               bool primitive_restart_enable);
  void N5EndFrame(VkCommandBuffer command_buffer);
  void N5FrameExit();
  void N5OnSlotCompleted(uint32_t slot);
  void N5OnFrameGpu(double ms);
  void N5WindowReset();
  void N5Log(double seconds);
  void N5Release();
  // quest/vr/gta4_vr_carblob.inc, pure logic quest/vr/gta4_vr_carblob_logic.h; gta4_quest_car_blob: the blob sun
  // shadow under the casters gta4_quest_shadow_moving leaves out of the held atlas. carblob_asm_ / carblob_frm_: the
  // dropped casters' list of the assembly frame (worker) / the frame being recorded, from QuestShadowDecisionCommand
  // op kOpCarBlob (CarBlobWorkerNote; SwapAssemblyFrame -> CarBlobSwap, ClearNativeFrameCommands -> CarBlobClear);
  // nd_after_draw -> CarBlobAfterDraw draws it right after the sun carrier
  // ps0. carblob_: the pass's Vulkan objects (recorder thread; null until the first blob frame).
  struct CarBlobState;
  std::shared_ptr<CarBlobState> carblob_;
  gta4_vr_carblob::FrameList carblob_asm_, carblob_frm_;
  bool CarBlobWorkerNote(const NativeCommand& command);
  void CarBlobSwap(bool assembly_empty);
  void CarBlobClear();
  void CarBlobAfterDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                        const NativeRenderingTarget& active, bool rendering, bool recorded);
  void CarBlobDraw(VkCommandBuffer command_buffer, const NativeCommand& command, const NativeRenderingTarget& active);
  void CarBlobRelease();
  // Lum native (quest/lum/lum_native.inc, pure logic quest/title/nd_lum_native.h; the title's
  // gta4_quest_lum_native): T2's tagged resolve -> scopes A (849 -> L1) and B (L1 -> the 5x5 level or the O-LUM
  // scratch). lum_native_: recorder thread, null until the first tagged frame.
  struct LumNativeState;
  std::shared_ptr<LumNativeState> lum_native_;
  void LumNativeAfterT2(VkCommandBuffer command_buffer, const NativeCommand& command, const ResolveCommand& resolve,
                        bool recorded, uint32_t submitted_frame);
  void LumNativeOnSlotCompleted(uint32_t slot);
  void LumNativeRelease();
  // TAA (quest/deferred/nd_taa.inc, pure logic nd_taa_logic.h; gta4_quest_taa, the VR menu TAA, setprop
  // debug.gta4.taa): an earlier port TAA v1 port (FULL, 1 / 2) or the RDR1 TAA LITE port (3) on both eyes right after
  // the final composite. taa_ stays null until TAA is first on; taa_frame_: this frame notes its depth scopes
  // (TaaNoteScope); the record loop tests command_index >= taa_due_ (the first command after the composite).
  struct TaaState;
  std::shared_ptr<TaaState> taa_;
  bool taa_frame_ = false;
  size_t taa_due_ = SIZE_MAX;
  // The clean picture under the panels (quest_stereo::HudCleanRecord): the first command after the final composite
  // `hud_clean_comp_` (after TAA), only while a panel's box is drawn; else SIZE_MAX.
  size_t hud_clean_due_ = SIZE_MAX, hud_clean_comp_ = SIZE_MAX;
  void HudCleanAtCommand(VkCommandBuffer command_buffer, uint32_t width, uint32_t height);
  // The present id of the frame being recorded (PublishFrame's callback, next to TagGuestImage; 0 = a flush present):
  // the key of the frame camera quest_xr bound to it (quest_xr::TaaFrameView).
  uint64_t taa_present_id_ = 0;
  void TaaFrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame, uint32_t width, uint32_t height,
                     const std::shared_ptr<const EnvironmentalDataV2>& environmental_data);
  // The frame's final composite (the last F6AE / 7756 / 5D2A draw, SIZE_MAX: none / temporal): TAA.
  size_t NdFinalCompositeIndex() const;
  static bool NdIsFinalCompositeDraw(const NativeCommand& c);  // (any composite-PS draw; T4 identity check)
  // quest/deferred/nd_vrs_post.inc, quest/stereo/vrs_post_logic.h; gta4_quest_vrs_post: the frame's bits, the T4
  // composite / accepted S3 fog command indices, the command hinted last, the hinted draw whose scope ends at the
  // next command (HUD guard; SIZE_MAX: none) and the kind of the hint just given.
  uint32_t vrs_post_bits_ = 0;
  size_t vrs_post_t4_ = SIZE_MAX, vrs_post_s3_ = SIZE_MAX, vrs_post_hinted_ = SIZE_MAX, vrs_post_end_ = SIZE_MAX;
  uint32_t vrs_post_kind_ = 0;
  // the kinds that reached a begin / the open scope this frame (gone=), the armed guard's kind and its scope's
  // colour target, a guard break waiting for the next begin (reopen=).
  uint32_t vrs_post_seen_ = 0, vrs_post_end_kind_ = 0, vrs_post_brk_kind_ = 0;
  const void* vrs_post_surface_ = nullptr;
  const void* vrs_post_brk_surface_ = nullptr;
  size_t vrs_post_brk_index_ = SIZE_MAX;
  void VrsPostFrameStart();
  uint32_t VrsPostHint(size_t command_index, const NativeRenderingTarget& target);
  void VrsPostBegun(VkCommandBuffer command_buffer, const NativeRenderingTarget& target);
  void VrsPostBreak(size_t command_index);
  void VrsPostMiss(size_t command_index);
  void VrsPostFrameEnd();
  void TaaNoteScope(const NativeRenderingTarget& target);
  // RecordResolve's outcomes while taa_frame_ (the X2 d810 -> 822 candidates; AppSW P2's Depth2Pick)
  void TaaNoteResolve(bool depth, bool ok, const void* source, const void* content_source,
                      const NativeTextureImage* destination, uint64_t generation);
  void TaaAtCommand(VkCommandBuffer command_buffer, size_t command_index, uint32_t submitted_frame);
  bool TaaInit();
  bool TaaEnsureResources(uint32_t width, uint32_t height);
  void TaaDestroyResources();
  bool TaaEnsureLiteResources(uint32_t width, uint32_t height);  // TAA LITE: 2 eye-image R8G8B8A8_UNORM history slots
  void TaaDestroyLiteResources();
  void TaaOnSlotCompleted(uint32_t slot);
  void TaaRelease();
  // WATER REFL WARP (quest/water/water_warp.inc, rule quest/water/water_warp_logic.h; VR menu WATER REFL TURN,
  // debug.gta4.water_warp): the kept water reflection re-projected to the frame's rotation before the first scope.
  struct WaterWarpState;
  std::shared_ptr<WaterWarpState> water_warp_;
  void WaterWarpFrame(VkCommandBuffer command_buffer, bool rendering, bool interval_kept, bool water_off,
                      bool has_water);
  bool WaterWarpInit();
  VkPipeline WaterWarpPipeline(VkFormat format, bool smooth);
  void WaterSmoothAfterResolve(VkCommandBuffer command_buffer, const NativeCommand& command, bool rendering,
                               bool recorded);  // WATER SMOOTH
  bool WaterWarpImages(VkFormat format, uint32_t width, uint32_t height);
  void WaterWarpOnSlotCompleted(uint32_t slot);
  void WaterWarpDumpRecord(VkCommandBuffer command_buffer, NativeTextureImage* texture);  // WATER DUMP
  void WaterWarpRelease();
  // TAA non-finite diagnostics (quest/deferred/nd_taa_nf.inc; args = quest/deferred/nd_taa_nf_args.inc TaaNfArgs):
  // an unconditional noinline call after the FULL resolve; gta4_quest_taa_nf 0 = returns at once.
  void TaaNfAtResolve(VkCommandBuffer command_buffer, const void* args) noexcept;
  // quest/present/present_stale.inc, pure logic present_stale_logic.h; gta4_quest_present_stale_guard,
  // _guard_max: present-stale diagnostics (always on) and the guard. Recorder thread; present_stale_ is
  // created by the first RecordNativeFrame.
  struct PresentStaleState;
  std::shared_ptr<PresentStaleState> present_stale_;
  uint8_t present_stale_selection_ = 0;  // FinishPresent: NativeCommand::quest_present_selection of this present
  bool present_stale_dirty_ = false;     // FinishPresent: NativeCommand::quest_present_dirty of this present
  uint32_t PresentStaleClock() const;  // the title frame the stamps use (starts at 1; 0 = never)
  void PresentStaleFrameStart();
  void PresentStaleFrameEnd();  // RecordNativeFrame's scope exit: a title part closes the title frame
  uint32_t PresentStaleSurfaceContentFrame(const NativeSurfaceImage& surface) const;
  void PresentStaleNoteResolve(NativeTextureImage& destination, uint32_t content_frame, uint64_t generation,
                               uint8_t kind, const NativeSurfaceImage* source = nullptr);
  void PresentStaleNoteSwap(NativeSurfaceImage& surface, NativeTextureImage& texture);
  void PresentStaleNoteSameGen();
  void PresentStaleSetDeferred(bool active);
  uint8_t PresentStaleJudge(uint32_t submitted_frame,
                            const std::shared_ptr<const NativeTextureResource>& present_source, bool temporal,
                            NativeSurfaceImage* surface, NativeTextureImage*& candidate);
  void PresentStaleAfterPresent(bool recorded);
  // quest/present/present_flash.inc, pure logic present_flash_logic.h; gta4_quest_present_flash_guard,
  // _guard_max: texture-path flash diagnostics (always on) and the guard.
  void PresentFlashNoteFbResolve(size_t command_index, size_t frame_size, uint8_t next_type, bool swap_planned);
  NativeSurfaceImage* PresentFlashSource(const NativeTextureImage& shown, bool& intact);
  uint8_t PresentFlashJudge(uint32_t submitted_frame,
                            const std::shared_ptr<const NativeTextureResource>& present_source, bool temporal,
                            NativeSurfaceImage* present_surface, uint8_t stale_action,
                            NativeSurfaceImage*& flash_surface);
  void PresentFlashAfterPresent(bool recorded);
  std::string PresentFlashReport();
  // present_flash.inc, pure logic quest/present/present_fb_dead_logic.h; gta4_quest_present_fb_consume: before a
  // write into the frontbuffer texture of `generation` that this frame's texture-path present samples, mark its
  // VkImage read for the stereo dead skip (else the write is dropped).
  void PresentFbConsume(uint64_t generation, uint8_t where);

  // quest/oracle/draw_digest.inc: the canonical digest of a finished
  // (worker-assembled) draw the plan's oracle O1 compares between the lean
  // expansion and the old command. Pure function of the command and the
  // immutable objects it references; pointers never enter it (resources by
  // handle + generation, shaders and declarations by content hash).
  struct CanonicalDrawDigestParts {
    uint64_t args = 0;       // type, draw arguments, restart, draw_id/caller, keep/drop
    uint64_t fixed = 0;      // fixed state after depth clamp, recorded hash, memo signature
    uint64_t phase = 0;      // render phase/object, dirty components, has_water, misc
    uint64_t targets = 0;    // 4 RT + DS descriptors
    uint64_t textures = 0;   // masks; per used stage handle, generation, fetch key, 24-byte fetch
    uint64_t streams = 0;    // per stream/IB handle, generation, offset, stride(s), content hash
    uint64_t constants = 0;  // booleans; VS/PS canonical bank bytes [0, upload prefix)
    uint64_t lighting = 0;   // LightingContext, field by field
    uint64_t hints = 0;      // shader/declaration identities, required streams
    uint64_t Fold() const;
  };
  // The explicit values the digest serializes, filled from the old command
  // (FillCanonicalDrawInputs) or from a lean record (ExpandLeanDraw,
  // quest/lean/lean_builder.inc): one serialization for both sides of O1.
  struct CanonicalDrawInputs {
    static constexpr size_t kMaxArgs = 12;
    struct Stage {
      uint32_t stage;
      uint32_t state_handle;  // the Set* stream's handle (pipeline_state)
      uint32_t handle;        // the captured resource's (register file)
      uint64_t generation;
      uint64_t packed_generation;
      std::array<uint32_t, 6> fetch_key;
      std::array<uint32_t, 6> fetch;
    };
    struct Stream {
      uint32_t state_handle = 0;
      uint32_t offset = 0;
      uint32_t stride = 0;
      uint32_t stride_words = 0;
      uint32_t handle = 0;
      uint64_t generation = 0;
      uint64_t content_hash = 0;
    };
    struct Bank {
      uint32_t prefix = 0;
      uint8_t available = 0;
      const uint8_t* bytes = nullptr;  // [0, prefix) when available
      bool guest_endian = false;       // old command: canonical guest-endian bank
    };
    uint32_t type = 0;
    uint8_t kept = 1;
    uint32_t arg_count = 0;
    std::array<uint64_t, kMaxArgs> args{};
    uint64_t args_extra = 0;  // UP payload / clear / non-draw bytes
    uint64_t fixed_state_hash = 0;
    uint64_t captured_fixed_hash = 0;
    uint64_t recorded_fixed_hash = 0;
    uint64_t memo_signature = 0;
    uint32_t render_phase = 0;
    uint32_t render_phase_object = 0;
    uint64_t dirty_components = 0;
    uint8_t has_water = 0;
    uint8_t temporal_composite_mode = 0;
    uint8_t temporal_instance = 0;
    uint8_t environmental = 0;
    uint32_t light_trace_id = 0;
    uint32_t light_trace_technique = 0;
    uint32_t light_trace_mode = 0;
    uint32_t half_scene_handle = 0;
    uint64_t half_scene_generation = 0;
    uint64_t environmental_hash = 0;
    std::array<SurfaceDescriptor, kRenderTargetCount + 1> targets{};
    // The draw's pipeline_state RT0-3 / DS (what the worker's resolve-swap
    // planning, reflection checks and the recorder read) and the Set*-stream DS
    // trace words SnapshotPipeline carries into it.
    std::array<SurfaceDescriptor, kRenderTargetCount + 1> state_targets{};
    uint32_t depth_stencil_trace_wrapper = 0;
    uint32_t depth_stencil_trace_caller = 0;
    uint32_t used_texture_mask = 0;
    uint32_t vertex_texture_mask = 0;
    uint32_t stage_count = 0;
    std::array<Stage, kTextureStageCount> stages;  // [0, stage_count)
    std::array<Stream, kVertexStreamCount> streams{};
    uint32_t index_state_handle = 0;
    uint32_t index_handle = 0;
    uint64_t index_generation = 0;
    uint64_t index_content_hash = 0;
    uint8_t has_shader_state = 0;
    uint32_t vertex_booleans = 0;
    uint32_t pixel_booleans = 0;
    Bank vertex_bank;
    Bank pixel_bank;
    LightingContext lighting{};
    uint32_t vertex_shader = 0;
    uint32_t pixel_shader = 0;
    uint32_t declaration = 0;
    uint64_t vertex_shader_hash = 0;
    uint64_t vertex_input_hash = 0;
    uint64_t pixel_shader_hash = 0;
    uint64_t declaration_hash = 0;
    uint32_t declaration_maximum_stream = 0;
    uint32_t required_streams = 0;
    uint8_t stream_hashes_valid = 0;
    uint64_t stream_declaration_hash = 0;
    uint64_t stream_shader_hash = 0;
  };
  static uint32_t CanonicalDrawArgs(CommandType type, const uint8_t* bytes, size_t size,
                                    std::array<uint64_t, CanonicalDrawInputs::kMaxArgs>& args);
  static void FillCanonicalDrawInputs(const NativeCommand& command, bool kept,
                                      CanonicalDrawInputs& inputs);
  static CanonicalDrawDigestParts CanonicalDrawDigestOfInputs(const CanonicalDrawInputs& inputs);
  static uint64_t CanonicalBankHash(const CanonicalDrawInputs::Bank& bank);
  static CanonicalDrawDigestParts CanonicalDrawDigestDetailed(const NativeCommand& command,
                                                              bool kept = true);
  static uint64_t CanonicalDrawDigest(const NativeCommand& command, bool kept = true) {
    return CanonicalDrawDigestDetailed(command, kept).Fold();
  }

  // gta4_quest_lean 1, quest/lean/lean_builder.inc: the lean builder in the
  // shadow of the old capture and its oracle O1. Producer state under
  // command_capture_mutex_ (null while the cvar was never on), the worker's O1
  // state on the render worker.
  static constexpr size_t kQuestLeanFixedWordCount = 38;
  static constexpr uint32_t kQuestLeanArenaSlots = 4;
  struct QuestLeanArena;
  struct QuestLeanConstantShadow;
  struct QuestLeanView;
  struct QuestLeanProducer;
  // S4 X (gta4_quest_xf): the X table's per-frame eviction and the hand-off of every owner when the producer
  // goes (lean_builder.inc).
  void QuestXfBeginFrame(QuestLeanProducer& producer, uint32_t worker_done);  // lean_builder.inc (eviction)
  void QuestXfDrain(QuestLeanProducer& producer);  // every owner to the pins (the producer goes)
  struct QuestLeanWorker;
  // What the per-device constant shadow (the producer's model of the worker's
  // ApplyShaderConstantDelta) did with one draw/clear.
  struct QuestLeanConstantResult {
    DirtyStateComponentMask changed = 0;  // constant components whose bytes changed
    bool known = false;  // the shadow knows the worker's bank state for this command
    bool drop = false;   // the worker rejects the delta (the command is dropped)
  };
  std::shared_ptr<QuestLeanProducer> quest_lean_producer_;  // command_capture_mutex_
  std::shared_ptr<QuestLeanWorker> quest_lean_worker_;      // render worker
  uint32_t quest_lean_mode_ = 0;            // command_capture_mutex_: latched at a captured Present
  bool quest_lean_capture_notes_ = false;   // command_capture_mutex_: per-handle epoch notes on
  bool quest_lean_view_suspended_ = false;  // command_capture_mutex_: a P1 mode-1 shadow sync runs
  bool quest_lean_arm_checked_ = false;     // command_capture_mutex_: the boot arming check ran
  // The last lean frame whose Present the worker processed (every O1 of that
  // frame and the frames before it is done): the producer's arena release.
  std::atomic<uint32_t> quest_lean_worker_done_{0};
  // Lane foundation (quest/lane/*.inc; gta4_quest_lane bits, default 0: every hook below is one test of a latched
  // value while off).
  // Lifetime (lane_lifetime.inc, bit 2): the last lean frame the recorder finished recording (stored after
  // PublishFrame -> RecordNativeFrame in FinishPresent, always); with bit 2 the producer's slot release, LRU and X
  // eviction wait for min(worker_done, recorder_done) (LaneLeanDone) instead of worker_done alone.
  std::atomic<uint32_t> quest_lean_recorder_done_{0};
  // Bumped at every write of shader_handles_ (RegisterShader, DestroyShaderResources): the lane's material facts
  // (shader objects resolved from a material's handles) are keyed by it (lane_facts.inc).
  std::atomic<uint32_t> shader_registry_generation_{1};
  uint32_t lane_bits_p_ = 0;   // producer latch of gta4_quest_lane (QuestLeanBeginProducerFrame)
  uint32_t lane_check_p_ = 0;  // producer latch of gta4_quest_lane_check
  bool lane_r_census_ = false;  // recorder latch: bit 1 (NdAfHeadSkip counts served members)
  // quest/lane/lane_m20.inc, bit 1, log only: the recorded frame carries the worker's would-be M2 tails (latched
  // at RecordNativeFrame's start; the recorder's head / skip hooks mark their outcome).
  bool lane_m20_r_ = false;
  // Render worker (lane_facts.inc / lane_writer.inc): the lean record whose interns serve NdAfWorkerWrite's run-key
  // hashes (bit 4; null = the old memo), whether they did, and whether NdAfWorkerWrite reports its window decision.
  const QuestLeanDraw* lane_w_rec_ = nullptr;
  bool lane_w_served_ = false;
  bool lane_w_real_on_ = false;
  // Track C (quest/ndp/ndp.inc): NdAfWorkerWrite reports each placement decision (render worker only; latched with
  // gta4_quest_c at a worker Present).
  bool ndp_af_tap_ = false;
  // NdAfWorkerWrite's early returns (gta4_quest_nd_runs off / worker ring invalid / no window ring) that cleared the
  // real writer's prev_ok without moving its `seen` counter (lane_writer.inc LanePrevValid; render worker only).
  uint64_t lane_w_resets_ = 0;
  uint32_t LaneLeanDone(uint32_t worker_done) const;  // producer: the readers' cursor (bit 2: with the recorder's)
  void LaneProducerLatch();
  void LaneProducerSlotOpen(QuestLeanArena& arena, uint32_t frame, uint32_t worker_done, bool released);
  void LaneRecorderLatch();                  // RecordNativeFrame, first thing
  void LaneRecorderDone(uint32_t lean_frame);  // FinishPresent, after PublishFrame recorded the frame
  void LaneNoteHeadSkip(const NativeCommand& member);  // NdAfHeadSkip, a member served by its head (bit 1)
  // M2-0 census and cost probe (quest/lane/lane_m20.inc; bit 1, log only).
  void LaneM20WorkerLatch();                 // worker Present: gate 1's per-frame part
  void LaneM20Break();                       // worker: every would-be tail ends (frame / span end, dropped record)
  void LaneM20Swap(bool assembly_empty);     // SwapAssemblyFrame: the would-be tails follow their frame
  void LaneM20Record(const NativeCommand& expanded);  // worker: the would-be tail classifier of one record
  // worker: one timed LaneMem build from a record's interns (false: aborted -- a span memo miss with no snapshot)
  bool LaneM20MemBuild(const void* lean_draw, const void* vs, const void* ps, uint64_t decl_hash, uint8_t mask_flags,
                       const NativePipelineState* span_src, uint32_t win, uint32_t q, uint64_t& ns, uint64_t& clk);
  void LaneM20ColdProbe(const NativeCommand& carrier, uint32_t index);  // worker: the same, before the expansion
  void LaneM20RecorderLatch();               // LaneRecorderLatch
  void LaneM20RecorderFrame();               // RecordNativeFrame after NdR3PlanFrame: frame-off reasons
  void LaneM20LiveHead(const NativeCommand& head);                      // NdAfLiveDraw, no run open
  void LaneM20LiveOpen(const NativeCommand& head, bool cut, bool gbuf);  // NdAfLiveDraw, after NdAfLiveAccept
  void LaneM20HeadGated(const NativeCommand& head);                     // NdAfHeadIssue's gate refused it
  void LaneM20HeadWalk(const NativeCommand& head, size_t head_index, const size_t* indices, uint32_t proven,
                       uint8_t why, bool gbuf);                         // NdAfHeadIssue after the walk
  void LaneM20Served(const NativeCommand& member);                      // NdAfHeadSkip
  void LaneM20FrameEnd();                    // ClearNativeFrameCommands: the frame's tally
  void LaneWorkerExpanded(const NativeCommand& carrier, uint32_t index, NativeCommand& expanded);
  void LaneWorkerDropped(NativeCommand& expanded);  // C1wFilter dropped the expansion
  void LaneWorkerWritten(NativeCommand& expanded);  // after NdAfWorkerWriteLean
  void LaneWorkerOldDraw(const NativeCommand& command);  // an old-path draw (census)
  void LaneWorkerPresent();                  // a worker Present (latch, census flush, GTA4LANE line)
  // Track C C-1 (quest/ndp/ndp.inc; gta4_quest_c, default 0): the native draw path's worker shadow -- admission +
  // NdpDraw build before the expansion, the O-NDP worker facet on check frames, the GTA4C line.
  void NdpWorkerPre(const NativeCommand& carrier, uint32_t index,
                    const std::vector<std::pair<RenderPhase, uint32_t>>& phases);
  void NdpWorkerFailed();                           // the expansion of that record failed
  void NdpWorkerDropped();                          // C1wFilter dropped it
  void NdpWorkerPost(const NativeCommand& expanded);  // after NdAfWorkerWriteLean: A-full stamp, compare, controls
  void NdpWorkerOldDraw(const NativeCommand& command);  // an old-path draw (the share's denominator)
  void NdpWorkerPresent();                          // a worker Present: tally, GTA4C line, latch
  // NdAfWorkerWrite after its placement decision while the shadow is on (ndp_af_tap_): heads placed one draw late.
  void NdpAfTap(const NativeCommand& command, bool head);
  // Track C C-1 LIVE (quest/ndp/ndp.inc worker, quest/ndp/ndp_live.inc recorder; gta4_quest_c bit 1024): admitted atlas
  // casters are not expanded; the recorder records them.
  uint32_t NdpLiveDecide(const NativeCommand& span_carrier, uint32_t index);  // worker: kNdpLive* for this record
  void NdpLiveMakeCarrier(NativeCommand& carrier);  // worker: a group's carrier (retained right after)
  uint32_t NdpLiveCarrierRetained(uint32_t act);    // worker: the carrier is the group's tail now
  void NdpLiveAppend();                      // worker: a joined record goes to the native list (no expansion)
  void NdpLiveAfterRetain(uint32_t act);     // worker: an opener / mirrored expansion was retained
  // worker: retain_assembled's bound accounting for one native draw (C-1 T1: and its texset's protection)
  void NdpLiveRetainLite(const QuestLeanDraw& lean);
  void NdpProtectTexset(const QuestLeanTextureSet& texset);  // worker (C-1 T1): retain_assembled's texture protection
  uint8_t NdpLiveFrameReason() const;        // worker Present: why a bit-1024 frame is assembled the old way
  // quest/ndp/ndp.inc; gta4_quest_c bit 16384 with 1024 | 8192: the G latch's frame reason (quest_ndp::GFrame), the
  // G decision of an admitted G record (kNdpLive*), the real writer's write of a G native.
  uint8_t NdpLiveGFrameReason() const;
  uint32_t NdpLiveDecideG();
  void NdpLiveWriteG();
  // RC-0 (quest/ndp/ndp_rc.h): worker -- a G opener's PROBE census (hfail, the dry in-group solo decision,
  // NdpRcPeekNext: record N + 1 on copies; `out` = ndp.inc NdpRcNext); recorder -- gta4_quest_c_rc's recorder latch
  // (after NdpWalkFrameLatch) and the look-ahead's 1-of-16 stamp RC-GO1: worker -- the opener's census and real solo
  // decision (true: admitted), the admitted solo's join (kNdpLive*) and its write (no window record; the writer's chain
  // breaks); recorder -- the GFAST frame gate (after the rc latch), its per-draw refusals, a solo's slow reason, a
  // GFAST native's kind on an O-CL-G sample, the W6 guard
  bool NdpRcOpener(bool cur_ok, uint8_t join, bool serial_ok, bool merge_prev, uint8_t why, const void* lean_draw);
  uint32_t NdpRcSoloAdmit(uint8_t join);
  void NdpRcSoloWrite();
  void NdpRcPeekNext(bool head, void* out);
  void NdpRcRecorderLatch(uint32_t bits);
  void NdpGFastFrameLatch();
  bool NdpGFastOk(const NativeCommand& view, size_t carrier_index, uint32_t sub, bool query);
  void NdpRcSoloSlow(uint8_t slow, bool bind);
  void NdpOclGNoteNewKind(size_t mirror_index, uint32_t draw_index, bool solo);
  bool NdpOclGEntryOpen() const;
  uint64_t NdpRcPredBegin();
  void NdpRcPredEnd(uint64_t t0, const NativeCommand& command);
  void NdLiteCarrierG(const NativeCommand& carrier);  // nd_cmd_lite_fill.inc: a G carrier's record (the opener's)
  // [c0{] C-0 slice 1 (quest/ndp/ndp_items.inc, gta4_quest_ndp bit 1): the frame item array. The five hooks are
  // noinline AND noexcept: a call that may throw is an invoke with an unwind edge inside a scope with destructors,
  // which changes the caller's PGO CFG hash as a branch would ("PGO", c0_pgo_check.py).
  void NdpItemAppendHook(const NativeCommand& command) noexcept;  // worker: retain_assembled (the gate inside)
  void NdpItemAppendCmd(const NativeCommand& command) noexcept;   // its body: the command's kCmd item
  void NdpItemSwap(bool assembly_empty) noexcept;                 // SwapAssemblyFrame (the end of NdLiteSwap)
  void NdpItemsWorkerClose() noexcept;                            // worker Present
  void NdpItemClear() noexcept;                                   // ClearNativeFrameCommands
  void NdpItemsRecorderCheck(const std::vector<NativeCommand*>& texture_commands, bool use_assembled_counts,
                             uint32_t submitted_frame) noexcept;  // PrepareFrameTextures, after NdLitePlanBegin
  // C-0 slice 2 (quest/ndp/ndp_items_shadow.inc, gta4_quest_ndp bit 1024): the shadow NdpDraw table on the items.
  void NdpItemShadowPre(const NativeCommand& carrier, uint32_t index,
                        const std::vector<std::pair<RenderPhase, uint32_t>>& phases) noexcept;  // span loop (hook)
  void NdpItemShadowBuild(const NativeCommand& carrier, uint32_t index,
                          const std::vector<std::pair<RenderPhase, uint32_t>>& phases) noexcept;  // its body
  quest_ndp::ShadowAdm NdpItemAdmit(const QuestLeanArena& arena, const QuestLeanDraw& lean,
                                    const std::vector<std::pair<RenderPhase, uint32_t>>& phases) noexcept;
  quest_ndp::NdpDraw NdpBuildIn(const void* cv_latch, const void* lean_draw, const void* mat_facts, uint32_t frame,
                                uint32_t record, uint32_t slot, uint8_t cls, uint32_t perturb);  // NdpBuild, own latch
  void NdpItemShadowX(const quest_ndp::ShadowAdm& adm, const quest_ndp::NdpDraw* ours) noexcept;  // vs gta4_quest_c
  void NdpItemShadowAttach(const NativeCommand& command, size_t pos) noexcept;  // NdpItemAppendCmd
  void NdpItemShadowSwapDrop() noexcept;                  // NdpItemSwap, before the swap
  void NdpItemShadowLatch(bool assembly_empty) noexcept;  // NdpItemSwap, after the latch
  void NdpItemsClose() noexcept;                          // NdpItemsWorkerClose's body
  void NdpItemsShadowCheck(size_t n_cmds) noexcept;       // NdpItemsRecorderCheck, a checked frame
  // [c0}]
  bool ndp_view_feed_ = false;  // recorder: the slow view of a G native joins the A-full block feed
  void NdpLiveTextureLock();                 // worker: a TextureLock sync (the rest of the frame goes the old way)
  void NdpLiveSwap();                        // SwapAssemblyFrame: the native list follows its frame
  void NdpLiveClear();                       // ClearNativeFrameCommands
  void NdpAfLiveBreak();                     // NdAfWorkerWrite, first thing while ndp_af_break_ (O-CL groups)
  // Recorder (ndp_live.inc): the record view of one native draw (two views alternate: a pointer a hook took for one
  // draw never names the next one); null = its arena slot was reopened (stale).
  // C-1 T1 (bit 8192): `source` = the draw's binding source (a holder, ndp_bind.inc; null = the opener); `no_source` =
  // it has none (the view's bindings are refused: BindCommonDrawState rejects it, counted fail_hold).
  // `g` = a G carrier's native (its boolean stamp: quest_ndp::GViewBoolStamp; false: the NDP stamp, as before).
  const NativeCommand* NdpFillView(const quest_ndp::NdpDraw& draw, const NativeCommand& opener,
                                   const NativeCommand* source, bool no_source, bool fresh_versions, bool g = false);
  void NdpForgetViewHooks();  // recorder: per-draw hook pointers that name a view are cleared (slow path, next draw)
  // C-1 T1 step 3 (ndp_live.inc, factored out of NdpFillView): the record of a native draw (null: stale), the
  // material layout's state object.
  const QuestLeanDraw* NdpRecordOf(const quest_ndp::NdpDraw& draw) const;
  struct NdpRecMat;
  NdpRecMat* NdpRecMatOf(const quest_ndp::NdpDraw& draw, const QuestLeanMaterial& material,
                         const NativeVertexDeclaration* worker_declaration,
                         const std::shared_ptr<const void>& worker_declaration_keep, uint32_t registry);
  void NdpLiveRecorderFrame(uint32_t bits, bool has_native);  // RecordNativeFrame, before the loop: latch, line
  // quest/ndp/ndp_live.inc; the G class latched: the recorder's G census (c1g side=r): a recorded frame's quiet
  // reason (quest_ndp::kNqCount: quiet), one command of the record loop.
  void NdpGCensusFrame(uint8_t not_quiet_reason);
  // S2b (quest/ndp/ndp.inc): the worker-side target-set G class (NdClassifyDraw's rules on the records' / commands'
  // descriptors, in assembly order) and the recorder's check of it
  uint8_t NdpGTgtRecord(const void* lean_draw);            // worker: one lean record's class (quest_ndp::GTgtCls)
  void NdpGTgtCommand(const NativeCommand& command);       // worker: an old-path draw advances the sets
  void NdpGTgtReset();  // worker: a TextureLock recorded / a device reset dropped the partial frame
  void NdpGReflNote(const NativeReflectionTarget& target);  // worker: a reflection registered (its registry copy)
  void NdpGReflErase(uint32_t resource);                    // worker: a release erases the copy's aliases
  void NdpGReflClear();                                    // worker: a device reset cleared the registrations
  void NdpGClsCheck(const NativeCommand& command, bool gbuf);  // recorder (NdAfRunClass, the feed): the marks' check
  bool ndp_g_census_r_ = false;  // recorder: this recorded frame counts the target-set G draws (census)
  // S2 (quest/ndp/ndp.inc / ndp_live.inc): O-CL-G sampling and the G checks
  void NdpLiveAppendGMirror();                           // worker: a mirrored G group's native (its expansion retained)
  void NdpGMirrorChecks(const NativeCommand& expansion);  // worker: the decision / facts checks against the mirror
  void NdpGOclFrame(uint32_t alt);                       // recorder: a frame with 16384 and the O-CL bit
  void NdpGOclCarrier(uint32_t natives, uint32_t alt);   // recorder: a sampled G carrier
  void NdpGOclNote(uint32_t what);                       // recorder: a mirrored expansion skipped / drawn / span broken
  void NdpGCensusCmd(const NativeCommand& command, bool not_quiet, bool due);
  bool NdpOclEnsure(const NativeSurfaceImage& atlas);  // O-CL twins + compare objects
  void NdpOclS(VkCommandBuffer command_buffer, NativeSurfaceImage& atlas);  // seed T_B from the real atlas
  // Path B = the production carrier walk with its scope on T_B: begin (returns the NC victim or UINT32_MAX), end (the
  // drawn count), abort (a draw left the fast path: the sample is skipped, A draws the group).
  // (C-1 T1: `nct_victim` = NC-T's textured victim, UINT32_MAX none; then the returned drop victim is UINT32_MAX)
  static bool NdpPsDepthPure(const void* ps);  // NC-T eligibility (quest/ndp/ndp_live.inc)
  uint32_t NdpOclBBegin(VkCommandBuffer command_buffer, const NativeCommand& carrier, const NativeCommand& opener,
                        uint32_t& nct_victim);
  void NdpOclFieldCheck(const NativeCommand& carrier, size_t carrier_index, bool g = false);  // [rc~] void NdpOclFieldCheck(const NativeCommand& carrier, size_t carrier_index);  // C-1 T1: holders vs mirrored expansions
  void NdpOclBEnd(VkCommandBuffer command_buffer, uint32_t drawn);
  void NdpOclBAbort(VkCommandBuffer command_buffer, uint8_t why);
  VkImageView NdpOclTwinView() const;  // T_B's attachment view (B's draws name it as the target's depth view)
  void NdpOclV(VkCommandBuffer command_buffer);  // T_A <- real atlas, compare dispatch
  void NdpOclSkip(uint8_t why);
  void NdpOclOnSlotCompleted(uint32_t slot);
  void NdpLiveRelease();                     // device teardown (NdDestroyObjects)
  bool ndp_af_break_ = false;   // worker: the next A-full decision after a mirrored expansion starts a new chain
  bool ndp_af_mirror_ = false;  // worker: the decision in progress is a mirrored expansion's
  std::array<std::unique_ptr<NativeCommand>, 2> ndp_view_;  // recorder: the record views (never queued / retained)
  uint32_t ndp_view_i_ = 0;                    // recorder: the view NdpFillView filled last
  std::array<uint32_t, 2> ndp_view_fetch_mask_{};  // recorder: the stages whose fetch words each view holds (C-1 T1 6a)
  const NativeCommand* ndp_view_cmd_ = nullptr;  // recorder: the view the loop body records now (slow path), else null
  uint32_t ndp_sht_events_ = 0;  // recorder: SH1 drops / outside work of the old body (O-CL: none between S and V)
  std::vector<std::shared_ptr<NdpRecMat>> ndp_rec_mats_;  // recorder: pipeline-state objects per material layout
  NdpRecMat* ndp_rec_mat_last_ = nullptr;
  std::array<std::shared_ptr<NativeShaderState>, 2> ndp_view_shader_;  // recorder: the views' shader snapshots
  std::array<std::shared_ptr<ConstantStateVersion>, 2> ndp_view_vs_, ndp_view_ps_;
  struct NdpOcl;
  std::shared_ptr<NdpOcl> ndp_ocl_;  // recorder: O-CL twins, compare objects, the pending sample
  // S2 pixels (quest/ndp/ndp_g_oracle.inc): the O-CL-G pixel compare on the O-G twins (A = the visible production /
  // identity arm, B = the span on the old path), its controls and GPU time trip; the worker's sample book (ndp.inc) and
  // its run-sample break.
  struct NdpOclG;
  std::shared_ptr<NdpOclG> ndp_oclg_;  // recorder: twins, compare objects, trip pool, the sample / pending readback
  bool ndp_oclg_on_ = false;           // recorder: this frame has an O-CL-G sample (the hooks run)
  bool NdpOclGFrameBegin(uint32_t alt);
  uint32_t NdpOclGLoopTop(size_t command_index, size_t merged_up_until, bool pending_clear);  // 1: V due
  bool NdpOclGAtDraw(VkCommandBuffer command_buffer, const NativeCommand& command, const NativeRenderingTarget& target,
                     size_t index, bool view, bool mirror, const NativeRenderingTarget* mirror_target, bool in_scope,
                     bool n2_fresh, bool diag, bool quiet);  // true: S due
  void NdpOclGS(VkCommandBuffer command_buffer);
  void NdpOclGAfterDraw(size_t count, bool recorded);
  void NdpOclGNoteSkipped(size_t index);
  void NdpOclGCarrier(const NativeCommand& carrier, size_t carrier_index, uint32_t alt, uint32_t proven);
  // (S2 integration of stages C + D): O-CL-G entries of the natives a head's walk drew, walk samples (a span opens at
  // the walk's head: gta4_quest_c_oclg_walk), the look-ahead's span stop, the bulk skip's O-CL-G refusal. Off (no
  // O-CL-G sample in the frame): never called / one bool.
  bool ndp_oclg_walk_ = false;  // recorder: this frame's O-CL-G samples are walk samples (NdpOclGWalkLatch)
  void NdpOclGWalkLatch(bool walk_frame);
  bool NdpOclGWalkStop(size_t head, size_t j) const;
  bool NdpOclGArmed() const;
  bool NdpOclGIsGMirror(size_t i) const;  // inside a sampled G carrier's mirror range
  bool NdpOclGBulkCrosses(size_t lo, size_t hi) const;
  void NdpOclGNoteWalked(size_t carrier_index, uint32_t k, uint32_t proven, const NativeRenderingTarget* mirror_target);
  // SDC: a native an SDC head run drew in its merged segment, noted for a sampled carrier
  void NdpOclGNoteRunMember(size_t carrier_index, uint32_t k, const NativeRenderingTarget& a_target,
                            const NativeRenderingTarget* mirror_target);
  void NdpOclGNoteBulk(size_t first, size_t n);
  bool NdpOclGNctHit(size_t carrier_index, uint32_t k) const;
  uint8_t NdpOclGKindOf(size_t i) const;
  static uint8_t NdpOclGKindOfCmd(const NativeCommand& c);  // (V's kind of one command)
  uint8_t NdpOclGPredW() const;  // the worker: the G opener decided now's predecessor kind (GPredOf)
  bool NdpOclGPlanned(size_t lo, size_t hi) const;
  bool NdpOclGTripInit();
  void NdpOclGV(VkCommandBuffer command_buffer);
  void NdpOclGSkip(uint8_t why);
  void NdpOclGTripClose(VkCommandBuffer command_buffer, uint8_t why);  // a refused, timed sample
  void NdpOclGRefuseIn(uint8_t why);  // refused after S inside a scope: the trip is owed
  void NdpOclGFrameEnd(VkCommandBuffer command_buffer);  // after the loop: an owed / open trip
  void NdpOclGOnSlotCompleted(uint32_t slot);
  void NdpOclGRelease();
  // : O-CL-G visibility -- one occlusion query per queried draw (B's natives / the controls' victims; B2: the drop
  // victims alone over B's result), per eye through the stereo tape
  void NdpOclGVisBegin(VkCommandBuffer command_buffer, size_t index);  // NdOgReplayEntries (vis), inside the scope
  void NdpOclGVisEnd(VkCommandBuffer command_buffer, bool recorded);
  void NdpOclGVisVictims(VkCommandBuffer command_buffer, const std::vector<NdOgEntry>& victims);  // B2 (drop)
  void NdpGOclRunBreak();  // worker: a clear / resolve / depth handoff ends an open run sample
  // Track C C-1 T1 (quest/ndp/ndp_bind.inc; gta4_quest_c bit 8192 with 1024): binding holders of textured native draws,
  // prepared by PrepareFrameTextures' UNCHANGED draw body at their carrier's walk index (never in texture_commands).
  // Recorder only.
  std::deque<NativeCommand> ndp_hold_pool_;          // the holders (stable addresses; refilled from 0 per PFT call)
  std::deque<NativePipelineState> ndp_hold_states_;  // ... each one's own pipeline-state object
  uint32_t ndp_hold_used_ = 0;                       // holders built by the last PFT call
  std::vector<int32_t> ndp_bind_src_;  // per native draw of the recorded frame: holder index, kSrcOpener or kSrcNone
  uint64_t ndp_bind_serial_ = 0;       // the native list (swap serial) ndp_bind_src_ was built for
  bool NdpPftBegin();                  // PFT entry: true for a frame the worker assembled with bit 8192
  int32_t NdpFillHolder(const quest_ndp::NdpDraw& draw, const QuestLeanDraw& lean, int32_t at = -1,  // [rc~] int32_t NdpFillHolder(const quest_ndp::NdpDraw& draw, const QuestLeanDraw& lean);
                        uint32_t registry_at = 0);
  uint32_t NdpBuildCarrierHolders(const NativeCommand& carrier, const NativeCommand* opener);
  const NativeCommand* NdpBindSourceOf(uint32_t draw_index, bool& none) const;  // record loop: null = the opener
  // RC-P1 (quest/ndp/ndp_bind.inc, std-only rules quest/ndp/ndp_rc.h): the in-frame holder alias. A G carrier's holder
  // slots are reserved at its PFT visit and decided at their own visits (aliased to the P4a in-frame source, or filled
  // then); ndp_p1_ = the slots' states (null until the first P1 call), ndp_p1_pft_ = the last PFT call ran P1
  // (NdpBindSourceOf reads the states only then). Recorder only.
  struct NdpP1;
  std::shared_ptr<NdpP1> ndp_p1_;
  bool ndp_p1_pft_ = false;
  int32_t NdpP1Reserve(const quest_ndp::NdpDraw& draw, const QuestLeanDraw& lean);
  int NdpP1Visit(uint32_t slot, const QuestLeanBindWalk& walk, bool full_only, bool census, const NativeCommand*& source,
                 QuestLeanBindEntry*& entry);
  void NdpP1InFrameHit(const QuestLeanBindWalk& walk, QuestLeanBindEntry& entry);
  bool NdpP1InputsEqual(const QuestLeanDraw& lean, const NativeCommand& source) const;
  uint8_t NdpP1AuditCounts(const NativeCommand& source, uint64_t& scanned) const;  // kP1Audit (ndp_p1_audit.inc)
  const NativeCommand* NdpP1SourceOf(uint32_t slot, bool& none) const;  // NdpBindSourceOf's P1 part (null: the slot)
  bool NdpP1AliasOf(uint32_t draw_index) const;                          // Native `draw_index` is of the alias kind
  // S1 (quest/ndp/ndp_sh.inc, std-only planner quest/ndp/ndp_sh.h; gta4_quest_c bit 32768 with 1024, as built): the
  // carrier walk's natives that link are drawn as A-full SH3 segments (members deferred, record windows filled by GPU
  // copies in A-full's pre-command buffer). Recorder thread. Off (no 32768): ndp_s1_frame_ false and ndp_sh_ null; the
  // walk tests one bool per native draw.
  struct NdpSh;
  std::shared_ptr<NdpSh> ndp_sh_;
  // quest/ndp/ndp_g_walk.inc; gta4_quest_c bit 16384 with 1024 | 8192 and gta4_quest_c_g bit 2: the recorder head walk
  // across G carriers -- the look-ahead continues into a G carrier's natives (nd_af_runs.inc), the head proves them on
  // their views (NdAfHeadProveNative) and draws them in its merged segment, the carrier block skips the proven prefix
  // (NdAfHeadSkipCarrier). Recorder thread; off (no walk frame): ndp_walk_frame_ false and every hook below is one bool
  // test.
  bool ndp_walk_frame_ = false;       // this recorded frame walks across G carriers (NdpWalkFrameLatch)
  bool ndp_walk_memo_ = false;        // ... with the pipeline memo in the native proof (gta4_quest_c_g bit 4)
  bool ndp_walk_bulk_ = false;        // ... with the bulk skip of expanded command members (gta4_quest_c_g bit 8)
  bool ndp_walk_check_ = false;       // ... a CPU-twin check frame (gta4_quest_c_g_check)
  bool ndp_walk_lost_open_ = false;   // a kSlowG native passed: expanded draws until the next run start are merge_lost
  uint32_t ndp_walk_alt_ = 1;         // gta4_quest_c_oclg_alt (0: the identity arm draws a sample's mirrors, skips natives)
  // RecordNativeFrame, before the loop; `oclg_alt` = the frame's one read of gta4_quest_c_oclg_alt
  void NdpWalkFrameLatch(uint32_t bits, bool has_native, bool quiet, bool p5_frame, uint32_t oclg_alt);
  void NdpWalkFrameEnd();                                                              // ... after it
  bool NdpWalkCarrier(const NativeCommand& carrier) const;  // a G carrier the walk may enter (look-ahead)
  const void* NdpWalkNativeAt(const NativeCommand& carrier, uint32_t sub, uint32_t& window, uint32_t& q) const;
  void NdpWalkFirstStamp(const NativeCommand& carrier, uint32_t& window, uint32_t& q, uint32_t& vs_off,
                         uint32_t& serial) const;  // NdAfPlacedOf across a carrier
  // the sample stop (7a), counted stop[opener-member]; 0 member, 1 stop, 2 transparent (a production-arm mirror on a
  // walk-sample frame), and the walk-sample span stop for a run headed at `head` (stop_span)
  uint8_t NdpWalkStopsBefore(size_t head, size_t index);
  bool NdpWalkTransparent(size_t index) const;      // the walk passes this command like a marker
  void NdpWalkNotePred(uint32_t natives);           // a prediction with native items
  void NdpWalkNoteCmd(const NativeCommand& command, bool run_start);  // merge_lost after a kSlowG native
  void NdpWalkBegin(const NativeCommand& head, const NativeRenderingTarget& target, VkPipeline pipeline);
  bool NdpWalkPipeEq(const NativeCommand& command, uint32_t primitive_type, const NativeRenderingTarget& target,
                     VkPipeline pipeline);  // the native proof's pipeline check with the pipe memo (c_g bit 4)
  uint8_t NdAfHeadProveNative(size_t carrier_index, uint32_t sub, uint64_t exp_page, uint64_t exp_rest,
                              const NativeCommand& head, const NativeRenderingTarget& target, VkPipeline pipeline);
  void NdpWalkEnd(size_t head_index, uint32_t proven, uint32_t natives, uint8_t why, size_t stop_index,
                  uint32_t stop_sub, const size_t* indices, const uint32_t* n_native, size_t count);  // (head)
  uint32_t NdAfHeadSkipCarrier(const NativeCommand& carrier, size_t command_index);  // nd_af_head.inc
  size_t NdAfHeadSkipBulk(size_t command_index);                                     // nd_af_head.inc (c_g bit 8)
  // The carrier block: the walk's outcome for this carrier (its kSlowG natives' fb reason) and the skipped natives.
  void NdpWalkWindowLog();                           // NdpLiveRecorderFrame's window step: the c1g-walk line
  void NdpWalkNoteCarrier(uint32_t natives);
  void NdpWalkNoteSlowG(size_t carrier_index, uint32_t sub, bool quiet);
  void NdpWalkNoteSkipped(uint32_t n, bool lost);
  void NdpWalkNoteBulk(size_t members, uint8_t refused);
  void NdpWalkNoteMergeStop();                       // the old loop's DIP merge stopped at a G carrier
  void NdpWalkNoteNoWalk(uint8_t why);               // a prediction with natives not walked (GNoWalk)
  void NdpWalkRestDiff(const NativeCommand& view, const NativeCommand& head, const NativeRenderingTarget& target,
                       size_t carrier_index, uint32_t sub);  // a sampled rest_x refusal's key-word groups
  bool ndp_s1_frame_ = false;                       // this recorded frame runs S1 (NdpShFrameLatch)
  std::vector<const NativeCommand*> ndp_s1_a_;      // O-CL path A of an S1 sample (sorted; NdAfRunClass: none)
  const NativeCommand* ndp_s1_single_ = nullptr;    // the native single RecordIndexedPrimitive draws now (NdpShAtDraw)
  void NdpShFrameLatch(uint32_t bits, bool has_native, bool quiet);  // RecordNativeFrame, before the loop
  void NdpShFrameEnd();                                              // ... after it
  void NdpShWalkBegin(const NativeCommand& carrier, const NativeCommand* opener, bool first);  // carrier block entry
  bool NdpShVisit(const quest_ndp::NdpDraw& d);  // every native reached: the R7 masks' record chain (true: follows)
  // A fast native at the deferral point: kShWhyCount = deferred (the caller `continue`s), else why not (a single).
  uint8_t NdpShTryDefer(const NativeCommand& view, const quest_ndp::NdpDraw& d, uint32_t ndp_di,
                        const NativeRenderingTarget& target, bool ring_ok, bool b);
  void NdpShFlush(VkCommandBuffer command_buffer, bool b);  // the pending chain's segments (before any emitter)
  void NdpShBeforeSingle(const NativeCommand& view, const quest_ndp::NdpDraw& d, uint32_t ndp_di,
                         const NativeRenderingTarget& target, bool ring_ok, bool b);
  // RecordIndexedPrimitive, at the single's draw (its binds done): the head capture; true = S1 took the draw.
  bool NdpShAtDraw(VkCommandBuffer command_buffer, const NativeCommand& command, VkPipeline pipeline,
                   uint32_t drawn_count, const uint8_t* index_bytes, uint32_t index_count, uint32_t first_index,
                   int32_t base_vertex, VkIndexType index_type, const bool* required_streams);
  void NdpShAfterSingle(const NativeCommand& view, bool recorded, bool b);
  void NdpShCarrierEnd(VkCommandBuffer command_buffer, bool b);  // the while loop's exit: flush, feed run end
  void NdpShSampleA(size_t first_index, uint32_t count);         // O-CL: path A's commands (NdAfRunClass: none)
  void NdpShNoteAMembers(uint64_t members);                      // SH3 members inside an A range (must 0)
  uint32_t NdpOclS1Neg() const;  // ndp_live.inc: the O-CL sample's S1 negative control (NdAfNegControl neg)
  void NdpOclS1Note(uint64_t members, uint64_t segments, uint64_t seg2, uint64_t nc_segments);  // B's S1 segments
  bool NdpShHasCopies() const;                       // NdAfBlockSubmitList: this frame has record-window writes
  void NdpShRecordInto(VkCommandBuffer pre_command_buffer);  // ... recorded into A-full's pre-command buffer
  void NdpShCopiesLost();                            // ... whose pre-command buffer failed (must-zero s1_lost)
  void NdpShRecordCommitted(VkCommandBuffer cb);     // ... whose pre-command buffer ended (c1sh copy bytes / windows)
  bool NdpShObjects();                               // the slots' window buffers and sets (first S1 latch)
  void NdpShRelease();                               // device teardown
  // GATHER (gta4_quest_c_sh_cost bit 16384): its pipeline / op tables / timestamps (first latch with the bit), the
  // dispatch in NdpShRecordInto (false: the frame takes the copies, the reason staged), the slot's last committed
  // gather frame read back (GPU time, trip, byte check), the O-CL control voided by a fallback.
  bool NdpShGatherObjects();
  bool NdpShGatherInto(VkCommandBuffer pre_command_buffer, uint64_t& check_ns);
  void NdpShGatherSlotDone(uint32_t slot);
  // GS, after the frame's vkQueueSubmit of `list` succeeded (the gather readback is valid)
  void NdpShSubmitted(const std::array<VkCommandBuffer, 2>& list);
  void NdpShGaLatch();    // NdpShFrameLatch -- a committed gather buffer that never submitted
  void NdpOclS1GatherVoid(uint64_t frame);  // ndp_live.inc (frame: the sample's, g_ndp_r_frame when it was marked)
  //: gta4_quest_c_sh_diag / _cost / _fix latched per S1 frame (false / 0
  // otherwise: nothing below runs without 32768), F4's closed-submit loss, the D3 source hash, the D4 / D5 results of
  // a sample after its slot's fence, the A facts handed to the feed (an NdDrawFacts, opaque here; null = compute).
  bool ndp_sh_diag_ = false;
  uint32_t ndp_sh_cost_ = 0, ndp_sh_fix_ = 0;
  const void* nd_af_pre_facts_ = nullptr;
  void NdpShUnsubmitted(bool closed);  // NdAfBlockSubmitList: a pending frame that cannot reach this list (F4)
  quest_ndp::ShRestVal NdpShSharedRest(const NativeCommand& view, const NativeRenderingTarget& target);  // cost C
  bool NdpShPipeKey(const NativeCommand& view, uint32_t primitive_type, const NativeRenderingTarget& target,
                    std::array<uint64_t, 14>& key) const;  // cost D
  bool NdpShPipePlain() const;
  uint64_t NdpShSrcHash(const NativeCommand& command, uint32_t stream, uint32_t start_index, uint32_t index_count,
                        int32_t base_vertex) const;  // D3 (std-only inputs: the payloads of the draw's own span)
  void NdpShDiagSlotDone(uint32_t slot, uint64_t frame, quest_ndp::ShDiag& d);  // D4 / D5 (NdpOclOnSlotCompleted)
  void NdpShDiagSegments(uint64_t sample, const quest_ndp::ShDiag& d);           // D6 (a DIFF sample)
  // `perturb` = a quest_ndp::NcKind + 1 for an input control (0 = the real build).
  quest_ndp::NdpDraw NdpBuild(const void* lean_draw, const void* mat_facts, uint32_t frame, uint32_t record,
                              uint32_t slot, uint8_t cls, uint32_t perturb);
  quest_ndp::NdpCheck NdpFromExpansion(const NativeCommand& expanded) const;
  void NdpLiteFactsOfRecord(const void* lean_draw, const void* mat_facts, NdLiteFacts& facts, uint32_t perturb) const;
  void NdpControl(uint32_t stratum, const void* control_source);  // one control on a draw that compared equal
  // NdAfWorkerWrite, bit 4 (`command` = the expansion: check frames compare with it BEFORE serving).
  bool LaneWorkerHashes(const NativeCommand& command, uint64_t& target, uint64_t& core, uint32_t& ref);
  void LaneWorkerRealPlace(bool link, bool placed, bool head, bool open_window, uint64_t start, uint32_t q,
                           uint32_t nwin, uint32_t offset, const uint8_t* window, uint32_t regs);  // bit 8
  void LaneWriterPre();                                    // lane_writer.inc: the real cursor before the step
  // lane_writer.inc LaneRecIn: the record-made A-full writer decision on a given writer's list map / previous draw /
  // cursor (the shadow's or the real one's; nothing of the decision state moves).
  void LaneRecordDecision(void* lane_rec_in) const;
  // lane_facts.inc: the record part of LaneWorkerExpanded for a record the native G path decides (no expansion): a
  // LaneCur (`cur_out`) from the record, its material's shader objects / declaration hash and the NdCmd-mask chain the
  // expansion would have used (quest_lean_worker_->nd_masks_next). False: not usable.
  bool LaneRecordFill(const void* lean_draw, uint32_t frame, uint32_t record, uint32_t slot, const void* vs,
                      const void* ps, uint64_t decl_hash, void* cur_out);
  void LaneWriterCompare(const NativeCommand& expanded);   // lane_writer.inc: shadow decision vs the real one
  void LaneCensusRecord(const NativeCommand& expanded, bool dropped);  // lane_census.inc
  void LaneCensusSpan(uint32_t records, uint32_t failed);  // lane_census.inc: a span's records / failed expansions
  static QuestLeanArena* QuestLeanArenas();
  bool QuestLeanReadFixedRaw(std::span<const uint8_t> device_state,
                             std::array<uint32_t, kQuestLeanFixedWordCount>& raw) const;
  void QuestLeanScratchReset();
  void QuestLeanArmCheck();
  void QuestLeanViewNoteSet(CommandType type, const void* command);
  void QuestLeanViewRegisterDeclaration(const RegisterVertexDeclarationCommand& declaration);
  void QuestLeanOnProducerPresent(NativeCommand& present);
  void QuestLeanBeginProducerFrame();
  void QuestLeanOnCapturedCommand(NativeCommand& command, const void* title_command,
                                  size_t title_command_size);
  void QuestLeanApplyConstants(const NativeCommand& command, QuestLeanConstantResult& result);
  uint32_t QuestLeanEligible(const NativeCommand& command) const;
  void QuestLeanTryCaptureDraw(NativeCommand& command, const void* title_command,
                               size_t title_command_size, const QuestLeanConstantResult& constants);
  void ExpandLeanDraw(const QuestLeanDraw& lean, CanonicalDrawInputs& inputs) const;
  void QuestLeanCheckO1(NativeCommand& command, bool old_kept);
  void QuestLeanOnWorkerPresent(const NativeCommand& present);
  static std::string QuestLeanO1Detail(size_t part, const CanonicalDrawInputs& old_inputs,
                                       const CanonicalDrawInputs& lean_inputs);

  // gta4_quest_lean 2, quest/lean/lean_builder.inc: live lean capture. Eligible
  // draws are captured only by lean (no ValidateAndCopyCommand, nothing
  // queued); their records ride as spans on the next queued command (or a
  // kQuestLeanFlushCommand carrier) and the worker expands each into a pooled
  // NativeCommand. Producer state under command_capture_mutex_.
  //
  // Dirty words of the lean draws since the last old draw/clear/UP of each
  // device: ORed into that command's dirty_state before its capture, so the
  // worker's banks (stale during lean runs) get every group lean consumed.
  std::vector<std::pair<uint32_t, NativeDirtyWords>> quest_lean_dirty_since_old_;
  // The accumulator QuestLeanDeliverDirty just ORed into a command (device 0:
  // none), put back by QuestLeanRestoreDirty when that command is rejected.
  uint32_t quest_lean_delivered_device_ = 0;
  NativeDirtyWords quest_lean_delivered_words_{};
  DirtyStateDelta quest_lean_dirty_delta_;     // command_capture_mutex_ (live capture scratch)
  DirtyDeltaScratch quest_lean_dirty_scratch_;  // command_capture_mutex_
  // Set while the audit's scratch ValidateAndCopyCommand runs (only
  // idempotent cache fills: no device snapshot cache, no stats notes, a
  // complete semantic constant capture).
  bool quest_lean_audit_scratch_ = false;
  // The first record of the current arena slot not attached to a carrier yet,
  // and how many records were captured since the last carrier.
  uint32_t quest_lean_span_first_ = 0;
  uint32_t quest_lean_records_since_carrier_ = 0;
  // The producer constant ring region (allocated at InitializeWorkerConstantRing
  // when gta4_quest_lean was 2 at launch): kQuestLeanRingSegments segments of
  // quest_lean_ring_segment_bytes_ after the worker's segments, in the same
  // VkBuffer. Published once (release), read by the producer.
  static constexpr uint32_t kQuestLeanRingSegments = 8;
  std::atomic<bool> quest_lean_ring_armed_{false};
  // gta4_quest_title_opt bit 4, quest/cpu/title_opt.inc: a copy of quest_lean_ring_armed_ on a cache line of its own
  // (the flag shares its line with quest_lean_ring_completed_ and the slot stamps other threads write). Stored after
  // the flag when arming and before it when disarming, so mirror => armed; the live capture's per-draw test reads it
  // relaxed (the frame's ring mapping was acquired at QuestLeanBeginLiveFrame).
  struct alignas(64) QuestTitleArmedLine {
    std::atomic<bool> armed{false};
  };
  QuestTitleArmedLine quest_title_armed_line_;
  uint64_t quest_lean_ring_base_ = 0;           // byte offset of segment 0 in the ring
  uint64_t quest_lean_ring_segment_bytes_ = 0;  // bytes per producer segment
  // Ring fence: the newest lean frame whose GPU work completed (atomic max,
  // serial compare), its waiters, the lean frame each frame slot's last
  // submission recorded (stamped at the submission, published when the slot's
  // submission completed), and the lean frame the recorder is recording.
  std::atomic<uint32_t> quest_lean_ring_completed_{0};
  std::mutex quest_lean_ring_mutex_;
  std::condition_variable quest_lean_ring_condition_;
  std::array<std::atomic<uint32_t>, 2> quest_lean_slot_frame_{};  // NativeFrameContextRing::kSlotCount
  std::array<std::atomic<uint64_t>, 2> quest_lean_slot_submission_{};
  std::atomic<uint32_t> recording_lean_frame_{0};
  // Worker (P3, filled by the span expansion): spans expanded into the frame
  // being assembled / the frame being recorded (swapped with the frames).
  std::vector<QuestLeanSpanEntry> quest_assembly_lean_spans_;
  std::vector<QuestLeanSpanEntry> quest_frame_lean_spans_;
  // A queued command's dirty words, ORed with the device's lean accumulator
  // (copied into `storage` when there is one): SubmitTitleCommand.
  const void* QuestLeanDeliverDirty(const void* title_command, size_t title_command_size,
                                    uint8_t* storage, size_t storage_size);
  void QuestLeanRestoreDirty();
  void QuestLeanAccumulateDirty(uint32_t device, const NativeDirtyWords& words);
  bool QuestLeanCaptureLive(const void* title_command, size_t title_command_size);
  void QuestLeanBeginLiveFrame(QuestLeanProducer& producer, QuestLeanArena& arena);
  // The worker's depth-clamp edit of a draw's decoded fixed state (the render
  // worker's draw case, the lean capture and the P3 audit share it).
  static void ApplyWorkerDepthClamp(NativeFixedFunctionState& state,
                                    uint32_t active_color_target_mask,
                                    const LightingContext& lighting);
  void QuestLeanAttachSpan(NativeCommand& command);
  void QuestLeanEmitFlushCarrier();
  uint32_t QuestLeanLatchMode(uint32_t requested);
  void QuestLeanRingStampSubmission(uint32_t slot, uint64_t submission);
  void QuestLeanRingPublishCompleted(uint64_t completed_submission);
  // The generations StampQuestProducerProtection would publish for these
  // resources (and their packed sources), to the producer epoch set of the
  // current epoch (command_capture_mutex_; per-resource epoch dedupe).
  void QuestProducerProtect(const NativeTextureResource* const* resources, size_t count);

  // P3 worker half (gta4_quest_lean 2, quest/lean/lean_builder.inc): RenderWorkerMain
  // expands the span a command carries right after taking it, before its modern-frame
  // flag, the recorder-sync swap, the rest of its pending_state and its own switch.
  // Render worker only.
  //
  // The records of the span that are valid (0: a stale / foreign span, counted).
  uint32_t QuestLeanBeginSpan(const NativeCommand& carrier);
  // The offset into the carrier's pending_state the worker must have applied
  // before expanding record `index` of its span (clamped to the carrier's
  // pending_state; an offset past it or below `applied` counts PENDING-CLAMP).
  size_t QuestLeanSpanPendingOffset(const NativeCommand& carrier, uint32_t index, size_t applied);
  // One record as a pooled draw, filled like the old path's draw after the
  // worker's switch (against the current pipeline_state_ and phase stack);
  // false: not expanded (counted, must stay 0).
  bool QuestLeanExpandRecord(const NativeCommand& carrier, uint32_t index,
                             const std::vector<std::pair<RenderPhase, uint32_t>>& phases,
                             NativeCommandPool<NativeCommand>::Owner& out);
  void QuestLeanEndSpan(const NativeCommand& carrier, uint32_t insert_index, uint32_t expanded);
  // Audit frames: oracle O1 of an expansion against the producer's scratch
  // ValidateAndCopyCommand of the same title command.
  void QuestLeanAuditO1(const NativeCommand& expanded, NativeCommand& old, const QuestLeanDraw& lean);
  // An old draw / clear / UP (ApplyShaderConstantDelta) or a device reset:
  // the next expansion takes a new shader_state (the old path's sharing rule).
  void QuestLeanNoteOldConstantCommand() { quest_lean_last_was_lean_ = false; }
  // ApplyPendingStateCommands of [begin, end) only (whole commands); returns
  // the offset where it stopped (end, unless a header straddled it).
  size_t ApplyPendingStateCommands(const std::vector<uint8_t>& pending, size_t begin, size_t end);
  // A pending-state range that did not stop exactly at a record's offset
  // (or a carrier's end): the interleave protocol broke (PENDING-SPLIT).
  void QuestLeanNotePendingSplit();
  // O7 (gta4_quest_lean_audit on): the expansions of the frame being cleared
  // sit contiguous at their span entries, in record order, no carrier was
  // retained (ClearNativeFrameCommands, owner of current_frame_).
  void QuestLeanCheckO7();
  // Ring fence oracle (gta4_native_worker_constant_ring_validate): lean ring
  // copies bound by the recording of a frame slot, re-hashed after its GPU
  // wait (recorder thread). A changed hash: the producer overwrote a segment
  // whose GPU work had not completed.
  struct QuestLeanRingInflight {
    const uint8_t* host = nullptr;
    uint32_t bytes = 0;
    uint64_t hash = 0;
  };
  std::array<std::vector<QuestLeanRingInflight>, 2> quest_lean_ring_inflight_;
  void QuestLeanNoteRingInflight(const ConstantStateVersion& version);
  void QuestLeanRingLateCheck(uint32_t slot);
  // The audit Owners left in the static arenas belong to native_command_pool_:
  // destroyed before the pool (destructor).
  static void QuestLeanDrainArenas();
  // Recovery (RecoverFailedNativeFrameRecording) keeps the ring buffer while
  // the producer region is armed (recorder thread).
  bool quest_lean_keep_ring_ = false;
  // Producer (command_capture_mutex_): the audit's old-bank check of the
  // command ValidateAndCopyCommand captures now, and its sampling phase.
  bool quest_lean_old_bank_check_ = false;
  uint32_t quest_lean_old_check_phase_ = 0;
  void QuestLeanSampleOldCheck(const void* title_command, size_t title_command_size);
  // The expansions' shader-state snapshot (own chain, apart from
  // last_shader_snapshot_; pinned like it when replaced while raw), the
  // sharing rule's inputs and the synthesized constant versions per bank
  // (reused while the record names the same ring copy of the same lean frame).
  std::shared_ptr<const NativeShaderState> quest_lean_shader_snapshot_;
  bool quest_lean_shader_snapshot_raw_ = false;
  bool quest_lean_last_was_lean_ = false;
  uint32_t quest_lean_last_device_ = 0;
  struct QuestLeanLiveVersion {
    uint32_t frame = 0;
    uint32_t offset = 0;
    uint32_t bytes = 0;
    std::shared_ptr<const ConstantStateVersion> version;
  };
  std::array<QuestLeanLiveVersion, 2> quest_lean_live_versions_{};
  uint64_t quest_lean_version_counter_ = 0;
  // Boolean "version" of the expansions: bumped whenever their booleans
  // change, so an equal token always means equal booleans (shared-key memo).
  uint64_t quest_lean_bool_revision_ = 0;
  std::array<uint32_t, 2> quest_lean_last_booleans_{};
  bool quest_lean_booleans_valid_ = false;
};

}  // namespace rex::graphics::gta4_native
