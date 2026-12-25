#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <unordered_map>

namespace rex::graphics::gta4_native {

// Upper bound, in bytes, of the guest constant bank a recompiled shader reads.
// XenosRecomp addresses constants as RawBufferLoad(push.<Bank>ShaderConstants
// + offset), with array offsets of the form (C + min(i, T - 1)) * 16. A small
// interval pass over the SPIR-V bounds every such offset; any use of the bank
// address it cannot bound makes that bank kUnbounded. Callers must upload the
// whole bank in that case.
struct SpirvConstantRange {
  static constexpr uint32_t kUnbounded = std::numeric_limits<uint32_t>::max();
  // Indexed by push-constant member: 0 vertex bank, 1 pixel bank, 2 shared.
  std::array<uint32_t, 3> bytes{0, 0, 0};
  // Per bank, the 64-byte groups (bit g = bytes [64 g, 64 g + 64); offsets past 4
  // KiB fold into bit 63) any load through the bank address can touch. A load at
  // a constant offset sets its one group. A load whose offset is not one constant
  // sets every group from the offset's lower bound to its upper bound + 15, and
  // those groups also go to dynamic_groups. The lower bound is signed:
  // XenosRecomp's a0 indexing C + SMin(i, T - 1) with i from FClamp(-256, 255)
  // can go below C, so such a load covers groups from 0. A bank that `bytes`
  // calls kUnbounded gets every bit in both masks.
  // Superset of the real reads (each mask only ever gains bits): the R7 run key
  // can only lose a run through it, never join draws whose bytes read differ.
  // `bytes` is computed exactly as before; the masks never feed it.
  std::array<uint64_t, 3> read_groups{0, 0, 0};
  std::array<uint64_t, 3> dynamic_groups{0, 0, 0};
  // R7 v2 A-full census V3 (the member record is a register-granular copy): the same
  // reads per 16-byte register, 256 bits per bank (bit r = bytes [16 r, 16 r + 16);
  // offsets past 4 KiB fold into register 255). Same bounds as read_groups (a register
  // mask expanded to groups equals read_groups).
  std::array<std::array<uint64_t, 4>, 3> read_regs{};
  // A non-constant offset whose lower bound may be negative (bank 0/1 of the final module:
  // the UBO rewrite's run-time clamp, native_spirv_ubo_constants.h ULessThan/Select, turns
  // such an index, huge when unsigned, into the block's LAST register; the stage's mask
  // owner, nd_masks.inc NdShaderMasksOf, adds that register's group).
  std::array<bool, 3> dynamic_negative{false, false, false};
  // Loads through a bank address (physical-storage-buffer loads). On a module
  // after the UBO rewrite these are the BDA leftovers.
  std::array<uint32_t, 3> loads{0, 0, 0};
  // Built-ins the module decorates (OpDecorate BuiltIn).
  static constexpr uint8_t kBuiltinVertexIndex = 1, kBuiltinInstanceIndex = 2,
                           kBuiltinPrimitiveId = 4;
  uint8_t builtins = 0;
};

inline SpirvConstantRange AnalyzeSpirvConstantRange(const uint32_t* words, size_t count) {
  SpirvConstantRange result;
  constexpr uint64_t kInf = std::numeric_limits<uint64_t>::max();
  auto add = [](uint64_t a, uint64_t b) { return (a == kInf || b == kInf || a > kInf - b) ? kInf : a + b; };
  auto mul = [](uint64_t a, uint64_t b) {
    if (a == kInf || b == kInf) return kInf;
    if (a && b > kInf / a) return kInf;
    return a * b;
  };
  auto fail_all = [&] {
    result.bytes = {SpirvConstantRange::kUnbounded, SpirvConstantRange::kUnbounded,
                    SpirvConstantRange::kUnbounded};
    result.read_groups = result.dynamic_groups = {~0ull, ~0ull, ~0ull};
    for (auto& regs : result.read_regs) regs = {~0ull, ~0ull, ~0ull, ~0ull};
  };
  if (!words || count < 5 || words[0] != 0x07230203u) {
    fail_all();
    return result;
  }
  constexpr uint16_t kOpExtInstImport = 11, kOpExtInst = 12, kOpTypeInt = 21, kOpConstant = 43,
                     kOpVariable = 59, kOpLoad = 61, kOpAccessChain = 65, kOpInBoundsAccessChain = 66,
                     kOpUConvert = 113, kOpSConvert = 114, kOpBitcast = 124, kOpIAdd = 128,
                     kOpIMul = 132, kOpShiftLeftLogical = 196, kOpBitwiseAnd = 199, kOpSelect = 169,
                     kOpPhi = 245, kOpConvertUToPtr = 120, kOpName = 5, kOpDecorate = 71,
                     kOpMemberDecorate = 72, kOpMemberName = 6, kOpEntryPoint = 15;
  constexpr uint32_t kStoragePushConstant = 9;
  constexpr uint32_t kGlslUMin = 38, kGlslSMin = 39, kGlslUClamp = 44, kGlslSClamp = 45;

  std::unordered_map<uint32_t, uint64_t> bound;        // integer value -> upper bound
  // Integer value -> signed lower bound (absent: unknown, kNegInf). Only the
  // group masks read it.
  constexpr int64_t kNegInf = std::numeric_limits<int64_t>::min();
  constexpr int64_t kLowLimit = int64_t(1) << 62;  // past +-2^62: unknown
  std::unordered_map<uint32_t, int64_t> lower;
  std::unordered_map<uint32_t, uint32_t> int_types;    // type id -> width
  std::unordered_map<uint32_t, uint32_t> member_ptrs;  // access chain -> bank member
  struct Address {
    uint32_t member;
    uint64_t offset;
    int64_t low = 0;  // Lower bound of the offset (kNegInf: unknown)
  };
  std::unordered_map<uint32_t, Address> addresses;     // bank address (integer or pointer)
  uint32_t push_variable = 0;
  uint32_t glsl_set = 0;
  auto value_bound = [&](uint32_t id) {
    const auto it = bound.find(id);
    return it == bound.end() ? kInf : it->second;
  };
  auto value_lower = [&](uint32_t id) {
    const auto it = lower.find(id);
    return it == lower.end() ? kNegInf : it->second;
  };
  // Signed lower-bound arithmetic (kNegInf absorbs; operands stay inside +-2^62).
  auto low_add = [&](int64_t a, int64_t b) {
    if (a == kNegInf || b == kNegInf) return kNegInf;
    const int64_t sum = a + b;
    return sum > -kLowLimit && sum < kLowLimit ? sum : kNegInf;
  };
  auto low_mul = [&](int64_t a, int64_t b) {
    if (a < 0 || b < 0) return kNegInf;  // a factor that may be negative: no bound kept
    if (a && b > kLowLimit / a) return kNegInf;
    return a * b;
  };
  auto escape = [&](uint32_t member) {
    result.bytes[member] = SpirvConstantRange::kUnbounded;
    result.read_groups[member] = result.dynamic_groups[member] = ~0ull;
    result.read_regs[member] = {~0ull, ~0ull, ~0ull, ~0ull};
  };
  auto reg_range = [&](uint32_t member, uint64_t first, uint64_t last) {  // folded at 255
    first = std::min<uint64_t>(first, 255);
    last = std::min<uint64_t>(last, 255);
    for (uint64_t r = first; r <= last; ++r) result.read_regs[member][r >> 6] |= uint64_t(1) << (r & 63);
  };
  auto group_range = [](uint64_t first, uint64_t last) {  // bits first..last, folded into 0..63
    first = std::min<uint64_t>(first, 63);
    last = std::min<uint64_t>(last, 63);
    const uint64_t high = last == 63 ? ~0ull : (uint64_t(2) << last) - 1;
    return high & ~((uint64_t(1) << first) - 1);
  };
  auto note_access = [&](const Address& address) {
    ++result.loads[address.member];
    if (result.bytes[address.member] == SpirvConstantRange::kUnbounded) return;
    if (address.offset != kInf) {
      // Bytes [max(low, 0), offset + 16) are every byte the load can read.
      const uint64_t low = address.low < 0 ? 0 : uint64_t(address.low);
      const uint64_t groups =
          group_range(std::min(low, address.offset) / 64, add(address.offset, 15) / 64);
      result.read_groups[address.member] |= groups;
      reg_range(address.member, std::min(low, address.offset) / 16, add(address.offset, 15) / 16);
      if (address.low < 0 || uint64_t(address.low) != address.offset)
        result.dynamic_groups[address.member] |= groups;
      if (address.low < 0) result.dynamic_negative[address.member] = true;
    }
    const uint64_t end = add(address.offset, 16);
    if (end >= SpirvConstantRange::kUnbounded) escape(address.member);
    else if (end > result.bytes[address.member]) result.bytes[address.member] = uint32_t(end);
  };

  for (size_t i = 5; i < count;) {
    const uint32_t word_count = words[i] >> 16;
    const uint16_t opcode = uint16_t(words[i] & 0xFFFF);
    if (!word_count || i + word_count > count) {
      fail_all();
      return result;
    }
    const uint32_t* op = words + i;
    switch (opcode) {
      case kOpExtInstImport:
        // "GLSL.std.450"
        if (word_count >= 3 && op[2] == 0x4C534C47u) glsl_set = op[1];
        break;
      case kOpTypeInt:
        int_types[op[1]] = op[2];
        break;
      case kOpConstant:
        if (int_types.count(op[1])) {
          uint64_t value = op[3];
          if (int_types[op[1]] == 64 && word_count >= 5) value |= uint64_t(op[4]) << 32;
          bound[op[2]] = value;
          // The signed reading is never above the unsigned one: a safe lower bound.
          const int64_t as_signed =
              int_types[op[1]] == 64 ? int64_t(value) : int64_t(int32_t(uint32_t(value)));
          lower[op[2]] = as_signed > -kLowLimit && as_signed < kLowLimit ? as_signed : kNegInf;
        }
        break;
      case kOpVariable:
        if (word_count >= 4 && op[3] == kStoragePushConstant) push_variable = op[2];
        break;
      case kOpAccessChain:
      case kOpInBoundsAccessChain:
        if (word_count >= 5 && op[3] == push_variable && push_variable) {
          const uint64_t member = value_bound(op[4]);
          if (member < 3 && word_count == 5) member_ptrs[op[2]] = uint32_t(member);
        }
        break;
      case kOpLoad:
        if (word_count >= 4) {
          if (const auto it = member_ptrs.find(op[3]); it != member_ptrs.end()) {
            addresses[op[2]] = {it->second, 0, 0};
          } else if (const auto at = addresses.find(op[3]); at != addresses.end()) {
            note_access(at->second);
          }
        }
        break;
      case kOpIAdd: {
        const auto a = addresses.find(op[3]);
        const auto b = addresses.find(op[4]);
        if (a != addresses.end() && b != addresses.end()) {
          escape(a->second.member);
          escape(b->second.member);
        } else if (a != addresses.end()) {
          addresses[op[2]] = {a->second.member, add(a->second.offset, value_bound(op[4])),
                              low_add(a->second.low, value_lower(op[4]))};
        } else if (b != addresses.end()) {
          addresses[op[2]] = {b->second.member, add(b->second.offset, value_bound(op[3])),
                              low_add(b->second.low, value_lower(op[3]))};
        } else {
          bound[op[2]] = add(value_bound(op[3]), value_bound(op[4]));
          lower[op[2]] = low_add(value_lower(op[3]), value_lower(op[4]));
        }
        break;
      }
      case kOpIMul:
        bound[op[2]] = mul(value_bound(op[3]), value_bound(op[4]));
        lower[op[2]] = low_mul(value_lower(op[3]), value_lower(op[4]));
        break;
      case kOpShiftLeftLogical: {
        const uint64_t shift = value_bound(op[4]);
        bound[op[2]] = shift < 32 ? mul(value_bound(op[3]), uint64_t(1) << shift) : kInf;
        const int64_t low_shift = value_lower(op[4]);
        lower[op[2]] = low_shift >= 0 && low_shift < 32
                           ? low_mul(value_lower(op[3]), int64_t(1) << low_shift)
                           : kNegInf;
        break;
      }
      case kOpBitwiseAnd:
        bound[op[2]] = std::min(value_bound(op[3]), value_bound(op[4]));
        // An operand with the sign bit clear clears it in the result.
        lower[op[2]] = value_lower(op[3]) >= 0 || value_lower(op[4]) >= 0 ? 0 : kNegInf;
        break;
      case kOpSelect:
        bound[op[2]] = std::max(value_bound(op[4]), value_bound(op[5]));
        lower[op[2]] = std::min(value_lower(op[4]), value_lower(op[5]));
        if (addresses.count(op[4]) || addresses.count(op[5])) {
          if (addresses.count(op[4])) escape(addresses[op[4]].member);
          if (addresses.count(op[5])) escape(addresses[op[5]].member);
        }
        break;
      case kOpUConvert:
      case kOpSConvert:
      case kOpBitcast:
      case kOpConvertUToPtr:
        if (const auto at = addresses.find(op[3]); at != addresses.end()) {
          addresses[op[2]] = at->second;
        } else {
          bound[op[2]] = value_bound(op[3]);
          // UConvert zero-extends (a negative source turns large: >= 0);
          // SConvert and a same-width Bitcast keep the signed value.
          const int64_t low = value_lower(op[3]);
          lower[op[2]] = opcode == kOpUConvert ? (low >= 0 ? low : 0) : low;
        }
        break;
      case kOpExtInst:
        if (word_count >= 7 && op[3] == glsl_set) {
          const uint32_t instruction = op[4];
          if (instruction == kGlslUMin || instruction == kGlslSMin) {
            bound[op[2]] = std::min(value_bound(op[5]), value_bound(op[6]));
            const int64_t a = value_lower(op[5]), b = value_lower(op[6]);
            // UMin of two non-negative values is the smaller; otherwise unknown.
            lower[op[2]] = instruction == kGlslSMin ? std::min(a, b)
                           : (a >= 0 && b >= 0)     ? std::min(a, b)
                                                    : kNegInf;
          } else if ((instruction == kGlslUClamp || instruction == kGlslSClamp) && word_count >= 8) {
            bound[op[2]] = value_bound(op[7]);
            // min(max(x, lo), hi) >= min(max(low x, low lo), low hi).
            const int64_t x = value_lower(op[5]), lo = value_lower(op[6]), hi = value_lower(op[7]);
            const bool known = instruction == kGlslSClamp || (x >= 0 && lo >= 0 && hi >= 0);
            lower[op[2]] = known ? std::min(std::max(x, lo), hi) : kNegInf;
          }
        }
        for (uint32_t w = 5; w < word_count; ++w)
          if (const auto at = addresses.find(op[w]); at != addresses.end()) escape(at->second.member);
        break;
      case kOpPhi: {
        uint64_t highest = 0;
        int64_t lowest = std::numeric_limits<int64_t>::max();
        for (uint32_t w = 3; w + 1 < word_count; w += 2) {
          if (addresses.count(op[w])) escape(addresses[op[w]].member);
          highest = std::max(highest, value_bound(op[w]));
          lowest = std::min(lowest, value_lower(op[w]));
        }
        bound[op[2]] = highest;
        lower[op[2]] = word_count > 3 ? lowest : kNegInf;
        break;
      }
      case kOpDecorate:
        // OpDecorate <id> BuiltIn(11) VertexIndex(42) / InstanceIndex(43) / PrimitiveId(7).
        if (word_count >= 4 && op[2] == 11) {
          if (op[3] == 42) result.builtins |= SpirvConstantRange::kBuiltinVertexIndex;
          if (op[3] == 43) result.builtins |= SpirvConstantRange::kBuiltinInstanceIndex;
          if (op[3] == 7) result.builtins |= SpirvConstantRange::kBuiltinPrimitiveId;
        }
        break;
      case kOpName:
      case kOpMemberName:
      case kOpMemberDecorate:
      case kOpEntryPoint:
        break;
      default:
        // Any other instruction consuming a bank address (store, call, compare,
        // access chain into a pointer, ...) makes that bank unbounded.
        for (uint32_t w = 1; w < word_count; ++w)
          if (const auto at = addresses.find(op[w]); at != addresses.end()) escape(at->second.member);
        break;
    }
    i += word_count;
  }
  return result;
}

}  // namespace rex::graphics::gta4_native
