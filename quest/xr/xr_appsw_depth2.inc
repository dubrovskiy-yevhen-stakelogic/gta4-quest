// P2 diagnostics D2 (both depths, d810 and 822, captured in the same Present): quest_xr's part. Included by
// quest_xr.cpp inside namespace quest_xr { namespace { after xr_census.inc; exports in xr_census_exports.inc; the
// recorder's part is AppswRecDepth2 (xr_appsw_rec.inc). Only with debug.gta4.xr_appsw_depth2 1 (read at launch with the
// P2 props, mode 2 only) AND P2 live AND xr_capture_request present (the XR thread raises g_appsw_d2_want per frame):
// otherwise no object exists, nothing is recorded, nothing is logged (the census line too is written only with the prop
// set).
//
// Data: per frame slot (0 / 1) two R32F 2-layer targets of the MV size (a: d810 as P2 reads it, b: 822) and one
// host-coherent buffer (a L, a R, b L, b R). The recorder records into them (its own timestamp pair and trip, outside
// P2's T0..T1) and AppswDepth2Done (the slot's fence) copies the floats into a small store by present id (kAppswD2Store
// frames; ~3 MB each at 420 x 440, only while a capture is requested). The XR thread's capture N (AppswP2WriteCapture)
// queues (N, cur id); AppswDepth2Poll (every XR frame while something is queued, also after a P2 trip) writes, once the
// store has that id:
//   xr_capture_<N>_depth1.pfm / _depth1_right.pfm   d810 (the same values P2's MV pass gets, before the XR depth map)
//   xr_capture_<N>_depth2.pfm / _depth2_right.pfm   822 (the X2 copy before H3), same downsample
//   xr_capture_<N>_depth2.json                      depth2_ok, depth1_mode / depth2_mode 2, depth2_src / _fmt, the
//                                                   pick (index / candidates / after the last scope), gpu_us, sizes
// PFM rows bottom-up (as xr_capture_depth_N); values = the raw STORED depth (reversed-Z D32: 1 near, 0 far = the
// oracle's depth mode 2; the delivered xr_capture_depth_N is 1 - d in mode 0); "far-of-2x2" of the MV-size downsample,
// NOT the XR pass's delivered depth. 822 is valid inside the eye windows only (W1 copies 822 per window,
// nd_r3_plan.inc; outside them it holds older frames - the oracle masks with the sidecar's mv_rect_e). After 2 s
// without data the json is written with depth2_ok 0 and the reason.
// The first capture of a request: the XR thread sees the request a frame or two after the recorder recorded the next
// pair's frame, so its cur had no dual depth; AppswP2CaptureTake defers a complete pair whose cur id precedes the first
// id recorded with D2 (AppswDepth2Covers; at most kAppswD2Defer pairs, then it takes it anyway). Line (P2 tail, every
// ~5 s, only with the prop set):
//   appsw depth2: wanted W frames F picked P nomatch N twin T mono M; resolves depth R eye_size E; begun B recorded C
//     done D stored S written X expired Y create_fail Z gpu_us max G; why_not_b nomatch .. gone .. view .. layout ..
//     after_scope ..; last fmt .. aspect .. view_aspect .. layout .. src WxH b WxH gen .. pick ../.. at_scope ..

std::atomic<bool> g_appsw_d2{false};       // debug.gta4.xr_appsw_depth2 1 (launch, P2 mode 2)
std::atomic<bool> g_appsw_d2_want{false};  // XR thread: P2 live and a capture is requested
constexpr uint32_t kAppswD2Whys = 6;       // why_not_b 0..5 (quest_census.h AppswDepth2Meta)
constexpr size_t kAppswD2Store = 10;       // frames kept by present id (6 could lose a stalled capture's)
constexpr uint32_t kAppswD2Defer = 8;      // complete pairs a capture waits for its first dual-depth id

