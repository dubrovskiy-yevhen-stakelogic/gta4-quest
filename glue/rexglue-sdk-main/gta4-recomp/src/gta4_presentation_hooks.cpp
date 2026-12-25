#include "gta4_presentation_options.h"
#include "gta4_presentation_policy.h"
#include "gta4_gpu_pass_context.h"
#include "input/context_touch_controls.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <mutex>
#include <optional>
#include <span>

#include <rex/diagnostics/policy.h>
#include <rex/logging.h>
#include <rex/runtime.h>

#include "gta4_init.h"

#if defined(__ANDROID__)
#include <android/log.h>

#include <rex/cvar.h>

#include "title/nd_bloom_guest.h"  // Bloom off mode 3 (quest/title: title-side, not the renderer TU)
#include "title/nd_lum_decim.h"   // Lum-decim (gta4_quest_lum_every; also read by gta4_native_hooks.cpp)
#include "title/nd_lum_native.h"  // Lum native (gta4_quest_lum_native; also gta4_native_hooks.cpp)

// Lum native (quest/title/nd_lum_native.h). Title-side cvar (libmain), latched with gta4_quest_bloom_off every 8
// post-fx frames; only in bloom off mode 3. 0 = off (nothing sent).
REXCVAR_DEFINE_UINT32(gta4_quest_lum_native, 0, "GTA IV/Graphics/Native Renderer",
                      "Native luminance pyramid (849 -> 5x5 in 2 render scopes instead of 6 guest passes + 2 "
                      "resolves; only with gta4_quest_bloom_off 3). 0 off; 1 replace (+ O-LUM recheck every 64th); "
                      "2 oracle only (the game's chain, native into a scratch, compared); 3 ceiling (chain removed, "
                      "nothing replaces it: exposure frozen, measurement only)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// Lum-decim (quest/title/nd_lum_decim.h). Title-side cvars (libmain): read at the bloom-off cvar's 8-frame
// countdown below. 1 = every frame (nothing written, no line). Look class: the default is 3.
REXCVAR_DEFINE_UINT32(gta4_quest_lum_every, 3, "GTA IV/Graphics/Native Renderer",
                      "Luminance / exposure chain (T2, the brightness pyramid, the adaptation pass) every N-th post-fx "
                      "frame (only with gta4_quest_bloom_off 3). 1 = every frame (the game). Exposure lags up to "
                      "2N - 2 frames. Default 3")
    .range(1, 8)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_lum_comp, 1, "GTA IV/Graphics/Native Renderer",
                      "With gta4_quest_lum_every > 1: 1 = the real frame's ElapsedTime covers the skipped frames "
                      "(the adaptation lerp's rate, exact for a constant scene luminance); 0 = hold (adapts N x "
                      "slower). No effect at lum_every 1")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
#endif

