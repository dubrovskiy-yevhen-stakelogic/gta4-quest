// The pure decisions of the present-stale diagnostics and of gta4_quest_present_stale_guard. Standalone (std only):
// included by quest/present/present_stale.inc inside rex::graphics::gta4_native and by the host test
// quest/present/tests/present_stale_tests.cpp.
//
// THE QUESTION. A play session showed three one-frame flashes of 10-35 s old content (a loading screen, black, an old
// frame) upstream of XR. gta4_native presents one of two things at the end of a frame (graphics_system.cpp,
// RecordNativeFrame's present block):
//   * the SURFACE path (A11, gta4_native_present_from_surface): the frontbuffer's EDRAM surface itself, when the
//     frame's last command resolves into the present source; that resolve is deferred to the next frame's start;
//   * the TEXTURE path: the NativeTextureImage of present_source->generation. Its content is whatever its last writer
//     left: a resolve (RecordResolve, the deferred A11 resolve), a resolve swap (the image itself traded with a
//     surface's), an upload (a CPU texture) - or, for a GPU-produced texture never resolved, the transparent-black
//     initialization clear.
// Two stamps per NativeTextureImage (set by every writer): last_write_frame (the frame of the last write) and
// content_frame (the frame whose rendering the image holds: the source surface's content frame - its colour writer
// serial mapped to a frame by PsSerialRing, or, for a surface holding an image a resolve swap traded into it and not
// written since, the frame that image carried). 0 = never written with content (black) / older than the ring.
//   stale  (the raw diagnostic present-stale=N) the presented image's last write is older than this frame (texture
//          path: last_write_frame != frame; surface path: not written this frame, or holding a swapped-in image);
//          a repeat of the same picture (a static loading screen, a 0-command present) is stale and harmless;
//   back   the presented content is OLDER than the content last published (content_frame < last published content
//          frame): the picture goes back in time - the flash. The deferred A11 resolve (content = the previous
//          frame = what was published) and repeats are never back.
// The guard (gta4_quest_present_stale_guard, hot reload, default 0) acts on back only:
//   0  today exactly: diagnostics only (the decision is always kPsActPresent);
//   1  present the frame's last fresh full-size colour resolve instead (a texture written this frame by a resolve of
//      the presented image's extent and format whose content is not older than the published one); none, or the
//      surface path -> as 2;
//   2  refuse publication: RecordPresent is not recorded, the refresher returns false and the presenter / XR keep the
//      previous frame (presenter.cpp RefreshGuestOutput: a failed refresh does not publish).
// Both give up after gta4_quest_present_stale_guard_max consecutive refusals (default 8) and present as today: a
// persistently older source is the game's real picture (it then becomes the published content, so the next frames
// are not back and the guard is quiet).
// UPLOADS. A CPU-uploaded texture holds guest memory, not a rendered frame: its content frame is unknown (the upload
// is not "this frame's content"). It is back when the last published picture was GPU content (back_upload; e.g. the
// fetch-fallback picks a CPU texture built from the frontbuffer address: zeros = black, or an old loading screen the
// CPU left there). The guard leaves it alone only when the producer selected it DIRECTLY and it is not GPU-produced (a
// splash / loading screen the game presents: exempt, counted); a fetch-fallback upload is guarded like any back
// present. Publishing an upload keeps the last GPU content frame (the next GPU frames are compared with it) and clears
// "last published was GPU content", so a repeated upload is not back again (limit: an upload right after another
// published upload is not judged - both contents are unknown).
// CLOCK (PsClock). The stamps and the judged frame use one title-frame value per title frame: a lock's flush parts and
// the title part that ends the frame record with the same value as the PsSerialRing entry; the value advances only
// after the title part has been recorded (writes between frames - uploads before the next part - belong to the next
// frame).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

// NativeTextureImage::last_write_kind.
enum : uint8_t {
  kPsWriteNone = 0,     // never written with content (a GPU-produced image's initialization clear only)
  kPsWriteUpload,       // CPU texture upload at creation (content_frame 0: guest memory, not a rendered frame)
  kPsWriteResolve,      // RecordResolve (copy / conversion / identical-resolve reuse)
  kPsWriteDeferred,     // RecordResolve of the deferred A11 frontbuffer resolve at the frame start
  kPsWriteSwapFast,     // RecordResolve's fast swap (the rendered surface image became the texture's)
  kPsWriteSwapLate,     // ExecuteResolveSwap outside the fast path (FinalizePlannedResolveSwaps, or before a resolve
                        // into the swapped-in image): the texture now holds the surface's image
  kPsWritePackedDepth,  // packed-depth alias conversion
  kPsWriteKinds
};
constexpr const char* kPsWriteNames[kPsWriteKinds] = {"never", "upload", "resolve", "deferred",
                                                       "swap_fast", "swap_late", "packed_depth"};

