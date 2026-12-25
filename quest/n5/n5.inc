// N5 "native light": the frame side of steps 0-2
// - the role scan and the value-16 dry run, the step-0 census fields, S-EFT's oracle O-SEFT and its control, the log,
// the trip, the release. Included by graphics_system.cpp inside rex::graphics::gta4_native right after
// quest/n5/n5_cvars.inc (the cvars, N5State, the latch). Pure part: quest/n5/n5_plan.h.
//
// HOOKS (graphics_system.cpp; each one byte / pointer test while gta4_quest_n5 is 0 and no census runs):
//   * NfgLatch -> N5Latch (after N2Latch);
//   * PrepareFrameTextures: `if (n5_) N5PlanFrame` right after N2PlanFrame (the role scan, O-SEFT's sample);
//     `if (n5_dry_frame_) N5WalkEnd` after the prepare walk, before the working set is published;
//   * NfgPlanFrame: N5CeilIn (ceiling 131072 / 262144's inputs); NfgCensusPlan: N5CensusPlan; NfgCensusLog:
//     N5CensusText; NfgLatch: N5EmisCount (262144 refused with an empty list);
//   * RecordNativeFrame: `if (n5_) N5FrameStart` beside N2FrameStart; the record loop: O-SEFT's sample (n5_seft_sample_
//     == &queued_command: N5SeftAtDraw, the caller ends the scope, N5SeftSeed) and its B (n5_seft_v_: the first
//     command after the sample, outside any scope: N5SeftV); after the loop `if (n5_) N5EndFrame` beside N2EndFrame;
//     NfgFrameExit: N5FrameExit;
//   * GetOrCreateDrawPipelineCore: context.n5_seft (sun-family draws while n5_seft_); GetOrCreatePipeline: the EFT rule
//     (quest_n5::N5EarlyTests) and N5NoteSeftKey;
//   * (the worker) retain_assembled's pipelined branch: `if (n5_wk_on_) N5WorkerNote` (the plan's command list entry, a
//     pair's facts); the worker's Present: N5WorkerClose; SwapAssemblyFrame: N5WorkerSwap (the lists follow their
//     frames, the latch); ClearNativeFrameCommands: N5WorkerClear; N5PlanFrame takes use_assembled_counts;
//   * NfgFrameStart: the frame bracket timestamps while a work bit is latched; NfgOnSlotCompleted: N5OnFrameGpu;
//     CompleteNativeFrameSlot: `if (n5_) N5OnSlotCompleted`; NfgFrameEnd: N5Log; teardown: N5Release.
//
// LINE (logcat GTA4NFG, every ~5 s while gta4_quest_n5 is set, once more after it goes to 0):
//   n5 bits= (names) cvar= s= f= live[seft,em,l]= refused[..] seft_frames= seft_pipes= dry_frames= plans=
//   carrier=ok:,multi:,none: latched_frames= pairs_pf= segs_pf= segs_live_pf= lamps_native_pf= lamps_title_pf=
//   l_draws_pf= why[fam,vs6,cookie,clip,latch,state,views,stagemap,shared,c208,bankshort,g7,short,gt128,tile32,
//   unpaired,carrier,scope,decode,segcap,frame,raster]= hwhy[name:n,..] raster[name:n,..]
//   clip[none,equal,slab,high_ok,low,high,regs,unknown]= state[..]=
//   rec_checked= split_sc= g7=n:,min:,avg:,unsourced: [g7h=<5 ratio bins: <1.04,1.04-1.05,1.05-1.06,
//   1.06-1.07,>=1.07 (point pairs)> g7cone=<cone pairs reaching G7> g7x=en:<gta4_quest_n5_g7>,ok:,unread:,cone:,reg:,
//   hull:,ratio:,ins:<avg>/<min> (the pairs by what the ENFORCED rule decides - with en:0 what it would; the sourced
//   insphere) g7hb=<hulls built: N5HullOf cache misses, >] shared=unsourced tiles_pf=0 union_infl=0
//   list_us=0 plan_us=avg/max
//   walk_us= [plan_split=build:,scan:,cmds:,build_max: (us per plan: the command walk + pair verdicts / the scan;
//   compact entries scanned; the window's longest build, us) bank=ring:,mat:,host:,delta:,zero:,mz: (register reads by
//   source; mz = fell back to MaterializeView) latch=known:,unknown:,spared: (residue sources by footprint; pairs the
//   spatial latch spared)
//   fp=known:,unbounded:,unread: fam_split[ps4,ps5,ps6,ps9,other]= low[cone,point]= max_segs= (the live segment cap in
//   use, gta4_quest_n5_segs) clip_high=<cvar>,src:,why: (the high_ok rule in use - 0 strict,
//   1 the rule, the default; high_ok pairs made residue sources / refused why clip by the strict rule)
//   clip_k=<k>,tight:, loose:,unv:,bad:,flip:,hi2slab:,lo2slab:,lo2hi: (the point-lamp k snapshot; pairs by the k their
//   class used - tight on checked meshes, loose = clip_k >= 2, unv = a stream not checkable (k 2), bad = a stream out
//   of the domain (clip unknown); pairs whose class under the tight k differs from the class under 2, and the
//   transitions) + one-shot
//   "n5 lamp-mesh verdict= why= type= size= first= stride= gen= hash= verts= zero= vmin= vmax= umax= ubound= bad=" per
//   distinct checked stream (the first 8) [+ the same line per distinct lamp DRAW whose unit hull was built (N5HullOf,
//   the first 8): "... hull=ok|unv hwhy= prim= indexed= start= count= base= restart= ridx= index32=
//   ibgen= ibsize= prims= faces= uniq= fetched= closed= winding= insphere=" and, for the first 2 of them, the one-shot
//   dump "n5 lamp-mesh-dump id= part=hdr|vb|ib ..." (the VB from the first fetched record - vb_off= - and the drawn
//   index range, <= 8 KiB each, 256
//   bytes per line: quest/tools/n5/g7_hull.py --dump rebuilds the draw and recomputes the insphere)]
//   plan_p90= (us, the window's plans in 10 us bins)
//   wk=used:,off:,tmp:,rst:,part:,mis:,distrust:,chk:,chk_mis:,pairs:,redo:,pair_us:,wk_us: (plans from the worker's list /
//   walked by reason; self-check walks / mismatches; pairs the worker judged / left to the plan; its pair-facts time
//   and its estimated whole cost, us per plan; facts_mis = plans whose facts did not belong to their list:
//   walked again, run_validate FAILs)] (l[...,list_pf=,rec_try_pf=] = list packing attempts / re-record attempts per
//   frame, the multipliers of list_us / rec_us in run_validate's L cost)
//   em[runs_pf,members_pf,saved_pf]=0,0,0 oracle[seft:PASS/FAIL/CONTROL_OK/CONTROL_BLIND/INVALID,Ln,Rn;
//   l:-;em:-;sunn:-] or_samples= or_skips= neg= a_policy=- trips= gpu_ms=avg/max n=
//   + "n5 seft-sample f= eye= ps= px= diff= first= bbox= late= neg= verdict=" per compared eye (O-SEFT),
//     "n5 seft-skip f= reason=" when a sample is dropped, "n5 clip-low type= s= k= radius= w_centre= g_min= h_min=
//     viewport_z= fam= cmd=" for the first 8 clip-low pairs of the session.
// (em / sunn are 0 or "-": steps 7 / 8 are not built. L (quest/n5/n5_l.inc): live[..,l] = frames that drew a lamp chunk
// natively; tiles_pf / union_infl / list_us = the L lists' tiles set per list, the eye-union inflation and the packing
// cost (avg / max); oracle[...;l:...] = the O-N5 tally (n5_list.h N5LTally); a_policy=a with L latched;
// `shared=carrier`: L reads the per-draw shared words from the carrier's block; the trailing l[...] block: frames,
// chunks / lamps / title-at-the-head per frame, the share, the fallback counters, stamped / skipped / re-records.
// why[] = the plan + record-time verdict of every pair that is not in a chunk, ONE count per pair per frame
// (sum(why) == lamps_title_pf x frames; `latch` = a pair after a residue-capable pair of the frame, a real plan-time
// refusal); hwhy[] = lamps of chunks refused at the head / capped (planned native, drawn by the title); raster[] = the
// record-time raster refusals by field (viewport / ucp_carrier / ucp / smask / rgb / mark_sc / mark_smask);
// l[...depth_range=] = chunks drawn while the carrier's z = 0 does not land on depth 0 (diagnostic, the N5 draw has no
// depth test), sc_override= chunks drawn with their own scissor; split_sc= admitted neighbours split by a scissor
// change; one-shot lines "n5 l-raster first", "n5 l-carrier", "n5 l-scissor", "n5 l-split-sc".)
// (S0, D: gta4_quest_n5 bit 512, gta4_quest_n5_d its mode) N5WalkEnd plans D on every planned frame (n5_plan.h N5DFrameFactsOf /
// N5DClassify, the list v2 packed and never uploaded; nothing drawn); N5Log prints "n5d-plan ..." (N5DAcc::Text: frames,
// refusals, FAR / NEAR / LEFT per frame and by reason, NEAR p50 / p90 / max, unbounded before / after the cone bound,
// cov, union inflation, list bytes p50 / p99 / max, tile lengths, overflow / victims, O-N5 eligibility, planner cpu_us,
// the lazy-fetch admission) every window; gta4_quest_n5_dump N: "n5 lamp-dump f= kind=frame|pair ..." lines of every
// N-th D frame (at most one per 5 s; the pair lines 16 per frame after it; quest/tools/n5/n5d_sim);
// once (when the eye size is known): "n5d caps f= depthBounds=sup:,en: maxUniformBufferRange=
// minUniformBufferOffsetAlignment= rt= s0..s5=view:,mips:,mag:,min:,mip:,aniso:,surf: adm= rt_miss=".

// ------------------------------------------------------------------------------------------ constant banks ----
// VS / PS registers [first, first + count) of a draw as the GPU will read them (host floats): the worker-ring copy
// BindCommonDrawState binds (same test as nd_la.inc NdLaDropMark), else the guest bank it materializes (big endian).
// false: not available (the bank is short / partially uploaded: the bankshort refusal).
bool Gta4NativeGraphicsSystem::N5Registers(const NativeCommand& d, bool pixel, uint32_t first, uint32_t count,
                                           float* out) const {
  const NativeShader* shader = !d.pipeline_state ? nullptr
                               : pixel           ? d.pipeline_state->pixel_shader_resource
                                                 : d.pipeline_state->vertex_shader_resource;
  const size_t bank_size = pixel ? kPixelConstantsSize : kVertexConstantsSize;
  const size_t begin = size_t(first) * 16, end = size_t(first + count) * 16;
  if (!shader || end > bank_size) return false;
  if (REXCVAR_GET(gta4_native_partial_constant_upload) && end > NativeConstantUploadPrefix(shader, bank_size))
    return false;
  const uint32_t ring_offset = pixel ? d.worker_pixel_constants_offset : d.worker_vertex_constants_offset;
  if (d.worker_vertex_constants_offset && d.worker_pixel_constants_offset &&
      d.worker_ring_serial == recording_ring_serial_ && worker_ring_valid_.load(std::memory_order_acquire) &&
      worker_constant_ring_.buffer && worker_constant_ring_.mapping) {
    std::memcpy(out, worker_constant_ring_.mapping + ring_offset + begin, end - begin);
    if (n5_) ++n5_->c.bank_ring;
    return true;
  }
  if (!d.shader_state) return false;
  const auto& version = pixel ? d.shader_state->pixel_constants : d.shader_state->vertex_constants;
  if (!version) return false;
  // (session 0: plan_us) a version nothing has materialized yet is read word by word from its delta chain / lean host
  // copy (quest_n5::N5ReadBankWords: the values Materialize would build) instead of materializing a whole bank per lamp
  // (an allocation + a bank-size copy each - the dry run read 2..4 lamp banks per pair); only a chain it cannot resolve
  // falls back to MaterializeView as before
  if (!version->materialized) {
    const uint8_t src = quest_n5::N5ReadBankWords(version.get(), begin, end, out);
    if (n5_) ++n5_->c.bank[src];
    if (src != quest_n5::kN5BankFail) return true;
  } else if (n5_) {
    ++n5_->c.bank[quest_n5::kN5BankMat];
  }
  const std::vector<uint8_t>* bank = AuthoritativeConstantState::MaterializeView(version);
  if (!bank || bank->size() < end || (version->materialized_bytes && version->materialized_bytes < end)) return false;
  for (size_t w = 0; w < size_t(count) * 4; ++w) {
    uint32_t word;
    std::memcpy(&word, bank->data() + begin + w * 4, sizeof(word));
    out[w] = std::bit_cast<float>(__builtin_bswap32(word));
  }
  return true;
}

// ------------------------------------------------------------------------------------------- the role scan ----
namespace {
// (a template: NativeFixedFunctionState is a private member type of the renderer; the argument names it)
template <typename FixedState>
quest_n5::N5Fixed N5FixedOf(const FixedState& x) {
  quest_n5::N5Fixed f;
  f.stencil_enable = x.stencil_enable != 0;
  f.two_sided = x.two_sided_stencil != 0;
  f.func = x.stencil_function;
  f.ccw_func = x.ccw_stencil_function;
  f.pass = x.stencil_pass;
  f.fail = x.stencil_fail;
  f.zfail = x.stencil_depth_fail;
  f.ccw_pass = x.ccw_stencil_pass;
  f.ccw_fail = x.ccw_stencil_fail;
  f.ccw_zfail = x.ccw_stencil_depth_fail;
  f.ref = x.stencil_reference;
  f.mask = x.stencil_mask;
  f.wmask = x.stencil_write_mask;
  f.depth_enable = x.depth_enable != 0;
  f.depth_write = x.depth_write_enable != 0;
  f.depth_func = x.depth_function;
  f.cull = x.cull_mode;
  f.blend0 = x.blend_controls[0];
  f.alpha_test = x.alpha_test_enable != 0;
  f.a2c = x.alpha_to_mask_enable != 0;
  // geom: clip space, user clip planes, viewport, depth bias (when on) - equal across a pair (nd_la.inc's checks)
  uint64_t h = 1469598103934665603ull;
  const auto mix = [&h](uint64_t v) {
    h ^= v;
    h *= 1099511628211ull;
  };
  mix(x.negative_one_to_one_clip_space);
  mix(x.user_clip_plane_enable_mask);
  for (uint32_t v : x.viewport_bits) mix(v);
  mix(x.depth_bias_enable ? 1u : 0u);
  if (x.depth_bias_enable) {
    mix(x.depth_bias_bits);
    mix(x.slope_scaled_depth_bias_bits);
    mix(x.depth_clamp_enable);
  }
  f.geom = h;
  return f;
}
}  // namespace

