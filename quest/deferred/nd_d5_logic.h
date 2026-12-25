// The packed-depth alias pass P1 (RecordPackedDepthAlias, 805 -> 806 RGBA8, 0.6 ms scope) is not recorded;
// the deferred-light pixel shaders that read 806 read the stencil aspect of the image P1 would have read (G
// under D2, else 805) instead.
//
// Pure part of quest/deferred/nd_d5.inc: std only, no Vulkan or renderer types (host test
// tests/nd_d5_tests.cpp). Included at global scope (tests) and inside namespace
// rex::graphics::gta4_native (via nd_d5.inc); every function is inline.
//
//   * kNdD5Families / NdD5FamilyOf  - the light shaders whose CTAB names GBufferStencilTextureSampler
//                                     (deferred_lighting_ctab.txt: s5 for ps0..ps3 / ps5..ps7, s4 for
//                                     ps9 / ps10);
//   * NdD5Audit / NdD5Rewrite        - the SPIR-V prover (every sample of the stencil stage is an
//                                     OpImageSample{Implicit,Explicit}Lod whose value is read ONLY as
//                                     component .z) and the rewrite (the stage's image becomes an
//                                     unsigned-integer image aliasing the same heap binding; the
//                                     sample returns the stencil byte s in .x; .z = decode(s));
//   * NdD5DecodeBits                 - decode(s): the bits the light shader must see for byte s,
//                                     two kinds (correctly rounded s / 255 built from integers, or
//                                     float(s) * RN(1 / 255)); the X6 probe tells which one the
//                                     device's UNORM8 decode is (NdD5X6Judge);
//   * NdD5Decide                     - the per-frame gate over the frame's readers of 806;
//   * NdD5LifetimeCache / NdD5KeyConflict - the stencil view's own descriptor lifetime (the working set keys
//                                     slots by lifetime) and the per-key consistency check;
//   * NdD5SlotHolds / NdD5ScanPage   - the binding audit of the readers' page slots;
//   * NdD5PtrIndex / NdD5Hash        - the frame's reader index, the pipeline proxy key;
//   * NdD5CompareOutput / NdD5Verdict - the output oracle O-D5 (one reader drawn on both paths).
//
// EXACTNESS (old path vs D5, per reader fragment). Old: P1 writes 806 = alias(805) with the guest
// swizzle 0x60A, so 806.z = UNORM8(s / 255) = the byte s (s = stencil & 255 of the texel P1 read);
// the light samples 806 with its sampler at coordinate c and uses only .z = UNORM8-decode(s'),
// s' = 806's byte at the texel the sampler picks for c. New: the same OpImageSample with the same
// coordinate, image operands and sampler on the stencil view of the image P1 read (same size, one
// mip, 2D) returns s'' = the stencil byte at the texel the sampler picks for c; .z = decode(s'').
// Equal when (1) the sampler is NEAREST (min, mag, mip) - the same texel for the same coordinate on
// images of the same extent, no filtering; integer views require it anyway (NdD5Decide);
// (2) the stencil is unchanged between P1 and the reader (the plan: no resolve into 805 / the alias
// in between; D2's window ends at G's first writer with a copy into 805, so the reader's view of
// 805 / G holds P1's input); (3) decode(s) == UNORM8-decode(s) bit for bit for every byte (X6 on the
// device, all 256 values); (4) only .z is read (the prover). Nothing else in the module changes.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace quest_nd_d5 {

// ---- families --------------------------------------------------------------------------------------
struct NdD5Family {
  uint64_t hash;
  uint8_t stage;  // the stage of GBufferStencilTextureSampler (CTAB)
  const char* name;
};
inline constexpr NdD5Family kNdD5Families[] = {
    {0x7B14CAC2A31D4199ull, 5, "ps0"},  {0xFF4B1BA4B364BCD3ull, 5, "ps1"},
    {0x97AC30BA76D5515Full, 5, "ps2"},  {0x0A009DBC8BFE9EA9ull, 5, "ps3"},
    {0xAEB7F20FE3E5BEA9ull, 5, "ps5"},  {0xE500863CDDB98A9Full, 5, "ps6"},
    {0x83DDF2237C3A51B6ull, 5, "ps7"},  {0x23C88DA6F953E36Bull, 4, "ps9"},
    {0x8C77233905D39099ull, 4, "ps10"},
};
inline const NdD5Family* NdD5FamilyOf(uint64_t hash) {
  for (const NdD5Family& f : kNdD5Families)
    if (f.hash == hash) return &f;
  return nullptr;
}

// ---- decode ------------------------------------------------------------------------------------------
// Kind 0: RN(s / 255) built from integers. s / 255 = 0.(s)(s)(s)... in base 256: the bits of s repeat.
// With lz = 7 - msb(s) (s >= 1), norm = the 32 bits of the expansion starting at its leading one:
// (s * 0x01010101) << lz | s >> (8 - lz). The significand is norm >> 8, the next bit rounds (the
// tail never ends: RN = truncation + that bit), exponent 126 - lz (bits = ((125 - lz) << 23) +
// significand with its hidden one: a carry into 2^24 bumps the exponent, s = 255 -> 1.0).
// Kind 1: float(s) * RN(1 / 255) (one correctly rounded multiply).
inline constexpr uint32_t kNdD5DecodeExact = 0, kNdD5DecodeMul = 1, kNdD5DecodeKinds = 2;
inline constexpr uint32_t kNdD5Rcp255Bits = 0x3B808081u;  // RN(1 / 255)
inline uint32_t NdD5DecodeBits(uint32_t s, uint32_t kind) {
  s &= 255u;
  if (kind == kNdD5DecodeMul) {
    float r;
    std::memcpy(&r, &kNdD5Rcp255Bits, 4);
    volatile float v = float(s) * r;  // (volatile: no host contraction / reassociation)
    float f = v;
    uint32_t b;
    std::memcpy(&b, &f, 4);
    return b;
  }
  if (!s) return 0;
  uint32_t msb = 31;
  while (!((s >> msb) & 1u)) --msb;
  const uint32_t lz = 7u - msb;
  const uint32_t norm = ((s * 0x01010101u) << lz) | (s >> (8u - lz));
  const uint32_t mant = (norm >> 8) + ((norm >> 7) & 1u);
  return ((125u - lz) << 23) + mant;
}
// The correctly rounded s / 255 by exact rational arithmetic (host test reference).
inline uint32_t NdD5ExactBits(uint32_t s) {
  s &= 255u;
  if (!s) return 0;
  // Find e with 2^23 <= s * 2^e / 255 < 2^24, then q = s * 2^e / 255 rounded to nearest (ties even).
  int e = 0;
  uint64_t num = s;
  while (num * 1 < (uint64_t(255) << 23)) {
    num <<= 1;
    ++e;
  }
  while (num >= (uint64_t(255) << 24)) {
    num >>= 1;  // (not reached for s <= 255)
    --e;
  }
  uint64_t q = num / 255, r = num % 255;
  if (2 * r > 255 || (2 * r == 255 && (q & 1))) ++q;
  if (q == (uint64_t(1) << 24)) {
    q >>= 1;
    --e;
  }
  const int exp = 127 + 23 - e;
  return (uint32_t(exp) << 23) | uint32_t(q & 0x7FFFFFu);
}

