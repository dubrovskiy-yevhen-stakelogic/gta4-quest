// Interior rooms and portals for the rendered VR eyes: the title side of gta4_vr_room_logic.h. Included by
// gta4_vr_camera.cpp after the frame constants.
//
// The scene phases (sub_8235DF98, sub_8267CFF8, sub_825223A0, sub_82521490) update their portal tracker through
// sub_82518F68(tracker, target entity, camera position). RoomEyeScope hands them the rendered eye instead of the
// authored camera; the hook of sub_82518F68 below adds the room anchor for cameras without a target entity.
// Portal tracker: +16 previous position, +32 position, +48 interior, +56 room, +71 rescan at the next update, +118 the
// target is ignored once. sub_82518880(tracker, interior, room) places it, sub_82516BD0 takes it out of its interior.
//
//   debug.gta4.portal_probe 1    the phases get the authored camera again (no eye, no anchor, no portal margin)
//   debug.gta4.room_anchor 0     no anchor: a tracker without a target carries the eye's room from frame to frame
//   debug.gta4.portal_margin -1  no portal margin; 0..100 = head movement margin in cm (default 5)
// 5 s line: GTA4VR "room: ...".
namespace {
struct RoomEye {
  uint32_t viewport = 0;
  uint8_t position[16] = {};       // the rendered (left) eye as the frame holds it
  gta4_vr_room::Vec left, right;   // both rendered eyes
  gta4_vr_room::Vec shot;          // the authored camera
} g_room_eye;  // game thread: the camera hook writes, the phases of the same frame read

struct RoomSettings {
  bool anchor = true;
  float margin_m = gta4_vr_room::kHeadM;  // < 0: off
};
const RoomSettings& ReadRoomSettings(int64_t now_ms) {
  static RoomSettings s;  // game thread
  static int64_t next = 0;
  if (now_ms >= next) {
    next = now_ms + 1000;
    s.anchor = PropertyFloat("debug.gta4.room_anchor", 1.0f) != 0.0f;
    const float cm = PropertyFloat("debug.gta4.portal_margin", gta4_vr_room::kHeadM * 100.0f);
    s.margin_m = std::isfinite(cm) ? std::min(cm, 100.0f) * 0.01f : gta4_vr_room::kHeadM;
  }
  return s;
}
int64_t RoomNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
gta4_vr_room::Vec RoomVec(const uint8_t* base, uint32_t at) {
  const Vec3 v = LoadVec(base, at);
  return {v.x, v.y, v.z};
}
bool AtRoomEye(gta4_vr_room::Vec p) {
  return g_room_eye.viewport && gta4_vr_room::Length(p - g_room_eye.left) < 0.02f;
}

class RoomEyeScope {
 public:
  RoomEyeScope(uint8_t* base, uint32_t viewport) {
    if (!viewport || viewport != g_room_eye.viewport || ReadSettings().portal_probe == 1) return;
    at_ = base + viewport + kGameplayCopy + 48;
    std::memcpy(saved_, at_, 16);
    std::memcpy(at_, g_room_eye.position, 16);
  }
  ~RoomEyeScope() {
    if (at_) std::memcpy(at_, saved_, 16);
  }
  RoomEyeScope(const RoomEyeScope&) = delete;
  RoomEyeScope& operator=(const RoomEyeScope&) = delete;

