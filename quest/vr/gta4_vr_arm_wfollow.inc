// The guest glue of debug.gta4.vr_arm_wfollow (gta4_vr_arm_wfollow.h has the facts, the decision and the math).
// Included by gta4_vr_ik.cpp INSIDE its anonymous namespace, after gta4_vr_arm_rdr.inc; the extern "C" hooks
// sub_823270D0 and sub_823D6EE8 at the end of gta4_vr_ik.cpp call WFollowWeaponUpdate / WFollowHandPlace. Mode 0
// (default): one relaxed atomic load, then the game's function.

namespace wf = gta4_vr_wfollow;

// wf::Publish is a single-writer seqlock: hook A (the skeleton thread) and hook B's re-assert (the site's thread) both
// publish S, so every publisher takes this mutex (readers stay lock-free).
std::mutex g_wf_publish_mu;
void WFollowPublish(const wf::Snap& v) {
  std::lock_guard<std::mutex> lock(g_wf_publish_mu);
  wf::Publish(wf::g_snap, v);
}

// The player's skeleton update (sub_828D5060 hook, before __imp__): counted only while the mode or the probe is on (hook B
// probe fix: the counter is only read by the follow modes, so counting under the probe changes nothing else).
void WFollowNoteSkeletonUpdate() {
  if (wf::g_hook270.load(std::memory_order_relaxed) & (wf::kHook270Follow | wf::kHook270Probe))
    wf::g_updates.fetch_add(1, std::memory_order_relaxed);
}

// ArmRdrFoot's solve of the RIGHT arm wrote its chain (not dry): publish S (the wrist global) for the weapon update and
// keep the whole chain for the hook B drift check (no re-assert: nothing is written from here).
void WFollowAfterRightSolve(uint8_t* base, const armrdr::GuestSkel& s, const armrdr::GtaArmRig& rig,
                            const armrdr::ArmMemory& right, uint32_t skeleton, int64_t now_ms) {
  if (wf::g_mode.load(std::memory_order_relaxed) <= 0 || !right.savedValid) return;
  wf::Snap v;
  v.s = right.savedWrist;
  v.update = wf::g_updates.load(std::memory_order_relaxed);
  v.ms = now_ms;
  v.tid = int32_t(gettid());
  v.bone = rig.abs[rig.rig.wristRel];
  v.skeleton = skeleton;
  WFollowPublish(v);
  ArmRdrState& st = g_armrdr;
  const int n = std::min(rig.rig.count, int(gta4_vr_armik::kMaxArm));
  for (int k = 0; k < n; ++k) st.hb_chain[k] = armrdr::LoadMat34BE(armrdr::GlobalAt(base, s, rig.abs[k]));
  st.hb_n = n;
}

// WPN P2: ArmRdrFoot's solve of the LEFT arm wrote its chain: publish S_L while the weapon is held in the left hand.
void WFollowAfterLeftSolve(const armrdr::GuestSkel& s, const armrdr::GtaArmRig& left_rig,
                           const armrdr::GtaArmRig& right_rig, const armrdr::ArmMemory& left, uint32_t skeleton,
                           int64_t now_ms) {
  (void)s;
  if (!wf::g_left_hold.load(std::memory_order_relaxed) || !left.savedValid) return;
  wf::Snap v;
  v.s = left.savedWrist;
  v.update = wf::g_updates.load(std::memory_order_relaxed);
  v.ms = now_ms;
  v.tid = int32_t(gettid());
  v.bone = left_rig.abs[left_rig.rig.wristRel];
  v.skeleton = skeleton;
  wf::g_right_bone.store(right_rig.abs[right_rig.rig.wristRel], std::memory_order_relaxed);
  wf::Publish(wf::g_snap_left, v);  // the only publisher of g_snap_left (the skeleton thread)
}

// ArmRdrBeforeUpdate (the next update, before __imp__): how many bones of the right-arm chain we wrote were re-posed
// since, split by the aim task (hook B groundwork, count only).
void WFollowHookBCheck(const uint8_t* base, uint32_t globals) {
  ArmRdrState& st = g_armrdr;
  const int n = st.hb_n;
  st.hb_n = 0;
  if (n <= 0 || wf::g_mode.load(std::memory_order_relaxed) <= 0) return;
  int moved = 0;
  float cm = 0.f;
  for (int k = 0; k < n; ++k) {
    const int idx = st.rig[1].abs[k];
    const armrdr::Drift d =
        armrdr::WristDrift(armrdr::LoadMat34BE(base + globals + uint32_t(idx) * armrdr::kGlobalStride), st.hb_chain[k]);
    if (!d.moved) continue;
    ++moved;
    cm = std::max(cm, d.cm);
  }
  std::lock_guard<std::mutex> lock(wf::g_stats_mutex);
  wf::AddHookB(wf::g_stats, gta4_quest_vr::g_player_task6.load(std::memory_order_relaxed), moved, cm);
}

// The summary groups (ArmRdrLogSummary): the window's text of both sites, then a new window.
void WFollowLog(char* out, size_t n, char* out_d6, size_t n_d6) {
  std::lock_guard<std::mutex> lock(wf::g_stats_mutex);
  const int mode = wf::g_mode.load(std::memory_order_relaxed);
  wf::Format(out, n, wf::g_stats, mode);
  wf::FormatD6(out_d6, n_d6, wf::g_stats, mode);
  wf::g_stats = wf::Stats{};
}

uint16_t WfBe16(const uint8_t* p) {
  uint16_t v;
  std::memcpy(&v, p, 2);
  return __builtin_bswap16(v);
}

