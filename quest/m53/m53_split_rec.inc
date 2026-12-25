// Split, the recorder side (logic quest/m53/m53_split.h). Included by
// glue/rexglue-sdk-main/src/graphics/gta4_native/graphics_system.cpp after m28/m28_thold.inc (uses TholdMeta,
// NdShtState, ShImageToTransfer, nd_dr::Image, NdLaBarrier, NdLog).
//
// No cvar of its own gates it: the title's gta4_quest_m53_split mode arrives with T-hold's feedback query (the
// query's unused record word, M53SplitFeedback) and the frame kinds arrive in the T-hold record (Record::drive_bits
// 0x08..0x80). Off (title mode 0, no state yet): one relaxed load per part.
//   capture frame (kind 1): d0's DEPTH aspect is copied into the private image S right before R0 (outside any scope),
//     R0 is not recorded (a T5(b) hold frame for SB / R1, as N3 A2): textures 13 / 15 keep the previous complete atlas.
//   dynamic frame (kind 2): S is copied into d0's depth right before the first window draw (after the full leading
//     clear of this part), d0 claimed; marks, vehicles / peds, R0, SB, R1 as today: 15 = statics + this frame's dynamics.
//   dynamic frame without a window draw before R0 (the DynamicOnly caster list was empty; the title still issues R0):
//     R0 recognised as N3 A2 does (remembered d0 -> remembered 13), S copied into d0's depth right before R0, R0
//     recorded: 15 = the static layer alone.
//   abort (kind 3, or any refusal): R0 not recorded: 15 keeps the previous complete atlas.
// Hang safety: at most one depth copy of d0's size per title frame, bracketed by timestamps (own query pool); one copy
// above gta4_quest_m53_split_trip_us or 3 in a row above half of it trips the split off for the session (every later
// kind is refused here and the title's planner refuses `tripped`). A frame interval > 250 ms right after a split copy
// counts as a trip too (the CPU proxy of quest/m53/m53_rec.inc's probe; timestamps only arrive at slot completion).
//   gta4_quest_m53_split_negctl 1   the restore copy is skipped (counted): the oracle must FAIL. Wrong shadows; a short
//                                   test only.
//   gta4_quest_m53_split_oracle_eps N   the oracle's jitter bound:
//                                   0 = 2 steps of the 24-bit depth grid at the texel (2^-24 x Wc: 0.25 mm at the
//                                   apex .. 6 mm at the edge), N > 0 = |A1 - B| <= N x 1e-9 instead. A far bad texel
//                                   within the bound is `jitter` (more than 16: FAIL jitter_many), above it `real`.
//   gta4_quest_m53_split_oracle_halo H  the near class's radius in texels (2; 0..8): a bad texel within H texels of a
//                                   moving one (A1 != A2) is `near` (single texels of thin moving geometry 3 texels
//                                   away were FAILs at 2). Printed as halo= in m53-oracle lines.
//   gta4_quest_m53_split_oracle_dump K  the first K real FAILs of a session write A1 / B / A2 (raw float32, w x h) as
//                                   m53_oracle_<sandwich>_{a1,b,a2}.f32 + m53_oracle_<sandwich>.txt
//                                   ("w h sandwich title_frame real_px") to the app files dir.

REXCVAR_DEFINE_UINT32(gta4_quest_m53_split_trip_us, 4000, "GTA IV/Graphics/Shadows",
                      "Split GPU trip: one snapshot / restore copy above this many microseconds (or 3 in a row "
                      "above half of it) turns the split off for the session.")
    .range(100, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m53_split_negctl, 0, "GTA IV/Graphics/Shadows",
                      "Split negative control: 1 = skip the static layer's restore on dynamic frames (the oracle "
                      "must report FAIL). Wrong shadows while on.")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m53_split_oracle_eps, 0, "GTA IV/Graphics/Shadows",
                      "Split oracle jitter bound: 0 = 2 steps of the 24-bit light depth grid at the texel; N > 0 = "
                      "a far bad texel with |A1 - B| <= N x 1e-9 is jitter (not a FAIL unless more than 16); 1 = no "
                      "jitter class in practice (1e-9 is below every float ULP of texture 15: the strict oracle).")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m53_split_oracle_halo, 2, "GTA IV/Graphics/Shadows",
                      "Split oracle near class: a bad texel within this many texels (Chebyshev) of a moving texel "
                      "(A1 != A2) is `near` (counted, not a FAIL). 2 = the default; 0 = no near class.")
    .range(0, 8)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m53_split_oracle_dump, 0, "GTA IV/Graphics/Shadows",
                      "Split oracle: the first K real FAILs of a session write texture 15 of A1 / B / A2 as raw "
                      "float32 files m53_oracle_<sandwich>_*.f32 (+ .txt) to the app files dir (19.7 MB and a recorder "
                      "hitch each; at most 8). 0 = off.")
    .range(0, 8)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

