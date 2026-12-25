// Telemetry and oracle scaffolding on the CURRENT path. Nothing here changes
// what is captured, assembled or recorded; with gta4_quest_lean_stats 0 (the
// default) none of it runs (the per-draw hooks are one latched-integer test).
//
// Included by graphics_system.cpp inside namespace rex::graphics::gta4_native,
// after the class definition (member definitions of Gta4NativeGraphicsSystem).
//
// What it measures (logcat tag GTA4Lean, every ~5 s while enabled):
//  * key-repeat telemetry over lean candidates: how often targets / fixed
//    state / material (VS, PS, vdecl, strides) / texture set / stream set
//    repeat the previous draw, an earlier draw of the same frame, or a draw of
//    the previous frame; the lean keys are modelled as the producer would
//    build them (raw words + global capture epochs), with raw-only variants;
//  * share of dynamic texture stages (resolve / depth / shadow / packed);
//  * mean constant upload prefix, and the constant-ring volume per frame a
//    producer-side ring would need WITHOUT content dedupe (rewrite on bank
//    change only) against the 7 MB producer part of a segment;
//  * share of lean candidates (non-UP, LightingContext role none, no
//    temporal instance, no fire/TV/phone/gpu-pass envelope) and its breakdown;
//  * O8 key correctness, on lean candidates only: a repeated key must give the
//    same computed outputs (targets -> descriptors, fixed raw words -> decode /
//    recorded hash / memo signature, material -> shaders, masks, prefixes,
//    required streams, texture set -> generations, stream set -> generations +
//    content hashes; recorder: (material, memo signature, targets, primitive,
//    restart inputs, rendering context, lookup lifetime) -> VkPipeline in a
//    frame, texture set by generations -> realized views / samplers /
//    realization in a frame and, for static sets keyed with the images'
//    lifetimes, across frames); cross-frame pipeline changes are reported
//    apart (key-incomplete vs host_epoch). Totals are kept for the session;
//  * O7 frame-protocol counters (command types per frame, assembled-frame
//    bounds, release effects, TextureLock flushes and guest copies, guest
//    frame-complete signal order, queued presents, generation growth) and a
//    per-frame protocol digest;
//  * the go/no-go line of the plan (candidates >= 75 %, in-frame repeat of
//    material / fixed / texture set >= 85 %, ring fits 7 MB, O8 = 0) judged on
//    the session totals, NO-GO for good after any O8 violation, NO-GO while a
//    gating O8 table has under 10 % repeats (coverage LOW); a second line with
//    the raw (epoch-free) texture set separates epoch-model failures;
//  * a P1 p: the register file's VS/PS / texture / stream / IB handles against
//    the Set* stream, split direct draws / cached-list replays.
//
// Key fix (before P2) the lean keys the P2 builder will intern on, measured
// beside the P0 ones (kept for comparison):
//  * texset-h / streams-h: per-HANDLE capture epochs (QuestLeanHandleEpochTable)
//    instead of the global texture/buffer epochs. A handle's epoch is bumped by
//    ForgetTextureCapture / ForgetBufferCapture of THAT handle (unlock-dirty,
//    release, CreateResolvedTextureResource, RegisterVirtualResource, the
//    vertex-texture recheck, vector-font registration, slot32 drain), by the
//    CPU-texture eviction and the buffer reclamation of that handle; device
//    teardown (DeviceDestroyed, DestroyDevice) bumps a reset counter folded
//    into every key. A packed-depth alias also keys on its depth source's
//    epoch. The producer reads each handle's epoch right before its capture
//    and again at the end of the command (moved: key invalid, no O8);
//  * texset-hs: the same over STATIC stages only (not GPU-produced, not a
//    packed alias); O8 'texset-s-xf' keys it WITHOUT the frame (gating: the
//    sticky slots of P4a reuse static texture sets across frames). Draws with
//    no static stage are left out of it (their key would be a constant);
//  * stage-xf (gating, per stage, no frame): (stage, handle, 24-byte fetch,
//    the handle's epoch, session, resets) -- built on the producer from the
//    scratch, never from what the capture returned -- -> (dynamic class,
//    generation if static, packed depth source handle); a packed alias also
//    keys (that + source handle + source epoch) -> source generation. It
//    catches a stage that switches static <-> dynamic under one key, which
//    the set-level texset-s-xf cannot see (its key depends on the class);
//  * targets: the 5 captured descriptors' words (targets-full: handle, flags,
//    base, address, packed dimensions, format), not only quest_surface_epoch_;
//    O8 'targets-rt' (recorder, gating): (descriptor words, attachment usage,
//    scene sample override, presenter view + extent, the surface epoch the
//    recorder resolved under, recorded frame) -> resolved NativeRenderingTarget
//    (everything but the views); a violation whose Set-time descriptors
//    differed is counted apart ("set-diff"). Only FULL resolutions are
//    checked: a gta4_quest_target_memo=2 hit is keyed exactly like this table,
//    so it could never fail; those binds are counted "memo-served" and make
//    targets-rt coverage LOW in go/no-go(handle) (run with target_memo 0/1);
//  * the first producer frame after an off->on switch is left out of the
//    worker's O8 tables (another thread may still read the flag as off and
//    miss a per-handle event then);
//  * dynamic stages (GPU-produced: resolve / depth / shadow, packed aliases,
//    reflection images, resolve-swap participants of the recorded frame) are
//    left out of the recorder's view checks 'views-s' (in-frame, per resolve
//    interval) and 'views-s-xf' (across frames, keyed with each image's
//    descriptor lifetime); they are counted apart (and their in-frame view
//    changes, 'views-d', are informational), so O8 measures key correctness
//    of static stages only.
// The verdict is printed three ways: "go/no-go(handle)" on the new keys and
// gates, "go/no-go(P0)" exactly as before (global epochs, all-stage views),
// and "go/no-go(P0 raw)".
// Mode 2 also folds CanonicalDrawDigest (quest/oracle/draw_digest.inc) of every
// draw into a per-frame digest (its cost only: the digest holds per-occurrence
// ids and generations, so the fold is never stable across frames).
//
// It also holds the plan's "TranslateVirtual debug assert" scaffold: lean
// worker/recorder code (P3) wraps itself in QuestLeanNoGuestReadScope, and every
// guest-memory entry point of the renderer calls QuestLeanGuestAccess.

REXCVAR_DEFINE_UINT32(gta4_quest_lean_stats, 0, "GTA IV/Graphics/Native Renderer",
                      "P0 lean telemetry and oracles on the current path, no behaviour "
                      "change: 0 off, 1 key-repeat telemetry + O7/O8 counters (logcat GTA4Lean "
                      "every ~5 s), 2 also CanonicalDrawDigest of every draw. Latched per frame")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {

constexpr const char* kQuestLeanLogTag = "GTA4Lean";
constexpr double kQuestLeanReportSeconds = 5.0;
// The producer part of a constant-ring segment in the plan (8 segments,
// producer [0, 7 MB), worker [7, 10 MB)).
constexpr double kQuestLeanRingBudgetBytes = 7.0 * 1024.0 * 1024.0;

void QuestLeanLog(const std::string& line) {
#if REX_PLATFORM_ANDROID
  __android_log_write(ANDROID_LOG_INFO, kQuestLeanLogTag, line.c_str());
#else
  REXLOG_INFO("{}: {}", kQuestLeanLogTag, line);
#endif
}

// Order-dependent combination (splitmix64 finalizer); never 0.
constexpr uint64_t QuestLeanMix(uint64_t hash, uint64_t value) {
  uint64_t x = hash ^ (value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2));
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  x ^= x >> 31;
  return x ? x : 1;
}

template <typename T>
uint64_t QuestLeanHandleBits(const T& handle) {
  static_assert(sizeof(T) <= sizeof(uint64_t) && std::is_trivially_copyable_v<T>);
  uint64_t bits = 0;
  std::memcpy(&bits, &handle, sizeof(T));
  return bits;
}

uint64_t QuestLeanHash(const void* data, size_t size, uint64_t seed = 0) {
  const uint64_t hash = XXH3_64bits_withSeed(data, size, seed);
  return hash ? hash : 1;
}

double QuestLeanPercent(uint64_t part, uint64_t whole) {
  return whole ? 100.0 * double(part) / double(whole) : 0.0;
}

double QuestLeanPer(uint64_t value, uint64_t frames) {
  return frames ? double(value) / double(frames) : 0.0;
}

constexpr uint32_t QuestLeanGateBit(size_t gate) { return uint32_t{1} << gate; }

}  // namespace

// Counters shared across threads; the recorder flushes its own once per
// recorded frame, the producer once per captured Present.
enum QuestLeanCount : size_t {
  kQuestLeanRecFrames,
  kQuestLeanRecBinds,
  kQuestLeanRecKeyed,
  kQuestLeanRecPipelineChecks,
  kQuestLeanRecPipelineRepeats,
  kQuestLeanRecPipelineViolations,
  kQuestLeanRecViewChecks,
  kQuestLeanRecViewRepeats,
  kQuestLeanRecViewViolations,
  kQuestLeanRecViewXfChecks,
  kQuestLeanRecViewXfRepeats,
  kQuestLeanRecViewXfChanges,
  // Cross-frame pipeline (informational): key without the frame and the
  // pipeline lookup lifetime; a change is a host_epoch event when the lifetime
  // moved, else the key is incomplete (or a pipeline was rebuilt).
  kQuestLeanRecPipelineXfChecks,
  kQuestLeanRecPipelineXfRepeats,
  kQuestLeanRecPipelineXfKeyIncomplete,
  kQuestLeanRecPipelineXfHostEpoch,
  kQuestLeanRecNonCandidateBinds,
  kQuestLeanSignals,          // SignalGuestFrameComplete calls
  kQuestLeanSignalsAdvanced,  // ... that advanced the guest's completed frame
  kQuestLeanSignalsEqual,     // ... for the frame already completed
  kQuestLeanSignalsOlder,     // ... for an older frame (ignored by the guard)
  kQuestLeanQueuedPresentsMax,   // gauge: highest queued_title_presents_ seen
  kQuestLeanQueuedPresentsOver,  // above MaxQueuedTitlePresents() (must stay 0)
  kQuestLeanProducerFrames,
  kQuestLeanTextureGenerations,  // next_texture_generation_ growth
  kQuestLeanBufferGenerations,   // next_buffer_generation_ growth
  kQuestLeanGuestReadViolations,  // guest access inside a lean scope (must stay 0)
  kQuestLeanGuestWritesInScope,   // allowed guest writes inside a lean scope (info)
  // Producer, per draw: the register file's VS/PS slots against the handles
  // the Set* stream delivered (producer_device_shader_states_), direct draws
  // and cached-list replays (whose ScopedReplayDrawState installs a snapshot
  // of [0x28A0, 0x319C), shader/target/stream/texture slots included).
  kQuestLeanRegfileDraws,
  kQuestLeanRegfileShaderDiffs,
  kQuestLeanRegfileReplayDraws,
  kQuestLeanRegfileReplayShaderDiffs,
  // Key fix, recorder: targets-rt (in-frame, gating; set-diff: violations whose
  // Set-time RT/DS descriptors differed) and its cross-frame twin (info).
  kQuestLeanRecTargetChecks,
  kQuestLeanRecTargetRepeats,
  kQuestLeanRecTargetViolations,
  kQuestLeanRecTargetSetDiffs,
  kQuestLeanRecTargetXfChecks,
  kQuestLeanRecTargetXfRepeats,
  kQuestLeanRecTargetXfChanges,
  kQuestLeanRecTargetMemoServed,  // binds whose target came from a T5 (c) memo hit (mode 2)
  kQuestLeanRecTargetFull,        // binds whose target came from a full resolution
  kQuestLeanRecTargetUnpaired,    // binds with no resolution noted for this command
  // ... static-stage views in-frame / across frames (gating), dynamic-stage
  // views in-frame (info), and the stage classification.
  kQuestLeanRecViewStaticChecks,
  kQuestLeanRecViewStaticRepeats,
  kQuestLeanRecViewStaticViolations,
  kQuestLeanRecViewStaticXfChecks,
  kQuestLeanRecViewStaticXfRepeats,
  kQuestLeanRecViewStaticXfChanges,
  kQuestLeanRecViewDynamicChecks,
  kQuestLeanRecViewDynamicRepeats,
  kQuestLeanRecViewDynamicChanges,
  kQuestLeanRecStagesStatic,
  kQuestLeanRecStagesDynamic,
  kQuestLeanRecStagesReflectionOnly,  // dynamic only because the image is a reflection
  kQuestLeanRecStagesSwapOnly,        // dynamic only because the image swaps this frame
  kQuestLeanRecBindsDynamic,          // keyed binds with at least one dynamic stage
  // Key fix, any thread: per-handle epoch events (bumps) and resets.
  kQuestLeanTextureEpochEvents,
  kQuestLeanBufferEpochEvents,
  kQuestLeanEpochResets,
  kQuestLeanCountCount,
};
std::array<std::atomic<uint64_t>, kQuestLeanCountCount> g_quest_lean_counts{};
// The render worker's latch (it reports); read by the hooks of other threads.
std::atomic<bool> g_quest_lean_stats_on{false};

void QuestLeanAdd(QuestLeanCount count, uint64_t value = 1) {
  if (value) g_quest_lean_counts[count].fetch_add(value, std::memory_order_relaxed);
}

