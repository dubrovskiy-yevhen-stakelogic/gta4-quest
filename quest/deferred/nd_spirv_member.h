// R7 v2 A-full, step S6: the member record SPIR-V rewrite, part 1 -- the module prover, the family
// plan (record list L, slot map, locations) and the vertex shader rewrite. The pixel shader
// rewrite and NonUniform are in nd_spirv_member_ps.h. Host test:
// quest/deferred/tests/nd_af_spirv_tests.cpp (run_af_spirv_tests.sh). Nothing here is wired into
// graphics_system.cpp yet (S9).
//
// INPUT. The final module of a stage as the device would create it: after
// apply_ubo_constants (native_spirv_ubo_constants.h / native_spirv_ubo_shared.h), the stereo
// patch (quest_stereo::PatchGuestShader) and C1a (nd_spirv_clean.h). Banks are uniform blocks
// in set 2: binding 0 `struct { vec4 c[256]; }` (vertex), binding 1 `struct { vec4 c[224]; }`
// (pixel), binding 2 `struct { uvec4 s[80]; }` (shared, NativeSharedConstants). A register
// read is OpAccessChain(block, %uint_0, index) followed by whole-register OpLoads; the index
// is a constant expression (ShiftRightLogical(offset, 4)) or, for relative addressing, the
// rewriter's run-time clamp Select(ULessThan(i, n), i, n - 1).
//
// THE RECORD. A family (VS, PS pair) has the register list
//   L = L_vs ++ L_ps ++ L_sh,   L_vs = vertex c0..c11 (slot r = r),
//   L_ps = the pixel registers the PS reads with a constant index inside V_ps (V_ps = all
//          PS read groups when there are at most 2, else none),
//   L_sh = the shared registers the PS reads that touch [0x000, 0x208) (texture / sampler
//          descriptor indices) or [0x2F0, 0x358) (LOD bias), copied whole,
// R = |L| registers per member, slot i of window slot q at nd[1 + q * R + i]. The window is
// binding 0 of the nd layout's set 2 (65536 bytes, vertex | fragment):
//   [0, 4096) the head's vertex bank, [4096, 4112) header uvec4 {nwin - 1, 0, 0, 0},
//   [4112 + q * R * 16, ...) record q.
//
// VS REWRITE ( "nd-VS"):
//   * the vertex block type gets member 1 `vec4 nd[3840]` (Offset 4096, ArrayStride 16);
//   * Input `uint nd_id` (Location L_id, the block's member-number stream) and BuiltIn
//     InstanceIndex (uint) join the entry point interface (SPIR-V 1.0 modules: Input/Output
//     must be listed); with a PS record, Output `flat uint nd_k` (Location L_k);
//   * at the top of every function that reads c0..c11 (after its OpVariables):
//       d = nd_id + InstanceIndex - 65536;   hx = bits(nd[0].x)   (= nwin - 1)
//       k = d < hx ? d: hx                   (unsigned min: also catches wrap-around)
//       base = k * R + 1
//     and in the entry function `nd_k = k`;
//   * every chain (block, 0, r), r < 12 constant, becomes (block, 1, base + r). Pointer type,
//     result id and the OpLoads stay as they were: the rewrite is a pure register
//     permutation, the loaded bits are the member's register bits.
// Registers outside L_vs (dynamic reads included, refused when they can reach c0..c11) still
// read member 0 (the head's bank): equal to the member's by the link rule.
// SH3 (NdAfPlanOptions::redirect_dynamic_m0): a dynamic vertex-bank read that can reach c0..c11
// (shadowzdir_vs0's cascade matrix c[208 + min(a0, 47)] with a0 from FClamp(-256, 255): the
// analyzer's lower bound is c0) is not refused but
// REDIRECTED: every OpLoad of such a chain (block, 0, x) becomes
//     t_c = OpLoad chain;  lt = x < 12;  xi = lt ? x: 0;  t_n = OpLoad (block, 1, base + xi)
//     result = lt ? t_n: t_c     (bvec4 select, both loads always executed: no branch)
// x is the final module's clamped index (< 256), so for x < 12 the member's own register (record
// slot x = c_x) is read, for x >= 12 the bank (the head's: equal by the link, whose read groups
// cover the whole dynamic range). Exact for every x; the stereo audit maps the record chain to
// c255 (no camera / c15 register), the original dynamic chain is untouched.
//
// VS-SLIM (NdAfFamily::vs_slim, cvar gta4_quest_nd_af_vs_slim, default 0; K1 device stats: member
// gta_default_vs4 155 ISA instructions vs stock 105). The same bytes are read through a layout
// that states the record structure instead of a flat register index:
//   * the vertex block gets member 1 `vec4 nd_hdr` (Offset 4096) and member 2
//     `vec4 nd_rec[cap][R]` (Offset 4112, ArrayStride R * 16, inner ArrayStride 16),
//     cap = NdAfWindowCapacity(R) (4112 + cap * R * 16 <= 65536); without a vertex block the
//     window struct is { vec4 nd_hdr } (member 0, Offset 4096);
//   * prologue: d = nd_id + InstanceIndex - 65536 (as before), hx = bits(nd_hdr.x),
//       k = UMin(d, UMin(hx, cap - 1))     (GLSL.std.450 UMin; Select form without the import)
//     -- UMin(hx, cap - 1) depends on the header only (draw-uniform: a driver hoists it out of the
//     per-vertex code), no k * R + 1 multiply-add and no per-chain IAdd remain;
//   * every chain (block, 0, r), r < 12, becomes (block, 2, k, slot(r)): one dynamic index, the
//     slot a constant member offset; SH3 redirects read (block, 2, k, xi).
// Byte address of (block, 2, k, s) = 4112 + 16 (k R + s) = 4096 + 16 (1 + k R + s): the old flat
// chain's address for the same k. k equals the old k = min(d, hx) whenever hx <= cap - 1, which
// the host guarantees (nd_af_runs_plan.h NdAfWorkerStep: nwin <= NdAfWindowCap(R) =
// NdAfWindowCapacity(R)); for a header the host never writes (hx >= cap) the old module could
// index past the last record and the slim one stays inside the declared array. NdAfProveVsSlim
// checks the rewritten module structurally (layout, k definition, one chain per old chain at the
// same instruction with the same register's slot); the host test runs both against the stock
// module on random inputs (bit-equal outputs).
//
// REFUSALS (the module stays stock, the family draws the old path): see NdAfRefuse. The stereo
// patch is not re-run; c12..c15 and push 64..176 are untouched.
#pragma once

#include <algorithm>
#include <bitset>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace rex::graphics::gta4_native {

// ---------------------------------------------------------------------------------------
// Constants of the layout.
constexpr uint32_t kNdAfWindowBytes = 65536;
constexpr uint32_t kNdAfWindowOffset = 4096;                   // member 1 of the vertex block
constexpr uint32_t kNdAfWindowRegisters = (kNdAfWindowBytes - kNdAfWindowOffset) / 16;  // 3840
constexpr uint32_t kNdAfVsRegisters = 12;                      // L_vs = c0..c11
constexpr uint32_t kNdAfMaxRegsDefault = 24;                   // gta4_quest_nd_af_maxregs
constexpr uint32_t kNdAfInstanceBias = 65536;                  // firstInstance = a - j0 + 65536
constexpr uint32_t kNdAfSet = 2;                               // uniform banks' descriptor set
constexpr uint32_t kNdAfBankRegisters[3] = {256, 224, 80};     // 0x1000, 0xE00, 0x500 bytes

// Max window slots for R registers per member (last slot: nd[nwin * R] <= nd[3839]).
constexpr uint32_t NdAfWindowCapacity(uint32_t registers) {
  return registers ? (kNdAfWindowRegisters - 1) / registers : 0;
}

// Shared registers in L_sh: the 16-byte registers touching the descriptor index arrays
// [0x000, 0x208) or the LOD biases [0x2F0, 0x358) of NativeSharedConstants.
constexpr bool NdAfSharedRecordRegister(uint32_t r) {
  const uint32_t lo = r * 16, hi = lo + 16;
  return (lo < 0x208) || (hi > 0x2F0 && lo < 0x358);
}

enum NdAfRefuse : uint32_t {
  kNdAfRefuseParse = 1u << 0,        // module the pass does not understand (header, entry point)
  kNdAfRefuseVidx = 1u << 1,         // VS reads VertexIndex / InstanceIndex / BaseInstance / ...
  kNdAfRefuseVsTexture = 1u << 2,    // VS declares images or samplers
  kNdAfRefusePrimId = 1u << 3,       // PS reads PrimitiveId (the merged draw renumbers them)
  kNdAfRefuseDynM0 = 1u << 4,        // a dynamic vertex-bank read can reach c0..c11
  kNdAfRefuseDynVps = 1u << 5,       // a dynamic pixel-bank read can reach V_ps
  kNdAfRefusePsb = 1u << 6,          // a PhysicalStorageBuffer load is left (Adreno VS link bug,
                                     // E5 lesson 6; and a bank read the pass cannot redirect)
  kNdAfRefuseChainForm = 1u << 7,    // a bank chain is not (block, 0, index) + whole OpLoads
  kNdAfRefuseMaskMismatch = 1u << 8, // a constant read outside the analyzer's read groups
  kNdAfRefuseIdLocation = 1u << 9,   // no free VS input location <= 15 for nd_id
  kNdAfRefuseKLocation = 1u << 10,   // no location <= 31 free in VS outputs and PS inputs
  kNdAfRefuseMaxRegs = 1u << 11,     // R > maxregs
  kNdAfRefuseStorageIndex = 1u << 12,// an L_sh-derived index reaches a storage image / texel
                                     // buffer / non-descriptor-array access
  kNdAfRefuseVsShared = 1u << 13,    // VS reads a shared register of the L_sh ranges
  kNdAfRefuseNoBlock = 1u << 14,     // VS without the vertex uniform block
  kNdAfRefuseBlockShared = 1u << 15, // the bank block type / pointer is used by another variable
  kNdAfRefuseStereo = 1u << 16,      // the stereo audit sees another decision (nd_spirv_audit.h)
  kNdAfRefuseVersion = 1u << 17,     // SPIR-V version the pass does not emit for
  kNdAfRefuseCount = 18,
};

inline const char* NdAfRefuseName(uint32_t bit_index) {
  static const char* const kNames[kNdAfRefuseCount] = {
      "parse",     "vidx",       "vstex",       "primid",        "dyn_m0",   "dyn_vps",
      "psb",       "chain_form", "mask_mismatch", "id_location", "k_location", "maxregs",
      "storage_index", "vs_shared", "no_block", "block_shared", "stereo",   "version"};
  return bit_index < kNdAfRefuseCount ? kNames[bit_index] : "?";
}

inline std::string NdAfRefuseString(uint32_t refuse) {
  std::string s;
  for (uint32_t b = 0; b < kNdAfRefuseCount; ++b) {
    if (!(refuse & (1u << b))) continue;
    if (!s.empty()) s += '+';
    s += NdAfRefuseName(b);
  }
  return s.empty() ? "ok" : s;
}

