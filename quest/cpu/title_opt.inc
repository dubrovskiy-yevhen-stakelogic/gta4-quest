// Renderer glue of the title-thread lean-capture cuts. Included by graphics_system.cpp inside
// rex::graphics::gta4_native right after cpu/t4_cuts.inc (before lean/lean_builder.inc, which calls it; the
// type-dependent hooks are templates instantiated there). Std-only logic, the log format, the counters and the line:
// quest/cpu/title_opt.h (host test quest/cpu/tests/title_opt_tests.cpp).
//
// gta4_quest_title_opt (bits, hot reload, latched at the captured Present; default 0 = today's code, one predictable
// branch on a producer word per site):
//   1   L1  the constant ring prefix copy (C4) on the render worker: the producer logs the bank groups changed since
//            the bank's previous logged copy (QuestLeanApplyConstants ranges, the C1 changed groups, a compare
//            snapshot = all), the worker replays the log into per-bank mirrors and memcpys the same prefix to the
//            same ring offset before it expands the record (and the rest of a frame's log at its Present). Offset,
//            size, reuse, serials, hashes and the record are decided by the producer exactly as today. Every live
//            frame's log is self-contained (each bank's first entry in the frame is whole: a new generation at
//            every live open), so a fault stays inside one frame and no cross-frame order is assumed.
//            The producer's bookkeeping counters run only with bit 64 (the C1 marks: one vmaxv per run, the group
//            mask only for runs that changed).
//   2   L3a interned-object / stream-set ids by producer load + store (no RMW; one writer under the capture mutex)
//   4   L3b the per-draw ring-armed test reads a line-private mirror (relaxed; published before / cleared before the
//            real flag, so mirror => armed)
//   8   L2c texset hit: prefetch the stage resources' generation / protection-epoch lines that C5 reads
//   16  L5  t4 Y3b node prefetch after B3 (fixed state) instead of right after B1 (more distance from the slot
//            prefetch; only while gta4_quest_t4 bit 2 is on)
//   32  L4  inline word compare (QuestLeanKeyEquals: MRU / texset cache / intern Find keys; the targets raw words)
//   64  counters of the hint levers; 128 timing (ns per frame: producer C4 copy, C5 protect; worker replay)
// gta4_quest_title_opt_check N (hot reload; 0 off): the oracle. Every N-th L1 copy carries today's copy source (the
//   whole bank) in the log: the worker compares its mirror with it (mirror_bad) and the ring bytes it wrote with
//   today's bytes (ring_bad: a self-consistency check only, the same thread re-reads what it has just copied); every
//   N-th L3a id compares the counter with the producer's last store (id_bad); every N-th L3b test and L4 compare also
//   take today's path and compare (armed_bad, cmp_bad); always: entry sequence gaps / malformed entries / copies
//   outside the frame's ring segment (gap), deltas onto a mirror not rebuilt in the frame (unsynced). All must be 0.
//   With the check the decisions are today's (L3b, L4) where both are computed. The independent oracles of the ring
//   bytes (order and placement across threads) are the recorder's gta4_native_worker_constant_ring_validate (v_ring)
//   and lean O1 gta4_quest_lean_audit (v_o1: audited records whose constants part differs); both are counted into
//   this line while the bits are on and must be 0; every oracle run turns them on (quest/tools/nd/cpu_run.sh).
// gta4_quest_title_opt_nc (hot reload; never in fps runs; any bit = the check on every decision): 1 one changed C1
//   group per frame not marked, on a bank already logged in the frame (a real tracking fault: mirror_bad; healed by
//   the next frame's whole entries), 2 one byte of a check entry's reference flipped (ring_bad + mirror_bad), 4 a
//   foreign id RMW (id_bad), 8 a checked compare's reference inverted (cmp_bad), 16 a checked armed reference
//   inverted (armed_bad), 32 the worker skips one entry's ring memcpy whose stale bytes differ (a missing replay:
//   needs v_ring AND v_o1, i.e. ring_validate and lean_audit on). nc_miss: a requested control that was not reported
//   or never injected: must be 0. Each control is re-armed every frame until reported.
// Line (logcat GTA4CPU every ~5 s while the bits are not 0; a change flushes the old window):
//   GTA4CPU topt w= bits= chk= nc= s= frames= bad= | l1 <per frame> | hint <per frame> | t <us per frame>
//     | must ring_bad mirror_bad gap unsynced id_bad armed_bad cmp_bad v_ring v_o1 | chk l1 id armed cmp armed_lag
//     | nc mark_inj ref_inj id_inj cmp_inj armed_inj skip_inj miss | gauge chunks mirrors gen
//   (l1 entries / groups / log_kb / full / copies and w_entries / w_groups / w_ring_kb only with bit 64.)
REXCVAR_DEFINE_UINT32(gta4_quest_title_opt, 0, "GTA IV/Graphics/Native Renderer",
                      "Title lean-capture cuts (bits, exact): 1 constant ring copy on the render worker "
                      "(changed-group log + mirror), 2 ids without RMW, 4 ring-armed mirror line, 8 texset "
                      "protection prefetch, 16 Y3b node prefetch after B3, 32 inline key compare, 64 counters, "
                      "128 timing. GTA4CPU topt line every 5 s.")
    .range(0, 0xFF)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_title_opt_check, 0, "GTA IV/Graphics/Native Renderer",
                      "Oracle period N of gta4_quest_title_opt (every N-th copy / id / test / compare also "
                      "takes today's path and is compared; 0 off; costs CPU)")
    .range(0, 1u << 20)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_title_opt_nc, 0, "GTA IV/Graphics/Native Renderer",
                      "Negative controls of gta4_quest_title_opt (never with fps): 1 unmarked changed group, "
                      "2 flipped reference byte, 4 foreign id RMW, 8 inverted compare reference, 16 inverted "
                      "armed reference, 32 one skipped ring copy (needs ring_validate + lean_audit); any bit "
                      "checks every decision")
    .range(0, quest_topt::kNcAll)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
