// P2 diagnostics (D1 / D3): the camera census in command-stream, wall, image and guest-counter order, and the base
// pose-pairing race census. Included by quest_xr.cpp inside namespace quest_xr { namespace { after xr_appsw.inc;
// exports in xr_census_exports.inc; pure logic xr_census_logic.h (host tests quest/xr/tests/xr_census_tests.cpp).
// Nothing here changes a binding in use: it only counts and logs.
//
//   debug.gta4.xr_appsw_census 1 (D1, launch): FrameCamera numbers its calls (camera seq) and hands the title hook a tag
//     for the kSceneToGBuffer kBegin marker (half_scene_texture: 0 without the census = the stream as before); the
//     recorder reduces every recorded frame (current_frame_, stream order) to its marker tags and its frontbuffer
//     resolve (xr_census_rec.inc) and calls CamCensusFrame; FramePresented keeps the wall bindings by present id.
//   debug.gta4.xr_pose_census 1 (D3, launch, any XR mode): per FramePresented, the pose the frame is bound to
//     (presented.pose = s.frame_pose, or the fallback; TagGuestImage gives it to the image) against the pose of the
//     camera the frame is determined to belong to: the wall FIFO camera (always) and, with D1 on, the image-bound one.
//     "bound~fifo differs" is the rate at which two WALL rules disagree (and their angle), not the error of the binding
//     - both read the same order; the reference for the pose is the oracle's offline re-key.
//   Either prop: the title hook passes the guest submitted-frame counter of each camera call (CensusCameraFrame) -
//     re-entries of the same phase (same counter, bitwise-equal view) are counted apart and kept out of the FIFO /
//     backlog / windows; "sf key" = counter + 1 against the Present's submitted_frame.
//
// Lines (every ~5 s, before the lines; each well under logcat's ~1 KB cut, decisive tokens first; the counters are per
// window, formatted and logged OUTSIDE the census mutex - it is taken under pair_mutex):
//   cam census stream: presents P markers 0:a 1:b 2+:c two_then_zero T steady2 S lead L runs R len 1:.. 2:.. 3-4:..
//     5-8:.. 9+:.. max M backlog_max B; img window 0:.. 1:.. 2+:.. two_then_zero .. lead .. runs .. max ..; tags ..
//     untagged .. paired .. k_post .. reentry .. fb_lost .. dropped ..; nopresent ..
//   cam census bind: stream_last~wall_last same .. differs .. none a/b/both; img_last~wall_last ...;
//     img_last~stream_last ...; wall fifo~last ...; wall views 0:.. 1:.. 2+:.. two_then_zero .. lead .. runs .. max ..
//     overflow ..; fifo depth 0:.. 1:.. 2+:..; calls new .. reentry .. same_frame .. nosf ..
//   cam census img: frames .. fb_resolve found .. missing .. multi ..; gen new .. same ..; sf_gap .. no_fb ..
//     seq_back ..
//   cam census sfkey: wall_last ok .. off .. none ..; wall_fifo ...; stream_last ...; img_last ...; sf_bind~wall_last
//     same .. differs .. none a/b/both; sf_bind~img_last ...
//   pose census: presents .. bound~fifo same .. differs .. fallback .. nofifo .. unbound .. deg p50 .. p95 .. max .. n ..;
//     bound~img same .. differs .. fallback .. noimg .. unbound .. deg p50 .. p95 .. max .. n ..; wall views 0:.. 1:..
//     2+:.. two_then_zero .. lead .. runs .. len ... max ..; fifo depth 0:.. 1:.. 2+:..; calls reentry ..
// Read: "differs" of stream_last~wall_last = frames inside the wall -> stream gaps (FramePresented ~80 lines before
// the Present command; FrameCamera before the marker); histograms of only "1" do NOT prove a binding (a steady
// one-frame shift reads the same) - the pair re-key in the oracle does.
//
// The image key (D1, documented for F1): per Present the recorder knows (a) the guest submitted-frame counter
// (device + 16544, bumped by the guest Present on the render thread), (b) the presented guest texture and the
// generation of its native image, (c) the producer submit sequence of the LAST resolve into that texture in the frame
// (the composite's copy that made the image). The best image-bound key available without a per-draw hook is (c):
// the markers between the previous frame's frontbuffer resolve and this one's ("img window") belong to the image by
// construction of the stream (a scene marker after the composite resolve of frame N cannot be in image N), unlike
// "the last marker before the Present" (= wall order). It is still a submission-order key: a camera thread a full frame
// ahead (marker N+1 before frame N's G-buffer draws are submitted) defeats it, and so it does every other key here.
// Only "2 / 0" windows are visible to the census; a steady shift is not. The decisive key is the camera read from the
// viewport of the frame's executed primary draws (temporal_instance /
// ClassifyTemporalDraw: draw-time kCurrentViewportGlobal + the submitted-frame counter); it needs a per-draw hook and
// is F1's, not D1's. Until then: the oracle re-keys capture pairs over census_cam_<seq>_vi (the sidecar below).

