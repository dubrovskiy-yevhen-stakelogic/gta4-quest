// Driver statistics of the translated shaders that run most, per pass class. Included by
// graphics_system.cpp inside rex::graphics::gta4_native (after quest/deferred: it uses NdShortName).
//
//LAUNCH (args.txt; every switch below is read once, at renderer init):
//   --gta4_quest_k1_stats=N   on: count draws over N recorded frames per dump (0 = off: k1_ stays
//                             null, the three hooks test one pointer, nothing else changes)
//   --gta4_quest_k1_cold=true (default) a memory-only pipeline cache under K1: the stored cache and
//                             its recipes are neither loaded nor saved, so every pipeline is
//                             compiled with the capture flag (a driver cache hit may carry no
//                             statistics) and the next normal launch finds its cache untouched.
//                             Cost: every pipeline compiles on first use (hitches after launch).
//   --gta4_quest_k1_ir=K      also VK_PIPELINE_CREATE_CAPTURE_INTERNAL_REPRESENTATIONS_BIT_KHR on
//                             every draw pipeline; the dump writes the text IRs (Adreno: ISA
//                             disassembly, if the driver offers it) of the K most-drawn pipelines
//                             to <files>/k1_ir/P<id>_e<exe>_<stage>_<ir>.txt
// Live (hot reload): --gta4_quest_k1_top=T rows per table (default 25); --gta4_quest_k1_auto=F arms
// a dump at recorded frame F (0 = never).
// ARM: create <files>/k1_request (polled every 30 recorded frames; deleted when taken) or
// gta4_quest_k1_auto. The N frames after the arm are counted, then <files>/k1_stats.txt (and a
// copy k1_stats_<dump>.txt) is written and a summary goes to logcat (tag GTA4K1). Re-armable.
//
// DEVICE: VK_KHR_pipeline_executable_properties + pipelineExecutableInfo are requested and enabled
// on Android whenever the driver offers them (vulkan_device.cpp, upstream "TEMP" code, unchanged:
// the default device already has them; no extra device hook is needed). K1Init sets
// g_capture_pipeline_statistics (VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR at both draw
// pipeline creation sites: GetOrCreatePipeline and NativePipelineRecipe::Create, which also build
// the C1a variants and the A-full member pipelines) only when the device enabled the feature;
// without it the dump still has the draw counts (capture=0, no exe lines).
//
// WHAT IS COUNTED (recorder thread):
//   * every draw that reaches the end of BindCommonDrawState (the pipeline it binds: the stock
//     pipeline, or its C1a / override variant) -> a stock row (S). The stereo layer replays the
//     right eye from the same command buffer with the same pipelines: counts are per title draw,
//     both eyes execute each one;
//   * every merged A-full run issue (nd_af_member.inc NdAfLiveIssue, gta4_quest_nd_runs 2) -> a
//     member row (M) of the member pipeline: issues and the title draws merged into them. Members
//     of a normal live run were also counted on their stock row (bound, their draw skipped);
//     members of a head-issued run were not (the record loop skipped them).
//   Pass class of a stock draw (first match; per frame, from the draw's target and light role):
//     light   light role sun / local light / stencil mark / ambient volume (kGlobalContribution,
//             kLocalContribution, kLocalStencilSetup, kAmbientVolume); the first one closes the
//             frame's G-buffer;
//     refl    a reflection target;
//     hdr     a colour attachment in R16G16B16A16_SFLOAT (97) or B10G11R11_UFLOAT (122);
//     gbuf    before the G-buffer closes: RT0..RT2 4-byte UNORM + depth (the G-buffer shape, as
//             nd_common.inc NdGbufTargetSet), or 4-byte UNORM / no colour on that depth surface;
//     shadow  depth only (shadow cascades and any other depth-only pass; see tgt=);
//     post    everything else (RGBA8 / R32F post passes, late RGBA8 passes, ...).
//   Member rows: gbuf, or shadow for a sun shadow run (run.shadow), or refl for a reflection-capture
//   run (run.refl, REFL).
//
// FILE (k1_stats.txt):
//   k1 dump=<n> frames=<F> recorded_draws=<D> per_frame=<x> pipelines=<n> member_issues_f=<x>
//      member_draws_f=<x> capture=<0|1> ir=<K> cold=<0|1> device="<name>" driver=0x<hex> api=<a.b.c>
//   class <c> draws_f=<x> share=<%> pipelines=<n>
//   == class <c> top <T>
//   <c> #<i> P<id> <S|M> draws_f=<class draws per frame> share=<% of the class> vs=<name>:<hash16>
//      ps=<name>:<hash16> roles=<hex: bit LightPassRole> tgt=<WxH:c<fmt,..>:d<fmt>>[+<n>]
//      [| exe summaries: <stage>:instr=..,regs=..,spill=..,waves=..]
//   == by PS top <T> / == by VS top <T>   (stock rows only, summed over pipelines)
//   ps #<i> <name>:<hash16> draws_f=<x> pipelines=<n> class=<main class> rep=P<id>
//   == pipelines        (every P referenced above; P ids rank all rows by draws, members by merged
//                        draws)
//   P<id> <S|M> draws_f=<x> [members_f=<x> issues_f=<x> stock=P<id>] classes=<c>:<x>,.. vs=.. ps=..
//      roles=.. tgt=..
//     exe<i> stage=<VS|FS|..> name="<driver name>" subgroup=<n> instr=.. regs=.. spill=.. waves=..
//        | <Stat_Name>=<value> ...   (every statistic the driver reports, names with '_' for spaces)
//   == stat legend      <Stat_Name>: <driver description> (each name once)
//   k1 done
// Optional per-scope pipelineStatisticsQuery (FS / VS invocations per G-buffer / light / ... class)
// is the existing gta4_quest_nd_stats (quest/deferred/nd_stats.inc, needs
// --gta4_quest_nd_stats_feature=true at launch); k1_run.sh takes it in the same session.