// Producer (game render thread, under command_capture_mutex_): the latch, phases, injections, counters.
struct TitleOptState {
  uint32_t bits = 0;   // latched, implemented bits only
  uint32_t check = 0;  // latched N
  uint32_t nc = 0;     // latched negative controls (0 while bits is 0)
  bool force = false;  // nc != 0
  uint32_t l1_phase = 0, cmp_phase = 0, armed_phase = 0;
  quest_topt::IdState id;
  uint32_t nc_mark_left = 0, nc_ref_left = 0, nc_id_left = 0, nc_cmp_left = 0, nc_armed_left = 0;
  quest_topt::Counts p{};
};
TitleOptState g_topt;
uint32_t g_topt_cvar_bits = 0, g_topt_cvar_nc = 0;
uint64_t g_topt_frames = 0, g_topt_window_ns = 0, g_topt_serial = 0;
// L1 (quest_topt::L1Producer: generation, entry sequence, mirror pair ids) and the largest log seen (chunks).
quest_topt::L1Producer g_topt_l1;
uint32_t g_topt_chunks = 0;
// Any thread (relaxed): the latched bits for the worker / recorder, the producer's request for negative control 32
// (the worker skips one ring copy, then clears it), the counters of the other threads.
std::atomic<uint32_t> g_topt_shared{0};
std::atomic<bool> g_topt_nc_skip{false};
std::array<std::atomic<uint64_t>, quest_topt::kCounterCount> g_topt_any{};
std::atomic<uint32_t> g_topt_mirror_count{0};
constexpr uint64_t kTitleOptWindowNs = 5000000000ull;

