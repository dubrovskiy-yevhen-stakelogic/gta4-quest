// D2 "xr-hgate" Stage B (tape chunks", "D2 Stage B - built"): the tape chunks' device part. Included by stereo_tape.cpp
// inside namespace quest_stereo { namespace { right before WEndRendering (it uses Recorder, Bound, Emit, ForgetEye, D,
// Put / Publish, Deferred, gputime, flow, ndrp2, PkFlushOwner). The forward declarations (g_hg_latched, HgLatched,
// HgPlayChunk, HgEscape, HgNoteDispatch) are at the top of stereo_tape.cpp. Logic (host-tested): hg_split_logic.h; the
// calls of the host gate: hg_split_api.h.
//
// Latched (the host gate called HgTapeConfig: debug.gta4.xr_hgate set and installed) or not: unlatched, every call site
// in stereo_tape.cpp is `if (HgLatched()) [[unlikely]]` (one relaxed load) and nothing here runs.
//
// Latched, a frame of the tape mode (2 / 3 / 4, from the gate):
//  * WBeginCommandBuffer (the frame's taped begin, the recorder thread): kHgReset before the begin call (whatever an
//    unfinished frame left on GtaVkPlay is gone: the target is L again), then the frame verdict (BeginVerdict), the
//    census schedule and the plan (Planner: K from the census GPU EMA, cut ordinals by min-max chunk); a cut frame puts
//    kHgCut0 right after the begin: GtaVkPlay resets the aux pool of L and plays into a1 from there (so D0's frame-begin
//    stamp, the prefix's uploads and everything up to the first cut go first). A census frame resets its query pool and
//    stamps the begin; it is never cut (its stamps measure the frame's own GPU work, no gate hold between chunks).
//  * WBeginQuery in the prefix (before the stereo BeginFrame) of a cut frame still on a1: kHgCutLast right before the
//    query's begin (a whole-frame query - gta4_gpu_counters - lives in L only; no further cut, 64 frames uncut).
//  * The exit of WEndRendering (outside a scope, after ReplayScope's right eye and the U3 rebind): a candidate. The
//    census stamps it; a planned cut puts kHgCut (or kHgCutLast: the target becomes L) holding the live state, then
//    Publish. The recorder forgets its eye-block state (the next draw pushes it into the new buffer).
//  * EndFrameImpl, before the M1 tail's PutCall / the drain: the census end stamp, kHgSeal (the current aux ended, the
//    target L, the list complete). BeginFrame of a frame that is not a stereo frame seals at once.
//  * The escape drains (Dispatch: a begin with a foreign pNext, a barrier with pNext): no further cut this frame; the
//    direct call after the drain goes into GtaVkPlay's current target (HgEscape), so the order holds.
//  * GtaVkPlay (HgPlayChunk, the latched PlayChunk): plays into the target; a kHgCut* record ends / begins / switches
//    (hg_split_logic.h SplitState), re-emits the snapshot (Emit, graphics) and the compute shadow (the last COMPUTE
//    pipeline / sets seen in this frame's FCmds) into the new buffer, and audits draws / dispatches that use only the
//    carry (carry-only, the 5 s line).
//  * The hook (HgTakeChunks, any thread): the sealed list of L.
// Aux pools: per logical L (at most 8; a 9th L is never cut, counted aux-fail), a command pool of the recorder queue
// family with 13 primaries (allocated through the table below the stereo hooks: no g_pool_cb entry), reset at kHgCut0
// (L's slot fence was waited before L's pool reset), every aux begun with L's begin flags, ended through
// vkGetDeviceProcAddr's vkEndCommandBuffer (below D0's wrapper: aux buffers are not frames for D0). A failed Reset / Begin
// / End makes L the target for the rest of the frame and that L is never cut again (aux-fail). Teardown
// (HgTapeDeviceGone): GtaVkPlay drained first, the entries cleared (PlayRecord refuses a cleared entry), the recorder
// resets its own state at its next FrameBegin.