// ---------------------------------------------------------------------------------------
// A small SPIR-V reader shared by the VS and PS passes.
namespace nd_af_spv {

enum : uint16_t {
  kOpName = 5, kOpMemberName = 6, kOpString = 7, kOpLine = 8, kOpExtension = 10,
  kOpExtInstImport = 11, kOpExtInst = 12, kOpMemoryModel = 14, kOpEntryPoint = 15,
  kOpExecutionMode = 16, kOpCapability = 17, kOpTypeVoid = 19, kOpTypeBool = 20,
  kOpTypeInt = 21, kOpTypeFloat = 22, kOpTypeVector = 23, kOpTypeMatrix = 24, kOpTypeImage = 25,
  kOpTypeSampler = 26, kOpTypeSampledImage = 27, kOpTypeArray = 28, kOpTypeRuntimeArray = 29,
  kOpTypeStruct = 30, kOpTypePointer = 32, kOpTypeFunction = 33, kOpTypeForwardPointer = 39,
  kOpConstantTrue = 41, kOpConstantFalse = 42, kOpConstant = 43, kOpConstantComposite = 44,
  kOpConstantNull = 46, kOpSpecConstantTrue = 48, kOpSpecConstantFalse = 49,
  kOpSpecConstant = 50, kOpSpecConstantComposite = 51, kOpSpecConstantOp = 52, kOpFunction = 54,
  kOpFunctionParameter = 55, kOpFunctionEnd = 56, kOpFunctionCall = 57, kOpVariable = 59,
  kOpLoad = 61, kOpStore = 62, kOpAccessChain = 65, kOpInBoundsAccessChain = 66,
  kOpDecorate = 71, kOpMemberDecorate = 72, kOpVectorShuffle = 79, kOpCompositeConstruct = 80,
  kOpCompositeExtract = 81, kOpCompositeInsert = 82, kOpCopyObject = 83, kOpSampledImage = 86,
  kOpImageSampleImplicitLod = 87, kOpImageFetch = 95, kOpImageRead = 98, kOpImageWrite = 99,
  kOpImage = 100, kOpUConvert = 113, kOpSConvert = 114, kOpConvertUToPtr = 120,
  kOpBitcast = 124, kOpIAdd = 128, kOpISub = 130, kOpIMul = 132, kOpSelect = 169,
  kOpULessThan = 176, kOpShiftRightLogical = 194, kOpShiftLeftLogical = 196,
  kOpBitwiseOr = 197, kOpBitwiseAnd = 199, kOpPhi = 245, kOpLoopMerge = 246,
  kOpSelectionMerge = 247, kOpLabel = 248, kOpBranch = 249, kOpBranchConditional = 250,
  kOpSwitch = 251, kOpNoLine = 317, kOpModuleProcessed = 330, kOpExecutionModeId = 331,
  kOpDecorateId = 332, kOpDecorateString = 5632, kOpMemberDecorateString = 5633,
};
enum : uint32_t {
  kStorageUniformConstant = 0, kStorageInput = 1, kStorageUniform = 2, kStorageOutput = 3,
  kStorageFunction = 7, kStoragePushConstant = 9, kStoragePhysicalStorageBuffer = 5349,
  kDecorationBlock = 2, kDecorationArrayStride = 6, kDecorationBuiltIn = 11,
  kDecorationFlat = 14, kDecorationLocation = 30, kDecorationBinding = 33,
  kDecorationDescriptorSet = 34, kDecorationOffset = 35, kDecorationNonUniform = 5300,
  kBuiltInPosition = 0, kBuiltInPrimitiveId = 7, kBuiltInVertexIndex = 42,
  kBuiltInInstanceIndex = 43, kBuiltInBaseVertex = 4424, kBuiltInBaseInstance = 4425,
  kBuiltInDrawIndex = 4426, kBuiltInVertexId = 5, kBuiltInInstanceId = 6,
  kExecutionModelVertex = 0, kExecutionModelFragment = 4,
  kCapabilityShaderNonUniform = 5301, kCapabilitySampledImageArrayNonUniformIndexing = 5307,
};

// Where the result type / result id of an instruction are (0: none).
inline void ResultSlots(uint16_t op, uint32_t* type_word, uint32_t* result_word) {
  *type_word = 0;
  *result_word = 0;
  switch (op) {
    case 0: case 3: case 4: case kOpName: case kOpMemberName: case kOpLine: case kOpExtension:
    case kOpMemoryModel: case kOpEntryPoint: case kOpExecutionMode: case kOpCapability:
    case kOpTypeForwardPointer: case kOpStore: case 63: case 64: case kOpDecorate:
    case kOpMemberDecorate: case 74: case 75: case kOpFunctionEnd: case kOpLoopMerge:
    case kOpSelectionMerge: case kOpBranch: case kOpBranchConditional: case kOpSwitch:
    case 252: case 253: case 254: case 255: case kOpNoLine: case kOpModuleProcessed:
    case kOpExecutionModeId: case kOpDecorateId: case kOpDecorateString:
    case kOpMemberDecorateString: case 224: case 225: case kOpImageWrite: case 4416: case 5380:
      return;
    case kOpString: case kOpExtInstImport: case kOpLabel: case 73:
      *result_word = 1;
      return;
    default:
      if (op >= kOpTypeVoid && op <= 38) {
        *result_word = 1;
        return;
      }
      *type_word = 1;
      *result_word = 2;
      return;
  }
}

// Calls f(word index) for every word of `w` that is an id operand (not the result type or
// result id, not a literal). Ops outside the list: every word after the result is taken as
// an id (conservative for the users below: a literal that happens to equal an id can only
// refuse a module or over-taint, never miss a use).
template <typename F>
inline void ForEachIdOperand(const uint32_t* w, uint32_t count, F&& f) {
  const uint16_t op = uint16_t(w[0] & 0xFFFF);
  uint32_t type_word, result_word;
  ResultSlots(op, &type_word, &result_word);
  switch (op) {
    case kOpName: case kOpMemberName: case kOpString: case kOpLine: case kOpExtension:
    case kOpExtInstImport: case kOpMemoryModel: case kOpEntryPoint: case kOpExecutionMode:
    case kOpCapability: case kOpDecorate: case kOpMemberDecorate: case kOpDecorateString:
    case kOpMemberDecorateString: case kOpModuleProcessed: case kOpNoLine: case 3: case 4:
    case kOpConstant: case kOpSpecConstant: case kOpConstantTrue: case kOpConstantFalse:
    case kOpConstantNull: case kOpSpecConstantTrue: case kOpSpecConstantFalse:
    case kOpTypeInt: case kOpTypeFloat: case kOpTypeVoid: case kOpTypeBool: case kOpTypeSampler:
    case kOpLabel: case kOpFunctionEnd:
      return;
    case kOpTypeVector: case kOpTypeMatrix: case kOpTypeImage:
      if (count > 2) f(2u);
      return;
    case kOpTypePointer:
      if (count > 3) f(3u);
      return;
    case kOpFunction:
      if (count > 4) f(4u);
      return;
    case kOpVariable:
      if (count > 4) f(4u);
      return;
    case kOpLoad:
      if (count > 3) f(3u);
      return;
    case kOpStore:
      if (count > 2) {
        f(1u);
        f(2u);
      }
      return;
    case kOpVectorShuffle:
      if (count > 4) {
        f(3u);
        f(4u);
      }
      return;
    case kOpCompositeExtract:
      if (count > 3) f(3u);
      return;
    case kOpCompositeInsert:
      if (count > 4) {
        f(3u);
        f(4u);
      }
      return;
    case kOpExtInst:
      if (count > 3) f(3u);
      for (uint32_t i = 5; i < count; ++i) f(i);
      return;
    case kOpSpecConstantOp:
      for (uint32_t i = 4; i < count; ++i) f(i);
      return;
    case kOpSelectionMerge:
      if (count > 1) f(1u);
      return;
    case kOpLoopMerge:
      if (count > 2) {
        f(1u);
        f(2u);
      }
      return;
    case kOpBranchConditional:
      for (uint32_t i = 1; i < std::min<uint32_t>(count, 4); ++i) f(i);
      return;
    case kOpSwitch:
      if (count > 2) {
        f(1u);
        f(2u);
      }
      for (uint32_t i = 4; i < count; i += 2) f(i);  // 32-bit selectors: (literal, label)
      return;
    default:
      if (op >= kOpImageSampleImplicitLod && op <= kOpImageWrite) {
        // Image instructions: image, coordinate, [operand ...], then the image-operands mask
        // literal and its id operands. Mask position depends on the op; take every word
        // after the result and skip the first literal mask (the word after the fixed ids).
        const uint32_t first = result_word ? result_word + 1 : 1;
        uint32_t fixed = 2;  // image, coordinate
        if (op == 89 || op == 90 || op == 93 || op == 94 || op == 96 || op == 97) fixed = 3;  // Dref / component
        if (op == kOpImageWrite) fixed = 3;  // image, coordinate, texel
        for (uint32_t i = first; i < count; ++i) {
          if (i == first + fixed) continue;  // image operands mask (literal)
          f(i);
        }
        return;
      }
      for (uint32_t i = result_word ? result_word + 1 : 1; i < count; ++i) f(i);
      return;
  }
}

struct Inst {
  uint32_t pos;    // word index of the opcode word
  uint16_t op;
  uint16_t count;
};

// Parsed module: instruction list, definitions, types, constants, decorations.
struct Module {
  const std::vector<uint32_t>* words = nullptr;
  bool ok = false;
  uint32_t version = 0, bound = 0;
  std::vector<Inst> insts;
  std::unordered_map<uint32_t, uint32_t> def;  // result id -> instruction index
  std::unordered_map<uint32_t, uint64_t> constants;  // OpConstant (integer / float bits)
  std::unordered_map<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>> decorations;  // id -> (decoration, literal0)
  std::unordered_map<uint32_t, uint32_t> member_count;  // struct -> members
  uint32_t entry_inst = UINT32_MAX;  // OpEntryPoint
  uint32_t execution_model = UINT32_MAX;
  uint32_t entry_function = 0;
  uint32_t glsl_import = 0;