inline void TitleOptAnyAdd(quest_topt::Counter c, uint64_t n = 1) {
  g_topt_any[c].fetch_add(n, std::memory_order_relaxed);
}
inline void TitleOptCount(quest_topt::Counter c, uint64_t n = 1) {
  if (g_topt.bits & quest_topt::kCount) [[unlikely]] g_topt.p[c] += n;
}
// The independent oracles of the ring bytes, counted into the topt line while the bits are on (any thread; rare: a
// mismatch only). The recorder's ring_validate of a lean version (BindCommonDrawState) and a lean O1 audited record
// whose constants part differs (QuestLeanAuditO1).
inline void TitleOptNoteRingValidateMismatch() {
  if (g_topt_shared.load(std::memory_order_relaxed)) [[unlikely]] TitleOptAnyAdd(quest_topt::kVRing);
}
inline void TitleOptNoteO1ConstantsMismatch() {
  if (g_topt_shared.load(std::memory_order_relaxed)) [[unlikely]] TitleOptAnyAdd(quest_topt::kVO1);
}

// Render worker only: the replay state (quest_topt::L1Worker) and the mismatch lines logged.
quest_topt::L1Worker g_topt_worker;
uint32_t g_topt_worker_logged = 0;

void TitleOptWindowStart() {
  g_topt.p = {};
  g_topt_frames = 0;
  g_topt_window_ns = QcpuNowNs();
  for (auto& counter : g_topt_any) counter.store(0, std::memory_order_relaxed);
  g_topt.nc_mark_left = (g_topt.nc & quest_topt::kNcMark) ? 1u : 0u;
  g_topt.nc_ref_left = (g_topt.nc & quest_topt::kNcRef) ? 1u : 0u;
  g_topt.nc_id_left = (g_topt.nc & quest_topt::kNcId) ? 1u : 0u;
  g_topt.nc_cmp_left = (g_topt.nc & quest_topt::kNcCmp) ? 1u : 0u;
  g_topt.nc_armed_left = (g_topt.nc & quest_topt::kNcArmed) ? 1u : 0u;
  g_topt_nc_skip.store((g_topt.nc & quest_topt::kNcSkip) != 0, std::memory_order_relaxed);
}
void TitleOptPrint() {
  using namespace quest_topt;
  Counts c = g_topt.p;
  for (uint32_t i = 0; i < kCounterCount; ++i) c[i] += g_topt_any[i].load(std::memory_order_relaxed);
  c[kLogChunks] = g_topt_chunks;
  c[kMirrors] = g_topt_mirror_count.load(std::memory_order_relaxed);
  c[kGeneration] = g_topt_l1.generation;
  QcpuLogLines({FormatLine(++g_topt_serial, g_topt.bits, g_topt.check, g_topt.nc,
                           double(QcpuNowNs() - g_topt_window_ns) / 1e9, g_topt_frames, c)});
}
// The captured Present (producer, every frame, after T4ProducerPresent and before QuestLeanBeginProducerFrame): latch
// the bits for the next producer frame, the per-frame control re-arm, the 5 s line.
void TitleOptProducerPresent() {
  using namespace quest_topt;
  const uint32_t cvar_bits = REXCVAR_GET(gta4_quest_title_opt);
  const uint32_t check = REXCVAR_GET(gta4_quest_title_opt_check);
  const uint32_t cvar_nc = REXCVAR_GET(gta4_quest_title_opt_nc);
  if (cvar_bits != g_topt_cvar_bits || check != g_topt.check || cvar_nc != g_topt_cvar_nc) [[unlikely]] {
    if (g_topt.bits && g_topt_frames) TitleOptPrint();  // flush the old window
    g_topt_cvar_bits = cvar_bits;
    g_topt_cvar_nc = cvar_nc;
    g_topt.bits = cvar_bits & kImplemented;
    g_topt.check = check;
    g_topt.nc = g_topt.bits ? cvar_nc & kNcAll : 0u;
    g_topt.force = g_topt.nc != 0;
    g_topt.l1_phase = g_topt.cmp_phase = g_topt.armed_phase = 0;
    g_topt.id = {};  // the ids were RMWs (or not ours) until now: no expectation
    // (L1 coming on needs nothing here: every live frame starts a new generation, TitleOptBeginLiveFrame.)
    g_topt_shared.store(g_topt.bits, std::memory_order_relaxed);
    TitleOptWindowStart();
    return;
  }
  if (!g_topt.bits) [[likely]] return;
  ++g_topt_frames;
  // Controls not reported yet: one more injection this frame.
  if ((g_topt.nc & kNcMark) && !g_topt_any[kMirrorBad].load(std::memory_order_relaxed)) g_topt.nc_mark_left = 1;
  if ((g_topt.nc & kNcRef) && !g_topt_any[kRingBad].load(std::memory_order_relaxed)) g_topt.nc_ref_left = 1;
  if ((g_topt.nc & kNcId) && !g_topt.p[kIdBad]) g_topt.nc_id_left = 1;
  if ((g_topt.nc & kNcCmp) && !g_topt.p[kCmpBad]) g_topt.nc_cmp_left = 1;
  if ((g_topt.nc & kNcArmed) && !g_topt.p[kArmedBad]) g_topt.nc_armed_left = 1;
  if ((g_topt.nc & kNcSkip) && !(g_topt_any[kVRing].load(std::memory_order_relaxed) &&
                                 g_topt_any[kVO1].load(std::memory_order_relaxed))) {
    g_topt_nc_skip.store(true, std::memory_order_relaxed);
  }
  if (QcpuNowNs() - g_topt_window_ns < kTitleOptWindowNs) return;
  TitleOptPrint();
  TitleOptWindowStart();
}

