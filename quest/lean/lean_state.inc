// gta4_quest_lean_state. Included by graphics_system.cpp inside namespace
// rex::graphics::gta4_native, after lean_stats.inc (member definitions of
// Gta4NativeGraphicsSystem). What the hooks note lives in rexruntime
// (quest/lean/lean_state_shared.h/.cpp): the hooks (libmain) and this plugin
// both link it.
//
// Today every Set* hook (SetShader PS/VS, SetVertexDeclaration x2, SetTexture,
// SetDepthStencil, SetRenderTarget, SetVertexStream, SetIndexBuffer) submits its
// command: command_capture_mutex_ + CoalesceStateCommand (~8.5k per frame), and
// SetVertexDeclaration also queues a full ~3 KB RegisterVertexDeclaration
// command. The worker applies the bytes to pipeline_state_.
//
// Mode 2: the hooks keep every guest side effect but only NOTE the command
// they built (a host copy per state slot, no lock). Before every queued
// command the producer runs QuestLeanStateSync: the ~52 slots noted since the
// last sync (PS, VS, Decl, 26 textures, 17 streams, IB, RT0-3, DS) are compared
// with what the worker last got (QuestLeanStateProducer::last) and the
// differing ones are fed, in that fixed order, through the unchanged
// CoalesceStateCommand (validation, producer effects: producer_device_shader_
// states_, vector-font registration, PrefetchBufferCapture - now right before
// the draw). The worker applies them with the unchanged ApplyStateCommandBytes.
// Equal slots are skipped. For textures, streams, IB and RT/DS that is what
// ApplyStateCommandBytes does with an equal Set anyway. A shader re-resolves
// on every Set: the slot is forced when a RegisterShader / ReleaseResource of
// its handle may change the resolution. SetVertexDeclaration always re-resolves
// and bumps pipeline_state_.version, and the old path registers a NEW
// declaration object (new generation) before every Set; mode 2 interns the
// content per handle in the hook and only new content travels (a
// RegisterVertexDeclaration entry ahead of the Set* bytes in pending_state, the
// Set forced), so the declaration objects' generation and pipeline_state_.
// version differ from the old path BY DESIGN (fewer re-resolutions, more
// snapshot reuse). Later oracles (O1/O5) must key declarations on content_hash,
// never on generation or version.
//
// "From the register file": the slots are the host copies of exactly what the
// Set* hooks would have submitted, not re-reads of the guest device. Reading
// the guest slots instead would differ from the Set* stream where the old
// path's worker state does not follow the guest file: cached-list replays
// submit captured Set* commands straight to the renderer (the guest slots keep
// the live bindings; ScopedReplayDrawState only swaps fetch/constants/fixed
// state), the two declaration setters write different guest slots (last call
// wins on the worker), and the stream offset, full stride, RT/DS descriptors
// captured at Set time, DS trace wrapper/caller and the vector-font id exist
// only in the commands.
//
// Commands that still reach SubmitTitleCommand as Set* ("pass-through": cached-
// list replays, the vector-font SetTexture exception, hooks while a cached list
// is being built) first flush the noted slots (so the order against the hooks'
// Sets is kept) and then become the slot's last value. A pass-through
// RegisterShader / ReleaseResource / RegisterVertexDeclaration forces the next
// note of a slot that holds that handle to be emitted even when equal (the old
// path's redundant Set* re-resolves it). DeviceCreated / DeviceDestroyed and
// every mode change forget "last" (unknown slots are always emitted when noted;
// a slot never noted since keeps the worker's value, which is exactly the old
// path's), which is the synthetic full resync.
//
// Threads: the noted slots belong to one thread, the "owner" (lean_state_
// shared.h). A command only the device-holding thread issues (Set* pass-through,
// draws, clear, resolve, depth handoff, Present, SetRenderState, device
// created/destroyed: QuestLeanIsDeviceCommand) takes the ownership over and
// syncs first, whatever thread it comes from: GTA IV presents from two threads
// around loading screens and the guest serializes the device between them, so
// "main thread sets RT/DS, the loading thread draws" reaches the worker in the
// old order. A hook of the old owner takes the ownership back at its next note
// (it waits for an access in flight). The other commands (unlock, release,
// TextureLock, registrations, queries, reflection targets, environmental /
// temporal data) may come from streaming threads that do not hold the device;
// they neither read the worker's Set* state nor sync (counted "foreign"; a
// foreign RegisterShader / ReleaseResource / RegisterVertexDeclaration may then
// reach the worker before the owner's unsynced Sets: "foreign-ordering").
//
// Mode 1 (oracle O2): the hooks note AND submit (the old path decides). The
// sync runs the very same code into a shadow byte stream instead
// (quest_lean_state_shadow on the command, CoalesceStateCommand included,
// pass-through Set* and registrations appended in order, the hooks' new
// declaration registrations too); the worker applies it to a shadow
// NativePipelineState with a shadow declaration table (same
// ApplyPendingStateCommands, both swapped in) and compares field by field with
// pipeline_state_ on EVERY queued command: strictly on the owner's and the
// taken-over ones (resolves and depth handoffs included: they take RT/DS from
// pipeline_state_), informationally on foreign ones (they did not sync; their
// mismatches are expected and harmless). The hook's own submissions are
// recognized by address (quest_lean::StateTakeNoted) and are not pass-through.
// Both modes also check every emitted SetVertexDeclaration whose handle the
// hooks interned: the producer carries the interned content's hash, the worker
// compares it with the content_hash it resolved (the intern table's hits are
// what mode 2 relies on).
//
// The mode is latched at a captured Present (the producer's logic and the
// hooks' mode together; the Present takes the ownership over, so the
// transition happens right there, after a last mode-2 sync). Forced to 0 while
// trace categories are on, a fire/TV/phone/gpu-pass envelope was submitted
// during the frame, the hooks are armed for traces / phase statistics /
// gpu-pass (quest_lean::StateShared::hook_armed: the hooks force themselves to
// 0 then) or gta4_native_coalesce_state_commands is off (mode 2 always
// coalesces the emitted slots).
//
// Logcat GTA4Lean "lean-state:" every ~5 s while the cvar is non-zero (worker
// Present), also while it is forced to 0 (forced0[...] says why). The O2 line
// ends in ok / FAIL / VACUOUS (nothing compared, nothing noted, or the Set*
// that reached the renderer without a note - other than replays, the font
// exception and cached-list builds - exceed 1% of the notes).

REXCVAR_DEFINE_UINT32(gta4_quest_lean_state, 0, "GTA IV/Graphics/Native Renderer",
                      "P1 Set* state without per-Set submission: 0 old path; 1 hooks still "
                      "submit and the producer also synthesizes the state for a shadow pipeline "
                      "state the worker compares on every queued command (oracle O2, logcat "
                      "GTA4Lean every ~5 s); 2 the Set* hooks only note the state and the "
                      "producer emits the changed slots before every queued command. Latched at "
                      "Present; forced 0 while trace categories, envelopes, the hooks' trace / "
                      "phase-stats / gpu-pass arming are active or state coalescing is off")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// The slots, their validation and the hooks' noted state: quest_lean
