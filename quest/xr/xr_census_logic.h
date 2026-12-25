// P2 diagnostics: the pure logic of the camera / pose censuses (quest/xr/xr_census.inc, quest/xr/xr_census_rec.inc)
// and of the dual depth capture (D2, quest/xr/xr_appsw_rec.inc / xr_appsw_depth2.inc). std only (host test:
// quest/xr/tests/xr_census_tests.cpp).
//
// Three bindings of "the camera of a presented frame" are compared (nothing here changes any binding in use):
//   wall last-wins  the newest FrameCamera call before FramePresented (pair_mutex order; today's s.frame_pose and P2's
//                   `pending`).
//   wall FIFO       the oldest camera call not yet consumed by a FramePresented (camq-like, no collapse).
//   stream          in COMMAND-STREAM order on the recorder: the kSceneToGBuffer kBegin markers between two Presents
//                   (the camera tag rides in RenderPhaseMarkerCommand::half_scene_texture, census only). The stream is
//                   written by several threads under command_capture_mutex_, so "last marker before the Present"
//                   reproduces the wall order; the census measures exactly that (stream_last vs wall_last).
//   img             image-bound: the markers between the resolve that produced the PREVIOUS presented
//                   image and the resolve that produced THIS one (the last kResolve into the Present's frontbuffer
//                   texture in the frame); markers after this frame's frontbuffer resolve carry over to the next
//                   frame. Its last tag is the image-bound camera candidate for F1.
//   sf              the guest submitted-frame counter at the camera call (+ 1 = the present it belongs to by the
//                   guest's own counter, as temporal_host's sequence); bumped on the render thread just before
//                   FramePresented, so it follows the wall order up to that gap.
// ALL of these are submission-order keys. A camera thread a steady full frame ahead (camera, marker and counter of N+1
// before frame N's resolve / Present while image N shows camera N) gives histograms of only "1" and 100 % wrong
// bindings in every key (test "steady shift"); only the image itself tells (the oracle re-keys a capture pair offline
// over the census_cam_<seq>_vi candidates) or a key taken from the executed draws (F1 (b)). Re-entries (the scheduler
// enters the same primary phase more than once, gta4_temporal_hooks.inc) are tagged and counted apart: never a camera
// of the wall FIFO / backlog, never a marker of the stream / image windows. The wall events and their stream positions
// are NOT one point - FramePresented runs ~80 lines before the Present command is queued, FrameCamera before
// FrameProjection / T-hold / the lighting scope and then the marker; "stream_last ~ wall_last differs" counts frames
// that fell into those gaps, not a refutation of this.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace quest_census {

// ---------------------------------------------------------------------------------------------- camera tag --
// Carried in RenderPhaseMarkerCommand::half_scene_texture of the kSceneToGBuffer kBegin marker (only while
// debug.gta4.xr_appsw_census 1; 0 otherwise = the field's old value; the field is read for kCompositePostFx only).
// Paired (was "matched"): FrameCamera's s.frame_pose was valid after the call, i.e. the commit pairing found a pose -
// INCLUDING the near match (score > 1.98); the P2 tail's tags_matched counts exact ones (1.9999), so the two numbers
// differ by design. Re-entry: this call re-entered the previous call's phase (same guest frame, a bitwise-equal view
// inverse); its seq is the original call's.
constexpr uint32_t kTagValid = 1u << 30, kTagPaired = 1u << 31, kTagReentry = 1u << 29, kTagSeqMask = 0x00FFFFFFu;
// Recorder event "the frame's frontbuffer resolve" in a CamFrameEvents list (never a tag: bit 30 clear, not 0).
constexpr uint32_t kEvFbResolve = 0x3FFFFFFFu;
inline uint32_t TagMake(uint32_t seq, bool paired, bool reentry = false) {
  return kTagValid | (paired ? kTagPaired : 0u) | (reentry ? kTagReentry : 0u) | (seq & kTagSeqMask);
}
inline bool TagValid(uint32_t t) { return t != kEvFbResolve && (t & kTagValid) != 0; }
inline uint32_t TagSeq(uint32_t t) { return TagValid(t) ? (t & kTagSeqMask) : 0u; }
inline bool TagPaired(uint32_t t) { return TagValid(t) && (t & kTagPaired) != 0; }
inline bool TagReentry(uint32_t t) { return TagValid(t) && (t & kTagReentry) != 0; }
// Camera sequence numbers: 1..kTagSeqMask, 0 = none (wraps past 0).
inline uint32_t NextSeq(uint32_t seq) {
  seq = (seq + 1) & kTagSeqMask;
  return seq ? seq : 1u;
}

