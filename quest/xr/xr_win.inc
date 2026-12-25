// XRW (pure logic xr_win_logic.h, host test quest/xr/tests/xr_win_tests.cpp): XR-1 (guest -> ring slot) and XR-2 (ring
// slot -> swapchain) copy only the eye imageRect + guard instead of the whole image. Included by quest_xr.cpp inside
// namespace quest_xr { namespace { after S() / GuestWatch; the XR thread's part is xr_win_presenter.inc (inside class
// Presenter).
//
// Props (all unset = today: nothing here runs, every copy and key is byte for byte the old one):
//   debug.gta4.xr_win_copy  (launch, InitializeXr) bit 1 = XR-1 windowed, bit 2 = XR-2 windowed. Forced 0 with
//                           debug.gta4.xr_g3 != 0 (G3 writes the swapchain itself).
//   debug.gta4.xr_win_guard (launch) px around the window (default 4, 0..64).
//   debug.gta4.xr_win_neg   (re-read once a second while xr_win_copy != 0) negative controls: the COPY rect becomes the
//                           CHECK rect changed by the control (1 = 8 px less on the left, 2 = moved 1 px), the checks
//                           keep the real check rect -> a strip / column must DIFF, and the show check must miss.
// Windows: the publish window = quest_xr::EyeWindow when the presenter copies the frame into a slot (both eyes,
// stored in the slot); the show window = EyeWindow when the XR thread copies the slot (the layer's imageRect of that
// XR frame is computed from the same EyeWindow right after). XR-1 copies sticky(publish U last shown) per image (mono:
// the union of both eyes, the layer shows the left image in both layers); XR-2 copies sticky(publish U show) per layer.
// The verdict rect of guest_check / xr_check is the NEEDED area (need + guard), not the copied rect. Full path (counted
// per reason): xr_win_copy bit off; XR-1: a scaled guest blit (guest extent != ring extent: LINEAR), the R10-post
// oracle on (gta4_quest_nd_post_oracle != 0: o1 / o2 / o3 compare whole slots), a frame without a usable pose (it may
// be shown as the flat quad); XR-2: xr_capture copies, B2 / G3 targets (sc != 0), an XR frame that shows the quad
// (Frame's pose rule). guest_check keeps its full reference blit and full readback; with a windowed copy its verdict is
// taken inside the check rect (outside is reported, not judged). xr_check likewise (xr_win_presenter.inc). a6
// (M29ColorCopy) is not touched. With a windowed XR-1 the ring images keep their contents (oldLayout
// TRANSFER_SRC_OPTIMAL once a submitted copy wrote them).

struct XrwGlobal {
  std::atomic<uint32_t> mode{0};  // launch: debug.gta4.xr_win_copy & 3 (0 = off everywhere)
  std::atomic<int> guard{kXrwDefaultGuard};
  std::atomic<int> neg{0};
  std::atomic<int64_t> neg_next_read{0};
  std::atomic<uint64_t> last_show[2]{};  // XR thread: the last shown eye windows (XrwPack; 0 = none yet)
  // Presenter thread, ring_mutex held:
  XrwRect sticky1[2] = {};  // XR-1 sticky copy rects (left image, right image)
  XrwStats st1;             // XR-1 copies of the 5 s window
  uint32_t st1_path[kXrwPathCount] = {};  // full-path reasons of XR-1 (5 s window)
  bool check_win = false;   // the pending guest_check's copy was windowed
  XrwRect check_rect[2] = {};  // its verdict rects (need + guard; unchanged by neg)
  uint32_t checks = 0;      // guest_checks judged in rect (cumulative)
};
XrwGlobal& XW() {
  static XrwGlobal xrw;
  return xrw;
}