// (lean_state_shared.h). Owner-thread data is touched here only inside an
// owner access (the calling thread is the owner; a new owner waits for it).
using QuestLeanStateSlots = quest_lean::StateSlots;

class QuestLeanOwnerAccess {
 public:
  enum Kind : uint8_t {
    kIfOwner,            // held only when the calling thread is the owner
    kIfOwnerOrUnowned,   // ... or nobody noted anything yet
    kTakeOver,           // always held: the calling thread becomes the owner
  };
  explicit QuestLeanOwnerAccess(Kind kind) {
    if (kind == kTakeOver) {
      took_over_ = quest_lean::StateTakeOwnerAccess();
      held_ = true;
    } else {
      held_ = quest_lean::StateBeginOwnerAccess(kind == kIfOwnerOrUnowned);
    }
  }
  ~QuestLeanOwnerAccess() {
    if (held_) quest_lean::StateEndOwnerAccess();
  }
  QuestLeanOwnerAccess(const QuestLeanOwnerAccess&) = delete;
  QuestLeanOwnerAccess& operator=(const QuestLeanOwnerAccess&) = delete;
  bool held() const { return held_; }
  bool took_over() const { return took_over_; }

 private:
  bool held_ = false;
  bool took_over_ = false;
};

// Commands only the thread holding the guest device issues (besides the Set*
// pass-through): they take the noted state over and sync. The worker reads
// pipeline_state_ for draws, clears, resolves and depth handoffs; Present,
// SetRenderState and device created/destroyed keep the old order against the
// Set* around them.
bool QuestLeanIsDeviceCommand(CommandType type) {
  switch (type) {
    case CommandType::kDeviceCreated:
    case CommandType::kDeviceDestroyed:
    case CommandType::kSetRenderState:
    case CommandType::kDrawPrimitive:
    case CommandType::kDrawPrimitiveUp:
    case CommandType::kDrawIndexedPrimitive:
    case CommandType::kResolve:
    case CommandType::kClear:
    case CommandType::kPresent:
    case CommandType::kDepthSurfaceHandoff:
      return true;
    default:
      return quest_lean::IsSetType(type);
  }
}

// Worker report: 0 off, 1 on, 2 one final report then off (producer stores 1
// and 2, the worker 2 -> 0 by compare-exchange).
std::atomic<uint32_t> g_quest_lean_state_report{0};
// The producer's mode (quest_lean_state_mode_), the cvar and the forced-0
// reasons (QuestLeanStateForced bits) at the last latch, for the report.
std::atomic<uint32_t> g_quest_lean_state_mode{0};
std::atomic<uint32_t> g_quest_lean_state_requested{0};
std::atomic<uint32_t> g_quest_lean_state_forced{0};

enum QuestLeanStateForced : uint32_t {
  kQuestLeanForcedDiagnostics = 1,  // trace categories
  kQuestLeanForcedEnvelopes = 2,    // a fire/TV/phone/gpu-pass envelope this frame
  kQuestLeanForcedHooks = 4,        // the hooks are armed (traces, phase stats, gpu-pass)
  kQuestLeanForcedConfig = 8,       // gta4_native_coalesce_state_commands off
};

// ---------------------------------------------------------------------------
// Counters (GTA4Lean "lean-state:")
// ---------------------------------------------------------------------------

// O2 command classes (strict compares).
enum QuestLeanO2Class : uint32_t {
  kQuestLeanO2Draw,
  kQuestLeanO2Clear,
  kQuestLeanO2Resolve,
  kQuestLeanO2Handoff,
  kQuestLeanO2Present,
  kQuestLeanO2Other,
  kQuestLeanO2ClassCount,
};
constexpr std::array<const char*, kQuestLeanO2ClassCount> kQuestLeanO2ClassNames{
    "draws", "clears", "resolves", "handoffs", "presents", "other"};

enum QuestLeanStateCount : size_t {
  // Producer (flushed at each captured Present).
  kQuestLeanStateFrames,
  kQuestLeanStateCommands,         // queued commands while on
  kQuestLeanStateForeignCommands,  // ... non-device ones from a thread other than the owner (no sync)
  kQuestLeanStateForeignOrdering,  // ... of which RegisterShader / Release / RegisterVertexDeclaration
  kQuestLeanStateTakeovers,        // device commands that took the ownership from another thread
  kQuestLeanStateSyncs,
  kQuestLeanStateDirtySlots,  // noted slots examined by syncs
  kQuestLeanStateEmitted,     // ... emitted (differing, unknown or forced)
  kQuestLeanStateEmittedBytes,
  kQuestLeanStateEqualSkips,  // ... equal to what the worker last got
  kQuestLeanStateForcedEmits,
  kQuestLeanStateRejected,  // emitted slots CoalesceStateCommand refused (must stay 0)
  kQuestLeanStatePassthrough,  // Set* that still reached the renderer (not the hook's own)
  kQuestLeanStateHookSubmits,  // mode 1: the hooks' own Set* / registration submissions
  kQuestLeanStateRegistrations,  // interned registrations emitted (mode 1: into the shadow)
  kQuestLeanStateForces,         // slots forced by a pass-through registration / release
  kQuestLeanStateResets,         // device created/destroyed
  kQuestLeanStateTransitions,
  kQuestLeanStateTransitionDirty,  // noted slots left at a transition (mode 2: synced, else dropped)
  kQuestLeanStateDeclarationChecksArmed,  // emitted SetVertexDeclaration with an interned content
  kQuestLeanStateForcedDiagnostics,  // frames forced to 0: trace categories
  kQuestLeanStateForcedEnvelopes,    // frames forced to 0: envelopes
  kQuestLeanStateForcedHooks,        // frames forced to 0: hooks armed
  kQuestLeanStateForcedConfig,       // frames forced to 0: coalescing off
  // Hooks (deltas of quest_lean::StateShared, taken at each captured Present).
  kQuestLeanStateHookNotes,
  kQuestLeanStateDeclarationHits,
  kQuestLeanStateDeclarationNew,
  kQuestLeanStateDeclarationInvalid,
  kQuestLeanStateHookCountsFirst,  // quest_lean::HookCount
  kQuestLeanStateOwnerChanges = kQuestLeanStateHookCountsFirst + quest_lean::kHookCountCount,
  kQuestLeanStateNoteRaces,
  // Worker (mode 1 oracle O2; declaration check in modes 1 and 2).
  kQuestLeanStateO2Inits,    // shadow state reset to the real one (mode/device epoch)
  kQuestLeanStateO2Skipped,  // mode-1 commands not compared (a hook's own Set* queued alone)
  kQuestLeanStateO2ComparedFirst,
  kQuestLeanStateO2MismatchedFirst = kQuestLeanStateO2ComparedFirst + kQuestLeanO2ClassCount,
  kQuestLeanStateO2ForeignCompared = kQuestLeanStateO2MismatchedFirst + kQuestLeanO2ClassCount,
  kQuestLeanStateO2ForeignMismatched,  // informational (no sync before them)
  kQuestLeanStateDeclarationChecks,
  kQuestLeanStateDeclarationCheckMismatches,  // must stay 0
  kQuestLeanStateDeclarationCheckSkipped,     // the handle changed again before the command
  kQuestLeanStateO2FieldFirst,
  kQuestLeanStateCountCount = kQuestLeanStateO2FieldFirst + 12,
};
std::array<std::atomic<uint64_t>, kQuestLeanStateCountCount> g_quest_lean_state_counts{};

