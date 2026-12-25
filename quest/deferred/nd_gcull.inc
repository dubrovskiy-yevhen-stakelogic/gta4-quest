// ============================================================================
// R7 v2 D3:
// the GPU pre-binning triangle cull of G-buffer draws IN SHADOW, plus the D3 skeleton (indirect keep-all
// draws). Part of quest/deferred (included by graphics_system.cpp inside rex::graphics::gta4_native after
// nd_cull_probe.inc, whose kept SPIR-V, view and vertex helpers it reuses). The passes are
// geom/nd_gc_{tape,tri,scan,write}.comp (nd_gc_*_comp_spv.h), their data nd_gcull_types.h, the tapes
// nd_slice_tape.h, the fp32 mirror of pass A nd_gcull_rules.h.
//
// gta4_quest_nd_gcull (live, latched per recorded frame; 0 default = nd_gc_ stays null, the hooks test
// one pointer / bool):
//   0  today's stream;
//   1  SHADOW: every admitted G-buffer draw writes a 128-byte NdGcEntry; the frame's pre-command
//      buffer (A-full S8's when it has one, else our own per-slot one) runs T / A / S / W after a
//      global barrier; the results are read back when the slot completes (NdOnSlotCompleted) and
//      compared (O-K, O-KT); EVERY DRAW IS DRAWN AS TODAY (nothing reads the arena or the args);
//   2 D3 skeleton (indirect keep-all, G-IND): entries with kNdGcFlagKeepAll, the draw binds the arena as
//      its index buffer and draws each eye with vkCmdDrawIndexedIndirect of its args
//      (quest_stereo::NdDrawIndexedIndirectEyes, Op::kDrawIndexedIndirect on the stereo tape). The arena
//      holds every triangle in the old order, so the image is today's. Not with A-full live (nd_runs 2
//      frames run as shadow) nor outside a taped eye scope (that draw: as today);
//   3  live (D3, not implemented): runs as 1.
// gta4_quest_nd_gcull and gta4_quest_nd_cull_probe (E8) exclude each other at the latch (E8 wins).
//
// ADMISSION (E8's NdCullBeforeDraw plus): RecordIndexedPrimitive in a taped eye scope, host triangle list
// (list / quad list / fan without restart), not temporal / trace / merged / probe, VS without VertexIndex
// / override / late module, PS without PrimitiveId / override, fill, valid cull; the final VS module's
// tape is ready (built once per module in the background, below); the banks (push addresses of the VS /
// shared bank) are ring bytes the host wrote before the submission, at most 65535 bytes, 4-aligned, the
// tape's needs inside them; position = a float32 element 1..4 at Location 0 of a bound stream; VB and IB
// are in a mapped persistent block or an upload buffer (an unmapped persistent block is filled by a copy
// in the frame's own command buffer, AFTER the pre- command buffer: refused src_late); stride, VB offset
// 4-aligned, IB aligned to its type and its last word inside the buffer (16-bit reads take aligned
// words); the view exact in fp32 (NdGcViewExact, else view_inexact); capacity of the slot (entries 2048,
// chunks 16384, arena gta4_quest_nd_gcull_arena_mb, eye pairs 64; else `full`, rest of the frame as
// today).
// vtx_limit = min(guest payload, GPU buffer): the GPU pass knows a subset of the vertices E8 knows.
//
// TAPES: the first admitted draw of a module copies its VS bank prefix, shared bank and both eye blocks;
// a worker thread builds the slice and records the tape (NdSliceTapeRecord, gta4_quest_nd_gcull_tape_max
// ops); refusals tape_op / tape_len / eval / slice turn the module off (log "gcull tape"). Until the tape
// is ready the module's draws are refused tape_wait. A miss (T status 0 for an eye) read back marks the
// module; its next draw (at most once per 30 frames, 64 tries) sends its banks to the worker, which runs
// the module's set (fp32 mirror) per eye and records a new path from the missing eye's block (up to 4
// paths per module). A set is appended to the persistent tape arena (old sets stay for frames in flight;
// the arena grows by doubling, the old buffer is freed once its submission completed).
//
// ORACLES (shadow; gta4_quest_nd_gcull_oracle_period N > 0: every N-th frame, up to 4 entries by
// rotation): at record time the CPU computes E8's per-triangle reasons (NdVsSlice::Evaluate per eye
// on the same bank bytes and eye blocks, positions from the guest payload, NdCullViews,
// NdCullClipVertex, NdCullTriangle) and keeps the slice rows and up to 64 vertex positions; at slot
// completion:
//   O-K   per triangle and eye: GPU culled (chunk keep bit 0) while the CPU keeps = VIOLATION (must
//         be 0; the module is turned off, logged with the GPU reason from the debug buffer);
//         CPU culls while the GPU keeps (eye enabled, path found) = extra (expected <= 1-2 %);
//   O-KT  per eye with a path: the A pass's vertex interval (NdGcVertex on the read-back NdGcXform)
//         holds the E8 interval of Evaluate (|v_gpu - v_cpu| + E8 pad <= E_gpu) on the sampled
//         vertices (nd_gcull_tests.cpp CoverWorst); a failure turns the module off.
//   FAIL-CLOSED: an oracle entry's status, chunk masks and offsets are written as sentinels at record
//         time; one that survives the read-back (the passes never ran for this frame) is `unrun` (nothing
//         compared; d3_run.sh FAILs on it) instead of stale bits.
//   NEGATIVE CONTROLS (gta4_quest_nd_gcull_negative, shadow, oracle on): bit 0 = the oracle entries
//         reach pass A with a wrong rule (NdGcNegativeFlags) -> O-K must report violations; bit 1 =
//         O-KT against the other eye's rows -> must fail. Modules stay on; lines end "[negative
//         control]" (own budget of 8); avg lines carry NEGATIVE=<bits>. d3_run.sh step `neg`.
// Logcat GTA4ND:
//   gcull armed m=.. eyes=.. oracle=.. tape_max=.. arena_mb=.. rte=.. ftz=.. ts=..   on change
//   gcull tape <vs> hash=.. ok paths=.. ops=.. guards=.. regs=.. lits=.. | refused <why>
//   gcull frame (per frame): ...                                     first read-back frame
//   gcull avg m=.. over N frames (per frame): gbuf tried entries tris kept=L/R (%) draw_out no_path
//       chunks arena_kb refused: ... | tapes ready/wait/off paths | O-K / O-KT | gpu_us cpu_us
//       lost dropped precb=shared/own                                   every 300 read-back frames
//   gcull O-K VIOLATION / gcull O-K UNRUN / gcull O-KT FAIL ...        on each (first 40)
//
//   COMPILE OFF THE RECORDER: the four compute pipelines are created on a background thread (on the
//         Quest 3 driver the first arm stalled the recorder ~137 s inside vkCreateComputePipelines:
//         'armed' 20:42:34 -> 'ready' 20:44:51, d3_run's warm and neg windows saw no frame). Until
//         they exist the frames are today's (no entries, no tapes); "gcull ready ... compile_ms=T/A/S/W".
//   STATUS SENTINELS FOR EVERY ENTRY: each entry's two status words are ~0 at record time (only the
//         oracle entries had them; the others kept stale words, which the read-back counted as
//         no_path / path2). A word still ~0 after the read-back = pass T wrote nothing (t_nowrite).
//   PER-PASS TIMESTAMPS: gpu_us=<total> (<n> frames) T/A/S/W_us=a/b/c/d.
//   gta4_quest_nd_gcull_t_host: 1 = pass T on the host (the fp32 mirror NdTapeSetRunFloat writes
//         status + transform; T is not dispatched) so A / S / W and O-K can be judged without the GPU
//         T; 2 = O-T oracle (GPU T runs; the mirror for up to 8 entries per frame, compared at
//         read-back: status, transform bits, nowrite).
// Pass A culls an eye only for a status T can write (1..4); the ~0 sentinel (T wrote nothing) keeps the
//         whole eye (before: any non-zero word culled with an unwritten NdGcXform, so a broken T made A
//         cull every entry on garbage and inflated A's time; nd_gc_gpu.cpp skip_t frame). "gcull T
//         NOWRITE-MAP" (first 8 frames with a nowrite): which T threads wrote. og_frames / og_entries:
//         O-G sample frames and the entries recorded on them (d3_run og).
// (T compiled 315 s on the Quest 3 and wrote nothing, kgsl write translation faults in BR_SP): pass T
//         keeps its 32 tape registers in a per-slot GPU-only buffer (NdGcPush.tregs, kNdGcTRegsBytes = 4
//         MB) instead of a dynamically indexed private array, and runs as persistent threads (dispatch
//         min(items, kNdGcTThreads) threads; each loops over items). "gcull ready" adds t_regs_kb /
//         t_threads. Same bits as (the mirror is unchanged).
//
// SYNCHRONISATION: the host writes entries, eye pairs and tape sets into host-visible memory before
// vkQueueSubmit (flushed when not coherent); the pre-command buffer starts with a global barrier
// TRANSFER | COMPUTE write -> COMPUTE read (persistent blocks written by copies of earlier
// submissions; no implicit memory dependency between submissions), T -> A -> S -> W with
// SHADER_WRITE -> SHADER_READ (| WRITE) barriers, then SHADER_WRITE -> INDEX_READ |
// INDIRECT_COMMAND_READ | HOST_READ. A slot's buffers are rewritten only when the slot is recorded
// again (its previous submission completed). Every byte the passes read is host-written before the
// submit (ring banks, mapped persistent blocks, upload buffers, entries, tapes): unmapped blocks (GPU
// copies) are refused src_late, so the global barrier is belt and braces. The output arena is GPU-only
// memory (no host access).

REXCVAR_DEFINE_UINT32(gta4_quest_nd_gcull, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 D3: GPU pre-binning triangle cull of G-buffer draws. 0 = off; 1 = "
                      "shadow (passes T/A/S/W run in the frame's pre-command buffer, results read back "
                      "and compared with the CPU rules, every draw drawn as today); 2 = indirect "
                      "keep-all (D3: each eye drawn with vkCmdDrawIndexedIndirect from the arena, "
                      "nothing culled); 3 = live (D3, not implemented: as 1). Needs the final VS "
                      "SPIR-V: launch with it non-zero or with gta4_quest_nd_cull_probe_keep")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_gcull_eyes, 3, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 D3: eyes pass A may cull in (1 left, 2 right, 3 both)")
    .range(1, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_gcull_min_tris, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 D3: draws with fewer triangles are not taken (0 = all)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_gcull_oracle_period, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 D3: O-K / O-KT every N-th frame on up to 4 entries (CPU reasons of "
                      "E8 against the GPU masks; slice rows against the read-back transforms). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_gcull_tape_max, 256, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 D3: tape length limit (ops + guards + 4 outputs); longer = tape_len")
    .range(16, 4096)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_gcull_arena_mb, 8, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 D3: output index arena per frame slot in MiB (read when the D3 "
                      "objects are created)")
    .range(1, 64);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_gcull_negative, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 D3: oracle NEGATIVE CONTROLS, shadow only (draws unchanged). "
                      "Bit 0: the oracle-picked entries reach pass A with a deliberately wrong winding / "
                      "cull rule (front face flipped, no-cull -> back) -> O-K must report violations; bit 1: "
                      "O-KT compares each eye's read-back transform with the OTHER eye's slice rows -> O-KT must "
                      "fail. Modules are not turned off by a control. 0 = off")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_gcull_t_host, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 D3: pass T on the host. 0 = GPU pass T (the design); 1 = the "
                      "recorder runs the fp32 mirror (nd_slice_tape.h NdTapeSetRunFloat) per entry and eye "
                      "and writes status + transform, T is not dispatched (A / S / W / O-K judged without "
                      "the GPU T; CPU cost in cpu_us); 2 = O-T oracle: GPU T runs, the mirror is computed "
                      "for up to 8 entries per frame and compared at read-back (status, transform bits)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint32_t kNdGcLogFrames = 300;
constexpr uint32_t kNdGcOtPerFrame = 8;       // O-T samples per frame (t_host 2)
constexpr uint32_t kNdGcOtStride = 127;       // their entry rotation
constexpr uint32_t kNdGcQueries = 5;          // timestamps: start, after T, A, S, W
constexpr uint64_t kNdGcTripNs = 8000000;     // 8 ms of D3 GPU passes in one frame -> safety trip
constexpr uint32_t kNdGcMaxEntries = 2048;
constexpr uint32_t kNdGcMaxChunks = 16384;
constexpr uint32_t kNdGcMaxEyePairs = 64;
constexpr uint32_t kNdGcOraclePerFrame = 4;
constexpr uint32_t kNdGcOracleStride = 241;   // entry rotation of the oracle picks (~4 of ~960)
constexpr uint32_t kNdGcOracleVertices = 64;  // O-KT samples per entry
constexpr uint32_t kNdGcMaxSpan = 1u << 20;
constexpr uint32_t kNdGcMissPeriod = 30;      // frames between two miss jobs of a module
constexpr uint32_t kNdGcMissTries = 64;
constexpr uint64_t kNdGcTapeArenaStart = 1ull << 20;
// The slot's work buffer (one host-visible buffer; offsets 256-aligned).
constexpr uint64_t NdGcAlign(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }
constexpr uint64_t kNdGcWEntries = 0;
constexpr uint64_t kNdGcWEyes = NdGcAlign(kNdGcWEntries + uint64_t(kNdGcMaxEntries) * sizeof(::quest_nd::NdGcEntry), 256);
constexpr uint64_t kNdGcWXforms = NdGcAlign(kNdGcWEyes + uint64_t(kNdGcMaxEyePairs) * 224, 256);
constexpr uint64_t kNdGcWStatus = NdGcAlign(kNdGcWXforms + 2ull * kNdGcMaxEntries * sizeof(::quest_nd::NdGcXform), 256);
constexpr uint64_t kNdGcWArgs = NdGcAlign(kNdGcWStatus + 2ull * kNdGcMaxEntries * 4, 256);
constexpr uint64_t kNdGcWChunks = NdGcAlign(kNdGcWArgs + uint64_t(kNdGcMaxEntries) * sizeof(::quest_nd::NdGcArgs), 256);
constexpr uint64_t kNdGcWBytes = NdGcAlign(kNdGcWChunks + uint64_t(kNdGcMaxChunks) * sizeof(::quest_nd::NdGcChunk), 256);
constexpr uint64_t kNdGcDbgBytes = uint64_t(kNdGcMaxChunks) * ::quest_nd::kNdGcChunkTris * 4;

