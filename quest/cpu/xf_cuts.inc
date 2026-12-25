// S4 X: renderer glue of the cross-frame stream sets. Included by graphics_system.cpp inside
// rex::graphics::gta4_native right after cpu/t4_cuts.inc (before lean/lean_builder.inc, whose stream-set path B5b
// calls it). Std-only part (bits, counters, line, the X table, the touch protocol and the dry predicate):
// quest/cpu/xf_cuts.h; host test quest/cpu/tests/xf_cuts_tests.cpp.
//
// gta4_quest_xf (bits, hot reload, default 0 = today's code: one predictable branch on a producer word in B5b, a
// relaxed atomic load in the worker's expansion and in two housekeeping sites). Latched at the captured Present
// (QuestXfProducerPresent, after T4ProducerPresent, before QuestLeanBeginProducerFrame), only while every
// precondition holds (gta4_quest_buffer_watch latched on, the all-alias watch, no validate mode, no S4 distrust,
// the clean fast path on, per-handle epochs counted, gta4_native_buffer_validation_per_frame, slot32, raw_refs 1,
// lean 2); else refused (effective 0) with the reason mask on the line:
//   1  census: the dry predicate on every step-3 opportunity, today decides (c_set = elig / opp); with X1
//   2  X1: the stream sets live in the cross-frame X table (key word 0 = xf_clock) with owning references to their
//      members; only step 2 (today's frame-table hit) is used: every decision is today's
//   4  X2: step 3, the member touch (implies 2)
//   8  X2d: the buffer_watch_done_ gate inside the touch (a node proved clean at done == d skips the Clean loads
//      while done == d); with 4 only
//   16 N = 1: every step-3 opportunity is checked (with 1 or 4)
// gta4_quest_xf_n N (default 64): every N-th step-3 opportunity is a check: the dry predicate of every member
//   (slot, validate-once frame, the clean the touch would pass, the effect tuple), then today's loop builds the set
//   and decides; must-be-zero: set_bad, fx_bad, clean_bad, hdr_bad, superseded, done_missed; and always xf_dead
//   (canary at the frame clear and the worker: nc windows, N = 1 and N <= 16), l0_regress, pin_roll,
//   reclaim_blocked (buffer reclamation would have taken an entry only X holds kept), holds_high.
// gta4_quest_xf_nc (never in fps runs; every bit but 8 checks every opportunity, N = 1): 1 the key drops the
//   compact-epoch words and the dry slot check passes where they moved (set_bad); 2 the predicted offset is not
//   shifted (fx_bad); 4 the proof copy lies clean where the resource is not (the predicted skip: fx_bad / set_bad);
//   8 a check of a verified node whose done moved keeps the X2d gate (done_missed and fx_bad / set_bad; needs bit 8
//   and touches: N >= 2); 16 one member's canary is poisoned for 8 frames (xf_dead). An injection counts only where
//   it changed the prediction; the bad comes from the checks every window runs. nc_miss: a requested control that
//   injected nothing or was not caught.
// Line (logcat GTA4CPU, every ~5 s while gta4_quest_xf is not 0; a change flushes the old window):
//   GTA4CPU xf w= bits= n= nc= s= frames= bad= refused=/mask | x <per frame> c_set= | must ... | chk ... (x2d: checks
//     under a held X2d gate) | info ... (ob: over-budget polls with X holds) | nc ...
REXCVAR_DEFINE_UINT32(gta4_quest_xf, 0, "GTA IV/Graphics/Native Renderer",
                      "S4 cross-frame stream sets (bits, exact; with gta4_quest_buffer_watch): 1 census, 2 X1 "
                      "table + owners, 4 X2 member touch, 8 X2d done gate, 16 check every touch. GTA4CPU xf line "
                      "every 5 s.")
    .range(0, quest_xf::kImplemented)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_xf_n, 64, "GTA IV/Graphics/Native Renderer",
                      "S4 gta4_quest_xf self-check period N (every N-th step-3 opportunity is decided by "
                      "today's loop and compared with the dry predicate; 0 off)")
    .range(0, 1u << 20)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_xf_nc, 0, "GTA IV/Graphics/Native Renderer",
                      "S4 gta4_quest_xf negative controls (never with fps): 1 key without epochs, 2 offset not "
                      "shifted, 4 lying proof copy, 8 done gate kept over a done move (needs 8 in gta4_quest_xf and "
                      "N >= 2), 16 canary poisoned; every bit but 8 checks every opportunity")
    .range(0, quest_xf::kNcAll)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

