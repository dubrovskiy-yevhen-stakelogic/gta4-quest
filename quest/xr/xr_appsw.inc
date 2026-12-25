// Camera motion vectors + depth, the part outside the XR thread's Presenter (that part: xr_appsw_presenter.inc; the
// recorder's part: xr_appsw_rec.inc in graphics_system.cpp; pure logic: xr_appsw_logic.h). Included by quest_xr.cpp
// inside namespace quest_xr { namespace { after xr_pace.inc. Everything is behind debug.gta4.xr_appsw 2 (launch): with
// the prop unset or 0 / 1 no hook of this file does more than one relaxed atomic load, no Vulkan / OpenXR call runs,
// no log line is written.
//
// Data flow (all keyed by the guest present id, IN ORDER with the frame; no "last value"):
//   title thread   FrameCamera (vi) -> AppswNoteView; FrameProjection (P, hk sub_8267D528) -> pending;
//                  FramePresented (id, pose) -> AppswNotePresented: the record goes into the history ring by id.
//                  F1 (debug.gta4.xr_cam_fifo >= 1, xr_camfifo.inc): vi / P / pose of the record are instead the
//                  camera FIFO's entry popped by this Present (the oldest unconsumed camera call), `pending` unused.
//   recorder       TagGuestImage (image, id) -> AppswNoteTag (image -> id); after the downsample TagGuestDepth
//                  (flags, ipd = the stereo layer's ipd of this frame, set by its BeginFrame after TagGuestImage).
//   presenter      BeginGuestCopy (slot, guest) -> AppswGuestCopyPlan: the small target of `guest` is copied with the
//                  colour into the slot's depth (R32F 2 layers, MV size) and the slot gets the record of its frame.
//   XR thread      the slot it reads -> its record N, N-1 / N-2 from the history (xr_appsw_presenter.inc).
// Lock: AppswS().m is a leaf (taken under pair_mutex, ring_mutex, the stereo layer's lock via ImageDestroyed; it never
// takes another lock). Vulkan objects are created / destroyed outside it, except the slot depths (presenter thread,
// ring_mutex held, as the ring images).

std::atomic<bool> g_appsw_p2{false};   // the title / presenter hooks (P2 set up and not tripped)
std::atomic<bool> g_appsw_rec{false};  // the recorder's downsample (AppswRecOn)
std::atomic<uint64_t> g_appsw_rec_trip_ns{0};  // the recorder's GPU trip (AppswRecGpu), read by the XR thread
std::atomic<bool> g_appsw_camq{false};  // debug.gta4.xr_appsw_camq 1 (launch): the camera FIFO (AppswCamQueue)
std::atomic<bool> g_appsw_822{false};   // debug.gta4.xr_appsw_depth822 1 (launch, AppswDepth2ReadLaunch)
// APPSW_WIN: debug.gta4.xr_appsw_win (launch; xr_appsw_win_logic.h modes) and the end of the whole writes a guard
// miss started (CLOCK_MONOTONIC ns; XR thread writes, recorder + XR thread read)
std::atomic<int> g_appsw_win_mode{0};
std::atomic<int64_t> g_appsw_win_whole_until_ns{0};

struct AppswLaunch {
  bool on = false;  // debug.gta4.xr_appsw 2 (after the resolve) and XR_FB_space_warp enabled
  AppswP2Config cfg;
};
AppswLaunch& AppswL() {
  static AppswLaunch launch;
  return launch;
}

void AppswResetShared();  // below (needs AppswShared)
void AppswDepth2ReadLaunch();  // P2 diagnostics D2 (xr_appsw_depth2.inc, included after this file)
void AppswDepth2Free();