enum NdGcRefuse : uint8_t {
  kNdGcrNotIndexed, kNdGcrNotList, kNdGcrTemporal, kNdGcrMerged, kNdGcrConflict, kNdGcrVs, kNdGcrPolygon,
  kNdGcrCull, kNdGcrPs, kNdGcrMinTris, kNdGcrNotTaped, kNdGcrState, kNdGcrNoSpirv, kNdGcrTape, kNdGcrTapeWait,
  kNdGcrBank, kNdGcrPosition, kNdGcrVb, kNdGcrSrcLate, kNdGcrIb, kNdGcrAlign, kNdGcrRange, kNdGcrViewInexact,
  kNdGcrFull, kNdGcrOracleOff, kNdGcrCount
};
constexpr const char* kNdGcRefuseNames[] = {
    "not_indexed", "not_list", "temporal", "merged", "conflict", "vs", "polygon", "cull_state", "ps_primid",
    "min_tris", "not_taped", "state", "no_spirv", "tape", "tape_wait", "bank", "position", "vb", "src_late",
    "ib", "align", "range", "view_inexact", "full", "oracle_off"};
static_assert(std::size(kNdGcRefuseNames) == kNdGcrCount, "gcull refusal names");

// A buffer of ours: device address, usable as storage, index and indirect buffer. `host`: host-
// visible and mapped (cached + coherent preferred: the host reads it back); else GPU-only (the
// output index arena is written by W and read by the index fetch, never by the host -- device-local
// without HOST_VISIBLE preferred, so neither pass W nor the D3 index fetch goes through IO-coherent
// (CPU-cache snooping) memory; falls back to a host-visible type, unmapped).
struct NdGcBuf {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  uint8_t* map = nullptr;
  VkDeviceAddress address = 0;
  VkDeviceSize size = 0;
  bool coherent = true;
  bool host_visible = false;  // its memory type (logged for the arena: false = GPU-only memory)
};
template <typename Device>
bool NdGcCreateBuf(const Device* vulkan_device, VkDeviceSize size, NdGcBuf& out, bool host = true) {
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  out = NdGcBuf{};
  VkBufferCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  info.size = size;
  info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
               VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
               VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  if (dfn.vkCreateBuffer(device, &info, nullptr, &out.buffer) != VK_SUCCESS) {
    out.buffer = VK_NULL_HANDLE;
    return false;
  }
  VkMemoryRequirements requirements{};
  dfn.vkGetBufferMemoryRequirements(device, out.buffer, &requirements);
  const auto& types = vulkan_device->memory_types();
  const uint32_t bits = requirements.memoryTypeBits;
  uint32_t type = UINT32_MAX;
  const std::array<uint32_t, 3> host_order = {bits & types.host_visible & types.host_coherent & types.host_cached,
                                              bits & types.host_visible & types.host_coherent,
                                              bits & types.host_visible};
  const std::array<uint32_t, 3> gpu_order = {bits & types.device_local & ~types.host_visible,
                                             bits & types.device_local & ~types.host_cached, bits};
  for (const uint32_t candidates : host ? host_order : gpu_order) {
    if (candidates) {
      type = uint32_t(std::countr_zero(candidates));
      break;
    }
  }
  const auto fail = [&] {
    if (out.memory) dfn.vkFreeMemory(device, out.memory, nullptr);
    if (out.buffer) dfn.vkDestroyBuffer(device, out.buffer, nullptr);
    out = NdGcBuf{};
    return false;
  };
  if (type == UINT32_MAX) return fail();
  VkMemoryAllocateFlagsInfo flags{};
  flags.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
  flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
  VkMemoryAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  allocate.pNext = &flags;
  allocate.allocationSize = requirements.size;
  allocate.memoryTypeIndex = type;
  if (dfn.vkAllocateMemory(device, &allocate, nullptr, &out.memory) != VK_SUCCESS) {
    out.memory = VK_NULL_HANDLE;
    return fail();
  }
  if (dfn.vkBindBufferMemory(device, out.buffer, out.memory, 0) != VK_SUCCESS) return fail();
  if (host) {
    void* mapping = nullptr;
    if (dfn.vkMapMemory(device, out.memory, 0, VK_WHOLE_SIZE, 0, &mapping) != VK_SUCCESS) return fail();
    out.map = static_cast<uint8_t*>(mapping);
  }
  VkBufferDeviceAddressInfo address{};
  address.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
  address.buffer = out.buffer;
  out.address = dfn.vkGetBufferDeviceAddress(device, &address);
  if (!out.address) return fail();
  out.size = size;
  out.coherent = !host || (types.host_coherent & (1u << type)) != 0;  // unmapped: nothing to flush
  out.host_visible = (types.host_visible & (1u << type)) != 0;
  return true;
}
template <typename Device>
void NdGcFreeBuf(const Device* vulkan_device, NdGcBuf& b) {
  if (vulkan_device) {
    const auto& dfn = vulkan_device->functions();
    const VkDevice device = vulkan_device->device();
    if (b.map) dfn.vkUnmapMemory(device, b.memory);
    if (b.buffer) dfn.vkDestroyBuffer(device, b.buffer, nullptr);
    if (b.memory) dfn.vkFreeMemory(device, b.memory, nullptr);
  }
  b = NdGcBuf{};
}
template <typename Device>
void NdGcSyncBuf(const Device* vulkan_device, const NdGcBuf& b, bool to_device) {
  if (!b.memory || b.coherent) return;
  VkMappedMemoryRange range{};
  range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
  range.memory = b.memory;
  range.offset = 0;
  range.size = VK_WHOLE_SIZE;
  const auto& dfn = vulkan_device->functions();
  if (to_device) {
    dfn.vkFlushMappedMemoryRanges(vulkan_device->device(), 1, &range);
  } else {
    dfn.vkInvalidateMappedMemoryRanges(vulkan_device->device(), 1, &range);
  }
}

// ---- the tape worker (its own thread; NdGcWorker is shared with the recorder through its mutex) ----
struct NdGcJob {
  uint64_t hash = 0;
  std::shared_ptr<const std::vector<uint32_t>> spirv;
  std::vector<uint8_t> vs, shared;
  float eye[2][::quest_nd::kNdGcEyeFloats] = {};
  uint32_t max_ops = 256;
  std::vector<uint32_t> set;  // a miss job: the module's current set (empty: the first path)
};
struct NdGcResult {
  uint64_t hash = 0;
  bool miss = false;    // a miss job
  bool passed = false;  // miss job: every eye ran an existing path (no new path)
  uint8_t refuse = 0;   // NdTapeRefuse (kNdTapeOk with a path)
  std::string why;      // refusal detail
  std::vector<uint32_t> path;
  uint32_t ops = 0, guards = 0, regs = 0, lits = 0, eye = 0;
};
struct NdGcWorker {
  std::mutex mutex;
  std::condition_variable wake;
  std::deque<NdGcJob> jobs;
  std::vector<NdGcResult> results;
  bool stop = false;
  std::thread thread;
  // The thread uses this object until it returns: stopped and joined here (also when the renderer
  // goes without NdDestroyObjects; a joinable std::thread would terminate the process).
  ~NdGcWorker() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      stop = true;
    }
    wake.notify_all();
    if (thread.joinable()) thread.join();
  }
};

NdGcResult NdGcRunJob(const NdGcJob& job,
                      std::unordered_map<uint64_t, std::unique_ptr<::quest_nd::NdVsSlice>>& slices) {
  using namespace ::quest_nd;
  NdGcResult r;
  r.hash = job.hash;
  r.miss = !job.set.empty();
  auto& slice = slices[job.hash];
  if (!slice) {
    slice = std::make_unique<NdVsSlice>();
    slice->Build(job.spirv->data(), job.spirv->size());
  }
  if (slice->refuse() != NdVsSlice::kOk) {
    r.refuse = kNdTapeEval;
    r.why = fmt::format("slice {}", NdVsSlice::RefuseName(slice->refuse()));
    return r;
  }
  NdSliceBanks banks;
  banks.bank[0] = job.vs.data();
  banks.bank_size[0] = uint32_t(job.vs.size());
  banks.bank[2] = job.shared.data();
  banks.bank_size[2] = uint32_t(job.shared.size());
  uint32_t eye = 0;
  if (r.miss) {
    // Which eye has no path on these banks (the fp32 mirror of pass T)?
    eye = 2;
    for (uint32_t e = 0; e < 2 && eye == 2; ++e) {
      NdTapeFloatSrc src;
      src.bank[0] = banks.bank[0];
      src.size[0] = banks.bank_size[0];
      src.bank[2] = banks.bank[2];
      src.size[2] = banks.bank_size[2];
      src.eye = job.eye[e];
      NdGcXform x{};
      if (!NdTapeSetRunFloat(job.set.data(), uint32_t(job.set.size()), src, &x)) eye = e;
    }
    if (eye == 2) {
      r.passed = true;
      return r;
    }
  }
  r.eye = eye;
  banks.eye_block = job.eye[eye];
  NdSliceTape tape;
  NdAff aff[4];
  uint8_t why = 0;
  if (!NdSliceTapeRecord(*slice, banks, &tape, aff, job.max_ops, &why)) {
    r.refuse = tape.refuse ? tape.refuse : uint8_t(kNdTapeEval);
    // The Evaluate reason by name (vehicle / ped / tree modules "why=14" = opaque: the position
    // depends on a value the slice cannot know, e.g. a skinning index) and, for opaque, the first
    // unknown slice instructions (op@index).
    r.why = r.refuse == kNdTapeEval
                ? fmt::format("eval {} (why={}){}", NdVsSlice::RefuseName(why), why,
                              why == NdVsSlice::kOpaque ? " unknown " + slice->DebugUnknown(4) : std::string())
                : std::string(NdTapeRefuseName(r.refuse));
    return r;
  }
  r.refuse = kNdTapeOk;
  r.ops = tape.ops;
  r.guards = tape.guards;
  r.regs = tape.regs;
  r.lits = tape.lits;
  r.path = std::move(tape.words);
  return r;
}

void NdGcWorkerMain(NdGcWorker* w) {
#if REX_PLATFORM_ANDROID
  pthread_setname_np(pthread_self(), "GtaNdGcTape");
#endif
  std::unordered_map<uint64_t, std::unique_ptr<::quest_nd::NdVsSlice>> slices;
  for (;;) {
    NdGcJob job;
    {
      std::unique_lock<std::mutex> lock(w->mutex);
      w->wake.wait(lock, [w] { return w->stop || !w->jobs.empty(); });
      if (w->stop) return;
      job = std::move(w->jobs.front());
      w->jobs.pop_front();
    }
    NdGcResult result = NdGcRunJob(job, slices);
    std::lock_guard<std::mutex> lock(w->mutex);
    w->results.push_back(std::move(result));
  }
}
}  // namespace

struct Gta4NativeGraphicsSystem::NdGcState {
  // Latched.
  uint32_t mode = 0, eyes = 3, min_tris = 0, oracle_period = 0, tape_max = 256;
  uint32_t negative = 0;  // gta4_quest_nd_gcull_negative (oracle negative controls)
  uint32_t armed = 0;
  bool e8_excluded = false, live_excluded = false;
  uint64_t frame = 0;  // latched gcull frames

  // Device objects.
  bool objects_tried = false, objects_ok = false, objects_failed = false;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  std::array<VkPipeline, 4> pass{};  // T A S W
  // The pipelines are compiled on compile_thread (state 1 running, 2 done, 3 failed); the
  // recorder adopts `compiled` into `pass` once the state is 2 (acquire).
  std::thread compile_thread;
  std::atomic<int> compile_state{0};
  std::array<VkPipeline, 4> compiled{};
  std::array<double, 4> compile_ms{};
  std::string compile_error;
  std::chrono::steady_clock::time_point compile_begin{};
  uint64_t compiling_frames = 0;  // armed frames recorded as today while the pipelines compile
  ~NdGcState() {
    if (compile_thread.joinable()) compile_thread.join();
  }
  float timestamp_ns = 0.0f;          // 0: no timestamps on the queue family
  uint64_t timestamp_mask = 0;
  uint64_t arena_bytes = 0;
  NdGcBuf tapes;
  uint64_t tapes_used = 0;
  std::vector<std::pair<NdGcBuf, uint64_t>> retired;  // freed once the submission completed

