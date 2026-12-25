// The trust arms. Included by graphics_system.cpp inside rex::graphics::gta4_native right after cpu/xf_cuts.inc
// (before lean/lean_builder.inc, whose stream-set path B5b reads g_m28_trust_title). MEASUREMENT ONLY, UNSAFE BY
// DESIGN: the arm skips work that keeps the picture and the resource lifetimes right, so it is a CEILING, never a
// candidate, and only for a static scene (docks by day, standing).
//
// gta4_quest_m28_trust (bits, hot reload, default 0 = today's code: one predictable branch on a producer bool in the
// X step-3 branch of B5b):
//   1  title trust: a stream set found in the cross-frame X table (gta4_quest_xf with bit 4 X2 latched; the X
//      preconditions as for X2) whose step 3 would run the member touch is accepted by its set-level key alone: no
//      member touch (QuestXfTouch), no epoch re-read, no pin of the members in the open raw pin frame, no
//      CaptureBufferResource side effects (uploads, TouchPersistentEntry). Stale vertex data is possible (a buffer
//      rewritten in place keeps the old set); the X table's owning references keep the members alive. Run with
//      gta4_quest_xf_n 0 (no check opportunities: every step 3 trusts). The title CPU saved against the X2 arm
//      (gta4_quest_xf 6, same n) bounds stage T of M3 from above.
//   2  recorder trust: NOT IMPLEMENTED (refused, logged). On a template hit the recorder would have to record the
//      draw without its first touch of the 3-KB NativeCommand; the P5-3 template cache and the P5-4 buffer line it
//      needs do not exist (gta4_quest_p5 implements bits 1 / 2 / 4 only) and RecordIndexedPrimitive reads ~40 fields
//      of the command.
// Line (logcat GTA4CPU, every ~5 s while the cvar is not 0; once on a change):
//   GTA4CPU m28-trust w= bits= title= (x2=) recorder=refused frames= hits/f= s=
REXCVAR_DEFINE_UINT32(gta4_quest_m28_trust, 0, "GTA IV/Graphics/Native Renderer",
                      "Trust arms (UNSAFE, measurement only, static scenes): 1 title -- a cross-frame "
                      "stream set of the X table (needs gta4_quest_xf bit 4 latched; use gta4_quest_xf_n 0) is accepted "
                      "by its set key without the member touch or its side effects; 2 recorder (not implemented: "
                      "refused). GTA4CPU m28-trust line.")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
// Producer (command_capture_mutex_).
bool g_m28_trust_title = false;  // latched at the captured Present (M28ProducerPresent)
uint32_t g_m28_trust_bits = 0;
uint64_t g_m28_trust_hits = 0;   // B5b: sets accepted by the trust arm (this window)
uint64_t g_m28_trust_frames = 0, g_m28_trust_window_ns = 0, g_m28_trust_serial = 0;
constexpr uint64_t kM28TrustWindowNs = 5000000000ull;

void M28TrustPrint(uint64_t now) {
  char line[256];
  std::snprintf(line, sizeof(line), "m28-trust w=%llu bits=%u title=%d (x2=%d) recorder=%s frames=%llu hits/f=%.1f s=%.1f",
                (unsigned long long)++g_m28_trust_serial, g_m28_trust_bits, g_m28_trust_title ? 1 : 0,
                quest_xf::Latched(g_xf) && (g_xf.bits & quest_xf::kX2) ? 1 : 0,
                (g_m28_trust_bits & 2u) ? "refused" : "off", (unsigned long long)g_m28_trust_frames,
                g_m28_trust_frames ? double(g_m28_trust_hits) / double(g_m28_trust_frames) : 0.0,
                double(now - g_m28_trust_window_ns) * 1e-9);
  QcpuLogLines({std::string(line)});
  g_m28_trust_hits = g_m28_trust_frames = 0;
  g_m28_trust_window_ns = now;
}

// The captured Present, right after QuestXfProducerPresent (the X latch of the frame that opens now).
void M28ProducerPresent() {
  const uint32_t bits = REXCVAR_GET(gta4_quest_m28_trust);
  if (!bits && !g_m28_trust_bits) [[likely]] return;
  const bool x2 = quest_xf::Latched(g_xf) && (g_xf.bits & quest_xf::kX2);
  const bool title = (bits & 1u) && x2;
  const uint64_t now = QcpuNowNs();
  if (bits != g_m28_trust_bits || title != g_m28_trust_title) {
    if (g_m28_trust_bits && g_m28_trust_frames) M28TrustPrint(now);  // the old window
    g_m28_trust_bits = bits;
    g_m28_trust_title = title;
    g_m28_trust_hits = g_m28_trust_frames = 0;
    g_m28_trust_window_ns = now;
    char line[200];
    std::snprintf(line, sizeof(line), "m28-trust bits=%u title=%d (x2 latched %d%s) recorder=%s", bits, title ? 1 : 0,
                  x2 ? 1 : 0, (bits & 1u) && !x2 ? ": title refused until gta4_quest_xf bit 4 latches" : "",
                  (bits & 2u) ? "refused (not implemented)" : "off");
    QcpuLogLines({std::string(line)});
    return;
  }
  if (!bits) return;
  ++g_m28_trust_frames;
  if (now - g_m28_trust_window_ns >= kM28TrustWindowNs) M28TrustPrint(now);
}
}  // namespace
