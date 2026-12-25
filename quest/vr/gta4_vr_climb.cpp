// CLIMB BY HAND: a pull-up out of the water onto a platform and climbing a ladder with the hands. Rules:
// gta4_vr_climb_logic.h; guest facts: TU8 code, addresses below.
//
// LEDGE. A squeeze near the hand's height asks the game's own edge search (sub_826B34B8) around the HAND, not the body. An edge
//   in the hand = he holds it (haptic tick; swimming and sinking stop). The held hand pulled down 0.25 m = the game's climb:
//   for one call JUMP reads "just pressed" (on foot ped+576 & 2, the scripts' jump request) and the edge search hands out the
//   remembered edge. The task it makes (254, sub_826A8E18) gets "pull up" (+132 = 4) while it hangs.
// LADDER. The finder (sub_826A0D78) knows ladder ENDS within 4 m of the body; on foot it is asked twice a second, in the water on
//   a squeeze. A squeeze at the ladder starts the game's ladder task: ped+576 & 0x2000 right before sub_823CCBC8 reads it (its
//   caller sub_823CE3A8 clears it at the entry), in the water ENTER "just pressed" for one call. On the ladder (task 288,
//   sub_826A2858), while it idles (+24 == 0), the body's target height (+136) follows the hand; at the ends the game's own
//   up / down command (+32) gets him off. Both hands off = he stays on the ladder. The left stick still climbs.
//
// Cost: nothing runs away from edges and ladders but the finder (2 / s, on foot, hands tracked); the ladder and climb hooks
// belong to tasks that exist only then, and other peds leave after one compare.
//
//   VR menu COMFORT & MOVEMENT > CLIMB BY HAND (default ON); debug.gta4.vr_climb 0|1 wins.
//   logcat GTA4Climb; debug.gta4.vr_climb_probe 1 = the live guest fields once a second.
#include "gta4_vr_climb.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

#include <sys/system_properties.h>

#include <android/log.h>

#include "gta4_vr_arm_state.h"   // g_player_weapon
#include "gta4_vr_climb_grip.h"
#include "gta4_vr_climb_logic.h"
#include "gta4_vr_guest_call.h"
#include "gta4_vr_loco.h"
#include "gta4_vr_swim_logic.h"  // Rotate
#include "gta4_vr_weapon.h"      // g_shoot_hand
#include "quest_hand_inject.h"
#include "quest_head.h"
#include "quest_menu.h"

#define CLOG(...) __android_log_print(ANDROID_LOG_WARN, "GTA4Climb", __VA_ARGS__)

