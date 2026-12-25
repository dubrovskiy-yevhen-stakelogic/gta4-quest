// Q3S VRSCOV mode 3 (Quest 3S): the coarse-fragment sample mask.
// Std only: graphics_system.cpp (debug.gta4.q3s_vrscov 3: the twin modules, the pipeline decision), host tests
// (quest/q3svrs/tests). Doc:
//
// Cause. The Xenos alpha-to-mask emulation (tools/XenosRecomp/XenosRecomp/shader_common.h ComputeXenosAlphaToMask,
// emitted as `output.oMask = ...`, SV_Coverage -> BuiltIn SampleMask) returns, at 1 sample, bit 0 = "this pixel
// passes" (or 0xFFFFFFFF with alpha-to-mask off). Under a foveation rate map a coarse 2x2 / 4x4 fragment has one
// shader invocation and bit i of its SampleMask is pixel i of the block: the block kept 1 pixel in 4 / 16, the
// foliage vanished outside the 1x1 disc. therefore keeps every coverage pipeline 1x1.
//
// The rewrite. In a fragment module every value v stored to the SampleMask output becomes
//     -(v & 1)        (OpSNegate(OpBitwiseAnd(v, 1)) in the element's integer type)
// = all bits set when bit 0 is set, else 0. In a 1x1 fragment of a 1-sample target only bit 0 counts, so there the
// result is the same bit for bit (0 -> 0, 1 -> all, all -> all); in a coarse fragment the whole block follows the
// block's one decision (a thresholded cut-out; nothing vanishes). It is NOT the same for a 2 / 4 sample target
// (there bits 1..3 are other samples): the caller uses the rewritten module only in pipelines with 1 sample.
//
// The module is recognised or refused whole (never half rewritten). Recognised form = what DXC emits for every
// XenosRecomp pixel module (all 706 late modules of the shader cache):
//     OpDecorate %mask BuiltIn SampleMask            exactly one, no member / group form
//     %mask = OpVariable %_ptr_Output__arr_T_1 Output       T = a 32-bit integer, array length constant 1
//     %p = OpAccessChain %_ptr_Output_T %mask %zero         (or OpInBoundsAccessChain) one index, a 32-bit constant 0
//     OpStore %p %v                                          3 words (no memory access operand)
// Every other use of %mask or of a %p (a load, a copy, a call argument, a whole-array store, a second decoration,
// a debug name is fine) refuses the module. Uses are found by scanning operand words: literal operands of the
// instructions that have them are skipped by position (IsLiteralOperand), an unknown instruction counts every
// operand as an id - a literal that happens to equal %mask / %p can refuse a module, never accept one.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <functional>
#include <type_traits>
#include <utility>
#include <unordered_map>
#include <vector>

