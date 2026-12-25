// HCH (hitch probe): the exports of quest/xr/quest_hitch.h. Included by quest_xr.cpp in namespace quest_xr (outside
// the anonymous namespace), after xr_tdg.inc (it reads the TDG class of the moment and TdgReadKgslBusy). Logic and
// line formats: quest/xr/xr_hitch_logic.h. Props re-read once a second at the title Present: debug.gta4.hitch (0 =
// off), debug.gta4.hitch_ms (threshold, default 40), debug.gta4.pipe_keys.

namespace {
std::atomic<bool> g_hitch_on{true};
std::atomic<bool> g_hitch_keys{false};
std::array<std::atomic<uint64_t>, quest_hitch::kCtrCount> g_hitch_c{};
std::array<std::atomic<uint64_t>, quest_hitch::kMxCount> g_hitch_mx{};
std::atomic<bool> g_hitch_cs{false}, g_hitch_car{false};
// fixz F2: the thread of the latest title Present (gettid; 0 = none yet). HitchWaitAdd counts a wait as the render
// thread's only on this thread (quest_hitch::RouteWait).
std::atomic<uint64_t> g_hitch_present_tid{0};
inline uint64_t HitchTid() { return uint64_t(gettid()); }
thread_local bool t_hitch_recorder = false;  // ThreadRole("recorder") ran on this thread
quest_hitch::KeyLimiter g_hitch_key_limit;   // (under g_hitch_key_mutex)
std::mutex g_hitch_key_mutex;
// The startup cache lines fire in the launch burst, which logd can drop: kept and repeated once a minute with the
// summary (under g_hitch_note_mutex).
std::mutex g_hitch_note_mutex;
std::string g_hitch_note_start, g_hitch_note_recipes;

// ThreadRole (quest_xr.cpp) calls it with every role it applies: the recorder thread marks itself once.
inline void HitchNoteRole(const char* role) {
  if (!t_hitch_recorder && role && role[0] == 'r' && std::strcmp(role, "recorder") == 0) t_hitch_recorder = true;
}

// CUTSWEEP (xr_hitch_logic.h SceneTag; quest/vr/gta4_vr_sweep.cpp): the scene tag of the moment, written by the game
// thread (HitchSceneTag), read at the title Present and on the XR thread. seq 0 (every player's game) = no
// scene: the Present and XR paths then do one relaxed load each.
std::atomic<uint32_t> g_tag_seq{0}, g_tag_pass{0}, g_tag_phase{0}, g_tag_flags{0};
std::atomic<int32_t> g_tag_idx{-1}, g_tag_ct{-1}, g_tag_sec{-1};
std::mutex g_tag_name_mutex;
std::string g_tag_name;  // (under g_tag_name_mutex) the scene name of g_tag_seq
uint32_t g_tag_name_seq = 0;  // (under g_tag_name_mutex)
quest_hitch::SceneTag LoadSceneTag() {
  quest_hitch::SceneTag t;
  t.seq = g_tag_seq.load(std::memory_order_acquire);
  if (!t.seq) return t;
  t.idx = g_tag_idx.load(std::memory_order_relaxed);
  t.pass = g_tag_pass.load(std::memory_order_relaxed);
  t.phase = g_tag_phase.load(std::memory_order_relaxed);
  t.ct_ms = g_tag_ct.load(std::memory_order_relaxed);
  t.sec = g_tag_sec.load(std::memory_order_relaxed);
  const uint32_t fl = g_tag_flags.load(std::memory_order_relaxed);
  t.scr = (fl & 1u) != 0;
  t.ld = (fl & 2u) != 0;
  return t;
}
std::string SceneTagName(uint32_t seq) {
  std::lock_guard<std::mutex> lock(g_tag_name_mutex);
  return g_tag_name_seq == seq ? g_tag_name : std::string();
}
// The sweep's skip pulse (SweepPadPulse): buttons OR-ed into ReadPad's pad until the deadline. until 0 = none.
std::atomic<uint32_t> g_sweep_pad_buttons{0};
std::atomic<int64_t> g_sweep_pad_until_ms{0};
inline int64_t SweepSteadyMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
// ReadPad: the pulse's buttons now (0 = none; one relaxed load while no pulse was ever sent).
inline uint16_t SweepPadButtons() {
  const int64_t until = g_sweep_pad_until_ms.load(std::memory_order_relaxed);
  if (!until) return 0;
  if (SweepSteadyMs() >= until) {
    g_sweep_pad_until_ms.store(0, std::memory_order_relaxed);
    return 0;
  }
  return uint16_t(g_sweep_pad_buttons.load(std::memory_order_relaxed));
}
}  // namespace