// ---- L1 producer ----------------------------------------------------------------------------------------------------

// A shadow bank write while L1 is latched (QuestLeanApplyConstants, the delta's ranges; Delta: ConstantPayloadDelta).
template <typename Delta>
void TitleOptMarkDelta(uint64_t& dirty, const Delta& bank_delta) {
  for (const auto& range : bank_delta.ranges)
    dirty |= quest_topt::RangeGroups(uint32_t(range.destination_offset), uint32_t(range.byte_count));
}
// The live capture's C1: the groups whose bytes changed (QuestLeanSwapCopyRunChangedGroups). Negative control 1:
// the lowest changed group of one bank per frame stays unmarked, on a bank already logged whole in this frame (its
// mirror is then stale for the rest of the frame; a bank's first entry in a frame is whole and would hide it).
template <typename Shadow>
void TitleOptMarkChanged(Shadow& shadow, uint64_t vertex_changed, uint64_t pixel_changed) {
  if (g_topt.nc_mark_left) [[unlikely]] {
    const uint32_t generation = g_topt_l1.generation;
    uint64_t* const target = (vertex_changed && shadow.topt_gen[0] == generation) ? &vertex_changed
                             : (pixel_changed && shadow.topt_gen[1] == generation) ? &pixel_changed
                                                                                    : nullptr;
    if (target) {
      --g_topt.nc_mark_left;
      ++g_topt.p[quest_topt::kNcMarkInj];
      *target &= *target - 1;
    }
  }
  shadow.topt_dirty[0] |= vertex_changed;
  shadow.topt_dirty[1] |= pixel_changed;
}

// The live frame opens (QuestLeanBeginLiveFrame, the slot released by the worker): the slot's log and record ends,
// and a new generation: every bank's first entry in this frame carries the whole bank, so the frame's log does not
// depend on any earlier frame's (the worker's mirrors are rebuilt per frame; ~7.7 KB per device and frame).
template <typename Arena>
void TitleOptBeginLiveFrame(Arena& arena, uint32_t draws) {
  arena.topt_on = false;
  if (!(g_topt.bits & quest_topt::kL1Ring)) [[likely]] return;
  if (!arena.topt_log) arena.topt_log = std::make_unique<quest_topt::Log>();
  if (!arena.topt_log_end) arena.topt_log_end.reset(new uint32_t[draws]);
  g_topt_chunks = std::max(g_topt_chunks, arena.topt_log->chunks());
  arena.topt_log->Reset();
  g_topt_l1.NextGeneration();
  arena.topt_on = true;
}

