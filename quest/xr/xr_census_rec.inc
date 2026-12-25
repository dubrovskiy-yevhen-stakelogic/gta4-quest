// P2 diagnostics D1 : the recorder's part of the camera census, in COMMAND-STREAM order. Included by
// graphics_system.cpp inside namespace rex::graphics::gta4_native (after
// xr_appsw_rec.inc). Called from PublishFrame's guest-output callback right after TagGuestImage, only while
// debug.gta4.xr_appsw_census 1 (quest_xr::CamCensusOn; off: that one relaxed load is all).
//
// current_frame_ holds the commands of this Present in the order the producer (SubmitTitleCommand, several threads
// under command_capture_mutex_) queued them. Reduced to quest_census::FrameEvents: every kSceneToGBuffer kBegin
// marker with its camera tag (RenderPhaseMarkerCommand::half_scene_texture, written by the title camera hook from
// quest_xr::FrameCameraTag; 0 = untagged; a re-entry tag is counted apart) and the position of the LAST resolve into the presented guest texture (the
// composite's copy that made the image: PresentCommand::frontbuffer_texture, or the handle of the native texture
// picked as present_source). Plus the image key: submitted frame, frontbuffer, image generation, the resolve's
// producer submit sequence. quest_xr joins it with the wall bindings of the same present id (xr_census.inc).
// Read-only over the frame (no Vulkan call, nothing recorded).

void Gta4NativeGraphicsSystem::CamCensusRecord(const PresentCommand& present,
                                               const NativeTextureResource* present_source) {
  quest_xr::CamCensusFrameInfo info;
  info.present_id = present.diagnostic_present_id;
  info.submitted_frame = present.submitted_frame;
  info.frontbuffer = present.frontbuffer_texture;
  info.image_gen = present_source ? present_source->generation : 0;
  const uint32_t source_handle = present_source ? present_source->handle : 0;
  quest_census::FrameEvents f;
  for (const NativeCommand& c : current_frame_) {
    if (c.type == CommandType::kRenderPhaseMarker && c.bytes.size() >= sizeof(RenderPhaseMarkerCommand)) {
      RenderPhaseMarkerCommand marker{};
      std::memcpy(&marker, c.bytes.data(), sizeof(marker));
      if (marker.phase == RenderPhase::kSceneToGBuffer && marker.event == RenderPhaseEvent::kBegin)
        f.Marker(marker.half_scene_texture);
    } else if (c.type == CommandType::kResolve && c.bytes.size() >= sizeof(ResolveCommand)) {
      uint32_t destination = 0;
      std::memcpy(&destination, c.bytes.data() + offsetof(ResolveCommand, destination_texture), sizeof(destination));
      if (destination && (destination == info.frontbuffer || destination == source_handle)) {
        f.FbResolve();
        ++info.fb_resolves;
        info.fb_resolve_seq = c.diagnostic_submit_sequence;
      }
    }
  }
  info.markers = f.markers;
  info.reentry = f.reentry;  // (tag re-entry bit: the scheduler re-entered the phase; counted apart)
  info.dropped = f.dropped;
  info.n = f.n;
  for (uint32_t i = 0; i < f.n; ++i) info.ev[i] = f.ev[i];
  quest_xr::CamCensusFrame(info);
}