namespace {
namespace policy = gta4::presentation::policy;
constexpr uint32_t kActive = 0x831D5335;
constexpr uint32_t kCurrentScreen = 0x831D5340;
constexpr uint32_t kScreenCount = 0x831D5344;
constexpr uint32_t kIntroPending = 0x831D5348;
constexpr uint32_t kDefinitions = 0x831D5498;
constexpr uint32_t kEpisode = 0x82B39504;  // retail GET_CURRENT_EPISODE, sub_825D4CC8
constexpr uint32_t kEffectLinkOffset = 108;
constexpr uint32_t kCompositeTechniqueOffset = 732;
thread_local bool cold_parser_scope = false;
std::atomic<bool> observe_startup{false};
std::atomic<uint32_t> startup_events{0};
std::atomic<uint32_t> composite_events{0};
std::atomic<uint32_t> composite_changes{0};
struct CompositeTraceKey {
  uint32_t episode, requested, selected;
  bool disabled, eligible, motion_blur;
  bool operator==(const CompositeTraceKey&) const = default;
};
thread_local std::optional<CompositeTraceKey> last_composite;
gta4::temporal_boundary::Registry temporal_boundaries;
std::mutex temporal_boundary_mutex;

bool Diagnostics() noexcept {
  return gta4::presentation::TraceEnabled() &&
         rex::diagnostics::IsEnabled(rex::diagnostics::Category::kLogging);
}

bool GuestSpan(uint8_t* base, uint32_t address, std::size_t size, bool writable = false) {
  if (!base || !address || !size || size > std::numeric_limits<uint32_t>::max())
    return false;
  const uint64_t last = uint64_t{address} + size - 1;
  if (last > std::numeric_limits<uint32_t>::max())
    return false;
  auto* kernel = REX_KERNEL_STATE();
  auto* memory = kernel ? kernel->memory() : nullptr;
  auto* heap = memory ? memory->LookupHeap(address) : nullptr;
  if (!heap || heap != memory->LookupHeap(static_cast<uint32_t>(last)))
    return false;
  const auto access = heap->QueryRangeAccess(address, static_cast<uint32_t>(last));
  using rex::memory::PageAccess;
  return access == PageAccess::kReadWrite || access == PageAccess::kExecuteReadWrite ||
         (!writable && (access == PageAccess::kReadOnly || access == PageAccess::kExecuteReadOnly));
}

std::optional<uint32_t> BoundaryWord(uint8_t* base,uint32_t object,uint32_t offset=0) {
  const uint64_t address=uint64_t(object)+offset;
  if(!object||address>UINT32_MAX||!GuestSpan(base,uint32_t(address),sizeof(uint32_t)))return {};
  return REX_LOAD_U32(uint32_t(address));
}
std::pair<uint32_t,uint64_t> BoundaryFrame(uint8_t* base) {
  const auto device=BoundaryWord(base,0x831C22A4);
  const auto submitted=device?BoundaryWord(base,*device,16544):std::nullopt;
  return device&&submitted?std::pair{*device,uint64_t(*submitted)+1}:std::pair<uint32_t,uint64_t>{};
}

void TraceStartup(uint8_t* base, const char* point, uint32_t caller) {
  if (!Diagnostics() || !observe_startup.load(std::memory_order_relaxed) ||
      !GuestSpan(base, kActive, kIntroPending - kActive + 1))
    return;
  const uint32_t event = startup_events.fetch_add(1, std::memory_order_relaxed);
  if (event >= 64)
    return;
  const uint32_t index = REX_LOAD_U32(kCurrentScreen);
  uint32_t marker = std::numeric_limits<uint32_t>::max();
  if (index < policy::kMaxScreens &&
      GuestSpan(base, kDefinitions + index * policy::kScreenStride, 16))
    marker = REX_LOAD_U32(kDefinitions + index * policy::kScreenStride + policy::kMarkerOffset);
  REXLOG_INFO(
      "gta4-presentation: event={} point={} caller={:08X} skip={} active={} "
      "intro-pending={} screen={} marker={} count={}",
      event, point, caller, gta4::presentation::SkipIntroAtLaunch(), REX_LOAD_U8(kActive),
      REX_LOAD_U8(kIntroPending), index, marker, REX_LOAD_U32(kScreenCount));
}

class ParserScope final {
 public:
  explicit ParserScope(bool enabled) : previous_(cold_parser_scope) { cold_parser_scope = enabled; }
  ~ParserScope() { cold_parser_scope = previous_; }
  ParserScope(const ParserScope&) = delete;
  ParserScope& operator=(const ParserScope&) = delete;