static_assert(quest_xf::kMaxMembers == kVertexStreamCount + 1);

namespace {
// Defined later in this translation unit (quest/cpu/watch_s4.inc, the same unnamed namespace).
extern bool g_qws_distrust;
extern uint64_t g_qws[quest_ws4::kCount];

// Producer (command_capture_mutex_).
quest_xf::State g_xf;
bool g_xf_alias = false;   // PhysicalWatchAllAliases() at the latch
bool g_xf_canary = false;  // canary check + quarantine latched (nc, N = 1, N <= kXfCanaryMaxN)
constexpr uint32_t kXfCanaryMaxN = 16;
uint64_t g_xf_frames = 0, g_xf_window_ns = 0, g_xf_serial = 0;
uint64_t g_xf_owners = 0, g_xf_nodes = 0;  // gauges kept by the lean builder (owning references, live X nodes)
uint32_t g_xf_present_frame = 0;  // producer Presents (quarantine / graveyard ages)
constexpr uint64_t kXfWindowNs = 5000000000ull;
constexpr uint32_t kXfQuarantineFrames = 8;
constexpr size_t kXfReserveNodes = 512;  // X nodes acquirable without a chunk allocation in a draw (QuestXfBeginFrame)
// Any thread (relaxed): the worker canary, the pin bundles, buffer reclamation; taken at the print.
std::array<std::atomic<uint64_t>, quest_xf::kCount> g_xf_any{};
std::atomic<uint32_t> g_xf_shared{0};          // the latched bits (0: every foreign hook returns at once)
std::atomic<bool> g_xf_canary_check{false};    // g_xf_canary for the worker (it reads the canaries)
std::atomic<bool> g_xf_evict_request{false};   // reclaim_blocked / holds_high: every node goes at the next Present
std::atomic<uint64_t> g_xf_holds_live{0};      // X holds alive (node owners + owner bundles): reclamation looks
inline void XfAnyAdd(quest_xf::Counter c, uint64_t n = 1) { g_xf_any[c].fetch_add(n, std::memory_order_relaxed); }

// X holds (NativeBufferResource::quest_xf_holds; the type named through R: it is the renderer's private type):
// counted after the owning reference was taken, uncounted before it goes, so a hold count never exceeds the X
// references (reclamation's TodayAlone never sees too few references).
template <typename R>
inline void XfHold(const R& resource) {
  if (resource.quest_xf_holds.fetch_add(1, std::memory_order_relaxed) >= quest_xf::kHoldsLimit) [[unlikely]] {
    XfAnyAdd(quest_xf::kHoldsHigh);
    g_xf_evict_request.store(true, std::memory_order_relaxed);
  }
  g_xf_holds_live.fetch_add(1, std::memory_order_relaxed);
}
template <typename R>
inline void XfUnhold(const R& resource) {
  resource.quest_xf_holds.fetch_sub(1, std::memory_order_relaxed);
  g_xf_holds_live.fetch_sub(1, std::memory_order_relaxed);
}
// Evicted owners on their way out (a pin frame's entry or the graveyard): uncounted, then released.
template <typename R>
struct XfOwnerBundle {
  std::vector<std::shared_ptr<const R>> owners;
  ~XfOwnerBundle() {
    uint64_t holds = 0;
    for (const auto& owner : owners) {
      if (!owner) continue;
      owner->quest_xf_holds.fetch_sub(1, std::memory_order_relaxed);
      ++holds;
    }
    g_xf_holds_live.fetch_sub(holds, std::memory_order_relaxed);
  }  // (`owners` goes after the body)
};

// Check mode: evicted owners' storage (weak references keep a make_shared block, the canary readable after the
// destructor) for kXfQuarantineFrames; nc 16: the poisoned member (strong and an X hold, restored at the end).
struct XfQuarantine {
  uint32_t frame = 0;
  std::vector<std::weak_ptr<const void>> weak;
  std::shared_ptr<const void> poisoned;
  std::atomic<uint8_t>* poisoned_canary = nullptr;
  std::atomic<uint16_t>* poisoned_holds = nullptr;
};
std::vector<XfQuarantine> g_xf_quarantine;
// Owners without an open raw pin frame (raw_refs lowered or pins off when nodes go): released once the newest raw
// pin frame a record under the latch was captured in is released (every record that could name them retired).
std::vector<std::pair<uint64_t, std::shared_ptr<const void>>> g_xf_grave;
uint64_t g_xf_record_serial = 0;  // producer: the raw pin frame serial of the latest record under the latch (B5b)

// Takes the other threads' counts (exchange: an increment between the read and a reset is never lost).
quest_xf::Counts XfTakeAny() {
  quest_xf::Counts c{};
  for (uint32_t i = 0; i < quest_xf::kCount; ++i) c[i] = g_xf_any[i].exchange(0, std::memory_order_relaxed);
  return c;
}
// A new window (the other threads' counts were taken by the print that ended the last one, or are dropped by the
// latch change that starts this one).
void XfWindowStart() {
  g_xf.p = {};
  g_xf.refused = 0;
  g_xf_frames = 0;
  g_xf_window_ns = QcpuNowNs();
  g_xf.nc_dead_left = (g_xf.nc & quest_xf::kNcDead) ? 1u : 0u;
}
void XfPrint() {
  using namespace quest_xf;
  Counts c = g_xf.p;
  const Counts any = XfTakeAny();
  for (uint32_t i = 0; i < kCount; ++i) c[i] += any[i];
  c[kNodes] = g_xf_nodes;
  c[kOwners] = g_xf_owners;
  QcpuLogLines({FormatLine(++g_xf_serial, g_xf.bits, g_xf.n, g_xf.nc, double(QcpuNowNs() - g_xf_window_ns) / 1e9,
                           g_xf_frames, g_xf.refused, g_xf.refused_mask, c)});
}
}  // namespace

