// FULL-to-eye probe. T4 normally writes E, then FULL reads E, writes DISPLAY and blits DISPLAY -> E.
// Redirect only T4's actual attachment to P. FULL reads P and writes straight to the existing E.
// P and its twin are private to this TAA state. E, its owner, exposure to HUD, A11 debt and XR stay unchanged.
namespace {
#include "deferred/cx_window_prefix.h"
struct TaaEyeGpu {
  cxwin::Plan crop{};
  uint32_t crop_tail=0;
  bool crop_probe=false;
  bool cx_window_allowed=false;  // enable only the checked LITE2 window path; debug.gta4.cxwin=0 opts out
  uint64_t crop_ask=0, crop_prep=0, crop_copy=0, crop_direct=0, crop_miss=0, crop_area=0;
  // CXWIN-TRIM the mode the last cropped stage read; per 5 s window: trimmed plans recorded, their per-eye copied
  // pixels, the pixels Layout would have copied on top, keep-box recoveries, retarget bands (expected 0), O-F2 live
  // compares skipped for a window outside the keep box (expected 0)
  uint32_t trim_mode = 0;
  VkRect2D trim_keep{};
  uint64_t trim_prep = 0, trim_pixels = 0, trim_saved = 0, trim_rec = 0, trim_rt = 0, trim_of2skip = 0;
  // poisoned plans recorded (modes 3 / 4) / of those, the ones whose clear reached P's right-eye twin
  uint64_t trim_neg = 0, trim_negr = 0;
  // O-CXT-R (gta4_quest_cxwin_trim_rc / _rc_neg, default 0): every N-th cropped stage with a trim mode is a recovery
  // sample - the frame takes TaaEyeRecover (as a Matches miss) and right before its copy P and dest (the pre-copy's
  // source E) are read back outside the keep box, both eyes, compared at the slot's completion (same frame, same
  // images: the reference needs no second session)
  struct Rc {
    const ui::vulkan::VulkanDevice* device = nullptr;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* mapping = nullptr;
    VkDeviceSize capacity = 0, part = 0;  // part: one image's band bytes (4 per texel)
    bool coherent = false, pending = false;
    uint8_t kind = 0, eyes = 0;  // kind 1 positive (Layout's untrimmed seed), 2 negative control (mode-4 plan)
    uint32_t slot = 0, n = 0;
    uint64_t frame = 0;
    VkRect2D keep{};
    VkImageCopy regions[4]{};
  } rc;
  uint32_t rc_tick = 0;
  uint8_t rc_arm = 0;   // this stage's sample (0 none, 1 positive, 2 negative control); consumed by TaaEyeRecover
  VkRect2D rc_keep{};   // a positive sample's keep box (the cvar mode's KeepBox; the plan itself stays Layout's)
  uint8_t rc_slot = 0;  // this frame's slot / TAA frame (TaaFrameStart) - the readback's completion
  uint64_t rc_frame = 0;
  // per 5 s window: samples armed / forced to the recovery at the resolve / read back / skipped (busy, empty band,
  // retarget, no buffer); per eye: positive EXACT / positive DIFF (FAIL), negative DIFF (caught) / negative equal
  // (BLIND); samples read back without the right eye
  uint64_t rc_armed = 0, rc_forced = 0, rc_snap = 0, rc_skip = 0, rc_pe = 0, rc_pd = 0, rc_nd = 0, rc_ne = 0, rc_r1 = 0;
  // CXF2 / CXFULL fields
  VkCommandBuffer cxf2_cb=VK_NULL_HANDLE;
  bool cxf2_verified=false,cxf2_hit=false;

