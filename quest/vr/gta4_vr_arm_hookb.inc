// IK4 hook B: the guest glue of debug.gta4.vr_arm_hookb / _how / _when (gta4_vr_arm_hookb.h has the sites, the
// decision, the methods, the census and its event machine hb::Tracker). Included by gta4_vr_arm_rdr.inc INSIDE
// gta4_vr_ik.cpp's anonymous namespace, after gta4_vr_arm_wfollow.inc and before ArmRdrFoot. The strong overrides
// (sub_8235BFB8, sub_8235C088, sub_82355890, sub_82354A08, sub_82354588, sub_828D5D90) are at the end of
// gta4_vr_ik.cpp, site W in WFollowWeaponUpdate, site C in gta4_vr_head_hide.cpp. Mode 0 (default): every one of them
// is one relaxed atomic load, then the game's function; nothing below runs.
//
// State: one mutex (g_hb.mu) for the snapshots, the census reference, the tracker and the counters: the solve runs on the
// worker XThreads, the weapon update on the Main XThread (tid.txt), the manager / matrix set on threads not known yet.

namespace hb = gta4_vr_hookb;

struct HookBState {
  std::mutex mu;
  hb::ArmSnap snap[2];                      // [0] left, [1] right (taken right after our solve in hook A)
  gta4_vr_armik::Mat34 ref[gta4_vr_armik::kMaxArm];  // the right chain as WE last wrote it (hook A or a re-assert)
  bool ref_valid = false;
  bool ref_re = false;                      // ref is a re-assert (HookBWriteLocked), not hook A's solve (W "ref ... re")
  hb::Tracker tr;                           // the event machine (previous chain, open brackets, sequence)
  hb::Census census[2];                     // [0] not aiming, [1] task 6 (each keyed by its weapon)
  struct Pending {
    int state;
    hb::Census c;
  } pending[4];                             // censuses flushed by a weapon change, printed at the next log tick
  int npending = 0;
  uint32_t pending_lost = 0;
  uint32_t upd_at_w = 0;                    // hb::g_updates at the previous W
  struct Sig {
    int weapon, state, site;
    uint32_t lr;
  } sigs[48];
  int nsig = 0;
  int64_t next_log = 0;
};
HookBState g_hb;
std::atomic<uint32_t> g_hb_rig_gen{0};      // ++ at every rig rebuild (ArmRdrEnsureRig)
hb::BracketSlot g_hb_slot[hb::kTidSlots];   // the innermost bracket per thread (ik_test 24)

// The slot of this thread (claimed once; nullptr when all are taken). Its stack bounds are read at the claim.
hb::BracketSlot* HookBSlot(int32_t tid) {
  for (auto& s : g_hb_slot)
    if (s.tid.load(std::memory_order_acquire) == tid) return &s;
  for (auto& s : g_hb_slot) {
    int32_t free_tid = 0;
    if (s.tid.compare_exchange_strong(free_tid, tid, std::memory_order_acq_rel)) {
      pthread_attr_t attr;
      if (pthread_getattr_np(pthread_self(), &attr) == 0) {
        void* lo = nullptr;
        size_t size = 0;
        if (pthread_attr_getstack(&attr, &lo, &size) == 0 && lo) {
          s.stack_lo.store(reinterpret_cast<uintptr_t>(lo), std::memory_order_relaxed);
          s.stack_hi.store(reinterpret_cast<uintptr_t>(lo) + size, std::memory_order_release);
        }
        pthread_attr_destroy(&attr);
      }
      return &s;
    }
  }
  return nullptr;
}

// The census of `state` for the weapon now; a census of another weapon is moved to the pending queue (a 5 s window
// across a weapon switch no longer books the old weapon's counts under the new one). g_hb.mu held.
hb::Census& HookBCensus(int state) {
  const int weapon = gta4_quest_vr::g_player_weapon.load(std::memory_order_relaxed);
  hb::Census& c = g_hb.census[state];
  if (c.weapon != weapon) {
    if (!hb::CensusEmpty(c)) {
      if (g_hb.npending < int(sizeof g_hb.pending / sizeof g_hb.pending[0]))
        g_hb.pending[g_hb.npending++] = {state, c};
      else
        ++g_hb.pending_lost;
    }
    c = hb::Census{};
    c.weapon = weapon;
  }
  return c;
}

