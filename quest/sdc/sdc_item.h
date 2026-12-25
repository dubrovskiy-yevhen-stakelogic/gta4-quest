// SDC SR1 step 1 (gta4_quest_sdc bit 1024): the SHADOW item table of the recorder. Std only (host test
// quest/sdc/tests/sdc_item_tests.cpp).
//
// A static model command's records carry an item id (quest_xr::SdcTagNext: command key + phase slot + model call
// ordinal + geometry index + record ordinal). Wherever today's recorder has finished deciding how a tagged draw is
// drawn (a member proven at an A-full head, a run head accepted, a draw the old body draws alone), it hands the facts
// it derived to this table. The table compares them with what the same item had the last time it was drawn and
// counts: this is exactly the question "could a retained item have been replayed with no proof this frame, and if
// not, which fact moved". Nothing is drawn differently; the table is never read by the draw path.
//
// The counters close by construction (the test checks it): per phase slot
//   seen = first + exact + changed,   seen = sum of classes,   changed >= each diff field,
// and every share the summary prints divides by `seen` of the same window.
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

namespace quest_sdc_item {

inline constexpr uint32_t kModeItem = 1024;  // gta4_quest_sdc bit
inline constexpr uint32_t kPhaseSlots = 48;
inline constexpr uint32_t kTableSlots = 1u << 16;  // items remembered: 4-way buckets, the oldest way is replaced
inline constexpr uint32_t kWays = 4;
inline constexpr uint32_t kLiveRegs = 4;           // registers kept by value (the first read ones from `first` up)
inline constexpr uint8_t kWatchReg = 51;           // the VS register checked for "one value per frame" (trees)

// How today's recorder drew the item.
enum Class : uint8_t {
  kMember = 0,   // proven at an A-full head: its draw is part of the head's merged issue (a loop-top skip)
  kHead,         // an A-full run head that opened (its accept passed)
  kHookMember,   // accepted at its own hook into an open run (the earlier path)
  kLoneReady,    // no predicted run of 2+ at this draw, but its member pipeline is ready (an A-full family)
  kLone,         // no predicted run of 2+ and no ready member pipeline: the old body draws it alone
  kCut,          // a predicted head whose accept failed, or a member cut from its run: the old body draws it
  kClasses
};
inline constexpr const char* kClassName[kClasses] = {"member", "head", "hook", "lone_ready", "lone", "cut"};
inline constexpr bool AFull(uint8_t cls) { return cls == kMember || cls == kHead || cls == kHookMember; }

// The facts a retained item would store. A field the class cannot give is 0 on both sides of a compare.
struct Facts {
  uint64_t pipeline = 0;   // the stock VkPipeline
  uint64_t member = 0;     // the member pipeline entry (family + member pipeline); A-full classes only
  uint64_t key = 0;        // the A-full member key (buffers + generations, declaration, VS, index range, vc flag)
  uint64_t block = 0;      // the block id in the cache; A-full classes only
  uint64_t tex = 0;        // hash of the bound texture resources (pointer + generation) of the used stages
  uint64_t ps = 0;         // hash of the PS registers the shader reads above c39 (material constants); 0 = unknown
  uint64_t vs = 0;         // hash of the VS registers the shader reads from c48 up; 0 = unknown
  uint64_t fixed = 0;      // content hash of the captured fixed-function state
  uint64_t lod = 0;        // hash of the LOD bias bits of the L_sh slots (0: not known for this class)
  uint32_t j = 0, ibase = 0, icount = 0, vbase = 0, vcount = 0;
  std::array<uint32_t, 6> stencil{};   // A-full classes only
  uint8_t vc = 0;          // the key took the vertex-cache range (informative, part of the key)
  // The first kLiveRegs VS registers the shader reads from c48 up, by value (which register moves, and to what).
  uint8_t vs_n = 0;
  std::array<uint8_t, kLiveRegs> vs_reg{};
  std::array<std::array<uint32_t, 4>, kLiveRegs> vs_val{};
};

enum Diff : uint32_t {
  kDClass = 1u << 0,
  kDPipeline = 1u << 1,
  kDMember = 1u << 2,
  kDKey = 1u << 3,
  kDBlock = 1u << 4,    // block id or the position inside it
  kDStencil = 1u << 5,
  kDLod = 1u << 6,
  kDTex = 1u << 7,
  kDPs = 1u << 8,
  kDVs = 1u << 9,
  kDFixed = 1u << 10,
  kDiffs = 11
};
inline constexpr const char* kDiffName[kDiffs] = {"class", "pipe", "member", "key", "block", "stencil",
                                                  "lod",   "tex",  "ps",     "vs",  "fixed"};

inline uint32_t Compare(uint8_t class_a, const Facts& a, uint8_t class_b, const Facts& b) {
  uint32_t d = 0;
  if (class_a != class_b) d |= kDClass;
  if (a.pipeline != b.pipeline) d |= kDPipeline;
  if (a.key != b.key) d |= kDKey;
  if (AFull(class_a) && AFull(class_b)) {  // (a lone / cut draw has none of these)
    if (a.member != b.member) d |= kDMember;
    if (a.block != b.block || a.j != b.j || a.ibase != b.ibase || a.icount != b.icount || a.vbase != b.vbase ||
        a.vcount != b.vcount)
      d |= kDBlock;
    if (a.stencil != b.stencil) d |= kDStencil;
  }
  if (a.lod && b.lod && a.lod != b.lod) d |= kDLod;  // (0: the class does not give it)
  if (a.tex != b.tex) d |= kDTex;
  if (a.ps && b.ps && a.ps != b.ps) d |= kDPs;  // (0: the banks were not in the worker ring)
  if (a.vs && b.vs && a.vs != b.vs) d |= kDVs;
  if (a.fixed != b.fixed) d |= kDFixed;
  return d;
}

// The facts that must hold for a no-proof replay of a member: everything but the class (a member today may have
// been a head yesterday: the same facts serve both) and the block position (re-found from the key when the block was
// rebuilt: an event, counted on its own).
inline constexpr uint32_t kReplayMask = kDPipeline | kDMember | kDKey | kDStencil | kDLod | kDTex | kDPs | kDVs | kDFixed;

struct PhaseCounters {
  uint64_t seen = 0, first = 0, exact = 0, changed = 0;
  uint64_t replayable = 0;     // seen before as an A-full class, A-full now, nothing of kReplayMask moved
  uint64_t replay_but_vs = 0;  // ... nothing of kReplayMask but kDVs moved (replayable with those registers live)
  uint64_t gap1 = 0;           // seen before in the previous frame (of those seen before)
  uint64_t stale = 0;          // seen before, but not within the last 2 frames
  std::array<uint64_t, kClasses> by_class{};
  std::array<uint64_t, kDiffs> diff{};
  std::array<uint64_t, kDiffs> diff_only{};  // the only field that moved
  uint64_t evict = 0;          // a first-seen item that replaced another id (its bucket was full)
};

struct VsExample {
  uint8_t reg = 0;
  std::array<uint32_t, 4> was{}, now{};
};

class Table {
 public:
  Table() : slots_(new Slot[kTableSlots]()) {}

