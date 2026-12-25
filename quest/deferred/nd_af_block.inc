// R7 v2 A-full, step S8: blocks of run members on the GPU, their cache and the pre-command buffer that builds
// them. Part of quest/deferred (included by graphics_system.cpp inside rex::graphics::gta4_native after
// nd_af_window.inc). The planning logic is std-only in nd_af_block_plan.h (host tests: nd_af_block_tests.cpp
// against nd_af_sim.h, nd_af_block_gpu.cpp runs the shader on the PC GPU); the shader is
// geom/nd_af_block.comp.
//
// gta4_quest_nd_runs (live, latched per recorded frame): 0 = today's stream exactly (one cvar
// read and one null test per frame, no object exists); 1 = shadow; 2 = live (S10; in S8 the same
// as 1). S8 never changes a draw: every draw is recorded by the old path as before. With >= 1:
//  * RUNS (as the census V3, key afull_x): every G-buffer draw (NdClassifyDraw) of the frame in title order;
//    a draw continues the run of the previous one when NdRunLinkFail(last, cur, kNdKeyAfullX) == kNdLinkOk
//    (items 1-8 with the shared rest, nd_af_shared.inc). A run ends at a draw that does not link, a
//    non-G-buffer draw, a clear / resolve / texture lock /
//    temporal update / depth handoff (the census breaks), a draw an occlusion query counts (the
//    member leaves the run, the run ends before it), a merged or unrecorded draw, the frame end.
//    (S9's nd_af_runs.inc replaces this feed by the recorder's own runs; the API below stays.)
//  * MEMBERS: RecordIndexedPrimitive notes, right before the old path's vkCmdDrawIndexed, what it
//    binds (NdAfBlockNoteSources): the stream's buffer / offset (native_draw_state_cache_), the IB
//    buffer / offset / first index, base vertex, the host indices. Blockable (else the member is
//    "old path", reason counted): triangle list without restart, uint16 IB, the drawn count is
//    the draw's count (no debug cap, no probe), one vertex stream, stride and VB offset % 4 == 0,
//    IB offset % 2 == 0, buffers known (a persistent block or this slot's upload buffers) and
//    host-visible (a persistent block without a mapping is filled by a copy in the frame's own
//    command buffer, after the pre-command buffer: refused), the vertex range [base + min,
//    base + max] inside the buffer. min / max: CPU scan of the bound host indices, cached per
//    member key. Member key: stream resource handle + generation + offset + stride, vertex
//    declaration content hash, VS hash (the converted VB depends on both), IB handle +
//    generation, start / count, base vertex, vertex-cache copy or title order.
//  * PLAN (nd_af_block_plan.h NdAfPlanRun): every run n >= 2 is covered by the block cache
//    (LRU gta4_quest_nd_block_cache_mb, 0 = 64), fresh members become one new block within the
//    frame budget (gta4_quest_nd_block_build_mb, 0 = 4), consolidation, segments with window
//    chunks of NdAfWindowCap(R of the head). A shadow NdAfSim (nd_af_sim.h, census V3) gets the
//    same runs while the sizes are the defaults and no allocation failed: its packet count must
//    equal the plan's for every run (sim=ok in the log; mismatch counts runs).
//  * MEMORY: blocks in a NativeBufferArena (16 MiB pages, 256 B alignment) of device-local
//    buffers (host-visible unified memory preferred; VERTEX | INDEX | STORAGE | DEVICE_ADDRESS).
//    An evicted block's range is released once completed_command_buffer_submission_ reaches the
//    last submission that built or (S9) drew it (NdAfBlockCache::retired).
//  * BUILD: NdAfBlockSubmitList at the frame's vkQueueSubmit records the pre-command buffer
//    (allocated from our own per-slot pool -- never the slot's command_pool_, whose single
//    buffer the stereo tape tracks for its deferred frame start -- submitted FIRST in the same vkQueueSubmit:
//    commandBufferCount 2): a global barrier (TRANSFER write -> COMPUTE read: staged uploads of
//    earlier submissions), ONE dispatch of nd_af_block.comp over all new blocks of the frame
//    (tables NdAfGpuBlock / NdAfGpuJob in a per-slot host-visible buffer, read through BDA), one
//    global barrier COMPUTE write -> VERTEX_INPUT (attribute, index) | VERTEX_SHADER | COMPUTE
//    | HOST read. No new block: no pre-command buffer, commandBufferCount 1. A frame whose
//    pre-command buffer is not submitted (no submission reached) drops its blocks at the next
//    latch.
//  * CHECK gta4_quest_nd_block_check N (live, 0 = off): every N-th frame, the first new block on
//    host-coherent memory whose member sources are host-visible gets its expected bytes
//    (NdAfBuildRef from the mapped source vertices and the recorder's host indices) at plan time;
//    once its submission completed, every written byte of the block is compared.
// Logcat GTA4ND:
//   af-block ready pages=<16 MiB> words=<shader words> mem=<unified|device>    once
//   af-block refused <reason>                                                 once (S8 off)
//   af-block frames=<n> runs_pf=.. members_pf=.. packets_pf=.. segments_pf=.. extra_pf=..
//       ref_pf=.. winsplit_pf=.. fresh_pf=.. old_pf=.. why=<reason:n,..> built_kb_pf=..
//       max_frame_kb=.. budget_frames=.. consolidations=.. blocks=.. cache_mb=.. arena_mb=..
//       evicted_mb=.. retired=.. alloc_failed=.. dropped=.. words_pf=.. precb=.. sim=<ok|
//       mismatch:<runs>|off>                                                  every 600 frames
//   af-block check frame=<f> block=<id> members=<n> bytes=<n> diffs=<n> first=<byte|-> <PASS|FAIL>
REXCVAR_DEFINE_UINT32(gta4_quest_nd_runs, 2, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 A-full: 0 = off (today's stream); 1 = shadow (S8: plan runs, "
                      "build member blocks on the GPU in a pre-command buffer; the old path draws); "
                      "2 = live (S10; in S8 the same as 1)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_block_cache_mb, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 A-full S8: LRU size of the member-block cache in MiB (0 = 64) ")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_block_build_mb, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 A-full S8: block bytes built per frame in MiB (0 = 4) ")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_block_check, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 A-full S8: every N-th frame compare one newly built block with "
                      "its CPU reference after its submission completed (needs gta4_quest_nd_runs "
                      ">= 1). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

#include "deferred/nd_af_sim.h"
#include "deferred/nd_af_block_plan.h"
#include "sdc/sdc_bfast.h"  // SDC: the side table in front of the block map
#include "deferred/nd_af_shadow_plan.h"  // Run classes, compact (position-only) spans
#include "deferred/nd_af_refl_plan.h"    // REFL: the reflection run class, its budget
#include "deferred/nd_rec1.h"  // Dense records, ND_CMD_TOUCH (nd_af_runs.inc hand-off, cmd_touch sites)
#include "deferred/nd_af_cpu.inc"   // CPU timers (gta4_quest_nd_af_cpu)
#include "deferred/nd_af_lean.inc"  // The lean live path (gta4_quest_nd_runs_lean)
#include "deferred/nd_af_lite.inc"  // The lite live path (gta4_quest_nd_runs_lean bits 128 / 256)

#if __has_include("deferred/geom/nd_af_block_comp.h")
#define ND_AF_HAVE_BLOCK_SHADER 1
#else
#define ND_AF_HAVE_BLOCK_SHADER 0
#endif

namespace {
// Why a member is not blockable (old path); 0 = sources noted.
enum : uint8_t {
  kNdAfWhyOk,
  kNdAfWhyNotRecorded,  // no NdAfBlockNoteSources (failed / not an indexed draw) or not recorded
  kNdAfWhyMerged,       // the old path merged later draws into it
  kNdAfWhyNotList,      // not a triangle list, or restart
  kNdAfWhyIndex,        // uint32 guest IB or a converted (uint32) host IB
  kNdAfWhyCapped,       // drawn count != the draw's count (debug cap), no host indices
  kNdAfWhyProbe,        // an R7 / E8 / E9 probe draw
  kNdAfWhyStreams,      // not exactly one vertex stream
  kNdAfWhyVbUnknown,    // no binding noted, or the buffer is not a known source
  kNdAfWhyIbUnknown,
  kNdAfWhyUnmapped,     // a persistent block without a mapping (staged in the frame's own buffer)
  kNdAfWhyAlign,
  kNdAfWhyRange,        // vertices outside the buffer or before it
  kNdAfWhyCount
};
constexpr const char* kNdAfWhyNames[kNdAfWhyCount] = {
    "ok", "nr", "merged", "list", "index", "capped", "probe", "streams", "vb", "ib", "unmapped",
    "align", "range"};
// Why the title-order feed ended a run (S9 nd_af_runs.inc compares its prediction with it).
enum : uint8_t {
  kNdAfEndClass,        // a non-G-buffer draw
  kNdAfEndLink,         // the next draw does not link (afull_x)
  kNdAfEndQuery,        // the member an occlusion query counts left the run
  kNdAfEndMerged,       // the old path merged later draws into a member
  kNdAfEndNotRecorded,  // a member was not recorded
  kNdAfEndCmd,          // a census break command
  kNdAfEndFrame,        // frame end
  kNdAfEndOracle,       // the O-G alt 2 replay planned the open run (not a decision)
  kNdAfEndHead,         // The live path issued the run at its head (nd_af_head.inc; members not fed)
  kNdAfEndNative,       // S1 (bit 32768): a native draw was deferred into a segment, or the carrier ended
                        // (quest/ndp/ndp_sh.inc; only on S1 frames: a run whose head is a view is never a prediction's,
                        // so no af-runs counter ever names it)
  kNdAfEndCount
};
constexpr const char* kNdAfEndNames[kNdAfEndCount] = {"class", "link",  "query",  "merged", "nr",
                                                      "cmd",   "frame", "oracle", "head",   "native"};
inline const char* NdAfEndName(uint8_t why) { return why < kNdAfEndCount ? kNdAfEndNames[why] : "?"; }
constexpr uint64_t kNdAfPageBytes = 16ull << 20;
constexpr uint32_t kNdAfLogFrames = 600;
// The mapped bytes one block position's dispatch copies (| 1)
inline uint64_t NdAfDiagSrcHash(const NdAfDiagSrc& d) {
  return (XXH3_64bits(d.vb, d.vb_n) ^ XXH3_64bits(d.ib, d.ib_n) * 0x9E3779B97F4A7C15ull) | 1u;
}
}  // namespace

struct Gta4NativeGraphicsSystem::NdAfBlockState {
  struct Member {  // NdAfPlanRun's member (key, key_title, span, count, stride, ref) + sources
    uint64_t key = 0, key_title = 0;
    uint32_t span = UINT32_MAX, count = 0, stride = 0;
    uint16_t ref = 0;
    uint8_t why = kNdAfWhyNotRecorded;
    NdAfSrcAddr src{};
    const uint8_t* host_vb = nullptr;   // mapped first vertex (block check)
    const uint16_t* host_ib = nullptr;  // the recorder's host indices (block check)
    const NativeCommand* command = nullptr;  // S9: the member's command
    uint8_t stream = 0;                      // S9: its vertex stream (= binding)
    // gta4_quest_c_sh_diag on an S1 frame, shadow runs only; else empty: the GPU source the block copy of this
    // member reads (nd_af_block_plan.h NdAfDiagSrc) and its vertex source kind
    NdAfDiagSrc diag{};
    uint8_t src_kind = 0;
  };
  struct Source {
    uint64_t address = 0, size = 0;
    const uint8_t* mapping = nullptr;
    uint8_t refuse = 0;  // kNdAfWhy*
    uint8_t kind = 0;    // 0 a persistent range, 1 upload_buffer_, 2 an overflow upload buffer
  };
  struct Page {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceAddress address = 0;
    uint8_t* mapping = nullptr;
    bool coherent = false;
    uint64_t capacity = 0;
  };
  struct Alloc {
    uint64_t page = 0, offset = 0, size = 0;
  };

  NdAfBlockCache cache;
  uint32_t cache_mb = UINT32_MAX, build_mb = UINT32_MAX;  // latched cvars
  NdAfSim sim;
  bool sim_valid = true;
  uint64_t sim_mismatch = 0;

  // The run being collected (title order).
  bool run_active = false, break_after = false;
  uint8_t run_cls = kNdAfRunNone;  // The run's class (kNdAfRunGbuf / kNdAfRunShadow, nd_af_shadow.inc)
  NdDrawFacts last{};
  uint8_t regs = 0;
  std::vector<Member> run;
  const NativeCommand* member_command = nullptr;  // the run's last member
  const NativeCommand* run_head = nullptr;        // S9: the run's first member
  uint8_t end_why = kNdAfEndLink;                 // S9: why the run ends (kNdAfEnd*)
  // a8f (gta4_quest_af_consolidate, nd_af_head.h): a head declined to consolidate this run id; the next
  // NdAfBlockFlush (the end of that very run) forces its plan to consolidate. Counters for the af-head line's tail
  // (reset there): forced plans consolidated / not (budget, not blockable, allocation), marks that met another run id
  // (also a mark a frame left unflushed: the next frame's first flush) or a run of < 2 members.
  bool force_consolidate = false;
  uint64_t force_run_id = 0;
  // SDC SR1 step 2b (quest/sdc/sdc_memo.inc SdcSoloAfter): the open run's last member is a solo the old body drew
  // (its item is new, due or refused this frame): a run of one is planned too, so the solo issue finds the block of
  // its key. Cleared by every flush. (sdc_lone_n: such flushes, for the sdc-solo line.)
  bool sdc_lone = false;
  uint64_t sdc_lone_n = 0;
  uint64_t forced_ok = 0, forced_fail = 0, forced_lost = 0;
  // S9 (O-G alt 2): this frame's members placed in a block, by command.
  struct Placed {
    uint64_t block = 0;
    uint32_t j = 0;
    uint8_t stream = 0;
  };
  std::unordered_map<const NativeCommand*, Placed> placed;

  std::unordered_map<uint64_t, std::pair<uint32_t, uint32_t>> minmax;  // member key -> min, max
  std::unordered_map<uint64_t, Source> sources;                        // this frame, by buffer

  // This frame's dispatch.
  bool frame_open = false;
  std::vector<NdAfGpuBlock> gpu_blocks;
  std::vector<NdAfGpuJob> gpu_jobs;
  uint64_t total_words = 0;

  // Device objects.
  bool objects_tried = false, objects_ok = false, unified = false;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;
  std::unique_ptr<NativeBufferArena> arena;
  std::unordered_map<uint64_t, Page> pages;    // arena block id
  std::unordered_map<uint64_t, Alloc> allocs;  // arena allocation id
  // SDC (gta4_quest_sdc 8388608): the side table of cache.blocks (quest/sdc/sdc_bfast.h); fast.alloc_gen moves
  // wherever an allocation leaves `allocs`.
  quest_sdc_bfast::Fast<NdAfBlock> fast;
  // Our own pool per frame slot (allocating from the slot's command_pool_ made the stereo
  // tape's WAllocateCommandBuffers record the pre-command buffer as that pool's single buffer,
  // so its M9 early start of the frame at the pool reset stopped for good).
  std::array<VkCommandBuffer, 2> pre_cb{};
  std::array<VkCommandPool, 2> pre_pool{};
  // The last NdAfBlockSubmitList that handed out a pre-command buffer: its stamp and the blocks
  // it builds. If the submission did not advance past the stamp by the next latch, the frame's
  // vkQueueSubmit never happened and those blocks do not exist.
  uint64_t submitted_stamp = 0;
  std::vector<uint64_t> submitted_blocks;
  std::array<NativeUploadBuffer, 2> tables{};
  std::array<bool, 2> tables_coherent{};

  // gta4_quest_nd_block_check.
  struct Check {
    bool wanted = false, armed = false;
    // The armed block's reference was compact (logged as compact=1); with gta4_quest_c_sh_diag every other
    // check waits for a compact block (want_compact, at most 64 skipped)
    bool compact = false, want_compact = false;
    uint32_t compact_skips = 0;
    uint64_t block = 0, alloc = 0, stamp = 0, frame = 0;
    uint32_t members = 0;
    NdAfBlockLayout layout{};
    std::vector<uint8_t> expect;
  } check;
  uint32_t check_counter = 0;

  // Log window.
  uint64_t frames = 0, logged_frames = 0, words = 0, precb = 0;
  std::array<uint64_t, kNdAfWhyCount> why{};
  NdAfBlockCache logged{};  // counters at the last log
};

namespace {
// A page of the block arena (Page: NdAfBlockState::Page, deduced).
template <typename Device, typename Page>
bool NdAfCreatePage(const Device* vulkan_device, uint64_t capacity, Page& page, bool& unified) {
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  page = Page{};
  page.capacity = capacity;
  VkBufferCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  info.size = capacity;
  info.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
               VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  if (dfn.vkCreateBuffer(device, &info, nullptr, &page.buffer) != VK_SUCCESS) {
    page.buffer = VK_NULL_HANDLE;
    return false;
  }
  VkMemoryRequirements requirements{};
  dfn.vkGetBufferMemoryRequirements(device, page.buffer, &requirements);
  const auto& types = vulkan_device->memory_types();
  const uint32_t bits = requirements.memoryTypeBits;
  uint32_t type = UINT32_MAX;
  for (const uint32_t candidates :
       {bits & types.device_local & types.host_visible & types.host_coherent,
        bits & types.device_local & types.host_visible, bits & types.device_local}) {
    if (candidates) {
      type = uint32_t(std::countr_zero(candidates));
      break;
    }
  }
  const auto fail = [&] {
    if (page.memory) dfn.vkFreeMemory(device, page.memory, nullptr);
    if (page.buffer) dfn.vkDestroyBuffer(device, page.buffer, nullptr);
    page = Page{};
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
  if (dfn.vkAllocateMemory(device, &allocate, nullptr, &page.memory) != VK_SUCCESS) {
    page.memory = VK_NULL_HANDLE;
    return fail();
  }
  if (dfn.vkBindBufferMemory(device, page.buffer, page.memory, 0) != VK_SUCCESS) return fail();
  VkBufferDeviceAddressInfo address{};
  address.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
  address.buffer = page.buffer;
  page.address = dfn.vkGetBufferDeviceAddress(device, &address);
  if (!page.address) return fail();
  unified = (types.host_visible & (1u << type)) != 0;
  if (unified) {
    void* mapping = nullptr;
    if (dfn.vkMapMemory(device, page.memory, 0, VK_WHOLE_SIZE, 0, &mapping) == VK_SUCCESS)
      page.mapping = static_cast<uint8_t*>(mapping);
    page.coherent = (types.host_coherent & (1u << type)) != 0;
  }
  return true;
}
}  // namespace

// NdLatch, every recorded frame, before the masks and nd_: true when this frame plans runs.
bool Gta4NativeGraphicsSystem::NdAfBlockLatch() {
  NdAfCpuScope latch_timer(kAfcLatchEnd);  // (nd_af_cpu.inc; the level of the previous latch)
  nd_af_block_frame_ = false;
  nd_af_member_ = nullptr;
  const uint32_t runs = REXCVAR_GET(gta4_quest_nd_runs);
  g_nd_af_consol = REXCVAR_GET(gta4_quest_af_consolidate);  // a8f (nd_af_head.h; read by the head issue / af-head line)
  if (!runs && !nd_af_block_) [[likely]] return false;
  if (!nd_af_block_) nd_af_block_ = std::make_shared<NdAfBlockState>();
  NdAfBlockState& s = *nd_af_block_;
  const auto disarm_check = [&s](uint64_t stamp) {
    // A check armed on blocks that were never built would compare unwritten memory.
    if (s.check.armed && s.check.stamp == stamp) {
      s.check.armed = false;
      s.check.expect.clear();
    }
  };
  if (s.frame_open) {
    // The last frame's pre-command buffer never went out: its blocks do not exist.
    s.frame_open = false;
    if (NdAfDropPending(s.cache)) s.sim_valid = false;
    disarm_check(s.cache.stamp);
  }
  if (!s.submitted_blocks.empty()) {
    // NdAfBlockSubmitList handed out the pre-command buffer, but the frame's vkQueueSubmit did
    // not follow (GS returns between them on a failure): the blocks were never built.
    if (submission_tracker_ && submission_tracker_->GetCurrentSubmission() <= s.submitted_stamp) {
      for (const uint64_t id : s.submitted_blocks) {
        const auto block = s.cache.blocks.find(id);
        if (block == s.cache.blocks.end()) continue;
        NdAfRemoveBlock(s.cache, block);
        ++s.cache.dropped;
      }
      s.sim_valid = false;
      disarm_check(s.submitted_stamp);
    }
    s.submitted_blocks.clear();
  }
  NdAfBlockRetire(completed_command_buffer_submission_, runs != 0);
  if (!runs) {
    // Off: every block leaves (freed once its last submission completed); the next start
    // configures a fresh cache and simulation.
    if (!s.cache.blocks.empty()) NdAfRetireAll(s.cache);
    s.cache_mb = s.build_mb = UINT32_MAX;
    s.run.clear();
    s.run_active = false;
    return false;
  }
  const uint32_t cache_mb = REXCVAR_GET(gta4_quest_nd_block_cache_mb);
  const uint32_t build_mb = REXCVAR_GET(gta4_quest_nd_block_build_mb);
  if (cache_mb != s.cache_mb || build_mb != s.build_mb) {
    if (!s.cache.blocks.empty()) NdAfRetireAll(s.cache);
    std::vector<std::pair<uint64_t, uint64_t>> retired = std::move(s.cache.retired);
    NdAfBlockConfig config;
    config.cache_bytes = uint64_t(cache_mb ? cache_mb : 64) << 20;
    config.budget_bytes = uint64_t(build_mb ? build_mb : 4) << 20;
    NdAfCacheInit(s.cache, config);
    s.cache.retired = std::move(retired);
    s.logged = NdAfBlockCache{};
    s.sim = NdAfSim{};
    s.sim_valid = config.cache_bytes == kNdSimCacheBytes && config.budget_bytes == kNdSimBudgetBytes;
    s.cache_mb = cache_mb;
    s.build_mb = build_mb;
  }
  s.sources.clear();
  s.gpu_blocks.clear();
  s.gpu_jobs.clear();
  s.total_words = 0;
  s.run.clear();
  s.run_active = s.break_after = false;
  s.member_command = nullptr;
  s.run_head = nullptr;
  s.placed.clear();
  s.cache.stamp = submission_tracker_ ? submission_tracker_->GetCurrentSubmission() : 0;
  s.frame_open = true;
  if (const uint32_t period = REXCVAR_GET(gta4_quest_nd_block_check); period && !s.check.armed) {
    if (++s.check_counter >= period) {
      s.check_counter = 0;
      s.check.wanted = true;
    }
  } else if (!period) {
    s.check.wanted = false;
  }
  nd_af_block_frame_ = true;
  return true;
}

// NdBeforeDraw (af-block frames): G-buffer draws in title order form the runs.
void Gta4NativeGraphicsSystem::NdAfBlockBeforeDraw(const NativeCommand& command,
                                                   const NativeRenderingTarget& target) {
  nd_af_member_ = nullptr;
  if (!nd_af_block_ || !nd_) return;
  NdAfCpuScope timer(kAfcFeed);  // (nd_af_cpu.inc)
  ND_CMD_TOUCH(kNdTouchFeed);    // A5 (nd_rec1.h)
  NdAfBlockState& s = *nd_af_block_;
  // SH3 (nd_af_shadow.inc NdAfRunClass): a G-buffer draw (NdClassifyDraw, called first: the frame's
  // G-buffer state follows title order) or, with gta4_quest_nd_sh bit 8 on a shadow redraw frame, an
  // occluder of the sun atlas (class K); a run never mixes the two.
  const uint8_t cls = NdAfRunClass(command, target, true);
  if (g_p5_census) [[unlikely]] P5NoteClass(&command, cls != kNdAfRunNone);  // S3 P5-0 census (quest/cpu/p5_side.inc)
  if (cls == kNdAfRunNone) {
    NdAfBlockEndRun(kNdAfEndClass);
    return;
  }
  if (s.run_active && s.run_cls != cls) [[unlikely]] NdAfBlockEndRun(kNdAfEndClass);
  NdDrawFacts f;
  // Lean bit 2 (nd_af_lean.inc): the look-ahead's facts of this very command (same
  // computation), computed here once when it has not looked at it yet.
  const size_t index = nd_e9_index_;
  if ((g_nd_af_lean & kNdAfLeanFacts) && index < current_frame_.size() && Id(index) == &command) {
    g_nd_af_facts.Ensure(current_frame_.size(), NdAfTargetSig(target, true));
    NdAfFact* x = g_nd_af_facts.Find(index);
    if (x) {
      ++g_nd_af_lean_counts.facts_hit;
    } else {
      ++g_nd_af_lean_counts.facts_miss;
      x = &g_nd_af_facts.Put(index);
      // Lean bit 256 (nd_af_lite.inc): memoised run-key hashes, the key's LOD bias bits kept.
      const bool lite = (g_nd_af_lean & kNdAfLeanRLite) != 0;
      // nd_rec1.inc NdF2Fact, gta4_quest_m46 bit 2: on an F2 frame (NdAfRunsLatch: lean bits 2 + 256, ...) the
      // facts from the records -- the same entry the look-ahead would make; anything F2 cannot serve takes the
      // code below.
      bool served = false;
      if (g_nd_f2.frame) [[unlikely]] {
        NdAfCpuScope t(kAfcF2Feed);
        g_nd_f2.CtxForget();  // (NdF2Fact's context id: this call's target)
        NdF2Result res;
        if (NdF2Fact(index, target, kNdF2SiteFeed, cls, res)) {
          NdF2FactsTo(res, x->f);
          std::copy_n(res.lod.begin(), x->lod.size(), x->lod.begin());
          x->lod_ok = res.lod_ok;
          x->lod_compact = res.lod_compact;
          served = true;
        }
      }
      if (!served) {
        {
          NdAfCpuScope t(kAfcFeedFacts);
          ND_CMD_TOUCH(kNdTouchFeedFacts);  // A5 (nd_rec1.h): the feed's own facts read the command
          x->f = NdAfRecorderFacts(command, lite);
        }
        x->f.isolated |= target.temporal_shader;
        NdAfCpuScope t(kAfcFeedRest);
        if (x->f.family & 4u) {
          x->f.shared_rest = NdSharedRest(command, target, nullptr, lite ? x->lod.data() : nullptr);
          if (lite) {  // (bits < 256 do exactly the work -- no extra cvar read)
            x->lod_ok = x->f.shared_rest != 0;
            x->lod_compact = REXCVAR_GET(gta4_quest_compact_shared_key);
          }
        }
      }
    }
    f = x->f;
  } else if (nd_af_pre_facts_) [[unlikely]] {
    // S1 cost A (quest/ndp/ndp_sh.inc NdpShBeforeSingle): the facts of this very view that NdpShTryDefer computed
    // (same masks and target; the shared rest added there). Null on every other draw.
    f = *static_cast<const NdDrawFacts*>(nd_af_pre_facts_);
  } else {
    {
      NdAfCpuScope t(kAfcFeedFacts);
      ND_CMD_TOUCH(kNdTouchFeedFacts);  // A5 (nd_rec1.h)
      f = NdAfRecorderFacts(command, (g_nd_af_lean & kNdAfLeanRLite) != 0);  // Bit 256
    }
    f.isolated |= target.temporal_shader;
    NdAfCpuScope t(kAfcFeedRest);
    if (f.family & 4u) f.shared_rest = NdSharedRest(command, target, nullptr);
  }
  // (SH3 fix) af-sh fam= / link=: the family of every admitted atlas draw and why its run ended.
  if (cls == kNdAfRunShadow) [[unlikely]]
    // The proxy refusal only when it is why bit 2 is missing (afx_base): a dyn_m0 draw past the gate, or a
    // dyn_m1 draw, refused later (afx_maxregs) shows that reason, not dyn_m0 / dyn_m1.
    NdAfShNoteDiag(kNdShDiagFacts,
                   (f.family & 4u) ? uint8_t(uint32_t(kNdRefuseCount) + kNdAfxOk)
                   : f.afx_refuse == kNdAfxBase && f.refuse != kNdRefuseNone
                       ? f.refuse
                       : uint8_t(uint32_t(kNdRefuseCount) + f.afx_refuse));
  // REFL (nd_af_refl.inc): the same af-refl fam= of every admitted reflection draw.
  if (cls == kNdAfRunRefl) [[unlikely]]
    NdAfRfNoteDiag(kNdShDiagFacts,
                   (f.family & 4u) ? uint8_t(uint32_t(kNdRefuseCount) + kNdAfxOk)
                   : f.afx_refuse == kNdAfxBase && f.refuse != kNdRefuseNone
                       ? f.refuse
                       : uint8_t(uint32_t(kNdRefuseCount) + f.afx_refuse));
  if (s.run_active) {
    if (const uint8_t link = NdRunLinkFail(s.last, f, kNdKeyAfullX); link != kNdLinkOk) {
      if (cls == kNdAfRunShadow) [[unlikely]] NdAfShNoteDiag(kNdShDiagLink, link);
      if (cls == kNdAfRunRefl) [[unlikely]] NdAfRfNoteDiag(kNdShDiagLink, link);
      NdAfBlockEndRun(kNdAfEndLink);
    }
  }
  if (!s.run_active) {
    s.run_active = true;
    s.run.clear();
    s.regs = f.regs;
    s.run_head = &command;
    s.run_cls = cls;
  }
  s.last = f;
  NdAfBlockState::Member member;
  member.ref = uint16_t(f.ref);
  member.count = f.count;
  member.command = &command;
  s.run.push_back(member);
  s.member_command = &command;
  nd_af_member_ = &command;
}

// The record loop, after the draw's queries began (one an occlusion query counts): the member
// leaves the run, the run ends before it, and the next draw starts a new one (item 8).
void Gta4NativeGraphicsSystem::NdAfBlockQueryActive() {
  nd_af_member_ = nullptr;
  if (!nd_af_block_) return;
  NdAfBlockState& s = *nd_af_block_;
  if (s.run.empty() || !s.run_active) return;
  s.run.pop_back();
  s.member_command = nullptr;
  NdAfBlockEndRun(kNdAfEndQuery);
}

// RecordIndexedPrimitive, right before the old path's draw of the noted member.
void Gta4NativeGraphicsSystem::NdAfBlockNoteSources(
    VkCommandBuffer command_buffer, const NativeCommand& command, const uint8_t* index_bytes,
    uint32_t index_count, uint32_t drawn_count, uint32_t first_index, int32_t base_vertex,
    VkBuffer index_buffer, VkDeviceSize index_offset, VkIndexType index_type,
    const bool* required_streams) {
  nd_af_member_ = nullptr;
  if (!nd_af_block_) return;
  NdAfBlockState& s = *nd_af_block_;
  if (s.run.empty() || s.member_command != &command) return;
  NdAfCpuScope timer(kAfcNotes);  // (nd_af_cpu.inc)
  ND_CMD_TOUCH(kNdTouchNotes);    // A5 (nd_rec1.h)
  NdAfBlockState::Member& m = s.run.back();
  const auto refuse = [&m](uint8_t why) {
    m.why = why;
    m.span = UINT32_MAX;
  };
  if (indexed_merge_count_override_) {
    s.break_after = true;
    return refuse(kNdAfWhyMerged);
  }
  if (!command.pipeline_state || !command.index_buffer ||
      command.bytes.size() < sizeof(DrawIndexedPrimitiveCommand))
    return refuse(kNdAfWhyNotRecorded);
  DrawIndexedPrimitiveCommand draw{};
  std::memcpy(&draw, command.bytes.data(), sizeof(draw));
  if (draw.primitive_type != uint32_t(xenos::PrimitiveType::kTriangleList) ||
      draw.primitive_restart_enabled)
    return refuse(kNdAfWhyNotList);
  if (index_type != VK_INDEX_TYPE_UINT16 || (command.index_buffer->flags & kIndex32Flag))
    return refuse(kNdAfWhyIndex);
  if (!index_bytes || drawn_count != index_count || index_count != draw.index_count || !index_count)
    return refuse(kNdAfWhyCapped);
  if (nd_cull_draw_ == &command || nd_r7_draw_ == &command || nd_e9_head_ == &command)
    return refuse(kNdAfWhyProbe);
  uint32_t stream = UINT32_MAX, streams = 0;
  for (uint32_t i = 0; i < kVertexStreamCount; ++i) {
    if (!required_streams[i]) continue;
    stream = i;
    ++streams;
  }
  if (streams != 1) return refuse(kNdAfWhyStreams);
  const NativePipelineState& state = *command.pipeline_state;
  const auto& resource = command.vertex_buffers[stream];
  const uint32_t stride = state.vertex_streams[stream].stride;
  const auto& bound = native_draw_state_cache_.last_vertex_buffer(stream);
  if (!resource || !bound || (*bound)[0] != NativeVulkanHandleIdentity(command_buffer))
    return refuse(kNdAfWhyVbUnknown);
  if (!stride || stride % 4 || (*bound)[2] % 4 || index_offset % 2) return refuse(kNdAfWhyAlign);

  // The member key (header comment; one function with the head proof, nd_af_head.h
  // NdAfMemberKeyOf -- the formula, host-tested equal).
  const NativeShader* vs = state.vertex_shader_resource;
  bool vc = false;
  {
    const auto& ranges = command.index_buffer->vertex_cache_ranges;
    const auto found = ranges.find(uint64_t(draw.start_index) << 32 | draw.index_count);
    vc = found != ranges.end() && found->second &&
         found->second->state.load(std::memory_order_acquire) == NativeVertexCacheRange::kReady &&
         found->second->indices.data() == index_bytes;
  }
  const uint64_t key = NdAfMemberKeyOf(
      [](uint64_t hash, uint64_t value) { return NdMix(hash, value); },
      uint64_t(resource->handle) << 32 ^ resource->generation, uint64_t(state.vertex_streams[stream].offset), stride,
      state.vertex_declaration_resource ? state.vertex_declaration_resource->content_hash : 0, vs ? vs->hash : 0,
      uint64_t(command.index_buffer->handle), uint64_t(command.index_buffer->generation), draw.start_index,
      draw.index_count, base_vertex, vc);

  // min / max of the bound indices (cached per member key).
  uint32_t lo = UINT32_MAX, hi = 0;
  if (const auto found = s.minmax.find(key); found != s.minmax.end()) {
    lo = found->second.first;
    hi = found->second.second;
  } else {
    const uint16_t* indices = reinterpret_cast<const uint16_t*>(index_bytes);
    for (uint32_t i = 0; i < index_count; ++i) {
      lo = std::min<uint32_t>(lo, indices[i]);
      hi = std::max<uint32_t>(hi, indices[i]);
    }
    if (s.minmax.size() > 200000) s.minmax.clear();
    s.minmax.emplace(key, std::make_pair(lo, hi));
  }

  // Sources (this frame's lookup of the bound buffers).
  const auto source = [&](uint64_t identity) -> const NdAfBlockState::Source& {
    auto [it, inserted] = s.sources.try_emplace(identity);
    if (!inserted) return it->second;
    NdAfBlockState::Source& out = it->second;
    out.refuse = kNdAfWhyVbUnknown;
    for (const auto& [id, block] : persistent_buffer_blocks_) {
      if (NativeVulkanHandleIdentity(block.buffer) != identity) continue;
      out = {block.device_address, block.capacity, block.mapping,
             uint8_t(block.mapping ? kNdAfWhyOk : kNdAfWhyUnmapped)};
      return out;
    }
    const auto upload = [&](const NativeUploadBuffer& buffer, uint8_t kind) {
      if (!buffer.buffer || NativeVulkanHandleIdentity(buffer.buffer) != identity) return false;
      out = {buffer.device_address, buffer.capacity, buffer.mapping,
             uint8_t(buffer.device_address ? kNdAfWhyOk : kNdAfWhyVbUnknown), kind};
      return true;
    };
    if (upload(upload_buffer_, 1)) return out;
    for (const NativeUploadBuffer& overflow : overflow_upload_buffers_)
      if (upload(overflow, 2)) return out;
    return out;
  };
  // SH3 (nd_af_shadow.inc NdAfShSpan, nd_af_shadow_plan.h NdShSpanOf): a shadow member's block keeps
  // only the 4-byte hull of the bytes its pipeline's attributes read (position-only, C2): block stride =
  // span, source stride = stride, the source address at byte `off` of vertex min; the key carries the
  // span (the head proof, nd_af_head.inc, mixes the same tag).
  uint64_t member_key = key;
  uint32_t block_stride = stride, src_stride_words = 0, span_off = 0;
  if (s.run_cls == kNdAfRunShadow) [[unlikely]] {
    NdShSpan sp;
    if ((sp.compact = NdAfShSpan(state, stream, sp.off, sp.span))) {
      member_key = NdMix(key, NdShSpanKeyTag(sp));
      block_stride = sp.span;
      src_stride_words = stride / 4;
      span_off = sp.off;
    }
  }
  const NdAfBlockState::Source& vsrc = source((*bound)[1]);
  if (vsrc.refuse) return refuse(vsrc.refuse);
  // gta4_quest_c_sh_fix bit 1, latched only on S1 frames: a shadow member's block only from a persistent range -- an
  // upload-ring region may be rewritten under the same key before the build runs
  if ((ndp_sh_fix_ & 1u) && s.run_cls == kNdAfRunShadow && vsrc.kind) [[unlikely]] return refuse(kNdAfWhyVbUnknown);
  const int64_t first_vertex = int64_t(base_vertex) + int64_t(lo);
  const uint64_t vb_begin = (*bound)[2] + uint64_t(first_vertex) * stride;
  if (first_vertex < 0 || vb_begin + (uint64_t(hi - lo) + 1) * stride > vsrc.size)
    return refuse(kNdAfWhyRange);
  const NdAfBlockState::Source& isrc = source(NativeVulkanHandleIdentity(index_buffer));
  if (isrc.refuse) return refuse(isrc.refuse == kNdAfWhyVbUnknown ? kNdAfWhyIbUnknown : isrc.refuse);
  const uint64_t ib_begin = uint64_t(index_offset) + uint64_t(first_index) * 2;
  if (ib_begin + uint64_t(index_count) * 2 > isrc.size) return refuse(kNdAfWhyRange);
  m.key = m.key_title = member_key;
  m.span = hi - lo;
  m.count = index_count;
  m.stride = block_stride;
  m.why = kNdAfWhyOk;
  m.stream = uint8_t(stream);
  m.src.vb = vsrc.address + vb_begin + span_off;
  m.src.ib = isrc.address + ib_begin;
  m.src.min_index = lo;
  m.src.src_stride_words = src_stride_words;
  m.host_vb = vsrc.mapping ? vsrc.mapping + vb_begin + span_off : nullptr;
  m.host_ib = reinterpret_cast<const uint16_t*>(index_bytes);
  m.src_kind = vsrc.kind;
  m.diag = NdAfDiagSrc{};
  // gta4_quest_c_sh_diag, latched only on S1 frames: the GPU source the dispatch will copy -- the vertex rows (hi - lo
  // at the source stride, plus the block row) and the index range, in their mapping -- hashed now and again at the
  // build's submit (NdAfDiagRehash); the guest payload hash only as a sanity field
  if (ndp_sh_diag_ && s.run_cls == kNdAfRunShadow) [[unlikely]] {
    NdAfDiagSrc& dg = m.diag;
    dg.kind = vsrc.kind;
    dg.pay = NdpShSrcHash(command, stream, draw.start_index, draw.index_count, draw.base_vertex) | 1u;
    if (m.host_vb && isrc.mapping) {
      dg.vb = m.host_vb;
      dg.vb_n = uint32_t(uint64_t(hi - lo) * stride + block_stride);
      dg.ib = isrc.mapping + ib_begin;
      dg.ib_n = index_count * 2;
      dg.h = NdAfDiagSrcHash(dg);
    }
  }
}

// NdObserveDraws (af-block frames): an unrecorded member or one the old path merged later draws
// into ends the run.
void Gta4NativeGraphicsSystem::NdAfBlockAfterDraws(const NativeCommand& command, size_t count,
                                                   bool recorded) {
  nd_af_member_ = nullptr;
  if (!nd_af_block_) return;
  NdAfBlockState& s = *nd_af_block_;
  if (s.run.empty() || s.member_command != &command) return;
  if (!recorded || count != 1) {
    NdAfBlockState::Member& m = s.run.back();
    m.why = recorded ? kNdAfWhyMerged : kNdAfWhyNotRecorded;
    m.span = UINT32_MAX;
    s.break_after = true;
  }
  if (s.break_after) NdAfBlockEndRun(recorded ? kNdAfEndMerged : kNdAfEndNotRecorded);
}

// quest/ndp/ndp_sh.inc, only on an S1 frame, before the fast native single's RecordIndexedPrimitive: the record view
// joins the title-order feed as any draw would, so the block of its key is planned when its feed run ends. Two
// differences, both because the view is one reused object per two
// natives: (1) the look-ahead's facts cache is never consulted -- NdAfBlockBeforeDraw finds it only for
// &current_frame_[nd_e9_index_], which a view never is, so the facts are computed for this view; (2) the member keeps
// no command pointer -- NdAfBlockFlush uses Member::command only for the O-G alt 2 `placed` map (skipped when null),
// NdAfLivePosition's live branch only for the accept of a member (never a view), and NdAfRunsObserved compares the run
// head by address only (a view never is a prediction's head). member_command stays the view: NoteSources and
// NdAfBlockAfterNative match it.
void Gta4NativeGraphicsSystem::NdAfBlockBeforeNative(const NativeCommand& view, const NativeRenderingTarget& target) {
  NdAfBlockBeforeDraw(view, target);
  if (!nd_af_block_) return;
  NdAfBlockState& s = *nd_af_block_;
  if (!s.run.empty() && s.member_command == &view) s.run.back().command = nullptr;
}

// The view's RecordIndexedPrimitive returned (NdObserveDraws' NdAfBlockAfterDraws for one draw: S1 frames merge none).
void Gta4NativeGraphicsSystem::NdAfBlockAfterNative(const NativeCommand& view, bool recorded) {
  NdAfBlockAfterDraws(view, 1, recorded);
}

// NdObserveCommand (af-block frames): the census breaks.
void Gta4NativeGraphicsSystem::NdAfBlockObserveCommand(const NativeCommand& command) {
  switch (command.type) {
    case CommandType::kDepthSurfaceHandoff:
    case CommandType::kClear:
    case CommandType::kResolve:
    case CommandType::kTextureLock:
    case CommandType::kTemporalUpdate:
      NdAfBlockEndRun(kNdAfEndCmd);
      break;
    default:
      break;
  }
}

// The run ends for `why` (kNdAfEnd*; S9 compares its prediction with it).
void Gta4NativeGraphicsSystem::NdAfBlockEndRun(uint8_t why) {
  if (!nd_af_block_) return;
  nd_af_block_->end_why = why;
  NdAfBlockFlush();
}

// The run ends: plan it (n >= 2), queue its new block for the pre-command buffer.
void Gta4NativeGraphicsSystem::NdAfBlockFlush() {
  if (!nd_af_block_) return;
  NdAfCpuScope timer(kAfcFlush);  // (nd_af_cpu.inc)
  NdAfBlockState& s = *nd_af_block_;
  const bool active = s.run_active;
  s.run_active = s.break_after = false;
  s.member_command = nullptr;
  // S9 (nd_af_runs.inc): the observed run against the recorder's prediction at its head.
  if (active) NdAfRunsObserved(s.run_head, uint32_t(s.run.size()), s.end_why);
  s.run_head = nullptr;
  s.end_why = kNdAfEndLink;
  // a8f (gta4_quest_af_consolidate): a declined head's mark belongs to this flush only (never set while the cvar is 0)
  const bool forced = s.force_consolidate;
  s.force_consolidate = false;
  // SDC SR1 step 2b (quest/sdc/sdc_memo.inc; gta4_quest_sdc 32768 / 65536): the lone G-buffer draw of a solo the old
  // body drew is planned too -- the solo issue draws it from a block of its own (every other run: n >= 2 as before; a
  // solo drawn from its item keeps its block resident by itself -- last_use at its issue).
  const size_t sdc_min_run = std::exchange(s.sdc_lone, false) && s.run_cls == kNdAfRunGbuf ? 1 : 2;
  if (active && s.run.size() == 1 && sdc_min_run == 1) ++s.sdc_lone_n;
  if (!active || s.run.size() < sdc_min_run) {
    if (forced) [[unlikely]] ++s.forced_lost;
    s.run.clear();
    return;
  }
  for (const auto& m : s.run) ++s.why[m.why];
  const uint64_t run_id = NdMix(s.last.core, s.run[0].key);
  const uint32_t cap = NdAfWindowCap(s.regs);
  const uint64_t failed_before = s.cache.alloc_failed;
  // SH3 (nd_af_shadow.inc): a shadow run builds within the shadow budget (gta4_quest_sh_block_build_mb per
  // frame, nothing new past gta4_quest_sh_block_cache_mb resident; nd_af_shadow_plan.h NdShBudget); the
  // G-buffer budget pays what it built. The simulation knows no shadow budget: off for the session.
  const bool shadow_run = s.run_cls == kNdAfRunShadow;
  // REFL (nd_af_refl.inc NdAfRfBudgetLeft): a reflection run builds within the reflection budget the same way
  // (its own frame / resident caps; the sim off for the session).
  const bool refl_run = s.run_cls == kNdAfRunRefl;
  uint64_t global_left = 0, shadow_left = 0;
  if (shadow_run || refl_run) [[unlikely]] {
    global_left = s.cache.budget_left;
    shadow_left = shadow_run ? NdAfShBudgetLeft(global_left) : NdAfRfBudgetLeft(global_left);
    s.cache.budget_left = shadow_left;
    s.sim_valid = false;
  }
  // a8f: the declined head's run (same run id, G class) consolidates now -- on the simulation's map too, so the
  // sim=ok parity holds (nd_af_sim.h NdAfForceConsolidate).
  bool force = false;
  if (forced) [[unlikely]] {
    force = s.force_run_id == run_id && !shadow_run && !refl_run;
    if (force) {
      NdAfForceConsolidate(s.cache.frag, run_id);
      if (s.sim_valid) NdAfForceConsolidate(s.sim.frag, run_id);
    } else {
      ++s.forced_lost;
    }
  }
  const NdAfRunPlan plan = NdAfPlanRun(
      s.cache, s.run, run_id, false, cap,
      [this, &s](uint64_t, NdAfBlock& block) {
        // One dispatch addresses its words with 32 bits.
        const NdAfBlockLayout& l = block.layout;
        return s.total_words + l.vb_words + l.id_words + l.ib_words < (1ull << 32) &&
               NdAfBlockAllocate(l.bytes, block.alloc);
      });
  if (shadow_run) [[unlikely]] {
    const uint64_t used = shadow_left - std::min(shadow_left, s.cache.budget_left);
    s.cache.budget_left = global_left - std::min(global_left, used);
    if (plan.new_block) {
      NdAfBlock& built = s.cache.blocks.at(plan.new_block);
      built.shadow = true;
      s.cache.sh_bytes += built.bytes;
    }
    NdAfShNoteBuilt(used, uint32_t(s.run.size()), plan.old_members);
  } else if (refl_run) [[unlikely]] {
    const uint64_t used = shadow_left - std::min(shadow_left, s.cache.budget_left);
    s.cache.budget_left = global_left - std::min(global_left, used);
    NdAfRfNoteBuilt(used, uint32_t(s.run.size()), plan.old_members, plan.new_block);
  }
  if (force) [[unlikely]] ++(plan.consolidated ? s.forced_ok : s.forced_fail);
  if (s.cache.alloc_failed != failed_before) s.sim_valid = false;
  if (s.sim_valid) {
    NdAfCpuScope sim_timer(kAfcSim);
    if (NdSimRun(s.sim, s.run, run_id, false) != plan.packets) ++s.sim_mismatch;
  }
  // S9 (O-G alt 2): where each member of a block lies.
  for (size_t i = 0; i < s.run.size(); ++i) {
    if (plan.pos[i].block == kNdAfOldPath || !plan.pos[i].block || !s.run[i].command) continue;
    s.placed[s.run[i].command] = {plan.pos[i].block, plan.pos[i].j, s.run[i].stream};
  }
  if (plan.new_block) {
    NdAfBlock& block = s.cache.blocks.at(plan.new_block);
    std::vector<NdAfSrcAddr> src(block.keys.size());
    std::vector<const NdAfBlockState::Member*> members(block.keys.size(), nullptr);
    bool diag = false;
    for (size_t i = 0; i < s.run.size(); ++i) {
      if (plan.pos[i].block != plan.new_block) continue;
      src[plan.pos[i].j] = s.run[i].src;
      members[plan.pos[i].j] = &s.run[i];
      diag = diag || s.run[i].diag.pay;
    }
    if (diag) [[unlikely]] {  // The block's per-position GPU sources
      block.diag_src.assign(block.keys.size(), NdAfDiagSrc{});
      for (size_t j = 0; j < members.size(); ++j)
        if (members[j]) block.diag_src[j] = members[j]->diag;
    }
    const NdAfBlockState::Alloc& alloc = s.allocs.at(block.alloc);
    const NdAfBlockState::Page& page = s.pages.at(alloc.page);
    NdAfAppendGpu(block, page.address + alloc.offset, src, s.gpu_blocks, s.gpu_jobs, s.total_words);
    // gta4_quest_nd_block_check: the expected bytes while the host sources are still valid.
    // (SH3: a compact block was never checked. With gta4_quest_c_sh_diag on an S1 frame it is, through
    // NdAfBuildRefCompact; every other frame keeps the old rule.)
    const bool compact_ok = ndp_sh_diag_;
    // (with the diag, every other check takes a compact block -- the first eligible one is usually plain -- unless
    // 64 eligible plain blocks went by; every other frame keeps the old rule)
    const auto compact_turn = [&] {
      if (!compact_ok || !s.check.want_compact) return true;
      if (std::any_of(members.begin(), members.end(),
                      [](const NdAfBlockState::Member* m) { return m && m->src.src_stride_words; }))
        return true;
      return ++s.check.compact_skips > 64;
    };
    if (s.check.wanted && !s.check.armed && page.mapping && page.coherent &&
        std::all_of(members.begin(), members.end(),
                    [compact_ok](const NdAfBlockState::Member* m) {
                      return m && m->host_vb && m->host_ib && (!m->src.src_stride_words || compact_ok);
                    }) &&
        compact_turn()) {
      std::vector<const uint8_t*> vb;
      std::vector<const uint16_t*> ib;
      std::vector<uint32_t> mins, src_strides;
      bool compact = false;
      for (const auto* m : members) {
        vb.push_back(m->host_vb);
        ib.push_back(m->host_ib);
        mins.push_back(m->src.min_index);
        src_strides.push_back(m->src.src_stride_words);
        compact = compact || m->src.src_stride_words;
      }
      if (compact) [[unlikely]]
        NdAfBuildRefCompact(block, vb, ib, mins, src_strides, s.check.expect);
      else
        NdAfBuildRef(block, vb, ib, mins, s.check.expect);
      s.check.wanted = false;
      s.check.armed = true;
      s.check.compact = compact;
      if (compact_ok) s.check.want_compact = !compact;
      s.check.compact_skips = 0;
      s.check.block = plan.new_block;
      s.check.alloc = block.alloc;
      s.check.stamp = s.cache.stamp;
      s.check.frame = diagnostic_submitted_frame_;
      s.check.members = uint32_t(block.keys.size());
      s.check.layout = block.layout;
    }
  }
  s.run.clear();
}

// NdAfPlanRun's allocator: a range of a 16 MiB page (pages created on demand).
bool Gta4NativeGraphicsSystem::NdAfBlockAllocate(uint64_t bytes, uint64_t& allocation) {
  if (!NdAfBlockObjects()) return false;
  NdAfBlockState& s = *nd_af_block_;
  const NativeBufferArenaResult reserved = s.arena->Reserve(bytes);
  if (!reserved) return false;
  const NativeBufferArenaAllocation& a = reserved.allocation;
  if (a.new_block) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    NdAfBlockState::Page page;
    if (!NdAfCreatePage(vulkan_provider->vulkan_device(), a.block_capacity, page, s.unified)) {
      const NativeBufferArenaRelease cancel = s.arena->Cancel(a.id);
      (void)cancel;
      return false;
    }
    s.pages[a.block_id] = page;
  }
  if (s.arena->Commit(a.id) != NativeBufferArenaStatus::kSuccess) {
    const NativeBufferArenaRelease cancel = s.arena->Cancel(a.id);
    if (cancel && cancel.destroy_block) NdAfBlockDestroyPage(cancel.block_id);
    return false;
  }
  s.allocs[a.id] = {a.block_id, a.offset, a.size};
  allocation = a.id;
  return true;
}

// The compute pipeline (push constants only) and the arena, once.
bool Gta4NativeGraphicsSystem::NdAfBlockObjects() {
  NdAfBlockState& s = *nd_af_block_;
  if (s.objects_tried) return s.objects_ok;
  s.objects_tried = true;
  const auto refuse = [](const char* why) {
    NdLog(fmt::format("af-block refused {}", why));
    return false;
  };
#if !ND_AF_HAVE_BLOCK_SHADER
  return refuse("nd_af_block_comp.h missing (run quest/tools/nd/build_af_block_shader.sh)");
#else
  if (!::quest_nd::kNdAfBlockSpvValid) return refuse("nd_af_block_comp.h placeholder");
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
  VkPipelineLayoutCreateInfo layout_info{};
  layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push;
  if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &s.layout) != VK_SUCCESS) {
    s.layout = VK_NULL_HANDLE;
    return refuse("pipeline_layout");
  }
  const VkShaderModule module = ui::vulkan::util::CreateShaderModule(
      vulkan_device, ::quest_nd::kNdAfBlockSpv, sizeof(::quest_nd::kNdAfBlockSpv));
  if (!module) return refuse("shader_module");
  VkComputePipelineCreateInfo pipeline_info{};
  pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
  pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline_info.stage.module = module;
  pipeline_info.stage.pName = "main";
  pipeline_info.layout = s.layout;
  const VkResult result =
      QuestNdCreateCompute(dfn.vkCreateComputePipelines, device, &pipeline_info, &s.pipeline);
  dfn.vkDestroyShaderModule(device, module, nullptr);
  if (result != VK_SUCCESS) {
    s.pipeline = VK_NULL_HANDLE;
    return refuse("compute_pipeline");
  }
  s.arena = std::make_unique<NativeBufferArena>(NativeBufferArenaConfig{kNdAfPageBytes, kNdAfBlockAlign});
  if (!s.arena->valid()) {
    s.arena.reset();
    return refuse("arena");
  }
  s.objects_ok = true;
  NdLog(fmt::format("af-block ready pages={} MiB words={}", kNdAfPageBytes >> 20,
                    sizeof(::quest_nd::kNdAfBlockSpv) / 4));
  return true;
