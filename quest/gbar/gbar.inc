// The renderer glue of quest/gbar - cvars, the per-frame latch (RecordNativeFrame), the one-shot barrier site
// tags and the 120-frame log lines. Included by graphics_system.cpp inside namespace
// rex::graphics::gta4_native after the other quest .inc files; the pure logic is quest/gbar/*_logic.h
// (included at the top of graphics_system.cpp), host tests quest/gbar/tests. Every cvar 0 (default): the
// recorded Vulkan command stream is byte-for-byte today's.
static_assert(GBAR_MUTANT == 0, "GBAR_MUTANT is for the host tests of quest/gbar only (it weakens the rules)");

// ---- item A: barrier census / DIAGNOSTIC ceiling -------------------------------------------------------
REXCVAR_DEFINE_UINT32(gta4_quest_bar_narrow, 0, "GTA IV/Graphics/Native Renderer",
                      "0 = today (default). 1 = exact narrowing of "
                      "R1 publication barriers by the frame's VS-reader summary: NOT BUILT, runs as 0 (one log "
                      "line). 2 = DIAGNOSTIC CEILING, NOT A SETTING: VERTEX_SHADER is dropped from the dstStageMask "
                      "of every image-only barrier call whose barriers all go to SHADER_READ_ONLY_OPTIMAL - vertex "
                      "texture fetch becomes unsynchronised and the picture MAY BREAK; logs 'GBAR CEILING ARMED' when "
                      "armed and again every 120 frames while armed; for one A/B of GPU work only (prop_lock with "
                      "END=1), never a default")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_bar_census, false, "GTA IV/Graphics/Native Renderer",
                    "Count the renderer's vkCmdPipelineBarrier calls that pass the stereo layer's wrapper "
                    "(WPipelineBarrier; the layer's own barriers are not counted, right-eye twins only as 'twin') - "
                    "shader-read barriers, those with VERTEX in dst, by tagged site, what value 2 would drop and why "
                    "the rest is kept - line 'gbar/frame' per full 120-frame window. Log only: the command stream is "
                    "unchanged")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// ---- item B: STORE_OP_NONE for an unwritten depth / stencil aspect (stage R, right-eye replays) -------------
REXCVAR_DEFINE_UINT32(gta4_quest_ds_store_none, 0, "GTA IV/Graphics/Native Renderer",
                      "0 = today (default). 1 = stage R: a right-eye "
                      "replay's depth / stencil aspect with loadOp LOAD, storeOp STORE, no resolve and no write in the "
                      "whole replayed tape (draws by the pipeline's static depth-stencil state and the live stencil "
                      "write mask, ClearAttachments, queries; anything unknown = a write) gets STORE_OP_NONE - exact "
                      "by Vulkan semantics, not yet proven on the headset (driver behaviour of a split NONE on D32S8 "
                      "unknown). Stage L (left eye, prediction + split) is NOT built")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_ds_store_census, false, "GTA IV/Graphics/Native Renderer",
                    "Walk every right-eye replay's tape and count which depth / stencil aspects are "
                    "provably unwritten and why the others are not - line 'ds-none/frame' every 120 frames. Log only")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// ---- item C: the night M1 gap - a light mark with a VS texture (level A: CPU textures) ----------------------
REXCVAR_DEFINE_UINT32(gta4_quest_m1_vs_hazard, 0, "GTA IV/Graphics/Native Renderer",
                      "0 = today (default: any VS texture refuses the "
                      "light mark's scope reuse). 1 = level A: a mark whose VS samples only CPU-uploaded textures "
                      "(identity by the sampled view, SHADER_READ_ONLY layout, not an attachment of the open scope by "
                      "VkImage or memory, open scope fully known, no R2 / N5 L frame) reuses the open scope like a "
                      "mark without VS textures; every other gate condition unchanged. GPU-produced VS textures "
                      "(level B) are NOT built: refused")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_m1_vs_census, false, "GTA IV/Graphics/Native Renderer",
                    "Evaluate the VS-texture hazard rule for light marks whose only refusal is the VS "
                    "texture and count the verdicts, and with the mode on whether the open scope was really reused "
                    "(reused / noreuse / violation) - line 'm1-vs/frame' per full 120-frame window. Log only")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
