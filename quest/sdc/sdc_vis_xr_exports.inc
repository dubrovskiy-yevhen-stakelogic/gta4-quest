// SDC visibility census: the exported functions of quest/sdc/sdc_vis_shared.h. Included by quest_xr.cpp in namespace
// quest_xr (outside the anonymous namespace), after xr_census_exports.inc.

void SdcVisWant(bool on) { g_sdc_vis_want.store(on, std::memory_order_relaxed); }

void SdcVisTagFrame(uint32_t submitted_frame) { g_sdc_vis_tag.store(submitted_frame, std::memory_order_relaxed); }

uint32_t SdcVisSeq() { return g_sdc_vis_seq.load(std::memory_order_acquire); }

bool SdcVisCopy(SdcVisFrame* out) {
  if (!out) return false;
  SdcVisShared& v = SdcVisS();
  std::lock_guard<std::mutex> lock(v.m);
  if (!v.frame.seq) return false;
  *out = v.frame;
  return true;
}

void SdcVisStats(uint32_t* published, uint32_t* unusable) {
  SdcVisShared& v = SdcVisS();
  std::lock_guard<std::mutex> lock(v.m);
  if (published) *published = v.published;
  if (unusable) *unusable = v.unusable;
  v.published = v.unusable = 0;
}

// ---- SR0 structure census: the title hook -> lean capture tag (sdc_vis_shared.h) ------------------------------------
namespace {
std::atomic<bool> g_sdc_struct_on{false};
std::atomic<bool> g_sdc_item_on{false};
std::atomic<uint32_t> g_sdc_item_bits{0};
struct SdcTag {
  uint64_t key = 0;
  uint32_t phase_slot = 0, ordinal = 0;
  uint32_t model = 0, geometry = 0;
};
thread_local SdcTag t_sdc_tag;
}  // namespace

void SdcStructWant(bool on) { g_sdc_struct_on.store(on, std::memory_order_relaxed); }
bool SdcStructOn() { return g_sdc_struct_on.load(std::memory_order_relaxed); }
void SdcItemWant(bool on) { g_sdc_item_on.store(on, std::memory_order_relaxed); }
bool SdcItemOn() { return g_sdc_item_on.load(std::memory_order_relaxed); }
void SdcItemSetBits(uint32_t bits) {
  g_sdc_item_bits.store(bits, std::memory_order_relaxed);
  // (the capture tags records for the shadow table, 1024, and for the memo, 2048 / 4096 / 8192, unless 16384)
  // (and for the solo issue, 32768 / 65536)
  g_sdc_item_on.store((bits & 1024u) || ((bits & (2048u | 4096u | 8192u | 32768u | 65536u)) && !(bits & 16384u)),
                      std::memory_order_relaxed);
}
uint32_t SdcItemBits() { return g_sdc_item_bits.load(std::memory_order_relaxed); }
void SdcTagBegin(uint64_t key, uint32_t phase_slot) { t_sdc_tag = {key, phase_slot, 0, 0, 0}; }
void SdcTagEnd() { t_sdc_tag.key = 0; }
void SdcTagModel() {
  SdcTag& tag = t_sdc_tag;
  ++tag.model, tag.geometry = 0, tag.ordinal = 0;
}
void SdcTagGeometry(uint32_t geometry) {
  SdcTag& tag = t_sdc_tag;
  tag.geometry = geometry + 1, tag.ordinal = 0;
}
namespace {
thread_local uint64_t* t_sr3_tap = nullptr;
}  // namespace
void Sr3TapArm(uint64_t* tap) { t_sr3_tap = tap; }
uint64_t* Sr3TapGet() { return t_sr3_tap; }
uint64_t SdcTagNext(uint32_t* phase_slot) {
  SdcTag& tag = t_sdc_tag;
  if (!tag.key) return 0;
  if (phase_slot) *phase_slot = tag.phase_slot;
  uint64_t item = tag.key ^ (uint64_t(tag.model) << 48 | uint64_t(tag.geometry & 0xFFFFu) << 32 | ++tag.ordinal);
  item = (item ^ (uint64_t(tag.phase_slot) + 1) * 0x9E3779B97F4A7C15ull) * 0xD6E8FEB86659FD93ull;
  item ^= item >> 29;
  item = (item & ~uint64_t{63}) | (tag.phase_slot & 63u);
  return item > 63 ? item : item | 64;
}