// The draw's context of a step-3 touch / prediction (producer, QuestLeanCaptureLive B5b): the node's X part, the
// draw's slot handles / decoded headers / compact epochs, the clock's event frame and cache epoch.
struct Gta4NativeGraphicsSystem::QuestXfTouchDraw {
  using Owner = std::shared_ptr<const NativeBufferResource>;
  using Ext = quest_xf::NodeExt<Owner>;
  static constexpr uint32_t kSlots = kVertexStreamCount + 1;
  Ext* node = nullptr;
  const std::array<uint32_t, kSlots>* handles = nullptr;
  const std::array<std::array<uint32_t, 3>, kSlots>* decoded = nullptr;  // {flags, address, size}
  const std::array<uint32_t, kSlots>* epochs = nullptr;
  uint32_t event = 0;
  uint64_t cache_epoch = 0;
  bool per_frame = false;
  bool fast_path_disabled = false;  // at the draw's clock
  bool x2d = false;                 // the X2d gate holds for this node (a check under nc 8: kept over a done move)
  bool x2d_forced = false;          // ... nc 8 kept it (the check's injection)
  uint64_t done = 0;                // buffer_watch_done_ before the members (X2d)
  // Touch output.
  quest_xf::TouchResult result;
  uint32_t captures = 0;            // CaptureBufferResource / Slow calls (lean3 buf captures)
  uint32_t clean_members = 0;       // X2d: members answered by (b) with a clean proof (all: the node is verified)
  // Check (prediction per member, today's probe per slot).
  std::array<quest_xf::Prediction, quest_xf::kMaxMembers> pred{};
  bool eligible = false;            // every member predicted (census / check elig)
  std::array<const NativeBufferResource*, kSlots> today{};
  std::array<quest_xf::Effects, kSlots> today_fx{};
  std::array<bool, kSlots> moved{};
  // Probe state (before a slot's capture).
  uint64_t p_requests = 0, p_validations = 0, p_reuses = 0, p_skipped = 0, p_oracle = 0;
  bool p_distrust = false, p_fast = false;
};

