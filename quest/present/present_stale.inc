// Rare one-frame flashes of 10-35 s old content (a loading screen, black, an old frame) upstream of XR. Included by
// graphics_system.cpp inside rex::graphics::gta4_native after
// nd_bloom_off.inc (it uses NdLog / NdNowNs). Pure decisions: present_stale_logic.h; host test
// quest/present/tests/run_present_stale_tests.sh.
//
// CLOCK. The stamps use the title-frame clock of this file (PresentStaleClock = PsClock::Now), not submitted_frame: a
// texture lock's flush records part of the next title frame with submitted_frame 0, and textures are created /
// uploaded before the frame's RecordNativeFrame. PresentStaleFrameStart (PsClock::Begin) starts a new title frame at
// the first RecordNativeFrame after a title part; PresentStaleFrameEnd (PsClock::End, a scope exit of
// RecordNativeFrame) closes it after the title part. So the flush parts, the title part and the writes before the
// frame's first part all carry the frame's PsSerialRing value; it starts at 1 (0 = never). (the clock used to advance
// at the START of the title part, so the title part read frame+1 while its ring entry and its flush
// part's writes were the frame: the deferred A11 resolve in a flush part was "stale" every such frame.)
//
// DIAGNOSTICS (always on; recorder thread; per frame a few loads and stores, one map lookup at the present):
//   * every writer of a NativeTextureImage that can be a present source stamps last_write_frame / content_frame /
//     last_write_kind: the upload (GetOrCreateTextureImage; content_frame 0 = guest memory, unknown), RecordResolve (mark_completed_resolve: copy,
//     conversion, identical-resolve reuse; the fast swap; the deferred A11 resolve at the frame start, kind
//     "deferred"), ExecuteResolveSwap (PresentStaleNoteSwap: the stamps travel with the images; the surface that
//     receives the texture's old image is marked quest_swap_in_*), the packed-depth alias conversion. Not stamped
//     (never a present source - depth / G-buffer / HDR / shadow / fog / lighting textures): nd_r3_chain debt
//     payments, nd_fog, nd_sh_*, the R4 rename exchanges (texture 274); the E9 debt payment (nd_bcr.inc) writes content
//     RecordResolve already committed and stamped in the same frame;
//   * a surface's content frame: its colour writer serial mapped to a frame (PsSerialRing over the clock, 4096
//     frames), or the stamp a swapped-in image carried while nothing wrote the surface since;
//   * the present block (PresentStaleJudge) classifies each present: stale (the presented image's last write older
//     than this frame), back (its content older than the last published picture: the flash), the producer's
//     selection (direct / fetch-fallback: NativeCommand::quest_present_selection via FinishPresent), whether the
//     frame resolved the presented generation (same_gen_as_resolve: the record loop's resolve_matches_present or the
//     deferred A11 resolve), the deferred resolve, the surface path (A11), resolve-swap involvement;
//   * logcat GTA4ND every 5 s: "present-stale: guard=G frames=.. judged=.. stale=.. never=.. age_max=.. back=..
//     back_age_max=.. back_never=.. sel_fallback=.. back_fallback=.. same_gen_as_resolve=.. back_same_gen=..
//     deferred=.. surface=.. back_surface=.. swap_surf=.. back_swap_tex=.. back_upload=.. swaps=.. exempt=..
//     candidate=.. refused=.. gave_up=.." (counts in the window, ages in frames); per back present (8 per window)
//     "present-stale BACK f=.. clock=.. path=.. sel=.. gen=.. .. gpu_produced=.. dirty=.. upload=..".
// GUARD gta4_quest_present_stale_guard (hot reload; default 0 = today exactly; candidate default 2 after the A/B):
//   1  a back present shows this frame's last fresh full-size colour resolve (same extent and format as the stale
//      image, written this frame, content not older than the published picture) instead; none -> as 2;
//   2  a back present is not recorded: presenter_written stays false, so the refresher returns false and the
//      presenter / XR keep the previous frame (presenter.cpp RefreshGuestOutput: a failed refresh does not publish).
// gta4_quest_present_stale_guard_max (default 8): consecutive refusals after which a back present is shown as today
// (a persistently older source is the game's real picture). A CPU upload (content unknown) is back when it replaces
// published GPU content; only a DIRECTLY selected non-GPU-produced one (a splash) is exempt - a fetch-fallback upload
// (black / an old loading screen at the frontbuffer address) is guarded.

#include "present/present_stale_logic.h"
#include "present/present_flash_logic.h"  // (present_flash.inc, at the end of this file)

