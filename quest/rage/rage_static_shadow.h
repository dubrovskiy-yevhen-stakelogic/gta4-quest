// The SHADOW comparison of the native static-draw reader (quest/rage/rage_static.h) against what the game really
// drew. std only: the hooks in gta4_native_hooks.cpp (sub_821BB6D8 / sub_82A3E348, cvar gta4_quest_rage_shadow,
// default 0) and the host test quest/rage/tests/rage_static_tests.cpp include it.
//
//   ShadowBegin  - before the guest's command routine runs: BuildDrawList from the command.
//   ShadowDraw   - at every DrawIndexedVertices issued while the routine runs: draw N of the list against the call's
//                  arguments and the D3D device block (buffers, declaration, shaders, c0..c11, the material's
//                  registers and textures).
//   ShadowEnd    - after the routine: draw count, the ambient vector, the quaternion the routine stored back.
// Nothing is written to the guest and the game draws as usual: the picture cannot change.
//
// Counters are per field, in the style of quest/sdc/sdc_sr0.h: plain sums over a ~5 s window and one log line
// (GTA4ND 'rage-shadow'). A command whose list is REFUSED by the reader (Status != kOk) is counted by reason and
// not compared.
// The NEGATIVE CONTROL (bit 2): in 1 command of 16 one predicted field of the first draw is spoiled on purpose; the
// comparison must report exactly that field (ctl caught / injected); such commands stay out of the mismatch sums.
#pragma once

#include <cstdio>
#include <string>

#include "rage_static.h"

