// Ring = XR swapchain, the shared part (free functions). Included by quest_xr.cpp inside namespace quest_xr { namespace
// { after xr_ts.inc and before UpdateFinishedWrites. The XR thread's part (arming, the frame decision, release,
// calibration driver, teardown) is xr_g3_presenter.inc, included inside class Presenter. Pure logic: xr_g3_logic.h.
//
// Mode 3 "srgb" (18): the same pipeline through SRGB views of today's swapchain (no MUTABLE, no format list); the write
// pass outputs T[c][b] (the calibrated table) so that the attachment's sRGB encode stores the blit's byte b. Only the
// view / attachment format, the fragment shaders (xr_g3_srgb_spv.h), the table image and the calibration differ.
//
// Off (debug.gta4.xr_g3 unset / 0, read once when the OpenXR instance is created): G().mode == 0, nothing here is
// called except the mode test (BeginGuestCopy: one relaxed load; UpdateFinishedWrites: an empty deque test) and
// every Vulkan / OpenXR call, extension, flag and log line is today's.
//
// Threads and ownership (4.1, 4.3):
//  * XR thread: OpenXR (swapchains, acquire / wait / release), the target states it owns, pipelines / LUT / timeline
//    (created before `ready` is release-stored, immutable after), calibration objects, the oracle readback before a
//    release, the swapchain views.
//  * presenter thread (BeginGuestCopy / EndGuestCopy, ring_mutex held except while recording a new buffer): the CAS
//    kArmed -> kClaimed, the guest view cache, descriptor pool, pre-recorded buffers (pool without reset bit), the
//    oracle reference record, the target fields until kWritten.
//  * oracle thread (only with gta4_quest_xr_g3_oracle > 0): the compare, log lines, PPMs.

constexpr int kG3PostSlot = kSlots;      // NdPostLastCopy::slot of a publication written into a target (P2)
constexpr size_t kG3CacheMax = 48;       // pre-recorded buffers before a cache reset
constexpr size_t kG3GuestMax = 32;       // guest views / descriptor sets before a cache reset
constexpr uint64_t kG3OracleWaitNs = 50000000ull;  // 50 ms: readback before release / reference on the oracle thread
constexpr uint32_t kXrG3ConvProbe = 3;  // mode 3 calibration only: the probe pass (never a pre-recorded write)

struct G3Fn {
  PFN_vkCreateImageView CreateImageView = nullptr;
  PFN_vkDestroyImageView DestroyImageView = nullptr;
  PFN_vkCreateShaderModule CreateShaderModule = nullptr;
  PFN_vkDestroyShaderModule DestroyShaderModule = nullptr;
  PFN_vkCreateDescriptorSetLayout CreateDescriptorSetLayout = nullptr;
  PFN_vkDestroyDescriptorSetLayout DestroyDescriptorSetLayout = nullptr;
  PFN_vkCreatePipelineLayout CreatePipelineLayout = nullptr;
  PFN_vkDestroyPipelineLayout DestroyPipelineLayout = nullptr;
  PFN_vkCreateGraphicsPipelines CreateGraphicsPipelines = nullptr;
  PFN_vkDestroyPipeline DestroyPipeline = nullptr;
  PFN_vkCreateDescriptorPool CreateDescriptorPool = nullptr;
  PFN_vkDestroyDescriptorPool DestroyDescriptorPool = nullptr;
  PFN_vkAllocateDescriptorSets AllocateDescriptorSets = nullptr;
  PFN_vkUpdateDescriptorSets UpdateDescriptorSets = nullptr;
  PFN_vkCmdBeginRendering CmdBeginRendering = nullptr;
  PFN_vkCmdEndRendering CmdEndRendering = nullptr;
  PFN_vkCmdBindPipeline CmdBindPipeline = nullptr;
  PFN_vkCmdBindDescriptorSets CmdBindDescriptorSets = nullptr;
  PFN_vkCmdPushConstants CmdPushConstants = nullptr;
  PFN_vkCmdDraw CmdDraw = nullptr;
  PFN_vkCreateSemaphore CreateSemaphore = nullptr;
  PFN_vkDestroySemaphore DestroySemaphore = nullptr;
  PFN_vkGetSemaphoreCounterValue GetSemaphoreCounterValue = nullptr;
  PFN_vkWaitSemaphores WaitSemaphores = nullptr;
  PFN_vkSignalSemaphore SignalSemaphore = nullptr;  // the host signal of a value whose submit failed
};

struct G3Push {  // xr_g3_hw.frag / xr_g3_lut.frag push constants (negative controls 1 and 2); the srgb shaders alike
                 // (xr_g3_srgb_probe.frag: shift = {layer, W})
  int32_t shift[2] = {0, 0};
  int32_t poke[2] = {0, 0};
  int32_t poke_on = 0;
};

struct G3Guest {  // presenter thread: a 2D view of one layer of a guest image and its descriptor set
  VkImage image = VK_NULL_HANDLE;
  uint32_t layer = 0;
  VkImageView view = VK_NULL_HANDLE;
  VkDescriptorSet set = VK_NULL_HANDLE;
};

struct G3Prerec {  // presenter thread: one pre-recorded write (4.3 step 2)
  VkImage guest = VK_NULL_HANDLE, guest_right = VK_NULL_HANDLE;
  uint32_t right_layer = 0;
  int sc = 0;
  uint32_t index = 0, conv = 0;
  VkCommandBuffer command = VK_NULL_HANDLE;
};

struct G3Sw {  // one OpenXR swapchain of mode >= 1 (target i writes swapchain i)
  XrSwapchain swapchain = XR_NULL_HANDLE;
  std::vector<VkImage> images;
  std::vector<VkImageView> views;  // [image * 2 + layer], 2D: R8G8B8A8_UNORM (modes 1 / 2, mutable swapchain) or
                                   // R8G8B8A8_SRGB (mode 3, the swapchain's own format)
};

struct G3Buffer {  // host-visible readback buffer
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  void* mapped = nullptr;
  VkDeviceSize size = 0;
};

// The oracle sample in flight (one at a time). state: 0 idle, 1 sampled (presenter: reference recorded with a write),
// 2 readback done (XR thread -> oracle thread), 3 drain (the readback timed out: idle once its fence signalled).
struct G3Oracle {
  std::mutex mutex;
  std::condition_variable cv;
  std::thread thread;            // XR thread starts it (gta4_quest_xr_g3_oracle > 0), BeforeDestroyDevice joins it
  std::atomic<bool> running{false};
  bool stop = false;
  std::atomic<int> state{0};
  // the sample (written by the presenter at claim, by the XR thread at release; read by the oracle thread at state 2)
  uint32_t n = 0, neg = 0, conv = 0, index = 0, sc = 0;
  uint64_t serial = 0, value = 0;
  bool has_right = false, shift_or_swap_valid = true;
  // buffers (created on the presenter thread at the first sample; destroyed with the device)
  G3Buffer ref, sw;  // ref: XR-1 blit of left, right (presenter submit); sw: swapchain layers 0, 1 (XR queue)
  // XR thread readback objects
  VkCommandPool pool = VK_NULL_HANDLE;
  std::vector<VkCommandBuffer> commands;  // [sc * images + index], recorded once (images: G3ImagesPerSwapchain)
  VkFence fence = VK_NULL_HANDLE;
  // XR thread: the image the last readback submit read (held while a timed-out readback runs)
  int rb_sc = -1;
  int64_t rb_index = -1;
  // presenter: samples taken for the current (N, neg, conv) setting; total = sample number of the log lines
  uint32_t latched = 0, taken = 0, total = 0;
  std::atomic<uint32_t> verdicts[kXrG3VerdictCount] = {};
};

// The launch calibration (5.3, 10.4; no longer blocking): its objects live here, not on the XR thread's stack,
// so a GPU pass that never finishes leaves them to G3DestroyDeviceObjects (after DeviceWaitIdle) instead of
// leaking them past vkDestroyDevice. Stages are driven once per XR frame (G3CalibStep), the CPU loops (pattern,
// build, compares) run on `worker`; the XR thread only records, submits and polls the fence.
enum G3CalibStage : int {
  kG3CalibNone = 0,
  kG3CalibPattern,   // worker: the RGBA16F pattern into staging (mode 3: + the probe table into lut_staging)
  kG3CalibBlitHw,    // GPU (xr_queue): upload, XR-1 blit + readback, hw pass + readback (mode 3: probe pass)
  kG3CalibBuildHw,   // worker: build the blit LUT, compare hw, fill the LUT staging (mode 3: probe build + compose)
  kG3CalibLut,       // GPU (xr_queue): LUT upload, lut pass + readback (mode 3: table upload, srgb hw + lut passes)
  kG3CalibCompare,   // worker: compare lut (mode 3: both srgb converters)
  kG3CalibDone,      // objects destroyed, verdict stored
  kG3CalibFailed,    // g3_failed; objects kept when the GPU may still use them (destroyed with the device)
};
struct G3CalibJob {
  int stage = kG3CalibNone;
  uint32_t w = 0, h = 0;
  VkImage src = VK_NULL_HANDLE, blit[2] = {}, test = VK_NULL_HANDLE;
  VkDeviceMemory src_memory = VK_NULL_HANDLE, blit_memory[2] = {}, test_memory = VK_NULL_HANDLE;
  VkImageView src_view[2] = {}, test_view[2] = {};
  G3Buffer staging, readback_blit, readback_test, lut_staging;
  VkCommandPool pool = VK_NULL_HANDLE;
  VkCommandBuffer commands[2] = {};
  VkFence fence = VK_NULL_HANDLE;
  VkDescriptorPool descriptors = VK_NULL_HANDLE;
  VkDescriptorSet sets[2] = {};
  std::thread worker;
  std::atomic<bool> worker_done{false};
  std::unique_ptr<XrG3Calib> calib;
  std::unique_ptr<XrG3SrgbProbe> probe;  // mode 3 only
  XrG3CalibMatch hw, lut;
  std::chrono::steady_clock::time_point t0, submitted;
};

