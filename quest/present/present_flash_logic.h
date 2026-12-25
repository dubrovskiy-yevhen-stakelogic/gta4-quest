// The pure decisions of the texture-path flash diagnostics and of gta4_quest_present_flash_guard. Standalone (std
// only, plus present_stale_logic.h for the path enum): included by quest/present/present_flash.inc inside
// rex::graphics::gta4_native and by the host test quest/present/tests/present_flash_tests.cpp.
//
// THE PROBLEM (worn, video frame by frame). For 1-2 display frames an OLD complete game picture (5-27 s old, HUD
// minimap included) or a black picture is shown, ~5 per minute while driving. Every flash falls in a 5-s window whose
// "present-stale" line has frames > surface: 1-2 presents went through the TEXTURE path (the NativeTextureImage of the
// present generation) instead of the A11 surface path; the present-stale judge saw them fresh (last_write_frame ==
// frame, content_frame not older than the published one), so its stamps cannot be what tells a flash. The windows
// without texture-path presents had no flash.
//
// TWO RULES (a texture-path present is SUSPECT when either holds):
//   mismatch       the VkImage the present reads is not the VkImage the texture's last stamped write put its content
//                  in (quest_written_image: RecordResolve's destination image, or for a resolve swap the surface image
//                  the texture received). Every tracked writer keeps the two equal, so a mismatch is an image-identity
//                  exchange no stamp followed (the swap / rename hypothesis of the analysis) - proof that the stamps
//                  describe another image than the one shown;
//   after_surface  the last PUBLISHED present went through the surface path (A11). The mechanism behind the fresh
//                  stamps is not proven (docs: the candidates and what the per-event line will tell), and the video
//                  shows the flashes exactly on such presents, so a texture-path present right after A11 presents is
//                  held back: the previous (A11) picture is repeated instead. A texture path that persists (A11 off,
//                  HDR, SMAA, menus) is published from its second frame on (the last published path is then texture).
// THE GUARD (gta4_quest_present_flash_guard, hot reload, default 1):
//   0  today exactly: diagnostics only (the action is always kPfActPresent; RecordPresent unchanged);
//   1  a suspect present is refused (not recorded; the refresher returns false, presenter / XR keep the previous
//      frame - the guard-2 refusal machinery of gta4_quest_present_stale_guard and presenter.cpp's refused publish);
//   2  a suspect present that this frame wrote shows the content source of that write instead - the surface the
//      frontbuffer resolve read, when it still holds exactly what was resolved (same object, lifetime, VkImage, colour
//      writer serial; A11's shape): what A11 would have presented. Otherwise as 1.
// gta4_quest_present_flash_guard_max (default 2): consecutive refusals after which a suspect present is shown as today
// (a lasting switch to the texture path costs at most that many repeated frames).
// TWO MORE BOUNDS - a refusal repeats a frame, so the guard must never settle into a cycle:
//   RATE   gta4_quest_present_flash_guard_budget (default 4) refusals at most in any gta4_quest_present_flash_guard_
//          budget_frames (default 120) title frames (PfRefusalBudget: an exact sliding window). The run cap alone does
//          not bound a scene that ALTERNATES A11 / texture presents: every texture present follows a published A11
//          one (after_surface), every A11 present resets the run, so max_run is never reached and half the frames
//          would be refused. Worn 00:35: 0-2 texture presents per 5-s window (~180 frames), far under the budget. A
//          suspect present past the budget is shown as today (gave_up + budget; counter flash_budget).
//   LATCH  a mismatch the guard gave up on (max_run or budget) is accepted until the shown image, the written image
//          or the write stamp changes (PfMismatchLatch). A mismatch does not clear by itself (it needs a stamped
//          write to the shown image), so without the latch a lasting one (a re-presented frontbuffer with no write
//          after an unstamped exchange) would cycle refuse / refuse / present and publish 1 frame in 3. A new write
//          or another exchange makes a new triple: suspect again.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "present_stale_logic.h"

// The decision.
enum : uint8_t { kPfActPresent = 0, kPfActSurface = 1, kPfActRefuse = 2 };
constexpr const char* kPfActNames[3] = {"present", "surface", "refuse"};

// A resolve swap "touched" the shown image recently: within this many frames.
constexpr uint32_t kPfSwapRecentFrames = 120;

