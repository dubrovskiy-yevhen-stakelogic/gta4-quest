// logic quest/xr/xr_appsw_actors_logic.h: the actor sets of the rendered frames, keyed by the camera FIFO seq of the
// FrameCamera call they were scanned in (the title calls FrameActors right after FrameCamera / FrameProjection of the
// same Scene->GBuffer hook call; AppswRec::cam_seq is the same seq for the frame's record, xr_appsw.inc). Included by
// quest_xr.cpp inside namespace quest_xr { namespace { after xr_camfifo.inc.
//
// debug.gta4.xr_appsw_actors (hot, read at 1 Hz on the XR thread; SPACEWARP ON RDR1 with the prop empty = "1",
// SwProp): "1" = on. Wanted (g_appsw_actors, one relaxed load in the title hook) = on && P2 live && the camera FIFO on
// && not tripped (quest_actors::ActorGpuTrip on the MV pass's GPU time). Off: nothing scanned, the pass gets 0 blocks
// (today's camera-only vectors exactly; the UBO's actor counts are 0).

std::atomic<bool> g_appsw_actors{false};
// (t_act_seq / t_act_ns: xr_camfifo.inc, set by CamFifoNoteCamera)

struct AppswActorRing {
  static constexpr uint32_t kSize = 16;  // seqs (N-1 is at most a few seqs older than N)
  struct Entry {
    uint32_t seq = 0;
    quest_actors::ActorSet set;
  };
  std::mutex m;
  Entry e[kSize];
  uint64_t serial = 0;
  // window (5 s line): sets stored, no seq (FrameActors without a FrameCamera of the call / stale), scan counters
  uint32_t sets = 0, noseq = 0, actors_sum = 0, actors_max = 0, scans = 0, us_max = 0;
  uint64_t us_sum = 0;
  quest_actors::ScanStats scan;
};
AppswActorRing& ActorRing() {
  static AppswActorRing ring;
  return ring;
}
// XR thread: the pair spans a camera cut of a cutscene, its start or its end (ActorSet::scene).
bool ActorSceneChanged(uint32_t seq, uint32_t prev_seq) {
  if (!seq || !prev_seq) return false;
  AppswActorRing& r = ActorRing();
  std::lock_guard<std::mutex> lock(r.m);
  const AppswActorRing::Entry &a = r.e[seq % AppswActorRing::kSize], &b = r.e[prev_seq % AppswActorRing::kSize];
  return a.seq == seq && b.seq == prev_seq && a.set.scene != b.set.scene;
}
// XR thread: the set of a record's cam_seq (false: none / overwritten / seq 0).
bool ActorSetOf(uint32_t seq, quest_actors::ActorSet* out) {
  if (!seq) return false;
  AppswActorRing& r = ActorRing();
  std::lock_guard<std::mutex> lock(r.m);
  const AppswActorRing::Entry& x = r.e[seq % AppswActorRing::kSize];
  if (x.seq != seq) return false;
  *out = x.set;
  return true;
}