// ---------------------------------------------------------------------------------------------- re-entry --
// The title hook's camera call against the previous one: kReentry = the same guest submitted frame and a bitwise-equal
// view inverse (temporal_host's SameTemporalScene: same sequence, same scene); kSameFrame = the same guest frame with
// ANOTHER view (a second camera before the guest Present: counted, kept as a camera); kNew otherwise (or without a
// counter). Caveat: a held head pose in a two-camera lead gives a bitwise-equal view too and reads as a re-entry - the
// census prints both counts.
enum class CamCall { kNew, kReentry, kSameFrame };
struct ReentryDetector {
  bool have = false;
  uint32_t sf = 0;
  float vi[16] = {};
  CamCall Check(bool sf_valid, uint32_t sf_now, const float v[16]) {
    CamCall r = CamCall::kNew;
    if (have && sf_valid && sf_now == sf)
      r = std::memcmp(vi, v, sizeof(vi)) == 0 ? CamCall::kReentry : CamCall::kSameFrame;
    have = sf_valid;
    sf = sf_now;
    std::memcpy(vi, v, sizeof(vi));
    return r;
  }
};

// ---------------------------------------------------------------------------------------------- lead census --
// Cameras per Present (k) and the backlog model: backlog = max(0, backlog + k - 1), capped at kBacklogCap. A Present
// is "in lead" when, after it, a camera issued for a LATER frame already exists (backlog > 0): with last-wins this
// Present was bound to a later frame's camera. A lead run = consecutive Presents in lead ("frames in lead", the 2+
// Present and the 1s after it until the next 0 closes it); runs are counted when they close.
struct LeadCensus {
  static constexpr int32_t kBacklogCap = 16;
  // window counters
  uint32_t presents = 0, k0 = 0, k1 = 0, k2 = 0, two_then_zero = 0, in_lead = 0, runs = 0, run_max = 0;
  uint32_t run_len[5] = {};  // closed runs of length 1, 2, 3-4, 5-8, 9+
  uint32_t backlog_max = 0, steady2 = 0;  // steady2: a 2+ Present right after a 2+ Present
  // state (kept across windows)
  uint32_t last = 1, run = 0;
  int32_t backlog = 0;
  void Present(uint32_t k) {
    ++presents;
    ++(k == 0 ? k0 : k == 1 ? k1 : k2);
    if (last >= 2 && k == 0) ++two_then_zero;
    if (last >= 2 && k >= 2) ++steady2;
    last = k;
    backlog = std::min(kBacklogCap, std::max(0, backlog + int32_t(std::min<uint32_t>(k, 64)) - 1));
    backlog_max = std::max(backlog_max, uint32_t(backlog));
    if (backlog > 0) {
      ++in_lead;
      ++run;
    } else if (run) {
      Close();
    }
  }
  void Close() {
    ++runs;
    run_max = std::max(run_max, run);
    ++run_len[run <= 1 ? 0 : run == 2 ? 1 : run <= 4 ? 2 : run <= 8 ? 3 : 4];
    run = 0;
  }
  void ResetWindow() {
    presents = k0 = k1 = k2 = two_then_zero = in_lead = runs = run_max = backlog_max = steady2 = 0;
    for (uint32_t& r : run_len) r = 0;
  }
};

// ---------------------------------------------------------------------------------------------- binding queue --
// Cameras in call order (wall) between Presents. Present() returns the last-wins and the FIFO binding and how many
// cameras arrived since the previous Present. No collapse (a census, not a binder in use); overflow drops the oldest.
struct Bind {
  uint32_t last = 0, fifo = 0, k = 0;
};
struct BindQueue {
  static constexpr int kCap = 8;
  uint32_t q[kCap] = {};
  int n = 0;
  uint32_t newest = 0, since = 0, overflow = 0;
  // the queue depth left after each Present's pop (0 / 1 / 2+): a FIFO that drifts (cameras the Presents never
  // consume) shows as 1 / 2+ growing window after window
  uint32_t depth[3] = {};
  void ResetWindow() {
    overflow = 0;
    depth[0] = depth[1] = depth[2] = 0;
  }
  void Camera(uint32_t seq) {
    if (n == kCap) {
      for (int i = 1; i < n; ++i) q[i - 1] = q[i];
      --n;
      ++overflow;
    }
    q[n++] = seq;
    newest = seq;
    ++since;
  }
  Bind Present() {
    Bind b;
    b.last = newest;
    b.k = since;
    if (n) {
      b.fifo = q[0];
      for (int i = 1; i < n; ++i) q[i - 1] = q[i];
      --n;
    }
    ++depth[n == 0 ? 0 : n == 1 ? 1 : 2];
    newest = 0;
    since = 0;
    return b;
  }
};