// The refusal rate budget: the frames of the last N refusals (0 = none).
constexpr size_t kPfBudgetSlots = 16;  // gta4_quest_present_flash_guard_budget is clamped to this
struct PfRefusalBudget {
  std::array<uint32_t, kPfBudgetSlots> frame{};
  size_t head = 0;
  // Whether one more refusal at `now` keeps at most `budget` refusals in the last `window` frames (now included).
  // window 0: no rate cap (only max_run). budget 0 with a window: never refuse.
  constexpr bool Allows(uint32_t now, uint32_t budget, uint32_t window) const {
    if (window == 0) return true;
    if (budget == 0) return false;
    if (budget > kPfBudgetSlots) budget = uint32_t(kPfBudgetSlots);
    const uint32_t kth = frame[(head + kPfBudgetSlots - budget) % kPfBudgetSlots];  // the budget-th most recent
    if (!kth || kth > now) return true;  // fewer refusals so far, or a clock that went backwards (device reset)
    return now - kth >= window;
  }
  constexpr void Note(uint32_t now) {
    frame[head] = now ? now : 1;
    head = (head + 1) % kPfBudgetSlots;
  }
};

// A mismatch the guard gave up on: (shown image, written image, write stamp).
struct PfMismatchLatch {
  uint64_t shown = 0;
  uint64_t written = 0;
  uint32_t write_frame = 0;
  constexpr bool Holds(uint64_t s, uint64_t w, uint32_t wf) const {
    return shown != 0 && s == shown && w == written && wf == write_frame;
  }
};

struct PfInput {
  uint32_t guard = 0;         // gta4_quest_present_flash_guard
  uint32_t max_run = 2;       // gta4_quest_present_flash_guard_max
  uint32_t frame = 0;         // the title frame (PsClock::Now)
  uint8_t path = kPsPathTexture;
  bool last_published_surface = false;  // the last published present went through the surface (A11) path
  uint32_t write_frame = 0;   // the shown texture's last stamped write (last_write_frame; 0 never)
  uint64_t shown_image = 0;   // the VkImage the present reads
  uint64_t written_image = 0; // the VkImage the texture's last stamped write put its content in (0 unknown)
  bool source_ok = false;     // guard 2: the content source surface of this frame's write still holds what it gave
  bool stale_acts = false;    // gta4_quest_present_stale_guard already replaced / refused this present
  uint32_t refused_run = 0;   // consecutive refusals so far
  bool budget_ok = true;      // PfRefusalBudget::Allows: one more refusal stays within the rate budget
  PfMismatchLatch latch;      // the mismatch last given up on
};

struct PfDecision {
  bool judged = false;         // a texture-path present
  bool wrote = false;          // the shown texture was written this frame
  bool mismatch = false;       // shown image != the image its last write put content in
  bool latched = false;        // ... the mismatch the guard last gave up on (accepted, not suspect)
  bool after_surface = false;  // follows a published surface-path present
  bool suspect = false;        // (mismatch && !latched) || after_surface
  uint8_t action = kPfActPresent;
  bool gave_up = false;  // the guard would refuse but hit max_run or the rate budget
  bool budget = false;   // ... the rate budget
};

constexpr PfDecision PfDecide(const PfInput& in) {
  PfDecision d;
  if (in.path != kPsPathTexture) return d;  // the surface (A11) and temporal paths are not judged
  d.judged = true;
  d.wrote = in.write_frame != 0 && in.write_frame == in.frame;
  d.mismatch = in.written_image != 0 && in.shown_image != in.written_image;
  d.latched = d.mismatch && in.latch.Holds(in.shown_image, in.written_image, in.write_frame);
  d.after_surface = in.last_published_surface;
  d.suspect = (d.mismatch && !d.latched) || d.after_surface;
  if (!d.suspect || in.guard == 0 || in.stale_acts) return d;
  if (in.guard >= 2 && d.wrote && in.source_ok) {
    d.action = kPfActSurface;
    return d;
  }
  if (in.refused_run >= in.max_run) {
    d.gave_up = true;
    return d;
  }
  if (!in.budget_ok) {
    d.gave_up = d.budget = true;
    return d;
  }
  d.action = kPfActRefuse;
  return d;
}

constexpr uint32_t PfNextRun(uint32_t run, uint8_t action) { return action == kPfActRefuse ? run + 1 : 0; }

// After the decision: a mismatch given up on is latched (accepted until its triple changes); otherwise unchanged.
constexpr PfMismatchLatch PfNextLatch(const PfMismatchLatch& latch, const PfInput& in, const PfDecision& d) {
  if (!d.gave_up || !d.mismatch) return latch;
  return PfMismatchLatch{in.shown_image, in.written_image, in.write_frame};
}

// After the present: whether the last PUBLISHED present went through the surface path. A present not recorded
// (refused by either guard, or rejected by RecordPresent) publishes nothing: unchanged (so consecutive texture-path
// presents after an A11 one stay suspect up to max_run). Guard 2's source surface is a surface-path picture (A11's
// content): the next texture-path present stays suspect too, so a lasting texture path with an intact source keeps
// showing the source surface (A11-equivalent) and otherwise is refused up to max_run.
constexpr bool PfPublishedSurface(bool last, uint8_t path, uint8_t action, bool recorded) {
  if (!recorded || action == kPfActRefuse) return last;
  return action == kPfActSurface || path == kPsPathSurface;
}