// Step 3 (gta4_quest_xf bit 4): every member of draw.node, today's capture parts in today's order
// (quest_xf::Touch). Returns the members done (all on kOk; up to and including the failing one otherwise).
uint32_t Gta4NativeGraphicsSystem::QuestXfTouch(QuestXfTouchDraw& draw) {
  struct Backend {
    Gta4NativeGraphicsSystem& gs;
    QuestXfTouchDraw& d;
    BufferCaptureState c;
    bool copy_clean = false;
    uint32_t Count() const { return d.node->members; }
    const void* Expected(uint32_t k) const { return d.node->m[k].resource; }
    // CaptureCacheWay's set for the handle, read only: the way naming it, its epoch, its control block.
    bool SlotNames(uint32_t k) const {
      const quest_xf::Member& m = d.node->m[k];
      auto& slots = gs.buffer_capture_cache32_->slots;
      constexpr size_t kSets = std::tuple_size_v<std::remove_reference_t<decltype(slots)>> / 2;
      const size_t set = size_t((m.handle * 0x9E3779B1u) >> (32 - std::countr_zero(kSets)));
      const BufferCaptureSlot32& first = slots[set * 2];
      const BufferCaptureSlot32& second = slots[set * 2 + 1];
      const BufferCaptureSlot32* const way =
          first.handle == m.handle ? &first : second.handle == m.handle ? &second : nullptr;
      if (!way || way->epoch != d.cache_epoch) return false;
      const QuestXfTouchDraw::Owner& owner = d.node->owner[k];
      return !way->resource.owner_before(owner) && !owner.owner_before(way->resource);
    }
    const void* Note(const ResourceRef<NativeBufferResource>& ref) {
      const bool aliased = std::exchange(gs.quest_compare_aliased_, false);
      // LB's pin_owner: an owning capture (pins off) is pinned in the open raw pin frame for the record.
      if (ref && ref.owning() && !aliased) {
        if (CapturePinFrame* open = gs.ActiveCapturePins(); open && open->raw_mode) open->resources.push_back(ref.owner());
      }
      return ref.get();
    }
    const void* Capture(uint32_t k) {
      ++d.captures;
      gs.quest_compare_aliased_ = false;
      return Note(gs.CaptureBufferResource(d.node->m[k].handle));
    }
    void Begin(uint32_t k) {
      const uint32_t slot = d.node->slot[k];
      c = {};
      c.handle = d.node->m[k].handle;
      c.flags = (*d.decoded)[slot][0];
      c.data_address = (*d.decoded)[slot][1];
      c.data_size = (*d.decoded)[slot][2];
      c.guest_locked = false;  // a guest-locked buffer makes the key volatile: never an X member
      gs.quest_compare_aliased_ = false;
      gs.CaptureBufferBegin(c);
    }
    quest_xf::Accept Fast(uint32_t k) {
      quest_xf::Member& m = d.node->m[k];
      const auto* const resource = static_cast<const NativeBufferResource*>(m.resource);
      const bool at_event = d.per_frame && resource->last_used_frame.load(std::memory_order_relaxed) == d.event;
      QuestBufferCleanHint hint;
      copy_clean = false;
      if (!at_event) {
        // The clean QuestBufferWatchRangeMatches would compute: the X2d gate, else the copy (it implies the
        // resource's proof), else (known_clean false, no copy) the resource itself, inside, as today.
        copy_clean = d.x2d || gs.QuestBufferWatchCleanAt(m.serial, m.physical, m.size);
        hint.known_clean = copy_clean;
        if (d.x2d) ++g_xf.p[quest_xf::kX2dSkips];
      }
      // (The answer is the member: the pin of today's lock path, if any, was taken inside.)
      if (!gs.CaptureBufferFast(c, &d.node->owner[k], m.guest, &hint)) return quest_xf::Accept::kNo;
      if (at_event) return quest_xf::Accept::kA;
      if (!copy_clean) {
        // Answered by today's compare or the resource's own (newer) proof: refresh the copy.
        m.serial = resource->quest_watch_serial;
        m.physical = resource->quest_watch_physical;
        copy_clean = gs.QuestBufferWatchCleanAt(m.serial, m.physical, m.size);
      }
      if (copy_clean) ++d.clean_members;
      return quest_xf::Accept::kB;
    }
    const void* Slow(uint32_t) {
      ++d.captures;
      return Note(gs.CaptureBufferSlow(c));
    }
    bool Abort() const {
      return gs.buffer_fast_path_disabled_.load(std::memory_order_relaxed) != d.fast_path_disabled;
    }
  };
  Backend backend{*this, draw, {}};
  draw.captures = 0;
  draw.clean_members = 0;
  draw.result = quest_xf::Touch(g_xf, backend);
  return draw.result.outcome == quest_xf::Outcome::kOk ? draw.node->members : draw.result.k + 1;
}

