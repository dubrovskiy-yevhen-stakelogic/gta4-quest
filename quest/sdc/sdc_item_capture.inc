// SDC SR1 step 1 (quest/sdc/sdc_item.h; gta4_quest_sdc bit 1024): the recorder's taps of the shadow item table.
// Included by graphics_system.cpp before lean/lean_builder.inc; called by the A-full recorder code
// (quest/deferred/nd_af_head.inc, nd_af_member.inc) for commands whose quest_sdc_item is non-zero, on the recorder
// thread only. Nothing is changed: counters and one "sdc-item" line per ~5 s in logcat GTA4ND.
namespace {

// The WORKER's link decision of the A-full writer for every tagged G-buffer record (nd_af_runs.inc NdAfWorkerWrite):
// 1 = linked to the previous record, 40 = no record list / bank / family, 41 = no previous A-full record, 42 = another
// (VS, PS) pair than the previous record, 16 + n = NdRunLinkFail n; for a failed VS / PS link the read groups that
// changed. Worker thread counters, printed with the recorder's line (the window edges are approximate).
std::array<std::atomic<uint64_t>, 64> g_sdc_item_wlink{}, g_sdc_item_wvs{}, g_sdc_item_wps{};
// (SR1 step 2a: records are tagged for the proof memo too -- the shadow table counts only with its own bit)
inline bool QuestSdcItemTableOn() { return (quest_xr::SdcItemBits() & quest_sdc_item::kModeItem) != 0; }
void QuestSdcItemWorkerLink(uint64_t item, uint32_t code, uint64_t vs_groups, uint64_t ps_groups) {
  if ((item & 63u) != 31 || !QuestSdcItemTableOn()) return;
  g_sdc_item_wlink[code < 64 ? code : 63].fetch_add(1, std::memory_order_relaxed);
  for (; vs_groups; vs_groups &= vs_groups - 1)
    g_sdc_item_wvs[size_t(std::countr_zero(vs_groups))].fetch_add(1, std::memory_order_relaxed);
  for (; ps_groups; ps_groups &= ps_groups - 1)
    g_sdc_item_wps[size_t(std::countr_zero(ps_groups))].fetch_add(1, std::memory_order_relaxed);
}

struct QuestSdcItemState {
  quest_sdc_item::Table table;
  std::chrono::steady_clock::time_point window_start = std::chrono::steady_clock::now();
  uint64_t last_frame = ~0ull;
};

QuestSdcItemState& QuestSdcItems(uint64_t frame) {
  static std::unique_ptr<QuestSdcItemState> state;
  if (!state) state = std::make_unique<QuestSdcItemState>();
  QuestSdcItemState& s = *state;
  if (frame != s.last_frame) {  // the first tagged draw of a recorded frame: the window clock
    s.last_frame = frame;
    s.table.Frame();
    const auto now = std::chrono::steady_clock::now();
    if (now - s.window_start >= std::chrono::seconds(5)) {
      s.window_start = now;
      std::string line = s.table.Line();
      const auto list = [&line](const char* name, std::array<std::atomic<uint64_t>, 64>& counters) {
        line += name;
        for (size_t i = 0; i < counters.size(); ++i)
          if (const uint64_t n = counters[i].exchange(0, std::memory_order_relaxed))
            line += " " + std::to_string(i) + ":" + std::to_string(n);
        line += " ]";
      };
      list(" | wlink31[", g_sdc_item_wlink);
      list(" wvs31[", g_sdc_item_wvs);
      list(" wps31[", g_sdc_item_wps);
#if defined(__ANDROID__)
      __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
#else
      REXLOG_INFO("GTA4ND {}", line);
#endif
    }
  }
  return s;
}

// One tagged draw as today's recorder decided it. `m` (block position, stencil): null for a draw the old body draws
// alone. `lod`: the LOD bias bits of its L_sh slots (kShaderTextureCount words) or null. `ring`: the worker constant
// ring's mapping when the command's banks lie in it for this recorded frame, else null (the constant hashes stay 0).
template <class Cmd, class Shader, class Member>  // (Member: NdAfLiveMember, declared after this file)
void QuestSdcItemNote(const Cmd& c, uint8_t cls, uint64_t frame, uint64_t pipeline, const void* entry, uint64_t key,
                      bool vc, const Member* m, uint32_t vbase, uint32_t vcount, const uint32_t* lod,
                      size_t lod_words, const uint8_t* ring, const Shader* vs, const Shader* ps, size_t vs_bank,
                      size_t ps_bank) {
  namespace qi = quest_sdc_item;
  if (!QuestSdcItemTableOn()) return;
  QuestSdcItemState& s = QuestSdcItems(frame);
  qi::Facts f;
  f.pipeline = pipeline;
  f.member = uint64_t(reinterpret_cast<uintptr_t>(entry));
  f.key = key;
  f.vc = vc;
  if (m) {
    f.block = m->block;
    f.j = m->j;
    f.ibase = m->ibase;
    f.icount = m->icount;
    f.stencil = m->stencil;
    f.vbase = vbase;
    f.vcount = vcount;
  }
  for (uint32_t mask = c.used_texture_mask; mask; mask &= mask - 1) {
    const uint32_t stage = uint32_t(std::countr_zero(mask));
    if (stage >= c.textures.size()) break;
    const auto* texture = c.textures[stage].get();
    f.tex = qi::Mix(qi::Mix(f.tex, stage), uint64_t(reinterpret_cast<uintptr_t>(texture)));
    if (texture) f.tex = qi::Mix(f.tex, texture->generation);
  }
  // (The interned ids of quest_draw_key are not stable from frame to frame: the content hash the capture took.)
  f.fixed = c.captured_fixed_function_state_hash;
  if (ring && c.worker_vertex_constants_offset && c.worker_pixel_constants_offset) {
    // Only registers the shader reads, so every one lies inside the bank prefix the worker wrote.
    if (ps) f.ps = qi::HashRegs(ring + c.worker_pixel_constants_offset, ps_bank, ps->nd_read_regs, 40) | 1;
    if (vs) f.vs = qi::HashRegs(ring + c.worker_vertex_constants_offset, vs_bank, vs->nd_read_regs, 48, &f) | 1;
  }
  if (lod) {
    for (size_t i = 0; i < lod_words; ++i) f.lod = qi::Mix(f.lod, lod[i]);
    f.lod |= 1;
  }
  s.table.Note(c.quest_sdc_item, uint32_t(frame), cls, f);
}

void QuestSdcItemRefuse(uint64_t item, uint64_t frame, uint32_t reason) {
  if (QuestSdcItemTableOn()) QuestSdcItems(frame).table.Refuse(item, reason);
}
void QuestSdcItemCut(uint64_t item, uint64_t frame, uint32_t reason) {
  if (QuestSdcItemTableOn()) QuestSdcItems(frame).table.Cut(item, reason);
}
void QuestSdcItemLone(uint64_t item, uint64_t frame, uint32_t code) {
  if (QuestSdcItemTableOn()) QuestSdcItems(frame).table.Lone(item, code);
}

}  // namespace
