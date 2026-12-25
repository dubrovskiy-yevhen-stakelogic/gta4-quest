// The recorder glue of "native atlas casters as SH3 segments at the C-1 carrier" (gta4_quest_c bit 32768 with 1024,
// quest_ndp::LiveShOn). The std-only planner (windows, copies, chain) is quest/ndp/ndp_sh.h; the counters and the GTA4C
// c1sh line are quest/ndp/ndp_live.h (LiveS, LiveShLine). Included by graphics_system.cpp inside
// rex::graphics::gta4_native after ndp_bind.inc (it uses the A-full block cache, member families, the head proof's key,
// nd_af_member_plan.h's segment loop, the O-CL state of ndp_live.inc).
//
// WHERE IT RUNS. Only on an S1 frame (NdpShFrameLatch: 32768 with 1024 latched, a native carrier in the frame, a quiet
// frame, an A-full block frame with the SH3 shadow scope admitted, member pipelines, the nd layout, no O-SH period, the
// R7 masks produced, the S1 objects and this slot's pre-command buffer): ndp_s1_frame_. Every hook in the carrier walk
// of graphics_system.cpp tests that bool first; off nothing below runs and no object exists.
//
// THE WALK (graphics_system.cpp, the carrier block):
//   NdpShWalkBegin      at each visit of the carrier block (the chain never spans an old-body draw; the first visit
//                       seeds the masks' record chain with the opener's record)
//   NdpShVisit          every native reached (stale / skipped ones too): the record chain of the R7 masks
//   NdpShTryDefer       a fast native at the deferral point (after the fixed-state check and the target test): defer
//                       it as the chain's next member, or say why not (it is drawn as a single)
//   NdpShFlush          before anything is emitted (the single's draw, SH1 outside work, a pending clear, a slow break)
//   NdpShBeforeSingle   right before a single's RecordIndexedPrimitive: the title-order feed, the head candidate
//   NdpShAtDraw         inside RecordIndexedPrimitive at the single's draw (binds done): the head capture; S1 puts
//                       the head itself into its segment when its own key is cached (its vkCmdDrawIndexed skipped)
//   NdpShAfterSingle    after it
//   NdpShCarrierEnd     the while loop's exit: the last flush, the feed run's end
// THE GPU WRITES (NdpShRecordInto, from NdAfBlockSubmitList into A-full's pre-command buffer, which is submitted first
// in the frame's vkQueueSubmit): one vkCmdCopyBuffer of every record / prefix region from the worker constant ring into
// this slot's window buffer, the zero fills, the window headers, then a TRANSFER_WRITE -> UNIFORM_READ barrier.
//
// All only on S1 frames:
//   F1 (always): the bytes a member reads from shared banks are compared -- its VS bank against its window's first
//      member's in the read groups above c11 (else a fresh window: f1_pfx / f1_vsb), its PS bank against the head's
//      (else psbank), its shared bytes rest against the head's (else shbank).
//   F4 (always): every path that loses a frame's window writes counts its members in s1_lost (s1_nosub).
//   cost items A-G (gta4_quest_c_sh_cost, default all): none changes what is drawn (C / D / G recomputed 1 of 16).
//   D1-D8 (gta4_quest_c_sh_diag 1, O-CL B only): per-sample fields on the c1live-ocl line, c1sh-seg on a DIFF.
//   F2 / F3 / F5 (gta4_quest_c_sh_fix bits, default off): candidate fixes for the next lap.
//
// Recorder cost items, all only on S1 frames, counters on GTA4C c1sh2: L (cost bit 128, off): the lone peek
//   (NdpShBeforeSingle) -- a single whose next native provably cannot continue it
//      (quest/ndp/ndp_sh.h ShPeekOf) heads no chain: no head capture (NdpShAtDraw), no S1, no feed entry while the feed
//      has no open run; a fed single without its refusal's facts gets them memoised (A2). 1 of 16 peeked singles head
//      anyway (peek_chk; peek_bad = one of them got a member).
//   K (256, off): after a flush the state cache keeps the dynamic trackers (KeepAfterExternalDraw).
//   W (512, off): the zero fills and headers of the frame's windows as one staging copy (NdpShRecordInto).
//   V (1024, off): link item 4 (vs) opens a fresh window instead of refusing the member (NdpShTryDefer).
//   M (2048, on): a member continuing its chain's block reuses the chain's block pointer (pos_bad must 0).
//   D-core (gta4_quest_c_sh_diag bit 2): which part of link item 2 differs on a `core` refusal; rejoin; core_m.
//
// Recorder cost items, only on S1 frames, counters on GTA4C c1sh2: L1 (cost bit 4096, off) / L4 (8192, off): link item
//   2 passes when the cores differ only in the vertex declaration /
//      strides (NdpShCoreNv equal); a member whose stock pipeline is not the head's is drawn with the head's member
//      pipeline when it is proven to be its own up to object identity (L1: NdpSh::StockInfoOf -- the stock keys equal
//      outside the vertex fields, the member vertex input states equal word for word), else with its own stock
//      pipeline's ready R = 12 shadow member pipeline (L4; NdpShFlush binds it per run of segments). Must-zeros l_bad
//      (1-of-16 L1 answers rebuilt from scratch on BOTH sides: the member's and the head's), l_cp_bad (a conversion the
//      D-core split does not call decl-only).
//   The S1 drop control (gta4_quest_c_ocl_nc 3) drops the LARGEST member of each segment of 2+ (NdAfEmitSegments neg 3).
//   The L-fetch control (gta4_quest_c_ocl_nc 5, F3) draws the largest L1 / L4 member of each segment holding one
//   through its block's vertex binding shifted by one dword; the controls count the L members they changed per kind (F2
//   / F6), B's L members per kind (F5); the L4 runs carry the window / block / stencil binds (F7); L1's first sighting
//   of a stock pipeline reads the pipeline cache's reverse index (F8).

namespace {
uint64_t g_ndp_sh_tick = 0;  // the 1-of-16 CPU timers of the defer / flush (gta4_quest_cpu_buckets >= 1)
// Check in the same run: the timed single in flight (its start; NdpShAtDraw adds its own part)
uint64_t g_ndp_sh_single_t0 = 0;
// the last NdpShFlush drew >= 1 segment (the walk splits a timed single's rip by it)
bool g_ndp_sh_flush_drew = false;
uint64_t g_ndp_sh_seg_lines = 0;  // D6 c1sh-seg lines logged this process (a hard cap besides the per-sample one)
// cost item C: the memo's table index (the comparison is over the whole key)
struct NdpShR8Index {
  uint32_t operator()(const quest_r113a::R8Inputs& in) const { return quest_r113a::R8Index(in, 0xFFFFFFFFu); }
};
// NdpShTryDefer's draw checks (a blockable indexed draw: a 16-bit triangle list without restart inside its index
// buffer); `draw` = the view's draw command. Also the replay after a peeked single. (A template: the command is
// Gta4NativeGraphicsSystem's nested NativeCommand.)
template <class Command>
bool NdpShBlockableDraw(const Command& view, DrawIndexedPrimitiveCommand& draw) {
  if (view.bytes.size() < sizeof(DrawIndexedPrimitiveCommand) || !view.index_buffer || !view.pipeline_state)
    return false;
  std::memcpy(&draw, view.bytes.data(), sizeof(draw));
  return !(draw.primitive_type != uint32_t(xenos::PrimitiveType::kTriangleList) || draw.primitive_restart_enabled ||
           !draw.index_count || (view.index_buffer->flags & kIndex32Flag) ||
           (uint64_t(draw.start_index) + draw.index_count) * sizeof(uint16_t) > view.index_buffer->payload.size());
}
}  // namespace

struct Gta4NativeGraphicsSystem::NdpSh {
  // objects (created at the first S1 latch, destroyed in NdpShRelease)
  bool tried = false, ok = false;
  std::array<NativeUploadBuffer, 2> window{};  // per frame slot: kShBufBytes (TRANSFER_DST | UNIFORM)
  VkDescriptorPool pool = VK_NULL_HANDLE;
  std::array<VkDescriptorSet, 2> sets{};       // on nd_ubo_set_layout_: 0 = window, 1 = worker ring, 2 = arena
  std::array<VkBuffer, 2> shared_cache{}, ring_cache{};
  // this recorded frame
  quest_ndp::ShWindows win;
  uint32_t win_slot = UINT32_MAX;
  bool frame_pending = false;     // win holds this frame's writes until NdAfBlockSubmitList records them
  uint64_t frame_members = 0;     // records placed this frame (s1_lost when their writes never go out)
  quest_ndp::ShRecStage rec;      // NdpShRecordInto's counters, counted when their buffer ended
  uint64_t built_at_latch = 0;    // the block cache's built bytes at the latch (built_kb_pf)
  quest_ndp::ShChain chain;
  quest_ndp::ShRec prev{};        // the previous native reached (or the opener): the masks' record chain
  bool cur_follows = false;       // NdpShVisit's answer for the native in hand
  // the chain's head state (its binds are the command buffer's until the next flush)
  VkPipeline stock = VK_NULL_HANDLE, member = VK_NULL_HANDLE;
  uint32_t stream = 0, id_binding = 0, stride = 0;  // stride: the members' block stride (0 before the first member)
  uint32_t ps_off = 0, shared_off = 0;             // set 2's PS / shared dynamic offsets the head bound
  NdDrawFacts last_facts{};                        // the chain's last element's run facts
  // the single in flight (NdpShBeforeSingle .. NdpShAfterSingle)
  const quest_ndp::NdpDraw* single_d = nullptr;
  uint32_t single_di = 0;
  bool single_ok = false, single_b = false;
  NdDrawFacts single_facts{};
  const NativeRenderingTarget* single_target = nullptr;
  // why the previous native (a single) could not head a chain: the next native's refusal names it instead of `head`
  uint8_t head_why = quest_ndp::kShWhyHead;
  uint32_t head_why_ndp = UINT32_MAX;
  // ---- ----
  // F1: the head's PS upload and shared bytes rest (0 = unknown: every member is refused as shbank)
  uint32_t ps_bytes = 0;
  uint64_t head_bytes_rest = 0;
  uint64_t head_vs_hash = 0;  // D6
  // cost A: the facts / run class of the native NdpShTryDefer refused last (its single reuses them)
  uint32_t pre_ndp = UINT32_MAX;
  const NativeCommand* pre_view = nullptr;
  NdDrawFacts pre_x{};
  uint8_t pre_cls = 0;
  bool pre_cls_ok = false, pre_facts_ok = false, pre_rest_ok = false;
  // cost C: the shared-rest memo (exact R113R8Gather words; one epoch per S1 frame)
  quest_ndp::ShMemo<quest_r113a::R8Inputs, quest_ndp::ShRestVal, 256, NdpShR8Index> rest_memo;
  uint32_t memo_tick = 0;
  // cost D: the chain's stock-pipeline memo (the draw key of a view whose lookup returned `stock`)
  std::array<uint64_t, 14> pipe_key{};
  bool pipe_key_ok = false;
  bool pipe_memo_off = false;  // a detected pipe_bad turns cost D off for the rest of the S1 frame
  uint32_t pipe_tick = 0, g_tick = 0;
  // cost F: the flush's scratch
  std::vector<NdAfLiveMember> f_members;
  std::vector<NdAfLiveSegment> f_segments;
  std::vector<uint8_t> f_ga;  // the flushed members' gather-control marks (B, gta4_quest_c_ocl_nc 6 only)
  uint32_t frame_cost = 0;          // ndp_sh_cost_ of the latched frame (NdpShRecordInto runs at its submit)
  uint32_t walk_end = 0;            // L: the end of the carrier visit's natives (quest_ndp_first + quest_ndp_count)
  uint32_t peek_tick = 0;           // L: the 1-of-16 probe
  uint32_t peek_probe = UINT32_MAX; // L: the probed single (a member of its chain is peek_bad)
  uint64_t peek_target = 0;         // L: the peeked single's target hash (NdFactsTargetHash, link item 1)
  // M: the chain's last member's block (an element of the block cache's map: stable for the frame) and its alloc test
  NdAfBlock* m_blk = nullptr;
  uint64_t m_blk_id = 0;
  bool m_alloc_ok = false;
  uint32_t pos_tick = 0, pos_tick_b = 0;  // (B's rechecks on their own tick, pos_chk_b)
  // D-core (gta4_quest_c_sh_diag bit 2): the chain last's core parts; the (target, core) of the last chains' ends
  bool dcore = false;
  quest_ndp::ShCoreParts core_last;
  std::array<std::pair<uint64_t, uint64_t>, quest_ndp::kShRejoin> prev_chains{};
  uint32_t prev_chain_n = 0;
  // W: the staging copy's scratch
  std::vector<quest_ndp::ShCopy> w_regions;
  std::vector<uint32_t> w_words;
  std::vector<VkBufferCopy> w_vk;
  // D4 / D5 (gta4_quest_c_sh_diag, O-CL B only): this frame's B placements and vertex-cache readings, checked at the
  // submit (NdpShRecordInto) and after the slot's fence (NdpShDiagSlotDone)
  struct D5Place {
    uint32_t sample = 0, window = 0, q = 0, vs_off = 0, vs_bytes = 0;
    bool fresh = false;
    uint64_t h_place = 0;           // the record's ring bytes at Place
    uint64_t h_ring = 0;            // ... at the submit
    uint64_t h_rec = 0, h_pfx = 0;  // the window bytes the writes must leave (record; prefix of a fresh window)
  };
  struct D4Range {
    uint32_t sample = 0;
    std::shared_ptr<NativeVertexCacheRange> range;
    bool ready = false;
  };
  struct D3Check {  // D3: a B member / head on a block built in this submission (resolved at the submit)
    uint32_t sample = 0, j = 0;
    uint64_t block = 0;
    uint8_t state = kNdAfDiagSrcPending;  // the position's NdAfDiagSrc::state after NdAfDiagRehash
  };
  struct DiagFrame {
    uint64_t frame = UINT64_MAX;
    std::vector<D5Place> place;
    std::vector<D4Range> vc;
    std::vector<D3Check> blk;
    std::vector<std::pair<uint32_t, uint32_t>> headers;  // (window start, nwin - 1) of the B windows
    std::vector<std::pair<uint32_t, uint32_t>> flips;    // (sample, vertex-cache readiness flips at the submit)
    std::vector<std::pair<uint32_t, uint32_t>> src_pre;  // (sample, records whose ring bytes changed before the submit)
    void Clear() {
      frame = UINT64_MAX;
      place.clear();
      vc.clear();
      blk.clear();
      headers.clear();
      flips.clear();
      src_pre.clear();
    }
  };
  DiagFrame d_cur;
  std::array<DiagFrame, 2> d_slot;
  // ---- (L1 / L4: gta4_quest_c_sh_cost bits 4096 / 8192) ----
  // the chain's core without the vertex fields (NdpShCoreNv; set at the head capture with L on, constant over the chain)
  bool core_nv_ok = false;
  uint64_t core_nv = 0;
  // L1: per stock pipeline (a handle of the pipeline cache: never erased before teardown, so its key never changes) its
  // key, the key without the vertex fields, and its member vertex input state (an interned ShViWords id; 0 = none)
  struct StockInfo {
    bool ok = false;  // a plain stock pipeline of the cache (no variant), with the state's shaders / declaration
    NativePipelineKey key{}, nv{};
    uint32_t vi = 0;
  };
  std::unordered_map<VkPipeline, StockInfo> stock_info;
  quest_ndp::ShViIntern vi_intern;
  const StockInfo* head_info = nullptr;  // the head's (s.stock), L1 only
  // the head's pipeline state (L1 only; a frame-pinned reference, the chain never leaves its frame) -- the 1-of-16
  // recheck rebuilds the head's answer from it as well as the member's
  ResourceRef<NativePipelineState> head_state;
  uint32_t l_tick = 0;                   // the 1-of-16 recheck of L1 answers (l_chk / l_bad)
  // cost D's memo for L-converted members: a draw key whose lookup gave `l_stock` in this chain, and how it was drawn
  std::array<uint64_t, 14> l_key{};
  bool l_key_ok = false;
  VkPipeline l_stock = VK_NULL_HANDLE;
  uint64_t l_pipe = 0;
  uint8_t l_kind = 0;
  std::vector<uint64_t> f_pipes;  // the flush's member pipelines (L4)
  // the flush's other scratch -- ShSplitByPipe's output, B's L flags, B's pre-split segment of each member (F1) --
  // persistent as f_members / f_segments / f_pipes (no heap allocation per multi flush once warm)
  std::vector<NdAfLiveSegment> f_split;
  std::vector<uint8_t> f_lflags;
  std::vector<uint32_t> f_pre;
  const StockInfo* StockInfoOf(Gta4NativeGraphicsSystem& gs, VkPipeline pipeline, const NativePipelineState& state);
  // `info` (a StockInfoOf answer for `pipeline` with `state`) rebuilt from scratch -- the key found again through
  // native_pipelines_ by its own value (its pipeline must be `pipeline`), the plain / shader / declaration checks
  // redone on `state`, the stripped key and the member vertex input rebuilt -- false = any of it disagrees
  bool StockInfoRecheck(Gta4NativeGraphicsSystem& gs, VkPipeline pipeline, const NativePipelineState& state,
                        const StockInfo& info);
  uint32_t MemberViOf(Gta4NativeGraphicsSystem& gs, const NativePipelineState& state,
                      const std::array<uint32_t, kVertexStreamCount>& strides);
  // ---- GATHER (gta4_quest_c_sh_cost bit 16384): made at the first latch with the bit (NdpShGatherObjects);
  // without the bit nothing below exists or runs ----
  bool ga_tried = false, ga_ok = false, ga_tripped = false;
  uint8_t ga_refused = quest_ndp::kShGaFbCount;  // the objects' refusal (kShGaFbPipe / kShGaFbTable) when !ga_ok
  VkPipelineLayout ga_layout = VK_NULL_HANDLE;
  VkPipeline ga_pipeline = VK_NULL_HANDLE;
  float ga_ts_period = 0.0f;  // ns per timestamp tick (0: no timestamps on the queue family; no trip, no GPU time)
  uint64_t ga_ts_mask = 0;
  enum : uint8_t { kGaChkOp, kGaChkHost, kGaChkNc };
  struct GaCheck {  // one range the byte check re-reads once the slot's submission completed
    uint32_t dst = 0, n = 0;
    uint64_t h = 0;  // XXH3 of the bytes the copy path writes there (the ring bytes, zeros, the header)
    // a gathered op (ga_chk_ops / ga_bad_ops, and ga_chk / ga_bad), a host-written fill / header (ga_chk / ga_bad), a
    // record the control gathered shifted: its re-read must differ (ga_nc_chk / ga_nc_bad)
    uint8_t kind = kGaChkOp;
  };
  struct GaSlot {
    NativeUploadBuffer table{};  // kShGaTableBytes of ops (host-visible, device address)
    bool table_coherent = false;
    VkQueryPool queries = VK_NULL_HANDLE;  // 2 timestamps around the dispatch
    bool ts_recorded = false, ts_armed = false;  // written by this record / by the slot's last committed buffer
    std::vector<GaCheck> chk_rec, chk;           // ... the same for the byte check
  };
  std::array<GaSlot, 2> ga{};
  uint32_t ga_rec_slot = UINT32_MAX;  // the slot NdpShRecordInto recorded into (NdpShRecordCommitted / CopiesLost)
  uint64_t ga_frame_n = 0, ga_rot = 0;  // gather frames so far (check frames) / check frames so far (the rotation)
  std::vector<quest_ndp::ShGaOp> ga_ops;
  std::vector<uint32_t> ga_shift;  // the control: indices into win.copies of B records the gather reads shifted
  // the slots' readback phases (a committed buffer is read back only once its frame submitted), and the control's
  // shifted gather of the frame in flight (recorded until its submit: a buffer lost or never submitted voids the
  // sample, nc_na) with the frame the control marked it in (the O-CL sample's frame)
  quest_ndp::ShGaTrack ga_track;
  bool ga_nc_live = false;
  uint64_t ga_nc_frame = 0;
};