  // One tagged draw. `item`: quest_xr::SdcTagNext's id (low 6 bits = phase slot). Returns the diff mask (0: exact;
  // ~0u for a first-seen item) - the test's handle.
  uint32_t Note(uint64_t item, uint32_t frame, uint8_t cls, const Facts& f) {
    const uint32_t slot = uint32_t(item & 63u) < kPhaseSlots ? uint32_t(item & 63u) : 0;
    PhaseCounters& p = phase_[slot];
    used_ |= uint64_t{1} << slot;
    ++p.seen;
    if (cls >= kClasses) cls = kCut;
    ++p.by_class[cls];
    if (slot == 31) NoteFrameReg(f);  // (first-seen draws too)
    Slot* const bucket = &slots_[BucketOf(item)];
    Slot* s = nullptr;
    Slot* oldest = bucket;
    for (uint32_t w = 0; w < kWays; ++w) {
      if (bucket[w].item == item) {
        s = &bucket[w];
        break;
      }
      if (oldest->item && (!bucket[w].item || int32_t(bucket[w].frame - oldest->frame) < 0)) oldest = &bucket[w];
    }
    if (!s) {
      ++p.first;
      if (oldest->item) ++p.evict;
      *oldest = {item, frame, cls, f};
      return ~0u;
    }
    const uint32_t gap = frame - s->frame;
    if (gap <= 1) ++p.gap1;
    if (gap > 2) ++p.stale;
    const uint32_t d = Compare(s->cls, s->facts, cls, f);
    if (!d) {
      ++p.exact;
    } else {
      ++p.changed;
      for (uint32_t i = 0; i < kDiffs; ++i)
        if (d & (1u << i)) ++p.diff[i], p.diff_only[i] += d == (1u << i);
    }
    if (AFull(s->cls) && AFull(cls)) {
      if (!(d & kReplayMask)) ++p.replayable;
      else if (!(d & kReplayMask & ~uint32_t(kDVs))) ++p.replay_but_vs;
    }
    if ((d & kDVs) && slot == 31) NoteVs(s->facts, f);
    s->frame = frame, s->cls = cls, s->facts = f;
    return d;
  }

