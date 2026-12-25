// Exact FULL variants and the O-FULL oracle (pure logic nd_taa_full_v_logic.h; shaders
// quest/deferred/shaders/nd_taa_full_v.comp + nd_taa_full_oracle.comp -> header nd_taa_full_v_spv.h by
// quest/tools/nd/build_taa_full_v_shaders.sh; PC GPU test quest/deferred/tests/run_taa_full_v_gpu.sh). Included by
// nd_taa.inc after nd_taa_direct.inc, before TaaState (which holds one TaaFullVGpu). Free functions only: no
// graphics_system.h declaration.
//
// gta4_quest_taa_full_v (bit mask, hot reload; setprop debug.gta4.taa_full_v): 0 = the module of mask 0, byte for
// byte (one cvar load per FULL frame; no Vulkan object is created). Else the FULL resolve runs the variant pipeline of
// the normalized mask (nd_taa_full_v_logic.h NdTaaFullVNormalize). Every refusal (a diag frame, cur_scene off for V1+,
// a module / pipeline / set failure, the shared-memory limit) runs today's module for that frame (fail closed).
// O-FULL (gta4_quest_taa_full_oracle N, setprop debug.gta4.taa_full_oracle; 0 = off): every N-th processed FULL frame
// runs today's module into the real images and the variant (or today's module: the self-check) into a 2-layer shadow
// set (display, history, history depth; created only while the oracle is on, released kTaaReleaseAfterOff frames after
// it went off), then nd_taa_full_oracle.comp counts per eye the differing texels of the three planes, inside the eye's
// own window and in the other eye's strip, on the GPU. TaaOnSlotCompleted reads the 16 result words per eye and logs
// "taa-oracle variant=.. eye=L|R diff_disp=own/strip diff_hist=.. diff_hdepth=.. max=.. px=.. first=x,y PASS|FAIL".
// gta4_quest_taa_full_oracle_neg 1 (setprop debug.gta4.taa_full_oracle_neg): the oracle's variant run perturbs one tap
// (the negative control; it must FAIL). It only ever writes the shadow set: the picture never shows it.
// The oracle needs the guard (gta4_quest_taa_full_trip 0): its frames are exempt from the slow rule and the median,
// never from the hard limit or the hang rule (NdTaaFullGuard::Note); with the legacy latch it is refused.
//
// V6 (bit 256): the resolve as a FRAGMENT pass - one dynamic-rendering scope per eye, three colour attachments
// (history, history depth, display), render area = the texels today's dispatch writes (NdTaaOracleExtent), the
// full-screen triangle VS (kNdTaaDirectVsSpv), the fragment module of nd_taa_full_v.comp (-DND_TAA_V_FRAG;
// nd_taa_full_frag_spv.h). Its GPU objects are separate (TaaFullVFragInit: own set layout / pool / pipeline layout) and
// created only when a V6 key is asked. Needs the FULL images with COLOR_ATTACHMENT (gta4_quest_taa_full_img: class 1 is
// taken automatically while bit 256 is set; the switch releases and re-creates the images - a few frames refused res).
// O-FULL judges a V6 key like any other: today's module into the real images, the V6 draw into the shadow set (created
// with COLOR_ATTACHMENT for a V6 key), the compare pass, plus the frag-out probe (nd_taa_full_frag_out.comp: every
// texel OUTSIDE the render area must keep the marker the shadow layer was cleared to).

// Default 35: V1 + gathers + the 8x8 workgroup (the pass takes 3.0-3.1 ms against 4.1-4.3 ms of the module of mask 0,
// with the same values). setprop debug.gta4.taa_full_v 0 (or the cvar at 0) = the module of mask 0, byte for byte.
REXCVAR_DEFINE_UINT32(gta4_quest_taa_full_v, 35, "GTA IV/Graphics/Native Renderer",
                      "Exact FULL TAA variants (the same display / history / history-depth values as the module of "
                      "mask 0, cheaper; prove each one with gta4_quest_taa_full_oracle first): bit mask, 0 = the module "
                      "without variants, 35 = the default (1 | 2 | 32). 1 V1 no dead work (no Gaussian, the centre tap reused, integer depth taps), 2 V2 gathers "
                      "(depth cross, history depth), 4 V3 shared scene halo, 8 V3 shared depth halo, 16 V4 exact early-outs, "
                      "32 V5 workgroup 8x8; every bit implies 1. 128 = the control (the variant module with every variant "
                      "off). 64 = the precise flavour (research only: NOT the same values as today's module). 256 = V6 "
                      "the resolve as a fragment pass (3 colour attachments; drops 4 / 8 / 32; 256 alone = the control "
                      "in the fragment pass). 512 = S8 (section 13.A): the final RGBA8 codes of today's display store + "
                      "blit computed in the shader into an RGBA8 apply image, then one raw copy into the eye target (drops "
                      "4 / 8 / 64; 547 = 35 + 512; needs the S8 probe's exact rule; prove with O-FULL + O-TGT). 1024 = ZW "
                      "(section 13.B), the zero-weight wave path: REJECTED on the Quest 3 "
                      "and SHADOW-ONLY - it never runs on the real images (a non-oracle frame runs the "
                      "mask without 1024, 1059 -> 35, 1571 -> 547, refused zw_quality; an O-FULL oracle frame runs "
                      "today's module into the real images and the ZW key into the shadow set, research). setprop debug.gta4.taa_full_v overrides")
    .range(0, 2047)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_taa_full_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "O-FULL oracle: every N-th processed FULL frame runs today's module into the real images and the "
                      "gta4_quest_taa_full_v variant (mask 0: today's module again, the self-check) into a shadow set "
                      "(~85 MB at 1440x1488 while on), then counts the differing display / history / history-depth texels "
                      "per eye on the GPU ('taa-oracle ...' lines, full_oracle[...] in the 5 s line). Needs "
                      "gta4_quest_taa_full_trip 0. 0 = off (default). setprop debug.gta4.taa_full_oracle overrides")
    .range(0, 1024)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_taa_full_oracle_neg, false, "GTA IV/Graphics/Native Renderer",
                    "O-FULL NEGATIVE CONTROL: the oracle's variant run reads one tap one texel off (it writes only "
                    "the shadow set; the oracle must FAIL). setprop debug.gta4.taa_full_oracle_neg overrides")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// .A: the S8 second negative control and the S8 transfer.
REXCVAR_DEFINE_BOOL(gta4_quest_taa_full_oracle_neg2, false, "GTA IV/Graphics/Native Renderer",
                    "SECOND NEGATIVE CONTROL: on O-FULL frames of an S8 key (bit 512) the shadow run "
                    "converts with the OTHER half rounding (only the shadow image; O-TGT must FAIL by exactly one code "
                    "while the history planes PASS); of a ZW key (bit 1024) the shadow run's FAST-side pixels read the "
                    "scene one texel to the right (O-FULL must FAIL whenever a wave took the fast side). setprop "
                    "debug.gta4.taa_full_oracle_neg2 overrides")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_taa_full_s8_xfer, 0, "GTA IV/Graphics/Native Renderer",
                      "S8: how the RGBA8 apply image reaches the eye target. 0 = vkCmdCopyImage (raw, "
                      "default), 1 = a same-format NEAREST blit (only when the S8 probe proved it an identity; else the "
                      "copy). setprop debug.gta4.taa_full_s8_xfer overrides")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_taa_full_frag_opt, 0, "GTA IV/Graphics/Native Renderer",
                      "V6 (gta4_quest_taa_full_v bit 256) price levers, bits: 1 = history / history-depth loadOp "
                      "DONT_CARE also when the render area is not the whole image (the frag-out probe of O-FULL checks "
                      "the texels outside the area), 2 = every attachment in GENERAL instead of "
                      "COLOR_ATTACHMENT_OPTIMAL. 0 = LOAD unless the area is the whole image, optimal layouts (default). "
                      "setprop debug.gta4.taa_full_frag_opt overrides")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_taa_full_img, 0, "GTA IV/Graphics/Native Renderer",
                      "V6: the usage class of the FULL images (history, history depth, display). 0 = automatic "
                      "(today's images; + COLOR_ATTACHMENT while gta4_quest_taa_full_v has 256), 1 = + COLOR_ATTACHMENT, "
                      "2 = no STORAGE (research: only while V6 runs every frame - no oracle, no diag module, no SH; else "
                      "held at 1). A change releases and re-creates the images (a few frames without TAA). setprop "
                      "debug.gta4.taa_full_img overrides")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