// InitializeXr, after M29Extensions: the P2 props (launch: read once). Nothing is switched on here (the XR thread's
// AppswP2Setup sets g_appsw_p2 / g_appsw_rec once the pipeline exists).
void AppswReadLaunch() {
  AppswLaunch& l = AppswL();
  l = AppswLaunch{};
  if (M29L().appsw.mode != 2) return;
  AppswResetShared();  // nothing of an earlier session / device in this process
  static const char* const kProps[kAppswPropCount] = {
      "debug.gta4.xr_appsw_mvy",     "debug.gta4.xr_appsw_depth",   "debug.gta4.xr_appsw_cut_m",
      "debug.gta4.xr_appsw_cut_deg", "debug.gta4.xr_appsw_cut_fov", "debug.gta4.xr_appsw_delta",
      "debug.gta4.xr_appsw_hist",    "debug.gta4.xr_appsw_mvscale", "debug.gta4.xr_appsw_dumpxr",
      "debug.gta4.xr_appsw_cut_rel", "debug.gta4.xr_appsw_camq"};
  char v[kAppswPropCount][PROP_VALUE_MAX] = {};
  for (int i = 0; i < kAppswPropCount; ++i) __system_property_get(kProps[i], v[i]);
  l.cfg = AppswP2Parse(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10]);
  {  // Opt-in FRAME_SKIP on a new pair without its MV / depth set (unset: no line, today)
    char mw[PROP_VALUE_MAX] = {};
    __system_property_get("debug.gta4.xr_appsw_mvwait_skip", mw);
    bool refused = false;
    l.cfg.mvwait_skip = AppswParseMvwaitSkip(mw, &refused);
    if (refused) QLOG(ANDROID_LOG_ERROR, "appsw p2: debug.gta4.xr_appsw_mvwait_skip '%s' refused (0 / 1); 0 kept", mw);
    if (mw[0] && !refused)
      QLOG(ANDROID_LOG_WARN, "appsw p2: debug.gta4.xr_appsw_mvwait_skip %d (%s)", l.cfg.mvwait_skip,
           l.cfg.mvwait_skip ? "FRAME_SKIP on a new pair whose MV / depth set is not ready" : "today");
  }
  l.on = true;
  g_appsw_camq.store(l.cfg.camq == 1, std::memory_order_relaxed);
  {  // APPSW_WIN: unset = no line, today's whole writes
    char wv[PROP_VALUE_MAX] = {};
    __system_property_get("debug.gta4.xr_appsw_win", wv);
    bool refused = false;
    const int wm = AppswWinParse(wv, &refused);
    g_appsw_win_mode.store(wm, std::memory_order_relaxed);
    g_appsw_win_whole_until_ns.store(0, std::memory_order_relaxed);
    if (refused) QLOG(ANDROID_LOG_ERROR, "appsw win: debug.gta4.xr_appsw_win '%s' refused (0..4); off", wv);
    if (wm != kAppswWinOff)
      QLOG(ANDROID_LOG_WARN,
           "appsw win: mode %d (%s) guard %d slack %d whole %lld ms after a miss (debug.gta4.xr_appsw_win '%s')", wm,
           AppswWinName(wm), kAppswWinGuard, kAppswWinSlack, (long long)(kAppswWinWholeNs / 1000000), wv);
  }
  AppswDepth2ReadLaunch();  // P2 diagnostics D2: debug.gta4.xr_appsw_depth2 (unset: nothing logged)
  for (int i = 0; i < kAppswPropCount; ++i)
    if (l.cfg.refused & (1u << i))
      QLOG(ANDROID_LOG_ERROR, "appsw p2: debug.gta4.%s '%s' refused (default kept)", AppswP2PropName(i), v[i]);
  QLOG(ANDROID_LOG_WARN,
       "appsw p2 launch: mvy %d depth %d (%s) skip %d%s delta %d hist %d mvscale %d dumpxr %d cut_m %.3f cut_deg %.2f "
       "cut_fov %.3f cut_rel %.2f camq %d (%s)",
       l.cfg.mvy, l.cfg.depth, l.cfg.depth == 2 ? "reversed, nearZ = far" : "forward 1 - d", M29L().appsw.skip,
       M29L().appsw.skip_set ? "" : " (unset: no bit on repeats / wait / nocam / gap)", l.cfg.delta, l.cfg.hist,
       l.cfg.mvscale, l.cfg.dumpxr, l.cfg.cut.m, l.cfg.cut.deg, l.cfg.cut.fov, l.cfg.cut.rel, l.cfg.camq,
       l.cfg.camq ? "camera FIFO" : "one pending camera, last call wins");
}

