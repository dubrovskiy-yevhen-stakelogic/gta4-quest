// The exported functions of P2 (quest_appsw.h: the recorder plugin; quest_head.h FrameProjection: the title hook).
// Included by quest_xr.cpp in namespace quest_xr (outside the anonymous namespace), after TagGuestImage. Each returns
// at once with one relaxed load unless debug.gta4.xr_appsw 2 set P2 up (g_appsw_p2 / g_appsw_rec, xr_appsw.inc).

bool AppswRecOn() { return g_appsw_rec.load(std::memory_order_relaxed); }

// F2' (debug.gta4.xr_appsw_depth822 1, mode 2, P2 live): the recorder's downsample reads the X2 copy 822.
bool AppswDepth822On() {
  return g_appsw_822.load(std::memory_order_relaxed) && g_appsw_rec.load(std::memory_order_relaxed);
}

bool AppswRecTarget(uint64_t guest_output, AppswRecTargetInfo* out) {
  if (!out || !guest_output || !g_appsw_rec.load(std::memory_order_relaxed)) return false;
  AppswShared& a = AppswS();
  std::vector<AppswRecTargetEntry> dead;
  uint32_t w = 0, h = 0;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(a.m);
    // Retired targets (their guest image was destroyed, or evicted) go after 16 recorder frames: no frame in flight
    // and no XR-1 copy can still name them (risk 10 of the doc: relies on the presenter destroying 885 after its use).
    for (size_t i = 0; i < a.retired.size();) {
      if (++a.retired[i].age >= 16) {  // (with the recorder off: AppswRetiredSweep from the XR tail, 2 s)
        dead.push_back(a.retired[i]);
        a.retired.erase(a.retired.begin() + ptrdiff_t(i));
      } else {
        ++i;
      }
    }
    w = a.mv_w;
    h = a.mv_h;
    for (const AppswRecTargetEntry& t : a.targets) {
      if (t.guest != guest_output) continue;
      out->image = uint64_t(reinterpret_cast<uintptr_t>(t.image));
      out->view = uint64_t(reinterpret_cast<uintptr_t>(t.view));
      out->width = w;
      out->height = h;
      found = true;
    }
  }
  for (const AppswRecTargetEntry& t : dead) {
    AppswDestroyImage(t.image, t.memory, t.view);
    ImageDestroyed(t.image);  // the guest_prerec watch (K5-b): a pre-recorded XR-1 copy may name it
  }
  if (found) return true;
  AppswRecTargetEntry made;
  made.guest = guest_output;
  if (!AppswCreateImage(w, h, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &made.image, &made.memory,
                        &made.view)) {
    std::lock_guard<std::mutex> lock(a.m);
    if (a.target_fail++ == 0)
      QLOG(ANDROID_LOG_ERROR, "appsw p2: small depth target %ux%u R32F x2 creation failed (frame without depth)", w, h);
    return false;
  }
  std::lock_guard<std::mutex> lock(a.m);
  a.targets.push_back(made);
  ++a.targets_made;
  if (a.targets.size() > 8) {  // mailbox images x resizes; more = churn: the oldest retires
    a.retired.push_back(a.targets.front());
    a.retired.back().age = 0;
    a.retired.back().retired_ns = M29MonoNs();
    a.targets.erase(a.targets.begin());
  }
  a.target_count.store(uint32_t(a.targets.size()), std::memory_order_release);
  out->image = uint64_t(reinterpret_cast<uintptr_t>(made.image));
  out->view = uint64_t(reinterpret_cast<uintptr_t>(made.view));
  out->width = w;
  out->height = h;
  return true;
}