// The variant module(s), their set / pipeline layout and per-(slot, eye) sets; the O-FULL compare pass and the shadow
// set. Created on first use; any failure refuses the variant / oracle (today's module runs).
// CXQ test. Shader source under postprep/quad.comp. Additional PSOs use independent slots.
#include "deferred/cxq_modules.h"
inline bool TaaCxqKey(uint32_t key) {
  return (key & ~kNdTaaFvNeg)==35u || (key & ~kNdTaaFvNeg)==259u;
}
inline uint32_t TaaCxqSlot(uint32_t key, bool eye) {
  return kNdTaaFvKeys + (eye ? 4u : ((key & kNdTaaFvMax)==259u ? 2u : 0u) + ((key & kNdTaaFvNeg)?1u:0u));
}
#include "deferred/cx9_frag.h"
#include "deferred/cx558_frag.h"
struct TaaFullVGpu {
  uint32_t cx9=0, c9ask=0, c9base=0, c9eye=0, c9shadow=0, c9neg=0, c9miss=0;
  VkShaderModule c9mod{};
  VkPipeline c9pipe[3]{};
  bool c9failed[3]{};
  VkShaderModule cxq_mod[2]{};
  bool cxq_checked=false, cxq_ok[2]{};
  uint32_t cxq=0, qstock=0, qcs=0, qfs=0, qeye=0, qmiss=0, qshadow=0, qneg=0, qstock_eye=0;
  const ui::vulkan::VulkanDevice* device = nullptr;
  bool tried = false, ok = false;
  uint32_t max_shared = 0;  // VkPhysicalDeviceLimits::maxComputeSharedMemorySize
  VkShaderModule cs[kNdTaaFvModules] = {};
  VkShaderModule cs_cmp = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE, cmp_set_layout = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE, cmp_layout = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  // [frame slot][eye]: sets = the variant into the real images; osets = the variant into the shadow set; tsets =
  // today's layout into the shadow set (the self-check); csets = the compare pass
  VkDescriptorSet sets[2][2] = {}, osets[2][2] = {}, tsets[2][2] = {}, csets[2][2] = {};
  // (section 13: 8192 keys - vectors, so a release's `g = TaaFullVGpu{}` builds no 72 KB temporary on the stack)
  std::vector<VkPipeline> pipe = std::vector<VkPipeline>(kNdTaaFvKeys+5u, VK_NULL_HANDLE);
  std::vector<uint8_t> pipe_failed = std::vector<uint8_t>(kNdTaaFvKeys+5u, 0);
  VkPipeline cmp_pipe = VK_NULL_HANDLE;
  // the shadow set: 0 display, 1 history (RGBA16F), 2 history depth (R32F); 2 layers (layer = eye)
  uint32_t sw = 0, sh = 0;
  bool shadow_failed = false;
  VkImage simg[3] = {};
  VkDeviceMemory smem[3] = {};
  VkImageView sview[3][2] = {};
  uint32_t shadow_unused = 0;
  // this frame's switches (cvars / props)
  int prop_mask = -1, prop_every = -1, prop_neg = -1;
  uint32_t mask = 0, every = 0;
  bool neg = false;
  uint32_t mask_prev = 0;
  uint32_t last_run = 0, last_oracle_key = 0;
  uint32_t last_vflags = 0;  // the push flags of the last FULL frame (64 depth = eye, 128 + physical, 256 hdepth = eye)
  // per 5 s window
  uint64_t frames = 0, oracle_frames = 0, stale = 0;
  uint64_t refused[kNdTaaFvRCount] = {}, orefused[kNdTaaFoRCount] = {};
  NdTaaOracleTotals win, launch;
  uint64_t gpu_ns = 0, gpu_n = 0, gpu_max_ns = 0;  // the oracle frames' T0..T1 (not in gpu_by[full])
  uint32_t fail_logs = 0;
  // ---- V6 (bit 256): the fragment pass (TaaFullVFragInit; its pipelines in pipe[key] like every key) ----
  VkPipelineCache cache = VK_NULL_HANDLE;  // (the renderer's pipeline cache, set by the caller before a pipeline)
  bool ftried = false, fok = false;
  int fmt_state = -1;  // RGBA16F + R32F colour attachments (optimal tiling): -1 not asked yet, 0 no, 1 yes
  VkShaderModule fvs = VK_NULL_HANDLE, ffs[2] = {}, fout_cs = VK_NULL_HANDLE;  // ffs: 0 precise, 1 plain
  VkDescriptorSetLayout fset_layout = VK_NULL_HANDLE, fout_set_layout = VK_NULL_HANDLE;
  VkPipelineLayout flayout = VK_NULL_HANDLE, fout_layout = VK_NULL_HANDLE;
  VkDescriptorPool fpool = VK_NULL_HANDLE;
  VkDescriptorSet fsets[2][2] = {}, foutsets[2][2] = {};  // [frame slot][eye]
  VkPipeline fout_pipe = VK_NULL_HANDLE;
  bool sfrag = false;     // the shadow set was created with COLOR_ATTACHMENT (for a V6 key's oracle)
  bool frag_off = false;  // a V6 scope failed once: V6 refused for the launch (frag_off)
  bool frag_seen = false;  // a V6 frame was recorded this launch (later barriers wait for its fragment-stage reads)
  bool hgate_read = false, hgate = false;  // debug.gta4.xr_hgate (latched by the XR layer at the device's creation)
  int prop_opt = -1, prop_img = -1;
  uint32_t opt = 0, img = 0;            // this frame's gta4_quest_taa_full_frag_opt / _img
  uint32_t img_have = 0, img_need = 0;  // the class of the FULL images / the class this frame needs
  bool img_held = false;                // class 2 asked, held at 1 (NdTaaFullImgClass)
  bool img_failed = false;              // images of class 1 / 2 could not be created: class 0 for the launch
  uint32_t img_unused = 0;              // recorded frames the images had the wrong class (released after 4)
  bool last_load_dc = false, last_general = false;  // the last V6 frame's history loadOp / attachment layout
  uint64_t frag_frames = 0;                         // per 5 s window: frames whose real resolve was the V6 draw
  uint64_t fout_probes = 0, fout_fail = 0, fout_lost = 0;  // per window: frag-out probe eye samples
  uint64_t fout_launch = 0, fout_launch_fail = 0;
  // the frag-out probe of each slot's oracle frame: the eyes, the texels outside the area
  uint8_t fout_pending[2] = {};
  uint64_t fout_expect[2] = {};
  // ---- section 13.A S8 (bit 512; TaaFullS8Init): the S8 module's set layout (today's 7 bindings + 7 the half -> unorm8
  // table), the probe, O-TGT; created only when an S8 key is asked ----
  int prop_neg2 = -1, prop_xfer = -1;
  bool neg2 = false;  // this frame's gta4_quest_taa_full_oracle_neg2
  uint32_t xfer = 0;  // this frame's gta4_quest_taa_full_s8_xfer
  bool xtried = false, xok = false;
  VkShaderModule xcs = VK_NULL_HANDLE, probe_cs = VK_NULL_HANDLE, tgt_cs = VK_NULL_HANDLE;
  VkDescriptorSetLayout xset_layout = VK_NULL_HANDLE, probe_set_layout = VK_NULL_HANDLE, tgt_set_layout = VK_NULL_HANDLE;
  VkPipelineLayout xlayout = VK_NULL_HANDLE, probe_layout = VK_NULL_HANDLE, tgt_layout = VK_NULL_HANDLE;
  VkDescriptorPool xpool = VK_NULL_HANDLE;
  // [frame slot][eye]: xsets = S8 into the real images (+ the apply image), xosets = S8 into the shadow set (+ S'),
  // tgtsets = O-TGT (the eye target after the blit vs S')
  VkDescriptorSet xsets[2][2] = {}, xosets[2][2] = {}, tgtsets[2][2] = {}, probe_set = VK_NULL_HANDLE;
  VkPipeline tgt_pipe = VK_NULL_HANDLE, probe_pipe[2] = {};  // probe: 0 the store, 1 the S8 conversion
  // the probe (once per launch, when 512 is first asked): kNdTaaS8Rule* + the rule; phase 0 not started, 1 phase 1
  // recorded (slot probe_slot), 2 phase 1 accepted (phase 2 next FULL frame), 3 phase 2 recorded, 4 finished
  uint32_t s8_state = kNdTaaS8RulePending;
  int32_t s8_half = -1, s8_unorm = -1;
  bool s8_blit_ok = false;  // phase 2: the same-format blit of the apply image is an identity (s8_xfer 1 allowed)
  uint32_t probe_phase = 0;
  uint8_t probe_slot = 0;
  uint32_t probe_wait = 0;  // (13.C: FULL frames since a recorded phase awaits its readback; logged once at 1024)
  std::string probe_note = "-";  // the verdict for the 5 s line (s8probe=)
  std::vector<uint8_t> probe_chain;  // phase 1's chain codes (kNdTaaS8ProbeN), phase 2's reference; freed after it
  // the probe's images: 0 the blit table RGBA16F 256x256, 1 its RGBA8 destination 516x516, 2 the store RGBA16F 512x512,
  // 3 the chain RGBA8 512x512, 4 the S8 conversion (RGBA8 storage), 5 its raw copy, 6 its same-format blit
  VkImage pimg[7] = {};
  VkDeviceMemory pmem[7] = {};
  VkImageView pview[7] = {};
  // S: the RGBA8 apply image at the eye size, an EYE image (created through the wrapped vkCreateImage: its twin is the
  // right eye's), STORAGE | TRANSFER_SRC; released kTaaReleaseAfterOff frames after S8 stopped (or the size changed)
  VkImage s8_img = VK_NULL_HANDLE;
  VkDeviceMemory s8_mem = VK_NULL_HANDLE;
  VkImageView s8_view = VK_NULL_HANDLE;
  uint32_t s8_w = 0, s8_h = 0, s8_unused = 0;
  bool s8_img_failed = false;
  // S': the S8 shadow run's RGBA8 codes, 2 layers (never an eye image), with the oracle's shadow set
  VkImage s8_simg = VK_NULL_HANDLE;
  VkDeviceMemory s8_smem = VK_NULL_HANDLE;
  VkImageView s8_sview[2] = {};
  uint32_t s8_sw = 0, s8_sh = 0;
  bool s8_shadow_failed = false;
  // per 5 s window: S8 real frames, of them by the blit (s8_xfer 1); O-TGT samples (window / launch); the slot's O-TGT
  uint64_t s8_frames = 0, s8_xfer_frames = 0;
  NdTaaTgtTotals tgt_win, tgt_launch;
  uint8_t tgt_pending[2] = {};
  uint32_t tgt_key[2] = {};
  uint64_t tgt_expect[2] = {};
  uint32_t tgt_fail_logs = 0;
  // the TRANSFER check of a real S8 frame (NdTaaFullXferFrame: the frame after an oracle frame) - the same pass and
  // words as O-TGT (binding 1 = S itself, the right eye its twin); [slot] kind 0 = O-TGT, 1 = the transfer check; its
  // own totals (x* keys of full_tgt[...]) and line (taa-xfer)
  uint8_t tgt_kind[2] = {};
  uint8_t xfer_via[2] = {};    // [slot]: 0 the copy, 1 the blit (s8_xfer 1)
  uint8_t xfer_reset[2] = {};  // [slot]: the eyes whose history was reset that frame
  uint8_t xfer_whole[2] = {};  // [slot]: 1 = the whole eye (the eye window refresh frame)
  NdTaaTgtTotals xfer_win, xfer_launch;
  // ---- section 13.B ZW (bit 1024; TaaFullZwCheck / TaaFullZwModules): the ZW modules 7 (ZW) / 8 (S8 + ZW) use the
  // S8 objects' set layout - binding 8 = this (slot, eye)'s wave counters, block kNdTaaZcBlockBase + slot * 2 + eye of
  // the oracle buffer (always bound: statically used; written only by the O-FULL shadow run, push flag 512) ----
  bool zchecked = false;                     // the device check ran (once per launch, when 1024 is first asked)
  uint32_t zw_refuse = kNdTaaFvRCount;       // the launch's ZW refusal (zw_subgroup / zw_wave; kNdTaaFvRCount none)
  uint32_t zw_stages = 0, zw_ops = 0, zw_dev = 0;  // VkPhysicalDeviceSubgroupProperties (stages / ops / size)
  uint32_t zw_pipe = 0;    // the last ZW pipeline's subgroup size (VK_KHR_pipeline_executable_properties; 0 unknown)
  bool ztried = false, zok = false;          // the ZW modules
  VkShaderModule zcs[2] = {};                // 0 ZW (module 7), 1 S8 + ZW (module 8)
  uint64_t zw_frames = 0;                    // per 5 s window: frames whose real resolve was a ZW key
  NdTaaZwTotals zw_win, zw_launch;           // the wave counters of the O-FULL shadow runs (per eye)
  uint8_t zc_pending[2] = {};                // [slot]: the eyes whose counter block awaits the readback
  uint32_t zc_key[2] = {};                   // [slot]: the shadow run's key (the taa-wave line)
};

constexpr uint32_t kTaaFullVSets = 16;  // 4 kinds x 2 slots x 2 eyes
constexpr VkFormat kTaaFullFragFormats[3] = {VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32_SFLOAT,
                                             VK_FORMAT_R16G16B16A16_SFLOAT};  // V6 locations 0 / 1 / 2
static_assert(kNdTaaUsageTransferSrc == VK_IMAGE_USAGE_TRANSFER_SRC_BIT &&
                  kNdTaaUsageTransferDst == VK_IMAGE_USAGE_TRANSFER_DST_BIT &&
                  kNdTaaUsageSampled == VK_IMAGE_USAGE_SAMPLED_BIT && kNdTaaUsageStorage == VK_IMAGE_USAGE_STORAGE_BIT &&
                  kNdTaaUsageColor == VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
              "nd_taa_full_v_logic.h usage values");