// ---- X6: the device's UNORM8 decode against the kinds (all 256 bytes) --------------------------------
struct NdD5X6Result {
  bool pass = false;
  uint32_t kind = UINT32_MAX;             // the decode kind equal to the sampled decode on every byte
  std::array<uint32_t, kNdD5DecodeKinds> mismatches{};  // bytes where the kind differs (sampled path)
  uint32_t fetch_vs_sample = 0;           // bytes where texelFetch and the sampled decode differ (informative)
  int32_t first_byte = -1;                // first byte where kind 0 differs (log)
  uint32_t first_hw = 0;
};
// hw_sample[s] / hw_fetch[s]: the float bits of .z read from an RGBA8_UNORM texel with bytes (s, s, s, s)
// by a NEAREST textureLod / a texelFetch. `neg` (control): byte s is compared as s ^ 1 (must fail).
inline NdD5X6Result NdD5X6Judge(const uint32_t* hw_sample, const uint32_t* hw_fetch, bool neg = false) {
  NdD5X6Result r;
  for (uint32_t s = 0; s < 256; ++s) {
    const uint32_t b = neg ? (s ^ 1u) : s;
    for (uint32_t k = 0; k < kNdD5DecodeKinds; ++k)
      if (NdD5DecodeBits(b, k) != hw_sample[s]) {
        ++r.mismatches[k];
        if (k == 0 && r.first_byte < 0) {
          r.first_byte = int32_t(s);
          r.first_hw = hw_sample[s];
        }
      }
    if (hw_fetch && hw_fetch[s] != hw_sample[s]) ++r.fetch_vs_sample;
  }
  for (uint32_t k = 0; k < kNdD5DecodeKinds; ++k)
    if (!r.mismatches[k]) {
      r.kind = k;
      r.pass = true;
      break;
    }
  return r;
}

// ---- SPIR-V ----------------------------------------------------------------------------------------
enum class NdD5Status : uint8_t { kOk, kNoTap, kComponent, kOp, kUnsupported, kInvalid };
inline const char* NdD5StatusName(NdD5Status s) {
  switch (s) {
    case NdD5Status::kOk: return "ok";
    case NdD5Status::kNoTap: return "no-tap";
    case NdD5Status::kComponent: return "component";
    case NdD5Status::kOp: return "op";
    case NdD5Status::kUnsupported: return "unsupported";
    case NdD5Status::kInvalid: return "invalid";
  }
  return "?";
}
struct NdD5Info {
  uint32_t image_loads = 0;      // OpLoad of the stage's image
  uint32_t samples = 0;          // OpImageSample{Implicit,Explicit}Lod of it
  uint32_t implicit = 0, explicit_lod = 0;
  uint32_t operand_mask = 0;     // union of the samples' image-operand masks (Bias 1, Lod 2, Grad 4, ...)
  uint32_t components = 0;       // bit c: component c of a sample's value is read
  uint32_t extracts = 0;         // uses that read one component
  uint32_t added_words = 0;
  uint32_t heap_set = UINT32_MAX, heap_binding = UINT32_MAX;
  uint32_t version = 0;
  const char* why = "";
};

namespace nd_d5_detail {
enum : uint32_t {
  kOpUndef = 1, kOpName = 5, kOpLine = 8, kOpExtInstImport = 11, kOpExtInst = 12, kOpMemoryModel = 14,
  kOpEntryPoint = 15, kOpTypeVoid = 19, kOpTypeBool = 20, kOpTypeInt = 21, kOpTypeFloat = 22,
  kOpTypeVector = 23, kOpTypeImage = 25, kOpTypeSampler = 26, kOpTypeSampledImage = 27, kOpTypeArray = 28,
  kOpTypeRuntimeArray = 29, kOpTypePointer = 32, kOpConstant = 43, kOpFunction = 54, kOpFunctionEnd = 56,
  kOpVariable = 59, kOpLoad = 61, kOpAccessChain = 65, kOpInBoundsAccessChain = 66, kOpDecorate = 71,
  kOpVectorShuffle = 79, kOpCompositeConstruct = 80, kOpCompositeExtract = 81, kOpCopyObject = 83,
  kOpSampledImage = 86, kOpImageSampleImplicitLod = 87, kOpImageSampleExplicitLod = 88,
  kOpConvertUToF = 112, kOpBitcast = 124, kOpIAdd = 128, kOpISub = 130, kOpIMul = 132, kOpFMul = 133,
  kOpIEqual = 170, kOpSelect = 169, kOpShiftRightLogical = 194, kOpShiftLeftLogical = 196,
  kOpBitwiseOr = 197, kOpBitwiseAnd = 199, kOpLabel = 248, kOpNoLine = 317,
};
enum : uint32_t { kStorageUniformConstant = 0, kStorageUniform = 2 };
enum : uint32_t { kDecorationBinding = 33, kDecorationDescriptorSet = 34, kDecorationNonUniform = 5300 };
constexpr uint32_t kGlslFindUMsb = 75;
constexpr uint32_t kExecutionModelFragment = 4;
struct Inst {
  uint32_t at = 0, op = 0, count = 0;
};
}  // namespace nd_d5_detail

