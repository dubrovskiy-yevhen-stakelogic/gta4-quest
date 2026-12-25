// Track C C-0 slice 1 (as built): the renderer glue of the frame ITEM ARRAY (std-only part: quest/ndp/ndp_items.h).
// Included by graphics_system.cpp inside rex::graphics::gta4_native after the ndp / NdCmdLite glue (it reads
// g_nd_lite_wk / g_nd_lite_frm) and before RenderWorkerMain. Its five hooks in graphics_system.cpp (and NdpItemSwap at
// the end of quest/deferred/nd_cmd_lite_fill.inc NdLiteSwap) are single lines marked [c0], each an UNCONDITIONAL call
// of a [[gnu::noinline]] noexcept function that tests its gate first ( "PGO"): the renderer is built with
// -fprofile-use=quest/pgo/rexgpu.profdata (taken on an older version of graphics_system.cpp), and IR PGO drops the
// profile of any function whose CFG hash changed -- an inline `if (gate) Hook();` did that to RenderWorkerMain,
// PrepareFrameTextures and ClearNativeFrameCommands (and the retain_assembled lambda) with gta4_quest_ndp 0. A direct
// call to a function that is never inlined and cannot throw (a throwing call inside a scope with destructors is an
// invoke: one more edge) adds no block, edge, select, indirect call or mem-op site, so the callers keep their hash and
// their profile (quest/ndp/tests/c0_pgo_check.py checks it on the NDK build). With gta4_quest_ndp 0 a hook costs its
// call and the gate test: one call per retained command (the append), per worker Present (the close), per recorder
// frame (the check: two loads), per ClearNativeFrameCommands (the clear: two loads) and per SwapAssemblyFrame (the skip
// test, plus one cvar read at a new assembly). c0_off_check.py: the source is the code before the slice outside the
// marks.
//
// The rules live in ndp_items.h (ItemSwapStep / ItemAppendStep / ItemsCheckFrame): the host harness runs the same
// functions; this file only reads the renderer's state into them.
//
// WHAT IT DOES (bit 1): the worker appends one kCmd item per retained command (retain_assembled's pipelined branch,
// right after the command's NdCmdLite record, before assembly_frame_.push_back), the items follow their frame through
// SwapAssemblyFrame (the NdCmdLite rules: a new, empty assembly latches; the recorder_sync restore swap keeps a partly
// assembled frame), Present closes them, ClearNativeFrameCommands clears them. The recorder, right after
// NdLitePlanBegin, checks item i <-> command i of current_frame_ <-> NdCmdLite record i (ptrs[i] and recs[i].cmd), counts
// the frame's commands by type (carriers and their native counts included) and the frame-mode rows, and logs GTA4NDP
// every ~5 s. NOTHING HERE WRITES what the recorder records: no NativeCommand, no NdLiteFrame byte, no
// assembly_frame_ / current_frame_ element or order (run_ndp_tests.sh greps it).
//
// C-0 SLICE 2 (bits 1024 / 256 / 512): the shadow NdpDraw table on the items -- quest/ndp/ndp_items_shadow.inc,
// included at the end of this file; its one GS hook (NdpItemShadowPre, the span loop right after gta4_quest_c's
// NdpWorkerPre block) follows the same unconditional noinline noexcept pattern; here it adds the attach
// (NdpItemAppendCmd), the pending entry's drop at the swap / close, the shadow latch (NdpItemSwap), the recorder's
// check and its line.
//
// C-0 STEP 3 SLICE R2: the frame-mode table's 15 new rows are probed at the latch (NdpItemsModeR2Latch, noinline
// noexcept, one call in NdpItemSwap's mode lambda: reached only at a latch with gta4_quest_ndp bit 1) and re-read by
// the recorder at its frame end (NdpItemsModeEnd, noinline noexcept, one call in NdpItemClear's latched branch: the end
// bracket, ndp_mode_late over every re-read row); its census is its own line, "c0 modes". The base code (the latch's
// rows, the recorder check's mode block, ItemsLine) is the base's.