REXCVAR_DEFINE_UINT32(gta4_quest_present_stale_guard, 0, "GTA IV/Graphics/Native Renderer",
                      "A present whose content is older than the last published picture (a one-frame "
                      "flash of old content; logcat GTA4ND present-stale). 0 = present it (today; diagnostics "
                      "only), 1 = present this frame's last fresh full-size colour resolve instead (none: as 2), "
                      "2 = refuse the publication (the presenter / XR keep the previous frame)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_present_stale_guard_max, 8, "GTA IV/Graphics/Native Renderer",
                      "Consecutive refusals of gta4_quest_present_stale_guard after which an older "
                      "picture is presented as today")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint64_t kPsReportNs = 5000000000ull;
constexpr uint32_t kPsEventLogsPerWindow = 8;
}  // namespace

struct Gta4NativeGraphicsSystem::PresentStaleState {
  PsSerialRing<4096> ring;
  PsClock clock;               // the title frame (PresentStaleClock)
  uint64_t first_serial = 1;   // its first surface write serial
  bool same_gen = false;       // the present generation was resolved / deferred-resolved this frame
  bool deferred_ran = false;   // the deferred A11 resolve ran at this frame's start
  bool in_deferred = false;    // RecordResolve of the deferred A11 resolve in progress
  NativeTextureImage* candidate = nullptr;  // the frame's last full-size colour resolve destination
  uint64_t candidate_generation = 0;
  // Across frames.
  PsPicture published;  // the last published picture
  uint32_t run = 0;     // consecutive refusals
  // The judged present, for PresentStaleAfterPresent.
  PsDecision pending_decision;
  uint32_t pending_candidate = 0;
  bool pending = false;
  // Report window.
  PsWindow window;
  uint32_t event_logs = 0;
  uint64_t report_ns = 0;
  // present_flash.inc: texture-path flash facts and gta4_quest_present_flash_guard.
  bool flash_last_surface = false;  // the last published present went through the surface (A11) path
  uint32_t flash_run = 0;           // consecutive refusals
  PfRefusalBudget flash_budget;     // the frames of the last refusals (gta4_quest_present_flash_guard_budget)
  PfMismatchLatch flash_latch;      // the mismatch last given up on
  PfPublishedImages<8> flash_published;
  PfSwapRing<16> flash_swaps;       // resolve swaps touching a presented texture or the A11 surface's image
  uint64_t flash_last_surface_image = 0;
  uint32_t flash_last_surface_frame = 0;
  bool flash_pending = false;
  uint8_t flash_pending_path = 0;
  uint8_t flash_pending_action = 0;
  uint64_t flash_pending_image = 0;
  uint32_t fb_frame = 0;  // the record loop's resolve into the present generation (PresentFlashNoteFbResolve)
  uint32_t fb_index = 0;
  uint32_t fb_size = 0;
  uint8_t fb_next = 0xFF;
  bool fb_swap = false;
  PfWindow flash_window;
  uint32_t flash_logs = 0;
  // present_flash.inc PresentFbConsume: the frontbuffer write a texture-path present reads this frame, and whether the
  // dead skip held its image idle there (the write would have been dropped).
  uint32_t fbc_frame = 0;
  uint64_t fbc_generation = 0;
  uint8_t fbc_where = 0;  // kPfdInLoop / kPfdDeferred
  bool fbc_idle = false;
  bool fbc_consumed = false;
  uint32_t fbc_win_reads = 0, fbc_win_idle = 0, fbc_win_fixed = 0;  // report window
};

uint32_t Gta4NativeGraphicsSystem::PresentStaleClock() const {
  if (!present_stale_) return 1;
  return present_stale_->clock.Now();
}

void Gta4NativeGraphicsSystem::PresentStaleFrameStart() {
  if (!present_stale_) present_stale_ = std::make_shared<PresentStaleState>();
  PresentStaleState& s = *present_stale_;
  // A title part closes the title frame (at PresentStaleFrameEnd); a lock's flush part belongs to the frame its title
  // part ends.
  if (s.clock.Begin(quest_frame_title_present_)) {
    s.first_serial = next_surface_write_serial_;
    s.ring.Push(s.clock.clock, next_surface_write_serial_);
    s.same_gen = s.deferred_ran = false;
    s.candidate = nullptr;
    s.candidate_generation = 0;
  }
  s.in_deferred = false;
  s.pending = false;
}

void Gta4NativeGraphicsSystem::PresentStaleFrameEnd() {
  if (present_stale_) present_stale_->clock.End();
}

uint32_t Gta4NativeGraphicsSystem::PresentStaleSurfaceContentFrame(const NativeSurfaceImage& surface) const {
  if (!present_stale_) return 0;
  const PresentStaleState& s = *present_stale_;
  const uint64_t serial = surface.aspect_content.color.writer_serial;
  const PsSurfaceState state =
      PsSurfaceFresh(serial, s.first_serial, surface.quest_swap_in_frame, surface.quest_swap_in_serial);
  return PsSurfaceContentFrame(state, surface.quest_swap_in_content_frame, s.ring.FrameOf(serial));
}

