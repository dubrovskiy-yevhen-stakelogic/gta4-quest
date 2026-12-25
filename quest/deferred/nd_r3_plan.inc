// R3 W1 + R3 D1a + the chain planner / debt owner. Part of quest/deferred, included by
// graphics_system.cpp after nd_og_oracle.inc (members of Gta4NativeGraphicsSystem inside
// rex::graphics::gta4_native; nd_dual_record.inc's nd_dr:: helpers, nd_la.inc's NdLaBarrier and the
// micro-oracle cvar of nd_r3_clears.inc are reused). The pure decisions and their proofs:
// nd_r3_plan_logic.h.
//
// ---- W1 (gta4_quest_nd_loads & 8; W1, 5.2) ---------------------------------------------
// The depth copies of resolves (kCopy: 529 -> 805 of resolve 20, 810 -> 822) copy only each eye's
// window (left image: left window, right twin: right window) instead of the whole 1440x1488
// image. The renderer arms the copy (NdR3W1Arm: depth kCopy, one sample, whole image of equal
// extents, eye size, and no renderer write of the destination since the pair's last copy: its
// depth writer serial is the one recorded after that copy); the stereo layer decides
// (quest_stereo::NdClampNextCopy -> WCopyImage -> NdR3W1Decide: windows on, not a W-frame, the
// pair's last executed copy on the previous frame, nothing else wrote the destination since,
// no unwindowed write of the source since). Proof: nd_r3_plan_logic.h. Bit-exact, both eyes; W-
// frames (whole eye, the frame after, window change, the frame after) copy whole.
//
// ---- D1a (gta4_quest_nd_chain & 1; D1, 5.3 row D1a, 7.3 debt (a)) -----------------------
// PLAN (NdR3PlanPrepare, top of PrepareFrameTextures, frame captured): the first ps41 draw
// (A11692B372C58D98) whose depth-stencil state has no effect (NdR3D1aNoDepthStencilEffect; X4 in
// the first run: depth off, stencil ALWAYS, ops KEEP) and, before it, the resolve with a depth
// clear of the same depth-stencil surface with no other use of that surface in between (P4,
// resolve 768). Both commands go to g_nd_r3_plan (D2 does not end its 805 rename at them).
// RECORD:
//   * P4 (RecordResolveClears, NdR3D1Defer): the clear scope (load-op CLEAR of depth and stencil
//     over the whole surface) is not recorded when its stereo treatment is an eye scope (or no
//     stereo frame), not dead-skipped, not multiview; the bookkeeping (kResolveClear claim) runs
//     as before. Debt (a) opens: value, per-eye areas (the treatment), VkImage / view.
//   * ps41 (NdR3D1Ps41, before the scope split): the target drops its depth-stencil attachment
//     when debt (a) is open on it, no scope is open, d529 holds current placement content of both
//     aspects (the old path LOADs them: no implicit-clear claim differs), the state predicate
//     holds, and the scope's stereo treatment with and without the attachment is the same,
//     including the rate-map status (FoveationFor foveates only scopes with depth: at VRS 4 the
//     attached scope is foveated and D1a is refused). The pipeline then has no depth format
//     (GetOrCreateDrawPipeline keys depth_stencil_attachment_active). The consumption the old
//     scope's depth LOAD made (dead::ConsumeLoadedDepth) is made by NoteSampledViews.
//     Draw bookkeeping is the same: ps41 writes neither depth nor stencil (no kDrawDepth /
//     kDrawStencil claim in either path).
//   * debt (a) is settled (NdR3D1Payer / NdR3DebtScope / NdR3DebtClearScope / NdR3DebtTouch):
//     discharged when the next scope attaching d529 load-op CLEARs depth and stencil over areas
//     containing the debt's (normally next frame's P-2, C1 folded or not); else paid first by an
//     explicit per-eye-area clear (quest_stereo::NdClearEyeDepthStencil) with the debt's value and
//     areas, before: a scope attaching d529 otherwise (e.g. ps41 when D1a was refused, or P-2 of a
//     frame after a whole-eye frame / with other windows), a resolve clearing or reading d529, the
//     start of a frame with D1 off or an old-path frame (oracle / diagnostic / probe frames).
//     Before every payment an open debt (b) is paid (NdR3PayDebts order: copies before clears).
//   EXACTNESS. Old: P4 writes V over A (per eye) after the copy 529 -> 805; ps41 with d529 attached
//   (LOAD/STORE, no effect, no write). New: nothing written at P4; ps41 without the attachment
//   (same colour, proof in nd_r3_plan_logic.h). Between P4's position and the settlement nothing
//   observes d529 (every observer path settles first), so d529 differs from the old path only
//   inside A, where the old path holds V: a covering clear overwrites A in both paths (equal
//   after it), a payment writes V over A (equal from then on). Payments use A itself (not the
//   frame-of-payment window), so whole-eye frames and window changes are exact.
//
// ---- micro-oracles (gta4_quest_nd_r3_micro_oracle N) ----------------------------------
// Every N-th latched frame with W1 or D1 on, one item (alternating) samples one eye (alternating):
//   W1: the first clamped copy: right after it the source is copied WHOLE into a scratch twin R'
//       (the old path's destination); the real destination and R' are read back (every copied
//       aspect, the whole image of that eye) and compared: 0 differences expected inside and
//       outside the window.
//   D1: S at ps41 (D1a applied): C' <- c528 and D' <- d529 (whole), then D' gets the debt's clear
//       over its areas (= the old path's d529 at ps41); the visible path draws ps41 without
//       depth-stencil into c528. V at the next command: ps41 again, the OLD way (C' + D'
//       attached, LOAD/STORE) in its own scope; c528 and C' are read back and compared.
// Scratch twins are consumed (1-texel readback) before seeding. Logcat GTA4ND: nd-r3-oracle
//   item=w1|d1 f=<frame> eye=L|R px=.. full_diff=.. win_diff=.. out_diff=..
//     aspects=.. win=x0,y0,x1,y1 first=x,y:<a>/<b> <item note>
//   nd-r3-oracle-skip item=w1|d1 f=.. reason=..
//
// ---- counters (every 150 frames while W1 / D1 / a debt / the oracle is live; logcat GTA4ND) -----
//   nd-r3/plan: n=.. chain=0x.. loads=0x.. old_path=<frames> w1=armed:..,<NdR3W1Outcome>:..,
//     gs_nohist:..,gs_written:..,sampled:.. d1=planned:..,deferred:..,nods:..,<refusals>,
//     discharged:..,paid_start:..,paid_obs:..,dropped:..,pay_failed:..,sampled:.. plan=<reason>:..
//     debts=<id>:open/opened/superseded/lost .. (per frame except plan reasons / debts)
//
// HOOKS (graphics_system.cpp; a bool / pointer test each while the cvars are 0):
//   * PrepareFrameTextures top: NdR3PlanPrepare (chain latch, D1 plan, g_nd_r3_plan);
//   * RecordNativeFrame after NdR3Latch, before NdR3ChainFrameStart: NdR3PlanFrame (old path,
//     frame-start payments,
//     W1 tracking, micro-oracle frame) + scope exit NdR3PlanEndFrame;
//   * main loop: V of the D1 oracle (top of the command), NdR3D1Ps41 before the scope split,
//     NdR3DebtScope right before a scope begins (or is deferred by T4);
//   * RecordResolveClears: NdR3DebtClearScope + NdR3D1Defer (depth clear scope);
//   * RecordResolve: NdR3DebtTouch(content_source); kCopy: NdR3W1Arm / NdR3W1Copied, after
//     mark_completed_resolve NdR3W1After;
//   * DestroyNativeSurfaceImage: NdR3DebtForget (also D4's debt (e), r3c: NdR3DebtEForget);
//     NdR3DebtTouch also pays D4's (d) + (e) before a resolve reads the surface holding I0;
//     CompleteNativeFrameSlot: NdR3PlanOnSlotCompleted;
//     device teardown: NdR3PlanRelease.
REXCVAR_DEFINE_UINT32(gta4_quest_nd_chain, 3,  // default 3 (D2 VRS4) with nd_lite
                      "GTA IV/Graphics/Native Renderer",
                      "R3 chain items (quest/deferred/"
                      "nd_r3_common.h), bit mask: 1 D1 (ps41 without depth-stencil, P4 a debt), "
                      "2 D2, 4 D3, 8 D4, 16 D5. 0 = today's path")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
// W1 counters (besides the NdR3W1Outcome of every armed copy).
enum : uint32_t { kNdR3PlW1Armed = 0, kNdR3PlW1GsNoHist, kNdR3PlW1GsWritten, kNdR3PlW1Sampled,
                  kNdR3PlW1Slots };
constexpr const char* kNdR3PlW1Names[kNdR3PlW1Slots] = {"armed", "gs_nohist", "gs_written", "sampled"};
// D1 counters.
enum : uint32_t {
  kNdR3PlD1Planned = 0, kNdR3PlD1Deferred, kNdR3PlD1NoDs, kNdR3PlD1KeptP4, kNdR3PlD1KeptTreat,
  kNdR3PlD1KeptFsr, kNdR3PlD1KeptContent, kNdR3PlD1KeptOpen, kNdR3PlD1KeptDiag, kNdR3PlD1KeptNoDebt,
  kNdR3PlD1KeptOff,
  kNdR3PlD1Discharged, kNdR3PlD1PaidStart, kNdR3PlD1PaidObs, kNdR3PlD1Dropped, kNdR3PlD1PayFailed,
  kNdR3PlD1Sampled, kNdR3PlD1Slots
};
constexpr const char* kNdR3PlD1Names[kNdR3PlD1Slots] = {
    "planned",   "deferred",  "nods",       "kept_p4",  "kept_treat", "kept_fsr",
    "kept_cont", "kept_open", "kept_diag",  "kept_nodebt", "kept_off",   "discharged", "paid_start",
    "paid_obs",  "dropped",   "pay_failed", "sampled"};