  uint64_t cx_ticket=0, cx_seen=0, cx_on=0, cx_drop=0;
  VkCommandBuffer cx_cb=VK_NULL_HANDLE;
  uint64_t cx_stage[2]={}, cx_check[2]={}, cx_real[2]={}, cx_deny[cxfull_v1::count]={};
  uint32_t cx_tail=0;
  // this T4 hook took the CX gate (debug.gta4.cxf2 latched in N1 or debug.gta4.cxfull 1): the composite check
  // (nd_taa.inc) then uses its fin.hgate rule; without it the players' rule (fv.hgate)
  bool cx_prof=false;
  uint32_t request = 0;  // 0 stock, 1 direct, 2 fallback copy with stock FULL (negative cost control)
  bool nf = false, staged = false, failed = false;
  uint32_t width = 0, height = 0;
  VkImage scene = VK_NULL_HANDLE, dest = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view[2] = {};
  VkPipeline pipe = VK_NULL_HANDLE;
  uint64_t ask = 0, prepared = 0, direct = 0, recover = 0, missed = 0, dropped = 0;
  uint64_t direct_l2 = 0;  // (TAA) of `direct`: the frames the LITE2 direct form served
  uint64_t gate = 0, shape = 0, window = 0, gpu = 0, rejected = 0, ctrl = 0;
  // (F2C) live F2 frames at the T4 hook / staged into P there / resolved by the direct FULL 259 from P (the taa-eye
  // line's last fields: f2 coexistence proof on the device)
  uint64_t f2_ask = 0, f2_prep = 0, f2_direct = 0;
  // the window= refusals' reasons, logged once per reason and eye size
  quest_taa_direct::WindowLog win_log{};
};
// one window= refusal of TaaEyeStage: counted as before, its reason logged once per reason / eye size.
void TaaEyeWindowRefused(TaaEyeGpu& f, quest_taa_direct::WindowWhy why, uint32_t width, uint32_t height) {
  ++f.window;
  if (f.win_log.Note(why, width, height))
    NdLog(fmt::format("taa-eye: window path refused: {} at {}x{}{} (TAA DIRECT request {}, cxwin {}): stock TAA on "
                      "those frames; logged once per reason and eye size",
                      quest_taa_direct::WindowWhyName(why), width, height,
                      why == quest_taa_direct::kWinSize
                          ? fmt::format(" - the window plan is built for {}x{} only", cxwin::kWidth, cxwin::kHeight)
                          : std::string(),
                      f.request, unsigned(f.crop_probe)));
}

// Per-frame proof only. Do not clear fv.hgate:, the ordinary V6 run and all oracle paths must continue to see the
// original device-lifetime latch.
// (Q3S LITE2-CX) lite2: the caller is TAA LITE2's direct form - FULL's class-1 image / V6 option terms do not apply
// (its own objects are the caller's `profile`); the witness itself (CxFullPermitV1) and the ticket rule are the same.
inline bool CxFullEyePermit(TaaEyeGpu& ef,const TaaFullVGpu& fv,VkCommandBuffer cb,
                            bool second,bool profile,bool lite2=false) {
  if (!second) {
    ef.cx_ticket=0;
    ef.cx_cb=VK_NULL_HANDLE;
  }
#if REX_PLATFORM_ANDROID
  const bool device=::quest_xr::HostGateLatched();
  char prop[PROP_VALUE_MAX]={};
  const int len=__system_property_get("debug.gta4.cxfull",prop);
  const bool enabled=len==1 && cxfull_v1::On(prop);
  if (!device && !fv.hgate && !enabled && !ef.cx_ticket) return true;  // unchanged, no HG
  if (!second) { ++ef.cx_seen; ef.cx_on+=uint64_t(enabled); }
  uint32_t why=cxfull_v1::configuration;
  uint64_t proof=0;
  if (!device || !fv.hgate || !fv.hgate_read) why=cxfull_v1::no_device;
  else if (!enabled) why=cxfull_v1::configuration;
  else if (!profile || !cb || !ef.request || ef.request>2 || ef.nf || ef.failed ||
           (!lite2 && (fv.img!=1 || fv.img_need!=1 || fv.img_have!=1 || fv.img_failed || fv.img_held ||
                       fv.cxq || fv.mask!=35 || fv.opt || fv.neg || fv.every || fv.frag_off))) why=cxfull_v1::profile;
  else if (second && (!ef.cx_ticket || ef.cx_cb!=cb)) why=cxfull_v1::changed;
  else proof=CxFullPermitV1(cb, second?ef.cx_ticket:0, &why);
  if (why!=cxfull_v1::ok || !cxfull_v1::Token(proof,second?ef.cx_ticket:0)) {
    ++ef.cx_deny[why && why<cxfull_v1::count ? why : uint32_t(cxfull_v1::changed)];
    ef.cx_drop+=uint64_t(second);
    return false;
  }
  if (!second) {
    ef.cx_ticket=proof;
    ef.cx_cb=cb;
    ++ef.cx_stage[cxfull_v1::Pair(proof)];
  } else ++ef.cx_check[cxfull_v1::Pair(proof)];
  return true;
#else
  return !fv.hgate;
#endif
}

// (Q3S LITE2-CX) One instantaneous witness for a scope that starts right here (TAA LITE2's fallback form under the
// latched host gate): the same CxFullPermitV1 state FULL's second check reads, no ticket kept, FULL's counters and
// ef.cx_ticket untouched. *why = the cxfull_v1 reason (ok on true).
inline bool CxFullScopeNow(const TaaFullVGpu& fv,VkCommandBuffer cb,uint32_t* why_out) {
#if REX_PLATFORM_ANDROID
  uint32_t why=cxfull_v1::no_device;
  if (::quest_xr::HostGateLatched() && fv.hgate && fv.hgate_read) {
    char prop[PROP_VALUE_MAX]={};
    if (__system_property_get("debug.gta4.cxfull",prop)!=1 || !cxfull_v1::On(prop)) why=cxfull_v1::configuration;
    else if (!cb) why=cxfull_v1::profile;
    else {
      const uint64_t proof=CxFullPermitV1(cb,0,&why);
      if (why==cxfull_v1::ok && !cxfull_v1::Token(proof,0)) why=cxfull_v1::changed;
    }
  }
  if (why_out) *why_out=why;
  return why==cxfull_v1::ok;
#else
  if (why_out) *why_out=0;
  return !fv.hgate;
#endif
}

void TaaEyeRelease(const ui::vulkan::VulkanDevice* vd, TaaEyeGpu& f) {
  if (!vd) return;
  auto& dfn = vd->functions();
  auto d = vd->device();
  if (f.rc.buffer) {  // (O-CXT-R)
    if (f.rc.mapping) dfn.vkUnmapMemory(d, f.rc.memory);
    dfn.vkDestroyBuffer(d, f.rc.buffer, nullptr);
    dfn.vkFreeMemory(d, f.rc.memory, nullptr);
  }
  if (f.pipe) dfn.vkDestroyPipeline(d, f.pipe, nullptr);
  // view[1] belongs to the stereo wrapper.
  if (f.view[0]) dfn.vkDestroyImageView(d, f.view[0], nullptr);
  if (f.scene) dfn.vkDestroyImage(d, f.scene, nullptr);
  if (f.memory) dfn.vkFreeMemory(d, f.memory, nullptr);
  f = {};
}

[[gnu::noinline]] bool TaaEyeCreate(const ui::vulkan::VulkanDevice* vd, TaaEyeGpu& f, uint32_t width,
                                  uint32_t height) {
  if (f.failed) return false;
  if (f.scene) return f.width == width && f.height == height;
  f.failed = true;
  VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  ii.imageType = VK_IMAGE_TYPE_2D;
  ii.format = VK_FORMAT_R8G8B8A8_UNORM;
  ii.extent = {width, height, 1};
  ii.arrayLayers = ii.mipLevels = 1;
  ii.samples = VK_SAMPLE_COUNT_1_BIT;
  ii.tiling = VK_IMAGE_TILING_OPTIMAL;
  ii.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
             VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  if (!ui::vulkan::util::CreateDedicatedAllocationImage(vd, ii, ui::vulkan::util::MemoryPurpose::kDeviceLocal,
                                                        f.scene, f.memory)) {
    f.scene = VK_NULL_HANDLE;
    f.memory = VK_NULL_HANDLE;
    return false;
  }
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vi.image = f.scene;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = ii.format;
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (vd->functions().vkCreateImageView(vd->device(), &vi, nullptr, &f.view[0]) != VK_SUCCESS) {
    f.view[0] = VK_NULL_HANDLE;
    return false;
  }
  f.width = width;
  f.height = height;
  f.failed = false;
  NdLog(fmt::format("taa-eye: P {}x{} RGBA8 (+twin), mask 35 uses V6 color output", width, height));
  return true;
}

VkImageMemoryBarrier TaaEyeBarrier(VkImage image, VkImageLayout old_layout, VkImageLayout new_layout,
                                   VkAccessFlags from, VkAccessFlags to) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.image = image;
  b.oldLayout = old_layout;
  b.newLayout = new_layout;
  b.srcAccessMask = from;
  b.dstAccessMask = to;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  return b;
}

