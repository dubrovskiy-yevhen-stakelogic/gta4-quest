// Our additions around CXVS2 (cxvs.h, verbatim). Header-only, no Vulkan: used by graphics_system.cpp and by the host
// tests (quest/cxvs/tests).
//
//  * AddNoContraction: CXVS2-NC. CXVS2's node 2 puts 8 float additions per VS into one straight-line region with the
//    multiplications that feed them; in the stock module a control-flow merge (the guest-PC dispatcher) separates
//    them, so a driver that contracts mul + add into an FMA inside a block could give other bits there
//    (quest/cxvs/tests/cxvs_fma.py reproduces the pair list). The NC form adds OpDecorate NoContraction to exactly
//    those 8 additions (24 words), which no stock path could contract either. Input and output are pinned by SHA-256,
//    like CXVS2's two stages. It is NOT CXVS2's bytes: another module hash, measured separately.
//  * NegPositionTail: the oracle's negative control. The entry point becomes a wrapper that calls the original
//    function and then scales gl_Position.xy by 1 + 2^-6 (the light volume moves by up to ~11 px at the eye's edge).
//    A comparison that cannot see this is blind to the vertex stage.
#pragma once
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

// cxvs.h (glue/rexglue-sdk-main/src/graphics/gta4_native, not on the quest include path) must be included before
// this header: namespaces cxvs / cxvs2 (Plan, Match, plans, IsBounded).