// C4, a ring copy the producer decided (today: memcpy(ring + absolute, source, need)): one log entry instead
// (quest_topt::LogCopy). False: nothing logged (log full, a chunk not allocated, too many shadows): the caller copies
// as today and the bank's dirty groups stay for its next entry.
template <typename Shadow>
bool TitleOptLogCopy(quest_topt::Log& log, Shadow& shadow, uint32_t bank, const uint8_t* source, uint32_t bank_bytes,
                     uint64_t absolute, uint32_t need) {
  using namespace quest_topt;
  const bool check = (g_topt.check || g_topt.force) && CheckDue(g_topt.l1_phase, g_topt.check, g_topt.force);
  const LogCopyResult result =
      LogCopy(g_topt_l1, log, shadow, bank, source, bank_bytes, uint32_t(absolute), need, check);
  if (!result.logged) [[unlikely]] {
    ++g_topt.p[kFallback];
    if (g_topt.bits & kCount) ++g_topt.p[kCopiesTotal];
    return false;
  }
  if (check) [[unlikely]] {
    ++g_topt.p[kChkL1];
    if (g_topt.nc_ref_left && need) {  // negative control 2: the reference lies (its first byte; not yet published)
      --g_topt.nc_ref_left;
      ++g_topt.p[kNcRefInj];
      result.entry[result.bytes - bank_bytes] ^= 0x5Au;
    }
  }
  if (g_topt.bits & kCount) [[unlikely]] {  // bookkeeping only with bit 64 (no title cost by default)
    ++g_topt.p[kCopiesTotal];
    ++g_topt.p[kEntries];
    g_topt.p[kGroups] += uint64_t(std::popcount(result.groups));
    g_topt.p[kLogBytes] += result.bytes;
    if (result.full) ++g_topt.p[kFull];
  }
  return true;
}

// ---- L1 worker ------------------------------------------------------------------------------------------------------

// A check entry (quest_topt::CompareReference): mirror_bad / ring_bad (self-consistency), the first mismatches
// logged. A wrong mirror heals at the next live frame (every bank's first entry there is whole).
[[gnu::noinline]] void TitleOptWorkerCheck(const quest_topt::EntryHeader& header, const uint8_t* mirror,
                                           const uint8_t* reference, const uint8_t* ring) {
  using namespace quest_topt;
  uint32_t mirror_at = UINT32_MAX, ring_at = UINT32_MAX;  // (chk l1 counts the producer's check entries)
  CompareReference(header, mirror, reference, ring, mirror_at, ring_at);
  if (mirror_at == UINT32_MAX && ring_at == UINT32_MAX) [[likely]] return;
  if (mirror_at != UINT32_MAX) TitleOptAnyAdd(kMirrorBad);
  if (ring_at != UINT32_MAX) TitleOptAnyAdd(kRingBad);
  if (g_topt_worker_logged < 8) {
    ++g_topt_worker_logged;
    char b[220];
    std::snprintf(b, sizeof(b),
                  "GTA4CPU topt MISMATCH seq=%llu mirror=%u bank_bytes=%u need=%u off=%u flags=%u mirror_at=%d "
                  "ring_at=%d",
                  (unsigned long long)header.seq, header.mirror, header.bank_bytes, header.need, header.ring_offset,
                  header.flags, mirror_at == UINT32_MAX ? -1 : int(mirror_at),
                  ring_at == UINT32_MAX ? -1 : int(ring_at));
    QcpuLogLines({b});
  }
}