struct Gta4NativeGraphicsSystem::M53SplitRecState {
  quest_m53::RecSplit rec;
  quest_m53::RecEnv env;
  bool frame_open = false, prev_title_present = true, title_window_seen = false;
  uint64_t title_frames = 0;
  // d0 as the first window draw of this title frame named it
  SurfaceDescriptor d0_desc{};
  bool d0_have = false;
  // the static layer
  nd_dr::Image S;
  bool snap_valid = false;
  uint32_t snap_id = 0;
  VkImage snap_d0 = VK_NULL_HANDLE;
  std::vector<std::pair<uint64_t, nd_dr::Image>> retired;  // (frame retired, image): destroyed 16 frames later
  // timestamps
  bool ts_tried = false;
  VkQueryPool qp = VK_NULL_HANDLE;
  double tick_ns = 0;
  uint64_t ts_mask = 0;
  static constexpr uint32_t kTsPairs = 8;
  struct TsPend {
    bool busy = false;
    uint32_t slot = 0;
    uint64_t latch = 0;
    uint8_t op = 0;
  };
  std::array<TsPend, kTsPairs> ts{};
  uint32_t ts_next = 0;
  quest_m53::TripGuard trip;
  int64_t last_copy_ns = 0;  // the CPU proxy
  uint32_t cpu_trips = 0;
  // feedback
  uint32_t faults = 0;
  // the oracle
  quest_m53::OracleSeq oseq;
  struct OracleBuf {
    NativeUploadBuffer buf;
    bool coherent = true, pending = false, done = false;
    uint32_t slot = 0, w = 0, h = 0;
    uint64_t latch = 0, title_frame = 0, sandwich = 0;
  };
  std::array<OracleBuf, 4> ob{};       // [role] (1 A1, 2 B, 3 A2)
  uint8_t oracle_due = 0;              // the role whose texture 15 is read at the next title frame's first command
  uint64_t oracle_due_frame = 0, sandwich = 0;
  bool oracle_alloc_failed = false;
  // window counters
  uint64_t parts = 0, frames = 0, cap = 0, dyn = 0, abort = 0, negctl = 0, trips = 0, copies = 0;
  std::array<uint64_t, quest_m53::kRrCount> ref{};
  uint64_t copy_ns_sum = 0, copy_ns_max = 0, copy_n = 0;
  uint64_t o_n = 0, o_pass = 0, o_fail = 0, o_skip_order = 0, o_skip_moving = 0, o_skip_readback = 0, o_bad_max = 0;
  uint64_t o_near_max = 0, o_near_n = 0, o_near_logged = 0;
  float o_near_delta_max = 0;
  uint64_t o_skip_empty = 0, o_shadowed_min = UINT64_MAX;
  double o_stable_min = 100.0;
  // the oracle classes: real / jitter per window (samples with any, max px, max delta), fail reasons
  uint64_t o_real_n = 0, o_real_max = 0, o_jit_n = 0, o_jit_max = 0, o_fail_real = 0, o_fail_jit = 0;
  float o_real_delta_max = 0, o_jit_delta_max = 0, o_jit_steps_max = 0;
  quest_m53::OracleDumpBudget o_dump;  // (per session: the first K real FAILs)
  bool o_dump_fail_logged = false;
  uint64_t o_restart_seen = 0;  // oseq.restarts at the last m53-oracle line (the window's restart= is the difference)
  uint32_t log_countdown = 300;
  uint64_t window = 0;
};

namespace {
int64_t M53sNowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
// The oracle dump of one real FAIL (gta4_quest_m53_split_oracle_dump): texture 15 of A1 / B / A2 as raw little-endian
// float32, w x h row-major, m53_oracle_<sandwich>_{a1,b,a2}.f32, and m53_oracle_<sandwich>.txt = "w h sandwich
// title_frame real_px" (title_frame = B's) in the app files dir (M53RecFilesDir, quest/m53/m53_rec.inc). A failed
// open is logged once per session.
void M53sOracleDump(const void* a1, const void* b, const void* a2, uint32_t w, uint32_t h, uint64_t sandwich,
                    uint64_t title_frame, uint64_t real_px, bool& fail_logged) {
  const int64_t t0 = M53sNowNs();
  const size_t bytes = size_t(w) * h * 4;
  const std::string stem = fmt::format("{}/m53_oracle_{}", M53RecFilesDir(), sandwich);
  const std::pair<const char*, const void*> parts[3] = {{"a1", a1}, {"b", b}, {"a2", a2}};
  bool ok = true;
  for (const auto& [name, data] : parts) {
    const std::string path = fmt::format("{}_{}.f32", stem, name);
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
      if (!fail_logged) NdLog(fmt::format("m53-oracle dump: open failed {} (logged once)", path));
      fail_logged = true;
      return;
    }
    ok = std::fwrite(data, 1, bytes, f) == bytes && ok;
    std::fclose(f);
    ::chmod(path.c_str(), 0666);
  }
  const std::string txt = stem + ".txt";
  if (FILE* f = std::fopen(txt.c_str(), "wb")) {
    const std::string line = fmt::format("{} {} {} {} {}\n", w, h, sandwich, title_frame, real_px);
    std::fwrite(line.data(), 1, line.size(), f);
    std::fclose(f);
    ::chmod(txt.c_str(), 0666);
  } else if (!fail_logged) {
    NdLog(fmt::format("m53-oracle dump: open failed {} (logged once)", txt));
    fail_logged = true;
  }
  NdLog(fmt::format("m53-oracle dump: {}_{{a1,b,a2}}.f32 {}x{} write={} sandwich={} title_frame={} real_px={} ms={:.1f}",
                    stem, w, h, ok ? "ok" : "SHORT", sandwich, title_frame, real_px,
                    double(M53sNowNs() - t0) * 1e-6));
}
}  // namespace

// TholdExecuteFeedback (the title's Present thread, once per Present while T-hold's switches are on): the title's split
// mode in the query's first record word; the byte for Feedback::drive_pad.
uint8_t Gta4NativeGraphicsSystem::M53SplitFeedback(const QuestShadowDecisionCommand& query) {
  m53s_title_mode_.store(uint8_t(std::min<uint32_t>(query.record[0], 2u)), std::memory_order_relaxed);
  return m53s_fb_.load(std::memory_order_relaxed);
}

