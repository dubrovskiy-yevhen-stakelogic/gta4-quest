// Renderer glue of the template-stability counter. Included by graphics_system.cpp inside
// rex::graphics::gta4_native right after cpu/r113_a.inc. Std-only part: quest/cpu/e4_templates.h. LOG ONLY: nothing
// here changes what is recorded or emitted.
//
// gta4_quest_e4 (hot reload, default 0). 1: every translated indexed draw (RecordIndexedPrimitive) leaves a
// record of what the recorder computed for it -- key (QuestDrawKey ids + primitive type + restart), t1key (+ the
// target's dims / samples / write mask / formats), pipeline, descriptor sets 0/1 (handles), dynamic state
// (viewport, scissor, depth bias, stencil front/back, blend constants), stream layout (required streams, guest
// stride / offset), vertex-stream binds, index-buffer bind, draw arguments, the three bank addresses and the
// CONTENT of the three constant banks (XXH3, E4BankHash) -- and every head entering NdAfHeadIssue
// (nd_af_head.inc) a run record (class, head key, predicted member keys; issued members when proven). At the end
// of each recorded frame the records are compared with earlier frames (quest_e4::State::EndFrame) and every
// ~5 s six lines go to logcat tag GTA4CPU (all with the window serial w=):
//   GTA4CPU e4  w= frames= ... | key1 ... | key2 ...     (matching by key + occurrence, d1 / d2)
//   GTA4CPU e4o w= frames= | ord1 ... | ord2 ...          (matching by ordinal)
//   GTA4CPU e4t w= frames= tb_reset= | lean ... | t1k ... (functional dependence of (pipe, dyn, lay))
//   GTA4CPU e4r w= frames= g_... s_... r_...              (run heads, keyed by keyx)
//   GTA4CPU e4k w= frames= aborted= af_skip= | nz | pres1 | pden1 | pres2 | pden2 | ord1 .. kx2
//                                                         (per QuestDrawKey component: which id changes per frame)
//   GTA4CPU e4x w= frames= dupx= | kx1 | kx2 | xs | t1x   (the cross-frame key kind: no stream set)
//   GTA4CPU e4c w= frames= ... | cnz | cpres1 .. | kc1 | kc2 | kcr1 | kcr2 | kc1i | kc2i | fkc | fkcr | t1c | cruns
//                                                         (E4 v3: CONTENT keys, E4ContentIds: matching, presence,
//                                                          functional dependence, runs keyed by content)
//   GTA4CPU e4f w= frames= fx_distinct= ... | d1 ... | d2 ...  (E4 v3: the decoded fixed-state diff, 14 groups)
//   GTA4CPU e4fs w= k= ...                                (up to 4 pair + 2 in-frame plane-change samples)
// The lean stream-set id is FRAME-SCOPED (quest_e4 header), so `key` / `lean` / `t1k` can only match inside a
// frame; keyx / t1x leave it out.
// Field and aggregate definitions: the quest_e4 header. cost_us = recorder CPU of the per-frame compare; hash_us =
// recorder CPU of the constant-content hashing (per frame, measured: E4BankHash reads up to ~8.5 KB per draw, part
// of it possibly from uncached upload memory -- `cmap` counts draws that read a vertex / pixel bank there); the
// rest of the per-draw hooks (stores, ~25 hash mixes; E4 v3: E4ContentIds -- three fixed-state hashes, XXH3 of the
// target descriptors and the used fetch constants -- and ~70 mixes of the fixed groups; the run content keys,
// memoized per command per frame) is not measured. Never measure fps with E4 on.
// Off: every hook is one predictable branch on a recorder-only bool.
// Not counted: with gta4_native_pipelined_recording 0 the recorder loop never runs QcpuRecFrameBegin, so E4 never
// latches and prints nothing.
// Hooks (graphics_system.cpp): E4BeginDraw (+ the E4Scope guard) after GetOrCreateDrawPipeline in
// RecordIndexedPrimitive; E4NoteBind at the end of BindCommonDrawState's vkstate block; E4NoteConsts where the push
// block is built; E4NoteStream per bound stream; E4CommitDraw before the draw tail (also for A-full live / replay
// members that return early there); E4Latch / E4EndFrame from QcpuRecFrameBegin / QcpuRecFrameEnd
// (cpu_buckets.inc); E4NoteHead at the entry of NdAfHeadIssue, E4NoteRun where its walk proved the members.
REXCVAR_DEFINE_UINT32(gta4_quest_e4, 0, "GTA IV/Graphics/Native Renderer",
                      "S3 E4 template-stability counter (log only): 1 = per translated indexed draw a record of "
                      "pipeline / sets / dynamic state / stream layout / buffers / draw args / constant content, "
                      "compared with earlier frames; "
                      "GTA4CPU e4 / e4o / e4t / e4r / e4k / e4x / e4c / e4f (+ e4fs) lines every 5 s")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