// Render worker: the frame's log replayed up to `end` (a record's end before its expansion; the whole log at the
// frame's Present): quest_topt::Replay (each entry's groups into its mirror, then the prefix to its ring offset,
// which must lie in [ring_lo, ring_hi), the frame's producer ring segment). `record`: a record's replay (the negative
// control 32 skips a copy only there, where the record about to be expanded and audited reads it).
template <typename Arena>
void TitleOptWorkerReplay(const Arena& arena, uint32_t frame, uint32_t end, uint8_t* ring, uint64_t ring_lo,
                          uint64_t ring_hi, bool record) {
  using namespace quest_topt;
  if (!arena.topt_log) [[unlikely]] return;
  if (g_topt_worker.frame == frame && g_topt_worker.cursor >= end) return;  // nothing new (most records)
  const uint32_t shared = g_topt_shared.load(std::memory_order_relaxed);
  const bool timed = shared & kTime;
  const uint64_t t0 = timed ? QcpuNowNs() : 0;
  uint32_t skip_ring = record && g_topt_nc_skip.load(std::memory_order_relaxed) ? 1u : 0u;
  ReplayStats stats;
  Replay(g_topt_worker, *arena.topt_log, frame, end, ring, ring_lo, ring_hi, skip_ring, stats,
         [ring](const EntryHeader& header, const uint8_t* mirror, const uint8_t* reference) {
           TitleOptWorkerCheck(header, mirror, reference, ring);
         });
  if (stats.gaps | stats.unsynced) [[unlikely]] {
    // Never expected; confined to this frame (the next live frame rebuilds every mirror it uses).
    if (stats.gaps) TitleOptAnyAdd(kGap, stats.gaps);
    if (stats.unsynced) TitleOptAnyAdd(kUnsynced, stats.unsynced);
    if (g_topt_worker_logged < 8) {
      ++g_topt_worker_logged;
      char b[160];
      std::snprintf(b, sizeof(b), "GTA4CPU topt GAP frame=%u end=%u cursor=%u gaps=%llu unsynced=%llu", frame, end,
                    g_topt_worker.cursor, (unsigned long long)stats.gaps, (unsigned long long)stats.unsynced);
      QcpuLogLines({b});
    }
  }
  if (stats.skip_inj) [[unlikely]] {
    g_topt_nc_skip.store(false, std::memory_order_relaxed);
    TitleOptAnyAdd(kNcSkipInj, stats.skip_inj);
  }
  if (stats.new_mirrors) g_topt_mirror_count.fetch_add(uint32_t(stats.new_mirrors), std::memory_order_relaxed);
  if (shared & kCount) [[unlikely]] {  // bookkeeping only with bit 64 (no worker RMWs per record by default)
    TitleOptAnyAdd(kWEntries, stats.entries);
    TitleOptAnyAdd(kWGroups, stats.groups);
    TitleOptAnyAdd(kWRingBytes, stats.ring_bytes);
  }
  if (timed) TitleOptAnyAdd(kWNs, QcpuNowNs() - t0);
}
// Render worker, a Present closing lean frame `frame` (before the frame is released to the producer): the rest of
// that frame's log.
template <typename Arena>
void TitleOptWorkerFrameEnd(const Arena& arena, uint32_t frame, uint8_t* ring, uint64_t ring_lo, uint64_t ring_hi) {
  if (!arena.topt_on || arena.frame != frame || !arena.topt_log) [[likely]] return;
  TitleOptWorkerReplay(arena, frame, arena.topt_log->cursor(), ring, ring_lo, ring_hi, false);
  TitleOptAnyAdd(quest_topt::kWFrames);
}

// ---- L3a / L3b / L4 / L2c / L5 --------------------------------------------------------------------------------------

// L3a: an id (bit on; QuestLeanNextId in lean_builder.inc keeps today's fetch_add with it off).
inline uint64_t TitleOptNextId(std::atomic<uint64_t>& next) {
  using namespace quest_topt;
  const bool check = CheckDue(g_topt.id.phase, g_topt.check, g_topt.force);
  bool inject = false;
  if (check && g_topt.nc_id_left) [[unlikely]] {
    --g_topt.nc_id_left;
    ++g_topt.p[kNcIdInj];
    inject = true;
  }
  bool bad = false;
  const uint64_t id = NextId(next, g_topt.id, check, inject, bad);
  if (check) [[unlikely]] {
    ++g_topt.p[kChkId];
    if (bad) ++g_topt.p[kIdBad];
  }
  TitleOptCount(kIds);
  return id;
}