REXCVAR_DEFINE_UINT32(gta4_quest_ndp, 0, "GTA IV/Graphics/Native Renderer",
                      "Track C C-0: 1 = the frame item array (one "
                      "kCmd item per retained command, checked by the recorder against the command array and the "
                      "NdCmdLite records) + its census, GTA4NDP line every 5 s (log only: nothing recorded changes). "
                      "C-0 slice 2: 1024 = the shadow NdpDraw table on the items (implies 1; GTA4NDP c0 shadow), "
                      "256 = its check frames (every gta4_quest_ndp_n-th), 512 = its controls (gta4_quest_ndp_nc; never "
                      "in fps runs). Latched per assembly frame under the pipelined recorder. 0 = off")
    .range(0, quest_ndp::kNdpBitsKnown)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint64_t kNdpItemsWindowNs = 5000000000ull;
quest_ndp::ItemFrame g_ndp_items_asm;  // worker: the assembly frame's items
quest_ndp::ItemFrame g_ndp_items_frm;  // the recorder's frame (swapped while the recorder is idle)
quest_ndp::ItemsWindow g_ndp_items_rw;  // recorder window (the worker's TextureLock recording runs while it is idle)
std::atomic<uint64_t> g_ndp_items_nopipe{0};  // worker: bit 1 seen at a new assembly without the pipelined recorder
uint32_t g_ndp_items_app_n = 0;               // worker: append counter (1 of 64 timed)
quest_ndp::ShadowWindow g_ndp_items_sw;       // C-0 slice 2: the recorder's shadow window (flushed with the items')
// R2: the frame-mode state, ONE [[gnu::used]] global (kept out of the backend's global merging: a merged pool would
// move every neighbour's offset, c0_pgo_check --mode obj).
struct NdpItemsModeGlue {
  quest_ndp::ModesWindow w;         // recorder: the "c0 modes" window
  quest_ndp::ModeLatchState l;      // worker latch: holds, the start read (the recorder reads it after the swap that
                                    // handed it the frame)
  quest_ndp::ModeEndState e;        // recorder: the end bracket
  std::atomic<uint32_t> lprobe{0};  // recorder -> latch: gta4_native_light_color_delta_probe != "off" (the string cvar
                                    // keeps its one reader; the latch reads this copy of the previous frame end)
};
[[gnu::used]] NdpItemsModeGlue g_ndp_items_mg;

inline void NdpItemsLog(const std::string& line) {
#if REX_PLATFORM_ANDROID
  __android_log_write(ANDROID_LOG_WARN, "GTA4NDP", line.c_str());
#else
  REXLOG_INFO("GTA4NDP {}", line);
#endif
}
}  // namespace

// The worker-visible frame modes at the latch (table; census only in slice 1).
static uint32_t NdpItemsModeAtLatch(uint32_t lean_worker_mode) {
  using namespace quest_ndp;
  uint32_t m = 0;
  if (lean_worker_mode) m |= ModeBit(kModeLean);
  if (REXCVAR_GET(gta4_quest_e4)) m |= ModeBit(kModeE4);
  if (REXCVAR_GET(gta4_quest_p5)) m |= ModeBit(kModeP5);
  if (REXCVAR_GET(gta4_quest_m46)) m |= ModeBit(kModeM46);
  if (g_native_profile_capture_requested.load(std::memory_order_acquire)) m |= ModeBit(kModeProfile);
  return m;
}
// The recorder-side rows (read by the worker at the latch and again by the recorder: mode_late).
static uint32_t NdpItemsModeRecorderRows() {
  using namespace quest_ndp;
  uint32_t m = 0;
  if (REXCVAR_GET(gta4_quest_nd_census) || REXCVAR_GET(gta4_quest_nd_stats)) m |= ModeBit(kModeCensus);
  if (REXCVAR_GET(gta4_native_debug_gpu_attribution)) m |= ModeBit(kModeAttr);
  if (REXCVAR_GET(gta4_quest_debug_index_cap) || g_quest_debug_draw_report.load(std::memory_order_relaxed))
    m |= ModeBit(kModeDrop);
  if (REXCVAR_GET(gta4_quest_nd_gcull)) m |= ModeBit(kModeGcull);
  if (REXCVAR_GET(gta4_quest_nd_og_oracle) || REXCVAR_GET(gta4_quest_nd_d5_oracle) ||
      REXCVAR_GET(gta4_quest_nd_fog_oracle))
    m |= ModeBit(kModeOracle);
  return m;
}

