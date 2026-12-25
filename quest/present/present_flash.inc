// Texture-path flash diagnostics and gta4_quest_present_flash_guard. Included at the end of
// quest/present/present_stale.inc (inside rex::graphics::gta4_native; it uses PresentStaleState, NdLog, NdNowNs).
// Pure decisions: present_flash_logic.h; host test quest/present/tests/present_flash_tests.cpp (run by
// run_present_stale_tests.sh).
//
// FACTS KEPT (recorder thread; a few stores per resolve / swap, one map lookup per present):
//   * per NativeTextureImage: quest_written_image (the VkImage its last stamped write put content in: RecordResolve's
//     destination image, or for a resolve swap the surface image the texture received), the content source of that
//     write (surface pointer, lifetime, VkImage, colour writer serial at the write: guard 2), quest_swap_frame (the
//     last swap that traded its image), quest_presented (it was a present generation);
//   * per frame: the record loop's resolve into the present generation (index / frame size / next command type /
//     resolve swap planned: why A11 did not take it);
//   * across frames: whether the last PUBLISHED present went through the surface path, the last 8 published VkImages
//     with the frame of their last publication, a ring of the last 16 resolve swaps that touched a presented texture
//     or the A11 surface's image.
// LOGS (GTA4ND): the present-stale line (every 5 s) gets " flash_guard=G flash_tex=.. flash_wrote=..
//   flash_after_surface=.. flash_mismatch=.. flash_swap_recent=.. flash_old_image=.. flash_suspect=.. flash_refused=..
//   flash_surface=.. flash_gave_up=.. flash_budget=.. flash_latched=.."; per texture-path present (at most 16 per window) a "present-flash" line:
//   f=<submitted> clock= gen= handle= shown=<VkImage> written=<VkImage of its last write> kind= write= content=
//   wrote= mismatch=[(latched)] after_surface= a11_img=<last published surface VkImage>@<frame> shown_pub=<last frame the shown
//   VkImage was published, "-" never> src=<source surface handle>:<VkImage>:<intact> fb=<index>/<frame size>
//   next=<command type after it> swap_planned= swap_age= swaps=[frame:gen:surface:in>out ...] fb_dead=<where>:<idle>|-
//   fb_fix=<0|1> action=[ gave_up|gave_up(budget)]. (gta4_quest_present_fb_consume): fb_dead names this frame's
//   frontbuffer write of the shown generation (loop / deferred) and whether the stereo dead skip held its image idle
//   there (1 = the write is dropped unless fb_fix=1); the present-stale line gets " fb_consume=F fb_reads=..
//   fb_idle=.. fb_fixed=..".
// GUARD gta4_quest_present_flash_guard (hot reload, default 1): see present_flash_logic.h. 0 = today exactly.

#include "present/present_flash_logic.h"
#include "present/present_fb_dead_logic.h"  // (gta4_quest_present_fb_consume)

REXCVAR_DEFINE_UINT32(gta4_quest_present_flash_guard, 1, "GTA IV/Graphics/Native Renderer",
                      "A texture-path present right after a published A11 (surface-path) present, or "
                      "one showing another VkImage than its last write filled (old-frame / black flashes; logcat "
                      "GTA4ND present-flash). 0 = present it (today; diagnostics only), 1 = refuse the publication "
                      "(the presenter / XR repeat the previous frame), 2 = present the surface this frame's "
                      "frontbuffer resolve read when it still holds that content (else as 1)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_present_flash_guard_max, 2, "GTA IV/Graphics/Native Renderer",
                      "Consecutive refusals of gta4_quest_present_flash_guard after which a suspect "
                      "texture-path present is shown as today")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_present_flash_guard_budget, 4, "GTA IV/Graphics/Native Renderer",
                      "Refusals of gta4_quest_present_flash_guard at most in any "
                      "gta4_quest_present_flash_guard_budget_frames title frames (max 16); past it a suspect present "
                      "is shown as today (flash_budget)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_present_flash_guard_budget_frames, 120, "GTA IV/Graphics/Native Renderer",
                      "The window of gta4_quest_present_flash_guard_budget in title frames (0 = no rate "
                      "cap, only gta4_quest_present_flash_guard_max)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint32_t kPfEventLogsPerWindow = 16;
}  // namespace