// The prover (rewrite = nullptr) and the rewrite. `stage` = the stencil stage (0..31). `neg` (the
// rewrite's negative control): the decoded value goes to .x and .z is 0 - the gates read 0.
// `kind`: kNdD5DecodeExact / kNdD5DecodeMul. On kOk with `rewrite`, *rewrite holds the new module
// (`words` is never changed).
inline NdD5Status NdD5Process(const std::vector<uint32_t>& words, uint32_t stage, NdD5Info* info,
                              std::vector<uint32_t>* rewrite, uint32_t kind = kNdD5DecodeExact,
                              bool neg = false) {
  using namespace nd_d5_detail;
  NdD5Info local;
  NdD5Info& out = info ? *info : local;
  out = NdD5Info{};
  const auto fail = [&](NdD5Status s, const char* why) {
    out.why = why;
    return s;
  };
  if (stage >= 32) return fail(NdD5Status::kInvalid, "stage");
  if (kind >= kNdD5DecodeKinds) return fail(NdD5Status::kInvalid, "kind");
  if (words.size() < 5 || words[0] != 0x07230203u) return fail(NdD5Status::kInvalid, "header");
  out.version = words[1];
  const uint32_t n = words[3];
  if (n == 0 || n > (1u << 22)) return fail(NdD5Status::kInvalid, "bound");
  std::vector<Inst> insts;
  insts.reserve(words.size() / 4);
  for (size_t i = 5; i < words.size();) {
    const uint32_t count = words[i] >> 16, op = words[i] & 0xFFFFu;
    if (count == 0 || i + count > words.size()) return fail(NdD5Status::kInvalid, "length");
    insts.push_back({uint32_t(i), op, count});
    i += count;
  }
  const auto w = [&](const Inst& in, uint32_t k) -> uint32_t { return k < in.count ? words[in.at + k] : 0u; };
  std::vector<int32_t> def(n, -1);
  std::vector<uint32_t> storage(n, UINT32_MAX), set(n, UINT32_MAX), binding(n, UINT32_MAX);
  std::vector<uint8_t> nonuniform(n, 0), other_decoration(n, 0);
  uint32_t type_float = 0, type_uint = 0, type_bool = 0, type_v4float = 0, type_v4uint = 0, glsl = 0;
  uint32_t entry_points = 0, entry_model = UINT32_MAX;
  size_t first_function = SIZE_MAX, memory_model = SIZE_MAX, first_type = SIZE_MAX, entry_k = SIZE_MAX;
  bool in_function = false;
  for (size_t k = 0; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    const uint32_t op = in.op;
    if (!in_function && first_type == SIZE_MAX && memory_model != SIZE_MAX &&
        ((op >= 19 && op <= 39) || (op >= 41 && op <= 52) || op == kOpVariable || op == kOpUndef || op == kOpLine ||
         op == kOpNoLine || op == kOpFunction))
      first_type = k;
    if (op == kOpFunction) {
      if (first_function == SIZE_MAX) first_function = k;
      in_function = true;
      if (w(in, 2) < n) def[w(in, 2)] = int32_t(k);
      continue;
    }
    if (op == kOpFunctionEnd) {
      in_function = false;
      continue;
    }
    if (in_function) {
      if (op == kOpLabel) {
        if (w(in, 1) < n) def[w(in, 1)] = int32_t(k);
      } else if (in.count >= 3 && w(in, 2) < n && def[w(in, 2)] < 0) {
        def[w(in, 2)] = int32_t(k);
      }
      continue;
    }
    switch (op) {
      case kOpExtInstImport: {
        if (w(in, 1) < n) def[w(in, 1)] = int32_t(k);
        const char* name = reinterpret_cast<const char*>(&words[in.at + 2]);
        const size_t bytes = size_t(in.count - 2) * 4;
        if (bytes >= 12 && std::memcmp(name, "GLSL.std.450", 12) == 0 && (bytes == 12 || name[12] == 0))
          glsl = w(in, 1);
        break;
      }
      case kOpMemoryModel: memory_model = k; break;
      case kOpEntryPoint:
        ++entry_points;
        entry_model = w(in, 1);
        entry_k = k;
        break;
      case kOpDecorate:
        if (in.count >= 3 && w(in, 1) < n) {
          const uint32_t d = w(in, 2);
          if (in.count >= 4 && d == kDecorationDescriptorSet) set[w(in, 1)] = w(in, 3);
          else if (in.count >= 4 && d == kDecorationBinding) binding[w(in, 1)] = w(in, 3);
          else if (d == kDecorationNonUniform) nonuniform[w(in, 1)] = 1;
          else other_decoration[w(in, 1)] = 1;
        }
        break;
      case kOpTypeBool:
        type_bool = w(in, 1);
        if (type_bool < n) def[type_bool] = int32_t(k);
        break;
      case kOpTypeInt:
        if (w(in, 1) < n) def[w(in, 1)] = int32_t(k);
        if (w(in, 2) == 32 && w(in, 3) == 0 && !type_uint) type_uint = w(in, 1);
        break;
      case kOpTypeFloat:
        if (w(in, 1) < n) def[w(in, 1)] = int32_t(k);
        if (w(in, 2) == 32) type_float = w(in, 1);
        break;
      case kOpTypeVector:
        if (w(in, 1) < n) def[w(in, 1)] = int32_t(k);
        if (type_float && w(in, 2) == type_float && w(in, 3) == 4) type_v4float = w(in, 1);
        if (type_uint && w(in, 2) == type_uint && w(in, 3) == 4 && !type_v4uint) type_v4uint = w(in, 1);
        break;
      case kOpConstant:
        if (w(in, 2) < n) def[w(in, 2)] = int32_t(k);
        break;
      case kOpVariable:
        if (w(in, 2) < n) {
          def[w(in, 2)] = int32_t(k);
          storage[w(in, 2)] = w(in, 3);
        }
        break;
      default:
        if (op >= 19 && op <= 39 && in.count >= 2 && w(in, 1) < n) def[w(in, 1)] = int32_t(k);
        else if (op >= 41 && op <= 52 && in.count >= 3 && w(in, 2) < n) def[w(in, 2)] = int32_t(k);
        break;
    }
  }
  if (entry_points != 1 || entry_model != kExecutionModelFragment) return fail(NdD5Status::kUnsupported, "entry");
  if (first_function == SIZE_MAX || memory_model == SIZE_MAX || first_type == SIZE_MAX || entry_k == SIZE_MAX ||
      first_type > first_function)
    return fail(NdD5Status::kInvalid, "layout");
  if (!type_float || !type_v4float) return fail(NdD5Status::kUnsupported, "types");
  uint32_t shared_var = 0;
  for (uint32_t id = 1; id < n; ++id)
    if (storage[id] == kStorageUniform && set[id] == 2 && binding[id] == 2) shared_var = id;
  if (!shared_var) return fail(NdD5Status::kUnsupported, "shared");
  const auto def_inst = [&](uint32_t id) -> const Inst* {
    return id < n && def[id] >= 0 ? &insts[size_t(def[id])] : nullptr;
  };
  const auto constant = [&](uint32_t id) -> int64_t {
    const Inst* in = def_inst(id);
    if (!in || in->op != kOpConstant || in->count != 4) return -1;
    const Inst* t = def_inst(w(*in, 1));
    if (!t || t->op != kOpTypeInt || w(*t, 2) != 32) return -1;
    return int64_t(w(*in, 3));
  };
  // The stage's texture index: OpCompositeExtract(OpLoad(OpAccessChain(shared, 0, stage >> 2)), stage & 3)
  // (nd_fog_logic.h / nd_spirv_earlyout.h: the renderer's shared-constant word of the stage).
  const auto is_stage_index = [&](uint32_t index) {
    const Inst* extract = def_inst(index);
    while (extract && extract->op == kOpCopyObject) extract = def_inst(w(*extract, 3));
    if (!extract || extract->op != kOpCompositeExtract || extract->count != 5 || w(*extract, 4) != (stage & 3u))
      return false;
    const Inst* load = def_inst(w(*extract, 3));
    if (!load || load->op != kOpLoad) return false;
    const Inst* chain = def_inst(w(*load, 3));
    if (!chain || (chain->op != kOpAccessChain && chain->op != kOpInBoundsAccessChain) || chain->count != 6 ||
        w(*chain, 3) != shared_var)
      return false;
    return constant(w(*chain, 4)) == 0 && constant(w(*chain, 5)) == int64_t(stage >> 2);
  };
  // ---- the stage's image loads: OpLoad(OpAccessChain(heap, stage index)) ----
  std::vector<uint8_t> stage_image(n, 0), stage_sampled(n, 0), value(n, 0);
  std::vector<size_t> loads;
  uint32_t heap = 0, image_type = 0;
  for (size_t k = first_function; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    if (in.op != kOpLoad || in.count != 4) continue;
    const Inst* chain = def_inst(w(in, 3));
    if (!chain || (chain->op != kOpAccessChain && chain->op != kOpInBoundsAccessChain) || chain->count != 5) continue;
    const uint32_t h = w(*chain, 3);
    if (h >= n || storage[h] != kStorageUniformConstant) continue;
    if (!is_stage_index(w(*chain, 4))) continue;
    const Inst* t = def_inst(w(in, 1));
    if (!t || t->op != kOpTypeImage) continue;  // (a sampler heap indexed by the texture word: not ours)
    if (heap && h != heap) return fail(NdD5Status::kUnsupported, "heaps");
    if (image_type && w(in, 1) != image_type) return fail(NdD5Status::kUnsupported, "image-types");
    heap = h;
    image_type = w(in, 1);
    if (w(in, 2) >= n) return fail(NdD5Status::kInvalid, "id");
    if (other_decoration[w(in, 2)] || other_decoration[w(in, 3)])
      return fail(NdD5Status::kUnsupported, "decorated-load");
    stage_image[w(in, 2)] = 1;
    loads.push_back(k);
    ++out.image_loads;
  }
  if (!out.image_loads) return fail(NdD5Status::kNoTap, "no-image-load");
  out.heap_set = set[heap];
  out.heap_binding = binding[heap];
  if (out.heap_set == UINT32_MAX || out.heap_binding == UINT32_MAX) return fail(NdD5Status::kUnsupported, "heap-binding");
  // The image type: 2D, not arrayed, single-sampled, sampled (1), float sampled type.
  const Inst* it = def_inst(image_type);
  if (!it || it->count < 9 || w(*it, 2) != type_float || w(*it, 3) != 1 /*2D*/ || w(*it, 5) != 0 || w(*it, 6) != 0 ||
      w(*it, 7) != 1)
    return fail(NdD5Status::kUnsupported, "image-type");
  // The heap's type: pointer UniformConstant to a (runtime) array of the image type.
  const Inst* heap_var = def_inst(heap);
  const Inst* heap_ptr = heap_var ? def_inst(w(*heap_var, 1)) : nullptr;
  const Inst* heap_array = heap_ptr && heap_ptr->op == kOpTypePointer ? def_inst(w(*heap_ptr, 3)) : nullptr;
  if (!heap_array || (heap_array->op != kOpTypeRuntimeArray && heap_array->op != kOpTypeArray) ||
      w(*heap_array, 2) != image_type)
    return fail(NdD5Status::kUnsupported, "heap-type");
  // ---- every use of a stage image / its sampled images / the samples' values ----
  // Pass 1 marks (to a fixpoint: an OpPhi / a copy may precede its operand's definition in the linear
  // order) the stage's sampled images, the samples' values and their copies. Pass 2 is a conservative scan
  // (as nd_fog_logic.h): any operand word equal to a marked id outside the allowed positions refuses.
  // Allowed: image -> OpSampledImage (pos 3); sampled image -> OpImageSample{Imp,Exp}Lod (pos 3, result
  // v4float); value -> OpCompositeExtract (pos 3, ONE index: the component recorded) or OpCopyObject
  // (pos 3: the copy is a value too). Every other use (a shuffle, a store, a phi, arithmetic on the vector)
  // reads the whole vector: refused (kComponent).
  for (bool grew = true; grew;) {
    grew = false;
    for (size_t k = first_function; k < insts.size(); ++k) {
      const Inst& in = insts[k];
      const uint32_t r = w(in, 2);
      if (r >= n) continue;
      if (in.op == kOpSampledImage && in.count == 5 && w(in, 3) < n && stage_image[w(in, 3)] && !stage_sampled[r]) {
        stage_sampled[r] = 1;
        grew = true;
      }
      if ((in.op == kOpImageSampleImplicitLod || in.op == kOpImageSampleExplicitLod) && in.count >= 5 &&
          w(in, 3) < n && stage_sampled[w(in, 3)] && !value[r]) {
        value[r] = 1;
        grew = true;
      }
      if (in.op == kOpCopyObject && in.count == 4 && w(in, 3) < n && value[w(in, 3)] && !value[r]) {
        value[r] = 1;
        grew = true;
      }
    }
  }
  std::vector<size_t> samples;
  std::vector<size_t> sampled_k;
  for (size_t k = first_function; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    if (in.op == kOpFunction || in.op == kOpFunctionEnd || in.op == kOpLabel) continue;
    for (uint32_t pos = 1; pos < in.count; ++pos) {
      const uint32_t v = w(in, pos);
      if (v >= n) continue;
      if (stage_image[v]) {
        if (in.op == kOpSampledImage && pos == 3) {
          if (other_decoration[w(in, 2)] || nonuniform[w(in, 2)])
            return fail(NdD5Status::kUnsupported, "decorated-sampled");
          sampled_k.push_back(k);
          continue;
        }
        if (in.op == kOpLoad && pos == 2) continue;  // its own result word
        return fail(NdD5Status::kOp, "image-use");
      }
      if (stage_sampled[v]) {
        if (in.op == kOpSampledImage && pos == 2) continue;
        if ((in.op == kOpImageSampleImplicitLod || in.op == kOpImageSampleExplicitLod) && pos == 3) {
          if (w(in, 1) != type_v4float) return fail(NdD5Status::kUnsupported, "sample-type");
          if (other_decoration[w(in, 2)] || nonuniform[w(in, 2)])
            return fail(NdD5Status::kUnsupported, "decorated-result");
          samples.push_back(k);
          if (in.op == kOpImageSampleImplicitLod) ++out.implicit;
          else ++out.explicit_lod;
          if (in.count >= 6) out.operand_mask |= w(in, 5);
          continue;
        }
        return fail(NdD5Status::kOp, "sampled-use");
      }
      if (value[v]) {
        if ((in.op == kOpImageSampleImplicitLod || in.op == kOpImageSampleExplicitLod || in.op == kOpCopyObject ||
             in.op == kOpCompositeExtract) && pos == 2)
          continue;  // their own result word
        if (in.op == kOpCompositeExtract && pos == 3) {
          if (in.count != 5) return fail(NdD5Status::kComponent, "extract-depth");
          const uint32_t c = w(in, 4);
          if (c > 3) return fail(NdD5Status::kInvalid, "extract-index");
          out.components |= 1u << c;
          ++out.extracts;
          continue;
        }
        if (in.op == kOpCopyObject && pos == 3) continue;
        return fail(NdD5Status::kComponent, in.op == kOpVectorShuffle ? "shuffle" : "vector-use");
      }
    }
  }
  if (samples.empty()) return fail(NdD5Status::kNoTap, "no-sample");
  out.samples = uint32_t(samples.size());
  for (size_t k : loads)
    if (nonuniform[w(insts[k], 2)] || nonuniform[w(insts[k], 3)]) return fail(NdD5Status::kUnsupported, "nonuniform");
  if (out.components & ~(1u << 2)) return fail(NdD5Status::kComponent, "not-z");
  if (!rewrite) {
    out.why = "";
    return NdD5Status::kOk;
  }
  // ---- rewrite ----
  uint32_t bound = n;
  std::vector<uint32_t> annotations, globals, import_words;
  const auto emit = [](std::vector<uint32_t>& v, uint32_t op, std::initializer_list<uint32_t> args) {
    v.push_back(uint32_t((args.size() + 1) << 16) | op);
    v.insert(v.end(), args.begin(), args.end());
  };
  if (!glsl && kind == kNdD5DecodeExact) {
    glsl = bound++;
    import_words.push_back(uint32_t(6u << 16) | kOpExtInstImport);
    import_words.push_back(glsl);
    const char name[16] = "GLSL.std.450";
    uint32_t packed[4];
    std::memcpy(packed, name, 16);
    import_words.insert(import_words.end(), packed, packed + 4);
  }
  if (!type_uint) {
    type_uint = bound++;
    emit(globals, kOpTypeInt, {type_uint, 32, 0});
  }
  if (!type_v4uint) {
    type_v4uint = bound++;
    emit(globals, kOpTypeVector, {type_v4uint, type_uint, 4});
  }
  if (!type_bool) {
    type_bool = bound++;
    emit(globals, kOpTypeBool, {type_bool});
  }
  // The integer image type: the original's dim / arrayed / ms / sampled / format, sampled type uint,
  // depth 0 (the stencil aspect is not a depth view). Its sampled image, pointer, the heap alias.
  // (A non-aggregate type is declared once: an existing equal OpTypeImage / OpTypeSampledImage is reused.)
  uint32_t image_u = 0, sampled_u = 0;
  std::vector<uint32_t> image_words(words.begin() + it->at, words.begin() + it->at + it->count);
  image_words[2] = type_uint;
  image_words[4] = 0;
  for (size_t k = 0; k < first_function && !image_u; ++k) {
    const Inst& g = insts[k];
    if (g.op != kOpTypeImage || g.count != image_words.size()) continue;
    bool same = true;
    for (uint32_t q = 2; q < g.count; ++q) same = same && w(g, q) == image_words[q];
    if (same) image_u = w(g, 1);
  }
  for (size_t k = 0; k < first_function && image_u && !sampled_u; ++k)
    if (insts[k].op == kOpTypeSampledImage && w(insts[k], 2) == image_u) sampled_u = w(insts[k], 1);
  if (!image_u) {
    image_u = bound++;
    image_words[1] = image_u;
    globals.insert(globals.end(), image_words.begin(), image_words.end());
  }
  if (!sampled_u) {
    sampled_u = bound++;
    emit(globals, kOpTypeSampledImage, {sampled_u, image_u});
  }
  const uint32_t ptr_image_u = bound++, array_u = bound++, ptr_array_u = bound++, heap_u = bound++;
  emit(globals, kOpTypePointer, {ptr_image_u, kStorageUniformConstant, image_u});
  if (heap_array->op == kOpTypeRuntimeArray) emit(globals, kOpTypeRuntimeArray, {array_u, image_u});
  else emit(globals, kOpTypeArray, {array_u, image_u, w(*heap_array, 3)});
  emit(globals, kOpTypePointer, {ptr_array_u, kStorageUniformConstant, array_u});
  emit(globals, kOpVariable, {ptr_array_u, heap_u, kStorageUniformConstant});
  emit(annotations, kOpDecorate, {heap_u, kDecorationDescriptorSet, out.heap_set});
  emit(annotations, kOpDecorate, {heap_u, kDecorationBinding, out.heap_binding});
  const auto u32 = [&](uint32_t value_bits) {
    const uint32_t id = bound++;
    emit(globals, kOpConstant, {type_uint, id, value_bits});
    return id;
  };
  const auto f32 = [&](uint32_t value_bits) {
    const uint32_t id = bound++;
    emit(globals, kOpConstant, {type_float, id, value_bits});
    return id;
  };
  const uint32_t c0 = u32(0), c1 = u32(1), c7 = u32(7), c8 = u32(8), c23 = u32(23), c125 = u32(125),
                 c255 = u32(255), crep = u32(0x01010101u), f0 = f32(0), frcp = f32(kNdD5Rcp255Bits);
  // ---- assemble ----
  std::vector<uint8_t> is_load(insts.size(), 0), is_sampled(insts.size(), 0), is_sample(insts.size(), 0);
  for (size_t k : loads) is_load[k] = 1;
  for (size_t k : sampled_k) is_sampled[k] = 1;
  for (size_t k : samples) is_sample[k] = 1;
  std::vector<uint32_t> result;
  result.reserve(words.size() + 128 + samples.size() * 64);
  result.insert(result.end(), words.begin(), words.begin() + 5);
  for (size_t k = 0; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    if (k == memory_model) result.insert(result.end(), import_words.begin(), import_words.end());
    if (k == first_type) result.insert(result.end(), annotations.begin(), annotations.end());
    if (k == first_function) result.insert(result.end(), globals.begin(), globals.end());
    if (is_load[k]) {
      // %chain_u = OpAccessChain %ptr_image_u %heap_u %index ; %L = OpLoad %image_u %chain_u
      const Inst* chain = def_inst(w(in, 3));
      const uint32_t chain_u = bound++;
      emit(result, chain->op, {ptr_image_u, chain_u, heap_u, w(*chain, 4)});
      emit(result, kOpLoad, {image_u, w(in, 2), chain_u});
      continue;
    }
    const size_t at = result.size();
    result.insert(result.end(), words.begin() + in.at, words.begin() + in.at + in.count);
    if (k == entry_k && words[1] >= 0x00010400u) {  // (SPIR-V >= 1.4: every global used is listed)
      result[at] = ((in.count + 1) << 16) | in.op;
      result.push_back(heap_u);
    }
    if (is_sampled[k]) result[at + 1] = sampled_u;
    if (is_sample[k]) {
      const uint32_t original = result[at + 2];
      const uint32_t raw = bound++;
      result[at + 1] = type_v4uint;
      result[at + 2] = raw;
      const uint32_t u0 = bound++, s = bound++;
      emit(result, kOpCompositeExtract, {type_uint, u0, raw, 0});
      emit(result, kOpBitwiseAnd, {type_uint, s, u0, c255});
      uint32_t fval = 0;
      if (kind == kNdD5DecodeExact) {
        const uint32_t msb = bound++, lz = bound++, rep = bound++, shl = bound++, sh2 = bound++, top = bound++,
                       norm = bound++, hi = bound++, rb = bound++, rb1 = bound++, mant = bound++, e = bound++,
                       eb = bound++, bits = bound++, isz = bound++, fb = bound++;
        fval = bound++;
        emit(result, kOpExtInst, {type_uint, msb, glsl, kGlslFindUMsb, s});
        emit(result, kOpISub, {type_uint, lz, c7, msb});
        emit(result, kOpIMul, {type_uint, rep, s, crep});
        emit(result, kOpShiftLeftLogical, {type_uint, shl, rep, lz});
        emit(result, kOpISub, {type_uint, sh2, c8, lz});
        emit(result, kOpShiftRightLogical, {type_uint, top, s, sh2});
        emit(result, kOpBitwiseOr, {type_uint, norm, shl, top});
        emit(result, kOpShiftRightLogical, {type_uint, hi, norm, c8});
        emit(result, kOpShiftRightLogical, {type_uint, rb, norm, c7});
        emit(result, kOpBitwiseAnd, {type_uint, rb1, rb, c1});
        emit(result, kOpIAdd, {type_uint, mant, hi, rb1});
        emit(result, kOpISub, {type_uint, e, c125, lz});
        emit(result, kOpShiftLeftLogical, {type_uint, eb, e, c23});
        emit(result, kOpIAdd, {type_uint, bits, eb, mant});
        emit(result, kOpIEqual, {type_bool, isz, s, c0});
        emit(result, kOpSelect, {type_uint, fb, isz, c0, bits});
        emit(result, kOpBitcast, {type_float, fval, fb});
      } else {
        const uint32_t sf = bound++;
        fval = bound++;
        emit(result, kOpConvertUToF, {type_float, sf, s});
        emit(result, kOpFMul, {type_float, fval, sf, frcp});
      }
      if (neg) emit(result, kOpCompositeConstruct, {type_v4float, original, fval, f0, f0, f0});
      else emit(result, kOpCompositeConstruct, {type_v4float, original, f0, f0, fval, f0});
    }
  }
  result[3] = bound;
  out.samples = uint32_t(samples.size());
  out.added_words = uint32_t(result.size() - words.size());
  out.why = "";
  *rewrite = std::move(result);
  return NdD5Status::kOk;
}
inline NdD5Status NdD5Audit(const std::vector<uint32_t>& words, uint32_t stage, NdD5Info* info = nullptr) {
  return NdD5Process(words, stage, info, nullptr);
}
inline NdD5Status NdD5Rewrite(const std::vector<uint32_t>& words, uint32_t stage, std::vector<uint32_t>& out,
                              uint32_t kind, bool neg, NdD5Info* info = nullptr) {
  return NdD5Process(words, stage, info, &out, kind, neg);
}