// C-0 step 3 slice R2 (Part A; as built): the inputs of R2's probes (quest_ndp::ModeProbeRows is the rule;
// run_ndp_tests.sh pins every field below to its source). Both the latch and the recorder's end read them: the latch on
// the worker while the recorder is idle (a swap), so the recorder state is read race-free there; the end on the
// recorder (or in the worker's TextureLock recording, the recorder idle). lprobe and shadow_stats are each side's own
// (see the callers).
static inline void NdpItemsModeFill(quest_ndp::ModeProbeIn& in) noexcept {
  using rex::diagnostics::Category;
  in.crumbs = REXCVAR_GET(gta4_native_gpu_breadcrumbs);
  in.diag_probes = CachedDiagnosticsEnabled(Category::kNativeProbes);
  in.diag_trace = CachedDiagnosticsEnabled(Category::kNativeTrace);
  in.diag_transl = CachedDiagnosticsEnabled(Category::kNativeTranslucency);
  in.trace_startup = REXCVAR_GET(gta4_trace_startup_content);
  in.trace_native = REXCVAR_GET(gta4_trace_native_renderer);
  in.trace_cloud = REXCVAR_GET(gta4_trace_cloud_frames);
  in.trace_water = REXCVAR_GET(gta4_trace_water_frames);
  in.trace_water_hud = REXCVAR_GET(gta4_trace_water_hud_frames);
  in.trace_water_refl = REXCVAR_GET(gta4_trace_water_reflection_frames);
  in.run_probe = REXCVAR_GET(gta4_quest_nd_run_probe);
  in.sh_probe_known = (REXCVAR_GET(gta4_quest_nd_sh_probe) & kNdShtProbeKnown) != 0;
  in.nd_runs = REXCVAR_GET(gta4_quest_nd_runs);
  in.runs_or = REXCVAR_GET(gta4_quest_nd_runs_or);
  in.runs_lean_or = (REXCVAR_GET(gta4_quest_nd_runs_lean) & kNdAfLeanOr) != 0;
  in.refl_oracle = REXCVAR_GET(gta4_quest_refl_oracle);
  in.sh_oracle = REXCVAR_GET(gta4_quest_sh_oracle);
  in.lean_audit = REXCVAR_GET(gta4_quest_lean_audit);
  in.nd_gmem = REXCVAR_GET(gta4_quest_nd_gmem);
  in.gmem_oracle = REXCVAR_GET(gta4_quest_nd_gmem_oracle);
  in.sh_sort = REXCVAR_GET(gta4_quest_sh_sort);
  in.sh_scissor = REXCVAR_GET(gta4_quest_sh_scissor_probe);
  in.sh_rec_time = REXCVAR_GET(gta4_quest_sh_rec_time);
  in.m30_state = g_m30sh.any || g_m30sh_loop || g_m30sh_force;
  in.bloom_oracle = REXCVAR_GET(gta4_quest_bloom_off_oracle);
}
// gta4_quest_shadow_stats lives with the title hooks (another module): the registry query, as the recorder's tiles_on
// (a mutex and string temporaries, ~1 us: once per latch and once per ended frame, only while bit 1 latches frames; not
// in app_ns / chk_us). A failed query counts as on (the row only ever over-refuses) and never leaves the noexcept hooks.
static bool NdpItemsShadowStatsQuery() noexcept {
  try {
    return rex::cvar::Query<bool>("gta4_quest_shadow_stats");
  } catch (...) {
    return true;
  }
}
// The latch (worker; NdpItemSwap's mode lambda, at a latch only): R2's rows on the word, holds applied; the word is
// also the start read of the frame the recorder takes at this swap (ModeLatchStep).
[[gnu::noinline]] static uint32_t NdpItemsModeR2Latch(uint32_t base) noexcept {
  using namespace quest_ndp;
  NdpItemsModeGlue& g = g_ndp_items_mg;
  ModeProbeIn in;
  NdpItemsModeFill(in);
  in.lprobe = g.lprobe.load(std::memory_order_relaxed);
  in.shadow_stats = NdpItemsShadowStatsQuery();
  uint32_t r2 = ModeProbeRows(in);
  // the worker row (kSideW, kProbeGlobal): c = gta4_quest_c's live latch of this assembly frame (NdpWorkerPresent
  // latches it at the Present right before SwapAssemblyFrame; g_ndp_live_g is only ever set with it; a TextureLock's
  // restore swap reads the rest of the frame's: 0 after NdpLiveTextureLock ended it)
  if (g_ndp_live) r2 |= ModeBit(kModeC);
  return ModeLatchStep(g.l, base, r2);
}
// The recorder's frame end (NdpItemClear's latched branch: ClearNativeFrameCommands right after O7, before the frame's
// items go): a checked frame's rows re-read now -- the rows' cvars, R2's inputs, the state after the frame, the
// registry's shadow_stats, lprobe's string cvar (published for the next latch) -- through ModeEndStep's bracket; the
// "c0 modes"
// line every ~5 s and once when bit 1 reads off.
[[gnu::noinline]] static void NdpItemsModeEnd() noexcept {
  using namespace quest_ndp;
  const ItemFrame& f = g_ndp_items_frm;
  NdpItemsModeGlue& g = g_ndp_items_mg;
  if (f.on && f.plan_frame != UINT32_MAX) {  // (a checked frame; one dropped unchecked is ItemClearFrame's unchk)
    ModeProbeIn in;
    NdpItemsModeFill(in);
    in.lprobe = REXCVAR_GET(gta4_native_light_color_delta_probe) != "off";
    g.lprobe.store(in.lprobe, std::memory_order_relaxed);
    in.shadow_stats = NdpItemsShadowStatsQuery();
    g.w.bits = f.latch;
    ModeEndStep(g.w, g.e, g.l, f.mode, NdpItemsModeRecorderRows() | ModeProbeRows(in));
  }
  const uint64_t now = QcpuNowNs();
  if (!g.w.t0) g.w.t0 = now;
  if (g.w.chk && (now - g.w.t0 >= kNdpItemsWindowNs || !(REXCVAR_GET(gta4_quest_ndp) & kNdpBitItems))) {
    NdpItemsLog(ModesLine(g.w));
    g.w = ModesWindow{};
    g.w.t0 = now;
  }
}

