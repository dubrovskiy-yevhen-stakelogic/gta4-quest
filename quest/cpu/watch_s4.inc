// Renderer glue of the buffer write-watch extension. Included by graphics_system.cpp inside
// rex::graphics::gta4_native after perf/k1_stats.inc. Std-only
// decisions: quest/cpu/watch_s4.h. The hooks (one line each, marked "S4") sit in QuestBufferWatchInvalidated,
// QuestBufferWatchArm, QuestBufferWatchRangeMatches, QuestBufferWatchOnPresent and CaptureBufferResource. The host
// test (quest/cpu/tests/watch_s4_tests.cpp) includes this file with shims.
//
// gta4_quest_watch_s4 (bits, hot reload, latched at each captured Present; 0 = every path as before). Acts only
// while gta4_quest_buffer_watch is latched on. Every answer CaptureBufferResource gives is today's answer as long
// as the watch is sound (every write to a proved buffer is stamped before it lands); see the doc, section 3:
//    1  re-prove one buffer larger than the 256 KiB re-proof budget (and at most 4 MiB) per frame (hole (a): such
//       a buffer, once its first-capture arm was refused or the watch was enabled after its first capture, was
//       never proved)
//    2  same-frame oracle: every gta4_quest_watch_s4_n-th skip also runs today's sampled compare and the full
//       compare (1 MiB per frame; the first pick of a frame up to 4 MiB; larger never). On a difference the
//       buffer is re-checked: no longer watch-clean -> or_race (a write raced the sample, it was stamped);
//       still clean -> or_bad_* and the watch is distrusted for the session (no more skips: today's path
//       everywhere). Either way today's answer is returned.
//    4  positive control: once per window a renderer-owned guest physical page (never seen by the title) is armed
//       through the watch and a worker thread writes one byte of it through its own alias (with the SDK's
//       all-alias watch, every other window through another alias, alternating between the two: pos_xalias); judged
//       a window later: the page was read-only before the write and its epoch is newer than the arm (pos_missed /
//       pos_unprot must be 0)
//    8  a dirty-flagged recapture (guest Unlock) whose matching entry is still watch-clean skips its full
//       compare (clean = the bytes equal the capture); sampled by the oracle like a skip (bit 2)
//   16  protection control: once per window one page of one skipped clean buffer (rotating over the skips of the
//       window and over the buffer's pages) is queried off the hot threads (proc/self/maps via QueryProtect) in all
//       three physical aliases and judged a window later against its write epoch: the proof's alias read-only =
//       protected; read-write with no newer epoch = a write there would be missed (pc_bad, must be 0); the other
//       aliases: without the SDK's all-alias watch counted only (pc_alias_rw is the SDK's normal state), with it
//       judged like the proof's alias (pc_alias_bad, must be 0)
// The SDK's all-alias watch (rex::runtime::g_physical_watch_all_aliases, gta4_quest_watch_alias_exact) adds
// alias_exact= to the line and its counters (sdk_*, rex::memory::g_physical_watch_stats; sdk_protfail must be 0).
// Counters always run while the watch is latched on (producer-local, no atomics, except the callback count).
// Line every 5 s (and on a change of watch / validate / bits) while the watch is on or the cvar is non-zero:
// "GTA4WATCH s4 ..." (logcat tag GTA4WATCH, quest_ws4::FormatLine).
REXCVAR_DEFINE_UINT32(gta4_quest_watch_s4, 3, "GTA IV/Graphics/Native Renderer",
                      "Stage 4 buffer write-watch extension (bits, with gta4_quest_buffer_watch): 1 re-prove "
                      "buffers over the re-proof budget, 2 same-frame oracle, 4 positive control, 8 recapture "
                      "compare skip, 16 page-protection control.")
    .range(0, 31)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_watch_s4_n, 256, "GTA IV/Graphics/Native Renderer",
                      "gta4_quest_watch_s4 bit 2: every N-th skip is also compared (same frame)")
    .range(1, 1u << 20)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