// L1: the member vertex input state the member pipeline of a stock pipeline with `state` / `strides` is created with --
// GetOrCreatePipeline's own build (BuildNativeVertexInput), then what NdAfMemberPipelineInfo does to a shadow family's:
// no instance-rate binding (instance-binding), the compact span (NdAfShPipelineSpan: binding stride = span, attribute
// offsets - off), the ID binding above the stock streams (R16_UINT at the family's location: equal for equal shaders,
// which L1's key comparison proves). 0 = no member pipeline could be made from it.
uint32_t Gta4NativeGraphicsSystem::NdpSh::MemberViOf(Gta4NativeGraphicsSystem& gs, const NativePipelineState& state,
                                                     const std::array<uint32_t, kVertexStreamCount>& strides) {
  if (!state.vertex_shader_resource || !state.vertex_declaration_resource || !gs.provider_) return 0;
  std::vector<VkVertexInputAttributeDescription> attributes;
  std::vector<VkVertexInputBindingDescription> bindings;
  const auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(gs.provider_.get());
  if (gs.BuildNativeVertexInput(state, strides, false, vulkan_provider->vulkan_device(), attributes, bindings))
    return 0;
  for (const auto& b : bindings)
    if (b.inputRate != VK_VERTEX_INPUT_RATE_VERTEX) return 0;
  if (!gs.NdAfShPipelineSpan(state, bindings, attributes)) return 0;
  uint32_t used = 0;
  for (const auto& b : bindings) used |= b.binding < 32 ? 1u << b.binding : 0u;
  const uint32_t id_binding = NdAfIdBinding(used);
  if (id_binding == UINT32_MAX) return 0;
  bindings.push_back({id_binding, 2, VK_VERTEX_INPUT_RATE_VERTEX});
  return vi_intern.Of(quest_ndp::ShViWords(bindings, attributes));
}

// L1: a stock pipeline's facts (cached per handle). The first sighting finds its key through the pipeline cache's
// reverse index (native_pipeline_key_of_, filled by PublishNativePipeline: no scan of the whole cache on the recorder;
// a handle published under two keys is ambiguous there and never L1). `state`: the view whose lookup returned it (its
// shaders / declaration must be the key's). The facts of a key: NdpShStockFactsOf.
namespace {
template <class Key, class State>
inline bool NdpShStockKeyOk(const Key& k, const State& state) {
  return !k.nd_geom_variant && !k.nfg_variant && !k.nd_light_variant && !k.user_pointer &&
         state.vertex_shader_resource && state.vertex_declaration_resource &&
         k.vertex_shader_hash == state.vertex_shader_resource->hash &&
         k.vertex_declaration_hash == state.vertex_declaration_resource->content_hash;
}
template <class Key>
inline Key NdpShStockNv(const Key& k) {
  Key nv = k;
  nv.vertex_declaration_hash = 0;
  nv.vertex_strides = {};
  return nv;
}
}  // namespace
const Gta4NativeGraphicsSystem::NdpSh::StockInfo* Gta4NativeGraphicsSystem::NdpSh::StockInfoOf(
    Gta4NativeGraphicsSystem& gs, VkPipeline pipeline, const NativePipelineState& state) {
  auto [it, inserted] = stock_info.try_emplace(pipeline);
  StockInfo& in = it->second;
  if (!inserted) return &in;
  ++g_ndp_ls.r2.l_new;
  const auto found = gs.native_pipeline_key_of_.find(pipeline);
  if (found != gs.native_pipeline_key_of_.end() && found->second) {
    in.key = *found->second;
    in.ok = true;
  }
  const NativePipelineKey& k = in.key;
  if (!in.ok || !NdpShStockKeyOk(k, state)) {
    in.ok = false;
    return &in;
  }
  in.nv = NdpShStockNv(k);
  in.vi = MemberViOf(gs, state, k.vertex_strides);
  return &in;
}
bool Gta4NativeGraphicsSystem::NdpSh::StockInfoRecheck(Gta4NativeGraphicsSystem& gs, VkPipeline pipeline,
                                                     const NativePipelineState& state, const StockInfo& info) {
  if (!info.ok) return false;
  const auto found = gs.native_pipelines_.find(info.key);
  if (found == gs.native_pipelines_.end() || found->second.pipeline != pipeline) return false;
  const NativePipelineKey& k = found->first;
  if (!NdpShStockKeyOk(k, state)) return false;
  if (!(NdpShStockNv(k) == info.nv)) return false;
  return MemberViOf(gs, state, k.vertex_strides) == info.vi;
}

namespace {
// The record view NdpFillView handed out last (the walk's `view`), writable: S1 sets its NdCmd masks for the facts of
// this one draw and clears them again (the view is reused; nothing else of it is touched here).
template <class Views>
inline auto* NdpShMutableView(Views& views, uint32_t vi, const void* view) {
  auto* v = views[vi & 1u].get();
  return static_cast<const void*>(v) == view ? v : nullptr;
}
// D3 (gta4_quest_c_sh_diag, B): one placed member's (or S1 head's) block position -- built in this submission
// (blk_new), its GPU source re-hashed at the build's submit (blk_chk / blk_ne: a block already submitted is read now;
// one built in this submission is queued and resolved at the submit, NdpShRecordInto), the guest payload sanity hash
// (blk_pay: must 0 by construction, the payload is immutable under the key), an upload-ring source (blk_upl).
// `pay_now` = NdpShSrcHash | 1 of the member's own draw. (DiagFrame is NdpSh's: deduced, never named.)
template <class DiagFrame>
inline void NdpShDiagBlock(quest_ndp::ShDiag& dg, const NdAfBlock& blk, uint64_t block, uint32_t j, uint64_t pay_now,
                           DiagFrame& df, uint8_t& dflags) {
  using namespace quest_ndp;
  if (blk.pending) {
    ++dg.blk_new;
    dflags |= kShDfBlkNew;
  }
  if (j >= blk.diag_src.size()) return;
  const NdAfDiagSrc& src = blk.diag_src[j];
  if (src.pay && pay_now != src.pay) ++dg.blk_pay;
  if (src.kind) {
    ++dg.blk_upl;
    dflags |= kShDfBlkUpl;
  }
  if (!src.h) return;
  if (src.state == kNdAfDiagSrcPending) {
    df.blk.push_back({dg.sample, j, block, kNdAfDiagSrcPending});
  } else if (src.state != kNdAfDiagSrcNone) {
    ++dg.blk_chk;
    if (src.state == kNdAfDiagSrcChanged) {
      ++dg.blk_ne;
      dflags |= kShDfBlkNe;
    }
  }
}
// D-core: the core parts of a view whose facts are `f` (NdFactsCoreHash's inputs: the state's declaration and strides,
// the fixed state, the facts' shader hashes and primitive). Read while the view's state object is its own (at the
// refusal, the head capture, the deferral; the next native's NdpFillView patches the material's state object).
template <class Cmd, class Facts>
quest_ndp::ShCoreParts NdpShCorePartsOf(const Cmd& v, const Facts& f) {
  const auto* st = v.pipeline_state.get();
  if (!st) return {};
  return quest_ndp::ShCorePartsOf(
      st->vertex_declaration_resource ? st->vertex_declaration_resource->content_hash : 0, st->vertex_streams,
      [](const auto& stream) { return uint64_t(stream.stride); }, v.fixed_function_state, f.vs_hash, f.ps_hash, f.prim);
}
// L1 / L4: the core without the vertex fields -- nd_masks.inc NdFactsCoreHashOf with declaration 0 and no stream
// (the VS, PS, fixed state without the stencil refs, primitive): two natives whose cores differ but whose
// NdpShCoreNv are equal differ only in the declaration / strides (the very inputs it leaves out).
template <class Cmd>
uint64_t NdpShCoreNv(const Cmd& v, uint64_t vs_hash, uint64_t ps_hash, uint32_t prim) {
  static constexpr std::array<uint32_t, 0> kNoStreams{};
  return NdFactsCoreHashOf(0, kNoStreams, [](uint32_t stride) { return stride; }, v.fixed_function_state, vs_hash,
                           ps_hash, prim);
}
// L4: a member-pipeline entry a native may be drawn with itself -- the conditions NdpShAtDraw requires of a head's (a
// ready member pipeline of a shadow family in session whose record is exactly c0..c11 of the VS bank, R = 12). (`Entry`
// = NdAfMemberState::Entry, deduced.)
template <class Entry>
bool NdpShShadowEntryOk(const Entry* e) {
  if (!e || e->status != kNdAfMpReady || !e->member || !e->family || e->family->session_off ||
      !(e->family->mask_bits & kNdAfFamilyShadow) || e->family->list.size() != quest_ndp::kShRegs)
    return false;
  for (uint32_t i = 0; i < quest_ndp::kShRegs; ++i)
    if (e->family->list[i].bank != 0 || e->family->list[i].reg != i) return false;
  return true;
}
// L: the declaration content hash of native draw `d` (its worker declaration object, held by the frame's side list; 0
// = none). `Decl` = NativeVertexDeclaration (named by the caller: a private type of the class).
template <class Decl>
uint64_t NdpShDeclHash(const quest_ndp::NdpDraw& d) {
  const std::shared_ptr<const void>* const keep = NdpDeclKeep(d);
  return keep && *keep ? static_cast<const Decl*>(keep->get())->content_hash : 0;
}
// the gather control (gta4_quest_c_ocl_nc 6 on an O-CL B walk of a frame with the gather bit): the record region Place
// just pushed for member `m` is gathered from its ring bank shifted by one register (NdpShGatherInto) -- unless that
// would read past the ring or the very same bytes (vacuous: counted ga_nc_vac, not shifted). A member without a record
// region (vs_bytes < 16: zeros only) is not marked. (`Sh` = NdpSh, deduced: a private type of the class.)
template <class Sh>
inline void NdpShGaMark(Sh& s, quest_ndp::ShMember& m, const uint8_t* ring, uint64_t ring_bytes) {
  using namespace quest_ndp;
  const uint64_t at = uint64_t(m.window) + kShWinRecords + uint64_t(m.q) * kShRecBytes;
  if (s.win.copies.empty() || s.win.copies.back().dst != at) return;
  if (!ring || !ShGatherShiftable(s.win.copies.back(), ring, ring_bytes)) {
    ++g_ndp_ls.r2.ga_nc_vac;
    return;
  }
  s.ga_shift.push_back(uint32_t(s.win.copies.size() - 1));
  s.ga_nc_frame = g_ndp_r_frame;  // (the sample a later void must reach)
  m.ga_shift = true;
}
}  // namespace

bool Gta4NativeGraphicsSystem::NdpShObjects() {
  if (!ndp_sh_) ndp_sh_ = std::make_shared<NdpSh>();
  NdpSh& s = *ndp_sh_;
  if (s.tried) return s.ok;
  s.tried = true;
  const auto refuse = [&](const char* why) {
    NdpLog(fmt::format("GTA4C c1sh: objects refused: {} (S1 off for the session)", why));
    NdpShRelease();
    ndp_sh_ = std::make_shared<NdpSh>();
    ndp_sh_->tried = true;
    return false;
  };
  if (!nd_ubo_set_layout_ || !nd_pipeline_layout_ || !worker_constant_ring_.buffer) return refuse("nd layout / ring");
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  // (W: kShBufAlloc = the window area kShBufBytes + the staging area past it -- 4 KiB of zeros, written here once,
  // and the header slots; the window area's layout is unchanged)
  for (NativeUploadBuffer& w : s.window) {
    if (!CreateNativeUploadBuffer(quest_ndp::kShBufAlloc, w, false)) return refuse("window buffer");
    if (w.mapping) {
      std::memset(w.mapping + quest_ndp::kShStageZero, 0, quest_ndp::kShWinPrefix);
      if (!(vulkan_device->memory_types().host_coherent & (1u << w.memory_type))) {
        VkMappedMemoryRange range{};
        range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        range.memory = w.memory;
        range.size = VK_WHOLE_SIZE;
        dfn.vkFlushMappedMemoryRanges(device, 1, &range);
      }
    }
  }
  VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 3 * uint32_t(s.sets.size())};
  VkDescriptorPoolCreateInfo pool_info{};
  pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool_info.maxSets = uint32_t(s.sets.size());
  pool_info.poolSizeCount = 1;
  pool_info.pPoolSizes = &pool_size;
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &s.pool) != VK_SUCCESS) {
    s.pool = VK_NULL_HANDLE;
    return refuse("pool");
  }
  std::array<VkDescriptorSetLayout, 2> layouts;
  layouts.fill(nd_ubo_set_layout_);
  VkDescriptorSetAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocate.descriptorPool = s.pool;
  allocate.descriptorSetCount = uint32_t(layouts.size());
  allocate.pSetLayouts = layouts.data();
  if (dfn.vkAllocateDescriptorSets(device, &allocate, s.sets.data()) != VK_SUCCESS) {
    s.sets.fill(VK_NULL_HANDLE);
    return refuse("sets");
  }
  // Bindings 0 (this slot's window buffer, the window's 64 KiB range) and 1 (the worker ring, a PS bank's range), as
  // nd_af_window.inc NdAfInitWindowRing writes nd_window_sets_; binding 2 (the slot's arena) when the set is bound.
  for (uint32_t slot = 0; slot < s.sets.size(); ++slot) {
    const std::array<VkDescriptorBufferInfo, 2> buffers = {
        VkDescriptorBufferInfo{s.window[slot].buffer, 0, quest_ndp::kShWinRange},
        VkDescriptorBufferInfo{worker_constant_ring_.buffer, 0, kPixelConstantsSize}};
    std::array<VkWriteDescriptorSet, 2> writes{};
    for (uint32_t index = 0; index < 2; ++index) {
      writes[index].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      writes[index].dstSet = s.sets[slot];
      writes[index].dstBinding = index;
      writes[index].descriptorCount = 1;
      writes[index].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
      writes[index].pBufferInfo = &buffers[index];
    }
    dfn.vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
    s.ring_cache[slot] = worker_constant_ring_.buffer;
    s.shared_cache[slot] = VK_NULL_HANDLE;
  }
  s.ok = true;
  NdpLog(fmt::format("GTA4C c1sh: objects ready (2 x {} KiB windows, cap {} records per window)",
                     quest_ndp::kShBufBytes >> 10, quest_ndp::kShWinCap));
  return true;
}

void Gta4NativeGraphicsSystem::NdpShRelease() {
  ndp_s1_frame_ = false;
  ndp_s1_a_.clear();
  ndp_s1_single_ = nullptr;
  if (!ndp_sh_) return;
  NdpSh& s = *ndp_sh_;
  auto* vulkan_provider = provider_ ? static_cast<ui::vulkan::VulkanProvider*>(provider_.get()) : nullptr;
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (vulkan_device && s.pool) vulkan_device->functions().vkDestroyDescriptorPool(vulkan_device->device(), s.pool,
                                                                                  nullptr);
  s.pool = VK_NULL_HANDLE;
  s.sets.fill(VK_NULL_HANDLE);
  for (NativeUploadBuffer& w : s.window)
    if (w.buffer) DestroyNativeUploadBuffer(w);
  // GATHER's objects (only after a latch with its bit)
  for (NdpSh::GaSlot& g : s.ga) {
    if (g.table.buffer) DestroyNativeUploadBuffer(g.table);
    if (vulkan_device && g.queries) vulkan_device->functions().vkDestroyQueryPool(vulkan_device->device(), g.queries,
                                                                                  nullptr);
    g.queries = VK_NULL_HANDLE;
  }
  if (vulkan_device && s.ga_pipeline)
    vulkan_device->functions().vkDestroyPipeline(vulkan_device->device(), s.ga_pipeline, nullptr);
  if (vulkan_device && s.ga_layout)
    vulkan_device->functions().vkDestroyPipelineLayout(vulkan_device->device(), s.ga_layout, nullptr);
  s.ga_pipeline = VK_NULL_HANDLE;
  s.ga_layout = VK_NULL_HANDLE;
  ndp_sh_.reset();
}

// GATHER (gta4_quest_c_sh_cost bit 16384), once at the first S1 latch with the bit: the compute pipeline (push
// constants only, as nd_af_block.inc NdAfBlockObjects), per frame slot an op table (host-visible, device address) and a
// timestamp pool of 2 (the queue family's timestamps; none: no GPU time, no trip). Refused: the frames that want the
// bit take today's copies, counted ga_fb[pipe | table].
bool Gta4NativeGraphicsSystem::NdpShGatherObjects() {
  NdpSh& s = *ndp_sh_;
  if (s.ga_tried) return s.ga_ok;
  s.ga_tried = true;
  // (the one-time creation -- the Adreno compiles the shader in vkCreateComputePipelines -- runs on the recorder
  // inside this latched frame; its time is logged and counted, c1sh2 ga_obj_ns, so a hitch is attributed)
  const uint64_t obj_t0 = QcpuNowNs();
  const auto obj_ns = [&] {
    const uint64_t ns = QcpuNowNs() - obj_t0;
    g_ndp_ls.r2.ga_obj_ns += ns;
    return ns;
  };
  const auto refuse = [&](uint8_t why, const char* what) {
    s.ga_refused = why;
    const uint64_t ns = obj_ns();
    NdpLog(fmt::format("GTA4C c1sh: gather refused: {} (the bit takes the copies, ga_fb[{}]; {:.2f} ms)", what,
                       quest_ndp::kShGaFbNames[why], ns * 1e-6));
    return false;
  };
#if !NDP_HAVE_SH_GATHER
  return refuse(quest_ndp::kShGaFbPipe, "ndp_sh_gather_comp.h missing (run quest/tools/nd/build_sh_gather_shader.sh)");
#else
  if (!::quest_nd::kNdpShGatherSpvValid) return refuse(quest_ndp::kShGaFbPipe, "ndp_sh_gather_comp.h placeholder");
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
  VkPipelineLayoutCreateInfo layout_info{};
  layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push;
  if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &s.ga_layout) != VK_SUCCESS) {
    s.ga_layout = VK_NULL_HANDLE;
    return refuse(quest_ndp::kShGaFbPipe, "pipeline_layout");
  }
  const VkShaderModule module = ui::vulkan::util::CreateShaderModule(vulkan_device, ::quest_nd::kNdpShGatherSpv,
                                                                     sizeof(::quest_nd::kNdpShGatherSpv));
  if (!module) return refuse(quest_ndp::kShGaFbPipe, "shader_module");
  VkComputePipelineCreateInfo pipeline_info{};
  pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
  pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline_info.stage.module = module;
  pipeline_info.stage.pName = "main";
  pipeline_info.layout = s.ga_layout;
  const VkResult result = QuestNdCreateCompute(dfn.vkCreateComputePipelines, device, &pipeline_info, &s.ga_pipeline);
  dfn.vkDestroyShaderModule(device, module, nullptr);
  if (result != VK_SUCCESS) {
    s.ga_pipeline = VK_NULL_HANDLE;
    return refuse(quest_ndp::kShGaFbPipe, "compute_pipeline");
  }
  for (NdpSh::GaSlot& g : s.ga) {
    if (!CreateNativeUploadBuffer(quest_ndp::kShGaTableBytes, g.table, false) || !g.table.mapping ||
        !g.table.device_address) {
      if (g.table.buffer) DestroyNativeUploadBuffer(g.table);
      g.table = NativeUploadBuffer{};
      return refuse(quest_ndp::kShGaFbTable, "op table");
    }
    g.table_coherent = (vulkan_device->memory_types().host_coherent & (1u << g.table.memory_type)) != 0;
  }
  // The dispatch's GPU time (as nd_gcull.inc: the frame's queue family, 2 timestamps per slot): the trip: the trip is
  // the gather's hang safety, so no timestamps on the queue family, or a pool that could not be made, refuses the
  // gather (ga_fb[table]: the copies, counted) -- it never runs without its trip.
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
      s.ga_ts_period = props.limits.timestampPeriod;
      s.ga_ts_mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
      for (NdpSh::GaSlot& g : s.ga) {
        VkQueryPoolCreateInfo query_info{};
        query_info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        query_info.queryType = VK_QUERY_TYPE_TIMESTAMP;
        query_info.queryCount = 2;
        if (dfn.vkCreateQueryPool(device, &query_info, nullptr, &g.queries) != VK_SUCCESS) g.queries = VK_NULL_HANDLE;
      }
    }
  }
  if (s.ga_ts_period <= 0.0f) return refuse(quest_ndp::kShGaFbTable, "timestamps (the queue family has none: no trip)");
  for (const NdpSh::GaSlot& g : s.ga)
    if (!g.queries) return refuse(quest_ndp::kShGaFbTable, "timestamp query pool");
  s.ga_ok = true;
  const uint64_t ns = obj_ns();
  NdpLog(fmt::format("GTA4C c1sh: gather ready (spv words {}, 2 x {} KiB op tables, timestamps yes, trip {:.1f} ms, "
                     "made in {:.2f} ms)",
                     sizeof(::quest_nd::kNdpShGatherSpv) / 4, quest_ndp::kShGaTableBytes >> 10,
                     quest_ndp::kShGaTripNs * 1e-6, ns * 1e-6));
  return true;