// A write D2's window owns was recorded after all (a wrong frame; D2's own "d2 broken" line follows
// when debt (b) is paid inside the window). Counted per event (miss_p4 / miss_ps41) and once per
// frame (missed_frame -> miss_frames: the log's miss=), the first lines of a log window logged.
// d1_slot: D1's keep reason, or kNdR3PlD1Slots + n for an ownership reason.
void NdR3D2MissNote(std::array<uint64_t, kNdR3D2vCount>& c, uint32_t& logs, bool& missed_frame,
                    uint64_t& miss_frames, uint32_t kind, uint32_t d1_slot, uint32_t frame) {
  ++c[kind];
  if (!missed_frame) {
    missed_frame = true;
    ++miss_frames;
  }
  if (logs >= 4) return;
  ++logs;
  NdLog(fmt::format("nd-r3/chain: d2 miss f={} {}={} (D2's window passed it; written after all)",
                    frame, kind == kNdR3D2vMissP4 ? "p4" : "ps41",
                    d1_slot < kNdR3PlD1Slots         ? kNdR3PlD1Names[d1_slot]
                    : d1_slot == kNdR3PlD1Slots      ? "scope_view_ops"
                    : d1_slot == kNdR3PlD1Slots + 1u ? "subst"
                    : d1_slot == kNdR3PlD1Slots + 2u ? "joins_open"
                                                     : "?"));
}
// D1 plan outcomes (NdR3PlanPrepare).
enum : uint32_t { kNdR3PlanOk = 0, kNdR3PlanNoPs41, kNdR3PlanNoDs, kNdR3PlanState, kNdR3PlanNoP4,
                  kNdR3PlanBetween, kNdR3PlanReasons };
constexpr const char* kNdR3PlanReasonNames[kNdR3PlanReasons] = {"ok", "nops41", "nods", "state",
                                                                "nop4", "between"};

// Guest memory identity of two surface descriptors (as PlanResolveSwap's scan).
bool NdR3SameSurface(const SurfaceDescriptor& a, const SurfaceDescriptor& b) {
  return a.handle && b.handle && (a.handle == b.handle || (a.address && a.address == b.address));
}
NdR3Rect NdR3RectOf(const VkRect2D& r) {
  NdR3Rect out;
  out.x = r.offset.x;
  out.y = r.offset.y;
  out.width = r.extent.width;
  out.height = r.extent.height;
  return out;
}
VkRect2D NdR3VkRect(const NdR3Rect& r) {
  return VkRect2D{{r.x, r.y}, {r.width, r.height}};
}
NdR3DebtArea NdR3AreaOf(const quest_stereo::ScopeTreatment& t) {
  NdR3DebtArea a;
  a.kind = t.kind;
  a.live = !t.dead_skip && !t.multiview;
  a.left = NdR3RectOf(t.left_area);
  a.right = NdR3RectOf(t.right_area);
  return a;
}
// (The renderer's NativeFixedFunctionState is a member type: deduced.)
template <typename Fixed>
NdR3DepthStencilState NdR3StateOf(const Fixed& f) {
  NdR3DepthStencilState s;
  s.depth_enable = f.depth_enable;
  s.depth_function = f.depth_function;
  s.depth_write = f.depth_write_enable;
  s.stencil_enable = f.stencil_enable;
  s.two_sided = f.two_sided_stencil;
  s.func = f.stencil_function;
  s.write_mask = f.stencil_write_mask;
  s.pass = f.stencil_pass;
  s.fail = f.stencil_fail;
  s.depth_fail = f.stencil_depth_fail;
  s.ccw_func = f.ccw_stencil_function;
  s.back_write_mask = f.back_stencil_write_mask;
  s.ccw_pass = f.ccw_stencil_pass;
  s.ccw_fail = f.ccw_stencil_fail;
  s.ccw_depth_fail = f.ccw_stencil_depth_fail;
  return s;
}
constexpr VkImageAspectFlags kNdR3DepthStencil = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
// An eye-size scratch twin like `format` / `aspect` (recreated on a change).
bool NdR3PlanScratch(const ui::vulkan::VulkanDevice* device, nd_dr::Image& image, VkFormat format,
                     VkImageAspectFlags aspect, uint32_t width, uint32_t height) {
  if (image.image && (image.format != format || image.aspect != aspect || image.width != width ||
                      image.height != height))
    nd_dr::DestroyImage(device, image);
  if (image.image) return true;
  if (!nd_dr::CreateImage(device, format, aspect, width, height, image)) {
    NdLog("nd-r3-oracle: plan scratch image creation failed (W1 / D1 oracle off)");
    return false;
  }
  NdLog(fmt::format("nd-r3-oracle: plan scratch image {}x{} fmt={}", width, height, uint32_t(format)));
  return true;
}

// The eye's window rectangle of this frame in a width x height image (as EyeWindowRect).
bool NdR3PlanWindow(uint32_t eye, uint32_t width, uint32_t height, NdR3Rect& out) {
#if REX_PLATFORM_ANDROID
  float right_offset[4], left[4], right[4];
  if (!quest_stereo::NdEyeClipInfo(right_offset, left, right)) return false;
  const float* f = eye ? right : left;
  const int32_t x0 = std::max(int32_t(std::floor(f[0] * float(width))), 0);
  const int32_t y0 = std::max(int32_t(std::floor(f[1] * float(height))), 0);
  const int32_t x1 = std::min(int32_t(std::ceil(f[2] * float(width))), int32_t(width));
  const int32_t y1 = std::min(int32_t(std::ceil(f[3] * float(height))), int32_t(height));
  if (x1 <= x0 || y1 <= y0) return false;
  out.x = x0;
  out.y = y0;
  out.width = uint32_t(x1 - x0);
  out.height = uint32_t(y1 - y0);
  return true;
#else
  (void)eye; (void)width; (void)height; (void)out;
  return false;
#endif
}
}  // namespace

// ---------------------------------------------------------------- state --
struct Gta4NativeGraphicsSystem::NdR3PlanState {
  // --- D1 plan of the frame being prepared / recorded ---
  uint32_t plan_frame = UINT32_MAX;
  const NativeCommand* p4 = nullptr;
  const NativeCommand* ps41 = nullptr;
  bool d1_frame = false;          // record: D1 wanted, not old path, planned for this frame
  bool ps41_kept = false;         // ps41 keeps its depth-stencil although listed: pay (b) first
  bool ps41_quiet = false;        // P4 was kept (counted there): ps41 counts no second reason
  // ps41 kept G attached without writing it (D2's window passed it); its scope (at
  // ps41_transparent_index) touches no debt; then G back to SHADER_READ_ONLY.
  bool ps41_transparent = false;
  size_t ps41_transparent_index = SIZE_MAX;
  bool g_restore = false;
  std::array<uint64_t, kNdR3D2vCount> d2v{};  // counters (window)
  uint32_t d2_miss_logs = 0;                  // miss lines logged in this window
  bool d2_missed_frame = false;               // this frame already counted a miss
  uint64_t d2_miss_frames = 0;                // frames with a miss (window): the log's miss=
  // --- debt (a) payload (open = NdR3DebtOpen(kNdR3DebtA)) ---
  struct D1Debt {
    const NativeSurfaceImage* surface = nullptr;  // compared, dereferenced only while open
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageAspectFlags aspects = 0;
    NdR3DebtArea area;
    float depth = 1.0f;
    uint32_t stencil = 0;
    uint32_t frame = 0;
    uint64_t latch = 0;
    size_t command_index = SIZE_MAX;
  } d1;
  // --- W1: per destination, its VkImage and depth writer serial right after the pair's copy ---
  struct W1Hist {
    VkImage image = VK_NULL_HANDLE;
    uint64_t serial = 0;
  };
  std::unordered_map<const void*, W1Hist> w1;
  // --- counters (window) ---
  uint64_t frames = 0, old_path_frames = 0;
  std::array<uint64_t, kNdR3PlW1Slots> w1c{};
  std::array<uint64_t, kNdR3W1Count> w1_outcomes{};
  std::array<uint64_t, kNdR3PlD1Slots> d1c{};
  std::array<uint64_t, kNdR3PlanReasons> plan_reasons{};
  bool active = false;
  // --- micro-oracle ---
  struct Oracle {
    uint64_t counter = 0, samples = 0;
    uint32_t armed = 0;       // this frame: 1 W1 sample, 2 D1 sample
    uint32_t next = 0;        // alternation W1 / D1
    bool failed = false;
    nd_dr::Image w1_ref, d1_c, d1_ds;
    NativeUploadBuffer buffer{};
    bool coherent = true;
    VkDeviceSize consume_off = 0;
    // pending comparison
    bool pending = false;
    uint32_t pending_slot = 0;
    uint64_t pending_latch = 0;
    uint32_t frame = 0;
    uint32_t item = 0;        // kNdR3ItemW1 / kNdR3ItemD1
    uint32_t eye = 0, width = 0, height = 0;
    struct Part {
      VkDeviceSize a = 0, b = 0;
      uint32_t texel = 0;
      VkImageAspectFlags aspect = 0;
    };
    std::array<Part, 2> parts{};
    uint32_t part_count = 0;
    bool win_on = false;
    NdR3Rect win;
    std::string note;
    // D1 S -> V
    bool d1_s = false;
    size_t d1_index = SIZE_MAX;
    const NativeCommand* d1_command = nullptr;
    NativeRenderingTarget d1_target{};   // the old path's target (depth-stencil attached)
    NativeSurfaceImage* d1_real = nullptr;
    uint32_t d1_slot = 0;
  } oracle;
};