bool TaaFullVInit(TaaFullVGpu& g, const ui::vulkan::VulkanDevice* vd) {
  if (g.tried) return g.ok;
  g.tried = true;
  g.device = vd;
  if (!vd || !::quest_nd::kNdTaaFullVSpvValid) return false;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  const auto fail = [&](const char* why) {
    NdLog(fmt::format("taa: FULL variant / oracle refused: {} (today's FULL module runs)", why));
    return false;
  };
  {
    VkPhysicalDeviceProperties props{};
    vd->vulkan_instance()->functions().vkGetPhysicalDeviceProperties(vd->physical_device(), &props);
    g.max_shared = props.limits.maxComputeSharedMemorySize;
  }
  // (the compute modules 0..3; the V6 fragment modules 4 / 5 are TaaFullVFragInit's, created only for a V6 key)
  const uint32_t* words[kNdTaaFvComputeModules] = {
      ::quest_nd::kNdTaaFullVPreciseCsSpv, ::quest_nd::kNdTaaFullVPlainCsSpv,
      ::quest_nd::kNdTaaFullVSharedPreciseCsSpv, ::quest_nd::kNdTaaFullVSharedPlainCsSpv};
  const size_t bytes[kNdTaaFvComputeModules] = {
      sizeof(::quest_nd::kNdTaaFullVPreciseCsSpv), sizeof(::quest_nd::kNdTaaFullVPlainCsSpv),
      sizeof(::quest_nd::kNdTaaFullVSharedPreciseCsSpv), sizeof(::quest_nd::kNdTaaFullVSharedPlainCsSpv)};
  for (uint32_t m = 0; m < kNdTaaFvComputeModules; ++m) {
    g.cs[m] = ui::vulkan::util::CreateShaderModule(vd, words[m], bytes[m]);
    if (!g.cs[m]) return fail("variant shader module");
  }
  g.cs_cmp = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaFullOracleCsSpv,
                                                  sizeof(::quest_nd::kNdTaaFullOracleCsSpv));
  if (!g.cs_cmp) return fail("oracle shader module");
  // the variant: 0 depth + nearest sampler, 1 scene, 2 history + linear sampler, 3 history depth + nearest sampler,
  // 4 history out, 5 history-depth out, 6 display (today's bindings; 0 / 3 combined for texelFetch / gather)
  const VkDescriptorType kV[7] = {
      VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
      VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
      VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
      VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
  // the compare: 0..2 the reference planes, 3..5 the variant's, 6 the result words
  const VkDescriptorType kC[7] = {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
  for (uint32_t k = 0; k < 2; ++k) {
    std::array<VkDescriptorSetLayoutBinding, 7> b{};
    for (uint32_t i = 0; i < 7; ++i) {
      b[i].binding = i;
      b[i].descriptorType = k ? kC[i] : kV[i];
      b[i].descriptorCount = 1;
      b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set_info.bindingCount = 7;
    set_info.pBindings = b.data();
    VkDescriptorSetLayout& sl = k ? g.cmp_set_layout : g.set_layout;
    if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &sl) != VK_SUCCESS) {
      sl = VK_NULL_HANDLE;
      return fail("set layout");
    }
    VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, k ? 16u : uint32_t(sizeof(NdTaaResolvePush))};
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = 1;
    layout_info.pSetLayouts = &sl;
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &push;
    VkPipelineLayout& pl = k ? g.cmp_layout : g.layout;
    if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &pl) != VK_SUCCESS) {
      pl = VK_NULL_HANDLE;
      return fail("pipeline layout");
    }
  }
  // sets: variant (real) 4 + variant (shadow) 4 + today's layout (shadow) 4 + compare 4
  const std::array<VkDescriptorPoolSize, 4> sizes{{{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 8 * 1 + 4 * 3},
                                                   {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8 * 3 + 4 * 1},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 8 * 3 + 4 * 3 + 4 * 6},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4}}};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = kTaaFullVSets;
  pool_info.poolSizeCount = uint32_t(sizes.size());
  pool_info.pPoolSizes = sizes.data();
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &g.pool) != VK_SUCCESS) {
    g.pool = VK_NULL_HANDLE;
    return fail("descriptor pool");
  }
  return true;  // (the sets: TaaFullVAllocSets, which needs today's set layout)
}

bool TaaFullVAllocSets(TaaFullVGpu& g, VkDescriptorSetLayout today_layout) {
  const auto& dfn = g.device->functions();
  const VkDevice device = g.device->device();
  const VkDescriptorSetLayout layouts[4] = {g.set_layout, g.set_layout, g.set_layout, g.set_layout};
  const VkDescriptorSetLayout tlayouts[4] = {today_layout, today_layout, today_layout, today_layout};
  const VkDescriptorSetLayout clayouts[4] = {g.cmp_set_layout, g.cmp_set_layout, g.cmp_set_layout, g.cmp_set_layout};
  const VkDescriptorSetLayout* which[4] = {layouts, layouts, tlayouts, clayouts};
  VkDescriptorSet* out[4] = {&g.sets[0][0], &g.osets[0][0], &g.tsets[0][0], &g.csets[0][0]};
  for (uint32_t k = 0; k < 4; ++k) {
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = g.pool;
    allocate.descriptorSetCount = 4;
    allocate.pSetLayouts = which[k];
    if (dfn.vkAllocateDescriptorSets(device, &allocate, out[k]) != VK_SUCCESS) {
      NdLog("taa: FULL variant / oracle refused: descriptor sets (today's FULL module runs)");
      return false;
    }
  }
  VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  info.stage.module = g.cs_cmp;
  info.stage.pName = "main";
  info.layout = g.cmp_layout;
  if (QuestNdCreateCompute(dfn.vkCreateComputePipelines, device, &info, &g.cmp_pipe) != VK_SUCCESS) {
    g.cmp_pipe = VK_NULL_HANDLE;
    NdLog("taa: FULL oracle compare pipeline FAILED (the oracle stays off)");
  }
  g.ok = true;
  NdLog(fmt::format("taa: FULL variant module ready (exact variants; maxComputeSharedMemorySize {} B, the shared "
                    "variants need {} B)",
                    g.max_shared, kNdTaaFvSharedBytes));
  return true;
}

// Init + sets once (a failure is final for the launch: today's module runs).
bool TaaFullVReady(TaaFullVGpu& g, const ui::vulkan::VulkanDevice* vd, VkDescriptorSetLayout today_layout) {
  if (g.ok) return true;
  if (g.tried) return false;
  if (!TaaFullVInit(g, vd)) return false;
  return TaaFullVAllocSets(g, today_layout);
}

// ---- section 13.A S8 (bit 512) -------------------------------------------------------------------------------------
// The S8 objects (after TaaFullVReady): the S8 module (nd_taa_full_x_spv.h kNdTaaFullXS8CsSpv) with its set layout -
// today's 7 variant bindings (binding 6 now the RGBA8 apply image: the same descriptor type) + 7 the half -> unorm8
// table (a storage buffer, always bound: statically used) - and pipeline layout (today's push block); the S8 probe
// (nd_taa_s8_probe.comp: 0 values, 1 RGBA16F store image, 2 RGBA8 conversion image, 3 the table; 2 modes); O-TGT
// (nd_taa_tgt_oracle.comp: 0 the eye target sampled, 1 S' (storage), 2 the result words; 16 B push). A failure is
// final for the launch (S8 refused gpu: the frame runs the mask without 512 - nd_taa.inc).
bool TaaFullS8Init(TaaFullVGpu& g) {
  if (g.xtried) return g.xok;
  g.xtried = true;
  if (!g.ok || !::quest_nd::kNdTaaFullXSpvValid) return false;
  const ui::vulkan::VulkanDevice* const vd = g.device;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  const auto fail = [&](const char* why) {
    NdLog(fmt::format("taa: FULL S8 refused: {} (the mask without 512 runs)", why));
    return false;
  };
  g.xcs = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaFullXS8CsSpv, sizeof(::quest_nd::kNdTaaFullXS8CsSpv));
  g.probe_cs =
      ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaS8ProbeCsSpv, sizeof(::quest_nd::kNdTaaS8ProbeCsSpv));
  g.tgt_cs =
      ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaTgtOracleCsSpv, sizeof(::quest_nd::kNdTaaTgtOracleCsSpv));
  if (!g.xcs || !g.probe_cs || !g.tgt_cs) return fail("shader modules");
  constexpr VkDescriptorType kCis = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSi = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                             kSt = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSb = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  // (section 13.B: binding 8 = the ZW wave counters - the ZW modules only; the S8 module does not declare it)
  const VkDescriptorType kX[9] = {kCis, kSi, kCis, kCis, kSt, kSt, kSt, kSb, kSb};
  const VkDescriptorType kP[4] = {kSb, kSt, kSt, kSb};
  const VkDescriptorType kT[3] = {kSi, kSt, kSb};
  const VkDescriptorType* types[3] = {kX, kP, kT};
  const uint32_t counts[3] = {9, 4, 3};
  const uint32_t push_bytes[3] = {uint32_t(sizeof(NdTaaResolvePush)), 0u, 16u};
  VkDescriptorSetLayout* sls[3] = {&g.xset_layout, &g.probe_set_layout, &g.tgt_set_layout};
  VkPipelineLayout* pls[3] = {&g.xlayout, &g.probe_layout, &g.tgt_layout};
  for (uint32_t k = 0; k < 3; ++k) {
    std::array<VkDescriptorSetLayoutBinding, 9> b{};
    for (uint32_t i = 0; i < counts[k]; ++i) {
      b[i].binding = i;
      b[i].descriptorType = types[k][i];
      b[i].descriptorCount = 1;
      b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set_info.bindingCount = counts[k];
    set_info.pBindings = b.data();
    if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, sls[k]) != VK_SUCCESS) {
      *sls[k] = VK_NULL_HANDLE;
      return fail("set layout");
    }
    VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, push_bytes[k]};
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = 1;
    layout_info.pSetLayouts = sls[k];
    layout_info.pushConstantRangeCount = push_bytes[k] ? 1u : 0u;
    layout_info.pPushConstantRanges = &push;
    if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, pls[k]) != VK_SUCCESS) {
      *pls[k] = VK_NULL_HANDLE;
      return fail("pipeline layout");
    }
  }
  // sets: S8 / ZW real 4 + S8 / ZW shadow 4 + O-TGT 4 + the probe 1 (13.B: + binding 8 of the 8 S8 / ZW sets)
  const std::array<VkDescriptorPoolSize, 4> sizes{
      {{kCis, 8 * 3}, {kSi, 8 * 1 + 4}, {kSt, 8 * 3 + 4 + 2}, {kSb, 8 + 4 + 2 + 8}}};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 13;
  pool_info.poolSizeCount = uint32_t(sizes.size());
  pool_info.pPoolSizes = sizes.data();
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &g.xpool) != VK_SUCCESS) {
    g.xpool = VK_NULL_HANDLE;
    return fail("descriptor pool");
  }
  VkDescriptorSet* outs[3] = {&g.xsets[0][0], &g.xosets[0][0], &g.tgtsets[0][0]};
  for (uint32_t k = 0; k < 3; ++k) {
    const VkDescriptorSetLayout l = k < 2 ? g.xset_layout : g.tgt_set_layout;
    const VkDescriptorSetLayout layouts[4] = {l, l, l, l};
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = g.xpool;
    allocate.descriptorSetCount = 4;
    allocate.pSetLayouts = layouts;
    if (dfn.vkAllocateDescriptorSets(device, &allocate, outs[k]) != VK_SUCCESS) return fail("descriptor sets");
  }
  {
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = g.xpool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &g.probe_set_layout;
    if (dfn.vkAllocateDescriptorSets(device, &allocate, &g.probe_set) != VK_SUCCESS) return fail("probe set");
  }
  VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  info.stage.module = g.tgt_cs;
  info.stage.pName = "main";
  info.layout = g.tgt_layout;
  if (dfn.vkCreateComputePipelines(device, g.cache, 1, &info, nullptr, &g.tgt_pipe) != VK_SUCCESS) {
    g.tgt_pipe = VK_NULL_HANDLE;
    return fail("O-TGT pipeline");
  }
  g.xok = true;
  NdLog(fmt::format("taa: FULL S8 objects ready (S8 module {} words, probe {} words, O-TGT {} words)",
                    sizeof(::quest_nd::kNdTaaFullXS8CsSpv) / 4, sizeof(::quest_nd::kNdTaaS8ProbeCsSpv) / 4,
                    sizeof(::quest_nd::kNdTaaTgtOracleCsSpv) / 4));
  return true;
}