struct AppswRecTargetEntry {  // a guest output's small target (recorder writes, XR-1 copies)
  uint64_t guest = 0;
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  uint32_t age = 0;  // retired: AppswRecTarget calls (recorder frames) since the retirement
  int64_t retired_ns = 0;  // retired: CLOCK_MONOTONIC of the retirement (the XR tail frees it after 2 s too)
};
struct AppswSlotDepth {  // a ring slot's depth (R32F 2 layers, MV size, TRANSFER_DST | SAMPLED)
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;  // 2D_ARRAY, both layers (the XR MV pass samples it)
};
struct AppswSlotRec {  // what the XR thread learns about the frame a slot holds
  bool valid = false;   // the slot's guest image had a tagged present id with a record
  bool copied = false;  // the slot's depth was copied from the frame's small target in the same XR-1 submit
  AppswRec rec;
};

struct AppswShared {
  std::mutex m;  // leaf
  AppswRec pending;  // title thread: FrameCamera / FrameProjection of the frame before its Present (camq 0)
  AppswCamQueue camq;  // camq 1: the cameras in call order (FramePresented takes the oldest)
  AppswViewCensus views;  // FrameCamera calls per present (both camq modes; the census line)
  int camera_tid = 0, present_tid = 0;  // the first caller of each (logged once by the tail)
  AppswHist hist;
  struct ImageId {
    uint64_t image = 0, id = 0, seq = 0;
  };
  std::array<ImageId, 16> by_image{};
  uint64_t tag_seq = 0;
  std::vector<AppswRecTargetEntry> targets, retired;
  std::atomic<uint32_t> target_count{0};  // targets.size() for ImageDestroyed's lock-free fast path
  AppswSlotRec slot[kSlots];
  AppswSlotRec slot_next[kSlots];  // AppswGuestCopyPlan's record, committed by AppswGuestCopyCommit (kWriting)
  AppswSlotDepth slot_depth[kSlots];
  uint32_t mv_w = 0, mv_h = 0;  // the runtime's motion-vector size (AppswP2Setup)
  // 5 s census (XR thread moves it out in the tail)
  uint32_t presents = 0, scenes = 0, multi_view = 0, tagged = 0, depth_both = 0, depth_mono = 0, depth_left = 0,
           depth_none = 0, depth_untagged = 0, copies_depth = 0, copies_nodepth = 0, targets_made = 0, target_fail = 0,
           copies_dropped = 0, targets_freed_xr = 0;
  uint32_t src_w = 0, src_h = 0, src_changes = 0;
  uint64_t src_id = 0;
  M29Window rec_gpu_us;
  uint32_t rec_gpu_n = 0;
  // F2' (debug.gta4.xr_appsw_depth822 1; 5 s, the "appsw depth822:" line): tagged frames with a left eye, the depth
  // read from 822 / d810 (by why code)
  uint32_t d822_frames = 0, d822_src = 0, d822_fb = 0, d822_why[quest_census::k822Whys] = {};
  AppswGpuGuard rec_guard;    // the recorder downsample's trip (AppswRecGpu)
  char rec_trip_why[128] = {};
  // APPSW_WIN (debug.gta4.xr_appsw_win >= 1 only; untouched otherwise): the colour swapchain extent (AppswP2Setup), the
  // recorder's sticky windows, the window of each slot depth's last copy (B; empty = whole) and the recorder side of
  // the 5 s "appsw win" line
  uint32_t sw_w = 0, sw_h = 0;
  XrwRect win_rec_sticky[2] = {};
  XrwRect slot_depth_win[kSlots][2] = {};
  AppswWinArea win_rec_area;
  uint32_t win_rec_untagged = 0;
};
AppswShared& AppswS() {
  static AppswShared shared;
  return shared;
}
int g_appsw_capture_left = -1;  // XR thread only (AppswCaptureContinue below)
// The per-session state: VkImage handle values repeat across sessions / devices, so the image -> id map, the
// history, the pending frame and the slot records start empty (the small targets / slot depths are Vulkan objects:
// AppswShutdown / AppswDestroySlotDepth free them with their device).
void AppswResetShared() {
  AppswShared& a = AppswS();
  {
    std::lock_guard<std::mutex> lock(a.m);
    a.pending = AppswRec{};
    a.camq = AppswCamQueue{};
    a.views = AppswViewCensus{};
    a.camera_tid = a.present_tid = 0;
    a.hist = AppswHist{};
    a.by_image = {};
    a.tag_seq = 0;
    for (int i = 0; i < kSlots; ++i) a.slot[i] = a.slot_next[i] = AppswSlotRec{};
    a.src_id = 0;
    a.rec_guard = AppswGpuGuard{};
    a.rec_trip_why[0] = 0;
  }
  g_appsw_capture_left = -1;
}