// SwapAssemblyFrame (worker, recorder idle), the last statement of NdLiteSwap: the items follow their frame. Off: one
// cvar read per new assembly (a restore swap with both sides off returns at once).
[[gnu::noinline]] void Gta4NativeGraphicsSystem::NdpItemSwap(bool assembly_empty) noexcept {
  quest_ndp::ItemFrame& a = g_ndp_items_asm;
  quest_ndp::ItemFrame& f = g_ndp_items_frm;
  if (quest_ndp::ItemSwapSkip(assembly_empty, a, f)) [[likely]] return;
  if (a.shd.on) [[unlikely]] NdpItemShadowSwapDrop();  // (C-0 slice 2: no pending entry crosses a swap)
  // (ItemSwapStep: the cvar only at a new assembly, the mode rows only at a latch; nopipe: never today, the swap runs
  // only pipelined)
  if (quest_ndp::ItemSwapStep(
          a, f, assembly_empty, pipelined_recording_, g_nd_lite_wk.asm_frame.on,
          [] { return REXCVAR_GET(gta4_quest_ndp); },
          [this] {
            return NdpItemsModeR2Latch(NdpItemsModeAtLatch(quest_lean_worker_mode_) | NdpItemsModeRecorderRows());
          })) [[unlikely]]
    g_ndp_items_nopipe.fetch_add(1, std::memory_order_relaxed);
  // (C-0 slice 2: a new assembly latched with 1024 opens its shadow table)
  if (assembly_empty && a.on && (a.latch & quest_ndp::kNdpBitShadow)) [[unlikely]] NdpItemShadowLatch(assembly_empty);
}