// (O-CXT-R) the mode cxwin::Trim applies at a cropped stage with f.trim_mode != 0: the mode itself, or on every
// gta4_quest_cxwin_trim_rc-th such stage a recovery sample - 0 (Layout's untrimmed plan: P outside the keep box holds
// mode 0's seed, the box is kept in rc_keep) or, with gta4_quest_cxwin_trim_rc_neg 1, the negative control
// kTrimPoison (P magenta outside its keep box, the right eye's twin too).
#if REX_PLATFORM_ANDROID
uint32_t TaaEyeRcArm(TaaEyeGpu& f) {
  const uint32_t every = REXCVAR_GET(gta4_quest_cxwin_trim_rc);
  if (!every || ++f.rc_tick < every) return f.trim_mode;
  f.rc_tick = 0;
  ++f.rc_armed;
  if (REXCVAR_GET(gta4_quest_cxwin_trim_rc_neg)) {
    f.rc_arm = 2;
    return cxwin::kTrimPoison;
  }
  f.rc_arm = 1;
  f.rc_keep = cxwin::KeepBox(f.crop.out, f.trim_mode);
  return cxwin::kTrimOff;
}
#endif

// At the last point before opening T4. N1 TAIL's full-channel full-coverage test already passed.
// Only whole, symmetric, dual-eye T4. P may be discarded because every texel is overwritten.
[[gnu::noinline]] void TaaEyeStage(const ui::vulkan::VulkanDevice* vd, TaaEyeGpu& f, VkCommandBuffer cb,
                                 VkImage dest, VkImageView view, uint32_t width, uint32_t height,
                                 const VkRenderingInfo& info, VkRenderingAttachmentInfo& color, bool tail_only, uint32_t tail_state, bool cx_window) {
#if REX_PLATFORM_ANDROID
  f.crop = {};
  f.rc_arm = 0;
  if (!dest || !view || !width || !height || info.layerCount != 1 || info.viewMask ||
      info.colorAttachmentCount != 1 || info.pColorAttachments != &color ||
      color.imageView != view || color.imageLayout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ||
      color.resolveMode != VK_RESOLVE_MODE_NONE || color.storeOp != VK_ATTACHMENT_STORE_OP_STORE ||
      !quest_stereo::NdTwinView(view)) {
    ++f.shape;
    return;
  }
  const auto full = [&](const VkRect2D& r) {
    return !r.offset.x && !r.offset.y && r.extent.width == width && r.extent.height == height;
  };
  const auto t = quest_stereo::GetScopeTreatment(cb, info);
  const bool crop = !full(t.left_area) || !full(t.right_area);
  const bool window_probe = f.crop_probe || cx_window;
  if (crop && window_probe) ++f.crop_ask;
  // the same gate as before (crop: probe on, a TAIL frame, the plan's 1440x1488 eye size), its refusal reason named
  // (quest_taa_direct::StageWindowWhy) and logged once per reason / eye size
  const bool scope_ok = full(info.renderArea) && t.kind == 1 && !t.dead_skip && !t.nfg_skip && !t.multiview;
  if (const auto why = quest_taa_direct::StageWindowWhy(scope_ok, crop, window_probe, tail_only || cx_window, width, height,
                                                        cxwin::kWidth, cxwin::kHeight);
      why != quest_taa_direct::kWinOk) {
    TaaEyeWindowRefused(f, why, width, height);
    return;
  }
  if (!TaaEyeCreate(vd, f, width, height)) {
    ++f.gpu;
    return;
  }
  quest_stereo::NoteOutputImage(f.scene);
  f.view[1] = quest_stereo::NdTwinView(f.view[0]);
  if (!f.view[1]) {
    ++f.gpu;
    return;
  }
  VkRenderingAttachmentInfo proposed = color;
  proposed.imageView = f.view[0];
  proposed.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  VkRenderingInfo trial = info;
  trial.pColorAttachments = &proposed;
  const auto u = quest_stereo::GetScopeTreatment(cb, trial);
  if (!quest_stereo::SameScopeTreatment(t, u) || u.nfg_skip || t.foveated != u.foveated) {
    TaaEyeWindowRefused(f, quest_taa_direct::kWinTreatment, width, height);
    return;
  }
  if (crop) {
    const bool planned = cxwin::Prepare(f.crop,cb,dest,view,f.scene,f.view[0],info,t,u,tail_only || cx_window);
    // (CXWIN-TRIM) 0 = Layout's plan untouched (today); else its regions clipped to FULL 259's read box (cxwin::Trim)
    if (planned) {
      f.trim_mode = REXCVAR_GET(gta4_quest_cxwin_trim);
      if (f.trim_mode) [[unlikely]] cxwin::Trim(f.crop, TaaEyeRcArm(f));
    }
    if (!planned || !cxwin::Record(f.crop,vd->functions())) {
      f.rc_arm = 0;
      TaaEyeWindowRefused(f, quest_taa_direct::kWinCxwin, width, height);
      return;
    }
    f.crop_tail=tail_state;
    ++f.crop_prep;
    f.crop_area+=f.crop.pixels;
    if (f.crop.trim) [[unlikely]] {
      ++f.trim_prep;
      f.trim_pixels += f.crop.pixels;
      f.trim_saved += f.crop.full_pixels - f.crop.pixels;
      f.trim_keep = f.crop.keep;
      if (cxwin::Poisoned(f.crop)) [[unlikely]] {
        ++f.trim_neg;
        f.trim_negr += f.crop.neg_twin;
      }
    }
  } else {
    const auto b = TaaEyeBarrier(f.scene, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    vd->functions().vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                               VK_PIPELINE_STAGE_TRANSFER_BIT,
                                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
  }
  color = proposed;
  f.staged = true;
  f.dest = dest;
  ++f.prepared;
#endif
}

// (CXWIN-TRIM) F2C's kN1FbRetargetE with a recorded trimmed plan: the target is another image than dest. The old whole
// P -> target copy carried dest's bytes (seeded into P) outside the keep box; a trimmed P has none there, so they go
// dest -> target directly (cxwin::OutsideKeep, up to 4 regions; the stereo transfer wrapper repeats them on the twins
// as it does the pre-copy). dest is in COLOR_ATTACHMENT as cxwin::Record's `after` barrier left it; the target in
// COLOR_ATTACHMENT as TaaEyeRecover assumes (N1F2CBandTarget checks the shell's layout).
// Not expected: the retarget needs dest != this frame's E while P was staged by this frame's T4 hook for that E
// (counted: CXTRIM rt=).
[[gnu::noinline]] void TaaEyeRetargetBand(const ui::vulkan::VulkanDevice* vd, TaaEyeGpu& f, VkCommandBuffer cb,
                                          VkImage to) {
  if (!to || !f.dest || to == f.dest) return;
  VkImageCopy regions[4];
  const uint32_t n = cxwin::OutsideKeep(f.crop, f.width, f.height, regions);
  if (!n) return;
  constexpr auto ca = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  constexpr auto src = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  constexpr auto color = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  constexpr auto fs = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  const VkImageMemoryBarrier b[] = {
      TaaEyeBarrier(f.dest, ca, src, color | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_ACCESS_TRANSFER_READ_BIT),
      TaaEyeBarrier(to, ca, dst, color, VK_ACCESS_TRANSFER_WRITE_BIT)};
  auto& dfn = vd->functions();
  dfn.vkCmdPipelineBarrier(cb, fs | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                           nullptr, 2, b);
  dfn.vkCmdCopyImage(cb, f.dest, src, to, dst, n, regions);
  const VkImageMemoryBarrier back[] = {
      TaaEyeBarrier(f.dest, src, ca, VK_ACCESS_TRANSFER_READ_BIT, color | VK_ACCESS_SHADER_READ_BIT),
      TaaEyeBarrier(to, dst, ca, VK_ACCESS_TRANSFER_WRITE_BIT, color | VK_ACCESS_SHADER_READ_BIT)};
  dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, fs | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, back);
  ++f.trim_rt;
}