// Two bindings of the same Present compared (0 = none).
struct BindCompare {
  uint32_t same = 0, differs = 0, a_none = 0, b_none = 0, both_none = 0;
  void Add(uint32_t a, uint32_t b) {
    if (!a && !b) {
      ++both_none;
    } else if (!a) {
      ++a_none;
    } else if (!b) {
      ++b_none;
    } else {
      ++(a == b ? same : differs);
    }
  }
  void Reset() { same = differs = a_none = b_none = both_none = 0; }
};

// ---------------------------------------------------------------------------------------------- stream frame --
// One recorded frame (the commands between two Presents, in stream order) reduced by the recorder to events:
// a marker tag (kSceneToGBuffer kBegin; 0 = an untagged marker) or kEvFbResolve (the LAST resolve into the Present's
// frontbuffer texture; at most one per frame). At most kMaxEvents; the rest only counted (`markers` stays exact).
struct FrameEvents {
  static constexpr uint32_t kMaxEvents = 16;
  uint32_t ev[kMaxEvents] = {};
  uint32_t n = 0;
  uint32_t markers = 0;  // all kSceneToGBuffer kBegin markers of the frame (also past kMaxEvents; not re-entries)
  uint32_t reentry = 0;  // re-entry markers (tag kTagReentry): counted only, in no window
  uint32_t dropped = 0;  // events not listed (the list was full)
  bool fb = false;       // a frontbuffer resolve was found
  bool fb_lost = false;  // ... but its position could not be listed (the image window then ends at the Present,
                         // flagged)
  void Marker(uint32_t tag) {
    if (TagReentry(tag)) {
      ++reentry;
      return;
    }
    ++markers;
    if (n < kMaxEvents) {
      ev[n++] = tag;
    } else {
      ++dropped;
    }
  }
  void FbResolve() {  // replaces an earlier one (only the last counts)
    if (fb) {
      for (uint32_t i = 0; i < n; ++i)
        if (ev[i] == kEvFbResolve) {
          for (uint32_t j = i + 1; j < n; ++j) ev[j - 1] = ev[j];
          --n;
          break;
        }
    }
    fb = true;
    fb_lost = n >= kMaxEvents;
    if (fb_lost) {
      ++dropped;
    } else {
      ev[n++] = kEvFbResolve;
    }
  }
};
struct StreamBind {
  uint32_t k_stream = 0;  // markers between the previous Present and this one
  uint32_t k_img = 0;     // markers between the previous frontbuffer resolve and this one (carry + pre)
  uint32_t k_post = 0;    // markers of this frame after its frontbuffer resolve (carried to the next frame)
  uint32_t untagged = 0, paired = 0, reentry = 0;
  uint32_t stream_last = 0;  // the last valid tag's seq of the frame (0: none)
  uint32_t img_last = 0;     // the last valid tag's seq of the image window (0: none)
  uint32_t img_last_tag = 0; // its full tag (paired bit)
  bool fb = false, fb_lost = false;
};
struct StreamBinder {
  static constexpr uint32_t kCarryCap = 8;
  uint32_t carry[kCarryCap] = {};
  uint32_t carry_n = 0, carry_markers = 0;
  StreamBind Frame(const FrameEvents& f) {
    StreamBind b;
    b.k_stream = f.markers;
    b.fb = f.fb;
    b.fb_lost = f.fb_lost;
    b.reentry = f.reentry;
    uint32_t img[FrameEvents::kMaxEvents + kCarryCap] = {};
    uint32_t img_n = 0, img_markers = carry_markers;
    for (uint32_t i = 0; i < carry_n; ++i) img[img_n++] = carry[i];
    carry_n = 0;
    carry_markers = 0;
    bool after = false;
    uint32_t listed = 0;
    for (uint32_t i = 0; i < f.n; ++i) {
      const uint32_t e = f.ev[i];
      if (e == kEvFbResolve) {
        after = true;
        continue;
      }
      ++listed;
      if (!TagValid(e)) ++b.untagged;
      if (TagPaired(e)) ++b.paired;
      if (TagValid(e)) b.stream_last = TagSeq(e);
      if (after) {
        ++b.k_post;
        ++carry_markers;
        if (carry_n < kCarryCap) carry[carry_n++] = e;
      } else {
        ++img_markers;
        img[img_n++] = e;
      }
    }
    // Markers past kMaxEvents (not listed) came after the last listed event: on the side of the last state. Without a
    // frontbuffer resolve the image window ends at the Present (all markers go to it, nothing is carried).
    if (f.markers > listed) {
      const uint32_t extra = f.markers - listed;
      if (after) {
        b.k_post += extra;
        carry_markers += extra;
      } else {
        img_markers += extra;
      }
    }
    b.k_img = img_markers;
    for (uint32_t i = img_n; i-- > 0;)
      if (TagValid(img[i])) {
        b.img_last = TagSeq(img[i]);
        b.img_last_tag = img[i];
        break;
      }
    return b;
  }
};