void TagGuestDepth(uint64_t guest_output, uint32_t flags, uint32_t src_w, uint32_t src_h, uint64_t src_id) {
  if (!g_appsw_p2.load(std::memory_order_relaxed)) return;
  // This frame's (stereo BeginFrame ran before). E0: still the right eye's offset from the LEFT eye = the guest
  // camera (vi), which the camera hook already moved ipd/2 left of the head point: AppswEyePos c / c + ipd * r stays
  // right; the shift itself travels on the pose (AppswPose::eye_shift) for the delta pose.
  const float ipd = S().stereo_ipd.load(std::memory_order_relaxed);
  AppswShared& a = AppswS();
  std::lock_guard<std::mutex> lock(a.m);
  AppswRec* r = a.hist.Find(AppswIdOfLocked(a, guest_output));
  if (!r) {
    ++a.depth_untagged;
    return;
  }
  r->depth = (flags & (kAppswDepthLeft | kAppswDepthRight | kAppswDepthMono | quest_census::kDepth822Flag)) |
             kAppswDepthNoted;
  r->depth822_why = quest_census::Depth822WhyOf(flags);  // (F2': 0 unless the prop is on and d810 was read)
  r->ipd = AppswTaggedIpd(flags, ipd);  // mono (no twin) = the left camera, ipd 0
  r->depth_w = src_w;
  r->depth_h = src_h;
  r->depth_src = src_id;
  ++a.tagged;
  if ((flags & kAppswDepthLeft) && (flags & kAppswDepthRight)) {
    ++a.depth_both;
  } else if ((flags & kAppswDepthLeft) && (flags & kAppswDepthMono)) {
    ++a.depth_mono;
  } else if (flags & kAppswDepthLeft) {
    ++a.depth_left;
  } else {
    ++a.depth_none;
  }
  if ((flags & kAppswDepthLeft) && g_appsw_822.load(std::memory_order_relaxed)) [[unlikely]] {  // F2' census
    ++a.d822_frames;
    if (flags & quest_census::kDepth822Flag) {
      ++a.d822_src;
    } else {
      ++a.d822_fb;
      ++a.d822_why[std::min(r->depth822_why, quest_census::k822Whys - 1)];
    }
  }
  if (flags & kAppswDepthLeft) {
    if (a.src_id && src_id != a.src_id) ++a.src_changes;
    a.src_id = src_id;
    a.src_w = src_w;
    a.src_h = src_h;
  }
}

// APPSW_WIN (quest_appsw.h): the launch mode while P2's recorder is on.
int AppswWinMode() {
  if (!g_appsw_rec.load(std::memory_order_relaxed)) return kAppswWinOff;
  return g_appsw_win_mode.load(std::memory_order_relaxed);
}

// Recorder thread, before the downsample (AppswWinMode() != 0): the window per eye = the rect the runtime will read
// for the frame's eye windows (EyeWindow now, the layer's rounding, M29MvRect) + guard, sticky; whole while a guard
// miss holds (g_appsw_win_whole_until_ns). Stored on the frame's record (B for the XR side's guard).
bool AppswRecWindow(uint64_t guest_output, int32_t out[8]) {
  const int mode = AppswWinMode();
  if (!out || !guest_output || mode == kAppswWinOff) return false;
  float window[2][4] = {};
  bool ok[2] = {};
  for (int e = 0; e < 2; ++e) ok[e] = EyeWindow(e, window[e]);
  const bool whole = M29MonoNs() < g_appsw_win_whole_until_ns.load(std::memory_order_relaxed);
  AppswShared& a = AppswS();
  std::lock_guard<std::mutex> lock(a.m);
  AppswRec* r = a.hist.Find(AppswIdOfLocked(a, guest_output));
  if (!r || !a.sw_w || !a.sw_h || !a.mv_w || !a.mv_h) {
    ++a.win_rec_untagged;
    const XrwRect full[2] = {XrwFull(a.mv_w, a.mv_h), XrwFull(a.mv_w, a.mv_h)};
    a.win_rec_area.Add(full, a.mv_w, a.mv_h);
    return false;
  }
  XrwRect need[2], w[2];
  for (int e = 0; e < 2; ++e) need[e] = AppswWinNeed(ok[e], window[e], a.sw_w, a.sw_h, a.mv_w, a.mv_h);
  // (xr_appsw_win_logic.h AppswWinRecPlan: the host model's own path; negrec shrinks this window only)
  r->win_set = AppswWinRecPlan(mode, need, whole, a.mv_w, a.mv_h, a.win_rec_sticky, w, r->win);
  a.win_rec_area.Add(w, a.mv_w, a.mv_h);
  if (!r->win_set) return false;  // the whole target (today's dispatch)
  for (int e = 0; e < 2; ++e)
    for (int k = 0; k < 4; ++k) out[e * 4 + k] = r->win[e][k];
  return true;
}