// O2 fields (bit index = counter kQuestLeanStateO2FieldFirst + index).
enum QuestLeanStateField : uint32_t {
  kQuestLeanFieldPixelShader,
  kQuestLeanFieldVertexShader,
  kQuestLeanFieldPixelShaderResource,
  kQuestLeanFieldVertexShaderResource,
  kQuestLeanFieldDeclaration,
  kQuestLeanFieldDeclarationContent,
  kQuestLeanFieldTextures,
  kQuestLeanFieldRenderTargets,
  kQuestLeanFieldDepthStencil,
  kQuestLeanFieldDepthStencilTrace,
  kQuestLeanFieldStreams,
  kQuestLeanFieldIndexBuffer,
  kQuestLeanFieldCount,
};
static_assert(size_t(kQuestLeanStateO2FieldFirst) + size_t(kQuestLeanFieldCount) ==
              size_t(kQuestLeanStateCountCount));
constexpr std::array<const char*, kQuestLeanFieldCount> kQuestLeanFieldNames{
    "ps", "vs", "ps-res", "vs-res", "decl", "decl-content",
    "tex", "rt", "ds", "ds-trace", "stream", "ib"};

void QuestLeanStateAdd(QuestLeanStateCount count, uint64_t value = 1) {
  if (value) g_quest_lean_state_counts[count].fetch_add(value, std::memory_order_relaxed);
}

constexpr uint8_t kQuestLeanStateFlagMode1 = 1;           // carries the shadow stream and its epoch
constexpr uint8_t kQuestLeanStateFlagCompare = 2;         // O2 strict (synced: owner / taken over)
constexpr uint8_t kQuestLeanStateFlagCompareForeign = 4;  // O2 informational (foreign, no sync)
constexpr uint8_t kQuestLeanStateFlagDeclarationCheck = 8;  // quest_lean_state_declaration_*

// ---------------------------------------------------------------------------
// Producer (command_capture_mutex_)
// ---------------------------------------------------------------------------

struct Gta4NativeGraphicsSystem::QuestLeanStateProducer {
  // What the worker (mode 2) / the shadow state (mode 1) last got per slot,
  // valid for the bits of last_known.
  QuestLeanStateSlots last{};
  uint64_t last_known = 0;
  uint64_t last_force = 0;  // emit at the next note even when equal
  uint32_t epoch = 1;       // bumped on every reset (mode 1: worker re-copies the state)
  uint32_t cmd_epoch = 0;   // epoch of the command being captured
  std::vector<uint8_t> shadow_pending;  // mode 1: shadow stream since the last queued command
  // The last SetVertexDeclaration a sync emitted for an interned handle, not
  // yet attached to a queued command: what the worker must resolve.
  bool declaration_check = false;
  uint32_t declaration_check_handle = 0;
  uint64_t declaration_check_hash = 0;
  std::array<uint64_t, kQuestLeanStateHookNotes> counts{};  // producer counters, flushed per frame
  // The hooks' cumulative counters at the last flush.
  std::array<uint64_t, kQuestLeanStateNoteRaces + 1 - kQuestLeanStateHookNotes> hook_seen{};
};

// Emits the slots noted since the last sync (owner access held), registrations
// first, through CoalesceStateCommand. Mode 2: into producer_pending_state_.
// Mode 1: the same code into the shadow stream (producer_pending_state_ swapped
// with it; CoalesceStateCommand's producer effects are idempotent then: the
// hooks' own submissions already applied the same last values).
void Gta4NativeGraphicsSystem::QuestLeanStateSync() {
  QuestLeanStateProducer& producer = *quest_lean_state_producer_;
  quest_lean::StateShared& hook = quest_lean::State();
  ++producer.counts[kQuestLeanStateSyncs];
  const bool live = quest_lean_state_mode_ == 2;
  if (!live) {
    std::swap(producer_pending_state_, producer.shadow_pending);
    g_t4_pend_shadow = true;  // pend_regrow does not count the shadow stream
  }
  // gta4_quest_lean: mode 1 builds the shadow stream only (the hooks' own Set*
  // already reached the lean mirror through CoalesceStateCommand): its
  // CoalesceStateCommand calls are not forwarded.
  const bool lean_view_suspended = quest_lean_view_suspended_;
  quest_lean_view_suspended_ = lean_view_suspended || !live;
  if (!hook.registrations.empty()) [[unlikely]] {
    // Ahead of the slots: a SetVertexDeclaration below resolves against them.
    // ApplyPendingStateCommands registers them (they replace the queued
    // RegisterVertexDeclaration commands of the old path).
    for (const RegisterVertexDeclarationCommand& declaration : hook.registrations) {
      T4AppendPending(producer_pending_state_, reinterpret_cast<const uint8_t*>(&declaration),
                  sizeof(declaration));
      // The worker registers it ahead of the slots below.
      if (live && quest_lean_producer_) [[unlikely]] QuestLeanViewRegisterDeclaration(declaration);
    }
    producer.counts[kQuestLeanStateRegistrations] += hook.registrations.size();
    hook.registrations.clear();
  }
  const uint64_t dirty = hook.dirty;
  if (dirty) {
    const uint64_t force = hook.force | (producer.last_force & dirty);
    hook.dirty = 0;
    hook.force = 0;
    producer.counts[kQuestLeanStateDirtySlots] += uint64_t(std::popcount(dirty));
    for (uint64_t bits = dirty; bits; bits &= bits - 1) {
      const uint32_t slot = uint32_t(std::countr_zero(bits));
      const uint64_t bit = uint64_t{1} << slot;
      const auto [noted, size] = quest_lean::SlotBytes(hook.slots, slot);
      uint8_t* last = quest_lean::SlotBytes(producer.last, slot).first;
      const bool forced = (force & bit) != 0;
      if ((producer.last_known & bit) && !forced && std::memcmp(noted, last, size) == 0) {
        ++producer.counts[kQuestLeanStateEqualSkips];
        continue;
      }
      std::memcpy(last, noted, size);
      producer.last_known |= bit;
      producer.last_force &= ~bit;
      if (!CoalesceStateCommand(noted, size)) {
        ++producer.counts[kQuestLeanStateRejected];
      } else if (slot == quest_lean::kSlotDeclaration) {
        // The content the hooks interned for this handle (their hit decisions
        // are what the worker's table must agree with).
        SetVertexDeclarationCommand set;
        std::memcpy(&set, noted, sizeof(set));
        producer.declaration_check = false;
        const auto found = hook.declarations.find(set.declaration);
        if (found != hook.declarations.end() &&
            hook.declarations_epoch ==
                hook.declarations_epoch_global.load(std::memory_order_acquire)) {
          const quest_lean::DeclarationContent& content = found->second;
          producer.declaration_check = true;
          producer.declaration_check_handle = set.declaration;
          producer.declaration_check_hash = XXH3_64bits_withSeed(
              content.elements.data(), content.elements.size() * sizeof(VertexElement),
              content.maximum_stream);
          ++producer.counts[kQuestLeanStateDeclarationChecksArmed];
        }
      }
      ++producer.counts[kQuestLeanStateEmitted];
      producer.counts[kQuestLeanStateEmittedBytes] += size;
      if (forced) ++producer.counts[kQuestLeanStateForcedEmits];
    }
  }
  quest_lean_view_suspended_ = lean_view_suspended;
  if (!live) {
    std::swap(producer_pending_state_, producer.shadow_pending);
    g_t4_pend_shadow = false;
  }
}