// present_fb_dead_logic.h: the root cause of the texture-path flashes is the stereo layer's dead skip, not a resolve
// swap. The frontbuffer textures are eye-size images A11 never presents, so after 120 frames the dead skip drops every
// write into them; a texture-path present writes the frontbuffer and samples it in the same frame, and the write comes
// before the present's draw (the first consumption): it is dropped and the present shows the last write that ran (~120
// frames after the previous present of that generation). PresentFbConsume marks the image read right before that write.
REXCVAR_DEFINE_UINT32(gta4_quest_present_fb_consume, 1, "GTA IV/Graphics/Native Renderer",
                      "Before writing the frontbuffer texture a texture-path present samples in the same "
                      "frame (the frontbuffer resolve A11 did not take, or the deferred A11 resolve into this frame's "
                      "present generation), mark its VkImage read for the stereo dead skip so the write is not "
                      "dropped (old-frame / black flashes). 0 = today (the dead skip drops it; diagnostics only)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

void Gta4NativeGraphicsSystem::PresentFlashNoteFbResolve(size_t command_index, size_t frame_size, uint8_t next_type,
                                                         bool swap_planned) {
  if (!present_stale_) return;
  PresentStaleState& s = *present_stale_;
  s.fb_frame = PresentStaleClock();
  s.fb_index = uint32_t(command_index);
  s.fb_size = uint32_t(frame_size);
  s.fb_next = next_type;
  s.fb_swap = swap_planned;
}

// The record loop (kPfdInLoop: the resolve into the present generation A11 did not take) and the frame start
// (kPfdDeferred: the deferred A11 resolve into this frame's present generation) call this right before RecordResolve.
// The VkImage is the destination's at that point (RecordResolve writes it; a planned swap of this very resolve
// replaces it with the surface's image, which the frame rendered: consuming the old one is harmless).
void Gta4NativeGraphicsSystem::PresentFbConsume(uint64_t generation, uint8_t where) {
  const auto entry = native_texture_images_.find(generation);
  NativeTextureImage* frontbuffer = entry != native_texture_images_.end() ? entry->second.get() : nullptr;
  if (!frontbuffer || !frontbuffer->resource.image) return;
  const bool consume = PfdConsume(REXCVAR_GET(gta4_quest_present_fb_consume), true);
  const bool idle = quest_stereo::FrameRead(frontbuffer->resource.image, consume);
  if (!present_stale_) return;
  PresentStaleState& s = *present_stale_;
  s.fbc_frame = PresentStaleClock();
  s.fbc_generation = generation;
  s.fbc_where = where;
  s.fbc_idle = idle;
  s.fbc_consumed = consume;
  ++s.fbc_win_reads;
  if (idle) ++s.fbc_win_idle;
  if (idle && consume) ++s.fbc_win_fixed;
}

Gta4NativeGraphicsSystem::NativeSurfaceImage* Gta4NativeGraphicsSystem::PresentFlashSource(const NativeTextureImage& shown, bool& intact) {
  intact = false;
  const void* recorded = shown.quest_write_source;
  if (!recorded) return nullptr;
  NativeSurfaceImage* found = nullptr;
  for (const auto& surface : native_surface_images_) {  // suspect frames only: a pointer compare per surface
    if (surface.get() == recorded) {
      found = surface.get();
      break;
    }
  }
  const bool shape =
      found && found->samples == VK_SAMPLE_COUNT_1_BIT && found->aspect == VK_IMAGE_ASPECT_COLOR_BIT &&
      !found->is_reflection && found->resource.image && found->resource.view &&
      found->layout != VK_IMAGE_LAYOUT_UNDEFINED && found->width == shown.width && found->height == shown.height &&
      found->logical_width == shown.logical_width && found->logical_height == shown.logical_height &&
      !pending_surface_release_ids_.contains(found->lifetime_id) &&
      (shown.last_write_kind == kPsWriteResolve || shown.last_write_kind == kPsWriteDeferred);
  intact = PfSourceOk(found != nullptr, shape, shown.quest_write_source_lifetime, found ? found->lifetime_id : 0,
                      shown.quest_write_source_image,
                      found ? NativeVulkanHandleIdentity(found->resource.image) : 0,
                      shown.quest_write_source_serial, found ? found->aspect_content.color.writer_serial : 0);
  return found;
}

uint8_t Gta4NativeGraphicsSystem::PresentFlashJudge(uint32_t submitted_frame,
                                                    const std::shared_ptr<const NativeTextureResource>& present_source,
                                                    bool temporal, NativeSurfaceImage* present_surface,
                                                    uint8_t stale_action, NativeSurfaceImage*& flash_surface) {
  flash_surface = nullptr;
  if (!present_stale_ || !present_source) return kPfActPresent;
  PresentStaleState& s = *present_stale_;
  s.flash_pending = false;
  PfInput in;
  in.guard = REXCVAR_GET(gta4_quest_present_flash_guard);
  in.max_run = REXCVAR_GET(gta4_quest_present_flash_guard_max);
  in.frame = PresentStaleClock();
  in.last_published_surface = s.flash_last_surface;
  in.stale_acts = stale_action != kPsActPresent;
  in.refused_run = s.flash_run;
  in.latch = s.flash_latch;
  NativeTextureImage* shown = nullptr;
  if (!temporal) {
    const auto entry = native_texture_images_.find(present_source->generation);
    shown = entry != native_texture_images_.end() ? entry->second.get() : nullptr;
    if (shown) shown->quest_presented = true;  // its swaps enter the frontbuffer swap ring
  }
  uint64_t presented = 0;
  if (temporal) {
    in.path = kPsPathTemporal;
  } else if (present_surface) {
    in.path = kPsPathSurface;
    presented = NativeVulkanHandleIdentity(present_surface->resource.image);
  } else {
    if (!shown) return kPfActPresent;  // RecordPresent rejects it (source-generation-not-prepared)
    in.path = kPsPathTexture;
    in.write_frame = shown->last_write_frame;
    in.shown_image = NativeVulkanHandleIdentity(shown->resource.image);
    in.written_image = shown->quest_written_image;
    presented = in.shown_image;
  }
  if (in.path == kPsPathTexture && in.guard != 0)  // texture-path presents only: the rest is never refused
    in.budget_ok = s.flash_budget.Allows(in.frame, REXCVAR_GET(gta4_quest_present_flash_guard_budget),
                                         REXCVAR_GET(gta4_quest_present_flash_guard_budget_frames));
  PfDecision d = PfDecide(in);
  NativeSurfaceImage* source = nullptr;
  bool source_intact = false;
  if (d.judged && (d.suspect || s.flash_logs < kPfEventLogsPerWindow)) {
    source = PresentFlashSource(*shown, source_intact);  // the log's src= and guard 2's candidate
    if (d.suspect && in.guard >= 2 && d.wrote && !in.stale_acts && source_intact) {
      in.source_ok = true;
      d = PfDecide(in);
    }
  }
  s.flash_run = PfNextRun(s.flash_run, d.action);
  s.flash_latch = PfNextLatch(s.flash_latch, in, d);
  if (d.action == kPfActRefuse) s.flash_budget.Note(in.frame);
  if (d.action == kPfActSurface) {
    flash_surface = source;
    presented = NativeVulkanHandleIdentity(source->resource.image);
  }
  s.flash_pending = true;
  s.flash_pending_path = in.path;
  s.flash_pending_action = d.action;
  s.flash_pending_image = presented;
  if (!d.judged) return d.action;
  PfFacts facts;
  facts.swap_recent = shown->quest_swap_frame && PsAge(in.frame, shown->quest_swap_frame) <= kPfSwapRecentFrames;
  const uint32_t shown_pub = s.flash_published.LastFrame(in.shown_image);
  facts.old_image = shown_pub && PsAge(in.frame, shown_pub) > kPfSwapRecentFrames;
  s.flash_window.Add(d, facts);
  if (s.flash_logs < kPfEventLogsPerWindow) {
    ++s.flash_logs;
    std::string swaps;
    for (size_t i = 0; i < 4; ++i) {
      const PfSwapEntry* e = s.flash_swaps.Newest(i);
      if (!e) break;
      swaps += fmt::format("{}{}:{}:{:08X}:{:x}>{:x}", i ? " " : "", e->frame, e->generation, e->surface_handle,
                           e->image_in, e->image_out);
    }
    const bool fb_this_frame = s.fb_frame == in.frame;
    // This frame's frontbuffer write of the shown generation and the dead skip's view of its image.
    const bool fbc_this_frame = s.fbc_frame == in.frame && s.fbc_generation == present_source->generation;
    NdLog(fmt::format(
        "present-flash f={} clock={} gen={} handle={:08X} shown={:x} written={:x} kind={} write={} content={} "
        "wrote={} mismatch={}{} after_surface={} a11_img={:x}@{} shown_pub={} src={:08X}:{:x}:{} fb={} next={} "
        "swap_planned={} swap_age={} swaps=[{}] fb_dead={} fb_fix={} action={}{}",
        submitted_frame, in.frame, present_source->generation, present_source->handle, in.shown_image,
        in.written_image,
        kPsWriteNames[shown->last_write_kind < kPsWriteKinds ? shown->last_write_kind : 0], shown->last_write_frame,
        shown->content_frame, d.wrote ? 1 : 0, d.mismatch ? 1 : 0, d.latched ? "(latched)" : "",
        d.after_surface ? 1 : 0,
        s.flash_last_surface_image, s.flash_last_surface_frame,
        shown_pub ? std::to_string(shown_pub) : std::string("-"), source ? source->descriptor.handle : 0,
        source ? NativeVulkanHandleIdentity(source->resource.image) : 0, source_intact ? 1 : 0,
        fb_this_frame ? fmt::format("{}/{}", s.fb_index, s.fb_size) : std::string("-"),
        fb_this_frame && s.fb_next != 0xFF ? std::to_string(s.fb_next) : std::string("-"),
        fb_this_frame && s.fb_swap ? 1 : 0,
        shown->quest_swap_frame ? std::to_string(PsAge(in.frame, shown->quest_swap_frame)) : std::string("-"), swaps,
        fbc_this_frame ? fmt::format("{}:{}", kPfdWhereNames[s.fbc_where < 3 ? s.fbc_where : 0], s.fbc_idle ? 1 : 0)
                       : std::string("-"),
        fbc_this_frame && s.fbc_consumed ? 1 : 0,
        kPfActNames[d.action < 3 ? d.action : 0], d.gave_up ? (d.budget ? " gave_up(budget)" : " gave_up") : ""));
  }
  return d.action;
}

// PresentStaleAfterPresent: the published path / image; the window counters appended to the present-stale line.
void Gta4NativeGraphicsSystem::PresentFlashAfterPresent(bool recorded) {
  PresentStaleState& s = *present_stale_;
  if (!s.flash_pending) return;
  s.flash_pending = false;
  s.flash_last_surface =
      PfPublishedSurface(s.flash_last_surface, s.flash_pending_path, s.flash_pending_action, recorded);
  if (!recorded || s.flash_pending_action == kPfActRefuse) return;
  const uint32_t frame = PresentStaleClock();
  s.flash_published.Note(s.flash_pending_image, frame);
  if (s.flash_pending_path == kPsPathSurface || s.flash_pending_action == kPfActSurface) {
    s.flash_last_surface_image = s.flash_pending_image;
    s.flash_last_surface_frame = frame;
  }
}

std::string Gta4NativeGraphicsSystem::PresentFlashReport() {
  PresentStaleState& s = *present_stale_;
  std::string line = fmt::format(" flash_guard={}", REXCVAR_GET(gta4_quest_present_flash_guard));
  for (uint32_t i = 0; i < kPfCSlots; ++i) line += fmt::format(" {}={}", kPfCNames[i], s.flash_window.c[i]);
  // Frontbuffer writes a texture-path present read in the same frame / of them with the image idle for the dead skip
  // (dropped without the fix) / of those kept by gta4_quest_present_fb_consume.
  line += fmt::format(" fb_consume={} fb_reads={} fb_idle={} fb_fixed={}", REXCVAR_GET(gta4_quest_present_fb_consume),
                      s.fbc_win_reads, s.fbc_win_idle, s.fbc_win_fixed);
  s.fbc_win_reads = s.fbc_win_idle = s.fbc_win_fixed = 0;
  s.flash_window.Reset();
  s.flash_logs = 0;
  return line;
}