bool g_e4 = false;       // recorder latch (E4Latch, every recorded frame)
bool g_e4_open = false;  // a translated indexed draw is open: E4BeginDraw .. E4CommitDraw / E4Scope (recorder only)
bool g_e4_head_open = false;  // E4NoteHead added a head of g_e4_head_class not yet issued (NdAfHeadIssue)
quest_e4::RunClass g_e4_head_class = quest_e4::kRunGbuf;
quest_e4::State* g_e4_state = nullptr;  // created on the first enable, kept (recorder only)
quest_e4::Rec g_e4_rec;                 // the open draw
uint64_t g_e4_window_ns = 0;            // wall start of the open 5 s window
uint64_t g_e4_serial = 0;               // windows printed since the process started
uint64_t g_e4_nonce = 0;                // const identities of banks without content identity
constexpr uint64_t kE4WindowNs = 5000000000ull;
// E4 v3: run content keys per command address, this frame (E4RunCKey; cleared by E4Latch).
std::unordered_map<const void*, uint64_t> g_e4_ckey_memo;

// FrameRecorderMain, every frame (QcpuRecFrameBegin, after R113Latch). A change of the cvar restarts the history.
void E4Latch() {
  const bool on = REXCVAR_GET(gta4_quest_e4) != 0;
  if (on != g_e4) [[unlikely]] {
    g_e4 = on;
    if (on) {
      if (!g_e4_state) g_e4_state = new quest_e4::State();
      g_e4_state->Reset();
      g_e4_window_ns = QcpuNowNs();
    }
  }
  g_e4_open = false;
  g_e4_head_open = false;
  if (!g_e4_ckey_memo.empty()) g_e4_ckey_memo.clear();  // E4 v3 run content keys are per frame
}
// FrameRecorderMain, end of the iteration (QcpuRecFrameEnd, after R113EndFrame).
void E4EndFrame() {
  g_e4_open = false;
  g_e4_head_open = false;
  if (!g_e4) [[likely]] return;
  const uint64_t c0 = QcpuThreadCpuNs();
  g_e4_state->EndFrame();
  g_e4_state->w.cost_ns += QcpuThreadCpuNs() - c0;
  const uint64_t now = QcpuNowNs();
  if (now - g_e4_window_ns < kE4WindowNs) return;
  QcpuLogLines(quest_e4::FormatLines(g_e4_state->w, double(now - g_e4_window_ns) / 1e9, ++g_e4_serial));
  g_e4_state->w = quest_e4::Window{};
  g_e4_window_ns = now;
}