#endif
}

void Gta4NativeGraphicsSystem::NdAfBlockDestroyPage(uint64_t page_id) {
  NdAfBlockState& s = *nd_af_block_;
  const auto found = s.pages.find(page_id);
  if (found == s.pages.end()) return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  if (found->second.mapping) dfn.vkUnmapMemory(device, found->second.memory);
  if (found->second.buffer) dfn.vkDestroyBuffer(device, found->second.buffer, nullptr);
  if (found->second.memory) dfn.vkFreeMemory(device, found->second.memory, nullptr);
  s.pages.erase(found);
}

// NdAfBlockLatch: the check of a completed submission, then the ranges whose last submission
// completed go back to the arena; empty pages leave (past two while `on`).
void Gta4NativeGraphicsSystem::NdAfBlockRetire(uint64_t completed, bool on) {
  NdAfBlockState& s = *nd_af_block_;
  NdAfBlockState::Check& check = s.check;
  if (check.armed && completed >= check.stamp) {
    check.armed = false;
    const auto alloc = s.allocs.find(check.alloc);
    const auto page = alloc == s.allocs.end() ? s.pages.end() : s.pages.find(alloc->second.page);
    if (page == s.pages.end() || !page->second.mapping) {
      NdLog(fmt::format("af-block check frame={} block={} skipped (allocation gone)", check.frame,
                        check.block));
    } else {
      const uint8_t* got = page->second.mapping + alloc->second.offset;
      uint64_t diffs = 0, first = UINT64_MAX;
      for (uint64_t at = 0; at < check.layout.bytes && at < check.expect.size(); ++at) {
        if (!NdAfWrittenByte(check.layout, at) || got[at] == check.expect[size_t(at)]) continue;
        ++diffs;
        first = std::min(first, at);
      }
      NdLog(fmt::format("af-block check frame={} block={} members={} bytes={} index32={} diffs={} "
                        "first={} {}",
                        check.frame, check.block, check.members, check.layout.bytes,
                        int(check.layout.index32), diffs,
                        first == UINT64_MAX ? std::string("-") : std::to_string(first),
                        diffs ? "FAIL" : "PASS") +
            (check.compact ? " compact=1" : ""));  // (only a compact reference adds the field)
    }
    check.expect.clear();
  }
  auto& retired = s.cache.retired;
  for (size_t i = 0; i < retired.size();) {
    if (retired[i].second > completed) {
      ++i;
      continue;
    }
    if (s.arena) {
      const NativeBufferArenaRelease release = s.arena->Release(retired[i].first);
      if (release && release.destroy_block) NdAfBlockDestroyPage(release.block_id);
    }
    s.allocs.erase(retired[i].first);
    ++s.fast.alloc_gen;
    retired[i] = retired.back();
    retired.pop_back();
  }
  if (s.arena && !s.pages.empty())
    for (uint64_t page : s.arena->TrimFreeBlocks(on ? 2 * kNdAfPageBytes : 0)) NdAfBlockDestroyPage(page);
}