REXCVAR_DEFINE_UINT32(gta4_quest_k1_stats, 0, "GTA IV/Diagnostics",
                      "K1: driver shader statistics (VK_KHR_pipeline_executable_properties) of "
                      "the most-drawn pipelines per pass class, N recorded frames per dump, armed by "
                      "<files>/k1_request; written to <files>/k1_stats.txt (0 = off; launch only)");
REXCVAR_DEFINE_UINT32(gta4_quest_k1_top, 25, "GTA IV/Diagnostics",
                      "K1: rows per class / shader table in k1_stats.txt")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_k1_ir, 0, "GTA IV/Diagnostics",
                      "K1: capture internal representations too and write the text IRs of the K "
                      "most-drawn pipelines to <files>/k1_ir (0 = off; launch only)");
REXCVAR_DEFINE_BOOL(gta4_quest_k1_cold, true, "GTA IV/Diagnostics",
                    "K1: with gta4_quest_k1_stats, a memory-only pipeline cache (no load / save / "
                    "recipes) so every pipeline is compiled with the statistics flag (launch only)");
REXCVAR_DEFINE_UINT32(gta4_quest_k1_auto, 0, "GTA IV/Diagnostics",
                      "K1: arm a dump at this recorded frame (0 = only <files>/k1_request)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

struct Gta4NativeGraphicsSystem::K1State {
  enum Class : uint8_t { kGbuf, kLight, kHdr, kPost, kShadow, kRefl, kClassCount };
  static constexpr const char* kClassNames[kClassCount] = {"gbuf", "light", "hdr", "post", "shadow", "refl"};
  struct Target {
    uint32_t w = 0, h = 0, mask = 0, depth = 0;
    std::array<uint32_t, 4> colors{};
    uint64_t count = 0;
    bool Same(const Target& o) const {
      return w == o.w && h == o.h && mask == o.mask && depth == o.depth && colors == o.colors;
    }
  };
  struct Entry {
    bool seen = false, member = false;
    VkPipeline stock = VK_NULL_HANDLE;  // member row: the run's stock pipeline
    uint64_t vs_hash = 0, ps_hash = 0;
    std::string vs_name = "-", ps_name = "-";
    uint64_t draws = 0;    // stock: recorded binds; member: merged issues
    uint64_t members = 0;  // member: title draws merged into its issues
    std::array<uint64_t, kClassCount> class_draws{};
    uint32_t roles = 0;  // bit LightPassRole (stock draws)
    std::vector<Target> targets;
    uint64_t Weight() const { return member ? members : draws; }
  };
  struct Stat {
    std::string name, value, description;
  };
  struct Exe {
    std::string name, stage;
    uint32_t subgroup = 0;
    std::vector<Stat> stats;
  };

  const ui::vulkan::VulkanDevice* device = nullptr;
  PFN_vkGetPipelineExecutablePropertiesKHR props = nullptr;
  PFN_vkGetPipelineExecutableStatisticsKHR stats = nullptr;
  PFN_vkGetPipelineExecutableInternalRepresentationsKHR irs = nullptr;
  bool capture = false, cold = false;
  uint32_t ir_top = 0, frames_wanted = 0;

  std::mutex mutex;  // entries / counters (recorder thread; the lock is only taken while armed)
  std::atomic<bool> armed{false};
  uint32_t frames = 0, dumps = 0;
  uint64_t frame_counter = 0;
  uint64_t draws = 0, member_issues = 0, member_draws = 0;
  std::array<uint64_t, kClassCount> class_draws{};
  std::unordered_map<VkPipeline, Entry> entries;
  // Per frame: the G-buffer depth surface (handle) and whether a light draw closed the G-buffer.
  uint32_t gbuf_depth = 0;
  bool gbuf_depth_valid = false, gbuf_closed = false;

  static void Log(const std::string& line) {
#if REX_PLATFORM_ANDROID
    __android_log_write(ANDROID_LOG_WARN, "GTA4K1", line.c_str());
#else
    REXLOG_INFO("GTA4K1: {}", line);
#endif
  }
  static std::string Sanitize(const char* text) {
    std::string out;
    for (const char* c = text; c && *c; ++c) {
      const char ch = *c;
      const bool keep = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                        ch == '-' || ch == '.';
      if (keep) out += ch;
      else if (!out.empty() && out.back() != '_') out += '_';
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out.empty() ? std::string("-") : out;
  }
  static std::string Lower(std::string text) {
    for (char& ch : text)
      if (ch >= 'A' && ch <= 'Z') ch = char(ch - 'A' + 'a');
    return text;
  }
  static std::string StageName(VkShaderStageFlags stages) {
    std::string out;
    const auto add = [&](VkShaderStageFlags bit, const char* name) {
      if (!(stages & bit)) return;
      if (!out.empty()) out += '+';
      out += name;
    };
    add(VK_SHADER_STAGE_VERTEX_BIT, "VS");
    add(VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, "TCS");
    add(VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, "TES");
    add(VK_SHADER_STAGE_GEOMETRY_BIT, "GS");
    add(VK_SHADER_STAGE_FRAGMENT_BIT, "FS");
    add(VK_SHADER_STAGE_COMPUTE_BIT, "CS");
    return out.empty() ? std::string("none") : out;
  }
  static std::string TargetKey(const Target& t) {
    std::string out = fmt::format("{}x{}:c", t.w, t.h);
    bool first = true;
    for (uint32_t i = 0; i < 4; ++i) {
      if (!(t.mask & (1u << i))) continue;
      out += fmt::format("{}{}", first ? "" : ",", t.colors[i]);
      first = false;
    }
    if (first) out += '-';
    out += t.depth ? fmt::format(":d{}", t.depth) : std::string(":d-");
    return out;
  }
  // "Instruction Count" -> instr, "... register ..." / "GPR" -> regs, "spill" -> spill, "wave" ->
  // waves: the first statistic whose lower-case name matches (the driver's own names stay in the
  // full list after '|').
  static std::string Summary(const Exe& exe) {
    const auto pick = [&](const char* a, const char* b, const char* not_a) -> std::string {
      for (const Stat& s : exe.stats) {
        const std::string n = Lower(s.name);
        if ((n.find(a) != std::string::npos || (b && n.find(b) != std::string::npos)) &&
            (!not_a || n.find(not_a) == std::string::npos))
          return s.value;
      }
      return "?";
    };
    std::string instr = pick("instruction", nullptr, "preamble");
    if (instr == "?") instr = pick("instruction", nullptr, nullptr);
    return fmt::format("instr={} regs={} spill={} waves={}", instr, pick("register", "gpr", "half"),
                       pick("spill", nullptr, nullptr), pick("wave", nullptr, nullptr));
  }

  std::vector<Exe> Describe(VkPipeline pipeline) const {
    std::vector<Exe> out;
    if (!capture || !pipeline) return out;
    const VkDevice vk_device = device->device();
    VkPipelineInfoKHR info{VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR};
    info.pipeline = pipeline;
    uint32_t count = 0;
    if (props(vk_device, &info, &count, nullptr) != VK_SUCCESS || !count) return out;
    std::vector<VkPipelineExecutablePropertiesKHR> executables(
        count, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR});
    if (props(vk_device, &info, &count, executables.data()) != VK_SUCCESS) return out;
    executables.resize(count);
    for (uint32_t index = 0; index < count; ++index) {
      Exe exe;
      exe.name = executables[index].name;
      exe.stage = StageName(executables[index].stages);
      exe.subgroup = executables[index].subgroupSize;
      VkPipelineExecutableInfoKHR executable{VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR};
      executable.pipeline = pipeline;
      executable.executableIndex = index;
      uint32_t statistic_count = 0;
      if (stats(vk_device, &executable, &statistic_count, nullptr) == VK_SUCCESS && statistic_count) {
        std::vector<VkPipelineExecutableStatisticKHR> statistics(
            statistic_count, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR});
        const VkResult result = stats(vk_device, &executable, &statistic_count, statistics.data());
        if (result == VK_SUCCESS || result == VK_INCOMPLETE) {
          statistics.resize(statistic_count);
          for (const auto& statistic : statistics) {
            Stat s;
            s.name = Sanitize(statistic.name);
            s.description = statistic.description;
            switch (statistic.format) {
              case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR:
                s.value = statistic.value.b32 ? "1" : "0";
                break;
              case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR:
                s.value = fmt::format("{}", statistic.value.i64);
                break;
              case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR:
                s.value = fmt::format("{}", statistic.value.u64);
                break;
              case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_FLOAT64_KHR:
                s.value = fmt::format("{:.6g}", statistic.value.f64);
                break;
              default:
                s.value = "?";
                break;
            }
            exe.stats.push_back(std::move(s));
          }
        }
      }
      out.push_back(std::move(exe));
    }
    return out;
  }

  // Text IRs of every executable of `pipeline` into <dir>/P<id>_e<i>_<stage>_<ir>.txt; returns the
  // number of files written.
  uint32_t WriteIrs(VkPipeline pipeline, uint32_t id, const std::filesystem::path& dir) const {
    if (!irs || !capture || !pipeline) return 0;
    const VkDevice vk_device = device->device();
    VkPipelineInfoKHR info{VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR};
    info.pipeline = pipeline;
    uint32_t count = 0;
    if (props(vk_device, &info, &count, nullptr) != VK_SUCCESS || !count) return 0;
    std::vector<VkPipelineExecutablePropertiesKHR> executables(
        count, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR});
    if (props(vk_device, &info, &count, executables.data()) != VK_SUCCESS) return 0;
    uint32_t written = 0;
    for (uint32_t index = 0; index < count; ++index) {
      VkPipelineExecutableInfoKHR executable{VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR};
      executable.pipeline = pipeline;
      executable.executableIndex = index;
      uint32_t ir_count = 0;
      if (irs(vk_device, &executable, &ir_count, nullptr) != VK_SUCCESS || !ir_count) continue;
      std::vector<VkPipelineExecutableInternalRepresentationKHR> list(
          ir_count, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INTERNAL_REPRESENTATION_KHR});
      // Second call: sizes (pData null), third: the data.
      VkResult result = irs(vk_device, &executable, &ir_count, list.data());
      if (result != VK_SUCCESS && result != VK_INCOMPLETE) continue;
      list.resize(ir_count);
      std::vector<std::vector<char>> data(ir_count);
      for (uint32_t i = 0; i < ir_count; ++i) {
        data[i].resize(list[i].dataSize + 1, 0);
        list[i].pData = list[i].dataSize ? data[i].data() : nullptr;
      }
      result = irs(vk_device, &executable, &ir_count, list.data());
      if (result != VK_SUCCESS && result != VK_INCOMPLETE) continue;
      for (uint32_t i = 0; i < ir_count && i < list.size(); ++i) {
        if (!list[i].isText || !list[i].pData || !list[i].dataSize) continue;
        const auto path = dir / fmt::format("P{}_e{}_{}_{}.txt", id, index,
                                            StageName(executables[index].stages), Sanitize(list[i].name));
        if (FILE* file = std::fopen(path.string().c_str(), "wb")) {
          std::fprintf(file, "# %s / %s: %s\n", executables[index].name, list[i].name, list[i].description);
          std::fwrite(list[i].pData, 1, std::strlen(static_cast<const char*>(list[i].pData)), file);
          std::fclose(file);
          ++written;
        }
      }
    }
    return written;
  }

  void ResetCounts() {
    frames = 0;
    draws = member_issues = member_draws = 0;
    class_draws = {};
    entries.clear();
  }
};