  struct Counters {
    uint64_t gbuf = 0, tried = 0, entries = 0, tris = 0, chunks = 0, arena = 0, kept[2] = {}, draw_out[2] = {},
             no_path[2] = {}, path2 = 0;
    // Status 1 (the first path) and status words T left at the sentinel (T wrote nothing).
    uint64_t path1 = 0, t_nowrite[2] = {};
    uint64_t t_host = 0;  // host T runs (t_host 1 / 2)
    // O-T (t_host 2): samples, GPU status != mirror status, same status but transform bits
    // differ, GPU status still the sentinel.
    uint64_t ot_entries = 0, ot_status_diff = 0, ot_bits_diff = 0, ot_nowrite = 0;
    uint64_t ot_paths = 0;  // sampled eyes the mirror found a path for (0 = O-T compared no transform)
    uint64_t pass_ns[4] = {};  // T A S W (timestamps)
    // O-G sample frames (gta4_quest_nd_og_oracle) latched as gcull frames and the entries recorded on
    // them (d3_run.sh step og: 0 entries = the identity check saw no gcull draw).
    uint64_t og_frames = 0, og_entries = 0;
    uint64_t refused[kNdGcrCount] = {};
    uint64_t ok_entries = 0, ok_tris = 0, ok_viol = 0, ok_extra = 0, ok_cpu_cull = 0, ok_gpu_cull = 0,
             ok_skip = 0, ok_unrun = 0;  // unrun: an oracle entry's sentinels survived (T / A / S never ran)
    uint64_t okt_vtx = 0, okt_fail = 0, okt_notok = 0;
    double okt_worst = 0.0;
    uint64_t gpu_ns = 0, timed = 0, cpu_ns = 0, oracle_ns = 0, indirect = 0, indirect_fallback = 0;
    void Add(const Counters& o) {
      gbuf += o.gbuf; tried += o.tried; entries += o.entries; tris += o.tris; chunks += o.chunks;
      arena += o.arena; path2 += o.path2; path1 += o.path1; t_host += o.t_host;
      ot_entries += o.ot_entries; ot_status_diff += o.ot_status_diff; ot_bits_diff += o.ot_bits_diff;
      ot_nowrite += o.ot_nowrite; ot_paths += o.ot_paths;
      og_frames += o.og_frames; og_entries += o.og_entries;
      for (int e = 0; e < 2; ++e) {
        kept[e] += o.kept[e];
        draw_out[e] += o.draw_out[e];
        no_path[e] += o.no_path[e];
        t_nowrite[e] += o.t_nowrite[e];
      }
      for (int p = 0; p < 4; ++p) pass_ns[p] += o.pass_ns[p];
      for (int r = 0; r < kNdGcrCount; ++r) refused[r] += o.refused[r];
      ok_entries += o.ok_entries; ok_tris += o.ok_tris; ok_viol += o.ok_viol; ok_extra += o.ok_extra;
      ok_cpu_cull += o.ok_cpu_cull; ok_gpu_cull += o.ok_gpu_cull; ok_skip += o.ok_skip; ok_unrun += o.ok_unrun;
      okt_vtx += o.okt_vtx; okt_fail += o.okt_fail; okt_notok += o.okt_notok;
      okt_worst = std::max(okt_worst, o.okt_worst);
      gpu_ns += o.gpu_ns; timed += o.timed; cpu_ns += o.cpu_ns; oracle_ns += o.oracle_ns;
      indirect += o.indirect; indirect_fallback += o.indirect_fallback;
    }
    std::string Text(uint32_t frames) const {
      const double n = double(std::max<uint32_t>(frames, 1));
      std::string text = fmt::format(
          "gbuf={:.1f} tried={:.1f} entries={:.1f} tris={:.0f} kept={:.0f}/{:.0f} ({:.1f}%/{:.1f}%) "
          "draw_out={:.1f}/{:.1f} no_path={:.1f}/{:.1f} path2+={:.1f} chunks={:.0f} arena_kb={:.0f}",
          gbuf / n, tried / n, entries / n, tris / n, kept[0] / n, kept[1] / n, tris ? 100.0 * kept[0] / tris : 0.0,
          tris ? 100.0 * kept[1] / tris : 0.0, draw_out[0] / n, draw_out[1] / n, no_path[0] / n, no_path[1] / n,
          path2 / n, chunks / n, arena / n / 1024.0);
      // (no "unrun" substring: d3_run.sh reads O-K's unrun= by the first match).
      text += fmt::format(" path1={:.1f} t_nowrite={:.1f}/{:.1f}", path1 / n, t_nowrite[0] / n, t_nowrite[1] / n);
      if (t_host) text += fmt::format(" t_host_runs={:.1f}", t_host / n);
      if (og_frames) text += fmt::format(" og_frames={} og_entries={}", og_frames, og_entries);  // totals
      if (indirect || indirect_fallback)
        text += fmt::format(" indirect={:.1f} indirect_fallback={:.1f}", indirect / n, indirect_fallback / n);
      text += " refused:";
      bool any = false;
      for (int r = 0; r < kNdGcrCount; ++r) {
        if (!refused[r]) continue;
        text += fmt::format(" {}={:.1f}", kNdGcRefuseNames[r], refused[r] / n);
        any = true;
      }
      if (!any) text += " -";
      text += fmt::format(" | O-K entries={} tris={} violations={} extra={} ({:.2f}% of cpu culls) cpu_cull={} "
                          "gpu_cull={} skip={} unrun={} | O-KT vtx={} fail={} notok={} worst={:.3f}",
                          ok_entries, ok_tris, ok_viol, ok_extra, ok_cpu_cull ? 100.0 * ok_extra / ok_cpu_cull : 0.0,
                          ok_cpu_cull, ok_gpu_cull, ok_skip, ok_unrun, okt_vtx, okt_fail, okt_notok, okt_worst);
      if (ot_entries)
        text += fmt::format(" | O-T entries={} status_diff={} bits_diff={} ot_nowrite={} ot_paths={}", ot_entries,
                            ot_status_diff, ot_bits_diff, ot_nowrite, ot_paths);
      const double t = double(std::max<uint64_t>(timed, 1)) * 1000.0;
      text += fmt::format(" | gpu_us={} cpu_us={:.0f} oracle_us={:.0f}",
                          timed ? fmt::format("{:.1f} ({} frames) T/A/S/W_us={:.1f}/{:.1f}/{:.1f}/{:.1f}",
                                              gpu_ns / double(timed) / 1000.0, timed, pass_ns[0] / t, pass_ns[1] / t,
                                              pass_ns[2] / t, pass_ns[3] / t)
                                : std::string("-"),
                          cpu_ns / n / 1000.0, oracle_ns / n / 1000.0);
      return text;
    }
  };

  struct Meta {  // per entry
    uint64_t hash = 0;
    uint32_t tris = 0, flags = 0;
  };
  struct Oracle {
    uint32_t entry = 0, tris = 0, chunk_base = 0, flags = 0;
    uint64_t hash = 0;
    ::quest_nd::NdAff aff[2][4];
    std::vector<uint8_t> reasons[2];          // E8 per triangle
    std::vector<std::array<float, 4>> samples;  // O-KT positions (missing components 0, 0, 0, 1)
  };
  struct Slot {
    NdGcBuf work, arena, dbg;
    NdGcBuf tregs;  // Pass T's register file (kNdGcTRegsBytes, GPU-only)
    VkQueryPool queries = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    // This slot's frame.
    uint32_t entries = 0, chunks = 0, eye_pairs = 0;
    uint32_t negative = 0;  // the controls this frame was recorded with
    uint64_t arena_used = 0;
    bool full = false, oracle_frame = false, timed = false, dbg_bound = false;
    float last_eye[2][::quest_nd::kNdGcEyeFloats] = {};
    std::vector<Meta> meta;
    std::vector<Oracle> oracles;
    // gta4_quest_nd_gcull_t_host this frame was recorded with; O-T samples (t_host 2).
    uint32_t t_host = 0;
    struct OtSample {
      uint32_t entry = 0;
      uint32_t status[2] = {};
      ::quest_nd::NdGcXform x[2] = {};
      uint64_t hash = 0;
    };
    std::vector<OtSample> ot;
    Counters frame{};
    bool pending = false;  // the passes went out in submission `stamp`
    uint64_t stamp = 0;
  };
  std::array<Slot, 2> slots{};
  bool frame_open = false;
  uint32_t frame_slot = 0;
  VkCommandBuffer into = VK_NULL_HANDLE;  // A-full's pre-command buffer that carries this frame's passes
  uint32_t oracle_counter = 0, oracle_rot = 0;

  // Per draw (NdGcRecord -> NdGcDraw, mode 2).
  bool ind_ready = false;
  uint32_t ind_expect = 0;
  VkDeviceSize ind_offset = 0;
  VkBuffer own_buffer = VK_NULL_HANDLE;
  VkDeviceSize own_offset = 0;
  VkIndexType own_type = VK_INDEX_TYPE_UINT16;

  // Modules (final VS code hash).
  struct Module {
    enum : uint8_t { kWait, kReady, kOff };
    uint8_t state = kWait;
    uint8_t off_why = kNdGcrTape;  // the refusal of its draws when off
    std::string name;
    std::vector<std::vector<uint32_t>> paths;
    std::vector<uint32_t> set;  // NdTapeSetEncode(paths)
    uint32_t set_offset = 0;    // bytes in the tape arena
    uint32_t need[3] = {};
    bool job = false, want_miss = false;
    uint32_t tries = 0;
    uint64_t last_try = 0;
  };
  std::unordered_map<uint64_t, Module> modules;
  uint32_t tape_logs = 0;
  std::shared_ptr<NdGcWorker> worker;
  // O-K: the recorder's own slices (the worker has its own).
  std::unordered_map<uint64_t, std::unique_ptr<::quest_nd::NdVsSlice>> oracle_slices;
  std::vector<::quest_nd::NdClipVertex> vtx[2];
  std::vector<uint32_t> stamp;
  uint32_t stamp_serial = 0;
  uint32_t violation_logs = 0, control_logs = 0;  // control_logs: negative-control lines (own budget)
  uint32_t ot_logs = 0, nowrite_logs = 0;         // O-T lines / T-wrote-nothing lines (own budgets)
  uint32_t nowrite_map_logs = 0;                  // 'gcull T NOWRITE-MAP' frames (first 8)

  // Sources of this frame (identity -> address, size, mapped).
  struct Source {
    uint64_t address = 0, size = 0;
    bool mapped = false, known = false;
  };
  std::unordered_map<uint64_t, Source> sources;

  // Log window (read-back frames).
  Counters window{};
  uint32_t window_frames = 0;
  bool first_logged = false;
  bool tripped = false;  // safety trip: D3 passes over kNdGcTripNs in one frame -> off for the session
  uint64_t lost = 0, dropped = 0, precb_shared = 0, precb_own = 0;
};

// Shader registration (graphics_system.cpp, next to NdCullKeepShader): keep a vertex shader's final
// early module while gcull is on (E8's keep flag keeps them too).
void Gta4NativeGraphicsSystem::NdGcKeepShader(const NativeShader& shader, const std::vector<uint32_t>& final_early) {
  if (shader.stage != ShaderStage::kVertex || final_early.empty()) return;
  if (!REXCVAR_GET(gta4_quest_nd_gcull)) [[likely]] return;
  if (REXCVAR_GET(gta4_quest_nd_cull_probe_keep) || REXCVAR_GET(gta4_quest_nd_cull_probe)) return;  // E8 kept it
  auto words = std::make_shared<const std::vector<uint32_t>>(final_early);
  std::lock_guard<std::mutex> lock(g_nd_cull_spirv_mutex);
  g_nd_cull_spirv[shader.module_code_hashes[0]] = std::move(words);
}