// L3b: the ring-armed test of phase A (bit on). `mirror` is published after / cleared before `armed`.
inline bool TitleOptArmed(const std::atomic<bool>& mirror, const std::atomic<bool>& armed) {
  using namespace quest_topt;
  const bool fast = mirror.load(std::memory_order_relaxed);
  if (!CheckDue(g_topt.armed_phase, g_topt.check, g_topt.force)) [[likely]] return fast;
  ++g_topt.p[kChkArmed];
  const bool today = armed.load(std::memory_order_acquire);
  bool reference = today, injected = false;
  if (g_topt.nc_armed_left) [[unlikely]] {  // negative control 16: the comparison's reference inverted (only)
    --g_topt.nc_armed_left;
    ++g_topt.p[kNcArmedInj];
    reference = !reference;
    injected = true;
  }
  if (fast != reference) {
    // The mirror says armed while the flag is not: never allowed (mirror => armed). The other way round is an arming
    // / disarming in flight (informational), except for the injected call, where any difference is the report.
    if (fast || injected) ++g_topt.p[kArmedBad];
    else ++g_topt.p[kArmedLag];
  }
  return today;  // a checked test decides as today
}

// L4: equal keys (bit on): the inline compare; a checked call also runs today's memcmp and decides by it.
inline bool TitleOptBytesEqual(const void* a, const void* b, size_t bytes) {
  using namespace quest_topt;
  const bool fast = BytesEqual(a, b, bytes);
  TitleOptCount(kCmpCalls);
  if (!CheckDue(g_topt.cmp_phase, g_topt.check, g_topt.force)) [[likely]] return fast;
  ++g_topt.p[kChkCmp];
  const bool today = std::memcmp(a, b, bytes) == 0;
  bool reference = today;
  if (g_topt.nc_cmp_left) [[unlikely]] {  // negative control 8: the comparison's reference inverted (only)
    --g_topt.nc_cmp_left;
    ++g_topt.p[kNcCmpInj];
    reference = !reference;
  }
  if (fast != reference) ++g_topt.p[kCmpBad];
  return today;  // a checked compare decides as today
}
inline bool TitleOptKeyEquals(const uint32_t* key, size_t key_words, const uint32_t* words, size_t count) {
  return key_words == count && TitleOptBytesEqual(key, words, count * sizeof(uint32_t));
}

// L2c: a texset hit whose generations C5 will publish: the stage resources' lines QuestProducerProtect reads (the
// generation near the front, the producer protection epoch at the end). A hint (PRFM never faults; a resource is
// dereferenced only after the repin's weak lock or its capture's own pin).
template <typename Texset>
void TitleOptPrefetchProtect(const Texset& texset) {
  uint32_t n = 0;
  for (const auto& stage : texset.stages) {
    if (!stage.resource) continue;
    __builtin_prefetch(&stage.resource->generation);
    __builtin_prefetch(&stage.resource->quest_producer_protection_epoch);
    ++n;
  }
  TitleOptCount(quest_topt::kPfProtect, n);
}

// Timing (bit 128): ns of a producer region added to a counter at scope end.
struct TitleOptTimer {
  quest_topt::Counter counter;
  uint64_t t0;
  explicit TitleOptTimer(quest_topt::Counter c)
      : counter(c), t0((g_topt.bits & quest_topt::kTime) ? QcpuNowNs() : 0) {}
  ~TitleOptTimer() {
    if (t0) [[unlikely]] g_topt.p[counter] += QcpuNowNs() - t0;
  }
  TitleOptTimer(const TitleOptTimer&) = delete;
  TitleOptTimer& operator=(const TitleOptTimer&) = delete;
};
}  // namespace
