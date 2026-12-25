// The pure logic of the camera FIFO that binds a presented frame to the camera it was rendered with. std only (host
// test: quest/xr/tests/xr_camfifo_tests.cpp); the hooks are quest/xr/xr_camfifo.inc.
//
// Why FIFO: FrameCamera / FrameProjection run on the title's main thread (it builds the draw list), FramePresented on
// the guest render thread (it executes the draw list and presents). RAGE queues a COPY of the viewport into the draw
// list, so frame N is drawn with camera N while the main thread already computes N+1: camera N+1 regularly arrives
// before Present N ("lead", ~89 % of the presents). "Last call wins" (HEAD: s.frame_pose, P2's `pending`) then binds
// frame N to camera N+1; "the k-th camera to the k-th Present" (this FIFO) binds it to camera N. A camera can never
// come AFTER its own Present (its draw list is built before it runs), so an empty FIFO at a Present = a frame without a
// camera (pause, menus, loading). Census: never empty in game, depth left after the pop 0 / 1 only (backlog_max 1,
// overflow 0): a queue of 2 suffices, kCap 4 is the margin.
//
// The ord rule (max_lead, default 1): each entry keeps `ord` = the presents counted before its camera call; at Present
// M the head is dropped as stale while ord + 1 + max_lead < M (a camera more than max_lead frames older than this
// Present cannot be this frame's: an extra camera without a Present, a missed Present). Without it one extra camera
// shifts every later frame by one for good (test "extra camera", negative control); max_lead 2 does not catch it either.
// Re-entries of the same primary phase (the same guest counter and a bitwise-equal view inverse, temporal_host's
// SameTemporalScene; quest_census::ReentryDetector) are not cameras of their own.
//
// The known limit (not decidable by call order alone; no regression against HEAD): after frames without a camera
// (pause exit) or after a lost camera call, a lead re-established at once binds one frame early - exactly as
// last-wins does today - until the next 0-view Present (seconds; the simulator: a few frames per event). `ambig`
// counts the pops that follow an empty one with ord == M - 1 (the two cases look the same there). The exact key is the
// camera of the executed draws on the render thread (F1 (b): kCurrentViewportGlobal in the draw path).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

#include "xr_census_logic.h"  // quest_census::ReentryDetector, NextSeq