bool Gta4NativeGraphicsSystem::M53SplitTsInit() {
  M53SplitRecState& s = *m53s_;
  if (s.ts_tried) return s.qp != VK_NULL_HANDLE;
  s.ts_tried = true;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vd = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vd) return false;
  const auto& ifn = vd->vulkan_instance()->functions();
  VkPhysicalDeviceProperties props{};
  ifn.vkGetPhysicalDeviceProperties(vd->physical_device(), &props);
  uint32_t families = 0;
  ifn.vkGetPhysicalDeviceQueueFamilyProperties(vd->physical_device(), &families, nullptr);
  std::vector<VkQueueFamilyProperties> family(families);
  ifn.vkGetPhysicalDeviceQueueFamilyProperties(vd->physical_device(), &families, family.data());
  const uint32_t f = vd->queue_family_native_offscreen();
  const uint32_t bits = f < families ? family[f].timestampValidBits : 0;
  if (!bits || props.limits.timestampPeriod <= 0.0f) {
    NdLog("m53-split-rec: no timestamps on the frame's queue family: the split is refused (no_ts)");
    return false;
  }
  s.tick_ns = props.limits.timestampPeriod;
  s.ts_mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
  VkQueryPoolCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  info.queryType = VK_QUERY_TYPE_TIMESTAMP;
  info.queryCount = M53SplitRecState::kTsPairs * 2;
  if (vd->functions().vkCreateQueryPool(vd->device(), &info, nullptr, &s.qp) != VK_SUCCESS) {
    s.qp = VK_NULL_HANDLE;
    NdLog("m53-split-rec: query pool refused: the split is refused (no_ts)");
    return false;
  }
  return true;
}

void Gta4NativeGraphicsSystem::M53SplitPublishFb() {
  M53SplitRecState& s = *m53s_;
  quest_m53::RecFb f;
  f.faults = s.faults & 7u;
  f.tripped = s.trip.tripped;
  f.snap_valid = s.snap_valid;
  f.snap_id = s.snap_id;
  f.able = s.env.tail && s.env.ts && !s.env.sh_held && !s.trip.tripped;
  m53s_fb_.store(quest_m53::PackFb(f), std::memory_order_relaxed);
}

// The end of a title frame (detected at the next part's begin): a planned kind without R0 is a fault (no_r0); faults
// invalidate the snapshot.
void Gta4NativeGraphicsSystem::M53SplitEndTitleFrame() {
  M53SplitRecState& s = *m53s_;
  const quest_m53::SplitKind planned = s.rec.kind;
  const bool fault = s.rec.End();
  if (s.rec.refusal != quest_m53::kRrNone) ++s.ref[s.rec.refusal];
  if (fault) {
    ++s.faults;
    s.snap_valid = false;
  }
  if (s.rec.kind == quest_m53::SplitKind::kAbort || (fault && planned != quest_m53::SplitKind::kNone)) ++s.abort;
  // the oracle: a tagged title frame's texture 15 is read at the next title frame's first command
  if (s.rec.tag) {
    const quest_m53::OracleRole role = s.oseq.Note(s.title_frames, s.rec.kind);
    if (role == quest_m53::kRoleNone) {
      ++s.o_skip_order;
    } else {
      if (role == quest_m53::kRoleA1) {
        ++s.sandwich;
        for (auto& b : s.ob) b.done = b.pending = false;  // (an unfinished older sandwich is dropped: order)
      }
      s.oracle_due = role;
      s.oracle_due_frame = s.title_frames;
    }
  }
  s.rec.Begin(quest_m53::SplitKind::kNone, 0, false);
  s.frame_open = false;
  s.title_window_seen = false;
  s.d0_have = false;
}

