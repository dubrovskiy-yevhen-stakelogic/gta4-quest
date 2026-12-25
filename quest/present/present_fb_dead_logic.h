// The pure decisions of gta4_quest_present_fb_consume and a model of the stereo layer's dead skip. Standalone (std
// only): included by quest/present/present_flash.inc inside rex::graphics::gta4_native, by
// quest/stereo/stereo_tape.cpp (a static_assert that its dead::kIdle is kPfdIdleFrames) and by the host test
// quest/present/tests/present_fb_dead_tests.cpp.
//
// THE ROOT CAUSE of the texture-path flashes (issue 4b's old pictures, 5-27 s old or black):
//   * dead skip (quest/stereo/stereo_tape.cpp, namespace dead): an EYE-SIZE image that nothing CONSUMED (sampled by a
//     draw, copied from, read back, tested as depth) for kIdle = 120 frames is "idle"; a rendering scope whose
//     attachments are all idle images and any transfer INTO an idle image are not recorded (both eyes). Its contract:
//     "when something consumes the image again, its writers run from the next frame on (that first read sees older
//     contents)". The renderer does not see the skip: its stamps (last_write_frame, content_frame, the colour writer
//     serial) say "written this frame".
//   * The frontbuffer textures (two generations, 1440x1488 = eye size, A11 requires the surface's extent) are exactly
//     such images while A11 presents the surface directly: every frame's write into them (the deferred A11 resolve
//     at the next frame's start, the HDR -> RGBA8 conversion the comment names as a measured saving) is skipped once a
//     generation was not presented for 120 frames.
//   * A texture-path present (the frontbuffer resolve is not the frame's last command, so A11 does not take it -
//     m33b: fb=2636/2638 next=20, a render-phase marker after it) writes the frontbuffer texture this frame and then
//     samples it. The write comes FIRST, while the image is still idle: it is skipped. The present's draw is the first
//     consumption, too late for this frame: it shows the content of the last write that ran, i.e. the picture from
//     ~120 frames after the previous present of that generation (5-27 s at ~5 flashes per minute over two
//     generations; black when it never ran since the image was created). m33b: shown image last published at frame
//     7276, presented at 10951 - its content is from about frame 7396.
//   * NOT the resolve swap (the reading of m33b's swaps=[...]): the swap of the frontbuffer surface 40076EB0 (813)
//     with texture 100 earlier in the frame is a per-frame ping-pong PlanResolveSwap allows only when the surface's
//     content is dead after it (a full clear / the resolve's own clear / the fog's full overwrite comes next). The
//     post-swap image is then cleared and re-rendered (composite + HUD) and IS the frame's picture: A11 presents that
//     very image on every other frame (a11_img=b4000074124e7b00@10950 is the image the 10950 swap gave the surface).
//     src=..:1 (intact: same lifetime, VkImage and writer serial as at the write) confirms the copy read it. A
//     ping-pong image holds at most the previous frame's scene before its clear - never a 5-27 s old picture.
//
// THE FIX (gta4_quest_present_fb_consume, hot reload, default 1 - exact: it only keeps the write whose result this
// very frame reads): the renderer marks the frontbuffer texture's VkImage consumed (stereo FrameRead) right before
// the write that the present will sample, so the dead skip records it:
//   * the record loop's resolve into the present generation when A11 did not take it (PfdInLoopRead);
//   * the deferred A11 resolve at the frame start when its destination is this frame's present generation and this
//     frame does not resolve it again (PfdDeferredRead: the present then reads it through the texture path).
// The idle timers after the frame are the same as without the fix (the present's draw consumes the image in the same
// frame anyway), so the dead skip keeps skipping the deferred blits of A11 runs: the cost is the one write per
// texture-path frame that was being dropped. 0 = today (the query still runs for the diagnostics).
#pragma once

#include <cstdint>

// stereo_tape.cpp dead::kIdle (static_assert there).
constexpr uint64_t kPfdIdleFrames = 120;

// gta4_quest_present_fb_consume: consume (mark read this frame) before the write.
constexpr bool PfdConsume(uint32_t fix, bool read_this_frame) { return fix != 0 && read_this_frame; }

// The record loop's resolve into the present generation is read by this frame's present unless A11 presented the
// surface instead (it then defers the resolve; nothing reads the texture this frame).
constexpr bool PfdInLoopRead(bool resolve_matches_present, bool a11_taken) {
  return resolve_matches_present && !a11_taken;
}

// The deferred A11 resolve (recorded at the frame start) writes the present generation of THIS frame when the frame
// presents it without resolving it again: the present reads it through the texture path.
constexpr bool PfdDeferredRead(bool has_present, uint64_t present_generation, uint64_t deferred_generation,
                               bool resolved_again) {
  return has_present && !resolved_again && present_generation == deferred_generation;
}

// Where a consumption came from (the present-flash line: fb_dead=<where>:<idle>).
enum : uint8_t { kPfdNone = 0, kPfdInLoop = 1, kPfdDeferred = 2 };
constexpr const char* kPfdWhereNames[3] = {"-", "loop", "deferred"};

// stereo_tape.cpp dead::Img / IdleLocked for one eye image (the model of the host test; the stereo layer is the real
// thing). seen: the frame of its first use; consumed: of its last consumption (0 never).
struct PfdDeadImage {
  uint64_t seen = 0;
  uint64_t consumed = 0;
  bool known = false;
  // IdleLocked: an unknown image is entered now (seen = frame), so it is not idle.
  constexpr bool Idle(uint64_t frame) const {
    return known && frame > seen + kPfdIdleFrames && frame > consumed + kPfdIdleFrames;
  }
  constexpr void Enter(uint64_t frame) {
    if (!known) {
      known = true;
      seen = frame;
    }
  }
  constexpr void Consume(uint64_t frame) {
    Enter(frame);
    consumed = frame;
  }
  // A write (scope / transfer into the image): skipped when idle (the stereo layer enters the image either way).
  constexpr bool WriteRuns(uint64_t frame) {
    const bool idle = Idle(frame);
    Enter(frame);
    return !idle;
  }
};