// The producer's present source selection (graphics_system.cpp SubmitTitleCommand kPresent).
enum : uint8_t { kPsSelNone = 0, kPsSelDirect = 1, kPsSelFallback = 2 };
constexpr const char* kPsSelNames[3] = {"none", "direct", "fetch-fallback"};

// What the present block presents.
enum : uint8_t { kPsPathTexture = 0, kPsPathSurface = 1, kPsPathTemporal = 2 };
constexpr const char* kPsPathNames[3] = {"texture", "surface", "temporal"};

// The decision.
enum : uint8_t { kPsActPresent = 0, kPsActCandidate = 1, kPsActRefuse = 2 };
constexpr const char* kPsActNames[3] = {"present", "candidate", "refuse"};

constexpr uint32_t kPsAgeNever = 0xFFFFFFFFu;

// Age in frames of something stamped `stamp` (0 = never / unknown) seen at `frame`.
constexpr uint32_t PsAge(uint32_t frame, uint32_t stamp) {
  if (!stamp || stamp > frame) return kPsAgeNever;
  return frame - stamp;
}

// A surface's colour content: written this frame (its writer serial is at or after the frame's first serial) and
// not holding an image a resolve swap traded into it without a write since.
struct PsSurfaceState {
  bool fresh = false;
  bool swap_stale = false;
};
constexpr PsSurfaceState PsSurfaceFresh(uint64_t color_writer_serial, uint64_t frame_first_serial,
                                        uint32_t swap_in_frame, uint64_t swap_in_serial) {
  PsSurfaceState s;
  s.swap_stale = swap_in_frame != 0 && color_writer_serial == swap_in_serial;
  s.fresh = color_writer_serial >= frame_first_serial && !s.swap_stale;
  return s;
}
// Its content frame: the swapped-in image's (the stamp it carried) or its writer serial's frame (PsSerialRing).
constexpr uint32_t PsSurfaceContentFrame(const PsSurfaceState& s, uint32_t swap_in_content_frame,
                                         uint32_t writer_serial_frame) {
  return s.swap_stale ? swap_in_content_frame : writer_serial_frame;
}

struct PsInput {
  uint32_t guard = 0;    // gta4_quest_present_stale_guard
  uint32_t max_run = 8;  // gta4_quest_present_stale_guard_max
  uint32_t frame = 0;    // the title frame (PsClock::Now)
  uint8_t path = kPsPathTexture;
  uint8_t selection = kPsSelNone;  // the producer's selection (direct / fetch-fallback)
  uint32_t last_write_frame = 0;   // texture path: the presented image's write stamp
  PsSurfaceState surface{};        // surface path
  uint32_t content_frame = 0;      // the presented content (0 = never / unknown)
  bool upload = false;             // texture path: the image's last write is a CPU upload (content unknown)
  bool gpu_produced = true;        // texture path: the selected resource is GPU-produced
  uint32_t last_content = 0;       // content frame of the last published GPU picture (0 = none yet)
  bool last_gpu = false;           // the last published picture was GPU content (not an upload)
  bool candidate = false;          // guard 1: a fresh full-size colour resolve texture of the shown extent / format
  uint32_t candidate_content = 0;
  uint32_t refused_run = 0;  // consecutive refusals so far
};

struct PsDecision {
  bool judged = false;
  bool stale = false;
  uint32_t age = 0;  // stale: frames since the last write (kPsAgeNever: never / unknown); fresh: 0
  bool back = false;
  uint32_t back_age = 0;  // back: frames since the presented content's frame (kPsAgeNever: never / unknown)
  bool exempt = false;    // back but a directly selected CPU upload (a splash): the guard does not act
  bool upload = false;    // texture path, a CPU upload: content unknown (UPLOADS above)
  uint32_t content = 0;   // the content frame this present shows (upload: 0 = unknown; temporal: the frame)
  uint8_t action = kPsActPresent;
  bool gave_up = false;  // the guard would act but hit max_run
};

