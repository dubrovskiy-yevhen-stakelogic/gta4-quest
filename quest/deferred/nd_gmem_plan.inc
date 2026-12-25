// R9 renderer side. Part of quest/deferred, included by graphics_system.cpp after nd_gmem_probe.inc
// (member definitions of Gta4NativeGraphicsSystem inside rex::graphics::gta4_native). The pure part is
// nd_gmem_plan_logic.h (host tests tests/nd_gmem_plan_tests.cpp); the RP2 conversion, the tape ops
// (BeginRenderPass2 / NextSubpass2 / EndRenderPass2, right eye with the eye windows and the left
// scope's rate attachment), the pipeline twins and the O-GM oracle core live in the stereo layer
// (quest/stereo/stereo_tape.cpp ndrp2), which records and replays every eye scope already: R9 converts
// the P-H scopes BELOW the renderer, so the renderer's draws, claims, resolve swaps and layout tracker
// are untouched (finalLayout = the scope's attachment layout; the stereo layer checks it against the
// renderer's next barrier / scope on the image: nd-gm91/frame final_ok / final_bad).
//
// Cvars (hot reload, all 0 by default: no hook does more than two cvar reads per frame, and the
// stereo layer's hooks one relaxed load each; the pipeline twins exist only with the LAUNCH cvar
// gta4_quest_nd_gmem_flags 0x20 (one subpass) / 0x40 (two subpasses)):
//   gta4_quest_nd_gmem           bit mask: 0x1 the P-H scopes (1 x RGBA16F + D32S8, store STORE,
//                                eye scopes) as one-subpass RP2 instances, the same draws (S0 only);
//                                0x2 two subpasses (the draws in 0, an empty 1 reached by the tape op
//                                NextSubpass2 - R9a's F slot; needs flag 0x40); 0x100 dry (counts what
//                                would convert, the GPU path stays the old one).
//   gta4_quest_nd_gmem_oracle N  O-GM every N-th recorded frame (0 off): the item-th P-H scope of both
//                                eyes recorded again into scratch twins (B) and compared bit for bit
//                                with the visible one (A); mode R when 0x1 is on (A = RP2), mode S
//                                otherwise (A = dynamic). Needs flag 0x20 (0x40 for 0x2).
//   gta4_quest_nd_gmem_oracle_alt k  B: 0 cross (the other encoding; must be exact), 1 identity
//                                (same encoding; harness control, exact), negative controls that must
//                                differ: 2 skip-last (B without the last draw), 3 seed-zero (B's
//                                scratch cleared, not seeded), 4 no-fsr (B 1x1; vacuous unless A was
//                                foveated: VRS 4), 5 no-window (B over the whole image; vacuous on
//                                whole-eye frames), 6 clear-load (B's colour CLEAR 1,0,1,1).
//   gta4_quest_nd_gmem_oracle_item i  the ordinal of the sampled P-H scope in its frame (0 = H1).
// Bookkeeping hash (H1, CPU): while any of the cvars is non-zero, every ClaimSurfaceContent /
// ExecuteResolveSwap / RecordResolveClears is hashed per frame (NdGmBook: SHAPE without serials, FULL
// with serial deltas); the window logs the most frequent shapes (r9_report.py r91 compares the arms of
// the A/B: R9 must not change them).
//
// Logcat GTA4ND every 150 frames while on (and once when switched off):
//   nd-gm91/frame: n=.. bits=0x.. cvar=0x.. dev=0x.. per frame eligible= scopes= right= foveated=
//     windowed= split_twin= split_barrier= twin_binds= next_subpass= final_ok= final_bad= dry=
//     stale_live= (converted with the untwinned pre-scope pipeline left bound)
//     totals twins= twin_failed= twin_skipped= passes= framebuffers= refuse=[reason:n,..]
//   nd-gm91/book: n=.. events=<per frame> shapes=<distinct> top=[shape:frames,..] full_distinct=..
//   nd-gm91/oracle: samples= exact= diff= control_ok= control_failed= vacuous= invalid= lost=
//     skipped= (window); per sample and eye the stereo layer's line
//   nd-gm-oracle n= f= item= eye=L|R mode=R|S alt= a=rp2|dyn b=rp2|dyn sub= vrs= fov= win= draws=
//     px= win_diff= full_diff= diff_color= diff_depth= diff_stencil= first= bbox= verdict=
//   (and nd-gm-oracle-skip ... reason=.., nd-rp2: ... creation lines)
//
// HOOKS (graphics_system.cpp): RecordNativeFrame NdG91FrameStart after NdGmFrameStart, NdG91EndFrame
// after NdGmEndFrame; ClaimSurfaceContent / ExecuteResolveSwap / RecordResolveClears NdG91Book (one
// bool test each while off).

#include "deferred/nd_gmem_plan_logic.h"