  // A proof refusal of a tagged member at a head (it is then drawn by the old body and noted there): why.
  void Refuse(uint64_t item, uint32_t reason) {
    if ((item & 63u) == 31) ++refuse_[reason < refuse_.size() ? reason : refuse_.size() - 1];
  }
  // A head / hook accept cut of a tagged draw: why.
  void Cut(uint64_t item, uint32_t reason) {
    if ((item & 63u) == 31) ++cut_[reason < cut_.size() ? reason : cut_.size() - 1];
  }
  // A tagged draw the old body draws alone (kLoneReady / kLone): where the look-ahead of its run stopped.
  // 0 = no look-ahead ran at this draw, 1..15 = the stop code (kNdAfStop*), 16 + n = a link failure (kNdLink* n).
  void Lone(uint64_t item, uint32_t code) {
    if ((item & 63u) == 31) ++lone_[code < lone_.size() ? code : lone_.size() - 1];
  }
  void Frame() {
    ++frames_;
    frame_reg_set_ = false;
  }

  const PhaseCounters& phase(uint32_t slot) const { return phase_[slot]; }
  uint64_t frames() const { return frames_; }
  uint64_t vs_reg_diff(uint32_t reg) const { return vs_reg_[reg & 255u]; }
  static uint32_t BucketOf(uint64_t item) {
    return uint32_t(((item >> 6) * 0x9E3779B97F4A7C15ull) >> 40) & (kTableSlots - kWays);
  }