std::atomic<uint32_t> g_census{0};  // kCensusCam | kCensusPose (launch)
constexpr uint32_t kCensusCam = 1u, kCensusPose = 2u;
thread_local uint32_t t_census_tag = 0;  // FrameCamera -> FrameCameraTag (same title thread, same hook call)
thread_local uint32_t t_census_sf = 0;   // CensusCameraFrame -> FrameCamera (same title thread, same hook call)
thread_local bool t_census_sf_valid = false;
// F1 (xr_camfifo.inc, debug.gta4.xr_cam_fifo >= 1): the counter this call consumed and its census seq, for the camera
// FIFO that runs right after the census in FrameCamera (written only with D1 / D3 on)
thread_local uint32_t t_census_sf_last = 0, t_census_seq = 0;
thread_local bool t_census_sf_last_valid = false;

struct CensusCam {
  uint32_t seq = 0;
  float vi[16] = {};
  bool paired = false;      // the commit pairing found a pose (s.frame_pose valid; near match included)
  bool pose_valid = false;  // s.frame_pose.valid
  uint32_t serial = 0;
  float q[4] = {0, 0, 0, 1};
  float p[3] = {};
  int64_t t_ns = 0;
  uint32_t sf = 0;          // the guest submitted-frame counter at the call (sf_valid: passed by the hook)
  bool sf_valid = false;
};
struct CensusPresent {
  uint64_t id = 0;
  quest_census::Bind wall;
  bool bound_from_camera = false, bound_valid = false;
  uint32_t bound_serial = 0;
  float bound_q[4] = {0, 0, 0, 1};
  bool joined = false;  // the recorder's frame arrived
  quest_census::StreamBind sb;
  uint32_t sf = 0, fb = 0;
  uint64_t gen = 0, fb_seq = 0;
  uint32_t sf_bind = 0;  // the newest camera whose counter + 1 == this Present's submitted_frame (0: none)
};
// sf key of one binding: the bound camera's counter + 1 against the Present's submitted_frame.
struct CensusSfKey {
  uint32_t ok = 0, off = 0, none = 0;
  void Add(const CensusCam* cam, uint32_t present_sf) {
    if (!cam || !cam->sf_valid) {
      ++none;
    } else {
      ++(cam->sf + 1 == present_sf ? ok : off);
    }
  }
};
struct CensusShared {
  std::mutex m;  // leaf (taken under pair_mutex by FrameCamera / FramePresented)
  uint32_t seq = 0;
  std::array<CensusCam, 64> cams{};
  std::array<CensusPresent, 32> presents{};
  uint32_t present_next = 0;
  quest_census::BindQueue wall;
  quest_census::ReentryDetector reent;
  quest_census::LeadCensus wall_lead, stream_lead, img_lead;
  quest_census::BindCompare stream_vs_wall, img_vs_wall, img_vs_stream, fifo_vs_last, sf_vs_wall, sf_vs_img;
  quest_census::StreamBinder binder;
  quest_census::ImageKeyCensus img;
  quest_census::PoseRace pose_fifo, pose_img;
  CensusSfKey sf_wall_last, sf_wall_fifo, sf_stream_last, sf_img_last;
  uint32_t nopresent = 0, tags = 0, untagged = 0, paired = 0, k_post = 0, wall_presents = 0;
  uint32_t calls_new = 0, calls_reentry = 0, calls_same_frame = 0, calls_nosf = 0;  // FrameCamera calls (wall)
  uint32_t rec_reentry = 0, fb_lost = 0, dropped = 0;                               // recorder side
};
CensusShared& CensusS() {
  static CensusShared shared;
  return shared;
}
const CensusCam* CensusFindCamLocked(const CensusShared& c, uint32_t seq) {
  if (!seq) return nullptr;
  const CensusCam& e = c.cams[seq % c.cams.size()];
  return e.seq == seq ? &e : nullptr;
}
CensusPresent* CensusFindPresentLocked(CensusShared& c, uint64_t id) {
  if (!id) return nullptr;
  for (CensusPresent& p : c.presents)
    if (p.id == id) return &p;
  return nullptr;
}
// The newest kept camera of guest frame present_sf - 1 (by call time), 0: none.
uint32_t CensusSfBindLocked(const CensusShared& c, uint32_t present_sf) {
  const CensusCam* best = nullptr;
  for (const CensusCam& e : c.cams)
    if (e.seq && e.sf_valid && e.sf + 1 == present_sf && (!best || e.t_ns > best->t_ns)) best = &e;
  return best ? best->seq : 0u;
}