#endif
}

// RecordNativeFrame, before the record loop (after the quiet test): this frame's S1 latch. Off (no 32768 with 1024, or
// no carrier): one test (and the left-overs of an S1 frame that was never submitted are dropped).
void Gta4NativeGraphicsSystem::NdpShFrameLatch(uint32_t bits, bool has_native, bool quiet) {
  using namespace quest_ndp;
  ndp_s1_frame_ = false;
  ndp_s1_single_ = nullptr;
  ndp_sh_diag_ = false;
  ndp_sh_cost_ = ndp_sh_fix_ = 0;
  if (!ndp_s1_a_.empty()) ndp_s1_a_.clear();
  if (ndp_sh_ && ndp_sh_->frame_pending) [[unlikely]] {  // (a recorded S1 frame that never reached its submit list)
    // F4: its members read windows nobody wrote -- counted (was silent)
    g_ndp_ls.s1_lost += ndp_sh_->frame_members;
    g_ndp_ls.s1_nosub += ndp_sh_->frame_members;
    ndp_sh_->frame_members = 0;
    ndp_sh_->frame_pending = false;
    ndp_sh_->win.FrameBegin();
    // the control's marks of that frame were never gathered -- its sample is no injection (nc_na)
    if (!ndp_sh_->ga_shift.empty()) [[unlikely]] {
      NdpOclS1GatherVoid(ndp_sh_->ga_nc_frame);
      ndp_sh_->ga_shift.clear();
    }
  }
  if (ndp_sh_ && ndp_sh_->ga_tried) [[unlikely]] NdpShGaLatch();  // (only after the bit)
  if (!LiveShOn(bits) || !has_native) [[likely]] return;
  ++g_ndp_ls.frames;
  uint8_t off = kShOffCount;
  if (!quiet) off = kShOffQuiet;
  else if (!nd_af_block_frame_ || !nd_af_block_ || !nd_) off = kShOffBlock;  // (NdAfRunClass reads nd_)
  else if (!nd_af_sh_admit_) off = kShOffAdmit;
  else if (!nd_af_mp_frame_ || !nd_af_mp_) off = kShOffMp;
  else if (!nd_pipeline_layout_ || !nd_ubo_set_layout_) off = kShOffLayout;
  else if (REXCVAR_GET(gta4_quest_sh_oracle)) off = kShOffOracle;
  else if (!g_quest_nd_masks_wanted.load(std::memory_order_relaxed)) off = kShOffMasks;
  else if (!NdpShObjects() || active_frame_slot_ >= 2 || NdAfBlockPreCb(active_frame_slot_)) off = kShOffObjects;
  if (off != kShOffCount) {
    ++g_ndp_ls.off[off];
    return;
  }
  ++g_ndp_ls.s1_frames;
  NdpSh& s = *ndp_sh_;
  s.win.FrameBegin();
  s.win_slot = active_frame_slot_;
  s.frame_pending = true;
  s.frame_members = 0;
  s.chain = ShChain{};
  s.prev = ShRec{};
  s.built_at_latch = nd_af_block_->cache.built_bytes;
  ndp_s1_frame_ = true;
  // the frame's diag / cost / fix values (read once; 0 / false on every other frame) (diag
  // bit 1 = the O-CL B diagnostics D1-D8 as before, bit 2 = D-core)
  const uint32_t sh_diag = REXCVAR_GET(gta4_quest_c_sh_diag) & 3u;
  ndp_sh_diag_ = (sh_diag & 1u) != 0;
  ndp_sh_cost_ = REXCVAR_GET(gta4_quest_c_sh_cost) & kShCostAll;
  ndp_sh_fix_ = REXCVAR_GET(gta4_quest_c_sh_fix) & 7u;
  g_ndp_ls.cost = ndp_sh_cost_;
  g_ndp_ls.diag = sh_diag;
  s.rest_memo.NewEpoch();
  s.pipe_key_ok = false;
  s.pipe_memo_off = false;
  s.pre_ndp = UINT32_MAX;
  s.pre_view = nullptr;
  s.d_cur.Clear();
  s.frame_cost = ndp_sh_cost_;
  s.walk_end = 0;
  s.peek_probe = UINT32_MAX;
  s.m_blk = nullptr;
  s.m_blk_id = 0;
  s.dcore = (sh_diag & 2u) != 0;
  s.core_last = ShCoreParts{};
  s.prev_chain_n = 0;
  s.core_nv_ok = false;
  s.head_info = nullptr;
  s.head_state.reset();
  s.l_key_ok = false;
  // GATHER: its objects at the first latch with the bit (a refusal is counted per frame at the submit)
  s.ga_shift.clear();
  if (ndp_sh_cost_ & kShCostGa) [[unlikely]] NdpShGatherObjects();
}

// After the record loop.
void Gta4NativeGraphicsSystem::NdpShFrameEnd() {
  if (!ndp_s1_frame_) [[likely]] return;
  NdpSh& s = *ndp_sh_;
  if (s.chain.Pending()) {  // (never: every carrier ends with a flush) -- members that were never drawn
    g_ndp_ls.issue_fail += s.chain.members.size();
    ++g_ndp_ls.head_x;
    s.chain.members.clear();
  }
  s.chain.End();
  s.win.Close();
  if (nd_af_block_) g_ndp_ls.built_bytes += nd_af_block_->cache.built_bytes - s.built_at_latch;
  ndp_s1_a_.clear();
  ndp_s1_single_ = nullptr;
  ndp_s1_frame_ = false;
}

// The carrier block's entry (each visit: a slow draw between two visits went through the old body). `first`: the
// carrier's first visit -- the masks' record chain starts at the opener's record (the expansion right before it).
void Gta4NativeGraphicsSystem::NdpShWalkBegin(const NativeCommand& carrier, const NativeCommand* opener, bool first) {
  NdpSh& s = *ndp_sh_;
  // L: the visit's natives end here (the peek never looks past them: the carrier's end flushes the chain)
  s.walk_end = carrier.quest_ndp_first + carrier.quest_ndp_count;
  s.m_blk = nullptr;
  if (s.chain.Pending()) {  // (never: the slow break flushed)
    g_ndp_ls.issue_fail += s.chain.members.size();
    ++g_ndp_ls.head_x;
    s.chain.members.clear();
  }
  if (s.chain.head && !s.chain.head_used) ++g_ndp_ls.lone;
  s.chain.End();
  s.pre_ndp = UINT32_MAX;  // (cost A: no refused facts span the block's visits)
  s.pre_view = nullptr;
  if (!first) return;
  s.prev = quest_ndp::ShRec{};
  if (opener && opener->quest_lean_record) {
    const uint32_t frame = uint32_t(opener->quest_lean_record >> 32);
    const uint32_t record1 = uint32_t(opener->quest_lean_record);
    if (record1) s.prev = {true, uint8_t(frame % kQuestLeanArenaSlots), frame, record1 - 1};
  }
}

bool Gta4NativeGraphicsSystem::NdpShVisit(const quest_ndp::NdpDraw& d) {
  NdpSh& s = *ndp_sh_;
  s.cur_follows = quest_ndp::ShRecFollows(s.prev, d.slot, d.lean_frame, d.record);
  s.prev = {true, d.slot, d.lean_frame, d.record};
  return s.cur_follows;
}

namespace {
// The record's NdCmd masks onto the view, as QuestLeanExpandRecord copies them into its expansion (withheld after a
// gap in the record chain: `follows`).
template <class Cmd, class Arena>
void NdpShSetMasks(Cmd& v, const Arena& arena, uint32_t record, bool follows) {
  v.nd_cmd = {};
  if (!follows || !arena.nd_masks) return;
  const auto& masks = arena.nd_masks[record];
  v.nd_cmd.flags = uint8_t(masks.flags);
  if (v.nd_cmd.flags & 1u) {  // NdCmd::kMasksValid
    v.nd_cmd.vs_dirty = masks.vs_dirty;
    v.nd_cmd.vs_changed = masks.vs_changed;
    v.nd_cmd.ps_dirty = masks.ps_dirty;
    v.nd_cmd.ps_changed = masks.ps_changed;
  }
}
}  // namespace

// cost item C: NdSharedRest's two answers (the key rest of link item 6, the bytes rest F1 compares), from a memo keyed
// by every input BuildSharedConstantKey / FillNativeSharedConstants read (R113R8Gather's words, exact compare; a target
// with colour outputs is not memoised: a view's pipeline-state object is patched per draw, so its render-target
// addresses are no identity). 1 hit of 16 is recomputed (memo_chk; a disagreement is memo_bad, must 0, and the
// recomputed answer is used). Off (cost bit C clear): NdSharedRest as, plus the bytes rest F1 needs.
quest_ndp::ShRestVal Gta4NativeGraphicsSystem::NdpShSharedRest(const NativeCommand& view,
                                                               const NativeRenderingTarget& target) {
  using namespace quest_ndp;
  NdpSh& s = *ndp_sh_;
  const auto compute = [&] {
    ShRestVal v;
    v.rest = NdSharedRest(view, target, &v.bytes_rest);
    return v;
  };
  if (!(ndp_sh_cost_ & kShCostC)) return compute();
  quest_r113a::R8Inputs in;
  if (target.color_attachment_mask ||
      !R113R8Gather(view, target, target.width, target.height, target.logical_width, target.logical_height,
                    target.samples, 2u, in)) {
    ++g_ndp_ls.memo_miss;
    return compute();
  }
  // (R113R8Gather is asked for its compact-key words (2u: no bypass), but NdSharedRest builds its key in the cvar's
  // mode, whose bias formula differs -- the word carries the mode the answers were built in;
  // quest/ndp/tests/sh_memo_inputs_test.py checks the memo words cover every input of NdSharedRest)
  in.compact_mode = uint32_t(REXCVAR_GET(gta4_quest_compact_shared_key));
  if (const ShRestVal* hit = s.rest_memo.Find(in)) {
    ++g_ndp_ls.memo_hit;
    if ((++s.memo_tick & 15u) == 0) [[unlikely]] {
      ++g_ndp_ls.memo_chk;
      const ShRestVal now = compute();
      if (now.rest != hit->rest || now.bytes_rest != hit->bytes_rest) {
        ++g_ndp_ls.memo_bad;
        s.rest_memo.Store(in, now);
        return now;
      }
    }
    return *hit;
  }
  ++g_ndp_ls.memo_miss;
  const ShRestVal v = compute();
  s.rest_memo.Store(in, v);
  return v;
}

// cost item D: the words GetOrCreateDrawPipeline(view, prim, target, 0, false) depends on per draw (the material
// layout's state object, the interned draw key that patched it, the fixed state hash, the hints, the lookup
// lifetime, the primitive, the target's formats / size). false: not memoisable (an id 0 is re-patched every draw).
bool Gta4NativeGraphicsSystem::NdpShPipeKey(const NativeCommand& view, uint32_t primitive_type,
                                            const NativeRenderingTarget& target, std::array<uint64_t, 14>& key) const {
  const QuestDrawKey& k = view.quest_draw_key;
  if (!k.targets || !k.fixed || !k.material || !k.texset || !k.streamset || !view.pipeline_state) return false;
  key = {uint64_t(reinterpret_cast<uintptr_t>(view.pipeline_state.get())),
         uint64_t(reinterpret_cast<uintptr_t>(view.quest_hint_state)),
         view.pipeline_memo_signature,
         uint64_t(view.quest_pipeline_identity),
         uint64_t(native_pipeline_lookup_lifetime_.epoch()),
         uint64_t(k.targets),
         uint64_t(k.fixed),
         uint64_t(k.material),
         uint64_t(k.texset),
         uint64_t(k.streamset),
         uint64_t(primitive_type) | uint64_t(view.temporal_composite_mode) << 32 | uint64_t(uint32_t(view.type)) << 40 |
             uint64_t(view.temporal_instance ? 1u : 0u) << 56,
         view.recorded_fixed_function_state_hash,
         uint64_t(uint32_t(target.depth_format)) | uint64_t(target.color_attachment_mask) << 32 |
             uint64_t(uint32_t(target.samples)) << 48,
         uint64_t(target.width) | uint64_t(target.height) << 32};
  return true;
}
// The lookup has no mode that returns a variant or notes the draw for a measurement (GetOrCreateDrawPipeline's
// special paths): only then may a member skip it.
bool Gta4NativeGraphicsSystem::NdpShPipePlain() const {
  // (quest_nfg::kCeilAtlasNullFs, nfg_phase.h, is included after this file: its value, pinned by run_ndp_tests.sh)
  constexpr uint32_t kNfgCeilAtlasNullFs = 1024u;
  return !nd_geom_live_ && !m28_light_const_ && !n5_seft_capture_ && !nd_d5_draws_ &&
         !(nfg_ceiling_bits_ & kNfgCeilAtlasNullFs) && !(n3_bits_.load(std::memory_order_relaxed) & 1u) &&
         !g_ucp_rec_check.load(std::memory_order_relaxed);
}