// The probe's pipeline of `mode` (0 the RGBA16F store, 1 the S8 conversion with the phase-1 rule: spec 7 / 8).
VkPipeline TaaFullS8ProbePipeline(TaaFullVGpu& g, uint32_t mode) {
  if (g.probe_pipe[mode]) return g.probe_pipe[mode];
  const VkSpecializationMapEntry entries[4] = {
      {0, 0, 4}, {kNdTaaFvSpecNeg2, 4, 4}, {kNdTaaFvSpecS8Half, 8, 4}, {kNdTaaFvSpecS8Unorm, 12, 4}};
  const uint32_t data[4] = {mode, VK_FALSE, g.s8_half < 0 ? 0u : uint32_t(g.s8_half),
                            g.s8_unorm < 0 ? 0u : uint32_t(g.s8_unorm)};
  const VkSpecializationInfo spec{4, entries, sizeof(data), data};
  VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  info.stage.module = g.probe_cs;
  info.stage.pName = "main";
  info.stage.pSpecializationInfo = &spec;
  info.layout = g.probe_layout;
  const auto& dfn = g.device->functions();
  if (dfn.vkCreateComputePipelines(g.device->device(), g.cache, 1, &info, nullptr, &g.probe_pipe[mode]) != VK_SUCCESS)
    g.probe_pipe[mode] = VK_NULL_HANDLE;
  return g.probe_pipe[mode];
}

// One image (2D, 1 mip) of the S8 objects + one view per layer (views may be null: no view); false: nothing left.
bool TaaFullS8Image(const ui::vulkan::VulkanDevice* vd, VkFormat format, uint32_t w, uint32_t h, uint32_t layers,
                    VkImageUsageFlags usage, VkImage& image, VkDeviceMemory& memory, VkImageView* views) {
  const auto& dfn = vd->functions();
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {w, h, 1};
  info.mipLevels = 1;
  info.arrayLayers = layers;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = usage;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (!ui::vulkan::util::CreateDedicatedAllocationImage(vd, info, ui::vulkan::util::MemoryPurpose::kDeviceLocal, image,
                                                        memory)) {
    image = VK_NULL_HANDLE;
    memory = VK_NULL_HANDLE;
    return false;
  }
  bool ok = true;
  for (uint32_t l = 0; l < layers && views; ++l) {
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, l, 1);
    if (dfn.vkCreateImageView(vd->device(), &vi, nullptr, &views[l]) != VK_SUCCESS) {
      views[l] = VK_NULL_HANDLE;
      ok = false;
    }
  }
  if (!ok) {
    for (uint32_t l = 0; l < layers; ++l) {
      if (views[l]) dfn.vkDestroyImageView(vd->device(), views[l], nullptr);
      views[l] = VK_NULL_HANDLE;
    }
    dfn.vkDestroyImage(vd->device(), image, nullptr);
    dfn.vkFreeMemory(vd->device(), memory, nullptr);
    image = VK_NULL_HANDLE;
    memory = VK_NULL_HANDLE;
  }
  return ok;
}
void TaaFullS8KillImage(const ui::vulkan::VulkanDevice* vd, VkImage& image, VkDeviceMemory& memory, VkImageView* views,
                        uint32_t layers) {
  if (!vd) return;
  const auto& dfn = vd->functions();
  for (uint32_t l = 0; l < layers && views; ++l) {
    if (views[l]) dfn.vkDestroyImageView(vd->device(), views[l], nullptr);
    views[l] = VK_NULL_HANDLE;
  }
  if (image) dfn.vkDestroyImage(vd->device(), image, nullptr);  // (an eye image's twin: the stereo layer's doomed list)
  if (memory) dfn.vkFreeMemory(vd->device(), memory, nullptr);
  image = VK_NULL_HANDLE;
  memory = VK_NULL_HANDLE;
}
// The probe's images (the RGBA8 transfer destinations with the eye target's usage: the same class - UBWC - as the
// target; never eye images: not the eye size). This is a COPY of the usage
// VulkanPresenter::GuestOutputImage::EnsureEyeCompanion gives the eye target (vulkan_presenter.cpp); the companion is
// CONCURRENT (graphics + native offscreen queue families) when it is shared with the native queue, the probe's images
// are always EXCLUSIVE - the probe may then price another layout class than the target's. The probe line logs both
// (taa-s8-probe images ...); what proves the transfer on the real target is the transfer check (taa-xfer, 13.C), not
// the probe.
constexpr VkImageUsageFlags kTaaS8TargetUsage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
bool TaaFullS8ProbeImages(TaaFullVGpu& g) {
  if (g.pimg[0]) return true;
  const VkFormat f16 = VK_FORMAT_R16G16B16A16_SFLOAT, f8 = VK_FORMAT_R8G8B8A8_UNORM;
  const VkFormat formats[7] = {f16, f8, f16, f8, f8, f8, f8};
  const uint32_t ws[7] = {kNdTaaS8TableW, kNdTaaS8TileW, kNdTaaS8ProbeW, kNdTaaS8ProbeW,
                          kNdTaaS8ProbeW, kNdTaaS8ProbeW, kNdTaaS8ProbeW};
  const uint32_t hs[7] = {kNdTaaS8TableH, kNdTaaS8TileH, kNdTaaS8ProbeH, kNdTaaS8ProbeH,
                          kNdTaaS8ProbeH, kNdTaaS8ProbeH, kNdTaaS8ProbeH};
  // (2: the display's usage today + the readback; 4: the apply image's usage + the readback)
  const VkImageUsageFlags usages[7] = {VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                       kTaaS8TargetUsage,
                                       VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                       kTaaS8TargetUsage,
                                       VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                       kTaaS8TargetUsage,
                                       kTaaS8TargetUsage};
  for (uint32_t i = 0; i < 7; ++i) {
    const bool view = i == 2 || i == 4;
    if (!TaaFullS8Image(g.device, formats[i], ws[i], hs[i], 1, usages[i], g.pimg[i], g.pmem[i],
                        view ? &g.pview[i] : nullptr)) {
      for (uint32_t k = 0; k < 7; ++k) TaaFullS8KillImage(g.device, g.pimg[k], g.pmem[k], &g.pview[k], 1);
      return false;
    }
  }
  NdLog(fmt::format("taa-s8-probe images: target-class usage {:x} sharing EXCLUSIVE (a copy of the eye companion's "
                    "usage; the companion is CONCURRENT when shared with the native offscreen queue - the transfer "
                    "check taa-xfer proves the real target)",
                    uint32_t(kTaaS8TargetUsage)));
  return true;
}
void TaaFullS8ProbeRelease(TaaFullVGpu& g) {
  for (uint32_t k = 0; k < 7; ++k) TaaFullS8KillImage(g.device, g.pimg[k], g.pmem[k], &g.pview[k], 1);
}
// S at the eye size (an eye image: the wrapped vkCreateImage makes its twin). Another size: refused (s8_img) until
// TaaFrameStart released it (kTaaReleaseAfterOff frames: its last reader has completed).
bool TaaFullS8EnsureApply(TaaFullVGpu& g, uint32_t width, uint32_t height) {
  if (g.s8_img) return g.s8_w == width && g.s8_h == height;
  if (g.s8_img_failed) return false;
  if (!TaaFullS8Image(g.device, VK_FORMAT_R8G8B8A8_UNORM, width, height, 1,
                      VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, g.s8_img, g.s8_mem, &g.s8_view)) {
    g.s8_img_failed = true;
    NdLog(fmt::format("taa: FULL S8 apply image {}x{} FAILED (S8 refused s8_img for this launch)", width, height));
    return false;
  }
  g.s8_w = width;
  g.s8_h = height;
  NdLog(fmt::format("taa: FULL S8 apply image {}x{} ({} MB + the twin)", width, height,
                    (uint64_t(width) * height * 4) >> 20));
  return true;
}
// S': 2 layers RGBA8 STORAGE (never an eye image), released with the oracle's shadow set.
bool TaaFullS8EnsureShadow(TaaFullVGpu& g, uint32_t width, uint32_t height) {
  if (g.s8_simg && g.s8_sw == width && g.s8_sh == height) return true;
  if (g.s8_shadow_failed || g.s8_simg) return false;  // (another size: released with the shadow set first)
  if (!TaaFullS8Image(g.device, VK_FORMAT_R8G8B8A8_UNORM, width, height, 2, VK_IMAGE_USAGE_STORAGE_BIT, g.s8_simg,
                      g.s8_smem, g.s8_sview)) {
    g.s8_shadow_failed = true;
    NdLog(fmt::format("taa: FULL S8 shadow image {}x{} FAILED (the S8 oracle stays off for this launch)", width,
                      height));
    return false;
  }
  g.s8_sw = width;
  g.s8_sh = height;
  return true;
}
// ---- section 13.B ZW (bit 1024) ------------------------------------------------------------------------------------
// The device check (after TaaFullVReady; once per launch, when 1024 is first asked): subgroup BASIC | VOTE | ARITHMETIC
// in the compute stage (nd_taa_full_v_logic.h NdTaaZwSubgroupOk), else ZW is refused zw_subgroup for the launch and no
// ZW object is ever created. Returns the launch's ZW refusal (kNdTaaFvRCount = none).
uint32_t TaaFullZwCheck(TaaFullVGpu& g) {
  if (g.zchecked || !g.device) return g.zchecked ? g.zw_refuse : uint32_t(kNdTaaFvRCount);
  g.zchecked = true;
  const auto& ifn = g.device->vulkan_instance()->functions();
  VkPhysicalDeviceSubgroupProperties sub{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
  VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
  props2.pNext = &sub;
  if (ifn.vkGetPhysicalDeviceProperties2) ifn.vkGetPhysicalDeviceProperties2(g.device->physical_device(), &props2);
  g.zw_stages = sub.supportedStages;
  g.zw_ops = sub.supportedOperations;
  g.zw_dev = sub.subgroupSize;
  if (!NdTaaZwSubgroupOk(g.zw_stages, g.zw_ops)) {
    g.zw_refuse = kNdTaaFvRZwSubgroup;
    NdLog(fmt::format("taa: FULL ZW refused zw_subgroup for this launch (stages 0x{:x}, operations 0x{:x}: compute + "
                      "basic / vote / arithmetic needed; the mask without 1024 runs)",
                      g.zw_stages, g.zw_ops));
  } else {
    NdLog(fmt::format("taa: FULL ZW device check ok (stages 0x{:x}, operations 0x{:x}, subgroupSize {})", g.zw_stages,
                      g.zw_ops, g.zw_dev));
  }
  return g.zw_refuse;
}
// The ZW modules 7 / 8 (nd_taa_full_x_spv.h), after TaaFullS8Init (their set layout); a failure is final (gpu).
bool TaaFullZwModules(TaaFullVGpu& g) {
  if (g.ztried) return g.zok;
  g.ztried = true;
  if (!g.xok || !::quest_nd::kNdTaaFullXSpvValid) return false;
  g.zcs[0] = ui::vulkan::util::CreateShaderModule(g.device, ::quest_nd::kNdTaaFullXZwCsSpv,
                                                  sizeof(::quest_nd::kNdTaaFullXZwCsSpv));
  g.zcs[1] = ui::vulkan::util::CreateShaderModule(g.device, ::quest_nd::kNdTaaFullXS8ZwCsSpv,
                                                  sizeof(::quest_nd::kNdTaaFullXS8ZwCsSpv));
  g.zok = g.zcs[0] && g.zcs[1];
  NdLog(g.zok ? fmt::format("taa: FULL ZW modules ready (ZW {} words, S8 + ZW {} words)",
                            sizeof(::quest_nd::kNdTaaFullXZwCsSpv) / 4, sizeof(::quest_nd::kNdTaaFullXS8ZwCsSpv) / 4)
              : std::string("taa: FULL ZW modules FAILED (refused gpu: today's module runs)"));
  return g.zok;
}
// The subgroup size the driver compiled the ZW pipeline for (VK_KHR_pipeline_executable_properties, the device's
// pipelineExecutableInfo feature - as native_pipeline_stats.h; no capture flag is needed for the properties); 0 when the
// device does not report it.
uint32_t TaaFullZwPipeWave(const TaaFullVGpu& g, VkPipeline p) {
  if (!p || !g.device || !g.device->pipeline_statistics_enabled()) return 0;
  const auto& ifn = g.device->vulkan_instance()->functions();
  const auto props = reinterpret_cast<PFN_vkGetPipelineExecutablePropertiesKHR>(
      ifn.vkGetDeviceProcAddr(g.device->device(), "vkGetPipelineExecutablePropertiesKHR"));
  if (!props) return 0;
  VkPipelineInfoKHR info{VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR};
  info.pipeline = p;
  uint32_t count = 0;
  if (props(g.device->device(), &info, &count, nullptr) != VK_SUCCESS || !count) return 0;
  std::vector<VkPipelineExecutablePropertiesKHR> ex(count, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR});
  if (props(g.device->device(), &info, &count, ex.data()) != VK_SUCCESS) return 0;
  for (uint32_t i = 0; i < count; ++i)
    if (ex[i].stages & VK_SHADER_STAGE_COMPUTE_BIT) return ex[i].subgroupSize;
  return 0;
}

