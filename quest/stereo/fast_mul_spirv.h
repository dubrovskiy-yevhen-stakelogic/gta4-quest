// Drop the Xenos "zero times anything" multiply emulation from the title's translated
// shaders (setprop debug.gta4.fast_mul, read at device creation; default off: no
// measurable GPU gain, see notes).
//
// XenosRecomp wraps every mul / mad / dp of every translated shader in
//   xenosMul(a, b) = select((asuint(a) & 0x7F800000) == 0 | (asuint(b) & 0x7F800000) == 0,
//                           0, asuint(a * b))
// (Shader Model 3: a zero or denormal operand gives +0 even against inf/NaN).
// In SPIR-V that is, per component, two ANDs, two compares, int selects, an
// OR and a final select around one FMul, and the select also keeps the
// driver from fusing mul + add into an FMA. The final
//   OpSelect %uintN %cond %zero (OpBitcast (OpFMul a b))
// becomes OpCopyObject of the product; the dead checks are removed by the
// driver's compiler. The result differs only where an operand is +-0 or
// denormal AND the other is inf or NaN (finite * 0 is 0 either way), and in
// the sign of zero products.
#pragma once

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace quest_stereo {

// Returns the number of selects replaced (0: `words` unchanged).
inline uint32_t RemoveXenosMulGuards(std::vector<uint32_t>& words) {
  constexpr uint32_t kOpTypeInt = 21, kOpTypeFloat = 22, kOpConstant = 43,
                     kOpConstantComposite = 44, kOpConstantNull = 46, kOpCopyObject = 83,
                     kOpBitcast = 124, kOpFMul = 133, kOpSelect = 169;
  if (words.size() < 5 || words[0] != 0x07230203u) return 0;
  std::unordered_set<uint32_t> scalar_types, zero;
  std::unordered_map<uint32_t, uint32_t> bitcast_of;  // result -> operand
  std::unordered_set<uint32_t> fmul;
  std::vector<size_t> selects;
  for (size_t i = 5; i < words.size();) {
    const uint32_t op = words[i] & 0xFFFFu, count = words[i] >> 16;
    if (count == 0 || i + count > words.size()) return 0;
    const uint32_t* w = &words[i];
    switch (op) {
      case kOpTypeInt:
      case kOpTypeFloat:
        if (count >= 3) scalar_types.insert(w[1]);
        break;
      case kOpConstant:
        if (count == 4 && scalar_types.count(w[1]) && w[3] == 0) zero.insert(w[2]);
        break;
      case kOpConstantNull:
        if (count == 3) zero.insert(w[2]);
        break;
      case kOpConstantComposite: {
        bool all = count > 3;
        for (uint32_t k = 3; k < count && all; ++k) all = zero.count(w[k]) != 0;
        if (all) zero.insert(w[2]);
        break;
      }
      case kOpBitcast:
        if (count == 4) bitcast_of[w[2]] = w[3];
        break;
      case kOpFMul:
        if (count == 5) fmul.insert(w[2]);
        break;
      case kOpSelect:
        if (count == 6) selects.push_back(i);
        break;
      default:
        break;
    }
    i += count;
  }
  std::vector<size_t> hits;
  for (size_t i : selects) {
    const uint32_t* w = &words[i];
    if (!zero.count(w[4])) continue;
    const auto product = bitcast_of.find(w[5]);
    if (product == bitcast_of.end() || !fmul.count(product->second)) continue;
    hits.push_back(i);
  }
  if (hits.empty()) return 0;
  std::vector<uint32_t> out;
  out.reserve(words.size());
  out.insert(out.end(), words.begin(), words.begin() + 5);
  size_t next_hit = 0;
  for (size_t i = 5; i < words.size();) {
    const uint32_t count = words[i] >> 16;
    if (next_hit < hits.size() && hits[next_hit] == i) {
      out.push_back((4u << 16) | kOpCopyObject);
      out.push_back(words[i + 1]);  // result type (the select's = the bitcast's)
      out.push_back(words[i + 2]);  // result id
      out.push_back(words[i + 5]);  // the product bits
      ++next_hit;
    } else {
      out.insert(out.end(), words.begin() + i, words.begin() + i + count);
    }
    i += count;
  }
  words.swap(out);
  return uint32_t(hits.size());
}

}  // namespace quest_stereo