namespace quest_camfifo {

// debug.gta4.xr_cam_fifo: 0 off (HEAD), 1 the FIFO entry is P2's record (vi, P and the entry's pose), 2 also the base
// timewarp pose of the frame (FramePresented's presented.pose).
constexpr int kModeOff = 0, kModeP2 = 1, kModeBase = 2;
constexpr int kMaxLeadMin = 1, kMaxLeadMax = 3;

template <class Pose>
struct Entry {
  uint32_t seq = 0;         // this queue's camera sequence (quest_census::NextSeq numbering; 0 = none)
  uint32_t census_seq = 0;  // the D1 / D3 census' seq of the same call (0: census off) - the oracle's check
  uint64_t ord = 0;         // presents counted before this camera call
  int64_t t_ns = 0;
  uint32_t sf = 0;          // the guest submitted-frame counter at the call (sf_valid: passed by the hook)
  bool sf_valid = false;
  bool has_view = false, has_proj = false;
  bool paired = false;      // the commit pairing found a pose for this camera (pose.valid)
  float vi[16] = {};
  float P[16] = {};
  Pose pose{};              // the head pose of this camera: EntryPose (paired: s.frame_pose; else the commit at the call)
};

template <class Pose>
struct Pop {
  bool have = false;      // a camera was bound to this Present
  bool ambig = false;     // the first pop after an empty one, with ord == M - 1 (pause exit: maybe one frame early)
  uint32_t stale = 0;     // heads dropped at this Present by the ord rule
  uint32_t depth = 0;     // entries left after the pop
  uint64_t present = 0;   // this Present's number (1-based, since Reset)
  Entry<Pose> e;
};

// Window counters (the 5 s line; ResetWindow).
struct Counters {
  uint32_t presents = 0, pushed = 0, popped = 0, empty = 0, stale = 0, overflow = 0, reentry = 0, same_frame = 0,
           nosf = 0, unpaired = 0, ambig = 0;
  uint32_t proj = 0, late_proj = 0, orphan_proj = 0, noproj = 0;  // FrameProjection: queued / after the pop / no camera
  uint32_t depth[3] = {};  // entries left after each Present's pop: 0 / 1 / 2+
  uint32_t depth_max = 0;
};

enum class ProjAt { kQueued, kLate, kOrphan };

// the seq FrameCamera left for FrameProjection (a thread_local) is the SAME hook call's only while the two calls are
// close: the hook calls FrameCamera only when the view inverse loaded and FrameProjection only when P loaded, so a
// call A with a view but no P followed by a call B with a P but no view would hand B's P to A's camera. Within one
// hook call the two are microseconds apart (a late Present between them included: kLate); hook calls of two frames
// are >= ~13 ms apart. A seq older than kProjMaxNs is not this call's: 0 (an orphan P, counted apart).
constexpr int64_t kProjMaxNs = 8'000'000;
inline uint32_t ProjSeqOf(uint32_t seq, int64_t camera_ns, int64_t now_ns, bool* stale = nullptr) {
  const bool old = seq && (now_ns < camera_ns || now_ns - camera_ns > kProjMaxNs);
  if (stale) *stale = old;
  return old ? 0u : seq;
}

// the pose an entry keeps. A paired camera: the commit pose FrameCamera found (s.frame_pose). An unpaired one (no
// commit matched: shake beyond the 8 deg, a scripted camera): the rule taken AT THE CAMERA CALL (the latest commit
// then = the head pose of the title's frame that computed this camera), not at Present (HEAD's at Present takes the
// commit of a frame later under the lead: the record's vi of frame N with a pose of N+1). No commit at all: invalid
// (the Present-time fallback then applies).
template <class Pose>
Pose EntryPose(const Pose& frame_pose, const Pose* latest_commit) {
  if (frame_pose.valid) return frame_pose;
  return latest_commit ? *latest_commit : Pose{};
}

// FramePresented's base pose (the pure decision; quest_xr.cpp keeps HEAD's own code for mode 0):
//   kFifo     mode 2, the FIFO entry of this Present, paired;
//   kFifoM16  mode 2, the entry unpaired: its camera-time pose (EntryPose);
//   kLast     mode 1 (or 0): the last-wins pose s.frame_pose (HEAD);
//   kM16      no pose above, a commit exists: the latest commit at Present (HEAD's; its validity unchecked, as
//             HEAD - the bound counter tells m16 from none by out->valid);
//   kNone     nothing: out = the invalid candidate (HEAD).
enum class BaseSrc : uint8_t { kFifo, kFifoM16, kLast, kM16, kNone };
template <class Pose>
BaseSrc ChooseBasePose(int mode, const Pop<Pose>* pop, const Pose& last_wins, const Pose* latest_commit, Pose* out) {
  if (mode >= kModeBase) {
    if (pop && pop->have && pop->e.pose.valid) {
      *out = pop->e.pose;
      return pop->e.paired ? BaseSrc::kFifo : BaseSrc::kFifoM16;
    }
    *out = Pose{};
  } else {
    *out = last_wins;
    if (out->valid) return BaseSrc::kLast;
  }
  if (latest_commit) {
    *out = *latest_commit;
    return BaseSrc::kM16;
  }
  return BaseSrc::kNone;
}

struct CameraResult {
  uint32_t seq = 0;       // the entry's seq (a re-entry: the seq of the call it re-entered)
  bool reentry = false;   // not pushed
  bool overflow = false;  // the oldest entry was dropped to make room
};

template <class Pose>
struct CamFifo {
  static constexpr int kCap = 4;
  int max_lead = 1;
  Entry<Pose> q[kCap];
  int n = 0;
  uint64_t presents = 0;    // FramePresented calls since Reset
  uint32_t seq = 0;         // the newest camera's seq
  uint32_t last_pop_seq = 0;
  bool last_empty = false;  // the previous Present found the queue empty
  quest_census::ReentryDetector reent;
  Counters c;