// InitializeXr (launch): the props; nothing is logged with both unset.
void CensusReadLaunch() {
  char cam[PROP_VALUE_MAX] = {}, pose[PROP_VALUE_MAX] = {};
  __system_property_get("debug.gta4.xr_appsw_census", cam);
  __system_property_get("debug.gta4.xr_pose_census", pose);
  const uint32_t flags = (std::strtol(cam, nullptr, 10) == 1 ? kCensusCam : 0u) |
                         (std::strtol(pose, nullptr, 10) == 1 ? kCensusPose : 0u);
  {
    CensusShared& c = CensusS();
    std::lock_guard<std::mutex> lock(c.m);
    c.seq = 0;
    c.cams = {};
    c.presents = {};
    c.present_next = 0;
    c.wall = quest_census::BindQueue{};
    c.reent = quest_census::ReentryDetector{};
    c.binder = quest_census::StreamBinder{};
    c.wall_lead = c.stream_lead = c.img_lead = quest_census::LeadCensus{};
    c.img = quest_census::ImageKeyCensus{};
  }
  g_census.store(flags, std::memory_order_relaxed);
  if (!flags) return;
  QLOG(ANDROID_LOG_WARN,
       "census launch: debug.gta4.xr_appsw_census %d debug.gta4.xr_pose_census %d (D1: camera tag in the "
       "kSceneToGBuffer marker's half_scene_texture, recorder stream census, sf key; D3: pose pairing race; "
       "re-entries apart; counting only)",
       (flags & kCensusCam) ? 1 : 0, (flags & kCensusPose) ? 1 : 0);
}