// The dry predicate of member k (census / check; nothing written), right before today's capture of it in B5b's loop
// (after the earlier members' captures): draw.pred[k], draw.eligible (cleared by a fallback), and the checks that
// need no today's answer (clean_bad, done_missed, hdr_bad, superseded, today_stale). The controls inject at their
// own sites (nc 1 the slot check, nc 2 the offset, nc 4 the copy's clean below, nc 8 the gate in B5b, nc 16 the
// canary) and count where the injection changed the prediction; the checks below and CheckMember never see them.
void Gta4NativeGraphicsSystem::QuestXfPredict(QuestXfTouchDraw& draw, uint32_t k) {
  using namespace quest_xf;
  struct Backend {
    Gta4NativeGraphicsSystem& gs;
    QuestXfTouchDraw& d;
    uint32_t k_epoch_inj = ~0u;
    uint32_t k_clean_lie = ~0u;     // nc 4: the copy lied where the gate, copy and resource were not clean
    uint32_t k_gate_decisive = ~0u; // the gate answered where the copy and the resource were not clean
    const NativeBufferResource* R(uint32_t k) const {
      return static_cast<const NativeBufferResource*>(d.node->m[k].resource);
    }
    bool SlotNames(uint32_t k) {
      const Member& m = d.node->m[k];
      auto& slots = gs.buffer_capture_cache32_->slots;
      constexpr size_t kSets = std::tuple_size_v<std::remove_reference_t<decltype(slots)>> / 2;
      const size_t set = size_t((m.handle * 0x9E3779B1u) >> (32 - std::countr_zero(kSets)));
      const BufferCaptureSlot32& first = slots[set * 2];
      const BufferCaptureSlot32& second = slots[set * 2 + 1];
      const BufferCaptureSlot32* const way =
          first.handle == m.handle ? &first : second.handle == m.handle ? &second : nullptr;
      const QuestXfTouchDraw::Owner& owner = d.node->owner[k];
      const bool names = way && way->epoch == d.cache_epoch && !way->resource.owner_before(owner) &&
                         !owner.owner_before(way->resource);
      // nc 1: the key had no epoch words; where this member's epoch moved, the slot check is skipped.
      if (!names && (g_xf.nc & kNcEpoch) && m.epoch != (*d.epochs)[d.node->slot[k]]) {
        k_epoch_inj = k;
        return true;
      }
      return names;
    }
    bool PerFrame() const { return d.per_frame; }
    uint32_t Event() const { return d.event; }
    uint32_t LastUsed(uint32_t k) const { return R(k)->last_used_frame.load(std::memory_order_relaxed); }
    size_t Offset(uint32_t k) const { return R(k)->shadow_validation_offset.load(std::memory_order_relaxed); }
    uint32_t Size(uint32_t k) const { return d.node->m[k].size; }
    const uint8_t* Guest(uint32_t k) const { return d.node->m[k].guest; }
    // The clean the touch would pass: the gate, else the copy, else the resource (QuestBufferWatchRangeMatches).
    bool Clean(uint32_t k) {
      const Member& m = d.node->m[k];
      if (gs.QuestBufferWatchCleanAt(m.serial, m.physical, m.size)) return true;
      const bool resource = gs.QuestBufferWatchClean(*R(k));
      if (d.x2d) {
        if (!resource) k_gate_decisive = k;
        return true;
      }
      if (!resource && (g_xf.nc & kNcClean)) {  // nc 4: the copy lies clean
        k_clean_lie = k;
        return true;
      }
      return resource;
    }
    bool SkipAllowed() const { return !gs.buffer_watch_validate_ && !g_qws_distrust; }
    bool RangeEqual(uint32_t k, size_t offset, size_t length) const {
      NativeBufferShadowValidationRange range;
      range.offset = offset;
      range.length = length;
      return NativeBufferShadowPayloadRangeMatches(Guest(k), R(k)->payload.data(), Size(k), range);
    }
  };
  Backend b{*this, draw};
  const auto range = [](uint32_t size, size_t offset) { return GetNativeBufferShadowValidationRange(size, offset); };
  {
    Prediction& p = draw.pred[k];
    p = Predict(b, k, range, (g_xf.nc & kNcOffset) != 0);
    if (b.k_epoch_inj == k) ++g_xf.p[kNcEpochInj];
    // nc 4 / nc 8: injected where the lie / the kept gate made the prediction a watch skip.
    if (p.path == Path::kSkip && b.k_clean_lie == k) ++g_xf.p[kNcCleanInj];
    if (p.path == Path::kSkip && b.k_gate_decisive == k && draw.x2d_forced) ++g_xf.p[kNcDoneInj];
    if (p.path == Path::kFallback) {
      draw.eligible = false;
      return;
    }
    const Member& m = draw.node->m[k];
    const NativeBufferResource& resource = *b.R(k);
    if ((g_xf.nc & kNcOffset) && p.path != Path::kFast &&
        p.fx.offset != range(m.size, resource.shadow_validation_offset.load(std::memory_order_relaxed)).next_offset)
      ++g_xf.p[kNcOffsetInj];
    // clean_bad: the proof copy clean while the resource's proof is not (the copy => resource lemma).
    const bool resource_clean = QuestBufferWatchClean(resource);
    if (QuestBufferWatchCleanAt(m.serial, m.physical, m.size) && !resource_clean) ++g_xf.p[kCleanBad];
    // done_missed: the X2d gate said clean while the resource is not (a moved done since the draw read it: a race
    // with an invalidation in flight, not a miss).
    if (draw.x2d && !resource_clean && buffer_watch_done_.load(std::memory_order_acquire) == draw.done)
      ++g_xf.p[kDoneMissed];
    // hdr_bad: the draw's decoded header and the cached guest address against a fresh decode.
    const uint32_t slot = draw.node->slot[k];
    const uint8_t* const object = memory_->TranslateVirtual<const uint8_t*>(m.handle);
    bool header_same = object != nullptr;
    if (object) {
      uint32_t words[3];
      std::memcpy(&words[0], object, 4);
      std::memcpy(&words[1], object + kResourceDataOffset, 4);
      std::memcpy(&words[2], object + kResourceSizeOffset, 4);
      const auto metadata = DecodeNativeBufferMetadata(__builtin_bswap32(words[0]), __builtin_bswap32(words[1]),
                                                       __builtin_bswap32(words[2]));
      header_same = metadata && !metadata->guest_locked && __builtin_bswap32(words[0]) == (*draw.decoded)[slot][0] &&
                    metadata->guest_address == (*draw.decoded)[slot][1] &&
                    metadata->guest_size == (*draw.decoded)[slot][2] &&
                    memory_->TranslateVirtual<const uint8_t*>(metadata->guest_address) == m.guest;
    }
    if (!header_same) ++g_xf.p[kHdrBad];
    // superseded: a way naming the member while the map holds another resource for the handle.
    if (b.k_epoch_inj != k) {
      std::lock_guard lock(buffer_resource_mutex_);
      const auto existing = buffer_resources_.find(m.handle);
      if (existing == buffer_resources_.end() || existing->second.get() != &resource) ++g_xf.p[kSuperseded];
    }
    // today_stale (informational): a small member whose guest bytes differ from its capture (today's answer too).
    if (m.size <= 4096 && m.guest && !NativeBufferShadowPayloadMatches(m.guest, resource.payload.data(), m.size))
      ++g_xf.p[kTodayStale];
    // nc 16: one member's canary poisoned (a simulated early release), restored after the quarantine.
    if (g_xf.nc_dead_left && !g_xf_quarantine.empty() && !g_xf_quarantine.back().poisoned) {
      --g_xf.nc_dead_left;
      ++g_xf.p[kNcDeadInj];
      XfQuarantine& q = g_xf_quarantine.back();
      q.poisoned = draw.node->owner[k];
      XfHold(resource);  // (a reference X holds: reclamation sees today's count)
      q.poisoned_holds = &resource.quest_xf_holds;
      q.poisoned_canary = &resource.quest_xf_canary;
      resource.quest_xf_canary.store(NativeBufferResource::kQuestXfCanaryDead, std::memory_order_relaxed);
    }
  }
}