#if REX_PLATFORM_ANDROID
// (O-CXT-R) the readback buffer (host-visible readback memory), grown to `need`.
bool TaaEyeRcBuffer(const ui::vulkan::VulkanDevice* vd, TaaEyeGpu::Rc& o, VkDeviceSize need) {
  if (o.buffer && o.capacity >= need) return true;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  if (o.buffer) {
    if (o.mapping) dfn.vkUnmapMemory(device, o.memory);
    dfn.vkDestroyBuffer(device, o.buffer, nullptr);
    dfn.vkFreeMemory(device, o.memory, nullptr);
  }
  o = TaaEyeGpu::Rc{};
  uint32_t type = 0;
  if (!ui::vulkan::util::CreateDedicatedAllocationBuffer(vd, need, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                         ui::vulkan::util::MemoryPurpose::kReadback, o.buffer,
                                                         o.memory, &type)) {
    o = TaaEyeGpu::Rc{};
    return false;
  }
  void* map = nullptr;
  if (dfn.vkMapMemory(device, o.memory, 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS || !map) {
    dfn.vkDestroyBuffer(device, o.buffer, nullptr);
    dfn.vkFreeMemory(device, o.memory, nullptr);
    o = TaaEyeGpu::Rc{};
    return false;
  }
  o.device = vd;
  o.mapping = static_cast<uint8_t*>(map);
  o.capacity = need;
  o.coherent = (vd->memory_types().host_coherent & (1u << type)) != 0;
  return true;
}
#endif

// (O-CXT-R) a recovery sample, right before TaaEyeRecover's copy (P and dest in COLOR_ATTACHMENT, as the recovery
// itself assumes): P and dest -> TRANSFER_SRC (the wrapper twins both), a GLOBAL barrier (the stereo layer flushes the
// right eye's queue before the twin reads), [eye][P, dest] outside the sample's keep box (cxwin::OutsideKeep) -> the
// readback buffer, HOST barrier, both back to COLOR_ATTACHMENT. dest, not the copy's target: the old whole copy carried
// dest's seeded bytes there (TaaEyeRetargetBand too) - but a retarget (to != dest) is skipped: it would add the F3
// access to dest on the unreachable path. Positive (Layout's plan): equal = a trimmed recovery, which leaves the target
// outside the box alone, gives mode 0's bytes this frame; negative control (mode-4 plan): must differ.
[[gnu::noinline]] void TaaEyeRcSnap(const ui::vulkan::VulkanDevice* vd, TaaEyeGpu& f, VkCommandBuffer cb, VkImage to) {
  const uint8_t kind = f.rc_arm;
  f.rc_arm = 0;
#if REX_PLATFORM_ANDROID
  TaaEyeGpu::Rc& o = f.rc;
  const VkRect2D keep = kind == 2 ? f.crop.keep : f.rc_keep;
  VkImageCopy regions[4]{};
  const bool usable = f.crop.recorded && !o.pending && (!to || to == f.dest) &&
                      (kind == 1 ? !f.crop.trim : f.crop.trim == cxwin::kTrimPoison);
  const uint32_t n = usable ? cxwin::RcBand(keep, f.width, f.height, regions) : 0;
  VkDeviceSize pixels = 0;
  for (uint32_t i = 0; i < n; ++i) pixels += VkDeviceSize(regions[i].extent.width) * regions[i].extent.height;
  if (!n || !pixels || !TaaEyeRcBuffer(vd, o, pixels * 4 * 4)) {
    ++f.rc_skip;
    return;
  }
  VkImage img[2][2] = {{f.scene, f.dest}, {VK_NULL_HANDLE, VK_NULL_HANDLE}};
  uint32_t layer[2][2] = {};
  img[1][0] = quest_stereo::RightEye(f.scene, &layer[1][0]);
  img[1][1] = quest_stereo::RightEye(f.dest, &layer[1][1]);
  const uint32_t eyes = img[1][0] && img[1][1] ? 2 : 1;
  constexpr auto ca = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, src = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  constexpr auto color = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  constexpr VkPipelineStageFlags stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
  const VkImageMemoryBarrier to_src[] = {
      TaaEyeBarrier(f.scene, ca, src, color | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_ACCESS_TRANSFER_READ_BIT),
      TaaEyeBarrier(f.dest, ca, src, color | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_ACCESS_TRANSFER_READ_BIT)};
  auto& dfn = vd->functions();
  dfn.vkCmdPipelineBarrier(cb, stages, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, to_src);
  const VkMemoryBarrier shared{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, 0, 0};
  dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &shared, 0, nullptr,
                           0, nullptr);
  o.part = pixels * 4;
  for (uint32_t e = 0; e < eyes; ++e)
    for (uint32_t i = 0; i < 2; ++i) {
      VkBufferImageCopy c[4]{};
      VkDeviceSize at = VkDeviceSize(e * 2 + i) * o.part;
      for (uint32_t k = 0; k < n; ++k) {
        c[k].bufferOffset = at;
        c[k].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer[e][i], 1};
        c[k].imageOffset = regions[k].srcOffset;
        c[k].imageExtent = regions[k].extent;
        at += VkDeviceSize(regions[k].extent.width) * regions[k].extent.height * 4;
      }
      dfn.vkCmdCopyImageToBuffer(cb, img[e][i], src, o.buffer, n, c);
    }
  VkMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0,
                           nullptr);
  const VkImageMemoryBarrier back[] = {
      TaaEyeBarrier(f.scene, src, ca, VK_ACCESS_TRANSFER_READ_BIT, color | VK_ACCESS_SHADER_READ_BIT),
      TaaEyeBarrier(f.dest, src, ca, VK_ACCESS_TRANSFER_READ_BIT, color | VK_ACCESS_SHADER_READ_BIT)};
  dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, stages, 0, 0, nullptr, 0, nullptr, 2, back);
  o.pending = true;
  o.kind = kind;
  o.eyes = uint8_t(eyes == 2 ? 3 : 1);
  o.slot = f.rc_slot;
  o.frame = f.rc_frame;
  o.n = n;
  o.keep = keep;
  for (uint32_t k = 0; k < 4; ++k) o.regions[k] = k < n ? regions[k] : VkImageCopy{};
  ++f.rc_snap;
  if (eyes < 2) ++f.rc_r1;