void HookBWeaponSite(PPCContext& ctx, uint8_t* base);  // gta4_vr_arm_hookb.inc: site W (the player's weapon, entry)

// The player's weapon placed from the hand in this call (the gates of WFollowWeaponUpdate, read before the call).
bool WfPlacementPath(const uint8_t* base, uint32_t obj, bool* player_out) {
  using namespace gta4_quest_vr;
  *player_out = false;
  if (!armrdr::GuestPtr(obj) || (WfBe16(base + obj + wf::kObjKind) & 15u) != wf::kObjKindWeapon) return false;
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  if (!armrdr::GuestPtr(ped)) return false;
  const uint32_t owner = armrdr::Be32(base + obj + wf::kObjOwner);
  if (!wf::PlayerWeapon(obj, armrdr::Be32(base + ped + wf::kPedWeaponObject), owner, ped)) return false;
  *player_out = true;
  return wf::OwnerTypeOk(armrdr::Be32(base + owner + wf::kOwnerFlags40)) &&
         !wf::Bit36Set(armrdr::Be32(base + obj + wf::kObjFlags36)) &&
         (armrdr::Be32(base + ped + wf::kPedFlags620) & wf::kHandBit) != 0 &&
         armrdr::Be32(base + obj + wf::kObjModel) != 0;
}

// H: the global matrix of `bone` of the player skeleton (the one sub_8217DBE0 reads: *(skel+20) + idx * 64).
bool WfHand(const uint8_t* base, uint32_t skeleton, int32_t bone, gta4_vr_armik::Mat34* h) {
  if (!armrdr::GuestPtr(skeleton)) return false;
  const uint32_t globals = armrdr::Be32(base + skeleton + 20);
  const uint32_t data = armrdr::Be32(base + skeleton + 4);
  const int count = armrdr::GuestPtr(data) ? int(WfBe16(base + data + 20)) : 0;
  if (!armrdr::GuestPtr(globals) || bone < 0 || bone >= count) return false;
  *h = armrdr::LoadMat34BE(base + globals + uint32_t(bone) * armrdr::kGlobalStride);
  return true;
}

// Mode 2 / 3: W' through the game's own virtual with the game's arguments of that site (obj, &W', 0, r6; return address
// lr), the matrix in the dead matrix slot `buf` of the frame that just returned, then sub_8244D3D8(obj) as the game
// calls it right after vtbl[+4] at both sites (lr + 8 = its return address there). Our callee frame starts 512 bytes
// below the caller's r1 (below that slot).
void WFollowPut(PPCContext& ctx, uint8_t* base, uint32_t obj, uint32_t fn, uint32_t buf, uint32_t r6, uint32_t lr,
                const gta4_vr_armik::Mat34& wput) {
  armrdr::StoreMat34BE(base + buf, wput);  // rows x y z; the w lanes stay what the slot held
  const PPCContext saved = ctx;
  ctx.r1.u32 = (saved.r1.u32 - 512u) & ~0xFu;
  ctx.r3.u64 = obj;
  ctx.r4.u64 = buf;
  ctx.r5.u64 = 0;
  ctx.r6.u64 = r6;
  ctx.lr = lr;
  REX_CALL_INDIRECT_FUNC(fn);
  ctx = saved;
  ctx.r1.u32 = (saved.r1.u32 - 512u) & ~0xFu;
  ctx.r3.u64 = obj;
  ctx.lr = lr + 8;
  sub_8244D3D8(ctx, base);
  ctx = saved;
  // Draw fix: the weapon is DRAWN from its own skeleton's global matrices, which sub_823270D0 rebuilds from the object
  // matrix with sub_8244C920(obj) at its end (G18, after sub_82518880). Without this call the drawn weapon stays where
  // the game's own placement put it (the right hand) while obj+32 is ours (left hand / flight).
  if (wf::g_draw_fix.load(std::memory_order_relaxed) > 0) {
    ctx.r1.u32 = (saved.r1.u32 - 512u) & ~0xFu;
    ctx.r3.u64 = obj;
    ctx.lr = lr + 8;
    sub_8244C920(ctx, base);
    ctx = saved;
    wf::g_draw_fixed.fetch_add(1, std::memory_order_relaxed);
  }
}

// The earlier version left-hand draw mode 2: the ped whose *(ped+624) left-hand bit we set (0 = none); cleared on the
// first weapon update without the left hold (the weapon-update thread only).
uint32_t g_wf_native_ped = 0;
void WfStoreBe32(uint8_t* p, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(p, &v, 4);
}
void WfNativeClear(uint8_t* base) {
  if (!g_wf_native_ped) return;
  if (armrdr::GuestPtr(g_wf_native_ped))
    WfStoreBe32(base + g_wf_native_ped + wf::kPedFlags624,
                      armrdr::Be32(base + g_wf_native_ped + wf::kPedFlags624) & ~wf::kPedLeftHandBit);
  g_wf_native_ped = 0;
}

gta4_vr_armik::Mat34 WfPlaceGrip(const gta4_vr_armik::Mat34& wrist, const gta4_vr_armik::Mat34& h,
                                  const gta4_vr_armik::Mat34& w, const wf::LeftMirror* left = nullptr) {
  const int type = gta4_quest_vr::g_player_weapon.load(std::memory_order_relaxed);
  if (!left && type != 7 && type != 9 && type != 12 && type != 13) return wf::Follow(wrist,h,w);
  wf::LeftMirror rig;
  if (left) rig = *left;
  else {
    std::lock_guard<std::mutex> lock(wf::g_left_mirror_mu);
    rig = wf::g_left_mirror;
  }
  const int bore = type >= 0 && type < gta4_vr_weapon::kTypes ?
      gta4_vr_weapon::g_auto_axis[type].load(std::memory_order_relaxed) : 0;
  return wf::HeldFirearm(wrist,h,w,rig,type,bore,left != nullptr);
}

