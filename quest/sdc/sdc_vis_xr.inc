// SDC visibility census (quest/sdc/sdc_vis_shared.h): quest_xr's part. Included by quest_xr.cpp inside namespace
// quest_xr { namespace { BEFORE xr_appsw_depth2.inc (D2 reads g_sdc_vis_want / g_sdc_vis_tag); the exports are in
// sdc_vis_xr_exports.inc. Nothing here runs unless the title raised SdcVisWant (gta4_quest_sdc bit 16).

std::atomic<bool> g_sdc_vis_want{false};   // title: the census wants a depth every frame
std::atomic<bool> g_sdc_vis_only{false};   // XR thread: D2 runs for the census alone (no capture: no 3 MB store copy)
std::atomic<uint32_t> g_sdc_vis_tag{0};    // recorder: the frame key of the Present being recorded
std::atomic<uint32_t> g_sdc_vis_seq{0};

struct SdcVisShared {
  std::mutex m;  // leaf
  SdcVisFrame frame;
  uint32_t published = 0, unusable = 0;
};
SdcVisShared& SdcVisS() {
  static SdcVisShared shared;
  return shared;
}

// AppswDepth2Done (the slot's fence signalled; the host-coherent readback is complete): layer b (822) of both eyes
// -> tiles. `mapped` = 4 layers of w * h floats: a L, a R, b L, b R.
void SdcVisPublish(const float* mapped, uint32_t w, uint32_t h, uint32_t flags_b, uint32_t tag) {
  SdcVisShared& v = SdcVisS();
  std::lock_guard<std::mutex> lock(v.m);
  if (!mapped || !(flags_b & 1u) || !tag || w < uint32_t(kSdcVisTiles) || h < uint32_t(kSdcVisTiles)) {
    ++v.unusable;
    return;
  }
  const size_t layer = size_t(w) * h;
  for (int eye = 0; eye < 2; ++eye) {
    const float* src = mapped + (2 + eye) * layer;
    for (uint32_t ty = 0; ty < uint32_t(kSdcVisTiles); ++ty) {
      const uint32_t y0 = ty * h / kSdcVisTiles, y1 = std::min(h, ((ty + 1) * h + kSdcVisTiles - 1) / kSdcVisTiles);
      for (uint32_t tx = 0; tx < uint32_t(kSdcVisTiles); ++tx) {
        const uint32_t x0 = tx * w / kSdcVisTiles, x1 = std::min(w, ((tx + 1) * w + kSdcVisTiles - 1) / kSdcVisTiles);
        float smallest = 1.0f;
        for (uint32_t y = y0; y < y1; ++y) {
          const float* row = src + size_t(y) * w;
          for (uint32_t x = x0; x < x1; ++x) {
            const float d = row[x];
            smallest = d >= 0.0f ? std::min(smallest, d) : 0.0f;  // (NaN / negative: far)
          }
        }
        v.frame.far_key[eye][ty * kSdcVisTiles + tx] = -smallest;
      }
    }
  }
  v.frame.tag = tag;
  v.frame.src_w = w;
  v.frame.src_h = h;
  v.frame.flags = (flags_b & 2u) ? 1u : 0u;
  v.frame.seq = g_sdc_vis_seq.load(std::memory_order_relaxed) + 1;
  g_sdc_vis_seq.store(v.frame.seq, std::memory_order_release);
  ++v.published;
}