// The compute pipeline of an S8 / ZW key: module 6 (S8), 7 (ZW) or 8 (S8 + ZW), the S8 objects' layout, spec ids 0..5 /
// 10 / 11 as every key + 6 neg2, 7 / 8 the probe's rule (fixed for the launch once the probe accepted it; S8 pipelines
// are created only after that); a ZW key also 9 the ZW neg2 and 12 the mutant (0: the renderer never sets one). An
// S8-only key passes exactly the entries it passed before section 13.B.
VkPipeline TaaFullXPipeline(TaaFullVGpu& g, uint32_t key) {
  const uint32_t n = key & kNdTaaFvMax;
  const bool zw = NdTaaFullVZw(n), s8 = NdTaaFullVS8(n);
  const NdTaaFullVSpec s = NdTaaFullVSpecOf(key, uint32_t(std::max(g.s8_half, 0)), uint32_t(std::max(g.s8_unorm, 0)));
  constexpr uint32_t kMax = kNdTaaFvSpecBools + 2 + kNdTaaFvSpecX;
  VkSpecializationMapEntry entries[kMax];
  uint32_t data[kMax];
  for (uint32_t i = 0; i < kNdTaaFvSpecBools; ++i) {
    entries[i] = {i, i * 4u, 4u};
    data[i] = s.b[i] ? VK_TRUE : VK_FALSE;
  }
  const uint32_t ids[2 + kNdTaaFvSpecX] = {kNdTaaFvSpecLocalX, kNdTaaFvSpecLocalY, kNdTaaFvSpecNeg2,
                                           kNdTaaFvSpecS8Half, kNdTaaFvSpecS8Unorm, kNdTaaFvSpecZwNeg2,
                                           kNdTaaFvSpecZwMutant};
  const uint32_t vals[2 + kNdTaaFvSpecX] = {s.local_x,  s.local_y, s.neg2 ? uint32_t(VK_TRUE) : uint32_t(VK_FALSE),
                                            s.s8_half,  s.s8_unorm,
                                            s.zw_neg2 ? uint32_t(VK_TRUE) : uint32_t(VK_FALSE), s.zw_mutant};
  const uint32_t extra = zw ? 2u + kNdTaaFvSpecX : 2u + 3u;  // (S8 only: the ids 10, 11, 6, 7, 8 as in 13.A)
  for (uint32_t i = 0; i < extra; ++i) {
    entries[kNdTaaFvSpecBools + i] = {ids[i], (kNdTaaFvSpecBools + i) * 4u, 4u};
    data[kNdTaaFvSpecBools + i] = vals[i];
  }
  const VkSpecializationInfo spec{kNdTaaFvSpecBools + extra, entries, (kNdTaaFvSpecBools + extra) * 4u, data};
  VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  info.stage.module = zw ? g.zcs[s8 ? 1 : 0] : g.xcs;
  info.stage.pName = "main";
  info.stage.pSpecializationInfo = &spec;
  info.layout = g.xlayout;
  VkPipeline p = VK_NULL_HANDLE;
  const auto& dfn = g.device->functions();
  if (!info.stage.module ||
      QuestNdCreateCompute(dfn.vkCreateComputePipelines, g.device->device(), &info, &p) != VK_SUCCESS)
    return VK_NULL_HANDLE;
  if (s8)
    NdLog(fmt::format("taa: FULL S8 {} ready (workgroup {}x{}, half {} unorm {})", NdTaaFullVName(key), s.local_x,
                      s.local_y, kNdTaaS8HalfNames[std::min<uint32_t>(s.s8_half, kNdTaaS8HalfRules - 1)],
                      kNdTaaS8UNames[std::min<uint32_t>(s.s8_unorm, kNdTaaS8URules - 1)]));
  if (zw) {
    g.zw_pipe = TaaFullZwPipeWave(g, p);
    NdLog(fmt::format("taa: FULL ZW {} ready (workgroup {}x{}, module {}, pipeline subgroup size {})",
                      NdTaaFullVName(key), s.local_x, s.local_y, NdTaaFullVModule(n),
                      g.zw_pipe ? std::to_string(g.zw_pipe) : std::string("not reported")));
  }
  return p;
}

// ---- V6 (bit 256) ------------------------------------------------------------------------------------------------
// RGBA16F and R32F as colour attachments (optimal tiling): asked once per launch, on the first V6 / image-class use.
bool TaaFullVFragFormats(TaaFullVGpu& g, const ui::vulkan::VulkanDevice* vd) {
  if (g.fmt_state >= 0) return g.fmt_state == 1;
  if (!vd) return false;
  const auto& ifn = vd->vulkan_instance()->functions();
  bool ok = true;
  for (VkFormat f : {VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32_SFLOAT}) {
    VkFormatProperties fp{};
    ifn.vkGetPhysicalDeviceFormatProperties(vd->physical_device(), f, &fp);
    ok = ok && (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) != 0;
  }
  g.fmt_state = ok ? 1 : 0;
  if (!ok) NdLog("taa: FULL V6 refused: RGBA16F / R32F are no colour attachments here (frag_fmt; today's module runs)");
  return ok;
}

// The V6 objects (after TaaFullVReady): the VS (the full-screen triangle) and the two fragment modules, the set
// layout (0 depth + nearest, 1 scene, 2 history + linear, 3 history depth + nearest: the variant's bindings 0..3, the
// fragment stage), the pipeline layout (today's push block, fragment stage), the frag-out probe (compute: 3 storage
// images + the result words) and the sets of both. A failure is final for the launch (refused gpu: today's module).
bool TaaFullVFragInit(TaaFullVGpu& g) {
  if (g.ftried) return g.fok;
  g.ftried = true;
  if (!g.ok || !::quest_nd::kNdTaaFullFragSpvValid || !::quest_nd::kNdTaaDirectSpvValid) return false;
  const ui::vulkan::VulkanDevice* const vd = g.device;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  const auto fail = [&](const char* why) {
    NdLog(fmt::format("taa: FULL V6 refused: {} (today's FULL module runs)", why));
    return false;
  };
  g.fvs = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaDirectVsSpv, sizeof(::quest_nd::kNdTaaDirectVsSpv));
  g.ffs[0] = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaFullFragPreciseFsSpv,
                                                  sizeof(::quest_nd::kNdTaaFullFragPreciseFsSpv));
  g.ffs[1] = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaFullFragPlainFsSpv,
                                                  sizeof(::quest_nd::kNdTaaFullFragPlainFsSpv));
  g.fout_cs = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaFullFragOutCsSpv,
                                                   sizeof(::quest_nd::kNdTaaFullFragOutCsSpv));
  if (!g.fvs || !g.ffs[0] || !g.ffs[1] || !g.fout_cs) return fail("shader modules");
  const VkDescriptorType kF[4] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER};
  const VkDescriptorType kO[4] = {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
  for (uint32_t k = 0; k < 2; ++k) {
    std::array<VkDescriptorSetLayoutBinding, 4> b{};
    for (uint32_t i = 0; i < 4; ++i) {
      b[i].binding = i;
      b[i].descriptorType = k ? kO[i] : kF[i];
      b[i].descriptorCount = 1;
      b[i].stageFlags = k ? VK_SHADER_STAGE_COMPUTE_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set_info.bindingCount = 4;
    set_info.pBindings = b.data();
    VkDescriptorSetLayout& sl = k ? g.fout_set_layout : g.fset_layout;
    if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &sl) != VK_SUCCESS) {
      sl = VK_NULL_HANDLE;
      return fail("set layout");
    }
    VkPushConstantRange push{k ? VkShaderStageFlags(VK_SHADER_STAGE_COMPUTE_BIT)
                               : VkShaderStageFlags(VK_SHADER_STAGE_FRAGMENT_BIT),
                             0, k ? 32u : uint32_t(sizeof(NdTaaResolvePush))};
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = 1;
    layout_info.pSetLayouts = &sl;
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &push;
    VkPipelineLayout& pl = k ? g.fout_layout : g.flayout;
    if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &pl) != VK_SUCCESS) {
      pl = VK_NULL_HANDLE;
      return fail("pipeline layout");
    }
  }
  const std::array<VkDescriptorPoolSize, 4> sizes{{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 * 3},
                                                   {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4 * 3},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4}}};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 8;
  pool_info.poolSizeCount = uint32_t(sizes.size());
  pool_info.pPoolSizes = sizes.data();
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &g.fpool) != VK_SUCCESS) {
    g.fpool = VK_NULL_HANDLE;
    return fail("descriptor pool");
  }
  for (uint32_t k = 0; k < 2; ++k) {
    const VkDescriptorSetLayout l = k ? g.fout_set_layout : g.fset_layout;
    const VkDescriptorSetLayout layouts[4] = {l, l, l, l};
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = g.fpool;
    allocate.descriptorSetCount = 4;
    allocate.pSetLayouts = layouts;
    if (dfn.vkAllocateDescriptorSets(device, &allocate, k ? &g.foutsets[0][0] : &g.fsets[0][0]) != VK_SUCCESS)
      return fail("descriptor sets");
  }
  VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  info.stage.module = g.fout_cs;
  info.stage.pName = "main";
  info.layout = g.fout_layout;
  if (dfn.vkCreateComputePipelines(device, g.cache, 1, &info, nullptr, &g.fout_pipe) != VK_SUCCESS) {
    g.fout_pipe = VK_NULL_HANDLE;
    return fail("frag-out probe pipeline");
  }
  g.fok = true;
  NdLog(fmt::format("taa: FULL V6 objects ready (fragment pass: vs {} words, fs precise {} / plain {} words, frag-out "
                    "probe {} words)",
                    sizeof(::quest_nd::kNdTaaDirectVsSpv) / 4, sizeof(::quest_nd::kNdTaaFullFragPreciseFsSpv) / 4,
                    sizeof(::quest_nd::kNdTaaFullFragPlainFsSpv) / 4, sizeof(::quest_nd::kNdTaaFullFragOutCsSpv) / 4));
  return true;
}