REXCVAR_DEFINE_UINT32(gta4_quest_nd_gmem, 0, "GTA IV/Graphics/Native Renderer",
                      "R9 GMEM topology (stereo layer ndrp2), bit "
                      "mask: 1 P-H scopes (RGBA16F + D32S8 eye scopes) as one-subpass VkRenderPass2 "
                      "instances with the same draws (needs gta4_quest_nd_gmem_flags 0x20 at launch), 2 "
                      "two subpasses (empty second, NextSubpass2; flag 0x40), 0x100 dry (counters only). "
                      "0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_gmem_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "R9 O-GM oracle: every N-th recorded frame the P-H scope "
                      "gta4_quest_nd_gmem_oracle_item of both eyes is recorded again into scratch twins "
                      "with the other encoding (RP2 / dynamic rendering) and compared bit for bit; "
                      "logcat GTA4ND nd-gm-oracle. Needs gta4_quest_nd_gmem_flags 0x20. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_gmem_oracle_alt, 0, "GTA IV/Graphics/Native Renderer",
                      "R9 O-GM: 0 cross (other encoding, must be exact), 1 identity (control, "
                      "exact), negative controls (must differ): 2 skip-last, 3 seed-zero, 4 no-fsr (VRS "
                      "4), 5 no-window, 6 clear-load")
    .range(0, 6)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_gmem_oracle_item, 0, "GTA IV/Graphics/Native Renderer",
                      "R9 O-GM: ordinal of the sampled P-H scope in its frame (0 = H1)")
    .range(0, 64)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint32_t kNdG91LogFrames = 150;
inline uint64_t NdG91Key(const SurfaceDescriptor& d) {
  return (uint64_t(d.handle) << 32) | uint64_t(d.address);
}
}  // namespace

struct Gta4NativeGraphicsSystem::NdG91State {
  bool active = false;
  bool warned_flags = false;
  uint32_t cvar = 0, bits = 0, oracle_counter = 0;
  NdGmBook book;  // events since the last frame end
  // window
  uint32_t frames = 0;
  uint64_t events = 0;
  std::map<uint64_t, uint32_t> shapes;
  std::set<uint64_t> fulls;
  std::array<uint32_t, kNdRp2CountSlots> rp2_start{};
  std::array<uint32_t, 16> go_start{};
};

void Gta4NativeGraphicsSystem::NdG91Book(uint32_t kind, uint64_t key, uint32_t arg, uint32_t aspects,
                                         uint64_t serial) {
  if (!nd_g91_) return;
  NdGmBookEvent e;
  e.kind = kind;
  e.key = key;
  e.arg = arg;
  e.aspects = aspects;
  e.serial = serial;
  nd_g91_->book.Add(e);
}

// RecordNativeFrame, after NdGmFrameStart (the stereo layer's BeginFrame has run: the bits reach the
// frame's first scope).
void Gta4NativeGraphicsSystem::NdG91FrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame) {
  (void)command_buffer;
  (void)submitted_frame;
  const uint32_t cvar = REXCVAR_GET(gta4_quest_nd_gmem);
  const uint32_t period = REXCVAR_GET(gta4_quest_nd_gmem_oracle);
  const bool on = cvar || period;
  if (!on && !nd_g91_) return;
  if (!nd_g91_) nd_g91_ = std::make_shared<NdG91State>();
  NdG91State& s = *nd_g91_;
  const uint32_t dev = ::quest_nd::GmemDeviceFlags();
  if (!on) {
    if (s.active) {
      NdG91Log();
      NdLog("nd-gm91 off");
      s.active = false;
    }
    nd_g91_book_ = false;
#if REX_PLATFORM_ANDROID
    quest_stereo::NdSetGmem(0, -1, 0);
#endif
    return;
  }
  const uint32_t bits = NdG91FrameBits(cvar, dev);
  const uint32_t alt = std::min<uint32_t>(REXCVAR_GET(gta4_quest_nd_gmem_oracle_alt), kNdGoAltCount - 1);
  const bool twins = (dev & (kNdG91FlagTwins | kNdG91FlagTwins2)) != 0;
  if (!s.active) {
    s.active = true;
    s.book.Reset();
    s.frames = 0;
#if REX_PLATFORM_ANDROID
    quest_stereo::NdGmemRp2Counts(s.rp2_start.data());
    quest_stereo::NdGmemOracleCounts(s.go_start.data());
#endif
    NdLog(fmt::format("nd-gm91 on cvar=0x{:X} bits=0x{:X} dev=0x{:X} oracle={} alt={} item={}", cvar, bits,
                      dev, period, NdGoAltName(alt), REXCVAR_GET(gta4_quest_nd_gmem_oracle_item)));
  }
  if ((cvar & ~bits & (kNdG91Ph | kNdG91TwoSub)) || (period && !twins)) {
    if (!s.warned_flags) {
      s.warned_flags = true;
      NdLog(fmt::format("nd-gm91: cvar 0x{:X} / oracle {} need gta4_quest_nd_gmem_flags 0x20 (0x40 for two "
                        "subpasses) at launch; in force 0x{:X} - not converted / no samples",
                        cvar, period, dev));
    }
  }
  int32_t item = -1;
  if (period && twins && ++s.oracle_counter % period == 0)
    item = int32_t(REXCVAR_GET(gta4_quest_nd_gmem_oracle_item));
  s.cvar = cvar;
  s.bits = bits;
  nd_g91_book_ = true;
#if REX_PLATFORM_ANDROID
  quest_stereo::NdSetGmem(bits, item, alt);
#endif
}

