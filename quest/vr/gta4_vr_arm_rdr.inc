// RDR1 VR's on-foot arm / hand / finger IK in the player's skeleton update. Included by gta4_vr_ik.cpp INSIDE its
// anonymous namespace, before ApplyArmIk (uses g_ik_applied / g_ik_stat).
// Pure logic: gta4_vr_arm_body.h (glue) + gta4_vr_arm_ik.h (RDR1 VrArmIk.h verbatim).
//
// Switch: VR menu WORLD > ARM IK (CLASSIC / RDR1; the row's index 0 in quest_menu.cpp is the ONLY default, OFF);
// debug.gta4.vr_arm_rdr 0/1, when set, wins. Sub-switches (defaults in gta4_vr_arm_body.h ArmRdrConfig, RDR1 values):
// debug.gta4.vr_arm_fingers, vr_arm_clavicle, vr_arm_stretch_cm, vr_arm_roll (percent), vr_arm_dry,
// vr_arm_finger_ms (finger mode blend), vr_arm_left_native (two-handed weapon: left fingers = the animation's).
// OFF, or any refusal (pointers, r5 != skeleton+20, rig, vehicle, every solve job failed): ArmRdrFoot returns false and
// ApplyArmIk runs its classic path unchanged for that update. Log tag GTA4Arm: the rig (with ids / parents) once per
// skeleton / id set, a 5 s summary with refusal and drift counters.
// (debug.gta4.vr_arm_rdr_car, 0 default): ArmRdrCar poses one DRIVING arm through PoseArm from the wheel
// logic's hand and weight (ApplyArmIk's car loop, one line); false = that arm's classic car solve, byte-identical.
// (debug.gta4.vr_arm_gates, 1 default): RDR1's arm gates (gta4_vr_arm_body.h kArmGateMask) close the on-foot gate ->
// the arms ramp out to the animation over 0.2 s (RDR1 rampS) and stay the animation's while closed.
// step 7W (debug.gta4.vr_head_lock; unset = ON with CAMERA BODY since EYE; only with vr_arm_rdr 1):
// RDR1's head lock moves the drawn body under the HMD eye (gta4_vr_head_lock.inc, group "lock" of the summary). WP
// (debug.gta4.vr_arm_wprobe, 0 default, only with vr_arm_rdr 1): weapon / aim probe, LOG ONLY (group "wprobe"; WP2
// fields w2o mean, wax, l2w, drift6).
// / F1 (all 0 by default, only with vr_arm_rdr 1; every refusal = the free target / the animation as before):
// debug.gta4.vr_arm_aim 1/2 (step 6 Derived right wrist, gta4_vr_arm_aim.h;
// vr_arm_aim_axes, vr_arm_aim_pitch_deg, vr_arm_aim_roll_deg), vr_arm_2h (step 8 SupportGate + 8B left target + the LB
// mask, gta4_vr_arm_support.h), vr_arm_2h_aim (two-hand bend), vr_arm_fake "<mm>[,<hz>[,<deg>]]" (F1: the right wrist
// target circles around the animated wrist; nobody in the headset needed). Groups "aim", "2h", "wfake".
// IK4 (debug.gta4.vr_arm_wfollow 0 default, only with vr_arm_rdr 1): the weapon placement (sub_823270D0 and
// sub_823D6EE8 hooks) measured (1) or moved onto our right wrist (2: first site,
// 3: both): gta4_vr_arm_wfollow.h / .inc, groups "wfollow" and "wfd6" (own "rdr foot ext" lines); "wfollow" also carries the hook B groundwork counters (right-arm chain drift by
// the aim task; count only).

namespace armrdr = gta4_vr_armrdr;

// Extra groups of the 5 s summary, "" while their switch is off and their counters are 0. Each non-empty group goes on
// its own "rdr foot ext" line (gta4_vr_arm_log.h: logcat cuts a message at 1023 characters); with every switch off only
// the base line is printed, byte for byte the previous one. Defined in gta4_vr_head_lock.inc (step 7W).
void ArmRdrLockLog(char* out, size_t n);

struct ArmRdrSettings {
  bool on = false;
  armrdr::ArmRdrConfig cfg;
};

