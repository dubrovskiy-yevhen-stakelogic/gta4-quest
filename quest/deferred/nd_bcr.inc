// S8 = E9: the bloom copy renames - gta4_quest_nd_post2 bit 1. Part of quest/deferred, included by graphics_system.cpp
// inside rex::graphics::gta4_native after m28_g05.inc (it uses NdLog / NdNowNs, NdLaBarrier,
// ImageLayoutSynchronization, the NdCmdLite view, g_nd_r3's old_path, quest_stereo). The pure planner (window scan,
// debt decision, exactness argument) is nd_bcr_plan.h; host test quest/deferred/tests/run_bcr_tests.sh.
//
// gta4_quest_nd_post2 (bit mask, hot reload, default 0 = today's path, byte-identical: every hook is one byte /
// pointer test and nd_bcr_ stays null until the cvar is first set):
//   1 E9  a colour resolve the recorder executes as a whole-image 1:1 vkCmdCopyImage S -> T (eye images, identity
//         swizzle, same format / size, no clears / exponent / parameters, S's content in S's own image) with at least
//         one draw sampling T before the first later command that may change S or T: the copy is not recorded, the
//         draws prepared after it sample S's own view in T's slot (prepared_texture_views_, as PlanResolveSwap / D4),
//         the copy is recorded right before the window end (copy-on-write) or, when the window reaches the frame
//         end, carried as a debt "T = copy of S" that the next frame pays before its first command unless its first
//         touch of T is a whole-image kCopy resolve into T (superseded). In the bloom chain (flow_a) this removes
//         851 -> 852 and the final 850 -> 869 on both eyes; the feedback copy 850 -> 869 stays (zero readers).
// gta4_quest_nd_post2_oracle N: every N-th planned frame one renamed copy (round robin) IS recorded at X while the
//   rename stays (the readers still sample S), and at the window end (before the writer, or at the frame end) S and T
//   are read back, both eyes, whole image, and compared byte for byte: 0 differences = S was not changed across any
//   reader of the window = every reader saw exactly the old path's texels (logcat GTA4ND nd-post2-oracle ...
//   verdict=EXACT). The picture of an oracle frame is the new path's.
// gta4_quest_nd_post2_neg 1 (with the oracle): on an oracle frame the FEEDBACK copy (a candidate whose first later
//   command writes S and samples T: 850 -> 869 before the second blur) is watched as a rename WITHOUT copy-on-write
//   would be: its copy is recorded as today, the compare runs one command after the writer instead of before it ->
//   S (written by the blur) differs from T: verdict=CONTROL_OK (CONTROL_MISSED would mean the oracle cannot see a
//   write inside a window). Nothing else changes on that frame (no rename item is sampled).
// (design 11.1a): oracle frames alternate the in-frame kind above with kind=carry - a window reaching the frame end is
//   renamed as usual and its debt carried; S is read back at the frame end and again at the next frame's start BEFORE
//   its payment / supersede (both eyes, whole image): 0 differences = S did not change across the frame boundary (the
//   next frame's prepare work, its frame-start hooks) = the carried copy is the skipped one. gta4_quest_nd_post2_neg
//   2: the carry kind's second readback is taken at the next frame's END instead (S rewritten by that frame's bloom
//   chain): verdict=CONTROL_OK. Always on (every planned frame): a debt keeps S's writer serial at the skip and T's
//   after it; a payment checks both (nd_bcr_plan.h NdBcrDebtCheck: T changed = overtaken, dropped; S changed =
//   broken); the prepare walk counts the draws actually bound to S's view (swapped-view branch and the in-frame reuse
//   of such a draw) - every installed rename must have bound == readers (bind_miss counts the frames that do not;
//   exact with gta4_quest_lean_bindings 0 = the default).
//
// HOOKS (graphics_system.cpp; behind nd_bcr_ / nd_bcr_frame_ / nd_bcr_walk_next_ / nd_bcr_audit_):
//   * PrepareFrameTextures, between NdFogPlanPrepare / M28G05Census and NdLitePlanEnd (the records): NdBcrPlanFrame;
//     the walk step, right after NdR3ChainWalk: command_index >= nd_bcr_walk_next_ -> NdBcrWalk (true: the prepared
//     caches reset, as after a swap); the swapped-view binding branch / the in-frame reuse hit, while nd_bcr_audit_:
//     NdBcrNoteBound / NdBcrNoteReuse (the binding audit);
//   * RecordNativeFrame: NdBcrFrameStart after NdR3ChainFrameStart (debts paid before the first command); the record
//     loop, after the R3 chain's due hook: command_index >= nd_bcr_due_ -> end the scope, NdBcrBeforeCommand; after
//     RecordResolve: NdBcrAfterResolve; scope begin, after NdR3DebtScope: NdBcrScopeBegin (S back to the readers'
//     layout); after the loop, after NdR3ChainEndFrame (before RecordPresent): NdBcrEndFrame;
//   * RecordResolve, kCopy branch, right after D2's hook: NdBcrAtResolve;
//   * CompleteNativeFrameSlot: NdBcrOnSlotCompleted; teardown: NdBcrRelease.
//
// CLASS B: the plan reads the frame's NdCmdLite records only (the resolve list, a forward scan per candidate to its
// window end, one fused pass for the open debts) plus the NativeCommand of each candidate / superseding resolve (one
// per renamed copy - never the per-draw list: lesson F1). Per command the recorder pays one byte test and one index
// compare on planned frames; the prepare walk one index compare (nd_bcr_walk_next_: the next install / window end,
// SIZE_MAX after the last frame-end window is installed) and, until every reader of the open windows is bound, one
// byte test on the swapped-view branch and the reuse hit. Cost logged as plan_us (mean / max per frame).
//
// LIMITS (design 11): design (a) - the copy 850 -> 851 before the c851 scope - is not done (under the eye window the
// draw writes only the window; the copied texels outside it are live; not a sampled-texture resolve either). A planned
// resolve that the recorder takes another way (not kCopy: the HDR present mirror, a failure) leaves the readers on S
// (counted "other"; exact when the resolve still rewrote T from S, "broken" otherwise). A surface / texture destroyed
// while a carried debt is open: the debt is LOST (counted; the payment needs both). The placement owner is checked at
// plan time: a writer of an aliasing surface between the frame start and X makes the resolve's content source differ
// from the planned S - counted broken (the readers were prepared on S's view: that frame's picture is wrong; gate
// broken=0), as D4's prepare-time pick.

#include "deferred/nd_bcr_plan.h"

static_assert(uint32_t(CommandType::kRegisterShader) == 2 && uint32_t(CommandType::kSetRenderState) == 4 &&
                  uint32_t(CommandType::kSetTexture) == 8 && uint32_t(CommandType::kResourceUnlock) == 9 &&
                  uint32_t(CommandType::kSetDepthStencil) == 10 && uint32_t(CommandType::kSetIndexBuffer) == 13 &&
                  uint32_t(CommandType::kResolve) == 17 && uint32_t(CommandType::kTextureLock) == 18 &&
                  uint32_t(CommandType::kRenderPhaseMarker) == 20 && uint32_t(CommandType::kPresent) == 21 &&
                  uint32_t(CommandType::kQueryDeviceCapabilities) == 22 &&
                  uint32_t(CommandType::kReleaseResource) == kNdBcrTypeRelease &&
                  uint32_t(CommandType::kTemporalUpdate) == 28 &&
                  uint32_t(CommandType::kQueryTemporalUpscaler) == 29,
              "nd_bcr_plan.h: raw CommandType values");

REXCVAR_DEFINE_UINT32(gta4_quest_nd_post2, 0, "GTA IV/Graphics/Native Renderer",
                      "M2 G2c post items. Bit 1 E9: whole-image colour resolve copies with draw readers (the bloom "
                      "copies 851->852 and the final 850->869) are not recorded; the readers sample the source surface "
                      "until its next write, copy-on-write before it, debt carried across the frame end. Exact. "
                      "0 = today's path")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_post2_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "E9 micro-oracle: every N-th planned frame one renamed copy is recorded as today while the "
                      "rename stays; source and texture are compared at the window end, both eyes, whole image "
                      "(logcat GTA4ND nd-post2-oracle). 0 = off")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_post2_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "E9 negative controls (with the oracle; bit mask): 1 = on an oracle frame the feedback copy is "
                      "watched past its writer (a rename without copy-on-write); 2 = the carry compare's second readback "
                      "one frame late (after the next frame rewrote the source). Both must report CONTROL_OK. 0 = off")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