void Gta4NativeGraphicsSystem::PresentStaleNoteResolve(NativeTextureImage& destination, uint32_t content_frame,
                                                       uint64_t generation, uint8_t kind,
                                                       const NativeSurfaceImage* source) {
  const bool deferred = present_stale_ && present_stale_->in_deferred;
  destination.last_write_frame = PresentStaleClock();
  destination.content_frame = content_frame;
  destination.last_write_kind = deferred ? kPsWriteDeferred : kind;
  // (present_flash.inc): the image this write filled and its content source (guard 2).
  destination.quest_written_image = NativeVulkanHandleIdentity(destination.resource.image);
  destination.quest_write_source = source;
  destination.quest_write_source_lifetime = source ? source->lifetime_id : 0;
  destination.quest_write_source_image = source ? NativeVulkanHandleIdentity(source->resource.image) : 0;
  destination.quest_write_source_serial = source ? source->aspect_content.color.writer_serial : 0;
  if (!present_stale_) return;
  PresentStaleState& s = *present_stale_;
  if (deferred) s.deferred_ran = true;
  if (destination.aspect == VK_IMAGE_ASPECT_COLOR_BIT && !destination.is_reflection) {
    s.candidate = &destination;
    s.candidate_generation = generation;
  }
}

// ExecuteResolveSwap, before the images are exchanged: the texture gets the surface's image (and its content frame),
// the surface the texture's old image (marked: its content frame is that image's until the surface is written).
void Gta4NativeGraphicsSystem::PresentStaleNoteSwap(NativeSurfaceImage& surface, NativeTextureImage& texture) {
  const uint32_t surface_content = PresentStaleSurfaceContentFrame(surface);
  surface.quest_swap_in_frame = PresentStaleClock();
  surface.quest_swap_in_serial = surface.aspect_content.color.writer_serial;
  surface.quest_swap_in_content_frame = texture.content_frame;
  texture.last_write_frame = surface_content;
  texture.content_frame = surface_content;
  texture.last_write_kind = kPsWriteSwapLate;
  // (present_flash.inc): the texture now holds the surface's image (its content came with it).
  const uint64_t image_in = NativeVulkanHandleIdentity(surface.resource.image);
  const uint64_t image_out = NativeVulkanHandleIdentity(texture.resource.image);
  texture.quest_written_image = image_in;
  texture.quest_write_source = nullptr;
  texture.quest_swap_frame = surface.quest_swap_in_frame;
  if (!present_stale_) return;
  PresentStaleState& s = *present_stale_;
  ++s.window.c[kPsCSwaps];
  if (texture.quest_presented || (s.flash_last_surface_image &&
                                  (image_in == s.flash_last_surface_image || image_out == s.flash_last_surface_image))) {
    s.flash_swaps.Push(PfSwapEntry{surface.quest_swap_in_frame, surface.descriptor.handle,
                                   texture.source ? texture.source->generation : 0, image_in, image_out});
  }
}

void Gta4NativeGraphicsSystem::PresentStaleNoteSameGen() {
  if (present_stale_) present_stale_->same_gen = true;
}

void Gta4NativeGraphicsSystem::PresentStaleSetDeferred(bool active) {
  if (present_stale_) present_stale_->in_deferred = active;
}

