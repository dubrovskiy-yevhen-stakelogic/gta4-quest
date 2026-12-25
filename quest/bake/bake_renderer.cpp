// BAKE pilot (quest/bake/bake_manifest.h): the renderer-side cvars and state. gta4_quest_bake_manifest (uint, hot,
//   0): N > 0 = every D frame (n5.inc N5WalkEnd, after N5DClassify) adds every lamp pair with readable contribution
//   constants to the emitted-lamp manifest; <files>/bake_lamps.txt rewritten every N s (atomic rename); needs
//   gta4_quest_n5 bit 512 (FAR LAMPS ON = D live). 0 = off: one relaxed cvar read.
// Own TU of rexgpu-gta4-native (as quest/n5/n5_d_cvars.cpp: graphics_system.cpp's merged globals stay as they are).
#include "bake/bake_renderer.h"

#include <chrono>
#include <cstdio>
#include <memory>

#include <rex/cvar.h>

#include "bake/bake_manifest.h"

#include <fstream>
#include <iterator>
#include <mutex>

#include "bake/bake_field.h"
#include "bake/bake_city.h"
#include "bake/live_field.h"
#include "bake/lamp_static_logic.h"  // STATIC LAMPS (Quest 3 port): debug.gta4.lamp_static
#include <algorithm>
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif

// (global namespace, as bake_producer.cpp: REXCVAR_GET below runs in quest_bake)
REXCVAR_DEFINE_UINT32(gta4_quest_bake_manifest, 0, "GTA IV/Graphics/Native Renderer",
                      "BAKE pilot: N > 0 = collect every emitted lamp of the D plan (c208..c219, family, class) into "
                      "<files>/bake_lamps.txt, rewritten every N s; needs FAR LAMPS (gta4_quest_n5 512); 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_bake, 0, "GTA IV/Graphics/Native Renderer",
                      "BAKE pilot (static lamps baked, default OFF): 1 = the lamps of "
                      "<files>/bake_field.bkf (quest/tools/bake/bk_field.py) are removed from live B (FAR LAMPS ON) and "
                      "lit by one field draw after B; 3 = with the aggregated specular; 0 = off (the field file is read "
                      "once, at the first frame with a non-zero value). + 8 (9 / 11) = the LIVE field "
                      "(quest/bake/live_field.h): no files - the static ps6 lamps the game emits are built into a "
                      "two-cascade image around the camera by a worker; the source is chosen at that first frame")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_bake_gain_pct, 100, "GTA IV/Graphics/Native Renderer",
                      "BAKE pilot: the field draw's gain in percent (100 = the lamps' own light)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (BAKE city) the streamed set: the fine level within r0 m of the camera (XY distance to a tile's lamp box), the
// coarse level within r1 m, at most `mib` MiB per image buffer (two buffers); read once, at the source's opening
// (launch / args.txt values; a change needs a restart)
REXCVAR_DEFINE_UINT32(gta4_quest_bake_r0, 300, "GTA IV/Graphics/Native Renderer",
                      "BAKE city: tiles within this many metres of the camera are resident at the fine spacing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_bake_r1, 1500, "GTA IV/Graphics/Native Renderer",
                      "BAKE city: tiles within this many metres are resident at the coarse spacing (beyond: title)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_bake_mib, 48, "GTA IV/Graphics/Native Renderer",
                      "BAKE city: the GPU image budget in MiB (each of the two host-visible buffers)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_bake_wgain, 1, "GTA IV/Graphics/Native Renderer",
                      "BAKE city: 1 = the field's frame gain follows the matched pairs' emitted intensity (median of "
                      "c219.w / the baked w: the clock's lamp ramp); 0 = the baked intensity as is")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_bake_manifest_fam, 12, "GTA IV/Graphics/Native Renderer",
                      "BAKE city: the families the lamp manifest admits (bit 1 << family: 12 = ps5 + ps6; 30 = all "
                      "FAR families; the headlights ps4 / cookies ps14 flood the table with moving positions)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace quest_bake {
namespace {
std::unique_ptr<LampManifest> g_manifest;  // recorder thread only
int64_t g_next_ns = 0;
uint32_t g_flushes = 0;
float g_cam_min[3] = {1e30f, 1e30f, 1e30f}, g_cam_max[3] = {-1e30f, -1e30f, -1e30f};
int64_t NowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
}  // namespace