// After today's loop built the set of a checked opportunity: each member's prediction against today's answer and
// effect tuple (draw.today / today_fx / moved, filled by the B5b probes).
void Gta4NativeGraphicsSystem::QuestXfCheckMembers(QuestXfTouchDraw& draw) {
  ++g_xf.p[quest_xf::kChkSets];
  for (uint32_t k = 0; k < draw.node->members; ++k) {
    const uint32_t slot = draw.node->slot[k];
    quest_xf::CheckMember(g_xf, draw.pred[k], draw.node->m[k].resource, draw.today[slot], draw.today_fx[slot],
                          draw.moved[slot]);
  }
}

// Evicted owners (still counted as X holds) into the open raw pin frame (one push: released with that frame's
// bundle, after every earlier frame's commands, L0), else the graveyard (released once the raw pin frame of the
// latest record under the latch is released: no record that could name them is left).
void Gta4NativeGraphicsSystem::QuestXfOwnersToPins(std::vector<std::shared_ptr<const NativeBufferResource>>&& owners) {
  if (owners.empty()) return;
  auto holder = std::make_shared<XfOwnerBundle<NativeBufferResource>>();
  holder->owners = std::move(owners);
  if (CapturePinFrame* open = ActiveCapturePins(); open && open->raw_mode) {
    open->resources.push_back(std::move(holder));
    return;
  }
  g_xf_grave.emplace_back(g_xf_record_serial, std::move(holder));
}