// ---- title thread: FrameCamera (pair_mutex held) ----
void CensusNoteCamera(const float view_inverse[16], const HeadPose& frame_pose) {
  const bool sf_valid = t_census_sf_valid;
  const uint32_t sf = t_census_sf;
  t_census_sf_valid = false;
  t_census_sf_last = sf;  // (F1: the camera FIFO after this call reads the same counter)
  t_census_sf_last_valid = sf_valid;
  const bool cam_on = (g_census.load(std::memory_order_relaxed) & kCensusCam) != 0;
  CensusShared& c = CensusS();
  std::lock_guard<std::mutex> lock(c.m);
  const quest_census::CamCall call = c.reent.Check(sf_valid, sf, view_inverse);
  if (call == quest_census::CamCall::kReentry) {  // the same scene again - not a camera of its own
    ++c.calls_reentry;
    t_census_seq = c.seq;
    if (cam_on) t_census_tag = quest_census::TagMake(c.seq, frame_pose.valid, true);
    return;
  }
  ++(call == quest_census::CamCall::kSameFrame ? c.calls_same_frame : c.calls_new);
  if (!sf_valid) ++c.calls_nosf;
  c.seq = quest_census::NextSeq(c.seq);
  CensusCam& e = c.cams[c.seq % c.cams.size()];
  e = CensusCam{};
  e.seq = c.seq;
  std::memcpy(e.vi, view_inverse, sizeof(e.vi));
  e.paired = frame_pose.valid;
  e.pose_valid = frame_pose.valid;
  e.serial = frame_pose.serial;
  std::memcpy(e.q, frame_pose.orientation, sizeof(e.q));
  std::memcpy(e.p, frame_pose.position, sizeof(e.p));
  e.t_ns = M29MonoNs();
  e.sf = sf;
  e.sf_valid = sf_valid;
  c.wall.Camera(c.seq);
  t_census_seq = c.seq;
  if (cam_on) t_census_tag = quest_census::TagMake(c.seq, e.paired);
}

// ---- render thread: FramePresented (pair_mutex held). from_camera: s.frame_pose was valid (no fallback). ----
void CensusNotePresented(uint64_t present_id, const HeadPose& bound, bool from_camera) {
  CensusShared& c = CensusS();
  std::lock_guard<std::mutex> lock(c.m);
  ++c.wall_presents;
  const quest_census::Bind b = c.wall.Present();
  c.wall_lead.Present(b.k);
  c.fifo_vs_last.Add(b.fifo, b.last);
  CensusPresent& p = c.presents[c.present_next++ % c.presents.size()];
  p = CensusPresent{};
  p.id = present_id;
  p.wall = b;
  p.bound_from_camera = from_camera;
  p.bound_valid = bound.valid;
  p.bound_serial = bound.serial;
  std::memcpy(p.bound_q, bound.orientation, sizeof(p.bound_q));
  if (g_census.load(std::memory_order_relaxed) & kCensusPose) {
    const CensusCam* ref = CensusFindCamLocked(c, b.fifo);
    c.pose_fifo.Add(from_camera, bound.valid, bound.serial, bound.orientation, ref != nullptr,
                    ref && ref->pose_valid, ref ? ref->serial : 0, ref ? ref->q : bound.orientation);
  }
}