// The slots' buffers and query pools, the tape arena (first call, recorder thread); the four
// pipelines on a background thread (measured ~137 s of vkCreateComputePipelines on the Quest 3
// driver, the recorder stood still meanwhile); the worker once they are adopted. False until
// everything exists (those frames are today's), for good after a refusal.
bool Gta4NativeGraphicsSystem::NdGcObjects() {
  NdGcState& g = *nd_gc_;
  if (g.objects_ok) return true;
  if (g.objects_failed) return false;
  const auto refuse = [&g](const std::string& why) {
    NdLog("gcull refused " + why);
    g.objects_failed = true;
    return false;
  };
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  const size_t size[4] = {sizeof(::quest_nd::kNdGcTapeSpv), sizeof(::quest_nd::kNdGcTriSpv),
                          sizeof(::quest_nd::kNdGcScanSpv), sizeof(::quest_nd::kNdGcWriteSpv)};
  if (!g.objects_tried) {
    g.objects_tried = true;
    if (!vulkan_device->properties().bufferDeviceAddress) return refuse("no bufferDeviceAddress");
    VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(::quest_nd::NdGcPush)};
    VkPipelineLayoutCreateInfo layout_info{};
    layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &push;
    if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &g.layout) != VK_SUCCESS) {
      g.layout = VK_NULL_HANDLE;
      return refuse("pipeline_layout");
    }
    g.arena_bytes = uint64_t(std::clamp<uint32_t>(REXCVAR_GET(gta4_quest_nd_gcull_arena_mb), 1, 64)) << 20;
    for (NdGcState::Slot& sl : g.slots) {
      if (!NdGcCreateBuf(vulkan_device, kNdGcWBytes, sl.work)) return refuse("work buffer");
      if (!NdGcCreateBuf(vulkan_device, g.arena_bytes, sl.arena, false)) return refuse("arena");
      if (!NdGcCreateBuf(vulkan_device, ::quest_nd::kNdGcTRegsBytes, sl.tregs, false)) return refuse("T registers");
      sl.meta.reserve(kNdGcMaxEntries);
    }
    if (!NdGcCreateBuf(vulkan_device, kNdGcTapeArenaStart, g.tapes)) return refuse("tape arena");
    // Timestamps of the passes (the frame's queue family): start, after T, A, S, W.
    {
      const auto& ifn = vulkan_device->vulkan_instance()->functions();
      VkPhysicalDeviceProperties props{};
      ifn.vkGetPhysicalDeviceProperties(vulkan_device->physical_device(), &props);
      uint32_t families = 0;
      ifn.vkGetPhysicalDeviceQueueFamilyProperties(vulkan_device->physical_device(), &families, nullptr);
      std::vector<VkQueueFamilyProperties> family(families);
      ifn.vkGetPhysicalDeviceQueueFamilyProperties(vulkan_device->physical_device(), &families, family.data());
      const uint32_t f = vulkan_device->queue_family_native_offscreen();
      const uint32_t bits = f < families ? family[f].timestampValidBits : 0;
      if (bits && props.limits.timestampPeriod > 0.0f) {
        g.timestamp_ns = props.limits.timestampPeriod;
        g.timestamp_mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
        for (NdGcState::Slot& sl : g.slots) {
          VkQueryPoolCreateInfo query_info{};
          query_info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
          query_info.queryType = VK_QUERY_TYPE_TIMESTAMP;
          query_info.queryCount = kNdGcQueries;
          if (dfn.vkCreateQueryPool(device, &query_info, nullptr, &sl.queries) != VK_SUCCESS)
            sl.queries = VK_NULL_HANDLE;
        }
      }
    }
    // The pipelines: vkCreateShaderModule / vkCreateComputePipelines need no external
    // synchronisation (HCH X9: the shared pipeline cache is internally synchronised - created without
    // VK_PIPELINE_CACHE_CREATE_EXTERNALLY_SYNCHRONIZED_BIT - and destroyed after NdDestroyObjects joined this
    // thread); the thread touches only g.compiled / compile_ms /
    // compile_error before it publishes compile_state (release). NdGcDestroy / ~NdGcState join it.
    g.compile_begin = std::chrono::steady_clock::now();
    g.compile_state.store(1, std::memory_order_relaxed);
    NdLog(fmt::format("gcull compiling T/A/S/W ({}/{}/{}/{} words) on a background thread: frames are today's "
                      "until 'gcull ready'",
                      size[0] / 4, size[1] / 4, size[2] / 4, size[3] / 4));
    NdGcState* state = &g;
    const VkPipelineLayout layout = g.layout;
    g.compile_thread = std::thread([state, vulkan_device, layout] {
#if REX_PLATFORM_ANDROID
      pthread_setname_np(pthread_self(), "GtaNdGcCompile");
#endif
      const uint32_t* const words[4] = {::quest_nd::kNdGcTapeSpv, ::quest_nd::kNdGcTriSpv,
                                        ::quest_nd::kNdGcScanSpv, ::quest_nd::kNdGcWriteSpv};
      const size_t bytes[4] = {sizeof(::quest_nd::kNdGcTapeSpv), sizeof(::quest_nd::kNdGcTriSpv),
                               sizeof(::quest_nd::kNdGcScanSpv), sizeof(::quest_nd::kNdGcWriteSpv)};
      const auto& fn = vulkan_device->functions();
      const VkDevice dev = vulkan_device->device();
      int result_state = 2;
      // One pass at a time: compile_ms names the pass that stalls.
      for (int i = 0; i < 4 && result_state == 2; ++i) {
        const auto begin = std::chrono::steady_clock::now();
        const VkShaderModule module = ui::vulkan::util::CreateShaderModule(vulkan_device, words[i], bytes[i]);
        if (!module) {
          state->compile_error = fmt::format("shader_module {}", "TASW"[i]);
          result_state = 3;
          break;
        }
        VkComputePipelineCreateInfo pipeline_info{};
        pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipeline_info.stage.module = module;
        pipeline_info.stage.pName = "main";
        pipeline_info.layout = layout;
        const VkResult result =
            QuestNdCreateCompute(fn.vkCreateComputePipelines, dev, &pipeline_info, &state->compiled[i]);
        fn.vkDestroyShaderModule(dev, module, nullptr);
        state->compile_ms[i] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
        if (result != VK_SUCCESS) {
          state->compiled[i] = VK_NULL_HANDLE;
          state->compile_error = fmt::format("compute_pipeline {} ({}) after {:.0f} ms", "TASW"[i], int32_t(result),
                                             state->compile_ms[i]);
          result_state = 3;
        }
      }
      state->compile_state.store(result_state, std::memory_order_release);
    });
    return false;
  }
  const int compile = g.compile_state.load(std::memory_order_acquire);
  if (compile == 1) {
    ++g.compiling_frames;
    return false;
  }
  if (g.compile_thread.joinable()) g.compile_thread.join();
  const double waited =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - g.compile_begin).count();
  if (compile != 2) {
    for (VkPipeline& p : g.compiled) {
      if (p) dfn.vkDestroyPipeline(device, p, nullptr);
      p = VK_NULL_HANDLE;
    }
    return refuse(fmt::format("{} (compile thread, {:.1f} s)", g.compile_error, waited));
  }
  g.pass = g.compiled;
  g.compiled = {};
  g.worker = std::make_shared<NdGcWorker>();
  g.worker->thread = std::thread(NdGcWorkerMain, g.worker.get());
  g.objects_ok = true;
  const auto& p = vulkan_device->properties();
  NdLog(fmt::format("gcull ready words T/A/S/W={}/{}/{}/{} compile_ms T/A/S/W={:.0f}/{:.0f}/{:.0f}/{:.0f} "
                    "(ready after {:.1f} s, {} armed frames drawn as today) work_kb={} arena_mb={} (memory {}) "
                    "t_regs_kb={} t_threads={} "
                    "tapes_kb={} timestamps={} (period {:.2f} ns) fp32: rte={} denorm_ftz={} (bits match the PC "
                    "mirror only with RTE and FTZ alike; soundness holds either way)",
                    size[0] / 4, size[1] / 4, size[2] / 4, size[3] / 4, g.compile_ms[0], g.compile_ms[1],
                    g.compile_ms[2], g.compile_ms[3], waited, g.compiling_frames, kNdGcWBytes / 1024,
                    g.arena_bytes >> 20, g.slots[0].arena.host_visible ? "host-visible: no GPU-only type" : "GPU-only",
                    ::quest_nd::kNdGcTRegsBytes / 1024, ::quest_nd::kNdGcTThreads, kNdGcTapeArenaStart / 1024, g.timestamp_ns > 0.0f ? "yes" : "no", g.timestamp_ns,
                    p.shaderRoundingModeRTEFloat32, p.shaderDenormFlushToZeroFloat32));
  return true;
}