 private:
  uint8_t* at_ = nullptr;
  uint8_t saved_[16];
};

struct RoomLog {
  gta4_vr_room::TrackStats track;
  uint32_t targeted = 0;               // updates anchored at a target entity by the title (gameplay)
  uint32_t portals = 0, exterior = 0;  // portals widened; openings to the exterior among them
  float widen_max = 0.0f;
  int64_t next_ms = 0;
} g_room_log;
void RoomReport(int64_t now) {
  RoomLog& l = g_room_log;
  if (now < l.next_ms) return;
  const bool first = l.next_ms == 0;
  l.next_ms = now + 5000;
  if (!first && (l.track.frames || l.portals)) {
    const gta4_vr_room::TrackStats& t = l.track;
    __android_log_print(ANDROID_LOG_WARN, "GTA4VR",
                        "room: updates target %u anchored %u (first %u lost %u) eye-shot max %.2f m, eye in another room %u "
                        "rescans %u steps %u; shot %08X:%d eye %08X:%d; portals %u exterior %u widened max %.2f m; "
                        "cutscene %d",
                        l.targeted, t.frames, t.first, t.lost, double(t.offset_max), t.moved, t.rescans, t.steps,
                        t.shot_interior, t.shot_room, t.eye_interior, t.eye_room, l.portals, l.exterior,
                        double(l.widen_max), int(quest_cutscene::g_active.load(std::memory_order_relaxed)));
  }
  const int64_t next = l.next_ms;
  l = RoomLog{};
  l.next_ms = next;
}

void StoreRoomVec(uint8_t* base, uint32_t at, gta4_vr_room::Vec v) {
  StoreF32(base, at, v.x);
  StoreF32(base, at + 4, v.y);
  StoreF32(base, at + 8, v.z);
}
// gta4_vr_room::Track's tracker over the guest object. Guest calls use the frame below the caller's.
struct GuestTracker {
  PPCContext& ctx;
  uint8_t* base;
  uint32_t tracker;
  uint32_t vec;  // 16 bytes of guest scratch
  uint32_t stack;

  uint32_t Interior() const { return LoadU32(base, tracker + 48); }
  int32_t Room() const { return int32_t(LoadU32(base, tracker + 56)); }
  gta4_vr_room::Vec Pos() const { return RoomVec(base, tracker + 32); }
  bool Fresh() const { return base[tracker + 60] == 0; }
  // The pool handle as the title forms it (index << 8 | slot flags, sub_82518880); 0 = free slot / not in the pool.
  uint32_t Handle(uint32_t interior) const {
    const uint32_t pool = LoadU32(base, 0x82FB0594u);
    if (!GuestPtr(pool)) return 0;
    const uint32_t objects = LoadU32(base, pool), flags = LoadU32(base, pool + 4), size = LoadU32(base, pool + 8),
                   item = LoadU32(base, pool + 12);
    if (!item || interior < objects || (interior - objects) % item) return 0;
    const uint32_t index = (interior - objects) / item;
    if (index >= size || (base[flags + index] & 0x80u)) return 0;
    return 0x80000000u | index << 8 | base[flags + index];
  }
  void Call(void (*fn)(PPCContext&, uint8_t*), uint32_t r3, uint32_t r4 = 0, uint32_t r5 = 0) {
    PPCContext call = ctx;
    call.r1.u32 = stack;
    call.r3.u64 = r3;
    call.r4.u64 = r4;
    call.r5.u64 = r5;
    fn(call, base);
  }
  void Place(uint32_t interior, int32_t room, gta4_vr_room::Vec pos) {
    if (interior != Interior() || room != Room()) {
      if (interior && room > 0) {
        Call(sub_82518880, tracker, interior, uint32_t(room));
      } else {
        Call(sub_82516BD0, tracker);
      }
    }
    StoreRoomVec(base, tracker + 16, pos);
    StoreRoomVec(base, tracker + 32, pos);
  }
  void Step(gta4_vr_room::Vec pos) {
    StoreRoomVec(base, vec, pos);
    StoreF32(base, vec + 12, 0.0f);
    Call(__imp__sub_82518F68, tracker, 0, vec);
  }
  void Rescan() { base[tracker + 71] = 1; }
};
struct RoomAnchors {  // game thread; one per phase tracker
  uint32_t tracker[8] = {};
  gta4_vr_room::Anchor anchor[8];
  uint32_t turn = 0;
  gta4_vr_room::Anchor& Of(uint32_t t) {
    for (int i = 0; i < 8; ++i)
      if (tracker[i] == t) return anchor[i];
    const uint32_t i = turn++ & 7u;
    tracker[i] = t;
    anchor[i] = {};
    return anchor[i];
  }
} g_room_anchors;
}  // namespace

