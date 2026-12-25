// Recorder cost probes of the sun-shadow atlas redraw. Measurement only; everything off by default. Included by
// graphics_system.cpp inside rex::graphics::gta4_native BEFORE deferred/nd_af_member.inc (whose NdAfLiveIssue calls
// M30ShNoteRun). Pure logic: quest/deferred/sh_sort_count.h (the count model) and quest/deferred/m30_sh_probe_logic.h
// (the probed-atlas state machine, the time intervals); host test quest/deferred/tests/run_sh_sort_count_tests.sh.
// Headset procedure: quest/tools/m30/sh_probe_step.sh, report quest/tools/m30/sh_probe_lines.py.
//
// OFF == HEAD. With the three cvars 0 (and no probed atlas left to replace): M30ShFrame reads three cvars per
// recorded part and returns; the hooks are bool / pointer tests on namespace statics that stay false / null --
// the record loop (g_m30sh_loop), the shadow policy (g_m30sh_force), NdAfLiveIssue (g_m30sh_note) and
// BindCommonDrawState (g_m30sh_scissor_cmd == &command). No Vulkan call, no state, no command changes.
//
//   gta4_quest_sh_sort 1 (SH2' COUNT, mode 2 "live sort" is not implemented): on every FULL redraw part (the earlier
//     version / T-hold verdict redraws, no night, no diagnostic frame, no S2-A stagger part) the recorder notes each
//     atlas window (its first draw into the shadow-map target up to the first draw into another target) and, at its
//     end, walks its commands in title order: per draw its kind (sh_sort_count.h: class K of 4.1 = movable, else a
//     fixed draw -- the cascade quads --, a render phase marker is neutral, every other non-draw command an anchor; a
//     change of depth target is an anchor too, ShSortPushDraw), core = NdFactsCoreHash mixed with NdFactsTargetHash,
//     stencil refs, and the A-full block / j the live path drew it from (NdAfLiveIssue -> M30ShNoteRun, by command
//     address; head issued members included). ShSortCount gives packets (DrawIndexed), pipeline binds, member runs
//     and block binds in title order (the model), sorted by (core, ref, block, j) inside each anchor stretch, and
//     ideal (sorted, every member of a (core, ref) in one block). Sorted / ideal ASSUME mode 2 also re-lays the
//     window slots q in the sorted order (sh_sort_count.h; `assume q_relayout=1` in the line). Per redraw = per
//     redraw FRAME with >= 1 window (`windows=` next to it). The live packets (issued segments + unmerged draws)
//     check the title model. Costs recorder CPU (one core hash per atlas draw): never with fps / time windows.
//   gta4_quest_sh_scissor_probe 1 (DIAGNOSTIC, changes the picture on purpose: no sun shadows while on): every
//     draw of a full redraw window gets a 1x1 Vulkan scissor (BindCommonDrawState, before the dynamic-state
//     cache: the merged draws of a head issue inherit the head's; the run keys hash the guest scissor, so batching
//     is unchanged). Refused (counted) while gta4_quest_sh_oracle samples. With debug.gta4.gpu_scopes 2 the atlas
//     scope per redraw on vs off tells packets + vertex work (>= 60 % remains: at 1x1 the VS and the binning pass of
//     the atlas geometry still run) from raster (< 40 %). It cannot persist (m30_sh_probe_logic.h M30ShAtlas): the
//     atlas state changes only when a window is really drawn (a part without a window changes nothing); while it
//     differs from the cvar (on -> off, off -> on, also after a diagnostic redraw) a redraw is forced: without a
//     T-hold record the recorder's own hold is cancelled (quest_skip_shadows = false: the window was captured), never
//     inside an S2-A build (refused_build); with a T-hold record (the title did not capture a held frame's window)
//     the T-hold force serial is raised once per episode (quest_thold::RecMachine::RaiseIncident: the title redraws
//     at its next decision; counted as a T-hold force; joined = a T-hold force was pending already); the shskip arm
//     alone cannot be forced (unforceable, its own redraws resolve it). Night clears the atlas: nothing pending.
//     After 600 pending parts the forcing stops (logged); the max age (gta4_quest_shadow_max_ms 100) bounds the stale
//     atlas anyway. While a T-hold force raised here is pending, a real hold_invalid of T-hold does not Fault
//     (m28_thold.h:559, one fault per incident): read T-hold fault counts of probe windows with that in mind.
//   gta4_quest_sh_rec_time 1: recorder thread CPU (CLOCK_THREAD_CPUTIME_ID) and wall period per recorded part
//     between two latches, split into redraw / hold / other (night, diagnostic) parts (an interval whose latches ran
//     on two threads is dropped: `dropped=`), and the atlas windows' own recording (wall + thread CPU from a
//     window's first draw to the first draw after it), per redraw frame. Two clock reads per part and two per
//     window: run with gpu_scopes 0 and cpu_buckets 0 (the per-redraw recorder cost without scopes).
// Logcat GTA4ND, every ~5 s while any is on:
//   m30-sh count redraws= windows= groups_pr= quads_pr= anchors_pr= draws_pr= movable_pr= members_pr= moved_pr= |
//     pk title= live= sorted= ideal= save= ideal_save= gate150=<PASS|FAIL> | pipe title= sorted= ideal= |
//     runs title= sorted= | blk title= sorted= ideal= | unmatched= open_end= outside= | assume q_relayout=1
//                                                                                           (per redraw frame)
//   m30-sh probe scissor=<0|1> frames= full_redraws= full_nowin= probed= draws_pr= binds_pr= diag_redraws=
//     refused_oracle= atlas_probed= pending=<parts> forced= raises= joined= refused_build= unforceable= timeouts=
//   m30-sh time frames redraw= hold= other= dropped= | rec_cpu_ms redraw= hold= other= d_redraw_hold= |
//     period_ms redraw= hold= | win frames= n= wall_ms= cpu_ms=        (ms per part; win: ms per redraw frame)
//   m30-sh scissor-probe <on|off> (atlas probed=<0|1>, <a full redraw is forced|nothing to replace>)  every toggle
REXCVAR_DEFINE_UINT32(gta4_quest_sh_sort, 0, "GTA IV/Graphics/Native Renderer",
                      "SH2': 0 = off, 1 = count the atlas packets / binds "
                      "per redraw in title order vs sorted by (core, block, j) inside the stencil groups (log only; "
                      "costs recorder CPU)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_sh_scissor_probe, 0, "GTA IV/Graphics/Native Renderer",
                      "Atlas raster-vs-packet probe (DIAGNOSTIC: no sun shadows while on): 1 = 1x1 scissor on "
                      "every draw of a full atlas redraw; toggling forces a full redraw")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_sh_rec_time, 0, "GTA IV/Graphics/Native Renderer",
                      "Recorder time of the atlas redraw: 1 = recorder thread CPU / wall per redraw vs hold "
                      "frame and of the atlas window (GTA4ND m30-sh time, every ~5 s)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