// ---- the per-frame gate ---------------------------------------------------------------------------------
// gta4_quest_nd_chain bit 16 (kNdR3ChainD5, nd_r3_common.h).
enum class NdD5Why : uint8_t {
  kLive = 0,      // planned: P1 skipped, readers rewritten
  kWarm,          // the readers are proven, X6 / the variant pipelines are not ready yet: today's path
  kOff,           // the bit is off
  kFailed,        // latched off (X6 failed, a variant pipeline failed on a live frame, trip)
  kBackend,       // not the paged indexed descriptor backend (the per-draw view swap needs it)
  kOldPath,       // an R3 old-path / diagnostic frame
  kNoAlias,       // no reader of a packed alias this frame (nothing to save)
  kReaderShader,  // a reader is not a D5 family / its module is not proven
  kReaderStage,   // the alias is bound at another stage than the family's stencil stage / at two stages
  kSampler,       // the reader's sampler is not NEAREST (min / mag / mip) / is a border / compare sampler
  kSource,        // the alias' source is not a D32S8 2D one-mip image of the alias' size / no stencil view
  kWrite,         // a resolve writes the alias / its source between P1 and the last reader
  kVariant,       // a reader already takes another pipeline variant (nd_la early-out, fog, R4)
  kTwoAliases,    // more than one packed alias is read this frame
  kCount
};
inline constexpr const char* kNdD5WhyNames[size_t(NdD5Why::kCount)] = {
    "live", "warm", "off", "failed", "backend", "old_path", "no_alias", "shader", "stage", "sampler",
    "source", "write", "variant", "two_aliases"};