std::atomic<uint32_t> g_m58_m1vs_bits{0};  // low byte mode, 0x100 census (recorder thread writes)
std::array<std::atomic<uint64_t>, quest_gbar::kM1CountN> g_m58_m1vs_counts{};
std::array<uint64_t, quest_gbar::kM1CountN> g_m58_m1vs_last{};  // (report block only)
// Log windows (item A, C, B): frames since the window began (M58Latch), and a reset request on a mode change (the
// report block then takes a fresh baseline and prints nothing for the partial window).
enum M58Win : uint32_t { kM58WinBar = 0, kM58WinM1, kM58WinDs, kM58WinCount };
std::array<std::atomic<uint32_t>, kM58WinCount> g_m58_win_frames{};
std::array<std::atomic<bool>, kM58WinCount> g_m58_win_reset{};
}  // namespace

// Item C armed (census or mode): PrepareFrameTextures stamps the "direct view" proof, the gate evaluates.
inline bool M58M1VsLive() { return g_m58_m1vs_bits.load(std::memory_order_relaxed) != 0; }
// After ReuseNativeLightingAttachments for a mark the gate admitted: reused or not, and today's invariant.
inline void M58M1VsAfterReuse(bool reused, bool invariant_ok) {
  g_m58_m1vs_counts[reused ? quest_gbar::kM1Reused : quest_gbar::kM1NoReuse].fetch_add(1, std::memory_order_relaxed);
  if (!invariant_ok) [[unlikely]] {
    g_m58_m1vs_counts[quest_gbar::kM1Violation].fetch_add(1, std::memory_order_relaxed);
#if REX_PLATFORM_ANDROID
    __android_log_print(ANDROID_LOG_ERROR, "gta4-quest",
                        "m1-vs: VIOLATION - an admitted VS-texture mark reused the scope with a colour write mask "
                        "or a different target (the white-coronas condition); item C must be turned off");
#endif
  }
}