#include "deferred/nd_af_shadow_plan.h"  // NdShClassK / NdShStateOf (pragma once: also via nd_af_block.inc)
#include "deferred/sh_sort_count.h"
#include "deferred/m30_sh_probe_logic.h"

namespace {
constexpr uint64_t kM30ShLogNs = 5000000000ull;
enum : uint8_t { kM30ShRedraw = 0, kM30ShHold = 1, kM30ShOther = 2 };

// Recorder thread only.
struct M30ShState {
  bool any = false;
  // latched per part
  bool count = false, probe = false, timing = false, frame_count = false;
  uint32_t frame_windows = 0;      // windows opened in this part
  M30ShAtlas atlas;                // the scissor probe's atlas (m30_sh_probe_logic.h)
  // the open atlas window
  bool in_window = false, win_timed = false;
  size_t win_start = 0;
  uint64_t win_wall0 = 0, win_cpu0 = 0, win_segments = 0, win_noted = 0;
  std::unordered_map<const void*, std::pair<uint64_t, uint32_t>> member_of;  // command -> (block, j)
  std::vector<ShSortItem> items;
  // log window
  uint64_t log_t0 = 0, frames = 0, probe_draws = 0, probe_binds = 0, open_end = 0, outside = 0;
  ShSortAcc acc;
  // timing
  M30ShTime time;
  uint64_t win_frames = 0, win_n = 0, win_wall = 0, win_cpu = 0;
};
M30ShState g_m30sh;
bool g_m30sh_loop = false;   // the record loop calls M30ShAtCommand
bool g_m30sh_force = false;  // the shadow policy calls M30ShForce (a probed / unprobed atlas must be replaced)
bool g_m30sh_note = false;   // NdAfLiveIssue calls M30ShNoteRun (count mode, full redraw part)
const void* g_m30sh_scissor_cmd = nullptr;  // BindCommonDrawState: this draw (a NativeCommand) gets a 1x1 scissor

inline bool M30ShIsDraw(CommandType t) {
  return t == CommandType::kDrawPrimitive || t == CommandType::kDrawPrimitiveUp ||
         t == CommandType::kDrawIndexedPrimitive;
}
template <typename Command>  // (NativeCommand: a private type of the renderer, deduced)
uint32_t M30ShPrim(const Command& c) {
  if (c.type == CommandType::kDrawIndexedPrimitive && c.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
    DrawIndexedPrimitiveCommand d{};
    std::memcpy(&d, c.bytes.data(), sizeof(d));
    return d.primitive_type;
  }
  if (c.type == CommandType::kDrawPrimitive && c.bytes.size() >= sizeof(DrawPrimitiveCommand)) {
    DrawPrimitiveCommand d{};
    std::memcpy(&d, c.bytes.data(), sizeof(d));
    return d.primitive_type;
  }
  if (c.type == CommandType::kDrawPrimitiveUp && c.bytes.size() >= sizeof(DrawPrimitiveUpCommand)) {
    DrawPrimitiveUpCommand d{};
    std::memcpy(&d, c.bytes.data(), sizeof(d));
    return d.primitive_type;
  }
  return 0;
}
double M30ShMs(uint64_t ns, uint64_t n) { return n ? double(ns) / 1e6 / double(n) : 0.0; }

void M30ShLog(M30ShState& s) {
  const M30ShAtlas& at = s.atlas;
  if (s.count || s.acc.windows) {
    const ShSortAcc& a = s.acc;
    const ShSortCounts& m = a.sum;
    NdLog(fmt::format(
        "m30-sh count redraws={} windows={} groups_pr={:.1f} quads_pr={:.1f} anchors_pr={:.1f} draws_pr={:.1f} "
        "movable_pr={:.1f} members_pr={:.1f} moved_pr={:.1f} | pk title={:.1f} live={:.1f} sorted={:.1f} "
        "ideal={:.1f} save={:.1f} ideal_save={:.1f} gate150={} | pipe title={:.1f} sorted={:.1f} ideal={:.1f} | "
        "runs title={:.1f} sorted={:.1f} | blk title={:.1f} sorted={:.1f} ideal={:.1f} | unmatched={} "
        "open_end={} outside={} | assume q_relayout=1",
        a.redraws, a.windows, a.Per(m.groups), a.Per(m.fixed_draws), a.Per(m.fixed_cmds), a.Per(m.draws),
        a.Per(m.movable), a.Per(m.members), a.Per(m.moved), a.Per(m.title.packets), a.Per(a.LivePackets()),
        a.Per(m.sorted.packets), a.Per(m.ideal.packets), a.SavePerRedraw(), a.IdealSavePerRedraw(),
        !a.redraws ? "NODATA" : a.SavePerRedraw() >= kShSortGatePackets ? "PASS" : "FAIL", a.Per(m.title.pipe),
        a.Per(m.sorted.pipe), a.Per(m.ideal.pipe), a.Per(m.title.runs), a.Per(m.sorted.runs), a.Per(m.title.blk),
        a.Per(m.sorted.blk), a.Per(m.ideal.blk), a.unmatched, s.open_end, s.outside));
  }
  if (s.probe || at.probed || at.pending || at.atlas_probed || at.forced || at.raises || at.joined ||
      at.refused_build || at.unforceable || at.timeouts) {
    NdLog(fmt::format("m30-sh probe scissor={} frames={} full_redraws={} full_nowin={} probed={} draws_pr={:.1f} "
                      "binds_pr={:.1f} diag_redraws={} refused_oracle={} atlas_probed={} pending={} forced={} "
                      "raises={} joined={} refused_build={} unforceable={} timeouts={}",
                      s.probe ? 1 : 0, s.frames, at.full_frames - std::min(at.full_frames, at.full_nowin),
                      at.full_nowin, at.probed, at.probed ? double(s.probe_draws) / double(at.probed) : 0.0,
                      at.probed ? double(s.probe_binds) / double(at.probed) : 0.0, at.diag_redraws,
                      at.refused_oracle, at.atlas_probed ? 1 : 0, at.pending_frames, at.forced, at.raises, at.joined,
                      at.refused_build, at.unforceable, at.timeouts));
  }
  if (s.timing || s.win_n) {
    const M30ShTime& t = s.time;
    const auto cpu = [&](uint8_t c) { return M30ShMs(t.cpu[c], t.n[c]); };
    const auto period = [&](uint8_t c) { return M30ShMs(t.period[c], t.n[c]); };
    NdLog(fmt::format("m30-sh time frames redraw={} hold={} other={} dropped={} | rec_cpu_ms redraw={:.3f} "
                      "hold={:.3f} other={:.3f} d_redraw_hold={:.3f} | period_ms redraw={:.3f} hold={:.3f} | "
                      "win frames={} n={} wall_ms={:.3f} cpu_ms={:.3f}",
                      t.n[kM30ShRedraw], t.n[kM30ShHold], t.n[kM30ShOther], t.dropped, cpu(kM30ShRedraw),
                      cpu(kM30ShHold), cpu(kM30ShOther),
                      t.n[kM30ShRedraw] && t.n[kM30ShHold] ? cpu(kM30ShRedraw) - cpu(kM30ShHold) : 0.0,
                      period(kM30ShRedraw), period(kM30ShHold), s.win_frames, s.win_n, M30ShMs(s.win_wall, s.win_frames),
                      M30ShMs(s.win_cpu, s.win_frames)));
  }
  s.frames = s.probe_draws = s.probe_binds = s.open_end = s.outside = 0;
  s.atlas.ClearCounters();
  s.acc = {};
  s.time.ClearCounters();
  s.win_frames = s.win_n = s.win_wall = s.win_cpu = 0;
}

// The atlas window ends before command `end` (the first draw into another target): count it, time it.
template <typename Frame>
void M30ShCloseWindow(M30ShState& s, const Frame& frame, size_t end) {
  s.in_window = false;
  if (s.win_timed) {
    s.win_timed = false;
    ++s.win_n;
    s.win_wall += QcpuNowNs() - s.win_wall0;
    s.win_cpu += QcpuThreadCpuNs() - s.win_cpu0;
  }
  if (s.frame_count) {
    s.items.clear();
    uint64_t matched = 0;
    ShSortTarget target;
    for (size_t i = s.win_start; i < end && i < frame.size(); ++i) {
      const auto& c = frame[i];
      ShSortItem it;
      if (!M30ShIsDraw(c.type)) {
        it.kind = c.type == CommandType::kRenderPhaseMarker ? kShSortNeutral : kShSortFixedCmd;
        s.items.push_back(it);
        continue;
      }
      const auto* st = c.pipeline_state.get();
      if (!st) {
        it.kind = kShSortFixedDraw;
        s.items.push_back(it);
        continue;
      }
      const auto& x = c.fixed_function_state;
      const uint64_t vs = st->vertex_shader_resource ? st->vertex_shader_resource->hash : 0;
      const uint64_t ps = st->pixel_shader_resource ? st->pixel_shader_resource->hash : 0;
      const uint64_t target_hash = NdFactsTargetHash(*st);
      it.core = NdMix(NdFactsCoreHash(*st, x, vs, ps, M30ShPrim(c)), target_hash);
      it.ref = (x.stencil_reference & 0xFFu) | (x.back_stencil_reference & 0xFFu) << 8;
      const auto& c0 = st->render_targets[0];
      const auto& d = st->depth_stencil;
      const bool atlas = c0.width == 0 && d.handle && d.width >= 512 && d.width == d.height;
      // class K of 4.1 whatever the PS (item 4: kill / alpha test commute; NdShClassK with has_ps false)
      it.kind = NdShClassK(NdShStateOf(x), false, atlas) == kNdShOk ? kShSortMovable : kShSortFixedDraw;
      const auto f = s.member_of.find(static_cast<const void*>(&c));
      if (f != s.member_of.end()) {
        it.block = f->second.first + 1;  // (kNdAfOldPath + 1 == kShSortOld)
        it.j = f->second.second;
        ++matched;
      }
      // (another atlas / shadow context: an anchor first, nothing moves across)
      ShSortPushDraw(s.items, target, target_hash, it);
    }
    // (frame_windows counts this window already: the first of the part opens a redraw frame)
    s.acc.Add(ShSortCount(s.items), s.win_segments, s.win_noted, s.win_noted - std::min(s.win_noted, matched),
              s.frame_windows == 1);
  }
  s.member_of.clear();
}
}  // namespace

