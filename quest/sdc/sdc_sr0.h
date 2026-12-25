// SDC, stage SR0: the census before the retained static path. Nothing here changes a draw. Pure logic, std only:
// included by the renderer plugin (quest/sdc/sdc_struct_capture.inc: part A, at the lean capture), by
// gta4-recomp/src/gta4_native_hooks.cpp (part B, the device block) and by quest/sdc/tests/sdc_sr0_tests.cpp.
//
// Part A - STRUCTURE (gta4_quest_sdc bit 256). Every lean record of a frame in title order, tagged "under a static
// model command" (item != 0) or not. Per render phase: how the static draws fall into BLOCKS (uninterrupted by any
// other record) and RUNS (consecutive draws of a block with the same interned material + fixed state [+ texture set]
// [+ pixel constant copy]), how many distinct interned objects they use, and - the assumption the retained item
// stands on - whether an item's interned state is the same as the last time the item was drawn.
//
// Part B - LIVE (bit 512). (1) What the model command's prologue writes into the device block before its first model
// (the per-command inputs an item must be given each frame). (2) Inheritance: what a block of static commands leaves
// in the device block that the next draw outside it still finds unwritten (with the retained path that draw would see
// the values from before the block).
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "sdc_prog.h"

namespace quest_sdc_sr0 {

inline constexpr uint32_t kModeStruct = 256, kModeLive = 512;
inline constexpr uint32_t kPhaseSlots = 48;  // quest_sdc::kPhaseSlots

// ---- part A ---------------------------------------------------------------------------------------------------------
struct Rec {
  uint64_t item = 0;        // 0: not under a static command; else hash(command key, phase, ordinal inside the command)
  uint32_t phase_slot = 0;  // (static records only)
  const void* targets = nullptr;
  const void* fixed = nullptr;
  const void* material = nullptr;
  const void* texset = nullptr;
  const void* lighting = nullptr;
  uint32_t ps_offset = 0;   // the record's pixel constant copy in the frame ring (equal = the same bank bytes)
};

// A set of pointers that empties in O(1) (generation stamp); 2048 slots, more distinct values are counted as full.
struct PtrSet {
  static constexpr uint32_t kSize = 2048;
  std::array<uint64_t, kSize> value{};
  std::array<uint32_t, kSize> stamp{};
  uint32_t generation = 1, count = 0;
  void Clear() { ++generation, count = 0; }
  void Add(uint64_t v) {
    uint32_t at = uint32_t((v * 0x9E3779B97F4A7C15ull) >> 53);  // 11 bits
    for (uint32_t probe = 0; probe < 16; ++probe, at = (at + 1) & (kSize - 1)) {
      if (stamp[at] != generation) {
        stamp[at] = generation, value[at] = v, ++count;
        return;
      }
      if (value[at] == v) return;
    }
  }
};

struct PhaseStructure {
  uint64_t draws = 0, blocks = 0, runs_mf = 0, runs_mft = 0, runs_mftp = 0, lit = 0;
  uint64_t seen = 0, fresh = 0;  // items drawn again within 2 frames / not
  uint64_t chg_any = 0, chg_material = 0, chg_fixed = 0, chg_texset = 0, chg_targets = 0;
  uint64_t d_material = 0, d_fixed = 0, d_texset = 0, d_ps = 0;  // sums over frames of the distinct counts
};

class Structure {
 public:
  // `frame`: any value that changes when a new frame's records begin.
  void Record(const Rec& r, uint32_t frame) {
    if (frame != frame_ || !started_) {
      CloseFrame();
      frame_ = frame, started_ = true;
      ++serial_;
    }
    if (!r.item) {
      ++other_;
      in_block_ = false;
      return;
    }
    const uint32_t slot = r.phase_slot < kPhaseSlots ? r.phase_slot : kPhaseSlots - 1;
    PhaseStructure& p = phase_[slot];
    used_ |= uint64_t{1} << slot;
    ++p.draws;
    if (r.lighting) ++p.lit;
    const bool new_block = !in_block_ || slot != prev_.phase_slot || r.targets != prev_.targets;
    if (new_block) {
      ++p.blocks, ++p.runs_mf, ++p.runs_mft, ++p.runs_mftp;
    } else {
      const bool mf = r.material != prev_.material || r.fixed != prev_.fixed;
      const bool t = r.texset != prev_.texset;
      const bool c = r.ps_offset != prev_.ps_offset;
      if (mf) ++p.runs_mf;
      if (mf || t) ++p.runs_mft;
      if (mf || t || c) ++p.runs_mftp;
    }
    in_block_ = true;
    prev_ = r;
    Sets& s = sets_[slot];
    s.material.Add(uint64_t(uintptr_t(r.material)));
    s.fixed.Add(uint64_t(uintptr_t(r.fixed)));
    s.texset.Add(uint64_t(uintptr_t(r.texset)));
    s.ps.Add(uint64_t(r.ps_offset) + 1);
    // persistence
    Item& item = Find(r.item);
    if (item.key == r.item && serial_ - item.serial <= 2) {
      ++p.seen;
      const bool m = item.material != r.material, f = item.fixed != r.fixed, t = item.texset != r.texset,
                 g = item.targets != r.targets;
      p.chg_material += m, p.chg_fixed += f, p.chg_texset += t, p.chg_targets += g;
      p.chg_any += (m || f || t || g);
    } else {
      ++p.fresh;
    }
    item = {r.item, serial_, r.targets, r.fixed, r.material, r.texset};
  }

