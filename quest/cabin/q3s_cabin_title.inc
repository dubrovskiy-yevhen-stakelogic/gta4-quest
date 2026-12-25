// Q3S CABIN (quest/cabin/q3s_cabin_logic.h): the title side. Included by gta4_native_hooks.cpp inside its Android
// block, after quest/hiz/hiz_title.inc (it uses that file's HizFrameKey and gta4_native_hooks.cpp's LoadU8 / LoadU16
// / LoadU32 / LoadF32 / StoreU16 / StoreU32).
//
// Property debug.gta4.q3s_cabin (read about once a second at Present): 1 or 2 = census (measurement only: the guest
// runs every command exactly as before, no guest memory is written, no draw is dropped or moved), 3 = census + the
// own vehicle's G command dropped (diagnostic, wrong picture), 4 / 5 = census + the own vehicle's depth pre-pass,
// 6 / 7 = its two diagnostics (the second half of this file), anything else = off. On: one Q3SCABIN line every ~5 s
// (a second "Q3SCABIN prepass" line in modes 4 - 7, and "Q3SCABIN crumb" lines around the first few doubled builds
// and pairs after a mode change), logcat tag GTA4Stereo.
// Off: see quest/cabin/q3s_cabin_exec.h (one relaxed load per executed list and per G-buffer phase build, a
// thread-local test per draw / frag / ped command / list walk, a clock read per Present).

namespace {

struct Q3sCabinMem {
  uint8_t* base;
  uint8_t U8(uint32_t a) const { return LoadU8(base, a); }
  uint16_t U16(uint32_t a) const { return LoadU16(base, a); }
  uint32_t U32(uint32_t a) const { return LoadU32(base, a); }
  float F32(uint32_t a) const { return LoadF32(base, a); }
};

std::mutex g_q3s_cabin_mutex;
quest_q3s_cabin::Window g_q3s_cabin_window;  // (under the mutex; touched only while the census is on)

struct Q3sCabinThread {  // the render thread's frame
  uint32_t key = 0;
  bool open = false, vehicle = false;
  uint8_t cls = quest_q3s_cabin::kWorld;  // the class of the command executing now
  bool model = false, cmd_first = false;
  quest_q3s_cabin::OrderFrame frame;
};
thread_local Q3sCabinThread t_q3s_cabin;

// The DIP hook (sub_82A3E348) while quest_q3s_cabin::t_g_scope: one phase-31 draw, in issue order. The draws of a
// pre-pass copy (t_pass 1) are not part of the census: it counts the picture's draws, as in modes 1 - 3.
void Q3sCabinDip(uint8_t* base, uint32_t indices) {
  if (!quest_q3s_cabin::g_mode.load(std::memory_order_relaxed)) return;
  if (quest_q3s_cabin::t_pass == 1) [[unlikely]] return;
  Q3sCabinThread& t = t_q3s_cabin;
  const uint32_t key = HizFrameKey(base);
  if (!t.open || key != t.key) {  // the first G draw of a new frame closes the previous one
    if (t.open) {
      std::lock_guard lock(g_q3s_cabin_mutex);
      g_q3s_cabin_window.Add(t.frame, t.vehicle);
    }
    t.frame = {};
    t.key = key;
    t.open = true;
    t.vehicle = gta4_vr_carshadow::g_own_vehicle.Get() != 0;
  }
  t.frame.Draw(quest_q3s_cabin::Cls(t.cls), indices, t.model, t.cmd_first);
  t.cmd_first = false;
}

// Around one draw-command executor (frag / ped / player) while quest_q3s_cabin::t_g_scope: its draws' class.
class Q3sCabinCmd {
 public:
  Q3sCabinCmd(quest_q3s_cabin::Cls cls, bool model) : cls_(t_q3s_cabin.cls), model_(t_q3s_cabin.model) {
    t_q3s_cabin.cls = cls, t_q3s_cabin.model = model, t_q3s_cabin.cmd_first = true;
  }
  ~Q3sCabinCmd() { t_q3s_cabin.cls = cls_, t_q3s_cabin.model = model_, t_q3s_cabin.cmd_first = false; }
  Q3sCabinCmd(const Q3sCabinCmd&) = delete;
  Q3sCabinCmd& operator=(const Q3sCabinCmd&) = delete;