PFN_vkCreateImageView AppswCreateImageView() {
  static PFN_vkCreateImageView fn = nullptr;
  if (!fn) fn = reinterpret_cast<PFN_vkCreateImageView>(S().vk.gdpa(S().device, "vkCreateImageView"));
  return fn;
}
PFN_vkDestroyImageView AppswDestroyImageView() {
  static PFN_vkDestroyImageView fn = nullptr;
  if (!fn) fn = reinterpret_cast<PFN_vkDestroyImageView>(S().vk.gdpa(S().device, "vkDestroyImageView"));
  return fn;
}

// A 2-layer R32_SFLOAT image with its 2D_ARRAY view (device functions of the shared device, past the stereo hooks).
bool AppswCreateImage(uint32_t w, uint32_t h, VkImageUsageFlags usage, VkImage* image, VkDeviceMemory* memory,
                      VkImageView* view) {
  State& s = S();
  Device& d = s.vk;
  *image = VK_NULL_HANDLE;
  *memory = VK_NULL_HANDLE;
  *view = VK_NULL_HANDLE;
  if (!w || !h || !s.device || !AppswCreateImageView()) return false;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = VK_FORMAT_R32_SFLOAT;
  info.extent = {w, h, 1};
  info.mipLevels = 1;
  info.arrayLayers = 2;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = usage;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (d.CreateImage(s.device, &info, nullptr, image) != VK_SUCCESS) {
    *image = VK_NULL_HANDLE;
    return false;
  }
  VkMemoryRequirements req;
  d.GetImageMemoryRequirements(s.device, *image, &req);
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = FindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view_info.image = *image;
  view_info.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
  view_info.format = VK_FORMAT_R32_SFLOAT;
  view_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2};
  if (alloc.memoryTypeIndex == UINT32_MAX || d.AllocateMemory(s.device, &alloc, nullptr, memory) != VK_SUCCESS ||
      d.BindImageMemory(s.device, *image, *memory, 0) != VK_SUCCESS ||
      AppswCreateImageView()(s.device, &view_info, nullptr, view) != VK_SUCCESS) {
    if (*memory) d.FreeMemory(s.device, *memory, nullptr);
    d.DestroyImage(s.device, *image, nullptr);
    *image = VK_NULL_HANDLE;
    *memory = VK_NULL_HANDLE;
    *view = VK_NULL_HANDLE;
    return false;
  }
  return true;
}
void AppswDestroyImage(VkImage image, VkDeviceMemory memory, VkImageView view) {
  State& s = S();
  if (!s.device) return;
  if (view && AppswDestroyImageView()) AppswDestroyImageView()(s.device, view, nullptr);
  if (image) s.vk.DestroyImage(s.device, image, nullptr);
  if (memory) s.vk.FreeMemory(s.device, memory, nullptr);
}

