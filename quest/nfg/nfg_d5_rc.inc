// N0 "D5 root cause" (pure part quest/nfg/nfg_d5_rc.h): the renderer side of the D5 FAIL instrumentation. Included by
// quest/deferred/nd_d5.inc (inside rex::graphics::gta4_native, before NdD5State), so O-D5's oracle struct carries an
// NfgD5Ctx. Free functions only:
//   * NfgD5RcCapture (NdD5AtDraw, the sample accepted = A): the frame's / XRW window bits and serial (stereo_tape
//     NdEyeWindowFrame: 1 windows on, 2 whole eyes, 8 windows changed), the eye window rects of the last windowed
//     scope (NfgEyeWindow), the holder's stencil writer serial at A;
//   * NfgD5RcAtB (NdD5V, before B's P1): the same serial at B (a stencil write recorded between A and B - B at the
//     frame end, "late" - is the stencil_gen class);
//   * NfgD5RcNote (NdD5OnSlotCompleted, per eye after O-D5's compare): one `GTA4NFG d5rc ...` line - frame, eye, the
//     verdict inputs (px, diff, bbox, neg, late), the window, the class (quest_nfg::D5Classify) - and, for the first
//     gta4_quest_nfg_d5_dump FAILs only (a hard cap per process, and at most 512 MB in all; no every-16th tail), the
//     raw A / B readbacks as <files>/nfg_d5/d5_f<frame>_<eye>_{a,b}.raw (w x h x bpp, a .txt with the geometry beside
//     them), copied on the render thread and written by a detached worker thread (the file writes do not stall the
//     frame whose D5 timing classes, e.g. `late`, are being measured);
//   * every ~5 s with samples: `GTA4NFG d5rc-sum samples= fail= class[...]= controls ok/blind/vacuous= ok_share=
//     seeing=` (the N0 gate: CONTROL_OK >= 99 % of the controls that could see; VACUOUS = the compared region had no
//     pixel and never counts as a pass).
// Everything runs only on O-D5 frames (gta4_quest_nd_d5_oracle with gta4_quest_nd_chain bit 16): no cost otherwise.
// quest/tools/m49/d5_rc.py reads the lines and the dumps.

#include "nfg/nfg_log.inc"
#include "nfg/nfg_d5_rc.h"

REXCVAR_DEFINE_UINT32(gta4_quest_nfg_d5_dump, 8, "GTA IV/Graphics/Native Renderer",
                      "N0 D5 root cause: O-D5 FAIL samples whose A / B readbacks are written to "
                      "<files>/nfg_d5/ (the first N per process, at most 512 MB; 0 = none). Only on O-D5 frames")
    .range(0, 64)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
struct NfgD5RcState {
  quest_nfg::NfgD5Controls controls;
  uint64_t samples = 0, fails = 0, dumped = 0, dumped_bytes = 0;
  std::array<uint64_t, quest_nfg::kD5ClassCount> cls{};
  uint64_t win_ns = 0;
};
NfgD5RcState& NfgD5Rc() {
  static NfgD5RcState s;
  return s;
}
}  // namespace

inline void NfgD5RcCapture(VkCommandBuffer command_buffer, quest_nfg::NfgD5Ctx& ctx, uint32_t frame,
                           uint64_t stencil_serial) {
  ctx = quest_nfg::NfgD5Ctx{};
  ctx.frame = frame;
  ctx.st_plan = stencil_serial;
#if REX_PLATFORM_ANDROID
  ctx.win_bits = quest_stereo::NdEyeWindowFrame(command_buffer, &ctx.win_serial);
  VkRect2D l{}, r{};
  if (quest_stereo::NfgEyeWindow(command_buffer, &l, &r)) {
    ctx.has_rect = true;
    const VkRect2D* rr[2] = {&l, &r};
    for (int e = 0; e < 2; ++e) {
      ctx.rect[e][0] = rr[e]->offset.x;
      ctx.rect[e][1] = rr[e]->offset.y;
      ctx.rect[e][2] = rr[e]->offset.x + int32_t(rr[e]->extent.width);
      ctx.rect[e][3] = rr[e]->offset.y + int32_t(rr[e]->extent.height);
    }
  }
#else
  (void)command_buffer;
#endif
}

inline void NfgD5RcAtB(quest_nfg::NfgD5Ctx& ctx, uint64_t stencil_serial) { ctx.st_draw = stencil_serial; }