uint64_t QuestLeanTake(QuestLeanCount count) {
  return g_quest_lean_counts[count].exchange(0, std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------
// TranslateVirtual debug-assert scaffold (plan, "Conventions"): on the lean
// paths of the worker and the recorder, content is defined only by what the
// producer captured, so no guest memory may be read there. Lean code (P3+)
// opens a QuestLeanNoGuestReadScope; the renderer's guest-memory entry points
// (captures, surface descriptors, frame-complete signal, TextureLock readback)
// call QuestLeanGuestAccess, which counts (and logs the first 16) accesses made
// inside such a scope. Off (no scope anywhere) it is one relaxed load.
// ---------------------------------------------------------------------------
std::atomic<uint32_t> g_quest_lean_guard_armed{0};  // open scopes, any thread
thread_local uint32_t t_quest_lean_no_guest_reads = 0;

class QuestLeanNoGuestReadScope {
 public:
  explicit QuestLeanNoGuestReadScope(bool active = true) : active_(active) {
    if (!active_) return;
    ++t_quest_lean_no_guest_reads;
    g_quest_lean_guard_armed.fetch_add(1, std::memory_order_relaxed);
  }
  ~QuestLeanNoGuestReadScope() {
    if (!active_) return;
    --t_quest_lean_no_guest_reads;
    g_quest_lean_guard_armed.fetch_sub(1, std::memory_order_relaxed);
  }
  QuestLeanNoGuestReadScope(const QuestLeanNoGuestReadScope&) = delete;
  QuestLeanNoGuestReadScope& operator=(const QuestLeanNoGuestReadScope&) = delete;

 private:
  bool active_;
};

[[gnu::noinline, gnu::cold]] void QuestLeanGuestReadViolation(const char* site) {
  const uint64_t count =
      g_quest_lean_counts[kQuestLeanGuestReadViolations].fetch_add(1, std::memory_order_relaxed) +
      1;
  if (count <= 16) {
    QuestLeanLog(fmt::format("ASSERT guest-read site={} inside a lean worker/recorder scope (#{})",
                             site, count));
  }
}

inline void QuestLeanGuestAccess(const char* site) {
  if (g_quest_lean_guard_armed.load(std::memory_order_relaxed) && t_quest_lean_no_guest_reads)
    QuestLeanGuestReadViolation(site);
}

// Guest writes the lean worker must keep performing (the frame-complete
// signal, which also reads the word it advances): counted, never asserted.
inline void QuestLeanGuestWrite(const char* site) {
  (void)site;
  if (g_quest_lean_guard_armed.load(std::memory_order_relaxed) && t_quest_lean_no_guest_reads)
    g_quest_lean_counts[kQuestLeanGuestWritesInScope].fetch_add(1, std::memory_order_relaxed);
}

// O7: every guest frame-complete signal (SignalGuestFrameComplete), with the
// guest's completed frame it found.
void QuestLeanNoteFrameSignal(uint32_t frame, uint32_t current) {
  if (!g_quest_lean_stats_on.load(std::memory_order_relaxed)) return;
  QuestLeanAdd(kQuestLeanSignals);
  if (current == 0 || int32_t(frame - current) > 0) QuestLeanAdd(kQuestLeanSignalsAdvanced);
  else if (frame == current) QuestLeanAdd(kQuestLeanSignalsEqual);
  else QuestLeanAdd(kQuestLeanSignalsOlder);
}

// ---------------------------------------------------------------------------
// Per-handle capture epochs (key fix; the P2 builder keys on these). One
// direct-mapped table of 2^16 epochs per resource kind, indexed by a hash of
// the handle: two handles sharing a slot only bump each other's key (fewer
// repeats, never a missed change). Bumped from any thread (producer forgets,
// recorder eviction / reclamation, worker DeviceDestroyed), only while the
// producer has the stats latched on (quest_lean_count_forgets_): events missed
// while off cannot alias, every off->on transition moves the session counter
// folded into every key. Static storage (BSS): untouched pages cost nothing
// while the stats were never on.
// ---------------------------------------------------------------------------
struct QuestLeanHandleEpochTable {
  static constexpr uint32_t kBits = 16;
  std::array<std::atomic<uint32_t>, size_t{1} << kBits> slots{};
  static size_t Index(uint32_t handle) { return size_t((handle * 0x9E3779B1u) >> (32 - kBits)); }
  void Bump(uint32_t handle) { slots[Index(handle)].fetch_add(1, std::memory_order_relaxed); }
  uint32_t Read(uint32_t handle) const {
    return slots[Index(handle)].load(std::memory_order_relaxed);
  }
};
QuestLeanHandleEpochTable g_quest_lean_texture_epochs;
QuestLeanHandleEpochTable g_quest_lean_buffer_epochs;
// P3b (gta4_quest_lean 2): compact copies of the two tables above (2^13 slots,
// 32 KB per kind: the live capture reads ~11k per-handle epochs per frame, and
// the 256 KB tables miss in L2 on nearly every read). Bumped by the same
// events, right next to the big ones; read only by QuestLeanCaptureLive (mode
// 2: its texture / stream keys and their rechecks). Mode 1 and the stats keep
// the big tables. Same safety argument: a shared slot only bumps another
// handle's key (an extra miss), never misses a change.
struct QuestLeanCompactEpochTable {
  static constexpr uint32_t kBits = 13;
  std::array<std::atomic<uint32_t>, size_t{1} << kBits> slots{};
  static size_t Index(uint32_t handle) { return size_t((handle * 0x9E3779B1u) >> (32 - kBits)); }
  void Bump(uint32_t handle) { slots[Index(handle)].fetch_add(1, std::memory_order_relaxed); }
  uint32_t Read(uint32_t handle) const {
    return slots[Index(handle)].load(std::memory_order_relaxed);
  }
  // gta4_quest_t4 bit 256: the slot a Read / Bump of `handle` touches (prefetch hint).
  const void* SlotAddress(uint32_t handle) const { return &slots[Index(handle)]; }
};
QuestLeanCompactEpochTable g_quest_lean_texture_epochs_compact;
QuestLeanCompactEpochTable g_quest_lean_buffer_epochs_compact;
std::atomic<uint64_t> g_quest_lean_texture_epoch_resets{0};
std::atomic<uint64_t> g_quest_lean_buffer_epoch_resets{0};
std::atomic<uint64_t> g_quest_lean_epoch_session{0};
// Producer thread only: false during the first producer frame of a session
// (QuestLeanStatsKeys::o8_ready).
bool g_quest_lean_producer_warm = false;
// The recorder's latched gta4_quest_target_memo (printed by the worker report).
std::atomic<uint32_t> g_quest_lean_target_memo_mode{0};

// The stage classes the lean keys treat as dynamic: GPU-produced images
// (resolve / depth / shadow outputs) and packed-depth aliases. The recorder
// adds reflection images and the resolve-swap participants of its frame.
template <typename Texture>
bool QuestLeanTextureIsDynamic(const Texture* texture) {
  using Origin = std::remove_cvref_t<decltype(texture->origin)>;
  return texture && (texture->gpu_produced || texture->packed_depth_source ||
                     texture->origin == Origin::kPackedDepthAlias);
}

void Gta4NativeGraphicsSystem::QuestLeanNoteTextureEvent(uint32_t handle) {
  g_quest_lean_texture_epochs.Bump(handle);
  g_quest_lean_texture_epochs_compact.Bump(handle);  // P3b (mode 2 keys)
  QuestLeanAdd(kQuestLeanTextureEpochEvents);
}

void Gta4NativeGraphicsSystem::QuestLeanNoteBufferEvent(uint32_t handle) {
  g_quest_lean_buffer_epochs.Bump(handle);
  g_quest_lean_buffer_epochs_compact.Bump(handle);  // P3b (mode 2 keys)
  QuestLeanAdd(kQuestLeanBufferEpochEvents);
}

void Gta4NativeGraphicsSystem::QuestLeanNoteEpochReset(bool textures, bool buffers) {
  if (textures) g_quest_lean_texture_epoch_resets.fetch_add(1, std::memory_order_relaxed);
  if (buffers) g_quest_lean_buffer_epoch_resets.fetch_add(1, std::memory_order_relaxed);
  QuestLeanAdd(kQuestLeanEpochResets);
}

// Producer scratch (command_capture_mutex_): the handles one command captured,
// with the epoch each had right before its capture.
struct Gta4NativeGraphicsSystem::QuestLeanEpochScratch {
  struct Entry {
    uint32_t handle = 0;
    uint32_t epoch = 0;
    uint32_t slot = 0;  // texture stage, or vertex stream (kVertexStreamCount = IB)
    bool buffer = false;
  };
  std::array<Entry, kShaderTextureCount + kVertexStreamCount + 1> entries{};
  uint32_t count = 0;
  bool overflow = false;
  uint64_t session = 0, texture_resets = 0, buffer_resets = 0;  // at the command's begin
};

// Key fix, O8 stage-xf: per used texture stage, keys built on the producer from
// the scratch (stage, handle, fetch, the handle's epoch read before its
// capture, session, resets), never from the captured resource; a packed alias
// adds a second key with its depth source's handle and epoch.
struct Gta4NativeGraphicsSystem::QuestLeanStageKeys {
  static_assert(kTextureStageCount <= 32);
  uint32_t valid_mask = 0;   // stages with a valid key (epoch unchanged to the command's end)
  uint32_t packed_mask = 0;  // ... whose capture was a packed alias (packed_key valid)
  std::array<uint64_t, kTextureStageCount> key{};
  std::array<uint64_t, kTextureStageCount> packed_key{};
};

// Right before CaptureTextureResource / CaptureBufferResource of a draw (after
// the vertex-texture recheck forgot the handle).
void Gta4NativeGraphicsSystem::QuestLeanStatsNoteCapture(bool buffer, uint32_t slot,
                                                         uint32_t handle) {
  QuestLeanEpochScratch* scratch = quest_lean_epoch_scratch_.get();
  if (!scratch) return;
  if (scratch->count >= scratch->entries.size()) {
    scratch->overflow = true;
    return;
  }
  scratch->entries[scratch->count++] = {
      handle,
      buffer ? g_quest_lean_buffer_epochs.Read(handle) : g_quest_lean_texture_epochs.Read(handle),
      slot, buffer};
}

// ---------------------------------------------------------------------------
// Tables
// ---------------------------------------------------------------------------

// Key-repeat set over two frames: one open-addressing table whose slots carry
// the frame stamp they were last seen in (stamp 0 = never used; stale slots
// are reused). Classifies each key as a repeat of the previous draw, of an
// earlier draw of this frame, or of a draw of the previous frame.
struct QuestLeanRepeatSet {
  struct Slot {
    uint64_t key = 0;
    uint32_t stamp = 0;
  };
  static constexpr size_t kSlots = 16384;  // ~3.4k draws per frame, two frames live
  static constexpr uint32_t kProbes = 32;
  std::vector<Slot> slots = std::vector<Slot>(kSlots);
  uint64_t last = 0;
  uint64_t draws = 0, equal_last = 0, in_frame = 0, cross_frame = 0, overflow = 0;

  void Observe(uint64_t key, uint32_t frame) {
    if (!key) key = 1;
    ++draws;
    if (key == last) ++equal_last;
    last = key;
    const size_t home = size_t((key * 0x9E3779B97F4A7C15ull) >> 50);  // 14 bits
    Slot* reuse = nullptr;
    for (uint32_t probe = 0; probe < kProbes; ++probe) {
      Slot& slot = slots[(home + probe) & (kSlots - 1)];
      if (!slot.stamp) {
        if (!reuse) reuse = &slot;
        break;
      }
      const bool live = slot.stamp + 1 >= frame;
      if (live && slot.key == key) {
        ++(slot.stamp == frame ? in_frame : cross_frame);
        slot.stamp = frame;
        return;
      }
      if (!live && !reuse) reuse = &slot;
    }
    if (reuse) *reuse = {key, frame};
    else ++overflow;
  }
  void ResetCounts() { draws = equal_last = in_frame = cross_frame = overflow = 0; }
};
static_assert((QuestLeanRepeatSet::kSlots & (QuestLeanRepeatSet::kSlots - 1)) == 0);

// O8: direct-mapped memo key -> output. A key seen again must give the same
// output; a different one is a violation (the slot then takes the new output,
// so one change counts once). Collisions only evict: never a false violation.
struct QuestLeanO8Table {
  struct Slot {
    uint64_t key = 0;
    uint64_t output = 0;
    uint64_t aux = 0;  // context remembered with the output (classifies a change)
  };
  static constexpr size_t kSlots = 16384;
  std::vector<Slot> slots = std::vector<Slot>(kSlots);
  uint64_t checks = 0, repeats = 0, violations = 0;
  uint32_t logged = 0;  // violations logged this session (first 8)

  // Returns false on a violation and stores the remembered output (and aux).
  bool Check(uint64_t key, uint64_t output, uint64_t& previous, uint64_t aux = 0,
             uint64_t* previous_aux = nullptr) {
    if (!key) key = 1;
    ++checks;
    Slot& slot = slots[size_t((key * 0x9E3779B97F4A7C15ull) >> 50)];
    if (slot.key == key) {
      ++repeats;
      if (slot.output == output) {
        slot.aux = aux;
        return true;
      }
      previous = slot.output;
      if (previous_aux) *previous_aux = slot.aux;
      slot.output = output;
      slot.aux = aux;
      ++violations;
      return false;
    }
    slot = {key, output, aux};
    return true;
  }
  void ResetCounts() { checks = repeats = violations = 0; }
};
static_assert((QuestLeanO8Table::kSlots & (QuestLeanO8Table::kSlots - 1)) == 0);

// Returns true when this call logged a violation (the caller may add details).
bool QuestLeanCheckO8(QuestLeanO8Table& table, const char* name, uint64_t key, uint64_t output,
                      uint32_t frame) {
  uint64_t previous = 0;
  if (table.Check(key, output, previous) || table.logged >= 8) return false;
  ++table.logged;
  QuestLeanLog(fmt::format("O8 violation table={} key={:016X} output {:016X} -> {:016X} frame={}",
                           name, key, previous, output, frame));
  return true;
}

struct Gta4NativeGraphicsSystem::QuestLeanWorkerStats {
  enum Kind : size_t {
    kTargets,      // 5 surface handles + surface epoch
    kTargetsFull,  // the 5 captured descriptors
    kFixed,        // ~38 raw fixed-state words
    kMaterial,     // VS, PS, declaration content, strides (+ shader epoch)
    kTexset,       // used stages' handle + 24-byte fetch + texture capture epoch
    kTexsetRaw,    // the same without the epoch
    kStreams,      // streams' handle/offset/stride(s) + IB + buffer capture epoch
    kStreamsRaw,   // the same without the epoch
    // Key fix: per-handle capture epochs instead of the global ones.
    kTexsetHandle,   // used stages' handle + 24-byte fetch + their handles' epochs
    kTexsetStatic,   // the same over static stages only (P4a's sticky slots)
    kStreamsHandle,  // streams/IB raw + their handles' epochs
    kStageHandle,    // per used STAGE (counts stages, not draws): the stage-xf key
    kKindCount,
  };
  static constexpr std::array<const char*, kKindCount> kKindNames{
      "targets", "targets-full", "fixed", "material", "texset", "texset-raw", "streams",
      "streams-raw", "texset-h", "texset-hs", "streams-h", "stage-h"};
  enum Check : size_t {
    kO8Targets,        // handles + surface epoch -> descriptors (P0; info since the key fix)
    kO8FixedDecode,    // raw words -> DecodeFixedFunctionState hash
    kO8FixedRecorded,  // raw words + clamp context -> recorded hash + memo signature
    kO8Material,       // material key -> shaders, masks, prefixes, required streams
    kO8Texset,         // texset key, global epoch (same frame) -> generations (P0)
    kO8Streams,        // stream key, global epoch (same frame) -> generations + content (P0)
    kO8TexsetHandle,   // texset-h (same frame) -> generations
    kO8StreamsHandle,  // streams-h (same frame) -> generations + content hashes
    kO8TexsetStaticXf, // texset-hs, ANY frame -> static stages' generations
    kO8StageXf,        // per stage, ANY frame: producer key -> class, static generation, packed
    kO8CheckCount,
  };
  static constexpr std::array<const char*, kO8CheckCount> kCheckNames{
      "targets", "fixed-decode", "fixed-recorded", "material", "texset", "streams",
      "texset-h", "streams-h", "texset-s-xf", "stage-xf"};

  // Every O8 table: the worker's (same order as Check), then the recorder's
  // in-frame pipeline, in-frame views and cross-frame static-draw views (P0),
  // and the key-fix ones: targets-rt, static-stage views in-frame and across
  // frames.
  enum Gate : size_t {
    kGatePipeline = kO8CheckCount,
    kGateViews,
    kGateViewsXf,
    kGateTargetsRt,
    kGateViewsStatic,
    kGateViewsStaticXf,
    kGateCount,
  };
  static constexpr std::array<const char*, kGateCount> kGateNames{
      "targets", "fixed-decode", "fixed-recorded", "material", "texset", "streams",
      "texset-h", "streams-h", "texset-s-xf", "stage-xf", "pipeline", "views", "views-xf",
      "targets-rt", "views-s", "views-s-xf"};
  // (QuestLeanGateBit, not a member: a constexpr member function cannot be
  // evaluated in the class's own static member initializers.)
  static constexpr uint32_t GateBit(size_t gate) { return QuestLeanGateBit(gate); }
  // The gates of the P0 verdict, unchanged (global epochs, all-stage views).
  static constexpr uint32_t kLegacyGates =
      QuestLeanGateBit(kO8Targets) | QuestLeanGateBit(kO8FixedDecode) |
      QuestLeanGateBit(kO8FixedRecorded) | QuestLeanGateBit(kO8Material) |
      QuestLeanGateBit(kO8Texset) | QuestLeanGateBit(kO8Streams) |
      QuestLeanGateBit(kGatePipeline) | QuestLeanGateBit(kGateViews) |
      QuestLeanGateBit(kGateViewsXf);
  // The gates of the key-fix verdict (what P2 will rely on).
  static constexpr uint32_t kHandleGates =
      QuestLeanGateBit(kO8FixedDecode) | QuestLeanGateBit(kO8FixedRecorded) |
      QuestLeanGateBit(kO8Material) | QuestLeanGateBit(kO8TexsetHandle) |
      QuestLeanGateBit(kO8StreamsHandle) | QuestLeanGateBit(kO8TexsetStaticXf) |
      QuestLeanGateBit(kO8StageXf) | QuestLeanGateBit(kGatePipeline) |
      QuestLeanGateBit(kGateTargetsRt) | QuestLeanGateBit(kGateViewsStatic) |
      QuestLeanGateBit(kGateViewsStaticXf);
  static_assert(kGateCount <= 32);
  // Below this share of repeats a table proves nothing: "O8 coverage LOW".
  static constexpr double kMinCoveragePercent = 10.0;

  std::array<QuestLeanRepeatSet, kKindCount> repeat;
  std::array<QuestLeanO8Table, kO8CheckCount> o8;
  // Informational (not O8 violations): the same keys across frames. Changes
  // are what the per-frame buffer shadow validation / vertex-texture recheck
  // must keep catching. (texset / streams: P0 global epochs; *_h: per handle.)
  QuestLeanO8Table texset_xf, streams_xf, texset_h_xf, streams_h_xf;

  uint32_t frame = 2;  // repeat-set stamp (0 = unused slot, frame - 1 >= 1)
  uint64_t shader_epoch = 1;  // RegisterShader / device lifetime commands seen
  uint32_t resolve_interval = 0;
  uint64_t unique_serial = 0;  // repeat keys of draws whose epoch key is invalid

  // Per frame (the frame the next Present closes).
  uint64_t frame_type_hash = 0;
  uint64_t frame_draw_digest = 0;
  uint32_t frame_flushes = 0;
  uint64_t frame_lean_ring = 0;
  uint64_t frame_naive_ring = 0;
  // Held (not only compared by address) so a freed version cannot come back
  // at the same address within the frame (ABA) and hide a bank change.
  std::shared_ptr<const ConstantStateVersion> last_vertex_version;
  uint32_t last_vertex_prefix = 0;
  std::shared_ptr<const ConstantStateVersion> last_pixel_version;
  uint32_t last_pixel_prefix = 0;
  uint64_t last_frame_digest = 0;
  uint64_t last_frame_draw_digest = 0;

  // Since the stats were turned on (never reset by a report): the verdict is
  // judged on these, and an O8 violation makes it NO-GO for the session.
  struct Session {
    uint64_t frames = 0, draws = 0, candidates = 0, ring_max = 0;
    std::array<uint64_t, kKindCount> repeat_draws{}, repeat_in_frame{}, repeat_cross_frame{};
    std::array<uint64_t, kGateCount> checks{}, repeats{}, violations{};
    uint64_t texset_xf_repeats = 0, texset_xf_changes = 0;
    uint64_t streams_xf_repeats = 0, streams_xf_changes = 0;
    uint64_t texset_h_xf_repeats = 0, texset_h_xf_changes = 0;
    uint64_t streams_h_xf_repeats = 0, streams_h_xf_changes = 0;
    uint64_t streams_h_header_violations = 0, targets_set_diffs = 0;
    uint64_t stages_static = 0, stages_dynamic = 0;
    // targets-rt: binds whose target a T5 (c) memo hit served (never checked)
    // and full resolutions (checked); not-ready: draws of a session's first
    // producer frame (no worker O8).
    uint64_t target_memo_served = 0, target_full = 0, o8_not_ready = 0;
    uint64_t stage_xf_packed_checks = 0, stage_xf_packed_violations = 0;
    uint64_t pipeline_xf_checks = 0, pipeline_xf_repeats = 0, pipeline_xf_key_incomplete = 0,
             pipeline_xf_host_epoch = 0;
  } session;

  struct Window {
    uint64_t begin_tick = 0;
    uint32_t frames = 0;
    std::array<uint64_t, 64> types{};
    uint64_t draws = 0, draws_up = 0, draws_indexed = 0, draws_nonindexed = 0;
    uint64_t keyed = 0, no_state = 0, drops = 0, digests = 0;
    // Draws captured while the producer had the stats off (live toggle):
    // their producer keys are zero, so they are left out entirely.
    uint64_t unstamped = 0;
    // Draws whose texture / buffer epoch moved during their own capture (the
    // key is invalid: no O8, and no repeat).
    uint64_t texset_epoch_invalid = 0, streams_epoch_invalid = 0;
    // Key fix: the same for the per-handle keys, and streams-h O8 violations
    // whose buffer header (flags / address / size) changed too.
    uint64_t texset_h_invalid = 0, streams_h_invalid = 0, streams_h_header_violations = 0;
    // ... draws left out of the worker's O8 (first producer frame of a
    // session), stage-xf stages without a valid producer key, and the packed
    // source part of stage-xf (checks / violations, inside the gate's totals).
    uint64_t o8_not_ready = 0, stage_xf_invalid = 0;
    uint64_t stage_xf_packed_checks = 0, stage_xf_packed_violations = 0;
    // Draws whose Set-time RT/DS descriptors (pipeline_state, what the
    // recorder resolves) differ from the draw-time ones (the lean key's).
    std::array<uint64_t, 2> regfile_targets{};
    uint64_t candidates = 0, cand_indexed = 0, cand_replay = 0, cand_postfx = 0;
    uint64_t role_light = 0, temporal = 0, envelope = 0, replay = 0, postfx = 0;
    uint64_t stages = 0, stages_null = 0, stages_resolve = 0, stages_depth = 0,
             stages_shadow = 0, stages_packed = 0, stages_host = 0, draws_dynamic = 0;
    uint64_t constant_draws = 0, vertex_prefix_bytes = 0, pixel_prefix_bytes = 0;
    uint64_t lean_ring = 0, lean_ring_max = 0, naive_ring = 0, naive_ring_max = 0;
    uint64_t worker_ring = 0, worker_ring_max = 0;
    uint64_t bound_all_draws = 0, bound_draws = 0, bound_resolves = 0, bound_handoffs = 0,
             bound_bytes = 0, bound_scan = 0, bound_water = 0;
    uint64_t release_effects = 0, flushes = 0, locks = 0, lock_failures = 0, readback_copies = 0;
    uint64_t bound_desync_frames = 0;  // assembled bound != assembled frame (O7)
    // Captured (register file) vs Set*-stream (pipeline snapshot) handles,
    // [0] direct draws, [1] cached-list replays: what P1's register-file sync
    // would see differently (an O2 p).
    std::array<uint64_t, 2> regfile_draws{}, regfile_textures{}, regfile_streams{},
        regfile_index{};
  } window;

  void ResetWindow(uint64_t now) {
    window = {};
    window.begin_tick = now;
    for (auto& set : repeat) set.ResetCounts();
    for (auto& table : o8) table.ResetCounts();
    texset_xf.ResetCounts();
    streams_xf.ResetCounts();
    texset_h_xf.ResetCounts();
    streams_h_xf.ResetCounts();
  }
};

struct Gta4NativeGraphicsSystem::QuestLeanRecorderStats {
  // (material, memo signature, targets, primitive, restart inputs, rendering
  // context, pipeline lookup lifetime, recorded frame) -> VkPipeline
  QuestLeanO8Table pipeline;
  // The same without the frame and the lifetime (aux = lifetime): informational
  QuestLeanO8Table pipeline_xf;
  uint64_t pipeline_xf_key_incomplete = 0, pipeline_xf_host_epoch = 0;
  QuestLeanO8Table views;     // (texset by generations, recorded frame, resolve interval) -> views
  QuestLeanO8Table views_xf;  // static texsets + each stage image's lifetime, across frames
  uint64_t binds = 0, keyed = 0, non_candidates = 0;
  uint32_t recorded_frame = 0;  // one per RecordNativeFrame, TextureLock flushes included
  // Key fix.
  // (descriptor words, usage, sample override, presenter, surface epoch,
  // frame) -> target, full resolutions only
  QuestLeanO8Table targets;
  QuestLeanO8Table targets_xf;  // the same without the frame (info)
  uint64_t target_set_diffs = 0;
  uint64_t target_memo_served = 0, target_full = 0, target_unpaired = 0;
  // Noted right before the command's QuestResolveRenderingTarget (the bind
  // only uses them for that same command).
  const NativeCommand* target_command = nullptr;
  uint64_t target_surface_epoch = 0;  // quest_surface_epoch_ before this command's resolution
  uint64_t target_presenter_view = 0;
  uint64_t target_presenter_extent = 0;
  uint64_t target_memo_hits_before = 0;  // quest_t5_counts_[kQuestT5TargetHits]
  uint32_t target_memo_mode = 0;         // quest_target_memo_mode_ (latched per recorded frame)
  // Static stages: (stage, handle, fetch, generation) set + frame + resolve
  // interval -> views; the same + image lifetimes, across frames.
  QuestLeanO8Table views_static, views_static_xf;
  QuestLeanO8Table views_dynamic;  // dynamic stages, in-frame (info: how often they rotate)
  uint64_t stages_static = 0, stages_dynamic = 0, stages_reflection_only = 0,
           stages_swap_only = 0, binds_dynamic = 0;
};

// ---------------------------------------------------------------------------
// Producer (game render thread, under command_capture_mutex_)
// ---------------------------------------------------------------------------

// The raw device words DecodeFixedFunctionState reads (byte fields by their
// containing word): what a lean capture compares with memcmp before decoding.
// O8 kO8FixedDecode proves this list complete: a repeated raw key whose decode
// differs is a word missing here.
uint64_t Gta4NativeGraphicsSystem::QuestLeanFixedRawHash(
    std::span<const uint8_t> device_state) const {
  std::array<uint32_t, kQuestLeanFixedWordCount> raw;
  if (!QuestLeanReadFixedRaw(device_state, raw)) return 0;
  return QuestLeanHash(raw.data(), sizeof(raw));
}

// The raw words themselves (P2: the lean builder's fixed-state key).
bool Gta4NativeGraphicsSystem::QuestLeanReadFixedRaw(
    std::span<const uint8_t> device_state,
    std::array<uint32_t, kQuestLeanFixedWordCount>& raw) const {
  static_assert(std::tuple_size_v<decltype(NativeFixedFunctionState::clip_plane_bits)> == 4);
  static_assert(std::tuple_size_v<decltype(NativeFixedFunctionState::blend_constants)> == 4);
  static_assert((kStencilReferenceOffset & ~3u) == (kStencilWriteMaskOffset & ~3u) &&
                (kStencilMaskOffset & ~3u) == (kStencilWriteMaskOffset & ~3u));
  static_assert((kBackStencilReferenceOffset & ~3u) == (kBackStencilWriteMaskOffset & ~3u) &&
                (kBackStencilMaskOffset & ~3u) == (kBackStencilWriteMaskOffset & ~3u));
  static constexpr std::array<uint32_t, kQuestLeanFixedWordCount> kWords = {
      kDepthStencilPackedOffset, kAlphaTestFunctionPackedOffset, kClipControlPackedOffset,
      kCullModePackedOffset, kBlendControlOffset, kDepthEnableOffset,
      kClipPlane0Offset, kClipPlane0Offset + 4, kClipPlane0Offset + 8, kClipPlane0Offset + 12,
      kHardwareBlendPackedOffsets[0], kHardwareBlendPackedOffsets[1],
      kHardwareBlendPackedOffsets[2], kHardwareBlendPackedOffsets[3],
      kBlendConstantsOffset, kBlendConstantsOffset + 4, kBlendConstantsOffset + 8,
      kBlendConstantsOffset + 12,
      kAlphaReferenceOffset, kStencilEnableOffset,
      kStencilWriteMaskOffset & ~3u, kBackStencilWriteMaskOffset & ~3u,
      kScissorEnableOffset, kSlopeScaledDepthBiasOffset, kDepthBiasOffset,
      kBackSlopeScaledDepthBiasOffset, kBackDepthBiasOffset,
      kPackedColorWriteMaskOffset, kSampleMaskOffset,
      kViewportXOffset, kViewportYOffset, kViewportWidthOffset, kViewportHeightOffset,
      kViewportMinDepthOffset, kViewportMaxDepthOffset,
      kPackedScissorTopLeftOffset, kPackedScissorBottomRightOffset, kPackedWindowOffset,
  };
  for (size_t index = 0; index < kWords.size(); ++index) {
    if (kWords[index] + sizeof(uint32_t) > device_state.size()) return false;
    std::memcpy(&raw[index], device_state.data() + kWords[index], sizeof(uint32_t));
  }
  // quest/cpu/ucp_canon.inc, gta4_quest_ucp_canon: the plane words 6..9 as the decode has them (0 with the
  // UCP enable mask of word 2 at 0), so fixed_raw / O8 and both lean fixed keys stay consistent with
  // DecodeFixedFunctionState of the same producer frame.
  static_assert(kQuestLeanFixedWordCount == quest_ucp::kRawWordCount && kWords[quest_ucp::kRawClipControlWord] ==
                kClipControlPackedOffset && kWords[quest_ucp::kRawPlaneWord] == kClipPlane0Offset &&
                kWords[quest_ucp::kRawPlaneWord + 3] == kClipPlane0Offset + 12);
  if (g_ucp_mode) [[unlikely]] UcpOnRaw(raw.data(), raw.size());
  return true;
}

// The guest device slots the generated setters write (P1 check): SetPixelShader
// sub_82A424A8 `stw r29,12684(r30)`, SetVertexShader sub_82A42760
// `stw r29,12688(r30)` (generated/gta4_recomp.86.cpp; no other direct store).
constexpr uint32_t kQuestLeanPixelShaderSlot = 12684;   // 0x318C
constexpr uint32_t kQuestLeanVertexShaderSlot = 12688;  // 0x3190

// After DecodeFixedFunctionState of a draw/clear: the lean fixed-state key and,
// for draws, the register-file VS/PS slots against the Set*-stream handles.
void Gta4NativeGraphicsSystem::QuestLeanStatsOnProducerDecode(
    NativeCommand& command, uint32_t device, std::span<const uint8_t> device_state) {
  command.quest_lean_keys.fixed_raw = QuestLeanFixedRawHash(device_state);
  if (command.type != CommandType::kDrawPrimitive &&
      command.type != CommandType::kDrawPrimitiveUp &&
      command.type != CommandType::kDrawIndexedPrimitive) {
    return;
  }
  bool replay = false;
  if (command.type == CommandType::kDrawIndexedPrimitive &&
      command.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
    DrawIndexedPrimitiveCommand draw;
    std::memcpy(&draw, command.bytes.data(), sizeof(draw));
    replay = (draw.origin_flags & kDrawCommandOriginCachedReplay) != 0;
  }
  const auto found = producer_device_shader_states_.find(device);
  const bool known = found != producer_device_shader_states_.end();
  const uint32_t pixel_set = known ? found->second.pixel_shader : 0;
  const uint32_t vertex_set = known ? found->second.vertex_shader : 0;
  const bool differs = LoadGuestWord(device_state, kQuestLeanPixelShaderSlot) != pixel_set ||
                       LoadGuestWord(device_state, kQuestLeanVertexShaderSlot) != vertex_set;
  QuestLeanAdd(replay ? kQuestLeanRegfileReplayDraws : kQuestLeanRegfileDraws);
  if (differs)
    QuestLeanAdd(replay ? kQuestLeanRegfileReplayShaderDiffs : kQuestLeanRegfileShaderDiffs);
}

// Start of a draw/clear capture, before its first resource lookup: the global
// capture epochs a lean capture would key its texture and stream sets on (a
// lean capture reads the epoch before its lookup).
void Gta4NativeGraphicsSystem::QuestLeanStatsOnProducerCaptureBegin(NativeCommand& command) {
  QuestLeanStatsKeys& keys = command.quest_lean_keys;
  keys.texture_epoch = QuestLeanMix(texture_resources_epoch_.load(std::memory_order_acquire),
                                    quest_lean_texture_forgets_.load(std::memory_order_relaxed));
  keys.buffer_epoch = QuestLeanMix(buffer_resources_epoch_.load(std::memory_order_acquire),
                                   quest_lean_buffer_forgets_.load(std::memory_order_relaxed));
  keys.surface_epoch = quest_surface_epoch_.load(std::memory_order_relaxed);
  // Key fix: the per-handle epochs are noted at each capture.
  command.quest_lean_keys.stages = nullptr;
  QuestLeanScratchReset();
}

// Start of a draw/clear capture (stats or the P2 lean builder): the per-handle
// epoch scratch starts empty, with the session and reset counters.
void Gta4NativeGraphicsSystem::QuestLeanScratchReset() {
  if (QuestLeanEpochScratch* scratch = quest_lean_epoch_scratch_.get()) {
    scratch->count = 0;
    scratch->overflow = false;
    scratch->session = g_quest_lean_epoch_session.load(std::memory_order_relaxed);
    scratch->texture_resets = g_quest_lean_texture_epoch_resets.load(std::memory_order_relaxed);
    scratch->buffer_resets = g_quest_lean_buffer_epoch_resets.load(std::memory_order_relaxed);
  }
}

// End of a draw/clear capture: an epoch that moved during the capture (this
// capture's own forgets, e.g. the once-per-frame vertex-texture recheck, or a
// recorder/worker bump of the resource epochs) leaves resources looked up under
// either value, so that key is marked invalid (0: O8 skips it).
void Gta4NativeGraphicsSystem::QuestLeanStatsOnProducerCapture(NativeCommand& command) {
  QuestLeanStatsKeys& keys = command.quest_lean_keys;
  const uint64_t texture_epoch =
      QuestLeanMix(texture_resources_epoch_.load(std::memory_order_acquire),
                   quest_lean_texture_forgets_.load(std::memory_order_relaxed));
  const uint64_t buffer_epoch =
      QuestLeanMix(buffer_resources_epoch_.load(std::memory_order_acquire),
                   quest_lean_buffer_forgets_.load(std::memory_order_relaxed));
  if (texture_epoch != keys.texture_epoch) keys.texture_epoch = 0;
  if (buffer_epoch != keys.buffer_epoch) keys.buffer_epoch = 0;

  // Key fix: fold the per-handle epochs noted before each capture; one that
  // moved since (an event on that handle during this command, e.g. a recorder
  // eviction), or a reset, invalidates that key (0).
  keys.texture_handle_epoch = keys.texture_static_epoch = keys.buffer_handle_epoch = 0;
  if (const QuestLeanEpochScratch* scratch = quest_lean_epoch_scratch_.get()) {
    bool textures_ok =
        !scratch->overflow &&
        g_quest_lean_texture_epoch_resets.load(std::memory_order_relaxed) ==
            scratch->texture_resets &&
        g_quest_lean_epoch_session.load(std::memory_order_relaxed) == scratch->session;
    bool buffers_ok =
        !scratch->overflow &&
        g_quest_lean_buffer_epoch_resets.load(std::memory_order_relaxed) ==
            scratch->buffer_resets &&
        g_quest_lean_epoch_session.load(std::memory_order_relaxed) == scratch->session;
    uint64_t all = QuestLeanMix(QuestLeanMix(1, scratch->session), scratch->texture_resets);
    uint64_t statics = all;
    uint64_t buffers = QuestLeanMix(QuestLeanMix(2, scratch->session), scratch->buffer_resets);
    // stage-xf: the per-stage keys (only the producer-side inputs).
    const uint64_t stage_base =
        QuestLeanMix(QuestLeanMix(3, scratch->session), scratch->texture_resets);
    std::shared_ptr<QuestLeanStageKeys> stages;
    for (uint32_t index = 0; index < scratch->count; ++index) {
      const QuestLeanEpochScratch::Entry& entry = scratch->entries[index];
      const uint64_t id = uint64_t(entry.slot) << 32 | entry.handle;
      if (entry.buffer) {
        buffers_ok &= g_quest_lean_buffer_epochs.Read(entry.handle) == entry.epoch;
        buffers = QuestLeanMix(QuestLeanMix(buffers, id), entry.epoch);
        continue;
      }
      const bool entry_ok = g_quest_lean_texture_epochs.Read(entry.handle) == entry.epoch;
      textures_ok &= entry_ok;
      all = QuestLeanMix(QuestLeanMix(all, id), entry.epoch);
      const NativeTextureResource* texture =
          entry.slot < command.textures.size() ? command.textures[entry.slot].get() : nullptr;
      uint32_t source = 0;
      uint32_t source_epoch = 0;
      if (!QuestLeanTextureIsDynamic(texture)) {
        statics = QuestLeanMix(QuestLeanMix(statics, id), entry.epoch);
      } else if (texture->packed_depth_source) {
        // A packed alias is re-published whenever its depth source is: that
        // source handle's events key the alias stage too (its depth source is
        // GPU-produced, so it changes only on the producer).
        source = texture->packed_depth_source->handle;
        source_epoch = g_quest_lean_texture_epochs.Read(source);
        all = QuestLeanMix(QuestLeanMix(all, uint64_t(0x80u | entry.slot) << 32 | source),
                           source_epoch);
      }
      if (entry.slot >= kTextureStageCount || entry.slot >= command.texture_fetches.size())
        continue;
      if (!stages) stages = std::make_shared<QuestLeanStageKeys>();
      if (!entry_ok) continue;  // moved during this command: no stage-xf key
      const xenos::xe_gpu_texture_fetch_t& fetch = command.texture_fetches[entry.slot];
      const std::array<uint32_t, 9> words{entry.slot,    entry.handle,  fetch.dword_0,
                                          fetch.dword_1, fetch.dword_2, fetch.dword_3,
                                          fetch.dword_4, fetch.dword_5, entry.epoch};
      const uint64_t stage_key = QuestLeanHash(words.data(), sizeof(words), stage_base);
      stages->key[entry.slot] = stage_key;
      stages->valid_mask |= uint32_t{1} << entry.slot;
      if (source) {
        // Keyed by the source the first key's output names (stage-xf checks
        // that source too), so this key does not depend on an unchecked output.
        stages->packed_key[entry.slot] =
            QuestLeanMix(QuestLeanMix(QuestLeanMix(stage_key, 0x5041434Bu), source), source_epoch);
        stages->packed_mask |= uint32_t{1} << entry.slot;
      }
    }
    if (textures_ok) {
      keys.texture_handle_epoch = all;
      keys.texture_static_epoch = statics;
    }
    if (buffers_ok) keys.buffer_handle_epoch = buffers;
    // A reset or a new session during the command: no stage key is valid.
    const bool stages_ok =
        !scratch->overflow &&
        g_quest_lean_texture_epoch_resets.load(std::memory_order_relaxed) ==
            scratch->texture_resets &&
        g_quest_lean_epoch_session.load(std::memory_order_relaxed) == scratch->session;
    if (stages && !stages_ok) stages->valid_mask = stages->packed_mask = 0;
    keys.stages = std::move(stages);
  }
  keys.o8_ready = g_quest_lean_producer_warm;
  keys.producer_stamped = true;
}

void Gta4NativeGraphicsSystem::QuestLeanStatsOnProducerPresent() {
  if (quest_lean_producer_mode_) {
    uint64_t texture_generation = 0;
    uint64_t buffer_generation = 0;
    {
      std::lock_guard lock(texture_resource_mutex_);
      texture_generation = next_texture_generation_;
    }
    {
      std::lock_guard lock(buffer_resource_mutex_);
      buffer_generation = next_buffer_generation_;
    }
    if (quest_lean_texture_generation_mark_) {
      QuestLeanAdd(kQuestLeanProducerFrames);
      // Device teardown resets next_texture_generation_ to 1: a counter that
      // went backwards is skipped for that frame.
      if (texture_generation >= quest_lean_texture_generation_mark_)
        QuestLeanAdd(kQuestLeanTextureGenerations,
                     texture_generation - quest_lean_texture_generation_mark_);
      if (buffer_generation >= quest_lean_buffer_generation_mark_)
        QuestLeanAdd(kQuestLeanBufferGenerations,
                     buffer_generation - quest_lean_buffer_generation_mark_);
    }
    quest_lean_texture_generation_mark_ = texture_generation;
    quest_lean_buffer_generation_mark_ = buffer_generation;
  } else {
    quest_lean_texture_generation_mark_ = 0;
    quest_lean_buffer_generation_mark_ = 0;
  }
  quest_lean_producer_mode_ = REXCVAR_GET(gta4_quest_lean_stats);
  // The forget counters run only while the producer keys on them (the stats,
  // or the P2 lean builder: quest_lean_mode_, latched right before this).
  const bool count_forgets = quest_lean_producer_mode_ != 0 || quest_lean_mode_ != 0;
  quest_lean_capture_notes_ = count_forgets;
  if (quest_lean_count_forgets_.load(std::memory_order_relaxed) != count_forgets) {
    // Key fix: per-handle events were not counted while off, so keys of the new
    // session never equal keys of an earlier one.
    if (count_forgets) g_quest_lean_epoch_session.fetch_add(1, std::memory_order_relaxed);
    // Release: a thread that sees the flag on also sees the new session.
    quest_lean_count_forgets_.store(count_forgets, std::memory_order_release);
    // The session's first producer frame is not O8-ready: the recorder /
    // worker may still read the flag as off for a moment and miss a
    // per-handle event (eviction, reclamation) the new keys depend on.
    g_quest_lean_producer_warm = false;
  } else {
    g_quest_lean_producer_warm = count_forgets;
  }
  // The producer scratch lives while the stats are latched on.
  if (count_forgets && !quest_lean_epoch_scratch_)
    quest_lean_epoch_scratch_ = std::make_shared<QuestLeanEpochScratch>();
  else if (!count_forgets && quest_lean_epoch_scratch_)
    quest_lean_epoch_scratch_.reset();
}

// Under render_mutex_, right after a Present was queued.
void Gta4NativeGraphicsSystem::QuestLeanNoteQueuedPresents(uint32_t queued) {
  auto& gauge = g_quest_lean_counts[kQuestLeanQueuedPresentsMax];
  if (queued > gauge.load(std::memory_order_relaxed))
    gauge.store(queued, std::memory_order_relaxed);
  if (queued > MaxQueuedTitlePresents()) QuestLeanAdd(kQuestLeanQueuedPresentsOver);
}

// ---------------------------------------------------------------------------
// Render worker
// ---------------------------------------------------------------------------

// Every command the worker takes, before its pending state is applied.
void Gta4NativeGraphicsSystem::QuestLeanStatsOnWorkerIntake(const NativeCommand& command) {
  QuestLeanWorkerStats* stats = quest_lean_worker_stats_.get();
  if (!stats) return;
  const uint32_t type = uint32_t(command.type);
  ++stats->window.types[std::min<uint32_t>(type, 63)];
  stats->frame_type_hash = QuestLeanMix(stats->frame_type_hash, type);
  switch (command.type) {
    case CommandType::kRegisterShader:
    case CommandType::kDeviceCreated:
    case CommandType::kDeviceDestroyed:
      // Shader handles may name other shaders afterwards: a new material epoch.
      ++stats->shader_epoch;
      break;
    case CommandType::kResolve:
    case CommandType::kDepthSurfaceHandoff:
      ++stats->resolve_interval;
      break;
    default:
      break;
  }
}

void Gta4NativeGraphicsSystem::QuestLeanStatsOnWorkerDrop(const NativeCommand& command) {
  (void)command;
  if (QuestLeanWorkerStats* stats = quest_lean_worker_stats_.get()) ++stats->window.drops;
}

// A draw/clear/resolve/handoff the worker finished, right before
// retain_assembled (the O1 point of the plan).
void Gta4NativeGraphicsSystem::QuestLeanStatsOnWorkerDraw(NativeCommand& command) {
  QuestLeanWorkerStats* stats = quest_lean_worker_stats_.get();
  if (!stats) return;
  if (command.type != CommandType::kDrawPrimitive &&
      command.type != CommandType::kDrawPrimitiveUp &&
      command.type != CommandType::kDrawIndexedPrimitive) {
    return;
  }
  auto& window = stats->window;
  // Captured while the producer had the stats off (its latch and this one are
  // 1-2 frames apart after a live toggle): no producer keys, left out.
  if (!command.quest_lean_keys.producer_stamped) {
    ++window.unstamped;
    return;
  }
  ++window.draws;
  if (quest_lean_worker_mode_ >= 2) {
    // Per-occurrence values (LightingContext ids, draw_id, generations) are in
    // the digest, so the per-frame fold is never stable across frames: it only
    // measures the digest's cost here; O1 compares it old-vs-new per draw.
    stats->frame_draw_digest =
        QuestLeanMix(stats->frame_draw_digest, CanonicalDrawDigest(command, true));
    ++window.digests;
  }
  if (command.type == CommandType::kDrawPrimitiveUp) {
    ++window.draws_up;
    return;
  }
  const bool indexed = command.type == CommandType::kDrawIndexedPrimitive;
  ++(indexed ? window.draws_indexed : window.draws_nonindexed);
  bool replay = false;
  if (indexed && command.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
    DrawIndexedPrimitiveCommand draw;
    std::memcpy(&draw, command.bytes.data(), sizeof(draw));
    replay = (draw.origin_flags & kDrawCommandOriginCachedReplay) != 0;
  }
  const bool role_none = command.lighting.role == LightPassRole::kNone;
  const bool temporal = command.temporal_instance != nullptr;
  const bool envelope = command.fire_trace || command.tv_trace || command.phone_trace ||
                        command.gpu_pass_origin.source != GpuPassOriginSource::kNone;
  const bool postfx = command.render_phase == RenderPhase::kCompositePostFx;
  window.role_light += !role_none;
  window.temporal += temporal;
  window.envelope += envelope;
  window.replay += replay;
  window.postfx += postfx;
  // The plan's P0 definition: role none, no temporal / UP / envelope.
  const bool candidate = role_none && !temporal && !envelope;
  if (candidate) {
    ++window.candidates;
    window.cand_indexed += indexed;
    window.cand_replay += replay;
    window.cand_postfx += postfx;
  }

  const NativePipelineState* state = command.pipeline_state.get();
  if (!state) {
    ++window.no_state;
    return;
  }
  ++window.keyed;
  {
    // Register file (what the producer captured) against the Set* stream (the
    // worker's pipeline snapshot); only handles both sides name are compared.
    const size_t origin = replay ? 1 : 0;
    ++window.regfile_draws[origin];
    bool textures = false;
    for (uint32_t mask = command.used_texture_mask; mask; mask &= mask - 1) {
      const uint32_t stage = uint32_t(std::countr_zero(mask));
      if (stage >= command.textures.size()) break;
      const NativeTextureResource* texture = command.textures[stage].get();
      textures |= texture && state->textures[stage] && texture->handle != state->textures[stage];
    }
    bool streams = false;
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
      const NativeBufferResource* buffer = command.vertex_buffers[stream].get();
      const uint32_t handle = state->vertex_streams[stream].buffer;
      streams |= buffer && handle && buffer->handle != handle;
    }
    const NativeBufferResource* index = command.index_buffer.get();
    window.regfile_textures[origin] += textures;
    window.regfile_streams[origin] += streams;
    window.regfile_index[origin] +=
        index && state->index_buffer && index->handle != state->index_buffer;
    // Key fix: Set-time (recorder) vs draw-time (lean key) RT/DS descriptors.
    static_assert(sizeof(SurfaceDescriptor) == 9 * sizeof(uint32_t));
    bool targets = std::memcmp(&state->depth_stencil, &command.snapshot_depth_stencil,
                               sizeof(SurfaceDescriptor)) != 0;
    for (uint32_t target = 0; target < kRenderTargetCount; ++target)
      targets |= std::memcmp(&state->render_targets[target],
                             &command.snapshot_render_targets[target],
                             sizeof(SurfaceDescriptor)) != 0;
    window.regfile_targets[origin] += targets;
  }
  QuestLeanStatsKeys& keys = command.quest_lean_keys;
  keys.frame = stats->frame;
  keys.resolve_interval = stats->resolve_interval;
  // O8 (here and on the recorder) runs on lean candidates only: temporal,
  // light-role and envelope draws take other inputs (temporal_scene_binding,
  // target.temporal_shader, ...) the lean keys do not model.
  keys.candidate = candidate;
  const uint32_t frame = stats->frame;
  // Key fix: draws of a session's first producer frame are left out of every O8
  // table here (repeats still counted).
  const bool o8 = candidate && keys.o8_ready;
  window.o8_not_ready += candidate && !keys.o8_ready;
  const auto check_o8 = [stats, o8, frame](size_t check, uint64_t key, uint64_t output) {
    return o8 && QuestLeanCheckO8(stats->o8[check], QuestLeanWorkerStats::kCheckNames[check], key,
                                  output, frame);
  };
  // First violations of a texture-set table: the stages behind it (the
  // capture may replace a handle's resource by itself, e.g. two image-shape
  // fetches of one CPU texture thrashing the capture-cache slot: fetch-diff=1).
  const auto log_stages = [&command](const char* table, bool static_only) {
    std::string line = fmt::format("O8 violation table={} stages:", table);
    for (uint32_t mask = command.used_texture_mask; mask; mask &= mask - 1) {
      const uint32_t stage = uint32_t(std::countr_zero(mask));
      if (stage >= command.textures.size()) break;
      const NativeTextureResource* texture = command.textures[stage].get();
      if (static_only && QuestLeanTextureIsDynamic(texture)) continue;
      line += fmt::format(
          " [{} h={:08X} gen={} gpu={} origin={} packed-src={:08X}@{} fetch-diff={}]", stage,
          texture ? texture->handle : 0, texture ? texture->generation : 0,
          texture && texture->gpu_produced ? 1 : 0, texture ? uint32_t(texture->origin) : 0,
          texture && texture->packed_depth_source ? texture->packed_depth_source->handle : 0,
          texture && texture->packed_depth_source ? texture->packed_depth_source->generation : 0,
          texture && !NativeTextureImageFetchEqual(texture->fetch, command.texture_fetches[stage])
              ? 1
              : 0);
    }
    QuestLeanLog(line);
  };

  // Targets: 5 handles (+ surface epoch), and the 5 descriptors captured.
  std::array<uint32_t, kRenderTargetCount + 1> target_handles{};
  std::array<SurfaceDescriptor, kRenderTargetCount + 1> target_descriptors{};
  for (uint32_t target = 0; target < kRenderTargetCount; ++target) {
    target_handles[target] = command.snapshot_render_targets[target].handle;
    target_descriptors[target] = command.snapshot_render_targets[target];
  }
  target_handles[kRenderTargetCount] = command.snapshot_depth_stencil.handle;
  target_descriptors[kRenderTargetCount] = command.snapshot_depth_stencil;
  const uint64_t targets_key = QuestLeanMix(
      QuestLeanHash(target_handles.data(), sizeof(target_handles)), keys.surface_epoch);
  keys.targets_full = QuestLeanHash(target_descriptors.data(), sizeof(target_descriptors));
  check_o8(QuestLeanWorkerStats::kO8Targets, targets_key, keys.targets_full);

  // Fixed state: the raw words (producer), decode, and the worker's
  // depth-clamp edit with exactly the inputs it reads.
  const uint64_t fixed_key =
      keys.fixed_raw ? keys.fixed_raw : QuestLeanMix(command.captured_fixed_function_state_hash, 0);
  if (keys.fixed_raw) {
    check_o8(QuestLeanWorkerStats::kO8FixedDecode, keys.fixed_raw,
             command.captured_fixed_function_state_hash);
    uint32_t active_color_target_mask = 0;
    for (uint32_t target = 0; target < kRenderTargetCount; ++target)
      if (command.snapshot_render_targets[target].handle) active_color_target_mask |= 1u << target;
    uint64_t context = QuestLeanMix(keys.fixed_raw, active_color_target_mask);
    context = QuestLeanMix(context, IsLocalStencilSetup(command.lighting) ? 1 : 0);
    context = QuestLeanMix(context, REXCVAR_GET(gta4_native_debug_force_depth_clamp));
    check_o8(QuestLeanWorkerStats::kO8FixedRecorded, context,
             QuestLeanMix(command.recorded_fixed_function_state_hash,
                          command.pipeline_memo_signature));
  }

  // Material: VS, PS, declaration (by content: a lean capture interns
  // declarations by content), strides; outputs the shader objects, masks,
  // upload prefixes and the required-stream hint.
  const NativeShader* vertex_shader = state->vertex_shader_resource;
  const NativeShader* pixel_shader = state->pixel_shader_resource;
  const NativeVertexDeclaration* declaration = state->vertex_declaration_resource.get();
  {
    std::array<uint32_t, 3 + 2 * kVertexStreamCount> words{};
    words[0] = state->vertex_shader;
    words[1] = state->pixel_shader;
    words[2] = state->vertex_declaration;
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
      words[3 + stream] = state->vertex_streams[stream].stride;
      words[3 + kVertexStreamCount + stream] = state->vertex_streams[stream].stride_words;
    }
    keys.material = QuestLeanMix(
        QuestLeanHash(words.data(), sizeof(words), declaration ? declaration->content_hash : 0),
        stats->shader_epoch);
    const std::array<uint64_t, 9> outputs{
        QuestLeanHandleBits(vertex_shader),
        QuestLeanHandleBits(pixel_shader),
        vertex_shader ? vertex_shader->hash : 0,
        pixel_shader ? pixel_shader->hash : 0,
        declaration ? declaration->content_hash : 0,
        command.used_texture_mask,
        NativeConstantUploadPrefix(vertex_shader, kVertexConstantsSize),
        NativeConstantUploadPrefix(pixel_shader, kPixelConstantsSize),
        command.quest_required_streams,
    };
    check_o8(QuestLeanWorkerStats::kO8Material, keys.material,
             QuestLeanHash(outputs.data(), sizeof(outputs)));
  }

  // Texture set: used stages' handle + full fetch (+ the capture epoch) ->
  // generations; and the share of dynamic (GPU-produced) stages.
  uint64_t texset_raw = 0;
  uint64_t texset_key = 0;
  uint64_t texset_h_key = 0;   // Key fix: per-handle epochs
  uint64_t texset_hs_key = 0;  // ... static stages only
  bool has_static_stage = false;
  std::array<uint64_t, kTextureStageCount> stage_repeat_keys;  // stage-h repeats
  size_t stage_repeat_count = 0;
  {
    struct StageRaw {
      uint32_t stage;
      uint32_t handle;
      std::array<uint32_t, 6> fetch;
    };
    struct StageOut {
      uint64_t stage;
      uint64_t generation;
      uint64_t packed_generation;
    };
    static_assert(sizeof(StageRaw) == 32 && sizeof(StageOut) == 24);
    std::array<StageRaw, kTextureStageCount> raw;
    std::array<StageOut, kTextureStageCount> out;
    // Key fix: the static stages apart (QuestLeanTextureIsDynamic).
    std::array<StageRaw, kTextureStageCount> static_raw;
    std::array<StageOut, kTextureStageCount> static_out;
    size_t static_count = 0;
    size_t count = 0;
    bool dynamic = false;
    for (uint32_t mask = command.used_texture_mask; mask; mask &= mask - 1) {
      const uint32_t stage = uint32_t(std::countr_zero(mask));
      if (stage >= command.textures.size()) break;
      const xenos::xe_gpu_texture_fetch_t& fetch = command.texture_fetches[stage];
      const NativeTextureResource* texture = command.textures[stage].get();
      // The handle a lean capture reads: the register file's (the captured
      // resource's), else the Set* stream's.
      raw[count] = {stage, texture ? texture->handle : state->textures[stage],
                    {fetch.dword_0, fetch.dword_1, fetch.dword_2, fetch.dword_3, fetch.dword_4,
                     fetch.dword_5}};
      out[count] = {stage, texture ? texture->generation : 0,
                    texture && texture->packed_depth_source
                        ? texture->packed_depth_source->generation
                        : 0};
      if (!QuestLeanTextureIsDynamic(texture)) {
        static_raw[static_count] = raw[count];
        static_out[static_count] = out[count];
        ++static_count;
      }
      ++count;
      ++window.stages;
      if (!texture) {
        ++window.stages_null;
      } else if (texture->origin == NativeTextureOrigin::kPackedDepthAlias ||
                 texture->packed_depth_source) {
        ++window.stages_packed;
        dynamic = true;
      } else if (texture->gpu_produced) {
        const bool depth = texture->info.format == xenos::TextureFormat::k_24_8 ||
                           texture->info.format == xenos::TextureFormat::k_24_8_FLOAT;
        // Shadow maps: depth rendered into a square surface (shadow_map_draw).
        ++(depth ? (texture->info.width == texture->info.height ? window.stages_shadow
                                                                : window.stages_depth)
                 : window.stages_resolve);
        dynamic = true;
      } else if (texture->origin == NativeTextureOrigin::kHostReplacement) {
        ++window.stages_host;
      }
    }
    window.draws_dynamic += dynamic;
    keys.dynamic_textures = dynamic;
    texset_raw = QuestLeanHash(raw.data(), count * sizeof(StageRaw), command.used_texture_mask);
    const uint64_t generations = QuestLeanHash(out.data(), count * sizeof(StageOut));
    keys.texset_gen = QuestLeanMix(texset_raw, generations);
    if (keys.texture_epoch) {
      texset_key = QuestLeanMix(texset_raw, keys.texture_epoch);
      check_o8(QuestLeanWorkerStats::kO8Texset, QuestLeanMix(texset_key, frame), generations);
      if (o8) {
        uint64_t previous = 0;
        stats->texset_xf.Check(texset_key, generations, previous);
      }
    } else {
      // Epoch moved during the capture: a key no lean capture would share.
      ++window.texset_epoch_invalid;
      texset_key = QuestLeanMix(texset_raw, ~++stats->unique_serial);
    }

    // Key fix: per-handle epochs. In-frame -> generations (gating), and across
    // frames (info: what a lean capture would keep reusing); the static stages
    // across frames are gating (texset-s-xf: no frame in the key).
    if (keys.texture_handle_epoch) {
      texset_h_key = QuestLeanMix(texset_raw, keys.texture_handle_epoch);
      if (check_o8(QuestLeanWorkerStats::kO8TexsetHandle, QuestLeanMix(texset_h_key, frame),
                   generations))
        log_stages("texset-h", false);
      if (o8) {
        uint64_t previous = 0;
        stats->texset_h_xf.Check(texset_h_key, generations, previous);
      }
    } else {
      ++window.texset_h_invalid;
      texset_h_key = QuestLeanMix(texset_raw, ~++stats->unique_serial);
    }
    // Only draws with at least one static stage: without one the key would be
    // Hash(empty, mask) and the output a constant (a free repeat, never a
    // violation), padding texset-s-xf's coverage and texset-hs's repeats.
    has_static_stage = static_count != 0;
    if (has_static_stage) {
      const uint64_t static_raw_hash = QuestLeanHash(
          static_raw.data(), static_count * sizeof(StageRaw), command.used_texture_mask);
      if (keys.texture_static_epoch) {
        texset_hs_key = QuestLeanMix(static_raw_hash, keys.texture_static_epoch);
        if (check_o8(QuestLeanWorkerStats::kO8TexsetStaticXf, texset_hs_key,
                     QuestLeanHash(static_out.data(), static_count * sizeof(StageOut))))
          log_stages("texset-s-xf", true);
      } else {
        texset_hs_key = QuestLeanMix(static_raw_hash, ~++stats->unique_serial);
      }
    }

    // stage-xf (gating): every used stage on its own, keyed by the producer
    // (stage, handle, fetch, the handle's epoch, session, resets) -- not by the
    // class of what was captured -> (dynamic class, generation if static,
    // packed depth source handle); a packed alias also (that key + source
    // handle + source epoch) -> source generation. aux: the generation, for
    // the old -> new of the first violations.
    const QuestLeanStageKeys* stage_keys = keys.stages.get();
    for (uint32_t mask = command.used_texture_mask; mask; mask &= mask - 1) {
      const uint32_t stage = uint32_t(std::countr_zero(mask));
      if (stage >= command.textures.size() || stage >= kTextureStageCount) break;
      const NativeTextureResource* texture = command.textures[stage].get();
      const uint32_t handle = texture ? texture->handle : state->textures[stage];
      if (!handle) continue;  // no capture, no key
      if (!stage_keys || !(stage_keys->valid_mask & (uint32_t{1} << stage))) {
        if (candidate) ++window.stage_xf_invalid;
        continue;
      }
      const uint64_t stage_key = stage_keys->key[stage];
      if (candidate) stage_repeat_keys[stage_repeat_count++] = stage_key;
      if (!o8) continue;
      const bool dynamic = QuestLeanTextureIsDynamic(texture);
      const uint64_t generation = texture ? texture->generation : 0;
      const NativeTextureResource* source =
          texture ? texture->packed_depth_source.get() : nullptr;
      uint64_t output = QuestLeanMix(dynamic ? 2 : texture ? 1 : 0, dynamic ? 0 : generation);
      output = QuestLeanMix(output, source ? source->handle : 0);
      QuestLeanO8Table& table = stats->o8[QuestLeanWorkerStats::kO8StageXf];
      uint64_t previous = 0;
      uint64_t previous_generation = generation;
      if (!table.Check(stage_key, output, previous, generation, &previous_generation) &&
          table.logged < 8) {
        ++table.logged;
        QuestLeanLog(fmt::format(
            "O8 violation table=stage-xf key={:016X} stage={} handle={:08X} gen {} -> {} "
            "dynamic={} gpu={} origin={} packed-src={:08X} fetch-diff={} frame={}",
            stage_key, stage, handle, previous_generation, generation, dynamic,
            texture && texture->gpu_produced ? 1 : 0, texture ? uint32_t(texture->origin) : 0,
            source ? source->handle : 0,
            texture && !NativeTextureImageFetchEqual(texture->fetch, command.texture_fetches[stage])
                ? 1
                : 0,
            frame));
      }
      if (source && (stage_keys->packed_mask & (uint32_t{1} << stage))) {
        // Packed source part (same gate): counted apart as well.
        const uint64_t violations = table.violations;
        uint64_t previous_source = source->generation;
        ++window.stage_xf_packed_checks;
        if (!table.Check(stage_keys->packed_key[stage], QuestLeanMix(4, source->generation),
                         previous, source->generation, &previous_source) &&
            table.logged < 8) {
          ++table.logged;
          QuestLeanLog(fmt::format(
              "O8 violation table=stage-xf (packed source) stage={} alias={:08X}@{} "
              "source={:08X} gen {} -> {} frame={}",
              stage, handle, generation, source->handle, previous_source, source->generation,
              frame));
        }
        window.stage_xf_packed_violations += table.violations - violations;
      }
    }
  }

  // Stream set: streams' handle/offset/stride/stride_words and the IB (+ the
  // buffer capture epoch) -> captured generations and content hashes.
  uint64_t streams_raw = 0;
  uint64_t streams_key = 0;
  uint64_t streams_h_key = 0;  // Key fix: per-handle epochs
  {
    struct StreamRaw {
      uint32_t stream, buffer, offset, stride, stride_words;
    };
    struct StreamOut {
      uint64_t stream, generation, content_hash;
    };
    static_assert(sizeof(StreamRaw) == 20 && sizeof(StreamOut) == 24);
    std::array<StreamRaw, kVertexStreamCount + 1> raw;
    std::array<StreamOut, kVertexStreamCount + 1> out;
    // Key fix: the captured buffers' guest headers (classifies a streams-h
    // violation: re-pointed buffer vs content rewritten in place).
    std::array<uint32_t, 3 * (kVertexStreamCount + 1)> headers{};
    size_t raw_count = 0;
    size_t out_count = 0;
    const auto note_header = [&headers](size_t index, const NativeBufferResource* buffer) {
      if (!buffer) return;
      headers[3 * index] = buffer->flags;
      headers[3 * index + 1] = buffer->guest_address;
      headers[3 * index + 2] = buffer->guest_size;
    };
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
      const auto& binding = state->vertex_streams[stream];
      const NativeBufferResource* buffer = command.vertex_buffers[stream].get();
      // The register file's handle (the captured buffer's), else the Set* one.
      const uint32_t handle = buffer ? buffer->handle : binding.buffer;
      if (handle)
        raw[raw_count++] = {stream, handle, binding.offset, binding.stride, binding.stride_words};
      if (buffer) out[out_count++] = {stream, buffer->generation, buffer->content_hash};
      note_header(stream, buffer);
    }
    if (indexed) {
      const NativeBufferResource* index = command.index_buffer.get();
      raw[raw_count++] = {kVertexStreamCount, index ? index->handle : state->index_buffer, 0, 0, 0};
      out[out_count++] = {kVertexStreamCount, index ? index->generation : 0,
                          index ? index->content_hash : 0};
      note_header(kVertexStreamCount, index);
    }
    streams_raw = QuestLeanHash(raw.data(), raw_count * sizeof(StreamRaw), indexed ? 1 : 0);
    const uint64_t outputs = QuestLeanHash(out.data(), out_count * sizeof(StreamOut));
    if (keys.buffer_epoch) {
      streams_key = QuestLeanMix(streams_raw, keys.buffer_epoch);
      check_o8(QuestLeanWorkerStats::kO8Streams, QuestLeanMix(streams_key, frame), outputs);
      if (o8) {
        uint64_t previous = 0;
        stats->streams_xf.Check(streams_key, outputs, previous);
      }
    } else {
      ++window.streams_epoch_invalid;
      streams_key = QuestLeanMix(streams_raw, ~++stats->unique_serial);
    }
    // Key fix: per-handle epochs, in-frame (gating) and across frames (info:
    // what the per-frame shadow validation must keep catching).
    if (keys.buffer_handle_epoch) {
      streams_h_key = QuestLeanMix(streams_raw, keys.buffer_handle_epoch);
      if (o8) {
        QuestLeanO8Table& table = stats->o8[QuestLeanWorkerStats::kO8StreamsHandle];
        const uint64_t header = QuestLeanHash(headers.data(), sizeof(headers));
        uint64_t previous = 0;
        uint64_t previous_header = header;
        if (!table.Check(QuestLeanMix(streams_h_key, frame), outputs, previous, header,
                         &previous_header)) {
          const bool header_changed = previous_header != header;
          window.streams_h_header_violations += header_changed;
          if (table.logged < 8) {
            ++table.logged;
            QuestLeanLog(fmt::format(
                "O8 violation table=streams-h key={:016X} output {:016X} -> {:016X} "
                "header-changed={} frame={}",
                streams_h_key, previous, outputs, header_changed, frame));
          }
        }
        stats->streams_h_xf.Check(streams_h_key, outputs, previous);
      }
    } else {
      ++window.streams_h_invalid;
      streams_h_key = QuestLeanMix(streams_raw, ~++stats->unique_serial);
    }
  }

  // Key repeats, over lean candidates only (what a lean capture would see).
  if (candidate) {
    auto& repeat = stats->repeat;
    repeat[QuestLeanWorkerStats::kTargets].Observe(targets_key, frame);
    repeat[QuestLeanWorkerStats::kTargetsFull].Observe(keys.targets_full, frame);
    repeat[QuestLeanWorkerStats::kFixed].Observe(fixed_key, frame);
    repeat[QuestLeanWorkerStats::kMaterial].Observe(keys.material, frame);
    repeat[QuestLeanWorkerStats::kTexset].Observe(texset_key, frame);
    repeat[QuestLeanWorkerStats::kTexsetRaw].Observe(texset_raw, frame);
    repeat[QuestLeanWorkerStats::kStreams].Observe(streams_key, frame);
    repeat[QuestLeanWorkerStats::kStreamsRaw].Observe(streams_raw, frame);
    repeat[QuestLeanWorkerStats::kTexsetHandle].Observe(texset_h_key, frame);
    if (has_static_stage)
      repeat[QuestLeanWorkerStats::kTexsetStatic].Observe(texset_hs_key, frame);
    repeat[QuestLeanWorkerStats::kStreamsHandle].Observe(streams_h_key, frame);
    for (size_t index = 0; index < stage_repeat_count; ++index)
      repeat[QuestLeanWorkerStats::kStageHandle].Observe(stage_repeat_keys[index], frame);
  }

  // Constants: upload prefixes, and the producer ring volume without content
  // dedupe (a bank is rewritten when its version or the needed prefix grows;
  // the ring segment, so the reuse, is per frame).
  const NativeShaderState* shader_state = command.shader_state.get();
  if (shader_state && shader_state->vertex_constants && shader_state->pixel_constants) {
    const uint32_t vertex_prefix = NativeConstantUploadPrefix(vertex_shader, kVertexConstantsSize);
    const uint32_t pixel_prefix = NativeConstantUploadPrefix(pixel_shader, kPixelConstantsSize);
    ++window.constant_draws;
    window.vertex_prefix_bytes += vertex_prefix;
    window.pixel_prefix_bytes += pixel_prefix;
    const auto aligned = [](uint32_t bytes) { return (uint64_t(bytes) + 63) & ~uint64_t(63); };
    stats->frame_naive_ring += aligned(vertex_prefix) + aligned(pixel_prefix);
    const auto& vertex_version = shader_state->vertex_constants;
    if (vertex_version != stats->last_vertex_version || vertex_prefix > stats->last_vertex_prefix) {
      stats->frame_lean_ring += aligned(vertex_prefix);
      stats->last_vertex_version = vertex_version;
      stats->last_vertex_prefix = vertex_prefix;
    }
    const auto& pixel_version = shader_state->pixel_constants;
    if (pixel_version != stats->last_pixel_version || pixel_prefix > stats->last_pixel_prefix) {
      stats->frame_lean_ring += aligned(pixel_prefix);
      stats->last_pixel_version = pixel_version;
      stats->last_pixel_prefix = pixel_prefix;
    }
  }
}

