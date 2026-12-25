// gta4_quest_lean. Included by graphics_system.cpp inside namespace
// rex::graphics::gta4_native, after lean_state.inc (member definitions of
// Gta4NativeGraphicsSystem; the P0 per-handle epochs, logging and the P1 owner-thread
// state are defined there).
//
// Mode 1 (the only mode of this phase): for every eligible draw the old
// capture (ValidateAndCopyCommand) runs as before AND QuestLeanTryCaptureDraw
// builds a 128-byte LeanDraw from the register file: the guest device words
// (texture / stream / IB / RT / DS handles, fetch constants, the ~38 raw
// fixed-state words) and the producer's mirror of what the worker's Set*
// state will be (QuestLeanView, below). It interns
//   LeanTargets  (the 5 surface descriptors the lean side reads itself from the
//                 register file -- CaptureSurfaceDescriptor of the RT/DS words,
//                 a const guest read, never the old capture's result -- by
//                 content (the key fix found handles + quest_surface_epoch_ too weak;
//                 P3 re-reads the 5 descriptors per draw, cheap), plus the mirror's
//                 Set* DS trace words the draw's pipeline_state carries;
//                 SnapshotPipeline puts the captured RT/DS into it),
//   LeanFixed    (raw words + the depth-clamp inputs -> decoded, clamped state,
//                 its hashes and the pipeline memo signature),
//   LeanMaterial (VS, PS, declaration, strides, shader-metadata generation ->
//                 texture masks and the constant prefixes the shaders read),
//   LeanTextureSet (used stages: guest handle, Set* handle, 24-byte fetch, the
//                 handle's PER-HANDLE capture epoch, session and reset counters
//                 -> captured identities; a packed alias revalidates its depth
//                 source's epoch on a hit),
//   LeanStreamSet (17 streams + IB: guest handles, Set* bindings, per-handle
//                 epochs, AND the lean frame: the per-frame buffer shadow
//                 validation must keep running once a frame; so it lives in a
//                 per-arena-slot table cleared when its slot opens, objects
//                 recycled),
//   LeanLighting (LightingContext + light-trace words)
// in open-addressing tables (size caps, LRU by lean frame; an object is freed
// only after the worker checked every record that may point to it). A hit
// trusts the key; a miss takes the old capture's result for this same draw
// (the identical lookup at the identical moment, so P2 never runs a capture
// twice and never changes what the old path captures or retains). The
// constants go to a per-device host-order shadow (LeanConstantShadow: the
// producer's model of the worker's ApplyShaderConstantDelta, fed with every
// draw/clear delta -- the same consumed dirty bits; the lean builder consumes
// nothing) and the prefix a draw reads is copied into the frame arena's
// constant shadow buffer (deduped per bank version). The record rides on the
// old command (NativeCommand::quest_lean_shadow) with its key ids
// (quest_draw_key, for P4).
//
// Oracle O1 on the worker, for EVERY record: CanonicalDrawDigest(
// ExpandLeanDraw(lean)) against the old command right after the worker's
// switch (before retain_assembled), part by part (args, fixed, phase, targets,
// textures, streams, constants by content, lighting, hints), and the keep/drop
// decision at the worker's constant-rejection drops. The first mismatches of
// every part are logged with the differing fields, the table hits of the draw
// (a mismatch on a memo hit is a key that misses an epoch / input). The
// targets part covers the captured RT/DS, the draw's pipeline_state RT/DS and
// the DS trace words. Out of scope (P4): the recorder's pointer identities
// (see quest/oracle/draw_digest.inc).
//
// The register-file mirror (QuestLeanView): the worker's pipeline_state_ Set*
// fields (VS, PS, declaration and the object it resolves to, 26 textures, 17
// streams, IB, RT0-3, DS and its trace words), its vertex declaration table,
// the render-phase stack and the per-device constant banks (including the
// worker's compare_snapshot refresh), updated at exactly the points where the producer
// forwards state to the worker, in forwarding order: CoalesceStateCommand (old
// path, P1 syncs and pass-through; not while P1 mode 1 builds its shadow
// stream), full-path Set* / RegisterVertexDeclaration / RenderPhaseMarker /
// DeviceCreated / DeviceDestroyed commands, and P1 mode 2's interned
// registrations. It is complete when gta4_quest_lean is set at launch (armed at
// the first title command); enabled later it starts unknown and a draw needs
// every slot it reads to have been forwarded since (or a device reset):
// "ineligible view" in the report.
//
// Eligible (QuestLeanEligible): DrawIndexedPrimitive / DrawPrimitive, lighting
// role none, no temporal instance, no fire/TV/phone/bulb/gpu-pass envelope,
// outside the composite post-fx phase (env data / half scene are P6), a frame
// whose arena slot the worker released, after the per-handle epochs' warm-up
// frame. Enabled after launch, the render-phase stack stays unknown (every
// draw ineligible 'phase') until a DeviceDestroyed clears the worker's: the
// worker's stack at a Present need not be empty (markers can span frames).
//
// Logcat GTA4Lean "lean:" / "lean O1:" every ~5 s while on (worker Present).
// Verdict ok / FAIL (any O1 mismatch, keep/drop difference, or a record lost
// between the producer and the worker: each frame's record count rides on its
// closing Present) / VACUOUS (nothing checked, records below 50 % of the
// draws, or too few comparisons that rode on a table hit: a miss copies the
// old capture's result, so O1 only proves a key on its hits -- fixed,
// material, texset and streams each need >= 20 % of the compared records and
// >= 10k per session).

REXCVAR_DEFINE_UINT32(gta4_quest_lean, 0, "GTA IV/Graphics/Native Renderer",
                      "P2 lean builder in the shadow: 0 off; 1 every eligible draw is also "
                      "built as a lean record from the register file (interned keys, constants "
                      "into a shadow buffer) and the render worker checks it against the old "
                      "command (oracle O1, logcat GTA4Lean every ~5 s); the old path decides. "
                      "Latched at Present. Set it at launch for a complete register-file mirror. "
                      "2: eligible draws are captured only by lean and expanded by the "
                      "render worker (set at launch: arms the producer constant ring; refused, "
                      "latched 1, while a precondition is missing, see logcat GTA4Lean lean3)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_lean_audit, 8, "GTA IV/Graphics/Native Renderer",
                      "P3 (gta4_quest_lean 2): for every N-th lean record the producer also "
                      "runs the old capture into a scratch command and the worker compares it "
                      "with the expansion (oracle O1); every N-th old draw/clear checks the "
                      "worker bank; O7 at the frame clear. 0 off (perf runs). Latched per frame")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_lean_flush, 32, "GTA IV/Graphics/Native Renderer",
                      "P3 (gta4_quest_lean 2): lean records after which a flush carrier is "
                      "queued when no old command carried them. Latched per frame")
    .range(1, 4096)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_lean_ring_mb, 7, "GTA IV/Graphics/Native Renderer",
                      "P3 (gta4_quest_lean 2 at launch): MB per producer constant ring segment "
                      "(8 segments after the worker's; 6 MB, then none, when it cannot be "
                      "allocated). Read once at renderer initialization")
    .range(1, 16)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

namespace {

constexpr uint32_t kQuestLeanArenaDraws = 16384;              // records per frame
constexpr uint32_t kQuestLeanArenaConstantBytes = 12u << 20;  // constant shadow per frame
constexpr uint32_t kQuestLeanEvictAge = 4;  // frames an object stays after its last use
// Eviction runs every kQuestLeanEvictPeriod frames once a table is half full
// (every frame past 3/4): it rebuilds the table's slots.
constexpr uint32_t kQuestLeanEvictPeriod = 16;
constexpr uint8_t kQuestLeanDrawDrop = 1;   // QuestLeanDraw flags (phase_flags >> 4)
constexpr uint8_t kQuestLeanDrawXf = 2;     // S4 X: the stream set rode on a step-3 touch (O1)
// QuestLeanDraw::info: bits 0-5 table hits, bit 6 the texset hit is an object
// interned in an earlier lean frame (cross-frame), 8-9 arena slot, 16-31 frame.
constexpr uint32_t kQuestLeanInfoTexsetCrossFrame = 1u << 6;
// O1 hit coverage (verdict): per table, compared records that rode on a hit.
constexpr uint64_t kQuestLeanMinHitChecks = 10000;  // per session
constexpr uint64_t kQuestLeanMinHitPercent = 20;    // of the compared records

// Every view slot: shaders, declaration, textures, streams, IB, RT0-3, DS (a
// draw's pipeline_state takes the DS trace words from the Set* stream).
constexpr uint64_t kQuestLeanViewAll = (uint64_t{1} << quest_lean::kSlotCount) - 1;
static_assert(quest_lean::kSlotCount < 64);
constexpr uint64_t QuestLeanSlotBit(uint32_t slot) { return uint64_t{1} << slot; }
constexpr uint64_t kQuestLeanStreamSlots =
    ((uint64_t{1} << kVertexStreamCount) - 1) << quest_lean::kSlotStreams;
constexpr uint64_t kQuestLeanTargetSlots =
    ((uint64_t{1} << (kRenderTargetCount + 1)) - 1) << quest_lean::kSlotRenderTargets;
static_assert(quest_lean::kSlotDepthStencil == quest_lean::kSlotRenderTargets + kRenderTargetCount);

enum QuestLeanTable : uint32_t {
  kQuestLeanTableTargets,
  kQuestLeanTableFixed,
  kQuestLeanTableMaterial,
  kQuestLeanTableTexset,
  kQuestLeanTableStreams,
  kQuestLeanTableLighting,
  kQuestLeanTableCount,
};
constexpr std::array<const char*, kQuestLeanTableCount> kQuestLeanTableNames{
    "targets", "fixed", "material", "texset", "streams", "lighting"};
// Streams: per arena slot, one frame's sets (at most one per record).
constexpr std::array<size_t, kQuestLeanTableCount> kQuestLeanTableCapacity{
    2048, 8192, 8192, 32768, kQuestLeanArenaDraws, 32768};

// Producer counters (flushed into g_quest_lean_build_counts at each captured
// Present) and gauges.
enum QuestLeanBuildCount : size_t {
  kQuestLeanBuildFrames,         // producer frames closed with lean on
  kQuestLeanBuildFramesSkipped,  // ... not captured (warm-up, arena still in use, no scratch)
  kQuestLeanBuildDraws,          // indexed / non-indexed draws seen while on
  kQuestLeanBuildRecords,        // LeanDraw records attached
  kQuestLeanBuildDropRecords,    // ... predicting the worker's constant-rejection drop
  // Ineligible draws, by the first reason found (QuestLeanEligible order).
  kQuestLeanBuildSkipFrame,
  kQuestLeanBuildSkipRole,
  kQuestLeanBuildSkipTemporal,
  kQuestLeanBuildSkipEnvelope,
  kQuestLeanBuildSkipPostfx,
  kQuestLeanBuildSkipPhase,      // the phase stack is unknown (late enable)
  kQuestLeanBuildSkipConstants,  // a constant bank's state is unknown (late enable)
  kQuestLeanBuildSkipView,       // a Set* slot the draw reads is unknown (late enable)
  kQuestLeanBuildSkipDeclaration,  // the declaration's resolution is unknown (late enable)
  kQuestLeanBuildSkipMetadata,   // VS/PS without producer metadata (must stay 0)
  kQuestLeanBuildSkipScratch,    // epoch scratch missing / overflowed / no note (must stay 0)
  kQuestLeanBuildSkipEpoch,      // a captured handle's epoch moved during the capture
  kQuestLeanBuildSkipGuest,      // device translation / register-file disagreement (must stay 0)
  kQuestLeanBuildSkipTable,      // an intern table is full
  kQuestLeanBuildSkipArena,      // the frame arena (records / constant bytes) is full
  kQuestLeanBuildHitsFirst,
  kQuestLeanBuildMissesFirst = kQuestLeanBuildHitsFirst + kQuestLeanTableCount,
  kQuestLeanBuildSuperseded = kQuestLeanBuildMissesFirst + kQuestLeanTableCount,  // packed revalidation
  kQuestLeanBuildEvicted,
  kQuestLeanBuildConstantBytes,
  kQuestLeanBuildConstantCopies,
  kQuestLeanBuildConstantReuses,
  kQuestLeanBuildConstantFullBanks,  // copies of a whole bank (shader prefix not published yet)
  kQuestLeanBuildViewNotes,
  kQuestLeanBuildViewResets,
  kQuestLeanBuildViewRegistrations,
  kQuestLeanBuildPhaseMarkers,
  kQuestLeanBuildCountCount,
};
constexpr size_t kQuestLeanBuildSkipFirst = kQuestLeanBuildSkipFrame;
constexpr size_t kQuestLeanBuildSkipLast = kQuestLeanBuildSkipArena;
constexpr std::array<const char*, kQuestLeanBuildSkipLast - kQuestLeanBuildSkipFirst + 1>
    kQuestLeanSkipNames{"frame",    "role",  "temporal", "envelope", "postfx", "phase",
                        "constants", "view", "decl",     "metadata", "scratch", "epoch",
                        "guest",    "table", "arena"};
std::array<std::atomic<uint64_t>, kQuestLeanBuildCountCount> g_quest_lean_build_counts{};
std::array<std::atomic<uint64_t>, kQuestLeanTableCount> g_quest_lean_table_sizes{};

// The producer's latch, read by the worker (prefix publication, report).
std::atomic<bool> g_quest_lean_on{false};
// The producer's latched mode (0/1/2; P3 report and worker expansion).
std::atomic<uint32_t> g_quest_lean_mode{0};

// P3 (gta4_quest_lean 2): producer counters (flushed into g_quest_lean3_counts
// at each captured Present), "lean3:" in the report.
enum QuestLean3Count : size_t {
  kQuestLean3Frames,         // producer frames closed while mode 2 was latched
  kQuestLean3FramesNotLive,  // ... captured nothing live (warm-up, arena, fence skip, ring)
  kQuestLean3RefusedFrames,  // Presents where 2 was requested but 1 latched (see lean3 refused)
  kQuestLean3Draws,          // indexed / non-indexed draws seen while live
  kQuestLean3Records,        // draws captured live (no old command)
  // Ineligible draws (the old path captures them), by the first reason found.
  kQuestLean3SkipFrame,
  kQuestLean3SkipRole,
  kQuestLean3SkipTemporal,
  kQuestLean3SkipPostfx,
  kQuestLean3SkipPhase,
  kQuestLean3SkipInit,        // the device's constant capture is not initialized
  kQuestLean3SkipConstants,   // a constant bank's state is not known (the old path decides)
  kQuestLean3SkipView,
  kQuestLean3SkipDeclaration,
  kQuestLean3SkipShaders,     // the producer's device shaders differ from the mirror (must stay 0)
  kQuestLean3SkipMetadata,
  kQuestLean3SkipPins,        // no raw-ref pin frame / producer protection unused
  kQuestLean3SkipArena,
  kQuestLean3SkipRingFull,
  kQuestLean3SkipGuest,       // size / device / translation / range (the old path rejects)
  kQuestLean3SkipEpoch,       // a captured handle's epoch moved during the capture
  kQuestLean3SkipTable,
  kQuestLean3HitsFirst,
  kQuestLean3MissesFirst = kQuestLean3HitsFirst + kQuestLeanTableCount,
  kQuestLean3TransientSets = kQuestLean3MissesFirst + kQuestLeanTableCount,  // uncacheable / null
  kQuestLean3VolatileStreamsets,  // guest-locked / null / fast path off: never reused
  kQuestLean3Superseded,          // hit revalidation failed (packed source, expired weak)
  kQuestLean3Repins,              // set hits pinned again in a new pin frame
  kQuestLean3CarriersOld,         // spans on old queued commands
  kQuestLean3CarriersFlush,       // kQuestLeanFlushCommand carriers
  kQuestLean3CarriersPresent,
  kQuestLean3CarriersLock,        // TextureLock (ExecuteTitleCommand)
  kQuestLean3RingBytes,
  kQuestLean3RingCopies,
  kQuestLean3RingReuses,
  kQuestLean3RingWaits,           // frames that waited for the ring fence (must stay 0)
  kQuestLean3FenceSkips,          // ... and timed out (the frame went to the old path)
  kQuestLean3DirtyDeliveries,     // accumulators ORed into an old command
  kQuestLean3DirtyRestores,       // ... restored after that command was rejected
  kQuestLean3PendingAtPresent,    // devices with an undelivered accumulator at a Present
  kQuestLean3Audited,             // records with an audit scratch (old capture)
  kQuestLean3AuditRejects,        // ... whose old capture rejected (keep/drop mismatch)
  kQuestLean3AuditEligible,       // records the audit sampled (audited, transient, race, reject)
  kQuestLean3AuditRace,           // ... skipped: the validate-once clock moved since phase B
  kQuestLean3OldChecks,           // old draws / clears sampled for the worker-bank check
  // P3b ("lean3 p3b:").
  kQuestLean3BufMemoHits,         // buffers of a built stream set from the inline alias fast path
  kQuestLean3BufCaptures,         // ... captured (CaptureBufferResource)
  kQuestLean3StreamSetsMade,      // stream sets built (table misses that reached the build)
  kQuestLean3StreamRebuilds,      // set hits rebuilt (another pin frame / no weak references)
  kQuestLean3TexsetMru,           // texset hits on the MRU (no hash, no probe)
  kQuestLean3TargetsRaw,          // targets hits on the raw register words (no descriptor decode)
  kQuestLean3DeltaChecked,        // audited records whose dirty runs were cross-checked
  kQuestLean3DeltaXcheck,         // ... differing from BuildDirtyStateDeltaUnchecked (must stay 0)
  // S4 X (gta4_quest_xf bit 4): records whose stream set was accepted by a step-3 touch, and of those the ones
  // the audit sampled (C7); O1 coverage counts the worker's audited ones (kQuestLean3WAuditXf).
  kQuestLean3XfHits,
  kQuestLean3AuditXf,
  kQuestLean3CountCount,
};
constexpr size_t kQuestLean3SkipFirst = kQuestLean3SkipFrame;
constexpr size_t kQuestLean3SkipLast = kQuestLean3SkipTable;
constexpr std::array<const char*, kQuestLean3SkipLast - kQuestLean3SkipFirst + 1>
    kQuestLean3SkipNames{"frame",  "role",    "temporal", "postfx",   "phase",
                         "init",   "constants", "view",   "decl",     "shaders",
                         "metadata", "pins",  "arena",    "ring-full", "guest",
                         "epoch",  "table"};
std::array<std::atomic<uint64_t>, kQuestLean3CountCount> g_quest_lean3_counts{};
std::atomic<uint64_t> g_quest_lean3_ring_max{0};  // max ring bytes of one frame (window gauge)
std::atomic<uint32_t> g_quest_lean3_refused{0};   // the last refusal reasons (kQuestLean3Refuse*)
// Latch refusal reasons of mode 2 (QuestLeanLatchMode).
enum : uint32_t {
  kQuestLean3RefuseRing = 1u << 0,         // no producer ring region (2 was not set at launch)
  kQuestLean3RefuseMirror = 1u << 1,       // the producer was not armed at launch (incomplete mirror)
  kQuestLean3RefusePins = 1u << 2,         // gta4_quest_raw_refs is not 1/2 (pins carried to the worker)
  kQuestLean3RefuseProtection = 1u << 3,   // gta4_quest_producer_stamped_protection off
  kQuestLean3RefuseState = 1u << 4,        // gta4_quest_lean_state 1 (P1 shadow stream)
  kQuestLean3RefuseConfig = 1u << 5,       // coalescing / partial upload / worker ring / constant hash off
  kQuestLean3RefuseDiagnostics = 1u << 6,  // trace categories, envelopes, hooks, emission, snapshot
  kQuestLean3RefuseWorker = 1u << 7,       // this build's render worker does not expand spans
};
// Set by the worker half of P3 (RenderWorkerMain expands quest_lean_span):
// until then mode 2 is refused (its records would never be drawn).
constexpr bool kQuestLeanWorkerExpandsSpans = true;
// P3 worker counters ("lean3 worker:" / "lean3 O1:", render worker).
enum QuestLean3WorkerCount : size_t {
  kQuestLean3WSpans,           // spans expanded
  kQuestLean3WFlushCarriers,   // ... carried by a kQuestLeanFlushCommand
  kQuestLean3WRecords,         // records the spans named
  kQuestLean3WExpanded,        // expansions retained like an old draw
  kQuestLean3WStale,           // span names a slot / frame / range that is not live (must stay 0)
  kQuestLean3WDead,            // a record's resource could not be locked (must stay 0)
  kQuestLean3WXcheckState,     // record vs the worker's real Set* state (must stay 0)
  kQuestLean3WXcheckPhase,     // record vs the worker's render-phase stack (must stay 0)
  kQuestLean3WPrefixShort,     // ring copy shorter than the real shader's prefix (must stay 0)
  kQuestLean3WShaderNew,       // shader_state snapshots made
  kQuestLean3WShaderReused,    // ... shared with the previous expansion (old path's rule)
  kQuestLean3WVersionsNew,     // constant versions synthesized (per bank)
  kQuestLean3WVersionsReused,
  kQuestLean3WAudited,        // records with the producer's scratch (audit frames)
  kQuestLean3WAuditMatched,
  kQuestLean3WAuditMismatched,
  kQuestLean3WAuditMissing,    // audit bit without a scratch (must stay 0)
  kQuestLean3WPendingClamp,    // record offset past the carrier's pending_state / decreasing (must stay 0)
  kQuestLean3WPendingSplit,    // a pending range stopped off a record offset (must stay 0)
  kQuestLean3WXcheckConst,     // expansion binds other bytes than the record's ring copy (must stay 0)
  // P3b audit coverage: audited records whose stream set was a table hit, a set
  // built with inline fast-path buffers (info bit 13), a texset MRU hit (14), a
  // targets raw-input hit (15).
  kQuestLean3WAuditStreamsHit,
  kQuestLean3WAuditStreamsMemo,
  kQuestLean3WAuditTexsetMru,
  kQuestLean3WAuditTargetsRaw,  // ... a targets raw-input MRU hit (15)
  kQuestLean3WAuditXf,          // S4 X: ... a stream set of a step-3 touch (kQuestLeanDrawXf)
  kQuestLean3WAuditPartsFirst,
  kQuestLean3WCountCount = kQuestLean3WAuditPartsFirst + 9,
};
// The recorder's ring_validate of lean versions (BindCommonDrawState), and
// the late re-hash after the frame slot's GPU wait (a changed copy: the
// producer overwrote a segment the GPU still read; must stay 0).
std::atomic<uint64_t> g_quest_lean3_ring_checked{0}, g_quest_lean3_ring_mismatches{0};
std::atomic<uint64_t> g_quest_lean3_ring_late_checked{0}, g_quest_lean3_ring_late_overwrites{0};
// The audit's old-command bank check (ApplyShaderConstantDelta, worker): the
// worker bank after the delivered dirty groups vs a full device snapshot.
std::atomic<uint64_t> g_quest_lean3_old_bank_checked{0}, g_quest_lean3_old_bank_mismatches{0};
// O7 at the frame clear (gta4_quest_lean_audit on): frames checked, ORDER
// (span entry vs the stamped expansions), LEAK (a retained carrier / an
// unaccounted expansion), COUNT (span entries vs stamped expansions).
std::array<std::atomic<uint64_t>, 4> g_quest_lean3_o7{};
// QuestLeanDraw::info bits added by P3 (bits 0-6, 8-9, 16-31 as in P2).
constexpr uint32_t kQuestLeanInfoAudited = 1u << 7;        // arena audit[] holds the old capture
constexpr uint32_t kQuestLeanInfoRingConstants = 1u << 10;  // constants: absolute ring offsets
constexpr uint32_t kQuestLeanInfoTransient = 1u << 11;     // texset not interned (no audit)
constexpr uint32_t kQuestLeanInfoCompareRefs = 1u << 12;   // captured with gta4_quest_raw_refs 2
// P3b (informational, O1 coverage of the new fast paths): the stream set was
// built on a table miss with at least one buffer from the inline alias fast
// path (QuestLeanInlineBuffer); the texset was the MRU hit; the targets were
// the raw-input MRU hit.
constexpr uint32_t kQuestLeanInfoStreamsMemo = 1u << 13;
constexpr uint32_t kQuestLeanInfoTexsetMru = 1u << 14;
constexpr uint32_t kQuestLeanInfoTargetsRaw = 1u << 15;  // targets: the raw-input MRU hit
// The first key word of mode-2 texture sets (which carry resource pointers):
// a key space mode-1 objects in the shared table can never hit. P3b ("LEA3",
// was "LEA2" in P3): raw fetch words, compact epochs, the stage index implied
// by the used mask. (Mode-2 stream sets live in their own frame tables.)
constexpr uint32_t kQuestLeanLiveTexsetMagic = 0x4C454133u;  // "LEA3"
// Lean frame serial: monotonic for the process (the arena release compares
// against the worker's last processed frame across on/off sessions).
uint32_t g_quest_lean_frame_serial = 0;  // command_capture_mutex_
// Interned object ids: monotonic for the process, never reused (the producer
// is recreated per on/off session; P4's recorder memos key on these ids).
std::atomic<uint64_t> g_quest_lean_next_id{1};
// gta4_quest_title_opt bit 2: the producer's id allocation without the RMW (every writer is the producer under
// command_capture_mutex_: the same sequence; the oracle compares the counter with the last store).
inline uint64_t QuestLeanNextId() {
  if (!(g_topt.bits & quest_topt::kL3Id)) [[likely]]
    return g_quest_lean_next_id.fetch_add(1, std::memory_order_relaxed);
  return TitleOptNextId(g_quest_lean_next_id);
}

// Constant prefixes the shaders read, by shader hash, published by the worker
// (RegisterShader, and every registered shader when lean turns on): the
// producer copies NativeConstantUploadPrefix bytes of each bank (or the whole
// bank while a hash is not published yet).
std::atomic<bool> g_quest_lean_publish_prefixes{false};
std::mutex g_quest_lean_prefix_mutex;
std::unordered_map<uint64_t, uint32_t> g_quest_lean_prefixes;  // hash -> upload_constant_bytes
// Bumped (under the mutex) by every publication: a material whose prefixes
// are still unknown re-reads them only when it moved (no mutex per draw).
std::atomic<uint32_t> g_quest_lean_prefix_generation{1};

struct QuestLeanPrefixShader {
  uint32_t upload_constant_bytes = 0;
};

void QuestLeanPublishShaderPrefix(uint64_t hash, uint32_t upload_constant_bytes) {
  std::lock_guard lock(g_quest_lean_prefix_mutex);
  g_quest_lean_prefixes[hash] = upload_constant_bytes;
  g_quest_lean_prefix_generation.fetch_add(1, std::memory_order_release);
}

// The bytes of one bank the producer copies for a shader: exactly the worker's
// NativeConstantUploadPrefix when the prefix is known, else the whole bank.
uint32_t QuestLeanCopyBytes(uint32_t handle, uint64_t hash, uint32_t bank_size, bool& known) {
  if (!handle) {
    known = true;
    return NativeConstantUploadPrefix<QuestLeanPrefixShader>(nullptr, bank_size);
  }
  std::lock_guard lock(g_quest_lean_prefix_mutex);
  const auto found = g_quest_lean_prefixes.find(hash);
  if (found == g_quest_lean_prefixes.end()) {
    known = false;
    return bank_size;
  }
  known = true;
  const QuestLeanPrefixShader shader{found->second};
  return NativeConstantUploadPrefix(&shader, bank_size);
}

uint64_t QuestLeanKeyHash(const std::vector<uint32_t>& key, uint64_t seed) {
  const uint64_t hash = XXH3_64bits_withSeed(key.data(), key.size() * sizeof(uint32_t), seed);
  return hash ? hash : 1;
}

// P3b (mode 2): the same hash of a key held in a stack array (equal words give
// the hash QuestLeanKeyHash gives the equal vector).
uint64_t QuestLeanKeyHashWords(const uint32_t* key, size_t words, uint64_t seed) {
  const uint64_t hash = XXH3_64bits_withSeed(key, words * sizeof(uint32_t), seed);
  return hash ? hash : 1;
}

// std::vector<uint32_t> == the array's words.
inline bool QuestLeanKeyEquals(const std::vector<uint32_t>& key, const uint32_t* words,
                               size_t count) {
  // gta4_quest_title_opt bit 32, producer: the inline compare (same predicate).
  if (g_topt.bits & quest_topt::kL4Cmp) [[unlikely]]
    return TitleOptKeyEquals(key.data(), key.size(), words, count);
  return key.size() == count && std::memcmp(key.data(), words, count * sizeof(uint32_t)) == 0;
}

// The constant dirty groups of NativeConstantDirtyLayout() as element bit masks
// (bit e = 64-byte group e dirty): VS = dirty word 0 MSB-first (64 groups), PS
// = dirty word 1 bits 63..8 MSB-first (56 groups), booleans = dirty word 4 bit
// 56. Equal to BuildDirtyStateDeltaUnchecked's ranges and touched components
// for that layout (static_asserts next to the live capture; audited records
// cross-check it: DeltaXcheck).
struct QuestLeanDirtyRuns {
  uint64_t vertex = 0;
  uint64_t pixel = 0;
  bool booleans = false;
};

inline uint64_t QuestLeanBitReverse64(uint64_t value) {
#if defined(__has_builtin)
#if __has_builtin(__builtin_bitreverse64)
#define QUEST_LEAN_HAS_BITREVERSE64 1
#endif
#endif
#if defined(QUEST_LEAN_HAS_BITREVERSE64)
  return __builtin_bitreverse64(value);
#else
  uint64_t result = 0;
  for (uint32_t bit = 0; bit < 64; ++bit) result |= ((value >> bit) & 1u) << (63 - bit);
  return result;
#endif
}

inline QuestLeanDirtyRuns QuestLeanBuildDirtyRuns(const NativeDirtyWords& words) {
  QuestLeanDirtyRuns runs;
  runs.vertex = QuestLeanBitReverse64(words[0]);
  runs.pixel = QuestLeanBitReverse64(words[1]) & ((uint64_t{1} << 56) - 1);
  runs.booleans = ((words[4] >> 56) & 1u) != 0;
  return runs;
}

// Calls f(first, count) for every run of set bits, ascending (the generic
// builder's coalesced ranges of the sorted dirty elements).
template <typename Function>
void QuestLeanForEachRun(uint64_t bits, Function&& function) {
  while (bits) {
    const uint32_t first = uint32_t(std::countr_zero(bits));
    const uint32_t count = uint32_t(std::countr_one(bits >> first));
    function(first, count);
    if (first + count >= 64) break;
    bits &= ~(((uint64_t{1} << count) - 1) << first);
  }
}

// The generic builder's range set equals the runs of `bits`.
inline bool QuestLeanRunsEqual(uint64_t bits, const DirtyRangeSet& set) {
  size_t index = 0;
  bool equal = true;
  QuestLeanForEachRun(bits, [&](uint32_t first, uint32_t count) {
    if (index >= set.ranges.size() || set.ranges[index].first != first ||
        set.ranges[index].count != count) {
      equal = false;
    }
    ++index;
  });
  return equal && index == set.ranges.size();
}

// `words` guest-order (big-endian) 32-bit words from `source` into
// `destination` in host order; true when any destination word changed (the
// worker's AuthoritativeConstantState::Apply "changed"). Unaligned pointers are
// fine. NEON: 16-byte byte-reverse per lane, OR of the XOR differences.
inline bool QuestLeanSwapCopyChanged(uint8_t* destination, const uint8_t* source, size_t words) {
  size_t word = 0;
  bool changed = false;
#if defined(__aarch64__)
  uint32x4_t differ = vdupq_n_u32(0);
  for (; word + 4 <= words; word += 4) {
    const uint8x16_t host = vrev32q_u8(vld1q_u8(source + word * sizeof(uint32_t)));
    const uint8x16_t current = vld1q_u8(destination + word * sizeof(uint32_t));
    differ = vorrq_u32(differ, vreinterpretq_u32_u8(veorq_u8(host, current)));
    vst1q_u8(destination + word * sizeof(uint32_t), host);
  }
  changed = vmaxvq_u32(differ) != 0;
#endif
  for (; word < words; ++word) {
    uint32_t guest;
    std::memcpy(&guest, source + word * sizeof(uint32_t), sizeof(guest));
    const uint32_t host = __builtin_bswap32(guest);
    uint32_t current;
    std::memcpy(&current, destination + word * sizeof(uint32_t), sizeof(current));
    if (current != host) {
      changed = true;
      std::memcpy(destination + word * sizeof(uint32_t), &host, sizeof(host));
    }
  }
  return changed;
}

// The same copy per 64-byte group of a run of `count` dirty groups starting at group
// `first`: bit (first + i) set when group i's bytes changed. Writes exactly the bytes
// QuestLeanSwapCopyChanged writes (every group in host order), so the bank and the
// "changed" of the bank (mask != 0) are identical; only the granularity of the answer
// differs (one vmaxv per group instead of per run).
inline uint64_t QuestLeanSwapCopyChangedGroups(uint8_t* destination, const uint8_t* source,
                                               uint32_t first, uint32_t count) {
  constexpr size_t kGroupWords = kNativeConstantGroupBytes / sizeof(uint32_t);
  uint64_t mask = 0;
  for (uint32_t group = 0; group < count; ++group) {
    const size_t offset = size_t(group) * kNativeConstantGroupBytes;
    if (QuestLeanSwapCopyChanged(destination + offset, source + offset, kGroupWords) &&
        first + group < 64)
      mask |= uint64_t(1) << (first + group);
  }
  return mask;
}

// gta4_quest_title_opt bit 1 without R7 v2 nd_masks: the answer of QuestLeanSwapCopyChangedGroups at the cost of
// QuestLeanSwapCopyChanged on an unchanged run. One pass writes exactly the same bytes (every 16-byte lane
// byte-reversed and stored, as both functions do); each group's XOR accumulator is kept, the run's OR is reduced once
// (one vmaxv per run, as today), and the per-group reduction runs only for a run that changed. Same mask, same bank,
// same "changed" (mask != 0).
inline uint64_t QuestLeanSwapCopyRunChangedGroups(uint8_t* destination, const uint8_t* source,
                                                  uint32_t first, uint32_t count) {
#if defined(__aarch64__)
  static_assert(kNativeConstantGroupBytes == 64, "four 16-byte lanes per group");
  if (!count) return 0;
  if (first >= 64 || count > 64 - first) [[unlikely]]
    return QuestLeanSwapCopyChangedGroups(destination, source, first, count);
  uint32x4_t group_differ[64];
  uint32x4_t any = vdupq_n_u32(0);
  for (uint32_t group = 0; group < count; ++group) {
    const size_t offset = size_t(group) * kNativeConstantGroupBytes;
    uint32x4_t differ = vdupq_n_u32(0);
    for (size_t lane = 0; lane < kNativeConstantGroupBytes; lane += 16) {
      const uint8x16_t host = vrev32q_u8(vld1q_u8(source + offset + lane));
      const uint8x16_t current = vld1q_u8(destination + offset + lane);
      differ = vorrq_u32(differ, vreinterpretq_u32_u8(veorq_u8(host, current)));
      vst1q_u8(destination + offset + lane, host);
    }
    group_differ[group] = differ;
    any = vorrq_u32(any, differ);
  }
  if (vmaxvq_u32(any) == 0) return 0;  // the run is unchanged
  uint64_t mask = 0;
  for (uint32_t group = 0; group < count; ++group)
    if (vmaxvq_u32(group_differ[group]) != 0) mask |= uint64_t(1) << (first + group);
  return mask;
#else
  return QuestLeanSwapCopyChangedGroups(destination, source, first, count);
#endif
}

// The recorder asks the lean producer for the per-group masks (census E6-V2, the E9 run
// probe with an A key) by a non-zero value here (nd_masks.inc NdMasksWant); the producer
// latches it once per live frame (QuestLeanBeginLiveFrame). 0: the old bool copy.
std::atomic<uint32_t> g_quest_nd_masks_wanted{0};

// Per lean record (arena side array, mode 2): the groups the constant apply found
// dirty (dirty_runs) and the ones whose bytes changed, VS and PS; flags = NdCmd
// kMasksValid / kBoolChanged / kBoolDirty (0 when the producer did not compute them).
struct QuestLeanNdMasks {
  uint64_t vs_dirty, vs_changed, ps_dirty, ps_changed;
  uint32_t flags;
  uint32_t pad;
};

// P3b stream-set key (mode 2): {stream clock, Set* bindings hash (2 words),
// slot mask | indexed << 31}, then per nonzero slot (17 streams, IB) {handle,
// raw header flags / data / size words, compact per-handle epoch}. The bindings
// hash is content-addressed (equal bindings, equal hash, so a set drawn A-B-A
// is found again); a hit compares the node's copy of the bindings themselves
// (QuestLeanProducer::LiveStreamNode::bindings).
constexpr uint32_t kQuestLeanStreamKeyHeaderWords = 4;
constexpr uint32_t kQuestLeanStreamKeySlotWords = 5;
constexpr uint32_t kQuestLeanStreamKeyMaxWords =
    kQuestLeanStreamKeyHeaderWords + (kVertexStreamCount + 1) * kQuestLeanStreamKeySlotWords;
// The Set* bindings packed: {buffer, offset, stride, stride_words} per stream,
// then the IB handle (what a stream set copies from the view).
constexpr uint32_t kQuestLeanBindingWords = kVertexStreamCount * 4 + 1;
// Texture-set lookup cache in front of the intern table (mode 2): direct-mapped
// by key hash.
constexpr size_t kQuestLeanTexsetCacheEntries = 2048;

// P3 (mode 2): the table's most recently used object when its key is the one
// just built (no hash, no probe: the common draw-to-draw repeat), else the
// table's Find (hash returned for a miss's stamp). Same result as Find: equal
// keys give equal hashes, superseded objects are never returned.
template <typename T, typename Table>
T* QuestLeanFindMru(T* mru, const Table& table, const std::vector<uint32_t>& key, uint64_t seed,
                    uint64_t& hash) {
  if (mru && !mru->superseded && mru->key == key) {
    hash = mru->hash;
    return mru;
  }
  hash = QuestLeanKeyHash(key, seed);
  return table.Find(hash, key);
}

// QuestLeanFindMru for a key built in a stack array (no vector).
template <typename T, typename Table>
T* QuestLeanFindMruWords(T* mru, const Table& table, const uint32_t* key, size_t words,
                         uint64_t seed, uint64_t& hash) {
  if (mru && !mru->superseded && QuestLeanKeyEquals(mru->key, key, words)) {
    hash = mru->hash;
    return mru;
  }
  hash = QuestLeanKeyHashWords(key, words, seed);
  return table.Find(hash, key, words);
}

void QuestLeanPushWide(std::vector<uint32_t>& key, uint64_t value) {
  key.push_back(uint32_t(value));
  key.push_back(uint32_t(value >> 32));
}

// Open addressing (linear probing, load <= 1/2) over interned objects owned by
// the table. Objects are immutable once inserted, except for the producer-only
// bookkeeping (last_frame, superseded). Eviction rebuilds the slots.
template <typename T>
class QuestLeanInternTable {
 public:
  explicit QuestLeanInternTable(size_t capacity)
      : capacity_(capacity), slots_(std::bit_ceil(capacity * 2)) {
    objects_.reserve(capacity);
  }
  T* Find(uint64_t hash, const std::vector<uint32_t>& key) const {
    const size_t mask = slots_.size() - 1;
    for (size_t index = size_t(hash) & mask;; index = (index + 1) & mask) {
      const Slot& slot = slots_[index];
      if (!slot.object) return nullptr;
      if (slot.hash == hash && !slot.object->superseded && slot.object->key == key)
        return slot.object;
    }
  }
  // The same lookup for a key held in an array.
  T* Find(uint64_t hash, const uint32_t* key, size_t words) const {
    const size_t mask = slots_.size() - 1;
    for (size_t index = size_t(hash) & mask;; index = (index + 1) & mask) {
      const Slot& slot = slots_[index];
      if (!slot.object) return nullptr;
      if (slot.hash == hash && !slot.object->superseded &&
          QuestLeanKeyEquals(slot.object->key, key, words)) {
        return slot.object;
      }
    }
  }
  // Null when the table is full.
  T* Insert(std::unique_ptr<T> object) {
    if (objects_.size() >= capacity_) return nullptr;
    T* raw = object.get();
    Place(raw);
    objects_.push_back(std::move(object));
    return raw;
  }
  // In place (no allocation); the slots are rebuilt only when something went.
  template <typename Predicate>
  size_t EvictIf(Predicate&& evict) {
    const auto kept_end = std::remove_if(
        objects_.begin(), objects_.end(),
        [&evict](const std::unique_ptr<T>& object) { return evict(*object); });
    const size_t evicted = size_t(objects_.end() - kept_end);
    if (!evicted) return 0;
    objects_.erase(kept_end, objects_.end());
    std::fill(slots_.begin(), slots_.end(), Slot{});
    for (const std::unique_ptr<T>& object : objects_) Place(object.get());
    return evicted;
  }
  size_t size() const { return objects_.size(); }
  size_t capacity() const { return capacity_; }

 private:
  struct Slot {
    uint64_t hash = 0;
    T* object = nullptr;
  };
  void Place(T* object) {
    const size_t mask = slots_.size() - 1;
    for (size_t index = size_t(object->hash) & mask;; index = (index + 1) & mask) {
      if (!slots_[index].object) {
        slots_[index] = {object->hash, object};
        return;
      }
    }
  }
  size_t capacity_;
  std::vector<Slot> slots_;
  std::vector<std::unique_ptr<T>> objects_;
};

// One lean frame's objects (the frame-keyed stream sets): cleared when its
// arena slot opens again (the worker processed the frame), objects recycled
// (their key vectors keep their capacity), only the used slots are cleared.
template <typename T>
class QuestLeanFrameTable {
 public:
  explicit QuestLeanFrameTable(size_t capacity)
      : capacity_(capacity), slots_(std::bit_ceil(capacity * 2)) {
    positions_.reserve(capacity);
  }
  T* Find(uint64_t hash, const std::vector<uint32_t>& key) const {
    const size_t mask = slots_.size() - 1;
    for (size_t index = size_t(hash) & mask;; index = (index + 1) & mask) {
      const Slot& slot = slots_[index];
      if (!slot.object) return nullptr;
      if (slot.hash == hash && slot.object->key == key) return slot.object;
    }
  }
  // The next (recycled) object, every field to be overwritten by the caller,
  // then Commit()ed; null when the table is full.
  T* Acquire() {
    if (used_ >= capacity_) return nullptr;
    if (used_ == objects_.size()) objects_.push_back(std::make_unique<T>());
    return objects_[used_].get();
  }
  void Commit(T* object) {
    const size_t mask = slots_.size() - 1;
    for (size_t index = size_t(object->hash) & mask;; index = (index + 1) & mask) {
      if (!slots_[index].object) {
        slots_[index] = {object->hash, object};
        positions_.push_back(uint32_t(index));
        break;
      }
    }
    ++used_;
  }
  void Clear() {
    for (const uint32_t position : positions_) slots_[position] = Slot{};
    positions_.clear();
    used_ = 0;
  }
  size_t size() const { return used_; }

 private:
  struct Slot {
    uint64_t hash = 0;
    T* object = nullptr;
  };
  size_t capacity_;
  size_t used_ = 0;
  std::vector<Slot> slots_;
  std::vector<uint32_t> positions_;
  std::vector<std::unique_ptr<T>> objects_;
};

// P3b (mode 2): one lean frame's stream sets (QuestLeanLiveSetTable) -- moved to quest/lean/live_set_table.h (S4
// Y3: node arena behind gta4_quest_t4 bit 1; host test quest/cpu/tests/t4_cuts_tests.cpp).
using quest_live_set::QuestLeanLiveSetTable;

}  // namespace

// ---------------------------------------------------------------------------
// Structures (the producer constant ring is P3)
// ---------------------------------------------------------------------------

struct Gta4NativeGraphicsSystem::QuestLeanInterned {
  uint64_t hash = 0;
  QuestLeanId id = 0;          // monotonic for the process, never reused
  uint32_t first_frame = 0;    // the lean frame that interned it (cross-frame hits)
  uint32_t last_frame = 0;     // producer only (LRU)
  bool superseded = false;     // producer only (replaced after a failed hit validation)
  std::vector<uint32_t> key;   // the exact key words
};

struct Gta4NativeGraphicsSystem::QuestLeanTargets : QuestLeanInterned {
  // RT0-3, DS as the lean side read them from the register file (the draw's
  // captured targets, and its pipeline_state's: SnapshotPipeline(draw)).
  std::array<SurfaceDescriptor, kRenderTargetCount + 1> descriptors{};
  uint32_t active_color_mask = 0;
  // The mirror's Set* DS trace words (pipeline_state keeps them for draws).
  uint32_t depth_stencil_trace_wrapper = 0;
  uint32_t depth_stencil_trace_caller = 0;
};

struct Gta4NativeGraphicsSystem::QuestLeanFixed : QuestLeanInterned {
  NativeFixedFunctionState state{};  // decoded, after the worker's depth-clamp edit
  uint64_t state_hash = 0;           // HashNativeFixedFunctionState(state)
  uint64_t captured_hash = 0;        // of the decoded state, before the edit
  uint64_t recorded_hash = 0;        // HashFixedFunctionState(state)
  uint64_t memo_signature = 0;       // NativePipelineMemoState(state) hash, never 0
};

struct Gta4NativeGraphicsSystem::QuestLeanMaterial : QuestLeanInterned {
  uint32_t vertex_shader = 0;
  uint32_t pixel_shader = 0;
  uint32_t declaration = 0;
  // What the worker resolves the declaration handle to (the mirror's object:
  // content hash, maximum stream, elements).
  std::shared_ptr<const NativeVertexDeclaration> declaration_resource;
  std::array<uint32_t, kVertexStreamCount> strides{};
  std::array<uint32_t, kVertexStreamCount> stride_words{};
  uint64_t vertex_hash = 0;  // producer shader metadata
  uint64_t pixel_hash = 0;
  uint32_t used_texture_mask = 0;
  uint32_t vertex_texture_mask = 0;
  // Producer only: bytes of each bank a draw copies (>= the upload prefix).
  uint32_t vertex_copy_bytes = 0;
  uint32_t pixel_copy_bytes = 0;
  bool prefixes_known = false;
  uint32_t prefix_generation = 0;  // g_quest_lean_prefix_generation at the last read
};

struct Gta4NativeGraphicsSystem::QuestLeanTextureSet : QuestLeanInterned {
  struct Stage {
    uint32_t stage = 0;
    uint32_t state_handle = 0;  // the Set* stream's (mirror)
    uint32_t guest_handle = 0;  // the register file's
    std::array<uint32_t, 6> fetch{};
    uint32_t handle = 0;        // the captured resource's identity
    uint64_t generation = 0;
    uint32_t packed_source = 0;        // a packed alias's depth source handle
    uint32_t packed_source_epoch = 0;  // ... and its per-handle epoch (hit validation)
    uint64_t packed_generation = 0;
    // P3 (mode 2): the captured resource (identity only: never dereferenced
    // without a successful weak lock in the current pin frame, or the pin of
    // its own capture) and a weak reference for the re-pin of later hits.
    const NativeTextureResource* resource = nullptr;
    std::weak_ptr<const NativeTextureResource> weak;
  };
  uint32_t used_mask = 0;
  std::vector<Stage> stages;  // used stages, ascending
  // P3 (mode 2), producer only: the pin frame whose resources hold every
  // stage (0: none), the producer protection epoch its generations were
  // published to, and transient (an uncacheable / null capture: never interned).
  uint64_t pin_serial = 0;
  uint32_t protection_epoch = 0;
  bool transient = false;
  // P3b (mode 2): some stage is a packed alias (the hit revalidates its
  // source); its packed_source_epoch values are compact-table epochs.
  bool has_packed = false;
};

struct Gta4NativeGraphicsSystem::QuestLeanStreamSet : QuestLeanInterned {
  struct Stream {
    uint32_t state_handle = 0;  // the Set* binding (mirror)
    uint32_t offset = 0;
    uint32_t stride = 0;
    uint32_t stride_words = 0;
    uint32_t handle = 0;        // the captured buffer's identity
    uint64_t generation = 0;
    uint64_t content_hash = 0;
    // P3 (mode 2): as QuestLeanTextureSet::Stage.
    const NativeBufferResource* resource = nullptr;
    std::weak_ptr<const NativeBufferResource> weak;
  };
  std::array<Stream, kVertexStreamCount> streams{};
  uint32_t index_state_handle = 0;
  uint32_t index_handle = 0;
  uint64_t index_generation = 0;
  uint64_t index_content_hash = 0;
  // P3 (mode 2): the index buffer resource, the set's pin frame serial, and
  // volatile (a guest-locked or null capture, or the clean fast path off: the
  // old path would capture again, so the set is never reused).
  const NativeBufferResource* index_resource = nullptr;
  std::weak_ptr<const NativeBufferResource> index_weak;
  uint64_t pin_serial = 0;
  bool volatile_set = false;
  // gta4_quest_r112 bit 16; never in weak mode: `streams` holds only the compact_present slots
  // (resource part and Set* part); every reader goes through QuestLeanStreamAt, which takes the Set*
  // part of any slot from compact_bindings (the node's packed bindings: the words the full write
  // copied from the view) and reads an absent slot as the full write left it.
  bool compact = false;
  uint32_t compact_present = 0;
  const uint32_t* compact_bindings = nullptr;
};

// One stream of a set as the full write left it (compact or not).
template <typename Set>
quest_r112::StreamValues QuestLeanStreamAt(const Set& set, uint32_t stream) {
  quest_r112::StreamValues v;
  if (!set.compact || (set.compact_present & (uint32_t{1} << stream))) {
    const auto& x = set.streams[stream];
    v = {x.state_handle, x.offset, x.stride, x.stride_words, x.handle, x.generation, x.content_hash, x.resource};
    if (!set.compact) return v;
  }
  return quest_r112::CompactStream(set.compact_bindings, set.compact_present, stream, v);
}

struct Gta4NativeGraphicsSystem::QuestLeanLighting : QuestLeanInterned {
  LightingContext lighting{};
  uint32_t light_trace_id = 0;
  uint32_t light_trace_technique = 0;
  uint32_t light_trace_mode = 0;
};

// One draw: 128 bytes, no initializers (arena storage is never zeroed). No
// alignas on the type (an over-aligned array new needs C++17 aligned
// allocation, which old Apple deployment targets reject): the arena aligns
// its storage to 64 bytes instead.
struct Gta4NativeGraphicsSystem::QuestLeanDraw {
  const QuestLeanTargets* targets;
  const QuestLeanFixed* fixed;
  const QuestLeanMaterial* material;
  const QuestLeanTextureSet* texset;
  const QuestLeanStreamSet* streams;
  const QuestLeanLighting* lighting;
  uint64_t wide_arg;              // draw_id (indexed) / depth_bias_bits (non-indexed)
  std::array<uint32_t, 9> args;   // the canonical draw arguments after the device
  uint32_t device;
  uint32_t render_phase_object;
  uint32_t vertex_constants;      // byte offsets into the arena's constant shadow
  uint32_t pixel_constants;
  uint16_t vertex_constant_bytes;
  uint16_t pixel_constant_bytes;
  uint32_t vertex_booleans;
  uint32_t pixel_booleans;
  uint32_t info;                  // bits 0-5 table hits, 6 texset cross-frame, 8-9 slot, 16-31 frame
  uint16_t dirty_components;      // after the constant apply (changed banks)
  uint8_t type;                   // CommandType
  uint8_t phase_flags;            // render phase (low 4 bits), flags (high 4)
};

struct Gta4NativeGraphicsSystem::QuestLeanArena {
  std::unique_ptr<uint8_t[]> draw_storage;  // kQuestLeanArenaDraws records + 64 B alignment slack
  QuestLeanDraw* draws = nullptr;           // 64-byte aligned, inside draw_storage
  std::unique_ptr<uint8_t[]> constants;     // kQuestLeanArenaConstantBytes, host order
  uint32_t draw_count = 0;
  uint32_t constant_bytes = 0;
  uint32_t frame = 0;  // lean frame using the slot (0 = never)
  // P3 (mode 2) side arrays, per record (allocated at the first live frame of
  // the slot, fixed size: never reallocated while the worker reads them).
  // pending_offset: producer_pending_state_.size() right after the draw's own
  // state sync, an offset into its carrier's pending_state (the worker applies
  // [applied, offset) before expanding the record). ring_hash: XXH3 of the
  // VS / PS ring copies (gta4_native_worker_constant_ring_validate; else 0).
  // audit: the old capture of an audited record (info bit 7), taken over and
  // destroyed by the worker (leftovers reset when the slot opens again).
  std::unique_ptr<uint32_t[]> pending_offset;
  std::unique_ptr<uint64_t[]> ring_hash;  // 2 per record
  std::unique_ptr<NativeCommandPool<NativeCommand>::Owner[]> audit;
  // pin_serial: compare mode (info bit 12) only, the producer pin frame open
  // when the record's capture began (its pins went into it or later ones):
  // the expansion's quest_pin_serial (QuestReleaseFramePins lifetime check).
  std::unique_ptr<uint64_t[]> pin_serial;
  // The NdCmd masks per record, allocated (never freed) at the open of the slot's first
  // live frame that wanted them (QuestLeanBeginLiveFrame); null until then.
  std::unique_ptr<QuestLeanNdMasks[]> nd_masks;
  // SDC SR1 (gta4_quest_sdc bit 1024): per record, the static item id (0: none); allocated on first use.
  std::unique_ptr<uint64_t[]> sdc_item;
  bool live = false;  // the frame using the slot captured live (mode 2)
  // gta4_quest_title_opt bit 1, quest/cpu/title_opt.inc: this live frame's constant-copy log (the producer's
  // entries, replayed by the worker), each record's log end (the worker replays up to it before the expansion), and
  // whether the frame logs (latched at the slot's live open; false at every open).
  std::unique_ptr<quest_topt::Log> topt_log;
  std::unique_ptr<uint32_t[]> topt_log_end;
  bool topt_on = false;
};

// The ring of 4 frame arenas. Process lifetime (allocated at first use, never
// freed: the worker may read a slot until it reported that frame done).
Gta4NativeGraphicsSystem::QuestLeanArena* Gta4NativeGraphicsSystem::QuestLeanArenas() {
  static std::array<QuestLeanArena, kQuestLeanArenaSlots> arenas;
  return arenas.data();
}

// The producer's model of one device's NativeDeviceConstantState.
struct Gta4NativeGraphicsSystem::QuestLeanConstantShadow {
  enum State : uint8_t {
    kUnknown,        // the worker may hold anything (enabled after the device was in use)
    kUninitialized,  // the worker's bank is not initialized (device reset seen / boot)
    kKnown,          // equal to the worker's bank
  };
  std::array<uint8_t, kVertexConstantsSize> vertex{};  // host order
  std::array<uint8_t, kPixelConstantsSize> pixel{};
  std::array<uint32_t, 2> booleans{};
  State vertex_state = kUninitialized;
  State pixel_state = kUninitialized;
  State booleans_state = kUninitialized;
  uint32_t vertex_serial = 1;  // bumped whenever the bank's bytes change
  uint32_t pixel_serial = 1;
  // The arena frame's last copy of each bank (dedupe).
  uint32_t copy_frame = 0;
  uint32_t vertex_copy_serial = 0, vertex_copy_offset = 0, vertex_copy_bytes = 0;
  uint32_t pixel_copy_serial = 0, pixel_copy_offset = 0, pixel_copy_bytes = 0;
  // P3 (mode 2, gta4_native_worker_constant_ring_validate): XXH3 of each copy.
  uint64_t vertex_copy_hash = 0, pixel_copy_hash = 0;
  // gta4_quest_title_opt bit 1: the worker mirror pair of these banks (0: none yet), the resync generation each
  // bank (VS, PS) was last logged whole under, and the 64-byte groups that may differ from the bank's mirror
  // (marked at every bank write while the bit is latched). Untouched with the bit off; a device reset (=
  // QuestLeanConstantShadow{}) starts a new pair.
  uint32_t topt_id = 0;
  std::array<uint32_t, 2> topt_gen{};
  std::array<uint64_t, 2> topt_dirty{};
};

// The producer's mirror of the worker's Set* state, declaration table, phase
// stack and constant banks (see the header comment).
struct Gta4NativeGraphicsSystem::QuestLeanView {
  uint32_t pixel_shader = 0;
  uint32_t vertex_shader = 0;
  uint32_t declaration = 0;
  std::shared_ptr<const NativeVertexDeclaration> declaration_resource;
  bool declaration_resolved = true;  // false: the table did not know the handle (late enable)
  std::array<uint32_t, kTextureStageCount> textures{};
  std::array<NativePipelineState::VertexStream, kVertexStreamCount> streams{};
  uint32_t index_buffer = 0;
  // pipeline_state_.render_targets / depth_stencil (+ trace words). A draw's
  // snapshot replaces RT/DS with the captured ones; the trace words stay.
  std::array<SurfaceDescriptor, kRenderTargetCount> render_targets{};
  SurfaceDescriptor depth_stencil{};
  uint32_t depth_stencil_trace_wrapper = 0;
  uint32_t depth_stencil_trace_caller = 0;
  uint64_t known = 0;  // quest_lean slot bits
  std::unordered_map<uint32_t, std::shared_ptr<const NativeVertexDeclaration>> declarations;
  bool declarations_complete = false;
  uint64_t declaration_generation = 0;
  std::vector<std::pair<RenderPhase, uint32_t>> phases;
  bool phases_known = false;
  std::unordered_map<uint32_t, QuestLeanConstantShadow> constants;  // by device
  bool constants_complete = false;
  // Bumped whenever streams / index_buffer may have changed (the live capture
  // then compares them with its copy, QuestLeanProducer view_bindings).
  uint32_t streams_rev = 0;

  // The worker's pipeline_state_ = {} (DeviceCreated mode != 2, DeviceDestroyed).
  void ResetPipeline() {
    pixel_shader = vertex_shader = declaration = 0;
    declaration_resource = nullptr;
    declaration_resolved = true;
    textures.fill(0);
    streams.fill({});
    index_buffer = 0;
    ++streams_rev;
    render_targets.fill({});
    depth_stencil = {};
    depth_stencil_trace_wrapper = depth_stencil_trace_caller = 0;
    known = kQuestLeanViewAll;
  }
};

struct Gta4NativeGraphicsSystem::QuestLeanProducer {
  QuestLeanView view;
  QuestLeanInternTable<QuestLeanTargets> targets{kQuestLeanTableCapacity[kQuestLeanTableTargets]};
  QuestLeanInternTable<QuestLeanFixed> fixed{kQuestLeanTableCapacity[kQuestLeanTableFixed]};
  QuestLeanInternTable<QuestLeanMaterial> materials{
      kQuestLeanTableCapacity[kQuestLeanTableMaterial]};
  QuestLeanInternTable<QuestLeanTextureSet> texsets{kQuestLeanTableCapacity[kQuestLeanTableTexset]};
  // Frame-keyed: one table per arena slot, cleared when the slot opens.
  std::array<QuestLeanFrameTable<QuestLeanStreamSet>, kQuestLeanArenaSlots> streamsets{
      QuestLeanFrameTable<QuestLeanStreamSet>(kQuestLeanTableCapacity[kQuestLeanTableStreams]),
      QuestLeanFrameTable<QuestLeanStreamSet>(kQuestLeanTableCapacity[kQuestLeanTableStreams]),
      QuestLeanFrameTable<QuestLeanStreamSet>(kQuestLeanTableCapacity[kQuestLeanTableStreams]),
      QuestLeanFrameTable<QuestLeanStreamSet>(kQuestLeanTableCapacity[kQuestLeanTableStreams])};
  static_assert(kQuestLeanArenaSlots == 4);
  QuestLeanInternTable<QuestLeanLighting> lightings{
      kQuestLeanTableCapacity[kQuestLeanTableLighting]};
  uint32_t frame = 0;        // the lean frame being captured (0: none)
  uint32_t last_closed = 0;  // the last frame stamped on a Present
  uint32_t arena_slot = 0;
  bool frame_active = false;
  std::vector<uint32_t> key;  // scratch
  std::array<uint64_t, kQuestLeanBuildCountCount> counts{};
  // --- P3 (gta4_quest_lean 2) ---
  bool complete = false;  // armed at the first title command (complete register-file mirror)
  bool live = false;      // this frame captures live (mode 2, arena + ring fence passed)
  // Latched at the frame's begin. audit_every: gta4_quest_lean_audit (0 off);
  // every audit_every-th record is audited (audit_phase runs across frames,
  // so the cost is spread evenly instead of one heavy frame in N).
  bool audit_frame = false;
  uint32_t audit_every = 0;
  uint32_t audit_phase = 0;
  // MRU of the four always-hit tables (the key compared before any hash;
  // cleared whenever a table may free objects).
  QuestLeanTargets* mru_targets = nullptr;
  QuestLeanFixed* mru_fixed = nullptr;
  QuestLeanMaterial* mru_material = nullptr;
  QuestLeanLighting* mru_lighting = nullptr;
  QuestLeanTextureSet* mru_texset = nullptr;  // P3b: interned only (never transient)
  // P3b: {key hash, interned set} by hash (mode 2, in front of texsets.Find):
  // an entry is used only when the set's own key equals the draw's and it is
  // not superseded; emptied whenever the texset eviction freed a set.
  std::array<std::pair<uint64_t, QuestLeanTextureSet*>, kQuestLeanTexsetCacheEntries>
      texset_cache{};
  void ClearMru() {
    mru_targets = nullptr;
    mru_fixed = nullptr;
    mru_material = nullptr;
    mru_lighting = nullptr;
    mru_texset = nullptr;
  }
  // P3b: the raw register inputs mru_targets was found for (5 x {handle, guest
  // words 0/24/28/36/40}, the 2 DS trace words): CaptureSurfaceDescriptor is a
  // pure function of them, so equal inputs give mru_targets' key.
  static constexpr size_t kTargetRawWords = (kRenderTargetCount + 1) * 6 + 2;
  std::array<uint32_t, kTargetRawWords> mru_targets_raw{};
  bool mru_targets_raw_valid = false;

  // --- P3b stream sets (mode 2) ---
  // A frame's set, its POD key inline (QuestLeanLiveSetTable).
  // The probe's fields first (Find reads hash, words, dead, key), then the
  // bindings a hit compares, then the set.
  struct LiveStreamNode {
    // gta4_quest_t4 bit 16: right before the probe's fields (a hit reads them with the key), the id of `bindings`
    // (view_bind_id at the build, 0: none) and copies of set.pin_serial / set.volatile_set (volatile_copy below, in
    // the old padding). Written at the build only while gta4_quest_t4 is not 0 and read only then. A frame-table
    // node is found only in the lean frame that built it, under the same latch; an X node (gta4_quest_xf,
    // XfStreamNode) is found in later frames too, possibly across a gta4_quest_t4
    // change: its bind_id then is stale but never wrong, since bindings ids are never reused (BindIdCache hands out
    // increasing ids and Flush does not reset them) and a t4 latch change drops view_bind_id (0: the full
    // compare). Placed in front, so the span Find reads (hash .. key end) keeps its old length with the bits 0.
    uint64_t bind_id = 0;
    uint64_t pin_serial_copy = 0;
    uint64_t hash = 0;
    uint32_t words = 0;
    bool dead = false;       // superseded by a rebuild (another pin frame / weak mode)
    bool weak_mode = false;  // built with weak references (compare_refs: the worker locks them)
    bool volatile_copy = false;  // see bind_id
    std::array<uint32_t, kQuestLeanStreamKeyMaxWords> key{};
    std::array<uint32_t, kQuestLeanBindingWords> bindings{};  // packed (kQuestLeanBindingWords)
    QuestLeanStreamSet set;
  };
  // S4 X (gta4_quest_xf, quest/cpu/xf_cuts.inc): a stream-set node of the cross-frame X table
  // (quest_xf::SetTable, allocated at the first latched frame, never freed while the producer lives): the frame
  // table's node and its X part (owners, member copies, the last touch). Under the latch it replaces the frame
  // table (which keeps only volatile keys and the overflow of a full X table).
  struct XfStreamNode : LiveStreamNode {
    QuestXfTouchDraw::Ext xf;
    // Owners still here (the producer goes without QuestXfDrain): their X holds go before the references.
    ~XfStreamNode() {
      for (uint32_t k = 0; k < xf.members; ++k)
        if (xf.owner[k]) XfUnhold(*xf.owner[k]);
    }
  };
  std::unique_ptr<quest_xf::SetTable<XfStreamNode>> xf_sets;
  quest_xf::Clock xf_clock;
  std::unique_ptr<QuestXfTouchDraw> xf_draw;  // scratch of a touch / check (allocated with xf_sets)
  std::array<QuestLeanLiveSetTable<LiveStreamNode>, kQuestLeanArenaSlots> live_streamsets{
      QuestLeanLiveSetTable<LiveStreamNode>(kQuestLeanArenaDraws),
      QuestLeanLiveSetTable<LiveStreamNode>(kQuestLeanArenaDraws),
      QuestLeanLiveSetTable<LiveStreamNode>(kQuestLeanArenaDraws),
      QuestLeanLiveSetTable<LiveStreamNode>(kQuestLeanArenaDraws)};
  // The stream clock: a new value whenever any input every stream-set key
  // folds in globally changes (lean frame, epoch session / buffer resets, the
  // validate-once clock, the buffer cache epoch, the volatile switch).
  uint32_t stream_clock = 0;
  bool clock_valid = false;
  bool clock_volatile = false;
  uint32_t clock_frame = 0, clock_event_frame = 0;
  uint64_t clock_session = 0, clock_buffer_resets = 0, clock_cache_epoch = 0;
  // view.streams + index_buffer packed (kQuestLeanBindingWords) and their
  // content hash: refreshed when view.streams_rev moved and the content
  // differs from this copy (a content address, not a change counter).
  uint32_t view_streams_rev = ~0u;
  bool view_bindings_valid = false;
  uint64_t view_bindings_hash = 0;
  std::array<uint32_t, kQuestLeanBindingWords> view_bindings{};
  // gta4_quest_t4 bit 16, quest/cpu/t4_cuts.inc: the id of view_bindings (0: none, always with the bit off) and its
  // BindIdCache slot; the cache (allocated on the first use). Equal ids => equal
  // bindings: a set hit compares 8 bytes in the node's first line instead of 276 (else today's compare).
  uint64_t view_bind_id = 0;
  uint32_t view_bind_slot = 0;
  std::unique_ptr<quest_t4::BindIdCache<kQuestLeanBindingWords, 256>> t4_bind_ids;
  // The device whose shadow `shadow` is (view.constants nodes are never
  // erased: the pointer stays valid for the producer's lifetime).
  uint32_t shadow_device = 0;
  QuestLeanConstantShadow* shadow = nullptr;
  bool ring_validate = false;
  bool nd_masks = false;  // This live frame records QuestLeanNdMasks (latched)
  bool streams_hit_ok = false;  // gta4_native_buffer_validation_per_frame (old slot fast path)
  uint32_t flush_every = 32;
  // The frame's producer ring segment: mapping of the ring buffer, the
  // segment's absolute byte offset in it, its size, the bytes used.
  uint8_t* ring_mapping = nullptr;
  uint64_t ring_segment_offset = 0;
  uint64_t ring_segment_bytes = 0;
  uint64_t ring_cursor = 0;
  bool frame_ring_full = false;
  // The lean frame that last wrote each ring segment (0: none): the fence.
  std::array<uint32_t, kQuestLeanRingSegments> ring_seg_frame{};
  // Texture sets not interned (transient), owned per arena slot until the
  // slot opens again (the worker processed the frame's records).
  std::array<std::vector<std::unique_ptr<QuestLeanTextureSet>>, kQuestLeanArenaSlots>
      transient_texsets;
  std::array<uint64_t, kQuestLean3CountCount> counts3{};
  uint64_t frame_ring_bytes = 0;
  uint32_t refused = 0;  // the last logged refusal mask
};

struct Gta4NativeGraphicsSystem::QuestLeanWorker {
  static constexpr size_t kParts = 9;
  struct Counts {
    uint64_t frames = 0, checked = 0, matched = 0, mismatched = 0, keepdrop = 0,
             both_dropped = 0, on_hit = 0;
    // Digest comparisons (both sides kept), and how many of them rode on a hit
    // of each table (a miss copies the old capture: O1 proves a key on hits
    // only); texset hits on an object interned in an earlier frame.
    uint64_t compared = 0, texset_cross_frame = 0;
    std::array<uint64_t, kQuestLeanTableCount> hit_checked{};
    // Records vs checks per closed lean frame (the count rides on its Present).
    uint64_t closed_frames = 0, records = 0, lost = 0, extra = 0;
    std::array<uint64_t, kParts> parts{};
  };
  Counts window, session;
  // O1 checks of the lean frame in flight in each arena slot (frame & 0xFFFF,
  // as the record's info names it; kNoFrame: none).
  static constexpr uint32_t kNoFrame = 0xFFFFFFFFu;
  std::array<uint32_t, kQuestLeanArenaSlots> slot_frame{kNoFrame, kNoFrame, kNoFrame, kNoFrame};
  std::array<uint64_t, kQuestLeanArenaSlots> slot_checked{};
  uint32_t lost_logged = 0;
  std::array<uint32_t, kParts> logged{};
  uint32_t keepdrop_logged = 0;
  uint64_t window_begin = 0;  // host ticks
  bool published = false;
  // P3 (gta4_quest_lean 2): the worker expansion and its.
  std::array<uint64_t, kQuestLean3WCountCount> live{}, live_session{};
  std::array<uint32_t, kParts> live_logged{};
  uint32_t live_xcheck_logged = 0;
  uint32_t live_other_logged = 0;
  // Session sums of the producer's "lean3:" counters and of the recorder /
  // frame-clear gates (verdict3 fails on any of them).
  std::array<uint64_t, kQuestLean3CountCount> producer_session{};
  uint64_t ring_mismatch_session = 0, ring_checked_session = 0;
  uint64_t ring_late_session = 0, ring_late_checked_session = 0;
  uint64_t old_bank_checked_session = 0, old_bank_mismatch_session = 0;
  std::array<uint64_t, 4> o7_session{};
  // R7 v2 (QuestLeanExpandRecord, NdCmd masks): frame << 32 | record the next expansion
  // must be for its "changed" masks to be relative to the previous queued lean command.
  uint64_t nd_masks_next = UINT64_MAX;
};

namespace {
// CanonicalDrawDigestParts order; and the table whose memo each part trusts
// on a hit (-1: none), for the "on-hit" classification.
constexpr std::array<const char*, 9> kQuestLeanPartNames{
    "args", "fixed", "phase", "targets", "textures", "streams", "constants", "lighting", "hints"};
constexpr std::array<int, 9> kQuestLeanPartTable{
    -1, kQuestLeanTableFixed, kQuestLeanTableLighting, kQuestLeanTableTargets,
    kQuestLeanTableTexset, kQuestLeanTableStreams, kQuestLeanTableMaterial,
    kQuestLeanTableLighting, kQuestLeanTableMaterial};
}  // namespace

// ---------------------------------------------------------------------------
// Producer: the register-file mirror (command_capture_mutex_)
// ---------------------------------------------------------------------------

// At the first title command: armed from the start when the cvar is set at
// launch, so the mirror follows the worker from its initial state (complete).
void Gta4NativeGraphicsSystem::QuestLeanArmCheck() {
  quest_lean_arm_checked_ = true;
  if (!REXCVAR_GET(gta4_quest_lean) || quest_lean_producer_) return;
  auto producer = std::make_shared<QuestLeanProducer>();
  QuestLeanView& view = producer->view;
  view.known = kQuestLeanViewAll;  // pipeline_state_ starts value-initialized
  view.declarations_complete = true;
  view.phases_known = true;
  view.constants_complete = true;
  producer->complete = true;  // P3: mode 2 needs the complete mirror
  quest_lean_producer_ = std::move(producer);
  QuestLeanLog("lean: armed at the first title command (complete register-file mirror)");
}

// A Set* the producer forwards to the worker (CoalesceStateCommand, or a
// full-path Set* command): what ApplyStateCommandBytes will store.
void Gta4NativeGraphicsSystem::QuestLeanViewNoteSet(CommandType type, const void* command) {
  QuestLeanProducer& producer = *quest_lean_producer_;
  QuestLeanView& view = producer.view;
  ++producer.counts[kQuestLeanBuildViewNotes];
  switch (type) {
    case CommandType::kSetPixelShader:
    case CommandType::kSetVertexShader: {
      SetShaderCommand shader;
      std::memcpy(&shader, command, sizeof(shader));
      if (type == CommandType::kSetPixelShader) {
        view.pixel_shader = shader.shader;
        view.known |= QuestLeanSlotBit(quest_lean::kSlotPixelShader);
      } else {
        view.vertex_shader = shader.shader;
        view.known |= QuestLeanSlotBit(quest_lean::kSlotVertexShader);
      }
      break;
    }
    case CommandType::kSetVertexDeclaration: {
      SetVertexDeclarationCommand declaration;
      std::memcpy(&declaration, command, sizeof(declaration));
      view.declaration = declaration.declaration;
      // The worker resolves the handle in its table right when it applies the Set.
      const auto found = view.declarations.find(declaration.declaration);
      if (found != view.declarations.end()) {
        view.declaration_resource = found->second;
        view.declaration_resolved = true;
      } else {
        view.declaration_resource = nullptr;
        view.declaration_resolved = view.declarations_complete;
      }
      view.known |= QuestLeanSlotBit(quest_lean::kSlotDeclaration);
      break;
    }
    case CommandType::kSetTexture: {
      SetTextureCommand texture;
      std::memcpy(&texture, command, sizeof(texture));
      if (texture.stage < kTextureStageCount) {
        view.textures[texture.stage] = texture.texture;
        view.known |= QuestLeanSlotBit(quest_lean::kSlotTextures + texture.stage);
      }
      break;
    }
    case CommandType::kSetVertexStream: {
      SetVertexStreamCommand stream;
      std::memcpy(&stream, command, sizeof(stream));
      if (stream.stream < kVertexStreamCount) {
        auto& binding = view.streams[stream.stream];
        binding.buffer = stream.buffer;
        binding.offset = stream.offset;
        binding.stride = stream.stride;
        binding.stride_words = stream.stride_words;
        view.known |= QuestLeanSlotBit(quest_lean::kSlotStreams + stream.stream);
        ++view.streams_rev;
      }
      break;
    }
    case CommandType::kSetIndexBuffer: {
      SetIndexBufferCommand index;
      std::memcpy(&index, command, sizeof(index));
      view.index_buffer = index.buffer;
      ++view.streams_rev;
      view.known |= QuestLeanSlotBit(quest_lean::kSlotIndexBuffer);
      break;
    }
    case CommandType::kSetDepthStencil: {
      // ApplyStateCommandBytes: the stored descriptor stays when it is
      // NativeSurfaceStateEqual and the trace words are equal.
      SetDepthStencilCommand depth;
      std::memcpy(&depth, command, sizeof(depth));
      if (!NativeSurfaceStateEqual(view.depth_stencil, depth.surface) ||
          view.depth_stencil_trace_wrapper != depth.trace_wrapper ||
          view.depth_stencil_trace_caller != depth.trace_caller) {
        view.depth_stencil = depth.surface;
        view.depth_stencil_trace_wrapper = depth.trace_wrapper;
        view.depth_stencil_trace_caller = depth.trace_caller;
      }
      view.known |= QuestLeanSlotBit(quest_lean::kSlotDepthStencil);
      break;
    }
    case CommandType::kSetRenderTarget: {
      SetRenderTargetCommand target;
      std::memcpy(&target, command, sizeof(target));
      if (target.index < kRenderTargetCount) {
        if (!NativeSurfaceStateEqual(view.render_targets[target.index], target.surface))
          view.render_targets[target.index] = target.surface;
        view.known |= QuestLeanSlotBit(quest_lean::kSlotRenderTargets + target.index);
      }
      break;
    }
    default:
      break;
  }
}

// A registration the worker will apply (RegisterVertexDeclaration): the
// mirror's own declaration object with the same content identity.
void Gta4NativeGraphicsSystem::QuestLeanViewRegisterDeclaration(
    const RegisterVertexDeclarationCommand& declaration) {
  QuestLeanProducer& producer = *quest_lean_producer_;
  QuestLeanView& view = producer.view;
  const uint32_t count =
      std::min<uint32_t>(declaration.element_count, uint32_t(kMaximumVertexElementCount));
  auto object = std::make_shared<NativeVertexDeclaration>();
  object->handle = declaration.declaration;
  object->generation = ++view.declaration_generation;
  object->maximum_stream = declaration.maximum_stream;
  object->elements.assign(declaration.elements, declaration.elements + count);
  object->content_hash =
      XXH3_64bits_withSeed(object->elements.data(), object->elements.size() * sizeof(VertexElement),
                           object->maximum_stream);
  view.declarations[declaration.declaration] = std::move(object);
  ++producer.counts[kQuestLeanBuildViewRegistrations];
}

// ---------------------------------------------------------------------------
// Producer: latch, frames, arenas (command_capture_mutex_)
// ---------------------------------------------------------------------------

// Every captured Present, before the stats latch (its per-handle epochs run
// while either is on): closes the lean frame (stamped on the Present: the
// worker's arena release), flushes the counters, latches the mode.
void Gta4NativeGraphicsSystem::QuestLeanOnProducerPresent(NativeCommand& present) {
  if (QuestLeanProducer* producer = quest_lean_producer_.get()) {
    // P3: the closing frame's records after the last carrier ride on the
    // Present (before the next frame opens the next arena slot).
    if (quest_lean_records_since_carrier_) [[unlikely]] QuestLeanAttachSpan(present);
    if (quest_lean_mode_ == 2) {
      ++producer->counts3[kQuestLean3Frames];
      if (!producer->live) ++producer->counts3[kQuestLean3FramesNotLive];
      if (!quest_lean_dirty_since_old_.empty())
        producer->counts3[kQuestLean3PendingAtPresent] += quest_lean_dirty_since_old_.size();
      uint64_t seen = g_quest_lean3_ring_max.load(std::memory_order_relaxed);
      while (producer->frame_ring_bytes > seen &&
             !g_quest_lean3_ring_max.compare_exchange_weak(seen, producer->frame_ring_bytes,
                                                           std::memory_order_relaxed)) {
      }
    }
    producer->live = false;
    producer->frame_ring_bytes = 0;
    if (quest_lean_mode_ && producer->frame) {
      present.quest_lean_frame = producer->frame;
      // The records the worker must check before this Present (O1 'lost').
      present.quest_lean_frame_records =
          producer->frame_active ? QuestLeanArenas()[producer->arena_slot].draw_count : 0u;
      producer->last_closed = producer->frame;
      ++producer->counts[kQuestLeanBuildFrames];
    }
    producer->frame = 0;
    producer->frame_active = false;
    for (size_t index = 0; index < producer->counts.size(); ++index) {
      if (producer->counts[index])
        g_quest_lean_build_counts[index].fetch_add(producer->counts[index],
                                                   std::memory_order_relaxed);
      producer->counts[index] = 0;
    }
    for (size_t index = 0; index < producer->counts3.size(); ++index) {
      if (producer->counts3[index])
        g_quest_lean3_counts[index].fetch_add(producer->counts3[index], std::memory_order_relaxed);
      producer->counts3[index] = 0;
    }
    const std::array<size_t, kQuestLeanTableCount> sizes{
        producer->targets.size(),
        producer->fixed.size(),
        producer->materials.size(),
        producer->texsets.size(),
        quest_lean_mode_ == 2 ? producer->live_streamsets[producer->arena_slot].size()
                              : producer->streamsets[producer->arena_slot].size(),
        producer->lightings.size()};
    for (size_t table = 0; table < sizes.size(); ++table)
      g_quest_lean_table_sizes[table].store(sizes[table], std::memory_order_relaxed);
  }
  const uint32_t raw = std::min<uint32_t>(REXCVAR_GET(gta4_quest_lean), 2);
  if (raw && !quest_lean_producer_) {
    quest_lean_producer_ = std::make_shared<QuestLeanProducer>();
    // Enabled after launch: the Set* slots, declaration table and constant
    // banks are unknown until forwarded again (or a device reset). The phase
    // stack stays unknown until a DeviceDestroyed clears the worker's (it need
    // not be empty at a Present: markers can span frames), so every draw is
    // ineligible 'phase' until then.
    quest_lean_producer_->view.phases_known = false;
    QuestLeanLog(
        "lean: enabled after launch: the register-file mirror and the render-phase stack start "
        "unknown (draws are ineligible until a device reset: set gta4_quest_lean at launch)");
  }
  // P3: mode 2 only while every precondition holds (else 1: P2's shadow).
  const uint32_t requested = raw == 2 ? QuestLeanLatchMode(raw) : raw;
  if (requested != quest_lean_mode_)
    QuestLeanLog(fmt::format("lean: mode {} -> {}", quest_lean_mode_, requested));
  quest_lean_mode_ = requested;
  g_quest_lean_on.store(requested != 0, std::memory_order_relaxed);
  g_quest_lean_mode.store(requested, std::memory_order_relaxed);
  // P3: with the producer ring armed (2 at launch) the producer and its
  // mirror stay while off, so a later 0 -> 2 has a complete mirror again (it
  // only follows what is forwarded: no behaviour change in mode 0).
  if (!requested && quest_lean_producer_ &&
      !quest_lean_ring_armed_.load(std::memory_order_relaxed)) {
    // Freed once the worker checked every record pointing into its tables.
    const uint32_t closed = quest_lean_producer_->last_closed;
    // quest/lane/lane_lifetime.inc, gta4_quest_lane bit 2: with the recorder's cursor too.
    const uint32_t done = LaneLeanDone(quest_lean_worker_done_.load(std::memory_order_acquire));
    if (!closed || int32_t(done - closed) >= 0) {
      QuestXfDrain(*quest_lean_producer_);  // S4 X: owners to the pins first
      quest_lean_producer_.reset();
    }
  }
  // S4 X: with lean frames stopped and the producer kept (mode 0, the ring armed for a later 0 -> 2;
  // QuestLeanBeginProducerFrame does not run) the X latch is off (refused: lean not 2), and the nodes still go once
  // the worker passed their last frame, their owners to the pins.
  if (!requested && quest_lean_producer_ && quest_lean_producer_->xf_sets && quest_lean_producer_->xf_sets->size())
      [[unlikely]] {
    QuestXfBeginFrame(*quest_lean_producer_,
                      LaneLeanDone(quest_lean_worker_done_.load(std::memory_order_acquire)));  // (M1 bit 2)
  }
}

// S4 X (gta4_quest_xf): once per producer frame (QuestLeanBeginProducerFrame, the frame number already advanced). A
// latch change / an over-budget request kills every node; nodes go by the lean tables' rule (dead or
// kQuestLeanEvictAge frames unused, and the worker passed their last frame: no record names their set) every
// kQuestLeanEvictPeriod frames and every frame past 3/4 full (every frame with the latch off or after a flush),
// their owners into the open raw pin frame (released after every earlier frame's commands:
// the carrier FIFO, L0). Check mode also keeps weak references for kXfQuarantineFrames (the canary stays readable).
void Gta4NativeGraphicsSystem::QuestXfBeginFrame(QuestLeanProducer& producer, uint32_t worker_done) {
  using Node = QuestLeanProducer::XfStreamNode;
  quest_xf::SetTable<Node>& table = *producer.xf_sets;
  const bool latched = quest_xf::Latched(g_xf);
  const bool flush = std::exchange(g_xf.flush, false);
  if (flush) table.ForEachLive([](const Node& node) { const_cast<Node&>(node).dead = true; });
  const uint32_t frame = producer.frame;
  const size_t size = table.size();
  constexpr size_t kCapacity = quest_xf::SetTable<Node>::kCapacity;
  // Every kQuestLeanEvictPeriod frames even below half full: dead and unused nodes hold owners (buffers the
  // reclamation cannot take), so they go within a period.
  const bool due = !latched || flush || frame % kQuestLeanEvictPeriod == 0 || size > kCapacity / 4 * 3;
  if (!size || !due) {
    if (latched) table.Reserve(kXfReserveNodes);
    return;
  }
  std::vector<std::shared_ptr<const NativeBufferResource>> owners;
  XfQuarantine* const quarantine = g_xf_canary && latched && !g_xf_quarantine.empty() ? &g_xf_quarantine.back() : nullptr;
  const size_t evicted = table.EvictIf(
      [&](const Node& node) {
        return quest_xf::Evictable(node.xf, node.dead || !latched, frame, worker_done, kQuestLeanEvictAge);
      },
      [&](Node& node) {
        for (uint32_t k = 0; k < node.xf.members; ++k) {
          if (!node.xf.owner[k]) continue;
          if (quarantine) quarantine->weak.push_back(node.xf.owner[k]);
          owners.push_back(std::move(node.xf.owner[k]));
          --g_xf_owners;
        }
        node.xf.members = 0;
      });
  g_xf.p[quest_xf::kEvicted] += evicted;
  g_xf_nodes = table.size();
  QuestXfOwnersToPins(std::move(owners));
  // The next builds' nodes without a chunk allocation inside a draw (chunks stay until the producer goes: at most
  // kCapacity nodes).
  if (latched) table.Reserve(kXfReserveNodes);
}

// S4 X: the producer goes (its records were processed): every owner to the pins at once.
void Gta4NativeGraphicsSystem::QuestXfDrain(QuestLeanProducer& producer) {
  if (!producer.xf_sets) return;
  using Node = QuestLeanProducer::XfStreamNode;
  std::vector<std::shared_ptr<const NativeBufferResource>> owners;
  producer.xf_sets->EvictIf([](const Node&) { return true; },
                            [&](Node& node) {
                              for (uint32_t k = 0; k < node.xf.members; ++k)
                                if (node.xf.owner[k]) owners.push_back(std::move(node.xf.owner[k]));
                              node.xf.members = 0;
                            });
  g_xf_owners = 0;
  g_xf_nodes = 0;
  QuestXfOwnersToPins(std::move(owners));
}

// After the stats latch (the warm-up flag and the epoch scratch are current):
// opens the next lean frame in the next arena slot, if the worker released it.
void Gta4NativeGraphicsSystem::QuestLeanBeginProducerFrame() {
  QuestLeanProducer* producer = quest_lean_producer_.get();
  if (!producer || !quest_lean_mode_) return;
  // A gta4_quest_t4 latch change drops the bindings id (full compares until the next content change assigns
  // one).
  if (g_t4_bind_reset) [[unlikely]] {
    g_t4_bind_reset = false;
    producer->view_bind_id = 0;
    if (producer->t4_bind_ids) producer->t4_bind_ids->Flush();
  }
  if (!++g_quest_lean_frame_serial) ++g_quest_lean_frame_serial;  // never 0
  producer->frame = g_quest_lean_frame_serial;
  producer->arena_slot = producer->frame % kQuestLeanArenaSlots;
  producer->frame_active = false;
  producer->live = false;
  quest_lean_span_first_ = 0;
  quest_lean_records_since_carrier_ = 0;
  QuestLeanArena& arena = QuestLeanArenas()[producer->arena_slot];
  // quest/lane/lane_lifetime.inc, gta4_quest_lane bit 2: the readers' cursor -- the worker's, or with bit 2 the
  // older of the worker's and the recorder's -- gates the slot release, the X eviction and the LRU eviction below;
  // LaneProducerSlotOpen counts skips / slot high-water marks and poisons on check frames.
  LaneProducerLatch();
  const uint32_t done = LaneLeanDone(quest_lean_worker_done_.load(std::memory_order_acquire));
  const bool released = !arena.frame || int32_t(done - arena.frame) >= 0;
  LaneProducerSlotOpen(arena, producer->frame, done, released);
  // S4 X (gta4_quest_xf): the X table (allocated at the first latched frame) and its eviction, the lean tables'
  // rule (kQuestLeanEvictAge, worker_done) and rhythm; a latch change or an over-budget request makes every node
  // dead first, and with the latch off every node goes as soon as the worker passed its last frame. Owners of
  // evicted nodes go to the open raw pin frame (QuestXfOwnersToPins).
  if (quest_xf::Latched(g_xf) && !producer->xf_sets) [[unlikely]] {
    producer->xf_sets = std::make_unique<quest_xf::SetTable<QuestLeanProducer::XfStreamNode>>();
    producer->xf_draw = std::make_unique<QuestXfTouchDraw>();
  }
  if (producer->xf_sets) [[unlikely]] QuestXfBeginFrame(*producer, done);
  // The first frame of an epoch session is skipped (another thread may still
  // read the per-handle epochs as off and miss an event the keys rely on).
  if (!released || !g_quest_lean_producer_warm || !quest_lean_epoch_scratch_) {
    ++producer->counts[kQuestLeanBuildFramesSkipped];
    return;
  }
  if (!arena.draws) {
    // 64-byte aligned by hand (no over-aligned new).
    constexpr size_t kBytes = size_t(kQuestLeanArenaDraws) * sizeof(QuestLeanDraw);
    arena.draw_storage.reset(new uint8_t[kBytes + 64]);
    const uintptr_t base = reinterpret_cast<uintptr_t>(arena.draw_storage.get());
    void* aligned = reinterpret_cast<void*>((base + 63u) & ~uintptr_t(63));
    std::uninitialized_default_construct_n(static_cast<QuestLeanDraw*>(aligned),
                                           kQuestLeanArenaDraws);
    arena.draws = std::launder(static_cast<QuestLeanDraw*>(aligned));
  }
  if (!arena.constants) arena.constants.reset(new uint8_t[kQuestLeanArenaConstantBytes]);
  // P3: the slot's previous records were processed by the worker; audit
  // scratch commands it did not take over go now.
  if (arena.audit) {
    for (uint32_t index = 0; index < arena.draw_count; ++index) arena.audit[index].reset();
  }
  arena.frame = producer->frame;
  arena.draw_count = 0;
  arena.constant_bytes = 0;
  arena.live = false;
  arena.topt_on = false;  // Set again only by a live open with the bit latched
  producer->frame_active = true;
  // The slot's previous frame was processed by the worker: its stream sets go.
  producer->streamsets[producer->arena_slot].Clear();
  // gta4_quest_t4 bit 1: the node storage switches only here (the frame of this slot was processed by the
  // worker: no record reads its nodes).
  producer->live_streamsets[producer->arena_slot].SetArena(g_t4.bits & quest_t4::kY3Arena);
  producer->live_streamsets[producer->arena_slot].Clear();  // P3b (mode 2)
  producer->transient_texsets[producer->arena_slot].clear();
  if (quest_lean_mode_ == 2) QuestLeanBeginLiveFrame(*producer, arena);
  // LRU by lean frame: an object goes once it is kQuestLeanEvictAge frames
  // old AND the worker processed its last frame (no record can point to it).
  // Every kQuestLeanEvictPeriod frames once half full, every frame past 3/4.
  const uint32_t frame = producer->frame;
  const auto old = [frame, done](const QuestLeanInterned& object) {
    return object.last_frame + kQuestLeanEvictAge <= frame &&
           int32_t(done - object.last_frame) >= 0;
  };
  const bool period = frame % kQuestLeanEvictPeriod == 0;
  size_t evicted = 0;
  producer->ClearMru();  // P3: eviction below may free the MRU objects
  const auto evict = [&evicted, &old, period](auto& table) {
    const size_t size = table.size();
    if (size > table.capacity() / 2 && (period || size > table.capacity() / 4 * 3))
      evicted += table.EvictIf(old);
  };
  evict(producer->targets);
  evict(producer->fixed);
  evict(producer->materials);
  const size_t texsets_before = producer->texsets.size();
  evict(producer->texsets);
  // P3b: the texset cache may name a freed set (eviction is the only free).
  if (producer->texsets.size() != texsets_before) producer->texset_cache.fill({});
  evict(producer->lightings);
  producer->counts[kQuestLeanBuildEvicted] += evicted;
}

// ---------------------------------------------------------------------------
// Producer: per captured command
// ---------------------------------------------------------------------------

// The worker's ApplyShaderConstantDelta on the device's shadow banks (host
// order): its rejections (the command is dropped), the changed components.
void Gta4NativeGraphicsSystem::QuestLeanApplyConstants(const NativeCommand& command,
                                                       QuestLeanConstantResult& result) {
  using Shadow = QuestLeanConstantShadow;
  QuestLeanView& view = quest_lean_producer_->view;
  result = {};
  const uint32_t device = CommandDevice(command.type, command.bytes.data());
  auto [entry, inserted] = view.constants.try_emplace(device);
  Shadow& shadow = entry->second;
  if (inserted && !view.constants_complete)
    shadow.vertex_state = shadow.pixel_state = shadow.booleans_state = Shadow::kUnknown;
  const NativeShaderConstantDelta& delta = command.shader_constant_delta;
  if (!ValidateConstantPayloadDelta(delta.vertex_constants, kVertexConstantsSize) ||
      !ValidateConstantPayloadDelta(delta.pixel_constants, kPixelConstantsSize) ||
      (shadow.vertex_state == Shadow::kUninitialized && !delta.vertex_constants.complete_snapshot) ||
      (shadow.pixel_state == Shadow::kUninitialized && !delta.pixel_constants.complete_snapshot) ||
      (shadow.booleans_state == Shadow::kUninitialized && !delta.booleans_present)) {
    result.known = true;
    result.drop = true;
    return;
  }
  bool known = true;
  // P3b (mode 2 only; mode 1 keeps the word loop): the vectorized copy,
  // byte-identical bank and "changed".
  const bool vectorized = quest_lean_mode_ == 2;
  // AuthoritativeConstantState::Apply: changed when a written byte differs or
  // the bank was not initialized (a complete snapshot then).
  const auto apply = [&known, vectorized](uint8_t* bank, Shadow::State& state, uint32_t& serial,
                                          const ConstantPayloadDelta& bank_delta) {
    bool changed = state == Shadow::kUninitialized;
    bool partial_word = false;
    for (const ConstantDeltaRange& range : bank_delta.ranges) {
      const uint8_t* source = bank_delta.payload.data() + range.payload_offset;
      uint8_t* destination = bank + range.destination_offset;
      const uint32_t words = range.byte_count / uint32_t(sizeof(uint32_t));
      partial_word |= (range.byte_count % sizeof(uint32_t)) != 0;
      if (vectorized) {
        changed |= QuestLeanSwapCopyChanged(destination, source, words);
        continue;
      }
      for (uint32_t word = 0; word < words; ++word) {
        uint32_t guest;
        std::memcpy(&guest, source + word * sizeof(uint32_t), sizeof(guest));
        const uint32_t host = __builtin_bswap32(guest);
        uint32_t current;
        std::memcpy(&current, destination + word * sizeof(uint32_t), sizeof(current));
        if (current != host) {
          changed = true;
          std::memcpy(destination + word * sizeof(uint32_t), &host, sizeof(host));
        }
      }
    }
    if (partial_word) {
      state = Shadow::kUnknown;  // never: constant deltas are whole guest words
      known = false;
    } else if (state == Shadow::kUninitialized) {
      state = Shadow::kKnown;  // a complete snapshot (checked above)
    } else if (state == Shadow::kUnknown) {
      // The worker's previous bytes are unknown: so is "changed".
      if (bank_delta.complete_snapshot) state = Shadow::kKnown;
      known = false;
    }
    if (changed) ++serial;
    return changed;
  };
  bool vertex_changed =
      apply(shadow.vertex.data(), shadow.vertex_state, shadow.vertex_serial, delta.vertex_constants);
  bool pixel_changed =
      apply(shadow.pixel.data(), shadow.pixel_state, shadow.pixel_serial, delta.pixel_constants);
  // gta4_quest_title_opt bit 1: every group the delta wrote (and every group of a compare snapshot refresh
  // below) may now differ from the worker's mirror.
  if (g_topt.bits & quest_topt::kL1Ring) [[unlikely]] {
    TitleOptMarkDelta(shadow.topt_dirty[0], delta.vertex_constants);
    TitleOptMarkDelta(shadow.topt_dirty[1], delta.pixel_constants);
    if (delta.compare_snapshot) {
      shadow.topt_dirty[0] |= quest_topt::BankMask(uint32_t(kVertexConstantsSize));
      shadow.topt_dirty[1] |= quest_topt::BankMask(uint32_t(kPixelConstantsSize));
    }
  }
  bool booleans_changed = false;
  if (delta.booleans_present) {
    if (shadow.booleans_state == Shadow::kUnknown) known = false;
    booleans_changed = shadow.booleans_state != Shadow::kKnown || shadow.booleans != delta.booleans;
    shadow.booleans = delta.booleans;
    shadow.booleans_state = Shadow::kKnown;
  } else if (shadow.booleans_state == Shadow::kUnknown) {
    known = false;
  }
  if (delta.compare_snapshot) {
    // The worker's compare path (compare_transport / validate_native_dirty_
    // snapshots): a bank differing from the device snapshot is replaced by the
    // snapshot's bytes (changed); afterwards every bank equals the snapshot,
    // whatever the shadow knew before.
    if (command.device_snapshot.size() < kGuestDeviceSize) {
      result.known = true;
      result.drop = true;
      return;
    }
    const std::span<const uint8_t> snapshot(command.device_snapshot.data(),
                                            command.device_snapshot.size());
    const auto refresh = [&snapshot](uint8_t* bank, Shadow::State& state, uint32_t& serial,
                                     size_t offset, size_t size, bool& changed) {
      bool differ = false;
      for (size_t word = 0; word < size / sizeof(uint32_t); ++word) {
        const uint32_t host = LoadGuestWord(snapshot, offset + word * sizeof(uint32_t));
        uint32_t current;
        std::memcpy(&current, bank + word * sizeof(uint32_t), sizeof(current));
        if (current != host) {
          differ = true;
          std::memcpy(bank + word * sizeof(uint32_t), &host, sizeof(host));
        }
      }
      // Known: a mismatch is the worker's fallback apply (changed). Unknown:
      // "changed" stays unknown (known is already false), the bytes are now.
      if (differ) {
        ++serial;
        if (state == Shadow::kKnown) changed = true;
      }
      state = Shadow::kKnown;
    };
    refresh(shadow.vertex.data(), shadow.vertex_state, shadow.vertex_serial,
            kVertexConstantsOffset, kVertexConstantsSize, vertex_changed);
    refresh(shadow.pixel.data(), shadow.pixel_state, shadow.pixel_serial, kPixelConstantsOffset,
            kPixelConstantsSize, pixel_changed);
    const std::array<uint32_t, 2> snapshot_booleans{LoadGuestWord(snapshot, 0x2780),
                                                    LoadGuestWord(snapshot, 0x2790)};
    if (shadow.booleans != snapshot_booleans) {
      if (shadow.booleans_state == Shadow::kKnown) booleans_changed = true;
      shadow.booleans = snapshot_booleans;
    }
    shadow.booleans_state = Shadow::kKnown;
  }
  if (vertex_changed)
    result.changed |= DirtyStateComponentBit(DirtyStateComponent::kVertexConstants);
  if (pixel_changed)
    result.changed |= DirtyStateComponentBit(DirtyStateComponent::kPixelConstants);
  if (booleans_changed)
    result.changed |= DirtyStateComponentBit(DirtyStateComponent::kBooleanConstants);
  result.known = known;
}

// After a successful capture (and its envelope / temporal fields), every
// command while the producer exists: the mirror follows what the worker will
// apply; draws are lean-captured while mode 1 is latched.
void Gta4NativeGraphicsSystem::QuestLeanOnCapturedCommand(NativeCommand& command,
                                                          const void* title_command,
                                                          size_t title_command_size) {
  QuestLeanProducer& producer = *quest_lean_producer_;
  QuestLeanView& view = producer.view;
  switch (command.type) {
    case CommandType::kSetPixelShader:
    case CommandType::kSetVertexShader:
    case CommandType::kSetVertexDeclaration:
    case CommandType::kSetTexture:
    case CommandType::kSetDepthStencil:
    case CommandType::kSetRenderTarget:
    case CommandType::kSetVertexStream:
    case CommandType::kSetIndexBuffer:
      // A full-path Set* (coalescing off, envelopes, profiling): the worker's
      // switch applies it after the state the command carries.
      QuestLeanViewNoteSet(command.type, command.bytes.data());
      break;
    case CommandType::kRegisterVertexDeclaration:
      if (command.bytes.size() >= sizeof(RegisterVertexDeclarationCommand)) {
        RegisterVertexDeclarationCommand declaration;
        std::memcpy(&declaration, command.bytes.data(), sizeof(declaration));
        QuestLeanViewRegisterDeclaration(declaration);
      }
      break;
    case CommandType::kDeviceCreated:
    case CommandType::kDeviceDestroyed: {
      DeviceCommand device{};
      std::memcpy(&device, command.bytes.data(), sizeof(device));
      // device_constant_states_.erase(device): uninitialized banks.
      view.constants[device.device] = QuestLeanConstantShadow{};
      // P3: the next old draw of the device captures its banks completely
      // (initialized_constant_capture_devices_ was erased): nothing to deliver.
      std::erase_if(quest_lean_dirty_since_old_,
                    [&device](const auto& entry) { return entry.first == device.device; });
      if (command.type == CommandType::kDeviceDestroyed || device.mode != 2) view.ResetPipeline();
      if (command.type == CommandType::kDeviceDestroyed) {
        view.declarations.clear();  // vertex_declarations_.clear()
        view.declarations_complete = true;
        view.phases.clear();  // render_phase_stack.clear()
        view.phases_known = true;
      }
      ++producer.counts[kQuestLeanBuildViewResets];
      break;
    }
    case CommandType::kRenderPhaseMarker: {
      // The worker's render_phase_stack, marker by marker.
      RenderPhaseMarkerCommand marker;
      std::memcpy(&marker, command.bytes.data(), sizeof(marker));
      auto& phases = view.phases;
      if (marker.event == RenderPhaseEvent::kBegin) {
        phases.emplace_back(marker.phase, marker.object);
      } else if (!phases.empty() && phases.back() == std::pair{marker.phase, marker.object}) {
        phases.pop_back();
      } else {
        phases.clear();
      }
      ++producer.counts[kQuestLeanBuildPhaseMarkers];
      break;
    }
    case CommandType::kClear:
    case CommandType::kDrawPrimitiveUp: {
      QuestLeanConstantResult constants;
      QuestLeanApplyConstants(command, constants);
      break;
    }
    case CommandType::kDrawPrimitive:
    case CommandType::kDrawIndexedPrimitive: {
      QuestLeanConstantResult constants;
      QuestLeanApplyConstants(command, constants);
      // P2's shadow builder runs in mode 1 only (mode 2 captures live instead:
      // an old draw then only feeds the mirror's constant banks).
      if (quest_lean_mode_ == 1)
        QuestLeanTryCaptureDraw(command, title_command, title_command_size, constants);
      break;
    }
    default:
      break;
  }
}

// 0 when the draw is a lean candidate this frame, else the skip counter.
uint32_t Gta4NativeGraphicsSystem::QuestLeanEligible(const NativeCommand& command) const {
  const QuestLeanProducer& producer = *quest_lean_producer_;
  if (!producer.frame_active) return kQuestLeanBuildSkipFrame;
  if (command.lighting.role != LightPassRole::kNone) return kQuestLeanBuildSkipRole;
  if (command.temporal_instance) return kQuestLeanBuildSkipTemporal;
  // bulb_trace: the emission diagnostic's sidecar (the recorder's merge scans
  // read it), not reproducible from a lean record and not in the digest.
  if (command.fire_trace || command.tv_trace || command.phone_trace || command.bulb_trace ||
      command.gpu_pass_origin.source != GpuPassOriginSource::kNone) {
    return kQuestLeanBuildSkipEnvelope;
  }
  // Inside the composite post-fx phase the old capture adds the half scene
  // and the worker the environmental data (P6).
  if (producer_postfx_half_scene_) return kQuestLeanBuildSkipPostfx;
  if (!producer.view.phases_known) return kQuestLeanBuildSkipPhase;
  if (!producer.view.phases.empty() &&
      producer.view.phases.back().first == RenderPhase::kCompositePostFx) {
    return kQuestLeanBuildSkipPostfx;
  }
  return 0;
}

// QuestLeanTryCaptureDraw: the lean capture of one eligible draw, right after
// its old capture (the epoch scratch still holds that capture's notes). It
// never consumes dirty state and never calls a capture: a key miss interns
// the old capture's result for this very draw.
void Gta4NativeGraphicsSystem::QuestLeanTryCaptureDraw(NativeCommand& command,
                                                       const void* title_command,
                                                       size_t title_command_size,
                                                       const QuestLeanConstantResult& constants) {
  static_assert(sizeof(QuestLeanDraw) == 128, "QuestLeanDraw is the plan's 128-byte POD");
  static_assert(std::is_trivially_default_constructible_v<QuestLeanDraw>);
  QuestLeanProducer& producer = *quest_lean_producer_;
  auto& counts = producer.counts;
  ++counts[kQuestLeanBuildDraws];
  const auto skip = [&counts](size_t reason) { ++counts[reason]; };
  if (const uint32_t reason = QuestLeanEligible(command)) return skip(reason);
  if (!constants.known) return skip(kQuestLeanBuildSkipConstants);
  QuestLeanView& view = producer.view;
  const bool indexed = command.type == CommandType::kDrawIndexedPrimitive;
  constexpr uint64_t kBaseSlots =
      QuestLeanSlotBit(quest_lean::kSlotPixelShader) |
      QuestLeanSlotBit(quest_lean::kSlotVertexShader) |
      QuestLeanSlotBit(quest_lean::kSlotDeclaration) | kQuestLeanStreamSlots |
      QuestLeanSlotBit(quest_lean::kSlotIndexBuffer) | kQuestLeanTargetSlots;
  if ((view.known & kBaseSlots) != kBaseSlots) return skip(kQuestLeanBuildSkipView);
  if (!view.declaration_resolved) return skip(kQuestLeanBuildSkipDeclaration);
  QuestLeanArena& arena = QuestLeanArenas()[producer.arena_slot];
  if (arena.draw_count >= kQuestLeanArenaDraws) return skip(kQuestLeanBuildSkipArena);

  // The title command: arguments, lighting context, light-trace words.
  if (!title_command) return skip(kQuestLeanBuildSkipGuest);
  LightingContext lighting{};
  uint32_t light_trace_id = 0, light_trace_technique = 0, light_trace_mode = 0;
  if (indexed) {
    if (title_command_size < sizeof(DrawIndexedPrimitiveCommand)) return skip(kQuestLeanBuildSkipGuest);
    DrawIndexedPrimitiveCommand draw;
    std::memcpy(&draw, title_command, sizeof(draw));
    lighting = draw.lighting;
    light_trace_id = draw.light_trace_id;
    light_trace_technique = draw.light_trace_technique;
    light_trace_mode = draw.light_trace_mode;
  } else {
    if (title_command_size < sizeof(DrawPrimitiveCommand)) return skip(kQuestLeanBuildSkipGuest);
    DrawPrimitiveCommand draw;
    std::memcpy(&draw, title_command, sizeof(draw));
    lighting = draw.lighting;
    light_trace_id = draw.light_trace_id;
    light_trace_technique = draw.light_trace_technique;
    light_trace_mode = draw.light_trace_mode;
  }
  std::array<uint64_t, CanonicalDrawInputs::kMaxArgs> args{};
  const uint32_t arg_count = CanonicalDrawArgs(
      command.type, static_cast<const uint8_t*>(title_command), title_command_size, args);
  if (arg_count != (indexed ? 11u : 7u)) return skip(kQuestLeanBuildSkipGuest);

  // The register file.
  const uint32_t device = uint32_t(args[0]);
  const uint8_t* device_memory = memory_->TranslateVirtual<const uint8_t*>(device);
  if (!device_memory) return skip(kQuestLeanBuildSkipGuest);
  const std::span<const uint8_t> device_state(device_memory, kGuestDeviceSize);

  // The per-handle epochs noted right before each capture of this draw, all
  // unchanged since (else what the capture returned may belong to either).
  const QuestLeanEpochScratch* scratch = quest_lean_epoch_scratch_.get();
  if (!scratch || scratch->overflow) return skip(kQuestLeanBuildSkipScratch);
  const uint64_t session = g_quest_lean_epoch_session.load(std::memory_order_relaxed);
  const uint64_t texture_resets = g_quest_lean_texture_epoch_resets.load(std::memory_order_relaxed);
  const uint64_t buffer_resets = g_quest_lean_buffer_epoch_resets.load(std::memory_order_relaxed);
  if (session != scratch->session || texture_resets != scratch->texture_resets ||
      buffer_resets != scratch->buffer_resets) {
    return skip(kQuestLeanBuildSkipEpoch);
  }
  std::array<uint32_t, kTextureStageCount> texture_epochs{}, texture_noted_handles{};
  std::array<uint32_t, kVertexStreamCount + 1> buffer_epochs{}, buffer_noted_handles{};
  uint32_t texture_noted = 0, buffer_noted = 0;
  for (uint32_t index = 0; index < scratch->count; ++index) {
    const QuestLeanEpochScratch::Entry& entry = scratch->entries[index];
    const uint32_t now = entry.buffer ? g_quest_lean_buffer_epochs.Read(entry.handle)
                                      : g_quest_lean_texture_epochs.Read(entry.handle);
    if (now != entry.epoch) return skip(kQuestLeanBuildSkipEpoch);
    if (entry.buffer) {
      if (entry.slot > kVertexStreamCount) return skip(kQuestLeanBuildSkipScratch);
      buffer_epochs[entry.slot] = entry.epoch;
      buffer_noted_handles[entry.slot] = entry.handle;
      buffer_noted |= uint32_t{1} << entry.slot;
    } else {
      if (entry.slot >= kTextureStageCount) return skip(kQuestLeanBuildSkipScratch);
      texture_epochs[entry.slot] = entry.epoch;
      texture_noted_handles[entry.slot] = entry.handle;
      texture_noted |= uint32_t{1} << entry.slot;
    }
  }

  std::vector<uint32_t>& key = producer.key;
  uint32_t hits = 0;
  const auto hit = [&counts, &hits](uint32_t table) {
    hits |= uint32_t{1} << table;
    ++counts[kQuestLeanBuildHitsFirst + table];
  };
  const auto miss = [&counts](uint32_t table) { ++counts[kQuestLeanBuildMissesFirst + table]; };
  const auto stamp = [&producer, &key](QuestLeanInterned& object, uint64_t hash) {
    object.hash = hash;
    object.id = QuestLeanNextId();  // today: fetch_add
    T4Count(quest_t4::kIdRmw);
    object.first_frame = producer.frame;
    object.superseded = false;
    object.key = key;
  };

  // --- Material: VS, PS, declaration (the mirror's object), strides.
  key.clear();
  key.push_back(view.vertex_shader);
  key.push_back(view.pixel_shader);
  key.push_back(view.declaration);
  QuestLeanPushWide(key, view.declaration_resource ? view.declaration_resource->generation : 0);
  QuestLeanPushWide(key, producer_shader_metadata_generation_);
  for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream)
    key.push_back(view.streams[stream].stride);
  for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream)
    key.push_back(view.streams[stream].stride_words);
  const uint64_t material_hash = QuestLeanKeyHash(key, 0x4D4154455249414Cull);
  QuestLeanMaterial* material = producer.materials.Find(material_hash, key);
  if (material) {
    hit(kQuestLeanTableMaterial);
  } else {
    miss(kQuestLeanTableMaterial);
    // The old capture's texture masks, from the same producer metadata.
    const auto metadata = [this](uint32_t handle, ShaderStage stage,
                                 const ProducerShaderMetadata*& out) {
      out = nullptr;
      if (!handle) return true;
      const auto found = producer_shader_metadata_.find(handle);
      if (found == producer_shader_metadata_.end() || found->second.stage != stage) return false;
      out = &found->second;
      return true;
    };
    const ProducerShaderMetadata* vertex_metadata = nullptr;
    const ProducerShaderMetadata* pixel_metadata = nullptr;
    if (!metadata(view.pixel_shader, ShaderStage::kPixel, pixel_metadata) ||
        !metadata(view.vertex_shader, ShaderStage::kVertex, vertex_metadata)) {
      return skip(kQuestLeanBuildSkipMetadata);
    }
    auto object = std::make_unique<QuestLeanMaterial>();
    object->vertex_shader = view.vertex_shader;
    object->pixel_shader = view.pixel_shader;
    object->declaration = view.declaration;
    object->declaration_resource = view.declaration_resource;
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
      object->strides[stream] = view.streams[stream].stride;
      object->stride_words[stream] = view.streams[stream].stride_words;
    }
    object->vertex_hash = vertex_metadata ? vertex_metadata->hash : 0;
    object->pixel_hash = pixel_metadata ? pixel_metadata->hash : 0;
    object->vertex_texture_mask = vertex_metadata ? vertex_metadata->used_texture_mask : 0;
    object->used_texture_mask =
        (pixel_metadata ? pixel_metadata->used_texture_mask : 0) | object->vertex_texture_mask;
    stamp(*object, material_hash);
    material = producer.materials.Insert(std::move(object));
    if (!material) return skip(kQuestLeanBuildSkipTable);
  }
  material->last_frame = producer.frame;
  const uint32_t prefix_generation =
      material->prefixes_known ? 0u : g_quest_lean_prefix_generation.load(std::memory_order_acquire);
  if (!material->prefixes_known && material->prefix_generation != prefix_generation) {
    // (Re)read the published prefixes (whole banks until the worker published
    // them), only when a publication happened since the last read.
    material->prefix_generation = prefix_generation;
    bool vertex_known = false, pixel_known = false;
    material->vertex_copy_bytes = QuestLeanCopyBytes(material->vertex_shader, material->vertex_hash,
                                                     kVertexConstantsSize, vertex_known);
    material->pixel_copy_bytes = QuestLeanCopyBytes(material->pixel_shader, material->pixel_hash,
                                                    kPixelConstantsSize, pixel_known);
    material->prefixes_known = vertex_known && pixel_known;
  }
  const uint32_t used_mask = material->used_texture_mask;
  uint64_t stage_slots = 0;
  for (uint32_t mask = used_mask; mask; mask &= mask - 1) {
    const uint32_t stage = uint32_t(std::countr_zero(mask));
    if (stage >= kTextureStageCount) break;
    stage_slots |= QuestLeanSlotBit(quest_lean::kSlotTextures + stage);
  }
  if ((view.known & stage_slots) != stage_slots) return skip(kQuestLeanBuildSkipView);

  // --- Targets: the 5 descriptors, read by the lean side itself from the
  // register file (the RT/DS words, then each surface object: a const guest
  // read with no side effect), never copied from the old capture; plus the
  // mirror's Set* DS trace words (the draw's pipeline_state keeps them).
  std::array<SurfaceDescriptor, kRenderTargetCount + 1> descriptors;
  for (uint32_t target = 0; target < kRenderTargetCount; ++target) {
    descriptors[target] = CaptureSurfaceDescriptor(
        LoadGuestWord(device_state, kRenderTargetOffset + target * sizeof(uint32_t)));
  }
  descriptors[kRenderTargetCount] =
      CaptureSurfaceDescriptor(LoadGuestWord(device_state, kDepthStencilOffset));
  key.clear();
  static_assert(sizeof(SurfaceDescriptor) == 9 * sizeof(uint32_t));
  for (const SurfaceDescriptor& descriptor : descriptors) {
    std::array<uint32_t, 9> words;
    std::memcpy(words.data(), &descriptor, sizeof(descriptor));
    key.insert(key.end(), words.begin(), words.end());
  }
  key.push_back(view.depth_stencil_trace_wrapper);
  key.push_back(view.depth_stencil_trace_caller);
  const uint64_t targets_hash = QuestLeanKeyHash(key, 0x54415247455453ull);
  QuestLeanTargets* targets = producer.targets.Find(targets_hash, key);
  if (targets) {
    hit(kQuestLeanTableTargets);
  } else {
    miss(kQuestLeanTableTargets);
    auto object = std::make_unique<QuestLeanTargets>();
    object->descriptors = descriptors;
    object->depth_stencil_trace_wrapper = view.depth_stencil_trace_wrapper;
    object->depth_stencil_trace_caller = view.depth_stencil_trace_caller;
    for (uint32_t target = 0; target < kRenderTargetCount; ++target)
      if (descriptors[target].handle) object->active_color_mask |= 1u << target;
    stamp(*object, targets_hash);
    targets = producer.targets.Insert(std::move(object));
    if (!targets) return skip(kQuestLeanBuildSkipTable);
  }
  targets->last_frame = producer.frame;

  // --- Fixed state: the raw words + the worker's depth-clamp inputs.
  std::array<uint32_t, kQuestLeanFixedWordCount> raw;
  if (!QuestLeanReadFixedRaw(device_state, raw)) return skip(kQuestLeanBuildSkipGuest);
  const uint32_t active_color_mask = targets->active_color_mask;
  const bool local_stencil = IsLocalStencilSetup(lighting);
  const uint32_t forced_clamp = REXCVAR_GET(gta4_native_debug_force_depth_clamp);
  key.assign(raw.begin(), raw.end());
  key.push_back(active_color_mask);
  key.push_back(local_stencil ? 1u : 0u);
  key.push_back(forced_clamp);
  const uint64_t fixed_hash = QuestLeanKeyHash(key, 0x4649584544ull);
  QuestLeanFixed* fixed = producer.fixed.Find(fixed_hash, key);
  if (fixed) {
    hit(kQuestLeanTableFixed);
  } else {
    miss(kQuestLeanTableFixed);
    UcpNoteFixedNew();  // fixed_new on the GTA4CPU ucp line (gta4_quest_ucp_canon != 0)
    auto object = std::make_unique<QuestLeanFixed>();
    // DecodeFixedFunctionState of the same words (the old capture's), then
    // the worker's depth-clamp edit with the inputs above.
    object->state = command.fixed_function_state;
    object->captured_hash = HashFixedFunctionState(object->state);
    NativeFixedFunctionState& state = object->state;
    const NativeStencilVolumeDepthState stencil_volume_state{
        .depth_enable = state.depth_enable,
        .depth_write_enable = state.depth_write_enable,
        .stencil_enable = state.stencil_enable,
        .two_sided_stencil = state.two_sided_stencil,
        .cull_mode = state.cull_mode,
        .active_color_write =
            AnyNativeColorWriteEnabledForTargets(state.color_write_mask, active_color_mask),
        .stencil_depth_fail = state.stencil_depth_fail,
        .stencil_pass = state.stencil_pass,
        .stencil_write_mask = state.stencil_write_mask,
        .ccw_stencil_depth_fail = state.ccw_stencil_depth_fail,
        .ccw_stencil_pass = state.ccw_stencil_pass,
        .back_stencil_write_mask = state.back_stencil_write_mask,
    };
    state.depth_clamp_enable = ShouldEnableNativeDepthClampForDraw(state.depth_clamp_enable != 0,
                                                                   local_stencil,
                                                                   stencil_volume_state)
                                   ? 1u
                                   : 0u;
    if (forced_clamp == 2 || (forced_clamp == 1 && !active_color_mask)) state.depth_clamp_enable = 1u;
    object->state_hash = HashNativeFixedFunctionState(state);
    object->recorded_hash = HashFixedFunctionState(state);
    const uint64_t memo_signature = HashNativeFixedFunctionState(NativePipelineMemoState(state));
    object->memo_signature = memo_signature ? memo_signature : 1;
    stamp(*object, fixed_hash);
    fixed = producer.fixed.Insert(std::move(object));
    if (!fixed) return skip(kQuestLeanBuildSkipTable);
  }
  fixed->last_frame = producer.frame;

  // --- Texture set: used stages' guest handle, Set* handle, 24-byte fetch and
  // the guest handle's capture epoch (session and resets in front).
  std::array<uint32_t, kTextureStageCount> guest_textures{};
  key.clear();
  QuestLeanPushWide(key, session);
  QuestLeanPushWide(key, texture_resets);
  key.push_back(used_mask);
  for (uint32_t mask = used_mask; mask; mask &= mask - 1) {
    const uint32_t stage = uint32_t(std::countr_zero(mask));
    if (stage >= kTextureStageCount) break;
    const uint32_t handle = LoadGuestWord(device_state, kTextureHandleBase + stage * sizeof(uint32_t));
    guest_textures[stage] = handle;
    key.push_back(stage);
    key.push_back(handle);
    key.push_back(view.textures[stage]);
    const size_t fetch_offset = kTextureFetchBase + stage * kTextureFetchSize;
    for (uint32_t word = 0; word < 6; ++word)
      key.push_back(LoadGuestWord(device_state, fetch_offset + word * sizeof(uint32_t)));
    if (handle) {
      if (!(texture_noted & (uint32_t{1} << stage)) || texture_noted_handles[stage] != handle)
        return skip(kQuestLeanBuildSkipScratch);
      key.push_back(texture_epochs[stage]);
    } else {
      key.push_back(0);
    }
  }
  const uint64_t texset_hash = QuestLeanKeyHash(key, 0x5445585345ull);
  QuestLeanTextureSet* texset = producer.texsets.Find(texset_hash, key);
  if (texset) {
    // A packed alias follows its depth source, whose events are not this
    // key's: the source's epoch must not have moved since the set was interned.
    for (const QuestLeanTextureSet::Stage& stage : texset->stages) {
      if (stage.packed_source &&
          g_quest_lean_texture_epochs.Read(stage.packed_source) != stage.packed_source_epoch) {
        texset->superseded = true;
        ++counts[kQuestLeanBuildSuperseded];
        texset = nullptr;
        break;
      }
    }
  }
  if (texset) {
    hit(kQuestLeanTableTexset);
    if (texset->first_frame != producer.frame) hits |= kQuestLeanInfoTexsetCrossFrame;
  } else {
    miss(kQuestLeanTableTexset);
    auto object = std::make_unique<QuestLeanTextureSet>();
    object->used_mask = used_mask;
    for (uint32_t mask = used_mask; mask; mask &= mask - 1) {
      const uint32_t stage_index = uint32_t(std::countr_zero(mask));
      if (stage_index >= kTextureStageCount) break;
      QuestLeanTextureSet::Stage stage;
      stage.stage = stage_index;
      stage.state_handle = view.textures[stage_index];
      stage.guest_handle = guest_textures[stage_index];
      const xenos::xe_gpu_texture_fetch_t& fetch = command.texture_fetches[stage_index];
      stage.fetch = {fetch.dword_0, fetch.dword_1, fetch.dword_2,
                     fetch.dword_3, fetch.dword_4, fetch.dword_5};
      const NativeTextureResource* texture = command.textures[stage_index].get();
      stage.handle = texture ? texture->handle : 0u;
      stage.generation = texture ? texture->generation : uint64_t(0);
      if (texture && texture->packed_depth_source) {
        stage.packed_source = texture->packed_depth_source->handle;
        stage.packed_source_epoch = g_quest_lean_texture_epochs.Read(stage.packed_source);
        stage.packed_generation = texture->packed_depth_source->generation;
      }
      object->stages.push_back(stage);
    }
    stamp(*object, texset_hash);
    texset = producer.texsets.Insert(std::move(object));
    if (!texset) return skip(kQuestLeanBuildSkipTable);
  }
  texset->last_frame = producer.frame;

  // --- Stream set: 17 streams + IB (guest handles, Set* bindings, per-handle
  // epochs) within this lean frame (the buffer shadow validation runs once a
  // frame and may republish a buffer without any event).
  key.clear();
  key.push_back(producer.frame);
  QuestLeanPushWide(key, session);
  QuestLeanPushWide(key, buffer_resets);
  key.push_back(indexed ? 1u : 0u);
  for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
    const uint32_t handle =
        LoadGuestWord(device_state, kStreamBufferBase + stream * sizeof(uint32_t));
    const auto& binding = view.streams[stream];
    key.push_back(handle);
    key.push_back(binding.buffer);
    key.push_back(binding.offset);
    key.push_back(binding.stride);
    key.push_back(binding.stride_words);
    if (handle) {
      if (!(buffer_noted & (uint32_t{1} << stream)) || buffer_noted_handles[stream] != handle)
        return skip(kQuestLeanBuildSkipScratch);
      key.push_back(buffer_epochs[stream]);
    } else {
      key.push_back(0);
    }
  }
  const uint32_t index_handle = indexed ? LoadGuestWord(device_state, kIndexBufferOffset) : 0u;
  key.push_back(index_handle);
  key.push_back(view.index_buffer);
  if (index_handle) {
    if (!(buffer_noted & (uint32_t{1} << kVertexStreamCount)) ||
        buffer_noted_handles[kVertexStreamCount] != index_handle) {
      return skip(kQuestLeanBuildSkipScratch);
    }
    key.push_back(buffer_epochs[kVertexStreamCount]);
  } else {
    key.push_back(0);
  }
  const uint64_t streams_hash = QuestLeanKeyHash(key, 0x53545245414D53ull);
  QuestLeanFrameTable<QuestLeanStreamSet>& stream_table = producer.streamsets[producer.arena_slot];
  QuestLeanStreamSet* streamset = stream_table.Find(streams_hash, key);
  if (streamset) {
    hit(kQuestLeanTableStreams);
  } else {
    miss(kQuestLeanTableStreams);
    // A recycled object: every field is written below (stamp: the base).
    QuestLeanStreamSet* object = stream_table.Acquire();
    if (!object) return skip(kQuestLeanBuildSkipTable);
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
      QuestLeanStreamSet::Stream& out = object->streams[stream];
      const auto& binding = view.streams[stream];
      out.state_handle = binding.buffer;
      out.offset = binding.offset;
      out.stride = binding.stride;
      out.stride_words = binding.stride_words;
      const NativeBufferResource* buffer = command.vertex_buffers[stream].get();
      out.handle = buffer ? buffer->handle : 0u;
      out.generation = buffer ? buffer->generation : uint64_t(0);
      out.content_hash = buffer ? buffer->content_hash : uint64_t(0);
    }
    object->index_state_handle = view.index_buffer;
    const NativeBufferResource* index = command.index_buffer.get();
    object->index_handle = index ? index->handle : 0u;
    object->index_generation = index ? index->generation : uint64_t(0);
    object->index_content_hash = index ? index->content_hash : uint64_t(0);
    stamp(*object, streams_hash);
    stream_table.Commit(object);
    streamset = object;
  }
  streamset->last_frame = producer.frame;

  // --- Lighting: the context and the light-trace words, field by field.
  key.clear();
  QuestLeanPushWide(key, lighting.occurrence_id);
  QuestLeanPushWide(key, lighting.view_id);
  key.push_back(uint32_t(lighting.stage));
  key.push_back(uint32_t(lighting.role));
  key.push_back(uint32_t(lighting.source));
  key.push_back(lighting.source_function);
  key.push_back(lighting.record_address);
  key.push_back(lighting.view_address);
  key.push_back(lighting.selector_caller);
  key.push_back(lighting.requested_selector);
  key.push_back(lighting.requested_mode);
  key.push_back(lighting.effective_technique);
  key.push_back(lighting.effective_mode);
  key.push_back(lighting.pass);
  key.push_back(lighting.stencil_setup_expected);
  key.push_back(lighting.reserved);
  key.push_back(light_trace_id);
  key.push_back(light_trace_technique);
  key.push_back(light_trace_mode);
  const uint64_t lighting_hash = QuestLeanKeyHash(key, 0x4C49474854ull);
  QuestLeanLighting* lighting_object = producer.lightings.Find(lighting_hash, key);
  if (lighting_object) {
    hit(kQuestLeanTableLighting);
  } else {
    miss(kQuestLeanTableLighting);
    auto object = std::make_unique<QuestLeanLighting>();
    object->lighting = lighting;
    object->light_trace_id = light_trace_id;
    object->light_trace_technique = light_trace_technique;
    object->light_trace_mode = light_trace_mode;
    stamp(*object, lighting_hash);
    lighting_object = producer.lightings.Insert(std::move(object));
    if (!lighting_object) return skip(kQuestLeanBuildSkipTable);
  }
  lighting_object->last_frame = producer.frame;

  // --- Constants: the prefix each bank's shader reads, from the device's
  // shadow (host order) into the arena's constant buffer, once per bank
  // version per frame.
  QuestLeanConstantShadow& shadow = view.constants[device];
  if (shadow.copy_frame != producer.frame) {
    shadow.copy_frame = producer.frame;
    shadow.vertex_copy_serial = shadow.pixel_copy_serial = 0;
  }
  uint32_t vertex_offset = 0, vertex_bytes = 0, pixel_offset = 0, pixel_bytes = 0;
  if (!constants.drop) {
    const auto copy = [&arena, &counts](const uint8_t* bank, uint32_t serial, uint32_t need,
                                        uint32_t& copy_serial, uint32_t& copy_offset,
                                        uint32_t& copy_bytes, uint32_t& offset,
                                        uint32_t& bytes) {
      if (copy_serial == serial && copy_bytes >= need) {
        offset = copy_offset;
        bytes = copy_bytes;
        ++counts[kQuestLeanBuildConstantReuses];
        return true;
      }
      const uint32_t aligned = (arena.constant_bytes + 15u) & ~15u;
      if (uint64_t(aligned) + need > kQuestLeanArenaConstantBytes) return false;
      std::memcpy(arena.constants.get() + aligned, bank, need);
      arena.constant_bytes = aligned + need;
      copy_serial = serial;
      copy_offset = aligned;
      copy_bytes = need;
      offset = aligned;
      bytes = need;
      ++counts[kQuestLeanBuildConstantCopies];
      counts[kQuestLeanBuildConstantBytes] += need;
      return true;
    };
    if (!copy(shadow.vertex.data(), shadow.vertex_serial, material->vertex_copy_bytes,
              shadow.vertex_copy_serial, shadow.vertex_copy_offset, shadow.vertex_copy_bytes,
              vertex_offset, vertex_bytes) ||
        !copy(shadow.pixel.data(), shadow.pixel_serial, material->pixel_copy_bytes,
              shadow.pixel_copy_serial, shadow.pixel_copy_offset, shadow.pixel_copy_bytes,
              pixel_offset, pixel_bytes)) {
      return skip(kQuestLeanBuildSkipArena);
    }
    if (!material->prefixes_known) ++counts[kQuestLeanBuildConstantFullBanks];
  }

  // --- The record.
  const RenderPhase phase = view.phases.empty() ? RenderPhase::kUnknown : view.phases.back().first;
  const uint32_t phase_object = view.phases.empty() ? 0u : view.phases.back().second;
  constexpr DirtyStateComponentMask kConstantComponents =
      DirtyStateComponentBit(DirtyStateComponent::kVertexConstants) |
      DirtyStateComponentBit(DirtyStateComponent::kPixelConstants) |
      DirtyStateComponentBit(DirtyStateComponent::kBooleanConstants);
  QuestLeanDraw& draw = arena.draws[arena.draw_count++];
  draw.targets = targets;
  draw.fixed = fixed;
  draw.material = material;
  draw.texset = texset;
  draw.streams = streamset;
  draw.lighting = lighting_object;
  draw.device = device;
  draw.args.fill(0);
  if (indexed) {
    for (uint32_t index = 0; index < 9; ++index) draw.args[index] = uint32_t(args[1 + index]);
    draw.wide_arg = args[10];
  } else {
    for (uint32_t index = 0; index < 5; ++index) draw.args[index] = uint32_t(args[1 + index]);
    draw.wide_arg = args[6];
  }
  draw.render_phase_object = phase_object;
  draw.vertex_constants = vertex_offset;
  draw.pixel_constants = pixel_offset;
  draw.vertex_constant_bytes = uint16_t(vertex_bytes);
  draw.pixel_constant_bytes = uint16_t(pixel_bytes);
  draw.vertex_booleans = shadow.booleans[0];
  draw.pixel_booleans = shadow.booleans[1];
  draw.info = hits | (producer.arena_slot << 8) | (producer.frame << 16);
  // The consumed dirty components (the old capture's), with the constant
  // components the worker's apply reports changed.
  draw.dirty_components = DirtyStateComponentMask(
      (command.dirty_components & ~kConstantComponents) | constants.changed);
  draw.type = uint8_t(command.type);
  draw.phase_flags =
      uint8_t((uint32_t(phase) & 0xFu) | (uint32_t(constants.drop ? kQuestLeanDrawDrop : 0) << 4));
  command.quest_lean_shadow = &draw;
  command.quest_draw_key = {targets->id, fixed->id, material->id, texset->id, streamset->id};
  ++counts[kQuestLeanBuildRecords];
  if (constants.drop) ++counts[kQuestLeanBuildDropRecords];
}

// ---------------------------------------------------------------------------
// Worker: ExpandLeanDraw and oracle O1
// ---------------------------------------------------------------------------

// The lean record as the canonical inputs of the old command after the
// worker's switch. Shaders resolve through the worker's registry (as the old
// path's Set* does); everything else comes from the record and its interned
// objects. Fields the old path derives on the worker are derived from the
// same inputs here (has_water, the hint words, the upload prefixes).
void Gta4NativeGraphicsSystem::ExpandLeanDraw(const QuestLeanDraw& lean,
                                              CanonicalDrawInputs& in) const {
  const QuestLeanMaterial& material = *lean.material;
  const NativeShader* vertex_shader =
      FindRegisteredShader(material.vertex_shader, ShaderStage::kVertex);
  const NativeShader* pixel_shader = FindRegisteredShader(material.pixel_shader, ShaderStage::kPixel);
  const NativeVertexDeclaration* declaration = material.declaration_resource.get();
  const CommandType type = CommandType(lean.type);

  in.type = uint32_t(type);
  in.kept = ((lean.phase_flags >> 4) & kQuestLeanDrawDrop) ? 0 : 1;
  in.arg_count = 0;
  const auto add = [&in](uint64_t value) {
    if (in.arg_count < in.args.size()) in.args[in.arg_count++] = value;
  };
  add(lean.device);
  const uint32_t narrow = type == CommandType::kDrawIndexedPrimitive ? 9u : 5u;
  for (uint32_t index = 0; index < narrow; ++index) add(lean.args[index]);
  add(lean.wide_arg);
  in.args_extra = 0;

  in.fixed_state_hash = lean.fixed->state_hash;
  in.captured_fixed_hash = lean.fixed->captured_hash;
  in.recorded_fixed_hash = lean.fixed->recorded_hash;
  // SnapshotDrawConstants sets the memo signature only past its worker-hash gate.
  in.memo_signature =
      REXCVAR_GET(gta4_native_worker_constant_hash) ? lean.fixed->memo_signature : 0;

  in.render_phase = uint32_t(lean.phase_flags & 0xFu);
  in.render_phase_object = lean.render_phase_object;
  in.dirty_components = lean.dirty_components;
  in.has_water = pixel_shader && pixel_shader->water_surface ? 1 : 0;
  in.temporal_composite_mode = 0;
  in.temporal_instance = 0;
  in.light_trace_id = lean.lighting->light_trace_id;
  in.light_trace_technique = lean.lighting->light_trace_technique;
  in.light_trace_mode = lean.lighting->light_trace_mode;
  in.half_scene_handle = 0;
  in.half_scene_generation = 0;
  in.environmental_hash = 0;
  in.environmental = 0;

  in.targets = lean.targets->descriptors;
  // SnapshotPipeline(command, true): a draw's pipeline_state carries the
  // captured RT/DS (a reused snapshot only when NativeSurfaceStateEqual) and
  // the Set*-stream DS trace words.
  in.state_targets = lean.targets->descriptors;
  in.depth_stencil_trace_wrapper = lean.targets->depth_stencil_trace_wrapper;
  in.depth_stencil_trace_caller = lean.targets->depth_stencil_trace_caller;

  in.used_texture_mask = material.used_texture_mask;
  in.vertex_texture_mask = vertex_shader ? vertex_shader->used_texture_mask : 0u;
  in.stage_count = 0;
  for (const QuestLeanTextureSet::Stage& stage : lean.texset->stages) {
    if (in.stage_count >= in.stages.size()) break;
    CanonicalDrawInputs::Stage& out = in.stages[in.stage_count++];
    out.stage = stage.stage;
    out.state_handle = stage.state_handle;
    out.handle = stage.handle;
    out.generation = stage.generation;
    out.packed_generation = stage.packed_generation;
    xenos::xe_gpu_texture_fetch_t fetch{};
    fetch.dword_0 = stage.fetch[0];
    fetch.dword_1 = stage.fetch[1];
    fetch.dword_2 = stage.fetch[2];
    fetch.dword_3 = stage.fetch[3];
    fetch.dword_4 = stage.fetch[4];
    fetch.dword_5 = stage.fetch[5];
    out.fetch_key = NativeTextureImageFetchKey(fetch);
    out.fetch = stage.fetch;
  }

  for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
    const quest_r112::StreamValues source = QuestLeanStreamAt(*lean.streams, stream);
    CanonicalDrawInputs::Stream& out = in.streams[stream];
    out.state_handle = source.state_handle;
    out.offset = source.offset;
    out.stride = source.stride;
    out.stride_words = source.stride_words;
    out.handle = source.handle;
    out.generation = source.generation;
    out.content_hash = source.content_hash;
  }
  in.index_state_handle = lean.streams->index_state_handle;
  in.index_handle = lean.streams->index_handle;
  in.index_generation = lean.streams->index_generation;
  in.index_content_hash = lean.streams->index_content_hash;

  in.has_shader_state = 1;
  in.vertex_booleans = lean.vertex_booleans;
  in.pixel_booleans = lean.pixel_booleans;
  // P3 (info bit 10): absolute offsets into the producer ring region.
  const uint8_t* constant_base = (lean.info & kQuestLeanInfoRingConstants)
                                     ? worker_constant_ring_.mapping
                                     : QuestLeanArenas()[(lean.info >> 8) & 3u].constants.get();
  const auto bank = [constant_base](CanonicalDrawInputs::Bank& out, const NativeShader* shader,
                                    size_t bank_size, uint32_t offset, uint32_t bytes) {
    out = {};
    out.prefix = NativeConstantUploadPrefix(shader, bank_size);
    out.available = constant_base && bytes >= out.prefix ? 1 : 0;
    out.bytes = out.available ? constant_base + offset : nullptr;
    out.guest_endian = false;
  };
  bank(in.vertex_bank, vertex_shader, kVertexConstantsSize, lean.vertex_constants,
       lean.vertex_constant_bytes);
  bank(in.pixel_bank, pixel_shader, kPixelConstantsSize, lean.pixel_constants,
       lean.pixel_constant_bytes);

  in.lighting = lean.lighting->lighting;

  in.vertex_shader = material.vertex_shader;
  in.pixel_shader = material.pixel_shader;
  in.declaration = material.declaration;
  in.vertex_shader_hash = vertex_shader ? vertex_shader->hash : uint64_t(0);
  in.vertex_input_hash = vertex_shader ? vertex_shader->input_signature_hash : uint64_t(0);
  in.pixel_shader_hash = pixel_shader ? pixel_shader->hash : uint64_t(0);
  in.declaration_hash = declaration ? declaration->content_hash : uint64_t(0);
  in.declaration_maximum_stream = declaration ? declaration->maximum_stream : 0u;
  // QuestWriteRecorderHints (T5 (b)/(d)/(e)) from the same inputs.
  in.required_streams = 0;
  in.stream_hashes_valid = 0;
  in.stream_declaration_hash = 0;
  in.stream_shader_hash = 0;
  const uint32_t pipeline_table = REXCVAR_GET(gta4_quest_pipeline_table);
  const uint32_t stream_table = REXCVAR_GET(gta4_quest_stream_table);
  const uint32_t hints = REXCVAR_GET(gta4_quest_recorder_hints);
  if ((pipeline_table || stream_table || hints) && vertex_shader && declaration) {
    if (stream_table) {
      in.stream_declaration_hash = declaration->content_hash;
      in.stream_shader_hash = vertex_shader->input_signature_hash;
      in.stream_hashes_valid = 1;
    }
    if (hints) {
      // GetRequiredVertexStreams.
      bool ok = true;
      uint32_t required = 0;
      for (const NativeVertexInput& input : vertex_shader->vertex_inputs) {
        const VertexElement* matching = nullptr;
        for (const VertexElement& element : declaration->elements) {
          if (ConvertVertexUsageToLocation(element.usage, element.usage_index) == input.location) {
            matching = &element;
            break;
          }
        }
        if (!matching) continue;
        if (matching->stream >= kVertexStreamCount) {
          ok = false;
          break;
        }
        required |= 1u << matching->stream;
      }
      in.required_streams = 0x80000000u | (ok ? required : 0x40000000u);
    }
  }
}

// The fields of one part that differ, "name=old/lean".
std::string Gta4NativeGraphicsSystem::QuestLeanO1Detail(size_t part,
                                                        const CanonicalDrawInputs& a,
                                                        const CanonicalDrawInputs& b) {
  std::string out;
  const auto field = [&out](std::string_view name, uint64_t old_value, uint64_t lean_value) {
    if (old_value != lean_value)
      out += fmt::format(" {}={:X}/{:X}", name, old_value, lean_value);
  };
  const auto stage_text = [](const CanonicalDrawInputs::Stage& stage) {
    return fmt::format("[{} st={:08X} h={:08X} gen={} packed={} fetch={:08X},{:08X},{:08X},{:08X},"
                       "{:08X},{:08X}]",
                       stage.stage, stage.state_handle, stage.handle, stage.generation,
                       stage.packed_generation, stage.fetch[0], stage.fetch[1], stage.fetch[2],
                       stage.fetch[3], stage.fetch[4], stage.fetch[5]);
  };
  const auto stream_text = [](const CanonicalDrawInputs::Stream& stream) {
    return fmt::format("[st={:08X}+{}:{}/{} h={:08X} gen={} hash={:016X}]", stream.state_handle,
                       stream.offset, stream.stride, stream.stride_words, stream.handle,
                       stream.generation, stream.content_hash);
  };
  switch (part) {
    case 0:  // args
      field("type", a.type, b.type);
      field("kept", a.kept, b.kept);
      field("count", a.arg_count, b.arg_count);
      for (uint32_t index = 0; index < std::max(a.arg_count, b.arg_count) && index < a.args.size();
           ++index) {
        field(fmt::format("a{}", index), a.args[index], b.args[index]);
      }
      field("extra", a.args_extra, b.args_extra);
      break;
    case 1:  // fixed
      field("state", a.fixed_state_hash, b.fixed_state_hash);
      field("captured", a.captured_fixed_hash, b.captured_fixed_hash);
      field("recorded", a.recorded_fixed_hash, b.recorded_fixed_hash);
      field("memo", a.memo_signature, b.memo_signature);
      break;
    case 2:  // phase
      field("phase", a.render_phase, b.render_phase);
      field("object", a.render_phase_object, b.render_phase_object);
      field("dirty", a.dirty_components, b.dirty_components);
      field("water", a.has_water, b.has_water);
      field("temporal-mode", a.temporal_composite_mode, b.temporal_composite_mode);
      field("temporal", a.temporal_instance, b.temporal_instance);
      field("trace", a.light_trace_id, b.light_trace_id);
      field("trace-technique", a.light_trace_technique, b.light_trace_technique);
      field("trace-mode", a.light_trace_mode, b.light_trace_mode);
      field("half", a.half_scene_handle, b.half_scene_handle);
      field("half-gen", a.half_scene_generation, b.half_scene_generation);
      field("env", a.environmental, b.environmental);
      field("env-hash", a.environmental_hash, b.environmental_hash);
      break;
    case 3:  // targets
      for (uint32_t target = 0; target < a.targets.size(); ++target) {
        if (std::memcmp(&a.targets[target], &b.targets[target], sizeof(SurfaceDescriptor)) != 0) {
          out += fmt::format(" {}{}={} / {}", target < kRenderTargetCount ? "rt" : "ds",
                             target < kRenderTargetCount ? target : 0u,
                             QuestLeanSurfaceText(a.targets[target]),
                             QuestLeanSurfaceText(b.targets[target]));
        }
      }
      for (uint32_t target = 0; target < a.state_targets.size(); ++target) {
        if (std::memcmp(&a.state_targets[target], &b.state_targets[target],
                        sizeof(SurfaceDescriptor)) != 0) {
          out += fmt::format(" state-{}{}={} / {}", target < kRenderTargetCount ? "rt" : "ds",
                             target < kRenderTargetCount ? target : 0u,
                             QuestLeanSurfaceText(a.state_targets[target]),
                             QuestLeanSurfaceText(b.state_targets[target]));
        }
      }
      field("ds-trace-wrapper", a.depth_stencil_trace_wrapper, b.depth_stencil_trace_wrapper);
      field("ds-trace-caller", a.depth_stencil_trace_caller, b.depth_stencil_trace_caller);
      break;
    case 4: {  // textures
      field("used", a.used_texture_mask, b.used_texture_mask);
      field("vs-used", a.vertex_texture_mask, b.vertex_texture_mask);
      field("stages", a.stage_count, b.stage_count);
      const uint32_t count = std::min(a.stage_count, b.stage_count);
      for (uint32_t index = 0; index < count; ++index) {
        const CanonicalDrawInputs::Stage& x = a.stages[index];
        const CanonicalDrawInputs::Stage& y = b.stages[index];
        if (x.stage != y.stage || x.state_handle != y.state_handle || x.handle != y.handle ||
            x.generation != y.generation || x.packed_generation != y.packed_generation ||
            x.fetch_key != y.fetch_key || x.fetch != y.fetch) {
          out += fmt::format(" stage {} / {}", stage_text(x), stage_text(y));
          break;
        }
      }
      break;
    }
    case 5:  // streams
      for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
        const CanonicalDrawInputs::Stream& x = a.streams[stream];
        const CanonicalDrawInputs::Stream& y = b.streams[stream];
        if (x.state_handle != y.state_handle || x.offset != y.offset || x.stride != y.stride ||
            x.stride_words != y.stride_words || x.handle != y.handle ||
            x.generation != y.generation || x.content_hash != y.content_hash) {
          out += fmt::format(" s{} {} / {}", stream, stream_text(x), stream_text(y));
          break;
        }
      }
      field("ib-state", a.index_state_handle, b.index_state_handle);
      field("ib", a.index_handle, b.index_handle);
      field("ib-gen", a.index_generation, b.index_generation);
      field("ib-hash", a.index_content_hash, b.index_content_hash);
      break;
    case 6: {  // constants
      field("has", a.has_shader_state, b.has_shader_state);
      field("vb", a.vertex_booleans, b.vertex_booleans);
      field("pb", a.pixel_booleans, b.pixel_booleans);
      const auto compare_bank = [&out, &field](const char* name, const CanonicalDrawInputs::Bank& x,
                                               const CanonicalDrawInputs::Bank& y) {
        field(fmt::format("{}-prefix", name), x.prefix, y.prefix);
        field(fmt::format("{}-available", name), x.available, y.available);
        if (!x.available || !y.available || !x.bytes || !y.bytes) return;
        // The first differing word, both in host order.
        const size_t size = std::min<size_t>(std::min(x.prefix, y.prefix), kVertexConstantsSize) &
                            ~size_t(3);
        std::array<uint8_t, kVertexConstantsSize> xs, ys;
        const auto host = [](const CanonicalDrawInputs::Bank& source, size_t bytes,
                             std::array<uint8_t, kVertexConstantsSize>& buffer) {
          if (source.guest_endian) CopyGuestWordsToHost(buffer.data(), source.bytes, bytes);
          else std::memcpy(buffer.data(), source.bytes, bytes);
        };
        host(x, size, xs);
        host(y, size, ys);
        for (size_t offset = 0; offset < size; offset += sizeof(uint32_t)) {
          uint32_t u, v;
          std::memcpy(&u, xs.data() + offset, sizeof(u));
          std::memcpy(&v, ys.data() + offset, sizeof(v));
          if (u != v) {
            out += fmt::format(" {}@{:#x}={:08X}/{:08X}", name, offset, u, v);
            break;
          }
        }
      };
      compare_bank("vs", a.vertex_bank, b.vertex_bank);
      compare_bank("ps", a.pixel_bank, b.pixel_bank);
      break;
    }
    case 7: {  // lighting
      const LightingContext& x = a.lighting;
      const LightingContext& y = b.lighting;
      field("occurrence", x.occurrence_id, y.occurrence_id);
      field("view", x.view_id, y.view_id);
      field("stage", uint32_t(x.stage), uint32_t(y.stage));
      field("role", uint32_t(x.role), uint32_t(y.role));
      field("source", uint32_t(x.source), uint32_t(y.source));
      field("function", x.source_function, y.source_function);
      field("record", x.record_address, y.record_address);
      field("view-address", x.view_address, y.view_address);
      field("selector-caller", x.selector_caller, y.selector_caller);
      field("selector", x.requested_selector, y.requested_selector);
      field("mode", x.requested_mode, y.requested_mode);
      field("technique", x.effective_technique, y.effective_technique);
      field("effective-mode", x.effective_mode, y.effective_mode);
      field("pass", x.pass, y.pass);
      field("stencil-expected", x.stencil_setup_expected, y.stencil_setup_expected);
      field("reserved", x.reserved, y.reserved);
      break;
    }
    case 8:  // hints
      field("vs", a.vertex_shader, b.vertex_shader);
      field("ps", a.pixel_shader, b.pixel_shader);
      field("decl", a.declaration, b.declaration);
      field("vs-hash", a.vertex_shader_hash, b.vertex_shader_hash);
      field("vs-inputs", a.vertex_input_hash, b.vertex_input_hash);
      field("ps-hash", a.pixel_shader_hash, b.pixel_shader_hash);
      field("decl-hash", a.declaration_hash, b.declaration_hash);
      field("decl-max", a.declaration_maximum_stream, b.declaration_maximum_stream);
      field("required", a.required_streams, b.required_streams);
      field("stream-valid", a.stream_hashes_valid, b.stream_hashes_valid);
      field("stream-decl", a.stream_declaration_hash, b.stream_declaration_hash);
      field("stream-shader", a.stream_shader_hash, b.stream_shader_hash);
      break;
    default:
      break;
  }
  return out.empty() ? std::string(" (no field differs: serialization bug)") : out;
}

// Oracle O1 for one record, on the worker: the old command right after its
// switch (old_kept) or at a constant-rejection drop (!old_kept). The sidecar
// is cleared: checked exactly once.
void Gta4NativeGraphicsSystem::QuestLeanCheckO1(NativeCommand& command, bool old_kept) {
  const QuestLeanDraw* lean = command.quest_lean_shadow;
  command.quest_lean_shadow = nullptr;
  if (!lean) return;
  if (!quest_lean_worker_) quest_lean_worker_ = std::make_shared<QuestLeanWorker>();
  QuestLeanWorker& worker = *quest_lean_worker_;
  auto& window = worker.window;
  ++window.checked;
  {  // Records vs checks of this lean frame (reconciled at its Present).
    const uint32_t slot = (lean->info >> 8) & (kQuestLeanArenaSlots - 1);
    const uint32_t frame = lean->info >> 16;
    if (worker.slot_frame[slot] != frame) {
      worker.slot_frame[slot] = frame;
      worker.slot_checked[slot] = 0;
    }
    ++worker.slot_checked[slot];
  }
  const bool lean_kept = !((lean->phase_flags >> 4) & kQuestLeanDrawDrop);
  if (!lean_kept || !old_kept) {
    if (lean_kept == old_kept) {
      ++window.both_dropped;
      return;
    }
    ++window.keepdrop;
    if (worker.keepdrop_logged < 8) {
      ++worker.keepdrop_logged;
      QuestLeanLog(fmt::format("lean O1 KEEP/DROP MISMATCH type={} seq={} old-kept={} lean-kept={}",
                               CommandTypeName(command.type), command.diagnostic_submit_sequence,
                               old_kept, lean_kept));
    }
    return;
  }
  CanonicalDrawInputs old_inputs;
  FillCanonicalDrawInputs(command, true, old_inputs);
  CanonicalDrawInputs lean_inputs;
  ExpandLeanDraw(*lean, lean_inputs);
  const CanonicalDrawDigestParts x = CanonicalDrawDigestOfInputs(old_inputs);
  const CanonicalDrawDigestParts y = CanonicalDrawDigestOfInputs(lean_inputs);
  const std::array<uint64_t, QuestLeanWorker::kParts> old_parts{
      x.args, x.fixed, x.phase, x.targets, x.textures, x.streams, x.constants, x.lighting, x.hints};
  const std::array<uint64_t, QuestLeanWorker::kParts> lean_parts{
      y.args, y.fixed, y.phase, y.targets, y.textures, y.streams, y.constants, y.lighting, y.hints};
  uint32_t differ = 0;
  for (size_t part = 0; part < old_parts.size(); ++part)
    if (old_parts[part] != lean_parts[part]) differ |= 1u << part;
  const uint32_t hits = lean->info & 0x3Fu;
  ++window.compared;
  for (uint32_t table = 0; table < kQuestLeanTableCount; ++table)
    if (hits & (1u << table)) ++window.hit_checked[table];
  if (lean->info & kQuestLeanInfoTexsetCrossFrame) ++window.texset_cross_frame;
  if (!differ) {
    ++window.matched;
    return;
  }
  ++window.mismatched;
  bool on_hit = false;
  for (size_t part = 0; part < old_parts.size(); ++part) {
    if (!(differ & (1u << part))) continue;
    ++window.parts[part];
    const int table = kQuestLeanPartTable[part];
    const bool part_on_hit = table >= 0 && (hits & (1u << uint32_t(table)));
    on_hit |= part_on_hit;
    const uint64_t total = worker.session.parts[part] + window.parts[part];
    if (worker.logged[part] >= 4 && total % 4096) continue;
    ++worker.logged[part];
    QuestLeanLog(fmt::format(
        "lean O1 MISMATCH part={} #{} {} type={} seq={} frame={} hits[t,f,m,x,s,l]={}{}{}{}{}{} "
        "ids t={} f={} m={} x={} s={} l={} |{}",
        kQuestLeanPartNames[part], total, part_on_hit ? "on-hit" : "on-miss",
        CommandTypeName(command.type), command.diagnostic_submit_sequence, lean->info >> 16,
        hits & 1, (hits >> 1) & 1, (hits >> 2) & 1, (hits >> 3) & 1, (hits >> 4) & 1,
        (hits >> 5) & 1, lean->targets->id, lean->fixed->id, lean->material->id, lean->texset->id,
        lean->streams->id, lean->lighting->id,
        QuestLeanO1Detail(part, old_inputs, lean_inputs)));
  }
  window.on_hit += on_hit ? 1 : 0;
}

// Every worker Present: releases the lean frame it closes (arena slot,
// interned objects), publishes the shader prefixes while on, reports ~5 s.
void Gta4NativeGraphicsSystem::QuestLeanOnWorkerPresent(const NativeCommand& present) {
  // gta4_quest_title_opt bit 1: the rest of the closing frame's constant-copy log, before the release below lets
  // the producer reopen its arena slot.
  if (present.quest_lean_frame) {
    const quest_topt::RingRange segment =
        quest_topt::SegmentRange(quest_lean_ring_base_, quest_lean_ring_segment_bytes_, kQuestLeanRingSegments,
                                 worker_constant_ring_.capacity, present.quest_lean_frame);
    TitleOptWorkerFrameEnd(QuestLeanArenas()[present.quest_lean_frame % kQuestLeanArenaSlots],
                           present.quest_lean_frame, worker_constant_ring_.mapping, segment.lo, segment.hi);
  }
  if (present.quest_lean_frame)
    quest_lean_worker_done_.store(present.quest_lean_frame, std::memory_order_release);
  const bool on = g_quest_lean_on.load(std::memory_order_relaxed);
  if (!on && !quest_lean_worker_ && !present.quest_lean_frame_records) return;
  if (!quest_lean_worker_) quest_lean_worker_ = std::make_shared<QuestLeanWorker>();
  QuestLeanWorker& worker = *quest_lean_worker_;
  if (present.quest_lean_frame) {
    // Every record of the frame this Present closes reached one of the three
    // O1 call sites before it (commands are processed in order).
    const uint32_t slot = present.quest_lean_frame % kQuestLeanArenaSlots;
    const uint32_t frame = present.quest_lean_frame & 0xFFFFu;
    const uint64_t checked = worker.slot_frame[slot] == frame ? worker.slot_checked[slot] : 0;
    const uint64_t records = present.quest_lean_frame_records;
    auto& window = worker.window;
    ++window.closed_frames;
    window.records += records;
    if (checked != records) {
      if (checked < records) window.lost += records - checked;
      else window.extra += checked - records;
      if (worker.lost_logged < 8) {
        ++worker.lost_logged;
        QuestLeanLog(fmt::format("lean O1 RECORDS LOST frame={} records={} checked={}",
                                 present.quest_lean_frame, records, checked));
      }
    }
    worker.slot_frame[slot] = QuestLeanWorker::kNoFrame;
    worker.slot_checked[slot] = 0;
  }
  if (on && !worker.published) {
    // Every registered shader's prefix; RegisterShader publishes new ones.
    {
      std::lock_guard lock(g_quest_lean_prefix_mutex);
      for (const auto& [handle, shader] : shader_handles_) {
        (void)handle;
        if (shader) g_quest_lean_prefixes[shader->hash] = shader->upload_constant_bytes;
      }
      g_quest_lean_prefix_generation.fetch_add(1, std::memory_order_release);
    }
    g_quest_lean_publish_prefixes.store(true, std::memory_order_relaxed);
    worker.published = true;
  }
  ++worker.window.frames;
  const uint64_t now = rex::chrono::Clock::QueryHostTickCount();
  const uint64_t frequency = rex::chrono::Clock::QueryHostTickFrequency();
  if (!worker.window_begin) worker.window_begin = now;
  const double seconds =
      frequency ? double(now - worker.window_begin) / double(frequency) : 0.0;
  if (on && seconds < kQuestLeanReportSeconds) return;

  // Producer counters (flushed at its Presents).
  std::array<uint64_t, kQuestLeanBuildCountCount> c{};
  for (size_t index = 0; index < c.size(); ++index)
    c[index] = g_quest_lean_build_counts[index].exchange(0, std::memory_order_relaxed);
  auto& window = worker.window;
  auto& session = worker.session;
  const uint64_t frames = c[kQuestLeanBuildFrames];
  const auto per = [frames](uint64_t value) { return QuestLeanPer(value, frames); };
  const uint64_t draws = c[kQuestLeanBuildDraws];
  std::string skips;
  for (size_t reason = kQuestLeanBuildSkipFirst; reason <= kQuestLeanBuildSkipLast; ++reason) {
    skips += fmt::format("{}{}={:.1f}", reason == kQuestLeanBuildSkipFirst ? "" : " ",
                         kQuestLeanSkipNames[reason - kQuestLeanBuildSkipFirst], per(c[reason]));
  }
  std::string tables;
  for (uint32_t table = 0; table < kQuestLeanTableCount; ++table) {
    const uint64_t hits = c[kQuestLeanBuildHitsFirst + table];
    const uint64_t misses = c[kQuestLeanBuildMissesFirst + table];
    tables += fmt::format("{}{}={:.1f}%/{}", table ? " " : "", kQuestLeanTableNames[table],
                          QuestLeanPercent(hits, hits + misses),
                          g_quest_lean_table_sizes[table].load(std::memory_order_relaxed));
  }
  QuestLeanLog(fmt::format(
      "lean: mode={} {:.1f}s frames={} skipped-frames={} | per frame: draws={:.0f} records={:.0f} "
      "({:.1f}%) drop-records={} | ineligible/frame: {} | hit%/size: {} superseded={} "
      "evicted={} | constants/frame: {:.0f} KB copies={:.0f} reuses={:.0f} full-banks={:.0f} | "
      "view/frame: notes={:.0f} regs={:.1f} resets={} markers={:.0f}",
      on ? 1 : 0, seconds, frames, c[kQuestLeanBuildFramesSkipped], per(draws),
      per(c[kQuestLeanBuildRecords]), QuestLeanPercent(c[kQuestLeanBuildRecords], draws),
      c[kQuestLeanBuildDropRecords], skips, tables, c[kQuestLeanBuildSuperseded],
      c[kQuestLeanBuildEvicted], per(c[kQuestLeanBuildConstantBytes]) / 1024.0,
      per(c[kQuestLeanBuildConstantCopies]), per(c[kQuestLeanBuildConstantReuses]),
      per(c[kQuestLeanBuildConstantFullBanks]), per(c[kQuestLeanBuildViewNotes]),
      per(c[kQuestLeanBuildViewRegistrations]), c[kQuestLeanBuildViewResets],
      per(c[kQuestLeanBuildPhaseMarkers])));

  // P3 (mode 2): the producer's live-capture counters ("lean3:"). The worker
  // expansion and its check O1 report on their own lines.
  {
    std::array<uint64_t, kQuestLean3CountCount> l{};
    bool any = false;
    for (size_t index = 0; index < l.size(); ++index) {
      l[index] = g_quest_lean3_counts[index].exchange(0, std::memory_order_relaxed);
      any |= l[index] != 0;
    }
    const uint32_t mode = g_quest_lean_mode.load(std::memory_order_relaxed);
    const uint64_t ring_max = g_quest_lean3_ring_max.exchange(0, std::memory_order_relaxed);
    for (size_t index = 0; index < l.size(); ++index) worker.producer_session[index] += l[index];
    if (any || mode == 2) {
      const uint64_t frames3 = l[kQuestLean3Frames];
      const auto per3 = [frames3](uint64_t value) { return QuestLeanPer(value, frames3); };
      std::string skips3;
      for (size_t reason = kQuestLean3SkipFirst; reason <= kQuestLean3SkipLast; ++reason) {
        skips3 += fmt::format("{}{}={:.1f}", reason == kQuestLean3SkipFirst ? "" : " ",
                              kQuestLean3SkipNames[reason - kQuestLean3SkipFirst], per3(l[reason]));
      }
      std::string tables3;
      for (uint32_t table = 0; table < kQuestLeanTableCount; ++table) {
        const uint64_t hits = l[kQuestLean3HitsFirst + table];
        const uint64_t misses = l[kQuestLean3MissesFirst + table];
        tables3 += fmt::format("{}{}={:.1f}%", table ? " " : "", kQuestLeanTableNames[table],
                               QuestLeanPercent(hits, hits + misses));
      }
      QuestLeanLog(fmt::format(
          "lean3: mode={} refused={:#x} frames={} not-live={} refused-frames={} | per frame: "
          "draws={:.0f} records={:.0f} ({:.1f}%) | ineligible/frame: {} | hit%: {} transient={} "
          "volatile={} superseded={} repins/frame={:.1f} | carriers/frame: old={:.1f} "
          "flush={:.1f} present={:.2f} lock={:.2f} | ring/frame: {:.0f} KB max={} KB "
          "copies={:.0f} reuses={:.0f} WAITS={} fence-skips={} | dirty: deliveries/frame={:.1f} "
          "restores={} pending-at-present={} | audit: sampled={} records={} REJECTS={} "
          "race={} transient={} old-checks={}",
          mode, g_quest_lean3_refused.load(std::memory_order_relaxed), frames3,
          l[kQuestLean3FramesNotLive], l[kQuestLean3RefusedFrames], per3(l[kQuestLean3Draws]),
          per3(l[kQuestLean3Records]),
          QuestLeanPercent(l[kQuestLean3Records], l[kQuestLean3Draws]), skips3, tables3,
          l[kQuestLean3TransientSets], l[kQuestLean3VolatileStreamsets], l[kQuestLean3Superseded],
          per3(l[kQuestLean3Repins]), per3(l[kQuestLean3CarriersOld]),
          per3(l[kQuestLean3CarriersFlush]), per3(l[kQuestLean3CarriersPresent]),
          per3(l[kQuestLean3CarriersLock]), per3(l[kQuestLean3RingBytes]) / 1024.0,
          ring_max >> 10, per3(l[kQuestLean3RingCopies]), per3(l[kQuestLean3RingReuses]),
          l[kQuestLean3RingWaits], l[kQuestLean3FenceSkips], per3(l[kQuestLean3DirtyDeliveries]),
          l[kQuestLean3DirtyRestores], l[kQuestLean3PendingAtPresent],
          l[kQuestLean3AuditEligible], l[kQuestLean3Audited], l[kQuestLean3AuditRejects],
          l[kQuestLean3AuditRace],
          l[kQuestLean3AuditEligible] - std::min(l[kQuestLean3AuditEligible],
                                                 l[kQuestLean3Audited] + l[kQuestLean3AuditRejects] +
                                                     l[kQuestLean3AuditRace]),
          l[kQuestLean3OldChecks]));
      // The capture's fast paths (inline share of the buffers a built stream
      // set needed; DELTA-XCHECK must stay 0).
      const uint64_t memo_hits = l[kQuestLean3BufMemoHits];
      const uint64_t captures = l[kQuestLean3BufCaptures];
      QuestLeanLog(fmt::format(
          "lean3 p3b: per frame: stream-sets made={:.0f} rebuilds={:.2f} buffers inline={:.0f} "
          "captured={:.0f} ({:.1f}% inline) | texset-mru={:.0f} targets-raw={:.0f} | dirty-runs "
          "checked={} DELTA-XCHECK={}",
          per3(l[kQuestLean3StreamSetsMade]), per3(l[kQuestLean3StreamRebuilds]), per3(memo_hits),
          per3(captures), QuestLeanPercent(memo_hits, memo_hits + captures),
          per3(l[kQuestLean3TexsetMru]), per3(l[kQuestLean3TargetsRaw]),
          l[kQuestLean3DeltaChecked], l[kQuestLean3DeltaXcheck]));
    }
  }

  // P3 (mode 2): the worker expansion ("lean3 worker:") and its check O1
  // ("lean3 O1:"), per worker Present of this window, and the session.
  {
    auto& w = worker.live;
    auto& s = worker.live_session;
    const uint64_t lazy = g_quest_lean_lazy_materializes.exchange(0, std::memory_order_relaxed);
    const uint64_t ring_checked = g_quest_lean3_ring_checked.exchange(0, std::memory_order_relaxed);
    const uint64_t ring_mismatches =
        g_quest_lean3_ring_mismatches.exchange(0, std::memory_order_relaxed);
    const uint64_t ring_late_checked =
        g_quest_lean3_ring_late_checked.exchange(0, std::memory_order_relaxed);
    const uint64_t ring_late = g_quest_lean3_ring_late_overwrites.exchange(0, std::memory_order_relaxed);
    const uint64_t old_checked = g_quest_lean3_old_bank_checked.exchange(0, std::memory_order_relaxed);
    const uint64_t old_mismatches =
        g_quest_lean3_old_bank_mismatches.exchange(0, std::memory_order_relaxed);
    std::array<uint64_t, 4> o7{};
    for (size_t index = 0; index < o7.size(); ++index)
      o7[index] = g_quest_lean3_o7[index].exchange(0, std::memory_order_relaxed);
    worker.ring_checked_session += ring_checked;
    worker.ring_mismatch_session += ring_mismatches;
    worker.ring_late_checked_session += ring_late_checked;
    worker.ring_late_session += ring_late;
    worker.old_bank_checked_session += old_checked;
    worker.old_bank_mismatch_session += old_mismatches;
    for (size_t index = 0; index < o7.size(); ++index) worker.o7_session[index] += o7[index];
    bool any = lazy || ring_checked || ring_mismatches || ring_late_checked || old_checked;
    for (const uint64_t value : o7) any |= value != 0;
    for (const uint64_t value : w) any |= value != 0;
    if (any || g_quest_lean_mode.load(std::memory_order_relaxed) == 2) {
      for (size_t index = 0; index < w.size(); ++index) s[index] += w[index];
      const uint64_t frames_w = worker.window.frames;
      const auto per_w = [frames_w](uint64_t value) { return QuestLeanPer(value, frames_w); };
      QuestLeanLog(fmt::format(
          "lean3 worker: frames={} | per frame: spans={:.1f} flush={:.1f} records={:.0f} "
          "expanded={:.0f} | STALE={} DEAD={} XCHECK-STATE={} XCHECK-PHASE={} XCHECK-CONST={} "
          "PREFIX-SHORT={} PENDING-CLAMP={} PENDING-SPLIT={} | shader-state new/frame={:.0f} "
          "reused/frame={:.0f} | versions new/frame={:.0f} reused/frame={:.0f} | "
          "lazy-materializes={} | ring-check lean={} MISMATCHES={} late={} LATE-OVERWRITES={} | "
          "old-bank checked={} MISMATCHES={} | O7 frames={} ORDER={} LEAK={} COUNT={} | "
          "session expanded={} stale={} dead={} xcheck={}/{}/{} prefix-short={} pending={}/{}",
          frames_w, per_w(w[kQuestLean3WSpans]), per_w(w[kQuestLean3WFlushCarriers]),
          per_w(w[kQuestLean3WRecords]), per_w(w[kQuestLean3WExpanded]), w[kQuestLean3WStale],
          w[kQuestLean3WDead], w[kQuestLean3WXcheckState], w[kQuestLean3WXcheckPhase],
          w[kQuestLean3WXcheckConst], w[kQuestLean3WPrefixShort], w[kQuestLean3WPendingClamp],
          w[kQuestLean3WPendingSplit], per_w(w[kQuestLean3WShaderNew]),
          per_w(w[kQuestLean3WShaderReused]), per_w(w[kQuestLean3WVersionsNew]),
          per_w(w[kQuestLean3WVersionsReused]), lazy, ring_checked, ring_mismatches,
          ring_late_checked, ring_late, old_checked, old_mismatches, o7[0], o7[1], o7[2], o7[3],
          s[kQuestLean3WExpanded], s[kQuestLean3WStale], s[kQuestLean3WDead],
          s[kQuestLean3WXcheckState], s[kQuestLean3WXcheckPhase], s[kQuestLean3WXcheckConst],
          s[kQuestLean3WPrefixShort], s[kQuestLean3WPendingClamp], s[kQuestLean3WPendingSplit]));
      std::string audit_parts;
      for (size_t part = 0; part < QuestLeanWorker::kParts; ++part) {
        audit_parts += fmt::format("{}{}={}", part ? " " : "", kQuestLeanPartNames[part],
                                   w[kQuestLean3WAuditPartsFirst + part]);
      }
      // ok only with every gate of the session at 0: the worker's, LOST /
      // EXTRA (the records each closed lean frame announced vs the
      // expansions), the producer's (audit rejects = a keep/drop divergence,
      // fence skips, shader mirror), the recorder's ring checks, the old-bank
      // check and O7; VACUOUS below 50 % audit coverage of the sampled records
      // or with ring_validate on and nothing checked.
      const auto& p = worker.producer_session;
      std::string verdict3 = "ok";
      if (s[kQuestLean3WAuditMismatched] || s[kQuestLean3WAuditMissing] || s[kQuestLean3WStale] ||
          s[kQuestLean3WDead] || s[kQuestLean3WXcheckState] || s[kQuestLean3WXcheckPhase] ||
          s[kQuestLean3WXcheckConst] || s[kQuestLean3WPrefixShort] ||
          s[kQuestLean3WPendingClamp] || s[kQuestLean3WPendingSplit] ||
          worker.session.lost + worker.window.lost || worker.session.extra + worker.window.extra ||
          p[kQuestLean3AuditRejects] || p[kQuestLean3FenceSkips] || p[kQuestLean3RingWaits] ||
          p[kQuestLean3SkipShaders] || p[kQuestLean3DeltaXcheck] || worker.ring_mismatch_session ||
          worker.ring_late_session ||
          worker.old_bank_mismatch_session || worker.o7_session[1] || worker.o7_session[2] ||
          worker.o7_session[3]) {
        verdict3 = "FAIL";
      } else if (!s[kQuestLean3WAudited]) {
        verdict3 = "VACUOUS(no audited records)";
      } else if (s[kQuestLean3WAudited] * 2 < p[kQuestLean3AuditEligible]) {
        verdict3 = fmt::format("VACUOUS(audited {} of {} sampled)", s[kQuestLean3WAudited],
                               p[kQuestLean3AuditEligible]);
      } else if (REXCVAR_GET(gta4_native_worker_constant_ring_validate) &&
                 !worker.ring_checked_session) {
        verdict3 = "VACUOUS(ring-check: nothing checked)";
      } else if ((p[kQuestLean3BufMemoHits] && !s[kQuestLean3WAuditStreamsMemo]) ||
                 (p[kQuestLean3TexsetMru] && !s[kQuestLean3WAuditTexsetMru]) ||
                 (p[kQuestLean3TargetsRaw] && !s[kQuestLean3WAuditTargetsRaw])) {
        // P3b: a fast path used but never under the audit.
        verdict3 = "VACUOUS(no audited inline-buffer / texset-mru / targets-raw records)";
      } else if (p[kQuestLean3XfHits] && !s[kQuestLean3WAuditXf]) {
        // S4 X: step-3 touches used but no such record compared by the worker.
        verdict3 = "VACUOUS(no audited X step-3 records)";
      }
      QuestLeanLog(fmt::format(
          "lean3 O1: audited={} matched={} MISMATCHED={} [{}] missing={} | session audited={} "
          "of sampled={} MISMATCHED={} missing={} LOST={} EXTRA={} audit-rejects={} "
          "fence-skips={} shaders={} ring-mismatches={} late-overwrites={} old-bank={}/{} "
          "o7={}/{}/{} of {} delta-xcheck={} | session audited on-hit: streams={} "
          "streams-inline={} texset-mru={} targets-raw={} xf={}/{}/{} | {}",
          w[kQuestLean3WAudited], w[kQuestLean3WAuditMatched], w[kQuestLean3WAuditMismatched],
          audit_parts, w[kQuestLean3WAuditMissing], s[kQuestLean3WAudited],
          p[kQuestLean3AuditEligible], s[kQuestLean3WAuditMismatched],
          s[kQuestLean3WAuditMissing], worker.session.lost + worker.window.lost,
          worker.session.extra + worker.window.extra, p[kQuestLean3AuditRejects],
          p[kQuestLean3FenceSkips], p[kQuestLean3SkipShaders], worker.ring_mismatch_session,
          worker.ring_late_session, worker.old_bank_mismatch_session,
          worker.old_bank_checked_session, worker.o7_session[1], worker.o7_session[2],
          worker.o7_session[3], worker.o7_session[0], p[kQuestLean3DeltaXcheck],
          s[kQuestLean3WAuditStreamsHit], s[kQuestLean3WAuditStreamsMemo],
          s[kQuestLean3WAuditTexsetMru], s[kQuestLean3WAuditTargetsRaw], s[kQuestLean3WAuditXf],
          p[kQuestLean3AuditXf], p[kQuestLean3XfHits], verdict3));
      w.fill(0);
    }
  }

  // O1: this window and the session (since the worker state was created).
  session.frames += window.frames;
  session.checked += window.checked;
  session.matched += window.matched;
  session.mismatched += window.mismatched;
  session.keepdrop += window.keepdrop;
  session.both_dropped += window.both_dropped;
  session.on_hit += window.on_hit;
  session.compared += window.compared;
  session.texset_cross_frame += window.texset_cross_frame;
  session.closed_frames += window.closed_frames;
  session.records += window.records;
  session.lost += window.lost;
  session.extra += window.extra;
  std::string parts;
  for (size_t part = 0; part < QuestLeanWorker::kParts; ++part) {
    session.parts[part] += window.parts[part];
    parts += fmt::format("{}{}={}", part ? " " : "", kQuestLeanPartNames[part], window.parts[part]);
  }
  // Compared records that rode on a hit, per table (window %, session count).
  std::string hit_checked;
  for (uint32_t table = 0; table < kQuestLeanTableCount; ++table) {
    session.hit_checked[table] += window.hit_checked[table];
    hit_checked += fmt::format("{}{}={:.1f}%/{}", table ? " " : "", kQuestLeanTableNames[table],
                               QuestLeanPercent(window.hit_checked[table], window.compared),
                               session.hit_checked[table]);
  }
  // A miss copies the old capture's result: O1 proves a key only on its hits.
  std::string coverage;
  for (const uint32_t table : {uint32_t(kQuestLeanTableFixed), uint32_t(kQuestLeanTableMaterial),
                               uint32_t(kQuestLeanTableTexset), uint32_t(kQuestLeanTableStreams)}) {
    const uint64_t hits = session.hit_checked[table];
    if (hits < kQuestLeanMinHitChecks || hits * 100 < session.compared * kQuestLeanMinHitPercent) {
      coverage += fmt::format("{}{}={:.1f}%/{}", coverage.empty() ? "" : " ",
                              kQuestLeanTableNames[table],
                              QuestLeanPercent(hits, session.compared), hits);
    }
  }
  std::string verdict = "ok";
  if (session.mismatched || session.keepdrop || session.lost || session.extra) {
    verdict = "FAIL";
  } else if (!session.checked) {
    verdict = "VACUOUS(no-records)";
  } else if (draws && c[kQuestLeanBuildRecords] * 2 < draws) {
    verdict = fmt::format("VACUOUS(records {:.0f}% of draws)",
                          QuestLeanPercent(c[kQuestLeanBuildRecords], draws));
  } else if (!coverage.empty()) {
    verdict = fmt::format("VACUOUS(hit-checked below {}%/{}: {})", kQuestLeanMinHitPercent,
                          kQuestLeanMinHitChecks, coverage);
  }
  QuestLeanLog(fmt::format(
      "lean O1: checked={} compared={} matched={} MISMATCHED={} [{}] on-hit={} keep/drop={} "
      "both-dropped={} | hit-checked {} texset-xf={} | frames-closed={} records={} LOST={} "
      "EXTRA={} | session checked={} compared={} MISMATCHED={} keep/drop={} LOST={} EXTRA={} "
      "texset-xf={} | {}",
      window.checked, window.compared, window.matched, window.mismatched, parts, window.on_hit,
      window.keepdrop, window.both_dropped, hit_checked, window.texset_cross_frame,
      window.closed_frames, window.records, window.lost, window.extra, session.checked,
      session.compared, session.mismatched, session.keepdrop, session.lost, session.extra,
      session.texset_cross_frame, verdict));
  window = {};
  worker.window_begin = now;
  if (!on) {
    g_quest_lean_publish_prefixes.store(false, std::memory_order_relaxed);
    quest_lean_worker_.reset();
  }
}

// ===========================================================================
// P3 (gta4_quest_lean 2): live lean capture, producer side (the worker expansion is the other half)
// ===========================================================================
//
// Eligible draws are captured only by QuestLeanCaptureLive: no
// ValidateAndCopyCommand, no NativeCommand, nothing queued. Phase A decides
// without any side effect (a failure leaves the draw to the old path,
// unchanged); phase B interns and captures (only idempotent cache fills, pins
// and protection stamps: a fallback after it is safe, the old path then hits
// the same caches); phase C commits and cannot fail.
//
// Interface for the worker expansion (implementer 2):
//  * A record (QuestLeanDraw) lives in QuestLeanArenas()[slot].draws[i]; its
//    span rides on the first queued command after it (NativeCommand::
//    quest_lean_span: an old command, the closing Present, a TextureLock, or a
//    kQuestLeanFlushCommand carrier). Spans of one slot are contiguous and in
//    queue order; the Present closing lean frame F carries quest_lean_frame F
//    and quest_lean_frame_records (all records of F, every span included).
//  * arena.pending_offset[i]: the offset into the CARRIER's pending_state the
//    worker must have applied before expanding record i (then the rest
//    before the carrier itself).
//  * info: bits 0-5 table hits, 6 texset cross-frame, 7 audited (arena.audit[i]
//    holds the old capture of the same title command: ValidateAndCopyCommand
//    with complete VS/PS banks and booleans; take it over and destroy it),
//    8-9 arena slot, 10 ring constants (vertex_constants / pixel_constants are
//    absolute byte offsets into worker_constant_ring_, host order, 64-byte
//    aligned, *_constant_bytes long; fenced until the GPU completed the lean
//    frame), 11 transient texset, 12 captured with gta4_quest_raw_refs 2
//    (expansion: owning refs; else raw refs), 13 (P3b, informational) stream
//    set built with inline fast-path buffers, 14 (P3b) texset MRU hit, 15
//    (P3b) targets raw-input hit, 16-31 frame. Stream sets keep weak references only when built with
//    bit 12 (a record with bit 12 never uses a set built without them).
//  * arena.ring_hash[2 i + 0/1]: XXH3 of the VS / PS ring bytes (only while
//    gta4_native_worker_constant_ring_validate was latched; else 0).
//  * texset stages / stream sets carry the captured resource pointer: it is
//    pinned in the producer pin frame open at the record's capture (or an
//    older one carried by the same or an earlier queued command), so it is
//    alive at the carrier's intake; generations are in the producer
//    protection set of the carrier's quest_protection_epoch (the worker must
//    not release that epoch before the expansion retained the commands:
//    ReleaseQuestProducerProtection cap, plan P3).
//  * The drop flag is never set: a draw whose constant bank state the
//    shadow does not know goes to the old path.
//  * dirty_components: the old capture's rules (TouchedComponents, words 2-4),
//    with the constant bits replaced by what changed in the device's shadow.
//  * kQuestLeanFlushCommand: empty bytes, pending_state, quest_pins,
//    quest_protection_epoch and quest_lean_state_* like any queued command;
//    no switch case (never retained).
//  * The worker half (end of this file): RenderWorkerMain, right after
//    finish_assembly, expands the span (interleaving the carrier's
//    pending_state), retains each expansion, then applies the rest of the
//    pending_state (kQuestLeanWorkerExpandsSpans).

void Gta4NativeGraphicsSystem::ApplyWorkerDepthClamp(NativeFixedFunctionState& fixed,
                                                     uint32_t active_color_target_mask,
                                                     const LightingContext& lighting) {
  // The render worker's draw case (RenderWorkerMain, kDraw*) calls this too:
  // one source for mode 0, the lean fixed objects and the audit.
  const NativeStencilVolumeDepthState stencil_volume_state{
      .depth_enable = fixed.depth_enable,
      .depth_write_enable = fixed.depth_write_enable,
      .stencil_enable = fixed.stencil_enable,
      .two_sided_stencil = fixed.two_sided_stencil,
      .cull_mode = fixed.cull_mode,
      .active_color_write =
          AnyNativeColorWriteEnabledForTargets(fixed.color_write_mask, active_color_target_mask),
      .stencil_depth_fail = fixed.stencil_depth_fail,
      .stencil_pass = fixed.stencil_pass,
      .stencil_write_mask = fixed.stencil_write_mask,
      .ccw_stencil_depth_fail = fixed.ccw_stencil_depth_fail,
      .ccw_stencil_pass = fixed.ccw_stencil_pass,
      .back_stencil_write_mask = fixed.back_stencil_write_mask,
  };
  fixed.depth_clamp_enable =
      ShouldEnableNativeDepthClampForDraw(fixed.depth_clamp_enable != 0,
                                          IsLocalStencilSetup(lighting), stencil_volume_state)
          ? 1u
          : 0u;
  const uint32_t forced_clamp = REXCVAR_GET(gta4_native_debug_force_depth_clamp);
  if (forced_clamp == 2 || (forced_clamp == 1 && !active_color_target_mask))
    fixed.depth_clamp_enable = 1u;
}

// At a captured Present (before P1's latch, which resets the envelope flag):
// 2 when every precondition of live capture holds, else 1 (P2's shadow) with
// the reasons logged when they change.
uint32_t Gta4NativeGraphicsSystem::QuestLeanLatchMode(uint32_t requested) {
  QuestLeanProducer* producer = quest_lean_producer_.get();
  uint32_t refused = 0;
  if (!kQuestLeanWorkerExpandsSpans) refused |= kQuestLean3RefuseWorker;
  if (!quest_lean_ring_armed_.load(std::memory_order_acquire)) refused |= kQuestLean3RefuseRing;
  if (!producer || !producer->complete) refused |= kQuestLean3RefuseMirror;
  // Latched by EndCapturePinFrame for the frame that starts now: the pin
  // frames must travel to the worker (raw_mode 1/2), which keeps them until
  // the frame holding the expanded commands is cleared.
  if (!capture_pins_enabled_ || (capture_pins_raw_mode_ != 1 && capture_pins_raw_mode_ != 2))
    refused |= kQuestLean3RefusePins;
  if (!REXCVAR_GET(gta4_quest_producer_stamped_protection)) refused |= kQuestLean3RefuseProtection;
  if (REXCVAR_GET(gta4_quest_lean_state) == 1) refused |= kQuestLean3RefuseState;
  // (worker_constant_hash: without it expansions never get ring offsets and
  // every lean draw materializes lazily on the recorder.)
  if (!REXCVAR_GET(gta4_native_coalesce_state_commands) ||
      !REXCVAR_GET(gta4_native_partial_constant_upload) ||
      !REXCVAR_GET(gta4_native_worker_constant_ring) ||
      !REXCVAR_GET(gta4_native_worker_constant_hash) ||
      !worker_ring_valid_.load(std::memory_order_acquire)) {
    refused |= kQuestLean3RefuseConfig;
  }
  {
    using rex::diagnostics::Category;
    if (CachedDiagnosticsEnabled(Category::kNativeTrace) ||
        CachedDiagnosticsEnabled(Category::kNativeProbes) ||
        CachedDiagnosticsEnabled(Category::kNativeTranslucency) ||
        CachedDiagnosticsEnabled(Category::kNativeProfiler) ||
        CachedDiagnosticsEnabled(Category::kTransition) ||
        CachedDiagnosticsEnabled(Category::kGuestHooks) || quest_lean_state_envelope_seen_ ||
        quest_lean::State().hook_armed.load(std::memory_order_relaxed) ||
        EmissionTraceConfig().pipeline ||
        REXCVAR_GET(gta4_native_state_transport) == "snapshot") {
      refused |= kQuestLean3RefuseDiagnostics;
    }
  }
  g_quest_lean3_refused.store(refused, std::memory_order_relaxed);
  if (producer && refused != producer->refused) {
    producer->refused = refused;
    QuestLeanLog(fmt::format(
        "lean3: mode 2 {} (worker={} ring={} mirror={} pins={} protection={} state={} config={} "
        "diagnostics={})",
        refused ? "REFUSED, latched 1" : "latched", (refused & kQuestLean3RefuseWorker) != 0,
        (refused & kQuestLean3RefuseRing) != 0,
        (refused & kQuestLean3RefuseMirror) != 0, (refused & kQuestLean3RefusePins) != 0,
        (refused & kQuestLean3RefuseProtection) != 0, (refused & kQuestLean3RefuseState) != 0,
        (refused & kQuestLean3RefuseConfig) != 0, (refused & kQuestLean3RefuseDiagnostics) != 0));
  }
  if (!refused) return requested;
  if (producer) ++producer->counts3[kQuestLean3RefusedFrames];
  return 1;
}

// QuestLeanBeginProducerFrame of a mode-2 frame whose arena slot opened: the
// side arrays, the ring segment behind its fence, the frame's latches.
void Gta4NativeGraphicsSystem::QuestLeanBeginLiveFrame(QuestLeanProducer& producer,
                                                       QuestLeanArena& arena) {
  if (!quest_lean_ring_armed_.load(std::memory_order_acquire) ||
      !worker_ring_valid_.load(std::memory_order_acquire) || !quest_lean_ring_segment_bytes_) {
    return;
  }
  if (!arena.pending_offset) {
    arena.pending_offset.reset(new uint32_t[kQuestLeanArenaDraws]);
    arena.ring_hash.reset(new uint64_t[size_t(kQuestLeanArenaDraws) * 2]);
    arena.audit.reset(new NativeCommandPool<NativeCommand>::Owner[kQuestLeanArenaDraws]);
    arena.pin_serial.reset(new uint64_t[kQuestLeanArenaDraws]);
  }
  // The segment this frame writes was last written by the frame 8 lean frames
  // back: its GPU work must have completed (the recorder publishes completed
  // lean frames when it reaps a frame slot). Expected never to be pending.
  // Never blocks (this runs under command_capture_mutex_, on the game
  // thread): a pending segment sends the whole frame to the old path,
  // counted as WAITS and fence-skips (both gates must stay 0).
  const uint32_t frame = producer.frame;
  const uint32_t segment = frame % kQuestLeanRingSegments;
  const uint32_t needed = producer.ring_seg_frame[segment];
  const uint32_t done = quest_lean_ring_completed_.load(std::memory_order_acquire);
  if (needed && !(done && int32_t(done - needed) >= 0)) {
    ++producer.counts3[kQuestLean3RingWaits];
    ++producer.counts3[kQuestLean3FenceSkips];
    return;  // the whole frame goes to the old path
  }
  uint8_t* const mapping = worker_constant_ring_.mapping;
  if (!mapping) return;
  producer.ring_seg_frame[segment] = frame;
  producer.ring_mapping = mapping;
  producer.ring_segment_offset =
      quest_lean_ring_base_ + uint64_t(segment) * quest_lean_ring_segment_bytes_;
  producer.ring_segment_bytes = quest_lean_ring_segment_bytes_;
  producer.ring_cursor = 0;
  producer.frame_ring_full = false;
  producer.frame_ring_bytes = 0;
  producer.audit_every = REXCVAR_GET(gta4_quest_lean_audit);
  producer.audit_frame = producer.audit_every != 0;
  producer.ring_validate = REXCVAR_GET(gta4_native_worker_constant_ring_validate);
  producer.streams_hit_ok = REXCVAR_GET(gta4_native_buffer_validation_per_frame);
  producer.flush_every = std::max<uint32_t>(1, REXCVAR_GET(gta4_quest_lean_flush));
#if defined(__ANDROID__)
  // Live lean records mostly travel on their own flush command. Only
  // change the default interval, and keep audit runs at their usual cadence.
  if (producer.flush_every == 32 && !producer.audit_frame)
    producer.flush_every = quest_sw_distance::StageLimit(
        quest_sw_distance::percent.load(std::memory_order_relaxed));
#endif
  // The per-group masks while the recorder wants them. The slot's worker is done with
  // it (it reopened), so the side array may be created here.
  producer.nd_masks = g_quest_nd_masks_wanted.load(std::memory_order_relaxed) != 0;
  if (producer.nd_masks && !arena.nd_masks)
    arena.nd_masks.reset(new QuestLeanNdMasks[kQuestLeanArenaDraws]);
  // gta4_quest_title_opt bit 1: the slot's log (the worker finished the slot's previous frame).
  TitleOptBeginLiveFrame(arena, kQuestLeanArenaDraws);
  producer.live = true;
  arena.live = true;
}

// The recorder's submission of the active frame slot: the lean frame it
// records (FinishPresent), 0 for a TextureLock flush (the Present's later
// submission covers it). A stamp still pending on the slot is merged (the
// newer submission completes after it).
void Gta4NativeGraphicsSystem::QuestLeanRingStampSubmission(uint32_t slot, uint64_t submission) {
  static_assert(NativeFrameContextRing::kSlotCount == 2);
  if (slot >= quest_lean_slot_frame_.size()) return;
  const uint32_t frame = recording_lean_frame_.exchange(0, std::memory_order_relaxed);
  const uint32_t existing = quest_lean_slot_frame_[slot].load(std::memory_order_relaxed);
  uint32_t value = frame;
  if (existing && (!frame || int32_t(existing - frame) > 0)) value = existing;
  if (!value) return;
  quest_lean_slot_submission_[slot].store(submission, std::memory_order_relaxed);
  quest_lean_slot_frame_[slot].store(value, std::memory_order_release);
}

// After a frame slot's GPU wait succeeded: every stamped lean frame whose
// submission completed releases its ring segment (atomic max by serial).
void Gta4NativeGraphicsSystem::QuestLeanRingPublishCompleted(uint64_t completed_submission) {
  bool advanced = false;
  for (size_t slot = 0; slot < quest_lean_slot_frame_.size(); ++slot) {
    const uint32_t frame = quest_lean_slot_frame_[slot].load(std::memory_order_acquire);
    if (!frame) continue;
    if (quest_lean_slot_submission_[slot].load(std::memory_order_relaxed) > completed_submission)
      continue;
    quest_lean_slot_frame_[slot].store(0, std::memory_order_relaxed);
    uint32_t current = quest_lean_ring_completed_.load(std::memory_order_relaxed);
    while ((!current || int32_t(frame - current) > 0) &&
           !quest_lean_ring_completed_.compare_exchange_weak(current, frame,
                                                            std::memory_order_release,
                                                            std::memory_order_relaxed)) {
    }
    advanced = true;
  }
  if (advanced) {
    { std::lock_guard lock(quest_lean_ring_mutex_); }
    quest_lean_ring_condition_.notify_all();
  }
}

// StampQuestProducerProtection's per-resource publication for resources a
// lean record names (no queued command of their own): the generations go to
// the current producer epoch's set, which the record's carrier is stamped
// with (no queued command lies between them).
void Gta4NativeGraphicsSystem::QuestProducerProtect(const NativeTextureResource* const* resources,
                                                    size_t count) {
  if (!quest_producer_protection_used_.load(std::memory_order_relaxed)) return;
  const uint32_t epoch = quest_producer_protection_epoch_;
  std::array<uint64_t, 2 * kTextureStageCount> fresh;
  size_t fresh_count = 0;
  for (size_t index = 0; index < count && fresh_count + 2 <= fresh.size(); ++index) {
    const NativeTextureResource* resource = resources[index];
    if (!resource || resource->quest_producer_protection_epoch == epoch) continue;
    resource->quest_producer_protection_epoch = epoch;
    if (resource->generation) fresh[fresh_count++] = resource->generation;
    if (resource->packed_depth_source && resource->packed_depth_source->generation)
      fresh[fresh_count++] = resource->packed_depth_source->generation;
  }
  if (!fresh_count) return;
  quest_producer_protection_counts_[1] += fresh_count;
  std::lock_guard lock(queued_protection_mutex_);
  if (quest_producer_protection_sets_.empty() ||
      quest_producer_protection_sets_.back().epoch != epoch) {
    QuestProducerProtectionSet& set = quest_producer_protection_sets_.emplace_back();
    set.epoch = epoch;
    if (!quest_producer_protection_spare_.empty()) {
      set.generations.swap(quest_producer_protection_spare_.back());
      quest_producer_protection_spare_.pop_back();
    }
  }
  auto& generations = quest_producer_protection_sets_.back().generations;
  generations.insert(generations.end(), fresh.begin(), fresh.begin() + fresh_count);
}

void Gta4NativeGraphicsSystem::QuestLeanAccumulateDirty(uint32_t device,
                                                        const NativeDirtyWords& words) {
  bool any = false;
  for (const uint64_t word : words) any |= word != 0;
  if (!any) return;
  for (auto& [owner, accumulated] : quest_lean_dirty_since_old_) {
    if (owner != device) continue;
    for (size_t index = 0; index < accumulated.size(); ++index) accumulated[index] |= words[index];
    return;
  }
  quest_lean_dirty_since_old_.emplace_back(device, words);
}

// Before an old draw / clear / UP capture (every mode while an accumulator
// exists, so a 2 -> 0 switch still delivers): its dirty words ORed with what
// the device's lean draws consumed since its last old one, in a copy.
const void* Gta4NativeGraphicsSystem::QuestLeanDeliverDirty(const void* title_command,
                                                            size_t title_command_size,
                                                            uint8_t* storage,
                                                            size_t storage_size) {
  quest_lean_delivered_device_ = 0;
  if (title_command_size < sizeof(CommandHeader)) return title_command;
  CommandHeader header;
  std::memcpy(&header, title_command, sizeof(header));
  const NativeDirtyState* dirty = CommandDirtyState(header.type, title_command);
  // A malformed command is rejected by the old capture as is.
  if (!dirty || header.size != title_command_size ||
      CommandSize(header.type) != title_command_size || title_command_size > storage_size) {
    return title_command;
  }
  const uint32_t device = CommandDevice(header.type, title_command);
  const auto entry = std::find_if(quest_lean_dirty_since_old_.begin(),
                                  quest_lean_dirty_since_old_.end(),
                                  [device](const auto& item) { return item.first == device; });
  if (entry == quest_lean_dirty_since_old_.end()) return title_command;
  std::memcpy(storage, title_command, title_command_size);
  const size_t offset = size_t(reinterpret_cast<const uint8_t*>(dirty) -
                               static_cast<const uint8_t*>(title_command));
  NativeDirtyState merged;
  std::memcpy(&merged, storage + offset, sizeof(merged));
  for (size_t index = 0; index < merged.words.size(); ++index)
    merged.words[index] |= entry->second[index];
  std::memcpy(storage + offset, &merged, sizeof(merged));
  quest_lean_delivered_device_ = device;
  quest_lean_delivered_words_ = entry->second;
  *entry = quest_lean_dirty_since_old_.back();
  quest_lean_dirty_since_old_.pop_back();
  if (QuestLeanProducer* producer = quest_lean_producer_.get())
    ++producer->counts3[kQuestLean3DirtyDeliveries];
  return storage;
}

// The delivered command was rejected (never queued): the accumulator waits
// for the next old command of the device.
void Gta4NativeGraphicsSystem::QuestLeanRestoreDirty() {
  if (!quest_lean_delivered_device_) return;
  QuestLeanAccumulateDirty(quest_lean_delivered_device_, quest_lean_delivered_words_);
  quest_lean_delivered_device_ = 0;
  if (QuestLeanProducer* producer = quest_lean_producer_.get())
    ++producer->counts3[kQuestLean3DirtyRestores];
}

// Every queued command (right after its pending_state swap): the records
// captured since the previous queued command ride on it.
void Gta4NativeGraphicsSystem::QuestLeanAttachSpan(NativeCommand& command) {
  quest_lean_records_since_carrier_ = 0;
  QuestLeanProducer* producer = quest_lean_producer_.get();
  if (!producer || !producer->frame_active || command.quest_lean_span.count) return;
  const QuestLeanArena& arena = QuestLeanArenas()[producer->arena_slot];
  if (!arena.live || arena.draw_count <= quest_lean_span_first_) return;
  command.quest_lean_span.first = quest_lean_span_first_;
  command.quest_lean_span.count = arena.draw_count - quest_lean_span_first_;
  command.quest_lean_span.frame = producer->frame;
  command.quest_lean_span.slot = uint8_t(producer->arena_slot);
  quest_lean_span_first_ = arena.draw_count;
  // (No switch: the flush type is not an enumerator.)
  const size_t carrier = command.type == CommandType::kPresent       ? kQuestLean3CarriersPresent
                         : command.type == CommandType::kTextureLock ? kQuestLean3CarriersLock
                         : command.type == kQuestLeanFlushCommand    ? kQuestLean3CarriersFlush
                                                                     : kQuestLean3CarriersOld;
  ++producer->counts3[carrier];
}

// gta4_quest_lean_flush records without an old command: a carrier that is
// never retained, published at once (staged draws first, FIFO), so records
// never wait for a 32-draw staging batch.
void Gta4NativeGraphicsSystem::QuestLeanEmitFlushCarrier() {
  static_assert(uint32_t(kQuestLeanFlushCommand) == 62);  // CommandTypeName "lean-flush"
  static_assert(uint32_t(kQuestLeanFlushCommand) > uint32_t(CommandType::kQueryTemporalUpscaler));
  auto carrier_owner = native_command_pool_.Make();
  NativeCommand& carrier = *carrier_owner;
  carrier.type = kQuestLeanFlushCommand;  // no bytes: nothing reads them for this type
  if (capture_pins_raw_mode_ == 2)
    carrier.quest_pin_serial = capture_pins_ ? capture_pins_->serial : capture_pin_serial_ + 1;
  if (!producer_pending_state_.empty()) {
    carrier.pending_state.swap(producer_pending_state_);
    // The capacity the recycled carrier gave back (pend_in_*; Y1 reserve).
    if (g_t4.bits) [[unlikely]] T4AfterPendingSwap(producer_pending_state_);
    // T-hold slice 1 (accounting fix): ~83 of 95 spans of a frame ride on this carrier, so the m28-shskip-pend
    // bytes were nearly all missing here (off: one bool test).
    M28PendNoteSwap(carrier.pending_state.size());
  }
  producer_pending_state_.clear();
  if (quest_lean_state_cmd_flags_) [[unlikely]] QuestLeanStateAttach(carrier);
  QuestLeanAttachSpan(carrier);
  if (!StampQuestProducerProtection(carrier)) {
    CollectTextureProtection(carrier);
    QueueTextureProtection(carrier, true);
  }
  if (quest_closed_pins_) carrier.quest_pins = std::move(quest_closed_pins_);
  constexpr size_t kWorkerWakeBatch = 32;  // as SubmitTitleCommand
  bool wake_worker = false;
  {
    std::unique_lock lock = LockWithSpin(render_mutex_);
    const uint32_t cap = MaxQueuedTitlePresents();
    const bool full = render_queue_.size() >= kMaximumQueuedCommands;
    const bool overlap = queued_title_presents_ >= cap && texture_burst_.until_ns &&
        texture_burst_.CanStage(true, !full, queued_title_presents_, cap, QcpuNowNs());
    producer_waiting_ = full || (!overlap && queued_title_presents_ >= cap);
    // Ceiling arm 3 (quest/m28/m28_ceiling.inc, gta4_quest_m28_bp): the title's wall blocked here (the lean
    // producer's own backpressure, which the GTA4CPU title basket does not see); timed only when the wait blocks and
    // the knob is on.
    const uint32_t m28_bp_why = producer_waiting_ ? M28BpWhy(render_queue_.size() >= kMaximumQueuedCommands,
                                                             queued_title_presents_ >= MaxQueuedTitlePresents())
                                                  : 0u;
    const uint64_t m28_bp_t0 = m28_bp_why ? QcpuNowNs() : 0;
    // STEADY (quest_hitch.h): the title's wall blocked here, per frame
    const bool hitch_pres_full = queued_title_presents_ >= MaxQueuedTitlePresents();
    const uint64_t hitch_wait_t0 = quest_xr::HitchWaitBegin(producer_waiting_);
    if (!overlap) render_condition_.wait(lock, [this]() {
      return !render_worker_running_ || (render_queue_.size() < kMaximumQueuedCommands &&
                                         queued_title_presents_ < MaxQueuedTitlePresents());
    });
    if (hitch_wait_t0) [[unlikely]] quest_xr::HitchCapacityWaitEnd(hitch_wait_t0, hitch_pres_full);
    if (m28_bp_why) [[unlikely]] M28BpEnd(m28_bp_t0, quest_m28c::kBpLean, m28_bp_why);
    producer_waiting_ = false;
    if (!render_worker_running_) {
      // Shutdown: the records are lost (counted by the worker); the pins stay.
      if (carrier.quest_pins) quest_closed_pins_ = std::move(carrier.quest_pins);
      return;
    }
    const size_t queued_before = render_queue_.size();
    PublishStagedDrawCommandsLocked();
    carrier.diagnostic_submit_sequence = ++diagnostic_submit_sequence_;
    carrier.diagnostic_producer_epoch = diagnostic_producer_epoch_;
    // A batch publish (the worker only sleeps on an empty queue): wake it when
    // the queue was empty before this publish, or a batch filled up.
    wake_worker =
        queued_before == 0 ||
        (queued_before < kWorkerWakeBatch && render_queue_.size() + 1 >= kWorkerWakeBatch) ||
        !REXCVAR_GET(gta4_native_batched_worker_wake);
    render_queue_.push_back(std::move(carrier_owner));
    // gta4_quest_r112 bit 64: as SubmitTitleCommand.
    if (g_r112_title & quest_r112::kWakeGate) [[unlikely]] wake_worker = R112GateWake(wake_worker, render_worker_sleeping_, render_queue_);
  }
  if (wake_worker) render_condition_.notify_one();
}

// The live capture of one draw (SubmitTitleCommand, mode 2, after the P1
// state sync and the coalescing early return, no envelope, no profiling).
// True: the draw is captured as a record and nothing else happens for it;
// false: the old path captures it exactly as in mode 0.
bool Gta4NativeGraphicsSystem::QuestLeanCaptureLive(const void* title_command,
                                                    size_t title_command_size) {
  // A capture attempt, for the title hook's template shadow.
  if (uint64_t* const sr3_tap = quest_xr::Sr3TapGet()) [[unlikely]] ++sr3_tap[1 + quest_sr3::kFieldCount];
  static_assert(sizeof(QuestLeanDraw) == 128, "QuestLeanDraw is the plan's 128-byte POD");
  QuestLeanProducer* const producer_pointer = quest_lean_producer_.get();
  if (!producer_pointer || title_command_size < sizeof(CommandHeader)) return false;
  QuestLeanProducer& producer = *producer_pointer;
  CommandHeader header;
  std::memcpy(&header, title_command, sizeof(header));
  const bool indexed = header.type == CommandType::kDrawIndexedPrimitive;
  if (!indexed && header.type != CommandType::kDrawPrimitive) return false;
  auto& counts = producer.counts3;
  ++counts[kQuestLean3Draws];
  const auto skip = [&counts](size_t reason) {
    ++counts[reason];
    return false;
  };
  using Shadow = QuestLeanConstantShadow;

  // ---- Phase A: decide. No side effect; a failure leaves the draw to the
  // old path exactly as in mode 0.
  // gta4_quest_title_opt bit 4: the line-private mirror of the flag (relaxed).
  if (!producer.live || !producer.frame_active ||
      !((g_topt.bits & quest_topt::kL3Armed)
            ? TitleOptArmed(quest_title_armed_line_.armed, quest_lean_ring_armed_)
            : quest_lean_ring_armed_.load(std::memory_order_acquire))) {
    return skip(kQuestLean3SkipFrame);
  }
  const size_t expected =
      indexed ? sizeof(DrawIndexedPrimitiveCommand) : sizeof(DrawPrimitiveCommand);
  if (title_command_size != expected || header.size != expected ||
      CommandSize(header.type) != expected) {
    return skip(kQuestLean3SkipGuest);
  }
  LightingContext lighting{};
  uint32_t light_trace_id = 0, light_trace_technique = 0, light_trace_mode = 0;
  NativeDirtyWords dirty_words{};
  uint32_t device = 0;
  if (indexed) {
    DrawIndexedPrimitiveCommand draw;
    std::memcpy(&draw, title_command, sizeof(draw));
    lighting = draw.lighting;
    light_trace_id = draw.light_trace_id;
    light_trace_technique = draw.light_trace_technique;
    light_trace_mode = draw.light_trace_mode;
    dirty_words = draw.dirty_state.words;
    device = draw.device;
  } else {
    DrawPrimitiveCommand draw;
    std::memcpy(&draw, title_command, sizeof(draw));
    lighting = draw.lighting;
    light_trace_id = draw.light_trace_id;
    light_trace_technique = draw.light_trace_technique;
    light_trace_mode = draw.light_trace_mode;
    dirty_words = draw.dirty_state.words;
    device = draw.device;
  }
  if (!device) return skip(kQuestLean3SkipGuest);
  // A1: lighting role, temporal instance (Capture is const).
  if (lighting.role != LightPassRole::kNone) return skip(kQuestLean3SkipRole);
  if (temporal_command_capture_.Capture(device)) return skip(kQuestLean3SkipTemporal);
  // A2: the frame, post-fx, phases.
  if (producer.frame_ring_full) return skip(kQuestLean3SkipRingFull);
  if (producer_postfx_half_scene_) return skip(kQuestLean3SkipPostfx);
  QuestLeanView& view = producer.view;
  if (!view.phases_known) return skip(kQuestLean3SkipPhase);
  if (!view.phases.empty() && view.phases.back().first == RenderPhase::kCompositePostFx)
    return skip(kQuestLean3SkipPostfx);
  // A3: the device's constant capture is initialized (else the old capture
  // takes a complete snapshot).
  bool initialized =
      device == producer_initialized_constant_device_.load(std::memory_order_relaxed);
  if (!initialized) {
    std::lock_guard state_lock(device_snapshot_mutex_);
    initialized = initialized_constant_capture_devices_.contains(device);
  }
  if (!initialized) return skip(kQuestLean3SkipInit);
  // A4: the dirty delta (lean's own members; the layout was validated by the
  // old capture that initialized the device) and the shadow banks' state: a
  // bank the shadow does not know goes to the old path, which decides (no
  // drop prediction in mode 2).
  // P3b: the layout's runs straight from the dirty words (no vector, no
  // sort; audited records cross-check it against the generic builder). Every
  // run is in bounds by construction (64 VS groups * 64 B = 4096 B, 56 PS
  // groups = 3584 B): CaptureConstantPayloadDelta's bounds always hold.
  static_assert(kVertexConstantDirtySpans.size() == 1 &&
                kVertexConstantDirtySpans[0].dirty_word == 0 &&
                kVertexConstantDirtySpans[0].first_dirty_bit == 0 &&
                kVertexConstantDirtySpans[0].bit_count == 64 &&
                kVertexConstantDirtySpans[0].first_element == 0 &&
                kVertexConstantDirtySpans[0].reverse_bits);
  static_assert(kPixelConstantDirtySpans.size() == 1 &&
                kPixelConstantDirtySpans[0].dirty_word == 1 &&
                kPixelConstantDirtySpans[0].first_dirty_bit == 8 &&
                kPixelConstantDirtySpans[0].bit_count == 56 &&
                kPixelConstantDirtySpans[0].first_element == 0 &&
                kPixelConstantDirtySpans[0].reverse_bits);
  static_assert(kBooleanConstantDirtySpans.size() == 1 &&
                kBooleanConstantDirtySpans[0].dirty_word == 4 &&
                kBooleanConstantDirtySpans[0].first_dirty_bit == 56 &&
                kBooleanConstantDirtySpans[0].bit_count == 1 &&
                kBooleanConstantDirtySpans[0].first_element == 0 &&
                !kBooleanConstantDirtySpans[0].reverse_bits);
  static_assert(NativeConstantDirtyLayout().vertex_constants.element_count *
                        kNativeConstantGroupBytes == kVertexConstantsSize &&
                NativeConstantDirtyLayout().pixel_constants.element_count *
                        kNativeConstantGroupBytes == kPixelConstantsSize &&
                NativeConstantDirtyLayout().boolean_constants.element_count == 1);
  static_assert(NativeConstantDirtyLayout().texture_fetch_stages.spans.empty() &&
                NativeConstantDirtyLayout().sampler_stages.spans.empty() &&
                NativeConstantDirtyLayout().integer_constants.spans.empty() &&
                NativeConstantDirtyLayout().fixed_state.spans.empty() &&
                NativeConstantDirtyLayout().dynamic_state.spans.empty());
  const QuestLeanDirtyRuns dirty_runs = QuestLeanBuildDirtyRuns(dirty_words);
  // The device's shadow (cached: view.constants nodes are never erased).
  if (producer.shadow_device != device || !producer.shadow) {
    const auto shadow_entry = view.constants.find(device);
    if (shadow_entry == view.constants.end()) return skip(kQuestLean3SkipConstants);
    producer.shadow_device = device;
    producer.shadow = &shadow_entry->second;
  }
  Shadow& shadow = *producer.shadow;
  const bool booleans_dirty = dirty_runs.booleans;
  if (shadow.vertex_state != Shadow::kKnown || shadow.pixel_state != Shadow::kKnown ||
      (shadow.booleans_state != Shadow::kKnown && !booleans_dirty)) {
    return skip(kQuestLean3SkipConstants);
  }
  // A5: the mirror knows every slot the draw reads.
  constexpr uint64_t kBaseSlots =
      QuestLeanSlotBit(quest_lean::kSlotPixelShader) |
      QuestLeanSlotBit(quest_lean::kSlotVertexShader) |
      QuestLeanSlotBit(quest_lean::kSlotDeclaration) | kQuestLeanStreamSlots |
      QuestLeanSlotBit(quest_lean::kSlotIndexBuffer) | kQuestLeanTargetSlots;
  if ((view.known & kBaseSlots) != kBaseSlots) return skip(kQuestLean3SkipView);
  if (!view.declaration_resolved) return skip(kQuestLean3SkipDeclaration);
  // The old capture derives the texture masks from the producer's per-device
  // shaders: they must be the mirror's (else that capture decides).
  const auto device_shaders = producer_device_shader_states_.find(device);
  if (device_shaders == producer_device_shader_states_.end() ||
      device_shaders->second.pixel_shader != view.pixel_shader ||
      device_shaders->second.vertex_shader != view.vertex_shader) {
    return skip(kQuestLean3SkipShaders);
  }
  // A6: a raw-ref pin frame (carried to the worker) and stamped protection;
  // its serial is the earliest pin frame the record's pins can go into.
  const CapturePinFrame* const record_pins = ActiveCapturePins();
  if (!record_pins || !record_pins->raw_mode ||
      !quest_producer_protection_used_.load(std::memory_order_relaxed)) {
    return skip(kQuestLean3SkipPins);
  }
  const uint64_t record_pin_serial = record_pins->serial;
  const bool record_compare_refs = record_pins->raw_mode == 2;  // (the frame may end below)
  // A7: the arena.
  QuestLeanArena& arena = QuestLeanArenas()[producer.arena_slot];
  if (!arena.live || arena.draw_count >= kQuestLeanArenaDraws) return skip(kQuestLean3SkipArena);
  // A8: the register file and the canonical arguments.
  QuestLeanGuestAccess("lean-live");  // P0 guest-read assert
  const uint8_t* device_memory = memory_->TranslateVirtual<const uint8_t*>(device);
  if (!device_memory) return skip(kQuestLean3SkipGuest);
  const std::span<const uint8_t> device_state(device_memory, kGuestDeviceSize);
  std::array<uint64_t, CanonicalDrawInputs::kMaxArgs> args{};
  const uint32_t arg_count = CanonicalDrawArgs(
      header.type, static_cast<const uint8_t*>(title_command), title_command_size, args);
  if (arg_count != (indexed ? 11u : 7u)) return skip(kQuestLean3SkipGuest);
  const uint64_t session = g_quest_lean_epoch_session.load(std::memory_order_relaxed);
  const uint64_t texture_resets = g_quest_lean_texture_epoch_resets.load(std::memory_order_relaxed);
  const uint64_t buffer_resets = g_quest_lean_buffer_epoch_resets.load(std::memory_order_relaxed);

  uint32_t hits = 0;
  const auto hit = [&counts, &hits](uint32_t table) {
    hits |= uint32_t{1} << table;
    ++counts[kQuestLean3HitsFirst + table];
  };
  const auto miss = [&counts](uint32_t table) { ++counts[kQuestLean3MissesFirst + table]; };
  // P3b: every key is built in a stack array; an interned object keeps the
  // same words in its key vector (mode 1 shares the always-hit tables and
  // their keys, and equal words hash alike: QuestLeanKeyHashWords).
  const auto stamp = [&producer](QuestLeanInterned& object, uint64_t hash, const uint32_t* words,
                                 size_t count) {
    object.hash = hash;
    object.id = QuestLeanNextId();  // today: fetch_add
    T4Count(quest_t4::kIdRmw);
    object.first_frame = producer.frame;
    object.superseded = false;
    object.key.assign(words, words + count);
  };
  // The open pin frame right now (a capture may end one: 65536 pins), and
  // the serial a set records only when all its pins went into that frame.
  // Null for a non-raw frame (gta4_quest_raw_refs lowered at a roll-over: it
  // never travels to the worker and may own its own aliasing references):
  // every caller then falls back to the old path, nothing pushed into it.
  bool compare_refs = record_compare_refs;
  const auto open_pins = [this, &compare_refs]() -> CapturePinFrame* {
    CapturePinFrame* open = ActiveCapturePins();
    if (!open || !open->raw_mode) return nullptr;
    if (open->raw_mode == 2) compare_refs = true;
    return open;
  };
  // A capture's owning reference that no pin holds (an uncacheable texture):
  // pinned in the open pin frame for the record (the old command held it).
  const auto pin_owner = [&open_pins](std::shared_ptr<const void> owner) {
    if (CapturePinFrame* open = open_pins()) open->resources.push_back(std::move(owner));
  };

  // ---- Phase B: intern and capture (idempotent cache fills, pins and
  // protection only: a fallback below leaves the old path cache hits).

  // B5a (P3b; built first, so the frame-table probe's miss overlaps B1-B3)
  // The stream-set key. Pure reads (guest register row, guest buffer headers,
  // compact epochs): nothing here changes what a fallback sees.
  // The stream clock folds in what the P3 key folded in globally: the lean
  // frame, the epoch session and buffer resets, the validate-once clock
  // (g_native_memory_profile_event_frame), the buffer cache epoch, and the
  // volatile switch (gta4_native_buffer_validation_per_frame off or the clean
  // fast path disabled: no set is ever reused, no buffer taken inline).
  const uint32_t event_frame = g_native_memory_profile_event_frame.load(std::memory_order_relaxed);
  const uint64_t buffer_cache_epoch = buffer_resources_epoch_.load(std::memory_order_acquire);
  const bool fast_path_disabled = buffer_fast_path_disabled_.load(std::memory_order_relaxed);
  // A quarantine during this draw's captures moves the clock like the latch does.
  const uint32_t quarantine_count0 = quest_quarantine_count_.load(std::memory_order_relaxed);
  const bool streams_all_volatile = !producer.streams_hit_ok || fast_path_disabled;
  if (!producer.clock_valid || producer.clock_frame != producer.frame ||
      producer.clock_session != session || producer.clock_buffer_resets != buffer_resets ||
      producer.clock_event_frame != event_frame ||
      producer.clock_cache_epoch != buffer_cache_epoch ||
      producer.clock_volatile != streams_all_volatile) {
    ++producer.stream_clock;
    producer.clock_valid = true;
    producer.clock_frame = producer.frame;
    producer.clock_session = session;
    producer.clock_buffer_resets = buffer_resets;
    producer.clock_event_frame = event_frame;
    producer.clock_cache_epoch = buffer_cache_epoch;
    producer.clock_volatile = streams_all_volatile;
  }
  const uint32_t stream_clock = producer.stream_clock;
  // S4 X (gta4_quest_xf, quest/cpu/xf_cuts.inc): under the latch the key's word 0 is xf_clock (the same global
  // inputs without the lean frame and the event frame, plus the latch's preconditions): the sets live across
  // frames in the X table; step 2 / step 3 below stand for today's frame-table hit / per-frame build.
  const bool xf_on = quest_xf::Latched(g_xf) && producer.xf_sets;
  uint32_t key_clock = stream_clock;
  if (xf_on) [[unlikely]] {
    quest_xf::ClockInputs in;
    in.session = session;
    in.buffer_resets = buffer_resets;
    in.cache_epoch = buffer_cache_epoch;
    in.all_volatile = streams_all_volatile;
    in.watch = buffer_watch_active_;
    in.alias_exact = g_xf_alias;
    in.distrust = g_qws_distrust;
    in.validate = buffer_watch_validate_;
    in.hit_ok = producer.streams_hit_ok;
    in.count_forgets = quest_lean_count_forgets_.load(std::memory_order_relaxed);
    in.latch = g_xf.bits | g_xf.nc << 8;
    key_clock = producer.xf_clock.Update(in);
    // Owners that leave without a raw pin frame wait for this record's (QuestXfOwnersToPins' graveyard).
    g_xf_record_serial = record_pin_serial;
  }
  // The Set* bindings (Set* handle / offset / stride per stream, IB handle)
  // by content: packed into the producer's copy and hashed only when
  // view.streams_rev moved and the content differs (equal bindings keep
  // their hash: A-B-A finds A's set again). The hash is not trusted: a hit
  // compares the node's packed bindings with view_bindings.
  if (view.streams_rev != producer.view_streams_rev) {
    producer.view_streams_rev = view.streams_rev;
    std::array<uint32_t, kQuestLeanBindingWords> bindings;
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
      const auto& binding = view.streams[stream];
      bindings[stream * 4 + 0] = binding.buffer;
      bindings[stream * 4 + 1] = binding.offset;
      bindings[stream * 4 + 2] = binding.stride;
      bindings[stream * 4 + 3] = binding.stride_words;
    }
    bindings[kVertexStreamCount * 4] = view.index_buffer;
    if (!producer.view_bindings_valid || bindings != producer.view_bindings) {
      producer.view_bindings = bindings;
      producer.view_bindings_hash =
          XXH3_64bits_withSeed(bindings.data(), sizeof(bindings), 0x42494E44494E4753ull);
      producer.view_bindings_valid = true;
      // The content's id. With the bits 0 view_bind_id is not read (nor written): every latch change zeroes it
      // in QuestLeanBeginProducerFrame before a draw of the new latch.
      if (g_t4.bits) [[unlikely]] T4OnBindingsChanged(producer);
    }
  }
  // 17 stream handles (one 68-byte row) and the IB handle (indexed only).
  constexpr uint32_t kIndexSlot = kVertexStreamCount;
  std::array<uint32_t, kVertexStreamCount + 1> buffer_handles{}, buffer_epochs{};
  std::array<std::array<uint32_t, 3>, kVertexStreamCount + 1> buffer_headers;  // raw words
  // CaptureBufferResource's decoded {flags, guest address, guest size} (valid
  // for the payload_mask slots).
  std::array<std::array<uint32_t, 3>, kVertexStreamCount + 1> buffer_decoded;
  uint32_t present_mask = 0;   // bit per slot with a nonzero handle (bit 17: IB)
  uint32_t volatile_mask = 0;  // ... untranslatable, undecodable or guest-locked
  uint32_t payload_mask = 0;   // ... none of those, with a valid payload (the fast path's)
  {
    static_assert(kStreamBufferBase + kVertexStreamCount * sizeof(uint32_t) <= kGuestDeviceSize);
    std::array<uint32_t, kVertexStreamCount> row;
    std::memcpy(row.data(), device_memory + kStreamBufferBase, sizeof(row));
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
      const uint32_t handle = __builtin_bswap32(row[stream]);
      buffer_handles[stream] = handle;
      if (handle) present_mask |= uint32_t{1} << stream;
    }
    if (indexed) {
      const uint32_t handle = LoadGuestWord(device_state, kIndexBufferOffset);
      buffer_handles[kIndexSlot] = handle;
      if (handle) present_mask |= uint32_t{1} << kIndexSlot;
    }
  }
  // gta4_quest_t4 bit 256: every present slot's compact epoch slot at once (the key loop below reads them one
  // dependent chain after another). E1h (bit 2048, own A/B): their guest header lines too (a TranslateVirtual per
  // slot; slot32's Set*-time PrefetchBufferCapture already fetches them for re-Set buffers). T0: row repeats,
  // epoch reads.
  if (g_t4.bits) [[unlikely]] {
    if (g_t4.bits & quest_t4::kE1) {
      for (uint32_t mask = present_mask; mask; mask &= mask - 1)
        __builtin_prefetch(
            g_quest_lean_buffer_epochs_compact.SlotAddress(buffer_handles[uint32_t(std::countr_zero(mask))]));
      if (g_t4.bits & quest_t4::kT0) g_t4.p[quest_t4::kPfEpoch] += uint32_t(std::popcount(present_mask));
    }
    if (g_t4.bits & quest_t4::kE1Hdr) {
      for (uint32_t mask = present_mask; mask; mask &= mask - 1) {
        const uint32_t handle = buffer_handles[uint32_t(std::countr_zero(mask))];
        if (const uint8_t* const object = memory_->TranslateVirtual<const uint8_t*>(handle)) {
          __builtin_prefetch(object);
          __builtin_prefetch(object + kResourceSizeOffset);
        }
      }
    }
    if (g_t4.bits & quest_t4::kT0) T4NoteRow(buffer_handles, present_mask);
  }
  std::array<uint32_t, kQuestLeanStreamKeyMaxWords> stream_key;
  uint32_t stream_words = kQuestLeanStreamKeyHeaderWords;
  for (uint32_t mask = present_mask; mask; mask &= mask - 1) {
    const uint32_t slot = uint32_t(std::countr_zero(mask));
    const uint32_t bit = uint32_t{1} << slot;
    const uint32_t handle = buffer_handles[slot];
    const uint8_t* const object = memory_->TranslateVirtual<const uint8_t*>(handle);
    std::array<uint32_t, 3>& words = buffer_headers[slot];
    if (!object) {
      volatile_mask |= bit;
      words = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
    } else {
      std::memcpy(&words[0], object, sizeof(uint32_t));
      std::memcpy(&words[1], object + kResourceDataOffset, sizeof(uint32_t));
      std::memcpy(&words[2], object + kResourceSizeOffset, sizeof(uint32_t));
      const uint32_t flags = __builtin_bswap32(words[0]);
      const auto metadata = DecodeNativeBufferMetadata(flags, __builtin_bswap32(words[1]),
                                                       __builtin_bswap32(words[2]));
      if (!metadata || metadata->guest_locked || QuestBufferQuarantined(handle)) {  // Quarantined = volatile
        volatile_mask |= bit;
      } else if (metadata->HasValidPayload(kMaximumResourcePayloadSize)) {
        payload_mask |= bit;
        buffer_decoded[slot] = {flags, metadata->guest_address, metadata->guest_size};
      }
    }
    buffer_epochs[slot] = g_quest_lean_buffer_epochs_compact.Read(handle);
    uint32_t* const out = stream_key.data() + stream_words;
    out[0] = handle;
    out[1] = words[0];
    out[2] = words[1];
    out[3] = words[2];
    out[4] = buffer_epochs[slot];
    stream_words += kQuestLeanStreamKeySlotWords;
  }
  stream_key[0] = key_clock;
  // S4 X nc 1 (gta4_quest_xf_nc): the X key without the compact-epoch words (step 2 then compares the node's
  // epochs; step 3 is always a check whose dry slot check passes where they moved).
  if (xf_on && (g_xf.nc & quest_xf::kNcEpoch)) [[unlikely]] {
    for (uint32_t word = kQuestLeanStreamKeyHeaderWords + 4; word < stream_words; word += kQuestLeanStreamKeySlotWords)
      stream_key[word] = 0;
  }
  stream_key[1] = uint32_t(producer.view_bindings_hash);
  stream_key[2] = uint32_t(producer.view_bindings_hash >> 32);
  stream_key[3] = present_mask | (indexed ? uint32_t{1} << 31 : 0u);
  const bool streams_volatile = streams_all_volatile || volatile_mask != 0;
  QuestLeanLiveSetTable<QuestLeanProducer::LiveStreamNode>& stream_table =
      producer.live_streamsets[producer.arena_slot];
  const uint64_t streams_hash =
      QuestLeanKeyHashWords(stream_key.data(), stream_words, 0x53545245414D53ull);
  if (!streams_volatile) {
    if (xf_on) [[unlikely]] producer.xf_sets->Prefetch(streams_hash);  // S4 X
    else stream_table.Prefetch(streams_hash);
  }
  // S4 X: today's frame-table key (word 0 the stream clock, the real epochs) and its hash, for the frame table
  // under the latch (volatile keys, a full X table); made on first use.
  std::array<uint32_t, kQuestLeanStreamKeyMaxWords> xf_frame_key;
  uint64_t frame_hash = streams_hash;
  const uint32_t* frame_key = stream_key.data();
  const auto xf_make_frame_key = [&] {
    if (frame_key != stream_key.data()) return;
    std::memcpy(xf_frame_key.data(), stream_key.data(), stream_words * sizeof(uint32_t));
    xf_frame_key[0] = stream_clock;
    uint32_t word = kQuestLeanStreamKeyHeaderWords + 4;
    for (uint32_t mask = present_mask; mask; mask &= mask - 1, word += kQuestLeanStreamKeySlotWords)
      xf_frame_key[word] = buffer_epochs[uint32_t(std::countr_zero(mask))];
    frame_key = xf_frame_key.data();
    frame_hash = QuestLeanKeyHashWords(frame_key, stream_words, 0x53545245414D53ull);
  };

  // B1 Material: VS, PS, the mirror's declaration object, strides (as P2).
  std::array<uint32_t, 7 + 2 * kVertexStreamCount> material_key;
  {
    const uint64_t declaration_generation =
        view.declaration_resource ? uint64_t(view.declaration_resource->generation) : uint64_t(0);
    const uint64_t metadata_generation = uint64_t(producer_shader_metadata_generation_);
    material_key[0] = view.vertex_shader;
    material_key[1] = view.pixel_shader;
    material_key[2] = view.declaration;
    material_key[3] = uint32_t(declaration_generation);
    material_key[4] = uint32_t(declaration_generation >> 32);
    material_key[5] = uint32_t(metadata_generation);
    material_key[6] = uint32_t(metadata_generation >> 32);
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
      material_key[7 + stream] = view.streams[stream].stride;
      material_key[7 + kVertexStreamCount + stream] = view.streams[stream].stride_words;
    }
  }
  uint64_t material_hash = 0;
  QuestLeanMaterial* material =
      QuestLeanFindMruWords(producer.mru_material, producer.materials, material_key.data(),
                            material_key.size(), 0x4D4154455249414Cull, material_hash);
  if (material) {
    hit(kQuestLeanTableMaterial);
  } else {
    miss(kQuestLeanTableMaterial);
    const auto metadata = [this](uint32_t handle, ShaderStage stage,
                                 const ProducerShaderMetadata*& out) {
      out = nullptr;
      if (!handle) return true;
      const auto found = producer_shader_metadata_.find(handle);
      if (found == producer_shader_metadata_.end() || found->second.stage != stage) return false;
      out = &found->second;
      return true;
    };
    const ProducerShaderMetadata* vertex_metadata = nullptr;
    const ProducerShaderMetadata* pixel_metadata = nullptr;
    if (!metadata(view.pixel_shader, ShaderStage::kPixel, pixel_metadata) ||
        !metadata(view.vertex_shader, ShaderStage::kVertex, vertex_metadata)) {
      return skip(kQuestLean3SkipMetadata);
    }
    auto object = std::make_unique<QuestLeanMaterial>();
    object->vertex_shader = view.vertex_shader;
    object->pixel_shader = view.pixel_shader;
    object->declaration = view.declaration;
    object->declaration_resource = view.declaration_resource;
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
      object->strides[stream] = view.streams[stream].stride;
      object->stride_words[stream] = view.streams[stream].stride_words;
    }
    object->vertex_hash = vertex_metadata ? vertex_metadata->hash : 0;
    object->pixel_hash = pixel_metadata ? pixel_metadata->hash : 0;
    object->vertex_texture_mask = vertex_metadata ? vertex_metadata->used_texture_mask : 0;
    object->used_texture_mask =
        (pixel_metadata ? pixel_metadata->used_texture_mask : 0) | object->vertex_texture_mask;
    stamp(*object, material_hash, material_key.data(), material_key.size());
    material = producer.materials.Insert(std::move(object));
    if (!material) return skip(kQuestLean3SkipTable);
  }
  producer.mru_material = material;
  material->last_frame = producer.frame;
  const uint32_t prefix_generation =
      material->prefixes_known ? 0u : g_quest_lean_prefix_generation.load(std::memory_order_acquire);
  if (!material->prefixes_known && material->prefix_generation != prefix_generation) {
    material->prefix_generation = prefix_generation;
    bool vertex_known = false, pixel_known = false;
    material->vertex_copy_bytes = QuestLeanCopyBytes(material->vertex_shader, material->vertex_hash,
                                                     kVertexConstantsSize, vertex_known);
    material->pixel_copy_bytes = QuestLeanCopyBytes(material->pixel_shader, material->pixel_hash,
                                                    kPixelConstantsSize, pixel_known);
    material->prefixes_known = vertex_known && pixel_known;
  }
  const uint32_t used_mask = material->used_texture_mask;
  if (used_mask & ~kSupportedShaderTextureMask) return skip(kQuestLean3SkipMetadata);
  // The stream-set node of the first probe slot (fetched after the key hash) when its tag matches -- its header
  // and key lines, long before the Find below. E1 (bit 256): the used stages' compact texture epoch slots (read
  // by the texture key after B2-B5b). Hints only.
  if (g_t4.bits) [[unlikely]] {
    // gta4_quest_title_opt bit 16: issued after B3 instead (below).
    if ((g_t4.bits & quest_t4::kY3Prefetch) && !streams_volatile && !(g_topt.bits & quest_topt::kL5Late)) {
      if (xf_on) producer.xf_sets->PrefetchNode(streams_hash, 4);  // S4 X: the X table's node
      else stream_table.PrefetchNode(streams_hash, 4);
      T4Count(quest_t4::kPfNode);
    }
    if (g_t4.bits & quest_t4::kE1) {
      for (uint32_t mask = used_mask; mask; mask &= mask - 1) {
        const uint32_t stage = uint32_t(std::countr_zero(mask));
        if (const uint32_t handle = LoadGuestWord(device_state, kTextureHandleBase + stage * sizeof(uint32_t)))
          __builtin_prefetch(g_quest_lean_texture_epochs_compact.SlotAddress(handle));
      }
      T4Count(quest_t4::kPfEpoch, uint32_t(std::popcount(used_mask)));
    }
  }
  uint64_t stage_slots = 0;
  for (uint32_t mask = used_mask; mask; mask &= mask - 1)
    stage_slots |= QuestLeanSlotBit(quest_lean::kSlotTextures + uint32_t(std::countr_zero(mask)));
  if ((view.known & stage_slots) != stage_slots) return skip(kQuestLean3SkipView);
  // The ring space this record may need (no dedupe assumed).
  const uint64_t ring_alignment = std::max<uint64_t>(NativeConstantArenaAlignment(), 64);
  const auto ring_align = [ring_alignment](uint64_t value) {
    return (value + ring_alignment - 1) & ~(ring_alignment - 1);
  };
  if (ring_align(producer.ring_cursor) + ring_align(material->vertex_copy_bytes) +
          material->pixel_copy_bytes >
      producer.ring_segment_bytes) {
    producer.frame_ring_full = true;  // the rest of the frame: the old path
    return skip(kQuestLean3SkipRingFull);
  }

  // B2 Targets: the 5 descriptors from the register file (as P2). P3b: the
  // raw inputs of CaptureSurfaceDescriptor (handle, guest words 0/24/28/36/
  // 40; the descriptor is a pure function of them) and the DS trace words are
  // compared with the ones mru_targets was found for first; only a change
  // decodes the 5 descriptors and builds the key.
  std::array<uint32_t, kRenderTargetCount + 1> target_handles;
  std::array<uint32_t, QuestLeanProducer::kTargetRawWords> target_raw;
  bool target_raw_ok = true;
  for (uint32_t target = 0; target <= kRenderTargetCount; ++target) {
    const uint32_t handle =
        LoadGuestWord(device_state, target < kRenderTargetCount
                                        ? kRenderTargetOffset + target * sizeof(uint32_t)
                                        : size_t(kDepthStencilOffset));
    target_handles[target] = handle;
    uint32_t* const out = target_raw.data() + target * 6;
    out[0] = handle;
    out[1] = out[2] = out[3] = out[4] = out[5] = 0;
    if (!handle) continue;
    const uint8_t* object = memory_->TranslateVirtual<const uint8_t*>(handle);
    if (!object) {
      target_raw_ok = false;  // CaptureSurfaceDescriptor's warning path: never the fast path
      continue;
    }
    std::memcpy(&out[1], object, sizeof(uint32_t));
    std::memcpy(&out[2], object + 24, sizeof(uint32_t));
    std::memcpy(&out[3], object + 28, sizeof(uint32_t));
    std::memcpy(&out[4], object + 36, sizeof(uint32_t));
    std::memcpy(&out[5], object + 40, sizeof(uint32_t));
  }
  target_raw[(kRenderTargetCount + 1) * 6] = view.depth_stencil_trace_wrapper;
  target_raw[(kRenderTargetCount + 1) * 6 + 1] = view.depth_stencil_trace_caller;
  QuestLeanTargets* targets = nullptr;
  if (target_raw_ok && producer.mru_targets && producer.mru_targets_raw_valid &&
      !producer.mru_targets->superseded &&
      ((g_topt.bits & quest_topt::kL4Cmp)  // The inline compare (same predicate)
           ? TitleOptBytesEqual(target_raw.data(), producer.mru_targets_raw.data(), sizeof(target_raw))
           : target_raw == producer.mru_targets_raw)) {
    targets = producer.mru_targets;
    hit(kQuestLeanTableTargets);
    hits |= kQuestLeanInfoTargetsRaw;
    ++counts[kQuestLean3TargetsRaw];
  } else {
    std::array<SurfaceDescriptor, kRenderTargetCount + 1> descriptors;
    for (uint32_t target = 0; target <= kRenderTargetCount; ++target)
      descriptors[target] = CaptureSurfaceDescriptor(target_handles[target]);
    static_assert(sizeof(SurfaceDescriptor) == 9 * sizeof(uint32_t));
    static_assert(sizeof(descriptors) == (kRenderTargetCount + 1) * sizeof(SurfaceDescriptor));
    std::array<uint32_t, (kRenderTargetCount + 1) * 9 + 2> targets_key;
    std::memcpy(targets_key.data(), descriptors.data(), sizeof(descriptors));
    targets_key[(kRenderTargetCount + 1) * 9] = view.depth_stencil_trace_wrapper;
    targets_key[(kRenderTargetCount + 1) * 9 + 1] = view.depth_stencil_trace_caller;
    uint64_t targets_hash = 0;
    targets = QuestLeanFindMruWords(producer.mru_targets, producer.targets, targets_key.data(),
                                    targets_key.size(), 0x54415247455453ull, targets_hash);
    if (targets) {
      hit(kQuestLeanTableTargets);
    } else {
      miss(kQuestLeanTableTargets);
      auto object = std::make_unique<QuestLeanTargets>();
      object->descriptors = descriptors;
      object->depth_stencil_trace_wrapper = view.depth_stencil_trace_wrapper;
      object->depth_stencil_trace_caller = view.depth_stencil_trace_caller;
      for (uint32_t target = 0; target < kRenderTargetCount; ++target)
        if (descriptors[target].handle) object->active_color_mask |= 1u << target;
      stamp(*object, targets_hash, targets_key.data(), targets_key.size());
      targets = producer.targets.Insert(std::move(object));
      if (!targets) return skip(kQuestLean3SkipTable);
    }
    producer.mru_targets_raw = target_raw;
    producer.mru_targets_raw_valid = target_raw_ok;
  }
  producer.mru_targets = targets;
  targets->last_frame = producer.frame;

  // B3 Fixed state: the raw words + the depth-clamp inputs (P2's key, so the
  // objects are shared with mode 1); a miss decodes the register file itself,
  // then the worker's depth-clamp edit.
  const uint32_t active_color_mask = targets->active_color_mask;
  std::array<uint32_t, kQuestLeanFixedWordCount + 3> fixed_key;
  {
    std::array<uint32_t, kQuestLeanFixedWordCount> raw;
    if (!QuestLeanReadFixedRaw(device_state, raw)) return skip(kQuestLean3SkipGuest);
    std::copy(raw.begin(), raw.end(), fixed_key.begin());
  }
  fixed_key[kQuestLeanFixedWordCount] = active_color_mask;
  fixed_key[kQuestLeanFixedWordCount + 1] = IsLocalStencilSetup(lighting) ? 1u : 0u;
  fixed_key[kQuestLeanFixedWordCount + 2] =
      uint32_t(REXCVAR_GET(gta4_native_debug_force_depth_clamp));
  uint64_t fixed_hash = 0;
  QuestLeanFixed* fixed =
      QuestLeanFindMruWords(producer.mru_fixed, producer.fixed, fixed_key.data(), fixed_key.size(),
                            0x4649584544ull, fixed_hash);
  if (fixed) {
    hit(kQuestLeanTableFixed);
  } else {
    miss(kQuestLeanTableFixed);
    UcpNoteFixedNew();  // fixed_new on the GTA4CPU ucp line (gta4_quest_ucp_canon != 0)
    auto object = std::make_unique<QuestLeanFixed>();
    object->state = DecodeFixedFunctionState(device_state);
    object->captured_hash = HashFixedFunctionState(object->state);
    ApplyWorkerDepthClamp(object->state, active_color_mask, lighting);
    object->state_hash = HashNativeFixedFunctionState(object->state);
    object->recorded_hash = HashFixedFunctionState(object->state);
    const uint64_t memo_signature =
        HashNativeFixedFunctionState(NativePipelineMemoState(object->state));
    object->memo_signature = memo_signature ? memo_signature : 1;
    stamp(*object, fixed_hash, fixed_key.data(), fixed_key.size());
    fixed = producer.fixed.Insert(std::move(object));
    if (!fixed) return skip(kQuestLean3SkipTable);
  }
  producer.mru_fixed = fixed;
  fixed->last_frame = producer.frame;
  // gta4_quest_title_opt bit 16: t4 Y3b's node prefetch here, after B1-B3, instead of right after B1 (the slot line
  // that PrefetchNode reads was prefetched at the key hash: more distance). A hint only.
  if ((g_topt.bits & quest_topt::kL5Late) && (g_t4.bits & quest_t4::kY3Prefetch) && !streams_volatile)
      [[unlikely]] {
    if (xf_on) producer.xf_sets->PrefetchNode(streams_hash, 4);
    else stream_table.PrefetchNode(streams_hash, 4);
    TitleOptCount(quest_topt::kPfNodeLate);
  }

  // B5b Streams (before the textures, as the old capture): 17 streams + IB.
  // A hit stands for the old capture's slot fast path: the same handles, Set*
  // bindings, per-handle epochs, header words, buffer cache epoch and the
  // same validate-once clock (all in the key); never for a guest-locked
  // buffer, a null capture, or with the clean fast path off. P3b: the table
  // is frame-scoped (the first CaptureBufferResource of a buffer in a frame
  // validates it, as mode 0), so most distinct sets miss once per frame; a
  // miss is cheap: a buffer CaptureBufferResource would answer from its alias
  // fast path (the capture-cache way naming the handle under the current
  // cache epoch, that way's pin of the open pin frame, the resource's header
  // words and validate-once frame) is taken from there inline, the same
  // checks on the same state with the same result (QuestLeanInlineBuffer);
  // only the others are captured. The clock's global inputs are checked
  // again at the end of phase B (a capture of this draw or another thread may
  // move them). Every resource of a set is pinned in the set's pin frame: a
  // hit of an older pin frame (rare: Present / 65536 pins) is built again
  // rather than re-pinned through weak locks; weak references are kept only
  // when owning references are compared (gta4_quest_raw_refs 2: the worker
  // locks them).
  QuestLeanProducer::LiveStreamNode* stream_node = nullptr;
  bool streams_memo = false;
  // ---- S4 X (gta4_quest_xf) ----
  // Under the latch a non-volatile key is looked up in the cross-frame X table:
  //   step 2  the node was touched in this lean frame at this event frame in this pin frame and today's frame
  //           table would hold it: today's frame-table hit;
  //   step 3  (bit 4, the node X-eligible, X live for this draw) the member touch (QuestXfTouch: today's capture
  //           parts per member, in today's order, with every side effect); a failed touch hands its answered
  //           members to today's loop below; every N-th opportunity (and census) is a check instead: the dry
  //           predicate, then today's loop builds and decides, then the comparison;
  //   else    today's frame-table miss: the node dies, today's loop builds a new one.
  // The frame table keeps volatile keys and the overflow of a full X table (looked up only when it holds sets).
  using XfNode = QuestLeanProducer::XfStreamNode;
  struct XfSpareGuard {  // an acquired X node not committed goes back on every skip
    quest_xf::SetTable<XfNode>* table = nullptr;
    XfNode* node = nullptr;
    ~XfSpareGuard() {
      if (node) table->Unacquire(node);
    }
  } xf_spare;
  XfNode* xf_checked = nullptr;  // a checked / census opportunity (its node was predicted, today's loop decides)
  bool xf_hit = false;           // the set rode on a step-3 touch (O1: kQuestLean3XfHits / kQuestLean3AuditXf)
  bool xf_live = false;          // step 3 possible for this draw
  bool xf_serial_known = false;  // a failed touch: the pin serial read before it (today's build reads it first)
  uint64_t xf_serial_before = 0;
  uint32_t xf_pre_mask = 0;      // a failed touch: the slots already answered (their effects happened)
  std::array<const NativeBufferResource*, kVertexStreamCount + 1> xf_pre;
  QuestXfTouchDraw* const xd = xf_on ? producer.xf_draw.get() : nullptr;
  bool frame_lookup = !streams_volatile;
  if (xf_on && !streams_volatile) [[unlikely]] {
    frame_lookup = false;
    xf_spare.table = producer.xf_sets.get();
    xf_live = !g_qws_distrust && !fast_path_disabled && !compare_refs;
    XfNode* found = producer.xf_sets->Find(streams_hash, stream_key.data(), stream_words);
    const bool differ = g_t4.bits ? T4BindingsDiffer(found, producer)
                                  : found && found->bindings != producer.view_bindings;
    if (differ) {
      found->dead = true;
      ++counts[kQuestLean3StreamRebuilds];
      T4Count(quest_t4::kSetRebuild);
      ++g_xf.p[quest_xf::kDeadNodes];
      found = nullptr;
    }
    if (found) {
      CapturePinFrame* const open = open_pins();
      if (!open) return skip(kQuestLean3SkipPins);
      // open_pins may have raised compare_refs (a pin frame rolled since record_pins into one with raw_refs 2):
      // today then rebuilds the set with weak references, so no step 3.
      if (compare_refs) xf_live = false;
      QuestXfTouchDraw::Ext& x = found->xf;
      bool epochs_same = true;  // nc 1: the key has no epochs, step 2 compares them (today's key would)
      if (g_xf.nc & quest_xf::kNcEpoch) [[unlikely]] {
        for (uint32_t k = 0; k < x.members; ++k)
          epochs_same = epochs_same && x.m[k].epoch == buffer_epochs[x.slot[k]];
      }
      if (epochs_same && !compare_refs && quest_xf::Step2(x, producer.frame, event_frame, open->serial)) {
        stream_node = found;
        x.last_frame = producer.frame;
        ++g_xf.p[quest_xf::kHit2];
      } else if (x.frame_only || !xf_live || !(g_xf.bits & (quest_xf::kX2 | quest_xf::kCensus))) {
        // Today's frame-table miss (or, same frame and event frame in another pin frame / compare refs, a rebuild).
        if (x.touched_frame == producer.frame && x.touched_event == event_frame) {
          ++counts[kQuestLean3StreamRebuilds];
          T4Count(quest_t4::kSetRebuild);
        }
        if (!x.frame_only && !xf_live) ++g_xf.p[quest_xf::kRefusedDraw];
        found->dead = true;
        ++g_xf.p[quest_xf::kDeadNodes];
      } else {
        ++g_xf.p[quest_xf::kOpp];
        xd->node = &x;
        xd->handles = &buffer_handles;
        xd->decoded = &buffer_decoded;
        xd->epochs = &buffer_epochs;
        xd->event = event_frame;
        xd->cache_epoch = buffer_cache_epoch;
        xd->per_frame = REXCVAR_GET(gta4_native_buffer_validation_per_frame);
        xd->fast_path_disabled = fast_path_disabled;
        const uint64_t done = buffer_watch_done_.load(std::memory_order_acquire);
        if (done != g_xf.last_done) {
          ++g_xf.p[quest_xf::kDoneMoves];
          g_xf.last_done = done;
        }
        xd->done = done;
        xd->x2d = (g_xf.bits & quest_xf::kX2d) && x.verified_valid && x.verified_done == done;
        xd->x2d_forced = false;
        if (!(g_xf.bits & quest_xf::kX2) || quest_xf::CheckDue(g_xf.chk_phase, g_xf.n, g_xf.force_check)) {
          // Census / check: today's loop builds the set (and decides); each member is predicted right before
          // its capture there (xf_probe_before), compared after the commit.
          if (xd->x2d) {
            ++g_xf.p[quest_xf::kChkX2d];  // a check under a held gate: done_missed is not vacuous
          } else if ((g_xf.nc & quest_xf::kNcDone) && (g_xf.bits & quest_xf::kX2d) && x.verified_valid) {
            // nc 8: the gate kept over a done move (a gate that ignores done), in this check only.
            xd->x2d = true;
            xd->x2d_forced = true;
          }
          xd->eligible = true;
          xd->today.fill(nullptr);
          xd->today_fx.fill({});
          xd->moved.fill(false);
          xf_checked = found;
          found->dead = true;
          ++g_xf.p[quest_xf::kDeadNodes];
        } else if (g_m28_trust_title) [[unlikely]] {
          // Exp. 3 title trust arm (quest/m28/m28_cpu.inc, gta4_quest_m28_trust bit 1; UNSAFE, measurement
          // only): the set is accepted by its set-level key -- no member touch, no epoch re-read, no pins, no
          // capture side effects. The X table's owners keep the members alive.
          x.touched_findable = g_xf.intern.Take(producer.frame, true);
          x.touched_frame = producer.frame;
          x.touched_event = event_frame;
          x.touched_pin_serial = open->serial;
          x.last_frame = producer.frame;
          stream_node = found;
          xf_hit = true;
          ++g_xf.p[quest_xf::kHit3];
          ++g_xf.p[quest_xf::kElig];
          ++g_m28_trust_hits;
        } else {
          // The build's node first (no skip may follow the touch's effects that today's build would not take).
          xf_spare.node = producer.xf_sets->Acquire();
          if (!xf_spare.node && !stream_table.Acquire()) return skip(kQuestLean3SkipTable);
          xf_serial_before = open->serial;
          xf_serial_known = true;
          const uint32_t answered = QuestXfTouch(*xd);
          counts[kQuestLean3BufCaptures] += xd->captures;
          const quest_xf::TouchResult result = xd->result;
          if (result.outcome == quest_xf::Outcome::kAbort) return skip(kQuestLean3SkipEpoch);  // as today's loop
          if (result.outcome == quest_xf::Outcome::kOk) {
            // Today's loop reads the epochs again after its captures, then the open pin frame.
            T4Count(quest_t4::kEpRdB, uint32_t(std::popcount(present_mask)));
            for (uint32_t mask = present_mask; mask; mask &= mask - 1) {
              const uint32_t slot = uint32_t(std::countr_zero(mask));
              if (g_quest_lean_buffer_epochs_compact.Read(buffer_handles[slot]) != buffer_epochs[slot])
                return skip(kQuestLean3SkipEpoch);
            }
            const CapturePinFrame* const after = open_pins();
            if (!after) return skip(kQuestLean3SkipPins);
            const bool rolled = after->serial != xf_serial_before;
            if (rolled) ++g_xf.p[quest_xf::kPinRoll];
            // Today's set would be committed (interned when no capture rolled the pin frame).
            x.touched_findable = g_xf.intern.Take(producer.frame, !rolled);
            x.touched_frame = producer.frame;
            x.touched_event = event_frame;
            x.touched_pin_serial = rolled ? 0 : xf_serial_before;
            x.last_frame = producer.frame;
            if ((g_xf.bits & quest_xf::kX2d) && !xd->x2d) {
              // X2d: valid at this done when every member was answered by (b) with a clean proof (a member at
              // the validate-once frame, by today's capture or slow path proves nothing; the gate keeps itself).
              x.verified_valid = xd->clean_members == x.members;
              x.verified_done = done;
            }
            stream_node = found;
            xf_hit = true;
            ++g_xf.p[quest_xf::kHit3];
            ++g_xf.p[quest_xf::kElig];
          } else {
            // Member result.k was answered by another resource: the node dies, today's loop builds the set with
            // the answered members (their effects happened) and goes on from the next one.
            ++g_xf.p[quest_xf::kTouchFail];
            found->dead = true;
            ++g_xf.p[quest_xf::kDeadNodes];
            for (uint32_t k = 0; k < answered; ++k) {
              const uint32_t slot = x.slot[k];
              xf_pre_mask |= uint32_t{1} << slot;
              xf_pre[slot] =
                  static_cast<const NativeBufferResource*>(k == result.k ? result.today : x.m[k].resource);
            }
          }
        }
      }
    } else {
      ++g_xf.p[quest_xf::kOpp];  // a plain miss (the c_set base)
      if (stream_table.size()) {
        frame_lookup = true;  // the X table was full this frame: today's frame table may hold the set
        xf_make_frame_key();
      }
    }
  }
  if (frame_lookup) {
    stream_node = stream_table.Find(frame_hash, frame_key, stream_words);
    // gta4_quest_t4 bit 16: equal bindings ids decide without the compare (T0 counts).
    const bool bindings_differ = g_t4.bits ? T4BindingsDiffer(stream_node, producer)
                                           : stream_node && stream_node->bindings != producer.view_bindings;
    if (bindings_differ) {
      // Another binding content with the same 64-bit hash (never expected).
      stream_node->dead = true;
      ++counts[kQuestLean3StreamRebuilds];
      T4Count(quest_t4::kSetRebuild);
      stream_node = nullptr;
    }
    if (stream_node) {
      CapturePinFrame* open = open_pins();
      if (!open) return skip(kQuestLean3SkipPins);
      // Y4b: the node's copies (its head, next to what Find read) instead of the set's fields.
      uint64_t set_pin_serial;
      bool set_volatile;
      if (g_t4.bits & quest_t4::kY4b) [[unlikely]] {
        T4NodeHeader(*stream_node, set_pin_serial, set_volatile);
      } else {
        set_pin_serial = stream_node->set.pin_serial;
        set_volatile = stream_node->set.volatile_set;
      }
      if (set_pin_serial != open->serial || set_volatile || (compare_refs && !stream_node->weak_mode)) {
        stream_node->dead = true;  // producer only: the worker reads the set (and, through compact_bindings, the
                                   // node's bindings), never `dead`
        ++counts[kQuestLean3StreamRebuilds];
        T4Count(quest_t4::kSetRebuild);
        stream_node = nullptr;
      }
    }
  }
  if (stream_node) {
    hit(kQuestLeanTableStreams);
    T4Count(quest_t4::kSetHit);
  } else {
    miss(kQuestLeanTableStreams);
    T4Count(quest_t4::kSetMiss);
    // S4 X: under the latch a non-volatile key builds into the X table (a failed touch's node was acquired
    // before it), else (a full X table) into today's frame table with today's key.
    XfNode* xf_build = nullptr;
    QuestLeanProducer::LiveStreamNode* node;
    if (xf_on && !streams_volatile) [[unlikely]] {
      xf_build = xf_spare.node ? xf_spare.node : producer.xf_sets->Acquire();
      xf_spare.node = xf_build;
      node = xf_build;
      if (!node) {
        node = stream_table.Acquire();
        ++g_xf.p[quest_xf::kFrameTable];
        xf_make_frame_key();
      }
    } else {
      node = stream_table.Acquire();
    }
    if (!node) return skip(kQuestLean3SkipTable);
    const CapturePinFrame* const before = open_pins();
    if (!before) return skip(kQuestLean3SkipPins);
    // A failed touch read it before its captures (today's build reads it before its own).
    const uint64_t serial_before = xf_serial_known ? xf_serial_before : before->serial;
    const bool weak_mode = compare_refs;
    QuestLeanStreamSet& set = node->set;
    if (node->weak_mode && !weak_mode) {  // recycled: its old weak references go
      for (QuestLeanStreamSet::Stream& stream : set.streams) stream.weak.reset();
      set.index_weak.reset();
    }
    node->weak_mode = weak_mode;
    // The capture-cache sets (and their pins) the inline fast path or
    // CaptureBufferResource reads, early (the old capture's hint, extended to
    // the pins and the default table).
    static_assert(std::tuple_size_v<decltype(buffer_capture_cache_)> ==
                  std::tuple_size_v<decltype(BufferCaptureCache32::slots)>);
    static constexpr size_t kCaptureSets = std::tuple_size_v<decltype(buffer_capture_cache_)> / 2;
    const auto capture_set = [](uint32_t handle) {  // CaptureCacheWay's set
      return size_t((handle * 0x9E3779B1u) >> (32 - std::countr_zero(kCaptureSets)));
    };
    for (uint32_t mask = present_mask; mask; mask &= mask - 1) {
      const size_t way_set = capture_set(buffer_handles[uint32_t(std::countr_zero(mask))]);
      if (buffer_slot32_active_) __builtin_prefetch(&buffer_capture_cache32_->slots[way_set * 2]);
      else __builtin_prefetch(&buffer_capture_cache_[way_set * 2]);
      __builtin_prefetch(&buffer_capture_pins_[way_set * 2]);
    }
    // gta4_quest_r112 bit 32: the next lines CaptureBufferResource reads, for every present buffer at
    // once (their misses overlap instead of following one another): the resource a pin of the open pin
    // frame names for the handle, then -- unless it was validated in this frame already -- the guest
    // bytes and the shadow payload of this capture's validation range. Reads of producer-owned state and
    // prefetches only.
    if (g_r112_title & quest_r112::kCapturePrefetch) [[unlikely]] {
      R112Count(quest_r112::kPfSets);
      std::array<const NativeBufferResource*, kVertexStreamCount + 1> pinned_resources{};
      const uint64_t pin_serial = before->serial;
      for (uint32_t mask = present_mask & payload_mask; mask; mask &= mask - 1) {
        const uint32_t slot = uint32_t(std::countr_zero(mask));
        const uint32_t handle = buffer_handles[slot];
        const size_t way_set = capture_set(handle);
        for (size_t way = 0; way < 2; ++way) {
          const CapturePinSlot& pin = buffer_capture_pins_[way_set * 2 + way];
          if (pin.serial != pin_serial || pin.handle != handle || !pin.resource) continue;
          const auto* const resource = static_cast<const NativeBufferResource*>(pin.resource);
          __builtin_prefetch(resource);
          __builtin_prefetch(reinterpret_cast<const uint8_t*>(resource) + 64);
          pinned_resources[slot] = resource;
          break;
        }
      }
      for (uint32_t mask = present_mask & payload_mask; mask; mask &= mask - 1) {
        const uint32_t slot = uint32_t(std::countr_zero(mask));
        const NativeBufferResource* const resource = pinned_resources[slot];
        if (!resource || resource->last_used_frame.load(std::memory_order_relaxed) == event_frame) continue;
        const uint32_t size = buffer_decoded[slot][2];
        if (resource->payload.size() < size) continue;
        const uint8_t* const guest = memory_->TranslateVirtual<const uint8_t*>(buffer_decoded[slot][1]);
        if (!guest) continue;
        const NativeBufferShadowValidationRange range = GetNativeBufferShadowValidationRange(
            size, resource->shadow_validation_offset.load(std::memory_order_relaxed));
        const uint8_t* const shadow = resource->payload.data();
        for (size_t offset = range.offset & ~size_t(63); offset < range.offset + range.length; offset += 64) {
          __builtin_prefetch(guest + offset);
          __builtin_prefetch(shadow + offset);
        }
        R112Count(quest_r112::kPfData);
      }
    }
    // QuestLeanInlineBuffer: CaptureBufferResource's alias fast path without
    // the call. The same tests on the same state, in its order: the way
    // CaptureCacheWay returns for a present handle (the one naming it), its
    // cache epoch (and, default table, the decoded header words), the way's pin
    // of the open pin frame naming the handle, the pinned resource's header
    // words (slot32), per-frame validation on and the resource's
    // last_used_frame at the validate-once frame; never a guest-locked buffer
    // or with the clean fast path off (volatile). Then the call's side effects
    // (the set's recency, the pin and slot32 statistics, the compare-mode pin
    // check) and its result: the pinned resource, aliased (raw_refs 1: raw;
    // 2: compared, never pinned again). Anything else: the call decides. The
    // event frame and cache epoch are the clock's, read before phase B; the
    // end of phase B skips the draw if either (or the fast-path switch) moved.
    const bool validation_per_frame = REXCVAR_GET(gta4_native_buffer_validation_per_frame);
    const auto inline_buffer = [&](uint32_t handle, const std::array<uint32_t, 3>& decoded)
        -> const NativeBufferResource* {
      CapturePinFrame* const pins = open_pins();
      if (!pins) return nullptr;
      if (QuestBufferQuarantined(handle)) return nullptr;  // The full compare decides
      const size_t way_set = capture_set(handle);
      size_t index;
      bool* recent_first;
      bool* recent_second;
      const std::weak_ptr<const NativeBufferResource>* weak;
      if (buffer_slot32_active_) {
        auto& first = buffer_capture_cache32_->slots[way_set * 2];
        auto& second = buffer_capture_cache32_->slots[way_set * 2 + 1];
        auto* const way = first.handle == handle    ? &first
                          : second.handle == handle ? &second
                                                    : nullptr;
        if (!way || way->epoch != buffer_cache_epoch) return nullptr;
        index = way_set * 2 + (way == &second ? 1 : 0);
        recent_first = &first.recent;
        recent_second = &second.recent;
        weak = &way->resource;
      } else {
        auto& first = buffer_capture_cache_[way_set * 2];
        auto& second = buffer_capture_cache_[way_set * 2 + 1];
        auto* const way = first.handle == handle    ? &first
                          : second.handle == handle ? &second
                                                    : nullptr;
        if (!way || way->epoch != buffer_cache_epoch || way->flags != decoded[0] ||
            way->address != decoded[1] || way->size != decoded[2]) {
          return nullptr;
        }
        index = way_set * 2 + (way == &second ? 1 : 0);
        recent_first = &first.recent;
        recent_second = &second.recent;
        weak = &way->resource;
      }
      const CapturePinSlot& pin = buffer_capture_pins_[index];
      if (pin.serial != pins->serial || pin.handle != handle || !pin.resource) return nullptr;
      const auto* const cached = static_cast<const NativeBufferResource*>(pin.resource);
      if (buffer_slot32_active_ && (cached->flags != decoded[0] ||
                                    cached->guest_address != decoded[1] ||
                                    cached->guest_size != decoded[2])) {
        return nullptr;
      }
      if (!validation_per_frame ||
          cached->last_used_frame.load(std::memory_order_relaxed) != event_frame) {
        return nullptr;
      }
      *recent_first = index == way_set * 2;
      *recent_second = index != way_set * 2;
      if (buffer_slot32_active_) {
        ++buffer_slot32_counts_.captures;
        ++buffer_slot32_counts_.fast;
      }
      ++pins->hits;
      if (pins->raw_mode == 2) QuestComparePin(cached, weak->lock().get());
      return cached;
    };
    std::array<const NativeBufferResource*, kVertexStreamCount + 1> resources{};
    std::array<uint32_t, kVertexStreamCount + 1> resource_handles{};
    std::array<uint64_t, kVertexStreamCount + 1> generations{}, content_hashes{};
    bool volatile_set = streams_volatile;
    // S4 X check: today's answer and effect tuple of each member capture (the counters CaptureBuffer* moves, the
    // resource's offset / validate-once frame after it, whether the S4 oracle / distrust / fast path moved inside it).
    const auto xf_probe_before = [&](uint32_t slot) {
      QuestXfPredict(*xd, uint32_t(std::popcount(present_mask & ((uint32_t{1} << slot) - 1))));
      xd->p_requests = buffer_slot32_counts_.requests;
      xd->p_validations = buffer_slot32_counts_.validations;
      xd->p_reuses = buffer_slot32_counts_.reuses;
      xd->p_skipped = buffer_watch_counts_.skipped;
      xd->p_oracle = g_qws[quest_ws4::kOrChecks];
      xd->p_distrust = g_qws_distrust;
      xd->p_fast = buffer_fast_path_disabled_.load(std::memory_order_relaxed);
    };
    const auto xf_probe_after = [&](uint32_t slot, const NativeBufferResource* resource) {
      xd->today[slot] = resource;
      quest_xf::Effects& fx = xd->today_fx[slot];
      fx.requests = uint32_t(buffer_slot32_counts_.requests - xd->p_requests);
      fx.validations = uint32_t(buffer_slot32_counts_.validations - xd->p_validations);
      fx.reuses = uint32_t(buffer_slot32_counts_.reuses - xd->p_reuses);
      fx.skipped = uint32_t(buffer_watch_counts_.skipped - xd->p_skipped);
      fx.offset = resource ? resource->shadow_validation_offset.load(std::memory_order_relaxed) : 0;
      fx.last_used = resource ? resource->last_used_frame.load(std::memory_order_relaxed) : 0;
      // (The validate-once frame moving under the draw is judged the same way: the end of phase B skips it.)
      xd->moved[slot] = g_qws[quest_ws4::kOrChecks] != xd->p_oracle || g_qws_distrust != xd->p_distrust ||
                        buffer_fast_path_disabled_.load(std::memory_order_relaxed) != xd->p_fast ||
                        g_native_memory_profile_event_frame.load(std::memory_order_relaxed) != xd->event;
    };
    for (uint32_t mask = present_mask; mask; mask &= mask - 1) {
      const uint32_t slot = uint32_t(std::countr_zero(mask));
      const uint32_t handle = buffer_handles[slot];
      // S4 X: a failed touch answered this member already (its capture's effects happened).
      if (xf_pre_mask & (uint32_t{1} << slot)) [[unlikely]] {
        const NativeBufferResource* const resource = xf_pre[slot];
        if (!resource) {
          volatile_set = true;
          continue;
        }
        resources[slot] = resource;
        resource_handles[slot] = resource->handle;
        generations[slot] = resource->generation;
        content_hashes[slot] = resource->content_hash;
        continue;
      }
      if (xf_checked) [[unlikely]] xf_probe_before(slot);
      // R11 T1 (bit 16): no inline attempt (sets are per frame: a buffer's first use of a frame
      // validates, which only CaptureBufferResource does; it answers what the inline path answers).
      if (!streams_all_volatile && (payload_mask & (uint32_t{1} << slot)) &&
          !(g_r112_title & quest_r112::kCompactSets)) {
        if (const NativeBufferResource* const cached = inline_buffer(handle, buffer_decoded[slot])) {
          resources[slot] = cached;
          resource_handles[slot] = cached->handle;
          generations[slot] = cached->generation;
          content_hashes[slot] = cached->content_hash;
          streams_memo = true;
          ++counts[kQuestLean3BufMemoHits];
          if (xf_checked) [[unlikely]] xf_probe_after(slot, cached);
          continue;
        }
      }
      quest_compare_aliased_ = false;
      ++counts[kQuestLean3BufCaptures];
      ResourceRef<NativeBufferResource> ref = CaptureBufferResource(handle);
      const bool aliased = std::exchange(quest_compare_aliased_, false);
      // A shadow mismatch in that capture turned the clean fast path off for
      // the session: the old path's later captures of this draw then take the
      // full compare, which the inline path does not. The old path decides.
      if (buffer_fast_path_disabled_.load(std::memory_order_relaxed) != fast_path_disabled ||
          quest_quarantine_count_.load(std::memory_order_relaxed) != quarantine_count0)
        return skip(kQuestLean3SkipEpoch);
      const NativeBufferResource* const resource = ref.get();
      if (xf_checked) [[unlikely]] xf_probe_after(slot, resource);
      if (!resource) {
        volatile_set = true;  // the old path captures again (and fails again)
        continue;
      }
      if (ref.owning() && !aliased) pin_owner(ref.owner());  // not with pins on; kept exact
      resources[slot] = resource;
      resource_handles[slot] = resource->handle;
      generations[slot] = resource->generation;
      content_hashes[slot] = resource->content_hash;
    }
    T4Count(quest_t4::kEpRdB, uint32_t(std::popcount(present_mask)));
    for (uint32_t mask = present_mask; mask; mask &= mask - 1) {
      const uint32_t slot = uint32_t(std::countr_zero(mask));
      if (g_quest_lean_buffer_epochs_compact.Read(buffer_handles[slot]) != buffer_epochs[slot])
        return skip(kQuestLean3SkipEpoch);
    }
    const CapturePinFrame* const after = open_pins();
    if (!after) return skip(kQuestLean3SkipPins);
    // R11 T1 (bit 16, not in weak mode): the present slots only (QuestLeanStreamAt reads the rest from
    // the node's packed bindings); check 16 compares every 8th such set with the full write below.
    constexpr uint32_t kStreamSlots = (uint32_t{1} << kVertexStreamCount) - 1;
    const bool compact = (g_r112_title & quest_r112::kCompactSets) && !weak_mode;
    set.compact = compact;
    set.compact_present = compact ? present_mask & kStreamSlots : 0;
    set.compact_bindings = compact ? node->bindings.data() : nullptr;
    const bool check_compact = compact && (g_r112_title_check & quest_r112::kCompactSets) &&
                               (++g_r112_set_check_phase & 7) == 0;
    for (uint32_t mask = compact ? present_mask & kStreamSlots : 0; mask; mask &= mask - 1) {
      const uint32_t stream = uint32_t(std::countr_zero(mask));
      QuestLeanStreamSet::Stream& out = set.streams[stream];
      const auto& binding = view.streams[stream];
      out.state_handle = binding.buffer;
      out.offset = binding.offset;
      out.stride = binding.stride;
      out.stride_words = binding.stride_words;
      out.resource = resources[stream];
      out.handle = resource_handles[stream];
      out.generation = generations[stream];
      out.content_hash = content_hashes[stream];
    }
    if (compact) R112Count(quest_r112::kSetsCompact);
    for (uint32_t stream = 0; !compact && stream < kVertexStreamCount; ++stream) {
      QuestLeanStreamSet::Stream& out = set.streams[stream];
      const auto& binding = view.streams[stream];
      out.state_handle = binding.buffer;
      out.offset = binding.offset;
      out.stride = binding.stride;
      out.stride_words = binding.stride_words;
      out.resource = resources[stream];
      out.handle = resource_handles[stream];
      out.generation = generations[stream];
      out.content_hash = content_hashes[stream];
      if (weak_mode) {
        // Alive: pinned in the open pin frame.
        if (out.resource) out.weak = out.resource->weak_from_this();
        else out.weak.reset();
      }
    }
    set.index_state_handle = view.index_buffer;
    set.index_resource = resources[kIndexSlot];
    set.index_handle = resource_handles[kIndexSlot];
    set.index_generation = generations[kIndexSlot];
    set.index_content_hash = content_hashes[kIndexSlot];
    if (weak_mode) {
      if (set.index_resource) set.index_weak = set.index_resource->weak_from_this();
      else set.index_weak.reset();
    }
    set.volatile_set = volatile_set;
    // Pinned in one pin frame only if no capture ended it (else built again
    // at the next hit; this record's pins travel with the closed frame).
    set.pin_serial = after->serial == serial_before ? serial_before : 0;
    if (volatile_set) ++counts[kQuestLean3VolatileStreamsets];
    // S4 X: an X node keeps the X key; a frame-table node today's (the same words with the latch
    // off: frame_key is stream_key, frame_hash streams_hash).
    const uint32_t* const commit_key = xf_build ? stream_key.data() : frame_key;
    const uint64_t commit_hash = xf_build ? streams_hash : frame_hash;
    set.hash = commit_hash;
    set.id = QuestLeanNextId();  // today: fetch_add
    T4Count(quest_t4::kIdRmw);
    set.first_frame = producer.frame;
    set.last_frame = producer.frame;
    set.superseded = false;
    std::memcpy(node->key.data(), commit_key, stream_words * sizeof(uint32_t));
    node->bindings = producer.view_bindings;
    if (check_compact) [[unlikely]] {
      // Check 16: every stream as the full write would have left it (the view's Set* words, the
      // captured resource part) against what the readers see through QuestLeanStreamAt.
      R112Count(quest_r112::kSetsChecked);
      bool same = true;
      for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
        const auto& binding = view.streams[stream];
        const quest_r112::StreamValues full{binding.buffer, binding.offset, binding.stride, binding.stride_words,
                                            resource_handles[stream], generations[stream], content_hashes[stream],
                                            resources[stream]};
        same = same && QuestLeanStreamAt(set, stream) == full;
      }
      if (!same) R112Count(quest_r112::kSetsBad);
    }
    node->words = stream_words;
    node->hash = commit_hash;
    node->dead = false;
    const bool intern_today = !volatile_set && set.pin_serial != 0;
    bool interned;
    if (xf_build) [[unlikely]] {
      // S4 X: the node's X part. Step 3 later only for an X-eligible set (today would intern it, X live for this
      // draw, no weak references): its members' resources, proof copies, cached guest addresses and owning
      // references (X1). Handles and epochs always (nc 1's step 2).
      QuestXfTouchDraw::Ext& x = xf_build->xf;
      const bool eligible = intern_today && xf_live && !weak_mode;
      x.frame_only = !eligible;
      x.touched_findable = g_xf.intern.Take(producer.frame, intern_today);
      x.touched_frame = producer.frame;
      x.touched_event = event_frame;
      x.touched_pin_serial = set.pin_serial;
      x.last_frame = producer.frame;
      x.verified_valid = false;
      x.verified_done = 0;
      uint32_t k = 0;
      for (uint32_t mask = present_mask; mask; mask &= mask - 1, ++k) {
        const uint32_t slot = uint32_t(std::countr_zero(mask));
        quest_xf::Member& m = x.m[k];
        m = {};
        x.slot[k] = uint8_t(slot);
        m.handle = buffer_handles[slot];
        m.epoch = buffer_epochs[slot];
        if (!eligible) continue;
        const NativeBufferResource* const resource = resources[slot];
        m.resource = resource;
        m.size = resource->guest_size;
        m.guest = memory_->TranslateVirtual<const uint8_t*>(resource->guest_address);
        m.serial = resource->quest_watch_serial;
        m.physical = resource->quest_watch_physical;
        x.owner[k] = resource->shared_from_this();
        XfHold(*resource);  // (after the reference: reclamation's TodayAlone, reclaim_blocked)
        ++g_xf_owners;
      }
      x.members = k;
      ++g_xf.p[quest_xf::kMade];
      if (!eligible) ++g_xf.p[quest_xf::kFrameOnly];
      interned = producer.xf_sets->Commit(xf_build, intern_today);
      xf_spare.node = nullptr;
      g_xf_nodes = producer.xf_sets->size();
    } else {
      // Under the latch today's interned limit counts every set of the frame (X or not).
      interned = stream_table.Commit(node, xf_on ? g_xf.intern.Take(producer.frame, intern_today) : intern_today);
    }
    if (g_t4.bits) [[unlikely]] {
      // The node's head (bindings id, pin serial / volatile copies; read only under this latch, before any Find).
      // Y3 / Y4b checks and controls (the frame table's: an X node is not in it).
      node->bind_id = producer.view_bind_id;
      node->pin_serial_copy = set.pin_serial;
      node->volatile_copy = set.volatile_set;
      if (!xf_build) T4OnSetCommitted(stream_table, *node, interned);
    }
    ++counts[kQuestLean3StreamSetsMade];
    stream_node = node;
    // S4 X check / census: the predicted members against today's answers and effects.
    if (xf_checked) [[unlikely]] {
      if (xd->eligible) ++g_xf.p[quest_xf::kElig];
      QuestXfCheckMembers(*xd);
    }
  }
  QuestLeanStreamSet* const streamset = &stream_node->set;
  if (streams_memo) hits |= kQuestLeanInfoStreamsMemo;

  // B4 Textures: per used stage the guest handle, Set* handle, 24-byte fetch
  // and the handle's per-handle epoch (after the vertex-texture recheck).
  // P3b: the key in a stack array, the fetch words raw (guest order: swapped
  // only on a miss), compact epochs, the stage index implied by used_mask; the
  // MRU set first (a third of the draws repeat the previous one).
  const bool recheck_vertex = REXCVAR_GET(gta4_native_recheck_vertex_textures);
  const uint32_t vertex_mask = material->vertex_texture_mask;
  std::array<uint32_t, kTextureStageCount> guest_textures{}, texture_epochs{};
  uint32_t rechecked = 0;
  std::array<uint32_t, 6 + 9 * kTextureStageCount> texset_key;
  size_t texset_words = 0;
  texset_key[texset_words++] = kQuestLeanLiveTexsetMagic;
  texset_key[texset_words++] = uint32_t(session);
  texset_key[texset_words++] = uint32_t(session >> 32);
  texset_key[texset_words++] = uint32_t(texture_resets);
  texset_key[texset_words++] = uint32_t(texture_resets >> 32);
  texset_key[texset_words++] = used_mask;
  static_assert(kTextureFetchBase + kTextureStageCount * kTextureFetchSize <= kGuestDeviceSize);
  for (uint32_t mask = used_mask; mask; mask &= mask - 1) {
    const uint32_t stage = uint32_t(std::countr_zero(mask));
    const uint32_t handle =
        LoadGuestWord(device_state, kTextureHandleBase + stage * sizeof(uint32_t));
    guest_textures[stage] = handle;
    texset_key[texset_words++] = handle;
    texset_key[texset_words++] = view.textures[stage];
    std::memcpy(texset_key.data() + texset_words,
                device_memory + kTextureFetchBase + stage * kTextureFetchSize, 6 * sizeof(uint32_t));
    texset_words += 6;
    if (!handle) {
      texset_key[texset_words++] = 0;
      continue;
    }
    if ((vertex_mask & (uint32_t{1} << stage)) && recheck_vertex) {
      // ValidateAndCopyCommand's once-a-frame recheck of CPU-written vertex
      // textures, verbatim, before the epoch is read.
      const uint32_t frame = g_native_memory_profile_event_frame.load(std::memory_order_relaxed);
      auto [recheck, inserted] = vertex_texture_rechecks_.try_emplace(handle);
      if (inserted || recheck->second.frame != frame) {
        recheck->second.frame = frame;
        std::lock_guard lock(texture_resource_mutex_);
        const auto existing = texture_resources_.find(handle);
        const NativeTextureResource* cached =
            existing != texture_resources_.end() ? existing->second.get() : nullptr;
        if (!cached || (!cached->gpu_produced && (cached->info.width + 1) <= 512 &&
                        (cached->info.height + 1) <= 512)) {
          ForgetTextureCapture(handle);
          dirty_texture_handles_.insert(handle);
        }
      }
      rechecked |= uint32_t{1} << stage;
    }
    texture_epochs[stage] = g_quest_lean_texture_epochs_compact.Read(handle);
    texset_key[texset_words++] = texture_epochs[stage];
    T4Count(quest_t4::kEpRdT);
  }
  uint64_t texset_hash = 0;
  bool texset_mru = false;
  QuestLeanTextureSet* texset = nullptr;
  if (QuestLeanTextureSet* const mru = producer.mru_texset;
      mru && !mru->superseded && QuestLeanKeyEquals(mru->key, texset_key.data(), texset_words)) {
    texset = mru;
    texset_hash = mru->hash;
    texset_mru = true;
  } else {
    texset_hash = QuestLeanKeyHashWords(texset_key.data(), texset_words, 0x5445585345ull);
    // The cache entry first (its set's own key compared: same result as Find,
    // which returns the one non-superseded set with this key).
    auto& cached = producer.texset_cache[size_t(texset_hash) & (kQuestLeanTexsetCacheEntries - 1)];
    if (cached.second && cached.first == texset_hash && !cached.second->superseded &&
        QuestLeanKeyEquals(cached.second->key, texset_key.data(), texset_words)) {
      texset = cached.second;
    } else {
      texset = producer.texsets.Find(texset_hash, texset_key.data(), texset_words);
      if (texset) cached = {texset_hash, texset};
    }
  }
  if (texset && texset->has_packed) {
    // A packed alias follows its depth source, whose events are not this key's.
    for (const QuestLeanTextureSet::Stage& stage : texset->stages) {
      if (stage.packed_source) T4Count(quest_t4::kEpRdT);
      if (stage.packed_source && g_quest_lean_texture_epochs_compact.Read(stage.packed_source) !=
                                     stage.packed_source_epoch) {
        texset->superseded = true;
        ++counts[kQuestLean3Superseded];
        texset = nullptr;
        break;
      }
    }
  }
  if (texset) {
    CapturePinFrame* open = open_pins();
    if (!open) return skip(kQuestLean3SkipPins);
    if (texset->pin_serial != open->serial) {
      for (const QuestLeanTextureSet::Stage& stage : texset->stages) {
        if (!stage.resource) continue;
        std::shared_ptr<const NativeTextureResource> owner = stage.weak.lock();
        if (!owner || owner.get() != stage.resource) {
          texset->superseded = true;
          ++counts[kQuestLean3Superseded];
          texset = nullptr;
          break;
        }
        open->resources.push_back(std::move(owner));
      }
      if (texset) {
        texset->pin_serial = open->serial;
        ++counts[kQuestLean3Repins];
      }
    }
  }
  if (texset) {
    hit(kQuestLeanTableTexset);
    if (texset->first_frame != producer.frame) hits |= kQuestLeanInfoTexsetCrossFrame;
    if (texset_mru) {
      hits |= kQuestLeanInfoTexsetMru;
      ++counts[kQuestLean3TexsetMru];
    }
    producer.mru_texset = texset;
    // gta4_quest_title_opt bit 8: C5 below will publish this set's generations (its protection epoch is
    // stale: a carrier went since its last record): their resource lines now, a hint.
    if ((g_topt.bits & quest_topt::kL2Protect) &&
        texset->protection_epoch != quest_producer_protection_epoch_) [[unlikely]] {
      TitleOptPrefetchProtect(*texset);
    }
  } else {
    miss(kQuestLeanTableTexset);
    const CapturePinFrame* before = open_pins();
    const uint64_t serial_before = before ? before->serial : 0;
    auto object = std::make_unique<QuestLeanTextureSet>();
    object->used_mask = used_mask;
    for (uint32_t mask = used_mask; mask; mask &= mask - 1) {
      const uint32_t stage_index = uint32_t(std::countr_zero(mask));
      QuestLeanTextureSet::Stage stage;
      stage.stage = stage_index;
      stage.state_handle = view.textures[stage_index];
      stage.guest_handle = guest_textures[stage_index];
      const size_t fetch_offset = kTextureFetchBase + stage_index * kTextureFetchSize;
      for (uint32_t word = 0; word < 6; ++word)
        stage.fetch[word] = LoadGuestWord(device_state, fetch_offset + word * sizeof(uint32_t));
      if (const uint32_t handle = stage.guest_handle) {
        xenos::xe_gpu_texture_fetch_t fetch{};
        fetch.dword_0 = stage.fetch[0];
        fetch.dword_1 = stage.fetch[1];
        fetch.dword_2 = stage.fetch[2];
        fetch.dword_3 = stage.fetch[3];
        fetch.dword_4 = stage.fetch[4];
        fetch.dword_5 = stage.fetch[5];
        quest_compare_aliased_ = false;
        ResourceRef<NativeTextureResource> ref = CaptureTextureResource(handle, fetch, stage_index);
        const bool aliased = std::exchange(quest_compare_aliased_, false);
        const NativeTextureResource* texture = ref.get();
        if (texture) {
          // Uncacheable: the old command's own reference, now the pin's; the
          // set is captured again by every draw (as the old path does).
          if (ref.owning() && !aliased) {
            pin_owner(ref.owner());
            object->transient = true;
          }
          stage.resource = texture;
          stage.weak = texture->weak_from_this();
          stage.handle = texture->handle;
          stage.generation = texture->generation;
          if (texture->packed_depth_source) {
            stage.packed_source = texture->packed_depth_source->handle;
            stage.packed_source_epoch =
                g_quest_lean_texture_epochs_compact.Read(stage.packed_source);
            T4Count(quest_t4::kEpRdT);
            stage.packed_generation = texture->packed_depth_source->generation;
            object->has_packed = true;
          }
        } else {
          object->transient = true;  // a failed capture is retried by every old draw
        }
      }
      object->stages.push_back(stage);
    }
    for (const QuestLeanTextureSet::Stage& stage : object->stages) {
      if (stage.guest_handle) T4Count(quest_t4::kEpRdT);
      if (stage.guest_handle && g_quest_lean_texture_epochs_compact.Read(stage.guest_handle) !=
                                    texture_epochs[stage.stage]) {
        return skip(kQuestLean3SkipEpoch);
      }
    }
    const CapturePinFrame* after = open_pins();
    if (!after) return skip(kQuestLean3SkipPins);
    object->pin_serial = after->serial == serial_before ? serial_before : 0;
    stamp(*object, texset_hash, texset_key.data(), texset_words);
    if (!object->transient && producer.texsets.size() < producer.texsets.capacity()) {
      texset = producer.texsets.Insert(std::move(object));
      producer.mru_texset = texset;
      if (texset) {
        producer.texset_cache[size_t(texset_hash) & (kQuestLeanTexsetCacheEntries - 1)] = {
            texset_hash, texset};
      }
    } else {
      // Not interned (transient, or the table is full): owned by the arena
      // slot until the worker processed the frame; never reused.
      object->transient = true;
      ++counts[kQuestLean3TransientSets];
      texset = object.get();
      producer.transient_texsets[producer.arena_slot].push_back(std::move(object));
    }
  }
  texset->last_frame = producer.frame;
  // The old capture's vertex-texture bookkeeping (diagnostic generation).
  if (rechecked) {
    for (const QuestLeanTextureSet::Stage& stage : texset->stages) {
      if (!(rechecked & (uint32_t{1} << stage.stage))) continue;
      const auto recheck = vertex_texture_rechecks_.find(stage.guest_handle);
      if (recheck == vertex_texture_rechecks_.end()) continue;
      if (REXCVAR_GET(gta4_native_vertex_texture_trace) &&
          stage.generation != recheck->second.generation) {
        REXLOG_WARN("gta4-vertex-texture: handle={:08X} stage={} generation={} -> {} frame={} lean",
                    stage.guest_handle, stage.stage, recheck->second.generation, stage.generation,
                    recheck->second.frame);
      }
      recheck->second.generation = stage.generation;
    }
    if (vertex_texture_rechecks_.size() > 4096) vertex_texture_rechecks_.clear();
  }

  // B6 Lighting: the context and the light-trace words (as P2).
  std::array<uint32_t, 21> lighting_key;
  {
    size_t word = 0;
    const auto wide = [&lighting_key, &word](uint64_t value) {
      lighting_key[word++] = uint32_t(value);
      lighting_key[word++] = uint32_t(value >> 32);
    };
    wide(lighting.occurrence_id);
    wide(lighting.view_id);
    lighting_key[word++] = uint32_t(lighting.stage);
    lighting_key[word++] = uint32_t(lighting.role);
    lighting_key[word++] = uint32_t(lighting.source);
    lighting_key[word++] = lighting.source_function;
    lighting_key[word++] = lighting.record_address;
    lighting_key[word++] = lighting.view_address;
    lighting_key[word++] = lighting.selector_caller;
    lighting_key[word++] = lighting.requested_selector;
    lighting_key[word++] = lighting.requested_mode;
    lighting_key[word++] = lighting.effective_technique;
    lighting_key[word++] = lighting.effective_mode;
    lighting_key[word++] = lighting.pass;
    lighting_key[word++] = lighting.stencil_setup_expected;
    lighting_key[word++] = lighting.reserved;
    lighting_key[word++] = light_trace_id;
    lighting_key[word++] = light_trace_technique;
    lighting_key[word++] = light_trace_mode;
  }
  uint64_t lighting_hash = 0;
  QuestLeanLighting* lighting_object =
      QuestLeanFindMruWords(producer.mru_lighting, producer.lightings, lighting_key.data(),
                            lighting_key.size(), 0x4C49474854ull, lighting_hash);
  if (lighting_object) {
    hit(kQuestLeanTableLighting);
  } else {
    miss(kQuestLeanTableLighting);
    auto object = std::make_unique<QuestLeanLighting>();
    object->lighting = lighting;
    object->light_trace_id = light_trace_id;
    object->light_trace_technique = light_trace_technique;
    object->light_trace_mode = light_trace_mode;
    stamp(*object, lighting_hash, lighting_key.data(), lighting_key.size());
    lighting_object = producer.lightings.Insert(std::move(object));
    if (!lighting_object) return skip(kQuestLean3SkipTable);
  }
  producer.mru_lighting = lighting_object;
  lighting_object->last_frame = producer.frame;

  // Every epoch counter the keys fold in, unchanged since phase A.
  if (session != g_quest_lean_epoch_session.load(std::memory_order_relaxed) ||
      texture_resets != g_quest_lean_texture_epoch_resets.load(std::memory_order_relaxed) ||
      buffer_resets != g_quest_lean_buffer_epoch_resets.load(std::memory_order_relaxed)) {
    return skip(kQuestLean3SkipEpoch);
  }
  // P3b: the stream clock's global inputs unchanged since the key: the set
  // hit and the inline buffer fast path answered for that validate-once frame
  // (moved by the submission thread), buffer cache epoch (reclamation, device
  // reset) and clean fast-path switch (a capture of this draw).
  if (g_native_memory_profile_event_frame.load(std::memory_order_relaxed) != event_frame ||
      buffer_resources_epoch_.load(std::memory_order_acquire) != buffer_cache_epoch ||
      buffer_fast_path_disabled_.load(std::memory_order_relaxed) != fast_path_disabled ||
      quest_quarantine_count_.load(std::memory_order_relaxed) != quarantine_count0) {
    return skip(kQuestLean3SkipEpoch);
  }
  if (!open_pins()) return skip(kQuestLean3SkipPins);
  // P3b: a record comparing owning references needs the stream set's weak
  // references (a pin frame of raw_refs 2 opened after the set was chosen:
  // the old path decides; never expected). After the last open_pins(), which
  // may still set compare_refs: the last skip before the commit.
  if (compare_refs && !stream_node->weak_mode) return skip(kQuestLean3SkipPins);

  // ---- Phase C: commit (cannot fail).

  // C1-C2 Constants: the dirty 64-byte groups from the register file into the
  // device's shadow (host order), as the worker's apply of the old delta.
  // P3b: per run of dirty groups, a vectorized byte-swap copy and compare
  // (byte-identical bank and "changed").
  // R7 v2 (producer.nd_masks): the same copy per group, which also yields the mask of
  // changed groups (QuestLeanSwapCopyChangedGroups: identical bytes and "changed").
  const bool nd_masks = producer.nd_masks;
  // gta4_quest_title_opt bit 1: the changed groups are marked for the worker's mirror (TitleOptMarkChanged
  // below). Without nd_masks: the per-run copy, the group mask reduced only for a run that changed
  // (QuestLeanSwapCopyRunChangedGroups: the same bytes, mask and "changed").
  const bool topt_marks = (g_topt.bits & quest_topt::kL1Ring) != 0;
  const bool group_masks = nd_masks || topt_marks;
  const auto apply = [device_memory, group_masks, nd_masks](uint8_t* bank, size_t bank_offset, uint64_t groups,
                                                            uint32_t& serial, uint64_t& changed_groups) {
    bool changed = false;
    QuestLeanForEachRun(groups, [&](uint32_t first, uint32_t count) {
      const size_t offset = size_t(first) * kNativeConstantGroupBytes;
      if (group_masks) [[unlikely]] {
        changed_groups |=
            nd_masks ? QuestLeanSwapCopyChangedGroups(bank + offset, device_memory + bank_offset + offset, first,
                                                      count)
                     : QuestLeanSwapCopyRunChangedGroups(bank + offset, device_memory + bank_offset + offset,
                                                         first, count);
        return;
      }
      const size_t words = size_t(count) * kNativeConstantGroupBytes / sizeof(uint32_t);
      if (QuestLeanSwapCopyChanged(bank + offset, device_memory + bank_offset + offset, words))
        changed = true;
    });
    if (group_masks) [[unlikely]] changed = changed_groups != 0;
    if (changed) ++serial;
    return changed;
  };
  constexpr DirtyStateComponentMask kConstantComponents =
      DirtyStateComponentBit(DirtyStateComponent::kVertexConstants) |
      DirtyStateComponentBit(DirtyStateComponent::kPixelConstants) |
      DirtyStateComponentBit(DirtyStateComponent::kBooleanConstants);
  DirtyStateComponentMask changed = 0;
  uint64_t nd_vs_changed = 0, nd_ps_changed = 0;
  if (apply(shadow.vertex.data(), kVertexConstantsOffset, dirty_runs.vertex,
            shadow.vertex_serial, nd_vs_changed)) {
    changed |= DirtyStateComponentBit(DirtyStateComponent::kVertexConstants);
  }
  if (apply(shadow.pixel.data(), kPixelConstantsOffset, dirty_runs.pixel, shadow.pixel_serial,
            nd_ps_changed)) {
    changed |= DirtyStateComponentBit(DirtyStateComponent::kPixelConstants);
  }
  if (topt_marks) [[unlikely]] TitleOptMarkChanged(shadow, nd_vs_changed, nd_ps_changed);
  if (booleans_dirty) {
    const std::array<uint32_t, 2> booleans{LoadGuestWord(device_state, 0x2780),
                                           LoadGuestWord(device_state, 0x2790)};
    if (shadow.booleans_state != Shadow::kKnown || shadow.booleans != booleans)
      changed |= DirtyStateComponentBit(DirtyStateComponent::kBooleanConstants);
    shadow.booleans = booleans;
    shadow.booleans_state = Shadow::kKnown;
  }
  // C3 The old capture's dirty_components rules, the constant bits replaced
  // by what the worker's apply would report changed. (TouchedComponents of
  // the layout's delta: only its three constant components have spans.)
  DirtyStateComponentMask touched = 0;
  if (dirty_runs.vertex) touched |= DirtyStateComponentBit(DirtyStateComponent::kVertexConstants);
  if (dirty_runs.pixel) touched |= DirtyStateComponentBit(DirtyStateComponent::kPixelConstants);
  if (dirty_runs.booleans)
    touched |= DirtyStateComponentBit(DirtyStateComponent::kBooleanConstants);
  DirtyStateComponentMask dirty_components = touched;
  if (dirty_words[3]) {
    dirty_components |= DirtyStateComponentBit(DirtyStateComponent::kTextureFetchStages) |
                        DirtyStateComponentBit(DirtyStateComponent::kDynamicState);
  }
  if (dirty_words[2]) {
    dirty_components |= DirtyStateComponentBit(DirtyStateComponent::kSamplerStages) |
                        DirtyStateComponentBit(DirtyStateComponent::kFixedState) |
                        DirtyStateComponentBit(DirtyStateComponent::kDynamicState);
  }
  if (dirty_words[4])
    dirty_components |= DirtyStateComponentBit(DirtyStateComponent::kIntegerConstants);
  dirty_components = DirtyStateComponentMask((dirty_components & ~kConstantComponents) | changed);

  // C4 The prefix each bank's shader reads, into this frame's ring segment
  // (once per bank version and frame; host order, 64-byte aligned).
  if (shadow.copy_frame != producer.frame) {
    shadow.copy_frame = producer.frame;
    shadow.vertex_copy_serial = shadow.pixel_copy_serial = 0;
  }
  // gta4_quest_title_opt bit 1, arena.topt_on: a decided copy becomes a log entry the render worker replays (same
  // bytes, same offset; TitleOptLogCopy false: copied here as today).
  const bool topt_log = arena.topt_on;
  const auto copy = [&](const uint8_t* bank, uint32_t serial, uint32_t need, uint32_t& copy_serial,
                        uint32_t& copy_offset, uint32_t& copy_bytes, uint64_t& copy_hash,
                        uint32_t& offset, uint32_t& bytes, uint64_t& hash, uint32_t bank_index,
                        uint32_t bank_size) {
    if (copy_serial == serial && copy_bytes >= need) {
      offset = copy_offset;
      bytes = copy_bytes;
      hash = copy_hash;
      ++counts[kQuestLean3RingReuses];
      return;
    }
    const uint64_t cursor = ring_align(producer.ring_cursor);
    const uint64_t absolute = producer.ring_segment_offset + cursor;
    if (!topt_log || !TitleOptLogCopy(*arena.topt_log, shadow, bank_index, bank, bank_size, absolute, need))
        [[likely]] {
      std::memcpy(producer.ring_mapping + absolute, bank, need);
    }
    producer.ring_cursor = cursor + need;
    producer.frame_ring_bytes = producer.ring_cursor;
    copy_serial = serial;
    copy_offset = uint32_t(absolute);
    copy_bytes = need;
    copy_hash = producer.ring_validate ? XXH3_64bits(bank, need) : 0;
    offset = copy_offset;
    bytes = need;
    hash = copy_hash;
    ++counts[kQuestLean3RingCopies];
    counts[kQuestLean3RingBytes] += need;
  };
  uint32_t vertex_offset = 0, vertex_bytes = 0, pixel_offset = 0, pixel_bytes = 0;
  uint64_t vertex_hash = 0, pixel_hash = 0;
  {
    const TitleOptTimer topt_c4_timer(quest_topt::kC4Ns);
    copy(shadow.vertex.data(), shadow.vertex_serial, material->vertex_copy_bytes,
         shadow.vertex_copy_serial, shadow.vertex_copy_offset, shadow.vertex_copy_bytes,
         shadow.vertex_copy_hash, vertex_offset, vertex_bytes, vertex_hash, 0, uint32_t(kVertexConstantsSize));
    copy(shadow.pixel.data(), shadow.pixel_serial, material->pixel_copy_bytes,
         shadow.pixel_copy_serial, shadow.pixel_copy_offset, shadow.pixel_copy_bytes,
         shadow.pixel_copy_hash, pixel_offset, pixel_bytes, pixel_hash, 1, uint32_t(kPixelConstantsSize));
  }

  // C5 What this draw consumed reaches the device's next old command.
  QuestLeanAccumulateDirty(device, dirty_words);

  // Protection: the texture generations the old command would have published
  // (to the epoch its carrier gets; per-resource dedupe).
  if (texset->transient || texset->protection_epoch != quest_producer_protection_epoch_) {
    const TitleOptTimer topt_c5_timer(quest_topt::kC5Ns);
    std::array<const NativeTextureResource*, kTextureStageCount> resources{};
    size_t resource_count = 0;
    for (const QuestLeanTextureSet::Stage& stage : texset->stages)
      if (stage.resource && resource_count < resources.size())
        resources[resource_count++] = stage.resource;
    QuestProducerProtect(resources.data(), resource_count);
    texset->protection_epoch = quest_producer_protection_epoch_;
  }

  // C6 The record.
  const RenderPhase phase = view.phases.empty() ? RenderPhase::kUnknown : view.phases.back().first;
  const uint32_t phase_object = view.phases.empty() ? 0u : view.phases.back().second;
  const uint32_t index = arena.draw_count++;
  QuestLeanDraw& draw = arena.draws[index];
  draw.targets = targets;
  draw.fixed = fixed;
  draw.material = material;
  draw.texset = texset;
  draw.streams = streamset;
  draw.lighting = lighting_object;
  draw.device = device;
  draw.args.fill(0);
  if (indexed) {
    for (uint32_t arg = 0; arg < 9; ++arg) draw.args[arg] = uint32_t(args[1 + arg]);
    draw.wide_arg = args[10];
  } else {
    for (uint32_t arg = 0; arg < 5; ++arg) draw.args[arg] = uint32_t(args[1 + arg]);
    draw.wide_arg = args[6];
  }
  draw.render_phase_object = phase_object;
  draw.vertex_constants = vertex_offset;
  draw.pixel_constants = pixel_offset;
  draw.vertex_constant_bytes = uint16_t(vertex_bytes);
  draw.pixel_constant_bytes = uint16_t(pixel_bytes);
  draw.vertex_booleans = shadow.booleans[0];
  draw.pixel_booleans = shadow.booleans[1];
  draw.info = hits | kQuestLeanInfoRingConstants |
              (texset->transient ? kQuestLeanInfoTransient : 0u) |
              (compare_refs ? kQuestLeanInfoCompareRefs : 0u) | (producer.arena_slot << 8) |
              (producer.frame << 16);
  draw.dirty_components = dirty_components;
  draw.type = uint8_t(header.type);
  // Never the drop flag; S4 X: kQuestLeanDrawXf when the set rode on a step-3 touch (O1).
  draw.phase_flags = uint8_t((uint32_t(phase) & 0xFu) | (xf_hit ? uint32_t{kQuestLeanDrawXf} << 4 : 0u));
  if (xf_hit) [[unlikely]] ++counts[kQuestLean3XfHits];  // records (after every skip)
  arena.pending_offset[index] = uint32_t(producer_pending_state_.size());
  arena.ring_hash[size_t(index) * 2] = vertex_hash;
  arena.ring_hash[size_t(index) * 2 + 1] = pixel_hash;
  // The log end the worker replays to before expanding this record.
  if (topt_log) [[unlikely]] arena.topt_log_end[index] = arena.topt_log->cursor();
  // (arena.audit[index] is empty: the slot's open reset every entry its
  // previous frame used, and only C7 below fills one.)
  arena.pin_serial[index] = compare_refs ? record_pin_serial : 0;
  // The NdCmd masks (flags 0 on a frame that does not compute them: the worker must not
  // take an older frame's masks for this record).
  if (arena.nd_masks) [[unlikely]] {
    QuestLeanNdMasks& masks = arena.nd_masks[index];
    if (nd_masks) {
      masks = {dirty_runs.vertex, nd_vs_changed, dirty_runs.pixel, nd_ps_changed,
               uint32_t(NdCmd::kMasksValid) |
                   ((changed & DirtyStateComponentBit(DirtyStateComponent::kBooleanConstants))
                        ? uint32_t(NdCmd::kBoolChanged) : 0u) |
                   (booleans_dirty ? uint32_t(NdCmd::kBoolDirty) : 0u),
               0};
    } else {
      masks.flags = 0;
    }
  }
  ++counts[kQuestLean3Records];
  // SDC SR0 / SR1 (gta4_quest_sdc bits 256 / 1024): the item id of a static model command's record (taken once:
  // the id's ordinal advances per call), for the structure census (count only) and for the recorder's shadow item
  // table (the worker copies it into the expansion). The side array, once allocated, is written for every record:
  // a slot never keeps an older frame's id.
  {
    const bool sdc_struct = quest_xr::SdcStructOn(), sdc_item = quest_xr::SdcItemOn();
    if (sdc_item && !arena.sdc_item) [[unlikely]] {
      arena.sdc_item.reset(new uint64_t[kQuestLeanArenaDraws]);
      std::fill_n(arena.sdc_item.get(), index, uint64_t{0});
    }
    if (sdc_struct || arena.sdc_item) [[unlikely]] {
      uint32_t sdc_slot = 0;
      const uint64_t sdc_id = sdc_struct || sdc_item ? quest_xr::SdcTagNext(&sdc_slot) : 0;
      if (arena.sdc_item) arena.sdc_item[index] = sdc_item ? sdc_id : 0;
      if (sdc_struct)
        QuestSdcStructRecord(sdc_id, sdc_slot, targets, fixed, material, texset,
                             lighting_object && lighting_object->lighting.role != LightPassRole::kNone
                                 ? static_cast<const void*>(lighting_object) : nullptr,
                             pixel_offset, producer.frame);
    }
  }

  // quest/sr3/sr3_template.h; gta4_quest_rage_shadow bit 4, count only: what this record interned, for the title
  // hook's template shadow. Off: one thread-local read.
  if (uint64_t* const sr3_tap = quest_xr::Sr3TapGet()) [[unlikely]] {
#include "sr3/sr3_tap_capture.inc"
  }

  // C7 Audit (every gta4_quest_lean_audit-th record): the old capture of the
  // same title command into a scratch command (idempotent cache fills only,
  // see quest_lean_audit_scratch_); the worker compares it with the
  // expansion (O1). Idempotent only while the validate-once clock is the one
  // phase B saw (else the scratch's vertex-texture recheck / sampled buffer
  // validation would act again): a moved clock skips the record ('race').
  // Transient sets are recaptured per draw (a new owning reference): counted
  // as sampled, not audited, so the coverage is visible.
  if (producer.audit_every && producer.audit_phase++ % producer.audit_every == 0) [[unlikely]] {
    ++counts[kQuestLean3AuditEligible];
    // P3b: the fast dirty runs against the generic builder (DeltaXcheck must
    // stay 0).
    {
      DirtyStateDelta& delta = quest_lean_dirty_delta_;
      BuildDirtyStateDeltaUnchecked(dirty_words, NativeConstantDirtyLayout(), delta,
                                    quest_lean_dirty_scratch_);
      ++counts[kQuestLean3DeltaChecked];
      if (!QuestLeanRunsEqual(dirty_runs.vertex, delta.vertex_constant_ranges) ||
          !QuestLeanRunsEqual(dirty_runs.pixel, delta.pixel_constant_ranges) ||
          delta.boolean_constant_mask.Any() != dirty_runs.booleans ||
          delta.TouchedComponents() != touched) {
        ++counts[kQuestLean3DeltaXcheck];
      }
    }
    if (texset->transient) {
    } else if (g_native_memory_profile_event_frame.load(std::memory_order_relaxed) != event_frame) {
      ++counts[kQuestLean3AuditRace];
    } else {
      auto scratch = native_command_pool_.Make();
      quest_lean_audit_scratch_ = true;
      const bool captured = ValidateAndCopyCommand(title_command, title_command_size, *scratch);
      quest_lean_audit_scratch_ = false;
      if (captured) {
        arena.audit[index] = std::move(scratch);
        draw.info |= kQuestLeanInfoAudited;
        ++counts[kQuestLean3Audited];
        if (xf_hit) [[unlikely]] ++counts[kQuestLean3AuditXf];  // S4 X: an X record sampled
      } else {
        ++counts[kQuestLean3AuditRejects];
      }
    }
  }

  // C8 A carrier when no old command came for gta4_quest_lean_flush records.
  if (++quest_lean_records_since_carrier_ >= producer.flush_every) QuestLeanEmitFlushCarrier();
  return true;
}

// ===========================================================================
// P3 (gta4_quest_lean 2): worker expansion (render worker)
// ===========================================================================
//
// RenderWorkerMain, right after taking a command that carries a span: every
// record of the span becomes a pooled NativeCommand (quest_lean_expand_pool_),
// filled the way the old path's draw stands after the worker's switch, and is
// retained like one (retain_assembled: protection, scan points, read epochs,
// constant bound), ahead of its carrier. Before each record the part of the
// carrier's pending_state captured before it is applied, so pipeline_state_
// is exactly mode 0's and SnapshotPipeline(draw) is the real call (pointer
// sharing, declaration objects, shader resolution, hints: byte-exact).
//
// Constants: the record names the producer's ring copy (host order, the
// prefix its shaders read). The draw's shader_state holds synthesized
// ConstantStateVersions (no delta, no parent; Materialize builds the guest
// bank from the ring bytes if a non-ring path needs them) and its worker_*_
// constants_offset name the copy directly (ring serial of the frame being
// assembled, as WriteWorkerRingConstants). A new shader_state is made exactly
// when the old path's ApplyShaderConstantDelta would make one (after an old
// draw / clear / device reset, another device, a reported component or a
// changed bank: dirty_components != 0) or the copy differs (a larger prefix).
//
// Resources: the record's sets name resources pinned in a producer pin frame
// carried by this carrier or an earlier command (released with a frame at or
// after this one); raw references (gta4_quest_raw_refs 1) or, in compare mode
// (2), owning references locked here (a failed lock is counted 'DEAD').
// Texture generations: the producer epoch set of the carrier's epoch, kept
// by ReleaseQuestProducerProtection's cap until this expansion retained them.

uint32_t Gta4NativeGraphicsSystem::QuestLeanBeginSpan(const NativeCommand& carrier) {
  if (!quest_lean_worker_) quest_lean_worker_ = std::make_shared<QuestLeanWorker>();
  QuestLeanWorker& worker = *quest_lean_worker_;
  auto& live = worker.live;
  const QuestLeanSpan& span = carrier.quest_lean_span;
  ++live[kQuestLean3WSpans];
  if (carrier.type == kQuestLeanFlushCommand) ++live[kQuestLean3WFlushCarriers];
  live[kQuestLean3WRecords] += span.count;
  const uint32_t slot = span.slot;
  const QuestLeanArena* arena = slot < kQuestLeanArenaSlots ? &QuestLeanArenas()[slot] : nullptr;
  // arena.frame / draws / side arrays change only when the producer reopens
  // the slot, after this worker reported the frame done (never for a live span).
  const bool valid = arena && span.frame && span.frame % kQuestLeanArenaSlots == slot &&
                     arena->frame == span.frame && arena->draws && arena->pending_offset &&
                     uint64_t(span.first) + span.count <= kQuestLeanArenaDraws;
  if (!valid) {
    ++live[kQuestLean3WStale];
    if (worker.live_other_logged < 8) {
      ++worker.live_other_logged;
      QuestLeanLog(fmt::format(
          "lean3 worker STALE SPAN carrier={} seq={} slot={} frame={} arena-frame={} first={} "
          "count={}",
          CommandTypeName(carrier.type), carrier.diagnostic_submit_sequence, slot, span.frame,
          arena ? arena->frame : 0u, span.first, span.count));
    }
    return 0;
  }
  // Records vs expansions of the lean frame (reconciled at its Present, as
  // P2's O1 checks: 'LOST' / 'EXTRA' in the "lean O1:" line).
  const uint32_t frame = span.frame & 0xFFFFu;
  if (worker.slot_frame[slot] != frame) {
    worker.slot_frame[slot] = frame;
    worker.slot_checked[slot] = 0;
  }
  worker.slot_checked[slot] += span.count;
  return span.count;
}

size_t Gta4NativeGraphicsSystem::QuestLeanSpanPendingOffset(const NativeCommand& carrier,
                                                            uint32_t index, size_t applied) {
  const QuestLeanSpan& span = carrier.quest_lean_span;
  const QuestLeanArena& arena = QuestLeanArenas()[span.slot];
  const size_t offset = arena.pending_offset[span.first + index];
  const size_t size = carrier.pending_state.size();
  // The producer's offsets are non-decreasing and within the carrier's
  // pending_state (the same stream it swapped into the carrier): anything else
  // applies Set* commands at the wrong record (nothing downstream sees it).
  if (offset > size || offset < applied) [[unlikely]] {
    QuestLeanWorker& worker = *quest_lean_worker_;  // QuestLeanBeginSpan made it
    ++worker.live[kQuestLean3WPendingClamp];
    if (worker.live_other_logged < 8) {
      ++worker.live_other_logged;
      QuestLeanLog(fmt::format(
          "lean3 worker PENDING-CLAMP carrier={} seq={} frame={} record={} offset={} applied={} "
          "pending={}",
          CommandTypeName(carrier.type), carrier.diagnostic_submit_sequence, span.frame,
          span.first + index, offset, applied, size));
    }
  }
  return std::min(offset, size);
}

void Gta4NativeGraphicsSystem::QuestLeanNotePendingSplit() {
  if (!quest_lean_worker_) quest_lean_worker_ = std::make_shared<QuestLeanWorker>();
  ++quest_lean_worker_->live[kQuestLean3WPendingSplit];
}

void Gta4NativeGraphicsSystem::QuestLeanEndSpan(const NativeCommand& carrier, uint32_t insert_index,
                                                uint32_t expanded) {
  if (!expanded) return;
  const QuestLeanSpan& span = carrier.quest_lean_span;
  // O7 / P5: where the span landed in the frame being assembled.
  (pipelined_recording_ ? quest_assembly_lean_spans_ : quest_frame_lean_spans_)
      .push_back(QuestLeanSpanEntry{insert_index, span.first, expanded, span.frame});
}

bool Gta4NativeGraphicsSystem::QuestLeanExpandRecord(
    const NativeCommand& carrier, uint32_t index,
    const std::vector<std::pair<RenderPhase, uint32_t>>& phases,
    NativeCommandPool<NativeCommand>::Owner& out) {
  QuestLeanWorker& worker = *quest_lean_worker_;  // QuestLeanBeginSpan made it
  auto& live = worker.live;
  const QuestLeanSpan& span = carrier.quest_lean_span;
  QuestLeanArena& arena = QuestLeanArenas()[span.slot];
  const uint32_t record = span.first + index;
  const QuestLeanDraw& lean = arena.draws[record];
  // gta4_quest_title_opt bit 1: the frame's constant-copy log up to this record (its ring prefixes, and every
  // earlier one, in the ring before anything reads them), whatever happens to the record below.
  if (arena.topt_on) [[unlikely]] {
    const quest_topt::RingRange segment =
        quest_topt::SegmentRange(quest_lean_ring_base_, quest_lean_ring_segment_bytes_, kQuestLeanRingSegments,
                                 worker_constant_ring_.capacity, span.frame);
    TitleOptWorkerReplay(arena, span.frame, arena.topt_log_end[record], worker_constant_ring_.mapping, segment.lo,
                         segment.hi, true);
  }
  // The audit scratch is taken over first: a record dropped below (STALE /
  // DEAD) destroys it here too, instead of leaving it in the static arena.
  NativeCommandPool<NativeCommand>::Owner audit_scratch;
  if ((lean.info & kQuestLeanInfoAudited) && arena.audit) [[unlikely]]
    audit_scratch = std::move(arena.audit[record]);
  const CommandType type = CommandType(lean.type);
  const bool indexed = type == CommandType::kDrawIndexedPrimitive;
  const uint8_t* const ring = worker_constant_ring_.mapping;
  if ((!indexed && type != CommandType::kDrawPrimitive) ||
      !(lean.info & kQuestLeanInfoRingConstants) || !ring || !lean.targets || !lean.fixed ||
      !lean.material || !lean.texset || !lean.streams || !lean.lighting) {
    ++live[kQuestLean3WStale];
    return false;
  }
  const QuestLeanTargets& targets = *lean.targets;
  const QuestLeanFixed& fixed = *lean.fixed;
  const QuestLeanMaterial& material = *lean.material;
  const QuestLeanTextureSet& texset = *lean.texset;
  const QuestLeanStreamSet& streams = *lean.streams;
  // gta4_quest_xf nc / N = 1 / N <= 16: the lifetime canary of every stream resource the record names (an X
  // record's resources live through its node's owners, not this frame's pins).
  if (g_xf_canary_check.load(std::memory_order_relaxed)) [[unlikely]] {
    for (uint32_t stream = 0; stream <= kVertexStreamCount; ++stream) {
      const auto* const resource = static_cast<const NativeBufferResource*>(
          stream < kVertexStreamCount ? QuestLeanStreamAt(streams, stream).resource : streams.index_resource);
      if (resource && resource->quest_xf_canary.load(std::memory_order_relaxed) !=
                          NativeBufferResource::kQuestXfCanaryAlive)
        XfAnyAdd(quest_xf::kXfDead);
    }
  }
  const QuestLeanLighting& lighting = *lean.lighting;

  out = quest_lean_expand_pool_.Make();
  NativeCommand& e = *out;
  e.type = type;
  // The title command as the old capture copied it (the canonical arguments;
  // dirty_state zero: nothing after the capture reads it).
  if (indexed) {
    DrawIndexedPrimitiveCommand draw{};
    draw.device = lean.device;
    draw.light_trace_id = lighting.light_trace_id;
    draw.light_trace_technique = lighting.light_trace_technique;
    draw.light_trace_mode = lighting.light_trace_mode;
    draw.primitive_type = lean.args[0];
    draw.base_vertex = int32_t(lean.args[1]);
    draw.start_index = lean.args[2];
    draw.index_count = lean.args[3];
    draw.primitive_restart_enabled = lean.args[4];
    draw.primitive_restart_index = lean.args[5];
    draw.caller = lean.args[6];
    draw.origin_flags = lean.args[7];
    draw.command_list = lean.args[8];
    draw.draw_id = lean.wide_arg;
    draw.lighting = lighting.lighting;
    e.bytes.resize(sizeof(draw));
    std::memcpy(e.bytes.data(), &draw, sizeof(draw));
  } else {
    DrawPrimitiveCommand draw{};
    draw.device = lean.device;
    draw.light_trace_id = lighting.light_trace_id;
    draw.light_trace_technique = lighting.light_trace_technique;
    draw.light_trace_mode = lighting.light_trace_mode;
    draw.flags = lean.args[0];
    draw.primitive_type = lean.args[1];
    draw.start_vertex = lean.args[2];
    draw.vertex_count = lean.args[3];
    draw.instance_flags = lean.args[4];
    draw.depth_bias_bits = lean.wide_arg;
    draw.lighting = lighting.lighting;
    e.bytes.resize(sizeof(draw));
    std::memcpy(e.bytes.data(), &draw, sizeof(draw));
  }
  e.lighting = lighting.lighting;
  e.light_trace_id = lighting.light_trace_id;
  e.light_trace_technique = lighting.light_trace_technique;
  e.light_trace_mode = lighting.light_trace_mode;

  // Resources: raw (pinned) or, in compare mode, owning (locked here).
  const bool owning_refs = (lean.info & kQuestLeanInfoCompareRefs) != 0;
  bool dead = false;
  const auto reference = [&](const auto* resource, const auto& weak, auto& field, uint32_t bit) {
    using Resource = std::remove_cvref_t<decltype(*resource)>;
    if (!resource) return;
    if (owning_refs) {
      std::shared_ptr<const Resource> owner = weak.lock();
      if (!owner || owner.get() != resource) {
        dead = true;
        return;
      }
      field = std::move(owner);
      e.quest_compare_raw_mask |= uint64_t(1) << bit;  // raw in mode 1 (pinned)
    } else {
      field = ResourceRef<Resource>::Raw(resource);
    }
  };
  e.used_texture_mask = material.used_texture_mask;
  for (const QuestLeanTextureSet::Stage& stage : texset.stages) {
    if (stage.stage >= kTextureStageCount) continue;
    xenos::xe_gpu_texture_fetch_t& fetch = e.texture_fetches[stage.stage];
    fetch.dword_0 = stage.fetch[0];
    fetch.dword_1 = stage.fetch[1];
    fetch.dword_2 = stage.fetch[2];
    fetch.dword_3 = stage.fetch[3];
    fetch.dword_4 = stage.fetch[4];
    fetch.dword_5 = stage.fetch[5];
    reference(stage.resource, stage.weak, e.textures[stage.stage],
              NativeCommand::kQuestCompareTextureBit + stage.stage);
  }
  // A compact set holds the present slots only; an absent slot has no resource (and `reference`
  // does nothing for none), as in the full write.
  for (uint32_t mask = streams.compact ? streams.compact_present : (uint32_t{1} << kVertexStreamCount) - 1; mask;
       mask &= mask - 1) {
    const uint32_t stream = uint32_t(std::countr_zero(mask));
    reference(streams.streams[stream].resource, streams.streams[stream].weak,
              e.vertex_buffers[stream], stream);
  }
  reference(streams.index_resource, streams.index_weak, e.index_buffer,
            NativeCommand::kQuestCompareIndexBit);
  if (dead) [[unlikely]] {
    ++live[kQuestLean3WDead];
    if (worker.live_other_logged < 8) {
      ++worker.live_other_logged;
      QuestLeanLog(fmt::format("lean3 worker DEAD RESOURCE frame={} record={} carrier={} seq={}",
                               span.frame, record, CommandTypeName(carrier.type),
                               carrier.diagnostic_submit_sequence));
    }
    out.reset();
    return false;
  }

  // Fixed state (decoded, after the worker's depth-clamp edit) and targets.
  e.fixed_function_state = fixed.state;
  e.captured_fixed_function_state_hash = fixed.captured_hash;
  e.recorded_fixed_function_state_hash = fixed.recorded_hash;
  for (uint32_t target = 0; target < kRenderTargetCount; ++target)
    e.snapshot_render_targets[target] = targets.descriptors[target];
  e.snapshot_depth_stencil = targets.descriptors[kRenderTargetCount];

  // The worker's phase stack (the record's phase is the mirror's: cross-check).
  e.render_phase = phases.empty() ? RenderPhase::kUnknown : phases.back().first;
  e.render_phase_object = phases.empty() ? 0u : phases.back().second;
  const bool phase_differs = (uint32_t(e.render_phase) & 0xFu) != (lean.phase_flags & 0xFu) ||
                             e.render_phase_object != lean.render_phase_object;
  if (phase_differs) [[unlikely]] ++live[kQuestLean3WXcheckPhase];

  e.dirty_components = lean.dirty_components;
  e.diagnostic_submit_sequence = carrier.diagnostic_submit_sequence;
  e.diagnostic_producer_epoch = carrier.diagnostic_producer_epoch;
  e.quest_draw_key = {targets.id, fixed.id, material.id, texset.id, streams.id};
  // S3 P5-0 (quest/cpu/p5_side.inc, gta4_quest_p5 bit 1): what only the expansion knows, for its record.
  if (g_p5_wk.asm_recs.on) [[unlikely]]
    P5NoteExpand(&e, (lean.info & kQuestLeanInfoTransient) != 0, streams.volatile_set);
  // The record's NdCmd masks (flags 0: none computed).
  if (arena.nd_masks) [[unlikely]] {
    const QuestLeanNdMasks& masks = arena.nd_masks[record];
    // The producer's "changed" groups are relative to the device's previous RECORD. That is
    // this command's previous lean command only when no record in between was dropped
    // (STALE / DEAD above, or a span not expanded): after a gap inside the frame the masks
    // are withheld (flags 0, "nomask": A keys break) - a dropped record's changes would be
    // missing and a run could link over them. Record 0 starts a frame: runs never span
    // frames (the census and E9 break at the frame's clears / end), so it keeps its masks.
    const uint64_t nd_id = uint64_t(span.frame) << 32 | record;
    const bool nd_follows = record == 0 || worker.nd_masks_next == nd_id;
    worker.nd_masks_next = nd_id + 1;
    e.nd_cmd.flags = nd_follows ? uint8_t(masks.flags) : uint8_t(0);
    if (e.nd_cmd.flags & NdCmd::kMasksValid) {
      e.nd_cmd.vs_dirty = masks.vs_dirty;
      e.nd_cmd.vs_changed = masks.vs_changed;
      e.nd_cmd.ps_dirty = masks.ps_dirty;
      e.nd_cmd.ps_changed = masks.ps_changed;
    }
  }
  // O7: the record this expansion stands for (frame, record + 1).
  e.quest_lean_record = (uint64_t(span.frame) << 32) | (uint64_t(record) + 1);
  e.quest_sdc_item = arena.sdc_item ? arena.sdc_item[record] : 0;  // SDC SR1 (pooled: always written)
  // Compare mode (gta4_quest_raw_refs 2): the pin frame the record's pins
  // went into, checked at the frame clear like an old command's
  // (QuestReleaseFramePins: no earlier clear may have released it).
  if (owning_refs && arena.pin_serial) e.quest_pin_serial = arena.pin_serial[record];

  // The record against the worker's real Set* state (what the mirror predicted).
  {
    const NativePipelineState& real = pipeline_state_;
    uint32_t differ = 0;
    if (real.vertex_shader != material.vertex_shader || real.pixel_shader != material.pixel_shader)
      differ |= 1u << 0;
    if (real.vertex_declaration != material.declaration) differ |= 1u << 1;
    const NativeVertexDeclaration* resolved = real.vertex_declaration_resource.get();
    const NativeVertexDeclaration* mirrored = material.declaration_resource.get();
    if (bool(resolved) != bool(mirrored) ||
        (resolved && (resolved->content_hash != mirrored->content_hash ||
                      resolved->maximum_stream != mirrored->maximum_stream))) {
      differ |= 1u << 2;
    }
    for (const QuestLeanTextureSet::Stage& stage : texset.stages)
      if (stage.stage < kTextureStageCount && real.textures[stage.stage] != stage.state_handle)
        differ |= 1u << 3;
    for (uint32_t stream = 0; stream < kVertexStreamCount; ++stream) {
      const auto& binding = real.vertex_streams[stream];
      const quest_r112::StreamValues recorded = QuestLeanStreamAt(streams, stream);
      if (binding.buffer != recorded.state_handle || binding.offset != recorded.offset ||
          binding.stride != recorded.stride || binding.stride_words != recorded.stride_words) {
        differ |= 1u << 4;
      }
    }
    if (real.index_buffer != streams.index_state_handle) differ |= 1u << 5;
    if (real.depth_stencil_trace_wrapper != targets.depth_stencil_trace_wrapper ||
        real.depth_stencil_trace_caller != targets.depth_stencil_trace_caller) {
      differ |= 1u << 6;
    }
    if (differ) [[unlikely]] ++live[kQuestLean3WXcheckState];
    if ((differ || phase_differs) && worker.live_xcheck_logged < 16) [[unlikely]] {
      ++worker.live_xcheck_logged;
      QuestLeanLog(fmt::format(
          "lean3 worker XCHECK frame={} record={} seq={} state-bits={:#x} (vs/ps decl decl-object "
          "textures streams ib ds-trace) vs={:08X}/{:08X} ps={:08X}/{:08X} decl={:08X}/{:08X} "
          "phase={}/{} object={:08X}/{:08X}",
          span.frame, record, carrier.diagnostic_submit_sequence, differ, real.vertex_shader,
          material.vertex_shader, real.pixel_shader, material.pixel_shader,
          real.vertex_declaration, material.declaration, uint32_t(e.render_phase),
          lean.phase_flags & 0xFu, e.render_phase_object, lean.render_phase_object));
    }
  }

  // The real pipeline snapshot (shared with the previous draw exactly as in mode 0).
  e.pipeline_state = SnapshotPipeline(e, true);
  QuestNoteCompareSnapshot(e, NativeCommand::kQuestComparePipelineBit);
  const NativePipelineState* state = e.pipeline_state.get();
  const NativeShader* vertex_shader = state ? state->vertex_shader_resource : nullptr;
  const NativeShader* pixel_shader = state ? state->pixel_shader_resource : nullptr;
  const uint32_t vertex_prefix = NativeConstantUploadPrefix(vertex_shader, kVertexConstantsSize);
  const uint32_t pixel_prefix = NativeConstantUploadPrefix(pixel_shader, kPixelConstantsSize);
  if (vertex_prefix > lean.vertex_constant_bytes || pixel_prefix > lean.pixel_constant_bytes)
      [[unlikely]] {
    ++live[kQuestLean3WPrefixShort];
    if (worker.live_other_logged < 8) {
      ++worker.live_other_logged;
      QuestLeanLog(fmt::format("lean3 worker PREFIX-SHORT frame={} record={} vs={}/{} ps={}/{}",
                               span.frame, record, vertex_prefix, lean.vertex_constant_bytes,
                               pixel_prefix, lean.pixel_constant_bytes));
    }
  }

  // Constant versions: one per ring copy of this lean frame.
  // A reference to the bank's cached version (each call touches only its own
  // bank's entry, so both references stay valid).
  const auto version_of = [&](uint32_t bank, uint32_t offset, uint32_t bytes, uint64_t hash,
                              size_t bank_size) -> const std::shared_ptr<const ConstantStateVersion>& {
    QuestLeanLiveVersion& cached = quest_lean_live_versions_[bank];
    if (cached.version && cached.frame == span.frame && cached.offset == offset &&
        cached.bytes == bytes) {
      ++live[kQuestLean3WVersionsReused];
      return cached.version;
    }
    std::shared_ptr<ConstantStateVersion> version = MakeConstantStateVersion();
    version->token = {0x4C45414E00000000ull | bank, ++quest_lean_version_counter_};  // "LEAN"
    version->byte_size = bank_size;
    version->quest_lean_host = ring + offset;
    version->quest_lean_host_bytes = bytes;
    version->quest_lean_host_hash = hash;
    cached.frame = span.frame;
    cached.offset = offset;
    cached.bytes = bytes;
    cached.version = std::move(version);
    ++live[kQuestLean3WVersionsNew];
    return cached.version;
  };
  const uint64_t vertex_hash = arena.ring_hash ? arena.ring_hash[size_t(record) * 2] : 0;
  const uint64_t pixel_hash = arena.ring_hash ? arena.ring_hash[size_t(record) * 2 + 1] : 0;
  const std::shared_ptr<const ConstantStateVersion>& vertex_version = version_of(
      0, lean.vertex_constants, lean.vertex_constant_bytes, vertex_hash, kVertexConstantsSize);
  const std::shared_ptr<const ConstantStateVersion>& pixel_version = version_of(
      1, lean.pixel_constants, lean.pixel_constant_bytes, pixel_hash, kPixelConstantsSize);
  const std::array<uint32_t, 2> booleans{lean.vertex_booleans, lean.pixel_booleans};
  if (!quest_lean_booleans_valid_ || quest_lean_last_booleans_ != booleans) {
    ++quest_lean_bool_revision_;
    quest_lean_last_booleans_ = booleans;
    quest_lean_booleans_valid_ = true;
  }
  // The old path's rule (ApplyShaderConstantDelta): the snapshot is shared
  // while versions, booleans and component versions are unchanged; for a
  // record that is "the previous constant command was this device's lean
  // draw and nothing was reported" (dirty_components != 0 bumps a component
  // or names a changed bank).
  const NativeShaderState* previous = quest_lean_shader_snapshot_.get();
  const bool share = quest_lean_last_was_lean_ && quest_lean_last_device_ == lean.device &&
                     !lean.dirty_components && previous &&
                     previous->vertex_constants == vertex_version &&
                     previous->pixel_constants == pixel_version &&
                     previous->vertex_booleans == booleans[0] &&
                     previous->pixel_booleans == booleans[1];
  if (share) {
    ++live[kQuestLean3WShaderReused];
  } else {
    auto fresh = std::allocate_shared<NativeShaderState>(
        std::pmr::polymorphic_allocator<NativeShaderState>(&snapshot_pool_));
    fresh->versions.components[size_t(DirtyStateComponent::kVertexConstants)] =
        vertex_version->token;
    fresh->versions.components[size_t(DirtyStateComponent::kPixelConstants)] =
        pixel_version->token;
    fresh->versions.components[size_t(DirtyStateComponent::kBooleanConstants)] =
        StateVersionStamp{0x4C45414E0000B001ull, quest_lean_bool_revision_};
    fresh->vertex_constants = vertex_version;
    fresh->pixel_constants = pixel_version;
    fresh->vertex_booleans = booleans[0];
    fresh->pixel_booleans = booleans[1];
    QuestRetireSnapshot(quest_lean_shader_snapshot_, quest_lean_shader_snapshot_raw_);
    quest_lean_shader_snapshot_ = std::move(fresh);
    ++live[kQuestLean3WShaderNew];
  }
  e.shader_state = QuestSnapshotRef(quest_lean_shader_snapshot_, quest_lean_shader_snapshot_raw_);
  QuestNoteCompareSnapshot(e, NativeCommand::kQuestCompareShaderBit);
  quest_lean_last_was_lean_ = true;
  quest_lean_last_device_ = lean.device;
  // Lazy versions are identified by address (ApplyShaderConstantDelta).
  e.vertex_constants_hash =
      uint64_t(reinterpret_cast<uintptr_t>(e.shader_state->vertex_constants.get()));
  e.pixel_constants_hash =
      uint64_t(reinterpret_cast<uintptr_t>(e.shader_state->pixel_constants.get()));

  // SnapshotDrawConstants' worker-side fields.
  QuestWriteRecorderHints(e);
  if (REXCVAR_GET(gta4_native_worker_constant_hash)) {
    // The upload hashes stay 0 (the ring path does not read them; a fallback
    // upload then only skips the content dedupe).
    if (REXCVAR_GET(gta4_native_worker_constant_ring) &&
        REXCVAR_GET(gta4_native_partial_constant_upload) &&
        worker_ring_valid_.load(std::memory_order_acquire)) {
      e.worker_vertex_constants_offset = lean.vertex_constants;
      e.worker_pixel_constants_offset = lean.pixel_constants;
      e.worker_ring_serial = worker_ring_serial_;
    }
    e.pipeline_memo_signature = fixed.memo_signature;
    e.texture_inputs_signature = 0;
    if (state && e.used_texture_mask) {
      // As SnapshotDrawConstants (NativePreparedTextureInputsEqual's inputs).
      struct StageInputs {
        uint32_t stage;
        uint32_t pipeline_texture;
        uint64_t resource;
        xenos::xe_gpu_texture_fetch_t fetch;
      };
      std::array<StageInputs, kTextureStageCount> stages;
      size_t count = 0;
      for (uint32_t mask = e.used_texture_mask; mask; mask &= mask - 1) {
        const uint32_t stage = uint32_t(std::countr_zero(mask));
        if (stage >= e.textures.size()) break;
        StageInputs& inputs = stages[count++];
        std::memset(&inputs, 0, sizeof(inputs));
        inputs.stage = stage;
        inputs.pipeline_texture = state->textures[stage];
        inputs.resource = uint64_t(reinterpret_cast<uintptr_t>(e.textures[stage].get()));
        inputs.fetch = e.texture_fetches[stage];
      }
      const uint64_t hash = XXH3_64bits_withSeed(stages.data(), count * sizeof(StageInputs),
                                                 e.used_texture_mask);
      e.texture_inputs_signature = hash ? hash : 1;
    }
  }
  // Prewarming resolves recorder-owned surfaces and pipeline caches.
  if (!pipelined_recording_) TryPrewarmDrawPipeline(e);

  // Audited records: O1 against the producer's old capture of the same command.
  if (lean.info & kQuestLeanInfoAudited) [[unlikely]] {
    if (audit_scratch) {
      QuestLeanAuditO1(e, *audit_scratch, lean);
    } else {
      ++live[kQuestLean3WAuditMissing];
    }
  }
  ++live[kQuestLean3WExpanded];
  return true;
}

// the producer's scratch ValidateAndCopyCommand of the record's title command
// (complete guest VS/PS banks and booleans), completed the way the worker's
// draw case would complete it, against the expansion itself. Shared with the
// expansion: pipeline_state (the real snapshot; the record's Set* view is
// checked by the XCHECK counters) and the render phase. So every
// pipeline_state-derived digest field (state targets, stream / texture / IB
// state handles, water, vertex texture mask, prefix, hints) is equal by
// construction here: only XCHECK-STATE / XCHECK-PHASE and the PENDING-*
// counters cover the pending_state interleave. (The Set* RT/DS are not
// cross-checked: a draw's snapshot carries the register file's targets, which
// O1 compares, and the Set* RT/DS only bump the snapshot version.)
// dirty_components: the scratch's own, with the constant "changed" bits of
// the record (they need mode 0's worker bank, which is stale in mode 2).
// Constants: the record's ring bytes against the scratch's complete banks.
void Gta4NativeGraphicsSystem::QuestLeanAuditO1(const NativeCommand& expanded, NativeCommand& old,
                                                const QuestLeanDraw& lean) {
  QuestLeanWorker& worker = *quest_lean_worker_;
  auto& live = worker.live;
  ++live[kQuestLean3WAudited];
  // Audit coverage of the capture's fast paths.
  if (lean.info & (uint32_t{1} << kQuestLeanTableStreams)) ++live[kQuestLean3WAuditStreamsHit];
  if (lean.info & kQuestLeanInfoStreamsMemo) ++live[kQuestLean3WAuditStreamsMemo];
  if (lean.info & kQuestLeanInfoTexsetMru) ++live[kQuestLean3WAuditTexsetMru];
  if (lean.info & kQuestLeanInfoTargetsRaw) ++live[kQuestLean3WAuditTargetsRaw];
  if ((lean.phase_flags >> 4) & kQuestLeanDrawXf) ++live[kQuestLean3WAuditXf];  // S4 X
  old.render_phase = expanded.render_phase;
  old.render_phase_object = expanded.render_phase_object;
  uint32_t active_color_mask = 0;
  for (uint32_t target = 0; target < kRenderTargetCount; ++target)
    if (old.snapshot_render_targets[target].handle) active_color_mask |= 1u << target;
  ApplyWorkerDepthClamp(old.fixed_function_state, active_color_mask, old.lighting);
  old.recorded_fixed_function_state_hash = HashFixedFunctionState(old.fixed_function_state);
  old.pipeline_memo_signature = 0;
  if (REXCVAR_GET(gta4_native_worker_constant_hash)) {
    const uint64_t memo_signature =
        HashNativeFixedFunctionState(NativePipelineMemoState(old.fixed_function_state));
    old.pipeline_memo_signature = memo_signature ? memo_signature : 1;
  }
  old.pipeline_state = expanded.pipeline_state;
  QuestWriteRecorderHints(old);
  constexpr DirtyStateComponentMask kConstantComponents =
      DirtyStateComponentBit(DirtyStateComponent::kVertexConstants) |
      DirtyStateComponentBit(DirtyStateComponent::kPixelConstants) |
      DirtyStateComponentBit(DirtyStateComponent::kBooleanConstants);
  old.dirty_components = DirtyStateComponentMask((old.dirty_components & ~kConstantComponents) |
                                                 (lean.dirty_components & kConstantComponents));

  CanonicalDrawInputs old_inputs;
  FillCanonicalDrawInputs(old, true, old_inputs);
  CanonicalDrawInputs lean_inputs;
  FillCanonicalDrawInputs(expanded, true, lean_inputs);
  const NativePipelineState* state = expanded.pipeline_state.get();
  const NativeShader* vertex_shader = state ? state->vertex_shader_resource : nullptr;
  const NativeShader* pixel_shader = state ? state->pixel_shader_resource : nullptr;
  const NativeShaderConstantDelta& delta = old.shader_constant_delta;
  old_inputs.has_shader_state = 1;
  old_inputs.vertex_booleans = delta.booleans_present ? delta.booleans[0] : 0u;
  old_inputs.pixel_booleans = delta.booleans_present ? delta.booleans[1] : 0u;
  const auto old_bank = [](CanonicalDrawInputs::Bank& out, const ConstantPayloadDelta& bank,
                           const NativeShader* shader, size_t bank_size) {
    out = {};
    out.prefix = NativeConstantUploadPrefix(shader, bank_size);
    const bool complete = bank.complete_snapshot && bank.payload.size() == bank_size &&
                          bank.ranges.size() == 1 && bank.ranges[0].destination_offset == 0 &&
                          bank.ranges[0].payload_offset == 0 &&
                          bank.ranges[0].byte_count == bank_size;
    out.available = complete ? 1 : 0;
    out.bytes = complete ? bank.payload.data() : nullptr;
    out.guest_endian = true;
  };
  old_bank(old_inputs.vertex_bank, delta.vertex_constants, vertex_shader, kVertexConstantsSize);
  old_bank(old_inputs.pixel_bank, delta.pixel_constants, pixel_shader, kPixelConstantsSize);
  // The lean side reads what the expansion actually binds (its shader_state's
  // synthesized versions), not the record: a wrong version cache / sharing /
  // worker offset then shows. Binding other bytes than the record's ring copy
  // is XCHECK-CONST (must stay 0).
  const uint8_t* ring = worker_constant_ring_.mapping;
  const NativeShaderState* bound_state = expanded.shader_state.get();
  bool const_differs = !bound_state || !bound_state->vertex_constants ||
                       !bound_state->pixel_constants;
  const auto lean_bank = [&](CanonicalDrawInputs::Bank& out, const ConstantStateVersion* version,
                             const NativeShader* shader, size_t bank_size, uint32_t offset,
                             uint32_t bytes, uint32_t worker_offset) {
    out = {};
    out.prefix = NativeConstantUploadPrefix(shader, bank_size);
    const uint8_t* host = version ? version->quest_lean_host : nullptr;
    const uint32_t host_bytes = version ? version->quest_lean_host_bytes : 0u;
    if (!ring || host != ring + offset || host_bytes != bytes ||
        (worker_offset && worker_offset != offset)) {
      const_differs = true;
    }
    out.available = host && host_bytes >= out.prefix ? 1 : 0;
    out.bytes = out.available ? host : nullptr;
    out.guest_endian = false;
  };
  lean_bank(lean_inputs.vertex_bank, bound_state ? bound_state->vertex_constants.get() : nullptr,
            vertex_shader, kVertexConstantsSize, lean.vertex_constants, lean.vertex_constant_bytes,
            expanded.worker_vertex_constants_offset);
  lean_bank(lean_inputs.pixel_bank, bound_state ? bound_state->pixel_constants.get() : nullptr,
            pixel_shader, kPixelConstantsSize, lean.pixel_constants, lean.pixel_constant_bytes,
            expanded.worker_pixel_constants_offset);
  if (const_differs) [[unlikely]] {
    ++live[kQuestLean3WXcheckConst];
    if (worker.live_other_logged < 8) {
      ++worker.live_other_logged;
      QuestLeanLog(fmt::format(
          "lean3 worker XCHECK-CONST seq={} frame={} record vs={}+{} ps={}+{} worker vs={} ps={}",
          expanded.diagnostic_submit_sequence, lean.info >> 16, lean.vertex_constants,
          lean.vertex_constant_bytes, lean.pixel_constants, lean.pixel_constant_bytes,
          expanded.worker_vertex_constants_offset, expanded.worker_pixel_constants_offset));
    }
  }

  const CanonicalDrawDigestParts x = CanonicalDrawDigestOfInputs(old_inputs);
  const CanonicalDrawDigestParts y = CanonicalDrawDigestOfInputs(lean_inputs);
  const std::array<uint64_t, QuestLeanWorker::kParts> old_parts{
      x.args, x.fixed, x.phase, x.targets, x.textures, x.streams, x.constants, x.lighting, x.hints};
  const std::array<uint64_t, QuestLeanWorker::kParts> lean_parts{
      y.args, y.fixed, y.phase, y.targets, y.textures, y.streams, y.constants, y.lighting, y.hints};
  uint32_t differ = 0;
  for (size_t part = 0; part < old_parts.size(); ++part)
    if (old_parts[part] != lean_parts[part]) differ |= 1u << part;
  if (!differ) {
    ++live[kQuestLean3WAuditMatched];
    return;
  }
  ++live[kQuestLean3WAuditMismatched];
  // The constants part (the ring bytes the expansion binds) for the topt line's v_o1.
  if (differ & (1u << 6)) [[unlikely]] TitleOptNoteO1ConstantsMismatch();
  const uint32_t hits = lean.info & 0x3Fu;
  for (size_t part = 0; part < old_parts.size(); ++part) {
    if (!(differ & (1u << part))) continue;
    ++live[kQuestLean3WAuditPartsFirst + part];
    const uint64_t total = worker.live_session[kQuestLean3WAuditPartsFirst + part] +
                           live[kQuestLean3WAuditPartsFirst + part];
    if (worker.live_logged[part] >= 4 && total % 4096) continue;
    ++worker.live_logged[part];
    QuestLeanLog(fmt::format(
        "lean3 O1 MISMATCH part={} #{} type={} seq={} frame={} hits[t,f,m,x,s,l]={}{}{}{}{}{} "
        "streams-inline={} texset-mru={} ids t={} f={} m={} x={} s={} l={} |{}",
        kQuestLeanPartNames[part], total, CommandTypeName(expanded.type),
        expanded.diagnostic_submit_sequence, lean.info >> 16, hits & 1, (hits >> 1) & 1,
        (hits >> 2) & 1, (hits >> 3) & 1, (hits >> 4) & 1, (hits >> 5) & 1,
        (lean.info & kQuestLeanInfoStreamsMemo) ? 1 : 0, (lean.info & kQuestLeanInfoTexsetMru) ? 1 : 0,
        lean.targets->id,
        lean.fixed->id, lean.material->id, lean.texset->id, lean.streams->id, lean.lighting->id,
        QuestLeanO1Detail(part, old_inputs, lean_inputs)));
  }
}

// ===========================================================================
// oracle helpers (O7, ring fence, old-bank sampling, arena drain)
// ===========================================================================

// SubmitTitleCommand, mode 2, before the old capture: every
// gta4_quest_lean_audit-th old draw / clear / UP of a live lean frame has its
// worker bank checked against the register file (quest_lean_old_bank_check_
// is read by ValidateAndCopyCommand, cleared right after it).
void Gta4NativeGraphicsSystem::QuestLeanSampleOldCheck(const void* title_command,
                                                       size_t title_command_size) {
  QuestLeanProducer* producer = quest_lean_producer_.get();
  if (!producer || !producer->live || !producer->audit_every ||
      title_command_size < sizeof(CommandHeader)) {
    return;
  }
  CommandHeader header;
  std::memcpy(&header, title_command, sizeof(header));
  if (header.type != CommandType::kDrawPrimitive && header.type != CommandType::kDrawPrimitiveUp &&
      header.type != CommandType::kDrawIndexedPrimitive && header.type != CommandType::kClear) {
    return;
  }
  if (quest_lean_old_check_phase_++ % producer->audit_every) return;
  quest_lean_old_bank_check_ = true;
  ++producer->counts3[kQuestLean3OldChecks];
}

// O7 at the frame clear (owner of current_frame_; gta4_quest_lean_audit on):
// every span entry's expansions sit at [insert_index, + count) in record
// order of its lean frame, every stamped expansion belongs to an entry, and
// no kQuestLeanFlushCommand was retained.
void Gta4NativeGraphicsSystem::QuestLeanCheckO7() {
  if (!REXCVAR_GET(gta4_quest_lean_audit)) return;
  uint64_t order = 0, leak = 0, entry_records = 0;
  const size_t size = current_frame_.size();
  for (const QuestLeanSpanEntry& entry : quest_frame_lean_spans_) {
    entry_records += entry.count;
    if (uint64_t(entry.insert_index) + entry.count > size) {
      ++order;
      continue;
    }
    uint64_t previous = 0;
    for (uint32_t k = 0; k < entry.count; ++k) {
      const uint64_t stamp = Cmd(entry.insert_index + k).quest_lean_record;
      const uint32_t record = uint32_t(stamp);  // record + 1
      if (!stamp || uint32_t(stamp >> 32) != entry.frame || record <= entry.first ||
          stamp <= previous) {
        ++order;
        break;
      }
      previous = stamp;
    }
  }
  uint64_t stamped = 0;
  for (const NativeCommand& command : current_frame_) {
    if (command.type == kQuestLeanFlushCommand) ++leak;
    if (command.quest_lean_record) ++stamped;
  }
  const uint64_t count = stamped != entry_records ? 1 : 0;
  g_quest_lean3_o7[0].fetch_add(1, std::memory_order_relaxed);
  if (order) g_quest_lean3_o7[1].fetch_add(order, std::memory_order_relaxed);
  if (leak) g_quest_lean3_o7[2].fetch_add(leak, std::memory_order_relaxed);
  if (count) g_quest_lean3_o7[3].fetch_add(count, std::memory_order_relaxed);
  static std::atomic<uint32_t> logged{0};
  if ((order || leak || count) && logged.fetch_add(1, std::memory_order_relaxed) < 8) {
    QuestLeanLog(fmt::format("lean3 O7 frame-clear: entries={} entry-records={} stamped={} "
                             "order={} leak={} commands={}",
                             quest_frame_lean_spans_.size(), entry_records, stamped, order, leak,
                             size));
  }
}

// BindCommonDrawState (recorder, ring_validate): a lean ring copy the
// recording of the active frame slot bound (deduped against the last few).
void Gta4NativeGraphicsSystem::QuestLeanNoteRingInflight(const ConstantStateVersion& version) {
  if (!version.quest_lean_host || !version.quest_lean_host_hash) return;
  const uint32_t slot = uint32_t(active_frame_slot_);
  if (slot >= quest_lean_ring_inflight_.size()) return;
  auto& list = quest_lean_ring_inflight_[slot];
  for (size_t index = list.size(), seen = 0; index-- > 0 && seen < 4; ++seen)
    if (list[index].host == version.quest_lean_host) return;
  if (list.size() >= 65536) return;
  list.push_back({version.quest_lean_host, version.quest_lean_host_bytes,
                  version.quest_lean_host_hash});
}

// CompleteNativeFrameSlot, after the slot's GPU wait and before its lean
// frames release their ring segments: each bound copy must still hash as
// the producer wrote it (else the fence let the producer overwrite it while
// the GPU could still read it).
void Gta4NativeGraphicsSystem::QuestLeanRingLateCheck(uint32_t slot) {
  auto& list = quest_lean_ring_inflight_[slot];
  uint64_t late = 0;
  for (const QuestLeanRingInflight& entry : list)
    if (XXH3_64bits(entry.host, entry.bytes) != entry.hash) ++late;
  g_quest_lean3_ring_late_checked.fetch_add(list.size(), std::memory_order_relaxed);
  if (late) {
    g_quest_lean3_ring_late_overwrites.fetch_add(late, std::memory_order_relaxed);
    TitleOptNoteRingValidateMismatch();  // A later overwrite also counts as the topt line's v_ring
  }
  list.clear();
}

void Gta4NativeGraphicsSystem::QuestLeanDrainArenas() {
  QuestLeanArena* arenas = QuestLeanArenas();
  for (uint32_t slot = 0; slot < kQuestLeanArenaSlots; ++slot) {
    QuestLeanArena& arena = arenas[slot];
    if (!arena.audit) continue;
    for (uint32_t index = 0; index < kQuestLeanArenaDraws; ++index) arena.audit[index].reset();
  }
}