 private:
  uint8_t cls_;
  bool model_;
};

// A CDrawFragDC (the executor sub_821BFCA8's r3): own / frag, and whether its model is the own vehicle's model.
quest_q3s_cabin::Cls Q3sCabinFragCls(uint8_t* base, uint32_t command, bool* model) {
  return quest_q3s_cabin::FragCls(Q3sCabinMem{base}, command, gta4_vr_carshadow::g_own_vehicle.Get(), model);
}

// The G-buffer content builder hook (sub_8267D528, title main thread) while the census is on, before the guest call.
void Q3sCabinList(uint8_t* base, uint32_t phase) {
  const uint32_t own = gta4_vr_carshadow::g_own_vehicle.Get();
  const quest_q3s_cabin::ListFrame f = quest_q3s_cabin::ScanList(Q3sCabinMem{base}, phase, own);
  std::lock_guard lock(g_q3s_cabin_mutex);
  g_q3s_cabin_window.Add(f, own != 0);
}

// ================================ modes 4 / 5: the own vehicle's depth pre-pass ================================
// (the design, the exactness argument and the pure logic: quest/cabin/q3s_cabin_logic.h, the block of the same name)

quest_q3s_cabin::PairTable g_q3s_cabin_pairs;   // (under g_q3s_cabin_mutex)
quest_q3s_cabin::PrepassWindow g_q3s_cabin_pp;  // (under g_q3s_cabin_mutex)
std::atomic<uint32_t> g_q3s_cabin_serial{0};    // G-buffer builds that tried a pair

// Breadcrumbs: the first few doubled builds (main thread) and executed pairs (render thread) after a mode change
// log each step BEFORE it runs, so that a crash names the step it died in. Each budget is one relaxed load once spent.
constexpr int32_t kQ3sCabinCrumbs = 3;
std::atomic<int32_t> g_q3s_cabin_crumb_build{kQ3sCabinCrumbs}, g_q3s_cabin_crumb_exec{kQ3sCabinCrumbs};
bool Q3sCabinCrumbTake(std::atomic<int32_t>& budget) {
  if (budget.load(std::memory_order_relaxed) <= 0) [[likely]] return false;
  return budget.fetch_sub(1, std::memory_order_relaxed) > 0;
}
#define Q3SCABIN_CRUMB(...) __android_log_print(ANDROID_LOG_WARN, "GTA4Stereo", "Q3SCABIN crumb " __VA_ARGS__)

// --- BUILD (title main thread)
struct Q3sCabinBuild {
  uint32_t phase = 0;
  bool armed = false;  // inside the G-buffer content builder, the pass-0 walk not seen yet
};
thread_local Q3sCabinBuild t_q3s_cabin_build;

// Around the guest G-buffer content builder (the sub_8267D528 hook). Off: one relaxed load.
class Q3sCabinBuildScope {
 public:
  explicit Q3sCabinBuildScope(uint32_t phase) {
    if (!quest_q3s_cabin::IsDoubled(quest_q3s_cabin::g_mode.load(std::memory_order_relaxed))) [[likely]] return;
    on_ = true;
    saved_ = t_q3s_cabin_build;
    t_q3s_cabin_build = {phase, true};
  }
  ~Q3sCabinBuildScope() {
    if (on_) t_q3s_cabin_build = saved_;
  }
  Q3sCabinBuildScope(const Q3sCabinBuildScope&) = delete;
  Q3sCabinBuildScope& operator=(const Q3sCabinBuildScope&) = delete;

