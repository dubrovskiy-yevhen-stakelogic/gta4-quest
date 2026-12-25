// Track C C-0 step 3: R6 output slot + R4 C2-1 templates (as built) -- the production glue. Included at the end of
// quest/ndp/ndp_r3_cmd.inc (inside namespace rex::graphics::gta4_native; graphics_system.cpp gets no new line;
// NDP_R3_IN_NAMESPACE is defined, so the std-only headers include nothing here).
//
// PART B: nothing here is called. NdpR4Check::Instantiate (an inline member of a class nested in the renderer --
// NDP_VIEW_ACCESSORS declares it -- never odr-used: no code) instantiates every R4 core over the production CmdView and
// its environment, and the R6 copy / take / diff and block over the production slot, so the NDK compile checks them;
// c0_pgo_check obj shows no function of the renderer changes. R9 swaps the old bodies for the cores at the post-C-0 PGO
// re-take; C-1 adds the production NdpView source (the lane interns) and the recorder's NdpPrepBlock.

#include "ndp_r6.h"  // [r4] the R6 output slot
#include "ndp_r4.h"  // [r4] the C2-1 view cores
#include "ndp_r4_env.inc"  // [r4] their environment, shared with the host oracle
// [r4b]: two names the recording cores read are defined later in graphics_system.cpp; a template's non-dependent names
// are looked up where it is defined, so they are declared here (no code: a #pragma once header of constants, which
// nfg_cvars.inc then includes as a no-op, and a declaration of the anonymous-namespace template it defines).
#include "../nfg/nfg_phase.h"  // [r4b] quest_nfg::kCeilAtlasNullFs (B3) / kCeilSunX2 (B2)
namespace {
template <typename Command>
bool QuestDebugDropsDraw(const Command& command);  // [r4b] B2 (graphics_system.cpp, after BindCommonDrawState)
}  // namespace
#define NDP_R4_HOST Gta4NativeGraphicsSystem
#include "ndp_r4_rec.inc"  // [r4b] the C2-1 recording cores B1..B6, members of the renderer over a view
#undef NDP_R4_HOST

// The production slot: NativeCommand's own types for every field (each static_asserted below), 26 stages.
using NdpPrepR = quest_r6::NdpPrep<NativeBindingRealization, VkImageView, VkDescriptorSet, kTextureStageCount>;
using NdpR4Env = NdpR4EnvT<Gta4NativeGraphicsSystem>;