  const uint32_t* W(uint32_t inst) const { return words->data() + insts[inst].pos; }
  const uint32_t* Def(uint32_t id) const {
    const auto it = def.find(id);
    return it == def.end() ? nullptr : W(it->second);
  }
  uint16_t DefOp(uint32_t id) const {
    const uint32_t* w = Def(id);
    return w ? uint16_t(w[0] & 0xFFFF) : 0;
  }
  bool Decoration(uint32_t id, uint32_t decoration, uint32_t* literal = nullptr) const {
    const auto it = decorations.find(id);
    if (it == decorations.end()) return false;
    for (const auto& [d, l] : it->second) {
      if (d != decoration) continue;
      if (literal) *literal = l;
      return true;
    }
    return false;
  }
  // Type of an OpVariable's pointee, its storage class.
  bool VariableInfo(uint32_t variable, uint32_t* storage, uint32_t* pointee) const {
    const uint32_t* v = Def(variable);
    if (!v || (v[0] & 0xFFFF) != kOpVariable) return false;
    const uint32_t* p = Def(v[1]);
    if (!p || (p[0] & 0xFFFF) != kOpTypePointer) return false;
    *storage = p[2];
    *pointee = p[3];
    return true;
  }
};

inline Module Parse(const std::vector<uint32_t>& words) {
  Module m;
  m.words = &words;
  if (words.size() < 5 || words[0] != 0x07230203u) return m;
  m.version = words[1];
  m.bound = words[3];
  for (size_t i = 5; i < words.size();) {
    const uint32_t count = words[i] >> 16;
    const uint16_t op = uint16_t(words[i] & 0xFFFF);
    if (!count || i + count > words.size()) return m;
    const uint32_t* w = words.data() + i;
    const uint32_t index = uint32_t(m.insts.size());
    m.insts.push_back({uint32_t(i), op, uint16_t(count)});
    uint32_t type_word, result_word;
    ResultSlots(op, &type_word, &result_word);
    if (result_word && result_word < count) m.def[w[result_word]] = index;
    switch (op) {
      case kOpConstant:
        if (count >= 4) m.constants[w[2]] = count >= 5 ? (uint64_t(w[4]) << 32 | w[3]) : w[3];
        break;
      case kOpDecorate:
        if (count >= 3) m.decorations[w[1]].push_back({w[2], count >= 4 ? w[3] : 0});
        break;
      case kOpTypeStruct:
        m.member_count[w[1]] = count - 2;
        break;
      case kOpEntryPoint:
        if (m.entry_inst == UINT32_MAX && count >= 4) {
          m.entry_inst = index;
          m.execution_model = w[1];
          m.entry_function = w[2];
        }
        break;
      case kOpExtInstImport:
        if (count >= 3 && std::string(reinterpret_cast<const char*>(w + 2)) == "GLSL.std.450")
          m.glsl_import = w[1];
        break;
      default:
        break;
    }
    i += count;
  }
  m.ok = m.entry_inst != UINT32_MAX;
  return m;
}

// Folds an integer expression of constants (the UBO rewriter's register index forms).
inline bool FoldConstant(const Module& m, uint32_t id, uint64_t* value, int depth = 0) {
  if (depth > 16) return false;
  if (const auto c = m.constants.find(id); c != m.constants.end()) {
    *value = c->second;
    return true;
  }
  const uint32_t* w = m.Def(id);
  if (!w) return false;
  const uint16_t op = uint16_t(w[0] & 0xFFFF);
  const uint32_t count = w[0] >> 16;
  uint64_t a = 0, b = 0;
  switch (op) {
    case kOpUConvert: case kOpSConvert: case kOpBitcast: case kOpCopyObject:
      if (count < 4 || !FoldConstant(m, w[3], &a, depth + 1)) return false;
      if (op == kOpUConvert || op == kOpSConvert) {
        // Width from the result type.
        const uint32_t* t = m.Def(w[1]);
        if (!t || (t[0] & 0xFFFF) != kOpTypeInt) return false;
        if (t[2] == 32) a &= 0xFFFFFFFFull;
      }
      *value = a;
      return true;
    case kOpIAdd: case kOpISub: case kOpIMul: case kOpShiftRightLogical:
    case kOpShiftLeftLogical: case kOpBitwiseAnd: case kOpBitwiseOr: {
      if (count < 5 || !FoldConstant(m, w[3], &a, depth + 1) || !FoldConstant(m, w[4], &b, depth + 1))
        return false;
      const uint32_t* t = m.Def(w[1]);
      const bool wide = t && (t[0] & 0xFFFF) == kOpTypeInt && t[2] == 64;
      uint64_t r = 0;
      switch (op) {
        case kOpIAdd: r = a + b; break;
        case kOpISub: r = a - b; break;
        case kOpIMul: r = a * b; break;
        case kOpShiftRightLogical: r = wide ? a >> (b & 63) : (a & 0xFFFFFFFFull) >> (b & 31); break;
        case kOpShiftLeftLogical: r = wide ? a << (b & 63) : a << (b & 31); break;
        case kOpBitwiseAnd: r = a & b; break;
        default: r = a | b; break;
      }
      *value = wide ? r : (r & 0xFFFFFFFFull);
      return true;
    }
    default:
      return false;
  }
}

// Locations an interface variable's pointee type occupies (0: built-in struct / unknown).
inline uint32_t LocationSize(const Module& m, uint32_t type, int depth = 0) {
  const uint32_t* t = m.Def(type);
  if (!t || depth > 8) return 1;
  switch (t[0] & 0xFFFF) {
    case kOpTypeArray: {
      uint64_t n = 0;
      if (!FoldConstant(m, t[3], &n)) return 1;
      return uint32_t(n) * LocationSize(m, t[2], depth + 1);
    }
    case kOpTypeMatrix:
      return t[3];
    case kOpTypeVector: {
      const uint32_t* c = m.Def(t[2]);
      const bool wide = c && ((c[0] & 0xFFFF) == kOpTypeFloat || (c[0] & 0xFFFF) == kOpTypeInt) && c[2] == 64;
      return wide && t[3] > 2 ? 2 : 1;
    }
    case kOpTypeStruct: {
      uint32_t n = 0;
      for (uint32_t i = 2; i < (t[0] >> 16); ++i) n += LocationSize(m, t[i], depth + 1);
      return n;
    }
    default:
      return 1;
  }
}

inline uint32_t FindType(const Module& m, uint16_t op, std::initializer_list<uint32_t> operands) {
  for (uint32_t i = 0; i < m.insts.size(); ++i) {
    if (m.insts[i].op != op || m.insts[i].count != operands.size() + 2) continue;
    const uint32_t* w = m.W(i);
    bool same = true;
    uint32_t k = 2;
    for (uint32_t v : operands) same &= w[k++] == v;
    if (same) return w[1];
  }
  return 0;
}

inline uint32_t FindIntConstant(const Module& m, uint32_t type, uint32_t value) {
  for (uint32_t i = 0; i < m.insts.size(); ++i) {
    if (m.insts[i].op != kOpConstant || m.insts[i].count != 4) continue;
    const uint32_t* w = m.W(i);
    if (w[1] == type && w[3] == value) return w[2];
  }
  return 0;
}

}  // namespace nd_af_spv

// ---------------------------------------------------------------------------------------
// The prover: what a final module reads, per stage.

// Analyzer masks of the stage (NativeShader::nd_read_groups / nd_dynamic_groups after
// NdShaderMasksOf, nd_masks.inc), per bank 0 vertex / 1 pixel / 2 shared. Bit g = bytes
// [64 g, 64 g + 64). A bank whose masks are unknown: valid = false (every group read and
// dynamic: refuses whatever needs them).
struct NdAfBankMasks {
  bool valid[3] = {false, false, false};
  uint64_t read[3] = {~0ull, ~0ull, ~0ull};
  uint64_t dynamic[3] = {~0ull, ~0ull, ~0ull};
};

struct NdAfChain {
  uint32_t inst;        // OpAccessChain instruction index
  uint32_t function;    // id of the function it is in
  uint32_t bank;        // 0 vertex, 1 pixel, 2 shared
  uint32_t reg;         // constant register (UINT32_MAX: dynamic)
};

struct NdAfModuleInfo {
  bool vertex = false;
  uint32_t refuse = 0;               // stage-local refusals (NdAfRefuse)
  uint32_t block_var[3] = {0, 0, 0}; // uniform block variable of each bank (0: none)
  uint32_t block_struct[3] = {0, 0, 0};
  uint32_t element_type[3] = {0, 0, 0};  // vec4 / uvec4
  uint32_t element_pointer[3] = {0, 0, 0};  // Uniform pointer to the element (from a chain)
  std::bitset<256> regs[3];          // constant registers read
  uint32_t dynamic_chains[3] = {0, 0, 0};
  std::vector<NdAfChain> chains;     // every bank chain
  uint64_t input_locations = 0;      // user Input locations used (bit = location, 0..63)
  uint64_t output_locations = 0;
  uint32_t psb_loads = 0, psb_loads_branch = 0;
  uint32_t functions = 0;
  bool reads_primitive_id = false, reads_vertex_index = false, has_images = false;
  std::string detail;                // first refusal detail (tests, logs)
  uint32_t uint_type = 0, float_type = 0, bool_type = 0, vec4_type = 0, uvec4_type = 0;
};

