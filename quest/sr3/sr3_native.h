// The NATIVE material path of a static drawable - the guest's own leaf setters called in the guest's order with the
// guest's arguments, from the fast reader's cached draw list, instead of the guest's walk (sub_828D41A8 ->
// sub_828C4338) and its interpretation of the passes (sub_828C6620 -> sub_828C8F38 -> sub_828C8DB0 / sub_828C8E80). std
// only; needs rage_static_fast.h.
//
// WHY LEAF CALLS and not bytes written into the device: the leaf setters are the guest's (redundancy caches, the
// D3D device block, the title hooks' Set* notes all stay consistent by construction), so the device after a native
// drawable is what the guest's code would have left, and the capture reads it as always. What goes away is the
// walk, the culling, the technique choice and the reading of the pass's maps.
//
// THE SEQUENCE (read from the generated code, G70 / G71 / G60 line numbers): sub_828D41A8(lod group, shader group,
//   matrix, bucket, lod, mask):
//     sub_828BD250(view, matrix)                                   once (kCallMatrix)
//     per model of the lod: sub_828C4338 -> per drawn geometry sub_828C6620(shader, model, i, lod, end):
//       sub_828C6568: end flag byte -> 0x831C3DD9, technique -> 0x831C3DE0 (only when the shader has one)
//       per pass:  pass -> 0x831C3DDC
//         sub_828C8F38: sub_828E02E8(state, value) per pair          (kCallState)
//           sub_828C8DB0: sub_828DFF00(vs program)                   (kCallVs)
//             per map entry: a texture -> sub_828E01B8(program, slot, object, n, states)   (kCallVsTexture)
//                            else      -> sub_828E0348(program, slot, data, items)         (kCallVsConstants)
//           sub_828C8E80: sub_828DFF28(ps program)                   (kCallPs)
//             per map entry: sub_828E02B0 / sub_828E0360             (kCallPsTexture / kCallPsConstants)
//         sub_828C42F0(model, i)                                     (kCallDraw: the geometry's bind + DrawIndexedVertices)
//         end flag set: sub_827BAEE0(pass)                           (kCallReset: the pass's states back to defaults)
//         0 -> 0x831C3DDC
//       0 -> 0x831C3DE0
//
// One generator (GeometryCalls / DrawableCalls) feeds a sink. The hooks use two sinks: one that performs the calls
// (live), one that records them - and the guest's real calls are recorded by tiny wrappers of the same nine leaf
// functions, so the two records can be compared command by command BEFORE anything runs natively (TraceEqual).
#pragma once

#include <cstdint>
#include <vector>

#include "../rage/rage_static_fast.h"