// --------------------------------------------------------- the command list (built where it is produced) ----
// The plan's list (n5_plan.h N5IncFrame): with_clip (the dry run / L) the COMPACT list (N5CmdSink: lamp-role draws and
// carrier candidates with their command index, other runs folded into separators, markers dropped), the census (with_clip
// false) every command. Each pair (a mark directly followed by a contribution of its occurrence) carries its facts: the
// R2 1.2 state, the clip class (NdLaClipOfVs1 on the mark's VS registers when the pair's depth clamps differ; equal clamps
// -> kClipEqual) and the raw footprints of the two mesh balls (the spatial residue latch). The render worker builds the
// list of the frame it assembles (N5WorkerNote, retain_assembled); the recorder walks only as the fallback, for the
// census and for the self-check (N5WalkCmds) - the same builder and the same facts either way.
namespace {
// One command as the scan reads it (occ_next is decided by the next non-marker command: N5IncFrame).
template <typename Cmd>
quest_n5::N5Cmd N5CmdOf(const Cmd* c) {
  quest_n5::N5Cmd x;
  if (!c) return x;
  if (c->type == CommandType::kRenderPhaseMarker) {
    x.kind = quest_n5::N5Kind::kMarker;
  } else if (c->type == CommandType::kDrawPrimitive || c->type == CommandType::kDrawPrimitiveUp ||
             c->type == CommandType::kDrawIndexedPrimitive) {
    x.kind = quest_n5::N5Kind::kDraw;
    const auto* ps = c->pipeline_state.get();
    x.vs = ps && ps->vertex_shader_resource ? ps->vertex_shader_resource->hash : 0;
    x.ps = ps && ps->pixel_shader_resource ? ps->pixel_shader_resource->hash : 0;
    switch (c->lighting.role) {
      case LightPassRole::kLocalStencilSetup: x.role = quest_n5::N5Role::kMark; break;
      case LightPassRole::kLocalContribution: x.role = quest_n5::N5Role::kContrib; break;
      case LightPassRole::kGlobalContribution: x.role = quest_n5::N5Role::kGlobal; break;
      default: break;
    }
  }
  return x;
}
// The pair's occurrence (nd_la.inc NdLaDropMark): the mark's next non-marker command is a contribution of this light.
template <typename Cmd>
bool N5OccNext(const Cmd* mark, const Cmd* next) {
  return mark && next && IsSameLocalLightOccurrence(mark->lighting, next->lighting) &&
         next->lighting.stencil_setup_expected != 0;
}
// The position stream of a lamp draw as the GPU reads it (vertex location 0 = vs1 / vs3's input _4: the first
// declaration element whose usage maps to location 0, as BuildNativeVertexInput; its stream's offset / stride, the
// buffer's guest payload byte-swapped per word as CopyGuestWordsToHost / ConvertGuestVertexPayload do for FLOAT3 /
// FLOAT4), checked by quest_ndla::NdLaMeshCheckBE: every record in the point path's domain with its fp32 model's worst
// |u| <= kNdLaPointUBound. The verdict depends only on the immutable payload and the layout, so each thread (the
// worker, the recorder) caches it per buffer generation and layout (thread_local, 16 entries). Unverified (the caller
// keeps k = 2): a user-pointer draw, no declaration / shader input / element at location 0, a type other than FLOAT3 /
// FLOAT4, no buffer, a layout the check refuses. The first 8 distinct verdicts of the process are kept for the "n5
// lamp-mesh" lines (N5Log; the mesh's numbers - the device's dump of the unit mesh: verts, zero records, |v| range,
// worst |u|). ok also needs: the draw fetches only checked records (indexed: base + every index of the whole index
// buffer inside them, cached per index buffer generation; sequential: [start, start + count) inside them) - else
// unverified "range" (the recorder only logs an indexed draw that leaves its buffer; the GPU then reads past the
// payload); no other element of the stream that the payload conversion rewrites (any non-FLOAT32 type) overlapping the
// position's bytes - else unverified "overlap"; a draw type other than DrawPrimitive / DrawIndexedPrimitive - "draw".
enum : uint8_t { kN5MeshWhyUp = 7, kN5MeshWhyNoDecl, kN5MeshWhyNoElem, kN5MeshWhyType, kN5MeshWhyNoBuf, kN5MeshWhyInput,
                 kN5MeshWhyRange, kN5MeshWhyOverlap, kN5MeshWhyDraw, kN5MeshWhyCount };
constexpr const char* kN5MeshWhyNames[kN5MeshWhyCount] = {"-",      "misaligned", "norecord", "large",  "comps",
                                                          "domain", "bound",      "up",       "nodecl", "noelem",
                                                          "type",   "nobuf",      "input",    "range",  "overlap",
                                                          "draw"};
struct N5MeshKey {
  const void* res = nullptr;
  uint64_t gen = 0, hash = 0;
  uint32_t size = 0, first = 0, stride = 0, type = 0;
  bool operator==(const N5MeshKey&) const = default;
};
struct N5MeshLogTable {
  struct Entry {
    N5MeshKey key;
    quest_ndla::NdLaMeshStats stats;
    bool logged = false;
  };
  std::mutex mutex;
  std::array<Entry, 8> e{};
  uint32_t n = 0;
};
N5MeshLogTable& N5MeshLogs() {
  static N5MeshLogTable t;
  return t;
}
void N5MeshRemember(const N5MeshKey& k, const quest_ndla::NdLaMeshStats& st) {
  N5MeshLogTable& t = N5MeshLogs();
  std::lock_guard<std::mutex> lock(t.mutex);
  if (t.n >= t.e.size()) return;
  for (uint32_t i = 0; i < t.n; ++i)
    if (t.e[i].key == k) return;
  t.e[t.n].key = k;
  t.e[t.n].stats = st;
  ++t.n;
}
// (no buffer to key on: one log entry per reason and element type, per thread)
inline uint8_t N5MeshUnverified(uint8_t why, uint32_t type) {
  N5MeshKey k;
  k.gen = why;
  k.type = type;
  thread_local std::array<N5MeshKey, 8> seen{};
  thread_local uint32_t seen_n = 0;
  for (uint32_t i = 0; i < seen_n; ++i)
    if (seen[i] == k) return uint8_t(quest_ndla::kMeshUnverified);
  if (seen_n < seen.size()) {
    seen[seen_n++] = k;
    quest_ndla::NdLaMeshStats st;
    st.why = why;
    N5MeshRemember(k, st);
  }
  return uint8_t(quest_ndla::kMeshUnverified);
}
template <typename Cmd>
uint8_t N5MeshOf(const Cmd& c) {
  if (c.type == CommandType::kDrawPrimitiveUp) return N5MeshUnverified(kN5MeshWhyUp, 0);
  const bool indexed = c.type == CommandType::kDrawIndexedPrimitive;
  if (!indexed && c.type != CommandType::kDrawPrimitive) return N5MeshUnverified(kN5MeshWhyDraw, 0);
  const auto* ps = c.pipeline_state.get();
  if (!ps || !ps->vertex_shader_resource || !ps->vertex_declaration_resource) return N5MeshUnverified(kN5MeshWhyNoDecl, 0);
  const VertexElement* el = nullptr;
  for (const VertexElement& e : ps->vertex_declaration_resource->elements) {
    if (ConvertVertexUsageToLocation(e.usage, e.usage_index) == 0) {
      el = &e;
      break;
    }
  }
  if (!el) return N5MeshUnverified(kN5MeshWhyNoElem, 0);
  bool input = false;
  for (const auto& in : ps->vertex_shader_resource->vertex_inputs) {
    if (in.location == 0) {
      using NumericType = std::remove_cvref_t<decltype(in.numeric_type)>;
      input = in.numeric_type == NumericType::kFloat;
      break;
    }
  }
  if (!input) return N5MeshUnverified(kN5MeshWhyInput, el->type);
  const uint32_t comps = el->type == 0x2A23B9u ? 3u : el->type == 0x1A23A6u ? 4u : 0u;  // FLOAT3 / FLOAT4
  if (!comps) return N5MeshUnverified(kN5MeshWhyType, el->type);
  if (el->stream >= c.vertex_buffers.size()) return N5MeshUnverified(kN5MeshWhyNoBuf, el->type);
  const auto* res = c.vertex_buffers[el->stream].get();
  if (!res) return N5MeshUnverified(kN5MeshWhyNoBuf, el->type);
  const auto& st = ps->vertex_streams[el->stream];
  // the bytes the GPU reads at location 0 are the word-swapped payload only where no element the conversion rewrites
  // (16-bit, DEC3N, colour: every non-FLOAT32 type, at most 8 bytes) overlaps them in any record
  for (const VertexElement& e : ps->vertex_declaration_resource->elements) {
    if (&e == el || e.stream != el->stream) continue;
    const bool f32 = e.type == 0x2C83A4u || e.type == 0x2C23A5u || e.type == 0x2A23B9u || e.type == 0x1A23A6u;
    if (!f32 && quest_ndla::NdLaElementOverlaps(el->offset, comps * 4, e.offset, 8, st.stride))
      return N5MeshUnverified(kN5MeshWhyOverlap, el->type);
  }
  N5MeshKey k;
  k.res = res;
  k.gen = res->generation;
  k.hash = res->content_hash;
  k.size = uint32_t(std::min<size_t>(res->payload.size(), UINT32_MAX));
  k.first = st.offset + el->offset;
  k.stride = st.stride;
  k.type = el->type;
  struct Slot {
    N5MeshKey key;
    uint8_t verdict = 0;
    uint32_t verts = 0;
  };
  thread_local std::array<Slot, 16> cache{};
  thread_local uint32_t next = 0;
  const Slot* hit = nullptr;
  for (const Slot& x : cache)
    if (x.key.res && x.key == k) {
      hit = &x;
      break;
    }
  if (!hit) {
    const quest_ndla::NdLaMeshStats stats = quest_ndla::NdLaMeshCheckBE(
        res->payload.data(), res->payload.size(), size_t(st.offset) + el->offset, st.stride, comps);
    cache[next].key = k;
    cache[next].verdict = stats.verdict;
    cache[next].verts = stats.verts;
    hit = &cache[next];
    next = (next + 1) % cache.size();
    N5MeshRemember(k, stats);
  }
  if (hit->verdict != quest_ndla::kMeshOk) return hit->verdict;
  // the draw fetches only the checked records (records 0 .. verts - 1 from the stream's first)
  const uint32_t records = hit->verts;
  if (!indexed) {
    if (c.bytes.size() < sizeof(DrawPrimitiveCommand)) return N5MeshUnverified(kN5MeshWhyRange, el->type);
    DrawPrimitiveCommand d{};
    std::memcpy(&d, c.bytes.data(), sizeof(d));
    return quest_ndla::NdLaSequentialInRecords(d.start_vertex, d.vertex_count, records)
               ? uint8_t(quest_ndla::kMeshOk)
               : N5MeshUnverified(kN5MeshWhyRange, el->type);
  }
  const auto* ib = c.index_buffer.get();
  if (!ib || c.bytes.size() < sizeof(DrawIndexedPrimitiveCommand)) return N5MeshUnverified(kN5MeshWhyRange, el->type);
  DrawIndexedPrimitiveCommand d{};
  std::memcpy(&d, c.bytes.data(), sizeof(d));
  const bool index32 = (ib->flags & kIndex32Flag) != 0;
  struct IbSlot {
    const void* res = nullptr;
    uint64_t gen = 0;
    size_t size = 0;
    bool index32 = false, ok = false;
    uint32_t lo = 0, hi = 0;
  };
  thread_local std::array<IbSlot, 16> ibs{};
  thread_local uint32_t ib_next = 0;
  const IbSlot* r = nullptr;
  for (const IbSlot& x : ibs)
    if (x.res == ib && x.gen == ib->generation && x.size == ib->payload.size() && x.index32 == index32) {
      r = &x;
      break;
    }
  if (!r) {
    IbSlot& n = ibs[ib_next];
    ib_next = (ib_next + 1) % ibs.size();
    n.res = ib;
    n.gen = ib->generation;
    n.size = ib->payload.size();
    n.index32 = index32;
    n.ok = n.size <= (size_t(1) << 20) && quest_ndla::NdLaIndexRangeBE(ib->payload.data(), n.size, index32,
                                                                         xenos::kVertexIndexMask, n.lo, n.hi);
    r = &n;
  }
  return r->ok && quest_ndla::NdLaIndexedInRecords(d.base_vertex, r->lo, r->hi, records)
             ? uint8_t(quest_ndla::kMeshOk)
             : N5MeshUnverified(kN5MeshWhyRange, el->type);
}

// The unit hull of a lamp draw (G7's insphere, sourced on the device): the draw's position stream found as N5MeshOf
// finds it (the same element / input / type / buffer / overlap rules), the index buffer and the draw's own parameters
// (primitive type, start / count, base, primitive restart as the recorder enables it), then
// quest/deferred/nd_la_clip.h NdLaHullBE. Cached per thread (16 entries) by the whole key - the buffers' generations
// and the draw parameters - so a hit is one key compare; the first 8 distinct keys of the process are kept for the
// "n5 lamp-mesh ... hull=" lines and the first 2 with a buffer for the one-shot dump. Unverified (insphere 0: the
// enforced G7 refuses): a lookup failure (lwhy: kN5MeshWhyNames) or NdLaHullBE's why. Not modelled: the recorder's
// indexed_merge_count_override_ (a merged index count) - lamp marks alternate with their contributions, so no merge
// spans them.
struct N5HullRef {
  uint8_t verdict = quest_ndla::kMeshUnverified;
  uint8_t lwhy = 0;  // the lookup's reason (kN5MeshWhyNames; 0: the lookup found the stream)
  bool built = false;  // this call built the hull (a cache miss: the n5 line's g7hb=)
  double insphere = 0.0;
  std::shared_ptr<const quest_ndla::NdLaHull> hull;
};
struct N5HullKey {
  const void* res = nullptr;
  const void* ib = nullptr;
  uint64_t gen = 0, hash = 0, ib_gen = 0;
  uint32_t size = 0, first = 0, stride = 0, type = 0, ib_size = 0;
  uint32_t prim = 0, start = 0, count = 0, ridx = 0;
  int32_t base = 0;
  uint8_t indexed = 0, index32 = 0, restart = 0, lwhy = 0;
  bool operator==(const N5HullKey&) const = default;
};
struct N5HullLogTable {
  struct Entry {
    N5HullKey key;
    quest_ndla::NdLaMeshStats vb;  // the vertex-buffer check of the same stream (the line's VB fields)
    quest_ndla::NdLaHull hull;     // (tri cleared)
    uint32_t comps = 0;
    std::vector<uint8_t> vb_dump, ib_dump;  // (the first 2 entries with a buffer)
    size_t vb_off = 0;                      // the VB byte the dump starts at
    bool dump = false, logged = false;
  };
  std::mutex mutex;
  std::array<Entry, 8> e{};
  uint32_t n = 0, dumps = 0;
};
N5HullLogTable& N5HullLogs() {
  static N5HullLogTable t;
  return t;
}
inline constexpr size_t kN5HullDumpMax = 8192;
void N5HullRemember(const N5HullKey& k, const quest_ndla::NdLaHull& h, uint32_t comps, const std::vector<uint8_t>* vb,
                    const std::vector<uint8_t>* ibp) {
  N5HullLogTable& t = N5HullLogs();
  std::lock_guard<std::mutex> lock(t.mutex);
  if (t.n >= t.e.size()) return;
  for (uint32_t i = 0; i < t.n; ++i)
    if (t.e[i].key == k) return;
  N5HullLogTable::Entry& e = t.e[t.n++];
  e.key = k;
  e.hull = h;
  e.hull.tri.clear();
  e.comps = comps;
  if (vb && comps) e.vb = quest_ndla::NdLaMeshCheckBE(vb->data(), vb->size(), k.first, k.stride, comps);
  if (vb && t.dumps < 2) {
    ++t.dumps;
    e.dump = true;
    // from the first fetched record (the hull's rec_lo; byte 0 when nothing was fetched), so a draw in a shared VB
    // past 8 KiB is still rebuildable: vb_off= on the hdr line
    const size_t lo = h.rec_hi >= h.rec_lo && h.fetched ? size_t(k.first) + size_t(h.rec_lo) * k.stride : 0;
    e.vb_off = lo < vb->size() ? lo : 0;
    e.vb_dump.assign(vb->begin() + e.vb_off,
                     vb->begin() + e.vb_off + std::min(vb->size() - e.vb_off, kN5HullDumpMax));
    if (ibp && k.indexed) {
      const size_t es = k.index32 ? 4 : 2, b = size_t(k.start) * es, n = size_t(k.count) * es;
      if (b < ibp->size())
        e.ib_dump.assign(ibp->begin() + b, ibp->begin() + b + std::min({n, ibp->size() - b, kN5HullDumpMax}));
    }
  }
}
template <typename Cmd>
N5HullRef N5HullOf(const Cmd& c) {
  N5HullRef out;
  N5HullKey k;
  const auto lookup_fail = [&](uint8_t why, uint32_t type) {
    out.lwhy = why;
    k.lwhy = why;
    k.type = type;
    thread_local std::array<N5HullKey, 8> seen{};
    thread_local uint32_t seen_n = 0;
    for (uint32_t i = 0; i < seen_n; ++i)
      if (seen[i] == k) return out;
    if (seen_n < seen.size()) {
      seen[seen_n++] = k;
      quest_ndla::NdLaHull h;
      N5HullRemember(k, h, 0, nullptr, nullptr);
    }
    return out;
  };
  if (c.type == CommandType::kDrawPrimitiveUp) return lookup_fail(kN5MeshWhyUp, 0);
  const bool indexed = c.type == CommandType::kDrawIndexedPrimitive;
  if (!indexed && c.type != CommandType::kDrawPrimitive) return lookup_fail(kN5MeshWhyDraw, 0);
  const auto* ps = c.pipeline_state.get();
  if (!ps || !ps->vertex_shader_resource || !ps->vertex_declaration_resource) return lookup_fail(kN5MeshWhyNoDecl, 0);
  const VertexElement* el = nullptr;
  for (const VertexElement& e : ps->vertex_declaration_resource->elements) {
    if (ConvertVertexUsageToLocation(e.usage, e.usage_index) == 0) {
      el = &e;
      break;
    }
  }
  if (!el) return lookup_fail(kN5MeshWhyNoElem, 0);
  bool input = false;
  for (const auto& in : ps->vertex_shader_resource->vertex_inputs) {
    if (in.location == 0) {
      using NumericType = std::remove_cvref_t<decltype(in.numeric_type)>;
      input = in.numeric_type == NumericType::kFloat;
      break;
    }
  }
  if (!input) return lookup_fail(kN5MeshWhyInput, el->type);
  const uint32_t comps = el->type == 0x2A23B9u ? 3u : el->type == 0x1A23A6u ? 4u : 0u;  // FLOAT3 / FLOAT4
  if (!comps) return lookup_fail(kN5MeshWhyType, el->type);
  if (el->stream >= c.vertex_buffers.size()) return lookup_fail(kN5MeshWhyNoBuf, el->type);
  const auto* res = c.vertex_buffers[el->stream].get();
  if (!res) return lookup_fail(kN5MeshWhyNoBuf, el->type);
  const auto& st = ps->vertex_streams[el->stream];
  for (const VertexElement& e : ps->vertex_declaration_resource->elements) {
    if (&e == el || e.stream != el->stream) continue;
    const bool f32 = e.type == 0x2C83A4u || e.type == 0x2C23A5u || e.type == 0x2A23B9u || e.type == 0x1A23A6u;
    if (!f32 && quest_ndla::NdLaElementOverlaps(el->offset, comps * 4, e.offset, 8, st.stride))
      return lookup_fail(kN5MeshWhyOverlap, el->type);
  }
  const auto* ib = indexed ? c.index_buffer.get() : nullptr;
  if (indexed) {
    if (!ib || c.bytes.size() < sizeof(DrawIndexedPrimitiveCommand)) return lookup_fail(kN5MeshWhyRange, el->type);
    DrawIndexedPrimitiveCommand d{};
    std::memcpy(&d, c.bytes.data(), sizeof(d));
    k.prim = d.primitive_type;
    k.start = d.start_index;
    k.count = d.index_count;
    k.base = d.base_vertex;
    k.restart = d.primitive_restart_enabled != 0;
    k.ridx = d.primitive_restart_index;
    k.index32 = (ib->flags & kIndex32Flag) != 0;
    k.ib = ib;
    k.ib_gen = ib->generation;
    k.ib_size = uint32_t(std::min<size_t>(ib->payload.size(), UINT32_MAX));
  } else {
    if (c.bytes.size() < sizeof(DrawPrimitiveCommand)) return lookup_fail(kN5MeshWhyRange, el->type);
    DrawPrimitiveCommand d{};
    std::memcpy(&d, c.bytes.data(), sizeof(d));
    k.prim = d.primitive_type;
    k.start = d.start_vertex;
    k.count = d.vertex_count;
  }
  k.indexed = indexed;
  k.res = res;
  k.gen = res->generation;
  k.hash = res->content_hash;
  k.size = uint32_t(std::min<size_t>(res->payload.size(), UINT32_MAX));
  k.first = st.offset + el->offset;
  k.stride = st.stride;
  k.type = el->type;
  struct Slot {
    N5HullKey key;
    N5HullRef ref;
  };
  thread_local std::array<Slot, 16> cache{};
  thread_local uint32_t next = 0;
  for (const Slot& x : cache)
    if (x.key.res && x.key == k) return x.ref;
  auto h = std::make_shared<quest_ndla::NdLaHull>(quest_ndla::NdLaHullBE(
      res->payload.data(), res->payload.size(), size_t(st.offset) + el->offset, st.stride, comps,
      ib ? ib->payload.data() : nullptr, ib ? ib->payload.size() : 0, k.index32 != 0, xenos::kVertexIndexMask,
      indexed, k.base, k.start, k.count, k.prim, k.restart != 0, k.ridx));
  out.verdict = h->verdict;
  out.insphere = h->verdict == quest_ndla::kMeshOk ? h->insphere : 0.0;
  N5HullRemember(k, *h, comps, &res->payload, ib ? &ib->payload : nullptr);
  if (h->verdict == quest_ndla::kMeshOk) out.hull = std::move(h);
  cache[next].key = k;
  cache[next].ref = out;
  next = (next + 1) % cache.size();
  out.built = true;
  return out;
}

// The facts of one pair (the walk's pair verdict). read(cmd, pixel, first, count, out): 1 read, 0 not available
// (N5Registers' false: a short / partially uploaded bank), -1 not readable on this thread (the worker: the plan
// recomputes the pair with N5Registers - facts.redo).
// src_seen: a residue source earlier in the frame (N5IncFrame) - the footprint is computed only where the plan reads it
// (src_seen or this pair a source itself), as the walk did.
// point_k: the frame's snapshot of gta4_quest_n5_clip_k (N5IncFrame::point_k; quest_n5::N5PairPointK).
template <typename Cmd, typename ReadFn>
quest_n5::N5PairFacts N5FactsOf(const Cmd& mark_cmd, const Cmd& con_cmd, const quest_n5::N5Cmd& mk,
                                const quest_n5::N5Cmd& co, bool with_clip, bool src_seen, double point_k, ReadFn&& read) {
  quest_n5::N5PairFacts f;
  const auto& m = mark_cmd.fixed_function_state;
  const auto& x = con_cmd.fixed_function_state;
  const quest_n5::N5Fixed mf = N5FixedOf(m);
  f.state = quest_n5::N5PairState(mf, N5FixedOf(x));
  if (!with_clip) return f;
  f.geom = mf.geom;
  // the mark's VS c8..c11 / c208..c215 (vs1 -> vs3 pairs only), read lazily as the walk did: only when the depth
  // clamps differ (the clip class) or the footprint will be read (src_seen, or a state-residue source - with equal
  // clamps the clip is kClipEqual, never a residue); else the result is the same without the bank reads
  const bool vs13 = mk.vs == quest_nfg::kNfgVs1 && co.vs == quest_nfg::kNfgVs3;
  const bool need_regs = m.depth_clamp_enable != x.depth_clamp_enable || src_seen || quest_n5::N5StateResidue(f.state);
  float m8[16], m208[32];
  int mr = 0;
  if (vs13 && need_regs) {
    mr = read(mark_cmd, false, 8, 4, m8);
    if (mr > 0) mr = read(mark_cmd, false, 208, 8, m208);
  }
  if (mr < 0) {
    f.redo = true;
    return f;
  }
  // the point path's k: tight only when both position streams were checked (N5MeshOf), 2 when either could not be, a
  // stream out of the domain -> unknown (no bound holds); >= 2 = the control (today's rule: the mesh check only feeds
  // the diagnostic class clip_alt)
  NdLaClip clip{};
  double k_use = quest_ndla::kNdLaPointKLegacy, k_alt = 0.0;
  uint8_t kmode = quest_n5::kN5KNone;
  if (mr > 0) {
    const bool point = !(m208[0] == 2.0f || m208[0] == 4.0f);
    if (point) {
      const uint8_t mm = N5MeshOf(mark_cmd), cm = N5MeshOf(con_cmd);
      k_use = quest_n5::N5PairPointK(point_k, mm, cm, kmode);
      if (kmode == quest_n5::kN5KTight) k_alt = quest_ndla::kNdLaPointKLegacy;
      if (kmode == quest_n5::kN5KLoose && mm == quest_ndla::kMeshOk && cm == quest_ndla::kMeshOk)
        k_alt = quest_ndla::kNdLaPointKTight;
    }
    clip = NdLaClipOfVs1(m8, m208, k_use);
  }
  f.kmode = kmode;  // (also on equal-clamp pairs: the footprint below uses the same k)
  // the clip class (as before: NdLaClipOfVs1 on the mark's VS registers when the depth clamps differ)
  if (m.depth_clamp_enable == x.depth_clamp_enable) {
    f.clip = quest_n5::kClipEqual;
    f.clip_alt = f.clip;
  } else if (!clip.ok || kmode == quest_n5::kN5KBad) {
    f.clip = quest_n5::kClipUnknown;
    f.clip_alt = f.clip;
  } else {
    // (the low side: z_ndc < 0, the far plane under reverse Z; nd_la's register-equality check is not repeated: the
    // contribution's VS c208.. are read at record time for G7; the class: quest_n5::N5ClipClassOf)
    const float min_depth = std::bit_cast<float>(m.viewport_bits[4]);
    const float max_depth = std::bit_cast<float>(m.viewport_bits[5]);
    f.clip = quest_n5::N5ClipClassOf(clip, min_depth, max_depth);
    f.clip_alt = k_alt > 0.0 ? quest_n5::N5ClipClassOf(NdLaClipOfVs1(m8, m208, k_alt), min_depth, max_depth) : f.clip;
    if (f.clip == quest_n5::kClipLow) {
      // split by the mesh kind (the cone types 2 / 4 take NdLaClipOfVs1's |u| bound) and kept for the first "n5
      // clip-low" lines of the session (a picture rule either way: no admission change here)
      f.cone = clip.type == 2.0f || clip.type == 4.0f;
      f.diag.type = clip.type;
      f.diag.min_depth = min_depth;
      f.diag.max_depth = max_depth;
      f.diag.s = clip.s;
      f.diag.k = clip.k;
      f.diag.radius = clip.radius;
      f.diag.w_centre = clip.w_centre;
      f.diag.g_min = clip.g_min;
      f.diag.g_slack = clip.g_slack;
      f.diag.h_min = clip.h_min;
      f.diag.h_slack = clip.h_slack;
    }
  }
  // the footprint: the mark's mesh ball (vs1: P = c209 + s u, NdLaClipOfVs1's radius) and the contribution's (vs3: the
  // same mesh from the same registers, its c213.. shifted by one - nd_la.inc's register check), raw (the plan shifts
  // them for the right eye: N5ApplyFacts)
  // N5ClipResidue's default = the strict rule (high_ok a source): the superset of what either value of
  // gta4_quest_n5_clip_high reads, so the worker's facts never depend on the cvar
  const bool source = quest_n5::N5StateResidue(f.state) || quest_n5::N5ClipResidue(f.clip);
  if (!(src_seen || source)) return f;
  if (kmode == quest_n5::kN5KBad) {
    // a lamp stream out of the domain: no ball bounds its mesh (not even k = 2's)
    f.fp = quest_n5::kN5FpUnbounded;
    return f;
  }
  if (clip.ok) {
    float c8[16], c208[36], c208s[32];
    int cr = read(con_cmd, false, 8, 4, c8);
    if (cr > 0) cr = read(con_cmd, false, 208, 9, c208);
    if (cr < 0) {
      f.redo = true;
      return f;
    }
    if (cr > 0) {
      // vs3's registers as vs1's: 208..212 the same, vs1 213 / 214 / 215 = vs3 214 / 215 / 216
      std::memcpy(c208s, c208, 5 * 16);
      std::memcpy(c208s + 20, c208 + 24, 3 * 16);
      const NdLaClip cclip = NdLaClipOfVs1(c8, c208s, k_use);
      const double mc[3] = {m208[4], m208[5], m208[6]}, cc[3] = {c208s[4], c208s[5], c208s[6]};
      f.fp = cclip.ok && quest_n5::N5NdcBallRaw(m8, mc, clip.radius, f.m) &&
                     quest_n5::N5NdcBallRaw(c8, cc, cclip.radius, f.c)
                 ? quest_n5::kN5FpKnown
                 : quest_n5::kN5FpUnbounded;
    }
  }
  return f;
}
// The render worker's list of the frame it assembles (latched at the swap) and the list of the frame handed to the
// recorder (swapped at SwapAssemblyFrame while the recorder is idle, as nd_cmd_lite's records).
struct N5WkFrame {
  quest_n5::N5IncFrame b;
  bool on = false, closed = false;
  uint32_t plan_frame = UINT32_MAX;  // (the recorder's first plan of this frame: a restart walks)
  uint64_t pairs = 0, redo = 0, pair_ns = 0, cmd_ns = 0, cmd_timed = 0;
  void Clear() {
    b.Reset(true);
    on = closed = false;
    plan_frame = UINT32_MAX;
    pairs = redo = pair_ns = cmd_ns = cmd_timed = 0;
  }
};
N5WkFrame g_n5_wk_asm, g_n5_wk_frm;
// the plan's fallback reasons (N5State::Counters::wk_fb)
enum N5WkFb : uint8_t { kN5WkOff = 0, kN5WkTmp, kN5WkRst, kN5WkPart, kN5WkMis, kN5WkDistrust, kN5WkFbCount };
constexpr const char* kN5WkFbNames[kN5WkFbCount] = {"off", "tmp", "rst", "part", "mis", "distrust"};
}  // namespace