namespace {
using namespace gta4_quest_vr;
using namespace gta4_vr_guest;
using namespace gta4_vr_climb;

constexpr uint32_t kJump = 2352, kEnter = 2364;  // action records of the control object
constexpr uint32_t kAskLadder = 0x2000u, kAskJump = 0x2u;  // ped+576
constexpr int64_t kAskMs = 600, kTokenMs = 900, kFinderMs = 500, kPullUpMs = 6000;

// Everything below but the atomics belongs to the thread of the player's task update.
struct Edge {
  uint32_t entity = 0, vec[4] = {}, heading = 0, type = 0;  // raw guest words, as sub_826B34B8 wrote them
};
struct LadderEnds {
  bool ok = false;
  V3 top, bottom;
  int64_t ms = 0;  // searched
};
Edge g_edge;
Ledge g_ledge;
LadderEnds g_ladder;
Rungs g_rungs;
GripEdge g_grip[2];
int64_t g_token_ms = 0;   // the edge search answers with g_edge once until then
std::atomic<uint32_t> g_token_ped{0};
int64_t g_pull_ms = 0;    // our climb started
int64_t g_ask_ms = 0;     // a ladder is asked for
uint32_t g_ask_hands = 0;
int64_t g_water_ms = 0, g_foot_ms = 0, g_ladder_ms = 0;
uint32_t g_reserve = 0;
std::atomic<int64_t> g_hold_ms{0}, g_free_ms{0};

bool Enabled() {
  static std::atomic<int64_t> next{0};
  static std::atomic<bool> value{true};
  const int64_t now = NowMs();
  if (now >= next.load(std::memory_order_relaxed)) {
    next.store(now + 500, std::memory_order_relaxed);
    char text[PROP_VALUE_MAX] = {};
    value.store(__system_property_get("debug.gta4.vr_climb", text) > 0 ? text[0] != '0'
                                                                       : quest_xr::menu::Setting("climb_hand", 1) == 1,
                std::memory_order_relaxed);
  }
  return value.load(std::memory_order_relaxed);
}
bool IsPlayer(const uint8_t* base, uint32_t ped) {
  const uint32_t handle = g_player_ped.load(std::memory_order_relaxed);
  return ped && handle && ped == PedPointer(base, handle);
}
bool BodyAt(const uint8_t* base, uint32_t ped, V3* at) {
  const uint32_t m = Load(base, ped + 32);
  if (!Guest(m)) return false;
  *at = {LoadF(base, m + 48), LoadF(base, m + 52), LoadF(base, m + 56)};
  return Finite(*at);
}

void ReadHands(HandIn out[2]) {
  const quest_xr::HeadPose head = quest_xr::ReadHeadPose();
  VrHands hands;
  {
    std::lock_guard<std::mutex> lock(g_hands_mutex);
    hands = g_hands;
  }
  for (int h = 0; h < 2; ++h) {
    HandIn& o = out[h];
    o.ok = head.valid && head.hand_valid[h] && hands.valid[h];
    if (!o.ok) continue;
    const gta4_vr_swim::Vec v =
        gta4_vr_swim::Rotate(head.orientation, {head.hand_position[h][0], head.hand_position[h][1], head.hand_position[h][2]});
    o.room_y = head.position[1] + v.y;
    o.world = {hands.pos[h][0], hands.pos[h][1], hands.pos[h][2]};
    float trigger = 0.0f;
    quest_xr::GetGripTrigger(h, &o.grip, &trigger);
    o.ok = std::isfinite(o.room_y) && Finite(o.world);
  }
}
bool GateOpen(const uint8_t* base, uint32_t ped, const HandIn in[2]) {
  ClimbGate g;
  g.enabled = Enabled();
  g.first_person = g_first_person.load(std::memory_order_relaxed);
  g.control = g_player_control.load(std::memory_order_relaxed);
  g.menu = quest_xr::menu::Visible();
  g.ragdoll = Load(base, ped + 1800) == 6u;
  g.vehicle = (Load(base, ped + 572) & 0x20000000u) != 0;
  g.hands = in[0].ok || in[1].ok;
  return g.Open();
}

void Tick(int hand) { quest_xr::Pulse(hand, 0.6f, 40); }
void Reserve(uint32_t mask, int64_t now) {
  g_reserve = mask;
  g_reserved.Set(mask, now);
  // with HOLSTERS on every grip on foot / in the water is kept from the pad already; OFF: ours are not LB / RB either
  if (mask && quest_xr::menu::Setting("holsters", 1) == 0) quest_xr::SetHolsterGrip(mask);
}
uint32_t ClosedMask(const HandIn in[2]) {
  return (in[0].ok && in[0].grip > kGripOff ? 1u : 0u) | (in[1].ok && in[1].grip > kGripOff ? 2u : 0u);
}
// The scripted hands "ledge" / "ladder": their phase "pickup_*" takes the right hand to a point we publish here (in the
// body frame of quest_hand_inject.h; the script holds it kSeekAboveM higher).
int Scripted() {  // 0 real hands, 1 "ledge", 2 "ladder"
  char phase[48];
  if (!quest_xr::HandInjectPhase(phase, sizeof phase)) return 0;
  return std::strncmp(phase, "ledge:", 6) == 0 ? 1 : std::strncmp(phase, "ladder:", 7) == 0 ? 2 : 0;
}
void Seek(V3 target, const HandIn in[2]) {
  if (!in[1].ok) return;
  // the world -> body frame map from the head's yaw: the target relative to the right hand, added to the hand's own place
  float yaw = 0.0f;
  if (!gta4_vr_loco::HeadYaw(&yaw)) return;
  const quest_xr::HeadPose head = quest_xr::ReadHeadPose();
  const quest_hand_inject::Q hq{head.orientation[0], head.orientation[1], head.orientation[2], head.orientation[3]};
  const quest_hand_inject::V view{head.hand_position[1][0], head.hand_position[1][1], head.hand_position[1][2]};
  // ToLocal turned round: the hand from the neck (head + R (0, -0.10, 0.08)) in the level axes, minus the same offset
  namespace qi = quest_hand_inject;
  const qi::V neck{0.0f, -qi::kNeckDown, qi::kNeckBack};
  const qi::V level = qi::Sub(qi::Rotate(qi::Axis({0.0f, 1.0f, 0.0f}, -qi::HeadYaw(hq)), qi::Rotate(hq, qi::Sub(view, neck))),
                              qi::V{0.0f, qi::kNeckDown, -qi::kNeckBack});
  const V3 d = target - in[1].world;
  const float right = d.x * std::sin(yaw) - d.y * std::cos(yaw), ahead = d.x * std::cos(yaw) + d.y * std::sin(yaw);
  const float x = level.x + right, y = level.y + d.z - quest_hand_inject::kSeekAboveM, z = level.z - ahead;
  if (x * x + z * z < 1.0f && std::fabs(y) < 1.6f) quest_xr::HandInjectSeek(x, y, z);
}

// ---- guest calls -----------------------------------------------------------------------------------------------------
// sub_826B34B8(r3 ped, r4 matrix, r5 out entity, r6 out vec4, r7 out heading, r8 out type, f1 up, f2 down; three option
// bytes on the stack = 0, as sub_8243C668 calls it).
bool FindEdge(PPCContext& ctx, uint8_t* base, uint32_t ped, const EdgeSearch& at, Edge* out, V3* world) {
  uint32_t frame;
  bool ok;
  {
    Scratch s(ctx);
    frame = s.frame;
    std::memset(base + frame, 0, 128);
    const float rows[4][3] = {{at.ahead.y, -at.ahead.x, 0.0f}, {at.ahead.x, at.ahead.y, 0.0f}, {0.0f, 0.0f, 1.0f},
                              {at.at.x, at.at.y, at.at.z}};
    for (uint32_t r = 0; r < 4; ++r)
      for (uint32_t c = 0; c < 3; ++c) StoreF(base, frame + 16 * r + 4 * c, rows[r][c]);
    base[ctx.r1.u32 + 87] = base[ctx.r1.u32 + 95] = base[ctx.r1.u32 + 103] = 0;
    ctx.r3.u64 = ped;
    ctx.r4.u64 = frame;
    ctx.r5.u64 = frame + 64;
    ctx.r6.u64 = frame + 80;
    ctx.r7.u64 = frame + 96;
    ctx.r8.u64 = frame + 100;
    ctx.f1.f64 = at.up;
    ctx.f2.f64 = at.down;
    __imp__sub_826B34B8(ctx, base);
    ok = (ctx.r3.u32 & 0xFF) != 0;
  }
  if (!ok) return false;
  std::memcpy(&out->entity, base + frame + 64, 4);
  std::memcpy(out->vec, base + frame + 80, 16);
  std::memcpy(&out->heading, base + frame + 96, 4);
  std::memcpy(&out->type, base + frame + 100, 4);
  V3 p{LoadF(base, frame + 80), LoadF(base, frame + 84), LoadF(base, frame + 88)};
  // vehicle / ped / object: the place is in the entity's own axes
  const uint32_t entity = Load(base, frame + 64);
  const uint32_t kind = Guest(entity) ? Load(base, entity + 40) >> 22 & 15u : 0u;
  if (kind >= 2 && kind <= 4) {
    const uint32_t m = Load(base, entity + 32);
    if (!Guest(m)) return false;
    const auto row = [&](uint32_t r) { return V3{LoadF(base, m + 16 * r), LoadF(base, m + 16 * r + 4), LoadF(base, m + 16 * r + 8)}; };
    p = row(0) * p.x + row(1) * p.y + row(2) * p.z + row(3);
  }
  *world = p;
  return Finite(p);
}
bool EdgeMoves(const uint8_t* base, const Edge& e) {
  const uint32_t entity = __builtin_bswap32(e.entity);
  const uint32_t kind = Guest(entity) ? Load(base, entity + 40) >> 22 & 15u : 0u;
  return kind == 2 || kind == 3;
}
// A ladder end near the body, then the ladder's two ends in the world (sub_826A22E0: r5 top, r6 bottom, r7 byte).
bool FindLadder(PPCContext& ctx, uint8_t* base, uint32_t ped, LadderEnds* out) {
  Scratch s(ctx);
  const uint32_t frame = s.frame;
  std::memset(base + frame, 0, 64);
  ctx.r3.u64 = ped;
  ctx.r4.u64 = frame;
  ctx.r5.u64 = 1;
  sub_826A0D78(ctx, base);
  const uint32_t entity = ctx.r3.u32;
  if (!Guest(entity)) return false;
  ctx.r3.u64 = entity;
  ctx.r4.u64 = Load(base, frame);
  ctx.r5.u64 = frame + 16;
  ctx.r6.u64 = frame + 32;
  ctx.r7.u64 = frame + 48;
  sub_826A22E0(ctx, base);
  if (!(ctx.r3.u32 & 0xFF)) return false;
  out->top = {LoadF(base, frame + 16), LoadF(base, frame + 20), LoadF(base, frame + 24)};
  out->bottom = {LoadF(base, frame + 32), LoadF(base, frame + 36), LoadF(base, frame + 40)};
  return Finite(out->top) && Finite(out->bottom) && out->top.z > out->bottom.z + 0.5f;
}
void SearchLadder(PPCContext& ctx, uint8_t* base, uint32_t ped, int64_t now) {
  const bool was = g_ladder.ok;
  const V3 old = g_ladder.top;
  g_ladder.ms = now;
  g_ladder.ok = FindLadder(ctx, base, ped, &g_ladder);
  if (g_ladder.ok && (!was || Flat(old - g_ladder.top) > 0.5f))
    CLOG("ladder near: bottom %.2f %.2f %.2f top %.2f %.2f %.2f", g_ladder.bottom.x, g_ladder.bottom.y, g_ladder.bottom.z,
         g_ladder.top.x, g_ladder.top.y, g_ladder.top.z);
}

// ---- in the water and on foot ------------------------------------------------------------------------------------------
struct Wish {
  bool climb = false, ladder = false;
};
Wish Update(PPCContext& ctx, uint8_t* base, uint32_t ped, bool on_foot, int64_t now, int64_t last) {
  Wish w;
  HandIn in[2];
  ReadHands(in);
  V3 body;
  float yaw = 0.0f;
  if (now - last > 400) {  // new here: a grip that is closed already is no squeeze
    g_ledge.Reset();
    g_ladder = {};
    for (int h = 0; h < 2; ++h) g_grip[h].down = in[h].grip > kGripOff;
  }
  if (!GateOpen(base, ped, in) || !BodyAt(base, ped, &body) || !gta4_vr_loco::HeadYaw(&yaw) || gta4_vr_loco::Climbing(base, ped)) {
    g_ledge.Reset();
    g_ladder.ok = false;
    for (int h = 0; h < 2; ++h) g_grip[h].Step(in[h].ok ? in[h].grip : 0.0f);
    if (g_reserve) Reserve(0, now);
    return w;
  }
  const int scripted = Scripted();
  if ((on_foot || scripted == 2) && now - g_ladder.ms >= kFinderMs) SearchLadder(ctx, base, ped, now);
  if (scripted == 1) {  // the scripted hand: the edge in front of the body, as JUMP would find it
    static int64_t next = 0;
    static V3 edge;
    static bool found = false;
    if (g_ledge.Held()) {
      edge = g_ledge.edge;
    } else if (now >= next) {
      next = now + kFinderMs;
      EdgeSearch s;
      s.at = body, s.ahead = {std::cos(yaw), std::sin(yaw), 0.0f}, s.up = 2.25f;
      Edge raw;
      const bool was = found;
      found = FindEdge(ctx, base, ped, s, &raw, &edge);
      if (found != was) CLOG("script ledge: edge in front %d at %.2f %.2f %.2f", int(found), edge.x, edge.y, edge.z);
    }
    if (found) Seek(edge, in);
  }
  if (scripted == 2 && g_ladder.ok) {
    V3 rung = in[1].world;  // the scripted hand: the rung at chest height
    rung.z = std::clamp(body.z + 0.35f, g_ladder.bottom.z, g_ladder.top.z);
    const float t = (rung.z - g_ladder.bottom.z) / (g_ladder.top.z - g_ladder.bottom.z);
    Seek(g_ladder.bottom + (g_ladder.top - g_ladder.bottom) * t, in);
  }

  for (int h = 0; h < 2; ++h) {
    if (!g_grip[h].Step(in[h].ok ? in[h].grip : 0.0f)) continue;
    if (!on_foot && now - g_ladder.ms > 100) SearchLadder(ctx, base, ped, now);
    if (g_ladder.ok && AtLadder(in[h].world, g_ladder.top, g_ladder.bottom)) {
      g_ask_ms = now;
      g_ask_hands |= 1u << h;
      Tick(h);
      CLOG("ladder: %s hand takes it (%s) at %.2f %.2f %.2f", h ? "right" : "left", on_foot ? "on foot" : "in the water",
           in[h].world.x, in[h].world.y, in[h].world.z);
      continue;
    }
    const bool weapon = on_foot && g_player_weapon.load(std::memory_order_relaxed) > 0 &&
                        gta4_vr_weapon::g_shoot_hand.load(std::memory_order_relaxed) == h;
    if (g_ledge.pulled || !MayGrabEdge(in[h], body, yaw, on_foot, weapon)) continue;
    Edge edge;
    V3 at;
    const bool found = FindEdge(ctx, base, ped, SearchAt(in[h].world, yaw), &edge, &at);
    const bool hold = found && EdgeInHand(at, in[h].world, on_foot) && !(on_foot && EdgeMoves(base, edge));
    if (hold) {
      g_edge = edge;
      g_ledge.Grab(h, at, in[h].room_y);
      Tick(h);
    }
    if (hold || !on_foot)  // (on foot most squeezes are not meant for an edge)
      CLOG("ledge: %s hand at %.2f %.2f %.2f, edge %s %.2f %.2f %.2f type %d, body z %.2f -> %s", h ? "right" : "left", in[h].world.x,
           in[h].world.y, in[h].world.z, found ? "at" : "none", at.x, at.y, at.z, int(__builtin_bswap32(edge.type)), body.z,
           hold ? "HOLD" : "no");
  }
  for (int h = 0; h < 2; ++h)
    if (!g_grip[h].down) g_ask_hands &= ~(1u << h);

  const int hand = g_ledge.hand;
  const LedgeEvent e = g_ledge.Step(in);
  if (e == LedgeEvent::kPull) {
    w.climb = true;
    g_token_ms = now + kTokenMs;
    g_token_ped.store(ped, std::memory_order_relaxed);
    g_pull_ms = now;
    Tick(hand);
    CLOG("ledge: pulled down -> climb");
  } else if (e == LedgeEvent::kLost) {
    CLOG("ledge: let go");
  }
  w.ladder = now - g_ask_ms < kAskMs && g_ask_hands != 0;

  uint32_t near = 0;
  if (g_ladder.ok)
    for (int h = 0; h < 2; ++h)
      if (in[h].ok && AtLadder(in[h].world, g_ladder.top, g_ladder.bottom)) near |= 1u << h;
  const uint32_t held = g_ask_hands | (g_ledge.Held() ? 1u << g_ledge.hand : 0u);
  const uint32_t mask = NextReserved(g_reserve, near, ClosedMask(in), held);
  if (mask || g_reserve) Reserve(mask, now);
  if (g_ledge.Held() && !on_foot) g_hold_ms.store(now, std::memory_order_relaxed);

  static int64_t next_log = 0;
  if ((held || near) && now >= next_log) {
    next_log = now + 1000;
    CLOG("state %s: held %x near %x reserved %x grips %.1f %.1f room y %.2f %.2f pull %.2f edge %.2f %.2f %.2f body %.2f %.2f %.2f",
         on_foot ? "foot" : "water", held, near, mask, in[0].grip, in[1].grip, in[0].room_y, in[1].room_y,
         g_ledge.Held() ? g_ledge.room_y - in[g_ledge.hand].room_y : 0.0f, g_ledge.edge.x, g_ledge.edge.y, g_ledge.edge.z,
         body.x, body.y, body.z);
  }
  return w;
}
}  // namespace

