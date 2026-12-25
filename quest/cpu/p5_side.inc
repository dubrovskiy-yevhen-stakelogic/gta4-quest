// Renderer glue of the
// recorder's side records. Included by graphics_system.cpp inside rex::graphics::gta4_native right after
// cpu/ucp_canon.inc (before lean/lean_builder.inc, whose QuestLeanExpandRecord notes the expansion, and the
// deferred/*.inc that call the A-full hooks). Std-only part, record layout and the exactness argument:
// quest/cpu/p5_side.h.
//
// gta4_quest_p5 (hot reload, default 0 = byte-identical: one predictable branch per command on the worker and a
// few on the recorder, empty vectors swapped / cleared):
//   1  P5-0: the render worker writes a QuestRecDraw per retained command (latched per assembly frame: only at
//      a SwapAssemblyFrame after which the assembly is empty);
//   2  P5-1: the record loop takes the command type from the record (bucket, NdAfLiveLoopTop / NdAfHeadSkip,
//      the profile check) and the A-full af_skip marks (members a head already proved) drop the R5 prefetch of
//      those members (a prefetch is only a hint);
//   4  P5-1: merge precheck: the indexed merge scan is skipped when the next command's record proves a break
//      condition of the scan's first iteration (never a positive merge decision).
// gta4_quest_p5_check (hot reload; costs CPU, never with fps):
//   1  census (s = admitted / translated indexed draws by first failing predicate, lean template-key presence
//      kp1 / kp2) + C-rd: every period-th loop command the record is refilled from the command and compared field
//      by field (rd_bad[field]); every 64th C-rd a one-field mutation must be caught (nc);
//   2  af_skip coverage (every A-full skip must carry a mark: afm_miss) + every period-th loop command the
//      record's type equals the command's full type (skip_bad); controls (tnc): a planted wrong type must be
//      flagged by the same predicate, and with a head's members pending a flipped marker-ness must change the
//      head skipper's decision (two copies stepped);
//   4  every period-th precheck "no" still runs the scan, which must not merge (merge_fn); every 64th "no" a
//      repaired copy must answer "may", every 64th "may" a broken copy (one of the 10 conditions) "no" (mnc).
// gta4_quest_p5_period (default 64): the check period.
// Five must-be-zero events in one window (rd_bad, misalign, skip_bad, afm_miss, merge_fn, nc_miss, mnc_miss,
// tnc_miss) ->
// AUTO-OFF: bits 2 / 4 are dropped at once, the worker's bit 1 from its next latch; a cvar change resets it.
// Line (logcat GTA4CPU, every ~5 s while gta4_quest_p5 or the check is not 0): quest_p5::FormatLine.
//
// Threads: the worker owns g_p5_wk (its assembly records, the expansion note, its counters, published at the swap;
// alignas(64): no cache line shared with the recorder's per-command state); g_p5_frm follows current_frame_
// (swapped by the worker only while the recorder is idle, cleared with the frame); the rest is the recorder's. RecordNativeFrame can run on the worker (TextureLock -> PublishFrame while the recorder is idle,
// possibly inside its QcpuRecFrameEnd): such a frame is "foreign" and runs the old path without touching any
// recorder state (P5FrameBegin false).
REXCVAR_DEFINE_UINT32(gta4_quest_p5, 0, "GTA IV/Graphics/Native Renderer",
                      "S3 P5 recorder side records (bits): 1 worker writes QuestRecDraw records, 2 record loop "
                      "type + A-full af_skip prefetch marks, 4 merge precheck (skips the indexed merge scan only by "
                      "a necessary condition). GTA4CPU p5 line every 5 s.")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_p5_check, 0, "GTA IV/Graphics/Native Renderer",
                      "S3 P5 self-checks (same bits; costs CPU): 1 census + record vs command (C-rd), 2 af_skip "
                      "coverage + loop type, 4 merge precheck vs the scan; negative controls in each")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_p5_period, 64, "GTA IV/Graphics/Native Renderer",
                      "S3 P5 self-check period (one C-rd / type / scan check per this many)")
    .range(1, 65536)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

