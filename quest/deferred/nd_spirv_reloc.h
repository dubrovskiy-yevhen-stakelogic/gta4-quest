// The relocation variant of ps41's pixel module (A11692B372C58D98) - the SAME module with only
// the `Location` operands of its colour outputs permuted, so its RT2.w write lands on P11's
// single colour attachment (c812, slot 0) - and the prover that the variant differs from its
// base in nothing else. Standalone (std only): included by quest/deferred/nd_r4.inc (inside
// rex::graphics::gta4_native, graphics_system.cpp) and by the host test
// quest/deferred/tests/nd_spirv_reloc_tests.cpp (run_spirv_reloc_tests.sh, spirv-val on the real
// final modules of the nd_shaders dumps). #pragma once makes a second include a no-op.
//
// WHY ONLY THE DECORATIONS. Requirement 4 of earlier: the body of ps41 must be the same SPIR-V
// as the stock module of P5 (FMA contraction / operation order would change exactly the codes of
// the top window row - the only pixels whose arithmetic is distinguishable). The fragment
// shader's outputs out0 / out1 / out2 are separate Output variables at Location 0 / 1 / 2 (vec4
// each, no Component / Index, no arrays or blocks). P5 is `[-, -, c528] + d529` with the write
// mask A on slot 2: only out2.w reaches memory. P11 is `[c812] + d810`: a pipeline with
// colorAttachmentCount = 1 whose attachment 0 has the same write mask A. The permutation out2 ->
// 0, out0 -> 2, out1 -> 1 makes out2 feed attachment 0; writes to locations without an
// attachment are discarded (Vulkan 1.3, 15.1 "Fragment Output Interface": an output with no
// corresponding attachment is ignored). The epilogue of out2 inside the body reads the shared
// block's color_output[2] (scale / min / max) by constant index - unchanged.
//
// THE PROVER (NdSpirvRelocProve): `after` is `before` word for word - header (bound included),
// the same number of instructions, the same opcodes and word counts, the same execution modes,
// entry-point interface lists, types, constants, function bodies - except OpDecorate Location
// instructions whose target is an Output variable of the fragment entry point's interface; for
// each of those the new operand is perm[old] and every other Location decoration is unchanged.
// A refusal of the relocation (group decorations, Component / Index on an output, an output
// that is not a plain scalar / vector, a duplicate location, a location >= 8, no output at the
// source of attachment 0, perm not a permutation) leaves the caller on the stock module (F1).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace nd_reloc {

enum class NdRelocStatus : uint8_t {
  kOk = 0,
  kHeader,          // not a SPIR-V module / truncated instruction
  kEntry,           // not exactly one entry point, or not a fragment entry point
  kGroup,           // decoration groups (OpDecorationGroup / OpGroupDecorate): not handled
  kComponent,       // Component or Index on an output (packing / dual-source blending)
  kType,            // an output is not a pointer to a scalar / vector (arrays, structs, blocks)
  kNoLocation,      // a non-builtin interface output without a Location
  kDuplicate,       // two outputs at one location
  kRange,           // a location >= 8
  kNoSource,        // no output at perm^-1(target): nothing would reach the attachment
  kPerm,            // perm is not a permutation of 0..7
  kDiffer,          // prover: an instruction differs outside the allowed decorations
  kMapping,         // prover: an output's location is not perm[old]
  kCount
};
inline constexpr const char* kNdRelocStatusNames[size_t(NdRelocStatus::kCount)] = {
    "ok",        "header", "entry", "group", "component", "type",    "no-location",
    "duplicate", "range",  "no-source", "perm", "differ", "mapping"};
inline const char* NdRelocStatusName(NdRelocStatus s) {
  return size_t(s) < size_t(NdRelocStatus::kCount) ? kNdRelocStatusNames[size_t(s)] : "?";
}

// ps41: out2 -> Location 0 (P11's c812), out0 -> 2, out1 stays 1. perm[old] = new.
inline constexpr std::array<uint8_t, 8> kNdRelocPs41 = {2, 1, 0, 3, 4, 5, 6, 7};
// The location whose output must exist (the one moved to attachment 0).
inline constexpr uint32_t kNdRelocPs41Source = 2;