// The reuse gate of a light mark (RecordNativeFrame), as its LAST condition: today's other conditions all hold and
// the setup VS samples textures (vs_mask). Off: false after one load (= today's refusal).
bool Gta4NativeGraphicsSystem::M58M1VsGate(const NativeCommand& command, uint32_t vs_mask,
                                           const NativeRenderingTarget& scope,
                                           const NativeProducerDepthResolve& resolve) {
  const uint32_t bits = g_m58_m1vs_bits.load(std::memory_order_relaxed);
  if (!bits) [[likely]] return false;
  using namespace quest_gbar;
  const auto add = [](uint32_t c) { g_m58_m1vs_counts[c].fetch_add(1, std::memory_order_relaxed); };
  add(kM1Seen);
  M1VsScope sc;
  // (n1_frame_.tail 0 = quest_n1::kTsOff, n1_logic.h: no N1 TAIL state this frame; any other state = unknown scope)
  sc.known = n1_frame_.tail == 0 &&!scope.temporal_motion && !scope.temporal_reactive &&
             !scope.temporal_jitter && !scope.uses_presenter && !scope.is_reflection;
  for (uint32_t i = 0; i < kRenderTargetCount; ++i) {
    if (!(scope.color_attachment_mask & (1u << i))) continue;
    const NativeSurfaceImage* s = scope.color_surfaces[i];
    sc.Add(s ? uint64_t(s->resource.image) : 0, s ? uint64_t(s->resource.memory) : 0);
  }
  if (scope.depth_stencil_attachment_active) {
    const NativeSurfaceImage* d = scope.depth_surface;
    sc.Add(d ? uint64_t(d->resource.image) : 0, d ? uint64_t(d->resource.memory) : 0);
  }
  if (resolve.attached) {
    const NativeTextureImage* r = resolve.destination;
    sc.Add(r ? uint64_t(r->resource.image) : 0, r ? uint64_t(r->resource.memory) : 0);
  }
  M1VsStage stages[kM1VsMaxStages] = {};
  for (uint32_t s = 0; s < kShaderTextureCount && s < kM1VsMaxStages; ++s) {
    if (!(vs_mask & (1u << s))) continue;
    const auto& texture = command.textures[s];
    M1VsStage& st = stages[s];
    st.bound = texture != nullptr;
    if (!st.bound) continue;
    const auto found = command.bindings_prepared ? native_texture_images_.find(texture->generation)
                                                 : native_texture_images_.end();
    if (found == native_texture_images_.end() || !found->second) continue;  // found = false: "lookup"
    const NativeTextureImage& image = *found->second;
    st.found = true;
    st.view_match = image.resource.view && command.quest_sampled_views[s] == image.resource.view;
    // (proof point 1: this frame's walk wrote exactly that view into the descriptor - PrepareFrameTextures)
    st.direct = command.quest_m58_vs_walk == m58_bind_walk_ && m58_bind_walk_ != 0 &&
                (command.quest_m58_vs_direct & (1u << s)) != 0;
    st.gpu = texture->gpu_produced || texture->packed_depth_source != nullptr || image.is_reflection ||
             (image.source && image.source->generation != texture->generation);
    st.layout = uint32_t(image.layout);
    st.image = uint64_t(image.resource.image);
    st.memory = uint64_t(image.resource.memory);
  }
  // (vs_mask bits beyond the stage count: unknown stages - refuse)
  const uint32_t stage_mask = kShaderTextureCount >= 32 ? ~0u : ((1u << kShaderTextureCount) - 1u);
  const bool feature = nd_la_frame_ || nd_eo_frame_ || nd_la_oracle_frame_ || n5_l_frame_;
  const M1VsWhy why = (vs_mask & ~stage_mask) ? kM1Lookup : M1VsHazard(stages, vs_mask, sc, feature);
  add(kM1WhyBase + uint32_t(why));
  if (why == kM1Admit) add(kM1Would);
  if (!M1VsDecide(bits, why)) return false;  // (census only = today's refusal; host-tested in m1vs_test)
  add(kM1Admitted);
  return true;
}

namespace {
std::atomic<uint32_t> g_m58_ds_sent{0};
std::array<uint64_t, quest_gbar::kGdsCountN> g_m58_ds_last{};  // (report block only)
}  // namespace

namespace {
// Latched by GbarLatch (recorder thread); read by the site tags of any recording thread.
std::atomic<bool> g_m58_bar_sites{false};
std::atomic<uint32_t> g_m58_bar_sent{0};
uint32_t g_m58_bar_cvar_last = 0;
bool g_m58_bar_table_checked = false;
std::array<uint64_t, quest_gbar::kCCount> g_m58_bar_last{};  // (report block only)
}  // namespace

// One-shot: the next vkCmdPipelineBarrier of this thread belongs to `site` (census only; nothing when off).
inline void M58BarSite(quest_gbar::Site site) {
  if (g_m58_bar_sites.load(std::memory_order_relaxed)) [[unlikely]] quest_stereo::GbarSite(uint8_t(site));
}

// Compares quest_gbar::GbarToday with the renderer's real helpers once (the golden table of value 1's future
// rule): logs ok or every mismatch.
inline void M58BarTableCheck() {
  uint32_t bad = 0;
  std::string text;
  for (const uint32_t layout : quest_gbar::kGbarCheckLayouts) {
    for (const VkImageAspectFlags aspect : {VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT),
                                            VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT),
                                            VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)}) {
      const NativeImageLayoutSynchronization real = ImageLayoutSynchronization(VkImageLayout(layout), aspect);
      const quest_gbar::Sync want = quest_gbar::GbarToday(layout, uint32_t(aspect));
      if (uint32_t(real.access) != want.access || uint32_t(real.stages) != want.stages) {
        ++bad;
        text += fmt::format(" l{}a{}:{:#x}/{:#x}!={:#x}/{:#x}", layout, uint32_t(aspect), uint32_t(real.access),
                            uint32_t(real.stages), want.access, want.stages);
      }
    }
  }