int64_t ArmRdrNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
int ArmRdrProp(const char* name, int fallback) {
  char text[PROP_VALUE_MAX] = {};
  return __system_property_get(name, text) > 0 ? std::atoi(text) : fallback;
}
// The text of a property ("" = not set).
void ArmRdrPropText(const char* name, char (&text)[PROP_VALUE_MAX]) {
  text[0] = 0;
  if (__system_property_get(name, text) <= 0) text[0] = 0;
}
// Re-read every 500 ms (skeleton thread).
const ArmRdrSettings& ReadArmRdrSettings() {
  static ArmRdrSettings s;
  static int64_t next = 0;
  const int64_t now = ArmRdrNowMs();
  if (now >= next) {
    next = now + 500;
    const int prop = ArmRdrProp("debug.gta4.vr_arm_rdr", -1);
    // WPN (docs VR_PARITY "WPN", gta4_vr_weapon_aim.h ArmIkOn): WEAPON AIM RDR1 switches the RDR1 arm IK on (the weapon
    // in the VR hand, never the animated hand aiming at the centre); debug.gta4.vr_arm_rdr, when set, still wins.
    {
      const int row = quest_xr::menu::Setting("arm_ik", 0);
      const int wmode = gta4_vr_weapon::g_mode.load(std::memory_order_relaxed);
      s.on = gta4_vr_weapon::ArmIkOn(prop, row, wmode);
      static int last = -1;
      const int forced = prop < 0 && row == 0 && wmode == gta4_vr_weapon::kRdr1;
      if (forced != last)
        __android_log_print(ANDROID_LOG_WARN, "GTA4Arm", "WPN arm ik: %s (menu ARM IK %d, prop %d, WEAPON AIM %s)",
                            forced ? "RDR1 forced by WEAPON AIM RDR1" : "as set", row, prop,
                            gta4_vr_weapon::ModeName(wmode));
      last = forced;
    }
    const armrdr::ArmRdrConfig d;
    s.cfg = d;
    s.cfg.fingers = ArmRdrProp("debug.gta4.vr_arm_fingers", d.fingers ? 1 : 0) != 0;
    s.cfg.clavicle = ArmRdrProp("debug.gta4.vr_arm_clavicle", d.clavicle ? 1 : 0) != 0;
    s.cfg.stretch_cm = float(std::clamp(ArmRdrProp("debug.gta4.vr_arm_stretch_cm", int(d.stretch_cm)), 0, 30));
    s.cfg.roll = float(std::clamp(ArmRdrProp("debug.gta4.vr_arm_roll", int(d.roll * 100.0f + 0.5f)), 0, 100)) * 0.01f;
    s.cfg.dry = ArmRdrProp("debug.gta4.vr_arm_dry", d.dry ? 1 : 0) != 0;
    s.cfg.finger_blend_s =
        float(std::clamp(ArmRdrProp("debug.gta4.vr_arm_finger_ms", int(d.finger_blend_s * 1000.0f + 0.5f)), 0, 1000)) *
        0.001f;
    s.cfg.left_native = ArmRdrProp("debug.gta4.vr_arm_left_native", d.left_native ? 1 : 0) != 0;
    s.cfg.car = ArmRdrProp("debug.gta4.vr_arm_rdr_car", d.car ? 1 : 0) != 0;
    s.cfg.gates = ArmRdrProp("debug.gta4.vr_arm_gates", d.gates ? 1 : 0) != 0;
    // VR bug 1: the knock-down release (1 default = fixed) and its hold after the last frame.
    s.cfg.knock = ArmRdrProp("debug.gta4.vr_arm_knock", d.knock ? 1 : 0) != 0;
    s.cfg.knock_hold_ms = std::clamp(ArmRdrProp("debug.gta4.vr_arm_knock_ms", d.knock_hold_ms), 0, 2000);
    // Step 7W; EYE: unset = ON with CAMERA BODY (RDR1 lockWant cameraBody, Config::lock true)
    s.cfg.head_lock = ArmRdrProp("debug.gta4.vr_head_lock",
                                 gta4_vr_bodyeye::HeadLockDefault(gta4_vr_bodyeye::g_body.load(std::memory_order_relaxed))
                                     ? 1 : 0) != 0;
    s.cfg.wprobe = ArmRdrProp("debug.gta4.vr_arm_wprobe", d.wprobe ? 1 : 0) != 0;        // WP (log only)
    //  / F1, all 0 by default.
    // C2 WEAPON AIM RDR1 (gta4_vr_weapon_aim.h ArmAim): step 6 = 1 unless debug.gta4.vr_arm_aim is set (GAME: as before).
    const int weapon_mode = gta4_vr_weapon::g_mode.load(std::memory_order_relaxed);
    {
      char text[PROP_VALUE_MAX];
      ArmRdrPropText("debug.gta4.vr_arm_aim", text);
      s.cfg.aim = std::clamp(gta4_vr_weapon::ArmAim(weapon_mode, text[0] != 0, text[0] ? std::atoi(text) : d.aim), 0, 2);
    }
    s.cfg.aim_pitch_deg = float(std::clamp(ArmRdrProp("debug.gta4.vr_arm_aim_pitch_deg", int(d.aim_pitch_deg)), -45, 45));
    s.cfg.aim_roll_deg = float(std::clamp(ArmRdrProp("debug.gta4.vr_arm_aim_roll_deg", int(d.aim_roll_deg)), -45, 45));
    // WPN P4: VR menu TWO HAND AIM (default ON = RDR1 VrSettings.h:88) is the default of both step 8 props.
    {
      const int two_row = std::clamp(quest_xr::menu::Setting("two_hand", 1), 0, 1);
      s.cfg.two_hand = ArmRdrProp("debug.gta4.vr_arm_2h", two_row) != 0;
      s.cfg.two_hand_aim = ArmRdrProp("debug.gta4.vr_arm_2h_aim", two_row) != 0;
      s.cfg.sup_anchor = ArmRdrProp("debug.gta4.vr_arm_sup_anchor", 1) != 0;  // (RDR1 gun-anchored)
      s.cfg.sup_grip = ArmRdrProp("debug.gta4.vr_arm_sup_grip", 1) != 0;      // vr-fixw item 1 (RDR1 holding grip)
    }
    {
      char text[PROP_VALUE_MAX];
      ArmRdrPropText("debug.gta4.vr_arm_aim_axes", text);
      gta4_vr_armaim::ParseAxisTable(text, &s.cfg.aim_axes);
      // C2: the measured barrel axes (step 6's auto placement for a type without a barrel + up entry), RDR1 only.
      for (int t = 0; t < armrdr::AimAxisTable::kTypes; ++t)
        s.cfg.aim_axes.auto_barrel[t] = int8_t(weapon_mode == gta4_vr_weapon::kRdr1
                                                   ? gta4_vr_weapon::g_auto_axis[t].load(std::memory_order_relaxed)
                                                   : 0);
      ArmRdrPropText("debug.gta4.vr_arm_fake", text);
      const gta4_vr_armaim::FakeCfg f = gta4_vr_armaim::ParseFake(text);
      s.cfg.fake_mm = f.mm;
      s.cfg.fake_hz = f.hz;
      s.cfg.fake_deg = f.deg;
    }
    // IK4 (wfollow) + hook B (gta4_vr_arm_hookb.h), all 0 by default. VR menu AIM ARM (gta4_vr_aim_arm_menu.h; GAME =
    // these props as before): HAND / HAND RIGID = hookb 4, how 0 / 1, when 2, wfollow 3 while ALL four props are empty
    // and the RDR1 arm IK is on; any set prop -> the four props as before (the menu ignored). Hot (500 ms).
    {
      namespace am = gta4_vr_aimarm;
      const auto read_prop = [](const char* name) {
        char text[PROP_VALUE_MAX];
        ArmRdrPropText(name, text);
        am::Prop p;
        p.set = text[0] != 0;
        p.value = p.set ? std::atoi(text) : 0;
        return p;
      };
      am::Props p;
      p.hookb = read_prop("debug.gta4.vr_arm_hookb");
      p.how = read_prop("debug.gta4.vr_arm_hookb_how");
      p.when = read_prop("debug.gta4.vr_arm_hookb_when");
      p.wfollow = read_prop("debug.gta4.vr_arm_wfollow");
      am::Values dv;
      dv.hookb = d.hookb;
      dv.how = d.hookb_how;
      dv.when = d.hookb_when;
      dv.wfollow = d.wfollow;
      // C2 WEAPON AIM RDR1: the row GAME reads as HAND (the gun stays on our wrist); the props still win as one group.
      const int row = am::ClampRow(gta4_vr_weapon::AimArmRow(weapon_mode, quest_xr::menu::Setting("aim_arm", am::kGame)));
      const am::Resolved r = am::Resolve(p, row, s.on, dv);
      const am::Values cv = am::Clamped(r.v);  // the ranges (host-tested in the header)
      s.cfg.wfollow = cv.wfollow;
      s.cfg.hookb = cv.hookb;
      s.cfg.hookb_how = cv.how;
      s.cfg.hookb_when = cv.when;
      // the "aim arm:" line once at the first read and on every change (nothing while row 0 + props empty, as before)
      static int last_row = 0, last_src = am::kSrcDefault, last_on = -1;
      static am::Values last_v = dv;
      const bool changed = row != last_row || r.src != last_src || r.v.hookb != last_v.hookb ||
                           r.v.how != last_v.how || r.v.when != last_v.when || r.v.wfollow != last_v.wfollow ||
                           ((row != am::kGame) && int(s.on) != last_on);
      if (changed) {
        char line[256];
        am::FormatLine(line, sizeof line, row, s.on, r);
        __android_log_print(ANDROID_LOG_WARN, "GTA4Arm", "%s", line);
      }
      last_row = row;
      last_src = r.src;
      last_on = int(s.on);
      last_v = r.v;
    }
    static bool task6_was = false;  // no stale task 6 from an earlier publisher window
    if (gta4_vr_armaim::Task6WantRises(task6_was, s.on && (s.cfg.wprobe || s.cfg.aim == 2 || s.cfg.wfollow > 0 ||
                                                           s.cfg.hookb > 0)))
      gta4_quest_vr::g_player_task6.store(-1, std::memory_order_relaxed);
    gta4_quest_vr::g_arm_rdr_on.store(s.on, std::memory_order_relaxed);
    gta4_vr_headlock_link::g_on.store(s.on && s.cfg.head_lock, std::memory_order_relaxed);
    gta4_quest_vr::g_arm_wprobe_on.store(s.on && s.cfg.wprobe, std::memory_order_relaxed);
    // IK4: the wfollow group splits its counts by the aim task, so task 6 is published while it is on too.
    gta4_quest_vr::g_arm_task6_want.store(s.on && (s.cfg.aim == 2 || s.cfg.wfollow > 0 || s.cfg.hookb > 0),
                                          std::memory_order_relaxed);
    // (AIM ARM: switched at run time from the menu) hook B's update counter counts only while its mode is on, so a
    // right-arm snapshot left from an earlier ON period could match the frozen counter again after an OFF -> ON switch
    // (hook B accepts only this update's snapshot: snap_update == updates_now): one count on the switch-on makes every
    // older snapshot stale (refusal "stale", not a write). wfollow needs no such count: its age rule also refuses a
    // wrist older than kMaxAgeMs 100 ms (gta4_vr_arm_wfollow.h), and an OFF period lasts at least one 500 ms re-read
    // (one count alone would not make a wfollow wrist stale, kMaxAgeUpdates is 2).
    const int wf_new = s.on ? s.cfg.wfollow : 0, hb_new = s.on ? s.cfg.hookb : 0;
    if (hb_new > 0 && gta4_vr_hookb::g_mode.load(std::memory_order_relaxed) <= 0)
      gta4_vr_hookb::g_updates.fetch_add(1, std::memory_order_relaxed);
    // IK4 hook B: the mode / method / condition for the hooks on other threads (atomics; 0 while vr_arm_rdr is off).
    // The order of the two groups at a switch (gta4_vr_aim_arm_menu.h HookbBeforeWfollow): the weapon on our wrist
    // never shows before hook B's mode while switching on, and leaves first while switching off.
    const auto store_hookb = [&] {
      gta4_vr_hookb::g_how.store(s.cfg.hookb_how, std::memory_order_relaxed);
      gta4_vr_hookb::g_when.store(s.cfg.hookb_when, std::memory_order_relaxed);
      gta4_vr_hookb::g_mode.store(hb_new, std::memory_order_relaxed);
    };
    if (gta4_vr_aimarm::HookbBeforeWfollow(wf_new)) store_hookb();
    gta4_vr_wfollow::g_mode.store(wf_new, std::memory_order_relaxed);
    gta4_vr_wfollow::g_draw_fix.store(ArmRdrProp("debug.gta4.vr_weapon_draw_fix", 1), std::memory_order_relaxed);
    gta4_vr_wfollow::g_left_render.store(std::clamp(ArmRdrProp("debug.gta4.vr_left_render", 1), 0, 2),
                                         std::memory_order_relaxed);  // The earlier version left-hand draw
    if (!gta4_vr_aimarm::HookbBeforeWfollow(wf_new)) store_hookb();
    // The sub_823270D0 hook's one-load gate: wfollow (placement), wprobe (placement count for the paired w2o), hookb (W).
    gta4_vr_wfollow::g_hook270.store((s.on && s.cfg.wfollow > 0 ? gta4_vr_wfollow::kHook270Follow : 0u) |
                                         (s.on && s.cfg.wprobe ? gta4_vr_wfollow::kHook270Probe : 0u) |
                                         (s.on && s.cfg.hookb > 0 ? gta4_vr_wfollow::kHook270HookB : 0u),
                                     std::memory_order_relaxed);
  }
  return s;
}