inline NdAfModuleInfo NdAfAnalyze(const std::vector<uint32_t>& words) {
  using namespace nd_af_spv;
  NdAfModuleInfo info;
  const Module m = Parse(words);
  if (!m.ok) {
    info.refuse |= kNdAfRefuseParse;
    return info;
  }
  info.vertex = m.execution_model == kExecutionModelVertex;
  if (m.execution_model != kExecutionModelVertex && m.execution_model != kExecutionModelFragment)
    info.refuse |= kNdAfRefuseParse;
  if (m.version < 0x00010000u || m.version > 0x00010600u) info.refuse |= kNdAfRefuseVersion;
  // Types.
  for (uint32_t i = 0; i < m.insts.size(); ++i) {
    const uint32_t* w = m.W(i);
    switch (m.insts[i].op) {
      case kOpTypeInt:
        if (w[2] == 32 && w[3] == 0 && !info.uint_type) info.uint_type = w[1];
        break;
      case kOpTypeFloat:
        if (w[2] == 32 && !info.float_type) info.float_type = w[1];
        break;
      case kOpTypeBool:
        if (!info.bool_type) info.bool_type = w[1];
        break;
      case kOpTypeImage: case kOpTypeSampler: case kOpTypeSampledImage:
        info.has_images = true;
        break;
      default:
        break;
    }
  }
  if (info.float_type) info.vec4_type = FindType(m, kOpTypeVector, {info.float_type, 4});
  if (info.uint_type) info.uvec4_type = FindType(m, kOpTypeVector, {info.uint_type, 4});
  // Bank blocks: Uniform variables at (set 2, binding b), struct { T[n] } with T = vec4/uvec4.
  std::unordered_map<uint32_t, uint32_t> block_bank;  // variable -> bank
  std::unordered_map<uint32_t, uint32_t> struct_users;  // struct -> Uniform pointer types to it
  for (uint32_t i = 0; i < m.insts.size(); ++i) {
    const uint32_t* w = m.W(i);
    if (m.insts[i].op == kOpTypePointer && m.insts[i].count == 4) ++struct_users[w[3]];
    if (m.insts[i].op != kOpVariable) continue;
    const uint32_t variable = w[2];
    uint32_t storage = 0, pointee = 0, set = UINT32_MAX, binding = UINT32_MAX;
    if (!m.VariableInfo(variable, &storage, &pointee) || storage != kStorageUniform) continue;
    if (!m.Decoration(variable, kDecorationDescriptorSet, &set) || set != kNdAfSet) continue;
    if (!m.Decoration(variable, kDecorationBinding, &binding) || binding > 2) continue;
    const uint32_t* s = m.Def(pointee);
    if (!s || (s[0] & 0xFFFF) != kOpTypeStruct || (s[0] >> 16) != 3) continue;
    const uint32_t* a = m.Def(s[2]);
    if (!a || (a[0] & 0xFFFF) != kOpTypeArray) continue;
    if (info.block_var[binding]) info.refuse |= kNdAfRefuseBlockShared;
    info.block_var[binding] = variable;
    info.block_struct[binding] = pointee;
    info.element_type[binding] = a[2];
    block_bank[variable] = binding;
  }
  for (uint32_t b = 0; b < 3; ++b) {
    // The block struct must be reached by exactly one pointer type and one variable (the
    // VS pass edits the struct in place).
    if (info.block_struct[b] && struct_users[info.block_struct[b]] != 1) info.refuse |= kNdAfRefuseBlockShared;
  }
  // Decorations: built-ins, locations of the entry point interface.
  std::unordered_set<uint32_t> interface;
  {
    const uint32_t* e = m.W(m.entry_inst);
    const uint32_t count = e[0] >> 16;
    uint32_t i = 3;
    while (i < count) {  // skip the name string
      const uint32_t word = e[i++];
      if ((word & 0xFF000000u) == 0 || (word & 0x00FF0000u) == 0 || (word & 0x0000FF00u) == 0 ||
          (word & 0x000000FFu) == 0)
        break;
    }
    for (; i < count; ++i) interface.insert(e[i]);
  }
  for (uint32_t i = 0; i < m.insts.size(); ++i) {
    const uint32_t* w = m.W(i);
    const uint16_t op = m.insts[i].op;
    if ((op == kOpDecorate && m.insts[i].count >= 4 && w[2] == kDecorationBuiltIn) ||
        (op == kOpMemberDecorate && m.insts[i].count >= 5 && w[3] == kDecorationBuiltIn)) {
      const uint32_t builtin = op == kOpDecorate ? w[3] : w[4];
      if (builtin == kBuiltInPrimitiveId) info.reads_primitive_id = true;
      if (builtin == kBuiltInVertexIndex || builtin == kBuiltInInstanceIndex ||
          builtin == kBuiltInBaseVertex || builtin == kBuiltInBaseInstance ||
          builtin == kBuiltInDrawIndex || builtin == kBuiltInVertexId || builtin == kBuiltInInstanceId)
        info.reads_vertex_index = true;
    }
    if (op == kOpVariable && interface.count(w[2])) {
      uint32_t storage = 0, pointee = 0, location = 0;
      if (!m.VariableInfo(w[2], &storage, &pointee)) continue;
      if (storage != kStorageInput && storage != kStorageOutput) continue;
      if (!m.Decoration(w[2], kDecorationLocation, &location)) continue;  // built-ins
      const uint32_t size = std::max<uint32_t>(1, LocationSize(m, pointee));
      for (uint32_t l = location; l < location + size && l < 64; ++l)
        (storage == kStorageInput ? info.input_locations : info.output_locations) |= 1ull << l;
    }
  }
  // Bank chains, PSB loads, chain uses.
  std::unordered_set<uint32_t> psb_types, psb_pointers;
  std::unordered_map<uint32_t, uint32_t> chain_of;  // chain result id -> index in info.chains
  uint32_t function = 0, function_first_label = 0, label = 0;
  bool first_block = false;
  for (uint32_t i = 0; i < m.insts.size(); ++i) {
    const uint32_t* w = m.W(i);
    const uint16_t op = m.insts[i].op;
    const uint32_t count = m.insts[i].count;
    switch (op) {
      case kOpTypePointer:
        if (w[2] == kStoragePhysicalStorageBuffer) psb_types.insert(w[1]);
        break;
      case kOpFunction:
        function = w[2];
        function_first_label = 0;
        ++info.functions;
        break;
      case kOpLabel:
        label = w[1];
        if (!function_first_label) function_first_label = label;
        first_block = label == function_first_label;
        break;
      case kOpBitcast: case kOpConvertUToPtr:
        if (psb_types.count(w[1])) psb_pointers.insert(w[2]);
        break;
      case kOpAccessChain: case kOpInBoundsAccessChain: {
        if (count >= 4 && psb_pointers.count(w[3])) psb_pointers.insert(w[2]);
        const auto bank = block_bank.find(count >= 4 ? w[3] : 0);
        if (bank == block_bank.end()) break;
        NdAfChain chain{i, function, bank->second, UINT32_MAX};
        uint64_t zero = 1, reg = 0;
        if (count != 6 || !FoldConstant(m, w[4], &zero) || zero != 0) {
          info.refuse |= kNdAfRefuseChainForm;
          if (info.detail.empty()) info.detail = "chain %" + std::to_string(w[2]) + " indices";
        } else if (FoldConstant(m, w[5], &reg)) {
          if (reg >= kNdAfBankRegisters[bank->second]) {
            info.refuse |= kNdAfRefuseChainForm;
            if (info.detail.empty()) info.detail = "chain %" + std::to_string(w[2]) + " register " + std::to_string(reg);
          }
          else {
            chain.reg = uint32_t(reg);
            info.regs[bank->second].set(chain.reg);
          }
        } else {
          ++info.dynamic_chains[bank->second];
        }
        if (!info.element_pointer[bank->second]) info.element_pointer[bank->second] = w[1];
        else if (info.element_pointer[bank->second] != w[1]) {
          info.refuse |= kNdAfRefuseChainForm;
          if (info.detail.empty()) info.detail = "chain %" + std::to_string(w[2]) + " pointer type";
        }
        chain_of[w[2]] = uint32_t(info.chains.size());
        info.chains.push_back(chain);
        break;
      }
      case kOpLoad:
        if (count >= 4 && psb_pointers.count(w[3])) {
          ++info.psb_loads;
          if (!first_block) ++info.psb_loads_branch;
        }
        break;
      default:
        break;
    }
  }
  // Chain results may only be the pointer operand of OpLoad (whole-register reads), and a
  // block variable only the base of a chain.
  for (uint32_t i = 0; i < m.insts.size(); ++i) {
    const uint32_t* w = m.W(i);
    const uint16_t op = m.insts[i].op;
    if (op == kOpEntryPoint || op == kOpDecorate || op == kOpMemberDecorate || op == kOpName ||
        op == kOpMemberName)
      continue;
    ForEachIdOperand(w, m.insts[i].count, [&](uint32_t k) {
      const uint32_t id = w[k];
      if (chain_of.count(id) && !(op == kOpLoad && k == 3)) {
        info.refuse |= kNdAfRefuseChainForm;
        if (info.detail.empty()) info.detail = "chain %" + std::to_string(id) + " used by op " + std::to_string(op);
      }
      if (block_bank.count(id) && !((op == kOpAccessChain || op == kOpInBoundsAccessChain) && k == 3)) {
        info.refuse |= kNdAfRefuseChainForm;
        if (info.detail.empty()) info.detail = "block %" + std::to_string(id) + " used by op " + std::to_string(op);
      }
    });
  }
  if (info.psb_loads) info.refuse |= kNdAfRefusePsb;
  if (info.vertex) {
    if (info.reads_vertex_index) info.refuse |= kNdAfRefuseVidx;
    if (info.has_images) info.refuse |= kNdAfRefuseVsTexture;
    // A VS without the vertex block reads no vertex register; the pass declares the window
    // block itself when it needs k (a PS record). A block of another element type: refused.
    if (!info.vec4_type || (info.block_var[0] && info.element_type[0] != info.vec4_type))
      info.refuse |= kNdAfRefuseNoBlock;
    for (uint32_t r = 0; r < 80; ++r)
      if (info.regs[2].test(r) && NdAfSharedRecordRegister(r)) info.refuse |= kNdAfRefuseVsShared;
    // A dynamic shared read can reach anything; shared dynamic reads stay BDA (psb) today.
    if (info.dynamic_chains[2]) info.refuse |= kNdAfRefuseVsShared;
  } else {
    if (info.reads_primitive_id) info.refuse |= kNdAfRefusePrimId;
  }
  if (!info.uint_type || !info.bool_type || !info.float_type) info.refuse |= kNdAfRefuseParse;
  return info;
}

// ---------------------------------------------------------------------------------------
// The family plan: L, R, slot map, locations.

struct NdAfSlot {
  uint8_t bank;   // 0 vertex, 1 pixel, 2 shared
  uint8_t reg;
};

struct NdAfFamily {
  uint32_t refuse = 0;
  uint32_t registers = 0;       // R
  uint32_t location_id = 0;     // L_id (VS input)
  uint32_t location_k = 0;      // L_k (VS output / PS input), valid when ps_record
  bool ps_record = false;       // L_ps or L_sh not empty: the PS is rewritten
  bool redirect_m0 = false;     // Dynamic vertex reads that can reach c0..c11 are redirected
  bool vs_slim = false;         // VS-SLIM: the record layout form of the VS rewrite (header comment)
  uint64_t v_ps = 0;            // V_ps groups
  std::vector<NdAfSlot> slots;  // slot i -> register
  int32_t slot_of[3][256];      // register -> slot (-1: not in L)
  NdAfFamily() {
    for (auto& bank : slot_of)
      for (int32_t& s : bank) s = -1;
  }
};

struct NdAfPlanOptions {
  uint32_t max_registers = kNdAfMaxRegsDefault;
  // Redirect (instead of refuse, kNdAfRefuseDynM0) dynamic vertex reads that can reach c0..c11
  // (header comment; NdAfRewriteVs).
  bool redirect_dynamic_m0 = false;
};

inline uint64_t NdAfGroupsOf(const std::bitset<256>& regs) {
  uint64_t g = 0;
  for (uint32_t r = 0; r < 256; ++r)
    if (regs.test(r)) g |= 1ull << std::min<uint32_t>(r / 4, 63);
  return g;
}

// `ps` may be null (a VS-only plan: no PS record, R = 12). `vs` may be null (a PS-only plan:
// L_k is the first free PS input location; the VS conditions are not checked).
inline NdAfFamily NdAfPlan(const NdAfModuleInfo* vs, const NdAfBankMasks& vs_masks,
                           const NdAfModuleInfo* ps, const NdAfBankMasks& ps_masks,
                           const NdAfPlanOptions& options = {}) {
  NdAfFamily f;
  if (vs) {
    f.refuse |= vs->refuse;
    // Dynamic vertex-bank reads must not reach M0 = groups {0, 1, 2} -- or are redirected (SH3).
    if (vs->dynamic_chains[0] && (!vs_masks.valid[0] || (vs_masks.dynamic[0] & 0x7ull))) {
      if (options.redirect_dynamic_m0) f.redirect_m0 = true;
      else f.refuse |= kNdAfRefuseDynM0;
    }
  }
  for (uint32_t r = 0; r < kNdAfVsRegisters; ++r) {
    f.slot_of[0][r] = int32_t(f.slots.size());
    f.slots.push_back({0, uint8_t(r)});
  }
  if (ps) {
    f.refuse |= ps->refuse;
    // V_ps: every PS read group when there are at most 2 (analyzer superset, else the
    // prover's constant reads when the masks are unknown).
    const uint64_t read = ps_masks.valid[1] ? ps_masks.read[1] : NdAfGroupsOf(ps->regs[1]);
    uint32_t groups = 0;
    for (uint64_t g = read; g; g &= g - 1) ++groups;
    if (groups <= 2) f.v_ps = read;
    if (f.v_ps) {
      const uint64_t dynamic = ps_masks.valid[1] ? ps_masks.dynamic[1] : (ps->dynamic_chains[1] ? ~0ull : 0);
      if (ps->dynamic_chains[1] && (dynamic & f.v_ps)) f.refuse |= kNdAfRefuseDynVps;
    }
    for (uint32_t r = 0; r < kNdAfBankRegisters[1]; ++r) {
      if (!ps->regs[1].test(r) || !(f.v_ps & (1ull << std::min<uint32_t>(r / 4, 63)))) continue;
      f.slot_of[1][r] = int32_t(f.slots.size());
      f.slots.push_back({1, uint8_t(r)});
    }
    for (uint32_t r = 0; r < kNdAfBankRegisters[2]; ++r) {
      if (!ps->regs[2].test(r) || !NdAfSharedRecordRegister(r)) continue;
      f.slot_of[2][r] = int32_t(f.slots.size());
      f.slots.push_back({2, uint8_t(r)});
    }
    // A dynamic shared read (never rewritten to the UBO today: it would be a PSB load and
    // refused above) could reach L_sh.
    if (ps->dynamic_chains[2]) f.refuse |= kNdAfRefuseStorageIndex;
    f.ps_record = f.slots.size() > kNdAfVsRegisters;
  }
  f.registers = uint32_t(f.slots.size());
  // Soundness of the link rule: every constant register a stage reads OUTSIDE the record
  // must lie in the analyzer's read groups of its bank (the link compares changed groups
  // against them). Registers in L come from the record and need no mask.
  const auto outside_masks = [&](const NdAfModuleInfo* s, const NdAfBankMasks& masks) {
    if (!s) return false;
    for (uint32_t b = 0; b < 3; ++b) {
      if (!masks.valid[b]) continue;
      for (uint32_t r = 0; r < kNdAfBankRegisters[b]; ++r)
        if (s->regs[b].test(r) && f.slot_of[b][r] < 0 &&
            !(masks.read[b] & (1ull << std::min<uint32_t>(r / 4, 63))))
          return true;
    }
    return false;
  };
  if (outside_masks(vs, vs_masks) || outside_masks(ps, ps_masks)) f.refuse |= kNdAfRefuseMaskMismatch;
  if (f.registers > options.max_registers) f.refuse |= kNdAfRefuseMaxRegs;
  if (vs) {
    uint32_t l = 0;
    while (l < 16 && (vs->input_locations & (1ull << l))) ++l;
    if (l >= 16) f.refuse |= kNdAfRefuseIdLocation;
    f.location_id = l;
  }
  if (f.ps_record) {
    const uint64_t used = (vs ? vs->output_locations : 0) | ps->input_locations;
    uint32_t l = 0;
    while (l < 32 && (used & (1ull << l))) ++l;
    if (l >= 32) f.refuse |= kNdAfRefuseKLocation;
    f.location_k = l;
  }
  return f;
}

