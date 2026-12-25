#pragma once

#include <array>
#include <cstdint>
#include <type_traits>

#include <rex/graphics/gta4_native/environmental_data.h>
#include <rex/graphics/gta4_native/lighting_semantics.h>
#include <rex/graphics/gta4_native/forward_stencil.h>

namespace rex::graphics::gta4_native {

inline constexpr uint32_t kTitleId = 0x545407F2;
inline constexpr uint32_t kTitleCommandAbi = 33;
inline constexpr uint32_t kGuestDeviceSize = 0x5780;
inline constexpr uint32_t kTextureStageCount = 26;
inline constexpr uint32_t kRenderTargetCount = 4;
inline constexpr uint32_t kVertexStreamCount = 17;
inline constexpr uint32_t kMaximumVertexElementCount = 64;

enum class CommandType : uint32_t {
  kDeviceCreated,
  kDeviceDestroyed,
  kRegisterShader,
  kRegisterVertexDeclaration,
  kSetRenderState,
  kSetPixelShader,
  kSetVertexShader,
  kSetVertexDeclaration,
  kSetTexture,
  kResourceUnlock,
  kSetDepthStencil,
  kSetRenderTarget,
  kSetVertexStream,
  kSetIndexBuffer,
  kDrawPrimitive,
  kDrawPrimitiveUp,
  kDrawIndexedPrimitive,
  kResolve,
  kTextureLock,
  kClear,
  kRenderPhaseMarker,
  kPresent,
  kQueryDeviceCapabilities,
  kRegisterReflectionTarget,
  kReleaseResource,
  kUpdateEnvironmentalData,
  kDepthSurfaceHandoff,
  kRegisterVirtualResource,
  kTemporalUpdate,
  kQueryTemporalUpscaler,
  // T-hold (quest/m28/m28_thold.inc): op 1 the title's shadow-hold decision record (submitted; the worker keeps it
  // in the frame's metadata, never in the recorded frame), op 2 the synchronous feedback query
  // (ExecuteTitleCommand). Must stay < 62 (the lean flush pseudo-type).
  kQuestShadowDecision,
};

enum class ReflectionFamily : uint32_t {
  kMirror,
  kWater,
  kEnvironment,
};

enum class ReflectionRole : uint32_t {
  kColor,
  kDepth,
};

enum class RenderPhase : uint32_t {
  kUnknown,
  kSceneToGBuffer,
  kLightsToScreen,
  kLightSetup,
  kLightDraw,
  kRadarMap,
  kCompositePostFx,
};

enum class RenderPhaseEvent : uint32_t {
  kBegin,
  kEnd,
};

enum class ShaderStage : uint32_t {
  kPixel,
  kVertex,
};

struct CommandHeader {
  uint32_t size{};
  CommandType type{};
};

struct UpdateEnvironmentalDataCommand {
  CommandHeader header{sizeof(UpdateEnvironmentalDataCommand),
                       CommandType::kUpdateEnvironmentalData};
  uint32_t device = 0;
  uint32_t reserved = 0;
  EnvironmentalDataV2 data{};
};

struct DeviceCommand {
  CommandHeader header{};
  uint32_t device{};
  uint32_t mode{};
};

struct RegisterShaderCommand {
  CommandHeader header{sizeof(RegisterShaderCommand), CommandType::kRegisterShader};
  uint32_t shader{};
  ShaderStage stage{};
  uint64_t hash{};
};

struct VertexElement {
  uint16_t stream{};
  uint16_t offset{};
  uint32_t type{};
  uint8_t method{};
  uint8_t usage{};
  uint8_t usage_index{};
  uint8_t padding{};
};

struct RegisterVertexDeclarationCommand {
  CommandHeader header{sizeof(RegisterVertexDeclarationCommand),
                       CommandType::kRegisterVertexDeclaration};
  uint32_t device{};
  uint32_t declaration{};
  uint32_t element_count{};
  uint32_t maximum_stream{};
  VertexElement elements[kMaximumVertexElementCount]{};
};

struct SetRenderStateCommand {
  CommandHeader header{sizeof(SetRenderStateCommand), CommandType::kSetRenderState};
  uint32_t device{};
  uint32_t state{};
  uint32_t value{};
};

struct SetShaderCommand {
  CommandHeader header{};
  uint32_t device{};
  uint32_t shader{};
};

struct SetVertexDeclarationCommand {
  CommandHeader header{sizeof(SetVertexDeclarationCommand), CommandType::kSetVertexDeclaration};
  uint32_t device{};
  uint32_t declaration{};
};

struct SetTextureCommand {
  CommandHeader header{sizeof(SetTextureCommand), CommandType::kSetTexture};
  uint32_t device{};
  uint32_t stage{};
  uint32_t texture{};
  // Logical GTA IV font identity carried from the grcTexture resource owner
  // through the title's virtual texture accessor. Zero denotes a non-font
  // texture; values 1, 2, and 3 map to font1, font2, and font3 respectively.
  uint32_t vector_font_id = 0;
};

enum class ResourceUnlockAccess : uint32_t {
  kNoDirtyUpdate,
  kGuestWrite,
};

struct ResourceUnlockCommand {
  CommandHeader header{sizeof(ResourceUnlockCommand), CommandType::kResourceUnlock};
  uint32_t resource = 0;
  ResourceUnlockAccess access = ResourceUnlockAccess::kGuestWrite;
  uint32_t flags = 0;
  uint32_t range_offset = 0;
  uint32_t range_length = 0;
  uint32_t lock_caller = 0;
  uint32_t unlock_caller = 0;
};

enum class VirtualResourceKind : uint32_t {
  kTexture,
  kSurface,
};

enum class VirtualResourceScaleDomain : uint32_t {
  kLogical,
  kPrimaryScene,
};

struct RegisterVirtualResourceCommand {
  CommandHeader header{sizeof(RegisterVirtualResourceCommand),
                       CommandType::kRegisterVirtualResource};
  uint32_t resource = 0;
  VirtualResourceKind kind = VirtualResourceKind::kTexture;
  uint32_t wrapper = 0;
  uint32_t companion = 0;
  uint32_t guest_backing_width = 0;
  uint32_t guest_backing_height = 0;
  uint32_t logical_width = 0;
  uint32_t logical_height = 0;
  uint32_t physical_width = 0;
  uint32_t physical_height = 0;
  VirtualResourceScaleDomain scale_domain = VirtualResourceScaleDomain::kLogical;
  uint32_t constructor_caller = 0;
  // Explicit sampled-texture alias produced by sub_828D9768. The source is
  // the resolved texture, not its live depth/stencil surface companion.
  uint32_t packed_depth_source = 0;
};

struct ReleaseResourceCommand {
  CommandHeader header{sizeof(ReleaseResourceCommand), CommandType::kReleaseResource};
  uint32_t resource{};
};

struct RegisterReflectionTargetCommand {
  CommandHeader header{sizeof(RegisterReflectionTargetCommand),
                       CommandType::kRegisterReflectionTarget};
  ReflectionFamily family = ReflectionFamily::kMirror;
  ReflectionRole role = ReflectionRole::kColor;
  uint32_t wrapper = 0;
  uint32_t surface = 0;
  uint32_t texture = 0;
  uint32_t logical_width = 0;
  uint32_t logical_height = 0;
  uint32_t physical_width = 0;
  uint32_t physical_height = 0;
  // Zero preserves the title-requested sample count. Otherwise this is the
  // native Vulkan capture sample count (1, 2, or 4).
  uint32_t sample_count_override = 0;
};

struct SurfaceDescriptor {
  uint32_t handle = 0;
  uint32_t flags = 0;
  uint32_t base = 0;
  uint32_t address = 0;
  uint32_t packed_dimensions = 0;
  uint32_t format = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t sample_type = 0;
};

struct SetDepthStencilCommand {
  CommandHeader header{sizeof(SetDepthStencilCommand), CommandType::kSetDepthStencil};
  uint32_t device{};
  SurfaceDescriptor surface{};
  uint32_t trace_wrapper{};
  uint32_t trace_caller{};
};

// GTA IV owns two distinct native depth objects across the deferred-to-forward
// phase boundary. The title names that relationship explicitly so the native
// renderer never has to infer resource identity from Xenos placement fields.
// Depth-only callers preserve destination stencil. The scene-to-forward
// caller explicitly rebuilds forward coverage from resolved scene depth.
struct DepthSurfaceHandoffCommand {
  CommandHeader header{sizeof(DepthSurfaceHandoffCommand), CommandType::kDepthSurfaceHandoff};
  uint32_t device = 0;
  SurfaceDescriptor source{};
  SurfaceDescriptor destination{};
  uint32_t source_wrapper = 0;
  uint32_t destination_wrapper = 0;
  uint32_t source_texture = 0;
  uint32_t trace_caller = 0;
  ForwardStencilHandoffPolicy stencil_policy = ForwardStencilHandoffPolicy::kPreserve;
};

struct SetRenderTargetCommand {
  CommandHeader header{sizeof(SetRenderTargetCommand), CommandType::kSetRenderTarget};
  uint32_t device{};
  uint32_t index{};
  SurfaceDescriptor surface{};
};

struct SetVertexStreamCommand {
  CommandHeader header{sizeof(SetVertexStreamCommand), CommandType::kSetVertexStream};
  uint32_t device{};
  uint32_t stream{};
  uint32_t buffer{};
  uint32_t offset{};
  uint32_t stride{};
  uint32_t stride_words{};
};

struct SetIndexBufferCommand {
  CommandHeader header{sizeof(SetIndexBufferCommand), CommandType::kSetIndexBuffer};
  uint32_t device{};
  uint32_t buffer{};
};

struct NativeDirtyState {
  std::array<uint64_t, 5> words{};

