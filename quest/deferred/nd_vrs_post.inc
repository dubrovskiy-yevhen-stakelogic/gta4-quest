// Foveate the S3 fog and the T4 final composite (gta4_quest_vrs_post, live, default 0 = today's picture: one cvar load
// per frame and two member compares per command in the renderer, no hint, no scope break). Part of quest/deferred,
// included by graphics_system.cpp after nd_taa.inc (member definitions of Gta4NativeGraphicsSystem inside
// rex::graphics::gta4_native; uses NdFinalCompositeIndex / NdIsFinalCompositeDraw from nd_taa.inc and NdFogNotePostFov
// / NdFogState from nd_fog.inc). The rules are quest/stereo/vrs_post_logic.h (host test
// quest/stereo/tests/vrs_post_tests.cpp); the stereo layer half (HintPostFov, PostFoveationFor, the counters line
// "vrs-post ...") is quest/stereo/stereo_tape.cpp.
//
// The renderer's part:
//   * VrsPostFrameStart (RecordNativeFrame, after TaaFrameStart): the frame's bits; bit 1: T4 = the TaaFrameStart
//     backward scan (NdFinalCompositeIndex - TAA's own when TAA armed this frame), whatever the TAA mode. bit 2: S3 is
//     set by nd_fog.inc NdFogAtDraw when NdFogDecide accepted the fog (needs gta4_quest_nd_fog, default 13).
//   * VrsPostHint (immediately before vkCmdBeginRendering of a scope whose first command is `command_index`: the draw
//     scope begin and the pending-clear begin the draw itself triggers): quest_vrspost::HintFor, then the identity
//     check (quest_vrspost::IdentityOk: T4 = a final-composite draw, S3 = the planned fog command; refused: ident=)
//     -> HintPostFov. It also closes a HUD-guard break: the first scope begun after it on the same colour target
//     counts reopen= (the store / load the guard cost).
//   * VrsPostBegun (right after that begin): the stereo layer accepted (NdVrsPostScope) -> the HUD guard is armed
//     (vrs_post_end_: the record loop ends the scope at the first command after the hinted draw - with TAA off the HUD
//     would otherwise draw into the coarse composite scope; TAA LITE's TaaAtCommand ends it there anyway) and an S3
//     scope tells the fog oracle its disc (NdFogNotePostFov).
//   * VrsPostBreak: the HUD guard ended the post scope while it was still open (brk=); a scope begun at that same
//     command on the same colour target is counted reopen= by VrsPostHint.
//   * VrsPostMiss: the T4 / S3 command recorded into a scope it did not begin (miss=).
//   * VrsPostFrameEnd (RecordNativeFrame's scope exit): a T4 / S3 index of this frame that never reached a begin or
//     the open scope (a `continue` hook consumed the draw, or the frame aborted) is counted (gone=).

// Default 3 (T4 + S3): GPU -0.3..-0.45 ms, the periphery is unchanged to the eye.
REXCVAR_DEFINE_UINT32(gta4_quest_vrs_post, 3, "GTA IV/Graphics/Native Renderer",
                      "Foveate the depth-less post passes (the rate map of the live VRS level). Bits: 1 = "
                      "T4 final composite (F6AE / 7756 / 5D2A), 2 = S3 fog (rage_postfx_e2, needs gta4_quest_nd_fog), "
                      "4 = these scopes take the level-4 map (2x2 beyond debug.gta4.vrs_inner) instead of the live "
                      "level's (at menu LOW this trades LOW's 4x4 rim for a 2x2 ring from vrs_inner). 0 = off "
                      "(today's path)")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

void Gta4NativeGraphicsSystem::VrsPostFrameStart() {
  vrs_post_t4_ = vrs_post_s3_ = vrs_post_end_ = vrs_post_hinted_ = vrs_post_brk_index_ = SIZE_MAX;
  vrs_post_kind_ = vrs_post_seen_ = vrs_post_end_kind_ = vrs_post_brk_kind_ = 0;
  vrs_post_surface_ = vrs_post_brk_surface_ = nullptr;
  vrs_post_bits_ = REXCVAR_GET(gta4_quest_vrs_post) & quest_vrspost::kBitsKnown;
  if (!vrs_post_bits_) [[likely]] return;
  if (vrs_post_bits_ & quest_vrspost::kBitT4)
    vrs_post_t4_ = taa_frame_ && taa_ ? taa_->comp : NdFinalCompositeIndex();
}