// ---------------------------------------------------------------- prepare --
// Top of PrepareFrameTextures (the frame is captured: current_frame_ holds the commands the
// prepare walk and the record loop visit). Latches gta4_quest_nd_chain for the frame and plans D1.
void Gta4NativeGraphicsSystem::NdR3PlanPrepare(uint32_t submitted_frame) {
  const uint32_t chain = REXCVAR_GET(gta4_quest_nd_chain) & kNdR3ChainKnown;
  g_nd_r3.chain = chain;
  g_nd_r3.old_path = false;  // (decided at record time, NdR3PlanFrame)
  g_nd_r3.chain_reference_mask = 0;
  g_nd_r3_plan.frame = UINT32_MAX;
  g_nd_r3_plan.g_writes_dropped_count = 0;
  g_nd_r3_plan.d2_through_frame = UINT32_MAX;  // (set by NdR3ChainPlanFrame right after this)
  g_nd_r3_plan.d2_through_mask = 0;
  g_nd_r3_plan.p4_ownable = false;
  if (!(chain & kNdR3ChainD1)) {
    if (nd_r3_plan_) nd_r3_plan_->p4 = nd_r3_plan_->ps41 = nullptr;
    return;
  }
  if (!nd_r3_plan_) nd_r3_plan_ = std::make_shared<NdR3PlanState>();
  NdR3PlanState& s = *nd_r3_plan_;
  s.plan_frame = submitted_frame;
  s.p4 = s.ps41 = nullptr;
  uint32_t reason = kNdR3PlanNoPs41;
  size_t j = SIZE_MAX;
  // B (nd_cmd_lite.inc): the worker's first_ps41 - this very predicate in command order over the records of
  // current_frame_ (the accepted view's commands are current_frame_ in order).
  if (nd_lite_view_) j = nd_lite_view_->FirstPs41();
  for (size_t i = 0; !nd_lite_view_ && i < current_frame_.size(); ++i) {
    const NativeCommand& c = View(i);
    if ((c.type == CommandType::kDrawPrimitive || c.type == CommandType::kDrawPrimitiveUp ||
         c.type == CommandType::kDrawIndexedPrimitive) &&
        c.pipeline_state && c.pipeline_state->pixel_shader_resource &&
        c.pipeline_state->pixel_shader_resource->hash == kNdPs41Hash) {
      j = i;
      break;
    }
  }
  if (j != SIZE_MAX) {
    const NativeCommand& ps41 = Cmd(j);
    const SurfaceDescriptor& g = ps41.pipeline_state->depth_stencil;
    reason = kNdR3PlanNoDs;
    if (g.handle && GetRenderingTargetUsage(ps41).depth_stencil_aspects) {
      reason = kNdR3PlanState;
      if (NdR3D1aNoDepthStencilEffect(NdR3StateOf(ps41.fixed_function_state))) {
        reason = kNdR3PlanNoP4;
        // Back from ps41 to the resolve clearing g's depth, with no other use of g between.
        for (size_t k = j; k-- > 0 && j - k <= 64;) {
          const NativeCommand& c = View(k);
          if (c.type == CommandType::kResolve) {
            if (c.bytes.size() < sizeof(ResolveCommand)) continue;
            ResolveCommand resolve{};
            std::memcpy(&resolve, c.bytes.data(), sizeof(resolve));
            if ((resolve.flags & (1u << 9)) && c.pipeline_state &&
                NdR3SameSurface(c.pipeline_state->depth_stencil, g)) {
              s.p4 = &c;
              reason = kNdR3PlanOk;
              // May D2's window pass P4 under R4 0x10 (its record-time explicit_clear /
              // materialization known now)?
              g_nd_r3_plan.p4_ownable = NdR3D2P4Ownable(
                  REXCVAR_GET(gta4_native_lossless_resolve_optimization),
                  REXCVAR_GET(gta4_native_clear_skips_materialization),
                  resolve.source_rectangle_valid != 0, resolve.source_rectangle.left,
                  resolve.source_rectangle.top);
              break;
            }
            if (NdR3SameSurface(resolve.source, g)) {
              reason = kNdR3PlanBetween;
              break;
            }
            continue;
          }
          if (c.type == CommandType::kDepthSurfaceHandoff &&
              c.bytes.size() >= sizeof(DepthSurfaceHandoffCommand)) {
            DepthSurfaceHandoffCommand handoff{};
            std::memcpy(&handoff, c.bytes.data(), sizeof(handoff));
            if (NdR3SameSurface(handoff.destination, g)) {
              reason = kNdR3PlanBetween;
              break;
            }
            continue;
          }
          if ((c.type == CommandType::kDrawPrimitive || c.type == CommandType::kDrawPrimitiveUp ||
               c.type == CommandType::kDrawIndexedPrimitive || c.type == CommandType::kClear) &&
              c.pipeline_state && NdR3SameSurface(c.pipeline_state->depth_stencil, g) &&
              GetRenderingTargetUsage(c).depth_stencil_aspects) {
            reason = kNdR3PlanBetween;
            break;
          }
        }
      }
    }
    if (reason == kNdR3PlanOk) s.ps41 = &ps41;
  }
  ++s.plan_reasons[reason];
  if (s.p4 && s.ps41) {
    g_nd_r3_plan.frame = submitted_frame;
    g_nd_r3_plan.g_writes_dropped[0] = s.p4;
    g_nd_r3_plan.g_writes_dropped[1] = s.ps41;
    g_nd_r3_plan.g_writes_dropped_count = 2;
  }
}

// ---------------------------------------------------------------- frame --
// RecordNativeFrame after NdR3Latch and before the chain items' frame start (stereo BeginFrame has
// run: this frame's windows are known), before the first command. diag: a diagnostic / probe
// frame of the record loop (its conditions, computed there from the same flags).
void Gta4NativeGraphicsSystem::NdR3PlanFrame(VkCommandBuffer command_buffer,
                                             uint32_t submitted_frame, bool diag) {
  nd_r3_w1_ = false;
  nd_r3_plan_hot_ = false;
  nd_r3_plan_v_ = SIZE_MAX;
  const bool w1_bit = (g_nd_r3.loads & kNdR3LoadW1) != 0;
  const uint32_t micro = REXCVAR_GET(gta4_quest_nd_r3_micro_oracle);
  quest_stereo::NdSetW1Tracking(w1_bit);  // (history kept on old-path frames too)
  const bool old_path = diag || nd_ov_frame_ || nd_la_oracle_frame_ || nd_og_frame_ ||
                        nd_probe_armed_ || nd_r3_oracle_frame_;
  g_nd_r3.old_path = old_path;
  if (nd_r3_plan_) {
    nd_r3_plan_->d1_frame = false;
    nd_r3_plan_->oracle.armed = 0;
  }
  if (!nd_r3_plan_ && !g_nd_r3.chain && !w1_bit && !g_nd_r3_debts.open) return;
  if (!nd_r3_plan_) nd_r3_plan_ = std::make_shared<NdR3PlanState>();
  NdR3PlanState& s = *nd_r3_plan_;
  const bool live = g_nd_r3.chain || w1_bit || g_nd_r3_debts.open;
  if (!live && !s.active) return;
  if (!s.active) {
    s.active = true;
    NdLog(fmt::format("nd-r3-plan on chain={:#x} loads={:#x} micro={}", g_nd_r3.chain,
                      g_nd_r3.loads, micro));
  }
  ++s.frames;
  if (old_path) ++s.old_path_frames;
  s.ps41_kept = s.ps41_quiet = false;
  s.ps41_transparent = s.g_restore = false;
  s.ps41_transparent_index = SIZE_MAX;
  s.d2_missed_frame = false;
  // Debt (a) the frame cannot carry (D1 off / old path): paid before the first command.
  if (NdR3DebtOpen(kNdR3DebtA) && !NdR3WantChain(kNdR3ChainD1)) {
    if (NdR3PayDebts(command_buffer, (1u << kNdR3DebtB) | (1u << kNdR3DebtA), kNdR3PayFrameStart) &
        (1u << kNdR3DebtA))
      ++s.d1c[kNdR3PlD1PaidStart];
  }
  s.d1_frame = NdR3WantChain(kNdR3ChainD1) && s.p4 && s.ps41 && s.plan_frame == submitted_frame &&
               g_nd_r3_plan.frame == submitted_frame;
  if (s.d1_frame) ++s.d1c[kNdR3PlD1Planned];
  nd_r3_w1_ = NdR3Want(kNdR3LoadW1) && !old_path;
  // (Hot also when the frame is planned but D1 is not live: the listed writes then run and pay
  // D2's debt (b) first, NdR3D1Defer / NdR3D1Ps41 / NdR3DebtScope.)
  nd_r3_plan_hot_ = (s.p4 && s.plan_frame == submitted_frame) || NdR3DebtOpen(kNdR3DebtA);
  // Micro-oracle frame (one item per sample frame, alternating).
  NdR3PlanState::Oracle& o = s.oracle;
  o.armed = 0;
  if (o.pending && g_nd_r3.latch_count - o.pending_latch > 8) {
    o.pending = false;
    NdLog(fmt::format("nd-r3-oracle-skip item={} f={} reason=lost", kNdR3ItemNames[o.item], o.frame));
  }
  const uint32_t can = (nd_r3_w1_ ? 1u : 0u) | (s.d1_frame ? 2u : 0u);
  if (micro && can && !o.failed && !o.pending && ++o.counter % micro == 0) {
    uint32_t pick = (o.next & 1u) ? 2u : 1u;
    if (!(can & pick)) pick = can & 1u ? 1u : 2u;
    o.armed = pick;
    ++o.next;
  }
}

void Gta4NativeGraphicsSystem::NdR3PlanEndFrame() {
  if (!nd_r3_plan_) return;
  NdR3PlanState& s = *nd_r3_plan_;
  NdR3PlanState::Oracle& o = s.oracle;
  if (o.d1_s) {
    o.d1_s = false;
    NdLog(fmt::format("nd-r3-oracle-skip item=d1 f={} reason=no-v", g_nd_r3.frame));
  }
  nd_r3_plan_v_ = SIZE_MAX;
  nd_r3_w1_ = false;
  if (s.active && s.frames >= 150) NdR3PlanLog(false);
  if (s.active && !g_nd_r3.chain && !(g_nd_r3.loads & kNdR3LoadW1) && !g_nd_r3_debts.open) {
    NdR3PlanLog(true);
    s.active = false;
  }
}