// ---------------------------------------------------------------------------------------------- image key --
// Per Present, the title-side image identity (D1): the guest submitted-frame counter (device + 16544, bumped by the
// guest Present), the presented guest texture (frontbuffer), the generation of the native texture presented and the
// producer submit sequence of the frontbuffer resolve. Census: resolve found / missing, a new image generation or the
// same as before, gaps in the submitted-frame counter (frames the recorder never saw).
struct ImageKeyCensus {
  uint32_t frames = 0, fb_found = 0, fb_missing = 0, fb_multi = 0, gen_new = 0, gen_same = 0, sf_gap = 0,
           no_fb = 0, seq_back = 0;
  uint32_t last_sf = 0;
  uint64_t last_gen = 0, last_seq = 0;
  bool have = false;
  void Frame(uint32_t submitted_frame, uint32_t frontbuffer, uint64_t gen, uint32_t fb_resolves, uint64_t fb_seq) {
    ++frames;
    if (!frontbuffer) ++no_fb;
    if (fb_resolves) {
      ++fb_found;
      if (fb_resolves > 1) ++fb_multi;
    } else {
      ++fb_missing;
    }
    if (have) {
      ++(gen == last_gen ? gen_same : gen_new);
      if (submitted_frame != last_sf + 1) ++sf_gap;
      if (fb_seq && last_seq && fb_seq <= last_seq) ++seq_back;
    }
    have = true;
    last_sf = submitted_frame;
    last_gen = gen;
    if (fb_seq) last_seq = fb_seq;
  }
  void ResetWindow() { frames = fb_found = fb_missing = fb_multi = gen_new = gen_same = sf_gap = no_fb = seq_back = 0; }
};

// ---------------------------------------------------------------------------------------------- pose race (D3) --
// The angle between two unit quaternions (x, y, z, w), degrees.
inline double QuatAngleDeg(const float a[4], const float b[4]) {
  double d = 0.0;
  for (int i = 0; i < 4; ++i) d += double(a[i]) * double(b[i]);
  d = std::min(1.0, std::fabs(d));
  return 2.0 * std::acos(d) * 57.29577951308232;
}
// Bounded sample window (percentiles at report time).
struct Samples {
  static constexpr uint32_t kCap = 512;
  double v[kCap] = {};
  uint32_t n = 0, total = 0;
  double max = 0.0;
  void Add(double x) {
    ++total;
    max = std::max(max, x);
    if (n < kCap) v[n++] = x;
  }
  double Pct(double p) const {  // nearest rank over the kept samples (0 when empty)
    if (!n) return 0.0;
    double tmp[kCap];
    std::memcpy(tmp, v, sizeof(double) * n);
    const uint32_t rank = uint32_t(std::ceil(p / 100.0 * double(n)));  // 1-based nearest rank
    const uint32_t k = std::min<uint32_t>(n - 1, rank ? rank - 1 : 0);
    std::nth_element(tmp, tmp + k, tmp + n);
    return tmp[k];
  }
  void Reset() {
    n = total = 0;
    max = 0.0;
  }
};
// D3: the pose bound to a presented frame (FramePresented: s.frame_pose of the last FrameCamera, or the fallback)
// against the pose of the camera the frame is determined to belong to (wall FIFO; with the stream census on also the
// image-bound camera). Serial equality decides same / differs; the angle is kept for the differing ones.
struct PoseRace {
  uint32_t same = 0, differs = 0, fallback = 0, none = 0, unbound = 0;
  Samples deg;
  // bound_valid: the presented pose came from a camera (not the fallback, not empty); ref_valid: the reference camera
  // exists and had a pose (its frame_pose valid).
  void Add(bool bound_from_camera, bool bound_valid, uint32_t bound_serial, const float bound_q[4], bool ref_exists,
           bool ref_valid, uint32_t ref_serial, const float ref_q[4]) {
    if (!ref_exists) {
      ++none;
      return;
    }
    if (!bound_from_camera) {
      ++fallback;
      return;
    }
    if (!bound_valid || !ref_valid) {
      ++unbound;
      return;
    }
    if (bound_serial == ref_serial) {
      ++same;
    } else {
      ++differs;
      deg.Add(QuatAngleDeg(bound_q, ref_q));
    }
  }
  void Reset() {
    same = differs = fallback = none = unbound = 0;
    deg.Reset();
  }
};

