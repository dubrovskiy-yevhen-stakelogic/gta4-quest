// instrumentation: the renderer's side - the cvars, the recorder's latch, and the [[gnu::noinline]] noexcept callees of
// the renderer's call sites (each site is ONE unconditional call, a byte store to a global, or an existing add that
// also writes a counter: the renderer is built with -fprofile-use, and a branch at a site would change the caller's CFG
// hash, quest/xr/quest_dtrace.h). Included at the end of quest/cpu/cpu_buckets.inc (graphics_system.cpp's pinned lines
// do not move). The cross-thread state is quest/xr/xr_m61.inc (rexui), reached through quest/xr/quest_m61.h.
//
// gta4_quest_m61 (bitmask, hot reload, default 0): 1 timeline, 4 guest poll / title / sched, 8 GtaVkPlay, 16 cpu_buckets
//   deltas by class (needs gta4_quest_cpu_buckets >= 1), 32 PFT walk kinds + interval bumps + G over every carrier,
//   256 FCmd / tape counters, 512 probe (with gta4_quest_m61_probe = N). 2 / 64 / 128 are reserved (not built).
// gta4_quest_cpu_buckets_clock (hot reload, default 0): bit 1 = the recorder's cpu_buckets scopes read its thread CPU
//   clock, bit 2 = the worker's; the title's never. "GTA4CPU m61-clk" at every switch (the parser marks a rec / wrk
//   window that spans a switch "mixed"). Never an fps / timeline arm: ~0.3 us per scope read.
// With every switch 0: QuestM61RecStart reads three cvars per recorder frame, every other callee returns after one
// byte / atomic load; nothing records a Vulkan command or writes renderer state - the command stream is unchanged.
REXCVAR_DEFINE_UINT32(gta4_quest_m61, 0, "GTA IV/Graphics/Native Renderer",
                      "Instrumentation bits (GTA4CPU m61-* lines every 300 recorder frames): 1 timeline, 4 guest "
                      "poll / title / sched, 8 GtaVkPlay, 16 cpu_buckets by class, 32 PFT walk, 256 FCmd counters, "
                      "512 probe; 0 = off")
    .range(0, 1023)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_cpu_buckets_clock, 0, "GTA IV/Graphics/Native Renderer",
                      "The cpu_buckets scopes' clock: 0 wall (default), bit 1 recorder thread CPU, bit 2 worker "
                      "thread CPU (diagnostics only, never an fps arm)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m61_probe, 0, "GTA IV/Graphics/Native Renderer",
                      "probe: round trips per candidate core set (debug.gta4.m61_probe_sets); a change to a non-zero "
                      "value starts one run (needs gta4_quest_m61 bit 512)")
    .range(0, 4096)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
namespace m61r = quest_m61;
uint32_t g_m61_bits_r = 0, g_m61_probe_r = 0, g_m61_clock_r = 0;  // the recorder's latch (clock: the effective one)
uint32_t g_m61_clock_cv = 0;  // gta4_quest_cpu_buckets_clock as last read
uint32_t g_m61_clk_epoch = 0;  // gta4_quest_cpu_buckets_clock switches
// The cost of one walk clock read (QcpuNowNs, the clock WalkBegin / PftTop / WalkEnd read): (QcpuTimerNs follows
// the scope clock, which a diagnostic build may switch to the thread CPU clock).
double QuestM61WalkReadNs() {
  uint64_t sum = 0;
  for (uint32_t i = 0; i < 1000; ++i) {
    const uint64_t a = QcpuNowNs();
    sum += QcpuNowNs() - a;
  }
  return double(sum) / 1000.0;
}
// item 6: NdpPftGBegin's sampling mask (quest/ndp/ndp_live.inc; 3 = 1 carrier in 4 as before, 0 while bit 32 is on) and
// the walk kind of the current PFT walk iteration (byte stores at the walk's sites; read only while bit 32 is on).
uint32_t g_m61_g_mask = 3;
uint8_t g_m61_pft_kind = 0;
// (the draw site stores the holder flag apart: `kDraw + flag` would become a select, i.e. a new PGO hash; R5 run)
bool g_m61_pft_hold = false;
inline uint8_t QuestM61PftKind() {
  return uint8_t(g_m61_pft_kind + ((g_m61_pft_kind == m61r::kWkDraw && g_m61_pft_hold) ? 1 : 0));
}
// item 7: the sampled SDC issue time split by site (quest/sdc/sdc_memo.inc: [0] solo, [1] head run), printed on the
// sdc-solo line (always: the existing sampled add also writes here; no gate, no cost beyond two adds).
uint64_t g_m61_issue_ns[2] = {}, g_m61_issue_n[2] = {};