// A fast native at the deferral point (graphics_system.cpp, after the fixed-state check and the target test; never
// with a pending clear scope -- the caller refuses that as `head`). kShWhyCount = deferred into the pending chain;
// the caller does the old body's per-draw bookkeeping and `continue`s. Each test, in order, is what the member's own
// draw would have proven (arm a's head proof, nd_af_head.inc NdAfHeadProve), plus F1's byte checks of the banks the
// segment shares.
uint8_t Gta4NativeGraphicsSystem::NdpShTryDefer(const NativeCommand& view, const quest_ndp::NdpDraw& d,
                                                uint32_t ndp_di, const NativeRenderingTarget& target, bool ring_ok,
                                                bool b) {
  using namespace quest_ndp;
  NdpSh& s = *ndp_sh_;
  ShChain& c = s.chain;
  const uint64_t t0 = g_qcpu_rec_level >= 1 && !b && (g_ndp_sh_tick++ & 15u) == 0 ? QcpuNowNs() : 0;
  // Check in the same run: the parts of a timed deferral (added only when it is accepted, as defer_ns)
  std::array<uint64_t, kShDpCount> part{};
  uint64_t tp = t0;
  const auto stamp = [&](uint8_t p) {
    if (!t0) [[likely]] return;
    const uint64_t now = QcpuNowNs();
    part[p] += now - tp;
    tp = now;
  };
  // D1-D8 (gta4_quest_c_sh_diag, O-CL B only): this sample's diag record
  ShDiag* const dg = b && ndp_sh_diag_ && ndp_ocl_ && ndp_ocl_->s1d.on ? &ndp_ocl_->s1d : nullptr;
  // cost A: what this call learns about the native, for its single (NdpShBeforeSingle) if it is refused
  s.pre_ndp = ndp_di;
  s.pre_view = &view;
  s.pre_cls_ok = s.pre_facts_ok = s.pre_rest_ok = false;
  if (dg && !dg->s1b) return kShWhyHead;  // D8: this sample's B is the C-1 walk (no S1)
  const ShRec rec{true, d.slot, d.lean_frame, d.record};
  if (const uint8_t why = c.Continues(ndp_di, rec); why != kShWhyCount) {
    // (the previous native was a single that could not head a chain: its reason, e.g. regs / ring / tex / cls)
    if (why == kShWhyHead && !c.head && s.head_why_ndp != UINT32_MAX && s.head_why_ndp + 1 == ndp_di) {
      if (s.head_why != kShWhyLone) return s.head_why;
      // after a single the peek kept from heading for a core part, this native's refusal is the one the reference
      // arm would name: the tests before link item 2 in this function's order (ShPeekedNextWhy). The run class is
      // kept for cost A (its single reuses it, as after any refusal at the class test).
      const bool tex = (d.flags & (kFlagTexBind | kFlagVsTex)) != 0;
      bool cls_ok = false, draw_ok = false, target_same = false;
      if (ring_ok && !tex) {
        s.pre_cls = NdAfRunClass(view, target, false);
        s.pre_cls_ok = true;
        cls_ok = s.pre_cls == kNdAfRunShadow;
        DrawIndexedPrimitiveCommand draw{};
        draw_ok = cls_ok && NdpShBlockableDraw(view, draw);
        target_same = draw_ok && NdFactsTargetHash(*view.pipeline_state) == s.peek_target;
      }
      const uint8_t pw = ShPeekedNextWhy(ring_ok, tex, cls_ok, draw_ok, target_same);
      if (pw == kShWhyLink && !b) ++g_ndp_ls.link[ShLinkItemOf(kNdLinkTarget)];
      return pw;
    }
    return why;
  }
  if (!ring_ok) return kShWhyRing;
  if (d.flags & (kFlagTexBind | kFlagVsTex)) return kShWhyTex;
  s.pre_cls = NdAfRunClass(view, target, false);
  s.pre_cls_ok = true;
  if (s.pre_cls != kNdAfRunShadow) return kShWhyCls;
  DrawIndexedPrimitiveCommand draw{};
  if (!NdpShBlockableDraw(view, draw)) return kShWhyCls;
  // The run link (nd_masks.inc NdRunLinkFail afull_x items 1-8) from the chain's last element, on the record's masks.
  auto* mv = NdpShMutableView(ndp_view_, ndp_view_i_, &view);
  if (!mv) return kShWhyHead;  // (cannot happen: the walk's view is the last one filled)
  NdpShSetMasks(*mv, QuestLeanArenas()[d.slot], d.record, s.cur_follows);
  NdDrawFacts x = NdAfRecorderFacts(view, (g_nd_af_lean & kNdAfLeanRLite) != 0);
  x.isolated |= target.temporal_shader;
  mv->nd_cmd = {};  // (the masks never outlive this draw's facts; the shared rest does not read them)
  stamp(kShDpFacts);
  // Link item 6 (the shared rest) last: with cost B it is computed only when items 1-7 passed (NdRunLinkFail tests it
  // last, so a refusal at 1-7 is the same answer; at item 6 the link is re-run with the rest, exactly as before).
  ShRestVal rv{};
  bool rest_done = false;
  const auto rest = [&] {
    if (!rest_done && (x.family & 4u)) {
      rv = NdpShSharedRest(view, target);
      x.shared_rest = rv.rest;
    }
    rest_done = true;
    stamp(kShDpShared);
  };
  if (!(ndp_sh_cost_ & kShCostB)) rest();
  uint8_t link = NdRunLinkFail(s.last_facts, x, kNdKeyAfullX);
  if (link == kNdLinkShared && !rest_done) {
    rest();
    link = NdRunLinkFail(s.last_facts, x, kNdKeyAfullX);
  }
  // L1 / L4 (cost bits 4096 / 8192): link item 2 (core) with cores that differ only in the vertex declaration / strides
  // (the core without them is the chain's, NdpShCoreNv) is judged again with the chain last's core: the rest of the
  // link (family, masks, vs / ps groups, isolation, page, shared rest) as for any member. How the member is drawn is
  // the pipeline item's below (its stock pipeline is not the head's then): L1 the head's member pipeline proven
  // equivalent, L4 its own. Off (bits clear): one test.
  const bool cost_lx = (ndp_sh_cost_ & (kShCostL1 | kShCostL4)) != 0;
  // (the L work of a timed deferral -- t0: 1 of 16, never in B -- whatever its outcome: c1sh2 l_ns / l_timed)
  struct LTimer {
    uint64_t ns = 0;
    ~LTimer() {
      if (ns) [[unlikely]] {
        g_ndp_ls.r2.l_ns += ns;
        ++g_ndp_ls.r2.l_timed;
      }
    }
  } l_timer;
  bool l_link = false;
  if (link == kNdLinkCore && cost_lx) [[unlikely]] {
    const uint64_t tl = t0 ? QcpuNowNs() : 0;
    if (s.core_nv_ok && NdpShCoreNv(view, x.vs_hash, x.ps_hash, x.prim) == s.core_nv) {
      l_link = true;
      NdDrawFacts xl = x;
      xl.core = s.last_facts.core;
      link = NdRunLinkFail(s.last_facts, xl, kNdKeyAfullX);
      if (link == kNdLinkShared && !rest_done) {
        rest();
        xl.shared_rest = x.shared_rest;
        link = NdRunLinkFail(s.last_facts, xl, kNdKeyAfullX);
      }
    } else if (!b) {
      ++g_ndp_ls.r2.l_why[kShLwCore];
    }
    if (tl) l_timer.ns += QcpuNowNs() - tl;
  }
  // V (cost bit 1024): item 4 (VS groups above c11 changed since the previous record) only guards what a member reads
  // from its window's prefix -- c12+ (c0..c11 are its own record). A member in a FRESH window reads its own bank there
  // (the prefix of a chain's first member), so item 4 becomes "fresh window" (vs_fresh): the link is judged without it
  // (items 1-3 passed, 5-8 as before; F1 still compares the PS bank and the shared bytes with the head's). (after an L
  // conversion of item 2, with the chain last's core)
  bool vs_fresh = false;
  if (link == kNdLinkVs && (ndp_sh_cost_ & kShCostV)) {
    NdDrawFacts xv = x;
    if (l_link) xv.core = s.last_facts.core;
    xv.vs_changed = 0;
    link = NdRunLinkFail(s.last_facts, xv, kNdKeyAfullX);
    if (link == kNdLinkShared && !rest_done) {
      rest();
      xv.shared_rest = x.shared_rest;
      link = NdRunLinkFail(s.last_facts, xv, kNdKeyAfullX);
    }
    vs_fresh = link == kNdLinkOk;
  }
  s.pre_x = x;
  s.pre_facts_ok = true;
  s.pre_rest_ok = rest_done || !(x.family & 4u);
  if (link != kNdLinkOk) {
    if (!b) ++g_ndp_ls.link[ShLinkItemOf(link)];
    // D-core (gta4_quest_c_sh_diag bit 2): which part of item 2 differs, and whether the native would continue one of
    // the last chains (an X .. X Y X .. pattern: L4's candidates)
    if (link == kNdLinkCore && s.dcore && !b) [[unlikely]] {
      const ShCoreParts xp = NdpShCorePartsOf(view, x);
      ++g_ndp_ls.r2.core_why[ShCoreWhyOf(s.core_last, xp)];
      if (ShCoreDeclOnly(s.core_last, xp)) ++g_ndp_ls.r2.core_m;
      for (uint32_t k = 0; k < kShRejoin && k < s.prev_chain_n; ++k)
        if (s.prev_chains[(s.prev_chain_n - 1 - k) % kShRejoin] == std::make_pair(x.target, x.core)) {
          ++g_ndp_ls.r2.rejoin[k];
          break;
        }
    }
    return link == kNdLinkMask ? kShWhyMasks : kShWhyLink;
  }
  // The head's stock pipeline (the call RecordIndexedPrimitive makes), hence its member pipeline. Cost D: a view whose
  // draw key equals the key of one that returned `stock` in this chain skips the lookup (1 of 16 looked up: pipe_bad).
  // m_pipe / m_stock / l_kind = how a member whose stock pipeline is not the head's is drawn (L1 / L4; 0 = the head's,
  // as before).
  uint64_t m_pipe = 0, m_stock = 0;
  uint8_t l_kind = 0;
  {
    std::array<uint64_t, 14> pk{};
    const bool pk_ok =
        (ndp_sh_cost_ & kShCostD) && !s.pipe_memo_off && NdpShPipeKey(view, draw.primitive_type, target, pk);
    if (pk_ok && s.pipe_key_ok && pk == s.pipe_key) {
      ++g_ndp_ls.pipe_hit;
      if ((++s.pipe_tick & 15u) == 0) [[unlikely]] {
        ++g_ndp_ls.pipe_chk;
        if (GetOrCreateDrawPipeline(view, draw.primitive_type, target, 0, false) != s.stock) {
          ++g_ndp_ls.pipe_bad;
          // The 14-word key just proved not to be a full identity of the lookup: no member of this frame trusts a key
          // again (every later one does its own GetOrCreateDrawPipeline, as on the path).
          s.pipe_key_ok = false;
          s.pipe_memo_off = true;
          return kShWhyPipe;
        }
      }
    } else if (cost_lx && pk_ok && s.l_key_ok && pk == s.l_key) [[unlikely]] {
      // cost D's memo for an L-converted draw key -- its lookup gave l_stock in this chain, drawn as l_kind with
      // l_pipe (1 of 16 looked up again: pipe_bad, then no key is trusted for the rest of the S1 frame)
      ++g_ndp_ls.pipe_hit;
      if ((++s.pipe_tick & 15u) == 0) [[unlikely]] {
        ++g_ndp_ls.pipe_chk;
        if (GetOrCreateDrawPipeline(view, draw.primitive_type, target, 0, false) != s.l_stock) {
          ++g_ndp_ls.pipe_bad;
          s.pipe_key_ok = s.l_key_ok = false;
          s.pipe_memo_off = true;
          return kShWhyPipe;
        }
      }
      m_pipe = s.l_pipe;
      m_stock = NativeVulkanHandleIdentity(s.l_stock);
      l_kind = s.l_kind;
    } else {
      const VkPipeline stock = GetOrCreateDrawPipeline(view, draw.primitive_type, target, 0, false);
      if (stock != s.stock) {
        if (!cost_lx || !stock) return kShWhyPipe;
        // its single's pipeline is not the head's. L1: the head's member pipeline when it is this native's own up to
        // object identity -- the stock keys equal outside the vertex fields and the member vertex input states equal
        // word for word (NdpSh::StockInfoOf; 1 of 16 answers rebuilt from scratch: l_chk / l_bad, the rebuilt answer
        // used). L4: its own stock pipeline's ready R = 12 shadow-family member pipeline (the note its lookup just
        // made, as a head's capture reads it).
        const uint64_t tl = t0 ? QcpuNowNs() : 0;
        const bool plain = NdpShPipePlain();
        bool l1_equiv = false;
        uint8_t l1_why = kShLwKey;
        if (plain && (ndp_sh_cost_ & kShCostL1) && view.pipeline_state) {
          const NdpSh::StockInfo* const mi = s.StockInfoOf(*this, stock, *view.pipeline_state);
          const NdpSh::StockInfo* const hi = s.head_info;
          if (!mi->ok || !hi || !hi->ok || !(mi->nv == hi->nv)) {
            l1_why = kShLwKey;
          } else if (!mi->vi || mi->vi != hi->vi) {
            l1_why = kShLwVi;
          } else {
            l1_equiv = true;
            if (!b && (++s.l_tick & 15u) == 0) [[unlikely]] {
              // (both sides rebuilt -- the member's answer from its view's state, the head's from the head's state
              // captured with it; then the equivalence itself recompared on the rebuilt facts)
              ++g_ndp_ls.r2.l_chk;
              if (!s.StockInfoRecheck(*this, stock, *view.pipeline_state, *mi) || !s.head_state ||
                  !s.StockInfoRecheck(*this, s.stock, *s.head_state, *hi)) {
                ++g_ndp_ls.r2.l_bad;
                l1_equiv = false;
                l1_why = kShLwVi;
              }
            }
          }
        }
        VkPipeline own = VK_NULL_HANDLE;
        if (plain && (ndp_sh_cost_ & kShCostL4) && !l1_equiv && nd_af_mp_) {
          NdAfMemberState& mp = *nd_af_mp_;
          if (mp.note.command == &view && mp.note.base == stock && NdpShShadowEntryOk(mp.note.entry))
            own = mp.note.entry->member;
        }
        const ShLPick pick = ShLPickOf(ndp_sh_cost_, plain, l1_equiv, l1_why, own != VK_NULL_HANDLE);
        if (tl) l_timer.ns += QcpuNowNs() - tl;
        if (!pick.kind) {
          if (!b) ++g_ndp_ls.r2.l_why[pick.why];
          return kShWhyPipe;
        }
        l_kind = pick.kind;
        m_pipe = l_kind == kShLfL4 ? NativeVulkanHandleIdentity(own) : 0;
        m_stock = NativeVulkanHandleIdentity(stock);
        if (pk_ok && plain) {
          s.l_key = pk;
          s.l_key_ok = true;
          s.l_stock = stock;
          s.l_pipe = m_pipe;
          s.l_kind = l_kind;
        }
      } else if (pk_ok && NdpShPipePlain()) {
        s.pipe_key = pk;
        s.pipe_key_ok = true;
      }
    }
  }
  stamp(kShDpPipe);
  // Exactly the head's vertex stream and ID binding.
  std::array<bool, kVertexStreamCount> required{};
  if (!QuestRequiredVertexStreams(view, required)) return kShWhyStream;
  uint32_t stream = UINT32_MAX, streams = 0;
  for (uint32_t i = 0; i < kVertexStreamCount; ++i)
    if (required[i]) {
      stream = i;
      ++streams;
    }
  if (streams != 1 || stream != s.stream || NdAfIdBindingOf(*view.pipeline_state) != s.id_binding)
    return kShWhyStream;
  const auto& stream_state = view.pipeline_state->vertex_streams[stream];
  const auto& resource = view.vertex_buffers[stream];
  if (!stream_state.stride || !resource || stream_state.offset >= resource->payload.size()) return kShWhyStream;
  // The member key (the head proof's, nd_af_head.h NdAfMemberKeyOfCommand) with the compact span tag, in the cache.
  bool vc_seen = false, vc_ready = false;  // D4 / F3: the vertex-cache range the key read, and its readiness
  uint64_t key = NdAfMemberKeyOfCommand(
      [](uint64_t hash, uint64_t value) { return NdMix(hash, value); }, view, stream, draw.start_index,
      draw.index_count, draw.base_vertex,
      NdAfVcOrderIndependent(view.fixed_function_state, draw.index_count, REXCVAR_GET(gta4_native_vertex_cache_order),
                             NativeBlendEnableMask(view.fixed_function_state.blend_controls, 0xFu)),
      [&vc_seen, &vc_ready](const NativeVertexCacheRange& range) {
        vc_seen = true;
        vc_ready = range.state.load(std::memory_order_acquire) == NativeVertexCacheRange::kReady;
        return vc_ready;
      });
  // F3 (gta4_quest_c_sh_fix bit 2): a range that exists but is not ready may flip before path A's draw -- refused
  if ((ndp_sh_fix_ & 2u) && vc_seen && !vc_ready) return kShWhyNoBlock;
  {
    NdShSpan sp;
    if ((sp.compact = NdAfShSpan(*view.pipeline_state, stream, sp.off, sp.span))) key = NdMix(key, NdShSpanKeyTag(sp));
  }
  NdAfBlockState& blocks = *nd_af_block_;
  const bool has_prev = !c.members.empty();
  uint64_t block = 0;
  uint32_t j = 0;
  // M (cost bit 2048): the previous member's block is the chain's (s.m_blk, the same map element
  // NdAfPositionOfKey's first branch finds): position prev_j + 1 without the map lookups; 1 of 16 hits re-run the
  // lookups (pos_chk; a disagreement is pos_bad, must 0, and the looked-up answer is used).
  NdAfBlock* blkp = nullptr;
  bool alloc_ok = false;
  const uint64_t prev_block = has_prev ? c.members.back().block : 0;
  const uint32_t prev_j = has_prev ? c.members.back().j : 0;
  if ((ndp_sh_cost_ & kShCostM) && has_prev && s.m_blk && s.m_blk_id == prev_block &&
      ShNextInBlock(s.m_blk->keys, prev_j, key)) {
    block = prev_block;
    j = prev_j + 1;
    blkp = s.m_blk;
    alloc_ok = s.m_alloc_ok;
    if (!b) ++g_ndp_ls.r2.pos_hit;
    // (B's rechecks on their own tick and counter, so pos_chk is 1 of 16 of pos_hit's population; pos_bad stays a
    // must-zero for both)
    if (((b ? ++s.pos_tick_b : ++s.pos_tick) & 15u) == 0) [[unlikely]] {
      ++(b ? g_ndp_ls.r2.pos_chk_b : g_ndp_ls.r2.pos_chk);
      uint64_t block2 = 0;
      uint32_t j2 = 0;
      const bool found = NdAfPositionOfKey(blocks, key, true, prev_block, prev_j, block2, j2);
      NdAfBlock* const blk2 = found ? &blocks.cache.blocks.at(block2) : nullptr;
      if (!found || block2 != block || j2 != j || blk2 != blkp || (blocks.allocs.count(blk2->alloc) != 0) != alloc_ok) {
        ++g_ndp_ls.r2.pos_bad;
        if (!found) return kShWhyNoBlock;
        block = block2;
        j = j2;
        blkp = blk2;
        alloc_ok = blocks.allocs.count(blk2->alloc) != 0;
      }
    }
  }
  if (!blkp) {  // (SDC earlier: the block map through the side table; off = the map lookups)
    if (!NdAfPositionOfKeyFast(blocks, key, has_prev, prev_block, prev_j, block, j, blkp)) return kShWhyNoBlock;
    alloc_ok = quest_sdc_bfast::AllocOk(blocks.fast, blocks.allocs, block, blkp->alloc);
  }
  NdAfBlock& blk = *blkp;
  if (j >= blk.icount.size() || draw.index_count != blk.icount[j] || blk.layout.stride == 0 || !alloc_ok ||
      j >= 65536)
    return kShWhyIcount;
  if (l_kind == kShLfL4) {  // (L4: its own member pipeline reads the block at its own compact span)
    if (!NdAfShStrideOk(*view.pipeline_state, stream, blk.layout.stride)) {
      if (!b) ++g_ndp_ls.r2.l_why[kShLwStride];
      return kShWhyStride;
    }
  } else if (s.stride ? blk.layout.stride != s.stride
                      : !NdAfShStrideOk(*view.pipeline_state, stream, blk.layout.stride)) {
    return kShWhyStride;
  }
  // The stencil state BindCommonDrawState would set (UpdateStencil's six values; the segment carries it).
  const NativeFixedFunctionState& fixed = view.fixed_function_state;
  const NativeStencilMaskRefState front_ref = {fixed.stencil_reference, fixed.stencil_mask, fixed.stencil_write_mask};
  const NativeStencilMaskRefState back_ref = {fixed.back_stencil_reference, fixed.back_stencil_mask,
                                              fixed.back_stencil_write_mask};
  const NativeStencilMaskRefSelection sel = SelectNativeStencilMaskRef(
      fixed.two_sided_stencil != 0,
      static_cast<ui::vulkan::VulkanProvider*>(provider_.get())->vulkan_device()->properties().separateStencilMaskRef,
      fixed.cull_mode, front_ref, back_ref);
  if (fixed.stencil_enable && !sel.representable) return kShWhyStencil;
  const NativeStencilMaskRefState& back = sel.use_separate_faces ? sel.back : sel.front;
  ShMember m;
  m.ndp = ndp_di;
  m.block = block;
  m.j = j;
  m.ibase = blk.ibase[j];
  m.icount = blk.icount[j];
  m.stencil = {sel.front.reference, sel.front.compare_mask, sel.front.write_mask,
               back.reference,      back.compare_mask,      back.write_mask};
  m.pipe = m_pipe;  // (0 = the head's member pipeline)
  m.stock = m_stock;
  m.lflags = uint8_t((l_link ? uint32_t(kShLfLink) : 0u) | l_kind);
  if (m.lflags) m.dflags |= kShDfL;
  if (!m.icount) return kShWhyIcount;
  stamp(kShDpKey);
  // F1 (always on): the banks the segment shares, byte for byte. The ring holds every bank of this recording.
  const uint8_t* const ring = worker_constant_ring_.mapping;
  const uint64_t ring_bytes = worker_constant_ring_.capacity;
  if (!ring || uint64_t(d.vs_off) + std::min<uint32_t>(d.vs_bytes, kShWinPrefix) > ring_bytes ||
      uint64_t(d.ps_off) + std::max<uint32_t>(d.ps_bytes, s.ps_bytes) > ring_bytes ||
      uint64_t(s.ps_off) + std::max<uint32_t>(d.ps_bytes, s.ps_bytes) > ring_bytes)
    return kShWhyRing;
  //  PS: the head's PS bank in every group the PS reads (the member draws with the head's PS offset; a pipeline without
  //  a pixel shader reads no PS bank)
  if (d.ps_off != s.ps_off && view.pipeline_state->pixel_shader_resource &&
      !ShPsJoin(ring + d.ps_off, d.ps_bytes, ring + s.ps_off, s.ps_bytes, x.ps_read, uint32_t(kPixelConstantsSize))) {
    if (dg) ++dg->ps_ne;
    return kShWhyPsBank;
  }
  //  shared: the member's shared block outside the arrays no S1 shader reads (R = 12: no L_sh) equals the head's
  if (x.family & 4u) {
    if (!rest_done) rest();
    if (!rv.bytes_rest || rv.bytes_rest != s.head_bytes_rest) {
      if (dg) ++dg->sh_ne;
      return kShWhyShBank;
    }
  }
  //  VS: c12+ come from the window's prefix (its first member's bank): a differing read group or a read past that
  //  bank's copy opens a fresh window whose prefix is this member's bank (the segment splits there, nothing else)
  bool fresh = c.members.empty();
  if (vs_fresh) fresh = true;  // V: item 4 would have refused it -- its own bank is its window's prefix
  if (!fresh && s.win.open) {
    const uint8_t pfx = ShVsPrefixJoin(ring + d.vs_off, d.vs_bytes, ring + s.win.first_off, s.win.first_copied,
                                       x.vs_read);
    if (pfx != kShPfxOk) {
      fresh = true;
      if (!b) ++(pfx == kShPfxBank ? g_ndp_ls.f1_pfx : g_ndp_ls.f1_vsb);
      if (dg) {
        ++(pfx == kShPfxBank ? dg->pfx_ne : dg->vsb_gt);
        m.dflags |= pfx == kShPfxBank ? kShDfPfx : kShDfPast;
      }
    }
  }
  // Its record slot (the window opens at the chain's first member, at F1's fresh window; a chunk at the cap).
  if (!s.win.Place(fresh, d.vs_off, d.vs_bytes, m.window, m.q)) return kShWhyCap;
  if (vs_fresh && !b) ++g_ndp_ls.r2.vs_fresh;  // (every placed conversion, a chain's first member too)
  if (b && (s.frame_cost & kShCostGa) && NdpOclS1Neg() == kShNegGather) [[unlikely]]
    NdpShGaMark(s, m, ring, ring_bytes);  // the gather control (O-CL B, gta4_quest_c_ocl_nc 6)
  if (l_kind != kShLfL4) s.stride = blk.layout.stride;  // (s.stride: the head member pipeline's block stride)
  if (m.lflags && !b) [[unlikely]] {  // placed conversions
    if (l_link) ++g_ndp_ls.r2.l_link;
    if (l_kind == kShLfL1) ++g_ndp_ls.r2.l1;
    if (l_kind == kShLfL4) ++g_ndp_ls.r2.l4;
  }
  // The block stays (LRU) and lives until this submission completed (as the head proof touches it).
  blk.last_use = blocks.cache.frame;
  blk.gpu_last_use = std::max(blk.gpu_last_use, blocks.cache.stamp);
  if (dg) [[unlikely]] {
    ++dg->members;
    // D3 (placed members only; the block's GPU source, re-hashed at its build's submit)
    NdpShDiagBlock(*dg, blk, block, j,
                   NdpShSrcHash(view, stream, draw.start_index, draw.index_count, draw.base_vertex) | 1u, s.d_cur,
                   m.dflags);
    NdpSh::D5Place p;
    p.sample = dg->sample;
    p.window = m.window;
    p.q = m.q;
    p.vs_off = d.vs_off;
    p.vs_bytes = d.vs_bytes;
    p.fresh = s.win.opened;
    p.h_place = XXH3_64bits(ring + d.vs_off, std::min<uint32_t>(d.vs_bytes, kShRecBytes) / 16 * 16);
    s.d_cur.place.push_back(p);
    if (vc_seen) {
      m.dflags |= kShDfVc;
      ++dg->vc;
      const auto& ranges = view.index_buffer->vertex_cache_ranges;
      if (const auto found = ranges.find(uint64_t(draw.start_index) << 32 | draw.index_count);
          found != ranges.end() && found->second)
        s.d_cur.vc.push_back({dg->sample, found->second, vc_ready});
    }
  }
  // L: the probed single (the peek would have kept it from heading) got a member: a merge the peek loses
  if (s.peek_probe != UINT32_MAX && c.last_ndp == s.peek_probe) [[unlikely]] {
    if (!b) ++g_ndp_ls.r2.peek_bad;
    s.peek_probe = UINT32_MAX;
  }
  c.Append(m, rec);
  s.last_facts = x;
  ++s.frame_members;
  if (s.dcore) [[unlikely]] {  // (D-core: the chain's last element)
    const ShCoreParts xp = NdpShCorePartsOf(view, x);
    // a link item 2 conversion must differ from the chain's last element in the declaration / strides only
    // (l_cp_bad, must 0: NdpShCoreNv against the D-core split's own parts)
    if (l_link && !b && s.core_last.valid && !ShCoreDeclOnly(s.core_last, xp)) ++g_ndp_ls.r2.l_cp_bad;
    s.core_last = xp;
  }
  // The feed's run (fed singles) ends at a deferred member (open question 5: lone singles are counted). Cost E: only
  // when a run is open (NdAfBlockEndRun of a closed run changes nothing).
  if (!b && nd_af_block_frame_ && (!(ndp_sh_cost_ & kShCostE) || nd_af_block_->run_active))
    NdAfBlockEndRun(kNdAfEndNative);
  // M: the chain's block for its next member (taken after the feed's run end: the block cache's map erases nothing
  // inside a frame, so the element stays where it is whatever the run's plan inserted)
  s.m_blk = blkp;
  s.m_blk_id = block;
  s.m_alloc_ok = alloc_ok;
  stamp(kShDpPlace);
  if (t0) [[unlikely]] {
    g_ndp_ls.defer_ns += QcpuNowNs() - t0;
    ++g_ndp_ls.defer_timed;
    for (uint32_t i = 0; i < kShDpCount; ++i) g_ndp_ls.defer_part_ns[i] += part[i];
  }
  return kShWhyCount;
}