// InitializeXr (once per instance): the launch props. g3_mode = the G3 launch mode (non-zero forces XRW off).
void XrwReadLaunch(int g3_mode) {
  XrwGlobal& w = XW();
  char text[PROP_VALUE_MAX] = {};
  // Default 3 (XR-1 + XR-2 windowed) since (xrw_step: oracle PASS in-rect bit-exact, negative controls caught, show
  // check clean): an exact saving, not a reserve setting. debug.gta4.xr_win_copy 0 = off (the old full copies).
  uint32_t mode = 3;
  if (__system_property_get("debug.gta4.xr_win_copy", text) > 0) mode = XrwParseMode(text);
  text[0] = 0;
  const int guard = __system_property_get("debug.gta4.xr_win_guard", text) > 0 ? XrwParseGuard(text)
                                                                                 : kXrwDefaultGuard;
  if (mode && g3_mode != 0) {
    QLOG(ANDROID_LOG_WARN, "xrw: debug.gta4.xr_win_copy %u ignored (debug.gta4.xr_g3 %d writes the swapchain); off",
         mode, g3_mode);
    mode = 0;
  }
  w.guard.store(guard, std::memory_order_relaxed);
  w.mode.store(mode, std::memory_order_release);
  if (mode) {
    QLOG(ANDROID_LOG_WARN,
         "xrw: debug.gta4.xr_win_copy %u (XR-1 guest->ring %s, XR-2 ring->swapchain %s), guard %d px, slack %d px",
         mode, (mode & kXrwCopy1) ? "window" : "full", (mode & kXrwCopy2) ? "window" : "full", guard, kXrwSlack);
  }
}

// debug.gta4.xr_win_neg, re-read at most once a second (any thread; only called with XRW on).
int XrwNeg() {
  XrwGlobal& w = XW();
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  if (now >= w.neg_next_read.load(std::memory_order_relaxed)) {
    w.neg_next_read.store(now + 1000, std::memory_order_relaxed);
    char text[PROP_VALUE_MAX] = {};
    const int neg = __system_property_get("debug.gta4.xr_win_neg", text) > 0 ? XrwParseNeg(text) : kXrwNegOff;
    if (neg != w.neg.exchange(neg, std::memory_order_relaxed))
      QLOG(ANDROID_LOG_WARN, "xrw: debug.gta4.xr_win_neg %d (copy rects %s)", neg,
           neg == kXrwNegShrink8 ? "= check rect 8 px less on the left"
           : neg == kXrwNegShift1 ? "= check rect moved 1 px" : "as planned");
  }
  return w.neg.load(std::memory_order_relaxed);
}

// The eye windows as fractions (EyeWindow), read BEFORE ring_mutex (EyeWindow takes head_mutex).
struct XrwFractions {
  bool ok[2];  // (no default initializers: no store on the off path; XrwReadWindows fills all)
  float f[2][4];
};
XrwFractions XrwReadWindows() {
  XrwFractions out{};
  for (int eye = 0; eye < 2; ++eye) out.ok[eye] = EyeWindow(eye, out.f[eye]);
  return out;
}