void Gta4NativeGraphicsSystem::K1Init(const ui::vulkan::VulkanDevice* vulkan_device) {
  if (!vulkan_device) return;
  if (k1_) {
    // InitializeNativeRendererObjects runs again after the recovery rebuild
    // (DestroyNativeRendererObjects destroyed every draw pipeline of native_pipelines_ and the A-full
    // members). Entries of an open window hold those dead VkPipeline handles (and the driver may hand
    // the same handle values to new pipelines): drop the window instead of describing them in
    // K1Report. The flags (g_capture_pipeline_statistics / g_quest_k1_pipeline_flags) and the cold
    // cache stay as set, so the rebuilt pipelines are captured too.
    K1State& k = *k1_;
    bool dropped = false;
    {
      std::lock_guard<std::mutex> lock(k.mutex);
      dropped = k.armed.load(std::memory_order_relaxed);
      k.armed.store(false, std::memory_order_relaxed);
      k.ResetCounts();
      k.gbuf_depth_valid = k.gbuf_closed = false;
    }
    k.device = vulkan_device;
    K1State::Log(fmt::format("k1 renderer rebuilt: counts cleared{}", dropped ? ", open window dropped (re-arm)" : ""));
    return;
  }
  const uint32_t frames = REXCVAR_GET(gta4_quest_k1_stats);
  if (!frames) return;
  auto k = std::make_shared<K1State>();
  k->device = vulkan_device;
  k->frames_wanted = frames;
  k->cold = REXCVAR_GET(gta4_quest_k1_cold);
  k->ir_top = REXCVAR_GET(gta4_quest_k1_ir);
  if (vulkan_device->pipeline_statistics_enabled()) {
    const auto& ifn = vulkan_device->vulkan_instance()->functions();
    const VkDevice vk_device = vulkan_device->device();
    k->props = reinterpret_cast<PFN_vkGetPipelineExecutablePropertiesKHR>(
        ifn.vkGetDeviceProcAddr(vk_device, "vkGetPipelineExecutablePropertiesKHR"));
    k->stats = reinterpret_cast<PFN_vkGetPipelineExecutableStatisticsKHR>(
        ifn.vkGetDeviceProcAddr(vk_device, "vkGetPipelineExecutableStatisticsKHR"));
    k->irs = reinterpret_cast<PFN_vkGetPipelineExecutableInternalRepresentationsKHR>(
        ifn.vkGetDeviceProcAddr(vk_device, "vkGetPipelineExecutableInternalRepresentationsKHR"));
  }
  k->capture = k->props && k->stats;
  if (k->capture) {
    // Before the pipeline cache / recipe replay (K1Init runs first in InitializeNativeRendererObjects):
    // every draw pipeline of the session is created with the flags.
    g_capture_pipeline_statistics.store(true, std::memory_order_relaxed);
    if (k->ir_top && k->irs)
      g_quest_k1_pipeline_flags.store(uint32_t(VK_PIPELINE_CREATE_CAPTURE_INTERNAL_REPRESENTATIONS_BIT_KHR),
                                      std::memory_order_relaxed);
  }
  K1State::Log(fmt::format("k1 init frames={} pipelineExecutableInfo={} capture={} ir={} ir_fn={} cold={} "
                           "(arm: touch <files>/k1_request)",
                           frames, vulkan_device->pipeline_statistics_enabled() ? 1 : 0, k->capture ? 1 : 0,
                           k->ir_top, k->irs ? 1 : 0, k->cold ? 1 : 0));
  k1_ = std::move(k);
}