// The right chain's globals now (rig.abs order of the snapshot) from *(skeleton+20).
bool HookBReadChain(const uint8_t* base, uint32_t skeleton, const hb::ArmSnap& s, gta4_vr_armik::Mat34* out) {
  if (!armrdr::GuestPtr(skeleton)) return false;
  const uint32_t globals = armrdr::Be32(base + skeleton + 20);
  if (!armrdr::GuestPtr(globals)) return false;
  for (int k = 0; k < s.n; ++k)
    out[k] = armrdr::LoadMat34BE(base + globals + uint32_t(s.rig.abs[k]) * armrdr::kGlobalStride);
  return true;
}
// A snapshot of THIS update of the player skeleton (the census reference and the re-assert need one).
bool HookBHave(const hb::ArmSnap& s, uint32_t skeleton) {
  return s.valid && s.skeleton == skeleton && s.update == hb::g_updates.load(std::memory_order_relaxed);
}
// The tracker's chain now (have = this update's right snapshot + our reference + the chain read). g_hb.mu held.
hb::Chain HookBChainNow(const uint8_t* base, uint32_t skeleton) {
  hb::Chain c;
  const hb::ArmSnap& s = g_hb.snap[1];
  if (!HookBHave(s, skeleton) || !g_hb.ref_valid) return c;
  c.n = s.n;
  c.wrist_rel = s.wrist_rel;
  c.update = s.update;
  c.have = HookBReadChain(base, skeleton, s, c.m);
  return c;
}
const gta4_vr_armik::Mat34* HookBRef() { return g_hb.ref_valid ? g_hb.ref : nullptr; }

// One "hookb writer" line per new signature (weapon, state, site, lr) of a change OWNED by a bracket. g_hb.mu held.
void HookBWriterLine(const hb::Attrib& at, int state, int start, char* line) {
  line[0] = 0;
  if (at.owner < 0) return;
  const int weapon = gta4_quest_vr::g_player_weapon.load(std::memory_order_relaxed);
  for (int i = 0; i < g_hb.nsig; ++i)
    if (g_hb.sigs[i].weapon == weapon && g_hb.sigs[i].state == state && g_hb.sigs[i].site == at.owner &&
        g_hb.sigs[i].lr == at.owner_lr)
      return;
  if (g_hb.nsig >= int(sizeof g_hb.sigs / sizeof g_hb.sigs[0])) return;
  g_hb.sigs[g_hb.nsig++] = {weapon, state, at.owner, at.owner_lr};
  hb::FormatWriter(line, hb::kLineBuf, weapon, state, at.owner, at.owner_lr, int32_t(gettid()), g_hb.tr.seq,
                   g_hb.tr.seq_of, at.d, at.owner == hb::kSiteP ? start : -1);
}