// ---------------------------------------------------------------------------------------
// A tiny module editor: insertions at fixed points, replaced instructions.

namespace nd_af_spv {

struct Editor {
  const Module& m;
  uint32_t bound;
  std::vector<uint32_t> capabilities, extensions_words, annotations, globals_before_function;
  std::unordered_map<uint32_t, std::vector<uint32_t>> before_inst;   // inst index -> words
  std::unordered_map<uint32_t, std::vector<uint32_t>> replace_inst;  // inst index -> words
  std::vector<uint32_t> entry_interface_add;
  std::unordered_map<uint32_t, std::vector<uint32_t>> after_prologue;  // function id -> words
  std::unordered_map<uint32_t, uint32_t> new_uint_constants;  // value -> id
  uint32_t uint_type = 0;

  explicit Editor(const Module& module) : m(module), bound(module.bound) {}
  uint32_t Id() { return bound++; }
  static void Emit(std::vector<uint32_t>& out, uint16_t op, std::initializer_list<uint32_t> operands) {
    out.push_back(uint32_t(operands.size() + 1) << 16 | op);
    out.insert(out.end(), operands);
  }
  uint32_t UintConstant(uint32_t value) {
    if (uint32_t id = FindIntConstant(m, uint_type, value)) return id;
    auto it = new_uint_constants.find(value);
    if (it != new_uint_constants.end()) return it->second;
    const uint32_t id = Id();
    Emit(globals_before_function, kOpConstant, {uint_type, id, value});
    new_uint_constants[value] = id;
    return id;
  }
  void Capability(uint32_t capability) {
    for (const Inst& inst : m.insts)
      if (inst.op == kOpCapability && m.words->at(inst.pos + 1) == capability) return;
    for (size_t i = 0; i < capabilities.size(); i += 2)
      if (capabilities[i + 1] == capability) return;
    Emit(capabilities, kOpCapability, {capability});
  }
  void Extension(const char* name) {
    for (uint32_t i = 0; i < m.insts.size(); ++i)
      if (m.insts[i].op == kOpExtension &&
          std::string(reinterpret_cast<const char*>(m.W(i) + 1)) == name)
        return;
    const size_t length = std::char_traits<char>::length(name);
    const uint32_t words = uint32_t(length / 4 + 1);
    extensions_words.push_back((words + 1) << 16 | kOpExtension);
    const size_t at = extensions_words.size();
    extensions_words.resize(at + words, 0);
    std::memcpy(extensions_words.data() + at, name, length);
  }

  std::vector<uint32_t> Build() const {
    std::vector<uint32_t> out;
    const std::vector<uint32_t>& in = *m.words;
    out.reserve(in.size() + 1024);
    out.insert(out.end(), in.begin(), in.begin() + 5);
    bool capabilities_done = false, extensions_done = false, annotations_done = false,
         globals_done = false;
    uint32_t function = 0;
    bool in_function_header = false;
    for (uint32_t i = 0; i < m.insts.size(); ++i) {
      const Inst& inst = m.insts[i];
      const uint32_t* w = m.W(i);
      if (!capabilities_done && inst.op != kOpCapability) {
        out.insert(out.end(), capabilities.begin(), capabilities.end());
        capabilities_done = true;
      }
      if (!extensions_done && inst.op != kOpCapability && inst.op != kOpExtension) {
        out.insert(out.end(), extensions_words.begin(), extensions_words.end());
        extensions_done = true;
      }
      if (!annotations_done &&
          (inst.op == kOpDecorate || inst.op == kOpMemberDecorate || inst.op == 73 ||
           (inst.op >= kOpTypeVoid && inst.op <= kOpSpecConstantOp) || inst.op == kOpVariable ||
           inst.op == kOpFunction)) {
        out.insert(out.end(), annotations.begin(), annotations.end());
        annotations_done = true;
      }
      if (!globals_done && inst.op == kOpFunction) {
        out.insert(out.end(), globals_before_function.begin(), globals_before_function.end());
        globals_done = true;
      }
      if (inst.op == kOpFunction) {
        function = w[2];
        in_function_header = true;
      }
      // Prologue: after the leading OpVariables (and debug lines) of the first block, before
      // anything inserted ahead of that block's first instruction (which may use it).
      if (in_function_header && inst.op != kOpFunction && inst.op != kOpFunctionParameter &&
          inst.op != kOpLabel && inst.op != kOpVariable && inst.op != kOpLine &&
          inst.op != kOpNoLine) {
        if (const auto p = after_prologue.find(function); p != after_prologue.end())
          out.insert(out.end(), p->second.begin(), p->second.end());
        in_function_header = false;
      }
      if (const auto b = before_inst.find(i); b != before_inst.end())
        out.insert(out.end(), b->second.begin(), b->second.end());
      if (inst.op == kOpEntryPoint && i == m.entry_inst && !entry_interface_add.empty()) {
        out.push_back(uint32_t(inst.count + entry_interface_add.size()) << 16 | inst.op);
        out.insert(out.end(), w + 1, w + inst.count);
        out.insert(out.end(), entry_interface_add.begin(), entry_interface_add.end());
        continue;
      }
      if (const auto r = replace_inst.find(i); r != replace_inst.end()) {
        out.insert(out.end(), r->second.begin(), r->second.end());
        continue;
      }
      out.insert(out.end(), w, w + inst.count);
    }
    out[3] = bound;
    return out;
  }
};

}  // namespace nd_af_spv

// ---------------------------------------------------------------------------------------
// VS rewrite.

struct NdAfRewriteResult {
  bool ok = false;
  uint32_t refuse = 0;                 // set when the pass itself refuses (module unchanged)
  std::vector<uint32_t> words;
  uint32_t rewritten_chains = 0;
  std::vector<std::pair<uint32_t, uint32_t>> chains;  // (chain result id, register): audit / test
  uint32_t nonuniform_decorations = 0;  // PS
  uint32_t nonuniform_accesses = 0;     // PS: descriptor array chains decorated
  uint32_t k_id = 0;                    // VS: entry-function k value id
  std::vector<uint32_t> header_chains;  // VS: chains to the window header (audit: no register)
                                        // and (SH3) the record chains of redirected dynamic loads
  uint32_t nd_id_variable = 0, instance_variable = 0, nd_k_variable = 0;
  uint32_t redirected_loads = 0;        // VS (SH3): dynamic c0..c11-reaching loads redirected
  // VS-SLIM (family.vs_slim): the layout and the per-function k ids, for NdAfProveVsSlim.
  bool slim = false;
  uint32_t slim_block = 0;              // window block variable (the vertex block or the declared one)
  uint32_t slim_struct = 0;             // its struct type
  uint32_t slim_header_member = 0;      // member index of nd_hdr (1, or 0 without a vertex block)
  uint32_t slim_capacity = 0;           // cap = NdAfWindowCapacity(R)
  std::vector<std::pair<uint32_t, uint32_t>> slim_k;  // (function id, k id)
};

