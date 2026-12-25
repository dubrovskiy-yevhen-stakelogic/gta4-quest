// SDC SR0, part A (quest/sdc/sdc_sr0.h; gta4_quest_sdc bit 256): the structure census at the lean capture. Included by
// graphics_system.cpp before lean/lean_builder.inc; called from QuestLeanCaptureLive right after a record is written
// (title thread). Nothing is changed: counters and one "sdc-struct" line per ~5 s in logcat GTA4ND.
namespace {

void QuestSdcStructRecord(uint64_t item, uint32_t phase_slot, const void* targets, const void* fixed,
                          const void* material, const void* texset, const void* lighting, uint32_t ps_offset,
                          uint32_t frame) {
  static std::unique_ptr<quest_sdc_sr0::Structure> census;
  static std::chrono::steady_clock::time_point window_start{};
  static uint32_t last_frame = 0;
  if (!census) {
    census = std::make_unique<quest_sdc_sr0::Structure>();
    window_start = std::chrono::steady_clock::now();
  }
  if (frame != last_frame) {  // the first record of a frame: the window clock
    last_frame = frame;
    const auto now = std::chrono::steady_clock::now();
    if (now - window_start >= std::chrono::seconds(5)) {
      window_start = now;
      const std::string line = census->Line();
#if defined(__ANDROID__)
      __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
#else
      REXLOG_INFO("GTA4ND {}", line);
#endif
    }
  }
  quest_sdc_sr0::Rec r;
  r.item = item;
  r.phase_slot = phase_slot;
  r.targets = targets;
  r.fixed = fixed;
  r.material = material;
  r.texset = texset;
  r.lighting = lighting;
  r.ps_offset = ps_offset;
  census->Record(r, frame);
}

}  // namespace