namespace gta4_vr_climb {
bool Probe(int64_t* next) {
  static std::atomic<int64_t> read{0};
  static std::atomic<bool> on{false};
  const int64_t now = NowMs();
  if (now >= read.load(std::memory_order_relaxed)) {
    read.store(now + 500, std::memory_order_relaxed);
    char text[PROP_VALUE_MAX] = {};
    on.store(__system_property_get("debug.gta4.vr_climb_probe", text) > 0 && text[0] == '1', std::memory_order_relaxed);
  }
  if (!on.load(std::memory_order_relaxed) || now < *next) return false;
  *next = now + 1000;
  return true;
}
bool Holding() { return NowMs() - g_hold_ms.load(std::memory_order_relaxed) < 200; }
bool HandsFree() { return NowMs() - g_free_ms.load(std::memory_order_relaxed) < 200; }

WaterPress WaterBefore(PPCContext& ctx, uint8_t* base, uint32_t ped) {
  WaterPress press;
  if (!IsPlayer(base, ped)) return press;
  const int64_t now = NowMs(), last = g_water_ms;
  g_water_ms = now;
  const Wish w = Update(ctx, base, ped, false, now, last);
  if (!w.climb && !w.ladder) return press;
  uint32_t control = 0;
  {
    Scratch s(ctx);
    ctx.r3.u64 = ped;
    sub_823CF688(ctx, base);
    control = ctx.r3.u32;
  }
  if (!Guest(control)) return press;
  press.record = control + (w.climb ? kJump : kEnter);  // {polarity, _, now, before}: pressed now, not before
  std::memcpy(&press.kept, base + press.record, 4);
  base[press.record + 2] = uint8_t(~base[press.record]);
  base[press.record + 3] = base[press.record];
  return press;
}
void WaterAfter(uint8_t* base, const WaterPress& press) {
  if (press.record) std::memcpy(base + press.record, &press.kept, 4);
}
}  // namespace gta4_vr_climb