#if REX_PLATFORM_ANDROID
  __android_log_print(ANDROID_LOG_WARN, "gta4-quest", "gbar: helper table check %s%s",
                      bad ? "MISMATCH" : "ok", text.c_str());
#else
  REXLOG_WARN("gbar: helper table check {}{}", bad ? "MISMATCH" : "ok", text);
#endif
}

// RecordNativeFrame, first thing: the frame's modes to the stereo layer (only on a change) and the loud lines.
inline void M58Latch() {
  const uint32_t bar_cvar = REXCVAR_GET(gta4_quest_bar_narrow);
  const bool bar_census = REXCVAR_GET(gta4_quest_bar_census);
  const uint32_t bar_mode = quest_gbar::GbarEffectiveMode(bar_cvar);
  const uint32_t bar_bits = bar_mode | (bar_census ? 0x100u : 0u);
  if (bar_cvar != g_m58_bar_cvar_last) [[unlikely]] {
    g_m58_bar_cvar_last = bar_cvar;
#if REX_PLATFORM_ANDROID
    if (bar_cvar == 2)
      __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                          "GBAR CEILING ARMED (gta4_quest_bar_narrow=2): VERTEX stage dropped from every "
                          "shader-read image barrier; vertex texture fetch is unsynchronised; picture may break; "
                          "diagnostic only");
    else if (bar_cvar == 1)
      __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                          "gbar: gta4_quest_bar_narrow=1 (exact narrowing) is NOT BUILT; running as 0 (today)");
    else
      __android_log_print(ANDROID_LOG_WARN, "gta4-quest", "gbar: gta4_quest_bar_narrow=0 (today)");
#else
    if (bar_cvar == 2)
      REXLOG_WARN("GBAR CEILING ARMED (gta4_quest_bar_narrow=2): VERTEX stage dropped from every shader-read image "
                  "barrier; vertex texture fetch is unsynchronised; picture may break; diagnostic only");
#endif
  }
  if (bar_bits != g_m58_bar_sent.load(std::memory_order_relaxed)) [[unlikely]] {
    g_m58_bar_sent.store(bar_bits, std::memory_order_relaxed);
    quest_stereo::SetGbarFlags(bar_bits);
    g_m58_bar_sites.store(bar_census, std::memory_order_relaxed);
    g_m58_win_reset[kM58WinBar].store(true, std::memory_order_relaxed);  // a fresh window
    if (bar_census && !g_m58_bar_table_checked) {
      g_m58_bar_table_checked = true;
      M58BarTableCheck();
    }
  }
  // item C
  const uint32_t m1vs_mode = REXCVAR_GET(gta4_quest_m1_vs_hazard) ? 1u : 0u;
  const uint32_t m1vs_bits = m1vs_mode | (REXCVAR_GET(gta4_quest_m1_vs_census) ? 0x100u : 0u);
  if (m1vs_bits != g_m58_m1vs_bits.load(std::memory_order_relaxed)) [[unlikely]] {
    g_m58_win_reset[kM58WinM1].store(true, std::memory_order_relaxed);  // a fresh window
    g_m58_m1vs_bits.store(m1vs_bits, std::memory_order_relaxed);
#if REX_PLATFORM_ANDROID
    __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                        "m1-vs: gta4_quest_m1_vs_hazard=%u census=%u (1 = level A, CPU VS textures only)", m1vs_mode,
                        (m1vs_bits & 0x100u) ? 1u : 0u);
#endif
  }
  // item B
  const uint32_t ds_mode = quest_gbar::GdsEffectiveMode(REXCVAR_GET(gta4_quest_ds_store_none));
  const bool ds_census = REXCVAR_GET(gta4_quest_ds_store_census);
  const uint32_t ds_bits = ds_mode | (ds_census ? 0x100u : 0u);
  if (ds_bits != g_m58_ds_sent.load(std::memory_order_relaxed)) [[unlikely]] {
    g_m58_win_reset[kM58WinDs].store(true, std::memory_order_relaxed);  // a fresh window
    g_m58_ds_sent.store(ds_bits, std::memory_order_relaxed);
    quest_stereo::SetGdsFlags(ds_bits);
#if REX_PLATFORM_ANDROID
    __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                        "gds: gta4_quest_ds_store_none=%u census=%u (1 = stage R, right-eye replays; NONE only for "
                        "aspects proven unwritten)",
                        ds_mode, ds_census ? 1u : 0u);