// The graphics pipeline of a V6 key: the state (no vertex input, triangle list, no cull, no depth, dynamic viewport /
// scissor) with three colour attachments (RGBA16F history, R32F history depth, RGBA16F display), no blend, every
// component written (the compute module stores all four channels: the history's alpha = n, the display's alpha).
VkPipeline TaaFullVFragPipeline(TaaFullVGpu& g, uint32_t key, bool to_eye = false, bool cxq = false, bool cx9 = false) {
  const NdTaaFullVSpec s = NdTaaFullVSpecOf(key);
  VkSpecializationMapEntry entries[kNdTaaFvSpecBools];
  uint32_t data[kNdTaaFvSpecBools];
  for (uint32_t i = 0; i < kNdTaaFvSpecBools; ++i) {
    entries[i] = {i, i * 4u, 4u};
    data[i] = s.b[i] ? VK_TRUE : VK_FALSE;
  }
  const VkSpecializationInfo spec{kNdTaaFvSpecBools, entries, sizeof(data), data};
  VkPipelineShaderStageCreateInfo st[2]{};
  for (int i = 0; i < 2; ++i) {
    st[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    st[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
    st[i].module = i ? (cx9 ? g.c9mod : cxq ? g.cxq_mod[1] : g.ffs[NdTaaFullVModule(key & kNdTaaFvMax) == 4 ? 0 : 1]) : g.fvs;
    st[i].pName = "main";
  }
  st[1].pSpecializationInfo = &spec;
  VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo vps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  vps.viewportCount = vps.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rs.polygonMode = VK_POLYGON_MODE_FILL;
  rs.cullMode = VK_CULL_MODE_NONE;
  rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  rs.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  VkPipelineColorBlendAttachmentState cba[3]{};
  for (auto& a : cba) {
    a.blendEnable = VK_FALSE;
    a.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  }
  VkPipelineColorBlendStateCreateInfo cbs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  cbs.attachmentCount = 3;
  cbs.pAttachments = cba;
  const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dy.dynamicStateCount = 2;
  dy.pDynamicStates = dyn;
  VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  ri.colorAttachmentCount = 3;
  const VkFormat eye_formats[] = {kTaaFullFragFormats[0], kTaaFullFragFormats[1], VK_FORMAT_R8G8B8A8_UNORM};
  ri.pColorAttachmentFormats = to_eye ? eye_formats : kTaaFullFragFormats;
  VkGraphicsPipelineCreateInfo gi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  gi.pNext = &ri;
  gi.stageCount = 2;
  gi.pStages = st;
  gi.pVertexInputState = &vi;
  gi.pInputAssemblyState = &ia;
  gi.pViewportState = &vps;
  gi.pRasterizationState = &rs;
  gi.pMultisampleState = &ms;
  gi.pDepthStencilState = &ds;
  gi.pColorBlendState = &cbs;
  gi.pDynamicState = &dy;
  gi.layout = g.flayout;
  VkPipeline p = VK_NULL_HANDLE;
  const auto& dfn = g.device->functions();
  if (dfn.vkCreateGraphicsPipelines(g.device->device(), g.cache, 1, &gi, nullptr, &p) != VK_SUCCESS) {
    if (p) dfn.vkDestroyPipeline(g.device->device(), p, nullptr);
    return VK_NULL_HANDLE;
  }
  return p;
}

// CX9 -- only after both full-size gather flags and the existing 259 pipeline succeeded.
inline bool TaaCx9Key(uint32_t key,bool eye) {
  return key==259u || (!eye && key==(259u|kNdTaaFvNeg));
}
inline uint32_t TaaCx9Slot(uint32_t key,bool eye) {
  return eye ? 2u : uint32_t((key & kNdTaaFvNeg)!=0);
}
VkPipeline TaaCx9Pipe(TaaFullVGpu& g,uint32_t key,bool eye,uint32_t flags) {
  if (!g.device || !g.ok || !g.fvs || !g.ffs[1] || flags!=448u || !TaaCx9Key(key,eye)) return VK_NULL_HANDLE;
  const uint32_t n=TaaCx9Slot(key,eye);
  if (g.c9failed[n]) return VK_NULL_HANDLE;
  if (!g.c9pipe[n]) {
    if (!g.c9mod) {
      // Only changes the module inside the existing CX9 eligibility checks. Latch
      // once per process so that the cached pipelines cannot mix variants.
      static const bool use558=[]{
#if REX_PLATFORM_ANDROID
        char text[PROP_VALUE_MAX]{};
        return __system_property_get("debug.gta4.cx558arm",text)==1 && text[0]=='1' &&
               __system_property_get("debug.gta4.cx558",text)==1 && text[0]=='1';
#else
        return false;
#endif
      }();
      g.c9mod=use558 ? ui::vulkan::util::CreateShaderModule(g.device,cx558_frag,sizeof(cx558_frag))
                     : ui::vulkan::util::CreateShaderModule(g.device,cx9_frag,sizeof(cx9_frag));
      if(use558) NdLog(fmt::format("CX558 module 5fdb9eb6d0ac ok={}", g.c9mod?1:0));
    }
    if (g.c9mod) g.c9pipe[n]=TaaFullVFragPipeline(g,key,eye,false,true);
    if (!g.c9pipe[n]) g.c9failed[n]=true;
  }
  return g.c9pipe[n];
}

// The pipeline of a key (normalized mask | kNdTaaFvNeg), created on first use; null = refused (*why). A V6 key (256)
// gets a graphics pipeline (TaaFullVFragPipeline), every other key today's compute route.
bool TaaCxqReady(TaaFullVGpu& g, bool frag) {
  if (!g.device) return false;
  if (!g.cxq_checked) {
    const auto& ifn = g.device->vulkan_instance()->functions();
    VkPhysicalDeviceSubgroupProperties sub{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
    VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    props.pNext=&sub;
    if (ifn.vkGetPhysicalDeviceProperties2) ifn.vkGetPhysicalDeviceProperties2(g.device->physical_device(),&props);
    constexpr uint32_t need=VK_SUBGROUP_FEATURE_BASIC_BIT|VK_SUBGROUP_FEATURE_QUAD_BIT|VK_SUBGROUP_FEATURE_BALLOT_BIT;
    const bool ok=(sub.supportedOperations&need)==need && sub.subgroupSize>=4 && sub.subgroupSize<=128 && !(sub.subgroupSize&3u);
    g.cxq_ok[0]=ok && (sub.supportedStages&VK_SHADER_STAGE_COMPUTE_BIT) && (sub.supportedOperations&VK_SUBGROUP_FEATURE_VOTE_BIT);
    g.cxq_ok[1]=ok && (sub.supportedStages&VK_SHADER_STAGE_FRAGMENT_BIT);
    g.cxq_checked=true;
    NdLog(fmt::format("CXQ subgroup stages=0x{:x} ops=0x{:x} size={} cs={} fs={}",sub.supportedStages,sub.supportedOperations,sub.subgroupSize,g.cxq_ok[0],g.cxq_ok[1]));
  }
  const uint32_t n=frag?1u:0u;
  if (!g.cxq_ok[n]) return false;
  if (!g.cxq_mod[n]) g.cxq_mod[n]=ui::vulkan::util::CreateShaderModule(g.device,frag?quad_frag:quad_comp,frag?sizeof(quad_frag):sizeof(quad_comp));
  return g.cxq_mod[n]!=VK_NULL_HANDLE;
}
VkPipeline TaaFullVPipeline(TaaFullVGpu& g, uint32_t key, uint32_t* why, bool cxq=false, bool direct_eye=false) {
  if ((cxq && !TaaCxqKey(key)) || (direct_eye && (!cxq || key!=259u))) return VK_NULL_HANDLE;
  const uint32_t cslot=cxq ? TaaCxqSlot(key,direct_eye) : key;
  *why = kNdTaaFvRGpu;
  if (!g.ok || key >= kNdTaaFvKeys || !(key & kNdTaaFvMax)) return VK_NULL_HANDLE;
  // (section 13.B: a ZW refusal of the launch holds even for a pipeline already made - zw_wave is found after one)
  if (NdTaaFullVZw(key & kNdTaaFvMax) && g.zw_refuse < kNdTaaFvRCount) {
    *why = g.zw_refuse;
    return VK_NULL_HANDLE;
  }
  if (g.pipe[cslot]) return g.pipe[cslot];
  if (NdTaaFullVShared(key & kNdTaaFvMax) && !NdTaaFullVSharedFits(g.max_shared)) {
    *why = kNdTaaFvRShared;
    return VK_NULL_HANDLE;
  }
  if (g.pipe_failed[cslot]) return VK_NULL_HANDLE;
  if (cxq && !TaaCxqReady(g,NdTaaFullVFrag(key & kNdTaaFvMax))) {
    g.pipe_failed[cslot]=1;
    NdLog(fmt::format("CXQ device/module refused key={}",key));
    return VK_NULL_HANDLE;
  }
  // section 13.A S8 (its rule: the launch's probe verdict) / 13.B ZW (the device check passed): the X modules
  if (NdTaaFullVS8(key & kNdTaaFvMax) || NdTaaFullVZw(key & kNdTaaFvMax)) {
    const bool zw = NdTaaFullVZw(key & kNdTaaFvMax);
    if (!TaaFullS8Init(g)) return VK_NULL_HANDLE;
    if (NdTaaFullVS8(key & kNdTaaFvMax) && g.s8_state != kNdTaaS8RuleOk) return VK_NULL_HANDLE;
    if (zw) {
      const uint32_t r = TaaFullZwCheck(g);
      if (r < kNdTaaFvRCount) {
        *why = r;
        return VK_NULL_HANDLE;
      }
      if (!TaaFullZwModules(g)) return VK_NULL_HANDLE;
    }
    g.pipe[cslot] = TaaFullXPipeline(g, key);
    if (!g.pipe[cslot]) {
      g.pipe_failed[cslot] = 1;
      // (a failed X pipeline is latched in pipe_failed - every frame of this key then runs TODAY'S module, counted
      // vrefused[gpu] (an oracle-due frame: orefused[gpu]); not the mask without the bit)
      NdLog(fmt::format("taa: FULL {} {} pipeline FAILED (today's module runs every frame of this key for this "
                        "launch: vrefused[gpu] / orefused[gpu])",
                        zw ? "ZW" : "S8", NdTaaFullVName(key)));
      return VK_NULL_HANDLE;
    }
    if (zw) {  // the wave size the census priced (nd_taa_full_v_logic.h NdTaaZwWaveRefuse); the pipeline stays in pipe[]
      const uint32_t r = NdTaaZwWaveRefuse(g.zw_pipe);
      if (r < kNdTaaFvRCount) {
        g.zw_refuse = r;
        NdLog(fmt::format("taa: FULL ZW refused zw_wave for this launch (the pipeline's subgroup size {}, not {}; this "
                          "frame runs today's module, vrefused[zw_wave]; later frames the normalized mask without "
                          "1024, vrefused[zw_wave])",
                          g.zw_pipe, kNdTaaZwWave));
        *why = r;
        return VK_NULL_HANDLE;
      }
    }
    return g.pipe[cslot];
  }
  if (NdTaaFullVFrag(key & kNdTaaFvMax)) {
    if (!TaaFullVFragInit(g)) return VK_NULL_HANDLE;
    g.pipe[cslot] = TaaFullVFragPipeline(g,key,direct_eye,cxq);
    if (!g.pipe[cslot]) {
      g.pipe_failed[cslot] = 1;
      NdLog(fmt::format("taa: FULL V6 {} pipeline FAILED (today's module runs instead)", NdTaaFullVName(key)));
      return VK_NULL_HANDLE;
    }
    NdLog(fmt::format("taa: FULL V6 {} ready (fragment pass, module {})", NdTaaFullVName(key),
                      NdTaaFullVModule(key & kNdTaaFvMax)));
    return g.pipe[cslot];
  }
  const NdTaaFullVSpec s = NdTaaFullVSpecOf(key);
  VkSpecializationMapEntry entries[kNdTaaFvSpecBools + 2];
  uint32_t data[kNdTaaFvSpecBools + 2];
  for (uint32_t i = 0; i < kNdTaaFvSpecBools; ++i) {
    entries[i] = {i, i * 4u, 4u};
    data[i] = s.b[i] ? VK_TRUE : VK_FALSE;
  }
  entries[kNdTaaFvSpecBools] = {kNdTaaFvSpecLocalX, kNdTaaFvSpecBools * 4u, 4u};
  entries[kNdTaaFvSpecBools + 1] = {kNdTaaFvSpecLocalY, (kNdTaaFvSpecBools + 1) * 4u, 4u};
  data[kNdTaaFvSpecBools] = s.local_x;
  data[kNdTaaFvSpecBools + 1] = s.local_y;
  const VkSpecializationInfo spec{kNdTaaFvSpecBools + 2, entries, sizeof(data), data};
  VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  info.stage.module = cxq ? g.cxq_mod[0] : g.cs[NdTaaFullVModule(key & kNdTaaFvMax)];
  info.stage.pName = "main";
  info.stage.pSpecializationInfo = &spec;
  info.layout = g.layout;
  const auto& dfn = g.device->functions();
  if (QuestNdCreateCompute(dfn.vkCreateComputePipelines, g.device->device(), &info, &g.pipe[cslot]) != VK_SUCCESS) {
    g.pipe[cslot] = VK_NULL_HANDLE;
    g.pipe_failed[cslot] = 1;
    NdLog(fmt::format("taa: FULL variant {} pipeline FAILED (today's module runs instead)", NdTaaFullVName(key)));
    return VK_NULL_HANDLE;
  }
  NdLog(fmt::format("taa: FULL variant {} ready (workgroup {}x{}, module {})", NdTaaFullVName(key), s.local_x, s.local_y,
                    NdTaaFullVModule(key & kNdTaaFvMax)));
  return g.pipe[cslot];
}

void TaaFullVDestroyShadow(TaaFullVGpu& g) {
  if (!g.device) return;
  const auto& dfn = g.device->functions();
  const VkDevice device = g.device->device();
  for (uint32_t k = 0; k < 3; ++k) {
    for (uint32_t e = 0; e < 2; ++e) {
      if (g.sview[k][e]) dfn.vkDestroyImageView(device, g.sview[k][e], nullptr);
      g.sview[k][e] = VK_NULL_HANDLE;
    }
    if (g.simg[k]) dfn.vkDestroyImage(device, g.simg[k], nullptr);
    if (g.smem[k]) dfn.vkFreeMemory(device, g.smem[k], nullptr);
    g.simg[k] = VK_NULL_HANDLE;
    g.smem[k] = VK_NULL_HANDLE;
  }
  g.sw = g.sh = 0;
  TaaFullS8KillImage(g.device, g.s8_simg, g.s8_smem, g.s8_sview, 2);  // (section 13.A: S' goes with the shadow set)
  g.s8_sw = g.s8_sh = 0;
}

// The shadow set at the eye size (2-layer images: never eye images, no twins). A failure refuses the oracle for the
// launch (the frame runs without it). frag: a V6 key's oracle - the set needs COLOR_ATTACHMENT (the draw's attachments)
// and TRANSFER_DST (the marker clear of the frag-out probe); today's set (frag false) keeps today's usage. A set of
// the other usage is not replaced here (its last frame may still run): *usage_mismatch, and TaaFrameStart releases it
// kTaaReleaseAfterOff frames later (nd_taa.inc; the oracle is refused shadow_usage meanwhile).
bool TaaFullVEnsureShadow(TaaFullVGpu& g, uint32_t width, uint32_t height, bool frag = false,
                          bool* usage_mismatch = nullptr) {
  if (g.shadow_failed || !g.ok) return false;
  if (g.simg[0] && g.sfrag != frag && g.sw == width && g.sh == height) {
    if (usage_mismatch) *usage_mismatch = true;
    return false;
  }
  if (g.simg[0] && g.sw == width && g.sh == height) return true;
  TaaFullVDestroyShadow(g);
  const ui::vulkan::VulkanDevice* const vd = g.device;
  const auto& dfn = vd->functions();
  const VkFormat formats[3] = {VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32_SFLOAT};
  bool ok = true;
  for (uint32_t k = 0; k < 3 && ok; ++k) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = formats[k];
    info.extent = {width, height, 1};
    info.mipLevels = 1;
    info.arrayLayers = 2;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = frag ? VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT
                      : VK_IMAGE_USAGE_STORAGE_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!ui::vulkan::util::CreateDedicatedAllocationImage(vd, info, ui::vulkan::util::MemoryPurpose::kDeviceLocal,
                                                          g.simg[k], g.smem[k])) {
      g.simg[k] = VK_NULL_HANDLE;
      g.smem[k] = VK_NULL_HANDLE;
      ok = false;
      break;
    }
    for (uint32_t e = 0; e < 2 && ok; ++e) {
      VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
      vi.image = g.simg[k];
      vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
      vi.format = formats[k];
      vi.subresourceRange = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, e, 1);
      if (dfn.vkCreateImageView(vd->device(), &vi, nullptr, &g.sview[k][e]) != VK_SUCCESS) {
        g.sview[k][e] = VK_NULL_HANDLE;
        ok = false;
      }
    }
  }
  if (!ok) {
    TaaFullVDestroyShadow(g);
    g.shadow_failed = true;
    NdLog(fmt::format("taa: FULL oracle shadow set {}x{} FAILED (the oracle stays off for this launch)", width, height));
    return false;
  }
  g.sw = width;
  g.sh = height;
  g.sfrag = frag;
  NdLog(fmt::format("taa: FULL oracle shadow set {}x{} ({} MB, while gta4_quest_taa_full_oracle is on{})", width, height,
                    NdTaaOracleShadowBytes(width, height) >> 20, frag ? "; V6: + colour attachment" : ""));
  return true;
}