// Guard 2: the content source surface recorded at this frame's write still holds what it gave - found alive in the
// renderer's surface list (alive), same lifetime, same VkImage and the same colour writer serial as at the write, and
// A11's shape for the shown texture (shape_ok: single-sampled colour, not a reflection, view, defined layout, the
// texture's extent and logical extent, not pending release).
constexpr bool PfSourceOk(bool alive, bool shape_ok, uint64_t rec_lifetime, uint64_t lifetime, uint64_t rec_image,
                          uint64_t image, uint64_t rec_serial, uint64_t serial) {
  return alive && shape_ok && rec_image != 0 && rec_image == image && rec_lifetime == lifetime &&
         rec_serial != 0 && rec_serial == serial;
}

// The last few VkImages the presenter published, with the frame of their last publication: a texture-path present of
// an image that was last published long ago and whose stamps say fresh is the smoking gun of the analysis.
template <size_t N>
struct PfPublishedImages {
  std::array<uint64_t, N> image{};
  std::array<uint32_t, N> frame{};
  void Note(uint64_t img, uint32_t f) {
    if (!img) return;
    size_t slot = 0;
    for (size_t i = 0; i < N; ++i) {
      if (image[i] == img) {
        frame[i] = f;
        return;
      }
      if (frame[i] < frame[slot]) slot = i;  // the oldest (or empty) entry
    }
    image[slot] = img;
    frame[slot] = f;
  }
  uint32_t LastFrame(uint64_t img) const {  // 0: not among the last N
    if (!img) return 0;
    for (size_t i = 0; i < N; ++i)
      if (image[i] == img) return frame[i];
    return 0;
  }
};

// Resolve swaps that touched a presented texture or the A11 surface's image (the frontbuffer images), newest first.
struct PfSwapEntry {
  uint32_t frame = 0;
  uint32_t surface_handle = 0;
  uint64_t generation = 0;  // the texture's present generation
  uint64_t image_in = 0;    // the image the texture received (the surface's)
  uint64_t image_out = 0;   // the image the surface received (the texture's)
};
template <size_t N>
struct PfSwapRing {
  std::array<PfSwapEntry, N> e{};
  size_t count = 0;
  size_t head = 0;
  void Push(const PfSwapEntry& x) {
    e[head] = x;
    head = (head + 1) % N;
    if (count < N) ++count;
  }
  const PfSwapEntry* Newest(size_t i) const { return i < count ? &e[(head + N - 1 - i) % N] : nullptr; }
};

// Counters of a report window, appended to the present-stale line ("flash_guard=G flash_tex=.. ...").
enum : uint32_t {
  kPfCTex = 0,       // texture-path presents judged
  kPfCWrote,         // ... written this frame
  kPfCAfterSurface,  // ... following a published surface-path present
  kPfCMismatch,      // ... showing another VkImage than the one its last write put content in
  kPfCSwapRecent,    // ... whose texture a resolve swap touched within kPfSwapRecentFrames
  kPfCOldImage,      // ... showing a VkImage last published more than kPfSwapRecentFrames ago
  kPfCSuspect,       // mismatch || after_surface
  kPfCRefused,       // guard: publication refused
  kPfCSurface,       // guard 2: the write's source surface presented
  kPfCGaveUp,        // guard: max_run or the rate budget reached, presented as today
  kPfCBudget,        // ... the rate budget
  kPfCLatched,       // mismatch accepted: the latched one the guard gave up on
  kPfCSlots
};
constexpr const char* kPfCNames[kPfCSlots] = {"flash_tex",      "flash_wrote",   "flash_after_surface",
                                              "flash_mismatch", "flash_swap_recent", "flash_old_image",
                                              "flash_suspect",  "flash_refused", "flash_surface",
                                              "flash_gave_up",  "flash_budget",  "flash_latched"};

struct PfFacts {
  bool swap_recent = false;
  bool old_image = false;
};

struct PfWindow {
  std::array<uint32_t, kPfCSlots> c{};
  void Add(const PfDecision& d, const PfFacts& f) {
    if (!d.judged) return;
    ++c[kPfCTex];
    if (d.wrote) ++c[kPfCWrote];
    if (d.after_surface) ++c[kPfCAfterSurface];
    if (d.mismatch) ++c[kPfCMismatch];
    if (f.swap_recent) ++c[kPfCSwapRecent];
    if (f.old_image) ++c[kPfCOldImage];
    if (d.suspect) ++c[kPfCSuspect];
    if (d.action == kPfActRefuse) ++c[kPfCRefused];
    if (d.action == kPfActSurface) ++c[kPfCSurface];
    if (d.gave_up) ++c[kPfCGaveUp];
    if (d.budget) ++c[kPfCBudget];
    if (d.latched) ++c[kPfCLatched];
  }
  void Reset() { *this = PfWindow{}; }
};