struct AppswD2Slot {
  VkImage image[2] = {};
  VkDeviceMemory memory[2] = {};
  VkImageView view[2] = {};
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory buffer_memory = VK_NULL_HANDLE;
  void* mapped = nullptr;
  uint32_t w = 0, h = 0;
  uint64_t id = 0;
  uint32_t sdc_tag = 0;  // SDC visibility census: the guest frame key of the Present recorded into this slot
  bool begun = false, recorded = false;
  AppswDepth2Meta meta;
};
struct AppswD2Frame {
  uint64_t id = 0;
  uint32_t w = 0, h = 0;
  uint64_t gpu_ns = 0;
  AppswDepth2Meta meta;
  std::vector<float> data;  // 4 * w * h: a L, a R, b L, b R
};
struct AppswD2Shared {
  std::mutex m;  // leaf
  AppswD2Slot slot[2];
  std::deque<AppswD2Frame> store;  // newest at the back, at most kAppswD2Store
  uint64_t first_id = 0;           // the first present id recorded with D2 since the request rose (0: none yet)
  // 5 s census
  uint32_t frames = 0, picked = 0, twin = 0, resolves = 0, eye_size = 0, begun = 0, recorded = 0, done = 0,
           written = 0, expired = 0, wanted = 0, create_fail = 0;
  uint32_t why[kAppswD2Whys] = {};
  uint64_t gpu_max_ns = 0;
  AppswDepth2Meta last;
};
AppswD2Shared& AppswD2() {
  static AppswD2Shared shared;
  return shared;
}

// AppswReadLaunch (P2 mode 2): the props (D2 and F2'); nothing logged unless set.
void AppswDepth2ReadLaunch() {
  char v[PROP_VALUE_MAX] = {}, v822[PROP_VALUE_MAX] = {};
  __system_property_get("debug.gta4.xr_appsw_depth2", v);
  const bool on = std::strtol(v, nullptr, 10) == 1;
  g_appsw_d2.store(on, std::memory_order_relaxed);
  g_appsw_d2_want.store(false, std::memory_order_relaxed);
  if (on)
    QLOG(ANDROID_LOG_WARN,
         "appsw depth2 launch: debug.gta4.xr_appsw_depth2 1 (with a capture request: d810 + the X2 copy 822 at "
         "Present -> xr_capture_<N>_depth1 / _depth2[_right].pfm (stored depth, mode 2) + _depth2.json)");
  // F2' (822 instead of d810 took see-through 67 % -> 5 %, in-band 23 % -> 76 %): P2's own downsample reads 822
  // (xr_appsw_rec.inc AppswRecRecord; the same reversed-Z D32S8 depth, no shader / depth-mode change), d810 for
  // both eyes when any check fails ("appsw depth822:" line, why codes)
  __system_property_get("debug.gta4.xr_appsw_depth822", v822);
  // (strict, as CamFifoReadLaunch - "1x" is refused, "yes" is refused loudly, not silently off)
  char* end822 = nullptr;
  const long m822 = v822[0] ? std::strtol(v822, &end822, 10) : 0;
  const bool bad822 = v822[0] && (!end822 || *end822 || (m822 != 0 && m822 != 1));
  const bool on822 = !bad822 && m822 == 1;
  g_appsw_822.store(on822, std::memory_order_relaxed);
  if (on822)
    QLOG(ANDROID_LOG_WARN,
         "appsw depth822 launch: debug.gta4.xr_appsw_depth822 1 (P2 reads the X2 copy 822 - d810 before H3's glass - "
         "at Present instead of d810: DEPTH view, d810's size and twin, else d810 for both eyes with a why code)");
  else if (bad822)
    QLOG(ANDROID_LOG_ERROR, "appsw depth822 refused: debug.gta4.xr_appsw_depth822 '%s' (0 / 1): off", v822);
}