// At a captured Present, with the owner access taken over (a Present comes
// from the device-holding thread; its own sync already ran while on).
void Gta4NativeGraphicsSystem::QuestLeanStateTransition(uint32_t mode) {
  QuestLeanStateProducer& producer = *quest_lean_state_producer_;
  quest_lean::StateShared& hook = quest_lean::State();
  const uint32_t previous = quest_lean_state_mode_;
  if (hook.dirty || !hook.registrations.empty()) [[unlikely]] {
    // Noted after this Present's sync (nothing, under the guest's device
    // serialization). Mode 2 must not drop it: emitted ahead of the next
    // command; mode 1's shadow is restarted anyway.
    QuestLeanStateAdd(kQuestLeanStateTransitionDirty,
                      uint64_t(std::popcount(hook.dirty)) + hook.registrations.size());
    if (previous == 2) QuestLeanStateSync();
  }
  hook.dirty = 0;
  hook.force = 0;
  hook.registrations.clear();
  producer.last_known = 0;
  producer.last_force = 0;
  producer.declaration_check = false;
  ++producer.epoch;
  if (mode != 1) producer.shadow_pending.clear();
  hook.declarations_epoch_global.fetch_add(1, std::memory_order_acq_rel);
  quest_lean_state_cmd_flags_ = 0;
  quest_lean_state_mode_ = mode;
  g_quest_lean_state_mode.store(mode, std::memory_order_relaxed);
  hook.hook_mode.store(mode, std::memory_order_relaxed);
  QuestLeanStateAdd(kQuestLeanStateTransitions);
  QuestLeanLog(fmt::format("lean-state: mode {} -> {}", previous, mode));
}

// Before CoalesceStateCommand / ValidateAndCopyCommand of every title command
// while quest_lean_state_mode_ != 0 (SubmitTitleCommand and the TextureLock of
// ExecuteTitleCommand). Sets quest_lean_state_cmd_flags_ for
// QuestLeanStateAttach.
void Gta4NativeGraphicsSystem::QuestLeanStateOnSubmit(const void* command, size_t size) {
  QuestLeanStateProducer& producer = *quest_lean_state_producer_;
  const void* noted = quest_lean::StateTakeNoted();
  quest_lean_state_cmd_flags_ = 0;
  if (!command || size < sizeof(CommandHeader)) return;
  CommandHeader header;
  std::memcpy(&header, command, sizeof(header));
  const uint32_t mode = quest_lean_state_mode_;
  const bool set = quest_lean::IsSetType(header.type);
  // Device commands take the noted state over (the guest serializes the
  // device); the rest syncs only on the owner thread.
  const QuestLeanOwnerAccess access(QuestLeanIsDeviceCommand(header.type)
                                        ? QuestLeanOwnerAccess::kTakeOver
                                        : QuestLeanOwnerAccess::kIfOwner);
  const bool owner = access.held();
  if (access.took_over()) ++producer.counts[kQuestLeanStateTakeovers];
  producer.cmd_epoch = producer.epoch;
  uint8_t flags = mode == 1 ? kQuestLeanStateFlagMode1 : 0;
  const auto finish = [&] {
    if (producer.declaration_check) flags |= kQuestLeanStateFlagDeclarationCheck;
    quest_lean_state_cmd_flags_ = flags;
  };

  if (set) {
    const int slot = quest_lean::SlotOf(command, size);
    if (slot < 0) return;  // The old path rejects it too.
    if (mode == 1 && command == noted) {
      // The hook's own (carried: a Set* queued alone is applied in the
      // worker's switch after the intake, so it is not compared).
      ++producer.counts[kQuestLeanStateHookSubmits];
      finish();
      return;
    }
    // Pass-through: after everything the hooks noted before it.
    QuestLeanStateSync();
    const uint64_t bit = uint64_t{1} << slot;
    const auto [last, slot_size] = quest_lean::SlotBytes(producer.last, uint32_t(slot));
    std::memcpy(last, command, slot_size);
    producer.last_known |= bit;
    producer.last_force &= ~bit;
    if (slot == int(quest_lean::kSlotDeclaration)) producer.declaration_check = false;
    if (mode == 1) AppendBytes(producer.shadow_pending, static_cast<const uint8_t*>(command), size);
    ++producer.counts[kQuestLeanStatePassthrough];
    finish();
    return;
  }

  // A queued command.
  if (owner) {
    QuestLeanStateSync();
  } else {
    ++producer.counts[kQuestLeanStateForeignCommands];
  }
  ++producer.counts[kQuestLeanStateCommands];
  if (mode == 1)
    flags |= owner ? kQuestLeanStateFlagCompare : kQuestLeanStateFlagCompareForeign;
  const auto force_shader = [&producer](uint32_t handle) {
    if (!handle) return;
    if (producer.last.pixel_shader.shader == handle) {
      producer.last_force |= uint64_t{1} << quest_lean::kSlotPixelShader;
      ++producer.counts[kQuestLeanStateForces];
    }
    if (producer.last.vertex_shader.shader == handle) {
      producer.last_force |= uint64_t{1} << quest_lean::kSlotVertexShader;
      ++producer.counts[kQuestLeanStateForces];
    }
  };
  switch (header.type) {
    case CommandType::kRegisterShader:
      // ApplyStateCommandBytes re-resolves a shader on every SetShader: the
      // next note of this handle must reach the worker even when equal.
      if (!owner) ++producer.counts[kQuestLeanStateForeignOrdering];
      if (size == sizeof(RegisterShaderCommand))
        force_shader(static_cast<const RegisterShaderCommand*>(command)->shader);
      break;
    case CommandType::kReleaseResource:
      if (!owner) ++producer.counts[kQuestLeanStateForeignOrdering];
      if (size == sizeof(ReleaseResourceCommand))
        force_shader(static_cast<const ReleaseResourceCommand*>(command)->resource);
      break;
    case CommandType::kRegisterVertexDeclaration: {
      if (size != sizeof(RegisterVertexDeclarationCommand)) break;
      if (mode == 1 && command == noted) {
        // Interned by the hook already (new content reaches the shadow table
        // through the hook's registration queue, as in mode 2).
        ++producer.counts[kQuestLeanStateHookSubmits];
        break;
      }
      if (!owner) ++producer.counts[kQuestLeanStateForeignOrdering];
      // A registration outside the hooks' interning (a cached-list replay):
      // the worker's table changes, so the next SetVertexDeclaration of this
      // handle must be emitted, and the intern table must not answer for it
      // with older content.
      const auto& declaration = *static_cast<const RegisterVertexDeclarationCommand*>(command);
      const bool valid = quest_lean::ValidDeclaration(declaration);
      if (producer.last.declaration.declaration == declaration.declaration) {
        producer.last_force |= uint64_t{1} << quest_lean::kSlotDeclaration;
        ++producer.counts[kQuestLeanStateForces];
      }
      quest_lean::StateShared& hook = quest_lean::State();
      if (owner && valid) {
        quest_lean::RefreshDeclarations(hook);
        hook.declarations[declaration.declaration].Assign(declaration);
      } else if (owner) {
        hook.declarations.erase(declaration.declaration);
      } else {
        hook.declarations_epoch_global.fetch_add(1, std::memory_order_acq_rel);
      }
      // Mode 1: the shadow table registers it too (after the synced Sets, as
      // the real worker does in its switch after this command's pending state).
      if (mode == 1 && valid) {
        AppendBytes(producer.shadow_pending, static_cast<const uint8_t*>(command), size);
      }
      break;
    }
    case CommandType::kDeviceCreated:
    case CommandType::kDeviceDestroyed:
      // The worker resets pipeline_state_ (DeviceCreated mode != 2) and drops
      // every declaration (DeviceDestroyed): forget what it was sent (the
      // noted Sets before it were just synced: it took the ownership). This
      // command keeps the old epoch; the ones after it re-copy (mode 1).
      producer.last_known = 0;
      producer.last_force = 0;
      producer.declaration_check = false;
      ++producer.epoch;
      quest_lean::State().declarations_epoch_global.fetch_add(1, std::memory_order_acq_rel);
      ++producer.counts[kQuestLeanStateResets];
      break;
    default:
      break;
  }
  finish();
}

