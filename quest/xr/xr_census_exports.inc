// P2 diagnostics D1 / D2 / D3: the exported functions of quest/xr/quest_census.h. Included by quest_xr.cpp in
// namespace quest_xr (outside the anonymous namespace), after xr_appsw_exports.inc. Each returns at once after one
// relaxed load with its prop unset (xr_census.inc, xr_appsw_depth2.inc).

// F1 (xr_camfifo.inc): the camera FIFO's re-entry rule needs the same per-call guest counter (debug.gta4.xr_cam_fifo).
bool CensusOn() {
  return g_census.load(std::memory_order_relaxed) != 0 || g_cam_fifo.load(std::memory_order_relaxed) != 0;
}

void CensusCameraFrame(uint32_t submitted_frame) {
  if (!g_census.load(std::memory_order_relaxed) && !g_cam_fifo.load(std::memory_order_relaxed)) [[likely]] return;
  t_census_sf = submitted_frame;
  t_census_sf_valid = true;
}

uint32_t FrameCameraTag() {
  if (!(g_census.load(std::memory_order_relaxed) & kCensusCam)) [[likely]] return 0;
  const uint32_t tag = t_census_tag;
  t_census_tag = 0;
  return tag;
}

bool CamCensusOn() { return (g_census.load(std::memory_order_relaxed) & kCensusCam) != 0; }

void CamCensusFrame(const CamCensusFrameInfo& info) {
  if (!(g_census.load(std::memory_order_relaxed) & kCensusCam)) return;
  CensusShared& c = CensusS();
  std::lock_guard<std::mutex> lock(c.m);
  CensusFrameLocked(c, info);
}

bool AppswDepth2On() { return g_appsw_d2.load(std::memory_order_relaxed) && g_appsw_rec.load(std::memory_order_relaxed); }

bool AppswDepth2Begin(uint64_t guest_output, uint32_t slot, AppswDepth2Targets* out) {
  if (!out || slot >= 2 || !g_appsw_d2.load(std::memory_order_relaxed) ||
      !g_appsw_d2_want.load(std::memory_order_relaxed) || !g_appsw_rec.load(std::memory_order_relaxed))
    return false;
  uint64_t id = 0;
  uint32_t w = 0, h = 0;
  {
    AppswShared& a = AppswS();
    std::lock_guard<std::mutex> lock(a.m);
    id = AppswIdOfLocked(a, guest_output);
    w = a.mv_w;
    h = a.mv_h;
  }
  AppswD2Shared& d = AppswD2();
  std::lock_guard<std::mutex> lock(d.m);
  ++d.wanted;
  if (!id || !w || !h) return false;
  AppswD2Slot& sl = d.slot[slot];
  if (!AppswD2EnsureSlotLocked(sl, w, h)) {
    if (d.create_fail++ == 0)
      QLOG(ANDROID_LOG_ERROR, "appsw depth2: slot %u targets %ux%u R32F x2 + readback failed", slot, w, h);
    return false;
  }
  sl.id = id;
  sl.sdc_tag = g_sdc_vis_tag.load(std::memory_order_relaxed);  // (SdcVisTagFrame: this Present's frame key)
  sl.begun = true;
  sl.recorded = false;
  for (int k = 0; k < 2; ++k) {
    out->image[k] = uint64_t(reinterpret_cast<uintptr_t>(sl.image[k]));
    out->view[k] = uint64_t(reinterpret_cast<uintptr_t>(sl.view[k]));
  }
  out->buffer = uint64_t(reinterpret_cast<uintptr_t>(sl.buffer));
  out->width = w;
  out->height = h;
  ++d.begun;
  return true;
}

void AppswDepth2Recorded(uint32_t slot, const AppswDepth2Meta& meta) {
  if (slot >= 2) return;
  AppswD2Shared& d = AppswD2();
  std::lock_guard<std::mutex> lock(d.m);
  AppswD2Slot& sl = d.slot[slot];
  if (!sl.begun) return;
  sl.meta = meta;
  sl.recorded = true;
  sl.begun = false;
  d.last = meta;
  ++d.recorded;
  ++d.why[meta.why_not_b < kAppswD2Whys ? meta.why_not_b : 0];
  // the first present id this request has a dual depth for (a capture of an earlier id waits)
  if (!d.first_id || sl.id < d.first_id) d.first_id = sl.id;
}

void AppswDepth2Done(uint32_t slot, uint64_t gpu_ns) {
  if (slot >= 2) return;
  AppswD2Shared& d = AppswD2();
  std::lock_guard<std::mutex> lock(d.m);
  AppswD2Slot& sl = d.slot[slot];
  if (!sl.recorded || !sl.mapped) return;
  sl.recorded = false;
  // SDC visibility census: the opaque depth (b) of both eyes -> tiles, published with the slot's frame key; when no
  // capture asked for this frame the 3 MB store copy below is skipped.
  if (g_sdc_vis_want.load(std::memory_order_relaxed)) [[unlikely]] {
    SdcVisPublish(static_cast<const float*>(sl.mapped), sl.w, sl.h, sl.meta.flags_b, sl.sdc_tag);
    if (g_sdc_vis_only.load(std::memory_order_relaxed)) {
      ++d.done;
      d.gpu_max_ns = std::max(d.gpu_max_ns, gpu_ns);
      return;
    }
  }
  AppswD2Frame fr;
  fr.id = sl.id;
  fr.w = sl.w;
  fr.h = sl.h;
  fr.meta = sl.meta;
  fr.gpu_ns = gpu_ns;
  fr.data.resize(size_t(sl.w) * sl.h * 4);
  std::memcpy(fr.data.data(), sl.mapped, fr.data.size() * sizeof(float));  // (host-coherent; the fence signalled)
  d.store.push_back(std::move(fr));
  while (d.store.size() > kAppswD2Store) d.store.pop_front();
  ++d.done;
  d.gpu_max_ns = std::max(d.gpu_max_ns, gpu_ns);
}

void AppswDepth2Census(uint32_t depth_resolves, uint32_t eye_size, uint32_t picked, uint32_t twin) {
  if (!g_appsw_d2.load(std::memory_order_relaxed)) return;
  AppswD2Shared& d = AppswD2();
  std::lock_guard<std::mutex> lock(d.m);
  ++d.frames;
  d.resolves += depth_resolves;
  d.eye_size += eye_size;
  d.picked += picked ? 1u : 0u;
  d.twin += twin ? 1u : 0u;
}