// NdEndFrame (af-block frames): the last run, the cache's frame end, the log.
void Gta4NativeGraphicsSystem::NdAfBlockEndFrame() {
  NdAfCpuScope end_timer(kAfcLatchEnd);  // (nd_af_cpu.inc)
  nd_af_member_ = nullptr;
  if (!nd_af_block_frame_ || !nd_af_block_) return;
  nd_af_block_frame_ = false;
  NdAfBlockState& s = *nd_af_block_;
  NdAfBlockEndRun(kNdAfEndFrame);
  NdAfEndFrame(s.cache);
  if (s.sim_valid) NdSimEndFrame(s.sim);
  ++s.frames;
  s.words += s.total_words;
  if (s.frames - s.logged_frames < kNdAfLogFrames) return;
  const NdAfBlockCache& c = s.cache;
  const NdAfBlockCache& l = s.logged;
  const double frames = double(s.frames - s.logged_frames);
  const auto pf = [frames](uint64_t now, uint64_t before) { return double(now - before) / frames; };
  std::string why;
  for (uint32_t i = 1; i < kNdAfWhyCount; ++i)
    if (s.why[i]) why += fmt::format("{}{}:{}", why.empty() ? "" : ",", kNdAfWhyNames[i], s.why[i]);
  const NativeBufferArenaSnapshot arena = s.arena ? s.arena->Snapshot() : NativeBufferArenaSnapshot{};
  NdLog(fmt::format(
      "af-block frames={} runs_pf={:.1f} members_pf={:.1f} packets_pf={:.1f} segments_pf={:.1f} "
      "extra_pf={:.1f} ref_pf={:.1f} winsplit_pf={:.2f} fresh_pf={:.1f} old_pf={:.1f} why={} "
      "built_kb_pf={:.1f} max_frame_kb={} budget_frames={} consolidations={} blocks={} "
      "cache_mb={:.1f} arena_mb={:.1f} pages={} evicted_mb={:.1f} retired={} alloc_failed={} "
      "dropped={} words_pf={:.0f} precb={} mem={} sim={}",
      s.frames, pf(c.runs, l.runs), pf(c.members, l.members), pf(c.packets, l.packets),
      pf(c.segments, l.segments), pf(c.extra_segments, l.extra_segments),
      pf(c.ref_segments, l.ref_segments), pf(c.window_splits, l.window_splits),
      pf(c.fresh, l.fresh), pf(c.old_path, l.old_path), why.empty() ? std::string("-") : why,
      pf(c.built_bytes, l.built_bytes) / 1024.0, c.max_frame_built / 1024,
      c.budget_frames - l.budget_frames, c.consolidations - l.consolidations, c.blocks.size(),
      double(c.cache_bytes) / (1 << 20), double(arena.resident_capacity) / (1 << 20),
      s.pages.size(), double(c.evicted_bytes - l.evicted_bytes) / (1 << 20), c.retired.size(),
      c.alloc_failed, c.dropped, double(s.words) / frames, s.precb,
      s.unified ? "unified" : "device",
      s.sim_valid ? (s.sim_mismatch ? fmt::format("mismatch:{}", s.sim_mismatch) : std::string("ok"))
                  : std::string("off")));
  s.logged_frames = s.frames;
  s.logged.runs = c.runs;
  s.logged.members = c.members;
  s.logged.packets = c.packets;
  s.logged.segments = c.segments;
  s.logged.extra_segments = c.extra_segments;
  s.logged.ref_segments = c.ref_segments;
  s.logged.window_splits = c.window_splits;
  s.logged.fresh = c.fresh;
  s.logged.old_path = c.old_path;
  s.logged.built_bytes = c.built_bytes;
  s.logged.budget_frames = c.budget_frames;
  s.logged.consolidations = c.consolidations;
  s.logged.evicted_bytes = c.evicted_bytes;
  s.why = {};
  s.words = 0;
  s.precb = 0;
}

