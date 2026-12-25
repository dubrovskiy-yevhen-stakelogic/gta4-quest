// The CONSTANTS of a static draw, in the SHADOW. std only; needs quest/rage/rage_static.h. Included by
// gta4-recomp/src/gta4_native_hooks.cpp and by quest/sr3/tests/sr3_template_tests.cpp.
//
// THE CLAIM UNDER TEST. A record emitted without running the guest's command needs the two constant banks of the
// device as the guest would have left them at each draw. The reader predicts the writes: the prologue's c0..c11 (the
// vertex bank, and the pixel bank when the game's flag says so) and the ambient vector (uploaded only when the
// command changes it), then per draw the material's registers in the game's order. The claim: these are ALL the
// writes - the banks at draw j equal the banks at the command's entry with exactly these writes applied.
// (quest/rage's own shadow compares each predicted register with the device; it cannot see a write the reader does
// not predict. This one can: any other change of either bank inside the command shows up as a difference.)
//
// THE SHADOW: at the command's entry both banks are copied; at each DrawIndexedVertices the predicted writes are
// applied to the copy and the copy is compared with the device, register by register. A difference is counted by
// register and the copy is taken from the device again, so one miss does not repeat. Nothing is written to the
// guest and nothing is drawn differently.
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "../rage/rage_static.h"