// Worker results -> modules; new sets appended to the tape arena (recorder thread, at the latch).
void Gta4NativeGraphicsSystem::NdGcCollect() {
  using namespace ::quest_nd;
  NdGcState& g = *nd_gc_;
  if (!g.worker) return;
  std::vector<NdGcResult> results;
  {
    std::lock_guard<std::mutex> lock(g.worker->mutex);
    results.swap(g.worker->results);
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto log = [&](const std::string& line) {
    if (g.tape_logs >= 400) return;
    ++g.tape_logs;
    NdLog(line);
  };
  for (NdGcResult& r : results) {
    const auto found = g.modules.find(r.hash);
    if (found == g.modules.end()) continue;
    NdGcState::Module& m = found->second;
    m.job = false;
    if (r.passed) continue;  // a miss job whose banks ran an existing path
    if (m.state == NdGcState::Module::kOff) continue;  // turned off meanwhile (O-K / O-KT): stays off
    if (r.refuse != kNdTapeOk || r.path.empty()) {
      log(fmt::format("gcull tape {} hash={:016X} {}refused {}", m.name, r.hash, r.miss ? "new path " : "",
                      r.why.empty() ? NdTapeRefuseName(r.refuse) : r.why));
      if (!r.miss) {
        m.state = NdGcState::Module::kOff;
        m.off_why = kNdGcrTape;
      }
      continue;
    }
    if (m.paths.size() >= kNdGcTapeMaxPaths) continue;
    m.paths.push_back(std::move(r.path));
    std::vector<const NdSliceTape*> ptrs;
    std::vector<NdSliceTape> holders(m.paths.size());
    for (size_t i = 0; i < m.paths.size(); ++i) {
      holders[i].words = m.paths[i];
      ptrs.push_back(&holders[i]);
    }
    m.set = NdTapeSetEncode(ptrs.data(), uint32_t(ptrs.size()));
    for (const auto& path : m.paths) {
      m.need[0] = std::max(m.need[0], path[2] & 0xFFFFu);
      m.need[1] = std::max(m.need[1], path[2] >> 16);
      m.need[2] = std::max(m.need[2], path[3] & 0xFFFFu);
    }
    // Append the set (16-byte aligned); grow the arena by doubling (the old buffer stays until the
    // submissions that read it completed).
    const uint64_t bytes = m.set.size() * 4;
    const uint64_t at = NdGcAlign(g.tapes_used, 16);
    if (at + bytes > g.tapes.size) {
      NdGcBuf grown;
      const uint64_t capacity = std::max<uint64_t>(g.tapes.size * 2, NdGcAlign(at + bytes, 1 << 16));
      if (capacity > 0xFFFFFFFFull || !NdGcCreateBuf(vulkan_device, capacity, grown)) {
        log(fmt::format("gcull tape {} hash={:016X} refused tape arena full", m.name, r.hash));
        m.state = NdGcState::Module::kOff;
        m.off_why = kNdGcrTape;
        m.paths.pop_back();
        continue;
      }
      std::memcpy(grown.map, g.tapes.map, size_t(g.tapes_used));
      g.retired.emplace_back(g.tapes, submission_tracker_ ? submission_tracker_->GetCurrentSubmission() : 0);
      g.tapes = grown;
    }
    std::memcpy(g.tapes.map + at, m.set.data(), size_t(bytes));
    g.tapes_used = at + bytes;
    m.set_offset = uint32_t(at);
    m.state = NdGcState::Module::kReady;
    log(fmt::format("gcull tape {} hash={:016X} ok path={} ({}) ops={} guards={} regs={} lits={} need={}/{}/{} "
                    "set_kb={:.1f}",
                    m.name, r.hash, m.paths.size(), r.miss ? fmt::format("miss eye {}", r.eye) : std::string("first"),
                    r.ops, r.guards, r.regs, r.lits, m.need[0], m.need[1], m.need[2], bytes / 1024.0));
  }
}

// NdLatch, after NdCullLatch: true when this recorded frame records entries.
bool Gta4NativeGraphicsSystem::NdGcLatch() {
  nd_gc_frame_ = false;
  nd_gc_draw_ = nd_gc_ind_ = nullptr;
  uint32_t mode = REXCVAR_GET(gta4_quest_nd_gcull);
  if (!mode && !nd_gc_) [[likely]] return false;
  if (!nd_gc_) nd_gc_ = std::make_shared<NdGcState>();
  NdGcState& g = *nd_gc_;
  g.ind_ready = false;
  NdGcCollect();
  // Safety trip: a pass T of seconds per frame starves the GPU until the headset reboots. Any frame whose D3
  // passes exceed kNdGcTripNs disables gcull for the session.
  if (g.tripped) mode = 0;
  // Retired buffers whose submissions completed.
  {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
    for (size_t i = 0; i < g.retired.size();) {
      if (g.retired[i].second > completed_command_buffer_submission_) {
        ++i;
        continue;
      }
      NdGcFreeBuf(vulkan_device, g.retired[i].first);
      g.retired[i] = g.retired.back();
      g.retired.pop_back();
    }
  }
  if (g.frame_open) {  // the last frame's NdGcSubmitList never ran
    g.frame_open = false;
    ++g.lost;
  }
  // A pre-command buffer handed out whose vkQueueSubmit did not follow (GS returns between them on
  // a failure): no submission advanced past its stamp.
  for (NdGcState::Slot& sl : g.slots)
    if (sl.pending && submission_tracker_ && submission_tracker_->GetCurrentSubmission() <= sl.stamp) {
      sl.pending = false;
      ++g.lost;
    }
  if (mode && nd_cull_frame_) {  // E8 runs: gcull waits (they exclude each other)
    if (!g.e8_excluded) NdLog("gcull waits: gta4_quest_nd_cull_probe (E8) is on");
    g.e8_excluded = true;
    mode = 0;
  } else if (mode) {
    g.e8_excluded = false;
  }
  const uint32_t eyes = std::clamp<uint32_t>(REXCVAR_GET(gta4_quest_nd_gcull_eyes), 1, 3);
  const uint32_t oracle = REXCVAR_GET(gta4_quest_nd_gcull_oracle_period);
  const uint32_t tape_max = std::clamp<uint32_t>(REXCVAR_GET(gta4_quest_nd_gcull_tape_max), 16, 4096);
  // Negative controls: only with the oracle on (they act on oracle entries alone).
  const uint32_t negative = oracle ? (REXCVAR_GET(gta4_quest_nd_gcull_negative) & 3u) : 0u;
  // Pass T on the host / O-T (gta4_quest_nd_gcull_t_host), part of the window key.
  const uint32_t t_host = std::min<uint32_t>(REXCVAR_GET(gta4_quest_nd_gcull_t_host), 2);
  const uint32_t armed =
      mode ? (mode | eyes << 4 | std::min<uint32_t>(oracle, 0xFFFF) << 8 | negative << 24 | t_host << 26) : 0u;
  if (armed != g.armed) {
    if (g.armed && g.window_frames)
      NdLog(fmt::format("gcull avg m={} eyes={}{} over {} frames (per frame): {} | lost={} dropped={} precb={}/{}",
                        g.mode, g.eyes, g.negative ? fmt::format(" NEGATIVE={}", g.negative) : std::string(),
                        g.window_frames, g.window.Text(g.window_frames), g.lost, g.dropped, g.precb_shared,
                        g.precb_own));
    g.window = {};
    g.window_frames = 0;
    g.first_logged = false;
    g.armed = armed;
    if (armed) {
      size_t kept = 0;
      {
        std::lock_guard<std::mutex> lock(g_nd_cull_spirv_mutex);
        kept = g_nd_cull_spirv.size();
      }
      NdLog(fmt::format("gcull armed m={}{} eyes={} oracle_period={}{} t_host={} tape_max={} min_tris={}: G-buffer draws of "
                        "taped eye scopes {}; kept VS modules={}{}",
                        mode, mode == 3 ? " (live is D3: shadow)" : "", eyes, oracle,
                        negative ? fmt::format(" NEGATIVE CONTROL={} (O-K{} must fail)", negative,
                                               negative == 3 ? " and O-KT" : negative == 2 ? "T" : "")
                                 : std::string(),
                        t_host, tape_max, REXCVAR_GET(gta4_quest_nd_gcull_min_tris),
                        mode == 2 ? "drawn per eye with vkCmdDrawIndexedIndirect from the keep-all arena"
                                  : "drawn as today; T/A/S/W in the pre-command buffer, results read back",
                        kept, kept ? "" : " (none: relaunch with --gta4_quest_nd_gcull=1 or --gta4_quest_nd_cull_probe_keep=true)"));
    } else {
      NdLog("gcull off");
    }
  }
  g.mode = mode;
  g.eyes = eyes;
  g.oracle_period = oracle;
  g.negative = negative;
  g.tape_max = tape_max;
  g.min_tris = REXCVAR_GET(gta4_quest_nd_gcull_min_tris);
  if (!mode) return false;
  if (REXCVAR_GET(gta4_quest_debug_index_cap)) return false;  // the cap changes the counts
  if (!NdGcObjects()) return false;
  const uint32_t slot = active_frame_slot_;
  if (slot >= 2) return false;
  NdGcState::Slot& sl = g.slots[slot];
  if (sl.pending) {  // NdOnSlotCompleted did not see this slot's previous results
    sl.pending = false;
    ++g.lost;
  }
  ++g.frame;
  sl.entries = sl.chunks = sl.eye_pairs = 0;
  sl.arena_used = 0;
  sl.full = sl.timed = sl.dbg_bound = false;
  sl.meta.clear();
  sl.oracles.clear();
  sl.frame = {};
  sl.oracle_frame = false;
  sl.negative = negative;
  sl.t_host = t_host;
  sl.ot.clear();
  if (oracle && ++g.oracle_counter >= oracle) {
    g.oracle_counter = 0;
    sl.oracle_frame = true;
    g.oracle_rot = (g.oracle_rot + 61) % kNdGcOracleStride;
    if (!sl.dbg.buffer) {
      auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
      if (!NdGcCreateBuf(vulkan_provider->vulkan_device(), kNdGcDbgBytes, sl.dbg)) sl.dbg = NdGcBuf{};
    }
  }
  g.live_excluded = mode == 2 && nd_af_live_frame_;
  g.sources.clear();
  g.frame_open = true;
  g.frame_slot = slot;
  g.into = VK_NULL_HANDLE;
  if (nd_og_frame_) ++sl.frame.og_frames;  // (NdOgLatch runs before this latch)
  nd_gc_frame_ = true;
  return true;
}

void Gta4NativeGraphicsSystem::NdGcEndFrame() {
  nd_gc_draw_ = nd_gc_ind_ = nullptr;
  nd_gc_frame_ = false;
  if (nd_gc_) nd_gc_->ind_ready = false;
}

// NdBeforeDraw (gcull frames, after the R7 / E9 / E8 probes chose): admission by the command alone.
void Gta4NativeGraphicsSystem::NdGcBeforeDraw(const NativeCommand& command, const NativeRenderingTarget& target) {
  nd_gc_draw_ = nd_gc_ind_ = nullptr;
  if (!nd_gc_ || !nd_) return;
  NdGcState& g = *nd_gc_;
  g.ind_ready = false;
  NdGcState::Counters& f = g.slots[g.frame_slot].frame;
  if (NdClassifyDraw(command, target) != kNdClassGbuf) return;
  ++f.gbuf;
  const auto refuse = [&](uint8_t why) { ++f.refused[why]; };
  if (command.type != CommandType::kDrawIndexedPrimitive || !command.pipeline_state || !command.index_buffer ||
      !command.shader_state || command.bytes.size() < sizeof(DrawIndexedPrimitiveCommand))
    return refuse(kNdGcrNotIndexed);
  if (command.temporal_scene_binding || command.temporal_instance || target.temporal_shader || command.fire_trace ||
      command.bulb_trace || command.phone_trace || command.tv_trace)
    return refuse(kNdGcrTemporal);
  if (nd_r7_draw_ == &command || nd_e9_skip_ == &command || nd_e9_head_ == &command || nd_cull_draw_ == &command)
    return refuse(kNdGcrConflict);
  DrawIndexedPrimitiveCommand draw{};
  std::memcpy(&draw, command.bytes.data(), sizeof(draw));
  if (draw.primitive_type != uint32_t(xenos::PrimitiveType::kTriangleList) &&
      draw.primitive_type != uint32_t(xenos::PrimitiveType::kQuadList) &&
      draw.primitive_type != uint32_t(xenos::PrimitiveType::kTriangleFan))
    return refuse(kNdGcrNotList);
  if (draw.primitive_type == uint32_t(xenos::PrimitiveType::kTriangleFan) && draw.primitive_restart_enabled)
    return refuse(kNdGcrNotList);
  const NativeShader* vs = command.pipeline_state->vertex_shader_resource;
  if (!vs || vs->override_entry || vs->late_module || vs->uses_vertex_index) return refuse(kNdGcrVs);
  const NativeShader* ps = command.pipeline_state->pixel_shader_resource;
  if (ps && ((ps->nd_builtins & kNdBuiltinPrimitiveId) || ps->override_entry)) return refuse(kNdGcrPs);
  const NativeFixedFunctionState& x = command.fixed_function_state;
  if (x.polygon_mode != uint32_t(NativePolygonMode::kFill)) return refuse(kNdGcrPolygon);
  if (!DecodeNativeCullRasterState(x.cull_mode).valid()) return refuse(kNdGcrCull);
  ++f.tried;
  nd_gc_draw_ = &command;
}

// RecordIndexedPrimitive, right after the draw's index buffer is bound (the E8 site): the entry.
// Mode 2: binds the arena in place of the draw's own buffer for NdGcDraw.
void Gta4NativeGraphicsSystem::NdGcRecord(VkCommandBuffer command_buffer, const NativeCommand& command,
                                          const NativeRenderingTarget& target, const uint8_t* index_bytes,
                                          uint32_t index_count, uint32_t first_index, int32_t base_vertex,
                                          VkBuffer index_buffer, VkDeviceSize index_offset, VkIndexType index_type,
                                          const bool* required_streams) {
  using namespace ::quest_nd;
  nd_gc_draw_ = nullptr;  // one decision per NdBeforeDraw: a re-record of the command is not an entry
  if (!nd_gc_ || !nd_gc_frame_) return;
  NdGcState& g = *nd_gc_;
  NdGcState::Slot& sl = g.slots[g.frame_slot];
  NdGcState::Counters& f = sl.frame;
  const auto begin = std::chrono::steady_clock::now();
  const auto elapsed = [&] {
    f.cpu_ns += uint64_t(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - begin).count());
  };
  const auto refuse = [&](uint8_t why) {
    ++f.refused[why];
    elapsed();
  };
  if (indexed_merge_count_override_) return refuse(kNdGcrMerged);
  if (!index_bytes || index_count < 3 || index_count % 3) return refuse(kNdGcrNotList);
  const uint32_t tris = index_count / 3;
  if (tris < g.min_tris) return refuse(kNdGcrMinTris);
  if (sl.full) return refuse(kNdGcrFull);
  VkRect2D windows[2] = {};
  float blocks[2][kNdGcEyeFloats] = {};
  const uint32_t info = quest_stereo::NdEyeDrawInfo(command_buffer, &windows[0], &windows[1], blocks[0], blocks[1]);
  if (!(info & 1)) return refuse(kNdGcrNotTaped);
  const auto& viewport_bits = native_draw_state_cache_.last_viewport();
  const auto& scissor_rect = native_draw_state_cache_.last_scissor();
  if (!viewport_bits || !scissor_rect) return refuse(kNdGcrState);
  const NativePipelineState& state = *command.pipeline_state;
  const NativeShader* vs = state.vertex_shader_resource;
  const uint64_t code_hash = vs->module_code_hashes[0];

  // Banks: the pushed addresses (ring bytes the host wrote for this submission).
  uint64_t layout_identity = 0;
  std::array<uint64_t, 3> addresses{};
  if (!native_draw_state_cache_.last_push(layout_identity, addresses)) return refuse(kNdGcrBank);
  const auto ring = [&](uint64_t address, uint32_t bytes) -> const uint8_t* {
    const NativeUploadBuffer* buffers[2] = {
        &worker_constant_ring_,
        active_frame_slot_ < frame_constant_arenas_.size() ? &frame_constant_arenas_[active_frame_slot_].storage
                                                           : nullptr};
    for (const NativeUploadBuffer* b : buffers) {
      if (b && b->buffer && b->mapping && b->device_address && address >= b->device_address &&
          address - b->device_address <= b->capacity && bytes <= b->capacity - (address - b->device_address))
        return b->mapping + (address - b->device_address);
    }
    return nullptr;
  };
  const uint32_t vs_bytes = REXCVAR_GET(gta4_native_partial_constant_upload)
                                ? NativeConstantUploadPrefix(vs, kVertexConstantsSize)
                                : kVertexConstantsSize;
  const uint32_t shared_bytes = uint32_t(sizeof(NativeSharedConstants));
  const uint8_t* vs_host = ring(addresses[0], vs_bytes);
  const uint8_t* shared_host = ring(addresses[2], shared_bytes);
  if (!vs_host || !shared_host || vs_bytes > 0xFFFF || shared_bytes > 0xFFFF || (addresses[0] & 3) ||
      (addresses[2] & 3))
    return refuse(kNdGcrBank);

  // The module's tape.
  auto [module_it, inserted] = g.modules.try_emplace(code_hash);
  NdGcState::Module& m = module_it->second;
  const auto enqueue = [&](std::vector<uint32_t> set) {
    std::shared_ptr<const std::vector<uint32_t>> words;
    {
      std::lock_guard<std::mutex> lock(g_nd_cull_spirv_mutex);
      if (auto found = g_nd_cull_spirv.find(code_hash); found != g_nd_cull_spirv.end()) words = found->second;
    }
    if (!words) return false;
    NdGcJob job;
    job.hash = code_hash;
    job.spirv = std::move(words);
    job.vs.assign(vs_host, vs_host + vs_bytes);
    job.shared.assign(shared_host, shared_host + shared_bytes);
    std::memcpy(job.eye, blocks, sizeof(job.eye));
    job.max_ops = g.tape_max;
    job.set = std::move(set);
    {
      std::lock_guard<std::mutex> lock(g.worker->mutex);
      g.worker->jobs.push_back(std::move(job));
    }
    g.worker->wake.notify_one();
    m.job = true;
    return true;
  };
  if (inserted) {
    m.name = std::string(NdShortName(vs->filename));
    if (!enqueue({})) {
      m.state = NdGcState::Module::kOff;
      m.off_why = kNdGcrNoSpirv;
    }
  }
  if (m.state == NdGcState::Module::kOff) return refuse(m.off_why);
  if (m.state == NdGcState::Module::kWait) return refuse(kNdGcrTapeWait);
  if (m.want_miss && !m.job && m.paths.size() < kNdGcTapeMaxPaths && m.tries < kNdGcMissTries &&
      g.frame - m.last_try >= kNdGcMissPeriod) {
    m.want_miss = false;
    ++m.tries;
    m.last_try = g.frame;
    enqueue(m.set);
  }
  if (m.need[0] > vs_bytes || m.need[1] > 0 || m.need[2] > shared_bytes) return refuse(kNdGcrBank);

  // Position: a float32 element at Location 0 of a bound stream.
  const NativeVertexDeclaration* declaration = state.vertex_declaration_resource.get();
  const VertexElement* position = nullptr;
  if (declaration)
    for (const VertexElement& element : declaration->elements)
      if (ConvertVertexUsageToLocation(element.usage, element.usage_index) == 0) {
        position = &element;
        break;
      }
  const uint32_t components = position ? GetFloat32VertexElementComponentCount(position->type) : 0;
  if (!components || components > 4 || position->stream >= kVertexStreamCount ||
      !required_streams[position->stream] || !command.vertex_buffers[position->stream] ||
      !state.vertex_streams[position->stream].stride)
    return refuse(kNdGcrPosition);
  const auto& stream = state.vertex_streams[position->stream];
  const uint32_t stride = stream.stride;
  if (stride % 4 || position->offset % 4) return refuse(kNdGcrAlign);
  const auto source = [&](uint64_t identity) -> const NdGcState::Source& {
    auto [it, fresh] = g.sources.try_emplace(identity);
    NdGcState::Source& out = it->second;
    if (!fresh) return out;
    for (const auto& [id, block] : persistent_buffer_blocks_) {
      if (NativeVulkanHandleIdentity(block.buffer) != identity) continue;
      out = {block.device_address, block.capacity, block.mapping != nullptr, block.device_address != 0};
      return out;
    }
    const auto upload = [&](const NativeUploadBuffer& buffer) {
      if (!buffer.buffer || NativeVulkanHandleIdentity(buffer.buffer) != identity) return false;
      out = {buffer.device_address, buffer.capacity, buffer.mapping != nullptr, buffer.device_address != 0};
      return true;
    };
    if (upload(upload_buffer_)) return out;
    for (const NativeUploadBuffer& overflow : overflow_upload_buffers_)
      if (upload(overflow)) return out;
    return out;
  };
  const auto& bound = native_draw_state_cache_.last_vertex_buffer(position->stream);
  if (!bound || (*bound)[0] != NativeVulkanHandleIdentity(command_buffer)) return refuse(kNdGcrVb);
  const NdGcState::Source vsrc = source((*bound)[1]);
  if (!vsrc.known) return refuse(kNdGcrVb);
  if (!vsrc.mapped) return refuse(kNdGcrSrcLate);
  const uint64_t pos0 = (*bound)[2] + position->offset;  // vertex 0's position in the buffer
  if (pos0 % 4) return refuse(kNdGcrAlign);
  const std::vector<uint8_t>& payload = command.vertex_buffers[position->stream]->payload;
  const int64_t room = std::min<int64_t>(
      int64_t(payload.size()) - int64_t(stream.offset) - int64_t(position->offset) - int64_t(components) * 4,
      int64_t(vsrc.size) - int64_t(pos0) - int64_t(components) * 4);
  if (room < 0) return refuse(kNdGcrRange);
  const uint32_t vtx_limit = uint32_t(std::min<uint64_t>(uint64_t(room) / stride + 1, 0x7FFFFFFFull));
  const bool index32 = index_type == VK_INDEX_TYPE_UINT32;
  const uint64_t elem = index32 ? 4 : 2;
  const NdGcState::Source isrc = source(NativeVulkanHandleIdentity(index_buffer));
  if (!isrc.known) return refuse(kNdGcrIb);
  if (!isrc.mapped) return refuse(kNdGcrSrcLate);
  const uint64_t ib_off = uint64_t(index_offset) + uint64_t(first_index) * elem;
  if (ib_off % elem) return refuse(kNdGcrAlign);
  if (NdGcAlign(ib_off + uint64_t(index_count) * elem, 4) > isrc.size) return refuse(kNdGcrRange);

  // Views (fp32-exact).
  NdCullView view[2];
  NdCullViews(*viewport_bits, *scissor_rect, info, windows, command.fixed_function_state, target, view);
  NdGcViewF gv[2];
  if (!NdGcViewExact(view[0], &gv[0]) || !NdGcViewExact(view[1], &gv[1])) return refuse(kNdGcrViewInexact);

  // Capacity: entry, chunks, arena (L region + R region, both on 32-bit words), eye pair.
  const uint32_t chunks = NdGcChunks(tris);
  const uint64_t units = uint64_t(NdGcRightRegion(tris, index32)) + (index32 ? 3ull * tris : NdGcAlign(3ull * tris, 2));
  const uint64_t arena_at = NdGcAlign(sl.arena_used, 4);
  const bool new_pair = !sl.eye_pairs || std::memcmp(sl.last_eye, blocks, sizeof(blocks)) != 0;
  if (sl.entries >= kNdGcMaxEntries || sl.chunks + chunks > kNdGcMaxChunks || arena_at + units * elem > g.arena_bytes ||
      (new_pair && sl.eye_pairs >= kNdGcMaxEyePairs)) {
    sl.full = true;
    return refuse(kNdGcrFull);
  }
  if (new_pair) {
    std::memcpy(sl.work.map + kNdGcWEyes + uint64_t(sl.eye_pairs) * 224, blocks, 224);
    std::memcpy(sl.last_eye, blocks, sizeof(blocks));
    ++sl.eye_pairs;
  }
  const uint32_t index = sl.entries;
  NdGcEntry e{};
  e.ib = isrc.address + ib_off;
  e.vb = vsrc.address + pos0;
  e.bank[0] = addresses[0];
  e.bank[1] = 0;
  e.bank[2] = addresses[2];
  e.tri_count = tris;
  const bool keep_all = g.mode == 2 && !g.live_excluded;
  e.flags = (index32 ? kNdGcFlagIndex32 : 0u) | ((g.eyes & 1) ? kNdGcFlagEyeL : 0u) |
            ((g.eyes & 2) ? kNdGcFlagEyeR : 0u) | uint32_t(gv[0].z_mode) << kNdGcFlagZShift |
            uint32_t(gv[0].cull) << kNdGcFlagCullShift | (gv[0].front_ccw ? kNdGcFlagFrontCcw : 0u) |
            (gv[0].single_sample ? kNdGcFlagSingleSample : 0u) | components << kNdGcFlagCompShift |
            (keep_all ? kNdGcFlagKeepAll : 0u);
  e.base_vertex = base_vertex;
  e.vtx_limit = vtx_limit;
  e.stride = stride;
  e.out_base = uint32_t(arena_at / elem);
  e.chunk_base = sl.chunks;
  e.args_index = index;
  e.eye_pair = sl.eye_pairs - 1;
  e.tape_offset = m.set_offset;
  e.bank_size01 = vs_bytes;
  e.bank_size2 = shared_bytes;
  e.first_instance = 0;  // drawIndirectFirstInstance is not enabled
  e.hx = gv[0].hx;
  e.ox = gv[0].ox;
  e.hy = gv[0].hy;
  e.oy = gv[0].oy;
  for (int eye = 0; eye < 2; ++eye) {
    e.rect[eye][0] = gv[eye].x0 | gv[eye].x1 << 16;
    e.rect[eye][1] = gv[eye].y0 | gv[eye].y1 << 16;
  }
  e.key = index;
  // The O-K / O-KT pick (shadow entries only: a keep-all entry is drawn from the arena).
  const bool oracle_pick = sl.oracle_frame && !keep_all && sl.oracles.size() < kNdGcOraclePerFrame &&
                           (index + g.oracle_rot) % kNdGcOracleStride == 0;
  const uint32_t true_flags = e.flags;
  if (oracle_pick && (sl.negative & 1u)) {
    // Negative control: pass A gets a deliberately wrong rule for this entry -- the front face
    // flipped, and back-face culling where the draw culls nothing -- while the CPU reasons keep the
    // true state: every visible front-facing triangle must come back as an O-K violation. Shadow
    // only (the draw is drawn as today; nothing reads this entry's args or arena region).
    e.flags = NdGcNegativeFlags(e.flags);
  }
  std::memcpy(sl.work.map + kNdGcWEntries + uint64_t(index) * sizeof(NdGcEntry), &e, sizeof(e));
  sl.meta.push_back({code_hash, tris, true_flags});
  // Pass T's words. GPU T (t_host 0 / 2): both status words ~0 for EVERY entry (T writes
  // 0..kNdGcTapeMaxPaths): a word still ~0 at the read-back is T writing nothing (t_nowrite), never a
  // stale word of an earlier frame counted as no_path / path2+ (status 1 was never read in any
  // window, no_path + path2+ = 2 x entries, path2+ grew with the oracle rotation and stayed with the
  // oracle off). Host T (t_host 1): the fp32 mirror of pass T on the bytes the GPU reads (the ring
  // banks, this entry's eye blocks, the module's set as appended to the tape arena) writes status and
  // transform here; T is not dispatched. O-T (t_host 2): the mirror's result for a few entries, kept
  // for the read-back comparison.
  {
    uint32_t status[2] = {~0u, ~0u};
    const bool ot_pick = sl.t_host == 2 && sl.ot.size() < kNdGcOtPerFrame &&
                         (uint64_t(index) + g.frame) % kNdGcOtStride == 0;
    if (sl.t_host == 1 || ot_pick) {
      NdGcState::Slot::OtSample sample;
      sample.entry = index;
      sample.hash = code_hash;
      for (int eye = 0; eye < 2; ++eye) {
        NdTapeFloatSrc src;
        src.bank[0] = vs_host;
        src.size[0] = vs_bytes;
        src.bank[2] = shared_host;
        src.size[2] = shared_bytes;
        src.eye = blocks[eye];
        sample.status[eye] = NdTapeSetRunFloat(m.set.data(), uint32_t(m.set.size()), src, &sample.x[eye]);
        ++f.t_host;
      }
      if (sl.t_host == 1) {
        status[0] = sample.status[0];
        status[1] = sample.status[1];
        for (int eye = 0; eye < 2; ++eye)
          std::memcpy(sl.work.map + kNdGcWXforms + (uint64_t(index) * 2 + eye) * sizeof(NdGcXform), &sample.x[eye],
                      sizeof(NdGcXform));
      } else {
        sl.ot.push_back(sample);
      }
    }
    std::memcpy(sl.work.map + kNdGcWStatus + uint64_t(index) * 8, status, 8);
  }
  if (oracle_pick) {
    // Fail-closed sentinels: the read-back of an oracle entry must come from THIS frame's passes.
    // Status ~0 (above, every entry; host T writes it itself), chunk keep masks 0 (= everything
    // culled: stale or unwritten masks would read as violations) and offsets ~0 (S writes offsets
    // inside the region). NdGcOnSlotCompleted counts an entry whose sentinels survived as `unrun`.
    NdGcChunk poison{};
    poison.off[0] = poison.off[1] = ~0u;
    for (uint32_t c = 0; c < chunks; ++c)
      std::memcpy(sl.work.map + kNdGcWChunks + uint64_t(e.chunk_base + c) * sizeof(NdGcChunk), &poison,
                  sizeof(poison));
  }
  sl.entries = index + 1;
  sl.chunks += chunks;
  sl.arena_used = arena_at + units * elem;
  ++f.entries;
  if (nd_og_frame_) ++f.og_entries;  // coverage of the O-G identity check (d3_run og)
  f.tris += tris;
  f.chunks += chunks;
  f.arena = sl.arena_used;

  // D3 (mode 2): the arena as this draw's index buffer; args prefilled with empty draws (a frame
  // whose passes never run draws nothing for them rather than garbage).
  if (keep_all) {
    NdGcArgs empty{};
    std::memcpy(sl.work.map + kNdGcWArgs + uint64_t(index) * sizeof(NdGcArgs), &empty, sizeof(empty));
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    vulkan_provider->vulkan_device()->functions().vkCmdBindIndexBuffer(command_buffer, sl.arena.buffer, 0, index_type);
    g.ind_ready = true;
    g.ind_expect = index_count;
    g.ind_offset = kNdGcWArgs + uint64_t(index) * sizeof(NdGcArgs);
    g.own_buffer = index_buffer;
    g.own_offset = index_offset;
    g.own_type = index_type;
    nd_gc_ind_ = &command;
  }
  elapsed();

  // O-K / O-KT sample (shadow only): E8's CPU reasons on the same bytes, the slice rows, positions.
  if (!oracle_pick) return;
  const auto oracle_begin = std::chrono::steady_clock::now();
  const auto oracle_elapsed = [&] {
    f.oracle_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::steady_clock::now() - oracle_begin).count());
  };
  auto& slice_ptr = g.oracle_slices[code_hash];
  if (!slice_ptr) {
    std::shared_ptr<const std::vector<uint32_t>> words;
    {
      std::lock_guard<std::mutex> lock(g_nd_cull_spirv_mutex);
      if (auto found = g_nd_cull_spirv.find(code_hash); found != g_nd_cull_spirv.end()) words = found->second;
    }
    slice_ptr = std::make_unique<NdVsSlice>();
    if (words) slice_ptr->Build(words->data(), words->size());
  }
  NdVsSlice& slice = *slice_ptr;
  NdGcState::Oracle o;
  o.entry = index;
  o.tris = tris;
  o.chunk_base = e.chunk_base;
  o.flags = true_flags;
  o.hash = code_hash;
  bool ok = slice.refuse() == NdVsSlice::kOk;
  NdSliceBanks banks;
  banks.bank[0] = vs_host;
  banks.bank_size[0] = vs_bytes;
  banks.bank[2] = shared_host;
  banks.bank_size[2] = shared_bytes;
  for (int eye = 0; eye < 2 && ok; ++eye) {
    banks.eye_block = blocks[eye];
    uint8_t why = 0;
    ok = slice.Evaluate(banks, o.aff[eye], &why);
  }
  const auto index_at = [&](uint32_t i) -> uint32_t {
    if (index32) {
      uint32_t v;
      std::memcpy(&v, index_bytes + size_t(i) * 4, 4);
      return v;
    }
    uint16_t v;
    std::memcpy(&v, index_bytes + size_t(i) * 2, 2);
    return v;
  };
  uint32_t lo = UINT32_MAX, hi = 0;
  if (ok)
    for (uint32_t i = 0; i < index_count; ++i) {
      const uint32_t v = index_at(i);
      lo = std::min(lo, v);
      hi = std::max(hi, v);
    }
  if (!ok || hi - lo >= kNdGcMaxSpan) {
    ++f.ok_skip;
    oracle_elapsed();
    return;
  }
  const uint32_t span = hi - lo + 1;
  for (int eye = 0; eye < 2; ++eye)
    if (g.vtx[eye].size() < span) g.vtx[eye].resize(span);
  if (g.stamp.size() < span) g.stamp.assign(span, 0);
  if (++g.stamp_serial == 0) {
    std::fill(g.stamp.begin(), g.stamp.end(), 0);
    g.stamp_serial = 1;
  }
  const auto vertex = [&](uint32_t vi) {
    const uint32_t slot = vi - lo;
    if (g.stamp[slot] == g.stamp_serial) return slot;
    g.stamp[slot] = g.stamp_serial;
    double p[4] = {0.0, 0.0, 0.0, 1.0};
    float pf[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    bool known = true;
    const int64_t at = int64_t(stream.offset) + (int64_t(vi) + int64_t(base_vertex)) * int64_t(stride) +
                       int64_t(position->offset);
    if (at < 0 || uint64_t(at) + uint64_t(components) * 4 > payload.size()) {
      known = false;
    } else {
      for (uint32_t k = 0; k < components; ++k) {
        const float value = NdCullGuestFloat(payload.data() + at + k * 4);
        known &= std::isfinite(value);
        pf[k] = value;
        p[k] = value;
      }
    }
    for (int eye = 0; eye < 2; ++eye) NdCullClipVertex(o.aff[eye], p, known, g.vtx[eye][slot]);
    // O-KT samples: vertices the GPU knows too (index + base_vertex < vtx_limit).
    const int64_t gi = int64_t(vi) + int64_t(base_vertex);
    if (known && gi >= 0 && gi < int64_t(vtx_limit) && o.samples.size() < kNdGcOracleVertices)
      o.samples.push_back({pf[0], pf[1], pf[2], pf[3]});
    return slot;
  };
  for (int eye = 0; eye < 2; ++eye) o.reasons[eye].resize(tris);
  for (uint32_t t = 0; t < tris; ++t) {
    const uint32_t s0 = vertex(index_at(t * 3)), s1 = vertex(index_at(t * 3 + 1)), s2 = vertex(index_at(t * 3 + 2));
    for (int eye = 0; eye < 2; ++eye) {
      const NdClipVertex* tri[3] = {&g.vtx[eye][s0], &g.vtx[eye][s1], &g.vtx[eye][s2]};
      o.reasons[eye][t] = NdCullTriangle(view[eye], tri);
    }
  }
  sl.oracles.push_back(std::move(o));
  oracle_elapsed();
}