// Registers [first, first + count) of a draw on the render worker (N5WorkerNote): the same words N5Registers reads on
// the recorder - the worker ring is a byte-swapped copy of the version's materialized bank (WriteWorkerRingConstants),
// so the materialized bank itself, with N5Registers' availability rules (the bank size, the partial upload prefix, the
// materialized size). A version not materialized yet: its delta chain (quest_n5::N5ReadBankWords); a chain it cannot
// resolve: -1 (the plan recomputes the pair with N5Registers).
int Gta4NativeGraphicsSystem::N5WkRegisters(const NativeCommand& d, bool pixel, uint32_t first, uint32_t count,
                                            float* out) const {
  const NativeShader* shader = !d.pipeline_state ? nullptr
                               : pixel           ? d.pipeline_state->pixel_shader_resource
                                                 : d.pipeline_state->vertex_shader_resource;
  const size_t bank_size = pixel ? kPixelConstantsSize : kVertexConstantsSize;
  const size_t begin = size_t(first) * 16, end = size_t(first + count) * 16;
  if (!shader || end > bank_size) return 0;
  if (REXCVAR_GET(gta4_native_partial_constant_upload) && end > NativeConstantUploadPrefix(shader, bank_size))
    return 0;
  if (!d.shader_state) return 0;
  const auto& version = pixel ? d.shader_state->pixel_constants : d.shader_state->vertex_constants;
  if (!version) return 0;
  if (const auto& bank = version->materialized) {
    if (bank->size() < end || (version->materialized_bytes && version->materialized_bytes < end)) return 0;
    for (size_t w = 0; w < size_t(count) * 4; ++w) {
      uint32_t word;
      std::memcpy(&word, bank->data() + begin + w * 4, sizeof(word));
      out[w] = std::bit_cast<float>(__builtin_bswap32(word));
    }
    return 1;
  }
  return quest_n5::N5ReadBankWords(version.get(), begin, end, out) != quest_n5::kN5BankFail ? 1 : -1;
}

// retain_assembled, pipelined branch (worker; n5_wk_on_): the command's list entry, a pair's facts when it completes
// one (the mark retained just before it, the command's lines in cache). Every 64th command is timed (wk_us).
void Gta4NativeGraphicsSystem::N5WorkerNote(const NativeCommand& c) {
  N5WkFrame& f = g_n5_wk_asm;
  const bool timed = (f.b.n & 63u) == 0;
  const uint64_t t0 = timed ? NdNowNs() : 0;
  const auto occ = [](const void* a, const void* b) {
    return N5OccNext(static_cast<const NativeCommand*>(a), static_cast<const NativeCommand*>(b));
  };
  const auto facts = [this](const void* a, const void* b, const quest_n5::N5Cmd& mk, const quest_n5::N5Cmd& co,
                             bool src_seen) {
    const uint64_t p0 = NdNowNs();
    quest_n5::N5PairFacts r = N5FactsOf(
        *static_cast<const NativeCommand*>(a), *static_cast<const NativeCommand*>(b), mk, co, true, src_seen,
        g_n5_wk_asm.b.point_k, [this](const NativeCommand& d, bool pixel, uint32_t first, uint32_t count, float* out) {
          return N5WkRegisters(d, pixel, first, count, out);
        });
    g_n5_wk_asm.pair_ns += NdNowNs() - p0;
    ++g_n5_wk_asm.pairs;
    if (r.redo) ++g_n5_wk_asm.redo;
    return r;
  };
  // the common case (a command that only extends the separator before it: no marker, no lamp role, no carrier
  // candidate, no mark waiting) without building its entry; else Add
  bool folded = false;
  if (c.type != CommandType::kRenderPhaseMarker) {
    const bool draw = c.type == CommandType::kDrawPrimitive || c.type == CommandType::kDrawPrimitiveUp ||
                      c.type == CommandType::kDrawIndexedPrimitive;
    const LightPassRole role = c.lighting.role;
    if (!draw || (role != LightPassRole::kLocalStencilSetup && role != LightPassRole::kLocalContribution &&
                  role != LightPassRole::kGlobalContribution)) {
      bool carrier = false;
      if (draw && c.pipeline_state) {
        const auto* vsr = c.pipeline_state->vertex_shader_resource;
        const auto* psr = c.pipeline_state->pixel_shader_resource;
        carrier = vsr && psr && vsr->hash == kNdGmVs0 && quest_n5::N5SeftFamily(psr->hash);
      }
      folded = !carrier && f.b.AddFolded(draw);
    }
  }
  if (!folded) f.b.Add(N5CmdOf(&c), &c, occ, facts);
  if (timed) {
    f.cmd_ns += NdNowNs() - t0;
    ++f.cmd_timed;
  }
}

// The worker's Present, before the hand-over: the assembly is complete (a mark still waiting has no next command).
void Gta4NativeGraphicsSystem::N5WorkerClose() {
  N5WkFrame& f = g_n5_wk_asm;
  if (!f.on) return;
  f.b.Close();
  f.closed = true;
}

// SwapAssemblyFrame (worker, the recorder idle), after the frames swapped: the lists follow their frames. A new, empty
// assembly latches when the plan reads a list (n5_wk_want_: N5Latch's bits have the dry run or L) and gta4_quest_n5_wk
// is on.
void Gta4NativeGraphicsSystem::N5WorkerSwap(bool assembly_empty) {
  bool latch = false;
  if (assembly_empty) {
    // the plan's latched state, not the raw cvar: no list nobody reads (L failed, n5_ not created, refused)
    latch = n5_wk_want_.load(std::memory_order_relaxed) && REXCVAR_GET(gta4_quest_n5_wk) != 0;
  }
  if (latch || g_n5_wk_asm.on || g_n5_wk_frm.on) [[unlikely]] {
    std::swap(g_n5_wk_asm, g_n5_wk_frm);
    if (assembly_empty) {
      g_n5_wk_asm.Clear();
      g_n5_wk_asm.on = latch;
      // the frame's point-lamp k, read once for the whole assembly (the recorder's walk of this frame reuses it)
      if (latch) g_n5_wk_asm.b.point_k = quest_n5::N5PointKOf(REXCVAR_GET(gta4_quest_n5_clip_k));
      if (latch && g_n5_wk_asm.b.cmds.capacity() < 512) [[unlikely]] {
        g_n5_wk_asm.b.cmds.reserve(512);
        g_n5_wk_asm.b.ptrs.reserve(512);
        g_n5_wk_asm.b.facts.reserve(256);
      }
    }
  }
  n5_wk_on_ = g_n5_wk_asm.on;
}

// ClearNativeFrameCommands: the frame's list goes with it.
void Gta4NativeGraphicsSystem::N5WorkerClear() {
  if (g_n5_wk_frm.on || !g_n5_wk_frm.b.cmds.empty()) [[unlikely]] g_n5_wk_frm.Clear();
}

// The recorder's walk over the frame's array into the same builder (the fallback, the census, the self-check): it
// prefetches the 3 command lines it reads kN5WalkPrefetch commands ahead and the pipeline snapshot half of it ahead.
// out.point_k: the frame's point-lamp k snapshot, set by the caller (Reset keeps it): the cvar for a fresh walk, the
// list's own for the self-check / a re-walk of the same frame.
void Gta4NativeGraphicsSystem::N5WalkCmds(const std::vector<NativeCommand*>& commands, quest_n5::N5IncFrame& out,
                                          bool with_clip) {
  out.Reset(with_clip);
  const double point_k = out.point_k;
  const auto occ = [](const void* a, const void* b) {
    return N5OccNext(static_cast<const NativeCommand*>(a), static_cast<const NativeCommand*>(b));
  };
  const auto facts = [this, with_clip, point_k](const void* a, const void* b, const quest_n5::N5Cmd& mk,
                                                const quest_n5::N5Cmd& co, bool src_seen) {
    return N5FactsOf(*static_cast<const NativeCommand*>(a), *static_cast<const NativeCommand*>(b), mk, co, with_clip,
                     src_seen, point_k,
                     [this](const NativeCommand& d, bool pixel, uint32_t first, uint32_t count, float* o) {
                       return N5Registers(d, pixel, first, count, o) ? 1 : 0;
                     });
  };
  const size_t n = commands.size();
  for (size_t i = 0; i < n; ++i) {
    if (i + quest_n5::kN5WalkPrefetch < n) {
      if (const NativeCommand* f = View(commands, i + quest_n5::kN5WalkPrefetch)) {
        quest_n5::N5Prefetch(&f->type);
        quest_n5::N5Prefetch(&f->pipeline_state);
        quest_n5::N5Prefetch(&f->lighting);
      }
    }
    if (i + quest_n5::kN5WalkPrefetch / 2 < n) {
      const NativeCommand* f = View(commands, i + quest_n5::kN5WalkPrefetch / 2);
      if (f && f->pipeline_state) quest_n5::N5Prefetch(f->pipeline_state.get());
    }
    const NativeCommand* c = View(commands, i);
    out.Add(N5CmdOf(c), c, occ, facts);
  }
  out.Close();
}

// The census (with_clip false: every command, the state only, kClipEqual, no footprint) - and any caller that wants the
// list as N5Scan reads it.
void Gta4NativeGraphicsSystem::N5BuildCmds(const std::vector<NativeCommand*>& commands,
                                           std::vector<quest_n5::N5Cmd>& out, bool with_clip) {
  quest_n5::N5IncFrame b;
  b.point_k = quest_n5::N5PointKOf(REXCVAR_GET(gta4_quest_n5_clip_k));
  N5WalkCmds(commands, b, with_clip);
  float o0 = 0.0f, o1 = 0.0f;
  if (with_clip) {
    float blk[12];
    if (quest_stereo::N5EyeRightBlock(blk)) {
      o0 = blk[0];
      o1 = blk[1];
    }
  }
  quest_n5::N5FpCount cnt;
  // facts that do not belong to the list (never for the walk's own list): fail closed - an empty list (the census
  // counts the frame nolite), never contributions left at N5Cmd's permissive state / clip defaults
  if (!quest_n5::N5ApplyFacts(b.cmds, b.facts, with_clip, o0, o1, cnt,
                              [](const quest_n5::N5PairFacts&, const quest_n5::N5Cmd&) {})) [[unlikely]] {
    out.clear();
    return;
  }
  out.swap(b.cmds);
}

// PrepareFrameTextures right after N2PlanFrame (n5_ exists): the value-16 role scan, O-SEFT's sample. use_assembled:
// the array is the worker's assembled frame (PrepareFrameTextures' use_assembled_counts: no temporal draws added).
void Gta4NativeGraphicsSystem::N5PlanFrame(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame,
                                           bool use_assembled) {
  N5State& s = *n5_;
  n5_dry_frame_ = false;
  n5_seft_sample_ = nullptr;
  n5_seft_v_ = SIZE_MAX;
  s.o.frame = false;
  s.o.cmd = nullptr;
  if (s.o.phase != N5State::Oracle::Phase::kSeeded) s.o.phase = N5State::Oracle::Phase::kIdle;
  // O-SEFT: every N-th S-EFT frame, the frame's first sun draw S-EFT changes (one at a time; the readback pending
  // blocks the next sample)
  // (with L latched the oracle bit is O-N5's: n5_l.inc; with live B latched, too)
  if ((s.bits & quest_n5::kN5Oracle) && (s.bits & quest_n5::kN5Seft) && !(s.LBits() & quest_n5::kN5L) && !s.d_b &&
      s.oracle &&
      !s.o.pending && (++s.o.counter % s.oracle) == 0) {
    for (const NativeCommand* c : commands) {
      if (!c || (c->type != CommandType::kDrawPrimitive && c->type != CommandType::kDrawPrimitiveUp &&
                 c->type != CommandType::kDrawIndexedPrimitive))
        continue;
      const NativePipelineState* ps = c->pipeline_state.get();
      if (!ps || !ps->pixel_shader_resource) continue;
      const NativeFixedFunctionState& f = c->fixed_function_state;
      const bool writes_nothing = quest_n5::N5StencilWritesNothing(
          f.stencil_enable != 0, f.two_sided_stencil != 0, f.stencil_fail, f.stencil_depth_fail, f.stencil_pass,
          f.ccw_stencil_fail, f.ccw_stencil_depth_fail, f.ccw_stencil_pass);
      if (quest_n5::N5SeftDraw(ps->pixel_shader_resource->hash, f.depth_enable != 0, f.depth_write_enable != 0,
                               f.stencil_enable != 0, writes_nothing)) {
        s.o.frame = true;
        s.o.cmd = c;
        n5_seft_sample_ = c;
        break;
      }
    }
  }
  // (L plans as the dry run does: n5_l.inc; D plans from the same scan, N5WalkEnd)
  if (!(s.bits & (quest_n5::kN5Dry | quest_n5::kN5L | quest_n5::kN5D))) return;
  const uint64_t t0 = NdNowNs();
  s.plan_frame = submitted_frame;
  ++s.c.dry_frames;
  s.cmd_ptrs.assign(commands.begin(), commands.end());
  // the frame's list: the worker's (built as it assembled the frame) when it is this array's, else the walk
  N5WkFrame& wf = g_n5_wk_frm;
  uint8_t fb = kN5WkFbCount;  // (= taken)
  if (!wf.on) fb = kN5WkOff;
  else if (!use_assembled) fb = kN5WkTmp;
  else if (wf.plan_frame == submitted_frame) fb = kN5WkRst;
  else if (!wf.closed) fb = kN5WkPart;
  else if (!quest_n5::N5IncMatches(wf.b, commands)) fb = kN5WkMis;
  else if (s.wk_distrust) fb = kN5WkDistrust;
  if (wf.on && wf.plan_frame != submitted_frame) {
    // (the frame's first plan: the worker's cost, once)
    wf.plan_frame = submitted_frame;
    s.c.wk_pairs += wf.pairs;
    s.c.wk_redo += wf.redo;
    s.c.wk_pair_ns += wf.pair_ns;
    if (wf.cmd_timed) s.c.wk_est_ns += wf.cmd_ns * wf.b.n / wf.cmd_timed;
  }
  if (s.wk_distrust) --s.wk_distrust;
  if (fb == kN5WkFbCount) {
    ++s.c.wk_used;
    std::swap(s.inc, wf.b);  // (the frame's list is the plan's now: a restart of this frame walks)
    // the slot now holds the recorder's stale buffers: any later plan of it is refused (part), never matched
    wf.closed = false;
    if (wf.redo) {
      // a bank the worker could not resolve: every pair's facts again with the recorder's reads, as the walk would
      const double pk = s.inc.point_k;  // (the worker list's snapshot)
      quest_n5::N5RedoFacts(s.inc, [this, pk](const void* a, const void* b, const quest_n5::N5Cmd& mk,
                                              const quest_n5::N5Cmd& co, bool src_seen) {
        return N5FactsOf(*static_cast<const NativeCommand*>(a), *static_cast<const NativeCommand*>(b), mk, co, true,
                         src_seen, pk, [this](const NativeCommand& d, bool pixel, uint32_t first, uint32_t count, float* o) {
                           return N5Registers(d, pixel, first, count, o) ? 1 : 0;
                         });
      });
    }
    const uint32_t chk = REXCVAR_GET(gta4_quest_n5_wk_check);
    if (chk && ++s.wk_chk_ctr % chk == 0) {
      // the self-check: the recorder's walk of the same array, field by field
      ++s.c.wk_chk;
      s.walk.point_k = s.inc.point_k;  // (the same k as the list it checks)
      N5WalkCmds(commands, s.walk, true);
      const int field = quest_n5::N5IncEqual(s.inc, s.walk);
      if (field >= 0) {
        ++s.c.wk_mis;
        s.wk_distrust = chk;
        if (s.wk_logged < 4) {
          ++s.wk_logged;
          NfgLog(fmt::format("n5 wk-mismatch f={} field={} n={}/{} entries={}/{} pairs={}/{} -> this frame and the "
                             "next {} planned from the recorder's walk",
                             submitted_frame, quest_n5::kN5IncFieldNames[field], s.inc.n, s.walk.n, s.inc.cmds.size(),
                             s.walk.cmds.size(), s.inc.facts.size(), s.walk.facts.size(), chk));
        }
        std::swap(s.inc, s.walk);
      }
    }
  } else {
    ++s.c.wk_fb[fb];
    s.inc.point_k = quest_n5::N5PointKOf(REXCVAR_GET(gta4_quest_n5_clip_k));
    N5WalkCmds(commands, s.inc, true);
  }
  // the pair verdicts from the facts (the right eye's clip offset: n5_list.h N5BoundLamp's model; 0 without a right eye)
  {
    float o0 = 0.0f, o1 = 0.0f;
    float blk[12];
    if (quest_stereo::N5EyeRightBlock(blk)) {
      o0 = blk[0];
      o1 = blk[1];
    }
    s.cmds.swap(s.inc.cmds);
    quest_n5::N5FpCount cnt;
    const auto on_low = [&s](const quest_n5::N5PairFacts& f, const quest_n5::N5Cmd& con) {
      ++(f.cone ? s.c.low_cone : s.c.low_point);
      if (s.low_logged < 8) {
        ++s.low_logged;
        NfgLog(fmt::format("n5 clip-low type={} s={:.4g} k={:.3g} radius={:.4g} w_centre={:.6g} "
                           "g_min={:.4g}/{:.3g} h_min={:.4g}/{:.3g} viewport_z={}/{} fam={:#x} cmd={}",
                           f.diag.type, f.diag.s, f.diag.k, f.diag.radius, f.diag.w_centre, f.diag.g_min,
                           f.diag.g_slack, f.diag.h_min, f.diag.h_slack, f.diag.min_depth, f.diag.max_depth,
                           uint32_t(quest_n5::N5FamilyOf(con.ps)), con.index));
      }
    };
    if (!quest_n5::N5ApplyFacts(s.cmds, s.inc.facts, true, o0, o1, cnt, on_low)) [[unlikely]] {
      // the facts do not belong to the list (never for a list N5IncFrame built): the contributions after the
      // misalignment would keep N5Cmd's permissive defaults (kStOk / kClipEqual) - fail closed: count it
      // (wk=facts_mis:, run_validate FAILs), distrust the worker, walk the array again; a walk that still misaligns
      // plans nothing
      ++s.c.wk_facts_mis;
      const uint32_t chk = REXCVAR_GET(gta4_quest_n5_wk_check);
      s.wk_distrust = std::max<uint32_t>(s.wk_distrust, chk ? chk : 600u);
      if (s.wk_logged < 4) {
        ++s.wk_logged;
        NfgLog(fmt::format("n5 facts-mismatch f={} from={} entries={} facts={} -> walked again", submitted_frame,
                           fb == kN5WkFbCount ? "worker" : "walk", s.cmds.size(), s.inc.facts.size()));
      }
      N5WalkCmds(commands, s.inc, true);  // (s.inc keeps its point_k)
      s.cmds.swap(s.inc.cmds);
      cnt = {};
      if (!quest_n5::N5ApplyFacts(s.cmds, s.inc.facts, true, o0, o1, cnt, on_low)) s.cmds.clear();
    }
    s.c.fp_known += cnt.known;
    s.c.fp_unbounded += cnt.unbounded;
    s.c.fp_unread += cnt.unread;
    // the point-lamp k per pair and the class under the tight k against the class under 2 (where both exist)
    s.clip_k = s.inc.point_k;
    for (const quest_n5::N5PairFacts& f : s.inc.facts) {
      ++s.c.kmode[f.kmode < quest_n5::kN5KCount ? f.kmode : 0];
      uint8_t tight = 0, legacy = 0;
      if (f.kmode == quest_n5::kN5KTight) {
        tight = f.clip;
        legacy = f.clip_alt;
      } else if (f.kmode == quest_n5::kN5KLoose) {
        tight = f.clip_alt;
        legacy = f.clip;
      } else {
        continue;
      }
      if (tight == legacy) continue;
      ++s.c.k_flip;
      if (tight == quest_n5::kClipSlab && legacy == quest_n5::kClipHighOk) ++s.c.k_hi2slab;
      if (tight == quest_n5::kClipSlab && legacy == quest_n5::kClipLow) ++s.c.k_lo2slab;
      if (tight == quest_n5::kClipHighOk && legacy == quest_n5::kClipLow) ++s.c.k_lo2hi;
    }
  }
  const uint64_t t1 = NdNowNs();
  quest_n5::N5ScanIn in;
  in.families = REXCVAR_GET(gta4_quest_n5_families);
  in.min_lamps = REXCVAR_GET(gta4_quest_n5_min);
  in.max_lamps = std::max(1u, REXCVAR_GET(gta4_quest_n5_max_lamps));
  // (diagnostic frames are known at record time: counted at N5FrameStart; a clean ceiling is not diagnostic)
  in.frame_ok = !(nfg_ && quest_nfg::CeilDirty(nfg_->want));
  in.spatial_latch = REXCVAR_GET(gta4_quest_n5_latch) != 0;  // (0 = the first build's frame-wide latch)
  in.max_segs = s.max_segs = quest_n5::N5SegCap(REXCVAR_GET(gta4_quest_n5_segs));  // (default 2)
  // the strict high_ok rule; 1 = the control's earlier rule. Only the scan reads it: the facts (worker / walk)
  // compute the footprint for the strict superset, so the worker's list needs no snapshot of it
  s.clip_high = REXCVAR_GET(gta4_quest_n5_clip_high) != 0 ? 1u : 0u;
  in.clip_high = s.clip_high != 0;
  quest_n5::N5ScanInto(s.cmds, in, s.plan);  // (the kept plan: no allocation per frame once warm)
  s.c.build_ns += t1 - t0;
  s.build_ns_max = std::max(s.build_ns_max, t1 - t0);
  s.c.cmds_scanned += s.cmds.size();
  s.c.latch_src_known += s.plan.latch_src_known;
  s.c.latch_src_unknown += s.plan.latch_src_unknown;
  s.c.latch_spared += s.plan.latch_spared;
  s.c.clip_high_src += s.plan.clip_high_src;
  s.c.clip_high_why += s.plan.clip_high_why;
  for (size_t k = 0; k < s.plan.fam_split.size(); ++k) s.c.fam_split[k] += s.plan.fam_split[k];
  // (NFG's plan of this frame, when it was built anyway - a ceiling / census frame: the phase cross-check)
  if (nfg_ && nfg_->plan_ok && nfg_->plan_frame == submitted_frame)
    for (const quest_n5::N5Pair& pr : s.plan.pairs)
      if (pr.contrib >= nfg_->plan.phase.size() || nfg_->plan.phase[pr.contrib] != quest_nfg::kPhLight)
        ++s.plan.xcheck_miss;
  for (const quest_n5::N5Pair& pr : s.plan.pairs) {
    ++s.clip[pr.clip < quest_n5::kClipCount ? pr.clip : 0];
    ++s.state[pr.state < quest_n5::kStCount ? pr.state : 0];
  }
  ++s.c.plans;
  if (s.plan.carriers == 1) ++s.c.carrier_frames;
  else if (s.plan.carriers > 1) ++s.c.carrier_multi;
  else ++s.c.no_carrier;
  if (s.plan.latched) ++s.c.latched_frames;
  n5_dry_frame_ = true;
  const uint64_t ns = NdNowNs() - t0;
  s.c.plan_ns += ns;
  s.plan_ns_max = std::max(s.plan_ns_max, ns);
  s.plan_last_ns = ns;  // (D's cpu_us adds its frame's scan)
  ++s.plan_hist[quest_n5::N5PlanHistBin(ns)];  // (plan_p90)
}