// The frame's vkQueueSubmit (GS, before submit_info): {pre-command buffer, frame command buffer}
// when this frame built blocks, else {frame command buffer, VK_NULL_HANDLE}.
std::array<VkCommandBuffer, 2> Gta4NativeGraphicsSystem::NdAfBlockSubmitList(
    VkCommandBuffer frame_command_buffer) {
  std::array<VkCommandBuffer, 2> list{frame_command_buffer, VK_NULL_HANDLE};
  if (!nd_af_block_) [[likely]] return list;
  NdAfBlockState& s = *nd_af_block_;
  if (!s.frame_open) {
    // A pending S1 frame's window writes never go out from here (counted, was silent; ndp_sh_ is null without 32768:
    // one test)
    if (ndp_sh_) [[unlikely]] NdpShUnsubmitted(true);
    return list;
  }
  s.frame_open = false;
  // quest/ndp/ndp_sh.inc, gta4_quest_c bit 32768: the GPU copies that fill this frame's S1 record windows ride in this
  // pre-command buffer, before the blocks' dispatch and the cull passes (the list keeps its two entries). Off: false,
  // and everything below is the code as it was.
  const bool sh_copies = NdpShHasCopies();
  if (!sh_copies && ndp_sh_) [[unlikely]] NdpShUnsubmitted(false);  // (F4: another slot's pending frame)
  const bool blocks = !s.gpu_blocks.empty();
  if (!blocks && !sh_copies) {
    NdAfMarkSubmitted(s.cache);
    return list;
  }
  const auto drop = [&](const char* why) {
    static uint32_t logged = 0;
    if (logged++ < 8) NdLog(fmt::format("af-block pre-command buffer failed: {} (blocks dropped)", why));
    NdAfDropPending(s.cache);
    s.sim_valid = false;
    if (s.check.armed && s.check.stamp == s.cache.stamp) {
      s.check.armed = false;  // its block was never built
      s.check.expect.clear();
    }
    if (sh_copies) NdpShCopiesLost();  // The frame's members read windows nobody wrote (must-zero s1_lost)
    return list;
  };
  const uint32_t slot = active_frame_slot_;
  if (slot >= 2 || (blocks && !s.pipeline)) return drop("slot");
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  if (const char* why = NdAfBlockPreCb(slot)) return drop(why);
  // Tables (this slot's previous submission completed before the slot was recorded again).
  const uint64_t jobs_offset = NdAfAlignUp(s.gpu_blocks.size() * sizeof(NdAfGpuBlock), 64);
  const uint64_t bytes = jobs_offset + s.gpu_jobs.size() * sizeof(NdAfGpuJob);
  NativeUploadBuffer& tables = s.tables[slot];
  if (blocks && tables.capacity < bytes) {
    if (tables.buffer) DestroyNativeUploadBuffer(tables);
    tables = NativeUploadBuffer{};
    if (!CreateNativeUploadBuffer(NdAfAlignUp(bytes * 2, 1u << 16), tables, true) ||
        !tables.mapping || !tables.device_address) {
      if (tables.buffer) DestroyNativeUploadBuffer(tables);
      tables = NativeUploadBuffer{};
      return drop("tables");
    }
    s.tables_coherent[slot] =
        (vulkan_device->memory_types().host_coherent & (1u << tables.memory_type)) != 0;
  }
  if (blocks) {
    std::memcpy(tables.mapping, s.gpu_blocks.data(), s.gpu_blocks.size() * sizeof(NdAfGpuBlock));
    std::memcpy(tables.mapping + jobs_offset, s.gpu_jobs.data(), s.gpu_jobs.size() * sizeof(NdAfGpuJob));
    if (!s.tables_coherent[slot]) {
      VkMappedMemoryRange range{};
      range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
      range.memory = tables.memory;
      range.offset = 0;
      range.size = VK_WHOLE_SIZE;
      dfn.vkFlushMappedMemoryRanges(device, 1, &range);
    }
  }
  const VkCommandBuffer cb = s.pre_cb[slot];
  VkCommandBufferBeginInfo begin{};
  begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (dfn.vkBeginCommandBuffer(cb, &begin) != VK_SUCCESS) return drop("begin");
  // gta4_quest_c_sh_diag on an S1 frame: the GPU sources of this submission's blocks re-hashed right before the copy
  // goes out (NdpShRecordInto resolves B's members on them)
  if (ndp_sh_diag_ && blocks) [[unlikely]] NdAfDiagRehash(s.cache, NdAfDiagSrcHash);
  if (sh_copies) NdpShRecordInto(cb);  // The record windows (copies, fills, headers, then their barrier)
  if (blocks) NdAfBlockRecordDispatch(cb, tables.device_address, jobs_offset);
  NdGcRecordInto(cb);  // R7 v2 D3 (nd_gcull.inc): the GPU cull passes after the blocks (off: one null test)
  if (dfn.vkEndCommandBuffer(cb) != VK_SUCCESS) return drop("end");
  if (sh_copies) NdpShRecordCommitted(cb);  // The window writes count as written only now
  s.submitted_stamp = s.cache.stamp;
  s.submitted_blocks.clear();
  for (const auto& [id, block] : s.cache.blocks)
    if (block.pending) s.submitted_blocks.push_back(id);
  NdAfMarkSubmitted(s.cache);
  ++s.precb;
  return {cb, frame_command_buffer};
}