// The pending chain's segments (before anything else is emitted). Nothing pending: the chain ends (whatever follows
// rebinds), nothing is recorded.
void Gta4NativeGraphicsSystem::NdpShFlush(VkCommandBuffer command_buffer, bool b) {
  using namespace quest_ndp;
  NdpSh& s = *ndp_sh_;
  ShChain& c = s.chain;
  g_ndp_sh_flush_drew = false;
  s.m_blk = nullptr;  // (M: the chain ends here)
  if (!c.Pending()) {
    if (c.head && !c.head_used && !b) ++g_ndp_ls.lone;
    c.End();
    return;
  }
  const uint64_t t0 = g_qcpu_rec_level >= 1 && !b && (g_ndp_sh_tick++ & 15u) == 0 ? QcpuNowNs() : 0;
  const bool head_in_seg = c.head_in_seg;
  // cost F: the scratch vectors persist (no two heap vectors per run)
  const bool cost_f = (ndp_sh_cost_ & kShCostF) != 0;
  std::vector<NdAfLiveMember> local_members;
  std::vector<NdAfLiveSegment> local_segments;
  std::vector<NdAfLiveMember>& members = cost_f ? s.f_members : local_members;
  std::vector<NdAfLiveSegment>& segments = cost_f ? s.f_segments : local_segments;
  members.clear();
  members.reserve(c.members.size());
  // D6 (diag, B): the members' native index and flags (the segment list of a DIFF sample)
  ShDiag* const dg = b && ndp_sh_diag_ && ndp_ocl_ && ndp_ocl_->s1d.on ? &ndp_ocl_->s1d : nullptr;
  std::vector<std::pair<uint32_t, uint8_t>> d6;
  if (dg) [[unlikely]]
    for (const ShMember& x : c.members) d6.push_back({x.ndp, x.dflags});
  // the members' pipelines (0 = the head's member pipeline) and L flags; `multi` = a member is drawn with another
  // member pipeline than the head's (L4: the segments split there, one bind per run of segments)
  std::vector<uint64_t>& pipes = s.f_pipes;
  pipes.clear();
  bool multi = false;
  uint64_t l_members = 0, l1_members = 0, l4_members = 0;
  // (B only: the members' L flags, for the control's changed members and victims; persistent scratch)
  std::vector<uint8_t>& lflag_of = s.f_lflags;
  lflag_of.clear();
  s.f_ga.clear();  // the gather control's marks (B with gta4_quest_c_ocl_nc 6 only)
  if (b && ndp_ocl_ && NdpOclS1Neg() == kShNegGather) [[unlikely]]
    for (const ShMember& x : c.members) s.f_ga.push_back(x.ga_shift ? 1u : 0u);
  for (const ShMember& x : c.members) {
    NdAfLiveMember m;
    m.block = x.block;
    m.j = x.j;
    m.window = x.window;
    m.q = x.q;
    m.ibase = x.ibase;
    m.icount = x.icount;
    m.stencil = x.stencil;
    members.push_back(m);
    pipes.push_back(x.pipe);
    multi = multi || x.pipe != 0;
    l_members += x.lflags != 0;
    l1_members += (x.lflags & kShLfL1) != 0;  // (B's L members per kind)
    l4_members += (x.lflags & kShLfL4) != 0;
    if (b) lflag_of.push_back(x.lflags);
  }
  std::vector<uint64_t> run_stock;  // (K1 only: the stock pipeline of each L4 run)
  if (multi && k1_) [[unlikely]]
    for (const ShMember& x : c.members) run_stock.push_back(x.stock);
  c.members.clear();
  c.End();
  s.win.Close();
  const uint32_t slot = active_frame_slot_;
  // The head's binds must still be the command buffer's (every emitter flushes first; this is the tripwire).
  if (slot >= 2 || slot != s.win_slot || ubo_bound_layout_ != pipeline_layout_ ||
      slot >= worker_ring_ubo_sets_.size() || ubo_bound_set_ != worker_ring_ubo_sets_[slot] ||
      ubo_bound_offsets_[1] != s.ps_off || ubo_bound_offsets_[2] != s.shared_off || !s.member) {
    ++g_ndp_ls.head_x;
    g_ndp_ls.issue_fail += members.size();
    return;
  }
  NdAfLiveSegmentsInto(members, segments);
  // O-CL B only: the S1 negative control (gta4_quest_c_ocl_nc 2 / 3 / 5 / 6, latched per sample by NdpOclBBegin).
  // ocl_nc 6: the gather control (kShNegGather) draws B's segments unchanged -- its records were placed shifted
  // (NdpShGaMark) -- and counts the segments with such a member as its changed segments (below).
  const uint32_t neg_in = b && ndp_ocl_ ? NdpOclS1Neg() : 0u;
  const uint32_t neg = neg_in == kShNegGather ? 0u : neg_in;
  // (the control's changed segments are also counted BEFORE the L4 split -- the small-sample bound)
  if (neg_in) [[unlikely]] ShPreSegOf(segments, s.f_pre);
  if (multi) [[unlikely]] ShSplitByPipe(segments, members, pipes, s.f_split);  // (L4: no segment spans two pipelines)
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  if (!multi) {
    dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s.member);
    if (k1_) [[unlikely]] K1NoteMemberIssue(s.member, s.stock, uint32_t(members.size()), true, false);
  }
  g_ndp_sh_flush_drew = true;  // (the next single rebinds)
  // The binding 1 of the S1 set follows a re-created worker ring (as nd_af_window.inc rewrites nd_window_sets_).
  if (s.ring_cache[slot] != worker_constant_ring_.buffer) {
    const VkDescriptorBufferInfo info{worker_constant_ring_.buffer, 0, kPixelConstantsSize};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = s.sets[slot];
    write.dstBinding = 1;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    write.pBufferInfo = &info;
    dfn.vkUpdateDescriptorSets(vulkan_provider->vulkan_device()->device(), 1, &write, 0, nullptr);
    s.ring_cache[slot] = worker_constant_ring_.buffer;
  }
  NdAfBlockState& blocks = *nd_af_block_;
  struct Emit {
    Gta4NativeGraphicsSystem* gs;
    NdpSh* s;
    NdAfBlockState* blocks;
    const std::remove_reference_t<decltype(dfn)>* dfn;
    VkCommandBuffer cb;
    uint32_t slot;
    uint64_t neg_segments = 0;
    // (the block's vertex binding as bound -- the L-fetch control rebinds it shifted and back)
    VkBuffer vb_buffer = VK_NULL_HANDLE;
    VkDeviceSize vb_bound = 0, vb_end = 0;
    bool BindWindow(uint32_t window) {
      return gs->NdAfBindWindowSetOn(cb, s->sets[slot], s->shared_cache[slot], window, s->ps_off, s->shared_off);
    }
    bool BindBlock(uint64_t id) {
      const auto blk = blocks->cache.blocks.find(id);
      if (blk == blocks->cache.blocks.end()) return false;
      const auto alloc = blocks->allocs.find(blk->second.alloc);
      if (alloc == blocks->allocs.end()) return false;
      const auto page = blocks->pages.find(alloc->second.page);
      if (page == blocks->pages.end()) return false;
      const VkBuffer buffers[1] = {page->second.buffer};
      const VkDeviceSize base = alloc->second.offset;
      VkDeviceSize vb_offset = base + blk->second.layout.vb_offset, id_offset = base + blk->second.layout.id_offset;
      dfn->vkCmdBindVertexBuffers(cb, s->stream, 1, buffers, &vb_offset);
      dfn->vkCmdBindVertexBuffers(cb, s->id_binding, 1, buffers, &id_offset);
      dfn->vkCmdBindIndexBuffer(cb, page->second.buffer, base + blk->second.layout.ib_offset,
                                blk->second.layout.index32 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
      vb_buffer = page->second.buffer;
      vb_bound = vb_offset;
      vb_end = base + blk->second.layout.id_offset;  // (the ID region follows the vertices inside the allocation)
      return true;
    }
    void SetStencil(const std::array<uint32_t, 6>& v) {
      for (uint32_t face = 0; face < 2; ++face) {
        const VkStencilFaceFlags flag = face ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT;
        dfn->vkCmdSetStencilReference(cb, flag, v[face * 3 + 0]);
        dfn->vkCmdSetStencilCompareMask(cb, flag, v[face * 3 + 1]);
        dfn->vkCmdSetStencilWriteMask(cb, flag, v[face * 3 + 2]);
      }
    }
    void NegApplied() { ++neg_segments; }
    // (nd_af_member_plan.h NdAfNegNote): the changed segment and the member the control changed (UINT32_MAX = the k shift, every member; else the drop's / the shifted fetch's victim)
    // -- B's control samples count the L1 / L4 members it changed (c1sh2 nc_l_inj / nc_l1_inj / nc_l4_inj) and, the
    // changed segments before the L4 split (`pre`: each member's pre-split segment; neg_psegs, the small-sample bound)
    const std::vector<uint8_t>* lflags = nullptr;
    const std::vector<uint32_t>* pre = nullptr;
    const std::vector<NdAfLiveMember>* mem = nullptr;
    ShNegTally tally{};
    void NegAppliedSeg(const NdAfLiveSegment& seg, uint32_t victim) {
      ++neg_segments;
      tally.Note(seg, victim, lflags, pre);
    }
    // (the gather control's changed segment -- its changed L members are only the members whose record the gather
    // shifted, `ga` = NdpSh::f_ga; ShNegGaLKinds)
    void GaAppliedSeg(const NdAfLiveSegment& seg, const std::vector<uint8_t>& ga) {
      ++neg_segments;
      tally.Note(seg, UINT32_MAX, lflags, pre, &ga);
    }
    // (gta4_quest_c_ocl_nc 5, NdAfEmitSegmentRange neg 5): the segment's largest L1 / L4 member, drawn through the
    // block's vertex binding shifted by one dword (+4 bytes: every fetch stays inside the block's allocation, the ID
    // region follows the vertices; the dword keeps every attribute's component alignment), then the binding back.
    uint32_t NegFetchVictim(const NdAfLiveSegment& seg) const {
      return lflags && mem ? ShNegFetchVictim(*mem, *lflags, seg) : UINT32_MAX;
    }
    // (every L member of a victim segment is shifted, NdAfEmitSegmentRange neg 5)
    bool NegFetchL(uint32_t i) const { return lflags && i < lflags->size() && ((*lflags)[i] & (kShLfL1 | kShLfL4)); }
    bool DrawFetchShifted(uint32_t index_count, uint32_t first_index, uint32_t first_instance) {
      if (!vb_buffer || vb_bound + 4u > vb_end) return false;
      const VkDeviceSize shifted = vb_bound + 4u;
      dfn->vkCmdBindVertexBuffers(cb, s->stream, 1, &vb_buffer, &shifted);
      dfn->vkCmdDrawIndexed(cb, index_count, 1, first_index, 0, first_instance);
      dfn->vkCmdBindVertexBuffers(cb, s->stream, 1, &vb_buffer, &vb_bound);
      return true;
    }
    void Draw(uint32_t index_count, uint32_t first_index, uint32_t first_instance) {
      dfn->vkCmdDrawIndexed(cb, index_count, 1, first_index, 0, first_instance);
    }
  } emit{this, &s, &blocks, &dfn, command_buffer, slot};

  // cost F: the stencil the head's BindCommonDrawState left (the dynamic state survives the member pipeline's bind: it
  // declares the stencil dynamic, which the per-segment vkCmdSetStencil* already requires) seeds the loop, so a
  // segment with the head's stencil sets none. A deferring cache does not describe the command buffer: no seed.
  std::array<uint32_t, 6> seed_stencil{};
  const std::array<uint32_t, 6>* seed = nullptr;
  if (cost_f && !native_draw_state_cache_.deferring() && native_draw_state_cache_.last_stencil()) {
    seed_stencil = *native_draw_state_cache_.last_stencil();
    seed = &seed_stencil;
  }
  if (b && l_members) [[unlikely]] emit.lflags = &lflag_of;  // (the control's changed L members)
  if (neg_in) [[unlikely]] {
    emit.pre = &s.f_pre;
    emit.mem = &members;
  }
  // the gather control's changed segments -- every segment (after the L4 split, as the other controls count) holding
  // a member whose record the gather writes shifted, with its pre-split segment; its changed L1 / L4 kinds are only
  // those shifted members' (not every member as the k shift -- NdpShGaMark skips a vacuous record, and an L1 member
  // shares pipe 0 and so segments with plain members; ShNegGaLKinds)
  if (neg_in == kShNegGather) [[unlikely]]
    for (const NdAfLiveSegment& seg : segments)
      for (uint32_t i = seg.begin; i < seg.end && i < s.f_ga.size(); ++i)
        if (s.f_ga[i]) {
          emit.GaAppliedSeg(seg, s.f_ga);
          break;
        }
  const auto up_ok = [](uint32_t last_q) { return NdAfNegUpOk(last_q, kShRegs); };
  uint64_t drawn = 0;
  VkPipeline last_pipe = s.member;
  if (!multi) {
    drawn = NdAfEmitSegments(segments, members, neg, up_ok, emit, seed);
  } else {
    // L4: per run of segments with one member pipeline -- its bind (every member pipeline is created on
    // nd_pipeline_layout_ with the same dynamic states: sets 0..2, push constants and the dynamic state stay valid),
    // then the run's segments through the same loop. The window, the block and the stencil the previous run left set
    // carry over (NdAfEmitBound: a run starting on the same window / block binds neither again), and the runs are
    // ranges of `segments` (no copy, no heap allocation).
    NdAfEmitBound bound;
    bound.stencil = seed;
    uint64_t binds = 0;
    for (size_t i = 0; i < segments.size();) {
      const uint64_t p = pipes[segments[i].begin];
      size_t k = i;
      uint32_t run_members = 0;
      while (k < segments.size() && pipes[segments[k].begin] == p) {
        run_members += segments[k].end - segments[k].begin;
        ++k;
      }
      const VkPipeline pipe = p ? reinterpret_cast<VkPipeline>(static_cast<uintptr_t>(p)) : s.member;
      dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
      last_pipe = pipe;
      ++binds;
      if (k1_) [[unlikely]] {
        const uint64_t st = run_stock.size() > segments[i].begin ? run_stock[segments[i].begin] : 0;
        K1NoteMemberIssue(pipe, p && st ? reinterpret_cast<VkPipeline>(static_cast<uintptr_t>(st)) : s.stock,
                          run_members, true, false);
      }
      const uint64_t d =
          NdAfEmitSegmentRange(segments.data() + i, segments.data() + k, members, neg, up_ok, emit, bound);
      drawn += d;
      if (d != run_members) break;  // (a bind failed: issue_fail below)
      i = k;
    }
    if (!b && binds > 1) g_ndp_ls.r2.l_sw += binds - 1;
  }
  if (drawn != members.size()) g_ndp_ls.issue_fail += members.size() - drawn;
  uint64_t seg2 = 0;
  for (const NdAfLiveSegment& seg : segments) seg2 += seg.end - seg.begin >= 2;
  if (dg) [[unlikely]] {  // D6: B's segments of this sample
    for (const NdAfLiveSegment& seg : segments) {
      if (dg->segs.size() >= kShDiagSegCap) {
        ++dg->segs_over;
        continue;
      }
      ShDiagSeg x;
      x.ndp = seg.begin < d6.size() ? d6[seg.begin].first : UINT32_MAX;
      x.members = seg.end - seg.begin;
      x.window = seg.window;
      x.q0 = members[seg.begin].q;
      x.j0 = members[seg.begin].j;
      x.block = seg.block;
      x.index_count = seg.index_count;
      x.first_index = seg.first_index;
      x.first_instance = seg.first_instance;
      x.stencil_ref = (seg.stencil[0] & 0xFFu) | (seg.stencil[3] & 0xFFu) << 8;
      x.vs_hash = s.head_vs_hash;
      for (uint32_t i = seg.begin; i < seg.end && i < d6.size(); ++i) x.flags |= d6[i].second;
      if (head_in_seg && seg.begin == 0) x.flags |= kShDfHead;
      dg->segs.push_back(x);
    }
  }
  if (b) {
    NdpOclS1Note(drawn, segments.size(), seg2, emit.neg_segments);
    if (ndp_ocl_ && neg_in) [[unlikely]] ndp_ocl_->s1_nc_psegs += emit.tally.psegs;  // (pre-split)
    if (ndp_ocl_ && l_members) [[unlikely]] {  // B's L members / the L members the control changed
      ndp_ocl_->s1_l += l_members;
      ndp_ocl_->s1_nc_l += emit.tally.l;
      ndp_ocl_->s1_l1 += l1_members;  // (per kind)
      ndp_ocl_->s1_l4 += l4_members;
      ndp_ocl_->s1_nc_l1 += emit.tally.l1;
      ndp_ocl_->s1_nc_l4 += emit.tally.l4;
    }
  } else {
    g_ndp_ls.members += drawn;
    g_ndp_ls.segments += segments.size();
    g_ndp_ls.seg2 += seg2;
    ++g_ndp_ls.runs;
    if (ShHeadMerged(members.size(), head_in_seg)) ++g_ndp_ls.heads;  // (a head-only segment is no merge)
    if (head_in_seg) ++g_ndp_ls.head_seg;
  }
  // Every cached bind the flush changed is stale now: the next draw binds again (as NdAfLiveIssue). Cost F: only what
  // the flush bound -- the pipeline (and with it the dynamic-state trust and the push constants), set 2 (below), the
  // two vertex bindings, the stencil. Sets 0..1 stay known: nd_pipeline_layout_ is created from the very set layouts
  // 0..1 and push range of pipeline_layout_ (graphics_system.cpp, NdAfCreatePipelineLayout(draw_set_layouts.data(),
  // push_range, ...)), so binding set 2 with it disturbs neither (Vulkan pipeline-layout compatibility for sets 0..1
  // and push constants). The index buffer is not cached. A deferring cache is reset as before.
  // K (cost bit 256, with F): the member pipeline is GetOrCreatePipeline's create info with other modules and vertex
  // input (nd_af_member.inc NdAfMemberPipelineInfo), so it declares the recipe's 7 dynamic states as the stock pipeline
  // does: by Vulkan's rule (dynamic state stays valid across binds of pipelines that declare it dynamic) the viewport,
  // scissor, depth bias and blend constants the head left are still the command buffer's, and the stencil is the last
  // segment's (NdAfEmitSegments leaves every segment's stencil set before its draw). The cache keeps them with the
  // member pipeline as an all-dynamic pipeline, so the next single's bind keeps them under R11's kDynPersist and
  // re-emits only what differs (gta4_quest_r11_check bit 1 compares the cache with the live state). Only a full emit
  // (every member drawn), never in B (a negative control may change a draw, B's walk is the sample's).
  const bool k_keep = (ndp_sh_cost_ & kShCostK) && cost_f && !b && !neg && drawn == members.size() &&
                      !segments.empty() && !native_draw_state_cache_.deferring();
  if (k_keep) {
    // (the pipeline the flush bound last -- the head's member pipeline, or an L4 run's own)
    native_draw_state_cache_.KeepAfterExternalDraw(NativeVulkanHandleIdentity(last_pipe), s.stream, s.id_binding,
                                                   segments.back().stencil);
    ++g_ndp_ls.r2.k_keep;
  } else if (cost_f && !native_draw_state_cache_.deferring())
    native_draw_state_cache_.ForgetAfterExternalDraw(s.stream, s.id_binding);
  else
    native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  if (t0) [[unlikely]] {
    const uint64_t ns = QcpuNowNs() - t0;
    g_ndp_ls.flush_ns += ns;
    ++g_ndp_ls.flush_timed;
    if (multi) {  // (the flushes with L4 runs on their own, for the lock A/B's L4 attribution)
      g_ndp_ls.r2.l4_fl_ns += ns;
      ++g_ndp_ls.r2.l4_fl_timed;
    }
  }
}

