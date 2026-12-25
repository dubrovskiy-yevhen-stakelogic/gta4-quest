// Renderer glue of the third round of recorder CPU cuts. Included by graphics_system.cpp inside
// rex::graphics::gta4_native right after cpu/r112_cuts.inc. Std-only parts: quest/cpu/r113_cuts.h.
//
// SHARED FILE: bits 1 / 2 are part A's (R6, R8), bits 4 / 8 part B's (R7, R4); see r113_cuts.h.
//
// gta4_quest_r113 (hot reload; 0 = every path as before). Latched once per recorded frame (R113Latch, from
// QcpuRecFrameBegin after R112Latch); the stereo layer gets its bits through quest_stereo::SetR113Flags
// (only on a change).
//    4  R7  PrepareFrameTextures walk (part B):
//           (a) the paged working-set assignment of the walk (P4a cross-frame hits, the old memo and full
//               paths through QuestAssignIndexedWorkingSet) runs the planner's sparse assignment over the
//               stages with a key (native_working_set.h AssignSparse; gta4_quest_sparse_assign 0 is read
//               as 2 for the walk; an explicit 1 / 2 keeps its meaning);
//           (b) two-stage prefetch: 8 commands ahead the walk's command lines (type / masks, signature /
//               pipeline_state, the trace / resolve / handoff / temporal pointers, the cold-tail key), 4
//               ahead the P4a bind-table pair of the command's texture set, 2 ahead the in-frame source's
//               binding arrays (read) and the command's own (write). Prefetch only (reads of commands ahead
//               and a find-only table lookup; no state changes).
//    8  R4  draw packets (part B, stereo_tape.cpp): see quest_stereo::SetR113Flags.
// gta4_quest_r113_check (hot reload; the same bits; costs CPU, never with fps):
//    4  before the sparse assignment, its fits() inputs (masked Missing counts) against the full one's on
//       the active page (pure: catches a page-start decision the post-run cannot see) -> sa_bad; after it,
//       the full assignment re-run (all keys are present then: pure lookups) and compared stage by stage
//       -> sa_bad (reported; the planner state stays the sparse call's, the lookup answer is used); every
//       64th compare a perturbed copy must compare different (negative control) -> else sa_bad; a nonzero
//       key outside the mask (the sparse contract broken) -> sa_bad
//    8  dual encoding: every part hook also builds the old FCmd / Cmd (+ blob) from its own arguments
//       (Dispatch::Cmd* / the W* taping; the eye pushes from EnsureEye's arguments) and the packet's
//       decoded parts are compared with them in order -> pk_bad; a one-field mutation must compare
//       different (negative control)
// Line "GTA4CPU r113 frames=300 bits= check= <counters> check_verdict=" every 300 recorded frames while
// either cvar is non-zero (quest_r113::FormatLine).
REXCVAR_DEFINE_UINT32(gta4_quest_r113, 0, "GTA IV/Graphics/Native Renderer",
                      "R11 recorder CPU cuts (bits): 1 R6 command hot/cold split, 2 R8 shared-constant memo, "
                      "4 R7 texture walk (sparse working-set assignment, two-stage prefetch), 8 R4 stereo draw "
                      "packets.")
    .range(0, 15)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_r113_check, 0, "GTA IV/Graphics/Native Renderer",
                      "R11 self-checks of the gta4_quest_r113 bits (same bits; costs CPU): 4 sparse vs full "
                      "assignment, 8 packet vs old encoding (FCmd and tape)")
    .range(0, 15)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
uint32_t g_r113 = 0;        // recorder latch (R113Latch, every recorded frame)
uint32_t g_r113_check = 0;  // recorder latch
uint32_t g_r113_sent = UINT32_MAX;  // the (bits, check) last given to the stereo layer
quest_r113::Total g_r113_totals[quest_r113::kCount];
uint64_t g_r113_frames = 0;                      // recorder: frames of the open window
uint64_t g_r113_start[quest_r113::kCount] = {};  // totals at the window start
uint32_t g_r113_sa_control = 0;                  // check 4: every 64th compare also runs the control