// At the pending_state swap of the command being queued.
void Gta4NativeGraphicsSystem::QuestLeanStateAttach(NativeCommand& command) {
  QuestLeanStateProducer& producer = *quest_lean_state_producer_;
  command.quest_lean_state_flags = quest_lean_state_cmd_flags_;
  command.quest_lean_state_epoch = producer.cmd_epoch;
  if (quest_lean_state_cmd_flags_ & kQuestLeanStateFlagDeclarationCheck) {
    command.quest_lean_state_declaration_handle = producer.declaration_check_handle;
    command.quest_lean_state_declaration_hash = producer.declaration_check_hash;
    producer.declaration_check = false;
  }
  if (!producer.shadow_pending.empty()) {
    command.quest_lean_state_shadow.swap(producer.shadow_pending);
    producer.shadow_pending.clear();
  }
  quest_lean_state_cmd_flags_ = 0;
}

// Every captured Present (after its own sync): flush the counters, latch.
void Gta4NativeGraphicsSystem::QuestLeanStateOnProducerPresent() {
  const uint32_t raw = std::min<uint32_t>(REXCVAR_GET(gta4_quest_lean_state), 2);
  uint32_t forced = 0;
  if (raw) {
    using rex::diagnostics::Category;
    if (CachedDiagnosticsEnabled(Category::kNativeTrace) ||
        CachedDiagnosticsEnabled(Category::kNativeProbes) ||
        CachedDiagnosticsEnabled(Category::kNativeTranslucency) ||
        CachedDiagnosticsEnabled(Category::kNativeProfiler) ||
        CachedDiagnosticsEnabled(Category::kTransition) ||
        CachedDiagnosticsEnabled(Category::kGuestHooks)) {
      forced |= kQuestLeanForcedDiagnostics;
    }
    if (quest_lean_state_envelope_seen_) forced |= kQuestLeanForcedEnvelopes;
    if (quest_lean::State().hook_armed.load(std::memory_order_relaxed))
      forced |= kQuestLeanForcedHooks;
    if (!REXCVAR_GET(gta4_native_coalesce_state_commands)) forced |= kQuestLeanForcedConfig;
  }
  const uint32_t requested = forced ? 0 : raw;
  quest_lean_state_envelope_seen_ = false;
  if (!quest_lean_state_producer_) {
    if (!raw) return;
    quest_lean_state_producer_ = std::make_shared<QuestLeanStateProducer>();
  }
  QuestLeanStateProducer& producer = *quest_lean_state_producer_;
  if (forced & kQuestLeanForcedDiagnostics) ++producer.counts[kQuestLeanStateForcedDiagnostics];
  if (forced & kQuestLeanForcedEnvelopes) ++producer.counts[kQuestLeanStateForcedEnvelopes];
  if (forced & kQuestLeanForcedHooks) ++producer.counts[kQuestLeanStateForcedHooks];
  if (forced & kQuestLeanForcedConfig) ++producer.counts[kQuestLeanStateForcedConfig];
  if (quest_lean_state_mode_ || raw) ++producer.counts[kQuestLeanStateFrames];

  // Counters: the producer's own, and the hooks' (cumulative, deltas here).
  for (size_t index = 0; index < producer.counts.size(); ++index) {
    QuestLeanStateAdd(QuestLeanStateCount(index), producer.counts[index]);
    producer.counts[index] = 0;
  }
  const quest_lean::StateShared& hook = quest_lean::State();
  const auto take = [&producer](QuestLeanStateCount count, uint64_t value) {
    uint64_t& seen = producer.hook_seen[count - kQuestLeanStateHookNotes];
    QuestLeanStateAdd(count, value - seen);
    seen = value;
  };
  take(kQuestLeanStateHookNotes, hook.notes.Get());
  take(kQuestLeanStateDeclarationHits, hook.declaration_hits.Get());
  take(kQuestLeanStateDeclarationNew, hook.declaration_new.Get());
  take(kQuestLeanStateDeclarationInvalid, hook.declaration_invalid.Get());
  for (uint32_t index = 0; index < quest_lean::kHookCountCount; ++index) {
    take(QuestLeanStateCount(kQuestLeanStateHookCountsFirst + index),
         hook.hook_counts[index].load(std::memory_order_relaxed));
  }
  take(kQuestLeanStateOwnerChanges, hook.owner_changes.load(std::memory_order_relaxed));
  take(kQuestLeanStateNoteRaces, hook.note_races.load(std::memory_order_relaxed));

  if (requested != quest_lean_state_mode_) {
    // A Present comes only from the device-holding thread: it takes the noted
    // state over, so the switch happens right here (leaving 1/2 the hooks
    // submit again from the next Set* on).
    const QuestLeanOwnerAccess access(QuestLeanOwnerAccess::kTakeOver);
    if (access.took_over()) QuestLeanStateAdd(kQuestLeanStateTakeovers);
    QuestLeanStateTransition(requested);
  }

  // The report runs while the cvar asks for a mode, forced or not (so the
  // forced0 reasons reach logcat), and once more after it stops.
  g_quest_lean_state_requested.store(raw, std::memory_order_relaxed);
  g_quest_lean_state_forced.store(forced, std::memory_order_relaxed);
  const bool report = raw || quest_lean_state_mode_;
  const uint32_t reporting = g_quest_lean_state_report.load(std::memory_order_relaxed);
  if (report && reporting != 1) {
    g_quest_lean_state_report.store(1, std::memory_order_relaxed);
  } else if (!report && reporting == 1) {
    g_quest_lean_state_report.store(2, std::memory_order_relaxed);
  }
}