// RecordNativeFrame, after the shadow policy and SH1's latch (every recorded part): this part's switches.
// `held_af` != 0: an S2-A stagger part (not a full redraw).
void M30ShFrame(bool skip_shadows, bool shadows_off, uint32_t held_af, bool diagnostic) {
  M30ShState& s = g_m30sh;
  const uint32_t sort = REXCVAR_GET(gta4_quest_sh_sort);
  const uint32_t probe = REXCVAR_GET(gta4_quest_sh_scissor_probe);
  const uint32_t timing = REXCVAR_GET(gta4_quest_sh_rec_time);
  if (!sort && !probe && !timing && !s.any) return;
  if (s.in_window) {  // the last part ended inside the atlas window
    ++s.open_end;
    s.in_window = false;
    s.win_timed = false;
    s.member_of.clear();
  }
  g_m30sh_scissor_cmd = nullptr;
  const uint64_t now = QcpuNowNs();
  if (!s.log_t0) s.log_t0 = now;
  const bool redraw = !skip_shadows && !shadows_off && !diagnostic;
  const uint8_t cls = redraw ? kM30ShRedraw : (skip_shadows && !shadows_off && !diagnostic) ? kM30ShHold : kM30ShOther;
  // timing: the previous latch -> this one is the previous part's recorder iteration (same thread only)
  if (timing) {
    s.time.Latch(now, QcpuThreadCpuNs(), uint64_t(uint32_t(QcpuTid())), cls);
  } else {
    s.time.Stop();
  }
  // the scissor probe's atlas (refused while O-SH samples: its twin replay would compare a probed A)
  M30ShFrameIn in;
  in.probe = probe != 0;
  in.oracle = probe != 0 && rex::cvar::Query<uint32_t>("gta4_quest_sh_oracle") != 0;
  in.skip = skip_shadows;
  in.off = shadows_off;
  in.diag = diagnostic;
  in.held_af = held_af;
  M30ShAtlas& at = s.atlas;
  at.Frame(in);
  if (at.toggled)
    NdLog(fmt::format("m30-sh scissor-probe {} (atlas probed={}, {})", probe ? "on" : "off", at.atlas_probed ? 1 : 0,
                      at.pending ? "a full redraw is forced" : "nothing to replace"));
  if (at.pending && at.pending_frames == M30ShAtlas::kPendingMax)
    NdLog(fmt::format("m30-sh scissor-probe: no full redraw window for {} parts, forcing stops (atlas probed={})",
                      M30ShAtlas::kPendingMax, at.atlas_probed ? 1 : 0));
  s.count = sort != 0;
  s.probe = probe != 0;
  s.timing = timing != 0;
  s.frame_count = s.count && at.frame_full;
  s.frame_windows = 0;
  ++s.frames;
  g_m30sh_force = at.force;
  // the loop runs whenever a window must be seen: counted, probed, timed, or the atlas state tracked
  g_m30sh_loop = s.frame_count || at.frame_probe || (s.timing && at.frame_full) || at.Tracking();
  g_m30sh_note = s.frame_count;
  if (now - s.log_t0 >= kM30ShLogNs) {
    M30ShLog(s);
    s.log_t0 = now;
  }
  s.any = sort || probe || timing || at.atlas_probed;
  if (!s.any) {  // everything off: the last window's lines, then nothing until a cvar is set again
    M30ShLog(s);
    s.log_t0 = 0;
    s.time.Stop();
    at.frame_full = false;  // (no full_nowin for this part on the next start)
    g_m30sh_loop = g_m30sh_force = g_m30sh_note = false;
  }
}