 private:
  bool on_ = false;
  Q3sCabinBuild saved_;
};

// The render list's pass walk (the sub_821DAC40 hook: r3 list, r4 pass, r5 bucket) while t_q3s_cabin_build.armed.
// The first pass-0 / bucket-0 walk of the build: when the own vehicle is its entry 0, the walk runs once with the
// pass's count set to 1 - the TITLE builds the vehicle's commands a first time - and then whole. Both runs are the
// title's own code on its own data; the only guest write is that u16, put back before anything else runs.
// Whatever the scan of the two ranges says afterwards, no command is touched: the result is only a host-side record
// (a pair, or "this copy is a duplicate, do not execute it").
void Q3sCabinWalk(PPCContext& ctx, uint8_t* base) {
  namespace qc = quest_q3s_cabin;
  Q3sCabinBuild& b = t_q3s_cabin_build;
  if (ctx.r4.u32 != 0 || ctx.r5.u32 != 0) {
    __imp__sub_821DAC40(ctx, base);
    return;
  }
  b.armed = false;  // one attempt per build
  const Q3sCabinMem m{base};
  const uint32_t own = gta4_vr_carshadow::g_own_vehicle.Get();
  const qc::WalkPlan plan = qc::PlanWalk(m, b.phase, ctx.r3.u32, own);
  if (plan.refuse != qc::kGo) {
    {
      std::lock_guard lock(g_q3s_cabin_mutex);
      g_q3s_cabin_pp.AddRefuse(plan.refuse);
    }
    __imp__sub_821DAC40(ctx, base);
    return;
  }
  const uint32_t sel0 = plan.sel, c0 = plan.cursor;
  const bool crumb = Q3sCabinCrumbTake(g_q3s_cabin_crumb_build);
  if (crumb) [[unlikely]]
    Q3SCABIN_CRUMB("build: truncated walk begins list=%u count=%u own=%08X cursor=%u/%X", ctx.r3.u32, plan.count,
                   own, sel0, c0);
  uint16_t left = 1;
  {
    const PPCContext saved = ctx;  // (the walk's arguments are r3 - r6; non-volatile registers are host locals)
    StoreU16(base, plan.count_at, 1);
    __imp__sub_821DAC40(ctx, base);
    left = LoadU16(base, plan.count_at);
    StoreU16(base, plan.count_at, qc::RestoredCount(plan.count, left));
    ctx = saved;
  }
  const uint32_t sel1 = LoadU32(base, qc::kArena + qc::kArenaSel), c1 = LoadU32(base, qc::kArena + qc::kArenaCur);
  if (crumb) [[unlikely]]
    Q3SCABIN_CRUMB("build: truncated walk done cursor=%u/%X left=%u, whole walk begins", sel1, c1, left);
  __imp__sub_821DAC40(ctx, base);
  const uint32_t sel2 = LoadU32(base, qc::kArena + qc::kArenaSel), c2 = LoadU32(base, qc::kArena + qc::kArenaCur);
  const uint32_t page = sel0 < 2 && sel0 == sel1 && sel1 == sel2 ? LoadU32(base, qc::kArena + sel0 * 4) : 0;
  const qc::Pairing pair = qc::PairWalk(m, page, c0, c1, c2, own);
  if (crumb) [[unlikely]] {
    Q3SCABIN_CRUMB("build: whole walk done cursor=%u/%X page=%08X -> %s pre=%08X main=%08X pre_cmds=%u dups=%u "
                   "twin_at=%s:%u a=%08X b=%08X",
                   sel2, c2, page, qc::kRefuseName[pair.refuse], pair.pre, pair.main, pair.pre_cmds, pair.dups,
                   qc::kTwinStageName[pair.twin.stage], pair.twin.at, pair.twin.a, pair.twin.b);
    // the commands themselves (vtable:size): the truncated walk's, and the start of the whole walk's
    Q3SCABIN_CRUMB("build: cmds first=[%s] second=[%s]", qc::ListCommands(m, page, c0, c1, 12).c_str(),
                   qc::ListCommands(m, page, c1, c2, 8).c_str());
  }
  const uint32_t serial = g_q3s_cabin_serial.fetch_add(1, std::memory_order_relaxed) + 1;
  std::lock_guard lock(g_q3s_cabin_mutex);
  g_q3s_cabin_pp.AddBuild(pair);
  if (left != 1) ++g_q3s_cabin_pp.recount;
  g_q3s_cabin_pairs.Push(m, pair, serial);  // a verified pair, or the first run's own commands as duplicates
}

// --- EXECUTE (title render thread)
thread_local quest_q3s_cabin::ExecTrack t_q3s_cabin_track;
thread_local quest_q3s_cabin::ExecCount t_q3s_cabin_count;  // this command's counts (flushed by Q3sCabinPass)
thread_local bool t_q3s_cabin_crumb = false;                // the pair in flight logs breadcrumbs

// The frag executor hook, an own command in the G scope: does the pre-pass handle it? (Also true after a switch-off
// while a pre-pass waits for its main command, so that command still gets its role.)
bool Q3sCabinPassWanted() {
  return quest_q3s_cabin::IsDoubled(quest_q3s_cabin::g_mode.load(std::memory_order_relaxed)) ||
         t_q3s_cabin_track.expect != 0;
}

// Around one own command's single execution (modes 4 / 5): its role from the pair table, t_pass for its draws.
class Q3sCabinPass {
 public:
  Q3sCabinPass(uint8_t* base, uint32_t command) {
    namespace qc = quest_q3s_cabin;
    qc::ExecTrack& t = t_q3s_cabin_track;
    t_q3s_cabin_count = {};
    qc::Pair pair;
    bool have = false;
    if (command != t.expect) {
      std::lock_guard lock(g_q3s_cabin_mutex);
      have = g_q3s_cabin_pairs.Take(command, g_q3s_cabin_serial.load(std::memory_order_relaxed), &pair);
    }
    const qc::Role role = t.RoleOf(Q3sCabinMem{base}, command, HizFrameKey(base), have, pair, t_q3s_cabin_count);
    act_ = qc::ActOf(role, qc::g_mode.load(std::memory_order_relaxed));  // (the diagnostic modes 6 / 7)
    quest_q3s_cabin::t_pass = act_ == qc::kRoleSkip ? uint8_t(0) : act_;
    // breadcrumbs: a pair's two commands (the budget is taken at the pre copy, the main copy follows it)
    if (role == qc::kRolePre) crumb_ = t_q3s_cabin_crumb = Q3sCabinCrumbTake(g_q3s_cabin_crumb_exec);
    else if (role == qc::kRoleMain) crumb_ = t_q3s_cabin_crumb, t_q3s_cabin_crumb = false;
    if (crumb_) [[unlikely]]
      Q3SCABIN_CRUMB("exec: %s copy %08X begins act=%u (0 as recorded, 1 colour-less, 2 main, 3 not executed)",
                     role == qc::kRolePre ? "pre" : "main", command, unsigned(act_));
  }
  bool skip() const { return act_ == quest_q3s_cabin::kRoleSkip; }  // not executed (a duplicate; mode 6's pre copy)
  ~Q3sCabinPass() {
    quest_q3s_cabin::t_pass = 0;
    if (act_ == quest_q3s_cabin::kRoleMain) t_q3s_cabin_track.MainEnd(t_q3s_cabin_count);
    if (crumb_) [[unlikely]]
      Q3SCABIN_CRUMB("exec: copy done draws pre=%u drop=%u main=%u refit=%u", t_q3s_cabin_count.d_pre,
                     t_q3s_cabin_count.d_drop, t_q3s_cabin_count.d_main, t_q3s_cabin_count.d_refit);
    std::lock_guard lock(g_q3s_cabin_mutex);
    g_q3s_cabin_pp.x.Add(t_q3s_cabin_count);
  }
  Q3sCabinPass(const Q3sCabinPass&) = delete;
  Q3sCabinPass& operator=(const Q3sCabinPass&) = delete;