void Gta4NativeGraphicsSystem::NdR3PlanLog(bool final_flush) {
  NdR3PlanState& s = *nd_r3_plan_;
  if (!s.frames) return;
  const double n = double(s.frames);
  const auto list = [&](const auto& v, const char* const* names, size_t count, bool per_frame) {
    std::string out;
    for (size_t i = 0; i < count; ++i) {
      if (!v[i]) continue;
      out += fmt::format("{}{}:", out.empty() ? "" : ",", names[i]);
      out += per_frame ? fmt::format("{:.2f}", double(v[i]) / n) : fmt::format("{}", v[i]);
    }
    return out.empty() ? std::string("-") : out;
  };
  std::string w1 = list(s.w1c, kNdR3PlW1Names, kNdR3PlW1Slots, true);
  const std::string outcomes = list(s.w1_outcomes, kNdR3W1OutcomeNames, kNdR3W1Count, true);
  if (outcomes != "-") w1 += "," + outcomes;
  std::string debts;
  for (uint32_t id = 0; id < kNdR3DebtCount; ++id) {
    const NdR3Debts& d = g_nd_r3_debts;
    if (!d.opened[id] && !NdR3DebtOpen(id)) continue;
    uint64_t paid = 0;
    for (uint64_t p : d.paid[id]) paid += p;
    debts += fmt::format(" {}:{}/{}/{}/{}/{}", kNdR3DebtNames[id], NdR3DebtOpen(id) ? 1 : 0,
                         d.opened[id], paid, d.superseded[id], d.lost[id]);
  }
  NdLog(fmt::format("nd-r3/plan: n={} chain={:#x} loads={:#x} old_path={} w1={} d1={} plan={} "
                    "debts(open/opened/paid/superseded/lost):{}{}",
                    s.frames, g_nd_r3.chain, g_nd_r3.loads, s.old_path_frames, w1,
                    list(s.d1c, kNdR3PlD1Names, kNdR3PlD1Slots, true),
                    list(s.plan_reasons, kNdR3PlanReasonNames, kNdR3PlanReasons, false),
                    debts.empty() ? " -" : debts, final_flush ? " (off)" : ""));
  // D2's ownership of D1's drops under R4 0x10 - counts per window (misses = wrong frames;
  // 0 required). Only when something was counted.
  uint64_t d2v_any = 0;
  for (uint64_t v : s.d2v) d2v_any |= v;
  if (d2v_any)
    NdLog(fmt::format("nd-r3/d2v4: n={} {} miss={}{}", s.frames,
                      list(s.d2v, kNdR3D2vNames, kNdR3D2vCount, false), s.d2_miss_frames,
                      final_flush ? " (off)" : ""));
  s.d2v = {};
  s.d2_miss_logs = 0;
  s.d2_miss_frames = 0;
  s.frames = s.old_path_frames = 0;
  s.w1c = {};
  s.w1_outcomes = {};
  s.d1c = {};
  s.plan_reasons = {};
}

// ---------------------------------------------------------------- debt (a) --
// The registered payer (NdR3PayDebts): the skipped P4, recorded now over its own areas.
bool Gta4NativeGraphicsSystem::NdR3D1Payer(void* context, void* command_buffer, uint32_t debt,
                                           uint32_t reason) {
  (void)debt;
  return static_cast<Gta4NativeGraphicsSystem*>(context)->NdR3PayD529(
      static_cast<VkCommandBuffer>(command_buffer), reason);
}

bool Gta4NativeGraphicsSystem::NdR3PayD529(VkCommandBuffer command_buffer, uint32_t reason) {
  if (!nd_r3_plan_) return false;
  NdR3PlanState& s = *nd_r3_plan_;
  NdR3PlanState::D1Debt& d = s.d1;
  NativeSurfaceImage* surface = const_cast<NativeSurfaceImage*>(d.surface);
  const auto fail = [&](const char* why) {
    ++s.d1c[kNdR3PlD1PayFailed];
    NdLog(fmt::format("nd-r3-plan: debt a pay failed f={} reason={} why={}", g_nd_r3.frame, reason, why));
    return false;
  };
  // (The surface is alive: NdR3DebtForget settles the debt when it is destroyed.)
  if (!surface || surface->resource.image != d.image || surface->resource.view != d.view)
    return fail("image");
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  if (surface->layout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) {
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(surface->layout, surface->aspect);
    NdLaBarrier(dfn, command_buffer, surface->resource.image, surface->aspect & kNdR3DepthStencil,
                surface->layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, sync.stages,
                sync.access, kNdLaDepthStages, kNdLaDepthAccess);
    surface->layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  }
  const bool stereo_frame = quest_stereo::NdEyeWindowFrame(command_buffer, nullptr) != 0;
  if (stereo_frame) {
    if (!quest_stereo::NdClearEyeDepthStencil(command_buffer, d.view, d.aspects, d.depth, d.stencil,
                                              NdR3VkRect(d.area.left), NdR3VkRect(d.area.right),
                                              d.area.kind == 1))
      return fail("stereo-clear");
  } else {
    // Not a recorded stereo frame: one image, the left area (the scope is begun as is).
    VkRenderingAttachmentInfo a{};
    a.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    a.imageView = d.view;
    a.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.clearValue.depthStencil = {d.depth, d.stencil};
    VkRenderingInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.renderArea = NdR3VkRect(d.area.left);
    info.layerCount = 1;
    info.pDepthAttachment = (d.aspects & VK_IMAGE_ASPECT_DEPTH_BIT) ? &a : nullptr;
    info.pStencilAttachment = (d.aspects & VK_IMAGE_ASPECT_STENCIL_BIT) ? &a : nullptr;
    if (info.renderArea.extent.width && info.renderArea.extent.height) {
      dfn.vkCmdBeginRendering(command_buffer, &info);
      dfn.vkCmdEndRendering(command_buffer);
    }
  }
  // The scope / transfer that follows reads or writes d529 again (same layout: a memory
  // dependency; the stereo layer repeats it on the twin after the twin's clear).
  NdLaBarrier(dfn, command_buffer, surface->resource.image, surface->aspect & kNdR3DepthStencil,
              VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, kNdLaDepthStages,
              VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
              kNdLaDepthStages | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              kNdLaDepthAccess | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT);
  ++s.d1c[reason == kNdR3PayFrameStart ? kNdR3PlD1PaidStart : kNdR3PlD1PaidObs];
  return true;
}

// Pays every open debt on the depth surface (debt (b) first: NdR3PayDebts order) and settles
// the bookkeeping counters. True when something was recorded.
bool Gta4NativeGraphicsSystem::NdR3PayD1Debt(VkCommandBuffer command_buffer, uint32_t reason) {
  const uint32_t paid =
      NdR3PayDebts(command_buffer, (1u << kNdR3DebtB) | (1u << kNdR3DebtA), reason);
  if (nd_r3_plan_ && !NdR3DebtOpen(kNdR3DebtA)) nd_r3_plan_hot_ = nd_r3_plan_->d1_frame;
  return paid != 0;
}

// An observer of `object` (a resolve reads it): pay its open debt (a) first.
void Gta4NativeGraphicsSystem::NdR3DebtTouch(VkCommandBuffer command_buffer, const void* object,
                                             uint32_t reason) {
  // R3c: the surface holding I0 with D4's debt (e) open (nd_r3_chain.inc): (d), (e) paid first.
  if (NdR3DebtOpen(kNdR3DebtE)) NdR3DebtETouch(command_buffer, object);
  if (!nd_r3_plan_ || !NdR3DebtOpen(kNdR3DebtA) || nd_r3_plan_->d1.surface != object) return;
  NdR3PayD1Debt(command_buffer, reason);
}

// A destroyed surface takes the debt's content with it (both paths lose it).
void Gta4NativeGraphicsSystem::NdR3DebtForget(const void* object) {
  if (NdR3DebtOpen(kNdR3DebtE)) NdR3DebtEForget(object);  // R3c: D4's debt (e)
  if (!nd_r3_plan_ || !NdR3DebtOpen(kNdR3DebtA) || nd_r3_plan_->d1.surface != object) return;
  NdR3DebtSupersede(kNdR3DebtA);
  ++nd_r3_plan_->d1c[kNdR3PlD1Dropped];
  nd_r3_plan_->d1.surface = nullptr;
}

// A scope about to begin (or to be deferred by T4) with `info`: when it attaches the debt's
// surface, its load-op CLEARs over areas containing the debt's discharge the debt, anything else
// pays it first. Returns true when a payment was recorded (the caller re-establishes the
// attachment layouts).
bool Gta4NativeGraphicsSystem::NdR3DebtSettleAt(VkCommandBuffer command_buffer,
                                                const NativeSurfaceImage& surface,
                                                const VkRenderingInfo& info) {
  NdR3PlanState& s = *nd_r3_plan_;
  if (!NdR3DebtOpen(kNdR3DebtA) || s.d1.surface != &surface) return false;
  uint32_t cleared = 0;
  if (info.pDepthAttachment && info.pDepthAttachment->imageView == s.d1.view &&
      info.pDepthAttachment->loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR)
    cleared |= VK_IMAGE_ASPECT_DEPTH_BIT;
  if (info.pStencilAttachment && info.pStencilAttachment->imageView == s.d1.view &&
      info.pStencilAttachment->loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR)
    cleared |= VK_IMAGE_ASPECT_STENCIL_BIT;
  if (cleared && surface.resource.image == s.d1.image) {
    const NdR3DebtArea write = NdR3AreaOf(quest_stereo::GetScopeTreatment(command_buffer, info));
    if (NdR3AreaCovered(s.d1.area, s.d1.aspects, cleared, write)) {
      NdR3DebtSupersede(kNdR3DebtA);
      ++s.d1c[kNdR3PlD1Discharged];
      nd_r3_plan_hot_ = s.d1_frame;
      return false;
    }
  }
  return NdR3PayD1Debt(command_buffer, kNdR3PayObserver);
}