// Producer state (command_capture_mutex_, the thread that captures and presents).
uint32_t g_qws_bits = 0;
uint32_t g_qws_n = 64;
bool g_qws_distrust = false;  // session: the oracle found a change the watch missed
bool g_qws_big_used = false;  // this frame's bit-1 re-proof is armed
quest_ws4::Oracle g_qws_oracle;
uint64_t g_qws[quest_ws4::kCount] = {};
// QuestBufferWatchInvalidated (any thread, under the global critical region): callbacks since the last Present.
std::atomic<uint64_t> g_qws_callbacks{0};
// Window.
bool g_qws_window_open = false;
uint32_t g_qws_window_key = UINT32_MAX;  // watch | validate << 1 | bits << 2
uint32_t g_qws_window_seq = 0;           // windows closed (rotation of the bit-16 candidate)
std::chrono::steady_clock::time_point g_qws_window_start;
constexpr std::chrono::seconds kQwsWindow{5};
constexpr uint64_t kQwsOracleBytesPerFrame = 1u << 20;
constexpr uint32_t kQwsPageBytes = 1u << kQuestBufferWatchPageShift;
// Bit 16: the candidate (the target-th skip of the window, one rotating page of its buffer) and the query in flight.
struct QwsProtCandidate {
  const uint8_t* host = nullptr;  // the page in the proof's alias
  uint32_t guest_page = 0;        // its guest address
  uint32_t page = 0;              // physical page index
  uint64_t serial = 0;
};
QwsProtCandidate g_qws_pc_candidate;
QwsProtCandidate g_qws_pc_flight;
uint64_t g_qws_pc_target = 0;  // the candidate is the first skip of the window past this many
bool g_qws_pc_in_flight = false;
uint32_t g_qws_pc_aliases = 0;  // other aliases queried with the flight
bool g_qws_pc_exact = false;    // the SDK's all-alias watch was in effect when the flight was launched
// [0]: the proof's alias; [1], [2]: the other aliases. Written by the query task.
std::atomic<uint8_t> g_qws_pc_access[3] = {};
// Bit 4: the renderer-owned page and the control in flight.
struct QwsPos {
  uint32_t guest = 0;
  uint32_t physical = 0;
  uint8_t* host = nullptr;
  bool alloc_tried = false;
  bool in_flight = false;
  bool cross = false;  // the control in flight writes through another alias (all-alias watch)
  uint64_t serial = 0;
};
QwsPos g_qws_pos;
std::atomic<uint8_t> g_qws_pos_state{uint8_t(quest_ws4::PosState::kPending)};  // written by the worker

inline void QwsCount(quest_ws4::Counter c, uint64_t n = 1) {
  if (c < quest_ws4::kCount) g_qws[c] += n;
}
inline void QwsCountGate(quest_ws4::Reprove gate) { QwsCount(quest_ws4::GateCounter(gate)); }

inline void QwsLog(const std::string& line) {
#if REX_PLATFORM_ANDROID
  __android_log_write(ANDROID_LOG_WARN, "GTA4WATCH", line.c_str());
#else
  REXLOG_INFO("{}", line);
#endif
}

inline quest_ws4::ProtAccess QwsQueryProtect(const void* host) {
  size_t length = 0;
  ::rex::memory::PageAccess access = ::rex::memory::PageAccess::kNoAccess;
  if (!::rex::memory::QueryProtect(const_cast<void*>(host), length, access)) return quest_ws4::ProtAccess::kFailed;
  return access == ::rex::memory::PageAccess::kReadOnly    ? quest_ws4::ProtAccess::kReadOnly
         : access == ::rex::memory::PageAccess::kReadWrite ? quest_ws4::ProtAccess::kReadWrite
                                                           : quest_ws4::ProtAccess::kOther;
}