void TaaFullVRelease(TaaFullVGpu& g) {
  if (!g.device) return;
  TaaFullVDestroyShadow(g);
  const auto& dfn = g.device->functions();
  const VkDevice device = g.device->device();
  for (VkPipeline p : g.c9pipe) if (p) dfn.vkDestroyPipeline(device,p,nullptr);
  if (g.c9mod) dfn.vkDestroyShaderModule(device,g.c9mod,nullptr);
  for (VkPipeline p : g.pipe)
    if (p) dfn.vkDestroyPipeline(device, p, nullptr);
  if (g.cmp_pipe) dfn.vkDestroyPipeline(device, g.cmp_pipe, nullptr);
  if (g.pool) dfn.vkDestroyDescriptorPool(device, g.pool, nullptr);  // (frees the sets)
  if (g.layout) dfn.vkDestroyPipelineLayout(device, g.layout, nullptr);
  if (g.cmp_layout) dfn.vkDestroyPipelineLayout(device, g.cmp_layout, nullptr);
  if (g.set_layout) dfn.vkDestroyDescriptorSetLayout(device, g.set_layout, nullptr);
  if (g.cmp_set_layout) dfn.vkDestroyDescriptorSetLayout(device, g.cmp_set_layout, nullptr);
  for (VkShaderModule m : g.cxq_mod) if (m) dfn.vkDestroyShaderModule(device,m,nullptr);
  for (VkShaderModule m : g.cs)
    if (m) dfn.vkDestroyShaderModule(device, m, nullptr);
  if (g.cs_cmp) dfn.vkDestroyShaderModule(device, g.cs_cmp, nullptr);
  // V6 (its graphics pipelines are in pipe[] above)
  if (g.fout_pipe) dfn.vkDestroyPipeline(device, g.fout_pipe, nullptr);
  if (g.fpool) dfn.vkDestroyDescriptorPool(device, g.fpool, nullptr);
  if (g.flayout) dfn.vkDestroyPipelineLayout(device, g.flayout, nullptr);
  if (g.fout_layout) dfn.vkDestroyPipelineLayout(device, g.fout_layout, nullptr);
  if (g.fset_layout) dfn.vkDestroyDescriptorSetLayout(device, g.fset_layout, nullptr);
  if (g.fout_set_layout) dfn.vkDestroyDescriptorSetLayout(device, g.fout_set_layout, nullptr);
  for (VkShaderModule m : {g.fvs, g.ffs[0], g.ffs[1], g.fout_cs})
    if (m) dfn.vkDestroyShaderModule(device, m, nullptr);
  // section 13.A S8 (its pipelines are in pipe[] above; the probe's buffers are TaaState's)
  TaaFullS8ProbeRelease(g);
  TaaFullS8KillImage(g.device, g.s8_img, g.s8_mem, &g.s8_view, 1);
  TaaFullS8KillImage(g.device, g.s8_simg, g.s8_smem, g.s8_sview, 2);
  for (VkPipeline p : {g.tgt_pipe, g.probe_pipe[0], g.probe_pipe[1]})
    if (p) dfn.vkDestroyPipeline(device, p, nullptr);
  if (g.xpool) dfn.vkDestroyDescriptorPool(device, g.xpool, nullptr);
  for (VkPipelineLayout l : {g.xlayout, g.probe_layout, g.tgt_layout})
    if (l) dfn.vkDestroyPipelineLayout(device, l, nullptr);
  for (VkDescriptorSetLayout l : {g.xset_layout, g.probe_set_layout, g.tgt_set_layout})
    if (l) dfn.vkDestroyDescriptorSetLayout(device, l, nullptr);
  for (VkShaderModule m : {g.xcs, g.probe_cs, g.tgt_cs, g.zcs[0], g.zcs[1]})  // (13.B: the ZW modules too)
    if (m) dfn.vkDestroyShaderModule(device, m, nullptr);
  g = TaaFullVGpu{};
}