// Recorder thread (CompleteNativeFrameSlot). AppswGpuGuard (3 samples in a row over 2 ms, or one over 20 ms)
// instead of one sample over 2 ms; the samples go to the XR thread's TRIPPED line.
void AppswRecGpu(uint64_t ns) {
  AppswShared& a = AppswS();
  bool trip = false;
  {
    std::lock_guard<std::mutex> lock(a.m);
    a.rec_gpu_us.Add(double(ns) * 1e-3);
    ++a.rec_gpu_n;
    trip = a.rec_guard.Sample("recorder downsample", double(ns) * 1e-6, a.rec_trip_why, sizeof(a.rec_trip_why));
  }
  if (trip && g_appsw_rec.exchange(false, std::memory_order_relaxed))
    g_appsw_rec_trip_ns.store(ns ? ns : 1, std::memory_order_release);  // the XR thread logs it and leaves P2
}

void FrameProjection(const float projection[16]) {
  if (projection && g_taa_cam.load(std::memory_order_relaxed)) [[unlikely]] {  // TAA camera
    State& s = S();
    std::lock_guard<std::mutex> lock(s.pair_mutex);  // (released before the FIFO path below takes it)
    std::memcpy(s.taa_P, projection, sizeof(s.taa_P));
    s.taa_has_P = true;
  }
  if (!projection || !g_appsw_p2.load(std::memory_order_relaxed)) return;
  if (g_cam_fifo.load(std::memory_order_relaxed)) [[unlikely]] {  // P joins its own camera's FIFO entry
    CamFifoNoteProjection(projection);
    return;
  }
  AppswShared& a = AppswS();
  std::lock_guard<std::mutex> lock(a.m);
  if (g_appsw_camq.load(std::memory_order_relaxed)) {  // The camera FIFO's newest entry
    a.camq.Proj(projection);
    return;
  }
  std::memcpy(a.pending.P, projection, sizeof(a.pending.P));
  a.pending.has_proj = true;
}

// xr_appsw_actors.inc: the actor / vehicle rigid motion vectors' title side. Wanted = one relaxed load (the XR
// thread's 1 Hz decision: debug.gta4.xr_appsw_actors on, P2 live, the camera FIFO on, not tripped).
bool AppswActorsWanted() { return g_appsw_actors.load(std::memory_order_relaxed); }

void FrameActors(const quest_actors::ActorSet& set, const quest_actors::ScanStats& st) {
  bool stale = false;  // (the same rule as FrameProjection's: a seq left by another hook call is not this scan's)
  const uint32_t seq = quest_camfifo::ProjSeqOf(t_act_seq, t_act_ns, M29MonoNs(), &stale);
  t_act_seq = 0;
  AppswActorRing& r = ActorRing();
  std::lock_guard<std::mutex> lock(r.m);
  r.scan.vehicles += st.vehicles;
  r.scan.peds += st.peds;
  r.scan.in_vehicle += st.in_vehicle;
  r.scan.bad_matrix += st.bad_matrix;
  r.scan.far += st.far;
  r.scan.bad_pool += st.bad_pool;
  r.scan.box_fallback += st.box_fallback;
  r.scan.dropped += st.dropped;
  r.scan.hidden += st.hidden;
  r.scan.cast_scans += st.cast_scans;
  r.scan.cast += st.cast;
  r.scan.cast_peds += st.cast_peds;
  r.scan.cast_box += st.cast_box;
  r.scan.cast_props += st.cast_props;
  r.scan.cast_hidden += st.cast_hidden;
  r.scan.cast_bad += st.cast_bad;
  r.scan.cast_far += st.cast_far;
  ++r.scans;
  r.us_sum += st.us;
  if (st.us > r.us_max) r.us_max = st.us;
  if (!seq) {
    ++r.noseq;
    return;
  }
  AppswActorRing::Entry& e = r.e[seq % AppswActorRing::kSize];
  e.seq = seq;
  e.set = set;
  e.set.serial = ++r.serial;
  ++r.sets;
  r.actors_sum += set.count;
  if (set.count > r.actors_max) r.actors_max = set.count;
}