struct G3 {
  std::atomic<int> mode{0};  // debug.gta4.xr_g3 (0 / 1 / 2 / 3) at instance creation; 1 / 2 dropped to 0 on a
                             // mutable-swapchain failure
  int targets = kXrG3DefaultTargets;  // modes 2 / 3: swapchains with a target (B1 1, B2 2)
  bool format_list = false;           // XR_KHR_vulkan_swapchain_format_list enabled
  bool fn_loaded = false, fn_ok = false;
  G3Fn fn;
  XrG3Target target[kXrG3MaxTargets];
  HeadPose pose[kXrG3MaxTargets];  // presenter -> XR thread with kWritten (HeadPose{} when the image had no tag)
  uint64_t tag_sequence[kXrG3MaxTargets] = {};  // the tag the pose came from (pose oracle 10.3)
  bool has_right[kXrG3MaxTargets] = {};
  G3Sw sw[kXrG3MaxTargets];
  uint32_t width = 0, height = 0;  // swapchain extent (= ring extent)
  uint64_t sw_generation = 0;
  std::atomic<bool> ready{false}, calibrated{false}, failed{false}, retire{false}, suspend{false}, hold{false};
  std::atomic<bool> hw_ok{false}, lut_ok{false};
  std::atomic<const char*> failed_why{""};
  // Mode 3: the clear value of controls 5 / 6 = the calibrated table's value of each kXrG3Fill byte (XR thread
  // before `calibrated` (release); the presenter reads it only after a hit, i.e. after `calibrated`).
  float srgb_fill[4] = {1.0f, 0.0f, 1.0f, 1.0f};
  // XR thread, before `ready`
  VkShaderModule vs = VK_NULL_HANDLE, fs_hw = VK_NULL_HANDLE, fs_lut = VK_NULL_HANDLE;
  VkShaderModule fs_probe = VK_NULL_HANDLE;  // mode 3 (calibration probe)
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipeline pipe_hw = VK_NULL_HANDLE, pipe_lut = VK_NULL_HANDLE;
  VkPipeline pipe_probe = VK_NULL_HANDLE;  // mode 3
  // LUT: R8G8B8A8_UINT 256 x 256 (modes 1 / 2); mode 3: the table image R32G32B32A32_SFLOAT 256 x 257 (18)
  VkImage lut_image = VK_NULL_HANDLE;
  VkDeviceMemory lut_memory = VK_NULL_HANDLE;
  VkImageView lut_view = VK_NULL_HANDLE;
  VkSemaphore timeline = VK_NULL_HANDLE;
  std::atomic<uint64_t> issued{0};  // the last timeline value handed out (presenter, before the submit)
  uint64_t values = 0;              // presenter
  uint64_t arm_seq = 0;             // XR thread
  // presenter thread
  VkCommandPool cache_pool = VK_NULL_HANDLE;  // flags 0: recorded once, never reset per buffer
  std::vector<G3Prerec> cache;
  uint64_t cache_epoch = 0;
  VkDescriptorPool desc_pool = VK_NULL_HANDLE;
  std::vector<G3Guest> guests;
  VkCommandPool once_pool = VK_NULL_HANDLE;  // RESET_COMMAND_BUFFER: oracle writes and the reference
  VkCommandBuffer once_cmd = VK_NULL_HANDLE, ref_cmd = VK_NULL_HANDLE;
  uint32_t last_conv = 0;
  bool conv_ignored_logged = false;
  // ring_mutex: copy tickets of submitted writes not yet seen done (value, ticket); presenter counters
  std::deque<std::pair<uint64_t, uint64_t>> tickets;
  XrG3Counters pc;
  double record_ms = 0.0, submit_ms = 0.0;
  // xr_ts pair of the G3 write (presenter thread, ring_mutex): [sc * images + index]
  std::vector<uint64_t> ts_value;
  int ts_armed = -1;
  bool ts_handed = false;
  G3Oracle oracle;
  G3CalibJob calib;  // XR thread (and its worker)
};
G3& G() {
  static G3 g;
  return g;
}
// The presenter writes targets: mode 2 or 3 (mode 3 claims nothing before its calibration: miss calib, XR thread on
// today's copy path until g3_live_).
inline bool G3Writes() { return XrG3Writes(G().mode.load(std::memory_order_relaxed)); }

// Images per swapchain for keys [sc * images + index]: the larger count of the swapchains with a target (B2's
// second swapchain may have more images than the first), as PrerecordedCopy does.
size_t G3ImagesPerSwapchain() {
  G3& g = G();
  size_t images = g.sw[0].images.size();
  for (int sc = 1; sc < g.targets && sc < kXrG3MaxTargets; ++sc) images = std::max(images, g.sw[sc].images.size());
  return images;
}

template <typename T>
bool G3Load(const char* name, T& out, const char* alt = nullptr) {
  State& s = S();
  out = reinterpret_cast<T>(s.vk.gdpa(s.device, name));
  if (!out && alt) out = reinterpret_cast<T>(s.vk.gdpa(s.device, alt));
  if (!out) QLOG(ANDROID_LOG_ERROR, "g3: missing Vulkan device function %s", name);
  return out != nullptr;
}

// XR thread (first G3 setup). Raw driver functions (gdpa): past the stereo layer's recording hooks.
bool G3LoadFunctions() {
  G3& g = G();
  if (g.fn_loaded) return g.fn_ok;
  g.fn_loaded = true;
  G3Fn& f = g.fn;
  bool ok = true;
  ok &= G3Load("vkCreateImageView", f.CreateImageView);
  ok &= G3Load("vkDestroyImageView", f.DestroyImageView);
  ok &= G3Load("vkCreateShaderModule", f.CreateShaderModule);
  ok &= G3Load("vkDestroyShaderModule", f.DestroyShaderModule);
  ok &= G3Load("vkCreateDescriptorSetLayout", f.CreateDescriptorSetLayout);
  ok &= G3Load("vkDestroyDescriptorSetLayout", f.DestroyDescriptorSetLayout);
  ok &= G3Load("vkCreatePipelineLayout", f.CreatePipelineLayout);
  ok &= G3Load("vkDestroyPipelineLayout", f.DestroyPipelineLayout);
  ok &= G3Load("vkCreateGraphicsPipelines", f.CreateGraphicsPipelines);
  ok &= G3Load("vkDestroyPipeline", f.DestroyPipeline);
  ok &= G3Load("vkCreateDescriptorPool", f.CreateDescriptorPool);
  ok &= G3Load("vkDestroyDescriptorPool", f.DestroyDescriptorPool);
  ok &= G3Load("vkAllocateDescriptorSets", f.AllocateDescriptorSets);
  ok &= G3Load("vkUpdateDescriptorSets", f.UpdateDescriptorSets);
  ok &= G3Load("vkCmdBeginRendering", f.CmdBeginRendering, "vkCmdBeginRenderingKHR");
  ok &= G3Load("vkCmdEndRendering", f.CmdEndRendering, "vkCmdEndRenderingKHR");
  ok &= G3Load("vkCmdBindPipeline", f.CmdBindPipeline);
  ok &= G3Load("vkCmdBindDescriptorSets", f.CmdBindDescriptorSets);
  ok &= G3Load("vkCmdPushConstants", f.CmdPushConstants);
  ok &= G3Load("vkCmdDraw", f.CmdDraw);
  ok &= G3Load("vkCreateSemaphore", f.CreateSemaphore);
  ok &= G3Load("vkDestroySemaphore", f.DestroySemaphore);
  ok &= G3Load("vkGetSemaphoreCounterValue", f.GetSemaphoreCounterValue, "vkGetSemaphoreCounterValueKHR");
  ok &= G3Load("vkWaitSemaphores", f.WaitSemaphores, "vkWaitSemaphoresKHR");
  ok &= G3Load("vkSignalSemaphore", f.SignalSemaphore, "vkSignalSemaphoreKHR");
  g.fn_ok = ok;
  return ok;
}

uint64_t G3NowNs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}