// The oracle's compare of one sample (a skip: `length` > 0, today's answer is the sampled compare; a recapture
// skip: `length` == 0, today's answer is the full compare). Returns the answer to give: true unless the oracle
// found a change, then today's answer. `still_clean()` re-runs QuestBufferWatchClean on the proof the skip used:
// a mismatch on a buffer no longer clean is a write that raced the sample (stamped before it landed), counted
// or_race; only a mismatch on a buffer still clean is a miss of the watch (or_bad_*, the session stops skipping).
template <typename StillClean>
inline bool QwsOracleSample(const char* kind, uint32_t handle, uint32_t guest_address, const uint8_t* guest,
                            const uint8_t* captured, uint32_t size, size_t offset, size_t length,
                            StillClean&& still_clean) {
  switch (g_qws_oracle.Next(g_qws_n, size, kQwsOracleBytesPerFrame)) {
    case quest_ws4::Pick::kNo: return true;
    case quest_ws4::Pick::kPending: QwsCount(quest_ws4::kOrPending); return true;
    case quest_ws4::Pick::kTooBig: QwsCount(quest_ws4::kOrTooBig); return true;
    case quest_ws4::Pick::kPick: break;
  }
  QwsCount(quest_ws4::kOrChecks);
  QwsCount(quest_ws4::kOrBytes, size);
  const bool sampled = !length || quest_ws4::EqualRange(guest, captured, size, offset, length);
  const bool full = quest_ws4::EqualFull(guest, captured, size);
  if (sampled && full) return true;
  // The bytes read above happen before the epochs read below (a write seen in the bytes was stamped first).
  std::atomic_thread_fence(std::memory_order_acquire);
  const bool clean = still_clean();
  QwsCount(quest_ws4::OracleMismatch(clean, sampled));
  if (!sampled && !full && clean) QwsCount(quest_ws4::kOrBadFull);  // both differed: count both
  if (clean) {
    static uint32_t logged = 0;  // producer only
    if (logged++ < 16) {
      REXLOG_ERROR(
          "gta4-quest-watch-s4: oracle ({}) found a change the watch missed: handle={:08X} address={:08X} "
          "size={} sampled={} full={}; today's answer used, skips off for this session",
          kind, handle, guest_address, size, sampled, full);
    }
    g_qws_distrust = true;
  }
  return length ? sampled : full;
}

// QuestBufferWatchRangeMatches, a clean proved buffer whose sampled compare is skipped. Returns the answer
// (true as before; with bit 2, today's answer when the oracle saw a change). `still_clean`: see QwsOracleSample.
template <typename Resource, typename Range, typename StillClean>
inline bool QwsOnSkip(const Resource& resource, const uint8_t* guest, uint32_t size, const Range& range,
                      StillClean&& still_clean) {
  QwsCount(quest_ws4::kSkipCalls);
  QwsCount(quest_ws4::kSkipBytes, range.length);
  if (!(g_qws_bits & (quest_ws4::kOracle | quest_ws4::kProtControl))) [[likely]] return true;
  if ((g_qws_bits & quest_ws4::kProtControl) && !g_qws_pc_candidate.host && guest && size &&
      g_qws[quest_ws4::kSkipCalls] > g_qws_pc_target) {
    const uint32_t physical = resource.quest_watch_physical;
    const uint32_t first = physical >> kQuestBufferWatchPageShift;
    const uint32_t pages = ((physical + (size - 1)) >> kQuestBufferWatchPageShift) - first + 1;
    const uint32_t k = quest_ws4::Mix(g_qws_window_seq * 2 + 1) % pages;
    const uint32_t lead = physical & (kQwsPageBytes - 1);
    g_qws_pc_candidate = {guest - lead + size_t(k) * kQwsPageBytes,
                          resource.guest_address - lead + k * kQwsPageBytes, first + k,
                          resource.quest_watch_serial};
  }
  if (!(g_qws_bits & quest_ws4::kOracle) || !guest) return true;
  return QwsOracleSample("skip", resource.handle, resource.guest_address, guest, resource.payload.data(), size,
                         range.offset, range.length, still_clean);
}

