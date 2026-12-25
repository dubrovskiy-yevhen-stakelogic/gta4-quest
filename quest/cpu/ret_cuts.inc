// Renderer glue of the command retirer cuts. Included by graphics_system.cpp inside rex::graphics::gta4_native right
// after cpu/t4_cuts.inc. Std-only part, counters and the line: quest/cpu/ret_cuts.h. Hooks: native_owned_commands.h
// (RetireBatchQuest, RunQuest) and graphics_system.h (~CapturePinFrame).
//
// gta4_quest_ret (bits, hot reload, default 0 = today's retirer path):
//   1  P1  prefetch-for-write of every line of the command slot gta4_quest_ret_pf positions ahead (default 2) before
//          the current command is recycled (prefetch only);
//   4  P3  free slots handed back as one array per pool per batch (same slots, same order in each pool's free_);
//   8  P4  pin-frame release (the frame bundle and the nested producer frames) in ~vector's order with a lookahead
//          prefetch 8 entries ahead: the control block for write, the object for read only (same releases, same
//          order).
//   (2 P2 masked restore, 16 P5 batched snapshot deallocation: reserved, not implemented -- see the doc.)
// gta4_quest_ret_check N (0 off): every N-th batch (P3) / pin frame (P4) also takes the reference: P3 builds today's
//   intrusive lists and walks them (each pool's sequence must equal its array -> r3_bad); P4 compares the release
//   sequence with the destruction order of a real std::vector of the same size (independent of the probe) over a
//   snapshot and requires every entry empty afterwards (-> r4_bad; a foreign-bin mismatch or a non-empty entry is
//   r3_bad / r4_bad even in a negative-control batch / frame).
// gta4_quest_ret_nc (never in fps runs; non-exact on purpose): 1 once per window one batch's own array is not
//   reversed (P3; caught -> r3_caught), 2 once per window one pin frame is released in the opposite order (P4;
//   caught -> r4_caught). A requested control is armed once per window (r3_arm / r4_arm, also without its cut's bit);
//   nc_miss = (armed - injected) + (injected - caught): must be 0, so a window that tested nothing is a miss.
// Latched in ClearNativeFrameCommands (the recorder, owner of current_frame_) into the retirer's Entry: a batch and
// its pins are processed with one set of bits on the retirer even when the cvar changes meanwhile.
// Line (logcat GTA4CPU, every ~5 s while gta4_quest_ret is not 0; a change flushes the old window):
//   GTA4CPU ret w= bits= pf= chk= nc= async= s= frames= bad= ret_ms/f= ret_ms/ent= | cnt ent cmds exp pf pf_lines
//     runs rl_calls rl_slots pin_frames pins pin_pf slabs=title/exp | must r3_bad r4_bad nc_miss | chk r3 r4
//     | nc r3_inj r3_caught r4_inj r4_caught r3_arm r4_arm
// Window counters are the retirer's published totals between two recorder snapshots: an entry still in the
// retirer's queue at a window boundary (1-2 of ~350 per window) is counted in the next window (statistics only).
REXCVAR_DEFINE_UINT32(gta4_quest_ret, 0, "GTA IV/Graphics/Native Renderer",
                      "Command retirer cuts (bits, exact): 1 slot prefetch ahead, 4 free slots as one array per "
                      "pool per batch, 8 pin-frame release with prefetch. "
                      "GTA4CPU ret line every 5 s")
    .range(0, 0xFF)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_ret_pf, 0, "GTA IV/Graphics/Native Renderer",
                      "Retirer P1 prefetch distance in commands (0 = 2, max 8)")
    .range(0, quest_ret::kMaxDistance)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_ret_check, 0, "GTA IV/Graphics/Native Renderer",
                      "Retirer self-check period N of gta4_quest_ret (every N-th batch / pin frame also takes "
                      "today's reference; 0 off; costs CPU)")
    .range(0, 1u << 20)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_ret_nc, 0, "GTA IV/Graphics/Native Renderer",
                      "Retirer negative controls (never with fps; non-exact): 1 one unreversed free array per "
                      "window, 2 one pin frame released in the opposite order per window")
    .range(0, quest_ret::kNcAll)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