struct ArmRdrArmStats {
  uint32_t applied = 0, clamped = 0, stretched = 0, clavicle = 0, fingers = 0, fail = 0, notarget = 0;
  uint32_t native = 0, fblend = 0, release = 0;  // animation's fingers / finger mode blending / fading out (no target)
  float clamp_cm_max = 0, w = 0, g = 0, t = 0;
};
struct ArmRdrCarStats {  // per driving arm (5 s)
  uint32_t calls = 0, applied = 0, fail = 0, rim = 0, fblend = 0;  // rim: the clip's fingers (w_rim 1)
  float w = 0, wrim = 0;
};
struct ArmRdrState {
  // rig key
  uint32_t skeleton = 0, data = 0;
  int count = 0;
  int32_t ids[gta4_quest_vr::kIkIdCount] = {};
  bool keyed = false, rig_ok = false;
  int64_t retry_ms = 0;
  armrdr::GtaArmRig rig[2];
  // frame state
  armrdr::ArmMemory mem[2];
  int64_t last_ms = 0;
  uint32_t r5 = 0, r5_skeleton = 0;
  // counters (5 s)
  ArmRdrArmStats arm[2];
  uint32_t refuse_rig = 0, refuse_r5 = 0, refuse_ptr = 0, refuse_vehicle = 0, refuse_pose = 0, frames = 0;
  uint32_t drift_frames = 0, drift_over1 = 0;
  float drift_cm_max = 0, drift_deg_max = 0;
  uint32_t fdrift_frames = 0;  // a distal finger joint re-posed after our write (GtaArmRig::drift_finger_rel)
  float fdrift_cm_max = 0, fdrift_deg_max = 0;
  int weapon = -1;
  int64_t next_log = 0;
  // Updates with an RDR1 arm gate closed, the OR of the closed bits (gta4_vr_loco_logic.h kBodyGate*)
  uint32_t gated = 0, gate_bits = 0;
  // The driving arms (own solver memory: lastPerp / hinge / drift snapshot; the weight is the wheel logic's)
  armrdr::ArmMemory car_mem[2];
  int64_t car_last_ms[2] = {0, 0};
  ArmRdrCarStats car[2];
  uint32_t car_refuse_rig = 0, car_refuse_r5 = 0, car_refuse_ptr = 0;
  uint32_t cdrift_frames = 0;  // a driving wrist re-posed after our write
  float cdrift_cm_max = 0;
  gta4_vr_armaim::RelTracker rel;         // the latched right wrist -> weapon relation (ArmRdrBeforeUpdate)
  gta4_vr_armaim::RelCache rel_cache;     // ... of every type held so far
  gta4_vr_armsupport::GunLatch gun_latch;  // The support's latched fraction along the bore
  gta4_vr_armaim::TargetFade aim_fade;    // right: Free <-> Derived
  gta4_vr_armaim::TargetFade sup_fade;    // left: Free <-> Support
  gta4_vr_armaim::AimLog aim_log;
  gta4_vr_armsupport::SupportState sup;
  gta4_vr_armsupport::BendState bend;
  gta4_vr_armsupport::SupportLog sup_log;
  bool sup_published = false;             // SetSupportGrip was called while on (cleared once when switched off)
  int64_t fake_t0 = 0;                    // F1 pattern start (ms), 0 = off
  uint32_t fake_n = 0;                    // F1: updates with the pattern as the right target
  // IK4 hook B groundwork (vr_arm_wfollow > 0 only): the right-arm chain (rig[1].abs order) as we wrote it
  gta4_vr_armik::Mat34 hb_chain[gta4_vr_armik::kMaxArm];
  int hb_n = 0;
};
ArmRdrState g_armrdr;

#include "gta4_vr_arm_wfollow.inc"  // The weapon placement hook body, S publish, hook B groundwork, the group
#include "gta4_vr_arm_hookb.inc"    // IK4 hook B: census brackets, the snapshot, the re-assert (vr_arm_hookb, default 0)

// ---- WP: the weapon / aim probe (debug.gta4.vr_arm_wprobe 1, only with vr_arm_rdr 1; LOG ONLY, writes nothing) ----
// gta4_vr_arm_wprobe.h has the facts and their sources. The group is its own "rdr foot ext" line of the 5 s summary.
gta4_vr_wprobe::Probe g_wprobe;  // skeleton hook of the player only
uint32_t g_wprobe_place_seen = 0;  // IK4 hook B probe fix: the placement count at the previous update (PairedUpdate)
// Start of the player's update, before the right wrist's drift snapshot is dropped: F1 (the weapon matrix in the frame
// of the wrist our IK wrote last update).
void ArmRdrWProbeBefore(const uint8_t* base, const armrdr::ArmMemory& right) {
  using namespace gta4_quest_vr;
  // IK4 hook B probe fix: the first update after a weapon placement pairs the weapon with the wrist it was placed
  // from; the other updates pair the same weapon matrix with a newer wrist (w2o_p / w2o_o; the old w2o unchanged).
  const bool paired =
      gta4_vr_wprobe::PairedUpdate(gta4_vr_wfollow::g_place_count.load(std::memory_order_relaxed), &g_wprobe_place_seen);
  if (!right.savedValid) return;
  const uint32_t obj = gta4_vr_wprobe::WeaponObject(base, PedPointer(base, g_player_ped.load(std::memory_order_relaxed)));
  gta4_vr_armik::Mat34 w;
  if (!obj || !gta4_vr_wprobe::WeaponMatrix(base, obj, &w)) return;
  gta4_vr_wprobe::AddW2o(g_wprobe, right.savedWrist, w, paired ? 1 : 0);
}
// ArmRdrFoot, the animated globals before any write of ours: F5, F2, F3, baxis, F4.
void ArmRdrWProbeFoot(uint8_t* base, const armrdr::GuestSkel& s, const armrdr::GtaArmRig rig[2], uint32_t ped,
                      int weapon, const gta4_vr_armik::Vec3* heading) {
  using namespace gta4_quest_vr;
  namespace wp = gta4_vr_wprobe;
  if (!armrdr::GuestPtr(ped)) {
    ++g_wprobe.refuse_ptr;
    return;
  }
  int mem = -1;
  const bool mem_ok = wp::MemWeaponType(base, ped, &mem);
  wp::AddType(g_wprobe, weapon, mem_ok, mem);
  const uint32_t obj = wp::WeaponObject(base, ped);
  gta4_vr_armik::Mat34 wm;
  const bool wm_ok = obj && wp::WeaponMatrix(base, obj, &wm);
  wp::AddObject(g_wprobe, obj, wm_ok, wm);
  const gta4_vr_armik::Mat34 r = armrdr::LoadMat34BE(armrdr::GlobalAt(base, s, rig[1].abs[rig[1].rig.wristRel]));
  const gta4_vr_armik::Mat34 l = armrdr::LoadMat34BE(armrdr::GlobalAt(base, s, rig[0].abs[rig[0].rig.wristRel]));
  wp::AddWrists(g_wprobe, weapon >= 0 ? weapon : mem, r, l, wm_ok ? &wm : nullptr);
  if (wm_ok && heading)  // WP2 wax (task 6 only)
    wp::AddAimAxes(g_wprobe, g_player_task6.load(std::memory_order_relaxed), wm, *heading);
  float grip = 0.0f, trigger = 0.0f;
  quest_xr::GetGripTrigger(0, &grip, &trigger);  // LT = the left trigger
  g_wprobe.aim.Add(trigger > 0.5f, g_player_task6.load(std::memory_order_relaxed),
                   g_player_targetting.load(std::memory_order_relaxed),
                   (armrdr::Be32(base + ped + wp::kPedFlags620) & wp::kShootBit) != 0);
}

void ArmRdrResetMemory() {
  for (auto& m : g_armrdr.mem) m = armrdr::ArmMemory{};
  g_armrdr.hb_n = 0;  // IK4 hook B groundwork: no chain to compare after a reset
  g_armrdr.aim_fade = gta4_vr_armaim::TargetFade{};  // The source crossfades start over with the arms
  g_armrdr.sup_fade = gta4_vr_armaim::TargetFade{};
}
void ArmRdrResetCarMemory() {
  for (auto& m : g_armrdr.car_mem) m = armrdr::ArmMemory{};
}
// Step 8G: a pause of the on-foot arm path (gap > pause_s, a refusal, the switch off) suspends the support as RDR1's
// InputBrain::suspend() (gta4_vr_arm_support.h SupportSuspend) and clears the published LB mask. Only after vr_arm_2h
// ran (sup_published): with step 8 off this does nothing.
void ArmRdrSuspendSupport() {
  ArmRdrState& st = g_armrdr;
  if (!st.sup_published) return;
  gta4_vr_armsupport::SupportSuspend(st.sup, st.bend);
  quest_xr::SetSupportGrip(0);
  st.sup_published = false;
}