// RecordNativeFrame, after NdGmEndFrame: the frame's bookkeeping hash closes; the window is logged.
void Gta4NativeGraphicsSystem::NdG91EndFrame() {
  if (!nd_g91_ || !nd_g91_->active) return;
  NdG91State& s = *nd_g91_;
  ++s.frames;
  s.events += s.book.events;
  ++s.shapes[s.book.shape];
  if (s.fulls.size() < 4096) s.fulls.insert(s.book.full);
  s.book.Reset();
  if (s.frames >= kNdG91LogFrames) NdG91Log();
}

void Gta4NativeGraphicsSystem::NdG91Log() {
  NdG91State& s = *nd_g91_;
  const uint32_t n = std::max<uint32_t>(s.frames, 1);
  std::array<uint32_t, kNdRp2CountSlots> now{};
  std::array<uint32_t, 16> go{};
#if REX_PLATFORM_ANDROID
  quest_stereo::NdGmemRp2Counts(now.data());
  quest_stereo::NdGmemOracleCounts(go.data());
#endif
  const auto d = [&](uint32_t i) { return now[i] - s.rp2_start[i]; };
  const auto per = [&](uint32_t i) { return double(d(i)) / double(n); };
  std::string refuse;
  for (uint32_t r = 1; r < kNdRp2RefCount; ++r)
    if (d(NdRp2RefuseSlot(r)))
      refuse += fmt::format("{}{}:{}", refuse.empty() ? "" : ",", NdRp2RefuseName(r), d(NdRp2RefuseSlot(r)));
  NdLog(fmt::format(
      "nd-gm91/frame: n={} bits=0x{:X} cvar=0x{:X} dev=0x{:X} per frame eligible={:.2f} scopes={:.2f} "
      "right={:.2f} foveated={:.2f} windowed={:.2f} split_twin={:.2f} split_barrier={:.2f} "
      "twin_binds={:.1f} next_subpass={:.2f} final_ok={:.2f} final_bad={} dry={:.2f} stale_live={:.2f} "
      "totals twins={} "
      "twin_failed={} twin_skipped={} passes={} framebuffers={} refuse=[{}]",
      s.frames, s.bits, s.cvar, ::quest_nd::GmemDeviceFlags(), per(kNdRp2CEligible), per(kNdRp2CScopes),
      per(kNdRp2CRight), per(kNdRp2CFoveated), per(kNdRp2CWindowed), per(kNdRp2CSplitTwin),
      per(kNdRp2CSplitBarrier), per(kNdRp2CTwinBinds), per(kNdRp2CNextSubpass), per(kNdRp2CFinalOk),
      d(kNdRp2CFinalBad), per(kNdRp2CDry), per(kNdRp2CStaleLive), now[kNdRp2CTwins], now[kNdRp2CTwinFailed],
      now[kNdRp2CTwinSkipped], now[kNdRp2CPasses], now[kNdRp2CFramebuffers], refuse));
  std::vector<std::pair<uint32_t, uint64_t>> top;
  for (const auto& [shape, frames] : s.shapes) top.emplace_back(frames, shape);
  std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  std::string tops;
  for (size_t i = 0; i < top.size() && i < 4; ++i)
    tops += fmt::format("{}{:016X}:{}", i ? "," : "", top[i].second, top[i].first);
  NdLog(fmt::format("nd-gm91/book: n={} events={:.1f} shapes={} top=[{}] full_distinct={}", s.frames,
                    double(s.events) / double(n), s.shapes.size(), tops, s.fulls.size()));
  const auto g = [&](uint32_t i) { return go[i] - s.go_start[i]; };
  if (REXCVAR_GET(gta4_quest_nd_gmem_oracle) || g(0) || g(8))
    NdLog(fmt::format("nd-gm91/oracle: samples={} exact={} diff={} control_ok={} control_failed={} "
                      "vacuous={} invalid={} lost={} skipped={} alt={}",
                      g(0), g(1), g(2), g(3), g(4), g(5), g(6), g(7), g(8),
                      NdGoAltName(std::min<uint32_t>(REXCVAR_GET(gta4_quest_nd_gmem_oracle_alt),
                                                     kNdGoAltCount - 1))));
  s.rp2_start = now;
  s.go_start = go;
  s.frames = 0;
  s.events = 0;
  s.shapes.clear();
  s.fulls.clear();
}