// RecordNativeFrame, after NdShtFrameBegin / the T-hold seeds: this part's kind (the live record of the title frame)
// and the refusal facts.
void Gta4NativeGraphicsSystem::M53SplitFrameBegin(bool skip_shadows, bool shadows_off, bool diagnostic) {
  m53s_on_ = false;
  const uint8_t mode = m53s_title_mode_.load(std::memory_order_relaxed);
  if (!mode && !m53s_) [[likely]] return;
  if (!m53s_) m53s_ = std::make_shared<M53SplitRecState>();
  M53SplitRecState& s = *m53s_;
  ++s.parts;
  const int64_t now = M53sNowNs();
  // the CPU proxy of the GPU trip: a frame interval > 250 ms right after a split copy
  if (s.last_copy_ns && now - s.last_copy_ns > 250000000) {
    ++s.cpu_trips;
    NdLog(fmt::format("m53-split-rec: cpu trip {} (frame interval {} ms after a split copy)", s.cpu_trips,
                      (now - s.last_copy_ns) / 1000000));
    if (s.cpu_trips >= 3 && !s.trip.tripped) {
      s.trip.tripped = true;
      ++s.trips;
      NdLog("m53-split-rec: TRIPPED (3 cpu trips): the split is off for the session");
    }
  }
  s.last_copy_ns = 0;
  // retired images (16 frames: no frame in flight uses them any more)
  if (!s.retired.empty()) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
    for (auto it = s.retired.begin(); it != s.retired.end();) {
      if (s.parts - it->first > 16) {
        nd_dr::DestroyImage(device, it->second);
        it = s.retired.erase(it);
      } else {
        ++it;
      }
    }
  }
  if (s.frame_open && s.prev_title_present) M53SplitEndTitleFrame();
  s.prev_title_present = quest_frame_title_present_;
  const bool first_part = !s.frame_open;
  TholdMeta* t = thold_meta_.load(std::memory_order_acquire);
  const bool exec = t && thold_frame_ && t->part.mode == quest_thold::PartMode::kExecute;
  if (exec && t->part_has_rec) {
    if (s.frame_open) M53SplitEndTitleFrame();  // (a title frame whose Present part was not recorded)
    const quest_thold::Record& r = t->m.live_rec;
    const bool plain = r.verdict == uint8_t(quest_thold::Verdict::kRedraw) &&
                       !(r.flags & (quest_thold::kFlagInverted | quest_thold::kFlagNoDrop));
    const uint8_t bits = plain ? uint8_t(r.drive_bits & quest_m53::kM53Mask) : uint8_t(0);
    s.rec.Begin(quest_m53::KindOfBits(bits), quest_m53::IdOfBits(bits), quest_m53::TagOfBits(bits));
    s.frame_open = true;
    ++s.title_frames;
    ++s.frames;
    if (s.rec.kind == quest_m53::SplitKind::kCapture) ++s.cap;
    if (s.rec.kind == quest_m53::SplitKind::kDynamic) ++s.dyn;
  } else if (!s.frame_open) {
    s.frame_open = true;  // a title frame without a record (T-hold not executing): kind none
    ++s.title_frames;
    ++s.frames;
  }
  // this part's facts
  quest_m53::RecEnv& e = s.env;
  e = {};
  e.tail = nd_sht_frame_ && nd_sht_ && (nd_sht_->bits & kNdShtTailSkip) != 0;
  e.tripped = s.trip.tripped;
  e.ts = M53SplitTsInit();
  e.sh_held = sh_held_on_;
  e.diag = diagnostic;
  e.skip = skip_shadows || shadows_off;
  e.n3 = nd_sht_ && nd_sht_->f.n3_seeded;
  M53SplitPublishFb();
  m53s_on_ = s.rec.kind != quest_m53::SplitKind::kNone && s.rec.stage != quest_m53::RecStage::kDone;
  // the oracle readback of the previous tagged title frame, at this title frame's first command
  if (s.oracle_due && first_part && s.oracle_due_frame + 1 == s.title_frames) m53_frame_ = true;
  else if (s.oracle_due && first_part) {
    s.oracle_due = 0;
    ++s.o_skip_readback;
  }
  // the line
  if (--s.log_countdown == 0) {
    s.log_countdown = 300;
    std::string line = fmt::format(
        "m53-split-rec w={} mode={} per 300 parts: title_frames={} cap={} dyn={} abort={} ref=[", ++s.window, mode,
        s.frames, s.cap, s.dyn, s.abort);
    for (uint32_t i = 1; i < quest_m53::kRrCount; ++i)
      line += fmt::format("{}{}:{}", i > 1 ? " " : "", quest_m53::kRecRefNames[i], s.ref[i]);
    line += fmt::format("] negctl={} copies={} copy_us=avg:{:.0f},max:{:.0f} trips={} tripped={} snap=id:{},valid:{} "
                        "able={} faults={}",
                        s.negctl, s.copies, s.copy_n ? double(s.copy_ns_sum) / double(s.copy_n) * 1e-3 : 0.0,
                        double(s.copy_ns_max) * 1e-3, s.trips, int(s.trip.tripped), s.snap_id, int(s.snap_valid),
                        int(e.tail && e.ts && !e.sh_held && !s.trip.tripped), s.faults);
    NdLog(line);
    // (a PASS needs n > 0 and >= 64 stable shadowed texels; `empty` = a scene without a held shadow: no verdict)
    const uint64_t o_restart = s.oseq.restarts - s.o_restart_seen;
    s.o_restart_seen = s.oseq.restarts;
    if (s.o_n || s.o_skip_order || s.o_skip_readback || s.o_skip_moving || s.o_skip_empty || o_restart)
      NdLog(fmt::format("m53-oracle n={} pass={} fail={} skip=[order:{} moving:{} readback:{} empty:{}] bad_px=max:{} "
                        "stable_pct=min:{:.2f} shadowed_px=min:{} negctl={} near=[samples:{} px_max:{} delta_max:{:.3g}]",
                        s.o_n, s.o_pass, s.o_fail, s.o_skip_order, s.o_skip_moving, s.o_skip_readback, s.o_skip_empty,
                        s.o_bad_max, s.o_n ? s.o_stable_min : 0.0,
                        s.o_shadowed_min == UINT64_MAX ? 0ull : (unsigned long long)s.o_shadowed_min,
                        REXCVAR_GET(gta4_quest_m53_split_negctl), s.o_near_n, s.o_near_max, s.o_near_delta_max) +
            // (appended: far texels split into real (FAIL) and jitter (within the bound, counted); fail_why =
            // the fail reasons; eps = the cvar (0: 2 depth grid steps per texel))
            fmt::format(" real=[samples:{} px_max:{} delta_max:{:.3g}] jitter=[samples:{} px_max:{} delta_max:{:.3g} "
                        "steps_max:{:.2f}] fail_why=[real:{} jitter_many:{}] eps={} dumps={}",
                        s.o_real_n, s.o_real_max, s.o_real_delta_max, s.o_jit_n, s.o_jit_max, s.o_jit_delta_max,
                        s.o_jit_steps_max, s.o_fail_real, s.o_fail_jit, REXCVAR_GET(gta4_quest_m53_split_oracle_eps),
                        s.o_dump.done) +
            // (appended: unfinished sandwiches dropped by a new A1 -- the title's set cancels; NOT in skip order)
            fmt::format(" restart={}", o_restart) +
            // (appended: the near class's halo in texels, gta4_quest_m53_split_oracle_halo at the print)
            fmt::format(" halo={}", std::min<uint32_t>(REXCVAR_GET(gta4_quest_m53_split_oracle_halo),
                                                       quest_m53::kOracleHaloMax)));
    s.frames = s.cap = s.dyn = s.abort = s.negctl = s.copies = 0;
    s.ref = {};
    s.copy_ns_sum = s.copy_ns_max = s.copy_n = 0;
    s.o_n = s.o_pass = s.o_fail = s.o_skip_order = s.o_skip_moving = s.o_skip_readback = s.o_bad_max = 0;
    s.o_skip_empty = 0;
    s.o_near_max = s.o_near_n = 0;
    s.o_near_delta_max = 0;
    s.o_real_n = s.o_real_max = s.o_jit_n = s.o_jit_max = s.o_fail_real = s.o_fail_jit = 0;
    s.o_real_delta_max = s.o_jit_delta_max = s.o_jit_steps_max = 0;
    s.o_shadowed_min = UINT64_MAX;
    s.o_stable_min = 100.0;
  }
}