inline void R113Count(quest_r113::Counter c, uint64_t n = 1) { g_r113_totals[c].Add(n); }
inline void R113Now(uint64_t* out) {
  for (uint32_t i = 0; i < quest_r113::kCount; ++i) out[i] = g_r113_totals[i].Get();
#if REX_PLATFORM_ANDROID
  // The stereo layer's own totals (its counters only).
  uint64_t stereo[quest_r113::kCount] = {};
  quest_stereo::R113Totals(stereo);
  for (uint32_t c = quest_r113::kPkPackets; c <= quest_r113::kPkLate; ++c) out[c] = stereo[c];
#endif
}
void R113ALatch();  // part A (quest/cpu/r113_a.inc): the R8 memo's frame epoch, the R6 check request
// FrameRecorderMain, every frame (QcpuRecFrameBegin, after R112Latch).
void R113Latch() {
  const uint32_t bits = REXCVAR_GET(gta4_quest_r113) & quest_r113::kAllBits;
  const uint32_t check = REXCVAR_GET(gta4_quest_r113_check) & quest_r113::kAllBits;
  if (bits != g_r113 || check != g_r113_check) [[unlikely]] {
    g_r113_frames = 0;  // a new window on any change
    R113Now(g_r113_start);
  }
  g_r113 = bits;
  g_r113_check = check;
  R113ALatch();  // part A (after the window reset above: it reads g_r113_frames)
  const uint32_t sent = bits | (check << 8);
  if (sent != g_r113_sent) [[unlikely]] {
#if REX_PLATFORM_ANDROID
    // Between frames on the recorder thread: no packet can be pending (EndFrame emitted it).
    quest_stereo::SetR113Flags(bits & quest_r113::kStereoBits, check & quest_r113::kStereoBits);
#endif
    g_r113_sent = sent;
  }
}
// FrameRecorderMain, end of the iteration (QcpuRecFrameEnd, after R112EndFrame).
void R113EndFrame() {
  if (!(g_r113 | g_r113_check)) [[likely]] return;
  if (++g_r113_frames < kQcpuLogFrames) return;
  uint64_t now[quest_r113::kCount];
  R113Now(now);
  QcpuLogLines({quest_r113::FormatLine(g_r113_frames, g_r113, g_r113_check, now, g_r113_start)});
  g_r113_frames = 0;
  std::memcpy(g_r113_start, now, sizeof(now));
}
// ---- R7 (b): two-stage prefetch of the PrepareFrameTextures walk (prefetch only) ----------------------------
// Every line of [p, p + size), read (W = 0) or for a write (W = 1).
template <int W>
inline void R113PrefetchRange(const void* p, size_t size) {
  if (!size) return;
  const uintptr_t begin = reinterpret_cast<uintptr_t>(p) & ~uintptr_t(63);
  const uintptr_t end = reinterpret_cast<uintptr_t>(p) + size;
  for (uintptr_t line = begin; line < end; line += 64) __builtin_prefetch(reinterpret_cast<const void*>(line), W);
}
// Stage 1 (8 commands ahead): the lines the walk reads for every command -- the type / masks head, the
// signature / pipeline_state line, the trace / resolve / handoff / temporal pointers (TvCommandRole, the
// resolve / handoff tests, the P4a gate), the texture references and the cold-tail key.
template <typename Command>
void R113WalkPrefetchLines(const Command& c) {
  __builtin_prefetch(&c.type);
  __builtin_prefetch(&c.pipeline_state);
  __builtin_prefetch(&c.texture_inputs_signature);
  __builtin_prefetch(&c.tv_trace);
  __builtin_prefetch(&c.depth_handoff_source);
  __builtin_prefetch(&c.temporal_instance);
  __builtin_prefetch(&c.textures);
  __builtin_prefetch(&c.quest_draw_key);
}
// Stage 3 (2 ahead): the binding arrays an in-frame hit copies (W = 0: the source) or that any keyed path
// writes (W = 1: the command itself).
template <int W, typename Command>
void R113PrefetchBindings(const Command& c) {
  R113PrefetchRange<W>(&c.descriptor_page, sizeof(c.descriptor_page) + sizeof(c.descriptor_copy));
  R113PrefetchRange<W>(c.texture_descriptor_indices.data(), sizeof(c.texture_descriptor_indices));
  R113PrefetchRange<W>(c.sampler_descriptor_indices.data(), sizeof(c.sampler_descriptor_indices));
  R113PrefetchRange<W>(c.binding_realization.data(), sizeof(c.binding_realization));
  R113PrefetchRange<W>(c.quest_sampled_views.data(), sizeof(c.quest_sampled_views));
}
// R7 check 4, before the sparse call (pure): its fits() inputs against the full call's on the active page
// (NativeDescriptorWorkingSet::SparseFitsAgree). The post-run below cannot see a different page-start
// decision (after the sparse call every key is present, so the full call agrees with whatever happened).
template <typename Planner, typename Keys>
void R113CheckSparseFits(const Planner& planner, const Keys& images, const Keys& samplers, uint32_t mask) {
  if (!planner.SparseFitsAgree(images, samplers, mask)) R113Count(quest_r113::kSaBad);
}
// R7 check 4 (lean_recorder.inc QuestLeanAssignStages): the sparse answer against the full assignment over
// the same keys. With every unmasked key 0 (the contract) and the masked keys inserted by the sparse call,
// the full call is a pure lookup (fits: Missing = 0; every Insert finds its key). On a difference the full
// answer (a lookup in the state the sparse call left) replaces the sparse one; the page state is not repaired.
template <typename Planner, typename Keys, typename Assignment>
void R113CheckSparse(Planner& planner, const Keys& images, const Keys& samplers, uint32_t mask,
                     std::optional<Assignment>& sparse) {
  R113Count(quest_r113::kSaChecked);
  for (size_t i = 0; i < images.size(); ++i) {
    if (i < 32 && ((mask >> i) & 1u)) continue;
    if (images[i] | samplers[i]) {
      R113Count(quest_r113::kSaBad);  // the contract is broken: a full call would insert, not compare
      return;
    }
  }
  const auto full = planner.Assign(images, samplers);
  const auto same = [](const Assignment& a, const Assignment& b) {
    return a.page == b.page && a.images == b.images && a.samplers == b.samplers;
  };
  if (!full || !same(*full, *sparse)) {
    R113Count(quest_r113::kSaBad);
    if (full) sparse = full;
    return;
  }
  if ((++g_r113_sa_control & 63u) == 0) {  // negative control: a one-index change must compare different
    Assignment control = *full;
    control.images[mask ? size_t(std::countr_zero(mask)) : 0] ^= 1u;
    if (same(control, *sparse)) R113Count(quest_r113::kSaBad);
  }
}
}  // namespace