// CaptureBufferResource's full compare of a dirty-flagged recapture against its matching entry. `proved`: the
// entry lent its clean proof (arm_watch) and validate mode is off. Bit 8 off or not proved: today's compare.
// `still_clean`: QuestBufferWatchClean of the matching entry (see QwsOracleSample).
template <typename StillClean>
inline bool QwsRecaptureMatches(bool proved, uint32_t handle, uint32_t guest_address, const uint8_t* guest,
                                const uint8_t* captured, uint32_t size, StillClean&& still_clean) {
  if (!proved || !(g_qws_bits & quest_ws4::kRecaptureSkip) || g_qws_distrust) [[likely]]
    return NativeBufferShadowPayloadMatches(guest, captured, size);
  QwsCount(quest_ws4::kRecapSkip);
  QwsCount(quest_ws4::kRecapBytes, size);
  if (!(g_qws_bits & quest_ws4::kOracle)) return true;
  return QwsOracleSample("recapture", handle, guest_address, guest, captured, size, 0, 0, still_clean);
}

// The guest address of physical page `page` in the alias whose top 3 bits are `alias` (5: 0xA0, 6: 0xC0, 7: 0xE0;
// the 0xE0 heap starts at physical 0x1000 and is 0x1FD00000 long). 0: not mapped there.
inline uint32_t QwsAliasAddress(uint32_t alias, uint32_t page) {
  const uint32_t physical = page << kQuestBufferWatchPageShift;
  if (alias == 5) return 0xA0000000u + physical;
  if (alias == 6) return 0xC0000000u + physical;
  if (alias == 7 && physical >= 0x1000u && physical - 0x1000u < 0x1FD00000u) return 0xE0000000u + physical - 0x1000u;
  return 0;
}

// The SDK's all-alias watch counters since the last call into g_qws (kSdkAliasArm.. in PhysicalWatchStat order);
// add == false: discarded (a window opens).
inline void QwsTakeSdkStats(bool add) {
  static_assert(quest_ws4::kSdkProtFail - quest_ws4::kSdkAliasArm + 1 == ::rex::memory::kPwStatCount,
                "sdk_* counters mirror rex::memory::PhysicalWatchStat");
  for (uint32_t i = 0; i < ::rex::memory::kPwStatCount; ++i) {
    const uint64_t n = ::rex::memory::g_physical_watch_stats[i].exchange(0, std::memory_order_relaxed);
    if (add) g_qws[quest_ws4::kSdkAliasArm + i] += n;
  }
}