uint32_t ManifestSeconds() { return REXCVAR_GET(gta4_quest_bake_manifest); }
// (STATIC LAMPS, quest/bake/lamp_static_logic.h) debug.gta4.lamp_static, read once (a launch property): "1" = the live
// field on (11), "0" = off (a value with + 8 -> 0); else the cvar (the VR menu rows BAKED NIGHT LIGHT / STATIC LAMPS)
int LampStaticProp() {
  static const int prop = [] {
#if defined(__ANDROID__)
    char b[PROP_VALUE_MAX] = {};
    const int n = __system_property_get(quest_lamp_static::kProp, b);
    return quest_lamp_static::ParseProp(n, b);
#else
    return -1;
#endif
  }();
  return prop;
}
uint32_t BakeMode() { return quest_lamp_static::PickMode(LampStaticProp(), REXCVAR_GET(gta4_quest_bake)); }
float BakeGain() { return float(REXCVAR_GET(gta4_quest_bake_gain_pct)) * 0.01f; }
bool BakeWGain() { return REXCVAR_GET(gta4_quest_bake_wgain) != 0; }

// ---- the field set (BAKE city, quest/bake/bake_city.h) ------------------------------------------------------------
namespace {
std::once_flag g_city_once;
CityStreamer* g_city = nullptr;        // (never destroyed: the worker lives as long as the process)
LiveStreamer* g_live = nullptr;        // (the live source instead of g_city; never destroyed either)
std::string g_city_status = "none";    // before / without a source
bool g_city_buffers = false;
std::string g_city_open_log;
bool ReadFile(const std::string& path, std::vector<uint8_t>& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return !out.empty();
}
void CityOpen() {
  std::call_once(g_city_once, [] {
    if (BakeMode() & quest_lamp_static::kLiveBit) {  // (the property included)
      // (LIVE FIELD) no files: the lamps come from the frames (LiveNote)
      g_live = new LiveStreamer();
      g_city_status = "live";
      g_city_open_log = "live-field: the source is the frame's own static ps6 lamps (2 cascades of 96 x 96 x 32 nodes, "
                        "2 m / 8 m; no files)";
      return;
    }
    const std::string dir = std::string(kFilesDir) + "/bake_city/";
    std::vector<uint8_t> img;
    auto* c = new CityStreamer();
    CityStreamer::Config cfg;
    cfg.r0 = float(REXCVAR_GET(gta4_quest_bake_r0));
    cfg.r1 = float(REXCVAR_GET(gta4_quest_bake_r1));
    cfg.budget = uint64_t(std::clamp<uint32_t>(REXCVAR_GET(gta4_quest_bake_mib), 8u, 256u)) << 20;
    std::string log;
    if (ReadFile(dir + "index.bks", img)) {
      const bool ok = c->Init(std::string(img.begin(), img.end()),
                              [dir](const std::string& name, std::vector<uint8_t>& out) { return ReadFile(dir + name, out); },
                              log);
      c->Configure(cfg);
      g_city_status = ok ? "ready" : "refused:" + c->index().why;
      if (ok) g_city = c;
      g_city_open_log = log + " (" + dir + "index.bks)";
      if (!ok) delete c;
      return;
    }
    const std::string single = std::string(kFilesDir) + "/bake_field.bkf";
    if (ReadFile(single, img)) {
      BakeField f;
      if (!ParseBakeField(img.data(), img.size(), f)) {
        g_city_status = "refused:" + f.why;
        g_city_open_log = "bake: field " + single + " REFUSED (" + f.why + ") - the bake stays off";
        delete c;
        return;
      }
      const bool ok = c->InitSingle("bake_field.bkf", f,
                                    [](const std::string& name, std::vector<uint8_t>& out) {
                                      return ReadFile(std::string(kFilesDir) + "/" + name, out);
                                    },
                                    log);
      // the single field's image: its bricks + pages + slack (the pilot's docks field: 25110 bricks = 48 MiB)
      cfg.budget = std::max<uint64_t>(cfg.budget, uint64_t(f.bricks) * kCityBrickWords * 4u + (uint64_t(f.bricks) / 8u + 64u) * kCityPageWords * 4u);
      c->Configure(cfg);
      g_city_status = ok ? "ready" : "refused:" + c->index().why;
      if (ok) g_city = c;
      g_city_open_log = "bake: single field " + single + ": " + log;
      if (!ok) delete c;
      return;
    }
    g_city_status = "missing";
    g_city_open_log = "bake: no field set (" + dir + "index.bks) and no " + single + " - the bake stays off";
    delete c;
  });
}
}  // namespace