bool Gta4NativeGraphicsSystem::K1ColdCache() const { return k1_ && k1_->cold; }

void Gta4NativeGraphicsSystem::K1BeginFrame() {
  K1State& k = *k1_;
  ++k.frame_counter;
  bool report = false;
  {
    std::lock_guard<std::mutex> lock(k.mutex);
    k.gbuf_depth_valid = k.gbuf_closed = false;
    if (k.armed.load(std::memory_order_relaxed) && ++k.frames >= k.frames_wanted) {
      k.armed.store(false, std::memory_order_relaxed);
      report = true;
    }
  }
  if (report) {
    K1Report();
    return;
  }
  if (k.armed.load(std::memory_order_relaxed)) return;
  const uint32_t auto_frame = REXCVAR_GET(gta4_quest_k1_auto);
  bool arm = auto_frame && k.frame_counter == auto_frame;
  if (!arm && !(k.frame_counter % 30)) {
    std::error_code error;
    const auto request = rex::filesystem::GetUserFolder() / "k1_request";
    if (std::filesystem::exists(request, error)) {
      std::filesystem::remove(request, error);
      arm = true;
    }
  }
  if (!arm) return;
  {
    std::lock_guard<std::mutex> lock(k.mutex);
    k.ResetCounts();
    k.armed.store(true, std::memory_order_relaxed);  // this frame is the first counted one
  }
  K1State::Log(fmt::format("k1 armed at frame {}: {} frames", k.frame_counter, k.frames_wanted));
}