  constexpr bool Any() const {
    for (uint64_t word : words) {
      if (word) {
        return true;
      }
    }
    return false;
  }
};

struct DrawPrimitiveCommand {
  CommandHeader header{sizeof(DrawPrimitiveCommand), CommandType::kDrawPrimitive};
  uint32_t device{};
  uint32_t light_trace_id = 0;
  uint32_t light_trace_technique = 0xFFFFFFFFu;
  uint32_t light_trace_mode = 0;
  uint32_t flags{};
  uint32_t primitive_type{};
  uint32_t start_vertex{};
  uint32_t vertex_count{};
  uint32_t instance_flags{};
  uint64_t depth_bias_bits{};
  NativeDirtyState dirty_state{};
  LightingContext lighting{};
};

struct DrawPrimitiveUpCommand {
  CommandHeader header{sizeof(DrawPrimitiveUpCommand), CommandType::kDrawPrimitiveUp};
  uint32_t device{};
  uint32_t light_trace_id = 0;
  uint32_t light_trace_technique = 0xFFFFFFFFu;
  uint32_t light_trace_mode = 0;
  uint32_t primitive_type{};
  uint32_t vertex_count{};
  uint32_t stride{};
  uint32_t vertex_data{};
  uint32_t vertex_data_size{};
  NativeDirtyState dirty_state{};
  LightingContext lighting{};
};

struct DrawIndexedPrimitiveCommand {
  CommandHeader header{sizeof(DrawIndexedPrimitiveCommand), CommandType::kDrawIndexedPrimitive};
  uint32_t device{};
  uint32_t light_trace_id = 0;
  uint32_t light_trace_technique = 0xFFFFFFFFu;
  uint32_t light_trace_mode = 0;
  uint32_t primitive_type{};
  int32_t base_vertex{};
  uint32_t start_index{};
  uint32_t index_count{};
  uint32_t primitive_restart_enabled{};
  uint32_t primitive_restart_index{};
  uint32_t caller{};
  uint32_t origin_flags{};
  uint32_t command_list{};
  uint64_t draw_id{};
  NativeDirtyState dirty_state{};
  LightingContext lighting{};
};

template <typename DrawCommand>
void ApplyDrawLightingContext(DrawCommand& command, const LightingContext& context) {
  command.lighting = context;
  // Legacy diagnostics remain readable, but decisions use `lighting`.
  command.light_trace_id = context.record_address;
  command.light_trace_technique = context.requested_selector;
  command.light_trace_mode = context.effective_mode != kUnknownLightSelection
                                 ? context.effective_mode
                                 : context.requested_mode;
}

enum DrawCommandOriginFlags : uint32_t {
  kDrawCommandOriginDirect = 0,
  kDrawCommandOriginCachedReplay = 1u << 0,
  // C1 Sh2-Sh4 (quest/deferred/nd_c1_live.h, gta4_quest_cull_sh 2 / 3): the title asks the worker for the draw's
  // bounds (Req), proved the shadow occluder outside the atlas clip volume and kept it (Marked), or marked it as a
  // negative control (Neg, with Marked). Never set while gta4_quest_cull_sh < 2.
  kDrawCommandOriginC1Req = 1u << 1,
  kDrawCommandOriginC1Marked = 1u << 2,
  kDrawCommandOriginC1Neg = 1u << 3,
};

struct ResolveRectangle {
  int32_t left{};
  int32_t top{};
  int32_t right{};
  int32_t bottom{};
};

struct ResolvePoint {
  int32_t x{};
  int32_t y{};
};

struct ResolveCommand {
  CommandHeader header{sizeof(ResolveCommand), CommandType::kResolve};
  uint32_t device{};
  uint32_t flags{};
  SurfaceDescriptor source{};
  uint32_t source_rectangle_valid{};
  ResolveRectangle source_rectangle{};
  uint32_t destination_texture{};
  uint32_t destination_fetch[6]{};
  uint32_t destination_point_valid{};
  ResolvePoint destination_point{};
  uint32_t destination_level{};
  uint32_t destination_slice_or_face{};
  uint32_t clear_color_bits[4]{};
  uint64_t clear_depth_bits{};
  uint32_t clear_stencil{};
  // Optional source-clear packing overrides from sub_82A3CC68's last
  // argument. These do not override the destination texture's format.
  uint32_t parameters_valid = 0;
  uint32_t color_format{};
  int32_t color_exp_bias{};
  uint32_t depth_format{};
  uint32_t trace_origin{};
  uint32_t trace_caller{};
  uint32_t trace_owner{};
  uint32_t trace_source_wrapper{};
  // Lum native (quest/title/nd_lum_native.h): on T2 only, the tag (MakeTag) and the D3D texture of postfx+48 (the
  // 5x5 level); 0 on every other resolve (gta4_quest_lum_native 0: always 0).
  uint32_t quest_lum_tag{};
  uint32_t quest_lum_texture{};
};

enum class TextureLockDimension : uint32_t {
  k2D,
  k3D,
};

struct TextureLockCommand {
  CommandHeader header{sizeof(TextureLockCommand), CommandType::kTextureLock};
  uint32_t texture{};
  uint32_t array_index{};
  uint32_t level{};
  uint32_t flags{};
  TextureLockDimension dimension{};
};

struct TextureLockResult {
  uint64_t generation{};
  uint32_t copied_to_guest{};
  uint32_t reserved{};
};

struct QueryDeviceCapabilitiesCommand {
  CommandHeader header{sizeof(QueryDeviceCapabilitiesCommand),
                       CommandType::kQueryDeviceCapabilities};
};

// A zero bitset preserves the behavior of older plugins using the reserved word.
inline constexpr uint32_t kCapabilityPerceptualPresentationBeforeHdr = 1u << 0;
struct DeviceCapabilitiesResult {
  uint32_t max_image_dimension_2d{};
  uint32_t capabilities{};
};
static_assert(sizeof(DeviceCapabilitiesResult) == 2 * sizeof(uint32_t));

struct ClearCommand {
  CommandHeader header{sizeof(ClearCommand), CommandType::kClear};
  uint32_t device{};
  uint32_t flags{};
  int32_t left{};
  int32_t top{};
  int32_t right{};
  int32_t bottom{};
  uint32_t color_bits[4]{};
  uint64_t depth_bits{};
  uint32_t stencil{};
  NativeDirtyState dirty_state{};
};

struct RenderPhaseMarkerCommand {
  CommandHeader header{sizeof(RenderPhaseMarkerCommand), CommandType::kRenderPhaseMarker};
  uint32_t device{};
  RenderPhase phase{};
  RenderPhaseEvent event{};
  uint32_t object{};
  uint32_t caller{};
  uint32_t half_scene_texture{};  // Composite postfx half-resolution raw scene.
};

struct PresentCommand {
  CommandHeader header{sizeof(PresentCommand), CommandType::kPresent};
  uint32_t device{};
  uint32_t frontbuffer_texture{};
  uint32_t frontbuffer_fetch[6]{};
  uint32_t width{};
  uint32_t height{};
  uint32_t display_width{};
  uint32_t display_height{};
  uint32_t submitted_frame{};
  // Bounded TV flicker provenance. These fields are diagnostic-only title
  // command metadata; they don't alter the guest ABI or resource identity.
  uint64_t diagnostic_present_id{};
  uint64_t diagnostic_tv_session_id{};
  uint64_t diagnostic_tv_final_sequence{};
  uint64_t diagnostic_tv_movie_sequence{};
  uint64_t diagnostic_tv_rect_sequence{};
  uint64_t diagnostic_tv_bink_sequence{};
  uint64_t diagnostic_requested_descriptor_hash{};
  uint64_t diagnostic_persisted_descriptor_hash{};
  uint32_t diagnostic_guest_caller{};
  uint32_t diagnostic_origin{};
  uint32_t diagnostic_persisted_texture{};
  uint32_t diagnostic_persisted_fetch[6]{};
  uint32_t diagnostic_descriptor_equal{};
  uint32_t diagnostic_device_flag_10941{};
  uint32_t diagnostic_device_flag_10942{};
  uint32_t diagnostic_tv_bink_result{};
  uint32_t diagnostic_trace{};
  uint32_t diagnostic_force_content_probe{};
  // gta4_quest_phase_skip_source: the reflection-skip decision the title side
  // applied to this frame's commands (kQuestSourceSkip* bits; 0 = no decision,
  // the recorder decides as before) and, packed (saturating), what it did not
  // capture: water-reflection draws, environment-reflection draws, clears and
  // resolves, cached-list replay commands in a skipped phase (captured; the
  // recorder drops them). Packed into the struct's tail padding so a present
  // still fits NativeCommandBytes inline.
  uint32_t quest_source_skip{};
};
static_assert(sizeof(PresentCommand) <= 192, "PresentCommand must stay inline (kInlineCapacity)");
// T-hold: `record` holds a quest_thold::Record (quest/m28/m28_thold.h, 176 bytes since the drive cap, memcpy on both
// sides: the title and the renderer are different .so files), `op` 1 = record, 2 = feedback query (the reply is a
// QuestShadowFeedbackResult holding a quest_thold::Feedback).
struct QuestShadowDecisionCommand {
  CommandHeader header{sizeof(QuestShadowDecisionCommand), CommandType::kQuestShadowDecision};
  uint32_t device{};
  uint32_t op{};
  uint32_t record[44]{};
};
static_assert(sizeof(QuestShadowDecisionCommand) <= 192, "the decision record stays inline (kInlineCapacity)");
struct QuestShadowFeedbackResult {
  uint32_t feedback[24]{};
};
inline constexpr uint32_t kQuestSourceSkipValid = 1u;
inline constexpr uint32_t kQuestSourceSkipWater = 2u;
inline constexpr uint32_t kQuestSourceSkipEnvironment = 4u;
inline constexpr uint32_t kQuestSourceSkipFlagMask = 7u;
// CPU ceiling arm (gta4_quest_m28_title_shskip, measurement only; quest/m28/m28_ceiling.inc): the title predicted
// the shadow hold for this frame and did not capture its shadow-map draws and window clears / resolves. Bit 3 is
// free (the flags are bits 0..2, the packed counts start at bit 4); it is set without kQuestSourceSkipValid, so the
// reflection decision of an untagged frame stays the recorder's.
inline constexpr uint32_t kQuestSourceSkipM28ShadowHold = 8u;
// Packed dropped-command counts in quest_source_skip: {shift, bits}.
inline constexpr uint32_t kQuestSourceDroppedShift[4] = {4, 14, 24, 28};
inline constexpr uint32_t kQuestSourceDroppedBits[4] = {10, 10, 4, 4};
inline uint32_t QuestSourceDropped(uint32_t tag, uint32_t i) {
  return (tag >> kQuestSourceDroppedShift[i]) & ((1u << kQuestSourceDroppedBits[i]) - 1u);
}
inline uint32_t QuestSourcePackDropped(uint32_t i, uint32_t count) {
  const uint32_t max = (1u << kQuestSourceDroppedBits[i]) - 1u;
  return (count < max ? count : max) << kQuestSourceDroppedShift[i];
}

static_assert(std::is_trivially_copyable<CommandHeader>::value);
static_assert(std::is_trivially_copyable<UpdateEnvironmentalDataCommand>::value);
static_assert(sizeof(UpdateEnvironmentalDataCommand) == 544);
static_assert(std::is_trivially_copyable<DeviceCommand>::value);
static_assert(std::is_trivially_copyable<RegisterShaderCommand>::value);
static_assert(std::is_trivially_copyable<VertexElement>::value);
static_assert(sizeof(VertexElement) == 12);
static_assert(std::is_trivially_copyable<RegisterVertexDeclarationCommand>::value);
static_assert(std::is_trivially_copyable<SetRenderStateCommand>::value);
static_assert(std::is_trivially_copyable<SetShaderCommand>::value);
static_assert(std::is_trivially_copyable<SetVertexDeclarationCommand>::value);
static_assert(std::is_trivially_copyable<SetTextureCommand>::value);
static_assert(std::is_trivially_copyable<ResourceUnlockCommand>::value);
static_assert(std::is_trivially_copyable<RegisterVirtualResourceCommand>::value);
static_assert(std::is_trivially_copyable<ReleaseResourceCommand>::value);
static_assert(std::is_trivially_copyable<RegisterReflectionTargetCommand>::value);
static_assert(std::is_trivially_copyable<SurfaceDescriptor>::value);
static_assert(std::is_trivially_copyable<SetDepthStencilCommand>::value);
static_assert(std::is_trivially_copyable<DepthSurfaceHandoffCommand>::value);
static_assert(sizeof(DepthSurfaceHandoffCommand) == 104);
static_assert(std::is_trivially_copyable<SetRenderTargetCommand>::value);
static_assert(std::is_trivially_copyable<SetVertexStreamCommand>::value);
static_assert(std::is_trivially_copyable<SetIndexBufferCommand>::value);
static_assert(std::is_trivially_copyable<NativeDirtyState>::value);
static_assert(std::is_trivially_copyable<DrawPrimitiveCommand>::value);
static_assert(std::is_trivially_copyable<DrawPrimitiveUpCommand>::value);
static_assert(std::is_trivially_copyable<DrawIndexedPrimitiveCommand>::value);
static_assert(std::is_trivially_copyable<ResolveRectangle>::value);
static_assert(std::is_trivially_copyable<ResolvePoint>::value);
static_assert(std::is_trivially_copyable<ResolveCommand>::value);
static_assert(std::is_trivially_copyable<TextureLockCommand>::value);
static_assert(std::is_trivially_copyable<TextureLockResult>::value);
static_assert(std::is_trivially_copyable<QueryDeviceCapabilitiesCommand>::value);
static_assert(std::is_trivially_copyable<DeviceCapabilitiesResult>::value);
static_assert(std::is_trivially_copyable<ClearCommand>::value);
static_assert(std::is_trivially_copyable<RenderPhaseMarkerCommand>::value);
static_assert(std::is_trivially_copyable<PresentCommand>::value);
static_assert(std::is_trivially_copyable<QuestShadowDecisionCommand>::value);
static_assert(std::is_trivially_copyable<QuestShadowFeedbackResult>::value);

}  // namespace rex::graphics::gta4_native