// The player's sniper rifle after a placement: published for the scope lens (quest_head.h ScopeGun). `h` / `w` = the wrist
// and the weapon as the game itself placed it in this call, null when it did not.
std::mutex g_scope_gun_mu;
gta4_vr_scopegun::GripRel g_scope_rel[2];
void ScopeGunPlaced(const uint8_t* base, uint32_t obj, const gta4_vr_armik::Mat34* h, const gta4_vr_armik::Mat34* w) {
  using namespace gta4_quest_vr;
  if (gta4_vr_weapon::g_mode.load(std::memory_order_relaxed) != gta4_vr_weapon::kRdr1) return;
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  int type = -1;
  if (!armrdr::GuestPtr(ped) || !gta4_vr_wprobe::MemWeaponType(base, ped, &type) || (type != 16 && type != 17)) return;
  gta4_vr_armik::Mat34 now;
  if (!gta4_vr_wprobe::WeaponMatrix(base, obj, &now) || !gta4_vr_wprobe::Orthonormal(now, 5e-2f)) return;
  gta4_vr_armik::HandFrame right;
  {
    std::lock_guard<std::mutex> lock(wf::g_left_mirror_mu);
    right = wf::g_left_mirror.right;
  }
  gta4_vr_armik::Mat34 steady, move;
  {
    std::lock_guard<std::mutex> lock(g_scope_gun_mu);
    gta4_vr_scopegun::GripRel& rel = g_scope_rel[type - 16];
    if (h && w && gta4_vr_wprobe::Orthonormal(*h, 5e-2f) && gta4_vr_wprobe::Orthonormal(*w, 5e-2f))
      gta4_vr_scopegun::NoteRel(rel, *h, *w);
    if (!gta4_vr_scopegun::SteadyGun(right, rel, type,
                                     gta4_vr_weapon::g_auto_axis[type].load(std::memory_order_relaxed), &steady))
      return;
  }
  VrHands hands;
  {
    std::lock_guard<std::mutex> lock(g_hands_mutex);
    hands = g_hands;
  }
  const int a = wf::g_left_hold.load(std::memory_order_relaxed) ? 0 : 1;
  if (!hands.valid[a]) return;
  const auto v = [](const float* p) { return gta4_vr_armik::Vec3{p[0], p[1], p[2]}; };
  const gta4_vr_armik::Mat34 grip{v(hands.x[a]), v(hands.y[a]), v(hands.z[a]), v(hands.pos[a])};
  if (!gta4_vr_scopegun::Correction(grip, now, steady, &move)) return;
  quest_xr::ScopeGun gun;
  gun.serial = hands.pose_serial;
  gun.type = type;
  gun.hand = a;
  const gta4_vr_armik::Vec3* from[4] = {&move.a, &move.b, &move.c, &move.d};
  float* to[4] = {gun.x, gun.y, gun.z, gun.d};
  for (int i = 0; i < 4; ++i) to[i][0] = from[i]->x, to[i][1] = from[i]->y, to[i][2] = from[i]->z;
  quest_xr::SetScopeGun(gun);
}

bool WfCodeAddr(uint32_t fn) { return uint64_t(uint32_t(fn - uint32_t(REX_CODE_BASE))) < uint64_t(REX_CODE_SIZE); }