// retain_assembled, pipelined branch (worker), after the NdCmdLite block and before the P5 hook /
// assembly_frame_.push_back: the command's kCmd item at its index when the assembly frame is latched (off: the call and
// one bool test).
[[gnu::noinline]] void Gta4NativeGraphicsSystem::NdpItemAppendHook(const NativeCommand& command) noexcept {
  if (g_ndp_items_asm.on) [[unlikely]] NdpItemAppendCmd(command);
}
void Gta4NativeGraphicsSystem::NdpItemAppendCmd(const NativeCommand& command) noexcept {
  quest_ndp::ItemFrame& f = g_ndp_items_asm;
  const bool timed = (++g_ndp_items_app_n & 63u) == 0;
  const uint64_t t0 = timed ? QcpuNowNs() : 0;
  const NdLiteFrame& lf = g_nd_lite_wk.asm_frame;
  quest_ndp::ItemAppendStep(f, assembly_frame_.size(), lf.on, lf.recs.size(), lf.ptrs.size(),
                            lf.ptrs.empty() ? nullptr : lf.ptrs.back(), &command);
  if (command.tv_trace || command.phone_trace || command.fire_trace || command.bulb_trace) [[unlikely]]
    f.mode |= quest_ndp::ModeBit(quest_ndp::kModeTrace);
  if (timed) {
    f.app_ns += QcpuNowNs() - t0;
    ++f.app_timed;
  }
  // C-0 slice 2 (bit 1024): the pending shadow entry attaches to its expansion's item (pos = this item's index;
  // outside app_ns, which stays the items' own price)
  if (f.shd.on) [[unlikely]] NdpItemShadowAttach(command, assembly_frame_.size());
}

// Present (worker), right after NdLiteWorkerClose: the frame's items are complete (off: the call and one bool test);
// C-0 slice 2: its pending shadow entry is resolved first (ItemCloseStep).
[[gnu::noinline]] void Gta4NativeGraphicsSystem::NdpItemsWorkerClose() noexcept {
  if (g_ndp_items_asm.on) [[unlikely]] NdpItemsClose();
}

// ClearNativeFrameCommands, right after NdLiteClear: the items go with their frame (off: the call and two loads).
[[gnu::noinline]] void Gta4NativeGraphicsSystem::NdpItemClear() noexcept {
  if (g_ndp_items_frm.on || !g_ndp_items_frm.items.empty()) [[unlikely]] {
    // (R2: the recorder's end bracket of a checked frame, before its items go. A plain call: the branch's CFG, and so
    // the PGO hash, stay the base's -- reading the frame's facts here for a tail call after ItemClearFrame let the
    // optimizer fold ItemClearFrame's own test into a select, which changed the hash)
    NdpItemsModeEnd();
    quest_ndp::ItemClearFrame(g_ndp_items_frm, g_ndp_items_rw);
  }
}

