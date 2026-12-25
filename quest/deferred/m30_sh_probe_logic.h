// The pure state of the atlas scissor probe (which content the sun-shadow atlas holds, when a redraw must be forced
// and how) and of the recorder time windows. Std only, header-only, no namespace of its own: included at global scope
// by the host test (quest/deferred/tests/sh_sort_count_tests.cpp) and inside rex::graphics::gta4_native by
// m30_sh_probe.inc.
//
// THE ATLAS (M30ShAtlas). `atlas_probed` = the last atlas WINDOW the recorder saw being drawn in a full redraw was
// drawn with the 1x1 scissor. It changes only when a window really opens (WindowOpen), never on the frame's verdict
// alone: a part without a window (a T-hold pre-record flush part, a redraw_no_window / late_no_window part, a menu
// frame, the other parts of a multi-part frame) leaves it as it is.
//   full frame (redraw, no stagger part): its window is drawn probed iff the probe is wanted -> atlas_probed = want;
//   diagnostic frame that redraws: an unprobed full redraw -> atlas_probed = false;
//   S2-A stagger part / held frame: unchanged (conservative: a mixed atlas stays "probed" until a full redraw);
//   pass off (night): the clears run, no draw -> atlas_probed = false, nothing to replace while off.
// PENDING = the pass is on and atlas_probed != want (the probe cvar, refused while O-SH samples). While pending the
// policy hook forces a redraw (Force): the recorder's own hold is cancelled; a T-hold record's hold raises the T-hold
// force serial once per episode (joined when a T-hold force is already pending: its redraw serves this one too); the
// shskip arm alone cannot be forced (the title held and nothing was captured: counted once per episode, its own
// redraws resolve it); an S2-A build in progress is never cancelled (counted). After kPendingMax pending frames the
// forcing stops (a timeout, logged); the max age still bounds a stale atlas.
#pragma once

#include <cstdint>

struct M30ShFrameIn {
  bool probe = false;   // gta4_quest_sh_scissor_probe != 0
  bool oracle = false;  // gta4_quest_sh_oracle != 0 (O-SH's twin replay would compare a probed A: refused)
  bool skip = false;    // skip_shadows
  bool off = false;     // shadows_off (night / pass off)
  bool diag = false;    // diagnostic frame
  uint32_t held_af = 0; // != 0: an S2-A stagger part
};

enum class M30ShForceAct : uint8_t {
  kNone = 0,      // nothing to do (not pending, the frame redraws anyway, no T-hold meta, already raised)
  kCancelHold,    // quest_skip_shadows = false (the recorder's own hold: the window was captured)
  kRaise,         // RecMachine::RaiseIncident + Publish (a T-hold record holds: the title redraws next decision)
  kJoined,        // a T-hold force is already pending: no raise, its redraw serves this one
  kRefuseBuild,   // an S2-A build owns the verdict: never cancelled mid-build
  kUnforceable,   // the shskip arm alone holds: nothing can force (its own redraw resolves it)
};

struct M30ShAtlas {
  static constexpr uint64_t kPendingMax = 600;
  // across frames
  bool atlas_probed = false;
  bool prev_probe_cvar = false;
  uint64_t pending_frames = 0;
  bool acted = false;  // this pending episode already raised / joined / was counted unforceable
  // this frame
  bool want = false, frame_full = false, frame_probe = false, frame_diag_redraw = false, frame_window = false;
  bool pending = false, force = false, toggled = false;
  // log window
  uint64_t full_frames = 0, full_nowin = 0, probed = 0, diag_redraws = 0, refused_oracle = 0, forced = 0, raises = 0,
           joined = 0, refused_build = 0, unforceable = 0, timeouts = 0;

  void ClearCounters() {
    full_frames = full_nowin = probed = diag_redraws = refused_oracle = forced = raises = joined = refused_build =
        unforceable = timeouts = 0;
  }
  bool Tracking() const { return prev_probe_cvar || atlas_probed; }