  uint64_t frames() const { return frames_; }

  // "sdc-struct frames=N other/f=.. | p31 d=.. blk=.. run mf=.. mft=.. mftp=.. distinct m=.. f=.. t=.. ps=.. lit=..
  //  seen=..% chg=.. (m .. f .. t .. rt ..) per 1000 seen | p21 ..." - per frame averages; resets the window.
  std::string Line() {
    CloseFrame();
    std::string out;
    char buf[320];
    const double per = frames_ ? 1.0 / double(frames_) : 0.0;
    std::snprintf(buf, sizeof(buf), "sdc-struct frames=%llu other/f=%.1f", (unsigned long long)frames_,
                  double(other_) * per);
    out = buf;
    for (uint32_t slot = 0; slot < kPhaseSlots; ++slot) {
      if (!((used_ >> slot) & 1u)) continue;
      const PhaseStructure& p = phase_[slot];
      const double k = p.seen ? 1000.0 / double(p.seen) : 0.0;
      std::snprintf(buf, sizeof(buf),
                    " | p%u d=%.1f blk=%.1f run mf=%.1f mft=%.1f mftp=%.1f distinct m=%.1f f=%.1f t=%.1f ps=%.1f "
                    "lit=%.1f seen=%.1f%% chg/1000=%.2f (m %.2f f %.2f t %.2f rt %.2f)",
                    slot, double(p.draws) * per, double(p.blocks) * per, double(p.runs_mf) * per,
                    double(p.runs_mft) * per, double(p.runs_mftp) * per, double(p.d_material) * per,
                    double(p.d_fixed) * per, double(p.d_texset) * per, double(p.d_ps) * per, double(p.lit) * per,
                    p.draws ? 100.0 * double(p.seen) / double(p.draws) : 0.0, double(p.chg_any) * k,
                    double(p.chg_material) * k, double(p.chg_fixed) * k, double(p.chg_texset) * k,
                    double(p.chg_targets) * k);
      out += buf;
    }
    phase_ = {};
    used_ = 0, frames_ = 0, other_ = 0;
    return out;
  }

  const PhaseStructure& phase(uint32_t slot) const { return phase_[slot]; }

 private:
  struct Item {
    uint64_t key = 0;
    uint32_t serial = 0;
    const void* targets = nullptr;
    const void* fixed = nullptr;
    const void* material = nullptr;
    const void* texset = nullptr;
  };
  struct Sets {
    PtrSet material, fixed, texset, ps;
  };
  static constexpr uint32_t kItems = 1u << 15;