struct NdRelocOutput {
  uint32_t id = 0;          // the Output variable
  uint32_t location = 0;    // its Location operand
  size_t decorate = 0;      // word index of its OpDecorate Location instruction
};

struct NdRelocInfo {
  std::vector<NdRelocOutput> outputs;   // non-builtin interface outputs (before)
  uint32_t entry = 0;                   // the fragment entry point id
  uint32_t moved = 0;                   // Location operands changed
  uint32_t changed_words = 0;           // prover: words that differ
  uint32_t source_id = 0;               // the output that now feeds attachment 0
  const char* why = "";
};

namespace nd_reloc_detail {
inline constexpr uint32_t kMagic = 0x07230203u;
inline constexpr uint16_t kOpEntryPoint = 15, kOpTypeInt = 21, kOpTypeFloat = 22,
                          kOpTypeVector = 23, kOpTypeBool = 20, kOpTypePointer = 32,
                          kOpVariable = 59, kOpDecorate = 71, kOpMemberDecorate = 72,
                          kOpDecorationGroup = 73, kOpGroupDecorate = 74, kOpGroupMemberDecorate = 75,
                          kOpDecorateId = 332;
inline constexpr uint32_t kModelFragment = 4, kStorageOutput = 3, kDecBuiltIn = 11,
                          kDecLocation = 30, kDecComponent = 31, kDecIndex = 32;

// Words of an OpEntryPoint after the literal name (its interface ids).
inline size_t EntryInterfaceStart(const uint32_t* w, uint32_t count) {
  size_t k = 3;  // opcode, model, id; then the nul-terminated name
  while (k < count) {
    const uint32_t word = w[k++];
    if (!(word & 0xFF000000u) || !(word & 0x00FF0000u) || !(word & 0x0000FF00u) ||
        !(word & 0x000000FFu))
      break;  // the word holding the terminating nul
  }
  return k;
}

struct Module {
  uint32_t entry = 0;
  uint32_t entries = 0;
  uint32_t model = 0;
  std::vector<uint32_t> interface_ids;
  std::vector<NdRelocOutput> outputs;
  bool group = false;
  bool component = false;
};

// Parses the module; fills the non-builtin Output interface variables with their Location
// decorations. Returns kOk or the refusal.
inline NdRelocStatus Parse(const std::vector<uint32_t>& w, Module& m, const char** why) {
  const auto fail = [&](NdRelocStatus s, const char* text) {
    if (why) *why = text;
    return s;
  };
  if (w.size() < 5 || w[0] != kMagic) return fail(NdRelocStatus::kHeader, "magic");
  const size_t n = w.size();
  // Pass 1: entry point, pointers, variables, decorations (ids are < bound; sparse maps by
  // vector of the bound's size would be large for nothing - ps41 has a bound of a few thousand).
  const uint32_t bound = w[3];
  if (!bound || bound > (1u << 22)) return fail(NdRelocStatus::kHeader, "bound");
  std::vector<uint32_t> pointee(bound, 0), pointer_class(bound, UINT32_MAX), var_type(bound, 0),
      var_class(bound, UINT32_MAX), type_op(bound, 0);
  std::vector<uint8_t> builtin(bound, 0), has_component(bound, 0);
  std::vector<uint32_t> location(bound, UINT32_MAX);
  std::vector<size_t> location_at(bound, 0);
  std::vector<uint8_t> location_count(bound, 0);
  for (size_t i = 5; i < n;) {
    const uint32_t count = w[i] >> 16;
    const uint16_t op = uint16_t(w[i] & 0xFFFFu);
    if (!count || i + count > n) return fail(NdRelocStatus::kHeader, "truncated");
    const uint32_t* x = w.data() + i;
    const auto id_ok = [&](uint32_t id) { return id < bound; };
    switch (op) {
      case kOpEntryPoint:
        if (count < 4) return fail(NdRelocStatus::kHeader, "entry");
        ++m.entries;
        m.model = x[1];
        m.entry = x[2];
        m.interface_ids.clear();
        for (size_t k = EntryInterfaceStart(x, count); k < count; ++k) m.interface_ids.push_back(x[k]);
        break;
      case kOpTypeInt:
      case kOpTypeFloat:
      case kOpTypeVector:
      case kOpTypeBool:
        if (count >= 2 && id_ok(x[1])) type_op[x[1]] = op;
        break;
      case kOpTypePointer:
        if (count >= 4 && id_ok(x[1])) {
          pointer_class[x[1]] = x[2];
          pointee[x[1]] = x[3];
        }
        break;
      case kOpVariable:
        if (count >= 4 && id_ok(x[2])) {
          var_type[x[2]] = x[1];
          var_class[x[2]] = x[3];
        }
        break;
      case kOpDecorate:
        if (count >= 3 && id_ok(x[1])) {
          if (x[2] == kDecBuiltIn) builtin[x[1]] = 1;
          if (x[2] == kDecComponent || x[2] == kDecIndex) has_component[x[1]] = 1;
          if (x[2] == kDecLocation && count >= 4) {
            location[x[1]] = x[3];
            location_at[x[1]] = i;
            ++location_count[x[1]];
          }
        }
        break;
      case kOpDecorateId:
        break;
      case kOpDecorationGroup:
      case kOpGroupDecorate:
      case kOpGroupMemberDecorate:
        m.group = true;
        break;
      default:
        break;
    }
    i += count;
  }
  if (m.entries != 1) return fail(NdRelocStatus::kEntry, "entries");
  if (m.model != kModelFragment) return fail(NdRelocStatus::kEntry, "model");
  if (m.group) return fail(NdRelocStatus::kGroup, "decoration-group");
  for (const uint32_t id : m.interface_ids) {
    if (id >= bound) return fail(NdRelocStatus::kHeader, "interface-id");
    if (var_class[id] != kStorageOutput || builtin[id]) continue;
    if (has_component[id]) return fail(NdRelocStatus::kComponent, "component-or-index");
    const uint32_t type = var_type[id];
    if (type >= bound || pointer_class[type] != kStorageOutput) return fail(NdRelocStatus::kType, "pointer");
    const uint32_t pointed = pointee[type];
    if (pointed >= bound || !type_op[pointed]) return fail(NdRelocStatus::kType, "not-scalar-or-vector");
    if (location_count[id] != 1) return fail(NdRelocStatus::kNoLocation, "location-count");
    if (location[id] >= 8) return fail(NdRelocStatus::kRange, "location>=8");
    for (const NdRelocOutput& o : m.outputs)
      if (o.location == location[id]) return fail(NdRelocStatus::kDuplicate, "duplicate");
    NdRelocOutput o;
    o.id = id;
    o.location = location[id];
    o.decorate = location_at[id];
    m.outputs.push_back(o);
  }
  // A Location decoration on an Output variable outside the interface: not expected; refused so
  // that the prover's set of allowed decorations is exactly the interface outputs.
  for (uint32_t id = 0; id < bound; ++id) {
    if (var_class[id] != kStorageOutput || location[id] == UINT32_MAX) continue;
    bool listed = false;
    for (const uint32_t k : m.interface_ids) listed |= k == id;
    if (!listed) return fail(NdRelocStatus::kType, "output-outside-interface");
  }
  return NdRelocStatus::kOk;
}

inline bool IsPermutation(const std::array<uint8_t, 8>& perm) {
  uint32_t seen = 0;
  for (const uint8_t p : perm) {
    if (p >= 8 || (seen & (1u << p))) return false;
    seen |= 1u << p;
  }
  return true;
}
}  // namespace nd_reloc_detail

