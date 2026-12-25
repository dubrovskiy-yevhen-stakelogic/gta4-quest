// OCCLUSION TRUTH (gta4_quest_occ_truth N, default 0; DIAGNOSTIC census only): the stereo layer's part. Included by
// quest/stereo/stereo_tape.cpp (Android block) right after NdQueryEyesEnd, at quest_stereo namespace scope (it uses
// the anonymous namespace's Recorder, Rec, Taping, D, PkFlushOwner, Op::kQuery and the hooks' original slot values).
//
// Census frames ONLY (the renderer calls OccArm after the frame's query reset, OccDisarm at its Present): the device
// table slots of vkCmdDrawIndexed, vkCmdDraw, vkCmdEndRendering, vkCmdBeginQuery and vkCmdEndQuery (captured by
// InstallDeviceHooks into g_occ_slots) are pointed at the wrappers below and put back by OccDisarm. Off (no arm): the
// slots hold exactly the stereo hooks they held before, nothing of this file runs - not even a branch per draw.
//
// A wrapped draw on the armed command buffer and thread whose mark (OccMark, the renderer's per-command class) is G:
//   left eye: vkCmdBeginQuery(pool, 2k) ... the draw (through the ORIGINAL hook) ... vkCmdEndQuery(pool, 2k) right
//   eye: Op::kQuery begin (2k + 1) / end taped around the draw's taped Op::kDraw*: the replay plays them around
//               the same draw into the twins (ReplayJob: right replays only)
//   multiview: one query at 2k over both views (Vulkan uses 2k and 2k + 1; only the sum is meaningful)
//   left-only: a scope that is in a scope but not taped (shared / mixed): the left query alone (mode 3)
// Refused (drawn exactly as without the census, counted): past the cap, another query open on the command buffer
// (a game water / fire / translucency query, a diagnostic's NdQueryEyesBegin: no nested occlusion queries), no scope
// or a dead-skipped scope, an RP2 instance (active or stale: its split would end the render pass inside the query),
// the M5 async right eye (another submit), a command buffer that is not the recorded frame's.
// The queries never change a pipeline, a render pass, an attachment, a load / store op or a barrier: they only count
// samples. The one change in the command stream is that a pending R11 draw packet is emitted as its separate calls
// before the query begins (PkFlushOwner, as NdQueryEyesBegin does) - the same calls in the same order.
// quest/occ/occ_ctl_logic.h CensusDraw; OccArm's ctl: around a picked draw an empty bracket before and a 0 x 0 scissor
// twin after (the scissor through WSetScissor: recorded and taped, the live one restored), in the controls' own pool;
// the census' own bracket keeps slots 2k / 2k + 1 and, with no ctl, its exact calls. With PRECISE every bracket of
// both eyes carries the flag (the right eye's in the taped Op::kQuery's Cmd::c).
// Plan 4 (quest/occ/occ_ps_logic.h; gta4_quest_occ_truth_ps, default 0): a frame armed after the renderer's OccPsNext
// brackets the same draws / controls with the same calls in its PIPELINE_STATISTICS pools (the pool handles are
// swapped, no PRECISE flag); mode 2 brackets only the picked G draws, and at most the one-shot's cap (the launch's
// ramp) - the others are drawn exactly as without the census, counted (skip / over), not census draws.