// RecordIndexedPrimitive, in place of its vkCmdDrawIndexed (mode 2): each eye's indirect draw of the
// entry NdGcRecord prepared. False: the draw goes as today (its own buffer rebound).
bool Gta4NativeGraphicsSystem::NdGcDraw(VkCommandBuffer command_buffer, uint32_t index_count) {
  nd_gc_ind_ = nullptr;
  if (!nd_gc_ || !nd_gc_->ind_ready) return false;
  NdGcState& g = *nd_gc_;
  g.ind_ready = false;
  NdGcState::Slot& sl = g.slots[g.frame_slot];
  if (index_count == g.ind_expect &&
      quest_stereo::NdDrawIndexedIndirectEyes(command_buffer, sl.work.buffer, g.ind_offset,
                                              g.ind_offset + sizeof(::quest_nd::NdGcDrawArgs))) {
    ++sl.frame.indirect;
    return true;
  }
  ++sl.frame.indirect_fallback;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  vulkan_provider->vulkan_device()->functions().vkCmdBindIndexBuffer(command_buffer, g.own_buffer, g.own_offset,
                                                                    g.own_type);
  return false;
}

// T / A / S / W into `cb` (a pre-command buffer of this submission, before the frame's own).
bool Gta4NativeGraphicsSystem::NdGcRecordPasses(VkCommandBuffer cb) {
  using namespace ::quest_nd;
  NdGcState& g = *nd_gc_;
  NdGcState::Slot& sl = g.slots[g.frame_slot];
  if (!g.objects_ok || !sl.entries) return false;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  NdGcSyncBuf(vulkan_device, sl.work, true);
  NdGcSyncBuf(vulkan_device, g.tapes, true);
  const auto barrier = [&](VkPipelineStageFlags src_stage, VkAccessFlags src, VkPipelineStageFlags dst_stage,
                           VkAccessFlags dst) {
    VkMemoryBarrier mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    mb.srcAccessMask = src;
    mb.dstAccessMask = dst;
    dfn.vkCmdPipelineBarrier(cb, src_stage, dst_stage, 0, 1, &mb, 0, nullptr, 0, nullptr);
  };
  // Persistent blocks written by copies of earlier submissions; the A-full blocks before us.
  barrier(VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
          VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
          VK_ACCESS_SHADER_READ_BIT);
  // Pass time: from the end of every earlier compute (A-full's block build in a shared pre-command
  // buffer) to the end of W. An upper bound: earlier work of the queue may still overlap. one more
  // timestamp after each pass (T / A / S / W split; BOTTOM_OF_PIPE = the dispatch finished).
  sl.timed = sl.queries != VK_NULL_HANDLE;
  if (sl.timed) {
    dfn.vkCmdResetQueryPool(cb, sl.queries, 0, kNdGcQueries);
    dfn.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, sl.queries, 0);
  }
  NdGcPush push{};
  push.entries = sl.work.address + kNdGcWEntries;
  push.tapes = g.tapes.address;
  push.eyes = sl.work.address + kNdGcWEyes;
  push.xforms = sl.work.address + kNdGcWXforms;
  push.status = sl.work.address + kNdGcWStatus;
  push.chunks = sl.work.address + kNdGcWChunks;
  push.args = sl.work.address + kNdGcWArgs;
  push.arena = sl.arena.address;
  sl.dbg_bound = sl.oracle_frame && !sl.oracles.empty() && sl.dbg.buffer;
  push.dbg = sl.dbg_bound ? sl.dbg.address : 0;
  push.entry_count = sl.entries;
  push.chunk_count = sl.chunks;
  push.tregs = sl.tregs.address;
  // Pass T runs as persistent threads over the 2 * entries work items: at most
  // kNdGcTThreads (its register file holds that many slots; the shader also clamps).
  const uint32_t groups[4] = {std::min<uint32_t>((2 * sl.entries + 63) / 64, kNdGcTThreads / 64), sl.chunks,
                              sl.entries, sl.chunks};
  bool pushed = false;
  for (int i = 0; i < 4; ++i) {
    // Host T (t_host 1) wrote status + transforms with the entries: no T dispatch (its
    // timestamp interval is then ~0).
    if (i > 0 || sl.t_host != 1) {
      dfn.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g.pass[i]);
      if (!pushed) dfn.vkCmdPushConstants(cb, g.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
      pushed = true;
      dfn.vkCmdDispatch(cb, std::max<uint32_t>(groups[i], 1), 1, 1);
    }
    if (sl.timed) dfn.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, sl.queries, uint32_t(i + 1));
    if (i < 3)
      barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
              VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
  }
  barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
          VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_HOST_BIT,
          VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_HOST_READ_BIT);
  return true;
}