namespace quest_rage {

inline constexpr uint32_t kShadowOn = 1, kShadowControl = 2;

enum Field : uint32_t {
  kFieldPrimitive,  // r4 of DrawIndexedVertices
  kFieldBase,       // r5: base vertex, 0
  kFieldStart,      // r6: start index, 0
  kFieldCount,      // r7: index count
  kFieldIb,         // device index buffer
  kFieldVb,         // device stream 0
  kFieldDecl,       // device vertex declaration
  kFieldVs,         // the guest's current-VS cache (material path)
  kFieldPs,         // the guest's current-PS cache
  kFieldC0_11,      // VS c0..c11 in the device
  kFieldPsC0_11,    // PS c0..c11 in the device (when the PS receives the transforms)
  kFieldVsReg,      // a float register group written by the pass, VS
  kFieldPsReg,      // ... PS
  kFieldTexture,    // device texture stage against the D3D texture the reader resolves (TexBind::d3d)
  kFieldLight,      // the lighting word 0x82FADDD0 at the first draw
  kFieldAmbient,    // kAmbientVector [0] / [2] after the command
  kFieldQuat,       // the normalised quaternion stored back into the command
  kFieldDrawCount,  // number of draws of the command
  kFields
};
inline const char* FieldName(uint32_t f) {
  static const char* const names[kFields] = {"prim", "base", "start", "count", "ib", "vb", "decl", "vs", "ps",
                                             "c0_11", "psc0_11", "vsreg", "psreg", "tex", "light", "amb", "quat",
                                             "draws"};
  return f < kFields ? names[f] : "?";
}
inline constexpr uint32_t kLightWord = 0x82FADDD0;  // what sub_8235CF60 stores before render state 24  G20:25765

struct ShadowCounters {
  uint64_t commands = 0, empty = 0, material = 0, depth_only = 0, clean = 0;
  uint64_t refused[size_t(Status::kCount)] = {};
  uint64_t draws_predicted = 0, draws_seen = 0, draws_extra = 0, draws_missing = 0;
  uint64_t compared[kFields] = {}, mismatched[kFields] = {};
  uint64_t alt_stream = 0, nonfloat_regs = 0, reg_writes = 0, tex_binds = 0, states = 0;
  uint64_t models = 0, models_culled = 0, geometries = 0, geometries_culled = 0, other_bucket = 0, no_technique = 0;
  uint64_t ctl_injected = 0, ctl_caught = 0, ctl_other = 0;
  // the first mismatch of the window, for the log
  bool sample = false;
  uint32_t sample_field = 0, sample_model = 0, sample_draw = 0, sample_want = 0, sample_got = 0;
  uint32_t accessors[4] = {};  // distinct texture accessors (vtable +60) seen
  // the texture guess by accessor ([0] sub_828D9F98, the direct one; [1] any other): mismatched, compared; the
  // distinct vtable +48 functions of the objects whose accessor is the reference one (sub_828E0C80)
  uint64_t tex_by_acc[2][2] = {};
  uint32_t ref_getters[4] = {};
  uint64_t tex_unknown = 0;  // texture binds whose accessor / getter the reader does not know (not compared)
};

struct DrawArgs {
  uint32_t primitive = 0, start_index = 0, index_count = 0;
  int32_t base_vertex = 0;
};

struct ShadowState {
  DrawList list;
  ShadowCounters counters;
  bool active = false, control = false;
  uint32_t control_field = 0, seen = 0, serial = 0;
  uint32_t bad_mask = 0;                          // fields that mismatched in this command
  uint64_t cmp[kFields] = {}, bad[kFields] = {};  // this command's sums (merged at the end unless it is a control)
  bool have_sample = false;
  uint32_t s_field = 0, s_draw = 0, s_want = 0, s_got = 0;
};

namespace detail {
inline void Note(ShadowState& s, uint32_t field, bool equal, uint32_t draw, uint32_t want, uint32_t got) {
  ++s.cmp[field];
  if (equal) return;
  ++s.bad[field];
  s.bad_mask |= 1u << field;
  if (!s.have_sample) s.have_sample = true, s.s_field = field, s.s_draw = draw, s.s_want = want, s.s_got = got;
}
template <class M>
bool SameBytes(Loader<M>& l, uint32_t address, const uint8_t* want, uint32_t bytes) {
  uint8_t got[16];
  for (uint32_t done = 0; done < bytes; done += 16) {
    const uint32_t step = bytes - done < 16 ? bytes - done : 16;
    if (!l.Bytes(address + done, step, got) || std::memcmp(got, want + done, step) != 0) return false;
  }
  return true;
}
}  // namespace detail

// Spoil one predicted field of draw 0 (the negative control). Returns the field, or kFields when the list has
// nothing of that kind to spoil.
inline uint32_t Spoil(DrawList& list, uint32_t pick) {
  if (list.draws.empty()) return kFields;
  Draw& d = list.draws[0];
  static constexpr uint32_t kChoices[] = {kFieldCount, kFieldIb, kFieldVb,    kFieldDecl,  kFieldVs,
                                          kFieldPs,    kFieldC0_11, kFieldVsReg, kFieldPsReg, kFieldPrimitive};
  for (uint32_t tries = 0; tries < 10; ++tries) {
    const uint32_t field = kChoices[(pick + tries) % 10];
    switch (field) {
      case kFieldCount: d.index_count ^= 3; return field;
      case kFieldPrimitive: d.primitive_d3d ^= 1; return field;
      case kFieldIb: d.ib_d3d ^= 0x40; return field;
      case kFieldVb: d.vb_d3d ^= 0x40; return field;
      case kFieldDecl: d.decl_d3d ^= 0x40; return field;
      case kFieldVs: if (list.path != Path::kMaterial) break; d.vs_d3d ^= 0x40; return field;
      case kFieldPs: if (list.path != Path::kMaterial) break; d.ps_d3d ^= 0x40; return field;
      case kFieldC0_11: if (!list.uploads) break; list.c0_11[131] ^= 1; return field;  // one bit of the WVP
      case kFieldVsReg:
      case kFieldPsReg:
        for (uint32_t i = 0; i < d.reg_count; ++i) {
          RegWrite& w = list.regs[d.first_reg + i];
          if (w.kind != RegKind::kFloat || !w.vec4s || w.ps != (field == kFieldPsReg)) continue;
          bool shadowed = false;  // (a later write of the same register would hide the spoiled bytes)
          for (uint32_t j = i + 1; j < d.reg_count; ++j) {
            const RegWrite& o = list.regs[d.first_reg + j];
            shadowed = shadowed || (o.ps == w.ps && o.kind == RegKind::kFloat && o.reg <= w.reg &&
                                    uint32_t(o.reg) + o.vec4s > w.reg);
          }
          if (shadowed) continue;
          list.blob[w.blob + 3] ^= 1;
          return field;
        }
        break;
      default: break;
    }
  }
  return kFields;
}

template <class M>
void ShadowBegin(const M& mem, uint32_t command, uint32_t mode, ShadowState& s) {
  s.active = true, s.control = false, s.seen = 0, s.bad_mask = 0, s.have_sample = false;
  for (uint32_t f = 0; f < kFields; ++f) s.cmp[f] = s.bad[f] = 0;
  BuildDrawList(mem, command, &s.list);
  ++s.serial;
  if ((mode & kShadowControl) && (s.serial & 15) == 0 && s.list.status == Status::kOk) {
    s.control_field = Spoil(s.list, s.serial >> 4);
    s.control = s.control_field != kFields;
  }
}

// One DrawIndexedVertices call inside the command. `device` = r3 of the call.
template <class M>
void ShadowDraw(const M& mem, uint32_t device, const DrawArgs& a, ShadowState& s) {
  if (!s.active) return;
  const uint32_t index = s.seen++;
  const DrawList& list = s.list;
  if (list.status != Status::kOk || index >= list.draws.size()) return;
  const Draw& d = list.draws[index];
  Loader<M> l{mem};
  using detail::Note;
  Note(s, kFieldPrimitive, a.primitive == d.primitive_d3d, index, d.primitive_d3d, a.primitive);
  Note(s, kFieldBase, a.base_vertex == 0, index, 0, uint32_t(a.base_vertex));
  Note(s, kFieldStart, a.start_index == 0, index, 0, a.start_index);
  Note(s, kFieldCount, a.index_count == d.index_count, index, d.index_count, a.index_count);
  uint32_t got = l.U32(device + off::kDevIndexBuffer);
  Note(s, kFieldIb, got == d.ib_d3d, index, d.ib_d3d, got);
  if (!d.alt_stream) {  // (the second-stream variant binds through sub_828BEA58: not read)
    got = l.U32(device + off::kDevStreams);
    Note(s, kFieldVb, got == d.vb_d3d, index, d.vb_d3d, got);
    if (d.decl) {
      got = l.U32(device + off::kDevDeclaration);
      Note(s, kFieldDecl, got == d.decl_d3d, index, d.decl_d3d, got);
    }
  }
  if (list.uploads) {
    Note(s, kFieldC0_11, detail::SameBytes(l, device + off::kDevVsConstants, list.c0_11, 192), index, 0, 0);
    if (list.ps_gets_transforms)
      Note(s, kFieldPsC0_11, detail::SameBytes(l, device + off::kDevPsConstants, list.c0_11, 192), index, 0, 0);
  }
  if (index == 0 && list.light_applies) {
    got = l.U32(kLightWord);
    Note(s, kFieldLight, got == list.light_word, index, list.light_word, got);
  }
  if (list.path != Path::kMaterial) return;
  got = l.U32(kCachedVs);
  Note(s, kFieldVs, got == d.vs_d3d, index, d.vs_d3d, got);
  got = l.U32(kCachedPs);
  Note(s, kFieldPs, got == d.ps_d3d, index, d.ps_d3d, got);
  if (list.uploads) {
    for (uint32_t i = 0; i < d.reg_count; ++i) {
      const RegWrite& w = list.regs[d.first_reg + i];
      if (w.kind != RegKind::kFloat) continue;
      for (uint32_t r = 0; r < w.vec4s; ++r) {
        const uint32_t reg = uint32_t(w.reg) + r;
        bool later = false;  // the pass's last write of a register is what the device holds at the draw
        for (uint32_t j = i + 1; j < d.reg_count && !later; ++j) {
          const RegWrite& o = list.regs[d.first_reg + j];
          later = o.ps == w.ps && o.kind == RegKind::kFloat && o.reg <= reg && uint32_t(o.reg) + o.vec4s > reg;
        }
        if (later) continue;
        const uint32_t base = w.ps ? off::kDevPsConstants : off::kDevVsConstants;
        Note(s, w.ps ? kFieldPsReg : kFieldVsReg,
             detail::SameBytes(l, device + base + 16 * reg, list.blob.data() + w.blob + 16 * r, 16), index, reg,
             w.param);
      }
    }
  }
  for (uint32_t i = 0; i < d.tex_count; ++i) {
    const TexBind& t = list.textures[d.first_tex + i];
    bool later = false;
    for (uint32_t j = i + 1; j < d.tex_count && !later; ++j) later = list.textures[d.first_tex + j].stage == t.stage;
    if (later) continue;
    got = l.U32(device + off::kDevTextures + 4 * uint32_t(t.stage));
    if (t.texture && !t.d3d_known) {
      ++s.counters.tex_unknown;
      continue;
    }
    const uint32_t want = t.texture ? t.d3d : t.d3d_guess;  // (an unbind: 0, as before)
    Note(s, kFieldTexture, got == want, index, want, got);
    {
      const int kind = t.accessor == off::kTexAccDirect ? 0 : 1;
      ++s.counters.tex_by_acc[kind][1];
      if (got != want) ++s.counters.tex_by_acc[kind][0];
    }
  }
}

// After the guest's routine returned.
template <class M>
void ShadowEnd(const M& mem, ShadowState& s) {
  if (!s.active) return;
  s.active = false;
  ShadowCounters& c = s.counters;
  const DrawList& list = s.list;
  ++c.commands;
  if (list.status != Status::kOk) {
    ++c.refused[size_t(list.status)];
    return;
  }
  Loader<M> l{mem};
  const uint32_t predicted = uint32_t(list.draws.size());
  detail::Note(s, kFieldDrawCount, s.seen == predicted, 0, predicted, s.seen);
  if (list.empty == Empty::kNo) {
    uint8_t want[4], got[4];
    bool same = true;
    for (int i = 0; i < 2 && same; ++i) {  // [0] (scaled) and [2]
      StoreBeF32(want, list.ambient[i]);
      same = l.Bytes(kAmbientVector + 8 * uint32_t(i), 4, got) && std::memcmp(want, got, 4) == 0;
    }
    detail::Note(s, kFieldAmbient, same, 0, 0, 0);
    same = true;
    for (int i = 0; i < 4 && same; ++i) {
      StoreBeF32(want, list.quat[i]);
      same = l.Bytes(list.command.address + off::kCmdQuat + 4 * uint32_t(i), 4, got) && std::memcmp(want, got, 4) == 0;
    }
    detail::Note(s, kFieldQuat, same, 0, 0, 0);
  }
  if (s.control) {
    // (the PS receives the same c0..c11: a spoiled transform shows under both fields)
    const uint32_t own = 1u << s.control_field | (s.control_field == kFieldC0_11 ? 1u << kFieldPsC0_11 : 0u);
    ++c.ctl_injected;
    if (s.bad_mask & (1u << s.control_field)) ++c.ctl_caught;
    if (s.bad_mask & ~own) ++c.ctl_other;
    return;
  }
  if (list.empty != Empty::kNo) ++c.empty;
  else ++(list.path == Path::kMaterial ? c.material : c.depth_only);
  c.draws_predicted += predicted, c.draws_seen += s.seen;
  if (s.seen > predicted) c.draws_extra += s.seen - predicted;
  if (s.seen < predicted) c.draws_missing += predicted - s.seen;
  for (uint32_t f = 0; f < kFields; ++f) c.compared[f] += s.cmp[f], c.mismatched[f] += s.bad[f];
  if (!s.bad_mask) ++c.clean;
  c.models += list.walk.models, c.models_culled += list.walk.models_culled;
  c.geometries += list.walk.geometries, c.geometries_culled += list.walk.geometries_culled;
  c.other_bucket += list.walk.geometries_other_bucket, c.no_technique += list.walk.geometries_no_technique;
  c.states += list.states.size() / 2;
  for (const Draw& d : list.draws) c.alt_stream += d.alt_stream;
  for (const RegWrite& w : list.regs) ++c.reg_writes, c.nonfloat_regs += w.kind != RegKind::kFloat;
  for (const TexBind& t : list.textures) {
    ++c.tex_binds;
    for (uint32_t& slot : c.accessors) {
      if (slot == t.accessor || !t.accessor) break;
      if (!slot) {
        slot = t.accessor;
        break;
      }
    }
    if (t.accessor == off::kTexAccReference)  // (the inner objects' vtable +52 functions: the assumed "self")
      for (uint32_t& slot : c.ref_getters) {
        if (slot == t.inner_self || !t.inner_self) break;
        if (!slot) {
          slot = t.inner_self;
          break;
        }
      }
  }
  if (s.have_sample && !c.sample) {
    c.sample = true, c.sample_field = s.s_field, c.sample_model = list.command.model_index;
    c.sample_draw = s.s_draw, c.sample_want = s.s_want, c.sample_got = s.s_got;
  }
}

// The window's log line; the counters are reset by the caller.
inline std::string ShadowLine(const ShadowCounters& c, uint64_t frames) {
  char buf[512];
  const double per = frames ? 1.0 / double(frames) : 0.0;
  std::snprintf(buf, sizeof(buf),
                "rage-shadow frames=%llu cmds/f=%.1f (material %.1f depth %.1f empty %.1f) clean=%llu/%llu "
                "draws/f pred=%.1f seen=%.1f extra=%llu missing=%llu | refused: override=%llu vtable=%llu "
                "badread=%llu toomany=%llu | bad/compared:",
                (unsigned long long)frames, double(c.commands) * per, double(c.material) * per,
                double(c.depth_only) * per, double(c.empty) * per, (unsigned long long)c.clean,
                (unsigned long long)(c.material + c.depth_only + c.empty), double(c.draws_predicted) * per,
                double(c.draws_seen) * per, (unsigned long long)c.draws_extra, (unsigned long long)c.draws_missing,
                (unsigned long long)c.refused[size_t(Status::kOverride)],
                (unsigned long long)c.refused[size_t(Status::kForeignVtable)],
                (unsigned long long)c.refused[size_t(Status::kBadRead)],
                (unsigned long long)c.refused[size_t(Status::kTooMany)]);
  std::string out = buf;
  for (uint32_t f = 0; f < kFields; ++f) {
    std::snprintf(buf, sizeof(buf), " %s=%llu/%llu", FieldName(f), (unsigned long long)c.mismatched[f],
                  (unsigned long long)c.compared[f]);
    out += buf;
  }
  std::snprintf(buf, sizeof(buf),
                " | walk/f models=%.1f culled=%.1f geoms=%.1f culled=%.1f bucket=%.1f notech=%.1f | regs/f=%.1f "
                "nonfloat=%llu tex/f=%.1f states/f=%.1f alt_stream=%llu | ctl=%llu/%llu other=%llu | tex_acc=%08X,"
                "%08X,%08X,%08X",
                double(c.models) * per, double(c.models_culled) * per, double(c.geometries) * per,
                double(c.geometries_culled) * per, double(c.other_bucket) * per, double(c.no_technique) * per,
                double(c.reg_writes) * per, (unsigned long long)c.nonfloat_regs, double(c.tex_binds) * per,
                double(c.states) * per, (unsigned long long)c.alt_stream, (unsigned long long)c.ctl_caught,
                (unsigned long long)c.ctl_injected, (unsigned long long)c.ctl_other, c.accessors[0], c.accessors[1],
                c.accessors[2], c.accessors[3]);
  out += buf;
  std::snprintf(buf, sizeof(buf), " | tex direct=%llu/%llu ref=%llu/%llu ref_get=%08X,%08X,%08X,%08X unknown=%llu",
                (unsigned long long)c.tex_by_acc[0][0], (unsigned long long)c.tex_by_acc[0][1],
                (unsigned long long)c.tex_by_acc[1][0], (unsigned long long)c.tex_by_acc[1][1], c.ref_getters[0],
                c.ref_getters[1], c.ref_getters[2], c.ref_getters[3], (unsigned long long)c.tex_unknown);
  out += buf;
  if (c.sample) {
    std::snprintf(buf, sizeof(buf), " | first: %s model=%u draw=%u want=%08X got=%08X", FieldName(c.sample_field),
                  c.sample_model, c.sample_draw, c.sample_want, c.sample_got);
    out += buf;
  }
  return out;
}

}  // namespace quest_rage