#endif
  }
  // the windows' frame counts (armed items only)
  if (bar_bits) [[unlikely]] g_m58_win_frames[kM58WinBar].fetch_add(1, std::memory_order_relaxed);
  if (m1vs_bits) [[unlikely]] g_m58_win_frames[kM58WinM1].fetch_add(1, std::memory_order_relaxed);
  if (ds_bits) [[unlikely]] g_m58_win_frames[kM58WinDs].fetch_add(1, std::memory_order_relaxed);
}

// The report block's view of one window: false (print nothing) when the window was reset by a mode change since the
// last report (a fresh baseline is taken by the caller) or holds no frame; else the window's frames.
inline bool M58Window(uint32_t w, uint32_t& frames) {
  if (g_m58_win_reset[w].exchange(false, std::memory_order_relaxed)) {
    g_m58_win_frames[w].store(0, std::memory_order_relaxed);
    frames = 0;
    return false;
  }
  frames = g_m58_win_frames[w].exchange(0, std::memory_order_relaxed);
  return frames != 0;
}
inline void M58Log(const std::string& line, bool loud = false) {
#if REX_PLATFORM_ANDROID
  __android_log_print(loud ? ANDROID_LOG_ERROR : ANDROID_LOG_WARN, "gta4-quest", "%s", line.c_str());
#else
  (void)loud;
  REXLOG_WARN("{}", line);
#endif
}