 private:
  bool previous_;
};

#if defined(__ANDROID__)
// Bloom off mode 3 (gta4_quest_bloom_off 3; design notes, design notes "Bloom
// blur skip"; logic quest/title/nd_bloom_guest.h). The post-fx routine sub_822CFC00 runs with the timecycle
// BloomIntensity 0, so the game takes its own no-bloom branch and never issues blur passes 6 / 7. The cvar lives in
// the renderer plugin (quest/deferred/nd_bloom_off.inc): read through the registry every kQueryEvery-th frame (the
// T-hold title latch's pattern, gta4_native_hooks.cpp). Any other
// value: the original routine and the original sub_822CF300 path (one thread_local test there).
struct BloomGuestState {
  uint32_t mode = 0, countdown = 0, index = 0;
  float threshold = 0.0f, intensity = 0.0f;
  quest_bloom_guest::Counters c;
  // Lum-decim (nd_lum_decim.h): N and the rate mode, latched with mode at the same countdown.
  uint32_t lum_every = 1, lum_comp = 1;
  quest_lum_decim::State lum;
  // Lum native (quest/title/nd_lum_native.h): gta4_quest_lum_native, latched at the same countdown.
  quest_lum_native::State lumn;
};
thread_local BloomGuestState t_bloom_guest_state;  // the render thread (sub_822D1710 -> sub_822CFC00)
thread_local quest_bloom_guest::Frame* t_bloom_guest_frame = nullptr;  // set only during a mode-3 routine call

void BloomGuestFlush(BloomGuestState& s, const char* why) {
  if (!s.c.frames) return;
  const std::string line = quest_bloom_guest::Line(s.c, s.threshold, s.intensity, s.index, why);
  __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
  s.c = {};
}

// ---- lum-decim (quest/title/nd_lum_decim.h) ----------------------------------------------------
// Every function below runs only while gta4_quest_lum_every > 1 (s.lum_every); at 1 nothing here is reached.
void LumFlush(BloomGuestState& s, uint32_t every, const char* why) {
  if (!s.lum.c.frames) return;
  const std::string line = quest_lum_decim::Line(s.lum.c, every, s.lum_comp, s.lum.index, why);
  __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
  s.lum.c = {};
}

// The D3D texture of a grcRenderTarget (grcTexture vtable+60, as sub_822D1710's hook derives the half scene).
uint32_t LumTexture(PPCContext& ctx, uint8_t* base, uint32_t target) {
  if (!target || !GuestSpan(base, target, sizeof(uint32_t))) return 0;
  const uint32_t vtable = REX_LOAD_U32(target);
  if (!vtable || !GuestSpan(base, vtable + quest_lum_decim::kTextureAccessorSlot, sizeof(uint32_t))) return 0;
  const uint32_t accessor = REX_LOAD_U32(vtable + quest_lum_decim::kTextureAccessorSlot);
  if (!accessor) return 0;
  const PPCContext saved = ctx;
  ctx.r3.u64 = target;
  REX_CALL_INDIRECT_FUNC(accessor);
  const uint32_t texture = ctx.r3.u32;
  ctx = saved;
  return texture;
}

// One post-fx call's lum-decim part (LumBegin before the routine, LumEnd after it).
struct LumCall {
  quest_lum_decim::Kind kind = quest_lum_decim::Kind::kReal;
  quest_lum_decim::Frame frame;  // published as quest_lum_decim::t_frame on a skip frame
  bool tex_fail = false;
  int comp = 0;                  // 0 none, 1 rec[372] written, 2 refused
  uint32_t rate_slot = 0, rate_before = 0, rate_written = 0;
};

void LumBegin(PPCContext& ctx, uint8_t* base, BloomGuestState& s, quest_bloom_guest::Action action, bool index_ok,
              uint32_t index, LumCall& call) {
  namespace ld = quest_lum_decim;
  ld::State& L = s.lum;
  const uint32_t postfx = ctx.r3.u32;
  const uint64_t rec64 = uint64_t(postfx) + uint64_t(index) * quest_bloom_guest::kRecordStride;
  const bool spans_ok = index_ok && postfx && index <= quest_bloom_guest::kMaxRecordIndex &&
                        rec64 + ld::kRecSpanBegin + ld::kRecSpanSize <= UINT32_MAX &&
                        GuestSpan(base, postfx, ld::kPostFxSpan, true) &&
                        GuestSpan(base, uint32_t(rec64 + ld::kRecSpanBegin), ld::kRecSpanSize, true) &&
                        GuestSpan(base, ld::kAdaptScaleAddress, sizeof(uint32_t));
  ld::In in;
  ld::Advance(L, in, s.lum_every);
  in.bloom_ok = ld::BloomAllows(action);
  in.spans_ok = spans_ok;
  float elapsed = 0.0f, adapt_time = 0.0f;
  if (spans_ok) {
    in.countdown = int32_t(REX_LOAD_U32(postfx + ld::kCutCountdown));
    in.index_changed = ld::IndexStep(L, index);  // (the render index alternates 0 / 1; see IndexStep)
    call.rate_slot = uint32_t(rec64 + ld::kElapsedOffset);
    elapsed = quest_bloom_guest::FloatOf(REX_LOAD_U32(call.rate_slot));
    // AdaptTime exactly as the routine forms it: lfs f13,156(r29) ; lfs f0,C ; fmuls f0,f13,f0
    adapt_time = float(quest_bloom_guest::FloatOf(REX_LOAD_U32(uint32_t(rec64 + ld::kAdaptDelayOffset))) *
                       quest_bloom_guest::FloatOf(REX_LOAD_U32(ld::kAdaptScaleAddress)));
  }
  call.kind = ld::Decide(in);
  if (call.kind == ld::Kind::kSkip) {
    for (uint32_t i = 0; i < 3; ++i) {
      call.frame.drop_tex[i] = LumTexture(ctx, base, REX_LOAD_U32(postfx + ld::kResolveTargets[i]));
      if (!call.frame.drop_tex[i]) call.tex_fail = true;  // that resolve simply runs (its target is read by nothing)
    }
    call.frame.saved632 = REX_LOAD_U32(postfx + ld::kAdaptCpuCopy);
    L.keep = ld::SkipKeep(L.keep, elapsed, adapt_time);
    return;
  }
  // A real frame (or a guard / refusal: the routine runs whole). The cut countdown's frame adapts instantly.
  if (spans_ok && s.lum_comp && call.kind != ld::Kind::kGuardCut) {
    const ld::Comp c = ld::Compensate(L.keep, elapsed, adapt_time);
    if (c.write) {
      call.comp = 1;
      call.rate_before = REX_LOAD_U32(call.rate_slot);
      call.rate_written = std::bit_cast<uint32_t>(c.elapsed);
      REX_STORE_U32(call.rate_slot, call.rate_written);
    } else if (c.refused) {
      call.comp = 2;
    }
  }
  L.keep = 1.0;
}

void LumEnd(uint8_t* base, BloomGuestState& s, LumCall& call) {
  bool rate_restore_lost = false;
  if (call.comp == 1) {
    if (quest_bloom_guest::RestoreAllowed(REX_LOAD_U32(call.rate_slot), call.rate_written))
      REX_STORE_U32(call.rate_slot, call.rate_before);
    else
      rate_restore_lost = true;  // a writer (the timer copy) replaced it during the call: its value stays
  }
  quest_lum_decim::Account(s.lum.c, call.kind, call.kind == quest_lum_decim::Kind::kSkip ? &call.frame : nullptr,
                           call.tex_fail, call.comp, rate_restore_lost);
  if (s.lum.c.frames >= quest_lum_decim::kLineFrames) LumFlush(s, s.lum_every, "window");
}

// The sub_822CF300 hook on a skip frame's pass 4: the routine already toggled +72 to r4 and wrote +632; put both back.
void LumKeepAdaptation(PPCContext& ctx, uint8_t* base, quest_lum_decim::Frame& f) {
  namespace ld = quest_lum_decim;
  const uint32_t postfx = ctx.r3.u32;
  const uint32_t prev = postfx ? ld::PrevAdapt(ctx.r4.u32, REX_LOAD_U32(postfx + ld::kAdaptA),
                                               REX_LOAD_U32(postfx + ld::kAdaptB))
                               : 0;
  if (!prev) {
    ++f.restore72_fail;  // +72 stays on the new (unwritten) target: the composite reads it (validator: must be 0)
    return;
  }
  REX_STORE_U32(postfx + ld::kAdaptCurrent, prev);
  REX_STORE_U32(postfx + ld::kAdaptCpuCopy, f.saved632);
  ++f.restore72;
}

// A post-fx frame while N > 1 but bloom off is not 3: the original routine, counted.
void LumRefusedBloom(BloomGuestState& s) {
  quest_lum_decim::Account(s.lum.c, quest_lum_decim::Kind::kRefuseBloom, nullptr, false, 0, false);
  quest_lum_decim::Restart(s.lum);
  if (s.lum.c.frames >= quest_lum_decim::kLineFrames) LumFlush(s, s.lum_every, "window");
}

// ---- lum native (quest/title/nd_lum_native.h) ------------------------------------------------------
// Reached only while gta4_quest_lum_native != 0 (s.lumn.mode) in bloom off mode 3.
void LumNativeFlush(BloomGuestState& s, const char* why) {
  quest_lum_native::State& N = s.lumn;
  if (!N.frames) return;
  const std::string line = quest_lum_native::TitleLine(N, why);
  __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
  N.frames = N.calls_skipped = N.resolves_dropped = N.untagged = N.cool_starts = 0;
  for (uint64_t& a : N.acts) a = 0;
  for (uint64_t& w : N.whys) w = 0;
}

void LumNativeBegin(PPCContext& ctx, uint8_t* base, BloomGuestState& s, quest_bloom_guest::Action action,
                    bool chain_runs, quest_lum_native::Frame& f, quest_lum_native::Out& o) {
  namespace ln = quest_lum_native;
  ln::State& N = s.lumn;
  ln::NoteFeedback(N, ln::SharedFeedback().refused.load(std::memory_order_relaxed));
  const uint32_t postfx = ctx.r3.u32;
  ln::In in;
  in.mode = N.mode;
  in.chain_runs = chain_runs;
  in.bloom_ok = quest_lum_decim::BloomAllows(action);
  if (chain_runs && in.bloom_ok && postfx && GuestSpan(base, postfx, ln::kPostFxSpan, true)) {
    // the D3D textures of the 4 targets (grcTexture vtable+60, as lum-decim derives its 3)
    f.tex_t2 = LumTexture(ctx, base, REX_LOAD_U32(postfx + ln::kTargetT2));
    f.tex_drop0 = LumTexture(ctx, base, REX_LOAD_U32(postfx + ln::kTargetDrop0));
    f.tex_drop1 = LumTexture(ctx, base, REX_LOAD_U32(postfx + ln::kTargetDrop1));
    f.tex_5x5 = LumTexture(ctx, base, REX_LOAD_U32(postfx + ln::kTarget5x5));
    in.spans_ok = f.tex_t2 && f.tex_drop0 && f.tex_drop1 && f.tex_5x5;
  }
  in.ready = ln::SharedFeedback().ready.load(std::memory_order_relaxed) != 0;
  in.blocked = ln::SharedFeedback().blocked.load(std::memory_order_relaxed) != 0;
  in.validated = ln::SharedFeedback().validated.load(std::memory_order_relaxed) != 0;
  in.cooling = N.cool > 0;
  in.eligible = N.eligible;
  o = ln::Decide(in);
  if (in.chain_runs && in.bloom_ok && in.spans_ok) ++N.eligible;
  f.act = o.act;
  // the compare flag: the 5x5 level still holds the old chain of the last tagged shadow frame (its scratch's twin)
  if (o.act != ln::Act::kLegacy)
    f.tag = ln::MakeTag(ln::OpOf(o.act), o.act != ln::Act::kCeiling && N.last_chain_shadow);
}

void LumNativeEnd(BloomGuestState& s, const quest_lum_native::Out& o, const quest_lum_native::Frame& f,
                  bool chain_runs) {
  quest_lum_native::Account(s.lumn, o, f, chain_runs);
  if (s.lumn.frames >= quest_lum_decim::kLineFrames) LumNativeFlush(s, "window");
}

// One post-fx frame in mode 3: decide, write 0 into rec[160], run the routine, restore, count.
void BloomGuestPostFx(PPCContext& ctx, uint8_t* base, BloomGuestState& s) {
  namespace bg = quest_bloom_guest;
  const uint32_t postfx = ctx.r3.u32;
  const bool index_ok = GuestSpan(base, bg::kRenderIndexGlobal, sizeof(uint32_t));
  const uint32_t index = index_ok ? REX_LOAD_U32(bg::kRenderIndexGlobal) : 0;
  const uint64_t slot64 = uint64_t(postfx) + uint64_t(index) * bg::kRecordStride + bg::kIntensityOffset;
  const bool spans_ok = index_ok && postfx && index <= bg::kMaxRecordIndex && slot64 <= UINT32_MAX &&
                        GuestSpan(base, uint32_t(slot64), sizeof(uint32_t), true) &&
                        GuestSpan(base, bg::kThresholdAddress, sizeof(uint32_t));
  const uint32_t slot = uint32_t(slot64);
  const uint32_t before = spans_ok ? REX_LOAD_U32(slot) : 0;
  const uint32_t threshold = spans_ok ? REX_LOAD_U32(bg::kThresholdAddress) : 0;
  const bg::Plan plan = bg::Decide(spans_ok, before, threshold);
  if (spans_ok) {
    s.index = index;
    s.threshold = bg::FloatOf(threshold);
    s.intensity = bg::FloatOf(before);
  }
  if (plan.write) REX_STORE_U32(slot, plan.write_bits);
  bg::Frame frame;
  frame.action = plan.action;
  // Lum-decim (gta4_quest_lum_every > 1 only; nd_lum_decim.h)
  LumCall lum;
  const bool lum_on = s.lum_every > 1;
  if (lum_on) [[unlikely]] {
    LumBegin(ctx, base, s, plan.action, index_ok, index, lum);
    if (lum.kind == quest_lum_decim::Kind::kSkip) quest_lum_decim::t_frame = &lum.frame;
  }
  // Lum native (gta4_quest_lum_native != 0 only; nd_lum_native.h): on frames that run the chain
  quest_lum_native::Frame lumn_frame;
  quest_lum_native::Out lumn_out;
  const bool lumn_on = s.lumn.mode != 0;
  const bool lumn_chain = !lum_on || lum.kind != quest_lum_decim::Kind::kSkip;
  if (lumn_on) [[unlikely]] {
    LumNativeBegin(ctx, base, s, plan.action, lumn_chain, lumn_frame, lumn_out);
    if (lumn_out.act != quest_lum_native::Act::kLegacy) quest_lum_native::t_frame = &lumn_frame;
  }
  t_bloom_guest_frame = &frame;
  __imp__sub_822CFC00(ctx, base);
  t_bloom_guest_frame = nullptr;
  if (lumn_on) [[unlikely]] {
    quest_lum_native::t_frame = nullptr;
    LumNativeEnd(s, lumn_out, lumn_frame, lumn_chain);
  }
  if (lum_on) [[unlikely]] {
    quest_lum_decim::t_frame = nullptr;
    LumEnd(base, s, lum);
  }
  bool restore_lost = false;
  if (plan.write) {
    if (bg::RestoreAllowed(REX_LOAD_U32(slot), plan.write_bits))
      REX_STORE_U32(slot, before);
    else
      restore_lost = true;  // a writer replaced our 0 during the call: its value stays
  }
  bg::Account(s.c, frame, restore_lost);
  if (s.c.frames >= bg::kLineFrames) BloomGuestFlush(s, "window");
}
#endif
}  // namespace