// ---- recorder thread: one recorded frame (CamCensusFrame export) ----
void CensusFrameLocked(CensusShared& c, const CamCensusFrameInfo& info) {
  quest_census::FrameEvents f;
  const uint32_t n = std::min<uint32_t>(info.n, quest_census::FrameEvents::kMaxEvents);
  uint32_t listed_markers = 0;
  for (uint32_t i = 0; i < n; ++i) {
    if (info.ev[i] == quest_census::kEvFbResolve) {
      f.FbResolve();
    } else {
      f.Marker(info.ev[i]);
      ++listed_markers;
    }
  }
  if (info.markers > listed_markers) f.markers = info.markers;  // (the recorder lists at most 16 events)
  f.reentry += info.reentry;
  f.dropped = info.dropped;
  if (info.fb_resolves && !f.fb) {  // the resolve happened but its position was not listed
    f.fb = true;
    f.fb_lost = true;
  }
  const quest_census::StreamBind sb = c.binder.Frame(f);
  c.stream_lead.Present(sb.k_stream);
  c.img_lead.Present(sb.k_img);
  c.tags += sb.k_stream - std::min(sb.k_stream, sb.untagged);
  c.untagged += sb.untagged;
  c.paired += sb.paired;
  c.k_post += sb.k_post;
  c.rec_reentry += sb.reentry;
  c.fb_lost += sb.fb_lost ? 1u : 0u;
  c.dropped += info.dropped;
  c.img.Frame(info.submitted_frame, info.frontbuffer, info.image_gen, info.fb_resolves, info.fb_resolve_seq);
  CensusPresent* p = CensusFindPresentLocked(c, info.present_id);
  if (!p) {
    ++c.nopresent;
    return;
  }
  p->joined = true;
  p->sb = sb;
  p->sf = info.submitted_frame;
  p->fb = info.frontbuffer;
  p->gen = info.image_gen;
  p->fb_seq = info.fb_resolve_seq;
  p->sf_bind = CensusSfBindLocked(c, info.submitted_frame);
  c.stream_vs_wall.Add(sb.stream_last, p->wall.last);
  c.img_vs_wall.Add(sb.img_last, p->wall.last);
  c.img_vs_stream.Add(sb.img_last, sb.stream_last);
  c.sf_vs_wall.Add(p->sf_bind, p->wall.last);
  c.sf_vs_img.Add(p->sf_bind, sb.img_last);
  c.sf_wall_last.Add(CensusFindCamLocked(c, p->wall.last), info.submitted_frame);
  c.sf_wall_fifo.Add(CensusFindCamLocked(c, p->wall.fifo), info.submitted_frame);
  c.sf_stream_last.Add(CensusFindCamLocked(c, sb.stream_last), info.submitted_frame);
  c.sf_img_last.Add(CensusFindCamLocked(c, sb.img_last), info.submitted_frame);
  if (g_census.load(std::memory_order_relaxed) & kCensusPose) {
    const CensusCam* ref = CensusFindCamLocked(c, sb.img_last);
    c.pose_img.Add(p->bound_from_camera, p->bound_valid, p->bound_serial, p->bound_q, ref != nullptr,
                   ref && ref->pose_valid, ref ? ref->serial : 0, ref ? ref->q : p->bound_q);
  }
}