// ---- item 2: cpu_buckets deltas by class ----------------------------------------------------------------------------
struct M61ClsKeyDef {
  uint8_t bucket;
  bool cpu;
};
constexpr M61ClsKeyDef kM61ClsKeys[m61r::kClsKeys] = {
    {quest_cpu::kRFrame, false},   {quest_cpu::kRWait, false},     {quest_cpu::kRFinish, false},
    {quest_cpu::kRPublish, false}, {quest_cpu::kRCbSetup, false},  {quest_cpu::kRCbSetup, true},
    {quest_cpu::kRPrepTex, false}, {quest_cpu::kRPrepTex, true},   {quest_cpu::kRRecord, false},
    {quest_cpu::kRRecord, true},   {quest_cpu::kRStereoEnd, false}, {quest_cpu::kRSubmit, false},
    {quest_cpu::kRCNdp, false},    {quest_cpu::kRCNdpAf, false},   {quest_cpu::kRCIdx, false},
    {quest_cpu::kRCUp, false},     {quest_cpu::kRCDraw, false},    {quest_cpu::kRCResolve, false},
    {quest_cpu::kRCOther, false},  {quest_cpu::kRPftWalk, false}};
struct M61Cls {
  m61r::ClsWindow win;
  uint64_t prev_ns[quest_cpu::kRecCount] = {}, prev_cpu[quest_cpu::kRecCount] = {}, prev_calls[quest_cpu::kRecCount] = {};
  uint64_t base = ~uint64_t(0);
  bool primed = false;
  uint32_t clk_epoch = 0;
} g_m61_cls;
void QuestM61ClsFrame(uint8_t cls) {
  M61Cls& c = g_m61_cls;
  const QcpuRecAcc& a = g_qcpu_rec;
  if (!g_qcpu_rec_level) {  // (cpu_buckets off: nothing to split)
    c.primed = false;
    return;
  }
  if (c.win.level != g_qcpu_rec_level || c.clk_epoch != g_m61_clk_epoch) {
    if (c.win.n[0] + c.win.n[1] + c.win.n[2]) c.win.mixed = true;
    c.win.level = g_qcpu_rec_level;
    c.clk_epoch = g_m61_clk_epoch;
  }
  const bool reset = a.reads_base != c.base;  // the cpu_buckets window was reset since the previous frame
  c.base = a.reads_base;
  uint64_t vals[m61r::kClsKeys] = {};
  uint32_t have = 0;
  for (int k = 0; k < m61r::kClsKeys; ++k) {
    const uint8_t b = kM61ClsKeys[k].bucket;
    const uint64_t calls = m61r::Delta(a.calls[b], reset ? 0 : c.prev_calls[b]);
    if (calls) have |= 1u << k;
    vals[k] = kM61ClsKeys[k].cpu ? m61r::Delta(a.cpu_ns[b], reset ? 0 : c.prev_cpu[b])
                                 : m61r::Delta(a.ns[b], reset ? 0 : c.prev_ns[b]);
  }
  for (size_t b = 0; b < quest_cpu::kRecCount; ++b) {
    c.prev_ns[b] = a.ns[b];
    c.prev_cpu[b] = a.cpu_ns[b];
    c.prev_calls[b] = a.calls[b];
  }
  if (!c.primed) {  // (the first frame: the totals of the window so far, not one frame)
    c.primed = true;
    return;
  }
  c.win.Add(cls, vals, have);
}

// ---- item 6: the PFT walk -------------------------------------------------------------------------------------------
m61r::WalkAcc g_m61_walk_frame;  // this recorder frame's walks
int64_t g_m61_walk_bumps = 0;
bool g_m61_walk_seen = false;
m61r::WalkWindow g_m61_walk_win;
void QuestM61WalkFrame(uint8_t cls) {
  const int c = cls < m61r::kClasses ? cls : 0;
  m61r::WalkAcc& to = g_m61_walk_win.acc[c];
  m61r::WalkAcc& f = g_m61_walk_frame;
  for (int k = 0; k < m61r::kWalkKinds; ++k) {
    to.ns[k] += f.ns[k];
    to.n[k] += f.n[k];
  }
  to.walks += f.walks;
  to.replays += f.replays;
  to.reads += f.reads;
  if (g_m61_walk_seen) g_m61_walk_win.bumps[c].Add(uint32_t(std::max<int64_t>(0, g_m61_walk_bumps)) * 10000u);
  ++g_m61_walk_win.frames[c];
  f = m61r::WalkAcc{};  // (a walk is never open across a recorder frame end)
  g_m61_walk_bumps = 0;
  g_m61_walk_seen = false;
}