// The 5 s line (with the prop set only), from AppswDepth2Tail (the P2 tail).
void AppswDepth822Tail() {
  if (!g_appsw_822.load(std::memory_order_relaxed)) [[likely]] return;
  AppswShared& a = AppswS();
  char text[600];
  {
    std::lock_guard<std::mutex> lock(a.m);
    const uint32_t* w = a.d822_why;
    std::snprintf(text, sizeof(text),
                  "appsw depth822: frames %u src822 %u fb810 %u why nomatch %u gone %u view %u layout %u after_scope %u "
                  "twin %u size %u",
                  a.d822_frames, a.d822_src, a.d822_fb, w[quest_census::k822NoMatch], w[quest_census::k822Gone],
                  w[quest_census::k822View], w[quest_census::k822Layout], w[quest_census::k822AfterScope],
                  w[quest_census::k822Twin], w[quest_census::k822Size]);
    a.d822_frames = a.d822_src = a.d822_fb = 0;
    for (uint32_t& k : a.d822_why) k = 0;
  }
  QLOG(ANDROID_LOG_WARN, "%s", text);
}

void AppswD2FreeSlotLocked(AppswD2Slot& sl) {  // (device idle or the slot not in flight)
  State& s = S();
  for (int k = 0; k < 2; ++k) AppswDestroyImage(sl.image[k], sl.memory[k], sl.view[k]);
  if (s.device) {
    if (sl.buffer) s.vk.DestroyBuffer(s.device, sl.buffer, nullptr);
    if (sl.buffer_memory) s.vk.FreeMemory(s.device, sl.buffer_memory, nullptr);  // (unmaps)
  }
  sl = AppswD2Slot{};
}
// AppswShutdown (BeforeDestroyDevice, after DeviceWaitIdle): every object and the store.
void AppswDepth2Free() {
  AppswD2Shared& d = AppswD2();
  std::lock_guard<std::mutex> lock(d.m);
  for (AppswD2Slot& sl : d.slot) AppswD2FreeSlotLocked(sl);
  d.store.clear();
  d.first_id = 0;
}

bool AppswD2EnsureSlotLocked(AppswD2Slot& sl, uint32_t w, uint32_t h) {
  if (sl.buffer && sl.w == w && sl.h == h) return true;
  if (sl.recorded) return false;  // in flight with the old size: this frame goes without
  AppswD2FreeSlotLocked(sl);
  State& s = S();
  Device& dv = s.vk;
  for (int k = 0; k < 2; ++k)
    if (!AppswCreateImage(w, h, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &sl.image[k],
                          &sl.memory[k], &sl.view[k])) {
      AppswD2FreeSlotLocked(sl);
      return false;
    }
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = VkDeviceSize(w) * h * 4 * 4;
  info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  if (dv.CreateBuffer(s.device, &info, nullptr, &sl.buffer) != VK_SUCCESS) {
    sl.buffer = VK_NULL_HANDLE;
    AppswD2FreeSlotLocked(sl);
    return false;
  }
  VkMemoryRequirements req;
  dv.GetBufferMemoryRequirements(s.device, sl.buffer, &req);
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex =
      FindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  if (alloc.memoryTypeIndex == UINT32_MAX ||
      dv.AllocateMemory(s.device, &alloc, nullptr, &sl.buffer_memory) != VK_SUCCESS) {
    sl.buffer_memory = VK_NULL_HANDLE;
    AppswD2FreeSlotLocked(sl);
    return false;
  }
  if (dv.BindBufferMemory(s.device, sl.buffer, sl.buffer_memory, 0) != VK_SUCCESS ||
      dv.MapMemory(s.device, sl.buffer_memory, 0, VK_WHOLE_SIZE, 0, &sl.mapped) != VK_SUCCESS) {
    AppswD2FreeSlotLocked(sl);
    return false;
  }
  sl.w = w;
  sl.h = h;
  return true;
}

// ---- XR thread ----
struct AppswD2Pending {
  uint32_t n = 0;
  uint64_t id = 0;
  int64_t queued_ns = 0;
};
std::vector<AppswD2Pending> g_appsw_d2_pending;  // XR thread only

// AppswP2CaptureTake (XR thread): does the store get a dual depth for present `id`? true without the prop.
bool AppswDepth2Covers(uint64_t id) {
  if (!g_appsw_d2.load(std::memory_order_relaxed)) [[likely]] return true;
  AppswD2Shared& d = AppswD2();
  std::lock_guard<std::mutex> lock(d.m);
  return d.first_id && id >= d.first_id;
}