constexpr PsDecision PsDecide(const PsInput& in) {
  PsDecision d;
  if (in.path == kPsPathTemporal) {  // the temporal display image: not judged (off on the Quest)
    d.content = in.frame;
    return d;
  }
  d.judged = true;
  if (in.path == kPsPathSurface) {
    d.stale = !in.surface.fresh;
    d.age = d.stale ? PsAge(in.frame, in.content_frame) : 0;
  } else {
    d.stale = !in.last_write_frame || in.last_write_frame != in.frame;
    d.age = d.stale ? PsAge(in.frame, in.last_write_frame) : 0;
  }
  // A frame counter that went backwards (a device reset) forgets the published content.
  const uint32_t last = in.last_content > in.frame ? 0 : in.last_content;
  d.upload = in.path == kPsPathTexture && in.upload;
  d.content = d.upload ? 0 : in.content_frame;
  // An upload's content is unknown: back when it replaces published GPU content.
  d.back = d.upload ? in.last_gpu && last != 0 : in.content_frame < last;
  if (!d.back) return d;
  d.back_age = d.upload ? kPsAgeNever : PsAge(in.frame, in.content_frame);
  if (d.upload && in.selection == kPsSelDirect && !in.gpu_produced) {
    d.exempt = true;  // the game presents a CPU texture (a splash / loading screen)
    return d;
  }
  if (in.guard == 0) return d;
  if (in.guard == 1 && in.candidate && in.path == kPsPathTexture && in.candidate_content &&
      in.candidate_content >= last && in.candidate_content <= in.frame) {
    d.action = kPsActCandidate;
    return d;
  }
  if (in.refused_run >= in.max_run) {
    d.gave_up = true;
    return d;
  }
  d.action = kPsActRefuse;
  return d;
}

constexpr uint32_t PsNextRun(uint32_t run, uint8_t action) { return action == kPsActRefuse ? run + 1 : 0; }

// The last published picture: its content frame (of the last GPU picture) and whether it was GPU content.
struct PsPicture {
  uint32_t content = 0;
  bool gpu = false;
};
// After the present: the shown content (presented as today), the candidate's (guard 1), an upload (the GPU content
// frame kept, gpu cleared), unchanged (refused, or the present was not recorded).
constexpr PsPicture PsPublished(PsPicture last, const PsDecision& d, uint32_t candidate_content, bool recorded) {
  if (!recorded || d.action == kPsActRefuse) return last;
  if (d.action == kPsActCandidate) return PsPicture{candidate_content, true};
  if (d.upload) return PsPicture{last.content, false};
  return PsPicture{d.content, true};
}

// The title-frame clock (present_stale.inc: PresentStaleFrameStart = Begin at RecordNativeFrame's start,
// PresentStaleFrameEnd = End at its every return (a scope exit), PresentStaleClock = Now). A part is a lock's flush
// part (title_part false) or the title part that ends the title frame. Every part of one title frame - and everything
// written between the previous title part and the frame's first part (texture uploads before the record) - reads the
// same Now(), the frame Begin pushed into PsSerialRing.
struct PsClock {
  uint32_t clock = 0;      // the title frame being / last recorded (0: none yet)
  bool advance = true;     // the last part was a title part: the next part starts a new title frame
  bool recording = false;  // between Begin and End
  bool title = false;      // the part being recorded is a title part
  // True when a new title frame starts (the caller pushes the ring and resets the frame's facts).
  bool Begin(bool title_part) {
    if (recording) End();  // a missed End (defensive): close the part first
    const bool started = advance;
    if (advance) {
      ++clock;
      advance = false;
    }
    recording = true;
    title = title_part;
    return started;
  }
  void End() {
    if (recording && title) advance = true;
    recording = false;
    title = false;
  }
  constexpr uint32_t Now() const { return clock + (advance ? 1u : 0u); }
};

// Frame of a surface write serial: a ring of (frame, the frame's first serial) pushed at every frame start; the
// newest entry whose first serial is <= the serial. 0 = older than the ring (unknown).
template <size_t N>
struct PsSerialRing {
  std::array<uint32_t, N> frame{};
  std::array<uint64_t, N> first{};
  size_t count = 0;
  size_t head = 0;  // next slot
  void Push(uint32_t f, uint64_t first_serial) {
    if (count) {
      const size_t last = (head + N - 1) % N;
      if (frame[last] == f) return;  // a second RecordNativeFrame of the same frame (a lock's flush first)
      if (first[last] > first_serial) count = 0;  // the serials restarted (renderer objects recreated)
    }
    frame[head] = f;
    first[head] = first_serial;
    head = (head + 1) % N;
    if (count < N) ++count;
  }
  uint32_t FrameOf(uint64_t serial) const {
    for (size_t i = 0; i < count; ++i) {
      const size_t k = (head + N - 1 - i) % N;
      if (first[k] <= serial) return frame[k];
    }
    return 0;
  }
};