// One draw sampling a packed alias (806), as the planner sees it.
struct NdD5Reader {
  uint64_t alias = 0;          // the alias texture's generation
  uint64_t ps_hash = 0;        // the pixel shader's hash
  uint32_t stage_mask = 0;     // the stages the alias is bound at (used stages only)
  bool module_ok = false;      // NdD5Audit(kOk) for every module source of the shader at the family stage
  bool sampler_nearest = false;  // min / mag / mip NEAREST, no anisotropy / compare / border
  bool variant_free = true;    // no other pipeline variant claims the draw
  bool pipelines_ready = false;  // the D5 variant pipeline of this draw's proxy key was built (warm)
};
struct NdD5Frame {
  bool bit = false, failed = false, paged = false, old_path = false;
  bool x6_pass = false;           // X6 judged PASS (a decode kind exists)
  bool source_ok = false;         // the alias' source shape (D32S8, 2D, 1 mip, same extent, stencil view)
  bool write_between = false;     // a resolve into the alias / its source after P1 before the last reader
  uint32_t aliases = 0;           // distinct packed aliases read
};
struct NdD5Decision {
  NdD5Why why = NdD5Why::kOff;
  bool live = false;
  uint32_t first_bad = UINT32_MAX;  // index of the first reader that refused
};
inline NdD5Decision NdD5Decide(const NdD5Frame& f, const std::vector<NdD5Reader>& readers) {
  NdD5Decision d;
  const auto out = [&](NdD5Why why, uint32_t bad = UINT32_MAX) {
    d.why = why;
    d.first_bad = bad;
    d.live = why == NdD5Why::kLive;
    return d;
  };
  if (!f.bit) return out(NdD5Why::kOff);
  if (f.failed) return out(NdD5Why::kFailed);
  if (!f.paged) return out(NdD5Why::kBackend);
  if (f.old_path) return out(NdD5Why::kOldPath);
  if (readers.empty() || !f.aliases) return out(NdD5Why::kNoAlias);
  if (f.aliases > 1) return out(NdD5Why::kTwoAliases);
  if (!f.source_ok) return out(NdD5Why::kSource);
  if (f.write_between) return out(NdD5Why::kWrite);
  bool ready = f.x6_pass;
  for (uint32_t i = 0; i < readers.size(); ++i) {
    const NdD5Reader& r = readers[i];
    const NdD5Family* fam = NdD5FamilyOf(r.ps_hash);
    if (!fam || !r.module_ok) return out(NdD5Why::kReaderShader, i);
    if (r.stage_mask != (1u << fam->stage)) return out(NdD5Why::kReaderStage, i);
    if (!r.sampler_nearest) return out(NdD5Why::kSampler, i);
    if (!r.variant_free) return out(NdD5Why::kVariant, i);
    ready = ready && r.pipelines_ready;
  }
  return out(ready ? NdD5Why::kLive : NdD5Why::kWarm);
}