void HitchSceneTag(const quest_hitch::SceneTag& tag, const char* name) {
  // the name only when the seq changes (the per-frame calls take no lock)
  if (tag.seq && name && tag.seq != g_tag_seq.load(std::memory_order_relaxed)) {
    std::lock_guard<std::mutex> lock(g_tag_name_mutex);
    if (g_tag_name_seq != tag.seq) {
      g_tag_name_seq = tag.seq;
      g_tag_name = name;
    }
  }
  g_tag_idx.store(tag.idx, std::memory_order_relaxed);
  g_tag_pass.store(tag.pass, std::memory_order_relaxed);
  g_tag_phase.store(tag.phase, std::memory_order_relaxed);
  g_tag_ct.store(tag.ct_ms, std::memory_order_relaxed);
  g_tag_sec.store(tag.sec, std::memory_order_relaxed);
  g_tag_flags.store((tag.scr ? 1u : 0u) | (tag.ld ? 2u : 0u), std::memory_order_relaxed);
  g_tag_seq.store(tag.seq, std::memory_order_release);
}

void HitchXrFrame(bool new_image, bool appsw, bool theater, bool help_third) {
  // (XR thread only) acc: the play phase; cam: a LIVE pass's own camera segments (ph=cam, no line without a cam frame,
  // so every other pass prints only its ph=play line as before)
  static quest_hitch::XrSceneAcc acc, cam;
  const uint32_t seq = g_tag_seq.load(std::memory_order_relaxed);
  if (!seq && !acc.seq) return;  // (every player's game: one relaxed load)
  const int64_t now = int64_t(HitchNowUs());
  // Only the play phase is counted (XrSceneAcc)
  const uint32_t ph = g_tag_phase.load(std::memory_order_relaxed);
  const bool play = ph == quest_hitch::kPhPlay, cam_on = ph == quest_hitch::kPhCam;
  // Evidence for the third layer in a live tutorial. Never infer its
  // presence from the menu setting or help text alone.
  static int64_t last_help_us = 0;
  if (seq && help_third && now - last_help_us >= 250000) {
    last_help_us = now;
    __android_log_write(ANDROID_LOG_WARN, kTag, "XR sweep layers=3 help=1");
  }
  if (seq == acc.seq) {
    acc.OnXr(new_image, appsw, theater, play, now);
    cam.OnXr(new_image, appsw, theater, cam_on, now);
    return;
  }
  if (acc.seq) {
    for (const quest_hitch::XrSceneAcc* a : {&acc, &cam}) {
      const std::string line = a->Line();
      if (!line.empty()) __android_log_write(ANDROID_LOG_WARN, kTag, line.c_str());
    }
  }
  acc = quest_hitch::XrSceneAcc{};
  cam = quest_hitch::XrSceneAcc{};
  if (seq) {
    const int32_t idx = g_tag_idx.load(std::memory_order_relaxed);
    const uint32_t pass = g_tag_pass.load(std::memory_order_relaxed);
    acc.Open(seq, idx, pass, now);
    cam.Open(seq, idx, pass, now, quest_hitch::kPhCam);
    acc.OnXr(new_image, appsw, theater, play, now);
    cam.OnXr(new_image, appsw, theater, cam_on, now);
  }
}

void SweepPadPulse(uint16_t buttons, uint32_t ms) {
  g_sweep_pad_buttons.store(buttons, std::memory_order_relaxed);
  g_sweep_pad_until_ms.store(buttons && ms ? SweepSteadyMs() + int64_t(ms) : 0, std::memory_order_relaxed);
}

bool HitchOn() { return g_hitch_on.load(std::memory_order_relaxed); }

void HitchAdd(uint32_t ctr, uint64_t n) {
  if (!g_hitch_on.load(std::memory_order_relaxed) || ctr >= quest_hitch::kCtrCount || !n) return;
  g_hitch_c[ctr].fetch_add(n, std::memory_order_relaxed);
}

void HitchMax(uint32_t mx, uint64_t v) {
  if (!g_hitch_on.load(std::memory_order_relaxed) || mx >= quest_hitch::kMxCount) return;
  auto& a = g_hitch_mx[mx];
  uint64_t cur = a.load(std::memory_order_relaxed);
  while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {
  }
}