#else
  (void)vd, (void)cb, (void)to, (void)kind;
  ++f.rc_skip;
#endif
}

// (O-CXT-R) the slot's fence signalled: per eye, P vs dest outside the keep box, texel by texel (RGBA8 words).
void TaaEyeRcOnSlotCompleted(TaaEyeGpu& f, uint32_t slot, uint64_t frame_now) {
  TaaEyeGpu::Rc& o = f.rc;
  if (!o.pending || slot != o.slot || frame_now == o.frame || !o.mapping || !o.device) return;
  o.pending = false;
  if (!o.coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = o.memory;
    range.size = VK_WHOLE_SIZE;
    o.device->functions().vkInvalidateMappedMemoryRanges(o.device->device(), 1, &range);
  }
  for (uint32_t e = 0; e < 2; ++e) {
    if (!(o.eyes & (1u << e))) continue;
    const cxwin::RcResult c = cxwin::RcCompare(o.mapping + size_t(e * 2 + 0) * size_t(o.part),
                                               o.mapping + size_t(e * 2 + 1) * size_t(o.part), o.regions, o.n);
    const bool pos = o.kind == 1;
    if (pos) ++(c.diff ? f.rc_pd : f.rc_pe);
    else ++(c.diff ? f.rc_nd : f.rc_ne);
    NdLog(fmt::format("cxtrim-rc eye={} kind={} keep={},{},{},{} px={} diff={} first={},{} verdict={}", e ? "R" : "L",
                      pos ? "pos" : "neg", o.keep.offset.x, o.keep.offset.y, cxwin::X1(o.keep), cxwin::Y1(o.keep),
                      c.texels, c.diff, c.x, c.y, pos ? (c.diff ? "FAIL" : "EXACT") : (c.diff ? "CAUGHT" : "BLIND")));
  }
}