void AppswD2WritePfm(const std::string& path, const float* layer, uint32_t w, uint32_t h) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return;
  std::fprintf(f, "Pf\n%u %u\n-1.0\n", w, h);
  for (uint32_t y = h; y-- > 0;) std::fwrite(layer + size_t(y) * w, sizeof(float), w, f);
  std::fclose(f);
}
const char* AppswD2WhyName(uint32_t why) {
  static const char* const kNames[kAppswD2Whys] = {
      "ok", "no X2 candidate with d810 as source", "texture gone",
      "view not samplable (two aspects / not 2D / multisampled)", "layout undefined",
      "a d810 depth resolve only after the last depth scope (post-H3: not taken)"};
  return why < kAppswD2Whys ? kNames[why] : "?";
}
void AppswD2WriteJson(uint32_t n, uint64_t id, const AppswD2Frame* fr, const char* missing) {
  const std::string path = S().files_dir + "/xr_capture_" + std::to_string(n) + "_depth2.json";
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return;
  if (!fr) {
    std::fprintf(f, "{\"capture\": %u, \"id\": %llu, \"depth2_ok\": 0, \"depth1_ok\": 0, \"depth2_mode\": 2, "
                 "\"depth1_mode\": 2, \"depth2_src\": \"none\", \"depth2_fmt\": \"none\", \"why_not_depth2\": \"%s\"}\n",
                 n, (unsigned long long)id, missing);
    std::fclose(f);
    return;
  }
  const AppswDepth2Meta& m = fr->meta;
  const bool ok_b = (m.flags_b & 1u) != 0;
  std::fprintf(f,
               "{\"capture\": %u, \"id\": %llu, \"depth2_ok\": %d, \"depth2_right_ok\": %d, \"depth1_ok\": %d, "
               "\"depth1_right_ok\": %d, \"depth2_mode\": 2, \"depth1_mode\": 2,\n",
               n, (unsigned long long)id, ok_b ? 1 : 0, (m.flags_b & 2u) ? 1 : 0, (m.flags_a & 1u) ? 1 : 0,
               (m.flags_a & 2u) ? 1 : 0);
  std::fprintf(f,
               " \"depth2_src\": \"X2: the last ok eye-size depth resolve before the frame's last depth scope whose "
               "source (or placement owner) is the P2 depth surface (d810); destination generation %llu\",\n"
               " \"pick_index\": %u, \"candidates\": %u, \"at_scope\": %u, \"after_scope_match\": %u,\n",
               (unsigned long long)m.b_gen, m.pick_index, m.candidates, m.at_scope, m.after_match);
  std::fprintf(f,
               " \"depth2_fmt\": \"VkFormat %u, image aspect 0x%X, sampled view aspect 0x%X (%s), layout at Present %u; "
               "values: %s, far-of-2x2 to the MV size\",\n"
               " \"vk_format\": %u, \"view_aspect\": %u,\n",
               m.b_format, m.b_aspect, m.b_view_aspect,
               m.b_view_aspect == 2u ? "depth" : m.b_view_aspect == 1u ? "COLOUR resolve: raw .r, decode by format" : "-",
               m.b_layout,
               m.b_view_aspect == 1u ? "the .r channel as sampled (UNORM/FLOAT by format)"
                                     : "raw stored depth as d810 (reversed-Z, 1 near, 0 far)",
               m.b_format, m.b_view_aspect);
  std::fprintf(f,
               " \"depth1_src\": \"d810 = the last eye-size depth scope at Present (P2's source), same downsample\",\n"
               " \"valid\": \"inside the eye windows only (mv_rect_0 / mv_rect_1 of the txt sidecar): W1 copies 822 "
               "per eye window\",\n"
               " \"why_not_depth2\": \"%s\", \"depth2_flags\": %u, \"depth1_flags\": %u, \"gpu_us\": %.1f,\n"
               " \"mv_size\": [%u, %u], \"depth1_src_size\": [%u, %u], \"depth2_src_size\": [%u, %u],\n"
               " \"frame_depth_resolves\": %u, \"frame_x2_candidates\": %u, \"rows\": \"bottom-up (PFM)\",\n"
               " \"files\": [\"xr_capture_%u_depth1.pfm\", \"xr_capture_%u_depth1_right.pfm\", "
               "\"xr_capture_%u_depth2.pfm\", \"xr_capture_%u_depth2_right.pfm\"]}\n",
               AppswD2WhyName(m.why_not_b), m.flags_b, m.flags_a, double(fr->gpu_ns) * 1e-3, fr->w, fr->h, m.src_w,
               m.src_h, m.b_w, m.b_h, m.depth_resolves, m.candidates, n, n, n, n);
  std::fclose(f);
  if (m.win_verify) [[unlikely]] {  // APPSW_WIN (modes 1..4): depth2 = the windowed shader over d810
    const std::string wpath = S().files_dir + "/xr_capture_" + std::to_string(n) + "_appsw_win.json";
    if (FILE* w = std::fopen(wpath.c_str(), "wb")) {
      std::fprintf(w,
                   "{\"capture\": %u, \"id\": %llu, \"appsw_win\": %u, \"depth1_is\": \"xr_appsw_depth.comp, whole "
                   "target\", \"depth2_is\": \"xr_appsw_depth_win.comp over the same d810 with the recorder window "
                   "(B)\", \"outside\": \"%s\", \"win_0\": [%d, %d, %d, %d], \"win_1\": [%d, %d, %d, %d]}\n",
                   n, (unsigned long long)id, m.win_verify, AppswWinSentinels(int(m.win_verify)) ? "sentinel -1" : "stale",
                   m.win_rect[0], m.win_rect[1], m.win_rect[2], m.win_rect[3], m.win_rect[4], m.win_rect[5],
                   m.win_rect[6], m.win_rect[7]);
      std::fclose(w);
    }
  }
}
// Every XR frame (AppswP2AfterEndFrame, also after a P2 trip): the request flag for the recorder, the queued writes.
void AppswDepth2Poll(bool capture_requested) {
  if (!g_appsw_d2.load(std::memory_order_relaxed)) [[likely]] return;
  // SDC visibility census (quest/sdc/sdc_vis_shared.h): it wants the dual depth every frame, without a capture
  const bool sdc = g_sdc_vis_want.load(std::memory_order_relaxed);
  g_sdc_vis_only.store(sdc && !capture_requested, std::memory_order_relaxed);
  const bool want = (capture_requested || sdc) && g_appsw_rec.load(std::memory_order_relaxed);
  if (g_appsw_d2_want.exchange(want, std::memory_order_relaxed) && !want) {  // the request went: the next one anew
    AppswD2Shared& d = AppswD2();
    std::lock_guard<std::mutex> lock(d.m);
    d.first_id = 0;
  }
  if (g_appsw_d2_pending.empty()) return;
  const int64_t now = M29MonoNs();
  AppswD2Shared& d = AppswD2();
  for (size_t i = 0; i < g_appsw_d2_pending.size();) {
    const AppswD2Pending p = g_appsw_d2_pending[i];
    AppswD2Frame fr;
    bool found = false;
    {
      std::lock_guard<std::mutex> lock(d.m);
      for (AppswD2Frame& e : d.store)
        if (e.id == p.id) {
          fr = e;  // (copy: the files are written outside the lock)
          found = true;
          break;
        }
    }
    if (!found && now - p.queued_ns < 2000000000) {
      ++i;
      continue;
    }
    const std::string base = S().files_dir + "/xr_capture_" + std::to_string(p.n);
    if (found) {
      const size_t layer = size_t(fr.w) * fr.h;
      if (fr.meta.flags_a & 1u) {
        AppswD2WritePfm(base + "_depth1.pfm", fr.data.data(), fr.w, fr.h);
        AppswD2WritePfm(base + "_depth1_right.pfm", fr.data.data() + layer, fr.w, fr.h);
      }
      if (fr.meta.flags_b & 1u) {
        AppswD2WritePfm(base + "_depth2.pfm", fr.data.data() + 2 * layer, fr.w, fr.h);
        AppswD2WritePfm(base + "_depth2_right.pfm", fr.data.data() + 3 * layer, fr.w, fr.h);
      }
      AppswD2WriteJson(p.n, p.id, &fr, "");
      QLOG(ANDROID_LOG_WARN, "appsw depth2 capture %u written (id %llu): depth1 %s depth2 %s (%s; pick %u/%u at_scope %u)",
           p.n, (unsigned long long)p.id, (fr.meta.flags_a & 1u) ? "yes" : "no", (fr.meta.flags_b & 1u) ? "yes" : "no",
           AppswD2WhyName(fr.meta.why_not_b), fr.meta.pick_index, fr.meta.candidates, fr.meta.at_scope);
    } else {
      AppswD2WriteJson(p.n, p.id, nullptr, "no recorder readback for this present id within 2 s");
      QLOG(ANDROID_LOG_WARN, "appsw depth2 capture %u written (id %llu): depth1 no depth2 no (no readback in 2 s)",
           p.n, (unsigned long long)p.id);
    }
    {
      std::lock_guard<std::mutex> lock(d.m);
      ++(found ? d.written : d.expired);
    }
    g_appsw_d2_pending.erase(g_appsw_d2_pending.begin() + ptrdiff_t(i));
  }
}
// AppswP2WriteCapture (capture n of present `id` written): queue its depth files.
void AppswDepth2Queue(uint32_t n, uint64_t id) {
  if (!g_appsw_d2.load(std::memory_order_relaxed)) [[likely]] return;
  if (g_appsw_d2_pending.size() >= 16) g_appsw_d2_pending.erase(g_appsw_d2_pending.begin());
  g_appsw_d2_pending.push_back(AppswD2Pending{n, id, M29MonoNs()});
}
// The P2 tail (every ~5 s): the census line (formatted under the leaf mutex, logged after it).
void AppswDepth2Tail() {
  AppswDepth822Tail();  // F2' (debug.gta4.xr_appsw_depth822 1 only)
  if (!g_appsw_d2.load(std::memory_order_relaxed)) [[likely]] return;
  AppswD2Shared& d = AppswD2();
  char text[1000];
  {
    std::lock_guard<std::mutex> lock(d.m);
    const AppswDepth2Meta& m = d.last;
    std::snprintf(text, sizeof(text),
                  "appsw depth2: wanted %u frames %u picked %u nomatch %u twin %u mono %u; resolves depth %u eye_size %u; "
                  "begun %u recorded %u done %u stored %u written %u expired %u create_fail %u gpu_us max %.1f; "
                  "why_not_b nomatch %u gone %u view %u layout %u after_scope %u; last fmt %u aspect 0x%X view_aspect "
                  "0x%X layout %u src %ux%u b %ux%u gen %llu pick %u/%u at_scope %u",
                  d.wanted, d.frames, d.picked, d.frames - d.picked, d.twin, d.picked - std::min(d.picked, d.twin),
                  d.resolves, d.eye_size, d.begun, d.recorded, d.done, uint32_t(d.store.size()), d.written, d.expired,
                  d.create_fail, double(d.gpu_max_ns) * 1e-3, d.why[1], d.why[2], d.why[3], d.why[4], d.why[5],
                  m.b_format, m.b_aspect, m.b_view_aspect, m.b_layout, m.src_w, m.src_h, m.b_w, m.b_h,
                  (unsigned long long)m.b_gen, m.pick_index, m.candidates, m.at_scope);
    d.frames = d.picked = d.twin = d.resolves = d.eye_size = d.begun = d.recorded = d.done = d.written = d.expired =
        d.wanted = d.create_fail = 0;
    d.gpu_max_ns = 0;
    for (uint32_t& w : d.why) w = 0;
  }
  QLOG(ANDROID_LOG_WARN, "%s", text);
}