namespace q3svrs {

enum A2cWhy : uint32_t {
  kA2cOk = 0,
  kA2cHeader,     // not a SPIR-V module (size, magic, id bound, schema)
  kA2cStream,     // an instruction with a zero / overrunning word count, an id outside the bound, no function
  kA2cEntry,      // not exactly one entry point, or it is not a Fragment one
  kA2cNoMask,     // no BuiltIn SampleMask decoration
  kA2cManyMasks,  // more than one, or a member decoration
  kA2cVariable,   // the decorated id is not one Output OpVariable of T[1], T a 32-bit integer; or decorated twice
  kA2cUse,        // the variable is used by something other than an access chain to element 0
  kA2cChainUse,   // an element pointer is used by something other than a 3-word OpStore through it
  kA2cNoStore,    // nothing is stored
  kA2cBound,      // more ids than words (not a dense module), or the new ids do not fit
  kA2cWhyCount
};
inline constexpr const char* kA2cWhyName[kA2cWhyCount] = {"ok",       "header", "stream",   "entry",   "nomask", "manymasks",
                                                          "variable", "use",    "chainuse", "nostore", "bound"};

struct A2cResult {
  A2cWhy why = kA2cHeader;
  uint32_t stores = 0;          // stores rewritten
  std::vector<uint32_t> words;  // the rewritten module (empty unless kA2cOk)
};

namespace a2c_detail {
inline constexpr uint32_t kMagic = 0x07230203u, kMaxBound = 0x3FFFFFu;  // (the universal id limit)
enum : uint32_t {
  kOpUndef = 1, kOpSourceContinued = 2, kOpSource = 3, kOpSourceExtension = 4, kOpName = 5, kOpMemberName = 6,
  kOpString = 7, kOpLine = 8, kOpExtension = 10, kOpExtInstImport = 11, kOpExtInst = 12, kOpMemoryModel = 14,
  kOpEntryPoint = 15, kOpExecutionMode = 16, kOpCapability = 17, kOpTypeVoid = 19, kOpTypeInt = 21, kOpTypeArray = 28,
  kOpTypePointer = 32, kOpTypeForwardPointer = 39, kOpConstantTrue = 41, kOpConstant = 43, kOpSpecConstantOp = 52,
  kOpFunction = 54, kOpVariable = 59, kOpLoad = 61, kOpStore = 62, kOpCopyMemory = 63, kOpCopyMemorySized = 64,
  kOpAccessChain = 65, kOpInBoundsAccessChain = 66, kOpArrayLength = 68, kOpDecorate = 71, kOpMemberDecorate = 72,
  kOpVectorShuffle = 79, kOpCompositeExtract = 81, kOpCompositeInsert = 82, kOpSNegate = 126, kOpBitwiseAnd = 199,
  kOpLoopMerge = 246, kOpSelectionMerge = 247, kOpBranchConditional = 250, kOpSwitch = 251, kOpLifetimeStart = 256,
  kOpLifetimeStop = 257, kOpNoLine = 317, kOpModuleProcessed = 330,
};
inline constexpr uint32_t kDecorationBuiltIn = 11, kBuiltInSampleMask = 20, kStorageOutput = 3, kModelFragment = 4;

// Is word `k` (1 = the first operand) of an instruction inside a function body a literal for sure? (SPIR-V 1.6,
// unified1 grammar.) Everything not listed counts as an id.
inline bool IsLiteralOperand(uint32_t op, uint32_t k) {
  switch (op) {
    case kOpExtInst: return k == 4;                     // type, result, set, INSTRUCTION, ids
    case kOpLoad: return k >= 4;                        // type, result, pointer, MEMORY ACCESS
    case kOpStore: case kOpCopyMemory: return k >= 3;   // pointer, object / target, source; MEMORY ACCESS
    case kOpCopyMemorySized: return k >= 4;             // target, source, size, MEMORY ACCESS
    case kOpVariable: case kOpFunction: return k == 3;  // type, result, STORAGE CLASS / FUNCTION CONTROL, id
    case kOpCompositeExtract: return k >= 4;            // type, result, composite, INDEXES
    case kOpCompositeInsert: case kOpVectorShuffle: return k >= 5;  // type, result, id, id, INDEXES / COMPONENTS
    case kOpArrayLength: return k == 4;                 // type, result, structure, MEMBER
    case kOpSelectionMerge: case kOpLifetimeStart: case kOpLifetimeStop: return k == 2;  // id, CONTROL / SIZE
    case kOpLoopMerge: return k >= 3;                   // merge, continue, CONTROL, parameters
    case kOpBranchConditional: return k >= 4;           // condition, true, false, WEIGHTS
    case kOpSwitch: return k >= 3;                      // selector, default, (LITERAL, label)*: labels are no pointers
    case kOpLine: return k >= 2;                        // file, LINE, COLUMN
    // image instructions: the IMAGE OPERANDS mask (the ids after it are counted)
    case 87: case 88: case 91: case 92: case 95: case 98:        // Sample{Implicit,Explicit}Lod, Proj*, Fetch, Read
    case 305: case 306: case 309: case 310: case 313: case 320:  // their sparse forms
      return k == 5;
    case 89: case 90: case 93: case 94: case 96: case 97:        // SampleDref*, ProjDref*, Gather, DrefGather
    case 307: case 308: case 311: case 312: case 314: case 315:
      return k == 6;
    case 99: return k == 4;                             // ImageWrite: image, coordinate, texel, MASK
    default: return false;
  }
}
// Module-level instructions that cannot refer to a variable or to a pointer made in a function: debug text,
// modes, types, constants. (OpName / OpDecorate / OpEntryPoint / OpVariable are handled by the caller; anything
// else at module level - a decoration group, OpDecorateId, a non-semantic OpExtInst - counts every operand.)
inline bool IsModuleLevelInert(uint32_t op) {
  return op == kOpUndef || op == kOpSourceContinued || op == kOpSource || op == kOpSourceExtension ||
         op == kOpMemberName || op == kOpString || op == kOpLine || op == kOpExtension || op == kOpExtInstImport ||
         op == kOpMemoryModel || op == kOpExecutionMode || op == kOpCapability ||
         (op >= kOpTypeVoid && op <= kOpTypeForwardPointer) || (op >= kOpConstantTrue && op <= kOpSpecConstantOp) ||
         op == kOpMemberDecorate || op == kOpNoLine || op == kOpModuleProcessed;
}
}  // namespace a2c_detail

// `count` 32-bit words of a module (host byte order). The input is never modified.
inline A2cResult A2cCoarseRewrite(const uint32_t* in, size_t count) {
  using namespace a2c_detail;
  A2cResult result;
  const auto refuse = [&result](A2cWhy why) {
    result.why = why;  // (nothing is emitted before the last check: no stores, no words)
    return result;
  };
  if (!in || count < 6 || count > 0x10000000u || in[0] != kMagic || in[3] < 2 || in[3] > kMaxBound || in[4] != 0)
    return refuse(kA2cHeader);
  const uint32_t bound = in[3];
  if (bound > count) return refuse(kA2cBound);  // (ids are dense in every real module; the tables below are per id)

  // Pass 1: the stream, the entry point, the decoration, the first function.
  uint32_t entries = 0, masks = 0, mask = 0;
  size_t first_function = 0;
  bool fragment = false, member_mask = false;
  for (size_t i = 5; i < count;) {
    const uint32_t wc = in[i] >> 16, op = in[i] & 0xFFFFu;
    if (!wc || wc > count - i) return refuse(kA2cStream);
    const uint32_t* w = in + i;
    if (op == kOpEntryPoint) {
      if (wc < 4) return refuse(kA2cStream);
      ++entries;
      fragment = w[1] == kModelFragment;
    } else if (op == kOpDecorate && wc >= 4 && w[2] == kDecorationBuiltIn && w[3] == kBuiltInSampleMask) {
      ++masks;
      mask = w[1];
    } else if (op == kOpMemberDecorate && wc >= 5 && w[3] == kDecorationBuiltIn && w[4] == kBuiltInSampleMask) {
      member_mask = true;
    } else if (op == kOpFunction && !first_function) {
      first_function = i;
    }
    i += wc;
  }
  if (entries != 1 || !fragment) return refuse(kA2cEntry);
  if (member_mask || masks > 1) return refuse(kA2cManyMasks);
  if (!masks) return refuse(kA2cNoMask);
  if (!first_function) return refuse(kA2cStream);
  if (!mask || mask >= bound) return refuse(kA2cStream);

  // Pass 2 (module level): the variable and its type; nothing else may name it.
  // The definitions the type check needs, by result id (0 = not seen).
  struct Def {
    uint32_t op = 0, a = 0, b = 0, wc = 0;  // TypeInt: width, sign; TypeArray: element, length; TypePointer: class, type;
  };                                        // Constant: type, value (wc 4); Variable: type, class
  std::vector<Def> defs(bound);
  uint32_t variables = 0;
  for (size_t i = 5; i < first_function;) {
    const uint32_t wc = in[i] >> 16, op = in[i] & 0xFFFFu;
    const uint32_t* w = in + i;
    i += wc;
    if (op == kOpTypeInt || op == kOpTypeArray || op == kOpTypePointer) {
      if (wc < 3 || !w[1] || w[1] >= bound) return refuse(kA2cStream);
      if (wc == 4) defs[w[1]] = {op, w[2], w[3], wc};
      continue;
    }
    if (op == kOpConstant) {
      if (wc < 4 || !w[2] || w[2] >= bound) return refuse(kA2cStream);
      defs[w[2]] = {op, w[1], w[3], wc};
      continue;
    }
    if (op == kOpVariable) {
      if (wc < 4 || !w[2] || w[2] >= bound) return refuse(kA2cStream);
      if (w[2] == mask) {
        ++variables;
        if (wc != 4) return refuse(kA2cVariable);  // (an initializer)
        defs[mask] = {op, w[1], w[3], wc};
      } else if (wc > 4 && w[4] == mask) {
        return refuse(kA2cUse);
      }
      continue;
    }
    if (op == kOpName) continue;  // (a debug name of anything)
    if (op == kOpEntryPoint) continue;  // (its interface lists the variable)
    if (op == kOpDecorate) {
      if (wc >= 2 && w[1] == mask && !(wc == 4 && w[2] == kDecorationBuiltIn && w[3] == kBuiltInSampleMask))
        return refuse(kA2cVariable);  // (a second decoration of the variable)
      continue;  // (the other words are literals: OpDecorateId is another instruction)
    }
    if (IsModuleLevelInert(op)) continue;
    for (uint32_t k = 1; k < wc; ++k)
      if (w[k] == mask) return refuse(kA2cUse);
  }
  if (variables != 1) return refuse(kA2cVariable);
  const auto def = [&](uint32_t id) { return id && id < bound ? defs[id] : Def{}; };
  const Def variable = def(mask);
  const Def pointer = def(variable.a);
  if (variable.b != kStorageOutput || pointer.op != kOpTypePointer || pointer.a != kStorageOutput)
    return refuse(kA2cVariable);
  const Def array = def(pointer.b);
  if (array.op != kOpTypeArray) return refuse(kA2cVariable);
  const uint32_t element = array.a;
  const Def element_type = def(element), length = def(array.b);
  if (element_type.op != kOpTypeInt || element_type.a != 32 || length.op != kOpConstant || length.wc != 4 ||
      length.b != 1 || def(length.a).op != kOpTypeInt || def(length.a).a != 32)
    return refuse(kA2cVariable);

  // Pass 3 (functions): the element pointers, then every use of the variable and of them.
  std::vector<uint8_t> chain(bound, 0);
  uint32_t chains = 0;
  for (size_t i = first_function; i < count;) {
    const uint32_t wc = in[i] >> 16, op = in[i] & 0xFFFFu;
    const uint32_t* w = in + i;
    i += wc;
    if ((op != kOpAccessChain && op != kOpInBoundsAccessChain) || wc < 4 || w[3] != mask) continue;
    if (wc != 5 || !w[2] || w[2] >= bound || w[2] == mask || chain[w[2]]) return refuse(kA2cUse);
    const Def type = def(w[1]), index = def(w[4]);
    if (type.op != kOpTypePointer || type.a != kStorageOutput || type.b != element || index.op != kOpConstant ||
        index.wc != 4 || index.b != 0 || def(index.a).op != kOpTypeInt || def(index.a).a != 32)
      return refuse(kA2cUse);
    chain[w[2]] = 1;
    ++chains;
  }
  std::vector<size_t> stores;  // word offsets of the stores to rewrite, ascending
  for (size_t i = first_function; i < count;) {
    const uint32_t wc = in[i] >> 16, op = in[i] & 0xFFFFu;
    const uint32_t* w = in + i;
    const size_t at = i;
    i += wc;
    const bool own_chain = (op == kOpAccessChain || op == kOpInBoundsAccessChain) && wc == 5 && w[3] == mask;
    const bool own_store = op == kOpStore && wc >= 3 && w[1] < bound && chain[w[1]];
    if (own_store) {
      if (wc != 3 || w[2] == mask || (w[2] < bound && chain[w[2]])) return refuse(kA2cChainUse);
      stores.push_back(at);
      continue;
    }
    for (uint32_t k = 1; k < wc; ++k) {
      if (IsLiteralOperand(op, k)) continue;
      if (w[k] == mask && !(own_chain && k == 3)) return refuse(kA2cUse);
      if (w[k] < bound && chain[w[k]] && !(own_chain && k == 2)) return refuse(kA2cChainUse);
    }
  }
  // (module level again: a pointer made in a function can only be named there)
  for (size_t i = 5; i < first_function && chains;) {
    const uint32_t wc = in[i] >> 16, op = in[i] & 0xFFFFu;
    const uint32_t* w = in + i;
    i += wc;
    if (op == kOpName || op == kOpEntryPoint || op == kOpVariable || IsModuleLevelInert(op)) continue;
    if (op == kOpDecorate) {
      if (wc >= 2 && w[1] < bound && chain[w[1]]) return refuse(kA2cChainUse);
      continue;
    }
    for (uint32_t k = 1; k < wc; ++k)
      if (w[k] < bound && chain[w[k]]) return refuse(kA2cChainUse);
  }
  if (stores.empty()) return refuse(kA2cNoStore);
  if (stores.size() > (kMaxBound - bound) / 2 || bound + 1 + 2 * stores.size() > kMaxBound) return refuse(kA2cBound);

  // Emit: the constant 1 of the element type before the first function; before each store
  //   %a = OpBitwiseAnd %T %v %one ; %b = OpSNegate %T %a ; OpStore %p %b
  const uint32_t one = bound;
  uint32_t next = bound + 1;
  auto& out = result.words;
  out.reserve(count + 4 + 9 * stores.size());
  out.assign(in, in + first_function);
  out.insert(out.end(), {uint32_t(4) << 16 | kOpConstant, element, one, 1u});
  size_t from = first_function;
  for (const size_t at : stores) {
    out.insert(out.end(), in + from, in + at);
    const uint32_t pointer_id = in[at + 1], value = in[at + 2], anded = next++, negated = next++;
    out.insert(out.end(), {uint32_t(5) << 16 | kOpBitwiseAnd, element, anded, value, one,
                           uint32_t(4) << 16 | kOpSNegate, element, negated, anded,
                           uint32_t(3) << 16 | kOpStore, pointer_id, negated});
    from = at + 3;
  }
  out.insert(out.end(), in + from, in + count);
  out[3] = next;
  result.why = kA2cOk;
  result.stores = uint32_t(stores.size());
  return result;
}

// ---------------------------------------------------------------------------------------------------------------
// The pipeline decision of debug.gta4.q3s_vrscov (graphics_system.cpp Q3sCoverageKeeps1x1): does a pipeline keep
// the hint (combiner KEEP = 1x1 under the rate map)?
//   coverage = its fragment module is a late one (alpha test and / or alpha-to-mask); a2m = alpha-to-mask enabled
//   in its key; twin = it is created with the rewritten twin of its fragment module (mode 3 only: 1 sample, a twin
//   exists).
//   0: every coverage pipeline. 1: the alpha-to-mask ones. 2 (diagnostic, wrong picture): none.
//   3: the alpha-to-mask ones without a twin.
inline constexpr int kLeverMax = 3;
inline constexpr int ParseLever(int len, const char* text) {
  return text && len == 1 && text[0] >= '1' && text[0] <= '0' + kLeverMax && text[1] == 0 ? text[0] - '0' : 0;
}
inline constexpr bool KeepsOneByOne(int lever, bool coverage, bool a2m, bool twin) {
  if (!coverage) return false;
  if (lever == 1) return a2m;
  if (lever == 2) return false;
  if (lever == 3) return a2m && !twin;
  return true;
}
// May a pipeline be created with its fragment module's twin at all? (Only then is the table asked.)
inline constexpr bool TwinWanted(int lever, bool coverage, bool a2m, bool fragment_stage, bool one_sample) {
  return lever == 3 && coverage && a2m && fragment_stage && one_sample;
}

// ---------------------------------------------------------------------------------------------------------------
// The twins: original module handle -> the module made of its rewritten words. Filled where the late-derived
// pixel modules are created (shader registration, the A-full family thread), read at pipeline creation (recorder,
// replay), emptied when the shader resources go (after every user stopped). Handle = VkShaderModule on the device.
enum A2cKind : uint32_t { kA2cLate = 0, kA2cOverrideLate, kA2cEarlyTest, kA2cMember, kA2cMemberEarlyTest, kA2cKindCount };
inline constexpr const char* kA2cKindName[kA2cKindCount] = {"late", "ovr", "eft", "mem", "memeft"};

struct A2cCounters {
  uint32_t pending = 0, realized = 0;
  uint64_t pending_bytes = 0, pending_words = 0;
  uint32_t modules = 0;                 // modules offered
  uint32_t twins = 0;                   // ... with a twin now
  uint32_t stores = 0;                  // stores rewritten in them
  uint32_t create_failed = 0;           // rewritten, but the device refused the module
  uint32_t duplicates = 0;              // a handle offered twice (never expected)
  uint32_t refused[kA2cWhyCount] = {};  // by reason ([0] unused)
  uint32_t by_kind[kA2cKindCount][2] = {};  // [kind][0] offered, [1] twinned
  uint64_t twin_words = 0;              // SPIR-V words held a second time by the twins
  uint32_t lookups = 0, hits = 0;       // pipelines that asked / got a twin
  uint32_t miss_refused = 0;            // ... asked for a module the rewriter refused (or the device)
  uint32_t miss_unknown = 0;            // ... for a module never offered (colourless, temporal, light variants)
  uint32_t multisampled = 0;            // alpha-to-mask coverage pipelines not asked: more than 1 sample
};

// "modules=.. twins=.. stores=.. words=.. create_failed=.. dup=.. refused=N[why=n ...] kinds[late=t/n ...] lookups=..
//  hit=.. miss_refused=.. miss_unknown=.. ms=.."
inline int A2cFormat(char* text, size_t size, const A2cCounters& c) {
  uint32_t refused = 0;
  for (uint32_t i = 1; i < kA2cWhyCount; ++i) refused += c.refused[i];
  int n = std::snprintf(text, size, "modules=%u twins=%u stores=%u words=%llu create_failed=%u dup=%u refused=%u[",
                        c.modules, c.twins, c.stores, static_cast<unsigned long long>(c.twin_words), c.create_failed,
                        c.duplicates, refused);
  // (each piece is appended only while the text still fits; snprintf terminates what it writes)
  const auto room = [&] { return n >= 0 && size_t(n) < size; };
  const auto grow = [&](int more) { n = more < 0 ? -1 : n + more; };
  bool first = true;
  for (uint32_t i = 1; i < kA2cWhyCount; ++i) {
    if (!c.refused[i]) continue;
    if (room()) grow(std::snprintf(text + n, size - size_t(n), "%s%s=%u", first ? "" : " ", kA2cWhyName[i], c.refused[i]));
    first = false;
  }
  if (room()) grow(std::snprintf(text + n, size - size_t(n), "] kinds["));
  for (uint32_t i = 0; i < kA2cKindCount; ++i)
    if (room())
      grow(std::snprintf(text + n, size - size_t(n), "%s%s=%u/%u", i ? " " : "", kA2cKindName[i], c.by_kind[i][1],
                         c.by_kind[i][0]));
  if (room())
    grow(std::snprintf(text + n, size - size_t(n), "] lookups=%u hit=%u miss_refused=%u miss_unknown=%u ms=%u",
                       c.lookups, c.hits, c.miss_refused, c.miss_unknown, c.multisampled));
  if (room() && (c.pending || c.realized))
    grow(std::snprintf(text + n, size - size_t(n), " pending=%u packed_bytes=%llu source_words=%llu realized=%u",
                       c.pending, static_cast<unsigned long long>(c.pending_bytes),
                       static_cast<unsigned long long>(c.pending_words), c.realized));
  return n;
}

template <class Handle>
struct PendingTwin {
  size_t bytes = 0;
  std::function<Handle()> create;
  size_t words = 0;
  uint32_t stores = 0;
  A2cKind kind = kA2cLate;
};

template <class Handle>
class A2cTwinTable {
 public:
  struct Noted {
    A2cWhy why = kA2cHeader;  // the rewriter's answer
    bool deferred = false;
    bool twinned = false;     // a twin exists now
    uint32_t stores = 0;
    uint32_t modules = 0;     // modules offered so far, this one included (1 = the first)
    bool duplicate = false;   // the handle was offered before: nothing was done
  };
  // `original` was just created from `words`. create(const std::vector<uint32_t>&) -> Handle ({} = failed) makes
  // the twin. A handle offered twice keeps its first answer (never expected: a module is created once and lives
  // until Clear).
  template <class Create, class Pack = std::nullptr_t>
  Noted Note(Handle original, const uint32_t* words, size_t count, A2cKind kind, Create&& create,
             Pack pack = nullptr) {
    Noted noted;
    std::lock_guard<std::mutex> lock(mutex_);
    if (const auto it = twins_.find(original); it != twins_.end()) {
      ++counters_.duplicates;
      noted.why = kA2cOk;
      noted.twinned = !(it->second == Handle{});
      noted.deferred = pending_.count(original) != 0;
      noted.modules = counters_.modules;
      noted.duplicate = true;
      return noted;
    }
    const A2cResult rewritten = A2cCoarseRewrite(words, count);
    noted.why = rewritten.why;
    noted.stores = rewritten.stores;
    Handle twin{};
    if (rewritten.why == kA2cOk) {
      if constexpr (!std::is_same_v<Pack, std::nullptr_t>) {
        auto pending = pack(rewritten.words, create);
        if (pending.create) {
          pending.words = rewritten.words.size();
          pending.stores = rewritten.stores;
          pending.kind = kind;
          ++counters_.pending;
          counters_.pending_bytes += pending.bytes;
          counters_.pending_words += pending.words;
          pending_.emplace(original, std::move(pending));
          noted.deferred = true;
        }
      }
      if (!noted.deferred) twin = create(rewritten.words);
    }
    twins_.emplace(original, twin);
    noted.modules = ++counters_.modules;
    ++counters_.by_kind[kind][0];
    if (noted.deferred) return noted;
    if (rewritten.why != kA2cOk) {
      ++counters_.refused[rewritten.why];
    } else if (twin == Handle{}) {
      ++counters_.create_failed;
    } else {
      noted.twinned = true;
      ++counters_.twins;
      ++counters_.by_kind[kind][1];
      counters_.stores += rewritten.stores;
      counters_.twin_words += rewritten.words.size();
    }
    return noted;
  }
  // The twin of a pipeline's fragment module, {} = none (the pipeline keeps its module and stays 1x1).
  Handle TwinOf(Handle original) {
    std::lock_guard<std::mutex> lock(mutex_);
    ++counters_.lookups;
    const auto it = twins_.find(original);
    if (it == twins_.end()) {
      ++counters_.miss_unknown;
      return Handle{};
    }
    // Same mutex as eager creation. Replay and recorder racing for the
    // same original get one answer, including a failed creation.
    if (it->second == Handle{} && !pending_.empty()) {
      const auto p = pending_.find(original);
      if (p != pending_.end()) {
        const auto& data = p->second;
        it->second = data.create();
        --counters_.pending;
        counters_.pending_bytes -= data.bytes;
        counters_.pending_words -= data.words;
        if (it->second == Handle{}) {
          ++counters_.create_failed;
        } else {
          ++counters_.realized;
          ++counters_.twins;
          ++counters_.by_kind[data.kind][1];
          counters_.stores += data.stores;
          counters_.twin_words += data.words;
        }
        pending_.erase(p);
      }
    }
    if (it->second == Handle{}) {
      ++counters_.miss_refused;
      return Handle{};
    }
    ++counters_.hits;
    return it->second;
  }
  void NoteMultisampled() {
    std::lock_guard<std::mutex> lock(mutex_);
    ++counters_.multisampled;
  }
  A2cCounters Counters() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return counters_;
  }
  // destroy(Handle) for every twin; the table is empty afterwards (the counters stay).
  template <class Destroy>
  void Clear(Destroy&& destroy) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& [original, twin] : twins_)
      if (!(twin == Handle{})) destroy(twin);
    pending_.clear();
    counters_.pending = 0;
    counters_.pending_bytes = counters_.pending_words = 0;
    twins_.clear();
  }

 private:
  mutable std::mutex mutex_;
  std::unordered_map<Handle, Handle> twins_;
  std::unordered_map<Handle, PendingTwin<Handle>> pending_;
  A2cCounters counters_;
};

}  // namespace q3svrs