// ---------------------------------------------------------------------------
// Render worker (mode 1 oracle O2; declaration check in modes 1 and 2)
// ---------------------------------------------------------------------------

struct Gta4NativeGraphicsSystem::QuestLeanStateWorker {
  NativePipelineState shadow{};
  // The shadow declaration table: what mode 2's worker table would hold
  // (registrations only from the hooks' interning and pass-through).
  std::unordered_map<uint32_t, std::shared_ptr<NativeVertexDeclaration>> declarations;
  uint32_t epoch = 0;
  bool valid = false;
  uint64_t logged = 0;
};

// Before the command's pending_state is applied: (re)start the shadow from the
// real state at a new epoch (mode change, device reset).
void Gta4NativeGraphicsSystem::QuestLeanStateBeforePending(const NativeCommand& command) {
  if (!(command.quest_lean_state_flags & kQuestLeanStateFlagMode1)) return;
  if (!quest_lean_state_worker_) quest_lean_state_worker_ = std::make_shared<QuestLeanStateWorker>();
  QuestLeanStateWorker& worker = *quest_lean_state_worker_;
  if (!worker.valid || worker.epoch != command.quest_lean_state_epoch) {
    worker.shadow = pipeline_state_;
    // Mode 2's worker keeps the old path's table across the switch too.
    worker.declarations = vertex_declarations_;
    worker.epoch = command.quest_lean_state_epoch;
    worker.valid = true;
    QuestLeanStateAdd(kQuestLeanStateO2Inits);
  }
}

namespace {

bool QuestLeanSameSurface(const SurfaceDescriptor& a, const SurfaceDescriptor& b) {
  return std::memcmp(&a, &b, sizeof(SurfaceDescriptor)) == 0;
}

std::string QuestLeanSurfaceText(const SurfaceDescriptor& surface) {
  return fmt::format("{:08X}/{:08X}/{:08X}/{:08X}/{}x{}", surface.handle, surface.base,
                     surface.address, surface.format, surface.width, surface.height);
}

QuestLeanO2Class QuestLeanO2ClassOf(CommandType type) {
  switch (type) {
    case CommandType::kDrawPrimitive:
    case CommandType::kDrawPrimitiveUp:
    case CommandType::kDrawIndexedPrimitive:
      return kQuestLeanO2Draw;
    case CommandType::kClear:
      return kQuestLeanO2Clear;
    case CommandType::kResolve:
      return kQuestLeanO2Resolve;
    case CommandType::kDepthSurfaceHandoff:
      return kQuestLeanO2Handoff;
    case CommandType::kPresent:
      return kQuestLeanO2Present;
    default:
      return kQuestLeanO2Other;
  }
}

}  // namespace