namespace hgs {

enum Kind : uint32_t { kReset = 0, kCut0, kCut, kCutLast, kSeal, kMarkDispatch };

struct Entry {
  std::atomic<VkCommandBuffer> L{VK_NULL_HANDLE};
  std::atomic<VkCommandBuffer> cur{VK_NULL_HANDLE};  // GtaVkPlay's target for L (null: L itself)
  VkCommandPool pool = VK_NULL_HANDLE;
  VkCommandBuffer aux[quest_hgs::kAux] = {};
  VkQueryPool qp = VK_NULL_HANDLE;
  bool tried = false, ok = false;  // the recorder thread
  quest_hgs::SplitState st;        // Dev::m
  bool census_pending = false;     // the recorder thread: a census frame of this L waits for its readback
  int census_m = 0;
  bool census_b2 = false;                    // that census frame classed its candidates (census_cls)
  uint8_t census_cls[quest_hgs::kMaxCand] = {};  // the class of the scope that ended at each candidate
  std::atomic<bool> broken{false};  // GtaVkPlay: an aux Reset / Begin / End failed: this L is never cut again
};
struct Shadow {  // GtaVkPlay: the compute state of the frame being played
  VkPipeline pipeline = VK_NULL_HANDLE;
  // The COMPUTE set binds as made (a multi-set bind keeps its dynamic offsets whole, whatever each set's share), in
  // bind order; a bind whose range a later one covers is dropped. Re-issued in order, they leave every set index as the
  // stream left it (bounded: one entry per distinct [first, first + count) range of the 8 indices).
  struct Bind {
    VkPipelineLayout layout = VK_NULL_HANDLE;
    uint32_t first = 0, count = 0;
    std::vector<VkDescriptorSet> sets;
    std::vector<uint32_t> dynamic;
  };
  std::vector<Bind> binds;
  bool any = false;
};
struct Dev {
  static constexpr int kN = 8;
  std::mutex m;  // leaf: every Entry::st, pending, stats
  Entry e[kN];
  std::atomic<int> mode{0};
  std::atomic<int64_t> chunk_us{2700};
  std::atomic<int> kmax{12};
  std::atomic<uint32_t> b2{0};  // B2: debug.gta4.xr_hgate_b2's built bits (HgTapeConfig), latched per frame
  std::atomic<uint32_t> family{0};
  std::atomic<double> period_ns{0.0};
  std::atomic<uint32_t> pending{0};       // sealed lists not taken yet (Dev::m for the writes)
  std::atomic<uint32_t> foreign_hold{0};  // frames without cuts after a foreign recorder submit (the hook)
  std::atomic<uint32_t> carry_only{0};    // GtaVkPlay
  std::atomic<uint32_t> aux_fail{0};
  PFN_vkCreateCommandPool CreateCommandPool = nullptr;
  PFN_vkDestroyCommandPool DestroyCommandPool = nullptr;
  PFN_vkEndCommandBuffer EndCommandBuffer = nullptr;
  PFN_vkCreateQueryPool CreateQueryPool = nullptr;
  PFN_vkDestroyQueryPool DestroyQueryPool = nullptr;
  PFN_vkGetQueryPoolResults GetQueryPoolResults = nullptr;
  bool fns_tried = false, fns_ok = false;  // the recorder thread
  // HgTapeDeviceGone (any thread): the recorder-thread state below and the entries' tried / ok / census are reset by
  // the recorder itself at its next FrameBegin (never written from the teardown thread)
  std::atomic<bool> reset_req{false};
  // the recorder thread (frame_cb / frame_entry / fp / query_*: only behind Deferred(cb) or the owner check)
  quest_hgs::Planner planner;
  quest_hgs::FramePlan fp;
  VkCommandBuffer frame_cb = VK_NULL_HANDLE;
  VkCommandBufferUsageFlags usage = 0;  // L's begin flags (every aux is begun with them)
  int frame_entry = -1;
  int query_depth = 0;      // taped vkCmdBeginQuery - vkCmdEndQuery of the frame
  uint32_t query_hist = 0;  // frames left without cuts after a query across BeginFrame / the frame end
  bool on_l = false;        // the last planned cut made L the target (a later query lives in L only)
  bool prefix = false;      // between L's taped begin and the stereo BeginFrame (no pass open)
  bool seal_query_logged = false, prefix_query_logged = false, table_full_logged = false;
  // B2 (debug.gta4.xr_hgate_b2 0x1, log only; the recorder thread): latched at FrameBegin, the class of the scope
  // being recorded (ScopeBegin), this frame's record (merged into stats.d at FrameEnd)
  bool fp_b2 = false;
  int scope_cls = quest_hgs::kClsOther;
  quest_hgs::B2Frame fb2;
  // the frame's view -> (format, width) cache: ScopeBegin takes g_mutex only for a view not yet seen this frame (a
  // frame's views live while its command buffer records; cleared at every latched FrameBegin)
  struct B2View {
    VkImageView view = VK_NULL_HANDLE;
    uint32_t format = 0, width = 0;
  };
  static constexpr int kB2Views = 16;
  B2View b2_views[kB2Views];
  int b2_nviews = 0;
  // GtaVkPlay
  Shadow shadow;
  bool carry_gfx = false, carry_sets = false, carry_cmp = false;
  // Dev::m
  quest_hgs::TapeStats stats;
};
Dev& H() {
  static Dev* d = new Dev();  // never freed (GtaVkPlay may play after a device is gone)
  return *d;
}

inline int Find(VkCommandBuffer L) {
  if (!L) return -1;
  Dev& h = H();
  for (int i = 0; i < Dev::kN; ++i)
    if (h.e[i].L.load(std::memory_order_acquire) == L) return i;
  return -1;
}
// The recorder thread: L's entry (a free one claimed). -1: the table is full.
int EntryFor(VkCommandBuffer L) {
  const int i = Find(L);
  if (i >= 0) return i;
  Dev& h = H();
  for (int k = 0; k < Dev::kN; ++k) {
    if (h.e[k].L.load(std::memory_order_relaxed)) continue;
    std::lock_guard<std::mutex> lock(h.m);
    h.e[k].st = quest_hgs::SplitState{};
    h.e[k].cur.store(VK_NULL_HANDLE, std::memory_order_relaxed);
    h.e[k].L.store(L, std::memory_order_release);
    return k;
  }
  return -1;
}

bool Fns() {
  Dev& h = H();
  if (h.fns_tried) return h.fns_ok;
  h.fns_tried = true;
  h.CreateCommandPool = reinterpret_cast<PFN_vkCreateCommandPool>(quest_xr::DeviceProc("vkCreateCommandPool"));
  h.DestroyCommandPool = reinterpret_cast<PFN_vkDestroyCommandPool>(quest_xr::DeviceProc("vkDestroyCommandPool"));
  h.EndCommandBuffer = reinterpret_cast<PFN_vkEndCommandBuffer>(quest_xr::DeviceProc("vkEndCommandBuffer"));
  h.CreateQueryPool = reinterpret_cast<PFN_vkCreateQueryPool>(quest_xr::DeviceProc("vkCreateQueryPool"));
  h.DestroyQueryPool = reinterpret_cast<PFN_vkDestroyQueryPool>(quest_xr::DeviceProc("vkDestroyQueryPool"));
  h.GetQueryPoolResults = reinterpret_cast<PFN_vkGetQueryPoolResults>(quest_xr::DeviceProc("vkGetQueryPoolResults"));
  h.fns_ok = h.CreateCommandPool && h.DestroyCommandPool && h.EndCommandBuffer && h.CreateQueryPool &&
             h.DestroyQueryPool && h.GetQueryPoolResults && R.AllocateCommandBuffers && R.ResetCommandPool &&
             R.BeginCommandBuffer && g_device;
  if (!h.fns_ok)
    SLOG(ANDROID_LOG_ERROR, "XR hgate tape: refused: vkCreateCommandPool / vkEndCommandBuffer / query pool procs missing");
  return h.fns_ok;
}

// The recorder thread: the aux pool, its 13 primaries and the census query pool of an entry (once).
bool EnsureAux(Entry& e) {
  if (e.tried) return e.ok;
  e.tried = true;
  Dev& h = H();
  if (!Fns()) {
    h.aux_fail.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pi.queueFamilyIndex = h.family.load(std::memory_order_relaxed);
  bool ok = h.CreateCommandPool(g_device, &pi, nullptr, &e.pool) == VK_SUCCESS && e.pool;
  if (ok) {
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = e.pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = quest_hgs::kAux;
    ok = R.AllocateCommandBuffers(g_device, &ai, e.aux) == VK_SUCCESS;
  }
  if (ok) {
    VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qi.queryCount = quest_hgs::kQueries;
    if (h.CreateQueryPool(g_device, &qi, nullptr, &e.qp) != VK_SUCCESS) e.qp = VK_NULL_HANDLE;  // (no census, cuts ok)
  }
  if (!ok) {
    if (e.pool) h.DestroyCommandPool(g_device, e.pool, nullptr);
    e.pool = VK_NULL_HANDLE;
    for (VkCommandBuffer& a : e.aux) a = VK_NULL_HANDLE;
    h.aux_fail.fetch_add(1, std::memory_order_relaxed);
    SLOG(ANDROID_LOG_ERROR, "XR hgate tape: the aux pool of frame command buffer %p failed: this one is never cut",
         static_cast<void*>(e.L.load()));
  }
  e.ok = ok;
  return ok;
}

// The recorder thread: a kHgCut* record (snap: the live state to re-emit into the new target). c: L's begin flags on
// every record that can begin an aux (kCut0 / kCut / kCutLast, a2 .. a(K-1) included).
void PutRecord(uint32_t kind, int entry, const Bound* snap) {
  PkFlushOwner();
  FCmd& x = Put(FOp::kHgCut);
  x.a = kind;
  x.b = uint32_t(entry);
  x.c = (kind == kCut0 || kind == kCut || kind == kCutLast) ? uint32_t(H().usage) : 0u;
  x.d = UINT32_MAX;
  if (snap) {
    x.d = uint32_t(g_def.open->calls.size());
    g_def.open->calls.push_back([s = std::make_shared<Bound>(*snap)](VkCommandBuffer t) { Emit(t, *s, false); });
  }
  PutDone();
}

// The recorder thread, L's taped vkBeginCommandBuffer, before the begin call.
void BeginReset(VkCommandBuffer cb) {
  const int i = Find(cb);
  if (i >= 0) PutRecord(kReset, i, nullptr);
}

// The recorder thread, after L's taped begin: the verdict, the census, the plan, kHgCut0.
void FrameBegin(VkCommandBuffer cb, VkCommandBufferUsageFlags usage) {
  Dev& h = H();
  if (h.reset_req.exchange(false, std::memory_order_acq_rel)) [[unlikely]] {
    // (a device was destroyed: its pools are gone; the new device's procs, pools and census start over)
    for (Entry& x : h.e) {
      x.tried = x.ok = x.census_pending = false;
      x.census_m = 0;
    }
    h.fns_tried = h.fns_ok = false;
    h.planner = quest_hgs::Planner{};
    h.query_hist = 0;
  }
  h.fp = quest_hgs::FramePlan{};
  h.frame_cb = cb;
  h.usage = usage;
  h.frame_entry = -1;
  h.query_depth = 0;
  h.on_l = false;
  h.prefix = true;
  h.fp_b2 = false;
  const uint32_t fh = h.foreign_hold.load(std::memory_order_relaxed);
  if (fh) h.foreign_hold.store(fh - 1, std::memory_order_relaxed);
  if (h.query_hist) --h.query_hist;
  const int mode = h.mode.load(std::memory_order_acquire);
  if (!quest_hgs::TapeMode(mode)) return;
  // (B2: the diagnostics bit applies from this frame; it changes no cut)
  h.fp_b2 = (h.b2.load(std::memory_order_relaxed) & quest_hgs::kB2BuiltBits) != 0;
  if (h.fp_b2) [[unlikely]] {
    h.fb2 = quest_hgs::B2Frame{};
    h.b2_nviews = 0;
  }
  quest_hgs::BeginIn b;
  b.mode = mode;
  b.deferred = true;
  b.diag = gputime::on.load(std::memory_order_relaxed) || flow::prop.load(std::memory_order_relaxed) ||
           ndrp2::g_go.phase.load(std::memory_order_relaxed) != 0;
  b.rp2 = ndrp2::TwinFlags() != 0 || g_nd_g91_bits.load(std::memory_order_relaxed) != 0;
  b.async = g_async_prop.load(std::memory_order_relaxed);
  b.query_hist = h.query_hist > 0 || fh > 0;
  const int ei = EntryFor(cb);
  if (ei < 0) [[unlikely]] {
    // the split table is full (a 9th frame command buffer): never cut, counted aux-fail (the proof's INVALID), not a
    // silent "few"
    h.aux_fail.fetch_add(1, std::memory_order_relaxed);
    if (!h.table_full_logged) {
      h.table_full_logged = true;
      SLOG(ANDROID_LOG_ERROR,
           "XR hgate tape: the split table is full (%d frame command buffers seen): frame command buffer %p is never cut "
           "(aux-fail)", Dev::kN, static_cast<void*>(cb));
    }
  }
  b.aux_ok = ei >= 0 && !h.e[ei].broken.load(std::memory_order_acquire) && EnsureAux(h.e[ei]);
  const int verdict = quest_hgs::BeginVerdict(b);
  h.fp.verdict = verdict;
  {
    std::lock_guard<std::mutex> lock(h.m);
    ++h.stats.frames;
    if (verdict != quest_hgs::kVerdictCut) {
      if (verdict >= 0 && verdict < quest_hgs::kNoCutCount) ++h.stats.nocut[verdict];
      // a frame held only by a foreign recorder submit: shown apart (of "query") in the tape suffix
      if (verdict == quest_hgs::kNcQuery && h.query_hist == 0 && fh > 0) ++h.stats.foreign_hold;
      return;
    }
    ++h.stats.eligible;
  }
  Entry& e = h.e[ei];
  h.frame_entry = ei;
  // the census readback of this L's last census frame (its slot fence was waited before the pool reset)
  if (e.census_pending) {
    e.census_pending = false;
    const int m = e.census_m;
    uint64_t ts[quest_hgs::kMaxCand + 1];
    uint64_t end = 0;
    if (m > 0 && e.qp &&
        h.GetQueryPoolResults(g_device, e.qp, 0, uint32_t(m + 1), sizeof(uint64_t) * size_t(m + 1), ts,
                              sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS &&
        h.GetQueryPoolResults(g_device, e.qp, uint32_t(quest_hgs::kMaxCand + 1), 1, sizeof(end), &end,
                              sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
      quest_hgs::Census c;
      if (quest_hgs::BuildCensus(ts, m, end, h.period_ns.load(std::memory_order_relaxed), &c)) {
        h.planner.NoteCensus(c);
        std::lock_guard<std::mutex> lock(h.m);
        ++h.stats.census_ok;
        // the census's largest gap and the classes at its ends
        float gap = 0.f;
        int ga = quest_hgs::kClsBegin, gb = quest_hgs::kClsEnd;
        if (h.fp_b2 && e.census_b2 && quest_hgs::CensusGap(c, e.census_cls, &gap, &ga, &gb)) [[unlikely]]
          quest_hgs::B2NoteGap(h.stats.d, gap, ga, gb);
      }
    }
  }
  h.fp.census = e.qp != VK_NULL_HANDLE && h.planner.CensusDue();
  const quest_hgs::Cuts& plan = h.planner.For(h.chunk_us.load(std::memory_order_relaxed) * 1000,
                                              h.kmax.load(std::memory_order_relaxed));
  // a census frame is not cut: its stamps then measure the frame's own GPU work, no gate hold
  if (plan.n >= 1 && !h.fp.census) {
    h.fp.active = true;
    h.fp.K = plan.K;
    h.fp.n = plan.n;
    for (int i = 0; i < plan.n; ++i) h.fp.ord[i] = plan.ord[i];
    h.fp.plan_m = h.planner.plan_m;
    PutRecord(kCut0, ei, nullptr);
  }
  if (h.fp.census) {
    D.CmdResetQueryPool(cb, e.qp, 0, uint32_t(quest_hgs::kQueries));
    D.CmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, e.qp, 0);
  }
  std::lock_guard<std::mutex> lock(h.m);
  if (h.fp_b2) h.stats.b2 |= quest_hgs::kB2BuiltBits;
  if (h.fp.census) ++h.stats.census;
  h.stats.k_plan_max = std::max<uint32_t>(h.stats.k_plan_max, uint32_t(h.fp.active ? plan.K : 1));
  if (h.fp.active)
    h.stats.max_chunk_pm = std::max<uint32_t>(h.stats.max_chunk_pm, uint32_t(plan.max_chunk * 1000.f + 0.5f));
}

// The recorder thread: the seal of a cut frame (snap: the live state for L's remainder).
void SealNow(const Bound* snap, bool count_query) {
  Dev& h = H();
  if (!h.fp.active || h.frame_entry < 0) return;
  if (count_query && h.query_depth > 0 && !h.on_l) {
    std::lock_guard<std::mutex> lock(h.m);
    ++h.stats.seal_query;
    h.query_hist = 64;
    if (!h.seal_query_logged) {
      h.seal_query_logged = true;
      SLOG(ANDROID_LOG_ERROR,
           "XR hgate tape: a query (depth %d) is open at the seal of a cut frame: it spans two command buffers; no "
           "cuts for 64 frames (a query begun after the prefix, outside a scope, left open)", h.query_depth);
    }
  }
  PutRecord(kSeal, h.frame_entry, snap);
  h.fp.active = false;
  quest_hgs::Stop(h.fp, h.fp.stop_reason >= 0 ? h.fp.stop_reason : quest_hgs::kNcFew);
}

// The tape BeginFrame (stereo on, the Recorder set up): a query begun in the prefix sits in a1 of a cut frame.
// (Such a query was cut to L before its begin by PrefixQuery; the history keeps the next 64 frames uncut.)
void BeginFrameOn(VkCommandBuffer cb) {
  Dev& h = H();
  if (cb != h.frame_cb) return;
  h.prefix = false;
  if (h.query_depth <= 0) return;
  h.query_hist = 64;
  quest_hgs::Stop(h.fp, quest_hgs::kNcQuery);
}
// The tape BeginFrame of a frame that is not a stereo frame (no EndFrameImpl will seal it): seal at once.
void BeginFrameOff(VkCommandBuffer cb) {
  Dev& h = H();
  if (cb != h.frame_cb) return;
  h.prefix = false;
  if (!h.fp.active || !Deferred(cb)) return;
  const Bound none{};
  SealNow(&none, true);
  Publish();
}

// B2 (debug.gta4.xr_hgate_b2 0x1, log only): WBeginRendering's end (r: the scope just begun) - its class by shape
// (quest_hgs::ClassOf) for the candidate at its exit. Only for a cut or census frame with the bit latched (the image
// lookups take g_mutex: never on the unlatched / bit-0 path).
void ScopeBegin(Recorder* r, VkCommandBuffer cb) {
  if (!Deferred(cb)) return;  // (first: frame_cb / fp are the recorder thread's)
  Dev& h = H();
  h.scope_cls = quest_hgs::kClsOther;
  if (!h.fp_b2 || cb != h.frame_cb || h.frame_entry < 0 || !(h.fp.active || h.fp.census)) return;
  quest_hgs::ScopeSig s;
  s.eye = r->scope_eye;
  s.mixed = r->scope_mixed;
  s.ncolor = int(r->color.size());
  s.c0_clear = !r->color.empty() && r->color[0].loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR;
  s.has_depth = r->has_depth;
  // (the recorder thread is the CPU wall - g_mutex and the two map lookups only for a view new to this frame, the rest
  // from the frame's cache)
  const auto cached = [&](VkImageView view, uint32_t* format, uint32_t* width) {
    for (int k = 0; k < h.b2_nviews; ++k)
      if (h.b2_views[k].view == view) {
        *format = h.b2_views[k].format;
        *width = h.b2_views[k].width;
        return true;
      }
    return false;
  };
  const VkImageView c0 = r->color.empty() ? VK_NULL_HANDLE : r->color[0].imageView;
  const VkImageView dv = r->has_depth ? r->depth.imageView : VK_NULL_HANDLE;
  const bool c0_hit = !c0 || cached(c0, &s.c0_format, &s.c0_width);
  const bool dv_hit = !dv || cached(dv, &s.depth_format, &s.depth_width);
  if (!c0_hit || !dv_hit) {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto image = [&](VkImageView view, uint32_t* format, uint32_t* width) {
      auto v = g_views.find(view);
      if (v != g_views.end())
        if (auto i = g_images.find(v->second.image); i != g_images.end()) {
          *format = uint32_t(i->second.ci.format);
          *width = i->second.ci.extent.width;
        }
      if (h.b2_nviews < Dev::kB2Views) h.b2_views[h.b2_nviews++] = Dev::B2View{view, *format, *width};
    };
    if (!c0_hit) image(c0, &s.c0_format, &s.c0_width);
    if (!dv_hit) image(dv, &s.depth_format, &s.depth_width);
  }
  h.scope_cls = quest_hgs::ClassOf(s);
}

// The recorder thread, the exit of WEndRendering (r: the frame's recorder, the scope ended).
void Candidate(Recorder* r, VkCommandBuffer cb, bool after_mv) {
  if (!Deferred(cb)) return;  // (first: frame_cb / fp are the recorder thread's)
  Dev& h = H();
  if (cb != h.frame_cb || h.frame_entry < 0) return;
  if (!h.fp.active && !h.fp.census) {  // (an eligible frame not cut: its candidate count is the planner's M' too)
    ++h.fp.cand;
    return;
  }
  PkFlushOwner();
  Entry& e = h.e[h.frame_entry];
  const int o = h.fp.cand;
  if (h.fp.census && o < quest_hgs::kMaxCand)
    D.CmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, e.qp, uint32_t(1 + o));
  // after_mv: the multiview exit (r->mv is already cleared there, so the old `!r->mv` term could never refuse). Not
  // legal: the buffer still has the multiview VARIANT bound while the carry would bind r->live's original, and a next
  // multiview scope that draws without a rebind relies on the variant. (debug.gta4.multiview is opt-in, default off: no
  // cut lost by default.)
  const bool legal = !r->in_scope && !r->async && !r->pending && !r->nd_inst.active && !r->nd_go && !after_mv &&
                     h.query_depth == 0;
  int planned = -1;
  if (h.fp_b2) [[unlikely]] {  // (B2, log only: what a planned ordinal met; nothing below depends on it)
    if (h.fp.census && o < quest_hgs::kMaxCand) e.census_cls[o] = uint8_t(h.scope_cls);
    if (quest_hgs::CutDue(h.fp, o)) {
      planned = h.fp.ord[h.fp.next];
      if (!legal) {
        const bool terms[quest_hgs::kIlCount] = {r->in_scope, r->async,          r->pending,          r->nd_inst.active,
                                                 r->nd_go,    after_mv,          h.query_depth != 0};
        for (int i = 0; i < quest_hgs::kIlCount; ++i) h.fb2.illegal[i] += terms[i] ? 1u : 0u;
      }
    }
  }
  const int v = quest_hgs::AtCandidate(h.fp, legal);
  if (v == quest_hgs::kCandNone) return;
  if (h.fp_b2 && planned >= 0) [[unlikely]] {
    if (h.fb2.ndelta < quest_hgs::kKMax) h.fb2.delta[h.fb2.ndelta++] = o - planned;
    ++h.fb2.cut_at[std::clamp(h.scope_cls, 0, quest_hgs::kClsCount - 1)];
  }
  PutRecord(v == quest_hgs::kCandCutLast ? kCutLast : kCut, h.frame_entry, &r->live);
  ForgetEye();  // (the recorder's eye-block state named L: the next draw pushes the block into the new buffer)
  if (v == quest_hgs::kCandCutLast) h.on_l = true;  // (L is the target from here; the seal only completes the list)
  Publish();
}

// The recorder thread, EndFrameImpl before the M1 tail / the drain.
void FrameEnd(Recorder& r, VkCommandBuffer cb) {
  Dev& h = H();
  if (cb != h.frame_cb) return;
  const bool def = Deferred(cb);
  const bool cut = h.fp.done > 0 || h.fp.active;  // (kHgCut0 put: at least a1 + L)
  if (def && h.fp.census && h.frame_entry >= 0) {
    PkFlushOwner();
    Entry& e = h.e[h.frame_entry];
    D.CmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, e.qp, uint32_t(quest_hgs::kMaxCand + 1));
    e.census_pending = true;
    e.census_m = std::min(h.fp.cand, quest_hgs::kMaxCand);
    e.census_b2 = h.fp_b2;
  }
  if (def && h.fp.active) SealNow(&r.live, true);
  if (h.query_depth > 0) h.query_hist = std::max<uint32_t>(h.query_hist, 64);
  if (h.fp.verdict == quest_hgs::kVerdictCut) {
    h.planner.m_last = h.fp.cand;
    std::lock_guard<std::mutex> lock(h.m);
    if (cut) {
      ++h.stats.cut;
      if (h.fp_b2) [[unlikely]] quest_hgs::B2Merge(h.stats.d, h.fb2, h.fp.cand, h.fp.plan_m, h.planner.map.m);
    } else {
      const int why = h.fp.stop_reason >= 0 ? h.fp.stop_reason : quest_hgs::kNcFew;
      ++h.stats.nocut[why];
    }
  }
  h.fp = quest_hgs::FramePlan{};
  h.frame_cb = VK_NULL_HANDLE;
  h.frame_entry = -1;
  h.prefix = false;
}

// Any non-taped vkBeginCommandBuffer (any thread). L begun without the tape (a begin with a pNext, after the drain:
// GtaVkPlay is idle for L): the target is L, no cuts this frame. The recorder-thread fields only on the recorder thread
// (upload / XR threads reached them: a data race); the entry's state under Dev::m from any thread.
void ResetDirect(VkCommandBuffer cb) {
  Dev& h = H();
  if (pthread_equal(pthread_self(), g_def.owner.load(std::memory_order_relaxed)) && cb == h.frame_cb) {
    h.fp = quest_hgs::FramePlan{};
    h.frame_cb = VK_NULL_HANDLE;
    h.frame_entry = -1;
    h.prefix = false;
  }
  const int i = Find(cb);
  if (i < 0) return;
  Entry& e = h.e[i];
  std::lock_guard<std::mutex> lock(h.m);
  if (e.st.sealed) h.pending.fetch_sub(1, std::memory_order_acq_rel);
  quest_hgs::Reset(e.st);
  e.cur.store(VK_NULL_HANDLE, std::memory_order_release);
}
// BeginFrame: a frame that never reached EndFrame had its queued commands dropped (GtaVkPlay's state of that L is reset
// by its next begin): its plan is gone.
void Dropped(VkCommandBuffer failed) {
  Dev& h = H();
  if (failed != h.frame_cb) return;
  h.fp = quest_hgs::FramePlan{};
  h.frame_cb = VK_NULL_HANDLE;
  h.frame_entry = -1;
  h.prefix = false;
}

// The recorder thread: a query begun in the prefix of a cut frame while the target is an aux: the cut to L before it
// (quest_hgs::PrefixQueryCut; e.g. gta4_gpu_counters switched on mid-run: its query begins right after L's begin and
// ends in L after EndFrame).
void PrefixQuery(VkCommandBuffer cb) {
  Dev& h = H();
  if (Recorder* r = Rec(cb); r && r->in_scope) return;  // (never inside a pass; the prefix has none)
  if (!quest_hgs::PrefixQueryCut(h.fp, h.on_l)) return;
  const Bound none{};  // (the prefix binds no graphics state the frame relies on; the carry audit would count it)
  PutRecord(kCutLast, h.frame_entry, &none);
  ForgetEye();
  h.on_l = true;
  {
    std::lock_guard<std::mutex> lock(h.m);
    ++h.stats.query_cut;
  }
  if (!h.prefix_query_logged) {
    h.prefix_query_logged = true;
    SLOG(ANDROID_LOG_WARN, "XR hgate tape: a query begun in the prefix of a cut frame: cut to L before it (a1 = the prefix "
                           "before the query; no cuts for 64 frames)");
  }
  Publish();
}
// WBeginQuery / WEndQuery (any thread; taped: the frame's own).
inline void Query(VkCommandBuffer cb, int delta) {
  if (!Deferred(cb)) return;  // (first: frame_cb / query_depth are the recorder thread's)
  Dev& h = H();
  if (cb != h.frame_cb) return;
  if (delta > 0 && h.query_depth == 0 && h.prefix && h.fp.active && !h.on_l && h.frame_entry >= 0) [[unlikely]]
    PrefixQuery(cb);
  h.query_depth += delta;
}

// ---- GtaVkPlay ----

void ShadowEmit(VkCommandBuffer cb) {
  const Shadow& s = H().shadow;
  if (!s.any) return;
  if (s.pipeline) R.CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeline);
  for (const Shadow::Bind& b : s.binds)
    R.CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, b.layout, b.first, b.count, b.sets.data(),
                            uint32_t(b.dynamic.size()), b.dynamic.data());
}
void ShadowNote(const FCmd& c, const uint8_t* blob) {
  Shadow& s = H().shadow;
  if (c.op == FOp::kPipeline) {
    s.pipeline = VkPipeline(c.h0);
    s.any = true;
    H().carry_cmp = false;
    return;
  }
  // kSets: c sets from `first` (b), then d dynamic offsets for the whole bind (in set order). The bind is kept as made
  // (a multi-set bind used to lose its offsets: an invalid re-bind with dynamic descriptors).
  if (!c.c) return;
  const auto* sets = reinterpret_cast<const VkDescriptorSet*>(blob + c.blob);
  const auto* dyn = reinterpret_cast<const uint32_t*>(blob + c.blob + c.c * sizeof(VkDescriptorSet));
  const uint32_t first = c.b, count = c.c;
  Shadow::Bind keep;
  auto same = std::find_if(s.binds.begin(), s.binds.end(),
                           [&](const Shadow::Bind& x) { return x.first == first && x.count == count; });
  if (same != s.binds.end()) {  // (the common case: the same index again - its vectors' storage reused)
    keep = std::move(*same);
    s.binds.erase(same);
  }
  s.binds.erase(std::remove_if(s.binds.begin(), s.binds.end(),
                               [&](const Shadow::Bind& x) {
                                 return x.first >= first && x.first + x.count <= first + count;
                               }),
                s.binds.end());
  keep.layout = VkPipelineLayout(c.h0);
  keep.first = first;
  keep.count = count;
  keep.sets.assign(sets, sets + count);
  keep.dynamic.assign(dyn, dyn + c.d);
  s.binds.push_back(std::move(keep));
  s.any = true;
}
void Audit(const FCmd& c, const uint8_t* blob) {
  Dev& h = H();
  switch (c.op) {
    case FOp::kPipeline:
      if (c.a == uint32_t(VK_PIPELINE_BIND_POINT_GRAPHICS)) h.carry_gfx = false;
      break;
    case FOp::kSets:
      if (c.a == uint32_t(VK_PIPELINE_BIND_POINT_GRAPHICS)) h.carry_sets = false;
      break;
    case FOp::kPacket:  // (R11 R4: c = 1 when a draw is among the parts; its set binds count as the stream's)
      quest_r113::PkForEach(blob + c.blob, c.b, [&](const quest_r113::PkPart& p, const uint8_t*) {
        if (p.kind == quest_r113::kPkSets) h.carry_sets = false;
      });
      if (c.c == 1 && (h.carry_gfx || h.carry_sets)) h.carry_only.fetch_add(1, std::memory_order_relaxed);
      break;
    case FOp::kDraw:
    case FOp::kDrawIndexed:
    case FOp::kDrawIndexedIndirect:
      if (h.carry_gfx || h.carry_sets) h.carry_only.fetch_add(1, std::memory_order_relaxed);
      break;
    default:
      break;
  }
}