void ArmRdrLogRig(const ArmRdrState& st) {
  const auto& l = st.rig[0];
  const auto& r = st.rig[1];
  const bool mirror = l.valid && r.valid && l.rig.fingersValid && r.rig.fingersValid &&
                      gta4_vr_armik::FingersMirror(r.rig.curl, l.rig.curl, 12.0f);
  for (int a = 0; a < 2; ++a) {
    const auto& g = st.rig[a];
    __android_log_print(ANDROID_LOG_WARN, "GTA4Arm",
                        "rig skel 0x%08x bones %d %s: %s n %d clav %d (parent %d) arm %d elbow %d wrist %d rollRel %d "
                        "upper %.1f fore %.1f cm fingers %d thumbSide %.2f palm %.2f %.2f %.2f mirror %d",
                        st.skeleton, st.count, a ? "R" : "L", g.why, g.rig.count, g.rig.count ? g.abs[0] : -1,
                        g.clavicle_parent, g.rig.armRel >= 0 ? g.abs[g.rig.armRel] : -1,
                        g.rig.elbowRel >= 0 ? g.abs[g.rig.elbowRel] : -1, g.rig.wristRel >= 0 ? g.abs[g.rig.wristRel] : -1,
                        g.rig.rollRel, g.upper_cm, g.fore_cm, g.finger_chains, g.rig.hand.thumbSide, g.rig.hand.palmOut.x,
                        g.rig.hand.palmOut.y, g.rig.hand.palmOut.z, int(mirror));
    // id<parent: clavicle, upper arm, upper-arm roll, forearm, forearm roll, hand (-2 = no such bone)
    __android_log_print(ANDROID_LOG_WARN, "GTA4Arm",
                        "rig ids %s: clav %d<%d arm %d<%d uroll %d<%d (%s) elbow %d<%d froll %d<%d wrist %d<%d "
                        "driftFinger %d",
                        a ? "R" : "L", g.log_id[0], g.log_parent[0], g.log_id[1], g.log_parent[1], g.log_id[2],
                        g.log_parent[2], g.upper_roll_mode, g.log_id[3], g.log_parent[3], g.log_id[4], g.log_parent[4],
                        g.log_id[5], g.log_parent[5], g.drift_finger_rel > 0 ? g.abs[g.drift_finger_rel] : -1);
  }
}

void ArmRdrLogSummary(ArmRdrState& st, int64_t now) {
  if (now < st.next_log) return;
  st.next_log = now + 5000;
  char arms[2][gta4_vr_armlog::kArmBuf];
  for (int a = 0; a < 2; ++a) {
    ArmRdrArmStats& s = st.arm[a];
    std::snprintf(arms[a], sizeof arms[a], GTA4_ARM_ARM_FMT, a ? "R" : "L", s.applied, s.w, s.clamped, s.clamp_cm_max,
                  s.stretched, s.clavicle, s.fingers, s.native, s.fblend, s.fail, s.notarget, s.release, s.g, s.t);
    s = ArmRdrArmStats{};
  }
  char car[2][gta4_vr_armlog::kCarBuf];
  for (int a = 0; a < 2; ++a) {
    ArmRdrCarStats& c = st.car[a];
    std::snprintf(car[a], sizeof car[a], GTA4_ARM_CAR_FMT, a ? "R" : "L", c.calls, c.applied, c.fail, c.rim, c.fblend,
                  c.w, c.wrim);
    c = ArmRdrCarStats{};
  }
  const armrdr::ArmRdrConfig& cfg = ReadArmRdrSettings().cfg;
  char lock[gta4_vr_armlog::kLockBuf];
  ArmRdrLockLog(lock, sizeof lock);
  char wprobe[gta4_vr_armlog::kWprobeBuf];
  gta4_vr_wprobe::Format(wprobe, sizeof wprobe, g_wprobe, cfg.wprobe && ReadArmRdrSettings().on);
  gta4_vr_wprobe::ResetWindow(g_wprobe);
  //  / F1: "" while off and nothing counted (then no "ext" line for them).
  const bool on = ReadArmRdrSettings().on;
  char wfollow[gta4_vr_armlog::kWfollowBuf], wfd6[gta4_vr_armlog::kWfd6Buf];  // IK4 ("" while off, nothing counted)
  WFollowLog(wfollow, sizeof wfollow, wfd6, sizeof wfd6);
  char aim[gta4_vr_armlog::kAimBuf], two[gta4_vr_armlog::kTwoBuf], fake[gta4_vr_armlog::kFakeBuf];
  gta4_vr_armaim::FormatAim(aim, sizeof aim, st.aim_log, cfg.aim, st.rel, on && cfg.aim > 0);
  gta4_vr_armsupport::FormatSupport(two, sizeof two, st.sup_log, st.sup, now * 1000000, on && cfg.two_hand);
  gta4_vr_armaim::FormatFake(fake, sizeof fake,
                             on ? gta4_vr_armaim::FakeCfg{cfg.fake_mm, cfg.fake_hz, cfg.fake_deg} : gta4_vr_armaim::FakeCfg{},
                             st.fake_n);
  st.aim_log = gta4_vr_armaim::AimLog{};
  st.rel.latches = st.rel.breaks = 0;
  st.sup_log = gta4_vr_armsupport::SupportLog{};
  st.fake_n = 0;
  // The base line (unchanged), then one line per optional group (gta4_vr_arm_log.h: logcat cuts a message at 1023).
  __android_log_print(ANDROID_LOG_WARN, "GTA4Arm", GTA4_ARM_FOOT_FMT, st.frames, st.rig_ok ? "OK" : "NO", st.weapon,
                      arms[0], arms[1], st.refuse_rig, st.refuse_r5, st.refuse_ptr, st.refuse_vehicle, st.refuse_pose,
                      st.drift_frames, st.drift_over1, st.drift_cm_max, st.drift_deg_max, st.fdrift_frames,
                      st.fdrift_cm_max, st.fdrift_deg_max, int(cfg.gates), st.gated, st.gate_bits, int(cfg.car), car[0],
                      car[1], st.car_refuse_rig, st.car_refuse_r5, st.car_refuse_ptr, st.cdrift_frames, st.cdrift_cm_max);
  {
    char line[gta4_vr_armlog::kLineBuf];
    if (gta4_vr_armlog::ExtraLine(line, sizeof line, lock)) __android_log_print(ANDROID_LOG_WARN, "GTA4Arm", "%s", line);
    if (gta4_vr_armlog::ExtraLine(line, sizeof line, wprobe)) __android_log_print(ANDROID_LOG_WARN, "GTA4Arm", "%s", line);
    if (gta4_vr_armlog::ExtraLine(line, sizeof line, aim, two, fake))
      __android_log_print(ANDROID_LOG_WARN, "GTA4Arm", "%s", line);
    if (gta4_vr_armlog::ExtraLine(line, sizeof line, wfollow)) __android_log_print(ANDROID_LOG_WARN, "GTA4Arm", "%s", line);
    if (gta4_vr_armlog::ExtraLine(line, sizeof line, wfd6)) __android_log_print(ANDROID_LOG_WARN, "GTA4Arm", "%s", line);
  }
  st.frames = st.refuse_rig = st.refuse_r5 = st.refuse_ptr = st.refuse_vehicle = st.refuse_pose = 0;
  st.drift_frames = st.drift_over1 = st.fdrift_frames = 0;
  st.drift_cm_max = st.drift_deg_max = st.fdrift_cm_max = st.fdrift_deg_max = 0;
  st.gated = st.gate_bits = 0;
  st.car_refuse_rig = st.car_refuse_r5 = st.car_refuse_ptr = st.cdrift_frames = 0;
  st.cdrift_cm_max = 0;
}