// (LAMPVOL) the lamp levers of this walk end (live B): a set property wins over the cvar ("0" too; unset / not a number
// = the cvar). The properties are re-read every 64th call (one __system_property_get each), the cvars every call.
// q3s A/B: "ab:<v>" = v in phase 1 of the pair, 0 in phase 0 (quest/xr/q3s_ab.h: (REC token / debug.gta4.q3s_ab) & 1).
// (unify: the 3S line's K1 + K2 + A/B with the Quest 3 port's K1 dof gate, k1_dof read in the same block)
template <class DS>
static void N5LampLever(DS& D, uint32_t& vol, uint32_t& max, uint32_t frame) {
  if ((D.lv_ctr++ & 63u) == 0) {
    // K1's dof gate: gta4_quest_dof lives in LibertyRecomp (gta4_native_hooks.cpp), read through the cvar registry
    // (the cross-DLL path) with the lever's properties
    D.k1_dof = rex::cvar::Query<bool>("gta4_quest_dof") ? 1 : 0;
#if defined(__ANDROID__)
    char b[PROP_VALUE_MAX] = {};
    int n = __system_property_get("debug.gta4.lampvol", b);
    D.lv_prop = quest_n5::N5DLeverProp(b, n, &D.lv_ab);
    std::memset(b, 0, sizeof(b));
    n = __system_property_get("debug.gta4.lampmax", b);
    D.lm_prop = quest_n5::N5DLeverProp(b, n, &D.lm_ab);
    std::memset(b, 0, sizeof(b));  // DIAGNOSTIC: the +inf ranks are cut too (n5_plan.h g_n5d_cut_inf)
    quest_n5::g_n5d_cut_inf.store(__system_property_get("debug.gta4.lampmax_unb", b) > 0 && b[0] == '1',
                                  std::memory_order_relaxed);
#endif
  }
  // (q3s A/B: a property "ab:<v>" - the pair's phase from its D0 REC token, quest/xr/q3s_ab.h; asked only then)
  const bool phase = (D.lv_ab || D.lm_ab) && quest_q3s_ab::Q3sAbPhase(frame, quest_xr::DtRecToken());
  vol = std::min<uint32_t>(quest_n5::N5DLeverValue(D.lv_prop, D.lv_ab, phase, REXCVAR_GET(gta4_quest_lamp_vol)), 2u);
  max = quest_n5::N5DLeverValue(D.lm_prop, D.lm_ab, phase, REXCVAR_GET(gta4_quest_lamp_max));
}

