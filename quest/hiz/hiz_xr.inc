// HIZ CENSUS: quest_xr's part of quest/hiz/hiz_shared.h (both platforms: pure std). Included by
// quest/xr/quest_xr.cpp at file scope after the platform blocks.
#include <atomic>
#include <memory>
#include <mutex>

#include "../hiz/hiz_shared.h"

namespace quest_xr {
namespace {
std::atomic<uint32_t> g_hiz_period{0};
std::atomic<uint32_t> g_hiz_trip_once_ms{0}, g_hiz_trip_slow_ms{0};  // the cvars (0: quest_hiz::TripOf's defaults)
struct HizShared {
  std::mutex m;  // leaf
  std::unique_ptr<quest_hiz::DepthFrame[]> ring;  // kRing frames by tag (made on first publish, ~1 MB)
  uint32_t seq = 0;
  quest_hiz::RecStats rec;
  // HIZ CULL: published frames (made on first publish, 4 x 256 KB) and the pass' counters
  quest_hiz_cull::CullRing cull;
  quest_hiz::RecStats cull_rec;
};
std::atomic<uint32_t> g_hiz_cull_pass{0}, g_hiz_cull_trip_us{0};
HizShared& HizS() {
  static HizShared shared;
  return shared;
}
}  // namespace

void HizWant(uint32_t period) { g_hiz_period.store(period, std::memory_order_relaxed); }
uint32_t HizPeriod() { return g_hiz_period.load(std::memory_order_relaxed); }
void HizTripWant(uint32_t once_ms, uint32_t slow_ms) {
  g_hiz_trip_once_ms.store(once_ms, std::memory_order_relaxed);
  g_hiz_trip_slow_ms.store(slow_ms, std::memory_order_relaxed);
}
void HizTripCvars(uint32_t* once_ms, uint32_t* slow_ms) {
  *once_ms = g_hiz_trip_once_ms.load(std::memory_order_relaxed);
  *slow_ms = g_hiz_trip_slow_ms.load(std::memory_order_relaxed);
}

void HizPublish(const quest_hiz::DepthFrame& frame) {
  HizShared& s = HizS();
  std::lock_guard<std::mutex> lock(s.m);
  if (!s.ring) s.ring = std::make_unique<quest_hiz::DepthFrame[]>(quest_hiz::kRing);
  quest_hiz::DepthFrame& d = s.ring[frame.tag % quest_hiz::kRing];
  d = frame;
  d.seq = ++s.seq;
  ++s.rec.published;
}

bool HizCopy(uint32_t tag, quest_hiz::DepthFrame* out) {
  HizShared& s = HizS();
  std::lock_guard<std::mutex> lock(s.m);
  if (!out || !tag || !s.ring) return false;
  const quest_hiz::DepthFrame& d = s.ring[tag % quest_hiz::kRing];
  if (!d.seq || d.tag != tag) return false;
  *out = d;
  return true;
}

void HizRecNote(bool engaged, uint32_t refusal) {
  HizShared& s = HizS();
  std::lock_guard<std::mutex> lock(s.m);
  if (engaged) ++s.rec.engaged;
  else ++s.rec.refused[refusal < quest_hiz::kRCount ? refusal : quest_hiz::kRInit];
}

void HizRecGpu(uint64_t ns) {
  HizShared& s = HizS();
  std::lock_guard<std::mutex> lock(s.m);
  quest_hiz::AddGpu(s.rec, ns);
}

void HizRecTripped() {
  HizShared& s = HizS();
  std::lock_guard<std::mutex> lock(s.m);
  s.rec.tripped = true;
}

void HizRecStats(quest_hiz::RecStats* out) {
  HizShared& s = HizS();
  std::lock_guard<std::mutex> lock(s.m);
  if (out) {
    *out = s.rec;
    uint32_t once = 0, slow = 0;
    HizTripCvars(&once, &slow);
    const quest_hiz::TripLimits l = quest_hiz::TripOf(once, slow);
    out->trip_once_ms = uint32_t(l.once_ns / 1000000), out->trip_slow_ms = uint32_t(l.slow_ns / 1000000);
  }
  const bool tripped = s.rec.tripped;
  s.rec = quest_hiz::RecStats{};
  s.rec.tripped = tripped;  // (sticky: the trip lasts for the launch)
}

void HizCullWant(uint32_t pass) { g_hiz_cull_pass.store(pass, std::memory_order_relaxed); }
uint32_t HizCullPass() { return g_hiz_cull_pass.load(std::memory_order_relaxed); }
void HizCullTripWant(uint32_t once_us) { g_hiz_cull_trip_us.store(once_us, std::memory_order_relaxed); }
uint32_t HizCullTripUs() { return g_hiz_cull_trip_us.load(std::memory_order_relaxed); }

void HizCullPublish(const quest_hiz_cull::CullDepth& frame) {
  HizShared& s = HizS();
  std::lock_guard<std::mutex> lock(s.m);
  s.cull.Publish(frame);
  ++s.cull_rec.published;
}

bool HizCullCopyNewer(uint32_t after_seq, quest_hiz_cull::CullDepth* out) {
  HizShared& s = HizS();
  std::lock_guard<std::mutex> lock(s.m);
  return s.cull.CopyNewer(after_seq, out);
}

void HizCullRecNote(bool engaged, uint32_t refusal) {
  HizShared& s = HizS();
  std::lock_guard<std::mutex> lock(s.m);
  if (engaged) ++s.cull_rec.engaged;
  else ++s.cull_rec.refused[refusal < quest_hiz::kRCount ? refusal : quest_hiz::kRInit];
}

void HizCullRecGpu(uint64_t ns) {
  HizShared& s = HizS();
  std::lock_guard<std::mutex> lock(s.m);
  quest_hiz::AddGpu(s.cull_rec, ns);
}

void HizCullRecTripped() {
  HizShared& s = HizS();
  std::lock_guard<std::mutex> lock(s.m);
  s.cull_rec.tripped = true;
}

void HizCullRecStats(quest_hiz::RecStats* out) {
  HizShared& s = HizS();
  std::lock_guard<std::mutex> lock(s.m);
  if (out) {
    *out = s.cull_rec;
    const quest_hiz::TripLimits l = quest_hiz_cull::CullTripOf(HizCullTripUs());
    out->trip_once_ms = uint32_t(l.once_ns / 1000000), out->trip_slow_ms = uint32_t(l.slow_ns / 1000000);
  }
  const bool tripped = s.cull_rec.tripped;
  s.cull_rec = quest_hiz::RecStats{};
  s.cull_rec.tripped = tripped;  // (sticky: the trip lasts for the launch)
}
}  // namespace quest_xr