namespace gta4::temporal_boundary {
Decision DeclaredBoundary(uint8_t* base,uint32_t device,uint64_t sequence,uint32_t phase) {
  std::lock_guard lock(temporal_boundary_mutex);
  const auto decision=temporal_boundaries.Find(device,sequence,phase);
  if(!decision)return decision;
  const auto gbuffer_type=BoundaryWord(base,phase);
  const auto type=BoundaryWord(base,decision.composite_phase);
  const auto flags=BoundaryWord(base,decision.composite_phase,kCompositeFlagsOffset);
  const auto list=BoundaryWord(base,decision.composite_phase,kSceneListOffset);
  if(!gbuffer_type||*gbuffer_type!=kGBufferVtable||!type||*type!=kDrawSceneVtable||
      !flags||!list||!DeclaresComposite(*flags,*list))
    return {0,"declared title composite is no longer eligible"};
  return decision;
}
}  // namespace gta4::temporal_boundary

#if defined(__ANDROID__)
// quest/vr/gta4_vr_camera.cpp: r4's camera copy holds the rendered eye during the call, so that the phase picks the
// interior room of the eye (balconies and doors).
void Gta4VrWithRoomEye(void (*original)(PPCContext&,uint8_t*),PPCContext& ctx,uint8_t* base);
#define CallWithRoomEye(original,ctx,base) Gta4VrWithRoomEye([](PPCContext& c,uint8_t* b){original(c,b);},ctx,base)
#else
#define CallWithRoomEye(original,ctx,base) original(ctx,base)
#endif
// Vtable slot 4 of the exact retail DrawScene and GBuffer phases receives the
// shared render context in r4. Observe AFTER the original camera/context update;
// retain no guest object beyond the matching device/submitted-frame sequence.
extern "C" void sub_8235DF98(PPCContext& ctx,uint8_t* base) {
  const uint32_t phase=ctx.r3.u32,context=ctx.r4.u32;
  const auto frame=BoundaryFrame(base);
  CallWithRoomEye(__imp__sub_8235DF98,ctx,base);
  const auto type=BoundaryWord(base,phase);
  const auto flags=BoundaryWord(base,phase,gta4::temporal_boundary::kCompositeFlagsOffset);
  const auto list=BoundaryWord(base,phase,gta4::temporal_boundary::kSceneListOffset);
  if(!type||*type!=gta4::temporal_boundary::kDrawSceneVtable||!flags||!list||frame!=BoundaryFrame(base))return;
  std::lock_guard lock(temporal_boundary_mutex);
  temporal_boundaries.Composite(frame.first,frame.second,context,phase,
      gta4::temporal_boundary::DeclaresComposite(*flags,*list));
}
extern "C" void sub_8267CFF8(PPCContext& ctx,uint8_t* base) {
  const uint32_t phase=ctx.r3.u32,context=ctx.r4.u32;
  const auto frame=BoundaryFrame(base);
  CallWithRoomEye(__imp__sub_8267CFF8,ctx,base);
  const auto type=BoundaryWord(base,phase);
  if(!type||*type!=gta4::temporal_boundary::kGBufferVtable||frame!=BoundaryFrame(base))return;
  std::lock_guard lock(temporal_boundary_mutex);
  temporal_boundaries.GBuffer(frame.first,frame.second,phase,context);
}