// WPN P2: re-place the player's weapon on the left wrist after the game placed it from the RIGHT hand at this site
// (`bone` = the hand index it placed from, `h` its matrix). False = refused (counted).
bool WFollowLeftPut(PPCContext& ctx, uint8_t* base, uint32_t obj, int32_t bone, uint32_t skeleton, uint32_t fn,
                    uint32_t buf, uint32_t r6, uint32_t lr, gta4_vr_armik::Mat34* wput) {
  wf::Snap sl;
  gta4_vr_armik::Mat34 h, w, sL;
  const int64_t now = ArmRdrNowMs();
  const int32_t rb = wf::g_right_bone.load(std::memory_order_relaxed), lb = wf::g_left_bone.load(std::memory_order_relaxed);
  int why = -1;
  if (!armrdr::GuestPtr(skeleton)) why = wf::kLNoSkel;
  else if (rb < 0 || lb < 0) why = wf::kLNoBones;
  else if (bone != rb && bone != lb) why = wf::kLNoBones;
  else if (!WfHand(base, skeleton, bone, &h) || !gta4_vr_wprobe::Orthonormal(h, 5e-2f)) why = wf::kLHand;
  else if (!gta4_vr_wprobe::WeaponMatrix(base, obj, &w)) why = wf::kLWeapon;
  else if (!WfCodeAddr(fn)) why = wf::kLCode;
  bool fromSolve = false;
  if (why < 0) {  // S_L: our fresh left solve (<= 250 ms, this skeleton), else the left wrist as drawn now
    fromSolve = wf::ReadSnap(wf::g_snap_left, &sl) && sl.skeleton == skeleton && now >= sl.ms && now - sl.ms <= 250 &&
                gta4_vr_wprobe::Orthonormal(sl.s, 5e-2f);
    if (fromSolve) sL = sl.s;
    else if (!WfHand(base, skeleton, lb, &sL) || !gta4_vr_wprobe::Orthonormal(sL, 5e-2f)) why = wf::kLOrtho;
  }
  if (why >= 0) {
    wf::g_left_refused.fetch_add(1, std::memory_order_relaxed);
    wf::g_left_why[why].fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  (fromSolve ? wf::g_left_from_solve : wf::g_left_from_bone).fetch_add(1, std::memory_order_relaxed);
  if (bone != rb) wf::g_left_other_bone.fetch_add(1, std::memory_order_relaxed);  // the game placed from another bone
  gta4_vr_armik::Vec3 right{1.f, 0.f, 0.f};
  {
    std::lock_guard<std::mutex> lock(gta4_quest_vr::g_hands_mutex);
    const float* r = gta4_quest_vr::g_hands.body_right;
    right = {r[0], r[1], r[2]};
  }
  wf::LeftMirror mirror;
  {
    std::lock_guard<std::mutex> lock(wf::g_left_mirror_mu);
    mirror = wf::g_left_mirror;
  }
  if (bone == lb) {
    // A native left attachment has already applied the hand conversion.
    *wput = wf::Follow(sL, h, w);
  } else if (mirror.valid) {
    *wput = WfPlaceGrip(sL, h, w, &mirror);
    wf::g_left_measured.fetch_add(1, std::memory_order_relaxed);
  } else {
    *wput = wf::FollowLeft(sL, h, w, right);
    wf::g_left_assumed.fetch_add(1, std::memory_order_relaxed);
  }
  WFollowPut(ctx, base, obj, fn, buf, r6, lr, *wput);
  ScopeGunPlaced(base, obj, bone == rb ? &h : nullptr, &w);
  wf::g_left_placed.fetch_add(1, std::memory_order_relaxed);
  return true;
}

// WPN P2: sub_823270D0 while the weapon is in the left hand: the game's function, then (only when it placed the player's
// weapon from the hand in this call: the owner type, bit 31 of *(obj+36) clear, the hand branch) W'_L on the left wrist,
// the velocity / move fields from the position placed (as mode 2).
void WFollowLeftUpdate(PPCContext& ctx, uint8_t* base) {
  using namespace gta4_quest_vr;
  bool player = false;
  const uint32_t obj = ctx.r3.u32, r1 = ctx.r1.u32;
  const bool path = WfPlacementPath(base, obj, &player);
  gta4_vr_armik::Mat34 w0;
  const bool old_ok = path && gta4_vr_wprobe::WeaponMatrix(base, obj, &w0);
  const int render = wf::g_left_render.load(std::memory_order_relaxed);  // The earlier version left-hand draw
  if (render == 2 && player) {  // the game's own left-hand mode: it places from bone 1219 itself
    const uint32_t p = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
    if (armrdr::GuestPtr(p)) {
      WfStoreBe32(base + p + wf::kPedFlags624, armrdr::Be32(base + p + wf::kPedFlags624) | wf::kPedLeftHandBit);
      g_wf_native_ped = p;
      wf::g_left_native.fetch_add(1, std::memory_order_relaxed);
    }
  } else {
    WfNativeClear(base);
  }
  if (old_ok && wf::g_left_last_put_ms && ArmRdrNowMs() - wf::g_left_last_put_ms <= 200) {  // Render check
    const float dx = w0.d.x - wf::g_left_last_put.x, dy = w0.d.y - wf::g_left_last_put.y, dz = w0.d.z - wf::g_left_last_put.z;
    const uint32_t mm = uint32_t(std::sqrt(dx * dx + dy * dy + dz * dz) * 1000.f);
    if (mm <= 10) {
      wf::g_left_keep.fetch_add(1, std::memory_order_relaxed);
    } else {
      wf::g_left_moved.fetch_add(1, std::memory_order_relaxed);
      uint32_t was = wf::g_left_moved_max_mm.load(std::memory_order_relaxed);
      while (mm > was && !wf::g_left_moved_max_mm.compare_exchange_weak(was, mm, std::memory_order_relaxed)) {
      }
    }
  }
  __imp__sub_823270D0(ctx, base);
  if (!player) return;
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  Gta4VrWeaponMeasureBore(ctx, base, ped, obj);
  if (!path || !old_ok || render == 2) return;
  const uint32_t vt = armrdr::Be32(base + obj);
  const uint32_t fn = armrdr::GuestPtr(vt) ? armrdr::Be32(base + vt + 4) : 0;
  gta4_vr_armik::Mat34 wput;
  if (!WFollowLeftPut(ctx, base, obj, int16_t(WfBe16(base + obj + wf::kObjBone)),
                      g_player_skeleton.load(std::memory_order_relaxed), fn, wf::OutAddr(r1), wf::VtR6(wf::kSite270),
                      wf::kRet270, &wput))
    return;
  wf::g_left_last_put = wput.d;
  wf::g_left_last_put_ms = ArmRdrNowMs();
  if (render == 1) {  // the hand bone the game keeps for this weapon = our left wrist (the draw follows it?)
    const int32_t lb = wf::g_left_bone.load(std::memory_order_relaxed);
    if (lb > 0 && lb < 0x8000) {
      const uint16_t be = __builtin_bswap16(uint16_t(lb));
      std::memcpy(base + obj + wf::kObjBone, &be, 2);
      wf::g_left_480.fetch_add(1, std::memory_order_relaxed);
    }
  }
  const wf::Motion m = wf::MotionOf(wput.d, w0.d, armrdr::BeF(base + wf::kVelScaleAddr), armrdr::BeF(base + wf::kMoveEpsAddr));
  const uint32_t vel = wf::VelAddr(obj);
  armrdr::StoreBeF(base + vel, m.vel.x);
  armrdr::StoreBeF(base + vel + 4, m.vel.y);
  armrdr::StoreBeF(base + vel + 8, m.vel.z);
  armrdr::StoreBeF(base + obj + wf::kObjMove, m.move_set ? m.move : armrdr::BeF(base + wf::kMoveInitAddr));
}

// WPN P3: the flight pose of the thrown pistol now (the hook's clock = the holsters' steady clock). False = none.
bool TossPoseNow(gta4_vr_armik::Mat34* w) {
  gta4_vr_toss::Arc a;
  {
    std::lock_guard<std::mutex> lock(wf::g_toss_mu);
    a = wf::g_toss_arc;
  }
  gta4_vr_toss::M3 r;
  gta4_vr_toss::V3 p;
  const uint64_t now = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch()).count());
  if (!gta4_vr_toss::EvalPose(a, now, r, p)) return false;
  *w = wf::TossToMat(r, p);
  return gta4_vr_wprobe::Orthonormal(*w, 5e-2f);
}