// NdAfBlockSubmitList (S1: factored out unchanged): this frame's slot pool and pre-command buffer, from our own pool
// (not command_pool_: header of NdAfBlockState). Re-recorded with an implicit reset (RESET_COMMAND_BUFFER): the slot's
// previous submission completed before the slot was recorded again. null = ready, else the drop reason. S1's latch
// calls it ahead (quest/ndp/ndp_sh.inc NdpShFrameLatch): a frame whose pre-command buffer cannot exist runs no S1.
const char* Gta4NativeGraphicsSystem::NdAfBlockPreCb(uint32_t slot) {
  if (!nd_af_block_ || slot >= 2) return "slot";
  NdAfBlockState& s = *nd_af_block_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  if (!s.pre_pool[slot]) {
    VkCommandPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex = vulkan_device->queue_family_native_offscreen();
    if (dfn.vkCreateCommandPool(device, &pool_info, nullptr, &s.pre_pool[slot]) != VK_SUCCESS) {
      s.pre_pool[slot] = VK_NULL_HANDLE;
      return "pool";
    }
    s.pre_cb[slot] = VK_NULL_HANDLE;
  }
  if (!s.pre_cb[slot]) {
    VkCommandBufferAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate.commandPool = s.pre_pool[slot];
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    if (dfn.vkAllocateCommandBuffers(device, &allocate, &s.pre_cb[slot]) != VK_SUCCESS) {
      s.pre_cb[slot] = VK_NULL_HANDLE;
      return "allocate";
    }
  }
  return nullptr;
}