// Counters of a report window (logcat GTA4ND "present-stale: ...", every 5 s).
enum : uint32_t {
  kPsCFrames = 0,     // RecordNativeFrame calls with a present source
  kPsCJudged,         // judged presents (not temporal, image prepared)
  kPsCStale,          // the presented image's last write is older than this frame (raw)
  kPsCNever,          // stale with no content write ever (black: initialization clear only) / unknown age
  kPsCBack,           // the presented content is older than the published one (flash candidates)
  kPsCBackNever,      // back with content never written (black) / older than the ring
  kPsCSelFallback,    // the producer selected the source by fetch-fallback
  kPsCBackFallback,   // back with fetch-fallback
  kPsCSameGen,        // present generation resolved (or deferred-resolved) this frame
  kPsCBackSameGen,    // back although the generation was resolved this frame (a resolve preserved / failed / old src)
  kPsCDeferred,       // a deferred A11 resolve ran at this frame's start
  kPsCSurface,        // presented via the surface path (A11)
  kPsCBackSurface,    // back on the surface path
  kPsCSwapSurf,       // back on the surface path, the surface holds a swapped-in texture image
  kPsCBackSwapTex,    // back on the texture path, its last write a resolve swap
  kPsCBackUpload,     // back on the texture path: a CPU upload replacing published GPU content (incl. exempt)
  kPsCSwaps,          // resolve swaps executed (all)
  kPsCExempt,         // back with static (uploaded) content: not acted on
  kPsCCandidate,      // guard 1: presented the candidate
  kPsCRefused,        // guard: publication refused
  kPsCGaveUp,         // guard: max_run reached, presented as today
  kPsCSlots
};
constexpr const char* kPsCNames[kPsCSlots] = {
    "frames", "judged", "stale", "never", "back", "back_never", "sel_fallback", "back_fallback",
    "same_gen_as_resolve", "back_same_gen", "deferred", "surface", "back_surface", "swap_surf", "back_swap_tex",
    "back_upload", "swaps", "exempt", "candidate", "refused", "gave_up"};

struct PsFrameFacts {
  uint8_t selection = kPsSelNone;
  bool same_gen = false;
  bool deferred = false;
  uint8_t path = kPsPathTexture;
  uint8_t last_write_kind = kPsWriteNone;  // texture path
  bool surface_swap_stale = false;         // surface path
};

struct PsWindow {
  std::array<uint32_t, kPsCSlots> c{};
  uint32_t age_max = 0;       // over stale frames with a known write age
  uint32_t back_age_max = 0;  // over back frames with a known content age
  void Add(const PsFrameFacts& f, const PsDecision& d) {
    ++c[kPsCFrames];
    if (f.selection == kPsSelFallback) ++c[kPsCSelFallback];
    if (f.same_gen) ++c[kPsCSameGen];
    if (f.deferred) ++c[kPsCDeferred];
    if (!d.judged) return;
    ++c[kPsCJudged];
    if (f.path == kPsPathSurface) ++c[kPsCSurface];
    if (d.stale) {
      ++c[kPsCStale];
      if (d.age == kPsAgeNever) ++c[kPsCNever];
      else if (d.age > age_max) age_max = d.age;
    }
    if (!d.back) return;
    ++c[kPsCBack];
    if (d.back_age == kPsAgeNever) ++c[kPsCBackNever];
    else if (d.back_age > back_age_max) back_age_max = d.back_age;
    if (f.selection == kPsSelFallback) ++c[kPsCBackFallback];
    if (f.same_gen) ++c[kPsCBackSameGen];
    if (f.path == kPsPathSurface) {
      ++c[kPsCBackSurface];
      if (f.surface_swap_stale) ++c[kPsCSwapSurf];
    } else if (f.last_write_kind == kPsWriteSwapFast || f.last_write_kind == kPsWriteSwapLate) {
      ++c[kPsCBackSwapTex];
    }
    if (d.upload) ++c[kPsCBackUpload];
    if (d.exempt) ++c[kPsCExempt];
    if (d.action == kPsActCandidate) ++c[kPsCCandidate];
    if (d.action == kPsActRefuse) ++c[kPsCRefused];
    if (d.gave_up) ++c[kPsCGaveUp];
  }
  void Reset() { *this = PsWindow{}; }
};