  // "sdc-item frames=N | p31 seen=.. first=.. exact=.. changed=.. replayable=.. replay_but_vs=.. gap1=.. stale=..
  //  evict=.. class[member=.. ...] diff[class=../only ...] | p21 ... | refuse31[ r:n ] cut31[ r:n ] lone31[ c:n ]
  //  c51[same=.. other=..] vsreg31[ 208:n ]
  //  vsex31[ c208 (a b c d)->(a b c d) ; ... ]" - raw counts of the window (the summary script divides); resets it.
  std::string Line() {
    std::string out;
    char buf[320];
    std::snprintf(buf, sizeof(buf), "sdc-item frames=%llu", (unsigned long long)frames_);
    out = buf;
    for (uint32_t slot = 0; slot < kPhaseSlots; ++slot) {
      if (!((used_ >> slot) & 1u)) continue;
      const PhaseCounters& p = phase_[slot];
      std::snprintf(buf, sizeof(buf),
                    " | p%u seen=%llu first=%llu exact=%llu changed=%llu replayable=%llu replay_but_vs=%llu "
                    "gap1=%llu stale=%llu evict=%llu class[",
                    slot, (unsigned long long)p.seen, (unsigned long long)p.first, (unsigned long long)p.exact,
                    (unsigned long long)p.changed, (unsigned long long)p.replayable,
                    (unsigned long long)p.replay_but_vs, (unsigned long long)p.gap1, (unsigned long long)p.stale,
                    (unsigned long long)p.evict);
      out += buf;
      for (uint32_t i = 0; i < kClasses; ++i) {
        std::snprintf(buf, sizeof(buf), "%s%s=%llu", i ? " " : "", kClassName[i], (unsigned long long)p.by_class[i]);
        out += buf;
      }
      out += "] diff[";
      for (uint32_t i = 0; i < kDiffs; ++i) {
        std::snprintf(buf, sizeof(buf), "%s%s=%llu/%llu", i ? " " : "", kDiffName[i], (unsigned long long)p.diff[i],
                      (unsigned long long)p.diff_only[i]);
        out += buf;
      }
      out += "]";
    }
    const auto list = [&](const char* name, const uint64_t* a, uint32_t n) {
      out += name;
      for (uint32_t i = 0; i < n; ++i) {
        if (!a[i]) continue;
        std::snprintf(buf, sizeof(buf), " %u:%llu", i, (unsigned long long)a[i]);
        out += buf;
      }
      out += " ]";
    };
    list(" | refuse31[", refuse_.data(), uint32_t(refuse_.size()));
    list(" cut31[", cut_.data(), uint32_t(cut_.size()));
    list(" lone31[", lone_.data(), uint32_t(lone_.size()));
    std::snprintf(buf, sizeof(buf), " c51[same=%llu other=%llu]", (unsigned long long)reg_same_,
                  (unsigned long long)reg_other_);
    out += buf;
    list(" vsreg31[", vs_reg_.data(), uint32_t(vs_reg_.size()));
    out += " vsex31[";
    for (uint32_t i = 0; i < examples_; ++i) {
      const VsExample& e = example_[i];
      float a[4], b[4];
      std::memcpy(a, e.was.data(), 16);
      std::memcpy(b, e.now.data(), 16);
      std::snprintf(buf, sizeof(buf), "%s c%u (%.4g %.4g %.4g %.4g)->(%.4g %.4g %.4g %.4g)", i ? " ;" : "", e.reg,
                    a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
      out += buf;
    }
    out += " ]";
    phase_ = {};
    refuse_ = {}, cut_ = {}, vs_reg_ = {}, lone_ = {};
    reg_same_ = reg_other_ = 0;
    used_ = 0, frames_ = 0, examples_ = 0;
    return out;
  }

 private:
  // Is VS register c51 (kWatchReg) one value for every G-buffer draw of a frame that reads it, or a value per draw:
  // each draw against the frame's first one.
  void NoteFrameReg(const Facts& f) {
    for (uint32_t i = 0; i < f.vs_n && i < kLiveRegs; ++i) {
      if (f.vs_reg[i] != kWatchReg) continue;
      if (!frame_reg_set_) {
        frame_reg_set_ = true;
        frame_reg_ = f.vs_val[i];
      } else {
        ++(f.vs_val[i] == frame_reg_ ? reg_same_ : reg_other_);
      }
      return;
    }
  }
  // Which of the kept VS registers moved (255: another register, or the kept sets differ).
  void NoteVs(const Facts& was, const Facts& now) {
    bool found = false;
    if (was.vs_n == now.vs_n && was.vs_reg == now.vs_reg) {
      for (uint32_t i = 0; i < now.vs_n && i < kLiveRegs; ++i) {
        if (was.vs_val[i] == now.vs_val[i]) continue;
        found = true;
        ++vs_reg_[now.vs_reg[i]];
        // examples spread over the window: the first one, then every 4096th moved register
        if ((vs_moves_++ & 4095u) == 0 && examples_ < example_.size())
          example_[examples_++] = {now.vs_reg[i], was.vs_val[i], now.vs_val[i]};
      }
    }
    if (!found) ++vs_reg_[255];
  }
  struct Slot {
    uint64_t item = 0;
    uint32_t frame = 0;
    uint8_t cls = 0;
    Facts facts;
  };
  std::unique_ptr<Slot[]> slots_;
  std::array<PhaseCounters, kPhaseSlots> phase_{};
  std::array<uint64_t, 32> refuse_{}, cut_{};
  std::array<uint64_t, 48> lone_{};
  std::array<uint32_t, 4> frame_reg_{};
  bool frame_reg_set_ = false;
  uint64_t reg_same_ = 0, reg_other_ = 0;
  std::array<uint64_t, 256> vs_reg_{};
  std::array<VsExample, 6> example_{};
  uint32_t examples_ = 0, vs_moves_ = 0;
  uint64_t used_ = 0, frames_ = 0;
};

inline uint64_t Mix(uint64_t h, uint64_t v) {
  h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
  return h * 0xD6E8FEB86659FD93ull;
}
// Hash of the 16-byte registers of `bank` (host bytes) whose bit is set in `regs` (256 bits) from register `first` up.
// With `f`: the first kLiveRegs of them are also kept by value (vs_reg / vs_val / vs_n).
inline uint64_t HashRegs(const uint8_t* bank, size_t bank_bytes, const std::array<uint64_t, 4>& regs, uint32_t first,
                         Facts* f = nullptr) {
  uint64_t h = 0;
  for (uint32_t r = first; r < 256 && (size_t(r) + 1) * 16 <= bank_bytes; ++r) {
    if (!((regs[r >> 6] >> (r & 63u)) & 1u)) continue;
    uint64_t a, b;
    std::memcpy(&a, bank + size_t(r) * 16, 8);
    std::memcpy(&b, bank + size_t(r) * 16 + 8, 8);
    h = Mix(Mix(Mix(h, r), a), b);
    if (f && f->vs_n < kLiveRegs) {
      f->vs_reg[f->vs_n] = uint8_t(r);
      std::memcpy(f->vs_val[f->vs_n].data(), bank + size_t(r) * 16, 16);
      ++f->vs_n;
    }
  }
  return h;
}

}  // namespace quest_sdc_item