struct Gta4NativeGraphicsSystem::NdpR4Check {
  using NdpR4CmdView = quest_r4::CmdView<NativeCommand>;  // (NativeCommand: the renderer's nested type)
  // Each R6 field has NativeCommand's type: a slot is read exactly as a command's prepared fields are (r4_core_check
  // C4 checks that every field of [r6 fields] has its NDP_R6_SAME line here).
#define NDP_R6_SAME(f) static_assert(std::is_same_v<decltype(NdpPrepR::f), decltype(NativeCommand::f)>, "R6: " #f)
  NDP_R6_SAME(descriptor_page);
  NDP_R6_SAME(descriptor_copy);
  NDP_R6_SAME(image_descriptor_epoch);
  NDP_R6_SAME(sampler_descriptor_epoch);
  NDP_R6_SAME(cached_descriptor_epoch);
  NDP_R6_SAME(quest_binding_id);
  NDP_R6_SAME(realized_image_mask);
  NDP_R6_SAME(realized_sampler_mask);
  NDP_R6_SAME(guest_null_texture_mask);
  NDP_R6_SAME(failed_texture_mask);
  NDP_R6_SAME(bindings_prepared);
  NDP_R6_SAME(texture_descriptor_indices);
  NDP_R6_SAME(sampler_descriptor_indices);
  NDP_R6_SAME(binding_realization);
  NDP_R6_SAME(quest_sampled_views);
  NDP_R6_SAME(draw_descriptor_sets);
  NDP_R6_SAME(temporal_composite_mode);
  NDP_R6_SAME(split_postfx_applied);
#undef NDP_R6_SAME
  static_assert(std::is_trivially_copyable_v<NdpPrepR>, "R6: a slot is plain data (never a NativeCommand)");
  // The environment's constants are the renderer's (K5's `Env::kStages` is NdR4SamplesT's command.textures.size()).
  static_assert(NdpR4Env::kStages == kTextureStageCount && NdpR4Env::kRts == 4 &&
                    NdpR4Env::kColorOutputs == kNativeColorOutputTargetCount && NdpR4Env::kStreams == 17,
                "R4: the environment's counts");
  static_assert(std::tuple_size_v<decltype(NativeCommand::textures)> == NdpR4Env::kStages, "R4 K5: textures.size()");
  // The types NdpView (ndp_r4.h) declares for its answers are the command's (CmdView's deduced accessor types; a
  // narrowed type would drop stages / bits silently).
#define NDP_R4_TYPE(acc, T)   static_assert(std::is_same_v<decltype(std::declval<const NdpR4CmdView&>().acc), T>, "R4 type: " #acc)
  NDP_R4_TYPE(VsBool(), uint32_t);
  NDP_R4_TYPE(PsBool(), uint32_t);
  NDP_R4_TYPE(UsedMask(), uint32_t);
  NDP_R4_TYPE(FetchLodBias(0u), int32_t);
  NDP_R4_TYPE(EnvHash(), uint64_t);
  NDP_R4_TYPE(EnvSeq(), uint64_t);
  NDP_R4_TYPE(TemporalComposite(), uint8_t);
  NDP_R4_TYPE(SplitPostfx(), bool);
  NDP_R4_TYPE(HintWord(), uint32_t);
  // the recording cores' accessors NdpView declares a type for
  NDP_R4_TYPE(VsUploadHash(), uint64_t);
  NDP_R4_TYPE(PsUploadHash(), uint64_t);
  NDP_R4_TYPE(VsUploadBytes(), uint32_t);
  NDP_R4_TYPE(PsUploadBytes(), uint32_t);
  NDP_R4_TYPE(RingVsOff(), uint32_t);
  NDP_R4_TYPE(RingPsOff(), uint32_t);
  NDP_R4_TYPE(RingSerial(), uint32_t);
  NDP_R4_TYPE(PhaseObject(), uint32_t);
  NDP_R4_TYPE(VsConstHash(), uint64_t);
  NDP_R4_TYPE(PsConstHash(), uint64_t);
  NDP_R4_TYPE(MemoSig(), uint64_t);
  NDP_R4_TYPE(PipeIdentity(), uint64_t);
  NDP_R4_TYPE(StreamHashesValid(), bool);
  NDP_R4_TYPE(StreamDeclHash(), uint64_t);
  NDP_R4_TYPE(StreamShaderHash(), uint64_t);
#undef NDP_R4_TYPE
  // The DIP fields NdpView::DrawArgs writes are the title command's (B2 reads draw.* off the bytes)
  static_assert(std::is_same_v<decltype(DrawIndexedPrimitiveCommand::primitive_type), uint32_t> &&
                    std::is_same_v<decltype(DrawIndexedPrimitiveCommand::base_vertex), int32_t> &&
                    std::is_same_v<decltype(DrawIndexedPrimitiveCommand::start_index), uint32_t> &&
                    std::is_same_v<decltype(DrawIndexedPrimitiveCommand::index_count), uint32_t> &&
                    std::is_same_v<decltype(DrawIndexedPrimitiveCommand::primitive_restart_enabled), uint32_t> &&
                    std::is_same_v<decltype(DrawIndexedPrimitiveCommand::primitive_restart_index), uint32_t>,
                "R4 B2: the DIP words NdpView::DrawArgs fills");
  // Never called (inline, never odr-used): the instantiations the NDK compile checks.
  static void Instantiate(Gta4NativeGraphicsSystem* gs, const NativeCommand& command, NativeCommand& next,
                          const NativeRenderingTarget& target, NativeFrameResources& resources) {
    NdpR4Env env{gs};
    const NdpR4CmdView v{command};
    NativeSharedConstantSemanticKey key{};
    bool compact = false;
    (void)quest_r4::NdpR4SharedKey(v, env, target, 1u, 1u, 1u, 1u, VK_SAMPLE_COUNT_1_BIT, 0u, true, key, compact);
    (void)quest_r4::NdpR4TargetUsage(v, env);
    std::array<bool, kVertexStreamCount> streams{};
    (void)quest_r4::NdpR4RequiredStreams(v, env, streams);
    quest_r4::NdpR4CompositeKey(v, env, key, false);
    (void)quest_r4::NdpR4SamplesT(v, env);
    (void)quest_r4::NdpR4PsHash(v);
    (void)quest_r4::NdpR4BloomOffKeyBit(v, env, false);
    // the recording cores B1..B6 over the production CmdView
    const VkCommandBuffer cb = VK_NULL_HANDLE;  // (typed: the specialization the renderer's callers will use)
    const VkPipeline pipeline = VK_NULL_HANDLE;
    const VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    (void)gs->NdpR4Bcds(cb, v, env, pipeline, 1u, 1u, 1u, 1u, samples, resources, target);
    (void)gs->NdpR4Rip(cb, v, env, 1u, 1u, target, resources);
    (void)gs->NdpR4Godp(v, 0u, target);
    uint64_t identity = 0;
    (void)gs->NdpR4Rsi(v, key, false, 0u, identity);
    NativeSharedConstants constants{};
    NdpR4FillShared(key, v, 1u, 1u, 1u, 1u, VK_SAMPLE_COUNT_1_BIT, constants);
    NativeUploadAllocation allocation{};
    (void)gs->NdpR4Quvs(cb, v, 0u, resources, allocation);
    static_assert(std::is_same_v<decltype(gs->NdpR4Godp(v, 0u, target)), VkPipeline>, "R4 B3: GODP's deduced type");
    // R6: the slot, its block, the copy both ways, take and diff
    quest_r6::NdpPrepBlock<NdpPrepR> block;
    block.Begin(1, 1);
    NdpPrepR* slot = block.Open(0);
    quest_r6::NdpPrepCopy(command, *slot);
    quest_r6::NdpPrepCopy(*slot, next);
    quest_r6::NdpPrepTake(command, *slot);
    (void)quest_r6::NdpPrepDiff(command, *block.Read(0));
    block.End();
  }
};