void Gta4NativeGraphicsSystem::K1NoteDraw(const NativeCommand& command, VkPipeline pipeline,
                                          const NativeRenderingTarget& target) {
  K1State& k = *k1_;
  if (!k.armed.load(std::memory_order_relaxed) || !pipeline) return;
  std::lock_guard<std::mutex> lock(k.mutex);
  if (!k.armed.load(std::memory_order_relaxed)) return;
  // Pass class (see the header).
  const uint32_t depth_handle =
      target.depth_stencil_attachment_active && target.depth_surface ? target.depth_surface->descriptor.handle : 0;
  uint8_t cls = K1State::kPost;
  bool hdr = false, all_unorm = true;
  uint32_t colors = 0;
  for (uint32_t i = 0; i < kRenderTargetCount && i < 4; ++i) {
    if (!(target.color_attachment_mask & (1u << i))) continue;
    ++colors;
    const VkFormat format = target.color_formats[i];
    if (format == VK_FORMAT_R16G16B16A16_SFLOAT || format == VK_FORMAT_B10G11R11_UFLOAT_PACK32) hdr = true;
    if (!NdIsGbufColorFormat(format)) all_unorm = false;
  }
  switch (command.lighting.role) {
    case LightPassRole::kGlobalContribution:
    case LightPassRole::kLocalContribution:
    case LightPassRole::kLocalStencilSetup:
    case LightPassRole::kAmbientVolume:
      cls = K1State::kLight;
      if (k.gbuf_depth_valid) k.gbuf_closed = true;
      break;
    default:
      if (target.is_reflection) {
        cls = K1State::kRefl;
      } else if (hdr) {
        cls = K1State::kHdr;
      } else if (!k.gbuf_closed && depth_handle && (target.color_attachment_mask & 0x7u) == 0x7u &&
                 colors == 3 && all_unorm) {
        cls = K1State::kGbuf;
        k.gbuf_depth = depth_handle;
        k.gbuf_depth_valid = true;
      } else if (!k.gbuf_closed && k.gbuf_depth_valid && depth_handle == k.gbuf_depth && all_unorm) {
        cls = K1State::kGbuf;  // a subset of the G-buffer RTs, or depth only, on its depth
      } else if (!colors && depth_handle) {
        cls = K1State::kShadow;
      }
      break;
  }
  K1State::Entry& e = k.entries[pipeline];
  if (!e.seen) {
    e.seen = true;
    const NativePipelineState* state = command.pipeline_state.get();
    const NativeShader* vs = state ? state->vertex_shader_resource : nullptr;
    const NativeShader* ps = state ? state->pixel_shader_resource : nullptr;
    if (vs) {
      e.vs_hash = vs->hash;
      e.vs_name = std::string(NdShortName(vs->filename));
    }
    if (ps) {
      e.ps_hash = ps->hash;
      e.ps_name = std::string(NdShortName(ps->filename));
    }
  }
  ++e.draws;
  ++e.class_draws[cls];
  e.roles |= 1u << std::min<uint32_t>(uint32_t(command.lighting.role), 31u);
  ++k.draws;
  ++k.class_draws[cls];
  K1State::Target t;
  t.w = target.logical_width ? target.logical_width : target.width;
  t.h = target.logical_height ? target.logical_height : target.height;
  t.mask = target.color_attachment_mask & 0xFu;
  for (uint32_t i = 0; i < 4 && i < kRenderTargetCount; ++i)
    if (t.mask & (1u << i)) t.colors[i] = uint32_t(target.color_formats[i]);
  t.depth = target.depth_stencil_attachment_active ? uint32_t(target.depth_format) : 0u;
  for (K1State::Target& known : e.targets) {
    if (known.Same(t)) {
      ++known.count;
      return;
    }
  }
  if (e.targets.size() < 16) {
    t.count = 1;
    e.targets.push_back(t);
  }
}