// Right before a fast native single's RecordIndexedPrimitive (the caller flushed): the feed (not in B: the feed is the
// real atlas' bookkeeping, as the claims), and whether it may head a chain (its pipelines and binds are read at its
// draw, NdpShAtDraw).
void Gta4NativeGraphicsSystem::NdpShBeforeSingle(const NativeCommand& view, const quest_ndp::NdpDraw& d,
                                                 uint32_t ndp_di, const NativeRenderingTarget& target, bool ring_ok,
                                                 bool b) {
  using namespace quest_ndp;
  NdpSh& s = *ndp_sh_;
  if (s.chain.head && !s.chain.head_used && !b) ++g_ndp_ls.lone;
  s.chain.End();
  s.single_d = &d;
  s.single_di = ndp_di;
  s.single_b = b;
  s.single_target = &target;
  s.single_ok = false;
  auto* mv = NdpShMutableView(ndp_view_, ndp_view_i_, &view);
  if (!mv) return;
  NdpShSetMasks(*mv, QuestLeanArenas()[d.slot], d.record, s.cur_follows);
  // cost A: NdpShTryDefer refused this very native after computing its run class / facts (same view, masks, target
  // fields): they are reused (the feed takes the facts instead of a second NdAfRecorderFacts + shared rest).
  const bool pre = (ndp_sh_cost_ & kShCostA) && s.pre_ndp == ndp_di && s.pre_view == &view;
  NdDrawFacts pre_x{};
  bool pre_facts = false;
  if (pre && s.pre_facts_ok) {
    pre_x = s.pre_x;
    if ((pre_x.family & 4u) && !s.pre_rest_ok) pre_x.shared_rest = NdpShSharedRest(view, target).rest;
    pre_facts = true;
  }
  s.pre_ndp = UINT32_MAX;
  s.pre_view = nullptr;
  // L (cost bit 128): the peek -- the carrier visit's next native, read off its NdpDraw (and its declaration object),
  // against this single's (ShPeekOf: a reason = NdpShTryDefer refuses it for sure, so this single would head a chain
  // without members). Then the single heads none: no head capture at its draw (NdpShAtDraw is not called), no S1 (a
  // head-only segment merges nothing), no feed entry while the feed has no open run (it would start a run of 1, which
  // NdAfBlockFlush drops at the next run end). 1 of 16 peeked singles head anyway (the probe, not in B: peek_bad counts
  // a member of its chain -- a merge the peek loses; 0 by construction up to equal hashes in two shader objects). The
  // run class (cost A's, else computed once; it reads nothing the feed changes): with L on it is taken before the peek,
  // which runs only for a single that may head a chain (ShPeekGate), and it gates A2.
  const bool base_ok = ring_ok && !(d.flags & (kFlagTexBind | kFlagVsTex));
  uint8_t cls = kNdAfRunNone;
  bool cls_known = false;
  const auto cls_of = [&] {
    if (!cls_known) {
      cls = pre && s.pre_cls_ok ? s.pre_cls : NdAfRunClass(view, target, false);
      cls_known = true;
    }
    return cls;
  };
  const bool cost_l = (ndp_sh_cost_ & kShCostL) != 0;
  uint8_t peek = kShPkCount;
  bool next_list = true;
  if (ShPeekGate(ndp_sh_cost_, cost_l && base_ok && cls_of() == kNdAfRunShadow)) {
    const NdpDraw* const next =
        ndp_di + 1 < s.walk_end && ndp_di + 1 < g_ndp_frame_draws.size() ? &g_ndp_frame_draws[ndp_di + 1] : nullptr;
    // (with L1 / L4 on another declaration may continue the chain -- no declaration verdict, ShPeekDecl)
    const bool peek_decl = ShPeekDecl(ndp_sh_cost_);
    peek = ShPeekOf(d, next, peek_decl ? NdpShDeclHash<NativeVertexDeclaration>(d) : 0,
                    peek_decl && next ? NdpShDeclHash<NativeVertexDeclaration>(*next) : 0, recording_ring_serial_);
    next_list = !next || next->prim == uint8_t(xenos::PrimitiveType::kTriangleList);
    if (peek != kShPkCount && !b && (++s.peek_tick & 15u) == 0) [[unlikely]] {
      ++g_ndp_ls.r2.peek_chk;
      s.peek_probe = ndp_di;
      peek = kShPkCount;
    }
  }
  bool have_facts = false;
  if (!b && nd_af_block_frame_) {
    if (peek != kShPkCount && nd_af_block_ && !nd_af_block_->run_active) {
      nd_af_member_ = nullptr;  // (what NdAfBlockBeforeDraw does first: RecordIndexedPrimitive notes no sources)
      ++g_ndp_ls.r2.feed_skip;
    } else {
      // L's A2: a single without the refusal's facts (refused before them: head / rec_gap / ring / tex / cls, or
      // after a peeked single) gets the very facts the feed would compute, with the shared rest from cost C's memo
      // (cost A's argument: same view, masks and target; NdSharedRest's key rest with or without the bytes rest)
      if (ShA2Gate(ndp_sh_cost_, pre_facts, cost_l && !pre_facts && cls_of() == kNdAfRunNone)) {
        pre_x = NdAfRecorderFacts(view, (g_nd_af_lean & kNdAfLeanRLite) != 0);
        pre_x.isolated |= target.temporal_shader;
        if (pre_x.family & 4u) pre_x.shared_rest = NdpShSharedRest(view, target).rest;
        pre_facts = true;
        ++g_ndp_ls.r2.a2;
      }
      nd_af_pre_facts_ = pre_facts ? &pre_x : nullptr;
      NdAfBlockBeforeNative(view, target);
      nd_af_pre_facts_ = nullptr;
      if (nd_af_block_ && nd_af_block_->member_command == &view) {
        ++g_ndp_ls.fed;
        s.single_facts = nd_af_block_->last;  // (the feed's facts of this view: target, core, masks, shared rest)
        have_facts = true;
      }
    }
  }
  s.single_ok = base_ok && cls_of() == kNdAfRunShadow;
  s.head_why_ndp = ndp_di;  // (NdpShAtDraw clears it on a capture)
  s.head_why = !ring_ok                                      ? uint8_t(kShWhyRing)
               : (d.flags & (kFlagTexBind | kFlagVsTex)) ? uint8_t(kShWhyTex)
               : !s.single_ok                              ? uint8_t(kShWhyCls)
                                                           : uint8_t(kShWhyHead);
  if (s.single_ok && peek != kShPkCount) {  // L: a peeked single, no head capture at its draw
    s.single_ok = false;
    s.head_why = ShPeekWhy(peek, next_list);
    // (counted in peek[] only -- `lone` stays "a captured head without a member", as on the reference arm)
    if (!b) ++g_ndp_ls.r2.peek[peek];
    s.peek_target = NdFactsTargetHash(*view.pipeline_state);  // (link item 1 of the next native's replay)
    mv->nd_cmd = {};
    ndp_s1_single_ = nullptr;  // (RecordIndexedPrimitive draws it as the C-1 fast path does)
    return;
  }
  if (s.single_ok && !have_facts && pre_facts) {
    s.single_facts = pre_x;  // (cost A)
  } else if (s.single_ok && !have_facts) {
    s.single_facts = NdAfRecorderFacts(view, (g_nd_af_lean & kNdAfLeanRLite) != 0);
    s.single_facts.isolated |= target.temporal_shader;
    if (s.single_facts.family & 4u) s.single_facts.shared_rest = NdSharedRest(view, target, nullptr);
  }
  mv->nd_cmd = {};  // (the masks never outlive this draw's facts: RecordIndexedPrimitive does not read them)
  ndp_s1_single_ = &view;
}

// RecordIndexedPrimitive at the single's draw (its pipeline, sets, push constants, dynamic state, vertex / index
// buffers are bound; the feed noted its sources): the head capture. true = S1: the head's own draw is the chain's
// member 0 (its vkCmdDrawIndexed is skipped; its block key is cached and equal to the key its draw would build).
bool Gta4NativeGraphicsSystem::NdpShAtDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                                           VkPipeline pipeline, uint32_t drawn_count, const uint8_t* index_bytes,
                                           uint32_t index_count, uint32_t first_index, int32_t base_vertex,
                                           VkIndexType index_type, const bool* required_streams) {
  using namespace quest_ndp;
  (void)command_buffer;
  ndp_s1_single_ = nullptr;
  NdpSh& s = *ndp_sh_;
  // Check in the same run: this call's own part of a timed single (g_ndp_sh_single_t0, set by the walk)
  struct AtDrawTimer {
    uint64_t t0;
    ~AtDrawTimer() {
      if (t0) [[unlikely]] g_ndp_ls.single_ns[quest_ndp::kShSpAtDraw] += QcpuNowNs() - t0;
    }
  } at_draw_timer{g_ndp_sh_single_t0 ? QcpuNowNs() : 0};
  if (!s.single_ok || !s.single_d || !s.single_target || !nd_af_mp_ || !nd_af_block_) return false;
  // D2-D6 (diag, B): this sample's record; D8: a parity sample's B heads no chain (B = the C-1 walk)
  ShDiag* const dg = s.single_b && ndp_sh_diag_ && ndp_ocl_ && ndp_ocl_->s1d.on ? &ndp_ocl_->s1d : nullptr;
  if (dg && !dg->s1b) return false;
  const NdpDraw& d = *s.single_d;
  // Its family's member pipeline (RecordIndexedPrimitive's GetOrCreateDrawPipeline noted the stock pipeline): a ready
  // shadow family whose record is exactly c0..c11 of the VS bank (R = 12; L_ps / L_sh slots would need the arena).
  NdAfMemberState& mp = *nd_af_mp_;
  NdAfMemberState::Entry* e = mp.note.command == &command && mp.note.base == pipeline ? mp.note.entry : nullptr;
  s.head_why = kShWhyRegs;  // (no ready shadow family with R = 12: the member pipeline is missing or not compiled yet)
  if (!e || e->status != kNdAfMpReady || !e->member || !e->family || e->family->session_off ||
      !(e->family->mask_bits & kNdAfFamilyShadow) || e->family->list.size() != kShRegs)
    return false;
  for (uint32_t i = 0; i < kShRegs; ++i)
    if (e->family->list[i].bank != 0 || e->family->list[i].reg != i) return false;
  // Set 2 as BindCommonDrawState left it: the worker ring's set with the draw layout (the ring path).
  const uint32_t slot = active_frame_slot_;
  s.head_why = kShWhyRing;
  if (slot >= 2 || ubo_bound_layout_ != pipeline_layout_ || slot >= worker_ring_ubo_sets_.size() ||
      !worker_ring_ubo_sets_[slot] || ubo_bound_set_ != worker_ring_ubo_sets_[slot])
    return false;
  uint32_t stream = UINT32_MAX, streams = 0;
  for (uint32_t i = 0; i < kVertexStreamCount; ++i)
    if (required_streams[i]) {
      stream = i;
      ++streams;
    }
  const uint32_t id_binding = command.pipeline_state ? NdAfIdBindingOf(*command.pipeline_state) : UINT32_MAX;
  s.head_why = kShWhyStream;
  if (streams != 1 || id_binding == UINT32_MAX || stream >= kNdAfMaxIdBinding) return false;
  s.head_why_ndp = UINT32_MAX;  // (captured: the next native's refusals are its own)
  // (a probed single that captured a head -- probe_head / peek_chk is the share of peeked singles that would have
  // headed a chain, the base of L's saving)
  if (s.peek_probe == s.single_di && !s.single_b) ++g_ndp_ls.r2.probe_head;
  s.stock = pipeline;
  s.member = e->member;
  s.stream = stream;
  s.id_binding = id_binding;
  s.stride = 0;
  s.ps_off = ubo_bound_offsets_[1];
  s.shared_off = ubo_bound_offsets_[2];
  if (s.dcore) [[unlikely]] {  // D-core: the previous chain's end (rejoin) and this head's core parts
    if (s.last_facts.ok)
      s.prev_chains[s.prev_chain_n++ % kShRejoin] = std::make_pair(s.last_facts.target, s.last_facts.core);
    s.core_last = NdpShCorePartsOf(command, s.single_facts);
  }
  s.last_facts = s.single_facts;
  s.m_blk = nullptr;  // (M: set when S1 places the head in its block)
  // L1 / L4: the chain's core without the vertex fields; L1: the head's stock pipeline facts (its key and member vertex
  // input state); the L memo belongs to the previous head
  s.core_nv_ok = false;
  s.head_info = nullptr;
  if (s.head_state) [[unlikely]] s.head_state.reset();  // (never a previous head's state)
  s.l_key_ok = false;
  if (ndp_sh_cost_ & (kShCostL1 | kShCostL4)) [[unlikely]] {
    s.core_nv = NdpShCoreNv(command, s.single_facts.vs_hash, s.single_facts.ps_hash, s.single_facts.prim);
    s.core_nv_ok = s.single_facts.ok;
    if ((ndp_sh_cost_ & kShCostL1) && command.pipeline_state && NdpShPipePlain()) {
      s.head_info = s.StockInfoOf(*this, pipeline, *command.pipeline_state);
      s.head_state = command.pipeline_state;  // (the recheck's head side)
    }
  }
  const ShRec rec{true, d.slot, d.lean_frame, d.record};
  s.chain.StartHead(s.single_di, rec);
  // F1: the head's PS upload and shared bytes rest (what every member's banks are compared with); cost D: the draw
  // key whose lookup returned `pipeline` (RecordIndexedPrimitive's own GetOrCreateDrawPipeline); D6: its VS
  s.ps_bytes = d.ps_bytes;
  s.head_bytes_rest = (s.single_facts.family & 4u) ? NdpShSharedRest(command, *s.single_target).bytes_rest : 0;
  s.head_vs_hash = command.pipeline_state && command.pipeline_state->vertex_shader_resource
                       ? command.pipeline_state->vertex_shader_resource->hash
                       : 0;
  s.pipe_key_ok = false;
  if (command.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
    DrawIndexedPrimitiveCommand head_draw{};
    std::memcpy(&head_draw, command.bytes.data(), sizeof(head_draw));
    s.pipe_key_ok = (ndp_sh_cost_ & kShCostD) && !s.pipe_memo_off && NdpShPipePlain() &&
                    NdpShPipeKey(command, head_draw.primitive_type, *s.single_target, s.pipe_key);
  }
  // key_bad (must 0): the head proof's prediction of this draw's member key (what a deferred member is looked up by)
  // against the key its recorded draw builds (NdAfBlockNoteSources' formula: the vertex-cache range only when RIP drew
  // its very indices) and, when fed, the feed's own key.
  DrawIndexedPrimitiveCommand draw{};
  if (command.bytes.size() < sizeof(draw) || !command.index_buffer || !command.pipeline_state) return false;
  std::memcpy(&draw, command.bytes.data(), sizeof(draw));
  const auto& stream_state = command.pipeline_state->vertex_streams[stream];
  const auto& resource = command.vertex_buffers[stream];
  if (!stream_state.stride || !resource) return false;
  const auto mix = [](uint64_t hash, uint64_t value) { return NdMix(hash, value); };
  const bool vc_order =
      NdAfVcOrderIndependent(command.fixed_function_state, draw.index_count, REXCVAR_GET(gta4_native_vertex_cache_order),
                             NativeBlendEnableMask(command.fixed_function_state.blend_controls, 0xFu));
  bool vc_seen = false, vc_ready = false;  // D4 (the head's reading, as a member's)
  uint64_t predicted =
      NdAfMemberKeyOfCommand(mix, command, stream, draw.start_index, draw.index_count, draw.base_vertex, vc_order,
                             [&vc_seen, &vc_ready](const NativeVertexCacheRange& range) {
                               vc_seen = true;
                               vc_ready = range.state.load(std::memory_order_acquire) == NativeVertexCacheRange::kReady;
                               return vc_ready;
                             });
  NdShSpan sp;
  sp.compact = NdAfShSpan(*command.pipeline_state, stream, sp.off, sp.span);
  if (sp.compact) predicted = NdMix(predicted, NdShSpanKeyTag(sp));
  // The key the recorded draw builds (NdAfBlockNoteSources' formula). Cost G: a fed single's NoteSources just built it
  // (the feed's own key of this draw): taken from there; 1 of 16 also rebuilt here (g_chk, g_bad must 0).
  NdAfBlockState& fb = *nd_af_block_;
  const bool fed_key = fb.member_command == &command && !fb.run.empty() && fb.run.back().why == kNdAfWhyOk;
  const auto built_key = [&] {
    uint64_t k = NdAfMemberKeyOfCommand(mix, command, stream, draw.start_index, draw.index_count, draw.base_vertex,
                                        true, [index_bytes](const NativeVertexCacheRange& range) {
                                          return range.state.load(std::memory_order_acquire) ==
                                                     NativeVertexCacheRange::kReady &&
                                                 range.indices.data() == index_bytes;
                                        });
    return sp.compact ? NdMix(k, NdShSpanKeyTag(sp)) : k;
  };
  uint64_t actual = 0;
  if ((ndp_sh_cost_ & kShCostG) && fed_key && !s.single_b) {
    actual = fb.run.back().key;
    if ((++s.g_tick & 15u) == 0) [[unlikely]] {
      ++g_ndp_ls.g_chk;
      if (built_key() != actual) ++g_ndp_ls.g_bad;
    }
  } else {
    actual = built_key();
  }
  if (!s.single_b) {
    ++g_ndp_ls.key_chk;
    bool bad = predicted != actual;
    if (fed_key) bad = bad || fb.run.back().key != predicted;
    if (bad) ++g_ndp_ls.key_bad;
  } else if (dg) {  // D6: B's heads' key check (not in the c1sh must-zeros: B is the sample's walk)
    ++dg->b_key_chk;
    if (predicted != actual) ++dg->b_key_bad;
  }
  // S1: the head into its own segment (same block rules as a member; its stencil is what BindCommonDrawState set).
  if (!REXCVAR_GET(gta4_quest_c_sh_head) || predicted != actual || drawn_count != index_count ||
      index_type != VK_INDEX_TYPE_UINT16 || indexed_merge_count_override_ || first_index != draw.start_index ||
      base_vertex != draw.base_vertex)
    return false;
  const auto& stencil = native_draw_state_cache_.last_stencil();
  if (!stencil) return false;
  NdAfBlockState& blocks = *nd_af_block_;
  uint64_t block = 0;
  uint32_t j = 0;
  if (!NdAfPositionOfKey(blocks, predicted, false, 0, 0, block, j)) return false;
  NdAfBlock& blk = blocks.cache.blocks.at(block);
  if (j >= blk.icount.size() || index_count != blk.icount[j] || !blk.icount[j] || blk.layout.stride == 0 ||
      !blocks.allocs.count(blk.alloc) || j >= 65536 ||
      !NdAfShStrideOk(*command.pipeline_state, stream, blk.layout.stride))
    return false;
  ShMember m;
  m.ndp = s.single_di;
  m.block = block;
  m.j = j;
  m.ibase = blk.ibase[j];
  m.icount = blk.icount[j];
  m.stencil = *stencil;
  if (!s.win.Place(true, d.vs_off, d.vs_bytes, m.window, m.q)) return false;
  if (s.single_b && (s.frame_cost & kShCostGa) && NdpOclS1Neg() == kShNegGather) [[unlikely]]
    NdpShGaMark(s, m, worker_constant_ring_.mapping, worker_constant_ring_.capacity);  // (B's S1 head)
  s.stride = blk.layout.stride;
  blk.last_use = blocks.cache.frame;
  blk.gpu_last_use = std::max(blk.gpu_last_use, blocks.cache.stamp);
  s.m_blk = &blk;  // (M: the first member continues the head's block; allocs.count passed above)
  s.m_blk_id = block;
  s.m_alloc_ok = true;
  if (dg && worker_constant_ring_.mapping &&
      uint64_t(d.vs_off) + std::min<uint32_t>(d.vs_bytes, kShRecBytes) <= worker_constant_ring_.capacity)
      [[unlikely]] {  // D5: the head's own record and prefix (its window is fresh); D3 / D4 as a member's
    ++dg->members;
    NdpShDiagBlock(*dg, blk, block, j,
                   NdpShSrcHash(command, stream, draw.start_index, draw.index_count, draw.base_vertex) | 1u, s.d_cur,
                   m.dflags);
    if (vc_seen) {
      m.dflags |= kShDfVc;
      ++dg->vc;
      const auto& ranges = command.index_buffer->vertex_cache_ranges;
      if (const auto found = ranges.find(uint64_t(draw.start_index) << 32 | draw.index_count);
          found != ranges.end() && found->second)
        s.d_cur.vc.push_back({dg->sample, found->second, vc_ready});
    }
    NdpSh::D5Place p;
    p.sample = dg->sample;
    p.window = m.window;
    p.q = m.q;
    p.vs_off = d.vs_off;
    p.vs_bytes = d.vs_bytes;
    p.fresh = true;
    p.h_place =
        XXH3_64bits(worker_constant_ring_.mapping + d.vs_off, std::min<uint32_t>(d.vs_bytes, kShRecBytes) / 16 * 16);
    s.d_cur.place.push_back(p);
  }
  s.chain.Append(m, rec);
  s.chain.head_in_seg = true;
  ++s.frame_members;
  return true;
}