// Main loop, right before vkCmdBeginRendering / the T4 deferral of a scope (no scope open).
void Gta4NativeGraphicsSystem::NdR3DebtScope(VkCommandBuffer command_buffer,
                                             NativeRenderingTarget& target,
                                             const VkRenderingInfo& info) {
  NdR3PlanState& s = *nd_r3_plan_;
  // ps41 kept transparent - its own scope pays nothing (G is not written there: no (b), and (a)
  // stays open for the R3 rules); the next scope that does not attach G gets G back in the
  // readers' layout first.
  if (s.ps41_transparent || s.g_restore) [[unlikely]] {
    NdR3D2ScopeFacts f;
    f.transparent_pending = s.ps41_transparent;
    f.at_ps41 = diagnostic_command_index_ == s.ps41_transparent_index;
    f.attaches_g = target.depth_stencil_attachment_active && target.depth_surface &&
                   target.depth_surface == s.d1.surface;
    f.same_view = target.depth_view == s.d1.view;
    // LOAD + STORE of G's own view on both aspects (the lossless-scope lemma; T4 / LA / the content
    // plan may choose other ops - then ps41's scope is not transparent: a miss).
    const VkRenderingAttachmentInfo* da = info.pDepthAttachment;
    const VkRenderingAttachmentInfo* sa = info.pStencilAttachment;
    f.ops_lossless = da && sa && da->imageView == s.d1.view && sa->imageView == s.d1.view &&
                     da->loadOp == VK_ATTACHMENT_LOAD_OP_LOAD &&
                     sa->loadOp == VK_ATTACHMENT_LOAD_OP_LOAD &&
                     da->storeOp == VK_ATTACHMENT_STORE_OP_STORE &&
                     sa->storeOp == VK_ATTACHMENT_STORE_OP_STORE;
    f.restore_pending = s.g_restore;
    const NdR3D2ScopeAct act = NdR3D2ScopeDecide(f);
    s.ps41_transparent = false;
    s.ps41_transparent_index = SIZE_MAX;
    s.g_restore = act.restore_after;
    if (act.restore_g && NdR3D2RestoreG(command_buffer)) ++s.d2v[kNdR3D2vRestore];
    if (act.ps41_scope) return;
    if (act.miss) [[unlikely]]  // the usual settlement below writes G inside the window
      NdR3D2MissNote(s.d2v, s.d2_miss_logs, s.d2_missed_frame, s.d2_miss_frames, kNdR3D2vMissPs41,
                     kNdR3PlD1Slots, g_nd_r3.frame);
  }
  if (!target.depth_stencil_attachment_active || !target.depth_surface) return;
  bool paid = false;
  // ps41 kept its depth-stencil although D1's list names it: D2's rename ends here.
  if (s.ps41_kept) {
    s.ps41_kept = false;
    paid |= NdR3PayDebts(command_buffer, 1u << kNdR3DebtB, kNdR3PayWriter) != 0;
  }
  paid |= NdR3DebtSettleAt(command_buffer, *target.depth_surface, info);
  if (paid) TransitionRenderingTarget(command_buffer, target);  // payments may move layouts
}

// RecordResolveClears, depth clear scope of `surface` about to begin (layout: attachment).
void Gta4NativeGraphicsSystem::NdR3DebtClearScope(VkCommandBuffer command_buffer,
                                                  NativeSurfaceImage& surface,
                                                  const VkRenderingInfo& info) {
  if (!NdR3DebtSettleAt(command_buffer, surface, info)) return;
  if (surface.layout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const auto& dfn = vulkan_provider->vulkan_device()->functions();
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(surface.layout, surface.aspect);
    NdLaBarrier(dfn, command_buffer, surface.resource.image, surface.aspect & kNdR3DepthStencil,
                surface.layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, sync.stages,
                sync.access, kNdLaDepthStages, kNdLaDepthAccess);
    surface.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  }
}

// RecordResolveClears: may P4's depth clear scope be left out (debt (a))? True: the caller records
// no scope (its bookkeeping runs as before).
bool Gta4NativeGraphicsSystem::NdR3D1Defer(VkCommandBuffer command_buffer,
                                           const NativeCommand& command,
                                           NativeSurfaceImage& surface, const VkRenderingInfo& info,
                                           bool explicit_clear, const VkClearDepthStencilValue& value,
                                           size_t command_index, uint32_t submitted_frame) {
  NdR3PlanState& s = *nd_r3_plan_;
  if (&command != s.p4 || s.plan_frame != submitted_frame) return false;
  // D2's window passed P4 at prepare (the readers of 805 in it are bound to G's view) and is open
  // now: P4 is deferred whatever D1a / R4 say (old-path frame, foveation).
  const bool d2_owned = NdR3D2Owns(submitted_frame, &command) && NdR3D2InWindow();
  const bool d2_through = d2_owned && NdR3D2Through(submitted_frame, &command);
  if (d2_through) [[unlikely]] {
    ++s.d2v[kNdR3D2vThrough];
    if (g_nd_r3.old_path) ++s.d2v[kNdR3D2vOldPath];
  } else if (d2_owned) [[unlikely]] {
    ++s.d2v[kNdR3D2vFailsafeOff];
  }
  const auto keep = [&](uint32_t slot = kNdR3PlD1KeptP4) {
    // (One reason per kept P4; ps41 then counts nothing more, NdR3D1Ps41.)
    ++s.d1c[s.d1_frame ? slot : kNdR3PlD1KeptOff];
    if (d2_through) [[unlikely]]
      NdR3D2MissNote(s.d2v, s.d2_miss_logs, s.d2_missed_frame, s.d2_miss_frames, kNdR3D2vMissP4,
                     s.d1_frame ? slot : kNdR3PlD1KeptOff, submitted_frame);
    s.d1_frame = false;  // ps41 keeps its depth-stencil too (nothing to drop it for)
    s.ps41_quiet = true;
    s.ps41_kept = true;
    // D1's list named this write as dropped: an open (b) (805 served from G) is paid first.
    NdR3PayDebts(command_buffer, 1u << kNdR3DebtB, kNdR3PayWriter);
    return false;
  };
  if (!NdR3D1P4Wanted(s.d1_frame, d2_through) || explicit_clear || surface.is_reflection ||
      surface.samples != VK_SAMPLE_COUNT_1_BIT ||
      (surface.aspect & kNdR3DepthStencil) != kNdR3DepthStencil || !info.pDepthAttachment ||
      !info.pStencilAttachment ||
      info.pDepthAttachment->loadOp != VK_ATTACHMENT_LOAD_OP_CLEAR ||
      info.pStencilAttachment->loadOp != VK_ATTACHMENT_LOAD_OP_CLEAR ||
      info.pDepthAttachment->imageView != surface.resource.view || NdR3DebtOpen(kNdR3DebtA))
    return keep();
  const quest_stereo::ScopeTreatment t = quest_stereo::GetScopeTreatment(command_buffer, info);
  const bool stereo_frame = quest_stereo::NdEyeWindowFrame(command_buffer, nullptr) != 0;
  if (t.dead_skip || t.multiview || !(t.kind == 1 || (t.kind == 0 && !stereo_frame))) return keep();
  // A foveated depth scope here means ps41's attached scope is foveated too (FoveationFor: an eye
  // scope with depth; one colour + depth has the depth-only status at every level and mode), and
  // the detached one never is: D1a would be refused at ps41, so P4 is recorded now.
  // (R4 0x10, quest/deferred/nd_r4.inc: when R4 owns ps41 this frame it never attaches d529 - F1
  // uses its own scratch depth - so the refusal does not apply; if R4 refuses at ps41, ps41 keeps
  // its depth-stencil and NdR3DebtScope pays this debt before its scope.)
  // earlier: ... and when D2's window passed P4 (NdR3D1P4FsrGate 2): ps41 then stays transparent
  // if R4 does not skip it (NdR3D1Ps41), so G is not written before D2's end either way.
  const uint32_t fsr_gate = NdR3D1P4FsrGate(t.foveated, nd_r4_owns_p4_, d2_through);
  if (!fsr_gate) return keep(kNdR3PlD1KeptFsr);
  if (fsr_gate == 2) ++s.d2v[kNdR3D2vP4Fsr];
  NdR3PlanState::D1Debt& d = s.d1;
  d = NdR3PlanState::D1Debt{};
  d.surface = &surface;
  d.image = surface.resource.image;
  d.view = surface.resource.view;
  d.format = surface.format;
  d.aspects = kNdR3DepthStencil;
  d.area = NdR3AreaOf(t);
  d.depth = value.depth;
  d.stencil = value.stencil;
  d.frame = submitted_frame;
  d.latch = g_nd_r3.latch_count;
  d.command_index = command_index;
  NdR3DebtSet(kNdR3DebtA, &Gta4NativeGraphicsSystem::NdR3D1Payer, this, submitted_frame);
  nd_r3_plan_hot_ = true;
  ++s.d1c[kNdR3PlD1Deferred];
  if (d2_through) ++s.d2v[kNdR3D2vP4Def];
  if (NdR3Event* e = NdR3PushEvent(kNdR3ItemD1)) {  // (for the O-R3 macro-oracle)
    e->command_index = command_index;
    e->image = NativeVulkanHandleIdentity(d.image);
    e->right_image = NativeVulkanHandleIdentity(
        t.kind == 1 ? quest_stereo::RightEye(d.image, &e->right_layer) : VK_NULL_HANDLE);
    e->format = uint32_t(d.format);
    e->aspects = d.aspects;
    e->stereo_kind = t.kind;
    e->left = d.area.left;
    e->right = d.area.right;
    e->bits[0] = std::bit_cast<uint32_t>(d.depth);
    e->bits[1] = d.stencil;
  }
  return true;
}