// Non-blocking (any thread): the timeline's value, 0 when there is none.
uint64_t G3Signaled() {
  G3& g = G();
  if (!g.timeline || !g.fn.GetSemaphoreCounterValue) return 0;
  uint64_t value = 0;
  if (g.fn.GetSemaphoreCounterValue(S().device, g.timeline, &value) != VK_SUCCESS) return 0;
  return value;
}

void G3Fail(const char* why) {
  G3& g = G();
  if (!g.failed.exchange(true)) {
    g.failed_why.store(why, std::memory_order_release);
    QLOG(ANDROID_LOG_ERROR, "g3_failed %s: every publication goes to the ring (copy path into the armed target)",
         why);
  }
}

// (presenter thread): the write's value when its submit (and so its signal) did not happen. Signalled from the host
// once every earlier value was reached: a host signal must stay below every pending signal of the timeline, and the
// presenter is the only thread handing out values (the next one only after EndGuestCopy). Bounded (1 s); false =
// the value stays unreached (the caller fails G3; teardown still falls through, 4.5).
bool G3HostSignal(uint64_t value) {
  State& s = S();
  G3& g = G();
  if (!g.timeline || !g.fn.WaitSemaphores || !g.fn.SignalSemaphore || !value) return false;
  if (value > 1) {
    const uint64_t before = value - 1;
    VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wait.semaphoreCount = 1;
    wait.pSemaphores = &g.timeline;
    wait.pValues = &before;
    if (g.fn.WaitSemaphores(s.device, &wait, 1000000000ull) != VK_SUCCESS) return false;
  }
  if (G3Signaled() >= value) return true;
  VkSemaphoreSignalInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
  signal.semaphore = g.timeline;
  signal.value = value;
  return g.fn.SignalSemaphore(s.device, &signal) == VK_SUCCESS;
}

bool G3CreateBuffer(G3Buffer& b, VkDeviceSize size) {
  State& s = S();
  Device& d = s.vk;
  if (b.buffer && b.size >= size) return true;
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = size;
  info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  if (d.CreateBuffer(s.device, &info, nullptr, &b.buffer) != VK_SUCCESS) {
    b.buffer = VK_NULL_HANDLE;
    return false;
  }
  VkMemoryRequirements requirements;
  d.GetBufferMemoryRequirements(s.device, b.buffer, &requirements);
  VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  allocate.allocationSize = requirements.size;
  allocate.memoryTypeIndex = FindMemoryType(
      requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  if (allocate.memoryTypeIndex == UINT32_MAX ||
      d.AllocateMemory(s.device, &allocate, nullptr, &b.memory) != VK_SUCCESS ||
      d.BindBufferMemory(s.device, b.buffer, b.memory, 0) != VK_SUCCESS ||
      d.MapMemory(s.device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped) != VK_SUCCESS) {
    if (b.buffer) d.DestroyBuffer(s.device, b.buffer, nullptr);
    if (b.memory) d.FreeMemory(s.device, b.memory, nullptr);
    b = G3Buffer{};
    return false;
  }
  b.size = size;
  return true;
}

void G3DestroyBuffer(G3Buffer& b) {
  State& s = S();
  if (b.buffer) s.vk.DestroyBuffer(s.device, b.buffer, nullptr);
  if (b.memory) s.vk.FreeMemory(s.device, b.memory, nullptr);
  b = G3Buffer{};
}

bool G3CreateImage(const VkImageCreateInfo& info, VkImage* image, VkDeviceMemory* memory) {
  State& s = S();
  Device& d = s.vk;
  if (d.CreateImage(s.device, &info, nullptr, image) != VK_SUCCESS) {
    *image = VK_NULL_HANDLE;
    return false;
  }
  VkMemoryRequirements requirements;
  d.GetImageMemoryRequirements(s.device, *image, &requirements);
  VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  allocate.allocationSize = requirements.size;
  allocate.memoryTypeIndex = FindMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  return allocate.memoryTypeIndex != UINT32_MAX &&
         d.AllocateMemory(s.device, &allocate, nullptr, memory) == VK_SUCCESS &&
         d.BindImageMemory(s.device, *image, *memory, 0) == VK_SUCCESS;
}

VkImageView G3CreateView(VkImage image, VkFormat format, uint32_t layer) {
  VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  info.image = image;
  info.viewType = VK_IMAGE_VIEW_TYPE_2D;
  info.format = format;
  info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1};
  VkImageView view = VK_NULL_HANDLE;
  if (G().fn.CreateImageView(S().device, &info, nullptr, &view) != VK_SUCCESS) return VK_NULL_HANDLE;
  return view;
}

// XR thread, before `ready`: shader modules, the set layout (0: guest texel source, 1: LUT), the pipeline layout,
// one pipeline per conversion mode (R8G8B8A8_UNORM attachment, dynamic rendering, fixed W x H), the timeline.
// Mode 3: the srgb shaders (xr_g3_srgb_spv.h), an R8G8B8A8_SRGB attachment and a third pipeline (the probe); the set
// and pipeline layouts are the same (binding 1 is a SAMPLED_IMAGE of the RGBA32F table image).
bool G3CreatePipelines(uint32_t width, uint32_t height) {
  State& s = S();
  G3& g = G();
  G3Fn& f = g.fn;
  const auto module = [&](const uint32_t* code, size_t bytes, VkShaderModule* out) {
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = bytes;
    info.pCode = code;
    return f.CreateShaderModule(s.device, &info, nullptr, out) == VK_SUCCESS;
  };
  const bool srgb = g.mode.load(std::memory_order_relaxed) == kXrG3ModeSrgb;
  if (srgb) {
    if (!quest_nd::kXrG3SpvValid || !quest_nd::kXrG3SrgbSpvValid ||
        !module(quest_nd::kXrG3VsSpv, sizeof(quest_nd::kXrG3VsSpv), &g.vs) ||
        !module(quest_nd::kXrG3FsSrgbHwSpv, sizeof(quest_nd::kXrG3FsSrgbHwSpv), &g.fs_hw) ||
        !module(quest_nd::kXrG3FsSrgbLutSpv, sizeof(quest_nd::kXrG3FsSrgbLutSpv), &g.fs_lut) ||
        !module(quest_nd::kXrG3FsSrgbProbeSpv, sizeof(quest_nd::kXrG3FsSrgbProbeSpv), &g.fs_probe)) {
      return false;
    }
  } else if (!quest_nd::kXrG3SpvValid || !module(quest_nd::kXrG3VsSpv, sizeof(quest_nd::kXrG3VsSpv), &g.vs) ||
             !module(quest_nd::kXrG3FsHwSpv, sizeof(quest_nd::kXrG3FsHwSpv), &g.fs_hw) ||
             !module(quest_nd::kXrG3FsLutSpv, sizeof(quest_nd::kXrG3FsLutSpv), &g.fs_lut)) {
    return false;
  }
  VkDescriptorSetLayoutBinding bindings[2] = {};
  for (uint32_t i = 0; i < 2; ++i) {
    bindings[i].binding = i;
    bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    bindings[i].descriptorCount = 1;
    bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  }
  VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  set_info.bindingCount = 2;
  set_info.pBindings = bindings;
  if (f.CreateDescriptorSetLayout(s.device, &set_info, nullptr, &g.set_layout) != VK_SUCCESS) return false;
  VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(G3Push)};
  VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  layout_info.setLayoutCount = 1;
  layout_info.pSetLayouts = &g.set_layout;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push;
  if (f.CreatePipelineLayout(s.device, &layout_info, nullptr, &g.layout) != VK_SUCCESS) return false;
  const int pipelines = srgb ? 3 : 2;
  for (int conv = 1; conv <= pipelines; ++conv) {
    VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                 {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = g.vs;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = conv == 1 ? g.fs_hw : (conv == 2 ? g.fs_lut : g.fs_probe);
    stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkViewport viewport{0.0f, 0.0f, float(width), float(height), 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, {width, height}};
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
    blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                      VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &blend_attachment;
    // blend off (blendEnable zero-initialised = VK_FALSE); mode 3 writes through the swapchain's own SRGB format
    const VkFormat color_format = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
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
    info.layout = g.layout;
    VkPipeline* out = conv == 1 ? &g.pipe_hw : (conv == 2 ? &g.pipe_lut : &g.pipe_probe);
    if (f.CreateGraphicsPipelines(s.device, VK_NULL_HANDLE, 1, &info, nullptr, out) != VK_SUCCESS) {
      *out = VK_NULL_HANDLE;
      return false;
    }
  }
  VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
  type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
  type.initialValue = 0;
  VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  semaphore.pNext = &type;
  if (f.CreateSemaphore(s.device, &semaphore, nullptr, &g.timeline) != VK_SUCCESS) {
    g.timeline = VK_NULL_HANDLE;
    return false;
  }
  return true;
}