 private:
  uint8_t act_ = 0;
  bool crumb_ = false;
};

// --- PER DRAW (the DIP hook, sub_82A3E348). Pass 1: a pre-passable draw goes out with the colour write mask 0 (the
// device word is restored on scope exit, with the dirty bit the guest setter raises, so what follows sees the title's
// own state); any other draw is dropped before the hook consumes anything (drop()). Pass 2: mode 5 only - the strict
// depth test of a pre-passed draw in its -or-equal form.
class Q3sCabinPassGuard {
 public:
  // indices / start / base_vertex: the draw's r7 / r6 / r5 (its identity inside the command)
  Q3sCabinPassGuard(uint8_t* base, uint32_t device, uint32_t indices, uint32_t start, uint32_t base_vertex) {
    if (!quest_q3s_cabin::t_pass) [[likely]] return;
    Begin(base, device, quest_q3s_cabin::DrawSig(indices, start, base_vertex));
  }
  ~Q3sCabinPassGuard() {
    if (what_ == 1) {
      StoreU32(base_, device_ + quest_q3s_cabin::kDevColorWriteOff, word_);
      Dirty(quest_q3s_cabin::kDevDirtyHiOff, quest_q3s_cabin::kDirtyColorWriteHi);
    } else if (what_ == 2) {
      StoreU32(base_, device_ + quest_q3s_cabin::kDevDepthStencilOff, word_);
      Dirty(quest_q3s_cabin::kDevDirtyLoOff, quest_q3s_cabin::kDirtyDepthStencilLo);
    }
  }
  bool drop() const { return drop_; }
  Q3sCabinPassGuard(const Q3sCabinPassGuard&) = delete;
  Q3sCabinPassGuard& operator=(const Q3sCabinPassGuard&) = delete;