// ---- XR thread: the report (Run, every ~5 s, before M29Report) ----
// The window's counters are copied and reset under the mutex; percentiles, formatting and logcat run after it
// (FrameCamera / FramePresented wait on it holding pair_mutex).
struct CensusSnapshot {
  quest_census::LeadCensus wall_lead, stream_lead, img_lead;
  quest_census::BindCompare stream_vs_wall, img_vs_wall, img_vs_stream, fifo_vs_last, sf_vs_wall, sf_vs_img;
  quest_census::ImageKeyCensus img;
  quest_census::PoseRace pose_fifo, pose_img;
  CensusSfKey sf_wall_last, sf_wall_fifo, sf_stream_last, sf_img_last;
  uint32_t overflow = 0, depth[3] = {};
  uint32_t nopresent = 0, tags = 0, untagged = 0, paired = 0, k_post = 0, wall_presents = 0;
  uint32_t calls_new = 0, calls_reentry = 0, calls_same_frame = 0, calls_nosf = 0, rec_reentry = 0, fb_lost = 0,
           dropped = 0;
};
void CensusReport() {
  const uint32_t flags = g_census.load(std::memory_order_relaxed);
  if (!flags) [[likely]] return;
  CensusShared& c = CensusS();
  static CensusSnapshot w;  // (XR thread only; the PoseRace samples are 8 KB)
  {
    std::lock_guard<std::mutex> lock(c.m);
    w.wall_lead = c.wall_lead;
    w.stream_lead = c.stream_lead;
    w.img_lead = c.img_lead;
    w.stream_vs_wall = c.stream_vs_wall;
    w.img_vs_wall = c.img_vs_wall;
    w.img_vs_stream = c.img_vs_stream;
    w.fifo_vs_last = c.fifo_vs_last;
    w.sf_vs_wall = c.sf_vs_wall;
    w.sf_vs_img = c.sf_vs_img;
    w.img = c.img;
    w.pose_fifo = c.pose_fifo;
    w.pose_img = c.pose_img;
    w.sf_wall_last = c.sf_wall_last;
    w.sf_wall_fifo = c.sf_wall_fifo;
    w.sf_stream_last = c.sf_stream_last;
    w.sf_img_last = c.sf_img_last;
    w.overflow = c.wall.overflow;
    for (int i = 0; i < 3; ++i) w.depth[i] = c.wall.depth[i];
    w.nopresent = c.nopresent;
    w.tags = c.tags;
    w.untagged = c.untagged;
    w.paired = c.paired;
    w.k_post = c.k_post;
    w.wall_presents = c.wall_presents;
    w.calls_new = c.calls_new;
    w.calls_reentry = c.calls_reentry;
    w.calls_same_frame = c.calls_same_frame;
    w.calls_nosf = c.calls_nosf;
    w.rec_reentry = c.rec_reentry;
    w.fb_lost = c.fb_lost;
    w.dropped = c.dropped;
    c.wall_lead.ResetWindow();
    c.stream_lead.ResetWindow();
    c.img_lead.ResetWindow();
    c.stream_vs_wall.Reset();
    c.img_vs_wall.Reset();
    c.img_vs_stream.Reset();
    c.fifo_vs_last.Reset();
    c.sf_vs_wall.Reset();
    c.sf_vs_img.Reset();
    c.img.ResetWindow();
    c.pose_fifo.Reset();
    c.pose_img.Reset();
    c.sf_wall_last = c.sf_wall_fifo = c.sf_stream_last = c.sf_img_last = CensusSfKey{};
    c.wall.ResetWindow();
    c.nopresent = c.tags = c.untagged = c.paired = c.k_post = c.wall_presents = 0;
    c.calls_new = c.calls_reentry = c.calls_same_frame = c.calls_nosf = c.rec_reentry = c.fb_lost = c.dropped = 0;
  }
  char text[1000];
  const auto& wl = w.wall_lead;
  if (flags & kCensusCam) {
    const auto& s = w.stream_lead;
    const auto& g = w.img_lead;
    std::snprintf(text, sizeof(text),
                  "cam census stream: presents %u markers 0:%u 1:%u 2+:%u two_then_zero %u steady2 %u lead %u runs %u "
                  "len 1:%u 2:%u 3-4:%u 5-8:%u 9+:%u max %u backlog_max %u; img window 0:%u 1:%u 2+:%u "
                  "two_then_zero %u lead %u runs %u max %u; tags %u untagged %u paired %u k_post %u reentry %u "
                  "fb_lost %u dropped %u; nopresent %u",
                  s.presents, s.k0, s.k1, s.k2, s.two_then_zero, s.steady2, s.in_lead, s.runs, s.run_len[0],
                  s.run_len[1], s.run_len[2], s.run_len[3], s.run_len[4], s.run_max, s.backlog_max, g.k0, g.k1, g.k2,
                  g.two_then_zero, g.in_lead, g.runs, g.run_max, w.tags, w.untagged, w.paired, w.k_post,
                  w.rec_reentry, w.fb_lost, w.dropped, w.nopresent);
    QLOG(ANDROID_LOG_WARN, "%s", text);
    const auto cmp = [](const quest_census::BindCompare& b, char* out, size_t size, const char* name) {
      std::snprintf(out, size, "%s same %u differs %u none %u/%u/%u", name, b.same, b.differs, b.a_none, b.b_none,
                    b.both_none);
    };
    char a[160], b[160], d[160], e[160];
    cmp(w.stream_vs_wall, a, sizeof(a), "stream_last~wall_last");
    cmp(w.img_vs_wall, b, sizeof(b), "img_last~wall_last");
    cmp(w.img_vs_stream, d, sizeof(d), "img_last~stream_last");
    cmp(w.fifo_vs_last, e, sizeof(e), "wall fifo~last");
    std::snprintf(text, sizeof(text),
                  "cam census bind: %s; %s; %s; %s; wall views 0:%u 1:%u 2+:%u two_then_zero %u lead %u runs %u max %u "
                  "overflow %u; fifo depth 0:%u 1:%u 2+:%u; calls new %u reentry %u same_frame %u nosf %u",
                  a, b, d, e, wl.k0, wl.k1, wl.k2, wl.two_then_zero, wl.in_lead, wl.runs, wl.run_max, w.overflow,
                  w.depth[0], w.depth[1], w.depth[2], w.calls_new, w.calls_reentry, w.calls_same_frame, w.calls_nosf);
    QLOG(ANDROID_LOG_WARN, "%s", text);
    const auto& i = w.img;
    std::snprintf(text, sizeof(text),
                  "cam census img: frames %u fb_resolve found %u missing %u multi %u; gen new %u same %u; sf_gap %u "
                  "no_fb %u seq_back %u",
                  i.frames, i.fb_found, i.fb_missing, i.fb_multi, i.gen_new, i.gen_same, i.sf_gap, i.no_fb,
                  i.seq_back);
    QLOG(ANDROID_LOG_WARN, "%s", text);
    cmp(w.sf_vs_wall, a, sizeof(a), "sf_bind~wall_last");
    cmp(w.sf_vs_img, b, sizeof(b), "sf_bind~img_last");
    std::snprintf(text, sizeof(text),
                  "cam census sfkey: wall_last ok %u off %u none %u; wall_fifo ok %u off %u none %u; stream_last ok %u "
                  "off %u none %u; img_last ok %u off %u none %u; %s; %s",
                  w.sf_wall_last.ok, w.sf_wall_last.off, w.sf_wall_last.none, w.sf_wall_fifo.ok, w.sf_wall_fifo.off,
                  w.sf_wall_fifo.none, w.sf_stream_last.ok, w.sf_stream_last.off, w.sf_stream_last.none,
                  w.sf_img_last.ok, w.sf_img_last.off, w.sf_img_last.none, a, b);
    QLOG(ANDROID_LOG_WARN, "%s", text);
  }
  if (flags & kCensusPose) {
    const auto& pf = w.pose_fifo;
    const auto& pi = w.pose_img;
    std::snprintf(text, sizeof(text),
                  "pose census: presents %u bound~fifo same %u differs %u fallback %u nofifo %u unbound %u deg p50 %.2f "
                  "p95 %.2f max %.2f n %u; bound~img same %u differs %u fallback %u noimg %u unbound %u deg p50 %.2f "
                  "p95 %.2f max %.2f n %u%s; wall views 0:%u 1:%u 2+:%u two_then_zero %u lead %u runs %u len 1:%u "
                  "2:%u 3-4:%u 5-8:%u 9+:%u max %u; fifo depth 0:%u 1:%u 2+:%u; calls reentry %u",
                  w.wall_presents, pf.same, pf.differs, pf.fallback, pf.none, pf.unbound, pf.deg.Pct(50),
                  pf.deg.Pct(95), pf.deg.max, pf.deg.total, pi.same, pi.differs, pi.fallback, pi.none, pi.unbound,
                  pi.deg.Pct(50), pi.deg.Pct(95), pi.deg.max, pi.deg.total,
                  (flags & kCensusCam) ? "" : " (img needs xr_appsw_census 1)", wl.k0, wl.k1, wl.k2, wl.two_then_zero,
                  wl.in_lead, wl.runs, wl.run_len[0], wl.run_len[1], wl.run_len[2], wl.run_len[3], wl.run_len[4],
                  wl.run_max, w.depth[0], w.depth[1], w.depth[2], w.calls_reentry);
    QLOG(ANDROID_LOG_WARN, "%s", text);
  }
}