// Before __imp__sub_828D5060 of the player's skeleton: remember this update's output (r5) and measure whether anyone
// re-posed the wrists or a distal finger joint after our last write (RDR1 hook B drift, counted only).
void ArmRdrBeforeUpdate(const uint8_t* base, uint32_t skeleton, uint32_t r5) {
  ArmRdrState& st = g_armrdr;
  // Always record r5 (also while OFF): an OFF->ON flip of the 500 ms settings cache inside ArmRdrFoot must never see
  // a stale r5 from an older update of the same skeleton.
  st.r5 = r5;
  st.r5_skeleton = skeleton;
  if (!ReadArmRdrSettings().on) return;
  if (!st.rig_ok || st.skeleton != skeleton) return;
  const uint32_t globals = Load32(base + skeleton + 20);
  if (!armrdr::GuestPtr(globals)) return;
  if (ReadArmRdrSettings().cfg.wprobe) ArmRdrWProbeBefore(base, st.mem[1]);  // WP (log only)
  // One sample of R = inverse(the right wrist's final global of the last update) * the weapon matrix now (both before
  // __imp__). Only while vr_arm_aim or vr_arm_2h is on.
  if (ReadArmRdrSettings().cfg.aim > 0 || ReadArmRdrSettings().cfg.two_hand) {
    namespace wp = gta4_vr_wprobe;
    const uint32_t ped = gta4_quest_vr::PedPointer(base, gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed));
    int type = -1;
    const uint32_t obj =
        wp::MemWeaponType(base, ped, &type) && gta4_vr_armaim::Firearm(type) ? wp::WeaponObject(base, ped) : 0;
    namespace wf = gta4_vr_wfollow;
    const bool in_right = !wf::g_left_hold.load(std::memory_order_relaxed) && !wf::g_toss_fly.load(std::memory_order_relaxed) &&
                          !(armrdr::GuestPtr(ped) && (Load32(base + ped + wf::kPedFlags624) & wf::kPedLeftHandBit));
    gta4_vr_armik::Mat34 w;
    if (obj && wp::WeaponMatrix(base, obj, &w) && wp::Orthonormal(w)) {
      const int wrist = st.rig[1].abs[st.rig[1].rig.wristRel];
      const gta4_vr_armik::Mat34 rel =
          gta4_vr_armik::InverseAffine(armrdr::LoadMat34BE(base + globals + uint32_t(wrist) * armrdr::kGlobalStride)) * w;
      gta4_vr_armaim::RelUpdate(st.rel, st.rel_cache, in_right, type, obj, &rel);
      if (in_right) st.aim_log.rel.Add(rel);
    } else {
      gta4_vr_armaim::RelUpdate(st.rel, st.rel_cache, in_right, type, obj, nullptr);
    }
  }
  WFollowHookBCheck(base, globals);  // IK4 hook B groundwork: the right-arm chain we wrote, re-posed? (count only)
  for (int a = 0; a < 2; ++a) {
    armrdr::ArmMemory& m = st.mem[a];
    if (m.savedFingerValid) {  // fingers: the fist does not clench when the game re-poses them after the hook
      m.savedFingerValid = false;
      const int finger = st.rig[a].abs[st.rig[a].drift_finger_rel];
      const armrdr::Drift d = armrdr::WristDrift(
          armrdr::LoadMat34BE(base + globals + uint32_t(finger) * armrdr::kGlobalStride), m.savedFinger);
      if (d.moved) {
        ++st.fdrift_frames;
        st.fdrift_cm_max = std::max(st.fdrift_cm_max, d.cm);
        st.fdrift_deg_max = std::max(st.fdrift_deg_max, d.deg);
      }
    }
    if (!m.savedValid) continue;
    m.savedValid = false;
    const int wrist = st.rig[a].abs[st.rig[a].rig.wristRel];
    const armrdr::Drift d =
        armrdr::WristDrift(armrdr::LoadMat34BE(base + globals + uint32_t(wrist) * armrdr::kGlobalStride), m.savedWrist);
    if (a == 1 && ReadArmRdrSettings().cfg.wprobe)  // WP2 drift6: the right wrist re-posed while aiming
      gta4_vr_wprobe::AddDrift6(g_wprobe, gta4_quest_vr::g_player_task6.load(std::memory_order_relaxed), d.moved, d.cm,
                                d.deg);
    if (!d.moved) continue;
    ++st.drift_frames;
    if (d.cm > 1.0f) ++st.drift_over1;
    st.drift_cm_max = std::max(st.drift_cm_max, d.cm);
    st.drift_deg_max = std::max(st.drift_deg_max, d.deg);
  }
  for (int a = 0; a < 2; ++a) {  // The driving wrists (counted apart: cdrift)
    armrdr::ArmMemory& m = st.car_mem[a];
    m.savedFingerValid = false;
    if (!m.savedValid) continue;
    m.savedValid = false;
    const int wrist = st.rig[a].abs[st.rig[a].rig.wristRel];
    const armrdr::Drift d =
        armrdr::WristDrift(armrdr::LoadMat34BE(base + globals + uint32_t(wrist) * armrdr::kGlobalStride), m.savedWrist);
    if (!d.moved) continue;
    ++st.cdrift_frames;
    st.cdrift_cm_max = std::max(st.cdrift_cm_max, d.cm);
  }
}

// The rig (lazy, shared by the foot and car paths): rebuilt when the skeleton, its data, count or any bone index changes;
// a failed build retries after 1 s. True = both arms valid.
bool ArmRdrEnsureRig(const uint8_t* base, uint32_t skeleton, const armrdr::GuestSkel& s, int64_t now) {
  using namespace gta4_quest_vr;
  ArmRdrState& st = g_armrdr;
  int32_t ids[kIkIdCount];
  for (int i = 0; i < kIkIdCount; ++i) ids[i] = g_ik_index[i].load(std::memory_order_relaxed);
  const bool same_key = st.keyed && st.skeleton == skeleton && st.data == s.data && st.count == s.count &&
                        std::memcmp(st.ids, ids, sizeof ids) == 0;
  if (!same_key || (!st.rig_ok && now >= st.retry_ms)) {
    st.keyed = true;
    st.skeleton = skeleton;
    st.data = s.data;
    st.count = s.count;
    std::memcpy(st.ids, ids, sizeof ids);
    for (int a = 0; a < 2; ++a) {
      armrdr::ArmIds a_ids;
      const int b = kIkArm0 + 6 * a;
      a_ids.clavicle = ids[b];
      a_ids.arm = ids[b + 1];
      a_ids.elbow = ids[b + 2];
      a_ids.wrist = ids[b + 3];
      a_ids.upper_roll = ids[b + 4];  // checked against the parent table (ARM / FOLLOW / UPPER_ROLL refusal)
      a_ids.roll = ids[b + 5];        // forearm roll (RDR1 wrist-roll twist share)
      for (int f = 0; f < 5; ++f)
        for (int j = 0; j < 3; ++j) a_ids.finger[f][j] = ids[kIkFingers0 + 17 * a + 3 * f + j];
      st.rig[a] = armrdr::BuildGtaArmRig(base, s, a_ids, a == 1);
    }
    const bool was_ok = st.rig_ok;
    st.rig_ok = st.rig[0].valid && st.rig[1].valid;
    st.retry_ms = now + 1000;
    g_hb_rig_gen.fetch_add(1, std::memory_order_relaxed);  // IK4 hook B: snapshots of the old rig are stale
    ArmRdrResetMemory();
    ArmRdrResetCarMemory();
    {  // The left <-> right mirror of this rig, measured from its hand frames (the left-hand weapon placement)
      gta4_vr_wfollow::LeftMirror m;
      if (st.rig_ok) m.right = st.rig[1].rig.hand;
      m.valid = st.rig_ok && gta4_vr_wfollow::MirrorFromHands(st.rig[0].rig.hand, st.rig[1].rig.hand, &m.d);
      {
        std::lock_guard<std::mutex> lock(gta4_vr_wfollow::g_left_mirror_mu);
        gta4_vr_wfollow::g_left_mirror = m;
      }
      if (!same_key || st.rig_ok != was_ok)
        __android_log_print(ANDROID_LOG_WARN, "GTA4Arm",
                            "rig mirror %s: D cols (%.2f %.2f %.2f) (%.2f %.2f %.2f) (%.2f %.2f %.2f) (the left-hand weapon: %s)",
                            m.valid ? "MEASURED" : "not a clean reflection", m.d.a.x, m.d.a.y, m.d.a.z, m.d.b.x, m.d.b.y,
                            m.d.b.z, m.d.c.x, m.d.c.y, m.d.c.z, m.valid ? "this D" : "the assumed diag(-1, 1, 1)");
    }
    if (!same_key || st.rig_ok != was_ok) ArmRdrLogRig(st);
  }
  return st.rig_ok;
}