// A kHgCut* record: the step of the target machine, the Vulkan calls, the carry. Returns the new target.
VkCommandBuffer PlayRecord(Chunk& ch, const FCmd& c, VkCommandBuffer cb) {
  Dev& h = H();
  if (c.a == kMarkDispatch) {
    if (h.carry_cmp) h.carry_only.fetch_add(1, std::memory_order_relaxed);
    return cb;
  }
  if (c.b >= uint32_t(Dev::kN)) return cb;
  Entry& e = h.e[c.b];
  const VkCommandBuffer L = ch.cb;
  // the entry is not this L any more (HgTapeDeviceGone cleared it) or has no aux pool: nothing to switch, the stream
  // stays where it plays
  if (e.L.load(std::memory_order_acquire) != L) return cb;
  if (c.a != kReset && !e.pool) return cb;
  quest_hgs::Step st;
  {
    std::lock_guard<std::mutex> lock(h.m);
    switch (c.a) {
      case kReset:
      case kCut0:
        // (a list nobody took is dropped: its frame was never submitted)
        if (e.st.sealed) h.pending.fetch_sub(1, std::memory_order_acq_rel);
        quest_hgs::Reset(e.st);
        if (c.a == kCut0) st = quest_hgs::Cut0(e.st);
        break;
      case kCut:
      case kCutLast:
        st = quest_hgs::Cut(e.st, c.a == kCutLast);
        break;
      case kSeal:
        st = quest_hgs::Seal(e.st);
        if (e.st.sealed) h.pending.fetch_add(1, std::memory_order_acq_rel);
        break;
      default:
        break;
    }
  }
  if (c.a == kReset || c.a == kCut0) {  // a new frame: nothing bound in it yet
    h.shadow = Shadow{};
    h.carry_gfx = h.carry_sets = h.carry_cmp = false;
  }
  if (c.a == kReset) {
    e.cur.store(VK_NULL_HANDLE, std::memory_order_release);
    return L;
  }
  // (fail fast) a failed Reset / End / Begin makes L the target with no further aux this frame and stops the cuts of
  // this L for good (aux-fail); never a record into a buffer that is not recording, never a listed buffer that is not
  // executable. (The hook cannot take the list in between: the frame is submitted after the worker played its seal -
  // the async tail runs on this thread, the sync path submits after the Drain.)
  const auto fail = [&](const char* what, int a) {
    h.aux_fail.fetch_add(1, std::memory_order_relaxed);
    e.broken.store(true, std::memory_order_release);
    SLOG(ANDROID_LOG_ERROR, "XR hgate tape: %s of aux %d failed: the rest of the frame into L, this L is never cut again",
         what, a);
  };
  if (st.reset && R.ResetCommandPool(g_device, e.pool, 0) != VK_SUCCESS) {
    {
      std::lock_guard<std::mutex> lock(h.m);
      quest_hgs::ResetFailed(e.st);
    }
    fail("vkResetCommandPool", -1);
    st.begin = -1;
    st.to_l = true;
  }
  if (st.end >= 0 && h.EndCommandBuffer(e.aux[st.end]) != VK_SUCCESS) {
    {
      std::lock_guard<std::mutex> lock(h.m);
      if (quest_hgs::EndFailed(e.st, st.end)) h.pending.fetch_sub(1, std::memory_order_acq_rel);
    }
    fail("vkEndCommandBuffer", st.end);
    st.begin = -1;
    st.to_l = true;
  }
  VkCommandBuffer next = cb;
  if (st.begin >= 0) {
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = c.c;
    if (R.BeginCommandBuffer(e.aux[st.begin], &begin) == VK_SUCCESS) {
      next = e.aux[st.begin];
    } else {
      {
        std::lock_guard<std::mutex> lock(h.m);
        quest_hgs::BeginFailed(e.st);
      }
      fail("vkBeginCommandBuffer", st.begin);
      next = L;
    }
  } else if (st.to_l) {
    next = L;
  }
  e.cur.store(next == L ? VK_NULL_HANDLE : next, std::memory_order_release);
  if (next != cb) ForgetEye();  // (GtaVkPlay's eye-block state named the old buffer)
  if (st.carry) {
    if (c.d != UINT32_MAX && c.d < ch.calls.size()) ch.calls[c.d](next);  // Emit(next, snapshot, left)
    ShadowEmit(next);
  }
  return next;
}

}  // namespace hgs