AppswPose AppswPoseOf(const HeadPose& p) {
  AppswPose out;
  out.valid = p.valid;
  out.ride_id = p.ride_id;
  out.ride_game_ms = p.ride_game_ms;
  out.space_epoch = p.space_epoch;
  out.recenter_requests = p.recenter_requests;
  out.session_changes = p.session_changes;
  for (int i = 0; i < 3; ++i) out.ride_origin[i] = p.ride_origin[i];
  out.position_valid = p.position_valid;
  for (int i = 0; i < 4; ++i) out.q[i] = double(p.orientation[i]);
  for (int i = 0; i < 3; ++i) out.p[i] = double(p.position[i]);
  out.eye_shift = double(p.eye_shift);  // E0 follow-up: the camera's tagged left-eye shift (0 = the earlier version)
  return out;
}

// ---- title thread (pair_mutex held by the callers) ----
bool CamFifoOn();  // F1 (xr_camfifo.inc, included after this file): debug.gta4.xr_cam_fifo >= 1 (one relaxed load)
void AppswNoteView(const float view_inverse[16]) {
  AppswShared& a = AppswS();
  std::lock_guard<std::mutex> lock(a.m);
  if (!a.camera_tid) a.camera_tid = int(gettid());
  if (CamFifoOn()) [[unlikely]] {
    // The record comes from the camera FIFO (xr_camfifo.inc); camq / pending would only fill (camq's overflow grew
    // without a consumer). Only the views census below.
  } else if (g_appsw_camq.load(std::memory_order_relaxed)) {
    a.camq.View(view_inverse);
  } else {
    std::memcpy(a.pending.vi, view_inverse, sizeof(a.pending.vi));
    a.pending.has_view = true;
  }
  ++a.pending.views;  // (both modes: the census)
}
// fifo (F1, debug.gta4.xr_cam_fifo >= 1; else nullptr): this Present's pop of the camera FIFO - the record is its
// entry (vi, P, the pose the title read for that camera; an unpaired entry: its camera-time commit, or `pose` when
// there was no commit at all), none when it was empty.
void AppswNotePresented(uint64_t id, const HeadPose& pose, const quest_camfifo::Pop<HeadPose>* fifo) {
  const int64_t now = M29MonoNs();
  AppswShared& a = AppswS();
  std::lock_guard<std::mutex> lock(a.m);
  ++a.presents;
  if (!a.present_tid) a.present_tid = int(gettid());
  a.views.Present(a.pending.views);
  AppswCam cam;
  AppswPose rec_pose = AppswPoseOf(pose);
  if (fifo) [[unlikely]] {  // F1: one camera call's vi / P / pose (the FIFO's empty = no camera: nocam)
    if (fifo->have) {
      cam.has_view = fifo->e.has_view;
      cam.has_proj = fifo->e.has_proj;
      std::memcpy(cam.vi, fifo->e.vi, sizeof(cam.vi));
      std::memcpy(cam.P, fifo->e.P, sizeof(cam.P));
      if (fifo->e.pose.valid) rec_pose = AppswPoseOf(fifo->e.pose);
    }
  } else if (g_appsw_camq.load(std::memory_order_relaxed)) {
    cam = a.camq.Present();
  } else {
    cam.has_view = a.pending.has_view;
    cam.has_proj = a.pending.has_proj;
    std::memcpy(cam.vi, a.pending.vi, sizeof(cam.vi));
    std::memcpy(cam.P, a.pending.P, sizeof(cam.P));
  }
  if (id) {
    AppswRec& r = a.hist.Put(id);
    r.has_view = cam.has_view;
    r.has_proj = cam.has_proj;
    r.views = a.pending.views;
    std::memcpy(r.vi, cam.vi, sizeof(r.vi));
    std::memcpy(r.P, cam.P, sizeof(r.P));
    r.pose = rec_pose;
    r.t_ns = now;
    if (fifo) [[unlikely]] {
      r.cam_src = fifo->have ? kAppswCamFifo : kAppswCamFifoEmpty;
      r.cam_pose = !(fifo->have && fifo->e.pose.valid) ? kAppswCamPosePresented
                   : fifo->e.paired                     ? kAppswCamPoseFifo
                                                        : kAppswCamPoseFifoM16;
      r.cam_seq = fifo->have ? fifo->e.seq : 0;
      r.cam_census_seq = fifo->have ? fifo->e.census_seq : 0;
      r.cam_ord = fifo->have ? fifo->e.ord : 0;
    }
    if (r.Scene()) ++a.scenes;
    if (r.views > 1) ++a.multi_view;
  }
  a.pending = AppswRec{};
}
// F1 (xr_camfifo.inc CamFifoNoteProjection, pair_mutex held): the FrameProjection of a camera the FIFO already gave to
// Present `id` (the render thread presented between this hook call's FrameCamera and FrameProjection - in order,
// without a lead): its P completes that record. *patched false: the record is gone or is another camera's.
void AppswLateProjection(uint64_t id, uint32_t cam_seq, const float P[16], bool* patched) {
  AppswShared& a = AppswS();
  std::lock_guard<std::mutex> lock(a.m);
  AppswRec* r = a.hist.Find(id);
  *patched = r && r->cam_src == kAppswCamFifo && r->cam_seq == cam_seq;
  if (!*patched) return;
  const bool scene = r->Scene();
  std::memcpy(r->P, P, sizeof(r->P));
  r->has_proj = true;
  if (!scene && r->Scene()) ++a.scenes;
}
// ---- recorder thread (pair_mutex held: TagGuestImage) ----
void AppswNoteTag(uint64_t image, uint64_t present_id) {
  AppswShared& a = AppswS();
  std::lock_guard<std::mutex> lock(a.m);
  AppswShared::ImageId* slot = &a.by_image[0];
  for (auto& e : a.by_image) {
    if (e.image == image) {
      slot = &e;
      break;
    }
    if (e.seq < slot->seq) slot = &e;
  }
  slot->image = image;
  slot->id = present_id;
  slot->seq = ++a.tag_seq;
}
uint64_t AppswIdOfLocked(AppswShared& a, uint64_t image) {
  for (const auto& e : a.by_image)
    if (e.image == image && e.seq) return e.id;
  return 0;
}