// NdAfBlockSubmitList (S1: factored out unchanged): the blocks' barrier, dispatch and barrier.
void Gta4NativeGraphicsSystem::NdAfBlockRecordDispatch(VkCommandBuffer cb, VkDeviceAddress tables_address,
                                                       uint64_t jobs_offset) {
  NdAfBlockState& s = *nd_af_block_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  VkMemoryBarrier before{};
  before.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  before.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  before.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           0, 1, &before, 0, nullptr, 0, nullptr);
  dfn.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeline);
  struct {
    uint32_t blocks[2], jobs[2];
    uint32_t block_count, total_words, groups_x, pad;
  } push{};
  static_assert(sizeof(push) == 32, "nd_af_block.comp NdPush");
  NdAfSplit(tables_address, push.blocks);
  NdAfSplit(tables_address + jobs_offset, push.jobs);
  push.block_count = uint32_t(s.gpu_blocks.size());
  push.total_words = uint32_t(s.total_words);
  const uint32_t groups = uint32_t((s.total_words + 63) / 64);
  push.groups_x = std::max<uint32_t>(std::min<uint32_t>(groups, 65535), 1);
  dfn.vkCmdPushConstants(cb, s.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  dfn.vkCmdDispatch(cb, push.groups_x, (groups + push.groups_x - 1) / push.groups_x, 1);
  VkMemoryBarrier after{};
  after.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  after.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  after.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT |
                        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                           0, 1, &after, 0, nullptr, 0, nullptr);
}