// After pending_state: apply the shadow stream to the shadow state (the same
// ApplyPendingStateCommands, with the shadow state and table swapped in),
// check the declaration the producer expects, and compare.
void Gta4NativeGraphicsSystem::QuestLeanStateAfterPending(const NativeCommand& command) {
  const uint8_t flags = command.quest_lean_state_flags;
  const bool mode1 = (flags & kQuestLeanStateFlagMode1) && quest_lean_state_worker_;
  if (mode1 && !command.quest_lean_state_shadow.empty()) {
    QuestLeanStateWorker& worker = *quest_lean_state_worker_;
    std::swap(pipeline_state_, worker.shadow);
    std::swap(vertex_declarations_, worker.declarations);
    ApplyPendingStateCommands(command.quest_lean_state_shadow);
    std::swap(vertex_declarations_, worker.declarations);
    std::swap(pipeline_state_, worker.shadow);
  }
  // The state the synthesized stream built: mode 1 the shadow, mode 2 the real.
  const NativePipelineState& synthesized = mode1 ? quest_lean_state_worker_->shadow : pipeline_state_;
  if (flags & kQuestLeanStateFlagDeclarationCheck) {
    if (synthesized.vertex_declaration != command.quest_lean_state_declaration_handle) {
      QuestLeanStateAdd(kQuestLeanStateDeclarationCheckSkipped);
    } else {
      QuestLeanStateAdd(kQuestLeanStateDeclarationChecks);
      const NativeVertexDeclaration* resolved = synthesized.vertex_declaration_resource.get();
      if (!resolved || resolved->content_hash != command.quest_lean_state_declaration_hash) {
        QuestLeanStateAdd(kQuestLeanStateDeclarationCheckMismatches);
        static std::atomic<uint64_t> logged{0};
        const uint64_t count = logged.fetch_add(1, std::memory_order_relaxed) + 1;
        if (count <= 16 || !(count % 4096)) {
          QuestLeanLog(fmt::format(
              "lean-state DECL-CHECK MISMATCH #{} type={} seq={} handle={:08X} expected={:016X} "
              "resolved={:016X} generation={}",
              count, CommandTypeName(command.type), command.diagnostic_submit_sequence,
              command.quest_lean_state_declaration_handle,
              command.quest_lean_state_declaration_hash, resolved ? resolved->content_hash : 0,
              resolved ? resolved->generation : 0));
        }
      }
    }
  }
  if (!mode1) return;
  if (!(flags & (kQuestLeanStateFlagCompare | kQuestLeanStateFlagCompareForeign))) {
    QuestLeanStateAdd(kQuestLeanStateO2Skipped);
    return;
  }
  QuestLeanStateWorker& worker = *quest_lean_state_worker_;
  const NativePipelineState& real = pipeline_state_;
  const NativePipelineState& shadow = worker.shadow;
  uint32_t fields = 0;
  const auto mark = [&fields](QuestLeanStateField field) { fields |= 1u << field; };
  if (real.pixel_shader != shadow.pixel_shader) mark(kQuestLeanFieldPixelShader);
  if (real.vertex_shader != shadow.vertex_shader) mark(kQuestLeanFieldVertexShader);
  if (real.pixel_shader_resource != shadow.pixel_shader_resource)
    mark(kQuestLeanFieldPixelShaderResource);
  if (real.vertex_shader_resource != shadow.vertex_shader_resource)
    mark(kQuestLeanFieldVertexShaderResource);
  if (real.vertex_declaration != shadow.vertex_declaration) mark(kQuestLeanFieldDeclaration);
  {
    // By content: the old path registers a new (equal) declaration object on
    // every SetVertexDeclaration, the shadow resolves the interned one from
    // its own table (generations differ by design).
    const NativeVertexDeclaration* a = real.vertex_declaration_resource.get();
    const NativeVertexDeclaration* b = shadow.vertex_declaration_resource.get();
    if (a != b && (!a || !b || a->content_hash != b->content_hash ||
                   a->maximum_stream != b->maximum_stream ||
                   a->elements.size() != b->elements.size() || a->handle != b->handle)) {
      mark(kQuestLeanFieldDeclarationContent);
    }
  }
  if (real.textures != shadow.textures) mark(kQuestLeanFieldTextures);
  for (uint32_t index = 0; index < kRenderTargetCount; ++index) {
    if (!QuestLeanSameSurface(real.render_targets[index], shadow.render_targets[index])) {
      mark(kQuestLeanFieldRenderTargets);
      break;
    }
  }
  if (!QuestLeanSameSurface(real.depth_stencil, shadow.depth_stencil))
    mark(kQuestLeanFieldDepthStencil);
  if (real.depth_stencil_trace_wrapper != shadow.depth_stencil_trace_wrapper ||
      real.depth_stencil_trace_caller != shadow.depth_stencil_trace_caller) {
    mark(kQuestLeanFieldDepthStencilTrace);
  }
  for (uint32_t index = 0; index < kVertexStreamCount; ++index) {
    const auto& a = real.vertex_streams[index];
    const auto& b = shadow.vertex_streams[index];
    if (a.buffer != b.buffer || a.offset != b.offset || a.stride != b.stride ||
        a.stride_words != b.stride_words) {
      mark(kQuestLeanFieldStreams);
      break;
    }
  }
  if (real.index_buffer != shadow.index_buffer) mark(kQuestLeanFieldIndexBuffer);

  if (flags & kQuestLeanStateFlagCompareForeign) {
    // No sync before a foreign command: the owner's Sets not yet synced are in
    // the real state only. Expected, harmless (these do not read the state).
    QuestLeanStateAdd(kQuestLeanStateO2ForeignCompared);
    if (fields) QuestLeanStateAdd(kQuestLeanStateO2ForeignMismatched);
    return;
  }
  const uint32_t kind = QuestLeanO2ClassOf(command.type);
  QuestLeanStateAdd(QuestLeanStateCount(kQuestLeanStateO2ComparedFirst + kind));
  if (!fields) return;
  QuestLeanStateAdd(QuestLeanStateCount(kQuestLeanStateO2MismatchedFirst + kind));
  for (uint32_t field = 0; field < kQuestLeanFieldCount; ++field)
    if (fields & (1u << field)) QuestLeanStateAdd(QuestLeanStateCount(kQuestLeanStateO2FieldFirst + field));

  const uint64_t logged = ++worker.logged;
  if (logged > 16 && logged % 4096) return;
  std::string detail;
  for (uint32_t field = 0; field < kQuestLeanFieldCount; ++field)
    if (fields & (1u << field)) detail += fmt::format("{}{}", detail.empty() ? "" : ",", kQuestLeanFieldNames[field]);
  detail += fmt::format(" ps={:08X}/{:08X} vs={:08X}/{:08X} decl={:08X}/{:08X} ib={:08X}/{:08X}",
                        real.pixel_shader, shadow.pixel_shader, real.vertex_shader,
                        shadow.vertex_shader, real.vertex_declaration, shadow.vertex_declaration,
                        real.index_buffer, shadow.index_buffer);
  for (uint32_t stage = 0; stage < kTextureStageCount; ++stage) {
    if (real.textures[stage] != shadow.textures[stage]) {
      detail += fmt::format(" tex{}={:08X}/{:08X}", stage, real.textures[stage], shadow.textures[stage]);
      break;
    }
  }
  for (uint32_t index = 0; index < kVertexStreamCount; ++index) {
    const auto& a = real.vertex_streams[index];
    const auto& b = shadow.vertex_streams[index];
    if (a.buffer != b.buffer || a.offset != b.offset || a.stride != b.stride ||
        a.stride_words != b.stride_words) {
      detail += fmt::format(" s{}={:08X}+{}:{}/{:08X}+{}:{}", index, a.buffer, a.offset, a.stride,
                            b.buffer, b.offset, b.stride);
      break;
    }
  }
  for (uint32_t index = 0; index < kRenderTargetCount; ++index) {
    if (!QuestLeanSameSurface(real.render_targets[index], shadow.render_targets[index])) {
      detail += fmt::format(" rt{}={} / {}", index, QuestLeanSurfaceText(real.render_targets[index]),
                            QuestLeanSurfaceText(shadow.render_targets[index]));
      break;
    }
  }
  if (fields & (1u << kQuestLeanFieldDepthStencil))
    detail += fmt::format(" ds={} / {}", QuestLeanSurfaceText(real.depth_stencil),
                          QuestLeanSurfaceText(shadow.depth_stencil));
  QuestLeanLog(fmt::format("lean-state O2 MISMATCH #{} type={} seq={} fields={}", logged,
                           CommandTypeName(command.type), command.diagnostic_submit_sequence,
                           detail));
}

