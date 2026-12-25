// PHONE IN THE HAND IN A VEHICLE: see gta4_vr_car_phone.h.
//
// Hook sub_823D1CE0 = CPlayerPed's per-frame update (vtable 0x82015284 + 112, gta4_recomp.25.cpp:3771; r3 = ped): the phase
// the on-foot task gives its phone in. The calls are the tail of sub_823CA860 (gta4_recomp.24.cpp:54473-54600).
//
// It also tells the pad where the player is (quest_car_pad.h: phone and radio on X / the right stick).
//   debug.gta4.vr_car_phone 0|1, debug.gta4.vr_car_pad 0|1 (default 1); logcat GTA4CarPhone (events, and 1 line / s while the phone is up in a vehicle).
#include "gta4_vr_car_phone.h"

#include <cstdlib>

#include <sys/system_properties.h>

#include <android/log.h>

#include "gta4_vr_guest_call.h"
#include "quest_car_pad.h"
#include "quest_head.h"
#include "quest_menu.h"

#define PLOG(...) __android_log_print(ANDROID_LOG_WARN, "GTA4CarPhone", __VA_ARGS__)

namespace {
using namespace gta4_quest_vr;
using gta4_vr_guest::Guest;
using gta4_vr_guest::Load;
using gta4_vr_guest::LoadS16;
namespace cp = gta4_vr_carphone;

constexpr uint32_t kCreated = 0x831D4DD4u, kOffscreen = 0x831D534Cu;     // u8
constexpr uint32_t kCutState = 0x82B977F0u, kCutPrep = 0x82B977FCu;      // u32
constexpr uint32_t kCamera = 0x831D534Eu;                                // u8 x 2: CELL_CAM_ACTIVATE (sub_82147538)
constexpr uint32_t kRingtone = 3168;                                     // ped+, u8: 255 = not ringing
constexpr uint32_t kModelStore = 0x82B58604u;                            // r4 of sub_821D0310 / sub_821D00F0
constexpr uint32_t kSlotMgr = 640, kHandObj = 660;                       // ped+; mgr+20 = the hand object
constexpr uint32_t kSavedSlot = 12, kNoSlot = 11;                        // mgr+12: the slot sub_823D6CC0 borrowed
constexpr uint32_t kTypeObject = 46;

// The thread of the player's update only.
uint32_t g_ped = 0;
bool g_given = false;
int g_gives = 0;
int64_t g_retry_ms = 0, g_load_ms = 0, g_log_ms = 0;

using GuestFn = void (*)(PPCContext&, uint8_t*);
uint32_t Call(PPCContext& ctx, uint8_t* base, GuestFn fn, uint32_t r3, uint32_t r4 = 0, uint32_t r5 = 0, uint32_t r6 = 0) {
  gta4_vr_guest::Scratch s(ctx);
  ctx.r3.u64 = r3;
  ctx.r4.u64 = r4;
  ctx.r5.u64 = r5;
  ctx.r6.u64 = r6;
  fn(ctx, base);
  return ctx.r3.u32;
}

bool g_pad_on = true;
bool Enabled() {
  static int64_t next = 0;
  static bool on = true;
  const int64_t now = cp::NowMs();
  if (now >= next) {
    next = now + 500;
    char text[PROP_VALUE_MAX] = {};
    on = __system_property_get("debug.gta4.vr_car_phone", text) <= 0 || text[0] != '0';
    g_pad_on = __system_property_get("debug.gta4.vr_car_pad", text) <= 0 || text[0] != '0';
  }
  return on;
}
bool Listed(PPCContext& ctx, uint8_t* base, uint32_t ped, uint32_t task) {  // as IS_CHAR_SITTING_IN_ANY_CAR (sub_825BC980)
  const uint32_t intel = Load(base, ped + 540);
  return Guest(intel) && (Call(ctx, base, sub_82159078, intel + 736, task) & 0xFF) != 0;
}
bool Running(PPCContext& ctx, uint8_t* base, uint32_t ped, uint32_t task) {
  const uint32_t intel = Load(base, ped + 540);
  return Guest(intel) && Call(ctx, base, sub_82158F28, intel + 68, task) != 0;
}
bool Held(PPCContext& ctx, uint8_t* base, uint32_t ped) {
  return Guest(Load(base, ped + kHandObj)) && (Call(ctx, base, sub_8215C548, ped) & 0xFF) != 0;
}
uint32_t CurrentType(const uint8_t* base, uint32_t ped) {  // mgr+0 = slot; mgr+36 + 8 * slot = weapon type
  const uint32_t slot = Load(base, ped + kSlotMgr);
  return slot < kNoSlot ? Load(base, ped + kSlotMgr + 36 + 8 * slot) : 0;
}
int PhoneModel(PPCContext& ctx, uint8_t* base, uint32_t ped) {  // vtable+280 (sub_823D2F90: *(ped+3536))
  const uint32_t vt = Load(base, ped), fn = Guest(vt) ? Load(base, vt + 280) : 0;
  if (!Guest(fn)) return -1;
  gta4_vr_guest::Scratch s(ctx);
  ctx.r3.u64 = ped;
  REX_CALL_INDIRECT_FUNC(fn);
  return ctx.r3.s32;
}

void Remove(PPCContext& ctx, uint8_t* base, uint32_t ped, const char* why) {
  Call(ctx, base, sub_823D7838, ped + kSlotMgr);  // deletes the object, gives the borrowed slot and the weapon back
  g_given = false;
  PLOG("remove (%s): hand object now %08X weapon type %u", why, Load(base, ped + kHandObj), CurrentType(base, ped));
}

void Give(PPCContext& ctx, uint8_t* base, uint32_t ped, int64_t now) {
  if (g_gives >= cp::kMaxGives || now < g_retry_ms) return;
  const int model = PhoneModel(ctx, base, ped);
  if (model < 0) {
    if (!g_gives++) PLOG("no phone model");
    return;
  }
  const uint32_t store = Load(base, kModelStore);
  if (!(Call(ctx, base, sub_821D0310, uint32_t(model), store) & 0xFF)) {
    if (!g_load_ms) g_load_ms = now;
    Call(ctx, base, sub_821D00F0, uint32_t(model), store, 8);  // every frame until loaded, as the on-foot task
    if (now - g_load_ms > 3000) {
      g_load_ms = now;
      PLOG("model %d still not loaded after 3 s", model);
    }
    return;
  }
  g_load_ms = 0;
  const uint32_t weapon = CurrentType(base, ped);
  ++g_gives;
  Call(ctx, base, sub_823D6CC0, ped + kSlotMgr, kTypeObject, 1);
  const uint32_t ok = Call(ctx, base, sub_823D7D10, ped + kSlotMgr, ped, uint32_t(model), 0);
  const uint32_t obj = Load(base, ped + kHandObj);
  g_given = true;
  if (!ok || !Guest(obj)) {  // no object: never leave the weapon slot borrowed
    Remove(ctx, base, ped, "create failed");
    g_retry_ms = now + 500;
    return;
  }
  gta4_vr_guest::Store(base, obj + 528, Load(base, obj + 528) | 0x20u);
  PLOG("give #%d: object %08X model %d kind %d (weapon type %u put away)", g_gives, obj, model,
       LoadS16(base, obj + 482) & 15, weapon);
  if (g_gives == cp::kMaxGives) PLOG("given %d times in one opening: no more until the phone closes", g_gives);
}

void PlayerFrame(PPCContext& ctx, uint8_t* base, uint32_t ped) {
  if (ped != g_ped) {  // another player ped (load, episode, respawn): the old one took its object with it
    g_ped = ped;
    g_given = false;
    g_gives = 0;
    g_retry_ms = g_load_ms = 0;
    cp::g_prop.store(0, std::memory_order_relaxed);
  }
  const bool vehicle = (Load(base, ped + 572) & 0x20000000u) != 0 && Load(base, ped + 2688) != 0;
  const bool up = base[kCreated] != 0 && base[kOffscreen] == 0;
  if (!up) g_gives = 0;
  const bool enabled = Enabled(), first_person = g_first_person.load(std::memory_order_relaxed);
  // IS_PED_DOING_DRIVEBY in any seat (g_driver_driveby is the driver's only)
  const bool drive_by =
      vehicle && (Call(ctx, base, sub_825BE1A8, g_player_ped.load(std::memory_order_relaxed)) & 0xFF) != 0;
  const bool camera = up && (base[kCamera] | base[kCamera + 1]) != 0;
  const bool call = up && (Running(ctx, base, ped, 1600) || Running(ctx, base, ped, 965));
  const bool seated = vehicle && !Listed(ctx, base, ped, 734) && !Listed(ctx, base, ped, 738);
  uint32_t pad = 0;
  if (g_pad_on && g_player_control.load(std::memory_order_relaxed)) {
    namespace q = quest_car_pad;
    pad = (seated ? q::kVehicle : 0u) | (up ? q::kPhoneUp : 0u) | (up && !call ? q::kPhoneMenu : 0u) |
          (drive_by ? q::kDriveBy : 0u) | (camera ? q::kPhoneCam : 0u) |
          (base[ped + kRingtone] != 255 ? q::kRinging : 0u) |
          (first_person && quest_xr::menu::Setting("car_view", 0) != 1 ? q::kRadio : 0u);
  }
  quest_xr::SetCarPad(pad);
  static uint32_t logged_pad = ~0u;
  if (pad != logged_pad) PLOG("pad %02X (vehicle 1 phone 2 menu 4 drive-by 8 radio 10 camera 20 ringing 40)", pad);
  logged_pad = pad;
  cp::g_call.store(call && vehicle, std::memory_order_relaxed);
  if (up && !vehicle && enabled && first_person && !camera && Held(ctx, base, ped))
    cp::g_foot_ms.store(cp::NowMs(), std::memory_order_relaxed);  // on foot the on-screen phone stuck out of the corner too
  if (!g_given && !(vehicle && (up || Load(base, ped + kHandObj)))) {
    cp::g_prop.store(0, std::memory_order_relaxed);
    return;
  }
  const int64_t now = cp::NowMs();
  cp::In in;
  in.seated = seated;
  in.phone_up = up;
  const uint32_t state = Load(base, ped + 2500);  // 1 / 2: injured / dead (gta4_recomp.25.cpp:4634-4647)
  in.blocked = !enabled || drive_by || state == 1 || state == 2 ||
               Load(base, kCutState) != 0 || Load(base, kCutPrep) != 0;
  in.call_task = call || (!up && (Running(ctx, base, ped, 1600) || Running(ctx, base, ped, 965)));
  if (g_given && Load(base, ped + kSlotMgr + kSavedSlot) == kNoSlot) g_given = false;  // the game removed it itself
  in.held = Held(ctx, base, ped);
  in.given = g_given;
  in.borrowed = Load(base, ped + kSlotMgr + kSavedSlot) != kNoSlot;
  in.type46 = CurrentType(base, ped) == kTypeObject;
  switch (cp::Decide(in)) {
    case cp::kGive: Give(ctx, base, ped, now); break;
    case cp::kRemove:
      Remove(ctx, base, ped, !up ? "phone closed" : !in.seated ? "not seated" : in.blocked ? "blocked" : "lost");
      break;
    case cp::kAdopt:
      g_given = true;
      PLOG("adopt: object %08X was in the hand already", Load(base, ped + kHandObj));
      break;
    case cp::kNone: break;
  }
  const bool held = in.seated && enabled && Held(ctx, base, ped);
  cp::g_prop.store(held ? Load(base, ped + kHandObj) : 0, std::memory_order_relaxed);
  cp::g_frame_ms.store(now, std::memory_order_relaxed);
  if (in.seated && up && enabled) cp::g_up_ms.store(now, std::memory_order_relaxed);
  if ((up || held) && now >= g_log_ms) {
    g_log_ms = now + 1000;
    const uint32_t obj = Load(base, ped + kHandObj);
    PLOG("up %d seated %d blocked %d call %d | held %d given %d obj %08X model %d | shown %d hand %.1f cm drift %.1f mm "
         "f620 %d f36 %08X | screens %u hud skipped %u | vehicle kind %d driver %d fp %d",
         int(up), int(in.seated), int(in.blocked), int(in.call_task), int(held), int(g_given), obj,
         Guest(obj) ? LoadS16(base, obj + 46) : -1, int(cp::Shown()), cp::g_hand_cm.load(std::memory_order_relaxed),
         cp::g_drift_mm.exchange(0.0f, std::memory_order_relaxed), int((Load(base, ped + 620) & 0x80u) != 0),
         Guest(obj) ? Load(base, obj + 36) : 0u, cp::g_screens.exchange(0, std::memory_order_relaxed),
         cp::g_hud_skips.exchange(0, std::memory_order_relaxed), g_vehicle_kind.load(std::memory_order_relaxed),
         int(g_is_driver.load(std::memory_order_relaxed)), int(g_first_person.load(std::memory_order_relaxed)));
  }
}
}  // namespace

extern "C" void sub_823D1CE0(PPCContext& ctx, uint8_t* base) {
  const uint32_t ped = ctx.r3.u32;
  __imp__sub_823D1CE0(ctx, base);
  const uint32_t handle = g_player_ped.load(std::memory_order_relaxed);
  if (ped && handle && ped == PedPointer(base, handle)) PlayerFrame(ctx, base, ped);
}
