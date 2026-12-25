// OCCL 1224: quest_xr's part of quest/occl/occl_shared.h (both platforms). Included by
// quest/xr/quest_xr.cpp at file scope after the platform blocks (after hiz_xr.inc).
#include <atomic>
#include <mutex>

#include "../occl/occl_shared.h"

namespace quest_xr {
namespace {
std::atomic<uint32_t> g_occl_mode{0}, g_occl_trip_us{0};
struct OcclShared {
  std::mutex m;  // leaf
  quest_occl::FramePool pool;
  quest_occl::TruthFrame truth;
  uint32_t truth_seq = 0, truth_taken = 0;
  quest_hiz::RecStats rec;
};
OcclShared& OcclS() {
  static OcclShared shared;
  return shared;
}
}  // namespace

void OcclWant(uint32_t mode, uint32_t trip_us) {
  g_occl_trip_us.store(trip_us, std::memory_order_relaxed);
  g_occl_mode.store(mode, std::memory_order_relaxed);
}
uint32_t OcclMode() { return g_occl_mode.load(std::memory_order_relaxed); }
uint32_t OcclTripUs() { return g_occl_trip_us.load(std::memory_order_relaxed); }

quest_occl::TileFrame* OcclFree() {
  OcclShared& s = OcclS();
  std::lock_guard<std::mutex> lock(s.m);
  return s.pool.Free();  // (only the recorder publishes: the frame stays free until it does)
}
void OcclPublish(quest_occl::TileFrame* frame) {
  OcclShared& s = OcclS();
  std::lock_guard<std::mutex> lock(s.m);
  s.pool.Publish(frame);
  ++s.rec.published;
}
const quest_occl::TileFrame* OcclTake() {
  OcclShared& s = OcclS();
  std::lock_guard<std::mutex> lock(s.m);
  return s.pool.Take();
}
void OcclTruthPublish(uint32_t tag, uint32_t w, uint32_t h, const quest_occl::IRect win[2], const float* left,
                      const float* right) {
  OcclShared& s = OcclS();
  std::lock_guard<std::mutex> lock(s.m);
  quest_occl::TruthFrame& t = s.truth;
  t.tag = tag, t.w = w, t.h = h, t.win[0] = win[0], t.win[1] = win[1];
  t.raw[0].assign(left, left + size_t(w) * h);
  t.raw[1].assign(right, right + size_t(w) * h);
  t.seq = ++s.truth_seq;
}
bool OcclTruthTake(quest_occl::TruthFrame* out) {
  OcclShared& s = OcclS();
  std::lock_guard<std::mutex> lock(s.m);
  if (!out || s.truth_seq == s.truth_taken) return false;
  s.truth_taken = s.truth_seq;
  std::swap(*out, s.truth);
  return true;
}
bool OcclEyeWindows(float out[2][4]) { return EyeWindow(0, out[0]) && EyeWindow(1, out[1]); }

void OcclRecNote(bool engaged, uint32_t refusal) {
  OcclShared& s = OcclS();
  std::lock_guard<std::mutex> lock(s.m);
  if (engaged) ++s.rec.engaged;
  else ++s.rec.refused[refusal < quest_occl::kRCount ? refusal : uint32_t(quest_occl::kRInit)];
}
void OcclRecGpu(uint64_t ns) {
  OcclShared& s = OcclS();
  std::lock_guard<std::mutex> lock(s.m);
  quest_hiz::AddGpu(s.rec, ns);
}
void OcclRecTripped() {
  OcclShared& s = OcclS();
  std::lock_guard<std::mutex> lock(s.m);
  s.rec.tripped = true;
}
void OcclRecStats(quest_hiz::RecStats* out) {
  OcclShared& s = OcclS();
  std::lock_guard<std::mutex> lock(s.m);
  if (out) *out = s.rec;
  const bool tripped = s.rec.tripped;
  s.rec = quest_hiz::RecStats{};
  s.rec.tripped = tripped;
}
}  // namespace quest_xr