// The write pass (4.4) of one swapchain image (both layers): `views[l]` = UNORM view of layer l (mode 3: SRGB view),
// `sets[l]` = the descriptor set of the source of layer l (mono: both the left one). `fill` (controls 5 / 6): no
// draw, both layers cleared to kXrG3Fill instead (the sources are not read; sets may be null; mode 3, through an SRGB
// view: the clear value is g.srgb_fill, the calibrated table's value of each fill byte, so a measured fix at b 0 /
// 255 applies to the clear as to the draw). conv kXrG3ConvProbe
// (mode 3 calibration only): the probe pipeline, push shift.x = the layer.
void G3RecordPass(VkCommandBuffer command, VkImage target, const VkImageView views[2], VkImage src_left,
                  uint32_t left_layer, VkImage src_right, uint32_t right_layer, const VkDescriptorSet sets[2],
                  uint32_t conv, const G3Push& push, bool fill, uint32_t width, uint32_t height) {
  Device& d = S().vk;
  G3& g = G();
  G3Fn& f = g.fn;
  constexpr VkPipelineStageFlags kGuestStages =
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  VkImageMemoryBarrier before[3] = {
      ImageBarrier(src_left, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_READ_BIT,
                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, left_layer),
      ImageBarrier(target, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 2),
      ImageBarrier(src_right, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_READ_BIT,
                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1,
                   right_layer)};
  const uint32_t barrier_count = (src_right != src_left || right_layer != left_layer) ? 3u : 2u;
  d.CmdPipelineBarrier(command, kGuestStages | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0,
                       nullptr, 0, nullptr, barrier_count, before);
  const VkPipeline pipeline =
      conv == kXrG3ConvLut ? g.pipe_lut : (conv == kXrG3ConvProbe ? g.pipe_probe : g.pipe_hw);
  for (uint32_t layer = 0; layer < 2; ++layer) {
    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    attachment.imageView = views[layer];
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.loadOp = fill ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    for (int c = 0; c < 4; ++c) {
      attachment.clearValue.color.float32[c] =
          g.mode.load(std::memory_order_relaxed) == kXrG3ModeSrgb ? g.srgb_fill[c] : float(kXrG3Fill[c]) / 255.0f;
    }
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea = {{0, 0}, {width, height}};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &attachment;
    f.CmdBeginRendering(command, &rendering);
    if (!fill) {
      f.CmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
      f.CmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &sets[layer], 0, nullptr);
      G3Push layer_push = push;
      if (conv == kXrG3ConvProbe) layer_push.shift[0] = int32_t(layer);
      f.CmdPushConstants(command, g.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(G3Push), &layer_push);
      f.CmdDraw(command, 3, 1, 0, 0);
    }
    f.CmdEndRendering(command);
  }
  // The layout the compositor gets (as RecordCopy's final barrier, qx:2131).
  VkImageMemoryBarrier after = ImageBarrier(target, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT,
                                            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 2);
  d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                       VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &after);
}

VkDescriptorPool G3CreateDescriptorPool(uint32_t sets) {
  VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, sets * 2};
  VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  info.maxSets = sets;
  info.poolSizeCount = 1;
  info.pPoolSizes = &size;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  if (G().fn.CreateDescriptorPool(S().device, &info, nullptr, &pool) != VK_SUCCESS) return VK_NULL_HANDLE;
  return pool;
}