// ---- presenter thread (BeginGuestCopy, ring_mutex held) ----
struct AppswCopyPlan {
  VkImage src = VK_NULL_HANDLE, dst = VK_NULL_HANDLE;  // small target -> slot depth (both or neither)
  uint32_t width = 0, height = 0;
  bool pending = false;  // a slot record waits in slot_next for AppswGuestCopyCommit (P2 live)
};
// The XR-1 copy of `guest` into ring slot `slot`: which depth goes with it, and the slot's record.
AppswCopyPlan AppswGuestCopyPlan(int slot, VkImage guest) {
  AppswCopyPlan plan;
  if (!g_appsw_p2.load(std::memory_order_relaxed) || slot < 0 || slot >= kSlots) return plan;
  AppswShared& a = AppswS();
  uint32_t w = 0, h = 0;
  VkImage src = VK_NULL_HANDLE;
  bool depth_wanted = false;
  {
    std::lock_guard<std::mutex> lock(a.m);
    w = a.mv_w;
    h = a.mv_h;
    for (const AppswRecTargetEntry& t : a.targets)
      if (t.guest == uint64_t(reinterpret_cast<uintptr_t>(guest))) src = t.image;
    const AppswRec* r = a.hist.Find(AppswIdOfLocked(a, uint64_t(reinterpret_cast<uintptr_t>(guest))));
    depth_wanted = r && (r->depth & kAppswDepthLeft);
  }
  AppswSlotDepth& sd = a.slot_depth[slot];  // presenter thread only (ring_mutex), DestroyRing
  if (src && depth_wanted && !sd.image) {
    AppswSlotDepth made;
    if (AppswCreateImage(w, h, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, &made.image,
                         &made.memory, &made.view)) {
      std::lock_guard<std::mutex> lock(a.m);  // the XR thread reads .view under the lock
      sd = made;
    } else {
      QLOG(ANDROID_LOG_ERROR, "appsw p2: slot %d depth %ux%u R32F creation failed", slot, w, h);
    }
  }
  std::lock_guard<std::mutex> lock(a.m);
  // the slot's record is only PENDING here; AppswGuestCopyCommit makes it the slot's once the copy is recorded (the
  // slot goes kWriting), so a failed record leaves the slot's old record with its old colour.
  AppswSlotRec& sr = a.slot_next[slot];
  sr = AppswSlotRec{};
  const AppswRec* r = a.hist.Find(AppswIdOfLocked(a, uint64_t(reinterpret_cast<uintptr_t>(guest))));
  if (r) {
    sr.valid = true;
    sr.rec = *r;
  }
  if (src && depth_wanted && sd.image) {
    plan.src = src;
    plan.dst = sd.image;
    plan.width = w;
    plan.height = h;
    sr.copied = true;
  }
  plan.pending = true;
  return plan;
}
// BeginGuestCopy, right where the slot goes kWriting (its copy with `plan` is recorded): the slot's record.
void AppswGuestCopyCommit(int slot, const AppswCopyPlan& plan) {
  if (!plan.pending || slot < 0 || slot >= kSlots) return;
  AppswShared& a = AppswS();
  std::lock_guard<std::mutex> lock(a.m);
  a.slot[slot] = a.slot_next[slot];
  a.slot_next[slot] = AppswSlotRec{};
  // APPSW_WIN: the slot depth now holds this frame's target, valid inside the recorder's window (B; an untagged
  // record = the whole target). A slot without a copy keeps the window of its last copy.
  if (g_appsw_win_mode.load(std::memory_order_relaxed) != kAppswWinOff && a.slot[slot].copied) [[unlikely]] {
    const AppswRec& r = a.slot[slot].rec;
    AppswWinCommitB(r.win_set, r.win, a.slot_depth_win[slot]);  // (xr_appsw_win_logic.h: the host model's path)
  }
  ++(a.slot[slot].copied ? a.copies_depth : a.copies_nodepth);
}
// EndGuestCopy of a copy that was NOT submitted (the slot goes kFree): its record goes too.
void AppswGuestCopyDropped(int slot) {
  if (!g_appsw_p2.load(std::memory_order_relaxed) || slot < 0 || slot >= kSlots) return;
  AppswShared& a = AppswS();
  std::lock_guard<std::mutex> lock(a.m);
  a.slot[slot] = AppswSlotRec{};
  ++a.copies_dropped;
}
// RecordGuestCopy: the small target (TRANSFER_SRC_OPTIMAL, left there by the recorder's frame on the same queue) ->
// the slot's depth (UNDEFINED -> TRANSFER_DST -> SHADER_READ_ONLY for the XR thread's MV pass).
void AppswRecordDepthCopy(VkCommandBuffer command, VkImage src, VkImage dst, uint32_t w, uint32_t h) {
  Device& d = S().vk;
  VkImageMemoryBarrier before[2] = {
      ImageBarrier(src, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 2),
      ImageBarrier(dst, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2)};
  d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, before);
  VkImageCopy region{};
  region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 2};
  region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 2};
  region.extent = {w, h, 1};
  d.CmdCopyImage(command, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                 &region);
  VkImageMemoryBarrier after[2] = {
      ImageBarrier(src, VK_ACCESS_TRANSFER_READ_BIT, 0, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 2),
      ImageBarrier(dst, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 2)};
  d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0,
                       nullptr, 2, after);
}
// DestroyRing (after DeviceWaitIdle, or before any submit): the slot depths and records.
void AppswDestroySlotDepth() {
  AppswShared& a = AppswS();
  for (int i = 0; i < kSlots; ++i) {
    AppswSlotDepth sd;
    {
      std::lock_guard<std::mutex> lock(a.m);
      sd = a.slot_depth[i];
      a.slot_depth[i] = AppswSlotDepth{};
      a.slot[i] = AppswSlotRec{};
      a.slot_depth_win[i][0] = a.slot_depth_win[i][1] = XrwRect{};  // APPSW_WIN: (empty = whole)
    }
    AppswDestroyImage(sd.image, sd.memory, sd.view);
  }
}

