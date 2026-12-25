// BAKE pilot step 2 (quest/bake/bake_manifest.h): the producer side of the lamp manifest - every world light the guest
// registrar sub_822B2B50 receives (hook in gta4_native_hooks.cpp), with the world-light provenance of sub_82208408
// (entity / model / ordinal, caller 0x822089C4) when that producer is on the stack.
//   gta4_quest_bake_producer (uint, hot, 0): N > 0 = collect, rewrite <files>/bake_producer.txt every N s; 0 = off (one
//   relaxed load per registrar call, nothing else).
// <files> = /sdcard/Android/data/io.github.gta4.quest/files (the ghost / guest_image paths).
// Own TU of LibertyRecomp (not gta4_native_hooks.cpp: its merged globals / offsets stay as they are).
#include "bake/bake_producer.h"

#include <android/log.h>

#include <chrono>
#include <mutex>

#include "bake/bake_manifest.h"
#include <rex/cvar.h>

REXCVAR_DEFINE_UINT32(gta4_quest_bake_producer, 0, "GTA IV/Graphics/Native Renderer",
                      "BAKE pilot: N > 0 = record every world light of the guest registrar (position, type, colour, "
                      "provenance entity / model / ordinal) and rewrite <files>/bake_producer.txt every N s; 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace quest_bake {
namespace {
std::mutex g_mu;
ProducerTable* g_table = nullptr;
int64_t g_next_flush_ns = 0;
uint32_t g_flushes = 0;
int64_t NowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
}  // namespace

uint32_t ProducerSeconds() { return REXCVAR_GET(gta4_quest_bake_producer); }

void ProducerNote(uint32_t frame, const ProducerEntry& e) {
  const uint32_t secs = ProducerSeconds();
  if (!secs) return;
  std::string text;
  {
    std::lock_guard<std::mutex> lock(g_mu);
    if (!g_table) g_table = new ProducerTable();
    g_table->Add(frame, e);
    const int64_t now = NowNs();
    if (!g_next_flush_ns) g_next_flush_ns = now + int64_t(secs) * 1000000000ll;
    if (now < g_next_flush_ns) return;
    g_next_flush_ns = now + int64_t(secs) * 1000000000ll;
    ++g_flushes;
    text = g_table->Text("producer");
  }
  const std::string path = std::string(kFilesDir) + "/bake_producer.txt";
  const bool ok = WriteFileAtomic(path, text);
  __android_log_print(ANDROID_LOG_WARN, "gta4-quest", "bake-producer: flush %u %s (%zu bytes) %s", g_flushes,
                      ok ? "written" : "FAILED", text.size(), path.c_str());
}

}  // namespace quest_bake