inline NdAfRewriteResult NdAfRewriteVs(const std::vector<uint32_t>& words, const NdAfModuleInfo& info,
                                       const NdAfFamily& family) {
  using namespace nd_af_spv;
  NdAfRewriteResult result;
  result.refuse = info.refuse | family.refuse;
  if (result.refuse || !info.vertex) {
    if (!info.vertex) result.refuse |= kNdAfRefuseParse;
    return result;
  }
  const Module m = Parse(words);
  if (!m.ok) {
    result.refuse |= kNdAfRefuseParse;
    return result;
  }
  // Functions that need k: those reading c0..c11, and the entry function for nd_k.
  std::unordered_set<uint32_t> functions;
  for (const NdAfChain& c : info.chains)
    if (c.bank == 0 && (c.reg < kNdAfVsRegisters || (family.redirect_m0 && c.reg == UINT32_MAX)))
      functions.insert(c.function);
  if (family.ps_record) functions.insert(m.entry_function);
  if (functions.empty()) {
    // Neither a record register nor nd_k: the stock module is the nd-VS (the member-number
    // stream binding is simply not consumed).
    result.words = words;
    result.ok = true;
    return result;
  }
  Editor e(m);
  e.uint_type = info.uint_type;
  const uint32_t uint_t = info.uint_type, float_t = info.float_type, vec4_t = info.vec4_type,
                 bool_t = info.bool_type;
  uint32_t block = info.block_var[0];
  uint32_t element_pointer = info.element_pointer[0];
  if (!element_pointer) element_pointer = FindType(m, kOpTypePointer, {kStorageUniform, vec4_t});
  if (!element_pointer) {
    element_pointer = e.Id();
    Editor::Emit(e.globals_before_function, kOpTypePointer, {element_pointer, kStorageUniform, vec4_t});
  }
  // VS-SLIM: nd_hdr (vec4) + nd_rec[cap][R] instead of nd[3840] (header comment).
  const bool slim = family.vs_slim;
  const uint32_t slim_r = family.registers, slim_cap = NdAfWindowCapacity(family.registers);
  if (slim && (slim_r < kNdAfVsRegisters || !slim_cap)) {
    result.refuse |= kNdAfRefuseMaxRegs;
    return result;
  }
  uint32_t window_struct = 0, header_member = 0;
  const uint32_t length_id = e.Id(), array_id = e.Id();
  const uint32_t slim_inner = slim ? e.Id() : 0, slim_len_r = slim ? e.Id() : 0;
  if (block) {
    // The vertex block gets member 1 vec4[3840] (slim: member 1 vec4, member 2 vec4[cap][R]),
    // declared before the struct.
    const uint32_t block_struct = info.block_struct[0];
    window_struct = block_struct;
    header_member = 1;
    std::vector<uint32_t> words_before;
    if (!slim) {
      Editor::Emit(words_before, kOpConstant, {uint_t, length_id, kNdAfWindowRegisters});
      Editor::Emit(words_before, kOpTypeArray, {array_id, vec4_t, length_id});
    } else {
      Editor::Emit(words_before, kOpConstant, {uint_t, slim_len_r, slim_r});
      Editor::Emit(words_before, kOpConstant, {uint_t, length_id, slim_cap});
      Editor::Emit(words_before, kOpTypeArray, {slim_inner, vec4_t, slim_len_r});
      Editor::Emit(words_before, kOpTypeArray, {array_id, slim_inner, length_id});
    }
    const uint32_t struct_inst = m.def.at(block_struct);
    e.before_inst[struct_inst] = std::move(words_before);
    const uint32_t* s = m.W(struct_inst);
    std::vector<uint32_t> replaced(s, s + m.insts[struct_inst].count);
    replaced[0] = uint32_t(m.insts[struct_inst].count + (slim ? 2 : 1)) << 16 | kOpTypeStruct;
    if (slim) replaced.push_back(vec4_t);
    replaced.push_back(array_id);
    e.replace_inst[struct_inst] = std::move(replaced);
    Editor::Emit(e.annotations, kOpMemberDecorate, {block_struct, 1, kDecorationOffset, kNdAfWindowOffset});
    if (slim)
      Editor::Emit(e.annotations, kOpMemberDecorate, {block_struct, 2, kDecorationOffset, kNdAfWindowOffset + 16});
  } else {
    // No vertex block (the VS reads no vertex register): declare the window as the PS does,
    // struct { vec4 nd[3840]; } with the member at Offset 4096 (window member index 0); slim:
    // struct { vec4 nd_hdr; } (the VS reads no record register, only the header for k).
    const uint32_t struct_id = e.Id(), struct_ptr = e.Id();
    block = e.Id();
    window_struct = struct_id;
    header_member = 0;
    if (!slim) {
      Editor::Emit(e.globals_before_function, kOpConstant, {uint_t, length_id, kNdAfWindowRegisters});
      Editor::Emit(e.globals_before_function, kOpTypeArray, {array_id, vec4_t, length_id});
      Editor::Emit(e.globals_before_function, kOpTypeStruct, {struct_id, array_id});
    } else {
      Editor::Emit(e.globals_before_function, kOpTypeStruct, {struct_id, vec4_t});
    }
    Editor::Emit(e.globals_before_function, kOpTypePointer, {struct_ptr, kStorageUniform, struct_id});
    Editor::Emit(e.globals_before_function, kOpVariable, {struct_ptr, block, kStorageUniform});
    Editor::Emit(e.annotations, kOpMemberDecorate, {struct_id, 0, kDecorationOffset, kNdAfWindowOffset});
    Editor::Emit(e.annotations, kOpDecorate, {struct_id, kDecorationBlock});
    Editor::Emit(e.annotations, kOpDecorate, {block, kDecorationDescriptorSet, kNdAfSet});
    Editor::Emit(e.annotations, kOpDecorate, {block, kDecorationBinding, 0});
    if (m.version >= 0x00010400u) e.entry_interface_add.push_back(block);
  }
  if (!slim) {
    Editor::Emit(e.annotations, kOpDecorate, {array_id, kDecorationArrayStride, 16});
  } else if (info.block_var[0]) {
    Editor::Emit(e.annotations, kOpDecorate, {slim_inner, kDecorationArrayStride, 16});
    Editor::Emit(e.annotations, kOpDecorate, {array_id, kDecorationArrayStride, slim_r * 16});
  }
  // Interface: nd_id, InstanceIndex, nd_k.
  const uint32_t input_ptr = FindType(m, kOpTypePointer, {kStorageInput, uint_t});
  const uint32_t input_ptr_id = input_ptr ? input_ptr : e.Id();
  if (!input_ptr) Editor::Emit(e.globals_before_function, kOpTypePointer, {input_ptr_id, kStorageInput, uint_t});
  const uint32_t nd_id = e.Id(), instance = e.Id();
  Editor::Emit(e.globals_before_function, kOpVariable, {input_ptr_id, nd_id, kStorageInput});
  Editor::Emit(e.globals_before_function, kOpVariable, {input_ptr_id, instance, kStorageInput});
  Editor::Emit(e.annotations, kOpDecorate, {nd_id, kDecorationLocation, family.location_id});
  Editor::Emit(e.annotations, kOpDecorate, {instance, kDecorationBuiltIn, kBuiltInInstanceIndex});
  e.entry_interface_add.push_back(nd_id);
  e.entry_interface_add.push_back(instance);
  uint32_t nd_k = 0;
  if (family.ps_record) {
    const uint32_t output_ptr = FindType(m, kOpTypePointer, {kStorageOutput, uint_t});
    const uint32_t output_ptr_id = output_ptr ? output_ptr : e.Id();
    if (!output_ptr) Editor::Emit(e.globals_before_function, kOpTypePointer, {output_ptr_id, kStorageOutput, uint_t});
    nd_k = e.Id();
    Editor::Emit(e.globals_before_function, kOpVariable, {output_ptr_id, nd_k, kStorageOutput});
    Editor::Emit(e.annotations, kOpDecorate, {nd_k, kDecorationLocation, family.location_k});
    Editor::Emit(e.annotations, kOpDecorate, {nd_k, kDecorationFlat});
    e.entry_interface_add.push_back(nd_k);
  }
  const uint32_t c0 = e.UintConstant(0), c1 = e.UintConstant(1),
                 c_bias = e.UintConstant(kNdAfInstanceBias), c_r = e.UintConstant(family.registers);
  const uint32_t window_member = info.block_var[0] ? c1 : c0;
  std::unordered_map<uint32_t, uint32_t> base_of;  // function -> base id (slim: k id)
  if (slim) {
    // VS-SLIM prologue: k = UMin(d, UMin(hx, cap - 1)); the record chains index (2, k, slot).
    const uint32_t c_capm1 = e.UintConstant(slim_cap - 1), c_header = e.UintConstant(header_member);
    for (uint32_t function : functions) {
      std::vector<uint32_t>& p = e.after_prologue[function];
      const uint32_t a = e.Id(), b = e.Id(), sum = e.Id(), d = e.Id(), hp = e.Id(), h = e.Id(),
                     hx = e.Id(), hxu = e.Id(), hc = e.Id(), k = e.Id();
      Editor::Emit(p, kOpLoad, {uint_t, a, nd_id});
      Editor::Emit(p, kOpLoad, {uint_t, b, instance});
      Editor::Emit(p, kOpIAdd, {uint_t, sum, a, b});
      Editor::Emit(p, kOpISub, {uint_t, d, sum, c_bias});
      Editor::Emit(p, kOpAccessChain, {element_pointer, hp, block, c_header});
      Editor::Emit(p, kOpLoad, {vec4_t, h, hp});
      Editor::Emit(p, kOpCompositeExtract, {float_t, hx, h, 0});
      Editor::Emit(p, kOpBitcast, {uint_t, hxu, hx});
      if (m.glsl_import) {
        Editor::Emit(p, kOpExtInst, {uint_t, hc, m.glsl_import, 38 /* UMin */, hxu, c_capm1});
        Editor::Emit(p, kOpExtInst, {uint_t, k, m.glsl_import, 38 /* UMin */, d, hc});
      } else {
        const uint32_t lt_h = e.Id(), lt_d = e.Id();
        Editor::Emit(p, kOpULessThan, {bool_t, lt_h, hxu, c_capm1});
        Editor::Emit(p, kOpSelect, {uint_t, hc, lt_h, hxu, c_capm1});
        Editor::Emit(p, kOpULessThan, {bool_t, lt_d, d, hc});
        Editor::Emit(p, kOpSelect, {uint_t, k, lt_d, d, hc});
      }
      if (function == m.entry_function) {
        result.k_id = k;
        if (nd_k) Editor::Emit(p, kOpStore, {nd_k, k});
      }
      result.header_chains.push_back(hp);
      result.slim_k.push_back({function, k});
      base_of[function] = k;
    }
  }
  for (uint32_t function : functions) {
    if (slim) break;
    std::vector<uint32_t>& p = e.after_prologue[function];
    const uint32_t a = e.Id(), b = e.Id(), sum = e.Id(), d = e.Id(), hp = e.Id(), h = e.Id(),
                   hx = e.Id(), hxu = e.Id(), less = e.Id(), k = e.Id(), kr = e.Id(), base = e.Id();
    Editor::Emit(p, kOpLoad, {uint_t, a, nd_id});
    Editor::Emit(p, kOpLoad, {uint_t, b, instance});
    Editor::Emit(p, kOpIAdd, {uint_t, sum, a, b});
    Editor::Emit(p, kOpISub, {uint_t, d, sum, c_bias});
    Editor::Emit(p, kOpAccessChain, {element_pointer, hp, block, window_member, c0});
    Editor::Emit(p, kOpLoad, {vec4_t, h, hp});
    Editor::Emit(p, kOpCompositeExtract, {float_t, hx, h, 0});
    Editor::Emit(p, kOpBitcast, {uint_t, hxu, hx});
    Editor::Emit(p, kOpULessThan, {bool_t, less, d, hxu});
    Editor::Emit(p, kOpSelect, {uint_t, k, less, d, hxu});
    Editor::Emit(p, kOpIMul, {uint_t, kr, k, c_r});
    Editor::Emit(p, kOpIAdd, {uint_t, base, kr, c1});
    if (function == m.entry_function) {
      result.k_id = k;
      if (nd_k) Editor::Emit(p, kOpStore, {nd_k, k});
    }
    result.header_chains.push_back(hp);
    base_of[function] = base;
  }
  for (const NdAfChain& c : info.chains) {
    if (c.bank != 0 || c.reg >= kNdAfVsRegisters) continue;
    const uint32_t* w = m.W(c.inst);
    const int32_t slot = family.slot_of[0][c.reg];
    if (slim) {
      // (block, 2, k, slot): one dynamic index, the slot a constant (no per-chain IAdd).
      if (slot < 0 || uint32_t(slot) >= slim_r) {
        result.refuse |= kNdAfRefuseChainForm;
        return result;
      }
      std::vector<uint32_t> chain;
      Editor::Emit(chain, uint16_t(w[0] & 0xFFFF),
                   {w[1], w[2], block, e.UintConstant(2), base_of.at(c.function), e.UintConstant(uint32_t(slot))});
      e.replace_inst[c.inst] = std::move(chain);
      result.chains.push_back({w[2], c.reg});
      ++result.rewritten_chains;
      continue;
    }
    uint32_t index = base_of.at(c.function);
    std::vector<uint32_t> before;
    if (slot) {
      const uint32_t sum = e.Id();
      Editor::Emit(before, kOpIAdd, {uint_t, sum, index, e.UintConstant(uint32_t(slot))});
      index = sum;
    }
    e.before_inst[c.inst] = std::move(before);
    std::vector<uint32_t> chain;
    Editor::Emit(chain, uint16_t(w[0] & 0xFFFF), {w[1], w[2], block, c1, index});
    e.replace_inst[c.inst] = std::move(chain);
    result.chains.push_back({w[2], c.reg});
    ++result.rewritten_chains;
  }
  // Redirect every load of a dynamic vertex chain that can reach c0..c11 (header comment).
  if (family.redirect_m0) {
    struct Dyn {
      uint32_t function, index;
    };
    std::unordered_map<uint32_t, Dyn> dynamic;  // chain result id -> function, index id
    for (const NdAfChain& c : info.chains)
      if (c.bank == 0 && c.reg == UINT32_MAX) dynamic[m.W(c.inst)[2]] = {c.function, m.W(c.inst)[5]};
    for (uint32_t r = 0; r < kNdAfVsRegisters; ++r)
      if (family.slot_of[0][r] != int32_t(r)) {  // the record index base + x needs slot r = c_r
        result.refuse |= kNdAfRefuseChainForm;
        return result;
      }
    uint32_t bvec4_t = FindType(m, kOpTypeVector, {bool_t, 4});
    if (!bvec4_t) {
      bvec4_t = e.Id();
      Editor::Emit(e.globals_before_function, kOpTypeVector, {bvec4_t, bool_t, 4});
    }
    const uint32_t c12 = e.UintConstant(kNdAfVsRegisters);
    for (uint32_t i = 0; i < m.insts.size(); ++i) {
      if (m.insts[i].op != kOpLoad || m.insts[i].count < 4) continue;
      const uint32_t* w = m.W(i);
      const auto d = dynamic.find(w[3]);
      if (d == dynamic.end()) continue;
      if (w[1] != vec4_t) {  // (the prover took the block's element type; a load of another type: refused)
        result.refuse |= kNdAfRefuseChainForm;
        return result;
      }
      // The index as uint (the final module's clamp yields the bank's index type).
      uint32_t x = d->second.index;
      std::vector<uint32_t> out;
      const uint32_t* xd = m.Def(x);
      if (!xd) {
        result.refuse |= kNdAfRefuseChainForm;
        return result;
      }
      uint32_t xt = 0, xr = 0;
      ResultSlots(uint16_t(xd[0] & 0xFFFF), &xt, &xr);
      const uint32_t* xtype = xt ? m.Def(xd[xt]) : nullptr;
      if (!xtype || (xtype[0] & 0xFFFF) != kOpTypeInt || xtype[2] != 32) {  // a 32-bit integer index only
        result.refuse |= kNdAfRefuseChainForm;
        return result;
      }
      if (xd[xt] != uint_t) {
        const uint32_t xu = e.Id();
        Editor::Emit(out, kOpBitcast, {uint_t, xu, x});
        x = xu;
      }
      const uint32_t tc = e.Id(), lt = e.Id(), xi = e.Id(), ni = e.Id(), np = e.Id(), tn = e.Id(), lt4 = e.Id();
      // The original read (same pointer, same memory operands), then the record read.
      out.push_back(m.insts[i].count << 16 | kOpLoad);
      out.push_back(w[1]);
      out.push_back(tc);
      out.insert(out.end(), w + 3, w + m.insts[i].count);
      Editor::Emit(out, kOpULessThan, {bool_t, lt, x, c12});
      Editor::Emit(out, kOpSelect, {uint_t, xi, lt, x, c0});
      if (slim) {  // (block, 2, k, xi): slot xi = c_xi, xi < 12 <= R
        Editor::Emit(out, kOpAccessChain, {element_pointer, np, block, e.UintConstant(2), base_of.at(d->second.function), xi});
      } else {
        Editor::Emit(out, kOpIAdd, {uint_t, ni, base_of.at(d->second.function), xi});  // slot r = r (c0..c11)
        Editor::Emit(out, kOpAccessChain, {element_pointer, np, block, c1, ni});
      }
      Editor::Emit(out, kOpLoad, {w[1], tn, np});
      Editor::Emit(out, kOpCompositeConstruct, {bvec4_t, lt4, lt, lt, lt, lt});
      Editor::Emit(out, kOpSelect, {w[1], w[2], lt4, tn, tc});
      e.replace_inst[i] = std::move(out);
      result.header_chains.push_back(np);
      ++result.redirected_loads;
    }
  }
  result.words = e.Build();
  result.nd_id_variable = nd_id;
  result.instance_variable = instance;
  result.nd_k_variable = nd_k;
  if (slim) {
    result.slim = true;
    result.slim_block = block;
    result.slim_struct = window_struct;
    result.slim_header_member = header_member;
    result.slim_capacity = slim_cap;
  }
  result.ok = true;
  return result;
}