// NdDestroyObjects (device idle): every object; the pre-command buffers die with our pools.
void Gta4NativeGraphicsSystem::NdAfBlockDestroy() {
  nd_af_block_frame_ = false;
  nd_af_member_ = nullptr;
  if (!nd_af_block_) return;
  NdAfBlockState& s = *nd_af_block_;
  auto* vulkan_provider = provider_ ? static_cast<ui::vulkan::VulkanProvider*>(provider_.get()) : nullptr;
  const ui::vulkan::VulkanDevice* vulkan_device =
      vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (vulkan_device) {
    const auto& dfn = vulkan_device->functions();
    const VkDevice device = vulkan_device->device();
    std::vector<uint64_t> pages;
    for (const auto& [id, page] : s.pages) pages.push_back(id);
    for (uint64_t id : pages) NdAfBlockDestroyPage(id);
    for (NativeUploadBuffer& tables : s.tables)
      if (tables.buffer) DestroyNativeUploadBuffer(tables);
    for (VkCommandPool pool : s.pre_pool)
      if (pool) dfn.vkDestroyCommandPool(device, pool, nullptr);
    if (s.pipeline) dfn.vkDestroyPipeline(device, s.pipeline, nullptr);
    if (s.layout) dfn.vkDestroyPipelineLayout(device, s.layout, nullptr);
  }
  nd_af_block_.reset();
}