// Main loop, the ps41 draw before the scope split: 0 nothing, 1 the depth-stencil attachment was
// dropped (D1a), 2 dropped and the D1 oracle samples it (the caller ends an open scope and calls
// NdR3D1OracleS).
uint32_t Gta4NativeGraphicsSystem::NdR3D1Ps41(VkCommandBuffer command_buffer,
                                              const NativeCommand& command,
                                              NativeRenderingTarget& target, size_t command_index,
                                              bool rendering, bool diag, bool substituted,
                                              bool joins_open, uint32_t submitted_frame) {
  NdR3PlanState& s = *nd_r3_plan_;
  if (&command != s.ps41 || s.plan_frame != submitted_frame) return 0;
  // D2's window passed ps41 at prepare and is open now. Where D1a keeps the depth-stencil, ps41
  // stays "transparent": G attached as today (same scope, treatment, pipeline), not written (no
  // depth-stencil effect), and its own scope neither pays (b) nor settles (a) (NdR3DebtScope).
  // Diagnostic FRAMES record ps41 itself (transparent); a substituted draw, joining the open scope,
  // missing content, no debt (a) of this frame: a miss.
  const bool d2_through = NdR3D2Through(submitted_frame, &command) && NdR3D2InWindow();
  const auto keep = [&](uint32_t slot) {
    if (!s.ps41_quiet) ++s.d1c[slot];
    if (d2_through) [[unlikely]] {
      NativeSurfaceImage* ds = target.depth_surface;
      NdR3Ps41Facts f;
      f.d2_through = true;
      f.diag = substituted;
      f.joins_open = joins_open;
      f.debt_a_open = NdR3DebtOpen(kNdR3DebtA) && s.d1.frame == submitted_frame;
      f.ds_attached = target.depth_stencil_attachment_active && ds && s.d1.surface == ds &&
                      target.depth_view == s.d1.view;
      f.content = f.ds_attached &&
                  HasCurrentPlacementContent(*ds, command.pipeline_state->depth_stencil, true,
                                             submitted_frame) &&
                  ds->aspect_content.Has(VK_IMAGE_ASPECT_DEPTH_BIT) &&
                  ds->aspect_content.Has(VK_IMAGE_ASPECT_STENCIL_BIT);
      f.no_ds_effect = NdR3D1aNoDepthStencilEffect(NdR3StateOf(command.fixed_function_state));
      if (NdR3Ps41Transparent(f)) {
        ++s.d2v[kNdR3D2vPs41Tr];
        s.ps41_transparent = true;
        s.ps41_transparent_index = command_index;
        nd_r3_plan_hot_ = true;
        return 0u;
      }
      NdR3D2MissNote(s.d2v, s.d2_miss_logs, s.d2_missed_frame, s.d2_miss_frames, kNdR3D2vMissPs41,
                     substituted ? kNdR3PlD1Slots + 1u : joins_open ? kNdR3PlD1Slots + 2u : slot,
                     submitted_frame);
    }
    s.ps41_kept = true;  // NdR3DebtScope pays (b) and settles (a) before its scope begins
    return 0u;
  };
  if (!s.d1_frame) return keep(kNdR3PlD1KeptOff);
  if (diag) return keep(kNdR3PlD1KeptDiag);
  if (rendering) return keep(kNdR3PlD1KeptOpen);
  if (!NdR3DebtOpen(kNdR3DebtA) || !target.depth_stencil_attachment_active || !target.depth_surface ||
      s.d1.surface != target.depth_surface || target.depth_view != s.d1.view)
    return keep(kNdR3PlD1KeptNoDebt);
  NativeSurfaceImage& ds = *target.depth_surface;
  if (!HasCurrentPlacementContent(ds, command.pipeline_state->depth_stencil, true, submitted_frame) ||
      !ds.aspect_content.Has(VK_IMAGE_ASPECT_DEPTH_BIT) ||
      !ds.aspect_content.Has(VK_IMAGE_ASPECT_STENCIL_BIT) ||
      !NdR3D1aNoDepthStencilEffect(NdR3StateOf(command.fixed_function_state)))
    return keep(kNdR3PlD1KeptContent);
  // The scope with and without its depth-stencil attachment: the same stereo treatment and the
  // same rate-map status.
  std::array<VkRenderingAttachmentInfo, kRenderTargetCount> colours{};
  uint32_t colour_count = 0;
  for (uint32_t i = 0; i < kRenderTargetCount; ++i) {
    VkRenderingAttachmentInfo& a = colours[i];
    a.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    if (target.color_attachment_mask & (1u << i)) {
      a.imageView = target.color_views[i];
      a.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
      a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      colour_count = i + 1;
    }
  }
  VkRenderingAttachmentInfo depth{};
  depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  depth.imageView = target.depth_view;
  depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo with{};
  with.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  with.renderArea.extent = {target.width, target.height};
  with.layerCount = 1;
  with.colorAttachmentCount = colour_count;
  with.pColorAttachments = colour_count ? colours.data() : nullptr;
  with.pDepthAttachment = &depth;
  with.pStencilAttachment = &depth;
  VkRenderingInfo without = with;
  without.pDepthAttachment = without.pStencilAttachment = nullptr;
  const quest_stereo::ScopeTreatment tw = quest_stereo::GetScopeTreatment(command_buffer, with);
  const quest_stereo::ScopeTreatment tn = quest_stereo::GetScopeTreatment(command_buffer, without);
  if (!colour_count || tw.dead_skip || tn.dead_skip || !quest_stereo::SameScopeTreatment(tw, tn))
    return keep(kNdR3PlD1KeptTreat);
  if (tw.foveated != tn.foveated) return keep(kNdR3PlD1KeptFsr);
  // Applied. The consumption the attached scope's depth LOAD would make (outside a scope:
  // dead::ConsumeViews only).
  NativeRenderingTarget old_target = target;
  quest_stereo::NoteSampledViews(command_buffer, &target.depth_view, 1);
  target.depth_stencil_attachment_active = false;
  ++s.d1c[kNdR3PlD1NoDs];
  // Micro-oracle: one colour attachment, a draw type the replay knows.
  NdR3PlanState::Oracle& o = s.oracle;
  if ((o.armed & 2u) && std::popcount(target.color_attachment_mask) == 1 &&
      (command.type == CommandType::kDrawPrimitive || command.type == CommandType::kDrawIndexedPrimitive ||
       command.type == CommandType::kDrawPrimitiveUp)) {
    o.armed &= ~2u;
    o.d1_command = &command;
    o.d1_index = command_index;
    o.d1_target = old_target;
    o.d1_slot = uint32_t(std::countr_zero(target.color_attachment_mask));
    o.d1_real = target.color_surfaces[o.d1_slot];
    if (o.d1_real) return 2;
  }
  return 1;
}