// A skipped TAA frame must still display the title's T4 result. Before the resolve and after a failed
// V6 draw both images are in COLOR_ATTACHMENT_OPTIMAL. The stereo transfer wrapper repeats P -> E on twins.
// to: the copy's target - VK_NULL_HANDLE = f.dest (every caller but N1F2CBandTarget's kN1FbRetargetE, which
// passes this frame's E when dest is another image; same size / RGBA8 checked there).
[[gnu::noinline]] void TaaEyeRecover(const ui::vulkan::VulkanDevice* vd, TaaEyeGpu& f, VkCommandBuffer cb,
                                     VkImage to = VK_NULL_HANDLE) {
  if (!f.staged) return;
  if (f.rc_arm) [[unlikely]] TaaEyeRcSnap(vd, f, cb, to);  // (O-CXT-R: a recovery sample)
  const VkImage dst_image = to ? to : f.dest;
  if (f.crop.recorded) ++f.crop_copy;
  // (CXWIN-TRIM) a recorded trimmed plan: P is defined only inside its keep box (cxwin::RecoverRegion) - outside it the
  // target already holds what the old whole copy wrote there (E's own bytes, seeded into P and back), or, for F2C's
  // retarget, gets them from dest first (TaaEyeRetargetBand). Without a trimmed plan: the whole image, as before.
  const VkImageCopy region = cxwin::RecoverRegion(f.crop, f.width, f.height);
  if (f.crop.recorded && f.crop.trim) [[unlikely]] {
    ++f.trim_rec;
    if (to) TaaEyeRetargetBand(vd, f, cb, to);
  }
  constexpr auto ca = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  constexpr auto src = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  constexpr auto color = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  constexpr auto fs = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  const VkImageMemoryBarrier b[] = {
      TaaEyeBarrier(f.scene, ca, src, color | VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT),
      TaaEyeBarrier(dst_image, ca, dst, color, VK_ACCESS_TRANSFER_WRITE_BIT)};
  auto& dfn = vd->functions();
  dfn.vkCmdPipelineBarrier(cb, fs, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
  dfn.vkCmdCopyImage(cb, f.scene, src, dst_image, dst, 1, &region);
  const VkImageMemoryBarrier back[] = {
      TaaEyeBarrier(f.scene, src, ca, VK_ACCESS_TRANSFER_READ_BIT, color),
      TaaEyeBarrier(dst_image, dst, ca, VK_ACCESS_TRANSFER_WRITE_BIT, color | VK_ACCESS_SHADER_READ_BIT)};
  dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, fs | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           0, 0, nullptr, 0, nullptr, 2, back);
  ++f.recover;
  f.staged = false;
}