// ---- ImageDestroyed (any thread, maybe under the stereo layer's lock): leaf work only ----
void AppswImageDestroyed(VkImage image) {
  AppswShared& a = AppswS();
  if (a.target_count.load(std::memory_order_acquire) == 0) return;
  const uint64_t key = uint64_t(reinterpret_cast<uintptr_t>(image));
  std::lock_guard<std::mutex> lock(a.m);
  for (size_t i = 0; i < a.targets.size(); ++i) {
    if (a.targets[i].guest != key) continue;
    a.retired.push_back(a.targets[i]);
    a.retired.back().age = 0;
    a.retired.back().retired_ns = M29MonoNs();
    a.targets.erase(a.targets.begin() + ptrdiff_t(i));
    a.target_count.store(uint32_t(a.targets.size()), std::memory_order_release);
    return;
  }
}

// Retired small targets: freed after 16 recorder frames (AppswRecTarget) or, with the recorder off (P2 tripped /
// refused), 2 s after their retirement from the XR tail. `all_active`: P2 is off for good (a trip): every target
// retires now (none is used again; an in-flight frame or XR-1 copy is long done after 2 s). The guest_prerec watch
// (K5-b) learns of each freed image (quest_xr.h ImageDestroyed; not under a.m).
void AppswRetiredSweep(bool all_active) {
  AppswShared& a = AppswS();
  std::vector<AppswRecTargetEntry> dead;
  const int64_t now = M29MonoNs();
  {
    std::lock_guard<std::mutex> lock(a.m);
    if (all_active && !a.targets.empty()) {
      for (AppswRecTargetEntry& t : a.targets) {
        t.age = 0;
        t.retired_ns = now;
        a.retired.push_back(t);
      }
      a.targets.clear();
      a.target_count.store(0, std::memory_order_release);
    }
    for (size_t i = 0; i < a.retired.size();) {
      AppswRecTargetEntry& t = a.retired[i];
      if (!t.retired_ns) t.retired_ns = now;
      if (t.age >= 16 || now - t.retired_ns > 2000000000) {
        dead.push_back(t);
        a.retired.erase(a.retired.begin() + ptrdiff_t(i));
      } else {
        ++i;
      }
    }
    a.targets_freed_xr += uint32_t(dead.size());
  }
  for (const AppswRecTargetEntry& t : dead) {
    AppswDestroyImage(t.image, t.memory, t.view);
    ImageDestroyed(t.image);
  }
}