namespace cxvs_q3 {

struct NcPlan {
  uint32_t slot;
  uint32_t adds[8];   // result ids of the OpFAdd of node 2 (ascending)
  uint32_t post[8];   // SHA-256 of the NC module
};
// The ids: quest/cxvs/tests/cxvs_fma.py over stock final / node 2 ("newly adjacent in rewritten").
static constexpr NcPlan nc_plans[] = {
    {2, {2326, 2551, 3475, 3622, 3839, 3986, 4232, 4379},
     {0x09d7c825u, 0xa0c5eaa7u, 0x7bbdef27u, 0xc7ece146u, 0xf0201a6cu, 0xcc942a4fu, 0xe4bee38cu, 0xb3ba1537u}},
    {5, {2336, 2561, 3486, 3633, 3850, 3997, 4243, 4390},
     {0x33ad9428u, 0xb3d2cc5du, 0xeee41e19u, 0xcd0baa15u, 0xdac0090bu, 0x4d7804bfu, 0xdfa57ac9u, 0xd35bd9c5u}},
    {6, {2430, 2654, 3621, 3767, 3984, 4130, 4376, 4522},
     {0xe5599587u, 0x288f1bbcu, 0x24c5d9c1u, 0x6cd74123u, 0x7943a227u, 0x89ac7ae0u, 0x6c0d22a6u, 0x5d6c240du}},
};
inline const NcPlan* FindNc(uint32_t slot) {
  for (const auto& p : nc_plans) if (p.slot == slot) return &p;
  return nullptr;
}
inline const cxvs2::Plan* FindNode2(uint32_t slot) {
  for (const auto& p : cxvs2::plans) if (p.slot == slot) return &p;
  return nullptr;
}

// The NC module's words without the pin (the host tool prints their SHA-256; AddNoContraction checks it).
// `node2` must be exactly CXVS2's node 2 of this key. False: `out` untouched.
inline bool BuildNoContraction(const cxvs::Plan& p, const std::vector<uint32_t>& node2, std::vector<uint32_t>& out) {
  const NcPlan* nc = FindNc(p.slot);
  const cxvs2::Plan* n2 = FindNode2(p.slot);
  if (!nc || !n2 || &node2 == &out || node2.size() != n2->size || !cxvs::Match(node2, n2->post)) return false;
  uint32_t found = 0;
  size_t first_type = 0;
  for (size_t i = 5; i < node2.size();) {
    const uint32_t* q = &node2[i];
    const uint32_t n = q[0] >> 16, o = q[0] & 65535u;
    if (!n || n > node2.size() - i) return false;
    if (!first_type && o >= 19 && o <= 39) first_type = i;  // OpTypeVoid .. OpTypeForwardPointer
    for (uint32_t k = 0; k < 8; ++k) {
      if (o == 71 && n >= 3 && q[1] == nc->adds[k] && q[2] == 42) return false;  // already NoContraction
      if (o == 129 && n == 5 && q[2] == nc->adds[k]) {  // OpFAdd
        if (found & (1u << k)) return false;
        found |= 1u << k;
      }
    }
    i += n;
  }
  if (found != 255u || !first_type) return false;
  for (uint32_t k = 1; k < 8; ++k) if (nc->adds[k] <= nc->adds[k - 1]) return false;
  std::vector<uint32_t> temp;
  temp.reserve(node2.size() + 24);
  temp.insert(temp.end(), node2.begin(), node2.begin() + first_type);
  for (uint32_t k = 0; k < 8; ++k) {
    temp.push_back((3u << 16) | 71u);  // OpDecorate
    temp.push_back(nc->adds[k]);
    temp.push_back(42u);               // NoContraction
  }
  temp.insert(temp.end(), node2.begin() + first_type, node2.end());
  out.swap(temp);
  return true;
}

// node 2 -> CXVS2-NC, pinned. False: `words` untouched.
inline bool AddNoContraction(const cxvs::Plan& p, std::vector<uint32_t>& words) {
  const NcPlan* nc = FindNc(p.slot);
  std::vector<uint32_t> out;
  if (!nc || !BuildNoContraction(p, words, out) || out.size() != words.size() + 24 || !cxvs::Match(out, nc->post) ||
      !cxvs2::IsBounded(p, out))
    return false;
  words.swap(out);
  return true;
}

// Negative control (see the header comment). Works on the stock final module and on node 2 / NC: one entry point
// with a void function, gl_Position a stand-alone Output variable of a 4-component 32-bit float vector.
// False: `words` untouched.
inline bool NegPositionTail(std::vector<uint32_t>& words) {
  if (words.size() < 6 || words[0] != 0x07230203u) return false;
  uint32_t entry_at = 0, entries = 0, entry_fn = 0, position = 0, positions = 0;
  uint32_t position_ptr_type = 0, v4 = 0, f32 = 0, void_type = 0, fn_type = 0;
  size_t first_function = 0;
  // Pass 1: the entry point, the Position variable, the first function.
  for (size_t i = 5; i < words.size();) {
    const uint32_t* q = &words[i];
    const uint32_t n = q[0] >> 16, o = q[0] & 65535u;
    if (!n || n > words.size() - i) return false;
    if (o == 15) {  // OpEntryPoint
      if (n < 4 || q[1] != 0) return false;  // Vertex
      entry_at = uint32_t(i);
      entry_fn = q[2];
      ++entries;
    }
    if (o == 71 && n == 4 && q[2] == 11 && q[3] == 0) {  // OpDecorate %x BuiltIn Position
      position = q[1];
      ++positions;
    }
    if (o == 54 && !first_function) first_function = i;
    i += n;
  }
  if (entries != 1 || positions != 1 || !first_function) return false;
  // Pass 2: types.
  uint32_t pointee = 0, component = 0;
  for (size_t i = 5; i < first_function;) {
    const uint32_t* q = &words[i];
    const uint32_t n = q[0] >> 16, o = q[0] & 65535u;
    if (o == 59 && n >= 4 && q[2] == position) {  // OpVariable
      if (q[3] != 3) return false;                // Output
      position_ptr_type = q[1];
    }
    i += n;
  }
  if (!position_ptr_type) return false;
  for (size_t i = 5; i < first_function;) {
    const uint32_t* q = &words[i];
    const uint32_t n = q[0] >> 16, o = q[0] & 65535u;
    if (o == 32 && n == 4 && q[1] == position_ptr_type) {  // OpTypePointer
      if (q[2] != 3) return false;
      pointee = q[3];
    }
    i += n;
  }
  for (size_t i = 5; i < first_function && pointee;) {
    const uint32_t* q = &words[i];
    const uint32_t n = q[0] >> 16, o = q[0] & 65535u;
    if (o == 23 && n == 4 && q[1] == pointee) {  // OpTypeVector
      if (q[3] != 4) return false;
      v4 = pointee;
      component = q[2];
    }
    i += n;
  }
  for (size_t i = 5; i < first_function && component;) {
    const uint32_t* q = &words[i];
    const uint32_t n = q[0] >> 16, o = q[0] & 65535u;
    if (o == 22 && n >= 3 && q[1] == component && q[2] == 32) f32 = component;  // OpTypeFloat 32
    i += n;
  }
  if (!v4 || !f32) return false;
  // The entry function: void, no parameters.
  size_t functions_end = 0;
  for (size_t i = first_function; i < words.size();) {
    const uint32_t* q = &words[i];
    const uint32_t n = q[0] >> 16, o = q[0] & 65535u;
    if (!n || n > words.size() - i) return false;
    if (o == 54 && n == 5 && q[2] == entry_fn) {
      void_type = q[1];
      fn_type = q[4];
      if (i + n < words.size() && (words[i + n] & 65535u) == 55) return false;  // OpFunctionParameter
    }
    i += n;
    functions_end = i;
  }
  if (!void_type || !fn_type || functions_end != words.size()) return false;
  for (size_t i = 5; i < first_function;) {
    const uint32_t* q = &words[i];
    const uint32_t n = q[0] >> 16, o = q[0] & 65535u;
    if (o == 19 && q[1] == void_type) void_type |= 0x80000000u;                    // OpTypeVoid
    if (o == 33 && n == 3 && q[1] == fn_type && q[2] == (void_type & 0x7FFFFFFFu))  // OpTypeFunction %void
      fn_type |= 0x80000000u;
    i += n;
  }
  if (!(void_type >> 31) || !(fn_type >> 31)) return false;
  void_type &= 0x7FFFFFFFu;
  fn_type &= 0x7FFFFFFFu;
  uint32_t bound = words[3];
  if (bound > 0x3FFF00u) return false;
  const uint32_t k_scale = bound++, k_one = bound++, k_vec = bound++, wrapper = bound++, label = bound++,
                 call = bound++, loaded = bound++, scaled = bound++;
  std::vector<uint32_t> out;
  out.reserve(words.size() + 48);
  out.insert(out.end(), words.begin(), words.begin() + first_function);
  const auto inst = [&out](uint32_t op, std::initializer_list<uint32_t> operands) {
    out.push_back((uint32_t(operands.size() + 1) << 16) | op);
    out.insert(out.end(), operands);
  };
  inst(43, {f32, k_scale, 0x3F820000u});               // OpConstant 1 + 2^-6
  inst(43, {f32, k_one, 0x3F800000u});                 // OpConstant 1
  inst(44, {v4, k_vec, k_scale, k_scale, k_one, k_one});  // OpConstantComposite
  out.insert(out.end(), words.begin() + first_function, words.end());
  inst(54, {void_type, wrapper, 0u, fn_type});          // OpFunction
  inst(248, {label});                                  // OpLabel
  inst(57, {void_type, call, entry_fn});               // OpFunctionCall
  inst(61, {v4, loaded, position});                    // OpLoad
  inst(133, {v4, scaled, loaded, k_vec});              // OpFMul
  inst(62, {position, scaled});                        // OpStore
  inst(253, {});                                       // OpReturn
  inst(56, {});                                        // OpFunctionEnd
  out[3] = bound;
  out[entry_at + 2] = wrapper;
  words.swap(out);
  return true;
}

}  // namespace cxvs_q3
