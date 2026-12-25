// quest/xr/quest_hud.h: the XR thread's part of the RDR1
// VR HUD (VR menu WORLD AND HUD > HUD MODE = RDR1 or debug.gta4.vr_hud 1; CLASSIC: HudTick reads the mode once a second,
// nothing else here runs). Included inside class Presenter (quest_xr.cpp).
//
//  * HudTick (Frame, every XR frame; props once a second): the mode, the capture box (published to the game side), the
//    placement props, the dump request.
//  * HudCopy (SubmitCopy, appended to the copy's own submit after the eye copy; never with G3 / a D1 in-flight pick / a
//    ring that is not the swapchain's size; the XR2D draw and the latch records (AppSW's default) are fine: one command
//    buffer per latch record, quest_hud.h HudCopyGate / HudCmdSlot): the box of the RIGHT eye ring image
//    (debug.gta4.vr_hud_eye 1
//    default: the game's HUD reaches only the right eye; 0 = left eye, bottom-left box) in its outer bottom-RIGHT corner
//    (the game laid its radar there) -> blit into a
//    512 x 512 UNORM image -> the corners outside the inscribed circle zeroed -> copied (raw bytes, as the eye copy) into
//    the HUD quad swapchain (SRGB). Then the box is covered in both eye layers of the shown swapchain image
//    (debug.gta4.vr_hud_hide: 1 default = the 16 frame rows above the box stretched over it, 2 = black, 0 = left as is;
//    never on an xr_check copy). Only while the game moved the radar in the last 200 ms (no radar pass: cutscene, menu,
//    phone map, the game's own radar off -> no copy, no quad).
//  * HudLayers (Frame, after the projection layer): the minimap quad - in a vehicle the latched quad left of the wheel
//    (wheel: CarQuadFromWheel, else CarQuadFromSeat), on foot the RDR1 wrist quad on the LEFT grip with the gaze /
//    watch-check reveal - and AMMO ON GUN (the "clip/rest" text beside the RIGHT grip; VR FONT: the ammo font of the Syphon Filter 2 / Vice City VR ports,
//     menu rows HUD > AMMO COLOUR / AMMO SIZE, quest_menu_logic.h RasterizeAmmo).
//  * Diagnostics: "XR hud" every 5 s (while RDR1, or debug.gta4.vr_hud_log 1 in CLASSIC: the game side's radar pass
//    counters - moved / CLASSIC moved by the touch layout / CLASSIC left at the authored rect); <files>/xr_hud_dump_request
//    -> xr_hud_radar_N.ppm (the 512 x 512 quad image, read back), xr_hud_cover_N.ppm (the shown image of the box eye
//    around the box after the cover, 32 rows above it), xr_hud_other_N.ppm (the raw box of the other eye),
//    xr_hud_ammo_N.ppm (the ammo text over grey, in its AMMO COLOUR), xr_hud_N.txt (box,
//    poses, sources, counters); the request file is removed after the dump.
//  Props (read once a second): debug.gta4.vr_hud 0/1 | vr_hud_eye 1/0 | vr_hud_mask "dx,dy,r" per mille of the shown
//  radar rect (-26,-6,458; r 0 = the inscribed circle of the quad) | vr_hud_box "side,margin" per mille (200,120) | vr_hud_hide 0/1/2 |
//  vr_hud_wrist "along,lift,size" mm (130,-15,100; RDR1 debug.rdrvr.vr.hud.wrist) | vr_hud_wrist_tilt % (70) |
//  vr_hud_wrist_gaze 0 = always shown | vr_hud_ammo "along,across,lift,width" mm (60,50,40,108) |
//  vr_hud_ammo_style "colour,size" row indices (wins over AMMO COLOUR / AMMO SIZE; unattended checks) | vr_hud_car
//  "gap,lift,size,back" mm (40,0,160,0) | vr_hud_log 0/1 | vr_hud_fake 1 = a synthetic grip when a controller is not
//  located (unattended checks only: quest_hud.h FakeGrip; "fake N" in the line).

  static constexpr uint32_t kHudSize = 512;  // the minimap quad image (square)
  static constexpr VkDeviceSize kHudZeroBytes = VkDeviceSize(kHudSize) * kHudSize * 4;
  struct HudSc {
    XrSwapchain swapchain = XR_NULL_HANDLE;
    std::vector<VkImage> images;
    uint32_t index = 0;
    bool acquired = false, waited = false;
  };
  HudSc hud_sc_;
  VkImage hud_img_ = VK_NULL_HANDLE, hud_cover_ = VK_NULL_HANDLE;
  VkDeviceMemory hud_img_mem_ = VK_NULL_HANDLE, hud_cover_mem_ = VK_NULL_HANDLE;
  uint32_t hud_cover_w_ = 0, hud_cover_h_ = 0;
  VkBuffer hud_zero_ = VK_NULL_HANDLE, hud_dump_buf_ = VK_NULL_HANDLE;
  VkDeviceMemory hud_zero_mem_ = VK_NULL_HANDLE, hud_dump_mem_ = VK_NULL_HANDLE;
  void* hud_dump_mapped_ = nullptr;
  // One command buffer per latch record + the fence_ path (quest_hud.h HudCmdSlot: [0] fence_, [1 + r] record r): a
  // record is reused only after its fence signalled, so its HUD buffer is never reset while pending.
  static constexpr int kHudCmds = 1 + quest_xr2::kMaxRecords;
  VkCommandBuffer hud_cmds_[kHudCmds] = {};
  // V9. One submit, same command order. Cache the four independent fragments in reverse
  // priority (D, C, B, A). At most one new reusable recording on any HUD copy. The earlier
  // prefix is recorded in the current slot's normal one-time buffer until the suffix hits.
  struct HudTail {
    VkCommandBuffer extra[3]{};
    uint32_t count = 0;
  };
  struct HudSplit {
    enum Stage { A = 0, B = 1, C = 2, D = 3 };
    static constexpr int kMax = 21;
    using Rect = quest_hud::PxRect;
    struct Key {
      VkCommandPool pool;
      uint64_t ring, swapchain;
      uint32_t width, height;
      VkImage left, right, target, quad, map, cover;
      VkBuffer zero;
      VkImageView view;
      VkPipeline pipeline;
      VkPipelineLayout layout;
      Rect box, strip;
      int eye;
      bool alpha;
      float push[4];
      VkImage cut;  // the slot's cut-out (quest_hud_clean.h): the source of A, and no cover (C, D); null: the eye image
      static bool Equal(Rect a, Rect b) {
        return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
      }
      bool Same(int stage, const Key& b) const {
        if (pool != b.pool) return false;
        if (stage == B) return map == b.map && quad == b.quad;
        if (!Equal(box, b.box)) return false;
        if (stage == D) return swapchain == b.swapchain && target == b.target && cover == b.cover;
        if (ring != b.ring || width != b.width || height != b.height || left != b.left || right != b.right)
          return false;
        if (stage == A && cut != b.cut) return false;
        if (stage == C) return cover == b.cover && Equal(strip, b.strip);
        return eye == b.eye && map == b.map && zero == b.zero && view == b.view && pipeline == b.pipeline &&
               layout == b.layout && alpha == b.alpha && (!alpha || !std::memcmp(push, b.push, sizeof(push)));
      }
    };
    struct Entry {
      VkCommandBuffer cmd = VK_NULL_HANDLE;
      int owner = -1;
      uint64_t stamp = 0;
      Key key{};
      int n = 0;
      Rect strips[256]{};
      bool Same(int stage, const Key& k, int count, const Rect* mask) const {
        if (!stamp || !key.Same(stage, k)) return false;
        if (stage != A) return true;
        if (n != count) return false;
        for (int i = 0; i < n; ++i) if (!Key::Equal(strips[i], mask[i])) return false;
        return true;
      }
    };
    struct Stats {
      uint32_t hit = 0, cold = 0, reset = 0, busy = 0;
      int64_t max_cold_ns = 0, max_reset_ns = 0;
    } stats[4]{};
    std::vector<Entry> entries;
    uint64_t clock = 0;
    uint32_t full = 0, partial = 0, prefix = 0, bypass = 0, failed = 0;
    int64_t alloc_ns = 0;
    bool enabled = false, broken = false;

    // Exactly the same readiness condition as hud_cmds_[slot]. Release even if this
    // particular frame will not use HUD (e.g. a D1 in-flight pick). Other slots stay pinned.
    void Reap(int slot) {
      if (slot < 0 || slot >= kHudCmds) return;
      for (Entry& e : entries) if (e.owner == slot) e.owner = -1;
    }
    template <class Record>
    VkCommandBuffer Get(Device& d, VkDevice dev, int slot, const Key& key, int count, const Rect* strips,
                        bool more_main, VkCommandBuffer scratch, HudTail& tail, Record record) {
      if (broken || slot < 0 || slot >= kHudCmds || count < 0 || count > 256) return VK_NULL_HANDLE;
      auto fail = [&]() -> VkCommandBuffer {
        ++failed;
        broken = true;
        return VK_NULL_HANDLE;
      };
      if (entries.empty()) {
        const auto start = CxTime::now();
        // Six ring pairs, three quad images, six ring pairs, three main images.
        // Reserve three more main targets if a second chain is already visible.
        const int total = more_main ? kMax : 18;
        VkCommandBuffer handles[kMax]{};
        VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        info.commandPool = key.pool;
        info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        info.commandBufferCount = uint32_t(total);
        if (d.AllocateCommandBuffers(dev, &info, handles) != VK_SUCCESS) return fail();
        entries.resize(total);
        for (int i = 0; i < total; ++i) entries[i].cmd = handles[i];
        alloc_ns = CxNs(CxTime::now(), start);
      }
      const int bounds[5] = {0, 6, 9, 15, int(entries.size())};
      Entry* suffix[4]{};
      int first = 0;
      bool recorded = false;
      for (int stage = D; stage >= A; --stage) {
        if (stage == B && !key.quad) continue;
        if (stage >= C && key.cut) continue;
        Stats& m = stats[stage];
        Entry* oldest = nullptr;
        Entry* use = nullptr;
        bool occupied = false;
        for (int i = bounds[stage]; i < bounds[stage + 1]; ++i) {
          Entry& e = entries[i];
          if (e.owner >= 0) {
            if (e.Same(stage, key, count, strips)) occupied = true;
            continue;
          }
          if (e.Same(stage, key, count, strips)) use = &e;
          if (!oldest || e.stamp < oldest->stamp) oldest = &e;
        }
        if (use) {
          ++m.hit;
          suffix[stage] = use;
          continue;
        }
        if (occupied) ++m.busy;
        // Even with a single bank saturated by pending entries, the one-time prefix
        // always works. Never reset or resubmit a command owned by a different record.
        if (!oldest || occupied) {
          first = stage + 1;
          break;
        }
        const auto start = CxTime::now();
        const bool warm = oldest->stamp != 0;
        oldest->stamp = 0;
        if (warm && d.ResetCommandBuffer(oldest->cmd, 0) != VK_SUCCESS) return fail();
        if (!record(oldest->cmd, true, stage, stage)) return fail();
        const int64_t ns = CxNs(CxTime::now(), start);
        if (warm) {
          ++m.reset;
          m.max_reset_ns = std::max(m.max_reset_ns, ns);
        } else {
          ++m.cold;
          m.max_cold_ns = std::max(m.max_cold_ns, ns);
        }
        oldest->key = key;
        if (stage == A) {
          oldest->n = count;
          for (int i = 0; i < count; ++i) oldest->strips[i] = strips[i];
        }
        suffix[stage] = oldest;
        first = stage;
        recorded = true;
        break;
      }
      VkCommandBuffer head = VK_NULL_HANDLE;
      if (first > 0) {
        if (d.ResetCommandBuffer(scratch, 0) != VK_SUCCESS || !record(scratch, false, A, first - 1)) return fail();
        head = scratch;
        ++prefix;
      }
      for (int i = first; i <= D; ++i) {
        Entry* e = suffix[i];
        if (!e) continue;
        e->owner = slot;
        e->stamp = ++clock;
        if (head) tail.extra[tail.count++] = e->cmd;
        else head = e->cmd;
      }
      if (recorded || first > 0) ++partial;
      else ++full;
      return head;
    }
  } hud_split_;
  bool hud_split_from_prop_ = false;  // HUD CACHE row: the last decision came from debug.gta4.xr_hud_split (log edge)

  bool hud_failed_ = false, hud_pending_ = false, hud_has_image_ = false;
  bool hud_dump_want_ = false, hud_dump_rec_ = false;
  // vr-sw-live C2 (quest_hud.h PlanHudCopy): HudLayers' last want of a minimap quad, this copy wrote the quad, copies
  // that left the quad swapchain alone (not wanted).
  int64_t hud_quad_wanted_ms_ = 0;
  bool hud_quad_written_ = false;
  uint32_t hud_quad_idle_ = 0;
  int64_t hud_next_read_ms_ = 0, hud_copy_ms_ = 0, hud_next_log_ms_ = 0;
  int hud_mask_[3] = {-26, -6, 458};  // debug.gta4.vr_hud_mask "dx,dy,r" per mille of the shown rect (r 0 = inscribed)
  int hud_mask_n_ = 0;               // rects of the last mask (log)
  int hud_eye_ = 1;  // the eye image the minimap box is taken from (debug.gta4.vr_hud_eye; 1 = right: the HUD's eye)
  int hud_mode_ = 0, hud_side_pm_ = 200, hud_margin_pm_ = 120, hud_hide_ = 1, hud_log_ = 0, hud_gaze_ = 1, hud_fake_ = 0;
  quest_hud::WristParams hud_wrist_;
  quest_hud::AmmoParams hud_ammo_;
  quest_hud::CarParams hud_car_;
  quest_hud::PxRect hud_box_px_;
  // counters (5 s window and totals)
  uint32_t hud_copies_ = 0, hud_skip_mode_ = 0, hud_skip_stale_ = 0, hud_skip_wait_ = 0, hud_skip_size_ = 0;
  uint32_t hud_skip_inflight_ = 0, hud_after_draw_ = 0;
  uint32_t hud_covers_ = 0, hud_wrist_on_ = 0, hud_wrist_off_ = 0, hud_car_on_ = 0, hud_ammo_on_ = 0, hud_ammo_off_ = 0;
  uint32_t hud_dumps_ = 0, hud_fake_used_ = 0, hud_cover_dump_w_ = 0, hud_cover_dump_h_ = 0;
  uint32_t hud_other_dump_w_ = 0, hud_other_dump_h_ = 0;
  float hud_mask_c_[3] = {0.0f, 0.0f, 0.0f};  // the last mask circle in quad pixels (cx, cy, r; r 0 = inscribed)
  // last placement (log / dump)
  bool hud_wrist_shown_ = false;
  quest_hud::WristResult hud_wrist_last_;
  quest_hud::Pose hud_ammo_last_;
  quest_hud::CarLatch hud_car_latch_;
  Overlay ammo_overlay_;
  std::string hud_ammo_text_;
  uint64_t hud_ammo_gen_ = 0;
  int hud_ammo_colour_ = 0, hud_ammo_size_ = 1;  // VR FONT: AMMO COLOUR / AMMO SIZE row indices (WHITE, 100%)
  int hud_ammo_drawn_colour_ = -1;
  XrCompositionLayerQuad hud_quad_{XR_TYPE_COMPOSITION_LAYER_QUAD}, hud_ammo_quad_{XR_TYPE_COMPOSITION_LAYER_QUAD};
  // ---- VR-HUD2 B ----
  // MINIMAP placement (menu WORLD AND HUD > MINIMAP, debug.gta4.vr_hud_place wins): 0 HEAD = RDR1 VR's default HUD mode
  // (VrSettings.h:162): the radar square on the lazily yaw-following head panel 1.4 m out, 10 deg down (quest_hud.h
  // HeadPanelRadar); 1 HAND = the C7 wrist / beside-the-wheel quads.
  int hud_place_ = 0;
  quest_hud::HeadParams hud_head_;
  quest_hud::HeadFollow hud_head_follow_;
  quest_hud::HeadRadar hud_head_last_;
  uint32_t hud_head_on_ = 0;
  // Coverage alpha (debug.gta4.vr_hud_alpha: 1 default, 0 = the C7 opaque quad): a one-triangle pass over hud_img_
  // (xr_hud_alpha.frag) makes it premultiplied rgb * coverage with alpha = coverage of the radar circle, and the quad goes
  // out with XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT like RDR1's (VrHud.cpp:832, 846, 865): no black square.
  int hud_alpha_ = 1;
  float hud_feather_ = 1.5f;
  bool hud_alpha_built_ = false, hud_alpha_ok_ = false;
  bool hud_alpha_rec_ = false;      // this copy recorded the pass
  bool hud_quad_premul_ = false;    // the image in the quad swapchain is premultiplied (the layer flag follows it)
  uint32_t hud_alpha_passes_ = 0;
  quest_hud::AlphaCircle hud_alpha_circle_;
  VkImageView hud_img_view_ = VK_NULL_HANDLE;
  VkShaderModule hud_alpha_vs_ = VK_NULL_HANDLE, hud_alpha_fs_ = VK_NULL_HANDLE;
  VkPipelineLayout hud_alpha_layout_ = VK_NULL_HANDLE;
  VkPipeline hud_alpha_pipe_ = VK_NULL_HANDLE;

  static int HudParseInts(const char* text, int* out, int n) {
    int count = 0;
    const char* p = text;
    while (count < n && p && *p) {
      char* end = nullptr;
      const long v = std::strtol(p, &end, 10);
      if (end == p) break;
      out[count++] = int(v);
      p = end;
      while (*p == ',' || *p == ' ') ++p;
    }
    return count;
  }

  // ---- VR-HUD3: the minimap gate (xr_cutscene_logic.h MinimapDecide) ----
  // No copy, no box cover, no minimap quad while the pause menu / a loading screen / a cutscene is up or while the
  // radar phase ran but drew no map (quest_hud::g_radar_drawn_ms). debug.gta4.vr_hud_gate 0 = old rule. Private V26/V30
  // probe. No new waits. 1 predicts eligibility, 2 also records.
  // A project-level port still needs frame-keyed HUD metadata.
  struct CxHudGate {
    bool queue=false, pick=false, record=false, output=false, plain=false;
    bool cfg=false, warm=false, wanted=false, source=false, stable=false;
    int64_t pass=0, drawn=0;
    unsigned Refuse() const {
      if (!queue || !pick) return 1;
      if (!record || !output || !plain) return 2;
      if (!cfg || !warm) return 3;
      if (!wanted || !source || !stable) return 4;
      if (pass<0 || drawn<0 || pass>90 || drawn>90) return 5;
      return 0;
    }
    static bool Dep(bool ok, bool chain, uint32_t n, uint32_t count, bool pointers, bool same,
                    uint64_t expected, uint64_t value, bool all) {
      return ok && chain && n==1 && count==1 && pointers && same && expected && value==expected && all;
    }
  };
  struct CxHudCount {
    unsigned flight=0,potential=0,admit=0,recorded=0,submitted=0,quads=0,fail=0;
    unsigned reject[6]={},modes[3]={};
    unsigned show=0,noimg=0,expired=0,pose=0,draw=0,age_max=0;
  } cxhud_;
  unsigned cxhud_mode_=0;
  bool cxhud_stop_=false;
  int64_t cxhud_last_head_=0;
  uint64_t cxhud_not_drawn_=0;
  int hud_gate_ = 1;
  int hud_verdict_shown_ = -1;  // the last layer verdict (transition log)
  uint32_t hud_verdict_n_[quest_cutscene::kVerdicts] = {};  // layer verdicts per 5 s
  uint32_t hud_skip_gate_ = 0;  // copies refused by the gate (5 s)
  uint32_t hud_clean_ = 0;      // copies from the slot's cut-out (5 s)
  quest_theater::GuestFlags hud_flags_;
  int MinimapVerdictNow(int64_t now, int64_t fresh_ms) {
    quest_cutscene::MinimapIn in;
    in.gate = hud_gate_;
    in.pass_age_ms = now - quest_hud::g_radar_ms.load(std::memory_order_relaxed);
    in.drawn_age_ms = now - quest_hud::g_radar_drawn_ms.load(std::memory_order_relaxed);
    in.drawn_seen = quest_hud::g_radar_drawn.load(std::memory_order_relaxed) != 0;
    hud_flags_ = quest_theater::ReadFlags(quest_theater::g_base.load(std::memory_order_acquire));
    in.pause = hud_flags_.pause_visible;
    in.loading = hud_flags_.loading;
    in.cutscene = hud_flags_.cutscene != 0;
    return quest_cutscene::MinimapDecide(in, fresh_ms);
  }

  void HudTick() {
    const int64_t now = quest_hud::SteadyMs();
    if (now < hud_next_read_ms_) return;
    hud_next_read_ms_ = now + 1000;
    char text[PROP_VALUE_MAX] = {};
    hud_gate_ = (__system_property_get("debug.gta4.vr_hud_gate", text) > 0 && text[0] == '0') ? 0 : 1;  // VR-HUD3
    int mode = menu::Setting("hud_mode", 0) == 1 ? 1 : 0;
    if (__system_property_get("debug.gta4.vr_hud", text) > 0 && text[0]) mode = std::atoi(text) == 1 ? 1 : 0;
    if (mode != hud_mode_) {
      QLOG(ANDROID_LOG_WARN, "XR hud: HUD MODE %s", mode ? "RDR1" : "CLASSIC");
      hud_mode_ = mode;
      hud_wrist_shown_ = false;
      hud_car_latch_.Reset();
    }
    hud_log_ = __system_property_get("debug.gta4.vr_hud_log", text) > 0 && text[0] == '1';
    {  // HUD CACHE row (quest_hud.h HudCacheDecide): a non-empty prop wins (old meaning), else the menu row (default ON since
      // -DEF; Setting's fallback before menu::Init = the same ON)
      const int len = __system_property_get("debug.gta4.xr_hud_split", text);
      const int row = menu::Setting("hud_cache", 1);
      const quest_hud::HudCacheState st = quest_hud::HudCacheDecide(text, len, row);
      if (st.on != hud_split_.enabled || st.from_prop != hud_split_from_prop_)
        QLOG(ANDROID_LOG_WARN, "XR hud split: row %s, prop '%s' -> %s (%s)", row == 1 ? "ON" : "OFF", len > 0 ? text : "",
             st.on ? "on" : "off", st.from_prop ? "prop" : "menu row");
      // The same edge as the prop A/B (on/off windows every ~70 s): only `enabled` flips. While off, HudCopy neither
      // reaps nor uses the entries; the 18 entries stay allocated (no new allocation on the next ON: Get allocates only
      // while `entries` is empty) and go with the session (HudDestroy). On the next ON HudCopy first reaps every slot
      // whose submit is done, and Get re-records any entry whose key no longer matches.
      hud_split_.enabled = st.on;
      hud_split_from_prop_ = st.from_prop;
    }
    cxhud_mode_=__system_property_get("debug.gta4.cxhud",text)==1 && (text[0]=='1'||text[0]=='2')
                  ? unsigned(text[0]-'0') : 0u;
    if (!mode) {  // CLASSIC: the game side stays untouched (box zero = it never moves the radar)
      quest_hud::g_mode.store(0, std::memory_order_relaxed);
      HelpTick(0, quest_hud::Box{});  // HUD-HELP 1219: HELP ONLY / panels off
      return;
    }
    int v[4];
    hud_side_pm_ = 200;
    hud_margin_pm_ = 120;
    if (__system_property_get("debug.gta4.vr_hud_box", text) > 0) {
      const int n = HudParseInts(text, v, 2);
      if (n >= 1) hud_side_pm_ = std::clamp(v[0], 80, 400);
      if (n >= 2) hud_margin_pm_ = std::clamp(v[1], 0, 300);
    }
    hud_hide_ = 1;
    if (__system_property_get("debug.gta4.vr_hud_hide", text) > 0 && text[0]) hud_hide_ = std::clamp(std::atoi(text), 0, 2);
    hud_wrist_ = quest_hud::WristParams{};
    if (__system_property_get("debug.gta4.vr_hud_wrist", text) > 0 && HudParseInts(text, v, 3) == 3) {
      hud_wrist_.along = std::clamp(v[0], -300, 300) / 1000.0f;
      hud_wrist_.lift = std::clamp(v[1], -300, 300) / 1000.0f;
      hud_wrist_.size = std::clamp(v[2], 30, 300) / 1000.0f;
    }
    if (__system_property_get("debug.gta4.vr_hud_wrist_tilt", text) > 0 && text[0])
      hud_wrist_.tilt = std::clamp(std::atoi(text), 0, 100) / 100.0f;
    hud_gaze_ = !(__system_property_get("debug.gta4.vr_hud_wrist_gaze", text) > 0 && text[0] == '0');
    hud_fake_ = __system_property_get("debug.gta4.vr_hud_fake", text) > 0 && text[0] == '1';
    hud_eye_ = !(__system_property_get("debug.gta4.vr_hud_eye", text) > 0 && text[0] == '0');
    hud_mask_[0] = -26, hud_mask_[1] = -6, hud_mask_[2] = 458;
    if (__system_property_get("debug.gta4.vr_hud_mask", text) > 0 && HudParseInts(text, v, 3) == 3) {
      hud_mask_[0] = std::clamp(v[0], -300, 300);
      hud_mask_[1] = std::clamp(v[1], -300, 300);
      hud_mask_[2] = std::clamp(v[2], 0, 800);
    }
    // VR-HUD2 B: placement, head panel, coverage alpha
    // HUD-HELP 1219: 0 HUD (head), 1 WRIST + WHEEL (C7), 2 WRIST (the wrist in a vehicle too; quest_hud.h MinimapPlaceOf)
    hud_place_ = quest_hud::MinimapPlaceOf(menu::Setting("hud_place", 0));
    if (__system_property_get("debug.gta4.vr_hud_place", text) > 0 && text[0])
      hud_place_ = quest_hud::MinimapPlaceOf(std::atoi(text));
    hud_head_ = quest_hud::HeadParams{};
    if (__system_property_get("debug.gta4.vr_hud_head", text) > 0) {  // "dist_cm,down_deg,width_deg"
      const int n = HudParseInts(text, v, 3);
      if (n >= 1) hud_head_.dist = std::clamp(v[0], 40, 500) / 100.0f;
      if (n >= 2) hud_head_.down_deg = float(std::clamp(v[1], -30, 45));
      if (n >= 3) hud_head_.width_deg = float(std::clamp(v[2], 10, 120));
    }
    if (__system_property_get("debug.gta4.vr_hud_radarpanel", text) > 0 && HudParseInts(text, v, 3) == 3) {
      for (int i = 0; i < 3; ++i) hud_head_.radar_pm[i] = std::clamp(v[i], 0, 1000);
    }
    {  // HUD-STARS 1220 (quest_hud_stars.h): "on,y_pm,h_pm,w_pm" of the stars row in the radar rectangle
      const int n = __system_property_get("debug.gta4.vr_hud_stars", text) > 0 ? HudParseInts(text, v, 4) : 0;
      quest_hud_stars::StoreParams(quest_hud_stars::ParamsFrom(v, n));
    }
    hud_alpha_ = !(__system_property_get("debug.gta4.vr_hud_alpha", text) > 0 && text[0] == '0');
    hud_feather_ = 1.5f;
    if (__system_property_get("debug.gta4.vr_hud_feather", text) > 0 && text[0])
      hud_feather_ = std::clamp(std::atoi(text), 1, 64) / 10.0f;  // tenths of a pixel
    hud_ammo_ = quest_hud::AmmoParams{};
    if (__system_property_get("debug.gta4.vr_hud_ammo", text) > 0 && HudParseInts(text, v, 4) == 4) {
      hud_ammo_.along = std::clamp(v[0], -300, 300) / 1000.0f;
      hud_ammo_.across = std::clamp(v[1], -300, 300) / 1000.0f;
      hud_ammo_.lift = std::clamp(v[2], -300, 300) / 1000.0f;
      hud_ammo_.width = std::clamp(v[3], 20, 300) / 1000.0f;
    }
    // VR FONT: AMMO COLOUR / AMMO SIZE (live: read here every second; the colour re-rasterizes, the size is the quad's)
    hud_ammo_colour_ = std::clamp(menu::Setting("ammo_colour", 0), 0, int(quest_menu_logic::AmmoColourNames().size()) - 1);
    hud_ammo_size_ = std::clamp(menu::Setting("ammo_size", 1), 0, int(quest_menu_logic::AmmoSizeNames().size()) - 1);
    if (__system_property_get("debug.gta4.vr_hud_ammo_style", text) > 0) {
      const int n = HudParseInts(text, v, 2);
      if (n >= 1) hud_ammo_colour_ = std::clamp(v[0], 0, int(quest_menu_logic::AmmoColourNames().size()) - 1);
      if (n >= 2) hud_ammo_size_ = std::clamp(v[1], 0, int(quest_menu_logic::AmmoSizeNames().size()) - 1);
    }
    hud_car_ = quest_hud::CarParams{};
    if (__system_property_get("debug.gta4.vr_hud_car", text) > 0 && HudParseInts(text, v, 4) == 4) {
      hud_car_.gap = std::clamp(v[0], -300, 300) / 1000.0f;
      hud_car_.lift = std::clamp(v[1], -300, 300) / 1000.0f;
      hud_car_.size = std::clamp(v[2], 50, 400) / 1000.0f;
      hud_car_.back = std::clamp(v[3], -300, 300) / 1000.0f;
    }
    {
      struct stat info;
      hud_dump_want_ = !S().files_dir.empty() && stat((S().files_dir + "/xr_hud_dump_request").c_str(), &info) == 0;
    }
    // The box, once the frame size is known (the ring = the game's eye frame).
    quest_hud::Box box;
    if (ring_width_ && ring_height_) box = quest_hud::CaptureBox(double(ring_width_) / double(ring_height_), hud_side_pm_, hud_eye_ == 1);
    quest_hud::g_box[0].store(box.x0, std::memory_order_relaxed);
    quest_hud::g_box[1].store(box.y0, std::memory_order_relaxed);
    quest_hud::g_box[2].store(box.x1, std::memory_order_relaxed);
    quest_hud::g_box[3].store(box.y1, std::memory_order_relaxed);
    quest_hud::g_radar_margin.store(float(hud_margin_pm_) / 1000.0f, std::memory_order_relaxed);
    quest_hud::g_mode.store(1, std::memory_order_relaxed);
    HelpTick(1, box);  // HUD-HELP 1219: HELP ONLY, the help / subtitle boxes (beside this radar box)
  }

  bool HudCreateImage(uint32_t w, uint32_t h, uint32_t layers, VkImage* image, VkDeviceMemory* memory,
                      VkImageUsageFlags extra = 0) {
    State& s = S();
    Device& d = s.vk;
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_R8G8B8A8_UNORM;  // = the ring images: blits filter the stored (sRGB-encoded) bytes
    info.extent = {w, h, 1};
    info.mipLevels = 1;
    info.arrayLayers = layers;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | extra;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (d.CreateImage(s.device, &info, nullptr, image) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    d.GetImageMemoryRequirements(s.device, *image, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = FindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    return alloc.memoryTypeIndex != UINT32_MAX && d.AllocateMemory(s.device, &alloc, nullptr, memory) == VK_SUCCESS &&
           d.BindImageMemory(s.device, *image, *memory, 0) == VK_SUCCESS;
  }
  bool HudCreateBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkBuffer* buffer, VkDeviceMemory* memory,
                       void** mapped) {
    State& s = S();
    Device& d = s.vk;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    if (d.CreateBuffer(s.device, &info, nullptr, buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    d.GetBufferMemoryRequirements(s.device, *buffer, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = FindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    return alloc.memoryTypeIndex != UINT32_MAX && d.AllocateMemory(s.device, &alloc, nullptr, memory) == VK_SUCCESS &&
           d.BindBufferMemory(s.device, *buffer, *memory, 0) == VK_SUCCESS &&
           d.MapMemory(s.device, *memory, 0, VK_WHOLE_SIZE, 0, mapped) == VK_SUCCESS;
  }
  // A raw copy of w x h px (4 bytes each) between two images, through a small buffer. A CmdCopyImage from a UNORM image
  // into an SRGB swapchain image makes the Quest 3 driver keep a temporary of the whole source image at 16 bytes per
  // pixel in every recorded command buffer: 33.5 MB for the 1440x1488 ring. One help message on screen held 34 of them,
  // 1.1 GB, until the session ended; the minimap's copies held 97 MB more. All users record for the one XR queue, so
  // the first barrier orders each use of the buffer after the last one. No buffer or too large: CmdCopyImage.
  static constexpr VkDeviceSize kRawCopyBytes = 4u << 20;
  VkBuffer raw_buf_ = VK_NULL_HANDLE;
  VkDeviceMemory raw_buf_mem_ = VK_NULL_HANDLE;
  bool raw_buf_failed_ = false;
  bool RawCopyEnsure() {
    if (raw_buf_ || raw_buf_failed_) return raw_buf_ != VK_NULL_HANDLE;
    State& s = S();
    Device& d = s.vk;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = kRawCopyBytes;
    info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (d.CreateBuffer(s.device, &info, nullptr, &raw_buf_) == VK_SUCCESS) {
      VkMemoryRequirements req;
      d.GetBufferMemoryRequirements(s.device, raw_buf_, &req);
      VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
      alloc.allocationSize = req.size;
      alloc.memoryTypeIndex = FindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
      if (alloc.memoryTypeIndex != UINT32_MAX &&
          d.AllocateMemory(s.device, &alloc, nullptr, &raw_buf_mem_) == VK_SUCCESS &&
          d.BindBufferMemory(s.device, raw_buf_, raw_buf_mem_, 0) == VK_SUCCESS)
        return true;
    } else {
      raw_buf_ = VK_NULL_HANDLE;
    }
    RawCopyDestroy();
    raw_buf_failed_ = true;
    QLOG(ANDROID_LOG_ERROR, "XR hud: the raw copy buffer failed; CmdCopyImage is used");
    return false;
  }
  void RawCopyDestroy() {
    State& s = S();
    if (raw_buf_) s.vk.DestroyBuffer(s.device, raw_buf_, nullptr);
    if (raw_buf_mem_) s.vk.FreeMemory(s.device, raw_buf_mem_, nullptr);
    raw_buf_ = VK_NULL_HANDLE;
    raw_buf_mem_ = VK_NULL_HANDLE;
    raw_buf_failed_ = false;
  }
  // src is in TRANSFER_SRC_OPTIMAL, dst in TRANSFER_DST_OPTIMAL.
  void RawCopy(VkCommandBuffer c, VkImage src, uint32_t src_layer, VkOffset3D from, VkImage dst, uint32_t dst_layer,
               VkOffset3D to, uint32_t w, uint32_t h) {
    Device& d = S().vk;
    if (VkDeviceSize(w) * h * 4 > kRawCopyBytes || !RawCopyEnsure()) {
      VkImageCopy region{};
      region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, src_layer, 1};
      region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, dst_layer, 1};
      region.srcOffset = from;
      region.dstOffset = to;
      region.extent = {w, h, 1};
      d.CmdCopyImage(c, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
      return;
    }
    const auto order = [&](VkAccessFlags before, VkAccessFlags after) {
      VkBufferMemoryBarrier b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
      b.srcAccessMask = before, b.dstAccessMask = after;
      b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      b.buffer = raw_buf_;
      b.size = VK_WHOLE_SIZE;
      d.CmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, &b, 0,
                           nullptr);
    };
    VkBufferImageCopy region{};
    region.imageExtent = {w, h, 1};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, src_layer, 1};
    region.imageOffset = from;
    order(VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    d.CmdCopyImageToBuffer(c, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, raw_buf_, 1, &region);
    order(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    region.imageSubresource.baseArrayLayer = dst_layer;
    region.imageOffset = to;
    d.CmdCopyBufferToImage(c, raw_buf_, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  }
  // Lazily: the quad swapchain, the two images, the zero / dump buffers and the command buffer. False = C7 off for the
  // session (logged once).
  bool HudEnsure() {
    if (hud_cmds_[0]) return true;
    if (hud_failed_) return false;
    State& s = S();
    Device& d = s.vk;
    Xr& x = X();
    const auto fail = [&](const char* what) {
      QLOG(ANDROID_LOG_ERROR, "XR hud: %s failed; HUD MODE RDR1 has no minimap quad this session", what);
      hud_failed_ = true;
      return false;
    };
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    info.format = VK_FORMAT_R8G8B8A8_SRGB;  // as the eye swapchain: the UNORM image's bytes are copied as they are
    info.sampleCount = 1;
    info.width = kHudSize;
    info.height = kHudSize;
    info.faceCount = 1;
    info.arraySize = 1;
    info.mipCount = 1;
    if (XR_FAILED(x.CreateSwapchain(session_, &info, &hud_sc_.swapchain))) {
      hud_sc_.swapchain = XR_NULL_HANDLE;
      return fail("quad swapchain");
    }
    uint32_t count = 0;
    x.EnumerateSwapchainImages(hud_sc_.swapchain, 0, &count, nullptr);
    std::vector<XrSwapchainImageVulkan2KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
    x.EnumerateSwapchainImages(hud_sc_.swapchain, count, &count,
                               reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
    for (const auto& image : images) hud_sc_.images.push_back(image.image);
    if (hud_sc_.images.empty()) return fail("quad swapchain images");
    // (VR-HUD2 B: + COLOR_ATTACHMENT for the coverage alpha pass; R8G8B8A8_UNORM attachments are mandatory)
    if (!HudCreateImage(kHudSize, kHudSize, 1, &hud_img_, &hud_img_mem_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
      return fail("minimap image");
    // The cover image (2 layers, one per eye) at the largest box the props allow (side 400 per mille).
    const quest_hud::Box largest = quest_hud::CaptureBox(double(ring_width_) / double(std::max(1u, ring_height_)), 400);
    const quest_hud::PxRect lp = quest_hud::BoxPixels(largest, ring_width_, ring_height_);
    hud_cover_w_ = uint32_t(std::max(8, lp.w));
    hud_cover_h_ = uint32_t(std::max(8, lp.h));
    if (!HudCreateImage(hud_cover_w_, hud_cover_h_, 2, &hud_cover_, &hud_cover_mem_)) return fail("cover image");
    void* zero = nullptr;
    if (!HudCreateBuffer(kHudZeroBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &hud_zero_, &hud_zero_mem_, &zero))
      return fail("zero buffer");
    std::memset(zero, 0, size_t(kHudZeroBytes));
    // dump: [0, 1x) the minimap image, [1x, 2x) the covered box of the shown image (the box eye's layer), [2x, 3x) the raw
    // box of the OTHER eye's ring image (which eye carries the HUD)
    if (!HudCreateBuffer(3 * kHudZeroBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &hud_dump_buf_, &hud_dump_mem_,
                         &hud_dump_mapped_))
      return fail("dump buffer");
    VkCommandBufferAllocateInfo command_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    command_info.commandPool = pool_;
    command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_info.commandBufferCount = uint32_t(kHudCmds);
    if (d.AllocateCommandBuffers(s.device, &command_info, hud_cmds_) != VK_SUCCESS) {
      for (VkCommandBuffer& c : hud_cmds_) c = VK_NULL_HANDLE;
      return fail("command buffers");
    }
    QLOG(ANDROID_LOG_WARN, "XR hud: minimap quad swapchain %ux%u (%u images), cover %ux%u x2, ring %ux%u", kHudSize,
         kHudSize, uint32_t(hud_sc_.images.size()), hud_cover_w_, hud_cover_h_, ring_width_, ring_height_);
    return true;
  }

  // ---- VR-HUD2 B: the coverage alpha pass ----
  // Lazily, after HudEnsure (XR thread): a view of hud_img_, the full-screen triangle (xr_g3.vert) + xr_hud_alpha.frag,
  // dynamic rendering into R8G8B8A8_UNORM, viewport / scissor 512 x 512 fixed, blend colour = dst * SRC_ALPHA,
  // alpha = src (ONE / ZERO). Raw driver functions (G3LoadFunctions: gdpa, past the stereo layer's hooks). A failure
  // logs once and leaves the C7 opaque quad (hud_alpha_ok_ false).
  bool HudAlphaEnsure() {
    if (hud_alpha_built_) return hud_alpha_ok_;
    hud_alpha_built_ = true;
    State& s = S();
    const auto fail = [&](const char* what) {
      QLOG(ANDROID_LOG_ERROR, "XR hud: alpha pass %s failed; the minimap quad stays opaque (C7) this session", what);
      HudAlphaDestroy();
      hud_alpha_built_ = true;
      return false;
    };
    if (!quest_nd::kXrG3SpvValid || !quest_nd::kXrHudAlphaSpvValid || !G3LoadFunctions()) return fail("functions");
    G3Fn& f = G().fn;
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = hud_img_;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = VK_FORMAT_R8G8B8A8_UNORM;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (f.CreateImageView(s.device, &view, nullptr, &hud_img_view_) != VK_SUCCESS) {
      hud_img_view_ = VK_NULL_HANDLE;
      return fail("view");
    }
    const auto module = [&](const uint32_t* code, size_t bytes, VkShaderModule* out) {
      VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
      info.codeSize = bytes;
      info.pCode = code;
      if (f.CreateShaderModule(s.device, &info, nullptr, out) == VK_SUCCESS) return true;
      *out = VK_NULL_HANDLE;
      return false;
    };
    if (!module(quest_nd::kXrG3VsSpv, sizeof(quest_nd::kXrG3VsSpv), &hud_alpha_vs_) ||
        !module(quest_nd::kXrHudAlphaFsSpv, sizeof(quest_nd::kXrHudAlphaFsSpv), &hud_alpha_fs_))
      return fail("shader modules");
    const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4 * sizeof(float)};
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &push;
    if (f.CreatePipelineLayout(s.device, &layout_info, nullptr, &hud_alpha_layout_) != VK_SUCCESS) {
      hud_alpha_layout_ = VK_NULL_HANDLE;
      return fail("pipeline layout");
    }
    VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                 {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = hud_alpha_vs_;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = hud_alpha_fs_;
    stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    const VkViewport viewport{0.0f, 0.0f, float(kHudSize), float(kHudSize), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, {kHudSize, kHudSize}};
    VkPipelineViewportStateCreateInfo viewport_state{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport_state.viewportCount = 1;
    viewport_state.pViewports = &viewport;
    viewport_state.scissorCount = 1;
    viewport_state.pScissors = &scissor;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend_attachment{};
    blend_attachment.blendEnable = VK_TRUE;
    blend_attachment.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;       // rgb = dst.rgb * coverage
    blend_attachment.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend_attachment.colorBlendOp = VK_BLEND_OP_ADD;
    blend_attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;        // a = coverage (the game's alpha is dropped)
    blend_attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    blend_attachment.alphaBlendOp = VK_BLEND_OP_ADD;
    blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                                      VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &blend_attachment;
    const VkFormat color_format = VK_FORMAT_R8G8B8A8_UNORM;
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &color_format;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &rendering;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertex;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport_state;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pColorBlendState = &blend;
    info.layout = hud_alpha_layout_;
    if (f.CreateGraphicsPipelines(s.device, VK_NULL_HANDLE, 1, &info, nullptr, &hud_alpha_pipe_) != VK_SUCCESS) {
      hud_alpha_pipe_ = VK_NULL_HANDLE;
      return fail("pipeline");
    }
    hud_alpha_ok_ = true;
    QLOG(ANDROID_LOG_WARN, "XR hud: alpha pass ready (premultiplied coverage, %ux%u, feather %.1f px)", kHudSize,
         kHudSize, hud_feather_);
    return true;
  }
  // HudCopy, hud_img_ in TRANSFER_DST after the blit + corner zeroing: draw the coverage, end in TRANSFER_SRC.
  void HudAlphaRecord(VkCommandBuffer c, const quest_hud::AlphaCircle& circle) {
    Device& d = S().vk;
    G3Fn& f = G().fn;
    VkImageMemoryBarrier to_att = ImageBarrier(hud_img_, VK_ACCESS_TRANSFER_WRITE_BIT,
                                               VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    d.CmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr,
                         0, nullptr, 1, &to_att);
    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    attachment.imageView = hud_img_view_;
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea = {{0, 0}, {kHudSize, kHudSize}};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &attachment;
    f.CmdBeginRendering(c, &rendering);
    f.CmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, hud_alpha_pipe_);
    const float push[4] = {circle.cx, circle.cy, circle.r, circle.feather};
    f.CmdPushConstants(c, hud_alpha_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), push);
    f.CmdDraw(c, 3, 1, 0, 0);
    f.CmdEndRendering(c);
    VkImageMemoryBarrier to_src = ImageBarrier(hud_img_, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                               VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    d.CmdPipelineBarrier(c, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                         0, nullptr, 1, &to_src);
  }
  // Session end (device idle) / a failed build.
  void HudAlphaDestroy() {
    if (G().fn_loaded && G().fn_ok) {
      State& s = S();
      G3Fn& f = G().fn;
      if (hud_alpha_pipe_) f.DestroyPipeline(s.device, hud_alpha_pipe_, nullptr);
      if (hud_alpha_layout_) f.DestroyPipelineLayout(s.device, hud_alpha_layout_, nullptr);
      if (hud_alpha_vs_) f.DestroyShaderModule(s.device, hud_alpha_vs_, nullptr);
      if (hud_alpha_fs_) f.DestroyShaderModule(s.device, hud_alpha_fs_, nullptr);
      if (hud_img_view_) f.DestroyImageView(s.device, hud_img_view_, nullptr);
    }
    hud_alpha_pipe_ = VK_NULL_HANDLE;
    hud_alpha_layout_ = VK_NULL_HANDLE;
    hud_alpha_vs_ = hud_alpha_fs_ = VK_NULL_HANDLE;
    hud_img_view_ = VK_NULL_HANDLE;
    hud_alpha_built_ = hud_alpha_ok_ = false;
  }

  // SubmitCopy (XR thread), after the eye copy (and a6) are in `commands`: the minimap copy + the box cover, or nothing.
  // `record` = this copy's latch record (xr2_cur_; -1 = the fence_ path): the copy records into its own command buffer
  // hud_cmds_[HudCmdSlot(record)] (with AppSW the latch is the default and the old "inflight" skip dropped EVERY copy -
  // "copies 0 ... inflight 161-176" on the headset, raw radar in the right eye). `dl_inflight` = a D1 in-flight pick
  // (debug path): no HUD copy.
  // `draw` = this XR-2 write is the XR2D draw (A3, the DEFAULT: conv 2, bit-exact against the copy by its calibration).
  // It ends as RecordCopy does (xr2d_logic.h Xr2dBarriersAfter: ring L / R back in TRANSFER_SRC, the target in
  // COLOR_ATTACHMENT_OPTIMAL, both layers), so the HUD copy runs after it unchanged (excluding it left no minimap on
  // the headset: every copy was skipped).
  VkCommandBuffer HudCopy(VkImage source, VkImage source_right, VkImage target, bool check, bool draw, int record,
                          bool dl_inflight, bool capture, const Slot& ring_slot, HudTail& tail) {
    if (hud_split_.enabled && !hud_split_.entries.empty()) {
      // A lower numbered free record can be selected repeatedly. Retire every record
      // the stock XR-2 poll already reaped, even if its index has not been reissued.
      hud_split_.Reap(quest_hud::HudCmdSlot(record, kHudCmds - 1));
      if (!copy_pending_) hud_split_.Reap(0);
      for (int r = 0; r < xr2_ring_.Size(); ++r)
        if (!xr2_ring_.At(r).pending) hud_split_.Reap(1 + r);
    }
    if (!quest_hud::On()) return VK_NULL_HANDLE;
    if (TheaterOn()) {  // VR-HUD2 A: no radar capture / box cover over the pause menu / loading screen
      ++theater_hud_skips_;
      return VK_NULL_HANDLE;
    }
    if (draw) ++hud_after_draw_;
    const bool usable =
        !hud_failed_ && g3_mode_ == 0 && ring_width_ == swapchain_width_ && ring_height_ == swapchain_height_;
    const int64_t now = quest_hud::SteadyMs();
    switch (quest_hud::HudCopyGate(usable, dl_inflight, record, kHudCmds - 1,
                                   now - quest_hud::g_radar_ms.load(std::memory_order_relaxed))) {
      case quest_hud::kHudGateMode:
        ++hud_skip_mode_;
        return VK_NULL_HANDLE;
      case quest_hud::kHudGateInflight:
        ++hud_skip_inflight_;
        return VK_NULL_HANDLE;
      case quest_hud::kHudGateStale:  // no radar pass moved into the box
        ++hud_skip_stale_;
        return VK_NULL_HANDLE;
      default:
        break;
    }
    // VR-HUD3: the game did not draw its radar (cutscene / pause / loading / radar off): the box holds the scene - no
    // copy, no cover (the cover would also stretch rows over the right eye's box).
    if (MinimapVerdictNow(now, quest_cutscene::kFreshMs) != quest_cutscene::kShow) {
      ++hud_skip_gate_;
      return VK_NULL_HANDLE;
    }
    const int slot = quest_hud::HudCmdSlot(record, kHudCmds - 1);
    const quest_hud::Box box{quest_hud::g_box[0].load(std::memory_order_relaxed),
                             quest_hud::g_box[1].load(std::memory_order_relaxed),
                             quest_hud::g_box[2].load(std::memory_order_relaxed),
                             quest_hud::g_box[3].load(std::memory_order_relaxed)};
    const quest_hud::PxRect px = quest_hud::BoxPixels(box, ring_width_, ring_height_);
    if (px.w <= 0 || px.h <= 0) {
      ++hud_skip_size_;
      return VK_NULL_HANDLE;
    }
    hud_box_px_ = px;
    if (!HudEnsure()) return VK_NULL_HANDLE;
    State& s = S();
    Device& d = s.vk;
    Xr& x = X();
    // vr-sw-live C2 (quest_hud.h PlanHudCopy): the quad swapchain only while its layer is wanted; a quad image that is
    // not free skips the quad write only (the cover below still runs, the quad keeps its last minimap).
    const auto cxq=CxTime::now();
    const bool quad_wanted = quest_hud::QuadWriteWanted(now, hud_quad_wanted_ms_);
    if (quad_wanted) {
      if (!hud_sc_.acquired) {
        XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        if (XR_FAILED(x.AcquireSwapchainImage(hud_sc_.swapchain, &acquire, &hud_sc_.index))) {
          ++hud_skip_wait_;
        } else {
          hud_sc_.acquired = true;
          hud_sc_.waited = false;
        }
      }
      if (hud_sc_.acquired && !hud_sc_.waited) {
        XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait.timeout = 0;  // poll: never blocks the copy (not ready = this frame keeps the last minimap)
        if (x.WaitSwapchainImage(hud_sc_.swapchain, &wait) == XR_SUCCESS) hud_sc_.waited = true;
        else ++hud_skip_wait_;
      }
    } else {
      ++hud_quad_idle_;
    }
    cx_wait=CxNs(CxTime::now(),cxq);
    const quest_hud::HudCopyPlan plan = quest_hud::PlanHudCopy(quad_wanted, hud_sc_.acquired && hud_sc_.waited);
    hud_quad_written_ = plan.write_quad;
    // The radar ring's circle (from the shown radar rect in quad pixels; debug.gta4.vr_hud_mask), else the inscribed one.
    quest_hud::PxRect strips[256];
    int n = 0;
    {
      const float k = float(kHudSize) / float(px.w), kh = float(kHudSize) / float(px.h);
      const float sx0 = (quest_hud::g_radar_shown[0].load(std::memory_order_relaxed) * float(ring_width_) - px.x) * k;
      const float sy0 = (quest_hud::g_radar_shown[1].load(std::memory_order_relaxed) * float(ring_height_) - px.y) * kh;
      const float sx1 = (quest_hud::g_radar_shown[2].load(std::memory_order_relaxed) * float(ring_width_) - px.x) * k;
      const float sy1 = (quest_hud::g_radar_shown[3].load(std::memory_order_relaxed) * float(ring_height_) - px.y) * kh;
      float cx = 0.0f, cy = 0.0f, r = 0.0f;
      if (quest_hud::MaskCircle(sx0, sy0, sx1, sy1, hud_mask_[0], hud_mask_[1], hud_mask_[2], &cx, &cy, &r))
        n = quest_hud::CircleMaskRects(int32_t(kHudSize), cx, cy, r, 4, strips, 256);
      else
        n = quest_hud::CircleCornerStrips(int32_t(kHudSize), 16, strips, 64);
      hud_mask_c_[0] = cx, hud_mask_c_[1] = cy, hud_mask_c_[2] = r;
      hud_mask_n_ = n;
    }
    const bool cover_fits = uint32_t(px.w) <= hud_cover_w_ && uint32_t(px.h) <= hud_cover_h_;
    const quest_hud::PxRect strip = quest_hud::CoverStrip(px, 16);
    // The box is out of the eye picture already (quest_hud_clean.h): its source is the slot's cut-out, nothing to cover.
    const quest_hud_clean::Rect& cut_box = ring_slot.hud_frame.box[quest_hud_clean::kRadar];
    const VkImage cut =
        hud_eye_ == 1 && ring_slot.hud_frame.Has(quest_hud_clean::kRadar) ? ring_slot.hud : VK_NULL_HANDLE;
    if (cut && !(cut_box == quest_hud_clean::Rect{px.x, px.y, px.w, px.h})) {  // the box has just changed
      hud_quad_written_ = false;
      return VK_NULL_HANDLE;
    }
    const quest_hud_clean::Rect cut_at = quest_hud_clean::AtlasRect(quest_hud_clean::kRadar, cut_box);
    if (cut) ++hud_clean_;
    const int hide = check || cut ? 0 : hud_hide_ == 1 && (!cover_fits || strip.w <= 0) ? 2 : hud_hide_;
    hud_dump_rec_ = hud_dump_want_ && hud_dump_mapped_;
    hud_alpha_rec_ = hud_alpha_ && HudAlphaEnsure();
    if (hud_alpha_rec_)
      hud_alpha_circle_ = quest_hud::HudAlphaCircle(hud_mask_c_, int32_t(kHudSize), hud_feather_);

    if (hide != 0) hud_cover_dump_w_ = hud_cover_dump_h_ = 0;
    const auto record_hud = [&](VkCommandBuffer c, bool reusable, int lo, int hi) {
      VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
      if (!reusable) begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
      if (d.BeginCommandBuffer(c, &begin) != VK_SUCCESS) return false;
      const auto barrier = [&](const VkImageMemoryBarrier& b, VkPipelineStageFlags from, VkPipelineStageFlags to) {
        d.CmdPipelineBarrier(c, from, to, 0, 0, nullptr, 0, nullptr, 1, &b);
      };
      constexpr VkPipelineStageFlags kT = VK_PIPELINE_STAGE_TRANSFER_BIT;
      if (lo == HudSplit::A) {
        // 1. the box of the left eye -> the minimap image (scaled, LINEAR). Source stage TRANSFER: with the latch the
        // previous copy's HUD commands may still read hud_img_ / hud_cover_ (one XR queue: this barrier's first scope
        // holds every earlier submit's transfers, so the write waits them - write-after-read on the shared images).
        barrier(ImageBarrier(hud_img_, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL),
                kT, kT);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        const int32_t from_x = cut ? cut_at.x : px.x, from_y = cut ? cut_at.y : px.y;
        blit.srcOffsets[0] = {from_x, from_y, 0};
        blit.srcOffsets[1] = {from_x + px.w, from_y + px.h, 1};
        blit.dstOffsets[0] = {0, 0, 0};
        blit.dstOffsets[1] = {int32_t(kHudSize), int32_t(kHudSize), 1};
        // (no distinct right image: source_right == source)
        const VkImage box_src = cut ? cut : hud_eye_ == 1 ? source_right : source;
        d.CmdBlitImage(c, box_src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, hud_img_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                       &blit, VK_FILTER_LINEAR);
        // 2. black corners outside the round map (the world behind the radar's square box)
        barrier(ImageBarrier(hud_img_, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL),
                kT, kT);
        VkBufferImageCopy regions[256];
        for (int i = 0; i < n; ++i) {
          regions[i] = VkBufferImageCopy{};
          regions[i].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
          regions[i].imageOffset = {strips[i].x, strips[i].y, 0};
          regions[i].imageExtent = {uint32_t(strips[i].w), uint32_t(strips[i].h), 1};
        }
        if (n > 0)
          { const auto start_t=CxTime::now(); d.CmdCopyBufferToImage(c, hud_zero_, hud_img_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, uint32_t(n), regions); cx_mask=CxNs(CxTime::now(),start_t); }
        // 2b. VR-HUD2 B: the coverage alpha pass (premultiplied; leaves hud_img_ in TRANSFER_SRC as the barrier below)
        if (hud_alpha_rec_) {
          { const auto start_t=CxTime::now(); HudAlphaRecord(c, hud_alpha_circle_); cx_alpha=CxNs(CxTime::now(),start_t); }
        } else {
          barrier(ImageBarrier(hud_img_, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL),
                  kT, kT);
        }
        // 3. (dump request) read the minimap image back
        if (hud_dump_rec_) {
          VkBufferImageCopy readback{};
          readback.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
          readback.imageExtent = {kHudSize, kHudSize, 1};
          d.CmdCopyImageToBuffer(c, hud_img_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, hud_dump_buf_, 1, &readback);
          hud_other_dump_w_ = uint32_t(std::min<int32_t>(px.w, int32_t(kHudSize)));
          hud_other_dump_h_ = uint32_t(std::min<int32_t>(px.h, int32_t(kHudSize)));
          VkBufferImageCopy other{};
          other.bufferOffset = 2 * kHudZeroBytes;
          other.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
          other.imageOffset = {px.x, px.y, 0};
          other.imageExtent = {hud_other_dump_w_, hud_other_dump_h_, 1};
          d.CmdCopyImageToBuffer(c, hud_eye_ == 1 ? source : source_right, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 hud_dump_buf_, 1, &other);
        }
      }
      // 4. -> the quad swapchain image (raw bytes), only when PlanHudCopy says so
      if (lo <= HudSplit::B && HudSplit::B <= hi && plan.write_quad) {
        const VkImage quad = hud_sc_.images[hud_sc_.index];
        barrier(ImageBarrier(quad, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL),
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, kT);
        RawCopy(c, hud_img_, 0, {0, 0, 0}, quad, 0, {0, 0, 0}, kHudSize, kHudSize);
        barrier(ImageBarrier(quad, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),
                kT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
      }
      // 5. cover the box in both eye layers of the shown image (never on an xr_check copy: it compares the target)
      if (lo <= HudSplit::C && HudSplit::C <= hi && hide == 1) {
        barrier(ImageBarrier(hud_cover_, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2),
                kT, kT);  // (TRANSFER: the previous copy's cover may still read it, see 1.)
        for (uint32_t eye = 0; eye < 2; ++eye) {
          VkImageBlit b{};
          b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
          b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, eye, 1};
          b.srcOffsets[0] = {strip.x, strip.y, 0};
          b.srcOffsets[1] = {strip.x + strip.w, strip.y + strip.h, 1};
          b.dstOffsets[0] = {0, 0, 0};
          b.dstOffsets[1] = {px.w, px.h, 1};
          d.CmdBlitImage(c, eye == 0 ? source : source_right, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, hud_cover_,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_LINEAR);
        }
        barrier(ImageBarrier(hud_cover_, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 2),
                kT, kT);
      }
      if (hi == HudSplit::D && hide != 0) {
        barrier(ImageBarrier(target, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                             VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2),
                kT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kT);
        for (uint32_t eye = 0; eye < 2; ++eye) {
          if (hide == 1) {
            RawCopy(c, hud_cover_, eye, {0, 0, 0}, target, eye, {px.x, px.y, 0}, uint32_t(px.w), uint32_t(px.h));
          } else {  // black, in tiles the zero buffer covers
            for (int32_t ty = 0; ty < px.h; ty += int32_t(kHudSize))
              for (int32_t tx = 0; tx < px.w; tx += int32_t(kHudSize)) {
                VkBufferImageCopy tile{};
                tile.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, eye, 1};
                tile.imageOffset = {px.x + tx, px.y + ty, 0};
                tile.imageExtent = {uint32_t(std::min<int32_t>(int32_t(kHudSize), px.w - tx)),
                                    uint32_t(std::min<int32_t>(int32_t(kHudSize), px.h - ty)), 1};
                d.CmdCopyBufferToImage(c, hud_zero_, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &tile);
              }
          }
        }
        VkImageLayout target_now = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        VkAccessFlags target_access = VK_ACCESS_TRANSFER_WRITE_BIT;
        if (hud_dump_rec_) {  // the dump: the shown image (layer 0) around the box after the cover, 32 rows above it
          barrier(ImageBarrier(target, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 2),
                  kT, kT);
          target_now = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
          target_access = VK_ACCESS_TRANSFER_READ_BIT;
          const int32_t y0 = std::max(0, px.y - 32);
          hud_cover_dump_w_ = uint32_t(std::min<int32_t>(px.w, int32_t(kHudSize)));
          hud_cover_dump_h_ = uint32_t(std::min<int32_t>(px.y + px.h - y0, int32_t(kHudSize)));
          VkBufferImageCopy shown{};
          shown.bufferOffset = kHudZeroBytes;
          shown.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, uint32_t(hud_eye_), 1};
          shown.imageOffset = {px.x, y0, 0};
          shown.imageExtent = {hud_cover_dump_w_, hud_cover_dump_h_, 1};
          d.CmdCopyImageToBuffer(c, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, hud_dump_buf_, 1, &shown);
        }
        barrier(ImageBarrier(target, target_access, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT, target_now,
                             VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 2),
                kT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
      }
      { const auto start_t=CxTime::now(); const VkResult result = d.EndCommandBuffer(c); cx_end+=CxNs(CxTime::now(),start_t); return result == VK_SUCCESS; }
    };
    VkCommandBuffer c = VK_NULL_HANDLE;
    if (hud_split_.enabled) {
      if (!check && !capture && !hud_dump_want_ && (hide == 1 || cut)) {
        const auto& a = hud_alpha_circle_;
        const HudSplit::Key key{pool_, ring_generation_, swapchain_generation_, ring_width_, ring_height_,
                                source, source_right, target, plan.write_quad ? hud_sc_.images[hud_sc_.index] : VK_NULL_HANDLE,
                                hud_img_, hud_cover_, hud_zero_, hud_img_view_, hud_alpha_pipe_, hud_alpha_layout_,
                                px, strip, hud_eye_, hud_alpha_rec_, {a.cx, a.cy, a.r, a.feather}, cut};
        c = hud_split_.Get(d, s.device, slot, key, n, strips, swapchain_images_.size() > 3, hud_cmds_[slot], tail, record_hud);
      }
      if (!c) ++hud_split_.bypass;
    }
    if (!c) {
      c = hud_cmds_[slot];  // never a cache entry, never pending after this slot's reap
      if (d.ResetCommandBuffer(c, 0) != VK_SUCCESS || !record_hud(c, false, HudSplit::A, HudSplit::D)) {
        hud_quad_written_ = hud_dump_rec_ = false;
        return VK_NULL_HANDLE;
      }
    }
    if (hide != 0) ++hud_covers_;
    hud_pending_ = true;
    return c;
  }

  // SubmitCopy, after its submit and the main release: the quad image back to the runtime (also after a failed submit,
  // as a6), and the dump of a recorded readback (bounded wait on this submit's fence: a debug request only).
  // vr-sw-live C2: SubmitCopy calls this right before the colour release (the quad goes back first); HudAfterSubmit
  // repeats it (no-op once released). Only a quad image this copy wrote is released (an untouched or not-free one
  // stays acquired for the next wanted copy, as before).
  void HudReleaseQuad() {
    if (!hud_pending_ || !hud_quad_written_ || !hud_sc_.acquired || !hud_sc_.waited) return;
    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    X().ReleaseSwapchainImage(hud_sc_.swapchain, &release);
    hud_sc_.acquired = hud_sc_.waited = false;
  }
  void HudAfterSubmit(bool submitted, VkFence fence) {
    if (!hud_pending_) return;
    HudReleaseQuad();
    hud_pending_ = false;
    if (submitted && hud_quad_written_) {
      hud_copy_ms_ = quest_hud::SteadyMs();
      hud_has_image_ = true;
      hud_quad_premul_ = hud_alpha_rec_;  // VR-HUD2 B: the layer flag follows what the quad image holds
      if (hud_alpha_rec_) ++hud_alpha_passes_;
    }
    if (submitted) ++hud_copies_;
    hud_quad_written_ = false;
    if (hud_dump_rec_) {
      hud_dump_rec_ = false;
      Device& d = S().vk;
      if (submitted && d.WaitForFences(S().device, 1, &fence, VK_TRUE, 200000000ull) == VK_SUCCESS) HudWriteDump();
    }
  }

  void HudWritePpm(const std::string& path, const uint32_t* rgba, uint32_t w, uint32_t h) {
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) return;
    std::fprintf(file, "P6\n%u %u\n255\n", w, h);
    std::vector<uint8_t> row(size_t(w) * 3);
    for (uint32_t y = 0; y < h; ++y) {
      const auto* src = reinterpret_cast<const uint8_t*>(rgba + size_t(y) * w);
      for (uint32_t x = 0; x < w; ++x) {
        row[x * 3 + 0] = src[x * 4 + 0];
        row[x * 3 + 1] = src[x * 4 + 1];
        row[x * 3 + 2] = src[x * 4 + 2];
      }
      std::fwrite(row.data(), 1, row.size(), file);
    }
    std::fclose(file);
  }
  void HudWriteDump() {
    State& s = S();
    const std::string n = std::to_string(hud_dumps_++);
    HudWritePpm(s.files_dir + "/xr_hud_radar_" + n + ".ppm", static_cast<const uint32_t*>(hud_dump_mapped_), kHudSize,
                kHudSize);
    {  // VR-HUD2 B: the quad image's alpha (coverage) as a PGM: 0 = transparent, 255 = opaque
      FILE* file = std::fopen((s.files_dir + "/xr_hud_alpha_" + n + ".pgm").c_str(), "wb");
      if (file) {
        std::fprintf(file, "P5\n%u %u\n255\n", kHudSize, kHudSize);
        const auto* src = static_cast<const uint8_t*>(hud_dump_mapped_);
        std::vector<uint8_t> row(kHudSize);
        for (uint32_t y = 0; y < kHudSize; ++y) {
          for (uint32_t x = 0; x < kHudSize; ++x) row[x] = src[(size_t(y) * kHudSize + x) * 4 + 3];
          std::fwrite(row.data(), 1, row.size(), file);
        }
        std::fclose(file);
      }
    }
    if (hud_cover_dump_w_ && hud_cover_dump_h_)  // the covered corner of the shown image (left eye layer)
      HudWritePpm(s.files_dir + "/xr_hud_cover_" + n + ".ppm",
                  reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(hud_dump_mapped_) + kHudZeroBytes),
                  hud_cover_dump_w_, hud_cover_dump_h_);
    if (hud_other_dump_w_ && hud_other_dump_h_)  // the raw box of the other eye's ring image
      HudWritePpm(s.files_dir + "/xr_hud_other_" + n + ".ppm",
                  reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(hud_dump_mapped_) + 2 * kHudZeroBytes),
                  hud_other_dump_w_, hud_other_dump_h_);
    if (!hud_ammo_text_.empty()) {  // VR FONT: the ammo canvas over grey (premultiplied, as the compositor blends it)
      const menu::Pixels p = menu::Rasterize(quest_menu_logic::EncodeAmmo(hud_ammo_text_, hud_ammo_colour_), 256, 64);
      if (p.width && p.height) {
        quest_menu_logic::Image img;
        img.width = p.width, img.height = p.height, img.rgba = p.rgba;
        FILE* file = std::fopen((s.files_dir + "/xr_hud_ammo_" + n + ".ppm").c_str(), "wb");
        if (file) {
          const std::string ppm = quest_menu_logic::Ppm(img, 0x505050u);
          std::fwrite(ppm.data(), 1, ppm.size(), file);
          std::fclose(file);
        }
      }
    }
    FILE* file = std::fopen((s.files_dir + "/xr_hud_" + n + ".txt").c_str(), "w");
    if (file) {
      std::fprintf(file, "%s\n", HudLine().c_str());
      std::fclose(file);
    }
    std::remove((s.files_dir + "/xr_hud_dump_request").c_str());
    hud_dump_want_ = false;
    QLOG(ANDROID_LOG_WARN, "XR hud dump %s written (xr_hud_radar_%s.ppm, xr_hud_alpha_%s.pgm, xr_hud_%s.txt)", n.c_str(),
         n.c_str(), n.c_str(), n.c_str());
  }

  static void HudQuad(XrCompositionLayerQuad& q, XrSpace space, XrSwapchain sc, int32_t w, int32_t h,
                      const quest_hud::Pose& pose, float width, bool alpha) {
    q = XrCompositionLayerQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    q.layerFlags = alpha ? XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT : 0;
    q.space = space;
    q.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    q.subImage.swapchain = sc;
    q.subImage.imageRect.extent = {w, h};
    q.pose.orientation = {pose.q.x, pose.q.y, pose.q.z, pose.q.w};
    q.pose.position = {pose.p.x, pose.p.y, pose.p.z};
    q.size = {width, width * float(h) / float(std::max(1, w))};
  }

  // Frame, after the projection layer (before the menu / FPS panels): the minimap and ammo quads of this frame.
  void HudLayers(const XrFrameState& fs, const XrCompositionLayerBaseHeader** layers, uint32_t& count,
                 uint32_t capacity) {
    if (!quest_hud::On() || !fs.shouldRender || menu::Visible()) {
      hud_wrist_shown_ = false;
      return;
    }
    const XrTime t = fs.predictedDisplayTime;
    XrSpaceLocation view{XR_TYPE_SPACE_LOCATION};
    constexpr XrSpaceLocationFlags kNeed = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
    if (XR_FAILED(X().LocateSpace(view_, local_, t, &view)) || (view.locationFlags & kNeed) != kNeed) return;
    const quest_hud::V3 eye{view.pose.position.x, view.pose.position.y, view.pose.position.z};
    const quest_hud::Q head_q{view.pose.orientation.x, view.pose.orientation.y, view.pose.orientation.z,
                              view.pose.orientation.w};
    const quest_hud::V3 fwd = quest_hud::Rot(head_q, {0.0f, 0.0f, -1.0f});
    const int64_t now = quest_hud::SteadyMs();
    const quest_hud::CarState car = quest_hud::ReadCar();
    const bool in_car = car.vehicle != 0 && now - car.ms < 500;
    const auto grip = [&](int hand) {
      quest_hud::Pose p;
      float pos[3], ori[4];
      if (touch_.LocateHand(hand, local_, t, pos, ori)) {
        p.p = {pos[0], pos[1], pos[2]};
        p.q = {ori[0], ori[1], ori[2], ori[3]};
        if (!calib_[hand].zero()) {  // the labels stay on the calibrated hand
          const auto c = quest_weapon_calib::Apply({{pos[0], pos[1], pos[2]}, {ori[0], ori[1], ori[2], ori[3]}}, calib_[hand]);
          p.p = {c.p.x, c.p.y, c.p.z};
          p.q = {c.q.x, c.q.y, c.q.z, c.q.w};
        }
        p.valid = true;
      } else if (hud_fake_) {  // unattended check only (debug.gta4.vr_hud_fake 1): controllers untracked on the table
        p = quest_hud::FakeGrip(hand, eye, fwd);
        ++hud_fake_used_;
      }
      return p;
    };
    // ---- minimap ----
    // VR-HUD3: the minimap only while the game itself draws its radar (MinimapDecide; old rule: radar pass < 300 ms).
    const int verdict = MinimapVerdictNow(now, 300);
    {
      ++hud_verdict_n_[verdict];
      if (verdict != hud_verdict_shown_) {
        QLOG(ANDROID_LOG_WARN,
             "XR hud: minimap %s (%s) gate %d | pass age %lld drawn age %lld drawn %llu not_drawn %llu blips %llu | "
             "pause vis %d tr %u loading %d cutscene %u prep %u",
             verdict == quest_cutscene::kShow ? "SHOWN" : "HIDDEN", quest_cutscene::VerdictName(verdict), hud_gate_,
             (long long)(now - quest_hud::g_radar_ms.load(std::memory_order_relaxed)),
             (long long)(now - quest_hud::g_radar_drawn_ms.load(std::memory_order_relaxed)),
             (unsigned long long)quest_hud::g_radar_drawn.load(), (unsigned long long)quest_hud::g_radar_not_drawn.load(),
             (unsigned long long)quest_hud::g_radar_blips_only.load(), int(hud_flags_.pause_visible),
             hud_flags_.transition, int(hud_flags_.loading), hud_flags_.cutscene, hud_flags_.cutscene_prep);
        hud_verdict_shown_ = verdict;
      }
    }
    const bool radar_live = verdict == quest_cutscene::kShow;
    const bool radar_fresh = hud_has_image_ && now - hud_copy_ms_ < 300 && radar_live;
    if (radar_live && hud_place_==0) {
      ++cxhud_.show;
      if (count>=capacity) ++cxhud_.pose;
    }
    // vr-sw-live C2: the show decision runs whatever the quad holds (it is what makes HudCopy write the quad:
    // hud_quad_wanted_ms_); the layer goes out only with a fresh quad, as before.
    if (radar_live && count < capacity && hud_place_ == 0) {
      // VR-HUD2 B: RDR1 HEAD (the default): the radar square of the lazily following head panel, on foot and in a vehicle
      hud_wrist_shown_ = false;
      hud_car_latch_.Reset();
      const float yaw = hud_head_follow_.Step(quest_hud::HeadYaw(head_q), now);
      const float aspect = swapchain_width_ ? float(swapchain_height_) / float(swapchain_width_) : 1.0f;
      hud_head_last_ = quest_hud::HeadPanelRadar(eye, yaw, hud_head_, aspect);
      if (hud_head_last_.pose.valid) {
        cxhud_last_head_=now;
        cxhud_not_drawn_=quest_hud::g_radar_not_drawn.load(std::memory_order_relaxed);
        if (!hud_has_image_) ++cxhud_.noimg;
        else if (!radar_fresh) ++cxhud_.expired;
        else {
          ++cxhud_.draw;
          const unsigned age=unsigned(now-hud_copy_ms_);
          if (age>cxhud_.age_max) cxhud_.age_max=age;
        }
        hud_quad_wanted_ms_ = now;
        if (radar_fresh) {
          HudQuad(hud_quad_, local_, hud_sc_.swapchain, int32_t(kHudSize), int32_t(kHudSize), hud_head_last_.pose,
                  hud_head_last_.size, hud_quad_premul_);
          layers[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&hud_quad_);
          ++hud_head_on_;
        }
      } else ++cxhud_.pose;
    } else if (radar_live && count < capacity) {
      hud_head_follow_.Reset();
      if (quest_hud::MinimapBesideWheel(hud_place_, in_car)) {  // HUD-HELP 1219: WRIST keeps the wrist in a vehicle
        hud_wrist_shown_ = false;
        quest_hud::Pose want;
        int src = 0;
        if (car.wheel.valid && now - car.wheel_ms < 1000) {
          want = quest_hud::CarQuadFromWheel(car.wheel, eye, hud_car_);
          src = 2;
        }
        if (!want.valid && car.axes_valid) {
          want = quest_hud::CarQuadFromSeat(eye, car.fwd, car.up);
          src = 1;
        }
        if (hud_car_latch_.Step(want, src, car.vehicle)) {
          hud_quad_wanted_ms_ = now;
          if (radar_fresh) {
            HudQuad(hud_quad_, local_, hud_sc_.swapchain, int32_t(kHudSize), int32_t(kHudSize), hud_car_latch_.pose,
                    std::clamp(hud_car_.size, 0.05f, 0.40f), hud_quad_premul_);
            layers[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&hud_quad_);
            ++hud_car_on_;
          }
        }
      } else {
        hud_car_latch_.Reset();
        hud_wrist_last_ = quest_hud::WristQuad(grip(0), eye, fwd, hud_wrist_);
        hud_wrist_shown_ = !hud_gaze_ ? hud_wrist_last_.pose.valid
                                      : quest_hud::StepReveal(hud_wrist_shown_, hud_wrist_last_.score);
        if (hud_wrist_shown_ && hud_wrist_last_.pose.valid) {
          hud_quad_wanted_ms_ = now;
          if (radar_fresh) {
            HudQuad(hud_quad_, local_, hud_sc_.swapchain, int32_t(kHudSize), int32_t(kHudSize), hud_wrist_last_.pose,
                    hud_wrist_last_.size, hud_quad_premul_);
            layers[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&hud_quad_);
            ++hud_wrist_on_;
          } else {
            ++hud_wrist_off_;
          }
        } else {
          ++hud_wrist_off_;
        }
      }
    } else {
      hud_wrist_shown_ = false;
    }
    // ---- ammo on the gun (on foot) ----
    const int weapon = quest_hud::g_weapon.load(std::memory_order_relaxed);
    const int ammo_hand = quest_hud::AmmoHand(quest_hud::g_ammo_hold.load(std::memory_order_acquire), weapon);
    const bool ammo_fresh = ammo_hand >= 0 && now - quest_hud::g_ammo_ms.load(std::memory_order_relaxed) < 250;
    const std::string text =
        ammo_fresh && !in_car && hud_flags_.cutscene == 0 ? quest_hud::AmmoText(  // VR-HUD3: none in cutscenes
                                                     weapon, quest_hud::g_clip.load(std::memory_order_relaxed),
                                                     quest_hud::g_total.load(std::memory_order_relaxed))
                              : std::string();
    hud_ammo_last_ = {};
    if (!text.empty() && count < capacity) {
      if (text != hud_ammo_text_ || hud_ammo_colour_ != hud_ammo_drawn_colour_) {  // VR FONT: a colour change redraws
        hud_ammo_text_ = text;
        hud_ammo_drawn_colour_ = hud_ammo_colour_;
        ++hud_ammo_gen_;
      }
      if (UpdateOverlay(ammo_overlay_, 256, 64, quest_menu_logic::EncodeAmmo(hud_ammo_text_, hud_ammo_colour_),
                        hud_ammo_gen_)) {
        hud_ammo_last_ = quest_hud::AmmoQuad(grip(ammo_hand), ammo_hand, hud_ammo_);
        if (hud_ammo_last_.valid) {
          // VR FONT: the canvas is 256 px wide at hud_ammo_.width; AMMO SIZE scales the quad (no re-rasterize)
          const float ammo_w = hud_ammo_.width * quest_menu_logic::AmmoSizeScale(hud_ammo_size_) *
                               float(ammo_overlay_.width) / float(quest_menu_logic::kAmmoCanvasW);
          HudQuad(hud_ammo_quad_, local_, ammo_overlay_.swapchain, int32_t(ammo_overlay_.width),
                  int32_t(ammo_overlay_.height), hud_ammo_last_, ammo_w, true);
          layers[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&hud_ammo_quad_);
          ++hud_ammo_on_;
        }
      }
    } else {
      ++hud_ammo_off_;
    }
  }

  std::string HudLine() {
    char line[2048];
    const auto& w = hud_wrist_last_;
    const auto& c = hud_car_latch_;
    std::snprintf(
        line, sizeof(line),
        "mode %d eye %d mask %.0f,%.0f,%.0f n %d box px %d,%d %dx%d side %d margin %d hide %d | game radar passes %llu moved %llu classic_moved %llu "
        "classic_nopres %llu shown %.3f,%.3f,%.3f,%.3f | copies %u covers %u skip mode %u inflight %u stale %u wait %u size %u xr2d %u quad_idle %u | "
        "wrist on %u off %u score %.2f gaze %.2f across %.2f pos %.3f %.3f %.3f q %.3f %.3f %.3f %.3f | car on %u src %d "
        "veh %08x relatch %u pos %.3f %.3f %.3f | ammo '%s' w %d clip %d total %d on %u off %u pos %.3f %.3f %.3f font sf2 "
        "colour %s size %s quad %.0f mm | fake %u | "
        "place %s head on %u yaw %.1f snaps %u pos %.3f %.3f %.3f size %.3f | alpha %d ok %d premul %d flags 0x%llx passes %u "
        "circle %.1f,%.1f,%.1f f %.1f | gate %d skip_gate %u verdicts show %u pause %u loading %u cutscene %u no_pass %u "
        "not_drawn %u | drawn %llu not_drawn %llu blips %llu drawn_age %lld",
        hud_mode_, hud_eye_, hud_mask_c_[0], hud_mask_c_[1], hud_mask_c_[2], hud_mask_n_, hud_box_px_.x, hud_box_px_.y, hud_box_px_.w, hud_box_px_.h, hud_side_pm_, hud_margin_pm_, hud_hide_,
        (unsigned long long)quest_hud::g_radar_passes.load(), (unsigned long long)quest_hud::g_radar_moved.load(),
        (unsigned long long)quest_hud::g_radar_classic_moved.load(),
        (unsigned long long)quest_hud::g_radar_classic_nopres.load(), quest_hud::g_radar_shown[0].load(),
        quest_hud::g_radar_shown[1].load(), quest_hud::g_radar_shown[2].load(), quest_hud::g_radar_shown[3].load(),
        hud_copies_, hud_covers_, hud_skip_mode_, hud_skip_inflight_, hud_skip_stale_, hud_skip_wait_, hud_skip_size_,
        hud_after_draw_, hud_quad_idle_, hud_wrist_on_,
        hud_wrist_off_, w.score, w.gaze, w.across, w.pose.p.x, w.pose.p.y, w.pose.p.z, w.pose.q.x, w.pose.q.y,
        w.pose.q.z, w.pose.q.w, hud_car_on_, c.src, c.vehicle, c.relatches, c.pose.p.x, c.pose.p.y, c.pose.p.z,
        hud_ammo_text_.c_str(), quest_hud::g_weapon.load(), quest_hud::g_clip.load(), quest_hud::g_total.load(),
        hud_ammo_on_, hud_ammo_off_, hud_ammo_last_.p.x, hud_ammo_last_.p.y, hud_ammo_last_.p.z,
        quest_menu_logic::AmmoColourNames()[size_t(hud_ammo_colour_)], quest_menu_logic::AmmoSizeNames()[size_t(hud_ammo_size_)],
        hud_ammo_.width * quest_menu_logic::AmmoSizeScale(hud_ammo_size_) * 1000.0f, hud_fake_used_,
        hud_place_ == 0 ? "HEAD" : hud_place_ == 1 ? "HAND" : "WRIST", hud_head_on_, hud_head_follow_.yaw * 57.29578f, hud_head_follow_.snaps,
        hud_head_last_.pose.p.x, hud_head_last_.pose.p.y, hud_head_last_.pose.p.z, hud_head_last_.size, hud_alpha_,
        int(hud_alpha_ok_), int(hud_quad_premul_), (unsigned long long)hud_quad_.layerFlags, hud_alpha_passes_,
        hud_alpha_circle_.cx, hud_alpha_circle_.cy, hud_alpha_circle_.r, hud_alpha_circle_.feather, hud_gate_,
        hud_skip_gate_, hud_verdict_n_[0], hud_verdict_n_[1], hud_verdict_n_[2], hud_verdict_n_[3], hud_verdict_n_[4],
        hud_verdict_n_[5], (unsigned long long)quest_hud::g_radar_drawn.load(),
        (unsigned long long)quest_hud::g_radar_not_drawn.load(), (unsigned long long)quest_hud::g_radar_blips_only.load(),
        (long long)(quest_hud::SteadyMs() - quest_hud::g_radar_drawn_ms.load(std::memory_order_relaxed)));
    return line;
  }
  // Frame end: the 5 s line (RDR1, or debug.gta4.vr_hud_log 1 in CLASSIC for the radar pass counters).
  void HudReport() {
    if (!hud_mode_ && !hud_log_) return;
    const int64_t now = quest_hud::SteadyMs();
    if (now < hud_next_log_ms_) return;
    hud_next_log_ms_ = now + 5000;
    QLOG(ANDROID_LOG_WARN, "XR hud %s", HudLine().c_str());
    if (hud_mode_) HelpReport();  // HUD-HELP 1219
    // CXHUD line only while debug.gta4.cxhud was set in the window; the players' log keeps its shape.
    if (cxhud_mode_ || cxhud_.modes[1] || cxhud_.modes[2] || ::quest_xr::menu::Quest3sProfile())  // (Q3S-PROF: hers)
    {
      auto& h=cxhud_;
      QLOG(ANDROID_LOG_WARN,"CXHUD m=%u windows=%u/%u/%u flight=%u potential=%u admit=%u recorded=%u submitted=%u "
           "quads=%u fail=%u stop=%d why=%u/%u/%u/%u/%u show=%u noimg=%u expired=%u pose=%u draw=%u maxage=%u",
           cxhud_mode_,h.modes[0],h.modes[1],h.modes[2],h.flight,h.potential,h.admit,h.recorded,h.submitted,
           h.quads,h.fail,int(cxhud_stop_),h.reject[1],h.reject[2],h.reject[3],h.reject[4],h.reject[5],
           h.show,h.noimg,h.expired,h.pose,h.draw,h.age_max);
      h=CxHudCount{};
    } else cxhud_=CxHudCount{};
    if (hud_split_.enabled || hud_split_.full || hud_split_.partial || hud_split_.bypass) {
      auto& a = hud_split_;
      QLOG(ANDROID_LOG_WARN, "XR hud split on=%d full=%u partial=%u prefix=%u bypass=%u allocated=%u alloc_us=%.2f failed_total=%u",
           int(a.enabled), a.full, a.partial, a.prefix, a.bypass, uint32_t(a.entries.size()), a.alloc_ns * 0.001, a.failed);
      for (int i = 0; i < 4; ++i) {
        auto& m = a.stats[i];
        QLOG(ANDROID_LOG_WARN, "XR hud part=%c hit=%u cold=%u reset=%u busy=%u cold_max_us=%.2f reset_max_us=%.2f",
             'A' + i, m.hit, m.cold, m.reset, m.busy, m.max_cold_ns * 0.001, m.max_reset_ns * 0.001);
        m = HudSplit::Stats{};
      }
      a.full = a.partial = a.prefix = a.bypass = 0;
      a.alloc_ns = 0;
    }
    hud_copies_ = hud_covers_ = hud_skip_mode_ = hud_skip_stale_ = hud_skip_wait_ = hud_skip_size_ = 0;
    hud_quad_idle_ = 0;
    hud_skip_inflight_ = hud_after_draw_ = 0;
    hud_wrist_on_ = hud_wrist_off_ = hud_car_on_ = hud_ammo_on_ = hud_ammo_off_ = hud_fake_used_ = 0;
    hud_head_on_ = hud_alpha_passes_ = 0;
    hud_skip_gate_ = 0;
    for (uint32_t& n : hud_verdict_n_) n = 0;
  }

  // Session end, after the device went idle (with M29Destroy).
  void HudDestroy() {
    hud_split_ = HudSplit{};  // device idle, pool_ is destroyed with the session
    HelpDestroy();  // HUD-HELP 1219: the help / subtitle quad swapchains
    RawCopyDestroy();
    State& s = S();
    Device& d = s.vk;
    HudAlphaDestroy();  // VR-HUD2 B: the view / pipeline first (before hud_img_)
    if (hud_sc_.swapchain != XR_NULL_HANDLE) X().DestroySwapchain(hud_sc_.swapchain);
    hud_sc_ = HudSc{};
    if (hud_img_) d.DestroyImage(s.device, hud_img_, nullptr);
    if (hud_img_mem_) d.FreeMemory(s.device, hud_img_mem_, nullptr);
    if (hud_cover_) d.DestroyImage(s.device, hud_cover_, nullptr);
    if (hud_cover_mem_) d.FreeMemory(s.device, hud_cover_mem_, nullptr);
    if (hud_zero_) d.DestroyBuffer(s.device, hud_zero_, nullptr);
    if (hud_zero_mem_) d.FreeMemory(s.device, hud_zero_mem_, nullptr);
    if (hud_dump_buf_) d.DestroyBuffer(s.device, hud_dump_buf_, nullptr);
    if (hud_dump_mem_) d.FreeMemory(s.device, hud_dump_mem_, nullptr);
    hud_img_ = hud_cover_ = VK_NULL_HANDLE;
    hud_img_mem_ = hud_cover_mem_ = hud_zero_mem_ = hud_dump_mem_ = VK_NULL_HANDLE;
    hud_zero_ = hud_dump_buf_ = VK_NULL_HANDLE;
    hud_dump_mapped_ = nullptr;
    for (VkCommandBuffer& c : hud_cmds_) c = VK_NULL_HANDLE;  // (pool_ goes with the session)
    cxhud_=CxHudCount{}; cxhud_stop_=false; cxhud_last_head_=0; cxhud_not_drawn_=0;
    hud_failed_ = hud_pending_ = hud_has_image_ = false;
    hud_quad_written_ = false;
    hud_quad_wanted_ms_ = 0;
    hud_car_latch_.Reset();
    hud_head_follow_.Reset();
    hud_quad_premul_ = false;
    DestroyOverlay(ammo_overlay_);
    hud_ammo_text_.clear();
    hud_ammo_drawn_colour_ = -1;
  }