// The edge search. Our one-shot answer for the climb the player's hands asked for; everybody else: the game's.
extern "C" void sub_826B34B8(PPCContext& ctx, uint8_t* base) {
  const uint32_t ped = g_token_ped.load(std::memory_order_relaxed);
  if (!ped || ctx.r3.u32 != ped) {
    __imp__sub_826B34B8(ctx, base);
    return;
  }
  g_token_ped.store(0, std::memory_order_relaxed);
  if (NowMs() > g_token_ms || !ctx.r5.u32 || !ctx.r6.u32 || !ctx.r7.u32 || !ctx.r8.u32) {
    __imp__sub_826B34B8(ctx, base);
    return;
  }
  std::memcpy(base + ctx.r5.u32, &g_edge.entity, 4);
  std::memcpy(base + ctx.r6.u32, g_edge.vec, 16);
  std::memcpy(base + ctx.r7.u32, &g_edge.heading, 4);
  std::memcpy(base + ctx.r8.u32, &g_edge.type, 4);
  ctx.r3.u64 = 1;
  CLOG("ledge: the game climbs the held edge");
}

// The player's on-foot update (r3 = task, r4 = ped): reads the jump / ladder requests of ped+576.
extern "C" void sub_823CCBC8(PPCContext& ctx, uint8_t* base) {
  const uint32_t ped = ctx.r4.u32;
  if (IsPlayer(base, ped)) {
    const int64_t now = NowMs(), last = g_foot_ms;
    g_foot_ms = now;
    if (Enabled()) {
      const Wish w = Update(ctx, base, ped, true, now, last);
      if (w.climb) Store(base, ped + 576, Load(base, ped + 576) | kAskJump);
      if (w.ladder) Store(base, ped + 576, Load(base, ped + 576) | kAskLadder);
    }
    static int64_t probe = 0;
    if (Probe(&probe))
      CLOG("probe foot p572 %08x p576 %08x p580 %08x p620 %08x ladders allowed %u jump blocked %u ladder entity %08x index %d "
           "heading %.2f near %d",
           Load(base, ped + 572), Load(base, ped + 576), Load(base, ped + 580), Load(base, ped + 620), base[0x82AA1B0Cu],
           base[0x831D4DD4u], Load(base, 0x830CAAF4u), int(Load(base, 0x82AAFB40u)), LoadF(base, 0x830CAAF8u), int(g_ladder.ok));
  }
  __imp__sub_823CCBC8(ctx, base);
}