namespace quest_sr3 {

inline constexpr uint32_t kGlobalEndFlag = 0x831C3DD9u;    // u8, sub_828C6568 (G70: stb r28,15833)
inline constexpr uint32_t kGlobalPass = 0x831C3DDCu;       // u32, sub_828C6620 (stw r3,15836)
inline constexpr uint32_t kGlobalTechnique = 0x831C3DE0u;  // u32, sub_828C6568 / sub_828C6620 (stw r11,15840)

enum CallKind : uint8_t {
  kCallMatrix,       // sub_828BD250(view, matrix)
  kCallState,        // sub_828E02E8(state, value)
  kCallVs,           // sub_828DFF00(program)
  kCallPs,           // sub_828DFF28(program)
  kCallVsTexture,    // sub_828E01B8(program, slot, texture object, n, sampler states)
  kCallPsTexture,    // sub_828E02B0(...)
  kCallVsConstants,  // sub_828E0348(program, slot, data, items)
  kCallPsConstants,  // sub_828E0360(...)
  kCallDraw,         // sub_828C42F0(model, geometry index)
  kCallReset,        // sub_827BAEE0(pass)
  kCallKinds
};
inline const char* CallName(uint32_t k) {
  static const char* const kNames[kCallKinds] = {"matrix", "state", "vs",   "ps",   "vs_tex",
                                                 "ps_tex", "vs_c",  "ps_c", "draw", "reset"};
  return k < kCallKinds ? kNames[k] : "?";
}
struct Call {
  uint8_t kind = 0;
  uint32_t a[5] = {};
  bool operator==(const Call& o) const {
    return kind == o.kind && a[0] == o.a[0] && a[1] == o.a[1] && a[2] == o.a[2] && a[3] == o.a[3] && a[4] == o.a[4];
  }
};

// A sink has:  void Store8(uint32_t address, uint8_t), void Store32(uint32_t address, uint32_t),
//              void Call(CallKind, a0, a1, a2, a3, a4).
struct TraceSink {
  std::vector<Call>* out;
  void Store8(uint32_t, uint8_t) {}
  void Store32(uint32_t, uint32_t) {}
  void Call(CallKind kind, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0, uint32_t a4 = 0) {
    out->push_back(quest_sr3::Call{uint8_t(kind), {a0, a1, a2, a3, a4}});
  }
};

namespace detail {
// One half of a pass (ps = 0 / 1): the shader, then the map's entries in the map's order (the reader keeps the
// textures and the constants of a draw in two lists; `order` is the entry's index in its map).
template <class Sink>
void HalfCalls(const quest_rage::DrawList& proto, const quest_rage::Draw& d, uint8_t ps, Sink& sink) {
  sink.Call(ps ? kCallPs : kCallVs, ps ? d.ps_program : d.vs_program);
  const uint32_t program = ps ? d.ps_program : d.vs_program;
  uint32_t t = 0, r = 0;
  for (;;) {
    while (t < d.tex_count && proto.textures[d.first_tex + t].ps != ps) ++t;
    while (r < d.reg_count && proto.regs[d.first_reg + r].ps != ps) ++r;
    const quest_rage::TexBind* const tex = t < d.tex_count ? &proto.textures[d.first_tex + t] : nullptr;
    const quest_rage::RegWrite* const reg = r < d.reg_count ? &proto.regs[d.first_reg + r] : nullptr;
    if (!tex && !reg) break;
    if (tex && (!reg || tex->order < reg->order)) {
      sink.Call(ps ? kCallPsTexture : kCallVsTexture, program, tex->slot, tex->texture, tex->sampler_state_count,
                tex->sampler_states);
      ++t;
    } else {
      sink.Call(ps ? kCallPsConstants : kCallVsConstants, program, reg->slot, reg->source, reg->items);
      ++r;
    }
  }
}
}  // namespace detail

// sub_828C6620 for one drawn geometry: `count` prototype draws (its passes) from `first`.
template <class Sink>
void GeometryCalls(const quest_rage::DrawList& proto, uint32_t first, uint32_t count, Sink& sink) {
  if (!count) return;
  const quest_rage::Draw& d0 = proto.draws[first];
  sink.Store8(kGlobalEndFlag, d0.end_flag);
  sink.Store32(kGlobalTechnique, d0.technique);
  for (uint32_t p = 0; p < count; ++p) {
    const quest_rage::Draw& d = proto.draws[first + p];
    sink.Store32(kGlobalPass, d.pass);
    for (uint32_t s = 0; s < d.state_count; ++s)
      sink.Call(kCallState, proto.states[2 * size_t(d.first_state + s)], proto.states[2 * size_t(d.first_state + s) + 1]);
    detail::HalfCalls(proto, d, 0, sink);
    detail::HalfCalls(proto, d, 1, sink);
    sink.Call(kCallDraw, d.model, d.geometry_i);
    if (d.end_flag) sink.Call(kCallReset, d.pass);
    sink.Store32(kGlobalPass, 0);
  }
  sink.Store32(kGlobalTechnique, 0);
}

// The draws of a fast result grouped as the guest issues them: consecutive draws of one (model, geometry) are the
// passes of one sub_828C6620 call. `on_model(model index)` is called when the walk enters a model that has draws;
// `on_geometry(first prototype draw, count)` before each geometry's calls (both for the hooks' own bookkeeping).
template <class Sink, class OnGeometry>
void DrawableCalls(const quest_rage::FastOut& fast, Sink& sink, OnGeometry&& on_geometry) {
  const quest_rage::DrawList& proto = fast.entry->proto;
  for (size_t j = 0; j < fast.draws.size();) {
    const uint32_t first = fast.draws[j];
    const quest_rage::Draw& d0 = proto.draws[first];
    uint32_t count = 1;
    while (j + count < fast.draws.size() && fast.draws[j + count] == first + count &&
           proto.draws[first + count].model_i == d0.model_i && proto.draws[first + count].geometry_i == d0.geometry_i &&
           proto.draws[first + count].pass_i == count)
      ++count;
    on_geometry(first, count);
    GeometryCalls(proto, first, count, sink);
    j += count;
  }
}

// ---- the comparison of two call records --------------------------------------------------------------------------------
struct TraceCounters {
  uint64_t commands = 0, same = 0, different = 0;
  uint64_t calls = 0;                       // guest calls compared
  uint64_t first_bad[kCallKinds + 1] = {};  // the kind of the first differing call (kCallKinds: only the length)
  uint64_t not_native = 0;                  // commands the native path would have left to the guest
};
// True when equal. On a difference: *at = the first differing index.
inline bool TraceEqual(const std::vector<Call>& guest, const std::vector<Call>& native, TraceCounters* c) {
  ++c->commands;
  c->calls += guest.size();
  const size_t n = guest.size() < native.size() ? guest.size() : native.size();
  for (size_t i = 0; i < n; ++i) {
    if (guest[i] == native[i]) continue;
    ++c->different, ++c->first_bad[guest[i].kind < kCallKinds ? guest[i].kind : kCallKinds];
    return false;
  }
  if (guest.size() != native.size()) {
    ++c->different, ++c->first_bad[kCallKinds];
    return false;
  }
  ++c->same;
  return true;
}

}  // namespace quest_sr3