  void Reset(int lead = 1) {
    *this = CamFifo{};
    max_lead = std::min(kMaxLeadMax, std::max(kMaxLeadMin, lead));
  }
  void ResetWindow() { c = Counters{}; }
  void DropHead() {
    for (int i = 1; i < n; ++i) q[i - 1] = q[i];
    --n;
  }

  // Title thread, FrameCamera (after the commit pairing): the camera of the frame the title is about to draw.
  CameraResult Camera(const float vi[16], const Pose& pose, bool paired, bool sf_valid, uint32_t sf, int64_t t_ns,
                      uint32_t census_seq = 0) {
    CameraResult r;
    const quest_census::CamCall call = reent.Check(sf_valid, sf, vi);
    if (call == quest_census::CamCall::kReentry) {
      ++c.reentry;
      r.seq = seq;
      r.reentry = true;
      return r;
    }
    if (call == quest_census::CamCall::kSameFrame) ++c.same_frame;
    if (!sf_valid) ++c.nosf;
    if (n == kCap) {
      DropHead();
      ++c.overflow;
      r.overflow = true;
    }
    seq = quest_census::NextSeq(seq);
    Entry<Pose>& e = q[n++];
    e = Entry<Pose>{};
    e.seq = seq;
    e.census_seq = census_seq;
    e.ord = presents;
    e.t_ns = t_ns;
    e.sf = sf;
    e.sf_valid = sf_valid;
    e.has_view = true;
    e.paired = paired;
    std::memcpy(e.vi, vi, sizeof(e.vi));
    e.pose = pose;
    ++c.pushed;
    r.seq = seq;
    return r;
  }

  // Title thread, FrameProjection of the camera `s` (the seq FrameCamera returned on this thread, 0 = none): P joins
  // its own entry. kLate: that entry was already popped (the render thread presented between FrameCamera and
  // FrameProjection: the caller completes the presented record); kOrphan: no camera of its own (the view's load
  // failed, or the camera fell out) - never an entry of its own (the old AppswCamQueue::Proj made one and shifted).
  ProjAt Proj(uint32_t s, const float P[16]) {
    if (s) {
      for (int i = n; i-- > 0;) {
        if (q[i].seq != s) continue;
        std::memcpy(q[i].P, P, sizeof(q[i].P));
        q[i].has_proj = true;
        ++c.proj;
        return ProjAt::kQueued;
      }
      if (s == last_pop_seq) {
        ++c.late_proj;
        return ProjAt::kLate;
      }
    }
    ++c.orphan_proj;
    return ProjAt::kOrphan;
  }

  // Render thread, FramePresented: the camera of this frame (the oldest one not stale), or none.
  Pop<Pose> Present() {
    Pop<Pose> out;
    out.present = ++presents;
    ++c.presents;
    while (n && q[0].ord + 1 + uint64_t(max_lead) < presents) {
      DropHead();
      ++c.stale;
      ++out.stale;
    }
    if (!n) {
      ++c.empty;
      last_empty = true;
    } else {
      out.have = true;
      out.e = q[0];
      DropHead();
      ++c.popped;
      if (!out.e.paired) ++c.unpaired;
      if (!out.e.has_proj) ++c.noproj;
      if (last_empty && out.e.ord + 1 == presents) {
        out.ambig = true;
        ++c.ambig;
      }
      last_empty = false;
      last_pop_seq = out.e.seq;
    }
    out.depth = uint32_t(n);
    ++c.depth[n == 0 ? 0 : n == 1 ? 1 : 2];
    c.depth_max = std::max(c.depth_max, uint32_t(n));
    return out;
  }
};

}  // namespace quest_camfifo