// ---- stencil-view lifetimes ----------------------------------------------
// The paged working set (native_working_set.h NativeDescriptorWorkingSet::Assign) keys a page's image slots by
// the descriptor LIFETIME alone, and AssignIndexedWorkingSet writes the last view seen under a lifetime into its
// slot. Two views of one image under one lifetime (805's depth view and its stencil view; D2's G depth and G
// stencil views) would share one slot per page and one of them would win for every draw of the page. A stencil
// view therefore carries a lifetime of its own, allocated once per (owner lifetime, view): the owner's lifetime
// changes whenever its image / view is recreated (805: descriptor_lifetime per allocation; G: gviews.lifetime per
// GViews recreation), so a recycled view handle never inherits an old lifetime.
struct NdD5LifetimeCache {
  struct Entry {
    uint64_t owner = 0, view = 0, lifetime = 0;
  };
  std::array<Entry, 4> e{};
  uint32_t next = 0;
  // `alloc` returns a fresh lifetime (0: none left).
  template <typename Alloc>
  uint64_t Get(uint64_t owner, uint64_t view, Alloc&& alloc) {
    if (!owner || !view) return 0;
    for (const Entry& x : e)
      if (x.owner == owner && x.view == view && x.lifetime) return x.lifetime;
    const uint64_t lifetime = alloc();
    if (!lifetime) return 0;
    e[next++ % e.size()] = {owner, view, lifetime};
    return lifetime;
  }
};