// BeforeDestroyDevice (after DeviceWaitIdle): every small target.
void AppswShutdown() {
  g_appsw_p2.store(false, std::memory_order_relaxed);
  g_appsw_rec.store(false, std::memory_order_relaxed);
  AppswShared& a = AppswS();
  std::vector<AppswRecTargetEntry> all;
  {
    std::lock_guard<std::mutex> lock(a.m);
    all = a.targets;
    all.insert(all.end(), a.retired.begin(), a.retired.end());
    a.targets.clear();
    a.retired.clear();
    a.target_count.store(0, std::memory_order_release);
  }
  for (const AppswRecTargetEntry& t : all) AppswDestroyImage(t.image, t.memory, t.view);
  AppswDepth2Free();  // P2 diagnostics D2: its targets / readbacks / store (none unless debug.gta4.xr_appsw_depth2 1)
  AppswResetShared();  // the records name this device's images
}

// ---- xr_capture_request with a count (P2 capture series; any mode) ----
// The file may hold k (1..8): k consecutive captures (new pairs) are written before the request is removed.
// (g_appsw_capture_left: above, reset with the session by AppswResetShared)
bool AppswCaptureContinue() {
  if (g_appsw_capture_left < 0) {
    int k = 1;
    if (FILE* f = std::fopen((S().files_dir + "/xr_capture_request").c_str(), "rb")) {
      char text[16] = {};
      const size_t n = std::fread(text, 1, sizeof(text) - 1, f);
      std::fclose(f);
      text[n] = 0;
      const long v = std::strtol(text, nullptr, 10);
      if (v >= 1) k = int(std::min<long>(v, 8));
    }
    g_appsw_capture_left = k;
  }
  if (--g_appsw_capture_left > 0) return true;
  g_appsw_capture_left = -1;
  return false;
}