void Gta4NativeGraphicsSystem::K1NoteMemberIssue(VkPipeline member, VkPipeline stock, uint32_t members,
                                                 bool shadow, bool refl) {
  K1State& k = *k1_;
  if (!k.armed.load(std::memory_order_relaxed) || !member) return;
  std::lock_guard<std::mutex> lock(k.mutex);
  if (!k.armed.load(std::memory_order_relaxed)) return;
  K1State::Entry& e = k.entries[member];
  if (!e.seen) {
    e.seen = true;
    e.member = true;
    e.stock = stock;
  }
  // (REFL) a reflection-capture run (nd_af_refl.inc) is class refl, as its stock draws.
  const uint8_t cls = shadow ? K1State::kShadow : refl ? K1State::kRefl : K1State::kGbuf;
  ++e.draws;
  e.members += members;
  e.class_draws[cls] += members;
  ++k.member_issues;
  k.member_draws += members;
}

void Gta4NativeGraphicsSystem::K1Report() {
  K1State& k = *k1_;
  using Entry = K1State::Entry;
  struct Row {
    VkPipeline pipeline = VK_NULL_HANDLE;
    Entry e;
    uint32_t id = 0;
    bool detail = false;
  };
  std::vector<Row> rows;
  uint32_t frames = 0;
  uint64_t draws = 0, member_issues = 0, member_draws = 0;
  std::array<uint64_t, K1State::kClassCount> class_draws{};
  {
    std::lock_guard<std::mutex> lock(k.mutex);
    frames = std::max<uint32_t>(1, k.frames);
    draws = k.draws;
    member_issues = k.member_issues;
    member_draws = k.member_draws;
    class_draws = k.class_draws;
    rows.reserve(k.entries.size());
    for (const auto& [pipeline, entry] : k.entries) rows.push_back({pipeline, entry, 0, false});
    k.entries.clear();
  }
  ++k.dumps;
  const uint32_t top = std::max<uint32_t>(1, REXCVAR_GET(gta4_quest_k1_top));
  const double f = double(frames);
  // P ids: all rows by draws (members by merged draws).
  std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.e.Weight() > b.e.Weight(); });
  std::unordered_map<VkPipeline, size_t> index_of;
  for (size_t i = 0; i < rows.size(); ++i) {
    rows[i].id = uint32_t(i + 1);
    index_of.emplace(rows[i].pipeline, i);
  }
  // Member rows: the stock pipeline's shaders.
  for (Row& r : rows) {
    if (!r.e.member) continue;
    const auto it = index_of.find(r.e.stock);
    if (it == index_of.end()) continue;
    const Entry& s = rows[it->second].e;
    r.e.vs_hash = s.vs_hash;
    r.e.ps_hash = s.ps_hash;
    r.e.vs_name = s.vs_name;
    r.e.ps_name = s.ps_name;
    r.e.targets = s.targets;
  }
  std::unordered_map<VkPipeline, std::vector<K1State::Exe>> described;
  const auto describe = [&](size_t i) -> const std::vector<K1State::Exe>& {
    auto it = described.find(rows[i].pipeline);
    if (it == described.end()) it = described.emplace(rows[i].pipeline, k.Describe(rows[i].pipeline)).first;
    return it->second;
  };
  const auto target_text = [](const Entry& e) {
    if (e.targets.empty()) return std::string("-");
    const auto best = std::max_element(e.targets.begin(), e.targets.end(),
                                       [](const auto& a, const auto& b) { return a.count < b.count; });
    std::string out = K1State::TargetKey(*best);
    if (e.targets.size() > 1) out += fmt::format("+{}", e.targets.size() - 1);
    return out;
  };
  const auto exe_brief = [&](size_t i) {
    std::string out;
    for (const K1State::Exe& exe : describe(i)) {
      out += fmt::format("{}{}:{}", out.empty() ? " | " : " ; ", exe.stage, K1State::Summary(exe));
    }
    return out;
  };
  const auto main_class = [](const Entry& e) {
    size_t best = 0;
    for (size_t c = 1; c < e.class_draws.size(); ++c)
      if (e.class_draws[c] > e.class_draws[best]) best = c;
    return best;
  };

  std::vector<std::string> lines;
  const auto& props = k.device->properties();
  lines.push_back(fmt::format(
      "k1 dump={} frames={} recorded_draws={} per_frame={:.1f} pipelines={} member_issues_f={:.1f} "
      "member_draws_f={:.1f} capture={} ir={} cold={} device=\"{}\" driver=0x{:08X} api={}.{}.{}",
      k.dumps, frames, draws, draws / f, rows.size(), member_issues / f, member_draws / f, k.capture ? 1 : 0,
      k.ir_top, k.cold ? 1 : 0, props.deviceName, props.driverVersion, VK_API_VERSION_MAJOR(props.apiVersion),
      VK_API_VERSION_MINOR(props.apiVersion), VK_API_VERSION_PATCH(props.apiVersion)));
  for (size_t c = 0; c < K1State::kClassCount; ++c) {
    size_t pipelines = 0;
    for (const Row& r : rows)
      if (!r.e.member && r.e.class_draws[c]) ++pipelines;
    lines.push_back(fmt::format("class {} draws_f={:.1f} share={:.1f}% pipelines={}", K1State::kClassNames[c],
                                class_draws[c] / f, draws ? 100.0 * class_draws[c] / draws : 0.0, pipelines));
  }
  // Per class: stock and member rows by the class's draws.
  for (size_t c = 0; c < K1State::kClassCount; ++c) {
    std::vector<size_t> order;
    uint64_t total = 0;
    for (size_t i = 0; i < rows.size(); ++i) {
      if (!rows[i].e.class_draws[c]) continue;
      order.push_back(i);
      total += rows[i].e.class_draws[c];
    }
    if (order.empty()) continue;
    std::sort(order.begin(), order.end(),
              [&](size_t a, size_t b) { return rows[a].e.class_draws[c] > rows[b].e.class_draws[c]; });
    lines.push_back(fmt::format("== class {} top {} ({} rows; M = A-full member pipeline, draws = title "
                                "draws merged into its runs)",
                                K1State::kClassNames[c], top, order.size()));
    for (size_t n = 0; n < order.size() && n < top; ++n) {
      Row& r = rows[order[n]];
      r.detail = true;
      lines.push_back(fmt::format("{} #{} P{} {} draws_f={:.1f} share={:.1f}% vs={}:{:016X} ps={}:{:016X} "
                                  "roles={:X} tgt={}{}",
                                  K1State::kClassNames[c], n + 1, r.id, r.e.member ? 'M' : 'S',
                                  r.e.class_draws[c] / f, 100.0 * r.e.class_draws[c] / std::max<uint64_t>(1, total),
                                  r.e.vs_name, r.e.vs_hash, r.e.ps_name, r.e.ps_hash, r.e.roles,
                                  target_text(r.e), exe_brief(order[n])));
    }
  }
  // Per shader (stock rows only).
  const auto by_shader = [&](bool pixel) {
    struct Agg {
      std::string name;
      uint64_t draws = 0;
      uint32_t pipelines = 0;
      std::array<uint64_t, K1State::kClassCount> class_draws{};
      size_t rep = SIZE_MAX;
    };
    std::unordered_map<uint64_t, Agg> aggs;
    for (size_t i = 0; i < rows.size(); ++i) {
      const Entry& e = rows[i].e;
      if (e.member) continue;
      Agg& a = aggs[pixel ? e.ps_hash : e.vs_hash];
      a.name = pixel ? e.ps_name : e.vs_name;
      a.draws += e.draws;
      ++a.pipelines;
      for (size_t c = 0; c < a.class_draws.size(); ++c) a.class_draws[c] += e.class_draws[c];
      if (a.rep == SIZE_MAX || e.draws > rows[a.rep].e.draws) a.rep = i;
    }
    std::vector<std::pair<uint64_t, const Agg*>> order;
    for (const auto& [hash, agg] : aggs) order.emplace_back(hash, &agg);
    std::sort(order.begin(), order.end(),
              [](const auto& a, const auto& b) { return a.second->draws > b.second->draws; });
    lines.push_back(fmt::format("== by {} top {} ({} shaders)", pixel ? "PS" : "VS", top, order.size()));
    for (size_t n = 0; n < order.size() && n < top; ++n) {
      const Agg& a = *order[n].second;
      size_t best = 0;
      for (size_t c = 1; c < a.class_draws.size(); ++c)
        if (a.class_draws[c] > a.class_draws[best]) best = c;
      rows[a.rep].detail = true;
      // The stage's own executable summary from the representative pipeline.
      std::string brief;
      for (const K1State::Exe& exe : describe(a.rep)) {
        const bool fs = exe.stage.find("FS") != std::string::npos;
        if (fs == pixel) brief += fmt::format(" | {}:{}", exe.stage, K1State::Summary(exe));
      }
      lines.push_back(fmt::format("{} #{} {}:{:016X} draws_f={:.1f} pipelines={} class={} rep=P{}{}",
                                  pixel ? "ps" : "vs", n + 1, a.name, order[n].first, a.draws / f, a.pipelines,
                                  K1State::kClassNames[best], rows[a.rep].id, brief));
    }
  };
  by_shader(true);
  by_shader(false);
  // IR targets: the K most-drawn rows.
  for (size_t i = 0; i < rows.size() && i < k.ir_top; ++i) rows[i].detail = true;
  // Details.
  lines.push_back("== pipelines");
  std::map<std::string, std::string> legend;
  for (size_t i = 0; i < rows.size(); ++i) {
    const Row& r = rows[i];
    if (!r.detail) continue;
    std::string classes;
    for (size_t c = 0; c < K1State::kClassCount; ++c)
      if (r.e.class_draws[c])
        classes += fmt::format("{}{}:{:.1f}", classes.empty() ? "" : ",", K1State::kClassNames[c],
                               r.e.class_draws[c] / f);
    std::string member;
    if (r.e.member) {
      const auto it = index_of.find(r.e.stock);
      member = fmt::format(" members_f={:.1f} issues_f={:.1f} stock={}", r.e.members / f, r.e.draws / f,
                           it == index_of.end() ? std::string("-") : fmt::format("P{}", rows[it->second].id));
    }
    lines.push_back(fmt::format("P{} {} draws_f={:.1f}{} classes={} main={} vs={}:{:016X} ps={}:{:016X} roles={:X} "
                                "tgt={}",
                                r.id, r.e.member ? 'M' : 'S', r.e.Weight() / f, member, classes,
                                K1State::kClassNames[main_class(r.e)], r.e.vs_name, r.e.vs_hash, r.e.ps_name,
                                r.e.ps_hash, r.e.roles, target_text(r.e)));
    const auto& exes = describe(i);
    if (exes.empty() && k.capture) lines.push_back("  no-executables");
    for (size_t x = 0; x < exes.size(); ++x) {
      const K1State::Exe& exe = exes[x];
      std::string all;
      for (const K1State::Stat& s : exe.stats) {
        all += fmt::format(" {}={}", s.name, s.value);
        legend.emplace(s.name, s.description);
      }
      lines.push_back(fmt::format("  exe{} stage={} name=\"{}\" subgroup={} {} |{}", x, exe.stage, exe.name,
                                  exe.subgroup, K1State::Summary(exe), all.empty() ? " no-statistics" : all));
    }
  }
  lines.push_back("== stat legend");
  for (const auto& [name, description] : legend) lines.push_back(fmt::format("{}: {}", name, description));
  // IRs.
  uint32_t ir_files = 0;
  if (k.ir_top && k.irs && k.capture) {
    std::error_code error;
    const auto dir = rex::filesystem::GetUserFolder() / "k1_ir";
    std::filesystem::create_directories(dir, error);
    for (size_t i = 0; i < rows.size() && i < k.ir_top; ++i) ir_files += k.WriteIrs(rows[i].pipeline, rows[i].id, dir);
    lines.push_back(fmt::format("k1 ir files={} dir={}", ir_files, dir.string()));
  }
  lines.push_back("k1 done");

  const auto folder = rex::filesystem::GetUserFolder();
  const auto write = [&](const std::filesystem::path& path) {
    FILE* file = std::fopen(path.string().c_str(), "wb");
    if (!file) return false;
    for (const std::string& line : lines) std::fprintf(file, "%s\n", line.c_str());
    std::fclose(file);
    return true;
  };
  const bool ok = write(folder / "k1_stats.txt");
  write(folder / fmt::format("k1_stats_{}.txt", k.dumps));
  // Logcat: the header and class lines (the file has the rest).
  for (size_t i = 0; i < lines.size() && i < 1 + K1State::kClassCount; ++i) K1State::Log(lines[i]);
  K1State::Log(fmt::format("k1 file {} {} ({} lines, ir files {})", (folder / "k1_stats.txt").string(),
                           ok ? "written" : "NOT written", lines.size(), ir_files));
}