// QuestBufferWatchOnPresent, first thing (producer): the frame's counts into the window, the per-frame resets,
// the cvar latch, the 5 s line and the controls. `active` / `validate`: the latch of the frame that just ended.
// `page_epochs`: the watch's 4 KiB write epochs (null before the first latch on; non-null = the callback is
// registered). `serial`: buffer_watch_serial_. `mem`: the guest memory (rex::memory::Memory, or the host test's
// fake). `enqueue`: the renderer's deferred diagnostic queue (returns false when it dropped the task).
template <typename Counts, typename Mem, typename Enqueue>
void QwsOnPresent(bool active, bool validate, const Counts& c, const std::atomic<uint64_t>* page_epochs,
                  const std::atomic<uint64_t>& serial, Mem* mem, Enqueue&& enqueue) {
  using namespace quest_ws4;
  const uint64_t callbacks = g_qws_callbacks.exchange(0, std::memory_order_relaxed);
  if (active) {
    g_qws[kFrames] += 1;
    g_qws[kArms] += c.arms;
    g_qws[kValidated] += c.validated;
    g_qws[kMissed] += c.missed;
    g_qws[kFullChecked] += c.full_checked;
    g_qws[kMissedFull] += c.missed_full;
    g_qws[kDirty] += c.dirty;
    g_qws[kReproved] += c.reverified;
    g_qws[kRefused] += c.refused;
    g_qws[kCallbacks] += callbacks;
  }
  g_qws_big_used = false;
  g_qws_oracle.NewFrame();
  const uint32_t bits = REXCVAR_GET(gta4_quest_watch_s4) & kAllBits;
  g_qws_n = std::max<uint32_t>(1, REXCVAR_GET(gta4_quest_watch_s4_n));
  g_qws_bits = bits;
  if (!active && !bits && !g_qws_window_open) [[likely]] return;
  const uint32_t key = uint32_t(active) | uint32_t(validate) << 1 | bits << 2;
  const auto now = std::chrono::steady_clock::now();
  if (!g_qws_window_open) {
    g_qws_window_open = true;
    g_qws_window_key = key;
    g_qws_window_start = now;
    QwsTakeSdkStats(false);
    return;
  }
  const bool changed = key != g_qws_window_key;
  if (!changed && now - g_qws_window_start < kQwsWindow) return;
  const uint32_t window_bits = g_qws_window_key >> 2;
  // Bit 16: judge the query launched a window ago (the epoch read now: a write since then is legitimate).
  if (g_qws_pc_in_flight) {
    const auto access = ProtAccess(g_qws_pc_access[0].load(std::memory_order_acquire));
    if (access != ProtAccess::kPending) {
      const uint64_t epoch = page_epochs ? page_epochs[g_qws_pc_flight.page].load(std::memory_order_acquire) : 0;
      g_qws[kPcChecks] += 1;
      QwsCount(JudgeProt(access, epoch, g_qws_pc_flight.serial));
      for (uint32_t i = 1; i <= g_qws_pc_aliases; ++i)
        QwsCount(JudgeAlias(ProtAccess(g_qws_pc_access[i].load(std::memory_order_acquire)), g_qws_pc_exact, epoch,
                            g_qws_pc_flight.serial));
      g_qws_pc_in_flight = false;
    }
  }
  if (!g_qws_pc_in_flight && (window_bits & kProtControl) && g_qws_pc_candidate.host && page_epochs && mem) {
    g_qws_pc_flight = g_qws_pc_candidate;
    std::array<const void*, 3> hosts = {g_qws_pc_flight.host, nullptr, nullptr};
    uint32_t n = 0;
    for (uint32_t alias = 5; alias <= 7; ++alias) {
      if (alias == g_qws_pc_flight.guest_page >> 29) continue;
      if (const uint32_t address = QwsAliasAddress(alias, g_qws_pc_flight.page))
        hosts[1 + n++] = mem->template TranslateVirtual<const uint8_t*>(address);
    }
    g_qws_pc_aliases = n;
    g_qws_pc_exact = ::rex::memory::PhysicalWatchAllAliases();
    for (auto& a : g_qws_pc_access) a.store(uint8_t(ProtAccess::kPending), std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    g_qws_pc_in_flight = enqueue([hosts, n] {
      for (uint32_t i = 1; i <= n; ++i)
        g_qws_pc_access[i].store(uint8_t(QwsQueryProtect(hosts[i])), std::memory_order_release);
      g_qws_pc_access[0].store(uint8_t(QwsQueryProtect(hosts[0])), std::memory_order_release);  // last: "done"
    });
  }
  // Bit 4: judge the control launched a window ago, then launch the next one.
  if (g_qws_pos.in_flight) {
    const auto state = PosState(g_qws_pos_state.load(std::memory_order_acquire));
    if (state != PosState::kPending) {
      const uint64_t epoch =
          page_epochs ? page_epochs[g_qws_pos.physical >> kQuestBufferWatchPageShift].load(std::memory_order_acquire)
                      : 0;
      g_qws[kPosChecks] += 1;
      if (g_qws_pos.cross) QwsCount(kPosCross);
      Counter out[2];
      for (uint32_t i = 0, n = JudgePos(state, epoch, g_qws_pos.serial, out); i < n; ++i) QwsCount(out[i]);
      g_qws_pos.in_flight = false;
    }
  }
  if (!g_qws_pos.in_flight && (window_bits & kPosControl) && page_epochs && mem) {
    if (!g_qws_pos.guest && !g_qws_pos.alloc_tried) {
      g_qws_pos.alloc_tried = true;
      // One guest physical page of the system heap, owned by the renderer for the session: no title data.
      const uint32_t guest = mem->SystemHeapAlloc(kQwsPageBytes, kQwsPageBytes, ::rex::memory::kSystemHeapPhysical);
      const uint32_t physical = guest ? mem->GetPhysicalAddress(guest) : UINT32_MAX;
      if (guest && physical != UINT32_MAX && !(physical & (kQwsPageBytes - 1)) &&
          uint64_t(physical) + kQwsPageBytes <= kQuestBufferWatchPhysicalSpan) {
        g_qws_pos.guest = guest;
        g_qws_pos.physical = physical;
        g_qws_pos.host = mem->template TranslateVirtual<uint8_t*>(guest);
      }
    }
    if (!g_qws_pos.guest) {
      QwsCount(kPosInconclusive);
    } else {
      {
        // As QuestBufferWatchArm: the serial and the protection atomic against the callback.
        auto global_lock = ::rex::thread::global_critical_region::AcquireDirect();
        g_qws_pos.serial = serial.load(std::memory_order_relaxed);
        mem->EnablePhysicalMemoryAccessCallbacks(g_qws_pos.physical, kQwsPageBytes, true, false);
      }
      g_qws_pos_state.store(uint8_t(PosState::kPending), std::memory_order_release);
      uint8_t* host = g_qws_pos.host;
      // With the SDK's all-alias watch every other control writes through another alias of the page, alternating
      // between the two other aliases (window_seq 1, 5, 9 ...: the first, 3, 7, 11 ...: the second of 0xA0 /
      // 0xC0 / 0xE0 without the page's own): that write must fault, stamp and unwatch too (hole 1b closed).
      g_qws_pos.cross = ::rex::memory::PhysicalWatchAllAliases() && (g_qws_window_seq & 1);
      if (g_qws_pos.cross) {
        const uint32_t own = g_qws_pos.guest >> 29;
        const uint32_t first_other = own == 5 ? 6 : 5;
        const uint32_t second_other = own == 7 ? 6 : 7;
        const uint32_t other = QwsAliasAddress((g_qws_window_seq >> 1) & 1 ? second_other : first_other,
                                               g_qws_pos.physical >> kQuestBufferWatchPageShift);
        if (other) host = mem->template TranslateVirtual<uint8_t*>(other);
        else g_qws_pos.cross = false;
      }
      g_qws_pos.in_flight = enqueue([host] {
        const ProtAccess before = QwsQueryProtect(host);
        // The write the watch must see: through the page's own alias (or another one, above), so it faults on the
        // read-only page and the invalidation callback stamps the page before the write lands.
        volatile uint8_t* const byte = host;
        *byte = uint8_t(*byte + 1);
        g_qws_pos_state.store(uint8_t(before == ProtAccess::kReadOnly    ? PosState::kWroteProtected
                                      : before == ProtAccess::kReadWrite ? PosState::kWroteUnprotected
                                                                         : PosState::kWroteUnknown),
                              std::memory_order_release);
      });
      if (!g_qws_pos.in_flight) QwsCount(kPosInconclusive);
    }
  }
  g_qws_pc_candidate = {};
  // The next window's candidate: a rotating skip, within the skips this window had.
  const uint64_t skips = g_qws[kSkipCalls];
  ++g_qws_window_seq;
  g_qws_pc_target = skips ? Mix(g_qws_window_seq * 2) % skips : 0;
  const double seconds = std::chrono::duration<double>(now - g_qws_window_start).count();
  QwsTakeSdkStats(true);
  QwsLog(FormatLine(seconds, g_qws_window_key & 1, (g_qws_window_key >> 1) & 1, window_bits, g_qws_n,
                    g_qws_distrust, g_qws, ::rex::memory::PhysicalWatchAllAliases()));
  std::fill(std::begin(g_qws), std::end(g_qws), 0);
  g_qws_window_key = key;
  g_qws_window_start = now;
  if (!active && !bits) g_qws_window_open = false;
}
}  // namespace
