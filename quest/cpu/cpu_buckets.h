// CPU bucket timers of the three busy threads of the native renderer -- the recorder
// (GtaRecorder), the render worker (GtaRenderWorker) and the title render thread (the guest thread
// that submits title commands; XThread<addr>). Std-only: the bucket tables, the RAII scope /
// sequence timers (templated on a clock policy, so the host test drives a fake clock), the
// net-of-timer arithmetic and the log-line formatting. The renderer glue (cvar
// gta4_quest_cpu_buckets, clocks, latches, the per-thread accumulators) is
// quest/cpu/cpu_buckets.inc; host test quest/cpu/tests/cpu_buckets_tests.cpp.
//
// Model. Every thread owns one Acc (single writer, no atomics). A Scope measures [start, stop) of
// one bucket with the wall clock (cntvct_el0 on the headset); buckets flagged kCpu also read
// CLOCK_THREAD_CPUTIME_ID (a syscall: only on per-frame buckets). A Seq is a chain of stages:
// Next(b) closes the current stage and opens b with ONE clock read (cheap per-draw breakdowns).
// Each clock read increments Acc::reads (CPU-clock reads Acc::cpu_reads), so every interval
// knows how many timer reads happened inside it: net = raw - reads_inside x t_ns -
// cpu_reads_inside x tc_ns, where t_ns / tc_ns are the measured back-to-back costs of one read.
// That makes nested timers subtract exactly their own count, at any depth.
//
// Tree. Every bucket has a parent (kNone = a root). A child without kCross is part of its
// parent's PARTITION: parent.self = parent - sum(partition children) is printed as the
// unattributed rest ("self"); the root's self over the root is the reconciliation error of the
// level-1 table (explicit buckets for the whole thread loop, the remainder is the error, compared
// with +-5 %). kCross buckets are nested anywhere (e.g. BindCommonDrawState is called by several
// draw kinds) and never subtracted. kWait buckets are blocking waits (wall, not CPU work): the
// line also prints the root minus its waits (the busy time).
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace quest_cpu {

constexpr uint8_t kNone = 0xFF;
enum : uint8_t { kCpu = 1, kCross = 2, kWait = 4 };
struct BucketDef {
  const char* name;
  uint8_t parent;
  uint8_t level;  // 1 coarse (per frame / per command), 2 fine (per draw)
  uint8_t flags;
};

// ---- recorder (GtaRecorder: FrameRecorderMain) ------------------------------------------------
enum Rec : uint8_t {
  kRFrame,        // one recorder iteration after the job is taken (root, CPU)
  kRWait,         // waiting for the next job (root of its own, wall)
  kRRelease,      // RunReleaseEffects
  kRModern,       // BeginModernShaderFrame
  kRFinish,       // FinishPresent (CPU)
  kRPublish,      // PublishFrame (CPU)
  kRClearOut,     // ClearGuestOutput (presenter RefreshGuestOutput around the callback)
  kRCallback,     // the refresh callback
  kRCbSetup,      // callback start .. PrepareFrameTextures (ring BeginFrame, CB reset/begin, temporal)
  kRPrepTex,      // PrepareFrameTextures + RefreshPackedDepthAliases (CPU)
  kRStereoBegin,  // quest_stereo::BeginFrame
  kRRecord,       // RecordNativeFrame (CPU)
  kRCbFinal,      // after RecordNativeFrame .. quest_stereo::EndFrame (release barrier, breadcrumbs)
  kRStereoEnd,    // quest_stereo::EndFrame: Drain = the wait for GtaVkPlay (end wait; CPU)
  kRSubmit,       // profile end, vkEndCommandBuffer .. vkQueueSubmit
  kRFpTail,       // FinishPresent after PublishFrame (notify, frame-complete signal, clear, dd)
  kRClearCmds,    // ClearNativeFrameCommands (shared_ptr releases of the frame; CPU)
  kRJobRelease,   // job.reset(): the Present command's owner
  kRTimeline,     // LogFrameTimeline
  kRRecPre,       // RecordNativeFrame: start .. the command loop
  kRLoop,         // the command loop
  kRRecPost,      // after the loop .. return
  kRCIdx,         // loop iteration of a command, by type: DrawIndexedPrimitive
  kRCDraw,        // DrawPrimitive
  kRCUp,          // DrawPrimitiveUp
  kRCResolve,     // Resolve
  kRCClear,       // Clear
  kRCHandoff,     // DepthSurfaceHandoff
  kRCOther,       // any other type
  // level 2
  kRPftSetup,     // PrepareFrameTextures: counts, pool, swap scan, ND plans
  kRPftWalk,      // the per-draw binding walk (P4a lean bindings / memo / full path)
  kRPftPublish,   // indexed publication / backend switch
  kRPftCached,    // cached-backend descriptor tuples
  kRPftUploads,   // FlushTextureUploads at exit
  kRScopeOpen,    // loop: target change -> end scope, surfaces, barriers, vkCmdBeginRendering
  kRScopeClose,   // end_rendering (deferred clears, vkCmdEndRendering)
  kRTargets,      // QuestResolveRenderingTarget (render-target memo)
  kRRip,          // RecordIndexedPrimitive
  kRRipPipeline,  //   start .. GetOrCreateDrawPipeline
  kRRipBind,      //   BindCommonDrawState
  kRRipStreams,   //   vertex streams, IB upload, fans / quads / vertex cache / restart
  kRRipDraw,      //   IB bind .. vkCmdDrawIndexed (incl. the stereo W-hooks / tape)
  kRBind,         // BindCommonDrawState, any draw kind
  kRBViews,       //   NoteSampledViews / NoteDrawShader
  kRBConstants,   //   vertex / pixel banks (worker ring or arena)
  kRBShared,      //   shared key + identity + fill / GetOrCreateFrameConstantBuffer
  kRBVkState,     //   descriptor sets, pipeline, dynamic state, push, UBO set 2
  // RC-0: appended, so no index moves
  kRCNdp,            // level 1: the record loop's native carrier block (loop partition, disjoint from the c_* scopes)
  kRCNdpAf,          //   the carrier's head skip / previous run issue / feed run end (run-issue work, not native cost)
  kRRipNdp,          // level 2: RecordIndexedPrimitive inside the carrier block (rip's split, under c_ndp)
  kRRipNdpPipeline,  //   as kRRipPipeline .. kRRipDraw, same order (RIP picks one base: rb, rb + 1 .. rb + 4)
  kRRipNdpBind,
  kRRipNdpStreams,
  kRRipNdpDraw,
  kRecCount
};
static_assert(kRRipNdpDraw - kRRipNdp == kRRipDraw - kRRip && kRRipNdpPipeline - kRRipNdp == kRRipPipeline - kRRip &&
                  kRRipNdpBind - kRRipNdp == kRRipBind - kRRip && kRRipNdpStreams - kRRipNdp == kRRipStreams - kRRip,
              "RC-0 A0: rip_ndp's children sit at rip's offsets (RecordIndexedPrimitive's rb + 1 .. rb + 4)");
inline constexpr BucketDef kRecDefs[kRecCount] = {
    {"frame", kNone, 1, kCpu},
    {"wait", kNone, 1, kWait},
    {"release_fx", kRFrame, 1, 0},
    {"modern_begin", kRFrame, 1, 0},
    {"finish_present", kRFrame, 1, kCpu},
    {"publish", kRFinish, 1, kCpu},
    {"clear_out", kRPublish, 1, 0},
    {"callback", kRClearOut, 1, 0},
    {"cb_setup", kRCallback, 1, kCpu},  // (CPU too - wall - CPU = the slot fence wait, measured)
    {"prep_tex", kRCallback, 1, kCpu},
    {"stereo_begin", kRCallback, 1, 0},
    {"record", kRCallback, 1, kCpu},
    {"cb_final", kRCallback, 1, 0},
    {"stereo_end", kRCallback, 1, kCpu},
    {"submit", kRCallback, 1, 0},
    {"fp_tail", kRFinish, 1, 0},
    {"clear_cmds", kRFpTail, 1, kCpu},
    {"job_release", kRFrame, 1, 0},
    {"timeline", kRFrame, 1, 0},
    {"rec_pre", kRRecord, 1, 0},
    {"loop", kRRecord, 1, 0},
    {"rec_post", kRRecord, 1, 0},
    {"c_idx", kRLoop, 1, 0},
    {"c_draw", kRLoop, 1, 0},
    {"c_up", kRLoop, 1, 0},
    {"c_resolve", kRLoop, 1, 0},
    {"c_clear", kRLoop, 1, 0},
    {"c_handoff", kRLoop, 1, 0},
    {"c_other", kRLoop, 1, 0},
    {"pft_setup", kRPrepTex, 2, 0},
    {"pft_walk", kRPrepTex, 2, 0},
    {"pft_publish", kRPrepTex, 2, 0},
    {"pft_cached", kRPrepTex, 2, 0},
    {"pft_uploads", kRPrepTex, 2, 0},
    {"scope_open", kRLoop, 2, kCross},
    {"scope_close", kRLoop, 2, kCross},
    {"targets", kRLoop, 2, kCross},
    {"rip", kRCIdx, 2, 0},
    {"rip_pipeline", kRRip, 2, 0},
    {"rip_bind", kRRip, 2, 0},
    {"rip_streams", kRRip, 2, 0},
    {"rip_draw", kRRip, 2, 0},
    {"bind", kRLoop, 2, kCross},
    {"b_views", kRBind, 2, 0},
    {"b_constants", kRBind, 2, 0},
    {"b_shared", kRBind, 2, 0},
    {"b_vkstate", kRBind, 2, 0},
    {"c_ndp", kRLoop, 1, 0},
    {"c_ndp_af", kRCNdp, 1, 0},
    {"rip_ndp", kRCNdp, 2, 0},
    {"rip_ndp_pipeline", kRRipNdp, 2, 0},
    {"rip_ndp_bind", kRRipNdp, 2, 0},
    {"rip_ndp_streams", kRRipNdp, 2, 0},
    {"rip_ndp_draw", kRRipNdp, 2, 0},
};
// Recorder counters (level >= 1; per frame in the line).
enum RecCounter : uint8_t {
  kRcPipe,          // vkCmdBindPipeline in BindCommonDrawState (NativeDrawStateCache::UpdatePipeline)
  kRcSets,          // draw descriptor-set binds
  kRcDyn,           // dynamic-state calls (viewport, scissor, depth bias, stencil x calls, blend)
  kRcDynAfterPipe,  // of those, in a draw whose pipeline bind invalidated the cache (K6)
  kRcPush,          // bank-address pushes
  kRcIb,            // IB binds in RecordIndexedPrimitive
  kRcIbChecked,     // of those, checked: a plain bind whose predecessor in the command buffer is known
                    // (no IB bind outside RecordIndexedPrimitive's plain path since: primitive / UP
                    // IBs, ND probe / cull draws, deferring, A-full live / replay frames invalidate)
  kRcIbSame,        // of the checked, equal to the previous one (buffer, offset, type) (K11)
  kRcSharedNew,     // shared-constant banks filled (FindFrameConstantBuffer miss)
  kRcSet2,          // Set-2 binds emitted by BindUboConstantBanks (3 dynamic offsets; deduplicated on equality)
  kRcVb,            // vkCmdBindVertexBuffers emitted by BindNativeVertexBuffer (one binding each, deduplicated)
  kRcUpCmds,        // DrawPrimitiveUP commands the UP case handled (a merged batch's followers
                    // included: c_up's calls are loop iterations = batches + singles; the followers skip the loop)
  kRcCount
};
inline constexpr const char* kRecCounterNames[kRcCount] = {
    "pipe_binds", "set_binds", "dyn_calls", "dyn_after_pipe", "push", "ib_binds", "ib_checked", "ib_same",
    "shared_new", "set2_binds", "vb_binds", "up_cmds"};

// ---- render worker (GtaRenderWorker: RenderWorkerMain) -----------------------------------------
enum Wrk : uint8_t {
  kWLoop,        // one worker iteration = one command (root)
  kWWait,        // waiting on the render queue (wall)
  kWLean,        // P3 lean span expansion of the command
  kWPending,     // ApplyPendingStateCommands (the folded Set* stream)
  kWState,       // Set* / registration cases
  kWDraw,        // draw / resolve / clear / handoff case
  kWConstDelta,  //   ApplyShaderConstantDelta
  kWSnapshot,    //   SnapshotPipeline
  kWDrawConsts,  //   SnapshotDrawConstants (incl. the constant ring)
  kWPresent,     // Present case (hand-off to the recorder)
  kWHandoff,     //   WaitForFrameRecorderIdle before the hand-off (wall: the recorder is busy)
  kWSyncWait,    // recorder-sync commands: WaitForFrameRecorderIdle (wall)
  // level 2
  kWLeanRec,     // QuestLeanExpandRecord
  kWRing,        // WriteWorkerRingConstants (constant ring writes; lean and old draws)
  kWRetain,      // retain_assembled (protection, constant bound, swap scan)
  kWNdHooks,     // NdAfWorkerWrite / NdAfWorkerWriteLean (A-full W1)
  kWrkCount
};
inline constexpr BucketDef kWrkDefs[kWrkCount] = {
    {"loop", kNone, 1, 0},
    {"wait", kWLoop, 1, kWait},
    {"lean", kWLoop, 1, 0},
    {"pending", kWLoop, 1, 0},
    {"state", kWLoop, 1, 0},
    {"draw", kWLoop, 1, 0},
    {"const_delta", kWDraw, 1, 0},
    {"snapshot", kWDraw, 1, 0},
    {"draw_consts", kWDraw, 1, 0},
    {"present", kWLoop, 1, 0},
    {"handoff_wait", kWPresent, 1, kWait},
    {"sync_wait", kWLoop, 1, kWait},
    {"lean_rec", kWLean, 2, 0},
    {"ring", kWLoop, 2, kCross},
    {"retain", kWLoop, 2, kCross},
    {"nd_hooks", kWLoop, 2, kCross},
};
enum WrkCounter : uint8_t { kWcCommands, kWcLeanRecords, kWcCount };
inline constexpr const char* kWrkCounterNames[kWcCount] = {"commands", "lean_records"};

// ---- title render thread (SubmitTitleCommand on the thread that submits Presents) -------------
enum Title : uint8_t {
  kTCapture,      // SubmitTitleCommand (root)
  kTLock,         // command_capture_mutex_ acquisition (wall)
  kTCoalesce,     // CoalesceStateCommand
  kTLeanCap,      // QuestLeanCaptureLive (P3 lean capture)
  kTCopy,         // ValidateAndCopyCommand
  kTProtect,      // texture protection (stamp / collect / queue)
  kTQueue,        // render_mutex_ section (publish staged, push)
  kTBackpressure, //   render_condition_ wait (queue full / too many presents; wall)
  kTitleCount
};
inline constexpr BucketDef kTitleDefs[kTitleCount] = {
    {"capture", kNone, 1, 0},
    {"cap_lock", kTCapture, 1, kWait},
    {"coalesce", kTCapture, 2, 0},
    {"lean_cap", kTCapture, 2, 0},
    {"copy", kTCapture, 1, 0},
    {"protect", kTCapture, 2, 0},
    {"queue", kTCapture, 1, 0},
    {"backpressure", kTQueue, 1, kWait},
};
enum TitleCounter : uint8_t { kTcSubmits, kTcCount };
inline constexpr const char* kTitleCounterNames[kTcCount] = {"submits"};

// Table invariants (also checked by the host test): parents precede their children, a child is
// at least as fine as its parent, a root has no flags but kCpu / kWait.
template <size_t N>
constexpr bool TableValid(const BucketDef (&defs)[N]) {
  for (size_t i = 0; i < N; ++i) {
    if (!defs[i].name || !defs[i].level || defs[i].level > 2) return false;
    if (defs[i].parent == kNone) continue;
    if (defs[i].parent >= i) return false;
    if (defs[i].level < defs[defs[i].parent].level) return false;
  }
  return true;
}
static_assert(TableValid(kRecDefs) && TableValid(kWrkDefs) && TableValid(kTitleDefs));

// ---- accumulation --------------------------------------------------------------------------
template <size_t N, size_t C>
struct Acc {
  static constexpr size_t kBuckets = N, kCounters = C;
  std::array<uint64_t, N> ns{}, cpu_ns{}, calls{};
  std::array<uint64_t, N> ovr_reads{};      // wall reads inside the wall intervals (incl. own stop)
  std::array<uint64_t, N> ovr_cpu_reads{};  // CPU-clock reads inside the wall intervals
  std::array<uint64_t, C> counts{};
  uint64_t reads = 0, cpu_reads = 0;        // running totals (never reset)
  uint64_t reads_base = 0, cpu_reads_base = 0;  // at the last window reset
  void ResetWindow() {
    ns = {};
    cpu_ns = {};
    calls = {};
    ovr_reads = {};
    ovr_cpu_reads = {};
    counts = {};
    reads_base = reads;
    cpu_reads_base = cpu_reads;
  }
};

// RAII timer of one bucket. `on` is the caller's level test (a byte compare when off).
template <class Clock, class A>
class Scope {
 public:
  Scope(A& acc, uint8_t bucket, bool on, bool cpu) {
    if (on) [[unlikely]] Start(acc, bucket, cpu);
  }
  ~Scope() { Stop(); }
  void Stop() {
    if (!acc_) [[likely]] return;
    A& a = *acc_;
    const uint64_t t1 = Clock::Now();
    const uint64_t r1 = ++a.reads;
    a.ns[bucket_] += t1 - t0_;
    a.ovr_reads[bucket_] += r1 - r0_;
    a.ovr_cpu_reads[bucket_] += a.cpu_reads - cr0_;
    ++a.calls[bucket_];
    if (cpu_) {
      const uint64_t c1 = Clock::CpuNow();
      ++a.cpu_reads;
      a.cpu_ns[bucket_] += c1 >= c0_ ? c1 - c0_ : 0;
    }
    acc_ = nullptr;
  }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;

 private:
  void Start(A& a, uint8_t bucket, bool cpu) {
    acc_ = &a;
    bucket_ = bucket;
    cpu_ = cpu;
    if (cpu) {
      c0_ = Clock::CpuNow();
      ++a.cpu_reads;
    }
    cr0_ = a.cpu_reads;
    t0_ = Clock::Now();
    r0_ = ++a.reads;
  }
  A* acc_ = nullptr;
  uint64_t t0_ = 0, c0_ = 0, r0_ = 0, cr0_ = 0;
  uint8_t bucket_ = 0;
  bool cpu_ = false;
};

// Chain of stages: Next(b) closes the current stage and opens b with one clock read.
template <class Clock, class A>
class Seq {
 public:
  Seq(A& acc, uint8_t first, bool on) {
    if (on) [[unlikely]] {
      acc_ = &acc;
      cur_ = first;
      t_ = Clock::Now();
      r_ = ++acc.reads;
      cr_ = acc.cpu_reads;
    }
  }
  ~Seq() { Stop(); }
  void Next(uint8_t bucket) {
    if (!acc_) [[likely]] return;
    Close();
    cur_ = bucket;
  }
  void Stop() {
    if (!acc_) [[likely]] return;
    Close();
    acc_ = nullptr;
  }
  Seq(const Seq&) = delete;
  Seq& operator=(const Seq&) = delete;

 private:
  void Close() {
    A& a = *acc_;
    const uint64_t t = Clock::Now();
    const uint64_t r = ++a.reads;
    a.ns[cur_] += t - t_;
    a.ovr_reads[cur_] += r - r_;
    a.ovr_cpu_reads[cur_] += a.cpu_reads - cr_;
    ++a.calls[cur_];
    t_ = t;
    r_ = r;
    cr_ = a.cpu_reads;
  }
  A* acc_ = nullptr;
  uint64_t t_ = 0, r_ = 0, cr_ = 0;
  uint8_t cur_ = 0;
};

// ---- report --------------------------------------------------------------------------------
struct Row {
  double wall_ms = 0, cpu_ms = 0, calls_pf = 0;  // net, per frame
  double self_ms = 0;                            // wall minus the partition children that ran
  bool has_children = false;                     // a partition child ran in the window
  bool ran = false;
};
inline double NetMs(uint64_t raw_ns, uint64_t reads, uint64_t cpu_reads, double t_ns, double tc_ns,
                    double frames) {
  if (frames <= 0) return 0;
  const double net = double(raw_ns) - double(reads) * t_ns - double(cpu_reads) * tc_ns;
  return net > 0 ? net / 1e6 / frames : 0.0;
}
template <size_t N, size_t C>
std::array<Row, N> Compute(const BucketDef (&defs)[N], const Acc<N, C>& a, double frames, double t_ns,
                           double tc_ns) {
  std::array<Row, N> rows{};
  for (size_t b = 0; b < N; ++b) {
    Row& r = rows[b];
    r.ran = a.calls[b] != 0;
    if (!r.ran) continue;
    r.wall_ms = NetMs(a.ns[b], a.ovr_reads[b], a.ovr_cpu_reads[b], t_ns, tc_ns, frames);
    // The CPU interval also holds the scope's own two wall reads and part of its syscalls.
    if (defs[b].flags & kCpu)
      r.cpu_ms = NetMs(a.cpu_ns[b], a.ovr_reads[b] + a.calls[b], a.ovr_cpu_reads[b] + a.calls[b], t_ns,
                       tc_ns, frames);
    r.calls_pf = frames > 0 ? double(a.calls[b]) / frames : 0;
    r.self_ms = r.wall_ms;
  }
  for (size_t b = 0; b < N; ++b) {
    const uint8_t p = defs[b].parent;
    if (p == kNone || (defs[b].flags & kCross) || !rows[b].ran) continue;
    rows[p].self_ms -= rows[b].wall_ms;
    rows[p].has_children = true;
  }
  return rows;
}
// Busy time of a root: the root minus its kWait descendants that are partition children of it
// (directly, or through partition children).
template <size_t N>
double BusyMs(const BucketDef (&defs)[N], const std::array<Row, N>& rows, uint8_t root) {
  double busy = rows[root].wall_ms;
  for (size_t b = 0; b < N; ++b) {
    if (!(defs[b].flags & kWait) || !rows[b].ran || b == root) continue;
    uint8_t p = defs[b].parent;
    bool under = false;
    for (size_t hop = 0; hop < N && p != kNone; ++hop) {
      if (p == root) {
        under = true;
        break;
      }
      p = defs[p].parent;
    }
    if (under) busy -= rows[b].wall_ms;
  }
  return busy > 0 ? busy : 0;
}

// Splits `tokens` into log lines of at most `max_chars`: the first starts with `head`, every
// continuation with `cont`.
inline std::vector<std::string> PackLines(const std::string& head, const std::string& cont,
                                          const std::vector<std::string>& tokens,
                                          size_t max_chars = 3600) {
  std::vector<std::string> lines(1, head);
  for (const std::string& t : tokens) {
    if (lines.back().size() + 1 + t.size() > max_chars && lines.back().size() > cont.size())
      lines.push_back(cont);
    lines.back() += ' ';
    lines.back() += t;
  }
  return lines;
}

// "GTA4CPU <thread> frames=.. lvl=.. <head_extra> | buckets | self: .. | cnt: .." -- ms per frame.
// Bucket token: name=<wall>[/<cpu>](<calls per frame>); self token: name=<ms>(<% of the bucket>).
template <size_t N, size_t C>
std::vector<std::string> FormatLines(const char* thread, const BucketDef (&defs)[N],
                                     const std::array<Row, N>& rows, const Acc<N, C>& a,
                                     const char* const (&counter_names)[C], double frames,
                                     const std::string& head_extra) {
  char buf[160];
  std::vector<std::string> tokens;
  tokens.push_back("|");
  for (size_t b = 0; b < N; ++b) {
    const Row& r = rows[b];
    if (!r.ran) continue;
    if (defs[b].flags & kCpu)
      std::snprintf(buf, sizeof(buf), "%s=%.3f/%.3f(%.1f)", defs[b].name, r.wall_ms, r.cpu_ms, r.calls_pf);
    else
      std::snprintf(buf, sizeof(buf), "%s=%.3f(%.1f)", defs[b].name, r.wall_ms, r.calls_pf);
    tokens.emplace_back(buf);
  }
  tokens.push_back("| self:");
  for (size_t b = 0; b < N; ++b) {
    const Row& r = rows[b];
    if (!r.ran || !r.has_children) continue;
    std::snprintf(buf, sizeof(buf), "%s=%.3f(%.1f%%)", defs[b].name, r.self_ms,
                  r.wall_ms > 0 ? 100.0 * r.self_ms / r.wall_ms : 0.0);
    tokens.emplace_back(buf);
  }
  if (C) {
    tokens.push_back("| cnt:");
    for (size_t c = 0; c < C; ++c) {
      std::snprintf(buf, sizeof(buf), "%s=%.1f", counter_names[c],
                    frames > 0 ? double(a.counts[c]) / frames : 0.0);
      tokens.emplace_back(buf);
    }
  }
  std::string head = std::string("GTA4CPU ") + thread;
  std::snprintf(buf, sizeof(buf), " frames=%.0f ", frames);
  head += buf;
  head += head_extra;
  return PackLines(head, std::string("GTA4CPU ") + thread + "+", tokens);
}

}  // namespace quest_cpu