// Worker Present: the ~5 s report while the cvar is on (and one after it
// stops).
void Gta4NativeGraphicsSystem::QuestLeanStateOnWorkerPresent() {
  const uint32_t report = g_quest_lean_state_report.load(std::memory_order_relaxed);
  if (!report) return;
  static std::chrono::steady_clock::time_point window_start{};
  const auto now = std::chrono::steady_clock::now();
  if (window_start == std::chrono::steady_clock::time_point{}) window_start = now;
  const double seconds = std::chrono::duration<double>(now - window_start).count();
  if (report == 1 && seconds < kQuestLeanReportSeconds) return;
  window_start = now;
  if (report == 2) {
    // Only when the producer did not turn it on again meanwhile.
    uint32_t expected = 2;
    if (g_quest_lean_state_report.compare_exchange_strong(expected, 0,
                                                          std::memory_order_relaxed)) {
      window_start = {};
      quest_lean_state_worker_.reset();
    }
  }
  std::array<uint64_t, kQuestLeanStateCountCount> c{};
  for (size_t index = 0; index < c.size(); ++index)
    c[index] = g_quest_lean_state_counts[index].exchange(0, std::memory_order_relaxed);
  const uint64_t frames = c[kQuestLeanStateFrames];
  const auto per = [frames](uint64_t value) { return QuestLeanPer(value, frames); };
  const auto hook_count = [&c](uint32_t which) {
    return c[kQuestLeanStateHookCountsFirst + which];
  };
  const uint32_t mode = g_quest_lean_state_mode.load(std::memory_order_relaxed);
  const uint32_t forced = g_quest_lean_state_forced.load(std::memory_order_relaxed);
  QuestLeanLog(fmt::format(
      "lean-state: mode={} hook={} cvar={} forced={:#x} {:.1f}s frames={} | per frame: cmds={:.0f} "
      "foreign={:.1f} takeovers={:.2f} notes={:.0f} syncs={:.0f} dirty={:.0f} emitted={:.0f} "
      "({:.0f} B) equal={:.0f} forced={:.1f} passthrough={:.1f} hook-submits={:.0f} regs={:.2f} "
      "vdecl-new={:.2f} vdecl-hit={:.0f} vdecl-invalid={} | rejected={} forces={} resets={} "
      "transitions={} transition-dirty={} foreign-ordering={} owner-changes/frame={:.2f} note-races={} | "
      "hook-passthrough: forced[capture={} traces={} phase={} gpu={}] font={} replay={} | "
      "forced0 frames[diag={} env={} hooks={} cfg={}]",
      mode, quest_lean::State().hook_mode.load(std::memory_order_relaxed),
      g_quest_lean_state_requested.load(std::memory_order_relaxed), forced, seconds, frames,
      per(c[kQuestLeanStateCommands]), per(c[kQuestLeanStateForeignCommands]),
      per(c[kQuestLeanStateTakeovers]), per(c[kQuestLeanStateHookNotes]),
      per(c[kQuestLeanStateSyncs]), per(c[kQuestLeanStateDirtySlots]),
      per(c[kQuestLeanStateEmitted]), per(c[kQuestLeanStateEmittedBytes]),
      per(c[kQuestLeanStateEqualSkips]), per(c[kQuestLeanStateForcedEmits]),
      per(c[kQuestLeanStatePassthrough]), per(c[kQuestLeanStateHookSubmits]),
      per(c[kQuestLeanStateRegistrations]), per(c[kQuestLeanStateDeclarationNew]),
      per(c[kQuestLeanStateDeclarationHits]), c[kQuestLeanStateDeclarationInvalid],
      c[kQuestLeanStateRejected], c[kQuestLeanStateForces], c[kQuestLeanStateResets],
      c[kQuestLeanStateTransitions], c[kQuestLeanStateTransitionDirty],
      c[kQuestLeanStateForeignOrdering], per(c[kQuestLeanStateOwnerChanges]),
      c[kQuestLeanStateNoteRaces], hook_count(quest_lean::kHookForcedCapture),
      hook_count(quest_lean::kHookForcedTraces), hook_count(quest_lean::kHookForcedPhaseStats),
      hook_count(quest_lean::kHookForcedGpuPass), hook_count(quest_lean::kHookFont),
      hook_count(quest_lean::kHookReplay), c[kQuestLeanStateForcedDiagnostics],
      c[kQuestLeanStateForcedEnvelopes], c[kQuestLeanStateForcedHooks],
      c[kQuestLeanStateForcedConfig]));

  // Verdict inputs.
  const uint64_t notes = c[kQuestLeanStateHookNotes];
  const uint64_t passthrough = c[kQuestLeanStatePassthrough];
  const uint64_t explained = hook_count(quest_lean::kHookFont) +
                             hook_count(quest_lean::kHookReplay) +
                             hook_count(quest_lean::kHookForcedCapture);
  const uint64_t unexplained = passthrough > explained ? passthrough - explained : 0;
  const uint64_t hook_forced = hook_count(quest_lean::kHookForcedTraces) +
                               hook_count(quest_lean::kHookForcedPhaseStats) +
                               hook_count(quest_lean::kHookForcedGpuPass);
  const uint64_t declaration_mismatches = c[kQuestLeanStateDeclarationCheckMismatches];
  const std::string declaration_check =
      fmt::format("decl-check={} (MISMATCHED={} skipped={} armed={})",
                  c[kQuestLeanStateDeclarationChecks], declaration_mismatches,
                  c[kQuestLeanStateDeclarationCheckSkipped],
                  c[kQuestLeanStateDeclarationChecksArmed]);

  uint64_t compared = 0, mismatched = 0;
  std::string compared_text, mismatched_text;
  for (uint32_t kind = 0; kind < kQuestLeanO2ClassCount; ++kind) {
    const uint64_t a = c[kQuestLeanStateO2ComparedFirst + kind];
    const uint64_t b = c[kQuestLeanStateO2MismatchedFirst + kind];
    compared += a;
    mismatched += b;
    compared_text += fmt::format("{}{}={}", kind ? " " : "", kQuestLeanO2ClassNames[kind], a);
    mismatched_text += fmt::format("{}{}={}", kind ? " " : "", kQuestLeanO2ClassNames[kind], b);
  }
  const bool o2_seen = compared || c[kQuestLeanStateO2Skipped] ||
                       c[kQuestLeanStateO2ForeignCompared] || c[kQuestLeanStateO2Inits];
  if (mode == 1 || o2_seen) {
    std::string fields;
    for (uint32_t field = 0; field < kQuestLeanFieldCount; ++field)
      fields += fmt::format("{}{}={}", field ? " " : "", kQuestLeanFieldNames[field],
                            c[kQuestLeanStateO2FieldFirst + field]);
    // VACUOUS: nothing proven (no strict compare, no note, or the Set* that
    // went past the notes - other than replays, the font exception and
    // cached-list builds - exceed 1% of the notes).
    std::string verdict = "ok";
    if (mismatched || declaration_mismatches) {
      verdict = "FAIL";
    } else if (!compared) {
      verdict = "VACUOUS(no-compares)";
    } else if (!notes) {
      verdict = "VACUOUS(no-notes)";
    } else if (unexplained * 100 > notes || hook_forced * 100 > notes) {
      verdict = fmt::format("VACUOUS(passthrough {} hook-forced {} of {} notes)", unexplained,
                            hook_forced, notes);
    }
    QuestLeanLog(fmt::format(
        "lean-state O2: compared={} ({}) MISMATCHED={} ({}) foreign={} (mismatched {}, "
        "informational) skipped={} inits={} fields[{}] {} {}",
        compared, compared_text, mismatched, mismatched_text,
        c[kQuestLeanStateO2ForeignCompared], c[kQuestLeanStateO2ForeignMismatched],
        c[kQuestLeanStateO2Skipped], c[kQuestLeanStateO2Inits], fields, declaration_check,
        verdict));
  } else if (mode == 2 || c[kQuestLeanStateDeclarationChecks] || declaration_mismatches) {
    std::string verdict = "ok";
    if (declaration_mismatches) {
      verdict = "FAIL";
    } else if (!c[kQuestLeanStateDeclarationChecks]) {
      verdict = "VACUOUS(no-checks)";
    }
    QuestLeanLog(fmt::format("lean-state mode 2: {} {}", declaration_check, verdict));
  }
}