// The climb itself (task 254, r3 = task, r4 = ped). Our pull asks for the whole way up, not for hanging there.
extern "C" void sub_826A8E18(PPCContext& ctx, uint8_t* base) {
  const uint32_t task = ctx.r3.u32, ped = ctx.r4.u32;
  if (IsPlayer(base, ped)) {
    const int64_t now = NowMs();
    if (g_pull_ms && now - g_pull_ms < kPullUpMs && Load(base, task + 20) == 2u) {
      HandIn in[2];
      ReadHands(in);
      const bool open = !ClosedMask(in);
      // no room above: he hangs there; opening both hands lets go
      Store(base, task + 132, open && now - g_pull_ms > 2000 ? 3u : 4u);
    }
    static int64_t probe = 0;
    if (Probe(&probe))
      CLOG("probe climb state %u command %u handhold %.2f %.2f %.2f heading %.2f entity %08x anim %u flags %02x offset %.2f %.2f %.2f",
           Load(base, task + 20), Load(base, task + 132), LoadF(base, task + 32), LoadF(base, task + 36), LoadF(base, task + 40),
           LoadF(base, task + 48), Load(base, task + 100), Load(base, task + 116), base[task + 137], LoadF(base, task + 64),
           LoadF(base, task + 68), LoadF(base, task + 72));
  }
  __imp__sub_826A8E18(ctx, base);
}