namespace {
template <class SurfaceImage>
bool M53sD0Ok(const SurfaceImage* d0) {
  return d0 && d0->resource.image && (d0->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) && d0->samples == VK_SAMPLE_COUNT_1_BIT &&
         d0->layout != VK_IMAGE_LAYOUT_UNDEFINED && d0->width && d0->height && d0->width <= 4096 &&
         d0->height <= 4096;
}
}  // namespace

// The tail's first window draw of a part (NdShtAtCommand): remembers d0; a dynamic frame's restore. True: the caller
// runs NdShtOutside before the draw (M53SplitOutside op 2).
bool Gta4NativeGraphicsSystem::M53SplitAtWindow(const NativeCommand& command, bool lead_full) {
  M53SplitRecState& s = *m53s_;
  const NativePipelineState* state = command.pipeline_state.get();
  const bool first = !s.title_window_seen;
  s.title_window_seen = true;
  if (state && !s.d0_have) {
    s.d0_desc = state->depth_stencil;
    s.d0_have = true;
  }
  if (s.rec.kind != quest_m53::SplitKind::kDynamic) return false;
  NativeSurfaceImage* d0 =
      state ? GetOrCreateSurfaceImage(state->depth_stencil, true, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false) : nullptr;
  quest_m53::RecEnv e = s.env;
  e.d0_ok = M53sD0Ok(d0);
  e.lead = lead_full;
  e.snap_valid = s.snap_valid;
  e.snap_id = s.snap_id;
  e.snap_shape = e.d0_ok && s.S.image && s.S.format == d0->format && s.S.width == d0->width &&
                 s.S.height == d0->height && s.snap_d0 == d0->resource.image;
  // (a free timestamp pair for the copy)
  if (e.ts && s.ts[s.ts_next].busy) e.ts = false;
  if (!s.rec.AtWindow(e, first)) {
    m53s_on_ = s.rec.stage != quest_m53::RecStage::kDone && s.rec.kind != quest_m53::SplitKind::kNone;
    return false;
  }
  if (REXCVAR_GET(gta4_quest_m53_split_negctl)) {
    ++s.negctl;  // the negative control: no restore (d0 keeps the leading clear: dynamics only reach 15)
    return false;
  }
  return true;
}

// The tail's R0 (NdShtAtCommand, before it is recorded): bit 1 = snapshot (NdShtOutside op 1), bit 2 = drop R0,
// bit 4 = restore (NdShtOutside op 2) before R0 and record R0 (a dynamic frame with no window draw before R0).
uint32_t Gta4NativeGraphicsSystem::M53SplitAtR0(const NativeCommand& command) {
  M53SplitRecState& s = *m53s_;
  quest_m53::RecEnv e = s.env;
  // no window draw in this title frame: d0 is R0's own depth target (the tail matched R0's source with the remembered d0)
  if (!s.d0_have) {
    if (const NativePipelineState* state = command.pipeline_state.get(); state && state->depth_stencil.handle) {
      s.d0_desc = state->depth_stencil;
      s.d0_have = true;
    }
  }
  NativeSurfaceImage* d0 =
      s.d0_have ? GetOrCreateSurfaceImage(s.d0_desc, true, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false) : nullptr;
  e.d0_ok = M53sD0Ok(d0);
  if (e.ts && s.ts[s.ts_next].busy) e.ts = false;
  if (s.rec.kind == quest_m53::SplitKind::kCapture && quest_m53::RecSplit::Common(e) == quest_m53::kRrNone) {
    // S of d0's own format / size / aspect (a shape change: the old one retired; refused: the frame aborts)
    if (s.S.image && (s.S.format != d0->format || s.S.width != d0->width || s.S.height != d0->height ||
                      s.S.aspect != d0->aspect)) {
      s.retired.emplace_back(s.parts, s.S);
      s.S = nd_dr::Image{};
      s.snap_valid = false;
    }
    if (!s.S.image) {
      auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
      const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
      if (!device || !nd_dr::CreateImage(device, d0->format, d0->aspect, d0->width, d0->height, s.S)) {
        s.S = nd_dr::Image{};
        s.rec.Refuse(quest_m53::kRrAlloc);
      }
    }
  }
  if (s.rec.kind == quest_m53::SplitKind::kDynamic && !s.title_window_seen) {
    // (the restore's own facts: the layer, its id, its shape against this d0; the leading clear is not needed -- the
    // copy right before R0 covers d0's whole depth)
    e.snap_valid = s.snap_valid;
    e.snap_id = s.snap_id;
    e.snap_shape = e.d0_ok && s.S.image && s.S.format == d0->format && s.S.width == d0->width &&
                   s.S.height == d0->height && s.snap_d0 == d0->resource.image;
  }
  const uint8_t a = s.rec.AtR0(e, s.title_window_seen);
  m53s_on_ = false;  // (the title frame's last hook)
  if (a & quest_m53::kRaSnapshot) {
    s.snap_valid = false;  // (valid once the copy is recorded)
    return 3u;
  }
  if (a & quest_m53::kRaRestore) {
    if (REXCVAR_GET(gta4_quest_m53_split_negctl)) {
      ++s.negctl;  // the negative control: no restore (R0 records d0 without the static layer)
      return 0u;
    }
    return 4u;
  }
  return (a & quest_m53::kRaDropR0) ? 2u : 0u;
}