uint32_t Gta4NativeGraphicsSystem::VrsPostHint(size_t command_index, const NativeRenderingTarget& target) {
  if (vrs_post_brk_kind_) [[unlikely]] {
    // The first scope begun after a HUD-guard break: begun AT the guard's command on the post scope's colour target,
    // it is a store / load the guard added (a later begin - after a resolve, another target - is not).
#if REX_PLATFORM_ANDROID
    if (command_index == vrs_post_brk_index_ && vrs_post_brk_surface_ &&
        target.color_surfaces[0] == vrs_post_brk_surface_)
      quest_stereo::HintPostFov(quest_vrspost::kHintReopen | vrs_post_brk_kind_);
#endif
    vrs_post_brk_kind_ = 0;
    vrs_post_brk_surface_ = nullptr;
  }
  vrs_post_kind_ = quest_vrspost::HintFor(vrs_post_bits_, command_index, vrs_post_t4_, vrs_post_s3_,
                                          target.uses_presenter, target.is_reflection);
  if (!vrs_post_kind_) return 0;
  vrs_post_hinted_ = command_index;
  vrs_post_seen_ |= vrs_post_kind_ & quest_vrspost::kHintKinds;
  // The second, independent identity check: Decide() cannot tell an eye-size copy from S3 / T4.
  const NativeCommand* command = command_index < current_frame_.size() ? &View(command_index) : nullptr;
  const bool composite = command && NdIsFinalCompositeDraw(*command) && !command->temporal_composite_mode;
  const bool planned_fog = command && nd_fog_ && nd_fog_->fog == command;
  if (!quest_vrspost::IdentityOk(vrs_post_kind_, composite, planned_fog)) [[unlikely]] {
    vrs_post_kind_ = 0;
#if REX_PLATFORM_ANDROID
    quest_stereo::HintPostFov(quest_vrspost::kHintIdent);
#endif
    return 0;
  }
#if REX_PLATFORM_ANDROID
  quest_stereo::HintPostFov(vrs_post_kind_);
#endif
  return vrs_post_kind_;
}

void Gta4NativeGraphicsSystem::VrsPostBegun(VkCommandBuffer command_buffer, const NativeRenderingTarget& target) {
  const uint32_t kind = vrs_post_kind_;
  vrs_post_kind_ = 0;
  if (!kind) return;
  float inner = 0.0f;
  uint32_t texel = 0;
  int level = 0;
#if REX_PLATFORM_ANDROID
  level = quest_stereo::NdVrsPostScope(command_buffer, &inner, &texel);
#else
  (void)command_buffer;
#endif
  if (!level) return;  // refused by the stereo layer (counted there): 1x1, no scope break
  vrs_post_end_ = vrs_post_hinted_;
  vrs_post_end_kind_ = kind & quest_vrspost::kHintKinds;
  vrs_post_surface_ = target.color_surfaces[0];
  if ((kind & quest_vrspost::kHintS3) && nd_fog_) NdFogNotePostFov(level, inner, texel, target.width, target.height);
}

void Gta4NativeGraphicsSystem::VrsPostBreak(size_t command_index) {
  vrs_post_brk_index_ = command_index;
  vrs_post_brk_kind_ = vrs_post_end_kind_;
  vrs_post_brk_surface_ = vrs_post_surface_;
#if REX_PLATFORM_ANDROID
  if (vrs_post_end_kind_) quest_stereo::HintPostFov(quest_vrspost::kHintBreak | vrs_post_end_kind_);
#endif
}

void Gta4NativeGraphicsSystem::VrsPostMiss(size_t command_index) {
  vrs_post_hinted_ = command_index;  // (once per command)
  vrs_post_seen_ |= (command_index == vrs_post_t4_ ? quest_vrspost::kHintT4 : 0u) |
                    (command_index == vrs_post_s3_ ? quest_vrspost::kHintS3 : 0u);
#if REX_PLATFORM_ANDROID
  quest_stereo::HintPostFov(quest_vrspost::kHintMiss);
#endif
}

void Gta4NativeGraphicsSystem::VrsPostFrameEnd() {
  if (!vrs_post_bits_) [[likely]] return;
#if REX_PLATFORM_ANDROID
  if (vrs_post_t4_ != SIZE_MAX && !(vrs_post_seen_ & quest_vrspost::kHintT4))
    quest_stereo::HintPostFov(quest_vrspost::kHintGone | quest_vrspost::kHintT4);
  if (vrs_post_s3_ != SIZE_MAX && !(vrs_post_seen_ & quest_vrspost::kHintS3))
    quest_stereo::HintPostFov(quest_vrspost::kHintGone | quest_vrspost::kHintS3);
#endif
}