static_assert(uint32_t(CommandType::kDrawIndexedPrimitive) == quest_p5::kTypeIndexed);
static_assert(uint32_t(CommandType::kRenderPhaseMarker) == quest_p5::kTypeMarker);
static_assert(uint32_t(xenos::PrimitiveType::kLineStrip) == quest_p5::kPrimLineStrip &&
              uint32_t(xenos::PrimitiveType::kTriangleList) == quest_p5::kPrimTriangleList &&
              uint32_t(xenos::PrimitiveType::kTriangleFan) == quest_p5::kPrimTriangleFan &&
              uint32_t(xenos::PrimitiveType::kTriangleStrip) == quest_p5::kPrimTriangleStrip &&
              uint32_t(xenos::PrimitiveType::kQuadList) == quest_p5::kPrimQuadList);
static_assert(uint32_t(LightPassRole::kNone) == 0);
static_assert(kVertexStreamCount == quest_p5::kStreamCount);

namespace {
using quest_p5::QuestRecDraw;

// ---- worker (RenderWorkerMain) --------------------------------------------------------------------------------
// Written per retained command while the recorder records the previous frame: its own cache lines.
struct alignas(64) P5WorkerState {
  quest_p5::RecVec asm_recs;   // records of assembly_frame_ (index i = assembly_frame_[i]); .on = bit 1 latched
  quest_p5::ExpandNote note;   // the last lean expansion (QuestLeanExpandRecord), consumed at its retain
  uint64_t n = 0, writes = 0, ns = 0, ns_n = 0;  // published at the swap
};
P5WorkerState g_p5_wk;
static_assert(sizeof(P5WorkerState) % 64 == 0);
std::atomic<uint64_t> g_p5_wrk_tot_writes{0}, g_p5_wrk_tot_ns{0}, g_p5_wrk_tot_ns_n{0};
std::atomic<bool> g_p5_auto_off{false};   // recorder writes, worker reads at its latch
std::atomic<uint64_t> g_p5_foreign{0};    // RecordNativeFrame off the recorder thread (old path)

// ---- the frame (follows current_frame_) -----------------------------------------------------------------------
quest_p5::RecVec g_p5_frm;

// ---- recorder (FrameRecorderMain) -----------------------------------------------------------------------------
thread_local bool t_p5_recorder = false;  // set by P5RecLatch (QcpuRecFrameBegin)
uint32_t g_p5_cv_bits = 0, g_p5_cv_chk = 0, g_p5_period = 64;  // the cvars as last latched
uint32_t g_p5_rec = 0;   // bits in effect (AUTO-OFF keeps only bit 1)
uint32_t g_p5_chk = 0;   // check bits
bool g_p5_frame = false;   // this frame's records are valid and aligned (cleared at the first misalignment)
bool g_p5_census = false;  // check 1 on this frame (cleared with g_p5_frame)
bool g_p5_mg = false;      // the merge precheck runs (bit 4 or check 4)
bool g_p5_quiet = false;   // simplified quiet-frame latch (census only)
size_t g_p5_i = 0;         // the loop's command index (P5LoopRd)
std::vector<uint8_t> g_p5_skip;  // af_skip marks (1 = a member a head proved), size n
const void* g_p5_cls_cmd = nullptr;  // NdAfBlockBeforeDraw: the last classified command and
bool g_p5_cls = false;               // whether its run class is not None
quest_p5::MergeGate g_p5_mgate;  // .after: P5MergeSkip ran and the scan runs (P5MergeAfter counts)
quest_p5::CenLast g_p5_cen_last;  // the census entry of the last loop index (a fallback's second census replaces it)
uint32_t g_p5_chk_ctr = 0, g_p5_nc_ctr = 0, g_p5_nc_k = 0;
quest_p5::Window g_p5_w;
uint64_t g_p5_frames = 0, g_p5_window_ns = 0, g_p5_serial = 0;
uint64_t g_p5_wrk_base[3] = {}, g_p5_foreign_base = 0;
uint32_t g_p5_logged = 0;  // rd_bad / misalign lines (first 16 per cvar setting)
std::unordered_set<uint64_t> g_p5_keys[3];  // census keys: this frame, one back, two back
bool g_p5_keys_live = false;
constexpr uint64_t kP5WindowNs = 5000000000ull;
constexpr uint32_t kP5LogMax = 16;

// QuestLeanExpandRecord (worker, bit 1 latched): the facts only the expansion knows.
inline void P5NoteExpand(const void* cmd, bool transient, bool vol) {
  g_p5_wk.note.cmd = cmd;
  g_p5_wk.note.transient = transient;
  g_p5_wk.note.vol = vol;
}

// retain_assembled, pipelined branch, right before assembly_frame_.push_back (worker, bit 1 latched).
template <typename Command>
void P5WorkerWrite(const Command& command) {
  P5WorkerState& wk = g_p5_wk;
  const bool timed = (++wk.n & 63u) == 0;
  const uint64_t t0 = timed ? QcpuNowNs() : 0;
  wk.asm_recs.recs.push_back(quest_p5::MakeRec<DrawIndexedPrimitiveCommand>(command, &wk.note));  // one store
  wk.note.cmd = nullptr;
  ++wk.writes;
  if (timed) {
    wk.ns += QcpuNowNs() - t0;
    ++wk.ns_n;
  }
}

// SwapAssemblyFrame (worker, recorder idle), right after current_frame_.swap(assembly_frame_): the records follow
// their frame. A new assembly (empty after the swap) latches bit 1; the recorder_sync swap pair keeps the flag of
// the partly assembled frame (the flags swap with the vectors).
void P5Swap(bool assembly_empty) {
  P5WorkerState& wk = g_p5_wk;
  const bool latch = assembly_empty && (REXCVAR_GET(gta4_quest_p5) & quest_p5::kBitRec) &&
                     !g_p5_auto_off.load(std::memory_order_relaxed);
  quest_p5::SwapRecs(wk.asm_recs, g_p5_frm, assembly_empty, latch);  // (host test part 10)
  if (assembly_empty) {
    wk.note.cmd = nullptr;
    if (latch && wk.asm_recs.recs.capacity() < 4096) [[unlikely]] wk.asm_recs.recs.reserve(4096);
  }
  if (wk.writes) [[unlikely]] {
    g_p5_wrk_tot_writes.fetch_add(wk.writes, std::memory_order_relaxed);
    g_p5_wrk_tot_ns.fetch_add(wk.ns, std::memory_order_relaxed);
    g_p5_wrk_tot_ns_n.fetch_add(wk.ns_n, std::memory_order_relaxed);
    wk.writes = wk.ns = wk.ns_n = 0;
  }
}

// ClearNativeFrameCommands (recorder, or the worker under recorder_sync): the frame's records go with it.
// The frame's per-frame flags end here too (a later RecordNativeFrame on the worker must not see them set; the
// recorder's QcpuRecFrameEnd, which may still run then, never reads them).
inline void P5Clear() {
  quest_p5::ClearRecs(g_p5_frm);
  g_p5_frame = g_p5_census = g_p5_mg = false;
  g_p5_mgate.FrameReset();
}

// nd_fog.inc NdFogPlanPrepare (PrepareFrameTextures: the recorder, or the worker on a foreign frame while the
// recorder is idle): the fog draw's lean texset was set (own_bindings: 0) or restored after its record was
// written. The record follows (quest_p5::PatchTexset); `hint` = the command's likely frame index.
inline void P5NoteTexsetEdit(const void* cmd, size_t hint, uint64_t texset) {
  if (!g_p5_frm.on) return;
  const size_t i = quest_p5::PatchTexset(g_p5_frm.recs, cmd, hint, texset);
  if (i != SIZE_MAX && t_p5_recorder) ++g_p5_w.c[quest_p5::kKeyEdit];  // (the window is the recorder's)
}

void P5WindowStart() {
  g_p5_w = quest_p5::Window{};
  g_p5_frames = 0;
  g_p5_window_ns = QcpuNowNs();
  g_p5_wrk_base[0] = g_p5_wrk_tot_writes.load(std::memory_order_relaxed);
  g_p5_wrk_base[1] = g_p5_wrk_tot_ns.load(std::memory_order_relaxed);
  g_p5_wrk_base[2] = g_p5_wrk_tot_ns_n.load(std::memory_order_relaxed);
  g_p5_foreign_base = g_p5_foreign.load(std::memory_order_relaxed);
}
void P5Print() {
  quest_p5::LineHead h;
  h.serial = ++g_p5_serial;
  h.seconds = double(QcpuNowNs() - g_p5_window_ns) / 1e9;
  h.frames = g_p5_frames;
  h.bits = g_p5_rec;
  h.chk = g_p5_chk;
  h.ucp = g_ucp_rec_mode;
  h.auto_off = g_p5_auto_off.load(std::memory_order_relaxed);
  h.wrk_writes = g_p5_wrk_tot_writes.load(std::memory_order_relaxed) - g_p5_wrk_base[0];
  h.wrk_ns = g_p5_wrk_tot_ns.load(std::memory_order_relaxed) - g_p5_wrk_base[1];
  h.wrk_ns_n = g_p5_wrk_tot_ns_n.load(std::memory_order_relaxed) - g_p5_wrk_base[2];
  g_p5_w.c[quest_p5::kForeign] = g_p5_foreign.load(std::memory_order_relaxed) - g_p5_foreign_base;
  QcpuLogLines({quest_p5::FormatLine(h, g_p5_w)});
}
void P5LogEvent(const std::string& what) {
  if (g_p5_logged >= kP5LogMax) return;
  ++g_p5_logged;
  QcpuLogLines({"GTA4CPU p5 EVENT " + what});
}

// QcpuRecFrameBegin (recorder, every job, after UcpRecLatch).
void P5RecLatch() {
  t_p5_recorder = true;
  const uint32_t bits = REXCVAR_GET(gta4_quest_p5) & quest_p5::kAllBits;
  const uint32_t chk = REXCVAR_GET(gta4_quest_p5_check) & quest_p5::kAllBits;
  const uint32_t period = std::max<uint32_t>(1u, REXCVAR_GET(gta4_quest_p5_period));
  if (bits != g_p5_cv_bits || chk != g_p5_cv_chk || period != g_p5_period) [[unlikely]] {
    if (g_p5_frames) P5Print();  // the old setting's window
    g_p5_cv_bits = bits;
    g_p5_cv_chk = chk;
    g_p5_period = period;
    g_p5_auto_off.store(false, std::memory_order_relaxed);
    g_p5_logged = 0;
    g_p5_keys_live = false;
    g_p5_chk_ctr = 0;
    g_p5_mgate.chk_ctr = 0;
    P5WindowStart();
  }
  g_p5_rec = g_p5_auto_off.load(std::memory_order_relaxed) ? (bits & quest_p5::kBitRec) : bits;
  g_p5_chk = chk;
}

// QcpuRecFrameEnd (recorder, every job, after E4EndFrame): AUTO-OFF and the 5 s line.
void P5RecEndFrame() {
  if (!(g_p5_cv_bits | g_p5_cv_chk)) [[likely]] return;
  ++g_p5_frames;
  if (quest_p5::BadCount(g_p5_w) >= 5 && !g_p5_auto_off.load(std::memory_order_relaxed)) [[unlikely]] {
    g_p5_auto_off.store(true, std::memory_order_relaxed);  // g_p5_rec drops bits 2 / 4 at the next latch
    QcpuLogLines({"GTA4CPU p5 AUTO-OFF field=" + quest_p5::FirstBad(g_p5_w) +
                  " bad=" + std::to_string(quest_p5::BadCount(g_p5_w))});
  }
  const uint64_t now = QcpuNowNs();
  if (now - g_p5_window_ns < kP5WindowNs) return;
  P5Print();
  P5WindowStart();
}

// RecordNativeFrame, before the record loop: true = this frame's records are valid (bits or checks on, the
// recorder thread, records latched for this frame, one per command). Resets the frame's marks and latches.
// The per-frame flags are reset first: on the worker (a foreign frame) the recorder may still be in its
// QcpuRecFrameEnd, which never touches them; nothing else of the recorder's is read there.
bool P5FrameBegin(size_t n, bool quiet) {
  g_p5_frame = g_p5_census = g_p5_mg = false;
  g_p5_mgate.FrameReset();
  g_p5_cls_cmd = nullptr;
  g_p5_cen_last = {};
  if (!t_p5_recorder) [[unlikely]] {
    if (g_p5_frm.on) g_p5_foreign.fetch_add(1, std::memory_order_relaxed);  // (the frame's own flag: worker-owned now)
    return false;
  }
  if (!(g_p5_rec | g_p5_chk)) [[likely]] return false;
  auto& c = g_p5_w.c;
  if (!g_p5_frm.on || g_p5_frm.recs.size() != n) {
    ++c[g_p5_frm.on ? quest_p5::kSizeMm : quest_p5::kNoRec];
    g_p5_keys_live = false;  // a gap in the census history
    return false;
  }
  ++c[quest_p5::kFramesRec];
  g_p5_frame = true;
  g_p5_quiet = quiet;
  g_p5_mg = ((g_p5_rec | g_p5_chk) & quest_p5::kBitMerge) != 0;
  g_p5_skip.assign(n, 0);
  g_p5_census = (g_p5_chk & quest_p5::kBitRec) != 0;
  if (g_p5_census) {
    if (!g_p5_keys_live) {
      for (auto& k : g_p5_keys) k.clear();
      g_p5_keys_live = true;
    } else {
      c[quest_p5::kKdSum] += g_p5_keys[0].size();
      ++c[quest_p5::kKdFrames];
      std::swap(g_p5_keys[2], g_p5_keys[1]);
      std::swap(g_p5_keys[1], g_p5_keys[0]);
      g_p5_keys[0].clear();
    }
  } else {
    g_p5_keys_live = false;
  }
  return true;
}

// The record loop's top (p5 frame): the record of command i, guarded by the owner array's address `cmd`
// (&current_frame_[i]: the command is not touched). A mismatch ends the frame's P5 (old path to its end).
inline const QuestRecDraw* P5LoopRd(size_t i, const void* cmd) {
  if (!g_p5_frame) [[unlikely]] return nullptr;
  const QuestRecDraw* r = g_p5_frm.recs.data() + i;
  if (i + 8 < g_p5_frm.recs.size()) {
    static_assert(sizeof(QuestRecDraw) == 128);  // two lines
    __builtin_prefetch(r + 8);
    __builtin_prefetch(reinterpret_cast<const uint8_t*>(r + 8) + 64);
  }
  g_p5_i = i;
  if (r->cmd != cmd || !(r->flags & quest_p5::kRdValid)) [[unlikely]] {
    ++g_p5_w.c[quest_p5::kMisalign];
    P5LogEvent("MISALIGN i=" + std::to_string(i) + " n=" + std::to_string(g_p5_frm.recs.size()));
    g_p5_frame = g_p5_census = false;
    return nullptr;
  }
  return r;
}

// R5 prefetch of command j (tier 4 / 2 / 1 ahead): true = a member a head already proved (bit 2): no prefetch.
inline bool P5PfSkip(const QuestRecDraw* rd, size_t j, uint32_t tier) {
  if (!rd || !(g_p5_rec & quest_p5::kBitLoop) || !g_p5_skip[j]) return false;
  ++g_p5_w.c[tier == 4 ? quest_p5::kPf4 : tier == 2 ? quest_p5::kPf2 : quest_p5::kPf1];
  return true;
}

// The loop top, the command reached (rd valid, a check bit on): every period-th command C-rd (check 1) and the
// loop type (check 2), with their negative controls. `skip`: the A-full head skipper NdAfLiveLoopTop is about to
// step (nullptr: no live run open).
template <typename Command, typename Skipper>
void P5CheckRec(const QuestRecDraw& rd, const Command& command, const Skipper* skip) {
  using namespace quest_p5;
  if (++g_p5_chk_ctr < g_p5_period) return;
  g_p5_chk_ctr = 0;
  auto& c = g_p5_w.c;
  if (g_p5_chk & kBitRec) {
    QuestRecDraw tmp;
    FillRec<DrawIndexedPrimitiveCommand>(command, nullptr, tmp);
    ++c[kRdN];
    const int f = CompareRec(rd, tmp);
    if (f >= 0) [[unlikely]] {
      ++g_p5_w.rd_bad[uint32_t(f)];
      ++c[kRdBadAny];
      P5LogEvent(std::string("RD_BAD field=") + kFieldNames[f] + " i=" + std::to_string(g_p5_i) +
                 " type=" + std::to_string(rd.type) + " flags=" + std::to_string(rd.flags));
    }
    if ((++g_p5_nc_ctr & 63u) == 0) {
      QuestRecDraw copy = tmp;
      const uint32_t k = g_p5_nc_k++ % kFieldCount;
      Mutate(copy, k);
      ++c[kNcPlanted];
      ++c[CompareRec(copy, tmp) == int(k) ? kNcCaught : kNcMiss];
    }
  }
  if (g_p5_chk & kBitLoop) {
    ++c[kSkipN];
    const uint32_t type = uint32_t(command.type);
    if (TypeBad(rd.type, type)) [[unlikely]] {
      ++c[kSkipBad];
      P5LogEvent("TYPE_BAD i=" + std::to_string(g_p5_i) + " rd=" + std::to_string(rd.type) +
                 " cmd=" + std::to_string(type));
    }
    // Controls (tnc): a planted wrong type must be flagged by the same predicate; with members pending, the
    // flipped marker-ness must change the head skipper's decision (else the type would not matter here).
    ++c[kTncPlanted];
    ++c[TypeControlCaught(rd.type, type) ? kTncCaught : kTncMiss];
    if (skip) {
      const int sk = SkipperTypeControl(*skip, &command, rd.type);
      if (sk >= 0) {
        ++c[kTncPlanted];
        ++c[sk ? kTncCaught : kTncMiss];
      }
    }
  }
}

// The loop top, an A-full member skipped (rd valid): the mark must be there (check 2).
inline void P5SkipNote(size_t i) {
  ++g_p5_w.c[quest_p5::kSkipRd];
  if ((g_p5_chk & quest_p5::kBitLoop) && !g_p5_skip[i]) [[unlikely]] ++g_p5_w.c[quest_p5::kAfmMiss];
}

// nd_af_head.inc, a head issued with its proven members (p5 frame): mark them.
inline void P5AfSkipMark(const std::vector<size_t>& indices) {
  for (const size_t i : indices) {
    if (i >= g_p5_skip.size()) continue;
    g_p5_skip[i] = 1;
    ++g_p5_w.c[quest_p5::kMark];
  }
}

// nd_af_block.inc NdAfBlockBeforeDraw, the run class computed (census on).
inline void P5NoteClass(const void* command, bool not_none) {
  g_p5_cls_cmd = command;
  g_p5_cls = not_none;
}

// The stream layout's content (census key only): the required-stream mask (the worker's hint when valid, as E4)
// and per stream stride / offset / stride words. Never a stream-set id or a buffer.
template <typename Command>
uint64_t P5LayoutHash(const Command& command) {
  using quest_p5::Mix;
  const auto* ps = command.pipeline_state.get();
  if (!ps) return 0;
  uint32_t mask = 0;
  const uint32_t hint = command.quest_required_streams;
  if ((hint & quest_p5::kHintComputed) && !(hint & quest_p5::kHintFailed) && command.quest_hint_state == ps) {
    mask = hint & quest_p5::kStreamMask;
  } else {
    for (uint32_t s = 0; s < kVertexStreamCount; ++s) mask |= uint32_t(ps->vertex_streams[s].buffer != 0) << s;
  }
  uint64_t h = Mix(quest_p5::kSeed + 1, mask);
  for (uint32_t m = mask; m; m &= m - 1) {
    const uint32_t s = uint32_t(std::countr_zero(m));
    const auto& v = ps->vertex_streams[s];
    h = Mix(Mix(h, uint64_t(s) | (uint64_t(v.stride) << 32)), uint64_t(v.offset));
    h = Mix(h, v.stride_words);
  }
  return h;
}

// RecordIndexedPrimitive, after the lean scope (census on): the draw's first failing admission predicate (the
// worker's from the record, else the recorder's) and its template key's presence one / two frames back.
template <typename Command, typename Target>
void P5Census(const Command& command, const Target& target, bool ps41, bool deferring, bool merged, bool ring_ok,
              bool oracle_ptr) {
  using namespace quest_p5;
  auto& c = g_p5_w.c;
  if (g_p5_i >= g_p5_frm.recs.size() || g_p5_frm.recs[g_p5_i].cmd != &command) {
    ++c[kCenOther];  // a copy, a replay or a head's member: not the loop's command
    return;
  }
  const QuestRecDraw& rd = g_p5_frm.recs[g_p5_i];
  uint8_t why = rd.why;
  if (!why) {
    const auto* ps = command.pipeline_state.get();
    const bool water = ps && ps->pixel_shader_resource && ps->pixel_shader_resource->water_surface;
    if (!g_p5_quiet) why = kWhyQuiet;
    else if (command.temporal_scene_binding || command.temporal_composite_mode || target.temporal_shader)
      why = kWhyTemporal;
    else if (ps41) why = kWhyPs41;
    else if (water) why = kWhyIsoShader;
    else if (g_p5_cls_cmd == &command && g_p5_cls) why = kWhyClass;
    else if (g_p5_cls_cmd != &command) why = kWhyClassUnk;
    else if (merged) why = kWhyMerged;
    else if (deferring) why = kWhyDeferring;
    else if (oracle_ptr) why = kWhyOraclePtr;
    else if (!ring_ok) why = kWhyRing;
  }
  CenEntry e;
  e.why = why;
  if (rd.why == kWhyNone || rd.why > kWhyNoLean) {  // a lean key exists
    const uint64_t k = KeyOf(rd, P5LayoutHash(command));
    g_p5_keys[0].insert(k);
    e.keyed = true;
    e.kp1 = g_p5_keys[1].count(k) != 0;
    e.kp2 = g_p5_keys[2].count(k) != 0;
  }
  CenCount(g_p5_w, g_p5_cen_last, g_p5_i, e);  // (once per loop index: host test part 12)
}

// The indexed merge scan of command i (p5 frame, bit 4 or check 4), before its loop: true = skip the scan (the
// next command's record proves a break of the first iteration). Never true without bit 4 or in a check
// iteration (the scan then runs and P5MergeAfter verifies it did not merge). Logic: quest_p5::MergeGate.
inline bool P5MergeSkip(size_t i, const void* next_cmd, const void* ps, const void* ss, const void* ib, uint32_t prim,
                        int32_t base, uint32_t next_start, uint32_t head_count) {
  const QuestRecDraw* next = g_p5_frame ? g_p5_frm.recs.data() + i + 1 : nullptr;
  return g_p5_mgate.Before(next, next_cmd, quest_p5::MergeHead{ps, ss, ib, prim, base, next_start, head_count},
                           (g_p5_rec & quest_p5::kBitMerge) != 0, (g_p5_chk & quest_p5::kBitMerge) != 0,
                           g_p5_period, g_p5_w);
}
// After the scan (P5MergeSkip returned false): merges seen; a check iteration's scan must not have merged.
inline void P5MergeAfter(size_t merged_count) {
  if (g_p5_mgate.After(merged_count, g_p5_w)) [[unlikely]]
    P5LogEvent("MERGE_FN i=" + std::to_string(g_p5_i) + " merged=" + std::to_string(merged_count));
}
}  // namespace