// NdShtOutside (outside any scope): op 1 = d0 -> S (snapshot), op 2 = S -> d0 (restore).
void Gta4NativeGraphicsSystem::M53SplitOutside(VkCommandBuffer command_buffer, const NativeCommand& command,
                                               uint8_t op) {
  M53SplitRecState& s = *m53s_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  const SurfaceDescriptor desc = s.d0_desc;
  NativeSurfaceImage* d0 = s.d0_have ? GetOrCreateSurfaceImage(desc, true, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false)
                                     : nullptr;
  const bool to_private = op == 1;
  // (re-checked here: the image may have been re-created between the hook and this call)
  if (!device || !M53sD0Ok(d0) || !s.qp || !s.S.image || s.S.format != d0->format || s.S.width != d0->width ||
      s.S.height != d0->height || (!to_private && s.snap_d0 != d0->resource.image) ||
      s.ts[s.ts_next].busy) [[unlikely]] {
    // the kind becomes an abort: a restore refused here before the first window draw still has its R0 dropped by
    // M53SplitAtR0 (when the tail recognises R0); a restore refused right before R0 (window-less dynamic frame) or a
    // snapshot refused at R0 is past that point -- R0 is then recorded / dropped as already decided. Counted as a fault,
    // the snapshot dropped (the title ends the run)
    s.rec.Refuse(quest_m53::kRrD0);
    ++s.faults;
    s.snap_valid = false;
    M53SplitPublishFb();
    NdLog(fmt::format("m53-split-rec: copy op {} refused at record time (d0 / S / query pair changed)", op));
    return;
  }
  const auto& dfn = device->functions();
  const uint32_t pair = s.ts_next;
  s.ts_next = (s.ts_next + 1) % M53SplitRecState::kTsPairs;
  dfn.vkCmdResetQueryPool(command_buffer, s.qp, pair * 2, 2);
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, pair * 2);
  // layouts exactly as ShHeldCopy (quest/deferred/nd_sh_held.inc): d0 from its tracked layout to TRANSFER and back,
  // S tracked in nd_dr::Image::layout
  const VkImageLayout from = d0->layout;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(from, d0->aspect);
  const VkImageLayout d0_transfer =
      to_private ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  NdLaBarrier(dfn, command_buffer, d0->resource.image, d0->aspect, from, d0_transfer,
              sync.stages | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT,
              to_private ? VK_ACCESS_TRANSFER_READ_BIT : VK_ACCESS_TRANSFER_WRITE_BIT);
  ShImageToTransfer(dfn, command_buffer, s.S, to_private);
  VkImageCopy region{};
  region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
  region.extent = {d0->width, d0->height, 1};
  if (to_private)
    dfn.vkCmdCopyImage(command_buffer, d0->resource.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.S.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  else
    dfn.vkCmdCopyImage(command_buffer, s.S.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, d0->resource.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  const NativeImageLayoutSynchronization after = ImageLayoutSynchronization(from, d0->aspect);
  NdLaBarrier(dfn, command_buffer, d0->resource.image, d0->aspect, d0_transfer, from, VK_PIPELINE_STAGE_TRANSFER_BIT,
              to_private ? VkAccessFlags(VK_ACCESS_TRANSFER_READ_BIT) : VkAccessFlags(VK_ACCESS_TRANSFER_WRITE_BIT),
              after.stages | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                  VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              after.access | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                  VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT);
  d0->layout = from;
  // (S stays in its transfer layout between frames; a later ShImageToTransfer adds the dependency)
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, pair * 2 + 1);
  s.ts[pair] = {true, active_frame_slot_ & 1u, s.parts, op};
  s.last_copy_ns = M53sNowNs();
  ++s.copies;
  if (to_private) {
    s.snap_valid = true;
    s.snap_id = s.rec.id;
    s.snap_d0 = d0->resource.image;
  } else {
    // d0 holds what the copy wrote: the next scope on it loads, the repeated-clear memo sees a writer
    ClaimSurfaceContent(*d0, desc, true, nd_sht_ ? nd_sht_->submitted : 0u, command.render_phase,
                        NativePlacementOwner::WriteKind::kDrawDepth, VK_IMAGE_ASPECT_DEPTH_BIT);
  }
  M53SplitPublishFb();
}