// For the DrawScene / GBuffer phase hooks of gta4_presentation_hooks.cpp.
void Gta4VrWithRoomEye(void (*original)(PPCContext&, uint8_t*), PPCContext& ctx, uint8_t* base) {
  const RoomEyeScope eye(base, ctx.r4.u32);
  original(ctx, base);
}
extern "C" void sub_825223A0(PPCContext& ctx, uint8_t* base) {  // the environment reflection phase
  const RoomEyeScope eye(base, ctx.r4.u32);
  __imp__sub_825223A0(ctx, base);
}

extern "C" void sub_82518F68(PPCContext& ctx, uint8_t* base) {
  const uint32_t tracker = ctx.r3.u32, target = ctx.r4.u32, position = ctx.r5.u32;
  if (!tracker || !position || !AtRoomEye(RoomVec(base, position)) || ReadSettings().portal_probe == 1) {
    __imp__sub_82518F68(ctx, base);
    return;
  }
  const int64_t now = RoomNowMs();
  gta4_vr_room::Anchor& anchor = g_room_anchors.Of(tracker);
  const uint32_t type = target ? (LoadU32(base, target + 40) >> 22) & 15u : 0u;  // 2 / 3 / 4: vehicle, ped, object
  if (type >= 2 && type <= 4 && !base[tracker + 118]) {
    anchor.valid = false;
    ++g_room_log.targeted;
    __imp__sub_82518F68(ctx, base);
  } else if (!ReadRoomSettings(now).anchor || !gta4_vr_room::Finite(g_room_eye.shot)) {
    anchor.valid = false;
    __imp__sub_82518F68(ctx, base);
  } else {
    const uint32_t frame = (ctx.r1.u32 - 512u) & ~15u;
    GuestTracker t{ctx, base, tracker, frame + 128u, frame - 256u};
    gta4_vr_room::Track(t, anchor, g_room_eye.shot, g_room_eye.left, now, g_room_log.track);
  }
  RoomReport(now);
}

// CLEAR_ROOM_FOR_VIEWPORT leaves trackers alone whose eye is outside already: the kept rooms go too.
extern "C" void sub_824EDDA8(PPCContext& ctx, uint8_t* base) {
  for (gta4_vr_room::Anchor& a : g_room_anchors.anchor) a.valid = false;
  __imp__sub_824EDDA8(ctx, base);
}

// The portal corners (4 vectors) hold the widened quad during the original.
namespace {
template <class Original>
void WithWidePortal(uint8_t* base, uint32_t portal, gta4_vr_room::Vec apex, bool exterior, Original original) {
  const float margin = AtRoomEye(apex) && ReadSettings().portal_probe != 1 ? ReadRoomSettings(RoomNowMs()).margin_m : -1.0f;
  if (margin < 0.0f) {
    original();
    return;
  }
  uint8_t saved[64];
  std::memcpy(saved, base + portal, sizeof(saved));
  gta4_vr_room::Vec c[4];
  for (uint32_t i = 0; i < 4; ++i) c[i] = RoomVec(base, portal + 16 * i);
  const float w = gta4_vr_room::PortalWiden(c, g_room_eye.left, g_room_eye.right, margin);
  gta4_vr_room::WidenPortal(c, w);
  for (uint32_t i = 0; i < 4; ++i) StoreRoomVec(base, portal + 16 * i, c[i]);
  original();
  std::memcpy(base + portal, saved, sizeof(saved));
  ++(exterior ? g_room_log.exterior : g_room_log.portals);
  g_room_log.widen_max = std::max(g_room_log.widen_max, w);
}
}  // namespace
// Clips a view volume (apex, four side planes) to a portal: r3 volume, r4 portal corners.
extern "C" void sub_8251D1A8(PPCContext& ctx, uint8_t* base) {
  WithWidePortal(base, ctx.r4.u32, RoomVec(base, ctx.r3.u32), false, [&] { __imp__sub_8251D1A8(ctx, base); });
}
// Adds an opening to the exterior to the part of the image the exterior is drawn for: r3 tracker, r4 portal corners.
extern "C" void sub_82517900(PPCContext& ctx, uint8_t* base) {
  WithWidePortal(base, ctx.r4.u32, RoomVec(base, ctx.r3.u32 + 32), true, [&] { __imp__sub_82517900(ctx, base); });
}