// The 5 s line's part (appended to "taa mode=..."): the active variant, the oracle's counters. Every key is new to
// that line (v* / o* prefixes): quest/tools/m35/taa_gate.py reads frames= / active= / tripped= / unacc= with the last
// match winning, so a repeated key would replace TAA's own (frames=0 from the oracle made every window INVALID
// inactive); stale= / gpu_us= / refused[ are not repeated either (quest/tools/m35/test_taa_gate_full_v.py).
std::string TaaFullVReport(const TaaFullVGpu& g) {
  std::string line = fmt::format(" full_v[vmask={} vrun={} vflags={} vframes={} vrefused[", g.mask,
                                 NdTaaFullVName(g.last_run), g.last_vflags, g.frames);
  for (uint32_t k = 0; k < kNdTaaFvRCount; ++k)
    if (g.refused[k]) line += fmt::format("{}{}:{}", line.back() == '[' ? "" : ",", kNdTaaFvRNames[k], g.refused[k]);
  line += fmt::format("]] full_oracle[oevery={} ovariant={} oframes={} osamples={} opass={} ofail={} olost={} ostale={} "
                      "osc={} owhole={} oreset={} omax={:g} ogpu_us={:.0f}/{:.0f} orefused[",
                      NdTaaFullOracleEvery(g.every), NdTaaFullVName(g.last_oracle_key), g.oracle_frames,
                      g.win.samples, g.win.pass, g.win.fail, g.win.lost, g.stale, g.win.shortcut, g.win.whole,
                      g.win.reset, double(g.win.max), g.gpu_n ? double(g.gpu_ns) / double(g.gpu_n) / 1000.0 : 0.0,
                      double(g.gpu_max_ns) / 1000.0);
  for (uint32_t k = 0; k < kNdTaaFoRCount; ++k)
    if (g.orefused[k]) line += fmt::format("{}{}:{}", line.back() == '[' ? "" : ",", kNdTaaFoRNames[k], g.orefused[k]);
  line += fmt::format("] olaunch={}/{}/{} olaunch_sc={} olaunch_whole={} olaunch_reset={} oneg={}]", g.launch.pass,
                      g.launch.fail, g.launch.lost, g.launch.shortcut, g.launch.whole, g.launch.reset, g.neg ? 1 : 0);
  line += fmt::format(" cx9[mode={} ask={} base={} eye={} shadow={} neg={} miss={}]",
                      g.cx9,g.c9ask,g.c9base,g.c9eye,g.c9shadow,g.c9neg,g.c9miss);
  line += fmt::format(" cxq[mode={} stock={} base_eye={} cs={} fs={} eye={} shadow={} neg={} miss={}]",
                      g.cxq,g.qstock,g.qstock_eye,g.qcs,g.qfs,g.qeye,g.qshadow,g.qneg,g.qmiss);
  return line;
}
// Section 13.A's part of the 5 s line (appended after full_v / full_oracle / full_frag), only while S8 is in play (512
// asked, a probe started, S8 frames or O-TGT samples in the window): the probe's rule (half / unorm form) and state
// (pending / ok / none), its last verdict note, the S8 frames of the window (the real resolve was S8 + the transfer), of
// them by the blit, the s8_xfer switch, whether the probe proved the blit; O-TGT's eye samples that ran, PASS / FAIL,
// lost (never read or not run), the largest code difference, the reset-class samples, the launch's PASS / FAIL and the
// neg2 switch; the transfer check's eye samples (x*: samples / PASS / FAIL / lost / the largest code difference / the
// launch's PASS / FAIL). Every key is new to the line (s8* / t* / x* prefixes; quest/tools/m35/test_taa_gate_full_v.py
// checks).
std::string TaaFullS8Report(const TaaFullVGpu& g) {
  const bool asked = NdTaaFullVS8(NdTaaFullVNormalize(g.mask));
  if (!asked && g.probe_phase == 0 && !g.s8_frames && !g.tgt_win.samples && !g.tgt_win.lost && !g.xfer_win.samples &&
      !g.xfer_win.lost)
    return std::string();
  const char* state = g.s8_state == kNdTaaS8RuleOk ? "ok" : g.s8_state == kNdTaaS8RuleNone ? "none" : "pending";
  std::string rule = "-";
  if (g.s8_half >= 0 && g.s8_unorm >= 0)
    rule = fmt::format("{}/{}", kNdTaaS8HalfNames[g.s8_half], kNdTaaS8UNames[g.s8_unorm]);
  return fmt::format(" full_s8[s8rule={} s8state={} s8probe={} s8run={} s8xfer={} s8xfer_set={} s8blit_ok={}]"
                     " full_tgt[tsamples={} tpass={} tfail={} tlost={} tmax={} treset={} tlaunch={}/{} tneg2={}"
                     " xsamples={} xpass={} xfail={} xlost={} xmax={} xlaunch={}/{}]",
                     rule, state, g.probe_note, g.s8_frames, g.s8_xfer_frames, g.xfer, g.s8_blit_ok ? 1 : 0,
                     g.tgt_win.samples, g.tgt_win.pass, g.tgt_win.fail, g.tgt_win.lost, g.tgt_win.max, g.tgt_win.reset,
                     g.tgt_launch.pass, g.tgt_launch.fail, g.neg2 ? 1 : 0, g.xfer_win.samples, g.xfer_win.pass,
                     g.xfer_win.fail, g.xfer_win.lost, g.xfer_win.max, g.xfer_launch.pass, g.xfer_launch.fail);
}
// Section 13.B's part of the 5 s line (appended after full_s8 / full_tgt), only while ZW is in play (1024 asked, the
// device check ran, ZW frames or counter samples in the window): the device's subgroup stages / operations (hex), its
// default subgroup size, the ZW pipeline's (- not reported), the launch state (ok / zw_subgroup / zw_wave; - not
// checked), the ZW frames of the window, then per eye L/R from the O-FULL shadow runs' counters: the samples, the waves
// that took the fast side / all waves, the fast pixels / the pixels that voted, the zw pixels, the mixed waves, the
// lost / inconsistent samples; the OR of the waves' sizes (hex), the launch's fast / all waves and the neg2 switch;
// per eye the fast pixels with a history tap, the fp32 census (checked / differing / with another n_new) and the
// launch's census mismatches (wlmis: any > 0 = ZW is NOT exact on this device) (a ZW-only key has no full_tgt[tneg2=]).
// Every key is new to the line (w* prefix; section 12's full_zw[...] keys wg / wgall / wgany are not repeated -
// test_taa_gate_full_v.py).
std::string TaaFullZwReport(const TaaFullVGpu& g) {
  const bool asked = NdTaaFullVZw(NdTaaFullVNormalize(g.mask));
  const NdTaaZwTotals& w = g.zw_win;
  if (!asked && !g.zchecked && !g.zw_frames && !w.samples[0] && !w.samples[1] && !w.lost[0] && !w.lost[1])
    return std::string();
  const char* state = !g.zchecked ? "-" : g.zw_refuse < kNdTaaFvRCount ? kNdTaaFvRNames[g.zw_refuse] : "ok";
  const NdTaaZwTotals& l = g.zw_launch;
  return fmt::format(" full_wave[wsub={:x}/{:x} wdev={} wpipe={} wstate={} wrun={} wsamples={}/{} wfast={}/{} "
                     "wwaves={}/{} wfastpx={}/{} wvoted={}/{} wzw={}/{} wmixed={}/{} wlost={}/{} winsane={}/{} "
                     "wsz={:x} wlaunch={}/{} wneg2={} wfastzin={}/{} wchk={}/{} wmis={}/{} wnmis={}/{} wlmis={}]",
                     g.zw_stages, g.zw_ops, g.zw_dev, g.zw_pipe ? std::to_string(g.zw_pipe) : std::string("-"), state,
                     g.zw_frames, w.samples[0], w.samples[1], w.fast_waves[0], w.fast_waves[1], w.waves[0], w.waves[1],
                     w.fast_lanes[0], w.fast_lanes[1], w.lanes[0], w.lanes[1], w.zw_lanes[0], w.zw_lanes[1],
                     w.mixed[0], w.mixed[1], w.lost[0], w.lost[1], w.insane[0], w.insane[1], w.sizes,
                     l.fast_waves[0] + l.fast_waves[1], l.waves[0] + l.waves[1], g.neg2 ? 1 : 0, w.fast_zin[0],
                     w.fast_zin[1], w.chk[0], w.chk[1], w.mis[0], w.mis[1], w.nmis[0], w.nmis[1],
                     l.mis[0] + l.mis[1]);
}
void TaaFullVResetWindow(TaaFullVGpu& g) {
  g.c9ask=g.c9base=g.c9eye=g.c9shadow=g.c9neg=g.c9miss=0;
  g.qstock=g.qstock_eye=g.qcs=g.qfs=g.qeye=g.qmiss=g.qshadow=g.qneg=0;
  g.frag_frames = g.fout_probes = g.fout_fail = g.fout_lost = 0;
  g.frames = g.oracle_frames = g.stale = 0;
  g.s8_frames = g.s8_xfer_frames = 0;  // (section 13.A)
  g.zw_frames = 0;                     // (section 13.B)
  g.zw_win = NdTaaZwTotals{};
  g.tgt_win = NdTaaTgtTotals{};
  g.xfer_win = NdTaaTgtTotals{};  // (13.C)
  for (auto& r : g.refused) r = 0;
  for (auto& r : g.orefused) r = 0;
  g.win = NdTaaOracleTotals{};
  g.gpu_ns = g.gpu_n = g.gpu_max_ns = 0;
}
// V6's part of the 5 s line (appended after full_v[...] full_oracle[...]), only while V6 is in play (bit 256 asked, an
// image class asked or held, V6 frames or frag-out probes in the window): the image class have / need (h = class 2
// held at 1), the levers, the last V6 frame's history loadOp (L LOAD / D DONT_CARE) and layout (C optimal / G GENERAL),
// the V6 frames, the format answer (- not asked), the launch latch, the frag-out probe's FAIL / samples (lost: the
// probe did not run or was never read) and the launch's. Every key is new to the line (g* prefix: taa_gate.py's
// frames= / active= / tripped= / unacc= are never repeated; quest/tools/m35/test_taa_gate_full_frag.py).
std::string TaaFullFragReport(const TaaFullVGpu& g) {
  const bool asked = NdTaaFullVFrag(NdTaaFullVNormalize(g.mask));
  if (!asked && !g.img && !g.img_have && !g.img_need && !g.frag_frames && !g.fout_probes && !g.fout_lost)
    return std::string();
  return fmt::format(" full_frag[gimg={}/{}{} gopt={} gload={} glay={} gframes={} gfmt={} goff={} gout={}/{} glost={} "
                     "glaunch={}/{}]",
                     g.img_have, g.img_need, g.img_held ? "h" : "", g.opt, g.last_load_dc ? "D" : "L",
                     g.last_general ? "G" : "C", g.frag_frames, g.fmt_state < 0 ? "-" : g.fmt_state ? "1" : "0",
                     g.frag_off ? 1 : 0, g.fout_fail, g.fout_probes, g.fout_lost, g.fout_launch_fail, g.fout_launch);
}
}  // namespace