  Item& Find(uint64_t key) {
    uint32_t at = uint32_t(key >> 49);  // 15 bits
    Item* oldest = &items_[at];
    for (uint32_t probe = 0; probe < 8; ++probe, at = (at + 1) & (kItems - 1)) {
      Item& item = items_[at];
      if (item.key == key || !item.key) return item;
      if (int32_t(item.serial - oldest->serial) < 0) oldest = &item;
    }
    return *oldest;
  }
  void CloseFrame() {
    if (!started_) return;
    ++frames_;
    for (uint32_t slot = 0; slot < kPhaseSlots; ++slot) {
      if (!((used_ >> slot) & 1u)) continue;
      Sets& s = sets_[slot];
      PhaseStructure& p = phase_[slot];
      p.d_material += s.material.count, p.d_fixed += s.fixed.count, p.d_texset += s.texset.count, p.d_ps += s.ps.count;
      s.material.Clear(), s.fixed.Clear(), s.texset.Clear(), s.ps.Clear();
    }
    in_block_ = false;
    started_ = false;
  }

  std::array<PhaseStructure, kPhaseSlots> phase_{};
  std::array<Sets, kPhaseSlots> sets_{};
  std::array<Item, kItems> items_{};
  Rec prev_{};
  uint64_t used_ = 0, frames_ = 0, other_ = 0;
  uint32_t frame_ = 0, serial_ = 2;
  bool started_ = false, in_block_ = false;
};

// ---- part B ---------------------------------------------------------------------------------------------------------
namespace sp = quest_sdc_prog;

// Which regions of the capture's read set differ between a snapshot and the device (or two snapshots).
struct Regions {
  uint64_t vs = 0, ps = 0;   // 64-byte groups, bit = group (LSB = group 0)
  uint64_t fixed = 0;        // fixed-state words, bit = word index in kFixedRanges order
  uint32_t stages = 0, streams = 0;
  bool index = false, booleans = false;
  bool Any() const { return vs || ps || fixed || stages || streams || index || booleans; }
};

inline Regions Diff(const sp::Baseline& a, const sp::Baseline& b) {
  Regions r;
  for (uint32_t g = 0; g < sp::kVsGroups; ++g)
    if (std::memcmp(a.vs.data() + g * sp::kGroupBytes, b.vs.data() + g * sp::kGroupBytes, sp::kGroupBytes) != 0)
      r.vs |= uint64_t{1} << g;
  for (uint32_t g = 0; g < sp::kPsGroups; ++g)
    if (std::memcmp(a.ps.data() + g * sp::kGroupBytes, b.ps.data() + g * sp::kGroupBytes, sp::kGroupBytes) != 0)
      r.ps |= uint64_t{1} << g;
  for (uint32_t w = 0; w < sp::kFixedWords; ++w)
    if (std::memcmp(a.fixed.data() + w * 4, b.fixed.data() + w * 4, 4) != 0) r.fixed |= uint64_t{1} << w;
  for (uint32_t s = 0; s < sp::kStages; ++s)
    if (std::memcmp(a.fetch.data() + s * sp::kFetchBytes, b.fetch.data() + s * sp::kFetchBytes, sp::kFetchBytes) != 0 ||
        std::memcmp(a.tex.data() + s * 4, b.tex.data() + s * 4, 4) != 0)
      r.stages |= 1u << s;
  for (uint32_t s = 0; s < sp::kStreams; ++s)
    if (std::memcmp(a.streams.data() + s * 4, b.streams.data() + s * 4, 4) != 0) r.streams |= 1u << s;
  r.index = a.index != b.index;
  r.booleans = a.bool_vs != b.bool_vs || a.bool_ps != b.bool_ps;
  return r;
}

inline void Or(Regions& a, const Regions& b) {
  a.vs |= b.vs, a.ps |= b.ps, a.fixed |= b.fixed, a.stages |= b.stages, a.streams |= b.streams;
  a.index = a.index || b.index, a.booleans = a.booleans || b.booleans;
}
inline void AndNot(Regions& a, const Regions& b) {
  a.vs &= ~b.vs, a.ps &= ~b.ps, a.fixed &= ~b.fixed, a.stages &= ~b.stages, a.streams &= ~b.streams;
  a.index = a.index && !b.index, a.booleans = a.booleans && !b.booleans;
}
inline void And(Regions& a, const Regions& b) {
  a.vs &= b.vs, a.ps &= b.ps, a.fixed &= b.fixed, a.stages &= b.stages, a.streams &= b.streams;
  a.index = a.index && b.index, a.booleans = a.booleans && b.booleans;
}

// Inheritance at the first draw outside a block of static commands.
//   touched: the regions the block's static commands changed (per command: entry against exit), minus what other
//            code rewrote between two commands of the block (previous exit against the next entry) - that code runs
//            with a retained path too;
//   s0: the device before the block's first command; s1: after its last; now: at the draw (dirty words not consumed).
// A region is LEFT when a static command touched it, nothing changed it since the block (now == s1) and it is not
// what stood there before the block (now != s0). For the constant groups the dirty bit separates "written again
// since the block's last draw" (bit set: the draw's own code set it, to the same bytes) from "untouched" (bit clear:
// only what the block left) - the second kind is what a retained path would change.
struct Left {
  Regions left;
  uint64_t vs_untouched = 0, ps_untouched = 0;
};
inline Left Inherit(const Regions& touched, const sp::Baseline& s0, const sp::Baseline& s1, const sp::Baseline& now) {
  Left out;
  out.left = touched;
  AndNot(out.left, Diff(s1, now));
  And(out.left, Diff(s0, now));
  for (uint32_t g = 0; g < sp::kVsGroups; ++g)
    if (((out.left.vs >> g) & 1u) && !(now.dirty[0] & sp::GroupBit(g))) out.vs_untouched |= uint64_t{1} << g;
  for (uint32_t g = 0; g < sp::kPsGroups; ++g)
    if (((out.left.ps >> g) & 1u) && !(now.dirty[1] & sp::GroupBit(g))) out.ps_untouched |= uint64_t{1} << g;
  return out;
}

struct LiveCounters {
  // the prologue (command entry -> its first model)
  uint64_t commands = 0, pro_any_other = 0;
  std::array<uint32_t, sp::kVsGroups> pro_vs{};
  std::array<uint32_t, sp::kPsGroups> pro_ps{};
  std::array<uint32_t, 64> pro_fixed{};
  uint64_t pro_stages = 0, pro_streams = 0, pro_index = 0, pro_bool = 0;
  // inheritance
  uint64_t blocks = 0, left_any = 0, left_vs = 0, left_ps = 0, left_fixed = 0, left_stages = 0, left_streams = 0,
           left_index = 0, left_bool = 0, untouched_vs = 0, untouched_ps = 0;
  uint64_t or_vs = 0, or_ps = 0, or_fixed = 0, or_vs_untouched = 0, or_ps_untouched = 0;
  uint32_t or_stages = 0, or_streams = 0;
  std::array<uint32_t, 4> by_hook{};         // blocks ended by: 0 DIP, 1 DP, 2 UP, 3 other
  std::array<uint32_t, 4> left_by_hook{};
};

inline void NotePrologue(LiveCounters& c, const Regions& r) {
  ++c.commands;
  for (uint32_t g = 0; g < sp::kVsGroups; ++g) c.pro_vs[g] += uint32_t((r.vs >> g) & 1u);
  for (uint32_t g = 0; g < sp::kPsGroups; ++g) c.pro_ps[g] += uint32_t((r.ps >> g) & 1u);
  for (uint32_t w = 0; w < sp::kFixedWords && w < 64; ++w) c.pro_fixed[w] += uint32_t((r.fixed >> w) & 1u);
  c.pro_stages += r.stages != 0, c.pro_streams += r.streams != 0, c.pro_index += r.index, c.pro_bool += r.booleans;
  const uint64_t live = (uint64_t{1} << sp::kLiveGroups) - 1;
  c.pro_any_other += ((r.vs & ~live) || (r.ps & ~live) || r.fixed || r.stages || r.streams || r.index || r.booleans);
}

inline void NoteInherit(LiveCounters& c, const Left& l, uint32_t hook) {
  hook = hook < 4 ? hook : 3;
  ++c.blocks, ++c.by_hook[hook];
  const Regions& r = l.left;
  c.left_any += r.Any();
  c.left_by_hook[hook] += r.Any();
  c.left_vs += r.vs != 0, c.left_ps += r.ps != 0, c.left_fixed += r.fixed != 0, c.left_stages += r.stages != 0;
  c.left_streams += r.streams != 0, c.left_index += r.index, c.left_bool += r.booleans;
  c.untouched_vs += l.vs_untouched != 0, c.untouched_ps += l.ps_untouched != 0;
  c.or_vs |= r.vs, c.or_ps |= r.ps, c.or_fixed |= r.fixed, c.or_stages |= r.stages, c.or_streams |= r.streams;
  c.or_vs_untouched |= l.vs_untouched, c.or_ps_untouched |= l.ps_untouched;
}

// The device offset of fixed word `w` (kFixedRanges order).
inline uint32_t FixedOffset(uint32_t w) {
  for (const sp::Range& r : sp::kFixedRanges) {
    const uint32_t n = (r.end - r.first) / 4;
    if (w < n) return r.first + w * 4;
    w -= n;
  }
  return 0;
}

// "sdc-live frames=N cmds/f=.. prologue: other=..% vs[g0:100% g1:..] ps[..] fixed[10548:..] stages=..% streams=..%
//  index=..% bool=..% | inherit: blocks/f=.. (dip .. dp .. up ..) left=..% (dip ..) vs=..% ps=..% fixed=..% stages=..%
//  streams=..% index=..% bool=..% untouched vs=..% ps=..% masks vs=.. ps=.. fixed=.. stages=.. vs_u=.. ps_u=.."
inline std::string LiveLine(LiveCounters& c, uint64_t frames) {
  std::string out;
  char buf[400];
  const double per = frames ? 1.0 / double(frames) : 0.0;
  const double pc = c.commands ? 100.0 / double(c.commands) : 0.0;
  std::snprintf(buf, sizeof(buf), "sdc-live frames=%llu cmds/f=%.1f prologue: other=%.1f%% vs[",
                (unsigned long long)frames, double(c.commands) * per, double(c.pro_any_other) * pc);
  out = buf;
  for (uint32_t g = 0; g < sp::kVsGroups; ++g)
    if (c.pro_vs[g]) std::snprintf(buf, sizeof(buf), " g%u:%.1f%%", g, double(c.pro_vs[g]) * pc), out += buf;
  out += " ] ps[";
  for (uint32_t g = 0; g < sp::kPsGroups; ++g)
    if (c.pro_ps[g]) std::snprintf(buf, sizeof(buf), " g%u:%.1f%%", g, double(c.pro_ps[g]) * pc), out += buf;
  out += " ] fixed[";
  for (uint32_t w = 0; w < sp::kFixedWords && w < 64; ++w)
    if (c.pro_fixed[w])
      std::snprintf(buf, sizeof(buf), " %u:%.1f%%", FixedOffset(w), double(c.pro_fixed[w]) * pc), out += buf;
  const double pb = c.blocks ? 100.0 / double(c.blocks) : 0.0;
  std::snprintf(buf, sizeof(buf),
                " ] stages=%.1f%% streams=%.1f%% index=%.1f%% bool=%.1f%% | inherit: blocks/f=%.1f (dip %u dp %u up %u) "
                "left=%.1f%% (dip %u dp %u up %u) vs=%.1f%% ps=%.1f%% fixed=%.1f%% stages=%.1f%% streams=%.1f%% "
                "index=%.1f%% bool=%.1f%% untouched vs=%.1f%% ps=%.1f%%",
                double(c.pro_stages) * pc, double(c.pro_streams) * pc, double(c.pro_index) * pc,
                double(c.pro_bool) * pc, double(c.blocks) * per, c.by_hook[0], c.by_hook[1], c.by_hook[2],
                double(c.left_any) * pb, c.left_by_hook[0], c.left_by_hook[1], c.left_by_hook[2],
                double(c.left_vs) * pb, double(c.left_ps) * pb, double(c.left_fixed) * pb, double(c.left_stages) * pb,
                double(c.left_streams) * pb, double(c.left_index) * pb, double(c.left_bool) * pb,
                double(c.untouched_vs) * pb, double(c.untouched_ps) * pb);
  out += buf;
  std::snprintf(buf, sizeof(buf),
                " masks vs=%016llx ps=%016llx fixed=%016llx stages=%08x streams=%05x vs_u=%016llx ps_u=%016llx",
                (unsigned long long)c.or_vs, (unsigned long long)c.or_ps, (unsigned long long)c.or_fixed, c.or_stages,
                c.or_streams, (unsigned long long)c.or_vs_untouched, (unsigned long long)c.or_ps_untouched);
  out += buf;
  c = {};
  return out;
}

}  // namespace quest_sdc_sr0