// ---------------------------------------------------------------------------------------------- depth2 (D2) --
// The X2 copy (d810 -> 822, a depth resolve of the frame's eye depth before H3) among the frame's resolves: the LAST
// depth resolve whose source is the surface P2 reads at Present (the last eye-size depth scope = d810 after H3), with
// a destination of at least half the frame's area, noted BEFORE the last depth scope of the frame began (H3 forward-2
// is that last scope; a d810 resolve after it - a later copy, a diagnostic repeat - holds the glass and would falsely
// "refute" (A); the gmem probe's NdGmFindRoles picks X2 before S2 the same way). The candidates are kept in a ring of
// the LAST kCands (a frame with more eye-size depth resolves than that before X2 no longer loses X2), each with its
// index in the frame. Pointers are compared as opaque ids (the recorder passes the NativeSurfaceImage* of the
// resolve's source and of its content source (placement owner), and the P2 depth surface).
struct Depth2Pick {
  // per frame (Reset at the frame start)
  uint64_t gen = 0;               // the picked destination's generation (0: none)
  const void* src = nullptr;      // its source surface (the one compared)
  uint32_t depth_resolves = 0;    // depth resolves noted this frame (ok)
  uint32_t eye_size = 0;          // of them with a destination >= half the frame
  uint32_t candidates = 0;        // eye-size depth resolves (any source) - the census of X2 candidates
  uint32_t at_scope = 0;          // candidates noted when the last depth scope began (ScopeMark)
  bool scope_seen = false;
  uint32_t pick_index = 0;        // 1-based frame index of the picked candidate (0: none)
  uint32_t after_match = 0;       // matching candidates noted after the last depth scope began (never picked)
  struct Cand {
    const void* src = nullptr;
    const void* content = nullptr;
    uint64_t gen = 0;
    uint32_t index = 0;  // 0-based index among the frame's candidates
  };
  static constexpr uint32_t kCands = 8;
  Cand cand[kCands];
  void Reset() { *this = Depth2Pick{}; }
  void Note(bool depth, bool ok, const void* source, const void* content, uint64_t generation, uint32_t dst_w,
            uint32_t dst_h, uint32_t frame_w, uint32_t frame_h) {
    if (!depth || !ok || !generation) return;
    ++depth_resolves;
    if (uint64_t(dst_w) * dst_h * 2 < uint64_t(frame_w) * frame_h) return;
    ++eye_size;
    cand[candidates % kCands] = Cand{source, content, generation, candidates};
    ++candidates;
  }
  // The recorder's depth scope (AppswRecNoteScope, the scope that becomes P2's source): candidates noted from here on
  // are after it.
  void ScopeMark() {
    at_scope = candidates;
    scope_seen = true;
  }
  // At Present: the last candidate before the last depth scope whose source (or content source) is `p2_depth`.
  // Returns its generation (0: none; after_match then says whether one existed only after that scope).
  uint64_t Pick(const void* p2_depth) {
    gen = 0;
    src = nullptr;
    pick_index = 0;
    after_match = 0;
    if (!p2_depth) return 0;
    const uint32_t kept = std::min(candidates, kCands);
    for (uint32_t k = 0; k < kept; ++k) {
      const Cand& c = cand[(candidates - 1 - k) % kCands];  // newest first
      if (c.src != p2_depth && c.content != p2_depth) continue;
      if (!scope_seen || c.index >= at_scope) {
        ++after_match;
        continue;
      }
      if (!gen) {
        gen = c.gen;
        src = p2_depth;
        pick_index = c.index + 1;
      }
    }
    return gen;
  }
};