namespace occ {
struct State {
  std::atomic<bool> armed{false};  // (other threads calling the swapped slots read it: relaxed / acquire)
  // The slots' values at the last arm (the stereo hooks, or whatever wraps them then): the wrappers forward to these;
  // kept after a disarm, so a call that read the slot just before the disarm still forwards correctly.
  VkCommandBuffer cb = VK_NULL_HANDLE;
  pthread_t thread{};
  VkQueryPool pool = VK_NULL_HANDLE;
  uint32_t cap = 0, used = 0;
  PFN_vkCmdDrawIndexed draw_indexed = nullptr;
  PFN_vkCmdDraw draw = nullptr;
  PFN_vkCmdEndRendering end_rendering = nullptr;
  PFN_vkCmdBeginQuery begin_query = nullptr;
  PFN_vkCmdEndQuery end_query = nullptr;
  quest_occ::MarkState mk;  // the renderer's class of the next draws (OccMark / OccLoopTop / OccIssue)
  int open = 0;        // queries the renderer has open on the armed command buffer (through the device slots)
  std::vector<quest_occ::Draw> draws;
  std::unordered_map<uint64_t, uint32_t> seen;  // state key -> ordinal (OrdinalIdent)
  std::array<uint64_t, quest_occ::kScCount> sc{};
  uint16_t scope = 0;  // vkCmdEndRendering calls of the armed frame (the draws' scope ordinal)
  // quest/occ/occ_ctl_logic.h: the controls' pool / cap / bits, the brackets' flags, the frame's control records and
  // refusals (all 0 / empty without OccArm's ctl)
  VkQueryPool ctl_pool = VK_NULL_HANDLE;
  uint32_t ctl_cap = 0, ctl_bits = 0, flags = 0, ctl_used = 0;
  std::vector<quest_occ::CtlRec> ctl;
  uint64_t ctl_ref[quest_occ::kCrCount] = {};
  // Plan 4 (quest/occ/occ_ps_logic.h): the frame's PS mode (0 = occlusion), bracket cap, ordinal of eligible G draws
  // (mode 2's pick), unbracketed draws
  uint32_t ps = 0, ps_cap = 0, gk = 0;
  uint64_t ps_skip = 0, ps_over = 0;
};
State g_st;
quest_occ::PsNext<VkQueryPool> g_ps_next;  // (recorder thread: OccPsNext -> the next OccArm)

// The brackets' calls (quest_occ::CensusDraw's Ops): the left eye recorded now, the right eye taped.
struct QOps {
  VkCommandBuffer cb;
  void Begin(VkQueryPool p, uint32_t q, uint32_t flags) { D.CmdBeginQuery(cb, p, q, flags); }
  void End(VkQueryPool p, uint32_t q) { D.CmdEndQuery(cb, p, q); }
  void Tape(VkQueryPool p, uint32_t q, bool begin, uint32_t flags) {
    if (Recorder* r = Rec(cb)) {  // (the right replay's query: begun / ended in the same taped scope)
      Cmd c{Op::kQuery};
      c.h0 = uint64_t(p);
      c.a = q;
      c.b = begin ? 1u : 0u;
      c.c = flags;
      r->tape.push_back(c);
    }
  }
  void Flush() { PkFlushOwner(); }
  void Scissor(const VkRect2D& s) { WSetScissor(cb, 0, 1, &s); }
};

inline bool Mine(VkCommandBuffer cb) {
  return g_st.armed.load(std::memory_order_acquire) && pthread_equal(pthread_self(), g_st.thread) && cb == g_st.cb;
}

template <typename F>
void Wrapped(VkCommandBuffer cb, uint16_t cls, const quest_occ::SplitInfo& sp, uint64_t count, uint64_t args_key,
             F&& draw) {
  State& o = g_st;
  auto& sc = o.sc;
  if (o.used >= o.cap) {
    ++sc[quest_occ::kScOver];
    return draw();
  }
  if (o.open > 0 || t_occ_foreign > 0) {
    ++sc[quest_occ::kScNested];
    return draw();
  }
  PkFlushOwner();  // (a pending draw packet first: the query brackets exactly this draw's calls)
  Recorder* r = Rec(cb);
  if (!r) {
    ++sc[quest_occ::kScNoRec];
    return draw();
  }
  if (!r->in_scope || r->dead_skip) {
    ++sc[quest_occ::kScNoScope];
    return draw();
  }
  if (r->nd_inst.active || r->nd_inst.stale) {
    ++sc[quest_occ::kScRp2];
    return draw();
  }
  if (r->async) {
    ++sc[quest_occ::kScAsync];
    return draw();
  }
  if (o.ps) [[unlikely]] {  // The PS frame's pick (mode 2) and ramp cap; unbracketed = not a census draw
    if (!quest_occ::PsPick(o.ps, sp.word, o.gk++)) {
      ++o.ps_skip;
      return draw();
    }
    if (o.used >= o.ps_cap) {
      ++o.ps_over;
      return draw();
    }
  }
  const uint8_t mode = r->mv ? quest_occ::kModeMultiview : Taping(cb) ? quest_occ::kModeTaped : quest_occ::kModeLeftOnly;
  // The state key: the bound pipeline, index buffer + offset, first vertex stream + offset (as the hooks tracked
  // them), the draw's arguments; its ordinal in the frame makes it an identity (quest_occ::OrdinalIdent).
  uint64_t key = quest_occ::Mix(args_key, uint64_t(r->live.pipeline));
  key = quest_occ::Mix(key, uint64_t(r->live.ib));
  key = quest_occ::Mix(key, uint64_t(r->live.ib_offset));
  key = quest_occ::Mix(key, r->live.vb_count ? uint64_t(r->live.vb[0]) : 0);
  key = quest_occ::Mix(key, r->live.vb_count ? uint64_t(r->live.vb_offset[0]) : 0);
  // the brackets (3.2 CensusDraw: with no ctl / flags exactly Begin(2k), [tape begin 2k + 1], the draw, PkFlushOwner,
  // End(2k), [tape end 2k + 1] - the census' own calls)
  QOps ops{cb};
  quest_occ::CtlCtx<VkQueryPool> cc;
  cc.pool = o.pool, cc.ctl_pool = o.ctl_pool, cc.bits = o.ctl_bits, cc.flags = o.flags, cc.ctl_cap = o.ctl_cap;
  cc.used = &o.used, cc.ctl_used = &o.ctl_used, cc.recs = &o.ctl, cc.ref = o.ctl_ref;
  const VkRect2D saved = r->live.scissor, zero{{0, 0}, {0, 0}};
  quest_occ::CensusDraw(ops, cc, mode, sp.word, r->live.scissor_valid, saved, zero, draw);
  quest_occ::Draw d;
  d.ident = quest_occ::OrdinalIdent(o.seen, key);
  d.indices = uint32_t(std::min<uint64_t>(count, UINT32_MAX));
  d.cls = cls;
  d.mode = mode;
  d.sp = sp;  // word 0 = no note: the split census counts it unknown
  d.sp.scope = o.scope;
  o.draws.push_back(d);
  ++o.used;
  ++sc[quest_occ::kScQueried];
}

// The mark's class for this draw; false: not a G draw (forwarded as is).
inline bool TakeMark(uint16_t* cls, quest_occ::SplitInfo* sp) { return g_st.mk.Take(cls, g_st.sc.data(), sp); }
// the forward pointers are written by OccArm on the recorder thread; another thread that reached a swapped slot loads
// them with acquire (paired with OccArm's release stores), never a stale null on the first arm.
template <typename P>
inline P Fwd(P* p) {
  return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}

VKAPI_ATTR void VKAPI_CALL WDrawIndexed(VkCommandBuffer cb, uint32_t indices, uint32_t instances, uint32_t first_index,
                                        int32_t vertex_offset, uint32_t first_instance) {
  State& o = g_st;
  uint16_t cls = 0;
  quest_occ::SplitInfo sp;
  if (!Mine(cb) || !TakeMark(&cls, &sp))
    return Fwd(&o.draw_indexed)(cb, indices, instances, first_index, vertex_offset, first_instance);
  if (instances != 1 || first_instance != 0) cls |= quest_occ::kClsRun;
  uint64_t args = quest_occ::Mix(0xD1u, indices);
  args = quest_occ::Mix(args, instances);
  args = quest_occ::Mix(args, first_index);
  args = quest_occ::Mix(args, uint32_t(vertex_offset));
  args = quest_occ::Mix(args, first_instance);
  Wrapped(cb, cls, sp, uint64_t(indices) * instances, args,
          [&] { o.draw_indexed(cb, indices, instances, first_index, vertex_offset, first_instance); });
}
VKAPI_ATTR void VKAPI_CALL WDraw(VkCommandBuffer cb, uint32_t vertices, uint32_t instances, uint32_t first_vertex,
                                 uint32_t first_instance) {
  State& o = g_st;
  uint16_t cls = 0;
  quest_occ::SplitInfo sp;
  if (!Mine(cb) || !TakeMark(&cls, &sp)) return Fwd(&o.draw)(cb, vertices, instances, first_vertex, first_instance);
  cls |= quest_occ::kClsNonIndexed;
  if (instances != 1 || first_instance != 0) cls |= quest_occ::kClsRun;
  uint64_t args = quest_occ::Mix(0xD0u, vertices);
  args = quest_occ::Mix(args, instances);
  args = quest_occ::Mix(args, first_vertex);
  args = quest_occ::Mix(args, first_instance);
  Wrapped(cb, cls, sp, uint64_t(vertices) * instances, args,
          [&] { o.draw(cb, vertices, instances, first_vertex, first_instance); });
}
// A scope's end clears the mark (the A-full run issue of a scope end comes before it: NdAfLiveFlush): a draw of the
// next scope is counted only after the renderer marks its command.
VKAPI_ATTR void VKAPI_CALL WEndRendering(VkCommandBuffer cb) {
  State& o = g_st;
  if (Mine(cb)) {
    o.mk.Clear();
    ++o.scope;  // The next scope's draws carry the next ordinal
  }
  Fwd(&o.end_rendering)(cb);
}
VKAPI_ATTR void VKAPI_CALL WBeginQuery(VkCommandBuffer cb, VkQueryPool pool, uint32_t query,
                                       VkQueryControlFlags flags) {
  State& o = g_st;
  if (Mine(cb)) ++o.open;
  Fwd(&o.begin_query)(cb, pool, query, flags);
}
VKAPI_ATTR void VKAPI_CALL WEndQuery(VkCommandBuffer cb, VkQueryPool pool, uint32_t query) {
  State& o = g_st;
  if (Mine(cb) && o.open > 0) --o.open;
  Fwd(&o.end_query)(cb, pool, query);
}

template <typename P>
inline void SlotStore(P* slot, P value) {  // (also the forward pointers: release, read by Fwd)
  __atomic_store_n(slot, value, __ATOMIC_RELEASE);
}
// The disarm: the slot goes back to its value at the arm only while it still holds the census wrapper (a layer that
// rewrote it meanwhile keeps its own value).
template <typename P>
inline void SlotRestore(P* slot, P wrapper, P value) {
  P expected = wrapper;
  __atomic_compare_exchange_n(slot, &expected, value, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
}
}  // namespace occ

// Recorder thread, after BeginFrame and after the renderer's vkCmdResetQueryPool of `pool` (outside every scope).
// 0 = armed; else the refusal (1 no hooks, 2 cb is no recorded stereo frame, 3 async right eye, 4 host-gate split
// latched (its open-query accounting does not see these queries), 5 already armed, 6 no pool / cap, 7 depth / stencil
// STORE_OP_NONE stage R is on, 8 the R9 O-GM sample is configured (GoRight replays the sampled scope's tape twice with
// o.right, so a taped census query 2k + 1 would be begun twice without a reset)), 9 the renderer's PS one-shot refused
// the frame (no feature / pool, nd_stats on).
uint32_t OccArm(VkCommandBuffer cb, VkQueryPool pool, uint32_t cap_pairs, const OccCtlArm* ctl) {
  occ::State& o = occ::g_st;
  const quest_occ::PsNext<VkQueryPool> ps = occ::g_ps_next.Take();  // (taken whatever the outcome)
  const OccSlots& s = g_occ_slots;
  if (!s.draw_indexed || !s.draw || !s.end_rendering || !s.begin_query || !s.end_query) return 1;
  if (o.armed.load(std::memory_order_relaxed)) return 5;
  if (!pool || !cap_pairs) return 6;
  Recorder* r = Rec(cb);
  if (!r) return 2;
  if (r->async) return 3;
  if (HgLatched()) return 4;
  // Stage R (gta4_quest_ds_store_none 1; default 0): a taped query makes GdsRight call the replay 'unknown' (a write) -
  // a STORE_OP_NONE it would have chosen becomes STORE on the census frame. Refused, so no store op changes.
  if (g_gds_bits.load(std::memory_order_relaxed) & 0xFFu) return 7;
  if (g_nd_go_item.load(std::memory_order_relaxed) >= 0) return 8;
  if (*s.draw_indexed == &occ::WDrawIndexed || *s.draw == &occ::WDraw || *s.end_rendering == &occ::WEndRendering ||
      *s.begin_query == &occ::WBeginQuery || *s.end_query == &occ::WEndQuery)
    return 5;  // (a slot still holds a census wrapper: never forward to ourselves)
  if (ps.refuse || (ps.mode && !ps.census)) return 9;  // (a mode without its pool: refused too)
  const bool ps_on = ps.mode && ps.census;
  occ::SlotStore(&o.draw_indexed, *s.draw_indexed);
  occ::SlotStore(&o.draw, *s.draw);
  occ::SlotStore(&o.end_rendering, *s.end_rendering);
  occ::SlotStore(&o.begin_query, *s.begin_query);
  occ::SlotStore(&o.end_query, *s.end_query);
  o.cb = cb;
  o.thread = pthread_self();
  o.pool = ps_on ? ps.census : pool;  // The PS census pool (reset by the renderer, same 2k / 2k + 1 map)
  o.cap = cap_pairs;
  o.used = 0;
  o.mk = {};
  o.open = 0;
  o.draws.clear();
  o.draws.reserve(std::min<uint32_t>(cap_pairs, 8192));
  o.seen.clear();
  o.sc = {};
  o.scope = 0;
  // The controls (no pool: every picked draw's control is refused as kCrCap, counted) and the flags
  o.ctl_pool = ctl ? ctl->pool : VK_NULL_HANDLE;
  if (ps_on && o.ctl_pool) o.ctl_pool = ps.ctl;  // The controls in the PS control pool (none: refused, cap)
  o.ctl_cap = o.ctl_pool ? std::min<uint32_t>(ctl->cap, quest_occ::kCtlCapMax) : 0;
  o.ctl_bits = ctl ? ctl->bits : 0;
  o.flags = ctl && !ps_on ? ctl->flags : 0;  // (PRECISE is an occlusion-only flag)
  o.ps = ps_on ? ps.mode : 0;
  o.ps_cap = ps_on ? std::min(ps.cap, cap_pairs) : 0;
  o.gk = 0;
  o.ps_skip = o.ps_over = 0;
  o.ctl_used = 0;
  o.ctl.clear();
  if (o.ctl_bits) o.ctl.reserve(std::min<uint32_t>(o.ctl_cap, 1024));
  for (uint64_t& x : o.ctl_ref) x = 0;
  o.armed.store(true, std::memory_order_release);
  occ::SlotStore(s.draw_indexed, PFN_vkCmdDrawIndexed(&occ::WDrawIndexed));
  occ::SlotStore(s.draw, PFN_vkCmdDraw(&occ::WDraw));
  occ::SlotStore(s.end_rendering, PFN_vkCmdEndRendering(&occ::WEndRendering));
  occ::SlotStore(s.begin_query, PFN_vkCmdBeginQuery(&occ::WBeginQuery));
  occ::SlotStore(s.end_query, PFN_vkCmdEndQuery(&occ::WEndQuery));
  return 0;
}

// Recorder thread, per command of an armed frame: its class bits (quest_occ::kCls*: 0 = not G-buffer class).
void OccMark(VkCommandBuffer cb, uint16_t cls) {
  occ::State& o = occ::g_st;
  if (!occ::Mine(cb)) return;
  o.mk.Set(cls);
}
// quest/occ/occ_split_rec.inc OccSplitDraw; gta4_quest_occ_split: the split census' note of the marked command,
// recorded before its draw (RecordIndexedPrimitive after BindCommonDrawState). Only stored: nothing is recorded
// into the command buffer.
void OccSplitNote(VkCommandBuffer cb, const quest_occ::SplitInfo& sp) {
  occ::State& o = occ::g_st;
  if (!occ::Mine(cb)) return;
  o.mk.Note(sp);
}
// Recorder thread, the record loop's top of every command that is not a carrier: the previous command's mark is
// flagged stale (quest_occ::MarkState::LoopTop).
void OccLoopTop(VkCommandBuffer cb) {
  occ::State& o = occ::g_st;
  if (!occ::Mine(cb)) return;
  o.mk.LoopTop();
}
// Recorder thread, NdAfLiveIssue's start (begin) / end: the run's draws take the last member's mark, not stale.
void OccIssue(VkCommandBuffer cb, bool begin) {
  occ::State& o = occ::g_st;
  if (!occ::Mine(cb)) return;
  if (begin)
    o.mk.IssueBegin();
  else
    o.mk.IssueEnd();
}

// Recorder thread, the Present (outside every scope) or the frame's abort: the slots back, the frame's draws and
// counters (valid until the next OccArm). Returns the query pairs used (0 when it was not armed).
uint32_t OccDisarm(VkCommandBuffer cb, const quest_occ::Draw** draws, uint64_t* counts, uint32_t* window_bits) {
  occ::State& o = occ::g_st;
  if (!o.armed.load(std::memory_order_relaxed)) return 0;
  const OccSlots& s = g_occ_slots;
  occ::SlotRestore(s.draw_indexed, PFN_vkCmdDrawIndexed(&occ::WDrawIndexed), o.draw_indexed);
  occ::SlotRestore(s.draw, PFN_vkCmdDraw(&occ::WDraw), o.draw);
  occ::SlotRestore(s.end_rendering, PFN_vkCmdEndRendering(&occ::WEndRendering), o.end_rendering);
  occ::SlotRestore(s.begin_query, PFN_vkCmdBeginQuery(&occ::WBeginQuery), o.begin_query);
  occ::SlotRestore(s.end_query, PFN_vkCmdEndQuery(&occ::WEndQuery), o.end_query);
  o.armed.store(false, std::memory_order_release);
  if (window_bits) *window_bits = NdEyeWindowFrame(cb, nullptr);
  if (draws) *draws = o.draws.data();
  if (counts)
    for (uint32_t k = 0; k < quest_occ::kScCount; ++k) counts[k] = o.sc[k];
  return o.used;
}
// The next OccArm's PS one-shot (recorder thread, right before OccArm), and the disarmed frame's PS mode.
void OccPsNext(VkQueryPool census, VkQueryPool ctl, uint32_t mode, uint32_t cap, bool refuse) {
  quest_occ::PsNext<VkQueryPool>& n = occ::g_ps_next;
  n.census = census, n.ctl = ctl, n.mode = mode, n.cap = cap, n.refuse = refuse;
}
uint32_t OccPsTake(uint64_t* skip, uint64_t* over) {
  const occ::State& o = occ::g_st;
  if (skip) *skip = o.ps_skip;
  if (over) *over = o.ps_over;
  return o.ps;
}
// The disarmed frame's control records and refusals (valid until the next OccArm).
uint32_t OccCtlTake(const quest_occ::CtlRec** recs, uint64_t* refusals) {
  occ::State& o = occ::g_st;
  if (recs) *recs = o.ctl.data();
  if (refusals)
    for (uint32_t k = 0; k < quest_occ::kCrCount; ++k) refusals[k] = o.ctl_ref[k];
  return uint32_t(o.ctl.size());
}