// One descriptor key (a draw): two stages with the same non-zero lifetime must carry the same views (the slot
// holds one). Returns the first stage whose lifetime repeats an earlier stage's with other views; -1: consistent.
inline int NdD5KeyConflict(const uint64_t* lifetimes, const std::array<uint64_t, 4>* views, size_t stages) {
  for (size_t i = 1; i < stages; ++i) {
    if (!lifetimes[i]) continue;
    for (size_t j = 0; j < i; ++j)
      if (lifetimes[j] == lifetimes[i] && views[j] != views[i]) return int(i);
  }
  return -1;
}

// ---- binding audit --------------------------------------------------------------------
// A page slot as AssignIndexedWorkingSet left it after the walk (generation = lifetime, views per dimension).
struct NdD5Slot {
  uint64_t generation = 0;
  std::array<uint64_t, 4> views{};
};
inline bool NdD5SlotHolds(const NdD5Slot& slot, uint64_t lifetime, const std::array<uint64_t, 4>& views) {
  return slot.generation == lifetime && slot.views == views;
}
// Page scan: every live slot of a watched lifetime must hold the watched 2D view. `live[i]` is the lifetime the
// planner gave slot i this frame (0: unused), `view2d(i)` the slot's 2D view. Returns the violations; *first
// the first violating slot (or -1).
struct NdD5Watch {
  uint64_t lifetime = 0, view = 0;
};
template <typename View2d>
inline uint32_t NdD5ScanPage(const std::vector<uint64_t>& live, const std::vector<NdD5Watch>& watch, View2d&& view2d,
                             int64_t* first = nullptr) {
  uint32_t bad = 0;
  if (first) *first = -1;
  for (size_t i = 0; i < live.size(); ++i) {
    if (!live[i]) continue;
    for (const NdD5Watch& w : watch) {
      if (w.lifetime != live[i] || view2d(i) == w.view) continue;
      if (!bad && first) *first = int64_t(i);
      ++bad;
    }
  }
  return bad;
}