  // Every recorded part, after the shadow policy (M30ShFrame).
  void Frame(const M30ShFrameIn& in) {
    if (frame_full && !frame_window) ++full_nowin;  // the previous part: a full verdict without a window
    const bool redraw = !in.skip && !in.off && !in.diag;
    frame_full = redraw && in.held_af == 0;
    frame_diag_redraw = in.diag && !in.skip && !in.off;
    want = in.probe && !in.oracle;
    if (in.probe && in.oracle && frame_full) ++refused_oracle;
    toggled = in.probe != prev_probe_cvar;
    prev_probe_cvar = in.probe;
    frame_probe = want && frame_full;
    frame_window = false;
    if (frame_full) ++full_frames;
    if (in.off) atlas_probed = false;  // night / pass off: the atlas holds its clear
    pending = !in.off && atlas_probed != want;
    if (pending) {
      if (++pending_frames == kPendingMax) ++timeouts;
    } else {
      pending_frames = 0;
      acted = false;
    }
    force = pending && pending_frames < kPendingMax;
  }

  // The first draw of an atlas window (every window of the part). Returns true for the part's first window.
  bool WindowOpen() {
    const bool first = !frame_window;
    frame_window = true;
    if (frame_full) {
      atlas_probed = frame_probe;
      if (first && frame_probe) ++probed;
    } else if (frame_diag_redraw) {
      atlas_probed = false;
      if (first) ++diag_redraws;
    }
    if (pending && atlas_probed == want) {  // replaced: the next part needs no force
      pending = force = false;
      pending_frames = 0;
      acted = false;
    }
    return first;
  }

  // The shadow policy, before skip_shadows is formed (only while `force`): `hold` = quest_skip_shadows,
  // `thold_record` = a T-hold record decides this part, `shskip` = the shskip arm decides it, `stagger_build` = an
  // S2-A build is in progress, `have_meta` / `meta_force_pending` = the T-hold machine.
  M30ShForceAct Force(bool hold, bool thold_record, bool shskip, bool stagger_build, bool have_meta,
                      bool meta_force_pending) {
    if (!force || !hold) return M30ShForceAct::kNone;
    if (stagger_build) {
      ++refused_build;
      return M30ShForceAct::kRefuseBuild;
    }
    if (!thold_record && !shskip) {
      ++forced;
      return M30ShForceAct::kCancelHold;
    }
    if (acted) return M30ShForceAct::kNone;
    if (!thold_record) {
      acted = true;
      ++unforceable;
      return M30ShForceAct::kUnforceable;
    }
    if (!have_meta) return M30ShForceAct::kNone;
    acted = true;
    if (meta_force_pending) {
      ++joined;
      return M30ShForceAct::kJoined;
    }
    ++raises;
    return M30ShForceAct::kRaise;
  }
};

// THE RECORDER TIME (gta4_quest_sh_rec_time): the interval between two latches of the recorder (M30ShFrame) is the
// previous part's iteration. The thread CPU clock (CLOCK_THREAD_CPUTIME_ID) is per thread: an interval whose two
// latches ran on different threads (recorder_sync / pipelined toggled) or whose clocks went backwards is dropped,
// never added as an unsigned wrap. `period` (wall) includes the recorder's idle wait: the frame period, not a
// cost.
struct M30ShTime {
  static constexpr int kClasses = 3;  // redraw, hold, other
  bool prev_valid = false;
  uint8_t prev_class = 0;
  uint64_t prev_wall = 0, prev_cpu = 0, prev_tid = 0;
  uint64_t n[kClasses] = {}, period[kClasses] = {}, cpu[kClasses] = {};
  uint64_t dropped = 0;

  void Latch(uint64_t wall, uint64_t cpu_now, uint64_t tid, uint8_t cls) {
    if (prev_valid) {
      if (tid != prev_tid || cpu_now < prev_cpu || wall < prev_wall) {
        ++dropped;
      } else {
        ++n[prev_class];
        period[prev_class] += wall - prev_wall;
        cpu[prev_class] += cpu_now - prev_cpu;
      }
    }
    prev_valid = true;
    prev_wall = wall;
    prev_cpu = cpu_now;
    prev_tid = tid;
    prev_class = cls < kClasses ? cls : uint8_t(kClasses - 1);
  }
  void Stop() { prev_valid = false; }
  void ClearCounters() {
    for (int i = 0; i < kClasses; ++i) n[i] = period[i] = cpu[i] = 0;
    dropped = 0;
  }
};