namespace quest_sr3 {

inline constexpr uint32_t kVsBank = 0x780, kVsRegs = 256;  // quest_rage::off::kDevVsConstants, 16 B a register
inline constexpr uint32_t kPsBank = 0x1780, kPsRegs = 224; // quest_rage::off::kDevPsConstants

struct ConstCounters {
  uint64_t commands = 0, draws = 0, exact = 0;
  uint64_t bad_vs = 0, bad_ps = 0;         // draws with a differing register in that bank
  uint64_t ambient_uploads = 0;            // commands whose prologue changed the ambient vector
  uint64_t skipped = 0;                    // draws not judged (a register write the copy cannot hold, a bad read)
  uint32_t vs_reg[kVsRegs] = {}, ps_reg[kPsRegs] = {};  // differing registers (each counted once per draw)
};

struct ConstShadow {
  std::array<uint8_t, kVsRegs * 16> vs{};
  std::array<uint8_t, kPsRegs * 16> ps{};
  uint8_t ambient_before[16] = {};  // the game's ambient vector at the command's entry (raw)
  bool active = false, prologue_done = false;
  ConstCounters c;
};

// The command's entry (before the guest's routine): the banks and the ambient vector as they are now.
template <class M>
void ConstBegin(ConstShadow& s, const M& mem, const uint8_t* device) {
  std::memcpy(s.vs.data(), device + kVsBank, s.vs.size());
  std::memcpy(s.ps.data(), device + kPsBank, s.ps.size());
  quest_rage::Loader<M> l{mem};
  s.active = l.Bytes(quest_rage::kAmbientVector, 16, s.ambient_before);
  s.prologue_done = false;
  if (s.active) ++s.c.commands;
}

namespace detail {
inline void PutRegs(uint8_t* bank, uint32_t bank_regs, uint32_t reg, const uint8_t* bytes, uint32_t regs, bool* ok) {
  if (reg >= bank_regs || regs > bank_regs - reg) {
    *ok = false;
    return;
  }
  std::memcpy(bank + 16 * size_t(reg), bytes, 16 * size_t(regs));
}
}  // namespace detail

// The prologue's writes on the copy: c0..c11, and the ambient vector when the command's bytes change it
// (sub_8235CA58 / sub_8235CAC8: element 0 = scaled byte +50, element 2 = byte +51; the whole 16-byte vector goes to
// the variable's vertex and pixel registers).
inline void ConstPrologue(ConstShadow& s, const quest_rage::DrawList& list, bool* ok) {
  if (list.uploads) {
    detail::PutRegs(s.vs.data(), kVsRegs, 0, list.c0_11, 12, ok);
    if (list.ps_gets_transforms) detail::PutRegs(s.ps.data(), kPsRegs, 0, list.c0_11, 12, ok);
  }
  uint8_t vector[16];
  std::memcpy(vector, s.ambient_before, 16);
  bool changed = false;
  for (int i = 0; i < 2; ++i) {
    const float before = quest_rage::LoadBeF32(vector + 8 * i);
    if (before != list.ambient[i]) {
      quest_rage::StoreBeF32(vector + 8 * i, list.ambient[i]);
      changed = true;
    }
  }
  if (!changed) return;
  ++s.c.ambient_uploads;
  if (list.ambient_vs_reg != 0xFFFF) detail::PutRegs(s.vs.data(), kVsRegs, list.ambient_vs_reg, vector, 1, ok);
  if (list.ambient_ps_reg != 0xFFFF) detail::PutRegs(s.ps.data(), kPsRegs, list.ambient_ps_reg, vector, 1, ok);
}

// DrawIndexedVertices number j of the command (the guest's Apply has run): the predicted writes of this draw - its
// values read from the game's memory now - on the copy, then the copy against the device.
template <class M>
void ConstDraw(ConstShadow& s, const M& mem, const uint8_t* device, const quest_rage::DrawList& list, size_t j) {
  if (!s.active || j >= list.draws.size()) return;
  ConstCounters& c = s.c;
  ++c.draws;
  bool ok = true;
  if (!s.prologue_done) {
    s.prologue_done = true;
    ConstPrologue(s, list, &ok);
  }
  const quest_rage::Draw& d = list.draws[j];
  quest_rage::Loader<M> l{mem};
  for (uint32_t i = 0; i < d.reg_count && ok; ++i) {
    const quest_rage::RegWrite& w = list.regs[d.first_reg + i];
    if (w.kind != quest_rage::RegKind::kFloat) {  // (integer / boolean constants live elsewhere: never seen on the route)
      ok = false;
      break;
    }
    uint8_t value[16];
    for (uint32_t r = 0; r < w.vec4s && ok; ++r) {
      if (!l.Bytes(w.source + 16 * r, 16, value)) ok = false;
      else detail::PutRegs(w.ps ? s.ps.data() : s.vs.data(), w.ps ? kPsRegs : kVsRegs, w.reg + r, value, 1, &ok);
    }
  }
  if (!ok) {
    ++c.skipped;
  } else {
    const bool vs_same = std::memcmp(s.vs.data(), device + kVsBank, s.vs.size()) == 0;
    const bool ps_same = std::memcmp(s.ps.data(), device + kPsBank, s.ps.size()) == 0;
    if (vs_same && ps_same) {
      ++c.exact;
      return;
    }
    if (!vs_same) {
      ++c.bad_vs;
      for (uint32_t r = 0; r < kVsRegs; ++r)
        if (std::memcmp(s.vs.data() + 16 * r, device + kVsBank + 16 * r, 16) != 0) ++c.vs_reg[r];
    }
    if (!ps_same) {
      ++c.bad_ps;
      for (uint32_t r = 0; r < kPsRegs; ++r)
        if (std::memcmp(s.ps.data() + 16 * r, device + kPsBank + 16 * r, 16) != 0) ++c.ps_reg[r];
    }
  }
  // (judged or not: go on from what the device holds)
  std::memcpy(s.vs.data(), device + kVsBank, s.vs.size());
  std::memcpy(s.ps.data(), device + kPsBank, s.ps.size());
}

inline std::string ConstLine(const ConstCounters& c, uint64_t frames) {
  char buf[256];
  std::string out;
  std::snprintf(buf, sizeof(buf),
                "sr3-const frames=%llu cmds=%llu draws=%llu exact=%llu bad_vs=%llu bad_ps=%llu skipped=%llu "
                "ambient_uploads=%llu vs:",
                (unsigned long long)frames, (unsigned long long)c.commands, (unsigned long long)c.draws,
                (unsigned long long)c.exact, (unsigned long long)c.bad_vs, (unsigned long long)c.bad_ps,
                (unsigned long long)c.skipped, (unsigned long long)c.ambient_uploads);
  out += buf;
  uint32_t shown = 0;
  for (uint32_t r = 0; r < kVsRegs && shown < 24; ++r)
    if (c.vs_reg[r]) std::snprintf(buf, sizeof(buf), " c%u=%u", r, c.vs_reg[r]), out += buf, ++shown;
  out += " ps:";
  shown = 0;
  for (uint32_t r = 0; r < kPsRegs && shown < 24; ++r)
    if (c.ps_reg[r]) std::snprintf(buf, sizeof(buf), " c%u=%u", r, c.ps_reg[r]), out += buf, ++shown;
  return out;
}

}  // namespace quest_sr3