// VS-SLIM prover: checks a slim rewrite (`slim`, from NdAfRewriteVs with family.vs_slim) of the
// final VS `before` structurally. Empty string: proven; else the first violation.
//  1. layout: window struct = the vertex block with members 1 `vec4` (Offset 4096) and 2
//     `vec4[cap][R]` (Offset 4112, ArrayStride R * 16, inner ArrayStride 16), cap =
//     NdAfWindowCapacity(R), 4112 + cap R 16 <= 65536 (or { vec4 } at 4096 without a block);
//  2. every function's k = UMin(d, UMin(hx, cap - 1)) (or the Select form) with d = (nd_id +
//     InstanceIndex) - 65536, nd_id the Input at L_id, InstanceIndex the built-in, hx = bits of
//     component 0 of the header member's load; defined in that function;
//  3. every chain on the window block is one of: (block, 0, x) -- an id the input has with the same
//     operands (registers outside L_vs, untouched); (block, header) of a k definition;
//     (block, 2, k_f, s) with k_f the k of its own function and either s a constant = slot(r) where
//     the input defines this very id as (block, 0, r), r < 12, or (SH3) s = Select(x < 12, x, 0)
//     bound (3a) to one input load L of a dynamic chain (block, 0, x): L becomes Select((x <
//     12).xxxx, load (block, 2, k_f, s), load (block, 0, x)) with the same lt, and no other load of
//     a dynamic chain is left;
//  4. every input chain (block, 0, r), r < 12 constant, is rewritten (none reads the bank).
// With 1-4 the bytes each load reads are those of the flat rewrite for the same k (address
// 4112 + 16 (k R + s) = 4096 + 16 (1 + k R + s)), and k is the flat k for hx <= cap - 1.
inline std::string NdAfProveVsSlim(const std::vector<uint32_t>& before, const NdAfModuleInfo& info,
                                   const NdAfFamily& family, const NdAfRewriteResult& slim) {
  using namespace nd_af_spv;
  if (!slim.ok || !slim.slim) return "not a slim rewrite";
  const Module b = Parse(before), m = Parse(slim.words);
  if (!b.ok || !m.ok) return "parse";
  const uint32_t R = family.registers, cap = NdAfWindowCapacity(R);
  if (slim.slim_capacity != cap || cap == 0 || R < kNdAfVsRegisters) return "capacity";
  if (kNdAfWindowOffset + 16 + uint64_t(cap) * R * 16 > kNdAfWindowBytes) return "window size";
  const uint32_t block = slim.slim_block, hdr = slim.slim_header_member;
  const bool has_block = info.block_var[0] != 0;
  if (!block || (has_block && (block != info.block_var[0] || hdr != 1)) || (!has_block && hdr != 0))
    return "block";
  // 1. Layout.
  const auto constant = [&](uint32_t id, uint64_t* v) { return FoldConstant(m, id, v); };
  const auto member_offset = [&](uint32_t st, uint32_t member, uint32_t* off) {
    for (uint32_t i = 0; i < m.insts.size(); ++i) {
      const uint32_t* w = m.W(i);
      if (m.insts[i].op == kOpMemberDecorate && m.insts[i].count >= 5 && w[1] == st && w[2] == member &&
          w[3] == kDecorationOffset) {
        *off = w[4];
        return true;
      }
    }
    return false;
  };
  uint32_t storage = 0, pointee = 0;
  if (!m.VariableInfo(block, &storage, &pointee) || storage != kStorageUniform || pointee != slim.slim_struct)
    return "block variable";
  {
    uint32_t set = UINT32_MAX, binding = UINT32_MAX;
    if (!m.Decoration(block, kDecorationDescriptorSet, &set) || set != kNdAfSet ||
        !m.Decoration(block, kDecorationBinding, &binding) || binding != 0)
      return "block binding";
  }
  const uint32_t* st = m.Def(slim.slim_struct);
  if (!st || (st[0] & 0xFFFF) != kOpTypeStruct) return "struct";
  const uint32_t members = (st[0] >> 16) - 2;
  uint32_t off = 0;
  if (has_block) {
    const uint32_t* st0 = b.Def(info.block_struct[0]);
    if (!st0 || members != (st0[0] >> 16) - 2 + 2 || members != 3) return "struct members";
    if (st[2] != st0[2]) return "bank member";
    if (st[3] != info.vec4_type) return "header type";
    if (!member_offset(slim.slim_struct, 1, &off) || off != kNdAfWindowOffset) return "header offset";
    if (!member_offset(slim.slim_struct, 2, &off) || off != kNdAfWindowOffset + 16) return "record offset";
    const uint32_t* outer = m.Def(st[4]);
    if (!outer || (outer[0] & 0xFFFF) != kOpTypeArray) return "record type";
    uint64_t n = 0;
    uint32_t stride = 0;
    if (!constant(outer[3], &n) || n != cap) return "record length";
    if (!m.Decoration(st[4], kDecorationArrayStride, &stride) || stride != R * 16) return "record stride";
    const uint32_t* inner = m.Def(outer[2]);
    if (!inner || (inner[0] & 0xFFFF) != kOpTypeArray || inner[2] != info.vec4_type) return "slot type";
    if (!constant(inner[3], &n) || n != R) return "slot length";
    if (!m.Decoration(outer[2], kDecorationArrayStride, &stride) || stride != 16) return "slot stride";
  } else {
    if (members != 1 || st[2] != info.vec4_type) return "struct members";
    if (!member_offset(slim.slim_struct, 0, &off) || off != kNdAfWindowOffset) return "header offset";
  }
  // Function of every instruction (rewritten and input module).
  const auto functions_of = [](const Module& mod) {
    std::vector<uint32_t> fn(mod.insts.size(), 0);
    uint32_t f = 0;
    for (uint32_t i = 0; i < mod.insts.size(); ++i) {
      if (mod.insts[i].op == kOpFunction) f = mod.W(i)[2];
      fn[i] = f;
      if (mod.insts[i].op == kOpFunctionEnd) f = 0;
    }
    return fn;
  };
  const std::vector<uint32_t> fn_of = functions_of(m), b_fn_of = functions_of(b);
  const auto def_fn = [&](uint32_t id) -> uint32_t {
    const auto it = m.def.find(id);
    return it == m.def.end() ? 0 : fn_of[it->second];
  };
  // Result type of a window chain: Uniform pointer to vec4.
  const auto vec4_pointer = [&](uint32_t type) {
    const uint32_t* p = m.Def(type);
    return p && (p[0] & 0xFFFF) == kOpTypePointer && p[2] == kStorageUniform && p[3] == info.vec4_type;
  };
  // 2. k definitions.
  std::unordered_map<uint32_t, uint32_t> k_of;  // function -> k
  std::unordered_set<uint32_t> header_chain_ids;
  uint64_t v = 0;
  const auto is_load_of = [&](uint32_t id, uint32_t variable) {
    const uint32_t* w = m.Def(id);
    return w && (w[0] & 0xFFFF) == kOpLoad && w[3] == variable;
  };
  uint32_t loc = UINT32_MAX, builtin = UINT32_MAX;
  if (!m.Decoration(slim.nd_id_variable, kDecorationLocation, &loc) || loc != family.location_id) return "nd_id location";
  if (!m.Decoration(slim.instance_variable, kDecorationBuiltIn, &builtin) || builtin != kBuiltInInstanceIndex)
    return "instance built-in";
  // umin(a, b) as GLSL UMin or Select(ULessThan(a, b), a, b): operands (a, b).
  const auto umin_of = [&](uint32_t id, uint32_t* a, uint32_t* bb) {
    const uint32_t* w = m.Def(id);
    if (!w) return false;
    const uint16_t op = uint16_t(w[0] & 0xFFFF);
    if (op == kOpExtInst && (w[0] >> 16) == 7 && w[3] == m.glsl_import && m.glsl_import && w[4] == 38) {
      *a = w[5];
      *bb = w[6];
      return true;
    }
    if (op == kOpSelect && (w[0] >> 16) == 6) {
      const uint32_t* c = m.Def(w[3]);
      if (!c || (c[0] & 0xFFFF) != kOpULessThan || c[3] != w[4] || c[4] != w[5]) return false;
      *a = w[4];
      *bb = w[5];
      return true;
    }
    return false;
  };
  for (const auto& [function, k] : slim.slim_k) {
    if (def_fn(k) != function) return "k function";
    uint32_t d = 0, hc = 0, hxu = 0, capm1 = 0;
    if (!umin_of(k, &d, &hc) || !umin_of(hc, &hxu, &capm1)) return "k form";
    if (!constant(capm1, &v) || v != cap - 1) return "k cap";
    const uint32_t* dw = m.Def(d);
    if (!dw || (dw[0] & 0xFFFF) != kOpISub || !constant(dw[4], &v) || v != kNdAfInstanceBias) return "d form";
    const uint32_t* sw = m.Def(dw[3]);
    if (!sw || (sw[0] & 0xFFFF) != kOpIAdd) return "d sum";
    if (!((is_load_of(sw[3], slim.nd_id_variable) && is_load_of(sw[4], slim.instance_variable)) ||
          (is_load_of(sw[4], slim.nd_id_variable) && is_load_of(sw[3], slim.instance_variable))))
      return "d operands";
    const uint32_t* bc = m.Def(hxu);
    if (!bc || (bc[0] & 0xFFFF) != kOpBitcast) return "hx bitcast";
    const uint32_t* ex = m.Def(bc[3]);
    if (!ex || (ex[0] & 0xFFFF) != kOpCompositeExtract || (ex[0] >> 16) != 5 || ex[4] != 0) return "hx extract";
    const uint32_t* ld = m.Def(ex[3]);
    if (!ld || (ld[0] & 0xFFFF) != kOpLoad) return "hx load";
    const uint32_t* hp = m.Def(ld[3]);
    if (!hp || (hp[0] & 0xFFFF) != kOpAccessChain || (hp[0] >> 16) != 5 || hp[3] != block ||
        !constant(hp[4], &v) || v != hdr)
      return "header chain";
    header_chain_ids.insert(ld[3]);
    k_of[function] = k;
  }
  // 3a. SH3 redirects bound to their dynamic chain: every input load L = OpLoad C of a dynamic vertex
  // chain C = (block, 0, x) is, in the slim module, the very id
  //     L = Select(lt4, tn, tc), lt4 = (lt, lt, lt, lt), lt = ULessThan(xu, 12), xu = x or Bitcast(x),
  //     tc = OpLoad C, tn = OpLoad np, np = (block, 2, k_f, Select(lt, xu, 0)), k_f of C's function,
  // and no other load of C remains (the record chains np are the only dynamic-slot chains allowed).
  std::unordered_set<uint32_t> redirect_np, redirect_tc;
  if (family.redirect_m0) {
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> dyn;  // C -> (function, x)
    for (const NdAfChain& c : info.chains)
      if (c.bank == 0 && c.reg == UINT32_MAX) dyn[b.W(c.inst)[2]] = {c.function, b.W(c.inst)[5]};
    const auto op_of = [&](const uint32_t* w) { return w ? uint16_t(w[0] & 0xFFFF) : uint16_t(0); };
    for (uint32_t i = 0; i < b.insts.size(); ++i) {
      if (b.insts[i].op != kOpLoad || b.insts[i].count < 4) continue;
      const uint32_t* bw = b.W(i);
      const auto d = dyn.find(bw[3]);
      if (d == dyn.end()) continue;
      const std::string at = " %" + std::to_string(bw[2]);
      const uint32_t* s = m.Def(bw[2]);
      if (op_of(s) != kOpSelect || (s[0] >> 16) != 6 || s[1] != bw[1]) return "redirect result" + at;
      const uint32_t* l4 = m.Def(s[3]);
      if (op_of(l4) != kOpCompositeConstruct || (l4[0] >> 16) != 7 || l4[3] != l4[4] || l4[3] != l4[5] ||
          l4[3] != l4[6])
        return "redirect condition" + at;
      const uint32_t* lt = m.Def(l4[3]);
      if (op_of(lt) != kOpULessThan || !constant(lt[4], &v) || v != kNdAfVsRegisters) return "redirect compare" + at;
      const uint32_t xu = lt[3], x = d->second.second;
      if (xu != x) {
        const uint32_t* bc = m.Def(xu);
        if (op_of(bc) != kOpBitcast || bc[1] != info.uint_type || bc[3] != x) return "redirect index" + at;
      }
      const uint32_t* tc = m.Def(s[5]);
      if (op_of(tc) != kOpLoad || tc[3] != bw[3] || tc[1] != bw[1] || (tc[0] >> 16) != (bw[0] >> 16))
        return "redirect bank load" + at;
      const uint32_t* tn = m.Def(s[4]);
      if (op_of(tn) != kOpLoad || tn[1] != bw[1]) return "redirect record load" + at;
      const uint32_t* np = m.Def(tn[3]);
      const auto kf = k_of.find(d->second.first);
      if ((op_of(np) != kOpAccessChain && op_of(np) != kOpInBoundsAccessChain) || (np[0] >> 16) != 7 ||
          np[3] != block || !constant(np[4], &v) || v != 2 || kf == k_of.end() || np[5] != kf->second ||
          def_fn(tn[3]) != d->second.first)
        return "redirect record chain" + at;
      const uint32_t* xi = m.Def(np[6]);
      if (op_of(xi) != kOpSelect || xi[3] != l4[3] || xi[4] != xu || !constant(xi[5], &v) || v != 0)
        return "redirect select" + at;
      redirect_np.insert(tn[3]);
      redirect_tc.insert(s[5]);
    }
    for (uint32_t i = 0; i < m.insts.size(); ++i)
      if (m.insts[i].op == kOpLoad && m.insts[i].count >= 4 && dyn.count(m.W(i)[3]) && !redirect_tc.count(m.W(i)[2]))
        return "dynamic load %" + std::to_string(m.W(i)[2]) + " not redirected";
  }
  // 3. Chains on the window block.
  std::unordered_map<uint32_t, uint32_t> reg_of(slim.chains.begin(), slim.chains.end());
  std::unordered_set<uint32_t> rewritten_seen;
  const auto stock_chain = [&](uint32_t id, uint32_t* reg) {  // the input's (block, 0, r) of `id`
    const uint32_t* w = b.Def(id);
    if (!w) return false;
    const uint16_t op = uint16_t(w[0] & 0xFFFF);
    if ((op != kOpAccessChain && op != kOpInBoundsAccessChain) || (w[0] >> 16) != 6 || w[3] != info.block_var[0])
      return false;
    uint64_t zero = 1, r = 0;
    if (!FoldConstant(b, w[4], &zero) || zero != 0) return false;
    *reg = FoldConstant(b, w[5], &r) ? uint32_t(r) : UINT32_MAX;
    return true;
  };
  for (uint32_t i = 0; i < m.insts.size(); ++i) {
    const uint16_t op = m.insts[i].op;
    if (op != kOpAccessChain && op != kOpInBoundsAccessChain) continue;
    const uint32_t* w = m.W(i);
    const uint32_t count = m.insts[i].count;
    if (count < 4 || w[3] != block) continue;
    if (count < 5 || !constant(w[4], &v)) return "chain member %" + std::to_string(w[2]);
    if (has_block && v == 0) {  // a bank read outside L_vs: the input's chain, unchanged
      uint32_t reg = 0;
      const uint32_t* bw = b.Def(w[2]);
      if (!stock_chain(w[2], &reg) || !bw || (bw[0] >> 16) != count || !std::equal(w + 1, w + count, bw + 1))
        return "bank chain %" + std::to_string(w[2]);
      if (reg < kNdAfVsRegisters) return "c" + std::to_string(reg) + " still read from the bank";
      continue;
    }
    if (!vec4_pointer(w[1])) return "chain type %" + std::to_string(w[2]);
    if (v == hdr && count == 5) {
      if (!header_chain_ids.count(w[2])) return "header chain %" + std::to_string(w[2]);
      continue;
    }
    if (!has_block || v != 2 || count != 7) return "chain form %" + std::to_string(w[2]);
    const auto kf = k_of.find(fn_of[i]);
    if (kf == k_of.end() || w[5] != kf->second) return "chain k %" + std::to_string(w[2]);
    uint64_t s = 0;
    if (constant(w[6], &s)) {
      const auto r = reg_of.find(w[2]);
      uint32_t reg = 0;
      if (r == reg_of.end() || !stock_chain(w[2], &reg) || reg != r->second || reg >= kNdAfVsRegisters)
        return "record chain %" + std::to_string(w[2]) + " is not an input c0..c11 chain";
      if (family.slot_of[0][reg] < 0 || s != uint64_t(family.slot_of[0][reg]) || s >= R)
        return "record chain %" + std::to_string(w[2]) + " slot";
      if (!b.def.count(w[2]) || fn_of[i] != b_fn_of[b.def.at(w[2])])
        return "record chain %" + std::to_string(w[2]) + " moved";
      rewritten_seen.insert(w[2]);
      continue;
    }
    // SH3 redirect: s = Select(ULessThan(x, 12), x, 0), slot x = c_x (bound to its chain in 3a).
    if (!family.redirect_m0) return "dynamic slot without redirect %" + std::to_string(w[2]);
    if (!redirect_np.count(w[2])) return "record chain %" + std::to_string(w[2]) + " is no bound redirect";
    for (uint32_t r = 0; r < kNdAfVsRegisters; ++r)
      if (family.slot_of[0][r] != int32_t(r)) return "redirect slot map";
    const uint32_t* sel = m.Def(w[6]);
    if (!sel || (sel[0] & 0xFFFF) != kOpSelect || !constant(sel[5], &v) || v != 0) return "redirect select";
    const uint32_t* lt = m.Def(sel[3]);
    if (!lt || (lt[0] & 0xFFFF) != kOpULessThan || lt[3] != sel[4] || !constant(lt[4], &v) || v != kNdAfVsRegisters)
      return "redirect compare";
  }
  // 4. Every input c0..c11 chain is rewritten.
  for (const NdAfChain& c : info.chains) {
    if (c.bank != 0 || c.reg >= kNdAfVsRegisters) continue;
    if (!rewritten_seen.count(b.W(c.inst)[2])) return "c" + std::to_string(c.reg) + " chain not rewritten";
  }
  // nd_k (PS record): the entry function stores its k.
  if (slim.nd_k_variable) {
    const auto ke = k_of.find(m.entry_function);
    bool stored = false;
    for (uint32_t i = 0; i < m.insts.size() && ke != k_of.end(); ++i)
      if (m.insts[i].op == kOpStore && m.W(i)[1] == slim.nd_k_variable)
        stored = m.W(i)[2] == ke->second && fn_of[i] == m.entry_function && !stored;
    if (!stored) return "nd_k store";
  }
  return {};
}