// ---------------------------------------------------------------- W1 --
// RecordResolve, kCopy of a depth resolve, right before vkCmdCopyImage: arm the stereo layer's
// eye-window clamp (it decides; NdR3W1Copied reads the outcome).
bool Gta4NativeGraphicsSystem::NdR3W1Arm(VkCommandBuffer command_buffer,
                                         const NativeSurfaceImage& source,
                                         const NativeTextureImage& destination, bool full) {
  if (!nd_r3_plan_) return false;
  NdR3PlanState& s = *nd_r3_plan_;
  if (!full || source.samples != VK_SAMPLE_COUNT_1_BIT || source.is_reflection ||
      destination.is_reflection || !(source.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ||
      source.width != destination.width || source.height != destination.height ||
      source.width < 1024)
    return false;
  const auto it = s.w1.find(&destination);
  if (it == s.w1.end() || it->second.image != destination.resource.image) {
    ++s.w1c[kNdR3PlW1GsNoHist];
    return false;
  }
  if (it->second.serial != destination.aspect_content.depth.writer_serial) {
    ++s.w1c[kNdR3PlW1GsWritten];
    return false;
  }
  if (!quest_stereo::NdClampNextCopy(command_buffer)) return false;
  ++s.w1c[kNdR3PlW1Armed];
  return true;
}

// Right after the armed vkCmdCopyImage: the stereo layer's outcome.
uint32_t Gta4NativeGraphicsSystem::NdR3W1Copied(VkCommandBuffer command_buffer) {
  const uint32_t outcome = quest_stereo::NdTakeCopyClamp(command_buffer);
  if (nd_r3_plan_ && outcome < kNdR3W1Count) ++nd_r3_plan_->w1_outcomes[outcome];
  return outcome;
}

// After mark_completed_resolve of a depth kCopy (W1 live this frame): the destination's
// bookkeeping right after the pair's copy (the next frame's arm compares it), and the oracle.
void Gta4NativeGraphicsSystem::NdR3W1After(VkCommandBuffer command_buffer,
                                           NativeSurfaceImage& source,
                                           NativeTextureImage& destination, uint32_t outcome,
                                           VkImageAspectFlags copied_aspects) {
  if (!nd_r3_plan_) nd_r3_plan_ = std::make_shared<NdR3PlanState>();
  NdR3PlanState& s = *nd_r3_plan_;
  NdR3PlanState::W1Hist& h = s.w1[&destination];
  h.image = destination.resource.image;
  h.serial = destination.aspect_content.depth.writer_serial;
  NdR3PlanState::Oracle& o = s.oracle;
  if (outcome == kNdR3W1Clamped && (o.armed & 1u) && copied_aspects) {
    o.armed &= ~1u;
    NdR3W1OracleSample(command_buffer, source, destination, copied_aspects);
  }
}

// ---------------------------------------------------------------- micro-oracles --
bool Gta4NativeGraphicsSystem::NdR3PlanOracleBuffer(VkDeviceSize bytes) {
  NdR3PlanState::Oracle& o = nd_r3_plan_->oracle;
  const VkDeviceSize total = NdLaAlign(bytes, 256) + 256;  // + the consume texels
  if (o.buffer.buffer && o.buffer.capacity >= total) {
    o.consume_off = o.buffer.capacity - 256;
    return true;
  }
  if (o.buffer.buffer) DestroyNativeUploadBuffer(o.buffer);
  o.buffer = NativeUploadBuffer{};
  if (!CreateNativeUploadBuffer(NdLaAlign(total, 1u << 20), o.buffer, true)) {
    o.buffer = NativeUploadBuffer{};
    o.failed = true;
    NdLog("nd-r3-oracle: plan readback buffer creation failed (W1 / D1 oracle off)");
    return false;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  o.coherent = (vulkan_provider->vulkan_device()->memory_types().host_coherent &
                (1u << o.buffer.memory_type)) != 0;
  o.consume_off = o.buffer.capacity - 256;
  NdLog(fmt::format("nd-r3-oracle: plan readback buffer {} MB", o.buffer.capacity >> 20));
  return true;
}

// Readback of `parts` (aspect, texel bytes) of image a (real, in a_layout) and image b (scratch,
// in b_layout) for one eye; both images are left in their layouts. The comparison runs after the
// slot fence (NdR3PlanOnSlotCompleted).
void Gta4NativeGraphicsSystem::NdR3PlanReadback(VkCommandBuffer command_buffer, VkImage a,
                                                VkImageLayout a_layout, VkImageAspectFlags a_all,
                                                VkImage b, VkImageLayout b_layout,
                                                VkImageAspectFlags b_all, uint32_t item,
                                                uint32_t width, uint32_t height,
                                                const VkImageAspectFlags* aspects,
                                                const uint32_t* texels, uint32_t count) {
  NdR3PlanState& s = *nd_r3_plan_;
  NdR3PlanState::Oracle& o = s.oracle;
  const auto skip = [&](const char* reason) {
    NdLog(fmt::format("nd-r3-oracle-skip item={} f={} reason={}", kNdR3ItemNames[item], g_nd_r3.frame, reason));
  };
  uint32_t eye = (o.samples & 1u) ? 1u : 0u;
  ++o.samples;
  uint32_t layer_a = 0, layer_b = 0;
  VkImage ea = a, eb = b;
  if (eye) {
    ea = quest_stereo::RightEye(a, &layer_a);
    eb = quest_stereo::RightEye(b, &layer_b);
    if (!ea || !eb) {
      eye = 0;
      ea = a;
      eb = b;
      layer_a = layer_b = 0;
    }
  }
  VkDeviceSize bytes = 0;
  for (uint32_t i = 0; i < count; ++i) bytes += 2 * NdLaAlign(VkDeviceSize(width) * height * texels[i], 256);
  if (!NdR3PlanOracleBuffer(bytes)) return skip("buffer");
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  const NativeImageLayoutSynchronization sa = ImageLayoutSynchronization(a_layout, a_all);
  const NativeImageLayoutSynchronization sb = ImageLayoutSynchronization(b_layout, b_all);
  // (Barriers on eye images are repeated on their twins by the stereo tape; a readback copy
  // flushes the queued right-eye commands first.)
  NdLaBarrier(dfn, command_buffer, a, a_all, a_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sa.stages,
              sa.access, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  NdLaBarrier(dfn, command_buffer, b, b_all, b_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sb.stages,
              sb.access, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  VkDeviceSize off = 0;
  o.part_count = 0;
  for (uint32_t i = 0; i < count && i < o.parts.size(); ++i) {
    NdR3PlanState::Oracle::Part& p = o.parts[o.part_count++];
    p.aspect = aspects[i];
    p.texel = texels[i];
    const VkDeviceSize size = NdLaAlign(VkDeviceSize(width) * height * texels[i], 256);
    p.a = off;
    p.b = off + size;
    off += 2 * size;
    VkBufferImageCopy copy{};
    copy.imageSubresource = {aspects[i], 0, layer_a, 1};
    copy.imageExtent = {width, height, 1};
    copy.bufferOffset = p.a;
    dfn.vkCmdCopyImageToBuffer(command_buffer, ea, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               o.buffer.buffer, 1, &copy);
    copy.imageSubresource.baseArrayLayer = layer_b;
    copy.bufferOffset = p.b;
    dfn.vkCmdCopyImageToBuffer(command_buffer, eb, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               o.buffer.buffer, 1, &copy);
  }
  NdLaBarrier(dfn, command_buffer, a, a_all, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, a_layout,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, sa.stages, sa.access);
  NdLaBarrier(dfn, command_buffer, b, b_all, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b_layout,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, sb.stages, sb.access);
  VkMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0,
                           1, &host, 0, nullptr, 0, nullptr);
  o.item = item;
  o.eye = eye;
  o.width = width;
  o.height = height;
  o.win_on = NdR3PlanWindow(eye, width, height, o.win);
  o.pending = true;
  o.pending_slot = active_frame_slot_ & 1u;
  o.pending_latch = g_nd_r3.latch_count;
  o.frame = g_nd_r3.frame;
}

// W1: right after the clamped copy (destination in SHADER_READ_ONLY, source in TRANSFER_SRC):
// the old path's destination = a whole copy of the source into R', then the readback.
void Gta4NativeGraphicsSystem::NdR3W1OracleSample(VkCommandBuffer command_buffer,
                                                  NativeSurfaceImage& source,
                                                  NativeTextureImage& destination,
                                                  VkImageAspectFlags copied_aspects) {
  NdR3PlanState& s = *nd_r3_plan_;
  NdR3PlanState::Oracle& o = s.oracle;
  const VkImageAspectFlags aspect = destination.aspect & kNdR3DepthStencil;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider->vulkan_device();
  if (o.failed || o.pending || !aspect) return;
  if (!NdR3PlanScratch(device, o.w1_ref, destination.format, aspect, destination.width,
                       destination.height)) {
    o.failed = true;
    return;
  }
  // (Sizes for the buffer: depth 4 bytes, stencil 1 byte per texel.)
  std::array<VkImageAspectFlags, 2> aspects{};
  std::array<uint32_t, 2> texels{};
  uint32_t count = 0;
  if (copied_aspects & VK_IMAGE_ASPECT_DEPTH_BIT) {
    aspects[count] = VK_IMAGE_ASPECT_DEPTH_BIT;
    texels[count++] = NdLaDepthBytes(destination.format);
  }
  if (copied_aspects & VK_IMAGE_ASPECT_STENCIL_BIT) {
    aspects[count] = VK_IMAGE_ASPECT_STENCIL_BIT;
    texels[count++] = 1;
  }
  VkDeviceSize bytes = 0;
  for (uint32_t i = 0; i < count; ++i)
    bytes += 2 * NdLaAlign(VkDeviceSize(destination.width) * destination.height * texels[i], 256);
  if (!count || !texels[0] || !NdR3PlanOracleBuffer(bytes)) return;
  const auto& dfn = device->functions();
  // Consume R' before seeding it (a skipped seed would compare against an old R').
  nd_dr::ConsumeTexel(dfn, command_buffer, o.w1_ref, o.buffer.buffer, o.consume_off);
  const NativeImageLayoutSynchronization ss = ImageLayoutSynchronization(source.layout, source.aspect);
  // (Both aspects of a depth-stencil image in every barrier: separate depth / stencil layouts
  // are not enabled; only the copied aspects are compared.)
  nd_dr::Seed(dfn, command_buffer, source.resource.image, source.layout, ss.stages, ss.access,
              aspect, o.w1_ref);
  ++s.w1c[kNdR3PlW1Sampled];
  NdR3PlanReadback(command_buffer, destination.resource.image, destination.layout, aspect,
                   o.w1_ref.image, o.w1_ref.layout, aspect, kNdR3ItemW1, destination.width,
                   destination.height, aspects.data(), texels.data(), count);
  o.note = fmt::format("fmt={} copied={:#x}", uint32_t(destination.format), uint32_t(copied_aspects));
}

// D1 S (the caller ended any scope; ps41 is about to be drawn without depth-stencil into the
// real colour): C' <- colour, D' <- d529, D' gets debt (a)'s clear = the old path's d529.
void Gta4NativeGraphicsSystem::NdR3D1OracleS(VkCommandBuffer command_buffer) {
  NdR3PlanState& s = *nd_r3_plan_;
  NdR3PlanState::Oracle& o = s.oracle;
  const auto skip = [&](const char* reason) {
    o.d1_s = false;
    NdLog(fmt::format("nd-r3-oracle-skip item=d1 f={} reason={}", g_nd_r3.frame, reason));
  };
  NativeSurfaceImage* c = o.d1_real;
  NativeSurfaceImage* ds = o.d1_target.depth_surface;
  if (o.failed || o.pending || !c || !ds || c->layout == VK_IMAGE_LAYOUT_UNDEFINED ||
      ds->layout == VK_IMAGE_LAYOUT_UNDEFINED || c->aspect != VK_IMAGE_ASPECT_COLOR_BIT)
    return skip("objects");
  const uint32_t texel = c->format == VK_FORMAT_R16G16B16A16_SFLOAT ? 8u
                         : c->format == VK_FORMAT_R32G32B32A32_SFLOAT ? 16u : 4u;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider->vulkan_device();
  if (!NdR3PlanScratch(device, o.d1_c, c->format, VK_IMAGE_ASPECT_COLOR_BIT, c->width, c->height) ||
      !NdR3PlanScratch(device, o.d1_ds, ds->format, ds->aspect & kNdR3DepthStencil, ds->width,
                       ds->height)) {
    o.failed = true;
    return skip("objects");
  }
  if (!NdR3PlanOracleBuffer(2 * NdLaAlign(VkDeviceSize(c->width) * c->height * texel, 256)))
    return skip("buffer");
  const auto& dfn = device->functions();
  nd_dr::ConsumeTexel(dfn, command_buffer, o.d1_c, o.buffer.buffer, o.consume_off);
  nd_dr::ConsumeTexel(dfn, command_buffer, o.d1_ds, o.buffer.buffer, o.consume_off + 16);
  const NativeImageLayoutSynchronization cs = ImageLayoutSynchronization(c->layout, c->aspect);
  nd_dr::Seed(dfn, command_buffer, c->resource.image, c->layout, cs.stages, cs.access,
              VK_IMAGE_ASPECT_COLOR_BIT, o.d1_c);
  const NativeImageLayoutSynchronization dss = ImageLayoutSynchronization(ds->layout, ds->aspect);
  nd_dr::Seed(dfn, command_buffer, ds->resource.image, ds->layout, dss.stages, dss.access,
              o.d1_ds.aspect, o.d1_ds);
  // The old path's d529 at ps41: P4's values over P4's areas (the open debt's payload).
  const NdR3PlanState::D1Debt& d = s.d1;
  if (quest_stereo::NdEyeWindowFrame(command_buffer, nullptr)) {
    if (!quest_stereo::NdClearEyeDepthStencil(command_buffer, o.d1_ds.view, d.aspects & o.d1_ds.aspect,
                                              d.depth, d.stencil, NdR3VkRect(d.area.left),
                                              NdR3VkRect(d.area.right), d.area.kind == 1))
      return skip("debt-clear");
  } else {
    VkRenderingAttachmentInfo a{};
    a.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    a.imageView = o.d1_ds.view;
    a.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.clearValue.depthStencil = {d.depth, d.stencil};
    VkRenderingInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.renderArea = NdR3VkRect(d.area.left);
    info.layerCount = 1;
    info.pDepthAttachment = (o.d1_ds.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? &a : nullptr;
    info.pStencilAttachment = (o.d1_ds.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? &a : nullptr;
    dfn.vkCmdBeginRendering(command_buffer, &info);
    dfn.vkCmdEndRendering(command_buffer);
  }
  NdLaBarrier(dfn, command_buffer, o.d1_ds.image, o.d1_ds.aspect,
              VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, kNdLaDepthStages, kNdLaDepthAccess,
              kNdLaDepthStages, kNdLaDepthAccess);
  o.d1_s = true;
  nd_r3_plan_v_ = o.d1_index;
  ++s.d1c[kNdR3PlD1Sampled];
}

// D1 V (the caller ended any scope; the command after ps41): ps41 the OLD way into C' + D', then
// the readback of the real colour and C'.
void Gta4NativeGraphicsSystem::NdR3D1OracleV(VkCommandBuffer command_buffer) {
  NdR3PlanState& s = *nd_r3_plan_;
  NdR3PlanState::Oracle& o = s.oracle;
  nd_r3_plan_v_ = SIZE_MAX;
  if (!o.d1_s || !o.d1_command || !o.d1_real) return;
  o.d1_s = false;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  NativeRenderingTarget t = o.d1_target;
  t.color_views[o.d1_slot] = o.d1_c.view;
  t.depth_view = o.d1_ds.view;
  t.depth_stencil_attachment_active = true;
  std::array<VkRenderingAttachmentInfo, kRenderTargetCount> colours{};
  uint32_t colour_count = 0;
  for (uint32_t i = 0; i < kRenderTargetCount; ++i) {
    VkRenderingAttachmentInfo& a = colours[i];
    a.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    if (t.color_attachment_mask & (1u << i)) {
      a.imageView = t.color_views[i];
      a.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
      a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      colour_count = i + 1;
    }
  }
  VkRenderingAttachmentInfo depth{};
  depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  depth.imageView = o.d1_ds.view;
  depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea.extent = {t.width, t.height};
  info.layerCount = 1;
  info.colorAttachmentCount = colour_count;
  info.pColorAttachments = colours.data();
  info.pDepthAttachment = (o.d1_ds.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? &depth : nullptr;
  info.pStencilAttachment = (o.d1_ds.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? &depth : nullptr;
  const quest_stereo::ScopeTreatment treatment = quest_stereo::GetScopeTreatment(command_buffer, info);
  if (treatment.dead_skip) {
    NdLog(fmt::format("nd-r3-oracle-skip item=d1 f={} reason=replay-dead", g_nd_r3.frame));
    return;
  }
  NdDrHooks saved;
  NdDrSuspendHooks(saved);
  dfn.vkCmdBeginRendering(command_buffer, &info);
  const NativeCommand& head = *o.d1_command;
  bool recorded = false;
  if (head.type == CommandType::kDrawIndexedPrimitive)
    recorded = RecordIndexedPrimitive(command_buffer, head, t.width, t.height, t, recording_resources_);
  else if (head.type == CommandType::kDrawPrimitiveUp)
    recorded = RecordPrimitiveUp(command_buffer, head, t.width, t.height, t, recording_resources_);
  else if (head.type == CommandType::kDrawPrimitive)
    recorded = RecordPrimitive(command_buffer, head, t.width, t.height, t, recording_resources_);
  dfn.vkCmdEndRendering(command_buffer);
  NdDrRestoreHooks(saved);
  if (!recorded) {
    NdLog(fmt::format("nd-r3-oracle-skip item=d1 f={} reason=replay-failed", g_nd_r3.frame));
    return;
  }
  NativeSurfaceImage& c = *o.d1_real;
  const VkImageAspectFlags colour = VK_IMAGE_ASPECT_COLOR_BIT;
  const uint32_t texel = c.format == VK_FORMAT_R16G16B16A16_SFLOAT ? 8u
                         : c.format == VK_FORMAT_R32G32B32A32_SFLOAT ? 16u : 4u;
  NdR3PlanReadback(command_buffer, c.resource.image, c.layout, colour, o.d1_c.image,
                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, colour, kNdR3ItemD1, c.width, c.height,
                   &colour, &texel, 1);
  o.note = fmt::format("fmt={} kind={} fsr={} cmd={}", uint32_t(c.format), treatment.kind,
                       treatment.foveated ? 1 : 0, o.d1_index);
}

void Gta4NativeGraphicsSystem::NdR3PlanOnSlotCompleted(uint32_t slot) {
  if (!nd_r3_plan_) return;
  NdR3PlanState::Oracle& o = nd_r3_plan_->oracle;
  if (!o.pending || slot != o.pending_slot || g_nd_r3.latch_count == o.pending_latch ||
      !o.buffer.mapping)
    return;
  o.pending = false;
  if (!o.coherent) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* device = vulkan_provider->vulkan_device();
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = o.buffer.memory;
    range.size = VK_WHOLE_SIZE;
    device->functions().vkInvalidateMappedMemoryRanges(device->device(), 1, &range);
  }
  uint64_t px = 0, full = 0, win = 0;
  std::string first, aspects;
  for (uint32_t p = 0; p < o.part_count; ++p) {
    const NdR3PlanState::Oracle::Part& part = o.parts[p];
    aspects += fmt::format("{}{:X}", aspects.empty() ? "" : ",", uint32_t(part.aspect));
    const uint8_t* a = o.buffer.mapping + part.a;
    const uint8_t* b = o.buffer.mapping + part.b;
    for (uint32_t y = 0; y < o.height; ++y) {
      for (uint32_t x = 0; x < o.width; ++x) {
        const uint64_t at = (uint64_t(y) * o.width + x) * part.texel;
        ++px;
        if (std::memcmp(a + at, b + at, part.texel) == 0) continue;
        ++full;
        const bool inside = o.win_on && int32_t(x) >= o.win.x && int32_t(y) >= o.win.y &&
                            x < uint32_t(o.win.x) + o.win.width && y < uint32_t(o.win.y) + o.win.height;
        if (inside) ++win;
        if (first.empty()) {
          std::string ha, hb;
          for (uint32_t i = 0; i < part.texel; ++i) {
            ha += fmt::format("{:02X}", a[at + i]);
            hb += fmt::format("{:02X}", b[at + i]);
          }
          first = fmt::format("{},{}:{}/{}", x, y, ha, hb);
        }
      }
    }
  }
  NdLog(fmt::format("nd-r3-oracle item={} f={} eye={} px={} full_diff={} win_diff={} out_diff={} "
                    "aspects={} win={} first={} {}",
                    kNdR3ItemNames[o.item], o.frame, o.eye ? "R" : "L", px, full, win, full - win,
                    aspects,
                    o.win_on ? fmt::format("{},{},{},{}", o.win.x, o.win.y, o.win.x + int32_t(o.win.width),
                                           o.win.y + int32_t(o.win.height))
                             : std::string("whole"),
                    first.empty() ? "-" : first, o.note));
}

// Device teardown: scratch images, readback buffer, open debt (its images go with the device).
void Gta4NativeGraphicsSystem::NdR3PlanRelease() {
  if (NdR3DebtOpen(kNdR3DebtA)) NdR3DebtSupersede(kNdR3DebtA);
  quest_stereo::NdSetW1Tracking(false);
  if (!nd_r3_plan_) return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  NdR3PlanState::Oracle& o = nd_r3_plan_->oracle;
  if (device) {
    nd_dr::DestroyImage(device, o.w1_ref);
    nd_dr::DestroyImage(device, o.d1_c);
    nd_dr::DestroyImage(device, o.d1_ds);
  }
  if (o.buffer.buffer) DestroyNativeUploadBuffer(o.buffer);
  o.buffer = NativeUploadBuffer{};
  o.pending = o.d1_s = false;
  nd_r3_plan_->w1.clear();
  nd_r3_plan_->d1 = NdR3PlanState::D1Debt{};
}