// ---- per-frame reader index (no unordered containers rebuilt per frame) -----------------
// Readers of the frame in plan order; Find is a binary search over the sorted pointers.
class NdD5PtrIndex {
 public:
  void Clear() { v_.clear(); }
  void Add(const void* p, uint32_t index) { v_.emplace_back(p, index); }
  void Seal() { std::sort(v_.begin(), v_.end()); }
  int64_t Find(const void* p) const {
    const auto it = std::lower_bound(v_.begin(), v_.end(), std::pair<const void*, uint32_t>(p, 0u));
    return it != v_.end() && it->first == p ? int64_t(it->second) : -1;
  }
  size_t size() const { return v_.size(); }

 private:
  std::vector<std::pair<const void*, uint32_t>> v_;
};

// FNV-1a, for the reader's pipeline proxy key (readiness per draw key, not per shader).
inline constexpr uint64_t kNdD5HashSeed = 0xCBF29CE484222325ull;
inline uint64_t NdD5Hash(uint64_t h, const void* data, size_t bytes) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < bytes; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
  return h;
}

// ---- the output oracle O-D5 ------------------------------------------------------------
// A: the sampled reader's colour target after the real (D5) draw; B: the twin seeded from the same target before
// it, after the replay of the same draw on the old path (806 written by P1, the stock module). Both tightly
// packed rows of `bpp` bytes. Byte-exact compare; bbox of the differing texels.
struct NdD5OutDiff {
  uint64_t px = 0, diff = 0;
  int64_t first = -1;
  uint32_t x0 = UINT32_MAX, y0 = UINT32_MAX, x1 = 0, y1 = 0;
};
inline NdD5OutDiff NdD5CompareOutput(const uint8_t* a, const uint8_t* b, uint32_t width, uint32_t height,
                                     uint32_t bpp) {
  NdD5OutDiff d;
  d.px = uint64_t(width) * height;
  for (uint32_t y = 0; y < height; ++y) {
    const size_t row = size_t(y) * width * bpp;
    if (std::memcmp(a + row, b + row, size_t(width) * bpp) == 0) continue;
    for (uint32_t x = 0; x < width; ++x) {
      if (std::memcmp(a + row + size_t(x) * bpp, b + row + size_t(x) * bpp, bpp) == 0) continue;
      if (!d.diff) d.first = int64_t(y) * width + x;
      ++d.diff;
      d.x0 = std::min(d.x0, x);
      d.y0 = std::min(d.y0, y);
      d.x1 = std::max(d.x1, x);
      d.y1 = std::max(d.y1, y);
    }
  }
  return d;
}
// Verdicts. Live (control 0): PASS / FAIL. A control (gta4_quest_nd_d5_oracle_neg 1..3, every one MUST differ):
// CONTROL_OK when differences were found, CONTROL_BLIND otherwise (the check could not see the defect).
inline const char* NdD5Verdict(uint64_t diff, bool control) {
  if (control) return diff ? "CONTROL_OK" : "CONTROL_BLIND";
  return diff ? "FAIL" : "PASS";
}

}  // namespace quest_nd_d5