// NdAfBlockSubmitList, before it ends A-full's pre-command buffer: the passes go into it.
void Gta4NativeGraphicsSystem::NdGcRecordInto(VkCommandBuffer pre_command_buffer) {
  if (!nd_gc_) [[likely]] return;
  NdGcState& g = *nd_gc_;
  g.into = VK_NULL_HANDLE;
  if (!g.frame_open || !g.slots[g.frame_slot].entries) return;
  if (NdGcRecordPasses(pre_command_buffer)) g.into = pre_command_buffer;
}

// The frame's vkQueueSubmit (GS, around NdAfBlockSubmitList): A-full's list when its pre-command
// buffer carries the passes, else {our pre-command buffer, frame} (or the list unchanged).
std::array<VkCommandBuffer, 2> Gta4NativeGraphicsSystem::NdGcSubmitList(std::array<VkCommandBuffer, 2> list) {
  if (!nd_gc_) [[likely]] return list;
  NdGcState& g = *nd_gc_;
  if (!g.frame_open) return list;
  g.frame_open = false;
  NdGcState::Slot& sl = g.slots[g.frame_slot];
  const VkCommandBuffer into = g.into;
  g.into = VK_NULL_HANDLE;
  const auto finish_without_gpu = [&] {  // the frame's record counters still count
    g.window.Add(sl.frame);
    ++g.window_frames;
    sl.frame = {};
    return list;
  };
  if (!sl.entries) return finish_without_gpu();
  const uint64_t stamp = submission_tracker_ ? submission_tracker_->GetCurrentSubmission() : 0;
  if (into && list[1] && list[0] == into) {
    sl.pending = true;
    sl.stamp = stamp;
    ++g.precb_shared;
    return list;
  }
  const auto drop = [&](const char* why) {
    static uint32_t logged = 0;
    if (logged++ < 8) NdLog(fmt::format("gcull pre-command buffer failed: {} (frame not run)", why));
    ++g.dropped;
    return finish_without_gpu();
  };
  if (list[1]) return drop("A-full's pre-command buffer went out without the passes");
  const uint32_t slot = g.frame_slot;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  // Our own pool per slot (never the slot's command_pool_: nd_af_block.inc header). Re-recorded with
  // an implicit reset: the slot's previous submission completed before the slot was recorded again.
  if (!sl.pool) {
    VkCommandPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex = vulkan_device->queue_family_native_offscreen();
    if (dfn.vkCreateCommandPool(device, &pool_info, nullptr, &sl.pool) != VK_SUCCESS) {
      sl.pool = VK_NULL_HANDLE;
      return drop("pool");
    }
    sl.cb = VK_NULL_HANDLE;
  }
  if (!sl.cb) {
    VkCommandBufferAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate.commandPool = sl.pool;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    if (dfn.vkAllocateCommandBuffers(device, &allocate, &sl.cb) != VK_SUCCESS) {
      sl.cb = VK_NULL_HANDLE;
      return drop("allocate");
    }
  }
  (void)slot;
  VkCommandBufferBeginInfo begin{};
  begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (dfn.vkBeginCommandBuffer(sl.cb, &begin) != VK_SUCCESS) return drop("begin");
  const bool recorded = NdGcRecordPasses(sl.cb);
  if (dfn.vkEndCommandBuffer(sl.cb) != VK_SUCCESS || !recorded) return drop("end");
  sl.pending = true;
  sl.stamp = stamp;
  ++g.precb_own;
  return {sl.cb, list[0]};
}