void HitchWaitAdd(uint32_t n_ctr, uint32_t us_ctr, uint64_t us) {
  if (!g_hitch_on.load(std::memory_order_relaxed)) return;
  quest_hitch::RouteWait(g_hitch_present_tid.load(std::memory_order_relaxed), HitchTid(), &n_ctr, &us_ctr);
  HitchAdd(n_ctr, 1);
  HitchAdd(us_ctr, us);
}

void HitchPipeCreate(uint64_t us) {
  using namespace quest_hitch;
  if (!g_hitch_on.load(std::memory_order_relaxed)) return;
  if (t_hitch_recorder) {
    HitchAdd(kPipeRecN, 1);
    HitchAdd(kPipeRecUs, us);
  } else {
    HitchAdd(kPipeBgN, 1);
    HitchAdd(kPipeBgUs, us);
  }
  if (us > kColdUs) HitchAdd(kPipeColdN, 1);
  HitchMax(kMaxPipeUs, us);
}

bool HitchPipeKeysOn() {
  return g_hitch_on.load(std::memory_order_relaxed) && g_hitch_keys.load(std::memory_order_relaxed);
}

void HitchPipeKey(const char* src, uint64_t vs_hash, uint64_t ps_hash, uint64_t us) {
  if (!HitchPipeKeysOn() || us <= quest_hitch::kColdUs) return;
  {
    std::lock_guard<std::mutex> lock(g_hitch_key_mutex);
    if (!g_hitch_key_limit.Allow(int64_t(HitchNowUs()))) return;
  }
  QLOG(ANDROID_LOG_WARN, "hitch pipe-key src=%s vs=%016llx ps=%016llx ms=%.1f thread=%s", src ? src : "?",
       (unsigned long long)vs_hash, (unsigned long long)ps_hash, double(us) / 1000.0,
       t_hitch_recorder ? "recorder" : "other");
}

void HitchCamFrame(bool cutscene, bool in_car) {
  // Only the thread producing the actual camera can shorten a poll.
  const bool active = cutscene && quest_sw_distance::percent.load(std::memory_order_relaxed) != 0;
  {
    namespace f = quest_frame_event;
    if ((f::ready || f::timed || f::failed) && HitchPipeKeysOn()) {
      QLOG(ANDROID_LOG_WARN, "camera job wait ready=%u timed=%u failed=%u elapsed_ms=%u",
           f::ready, f::timed, f::failed, f::elapsed);
    }
    f::camera_ms = active ? f::MonoMs() : 0;
    f::ready = f::timed = f::failed = f::elapsed = 0;
  }
  static thread_local bool tracking = false;
  if (!g_hitch_on.load(std::memory_order_relaxed)) {
    if (tracking) {
      tracking = false;
      rex::thread::QuestAccountUpdateWaits(false);
    }
    quest_frame_event::gate_ns = 0;
    return;
  }
  static uint64_t last_us = 0;  // (camera hook thread only)
  static thread_local uint64_t last_cpu_us = 0;  // STEADY: the update thread's CPU clock (per thread)
  const uint64_t now = HitchNowUs();
  const uint64_t cpu = HitchThreadCpuUs();
  const uint64_t d = last_us && now > last_us ? now - last_us : 0;
  const uint64_t dc = last_cpu_us && cpu > last_cpu_us ? cpu - last_cpu_us : 0;
  last_us = now;
  last_cpu_us = cpu;
  // Account on the camera thread only. Never charge a title wait or an
  // unrelated thread's host work to the update interval.
  static thread_local rex::thread::WaitAccounting prev_wait{};
  static thread_local uint64_t last_event_us = 0;
  const bool track = cutscene && HitchPipeKeysOn();
  const auto gate_us = quest_frame_event::gate_ns / 1000;
  quest_frame_event::gate_ns = 0;
  if (tracking || track) {
    const auto& w = rex::thread::ThisThreadWaitAccounting();
    if (track && tracking && d >= 45000 && d < quest_hitch::kPauseUs) {
      auto ms = [&](int i) { return (w.ns[i] - prev_wait.ns[i]) / 1e6; };
      QLOG(ANDROID_LOG_WARN, "update pause wall=%.2f cpu=%.2f pace=%.2f wait=%.2f signal=%.2f multi=%.2f sleep=%.2f alert=%.2f calls=%u/%u/%u/%u/%u",
           d/1000., dc/1000., gate_us/1000., ms(0), ms(1), ms(2), ms(3), ms(4),
           w.calls[0]-prev_wait.calls[0], w.calls[1]-prev_wait.calls[1], w.calls[2]-prev_wait.calls[2],
           w.calls[3]-prev_wait.calls[3], w.calls[4]-prev_wait.calls[4]);
    }
    prev_wait = w;
    if (tracking != track) {
      tracking = track;
      rex::thread::QuestAccountUpdateWaits(track);
    }
  }
  if (now - last_event_us > 5000000 && HitchPipeKeysOn()) {
    last_event_us = now;
    QLOG(ANDROID_LOG_WARN, "guest wake total=%u changed=%u fallback=%u",
         quest_frame_event::attempts.load(), quest_frame_event::notified.load(), quest_frame_event::fallback.load());
  }
  g_hitch_cs.store(cutscene, std::memory_order_relaxed);
  g_hitch_car.store(in_car, std::memory_order_relaxed);
  if (d && d < quest_hitch::kPauseUs) {
    HitchAdd(quest_hitch::kCamN, 1);
    HitchMax(quest_hitch::kMaxCamUs, d);
    HitchAdd(quest_hitch::kCamWallUs, d);
    HitchAdd(quest_hitch::kUpdCpuUs, std::min(dc, d));  // (a thread switch of the hook: never more than the wall)
  }
}