// ---- the renderer's call sites (same anonymous namespace as cpu_buckets.inc's forward declaration of QuestM61RecEnd) --------------------------------------------------------------------------------------
// FrameRecorderMain, the job's timeline frame known (appended to the kTimelineRecorderStart line): the latch of the three
// cvars (bits -> quest_xr, the scope clock, the G mask), then stage 6.
[[gnu::noinline]] void QuestM61RecStart(uint32_t frame) noexcept {
  const uint32_t bits = REXCVAR_GET(gta4_quest_m61);
  const uint32_t probe = REXCVAR_GET(gta4_quest_m61_probe);
  const uint32_t clock = REXCVAR_GET(gta4_quest_cpu_buckets_clock);
  if (bits != g_m61_bits_r || probe != g_m61_probe_r) [[unlikely]] {
    // any bits change restarts the class / walk windows with quest_xr's windows (a window never holds frames of
    // the previous arm); a probe-only change restarts nothing
    if (bits != g_m61_bits_r) {
      g_m61_cls = M61Cls{};
      g_m61_walk_frame = m61r::WalkAcc{};
      g_m61_walk_win.Clear();
      g_m61_walk_bumps = 0;
      g_m61_walk_seen = false;
    }
    g_m61_bits_r = bits;
    g_m61_probe_r = probe;
    g_m61_g_mask = (bits & m61r::kBitWalk) ? 0u : 3u;
    quest_xr::M61SetBits(bits, probe, g_m61_clock_r);
  }
  if (clock != g_m61_clock_cv) [[unlikely]] {
    g_m61_clock_cv = clock;
    // (the scopes read QcpuScopeNowNs only in a -DGTA4_QCPU_SCOPE_CPU=1 diagnostic build: cpu_buckets.inc, R5)
    const uint32_t eff = GTA4_QCPU_SCOPE_CPU ? clock : 0u;
    g_m61_clock_r = eff;
    g_qcpu_scope_bits.store(eff, std::memory_order_relaxed);
#if defined(__aarch64__)
    g_qcpu_scope_mul.store(eff ? 0 : g_qcpu_tick_mul, std::memory_order_relaxed);  // (0: QcpuScopeSlowNs)
#endif
    ++g_m61_clk_epoch;
    QcpuLogLines({fmt::format("GTA4CPU m61-clk epoch={} bits={} rec={} wrk={} title=wall build={}", g_m61_clk_epoch,
                              clock, (eff & 1) ? "cpu" : "wall", (eff & 2) ? "cpu" : "wall", GTA4_QCPU_SCOPE_CPU)});
    quest_xr::M61SetBits(bits, probe, eff);  // (m61-self clk=; bits / probe unchanged here: no window restart)
  }
  t_qcpu_scope_role = 1;
  if (!bits) [[likely]] return;
  quest_xr::M61RecStart(frame);
}
// QcpuRecFrameEnd (cpu_buckets.inc), first statement: item 2, item 6's frame, then stage 12 + the windows.
[[gnu::noinline]] void QuestM61RecEnd() noexcept {
  const uint32_t bits = g_m61_bits_r;
  if (!bits) [[likely]] return;
  const uint8_t cls = g_qas_rec.noted ? uint8_t(g_qas_rec.cls) : uint8_t(0);
  if (bits & m61r::kBitCls) QuestM61ClsFrame(cls);
  if (bits & m61r::kBitWalk) QuestM61WalkFrame(cls);
  const uint32_t w = quest_xr::M61RecEnd(cls);
  if (!w) return;
  if (bits & m61r::kBitCls) {
    QcpuLogLines(g_m61_cls.win.Lines(w, m61r::ClockName(g_m61_clock_r, 1, g_m61_cls.win.mixed)));
    const uint8_t level = g_m61_cls.win.level;
    g_m61_cls.win.Clear();
    g_m61_cls.win.level = level;
  }
  if (bits & m61r::kBitWalk) {
    g_m61_walk_win.read_ns = QuestM61WalkReadNs();
    QcpuLogLines(g_m61_walk_win.Lines(w));
    g_m61_walk_win.Clear();
  }
}
// PrepareFrameTextures: the walk's start / end (interval bumps = end - begin) and every iteration's top.
[[gnu::noinline]] void QuestM61WalkBegin(uint32_t interval) noexcept {
  if (!(g_m61_bits_r & m61r::kBitWalk)) [[likely]] return;
  g_m61_walk_frame.Begin(int64_t(QcpuNowNs()), interval);
  g_m61_pft_kind = m61r::kWkNone;
  g_m61_pft_hold = false;
}
[[gnu::noinline]] void QuestM61WalkEnd(uint32_t interval) noexcept {
  if (!(g_m61_bits_r & m61r::kBitWalk)) [[likely]] return;
  const int64_t bumps = g_m61_walk_frame.End(int64_t(QcpuNowNs()), QuestM61PftKind(), interval);
  if (bumps >= 0) {
    g_m61_walk_bumps += bumps;
    g_m61_walk_seen = true;
  }
}
[[gnu::noinline]] void QuestM61PftTop() noexcept {
  if (!(g_m61_bits_r & m61r::kBitWalk)) [[likely]] return;
  g_m61_walk_frame.Top(int64_t(QcpuNowNs()), QuestM61PftKind());
  g_m61_pft_kind = m61r::kWkNone;
  g_m61_pft_hold = false;
}
}  // namespace