void Gta4NativeGraphicsSystem::NdpShAfterSingle(const NativeCommand& view, bool recorded, bool b) {
  ndp_s1_single_ = nullptr;
  NdpSh& s = *ndp_sh_;
  if (!b) {
    if (nd_af_block_frame_) NdAfBlockAfterNative(view, recorded);
    ++g_ndp_ls.singles;
  }
  if (!recorded) {
    if (s.chain.Pending()) {  // (cannot happen: S1 placed the head only when its draw was taken, recorded = true)
      g_ndp_ls.issue_fail += s.chain.members.size();
      s.chain.members.clear();
    }
    s.chain.End();
  }
  s.single_d = nullptr;
  s.single_target = nullptr;
}

// The carrier's while loop has ended (its last native, a slow break or B's end): the last flush, and the feed's run of
// fed singles ends here (the next command is no native).
void Gta4NativeGraphicsSystem::NdpShCarrierEnd(VkCommandBuffer command_buffer, bool b) {
  NdpShFlush(command_buffer, b);
  if (!b && nd_af_block_frame_) NdAfBlockEndRun(kNdAfEndNative);
}

// O-CL (graphics_system.cpp, a sampled mirror carrier on an S1 frame): path A = the mirrored expansions right behind the
// carrier, drawn as pure old-path singles (NdAfRunClass refuses them as A-full run members).
void Gta4NativeGraphicsSystem::NdpShSampleA(size_t first_index, uint32_t count) {
  ndp_s1_a_.clear();
  for (size_t i = first_index; i < first_index + count && i < current_frame_.size(); ++i)
    ndp_s1_a_.push_back(&CmdC(i));
  std::sort(ndp_s1_a_.begin(), ndp_s1_a_.end(), std::less<>());
}

void Gta4NativeGraphicsSystem::NdpShNoteAMembers(uint64_t members) { g_ndp_ls.a_members += members; }

bool Gta4NativeGraphicsSystem::NdpShHasCopies() const {
  return ndp_sh_ && ndp_sh_->frame_pending && ndp_sh_->win_slot == active_frame_slot_ && ndp_sh_->win.HasWork();
}

// NdAfBlockSubmitList, right after A-full's pre-command buffer began: this frame's record windows.
void Gta4NativeGraphicsSystem::NdpShRecordInto(VkCommandBuffer pre_command_buffer) {
  NdpSh& s = *ndp_sh_;
  // the call's counters are staged (s.rec) and counted when the buffer ended; its whole time (every call with
  // gta4_quest_cpu_buckets >= 1: it runs once per frame) is S1's submit-time work
  s.rec = quest_ndp::ShRecStage{};
  s.rec.recorded = true;
  // (`excl` = the gather byte check's hashing, a measurement outside the submit cost it would inflate)
  struct RecTimer {
    quest_ndp::ShRecStage& st;
    uint64_t t0;
    uint64_t excl = 0;
    ~RecTimer() {
      if (t0) [[unlikely]] {
        const uint64_t ns = QcpuNowNs() - t0;
        st.ns = ns > excl ? ns - excl : 0;
        st.timed = true;
      }
    }
  } rec_timer{s.rec, g_qcpu_rec_level >= 1 ? QcpuNowNs() : 0};
  const uint32_t slot = s.win_slot;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  const VkBuffer dst = s.window[slot].buffer;
  NativeUploadBuffer& window = s.window[slot];
  const uint8_t* const ring = worker_constant_ring_.mapping;
  // GATHER: the slot's last committed gather frame is complete now (this slot's previous submission completed before
  // the slot was recorded again): its GPU time / trip and its byte check, before this frame writes the windows
  s.ga_rec_slot = slot;
  if (slot < 2 && (s.ga[slot].ts_armed || !s.ga[slot].chk.empty())) [[unlikely]] {
    const uint64_t c0 = QcpuNowNs();
    NdpShGatherSlotDone(slot);
    const uint64_t done_ns = QcpuNowNs() - c0;
    rec_timer.excl += done_ns;
    g_ndp_ls.r2.ga_chk_ns += done_ns;  // (the readback's CPU, published as ga_chk_ns_pf)
    ++g_ndp_ls.r2.ga_chk_timed;
  }
  // D4 / D5 (gta4_quest_c_sh_diag, O-CL B): at the submit (after path A's draws were recorded), the vertex-cache ranges
  // B's keys read are re-read (a readiness flip), each B record's ring bytes are re-hashed (changed since Place), and the
  // window bytes the writes below must leave are hashed (checked after the slot's fence, NdpShDiagSlotDone).
  if (!s.d_cur.place.empty() || !s.d_cur.vc.empty() || !s.d_cur.blk.empty()) [[unlikely]] {
    NdpSh::DiagFrame& df = s.d_cur;
    // D3: B's positions on blocks of this submission, after NdAfDiagRehash re-hashed their GPU sources
    if (nd_af_block_)
      for (NdpSh::D3Check& c : df.blk) {
        const auto it = nd_af_block_->cache.blocks.find(c.block);
        if (it == nd_af_block_->cache.blocks.end() || c.j >= it->second.diag_src.size()) continue;
        c.state = it->second.diag_src[c.j].state;
      }
    for (const NdpSh::D4Range& r : df.vc) {
      const bool ready = r.range->state.load(std::memory_order_acquire) == NativeVertexCacheRange::kReady;
      if (ready == r.ready) continue;
      auto it = std::find_if(df.flips.begin(), df.flips.end(), [&](const auto& v) { return v.first == r.sample; });
      if (it == df.flips.end()) df.flips.push_back({r.sample, 1});
      else ++it->second;
    }
    std::vector<uint8_t> rec(quest_ndp::kShRecBytes), pfx(quest_ndp::kShWinPrefix);
    for (NdpSh::D5Place& p : df.place) {
      const uint32_t r = std::min<uint32_t>(p.vs_bytes, quest_ndp::kShRecBytes) / 16 * 16;
      const uint32_t n = std::min<uint32_t>(p.vs_bytes, quest_ndp::kShWinPrefix) & ~3u;
      if (!ring || uint64_t(p.vs_off) + n > worker_constant_ring_.capacity) continue;
      p.h_ring = XXH3_64bits(ring + p.vs_off, r);
      if (p.h_ring != p.h_place) {
        auto it = std::find_if(df.src_pre.begin(), df.src_pre.end(), [&](const auto& v) { return v.first == p.sample; });
        if (it == df.src_pre.end()) df.src_pre.push_back({p.sample, 1});
        else ++it->second;
      }
      std::fill(rec.begin(), rec.end(), uint8_t(0));
      std::memcpy(rec.data(), ring + p.vs_off, r);
      p.h_rec = XXH3_64bits(rec.data(), rec.size());
      if (p.fresh) {
        std::fill(pfx.begin(), pfx.end(), uint8_t(0));
        std::memcpy(pfx.data(), ring + p.vs_off, n);
        p.h_pfx = XXH3_64bits(pfx.data(), pfx.size());
      }
    }
    for (const quest_ndp::ShHeader& h : s.win.headers)
      for (const NdpSh::D5Place& p : df.place)
        if (p.fresh && uint64_t(p.window) + quest_ndp::kShWinHeader == h.dst) {
          df.headers.push_back({p.window, h.value});
          break;
        }
    df.frame = g_ndp_r_frame;
    s.d_slot[slot] = std::move(df);
    s.d_cur.Clear();
  }
  // F5 (gta4_quest_c_sh_fix bit 4): the same bytes written by the CPU now (the ring is complete at the submit; the
  // slot's previous submission completed before this slot was recorded again), visible to the submit's commands by
  // vkQueueSubmit's host-write guarantee; else the GPU copies in the pre-command buffer.
  if ((ndp_sh_fix_ & 4u) && window.mapping && ring) [[unlikely]] {
    if (s.frame_cost & quest_ndp::kShCostGa) {  // (F5 wins over the gather, counted)
      s.rec.ga_want = true;
      s.rec.ga_fb = quest_ndp::kShGaFbFix5;
      if (!s.ga_shift.empty()) {
        NdpOclS1GatherVoid(s.ga_nc_frame);
        s.rec.ga_nc_void = true;
        s.ga_shift.clear();
      }
    }
    for (const quest_ndp::ShCopy& c : s.win.copies) std::memcpy(window.mapping + c.dst, ring + c.src, c.size);
    for (const quest_ndp::ShFill& f : s.win.fills) std::memset(window.mapping + f.dst, 0, f.size);
    for (const quest_ndp::ShHeader& h : s.win.headers) {
      const uint32_t header[4] = {h.value, 0, 0, 0};
      std::memcpy(window.mapping + h.dst, header, sizeof(header));
    }
    if (!(vulkan_provider->vulkan_device()->memory_types().host_coherent & (1u << window.memory_type))) {
      VkMappedMemoryRange range{};
      range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
      range.memory = window.memory;
      range.size = VK_WHOLE_SIZE;
      dfn.vkFlushMappedMemoryRanges(vulkan_provider->vulkan_device()->device(), 1, &range);
    }
    s.rec.bytes = s.win.bytes;
    s.rec.windows = s.win.windows;
    s.frame_pending = false;
    s.win.FrameBegin();
    return;
  }
  // GATHER (gta4_quest_c_sh_cost bit 16384): the copy regions as ONE dispatch, the fills / headers by the host
  // (NdpShGatherInto: the same bytes); false = this frame takes the copies below (the reason staged in s.rec.ga_fb)
  if (s.frame_cost & quest_ndp::kShCostGa) [[unlikely]] {
    s.rec.ga_want = true;
    uint64_t check_ns = 0;
    const bool gathered = NdpShGatherInto(pre_command_buffer, check_ns);
    rec_timer.excl += check_ns;
    if (check_ns) {  // (the byte check's CPU, out of ga_rec_ns, published as ga_chk_ns_pf)
      g_ndp_ls.r2.ga_chk_ns += check_ns;
      ++g_ndp_ls.r2.ga_chk_timed;
    }
    if (gathered) {
      s.rec.bytes = s.win.bytes;
      s.rec.windows = s.win.windows;
      s.frame_pending = false;
      s.win.FrameBegin();
      // (the shifted gather is recorded, not yet run -- until the frame's submit a lost or never submitted buffer
      // still voids the control's sample: NdpShCopiesLost / NdpShGaLatch)
      if (!s.ga_shift.empty()) s.ga_nc_live = true;
      s.ga_shift.clear();
      return;
    }
  }
  if (!s.win.copies.empty()) {
    std::vector<VkBufferCopy> regions;
    regions.reserve(s.win.copies.size());
    for (const quest_ndp::ShCopy& c : s.win.copies) regions.push_back({c.src, c.dst, c.size});
    dfn.vkCmdCopyBuffer(pre_command_buffer, worker_constant_ring_.buffer, dst, uint32_t(regions.size()),
                        regions.data());
  }
  // W (cost bit 512): the zero fills and the headers as ONE copy inside this slot's buffer -- the zero area (written at
  // creation, never again) and the header words staged now by the host (quest/ndp/ndp_sh.h ShStageRegions; the same
  // destination bytes, host-tested). The staging slots are this slot's: its previous submission completed before the
  // slot was recorded again (as F5); vkQueueSubmit makes the host writes visible (flushed when not coherent).
  s.rec.w_want = (s.frame_cost & quest_ndp::kShCostW) && (!s.win.fills.empty() || !s.win.headers.empty());
  if (s.rec.w_want && window.mapping && quest_ndp::ShStageRegions(s.win, s.w_regions, s.w_words)) {
    if (!s.w_words.empty()) {
      std::memcpy(window.mapping + quest_ndp::kShStageHdr, s.w_words.data(), s.w_words.size() * sizeof(uint32_t));
      if (!(vulkan_provider->vulkan_device()->memory_types().host_coherent & (1u << window.memory_type))) {
        VkMappedMemoryRange range{};
        range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        range.memory = window.memory;
        range.size = VK_WHOLE_SIZE;
        dfn.vkFlushMappedMemoryRanges(vulkan_provider->vulkan_device()->device(), 1, &range);
      }
    }
    s.w_vk.clear();
    s.w_vk.reserve(s.w_regions.size());
    for (const quest_ndp::ShCopy& c : s.w_regions) s.w_vk.push_back({c.src, c.dst, c.size});
    dfn.vkCmdCopyBuffer(pre_command_buffer, dst, dst, uint32_t(s.w_vk.size()), s.w_vk.data());
    s.rec.w_done = true;
    s.rec.w_regions = s.w_vk.size();
  } else {
    for (const quest_ndp::ShFill& f : s.win.fills) dfn.vkCmdFillBuffer(pre_command_buffer, dst, f.dst, f.size, 0u);
    // The headers {nwin - 1, 0, 0, 0} as two fills (the device function table has no vkCmdUpdateBuffer).
    for (const quest_ndp::ShHeader& h : s.win.headers) {
      dfn.vkCmdFillBuffer(pre_command_buffer, dst, h.dst, 4, h.value);
      dfn.vkCmdFillBuffer(pre_command_buffer, dst, h.dst + 4, 12, 0u);
    }
  }
  VkMemoryBarrier barrier{};
  barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_UNIFORM_READ_BIT;
  dfn.vkCmdPipelineBarrier(pre_command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &barrier,
                           0, nullptr, 0, nullptr);
  // (counted on c1sh only once the pre-command buffer ended, NdpShRecordCommitted; a drop("end") after this charges
  // the frame's members to s1_lost and never counts these bytes as written)
  s.rec.bytes = s.win.bytes;
  s.rec.windows = s.win.windows;
  s.frame_pending = false;
  s.win.FrameBegin();
}

// NdAfBlockSubmitList, after vkEndCommandBuffer of the pre-command buffer that holds NdpShRecordInto's writes succeeded.
void Gta4NativeGraphicsSystem::NdpShRecordCommitted(VkCommandBuffer cb) {
  if (!ndp_sh_) return;
  NdpSh& s = *ndp_sh_;
  s.rec.CommitTo(g_ndp_ls);
  // (only after a latch with the bit): this buffer's timestamps / byte check are read at the slot's next record (armed
  // here, read back only once this frame's vkQueueSubmit succeeded -- NdpShSubmitted; a frame that returns before it is
  // reported by the next latch, NdpShGaLatch, and its readback dropped)
  if (s.ga_tried && s.ga_rec_slot < 2) [[unlikely]] {
    NdpSh::GaSlot& g = s.ga[s.ga_rec_slot];
    const bool readback = g.ts_recorded || !g.chk_rec.empty();
    if (!g.chk_rec.empty()) g.chk.swap(g.chk_rec);
    g.chk_rec.clear();
    g.ts_armed = g.ts_recorded;
    g.ts_recorded = false;
    if (readback) s.ga_track.Commit(s.ga_rec_slot, uint64_t(reinterpret_cast<uintptr_t>(cb)));
  }
}