// check windows, ClearNativeFrameCommands before the frame's pins go: the lifetime canary of every stream resource
// of every command of the frame, read after the recorder used them (the window the worker's check at the expansion
// does not cover).
void Gta4NativeGraphicsSystem::QuestXfFrameCanaries() const {
  uint64_t dead = 0;
  const auto check = [&dead](const ResourceRef<NativeBufferResource>& ref) {
    const NativeBufferResource* const resource = ref.get();
    if (resource && resource->quest_xf_canary.load(std::memory_order_relaxed) !=
                        NativeBufferResource::kQuestXfCanaryAlive)
      ++dead;
  };
  for (const NativeCommand& command : current_frame_) {
    check(command.index_buffer);
    for (const ResourceRef<NativeBufferResource>& buffer : command.vertex_buffers) check(buffer);
  }
  if (dead) XfAnyAdd(quest_xf::kXfDead, dead);
}

// ReleaseUnusedBufferResources, buffer_resource_mutex_: a map entry whose references beside the map's are all
// X holds (today's poll sees use_count 1: a candidate).
bool Gta4NativeGraphicsSystem::QuestXfTodayAlone(const std::shared_ptr<const NativeBufferResource>& entry) const {
  const uint32_t before = entry->quest_xf_holds.load(std::memory_order_relaxed);
  if (!before) return false;
  const long use_count = entry.use_count();
  return quest_xf::TodayAlone(use_count, before, entry->quest_xf_holds.load(std::memory_order_relaxed));
}