// The latched PlayChunk: into GtaVkPlay's target of L, the records switching it.
void HgPlayChunk(Chunk& ch) {
  hgs::Dev& h = hgs::H();
  const int ei = hgs::Find(ch.cb);
  VkCommandBuffer cb = ch.cb;
  if (ei >= 0) {
    const VkCommandBuffer cur = h.e[ei].cur.load(std::memory_order_acquire);
    if (cur) cb = cur;
  }
  const uint8_t* blob = ch.blob.data();
  for (const FCmd& c : ch.cmds) {
    if (c.op == FOp::kHgCut) [[unlikely]] {
      const VkCommandBuffer before = cb;
      cb = hgs::PlayRecord(ch, c, cb);
      // (a cut with a carry: the draws that follow rely on the carry until the stream binds again)
      if (cb != before && (c.a == hgs::kCut || c.a == hgs::kCutLast || c.a == hgs::kSeal) && c.d != UINT32_MAX) {
        h.carry_gfx = true;
        h.carry_sets = true;
        h.carry_cmp = h.shadow.pipeline != VK_NULL_HANDLE;
      }
      continue;
    }
    if (c.op == FOp::kPipeline || c.op == FOp::kSets) {
      if (c.a == uint32_t(VK_PIPELINE_BIND_POINT_COMPUTE)) hgs::ShadowNote(c, blob);
    }
    if (h.carry_gfx || h.carry_sets) [[unlikely]] hgs::Audit(c, blob);
    PlayFCmd(cb, ch, c, blob);
  }
}

// Dispatch's escape drains (after the Drain: GtaVkPlay is idle): the direct call goes into GtaVkPlay's target of L.
VkCommandBuffer HgEscape(VkCommandBuffer cb) {
  hgs::Dev& h = hgs::H();
  if (cb != h.frame_cb) return cb;
  quest_hgs::Stop(h.fp, quest_hgs::kNcDrain);
  const int ei = hgs::Find(cb);
  if (ei < 0) return cb;
  const VkCommandBuffer cur = h.e[ei].cur.load(std::memory_order_acquire);
  return cur ? cur : cb;
}
// Dispatch::CmdDispatch of a taped frame (the carry audit of a dispatch).
void HgNoteDispatch(VkCommandBuffer cb) {
  hgs::Dev& h = hgs::H();
  if (cb != h.frame_cb || h.frame_entry < 0 || !(h.fp.active || h.fp.done)) return;
  PkFlushOwner();
  FCmd& x = Put(FOp::kHgCut);
  x.a = hgs::kMarkDispatch;
  x.b = uint32_t(h.frame_entry);
  x.d = UINT32_MAX;
}