// Refusal reasons of candidates with readers (first one wins), logged r_<name>:<count>.
enum : uint32_t {
  kNdBcrRefOk = 0, kNdBcrRefBackend, kNdBcrRefDiag, kNdBcrRefLite, kNdBcrRefShape, kNdBcrRefRect, kNdBcrRefTexture,
  kNdBcrRefView, kNdBcrRefSurface, kNdBcrRefOwner, kNdBcrRefFormat, kNdBcrRefMono, kNdBcrRefFull, kNdBcrRefWalk,
  kNdBcrRefCount
};
constexpr const char* kNdBcrRefNames[kNdBcrRefCount] = {"ok",    "backend", "diag",   "lite",  "shape",
                                                        "rect",  "texture", "view",   "surface", "owner",
                                                        "format", "mono",   "full",   "walk"};
// Counters (per report window).
// Slots up to kNdBcrCBound are logged per frame; the rest as totals. applied counts the skipped copies (the carry
// oracle's item included); sampled the in-frame oracle's item (its copy recorded): applied + sampled = the renames.
enum : uint32_t {
  kNdBcrCFrames = 0, kNdBcrCCand, kNdBcrCNoRead, kNdBcrCPlanned, kNdBcrCApplied, kNdBcrCSampled, kNdBcrCFallback, kNdBcrCOther,
  kNdBcrCBroken, kNdBcrCCow, kNdBcrCFrameEnd, kNdBcrCEndPaid, kNdBcrCReaders, kNdBcrCBound, kNdBcrCCarry, kNdBcrCNeg,
  kNdBcrCPaidStart, kNdBcrCSuperseded, kNdBcrCLatePaid, kNdBcrCOvertaken, kNdBcrCSMoved, kNdBcrCLost, kNdBcrCBindMiss,
  kNdBcrCExact, kNdBcrCDiff, kNdBcrCCarryExact, kNdBcrCCarryDiff, kNdBcrCNegOk, kNdBcrCNegMissed,
  kNdBcrCSlots
};
constexpr const char* kNdBcrCNames[kNdBcrCSlots] = {
    "frames", "cand",   "noread", "planned", "applied", "sampled", "fallback", "other", "broken", "cow",  "frame_end", "end_paid",
    "readers", "bound", "carry", "neg",   "paid_start", "superseded", "late_paid", "overtaken", "s_moved", "lost",
    "bind_miss", "exact", "diff", "carry_exact", "carry_diff", "neg_ok", "neg_missed"};
constexpr uint32_t kNdBcrReportEvery = 150;

uint32_t NdBcrTexelBytes(VkFormat format) {
  switch (format) {
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R16G16B16A16_UNORM:
    case VK_FORMAT_R32G32_SFLOAT:
      return 8;
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
    case VK_FORMAT_R32_SFLOAT:
    case VK_FORMAT_R16G16_SFLOAT:
      return 4;
    default:
      return 0;
  }
}
}  // namespace

struct Gta4NativeGraphicsSystem::NdBcrState {
  const ui::vulkan::VulkanDevice* device = nullptr;
  uint32_t bits = 0, oracle = 0, neg = 0;
  uint32_t plan_frame = UINT32_MAX;
  size_t plan_size = 0;
  uint64_t oracle_counter = 0, sample_counter = 0;
  struct Item {
    bool rename = false;     // false: the negative control's watched feedback copy (copy recorded, no rename)
    size_t x = SIZE_MAX, end = SIZE_MAX, cmp_at = SIZE_MAX;
    uint32_t end_kind = 0, readers = 0;
    bool release = false;    // a kReleaseResource in the window: the debt is paid at the frame end, not carried
    bool no_carry = false;   // T is this frame's present source (RecordPresent reads it after the loop)
    quest_ndp::NdpId start = nullptr;
    NativeSurfaceImage* s = nullptr;
    VkImage s_image = VK_NULL_HANDLE;
    uint64_t s_lifetime = 0;
    NativeTextureImage* t = nullptr;
    uint64_t t_gen = 0;
    VkImage t_image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;  // S's view in T's slot (walk)
    uint64_t lifetime = 0;
    // walk
    bool installed = false, active = false, ended = false;
    uint32_t bound = 0;      // binding audit: draws prepared with S's view in T's slot (== readers when exact)
    // record
    bool sample = false, reached = false, skipped = false, in_window = false, watch = false;
    bool carry = false;      // the carry oracle's item (renamed; S read back at the frame end and the next start)
    int debt = -1;
  };
  std::array<Item, kNdBcrMaxItems + 1> items{};  // (+1: the negative control's watched copy)
  uint32_t count = 0;
  // Binding audit (prepare walk): the draws counted as bound to an item's view (the in-frame reuse of such a draw
  // inherits it). Cleared per plan; a few entries per frame.
  std::vector<std::pair<const NativeCommand*, uint32_t>> audit;
  uint32_t bind_miss_logs = 0;
  struct Debt {
    bool open = false;
    NativeSurfaceImage* s = nullptr;
    VkImage s_image = VK_NULL_HANDLE;
    uint64_t s_lifetime = 0;
    NativeTextureImage* t = nullptr;
    uint64_t t_gen = 0;
    VkImage t_image = VK_NULL_HANDLE;
    uint32_t frame = UINT32_MAX;  // the plan frame that opened it
    // S's colour writer serial at the skip, T's after the skip's content commit (NdBcrAfterResolve).
    uint64_t s_serial = 0, t_serial = 0;
    bool t_serial_set = false;
    // this plan's decision (NdBcrDebtPlan + the superseding resolve's native shape)
    bool pay_at_start = true;
    quest_ndp::NdpId supersede_cmd = nullptr;
  };
  std::array<Debt, kNdBcrMaxItems> debts{};
  std::array<uint64_t, kNdBcrCSlots> c{};
  std::array<uint64_t, kNdBcrRefCount> refused{};
  std::array<uint64_t, kNdBcrEndCount> end_kinds{};
  uint32_t report_frames = 0;
  uint64_t plan_ns = 0, plan_max_ns = 0, plan_n = 0, visited = 0;
  uint64_t oracle_frames = 0;  // oracle frames with a rename (NdBcrOraclePick alternates rename / carry)
  // One-shot plan lines (first 4, then on a change of shape at most every kNdBcrReportEvery plans).
  std::string last_shape;
  uint32_t shape_logs = 0, since_shape_log = 0;
  // Readback compare (one pending at a time).
  struct Compare {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* mapping = nullptr;
    VkDeviceSize capacity = 0;
    bool coherent = false, failed = false, pending = false, neg = false;
    uint32_t slot = 0, frame = 0, eyes = 0, width = 0, height = 0, texel = 0;
    uint64_t latch = 0;
    size_t x = SIZE_MAX;
    VkDeviceSize offset[2][2] = {};  // [eye][S / T] (carry: [eye][S at the frame end / S one boundary later])
    // Carry kind: 1 = the frame-end half recorded, the next frame start records the second; 2 = (neg 2) the
    // next frame's END records it. The pending readback waits (slot UINT32_MAX) meanwhile.
    uint32_t carry = 0;
    bool carry_done = false;  // the pending compare is a carry one (both halves recorded)
    int carry_debt = -1;
    NativeSurfaceImage* carry_s = nullptr;
    VkImage carry_image = VK_NULL_HANDLE;
    uint64_t carry_lifetime = 0;
  } cmp;
  uint32_t slot = 0;
  uint64_t latch = 0;
};