bool CityNeedsBuffers(size_t& bytes, std::string& log) {
  static bool logged = false;  // (recorder thread only)
  CityOpen();
  if (!logged) {
    logged = true;
    log = g_city_open_log;
  }
  if (g_live) {
    if (g_city_buffers) return false;
    bytes = size_t(g_live->Budget());
    return true;
  }
  if (!g_city || g_city_buffers) return false;
  bytes = size_t(g_city->Budget());
  return true;
}
void CitySetBuffers(uint32_t* b0, uint32_t* b1, size_t cap_bytes) {
  if (g_live) {
    g_live->SetBuffers(b0, b1, cap_bytes);
    g_city_buffers = true;
    return;
  }
  if (!g_city) return;
  g_city->SetBuffers(b0, b1, cap_bytes);
  g_city_buffers = true;
}
void CityReleaseBuffers() {
  if (g_live && g_city_buffers) {
    g_live->DropBuffers();
    g_city_buffers = false;
    return;
  }
  if (!g_city || !g_city_buffers) return;
  g_city->DropBuffers();
  g_city_buffers = false;
}
std::shared_ptr<const CitySnap> CityFrame(const float cam[3], uint64_t frame, std::string& log) {
  CityOpen();
  if (g_live) {
    // (RB F1) STATIC LAMPS OFF with BAKED NIGHT LIGHT ON = mode 3 on a live-latched process: no field this frame
    if (!g_city_buffers || !quest_lamp_static::LiveActive(BakeMode(), true)) return nullptr;
    std::string ll;
    auto ls = g_live->Frame(cam, frame, &ll);
    if (!ll.empty()) log = ll;
    return ls;
  }
  if (!g_city || !g_city_buffers) return nullptr;
  std::string l;
  auto s = g_city->Frame(cam, frame, &l);
  if (!l.empty()) log = l;
  return s;
}
bool BakeLive() { return g_live != nullptr; }
void LiveNote(uint32_t frame, const float vs[12][4]) {
  if (g_live) g_live->Note(frame, vs);
}
void LiveView(uint32_t frame, const float mark_vp[16]) {
  if (g_live) g_live->View(frame, mark_vp);
}
std::string BakeFieldStatus() {
  if (g_live) return g_city_buffers ? g_live->Status() + ":t" + std::to_string(g_live->TableSize()) + ":s" + std::to_string(g_live->StaticCount()) + ":off" + std::to_string(g_live->Missed()) : "live:nobuffers";
  if (!g_city) return g_city_status;
  if (!g_city_buffers) return "nobuffers";
  return g_city->Status();
}

void ManifestNote(uint32_t frame, const float vs[12][4], uint8_t family, uint8_t cls, const float* cam) {
  if (!g_manifest) g_manifest = std::make_unique<LampManifest>();
  g_manifest->SetFamilyMask(REXCVAR_GET(gta4_quest_bake_manifest_fam));
  g_manifest->Add(frame, vs, family, cls, cam);
}

std::string ManifestFrameEnd(uint32_t frame, const float camera[3]) {
  const uint32_t secs = ManifestSeconds();
  if (!secs || !g_manifest) return {};
  for (int i = 0; i < 3; ++i) {
    g_cam_min[i] = std::min(g_cam_min[i], camera[i]);
    g_cam_max[i] = std::max(g_cam_max[i], camera[i]);
  }
  const int64_t now = NowNs();
  if (!g_next_ns) g_next_ns = now + int64_t(secs) * 1000000000ll;
  if (now < g_next_ns) return {};
  g_next_ns = now + int64_t(secs) * 1000000000ll;
  ++g_flushes;
  char tag[256];
  std::snprintf(tag, sizeof(tag), "frame=%u cam_min=%.3f,%.3f,%.3f cam_max=%.3f,%.3f,%.3f", frame, g_cam_min[0],
                g_cam_min[1], g_cam_min[2], g_cam_max[0], g_cam_max[1], g_cam_max[2]);
  const std::string text = g_manifest->Text(tag);
  const std::string path = std::string(kFilesDir) + "/bake_lamps.txt";
  const bool ok = WriteFileAtomic(path, text);
  char line[320];
  std::snprintf(line, sizeof(line), "bake-manifest: flush %u entries=%zu adds=%llu pruned=%llu %s (%zu bytes) %s",
                g_flushes, g_manifest->size(), (unsigned long long)g_manifest->adds(),
                (unsigned long long)g_manifest->pruned(), ok ? "written" : "FAILED", text.size(), path.c_str());
  return line;
}

}  // namespace quest_bake