void Gta4NativeGraphicsSystem::QuestLeanStatsOnTextureLock(bool flushed_pending_frame,
                                                           bool succeeded,
                                                           const TextureLockResult& result) {
  QuestLeanWorkerStats* stats = quest_lean_worker_stats_.get();
  if (!stats) return;
  ++stats->window.locks;
  if (flushed_pending_frame) ++stats->frame_flushes;
  if (succeeded) stats->window.readback_copies += result.copied_to_guest;
  else ++stats->window.lock_failures;
}

// The worker's Present, before the assembled frame is handed over: closes the
// frame's O7 record, reports every ~5 s and latches the mode for the next frame.
void Gta4NativeGraphicsSystem::QuestLeanStatsOnWorkerPresent(const PresentCommand& present) {
  (void)present;
  if (QuestLeanWorkerStats* stats = quest_lean_worker_stats_.get()) {
    auto& window = stats->window;
    ++window.frames;
    // O7: the frame this Present closes (pipelined: the assembled frame).
    std::array<uint64_t, 12> protocol{};
    protocol[0] = stats->frame_type_hash;
    if (pipelined_recording_) {
      const NativeConstantBound& bound = assembly_constant_bound_;
      protocol[1] = bound.all_draws;
      protocol[2] = bound.draws;
      protocol[3] = bound.resolves;
      protocol[4] = bound.depth_handoffs;
      protocol[5] = bound.bytes;
      protocol[6] = bound.swap_scan.size();
      protocol[7] = bound.packed_alias_generations.size();
      protocol[8] = bound.has_water;
      // The release-effect sequence (resource, generation, empty-frame flag).
      uint64_t releases = assembly_release_effects_.size();
      for (const NativeReleaseEffect& effect : assembly_release_effects_) {
        releases = QuestLeanMix(releases, effect.release.resource);
        releases = QuestLeanMix(releases, effect.released_texture_generation);
        releases = QuestLeanMix(releases, effect.frame_was_empty ? 1 : 0);
      }
      protocol[9] = releases;
      window.bound_all_draws += bound.all_draws;
      window.bound_draws += bound.draws;
      window.bound_resolves += bound.resolves;
      window.bound_handoffs += bound.depth_handoffs;
      window.bound_bytes += bound.bytes;
      window.bound_scan += bound.swap_scan.size();
      window.bound_water += bound.has_water;
      window.release_effects += assembly_release_effects_.size();
      // Every retained command advances scan_commands, so the two must agree.
      // A recorder-sync command (RegisterShader / RegisterReflectionTarget /
      // DeviceCreated) mid-frame swaps the assembly out and back, and the swap
      // back resets assembly_constant_bound_ while the partial frame returns:
      // then PlanResolveSwap's scan indices, has_water and the constant bound
      // of that frame no longer describe it (CpFrameIndex material for P5).
      if (bound.scan_commands != assembly_frame_.size()) ++window.bound_desync_frames;
    }
    protocol[10] = stats->frame_flushes;
    protocol[11] = stats->frame_draw_digest;
    stats->last_frame_digest = QuestLeanHash(protocol.data(), sizeof(protocol));
    stats->last_frame_draw_digest = stats->frame_draw_digest;
    window.flushes += stats->frame_flushes;
    window.lean_ring += stats->frame_lean_ring;
    window.lean_ring_max = std::max(window.lean_ring_max, stats->frame_lean_ring);
    window.naive_ring += stats->frame_naive_ring;
    window.naive_ring_max = std::max(window.naive_ring_max, stats->frame_naive_ring);
    // The current ring (content-deduped) bytes this frame used in its segment.
    const uint64_t worker_ring = uint64_t(worker_ring_cursor_);
    window.worker_ring += worker_ring;
    window.worker_ring_max = std::max(window.worker_ring_max, worker_ring);
    // Next frame.
    stats->frame_type_hash = 0;
    stats->frame_draw_digest = 0;
    stats->frame_flushes = 0;
    stats->frame_lean_ring = 0;
    stats->frame_naive_ring = 0;
    stats->last_vertex_version = nullptr;
    stats->last_vertex_prefix = 0;
    stats->last_pixel_version = nullptr;
    stats->last_pixel_prefix = 0;
    stats->resolve_interval = 0;
    ++stats->frame;
    const uint64_t now = rex::chrono::Clock::QueryHostTickCount();
    const uint64_t frequency = rex::chrono::Clock::QueryHostTickFrequency();
    if (!window.begin_tick) {
      window.begin_tick = now;
    } else if (frequency && double(now - window.begin_tick) >=
                                kQuestLeanReportSeconds * double(frequency)) {
      QuestLeanStatsReport(*stats, double(now - window.begin_tick) / double(frequency));
      stats->ResetWindow(now);
    }
  }
  const uint32_t mode = REXCVAR_GET(gta4_quest_lean_stats);
  if (mode && !quest_lean_worker_stats_) {
    quest_lean_worker_stats_ = std::make_shared<QuestLeanWorkerStats>();
    for (QuestLeanCount count = QuestLeanCount(0); count < kQuestLeanCountCount;
         count = QuestLeanCount(count + 1))
      QuestLeanTake(count);
    QuestLeanLog(fmt::format("on: mode={} (P0 telemetry, report every {:.0f} s)", mode,
                             kQuestLeanReportSeconds));
  } else if (!mode && quest_lean_worker_stats_) {
    quest_lean_worker_stats_.reset();
    QuestLeanLog("off");
  }
  quest_lean_worker_mode_ = mode;
  g_quest_lean_stats_on.store(mode != 0, std::memory_order_relaxed);
}