inline void NfgD5RcNote(const quest_nfg::NfgD5Ctx& ctx, uint32_t eye, uint64_t px, uint64_t diff, int64_t first,
                        int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t neg, bool late, uint64_t ps_hash,
                        const uint8_t* a, const uint8_t* b, uint32_t w, uint32_t h, uint32_t bpp) {
  NfgD5RcState& s = NfgD5Rc();
  ++s.samples;
  const bool control = neg != 0;
  const quest_nfg::NfgD5Class c = quest_nfg::D5Classify(ctx, eye, diff, x0, y0, x1, y1);
  if (control) {
    s.controls.Note(px, diff);
  } else if (diff) {
    ++s.fails;
    ++s.cls[c];
  }
  NfgLog(fmt::format("d5rc f={} eye={} ps={:016X} neg={} px={} diff={} first={} bbox={} late={} win=0x{:X} "
                     "win_serial={} rect={} st_a={} st_b={} class={} verdict={}",
                     ctx.frame, eye ? "R" : "L", ps_hash, neg, px, diff, first, diff ? fmt::format("{},{},{},{}", x0, y0, x1, y1) : "-",
                     late ? 1 : 0, ctx.win_bits, ctx.win_serial,
                     ctx.has_rect && eye < 2 ? fmt::format("{},{},{},{}", ctx.rect[eye][0], ctx.rect[eye][1],
                                                           ctx.rect[eye][2], ctx.rect[eye][3])
                                             : std::string("-"),
                     ctx.st_plan, ctx.st_draw, quest_nfg::D5ClassName(c),
                     control ? (!px ? "CONTROL_VACUOUS" : diff ? "CONTROL_OK" : "CONTROL_BLIND") : diff ? "FAIL" : "PASS"));
  // The raw pair of a FAIL (the first N per process, 512 MB at most), written off the render thread.
  const uint32_t limit = REXCVAR_GET(gta4_quest_nfg_d5_dump);
  const size_t bytes = size_t(w) * h * bpp;
  if (!control && diff && a && b && w && h && bpp && s.dumped < limit &&
      s.dumped_bytes + 2 * uint64_t(bytes) <= (512ull << 20)) {
    const std::filesystem::path dir = rex::filesystem::GetUserFolder() / "nfg_d5";
    const std::string stem = fmt::format("d5_f{}_{}", ctx.frame, eye ? "R" : "L");
    auto pa = std::make_shared<std::vector<uint8_t>>(a, a + bytes);
    auto pb = std::make_shared<std::vector<uint8_t>>(b, b + bytes);
    const std::string meta = fmt::format("w={} h={} bpp={} eye={} diff={} bbox={},{},{},{} win={} class={}\n", w, h,
                                         bpp, eye ? "R" : "L", diff, x0, y0, x1, y1, ctx.win_bits,
                                         quest_nfg::D5ClassName(c));
    ++s.dumped;
    s.dumped_bytes += 2 * uint64_t(bytes);
    std::thread([dir, stem, pa, pb, meta, bytes]() {
      std::error_code ec;
      std::filesystem::create_directories(dir, ec);
      bool ok = true;
      for (int k = 0; k < 2; ++k) {
        std::ofstream out(dir / (stem + (k ? "_b.raw" : "_a.raw")), std::ios::binary);
        out.write(reinterpret_cast<const char*>((k ? pb : pa)->data()), std::streamsize(bytes));
        ok &= bool(out);
      }
      std::ofstream(dir / (stem + ".txt")) << meta;
      NfgLog(fmt::format("d5rc dump {} {} ({} bytes x 2)", (dir / stem).string(), ok ? "ok" : "FAILED", bytes));
    }).detach();
  }
  const uint64_t now = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch()).count());
  if (!s.win_ns) s.win_ns = now;
  if (now - s.win_ns >= 5000000000ull) {
    s.win_ns = now;
    std::string cls;
    for (uint32_t i = 1; i < quest_nfg::kD5ClassCount; ++i)
      cls += fmt::format("{}{}:{}", i > 1 ? "," : "", quest_nfg::D5ClassName(i), s.cls[i]);
    NfgLog(fmt::format("d5rc-sum samples={} fail={} class[{}] controls ok/blind/vacuous={}/{}/{} ok_share={:.3f} "
                       "seeing={} dumped={}",
                       s.samples, s.fails, cls, s.controls.ok, s.controls.blind, s.controls.vacuous,
                       s.controls.OkShare(), s.controls.Seeing() ? 1 : 0, s.dumped));
  }
}