// The native shape of a candidate / superseding resolve: a whole-image 1:1 kCopy of a colour surface whose content is
// its own image into a texture of the same format and size, eye images. 0 = ok, else a kNdBcrRef reason.
uint32_t Gta4NativeGraphicsSystem::NdBcrShape(const NativeCommand& command, NativeSurfaceImage** out_s,
                                             NativeTextureImage** out_t) {
  if (out_s) *out_s = nullptr;
  if (out_t) *out_t = nullptr;
  if (command.type != CommandType::kResolve || !command.resolve_destination ||
      command.bytes.size() < sizeof(ResolveCommand))
    return kNdBcrRefShape;
  ResolveCommand r;
  std::memcpy(&r, command.bytes.data(), sizeof(r));
  const uint32_t flags = NormalizeResolveSampleFlags(r.flags, r.source.sample_type);
  if ((flags & 7u) == 4u || (flags & (kNdR3ResolveClearColor | kNdR3ResolveClearDepth)) || r.parameters_valid ||
      NativeResolveExponent(flags) != 0)
    return kNdBcrRefShape;
  if (r.destination_level || r.destination_slice_or_face ||
      (r.destination_point_valid && (r.destination_point.x || r.destination_point.y)))
    return kNdBcrRefRect;
  const auto te = native_texture_images_.find(command.resolve_destination->generation);
  if (te == native_texture_images_.end() || !te->second) return kNdBcrRefTexture;
  NativeTextureImage& t = *te->second;
  if (t.aspect != VK_IMAGE_ASPECT_COLOR_BIT || t.is_reflection || !t.source || t.source->packed_depth_source ||
      t.source->info.dimension != xenos::DataDimension::k2DOrStacked || t.source->info.is_stacked ||
      t.view_type != VK_IMAGE_VIEW_TYPE_2D || t.mip_levels != 1 || t.samples != VK_SAMPLE_COUNT_1_BIT ||
      t.packed_stencil_view || t.descriptor_retirement_queued || !t.resource.view || !t.resource.image)
    return kNdBcrRefTexture;
  const auto identity = [](VkComponentSwizzle swizzle, VkComponentSwizzle self) {
    return swizzle == VK_COMPONENT_SWIZZLE_IDENTITY || swizzle == self;
  };
  if (!identity(t.view_components.r, VK_COMPONENT_SWIZZLE_R) || !identity(t.view_components.g, VK_COMPONENT_SWIZZLE_G) ||
      !identity(t.view_components.b, VK_COMPONENT_SWIZZLE_B) || !identity(t.view_components.a, VK_COMPONENT_SWIZZLE_A))
    return kNdBcrRefView;
  // The texture's eye test before the surface lookups (texture_resource_mutex_, the placement owner): most kCopy
  // resolves of a frame are mono.
  if (!quest_stereo::RightEye(t.resource.image)) return kNdBcrRefMono;
  // A guest multisampled view takes the programmable path (not kCopy).
  GuestSurfaceView view{};
  if (!DecodeGuestSurfaceView(r.source, false, view) || view.msaa_samples != xenos::MsaaSamples::k1X)
    return kNdBcrRefShape;
  NativeSurfaceImage* s = GetOrCreateSurfaceImage(r.source, false, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
  if (!s) return kNdBcrRefSurface;
  // RecordResolve reads the placement owner: it must be S itself (S's writers are the commands attaching S's handle -
  // the planner's identity; content in another image would be written by another handle).
  if (const NativePlacementOwner* owner = FindPlacementOwner(r.source, false); owner && owner->image && owner->image != s)
    return kNdBcrRefOwner;
  if (s->is_reflection || s->aspect != VK_IMAGE_ASPECT_COLOR_BIT || s->samples != VK_SAMPLE_COUNT_1_BIT ||
      !s->resource.image || !s->resource.view || !s->ever_written || !s->aspect_content.Has(VK_IMAGE_ASPECT_COLOR_BIT) ||
      pending_surface_release_ids_.contains(s->lifetime_id) || s->descriptor.handle != r.source.handle)
    return kNdBcrRefSurface;
  if (s->format != t.format || s->width != t.width || s->height != t.height || s->logical_width != t.logical_width ||
      s->logical_height != t.logical_height || !NdBcrTexelBytes(s->format))
    return kNdBcrRefFormat;
  if (r.source_rectangle_valid &&
      (r.source_rectangle.left > 0 || r.source_rectangle.top > 0 ||
       r.source_rectangle.right < int32_t(s->logical_width) || r.source_rectangle.bottom < int32_t(s->logical_height)))
    return kNdBcrRefRect;
  // Eye images with right-eye twins (the readers' right-eye replay samples the twin of S's view; the oracle compares
  // both eyes; the payment copy is repeated on the twins).
  if (!quest_stereo::RightEye(s->resource.image)) return kNdBcrRefMono;
  if (out_s) *out_s = s;
  if (out_t) *out_t = &t;
  return kNdBcrRefOk;
}

// ---------------------------------------------------------------------------------- plan ----
void Gta4NativeGraphicsSystem::NdBcrPlanFrame(const std::vector<NativeCommand*>& commands, uint32_t submitted_frame) {
  nd_bcr_walk_next_ = SIZE_MAX;
  nd_bcr_audit_ = false;
  const uint32_t bits = REXCVAR_GET(gta4_quest_nd_post2) & kNdPost2Known;
  if (!bits && !nd_bcr_) return;
  if (!nd_bcr_) nd_bcr_ = std::make_shared<NdBcrState>();
  NdBcrState& s = *nd_bcr_;
  const uint64_t t0 = NdNowNs();
  s.device = static_cast<ui::vulkan::VulkanProvider*>(provider_.get())->vulkan_device();
  s.bits = bits;
  s.oracle = REXCVAR_GET(gta4_quest_nd_post2_oracle);
  s.neg = REXCVAR_GET(gta4_quest_nd_post2_neg);
  s.plan_frame = submitted_frame;
  s.plan_size = commands.size();
  s.count = 0;
  for (NdBcrState::Item& it : s.items) it = NdBcrState::Item{};
  s.audit.clear();
  const NdLiteView* const lite = nd_lite_view_;
  // Debts open from the previous frame: paid at this frame's start unless superseded (decided whatever the cvar says
  // now: turning E9 off pays its debts the same way).
  {
    std::array<uint64_t, kNdBcrMaxItems> gens{};
    bool any = false;
    for (size_t k = 0; k < s.debts.size(); ++k) {
      NdBcrState::Debt& d = s.debts[k];
      d.pay_at_start = true;
      d.supersede_cmd = nullptr;
      gens[k] = d.open ? d.t_gen : 0;
      any |= d.open;
    }
    if (any && lite) {
      std::array<NdBcrDebtDecision, kNdBcrMaxItems> dec{};
      s.visited += NdBcrDebtPlan(*lite, gens.data(), gens.size(), dec.data());
      for (size_t k = 0; k < s.debts.size(); ++k) {
        NdBcrState::Debt& d = s.debts[k];
        if (!d.open || dec[k].pay || dec[k].supersede_at >= commands.size()) continue;
        // The superseding resolve must rewrite T whole: the same native shape as a candidate, into this very T.
        NativeSurfaceImage* ss = nullptr;
        NativeTextureImage* st = nullptr;
        if (NdBcrShape(*Cmd(commands, dec[k].supersede_at), &ss, &st) != kNdBcrRefOk || st != d.t) continue;
        d.pay_at_start = false;
        d.supersede_cmd = Id(commands, dec[k].supersede_at);
      }
    }
  }
  const auto finish = [&] {
    const uint64_t ns = NdNowNs() - t0;
    s.plan_ns += ns;
    s.plan_max_ns = std::max(s.plan_max_ns, ns);
    ++s.plan_n;
  };
  if (!bits) return finish();
  ++s.c[kNdBcrCFrames];
  const bool paged = native_descriptor_backend_ == NativeDescriptorBackend::kIndexed && native_descriptor_paging_;
  const bool diagnostic = ShouldLogDiagnosticFrame(submitted_frame) ||
                          CachedDiagnosticsEnabled(rex::diagnostics::Category::kNativeProbes);
  if (!lite) { ++s.refused[kNdBcrRefLite]; return finish(); }
  if (!paged) { ++s.refused[kNdBcrRefBackend]; return finish(); }
  if (diagnostic) { ++s.refused[kNdBcrRefDiag]; return finish(); }
  const bool sample_frame = s.oracle && ++s.oracle_counter % s.oracle == 0;
  bool neg_planned = false;
  std::string shape;
  for (const uint32_t i32 : lite->f->resolves) {
    const size_t i = i32;
    if (i >= commands.size()) break;
    const NdCmdLite& rec = lite->Rec(i);
    if (!NdBcrCandidate(rec)) continue;
    ++s.c[kNdBcrCCand];
    // The native shape first (a few lookups): only whole-image eye kCopy resolves are scanned.
    NativeSurfaceImage* ss = nullptr;
    NativeTextureImage* st = nullptr;
    if (const uint32_t why = NdBcrShape(*Cmd(commands, i), &ss, &st); why != kNdBcrRefOk) {
      ++s.refused[why < kNdBcrRefCount ? why : 0];
      continue;
    }
    const NdBcrScan scan = NdBcrScanWindow(*lite, i);
    s.visited += scan.visited;
    if (!scan.readers) {
      ++s.c[kNdBcrCNoRead];
      // The negative control: the feedback copy (first later command writes S and samples T), watched past it.
      if (sample_frame && (s.neg & kNdBcrNegWriter) && !neg_planned && scan.end_kind == kNdBcrEndWriter &&
          scan.end_reads && s.count < s.items.size()) {
        NdBcrState::Item& it = s.items[s.count++];
        it.rename = false;
        it.x = i;
        it.end = scan.end;
        it.cmp_at = scan.end + 1;  // one command after the writer: the rename WITHOUT copy-on-write
        it.end_kind = scan.end_kind;
        it.start = Id(commands, i);
        it.s = ss;
        it.s_image = ss->resource.image;
        it.s_lifetime = ss->lifetime_id;
        it.t = st;
        it.t_gen = rec.a;
        it.t_image = st->resource.image;
        it.sample = true;
        neg_planned = true;
        ++s.c[kNdBcrCNeg];
      }
      continue;
    }
    uint32_t renames = 0;
    for (uint32_t k = 0; k < s.count; ++k) renames += s.items[k].rename ? 1u : 0u;
    if (renames >= kNdBcrMaxItems || s.count >= s.items.size()) { ++s.refused[kNdBcrRefFull]; continue; }
    NdBcrState::Item& it = s.items[s.count++];
    it.rename = true;
    it.x = i;
    it.end = scan.end;
    it.end_kind = scan.end_kind;
    it.readers = scan.readers;
    it.release = scan.release;
    it.start = Id(commands, i);
    it.s = ss;
    it.s_image = ss->resource.image;
    it.s_lifetime = ss->lifetime_id;
    it.t = st;
    it.t_gen = rec.a;
    it.t_image = st->resource.image;
    ++s.c[kNdBcrCPlanned];
    s.c[kNdBcrCReaders] += scan.readers;
    ++s.end_kinds[scan.end_kind < kNdBcrEndCount ? scan.end_kind : 0];
    nd_bcr_walk_next_ = std::min(nd_bcr_walk_next_, i + 1);  // (the install)
    shape += fmt::format(" {}>{}:{} r{} {}x{}{}", i, scan.end == SIZE_MAX ? std::string("end") : std::to_string(scan.end - i),
                         kNdBcrEndNames[scan.end_kind < kNdBcrEndCount ? scan.end_kind : 0], scan.readers, ss->width,
                         ss->height, scan.release ? " rel" : "");
  }
  // The oracle samples one rename per oracle frame (round robin) - not on the negative control's frame. Every
  // other oracle frame with a window reaching the frame end (no release in it) takes the carry kind.
  if (sample_frame && !neg_planned) {
    uint32_t renames = 0, carriable = 0;
    const auto can_carry = [](const NdBcrState::Item& it) { return it.rename && it.end == SIZE_MAX && !it.release; };
    for (uint32_t k = 0; k < s.count; ++k) {
      renames += s.items[k].rename ? 1u : 0u;
      carriable += can_carry(s.items[k]) ? 1u : 0u;
    }
    if (renames) {
      const bool carry = NdBcrOraclePick(s.oracle_frames++, carriable != 0) == kNdBcrOracleCarry;
      uint32_t pick = NdBcrSamplePick(s.sample_counter++, carry ? carriable : renames);
      for (uint32_t k = 0; k < s.count; ++k) {
        if (carry ? !can_carry(s.items[k]) : !s.items[k].rename) continue;
        if (!pick--) {
          (carry ? s.items[k].carry : s.items[k].sample) = true;
          break;
        }
      }
    }
  }
  // One-shot plan line: the first plans, then on a change of the frame's shape (indices relative to each resolve).
  ++s.since_shape_log;
  if (s.count && (s.shape_logs < 4 || (shape != s.last_shape && s.since_shape_log >= kNdBcrReportEvery))) {
    ++s.shape_logs;
    s.since_shape_log = 0;
    s.last_shape = shape;
    NdLog(fmt::format("nd-post2-plan f={} renames:{}{}", submitted_frame, shape.empty() ? " -" : shape,
                      neg_planned ? " (+neg watch)" : ""));
  }
  finish();
}

// Top of a prepare walk step (index = the walk's command index >= nd_bcr_walk_next_): install / remove the renames.
bool Gta4NativeGraphicsSystem::NdBcrWalk(size_t index) {
  nd_bcr_walk_next_ = SIZE_MAX;
  nd_bcr_audit_ = false;
  if (!nd_bcr_) return false;
  NdBcrState& s = *nd_bcr_;
  bool changed = false, audit = false;
  size_t next = SIZE_MAX;
  for (uint32_t k = 0; k < s.count; ++k) {
    NdBcrState::Item& it = s.items[k];
    if (!it.rename) continue;
    if (!it.installed && !it.ended && index > it.x + 1) {  // (never: the walk visits every index; defensive)
      it.ended = true;
      ++s.refused[kNdBcrRefWalk];
    }
    if (!it.installed && !it.ended && index == it.x + 1) {
      // A planned resolve swap at X (or earlier) already rebinds T / moved another image into S: no rename.
      if (prepared_texture_views_.contains(it.t) || prepared_surface_views_.contains(it.s) ||
          it.s->resource.image != it.s_image || !it.s->resource.view) {
        it.ended = true;
        ++s.refused[kNdBcrRefWalk];
        continue;
      }
      if (!it.s->swap_descriptor_lifetime) {
        if (next_native_image_lifetime_ == std::numeric_limits<uint64_t>::max()) {
          it.ended = true;
          ++s.refused[kNdBcrRefWalk];
          continue;
        }
        it.s->swap_descriptor_lifetime = ++next_native_image_lifetime_;
      }
      it.view = it.s->resource.view;
      it.lifetime = it.s->swap_descriptor_lifetime;
      prepared_texture_views_[it.t] = {it.view, it.lifetime};
      it.installed = it.active = true;
      changed = true;
    }
    if (it.active && index >= it.end) {
      const auto entry = prepared_texture_views_.find(it.t);
      if (entry != prepared_texture_views_.end() && entry->second.view == it.view) prepared_texture_views_.erase(entry);
      it.active = false;
      it.ended = true;
      changed = true;
    }
    // the next index this item needs the walk at: SIZE_MAX once a frame-end window is installed.
    next = std::min(next, NdBcrWalkNext(it.installed, it.ended, it.x, it.end));
    audit |= it.active && it.bound < it.readers;
  }
  nd_bcr_walk_next_ = next;
  nd_bcr_audit_ = audit;
  return changed;
}

// Binding audit, the prepare walk's swapped-view branch while nd_bcr_audit_: `command` binds `view` in some
// stage. Counts the draw once per item whose view it is; the audit stops once every open window's readers are
// bound (no per-draw test for the rest of the frame).
void Gta4NativeGraphicsSystem::NdBcrNoteBound(const NativeCommand& command, VkImageView view) {
  if (!nd_bcr_) return;
  NdBcrState& s = *nd_bcr_;
  bool more = false;
  for (uint32_t k = 0; k < s.count; ++k) {
    NdBcrState::Item& it = s.items[k];
    if (!it.rename || !it.active) continue;
    if (it.view == view) {
      bool dup = false;
      for (auto e = s.audit.rbegin(); e != s.audit.rend() && e->first == &command; ++e) dup |= e->second == k;
      if (!dup) {
        s.audit.emplace_back(&command, k);
        ++it.bound;
      }
    }
    more |= it.bound < it.readers;
  }
  nd_bcr_audit_ = more;
}

// The in-frame reuse hit (CopyNativePreparedTextureBindings from `source`) while nd_bcr_audit_: the draw inherits
// the source's bindings - counted for every item the source was counted for (the prepared caches reset at every
// install / end, so the source was prepared in the same rename state).
void Gta4NativeGraphicsSystem::NdBcrNoteReuse(const NativeCommand& command, const NativeCommand& source) {
  if (!nd_bcr_) return;
  NdBcrState& s = *nd_bcr_;
  const size_t n = s.audit.size();
  for (size_t e = 0; e < n; ++e) {
    if (s.audit[e].first != &source) continue;
    const uint32_t k = s.audit[e].second;
    if (k < s.count && s.items[k].active) {
      s.audit.emplace_back(&command, k);
      ++s.items[k].bound;
    }
  }
  bool more = false;
  for (uint32_t k = 0; k < s.count; ++k) more |= s.items[k].rename && s.items[k].active && s.items[k].bound < s.items[k].readers;
  nd_bcr_audit_ = more;
}

// ------------------------------------------------------------------------------- debts ----
// Both objects of an open debt still exist with the images it was opened on.
bool Gta4NativeGraphicsSystem::NdBcrDebtAlive(int debt) {
  if (!nd_bcr_ || debt < 0 || size_t(debt) >= nd_bcr_->debts.size()) return false;
  const NdBcrState::Debt& d = nd_bcr_->debts[size_t(debt)];
  bool s_alive = false;
  for (const auto& candidate : native_surface_images_)
    if (candidate.get() == d.s) {
      s_alive = d.s->lifetime_id == d.s_lifetime && d.s->resource.image == d.s_image;
      break;
    }
  const auto te = native_texture_images_.find(d.t_gen);
  return s_alive && te != native_texture_images_.end() && te->second.get() == d.t && d.t->resource.image == d.t_image;
}

bool Gta4NativeGraphicsSystem::NdBcrPay(VkCommandBuffer command_buffer, int debt, uint32_t counter) {
  if (!nd_bcr_ || debt < 0 || size_t(debt) >= nd_bcr_->debts.size() || !command_buffer) return false;
  NdBcrState& s = *nd_bcr_;
  NdBcrState::Debt& d = s.debts[size_t(debt)];
  if (!d.open || !s.device) return false;
  const bool alive = NdBcrDebtAlive(debt);
  d.open = false;
  if (!alive) {
    ++s.c[kNdBcrCLost];
    NdLog(fmt::format("nd-post2: debt LOST f={} (the source surface or the texture is gone)", s.plan_frame));
    return false;
  }
  NativeSurfaceImage& src = *d.s;
  NativeTextureImage& dst = *d.t;
  // T rewritten since the skip -> overtaken (dropped, no copy); S written since -> broken.
  const uint32_t check = NdBcrDebtCheck(src.aspect_content.color.writer_serial, d.s_serial,
                                        d.t_serial_set ? dst.aspect_content.color.writer_serial : 0,
                                        d.t_serial_set ? d.t_serial : 0);
  if (check == kNdBcrDebtOvertaken) {
    ++s.c[kNdBcrCOvertaken];
    NdLog(fmt::format("nd-post2: debt overtaken f={} (the texture was rewritten after the skip; dropped)", s.plan_frame));
    return false;
  }
  if (check == kNdBcrDebtSMoved) {
    ++s.c[kNdBcrCBroken];
    ++s.c[kNdBcrCSMoved];
    NdLog(fmt::format("nd-post2: broken f={} (the source was written while its debt was open: serial {} -> {}; "
                      "paid with the newer content)",
                      s.plan_frame, d.s_serial, src.aspect_content.color.writer_serial));
  }
  const auto& dfn = s.device->functions();
  const NativeImageLayoutSynchronization ss = ImageLayoutSynchronization(src.layout, src.aspect);
  const NativeImageLayoutSynchronization ds = ImageLayoutSynchronization(dst.layout, dst.aspect);
  NdLaBarrier(dfn, command_buffer, src.resource.image, VK_IMAGE_ASPECT_COLOR_BIT, src.layout,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, ss.stages | VK_PIPELINE_STAGE_TRANSFER_BIT, ss.access,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  NdLaBarrier(dfn, command_buffer, dst.resource.image, VK_IMAGE_ASPECT_COLOR_BIT, dst.layout,
              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, ds.stages | VK_PIPELINE_STAGE_TRANSFER_BIT, ds.access,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  // The old kCopy of RecordResolve: the whole image 1:1 (the plan required a whole-image copy of equal extents).
  VkImageCopy copy{};
  copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.extent = {src.width, src.height, 1};
  dfn.vkCmdCopyImage(command_buffer, src.resource.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.resource.image,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  NdLaBarrier(dfn, command_buffer, dst.resource.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
              VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  src.layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  dst.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  // this submission reads S and writes T (as ExecuteResolveSwap / R4 stage them): a payment when T is otherwise
  // untouched this frame must keep both alive until it retires.
  MarkNativeSurfaceImageUsed(src);
  dst.last_used_frame = std::max(dst.last_used_frame, active_texture_frame_);
  dst.last_used_submission = std::max(dst.last_used_submission,
                                      submission_tracker_ ? submission_tracker_->GetCurrentSubmission() : uint64_t(0));
  StageNativeTextureFlightResources(dst);
#if REX_PLATFORM_ANDROID
  if (quest_stereo::FlowActive()) quest_stereo::NoteHostPass(command_buffer, "e9-pay");
#endif
  ++s.c[counter < kNdBcrCSlots ? counter : kNdBcrCCow];
  return true;
}

// S back to the readers' layout (their descriptors say SHADER_READ_ONLY), outside any scope.
void Gta4NativeGraphicsSystem::NdBcrRestore(VkCommandBuffer command_buffer, NativeSurfaceImage& surface) {
  if (surface.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || !nd_bcr_ || !nd_bcr_->device) return;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(surface.layout, surface.aspect);
  NdLaBarrier(nd_bcr_->device->functions(), command_buffer, surface.resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
              surface.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, sync.stages | VK_PIPELINE_STAGE_TRANSFER_BIT,
              sync.access, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              VK_ACCESS_SHADER_READ_BIT);
  surface.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

void Gta4NativeGraphicsSystem::NdBcrUpdateDue() {
  nd_bcr_due_ = SIZE_MAX;
  if (!nd_bcr_) return;
  const NdBcrState& s = *nd_bcr_;
  for (uint32_t k = 0; k < s.count; ++k) {
    const NdBcrState::Item& it = s.items[k];
    if (it.rename && it.in_window && it.end != SIZE_MAX) nd_bcr_due_ = std::min(nd_bcr_due_, it.end);
    if (!it.rename && it.watch && it.cmp_at != SIZE_MAX) nd_bcr_due_ = std::min(nd_bcr_due_, it.cmp_at);
  }
}

// ------------------------------------------------------------------------------ record ----
// RecordNativeFrame, after NdR3ChainFrameStart (inside the stereo frame, before the first command).
void Gta4NativeGraphicsSystem::NdBcrFrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame,
                                              uint64_t present_generation) {
  nd_bcr_frame_ = 0;
  nd_bcr_due_ = SIZE_MAX;
  if (!nd_bcr_) return;
  NdBcrState& s = *nd_bcr_;
  s.slot = active_frame_slot_ & 1u;
  ++s.latch;
  // the carry oracle's second readback of S - before any payment / supersede of this frame (neg 2: moved to
  // this frame's end).
  if (s.cmp.pending && s.cmp.carry == 1) {
    if (s.cmp.neg) s.cmp.carry = 2;
    else NdBcrCarrySecond(command_buffer);
  }
  const bool planned = s.plan_frame == submitted_frame && s.plan_size == current_frame_.size();
  for (size_t k = 0; k < s.debts.size(); ++k)
    if (s.debts[k].open && (!planned || s.debts[k].pay_at_start)) NdBcrPay(command_buffer, int(k), kNdBcrCPaidStart);
  if (!planned) {
    bool installed = false;
    for (uint32_t k = 0; k < s.count; ++k) installed |= s.items[k].installed;
    if (installed && s.plan_frame == submitted_frame) {
      ++s.c[kNdBcrCBroken];
      NdLog(fmt::format("nd-post2: broken f={} (the plan's command count differs from the recorded frame)",
                        submitted_frame));
    }
    s.count = 0;
    if (s.report_frames) ++s.report_frames;
    return;
  }
  bool any = false, supersede = false;
  for (uint32_t k = 0; k < s.count; ++k) {
    NdBcrState::Item& it = s.items[k];
    if (it.rename && present_generation && it.t_gen == present_generation) it.no_carry = true;
    any |= it.rename ? it.installed : true;
    // the binding audit of the walk - every reader must have been prepared with S's view.
    if (it.rename && it.installed) {
      s.c[kNdBcrCBound] += it.bound;
      if (it.bound != it.readers) {
        ++s.c[kNdBcrCBindMiss];
        if (s.bind_miss_logs < 16) {
          ++s.bind_miss_logs;
          NdLog(fmt::format("nd-post2: bind_miss f={} x={} readers={} bound={} (a reader prepared without S's view; "
                            "gta4_quest_lean_bindings must be 0)",
                            submitted_frame, it.x, it.readers, it.bound));
        }
      }
    }
  }
  // Bit 2: a carried debt waits for its superseding resolve (NdBcrAtResolve / NdBcrAfterResolve must see it).
  for (const NdBcrState::Debt& d : s.debts) supersede |= d.open && d.supersede_cmd;
  nd_bcr_frame_ = uint8_t((any ? 1u : 0u) | (supersede ? 2u : 0u));
  if (s.bits || s.report_frames) ++s.report_frames;
}

// RecordResolve, kCopy branch (colour), right after D2's hook. True: the copy is not recorded (the caller commits the
// content state as the copy would and records the resolve's clears - none on a planned resolve).
bool Gta4NativeGraphicsSystem::NdBcrAtResolve(VkCommandBuffer command_buffer, const NativeCommand& command,
                                             NativeSurfaceImage& source, NativeTextureImage& destination, bool full) {
  NdBcrState& s = *nd_bcr_;
  NdBcrState::Item* it = nullptr;
  for (uint32_t k = 0; k < s.count && !it; ++k)
    if (s.items[k].start == &command) it = &s.items[k];
  // A carried debt on this texture reaches the resolve the plan superseded it with (no reader of T before it). Closed
  // only by a whole-image copy (`full`: a copy rewrites T; a rename opens a new debt); a partial one is preceded by
  // the payment while S still holds the skipped content (its writer serial), else the debt is LOST.
  for (size_t k = 0; k < s.debts.size(); ++k) {
    NdBcrState::Debt& d = s.debts[k];
    if (!d.open || d.t != &destination || d.frame == s.plan_frame) continue;
    const bool s_same = NdBcrDebtAlive(int(k)) && d.s->aspect_content.color.writer_serial == d.s_serial;
    switch (NdBcrSupersede(full, s_same)) {
      case kNdBcrSupersedeClose:
        d.open = false;
        ++s.c[kNdBcrCSuperseded];
        break;
      case kNdBcrSupersedePayFirst:
        NdBcrPay(command_buffer, int(k), kNdBcrCLatePaid);
        break;
      default:
        d.open = false;
        ++s.c[kNdBcrCLost];
        NdLog(fmt::format("nd-post2: debt LOST f={} (a partial resolve into the texture after its source changed)",
                          s.plan_frame));
        break;
    }
  }
  if (!it) return false;
  it->reached = true;
  if (!it->rename) {  // the negative control's watched copy: recorded as today
    it->watch = it->sample;
    return false;
  }
  if (!it->installed) return false;
  const bool match = full && &source == it->s && source.resource.image == it->s_image && &destination == it->t &&
                     destination.resource.image == it->t_image && source.aspect_content.Has(VK_IMAGE_ASPECT_COLOR_BIT) &&
                     source.width == destination.width && source.height == destination.height;
  it->in_window = true;  // the draws were prepared against S's view either way: S must stay readable
  if (!match) {
    ++s.c[kNdBcrCBroken];
    NdLog(fmt::format("nd-post2: broken f={} x={} (the resolve's source / destination / extent changed)", s.plan_frame,
                      it->x));
    return false;
  }
  if (it->sample || g_nd_r3.old_path) {
    // Oracle frame (or an R3 old-path frame): the copy is recorded as today; the readers read S (unchanged in the
    // window), the compare at the window end checks it. AfterResolve brings S back to the readers' layout.
    if (it->sample) {
      ++s.c[kNdBcrCSampled];
      it->watch = true;
    } else {
      ++s.c[kNdBcrCFallback];
    }
    return false;
  }
  // The copy's source transition, to the readers' layout.
  NdBcrRestore(command_buffer, source);
  int slot = -1;
  for (size_t k = 0; k < s.debts.size() && slot < 0; ++k)
    if (!s.debts[k].open || s.debts[k].t == &destination) slot = int(k);
  if (slot < 0) {  // (never with kNdBcrMaxItems renames per frame and one debt per texture: record the copy)
    ++s.c[kNdBcrCFallback];
    return false;
  }
  NdBcrState::Debt& d = s.debts[size_t(slot)];
  d = NdBcrState::Debt{};
  d.open = true;
  d.s = &source;
  d.s_image = source.resource.image;
  d.s_lifetime = source.lifetime_id;
  d.s_serial = source.aspect_content.color.writer_serial;  // (T's: NdBcrAfterResolve, after the content commit)
  d.t = &destination;
  d.t_gen = it->t_gen;
  d.t_image = destination.resource.image;
  d.frame = s.plan_frame;
  it->debt = slot;
  it->skipped = true;
  ++s.c[kNdBcrCApplied];
  // The skipped copy consumed S (its source); the readers consume T's own view (their quest_sampled_views), so a
  // later payment copy into T is never dead-skipped.
  quest_stereo::NoteSampledViews(command_buffer, &source.resource.view, 1);
  return true;
}

// The record loop, after RecordResolve returned `recorded` for `command` (outside any scope).
void Gta4NativeGraphicsSystem::NdBcrAfterResolve(VkCommandBuffer command_buffer, const NativeCommand& command,
                                                bool recorded, uint32_t submitted_frame) {
  NdBcrState& s = *nd_bcr_;
  const auto rewritten = [&](const NativeTextureImage* t, uint64_t gen) {
    const auto entry = native_texture_images_.find(gen);
    return t && entry != native_texture_images_.end() && entry->second.get() == t &&
           t->content.last_resolved_frame == submitted_frame;
  };
  for (uint32_t k = 0; k < s.count; ++k) {
    NdBcrState::Item& it = s.items[k];
    if (it.start != &command) continue;
    if (!it.rename) {
      it.watch = it.sample;  // (also when another operation recorded the copy)
      continue;
    }
    if (!it.installed) continue;
    if (it.skipped && it.debt >= 0) {  // T's serial after the skip's content commit
      NdBcrState::Debt& d = s.debts[size_t(it.debt)];
      if (d.open && d.t == it.t && !d.t_serial_set) {
        d.t_serial = it.t->aspect_content.color.writer_serial;
        d.t_serial_set = true;
      }
    }
    if (!it.reached) {
      // The resolve took another path (not kCopy) or failed before it: the readers sample S anyway. Exact only when T
      // was rewritten from S (then S = T); counted.
      ++s.c[kNdBcrCOther];
      it.in_window = true;
      it.watch = it.sample;  // (an oracle frame still compares S with T at the window end)
      if (!recorded || !rewritten(it.t, it.t_gen)) {
        ++s.c[kNdBcrCBroken];
        NdLog(fmt::format("nd-post2: broken f={} x={} (the planned copy took another path; T not rewritten)",
                          submitted_frame, it.x));
      }
    }
  }
  // Carried debts the plan superseded at this resolve that NdBcrAtResolve did not settle (the resolve did not reach
  // the kCopy branch). T untouched (not recorded / not committed) -> paid now when S still holds the skipped
  // content (exact: no reader of T came before), else LOST; T rewritten by another operation -> LOST (its extent is
  // not proven whole).
  for (size_t k = 0; k < s.debts.size(); ++k) {
    NdBcrState::Debt& d = s.debts[k];
    if (!d.open || d.frame == s.plan_frame || d.supersede_cmd != &command) continue;
    const bool untouched = !recorded || !rewritten(d.t, d.t_gen);
    if (untouched && NdBcrDebtAlive(int(k)) && d.s->aspect_content.color.writer_serial == d.s_serial) {
      NdBcrPay(command_buffer, int(k), kNdBcrCLatePaid);
      continue;
    }
    d.open = false;
    ++s.c[kNdBcrCLost];
    NdLog(fmt::format("nd-post2: debt LOST f={} ({})", submitted_frame,
                      untouched ? "the superseding resolve did not rewrite the texture and the source changed"
                                : "the superseding resolve took another operation (extent not proven whole)"));
  }
  // Every open window's S back in the readers' layout (the copy / another resolve left it TRANSFER_SRC).
  for (uint32_t k = 0; k < s.count; ++k) {
    NdBcrState::Item& it = s.items[k];
    if (it.rename && it.in_window && it.s && it.s->resource.image == it.s_image) NdBcrRestore(command_buffer, *it.s);
  }
  NdBcrUpdateDue();
}

// Scope begin (draw path, after NdR3DebtScope; outside any scope): a materialization / host pass may have moved an
// open window's S out of the readers' layout.
void Gta4NativeGraphicsSystem::NdBcrScopeBegin(VkCommandBuffer command_buffer) {
  NdBcrState& s = *nd_bcr_;
  for (uint32_t k = 0; k < s.count; ++k) {
    NdBcrState::Item& it = s.items[k];
    if (it.rename && it.in_window && it.s && it.s->resource.image == it.s_image &&
        it.s->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
      NdBcrRestore(command_buffer, *it.s);
  }
}

// The record loop, before command `command_index` >= nd_bcr_due_ (the caller ended the scope): copy-on-write payments
// at the window ends, the oracle compares.
void Gta4NativeGraphicsSystem::NdBcrBeforeCommand(VkCommandBuffer command_buffer, size_t command_index) {
  NdBcrState& s = *nd_bcr_;
  for (uint32_t k = 0; k < s.count; ++k) {
    NdBcrState::Item& it = s.items[k];
    if (it.rename && it.in_window && command_index >= it.end) {
      it.in_window = false;
      if (it.watch) {
        it.watch = false;
        NdBcrCompare(command_buffer, k, false);
      }
      if (it.skipped && it.debt >= 0 && s.debts[size_t(it.debt)].open) NdBcrPay(command_buffer, it.debt, kNdBcrCCow);
    }
    if (!it.rename && it.watch && command_index >= it.cmp_at) {
      it.watch = false;
      NdBcrCompare(command_buffer, k, true);
    }
  }
  NdBcrUpdateDue();
}

// After the record loop, after NdR3ChainEndFrame and before RecordPresent (outside any scope).
void Gta4NativeGraphicsSystem::NdBcrEndFrame(VkCommandBuffer command_buffer) {
  if (!nd_bcr_) return;
  NdBcrState& s = *nd_bcr_;
  // The carry negative control's second half (neg 2): S one frame later, after this frame rewrote it.
  if (s.cmp.pending && s.cmp.carry == 2) NdBcrCarrySecond(command_buffer);
  if (nd_bcr_frame_) {
    for (uint32_t k = 0; k < s.count; ++k) {
      NdBcrState::Item& it = s.items[k];
      if (it.rename && it.installed && !it.reached && !it.in_window) {
        ++s.c[kNdBcrCBroken];
        NdLog(fmt::format("nd-post2: broken f={} x={} (the planned resolve was not recorded)", s.plan_frame, it.x));
      }
      if (it.rename && it.in_window) {
        it.in_window = false;
        ++s.c[kNdBcrCFrameEnd];
        if (it.watch) {
          it.watch = false;
          NdBcrCompare(command_buffer, k, false);
        }
        // The debt crosses the frame - unless a release in the window may free S before the next frame, or T is this
        // frame's present source (RecordPresent reads it right after this).
        if (it.skipped && it.debt >= 0 && s.debts[size_t(it.debt)].open && (it.release || it.no_carry))
          NdBcrPay(command_buffer, it.debt, kNdBcrCEndPaid);
        // the carry oracle's item - its debt crosses the frame: S read back now (first half).
        if (it.carry) {
          if (it.skipped && it.debt >= 0 && s.debts[size_t(it.debt)].open)
            NdBcrCarryFirst(command_buffer, k);
          else
            NdLog(fmt::format("nd-post2-oracle-skip f={} x={} kind=carry reason=not_carried", s.plan_frame, it.x));
        }
      }
      if (!it.rename && it.watch) {
        it.watch = false;
        NdBcrCompare(command_buffer, k, true);
      }
    }
  }
  // A carried debt whose superseding resolve was not recorded: T was neither rewritten nor paid before its readers
  // (S may have been written since the frame start) - LOST, counted; not paid (that would copy a later S).
  if (nd_bcr_frame_ & 2u)
    for (NdBcrState::Debt& d : s.debts)
      if (d.open && d.frame != s.plan_frame && d.supersede_cmd) {
        d.open = false;
        ++s.c[kNdBcrCLost];
        NdLog(fmt::format("nd-post2: debt LOST f={} (its superseding resolve was not recorded)", s.plan_frame));
      }
  nd_bcr_frame_ = 0;
  nd_bcr_due_ = SIZE_MAX;
  if (s.report_frames >= kNdBcrReportEvery || (s.report_frames && !s.bits)) {
    const double n = double(s.report_frames ? s.report_frames : 1);
    std::string line;
    for (uint32_t k = 1; k < kNdBcrCSlots; ++k) {
      const bool per_frame = k <= kNdBcrCBound;
      line += per_frame ? fmt::format(" {}={:.2f}", kNdBcrCNames[k], s.c[k] / n)
                        : fmt::format(" {}={}", kNdBcrCNames[k], s.c[k]);
    }
    for (uint32_t k = 1; k < kNdBcrRefCount; ++k)
      if (s.refused[k]) line += fmt::format(" r_{}:{}", kNdBcrRefNames[k], s.refused[k]);
    for (uint32_t k = 0; k < kNdBcrEndCount; ++k)
      if (s.end_kinds[k]) line += fmt::format(" e_{}:{}", kNdBcrEndNames[k], s.end_kinds[k]);
    uint32_t open = 0;
    for (const NdBcrState::Debt& d : s.debts) open += d.open ? 1u : 0u;
    NdLog(fmt::format("nd-post2: n={} bits=0x{:X} oracle={} neg={} frames={}{} debts_open={} plan_us={:.1f}/{:.1f} "
                      "visited={:.0f}",
                      s.report_frames, s.bits, s.oracle, s.neg, s.c[kNdBcrCFrames], line, open,
                      s.plan_n ? s.plan_ns / 1000.0 / double(s.plan_n) : 0.0, s.plan_max_ns / 1000.0,
                      s.plan_n ? double(s.visited) / double(s.plan_n) : 0.0));
    s.c = {};
    s.refused = {};
    s.end_kinds = {};
    s.report_frames = 0;
    s.plan_ns = s.plan_max_ns = s.plan_n = s.visited = 0;
  }
}

// ------------------------------------------------------------------------------ oracle ----
// The readback buffer (host visible, mapped), grown to `total` bytes. False: creation failed (the oracle is off).
bool Gta4NativeGraphicsSystem::NdBcrReadbackBuffer(VkDeviceSize total) {
  NdBcrState& s = *nd_bcr_;
  NdBcrState::Compare& c = s.cmp;
  if (c.buffer && c.capacity >= total) return true;
  const auto& dfn = s.device->functions();
  const VkDevice device = s.device->device();
  if (c.mapping) dfn.vkUnmapMemory(device, c.memory);
  if (c.buffer) dfn.vkDestroyBuffer(device, c.buffer, nullptr);
  if (c.memory) dfn.vkFreeMemory(device, c.memory, nullptr);
  c.buffer = VK_NULL_HANDLE;
  c.memory = VK_NULL_HANDLE;
  c.mapping = nullptr;
  c.capacity = 0;
  const VkDeviceSize capacity = (total + (VkDeviceSize(1) << 20) - 1) & ~((VkDeviceSize(1) << 20) - 1);
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = capacity;
  info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  bool ok = dfn.vkCreateBuffer(device, &info, nullptr, &c.buffer) == VK_SUCCESS;
  VkMemoryRequirements requirements{};
  uint32_t type = UINT32_MAX;
  if (ok) {
    dfn.vkGetBufferMemoryRequirements(device, c.buffer, &requirements);
    type = ui::vulkan::util::ChooseHostMemoryType(s.device->memory_types(), requirements.memoryTypeBits, true);
    ok = type != UINT32_MAX;
  }
  if (ok) {
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = type;
    ok = dfn.vkAllocateMemory(device, &allocate, nullptr, &c.memory) == VK_SUCCESS &&
         dfn.vkBindBufferMemory(device, c.buffer, c.memory, 0) == VK_SUCCESS;
  }
  void* mapping = nullptr;
  if (ok) ok = dfn.vkMapMemory(device, c.memory, 0, VK_WHOLE_SIZE, 0, &mapping) == VK_SUCCESS;
  if (!ok) {
    if (c.buffer) dfn.vkDestroyBuffer(device, c.buffer, nullptr);
    if (c.memory) dfn.vkFreeMemory(device, c.memory, nullptr);
    c.buffer = VK_NULL_HANDLE;
    c.memory = VK_NULL_HANDLE;
    c.failed = true;
    NdLog("nd-post2-oracle: readback buffer creation failed (E9 oracle off)");
    return false;
  }
  c.mapping = static_cast<uint8_t*>(mapping);
  c.capacity = capacity;
  c.coherent = (s.device->memory_types().host_coherent & (1u << type)) != 0;
  return true;
}

// Records the readback of one eye image (whole, mip 0) and its right-eye twin into the readback buffer at
// `offset_left` / `offset_right`; the image returns to `layout` (its tracked layout, unchanged). Outside any scope.
void Gta4NativeGraphicsSystem::NdBcrReadImage(VkCommandBuffer command_buffer, VkImage image, VkImageLayout layout,
                                             uint32_t width, uint32_t height, VkDeviceSize offset_left,
                                             VkDeviceSize offset_right) {
  NdBcrState& s = *nd_bcr_;
  const auto& dfn = s.device->functions();
  uint32_t layer = 0;
  const VkImage right = quest_stereo::RightEye(image, &layer);
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(layout, VK_IMAGE_ASPECT_COLOR_BIT);
  NdLaBarrier(dfn, command_buffer, image, VK_IMAGE_ASPECT_COLOR_BIT, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              sync.stages | VK_PIPELINE_STAGE_TRANSFER_BIT, sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_READ_BIT);
  for (uint32_t eye = 0; eye < 2; ++eye) {
    VkBufferImageCopy r{};
    r.bufferOffset = eye ? offset_right : offset_left;
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, eye ? layer : 0u, 1};
    r.imageExtent = {width, height, 1};
    dfn.vkCmdCopyImageToBuffer(command_buffer, eye ? right : image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               s.cmp.buffer, 1, &r);
  }
  NdLaBarrier(dfn, command_buffer, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, sync.stages | VK_PIPELINE_STAGE_TRANSFER_BIT,
              sync.access | VK_ACCESS_SHADER_READ_BIT);
}

void Gta4NativeGraphicsSystem::NdBcrHostBarrier(VkCommandBuffer command_buffer) {
  NdBcrState& s = *nd_bcr_;
  VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  host.buffer = s.cmp.buffer;
  host.size = VK_WHOLE_SIZE;
  s.device->functions().vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                                             0, 0, nullptr, 1, &host, 0, nullptr);
}

// Records the readback of S and T of `it`, both eyes, whole image, outside any scope (kind rename / neg).
void Gta4NativeGraphicsSystem::NdBcrCompare(VkCommandBuffer command_buffer, size_t item, bool neg) {
  NdBcrState& s = *nd_bcr_;
  if (item >= s.items.size()) return;
  const NdBcrState::Item& it = s.items[item];
  NdBcrState::Compare& c = s.cmp;
  const auto skip = [&](const char* reason) {
    NdLog(fmt::format("nd-post2-oracle-skip f={} x={} kind={} reason={}", s.plan_frame, it.x, neg ? "neg" : "rename",
                      reason));
  };
  if (c.pending) return skip("busy");
  if (!s.device || c.failed) return skip("device");
  if (!it.s || !it.t || it.s->resource.image != it.s_image || it.t->resource.image != it.t_image) return skip("image");
  const uint32_t texel = NdBcrTexelBytes(it.s->format);
  if (!texel || it.s->format != it.t->format || it.s->width != it.t->width || it.s->height != it.t->height)
    return skip("format");
  if (!quest_stereo::RightEye(it.s->resource.image) || !quest_stereo::RightEye(it.t->resource.image))
    return skip("mono");
  const uint32_t w = it.s->width, h = it.s->height;
  const VkDeviceSize part = (VkDeviceSize(w) * h * texel + 255) & ~VkDeviceSize(255);
  if (!NdBcrReadbackBuffer(part * 4)) return;
  for (uint32_t which = 0; which < 2; ++which) {
    c.offset[0][which] = part * which;
    c.offset[1][which] = part * (2 + which);
  }
  NdBcrReadImage(command_buffer, it.s->resource.image, it.s->layout, w, h, c.offset[0][0], c.offset[1][0]);
  NdBcrReadImage(command_buffer, it.t->resource.image, it.t->layout, w, h, c.offset[0][1], c.offset[1][1]);
  NdBcrHostBarrier(command_buffer);
  c.pending = true;
  c.neg = neg;
  c.carry = 0;
  c.carry_done = false;
  c.carry_debt = -1;
  c.slot = s.slot;
  c.latch = s.latch;
  c.frame = s.plan_frame;
  c.eyes = 2;
  c.width = w;
  c.height = h;
  c.texel = texel;
  c.x = it.x;
}

// the carry kind's first half (NdBcrEndFrame, the item's debt carried): S at the frame end, both eyes, into [eye][0].
// The compare waits (slot UINT32_MAX) for the second half at the next frame start (NdBcrFrameStart, before its payments
// / supersedes) or, neg 2, at the next frame's end.
void Gta4NativeGraphicsSystem::NdBcrCarryFirst(VkCommandBuffer command_buffer, size_t item) {
  NdBcrState& s = *nd_bcr_;
  if (item >= s.items.size()) return;
  const NdBcrState::Item& it = s.items[item];
  NdBcrState::Compare& c = s.cmp;
  const auto skip = [&](const char* reason) {
    NdLog(fmt::format("nd-post2-oracle-skip f={} x={} kind=carry reason={}", s.plan_frame, it.x, reason));
  };
  if (c.pending) return skip("busy");
  if (!s.device || c.failed) return skip("device");
  if (!it.s || it.s->resource.image != it.s_image) return skip("image");
  const uint32_t texel = NdBcrTexelBytes(it.s->format);
  if (!texel) return skip("format");
  if (!quest_stereo::RightEye(it.s->resource.image)) return skip("mono");
  const uint32_t w = it.s->width, h = it.s->height;
  const VkDeviceSize part = (VkDeviceSize(w) * h * texel + 255) & ~VkDeviceSize(255);
  if (!NdBcrReadbackBuffer(part * 4)) return;
  for (uint32_t which = 0; which < 2; ++which) {
    c.offset[0][which] = part * which;
    c.offset[1][which] = part * (2 + which);
  }
  NdBcrReadImage(command_buffer, it.s->resource.image, it.s->layout, w, h, c.offset[0][0], c.offset[1][0]);
  NdBcrHostBarrier(command_buffer);
  c.pending = true;
  c.neg = (s.neg & kNdBcrNegCarry) != 0;
  c.carry = 1;
  c.carry_done = false;
  c.carry_debt = it.debt;
  c.carry_s = it.s;
  c.carry_image = it.s_image;
  c.carry_lifetime = it.s_lifetime;
  c.slot = UINT32_MAX;  // (completed only after the second half)
  c.latch = s.latch;
  c.frame = s.plan_frame;
  c.eyes = 2;
  c.width = w;
  c.height = h;
  c.texel = texel;
  c.x = it.x;
  ++s.c[kNdBcrCCarry];
}

// The carry kind's second half: S again into [eye][1] (same extents), then the compare completes with this frame's slot.
void Gta4NativeGraphicsSystem::NdBcrCarrySecond(VkCommandBuffer command_buffer) {
  NdBcrState& s = *nd_bcr_;
  NdBcrState::Compare& c = s.cmp;
  const auto skip = [&](const char* reason) {
    NdLog(fmt::format("nd-post2-oracle-skip f={} x={} kind=carry reason={}", c.frame, c.x, reason));
    c.pending = false;
    c.carry = 0;
  };
  bool alive = false;
  for (const auto& candidate : native_surface_images_)
    if (candidate.get() == c.carry_s) {
      alive = c.carry_s->lifetime_id == c.carry_lifetime && c.carry_s->resource.image == c.carry_image;
      break;
    }
  if (!alive || !s.device) return skip("source_gone");
  // (not neg: the next frame start, before the payments - the debt must still be open; neg 2 reads S one frame on)
  if (!c.neg && (c.carry_debt < 0 || size_t(c.carry_debt) >= s.debts.size() || !s.debts[size_t(c.carry_debt)].open ||
                 s.debts[size_t(c.carry_debt)].s != c.carry_s))
    return skip("debt_closed");
  NativeSurfaceImage& src = *c.carry_s;
  if (src.width != c.width || src.height != c.height || NdBcrTexelBytes(src.format) != c.texel) return skip("format");
  NdBcrReadImage(command_buffer, src.resource.image, src.layout, c.width, c.height, c.offset[0][1], c.offset[1][1]);
  NdBcrHostBarrier(command_buffer);
  c.carry = 0;
  c.carry_done = true;
  c.slot = s.slot;
  c.latch = s.latch;
}

void Gta4NativeGraphicsSystem::NdBcrOnSlotCompleted(uint32_t slot) {
  if (!nd_bcr_) return;
  NdBcrState& s = *nd_bcr_;
  NdBcrState::Compare& c = s.cmp;
  if (!c.pending || c.carry || slot != c.slot || s.latch == c.latch || !c.mapping || !s.device) return;
  c.pending = false;
  const bool carry = c.carry_done;
  c.carry_done = false;
  if (!c.coherent) {
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = c.memory;
    range.size = VK_WHOLE_SIZE;
    s.device->functions().vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
  }
  const uint64_t px = uint64_t(c.width) * c.height;
  uint64_t total = 0;
  std::string eyes;
  for (uint32_t eye = 0; eye < c.eyes; ++eye) {
    uint64_t first = UINT64_MAX;
    const uint8_t* a = c.mapping + c.offset[eye][0];
    const uint8_t* b = c.mapping + c.offset[eye][1];
    const uint64_t diff = NdBcrDiff(a, b, px, c.texel, &first);
    total += diff;
    std::string where = "-";
    if (first != UINT64_MAX) {
      uint64_t va = 0, vb = 0;
      std::memcpy(&va, a + first * c.texel, std::min<uint32_t>(c.texel, 8));
      std::memcpy(&vb, b + first * c.texel, std::min<uint32_t>(c.texel, 8));
      where = fmt::format("{},{}:{:X}/{:X}", first % c.width, first / c.width, va, vb);
    }
    eyes += fmt::format(" {}:diff={} first={}", eye ? "R" : "L", diff, where);
  }
  const char* verdict = c.neg ? (total ? "CONTROL_OK" : "CONTROL_MISSED") : (total ? "DIFF" : "EXACT");
  if (c.neg) ++s.c[total ? kNdBcrCNegOk : kNdBcrCNegMissed];
  else if (carry) ++s.c[total ? kNdBcrCCarryDiff : kNdBcrCCarryExact];
  else ++s.c[total ? kNdBcrCDiff : kNdBcrCExact];
  const char* kind = carry ? (c.neg ? "carry_neg" : "carry") : (c.neg ? "neg" : "rename");
  NdLog(fmt::format("nd-post2-oracle item=e9 kind={} f={} x={} px={}x2{} verdict={}", kind, c.frame, c.x, px, eyes,
                    verdict));
}

void Gta4NativeGraphicsSystem::NdBcrRelease() {
  if (!nd_bcr_) return;
  NdBcrState& s = *nd_bcr_;
  NdBcrState::Compare& c = s.cmp;
  if (s.device) {
    const auto& dfn = s.device->functions();
    const VkDevice device = s.device->device();
    if (c.mapping) dfn.vkUnmapMemory(device, c.memory);
    if (c.buffer) dfn.vkDestroyBuffer(device, c.buffer, nullptr);
    if (c.memory) dfn.vkFreeMemory(device, c.memory, nullptr);
  }
  c = NdBcrState::Compare{};
  nd_bcr_.reset();
  nd_bcr_frame_ = 0;
  nd_bcr_walk_next_ = SIZE_MAX;
  nd_bcr_audit_ = false;
  nd_bcr_due_ = SIZE_MAX;
}