void Gta4NativeGraphicsSystem::QuestLeanStatsReport(QuestLeanWorkerStats& stats, double seconds) {
  using Stats = QuestLeanWorkerStats;
  const auto& window = stats.window;
  const uint64_t frames = window.frames;
  const auto per = [frames](uint64_t value) { return QuestLeanPer(value, frames); };
  constexpr double kMiB = 1024.0 * 1024.0;

  // Key repeats (candidates).
  {
    std::string line = fmt::format("repeat% over {:.0f} cand/frame (last/frame/xf):",
                                   per(window.candidates));
    for (size_t kind = 0; kind < Stats::kKindCount; ++kind) {
      const QuestLeanRepeatSet& set = stats.repeat[kind];
      line += fmt::format(" {}={:.1f}/{:.1f}/{:.1f}", Stats::kKindNames[kind],
                          QuestLeanPercent(set.equal_last, set.draws),
                          QuestLeanPercent(set.in_frame, set.draws),
                          QuestLeanPercent(set.cross_frame, set.draws));
      if (set.overflow) line += fmt::format("(ovf {})", set.overflow);
    }
    QuestLeanLog(line);
  }

  // Draw mix, candidates, dynamic stages.
  QuestLeanLog(fmt::format(
      "draws/frame={:.0f} up={:.1f} idx={:.0f} nonidx={:.1f} drops={:.2f} | cand={:.1f}% "
      "(of them idx={:.1f}% replay={:.1f}% postfx={:.1f}%) light={:.1f}% temporal={:.1f}% "
      "envelope={:.1f}% replay={:.1f}% | stages/draw={:.2f} dynamic={:.1f}% (resolve={:.1f} "
      "depth={:.1f} shadow={:.1f} packed={:.1f}) host={:.1f}% null={:.1f}% dyn-draws={:.1f}% "
      "| unstamped={} epoch-invalid tex={} buf={} (per-handle tex={} buf={}) | frames={} "
      "{:.1f}s",
      per(window.draws), per(window.draws_up), per(window.draws_indexed),
      per(window.draws_nonindexed), per(window.drops),
      QuestLeanPercent(window.candidates, window.draws),
      QuestLeanPercent(window.cand_indexed, window.candidates),
      QuestLeanPercent(window.cand_replay, window.candidates),
      QuestLeanPercent(window.cand_postfx, window.candidates),
      QuestLeanPercent(window.role_light, window.draws),
      QuestLeanPercent(window.temporal, window.draws),
      QuestLeanPercent(window.envelope, window.draws),
      QuestLeanPercent(window.replay, window.draws),
      window.keyed ? double(window.stages) / double(window.keyed) : 0.0,
      QuestLeanPercent(window.stages_resolve + window.stages_depth + window.stages_shadow +
                           window.stages_packed,
                       window.stages),
      QuestLeanPercent(window.stages_resolve, window.stages),
      QuestLeanPercent(window.stages_depth, window.stages),
      QuestLeanPercent(window.stages_shadow, window.stages),
      QuestLeanPercent(window.stages_packed, window.stages),
      QuestLeanPercent(window.stages_host, window.stages),
      QuestLeanPercent(window.stages_null, window.stages),
      QuestLeanPercent(window.draws_dynamic, window.keyed), window.unstamped,
      window.texset_epoch_invalid, window.streams_epoch_invalid, window.texset_h_invalid,
      window.streams_h_invalid, frames, seconds));

  // Constants and ring volume.
  QuestLeanLog(fmt::format(
      "constants: mean prefix vs={:.0f} ps={:.0f} B over {:.0f} draws/frame | ring/frame "
      "lean(no dedupe)={:.2f} MB max={:.2f} | naive(every draw)={:.2f} max={:.2f} | "
      "worker(dedupe)={:.2f} max={:.2f} | budget 7 MB",
      window.constant_draws ? double(window.vertex_prefix_bytes) / double(window.constant_draws)
                            : 0.0,
      window.constant_draws ? double(window.pixel_prefix_bytes) / double(window.constant_draws)
                            : 0.0,
      per(window.constant_draws), per(window.lean_ring) / kMiB,
      double(window.lean_ring_max) / kMiB, per(window.naive_ring) / kMiB,
      double(window.naive_ring_max) / kMiB, per(window.worker_ring) / kMiB,
      double(window.worker_ring_max) / kMiB));

  // O8 (worker tables now; recorder tables from the atomics it flushed).
  const uint64_t pipeline_checks = QuestLeanTake(kQuestLeanRecPipelineChecks);
  const uint64_t pipeline_repeats = QuestLeanTake(kQuestLeanRecPipelineRepeats);
  const uint64_t pipeline_violations = QuestLeanTake(kQuestLeanRecPipelineViolations);
  const uint64_t view_checks = QuestLeanTake(kQuestLeanRecViewChecks);
  const uint64_t view_repeats = QuestLeanTake(kQuestLeanRecViewRepeats);
  const uint64_t view_violations = QuestLeanTake(kQuestLeanRecViewViolations);
  const uint64_t view_xf_checks = QuestLeanTake(kQuestLeanRecViewXfChecks);
  const uint64_t view_xf_repeats = QuestLeanTake(kQuestLeanRecViewXfRepeats);
  const uint64_t view_xf_changes = QuestLeanTake(kQuestLeanRecViewXfChanges);
  const uint64_t pipeline_xf_checks = QuestLeanTake(kQuestLeanRecPipelineXfChecks);
  const uint64_t pipeline_xf_repeats = QuestLeanTake(kQuestLeanRecPipelineXfRepeats);
  const uint64_t pipeline_xf_key_incomplete = QuestLeanTake(kQuestLeanRecPipelineXfKeyIncomplete);
  const uint64_t pipeline_xf_host_epoch = QuestLeanTake(kQuestLeanRecPipelineXfHostEpoch);
  const uint64_t recorded_frames = QuestLeanTake(kQuestLeanRecFrames);
  const uint64_t binds = QuestLeanTake(kQuestLeanRecBinds);
  const uint64_t keyed_binds = QuestLeanTake(kQuestLeanRecKeyed);
  const uint64_t non_candidate_binds = QuestLeanTake(kQuestLeanRecNonCandidateBinds);
  // Key fix (recorder).
  const uint64_t target_checks = QuestLeanTake(kQuestLeanRecTargetChecks);
  const uint64_t target_repeats = QuestLeanTake(kQuestLeanRecTargetRepeats);
  const uint64_t target_violations = QuestLeanTake(kQuestLeanRecTargetViolations);
  const uint64_t target_set_diffs = QuestLeanTake(kQuestLeanRecTargetSetDiffs);
  const uint64_t target_xf_checks = QuestLeanTake(kQuestLeanRecTargetXfChecks);
  const uint64_t target_xf_repeats = QuestLeanTake(kQuestLeanRecTargetXfRepeats);
  const uint64_t target_xf_changes = QuestLeanTake(kQuestLeanRecTargetXfChanges);
  const uint64_t target_memo_served = QuestLeanTake(kQuestLeanRecTargetMemoServed);
  const uint64_t target_full = QuestLeanTake(kQuestLeanRecTargetFull);
  const uint64_t target_unpaired = QuestLeanTake(kQuestLeanRecTargetUnpaired);
  const uint32_t target_memo_mode = g_quest_lean_target_memo_mode.load(std::memory_order_relaxed);
  const uint64_t view_static_checks = QuestLeanTake(kQuestLeanRecViewStaticChecks);
  const uint64_t view_static_repeats = QuestLeanTake(kQuestLeanRecViewStaticRepeats);
  const uint64_t view_static_violations = QuestLeanTake(kQuestLeanRecViewStaticViolations);
  const uint64_t view_static_xf_checks = QuestLeanTake(kQuestLeanRecViewStaticXfChecks);
  const uint64_t view_static_xf_repeats = QuestLeanTake(kQuestLeanRecViewStaticXfRepeats);
  const uint64_t view_static_xf_changes = QuestLeanTake(kQuestLeanRecViewStaticXfChanges);
  const uint64_t view_dynamic_checks = QuestLeanTake(kQuestLeanRecViewDynamicChecks);
  const uint64_t view_dynamic_repeats = QuestLeanTake(kQuestLeanRecViewDynamicRepeats);
  const uint64_t view_dynamic_changes = QuestLeanTake(kQuestLeanRecViewDynamicChanges);
  const uint64_t rec_stages_static = QuestLeanTake(kQuestLeanRecStagesStatic);
  const uint64_t rec_stages_dynamic = QuestLeanTake(kQuestLeanRecStagesDynamic);
  const uint64_t rec_stages_reflection = QuestLeanTake(kQuestLeanRecStagesReflectionOnly);
  const uint64_t rec_stages_swap = QuestLeanTake(kQuestLeanRecStagesSwapOnly);
  const uint64_t rec_binds_dynamic = QuestLeanTake(kQuestLeanRecBindsDynamic);

  // This window's gating tables, folded into the session totals (never reset
  // while the stats stay on).
  std::array<uint64_t, Stats::kGateCount> gate_checks{}, gate_repeats{}, gate_violations{};
  for (size_t check = 0; check < Stats::kO8CheckCount; ++check) {
    gate_checks[check] = stats.o8[check].checks;
    gate_repeats[check] = stats.o8[check].repeats;
    gate_violations[check] = stats.o8[check].violations;
  }
  gate_checks[Stats::kGatePipeline] = pipeline_checks;
  gate_repeats[Stats::kGatePipeline] = pipeline_repeats;
  gate_violations[Stats::kGatePipeline] = pipeline_violations;
  gate_checks[Stats::kGateViews] = view_checks;
  gate_repeats[Stats::kGateViews] = view_repeats;
  gate_violations[Stats::kGateViews] = view_violations;
  gate_checks[Stats::kGateViewsXf] = view_xf_checks;
  gate_repeats[Stats::kGateViewsXf] = view_xf_repeats;
  gate_violations[Stats::kGateViewsXf] = view_xf_changes;
  gate_checks[Stats::kGateTargetsRt] = target_checks;
  gate_repeats[Stats::kGateTargetsRt] = target_repeats;
  gate_violations[Stats::kGateTargetsRt] = target_violations;
  gate_checks[Stats::kGateViewsStatic] = view_static_checks;
  gate_repeats[Stats::kGateViewsStatic] = view_static_repeats;
  gate_violations[Stats::kGateViewsStatic] = view_static_violations;
  gate_checks[Stats::kGateViewsStaticXf] = view_static_xf_checks;
  gate_repeats[Stats::kGateViewsStaticXf] = view_static_xf_repeats;
  gate_violations[Stats::kGateViewsStaticXf] = view_static_xf_changes;
  auto& session = stats.session;
  // Window / session O8 totals per verdict (P0 gates, key-fix gates).
  const auto gate_total = [](const auto& violations, uint32_t gates) {
    uint64_t total = 0;
    for (size_t gate = 0; gate < Stats::kGateCount; ++gate)
      if (gates & Stats::GateBit(gate)) total += violations[gate];
    return total;
  };
  for (size_t gate = 0; gate < Stats::kGateCount; ++gate) {
    session.checks[gate] += gate_checks[gate];
    session.repeats[gate] += gate_repeats[gate];
    session.violations[gate] += gate_violations[gate];
  }
  const uint64_t o8_violations = gate_total(gate_violations, Stats::kLegacyGates);
  const uint64_t o8_handle_violations = gate_total(gate_violations, Stats::kHandleGates);
  session.texset_h_xf_repeats += stats.texset_h_xf.repeats;
  session.texset_h_xf_changes += stats.texset_h_xf.violations;
  session.streams_h_xf_repeats += stats.streams_h_xf.repeats;
  session.streams_h_xf_changes += stats.streams_h_xf.violations;
  session.streams_h_header_violations += window.streams_h_header_violations;
  session.targets_set_diffs += target_set_diffs;
  session.target_memo_served += target_memo_served;
  session.target_full += target_full;
  session.o8_not_ready += window.o8_not_ready;
  session.stage_xf_packed_checks += window.stage_xf_packed_checks;
  session.stage_xf_packed_violations += window.stage_xf_packed_violations;
  session.stages_static += rec_stages_static;
  session.stages_dynamic += rec_stages_dynamic;
  session.texset_xf_repeats += stats.texset_xf.repeats;
  session.texset_xf_changes += stats.texset_xf.violations;
  session.streams_xf_repeats += stats.streams_xf.repeats;
  session.streams_xf_changes += stats.streams_xf.violations;
  session.pipeline_xf_checks += pipeline_xf_checks;
  session.pipeline_xf_repeats += pipeline_xf_repeats;
  session.pipeline_xf_key_incomplete += pipeline_xf_key_incomplete;
  session.pipeline_xf_host_epoch += pipeline_xf_host_epoch;
  session.frames += frames;
  session.draws += window.draws;
  session.candidates += window.candidates;
  session.ring_max = std::max(session.ring_max, window.lean_ring_max);
  for (size_t kind = 0; kind < Stats::kKindCount; ++kind) {
    session.repeat_draws[kind] += stats.repeat[kind].draws;
    session.repeat_in_frame[kind] += stats.repeat[kind].in_frame;
    session.repeat_cross_frame[kind] += stats.repeat[kind].cross_frame;
  }
  const uint64_t session_o8_violations = gate_total(session.violations, Stats::kLegacyGates);
  const uint64_t session_o8_handle_violations =
      gate_total(session.violations, Stats::kHandleGates);

  {
    // O8 runs on lean candidates only (worker and recorder). Gate marks: in
    // the P0 verdict only [p], the key-fix verdict only [k], both [pk].
    const auto mark = [](size_t gate) {
      const bool legacy = (Stats::kLegacyGates & Stats::GateBit(gate)) != 0;
      const bool handle = (Stats::kHandleGates & Stats::GateBit(gate)) != 0;
      return legacy && handle ? "pk" : legacy ? "p" : handle ? "k" : "i";
    };
    std::string line = "O8 window checks/repeats/violations:";
    for (size_t gate = 0; gate < Stats::kGateCount; ++gate)
      line += fmt::format(" {}[{}]={}/{}/{}", Stats::kGateNames[gate], mark(gate),
                          gate_checks[gate], gate_repeats[gate], gate_violations[gate]);
    line += fmt::format(
        " | binds={} keyed={} non-cand={} rec-frames={} | info xf-changes texset={}/{} "
        "streams={}/{} | total P0={} key-fix={}",
        binds, keyed_binds, non_candidate_binds, recorded_frames, stats.texset_xf.violations,
        stats.texset_xf.repeats, stats.streams_xf.violations, stats.streams_xf.repeats,
        o8_violations, o8_handle_violations);
    QuestLeanLog(line);
    std::string session_line =
        fmt::format("O8 session ({} frames) checks/repeats(%)/violations:", session.frames);
    for (size_t gate = 0; gate < Stats::kGateCount; ++gate)
      session_line += fmt::format(" {}[{}]={}/{:.1f}/{}", Stats::kGateNames[gate], mark(gate),
                                  session.checks[gate],
                                  QuestLeanPercent(session.repeats[gate], session.checks[gate]),
                                  session.violations[gate]);
    session_line += fmt::format(
        " | info xf-changes texset={}/{} streams={}/{} | total P0={} key-fix={}",
        session.texset_xf_changes, session.texset_xf_repeats, session.streams_xf_changes,
        session.streams_xf_repeats, session_o8_violations, session_o8_handle_violations);
    QuestLeanLog(session_line);
  }
  // Key fix: per-handle epochs, dynamic stages, targets (all informational).
  {
    const uint64_t texture_events = QuestLeanTake(kQuestLeanTextureEpochEvents);
    const uint64_t buffer_events = QuestLeanTake(kQuestLeanBufferEpochEvents);
    const uint64_t epoch_resets = QuestLeanTake(kQuestLeanEpochResets);
    const QuestLeanRepeatSet& texset_h = stats.repeat[Stats::kTexsetHandle];
    const QuestLeanRepeatSet& texset_hs = stats.repeat[Stats::kTexsetStatic];
    QuestLeanLog(fmt::format(
        "keys: epoch events/frame tex={:.1f} buf={:.1f} resets={} | xf-changes texset-h={}/{} "
        "streams-h={}/{} targets-rt={}/{} (of {}) | streams-h violations header-changed={} | "
        "targets-rt set-diff={} target_memo={} binds memo-served={} full={} unpaired={} | "
        "set-vs-draw RT/DS direct/replay={}/{} | static-stage draws={:.1f}% | stage-xf "
        "invalid={} packed checks={} violations={} | o8-not-ready draws={} | rec stages "
        "static={} dynamic={} ({:.1f}%; reflection-only={} swap-only={}) dyn-binds={:.1f}% "
        "views-d changes={}/{} (of {}) | session: texset-h xf-changes={}/{} streams-h "
        "xf-changes={}/{} header={} set-diff={} memo-served={} full={} packed={}/{} "
        "dynamic stages={:.1f}%",
        per(texture_events), per(buffer_events), epoch_resets, stats.texset_h_xf.violations,
        stats.texset_h_xf.repeats, stats.streams_h_xf.violations, stats.streams_h_xf.repeats,
        target_xf_changes, target_xf_repeats, target_xf_checks,
        window.streams_h_header_violations, target_set_diffs, target_memo_mode,
        target_memo_served, target_full, target_unpaired, window.regfile_targets[0],
        window.regfile_targets[1], QuestLeanPercent(texset_hs.draws, texset_h.draws),
        window.stage_xf_invalid, window.stage_xf_packed_checks,
        window.stage_xf_packed_violations, window.o8_not_ready, rec_stages_static,
        rec_stages_dynamic,
        QuestLeanPercent(rec_stages_dynamic, rec_stages_static + rec_stages_dynamic),
        rec_stages_reflection, rec_stages_swap, QuestLeanPercent(rec_binds_dynamic, keyed_binds),
        view_dynamic_changes, view_dynamic_repeats, view_dynamic_checks,
        session.texset_h_xf_changes, session.texset_h_xf_repeats, session.streams_h_xf_changes,
        session.streams_h_xf_repeats, session.streams_h_header_violations,
        session.targets_set_diffs, session.target_memo_served, session.target_full,
        session.stage_xf_packed_violations, session.stage_xf_packed_checks,
        QuestLeanPercent(session.stages_dynamic, session.stages_static + session.stages_dynamic)));
  }
  // Cross-frame pipeline memo (informational; key-incomplete must stay 0 for
  // P3/P4a's cross-frame pipeline memo, host_epoch events are expected).
  QuestLeanLog(fmt::format(
      "pipeline-xf: window checks={} repeats={} key-incomplete={} host_epoch={} | session "
      "checks={} repeats={:.1f}% key-incomplete={} host_epoch={}",
      pipeline_xf_checks, pipeline_xf_repeats, pipeline_xf_key_incomplete, pipeline_xf_host_epoch,
      session.pipeline_xf_checks,
      QuestLeanPercent(session.pipeline_xf_repeats, session.pipeline_xf_checks),
      session.pipeline_xf_key_incomplete, session.pipeline_xf_host_epoch));

  // P1 p: register file vs Set* stream, direct / cached-list replay.
  {
    const uint64_t shader_draws = QuestLeanTake(kQuestLeanRegfileDraws);
    const uint64_t shader_diffs = QuestLeanTake(kQuestLeanRegfileShaderDiffs);
    const uint64_t replay_shader_draws = QuestLeanTake(kQuestLeanRegfileReplayDraws);
    const uint64_t replay_shader_diffs = QuestLeanTake(kQuestLeanRegfileReplayShaderDiffs);
    QuestLeanLog(fmt::format(
        "regfile-vs-set direct/replay: draws={}/{} vs+ps={}/{} (of {}/{} producer draws) "
        "textures={}/{} streams={}/{} ib={}/{}",
        window.regfile_draws[0], window.regfile_draws[1], shader_diffs, replay_shader_diffs,
        shader_draws, replay_shader_draws, window.regfile_textures[0], window.regfile_textures[1],
        window.regfile_streams[0], window.regfile_streams[1], window.regfile_index[0],
        window.regfile_index[1]));
  }

  // O7 frame protocol.
  {
    const auto& types = window.types;
    const auto type = [&types, &per](CommandType command_type) {
      return per(types[std::min<size_t>(size_t(command_type), types.size() - 1)]);
    };
    uint64_t commands = 0;
    for (uint64_t count : types) commands += count;
    const uint64_t producer_frames = QuestLeanTake(kQuestLeanProducerFrames);
    const uint64_t texture_generations = QuestLeanTake(kQuestLeanTextureGenerations);
    const uint64_t buffer_generations = QuestLeanTake(kQuestLeanBufferGenerations);
    QuestLeanLog(fmt::format(
        "O7/frame: commands={:.0f} draws={:.0f} up={:.1f} clears={:.1f} resolves={:.1f} "
        "handoffs={:.2f} markers={:.1f} vdecls={:.0f} unlocks={:.1f} releases={:.1f} env={:.2f} "
        "temporal={:.2f} | bound all={:.0f} const={:.0f} res={:.1f} hand={:.2f} bytes={:.2f}MB "
        "scan={:.1f} water={:.2f} desync-frames={} | release-effects={:.2f} flushes={:.3f} "
        "(submits={:.3f}) "
        "locks={:.3f} copied-to-guest={:.3f} lock-fail={} | signals={} adv={} equal={} older={} | "
        "queued-presents max={} over={} | gens/frame tex={:.1f} buf={:.1f} | guest-read-asserts={} "
        "guest-writes-in-scope={} | digest={:016X} draws-digest={:016X}",
        per(commands), type(CommandType::kDrawIndexedPrimitive) + type(CommandType::kDrawPrimitive),
        type(CommandType::kDrawPrimitiveUp), type(CommandType::kClear), type(CommandType::kResolve),
        type(CommandType::kDepthSurfaceHandoff), type(CommandType::kRenderPhaseMarker),
        type(CommandType::kRegisterVertexDeclaration), type(CommandType::kResourceUnlock),
        type(CommandType::kReleaseResource), type(CommandType::kUpdateEnvironmentalData),
        type(CommandType::kTemporalUpdate), per(window.bound_all_draws), per(window.bound_draws),
        per(window.bound_resolves), per(window.bound_handoffs), per(window.bound_bytes) / kMiB,
        per(window.bound_scan), per(window.bound_water), window.bound_desync_frames,
        per(window.release_effects),
        per(window.flushes), 1.0 + per(window.flushes), per(window.locks),
        per(window.readback_copies), window.lock_failures, QuestLeanTake(kQuestLeanSignals),
        QuestLeanTake(kQuestLeanSignalsAdvanced), QuestLeanTake(kQuestLeanSignalsEqual),
        QuestLeanTake(kQuestLeanSignalsOlder),
        g_quest_lean_counts[kQuestLeanQueuedPresentsMax].load(std::memory_order_relaxed),
        QuestLeanTake(kQuestLeanQueuedPresentsOver),
        QuestLeanPer(texture_generations, producer_frames),
        QuestLeanPer(buffer_generations, producer_frames),
        g_quest_lean_counts[kQuestLeanGuestReadViolations].load(std::memory_order_relaxed),
        g_quest_lean_counts[kQuestLeanGuestWritesInScope].load(std::memory_order_relaxed),
        stats.last_frame_digest, stats.last_frame_draw_digest));
  }

  // Go / no-go (plan P0 exit), judged on the session totals: one clean window
  // never hides an earlier violation (an O8 violation makes the session
  // NO-GO for good), and a gating O8 table with too few repeats proves
  // nothing (coverage LOW refuses GO). The window values are shown beside.
  // Three lines: "(handle)" judges the key-fix keys (per-handle texture set, the
  // key-fix gates: static-stage views, targets-rt (full resolutions only; LOW while
  // a target_memo=2 hit served any bind), texset-s-xf, stage-xf, no P0 global-epoch
  // / all-stage-view tables); "(P0)" is the P0 verdict unchanged (global epochs, P0
  // gates), for comparison; "(P0 raw)" swaps the P0 texture set for the raw one and
  // waives the texset/streams coverage.
  // The handle line also shows the cross-frame repeats a P4 memo would see.
  {
    const auto window_in_frame = [&stats](size_t kind) {
      const QuestLeanRepeatSet& set = stats.repeat[kind];
      return QuestLeanPercent(set.in_frame, set.draws);
    };
    const auto session_in_frame = [&session](size_t kind) {
      return QuestLeanPercent(session.repeat_in_frame[kind], session.repeat_draws[kind]);
    };
    const auto session_cross_frame = [&session](size_t kind) {
      return QuestLeanPercent(session.repeat_cross_frame[kind], session.repeat_draws[kind]);
    };
    const double candidates = QuestLeanPercent(session.candidates, session.draws);
    const double material = session_in_frame(Stats::kMaterial);
    const double fixed = session_in_frame(Stats::kFixed);
    const double ring_max = double(session.ring_max);
    const bool candidates_ok = candidates >= 75.0;
    const bool ring_ok = ring_max <= kQuestLeanRingBudgetBytes;
    enum Verdict { kHandle, kP0, kP0Raw };
    for (const Verdict verdict : {kHandle, kP0, kP0Raw}) {
      const size_t texset_kind = verdict == kHandle ? Stats::kTexsetHandle
                                 : verdict == kP0   ? Stats::kTexset
                                                    : Stats::kTexsetRaw;
      const size_t streams_kind = verdict == kHandle ? Stats::kStreamsHandle
                                  : verdict == kP0   ? Stats::kStreams
                                                     : Stats::kStreamsRaw;
      const uint32_t gates = verdict == kHandle ? Stats::kHandleGates : Stats::kLegacyGates;
      const uint64_t session_violations =
          verdict == kHandle ? session_o8_handle_violations : session_o8_violations;
      const uint64_t window_violations =
          verdict == kHandle ? o8_handle_violations : o8_violations;
      const bool o8_ok = session_violations == 0;
      const double texset = session_in_frame(texset_kind);
      const bool repeat_ok = material >= 85.0 && fixed >= 85.0 && texset >= 85.0;
      std::string low;
      for (size_t gate = 0; gate < Stats::kGateCount; ++gate) {
        if (!(gates & Stats::GateBit(gate))) continue;
        if (verdict == kP0Raw && (gate == Stats::kO8Texset || gate == Stats::kO8Streams)) continue;
        if (QuestLeanPercent(session.repeats[gate], session.checks[gate]) <
            Stats::kMinCoveragePercent) {
          low += low.empty() ? "" : ",";
          low += Stats::kGateNames[gate];
        } else if (verdict == kHandle && gate == Stats::kGateTargetsRt &&
                   session.target_memo_served) {
          // Binds a target_memo=2 hit served were never checked: targets-rt
          // proves nothing for them (run the lean stats with target_memo 0/1).
          low += low.empty() ? "" : ",";
          low += "targets-rt(n/a: target_memo=2)";
        }
      }
      const bool coverage_ok = low.empty();
      const std::string cross_frame =
          verdict == kHandle
              ? fmt::format(" xf repeat texset-h={:.1f}% texset-hs={:.1f}% (over the {:.1f}% "
                            "with a static stage) stage-h={:.1f}% streams-h={:.1f}% "
                            "targets-full={:.1f}% material={:.1f}% fixed={:.1f}%; target_memo={} "
                            "(targets-rt binds memo-served={} full={});",
                            session_cross_frame(Stats::kTexsetHandle),
                            session_cross_frame(Stats::kTexsetStatic),
                            QuestLeanPercent(session.repeat_draws[Stats::kTexsetStatic],
                                             session.repeat_draws[Stats::kTexsetHandle]),
                            session_cross_frame(Stats::kStageHandle),
                            session_cross_frame(Stats::kStreamsHandle),
                            session_cross_frame(Stats::kTargetsFull),
                            session_cross_frame(Stats::kMaterial),
                            session_cross_frame(Stats::kFixed), target_memo_mode,
                            session.target_memo_served, session.target_full)
              : std::string();
      QuestLeanLog(fmt::format(
          "go/no-go{}: session {} frames: candidates={:.1f}% (>=75 {}) in-frame repeat "
          "material={:.1f}% fixed={:.1f}% {}={:.1f}% (>=85 {}) [{}={:.1f}%]{} ring max={:.2f} MB "
          "(<=7 {}) O8 total={} ({}{}) coverage {}{} | window: candidates={:.1f}% material={:.1f}% "
          "fixed={:.1f}% {}={:.1f}% ring max={:.2f} MB O8={} => {}",
          verdict == kHandle ? "(handle)" : verdict == kP0 ? "(P0)" : "(P0 raw)", session.frames,
          candidates, candidates_ok ? "ok" : "FAIL", material, fixed,
          Stats::kKindNames[texset_kind], texset, repeat_ok ? "ok" : "FAIL",
          Stats::kKindNames[streams_kind], session_in_frame(streams_kind), cross_frame,
          ring_max / kMiB, ring_ok ? "ok" : "FAIL", session_violations, o8_ok ? "ok" : "FAIL",
          o8_ok ? "" : ", sticky", coverage_ok ? "ok" : "LOW: ", low,
          QuestLeanPercent(window.candidates, window.draws), window_in_frame(Stats::kMaterial),
          window_in_frame(Stats::kFixed), Stats::kKindNames[texset_kind],
          window_in_frame(texset_kind), double(window.lean_ring_max) / kMiB, window_violations,
          candidates_ok && repeat_ok && ring_ok && o8_ok && coverage_ok ? "GO" : "NO-GO"));
    }
  }
}