// The captured Present (producer, after T4ProducerPresent, before QuestLeanBeginProducerFrame).
void Gta4NativeGraphicsSystem::QuestXfProducerPresent() {
  using namespace quest_xf;
  ++g_xf_present_frame;
  // Graveyard (released raw pin frames) and quarantine ages (both empty unless used).
  if (!g_xf_grave.empty()) [[unlikely]] {
    const uint64_t released = quest_released_pin_serial_.load(std::memory_order_relaxed);
    std::erase_if(g_xf_grave, [released](const auto& entry) { return entry.first <= released; });
  }
  if (!g_xf_quarantine.empty()) [[unlikely]] {
    std::erase_if(g_xf_quarantine, [](XfQuarantine& q) {
      if (g_xf_present_frame - q.frame < kXfQuarantineFrames) return false;
      if (q.poisoned_canary)
        q.poisoned_canary->store(NativeBufferResource::kQuestXfCanaryAlive, std::memory_order_relaxed);
      if (q.poisoned_holds) {  // uncounted before the entry (and its reference) goes
        q.poisoned_holds->fetch_sub(1, std::memory_order_relaxed);
        g_xf_holds_live.fetch_sub(1, std::memory_order_relaxed);
      }
      return true;
    });
  }
  const uint32_t cvar = REXCVAR_GET(gta4_quest_xf);
  const uint32_t n = REXCVAR_GET(gta4_quest_xf_n);
  const uint32_t cvar_nc = REXCVAR_GET(gta4_quest_xf_nc);
  if (!cvar && !g_xf.cvar) [[likely]] return;
  uint32_t bits = Effective(cvar);
  uint32_t mask = 0;
  if (bits) {
    Preconditions p;
    p.watch = buffer_watch_active_;
    p.alias_exact = ::rex::memory::PhysicalWatchAllAliases();
    p.validate = buffer_watch_validate_;
    p.distrust = g_qws_distrust;
    p.fast_path_disabled = buffer_fast_path_disabled_.load(std::memory_order_relaxed);
    p.count_forgets = quest_lean_count_forgets_.load(std::memory_order_relaxed);
    p.per_frame = REXCVAR_GET(gta4_native_buffer_validation_per_frame);
    p.slot32 = buffer_slot32_active_;
    p.raw_mode = capture_pins_raw_mode_;
    p.lean_mode = quest_lean_mode_;
    mask = RefusalMask(p);
    if (mask) bits = 0;
    g_xf_alias = p.alias_exact;
  }
  const uint32_t nc = bits ? cvar_nc & kNcAll : 0u;
  if (cvar != g_xf.cvar || bits != g_xf.bits || n != g_xf.n || nc != g_xf.nc) [[unlikely]] {
    // Flush the old window under its own latch (the print takes the other threads' counts); with nothing to print
    // they are dropped.
    if (g_xf.cvar && g_xf_frames) XfPrint();
    else XfTakeAny();
    g_xf.cvar = cvar;
    g_xf.bits = bits;
    g_xf.n = n;
    g_xf.nc = nc;
    g_xf.force_check = ForceCheck(bits, nc);
    g_xf.chk_phase = 0;
    g_xf.flush = true;
    g_xf_shared.store(bits, std::memory_order_relaxed);
    // Lifetime canary + weak quarantine: in nc windows, at N = 1 and at a small N (<= 16: the touch windows, where
    // X records exist; never in fps runs, which use N = 256).
    g_xf_canary = bits && (g_xf.force_check || nc || (n && n <= kXfCanaryMaxN));
    g_xf_canary_check.store(g_xf_canary, std::memory_order_relaxed);
    XfWindowStart();
  }
  g_xf.refused_mask = mask ? mask : g_xf.refused_mask;
  if (mask) ++g_xf.refused;
  if (!g_xf.cvar) return;
  ++g_xf_frames;
  // reclaim_blocked / holds_high: every node goes (their owners leave with the pins).
  if (g_xf_evict_request.exchange(false, std::memory_order_relaxed)) g_xf.flush = true;
  // Check mode: this frame's quarantine entry (evictions and nc 16 land in the newest one).
  if (g_xf_canary) g_xf_quarantine.push_back(XfQuarantine{g_xf_present_frame, {}, {}, nullptr});
  if (QcpuNowNs() - g_xf_window_ns < kXfWindowNs) return;
  XfPrint();
  XfWindowStart();
}

// S4 X1 hooks of other threads.
// Buffer reclamation (a poll with X holds alive): over budget (ob, informational) and the entries today's poll
// would have reclaimed that only X holds kept (reclaim_blocked, must be 0: every node is evicted at the next
// Present).
inline void XfNoteReclaim(bool over_budget, uint64_t blocked) {
  if (over_budget) XfAnyAdd(quest_xf::kOb);
  if (!blocked) return;
  XfAnyAdd(quest_xf::kReclaimBlocked, blocked);
  g_xf_evict_request.store(true, std::memory_order_relaxed);
}
// A released pin bundle (QuestReleaseFramePins, before the released serial moves): bundles leave in FIFO order.
inline void XfNoteBundle(uint64_t carried_serial, uint64_t released_serial) {
  if (!g_xf_shared.load(std::memory_order_relaxed)) [[likely]] return;
  if (carried_serial && carried_serial < released_serial) XfAnyAdd(quest_xf::kL0Regress);
}