extern "C" void sub_82145420(PPCContext& ctx, uint8_t* base) {
  const gta4::input::ContextTouchGameplayTransition touch_transition;
  const uint32_t caller = ctx.lr;
  const bool cold = policy::IsColdStart(caller, ctx.r3.u32, ctx.r4.u32);
  const bool eligible = cold && GuestSpan(base, kActive, 1) && !REX_LOAD_U8(kActive);
  if (eligible) {
    startup_events.store(0, std::memory_order_relaxed);
    observe_startup.store(Diagnostics(), std::memory_order_relaxed);
    TraceStartup(base, "cold-start-enter", caller);
  }
  const ParserScope scope(eligible && gta4::presentation::SkipIntroAtLaunch());
  // Keep arguments, asset loading, timer setup and publication entirely retail.
  __imp__sub_82145420(ctx, base);
  if (eligible)
    TraceStartup(base, "cold-start-ready", caller);
}

extern "C" void sub_82145968(PPCContext& ctx, uint8_t* base) {
  const bool apply = cold_parser_scope && ctx.lr == policy::kParserCaller;
  __imp__sub_82145968(ctx, base);
  if (!apply)
    return;
  if (!GuestSpan(base, kScreenCount, sizeof(uint32_t)))
    return;
  const uint32_t count = REX_LOAD_U32(kScreenCount);
  if (!count || count > policy::kMaxScreens ||
      !GuestSpan(base, kDefinitions, std::size_t{count} * policy::kScreenStride, true)) {
    if (Diagnostics())
      REXLOG_WARN("gta4-presentation: point=skip-rejected reason=table-span count={}", count);
    return;
  }
  std::span<uint8_t> table(base + kDefinitions, std::size_t{count} * policy::kScreenStride);
  const auto plan = policy::CollapseIntro(table, count, true);
  if (Diagnostics()) {
    if (plan.status != policy::IntroStatus::kReady) {
      REXLOG_WARN("gta4-presentation: point=skip-rejected reason=unsupported-layout count={}",
                  count);
    } else {
      REXLOG_INFO(
          "gta4-presentation: point=skip-applied records={} prefix={} end-intro={} "
          "assets=unchanged markers=preserved",
          count, plan.prefix_count, plan.end_intro_index);
      for (uint32_t i = 0; i < plan.prefix_count; ++i) {
        const uint32_t row = kDefinitions + i * policy::kScreenStride;
        REXLOG_INFO(
            "gta4-presentation: point=intro-record screen={} duration={} layers={} marker={} "
            "fade={}",
            i, REX_LOAD_U32(row), REX_LOAD_U32(row + 4), REX_LOAD_U32(row + 8),
            REX_LOAD_U32(row + 12));
      }
    }
  }
}