// After the prepare walk (n5_dry_frame_): the record-time admission of the live segments (views / samplers under the
// family stage map, the frame constants across a segment, the raster state against the carrier's, G7), then the
// record-time split of every live segment into chunks (runs of admitted pairs with one scissor, >= min, <= max per
// draw: n5_list.h N5SplitSegmentKeyed) - s.split, which N5LBuildChunks draws when L is latched. Accounting: every pair
// (and unpaired contribution) of the frame lands in exactly one of lamps_native (in a chunk) or why[] (the plan's
// reason, the record-time reason, or `short` for an admitted pair left in a run < min): sum(why) == lamps_title.
// Refusals at the chunk head go to hwhy[], never to why[].
void Gta4NativeGraphicsSystem::N5WalkEnd(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame) {
  n5_dry_frame_ = false;
  if (!n5_) return;
  N5State& s = *n5_;
  if (s.plan_frame != submitted_frame || s.cmd_ptrs.size() != commands.size()) return;
  const uint64_t t0 = NdNowNs();
  quest_n5::N5Plan& p = s.plan;
  const NativeCommand* carrier = p.carrier < s.cmd_ptrs.size() ? s.cmd_ptrs[p.carrier] : nullptr;
  // (S0) D: this frame's dry plan (n5_plan.h N5DFrameFactsOf / N5DClassify; the list v2 built and packed, never
  // uploaded; nothing drawn), the n5d-plan window (N5Log), the lamp dump, the one-off capability line. The dry run / L
  // below only when they are latched too.
  if (s.bits & quest_n5::kN5D) {
    N5State::DState& D = s.d;
    const uint64_t d0 = NdNowNs();
    quest_n5::N5DFrameFactsOf(s.cmds, p, !(nfg_ && quest_nfg::CeilDirty(nfg_->want)), D.facts, D.scratch);
    quest_n5::N5DIn din;
    din.T = REXCVAR_GET(gta4_quest_n5d_t);
    din.families = REXCVAR_GET(gta4_quest_n5_families);
    const auto cmd_at = [&s](uint32_t i) -> const NativeCommand* {
      return i < s.cmd_ptrs.size() ? s.cmd_ptrs[i] : nullptr;
    };
    const NativeCommand* head_mark = p.pairs.empty() ? nullptr : cmd_at(p.pairs.front().mark);
    const NativeCommand* head_con = p.pairs.empty() ? nullptr : cmd_at(p.pairs.front().contrib);
    // the eye image: the carrier's RT0 (the HDR target) surface's physical size; the head mark's viewport, scaled as
    // N5LPack scales it at record time (SelectNativeViewport: physical / logical)
    bool view_ok = false;
    if (carrier && head_mark) {
      const SurfaceDescriptor& rt = carrier->snapshot_render_targets[0];
      // looked up EVERY frame (one hash find, a short bucket): a miss - the surface not created yet when the prepare
      // walk runs (RecordNativeFrame creates it), or released and queued for re-creation - is retried on the next frame
      // instead of being cached for the session (every frame refused `view`), and a surface re-created at another
      // physical size under the same handle is seen at once
      D.rt_handle = rt.handle;
      D.rt_lw = rt.width;
      D.rt_lh = rt.height;
      D.rt_w = D.rt_h = 0;
      const auto it = surface_images_by_handle_.find(rt.handle);
      if (it != surface_images_by_handle_.end())
        for (const NativeSurfaceImage* im : it->second)
          if (im && !im->is_reflection && im->logical_width == rt.width && im->logical_height == rt.height) {
            D.rt_w = im->width;
            D.rt_h = im->height;
            break;
          }
      if (!D.rt_w || !D.rt_h) ++D.rt_miss;
      if (D.rt_w && D.rt_h && D.rt_lw && D.rt_lh) {
        const NativeFixedFunctionState& f = head_mark->fixed_function_state;
        const float lw = float(D.rt_lw), lh = float(D.rt_lh);
        const float sx = float(D.rt_w) / lw, sy = float(D.rt_h) / lh;
        quest_n5::N5View& v = din.view;
        v.vx = std::bit_cast<float>(f.viewport_bits[0]) * sx;
        v.vy = std::bit_cast<float>(f.viewport_bits[1]) * sy;
        v.vw = std::bit_cast<float>(f.viewport_bits[2]) * sx;
        v.vh = std::bit_cast<float>(f.viewport_bits[3]) * sy;
        v.hx = 1.0f / lw;
        v.hy = -1.0f / lh;
        v.width = D.rt_w;
        v.height = D.rt_h;
        v.zmin = std::bit_cast<float>(f.viewport_bits[4]);
        v.zmax = std::bit_cast<float>(f.viewport_bits[5]);
        v.neg11 = f.negative_one_to_one_clip_space != 0;
        view_ok = v.vw > 0.0f && v.vh > 0.0f;
      }
    }
    {
      float blk[12];
      if (quest_stereo::N5EyeRightBlock(blk) && (blk[0] != 0.0f || blk[1] != 0.0f)) {
        din.view.right = true;
        din.view.o[0] = blk[0];
        din.view.o[1] = blk[1];
      }
    }
    D.facts.view_ok = view_ok;
    if (head_con) {
      float c208[8];
      if (N5Registers(*head_con, true, 12, 1, din.list.ps_c12) && N5Registers(*head_con, true, 15, 1, din.list.ps_c15) &&
          N5Registers(*head_con, true, 208, 2, c208)) {
        std::memcpy(din.list.ps_c208, c208, 16);
        std::memcpy(din.list.ps_c209, c208 + 4, 16);
      } else {
        din.list = quest_n5::N5DListIn{};  // (no c209: the bin sign check switches the bins off)
      }
    }
    // (BAKE pilot / city, quest/bake/bake_city.h; gta4_quest_bake != 0 under live B only - its role skip removes the
    // baked pairs, the field draw after B lights them): this frame's snapshot of the streamed field set. The image
    // buffers (two host-visible, the budget each) are made here once, when the source (bake_city/index.bks or the
    // pilot's bake_field.bkf) is ready; the worker fills them. The snapshot is kept in D for this frame's field draw
    // (bake_draw.inc): the removed lamps and the drawn field are always the same set.
    const quest_bake::CitySnap* bkf = nullptr;
    uint32_t bk_matched = 0, bk_left = 0;
    D.bk_snap.reset();
    D.bk_ratios.clear();
    D.bk_wgain = 1.0f;
    if (s.d_b && quest_bake::BakeMode()) [[unlikely]] {
      std::string bl;
      size_t bytes = 0;
      if (quest_bake::CityNeedsBuffers(bytes, bl) && !s.l.bk_city_tried) {
        N5State::LState& Lc = s.l;
        Lc.bk_city_tried = true;
        bool ok = bytes >= (1u << 20);
        for (int i = 0; i < 2 && ok; ++i)
          ok = CreateNativeUploadBuffer(VkDeviceSize(bytes), Lc.bk_city[i], false) && Lc.bk_city[i].mapping;
        if (ok) {
          Lc.bk_city_bytes = bytes;
          quest_bake::CitySetBuffers(reinterpret_cast<uint32_t*>(Lc.bk_city[0].mapping),
                                     reinterpret_cast<uint32_t*>(Lc.bk_city[1].mapping), bytes);
        }
        NfgLog(fmt::format("bake-city: image buffers {} (2 x {:.1f} MiB host-visible)", ok ? "created" : "FAILED",
                           double(bytes) / (1 << 20)));
      }
      if (!bl.empty()) NfgLog(bl);
      bl.clear();
      const float* cam = din.list.ps_c15;
      if (std::isfinite(cam[0]) && std::isfinite(cam[1]) && std::isfinite(cam[2]) &&
          (cam[0] != 0.0f || cam[1] != 0.0f || cam[2] != 0.0f)) {
        D.bk_snap = quest_bake::CityFrame(cam, submitted_frame, bl);
        if (!bl.empty()) NfgLog(bl);
      }
      if (D.bk_snap && D.bk_snap->Lamps() && D.bk_snap->word_count) bkf = D.bk_snap.get();
    }
    // (LIVE FIELD, quest/bake/live_field.h) the field's source is this frame's own ps6 pairs (noted below)
    // (RB F1) the live bit itself, not just a non-zero mode: STATIC LAMPS OFF + BAKED NIGHT LIGHT ON (3) notes nothing
    const bool bk_live = s.d_b && quest_lamp_static::LiveActive(quest_bake::BakeMode(), quest_bake::BakeLive());
    const float* bk_view = nullptr;  // (a mark's world -> clip matrix of this frame: the lamps the view holds)
    // (LAMPVOL) the lamp levers, live B only (their pairs leave the title through B's role skip; off it nothing changes):
    // K1 gta4_quest_lamp_vol (0..2), K2 gta4_quest_lamp_max; a set debug.gta4.lampvol / lampmax wins (N5LampLever)
    uint32_t lamp_vol = 0, lamp_max = 0;
    if (s.d_b) N5LampLever(D, lamp_vol, lamp_max, submitted_frame);
    din.lamp_max = lamp_max;
    din.keep_prev = lamp_max ? &D.lm_keep[D.lm_cur] : nullptr;
    // K1 only while gta4_quest_dof is false (the hook zeroes c211.y,z only then); ps12or 2 = the negative control
    // lap (drops with dof on)
    const bool k1_ok = quest_ps12::K1Allowed(D.k1_dof == 1, D.p12_mode);
    // the lamps' registers (the plan's own reads: a LEFT pair by role / state / family needs none)
    D.lamps.resize(p.pairs.size());
    for (size_t k = 0; k < p.pairs.size(); ++k) {
      const quest_n5::N5Pair& pr = p.pairs[k];
      quest_n5::N5DLampIn& l = D.lamps[k];
      l.src.family = pr.family;
      l.regs = false;
      l.baked = false;
      l.drop = l.rank_regs = false;
      l.id = 0;
      const uint8_t left_why = quest_n5::N5DLeftOf(pr, true, din.families);
      if (left_why < quest_n5::kDlWhyCount) {
        // (BAKE pilot) a field lamp LEFT (title in place): this frame bakes nothing (it would be lit twice)
        if (bkf && pr.family == 3) [[unlikely]] {
          const NativeCommand* con = cmd_at(pr.contrib);
          float vs[12][4];
          if (con && N5Registers(*con, false, 208, 12, &vs[0][0]) && bkf->Has(quest_bake::LampKey(vs, 3))) ++bk_left;
        }
        // (LAMPVOL K1) a PS12 light volume (family 0xFF, its contribution's PS 2673E2AF61956ECD; mode 1: the VS6 ones)
        if (lamp_vol && k1_ok && pr.family == 0xFF && (lamp_vol >= 2 || pr.contrib_vs == 6)) [[unlikely]] {
          const NativeCommand* con = cmd_at(pr.contrib);
          if (con && con->pipeline_state && con->pipeline_state->pixel_shader_resource &&
              con->pipeline_state->pixel_shader_resource->hash == 0x2673E2AF61956ECDull) {
            l.drop = true;
            continue;
          }
        }
        // (LAMPVOL K2) a candidate LEFT pair's registers for its rank only (l.regs stays false) and its identity
        if (lamp_max && (left_why == quest_n5::kDlCookie || left_why == quest_n5::kDlOther ||
                         left_why == quest_n5::kDlFam)) [[unlikely]] {
          const NativeCommand* mark = cmd_at(pr.mark);
          const NativeCommand* con = cmd_at(pr.contrib);
          l.rank_regs = mark && con && N5Registers(*con, false, 208, 12, &l.src.vs[0][0]) &&
                        N5Registers(*mark, false, 8, 4, l.src.mark_vp);
          if (l.rank_regs) l.id = quest_n5::N5DLampId(pr, l.src);
        }
        continue;
      }
      const NativeCommand* mark = cmd_at(pr.mark);
      const NativeCommand* con = cmd_at(pr.contrib);
      l.regs = mark && con && N5Registers(*con, false, 208, 12, &l.src.vs[0][0]) &&
               N5Registers(*mark, false, 8, 4, l.src.mark_vp);
      if (lamp_max && l.regs) [[unlikely]] l.id = quest_n5::N5DLampId(pr, l.src);
      if (bk_live && l.regs && pr.family == 3) quest_bake::LiveNote(uint32_t(submitted_frame), l.src.vs);
      if (bk_live && l.regs && !bk_view) bk_view = l.src.mark_vp;
      // (BAKE pilot) the ps6 pairs whose contribution constants hash to a field lamp (bake_manifest.h LampKey)
      if (bkf && l.regs && pr.family == 3) [[unlikely]] {
        const auto it = bkf->lamp_w.find(quest_bake::LampKey(l.src.vs, 3));
        if (it != bkf->lamp_w.end()) {
          l.baked = true;
          ++bk_matched;
          // (BAKE city) the emitted intensity against the baked one (the frame gain: the clock's lamp ramp)
          if (it->second > 0.0f && std::isfinite(l.src.vs[11][3])) D.bk_ratios.push_back(l.src.vs[11][3] / it->second);
        }
      }
    }
    if (bk_view) quest_bake::LiveView(uint32_t(submitted_frame), bk_view);
    // (n5res) the list's tile limit: the XL class (2117..2916 tiles) only under live B with gta4_quest_n5d_xl bit 1;
    // else today's 2116 (set after din.list's reset above: N5DListIn's host default is the format's 2916)
    din.list.max_tiles = s.d_b && (REXCVAR_GET(gta4_quest_n5d_xl) & 1u) ? quest_n5::kN5DMaxTiles
                                                                         : quest_n5::kN5DMaxTilesV2;
    quest_n5::N5DClassify(D.facts, p.pairs, D.lamps, din, D.plan);
    if (bkf) [[unlikely]] {
      // (BAKE pilot) the field's frame: its lamps FAR-baked (n5_plan.h N5DClassify); a field lamp LEFT -> the frame
      // classified again without the field (every pair as without the bake)
      ++D.acc.bk_frames;
      D.acc.bk_matched += bk_matched;
      D.acc.bk_lamps += bkf->Lamps();
      // (BAKE city) the frame gain from the matched pairs' intensity (median; [0, 2]; none matched with a known w: 1)
      if (quest_bake::BakeWGain() && !D.bk_ratios.empty()) {
        auto mid = D.bk_ratios.begin() + D.bk_ratios.size() / 2;
        std::nth_element(D.bk_ratios.begin(), mid, D.bk_ratios.end());
        D.bk_wgain = std::clamp(*mid, 0.0f, 2.0f);
      }
      D.acc.bk_wgain_sum += D.bk_wgain;
      if (D.bk_snap->gen != D.acc.bk_last_gen) {
        ++D.acc.bk_gens;
        D.acc.bk_last_gen = D.bk_snap->gen;
      }
      if (bk_left || D.plan.bake_left) {
        ++D.acc.bk_left_frames;
        D.acc.bk_left += bk_left + D.plan.bake_left;
        for (quest_n5::N5DLampIn& l : D.lamps) l.baked = false;
        quest_n5::N5DClassify(D.facts, p.pairs, D.lamps, din, D.plan);
      }
    }
    // (LAMPVOL K2) the ids this frame kept become the next frame's keep_prev (written into the other buffer: this
    // frame's head re-plan still reads lm_keep[lm_cur] through b_din)
    if (lamp_max) [[unlikely]] {
      D.lm_keep[D.lm_cur ^ 1u].assign(D.plan.keep.begin(), D.plan.keep.end());
      D.lm_cur ^= 1u;
    } else if (!D.lm_keep[0].empty() || !D.lm_keep[1].empty()) [[unlikely]] {
      D.lm_keep[0].clear();
      D.lm_keep[1].clear();
    }
    // (BAKE pilot) the field draw's scissor: the union of the baked pairs' window scissors (the title draws each baked
    // pair's light within its own contribution's scissor; B's b_sc is the listed lamps' tiles only)
    D.bk_sc_ok = false;
    if (bkf) [[unlikely]] {
      bool mixed = false;
      for (size_t k = 0; k < D.plan.pair.size() && k < p.pairs.size(); ++k) {
        if (!D.plan.pair[k].baked || D.plan.pair[k].cls != quest_n5::kN5DFar) continue;
        const NativeCommand* con = cmd_at(p.pairs[k].contrib);
        if (!con) continue;
        const std::array<int32_t, 4>& r = con->fixed_function_state.scissor;
        if (!D.bk_sc_ok) {
          D.bk_sc = r;
          D.bk_sc_ok = true;
        } else if (r != D.bk_sc) {
          mixed = true;
          D.bk_sc = {std::min(D.bk_sc[0], r[0]), std::min(D.bk_sc[1], r[1]), std::max(D.bk_sc[2], r[2]),
                     std::max(D.bk_sc[3], r[3])};
        }
      }
      if (mixed) ++D.acc.bk_sc_mixed;
    }
    // (BAKE pilot step 2, quest/bake/bake_renderer.cpp) the emitted-lamp manifest: every pair with readable contribution
    // constants (a LEFT pair by role / state / family read here only, as the dump does), its D class; off = one cvar read
    if (quest_bake::ManifestSeconds()) [[unlikely]] {
      for (size_t k = 0; k < p.pairs.size(); ++k) {
        const quest_n5::N5Pair& pr = p.pairs[k];
        quest_n5::N5LampSrc src = D.lamps[k].src;
        bool regs = D.lamps[k].regs;
        if (!regs) {
          const NativeCommand* con = cmd_at(pr.contrib);
          regs = con && N5Registers(*con, false, 208, 12, &src.vs[0][0]);
        }
        if (regs) quest_bake::ManifestNote(submitted_frame, src.vs, pr.family, D.plan.pair[k].cls, din.list.ps_c15);
      }
      const std::string bl = quest_bake::ManifestFrameEnd(submitted_frame, din.list.ps_c15);
      if (!bl.empty()) NfgLog(bl);
    }
    if (D.plan.list.why == quest_n5::kDlwOk && !D.plan.list.lamp.empty() && !s.d_b) {  // (S2: B packs below)
      D.words.resize(quest_n5::kN5DListWords);
      quest_n5::N5PackListV2(D.plan.list, din.list, D.plan.ll, D.words.data());
    }
    // the lazy-fetch admission of this frame (the judge's order): every G-buffer stage the families read (0 1 2 4 5)
    // has one mip and min == mag in the carrier's fetch constants -> textureLod(.., 0); else textureGrad; no
    // carrier: eager
    uint8_t adm = quest_n5::kDaEager;
    if (carrier) {
      bool lod0 = true;
      for (const uint32_t st : {0u, 1u, 2u, 4u, 5u}) {
        const xenos::xe_gpu_texture_fetch_t& fe = carrier->texture_fetches[st];
        uint32_t mn = 0, mx = 0;
        texture_util::GetSubresourcesFromFetchConstant(fe, nullptr, nullptr, nullptr, nullptr, nullptr, &mn, &mx);
        if (mx != mn || fe.min_filter != fe.mag_filter) lod0 = false;
      }
      adm = lod0 ? quest_n5::kDaLod0 : quest_n5::kDaGrad;
    }
    D.acc.Add(D.plan, din);
    D.acc.mode = std::max<uint32_t>(REXCVAR_GET(gta4_quest_n5_d), 1u);  // (S1: the line's d=mode:,ceil)
    D.acc.ceil = s.d_ceiling;
    if (!p.pairs.empty()) ++D.acc.adm[adm];
    // the planner's recorder cost of a D frame = this block + the frame's N5PlanFrame (the scan D alone makes run: the
    // worker list swap / the walk fallback, N5ApplyFacts, N5ScanInto); the block alone as dcpu_us
    const uint64_t d_ns = NdNowNs() - d0;  // (AddCpu after the B block below)
    // the dump: every N-th planned frame with pairs, at most one per 5 s. The frame line now, the pair lines' inputs
    // copied and their lines spread over the next frames (kN5DDumpLinesPerFrame per frame: no burst of ~100-300 KB of
    // log writes on the recorder in one frame, logd does not prune a part of it); a dump due while the previous one is
    // still draining is skipped (dump_skip on the next frame line)
    const uint32_t dump_n = REXCVAR_GET(gta4_quest_n5_dump);
    if (dump_n && !p.pairs.empty() && (++D.dump_ctr % dump_n) == 0) {
      const uint64_t now = NdNowNs();
      if (D.dq_next < D.dq.size()) {
        ++D.dump_skip;
      } else if (!D.dumps || now - D.dump_last_ns >= 5000000000ull) {
        D.dump_last_ns = now;
        ++D.dumps;
        NfgLog(quest_n5::N5DDumpFrameText(submitted_frame, D.facts, din, D.plan) +
               fmt::format(" dump_skip={} rt_miss={}", D.dump_skip, D.rt_miss));
        D.dq_frame = submitted_frame;
        D.dq_next = 0;
        D.dq.resize(p.pairs.size());
        for (size_t k = 0; k < p.pairs.size(); ++k) {
          N5State::DState::DumpPair& q = D.dq[k];
          const quest_n5::N5Pair& pr = p.pairs[k];
          const NativeCommand* mark = cmd_at(pr.mark);
          const NativeCommand* con = cmd_at(pr.contrib);
          q.pr = pr;
          q.l = D.lamps[k];
          q.o = D.plan.pair[k];
          // (a LEFT pair by role / state / family: its registers for the dump only - its class does not read them)
          const uint8_t left = quest_n5::N5DLeftOf(pr, true, din.families);
          if (left < quest_n5::kDlWhyCount)
            q.l.regs = mark && con && N5Registers(*con, false, 208, 12, &q.l.src.vs[0][0]) &&
                       N5Registers(*mark, false, 8, 4, q.l.src.mark_vp);
          if (!mark || !N5Registers(*mark, false, 208, 6, q.m208)) std::memset(q.m208, 0, sizeof(q.m208));
        }
      }
    }
    for (uint32_t n = 0; n < N5State::DState::kDumpLinesPerFrame && D.dq_next < D.dq.size(); ++n, ++D.dq_next) {
      const N5State::DState::DumpPair& q = D.dq[D.dq_next];
      NfgLog(quest_n5::N5DDumpPairText(D.dq_frame, uint32_t(D.dq_next), q.pr, q.l, q.m208, q.o));
    }
    // the one-off capability line (S0 "One-off device line"): depthBounds, maxUniformBufferRange, the carrier's
    // G-buffer stages as the lazy-fetch admission reads them (the fetch constant's mip range and filters, the sampled
    // view and its surface)
    // logged once the eye size is known (view_ok), or after 600 carrier frames without it
    if (!D.caps_logged && carrier && s.device && (view_ok || ++D.caps_wait >= 600)) {
      D.caps_logged = true;
      const auto& ifn = s.device->vulkan_instance()->functions();
      VkPhysicalDeviceFeatures feat{};
      VkPhysicalDeviceProperties props{};
      ifn.vkGetPhysicalDeviceFeatures(s.device->physical_device(), &feat);
      ifn.vkGetPhysicalDeviceProperties(s.device->physical_device(), &props);
      std::string st_text;
      for (const uint32_t st : {0u, 1u, 2u, 4u, 5u}) {
        const xenos::xe_gpu_texture_fetch_t& fe = carrier->texture_fetches[st];
        uint32_t mn = 0, mx = 0;
        texture_util::GetSubresourcesFromFetchConstant(fe, nullptr, nullptr, nullptr, nullptr, nullptr, &mn, &mx);
        const VkImageView view = carrier->quest_sampled_views[st];
        std::string surf = "-";
        if (view != VK_NULL_HANDLE)
          for (const auto& im : native_surface_images_)
            if (im && (im->sampled_view == view || im->resource.view == view)) {
              surf = fmt::format("{}x{}/{}x{},swapmips:{}", im->width, im->height, im->logical_width,
                                 im->logical_height, im->swap_mip_views.size());
              break;
            }
        st_text += fmt::format(" s{}=view:{},mips:{}-{},mag:{},min:{},mip:{},aniso:{},surf:{}", st,
                               view != VK_NULL_HANDLE ? 1 : 0, mn, mx, uint32_t(fe.mag_filter),
                               uint32_t(fe.min_filter), uint32_t(fe.mip_filter), uint32_t(fe.aniso_filter), surf);
      }
      // en: what the device was created with (gta4_quest_nd_gmem_flags 4, nd_gmem_device.cpp)
      NfgLog(fmt::format("n5d caps f={} depthBounds=sup:{},en:{} maxUniformBufferRange={} "
                         "minUniformBufferOffsetAlignment={} rt={:08X}:{}x{}/{}x{}{} adm={} rt_miss={}",
                         submitted_frame, feat.depthBounds ? 1 : 0, (::quest_nd::GmemDeviceFlags() & 0x4u) ? 1 : 0,
                         props.limits.maxUniformBufferRange,
                         uint64_t(props.limits.minUniformBufferOffsetAlignment), D.rt_handle, D.rt_w, D.rt_h, D.rt_lw,
                         D.rt_lh, st_text, quest_n5::kN5DAdmNames[adm], D.rt_miss));
    }
    // (S2) live B: L's record-time admission per FAR pair (the plan above saw the classifier only): the stage map, the
    // views / samplers against the carrier's mapped stages, the banks, the frame constants against the list header
    // (the block's first contribution), the raster against the carrier and its mark (N5PairRasterDiff), and ONE window
    // scissor (the first B pair's; N5DBScissorRule). A FAR pair that fails leaves B for the title in place
    // (N5DBDemoteApply: LEFT, the list built again), after the dump and the n5d-plan accounting above (they keep the
    // classifier's plan: the simulator's agreement). Then the B list packed (the discard arm in its header), the B
    // draw's scissor (the bbox of the union of the B tiles within that window scissor), the frame's admission, the
    // carrier's sun stencil, the eye: what N5AtHead's draw checks again at the head.
    uint64_t b_ns = 0;
    if (s.d_b) {
      const uint64_t b0 = NdNowNs();
      if (!p.pairs.empty()) ++D.acc.b_frames;
      // (S3) the frame's B draw form (tile quads) and diagnostic arm, latched here for the head
      D.b_quads = REXCVAR_GET(gta4_quest_n5d_quads) ? 1u : 0u;
      D.b_diag = REXCVAR_GET(gta4_quest_n5d_bdiag);
      if (D.b_diag > 2) D.b_diag = 0;
      D.b_bytes = 0;
      D.b_sc_ok = false;
      D.b_sc_empty = false;
      D.b_din = din;  // (the head's eye re-plan starts from this frame's input)
      D.b_adm = adm;
      D.b_w = din.view.width;
      D.b_h = din.view.height;
      D.b_right = din.view.right;
      D.b_o[0] = din.view.o[0];
      D.b_o[1] = din.view.o[1];
      D.b_stencil = carrier && quest_n5::N5DSunStencil(carrier->fixed_function_state.stencil_enable,
                                                        carrier->fixed_function_state.two_sided_stencil,
                                                        carrier->fixed_function_state.stencil_function,
                                                        carrier->fixed_function_state.stencil_reference,
                                                        carrier->fixed_function_state.stencil_mask);
      const auto raster_of_d = [](const NativeCommand& c) {
        quest_n5::N5Raster r;
        const NativeFixedFunctionState& x = c.fixed_function_state;
        r.scissor_enable = x.scissor_enable;
        for (int i = 0; i < 4; ++i) {
          r.scissor[i] = x.scissor[i];
          r.ucp[i] = x.clip_plane_bits[i];
        }
        for (int i = 0; i < 6; ++i) r.viewport[i] = x.viewport_bits[i];
        r.neg11 = x.negative_one_to_one_clip_space;
        r.ucp_mask = x.user_clip_plane_enable_mask;
        r.sample_mask = x.sample_mask;
        r.color_write = x.color_write_mask & 0xFu;
        return r;
      };
      D.b_demote.assign(p.pairs.size(), 0xFF);
      D.b_keys.assign(p.pairs.size(), 0);
      if (D.plan.refuse == quest_n5::kDrOk && carrier) {
        const quest_n5::N5Raster carrier_raster = raster_of_d(*carrier);
        for (size_t k = 0; k < p.pairs.size() && k < D.plan.pair.size(); ++k) {
          // (BAKE pilot) a baked pair is drawn by nobody in B (off the list): B's record-time rules do not apply to it
          // (LAMPVOL) neither is a dropped pair (K1 / K2: drawn by nobody; a demotion would hand it back to the title)
          if (D.plan.pair[k].cls != quest_n5::kN5DFar || D.plan.pair[k].baked || D.plan.pair[k].dropped) continue;
          const quest_n5::N5Pair& pr = p.pairs[k];
          const NativeCommand* mark = cmd_at(pr.mark);
          const NativeCommand* con = cmd_at(pr.contrib);
          uint8_t& why = D.b_demote[k];
          if (!mark || !con) {
            why = quest_n5::kDdBanks;
            continue;
          }
          D.b_keys[k] = quest_n5::N5ScissorKey(con->fixed_function_state.scissor.data());
          if (!quest_n5::N5StageMapComplete(pr.family)) {
            why = quest_n5::kDdStagemap;
            continue;
          }
          const quest_n5::N5StageMap map = quest_n5::N5StageMapOf(pr.family);
          const uint32_t stages = quest_n5::N5FamilyStages(pr.family);
          bool views = true;
          for (uint32_t st = 0; st < 6; ++st) {
            if (!(stages >> st & 1u)) continue;
            const uint32_t cs = uint32_t(map.carrier_stage[st]);
            if (con->quest_sampled_views[st] != carrier->quest_sampled_views[cs]) views = false;
            const bool same_page = con->descriptor_page == carrier->descriptor_page &&
                                   con->sampler_descriptor_indices[st] == carrier->sampler_descriptor_indices[cs];
            if (!same_page && std::memcmp(&con->texture_fetches[st], &carrier->texture_fetches[cs],
                                          sizeof(con->texture_fetches[st])) != 0)
              views = false;
          }
          if (!views) {
            why = quest_n5::kDdViews;
            continue;
          }
          float pc12[4], pc15[4], pc208[8];
          if (!N5Registers(*con, true, 12, 1, pc12) || !N5Registers(*con, true, 15, 1, pc15) ||
              !N5Registers(*con, true, 208, 2, pc208)) {
            why = quest_n5::kDdBanks;
            continue;
          }
          if (std::memcmp(pc12, din.list.ps_c12, 16) != 0 || std::memcmp(pc15, din.list.ps_c15, 16) != 0 ||
              std::memcmp(pc208, din.list.ps_c208, 16) != 0 || std::memcmp(pc208 + 4, din.list.ps_c209, 16) != 0) {
            why = quest_n5::kDdConsts;
            continue;
          }
          if (quest_n5::N5PairRasterDiff(raster_of_d(*mark), raster_of_d(*con), carrier_raster) !=
              quest_n5::kRasterOk) {
            why = quest_n5::kDdRaster;
            continue;
          }
        }
      }
      const size_t sc_ref = quest_n5::N5DBScissorRule(D.plan, D.b_keys, D.b_demote);
      for (const uint8_t why : D.b_demote)
        if (why < quest_n5::kDdCount) ++D.acc.b_demote[why];
      const bool plan_ok = D.plan.refuse == quest_n5::kDrOk;
      quest_n5::N5DBDemoteApply(D.plan, D.b_demote, din.list, din.view, D.b_ll, D.b_pair);
      // a relist the demotion made unusable refused the frame (no B chunk is built below)
      if (plan_ok && D.plan.refuse != quest_n5::kDrOk) ++D.acc.b_refuse[quest_n5::kDbList - 1];
      if (D.plan.refuse == quest_n5::kDrOk && D.plan.list.why == quest_n5::kDlwOk && !D.plan.list.lamp.empty()) {
        const NativeCommand* ref_con = sc_ref < p.pairs.size() ? cmd_at(p.pairs[sc_ref].contrib) : nullptr;
        const uint8_t sc_why = ref_con ? quest_n5::N5DBScissorWhy(D.plan.list, D.b_w, D.b_h, D.rt_lw, D.rt_lh,
                                                                  ref_con->fixed_function_state.scissor, D.b_sc)
                                       : quest_n5::kDbsBad;
        if (sc_why == quest_n5::kDbsEmpty) {
          // the listed tiles miss the one window scissor every listed lamp shares: the title draws nothing of them ->
          // an empty B chunk (b_bytes 0: the FAR pairs skipped, nothing drawn)
          D.b_sc_empty = true;
        } else {
          D.words.resize(quest_n5::kN5DListWords);
          quest_n5::N5PackListV2(D.plan.list, din.list, D.plan.ll, D.words.data());
          if (REXCVAR_GET(gta4_quest_n5d_discard)) D.words[23] |= quest_n5::kN5DFlagDiscard;
          D.b_bytes = D.plan.list.bytes;
          D.b_sc_ok = sc_why == quest_n5::kDbsOk;
        }
      }
      b_ns = NdNowNs() - b0;
    }
    D.b_walk_ns = b_ns;
    D.acc.AddCpu(d_ns + b_ns + s.plan_last_ns, d_ns + b_ns);
  }
  // (S1) D's live arm: this frame's one chunk (n5_l.inc N5LBuildChunks in D mode: the role skip of the plan above)
  if (s.d_live) N5LBuildChunks(submitted_frame);
  if (!(s.LBits() & (quest_n5::kN5Dry | quest_n5::kN5L))) return;  // (LBits)
  const double insphere = REXCVAR_GET(gta4_quest_n5_insphere);
  // G7 enforced (gta4_quest_n5_g7; default 0 = the earlier rule, 1 = enforced, opt-in)
  const bool g7_enforce = REXCVAR_GET(gta4_quest_n5_g7) != 0;
  s.g7_enforce = g7_enforce ? 1u : 0u;
  // the raster state as BindCommonDrawState applies it (n5_plan.h N5Raster / N5RasterDiff)
  const auto raster_of = [](const NativeCommand& c) {
    quest_n5::N5Raster r;
    const NativeFixedFunctionState& x = c.fixed_function_state;
    r.scissor_enable = x.scissor_enable;
    for (int i = 0; i < 4; ++i) {
      r.scissor[i] = x.scissor[i];
      r.ucp[i] = x.clip_plane_bits[i];
    }
    for (int i = 0; i < 6; ++i) r.viewport[i] = x.viewport_bits[i];
    r.neg11 = x.negative_one_to_one_clip_space;
    r.ucp_mask = x.user_clip_plane_enable_mask;
    r.sample_mask = x.sample_mask;
    r.color_write = x.color_write_mask & 0xFu;
    return r;
  };
  const auto raster_text = [](const quest_n5::N5Raster& r) {
    const auto fl = [](uint32_t b) { return std::bit_cast<float>(b); };
    return fmt::format("sc_en={} sc={},{},{},{} vp={:.9g},{:.9g},{:.9g},{:.9g} z={:.9g}/{:.9g} neg11={} ucp={:#x}:"
                       "{:08X},{:08X},{:08X},{:08X} smask={:#x} cwm={:#x}",
                       r.scissor_enable, r.scissor[0], r.scissor[1], r.scissor[2], r.scissor[3], fl(r.viewport[0]),
                       fl(r.viewport[1]), fl(r.viewport[2]), fl(r.viewport[3]), fl(r.viewport[4]), fl(r.viewport[5]),
                       r.neg11, r.ucp_mask, r.ucp[0], r.ucp[1], r.ucp[2], r.ucp[3], r.sample_mask, r.color_write);
  };
  const quest_n5::N5Raster carrier_raster = carrier ? raster_of(*carrier) : quest_n5::N5Raster{};
  const uint32_t min_lamps = REXCVAR_GET(gta4_quest_n5_min);
  const uint32_t max_lamps = std::max(1u, REXCVAR_GET(gta4_quest_n5_max_lamps));
  // the per-pair record-time verdict from the frame's commands; the accounting, the raster tally and the split are
  // n5_plan.h N5AdmitFrame's (the same function the host tests drive)
  float head_consts[16] = {};
  bool head_ok = false;
  const auto verdict = [&](const quest_n5::N5Segment& seg, uint32_t k) {
    quest_n5::N5PairVerdict v;
    if (k == 0) head_ok = false;  // (the frame constants are compared per segment, against its first readable pair)
    const quest_n5::N5Pair& pr = p.pairs[seg.first + k];
    const NativeCommand* mark = s.cmd_ptrs[pr.mark];
    const NativeCommand* con = s.cmd_ptrs[pr.contrib];
    if (!mark || !con) {
      v.cmds = false;
      return v;
    }
    quest_n5::N5RecIn r;
    r.insphere = insphere;
    r.g7_enforce = g7_enforce;
    const quest_n5::N5Raster con_raster = raster_of(*con);
    const quest_n5::N5Raster mark_raster = raster_of(*mark);
    const uint8_t raster_field = quest_n5::N5PairRasterDiff(mark_raster, con_raster, carrier_raster);
    r.raster_equal = raster_field == quest_n5::kRasterOk;
    v.key = quest_n5::N5ScissorKey(con_raster.scissor);
    r.stagemap_ok = quest_n5::N5StageMapComplete(pr.family);
    const quest_n5::N5StageMap map = quest_n5::N5StageMapOf(pr.family);
    const uint32_t stages = quest_n5::N5FamilyStages(pr.family);
    for (uint32_t st = 0; st < 6 && r.stagemap_ok; ++st) {
      if (!(stages >> st & 1u)) continue;
      const uint32_t cs = uint32_t(map.carrier_stage[st]);
      if (con->quest_sampled_views[st] != carrier->quest_sampled_views[cs]) r.views_equal = false;
      const bool same_page = con->descriptor_page == carrier->descriptor_page &&
                             con->sampler_descriptor_indices[st] == carrier->sampler_descriptor_indices[cs];
      if (!same_page && std::memcmp(&con->texture_fetches[st], &carrier->texture_fetches[cs],
                                    sizeof(con->texture_fetches[st])) != 0)
        r.samplers_equal = false;
    }
    // the frame constants of the segment: PS c12 (4 floats), c15, c208, c209 equal to the head's
    // G7's registers: enforced, the mark's VS c208..c215 and the contribution's c208..c216 (the type, the centres,
    // both scales, the support's 1 / r^2 - the ranges N5FactsOf / N5LPack read anyway); the control reads the
    // earlier ranges (mark c212..c213, contribution c213) for its admission, the wider ones for g7x= only
    float pc12[4], pc15[4], pc208[8], m208[32] = {}, c208v[36] = {};
    bool g7_regs = false;
    bool banks = N5Registers(*con, true, 12, 1, pc12) && N5Registers(*con, true, 15, 1, pc15) &&
                 N5Registers(*con, true, 208, 2, pc208);
    if (g7_enforce) {
      g7_regs = banks = banks && N5Registers(*mark, false, 208, 8, m208) && N5Registers(*con, false, 208, 9, c208v);
    } else {
      banks = banks && N5Registers(*mark, false, 212, 2, m208 + 16) && N5Registers(*con, false, 213, 1, c208v + 20);
      if (banks) {
        float mw[32], cw[36];
        g7_regs = N5Registers(*mark, false, 208, 8, mw) && N5Registers(*con, false, 208, 9, cw);
        if (g7_regs) {
          std::memcpy(m208, mw, sizeof(mw));
          std::memcpy(c208v, cw, sizeof(cw));
        }
      }
    }
    r.bankshort = !banks;
    if (banks) {
      float consts[16];
      std::memcpy(consts, pc12, 16);
      std::memcpy(consts + 4, pc15, 16);
      std::memcpy(consts + 8, pc208, 32);
      if (!head_ok) {
        std::memcpy(head_consts, consts, sizeof(consts));
        head_ok = true;
      } else if (std::memcmp(head_consts, consts, sizeof(consts)) != 0) {
        r.frame_consts_equal = false;
      }
      // (the control: the earlier ratio bit for bit - the old k literals, the mark's scale only; enforced:
      // min(s_mark, s_con), N5G7FactsOf. The bits line's g7= keeps the earlier ratio in both modes)
      const double ratio_pre = quest_n5::N5G7RatioPre(m208[16], m208[20], c208v[20], pr.family);
      r.g7_ratio = ratio_pre;
      if (g7_regs) {
        const N5HullRef hm = N5HullOf(*mark), hc = N5HullOf(*con);
        s.c.g7_hull_built += uint64_t(hm.built) + uint64_t(hc.built);
        const quest_n5::N5G7Facts g =
            quest_n5::N5G7FactsOf(m208, c208v, pr.family, hm.insphere, hc.insphere, insphere);
        if (g7_enforce) {
          r.g7_ratio = g.ratio;
          r.insphere = g.insphere;
        }
        if (g.cone) ++s.c.g7cone;
        else if (g.ratio >= 0.0) ++s.c.g7h[quest_n5::N5G7HistBin(g.ratio)];
        ++s.c.g7x[g.would < quest_n5::kG7WhyCount ? g.would : quest_n5::kG7Unread];
        if (g.hull_ins > 0.0) {
          ++s.c.g7x_ins_n;
          s.c.g7x_ins_sum += g.hull_ins;
          s.g7_ins_min = s.g7_ins_min > 0.0 ? std::min(s.g7_ins_min, g.hull_ins) : g.hull_ins;
        }
      }
      if (ratio_pre >= 0.0) {
        ++s.c.g7_n;
        s.g7_min = std::min(s.g7_min, ratio_pre);
        s.g7_sum += ratio_pre;
      }
    }
    bool unsourced = false;
    v.why = quest_n5::N5RecordAdmit(r, &unsourced);
    if (unsourced) ++s.c.g7_unsourced;
    if (v.why == quest_n5::kWhyRaster) {
      v.raster = raster_field;
      if (!s.logged_raster) {
        // one-shot per process: the first raster refusal, the three states as the recorder reads them
        s.logged_raster = true;
        NfgLog(fmt::format("n5 l-raster first f={} field={} pair={} con[{}] mark[{}] carrier[{}]", submitted_frame,
                           quest_n5::kRasterNames[raster_field < quest_n5::kRasterCount ? raster_field : 0],
                           seg.first + k, raster_text(con_raster), raster_text(mark_raster),
                           raster_text(carrier_raster)));
      }
    }
    return v;
  };
  quest_n5::N5RecTally t;
  quest_n5::N5AdmitFrame(p, carrier != nullptr, verdict, min_lamps, max_lamps, t, s.split_chunks, s.split_scratch);
  s.split.clear();
  for (const quest_n5::N5Chunk& ch : s.split_chunks) {
    N5State::Split sp;
    sp.first = ch.first;
    sp.count = ch.count;
    sp.scissor = s.cmd_ptrs[p.pairs[sp.first].contrib]->fixed_function_state.scissor;  // (admitted: non-null)
    s.split.push_back(sp);
  }
  if (t.first_sc != UINT32_MAX && !s.logged_split_sc) {
    // one-shot: the first run of admitted pairs split by a scissor change (whether chunks result or not)
    s.logged_split_sc = true;
    const auto& a = s.cmd_ptrs[p.pairs[t.first_sc - 1].contrib]->fixed_function_state.scissor;
    const auto& b = s.cmd_ptrs[p.pairs[t.first_sc].contrib]->fixed_function_state.scissor;
    NfgLog(fmt::format("n5 l-split-sc f={} pair={} sc_before={},{},{},{} sc_after={},{},{},{} split_sc_frame={} "
                       "chunks_frame={} min={} max={}",
                       submitted_frame, t.first_sc, a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3], t.split_sc,
                       s.split.size(), min_lamps, max_lamps));
  }
  for (uint32_t w = 0; w < quest_n5::kWhyCount; ++w) s.c.why[w] += t.why[w];
  for (uint32_t r = 0; r < quest_n5::kRasterCount; ++r) s.c.raster[r] += t.raster[r];
  s.c.rec_checked += t.rec_checked;
  s.c.split_sc += t.split_sc;
  // window counters of the frame (after the record-time refusals and the split)
  s.c.pairs += p.pairs.size();
  s.c.segs += p.segs.size();
  s.c.segs_live += t.live;
  s.c.lamps_native += t.native;
  s.c.lamps_title += p.pairs.size() + p.unpaired_contrib - t.native;
  s.c.l_draws += t.draws;
  for (uint32_t w = 0; w < quest_n5::kWhyCount; ++w) s.c.why[w] += p.why[w];
  // L (n5_l.inc): this frame's chunks from the record-time admission above
  if (s.LBits() & quest_n5::kN5L) N5LBuildChunks(submitted_frame);  // (LBits)
  s.c.walk_ns += NdNowNs() - t0;
}