// (GS, after the frame's vkQueueSubmit of `list` succeeded; one test without ndp_sh_ or the bit): when the buffer
// this frame committed is in that list it went out -- its readback is valid at the slot's next record, and the
// control's shifted gather in it ran.
void Gta4NativeGraphicsSystem::NdpShSubmitted(const std::array<VkCommandBuffer, 2>& list) {
  if (!ndp_sh_ || !ndp_sh_->ga_tried) [[likely]] return;
  NdpSh& s = *ndp_sh_;
  const uint32_t slot = s.ga_track.commit_slot;
  s.ga_track.Submitted(uint64_t(reinterpret_cast<uintptr_t>(list[0])), uint64_t(reinterpret_cast<uintptr_t>(list[1])));
  if (slot < 2 && s.ga_track.commit_slot == UINT32_MAX) s.ga_nc_live = false;
}

// (NdpShFrameLatch, every frame after a latch with the bit): the last frame committed a gather buffer but never
// reached its vkQueueSubmit -- that buffer never ran: its timestamps / byte check are dropped (ga_unsub, its ranges
// ga_chk_skip) instead of reading an older frame's results, and a shifted gather in it voids the control's sample
// (nc_na).
void Gta4NativeGraphicsSystem::NdpShGaLatch() {
  NdpSh& s = *ndp_sh_;
  const uint32_t slot = s.ga_track.FrameLatch();
  if (slot < 2) [[unlikely]] {
    NdpSh::GaSlot& g = s.ga[slot];
    ++g_ndp_ls.r2.ga_unsub;
    g_ndp_ls.r2.ga_chk_skip += g.chk.size();
    g.chk.clear();
    g.ts_armed = false;
  }
  if (s.ga_nc_live) [[unlikely]] {
    NdpOclS1GatherVoid(s.ga_nc_frame);
    s.ga_nc_live = false;
  }
}

void Gta4NativeGraphicsSystem::NdpShCopiesLost() {
  if (!ndp_sh_) return;
  NdpSh& s = *ndp_sh_;
  g_ndp_ls.s1_lost += s.frame_members;
  s.frame_members = 0;
  s.rec.Lose();  // (recorded into a buffer that never ended: not written, nothing of it counted)
  s.frame_pending = false;
  s.win.FrameBegin();
  s.d_cur.Clear();
  if (s.ga_tried && s.ga_rec_slot < 2) [[unlikely]] {  // nothing of a lost buffer is read back
    s.ga[s.ga_rec_slot].chk_rec.clear();
    s.ga[s.ga_rec_slot].ts_recorded = false;
  }
  // (the control's records were never gathered -- marked only, or gathered into this lost buffer: its sample is no
  // injection)
  if (!s.ga_shift.empty() || s.ga_nc_live) [[unlikely]] {
    NdpOclS1GatherVoid(s.ga_nc_frame);
    s.ga_shift.clear();
    s.ga_nc_live = false;
  }
}

// GATHER (NdpShRecordInto, gta4_quest_c_sh_cost bit 16384 latched): the frame's copy regions as ONE dispatch of
// ndp_sh_gather.comp (one 16-B op per region, ShGatherOps), the fills and headers written by the host into the mapped
// window buffer (ShGatherHostWrites; destinations disjoint from every op's, so no race), then SHADER_WRITE -> the
// draws' UNIFORM_READ (and HOST_READ: the byte check). The same bytes as the copies (host-proven; the byte check below
// on check frames). false: the frame takes the copies, the reason staged (s.rec.ga_fb) -- nothing written or recorded.
// `check_ns`: the byte check's hashing time (kept out of the submit timer).
bool Gta4NativeGraphicsSystem::NdpShGatherInto(VkCommandBuffer cb, uint64_t& check_ns) {
  using namespace quest_ndp;
  NdpSh& s = *ndp_sh_;
  const uint32_t slot = s.win_slot;
  const auto fall = [&](uint8_t why) {
    s.rec.ga_fb = why;
    if (!s.ga_shift.empty()) {  // (the control's shift never happens: its O-CL sample is no injection, nc_na)
      NdpOclS1GatherVoid(s.ga_nc_frame);
      s.rec.ga_nc_void = true;
      s.ga_shift.clear();
    }
    return false;
  };
  if (s.ga_tripped) return fall(kShGaFbTrip);
  if (!s.ga_ok) return fall(s.ga_refused < kShGaFbCount ? s.ga_refused : kShGaFbPipe);
  const uint8_t* const ring = worker_constant_ring_.mapping;
  if (slot >= 2 || !ring || !worker_constant_ring_.device_address || !s.window[slot].mapping ||
      !s.window[slot].device_address || s.window[slot].capacity < kShBufBytes)
    return fall(kShGaFbBda);
  NativeUploadBuffer& window = s.window[slot];
  NdpSh::GaSlot& g = s.ga[slot];
  if (!g.table.mapping || !g.table.device_address) return fall(kShGaFbTable);
  // The op table; any region that breaks the shader's preconditions sends the whole frame to the copies (counted).
  const uint8_t why = ShGatherOps(s.win.copies, worker_constant_ring_.capacity, s.ga_ops, s.rec.ga_unal);
  if (why != kShGaFbCount) return fall(why);
  const uint32_t ops = uint32_t(s.ga_ops.size());
  // The gather control (gta4_quest_c_ocl_nc 6, B's records; range and bytes proven at the mark): src + one register.
  for (const uint32_t i : s.ga_shift)
    if (i < ops) s.ga_ops[i].src += kShGaShift;
  // The byte check (re-read once this slot's submission completed, NdpShGatherSlotDone): on a check frame 1 op in 16
  // (rotating; every op with gta4_quest_c_sh_diag 1) plus the frame's fills and headers, and always every shifted op
  // of the control; the expectation is what the copy path writes: the ring bytes now (complete at the submit), zeros,
  // the header.
  g.chk_rec.clear();
  const bool diag = ndp_sh_diag_;
  const bool check = ShGaCheckFrame(s.ga_frame_n++, diag);
  if (check || !s.ga_shift.empty()) {
    const uint64_t c0 = QcpuNowNs();
    static const std::array<uint8_t, kShWinPrefix> zeros{};
    std::vector<uint8_t> shifted;
    if (!s.ga_shift.empty()) {
      shifted.assign(ops, 0);
      for (const uint32_t i : s.ga_shift)
        if (i < ops) shifted[i] = 1;
    }
    if (check) {
      const uint64_t rot = s.ga_rot++;
      for (uint32_t i = 0; i < ops; ++i) {
        if (!ShGaChecked(i, rot, diag, ops) || (!shifted.empty() && shifted[i])) continue;
        const ShCopy& c = s.win.copies[i];
        g.chk_rec.push_back(
            {uint32_t(c.dst), uint32_t(c.size), XXH3_64bits(ring + c.src, size_t(c.size)), NdpSh::kGaChkOp});
      }
      for (const ShFill& f : s.win.fills)
        g.chk_rec.push_back(
            {uint32_t(f.dst), uint32_t(f.size), XXH3_64bits(zeros.data(), size_t(f.size)), NdpSh::kGaChkHost});
      for (const ShHeader& h : s.win.headers) {
        const uint32_t header[4] = {h.value, 0u, 0u, 0u};
        g.chk_rec.push_back({uint32_t(h.dst), 16u, XXH3_64bits(header, sizeof(header)), NdpSh::kGaChkHost});
      }
    }
    for (const uint32_t i : s.ga_shift) {
      if (i >= ops) continue;
      const ShCopy& c = s.win.copies[i];
      g.chk_rec.push_back(
          {uint32_t(c.dst), uint32_t(c.size), XXH3_64bits(ring + c.src, size_t(c.size)), NdpSh::kGaChkNc});
    }
    check_ns = QcpuNowNs() - c0;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  // The table (this slot's previous submission completed: its table is free), then the host's part of the windows.
  if (ops) {
    std::memcpy(g.table.mapping, s.ga_ops.data(), size_t(ops) * sizeof(ShGaOp));
    if (!g.table_coherent) {
      VkMappedMemoryRange range{};
      range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
      range.memory = g.table.memory;
      range.size = VK_WHOLE_SIZE;
      dfn.vkFlushMappedMemoryRanges(device, 1, &range);
    }
  }
  s.rec.ga_host_bytes = ShGatherHostWrites(s.win, window.mapping);
  if (s.rec.ga_host_bytes && !(vulkan_device->memory_types().host_coherent & (1u << window.memory_type))) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = window.memory;
    range.size = VK_WHOLE_SIZE;
    dfn.vkFlushMappedMemoryRanges(device, 1, &range);
  }
  uint64_t words = 0;
  if (ops) {
    g.ts_recorded = g.queries != VK_NULL_HANDLE;
    if (g.ts_recorded) {
      dfn.vkCmdResetQueryPool(cb, g.queries, 0, 2);
      dfn.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, g.queries, 0);
    }
    dfn.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.ga_pipeline);
    struct {
      uint32_t ops[2], src[2], dst[2];
      uint32_t op_count, pad;
    } push{};
    static_assert(sizeof(push) == 32, "ndp_sh_gather.comp GaPush");
    NdAfSplit(g.table.device_address, push.ops);
    NdAfSplit(worker_constant_ring_.device_address, push.src);
    NdAfSplit(window.device_address, push.dst);
    push.op_count = ops;
    dfn.vkCmdPushConstants(cb, s.ga_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    dfn.vkCmdDispatch(cb, ops, 1, 1);  // (ops <= kShGaMaxOps <= 65535: ShGatherOps)
    if (g.ts_recorded) dfn.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g.queries, 1);
    VkMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_HOST_READ_BIT;
    dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                 VK_PIPELINE_STAGE_HOST_BIT,
                             0, 1, &barrier, 0, nullptr, 0, nullptr);
    for (const ShGaOp& op : s.ga_ops) words += op.words;
  }
  s.rec.ga_done = true;
  s.rec.ga_ops = ops;
  s.rec.ga_words = words;
  s.rec.ga_nc_ops = s.ga_shift.size();
  return true;
}

// (NdpShRecordInto of `slot`, before anything of the new frame is written): the slot's last committed gather frame --
// its dispatch's GPU time (the trip: over kShGaTripNs the gather is off for the session, the copies take every later
// frame, ga_fb[trip]) and its byte check against the expectations taken at its submit. Read back only when that buffer
// reached vkQueueSubmit (ShGaTrack: else its queries hold an older frame's results -- dropped, ga_unsub, its ranges
// ga_chk_skip); its timestamps not available = it never ran: the ranges are not judged.
void Gta4NativeGraphicsSystem::NdpShGatherSlotDone(uint32_t slot) {
  using namespace quest_ndp;
  NdpSh& s = *ndp_sh_;
  NdpSh::GaSlot& g = s.ga[slot];
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  bool ran = s.ga_track.Take(slot);
  if (!ran) [[unlikely]] {  // (committed, never submitted: the latch missed it)
    ++g_ndp_ls.r2.ga_unsub;
    g.ts_armed = false;
  }
  if (g.ts_armed) {
    g.ts_armed = false;
    uint64_t ts[2] = {};
    if (g.queries && vulkan_device->functions().vkGetQueryPoolResults(vulkan_device->device(), g.queries, 0, 2,
                                                                      sizeof(ts), ts, sizeof(uint64_t),
                                                                      VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
      const uint64_t ns = uint64_t(double((ts[1] - ts[0]) & s.ga_ts_mask) * double(s.ga_ts_period));
      g_ndp_ls.r2.ga_gpu_ns += ns;
      ++g_ndp_ls.r2.ga_gpu_timed;
      g_ndp_ls.r2.ga_gpu_max_ns = std::max(g_ndp_ls.r2.ga_gpu_max_ns, ns);
      if (ns > kShGaTripNs && !s.ga_tripped) {  // (GPU hang safety: an experimental pass trips for the session)
        s.ga_tripped = true;
        ++g_ndp_ls.r2.ga_trip;
        NdpLog(fmt::format("GTA4C c1sh: gather TRIPPED: one dispatch took {:.2f} ms of GPU (> {:.1f} ms) -> the "
                           "copies for this session",
                           ns * 1e-6, kShGaTripNs * 1e-6));
      }
    } else {
      ran = false;
    }
  }
  if (g.chk.empty()) return;
  NativeUploadBuffer& window = s.window[slot];
  if (!ran || !window.mapping) {
    g_ndp_ls.r2.ga_chk_skip += g.chk.size();
    g.chk.clear();
    return;
  }
  if (!(vulkan_device->memory_types().host_coherent & (1u << window.memory_type))) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = window.memory;
    range.size = VK_WHOLE_SIZE;
    vulkan_device->functions().vkInvalidateMappedMemoryRanges(vulkan_device->device(), 1, &range);
  }
  for (const NdpSh::GaCheck& c : g.chk) {
    if (uint64_t(c.dst) + c.n > kShBufBytes) continue;
    const bool same = XXH3_64bits(window.mapping + c.dst, c.n) == c.h;
    if (c.kind == NdpSh::kGaChkNc) {
      ++g_ndp_ls.r2.ga_nc_chk;
      if (!same) ++g_ndp_ls.r2.ga_nc_bad;
    } else {
      ++g_ndp_ls.r2.ga_chk;
      if (!same) ++g_ndp_ls.r2.ga_bad;
      if (c.kind == NdpSh::kGaChkOp) {
        ++g_ndp_ls.r2.ga_chk_ops;
        if (!same) ++g_ndp_ls.r2.ga_bad_ops;
      }
    }
  }
  g.chk.clear();
}

// F4 (NdAfBlockSubmitList; only with ndp_sh_, i.e. after a 32768 latch): an S1 frame's window writes that can never
// reach this submit list -- the block frame is already closed (`closed`: the list returns early), or the pending frame
// is another slot's (NdpShHasCopies refuses it) -- were silent; their members read windows nobody wrote.
void Gta4NativeGraphicsSystem::NdpShUnsubmitted(bool closed) {
  if (!ndp_sh_ || !ndp_sh_->frame_pending) return;
  NdpSh& s = *ndp_sh_;
  if (!closed && s.win_slot == active_frame_slot_) return;  // (pending for this slot: no writes is no loss)
  g_ndp_ls.s1_nosub += s.frame_members;
  NdpShCopiesLost();
}

// D3 (gta4_quest_c_sh_diag): a hash of the guest bytes a member's block is built from -- the index range of the draw
// and the vertex span its indices reach (the stream's payload at the stream offset, base vertex + min .. max, clamped
// to the payload; the indices read as stored, big-endian guest uint16) -- the same function at the block's build
// (NdAfBlockNoteSources) and at a member's deferral, so equal inputs give equal hashes. 0: no source.
uint64_t Gta4NativeGraphicsSystem::NdpShSrcHash(const NativeCommand& command, uint32_t stream, uint32_t start_index,
                                                uint32_t index_count, int32_t base_vertex) const {
  if (!command.pipeline_state || !command.index_buffer || stream >= kVertexStreamCount ||
      !command.vertex_buffers[stream])
    return 0;
  const std::vector<uint8_t>& ib = command.index_buffer->payload;
  const uint64_t ib_at = uint64_t(start_index) * 2, ib_len = uint64_t(index_count) * 2;
  if (!index_count || ib_at + ib_len > ib.size()) return 0;
  uint32_t lo = UINT32_MAX, hi = 0;
  for (uint32_t i = 0; i < index_count; ++i) {
    const uint32_t v = uint32_t(ib[ib_at + 2 * i]) << 8 | ib[ib_at + 2 * i + 1];
    lo = std::min(lo, v);
    hi = std::max(hi, v);
  }
  const std::vector<uint8_t>& vb = command.vertex_buffers[stream]->payload;
  const auto& ss = command.pipeline_state->vertex_streams[stream];
  const int64_t first = int64_t(ss.offset) + (int64_t(base_vertex) + int64_t(lo)) * int64_t(ss.stride);
  const int64_t end = int64_t(ss.offset) + (int64_t(base_vertex) + int64_t(hi) + 1) * int64_t(ss.stride);
  const uint64_t b0 = uint64_t(std::clamp<int64_t>(first, 0, int64_t(vb.size())));
  const uint64_t b1 = uint64_t(std::clamp<int64_t>(end, int64_t(b0), int64_t(vb.size())));
  return XXH3_64bits(ib.data() + ib_at, size_t(ib_len)) ^
         (XXH3_64bits(vb.data() + b0, size_t(b1 - b0)) * 0x9E3779B97F4A7C15ull) ^ (b0 << 1) ^ (b1 << 33);
}

// D4 / D5 (NdpOclOnSlotCompleted, after the slot's fence, for the sample of `frame`): the B records' window bytes and
// their windows' headers against what the writes had to leave (win_bad), the ring re-hashed (src_gpu: informational,
// the ring rotates), and the submit-time results (vc_flip, src_pre).
void Gta4NativeGraphicsSystem::NdpShDiagSlotDone(uint32_t slot, uint64_t frame, quest_ndp::ShDiag& d) {
  using namespace quest_ndp;
  if (!ndp_sh_ || slot >= 2) return;
  NdpSh& s = *ndp_sh_;
  NdpSh::DiagFrame& df = s.d_slot[slot];
  if (df.frame != frame) return;
  NativeUploadBuffer& window = s.window[slot];
  if (!window.mapping) return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  if (!(vulkan_device->memory_types().host_coherent & (1u << window.memory_type))) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = window.memory;
    range.size = VK_WHOLE_SIZE;
    vulkan_device->functions().vkInvalidateMappedMemoryRanges(vulkan_device->device(), 1, &range);
  }
  d.d5 = true;
  for (const auto& [sample, n] : df.flips)
    if (sample == d.sample) d.vc_flip += n;
  for (const auto& [sample, n] : df.src_pre)
    if (sample == d.sample) d.src_pre += n;
  // D3: the positions resolved at the submit; a changed one also marks its D6 segment
  for (const NdpSh::D3Check& c : df.blk) {
    if (c.sample != d.sample || c.state == kNdAfDiagSrcPending || c.state == kNdAfDiagSrcNone) continue;
    ++d.blk_chk;
    if (c.state != kNdAfDiagSrcChanged) continue;
    ++d.blk_ne;
    for (ShDiagSeg& g : d.segs)
      if (g.block == c.block && c.j >= g.j0 && c.j < g.j0 + g.members) g.flags |= kShDfBlkNe;
  }
  const uint8_t* const ring = worker_constant_ring_.mapping;
  for (const NdpSh::D5Place& p : df.place) {
    if (p.sample != d.sample || !p.h_rec) continue;
    ++d.win_chk;
    const uint64_t at = uint64_t(p.window) + kShWinRecords + uint64_t(p.q) * kShRecBytes;
    bool bad = at + kShRecBytes > kShBufBytes || XXH3_64bits(window.mapping + at, kShRecBytes) != p.h_rec;
    if (!bad && p.fresh) bad = XXH3_64bits(window.mapping + p.window, kShWinPrefix) != p.h_pfx;
    if (bad) ++d.win_bad;
    const uint32_t r = std::min<uint32_t>(p.vs_bytes, kShRecBytes) / 16 * 16;
    if (ring && uint64_t(p.vs_off) + r <= worker_constant_ring_.capacity && XXH3_64bits(ring + p.vs_off, r) != p.h_ring)
      ++d.src_gpu;
  }
  for (const auto& [start, value] : df.headers) {
    uint32_t h[4] = {};
    std::memcpy(h, window.mapping + start + kShWinHeader, sizeof(h));
    if (h[0] != value || h[1] || h[2] || h[3]) ++d.win_bad;
  }
}

// D6 (a DIFF sample, gta4_quest_c_sh_diag): B's segments, one c1sh-seg line each (at most kShDiagSegCap per sample,
// 2000 per process).
void Gta4NativeGraphicsSystem::NdpShDiagSegments(uint64_t sample, const quest_ndp::ShDiag& d) {
  for (uint32_t i = 0; i < d.segs.size() && g_ndp_sh_seg_lines < 2000; ++i, ++g_ndp_sh_seg_lines)
    NdpLog(quest_ndp::ShSegLine(sample, i, d.segs[i]));
  if (d.segs_over) NdpLog(fmt::format("GTA4C c1sh-seg n={} over={} (cap {})", sample, d.segs_over, quest_ndp::kShDiagSegCap));
}