// Observation only: the original routine owns screen advancement and clocks.
extern "C" void sub_82144708(PPCContext& ctx, uint8_t* base) {
  const uint32_t caller = ctx.lr;
  __imp__sub_82144708(ctx, base);
  TraceStartup(base, "screen-advanced", caller);
}

extern "C" void sub_82142230(PPCContext& ctx, uint8_t* base) {
  // This is the stock frontend/profile/DLC workflow, not proof of rendered UI.
  TraceStartup(base, "frontend-workflow-enter", ctx.lr);
  observe_startup.store(false, std::memory_order_relaxed);
  __imp__sub_82142230(ctx, base);
}

// Bloom off mode 3 (quest/title/nd_bloom_guest.h): the GTACompositePostFx body. Off (any other
// gta4_quest_bloom_off value): the original routine, nothing written. Android only (elsewhere the generated weak
// definition stays).
#if defined(__ANDROID__)
extern "C" void sub_822CFC00(PPCContext& ctx, uint8_t* base) {
  BloomGuestState& s = t_bloom_guest_state;
  if (s.countdown == 0) {
    s.countdown = quest_bloom_guest::kQueryEvery;
    s.mode = rex::cvar::Query<uint32_t>("gta4_quest_bloom_off");
    // Lum-decim: N (1 = today) and the rate mode, latched here; the partial window when N went back to 1 (or
    // changed) is flushed with the N it ran.
    const uint32_t every = quest_lum_decim::ClampEvery(REXCVAR_GET(gta4_quest_lum_every));
    const uint32_t every_was = s.lum_every;
    if (quest_lum_decim::Latch(s.lum, s.lum_every, every)) [[unlikely]] LumFlush(s, every_was, "mode_off");
    s.lum_comp = REXCVAR_GET(gta4_quest_lum_comp) ? 1u : 0u;
    // Lum native: the mode (a change flushes the partial window first)
    const uint32_t lumn_mode = quest_lum_native::ClampMode(REXCVAR_GET(gta4_quest_lum_native));
    if (lumn_mode != s.lumn.mode) [[unlikely]] {
      LumNativeFlush(s, "mode_change");
      quest_lum_native::Latch(s.lumn, lumn_mode);
    }
  }
  --s.countdown;
  if (s.mode == quest_bloom_guest::kMode) [[unlikely]] {
    BloomGuestPostFx(ctx, base, s);
    return;
  }
  if (s.c.frames) [[unlikely]] BloomGuestFlush(s, "mode_off");  // the partial window when 3 was switched off
  if (s.lum_every > 1) [[unlikely]] LumRefusedBloom(s);  // lum-decim needs bloom off 3: counted, never applied
  __imp__sub_822CFC00(ctx, base);
}
#endif