// GetOrCreatePipeline: a pipeline key whose early tests S-EFT granted (the sun-family, depth-off case).
void Gta4NativeGraphicsSystem::N5NoteSeftKey() {
  if (n5_) ++n5_->c.seft_keys;
}
// GetOrCreatePipeline: a sun-family lookup S-EFT refused because its EFT module pair is not pure.
void Gta4NativeGraphicsSystem::N5NoteSeftImpure() {
  if (n5_) ++n5_->c.seft_impure;
}

// GetOrCreateDrawPipeline while n5_seft_capture_ is set (O-SEFT's A = 1 / B = 2): the lookup runs as usual (capture
// off inside it) and, for the sampled command, the bound pipeline's key is read back from native_pipelines_ (a linear
// search: one sample every gta4_quest_n5_oracle frames, oracle runs only). A pipeline from another cache (C1a /
// geometry variants) is "not found": the sample is INVALID, never a PASS.
VkPipeline Gta4NativeGraphicsSystem::N5CapturePipeline(const NativeCommand& command, uint32_t primitive_type,
                                                       const NativeRenderingTarget& target,
                                                       uint32_t user_pointer_stride, bool primitive_restart_enable) {
  const uint8_t side = n5_seft_capture_;
  n5_seft_capture_ = 0;
  const VkPipeline pipeline =
      GetOrCreateDrawPipeline(command, primitive_type, target, user_pointer_stride, primitive_restart_enable, false);
  n5_seft_capture_ = side;
  if (!n5_ || &command != n5_->o.cmd) return pipeline;
  N5State::Oracle::Facts& f = side == 2 ? n5_->o.fb : n5_->o.fa;
  f.seen = true;
  f.found = false;
  if (pipeline) {
    for (const auto& [key, entry] : native_pipelines_) {
      if (entry.pipeline != pipeline) continue;
      f.found = true;
      f.key = key;
      break;
    }
  }
  return pipeline;
}

// ------------------------------------------------------------------------------------------------- census ----
// NfgCensusPlan (gta4_quest_nfg_census; the plan and the records of this frame): the step-0 lamp / emissive / a813
// fields (step 0.2).
void Gta4NativeGraphicsSystem::N5CensusPlan(const std::vector<NativeCommand*>& commands) {
  NfgState& s = *nfg_;
  quest_n5::N5CensusAcc& acc = s.census_w.n5;
  const quest_nfg::NfgFramePlan& p = s.plan;
  std::vector<quest_n5::N5Cmd> cmds;
  N5BuildCmds(commands, cmds, false);
  const quest_nfg::NfgLiteAccess access{nd_lite_view_, uint32_t(CommandType::kPresent)};
  const size_t n = std::min(cmds.size(), p.phase.size());
  const bool lite = nd_lite_view_ && nd_lite_view_->size() == cmds.size();
  // the plan's phases index the lite records: without a 1:1 view the indices may drift - the frame is left out of the
  // n5 block (counted nolite) instead of being read with shifted phases
  if (!lite || p.phase.size() != cmds.size()) {
    ++acc.nolite;
    return;
  }
  for (size_t i = 0; i < n; ++i) {
    cmds[i].light_phase = p.phase[i] == quest_nfg::kPhLight;
    if (lite && cmds[i].kind == quest_n5::N5Kind::kDraw) {
      const quest_nfg::NfgCmd c = access.at(i);
      cmds[i].writes_hdr = p.roles.hdr.Valid() && c.gm.AttachesColour(p.roles.hdr);
      // Light-phase "other" draws (not sun / light / P11 / ps41 / mark) by PS, with depth write / stencil / blend
      if (cmds[i].light_phase && NdGmFamilyOf(c.gm.ps) == kNdGmFamOther) {
        quest_n5::N5TallyHash(acc.l_other, c.gm.ps, 24);
        bool seen = false;
        for (const auto& e : acc.l_other_flags) seen |= e.first == c.gm.ps;
        if (!seen && acc.l_other_flags.size() < 24)
          acc.l_other_flags.emplace_back(c.gm.ps, uint32_t(c.gm.depth_write ? 1u : 0u) |
                                                      uint32_t(c.gm.stencil ? 2u : 0u) |
                                                      (c.gm.blend ? 4u : 0u) | (c.gm.blend0 & 0x1FFFFFFFu) << 3);
      }
    }
  }
  quest_n5::N5ScanIn in;
  in.families = REXCVAR_GET(gta4_quest_n5_families);
  in.min_lamps = REXCVAR_GET(gta4_quest_n5_min);
  in.max_segs = quest_n5::N5SegCap(REXCVAR_GET(gta4_quest_n5_segs));  // (as the dry run)
  in.clip_high = REXCVAR_GET(gta4_quest_n5_clip_high) != 0;          // (as the dry run)
  quest_n5::N5Plan plan = quest_n5::N5Scan(cmds, in);
  for (const quest_n5::N5Pair& pr : plan.pairs)
    if (pr.contrib >= p.phase.size() || p.phase[pr.contrib] != quest_nfg::kPhLight) ++plan.xcheck_miss;
  acc.AddPlan(plan);
  // emissives (the census reads the list even without the ceiling bit)
  acc.emis_draws += p.emis_draws + p.emis_refused;
  acc.emis_refused += p.emis_refused;
  if (lite) {
    uint32_t fam = 0, list_n = 0;
    const uint64_t* list = nullptr;
    N5CeilIn(&fam, &list, &list_n);
    acc.emis_link += quest_n5::N5EmisLinks(access, p, list, list_n);
    // R2: the 813.a chain after the lamp block (the last pair's contribution)
    const size_t after = plan.pairs.empty() ? SIZE_MAX : size_t(plan.pairs.back().contrib);
    const quest_n5::N5A813Event e = quest_n5::N5A813Chain(access, p, after);
    ++acc.a813[e.kind < quest_n5::kA813Count ? e.kind : 0];
    if (e.kind != quest_n5::kA813None && e.kind != quest_n5::kA813NoLamps)
      quest_n5::N5TallyHash(acc.a813_ps, uint64_t(e.kind) << 56 ^ uint64_t(e.phase) << 48 ^ (e.ps & 0xFFFFFFFFFFFFull),
                            8);
  }
}

// NfgCensusLog: the step-0 fields, appended to the census line (per frame of the window).
std::string Gta4NativeGraphicsSystem::N5CensusText(double f) {
  const quest_n5::N5CensusAcc& a = nfg_->census_w.n5;
  if (!(f > 0.0)) f = 1.0;
  const auto top = [](std::vector<std::pair<uint64_t, uint32_t>> t, size_t k, int digits) {
    std::sort(t.begin(), t.end(), [](const auto& x, const auto& y) { return x.second > y.second; });
    std::string out;
    for (size_t i = 0; i < t.size() && i < k; ++i)
      out += fmt::format("{}{:0{}X}*{}", i ? "," : "", t[i].first, digits, t[i].second);
    return out.empty() ? std::string("-") : out;
  };
  std::string l_other;
  {
    auto t = a.l_other;
    std::sort(t.begin(), t.end(), [](const auto& x, const auto& y) { return x.second > y.second; });
    for (size_t i = 0; i < t.size() && i < 12; ++i) {
      uint32_t flags = 0;
      for (const auto& e : a.l_other_flags)
        if (e.first == t[i].first) flags = e.second;
      // (flags: bit 0 depth write, 1 stencil on, 2 blend on, 3.. the slot-0 blend word's factor / op fields)
      l_other += fmt::format("{}{:016X}*{:.2f}:dw{}:st{}:bl{}:b{:08x}", i ? "," : "", t[i].first, t[i].second / f,
                             flags & 1u, flags >> 1 & 1u, flags >> 2 & 1u, flags >> 3);
    }
  }
  std::string a813;
  for (uint32_t k = 0; k < quest_n5::kA813Count; ++k)
    a813 += fmt::format("{}{}:{}", k ? "," : "", quest_n5::kA813Names[k], a.a813[k]);
  // n5_frames = the planned frames the per-frame values divide by (run_validate / n0_summary multiply by it, not
  // by the census line's frames=); sun_adjacent is a share of the LAMP frames (FUSED's gate), sun_adjacent_n =
  // its numerator / denominator
  return fmt::format(
      " n5[n5_frames={} nolite={} lamp_frames={} lamp_pairs_pf={:.2f} lamp_unpaired_pf={:.2f} lamp_unpaired_marks_pf={:.2f} "
      "lamp_vs[other,vs1,vs2,vs3,vs4,vs5,vs6]={:.1f},{:.1f},{:.1f},{:.1f},{:.1f},{:.1f},{:.1f} lamp_other_fam_pf={:.2f} "
      "lamp_other_ps={} lamp_state_bad_pf={:.2f} lamp_segs_pf={:.2f} lamp_inblock_other={} lamp_inblock_ps={} "
      "sun_adjacent={:.3f} sun_adjacent_n={}/{} lamps_gt128_frames={} lamp_xcheck_miss={} a813=[{}] a813_ps={} emis_draws_pf={:.2f} "
      "emis_link_pf={:.2f} emis_refused={} emis_list={} l_other_ps={}]",
      a.frames, a.nolite, a.lamp_frames, a.pairs / f, a.unpaired / f, a.unpaired_mark / f, a.lamp_vs[0] / f, a.lamp_vs[1] / f,
      a.lamp_vs[2] / f, a.lamp_vs[3] / f, a.lamp_vs[4] / f, a.lamp_vs[5] / f, a.lamp_vs[6] / f, a.other_family / f,
      top(a.other_ps, 4, 16), a.state_bad / f, a.segs / f, a.inblock_other, top(a.inblock_ps, 6, 16),
      a.lamp_frames ? double(a.sun_adjacent) / double(a.lamp_frames) : 0.0, a.sun_adjacent, a.lamp_frames, a.gt128, a.xcheck_miss, a813, top(a.a813_ps, 6, 16),
      a.emis_draws / f, a.emis_link / f, a.emis_refused, N5EmisCount(), l_other.empty() ? "-" : l_other);
}

// ------------------------------------------------------------------------------------------------ O-SEFT ----
// RecordNativeFrame beside N2FrameStart (n5_ exists): the frame's oracle state.
void Gta4NativeGraphicsSystem::N5FrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame) {
  (void)command_buffer;
  (void)submitted_frame;
  N5State& s = *n5_;
  if (s.o.phase == N5State::Oracle::Phase::kDone) s.o.phase = N5State::Oracle::Phase::kIdle;
  n5_seft_v_ = SIZE_MAX;
  // L: the chunks belong to the frame the prepare walk planned (n5_l.inc)
  if (n5_l_frame_ && (s.l.frame != submitted_frame || !(s.bits & quest_n5::kN5L))) {
    n5_l_frame_ = false;
    n5_l_or_frame_ = false;
    n5_l_head_ = n5_l_due_ = SIZE_MAX;
    n5_l_carrier_ = nullptr;
  }
}