// On a ladder (task 288, r3 = task, r4 = ped).
extern "C" void sub_826A2858(PPCContext& ctx, uint8_t* base) {
  const uint32_t task = ctx.r3.u32, ped = ctx.r4.u32;
  if (!IsPlayer(base, ped)) {
    __imp__sub_826A2858(ctx, base);
    return;
  }
  const int64_t now = NowMs(), last = g_ladder_ms;
  g_ladder_ms = now;
  static uint32_t cycles = 0;
  static float climbed = 0.0f;
  if (now - last > 500) {  // a new climb: the hands that asked for it still hold
    g_rungs.Begin(now - g_ask_ms < 8000 ? g_ask_hands : 0u);
    g_ask_hands = 0;
    g_ask_ms = 0;
    cycles = 0;
    climbed = 0.0f;
  }
  HandIn hands[2];
  ReadHands(hands);
  RungOut out;
  const uint32_t state = Load(base, task + 24);
  const bool open = GateOpen(base, ped, hands);
  if (open) {
    RungIn in;
    in.ready = state == 0 && base[task + 200] == 0 && Load(base, task + 96) != 0;
    in.dt = std::clamp(float(now - last) * 0.001f, 0.0f, 0.1f);
    in.z = LoadF(base, task + 136);
    in.top = {LoadF(base, task + 48), LoadF(base, task + 52), LoadF(base, task + 56)};
    in.bottom = {LoadF(base, task + 64), LoadF(base, task + 68), LoadF(base, task + 72)};
    in.exit_z = LoadF(base, task + 152);
    in.can_exit = base[task + 203] != 0;
    in.hand[0] = hands[0];
    in.hand[1] = hands[1];
    V3 body;
    const bool have_body = BodyAt(base, ped, &body);
    // the target may not run away from the body (the game gives the ladder up at 1.25 m)
    if (have_body && std::fabs(in.z - body.z) > 0.6f) in.ready = false;
    out = g_rungs.Step(in);
    for (int h = 0; h < 2; ++h)
      if (out.grabbed >> h & 1u) Tick(h);
    if (out.move) {
      const V3 at = OnLadder(out.z, {LoadF(base, task + 176), LoadF(base, task + 180), 0.0f}, in.top, in.bottom);
      climbed += out.z - in.z;
      StoreF(base, task + 128, at.x);
      StoreF(base, task + 132, at.y);
      StoreF(base, task + 136, at.z);
    }
    if (out.command) Store(base, task + 32, uint32_t(out.command));
    cycles += out.grabbed != 0;
    if (in.ready) g_free_ms.store(now, std::memory_order_relaxed);
    static int64_t next_log = 0;
    if (now >= next_log) {
      next_log = now + 1000;
      CLOG("state ladder: game %u held %x driver %d z %.2f (body %.2f) bottom %.2f top %.2f exit %.2f%s command %d grabs %u climbed %.2f "
           "room y %.2f %.2f",
           state, g_rungs.held, g_rungs.driver, out.move ? out.z : in.z, have_body ? body.z : 0.0f, in.bottom.z, in.top.z, in.exit_z,
           in.can_exit ? "" : " (none)", out.command, cycles, climbed, hands[0].room_y, hands[1].room_y);
    }
  } else {
    g_rungs.Begin(0);
  }
  Reserve(open ? 3u : 0u, now);  // no holsters on a ladder
  static int64_t probe = 0;
  if (Probe(&probe))
    CLOG("probe ladder state %u command %u result %u target %.2f %.2f %.2f get off %.2f %.2f %.2f step z %.2f height %.2f base %.2f %.2f "
         "off at top %u first %u anim %08x",
         state, Load(base, task + 32), Load(base, task + 28), LoadF(base, task + 128), LoadF(base, task + 132), LoadF(base, task + 136),
         LoadF(base, task + 144), LoadF(base, task + 148), LoadF(base, task + 152), LoadF(base, task + 164), LoadF(base, task + 168),
         LoadF(base, task + 176), LoadF(base, task + 180), base[task + 203], base[task + 200], Load(base, task + 96));
  __imp__sub_826A2858(ctx, base);
}