// From ApplyArmIk off the car path (the VR HANDS gate already open). True = the RDR1 path handled the arms this update
// (the classic path must not run); false = classic path, byte-identical to before.
// knock_bits: VR bug 1, ArmKnockRelease's closed bits of this update (0 = none / vr_arm_knock 0: the previous gate).
bool ArmRdrFoot(uint8_t* base, uint32_t skeleton, int hands_mode, uint32_t knock_bits) {
  using namespace gta4_quest_vr;
  const ArmRdrSettings& set = ReadArmRdrSettings();
  ArmRdrState& st = g_armrdr;
  const int64_t now = ArmRdrNowMs();
  const auto refuse = [&](uint32_t& counter) {
    ++counter;
    ArmRdrResetMemory();
    ArmRdrSuspendSupport();  // step 8G: RDR1 suspend (nothing while vr_arm_2h never ran)
    ArmRdrLogSummary(st, now);
    return false;
  };
  if (!set.on) {
    if (st.mem[0].weight > 0.0f || st.mem[1].weight > 0.0f) ArmRdrResetMemory();
    ArmRdrSuspendSupport();
    return false;
  }
  if (st.r5_skeleton != skeleton) return refuse(st.refuse_ptr);
  armrdr::GuestSkel s;
  const char* why = "";
  if (!armrdr::ReadGuestSkel(base, skeleton, st.r5, &s, &why)) {
    if (std::strcmp(why, "R5") != 0) return refuse(st.refuse_ptr);
    // This update wrote its globals elsewhere (sub_824E7448's stack buffer): fail closed = the classic path for this
    // update, exactly as before the branch. The ramp memory is kept (the next normal update continues); the drift
    // snapshots are dropped (the classic path is about to move the same globals).
    ++st.refuse_r5;
    for (auto& m : st.mem) m.savedValid = m.savedFingerValid = false;
    ArmRdrLogSummary(st, now);
    return false;
  }
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  Anchor anchor;
  const bool anchor_ok = PlayerAnchor(base, ped, &anchor);
  if (anchor_ok && anchor.vehicle) return refuse(st.refuse_vehicle);
  ArmRdrEnsureRig(base, skeleton, s, now);
  if (!st.rig_ok) return refuse(st.refuse_rig);
  ++st.frames;
  // dt; a pause longer than pause_s (first person lost, VR HANDS gate closed, menu) restarts the ramp.
  float dt = 0.0f;
  if (st.last_ms > 0) {
    const float gap = float(now - st.last_ms) * 0.001f;
    if (gap > set.cfg.pause_s) {
      ArmRdrResetMemory();
      ArmRdrSuspendSupport();  // step 8G: RDR1 suspend (latch closed, support dropped)
    } else {
      dt = std::clamp(gap, 0.0f, 0.1f);
    }
  }
  st.last_ms = now;
  VrHands hands;
  {
    std::lock_guard<std::mutex> lock(g_hands_mutex);
    hands = g_hands;
  }
  const bool climb_hands = gta4_vr_climb::HandsFree();  // CLIMB BY HAND: on a ladder the arms are the player's
  const bool hands_gate = hands_mode != 0 && g_first_person.load(std::memory_order_relaxed) &&
                          (hands_mode == 2 || FootOrSwimVr() || climb_hands);
  // RDR1's arm gates (cover, climb, car entry / exit, ragdoll, dead, no control, swimming). Closed = the arms are not
  // wanted: StepArm ramps them out from the last target over ramp_s (RDR1 B:1630 wanted = armOk && gateOpen) and with
  // weight 0 nothing is solved (the update stays handled: the classic path does not take the arms either).
  uint32_t arm_gate = 0;
  if (set.cfg.gates && hands_gate) arm_gate = armrdr::ArmGateBits(gta4_vr_loco::BodyYawGate(base, ped, true));
  if (g_swim_vr.load(std::memory_order_relaxed)) arm_gate &= ~uint32_t(gta4_vr_loco::kBodyGateSwimming);  // SWIM STROKES
  if (climb_hands) arm_gate &= ~uint32_t(gta4_vr_loco::kBodyGateClimbing | gta4_vr_loco::kBodyGateClimb);
  // VR bug 1: the knock-down release closes it too (independent of vr_arm_gates; 0 bits = the previous gate exactly).
  if (hands_gate) arm_gate |= knock_bits;
  if (arm_gate) {
    ++st.gated;
    st.gate_bits |= arm_gate;
  }
  const bool gate = hands_gate && arm_gate == 0;
  st.weapon = g_player_weapon.load(std::memory_order_relaxed);
  const gta4_vr_armik::Vec3 heading{anchor.f[0], anchor.f[1], anchor.f[2]};
  if (set.cfg.wprobe)  // WP (log only, reads before our write)
    ArmRdrWProbeFoot(base, s, st.rig, ped, st.weapon, anchor_ok ? &heading : nullptr);
  // Both wrists' global indices for the left-hand weapon placement (every update, not only after a left solve)
  gta4_vr_wfollow::g_left_bone.store(st.rig[0].abs[st.rig[0].rig.wristRel], std::memory_order_relaxed);
  gta4_vr_wfollow::g_right_bone.store(st.rig[1].abs[st.rig[1].rig.wristRel], std::memory_order_relaxed);
  const gta4_vr_armik::Vec3 clav_r = armrdr::LoadMat34BE(armrdr::GlobalAt(base, s, st.rig[1].abs[0])).d;
  const gta4_vr_armik::Vec3 clav_l = armrdr::LoadMat34BE(armrdr::GlobalAt(base, s, st.rig[0].abs[0])).d;
  const armrdr::Basis basis = armrdr::BodyBasis(clav_r, clav_l, {0.0f, 0.0f, 1.0f});
  // The body frame (the animated clavicles, read before any write): a released hand fades out riding with the body.
  gta4_vr_armik::Mat34 body_frame;
  const bool have_body = armrdr::BodyFrame(basis, (clav_r + clav_l) * 0.5f, &body_frame);
  armrdr::HandInput hin[2];
  for (int a = 0; a < 2; ++a) {  // a: 0 left, 1 right (GTA IV kIkIds and the VR hand index agree)
    armrdr::HandInput& h = hin[a];
    h.valid = hands.valid[a];
    h.pos = {hands.pos[a][0], hands.pos[a][1], hands.pos[a][2]};
    h.x = {hands.x[a][0], hands.x[a][1], hands.x[a][2]};
    h.y = {hands.y[a][0], hands.y[a][1], hands.y[a][2]};
    h.z = {hands.z[a][0], hands.z[a][1], hands.z[a][2]};
    quest_xr::GetGripTrigger(a, &h.grip, &h.trigger);
  }
  // ----  / F1: each block is skipped while its switch is 0 ----
  namespace aim = gta4_vr_armaim;
  namespace sup = gta4_vr_armsupport;
  const armrdr::ArmRdrConfig& cfg = set.cfg;
  // WPN P2: the weapon in the LEFT hand (the holsters): step 6 (the right arm led by the gun) and step 8 (the left hand
  // as the support of a right-held gun) are right-hand mechanisms - off while the left hand holds it.
  const bool left_hold = gta4_vr_wfollow::g_left_hold.load(std::memory_order_relaxed);
  const bool fake_on = cfg.fake_mm > 0.0f, aim_on = cfg.aim > 0 && !left_hold, two_on = cfg.two_hand && !left_hold;
  gta4_vr_armik::Mat34 anim_wrist[2];  // the animated wrists, before any write (F1 pattern centre, 8B relation)
  if (fake_on || two_on)
    for (int a = 0; a < 2; ++a)
      anim_wrist[a] = armrdr::LoadMat34BE(armrdr::GlobalAt(base, s, st.rig[a].abs[st.rig[a].rig.wristRel]));
  int wtype = -1;  // the weapon this update from memory (F5: = the native on every settled frame)
  uint32_t wobj = 0;
  bool wmtx = false;
  if (aim_on || two_on || left_hold) {
    namespace wp = gta4_vr_wprobe;
    if (!wp::MemWeaponType(base, ped, &wtype)) wtype = -1;
    wobj = wp::WeaponObject(base, ped);
    gta4_vr_armik::Mat34 w;
    wmtx = wobj && wp::WeaponMatrix(base, wobj, &w) && wp::Orthonormal(w);
  }
  const int task6 = g_player_task6.load(std::memory_order_relaxed);
  const int64_t now_ns = now * 1000000;
  // Step 8G: the support gate from the controllers only (the right grip's aim forward = the zone axis).
  sup::SupportOut so{};
  if (two_on) {
    sup::SupportIn si;
    si.on = true;
    si.type = wtype;
    si.gate = gate;
    si.follow = aim::RelFollows(st.rel, wtype, wobj);
    si.origin = hin[1].pos;
    si.dir = aim::AimForward(hin[1], gta4_vr_armik::DefaultAimInGrip());
    si.axis_valid = hin[1].valid;
    si.hand = hin[0].pos;
    si.hand_valid = hin[0].valid;
    si.grip = hin[0].grip;
    si.now_ns = now_ns;
    so = sup::SupportStep(st.sup, si);
    st.sup_log.Count(so.why);
    if (so.captured) ++st.sup_log.cap;
    if (so.engaged) ++st.sup_log.eng;
    st.sup_log.t = so.t;
    quest_xr::SetSupportGrip(sup::SupportFlags(so));  // LB of a captured / capturable squeeze -> masked (GripOwner)
    st.sup_published = true;
  } else if (st.sup_published) {
    quest_xr::SetSupportGrip(0);
    st.sup_published = false;
    st.sup = sup::SupportState{};
    st.bend = sup::BendState{};
  }
  // Step 8 two-hand aim: the bend direction (only with vr_arm_aim >= 1 and the support engaged).
  gta4_vr_armik::Vec3 bend_to{};
  const bool calibrated = hands.calib_hand == 1;  // (the bend from the controller itself, the calibration on top)
  const gta4_vr_armik::Vec3 hold_at{hands.calib_pos[0], hands.calib_pos[1], hands.calib_pos[2]},
      hold_aim{hands.calib_aim[0], hands.calib_aim[1], hands.calib_aim[2]};
  const bool bend = two_on && cfg.two_hand_aim && aim_on &&
                    sup::BendStep(st.bend, so.engaged, calibrated ? hold_at : hin[1].pos, hin[0].valid, hin[0].pos, now_ns, &bend_to);
  // F1: the pattern clock.
  if (!fake_on) st.fake_t0 = 0;
  else if (!st.fake_t0) st.fake_t0 = now;
  // The source choice and order of both arms: sup::RunArms (pure, host-tested); the guest writes and the counters here.
  sup::ArmsIn ain;
  ain.cfg = &set.cfg;
  ain.hf[0] = &st.rig[0].rig.hand;
  ain.hf[1] = &st.rig[1].rig.hand;
  ain.hand[0] = hin[0];
  ain.hand[1] = hin[1];
  {  // HCAR (gta4_vr_hands.cpp ClipIkHands): an empty free hand's target stops on cars / peds (RDR1 visualPlane); a held
     // door draws it at the handle. The left is free unless it holds the weapon (8G support), the right only unarmed.
    const bool hcar_free[2] = {!so.engaged, st.weapon == 0};
    const gta4_vr_armik::Vec3 mid = (clav_r + clav_l) * 0.5f;
    const float hcar_chest[3] = {mid.x, mid.y, mid.z};
    gta4_vr_hcar_link::IkHand ik[2];
    for (int a = 0; a < 2; ++a) {
      const armrdr::HandInput& h = ain.hand[a];
      ik[a].valid = h.valid;
      ik[a].grip = h.grip;
      const gta4_vr_armik::Vec3 v[4] = {h.pos, h.x, h.y, h.z};
      float* o[4] = {ik[a].pos, ik[a].x, ik[a].y, ik[a].z};
      for (int k = 0; k < 4; ++k) o[k][0] = v[k].x, o[k][1] = v[k].y, o[k][2] = v[k].z;
    }
    const unsigned hcar_mask = gta4_vr_hcar_link::ClipIkHands(base, hcar_free, hcar_chest, ik);
    for (int a = 0; a < 2; ++a) {
      if (!(hcar_mask >> a & 1u)) continue;
      armrdr::HandInput& h = ain.hand[a];
      h.valid = ik[a].valid;
      h.grip = ik[a].grip;
      h.pos = {ik[a].pos[0], ik[a].pos[1], ik[a].pos[2]};
      h.x = {ik[a].x[0], ik[a].x[1], ik[a].x[2]};
      h.y = {ik[a].y[0], ik[a].y[1], ik[a].y[2]};
      h.z = {ik[a].z[0], ik[a].z[1], ik[a].z[2]};
    }
  }
  ain.gate = gate;
  ain.weapon = st.weapon;
  ain.dt = dt;
  ain.body = have_body ? &body_frame : nullptr;
  ain.anim_wrist[0] = anim_wrist[0];
  ain.anim_wrist[1] = anim_wrist[1];
  ain.basis = basis;
  ain.fake_t = fake_on ? float(now - st.fake_t0) * 0.001f : 0.0f;
  ain.wtype = wtype;
  ain.wobj = wobj;
  ain.wmtx = wmtx;
  ain.task6 = task6;
  ain.rel = &st.rel;
  ain.so = so;
  ain.bend_to = bend ? &bend_to : nullptr;
  ain.bend_from = calibrated ? &hold_aim : nullptr;
  ain.bend_pivot = calibrated ? &hold_at : nullptr;
  ain.left_hold = left_hold;
  ain.now_ns = now_ns;
  if (two_on && cfg.sup_anchor && wtype >= 0 && wtype < gta4_vr_weapon::kTypes) {  // The bore geometry
    ain.gun.axis = gta4_vr_weapon::g_auto_axis[wtype].load(std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(gta4_vr_weapon::g_muzzle_mu);
    const gta4_vr_weapon::MuzzleLocal& ml = gta4_vr_weapon::g_muzzle[wtype];
    ain.gun.muzzle_ok = ml.ok;
    ain.gun.muzzle_local = {ml.p[0], ml.p[1], ml.p[2]};
  }
  sup::ArmsMem amem;
  amem.mem = st.mem;
  amem.aim_fade = &st.aim_fade;
  amem.sup_fade = &st.sup_fade;
  amem.aim_log = &st.aim_log;
  amem.sup_log = &st.sup_log;
  amem.fake_n = &st.fake_n;
  amem.gun_latch = &st.gun_latch;
  const auto solve = [&](int a, const armrdr::ArmJob& job) {
    ArmRdrArmStats& ss = st.arm[a];
    const bool right = a == 1;
    if (!job.live) ++ss.release;
    if (job.fingers == gta4_vr_armik::FingerMode::Native) ++ss.native;
    else if (job.finger_share < 1.0f) ++ss.fblend;
    const bool hookb = set.cfg.hookb > 0 && !set.cfg.dry;  // IK4 hook B: the memory as the solve reads it
    armrdr::ArmMemory mem_before;
    if (hookb) mem_before = st.mem[a];
    const armrdr::SolveResult r = armrdr::SolveArmGuest(base, s, st.rig[a], right, job, st.mem[a], basis, set.cfg);
    if (!r.ok) {
      ++ss.fail;
      return false;
    }
    ++ss.applied;
    const float clamp_cm = r.out.ik.clampedBy * 100.0f;
    if (clamp_cm > 0.1f) {
      ++ss.clamped;
      ss.clamp_cm_max = std::max(ss.clamp_cm_max, clamp_cm);
    }
    if (r.out.ik.stretch > 0.0f) ++ss.stretched;
    if (r.out.clavicleMoved) ++ss.clavicle;
    if (r.out.fingersPosed) ++ss.fingers;
    if (right && !set.cfg.dry)  // S for the weapon placement + the chain for hook B (vr_arm_wfollow > 0 only)
      WFollowAfterRightSolve(base, s, st.rig[1], st.mem[1], skeleton, now);
    if (!right && !set.cfg.dry)  // WPN P2: S_L for the left-hand weapon (only while the holsters hold it in the left hand)
      WFollowAfterLeftSolve(s, st.rig[0], st.rig[1], st.mem[0], skeleton, now);
    if (hookb)  // IK4 hook B: both arms' snapshot (job, memory copy, chain, parent-relative chain)
      HookBAfterSolve(base, s, st.rig[a], a, job, mem_before, basis, set.cfg, skeleton, now);
    g_ik_stat[a][0].store(r.reach_cm, std::memory_order_relaxed);
    g_ik_stat[a][1].store(r.len_cm, std::memory_order_relaxed);
    g_ik_stat[a][2].store(clamp_cm, std::memory_order_relaxed);
    if (!set.cfg.dry) g_ik_applied.fetch_add(1, std::memory_order_relaxed);
    return true;
  };
  const auto right_final = [&](gta4_vr_armik::Mat34* out) {
    *out = armrdr::LoadMat34BE(armrdr::GlobalAt(base, s, st.rig[1].abs[st.rig[1].rig.wristRel]));
    return true;
  };
  const uint32_t bend0 = st.sup_log.bend, derived0 = st.aim_log.derived;
  const sup::ArmsOut ao = sup::RunArms(ain, amem, solve, right_final);
  {  // WPN P4: the shot follows the bent barrel (gta4_vr_weapon.cpp ShootHandRay) - only when the right wrist really
     // took the bent aim this update (AimSource derived + bent; a refused aim leaves the barrel and the shot unbent)
    const bool wrist_bent = bend && st.sup_log.bend != bend0 && st.aim_log.derived != derived0;
    std::lock_guard<std::mutex> lock(gta4_vr_weapon::g_bend_mu);
    gta4_vr_weapon::g_bend.on = wrist_bent;
    gta4_vr_weapon::g_bend.to = {bend_to.x, bend_to.y, bend_to.z};
    gta4_vr_weapon::g_bend.calibrated = calibrated;
    gta4_vr_weapon::g_bend.from = {hold_aim.x, hold_aim.y, hold_aim.z};
    gta4_vr_weapon::g_bend.pivot = {hold_at.x, hold_at.y, hold_at.z};
    gta4_vr_weapon::g_bend.ms = now;
  }
  for (int a = 0; a < 2; ++a) {
    ArmRdrArmStats& ss = st.arm[a];
    ss.g = hin[a].grip;
    ss.t = hin[a].trigger;
    ss.w = ao.w[a];
    if (ao.notarget[a]) ++ss.notarget;
  }
  // Every solve job failed: nothing was written -> the classic path for this update (fail closed, counted).
  const bool handled = armrdr::RdrHandled(ao.jobs, ao.applied);
  if (!handled) ++st.refuse_pose;
  ArmRdrLogSummary(st, now);
  return handled;
}

// One DRIVING arm from ApplyArmIk's car loop, after the wheel logic chose this update's hand `g` (controller, rim
// socket / blend, or the held last pose) and the clip <-> IK weight w_arm (> 0), BEFORE its classic w_arm blend and
// solve. True = PoseArm posed this arm (target TargetFromGripHand(g), weight w_arm, fingers CarArmJob: Free / the
// clip's on the rim by w_rim); the caller skips its classic solve of this arm. False (switch off, refusal, failure) =
// the classic car solve of this arm runs exactly as before. `open` = the classic path's finger opening (GTA4Wheel log
// only).
bool ArmRdrCar(uint8_t* base, uint32_t skeleton, int arm, const gta4_vr_body::GripHand& g, float w_arm, float open) {
  using namespace gta4_quest_vr;
  const ArmRdrSettings& set = ReadArmRdrSettings();
  if (!set.on || !set.cfg.car || arm < 0 || arm > 1) return false;
  ArmRdrState& st = g_armrdr;
  const int64_t now = ArmRdrNowMs();
  ArmRdrCarStats& cs = st.car[arm];
  ++cs.calls;
  armrdr::ArmMemory& mem = st.car_mem[arm];
  const auto refuse = [&](uint32_t& counter, bool keep_memory) {
    ++counter;
    if (keep_memory) mem.savedValid = mem.savedFingerValid = false;
    else mem = armrdr::ArmMemory{};
    ArmRdrLogSummary(st, now);
    return false;
  };
  if (st.r5_skeleton != skeleton) return refuse(st.car_refuse_ptr, false);
  armrdr::GuestSkel s;
  const char* why = "";
  if (!armrdr::ReadGuestSkel(base, skeleton, st.r5, &s, &why)) {
    const bool r5 = std::strcmp(why, "R5") == 0;  // the stack-buffer update: classic for it, the memory is kept
    return refuse(r5 ? st.car_refuse_r5 : st.car_refuse_ptr, r5);
  }
  if (!ArmRdrEnsureRig(base, skeleton, s, now)) return refuse(st.car_refuse_rig, false);
  // A gap (the car path left / the switch was off) restarts the solver memory (lastPerp / hinge).
  if (st.car_last_ms[arm] > 0 && now - st.car_last_ms[arm] > int64_t(set.cfg.pause_s * 1000.0f)) mem = armrdr::ArmMemory{};
  st.car_last_ms[arm] = now;
  const armrdr::GtaArmRig& rig = st.rig[arm];
  const bool right = arm == 1;
  gta4_vr_armik::Mat34 target;
  if (!armrdr::TargetFromGripHand({g.wrist.x, g.wrist.y, g.wrist.z}, {g.knuckle.x, g.knuckle.y, g.knuckle.z},
                                  {g.second.x, g.second.y, g.second.z}, rig.rig.hand, &target)) {
    ++cs.fail;
    ArmRdrLogSummary(st, now);
    return false;
  }
  float grip = 0.0f, trigger = 0.0f;
  quest_xr::GetGripTrigger(arm, &grip, &trigger);
  const float w_rim = g_rim_blend[arm].w;  // the rim blend of this update (held: the last one)
  const armrdr::ArmJob job = armrdr::CarArmJob(target, w_arm, w_rim, grip, trigger);
  cs.w = job.weight;
  cs.wrim = w_rim;
  if (!job.solve) {
    ++cs.fail;
    ArmRdrLogSummary(st, now);
    return false;
  }
  const gta4_vr_armik::Vec3 clav_r = armrdr::LoadMat34BE(armrdr::GlobalAt(base, s, st.rig[1].abs[0])).d;
  const gta4_vr_armik::Vec3 clav_l = armrdr::LoadMat34BE(armrdr::GlobalAt(base, s, st.rig[0].abs[0])).d;
  const armrdr::Basis basis = armrdr::BodyBasis(clav_r, clav_l, {0.0f, 0.0f, 1.0f});
  const armrdr::SolveResult r = armrdr::SolveArmGuest(base, s, rig, right, job, mem, basis, set.cfg);
  if (!r.ok) {  // nothing written: this arm's classic car solve
    ++cs.fail;
    ArmRdrLogSummary(st, now);
    return false;
  }
  ++cs.applied;
  if (job.fingers == gta4_vr_armik::FingerMode::Native) ++cs.rim;
  else if (job.finger_share < 1.0f) ++cs.fblend;
  const float clamp_cm = r.out.ik.clampedBy * 100.0f;
  g_ik_stat[arm][0].store(r.reach_cm, std::memory_order_relaxed);
  g_ik_stat[arm][1].store(r.len_cm, std::memory_order_relaxed);
  g_ik_stat[arm][2].store(clamp_cm, std::memory_order_relaxed);
  g_car_mode[arm].store(g_last_mode[arm], std::memory_order_relaxed);
  g_car_open[arm].store(open * w_arm, std::memory_order_relaxed);
  StoreMaxAbs(g_car_twist[arm], r.out.twist / gta4_vr_armik::kDegToRad);
  if (!set.cfg.dry) g_ik_applied.fetch_add(1, std::memory_order_relaxed);
  ArmRdrLogSummary(st, now);
  return true;
}

// ---- VR bug 1: the knock-down release, stepped by ApplyArmIk on EVERY skeleton update of the
// player (before the g_on_foot early return, so the hold sees the ragdoll frames). Reads this update's ped directly:
// the ragdoll byte, IS_CHAR_GETTING_UP's tasks and the knock view's head override (camera hook stamp). Log GTA4Arm
// "knock release N start / end" (the device proof: `late` = updates with an RDR arm weight > 0 more than ramp_s + 50 ms
// into the release must be 0; `classic` = classic-path updates skipped).
struct ArmKnockLog {
  armrdr::KnockArmState st;
  uint32_t frames = 0, classic = 0, late = 0;
  float w_max_late = 0.0f;
};
ArmKnockLog g_arm_knock;  // skeleton thread only
uint32_t ArmKnockRelease(const uint8_t* base, int64_t now) {
  using namespace gta4_quest_vr;
  const armrdr::ArmRdrConfig& cfg = ReadArmRdrSettings().cfg;
  ArmKnockLog& k = g_arm_knock;
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  armrdr::KnockArmIn in;
  if (ped) {
    in.ragdoll = armrdr::Be32(base + ped + 1800) == 6u;  // IS_PED_RAGDOLL (sub_825C72C8)
    in.getting_up = gta4_vr_loco::GettingUp(base, ped);  // IS_CHAR_GETTING_UP (sub_825A3E20)
  }
  in.knock_view = gta4_vr::KnockOverrideRecent(now);
  const bool was = k.st.released;
  const uint32_t bits = armrdr::KnockArmStep(k.st, in, now, cfg.knock, cfg.knock_hold_ms);
  if (bits && !was) {
    k.frames = k.classic = k.late = 0;
    k.w_max_late = 0.0f;
    __android_log_print(ANDROID_LOG_WARN, "GTA4Arm",
                        "knock release %u start: bits 0x%X (ragdoll %d getup %d view %d) | rdr weight L %.2f R %.2f | "
                        "hold %d ms",
                        k.st.episodes, bits, int(in.ragdoll), int(in.getting_up), int(in.knock_view),
                        g_armrdr.mem[0].weight, g_armrdr.mem[1].weight, cfg.knock_hold_ms);
  } else if (!bits && was) {
    __android_log_print(ANDROID_LOG_WARN, "GTA4Arm",
                        "knock release %u end: %.2f s, %u updates, bits 0x%X, classic skipped %u, late %u (max w %.2f) "
                        "-> %s",
                        k.st.episodes, float(now - k.st.start_ms) * 0.001f, k.frames, k.st.bits, k.classic, k.late,
                        k.w_max_late, k.late == 0 ? "RELEASED" : "ARMS POSED");
  }
  if (bits) ++k.frames;
  return bits;
}
// After ArmRdrFoot in a released update: the RDR arms must have ramped out (ramp_s) by now.
void ArmKnockAfterRdr(int64_t now) {
  ArmKnockLog& k = g_arm_knock;
  if (!k.st.released) return;
  const float ramp_ms = ReadArmRdrSettings().cfg.ramp_s * 1000.0f + 50.0f;
  const float w = std::max(g_armrdr.mem[0].weight, g_armrdr.mem[1].weight);
  if (float(now - k.st.start_ms) > ramp_ms && w > 0.0f) {
    ++k.late;
    k.w_max_late = std::max(k.w_max_late, w);
  }
}