// RecordNativeFrame, before skip_shadows is formed, while a probed (or unprobed) atlas must be replaced:
// `thold_record` = a T-hold record decides this part, `shskip` = the shskip arm decides it (the title did not capture
// a held frame's window: only the T-hold force serial can bring a redraw), `stagger_build` = an S2-A build is in
// progress (never cancelled), `meta`: Gta4NativeGraphicsSystem::TholdMeta (null before the title's first feedback
// query).
template <typename Meta>
void M30ShForce(bool& quest_skip_shadows, bool thold_record, bool shskip, bool stagger_build, Meta* meta) {
  M30ShAtlas& at = g_m30sh.atlas;
  switch (at.Force(quest_skip_shadows, thold_record, shskip, stagger_build, meta != nullptr,
                   meta && meta->m.force_pending)) {
    case M30ShForceAct::kCancelHold:
      quest_skip_shadows = false;
      break;
    case M30ShForceAct::kRaise:
      meta->m.RaiseIncident();
      meta->Publish();
      break;
    case M30ShForceAct::kUnforceable:
      NdLog("m30-sh scissor-probe: the shskip arm holds, nothing can force a redraw (its own redraw replaces "
            "the atlas)");
      break;
    default:
      break;
  }
}

// The record loop, right after the shadow window flag is updated (commands the head issue skipped never come here).
template <typename Frame>
void M30ShAtCommand(const Frame& frame, size_t index, bool draw, bool shadow_window) {
  M30ShState& s = g_m30sh;
  M30ShAtlas& at = s.atlas;
  const auto& c = frame[index];
  if (draw && shadow_window) {
    if (!s.in_window) {
      s.in_window = true;
      s.win_start = index;
      s.win_segments = s.win_noted = 0;
      s.member_of.clear();
      ++s.frame_windows;
      // the atlas content changes only here (a part without a window changes nothing)
      at.WindowOpen();
      if (!at.force) g_m30sh_force = false;  // replaced: the next part needs no force
      if (s.timing && at.frame_full) {
        if (s.frame_windows == 1) ++s.win_frames;
        s.win_timed = true;
        s.win_wall0 = QcpuNowNs();
        s.win_cpu0 = QcpuThreadCpuNs();
      }
    }
    g_m30sh_scissor_cmd = at.frame_probe ? &c : nullptr;
    if (at.frame_probe) ++s.probe_draws;
    return;
  }
  g_m30sh_scissor_cmd = nullptr;
  if (draw && s.in_window) M30ShCloseWindow(s, frame, index);
}

// NdAfLiveIssue (a live shadow run issued, count mode): the block position of every member.
template <typename Members>
void M30ShNoteRun(const Members& members, size_t segments) {
  M30ShState& s = g_m30sh;
  if (!s.in_window) {
    ++s.outside;
    return;
  }
  s.win_segments += segments;
  for (const auto& m : members) {
    s.member_of[static_cast<const void*>(m.command)] = {m.m.block, m.m.j};
    ++s.win_noted;
  }
}

// BindCommonDrawState: the 1x1 scissor of a probed atlas draw (before the dynamic-state cache).
inline void M30ShScissor(VkRect2D& scissor) {
  scissor.offset = {0, 0};
  scissor.extent = {1, 1};
  ++g_m30sh.probe_binds;
}