uint8_t Gta4NativeGraphicsSystem::PresentStaleJudge(uint32_t submitted_frame,
                                                    const std::shared_ptr<const NativeTextureResource>& present_source,
                                                    bool temporal, NativeSurfaceImage* surface,
                                                    NativeTextureImage*& candidate) {
  candidate = nullptr;
  const uint8_t selection = present_stale_selection_;
  const bool selected_dirty = present_stale_dirty_;
  present_stale_selection_ = kPsSelNone;
  present_stale_dirty_ = false;
  if (!present_stale_ || !present_source) return kPsActPresent;
  PresentStaleState& s = *present_stale_;
  PsInput in;
  in.guard = REXCVAR_GET(gta4_quest_present_stale_guard);
  in.max_run = REXCVAR_GET(gta4_quest_present_stale_guard_max);
  in.frame = PresentStaleClock();
  in.selection = selection;
  in.gpu_produced = present_source->gpu_produced;
  in.last_content = s.published.content;
  in.last_gpu = s.published.gpu;
  in.refused_run = s.run;
  PsFrameFacts facts;
  facts.selection = selection;
  facts.same_gen = s.same_gen;
  facts.deferred = s.deferred_ran;
  NativeTextureImage* cand = nullptr;
  if (temporal) {
    in.path = facts.path = kPsPathTemporal;
  } else if (surface) {
    in.path = facts.path = kPsPathSurface;
    const uint64_t serial = surface->aspect_content.color.writer_serial;
    in.surface = PsSurfaceFresh(serial, s.first_serial, surface->quest_swap_in_frame, surface->quest_swap_in_serial);
    in.content_frame =
        PsSurfaceContentFrame(in.surface, surface->quest_swap_in_content_frame, s.ring.FrameOf(serial));
    facts.surface_swap_stale = in.surface.swap_stale;
  } else {
    const auto entry = native_texture_images_.find(present_source->generation);
    NativeTextureImage* shown = entry != native_texture_images_.end() ? entry->second.get() : nullptr;
    if (!shown) {
      // RecordPresent rejects it (source-generation-not-prepared): nothing is published.
      s.window.Add(facts, PsDecision{});
      return kPsActPresent;
    }
    in.path = facts.path = kPsPathTexture;
    in.last_write_frame = shown->last_write_frame;
    in.content_frame = shown->content_frame;
    in.upload = shown->last_write_kind == kPsWriteUpload;
    facts.last_write_kind = shown->last_write_kind;
    if (in.guard == 1 && s.candidate && s.candidate != shown) {
      const auto c = native_texture_images_.find(s.candidate_generation);
      NativeTextureImage* image = c != native_texture_images_.end() ? c->second.get() : nullptr;
      if (image && image == s.candidate && image->last_write_frame == in.frame &&
          image->aspect == VK_IMAGE_ASPECT_COLOR_BIT && image->format == shown->format &&
          image->width == shown->width && image->height == shown->height &&
          image->logical_width == shown->logical_width && image->logical_height == shown->logical_height &&
          image->layout != VK_IMAGE_LAYOUT_UNDEFINED && image->resource.image) {
        cand = image;
        in.candidate = true;
        in.candidate_content = image->content_frame;
      }
    }
  }
  const PsDecision d = PsDecide(in);
  s.window.Add(facts, d);
  s.run = PsNextRun(s.run, d.action);
  s.pending = true;
  s.pending_decision = d;  // d.content: the shown content (temporal: this frame's; upload: unknown)
  s.pending_candidate = in.candidate_content;
  if (d.action == kPsActCandidate) candidate = cand;
  if (d.back && s.event_logs < kPsEventLogsPerWindow) {
    ++s.event_logs;
    NdLog(fmt::format(
        "present-stale BACK f={} clock={} path={} sel={} gen={} handle={:08X} content={} published={} back_age={} "
        "write={} kind={} same_gen={} deferred={} swap_stale={} candidate={} gpu_produced={} dirty={} upload={} "
        "published_gpu={} action={}{}",
        submitted_frame, in.frame, kPsPathNames[in.path], kPsSelNames[selection < 3 ? selection : 0],
        present_source->generation, present_source->handle, in.content_frame, in.last_content,
        d.back_age == kPsAgeNever ? std::string("never") : std::to_string(d.back_age),
        in.path == kPsPathTexture ? in.last_write_frame : in.content_frame,
        in.path == kPsPathTexture ? kPsWriteNames[facts.last_write_kind < kPsWriteKinds ? facts.last_write_kind : 0]
                                  : "surface",
        s.same_gen ? 1 : 0, s.deferred_ran ? 1 : 0, facts.surface_swap_stale ? 1 : 0, in.candidate_content,
        present_source->gpu_produced ? 1 : 0, selected_dirty ? 1 : 0, d.upload ? 1 : 0, in.last_gpu ? 1 : 0,
        kPsActNames[d.action], d.gave_up ? " gave_up" : d.exempt ? " exempt" : ""));
  }
  return d.action;
}

void Gta4NativeGraphicsSystem::PresentStaleAfterPresent(bool recorded) {
  if (!present_stale_) return;
  PresentStaleState& s = *present_stale_;
  if (s.pending) {
    s.published = PsPublished(s.published, s.pending_decision, s.pending_candidate, recorded);
    s.pending = false;
  }
  PresentFlashAfterPresent(recorded);
  const uint64_t now = NdNowNs();
  if (!s.report_ns) s.report_ns = now;
  if (now - s.report_ns < kPsReportNs) return;
  s.report_ns = now;
  const PsWindow& w = s.window;
  std::string line = fmt::format("present-stale: guard={}", REXCVAR_GET(gta4_quest_present_stale_guard));
  for (uint32_t i = 0; i < kPsCSlots; ++i) {
    line += fmt::format(" {}={}", kPsCNames[i], w.c[i]);
    if (i == kPsCNever) line += fmt::format(" age_max={}", w.age_max);
    if (i == kPsCBack) line += fmt::format(" back_age_max={}", w.back_age_max);
  }
  line += PresentFlashReport();  // flash_guard= flash_tex= ... (present_flash.inc)
  NdLog(line);
  s.window.Reset();
  s.event_logs = 0;
}

#include "present/present_flash.inc"  // Texture-path flash diagnostics + guard