// E4 v3: the CONTENT identities of a recorded command (quest_e4::CComp; definitions in the quest_e4 header):
// never a producer id, a pointer or a frame clock. `flags` (optional) gets bit 0 = the command's memo signature
// disagrees with the one computed here, bit 1 = its recorded fixed hash disagrees with the state's hash, bit 2 =
// the ss content took all streams (no valid required-stream hint).
template <typename Command>
quest_e4::CIds E4ContentIds(const Command& command, uint32_t* flags = nullptr) {
  using namespace quest_e4;
  CIds c{};
  uint32_t fl = 0;
  // tg: the captured RT0-3 + DS descriptors (POD words, no padding).
  static_assert(sizeof(command.snapshot_depth_stencil) == 9 * sizeof(uint32_t));
  c[kCTg] = NonZero(XXH3_64bits_withSeed(&command.snapshot_depth_stencil, sizeof(command.snapshot_depth_stencil),
                                         XXH3_64bits_withSeed(command.snapshot_render_targets.data(),
                                                              sizeof(command.snapshot_render_targets), kSeed + 0x41)));
  // fx: the pipeline-relevant fixed content (the memo state without the clip plane words, FxContentState: they
  // never select a VkPipeline); fr: the whole state as recorded. memo_mm still checks the memo itself.
  const auto& fixed = command.fixed_function_state;
  const auto memo_state = NativePipelineMemoState(fixed);
  const uint64_t memo = HashNativeFixedFunctionState(memo_state);
  c[kCFx] = NonZero(Mix(kSeed + 0x42, HashNativeFixedFunctionState(FxContentState(memo_state))));
  if (command.pipeline_memo_signature && command.pipeline_memo_signature != (memo ? memo : 1)) fl |= 1;
  const uint64_t full = HashNativeFixedFunctionState(fixed);
  if (command.recorded_fixed_function_state_hash && command.recorded_fixed_function_state_hash != full) fl |= 2;
  c[kCFr] = NonZero(Mix(kSeed + 0x43, command.recorded_fixed_function_state_hash ? command.recorded_fixed_function_state_hash : full));
  const auto* ps = command.pipeline_state.get();
  if (ps) {
    // mt: shader contents, the declaration's content, all strides.
    uint64_t h = kSeed + 0x44;
    h = Mix(h, ps->vertex_shader_resource ? ps->vertex_shader_resource->hash : Mix(kSeed + 1, ps->vertex_shader));
    h = Mix(h, ps->pixel_shader_resource ? ps->pixel_shader_resource->hash : Mix(kSeed + 2, ps->pixel_shader));
    h = Mix(h, ps->vertex_declaration_resource ? ps->vertex_declaration_resource->content_hash
                                               : Mix(kSeed + 3, ps->vertex_declaration));
    for (const auto& s : ps->vertex_streams) h = Mix(h, uint64_t(s.stride) | (uint64_t(s.stride_words) << 32));
    c[kCMt] = NonZero(h);
    // ss: the Set* bindings of the streams the draw reads (+ the IB handle and its resource's guest range).
    uint32_t mask = 0;
    const uint32_t hint = command.quest_required_streams;
    if ((hint & 0x80000000u) && !(hint & 0x40000000u) && command.quest_hint_state == ps) {
      mask = hint & ((1u << kVertexStreamCount) - 1);
    } else {
      fl |= 4;
      for (uint32_t s = 0; s < kVertexStreamCount; ++s) mask |= uint32_t(ps->vertex_streams[s].buffer != 0) << s;
    }
    h = Mix(kSeed + 0x45, mask);
    for (uint32_t m = mask; m; m &= m - 1) {
      const uint32_t s = uint32_t(std::countr_zero(m));
      const auto& v = ps->vertex_streams[s];
      h = Mix(Mix(h, uint64_t(s) | (uint64_t(v.buffer) << 32)), uint64_t(v.offset) | (uint64_t(v.stride) << 32));
      h = Mix(h, v.stride_words);
    }
    h = Mix(h, ps->index_buffer);
    if (command.index_buffer)
      h = Mix(Mix(h, command.index_buffer->handle), uint64_t(command.index_buffer->guest_address) |
                                                       (uint64_t(command.index_buffer->guest_size) << 32));
    c[kCSs] = NonZero(h);
  }
  // ts: the used mask + each used stage's fetch constant.
  {
    uint64_t h = Mix(kSeed + 0x46, command.used_texture_mask);
    for (uint32_t m = command.used_texture_mask; m; m &= m - 1) {
      const uint32_t s = uint32_t(std::countr_zero(m));
      if (s >= command.texture_fetches.size()) break;
      h = XXH3_64bits_withSeed(&command.texture_fetches[s], sizeof(command.texture_fetches[s]), Mix(h, s));
    }
    c[kCTs] = NonZero(h);
  }
  if (flags) *flags = fl;
  return c;
}
// The content key of a command as a run record keys it (primitive type 0, no restart), memoized per frame by
// command address (a head's predicted members are the members it issues: hashed once). Cleared by E4Latch.
template <typename Command>
uint64_t E4RunCKey(const Command* command) {
  if (!command) return 0;
  const auto [it, inserted] = g_e4_ckey_memo.try_emplace(static_cast<const void*>(command), 0);
  if (inserted) it->second = quest_e4::KeyOfContent(E4ContentIds(*command), 0, false, false);
  return it->second;
}
// The five raw lean ids of a QuestDrawKey (quest_e4::Comp order: tg fx mt ts ss).
inline quest_e4::Ids E4Ids(const auto& key) {
  return {uint64_t(key.targets), uint64_t(key.fixed), uint64_t(key.material), uint64_t(key.texset), uint64_t(key.streamset)};
}
// The cross-frame key kind (keyx): the lean ids WITHOUT the frame-scoped stream set (quest_e4 header). Run records
// (E4NoteHead / E4NoteRun) use it: with the stream set no head could match an earlier frame.
inline uint64_t E4KeyX(const auto& key, uint32_t primitive_type, bool restart) {
  return quest_e4::KeyOfIds(E4Ids(key), primitive_type, restart, false);
}
// RecordIndexedPrimitive, after GetOrCreateDrawPipeline (g_e4 tested by the caller). `target`: the
// NativeRenderingTarget; width / height: the physical dims passed on to BindCommonDrawState; slot / submitted:
// active_frame_slot_ / diagnostic_submitted_frame_; command: the NativeCommand (E4 v3 content + decoded fixed state).
inline void E4BeginDraw(const auto& quest_draw_key, uint32_t primitive_type, bool restart, uint32_t width, uint32_t height,
                        const auto& target, uint32_t slot, uint64_t submitted, const auto& command) {
  using namespace quest_e4;
  g_e4_rec = Rec{};
  uint64_t th = Mix(kSeed, uint64_t(width) | (uint64_t(height) << 32));
  th = Mix(th, uint64_t(target.logical_width) | (uint64_t(target.logical_height) << 32));
  th = Mix(th, uint64_t(uint32_t(target.samples)) | (uint64_t(target.color_write_mask) << 32));
  for (const auto format : target.color_formats) th = Mix(th, uint64_t(uint32_t(format)));
  th = Mix(th, uint64_t(uint32_t(target.depth_format)));
  // key (all five ids), keyx (no stream set), t1key / t1x base, the raw ids.
  SetKeys(g_e4_rec, E4Ids(quest_draw_key), primitive_type, restart, th);
  // E4 v3: content identities / keys (e4c) and the decoded fixed state in groups (e4f).
  uint32_t content_flags = 0;
  SetContent(g_e4_rec, E4ContentIds(command, &content_flags), primitive_type, restart, th);
  g_e4_state->w.memo_mm += content_flags & 1;
  g_e4_state->w.rec_mm += (content_flags >> 1) & 1;
  g_e4_state->w.ssall += (content_flags >> 2) & 1;
  SetFixed(g_e4_rec, command.fixed_function_state, uint32_t(command.render_phase));
  g_e4_rec.f[kLay] = kSeed;
  g_e4_rec.f[kVb] = kSeed;
  g_e4_state->NoteFrameId(slot, submitted);
  g_e4_open = true;
}
// RecordIndexedPrimitive: closes the record on every return (fail(), the empty fan, ...) so a later
// BindCommonDrawState of another draw type never writes into it (E4CommitDraw closes it on the normal path).
// A record still open here was opened and never committed: counted (`aborted`, line e4k).
struct E4Scope {
  bool on;
  ~E4Scope() {
    if (on) [[unlikely]] {
      if (g_e4_open) ++g_e4_state->w.aborted;
      g_e4_open = false;
    }
  }
};
// BindCommonDrawState, end of the vkstate block (g_e4_open tested by the caller): the values the Update* gates saw.
inline void E4NoteBind(uint64_t pipeline, const uint64_t* sets, uint32_t set_count, const VkViewport& viewport,
                       const VkRect2D& scissor, float bias_constant, float bias_slope, const uint32_t* stencil6,
                       const float* blend4) {
  using namespace quest_e4;
  g_e4_rec.f[kPipe] = pipeline;
  uint64_t h = kSeed;
  for (uint32_t i = 0; i < set_count; ++i) h = Mix(h, sets[i]);
  g_e4_rec.f[kSets] = h;
  const auto u = [](float v) { return uint64_t(std::bit_cast<uint32_t>(v)); };
  h = kSeed;
  h = Mix(h, u(viewport.x) | (u(viewport.y) << 32));
  h = Mix(h, u(viewport.width) | (u(viewport.height) << 32));
  h = Mix(h, u(viewport.minDepth) | (u(viewport.maxDepth) << 32));
  h = Mix(h, uint64_t(uint32_t(scissor.offset.x)) | (uint64_t(uint32_t(scissor.offset.y)) << 32));
  h = Mix(h, uint64_t(scissor.extent.width) | (uint64_t(scissor.extent.height) << 32));
  h = Mix(h, u(bias_constant) | (u(bias_slope) << 32));
  h = Mix(h, uint64_t(stencil6[0]) | (uint64_t(stencil6[1]) << 32));
  h = Mix(h, uint64_t(stencil6[2]) | (uint64_t(stencil6[3]) << 32));
  h = Mix(h, uint64_t(stencil6[4]) | (uint64_t(stencil6[5]) << 32));
  h = Mix(h, u(blend4[0]) | (u(blend4[1]) << 32));
  h = Mix(h, u(blend4[2]) | (u(blend4[3]) << 32));
  g_e4_rec.f[kDyn] = h;
}
// One guest constant bank's content identity (quest_e4::BankId): the prefix the shader reads (NativeConstantUploadPrefix)
// when partial uploads are on; the source bytes BindCommonDrawState holds, else the lean version's ring-copy hash, else
// the upload mapping, else a nonce.
template <typename Version, typename Shader>
uint64_t E4BankHash(const Version* version, const std::vector<uint8_t>* source, const uint8_t* mapping,
                    const Shader* shader, size_t bank_size, bool partial, bool& unknown, bool& mapped) {
  const size_t bytes = partial ? NativeConstantUploadPrefix(shader, bank_size) : bank_size;
  return quest_e4::BankId(source ? source->data() : nullptr, source ? source->size() : 0,
                          version ? version->quest_lean_host_hash : 0, version ? version->quest_lean_host_bytes : 0,
                          mapping, bytes, [](const uint8_t* p, size_t n) { return uint64_t(XXH3_64bits(p, n)); },
                          g_e4_nonce, unknown, mapped);
}
// BindCommonDrawState, where the push block is built (g_e4_open tested by the caller): the bank addresses and the
// CONTENT of the three banks. vertex_source / pixel_source: the bytes BindCommonDrawState holds for them (guest
// order; null for a lean version without materialized bytes).
template <typename Command, typename Allocation>
void E4NoteConsts(const Command& command, const std::vector<uint8_t>* vertex_source, const std::vector<uint8_t>* pixel_source,
                  const Allocation& vertex, const Allocation& pixel, const Allocation& shared) {
  using namespace quest_e4;
  const uint64_t c0 = QcpuThreadCpuNs();
  g_e4_rec.f[kPush] = Mix(Mix(Mix(kSeed, vertex.device_address), pixel.device_address), shared.device_address);
  const bool partial = REXCVAR_GET(gta4_native_partial_constant_upload) && command.pipeline_state;
  const auto* ps = command.pipeline_state.get();
  bool unknown = false, mapped = false;
  uint64_t h = kSeed;
  h = Mix(h, E4BankHash(command.shader_state->vertex_constants.get(), vertex_source, vertex.mapping,
                        ps ? ps->vertex_shader_resource : nullptr, kVertexConstantsSize, partial, unknown, mapped));
  h = Mix(h, E4BankHash(command.shader_state->pixel_constants.get(), pixel_source, pixel.mapping,
                        ps ? ps->pixel_shader_resource : nullptr, kPixelConstantsSize, partial, unknown, mapped));
  // The shared bank: written whole by the recorder (FillNativeSharedConstants) into the arena; only the mapping has it.
  const uint8_t* shared_bytes = shared.mapping ? shared.mapping : shared.host_data;
  if (shared_bytes) {
    h = Mix(h, XXH3_64bits(shared_bytes, sizeof(NativeSharedConstants)));
  } else {
    unknown = true;
    h = Mix(h, Mix(kSeed + 4, ++g_e4_nonce));
  }
  g_e4_rec.f[kConst] = h;
  g_e4_rec.const_unknown = unknown;
  g_e4_rec.const_mapped = mapped;
  g_e4_state->w.hash_ns += QcpuThreadCpuNs() - c0;
}
// RecordIndexedPrimitive's stream loop, per bound stream: the layout (stream, guest stride / offset) and the bind.
inline void E4NoteStream(uint32_t stream, VkBuffer buffer, VkDeviceSize offset, uint32_t stride, uint32_t guest_offset) {
  using namespace quest_e4;
  uint64_t& l = g_e4_rec.f[kLay];
  l = Mix(l, uint64_t(stream) | (uint64_t(stride) << 32));
  l = Mix(l, uint64_t(guest_offset));
  uint64_t& h = g_e4_rec.f[kVb];
  h = Mix(h, uint64_t(stream) | (uint64_t(stride) << 32));
  h = Mix(Mix(h, uint64_t(reinterpret_cast<uintptr_t>(buffer))), uint64_t(offset));
}
// RecordIndexedPrimitive, the IB bind and draw arguments are known (before the A-full member / live draw tails).
inline void E4CommitDraw(VkBuffer index_buffer, VkDeviceSize index_offset, VkIndexType index_type,
                         uint32_t index_count, uint32_t first_index, int32_t base_vertex) {
  using namespace quest_e4;
  g_e4_rec.f[kIb] = Mix(Mix(Mix(kSeed, uint64_t(reinterpret_cast<uintptr_t>(index_buffer))), uint64_t(index_offset)),
                        uint64_t(index_type));
  g_e4_rec.f[kDraw] = Mix(Mix(kSeed, uint64_t(index_count) | (uint64_t(first_index) << 32)), uint64_t(uint32_t(base_vertex)));
  g_e4_state->Cur().draws.push_back(g_e4_rec);
  g_e4_open = false;
}
// NdAfHeadIssue entry (nd_af_head.inc, every head, before its gates; g_e4 tested by the caller): the head's class
// (from the open run; a closed run counts as G-buffer), key and the predicted member key sequence.
template <typename Command, typename Run>
void E4NoteHead(const Command& head, const Run& run) {
  using namespace quest_e4;
  RunRec r;
  r.key = E4KeyX(head.quest_draw_key, 0, false);
  r.ckey = E4RunCKey(&head);  // E4 v3: the same keyed by content
  uint64_t h = kSeed, ch = kSeed;
  if (run.open)
    for (const auto* c : run.predicted) {
      h = Mix(h, c ? E4KeyX(c->quest_draw_key, 0, false) : 0);
      ch = Mix(ch, E4RunCKey(c));
      ++r.predicted;
    }
  r.pseq = h;
  r.cpseq = ch;
  g_e4_head_class = run.open ? (run.shadow ? kRunShadow : run.refl ? kRunRefl : kRunGbuf) : kRunGbuf;
  g_e4_state->AddRun(g_e4_head_class, r);
  g_e4_head_open = true;
}
// NdAfHeadIssue, the walk proved the members (g_e4 tested by the caller): the head E4NoteHead added was issued with
// these members (NdAfMemberState::Run::members, head first): their key sequence with their index counts.
template <typename Members>
void E4NoteRun(const Members& members) {
  using namespace quest_e4;
  if (!g_e4_head_open) return;
  g_e4_head_open = false;
  uint64_t h = kSeed, ch = kSeed;
  for (const auto& m : members) {
    h = Mix(h, E4KeyX(m.command->quest_draw_key, 0, false));
    h = Mix(h, uint64_t(m.m.icount));
    ch = Mix(Mix(ch, E4RunCKey(m.command)), uint64_t(m.m.icount));
  }
  g_e4_state->IssueLast(g_e4_head_class, h, uint32_t(members.size()), ch);
}
}  // namespace