// ---------------------------------------------------------------------------
// Recorder (GtaRecorder, or the worker while the recorder is idle for a
// TextureLock flush: the two never record at the same time)
// ---------------------------------------------------------------------------

// Start of every RecordNativeFrame: flush the last frame's counts, latch.
void Gta4NativeGraphicsSystem::QuestLeanStatsLatchRecorder() {
  if (QuestLeanRecorderStats* stats = quest_lean_recorder_stats_.get()) {
    QuestLeanAdd(kQuestLeanRecFrames);
    QuestLeanAdd(kQuestLeanRecBinds, stats->binds);
    QuestLeanAdd(kQuestLeanRecKeyed, stats->keyed);
    QuestLeanAdd(kQuestLeanRecNonCandidateBinds, stats->non_candidates);
    QuestLeanAdd(kQuestLeanRecPipelineChecks, stats->pipeline.checks);
    QuestLeanAdd(kQuestLeanRecPipelineRepeats, stats->pipeline.repeats);
    QuestLeanAdd(kQuestLeanRecPipelineViolations, stats->pipeline.violations);
    QuestLeanAdd(kQuestLeanRecPipelineXfChecks, stats->pipeline_xf.checks);
    QuestLeanAdd(kQuestLeanRecPipelineXfRepeats, stats->pipeline_xf.repeats);
    QuestLeanAdd(kQuestLeanRecPipelineXfKeyIncomplete, stats->pipeline_xf_key_incomplete);
    QuestLeanAdd(kQuestLeanRecPipelineXfHostEpoch, stats->pipeline_xf_host_epoch);
    QuestLeanAdd(kQuestLeanRecViewChecks, stats->views.checks);
    QuestLeanAdd(kQuestLeanRecViewRepeats, stats->views.repeats);
    QuestLeanAdd(kQuestLeanRecViewViolations, stats->views.violations);
    QuestLeanAdd(kQuestLeanRecViewXfChecks, stats->views_xf.checks);
    QuestLeanAdd(kQuestLeanRecViewXfRepeats, stats->views_xf.repeats);
    QuestLeanAdd(kQuestLeanRecViewXfChanges, stats->views_xf.violations);
    // Key fix.
    QuestLeanAdd(kQuestLeanRecTargetChecks, stats->targets.checks);
    QuestLeanAdd(kQuestLeanRecTargetRepeats, stats->targets.repeats);
    QuestLeanAdd(kQuestLeanRecTargetViolations, stats->targets.violations);
    QuestLeanAdd(kQuestLeanRecTargetSetDiffs, stats->target_set_diffs);
    QuestLeanAdd(kQuestLeanRecTargetXfChecks, stats->targets_xf.checks);
    QuestLeanAdd(kQuestLeanRecTargetXfRepeats, stats->targets_xf.repeats);
    QuestLeanAdd(kQuestLeanRecTargetXfChanges, stats->targets_xf.violations);
    QuestLeanAdd(kQuestLeanRecTargetMemoServed, stats->target_memo_served);
    QuestLeanAdd(kQuestLeanRecTargetFull, stats->target_full);
    QuestLeanAdd(kQuestLeanRecTargetUnpaired, stats->target_unpaired);
    QuestLeanAdd(kQuestLeanRecViewStaticChecks, stats->views_static.checks);
    QuestLeanAdd(kQuestLeanRecViewStaticRepeats, stats->views_static.repeats);
    QuestLeanAdd(kQuestLeanRecViewStaticViolations, stats->views_static.violations);
    QuestLeanAdd(kQuestLeanRecViewStaticXfChecks, stats->views_static_xf.checks);
    QuestLeanAdd(kQuestLeanRecViewStaticXfRepeats, stats->views_static_xf.repeats);
    QuestLeanAdd(kQuestLeanRecViewStaticXfChanges, stats->views_static_xf.violations);
    QuestLeanAdd(kQuestLeanRecViewDynamicChecks, stats->views_dynamic.checks);
    QuestLeanAdd(kQuestLeanRecViewDynamicRepeats, stats->views_dynamic.repeats);
    QuestLeanAdd(kQuestLeanRecViewDynamicChanges, stats->views_dynamic.violations);
    QuestLeanAdd(kQuestLeanRecStagesStatic, stats->stages_static);
    QuestLeanAdd(kQuestLeanRecStagesDynamic, stats->stages_dynamic);
    QuestLeanAdd(kQuestLeanRecStagesReflectionOnly, stats->stages_reflection_only);
    QuestLeanAdd(kQuestLeanRecStagesSwapOnly, stats->stages_swap_only);
    QuestLeanAdd(kQuestLeanRecBindsDynamic, stats->binds_dynamic);
    stats->target_set_diffs = 0;
    stats->target_memo_served = stats->target_full = stats->target_unpaired = 0;
    stats->target_command = nullptr;
    stats->stages_static = stats->stages_dynamic = stats->stages_reflection_only =
        stats->stages_swap_only = stats->binds_dynamic = 0;
    stats->targets.ResetCounts();
    stats->targets_xf.ResetCounts();
    stats->views_static.ResetCounts();
    stats->views_static_xf.ResetCounts();
    stats->views_dynamic.ResetCounts();
    stats->binds = stats->keyed = stats->non_candidates = 0;
    stats->pipeline_xf_key_incomplete = stats->pipeline_xf_host_epoch = 0;
    stats->pipeline.ResetCounts();
    stats->pipeline_xf.ResetCounts();
    stats->views.ResetCounts();
    stats->views_xf.ResetCounts();
    ++stats->recorded_frame;
  }
  const uint32_t mode = REXCVAR_GET(gta4_quest_lean_stats);
  if (mode && !quest_lean_recorder_stats_) {
    quest_lean_recorder_stats_ = std::make_shared<QuestLeanRecorderStats>();
  } else if (!mode && quest_lean_recorder_stats_) {
    quest_lean_recorder_stats_.reset();
  }
  quest_lean_recorder_mode_ = mode;
  // LatchQuestT5Modes ran right before: this frame's gta4_quest_target_memo.
  g_quest_lean_target_memo_mode.store(quest_target_memo_mode_, std::memory_order_relaxed);
}