// The 120-frame report block (render worker): one line per armed census, per FULL window (the window after a mode
// change is dropped; win= is the window's frame count, every rate is per frame of it). frames: unused (the windows
// count their own frames).
inline void M58LogLines(uint32_t frames) {
  (void)frames;
  if (const uint32_t bar = g_m58_bar_sent.load(std::memory_order_relaxed)) {  // item A: census and / or ceiling
    std::array<uint64_t, quest_gbar::kCCount> now{};
    quest_stereo::GbarTotals(now.data());
    uint32_t n = 0;
    const bool full = M58Window(kM58WinBar, n);
    std::array<double, quest_gbar::kCCount> d{};
    for (uint32_t i = 0; i < quest_gbar::kCCount; ++i) d[i] = n ? double(now[i] - g_m58_bar_last[i]) / n : 0.0;
    g_m58_bar_last = now;
    if ((bar & 0xFFu) == 2u)  // the ceiling: loud on every report while armed, census or not
      M58Log(fmt::format("GBAR CEILING ARMED (gta4_quest_bar_narrow=2, DIAGNOSTIC - vertex texture fetch "
                         "unsynchronised, picture may break; never a default) ceil_calls={:.1f} ceil_img={:.1f} win={}",
                         d[quest_gbar::kCCeilCalls], d[quest_gbar::kCCeilImg], n),
             true);
    if (full && (bar & 0x100u)) {
      std::string sites, kept;
      for (uint32_t s = 1; s < quest_gbar::kSiteCount; ++s)
        sites += fmt::format(" {}={:.1f}", quest_gbar::kSiteNames[s], d[quest_gbar::kCSiteBase + s]);
      for (uint32_t w = 1; w < quest_gbar::kCeilWhyCount; ++w)
        kept += fmt::format(" k_{}={:.1f}", quest_gbar::kCeilWhyNames[w], d[quest_gbar::kCKeptWhyBase + w]);
      M58Log(fmt::format(
          "gbar/frame: mode={} win={} calls={:.1f} img={:.1f} to_sr={:.1f} to_sr_vtx={:.1f} ceil_would_calls={:.1f} "
          "ceil_would_img={:.1f} ceil_calls={:.1f} ceil_img={:.1f} ceil_kept={:.1f}{} twin={:.1f} |{} other={:.1f}",
          bar & 0xFFu, n, d[quest_gbar::kCCalls], d[quest_gbar::kCImg], d[quest_gbar::kCToSr], d[quest_gbar::kCToSrVtx],
          d[quest_gbar::kCCeilWouldCalls], d[quest_gbar::kCCeilWouldImg], d[quest_gbar::kCCeilCalls],
          d[quest_gbar::kCCeilImg], d[quest_gbar::kCCeilKept], kept, d[quest_gbar::kCTwinCalls], sites,
          d[quest_gbar::kCSiteBase + uint32_t(quest_gbar::kSiteOther)]));
    }
  }
  if (const uint32_t m1vs = g_m58_m1vs_bits.load(std::memory_order_relaxed)) {  // item C
    std::array<uint64_t, quest_gbar::kM1CountN> now{};
    for (uint32_t i = 0; i < quest_gbar::kM1CountN; ++i) now[i] = g_m58_m1vs_counts[i].load(std::memory_order_relaxed);
    uint32_t n = 0;
    const bool full = M58Window(kM58WinM1, n);
    std::array<double, quest_gbar::kM1CountN> d{};
    for (uint32_t i = 0; i < quest_gbar::kM1CountN; ++i) d[i] = n ? double(now[i] - g_m58_m1vs_last[i]) / n : 0.0;
    g_m58_m1vs_last = now;
    if (full) {
      std::string why;
      for (uint32_t w = 1; w < quest_gbar::kM1WhyCount; ++w)
        why += fmt::format(" r_{}={:.2f}", quest_gbar::kM1WhyNames[w], d[quest_gbar::kM1WhyBase + w]);
      M58Log(fmt::format("m1-vs/frame: mode={} win={} seen={:.2f} would={:.2f} admit={:.2f} reused={:.2f} "
                         "noreuse={:.2f} violation={:.2f}{}",
                         m1vs & 0xFFu, n, d[quest_gbar::kM1Seen], d[quest_gbar::kM1Would], d[quest_gbar::kM1Admitted],
                         d[quest_gbar::kM1Reused], d[quest_gbar::kM1NoReuse], d[quest_gbar::kM1Violation], why));
    }
  }
  if (const uint32_t ds = g_m58_ds_sent.load(std::memory_order_relaxed)) {  // item B: census or mode on
    std::array<uint64_t, quest_gbar::kGdsCountN> now{};
    quest_stereo::GdsTotals(now.data());
    uint32_t n = 0;
    const bool full = M58Window(kM58WinDs, n);
    std::array<double, quest_gbar::kGdsCountN> d{};
    for (uint32_t i = 0; i < quest_gbar::kGdsCountN; ++i) d[i] = n ? double(now[i] - g_m58_ds_last[i]) / n : 0.0;
    g_m58_ds_last = now;
    if (full) {
      std::string why[2];
      for (int a = 0; a < 2; ++a)
        for (uint32_t w = 1; w < quest_gbar::kGdsWhyCount; ++w)
          why[a] += fmt::format(" {}={:.1f}", quest_gbar::kGdsWhyNames[w],
                                d[(a ? quest_gbar::kGdsWhyS : quest_gbar::kGdsWhyD) + w]);
      M58Log(fmt::format(
          "ds-none/frame: mode={} win={} scopes={:.1f} scopes_ds={:.1f} elig_d={:.1f} elig_s={:.1f} taken_r_d={:.1f} "
          "taken_r_s={:.1f} ops={:.1f} | d:{} | s:{}",
          ds & 0xFFu, n, d[quest_gbar::kGdsScopes], d[quest_gbar::kGdsScopesDs], d[quest_gbar::kGdsEligD],
          d[quest_gbar::kGdsEligS], d[quest_gbar::kGdsTakenD], d[quest_gbar::kGdsTakenS], d[quest_gbar::kGdsWalkOps],
          why[0], why[1]));
    }
  }
}