extern "C" void sub_822CF300(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  // Bloom off mode 3 (nd_bloom_guest.h): count the blur call sites (issued by the game / skipped here in kLrSkip) and
  // pin the final pass against loc_822D0BB0's 28 / 29 switch the forced intensity 0 can cause.
  if (quest_bloom_guest::Frame* const bloom_guest = t_bloom_guest_frame) [[unlikely]] {
    const uint32_t lr = ctx.lr;
    // Lum-decim (nd_lum_decim.h): a skip frame's luminance chain call sites (rows c..l).
    if (quest_lum_decim::Frame* const lum = quest_lum_decim::t_frame) [[unlikely]] {
      if (quest_lum_decim::SkipCall(lr)) {
        ++lum->calls_skipped;
        if (lr == quest_lum_decim::kAdaptCaller) LumKeepAdaptation(ctx, base, *lum);
        return;  // balanced helper (Lock / begin / quad / end / Unlock): nothing to undo
      }
    }
    // Lum native (nd_lum_native.h): a replace / ceiling frame's rows c, d, f, g, i, j.
    if (quest_lum_native::Frame* const lumn = quest_lum_native::t_frame) [[unlikely]] {
      if (quest_lum_native::SkipCall(lumn, lr)) {
        ++lumn->calls_skipped;
        return;  // balanced helper (Lock / begin / quad / end / Unlock): nothing to undo
      }
    }
    if (quest_bloom_guest::IsBlurCaller(lr)) {
      if (quest_bloom_guest::SkipCall(bloom_guest->action, lr)) {
        ++bloom_guest->blur_skipped;
        return;  // balanced helper (Lock / begin / quad / end / Unlock): nothing to undo
      }
      ++bloom_guest->blur_issued;
    }
    const uint32_t pinned =
        quest_bloom_guest::PinFinalPass(bloom_guest->action, lr, ctx.r4.u32, ctx.r6.u32);
    if (pinned != ctx.r6.u32) {
      ctx.r6.u64 = pinned;
      ++bloom_guest->pinned;
    }
  }
#endif
  const uint32_t requested = ctx.r6.u32;
  const uint32_t caller = ctx.lr;
  // Retail sub_822CFC00's final call leaves r4 null to draw into the current
  // framebuffer; its intermediate calls supply an offscreen destination.
  // This scope follows actual execution, independent of queued phase markers.
  const gta4::gpu_pass::ScopedFinalComposite final_composite_scope(
      caller == policy::kCompositeCaller && ctx.r4.u32 == 0);
  const bool disable = gta4::presentation::DisableTladFilmGrain();
  const bool motion_blur = gta4::presentation::MotionBlurEnabled();
  const bool trace = Diagnostics();
  if (caller != policy::kCompositeCaller || (!disable && motion_blur && !trace) ||
      !GuestSpan(base, kEpisode, sizeof(uint32_t))) {
    __imp__sub_822CF300(ctx, base);
    return;
  }
  const uint32_t episode = REX_LOAD_U32(kEpisode);
  const uint32_t postfx = ctx.r3.u32;
  bool valid = false;
  const bool selected_feature = (episode == 1 && policy::IsNoisePass(requested)) ||
      policy::IsMotionBlurPass(requested, episode);
  if (selected_feature && ctx.r4.u32 == 0 &&
      GuestSpan(base, postfx, kCompositeTechniqueOffset + sizeof(uint32_t))) {
    const uint32_t effect = REX_LOAD_U32(postfx + kEffectLinkOffset);
    valid = ctx.r5.u32 != 0 && ctx.r5.u32 == REX_LOAD_U32(postfx + kCompositeTechniqueOffset) &&
            GuestSpan(base, effect, 28);
  }
  const uint32_t grain_selected = policy::SelectCompositePass(requested, disable, episode, caller, valid);
  const uint32_t selected = policy::SelectMotionBlurPass(grain_selected, motion_blur, episode, caller, valid);
  const CompositeTraceKey key{episode, requested, selected, disable, valid, motion_blur};
  const bool changed = trace && (!last_composite || *last_composite != key);
  const bool record_change =
      changed && composite_changes.fetch_add(1, std::memory_order_relaxed) < 32;
  const bool record_sample = trace && composite_events.fetch_add(1, std::memory_order_relaxed) < 96;
  if (trace)
    last_composite = key;
  if (record_sample || record_change) {
    REXLOG_INFO(
        "gta4-presentation: point=composite episode={} disabled={} motion-blur={} caller={:08X} "
        "postfx={:08X} remap-eligible={} requested={} selected={} technique={:08X}",
        episode, disable, motion_blur, caller, postfx, valid, requested, selected, ctx.r5.u32);
  }
  // The original helper binds the chosen pass's own constants and texture slots.
  // Never change the script FORCE_NOISE_OFF byte or the profile's preference.
  if (selected != requested)
    ctx.r6.u64 = selected;
  __imp__sub_822CF300(ctx, base);
}
