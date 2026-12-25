// Renderer glue of the UCP canonicalization. Included by graphics_system.cpp inside rex::graphics::gta4_native
// right after cpu/e4_templates.inc (before lean/lean_stats.inc and DecodeFixedFunctionState, which call it).
// Std-only part and the exactness argument: quest/cpu/ucp_canon.h.
//
// gta4_quest_ucp_canon (hot reload or at launch, default 0):
//   0  off: today's behaviour byte for byte; the hooks cost one predictable branch on a producer byte
//      (DecodeFixedFunctionState, QuestLeanReadFixedRaw, the lean fixed-table misses), a per-frame cvar read on
//      the producer (Present) and the recorder (QcpuRecFrameBegin) and a relaxed atomic bool in the pipeline
//      lookup / shared fill;
//   1  canonicalize: with the UCP enable mask (clip control bits 0-5) 0, the decoded clip_plane_bits and the lean
//      raw plane words 6..9 become 0 (+0.0 x4);
//   2  1 + the self-check: producer -- the canonical decode equals the raw one outside the plane (hash with the
//      raw plane restored), mask != 0 keeps its plane, the raw words change only in the plane words and only with
//      mask 0, and a shared-constant probe per new raw plane (FillNativeSharedConstants of a probe command with the
//      raw and with the canonical state: they may differ only inside [0x230, 0x240) with the enable word 0) plus
//      its negative control (mask bit 0: the fill with the plane vs without must differ inside the window, i.e. the
//      probe sees a plane); recorder -- after a 16-frame warm-up (frames of the old mode still in flight), every
//      draw pipeline lookup with mask 0 has a zero plane and every filled shared block with enable 0 has zero
//      plane bytes, with enable on the state's plane words.
// Always (compile time, all modes): every shader module's shared-bank reads (SpirvConstantRange before the UBO
// rewrite) are classified: a module reading the plane register (0x230) without the flag register (0x240) would
// make the canonicalization inexact (vs_noflag / ps_noflag, must stay 0).
// The mode is latched once per producer frame (the captured Present, under command_capture_mutex_), so all
// decodes and raw keys of one producer frame agree; the recorder only consumes the commands.
// Line (logcat GTA4CPU, every ~5 s while the mode is not 0; the old mode's window is flushed on a change):
//   GTA4CPU ucp w= mode= s= frames= bad= | pf dec mask0 mask_on zeroed kept_nz raw raw_zeroed pch_raw pch_canon
//     fixed_new zeroed_pct | chk dec_chk dec_bad keep_bad raw_bad sh_chk sh_bad sh_neg sh_neg_miss
//     | rec rec_frames rec_warm pipe_m0 pipe_nz rec_sh rec_sh_nz rec_sh_on rec_sh_on_bad
//     | mod vs vs_guarded vs_noflag ps ps_plane ps_noflag mod_dyn
//   (pf = per producer frame; chk / rec = window totals; mod = totals since start; bad=1: a must-be-zero
//   counter is not 0: dec_bad keep_bad raw_bad sh_bad sh_neg_miss pipe_nz rec_sh_nz rec_sh_on_bad vs_noflag
//   ps_noflag.)
REXCVAR_DEFINE_UINT32(gta4_quest_ucp_canon, 1, "GTA IV/Graphics/Native Renderer",
                      "S3 UCP canonicalization: with the user clip plane enable mask 0 the plane words are "
                      "treated as 0 in the decoded fixed state and the lean raw key (exact: no shader reads the "
                      "plane without the enable flag). 0 off, 1 on (default), 2 on + self-check; "
                      "GTA4CPU ucp line every 5 s")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

static_assert(quest_ucp::kEnableMask == kNativeUserClipPlaneEnableMask);
static_assert(offsetof(NativeSharedConstants, clip_plane) == quest_ucp::kSharedPlaneOffset);
static_assert(offsetof(NativeSharedConstants, clip_plane_enabled) == quest_ucp::kSharedEnabledOffset);
static_assert(sizeof(NativeSharedConstants::clip_plane) == quest_ucp::kPlaneWords * sizeof(uint32_t));
static_assert(kClipPlane0Offset == 10272 && kClipControlPackedOffset == 10564);