// Audit helper: the rewritten module with every record chain mapped back to (block, 0, r)
// -- what the stereo classifier must see as the same module it saw before.
inline std::vector<uint32_t> NdAfMapBackChains(const std::vector<uint32_t>& words,
                                               const std::vector<std::pair<uint32_t, uint32_t>>& chains,
                                               const std::vector<uint32_t>& header_chains,
                                               uint32_t uint_type) {
  using namespace nd_af_spv;
  const Module m = Parse(words);
  if (!m.ok) return words;
  Editor e(m);
  e.uint_type = uint_type;
  std::unordered_map<uint32_t, uint32_t> reg_of(chains.begin(), chains.end());
  // The header read is no guest register: c255 is neither a projection register (c0..c11)
  // nor c15, the only registers the stereo classifier looks at.
  for (uint32_t id : header_chains) reg_of[id] = 255;
  const uint32_t c0 = e.UintConstant(0);
  for (uint32_t i = 0; i < m.insts.size(); ++i) {
    const uint32_t* w = m.W(i);
    // 6 words: (block, 1, index); VS-SLIM: 5 (block, header) and 7 (block, 2, k, slot).
    if ((m.insts[i].op != kOpAccessChain && m.insts[i].op != kOpInBoundsAccessChain) ||
        m.insts[i].count < 5 || m.insts[i].count > 7)
      continue;
    const auto r = reg_of.find(w[2]);
    if (r == reg_of.end()) continue;
    std::vector<uint32_t> chain;
    Editor::Emit(chain, m.insts[i].op, {w[1], w[2], w[3], c0, e.UintConstant(r->second)});
    e.replace_inst[i] = std::move(chain);
  }
  return e.Build();
}

}  // namespace rex::graphics::gta4_native