void WFollowWeaponUpdateInner(PPCContext& ctx, uint8_t* base);

// WPN P3 (g_toss_watch): sub_823270D0 while the player holds a tossable pistol or it flies. Flying: the game's function,
// then (only when it placed the player's weapon from the hand in this call, as WFollowLeftUpdate) the flight pose and the
// velocity / move fields from it. Else: the usual path, then the shown matrix of the player's weapon is recorded.
void TossWeaponSite(PPCContext& ctx, uint8_t* base) {
  using namespace gta4_quest_vr;
  const uint32_t obj = ctx.r3.u32, r1 = ctx.r1.u32;
  if (!wf::g_toss_fly.load(std::memory_order_relaxed)) {
    WFollowWeaponUpdateInner(ctx, base);
    const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
    if (!armrdr::GuestPtr(obj) || !armrdr::GuestPtr(ped) || (WfBe16(base + obj + wf::kObjKind) & 15u) != wf::kObjKindWeapon ||
        !wf::PlayerWeapon(obj, armrdr::Be32(base + ped + wf::kPedWeaponObject), armrdr::Be32(base + obj + wf::kObjOwner), ped))
      return;
    gta4_vr_armik::Mat34 w;
    if (!gta4_vr_wprobe::WeaponMatrix(base, obj, &w) || !gta4_vr_wprobe::Orthonormal(w, 5e-2f)) return;
    std::lock_guard<std::mutex> lock(wf::g_toss_mu);
    wf::g_toss_shown.m = w;
    wf::g_toss_shown.ms = ArmRdrNowMs();
    wf::g_toss_shown.ok = true;
    return;
  }
  bool player = false;
  const bool path = WfPlacementPath(base, obj, &player);
  gta4_vr_armik::Mat34 w0;
  const bool old_ok = path && gta4_vr_wprobe::WeaponMatrix(base, obj, &w0);
  __imp__sub_823270D0(ctx, base);
  if (!player || !path || !old_ok) return;
  const uint32_t vt = armrdr::Be32(base + obj);
  const uint32_t fn = armrdr::GuestPtr(vt) ? armrdr::Be32(base + vt + 4) : 0;
  gta4_vr_armik::Mat34 wput;
  if (!WfCodeAddr(fn) || !TossPoseNow(&wput)) {
    wf::g_toss_refused.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  WFollowPut(ctx, base, obj, fn, wf::OutAddr(r1), wf::VtR6(wf::kSite270), wf::kRet270, wput);
  wf::g_toss_placed.fetch_add(1, std::memory_order_relaxed);
  const wf::Motion m = wf::MotionOf(wput.d, w0.d, armrdr::BeF(base + wf::kVelScaleAddr), armrdr::BeF(base + wf::kMoveEpsAddr));
  const uint32_t vel = wf::VelAddr(obj);
  armrdr::StoreBeF(base + vel, m.vel.x);
  armrdr::StoreBeF(base + vel + 4, m.vel.y);
  armrdr::StoreBeF(base + vel + 8, m.vel.z);
  armrdr::StoreBeF(base + obj + wf::kObjMove, m.move_set ? m.move : armrdr::BeF(base + wf::kMoveInitAddr));
}

// sub_823270D0 (the weapon object's per-frame update, virtual only: no direct caller in the generated code).
void WFollowWeaponUpdate(PPCContext& ctx, uint8_t* base) {
  if (g_wf_native_ped && !wf::g_left_hold.load(std::memory_order_relaxed)) WfNativeClear(base);  // Mode 2 off
  if (wf::g_toss_watch.load(std::memory_order_relaxed)) [[unlikely]] {  // WPN P3 THROW WEAPON
    TossWeaponSite(ctx, base);
    return;
  }
  WFollowWeaponUpdateInner(ctx, base);
}
void WFollowWeaponUpdateInner(PPCContext& ctx, uint8_t* base) {
  if (!wf::g_left_hold.load(std::memory_order_relaxed)) WfNativeClear(base);  // The native left bit off again
  // One relaxed load while wfollow, the probe and hook B are all off (default): the game's function only.
  const uint32_t hooks = wf::g_hook270.load(std::memory_order_relaxed);
  if (wf::g_left_hold.load(std::memory_order_relaxed)) [[unlikely]] {  // WPN P2: the weapon in the left hand
    if (hooks & wf::kHook270HookB) HookBWeaponSite(ctx, base);
    WFollowLeftUpdate(ctx, base);
    return;
  }
  if (!hooks) {
    __imp__sub_823270D0(ctx, base);
    return;
  }
  if (hooks & wf::kHook270HookB) HookBWeaponSite(ctx, base);  // IK4 hook B: site W (sequence point, entry)
  const int mode = wf::g_mode.load(std::memory_order_relaxed);
  if (mode <= 0) {  // the probe / hook B only: count the player's placements from the hand (paired w2o), nothing else
    bool player = false;
    const bool path = WfPlacementPath(base, ctx.r3.u32, &player);
    __imp__sub_823270D0(ctx, base);
    if (path) wf::g_place_count.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  using namespace gta4_quest_vr;
  const uint32_t obj = ctx.r3.u32;
  const uint32_t r1 = ctx.r1.u32;
  // Before the call (read only): the kind test of G18:12394-12407, the two player links, the old position.
  const bool weapon = armrdr::GuestPtr(obj) && (WfBe16(base + obj + wf::kObjKind) & 15u) == wf::kObjKindWeapon;
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  const uint32_t owner = weapon ? armrdr::Be32(base + obj + wf::kObjOwner) : 0;
  const uint32_t ped_obj = armrdr::GuestPtr(ped) ? armrdr::Be32(base + ped + wf::kPedWeaponObject) : 0;
  const bool player = weapon && armrdr::GuestPtr(ped) && wf::PlayerWeapon(obj, ped_obj, owner, ped);
  // The placement path (else the function returns before writing its out matrix): the owner's +40 type bits
  // (G18:12415-12423) and *(obj+36) bit 31 (G18:12425-12431; set by sub_823D6EE8), and the hand branch inputs
  // (*(ped+620) & 0x80, *(obj+600)): all read before the call.
  wf::In in;
  in.mode = mode;
  in.player = player;
  if (player) {
    in.owner_type = wf::OwnerTypeOk(armrdr::Be32(base + owner + wf::kOwnerFlags40));
    in.bit36 = wf::Bit36Set(armrdr::Be32(base + obj + wf::kObjFlags36));
    in.branch = (armrdr::Be32(base + ped + wf::kPedFlags620) & wf::kHandBit) != 0 &&
                armrdr::Be32(base + obj + wf::kObjModel) != 0;
  }
  const bool path = player && in.owner_type && !in.bit36;
  gta4_vr_armik::Mat34 w0;
  const bool old_ok = player && gta4_vr_wprobe::WeaponMatrix(base, obj, &w0);
  __imp__sub_823270D0(ctx, base);
  if (!weapon) return;
  if (!player) {
    std::lock_guard<std::mutex> lock(wf::g_stats_mutex);
    ++wf::g_stats.calls;
    ++wf::g_stats.other;
    return;
  }
  Gta4VrWeaponMeasureBore(ctx, base, ped, obj);  // C2 WEAPON AIM RDR1 only (else one relaxed load): the barrel axis
  // After the call (read only): the bone it used, H, W, the matrix it passed, the vtable.
  in.bone_used = int16_t(WfBe16(base + obj + wf::kObjBone));
  in.skeleton = g_player_skeleton.load(std::memory_order_relaxed);
  in.updates_now = wf::g_updates.load(std::memory_order_relaxed);
  in.now_ms = ArmRdrNowMs();
  const bool h_ok = WfHand(base, in.skeleton, in.bone_used, &in.h);
  const bool w_ok = gta4_vr_wprobe::WeaponMatrix(base, obj, &in.w);
  const gta4_vr_armik::Mat34 out = armrdr::LoadMat34BE(base + wf::OutAddr(r1));
  const uint32_t vt = armrdr::Be32(base + obj);
  const uint32_t fn = armrdr::GuestPtr(vt) ? armrdr::Be32(base + vt + 4) : 0;
  in.have_snap = wf::ReadSnap(wf::g_snap, &in.snap);
  if (!h_ok || !w_ok) in.h.d = {NAN, NAN, NAN};  // -> kNonFinite (never a write from a matrix we could not read)
  wf::Why why = wf::Decide(in);
  const bool acts = wf::Acts(mode, wf::kSite270);
  if (why == wf::kOk && acts && !WfCodeAddr(fn)) why = wf::kBadVt;
  if (why == wf::kOk && acts && !old_ok) why = wf::kNonFinite;  // no old position: the velocity cannot be redone
  const int task6 = g_player_task6.load(std::memory_order_relaxed);
  bool placed = false, put_same = false;
  gta4_vr_armik::Mat34 wput, wback;
  if (why == wf::kOk && acts) {
    wput = WfPlaceGrip(in.snap.s, in.h, in.w);
    WFollowPut(ctx, base, obj, fn, wf::OutAddr(r1), wf::VtR6(wf::kSite270), wf::kRet270, wput);
    placed = true;
    put_same = gta4_vr_wprobe::WeaponMatrix(base, obj, &wback) && wf::SameMat(wback, wput);
    // The game's velocity / move fields from the position actually placed (G18:12682-12762, same constants; the
    // vector at (obj+560) & ~15 as the game's stvx).
    const wf::Motion m = wf::MotionOf(wput.d, w0.d, armrdr::BeF(base + wf::kVelScaleAddr),
                                      armrdr::BeF(base + wf::kMoveEpsAddr));
    const uint32_t vel = wf::VelAddr(obj);
    armrdr::StoreBeF(base + vel, m.vel.x);
    armrdr::StoreBeF(base + vel + 4, m.vel.y);
    armrdr::StoreBeF(base + vel + 8, m.vel.z);
    armrdr::StoreBeF(base + obj + wf::kObjMove, m.move_set ? m.move : armrdr::BeF(base + wf::kMoveInitAddr));
  }
  const bool placement = path && in.branch;  // the game placed from the hand in this call
  ScopeGunPlaced(base, obj, placement && h_ok ? &in.h : nullptr, w_ok ? &in.w : nullptr);
  const bool after_d6 = wf::SameUpdate(wf::g_markD6.load(std::memory_order_relaxed), in.updates_now);
  if (placement) {
    wf::g_mark270.store(wf::UpdateMark(in.updates_now), std::memory_order_relaxed);
    wf::g_place_count.fetch_add(1, std::memory_order_relaxed);  // hook B probe fix (paired w2o)
  }
  const int32_t tid = int32_t(gettid());
  wf::g_tid270.store(tid, std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(wf::g_stats_mutex);
  wf::Stats& st = wf::g_stats;
  ++st.calls;
  ++st.player;
  if (after_d6) ++st.after_d6;
  wf::AddVtable(st, vt, fn);
  if (w_ok && path) ++(wf::SameMat(in.w, out) ? st.out_eq : st.out_ne);  // (no out matrix off the path)
  st.tid_w = tid;
  if (in.have_snap) {
    st.tid_s = in.snap.tid;
    ++(in.snap.tid == st.tid_w ? st.tid_same : st.tid_diff);
  }
  if (placement) {
    ++st.branch;
    wf::AddTask6(st, task6);
    if (in.have_snap) wf::AddAge(st, wf::AgeUpdates(in));
    if (h_ok && w_ok) wf::AddMeasure(st, in.snap.s, in.have_snap && in.snap.bone == in.bone_used, in.h, in.w);
  }
  if (why != wf::kOk && why != wf::kOff && why != wf::kNotPlayer) ++st.why[why];
  if (placed) {
    ++st.placed;
    if (put_same) st.put.Add(gta4_vr_wprobe::Rel(in.snap.s, wback));
    else ++st.put_ne;
  }
}

// sub_823D6EE8(ped+640, ped) (the second placement of the same weapon object, G25:17043; called directly from
// sub_822F3C90 G16:22852). Mode 1: measured (calls, branch, bit 31 after, order against sub_823270D0, threads, H /
// S / grip); mode 3: W' as at the first site, vtbl[+4] with r6 = 1 as the game's call here, then sub_8244D3D8.
void WFollowHandPlace(PPCContext& ctx, uint8_t* base) {
  const int mode = wf::g_mode.load(std::memory_order_relaxed);
  if (wf::g_toss_fly.load(std::memory_order_relaxed)) [[unlikely]] {  // WPN P3: the thrown pistol flies / lies
    using namespace gta4_quest_vr;
    const uint32_t slot = ctx.r3.u32, ped_arg = ctx.r4.u32, r1 = ctx.r1.u32;
    const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
    const uint32_t obj = armrdr::GuestPtr(ped) ? armrdr::Be32(base + slot + wf::kSlotObj) : 0;
    bool branch = false;
    if (armrdr::GuestPtr(ped) && ped_arg == ped && slot == ped + wf::kPedSlot && armrdr::GuestPtr(obj)) {
      const uint32_t anim = armrdr::Be32(base + obj + wf::kObjAnim);
      const uint16_t anim_id = armrdr::GuestPtr(anim) ? WfBe16(base + anim + 8) : uint16_t(0xFFFFu);
      branch = wf::D6Branch(obj, armrdr::Be32(base + ped + wf::kPedFlags620), anim, anim_id,
                            armrdr::Be32(base + obj + wf::kObjModel)) &&
               wf::PlayerWeapon(obj, armrdr::Be32(base + ped + wf::kPedWeaponObject),
                                armrdr::Be32(base + obj + wf::kObjOwner), ped);
    }
    __imp__sub_823D6EE8(ctx, base);
    if (!branch) return;
    const uint32_t vt = armrdr::Be32(base + obj);
    const uint32_t fn = armrdr::GuestPtr(vt) ? armrdr::Be32(base + vt + 4) : 0;
    gta4_vr_armik::Mat34 wput;
    if (!WfCodeAddr(fn) || !TossPoseNow(&wput)) {
      wf::g_toss_refused.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    WFollowPut(ctx, base, obj, fn, wf::D6OutAddr(r1), wf::VtR6(wf::kSiteD6), wf::kRetD6, wput);
    wf::g_toss_placed.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (wf::g_left_hold.load(std::memory_order_relaxed)) [[unlikely]] {  // WPN P2: the weapon in the left hand
    using namespace gta4_quest_vr;
    const uint32_t slot = ctx.r3.u32, ped_arg = ctx.r4.u32, r1 = ctx.r1.u32;
    const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
    const uint32_t obj = armrdr::GuestPtr(ped) ? armrdr::Be32(base + slot + wf::kSlotObj) : 0;
    bool branch = false;
    if (armrdr::GuestPtr(ped) && ped_arg == ped && slot == ped + wf::kPedSlot && armrdr::GuestPtr(obj)) {
      const uint32_t anim = armrdr::Be32(base + obj + wf::kObjAnim);
      const uint16_t anim_id = armrdr::GuestPtr(anim) ? WfBe16(base + anim + 8) : uint16_t(0xFFFFu);
      branch = wf::D6Branch(obj, armrdr::Be32(base + ped + wf::kPedFlags620), anim, anim_id,
                            armrdr::Be32(base + obj + wf::kObjModel)) &&
               wf::PlayerWeapon(obj, armrdr::Be32(base + ped + wf::kPedWeaponObject),
                                armrdr::Be32(base + obj + wf::kObjOwner), ped);
    }
    __imp__sub_823D6EE8(ctx, base);
    if (!branch) return;
    // the game placed from bone id 1232 (the right wrist) here: our right wrist's index
    const uint32_t vt = armrdr::Be32(base + obj);
    const uint32_t fn = armrdr::GuestPtr(vt) ? armrdr::Be32(base + vt + 4) : 0;
    gta4_vr_armik::Mat34 wput;
    WFollowLeftPut(ctx, base, obj, wf::g_right_bone.load(std::memory_order_relaxed),
                   g_player_skeleton.load(std::memory_order_relaxed), fn, wf::D6OutAddr(r1), wf::VtR6(wf::kSiteD6),
                   wf::kRetD6, &wput);
    return;
  }
  if (mode <= 0) {
    __imp__sub_823D6EE8(ctx, base);
    return;
  }
  using namespace gta4_quest_vr;
  const uint32_t slot = ctx.r3.u32, ped_arg = ctx.r4.u32, r1 = ctx.r1.u32;
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  if (!armrdr::GuestPtr(ped) || ped_arg != ped || slot != ped + wf::kPedSlot) {  // other peds: untouched, uncounted
    __imp__sub_823D6EE8(ctx, base);
    return;
  }
  // Before the call (read only): the object and the game's branch condition (G25:17083-17125) as the game reads it.
  const uint32_t obj = armrdr::Be32(base + slot + wf::kSlotObj);
  const bool obj_ok = armrdr::GuestPtr(obj);
  const uint32_t anim = obj_ok ? armrdr::Be32(base + obj + wf::kObjAnim) : 0;
  const uint16_t anim_id = armrdr::GuestPtr(anim) ? WfBe16(base + anim + 8) : uint16_t(0xFFFFu);
  wf::In in;
  in.mode = mode;
  in.branch = obj_ok && wf::D6Branch(obj, armrdr::Be32(base + ped + wf::kPedFlags620), anim, anim_id,
                                     armrdr::Be32(base + obj + wf::kObjModel));
  in.player = obj_ok && wf::PlayerWeapon(obj, armrdr::Be32(base + ped + wf::kPedWeaponObject),
                                         armrdr::Be32(base + obj + wf::kObjOwner), ped);
  __imp__sub_823D6EE8(ctx, base);
  const int32_t tid = int32_t(gettid());
  const bool bit_after = obj_ok && wf::Bit36Set(armrdr::Be32(base + obj + wf::kObjFlags36));
  in.skeleton = g_player_skeleton.load(std::memory_order_relaxed);
  in.updates_now = wf::g_updates.load(std::memory_order_relaxed);
  in.now_ms = ArmRdrNowMs();
  in.have_snap = wf::ReadSnap(wf::g_snap, &in.snap);
  // The game places from bone id 1232 here, the rig's right wrist (gta4_vr_player.h:180): our wrist's index is S's.
  in.bone_used = in.have_snap ? in.snap.bone : -1;
  const bool h_ok = in.have_snap && WfHand(base, in.skeleton, in.bone_used, &in.h);
  const bool w_ok = obj_ok && gta4_vr_wprobe::WeaponMatrix(base, obj, &in.w);
  if (!h_ok || !w_ok) in.h.d = {NAN, NAN, NAN};
  wf::Why why = wf::Decide(in);
  const bool acts = wf::Acts(mode, wf::kSiteD6);
  const uint32_t vt = obj_ok ? armrdr::Be32(base + obj) : 0;
  const uint32_t fn = armrdr::GuestPtr(vt) ? armrdr::Be32(base + vt + 4) : 0;
  if (why == wf::kOk && acts && !WfCodeAddr(fn)) why = wf::kBadVt;
  bool placed = false, put_same = false;
  if (why == wf::kOk && acts) {
    const gta4_vr_armik::Mat34 wput = WfPlaceGrip(in.snap.s, in.h, in.w);
    WFollowPut(ctx, base, obj, fn, wf::D6OutAddr(r1), wf::VtR6(wf::kSiteD6), wf::kRetD6, wput);
    placed = true;
    gta4_vr_armik::Mat34 wback;
    put_same = gta4_vr_wprobe::WeaponMatrix(base, obj, &wback) && wf::SameMat(wback, wput);
  }
  if (in.player && in.branch) ScopeGunPlaced(base, obj, h_ok ? &in.h : nullptr, w_ok ? &in.w : nullptr);
  const bool after270 = in.branch && wf::SameUpdate(wf::g_mark270.load(std::memory_order_relaxed), in.updates_now);
  if (in.branch) wf::g_markD6.store(wf::UpdateMark(in.updates_now), std::memory_order_relaxed);
  const int32_t tid270 = wf::g_tid270.load(std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(wf::g_stats_mutex);
  wf::D6Stats& d = wf::g_stats.d6;
  ++d.calls;
  d.tid = tid;
  if (tid270) ++(tid270 == tid ? d.tid_w_same : d.tid_w_diff);
  if (bit_after) ++d.bit_after;
  if (in.branch) {
    ++d.branch;
    if (after270) ++d.after270;
    if (in.player && h_ok && w_ok) wf::AddMeasureD6(d, in.snap.s, in.have_snap, in.h, in.w);
  }
  if (why != wf::kOk && why != wf::kOff && why != wf::kNotPlayer) ++d.why[why];
  if (placed) {
    ++d.placed;
    if (!put_same) ++d.put_ne;
  }
}