namespace {
// Producer (game render thread, under command_capture_mutex_).
uint8_t g_ucp_mode = 0;                 // latched at the captured Present (UcpProducerPresent)
quest_ucp::Counts g_ucp_p{};            // producer counters of the open window
uint64_t g_ucp_frames = 0;              // producer frames of the open window
uint64_t g_ucp_window_ns = 0;
uint64_t g_ucp_serial = 0;
std::array<uint32_t, 4> g_ucp_prev_raw{}, g_ucp_prev_canon{};  // the previous decode's planes (pch_*)
std::array<uint32_t, 4> g_ucp_probe_raw{}, g_ucp_probe_neg{};   // the last probed planes (mode 2)
bool g_ucp_probe_raw_valid = false, g_ucp_probe_neg_valid = false;
constexpr uint64_t kUcpWindowNs = 5000000000ull;
// Recorder + shader compile: cumulative, relaxed; the producer prints window deltas.
std::array<std::atomic<uint64_t>, quest_ucp::kCount> g_ucp_shared{};
quest_ucp::Counts g_ucp_shared_base{};  // g_ucp_shared at the window start (producer)
// Recorder (FrameRecorderMain): the latched mode, the warm-up and the check gate.
uint8_t g_ucp_rec_mode = 0;
uint32_t g_ucp_rec_warm = 0;
constexpr uint32_t kUcpRecWarmFrames = 16;
std::atomic<bool> g_ucp_rec_check{false};  // mode 2 and warm; read by the recorder's pipeline / shared hooks

inline void UcpAdd(quest_ucp::Counter c, uint64_t n = 1) {
  g_ucp_shared[c].fetch_add(n, std::memory_order_relaxed);
}

void UcpWindowStart() {
  g_ucp_p = {};
  g_ucp_frames = 0;
  g_ucp_window_ns = QcpuNowNs();
  for (uint32_t i = 0; i < quest_ucp::kCount; ++i)
    g_ucp_shared_base[i] = g_ucp_shared[i].load(std::memory_order_relaxed);
  g_ucp_prev_raw = {};
  g_ucp_prev_canon = {};
  g_ucp_probe_raw_valid = g_ucp_probe_neg_valid = false;
}
void UcpPrint() {
  using namespace quest_ucp;
  Counts c = g_ucp_p, total{};
  for (uint32_t i = 0; i < kCount; ++i) {
    total[i] = g_ucp_shared[i].load(std::memory_order_relaxed);
    if (i >= kRecFrames && i <= kRecShOnBad) c[i] = total[i] - g_ucp_shared_base[i];
  }
  Counts mod{};
  for (uint32_t i = kVs; i <= kModDyn; ++i) mod[i] = total[i];
  QcpuLogLines({FormatLine(++g_ucp_serial, g_ucp_mode, double(QcpuNowNs() - g_ucp_window_ns) / 1e9, g_ucp_frames,
                           c, mod)});
}

// The probe command: what FillNativeSharedConstants reads of a command, with no environment and no textures
// (both fills see the same values; only the fixed state differs).
template <typename State>
struct UcpProbeCommand {
  State fixed_function_state{};
  std::shared_ptr<const EnvironmentalDataV2> environmental_data;
  std::array<uint32_t, kTextureStageCount> texture_descriptor_indices{};
  std::array<uint32_t, kTextureStageCount> sampler_descriptor_indices{};
};
template <typename State>
void UcpProbeFill(const State& state, NativeSharedConstants& block) {
  UcpProbeCommand<State> command;
  command.fixed_function_state = state;
  SharedConstantSemanticKey<kTextureStageCount> key{};  // (NativeSharedConstantSemanticKey) as BuildSharedConstantKey fills the two plane fields
  key.clip_plane_bits = state.clip_plane_bits;
  key.clip_plane_enable_mask = state.user_clip_plane_enable_mask;
  std::memset(static_cast<void*>(&block), 0, sizeof(block));
  FillNativeSharedConstants(key, command, 1920, 1080, 1280, 720, VK_SAMPLE_COUNT_1_BIT, block);
}
template <typename State>
quest_ucp::SharedDiff UcpProbeShared(const State& a, const State& b) {
  NativeSharedConstants block_a, block_b;
  UcpProbeFill(a, block_a);
  UcpProbeFill(b, block_b);
  return quest_ucp::CompareShared(reinterpret_cast<const uint8_t*>(&block_a),
                                  reinterpret_cast<const uint8_t*>(&block_b), sizeof(NativeSharedConstants));
}

// Mode 2, producer: the decode checks and the shared probes (raw = the decode before CanonDecoded).
template <typename State>
void UcpCheckDecode(const State& raw, const State& canon, bool mask0, bool zeroed) {
  using namespace quest_ucp;
  auto& c = g_ucp_p;
  ++c[kDecChk];
  State restored = canon;
  restored.clip_plane_bits = raw.clip_plane_bits;
  if (HashNativeFixedFunctionState(restored) != HashNativeFixedFunctionState(raw) ||
      (mask0 && PlaneNonZero(canon.clip_plane_bits.data())))
    ++c[kDecBad];
  if (!mask0 && !PlaneEqual(canon.clip_plane_bits.data(), raw.clip_plane_bits.data())) ++c[kKeepBad];
  // The shared probe, once per new raw plane: the raw fill and the canonical fill differ only in the window.
  if (zeroed && (!g_ucp_probe_raw_valid || raw.clip_plane_bits != g_ucp_probe_raw)) {
    g_ucp_probe_raw = raw.clip_plane_bits;
    g_ucp_probe_raw_valid = true;
    ++c[kShChk];
    if (UcpProbeShared(raw, canon) != SharedDiff::kPlaneOnly) ++c[kShBad];
  }
  // Negative control, once per new plane with UCP on: without the plane the fill must differ (kEnabled).
  // Only with mask bit 0: the enable flag the VS reads is (mask & 1); a mask of bits 1-5 alone keeps its plane
  // (not canonical, the pipeline rejects such draws) with the flag 0, and would read as a blind probe.
  if (NegControlApplies(raw.user_clip_plane_enable_mask, raw.clip_plane_bits.data()) &&
      (!g_ucp_probe_neg_valid || raw.clip_plane_bits != g_ucp_probe_neg)) {
    g_ucp_probe_neg = raw.clip_plane_bits;
    g_ucp_probe_neg_valid = true;
    State stripped = raw;
    stripped.clip_plane_bits = {};
    if (UcpProbeShared(raw, stripped) == SharedDiff::kEnabled) ++c[kShNeg];
    else ++c[kShNegMiss];
  }
}

// DecodeFixedFunctionState, mode != 0 (producer): canonicalize the decoded state + counters (+ checks in mode 2).
template <typename State>
bool UcpCanonCount(State& state, bool mask0) {
  using namespace quest_ucp;
  auto& c = g_ucp_p;
  ++c[kDec];
  ++c[mask0 ? kMask0 : kMaskOn];
  const std::array<uint32_t, 4> raw_plane = state.clip_plane_bits;
  const bool zeroed = CanonDecoded(state);
  if (zeroed) ++c[kZeroed];
  else if (!mask0 && PlaneNonZero(raw_plane.data())) ++c[kKeptNz];
  if (raw_plane != g_ucp_prev_raw) ++c[kPchRaw];
  if (state.clip_plane_bits != g_ucp_prev_canon) ++c[kPchCanon];
  g_ucp_prev_raw = raw_plane;
  g_ucp_prev_canon = state.clip_plane_bits;
  return zeroed;
}
template <typename State>
void UcpOnDecode(State& state) {
  const bool mask0 = (state.user_clip_plane_enable_mask & quest_ucp::kEnableMask) == 0;
  if (g_ucp_mode != 2) [[likely]] {
    UcpCanonCount(state, mask0);
    return;
  }
  const State raw_state = state;  // mode 2 only: the decode before the canonicalization
  const bool zeroed = UcpCanonCount(state, mask0);
  UcpCheckDecode(raw_state, state, mask0, zeroed);
}

// QuestLeanReadFixedRaw, mode != 0 (producer): the raw key words (guest byte order).
inline void UcpOnRaw(uint32_t* raw, size_t count) {
  using namespace quest_ucp;
  auto& c = g_ucp_p;
  ++c[kRaw];
  if (count != kRawWordCount) [[unlikely]] {
    ++c[kRawBad];
    return;
  }
  std::array<uint32_t, kRawWordCount> before;
  const bool check = g_ucp_mode == 2;
  if (check) std::memcpy(before.data(), raw, sizeof(before));
  if (CanonRaw(raw)) ++c[kRawZeroed];
  if (!check) return;
  const bool mask0 = (Bswap32(before[kRawClipControlWord]) & kEnableMask) == 0;
  bool bad = false;
  for (uint32_t i = 0; i < kRawWordCount; ++i) {
    const bool plane = i >= kRawPlaneWord && i < kRawPlaneWord + kPlaneWords;
    if (plane && mask0) bad |= raw[i] != 0;
    else bad |= raw[i] != before[i];
  }
  if (bad) ++c[kRawBad];
}

// The lean builders' fixed-table misses (modes 1 and 2 of gta4_quest_lean; producer).
inline void UcpNoteFixedNew() {
  if (g_ucp_mode) [[unlikely]] ++g_ucp_p[quest_ucp::kFixedNew];
}

// The captured Present (producer, every frame): latch the mode for the next producer frame; the 5 s line.
void UcpProducerPresent() {
  const uint8_t mode = uint8_t(std::min<uint32_t>(REXCVAR_GET(gta4_quest_ucp_canon), 2u));
  if (mode != g_ucp_mode) [[unlikely]] {
    if (g_ucp_mode && g_ucp_frames) UcpPrint();  // flush the old mode's window
    g_ucp_mode = mode;
    UcpWindowStart();
    return;
  }
  if (!mode) [[likely]] return;
  ++g_ucp_frames;
  if (QcpuNowNs() - g_ucp_window_ns < kUcpWindowNs) return;
  UcpPrint();
  UcpWindowStart();
}

// FrameRecorderMain, every frame (QcpuRecFrameBegin): the recorder's check gate.
void UcpRecLatch() {
  const uint8_t mode = uint8_t(REXCVAR_GET(gta4_quest_ucp_canon));
  if (mode != g_ucp_rec_mode) [[unlikely]] {
    g_ucp_rec_mode = mode;
    g_ucp_rec_warm = kUcpRecWarmFrames;
  }
  if (g_ucp_rec_mode != 2) [[likely]] {
    if (g_ucp_rec_check.load(std::memory_order_relaxed)) g_ucp_rec_check.store(false, std::memory_order_relaxed);
    return;
  }
  if (g_ucp_rec_warm) {
    --g_ucp_rec_warm;
    UcpAdd(quest_ucp::kRecWarm);
    g_ucp_rec_check.store(false, std::memory_order_relaxed);
    return;
  }
  UcpAdd(quest_ucp::kRecFrames);
  g_ucp_rec_check.store(true, std::memory_order_relaxed);
}

// GetOrCreateDrawPipelineCore (not prewarm), mode 2 after the warm-up: a draw's fixed state as the recorder sees it.
template <typename State>
void UcpRecNotePipe(const State& fixed) {
  if (fixed.user_clip_plane_enable_mask & quest_ucp::kEnableMask) return;
  UcpAdd(quest_ucp::kPipeM0);
  if (quest_ucp::PlaneNonZero(fixed.clip_plane_bits.data())) UcpAdd(quest_ucp::kPipeNz);
}

// BindCommonDrawState, a shared block filled (mode 2 after the warm-up): the bytes that go to the GPU.
template <typename State>
void UcpRecNoteShared(const NativeSharedConstants& block, const State& fixed) {
  UcpAdd(quest_ucp::kRecSh);
  const uint32_t r = quest_ucp::CheckUploaded(reinterpret_cast<const uint8_t*>(&block), sizeof(block),
                                              fixed.clip_plane_bits.data());
  if (block.clip_plane_enabled) UcpAdd(quest_ucp::kRecShOn);
  // Flag 0 with plane bytes is a defect only for a mask-0 state (a mask of bits 1-5 alone is not canonicalized).
  if (r == 1 && quest_ucp::UploadedDefect(r, fixed.user_clip_plane_enable_mask)) UcpAdd(quest_ucp::kRecShNz);
  if (r == 2) UcpAdd(quest_ucp::kRecShOnBad);
}

// Shader compile (any compile thread, every module, all modes): the census of plane / flag reads.
inline void UcpNoteModule(bool vertex, const SpirvConstantRange& range) {
  using namespace quest_ucp;
  const PlaneRead read = ClassifyModule(range.read_regs[2]);
  if (vertex) {
    UcpAdd(kVs);
    if (read == PlaneRead::kGuarded) UcpAdd(kVsGuarded);
    if (read == PlaneRead::kNoFlag) UcpAdd(kVsNoFlag);
  } else {
    UcpAdd(kPs);
    if (read == PlaneRead::kGuarded || read == PlaneRead::kNoFlag) UcpAdd(kPsPlane);
    if (read == PlaneRead::kNoFlag) UcpAdd(kPsNoFlag);
  }
  if (DynamicNearPlane(range.dynamic_groups[2])) UcpAdd(kModDyn);
}
}  // namespace