// Relocates the colour outputs of `words` in place: Location L -> perm[L] for every non-builtin
// Output variable of the fragment entry point's interface. `source`: the old location that must
// have an output (the one that will feed attachment perm[source]). On a refusal `words` is not
// changed.
inline NdRelocStatus NdSpirvRelocateOutputs(std::vector<uint32_t>& words,
                                            const std::array<uint8_t, 8>& perm, uint32_t source,
                                            NdRelocInfo* info = nullptr) {
  using namespace nd_reloc_detail;
  NdRelocInfo local;
  NdRelocInfo& out = info ? *info : local;
  out = NdRelocInfo{};
  if (!IsPermutation(perm)) {
    out.why = "perm";
    return NdRelocStatus::kPerm;
  }
  Module m;
  const NdRelocStatus parsed = Parse(words, m, &out.why);
  if (parsed != NdRelocStatus::kOk) return parsed;
  out.entry = m.entry;
  out.outputs = m.outputs;
  bool have_source = false;
  for (const NdRelocOutput& o : m.outputs)
    if (o.location == source) {
      have_source = true;
      out.source_id = o.id;
    }
  if (!have_source) {
    out.why = "source";
    return NdRelocStatus::kNoSource;
  }
  for (const NdRelocOutput& o : m.outputs) {
    const uint32_t next = perm[o.location];
    if (next == o.location) continue;
    words[o.decorate + 3] = next;
    ++out.moved;
  }
  return NdRelocStatus::kOk;
}