// M53Outside (the first command of a title frame after a tagged one): texture 15 into the role's readback buffer.
void Gta4NativeGraphicsSystem::M53SplitOracleOutside(VkCommandBuffer command_buffer) {
  if (!m53s_) return;
  M53SplitRecState& s = *m53s_;
  const uint8_t role = s.oracle_due;
  s.oracle_due = 0;
  if (!role) return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  NativeTextureImage* t15 = nullptr;
  if (device && nd_sht_ && nd_sht_->rem_t15_gen) {
    const auto it = native_texture_images_.find(nd_sht_->rem_t15_gen);
    if (it != native_texture_images_.end() && it->second) t15 = it->second.get();
  }
  if (!t15 || t15->aspect != VK_IMAGE_ASPECT_COLOR_BIT || t15->layout == VK_IMAGE_LAYOUT_UNDEFINED ||
      !t15->resource.image || (t15->format != VK_FORMAT_R32_SFLOAT && t15->format != VK_FORMAT_R32_UINT &&
                               t15->format != VK_FORMAT_R32_SINT)) {
    ++s.o_skip_readback;
    return;
  }
  auto& b = s.ob[role];
  const VkDeviceSize bytes = VkDeviceSize(t15->width) * t15->height * 4;
  if (b.pending) {  // (the previous sandwich's readback of this role has not completed: skip)
    ++s.o_skip_readback;
    return;
  }
  if (!b.buf.buffer || b.buf.capacity < bytes) {
    if (b.buf.buffer) DestroyNativeUploadBuffer(b.buf);
    b.buf = NativeUploadBuffer{};
    if (s.oracle_alloc_failed || !CreateNativeUploadBuffer(NdLaAlign(bytes, 1u << 20), b.buf, true)) {
      b.buf = NativeUploadBuffer{};
      if (!s.oracle_alloc_failed) NdLog("m53-oracle: readback buffer refused (the oracle is off for the session)");
      s.oracle_alloc_failed = true;
      ++s.o_skip_readback;
      return;
    }
    b.coherent = (device->memory_types().host_coherent & (1u << b.buf.memory_type)) != 0;
  }
  const auto& dfn = device->functions();
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(t15->layout, VK_IMAGE_ASPECT_COLOR_BIT);
  NdLaBarrier(dfn, command_buffer, t15->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, t15->layout,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sync.stages | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, sync.access,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {t15->width, t15->height, 1};
  dfn.vkCmdCopyImageToBuffer(command_buffer, t15->resource.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b.buf.buffer, 1,
                             &copy);
  NdLaBarrier(dfn, command_buffer, t15->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              t15->layout, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT,
              sync.stages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                  VK_PIPELINE_STAGE_TRANSFER_BIT,
              sync.access | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
  b.pending = true;
  b.done = false;
  b.slot = active_frame_slot_ & 1u;
  b.latch = s.parts;
  b.w = t15->width;
  b.h = t15->height;
  b.title_frame = s.oracle_due_frame;
  b.sandwich = s.sandwich;
}

// CompleteNativeFrameSlot (from M53OnSlotCompleted): the copies' GPU time / trip, the oracle readbacks and verdict.
void Gta4NativeGraphicsSystem::M53SplitOnSlotCompleted(uint32_t slot) {
  if (!m53s_) [[likely]] return;
  M53SplitRecState& s = *m53s_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!device) return;
  const auto& dfn = device->functions();
  for (uint32_t i = 0; i < M53SplitRecState::kTsPairs; ++i) {
    auto& p = s.ts[i];
    if (!p.busy || p.slot != slot || p.latch == s.parts) continue;
    p.busy = false;
    uint64_t ts[2] = {};
    if (dfn.vkGetQueryPoolResults(device->device(), s.qp, i * 2, 2, sizeof(ts), ts, sizeof(uint64_t),
                                  VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
      continue;
    const uint64_t ns = uint64_t(double((ts[1] - ts[0]) & s.ts_mask) * s.tick_ns);
    s.copy_ns_sum += ns;
    s.copy_ns_max = std::max(s.copy_ns_max, ns);
    ++s.copy_n;
    const uint64_t once = uint64_t(REXCVAR_GET(gta4_quest_m53_split_trip_us)) * 1000;
    if (s.trip.Step(ns, once, once / 2, 3)) {
      ++s.trips;
      s.snap_valid = false;
      NdLog(fmt::format("m53-split-rec: TRIPPED: copy op {} took {:.3f} ms ({} slow in a row; limit {:.3f} ms once / "
                        "half x 3): the split is off for the session",
                        p.op, double(ns) * 1e-6, s.trip.slow, double(once) * 1e-6));
      M53SplitPublishFb();
    }
  }
  // the oracle
  for (uint32_t role = 1; role <= 3; ++role) {
    auto& b = s.ob[role];
    if (!b.pending || b.slot != slot || b.latch == s.parts || !b.buf.mapping) continue;
    b.pending = false;
    if (!b.coherent) {
      VkMappedMemoryRange range{};
      range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
      range.memory = b.buf.memory;
      range.size = VK_WHOLE_SIZE;
      dfn.vkInvalidateMappedMemoryRanges(device->device(), 1, &range);
    }
    b.done = true;
  }
  auto& a1 = s.ob[1];
  auto& bb = s.ob[2];
  auto& a2 = s.ob[3];
  if (!(a1.done && bb.done && a2.done)) return;
  a1.done = bb.done = a2.done = false;
  ++s.o_n;
  if (a1.sandwich != bb.sandwich || bb.sandwich != a2.sandwich || bb.title_frame != a1.title_frame + 1 ||
      a2.title_frame != bb.title_frame + 1 || a1.w != bb.w || bb.w != a2.w || a1.h != bb.h || bb.h != a2.h) {
    ++s.o_skip_order;
    return;
  }
  const size_t n = size_t(a1.w) * a1.h;
  // the jitter bound: 2 depth grid steps per texel, or the cvar
  quest_m53::OracleTol tol = quest_m53::OracleTol::Design();
  if (const uint32_t eps = REXCVAR_GET(gta4_quest_m53_split_oracle_eps)) tol.eps_abs = double(eps) * 1e-9;
  // the near class's halo (gta4_quest_m53_split_oracle_halo, hot reload; clamped to 8 here and in OracleCompare)
  const uint32_t halo = std::min<uint32_t>(REXCVAR_GET(gta4_quest_m53_split_oracle_halo), quest_m53::kOracleHaloMax);
  const quest_m53::OracleResult r = quest_m53::OracleCompare(reinterpret_cast<const uint32_t*>(a1.buf.mapping),
                                                             reinterpret_cast<const uint32_t*>(bb.buf.mapping),
                                                             reinterpret_cast<const uint32_t*>(a2.buf.mapping), n, 0.9,
                                                             64, a1.w, halo, tol);
  const double stable_pct = n ? 100.0 * double(r.stable) / double(n) : 0.0;
  s.o_stable_min = std::min(s.o_stable_min, stable_pct);
  s.o_bad_max = std::max<uint64_t>(s.o_bad_max, r.bad_far);
  if (r.bad_real) {
    ++s.o_real_n;
    s.o_real_max = std::max<uint64_t>(s.o_real_max, r.bad_real);
    s.o_real_delta_max = std::max(s.o_real_delta_max, r.real_delta_max);
  }
  if (r.bad_jitter) {
    ++s.o_jit_n;
    s.o_jit_max = std::max<uint64_t>(s.o_jit_max, r.bad_jitter);
    s.o_jit_delta_max = std::max(s.o_jit_delta_max, r.jitter_delta_max);
    s.o_jit_steps_max = std::max(s.o_jit_steps_max, r.jitter_steps_max);
  }
  if (r.bad_near) {
    // bad texels within `halo` texels of a moving one (A1 != A2): a caster that moves by a few ULP per frame; counted,
    // not a FAIL. The first 12 of a session are logged with both boxes.
    ++s.o_near_n;
    s.o_near_max = std::max<uint64_t>(s.o_near_max, r.bad_near);
    s.o_near_delta_max = std::max(s.o_near_delta_max, r.near_delta_max);
    if (s.o_near_logged < 12) {
      ++s.o_near_logged;
      NdLog(fmt::format("m53-oracle near sandwich={} title_frame={} near_px={} far_px={} near_delta_max={:.3g} "
                        "moving={} bad_box=[{},{} {},{}] moving_box=[{},{} {},{}]",
                        bb.sandwich, bb.title_frame, r.bad_near, r.bad_far, r.near_delta_max, r.moving, r.bad_box[0],
                        r.bad_box[1], r.bad_box[2], r.bad_box[3], r.moving_box[0], r.moving_box[1], r.moving_box[2],
                        r.moving_box[3]));
    }
  }
  s.o_shadowed_min = std::min<uint64_t>(s.o_shadowed_min, r.shadowed);
  if (r.v == quest_m53::OracleVerdict::kPass) {
    ++s.o_pass;
  } else if (r.v == quest_m53::OracleVerdict::kFail) {
    ++s.o_fail;
    if (r.why == quest_m53::kOwReal) ++s.o_fail_real;
    if (r.why == quest_m53::kOwJitterMany) ++s.o_fail_jit;
    float fa = 0, fb = 0, ra = 0, rb = 0;
    std::memcpy(&fa, &r.a1, 4);
    std::memcpy(&fb, &r.b, 4);
    std::memcpy(&ra, &r.real_a1, 4);
    std::memcpy(&rb, &r.real_b, 4);
    // (the a1 / b pair after first_bad is first_bad's -- often a near texel; first_real's pair is the one that failed;
    // the old fields stay for the parsers, the classes are appended)
    NdLog(fmt::format("m53-oracle FAIL sandwich={} title_frame={} bad_px={} stable={} moving={} first_bad=({},{}) "
                      "a1={:08X} ({}) b={:08X} ({}) negctl={} far_px={} near_px={} far_delta_max={:.3g} "
                      "first_far=({},{}) bad_box=[{},{} {},{}] moving_box=[{},{} {},{}]",
                      bb.sandwich, bb.title_frame, r.bad, r.stable, r.moving, r.first_bad % a1.w, r.first_bad / a1.w,
                      r.a1, fa, r.b, fb, REXCVAR_GET(gta4_quest_m53_split_negctl), r.bad_far, r.bad_near,
                      r.far_delta_max, r.first_far % a1.w, r.first_far / a1.w, r.bad_box[0], r.bad_box[1],
                      r.bad_box[2], r.bad_box[3], r.moving_box[0], r.moving_box[1], r.moving_box[2],
                      r.moving_box[3]) +
          fmt::format(" why={} real_px={} jitter_px={} near_px={} real_delta_max={:.3g} jitter_delta_max={:.3g} "
                      "jitter_steps_max={:.2f} first_real=({},{}) real_a1={:08X} ({}) real_b={:08X} ({}) "
                      "real_box=[{},{} {},{}]",
                      quest_m53::kOracleWhyNames[r.why], r.bad_real, r.bad_jitter, r.bad_near, r.real_delta_max,
                      r.jitter_delta_max, r.jitter_steps_max, r.first_real < 0 ? -1 : r.first_real % a1.w,
                      r.first_real < 0 ? -1 : r.first_real / a1.w, r.real_a1, ra, r.real_b, rb, r.real_box[0],
                      r.real_box[1], r.real_box[2], r.real_box[3]) +
          fmt::format(" halo={}", halo));  // (appended: the near class's radius this sandwich used)
    // the dump (gta4_quest_m53_split_oracle_dump K): the first K real FAILs of the session, on this thread (the
    // readback buffers are mapped and complete here; nothing is allocated unless a dump is written)
    // This is the recorder thread (CompleteActiveNativeFrameSlot -> here, before RecordNativeFrame ->
    // M53SplitFrameBegin): a dump frame is a known hitch, and its interval must not count as a CPU trip of the split
    // (last_copy_ns = 0 skips the proxy for this interval)
    if (s.o_dump.Take(REXCVAR_GET(gta4_quest_m53_split_oracle_dump), r.why)) [[unlikely]] {
      M53sOracleDump(a1.buf.mapping, bb.buf.mapping, a2.buf.mapping, a1.w, a1.h, bb.sandwich, bb.title_frame,
                     r.bad_real, s.o_dump_fail_logged);
      s.last_copy_ns = 0;
    }
  } else if (r.v == quest_m53::OracleVerdict::kSkipEmpty) {
    ++s.o_skip_empty;
  } else {
    ++s.o_skip_moving;
  }
}

void Gta4NativeGraphicsSystem::M53SplitRelease() {
  m53s_on_ = false;
  m53s_fb_.store(0, std::memory_order_relaxed);
  if (!m53s_) return;
  M53SplitRecState& s = *m53s_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  nd_dr::DestroyImage(device, s.S);
  for (auto& r : s.retired) nd_dr::DestroyImage(device, r.second);
  s.retired.clear();
  for (auto& b : s.ob)
    if (b.buf.buffer) DestroyNativeUploadBuffer(b.buf);
  if (device && s.qp) device->functions().vkDestroyQueryPool(device->device(), s.qp, nullptr);
  m53s_.reset();
}