// NdOnSlotCompleted (after the slot's fence): the slot's results -> counters, O-K, O-KT, misses.
void Gta4NativeGraphicsSystem::NdGcOnSlotCompleted(uint32_t slot) {
  using namespace ::quest_nd;
  if (!nd_gc_ || slot >= 2) [[likely]] return;
  NdGcState& g = *nd_gc_;
  NdGcState::Slot& sl = g.slots[slot];
  if (!sl.pending || completed_command_buffer_submission_ < sl.stamp) return;
  sl.pending = false;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  NdGcSyncBuf(vulkan_device, sl.work, false);
  if (sl.dbg_bound) NdGcSyncBuf(vulkan_device, sl.dbg, false);
  NdGcState::Counters& f = sl.frame;
  const uint8_t* w = sl.work.map;
  // the pattern of pass T's writes this frame (thread id = 2 * entry + eye, 64 per workgroup):
  // written / left at the sentinel, the first unwritten and the last written thread, and how many
  // of the first workgroup's threads wrote -- "only the first workgroup(s) write" and "every
  // thread fails" read differently. GPU T only (t_host 1 writes on the host).
  uint32_t map_written = 0, map_nowrite = 0, map_first_nowrite = UINT32_MAX, map_last_written = UINT32_MAX,
           map_wg0_written = 0;
  for (uint32_t i = 0; i < sl.entries && i < sl.meta.size(); ++i) {
    NdGcArgs args;
    std::memcpy(&args, w + kNdGcWArgs + uint64_t(i) * sizeof(NdGcArgs), sizeof(args));
    uint32_t status[2];
    std::memcpy(status, w + kNdGcWStatus + uint64_t(i) * 8, 8);
    bool miss = false;
    for (int eye = 0; eye < 2; ++eye) {
      f.kept[eye] += args.eye[eye].index_count / 3;
      f.draw_out[eye] += args.eye[eye].index_count == 0;
      const uint32_t thread = 2 * i + uint32_t(eye);
      if (status[eye] > kNdGcTapeMaxPaths) {
        ++map_nowrite;
        map_first_nowrite = std::min(map_first_nowrite, thread);
      } else {
        ++map_written;
        map_last_written = thread;
        map_wg0_written += thread < 64;
      }
      if (status[eye] > kNdGcTapeMaxPaths) {  // Still the sentinel: T wrote nothing
        ++f.t_nowrite[eye];
        if (g.nowrite_logs < 8) {
          ++g.nowrite_logs;
          const auto mod = g.modules.find(sl.meta[i].hash);
          NdLog(fmt::format("gcull T NOWRITE {} hash={:016X} entry={}/{} eye={} status={:X} t_host={}: pass T left "
                            "the sentinel (the dispatch did not run or its stores were lost)",
                            mod != g.modules.end() ? mod->second.name : std::string("?"), sl.meta[i].hash, i,
                            sl.entries, eye ? 'R' : 'L', status[eye], sl.t_host));
        }
      } else if (!status[eye]) {
        ++f.no_path[eye];
        miss = true;
      } else if (status[eye] == 1) {
        ++f.path1;
      } else {
        ++f.path2;
      }
    }
    if (miss)
      if (const auto m = g.modules.find(sl.meta[i].hash); m != g.modules.end()) m->second.want_miss = true;
  }
  if (map_nowrite && sl.t_host != 1 && g.nowrite_map_logs < 8) {
    ++g.nowrite_map_logs;
    NdLog(fmt::format("gcull T NOWRITE-MAP threads={} written={} nowrite={} first_nowrite={} last_written={} "
                      "wg0_written={}/{} t_host={}",
                      2 * sl.entries, map_written, map_nowrite, map_first_nowrite,
                      map_last_written == UINT32_MAX ? std::string("-") : std::to_string(map_last_written),
                      map_wg0_written, std::min<uint32_t>(2 * sl.entries, 64), sl.t_host));
  }
  // O-K and O-KT. With a negative control (sl.negative) the violations / failures are the expected
  // outcome: counted and logged (own budget), the module stays on.
  const bool control = sl.negative != 0;
  const auto oracle_log = [&](const std::string& line) {
    uint32_t& budget = control ? g.control_logs : g.violation_logs;
    if (budget >= (control ? 8u : 40u)) return;
    ++budget;
    NdLog(control ? line + " [negative control]" : line);
  };
  for (const NdGcState::Oracle& o : sl.oracles) {
    if (o.entry >= sl.entries) continue;
    const auto mod = g.modules.find(o.hash);
    NdGcState::Module* m = mod != g.modules.end() ? &mod->second : nullptr;
    const std::string_view name = m ? std::string_view(m->name) : std::string_view("?");
    uint32_t status[2];
    std::memcpy(status, w + kNdGcWStatus + uint64_t(o.entry) * 8, 8);
    ++f.ok_entries;
    f.ok_tris += o.tris;
    // Fail-closed: the sentinels NdGcRecord wrote must be gone (T wrote the status, A / S every chunk).
    bool unrun = status[0] > kNdGcTapeMaxPaths || status[1] > kNdGcTapeMaxPaths;
    for (uint32_t c = 0; c < NdGcChunks(o.tris) && !unrun; ++c) {
      NdGcChunk chunk;
      std::memcpy(&chunk, w + kNdGcWChunks + uint64_t(o.chunk_base + c) * sizeof(NdGcChunk), sizeof(chunk));
      unrun = chunk.off[0] == ~0u || chunk.off[1] == ~0u;
    }
    if (unrun) {
      ++f.ok_unrun;
      oracle_log(fmt::format("gcull O-K UNRUN {} hash={:016X} entry={} status={:X}/{:X}: the read-back is not this "
                             "frame's passes (sentinels survived) -> nothing compared",
                             name, o.hash, o.entry, status[0], status[1]));
      continue;
    }
    bool bad = false;
    for (uint32_t t = 0; t < o.tris; ++t) {
      NdGcChunk chunk;
      std::memcpy(&chunk, w + kNdGcWChunks + uint64_t(o.chunk_base + t / kNdGcChunkTris) * sizeof(NdGcChunk),
                  sizeof(chunk));
      const uint32_t lid = t % kNdGcChunkTris;
      for (int eye = 0; eye < 2; ++eye) {
        const bool gpu_keep = (chunk.keep[eye][lid >> 5] >> (lid & 31)) & 1u;
        const uint8_t cpu = o.reasons[eye][t];
        const bool tried = (o.flags & (eye ? kNdGcFlagEyeR : kNdGcFlagEyeL)) && !(o.flags & kNdGcFlagKeepAll) &&
                           status[eye] != 0;
        f.ok_cpu_cull += cpu != kNdKeep && tried;
        f.ok_gpu_cull += !gpu_keep;
        if (!gpu_keep && cpu == kNdKeep) {
          ++f.ok_viol;
          bad = true;
          uint32_t dbg = 0xFFFFFFFFu;
          if (sl.dbg_bound) std::memcpy(&dbg, sl.dbg.map + (uint64_t(o.chunk_base) * kNdGcChunkTris + t) * 4, 4);
          oracle_log(fmt::format("gcull O-K VIOLATION {} hash={:016X} entry={} tri={} eye={} path={} gpu_reason={} "
                                 "(dbg {:08X}): the GPU culled a triangle the CPU rules keep{}",
                                 name, o.hash, o.entry, t, eye ? 'R' : 'L', status[eye],
                                 NdCullReasonName(uint8_t(eye ? (dbg >> 8) & 0xFF : dbg & 0xFF)), dbg,
                                 control ? "" : " -> module off"));
        } else if (gpu_keep && cpu != kNdKeep && tried) {
          ++f.ok_extra;
        }
      }
    }
    // O-KT: the read-back transform against the slice rows on the sampled vertices (negative control
    // bit 1: against the OTHER eye's rows, which the IPD shift puts outside the interval).
    for (int eye = 0; eye < 2; ++eye) {
      if (!status[eye]) continue;
      const int rows = (sl.negative & 2u) ? 1 - eye : eye;
      NdGcXform x;
      std::memcpy(&x, w + kNdGcWXforms + (uint64_t(o.entry) * 2 + eye) * sizeof(NdGcXform), sizeof(x));
      for (const auto& s : o.samples) {
        const float pf[4] = {s[0], s[1], s[2], s[3]};
        const double p[4] = {s[0], s[1], s[2], s[3]};
        const NdGcVertexF gpu = NdGcVertex(x, pf);
        if (!gpu.ok) {
          ++f.okt_notok;  // the A pass keeps such a vertex's triangles
          continue;
        }
        NdClipVertex cpu;
        NdCullClipVertex(o.aff[rows], p, true, cpu);
        if (!cpu.ok) continue;
        ++f.okt_vtx;
        double worst = 0.0;
        for (int j = 0; j < 4; ++j) {
          const double need = std::fabs(double(gpu.v[j]) - cpu.v[j]) + cpu.e[j] - 1e-30;
          const double have = gpu.e[j];
          worst = std::max(worst, have > 0 ? need / have : (need > 0 ? 1e30 : 0.0));
        }
        f.okt_worst = std::max(f.okt_worst, worst);
        if (worst > 1.0) {
          ++f.okt_fail;
          bad = true;
          oracle_log(fmt::format("gcull O-KT FAIL {} hash={:016X} entry={} eye={} path={} ratio={:.4g} "
                                 "p=({:g},{:g},{:g},{:g}){}",
                                 name, o.hash, o.entry, eye ? 'R' : 'L', status[eye], worst, s[0], s[1], s[2], s[3],
                                 control ? "" : " -> module off"));
        }
      }
    }
    if (bad && m && !control) {
      m->state = NdGcState::Module::kOff;
      m->off_why = kNdGcrOracleOff;
    }
  }
  // O-T (t_host 2): the GPU T's words against the host mirror on the sampled entries. Status must
  // match (a different path or none = the GPU T computes something else); with the same status the
  // transform bits match only with RTE / FTZ alike (gcull ready line), so bits_diff is reported,
  // not a failure by itself. The sentinel = the GPU T wrote nothing (ot_nowrite).
  for (const NdGcState::Slot::OtSample& o : sl.ot) {
    if (o.entry >= sl.entries) continue;
    ++f.ot_entries;
    uint32_t status[2];
    std::memcpy(status, w + kNdGcWStatus + uint64_t(o.entry) * 8, 8);
    const auto mod = g.modules.find(o.hash);
    const std::string name = mod != g.modules.end() ? mod->second.name : std::string("?");
    for (int eye = 0; eye < 2; ++eye) {
      std::string what;
      f.ot_paths += o.status[eye] != 0;
      if (status[eye] > kNdGcTapeMaxPaths) {
        ++f.ot_nowrite;
        what = "nowrite";
      } else if (status[eye] != o.status[eye]) {
        ++f.ot_status_diff;
        what = "status";
      } else if (status[eye]) {
        NdGcXform x;
        std::memcpy(&x, w + kNdGcWXforms + (uint64_t(o.entry) * 2 + eye) * sizeof(NdGcXform), sizeof(x));
        if (std::memcmp(&x, &o.x[eye], sizeof(x)) != 0) {
          ++f.ot_bits_diff;
          uint32_t a[40], b[40];
          std::memcpy(a, &x, sizeof(a));
          std::memcpy(b, &o.x[eye], sizeof(b));
          uint32_t k = 0;
          while (k < 40 && a[k] == b[k]) ++k;
          what = fmt::format("bits word={} gpu={:08X} host={:08X}", k, a[k], b[k]);
        }
      }
      if (!what.empty() && g.ot_logs < 16) {
        ++g.ot_logs;
        NdLog(fmt::format("gcull O-T {} {} hash={:016X} entry={} eye={} gpu_status={:X} host_status={}", what, name,
                          o.hash, o.entry, eye ? 'R' : 'L', status[eye], o.status[eye]));
      }
    }
  }
  // Pass time (timestamps of the pre-command buffer): start, after T, A, S, W.
  if (sl.timed && sl.queries) {
    uint64_t ts[kNdGcQueries] = {};
    if (vulkan_device->functions().vkGetQueryPoolResults(vulkan_device->device(), sl.queries, 0, kNdGcQueries,
                                                         sizeof(ts), ts, sizeof(uint64_t),
                                                         VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
      const auto ns = [&](uint32_t a, uint32_t b) {
        return uint64_t(double((ts[b] - ts[a]) & g.timestamp_mask) * g.timestamp_ns);
      };
      const uint64_t frame_ns = ns(0, kNdGcQueries - 1);
      f.gpu_ns += frame_ns;
      for (uint32_t p = 0; p < 4; ++p) f.pass_ns[p] += ns(p, p + 1);
      ++f.timed;
      if (frame_ns > kNdGcTripNs && !g.tripped) {
        g.tripped = true;
        NdLog(fmt::format("gcull TRIPPED: D3 passes took {:.1f} ms of GPU in one frame (T {:.1f} A {:.1f} S {:.1f} "
                          "W {:.1f}) > {:.1f} ms -> gcull off for this session",
                          frame_ns * 1e-6, ns(0, 1) * 1e-6, ns(1, 2) * 1e-6, ns(2, 3) * 1e-6, ns(3, 4) * 1e-6,
                          kNdGcTripNs * 1e-6));
      }
    }
  }
  g.window.Add(f);
  ++g.window_frames;
  if (!g.first_logged && f.entries) {
    g.first_logged = true;
    NdLog(fmt::format("gcull frame m={} eyes={} (per frame): {}", g.mode, g.eyes, f.Text(1)));
  }
  sl.frame = {};
  if (g.window_frames >= kNdGcLogFrames) {
    uint32_t ready = 0, wait = 0, off = 0, paths = 0;
    for (const auto& [hash, m] : g.modules) {
      ready += m.state == NdGcState::Module::kReady;
      wait += m.state == NdGcState::Module::kWait;
      off += m.state == NdGcState::Module::kOff;
      paths += uint32_t(m.paths.size());
    }
    NdLog(fmt::format("gcull avg m={} eyes={}{} over {} frames (per frame): {} | tapes ready={} wait={} off={} "
                      "paths={} arena_kb={:.0f} | lost={} dropped={} precb={}/{}",
                      g.mode, g.eyes, g.negative ? fmt::format(" NEGATIVE={}", g.negative) : std::string(),
                      g.window_frames, g.window.Text(g.window_frames), ready, wait, off, paths,
                      g.tapes_used / 1024.0, g.lost, g.dropped, g.precb_shared, g.precb_own));
    g.window = {};
    g.window_frames = 0;
  }
}

// NdDestroyObjects (device idle): the worker, buffers, pools, pipelines.
void Gta4NativeGraphicsSystem::NdGcDestroy() {
  nd_gc_frame_ = false;
  nd_gc_draw_ = nd_gc_ind_ = nullptr;
  if (!nd_gc_) return;
  NdGcState& g = *nd_gc_;
  g.worker.reset();  // stops and joins the tape thread (~NdGcWorker)
  // A compile still running finishes first (its pipelines are destroyed below).
  if (g.compile_thread.joinable()) g.compile_thread.join();
  auto* vulkan_provider = provider_ ? static_cast<ui::vulkan::VulkanProvider*>(provider_.get()) : nullptr;
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (vulkan_device) {
    const auto& dfn = vulkan_device->functions();
    const VkDevice device = vulkan_device->device();
    for (NdGcState::Slot& sl : g.slots) {
      NdGcFreeBuf(vulkan_device, sl.work);
      NdGcFreeBuf(vulkan_device, sl.arena);
      NdGcFreeBuf(vulkan_device, sl.dbg);
      NdGcFreeBuf(vulkan_device, sl.tregs);
      if (sl.queries) dfn.vkDestroyQueryPool(device, sl.queries, nullptr);
      if (sl.pool) dfn.vkDestroyCommandPool(device, sl.pool, nullptr);
    }
    NdGcFreeBuf(vulkan_device, g.tapes);
    for (auto& [buf, stamp] : g.retired) NdGcFreeBuf(vulkan_device, buf);
    for (VkPipeline p : g.pass)
      if (p) dfn.vkDestroyPipeline(device, p, nullptr);
    for (VkPipeline p : g.compiled)  // compiled, never adopted
      if (p) dfn.vkDestroyPipeline(device, p, nullptr);
    if (g.layout) dfn.vkDestroyPipelineLayout(device, g.layout, nullptr);
  }
  nd_gc_.reset();
}