// BeginGuestCopy, ring_mutex held, `slot` chosen, slot.has_right set: stores the publish windows in the slot (XR-2
// reads them) and plans XR-1. nullptr = the full copy (old path); else `out` = the two copy rects (neg applied) and
// which ring images keep their contents.
const XrwGuestWin* XrwGuestPlan(Slot& slot, const XrwFractions& fr, VkImage guest, uint32_t width, uint32_t height,
                                uint32_t oracle_n, XrwGuestWin* out) {
  State& s = S();
  XrwGlobal& w = XW();
  for (int eye = 0; eye < 2; ++eye) slot.xrw_pub[eye] = XrwFromWindow(fr.ok[eye], fr.f[eye], s.width, s.height);
  slot.xrw_pub_valid = true;
  slot.xrw_copied = false;
  const uint32_t mode = w.mode.load(std::memory_order_relaxed);
  if (!(mode & kXrwCopy1)) return nullptr;  // XR-1 full (only the windows are kept for XR-2)
  // The frame's pose as BeginGuestCopy tags the slot right after (same lookup, same lock order ring -> pair). A
  // frame without a usable pose may be shown as the flat quad (the whole image): XR-1 stays full for it.
  HeadPose pose{};
  {
    std::lock_guard<std::mutex> pair_lock(s.pair_mutex);
    const uint64_t key = uint64_t(reinterpret_cast<uintptr_t>(guest));
    for (const auto& tag : s.tags) {
      if (tag.image == key && tag.sequence) pose = tag.pose;
    }
  }
  XrwGuestIn in;
  in.mode = mode;
  in.scaled = width != s.width || height != s.height;  // a scaled (LINEAR) blit: a window changes the filter taps
  in.oracle = oracle_n != 0;  // R10-post oracle: o1 / o2 / o3 compare whole slots against a full reference
  in.pose_ok = XrwPoseOk(pose.valid, pose.render_tan_w, pose.render_tan_h);
  in.has_right = slot.has_right;
  in.guard = w.guard.load(std::memory_order_relaxed);
  in.neg = XrwNeg();
  for (int eye = 0; eye < 2; ++eye) {
    in.pub[eye] = slot.xrw_pub[eye];
    in.last_show[eye] = XrwUnpack(w.last_show[eye].load(std::memory_order_relaxed));
  }
  in.width = s.width;
  in.height = s.height;
  const XrwPlan plan = XrwPlanGuest(in, w.sticky1);
  if (plan.path != kXrwPathWindow) {
    ++w.st1.full;
    ++w.st1_path[plan.path];
    return nullptr;
  }
  w.sticky1[0] = plan.sticky[0];
  w.sticky1[1] = plan.sticky[1];
  w.st1.resnaps += plan.resnaps;
  for (int i = 0; i < 2; ++i) {
    out->rect[i] = plan.copy[i];
    out->keep[i] = slot.xrw_written[i];
    slot.xrw_copy[i] = plan.copy[i];
    slot.xrw_check[i] = plan.check[i];
  }
  slot.xrw_copied = true;
  XrwAccount(w.st1, plan.copy, slot.has_right ? 2u : 1u, s.width, s.height);
  return out;
}

// EndGuestCopy, ring_mutex held, the copy was submitted (only with XRW on): the slot's images are TRANSFER_SRC_OPTIMAL
// at rest from now on (the copy's final barrier), so a later windowed copy may keep their contents.
void XrwNoteSubmitted(Slot& slot) {
  slot.xrw_written[0] = true;
  if (slot.has_right) slot.xrw_written[1] = true;
}

// BeginGuestCopy, ring_mutex held, right after RecordGuestCheck: the check's verdict region (nothing with XRW off:
// the caller tests XW().mode first).
void XrwNoteGuestCheck(bool recorded, const Slot& slot) {
  XrwGlobal& w = XW();
  if (!recorded) return;
  w.check_win = slot.xrw_copied;
  w.check_rect[0] = slot.xrw_check[0];
  w.check_rect[1] = slot.xrw_check[1];
}

// Run's report (XR thread): the XR-1 part of the "XR win" line (ring_mutex taken here), window counters reset.
std::string XrwGuestReport() {
  State& s = S();
  XrwGlobal& w = XW();
  char line[480] = {};
  std::lock_guard<std::mutex> lock(s.ring_mutex);
  char stats[300] = {};
  XrwFormatStats(stats, sizeof(stats), "xr1", w.st1);
  std::snprintf(line, sizeof(line), "%s (scaled %u, oracle %u, nopose %u), guest checks in rect %u", stats,
                w.st1_path[kXrwPathScaled], w.st1_path[kXrwPathOracle], w.st1_path[kXrwPathNoPose], w.checks);
  const XrwRect keep[2] = {w.st1.last[0], w.st1.last[1]};
  w.st1 = XrwStats{};
  w.st1.last[0] = keep[0];
  w.st1.last[1] = keep[1];
  for (uint32_t& n : w.st1_path) n = 0;
  return line;
}