// The record loop, at the sampled sun draw (n5_seft_sample_ == &queued_command): true -> the caller ends the open
// scope and calls N5SeftSeed (the twins seeded from the real colour / depth-stencil targets before A).
bool Gta4NativeGraphicsSystem::N5SeftAtDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                                            const NativeRenderingTarget& target, size_t command_index, bool diag) {
  (void)command_buffer;
  N5State& s = *n5_;
  N5State::Oracle& o = s.o;
  if (&command != o.cmd || o.phase != N5State::Oracle::Phase::kIdle) return false;
  const auto skip = [&](const char* reason) {
    ++s.c.or_skips;
    o.phase = N5State::Oracle::Phase::kDone;
    NfgLog(fmt::format("n5 seft-skip f={} reason={}", diagnostic_submitted_frame_, reason));
    return false;
  };
  if (diag) return skip("diag");
  if (o.pending) return skip("busy");
  if (!n5_seft_) return skip("seft-off");
  NativeSurfaceImage* color = target.color_surfaces[0];
  if (target.color_attachment_mask != 1u || target.is_reflection || target.samples != VK_SAMPLE_COUNT_1_BIT ||
      !color || !color->resource.image || color->format != VK_FORMAT_R16G16B16A16_SFLOAT)
    return skip("target");
  NativeSurfaceImage* depth = target.depth_stencil_attachment_active ? target.depth_surface : nullptr;
  if (!depth || !depth->resource.image || !(depth->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ||
      depth->width != color->width || depth->height != color->height)
    return skip("depth-target");
  // the twins are seeded from and A is read back from the surfaces' own images: a rename / alias that points the
  // attached view elsewhere (N2 MAT / HDR, R3 805 / 807, D2) would compare the wrong image - a false FAIL would
  // latch S-EFT off. Such a draw is not sampled.
  if (target.color_views[0] != color->resource.view) return skip("renamed-color");
  if (target.depth_view != depth->resource.view) return skip("renamed-depth");
  o.fa = {};
  o.fb = {};
  o.facts = quest_n5::kFactsAUnseen;
  o.target = target;
  o.color = color;
  o.depth = depth;
  o.w = color->width;
  o.h = color->height;
  o.ps_hash = command.pipeline_state && command.pipeline_state->pixel_shader_resource
                  ? command.pipeline_state->pixel_shader_resource->hash
                  : 0;
  o.phase = N5State::Oracle::Phase::kSeeded;
  o.late = false;
  n5_seft_v_ = command_index;
  return true;
}

// Outside any scope, before the sample's real draw (A): the twins seeded from the real HDR / depth-stencil.
void Gta4NativeGraphicsSystem::N5SeftSeed(VkCommandBuffer command_buffer) {
  N5State& s = *n5_;
  N5State::Oracle& o = s.o;
  if (o.phase != N5State::Oracle::Phase::kSeeded) return;
  const auto skip = [&](const char* reason) {
    ++s.c.or_skips;
    o.phase = N5State::Oracle::Phase::kDone;
    n5_seft_v_ = SIZE_MAX;
    NfgLog(fmt::format("n5 seft-skip f={} reason={}", diagnostic_submitted_frame_, reason));
  };
  if (!s.device) return skip("device");
  const auto& dfn = s.device->functions();
  if (!o.twin.image || o.twin.width != o.w || o.twin.height != o.h || o.twin.format != o.color->format) {
    nd_dr::DestroyImage(s.device, o.twin);
    if (!nd_dr::CreateImage(s.device, o.color->format, VK_IMAGE_ASPECT_COLOR_BIT, o.w, o.h, o.twin))
      return skip("scratch");
  }
  const VkImageAspectFlags ds_aspect =
      o.depth->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
  if (!o.dtwin.image || o.dtwin.width != o.w || o.dtwin.height != o.h || o.dtwin.format != o.depth->format) {
    nd_dr::DestroyImage(s.device, o.dtwin);
    if (!nd_dr::CreateImage(s.device, o.depth->format, ds_aspect, o.w, o.h, o.dtwin)) return skip("depth-scratch");
  }
  o.part = NdLaAlign(VkDeviceSize(o.w) * o.h * kN5OracleBpp, 256);
  const VkDeviceSize consume = 4 * o.part;
  const VkDeviceSize need = consume + 64;
  if (o.buffer.buffer && o.buffer.capacity < need) {
    DestroyNativeUploadBuffer(o.buffer);
    o.buffer = NativeUploadBuffer{};
  }
  if (!o.buffer.buffer) {
    if (!CreateNativeUploadBuffer(need, o.buffer, true)) {
      o.buffer = NativeUploadBuffer{};
      return skip("buffer");
    }
    o.coherent = (s.device->memory_types().host_coherent & (1u << o.buffer.memory_type)) != 0;
  }
  // Dead skip: consume the twins before their seed copies (nd_dual_record.inc)
  nd_dr::ConsumeTexel(dfn, command_buffer, o.twin, o.buffer.buffer, consume);
  nd_dr::ConsumeTexel(dfn, command_buffer, o.dtwin, o.buffer.buffer, consume + 16);
  const NativeImageLayoutSynchronization cs = ImageLayoutSynchronization(o.color->layout, VK_IMAGE_ASPECT_COLOR_BIT);
  nd_dr::Seed(dfn, command_buffer, o.color->resource.image, o.color->layout, cs.stages, cs.access,
              VK_IMAGE_ASPECT_COLOR_BIT, o.twin);
  const NativeImageLayoutSynchronization ds = ImageLayoutSynchronization(o.depth->layout, o.dtwin.aspect);
  nd_dr::Seed(dfn, command_buffer, o.depth->resource.image, o.depth->layout, ds.stages, ds.access, o.dtwin.aspect,
              o.dtwin);
  n5_seft_capture_ = 1;  // (A, the real draw, is recorded next: its pipeline facts)
}

// Outside any scope, at the first command after the sample's real draw (or at the frame end): B and the readback.
// B = the same draw replayed with S-EFT off (the stock LATE module: the lookup context drops the n5_seft key bit) into
// the twins; control (neg 1): B with stencil reference 2 (the complement of EQUAL 1 mask 1) - must differ.
void Gta4NativeGraphicsSystem::N5SeftV(VkCommandBuffer command_buffer) {
  n5_seft_v_ = SIZE_MAX;
  n5_seft_sample_ = nullptr;
  n5_seft_capture_ = 0;  // (A's lookup is over)
  if (!n5_) return;
  N5State& s = *n5_;
  N5State::Oracle& o = s.o;
  if (o.phase != N5State::Oracle::Phase::kSeeded || !o.cmd) return;
  o.phase = N5State::Oracle::Phase::kDone;
  const auto skip = [&](const char* reason) {
    ++s.c.or_skips;
    NfgLog(fmt::format("n5 seft-skip f={} reason={}", diagnostic_submitted_frame_, reason));
  };
  if (o.twin.layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ||
      o.dtwin.layout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
    return skip("no-seed");
  const auto& dfn = s.device->functions();
  NativeCommand& command = const_cast<NativeCommand&>(*o.cmd);
  const bool control = (s.bits & quest_n5::kN5Neg) && s.neg == 1;
  NdDrHooks hooks;
  NdDrSuspendHooks(hooks);
  NativeRenderingTarget t = o.target;
  t.color_views[0] = o.twin.view;
  t.depth_view = o.dtwin.view;
  VkRenderingAttachmentInfo colour{};
  colour.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  colour.imageView = o.twin.view;
  colour.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  colour.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  colour.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingAttachmentInfo depth = colour;
  depth.imageView = o.dtwin.view;
  depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea = {{0, 0}, {t.width, t.height}};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &colour;
  if (o.dtwin.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) info.pDepthAttachment = &depth;
  if (o.dtwin.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) info.pStencilAttachment = &depth;
  dfn.vkCmdBeginRendering(command_buffer, &info);
  const uint64_t binding_id = command.quest_binding_id;
  const uint32_t ref = command.fixed_function_state.stencil_reference;
  const uint32_t back_ref = command.fixed_function_state.back_stencil_reference;
  if (control) {
    command.fixed_function_state.stencil_reference = 2;
    command.fixed_function_state.back_stencil_reference = 2;
  }
  command.quest_binding_id = ++quest_next_binding_id_;
  const bool seft = n5_seft_;
  n5_seft_ = false;  // (the stock late module: GetOrCreatePipeline's rule and the lookup context without S-EFT)
  n5_seft_capture_ = 2;  // (B's pipeline facts)
  bool recorded = false;
  if (command.type == CommandType::kDrawPrimitive)
    recorded = RecordPrimitive(command_buffer, command, t.width, t.height, t, recording_resources_);
  else if (command.type == CommandType::kDrawPrimitiveUp)
    recorded = RecordPrimitiveUp(command_buffer, command, t.width, t.height, t, recording_resources_);
  else if (command.type == CommandType::kDrawIndexedPrimitive)
    recorded = RecordIndexedPrimitive(command_buffer, command, t.width, t.height, t, recording_resources_);
  n5_seft_capture_ = 0;
  n5_seft_ = seft;
  {
    // the per-sample proof: A early, B late, the same key but for early_fragment_tests
    NativePipelineKey a_key = o.fa.key;
    a_key.early_fragment_tests = o.fb.key.early_fragment_tests;
    o.facts = quest_n5::N5SeftFactsVerdict(o.fa.seen, o.fa.found, o.fa.key.early_fragment_tests, o.fb.seen,
                                           o.fb.found, o.fb.key.early_fragment_tests, a_key == o.fb.key);
  }
  command.fixed_function_state.stencil_reference = ref;
  command.fixed_function_state.back_stencil_reference = back_ref;
  command.quest_binding_id = binding_id;
  dfn.vkCmdEndRendering(command_buffer);
  NdDrRestoreHooks(hooks);
  if (!recorded) return skip("replay-failed");
  // Readback: A (the real HDR after the real draw) and B (the twin), left then right.
  NativeSurfaceImage& real = *o.color;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(real.layout, VK_IMAGE_ASPECT_COLOR_BIT);
  NdLaBarrier(dfn, command_buffer, real.resource.image, VK_IMAGE_ASPECT_COLOR_BIT, real.layout,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sync.stages, sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_READ_BIT);
  NdLaBarrier(dfn, command_buffer, o.twin.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  o.eyes = 0;
  for (uint32_t eye = 0; eye < 2; ++eye) {
    const VkImage images[2] = {real.resource.image, o.twin.image};
    bool ok = true;
    for (uint32_t side = 0; side < 2 && ok; ++side) {
      VkImage image = images[side];
      uint32_t layer = 0;
#if REX_PLATFORM_ANDROID
      if (eye == 1) image = quest_stereo::RightEye(images[side], &layer);
#else
      if (eye == 1) image = VK_NULL_HANDLE;
#endif
      if (!image) {
        ok = false;
        break;
      }
      VkBufferImageCopy copy{};
      copy.bufferOffset = (eye * 2 + side) * o.part;
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
      copy.imageExtent = {o.w, o.h, 1};
      dfn.vkCmdCopyImageToBuffer(command_buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, o.buffer.buffer, 1,
                                 &copy);
    }
    if (ok) o.eyes |= 1u << eye;
  }
  NdLaBarrier(dfn, command_buffer, real.resource.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              real.layout, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, sync.stages, sync.access);
  o.twin.layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  VkMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0,
                           nullptr, 0, nullptr);
  if (!o.eyes) return skip("no-eyes");
  o.pending = true;
  o.slot = active_frame_slot_;
  o.latch = s.latch_count;
  o.rb_frame = uint32_t(diagnostic_submitted_frame_);
  o.rb_late = o.late;
  o.rb_facts = o.facts;
  o.neg = control ? 1u : 0u;
  ++s.c.or_samples;
}

// After the record loop (beside N2EndFrame): a sample whose B was not reached runs it now (late=1).
void Gta4NativeGraphicsSystem::N5EndFrame(VkCommandBuffer command_buffer) {
  N5State& s = *n5_;
  if (s.o.phase == N5State::Oracle::Phase::kSeeded) {
    s.o.late = true;
    N5SeftV(command_buffer);
  }
  n5_seft_v_ = SIZE_MAX;
  n5_seft_sample_ = nullptr;
  n5_seft_capture_ = 0;
  N5LEndFrame(command_buffer);  // (L: O-N5's V if the tail was the last command; the frame's cursors off)
}

// NfgFrameExit (also on an early return): nothing of the recorded frame stays armed.
void Gta4NativeGraphicsSystem::N5FrameExit() {
  n5_seft_v_ = SIZE_MAX;
  n5_seft_sample_ = nullptr;
  n5_seft_capture_ = 0;
  n5_dry_frame_ = false;
  if (n5_ && n5_->o.phase == N5State::Oracle::Phase::kSeeded) n5_->o.phase = N5State::Oracle::Phase::kDone;
  // L: nothing of the recorded frame stays armed (an O-N5 sample not compared is dropped: its V never ran)
  n5_l_frame_ = false;
  n5_l_or_frame_ = false;
  n5_l_head_ = n5_l_due_ = SIZE_MAX;
  n5_l_carrier_ = nullptr;
  n5_l_rec_ = nullptr;
  n5_bind_ = n5_bind_used_ = false;
  if (n5_) {
    if (n5_->l.lo.armed_v) ++n5_->c.l_v_drop;  // (an armed O-N5 V that never ran - must-zero, the n5 line's vz=)
    n5_->l.lo.armed_v = n5_->l.lo.seeded = false;
    n5_->l.rec_facts = n5_->l.rec_hash = false;
  }
}

// CompleteNativeFrameSlot: O-SEFT's compare (both eyes) after the slot fence.
void Gta4NativeGraphicsSystem::N5OnSlotCompleted(uint32_t slot) {
  N5State& s = *n5_;
  N5LOnSlotCompleted(slot);  // (L: O-N5's verdicts, n5_l.inc)
  N5State::Oracle& o = s.o;
  if (!o.pending || slot != o.slot || s.latch_count == o.latch || !o.buffer.mapping) return;
  o.pending = false;
  if (!o.coherent && s.device) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = o.buffer.memory;
    range.size = VK_WHOLE_SIZE;
    s.device->functions().vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
  }
  const bool control = o.neg != 0;
  // a sample whose A / B pipelines do not differ by early tests alone proves nothing: INVALID
  const uint8_t facts = o.rb_facts < quest_n5::kFactsCount ? o.rb_facts : uint8_t(quest_n5::kFactsAUnseen);
  bool fail = false;
  for (uint32_t e = 0; e < 2; ++e) {
    if (!(o.eyes & (1u << e))) continue;
    const uint8_t* a = o.buffer.mapping + (e * 2 + 0) * o.part;
    const uint8_t* b = o.buffer.mapping + (e * 2 + 1) * o.part;
    const quest_n5::N5Diff d = quest_n5::N5CompareImages(a, b, o.w, o.h, kN5OracleBpp);
    const quest_n5::N5Verdict v =
        facts == quest_n5::kFactsOk ? quest_n5::N5SeftVerdict(d, control) : quest_n5::kVInvalid;
    s.c.seft.Add(v, e);
    fail |= v == quest_n5::kVFail;
    NfgLog(fmt::format("n5 seft-sample f={} eye={} ps={:016X} px={} diff={} first={} bbox={} late={} neg={} "
                       "eft={}/{} var={:#x}/{:#x} facts={} verdict={}",
                       o.rb_frame, e ? "R" : "L", o.ps_hash, d.px, d.diff,
                       d.first < 0 ? std::string("-") : fmt::format("{},{}", d.first % o.w, d.first / o.w),
                       d.diff ? fmt::format("{},{},{},{}", d.x0, d.y0, d.x1 + 1, d.y1 + 1) : std::string("-"),
                       o.rb_late ? 1 : 0, o.neg, o.fa.found ? int(o.fa.key.early_fragment_tests) : -1,
                       o.fb.found ? int(o.fb.key.early_fragment_tests) : -1, o.fa.key.nd_light_variant,
                       o.fb.key.nd_light_variant, quest_n5::kFactsNames[facts], quest_n5::kVerdictNames[v]));
  }
  if (fail) {
    s.failed |= quest_n5::kN5Seft | quest_n5::kN5Oracle | quest_n5::kN5Neg;
    NfgLog("n5 O-SEFT FAIL: S-EFT latched off until gta4_quest_n5 changes (an exactness break: report it)");
  }
}

// NfgOnSlotCompleted (the frame bracket's GPU time): N5's own trip (it only records; the next latch refuses).
void Gta4NativeGraphicsSystem::N5OnFrameGpu(double ms) {
  N5State& s = *n5_;
  ++s.c.gpu_n;
  s.c.gpu_sum += ms;
  s.gpu_max = std::max(s.gpu_max, ms);
  if (!(s.bits & quest_n5::kN5Work) || s.tripped) return;  // (D's live arm carries kN5L - work)
  if (!s.trip.Feed(ms)) return;
  ++s.c.trips;
  if (s.d_live) ++s.d.acc.trips;
  s.tripped = s.cvar;
  NfgLog(fmt::format("n5 trip: frame GPU {:.2f} ms (median {:.2f} ms, floor {:.0f} ms, abs {:.0f} ms) -> bits {:#x} "
                     "({}) dropped from the next frame until gta4_quest_n5 changes",
                     ms, s.trip.last_median, s.trip.floor_ms, s.trip.abs_ms, s.LBits(), quest_n5::N5BitsText(s.LBits())));
}

void Gta4NativeGraphicsSystem::N5WindowReset() {
  if (!n5_) return;
  N5State& s = *n5_;
  s.w0 = s.c;
  s.gpu_max = 0.0;
  s.plan_ns_max = 0;
  s.build_ns_max = 0;
  s.plan_hist = {};
  s.l_list_max_ns = 0;
  s.l_rec_max_ns = 0;
  s.g7_min = 1e30;
  s.g7_sum = 0.0;
  s.g7_ins_min = 0.0;
  s.clip = {};
  s.state = {};
}

void Gta4NativeGraphicsSystem::N5Log(double seconds) {
  N5State& s = *n5_;
  if (!s.bits && !s.last_logged && !s.cvar) {
    N5WindowReset();
    return;
  }
  s.last_logged = s.LBits();
  {
    auto& w=s.cxw;
    NfgLog(fmt::format("CXCON mode={} f={} draws={} calls={} touched={} active={} listed={} cones={} refs={} drop={} "
                       "drop6={} z={} zdrop={} nonempty={} empty={} bad={} skipped={} neg={} stop={} us={:.2f}/{:.2f}",
                       w.mode,w.frames,w.draws,w.calls,w.touched,w.active,w.listed,w.cones,w.refs,w.drop,
                       w.drop6,w.z,w.zdrop,w.nonempty,w.empty,w.bad,w.skipped,w.neg,s.cxstop?1:0,
                       1e-3*double(w.ns)/std::max(1u,w.calls),1e-3*double(w.max_ns)));
    uint32_t mode=w.mode; w={};w.mode=mode;
  }
  // (S0) D's window: the n5d-plan line (n5_plan.h N5DAcc::Text; run_validate parse_n5d_plan), then a fresh one
  if ((s.bits & quest_n5::kN5D) || s.d.acc.plans) {
    NfgLog(s.d.acc.Text());
    // (BAKE pilot) the bake line (quest/bake/bake_field.h): mode, field, frames with the field, field lamps matched per
    // such frame, frames given up for a LEFT field lamp, the done chunks' baked pairs / role commands / commands really
    // skipped (gate: skip == cmds), field draws, draws lost after B (no shared block), head refusals, recorder cost;
    // (STATIC LAMPS Quest 3) ls= the live field's switch: row, or prop0 / prop1 (debug.gta4.lamp_static, which also
    // prints the line with mode=0: the price's arm A proves its OFF by a line, not by a missing one)
    if (const quest_n5::N5DAcc& a = s.d.acc; a.bk_frames || quest_bake::BakeMode() || quest_bake::LampStaticProp() >= 0) {
      const double fr = a.bk_frames ? double(a.bk_frames) : 1.0;
      NfgLog(fmt::format("bake: mode={} field={} frames={} matched_pf={:.2f} left_frames={} left={} chunks "
                         "plan={} cmds={} skip={} skip_pf={:.2f} drawn={} only={} lost={} sc_mixed={} "
                         "refused[empty,qempty,field,ray,objects,pipe,alloc,shared]={},{},{},{},{},{},{},{} rec_us={:.1f} "
                         "resident_pf={:.1f} wgain={:.3f} gens={} ls={}",
                         quest_bake::BakeMode(), quest_bake::BakeFieldStatus(), a.bk_frames, double(a.bk_matched) / fr,
                         a.bk_left_frames, a.bk_left, a.x_bake_plan, a.x_bake_cmds, a.x_bake_skip,
                         double(a.x_bake_skip) / fr, a.bk_drawn, a.bk_only, a.bk_lost, a.bk_sc_mixed, a.bk_refuse[0], a.bk_refuse[1],
                         a.bk_refuse[2], a.bk_refuse[3], a.bk_refuse[4], a.bk_refuse[5], a.bk_refuse[6],
                         a.bk_refuse[7], a.bk_drawn ? double(a.bk_rec_ns) / 1000.0 / double(a.bk_drawn) : 0.0,
                         double(a.bk_lamps) / fr, a.bk_wgain_sum / fr, a.bk_gens,
                         quest_lamp_static::SourceTag(quest_bake::LampStaticProp())));
    }
    // (n5res) the XL class's engagement line, only while gta4_quest_n5d_xl != 0
    if (const uint32_t xl = REXCVAR_GET(gta4_quest_n5d_xl))
      NfgLog(s.d.acc.XlText(xl, !s.l.d_module ? "none" : s.l.d_module_xl ? "xl" : "v2"));
    s.d.acc = quest_n5::N5DAcc{};
  }
  {
    // the vertex-buffer check's verdicts not logged yet (the first 8 distinct of the process; n5.inc N5MeshOf): the
    // device's numbers of the lamp meshes (the unit mesh's dump: records, zero records, the |v| range, the fp32 model's
    // worst |u| against kNdLaPointUBound)
    N5MeshLogTable& t = N5MeshLogs();
    std::lock_guard<std::mutex> lock(t.mutex);
    for (uint32_t i = 0; i < t.n; ++i) {
      N5MeshLogTable::Entry& e = t.e[i];
      if (e.logged) continue;
      e.logged = true;
      const quest_ndla::NdLaMeshStats& m = e.stats;
      static constexpr const char* kVerdict[] = {"unv", "ok", "bad"};
      NfgLog(fmt::format(
          "n5 lamp-mesh verdict={} why={} type={:#x} size={} first={} stride={} gen={} hash={:016x} verts={} zero={} "
          "vmin={:.9g} vmax={:.9g} umax={:.9g} ubound={:.9g} bad={}:{:.9g},{:.9g},{:.9g}",
          kVerdict[m.verdict < 3 ? m.verdict : 0], kN5MeshWhyNames[m.why < kN5MeshWhyCount ? m.why : 0], e.key.type,
          e.key.res ? e.key.size : 0, e.key.first, e.key.stride, e.key.res ? e.key.gen : 0, e.key.hash, m.verts,
          m.zero, m.vmin, m.vmax, m.umax, quest_ndla::kNdLaPointUBound,
          m.bad_index == UINT32_MAX ? -1 : int64_t(m.bad_index), m.bad[0], m.bad[1], m.bad[2]));
    }
  }
  {
    // the unit hulls built for G7 (the first 8 distinct lamp draws of the process; N5HullOf): the same VB fields,
    // then the hull's - and the one-shot dump of the first 2 (the host recomputes: g7_hull.py --dump)
    N5HullLogTable& t = N5HullLogs();
    std::lock_guard<std::mutex> lock(t.mutex);
    for (uint32_t i = 0; i < t.n; ++i) {
      N5HullLogTable::Entry& e = t.e[i];
      if (e.logged) continue;
      e.logged = true;
      const quest_ndla::NdLaMeshStats& m = e.vb;
      const quest_ndla::NdLaHull& h = e.hull;
      static constexpr const char* kVerdict[] = {"unv", "ok", "bad"};
      const char* hwhy = e.key.lwhy ? kN5MeshWhyNames[e.key.lwhy < kN5MeshWhyCount ? e.key.lwhy : 0]
                                    : quest_ndla::kNdLaHullWhy[h.why < quest_ndla::kHullWhyCount ? h.why : 0];
      NfgLog(fmt::format(
          "n5 lamp-mesh verdict={} why={} type={:#x} size={} first={} stride={} gen={} hash={:016x} verts={} zero={} "
          "vmin={:.9g} vmax={:.9g} umax={:.9g} ubound={:.9g} bad={}:{:.9g},{:.9g},{:.9g} hull={} hwhy={} prim={} "
          "indexed={} start={} count={} base={} restart={} ridx={} index32={} ibgen={} ibsize={} prims={} faces={} "
          "uniq={} fetched={} closed={} winding={:.9g} insphere={:.9g} tri_min={:.9g} hvmin={:.9g} hvmax={:.9g}",
          kVerdict[m.verdict < 3 ? m.verdict : 0], quest_ndla::kNdLaMeshWhy[m.why < 7 ? m.why : 0], e.key.type,
          e.key.size, e.key.first, e.key.stride, e.key.gen, e.key.hash, m.verts, m.zero, m.vmin, m.vmax, m.umax,
          quest_ndla::kNdLaPointUBound, m.bad_index == UINT32_MAX ? -1 : int64_t(m.bad_index), m.bad[0], m.bad[1],
          m.bad[2], h.verdict == quest_ndla::kMeshOk ? "ok" : "unv", hwhy, e.key.prim, e.key.indexed, e.key.start,
          e.key.count, e.key.base, e.key.restart, e.key.ridx, e.key.index32, e.key.ib_gen, e.key.ib_size, h.prims,
          h.faces, h.uniq, h.fetched, h.closed ? 1 : 0, h.winding, h.insphere, h.tri_min, h.vmin, h.vmax));
      if (!e.dump) continue;
      const uint32_t id = i;
      NfgLog(fmt::format("n5 lamp-mesh-dump id={} part=hdr vb_size={} vb_off={} vb_bytes={} first={} stride={} "
                         "comps={} "
                         "indexed={} index32={} mask={:#x} base={} start={} count={} prim={} restart={} ridx={} "
                         "ib_bytes={} insphere={:.9g} verdict={} hwhy={}",
                         id, e.key.size, e.vb_off, e.vb_dump.size(), e.key.first, e.key.stride, e.comps, e.key.indexed,
                         e.key.index32, xenos::kVertexIndexMask, e.key.base, e.key.start, e.key.count, e.key.prim,
                         e.key.restart, e.key.ridx, e.ib_dump.size(), h.insphere,
                         h.verdict == quest_ndla::kMeshOk ? "ok" : "unv", hwhy));
      static constexpr char kHex[] = "0123456789abcdef";
      for (const auto* part : {&e.vb_dump, &e.ib_dump}) {
        for (size_t off = 0; off < part->size(); off += 256) {
          std::string hex;
          const size_t n = std::min<size_t>(256, part->size() - off);
          hex.reserve(n * 2);
          for (size_t b = 0; b < n; ++b) {
            hex.push_back(kHex[(*part)[off + b] >> 4]);
            hex.push_back(kHex[(*part)[off + b] & 15]);
          }
          NfgLog(fmt::format("n5 lamp-mesh-dump id={} part={} off={} hex={}", id, part == &e.vb_dump ? "vb" : "ib",
                             off, hex));
        }
      }
      e.vb_dump.clear();
      e.vb_dump.shrink_to_fit();
      e.ib_dump.clear();
      e.ib_dump.shrink_to_fit();
    }
  }
  const N5State::Counters& c = s.c;
  const N5State::Counters& w = s.w0;
  const auto d = [](uint64_t a, uint64_t b) { return a - b; };
  std::string refused;
  for (uint32_t r = 0; r < quest_n5::kRfCount; ++r)
    if (s.refused[r])
      refused += fmt::format("{}{}:{:#x}", refused.empty() ? "" : ",", quest_n5::kRefuseNames[r], s.refused[r]);
  std::string why, hwhy, raster, clip, state;
  for (uint32_t i = 0; i < quest_n5::kWhyCount; ++i) why += fmt::format("{}{}", i ? "," : "", c.why[i] - w.why[i]);
  // the head refusals (lamps of chunks the plan + record time admitted, refused at the head or capped) and the
  // record-time raster refusals by field, apart from why[]
  for (uint32_t i = 0; i < quest_n5::kWhyCount; ++i)
    if (c.hwhy[i] - w.hwhy[i])
      hwhy += fmt::format("{}{}:{}", hwhy.empty() ? "" : ",", quest_n5::kWhyNames[i], c.hwhy[i] - w.hwhy[i]);
  for (uint32_t i = 1; i < quest_n5::kRasterCount; ++i)
    if (c.raster[i] - w.raster[i])
      raster += fmt::format("{}{}:{}", raster.empty() ? "" : ",", quest_n5::kRasterNames[i], c.raster[i] - w.raster[i]);
  for (uint32_t i = 0; i < quest_n5::kClipCount; ++i) clip += fmt::format("{}{}", i ? "," : "", s.clip[i]);
  for (uint32_t i = 0; i < quest_n5::kStCount; ++i)
    if (s.state[i]) state += fmt::format("{}{}:{}", state.empty() ? "" : ",", quest_n5::kStateNames[i], s.state[i]);
  const uint64_t frames = d(c.frames, w.frames);
  const uint64_t dry = d(c.dry_frames, w.dry_frames);
  const double fd = dry ? double(dry) : 1.0;
  const uint64_t plans = d(c.plans, w.plans);
  const uint64_t gpu_n = d(c.gpu_n, w.gpu_n);
  const uint64_t g7n = d(c.g7_n, w.g7_n);
  quest_n5::N5Tally seft;
  for (uint32_t v = 0; v < quest_n5::kVCount; ++v) seft.n[v] = c.seft.n[v] - w.seft.n[v];
  for (uint32_t e = 0; e < 2; ++e) {
    seft.eye[e] = c.seft.eye[e] - w.seft.eye[e];
    seft.pass_eye[e] = c.seft.pass_eye[e] - w.seft.pass_eye[e];
    seft.ok_eye[e] = c.seft.ok_eye[e] - w.seft.ok_eye[e];
  }
  // L (n5_l.inc): per frame of the window (f), the share of the planned lamps drawn natively, the tiles, the list cost
  quest_n5::N5LTally lt;
  for (uint32_t v = 0; v < quest_n5::kLvCount; ++v) lt.n[v] = c.l_tally.n[v] - w.l_tally.n[v];
  for (uint32_t e = 0; e < 2; ++e) {
    lt.eye[e] = c.l_tally.eye[e] - w.l_tally.eye[e];
    lt.pass_eye[e] = c.l_tally.pass_eye[e] - w.l_tally.pass_eye[e];
    lt.ok_eye[e] = c.l_tally.ok_eye[e] - w.l_tally.ok_eye[e];
  }
  lt.strict_pass = c.l_tally.strict_pass - w.l_tally.strict_pass;
  const double ff = frames ? double(frames) : 1.0;
  const uint64_t l_lamps = d(c.l_lamps, w.l_lamps), l_title = d(c.l_title, w.l_title);
  const uint64_t l_lists = d(c.l_tiles_lists, w.l_tiles_lists), l_eye = d(c.l_tiles_eye, w.l_tiles_eye);
  const uint64_t l_rec_n = d(c.l_rec_n, w.l_rec_n);
  const uint64_t mask_other = d(c.l_mask_other, w.l_mask_other);
  const std::string l_text = fmt::format(
      " l[frames={},chunks_pf={:.2f},lamps_pf={:.2f},title_pf={:.2f},share={:.3f},missed={},rec_failed={},"
      "bind_failed={},arena_failed={},pipes={},pipe_failed={},skip_mismatch={},stamped_pf={:.2f},skipped_pf={:.2f},"
      "rec_pf={:.2f},rec_us={:.1f},rec_us_max={:.1f},bins_used={},bins_off={},bins_range={},bins_neg={},"
      "chunk_cap={},range_mismatch={},vrs={},or_vrs={},temporal={},depth_range={},or_adjacent={},mask_rgb={},"
      "mask_other={},unbound={},sc_override={},list_pf={:.2f},rec_try_pf={:.2f}]",
      d(c.l_frames, w.l_frames), d(c.l_chunks, w.l_chunks) / ff, l_lamps / ff, l_title / ff, (l_lamps + l_title) ? double(l_lamps) / double(l_lamps + l_title) : 0.0,
      d(c.l_missed, w.l_missed), d(c.l_rec_failed, w.l_rec_failed), d(c.l_bind_failed, w.l_bind_failed),
      d(c.l_arena_failed, w.l_arena_failed), d(c.l_pipes, w.l_pipes), d(c.l_pipe_failed, w.l_pipe_failed),
      d(c.l_skip_mismatch, w.l_skip_mismatch), d(c.l_stamped, w.l_stamped) / ff, d(c.l_skipped, w.l_skipped) / ff, d(c.l_rec, w.l_rec) / ff,
      l_rec_n ? double(d(c.l_rec_ns, w.l_rec_ns)) / double(l_rec_n) / 1000.0 : 0.0, double(s.l_rec_max_ns) / 1000.0,
      d(c.l_bins_used, w.l_bins_used), d(c.l_bins_off, w.l_bins_off), d(c.l_bins_range, w.l_bins_range),
      d(c.l_bins_neg, w.l_bins_neg), d(c.l_chunk_cap, w.l_chunk_cap), d(c.l_range_mismatch, w.l_range_mismatch),
      d(c.l_vrs, w.l_vrs), d(c.l_or_vrs, w.l_or_vrs), d(c.l_temporal, w.l_temporal), d(c.l_depth_range, w.l_depth_range),
      d(c.l_or_adjacent, w.l_or_adjacent), d(c.l_mask_rgb, w.l_mask_rgb), mask_other, d(c.l_unbound, w.l_unbound),
      d(c.l_sc_override, w.l_sc_override), d(c.l_list_n, w.l_list_n) / ff, l_rec_n / ff) +
      // (kRfMat retired) L's native chunks on N2-MAT renamed / not-renamed frames (n5_l.inc N5AtHead)
      fmt::format(" mat=live:{},dual:{},nos5:{}", d(c.l_mat_live, w.l_mat_live), d(c.l_mat_dual, w.l_mat_dual),
                  d(c.l_mat_nos5, w.l_mat_nos5)) +
      // (O-N5 V zero) V samples dropped unrun, zero-area re-records refused (live + V), V's fresh pipelines, the
      // sentinel per compared eye (ok / miss / off / unseen), the fence-time checks that failed (list / VS bank /
      // shared block bytes, the stage 4 / 5 page slots); must-zero: drop, miss, list, vs, sh, slot
      fmt::format(" vz=drop:{},zsc:{},fresh:{},sent_ok:{},sent_miss:{},sent_off:{},sent_unseen:{},list:{},vs:{},sh:{},"
                  "slot:{}",
                  d(c.l_v_drop, w.l_v_drop), d(c.l_zsc, w.l_zsc), d(c.l_v_fresh, w.l_v_fresh),
                  d(c.l_sent_ok, w.l_sent_ok), d(c.l_sent_miss, w.l_sent_miss), d(c.l_sent_off, w.l_sent_off),
                  d(c.l_sent_unseen, w.l_sent_unseen), d(c.l_v_list_bad, w.l_v_list_bad),
                  d(c.l_v_vs_bad, w.l_v_vs_bad), d(c.l_v_sh_bad, w.l_v_sh_bad), d(c.l_v_slot_bad, w.l_v_slot_bad));
  // the plan's cost split and register sources, the spatial latch, the footprints, fam by family, clip low
  std::string fam_split;
  for (size_t k = 0; k < c.fam_split.size(); ++k)
    fam_split += fmt::format("{}{}", k ? "," : "", c.fam_split[k] - w.fam_split[k]);
  const double fp_plans = plans ? double(plans) : 1.0;
  // the plans that walked themselves, by reason (off / tmp / rst / part / mis / distrust)
  std::string wk_fb;
  for (uint32_t k = 0; k < kN5WkFbCount; ++k)
    wk_fb += fmt::format("{}{}:{}", k ? "," : "", kN5WkFbNames[k], c.wk_fb[k] - w.wk_fb[k]);
  const std::string plan_text = fmt::format(
      " plan_split=build:{:.0f},scan:{:.0f},cmds:{:.0f},build_max:{:.0f} "
      "bank=ring:{},mat:{},host:{},delta:{},zero:{},mz:{} "
      "latch=known:{},unknown:{},spared:{} fp=known:{},unbounded:{},unread:{} fam_split[ps4,ps5,ps6,ps9,other]={} "
      "low[cone,point]={},{} max_segs={} clip_high={},src:{},why:{} clip_k={:.6g},tight:{},loose:{},unv:{},bad:{},"
      "flip:{},hi2slab:{},lo2slab:{},lo2hi:{} plan_p90={:.0f} wk=used:{},{},chk:{},chk_mis:{},pairs:{},redo:{},pair_us:{:.1f},"
      "wk_us:{:.1f},facts_mis:{}",
      double(d(c.build_ns, w.build_ns)) / fp_plans / 1000.0,
      double(d(c.plan_ns, w.plan_ns) - d(c.build_ns, w.build_ns)) / fp_plans / 1000.0,
      double(d(c.cmds_scanned, w.cmds_scanned)) / fp_plans, double(s.build_ns_max) / 1000.0,
      d(c.bank_ring, w.bank_ring),
      d(c.bank[quest_n5::kN5BankMat], w.bank[quest_n5::kN5BankMat]),
      d(c.bank[quest_n5::kN5BankHost], w.bank[quest_n5::kN5BankHost]),
      d(c.bank[quest_n5::kN5BankDelta], w.bank[quest_n5::kN5BankDelta]),
      d(c.bank[quest_n5::kN5BankZero], w.bank[quest_n5::kN5BankZero]),
      d(c.bank[quest_n5::kN5BankFail], w.bank[quest_n5::kN5BankFail]), d(c.latch_src_known, w.latch_src_known),
      d(c.latch_src_unknown, w.latch_src_unknown), d(c.latch_spared, w.latch_spared), d(c.fp_known, w.fp_known),
      d(c.fp_unbounded, w.fp_unbounded), d(c.fp_unread, w.fp_unread), fam_split, d(c.low_cone, w.low_cone),
      d(c.low_point, w.low_point), s.max_segs, s.clip_high, d(c.clip_high_src, w.clip_high_src),
      d(c.clip_high_why, w.clip_high_why), s.clip_k, d(c.kmode[quest_n5::kN5KTight], w.kmode[quest_n5::kN5KTight]),
      d(c.kmode[quest_n5::kN5KLoose], w.kmode[quest_n5::kN5KLoose]),
      d(c.kmode[quest_n5::kN5KUnverified], w.kmode[quest_n5::kN5KUnverified]),
      d(c.kmode[quest_n5::kN5KBad], w.kmode[quest_n5::kN5KBad]), d(c.k_flip, w.k_flip), d(c.k_hi2slab, w.k_hi2slab),
      d(c.k_lo2slab, w.k_lo2slab), d(c.k_lo2hi, w.k_lo2hi), quest_n5::N5PlanHistP(s.plan_hist, 0.9),
      d(c.wk_used, w.wk_used),
      wk_fb, d(c.wk_chk, w.wk_chk), d(c.wk_mis, w.wk_mis), d(c.wk_pairs, w.wk_pairs), d(c.wk_redo, w.wk_redo),
      double(d(c.wk_pair_ns, w.wk_pair_ns)) / fp_plans / 1000.0, double(d(c.wk_est_ns, w.wk_est_ns)) / fp_plans / 1000.0,
      d(c.wk_facts_mis, w.wk_facts_mis));
  NfgLog(fmt::format(
      "n5 bits={:#x} ({}) cvar={:#x} s={:.1f} f={} live[seft,em,l]={},0,{} refused[{}] seft_frames={} seft_pipes={} "
      "seft_impure={} dry_frames={} plans={} carrier=ok:{},multi:{},none:{} latched_frames={} pairs_pf={:.2f} "
      "segs_pf={:.2f} "
      "segs_live_pf={:.2f} lamps_native_pf={:.2f} lamps_title_pf={:.2f} l_draws_pf={:.2f} why[{}]={} hwhy[{}] "
      "raster[{}] clip[{}]={} state[{}] rec_checked={} split_sc={} g7=n:{},min:{:.3f},avg:{:.3f},unsourced:{} "
      "g7h={},{},{},{},{} g7cone={} g7x=en:{},ok:{},unread:{},cone:{},reg:{},hull:{},ratio:{},ins:{:.6f}/{:.6f} "
      "g7hb={} shared=carrier "
      "tiles_pf={:.1f} "
      "union_infl={:.4f} list_us={:.0f}/{:.0f} plan_us={:.0f}/{:.0f} walk_us={:.0f}{} em[runs_pf,members_pf,saved_pf]=0,0,0 "
      "oracle[seft:{};l:{};em:-;sunn:-] or_samples={} or_skips={} neg={} a_policy={} trips={} gpu_ms={:.2f}/{:.2f} n={}{}",
      s.LBits(), quest_n5::N5BitsText(s.LBits()), s.cvar, seconds, frames, d(c.seft_frames, w.seft_frames),
      d(c.l_frames, w.l_frames), refused.empty() ? "-" : refused, d(c.seft_frames, w.seft_frames), d(c.seft_keys, w.seft_keys), d(c.seft_impure, w.seft_impure), dry, plans,
      d(c.carrier_frames, w.carrier_frames), d(c.carrier_multi, w.carrier_multi), d(c.no_carrier, w.no_carrier),
      d(c.latched_frames, w.latched_frames), d(c.pairs, w.pairs) / fd, d(c.segs, w.segs) / fd,
      d(c.segs_live, w.segs_live) / fd, d(c.lamps_native, w.lamps_native) / fd, d(c.lamps_title, w.lamps_title) / fd,
      d(c.l_draws, w.l_draws) / fd,
      "fam,vs6,cookie,clip,latch,state,views,stagemap,shared,c208,bankshort,g7,short,gt128,tile32,unpaired,carrier,"
      "scope,decode,segcap,frame,raster",
      why, hwhy.empty() ? "-" : hwhy, raster.empty() ? "-" : raster, "none,equal,slab,high_ok,low,high,regs,unknown",
      clip, state.empty() ? "-" : state,
      d(c.rec_checked, w.rec_checked), d(c.split_sc, w.split_sc), g7n, g7n ? s.g7_min : 0.0, g7n ? s.g7_sum / double(g7n) : 0.0,
      d(c.g7_unsourced, w.g7_unsourced), d(c.g7h[0], w.g7h[0]), d(c.g7h[1], w.g7h[1]), d(c.g7h[2], w.g7h[2]),
      d(c.g7h[3], w.g7h[3]), d(c.g7h[4], w.g7h[4]), d(c.g7cone, w.g7cone),
      s.g7_enforce < 2 ? s.g7_enforce : (REXCVAR_GET(gta4_quest_n5_g7) != 0 ? 1u : 0u),
      d(c.g7x[quest_n5::kG7Ok], w.g7x[quest_n5::kG7Ok]), d(c.g7x[quest_n5::kG7Unread], w.g7x[quest_n5::kG7Unread]),
      d(c.g7x[quest_n5::kG7Cone], w.g7x[quest_n5::kG7Cone]), d(c.g7x[quest_n5::kG7Reg], w.g7x[quest_n5::kG7Reg]),
      d(c.g7x[quest_n5::kG7Hull], w.g7x[quest_n5::kG7Hull]), d(c.g7x[quest_n5::kG7Ratio], w.g7x[quest_n5::kG7Ratio]),
      d(c.g7x_ins_n, w.g7x_ins_n) ? (c.g7x_ins_sum - w.g7x_ins_sum) / double(d(c.g7x_ins_n, w.g7x_ins_n)) : 0.0,
      s.g7_ins_min, d(c.g7_hull_built, w.g7_hull_built),
      l_lists ? double(d(c.l_tiles_set, w.l_tiles_set)) / double(l_lists) : 0.0,
      l_eye ? double(d(c.l_tiles_set, w.l_tiles_set)) / double(l_eye) - 1.0 : 0.0,
      d(c.l_list_n, w.l_list_n) ? double(d(c.l_list_ns, w.l_list_ns)) / double(d(c.l_list_n, w.l_list_n)) / 1000.0
                                 : 0.0,
      double(s.l_list_max_ns) / 1000.0,
      plans ? double(d(c.plan_ns, w.plan_ns)) / double(plans) / 1000.0 : 0.0,
      double(s.plan_ns_max) / 1000.0, plans ? double(d(c.walk_ns, w.walk_ns)) / double(plans) / 1000.0 : 0.0,
      plan_text, seft.Text(),
      (s.LBits() & quest_n5::kN5L) || lt.n[0] + lt.n[1] + lt.n[2] + lt.n[3] + lt.n[4] + lt.n[5] + lt.n[6] ? lt.Text()
                                                                                                    : std::string("-"),
      // (O-N5 on live B counts as L's - the same twins, compare, tally and l-sample lines)
      (s.LBits() & quest_n5::kN5L) || s.d_b ? d(c.l_or_samples, w.l_or_samples) : d(c.or_samples, w.or_samples),
      (s.LBits() & quest_n5::kN5L) || s.d_b ? d(c.l_or_skips, w.l_or_skips) : d(c.or_skips, w.or_skips),
      (s.bits & quest_n5::kN5Neg) ? s.neg : 0u,
      (s.LBits() & quest_n5::kN5L) ? (mask_other ? "x" : "a") : "-", d(c.trips, w.trips),
      gpu_n ? (c.gpu_sum - w.gpu_sum) / double(gpu_n) : 0.0, s.gpu_max, gpu_n, l_text));
  N5WindowReset();
}

void Gta4NativeGraphicsSystem::N5Release() {
  n5_seft_sample_ = nullptr;
  n5_seft_capture_ = 0;
  n5_seft_v_ = SIZE_MAX;
  n5_seft_ = n5_dry_frame_ = false;
  n5_bits_ = 0;
  if (!n5_) return;
  N5State& s = *n5_;
  if (s.device) {
    nd_dr::DestroyImage(s.device, s.o.twin);
    nd_dr::DestroyImage(s.device, s.o.dtwin);
  }
  if (s.o.buffer.buffer) DestroyNativeUploadBuffer(s.o.buffer);
  N5LRelease();  // (L: the N5 sets, the module, O-N5's twins / compare objects / buffer)
  n5_l_frame_ = false;
  n5_l_or_frame_ = false;
  n5_l_head_ = n5_l_due_ = SIZE_MAX;
  n5_l_carrier_ = n5_l_rec_ = nullptr;
  n5_bind_ = n5_bind_used_ = false;
  n5_wk_want_.store(false, std::memory_order_relaxed);
  n5_.reset();
}