void HitchNote(const char* text) {
  if (!text) return;
  if (std::strncmp(text, "cache start", 11) == 0 || std::strncmp(text, "cache recipes", 13) == 0) {
    std::lock_guard<std::mutex> lock(g_hitch_note_mutex);
    (text[6] == 's' ? g_hitch_note_start : g_hitch_note_recipes) = text;
  }
  // (the startup lines of the cache / precompile always, quest_hitch::AlwaysNote)
  if (!g_hitch_on.load(std::memory_order_relaxed) && !quest_hitch::AlwaysNote(text)) return;
  QLOG(ANDROID_LOG_WARN, "hitch %s", text);
}

void HitchPresent() {
  using namespace quest_hitch;
  // (title render thread only: plain statics)
  static Probe probe;
  static uint64_t last_us = 0, next_prop_us = 0, frame = 0;
  static bool was_on = true;
  const uint64_t now = HitchNowUs();
  if (now >= next_prop_us) {
    next_prop_us = now + 1000000;
    char text[PROP_VALUE_MAX] = {};
    const int len = __system_property_get("debug.gta4.hitch", text);
    const bool on = OnFromProp(len, text);
    char thr[PROP_VALUE_MAX] = {};
    const int thr_len = __system_property_get("debug.gta4.hitch_ms", thr);
    const uint64_t thr_us = ThrFromProp(thr_len, thr) * 1000;
    char keys[PROP_VALUE_MAX] = {};
    const int keys_len = __system_property_get("debug.gta4.pipe_keys", keys);
    g_hitch_keys.store(keys_len == 1 && keys[0] == '1', std::memory_order_relaxed);
    if (thr_us != probe.Thr()) {
      probe.SetThr(thr_us);
      probe.ResetWindow(int64_t(now));
    }
    if (on != was_on) {
      was_on = on;
      g_hitch_on.store(on, std::memory_order_relaxed);
      last_us = 0;  // a fresh start after a switch
      probe.Break();
      probe.ResetWindow(int64_t(now));
      QLOG(ANDROID_LOG_WARN, "hitch probe %s (debug.gta4.hitch), thr %llu ms", on ? "ON" : "OFF",
           (unsigned long long)(thr_us / 1000));
    }
  }
  if (!g_hitch_on.load(std::memory_order_relaxed)) return;
  // STEADY: the title render thread's CPU since its previous Present. (fixz F2) One state with the caller's thread id:
  // the Present may come from the main or the worker caller; a frame whose Present thread differs from the previous
  // one gets no CPU delta (marked kTitleCpuSkipN) instead of a stale multi-frame one. The thread id is also the render
  // thread HitchWaitAdd attributes the title waits to.
  static PresentCpu present_cpu;
  const uint64_t tid = HitchTid();
  g_hitch_present_tid.store(tid, std::memory_order_relaxed);
  uint64_t dc = 0;
  const bool cpu_ok = present_cpu.Cut(tid, HitchThreadCpuUs(), &dc);
  // cut the frame: every counter since the previous Present
  Frame f;
  for (uint32_t i = 0; i < kCtrCount; ++i) f.c[i] = g_hitch_c[i].exchange(0, std::memory_order_relaxed);
  for (uint32_t i = 0; i < kMxCount; ++i) f.m[i] = g_hitch_mx[i].exchange(0, std::memory_order_relaxed);
  const uint64_t d = last_us && now > last_us ? now - last_us : 0;
  last_us = now;
  // CUTSWEEP: the scene tag (seq 0 = no sweep scene: one acquire load, nothing else). A tag change closes the open
  // scene phase (its "hitch scene" line) before anything else, also across a pause gap.
  // SceneAccSet: a LIVE pass's play and cam phases keep one accumulator each for the pass.
  static SceneAccSet scenes;
  static Frame scene_prev;
  static bool scene_have_prev = false;
  const SceneTag tag = LoadSceneTag();
  if ((tag.seq || scenes.AnyOpen()) && !scenes.Matches(tag)) [[unlikely]] {
    std::vector<std::string> lines;
    if (scenes.Retag(tag, tag.seq ? SceneTagName(tag.seq) : std::string(), int64_t(now), &lines))
      scene_have_prev = false;
    for (const std::string& line : lines) __android_log_write(ANDROID_LOG_WARN, kTag, line.c_str());
  }
  if (!d || d > kPauseUs) {  // the first Present after a start / switch, or a pause: not a frame
    probe.Break();
    scene_have_prev = false;
    return;
  }
  f.index = ++frame;
  f.pres_us = d;
  FinishPresentFrame(f, cpu_ok, dc);  // fixz F2: rnd CPU (or skipped) and the waits, clamped to the interval
  f.cutscene = g_hitch_cs.load(std::memory_order_relaxed);
  f.car = g_hitch_car.load(std::memory_order_relaxed);
  f.cls = g_tdg_cls.load(std::memory_order_relaxed);
  const Probe::Verdict v = probe.OnFrame(f, int64_t(now));
  if (v.print) {
    std::string line =
        HitchLine(v.span, v.span_frames, v.prev_pres_us, TdgReadKgslBusy(), probe.Thr(), quest_tdg::ClsName(f.cls));
    line += CpuSuffix(f);  // STEADY: this frame's thread CPU / waits (not the span)
    if (tag.seq) [[unlikely]] line += SceneSuffix(tag);
    __android_log_write(ANDROID_LOG_WARN, kTag, line.c_str());
  }
  if (SceneAcc* scene = scenes.Current(); scene && scene->IsOpen()) [[unlikely]] {
    scene->OnFrame(f, scene_have_prev ? &scene_prev : nullptr, tag.ld, tag.ct_ms, tag.sec, v.hitch && !v.print);
    scene_prev = f;
    scene_have_prev = true;
  }
  if (probe.SummaryDue(int64_t(now))) {
    const std::string sum = probe.TakeSummary(int64_t(now));
    if (!sum.empty()) __android_log_write(ANDROID_LOG_WARN, kTag, sum.c_str());
    static uint32_t summaries = 0;
    if (summaries++ % 12 == 0) {  // the first summary, then once a minute
      std::lock_guard<std::mutex> lock(g_hitch_note_mutex);
      if (!g_hitch_note_start.empty()) QLOG(ANDROID_LOG_WARN, "hitch (repeat) %s", g_hitch_note_start.c_str());
      if (!g_hitch_note_recipes.empty()) QLOG(ANDROID_LOG_WARN, "hitch (repeat) %s", g_hitch_note_recipes.c_str());
    }
  }
}

// The host file reads (rex::filesystem DiscImageFile / HostPathFile ReadSync): weak references there, so the
// filesystem library has no link dependency on quest_xr. begin: 0 while off (no clock read at the end either).
extern "C" QUEST_XR_EXPORT uint64_t quest_hitch_io_begin() {
  return g_hitch_on.load(std::memory_order_relaxed) ? HitchNowUs() : 0;
}
extern "C" QUEST_XR_EXPORT void quest_hitch_io_end(uint64_t begin_us, uint64_t bytes) {
  if (!begin_us) return;
  const uint64_t now = HitchNowUs();
  HitchAdd(quest_hitch::kIoN, 1);
  HitchAdd(quest_hitch::kIoBytes, bytes);
  HitchAdd(quest_hitch::kIoUs, now > begin_us ? now - begin_us : 0);
}