// ---------------------------------------------------------------------------------------------- F2' (822) --
// debug.gta4.xr_appsw_depth822 1 (reading the X2 copy 822 instead of d810 at Present took the see-through blocks
// from 67 % to 5 % and in-band from 23 % to 76 %; 822 is never nearer than d810): P2's own depth downsample
// (xr_appsw_rec.inc AppswRecRecord) reads 822 - the Depth2Pick above - when every check passes, else d810 for BOTH
// eyes (never 822 for one eye and d810 for the other). The recorder tells quest_xr through TagGuestDepth's
// flags: kDepth822Flag set = 822 was read; bits 16..23 = the why code of a d810 fallback (0 with the prop off).
constexpr uint32_t kDepth822Flag = 8u;  // TagGuestDepth flags bit 3 (1 / 2 / 4: left / right twin / mono)
constexpr uint32_t kDepth822WhyShift = 16u, kDepth822WhyMask = 0xFFu;
enum : uint32_t {
  k822Ok = 0,          // 822 read
  k822NoMatch = 1,     // no X2 candidate with d810 as its source (a scene without the X2 blit: interiors?)
  k822Gone = 2,        // the picked destination texture is gone / has no image or view
  k822View = 3,        // its sampled view is not DEPTH-only 2D single-sample (a COLOR resolve of unknown encoding)
  k822Layout = 4,      // its tracked layout is UNDEFINED
  k822AfterScope = 5,  // a d810 depth resolve only AFTER the last depth scope began (post-H3: never taken)
  k822Twin = 6,        // 822 has a stereo twin and d810 not, or the other way round (eyes would mix sources)
  k822Size = 7,        // 822's logical size differs from d810's (the downsample maps one size)
  k822Whys = 8
};
struct Depth822Check {
  uint64_t gen = 0;          // Depth2Pick::Pick(d810)
  uint32_t after_match = 0;  // Depth2Pick::after_match
  bool found = false;        // the destination texture exists with an image and a view
  bool view_depth = false;   // its sampled view's aspect is exactly DEPTH
  bool view_2d = false, single_sample = false;
  bool layout_defined = false;
  uint32_t b_w = 0, b_h = 0;      // 822's logical size
  uint32_t src_w = 0, src_h = 0;  // d810's logical size (what the downsample maps)
  bool d_twin = false, b_twin = false;  // each has a stereo twin view
};
// The first failing check (k822Ok: read 822), in the order the recorder can see them.
inline uint32_t Depth822Decide(const Depth822Check& c) {
  if (!c.gen) return c.after_match ? k822AfterScope : k822NoMatch;
  if (!c.found) return k822Gone;
  if (!c.view_depth || !c.view_2d || !c.single_sample) return k822View;
  if (!c.layout_defined) return k822Layout;
  if (c.b_w != c.src_w || c.b_h != c.src_h || !c.b_w || !c.b_h) return k822Size;
  if (c.b_twin != c.d_twin) return k822Twin;
  return k822Ok;
}
// The TagGuestDepth flags with the F2' result (prop on): the 822 bit or the fallback's why code.
inline uint32_t Depth822Pack(uint32_t flags, uint32_t why) {
  return why == k822Ok ? (flags | kDepth822Flag)
                       : ((flags & ~kDepth822Flag) | ((why & kDepth822WhyMask) << kDepth822WhyShift));
}
inline uint32_t Depth822WhyOf(uint32_t flags) { return (flags >> kDepth822WhyShift) & kDepth822WhyMask; }
inline const char* Depth822WhyName(uint32_t why) {
  static const char* const kNames[k822Whys] = {"ok", "nomatch", "gone", "view", "layout", "after_scope", "twin", "size"};
  return why < k822Whys ? kNames[why] : "?";
}

}  // namespace quest_census