// ---- XR thread: the P2 capture sidecar (xr_capture_p2_N.txt), with D1 on: the bindings of the pair's frames and
// every candidate camera (vi: the 16 floats FrameCamera got, the same layout as cur_vi / prev_vi; the pose of the
// commit it paired with; the guest counter), so the oracle can re-key a pair offline: census_<cur|prev>_present / _k /
// _bind lines, then census_cam_<seq>_vi and census_cam_<seq>_pose for each distinct seq among wall_last, wall_fifo,
// stream_last, img_last, sf_bind ("census_cam_<seq> evicted" once the 64-entry ring dropped it). Copied under the
// mutex, written after it. ----
void CensusSidecar(FILE* f, const char* tag, uint64_t id) {
  if (!(g_census.load(std::memory_order_relaxed) & kCensusCam) || !f) return;
  CensusShared& c = CensusS();
  CensusPresent p;
  bool found = false;
  constexpr int kSeqs = 5;
  uint32_t seqs[kSeqs] = {};
  CensusCam cams[kSeqs];
  bool have[kSeqs] = {};
  {
    std::lock_guard<std::mutex> lock(c.m);
    if (const CensusPresent* q = CensusFindPresentLocked(c, id)) {
      p = *q;
      found = true;
      const uint32_t s[kSeqs] = {p.wall.last, p.wall.fifo, p.sb.stream_last, p.sb.img_last, p.sf_bind};
      for (int i = 0; i < kSeqs; ++i) {
        seqs[i] = s[i];
        if (const CensusCam* e = CensusFindCamLocked(c, s[i])) {
          cams[i] = *e;
          have[i] = true;
        }
      }
    }
  }
  if (!found) {
    std::fprintf(f, "census_%s_present %llu missing\n", tag, (unsigned long long)id);
    return;
  }
  std::fprintf(f, "census_%s_present %llu joined %d sf %u fb %08X gen %llu fb_seq %llu\n", tag,
               (unsigned long long)id, int(p.joined), p.sf, p.fb, (unsigned long long)p.gen,
               (unsigned long long)p.fb_seq);
  std::fprintf(f, "census_%s_k wall %u stream %u img %u post %u reentry %u\n", tag, p.wall.k, p.sb.k_stream,
               p.sb.k_img, p.sb.k_post, p.sb.reentry);
  std::fprintf(f,
               "census_%s_bind wall_last %u wall_fifo %u stream_last %u img_last %u sf_bind %u bound_serial %u "
               "from_camera %d\n",
               tag, p.wall.last, p.wall.fifo, p.sb.stream_last, p.sb.img_last, p.sf_bind, p.bound_serial,
               int(p.bound_from_camera));
  for (int i = 0; i < kSeqs; ++i) {
    bool dup = !seqs[i];
    for (int j = 0; j < i && !dup; ++j) dup = seqs[j] == seqs[i];
    if (dup) continue;
    if (!have[i]) {
      std::fprintf(f, "census_cam_%u evicted\n", seqs[i]);
      continue;
    }
    const CensusCam& e = cams[i];
    std::fprintf(f, "census_cam_%u_vi", e.seq);
    for (float v : e.vi) std::fprintf(f, " %.9g", double(v));
    std::fprintf(f, "\ncensus_cam_%u_pose %d %u %.9g %.9g %.9g %.9g %.9g %.9g %.9g t_ns %lld sf %u sf_valid %d\n",
                 e.seq, int(e.pose_valid), e.serial, double(e.q[0]), double(e.q[1]), double(e.q[2]), double(e.q[3]),
                 double(e.p[0]), double(e.p[1]), double(e.p[2]), (long long)e.t_ns, e.sf, int(e.sf_valid));
  }
}