 private:
  void Begin(uint8_t* base, uint32_t device, uint32_t sig) {
    namespace qc = quest_q3s_cabin;
    base_ = base;
    device_ = device;
    const uint32_t mode = qc::g_mode.load(std::memory_order_relaxed);
    qc::DrawWords w;
    w.depth = LoadU32(base, device + qc::kDevDepthStencilOff);
    if (qc::t_pass == 1) {
      w.color = LoadU32(base, device + qc::kDevColorWriteOff);
      w.depth_enable = LoadU32(base, device + qc::kDevDepthEnableOff);
      w.stencil_enable = LoadU32(base, device + qc::kDevStencilEnableOff);
      for (uint32_t i = 0; i < 4; ++i) w.blend[i] = LoadU32(base, device + qc::kDevBlendOff[i]);
      if (!t_q3s_cabin_track.PreDraw(w, mode, sig, t_q3s_cabin_count)) {
        drop_ = true;
        return;
      }
      word_ = w.color;
      what_ = 1;
      StoreU32(base, device + qc::kDevColorWriteOff, w.color & 0xFFFF0000u);
      Dirty(qc::kDevDirtyHiOff, qc::kDirtyColorWriteHi);
    } else {
      const uint32_t word = t_q3s_cabin_track.MainDraw(w.depth, mode, sig, t_q3s_cabin_count);
      if (word == w.depth) return;
      word_ = w.depth;
      what_ = 2;
      StoreU32(base, device + qc::kDevDepthStencilOff, word);
      Dirty(qc::kDevDirtyLoOff, qc::kDirtyDepthStencilLo);
    }
  }
  void Dirty(uint32_t off, uint32_t bit) { StoreU32(base_, device_ + off, LoadU32(base_, device_ + off) | bit); }
  uint8_t* base_ = nullptr;
  uint32_t device_ = 0, word_ = 0;
  uint8_t what_ = 0;
  bool drop_ = false;
};

// A non-indexed draw (DrawPrimitive, sub_82A3DF60) / a DrawPrimitiveUP begin (sub_82A3DAB0) while t_pass == 1: the
// pre-pass copy must add depth only, so neither is captured (true = skip it at the source, the way the
// QuestSourceSkipDraw does: its dirty bits stay for the next captured command).
bool Q3sCabinPreNonIndexed() {
  ++t_q3s_cabin_count.nonidx;
  return true;
}
bool Q3sCabinPreUp() {
  ++t_q3s_cabin_count.up;
  return true;
}

// Once per Present: the property about once a second, the line(s) every ~5 s while on. True = the census is on (the
// caller keeps the executing list's phase observed: gta4::gpu_pass::quest_observe_phases).
bool Q3sCabinOnPresent() {
  static std::atomic<int64_t> next_prop_at{0}, next_line_at{0};
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  if (now >= next_prop_at.load(std::memory_order_relaxed)) {
    next_prop_at.store(now + 1000, std::memory_order_relaxed);
    char text[PROP_VALUE_MAX] = {};
    const int len = __system_property_get(quest_q3s_cabin::kProp, text);
    const uint32_t mode = quest_q3s_cabin::ParseMode(len, text);
    if (mode != quest_q3s_cabin::g_mode.load(std::memory_order_relaxed)) {
      quest_q3s_cabin::g_mode.store(mode, std::memory_order_relaxed);
      next_line_at.store(now + 5000, std::memory_order_relaxed);
      std::lock_guard lock(g_q3s_cabin_mutex);  // a fresh window; no record outlives a mode change
      g_q3s_cabin_window = {};
      g_q3s_cabin_pp = {};
      g_q3s_cabin_pairs = {};
      g_q3s_cabin_crumb_build.store(kQ3sCabinCrumbs, std::memory_order_relaxed);
      g_q3s_cabin_crumb_exec.store(kQ3sCabinCrumbs, std::memory_order_relaxed);
    }
  }
  const uint32_t mode = quest_q3s_cabin::g_mode.load(std::memory_order_relaxed);
  if (!mode) return false;
  if (now >= next_line_at.load(std::memory_order_relaxed)) {
    next_line_at.store(now + 5000, std::memory_order_relaxed);
    quest_q3s_cabin::Window w;
    quest_q3s_cabin::PrepassWindow pp;
    {
      std::lock_guard lock(g_q3s_cabin_mutex);
      w = g_q3s_cabin_window;
      g_q3s_cabin_window = {};
      pp = g_q3s_cabin_pp;
      g_q3s_cabin_pp = {};
    }
    __android_log_write(ANDROID_LOG_WARN, "GTA4Stereo", w.Line(mode).c_str());
    if (quest_q3s_cabin::IsDoubled(mode))
      __android_log_write(ANDROID_LOG_WARN, "GTA4Stereo", pp.Line(mode).c_str());
  }
  return true;
}

}  // namespace