VkDescriptorSet G3AllocateSet(VkDescriptorPool pool, VkImageView source) {
  G3& g = G();
  VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  allocate.descriptorPool = pool;
  allocate.descriptorSetCount = 1;
  allocate.pSetLayouts = &g.set_layout;
  VkDescriptorSet set = VK_NULL_HANDLE;
  if (g.fn.AllocateDescriptorSets(S().device, &allocate, &set) != VK_SUCCESS) return VK_NULL_HANDLE;
  VkDescriptorImageInfo images[2] = {{VK_NULL_HANDLE, source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                     {VK_NULL_HANDLE, g.lut_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
  VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
  for (uint32_t i = 0; i < 2; ++i) {
    writes[i].dstSet = set;
    writes[i].dstBinding = i;
    writes[i].descriptorCount = 1;
    writes[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    writes[i].pImageInfo = &images[i];
  }
  g.fn.UpdateDescriptorSets(S().device, g.lut_view ? 2 : 1, writes, 0, nullptr);
  return set;
}

// ---- presenter thread: the cache (views of guest images, descriptor sets, pre-recorded writes) ----
// Every buffer of the cache was submitted with a timeline value <= issued: when the timeline reached `issued`, none
// is pending and the whole cache may go (a guest image destroyed: GuestWatch epoch; or the cache full).
// G3DetachCache (ring_mutex held) only takes the objects out of G; G3DestroyDetached destroys them after the caller
// released ring_mutex (they are the presenter's alone), so the XR thread never waits behind it.
struct G3Detached {
  VkCommandPool cache_pool = VK_NULL_HANDLE;
  VkDescriptorPool desc_pool = VK_NULL_HANDLE;
  std::vector<VkImageView> views;
};
G3Detached G3DetachCache() {
  G3& g = G();
  G3Detached out;
  out.cache_pool = g.cache_pool;
  out.desc_pool = g.desc_pool;
  for (const G3Guest& guest : g.guests) {
    if (guest.view) out.views.push_back(guest.view);
  }
  g.cache_pool = VK_NULL_HANDLE;
  g.cache.clear();
  g.desc_pool = VK_NULL_HANDLE;
  g.guests.clear();
  return out;
}
void G3DestroyDetached(G3Detached& objects) {
  State& s = S();
  G3& g = G();
  if (objects.cache_pool) s.vk.DestroyCommandPool(s.device, objects.cache_pool, nullptr);
  if (objects.desc_pool) g.fn.DestroyDescriptorPool(s.device, objects.desc_pool, nullptr);
  for (VkImageView view : objects.views) g.fn.DestroyImageView(s.device, view, nullptr);
  objects = G3Detached{};
}
void G3DropCache() {
  G3Detached objects = G3DetachCache();
  G3DestroyDetached(objects);
}

// The descriptor set of (image, layer), created on first use; VK_NULL_HANDLE on failure.
VkDescriptorSet G3GuestSet(VkImage image, uint32_t layer) {
  G3& g = G();
  for (const G3Guest& guest : g.guests) {
    if (guest.image == image && guest.layer == layer) return guest.set;
  }
  if (!g.desc_pool) {
    g.desc_pool = G3CreateDescriptorPool(uint32_t(kG3GuestMax));
    if (!g.desc_pool) return VK_NULL_HANDLE;
  }
  G3Guest guest;
  guest.image = image;
  guest.layer = layer;
  guest.view = G3CreateView(image, VK_FORMAT_R16G16B16A16_SFLOAT, layer);
  if (!guest.view) return VK_NULL_HANDLE;
  guest.set = G3AllocateSet(g.desc_pool, guest.view);
  if (!guest.set) {
    g.fn.DestroyImageView(S().device, guest.view, nullptr);
    return VK_NULL_HANDLE;
  }
  g.guests.push_back(guest);
  return guest.set;
}

// Records one write (both layers of swapchain sc image `index`); `command` is begun / ended here. `fill` (control 5):
// the image cleared to kXrG3Fill instead of the draw. `fill_sc` >= 0 (control 6): after the write, swapchain fill_sc
// image `fill_index` (the target's own image) is cleared to kXrG3Fill too.
bool G3RecordWrite(VkCommandBuffer command, VkCommandBufferUsageFlags flags, VkImage guest, VkImage guest_right,
                   uint32_t right_layer, int sc, uint32_t index, uint32_t conv, const G3Push& push, bool swap_eyes,
                   bool fill, int fill_sc = -1, uint32_t fill_index = 0) {
  G3& g = G();
  Device& d = S().vk;
  const bool stereo = guest_right != VK_NULL_HANDLE;
  const VkImage right_image = stereo ? guest_right : guest;
  const uint32_t right_l = stereo ? right_layer : 0;
  VkDescriptorSet sets[2] = {G3GuestSet(guest, 0), G3GuestSet(right_image, right_l)};
  if (!sets[0] || !sets[1]) return false;
  if (swap_eyes) std::swap(sets[0], sets[1]);
  const VkImageView views[2] = {g.sw[sc].views[index * 2 + 0], g.sw[sc].views[index * 2 + 1]};
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = flags;
  if (d.BeginCommandBuffer(command, &begin) != VK_SUCCESS) return false;
  G3RecordPass(command, g.sw[sc].images[index], views, guest, 0, right_image, right_l, sets, conv, push, fill,
               g.width, g.height);
  if (fill_sc >= 0) {
    const VkImageView fill_views[2] = {g.sw[fill_sc].views[fill_index * 2 + 0],
                                       g.sw[fill_sc].views[fill_index * 2 + 1]};
    G3RecordPass(command, g.sw[fill_sc].images[fill_index], fill_views, guest, 0, right_image, right_l, sets, conv,
                 push, true, g.width, g.height);
  }
  return d.EndCommandBuffer(command) == VK_SUCCESS;
}

// The pre-recorded write of this key (4.3 step 2), recorded now when new. Called with the target kClaimed; a new
// record runs OUTSIDE ring_mutex (the K5-b lesson: the XR thread must not stand behind a 7-8 ms first record).
VkCommandBuffer G3CachedWrite(std::unique_lock<std::mutex>& lock, VkImage guest, VkImage guest_right,
                              uint32_t right_layer, int sc, uint32_t index, uint32_t conv) {
  State& s = S();
  G3& g = G();
  for (const G3Prerec& p : g.cache) {
    if (p.guest == guest && p.guest_right == guest_right && p.right_layer == right_layer && p.sc == sc &&
        p.index == index && p.conv == conv) {
      return p.command;
    }
  }
  if (!g.cache_pool) {
    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.flags = 0;
    pool_info.queueFamilyIndex = s.family;
    if (s.vk.CreateCommandPool(s.device, &pool_info, nullptr, &g.cache_pool) != VK_SUCCESS) {
      g.cache_pool = VK_NULL_HANDLE;
      return VK_NULL_HANDLE;
    }
  }
  G3Prerec entry;
  VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  allocate.commandPool = g.cache_pool;
  allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  allocate.commandBufferCount = 1;
  if (s.vk.AllocateCommandBuffers(s.device, &allocate, &entry.command) != VK_SUCCESS) return VK_NULL_HANDLE;
  const auto start = std::chrono::steady_clock::now();
  lock.unlock();
  const bool ok = G3RecordWrite(entry.command, 0, guest, guest_right, right_layer, sc, index, conv, G3Push{},
                                false, false);
  lock.lock();
  g.record_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  ++g.pc.records;
  if (!ok) {
    // An invalid buffer of a pool without the reset bit: the whole cache is dropped at the next idle point.
    G3Fail("record");
    return VK_NULL_HANDLE;
  }
  entry.guest = guest;
  entry.guest_right = guest_right;
  entry.right_layer = right_layer;
  entry.sc = sc;
  entry.index = index;
  entry.conv = conv;
  g.cache.push_back(entry);
  return entry.command;
}

bool G3EnsureOnce() {
  State& s = S();
  G3& g = G();
  if (g.once_cmd) return true;
  VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  pool_info.queueFamilyIndex = s.family;
  if (s.vk.CreateCommandPool(s.device, &pool_info, nullptr, &g.once_pool) != VK_SUCCESS) {
    g.once_pool = VK_NULL_HANDLE;
    return false;
  }
  VkCommandBuffer buffers[2] = {};
  VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  allocate.commandPool = g.once_pool;
  allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  allocate.commandBufferCount = 2;
  if (s.vk.AllocateCommandBuffers(s.device, &allocate, buffers) != VK_SUCCESS) return false;
  g.once_cmd = buffers[0];
  g.ref_cmd = buffers[1];
  return true;
}

// Presenter thread, the check objects idle (ring_mutex not needed: the ring extent RecordGuestCopy reads is fixed
// while the ring lives): the oracle reference (10.1) = today's RecordGuestCopy of the same guest image(s) into
// check_image (NEAREST at the ring extent), read back into oracle.ref (left, right). In the write's own submit.
bool G3RecordReference(VkImage guest, VkImage guest_right, uint32_t right_layer, uint32_t width, uint32_t height) {
  State& s = S();
  Device& d = s.vk;
  G3& g = G();
  const VkCommandBuffer command = g.ref_cmd;
  if (d.ResetCommandBuffer(command, 0) != VK_SUCCESS) return false;
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (d.BeginCommandBuffer(command, &begin) != VK_SUCCESS) return false;
  RecordGuestCopy(command, guest, guest_right, right_layer, width, height, s.check_image[0], s.check_image[1]);
  VkMemoryBarrier written{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  written.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  written.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &written, 0,
                       nullptr, 0, nullptr);
  const VkDeviceSize image_size = VkDeviceSize(s.width) * s.height * 4;
  for (int eye = 0; eye < (guest_right ? 2 : 1); ++eye) {
    VkBufferImageCopy readback{};
    readback.bufferOffset = image_size * VkDeviceSize(eye);
    readback.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    readback.imageExtent = {s.width, s.height, 1};
    d.CmdCopyImageToBuffer(command, s.check_image[eye], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.oracle.ref.buffer, 1,
                           &readback);
  }
  VkMemoryBarrier to_host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  d.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0,
                       nullptr, 0, nullptr);
  return d.EndCommandBuffer(command) == VK_SUCCESS;
}

// The slot path's tag lookup (qx:4081-4090: the last tag of the guest image wins), with the tag's sequence (the
// pose oracle, 10.3: a later frame in the same mailbox image re-tags it: "gone", not an error).
bool PoseFor(uint64_t key, HeadPose* pose, uint64_t* sequence) {
  State& s = S();
  std::lock_guard<std::mutex> pair_lock(s.pair_mutex);
  bool found = false;
  for (const auto& tag : s.tags) {
    if (tag.image == key && tag.sequence) {
      *pose = tag.pose;
      *sequence = tag.sequence;
      found = true;
    }
  }
  return found;
}

bool PoseBitsEqual(const HeadPose& a, const HeadPose& b) {
  return a.valid == b.valid && a.position_valid == b.position_valid &&
         std::memcmp(a.orientation, b.orientation, sizeof(a.orientation)) == 0 &&
         std::memcmp(a.position, b.position, sizeof(a.position)) == 0 &&
         std::memcmp(a.eye_fov, b.eye_fov, sizeof(a.eye_fov)) == 0 &&
         std::memcmp(&a.render_tan_w, &b.render_tan_w, sizeof(float)) == 0 &&
         std::memcmp(&a.render_tan_h, &b.render_tan_h, sizeof(float)) == 0 && a.display_time == b.display_time &&
         std::memcmp(&a.ipd, &b.ipd, sizeof(float)) == 0 && a.serial == b.serial &&
         std::memcmp(&a.eye_shift, &b.eye_shift, sizeof(float)) == 0 &&  // E0 follow-up: the layer reads it
         std::memcmp(&a.frame_ipd, &b.frame_ipd, sizeof(float)) == 0;  // the layer reads it too
}

// ---- xr_ts pair of the G3 write (presenter thread, ring_mutex held) ----
XrTsPairs& XrTsG3() {
  static XrTsPairs pairs;
  return pairs;
}
void G3TsCollect() {
  G3& g = G();
  XrTsPairs& pairs = XrTsG3();
  if (pairs.pending.empty()) return;
  uint64_t done = 0;
  bool read = false;
  for (size_t i = 0; i < pairs.pending.size(); ++i) {
    if (!pairs.pending[i]) continue;
    if (!read) {
      done = G3Signaled();
      read = true;
    }
    if (i < g.ts_value.size() && g.ts_value[i] && g.ts_value[i] <= done) pairs.Collect(uint32_t(i));
  }
}

// ---- presenter thread: BeginGuestCopy's G3 branch (4.3) ----
// ring_mutex held through `lock` (released only around a first record). True = `out` holds a G3 write (slot -1,
// fence none, g3_target / g3_semaphore / g3_value set); false = the ring path, exactly as today.
bool G3TryWrite(std::unique_lock<std::mutex>& lock, VkImage guest, VkImage guest_right, uint32_t right_layer,
                uint32_t width, uint32_t height, const NdPostCopyKey& key, bool other_hold, GuestCopy* out) {
  State& s = S();
  G3& g = G();
  G3TsCollect();
  XrG3Gate gate;
  gate.cvar_on = REXCVAR_GET(gta4_quest_xr_g3) != 0;
  gate.failed = g.failed.load(std::memory_order_acquire);
  gate.retired = g.retire.load(std::memory_order_acquire);
  gate.ready = g.ready.load(std::memory_order_acquire);
  gate.calibrated = g.calibrated.load(std::memory_order_acquire);
  gate.extent_ok = gate.ready && width == g.width && height == g.height;
  gate.shape_ok = !(s.stereo_ipd.load(std::memory_order_relaxed) > 0.0f && guest_right == VK_NULL_HANDLE);
  gate.hold = other_hold || g.hold.load(std::memory_order_acquire);
  gate.suspended = g.suspend.load(std::memory_order_acquire);
  XrG3Miss miss = XrG3GateMiss(gate);
  if (miss == kXrG3Hit && !W().installed.load(std::memory_order_acquire)) {
    G3Fail("no vkDestroyImage watch");
    miss = kXrG3MissFailed;
  }
  const XrG3ConvChoice conv = XrG3ChooseConv(REXCVAR_GET(gta4_quest_xr_g3_conv),
                                             g.hw_ok.load(std::memory_order_acquire),
                                             g.lut_ok.load(std::memory_order_acquire));
  if (miss == kXrG3Hit && conv.conv == kXrG3ConvNone) miss = kXrG3MissFailed;
  if (miss != kXrG3Hit) {
    ++g.pc.miss[miss];
    return false;
  }
  if (conv.conv != g.last_conv || (conv.ignored && !g.conv_ignored_logged)) {
    if (conv.ignored) {
      QLOG(ANDROID_LOG_WARN, "g3 conv %u not calibrated; using %s", REXCVAR_GET(gta4_quest_xr_g3_conv),
           XrG3ConvName(conv.conv));
    } else {
      QLOG(ANDROID_LOG_WARN, "g3 conv %s", XrG3ConvName(conv.conv));
    }
    g.conv_ignored_logged = conv.ignored;
    g.last_conv = conv.conv;
  }
  // Epoch (4.4): watch the guest images first, then read the epoch (as PrerecordedGuestCopy). A destruction since
  // the cache was built drops the whole cache, but only when no write of it can still be pending.
  uint64_t epoch = 0;
  {
    GuestWatch& w = W();
    std::lock_guard<std::mutex> watch_lock(w.mutex);
    for (VkImage image : {guest, guest_right}) {
      if (image && std::find(w.watched.begin(), w.watched.end(), image) == w.watched.end()) {
        w.watched.push_back(image);
      }
    }
    w.watched_count.store(uint32_t(w.watched.size()), std::memory_order_release);
    epoch = w.epoch;
  }
  const bool full = g.cache.size() >= kG3CacheMax || g.guests.size() + 2 > kG3GuestMax;
  if ((g.cache_epoch != epoch && (g.cache_pool || !g.guests.empty())) || full) {
    if (G3Signaled() < g.issued.load(std::memory_order_relaxed)) {
      ++g.pc.miss[kXrG3MissEpoch];
      return false;
    }
    // the destruction (pool, ~34 views, descriptor pool) outside ring_mutex. Nothing is claimed yet; the cache
    // fields are the presenter's alone, and every shared state is re-read under the lock afterwards.
    G3Detached dropped = G3DetachCache();
    ++g.pc.cache_resets;
    lock.unlock();
    G3DestroyDetached(dropped);
    lock.lock();
  }
  g.cache_epoch = epoch;
  // Oracle sample (10.1): one in flight; N samples per cvar value; the guest_check / R10-post objects idle.
  G3Oracle& o = g.oracle;
  const uint32_t oracle_n = REXCVAR_GET(gta4_quest_xr_g3_oracle);
  uint32_t neg = std::min<uint32_t>(REXCVAR_GET(gta4_quest_xr_g3_oracle_neg), kXrG3NegCount - 1);
  // N samples per setting: a new N, neg or conv starts a new budget (g3_step.sh phases may repeat N).
  const uint32_t latch = oracle_n | (neg << 24) | (REXCVAR_GET(gta4_quest_xr_g3_conv) << 28);
  if (latch != o.latched) {
    o.latched = latch;
    o.taken = 0;
  }
  bool sample = oracle_n > 0 && o.taken < oracle_n && o.state.load(std::memory_order_acquire) == 0 &&
                s.check_slot < 0 && !CheckObjectsHeld() && o.running.load(std::memory_order_acquire);
  if (sample && neg == kXrG3NegWrongIndex && g.targets < 2) sample = false;  // B1: never (10.2 item 6)
  const int t = XrG3TryClaim(g.target, g.targets);
  if (t < 0) {
    ++g.pc.miss[kXrG3MissBusy];
    return false;
  }
  XrG3Target& target = g.target[t];
  // neg 6: the write goes into the OTHER armed target's image (claimed too); no sample when it is not armed.
  int victim = -1;
  if (sample && neg == kXrG3NegWrongIndex) {
    const int other = 1 - t;
    uint32_t expected = kXrG3Armed;
    if (g.target[other].state.compare_exchange_strong(expected, kXrG3Claimed, std::memory_order_acq_rel)) {
      victim = other;
    } else {
      sample = false;
    }
  }
  VkCommandBuffer command = VK_NULL_HANDLE;
  VkCommandBuffer reference = VK_NULL_HANDLE;
  if (sample) {
    // controls 0 and 4 (bytes must be exact) sample the PRODUCTION write (the pre-recorded buffer of this key,
    // G3CachedWrite below); only the controls that alter the write (1 2 3 5 6) record a one-time buffer.
    const bool production = neg == kXrG3NegNone || neg == kXrG3NegPose;
    G3Push push;
    uint32_t px = 0, py = 0;
    XrG3PokeTexel(g.width, g.height, &px, &py);
    if (neg == kXrG3NegShift) push.shift[0] = 1;
    if (neg == kXrG3NegValue) {
      push.poke[0] = int32_t(px);
      push.poke[1] = int32_t(py);
      push.poke_on = 1;
    }
    const int write_sc = victim >= 0 ? victim : t;
    const uint32_t write_index = victim >= 0 ? g.target[victim].index : target.index;
    // Created and recorded outside ring_mutex (the first sample creates ~2 x 17 MB of host-visible buffers and the
    // check images): the target is kClaimed; the check objects are idle (no guest_check / R10-post sample starts
    // while a G3 sample is out, and only this thread creates and records them).
    lock.unlock();
    bool ok = EnsureGuestCheck() && G3EnsureOnce() &&
              G3CreateBuffer(o.ref, VkDeviceSize(s.width) * s.height * 4 * 2) &&
              G3CreateBuffer(o.sw, VkDeviceSize(g.width) * g.height * 4 * 2);
    if (!ok) QLOG(ANDROID_LOG_ERROR, "g3 oracle: objects unavailable; no sample");
    if (ok && !production) {
      // control 6: the write goes to the victim's image and the target's own image is cleared to kXrG3Fill
      ok = G3RecordWrite(g.once_cmd, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, guest, guest_right, right_layer,
                         write_sc, write_index, conv.conv, push, neg == kXrG3NegSwapEyes, neg == kXrG3NegSkipped,
                         victim >= 0 ? t : -1, target.index);
      if (!ok) QLOG(ANDROID_LOG_ERROR, "g3 oracle: record failed; no sample");
    }
    if (ok) {
      ok = G3RecordReference(guest, guest_right, right_layer, width, height);
      if (!ok) QLOG(ANDROID_LOG_ERROR, "g3 oracle: reference record failed; no sample");
    }
    lock.lock();
    if (ok) {
      if (!production) command = g.once_cmd;
      reference = g.ref_cmd;
    } else {
      sample = false;
      if (victim >= 0) {
        g.target[victim].state.store(kXrG3Armed, std::memory_order_release);
        victim = -1;
      }
    }
  }
  if (!command) command = G3CachedWrite(lock, guest, guest_right, right_layer, t, target.index, conv.conv);
  if (!command) {
    if (victim >= 0) g.target[victim].state.store(kXrG3Armed, std::memory_order_release);
    target.state.store(kXrG3Armed, std::memory_order_release);
    ++g.pc.miss[kXrG3MissFailed];
    return false;
  }
  // The frame: serial and pose from the same sources as a ring slot (qx:4081-4090).
  target.serial = s.next_serial++;
  target.guest_key = uint64_t(reinterpret_cast<uintptr_t>(guest));
  HeadPose pose;
  uint64_t tag_sequence = 0;
  target.has_pose = PoseFor(target.guest_key, &pose, &tag_sequence);
  // Control 4: the pose handed with the write is corrupted at its source (one bit); the independent check at
  // release (a fresh tag lookup) and the layer check (the projection layer against that lookup) must fire.
  if (sample && neg == kXrG3NegPose && target.has_pose) pose.orientation[0] = XrG3FlipLowBit(pose.orientation[0]);
  g.pose[t] = pose;
  g.tag_sequence[t] = tag_sequence;
  g.has_right[t] = guest_right != VK_NULL_HANDLE;
  target.neg = sample ? neg : 0;
  target.oracle = 0;
  if (sample) {
    o.n = ++o.total;
    ++o.taken;
    o.neg = neg;
    o.conv = conv.conv;
    o.serial = target.serial;
    o.has_right = guest_right != VK_NULL_HANDLE;
    o.sc = uint32_t(t);
    o.index = target.index;
    target.oracle = o.n;
    o.state.store(1, std::memory_order_release);
  }
  const uint64_t value = ++g.values;
  target.g3_value = value;
  if (sample) o.value = value;
  AtomicMaxU64(g.issued, value);
  if (victim >= 0) {
    XrG3Target& v = g.target[victim];
    v.serial = 0;  // discard: never released (XrG3Decide stale)
    v.g3_value = value;
    v.guest_key = 0;
    v.has_pose = false;
    v.neg = 0;
    v.oracle = 0;
  }
  // P2: the publication is published "in a target" (4.3 step 6).
  s.post_next.valid = true;
  s.post_next.key = key;
  s.post_next.slot = kG3PostSlot;
  s.post_next.serial = target.serial;
  // xr_ts pair of this (swapchain, image), only around a plain write.
  g.ts_armed = -1;
  g.ts_handed = false;
  const bool ts_on = REXCVAR_GET(gta4_quest_xr_ts) != 0;
  g_xr_ts_on.store(ts_on, std::memory_order_relaxed);
  if (ts_on && !sample) {
    const size_t images = G3ImagesPerSwapchain();
    const uint32_t pairs = uint32_t(images * size_t(g.targets));
    const size_t pair = size_t(t) * images + target.index;
    if (pair < pairs && XrTsG3().Ensure(pairs, "g3") && pair < XrTsG3().begin.size()) {
      g.ts_value.resize(pairs, 0);
      g.ts_armed = int(pair);
    }
  }
  out->command = command;
  out->check = reference;
  out->fence = VK_NULL_HANDLE;
  out->slot = -1;
  out->post_check = false;
  out->g3_target = t;
  out->g3_victim = victim;
  out->g3_semaphore = g.timeline;
  out->g3_value = value;
  out->g3_signaled = false;
  return true;
}

// ring_mutex held (EndGuestCopy).
uint64_t G3EndWrite(const GuestCopy& copy, bool submitted) {
  State& s = S();
  G3& g = G();
  XrG3Target& target = g.target[copy.g3_target];
  uint64_t ticket = 0;
  // g3_signaled: the value is signalled for sure (in the write's own submit, by the empty signal submit, or from the
  // host). A submitted write always carries its signal in the same submit, so a target never stays kWritten with a
  // value nobody signals.
  if (copy.g3_signaled) {
    g.submit_ms += copy.submit_ms;
  } else {
    ++g.pc.signal_failed;
    G3Fail("timeline signal (submit and host signal failed)");
  }
  if (submitted) {
    ticket = ++s.copy_tickets;
    target.ticket = ticket;
    target.written_ns = G3NowNs();
    ++g.pc.applied;
    s.copies.fetch_add(1, std::memory_order_relaxed);
    g.tickets.emplace_back(copy.g3_value, ticket);
    if (s.post_next.valid && s.post_next.slot == kG3PostSlot) s.post_last = s.post_next;
    if (g.ts_armed >= 0 && g.ts_handed) {
      XrTsG3().pending[size_t(g.ts_armed)] = 1;
      g.ts_value[size_t(g.ts_armed)] = copy.g3_value;
    }
    if (copy.g3_victim >= 0) {
      XrG3Target& v = g.target[copy.g3_victim];
      v.ticket = ticket;
      v.written_ns = target.written_ns;
      v.state.store(kXrG3Written, std::memory_order_release);
    }
    target.state.store(kXrG3Written, std::memory_order_release);
  } else {
    // Nothing of the write ran (its value is still signalled by the presenter's signal submit): armed again.
    ++g.pc.submit_failed;
    if (target.oracle) g.oracle.state.store(0, std::memory_order_release);
    target.oracle = 0;
    if (copy.g3_victim >= 0) g.target[copy.g3_victim].state.store(kXrG3Armed, std::memory_order_release);
    target.state.store(kXrG3Armed, std::memory_order_release);
  }
  g.ts_armed = -1;
  g.ts_handed = false;
  s.post_next = NdPostLastCopy{};
  return ticket;
}

// ring_mutex held (UpdateFinishedWrites): tickets of writes whose value the timeline reached are done.
void G3UpdateTickets() {
  G3& g = G();
  if (g.tickets.empty()) return;
  const uint64_t done = G3Signaled();
  uint64_t ticket = 0;
  while (!g.tickets.empty() && g.tickets.front().first <= done) {
    ticket = std::max(ticket, g.tickets.front().second);
    g.tickets.pop_front();
  }
  if (ticket) AtomicMaxU64(S().copy_done_ticket, ticket);
}

// ---- the oracle thread (10.1): compares a released swapchain image with the reference of the same serial ----
void G3OracleMain() {
  State& s = S();
  G3& g = G();
  G3Oracle& o = g.oracle;
  for (;;) {
    {
      std::unique_lock<std::mutex> lock(o.mutex);
      o.cv.wait(lock, [&] { return o.stop || o.state.load(std::memory_order_acquire) == 2; });
      if (o.stop) return;
    }
    // The reference was recorded in the write's own submit, before its signal: wait for the value (host side).
    VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wait.semaphoreCount = 1;
    wait.pSemaphores = &g.timeline;
    wait.pValues = &o.value;
    const bool ref_ok = g.fn.WaitSemaphores(s.device, &wait, kG3OracleWaitNs) == VK_SUCCESS;
    const uint32_t w = g.width, h = g.height;
    const size_t image_size = size_t(w) * h * 4;
    const auto* sw = static_cast<const uint8_t*>(o.sw.mapped);
    const auto* ref = static_cast<const uint8_t*>(o.ref.mapped);
    XrG3JudgeIn in;
    in.neg = o.neg;
    in.eyes = 2;
    XrG3PokeTexel(w, h, &in.poke_x, &in.poke_y);
    XrG3Verdict verdict = kXrG3NoRef;
    if (ref_ok) {
      // layer 1 against the right reference (mono: the left one, as XR-2 writes it, qx:2466)
      const uint8_t* ref_eye[2] = {ref, o.has_right ? ref + image_size : ref};
      in.diff[0] = XrG3CompareEye(sw, ref_eye[0], w, h);
      in.diff[1] = XrG3CompareEye(sw + image_size, ref_eye[1], w, h);
      if (o.neg == kXrG3NegShift) {
        in.valid = XrG3ShiftVisible(ref_eye[0], w, h) || XrG3ShiftVisible(ref_eye[1], w, h);
      } else if (o.neg == kXrG3NegSwapEyes) {
        in.valid = o.has_right && std::memcmp(ref_eye[0], ref_eye[1], image_size) != 0;
      } else if (o.neg == kXrG3NegSkipped || o.neg == kXrG3NegWrongIndex) {
        in.valid = XrG3FillVisible(ref_eye[0], w, h) || XrG3FillVisible(ref_eye[1], w, h);
      }
      verdict = XrG3Judge(in);
    }
    ++o.verdicts[verdict];
    for (int eye = 0; eye < 2; ++eye) {
      const XrG3EyeDiff& d = in.diff[eye];
      QLOG(ANDROID_LOG_WARN,
           "xr-g3-oracle n=%u serial=%llu eye=%c conv=%s index=%u sc=%u neg=%u verdict=%s bytes=%zu first=(%u,%u,%u) "
           "delta=%d max_delta=%d %ux%u%s",
           o.n, (unsigned long long)o.serial, eye ? 'R' : 'L', XrG3ConvName(o.conv), o.index, o.sc, o.neg,
           XrG3VerdictName(verdict), d.bytes, d.first_x, d.first_y, d.first_c, d.first_delta, d.max_abs_delta, w, h,
           ref_ok ? "" : " (reference not signalled in 50 ms)");
    }
    if (ref_ok && !s.files_dir.empty() &&
        (verdict == kXrG3Diff || REXCVAR_GET(gta4_quest_xr_g3_oracle_ppm) != 0)) {
      const std::string base = s.files_dir + "/xr_g3_" + std::to_string(o.n);
      WriteGuestPpm(base + "_sw_left.ppm", sw, w, h);
      WriteGuestPpm(base + "_sw_right.ppm", sw + image_size, w, h);
      WriteGuestPpm(base + "_ref_left.ppm", ref, w, h);
      WriteGuestPpm(base + "_ref_right.ppm", o.has_right ? ref + image_size : ref, w, h);
    }
    o.state.store(0, std::memory_order_release);
  }
}

void G3OracleStop() {
  G3Oracle& o = G().oracle;
  if (!o.thread.joinable()) return;
  {
    std::lock_guard<std::mutex> lock(o.mutex);
    o.stop = true;
  }
  o.cv.notify_all();
  o.thread.join();
  o.stop = false;
  o.running.store(false, std::memory_order_release);
}

// The calibration objects (XR thread). Only when the GPU is done with them: a finished pass, or after DeviceWaitIdle
// (G3DestroyDeviceObjects). The worker is joined first (it reads the mapped buffers).
void G3CalibJoinWorker() {
  G3CalibJob& c = G().calib;
  if (c.worker.joinable()) c.worker.join();
}
void G3CalibDestroyObjects() {
  State& s = S();
  Device& d = s.vk;
  G3& g = G();
  G3CalibJob& c = g.calib;
  G3CalibJoinWorker();
  if (!g.fn_loaded || !g.fn_ok) return;
  G3Fn& f = g.fn;
  if (c.pool) d.DestroyCommandPool(s.device, c.pool, nullptr);
  if (c.fence) d.DestroyFence(s.device, c.fence, nullptr);
  if (c.descriptors) f.DestroyDescriptorPool(s.device, c.descriptors, nullptr);
  for (int l = 0; l < 2; ++l) {
    if (c.src_view[l]) f.DestroyImageView(s.device, c.src_view[l], nullptr);
    if (c.test_view[l]) f.DestroyImageView(s.device, c.test_view[l], nullptr);
    if (c.blit[l]) d.DestroyImage(s.device, c.blit[l], nullptr);
    if (c.blit_memory[l]) d.FreeMemory(s.device, c.blit_memory[l], nullptr);
  }
  if (c.src) d.DestroyImage(s.device, c.src, nullptr);
  if (c.src_memory) d.FreeMemory(s.device, c.src_memory, nullptr);
  if (c.test) d.DestroyImage(s.device, c.test, nullptr);
  if (c.test_memory) d.FreeMemory(s.device, c.test_memory, nullptr);
  G3DestroyBuffer(c.staging);
  G3DestroyBuffer(c.readback_blit);
  G3DestroyBuffer(c.readback_test);
  G3DestroyBuffer(c.lut_staging);
  c.pool = VK_NULL_HANDLE;
  c.commands[0] = c.commands[1] = VK_NULL_HANDLE;
  c.fence = VK_NULL_HANDLE;
  c.descriptors = VK_NULL_HANDLE;
  c.sets[0] = c.sets[1] = VK_NULL_HANDLE;
  for (int l = 0; l < 2; ++l) {
    c.src_view[l] = c.test_view[l] = VK_NULL_HANDLE;
    c.blit[l] = VK_NULL_HANDLE;
    c.blit_memory[l] = VK_NULL_HANDLE;
  }
  c.src = c.test = VK_NULL_HANDLE;
  c.src_memory = c.test_memory = VK_NULL_HANDLE;
  c.calib.reset();
  c.probe.reset();
}

// BeforeDestroyDevice (device idle, XR thread joined, ring_mutex held): every G3 object. (there is no leaked
// teardown any more; Presenter::Destroy always goes on to DeviceWaitIdle and destroys the session.)
void G3DestroyDeviceObjects() {
  State& s = S();
  Device& d = s.vk;
  G3& g = G();
  G3OracleStop();
  if (!g.fn_loaded || !g.fn_ok) {
    G3CalibJoinWorker();
    XrTsG3().Reset();
    return;
  }
  G3Fn& f = g.fn;
  G3CalibDestroyObjects();
  G3DropCache();
  if (g.once_pool) d.DestroyCommandPool(s.device, g.once_pool, nullptr);
  g.once_pool = VK_NULL_HANDLE;
  g.once_cmd = g.ref_cmd = VK_NULL_HANDLE;
  if (g.oracle.pool) d.DestroyCommandPool(s.device, g.oracle.pool, nullptr);
  g.oracle.pool = VK_NULL_HANDLE;
  g.oracle.commands.clear();
  if (g.oracle.fence) d.DestroyFence(s.device, g.oracle.fence, nullptr);
  g.oracle.fence = VK_NULL_HANDLE;
  G3DestroyBuffer(g.oracle.ref);
  G3DestroyBuffer(g.oracle.sw);
  if (g.pipe_hw) f.DestroyPipeline(s.device, g.pipe_hw, nullptr);
  if (g.pipe_lut) f.DestroyPipeline(s.device, g.pipe_lut, nullptr);
  if (g.pipe_probe) f.DestroyPipeline(s.device, g.pipe_probe, nullptr);
  if (g.layout) f.DestroyPipelineLayout(s.device, g.layout, nullptr);
  if (g.set_layout) f.DestroyDescriptorSetLayout(s.device, g.set_layout, nullptr);
  for (VkShaderModule m : {g.vs, g.fs_hw, g.fs_lut, g.fs_probe}) {
    if (m) f.DestroyShaderModule(s.device, m, nullptr);
  }
  if (g.lut_view) f.DestroyImageView(s.device, g.lut_view, nullptr);
  if (g.lut_image) d.DestroyImage(s.device, g.lut_image, nullptr);
  if (g.lut_memory) d.FreeMemory(s.device, g.lut_memory, nullptr);
  if (g.timeline) f.DestroySemaphore(s.device, g.timeline, nullptr);
  g.pipe_hw = g.pipe_lut = g.pipe_probe = VK_NULL_HANDLE;
  g.layout = VK_NULL_HANDLE;
  g.set_layout = VK_NULL_HANDLE;
  g.vs = g.fs_hw = g.fs_lut = g.fs_probe = VK_NULL_HANDLE;
  g.lut_view = VK_NULL_HANDLE;
  g.lut_image = VK_NULL_HANDLE;
  g.lut_memory = VK_NULL_HANDLE;
  g.timeline = VK_NULL_HANDLE;
  XrTsG3().Reset();
  g.ts_value.clear();
  g.tickets.clear();
  g.ready.store(false);
  g.calibrated.store(false);
  g.fn_loaded = g.fn_ok = false;
}

// (CreateVulkanDevice, before the XR thread starts and before Active(): nobody else touches G): every field back to
// its launch state for a new VkDevice, so a re-created device does not inherit retire / failed / the target states
// / the calibration verdicts of the last one. The previous device's objects were destroyed by
// G3DestroyDeviceObjects (BeforeDestroyDevice); handles still set here belonged to it and are only forgotten.
void G3ResetForDevice(int mode, int targets, bool format_list) {
  G3& g = G();
  G3OracleStop();
  G3CalibJoinWorker();
  g.mode.store(mode, std::memory_order_release);
  g.targets = targets;
  g.format_list = format_list;
  g.fn_loaded = g.fn_ok = false;
  g.fn = G3Fn{};
  for (int i = 0; i < kXrG3MaxTargets; ++i) {
    XrG3Target& t = g.target[i];
    t.state.store(kXrG3None, std::memory_order_relaxed);
    t.arm_seq.store(0, std::memory_order_relaxed);
    t.index = 0;
    t.serial = t.g3_value = t.guest_key = t.ticket = t.written_ns = 0;
    t.has_pose = false;
    t.oracle = t.neg = 0;
    g.pose[i] = HeadPose{};
    g.tag_sequence[i] = 0;
    g.has_right[i] = false;
    g.sw[i] = G3Sw{};
  }
  g.width = g.height = 0;
  g.sw_generation = 0;
  for (std::atomic<bool>* flag : {&g.ready, &g.calibrated, &g.failed, &g.retire, &g.suspend, &g.hold, &g.hw_ok,
                                  &g.lut_ok}) {
    flag->store(false, std::memory_order_relaxed);
  }
  g.failed_why.store("", std::memory_order_relaxed);
  for (int c = 0; c < 4; ++c) g.srgb_fill[c] = float(kXrG3Fill[c]) / 255.0f;
  g.vs = g.fs_hw = g.fs_lut = g.fs_probe = VK_NULL_HANDLE;
  g.set_layout = VK_NULL_HANDLE;
  g.layout = VK_NULL_HANDLE;
  g.pipe_hw = g.pipe_lut = g.pipe_probe = VK_NULL_HANDLE;
  g.lut_image = VK_NULL_HANDLE;
  g.lut_memory = VK_NULL_HANDLE;
  g.lut_view = VK_NULL_HANDLE;
  g.timeline = VK_NULL_HANDLE;
  g.issued.store(0, std::memory_order_relaxed);
  g.values = 0;
  g.arm_seq = 0;
  g.cache_pool = VK_NULL_HANDLE;
  g.cache.clear();
  g.cache_epoch = 0;
  g.desc_pool = VK_NULL_HANDLE;
  g.guests.clear();
  g.once_pool = VK_NULL_HANDLE;
  g.once_cmd = g.ref_cmd = VK_NULL_HANDLE;
  g.last_conv = 0;
  g.conv_ignored_logged = false;
  g.tickets.clear();
  g.pc = XrG3Counters{};
  g.record_ms = g.submit_ms = 0.0;
  g.ts_value.clear();
  g.ts_armed = -1;
  g.ts_handed = false;
  G3Oracle& o = g.oracle;
  o.stop = false;
  o.running.store(false, std::memory_order_relaxed);
  o.state.store(0, std::memory_order_relaxed);
  o.n = o.neg = o.conv = o.index = o.sc = 0;
  o.serial = o.value = 0;
  o.has_right = false;
  o.shift_or_swap_valid = true;
  o.ref = G3Buffer{};
  o.sw = G3Buffer{};
  o.pool = VK_NULL_HANDLE;
  o.commands.clear();
  o.fence = VK_NULL_HANDLE;
  o.rb_sc = -1;
  o.rb_index = -1;
  o.latched = o.taken = o.total = 0;
  for (std::atomic<uint32_t>& v : o.verdicts) v.store(0, std::memory_order_relaxed);
  G3CalibJob& c = g.calib;
  c.stage = kG3CalibNone;
  c.w = c.h = 0;
  c.src = c.test = VK_NULL_HANDLE;
  c.src_memory = c.test_memory = VK_NULL_HANDLE;
  for (int l = 0; l < 2; ++l) {
    c.blit[l] = VK_NULL_HANDLE;
    c.blit_memory[l] = VK_NULL_HANDLE;
    c.src_view[l] = c.test_view[l] = VK_NULL_HANDLE;
    c.commands[l] = VK_NULL_HANDLE;
    c.sets[l] = VK_NULL_HANDLE;
  }
  c.staging = c.readback_blit = c.readback_test = c.lut_staging = G3Buffer{};
  c.pool = VK_NULL_HANDLE;
  c.fence = VK_NULL_HANDLE;
  c.descriptors = VK_NULL_HANDLE;
  c.worker_done.store(false, std::memory_order_relaxed);
  c.calib.reset();
  c.probe.reset();
  c.hw = c.lut = XrG3CalibMatch{};
}