bool TaaEyeReady(TaaEyeGpu& f, TaaFullVGpu& fv) {
  if (f.failed) return false;
  if (f.pipe) return true;
  if (TaaFullVFragInit(fv)) f.pipe = TaaFullVFragPipeline(fv, 259u, true);
  if (!f.pipe) {
    NdLog("taa-eye: RGBA8 V6 pipeline failed, stock path retained");
    f.failed = true;
  } else NdLog("taa-eye: RGBA8 V6 pipeline ready");
  return f.pipe != VK_NULL_HANDLE;
}

// (TAA LITE2) taa = the family the direct path served this window ("full" / "lite2"): appended at the END of the
// taa-eye line (quest/tools/m49/f2c_judge.py reads "taa-eye: mode=(\d+) ask=" at its start). By what was SERVED (direct
// vs direct_l2), not by the mode at report time: "mixed" when both families served in the window (a LITE / FULL switch
// inside it); with no direct frame the caller's mode label ("full" / "lite2" / "off").
inline const char* TaaEyeServedLabel(uint64_t direct, uint64_t direct_l2, const char* mode_label) {
  if (!direct) return mode_label;
  if (!direct_l2) return "full";
  return direct_l2 == direct ? "lite2" : "mixed";
}
void TaaEyeReport(TaaEyeGpu& f, const char* mode_label = "full") {
  const char* taa = TaaEyeServedLabel(f.direct, f.direct_l2, mode_label);
  if (f.cx_seen || f.cx_drop || f.cx_check[0] || f.cx_check[1]) {
    std::string line=fmt::format("CXFULL checked={} enabled={} k1={} k2={} post1={} post2={} real1={} real2={} rejected_after={}",
        f.cx_seen,f.cx_on,f.cx_stage[0],f.cx_stage[1],f.cx_check[0],f.cx_check[1],f.cx_real[0],f.cx_real[1],f.cx_drop);
    for (unsigned i=1;i<cxfull_v1::count;++i) line+=fmt::format(" r{}={}",i,f.cx_deny[i]);
    NdLog(line);
  }
  f.cx_seen=f.cx_on=f.cx_drop=0;
  for (auto& n:f.cx_stage) n=0;
  for (auto& n:f.cx_check) n=0;
  for (auto& n:f.cx_real) n=0;
  for (auto& n:f.cx_deny) n=0;
  if (f.crop_probe || f.crop_ask || f.crop_prep)
    NdLog(fmt::format("CXWIN m={} ask={} prep={} direct={} copy={} miss={} pixels={}",
        unsigned(f.crop_probe || (f.cx_prof && f.cx_window_allowed && f.crop_ask)),f.crop_ask,f.crop_prep,f.crop_direct,f.crop_copy,f.crop_miss,f.crop_area));
  f.crop_ask=f.crop_prep=f.crop_direct=f.crop_copy=f.crop_miss=f.crop_area=0;
  // (CXWIN-TRIM) absent on the players' path (mode 0, every counter 0)
  // cvar = the value now (a set cvar with no cropped stage prints mode=0); mode / keep = this window's last cropped
  // stage, reset with the counters
  const uint32_t trim_cvar = REXCVAR_GET(gta4_quest_cxwin_trim);
  if (trim_cvar || f.trim_mode || f.trim_prep || f.trim_rec || f.trim_rt || f.trim_of2skip || f.rc_armed ||
      f.rc_skip || f.rc_pe + f.rc_pd + f.rc_nd + f.rc_ne) [[unlikely]]
    NdLog(fmt::format("CXTRIM cvar={} mode={} prep={} pixels={} saved={} keep={},{},{},{} rec={} rt={} of2skip={} "
                      "neg={} negr={} rc={}/{}/{}/{} pos={}/{} negc={}/{} r1={}", trim_cvar, f.trim_mode, f.trim_prep,
                      f.trim_pixels, f.trim_saved, f.trim_keep.offset.x, f.trim_keep.offset.y, cxwin::X1(f.trim_keep),
                      cxwin::Y1(f.trim_keep), f.trim_rec, f.trim_rt, f.trim_of2skip, f.trim_neg, f.trim_negr,
                      f.rc_armed, f.rc_forced, f.rc_snap, f.rc_skip, f.rc_pe, f.rc_pd, f.rc_nd, f.rc_ne, f.rc_r1));
  f.trim_prep = f.trim_pixels = f.trim_saved = f.trim_rec = f.trim_rt = f.trim_of2skip = 0;
  f.trim_neg = f.trim_negr = 0;
  f.trim_mode = 0;
  f.trim_keep = {};
  f.rc_armed = f.rc_forced = f.rc_snap = f.rc_skip = f.rc_pe = f.rc_pd = f.rc_nd = f.rc_ne = f.rc_r1 = 0;
  if (f.request || f.ask || f.prepared || f.direct || f.recover || f.dropped)
    NdLog(fmt::format("taa-eye: mode={} ask={} prepared={} direct={} copy={} ctrl={} "
                      "gate={} shape={} window={} gpu={} reject={} missed={} dropped={} failed={} "
                      "f2ask={} f2prep={} f2direct={} taa={}",
                      f.request, f.ask, f.prepared, f.direct, f.recover, f.ctrl, f.gate, f.shape, f.window,
                      f.gpu, f.rejected, f.missed, f.dropped, f.failed, f.f2_ask, f.f2_prep, f.f2_direct, taa));
  f.f2_ask = f.f2_prep = f.f2_direct = 0;
  f.ask = f.prepared = f.direct = f.recover = f.missed = f.dropped = f.direct_l2 = 0;
  f.gate = f.shape = f.window = f.gpu = f.rejected = f.ctrl = 0;
}
}  // namespace