// PrepareFrameTextures, right after NdLitePlanBegin (recorder; or the worker's TextureLock recording while the recorder
// is idle): the frame's must-zero check, its census, and the GTA4NDP line every ~5 s (also the last window after the
// bit went off). Reads only: current_frame_, g_nd_lite_frm, the item frame. Off: the call and two loads.
[[gnu::noinline]] void Gta4NativeGraphicsSystem::NdpItemsRecorderCheck(const std::vector<NativeCommand*>& texture_commands,
                                                                       bool use_assembled_counts,
                                                                       uint32_t submitted_frame) noexcept {
  if (!g_ndp_items_frm.on && !g_ndp_items_rw.frames) [[likely]] return;
  using namespace quest_ndp;
  ItemFrame& f = g_ndp_items_frm;
  ItemsWindow& w = g_ndp_items_rw;
  const uint64_t now = QcpuNowNs();
  if (!w.t0) w.t0 = now;
  if (f.on) {
    const size_t n = current_frame_.size();
    const NdLiteFrame& lf = g_nd_lite_frm;
    uint32_t mode = 0;
    // (ItemsCheckFrame: the restart guard, the partner check -- the lite frame of this frame is the one latched with
    // it, on together and closed together -- item i = kCmd i, the signature over current_frame_, lite record i)
    if (ItemsCheckFrame(
            w, f, submitted_frame, n, [&](size_t i) { return static_cast<const void*>(Id(i)); }, lf.on,
            lf.closed, lf.recs.size(), lf.ptrs.size(),
            [&](size_t i) -> const void* { return lf.recs[i].cmd == lf.ptrs[i] ? lf.ptrs[i] : nullptr; }, mode)) {
      if (!use_assembled_counts || texture_commands.size() != n) ++w.tmp;
      // census by command type (carriers stand for their native draws: quest_ndp_count)
      for (size_t i = 0; i < n; ++i) {
        const NativeCommand& c = View(i);
        switch (c.type) {
          case CommandType::kDrawPrimitive:
          case CommandType::kDrawPrimitiveUp:
          case CommandType::kDrawIndexedPrimitive: ++w.draw; break;
          case CommandType::kResolve: ++w.res; break;
          case CommandType::kClear: ++w.clr; break;
          case CommandType::kDepthSurfaceHandoff: ++w.hof; break;
          case CommandType::kRenderPhaseMarker: ++w.mrk; break;
          default:
            if (c.type == kQuestNdpCarrierCommand) {
              ++w.car;
              w.nat += c.quest_ndp_count;
            } else {
              ++w.oth;
            }
            break;
        }
      }
      // frame modes: the recorder's rows now vs the latch (late: informational until C-1)
      const uint32_t rec = NdpItemsModeRecorderRows();
      if (rec & ~f.mode & ModeRecorderMask28()) ++w.mode_late;
      mode |= rec;
      for (uint32_t k = 0; k < kModeR2First; ++k)
        if (mode >> k & 1u) ++w.modes[k];
      w.chk_ns += QcpuNowNs() - now;
      // C-0 slice 2 (bit 1024): the shadow table against the commands at its items (its own cost: shd_chk_us)
      if (f.shd.on) [[unlikely]] NdpItemsShadowCheck(n);
    }
  }
  if (now - w.t0 >= kNdpItemsWindowNs || !f.on) {
    w.nopipe = g_ndp_items_nopipe.exchange(0, std::memory_order_relaxed);
    w.modes[kModeNoPipe] = w.nopipe;
    if (w.frames || w.nopipe) NdpItemsLog(ItemsLine(w));
    if (g_ndp_items_sw.frames) NdpItemsLog(ShadowLine(g_ndp_items_sw));  // (C-0 slice 2: its own line)
    w = ItemsWindow{};
    g_ndp_items_sw = ShadowWindow{};
    w.t0 = now;
  }
}

// C-0 slice 2 (gta4_quest_ndp bit 1024): the shadow NdpDraw table on the items.
#include "ndp_items_shadow.inc"