// Hook A entry (the player's sub_828D5060, before __imp__): a new update, the sequence restarts.
void HookBUpdateEntry() {
  if (hb::g_mode.load(std::memory_order_relaxed) <= 0) return;
  hb::g_updates.fetch_add(1, std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(g_hb.mu);
  const int state = hb::StateIndex(gta4_quest_vr::g_player_task6.load(std::memory_order_relaxed));
  hb::TrackUpdate(g_hb.tr, HookBCensus(state), int32_t(gettid()));
}

// ArmRdrFoot's solve of arm a wrote its chain (not dry): the snapshot of hook B (both arms; the right one is also the
// census reference). mem_before = the solver memory as the solve read it.
void HookBAfterSolve(uint8_t* base, const armrdr::GuestSkel& s, const armrdr::GtaArmRig& rig, int a,
                     const armrdr::ArmJob& job, const armrdr::ArmMemory& mem_before, const armrdr::Basis& basis,
                     const armrdr::ArmRdrConfig& cfg, uint32_t skeleton, int64_t now_ms) {
  if (hb::g_mode.load(std::memory_order_relaxed) <= 0 || a < 0 || a > 1) return;
  const int n = rig.rig.count;
  if (n < 4 || n > gta4_vr_armik::kMaxArm) return;
  gta4_vr_armik::Mat34 written[gta4_vr_armik::kMaxArm];
  for (int k = 0; k < n; ++k) written[k] = armrdr::LoadMat34BE(armrdr::GlobalAt(base, s, rig.abs[k]));
  const gta4_vr_armik::Mat34 parent = armrdr::LoadMat34BE(armrdr::GlobalAt(base, s, rig.clavicle_parent));
  std::lock_guard<std::mutex> lock(g_hb.mu);
  hb::ArmSnap& snap = g_hb.snap[a];
  if (!hb::MakeSnap(snap, rig, a == 1, parent, written, job, mem_before, basis, cfg, skeleton,
                    hb::g_updates.load(std::memory_order_relaxed), g_hb_rig_gen.load(std::memory_order_relaxed),
                    int32_t(gettid()), now_ms))
    return;
  if (a == 1) {
    for (int k = 0; k < n; ++k) g_hb.ref[k] = written[k];
    g_hb.ref_valid = true;
    g_hb.ref_re = false;
  }
}

// Reads the snapshot arm's locals and its clavicle parent's global. False: a pointer is not a guest pointer.
bool HookBLocalsParent(const uint8_t* base, uint32_t skeleton, const hb::ArmSnap& s, gta4_vr_armik::Mat34* loc,
                       gta4_vr_armik::Mat34* parent) {
  const uint32_t globals = armrdr::Be32(base + skeleton + 20);
  const uint32_t locals = armrdr::Be32(base + skeleton + 12);
  if (!armrdr::GuestPtr(globals) || !armrdr::GuestPtr(locals)) return false;
  for (int k = 0; k < s.n; ++k)
    loc[k] = armrdr::LoadMat34BE(base + locals + uint32_t(s.rig.abs[k]) * armrdr::kLocalStride);
  *parent = armrdr::LoadMat34BE(base + globals + uint32_t(s.rig.clavicle_parent) * armrdr::kGlobalStride);
  return true;
}

// The end of hook A's post part (the arm IK, the head collapse done): the sequence point "A". Measures the chain against
// our write and the re-solve identity (ReSolveChain at this point must give our write back; a write mode with how 0 is
// trusted only when "resolve id max" reads 0).
void HookBAfterUpdate(const uint8_t* base, uint32_t skeleton) {
  if (hb::g_mode.load(std::memory_order_relaxed) <= 0) return;
  std::lock_guard<std::mutex> lock(g_hb.mu);
  const int state = hb::StateIndex(gta4_quest_vr::g_player_task6.load(std::memory_order_relaxed));
  hb::Census& c = HookBCensus(state);
  const hb::Chain now = HookBChainNow(base, skeleton);
  hb::TrackAfterUpdate(g_hb.tr, c, int32_t(gettid()), now, HookBRef());
  if (!now.have) return;
  const hb::ArmSnap& s = g_hb.snap[1];
  gta4_vr_armik::Mat34 loc[gta4_vr_armik::kMaxArm], parent, out[gta4_vr_armik::kMaxArm];
  if (!HookBLocalsParent(base, skeleton, s, loc, &parent)) return;
  if (hb::ReSolveChain(s, s.rig, parent, loc, out)) hb::NoteIdentity(c, hb::MeasureChain(out, g_hb.ref, s.n, s.wrist_rel));
}

struct HookBBracket {
  bool on = false;
  int site = -1, state = 0;
  uint32_t skeleton = 0, lr = 0, token = 0;
  hb::BracketSlot* slot = nullptr;
  int32_t prev_site = -1;
  hb::Chain entry;  // the chain at the entry (the writer test compares the exit with it)
};

// ik_test 24 (gta4_vr_ik.cpp): the segment boundary hook (re-arm the gap watch); defined after the watch code.
// point = a sequence point (W / C): no bracket opens or closes.
void HookBWatchBoundary(uint8_t* base, uint32_t skeleton, int seg, bool point);

// Bracket entry (player only; the caller checked the mode): census entry, the per-thread innermost bracket.
HookBBracket HookBEnter(uint8_t* base, int site, uint32_t lr, uint32_t skeleton) {
  HookBBracket b;
  b.on = true;
  b.site = site;
  b.lr = lr;
  b.skeleton = skeleton;
  const int32_t tid = int32_t(gettid());
  b.state = hb::StateIndex(gta4_quest_vr::g_player_task6.load(std::memory_order_relaxed));
  char writer[hb::kLineBuf];
  {
    std::lock_guard<std::mutex> lock(g_hb.mu);
    b.entry = HookBChainNow(base, skeleton);
    hb::Attrib at;
    b.token = hb::TrackEnter(g_hb.tr, HookBCensus(b.state), site, lr, tid, b.entry, HookBRef(), &at);
    HookBWriterLine(at, b.state, -1, writer);
  }
  if (writer[0]) __android_log_print(ANDROID_LOG_WARN, "GTA4Ik", "%s", writer);
  b.slot = HookBSlot(tid);
  if (b.slot) {
    b.prev_site = b.slot->site.load(std::memory_order_relaxed);
    b.slot->site.store(site, std::memory_order_release);
    b.slot->depth.fetch_add(1, std::memory_order_relaxed);
  }
  HookBWatchBoundary(base, skeleton, site * 2, false);
  return b;
}

// Re-asserts the arms of `arms` (bit 0 left, 1 right) with the snapshot's method; g_hb.mu held. Returns the arms written.
uint32_t HookBWriteLocked(uint8_t* base, uint32_t skeleton, uint32_t arms, int how, hb::Census& c) {
  const uint32_t globals = armrdr::Be32(base + skeleton + 20);
  if (!armrdr::GuestPtr(globals)) return 0;
  uint32_t wrote = 0;
  for (int a = 0; a < 2; ++a) {
    if (!((arms >> a) & 1u)) continue;
    const hb::ArmSnap& s = g_hb.snap[a];
    if (!HookBHave(s, skeleton)) continue;
    gta4_vr_armik::Mat34 loc[gta4_vr_armik::kMaxArm], out[gta4_vr_armik::kMaxArm], parent;
    if (!HookBLocalsParent(base, skeleton, s, loc, &parent)) continue;
    if (!hb::Reassert(how, s, s.rig, parent, loc, out)) continue;
    for (int k = 0; k < s.n; ++k)
      armrdr::StoreMat34BE(base + globals + uint32_t(s.rig.abs[k]) * armrdr::kGlobalStride, out[k]);
    wrote |= 1u << a;
    const armrdr::Drift pm = hb::ParentMotion(parent, s.parent);
    c.parent_cm = std::max(c.parent_cm, pm.cm);
    c.parent_deg = std::max(c.parent_deg, pm.deg);
    if (a == 1) {
      for (int k = 0; k < s.n; ++k) g_hb.ref[k] = out[k];
      g_hb.ref_re = true;
      // IK4: the weapon placement reads S: republish the re-asserted wrist (only while vr_arm_wfollow is on; the one
      // publisher mutex of wfollow.inc). The wprobe's w2o / the wfollow "hookb on .. drift" still read hook A's wrist:
      // the validator marks them NOT VALID in a run that wrote.
      if (wf::g_mode.load(std::memory_order_relaxed) > 0) {
        wf::Snap v;
        v.s = out[s.wrist_rel];
        v.update = wf::g_updates.load(std::memory_order_relaxed);
        v.ms = ArmRdrNowMs();
        v.tid = int32_t(gettid());
        v.bone = s.rig.abs[s.wrist_rel];
        v.skeleton = skeleton;
        WFollowPublish(v);
      }
    } else {
      ++c.left_wrote;
    }
  }
  return wrote;
}

// The write decision at a write-capable site and (measure mode) what a re-assert would change; g_hb.mu held. now = the
// chain the game's function left (exit) / the build will read (C).
void HookBDecideLocked(uint8_t* base, int site, uint32_t skeleton, int state, const hb::Chain& now, uint32_t covers,
                       bool buf_ok) {
  const int mode = hb::g_mode.load(std::memory_order_relaxed);
  const int how = hb::g_how.load(std::memory_order_relaxed), when = hb::g_when.load(std::memory_order_relaxed);
  hb::Census& c = HookBCensus(state);
  hb::SiteStats& ss = c.site[site];
  // (the left hand alone, the right controller off): no right snapshot this update -> the gate is the LEFT arm's (its
  // chain now against what our solve wrote). Before, the right snapshot alone gated every re-assert, so with the right
  // controller off the game re-posed the left arm unopposed (drift 206 frames, max 50 cm).
  const bool right = HookBHave(g_hb.snap[1], skeleton);
  const hb::ArmSnap& s = right ? g_hb.snap[1] : g_hb.snap[0];
  bool moved = false;
  if (right) {
    moved = now.have && g_hb.ref_valid && hb::MeasureChain(now.m, g_hb.ref, s.n, s.wrist_rel).moved > 0;
  } else if (HookBHave(s, skeleton)) {
    const uint32_t globals = armrdr::Be32(base + skeleton + 20);
    if (armrdr::GuestPtr(globals)) {
      gta4_vr_armik::Mat34 cur[gta4_vr_armik::kMaxArm];
      for (int k = 0; k < s.n; ++k)
        cur[k] = armrdr::LoadMat34BE(base + globals + uint32_t(s.rig.abs[k]) * armrdr::kGlobalStride);
      moved = hb::MeasureChain(cur, s.g, s.n, s.wrist_rel).moved > 0;
    }
  }
  hb::WriteIn in;
  in.mode = mode;
  in.when = when;
  in.site = site;
  in.task6 = gta4_quest_vr::g_player_task6.load(std::memory_order_relaxed);
  in.player = true;
  in.ancestor = covers != 0;
  in.buf_ok = buf_ok;
  in.changed = moved;
  in.have_snap = s.valid;
  in.snap_update = s.update;
  in.updates_now = hb::g_updates.load(std::memory_order_relaxed);
  in.snap_skeleton = s.skeleton;
  in.skeleton = skeleton;
  in.snap_rig_gen = s.rig_gen;
  in.rig_gen = g_hb_rig_gen.load(std::memory_order_relaxed);
  const hb::Refuse r = hb::DecideWrite(in);
  if (r == hb::kWriteOk) {
    const uint32_t wrote = HookBWriteLocked(base, skeleton, hb::WriteArms(site, covers), how, c);
    if (wrote & 2u) ++ss.wrote;
    else if (!wrote) ++ss.refuse[hb::kNan];
    if (wrote) hb::TrackOurWrite(g_hb.tr, HookBChainNow(base, skeleton));  // our write is never the game's change
    return;
  }
  ++ss.refuse[r];
  if (mode != 1 || !moved || !right) return;  // the census measures the right chain only
  // measure: what the re-assert would change at this site
  gta4_vr_armik::Mat34 loc[gta4_vr_armik::kMaxArm], out[gta4_vr_armik::kMaxArm], parent;
  if (!HookBLocalsParent(base, skeleton, s, loc, &parent)) return;
  if (!hb::Reassert(how, s, s.rig, parent, loc, out)) return;
  hb::NoteWould(c, site, hb::MeasureChain(now.m, out, s.n, s.wrist_rel));
  const armrdr::Drift pm = hb::ParentMotion(parent, s.parent);
  c.parent_cm = std::max(c.parent_cm, pm.cm);
  c.parent_deg = std::max(c.parent_deg, pm.deg);
}

// Bracket exit (after the game's function): census exit, the writer line, measure (would) or write. covers: the arms
// under the start bone (site P) or 3.
void HookBExit(uint8_t* base, HookBBracket& b, int start = -1, uint32_t covers = 3u) {
  if (!b.on) return;
  if (b.slot) {
    b.slot->site.store(b.prev_site, std::memory_order_release);
    b.slot->depth.fetch_sub(1, std::memory_order_relaxed);
  }
  char writer[hb::kLineBuf];
  {
    std::lock_guard<std::mutex> lock(g_hb.mu);
    hb::Census& c = HookBCensus(b.state);
    hb::SiteStats& ss = c.site[b.site];
    if (b.site == hb::kSiteP) {
      ss.start = start;
      ++((covers & 2u) ? ss.anc : ss.nanc);
    }
    const hb::Chain now = HookBChainNow(base, b.skeleton);
    hb::Attrib at;
    hb::TrackExit(g_hb.tr, c, b.site, b.token, int32_t(gettid()), b.entry, now, HookBRef(), nullptr, &at);
    HookBWriterLine(at, b.state, start, writer);
    const bool capable = b.site == hb::kSiteL || b.site == hb::kSiteM || b.site == hb::kSiteT || b.site == hb::kSiteP;
    if (capable) HookBDecideLocked(base, b.site, b.skeleton, b.state, now, covers, true);
  }
  if (writer[0]) __android_log_print(ANDROID_LOG_WARN, "GTA4Ik", "%s", writer);
  HookBWatchBoundary(base, b.skeleton, b.site * 2 + 1, false);
}

// A sequence point (W: the weapon placement entry; C: the matrix-set build): the census event only (no bracket).
hb::Chain HookBPoint(uint8_t* base, int site, uint32_t lr, uint32_t skeleton, int* state_out) {
  const int state = hb::StateIndex(gta4_quest_vr::g_player_task6.load(std::memory_order_relaxed));
  *state_out = state;
  char writer[hb::kLineBuf];
  hb::Chain now;
  {
    std::lock_guard<std::mutex> lock(g_hb.mu);
    now = HookBChainNow(base, skeleton);
    hb::Attrib at;
    hb::Census& c = HookBCensus(state);
    hb::TrackPoint(g_hb.tr, c, site, lr, int32_t(gettid()), now, HookBRef(), &at);
    HookBWriterLine(at, state, -1, writer);
    // W: how far the chain the placement reads is from OUR LAST WRITE (hook A's solve or the re-assert after it); the
    // validator's write verdict reads its size ("moved at entry" alone said nothing of the size)
    if (site == hb::kSiteW && now.have && g_hb.ref_valid)
      hb::NoteRef(c.site[site], hb::MeasureChain(now.m, g_hb.ref, now.n, now.wrist_rel), g_hb.ref_re);
    const uint32_t upd = hb::g_updates.load(std::memory_order_relaxed);
    hb::NoteSince(c.site[site], upd - g_hb.upd_at_w);  // hook A updates since the previous W (W: since the one before)
    if (site == hb::kSiteW) g_hb.upd_at_w = upd;
  }
  if (writer[0]) __android_log_print(ANDROID_LOG_WARN, "GTA4Ik", "%s", writer);
  HookBWatchBoundary(base, skeleton, site * 2, true);
  return now;
}

// The manager-side sites (L, M, T, X, R): r3 = mgr (= the player ped + 2784 for the player).
void HookBMgrSite(PPCContext& ctx, uint8_t* base, int site, void (*fn)(PPCContext&, uint8_t*)) {
  using namespace gta4_quest_vr;
  const uint32_t mgr = ctx.r3.u32;
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  const uint32_t skeleton = g_player_skeleton.load(std::memory_order_relaxed);
  if (!armrdr::GuestPtr(ped) || mgr != ped + hb::kMgrOffset || !skeleton) {
    fn(ctx, base);
    return;
  }
  HookBBracket b = HookBEnter(base, site, uint32_t(ctx.lr), skeleton);
  fn(ctx, base);
  HookBExit(base, b);
}

// Site P: sub_828D5D90(skel, boneData) on the player skeleton. Start bone u16(boneData+20); *(boneData+16) == 0 = no
// parent: the game falls back to the full update (hook A runs inside; start -1, both arms covered).
void HookBPartial(PPCContext& ctx, uint8_t* base, void (*fn)(PPCContext&, uint8_t*)) {
  const uint32_t skeleton = ctx.r3.u32;
  const uint32_t data = ctx.r4.u32;
  if (!skeleton || skeleton != gta4_quest_vr::g_player_skeleton.load(std::memory_order_relaxed) ||
      !armrdr::GuestPtr(data)) {
    fn(ctx, base);
    return;
  }
  int start = -1;
  uint32_t covers = 3u;
  if (armrdr::Be32(base + data + 16) != 0) {
    start = int(WfBe16(base + data + 20));
    armrdr::GuestSkel s;
    const char* why = "";
    covers = 0;
    // r5 check not wanted here: only the parent table is read (ReadGuestSkel fails "R5" last, everything else read)
    if (armrdr::ReadGuestSkel(base, skeleton, armrdr::Be32(base + skeleton + 20), &s, &why) && start < s.count) {
      const auto parent_at = [&](int i) { return armrdr::ParentOf(base, s, i); };
      const int clav_l = gta4_quest_vr::g_ik_index[gta4_quest_vr::kIkArm0].load(std::memory_order_relaxed);
      const int clav_r = gta4_quest_vr::g_ik_index[gta4_quest_vr::kIkArm0 + 6].load(std::memory_order_relaxed);
      covers = hb::StartCovers(start, clav_l, clav_r, parent_at);
    }
  }
  HookBBracket b = HookBEnter(base, hb::kSiteP, uint32_t(ctx.lr), skeleton);
  fn(ctx, base);
  HookBExit(base, b, start, covers);
}

// Site C (gta4_vr_head_hide.cpp sub_828CB038, the player skeleton, BEFORE the game's matrix set build): sequence point,
// the buffer the build reads against skel+20, and (mode 6) the re-assert right before the build, only when the build
// reads skel+20 (refusal "buf" otherwise; the thread of sub_828CB038 is still unknown).
void HookBMatrixSet(uint8_t* base, uint32_t skeleton, uint32_t lr) {
  int state = 0;
  const hb::Chain now = HookBPoint(base, hb::kSiteC, lr, skeleton, &state);
  const uint32_t buffers = armrdr::Be32(base + skeleton + 24);
  const uint16_t count = WfBe16(base + skeleton + 28), index = WfBe16(base + skeleton + 34);
  const uint32_t buf = armrdr::GuestPtr(buffers) ? armrdr::Be32(base + buffers + 8u * index) : 0;
  const uint32_t globals = armrdr::Be32(base + skeleton + 20);
  const bool buf_ok = buf && buf == globals;
  std::lock_guard<std::mutex> lock(g_hb.mu);
  hb::SiteStats& ss = HookBCensus(state).site[hb::kSiteC];
  ss.buf_count = count;
  ss.buf_index = index;
  ++(buf_ok ? ss.buf_eq : ss.buf_ne);
  HookBDecideLocked(base, hb::kSiteC, skeleton, state, now, 3u, buf_ok);
}

// The 5 s census lines (cheats tick, via Gta4VrIkLogWatch): one "hookb census" line per (weapon, aim state) with events,
// one "hookb site" line per site with calls. The weapon is the census' own.
void HookBPrintCensus(const hb::Census& c, int st, int mode, int how, int when) {
  char line[hb::kLineBuf];
  hb::FormatCensus(line, sizeof line, c, c.weapon, st, mode, how, when);
  __android_log_print(ANDROID_LOG_WARN, "GTA4Ik", "%s", line);
  for (int site = 0; site < hb::kSites; ++site) {
    if (!c.site[site].n) continue;
    hb::FormatSite(line, sizeof line, c, site, c.weapon, st);
    __android_log_print(ANDROID_LOG_WARN, "GTA4Ik", "%s", line);
  }
}
void HookBLogTick() {
  const int mode = hb::g_mode.load(std::memory_order_relaxed);
  if (mode <= 0) return;  // off (default): one relaxed load (the census of a run switched off mid-way is not printed)
  const int64_t now = ArmRdrNowMs();
  hb::Census c[2];
  HookBState::Pending pend[4];
  int npend = 0;
  uint32_t lost = 0;
  {
    std::lock_guard<std::mutex> lock(g_hb.mu);
    if (now < g_hb.next_log) return;
    g_hb.next_log = now + 5000;
    for (int st = 0; st < 2; ++st) {
      c[st] = g_hb.census[st];
      const int w = g_hb.census[st].weapon;
      g_hb.census[st] = hb::Census{};
      g_hb.census[st].weapon = w;
    }
    npend = g_hb.npending;
    for (int i = 0; i < npend; ++i) pend[i] = g_hb.pending[i];
    g_hb.npending = 0;
    lost = g_hb.pending_lost;
    g_hb.pending_lost = 0;
  }
  const int how = hb::g_how.load(std::memory_order_relaxed), when = hb::g_when.load(std::memory_order_relaxed);
  for (int i = 0; i < npend; ++i) HookBPrintCensus(pend[i].c, pend[i].state, mode, how, when);
  for (int st = 0; st < 2; ++st)
    if (!hb::CensusEmpty(c[st])) HookBPrintCensus(c[st], st, mode, how, when);
  if (lost) __android_log_print(ANDROID_LOG_WARN, "GTA4Ik", "hookb census lost %u (weapon switches within 5 s)", lost);
}

// Site W (WFollowWeaponUpdate, before everything; only with hook B on): the player's weapon object entering its update.
void HookBWatchDisarm24();  // gta4_vr_ik.cpp (ik_test 24: the gap watch ends at the placement)
void HookBWeaponSite(PPCContext& ctx, uint8_t* base) {
  if (hb::g_mode.load(std::memory_order_relaxed) <= 0) return;
  bool player = false;
  WfPlacementPath(base, ctx.r3.u32, &player);
  const uint32_t skeleton = gta4_quest_vr::g_player_skeleton.load(std::memory_order_relaxed);
  if (!player || !skeleton) return;
  HookBWatchDisarm24();
  int state = 0;
  HookBPoint(base, hb::kSiteW, uint32_t(ctx.lr), skeleton, &state);
}