// RecordNativeFrame, right before a command's QuestResolveRenderingTarget: the
// surface epoch its targets resolve under (what a by-id target memo of P4e
// would have to key on beside the target id; T5 (c) keys the same way). Also
// notes the presenter (ResolveRenderingTarget reads its view and extent) and
// the T5 (c) memo state, so the bind can tell a memo-served target (keyed
// exactly like targets-rt, so never a test of it) from a full resolution.
void Gta4NativeGraphicsSystem::QuestLeanStatsOnRecorderTarget(const NativeCommand& command,
                                                              VkImageView presenter_view,
                                                              uint32_t presenter_width,
                                                              uint32_t presenter_height) {
  QuestLeanRecorderStats* stats = quest_lean_recorder_stats_.get();
  if (!stats) return;
  stats->target_command = &command;
  stats->target_surface_epoch = quest_surface_epoch_.load(std::memory_order_acquire);
  stats->target_presenter_view = NativeVulkanHandleIdentity(presenter_view);
  stats->target_presenter_extent = uint64_t(presenter_width) | uint64_t(presenter_height) << 32;
  stats->target_memo_hits_before = quest_t5_counts_[kQuestT5TargetHits];
  stats->target_memo_mode = quest_target_memo_mode_;
}

// BindCommonDrawState, after the bindings_prepared check: the VkPipeline and
// the realized bindings a keyed lean candidate records with.
void Gta4NativeGraphicsSystem::QuestLeanStatsOnRecorderBind(const NativeCommand& command,
                                                            VkPipeline pipeline,
                                                            const NativeRenderingTarget& target) {
  QuestLeanRecorderStats* stats = quest_lean_recorder_stats_.get();
  if (!stats) return;
  ++stats->binds;
  const QuestLeanStatsKeys& keys = command.quest_lean_keys;
  if (!keys.material) return;  // UP draws, unstamped draws, or diagnostic copies.
  if (!keys.candidate) {
    // Temporal / light-role / envelope draws: inputs the lean keys do not model.
    ++stats->non_candidates;
    return;
  }
  ++stats->keyed;

  // The draw arguments GetOrCreateDrawPipeline depends on: primitive and the
  // inputs of the effective restart (enable, restart index, index width).
  uint32_t primitive_type = 0;
  uint32_t restart = 0;
  uint32_t restart_index = 0;
  uint32_t index32 = 0;
  if (command.type == CommandType::kDrawIndexedPrimitive &&
      command.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
    DrawIndexedPrimitiveCommand draw;
    std::memcpy(&draw, command.bytes.data(), sizeof(draw));
    primitive_type = draw.primitive_type;
    restart = draw.primitive_restart_enabled;
    restart_index = draw.primitive_restart_index;
    index32 = command.index_buffer && (command.index_buffer->flags & kIndex32Flag) ? 1 : 0;
  } else if (command.type == CommandType::kDrawPrimitive &&
             command.bytes.size() >= sizeof(DrawPrimitiveCommand)) {
    DrawPrimitiveCommand draw;
    std::memcpy(&draw, command.bytes.data(), sizeof(draw));
    primitive_type = draw.primitive_type;
  }
  // The rendering context NativePipelineLookupContext is built from (the
  // lookup lifetime apart: it separates host_epoch events below).
  static_assert(kRenderTargetCount == 4);
  std::array<uint64_t, 18> context_words{};
  for (uint32_t index = 0; index < kRenderTargetCount; ++index)
    context_words[index] = uint64_t(target.color_formats[index]);
  context_words[4] = uint64_t(target.depth_format);
  context_words[5] = target.color_attachment_mask;
  context_words[6] = target.color_write_mask;
  context_words[7] = uint64_t(target.samples);
  context_words[8] = uint64_t(target.guest_samples);
  context_words[9] = uint64_t(target.width) | uint64_t(target.height) << 32;
  context_words[10] = uint64_t(target.depth_stencil_attachment_active) |
                      uint64_t(target.uses_presenter) << 1 |
                      uint64_t(target.temporal_shader) << 2;
  context_words[11] = NativeVulkanHandleIdentity(
      native_descriptor_backend_ == NativeDescriptorBackend::kCached && cached_pipeline_layout_
          ? cached_pipeline_layout_
          : pipeline_layout_);
  context_words[12] = uint64_t(native_descriptor_backend_);
  context_words[13] = uint64_t(shader_override_mode_);
  context_words[14] = uint64_t(modern_shader_frame_.settings().key());
  context_words[15] = uint64_t(modern_shader_frame_.settings().enabled);
  context_words[16] = uint64_t(REXCVAR_GET(gta4_native_early_fragment_tests) ? 1 : 0) |
                      uint64_t(REXCVAR_GET(gta4_native_colorless_fragment) ? 1 : 0) << 1 |
                      uint64_t(REXCVAR_GET(gta4_native_empty_fragment) ? 1 : 0) << 2;
  context_words[17] = uint64_t(index32) | uint64_t(restart_index) << 1;
  const std::array<uint64_t, 7> pipeline_key{
      keys.material, command.pipeline_memo_signature, keys.targets_full, primitive_type,
      restart,       uint64_t(command.type),
      QuestLeanHash(context_words.data(), sizeof(context_words))};
  const uint64_t pipeline_key_hash = QuestLeanHash(pipeline_key.data(), sizeof(pipeline_key));
  const uint64_t lifetime = native_pipeline_lookup_lifetime_.epoch();
  // A null pipeline (still compiling in the background) is not an answer.
  if (pipeline) {
    // Gating, in-frame: the same key in one recorded frame and one lookup
    // lifetime must name the same VkPipeline.
    QuestLeanCheckO8(stats->pipeline, "pipeline",
                     QuestLeanMix(QuestLeanMix(pipeline_key_hash, lifetime), stats->recorded_frame),
                     QuestLeanHandleBits(pipeline), keys.frame);
    // Informational, across frames: a change with the lifetime moved is a
    // host_epoch event, otherwise the key is incomplete (or a rebuild).
    uint64_t previous = 0;
    uint64_t previous_lifetime = lifetime;
    if (!stats->pipeline_xf.Check(pipeline_key_hash, QuestLeanHandleBits(pipeline), previous,
                                  lifetime, &previous_lifetime)) {
      if (previous_lifetime != lifetime) {
        ++stats->pipeline_xf_host_epoch;
      } else {
        ++stats->pipeline_xf_key_incomplete;
        if (stats->pipeline_xf.logged < 8) {
          ++stats->pipeline_xf.logged;
          QuestLeanLog(fmt::format(
              "pipeline-xf key-incomplete key={:016X} pipeline {:016X} -> {:016X} frame={}",
              pipeline_key_hash, previous, QuestLeanHandleBits(pipeline), keys.frame));
        }
      }
    }
  }

  // Key fix, targets-rt (gating, in-frame): the lean targets key (the 5
  // draw-time descriptors' words) with what else ResolveRenderingTarget reads
  // that is not behind quest_surface_epoch_ (attachment usage, the scene sample
  // override) and the surface epoch it resolved under -> the resolved target.
  // Views are left out (a resolve swap exchanges a surface's image, the full
  // path re-reads them). aux: the Set-time descriptors the recorder actually
  // resolves (a violation with those changed is counted "set-diff"). Only a
  // FULL resolution is checked: a T5 (c) memo hit in mode 2 returns what was
  // stored under the same descriptors / usage / override / presenter / surface
  // epoch, i.e. exactly this key, so it could never be a violation (counted
  // "memo-served"; go/no-go(handle) then calls targets-rt LOW). Mode 1
  // (compare) lets the full resolution decide, mode 0 has no memo.
  const bool target_noted = stats->target_command == &command;
  const bool memo_served = target_noted && stats->target_memo_mode == 2 &&
                           quest_t5_counts_[kQuestT5TargetHits] != stats->target_memo_hits_before;
  if (!target_noted) ++stats->target_unpaired;
  else if (memo_served) ++stats->target_memo_served;
  else ++stats->target_full;
  if (command.pipeline_state && target_noted && !memo_served) {
    const NativePipelineState& state = *command.pipeline_state;
    const NativeAttachmentUsage usage = GetRenderingTargetUsage(command);
    const std::array<uint64_t, 8> key_words{
        keys.targets_full,
        usage.color_attachment_mask,
        usage.color_write_mask,
        uint64_t(usage.depth_stencil_aspects),
        uint64_t(GetNativeSceneSampleOverride()),
        stats->target_presenter_view,
        stats->target_presenter_extent,
        stats->target_surface_epoch};
    const uint64_t target_key = QuestLeanHash(key_words.data(), sizeof(key_words));
    // Every field but the views (a resolve swap exchanges a surface's image;
    // the full path re-reads them), written out field by field (no padding).
    std::array<uint64_t, 23> out{};
    for (uint32_t index = 0; index < kRenderTargetCount; ++index) {
      out[index] = QuestLeanHandleBits(target.color_surfaces[index]);
      out[kRenderTargetCount + index] = uint64_t(target.color_formats[index]);
    }
    out[8] = QuestLeanHandleBits(target.depth_surface);
    out[9] = uint64_t(target.depth_format);
    out[10] = uint64_t(target.samples) | uint64_t(target.guest_samples) << 32;
    out[11] = uint64_t(target.width) | uint64_t(target.height) << 32;
    out[12] = uint64_t(target.logical_width) | uint64_t(target.logical_height) << 32;
    out[13] = target.color_attachment_mask;
    out[14] = target.color_write_mask;
    out[15] = uint64_t(target.depth_stencil_attachment_active) |
              uint64_t(target.uses_presenter) << 1 | uint64_t(target.is_reflection) << 2 |
              uint64_t(target.temporal_shader) << 3 | uint64_t(target.temporal_motion) << 4 |
              uint64_t(target.temporal_reactive) << 5 | uint64_t(target.temporal_jitter) << 6;
    const NativeReflectionTarget& reflection = target.reflection;
    out[16] = uint64_t(reflection.family) | uint64_t(reflection.role) << 8;
    out[17] = uint64_t(reflection.wrapper) | uint64_t(reflection.surface) << 32;
    out[18] = reflection.texture;
    out[19] = uint64_t(reflection.logical_width) | uint64_t(reflection.logical_height) << 32;
    out[20] = uint64_t(reflection.physical_width) | uint64_t(reflection.physical_height) << 32;
    out[21] = reflection.sample_count_override;
    out[22] = 0x54415247u;  // layout version
    const uint64_t target_out = QuestLeanHash(out.data(), sizeof(out));
    std::array<SurfaceDescriptor, kRenderTargetCount + 1> set_time{};
    for (uint32_t index = 0; index < kRenderTargetCount; ++index)
      set_time[index] = state.render_targets[index];
    set_time[kRenderTargetCount] = state.depth_stencil;
    const uint64_t set_hash = QuestLeanHash(set_time.data(), sizeof(set_time));
    uint64_t previous = 0;
    uint64_t previous_set = set_hash;
    if (!stats->targets.Check(QuestLeanMix(target_key, stats->recorded_frame), target_out,
                              previous, set_hash, &previous_set)) {
      const bool set_diff = previous_set != set_hash;
      stats->target_set_diffs += set_diff;
      if (stats->targets.logged < 8) {
        ++stats->targets.logged;
        QuestLeanLog(fmt::format(
            "O8 violation table=targets-rt key={:016X} output {:016X} -> {:016X} set-diff={} "
            "surface-epoch={} frame={}",
            target_key, previous, target_out, set_diff, stats->target_surface_epoch, keys.frame));
      }
    }
    stats->targets_xf.Check(target_key, target_out, previous);
  }

  if (!command.used_texture_mask) return;
  // P4a-0: the CANONICAL binding of each stage (QuestLeanCanonicalStageBinding: in
  // the paged descriptor mode the page slot's lifetime + views and its VkSampler),
  // not quest_sampled_views + page-local sampler indices: a paged reuse hit noted
  // null views, and the indices are page/frame-slot local, so both made 'views-s' /
  // 'views-s-xf' violations of an unchanged binding.
  const auto binding_words = [&](uint32_t stage) {
    const auto [image, sampler] = QuestLeanCanonicalStageBinding(command, stage);
    return std::pair<uint64_t, uint64_t>{
        image, QuestLeanMix((uint64_t(stage) << 40) |
                                (uint64_t(uint8_t(command.binding_realization[stage])) << 32),
                            sampler)};
  };
  std::array<uint64_t, 2 * kTextureStageCount> words;
  size_t count = 0;
  for (uint32_t mask = command.used_texture_mask; mask; mask &= mask - 1) {
    const uint32_t stage = uint32_t(std::countr_zero(mask));
    if (stage >= command.quest_sampled_views.size()) break;
    const auto [image_word, binding_word] = binding_words(stage);
    words[count++] = image_word;
    words[count++] = binding_word;
  }
  const uint64_t views = QuestLeanHash(words.data(), count * sizeof(uint64_t));
  // In-frame: same texture set by generations, same recorded frame, same
  // resolve interval (PlanResolveSwap may swap images at resolves).
  QuestLeanCheckO8(stats->views, "views",
                   QuestLeanMix(QuestLeanMix(keys.texset_gen, stats->recorded_frame),
                                keys.resolve_interval),
                   views, keys.frame);
  // Across frames, static texture sets only (gating: P4a's sticky slots): the
  // key also carries each used stage image's descriptor lifetime, so an
  // eviction / re-creation changes the key instead of counting a violation.
  // (native_texture_images_ is the recorder's, as in the realized-binding
  // diagnostics.)
  if (!keys.dynamic_textures) {
    uint64_t lifetimes = 0;
    for (uint32_t mask = command.used_texture_mask; mask; mask &= mask - 1) {
      const uint32_t stage = uint32_t(std::countr_zero(mask));
      if (stage >= command.textures.size()) break;
      const NativeTextureResource* texture = command.textures[stage].get();
      uint64_t stage_lifetime = 0;
      if (texture) {
        const auto image = native_texture_images_.find(texture->generation);
        stage_lifetime = image != native_texture_images_.end() && image->second
                             ? image->second->descriptor_lifetime
                             : ~uint64_t(0);
      }
      lifetimes = QuestLeanMix(lifetimes, (uint64_t(stage) << 58) ^ stage_lifetime);
    }
    QuestLeanCheckO8(stats->views_xf, "views-xf", QuestLeanMix(keys.texset_gen, lifetimes), views,
                     keys.frame);
  }

  // Key fix: the same per STAGE class. Dynamic stages (GPU-produced images,
  // packed aliases, reflection images, the recorded frame's resolve-swap
  // participants) rotate images within and across frames; the gating checks
  // cover static stages only, keyed by their (stage, handle, 24-byte fetch,
  // generation) set: in-frame per resolve interval ('views-s') and across
  // frames with each image's descriptor lifetime ('views-s-xf').
  struct StageKey {
    uint32_t stage, handle;
    std::array<uint32_t, 6> fetch;
    uint64_t generation, packed_generation;
  };
  static_assert(sizeof(StageKey) == 48);
  std::array<StageKey, kTextureStageCount> static_keys, dynamic_keys;
  std::array<uint64_t, 2 * kTextureStageCount> static_words, dynamic_words;
  size_t static_count = 0, dynamic_count = 0;
  uint64_t static_lifetimes = 0;
  const auto swaps_this_frame = [this](const NativeTextureImage* image) {
    if (prepared_texture_views_.contains(image)) return true;
    for (const PlannedResolveSwap& planned : planned_resolve_swaps_)
      if (planned.texture == image) return true;
    return false;
  };
  for (uint32_t mask = command.used_texture_mask; mask; mask &= mask - 1) {
    const uint32_t stage = uint32_t(std::countr_zero(mask));
    if (stage >= command.quest_sampled_views.size() || stage >= command.textures.size()) break;
    const NativeTextureResource* texture = command.textures[stage].get();
    const NativeTextureImage* image = nullptr;
    if (texture) {
      const auto found = native_texture_images_.find(texture->generation);
      if (found != native_texture_images_.end()) image = found->second.get();
    }
    bool dynamic = QuestLeanTextureIsDynamic(texture);
    if (!dynamic && image) {
      if (image->is_reflection) {
        dynamic = true;
        ++stats->stages_reflection_only;
      } else if (swaps_this_frame(image)) {
        dynamic = true;
        ++stats->stages_swap_only;
      }
    }
    const xenos::xe_gpu_texture_fetch_t& fetch = command.texture_fetches[stage];
    const StageKey stage_key{
        stage,
        texture ? texture->handle
                : (command.pipeline_state ? command.pipeline_state->textures[stage] : 0u),
        {fetch.dword_0, fetch.dword_1, fetch.dword_2, fetch.dword_3, fetch.dword_4, fetch.dword_5},
        texture ? texture->generation : 0,
        texture && texture->packed_depth_source ? texture->packed_depth_source->generation : 0};
    const auto [view, binding] = binding_words(stage);  // P4a-0: canonical
    if (dynamic) {
      dynamic_keys[dynamic_count] = stage_key;
      dynamic_words[2 * dynamic_count] = view;
      dynamic_words[2 * dynamic_count + 1] = binding;
      ++dynamic_count;
    } else {
      static_keys[static_count] = stage_key;
      static_words[2 * static_count] = view;
      static_words[2 * static_count + 1] = binding;
      ++static_count;
      static_lifetimes = QuestLeanMix(
          static_lifetimes,
          (uint64_t(stage) << 58) ^
              (image ? image->descriptor_lifetime : texture ? ~uint64_t(0) : uint64_t(0)));
    }
  }
  stats->stages_static += static_count;
  stats->stages_dynamic += dynamic_count;
  stats->binds_dynamic += dynamic_count != 0;
  if (static_count) {
    const uint64_t static_key = QuestLeanHash(static_keys.data(), static_count * sizeof(StageKey));
    const uint64_t static_views =
        QuestLeanHash(static_words.data(), 2 * static_count * sizeof(uint64_t));
    QuestLeanCheckO8(stats->views_static, "views-s",
                     QuestLeanMix(QuestLeanMix(static_key, stats->recorded_frame),
                                  keys.resolve_interval),
                     static_views, keys.frame);
    QuestLeanCheckO8(stats->views_static_xf, "views-s-xf",
                     QuestLeanMix(static_key, static_lifetimes), static_views, keys.frame);
  }
  if (dynamic_count) {
    // Informational: how often a dynamic stage set rotates its images within
    // one resolve interval (never a violation).
    uint64_t previous = 0;
    stats->views_dynamic.Check(
        QuestLeanMix(QuestLeanMix(QuestLeanHash(dynamic_keys.data(),
                                                dynamic_count * sizeof(StageKey)),
                                  stats->recorded_frame),
                     keys.resolve_interval),
        QuestLeanHash(dynamic_words.data(), 2 * dynamic_count * sizeof(uint64_t)), previous);
  }
}