// The prover: `after` equals `before` except the Location operands of the interface outputs,
// which are perm[old] (requirement 4). info (optional): the outputs of `before`, the number
// of words that differ.
inline NdRelocStatus NdSpirvRelocProve(const std::vector<uint32_t>& before,
                                       const std::vector<uint32_t>& after,
                                       const std::array<uint8_t, 8>& perm,
                                       NdRelocInfo* info = nullptr) {
  using namespace nd_reloc_detail;
  NdRelocInfo local;
  NdRelocInfo& out = info ? *info : local;
  out = NdRelocInfo{};
  if (!IsPermutation(perm)) {
    out.why = "perm";
    return NdRelocStatus::kPerm;
  }
  Module m;
  const NdRelocStatus parsed = Parse(before, m, &out.why);
  if (parsed != NdRelocStatus::kOk) return parsed;
  out.entry = m.entry;
  out.outputs = m.outputs;
  if (after.size() != before.size()) {
    out.why = "size";
    return NdRelocStatus::kDiffer;
  }
  for (size_t k = 0; k < 5; ++k) {
    if (before[k] != after[k]) {
      out.why = "header";
      return NdRelocStatus::kDiffer;
    }
  }
  const size_t n = before.size();
  for (size_t i = 5; i < n;) {
    const uint32_t count = before[i] >> 16;
    if (after[i] != before[i]) {
      out.why = "opcode-or-count";
      return NdRelocStatus::kDiffer;
    }
    // Is this the Location decoration of an interface output?
    const NdRelocOutput* allowed = nullptr;
    for (const NdRelocOutput& o : m.outputs)
      if (o.decorate == i) allowed = &o;
    for (uint32_t k = 1; k < count; ++k) {
      const uint32_t a = before[i + k], b = after[i + k];
      if (allowed && k == 3) {
        if (b != perm[a]) {
          out.why = "location-not-perm";
          return NdRelocStatus::kMapping;
        }
        if (a != b) ++out.changed_words;
        continue;
      }
      if (a != b) {
        out.why = allowed ? "decorate-operand" : "instruction";
        return NdRelocStatus::kDiffer;
      }
    }
    i += count;
  }
  // The source of attachment 0 (informational).
  for (const NdRelocOutput& o : m.outputs)
    if (perm[o.location] == 0) out.source_id = o.id;
  out.moved = out.changed_words;
  return NdRelocStatus::kOk;
}

// Base -> variant with the prover run on the result. kOk: `variant` holds the proven variant.
inline NdRelocStatus NdSpirvRelocVariant(const std::vector<uint32_t>& base,
                                         const std::array<uint8_t, 8>& perm, uint32_t source,
                                         std::vector<uint32_t>& variant, NdRelocInfo* info = nullptr) {
  variant = base;
  NdRelocInfo local;
  NdRelocInfo& out = info ? *info : local;
  const NdRelocStatus moved = NdSpirvRelocateOutputs(variant, perm, source, &out);
  if (moved != NdRelocStatus::kOk) {
    variant.clear();
    return moved;
  }
  const uint32_t count = out.moved;
  const uint32_t source_id = out.source_id;
  const NdRelocStatus proven = NdSpirvRelocProve(base, variant, perm, &out);
  if (proven != NdRelocStatus::kOk || out.changed_words != count || out.source_id != source_id) {
    variant.clear();
    if (proven == NdRelocStatus::kOk) out.why = "prover-count";
    return proven == NdRelocStatus::kOk ? NdRelocStatus::kMapping : proven;
  }
  return NdRelocStatus::kOk;
}

}  // namespace nd_reloc