// Recorder only (ClearNativeFrameCommands).
struct RetRecorder {
  uint32_t cvar_bits = 0, cvar_pf = 0, cvar_check = 0, cvar_nc = 0;
  quest_ret::Latch latch;
  bool async = true;
  uint32_t window = 0;
  uint64_t serial = 0, frames = 0, window_ns = 0, cpu0 = 0;
  int64_t clock = kQcpuNoClock;
  quest_ret::Counts base{};
};
RetRecorder g_ret;
constexpr uint64_t kRetWindowNs = 5000000000ull;

template <typename Retirer>
void RetWindowStart(const Retirer& retirer) {
  g_ret.frames = 0;
  g_ret.window_ns = QcpuNowNs();
  g_ret.clock = g_qcpu_ret_clock.load(std::memory_order_relaxed);
  g_ret.cpu0 = QcpuClockCpuNs(g_ret.clock);
  g_ret.base = retirer.QuestRetShared().Snapshot();
  ++g_ret.window;  // re-arms the negative controls on the retirer
  g_ret.latch.window = g_ret.window;
}
template <typename Pool, typename Retirer>
void RetPrint(const Pool& title_pool, const Pool& expansion_pool, const Retirer& retirer) {
  quest_ret::Counts c = retirer.QuestRetShared().Snapshot();
  for (uint32_t i = 0; i < quest_ret::kCount; ++i) c[i] -= g_ret.base[i];
  quest_ret::LineInputs in;
  in.serial = ++g_ret.serial;
  in.latch = g_ret.latch;
  in.async = g_ret.async;
  in.seconds = double(QcpuNowNs() - g_ret.window_ns) / 1e9;
  in.frames = g_ret.frames;
  const int64_t clock = g_qcpu_ret_clock.load(std::memory_order_relaxed);
  if (clock != kQcpuNoClock && clock == g_ret.clock && g_ret.cpu0) {
    const uint64_t now = QcpuClockCpuNs(clock);
    if (now >= g_ret.cpu0) in.ret_cpu_ms = double(now - g_ret.cpu0) / 1e6;
  }
  in.slabs_title = title_pool.GetStatistics().slabs;
  in.slabs_exp = expansion_pool.GetStatistics().slabs;
  QcpuLogLines({quest_ret::FormatLine(in, c)});
}

// ClearNativeFrameCommands (recorder, every recorded frame, after R113AFrame set the retirer's clock): the latch for
// this frame's entry, the window and the line. `async`: gta4_native_async_command_retire (the cuts run only there).
template <typename Pool, typename Retirer>
quest_ret::Latch RetFrame(const Pool& title_pool, const Pool& expansion_pool, const Retirer& retirer, bool async) {
  const uint32_t bits = REXCVAR_GET(gta4_quest_ret);
  const uint32_t pf = REXCVAR_GET(gta4_quest_ret_pf);
  const uint32_t check = REXCVAR_GET(gta4_quest_ret_check);
  const uint32_t nc = REXCVAR_GET(gta4_quest_ret_nc);
  if (bits != g_ret.cvar_bits || pf != g_ret.cvar_pf || check != g_ret.cvar_check || nc != g_ret.cvar_nc ||
      async != g_ret.async) [[unlikely]] {
    if (g_ret.latch.bits && g_ret.frames) RetPrint(title_pool, expansion_pool, retirer);  // flush the old window
    g_ret.cvar_bits = bits;
    g_ret.cvar_pf = pf;
    g_ret.cvar_check = check;
    g_ret.cvar_nc = nc;
    g_ret.async = async;
    g_ret.latch = quest_ret::MakeLatch(bits, pf, check, nc, g_ret.window);
    if (g_ret.latch.bits) RetWindowStart(retirer);
  }
  if (!g_ret.latch.bits) [[likely]] return {};
  ++g_ret.frames;
  if (QcpuNowNs() - g_ret.window_ns >= kRetWindowNs) {
    RetPrint(title_pool, expansion_pool, retirer);
    RetWindowStart(retirer);
  }
  return g_ret.latch;
}
}  // namespace
